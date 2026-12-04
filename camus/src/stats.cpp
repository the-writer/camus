#include "stats.h"

#include <algorithm>
#include <cctype>
#include <format>
#include <fstream>
#include <iostream>
#include <ranges>
#include <sstream>

#include "build/build.h"
#include "common/filesystem/filesystem.h"
#include "common/logging/logging.h"
#include "common/str/str.h"
#include "common/table/table.h"
#include "common/text/text.h"

namespace camus::stats
{
	namespace
	{
		// 统计时忽略的目录名：与构建规则保持一致（private/ 与 .agents/ 不参与站点构建）。
		constexpr const char *IGNORED_DIRS[] = {CAMUS_PRIVATE_DIR, CAMUS_AGENTS_DIR};
		// 计入文章的 Markdown 扩展名。
		constexpr const char *MARKDOWN_EXTENSIONS[] = {".md", ".markdown"};

		struct file_stat {
			std::filesystem::path path; // 相对工作目录的路径
			text::metrics m;			// 文本指标
		};

		struct dir_stat {
			std::filesystem::path path;		// 相对工作目录的路径
			std::string name;				// 显示名（SUMMARY 标题，缺省为目录名）
			text::metrics m;				// 汇总指标（直属文件 + 全部子目录）
			uint64_t articles = 0;			// 文章数量
			std::vector<file_stat> files;	// 直属文章
			std::vector<dir_stat> children; // 子目录
		};

		bool is_ignored_dir(const std::string &name)
		{
			for (const char *item : IGNORED_DIRS) {
				if (name == item) {
					return true;
				}
			}

			return false;
		}

		bool is_markdown(const std::filesystem::path &path)
		{
			std::string extension = path.extension().string();
			std::ranges::transform(extension, extension.begin(), [](const unsigned char c) {
				return static_cast<char>(std::tolower(c));
			});

			for (const char *item : MARKDOWN_EXTENSIONS) {
				if (extension == item) {
					return true;
				}
			}

			return false;
		}

		// 判断路径是否落在排除范围内（路径相同或位于排除目录之下）
		bool is_excluded(const std::filesystem::path &path, const std::vector<std::filesystem::path> &excludes)
		{
			for (const auto &item : excludes) {
				if (path == item) {
					return true;
				}

				const std::filesystem::path relative = path.lexically_relative(item);
				if (relative.empty() || *relative.begin() == "..") {
					continue;
				}

				return true;
			}

			return false;
		}

		// 相对工作目录的显示路径；不在工作目录之下时返回绝对路径
		std::string display_path(const std::filesystem::path &workdir, const std::filesystem::path &path)
		{
			const std::filesystem::path relative = path.lexically_relative(workdir);
			if (relative.empty() || *relative.begin() == "..") {
				return path.generic_string();
			}

			return relative.generic_string();
		}

		// 项目名：工作目录的最后一级目录名（路径以分隔符结尾时先去掉尾部分隔符）
		std::string project_name_of(const std::filesystem::path &workdir)
		{
			std::string path = workdir.lexically_normal().string();
			while (path.size() > 1 && path.back() == '/') {
				path.pop_back();
			}

			const size_t pos = path.find_last_of('/');
			return pos == std::string::npos ? path : path.substr(pos + 1);
		}

		// 读取目录 SUMMARY.md 的标题：Front Matter 的 title 优先，其次正文首个一级标题
		std::string summary_title(const std::filesystem::path &path)
		{
			const std::string raw = filesystem::read_file(path.string(), true);
			if (raw.empty()) {
				return "";
			}

			const std::vector<std::string> lines = strings::split(raw, "\n");
			size_t body_start = 0;
			std::string title;

			if (!lines.empty() && strings::trim_space(lines.front()) == "---") {
				size_t end = 0;
				for (size_t i = 1; i < lines.size(); i++) {
					if (strings::trim_space(lines[i]) == "---") {
						end = i;
						break;
					}
				}

				if (end > 0) {
					const std::vector<std::string> front(
						lines.begin() + 1,
						lines.begin() + static_cast<std::ptrdiff_t>(end)
					);
					for (const auto &line : front) {
						const auto [left, right] = strings::split_pair(line, ":", true);
						if (left == "title") {
							title = right;
							break;
						}
					}

					body_start = end + 1;
				}
			}

			if (!title.empty()) {
				return title;
			}

			for (size_t i = body_start; i < lines.size(); i++) {
				const std::string line = strings::trim_space(lines[i]);
				if (line.starts_with("# ")) {
					return strings::trim_space(line.substr(2));
				}
			}

			return "";
		}

