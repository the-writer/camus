#include "stats.h"

#include <algorithm>
#include <cctype>
#include <format>
#include <fstream>
#include <iostream>
#include <map>
#include <ranges>
#include <sstream>

#include "build/build.h"
#include "common/filesystem/filesystem.h"
#include "common/logging/logging.h"
#include "common/str/str.h"
#include "common/table/table.h"
#include "common/text/text.h"
#include "yaml-cpp/yaml.h"
#include "yaml_config.h"

namespace camus::stats
{
	namespace
	{
		// 统计时忽略的目录名：与构建规则保持一致（private/ 与 .agents/ 不参与站点构建）。
		constexpr const char *IGNORED_DIRS[] = {CAMUS_PRIVATE_DIR, CAMUS_AGENTS_DIR};
		// 计入文章的 Markdown 扩展名。
		constexpr const char *MARKDOWN_EXTENSIONS[] = {".md", ".markdown"};
		// 名称缩进单位：每层目录在名称前追加的空格数。
		constexpr size_t INDENT_SPACES = 2;
		// 汇总行的名称。
		constexpr const char *TOTAL_NAME = "Total";

		// 内容统计表的列名。
		const std::vector<std::string> CONTENT_HEADERS = {
			"Name",
			"Lines",
			"Chinese",
			"English",
			"Symbols",
			"In Scope",
		};

		// 概览统计表的列名。
		const std::vector<std::string> OVERVIEW_HEADERS = {
			"Project",
			"Dirs",
			"Articles",
			"Lines",
			"Words",
			"Chinese",
			"English",
			"Symbols",
		};

		// 统计树节点：目录（含子树汇总）或文章
		struct node {
			std::string name;		// 显示名
			bool directory = false; // 是否为目录
			uint64_t articles = 0;	// 文章数量（目录为子树合计）
			text::metrics metrics;	// 文本指标（目录为子树合计）
			std::vector<node> children;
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

		// 内容根目录：统计范围所在的 src/ 或 posts/ 目录；用于解析 SUMMARY.md 的 exclude 字段。
		// 统计范围不在任何内容目录之下时返回空路径。
		std::filesystem::path content_root_of(const std::filesystem::path &workdir, const std::filesystem::path &scope)
		{
			for (const char *name : {"src", "posts"}) {
				const std::filesystem::path root = (workdir / name).lexically_normal();
				if (!std::filesystem::is_directory(root)) {
					continue;
				}

				const std::filesystem::path relative = scope.lexically_relative(root);
				if (relative.empty() || *relative.begin() == "..") {
					continue;
				}

				return root;
			}

			return {};
		}

		// 收集 SUMMARY.md 中声明 exclude 的目录（exclude: stats / exclude: all）：这些目录不参与统计。
		// 内容根目录（第一级）的 exclude 字段不生效，只处理其子目录。
		std::vector<std::filesystem::path> collect_summary_excludes(const std::filesystem::path &content_root)
		{
			std::vector<std::filesystem::path> result;
			if (content_root.empty()) {
				return result;
			}

			std::vector<std::filesystem::path> pending{content_root};
			while (!pending.empty()) {
				const std::filesystem::path directory = pending.back();
				pending.pop_back();

				for (const auto &entry : std::filesystem::directory_iterator(directory)) {
					if (std::filesystem::is_symlink(entry.path()) || !std::filesystem::is_directory(entry.path())) {
						continue;
					}

					if (is_ignored_dir(entry.path().filename().string())) {
						continue;
					}

					if (config::read_summary_exclude(entry.path()) != config::summary_exclude::none) {
						result.push_back(entry.path().lexically_normal());
						// 已排除的目录不再向下收集
						continue;
					}

					pending.push_back(entry.path());
				}
			}

			return result;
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

		// 读取 Front Matter 的 title 字段（YAML 映射）；没有 Front Matter、非法 YAML 或没有 title 时返回空串
		std::string front_matter_title(const std::string &content)
		{
			const std::vector<std::string> lines = strings::split(content, "\n");
			if (lines.empty() || strings::trim_space(strings::trim_right(lines.front(), "\r")) != "---") {
				return "";
			}

			std::vector<std::string> front_lines;
			for (size_t i = 1; i < lines.size(); i++) {
				if (strings::trim_right(lines[i], " \t\r") == "---") {
					break;
				}

				front_lines.emplace_back(strings::trim_right(lines[i], "\r"));
			}

			if (strings::trim_space(strings::string_join(front_lines, "\n")).empty()) {
				return "";
			}

			try {
				const YAML::Node node = YAML::Load(strings::string_join(front_lines, "\n"));
				if (node && node.IsMap()) {
					if (const YAML::Node title = node["title"]; title && title.IsScalar()) {
						const std::string value = strings::replace(
							strings::trim_space(title.as<std::string>()),
							std::map<std::string, std::string>{{"\n", " "}, {"\r", " "}}
						);
						return value;
					}
				}
			} catch (const std::exception &) {
			}

			return "";
		}

		// 目录显示名：SUMMARY.md 的 Front Matter title 优先，其次正文首个一级标题，
		// 都没有时回退目录名。
		std::string summary_title(const std::filesystem::path &path)
		{
			const std::string raw = filesystem::read_file(path.string(), true);
			if (raw.empty()) {
				return "";
			}

			if (const std::string title = front_matter_title(raw); !title.empty()) {
				return title;
			}

			for (const std::string &line : strings::split(raw, "\n")) {
				const std::string text = strings::trim_space(line);
				if (text.starts_with("# ")) {
					return strings::trim_space(text.substr(2));
				}
			}

			return "";
		}

		// 文章显示名：Front Matter 的 title 优先，缺省回退文件名（不含扩展名）。
		std::string article_title(const std::string &content, const std::filesystem::path &path)
		{
			if (const std::string title = front_matter_title(content); !title.empty()) {
				return title;
			}

			return path.filename().stem().string();
		}

		// 读取文件内容并统计指标
		node scan_file(const std::filesystem::path &path)
		{
			node item;
			item.directory = false;
			item.articles = 1;

			std::ifstream stream(path, std::ios::binary);
			if (!stream.is_open()) {
				logging::warn("failed to read file path={}", path.string());
				return item;
			}

			std::stringstream buffer;
			buffer << stream.rdbuf();
			const std::string content = buffer.str();

			item.name = article_title(content, path);
			item.metrics = text::count_markdown(content);

			return item;
		}

		// 扫描目录：子节点目录优先，组内按路径升序
		node scan_directory(const std::filesystem::path &directory, const std::vector<std::filesystem::path> &excludes)
		{
			node item;
			item.directory = true;
			item.name = directory.filename().string();

			std::vector<std::filesystem::path> entries;
			for (const auto &entry : std::filesystem::directory_iterator(directory)) {
				entries.push_back(entry.path());
			}

			// directory_iterator 顺序未定义，排序保证输出稳定
			std::ranges::sort(entries);

			std::vector<std::filesystem::path> directories;
			std::vector<std::filesystem::path> files;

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

					directories.push_back(entry);
				} else if (std::filesystem::is_regular_file(entry)) {
					const std::string filename = entry.filename().string();
					// SUMMARY.md 是目录元信息，只用于取目录标题，不计入文章统计
					if (filename == CAMUS_SUMMARY_NAME) {
						if (const std::string title = summary_title(entry); !title.empty()) {
							item.name = title;
						}

						continue;
					}

					if (filename == CAMUS_AGENTS_FILE || !is_markdown(entry)) {
						continue;
					}

					if (is_excluded(entry, excludes)) {
						continue;
					}

					files.push_back(entry);
				}
			}

			for (const auto &path : directories) {
				node child = scan_directory(path, excludes);
				item.metrics += child.metrics;
				item.articles += child.articles;
				item.children.push_back(std::move(child));
			}

			for (const auto &path : files) {
				node child = scan_file(path);
				item.metrics += child.metrics;
				item.articles += child.articles;
				item.children.push_back(std::move(child));
			}

			return item;
		}

		// 子目录数量（不含自身）
		uint64_t count_dirs(const node &item)
		{
			uint64_t total = 0;
			for (const auto &child : item.children) {
				if (child.directory) {
					total += 1 + count_dirs(child);
				}
			}

			return total;
		}

		// 统计树节点转展示行
		row to_row(const node &item, const size_t depth)
		{
			return {
				.depth = depth,
				.name = item.name,
				.directory = item.directory,
				.articles = item.articles,
				.metrics = item.metrics,
			};
		}

		// 统计树展开为展示行（按层级缩进）
		void flatten(const node &item, const size_t depth, std::vector<row> &rows)
		{
			for (const auto &child : item.children) {
				rows.push_back(to_row(child, depth));
				flatten(child, depth + 1, rows);
			}
		}

		std::string percent(const uint64_t value, const uint64_t total)
		{
			if (total == 0) {
				return "-";
			}

			return std::format("{:.1f}%", static_cast<double>(value) * 100.0 / static_cast<double>(total));
		}

		// 可见字符总数（中文 + 英文 + 符号），占比以该值为基准
		uint64_t character_count(const text::metrics &m)
		{
			return m.chinese + m.english + text::symbol_count(m);
		}

		// 指标的表格单元（行数 / 中文 / 英文 / 符号）
		std::vector<std::string> metric_cells(const text::metrics &m)
		{
			return {
				std::to_string(m.lines),
				std::to_string(m.chinese),
				std::to_string(m.english),
				std::to_string(text::symbol_count(m)),
			};
		}
	} // namespace