		file_stat scan_file(const std::filesystem::path &path, const std::filesystem::path &relative)
		{
			file_stat file;
			file.path = relative;

			// 不裁剪内容：行数按源文件的实际行数统计
			std::ifstream stream(path, std::ios::binary);
			if (!stream.is_open()) {
				logging::warn("failed to read file path={}", path.string());
				return file;
			}

			std::stringstream buffer;
			buffer << stream.rdbuf();
			file.m = text::count_markdown(buffer.str());

			return file;
		}

		dir_stat scan_directory(
			const std::filesystem::path &directory, const std::filesystem::path &relative,
			const std::vector<std::filesystem::path> &excludes
		)
		{
			dir_stat node;
			node.path = relative;
			node.name = directory.filename().string();

			std::vector<std::filesystem::path> entries;
			for (const auto &entry : std::filesystem::directory_iterator(directory)) {
				entries.push_back(entry.path());
			}

			// directory_iterator 顺序未定义，排序保证输出稳定
			std::ranges::sort(entries);

			for (const auto &entry : entries) {
				if (std::filesystem::is_symlink(entry)) {
					logging::warn("skip symlink path={}", entry.string());
					continue;
				}

				if (std::filesystem::is_directory(entry)) {
					const std::string filename = entry.filename().string();
					if (is_ignored_dir(filename)) {
						continue;
					}

					if (is_excluded(entry, excludes)) {
						continue;
					}

					dir_stat child = scan_directory(entry, relative / filename, excludes);
					node.m += child.m;
					node.articles += child.articles;
					node.children.push_back(std::move(child));
				} else if (std::filesystem::is_regular_file(entry)) {
					const std::string filename = entry.filename().string();
					// SUMMARY.md 是目录元信息，只用于展示目录标题，不计入文章统计
					if (filename == CAMUS_SUMMARY_NAME) {
						const std::string title = summary_title(entry);
						if (!title.empty()) {
							node.name = title;
						}

						continue;
					}

					if (filename == CAMUS_AGENTS_FILE || !is_markdown(entry)) {
						continue;
					}

					if (is_excluded(entry, excludes)) {
						continue;
					}

					file_stat file = scan_file(entry, relative / filename);
					node.m += file.m;
					node.articles++;
					node.files.push_back(std::move(file));
				}
			}

			return node;
		}

		uint64_t count_dirs(const dir_stat &dir)
		{
			uint64_t total = 0;
			for (const auto &child : dir.children) {
				total += 1 + count_dirs(child);
			}

			return total;
		}

		std::string percent(const uint64_t value, const uint64_t total)
		{
			if (total == 0) {
				return "-";
			}

			return std::format("{:.1f}%", static_cast<double>(value) * 100.0 / static_cast<double>(total));
		}

		std::vector<std::string> metrics_row(const text::metrics &m)
		{
			return {
				std::to_string(m.lines),
				std::to_string(m.words),
				std::to_string(m.chinese),
				std::to_string(m.english),
				std::to_string(m.digits),
				std::to_string(m.punctuation),
			};
		}

		void collect_file_rows(const dir_stat &dir, const dir_stat &root, std::vector<std::vector<std::string>> &rows)
		{
			for (const auto &file : dir.files) {
				std::vector<std::string> row{file.path.generic_string()};
				const std::vector<std::string> values = metrics_row(file.m);
				row.insert(row.end(), values.begin(), values.end());
				row.push_back(percent(file.m.words, dir.m.words));
				row.push_back(percent(file.m.words, root.m.words));
				rows.push_back(std::move(row));
			}

			for (const auto &child : dir.children) {
				collect_file_rows(child, root, rows);
			}
		}