	bool collect(
		const std::filesystem::path &workdir, const std::string &target, const std::vector<std::string> &excludes,
		report &result, std::string &error
	)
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
				error = "no content directory found (src/ or posts/)";
				return false;
			}
		} else {
			std::filesystem::path path(target);
			scope = path.is_absolute() ? path : workdir / path;

			if (!std::filesystem::exists(scope)) {
				error = "target not found path=" + scope.string();
				return false;
			}
		}

		scope = scope.lexically_normal();

		// SUMMARY.md 中声明 exclude 的目录（exclude: stats / exclude: all）不参与统计；
		// 内容根目录（第一级）的 exclude 字段不生效。
		for (const auto &item : collect_summary_excludes(content_root_of(workdir, scope))) {
			exclude_paths.push_back(item);
		}

		if (is_excluded(scope, exclude_paths)) {
			error = "target is excluded path=" + scope.string();
			return false;
		}

		result = report{};
		result.scope = display_path(workdir, scope);
		result.project = project_name_of(workdir);

		if (std::filesystem::is_directory(scope)) {
			const node root = scan_directory(scope, exclude_paths);
			result.dirs = count_dirs(root);
			result.articles = root.articles;
			result.metrics = root.metrics;
			flatten(root, 0, result.rows);
		} else {
			// 单文件统计：只有该文件一行
			const node item = scan_file(scope);
			result.rows.push_back(to_row(item, 0));
			result.articles = item.articles;
			result.metrics = item.metrics;
		}

		return true;
	}

	int run(const std::filesystem::path &workdir, const std::string &target, const std::vector<std::string> &excludes)
	{
		report result;
		std::string error;
		if (!collect(workdir, target, excludes, result, error)) {
			std::cerr << "stats failed: " << error << std::endl;
			return 1;
		}

		std::cout << '\n';

		table::print(
			"",
			OVERVIEW_HEADERS,
			{{result.project,
			  std::to_string(result.dirs),
			  std::to_string(result.articles),
			  std::to_string(result.metrics.lines),
			  std::to_string(result.metrics.words),
			  std::to_string(result.metrics.chinese),
			  std::to_string(result.metrics.english),
			  std::to_string(text::symbol_count(result.metrics))}}
		);

		const uint64_t total = character_count(result.metrics);
		std::vector<std::vector<std::string>> rows;
		rows.reserve(result.rows.size() + 1);
		for (const auto &item : result.rows) {
			std::vector<std::string> cells{std::string(item.depth * INDENT_SPACES, ' ') + item.name};
			const std::vector<std::string> values = metric_cells(item.metrics);
			cells.insert(cells.end(), values.begin(), values.end());
			cells.push_back(percent(character_count(item.metrics), total));
			rows.push_back(std::move(cells));
		}

		// 汇总行：统计范围的合计
		{
			std::vector<std::string> cells{TOTAL_NAME};
			const std::vector<std::string> values = metric_cells(result.metrics);
			cells.insert(cells.end(), values.begin(), values.end());
			cells.push_back(percent(total, total));
			rows.push_back(std::move(cells));
		}

		// 两张表格之间空一行，便于区分
		std::cout << '\n';
		table::print("", CONTENT_HEADERS, rows);

		return 0;
	}

	nlohmann::json to_json(const report &result)
	{
		const uint64_t total = character_count(result.metrics);

		nlohmann::json rows = nlohmann::json::array();
		for (const auto &item : result.rows) {
			rows.push_back({
				{"depth", item.depth},
				{"name", item.name},
				{"directory", item.directory},
				{"articles", item.articles},
				{"lines", item.metrics.lines},
				{"chinese", item.metrics.chinese},
				{"english", item.metrics.english},
				{"symbols", text::symbol_count(item.metrics)},
				{"ratio", percent(character_count(item.metrics), total)},
			});
		}

		nlohmann::json json;
		json["ok"] = true;
		json["scope"] = result.scope;
		json["project"] = result.project;
		json["overview"] = {
			{"dirs", result.dirs},
			{"articles", result.articles},
			{"lines", result.metrics.lines},
			{"words", result.metrics.words},
			{"chinese", result.metrics.chinese},
			{"english", result.metrics.english},
			{"symbols", text::symbol_count(result.metrics)},
		};
		json["headers"] = CONTENT_HEADERS;
		json["rows"] = rows;
		json["total"] = {
			{"name", TOTAL_NAME},
			{"lines", result.metrics.lines},
			{"chinese", result.metrics.chinese},
			{"english", result.metrics.english},
			{"symbols", text::symbol_count(result.metrics)},
			{"ratio", percent(total, total)},
		};

		return json;
	}
} // namespace camus::stats