		void collect_dir_rows(const dir_stat &dir, const dir_stat &root, std::vector<std::vector<std::string>> &rows)
		{
			for (const auto &child : dir.children) {
				std::vector<std::string> row{child.path.generic_string(), child.name, std::to_string(child.articles)};
				const std::vector<std::string> values = metrics_row(child.m);
				row.insert(row.end(), values.begin(), values.end());
				row.push_back(percent(child.m.words, root.m.words));
				rows.push_back(std::move(row));
			}

			for (const auto &child : dir.children) {
				collect_dir_rows(child, root, rows);
			}
		}
	} // namespace

	int run(const std::filesystem::path &workdir, const std::string &target, const std::vector<std::string> &excludes)
	{
		std::vector<std::filesystem::path> exclude_paths;
		for (const auto &item : excludes) {
			if (item.empty()) {
				continue;
			}

			std::filesystem::path path(item);
			if (!path.is_absolute()) {
				path = workdir / path;
			}

			exclude_paths.push_back(path.lexically_normal());
		}

		// 统计范围：未指定时取项目内容目录（src/ 优先，其次 posts/）
		std::filesystem::path scope;
		if (target.empty()) {
			if (std::filesystem::is_directory(workdir / "src")) {
				scope = workdir / "src";
			} else if (std::filesystem::is_directory(workdir / "posts")) {
				scope = workdir / "posts";
			} else {
				std::cerr << "stats failed: no content directory found (src/ or posts/)" << std::endl;
				return 1;
			}

			scope = scope.lexically_normal();
		} else {
			std::filesystem::path path(target);
			scope = path.is_absolute() ? path : workdir / path;
			scope = scope.lexically_normal();

			if (!std::filesystem::exists(scope)) {
				std::cerr << "stats failed: target not found path=" << scope.string() << std::endl;
				return 1;
			}
		}

		if (is_excluded(scope, exclude_paths)) {
			std::cerr << "stats failed: target is excluded path=" << scope.string() << std::endl;
			return 1;
		}

		dir_stat root;
		const std::string scope_display = display_path(workdir, scope);
		if (std::filesystem::is_directory(scope)) {
			root = scan_directory(scope, std::filesystem::path(scope_display), exclude_paths);
		} else {
			// 单文件统计：目录维度为空，文件维度只有该文件
			root.path = scope_display;
			root.name = scope.filename().string();
			root.files.push_back(scan_file(scope, root.path));
			root.m = root.files.front().m;
			root.articles = 1;
		}

		const std::string project_name = project_name_of(workdir);
		std::cout << '\n' << strings::coloring_bright_yellow("Scope:") << ' ' << scope_display << std::endl;

		std::vector<std::vector<std::string>> file_rows;
		collect_file_rows(root, root, file_rows);
		table::print(
			"Files:",
			{"File", "Lines", "Words", "Chinese", "English", "Digits", "Punctuation", "In Dir", "In Project"},
			file_rows
		);

		std::vector<std::vector<std::string>> dir_rows;
		collect_dir_rows(root, root, dir_rows);
		if (!dir_rows.empty()) {
			table::print(
				"Directories:",
				{"Directory",
				 "Title",
				 "Articles",
				 "Lines",
				 "Words",
				 "Chinese",
				 "English",
				 "Digits",
				 "Punctuation",
				 "In Project"},
				dir_rows
			);
		}

		std::vector<std::string> summary{project_name, std::to_string(count_dirs(root)), std::to_string(root.articles)};
		const std::vector<std::string> values = metrics_row(root.m);
		summary.insert(summary.end(), values.begin(), values.end());
		table::print(
			"Summary:",
			{"Project", "Dirs", "Articles", "Lines", "Words", "Chinese", "English", "Digits", "Punctuation"},
			{summary}
		);

		return 0;
	}
} // namespace camus::stats
