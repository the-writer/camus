#include "writer.h"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cctype>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <ranges>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include <build/build.h>
#include <unistd.h>
#include <zlib.h>

#include "common/error/error.h"
#include "common/filesystem/filesystem.h"
#include "common/functions/functions.h"
#include "common/logging/logging.h"
#include "common/net/net.h"
#include "common/paths/paths.h"
#include "common/process/process.h"
#include "common/render/render.h"
#include "common/signals/signals.h"
#include "common/str/str.h"
#include "common/table/table.h"
#include "inja/inja.hpp"
#include "pdf.h"
#include "stats.h"
#include "update.h"
#include "yaml-cpp/yaml.h"
#include "yaml_config.h"

namespace
{
	// 单篇文章内并发下载远程图片的默认最大线程数（不足时按实际图片数启动）。
	constexpr std::size_t PDF_IMAGE_DOWNLOAD_CONCURRENCY = 6;

	// 支持 CAMUS_PDF_IMAGE_DOWNLOAD_CONCURRENCY 覆盖默认并发数（非法值回退默认，最大 64）。
	std::size_t pdf_image_download_concurrency()
	{
		static const std::size_t concurrency = [] {
			constexpr std::size_t max_concurrency = 64;
			const char *raw = std::getenv("CAMUS_PDF_IMAGE_DOWNLOAD_CONCURRENCY");
			if (raw == nullptr) {
				return PDF_IMAGE_DOWNLOAD_CONCURRENCY;
			}

			const std::string value = strings::trim_space(raw);
			if (value.empty()) {
				return PDF_IMAGE_DOWNLOAD_CONCURRENCY;
			}

			try {
				const unsigned long parsed = std::stoul(value);
				if (parsed < 1) {
					logging::warn(
						"invalid CAMUS_PDF_IMAGE_DOWNLOAD_CONCURRENCY value={}, fallback={}",
						value,
						PDF_IMAGE_DOWNLOAD_CONCURRENCY
					);
					return PDF_IMAGE_DOWNLOAD_CONCURRENCY;
				}

				if (parsed > max_concurrency) {
					logging::warn(
						"CAMUS_PDF_IMAGE_DOWNLOAD_CONCURRENCY value={} too large, clamp to {}",
						parsed,
						max_concurrency
					);
					return max_concurrency;
				}

				return static_cast<std::size_t>(parsed);
			} catch (const std::exception &) {
				logging::warn(
					"invalid CAMUS_PDF_IMAGE_DOWNLOAD_CONCURRENCY value={}, fallback={}",
					value,
					PDF_IMAGE_DOWNLOAD_CONCURRENCY
				);
				return PDF_IMAGE_DOWNLOAD_CONCURRENCY;
			}
		}();

		return concurrency;
	}

	// 下载远程图片时使用的桌面 Chrome UA，避免被简单的 UA 规则拦截。
	constexpr const char *IMAGE_USER_AGENT =
		"Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36 (KHTML, like Gecko) "
		"Chrome/131.0.0.0 Safari/537.36";

	// 判断一行是否为 Front Matter 分隔符：不允许前导空白（避免把 YAML 块标量内容里的 `---` 误判为结束），允许行尾空白与
	// \r。
	bool is_front_matter_delimiter(const std::string &line)
	{
		return strings::trim_right(line, " \t\r") == "---";
	}

	// 将 Front Matter 文本解析为 YAML 映射；空内容视为无字段，语法错误抛异常。
	YAML::Node parse_front_matter_yaml(const std::string &text)
	{
		if (strings::trim_space(text).empty()) {
			return {};
		}

		const YAML::Node node = YAML::Load(text);
		if (!node || node.IsNull()) {
			return {};
		}

		if (!node.IsMap()) {
			throw std::runtime_error("front matter must be a YAML mapping");
		}

		return node;
	}

	// 按 UTC 计算年份（用于 PDF 按年分卷，与统计口径一致）。
	int utc_year(const std::time_t value)
	{
		if (value <= 0) {
			return 0;
		}

		std::tm tm{};
		gmtime_r(&value, &tm);
		return tm.tm_year + 1900;
	}

	std::string utc_date(const std::time_t value)
	{
		std::tm tm{};
		gmtime_r(&value, &tm);

		char buffer[16] = {};
		if (std::strftime(buffer, sizeof(buffer), "%Y-%m-%d", &tm) == 0) {
			return "";
		}

		return buffer;
	}

	bool command_exists(const std::string &name)
	{
		if (name.empty()) {
			return false;
		}

		if (name.contains('/')) {
			return access(name.c_str(), X_OK) == 0;
		}

		const char *env = std::getenv("PATH");
		if (env == nullptr) {
			return false;
		}

		for (const auto &dir : strings::split(env, ':')) {
			if (dir.empty()) {
				continue;
			}

			if (const std::filesystem::path candidate = std::filesystem::path(dir) / name;
				access(candidate.c_str(), X_OK) == 0) {
				return true;
			}
		}

		return false;
	}

	std::string find_command(const std::vector<std::string> &names)
	{
		for (const auto &name : names) {
			if (command_exists(name)) {
				return name;
			}
		}

		return "";
	}

	std::string resolve_pdf_engine(const std::string &engine)
	{
		const std::string name = strings::to_lower(strings::trim_space(engine));

		if (name.contains('/')) {
			return command_exists(name) ? name : "";
		}

		if (name == "chrome" || name == "chromium" || name == "google-chrome") {
#ifdef __APPLE__
			if (const std::string path = find_command(
					{"/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",
					 "/Applications/Chromium.app/Contents/MacOS/Chromium"}
				);
				!path.empty()) {
				return path;
			}
#endif
			return find_command({"google-chrome", "google-chrome-stable", "chromium", "chromium-browser"});
		}

		if (name == "edge" || name == "msedge" || name == "microsoft-edge") {
#ifdef __APPLE__
			if (const std::string path =
					find_command({"/Applications/Microsoft Edge.app/Contents/MacOS/Microsoft Edge"});
				!path.empty()) {
				return path;
			}
#endif
			return find_command({"microsoft-edge", "microsoft-edge-stable", "microsoft-edge-beta"});
		}

		return "";
	}

	// 排序配置：组顺序（文件/目录优先级）与可选的二次时间排序。
	// html.sort 与 pdf.sort 共用该解析器与比较逻辑，保证两者设置相同时排序一致。
	camus::sort_spec parse_sort_spec(
		const std::vector<std::string> &values, const std::string_view label, const camus::sort_spec &fallback
	)
	{
		camus::sort_spec spec;
		bool group_set = false;
		bool time_set = false;
		bool any_valid = false;

		for (const auto &raw : values) {
			const std::string value = strings::to_lower(strings::trim_space(raw));
			if (value.empty()) {
				continue;
			}

			if (value == "file_first" || value == "dir_first" || value == "mixed") {
				const camus::config::pdf_sort_mode mode = value == "dir_first" ? camus::config::PDF_SORT_DIR_FIRST
														  : value == "mixed"   ? camus::config::PDF_SORT_MIXED
																			   : camus::config::PDF_SORT_FILE_FIRST;
				if (group_set && spec.group != mode) {
					logging::warn("multiple {}.sort group values, using last value={}", label, value);
				}
				spec.group = mode;
				group_set = true;
				any_valid = true;
			} else if (value == "time_asc" || value == "time_desc") {
				const bool desc = value == "time_desc";
				if (time_set && spec.time_desc != desc) {
					logging::warn("multiple {}.sort time values, using last value={}", label, value);
				}
				spec.has_time = true;
				spec.time_desc = desc;
				time_set = true;
				any_valid = true;
			} else {
				logging::warn("invalid {}.sort value, ignored value={}", label, raw);
			}
		}

		// 空 / 全部非法时回退到各自默认值（html: 目录优先+时间倒序，pdf: 文件优先+时间正序）。
		if (!any_valid) {
			return fallback;
		}

		// 未显式给出组顺序键时按 mixed 处理：不区分文件/目录，
		// 因此只设置 time_* 即为纯时间排序；只设置组键时不做时间二次排序。
		if (!group_set) {
			spec.group = camus::config::PDF_SORT_MIXED;
		}
		if (!time_set) {
			spec.has_time = false;
			spec.time_desc = false;
		}

		return spec;
	}

	// 同层节点比较：组顺序 → 时间方向 → 相对路径字典序兜底。
	bool sort_spec_less(
		const camus::catalog::catalog_node *a, const camus::catalog::catalog_node *b, const camus::sort_spec &spec
	)
	{
		if (spec.group != camus::config::PDF_SORT_MIXED && a->is_directory() != b->is_directory()) {
			return spec.group == camus::config::PDF_SORT_DIR_FIRST ? a->is_directory() : !a->is_directory();
		}

		if (spec.has_time && a->property.write_time != b->property.write_time) {
			return spec.time_desc ? a->property.write_time > b->property.write_time
								  : a->property.write_time < b->property.write_time;
		}

		return a->path.string() < b->path.string();
	}

	// 由相对路径派生的确定性 UUID（RFC 4122 v5 形式，基于 SHA1），
	// 保证路径不变时输出名稳定。
	std::string deterministic_uuid(const std::string &seed)
	{
		std::string hex = strings::sha1_hex(seed);
		hex.resize(32);
		hex[12] = '5';
		static constexpr char variant[] = "89ab";
		const char c = hex[16];
		const int value = c >= 'a' ? c - 'a' + 10 : c - '0';
		hex[16] = variant[value & 0x3];
		return hex.substr(0, 8) + "-" + hex.substr(8, 4) + "-" + hex.substr(12, 4) + "-" + hex.substr(16, 4) + "-" +
			   hex.substr(20, 12);
	}

	// 校验 create-time：支持 YYYY-MM-DD 与 YYYY-MM-DD HH:MM:SS 两种格式。
	bool is_valid_datetime(const std::string &value)
	{
		std::string text = value;
		if (const auto comment = text.find('#'); comment != std::string::npos) {
			text = text.substr(0, comment);
		}
		text = strings::trim_space(text);
		if (text.empty()) {
			return false;
		}

		const bool with_time = text.find(' ') != std::string::npos;
		std::tm tm{};
		std::istringstream ss(text);
		ss >> std::get_time(&tm, with_time ? "%Y-%m-%d %H:%M:%S" : "%Y-%m-%d");
		if (ss.fail() || !ss.eof()) {
			return false;
		}

		if (tm.tm_mon < 0 || tm.tm_mon > 11 || tm.tm_mday < 1 || tm.tm_mday > 31) {
			return false;
		}

		if (with_time &&
			(tm.tm_hour < 0 || tm.tm_hour > 23 || tm.tm_min < 0 || tm.tm_min > 59 || tm.tm_sec < 0 || tm.tm_sec > 60)) {
			return false;
		}

		return true;
	}

	// --fix 生成标题时去掉文件名中的数字前缀（如 `01-` / `01 -`）并去除两端空格。
	std::string title_from_stem(const std::string &stem)
	{
		std::string value = strings::trim_space(stem);
		size_t index = 0;
		while (index < value.size() && std::isdigit(static_cast<unsigned char>(value[index])) != 0) {
			++index;
		}

		if (index == 0) {
			return value;
		}

		size_t cursor = index;
		while (cursor < value.size() && std::isspace(static_cast<unsigned char>(value[cursor])) != 0) {
			++cursor;
		}

		if (cursor < value.size() && value[cursor] == '-') {
			return strings::trim_space(value.substr(cursor + 1));
		}

		return value;
	}

	// 文件创建时间：macOS 使用 birth time，其它平台回退到修改时间。
	time_t file_creation_time(const std::filesystem::path &path)
	{
		struct stat st{};
		if (::stat(path.c_str(), &st) != 0) {
			return 0;
		}

#if defined(__APPLE__)
		return st.st_birthtimespec.tv_sec;
#else
		return st.st_mtim.tv_sec;
#endif
	}

	std::string path_to_file_url(const std::filesystem::path &path)
	{
		std::string url = "file://";
		const std::string value = path.string();
		for (const auto &part : strings::split(value, '/')) {
			if (!part.empty()) {
				url += "/" + strings::url_encode(part);
			}
		}

		return url.empty() ? "file:///" : url;
	}

	bool visible_in_toc(const camus::catalog::catalog_node &node)
	{
		return node.property.visibility != camus::catalog::hidden &&
			   node.property.visibility != camus::catalog::hidden_in_toc;
	}

	std::string html_escape(const std::string &value)
	{
		std::string out;
		out.reserve(value.size());
		for (const char c : value) {
			switch (c) {
			case '&':
				out += "&amp;";
				break;
			case '<':
				out += "&lt;";
				break;
			case '>':
				out += "&gt;";
				break;
			case '"':
				out += "&quot;";
				break;
			case '\'':
				out += "&#39;";
				break;
			default:
				out += c;
			}
		}

		return out;
	}

	std::filesystem::path find_pdf_theme_path(const std::string &name)
	{
		return camus::paths::find_local_or_resource(std::filesystem::path(CAMUS_PDF_THEME_DIR) / name);
	}

	std::string read_pdf_theme_file(const std::string &name, const bool required = true)
	{
		const std::filesystem::path relative = std::filesystem::path(CAMUS_PDF_THEME_DIR) / name;
		const std::filesystem::path path = find_pdf_theme_path(name);
		if (path.empty()) {
			if (required) {
				logging::fatal("read pdf theme content failed name={}", relative.string());
			}

			logging::debug("pdf theme content not found, skip name={}", relative.string());
			return "";
		}

		logging::debug("load pdf theme content name={}", relative.string());
		return filesystem::read_file(path);
	}

	// PDF 复用站点 assets/fonts：站点构建后已提升到 dest_dir/fonts，
	// 这里复制为 pdf_dir/fonts，与 HTML 使用统一的 fonts/... 相对路径。
	void copy_pdf_asset_fonts(const std::filesystem::path &dest_dir, const std::filesystem::path &pdf_dir)
	{
		const std::filesystem::path source = dest_dir / CAMUS_PDF_FONTS_DIR;
		std::error_code ec;
		if (!std::filesystem::is_directory(source, ec) || ec) {
			logging::debug("pdf asset fonts not found, skip copy path={}", source.string());
			return;
		}

		const std::filesystem::path target = pdf_dir / CAMUS_PDF_FONTS_DIR;
		std::filesystem::create_directories(target.parent_path());
		std::filesystem::copy(
			source,
			target,
			std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing
		);

		logging::debug("copy pdf asset fonts from={} to={}", source.string(), target.string());
	}

	// 把站点 assets/css/style.css 复制为 PDF 目录下的 assets.css，避免与 PDF 主题样式同名冲突。
	bool copy_pdf_asset_style(const std::filesystem::path &dest_dir, const std::filesystem::path &pdf_dir)
	{
		const std::filesystem::path source = dest_dir / "css" / "style.css";
		std::error_code ec;
		if (!std::filesystem::is_regular_file(source, ec) || ec) {
			logging::debug("pdf asset style not found, skip copy path={}", source.string());
			return false;
		}

		const std::filesystem::path target = pdf_dir / "assets.css";
		std::filesystem::copy_file(source, target, std::filesystem::copy_options::overwrite_existing, ec);
		if (ec) {
			logging::warn("pdf asset style copy failed source={} error={}", source.string(), ec.message());
			return false;
		}

		logging::debug("copy pdf asset style from={} to={}", source.string(), target.string());
		return true;
	}

	// 是否为 http(s) 远程地址。
	bool is_remote_url(const std::string &value)
	{
		const std::string lower = strings::to_lower(value);
		return lower.starts_with("http://") || lower.starts_with("https://");
	}

	// 将 URL 拆为 origin（含协议与域名）与 path 两部分。
	bool split_remote_url(const std::string &url, std::string &origin, std::string &path)
	{
		const auto scheme_end = url.find("://");
		if (scheme_end == std::string::npos) {
			return false;
		}

		const auto host_start = scheme_end + 3;
		const auto path_start = url.find('/', host_start);
		origin = url.substr(0, path_start);
		path = path_start == std::string::npos ? "/" : url.substr(path_start);
		return !origin.empty();
	}

	// 从 URL 路径推断图片扩展名，无法判断时回退 .png。
	std::string remote_image_extension(const std::string &url)
	{
		std::string value = url;
		if (const auto pos = value.find_first_of("?#"); pos != std::string::npos) {
			value = value.substr(0, pos);
		}

		const auto slash = value.find_last_of('/');
		const std::string name = slash == std::string::npos ? value : value.substr(slash + 1);
		const auto dot = name.find_last_of('.');
		if (dot == std::string::npos) {
			return ".png";
		}

		const std::string ext = name.substr(dot);
		if (ext.size() < 2 || ext.size() > 6) {
			return ".png";
		}

		for (std::size_t i = 1; i < ext.size(); ++i) {
			if (std::isalnum(static_cast<unsigned char>(ext[i])) == 0) {
				return ".png";
			}
		}

		return ext;
	}

	// 下载远程图片到本地文件；失败返回 false 并清理残留文件。
	bool download_remote_image(const std::string &url, const std::filesystem::path &dest)
	{
		std::string origin;
		std::string path;
		if (!split_remote_url(url, origin, path)) {
			return false;
		}

		httplib::Client client(origin);
		client.set_connection_timeout(10);
		client.set_read_timeout(60);
		client.set_follow_location(true);
		// 伪装为真实浏览器加载图片的请求头，降低被 CDN / 防盗链拦截的概率。
		client.set_default_headers({
			{"User-Agent", IMAGE_USER_AGENT},
			{"Accept", "image/avif,image/webp,image/apng,image/svg+xml,image/*,*/*;q=0.8"},
			{"Accept-Language", "zh-CN,zh;q=0.9,en;q=0.8"},
			{"Cache-Control", "no-cache"},
			{"Pragma", "no-cache"},
			{"Referer", origin + "/"},
			{"Sec-Fetch-Dest", "image"},
			{"Sec-Fetch-Mode", "no-cors"},
			{"Sec-Fetch-Site", "cross-site"},
			{"Upgrade-Insecure-Requests", "1"},
		});

		std::error_code ec;
		std::filesystem::create_directories(dest.parent_path(), ec);
		std::ofstream out(dest, std::ios::binary | std::ios::trunc);
		if (!out) {
			return false;
		}

		const auto response = client.Get(path, [&](const char *data, const std::size_t length) -> bool {
			out.write(data, static_cast<std::streamsize>(length));
			return static_cast<bool>(out);
		});

		out.close();

		if (!response || response->status != 200 || !out || !std::filesystem::exists(dest, ec) ||
			std::filesystem::file_size(dest, ec) == 0) {
			std::filesystem::remove(dest, ec);
			return false;
		}

		return true;
	}

	// 由 pdf.engine 配置值生成稳定的缓存目录名（如 chrome / edge / 自定义路径的文件名）。
	std::string pdf_engine_cache_name(const std::string &engine)
	{
		std::string name = strings::to_lower(strings::trim_space(engine));
		if (name.contains('/')) {
			name = std::filesystem::path(name).filename().string();
		}

		std::string out;
		out.reserve(name.size());
		for (const char c : name) {
			if (std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '-' || c == '_' || c == '.') {
				out.push_back(c);
			} else {
				out.push_back('_');
			}
		}

		return out.empty() ? "chrome" : out;
	}

	// 解码 URL 路径中的百分号转义（不处理 '+'，路径中 '+' 为字面量）。
	std::string url_decode(const std::string &value)
	{
		std::string out;
		out.reserve(value.size());
		for (std::size_t i = 0; i < value.size(); ++i) {
			if (value[i] == '%' && i + 2 < value.size() &&
				std::isxdigit(static_cast<unsigned char>(value[i + 1])) != 0 &&
				std::isxdigit(static_cast<unsigned char>(value[i + 2])) != 0) {
				out.push_back(static_cast<char>(std::stoi(value.substr(i + 1, 2), nullptr, 16)));
				i += 2;
				continue;
			}

			out.push_back(value[i]);
		}

		return out;
	}

	// 将单个路径片段规范为安全文件名，避免解码后出现目录穿越字符。
	std::string sanitize_path_segment(const std::string &value)
	{
		std::string out;
		out.reserve(value.size());
		for (const char c : value) {
			if (c == '/' || c == '\\' || c == '\0') {
				out.push_back('_');
			} else {
				out.push_back(c);
			}
		}

		return out;
	}

	// 计算远程图片在 cache/images 下的本地路径：保留 host 与 URL 路径（去查询/锚点）。
	std::filesystem::path remote_image_cache_file(const std::string &url, const std::filesystem::path &images_dir)
	{
		std::string origin;
		std::string path;
		if (!split_remote_url(url, origin, path)) {
			return {};
		}

		if (const auto pos = path.find_first_of("?#"); pos != std::string::npos) {
			path = path.substr(0, pos);
		}

		while (path.size() > 1 && path.back() == '/') {
			path.pop_back();
		}

		std::string host = origin;
		if (const auto pos = host.find("://"); pos != std::string::npos) {
			host = host.substr(pos + 3);
		}

		std::string host_dir;
		host_dir.reserve(host.size());
		for (const char c : host) {
			if (std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '.' || c == '-' || c == '_') {
				host_dir.push_back(c);
			} else {
				host_dir.push_back('_');
			}
		}

		std::filesystem::path result = images_dir;
		if (!host_dir.empty()) {
			result /= host_dir;
		}

		bool has_segment = false;
		for (const auto &raw : strings::split(url_decode(path), '/')) {
			const std::string segment = sanitize_path_segment(raw);
			if (segment.empty() || segment == "." || segment == "..") {
				continue;
			}

			result /= segment;
			has_segment = true;
		}

		if (!has_segment) {
			result /= std::format("{}{}", strings::make_hash(url), remote_image_extension(url));
		}

		return result;
	}

	// 计算从 base 目录到 file 的相对 URL 路径（逐段百分号编码，保留 ../）。
	std::string relative_url_path(const std::filesystem::path &file, const std::filesystem::path &base)
	{
		std::error_code ec;
		const std::filesystem::path relative = std::filesystem::relative(file, base, ec);
		if (ec) {
			return {};
		}

		std::string out;
		for (const auto &part : strings::split(relative.generic_string(), '/')) {
			if (part.empty()) {
				continue;
			}

			if (!out.empty()) {
				out.push_back('/');
			}

			out += strings::url_encode(part);
		}

		return out;
	}

	// 是否处于 CI 环境（GitHub Actions / GitLab CI 等）。CI 的图片缓存通常是冷启动，
	// 串行下载比浏览器并发加载更慢，因此跳过本地化。
	bool running_in_ci()
	{
		const auto truthy = [](const char *name) {
			const char *value = std::getenv(name);
			if (value == nullptr) {
				return false;
			}

			const std::string normalized = strings::to_lower(strings::trim_space(value));
			return !(
				normalized.empty() || normalized == "0" || normalized == "false" || normalized == "no" ||
				normalized == "off"
			);
		};

		return truthy("GITHUB_ACTIONS") || truthy("GITLAB_CI") || truthy("CI");
	}

	// 给 PDF 中的代码块逐行加行号（仅处理 PDF 中间 HTML，不影响站点输出）。
	void add_pdf_code_line_numbers(std::string &html)
	{
		const std::regex pattern(R"RE(<pre([^>]*)><code([^>]*)>([\s\S]*?)</code></pre>)RE");
		std::string output;
		output.reserve(html.size());

		std::size_t cursor = 0;
		for (auto it = std::sregex_iterator(html.begin(), html.end(), pattern); it != std::sregex_iterator(); ++it) {
			const std::smatch &match = *it;
			output.append(html, cursor, match.position() - cursor);
			cursor = match.position() + match.length();

			std::string code = strings::replace(match[3].str(), "\r\n", "\n");
			if (!code.empty() && code.back() == '\n') {
				code.pop_back();
			}

			output += "<pre" + match[1].str() + "><code" + match[2].str() + ">";
			std::size_t start = 0;
			while (true) {
				const std::size_t newline = code.find('\n', start);
				const std::string line =
					newline == std::string::npos ? code.substr(start) : code.substr(start, newline - start);
				output += "<span class=\"pdf-code-line\">" + line + "</span>";
				if (newline == std::string::npos) {
					break;
				}
				start = newline + 1;
			}
			output += "</code></pre>";
		}

		output.append(html, cursor, std::string::npos);
		html = std::move(output);
	}

	// 把 HTML 中的远程图片提前下载到 cache/images，并把 src 改写为相对 pdf 目录的本地路径。
	// 已存在的缓存文件直接复用；下载失败时保留原 URL，避免中断构建。
	void localize_pdf_images(
		std::string &html, const std::filesystem::path &images_dir, const std::filesystem::path &pdf_dir
	)
	{
		// 仅匹配 <img> 标签内的远程 src，保留标签其余属性。
		const std::regex pattern(R"RE((<img\b[^>]*?\bsrc=")(https?://[^"]+)("))RE", std::regex::icase);

		struct download_task {
			std::string url;
			std::filesystem::path cache_file;
		};

		// 第一遍：按 URL 去重，命中缓存的直接解析，其余收集为下载任务。
		std::map<std::string, std::string> resolved;
		std::vector<std::string> urls;
		std::set<std::string> seen;
		for (auto it = std::sregex_iterator(html.begin(), html.end(), pattern); it != std::sregex_iterator(); ++it) {
			std::string url = (*it)[2].str();
			url = strings::replace(url, "&amp;", "&");
			if (seen.insert(url).second) {
				urls.push_back(url);
			}
		}

		// 同一 cache 文件（例如仅查询串不同的 URL）只下载一次，避免并发写同一文件。
		struct deferred_url {
			std::string url;
			std::size_t task_index;
		};

		std::vector<download_task> tasks;
		std::vector<deferred_url> deferred;
		std::map<std::filesystem::path, std::size_t> task_by_file;
		std::error_code ec;
		for (const auto &url : urls) {
			const std::filesystem::path cache_file = remote_image_cache_file(url, images_dir);
			std::error_code size_ec;
			const auto size = cache_file.empty() ? 0 : std::filesystem::file_size(cache_file, size_ec);
			if (!cache_file.empty() && !size_ec && size > 0) {
				resolved[url] = relative_url_path(cache_file, pdf_dir);
				continue;
			}

			if (cache_file.empty()) {
				resolved[url] = "";
				continue;
			}

			if (const auto found = task_by_file.find(cache_file); found != task_by_file.end()) {
				deferred.push_back({url, found->second});
				continue;
			}

			std::filesystem::create_directories(cache_file.parent_path(), ec);
			task_by_file[cache_file] = tasks.size();
			tasks.push_back({url, cache_file});
		}

		// 第二遍（并发）：按实际任务数启动线程，上限默认 6，可由环境变量覆盖。
		std::vector<std::string> results(tasks.size());
		const std::size_t worker_count = std::min<std::size_t>(pdf_image_download_concurrency(), tasks.size());
		if (worker_count > 0) {
			std::atomic<std::size_t> next{0};
			std::vector<std::thread> threads;
			threads.reserve(worker_count);
			for (std::size_t i = 0; i < worker_count; ++i) {
				threads.emplace_back([&]() {
					while (true) {
						const std::size_t index = next.fetch_add(1);
						if (index >= tasks.size()) {
							break;
						}

						logging::info("downloading pdf image url={}", tasks[index].url);
						if (download_remote_image(tasks[index].url, tasks[index].cache_file)) {
							results[index] = relative_url_path(tasks[index].cache_file, pdf_dir);
						}
					}
				});
			}

			for (auto &thread : threads) {
				thread.join();
			}
		}

		for (std::size_t i = 0; i < tasks.size(); ++i) {
			resolved[tasks[i].url] = results[i];
			if (results[i].empty()) {
				logging::warn("pdf image download failed, keep remote url={}", tasks[i].url);
			}
		}

		for (const auto &item : deferred) {
			resolved[item.url] = results[item.task_index];
			if (results[item.task_index].empty()) {
				logging::warn("pdf image download failed, keep remote url={}", item.url);
			}
		}

		// 第三遍：替换 src；未命中缓存 / 下载失败时保留原始远程 URL。
		std::string output;
		output.reserve(html.size());
		std::size_t cursor = 0;
		for (auto it = std::sregex_iterator(html.begin(), html.end(), pattern); it != std::sregex_iterator(); ++it) {
			const std::smatch &match = *it;
			output.append(html, cursor, match.position() - cursor);
			cursor = match.position() + match.length();

			std::string url = match[2].str();
			url = strings::replace(url, "&amp;", "&");

			std::string replacement;
			if (const auto found = resolved.find(url); found != resolved.end()) {
				replacement = found->second;
			}

			output += match[1].str();
			output += replacement.empty() ? match[2].str() : replacement;
			output += match[3].str();
		}

		output.append(html, cursor, std::string::npos);
		html = std::move(output);
	}

	// 解析 PDF 封面图：绝对路径直接使用；相对路径依次按 camus.yaml 所在目录（workdir）、
	// 源目录与站点 assets 目录尝试，命中第一个普通文件。返回空表示未找到。
	std::filesystem::path resolve_cover_image(
		const std::filesystem::path &workdir, const std::filesystem::path &source_dir,
		const std::filesystem::path &assets_dir, const std::string &cover_image,
		std::vector<std::filesystem::path> *attempted = nullptr
	)
	{
		const std::filesystem::path raw = strings::trim_space(cover_image);
		if (raw.empty()) {
			return {};
		}

		std::vector<std::filesystem::path> candidates;
		if (raw.is_absolute()) {
			candidates.push_back(raw);
		} else {
			candidates.push_back(workdir / raw);

			if (!source_dir.empty()) {
				candidates.push_back(source_dir / raw);
			}

			if (!assets_dir.empty()) {
				candidates.push_back(assets_dir / raw);
			}
		}

		for (const auto &candidate : candidates) {
			std::error_code ec;
			if (std::filesystem::is_regular_file(candidate, ec) && !ec) {
				return candidate;
			}

			if (attempted != nullptr) {
				attempted->push_back(candidate);
			}
		}

		return {};
	}

	std::string normalize_pdf_font_size(const std::string &raw)
	{
		const std::string default_size = camus::config::pdf_page_font_size_default;
		const std::string value = strings::trim_space(raw);
		if (value.empty()) {
			return default_size;
		}

		constexpr const char *unit = "pt";
		const std::size_t unit_size = 2;
		bool valid = value.size() > unit_size && value.ends_with(unit);
		if (valid) {
			const std::string number = value.substr(0, value.size() - unit_size);
			std::size_t consumed = 0;
			try {
				const double parsed = std::stod(number, &consumed);
				valid = consumed == number.size() && parsed > 0 && std::isfinite(parsed);
			} catch (...) {
				valid = false;
			}
		}

		if (!valid) {
			logging::warn("invalid pdf.page.font_size '{}', only pt is supported, fallback to {}", value, default_size);
			return default_size;
		}

		return value;
	}

	// 严格的 UTF-8 解码：非法序列返回 U+FFFD 并前进一个字节。
	std::uint32_t decode_utf8(const std::string_view text, std::size_t &index)
	{
		const auto lead = static_cast<unsigned char>(text[index]);
		if (lead < 0x80) {
			++index;
			return lead;
		}

		int length = 0;
		std::uint32_t code = 0;
		if ((lead & 0xE0) == 0xC0) {
			length = 2;
			code = lead & 0x1F;
		} else if ((lead & 0xF0) == 0xE0) {
			length = 3;
			code = lead & 0x0F;
		} else if ((lead & 0xF8) == 0xF0) {
			length = 4;
			code = lead & 0x07;
		} else {
			++index;
			return 0xFFFD;
		}

		if (index + static_cast<std::size_t>(length) > text.size()) {
			index = text.size();
			return 0xFFFD;
		}

		for (int i = 1; i < length; ++i) {
			const auto next = static_cast<unsigned char>(text[index + static_cast<std::size_t>(i)]);
			if ((next & 0xC0) != 0x80) {
				++index;
				return 0xFFFD;
			}

			code = (code << 6) | (next & 0x3F);
		}

		index += static_cast<std::size_t>(length);
		return code;
	}

	bool is_cjk_ideograph(const std::uint32_t code)
	{
		return (code >= 0x3400 && code <= 0x4DBF) || (code >= 0x4E00 && code <= 0x9FFF) ||
			   (code >= 0xF900 && code <= 0xFAFF) || (code >= 0x20000 && code <= 0x2FA1F) ||
			   (code >= 0x30000 && code <= 0x3134F);
	}

	bool is_cjk_punctuation(const std::uint32_t code)
	{
		// CJK 符号与标点（排除 U+3000 全角空格）、全角标点、常见中文引号/破折号/省略号/间隔号。
		return (code >= 0x3001 && code <= 0x303F) || (code >= 0xFF01 && code <= 0xFF0F) ||
			   (code >= 0xFF1A && code <= 0xFF20) || (code >= 0xFF3B && code <= 0xFF40) ||
			   (code >= 0xFF5B && code <= 0xFF65) || (code >= 0x2018 && code <= 0x201F) || code == 0x00B7 ||
			   code == 0x2014 || code == 0x2026;
	}

	// 返回中文占比（%）：汉字与中文标点计入中文，ASCII 字母计入非中文；空白、数字、其它符号忽略。
	double chinese_ratio(const std::string_view text)
	{
		long long cn = 0;
		long long en = 0;
		for (std::size_t i = 0; i < text.size();) {
			const std::uint32_t code = decode_utf8(text, i);
			if (is_cjk_ideograph(code) || is_cjk_punctuation(code)) {
				++cn;
			} else if (code < 0x80 && std::isalpha(static_cast<unsigned char>(code)) != 0) {
				++en;
			}
		}

		return cn + en > 0 ? 100.0 * static_cast<double>(cn) / static_cast<double>(cn + en) : 0.0;
	}

	std::string pdf_page_style(const camus::config::pdf_page_conf &page, const std::string &font_size)
	{
		std::string size = strings::trim_space(page.size);
		std::string margin = strings::trim_space(page.margin);
		if (size.empty()) {
			size = camus::config::pdf_page_size_default;
		}

		if (margin.empty()) {
			margin = camus::config::pdf_page_margin_default;
		}

		// 封面使用独立的命名页（margin: 0），这里同步使用配置的页面尺寸，
		// 否则会在全局尺寸之外继续沿用主题里硬编码的 A4。
		return "\n:root { --pdf-font-size: " + font_size + "; }\n@page { size: " + size + "; margin: " + margin +
			   "; }\n@page cover { size: " + size + "; margin: 0; }\n";
	}

	std::string normalize_search_text(std::string value)
	{
		value = strings::replace(value, "\t", " ");
		value = strings::replace(value, "\r", " ");
		value = strings::replace(value, "\n", " ");
		return strings::trim_space(value);
	}

	std::string gzip_compress(const std::string &input)
	{
		z_stream stream{};
		if (deflateInit2(&stream, Z_BEST_COMPRESSION, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
			return {};
		}

		stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(input.data()));
		stream.avail_in = static_cast<uInt>(input.size());

		std::string output;
		char buffer[16384];
		int status = Z_OK;
		do {
			stream.next_out = reinterpret_cast<Bytef *>(buffer);
			stream.avail_out = sizeof(buffer);
			status = deflate(&stream, Z_FINISH);
			const std::size_t produced = sizeof(buffer) - stream.avail_out;
			if (produced > 0) {
				output.append(buffer, produced);
			}
		} while (status == Z_OK);

		deflateEnd(&stream);
		if (status != Z_STREAM_END) {
			return {};
		}

		// 简单转译，避免直接下载后按普通 gzip 解出整站文本。
		for (char &byte : output) {
			byte = static_cast<char>(static_cast<unsigned char>(byte) ^ 0x5A);
		}

		return output;
	}

	// 本地时间格式化：构建时间用本地时区显示更直观
	// （functions::format_time_t 按 UTC 输出，文章时间沿用该口径）。
	std::string local_time_text(const time_t value)
	{
		if (value <= 0) {
			return "-";
		}

		std::tm tm{};
		localtime_r(&value, &tm);

		char buffer[32] = {};
		if (std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", &tm) == 0) {
			return "-";
		}

		return buffer;
	}

	// 注册模板回调：prefix_provider 返回当前生效的 public_url.path_prefix。
	// 主线程用实时配置，PDF 后台线程用快照值，两者互不影响。
	void setup_inja(inja::Environment &inja, const std::function<std::filesystem::path()> &prefix_provider)
	{
		inja.add_callback("format_datetime", 1, [](const inja::Arguments &args) {
			const int unix_ts = args.at(0)->get<int>();
			return functions::format_time_t(unix_ts);
		});

		inja.add_callback("format_date", 1, [](const inja::Arguments &args) {
			const int unix_ts = args.at(0)->get<int>();
			return functions::format_time_t(unix_ts, "%Y-%m-%d");
		});

		inja.add_callback("with_prefix", 1, [prefix_provider](const inja::Arguments &args) {
			const std::string name = args.at(0)->get<std::string>();
			return filesystem::clean_path(name, prefix_provider().string());
		});
	}
} // namespace

namespace camus
{
	// PDF 构建：只依赖上下文快照，可在后台线程执行，不与主线程共享可变状态。
	static pdf_result build_pdf(pdf_context &ctx);

	void writer::run_only_live(const std::function<void()> &func) const
	{
		if (cmd_.dryrun) {
			return;
		}

		func();
	}

	void writer::add_write(const std::filesystem::path &path, std::string_view content)
	{
		if (cmd_.dryrun && !capture_writes_) {
			return;
		}

		// 统一为绝对路径，避免相对/绝对路径指向同一文件时重复检测失效
		const std::filesystem::path target =
			path.is_absolute() ? path.lexically_normal() : std::filesystem::absolute(path).lexically_normal();

		if (pending_writes_.contains(target)) {
			logging::fatal("output file already queued dest={}", target.string());
		}

		pending_writes_[target] = content;
	}

	void writer::flush_writes()
	{
		if (cmd_.dryrun) {
			// 干跑不落盘；--check 需要保留待写内容用于产物清单，其余场景直接丢弃。
			if (!capture_writes_) {
				pending_writes_.clear();
			}

			return;
		}

		for (const auto &[path, content] : pending_writes_) {
			std::filesystem::create_directories(path.parent_path());

			std::string data(content);
			if (cmd_.watch && path.extension() == ".html") {
				inject_watch_script(data);
			}

			filesystem::write_file(path, data);
		}

		pending_writes_.clear();
	}

	void writer::inject_watch_script(std::string &html) const
	{
		const std::string src = filesystem::clean_path("/js/watch.js", conf_.camus().public_url.path_prefix);
		const std::string tag = "<script src=\"" + src + "\"></script>";

		// 优先插到 </body> 之前；模板没有 body 结束时追加到文末。
		const auto pos = html.find("</body>");
		if (pos == std::string::npos) {
			html += "\n" + tag + "\n";
			return;
		}

		html.insert(pos, tag + "\n");
	}

	void writer::ensure_watch_script() const
	{
		if (!cmd_.watch || cmd_.dryrun) {
			return;
		}

		const std::filesystem::path target = conf_.camus().dest_dir() / "js" / "watch.js";
		std::error_code ec;
		if (std::filesystem::exists(target, ec) && !ec) {
			return;
		}

		// 本地 assets 未提供 watch.js 时，从数据目录补齐，保证控制面板可用。
		const std::filesystem::path source = paths::find_resource(std::filesystem::path("assets") / "js" / "watch.js");
		if (source.empty()) {
			logging::warn("watch script not found, control panel unavailable name=assets/js/watch.js");
			return;
		}

		std::filesystem::create_directories(target.parent_path(), ec);
		if (ec) {
			logging::warn("watch script copy failed target={} error={}", target.string(), ec.message());
			return;
		}

		std::filesystem::copy_file(source, target, std::filesystem::copy_options::overwrite_existing, ec);
		if (ec) {
			logging::warn("watch script copy failed target={} error={}", target.string(), ec.message());
			return;
		}

		logging::debug("watch script copied source={} target={}", source.string(), target.string());
	}

	pdf_context writer::make_pdf_snapshot()
	{
		pdf_context ctx;
		ctx.conf = conf_.camus();
		ctx.public_json = conf_.json();
		ctx.cmd = cmd_;

		// 目录树快照：后台线程不再读取主线程的目录树。
		ctx.catalog = catalog_;

		// PDF 不需要渲染后的正文 HTML，清空以降低快照内存占用。
		catalog::traverse_catalog_tree(ctx.catalog, [](catalog::catalog_node &node, int) {
			node.render_data_.page.contents.clear();
		});

		// 独立模板引擎：回调只依赖快照，不引用主线程状态。
		const std::filesystem::path prefix = ctx.conf.public_url.path_prefix;
		setup_inja(ctx.inja, [prefix]() { return prefix; });

		// 远程封面：主线程的临时文件在构建结束就会被删除，
		// 这里复制一份交给后台线程，避免与主线程争用同一个文件。
		if (!remote_cover_path_.empty()) {
			const std::filesystem::path snapshot =
				std::filesystem::temp_directory_path() /
				std::format("camus-pdf-cover-{}{}", getpid(), remote_cover_path_.extension().string());
			std::error_code ec;
			std::filesystem::copy_file(
				remote_cover_path_,
				snapshot,
				std::filesystem::copy_options::overwrite_existing,
				ec
			);
			if (ec) {
				logging::warn(
					"pdf cover snapshot failed source={} error={}",
					remote_cover_path_.string(),
					ec.message()
				);
			} else {
				ctx.cover_path = snapshot;
			}
		}

		return ctx;
	}

	void writer::start_pdf_build()
	{
		if (pdf_running_.exchange(true)) {
			logging::debug("pdf build already running, skip");
			return;
		}

		std::unique_ptr<pdf_context> ctx;
		{
			// 快照需要读取主线程状态（配置 / 目录树），与 HTML 构建互斥。
			std::lock_guard guard(build_mutex_);
			ctx = std::make_unique<pdf_context>(make_pdf_snapshot());
		}

		{
			std::lock_guard guard(status_mutex_);
			status_.pdf_status = watch_status::PDF_RUNNING;
			status_.pdf_error.clear();
		}

		{
			std::lock_guard guard(pdf_thread_mutex_);
			if (pdf_thread_.joinable()) {
				pdf_thread_.join();
			}

			pdf_thread_ = std::thread([this, ctx = std::move(ctx)]() {
				pdf_result result;
				try {
					result = build_pdf(*ctx);
				} catch (const std::exception &e) {
					result.error = e.what();
					logging::error("pdf build failed error={}", e.what());
				}

				// 后台线程下载的封面副本由本次构建独占，结束后清理。
				if (!ctx->cover_path.empty()) {
					std::error_code ec;
					std::filesystem::remove(ctx->cover_path, ec);
				}

				{
					std::lock_guard guard(status_mutex_);
					++status_.pdf_seq;
					status_.pdf_time = std::time(nullptr);
					status_.pdf_elapsed = result.elapsed;
					status_.pdf_articles = result.articles;
					status_.pdf_pages = result.pages;
					status_.pdf_error = result.error;
					status_.pdf_status = result.success ? watch_status::PDF_DONE : watch_status::PDF_FAILED;
					if (result.success) {
						status_.pdf_file = result.path.filename().string();
						status_.pdf_path = result.path.string();
					}
				}

				// html.copy_pdf：把 PDF 复制到 HTML 输出根目录（与 HTML 构建互斥）。
				if (result.success) {
					std::lock_guard guard(build_mutex_);
					if (conf_.camus().html.copy_pdf) {
						const std::filesystem::path target = conf_.camus().dest_dir() / result.path.filename();
						std::error_code copy_ec;
						std::filesystem::create_directories(target.parent_path(), copy_ec);
						if (std::filesystem::copy_file(
								result.path,
								target,
								std::filesystem::copy_options::overwrite_existing,
								copy_ec
							)) {
							logging::info("pdf copied to html dest={}", target.string());
						} else {
							logging::warn(
								"pdf copy to html failed source={} target={} error={}",
								result.path.string(),
								target.string(),
								copy_ec.message()
							);
						}
					}
				}

				pdf_running_ = false;
			});
		}
	}

	void writer::wait_pdf_build()
	{
		std::lock_guard guard(pdf_thread_mutex_);
		if (pdf_thread_.joinable()) {
			pdf_thread_.join();
		}
	}

	void writer::register_watch_api()
	{
		// 控制面板接口放在 /__camus/ 前缀下，用 pre-routing 拦截，
		// 避免与静态资源挂载点（/）冲突。
		static const std::string api_prefix = "/__camus/";

		watch_server_.set_pre_routing_handler([this](const httplib::Request &req, httplib::Response &res) {
			if (!req.path.starts_with(api_prefix)) {
				return httplib::Server::HandlerResponse::Unhandled;
			}

			const std::string action = req.path.substr(api_prefix.size());
			res.set_header("Cache-Control", "no-store");

			if (req.method == "GET" && action == "status") {
				res.set_content(watch_status_json().dump(), "application/json");
				return httplib::Server::HandlerResponse::Handled;
			}

			if (req.method == "POST" && action == "build") {
				// 立即构建：由监听主循环执行，避免与主循环的构建并发。
				manual_build_requested_ = true;
				res.set_content(watch_status_json().dump(), "application/json");
				return httplib::Server::HandlerResponse::Handled;
			}

			if (req.method == "POST" && action == "pdf") {
				// 立即重建 PDF：后台线程执行，主循环负责派发。
				manual_pdf_requested_ = true;
				res.set_content(watch_status_json().dump(), "application/json");
				return httplib::Server::HandlerResponse::Handled;
			}

			if (req.method == "POST" && action == "pdf/view") {
				const std::string url = export_pdf_to_html();
				nlohmann::json data{{"ok", !url.empty()}, {"url", url}};
				if (url.empty()) {
					data["error"] = "pdf not available";
					res.status = 404;
				}

				res.set_content(data.dump(), "application/json");
				return httplib::Server::HandlerResponse::Handled;
			}

			if (req.method == "GET" && action == "stats") {
				// 内容统计：按需扫描源文件，与 --stats 同一套统计逻辑。
				stats::report result;
				std::string error;
				if (!stats::collect(cmd_.workdir, "", {}, result, error)) {
					nlohmann::json data{{"ok", false}, {"error", error}};
					res.status = 500;
					res.set_content(data.dump(), "application/json");
					return httplib::Server::HandlerResponse::Handled;
				}

				res.set_content(stats::to_json(result).dump(), "application/json");
				return httplib::Server::HandlerResponse::Handled;
			}

			res.status = 404;
			res.set_content(R"({"error":"not found"})", "application/json");
			return httplib::Server::HandlerResponse::Handled;
		});
	}

	nlohmann::json writer::watch_status_json()
	{
		watch_status snapshot;
		{
			std::lock_guard guard(status_mutex_);
			snapshot = status_;
		}

		const auto time_text = [](const time_t value) { return local_time_text(value); };

		const char *pdf_state = "idle";
		switch (snapshot.pdf_status) {
		case watch_status::PDF_RUNNING:
			pdf_state = "running";
			break;
		case watch_status::PDF_DONE:
			pdf_state = "done";
			break;
		case watch_status::PDF_FAILED:
			pdf_state = "failed";
			break;
		default:
			pdf_state = "idle";
			break;
		}

		nlohmann::json json;
		json["version"] = PROJECT_VERSION;
		json["html"] = {
			{"seq", snapshot.html_seq},
			{"time", time_text(snapshot.html_time)},
			{"timestamp", static_cast<int64_t>(snapshot.html_time)},
			{"elapsed", snapshot.html_elapsed},
			{"files", snapshot.html_files},
			{"bytes", snapshot.html_bytes},
			{"articles", snapshot.html_articles},
			{"words", snapshot.html_words},
		};
		json["pdf"] = {
			{"seq", snapshot.pdf_seq},
			{"state", pdf_state},
			{"time", time_text(snapshot.pdf_time)},
			{"timestamp", static_cast<int64_t>(snapshot.pdf_time)},
			{"elapsed", snapshot.pdf_elapsed},
			{"articles", snapshot.pdf_articles},
			{"pages", snapshot.pdf_pages},
			{"file", snapshot.pdf_file},
			{"error", snapshot.pdf_error},
		};

		return json;
	}

	std::string writer::export_pdf_to_html()
	{
		std::string source;
		std::string name;
		{
			std::lock_guard guard(status_mutex_);
			if (status_.pdf_status != watch_status::PDF_DONE) {
				return {};
			}

			source = status_.pdf_path;
			name = status_.pdf_file;
		}

		if (source.empty() || name.empty()) {
			return {};
		}

		std::error_code ec;
		if (!std::filesystem::exists(source, ec) || ec) {
			logging::warn("pdf not found, cannot export source={}", source);
			return {};
		}

		std::filesystem::path target;
		{
			// 与 HTML 构建互斥：避免输出目录清理与复制同时发生，
			// 同时避免与主线程的配置重载并发读取。
			std::lock_guard guard(build_mutex_);
			target = conf_.camus().dest_dir() / name;
			std::filesystem::create_directories(target.parent_path(), ec);
			if (ec ||
				!std::filesystem::copy_file(source, target, std::filesystem::copy_options::overwrite_existing, ec) ||
				ec) {
				logging::warn(
					"pdf export to html failed source={} target={} error={}",
					source,
					target.string(),
					ec.message()
				);
				return {};
			}
		}

		logging::info("pdf copied to html dest={}", target.string());
		return "/" + strings::url_encode(name);
	}

	void writer::emit_article()
	{
		resolve_directory_routes();
		parse_article_frontmatter();
		prepare_output_dir();
		// 必须在生成 TOC 与统计数据前完成：计算目录属性、清理隐藏/无效节点
		finalize_directory_properties();

		auto articles = collect_articles();
		assign_output_names(articles);
		fill_article_nav(articles);

		const std::filesystem::path out_dir = std::filesystem::relative(conf_.camus().dest_dir(), cmd_.workdir);
		auto toc_items = build_toc_items();

		article_stats all_stats{};
		all_stats.min_time = std::numeric_limits<time_t>::max();
		std::unordered_map<std::string, article_stats> stats;
		stats["all"] = all_stats;

		for (auto *article : articles) {
			// 监听模式下收到中断信号时提前结束渲染：否则大站点的构建会拖慢 Ctrl+C 的响应。
			if (signals::interrupted()) {
				break;
			}

			render_single_article(*article, toc_items, stats, out_dir);
		}

		render_stats_page(stats, toc_items);

		// 文章总字数（站点统计口径）供控制面板展示内容统计
		content_words_ = stats["all"].words;
	}

	void writer::resolve_directory_routes()
	{
		catalog::traverse_catalog_tree(catalog_, [&](catalog::catalog_node &node, const int depth) {
			if (!node.is_directory()) {
				return;
			}

			node.path_prefix = conf_.camus().public_url.path_prefix;

			if (depth == 0) {
				node.property.external_path = node.path;
				node.property.display_name = node.path.filename();
			}

			if (const auto route = conf_.match_route(node.path)) {
				if (!route->title.empty()) {
					node.property.display_name = route->title;
				}

				if (!route->subtitle.empty()) {
					node.property.subtitle = route->subtitle;
				}

				if (!route->description.empty()) {
					node.property.description = route->description;
				}
			}

			// transfers 在全部路由中匹配，从而支持 source 指向路由下的子目录
			if (const std::filesystem::path tr_path = conf_.match_transfer(node.path); !tr_path.empty()) {
				node.property.external_path = tr_path;
			}

			// 子目录继承父目录的输出前缀，并追加自身目录名；文件直接继承父目录输出前缀。
			// 这样父目录的搬运（transfer）才能完整作用到所有后代。
			for (auto &c : node.children) {
				c.property.external_path =
					c.is_directory() ? node.property.external_path / c.path.filename() : node.property.external_path;
			}
		});
	}

	void writer::parse_article_frontmatter()
	{
		catalog::traverse_catalog_tree(catalog_, [&](catalog::catalog_node &node, int) {
			if (node.path.extension() != ".md") {
				return;
			}

			node.path_prefix = conf_.camus().public_url.path_prefix;

			YAML::Node params;
			if (!node.contents.empty() && strings::trim_space(node.contents.front()) == "---") {
				size_t end = 0;
				for (size_t i = 1; i < node.contents.size(); ++i) {
					if (is_front_matter_delimiter(node.contents[i])) {
						end = i;
						break;
					}
				}

				if (end == 0) {
					logging::fatal("failed to find front matter end file={}", node.path.string());
				}

				std::vector<std::string> front_lines;
				front_lines.reserve(end - 1);
				for (size_t i = 1; i < end; ++i) {
					front_lines.emplace_back(strings::trim_right(node.contents[i], "\r"));
				}

				try {
					params = parse_front_matter_yaml(strings::string_join(front_lines, "\n"));
				} catch (const std::exception &e) {
					logging::fatal("failed to parse front matter file={} error={}", node.path.string(), e.what());
				}

				// 丢弃开头到结尾分隔符（含）为止的整段，避免在正文中多出一条水平线
				node.contents.assign(node.contents.begin() + static_cast<std::ptrdiff_t>(end + 1), node.contents.end());
			}

			const auto read_scalar = [&params, &node](const char *key) -> std::string {
				if (!params || !params.IsMap()) {
					return "";
				}

				const YAML::Node value = params[key];
				if (!value || value.IsNull()) {
					return "";
				}

				if (!value.IsScalar()) {
					logging::warn("front matter field is not a scalar file={} key={}", node.path.string(), key);
					return "";
				}

				return strings::trim_space(value.as<std::string>());
			};

			const std::string visibility = read_scalar("visibility");
			if (visibility == "hidden") {
				node.property.visibility = catalog::hidden;
				return;
			}

			bool hidden_flag = false;
			for (auto it = node.contents.begin(); it != node.contents.end();) {
				if (*it == "--hidden-section-start") {
					hidden_flag = true;
					it = node.contents.erase(it);
					continue;
				}

				if (*it == "--hidden-section-end") {
					hidden_flag = false;
					it = node.contents.erase(it);
					continue;
				}

				if (hidden_flag) {
					it = node.contents.erase(it);
				} else {
					++it;
				}
			}

			if (const YAML::Node tags = params && params.IsMap() ? params["tags"] : YAML::Node();
				tags && !tags.IsNull()) {
				try {
					if (tags.IsSequence()) {
						node.property.tags.clear();
						for (const auto &item : tags) {
							if (!item.IsScalar()) {
								throw std::runtime_error("tag must be a scalar");
							}
							node.property.tags.emplace_back(strings::trim_space(item.as<std::string>()));
						}
					} else if (tags.IsScalar()) {
						// 兼容旧写法：tags 值为 JSON 数组字符串。
						nlohmann::json::parse(tags.as<std::string>()).get_to(node.property.tags);
					} else {
						throw std::runtime_error("tags must be a sequence");
					}
				} catch (const std::exception &e) {
					logging::fatal("parse article tags failed name={} error={}", node.path.string(), e.what());
				}
			}

			node.property.write_time = functions::datetime_to_unix(read_scalar("create-time"));
			if (node.property.write_time <= 0) {
				node.property.write_time = 0;
				struct stat fileStat{};
				if (stat((conf_.camus().source_dir / node.path).c_str(), &fileStat) == 0) {
					node.property.write_time = fileStat.st_mtime;
				} else {
					logging::warn("failed to stat {}", node.path.string());
				}
			}

			node.property.visibility = visibility == "hidden_in_toc" ? catalog::hidden_in_toc : catalog::open;

			// remark 字段默认忽略；仅在 build.with_remark 为 true 时读取。
			node.property.remark_text = conf_.camus().output.with_remark ? read_scalar("remark") : "";

			node.property.display_name = read_scalar("title");

			if (node.property.display_name.empty()) {
				node.property.display_name = node.path.stem();
			}

			node.property.display_name = strings::replace(
				conf_.render_var(node.property.display_name),
				std::map<std::string, std::string>{
					{"/", " "},
					{"\\", " "},
					{"'", " "},
					{"\"", " "},
					{"\n", " "},
					{"\r", " "},
				}
			);

			if (const std::string alias = read_scalar("short-path"); !alias.empty()) {
				const uint64_t hash = strings::make_hash(node.path);

				if (alias == "auto") {
					node.property.short_path = std::format("{:x}", hash % (UINT16_MAX * 2));
				} else {
					node.property.short_path = alias;
				}
			}
		});
	}

	void writer::prepare_output_dir() const
	{
		run_only_live([&]() {
			const uint32_t safe_limit = conf_.camus().safe_clean_limit();
			filesystem::empty_path(conf_.camus().dest_dir(), true, false, safe_limit);

			// 监听模式：PDF 目录只在首次构建时清理。
			// 之后 PDF 由控制面板手动重建，若每次构建都清理会删掉已生成的 PDF。
			if (!cmd_.watch || !pdf_auto_started_) {
				filesystem::empty_path(conf_.camus().pdf_dir(), true, false, safe_limit);
			}
		});
	}

	std::vector<catalog::catalog_node *> writer::collect_articles()
	{
		std::vector<catalog::catalog_node *> articles;
		catalog::traverse_catalog_tree(catalog_, [&](catalog::catalog_node &node, int) {
			if (node.path.extension() == ".md" && node.property.visibility != catalog::hidden) {
				articles.push_back(&node);
			}
		});

		std::ranges::sort(articles, [this](const catalog::catalog_node *a, const catalog::catalog_node *b) -> bool {
			return sort_spec_less(a, b, html_sort_spec_);
		});

		return articles;
	}

	void writer::assign_output_names(const std::vector<catalog::catalog_node *> &articles)
	{
		const std::string &mode = conf_.camus().output.filename_case;
		if (mode != "uuid" && mode != "sha1" && mode != "seq") {
			return;
		}

		// uuid / sha1 由相对路径确定性生成；seq 使用排序序号。
		const auto encode = [&mode](const std::string &relative_path) -> std::string {
			if (mode == "uuid") {
				return deterministic_uuid(relative_path);
			}
			return strings::sha1_hex(relative_path).substr(0, 12);
		};

		// 文章：全部扁平化到根目录。
		constexpr size_t seq_start = 1000;
		for (size_t i = 0; i < articles.size(); ++i) {
			const std::string name =
				mode == "seq" ? std::to_string(seq_start + i) : encode(articles[i]->path.generic_string());
			articles[i]->property.output_path = std::filesystem::path("/" + name + ".html");
		}

		// 目录页：同样扁平化到根目录；seq 使用 d+序号（按 html.sort 的目录先序）。
		size_t directory_seq = seq_start - 1;
		std::function<void(catalog::catalog_node &)> walk = [&](catalog::catalog_node &node) {
			std::vector<catalog::catalog_node *> children;
			children.reserve(node.children.size());
			for (auto &child : node.children) {
				children.push_back(&child);
			}

			std::ranges::sort(children, [this](const catalog::catalog_node *a, const catalog::catalog_node *b) {
				return sort_spec_less(a, b, html_sort_spec_);
			});

			for (auto *child : children) {
				if (!child->is_directory()) {
					continue;
				}

				++directory_seq;
				const std::string name =
					mode == "seq" ? "d" + std::to_string(directory_seq) : encode(child->path.generic_string());
				child->property.output_path = std::filesystem::path("/" + name + ".html");
				walk(*child);
			}
		};
		walk(catalog_);
	}

	void writer::fill_article_nav(std::vector<catalog::catalog_node *> &articles) const
	{
		for (int i = 0; i < articles.size(); ++i) {
			auto &node = *articles[i];

			if (i + 1 < articles.size()) {
				const std::string path =
					filesystem::clean_path(articles[i + 1]->link_url(), conf_.camus().public_url.path_prefix);
				node.render_data_.nav.next_path = path;
				node.render_data_.nav.next_title = articles[i + 1]->property.display_name;
				node.render_data_.nav.chapter_next_path = path;
				node.render_data_.nav.chapter_next_title = articles[i + 1]->property.display_name;
			}

			if (i > 0) {
				const std::string path =
					filesystem::clean_path(articles[i - 1]->link_url(), conf_.camus().public_url.path_prefix);
				node.render_data_.nav.prev_path = path;
				node.render_data_.nav.prev_title = articles[i - 1]->property.display_name;
				node.render_data_.nav.chapter_prev_path = path;
				node.render_data_.nav.chapter_prev_title = articles[i - 1]->property.display_name;
			}
		}
	}

	std::vector<nlohmann::json> writer::build_toc_items() const
	{
		std::vector<const catalog::catalog_node *> children;
		for (const auto &child : catalog_.children) {
			if (visible_in_toc(child)) {
				children.push_back(&child);
			}
		}

		std::ranges::sort(children, [this](const catalog::catalog_node *a, const catalog::catalog_node *b) -> bool {
			return sort_spec_less(a, b, html_sort_spec_);
		});

		std::vector<nlohmann::json> items;
		items.reserve(children.size());
		for (const auto *child : children) {
			items.push_back(nlohmann::json(*child));
		}

		return items;
	}

	std::vector<nlohmann::json> writer::build_chapter_items()
	{
		std::vector<const catalog::catalog_node *> articles;
		std::unordered_map<std::string, std::string> dir_titles;

		catalog::traverse_catalog_tree(catalog_, [&](catalog::catalog_node &node, int) {
			if (node.is_directory()) {
				dir_titles[node.path.string()] = node.property.display_name;
				return;
			}

			if (node.property.visibility != catalog::hidden) {
				articles.push_back(&node);
			}
		});

		// 与 html.sort 保持一致（默认时间倒序、同时间按源路径升序）。
		std::ranges::sort(articles, [this](const catalog::catalog_node *a, const catalog::catalog_node *b) {
			return sort_spec_less(a, b, html_sort_spec_);
		});

		std::vector<nlohmann::json> items;
		items.reserve(articles.size());

		for (const auto *article : articles) {
			nlohmann::json item;
			item["title"] = article->property.display_name;
			item["path"] = filesystem::clean_path(article->link_url(), conf_.camus().public_url.path_prefix);
			item["write_time"] = article->property.write_time;
			item["tags"] = article->property.tags;
			item["current"] = false;

			// volume_key 用于分组（目录路径），volume 为展示用标题。
			const std::string volume_key = article->path.parent_path().string();
			item["volume_key"] = volume_key;

			std::vector<std::string> volume_parts;
			for (std::string path = volume_key; !path.empty() && path != "/";
				 path = std::filesystem::path(path).parent_path().string()) {
				if (const auto it = dir_titles.find(path); it != dir_titles.end() && !it->second.empty()) {
					volume_parts.push_back(it->second);
				}
			}

			std::ranges::reverse(volume_parts);
			item["volume"] = strings::string_join(volume_parts, "·");

			items.push_back(std::move(item));
		}

		return items;
	}

	void writer::accumulate_article_stats(
		const catalog::catalog_node &node, const size_t word_count, const uint16_t read_mins,
		std::unordered_map<std::string, article_stats> &stats
	)
	{
		auto &all = stats["all"];
		all.max_time = std::max(all.max_time, node.property.write_time);
		all.min_time = std::min(all.min_time, node.property.write_time);
		all.articles++;
		all.words += word_count;
		all.read_mins += read_mins;
		all.tags.insert(node.property.tags.begin(), node.property.tags.end());

		if (const int year = utc_year(node.property.write_time); year > 1996 && year < 2200) {
			const std::string year_name = std::to_string(year);
			auto &yr = stats[year_name];
			if (yr.min_time == 0) {
				yr.min_time = std::numeric_limits<time_t>::max();
			}

			if (node.property.write_time > 0) {
				yr.max_time = std::max(yr.max_time, node.property.write_time);
				yr.min_time = std::min(yr.min_time, node.property.write_time);
			}

			yr.articles++;
			yr.words += word_count;
			yr.read_mins += read_mins;
			yr.tags.insert(node.property.tags.begin(), node.property.tags.end());
		}
	}

	void writer::render_single_article(
		catalog::catalog_node &node, const std::vector<nlohmann::json> &toc_items,
		std::unordered_map<std::string, article_stats> &stats, const std::filesystem::path &out_dir
	)
	{
		if (node.link_url().empty()) {
			logging::fatal(
				"make article failed file={} name={} dest={}{}",
				node.path.string(),
				node.property.display_name,
				out_dir.string(),
				node.link_url().string()
			);
		}

		std::string markdown = strings::string_join(node.contents, "\n");

		const size_t word_count = strings::estimate_effective_length(markdown);
		const uint16_t read_mins = strings::estimate_reading_minutes(markdown);

		accumulate_article_stats(node, word_count, read_mins, stats);

		const std::string html = render::inja_render(
			inja_,
			render::render_markdown(
				markdown.data(),
				conf_.camus().render.markdown_engine,
				conf_.camus().render.markdown_options
			),
			conf_.json()
		);

		node.render_data_.stats.word_count = word_count;
		node.render_data_.stats.read_min = read_mins;
		node.render_data_.page.contents = html;

		node.property.remark_html.clear();
		if (!node.property.remark_text.empty()) {
			node.property.remark_html = render::inja_render(
				inja_,
				render::render_markdown(
					node.property.remark_text.data(),
					conf_.camus().render.markdown_engine,
					conf_.camus().render.markdown_options
				),
				conf_.json()
			);
		}

		nlohmann::json j = conf_.json();
		j.update(nlohmann::json(node));
		j["toc"] = toc_items;

		j["page"]["title"] = node.property.display_name;
		j["page"]["write_time"] = node.property.write_time;
		j["page"]["description"] = "";
		j["page"]["remark"] = node.property.remark_html;
		j["page"]["contents"] = html;
		j["stats"]["word_count"] = word_count;
		j["stats"]["read_min"] = read_mins;
		j["nav"] = node.render_data_.nav;

		// 供小说阅读主题使用的扁平章节列表（按源路径升序，标记当前章节与所属分卷）。
		auto chapters = build_chapter_items();
		const std::string current_path = filesystem::clean_path(node.link_url(), conf_.camus().public_url.path_prefix);
		for (auto &item : chapters) {
			if (item.value("path", "") == current_path) {
				item["current"] = true;
			}
		}

		j["chapters"] = std::move(chapters);

		logging::debug(
			"make article words={} name={} dest={}{}",
			word_count,
			node.path.string(),
			out_dir.string(),
			node.link_url().string()
		);

		const std::string contents = strings::replace(
			render::inja_render(inja_, conf_.camus().get_theme(config::CAMUS_THEME_TYPE_PAGE), j),
			std::map<std::string, std::string>{
				{" 00:00:00", ""},
				{"<img ", R"(<img width="100%")"},
			},
			true
		);

		for (const auto &f : std::set{node.link_url(), node.real_url()}) {
			add_write(out_dir / filesystem::clean_path(f, "./"), contents);
		}
	}

	void writer::render_stats_page(
		const std::unordered_map<std::string, article_stats> &stats, const std::vector<nlohmann::json> &toc_items
	)
	{
		const auto &all = stats.at("all");
		int64_t days = 0;
		if (all.articles > 0 && all.min_time != 0 && all.max_time >= all.min_time) {
			days = (all.max_time - all.min_time) / (24 * 3600) + 1;
		}

		struct stat_bucket {
			uint32_t articles = 0;
			uint32_t words = 0;
		};

		std::map<std::string, std::vector<stat_bucket>> monthly;
		std::map<std::string, stat_bucket> tag_buckets;

		catalog::traverse_catalog_tree(catalog_, [&](const catalog::catalog_node &node, int) {
			if (node.is_directory() || node.path.extension() != ".md" || node.property.visibility == catalog::hidden) {
				return;
			}

			const uint32_t words = node.render_data_.stats.word_count;
			for (const auto &tag : node.property.tags) {
				if (tag.empty()) {
					continue;
				}

				auto &bucket = tag_buckets[tag];
				++bucket.articles;
				bucket.words += words;
			}

			const int year = utc_year(node.property.write_time);
			if (year <= 1996 || year >= 2200) {
				return;
			}

			std::tm tm{};
			const std::time_t write_time = node.property.write_time;
			gmtime_r(&write_time, &tm);
			if (tm.tm_mon < 0 || tm.tm_mon > 11) {
				return;
			}

			auto &months = monthly[std::to_string(year)];
			if (months.empty()) {
				months.resize(12);
			}

			auto &bucket = months[static_cast<size_t>(tm.tm_mon)];
			++bucket.articles;
			bucket.words += words;
		});

		nlohmann::json stats_monthly = nlohmann::json::object();
		for (const auto &[year, months] : monthly) {
			nlohmann::json items = nlohmann::json::array();
			for (const auto &bucket : months) {
				items.push_back({{"articles", bucket.articles}, {"words", bucket.words}});
			}

			stats_monthly[year] = std::move(items);
		}

		std::vector<std::pair<std::string, stat_bucket>> tag_rows(tag_buckets.begin(), tag_buckets.end());
		std::ranges::sort(tag_rows, [](const auto &a, const auto &b) {
			if (a.second.articles != b.second.articles) {
				return a.second.articles > b.second.articles;
			}

			if (a.second.words != b.second.words) {
				return a.second.words > b.second.words;
			}

			return a.first < b.first;
		});

		nlohmann::json tag_stats = nlohmann::json::array();
		for (const auto &[tag, bucket] : tag_rows) {
			tag_stats.push_back({{"tag", tag}, {"articles", bucket.articles}, {"words", bucket.words}});
		}

		nlohmann::json j = conf_.json();
		j["toc"] = toc_items;
		j["stats"] = stats;
		j["chapters"] = build_chapter_items();
		j["stats_overview"] = {
			{"words", all.words},
			{"articles", all.articles},
			{"days", days},
			{"read_mins", all.read_mins},
		};
		j["stats_monthly"] = stats_monthly;
		j["stats_monthly_json"] = stats_monthly.dump();
		j["tag_stats"] = std::move(tag_stats);

		const std::string contents =
			render::inja_render(inja_, conf_.camus().get_theme(config::CAMUS_THEME_TYPE_STATS), j);
		add_write(conf_.camus().dest_dir() / "stats.html", contents);
	}

	void writer::finalize_directory_properties()
	{
		// 后序遍历：先完成子目录，父目录才能真正取到所有后代的 write_time
		std::function<void(catalog::catalog_node &)> finalize = [&](catalog::catalog_node &node) {
			for (auto &child : node.children) {
				finalize(child);
			}

			if (!node.is_directory()) {
				return;
			}

			for (const auto &c : node.children) {
				node.property.write_time = std::max(node.property.write_time, c.property.write_time);
			}

			node.property.subtitle =
				node.property.subtitle.empty() ? conf_.camus().site.subtitle : node.property.subtitle;
			node.property.description =
				node.property.description.empty() ? conf_.camus().site.description : node.property.description;
			node.property.display_name =
				node.property.display_name.empty() ? conf_.camus().site.title : node.property.display_name;
		};

		finalize(catalog_);

		// 移除隐藏/非 markdown 文件，以及因此变空的目录
		catalog_.remove_children_if([](const catalog::catalog_node &a) -> bool {
			if (a.is_directory()) {
				return a.children.empty();
			}

			return a.property.invalid();
		});
	}

	void writer::emit_friends()
	{
		std::vector<const catalog::catalog_node *> toc_children;
		for (const auto &child : catalog_.children) {
			if (visible_in_toc(child)) {
				toc_children.push_back(&child);
			}
		}

		std::ranges::sort(toc_children, [this](const catalog::catalog_node *a, const catalog::catalog_node *b) {
			return sort_spec_less(a, b, html_sort_spec_);
		});

		std::vector<nlohmann::json> toc_items;
		toc_items.reserve(toc_children.size());
		for (const auto *child : toc_children) {
			toc_items.push_back(nlohmann::json(*child));
		}

		nlohmann::json json = conf_.json();
		json["toc"] = toc_items;
		json["friends"] = conf_.camus().friends;
		json["chapters"] = build_chapter_items();

		add_write(
			filesystem::clean_path("friends.html", conf_.camus().dest_dir()),
			render::inja_render(inja_, conf_.camus().get_theme(config::CAMUS_THEME_TYPE_FRIENDS), json)
		);
	}

	void writer::emit_search()
	{
		const auto camus = conf_.camus();
		const auto theme = camus.render.theme.find(config::CAMUS_THEME_TYPE_SEARCH);
		if (theme == camus.render.theme.end() || theme->second.empty()) {
			return;
		}
		const std::string search_template = theme->second;

		std::string index;
		catalog::traverse_catalog_tree(catalog_, [&](catalog::catalog_node &node, int) {
			if (node.is_directory() || node.property.visibility == catalog::hidden) {
				return;
			}

			const std::string title = normalize_search_text(node.property.display_name);
			const std::string url = filesystem::clean_path(node.link_url(), conf_.camus().public_url.path_prefix);
			const std::string time = functions::format_time_t(node.property.write_time, "%Y-%m-%d");

			std::string tags;
			for (const auto &tag : node.property.tags) {
				if (!tags.empty()) {
					tags += ',';
				}

				tags += normalize_search_text(tag);
			}

			const std::string content = normalize_search_text(strings::string_join(node.contents, " "));
			index += title;
			index += '\t';
			index += url;
			index += '\t';
			index += time;
			index += '\t';
			index += tags;
			index += '\t';
			index += content;
			index += '\n';
		});

		const std::string compressed = gzip_compress(index);
		if (compressed.empty()) {
			logging::warn("search index compression failed");
			return;
		}

		// 把压缩后的索引拆成约 32KB 的分片，并写一个 manifest 记录分片顺序。
		// manifest 复用 CAMUS_SEARCH_INDEX_NAME；分片使用较长的随机名，避免规律过于明显，
		// 客户端按 manifest 中的顺序加载。
		nlohmann::json manifest{
			{"version", 1},
			{"encoding", "gzip+xor"},
			{"part_size", CAMUS_SEARCH_PART_SIZE},
			{"parts", nlohmann::json::array()},
		};

		const size_t part_size = CAMUS_SEARCH_PART_SIZE;
		for (size_t offset = 0, index_part = 1; offset < compressed.size(); offset += part_size, ++index_part) {
			const size_t length = std::min(part_size, compressed.size() - offset);
			const std::string name = strings::sha1_hex(strings::uuid_v4() + std::to_string(index_part)) + ".bin";
			add_write(conf_.camus().dest_dir() / name, compressed.substr(offset, length));
			manifest["parts"].push_back(name);
		}

		add_write(conf_.camus().dest_dir() / CAMUS_SEARCH_INDEX_NAME, manifest.dump());

		nlohmann::json j = conf_.json();
		j["chapters"] = build_chapter_items();
		add_write(conf_.camus().dest_dir() / "search.html", render::inja_render(inja_, search_template, j));
	}

	void writer::emit_toc()
	{
		if (cmd_.dryrun && !capture_writes_) {
			return;
		}

		struct dir_ctx {
			const catalog::catalog_node *parent = nullptr;
			std::vector<const catalog::catalog_node *> children;
		};

		std::map<const catalog::catalog_node *, dir_ctx> dirs;
		std::vector<const catalog::catalog_node *> order;

		catalog::traverse_catalog_tree(catalog_, [&](const catalog::catalog_node &node, int) {
			if (!node.is_directory()) {
				return;
			}

			// 按先序遍历顺序记录目录，保证页面输出稳定
			order.push_back(&node);

			auto &[parent, children] = dirs[&node];
			for (const auto &child : node.children) {
				if (!visible_in_toc(child)) {
					continue;
				}

				if (child.is_directory()) {
					dirs[&child].parent = &node;
				}
				children.push_back(&child);
			}
		});

		// 按 html.sort 的顺序查找子树中的第一篇文章，使首页展示的正文与侧栏第 1 篇保持一致。
		const auto lead_before = [this](const catalog::catalog_node *a, const catalog::catalog_node *b) {
			return sort_spec_less(a, b, html_sort_spec_);
		};

		std::function<const catalog::catalog_node *(const catalog::catalog_node *)> find_lead =
			[&](const catalog::catalog_node *node) -> const catalog::catalog_node * {
			const catalog::catalog_node *best = nullptr;
			for (const auto &child : node->children) {
				if (child.property.visibility == catalog::hidden) {
					continue;
				}

				const catalog::catalog_node *candidate = nullptr;
				if (!child.is_directory()) {
					candidate = &child;
				} else {
					candidate = find_lead(&child);
				}

				if (candidate != nullptr && (best == nullptr || lead_before(candidate, best))) {
					best = candidate;
				}
			}

			return best;
		};

		const auto chapter_items = build_chapter_items();

		for (const auto *dir_node : order) {
			const auto &ctx = dirs.at(dir_node);
			nlohmann::json toc_item;

			if (ctx.parent) {
				const std::filesystem::path parent_url = ctx.parent->link_url();
				toc_item["parent"]["url"] = filesystem::clean_path(parent_url, conf_.camus().public_url.path_prefix);
				toc_item["parent"]["label"] = ctx.parent->property.display_name;
				if (parent_url == "/") {
					toc_item["parent"]["label"] = "/";
				}
			} else {
				toc_item["parent"]["url"] = "";
				toc_item["parent"]["label"] = "";
			}

			auto children = ctx.children;
			std::ranges::sort(children, [this](const catalog::catalog_node *a, const catalog::catalog_node *b) {
				return sort_spec_less(a, b, html_sort_spec_);
			});

			std::vector<nlohmann::json> items;
			items.reserve(children.size());
			for (const auto *child : children) {
				items.push_back(nlohmann::json(*child));
			}

			toc_item["items"] = items;
			toc_item["chapters"] = chapter_items;

			if (const auto *lead = find_lead(dir_node); lead != nullptr) {
				const std::string lead_path =
					filesystem::clean_path(lead->link_url(), conf_.camus().public_url.path_prefix);

				toc_item["lead"] = {
					{"title", lead->property.display_name},
					{"path", lead_path},
					{"write_time", lead->property.write_time},
					{"contents", lead->render_data_.page.contents},
					{"remark", lead->property.remark_html},
					{"word_count", lead->render_data_.stats.word_count},
					{"read_min", lead->render_data_.stats.read_min},
					{"tags", lead->property.tags},
					{"nav", lead->render_data_.nav},
				};

				// 首页展示第一篇文章时，目录中同步高亮该文章。
				for (auto &chapter : toc_item["chapters"]) {
					if (chapter.value("path", "") == lead_path) {
						chapter["current"] = true;
					}
				}
			}

			toc_item["current"] = *dir_node;
			// current.path 供主题判断是否根目录（如 current.path != "/"），
			// 使用相对目录树的原始路径，而不是带 public_url 前缀的 URL。
			toc_item["current"]["path"] = filesystem::clean_path(dir_node->path, "");

			toc_item.update(conf_.json());

			const std::string dir_page = dir_node->property.output_path.empty()
											 ? std::format("{}/index.html", dir_node->real_url().string())
											 : dir_node->property.output_path.string();

			add_write(
				filesystem::clean_path(dir_page, conf_.camus().dest_dir()),
				render::inja_render(inja_, conf_.camus().get_theme(config::CAMUS_THEME_TYPE_HOME), toc_item)
			);
		}
	}

	void writer::emit_not_found()
	{
		const auto camus = conf_.camus();
		const auto theme = camus.render.theme.find(config::CAMUS_THEME_TYPE_NOT_FOUND);
		if (theme == camus.render.theme.end() || theme->second.empty()) {
			return;
		}

		add_write(conf_.camus().dest_dir() / "404.html", render::inja_render(inja_, theme->second, conf_.json()));
	}

	void writer::emit_sitemap()
	{
		if (!conf_.camus().output.sitemap) {
			return;
		}

		std::vector<std::string> items;
		catalog::traverse_catalog_tree(catalog_, [&](const catalog::catalog_node &node, int) {
			if (node.is_directory()) {
				return;
			}

			const std::string loc = std::format(
				"<url><loc>{}</loc><lastmod>{}</lastmod></url>",
				std::format("{}{}", conf_.camus().public_url.full_prefix(), node.link_url().string()),
				functions::format_time_t(node.property.write_time, "%Y-%m-%d")
			);

			items.push_back(loc);
		});

		logging::debug(std::format("make sitemap url={}/sitemap.xml", conf_.camus().public_url.full_prefix()));

		add_write(
			conf_.camus().dest_dir() / "sitemap.xml",
			std::format(
				R"(<?xml version="1.0" encoding="UTF-8"?><urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">{}</urlset>)",
				strings::string_join(items, "\n\t")
			)
		);
	}

	void writer::emit_feed()
	{
		if (!conf_.camus().output.rss) {
			return;
		}

		std::vector<const catalog::catalog_node *> articles;
		catalog::traverse_catalog_tree(catalog_, [&](const catalog::catalog_node &node, int) {
			if (node.is_directory() || node.property.visibility == catalog::hidden) {
				return;
			}

			articles.push_back(&node);
		});

		// 与 html.sort 一致：时间方向随配置变化，时间相同按相对路径升序。
		std::ranges::sort(articles, [this](const catalog::catalog_node *a, const catalog::catalog_node *b) {
			return sort_spec_less(a, b, html_sort_spec_);
		});

		std::vector<std::string> items;
		items.reserve(articles.size());
		time_t latest_write_time = 0;
		for (const auto *article : articles) {
			latest_write_time = std::max(latest_write_time, article->property.write_time);
			const std::string link =
				std::format("{}{}", conf_.camus().public_url.full_prefix(), article->link_url().string());
			items.push_back(
				std::format(
					R"(<item><title>{}</title><link>{}</link><guid isPermaLink="true">{}</guid><pubDate>{}</pubDate></item>)",
					html_escape(article->property.display_name),
					html_escape(link),
					html_escape(link),
					functions::format_time_t(article->property.write_time, "%a, %d %b %Y %H:%M:%S %z")
				)
			);
		}

		const std::string site_title = conf_.camus().site.title.empty() ? "Camus" : conf_.camus().site.title;
		const std::string home_link =
			conf_.camus().public_url.full_prefix().empty() ? "/" : conf_.camus().public_url.full_prefix() + "/";
		const time_t build_time = std::time(nullptr);
		const time_t latest_time = articles.empty() ? build_time : latest_write_time;

		logging::debug(std::format("make feed url={}/feed.xml", conf_.camus().public_url.full_prefix()));

		add_write(
			conf_.camus().dest_dir() / "feed.xml",
			std::format(
				R"(<?xml version="1.0" encoding="UTF-8"?><rss version="2.0"><channel><title>{}</title><link>{}</link><description>{}</description><lastBuildDate>{}</lastBuildDate>{}</channel></rss>)",
				html_escape(site_title),
				html_escape(home_link),
				html_escape(conf_.camus().site.description),
				functions::format_time_t(latest_time, "%a, %d %b %Y %H:%M:%S %z"),
				strings::string_join(items, "\n\t")
			)
		);
	}

	void writer::emit_assets()
	{
		if (cmd_.dryrun) {
			return;
		}

		const std::filesystem::path default_dir = paths::resource_assets_dir();
		const std::filesystem::path local_dir = paths::local_data_dir() / "assets";
		const std::filesystem::path user_dir = conf_.camus().assets_dir;

		const auto non_empty_dir = [](const std::filesystem::path &path) {
			return !path.empty() && std::filesystem::is_directory(path) && !std::filesystem::is_empty(path);
		};

		const bool has_default = non_empty_dir(default_dir);
		const bool has_local = non_empty_dir(local_dir);
		const bool has_user = non_empty_dir(user_dir);

		if (!has_default && !has_local && !has_user) {
			logging::debug("skip assets: no default, local or user assets found");
			return;
		}

		std::filesystem::create_directories(conf_.camus().dest_dir());

		// 资源文件夹按默认 -> .camus -> 本地 ./assets 的顺序叠加，后层覆盖前层
		const std::filesystem::path dest_dir = conf_.camus().dest_dir() / "assets";
		if (has_default) {
			std::filesystem::copy(
				default_dir,
				dest_dir,
				std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing
			);
		}

		if (has_local) {
			std::filesystem::copy(
				local_dir,
				dest_dir,
				std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing
			);
		}

		if (has_user) {
			std::filesystem::copy(
				user_dir,
				dest_dir,
				std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing
			);
		}

		// manifest 由 emit_pwa() 统一生成；清理旧版静态 manifest 与按主题的图标。
		std::error_code ec;
		for (const auto &name : removed_asset_names()) {
			std::filesystem::remove(dest_dir / name, ec);
		}

		std::filesystem::remove(dest_dir / "imgs", ec); // 为空时才会删除

		// 替换资源文件中的模板
		size_t count = 0;
		const nlohmann::json json = conf_.json();
		for (const auto &entry : std::filesystem::recursive_directory_iterator(dest_dir)) {
			if (!entry.is_regular_file()) {
				continue;
			}

			++count;
			if (const std::filesystem::path ext = entry.path().extension();
				ext == ".css" || ext == ".js" || ext == ".txt" || ext == ".json") {
				filesystem::write_file(
					entry.path(),
					render::inja_render(inja_, filesystem::read_file(entry.path()), json)
				);
			}
		}

		// 默认会将资源文件都提升到输出文件夹中，再删除原文件
		std::filesystem::copy(
			dest_dir,
			conf_.camus().dest_dir(),
			std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing
		);

		filesystem::empty_path(dest_dir, true, false, conf_.camus().safe_clean_limit());

		logging::debug(
			std::format(
				"assets: promote copy default={} local={} user={} files={}",
				has_default ? std::filesystem::relative(default_dir, cmd_.workdir).string() : "-",
				has_local ? std::filesystem::relative(local_dir, cmd_.workdir).string() : "-",
				has_user ? std::filesystem::relative(user_dir, cmd_.workdir).string() : "-",
				count
			)
		);
	}

	std::vector<std::string> writer::removed_asset_names() const
	{
		std::vector<std::string> names{
			"manifest-tomato.webmanifest",
			"manifest-pixel.webmanifest",
			"manifest-document.webmanifest",
			"manifest-terminal.webmanifest",
			"imgs/icon-tomato-192.png",
			"imgs/icon-tomato-512.png",
			"imgs/icon-pixel-192.png",
			"imgs/icon-pixel-512.png",
			"imgs/icon-document-192.png",
			"imgs/icon-document-512.png",
			"imgs/icon-terminal-192.png",
			"imgs/icon-terminal-512.png",
		};

		// html.pwa=false：不生成 Service Worker 与 PWA 图标。
		if (!conf_.camus().html.pwa) {
			names.emplace_back("sw.js");
			names.emplace_back("imgs/pwa-icon.png");
		}

		return names;
	}

	void writer::prepare_remote_cover()
	{
		if (cmd_.dryrun) {
			// --check 需要与真实构建一致的渲染结果：只设置本地图片展示路径，不下载文件。
			if (capture_writes_ && conf_.camus().html.download_logo) {
				const std::string logo = strings::trim_space(conf_.camus().site.html_image());
				if (is_remote_url(logo)) {
					conf_.set_logo_display_path("logo" + remote_image_extension(logo));
				}
			}

			return;
		}

		const std::string cover = strings::trim_space(conf_.camus().site.cover);
		const std::string logo = strings::trim_space(conf_.camus().site.html_image());
		const bool download_html = conf_.camus().html.download_logo;
		const std::string engine = strings::to_lower(strings::trim_space(conf_.camus().pdf.engine));
		const bool pdf_enabled = !engine.empty() && engine != "disable";

		// PDF 封面：启用 PDF 时始终下载远程 cover（不受 html.download_logo 影响）。
		if (pdf_enabled && is_remote_url(cover)) {
			const std::string extension = remote_image_extension(cover);
			const std::filesystem::path temp =
				std::filesystem::temp_directory_path() / std::format("camus-cover-{}{}", getpid(), extension);

			logging::info("downloading cover image url={}", cover);

			if (!download_remote_image(cover, temp)) {
				error::panic("cover image download failed url={}", cover);
			}

			remote_cover_path_ = temp;
		}

		// HTML 用图：download_logo 开启时下载远程 logo（未设置 logo 时回退 cover），
		// 并让模板改用本地文件，避免产物依赖远程地址。
		if (download_html && is_remote_url(logo)) {
			const std::string extension = remote_image_extension(logo);

			if (!remote_cover_path_.empty() && logo == cover) {
				remote_logo_path_ = remote_cover_path_;
			} else {
				const std::filesystem::path temp =
					std::filesystem::temp_directory_path() / std::format("camus-logo-{}{}", getpid(), extension);

				logging::info("downloading logo image url={}", logo);

				if (!download_remote_image(logo, temp)) {
					error::panic("logo image download failed url={}", logo);
				}

				remote_logo_path_ = temp;
			}

			conf_.set_logo_display_path("logo" + extension);
		}
	}

	void writer::emit_pwa()
	{
		if (!conf_.camus().html.pwa) {
			return;
		}

		const auto camus = conf_.camus();
		const std::string title = camus.site.title.empty() ? "Camus" : camus.site.title;

		// name 为「标题 - 副标题」，short_name 只用标题；副标题中的换行标记转成空格。
		std::string subtitle = strings::trim_space(camus.site.subtitle);
		for (const char *br : {"<br />", "<br/>", "<br>"}) {
			subtitle = strings::replace(subtitle, br, " ");
		}
		subtitle = strings::trim_space(subtitle);
		const std::string name = subtitle.empty() ? title : title + " - " + subtitle;

		// 图标优先使用站点 logo（未设置时回退 cover），未配置时所有主题共用同一个图片。
		std::string logo;
		if (const auto json = conf_.json(); json.contains("site") && json["site"].is_object()) {
			logo = strings::trim_space(json["site"].value("logo", ""));
			if (logo.empty()) {
				logo = strings::trim_space(json["site"].value("cover_image", ""));
			}
		}
		if (logo.empty()) {
			logo = strings::trim_space(camus.site.html_image());
		}

		std::string icon_src = "imgs/pwa-icon.png";
		std::string icon_sizes = "512x512";
		std::string icon_purpose = "any maskable";
		std::string icon_type = "image/png";

		if (!logo.empty()) {
			const bool absolute =
				logo.rfind("//", 0) == 0 || logo.find("://") != std::string::npos || logo.rfind("data:", 0) == 0;
			if (!absolute) {
				if (logo.rfind("./", 0) == 0) {
					logo = logo.substr(2);
				}
				if (logo.rfind("assets/", 0) == 0) {
					logo = logo.substr(7);
				}
				if (!logo.empty() && logo.front() == '/') {
					logo = logo.substr(1);
				}
			}

			icon_src = logo;
			icon_sizes = "any";
			icon_purpose = "any";

			const std::string ext = strings::to_lower(std::filesystem::path(logo).extension().string());
			if (ext == ".png") {
				icon_type = "image/png";
			} else if (ext == ".jpg" || ext == ".jpeg") {
				icon_type = "image/jpeg";
			} else if (ext == ".webp") {
				icon_type = "image/webp";
			} else if (ext == ".svg") {
				icon_type = "image/svg+xml";
			} else if (ext == ".ico") {
				icon_type = "image/x-icon";
			} else {
				icon_type.clear();
			}
		}

		struct pwa_theme {
			const char *name;
			const char *theme_color;
			const char *background_color;
		};

		static constexpr pwa_theme themes[] = {
			{"tomato", "#e4573d", "#f4f4f5"},
			{"pixel", "#ff6b35", "#1a1a2e"},
			{"document", "#0f62fe", "#ffffff"},
			{"terminal", "#33ff33", "#0a0a08"},
		};

		const pwa_theme *current = nullptr;
		for (const auto &theme : themes) {
			if (camus.render.theme_name == theme.name) {
				current = &theme;
				break;
			}
		}

		// 只为当前主题生成 manifest；default 或未知主题不输出。
		if (current == nullptr) {
			return;
		}

		nlohmann::json manifest{
			{"name", name},
			{"short_name", title},
			{"start_url", "."},
			{"scope", "."},
			{"display", "standalone"},
			{"orientation", "portrait-primary"},
			{"background_color", current->background_color},
			{"theme_color", current->theme_color},
			{"icons", nlohmann::json::array()},
		};

		nlohmann::json icon{
			{"src", icon_src},
			{"sizes", icon_sizes},
			{"purpose", icon_purpose},
		};
		if (!icon_type.empty()) {
			icon["type"] = icon_type;
		}
		manifest["icons"].push_back(std::move(icon));

		add_write(conf_.camus().dest_dir() / std::format("manifest-{}.webmanifest", current->name), manifest.dump());
	}

	// PDF 构建：只依赖上下文快照，可在后台线程执行，不与主线程共享可变状态。
	static pdf_result build_pdf(pdf_context &ctx)
	{
		pdf_result result;
		const std::string pdf_engine = strings::trim_space(ctx.conf.pdf.engine);
		if (pdf_engine.empty() || strings::to_lower(pdf_engine) == "disable") {
			return result;
		}

		if (ctx.cmd.dryrun) {
			return result;
		}

		const std::string engine = resolve_pdf_engine(pdf_engine);
		if (engine.empty()) {
			logging::warn("pdf engine not found, skip pdf generation name={}", pdf_engine);
			result.error = "pdf engine not found: " + pdf_engine;
			return result;
		}

		struct pdf_article {
			const catalog::catalog_node *node;
			std::string markdown;
		};

		std::vector<pdf_article> articles;
		catalog::traverse_catalog_tree(ctx.catalog, [&](const catalog::catalog_node &node, int) {
			if (node.path.extension() != ".md" || node.property.visibility == catalog::hidden) {
				return;
			}

			std::string markdown = strings::string_join(node.contents, "\n");

			articles.push_back({&node, std::move(markdown)});
		});

		if (articles.empty()) {
			logging::debug("skip pdf generation: no articles");
			result.error = "no articles";
			return result;
		}

		const auto pdf_started = std::chrono::steady_clock::now();
		logging::info("pdf build started articles={} engine={}", articles.size(), engine);

		// 跨构建复用的缓存目录：浏览器 profile 与远程正文图片都放在 dist/cache 下。
		const std::filesystem::path cache_root = ctx.conf.dist_dir() / "cache";
		const std::filesystem::path cache_images_dir = cache_root / "images";
		// CI 中缓存是冷的，串行下载比浏览器并发加载更慢，直接跳过图片本地化。
		const bool cache_remote_images = !running_in_ci();
		if (!cache_remote_images) {
			logging::debug("skip pdf image cache in ci environment");
		}

		const std::string &site_title = ctx.conf.site.title;
		const std::string cover_title = html_escape(site_title.empty() ? "Camus" : site_title);
		const std::string cover_subtitle = html_escape(ctx.conf.site.subtitle);
		const std::string cover_desc = html_escape(ctx.conf.site.description);
		const std::string generated_at = functions::format_time_t(std::time(nullptr), "%Y-%m-%d");
		const std::string domain = html_escape(ctx.conf.public_url.domain_name);

		const std::string template_source = read_pdf_theme_file(CAMUS_PDF_TEMPLATE_NAME);
		const std::string style_source = read_pdf_theme_file(CAMUS_PDF_STYLE_NAME);
		const std::string fonts_source = read_pdf_theme_file(CAMUS_PDF_FONTS_NAME, false);

		nlohmann::json view = ctx.public_json;
		view["pdf_page_offset"] = 0;
		std::string markdown = std::format("# {}\n\n{}\n", site_title, ctx.conf.site.description);

		const camus::config::pdf_page_conf page_conf = ctx.conf.pdf.page;
		const std::string page_size = strings::trim_space(page_conf.size).empty() ? camus::config::pdf_page_size_default
																				  : strings::trim_space(page_conf.size);
		const std::string page_margin = strings::trim_space(page_conf.margin).empty()
											? camus::config::pdf_page_margin_default
											: strings::trim_space(page_conf.margin);
		const std::string page_font_size = normalize_pdf_font_size(page_conf.font_size);

		nlohmann::json pdf;
		pdf["lang"] = site_title.empty() ? "en" : "zh-CN";
		pdf["title"] = cover_title;
		pdf["style"] = render::inja_render(ctx.inja, style_source, view) + pdf_page_style(page_conf, page_font_size);
		pdf["page"] = {
			{"size", page_size},
			{"margin", page_margin},
			{"font_size", page_font_size},
		};
		pdf["fonts"] = fonts_source.empty() ? "" : render::inja_render(ctx.inja, fonts_source, view);
		pdf["asset_style"] = false;
		pdf["cover"] = {
			{"eyebrow", "Camus"},
			{"title", cover_title},
			{"subtitle", cover_subtitle},
			{"description", cover_desc},
			{"meta", generated_at},
			{"image", ""},
			{"has_image", false},
		};
		pdf["title_page"] = {
			{"title", cover_title},
			{"subtitle", cover_subtitle},
			{"description", cover_desc},
		};
		pdf["meta"] = {
			{"article_count", articles.size()},
			{"generated_at", generated_at},
			{"domain", domain},
			{"has_domain", !domain.empty()},
			{"version", PROJECT_VERSION},
		};

		// 依据全部文章 Markdown 的中文占比决定 PDF 预定义名称使用中文还是英文。
		std::string ratio_source = std::format("# {}\n\n{}\n", site_title, ctx.conf.site.description);
		for (const auto &article : articles) {
			ratio_source += article.markdown;
			ratio_source += '\n';
		}
		const double cn_ratio = chinese_ratio(ratio_source);
		// chinese_ratio() 返回百分比，0.5 即 50%。
		const bool use_chinese = cn_ratio > 50.0;
		const std::string label_cover = use_chinese ? "封面" : "Cover";
		const std::string label_title_page = use_chinese ? "扉页" : "Title Page";
		const std::string label_contents = use_chinese ? "目录" : "Contents";
		const std::string label_site = use_chinese ? "站点" : "Site";
		const std::string label_generated = use_chinese ? "生成时间" : "Generated";
		const std::string label_compiler = use_chinese ? "编译器" : "Compiler";
		logging::debug("pdf language ratio={:.2f}% chinese={}", cn_ratio, use_chinese);

		const bool toc_index = ctx.conf.pdf.toc.index;
		const auto article_meta = [&](const catalog::catalog_node &node) -> std::string {
			if (page_conf.meta.empty()) {
				return "";
			}

			std::vector<std::string> parts;
			for (const auto &token : page_conf.meta) {
				if (token == "words") {
					parts.push_back(
						use_chinese ? std::format("共 {} 字", node.render_data_.stats.word_count)
									: std::format("{} words", node.render_data_.stats.word_count)
					);
				} else if (token == "read-times") {
					const uint32_t read_minutes = node.render_data_.stats.read_min;
					if (read_minutes < 1) {
						parts.push_back(use_chinese ? "小于1分钟" : "<1 min");
					} else {
						parts.push_back(
							use_chinese ? std::format("约 {} 分钟", read_minutes) : std::format("~{} min", read_minutes)
						);
					}
				} else if (token == "created-time" && node.property.write_time > 0) {
					parts.push_back(functions::format_time_t(node.property.write_time, "%Y-%m-%d"));
				}
			}

			if (parts.empty()) {
				return "";
			}

			return strings::string_join(parts, " · ");
		};

		nlohmann::json toc_items = nlohmann::json::array();
		nlohmann::json article_items = nlohmann::json::array();
		nlohmann::json sections = nlohmann::json::array();

		// 目录按真实目录树多级输出：目录节点作为分组标题，文章节点作为可跳转条目。
		// 启用时间排序（time_asc / time_desc）时额外按年分卷，年份作为一级分组。
		const sort_spec sort_spec =
			parse_sort_spec(ctx.conf.pdf.sort, "pdf", camus::sort_spec{config::PDF_SORT_FILE_FIRST, true, false});
		const bool group_by_year = sort_spec.has_time && ctx.conf.pdf.auto_volume != "disable";
		int index = 0;

		const auto push_directory = [&](const catalog::catalog_node &node, const int depth) {
			toc_items.push_back({
				{"anchor", ""},
				{"index", 0},
				{"number", ""},
				{"title", html_escape(node.property.display_name)},
				{"outline_title", node.property.display_name},
				{"tags", ""},
				{"page", ""},
				{"page_label", ""},
				{"depth", depth},
				{"is_dir", true},
			});
		};

		const auto emit_article = [&](const catalog::catalog_node &node, const int depth) {
			if (node.path.extension() != ".md" || node.property.visibility == catalog::hidden) {
				return;
			}

			++index;

			const std::string label = node.property.display_name;
			const std::string article_markdown = strings::string_join(node.contents, "\n");
			markdown += std::format("\n\n---\n\n## {}\n\n{}", label, article_markdown);

			std::string tags;
			for (const auto &tag : node.property.tags) {
				if (!tags.empty()) {
					tags += " · ";
				}

				tags += html_escape(tag);
			}

			const std::string anchor = std::format("pdf-article-{}", index);
			const std::string number = std::format("{:02}", index);
			const std::string toc_title = toc_index ? std::format("{}. {}", index, label) : label;

			toc_items.push_back({
				{"anchor", anchor},
				{"index", index},
				{"number", number},
				{"title", html_escape(toc_title)},
				{"outline_title", toc_title},
				{"tags", tags},
				{"page", ""},
				{"page_label", ""},
				{"depth", depth},
				{"is_dir", false},
			});

			const std::string body_markdown = std::format("## {}\n\n{}", label, article_markdown);
			std::string article_html = render::render_markdown(
				body_markdown.c_str(),
				ctx.conf.render.markdown_engine,
				ctx.conf.render.markdown_options
			);

			size_t insert_pos = 0;
			if (const auto heading_end = article_html.find("</h2>"); heading_end != std::string::npos) {
				insert_pos = heading_end + 5;
			}

			if (const std::string meta = article_meta(node); !meta.empty() && insert_pos > 0) {
				const std::string meta_html = std::format("<p class=\"pdf-article__meta\">{}</p>", meta);
				article_html.insert(insert_pos, meta_html);
				insert_pos += meta_html.size();
			}

			// 与 HTML 主题一致：开启 with_remark 时在正文前以引用块展示 remark 字段。
			if (insert_pos > 0 && !node.property.remark_html.empty()) {
				article_html.insert(
					insert_pos,
					std::format("<blockquote class=\"pdf-remark-note\">{}</blockquote>", node.property.remark_html)
				);
			}

			if (cache_remote_images) {
				localize_pdf_images(article_html, cache_images_dir, ctx.conf.pdf_dir());
			}

			add_pdf_code_line_numbers(article_html);

			nlohmann::json article_json = {
				{"anchor", anchor},
				{"index", index},
				{"number", number},
				{"title", html_escape(label)},
				{"tags", tags},
				{"content", std::move(article_html)},
			};
			article_items.push_back(article_json);

			if (group_by_year) {
				sections.push_back({
					{"kind", "article"},
					{"article", article_json},
				});
			}
		};

		const auto sort_children = [&](const catalog::catalog_node &node) {
			std::vector<const catalog::catalog_node *> ordered;
			ordered.reserve(node.children.size());
			for (const auto &child : node.children) {
				ordered.push_back(&child);
			}

			std::ranges::sort(ordered, [&sort_spec](const catalog::catalog_node *a, const catalog::catalog_node *b) {
				return sort_spec_less(a, b, sort_spec);
			});

			return ordered;
		};

		if (!group_by_year) {
			std::function<void(const catalog::catalog_node &, int)> append_node;
			append_node = [&](const catalog::catalog_node &node, const int depth) {
				if (depth > 0 && node.is_directory()) {
					push_directory(node, depth - 1);
				}

				if (!node.is_directory()) {
					emit_article(node, depth - 1);
					return;
				}

				for (const auto *child : sort_children(node)) {
					append_node(*child, depth + 1);
				}
			};

			append_node(ctx.catalog, 0);
		} else {
			struct year_stats {
				uint32_t articles = 0;
				uint64_t words = 0;
				time_t min_time = 0;
				time_t max_time = 0;
			};

			std::map<int, year_stats> stats;
			catalog::traverse_catalog_tree(ctx.catalog, [&](const catalog::catalog_node &node, int) {
				if (node.is_directory() || node.path.extension() != ".md" ||
					node.property.visibility == catalog::hidden) {
					return;
				}

				auto &item = stats[utc_year(node.property.write_time)];
				++item.articles;
				item.words += node.render_data_.stats.word_count;
				if (node.property.write_time > 0) {
					if (item.min_time == 0 || node.property.write_time < item.min_time) {
						item.min_time = node.property.write_time;
					}
					if (node.property.write_time > item.max_time) {
						item.max_time = node.property.write_time;
					}
				}
			});

			std::vector<int> years;
			years.reserve(stats.size());
			for (const auto &[year, _] : stats) {
				years.push_back(year);
			}
			std::ranges::sort(years, [&](const int a, const int b) { return sort_spec.time_desc ? a > b : a < b; });

			int year_index = 0;
			for (const int year : years) {
				const year_stats &item = stats.at(year);
				const std::string title = year > 0 ? std::to_string(year) : (use_chinese ? "未知时间" : "Unknown");

				std::vector<std::string> meta;
				if (item.min_time > 0) {
					meta.push_back(
						item.min_time == item.max_time
							? utc_date(item.min_time)
							: std::format("{} ~ {}", utc_date(item.min_time), utc_date(item.max_time))
					);
				}
				meta.push_back(
					use_chinese ? std::format("{} 篇", item.articles) : std::format("{} articles", item.articles)
				);
				meta.push_back(use_chinese ? std::format("{} 字", item.words) : std::format("{} words", item.words));
				const std::string subtitle = strings::string_join(meta, " · ");
				const std::string year_anchor = std::format("pdf-year-{}", ++year_index);

				toc_items.push_back({
					{"anchor", year_anchor},
					{"index", 0},
					{"number", ""},
					{"title", html_escape(title)},
					{"outline_title", title},
					{"tags", ""},
					{"page", ""},
					{"page_label", ""},
					{"depth", 0},
					{"is_dir", true},
					{"is_year", true},
				});

				sections.push_back({
					{"kind", "year"},
					{"anchor", year_anchor},
					{"title", html_escape(title)},
					{"subtitle", subtitle},
				});

				// index.md 同样用一级标题标记年份，便于人工检查合并结果。
				markdown += std::format("\n\n---\n\n# {}\n", title);

				std::function<bool(const catalog::catalog_node &)> has_year = [&](const catalog::catalog_node &node
																			  ) -> bool {
					if (node.is_directory()) {
						for (const auto &child : node.children) {
							if (has_year(child)) {
								return true;
							}
						}
						return false;
					}

					return node.path.extension() == ".md" && node.property.visibility != catalog::hidden &&
						   utc_year(node.property.write_time) == year;
				};

				std::function<void(const catalog::catalog_node &, int)> append_year_node;
				append_year_node = [&](const catalog::catalog_node &node, const int depth) {
					if (node.is_directory()) {
						if (depth > 0) {
							push_directory(node, depth);
						}

						for (const auto *child : sort_children(node)) {
							if (has_year(*child)) {
								append_year_node(*child, depth + 1);
							}
						}
						return;
					}

					if (utc_year(node.property.write_time) == year) {
						emit_article(node, depth);
					}
				};

				for (const auto *child : sort_children(ctx.catalog)) {
					if (has_year(*child)) {
						append_year_node(*child, 1);
					}
				}
			}
		}

		pdf["sections"] = std::move(sections);
		pdf["has_year_sections"] = group_by_year;

		pdf["labels"] = {
			{"cover", label_cover},
			{"title_page", label_title_page},
			{"contents", label_contents},
			{"site", label_site},
			{"generated", label_generated},
			{"compiler", label_compiler},
		};

		pdf["toc"] = std::move(toc_items);
		pdf["articles"] = std::move(article_items);

		const std::filesystem::path pdf_dir = ctx.conf.pdf_dir();
		const std::filesystem::path markdown_path = pdf_dir / "index.md";
		const std::filesystem::path html_path = pdf_dir / "index.html";
		std::filesystem::path pdf_path = pdf_dir / "index.pdf";
		const std::filesystem::path browser_log_path =
			std::filesystem::temp_directory_path() / std::format("camus-pdf-{}.log", getpid());

		// 线程内自持的临时文件（远程封面兜底下载），函数退出时自动清理。
		struct temp_file_guard {
			std::filesystem::path path;

			~temp_file_guard()
			{
				if (path.empty()) {
					return;
				}

				std::error_code ec;
				std::filesystem::remove(path, ec);
			}
		} owned_cover;

		std::filesystem::create_directories(pdf_dir);
		filesystem::write_file(markdown_path, markdown);
		copy_pdf_asset_fonts(ctx.conf.dest_dir(), pdf_dir);
		pdf["asset_style"] = copy_pdf_asset_style(ctx.conf.dest_dir(), pdf_dir);

		if (const std::string cover = strings::trim_space(ctx.conf.site.cover); !cover.empty()) {
			std::vector<std::filesystem::path> attempted;
			std::filesystem::path cover_path;

			if (is_remote_url(cover)) {
				// PDF 封面默认强制下载远程图片：优先使用上下文快照（主线程下载的副本），
				// 快照缺失时由本线程兜底下载（临时文件在函数退出时清理）。
				cover_path = ctx.cover_path;
				if (cover_path.empty()) {
					owned_cover.path = std::filesystem::temp_directory_path() /
									   std::format("camus-pdf-cover-{}{}", getpid(), remote_image_extension(cover));
					if (!download_remote_image(cover, owned_cover.path)) {
						error::panic("cover image download failed url={}", cover);
					}

					cover_path = owned_cover.path;
				}
			} else {
				cover_path =
					resolve_cover_image(ctx.cmd.workdir, ctx.conf.source_dir, ctx.conf.assets_dir, cover, &attempted);
			}

			if (cover_path.empty()) {
				if (!is_remote_url(cover)) {
					std::string tried;
					for (const auto &path : attempted) {
						if (!tried.empty()) {
							tried += ", ";
						}

						tried += path.string();
					}

					logging::warn("pdf cover image not found path={} tried=[{}]", cover, tried);
				}
			} else {
				const std::string extension = cover_path.extension().string();
				const std::string target_name = "cover" + (extension.empty() ? ".png" : extension);

				std::error_code cover_ec;
				if (std::filesystem::copy_file(
						cover_path,
						pdf_dir / target_name,
						std::filesystem::copy_options::overwrite_existing,
						cover_ec
					)) {
					pdf["cover"]["image"] = target_name;
					pdf["cover"]["has_image"] = true;
					logging::debug("pdf cover image source={}", cover_path.string());
				} else {
					logging::warn(
						"pdf cover image copy failed source={} error={}",
						cover_path.string(),
						cover_ec.message()
					);
				}
			}
		}

		view["pdf"] = std::move(pdf);

		std::vector<std::string> args;
		bool has_headless = false;
		bool has_print_to_pdf = false;
		bool has_user_data_dir = false;
		const std::string engine_cache_name = pdf_engine_cache_name(pdf_engine);
		const std::map<std::string, std::string> placeholders = {
			{"{{dist_dir}}", ctx.conf.dist_dir().string()},
			{"{{ dist_dir }}", ctx.conf.dist_dir().string()},
			{"{{dest_dir}}", pdf_dir.string()},
			{"{{ dest_dir }}", pdf_dir.string()},
			{"{{cache_dir}}", cache_root.string()},
			{"{{ cache_dir }}", cache_root.string()},
			{"{{engine}}", engine_cache_name},
			{"{{ engine }}", engine_cache_name},
		};

		for (const auto &raw_option : ctx.conf.pdf.build) {
			if (raw_option.empty()) {
				continue;
			}

			// pdf.build 中的每个参数都支持占位符，用户修改配置后直接生效。
			const std::string option = strings::replace(raw_option, placeholders);

			if (option.starts_with("--headless")) {
				has_headless = true;
			}

			if (option.starts_with("--print-to-pdf")) {
				if (has_print_to_pdf) {
					continue;
				}

				has_print_to_pdf = true;

				if (const auto pos = option.find('='); pos != std::string::npos) {
					const std::string value = option.substr(pos + 1);
					if (!value.empty()) {
						std::filesystem::path path(value);
						if (path.is_relative()) {
							path = pdf_dir / path;
						}

						pdf_path = path.lexically_normal();
					}
				}
				continue;
			}

			if (option.starts_with("--user-data-dir")) {
				has_user_data_dir = true;
			}

			args.push_back(option);
		}

		if (!has_headless) {
			args.insert(args.begin(), "--headless");
		}

		if (const std::filesystem::path parent = pdf_path.parent_path(); !parent.empty()) {
			std::filesystem::create_directories(parent);
		}

		args.push_back("--print-to-pdf=" + pdf_path.string());

		// 兜底：配置未提供 --user-data-dir 时复用固定 profile（dist/cache/{engine}_userdata），
		// 保留 HTTP / 代码 / GPU 缓存；通常由 camus.yaml 的 pdf.build 显式声明并优先使用。
		std::error_code ec;
		if (!has_user_data_dir) {
			const std::filesystem::path profile_dir = cache_root / (engine_cache_name + "_userdata");
			std::filesystem::create_directories(profile_dir, ec);
			args.push_back("--user-data-dir=" + profile_dir.string());
		}

		args.push_back(path_to_file_url(html_path));

		// 直接执行 argv（不经 shell），父进程的信号处置不受影响：
		// std::system() 会在子进程运行期间把整个进程的 SIGINT / SIGQUIT 置为 SIG_IGN，
		// 导致监听模式下 Ctrl+C 被吞掉、HTTP 服务停不下来。
		std::vector<std::string> command;
		command.push_back(engine);
		for (const auto &arg : args) {
			command.push_back(arg);
		}

		// 浏览器的噪声日志（如 macOS 的 CVDisplayLink 报错）不直接输出到终端，
		// 重定向到临时文件，仅在失败时提示日志位置。
		process::options spawn_options;
		spawn_options.stderr_file = browser_log_path.string();

		logging::debug("pdf command: {}", process::join(command));

		// 记录 PDF 产物签名（mtime + size），用于判断本次命令是否真的写出了新文件。
		// Chrome 在 macOS 上写完 PDF 后可能因 Teardown watchdog 超时以非 0 退出，
		// 此时仅凭退出码会误判为失败，因此以产物是否被本次命令重写作为成功依据。
		const auto pdf_stamp = [](const std::filesystem::path &path) {
			std::error_code stamp_ec;
			const auto mtime = std::filesystem::last_write_time(path, stamp_ec);
			const bool time_ok = !stamp_ec;
			const auto size = std::filesystem::file_size(path, stamp_ec);
			const bool size_ok = !stamp_ec;

			return std::tuple{
				time_ok ? mtime : std::filesystem::file_time_type{},
				size_ok ? size : std::uintmax_t{0},
				time_ok && size_ok
			};
		};

		bool keep_browser_log = false;
		const auto render_and_print = [&]() {
			// 收到中断信号时不再启动浏览器：监听模式正在退出，
			// 再跑一次浏览器只会拖慢退出（PDF 构建最多会跑两遍浏览器）。
			if (signals::interrupted()) {
				return false;
			}

			filesystem::write_file(html_path, render::inja_render(ctx.inja, template_source, view));

			const auto before = pdf_stamp(pdf_path);
			const process::result spawned = process::run(command, spawn_options);
			const int status = spawned.started ? spawned.exit_code : -1;
			if (!spawned.started) {
				logging::error("pdf generation failed to start error={}", spawned.error);
			}

			const auto after = pdf_stamp(pdf_path);
			const bool after_ok = std::get<2>(after);
			const std::uintmax_t after_size = std::get<1>(after);

			if (!after_ok || after_size == 0 || (status != 0 && after == before)) {
				keep_browser_log = true;
				logging::warn(
					"pdf generation failed status={} name={} log={}",
					status,
					pdf_path.string(),
					browser_log_path.string()
				);
				return false;
			}

			if (status != 0) {
				logging::debug(
					"pdf generation command status={} but output written, treat as success name={}",
					status,
					pdf_path.string()
				);
			}

			return true;
		};

		if (!render_and_print()) {
			result.error = "pdf generation failed";
			return result;
		}

		const std::map<std::string, int> anchor_pages = pdf::read_anchor_pages(pdf_path);

		// 正文第一篇文章的起始页计为第 1 页；引导页已移除，直接以其锚点计算偏移。
		std::string first_article_anchor;
		for (const auto &item : view["pdf"]["toc"]) {
			if (item.value("is_dir", false)) {
				continue;
			}

			const std::string anchor = item.value("anchor", "");
			if (!anchor.empty()) {
				first_article_anchor = anchor;
				break;
			}
		}

		int page_offset = 0;
		if (const auto first = anchor_pages.find(first_article_anchor);
			!first_article_anchor.empty() && first != anchor_pages.end()) {
			page_offset = 1 - first->second;
		}

		bool numbered = page_offset != 0;
		for (auto &item : view["pdf"]["toc"]) {
			const auto page = anchor_pages.find(item["anchor"].get<std::string>());
			if (page == anchor_pages.end()) {
				continue;
			}

			const int number = page->second + page_offset;
			if (number < 1) {
				continue;
			}

			item["page"] = number;
			item["page_label"] = std::format("{:03}", number);
			numbered = true;
		}

		// Chrome 不支持 @counter-style 的 pad 描述符，页脚补零改为按总页数生成固定符号表。
		const int total_pages = pdf::page_count(pdf_path);
		if (numbered || total_pages > 0) {
			const int width = std::max(3, static_cast<int>(std::to_string(std::max(total_pages, 1)).size()));
			std::ostringstream symbols;
			for (int number = 1; number <= std::max(total_pages, 1); ++number) {
				if (number > 1) {
					symbols << ' ';
				}

				symbols << '"' << std::setw(width) << std::setfill('0') << number << '"';
			}

			const std::string counter_css =
				"\n@counter-style camus-page { system: fixed; first: 0; symbols: " + symbols.str() + "; }\n";

			view["pdf_page_offset"] = page_offset;
			view["pdf"]["style"] = render::inja_render(ctx.inja, style_source, view) +
								   pdf_page_style(page_conf, page_font_size) + counter_css;
			logging::debug(
				"pdf page offset={} toc page numbers resolved count={} total_pages={}",
				page_offset,
				anchor_pages.size(),
				total_pages
			);

			if (!render_and_print()) {
				logging::warn("pdf generation with toc page numbers failed, keep previous output");
			}
		}

		std::vector<pdf::outline_entry> outline_entries;

		// 前置封面、扉页、目录页的顶层书签；仅当当前模板生成了对应命名目标时加入。
		const std::pair<std::string, std::string> fixed_entries[] = {
			{label_cover, "pdf-cover"},
			{label_title_page, "pdf-title-page"},
			{label_contents, "pdf-toc"},
		};

		for (const auto &[title, anchor] : fixed_entries) {
			if (anchor_pages.contains(anchor)) {
				outline_entries.push_back({.title = title, .anchor = anchor, .depth = 0});
			}
		}

		for (const auto &item : view["pdf"]["toc"]) {
			outline_entries.push_back({
				.title = item.value("outline_title", item.value("title", "")),
				.anchor = item.value("anchor", ""),
				.depth = item.value("depth", 0),
				.is_dir = item.value("is_dir", false),
			});
		}

		if (!outline_entries.empty() && !pdf::write_outline(pdf_path, outline_entries)) {
			logging::warn("pdf outline injection failed dest={}", pdf_path.string());
		}

		if (!keep_browser_log) {
			std::filesystem::remove(browser_log_path, ec);
		}

		logging::info("pdf generated dest={}", pdf_path.string());
		logging::debug("make pdf dest={} engine={}", pdf_path.string(), engine);

		const double pdf_elapsed =
			std::chrono::duration<double>(std::chrono::steady_clock::now() - pdf_started).count();
		std::error_code size_ec;
		const auto pdf_bytes = std::filesystem::file_size(pdf_path, size_ec);
		logging::info(
			"pdf build complete articles={} pages={} bytes={} elapsed={:.2f}s",
			articles.size(),
			total_pages,
			size_ec ? 0 : pdf_bytes,
			pdf_elapsed
		);

		result.success = true;
		result.path = pdf_path;
		result.articles = articles.size();
		result.pages = total_pages;
		result.elapsed = pdf_elapsed;
		return result;
	}

	writer::writer(const cmdline &cmd) : conf_(CAMUS_CONF_NAME), cmd_(cmd)
	{
		if (cmd_.workdir = filesystem::path_abs(cmd_.workdir); !std::filesystem::exists(cmd_.workdir)) {
			error::panic("work directory not exists name={}", cmd_.workdir.string());
		}

		conf_.set_watch_mode(cmd_.watch);

		// 模板回调读取实时配置（配置重载后立即生效）。
		setup_inja(inja_, [this]() { return conf_.camus().public_url.path_prefix; });
	}

	struct file_stamp {
		std::string path;
		std::filesystem::file_time_type mtime;
		std::uintmax_t size;

		// C++17 需手写：
		bool operator==(const file_stamp &o) const
		{
			return path == o.path && mtime == o.mtime && size == o.size;
		}
	};

	void writer::watch()
	{
		constexpr uint16_t server_port = 3001;
		const std::string server_addr = net::get_local_addr();
		assert(!server_addr.empty());

		// Ctrl+C / SIGTERM 不再直接终止进程，而是置中断标志，由主循环优雅退出：
		// 关闭 HTTP 服务、回收服务线程与 PDF 线程后进程才退出。
		// 否则进程被信号直接杀掉时监听端口可能残留，表现为「程序停了但服务还在」。
		signals::install_interrupt_handler();

		// 控制面板接口（/__camus/*）：状态查询、立即构建、立即重建 PDF、查看 PDF。
		register_watch_api();

		// 构建期间接口可能等待较久（输出目录互斥），放宽写超时避免连接被提前关闭。
		watch_server_.set_write_timeout(60);

		std::thread server_thread([&]() {
			watch_server_.set_mount_point("/", conf_.camus().dest_dir());
			watch_server_.listen("0.0.0.0", server_port);
		});

		const std::filesystem::path watch_path = std::filesystem::weakly_canonical(cmd_.workdir);
		// 输出目录与 PDF 目录都是构建产物，必须排除；规范化路径避免工作目录经符号链接
		// （如 macOS 的 /tmp -> /private/tmp）时前缀匹配失败，导致产物参与 hash 反复触发编译
		const std::filesystem::path dest_dir = std::filesystem::weakly_canonical(conf_.camus().dest_dir());
		const std::filesystem::path pdf_dir = std::filesystem::weakly_canonical(conf_.camus().pdf_dir());
		// PDF 浏览器 profile 与远程图片缓存也是构建产物（且运行时会频繁写入），必须排除。
		const std::filesystem::path cache_dir = std::filesystem::weakly_canonical(conf_.camus().dist_dir() / "cache");

		const auto is_generated = [&](const std::filesystem::path &path) {
			const auto within = [](const std::filesystem::path &p, const std::filesystem::path &dir) {
				const std::filesystem::path relative = p.lexically_relative(dir);
				if (relative.empty()) {
					return false;
				}

				return *relative.begin() != "..";
			};

			return within(path, dest_dir) || within(path, pdf_dir) || within(path, cache_dir);
		};

		logging::info("watch directory: {}", watch_path.string());
		logging::info(
			"watch server listen on http://localhost:{} or http://{}:{}",
			server_port,
			server_addr,
			server_port
		);

		static std::optional<std::vector<file_stamp>> current_stamps;

		// 轮询间隔：1s；中断标志每 50ms 检查一次，保证 Ctrl+C 后能快速退出。
		constexpr auto poll_interval = std::chrono::milliseconds(1000);
		constexpr auto interrupt_poll = std::chrono::milliseconds(50);

		const auto wait_next_tick = [&]() {
			auto remaining = poll_interval;
			while (remaining.count() > 0) {
				if (signals::interrupted()) {
					return;
				}

				const auto step = std::min(remaining, interrupt_poll);
				std::this_thread::sleep_for(step);
				remaining -= step;
			}
		};

		while (true) {
			// 中断信号（Ctrl+C / SIGTERM）：置 quit_ 后退出循环，走下面的收尾流程。
			if (signals::interrupted()) {
				quit_ = true;
			}

			if (quit_) {
				break;
			}

			// 控制面板请求：立即构建 / 立即重建 PDF。
			// 由主循环统一执行，避免与主循环的构建并发。
			if (manual_build_requested_.exchange(false)) {
				logging::info("manual html build requested by watch panel");
				std::ignore = build();
			}

			if (manual_pdf_requested_.exchange(false)) {
				logging::info("manual pdf build requested by watch panel");
				start_pdf_build();
			}

			if (!std::filesystem::exists(watch_path)) {
				logging::fatal("watch directory not exists name={}", watch_path.string());
				std::this_thread::sleep_for(std::chrono::milliseconds(1000)); // 原代码缺 sleep，会打满 CPU
				continue;
			}

			// 按路径排序后再比较，避免目录遍历顺序变化造成抖动
			std::vector<file_stamp> files;
			std::error_code ec;

			for (auto it = std::filesystem::recursive_directory_iterator(
					 watch_path,
					 std::filesystem::directory_options::skip_permission_denied,
					 ec
				 );
				 it != std::filesystem::recursive_directory_iterator();
				 it.increment(ec)) {
				if (ec) {
					ec.clear();
					continue;
				}

				const auto &entry = *it;
				const std::filesystem::path path = entry.path().lexically_normal();
				if (is_generated(path)) {
					if (entry.is_directory()) {
						it.disable_recursion_pending();
					}
					continue;
				}

				if (entry.is_directory()) {
					continue;
				}

				const std::string path_name = path.string();
				const auto ext = path.extension();
				const bool is_theme = path_name.find("/theme/") != std::string::npos;
				const bool is_asset = path_name.find("/assets/") != std::string::npos;
				if (!(ext == ".md" || ext == ".yaml" || ext == ".json" || is_theme || is_asset)) {
					continue;
				}

				// stat 失败通常意味着文件在遍历中途被删除/替换，跳过即可，不要抛异常打断 watch
				std::error_code fec;
				const auto mtime = entry.last_write_time(fec);
				if (fec) {
					continue;
				}

				const auto size = entry.file_size(fec);
				if (fec) {
					continue;
				}

				files.push_back({path_name, mtime, size});
			}

			std::ranges::sort(files, {}, &file_stamp::path);

			if (!current_stamps) {
				// 首次建立基线，不触发构建（与原 current_hash 初始化行为一致）
				current_stamps = std::move(files);
			} else if (*current_stamps != files) {
				current_stamps = std::move(files);
				std::ignore = build();
			}

			wait_next_tick();
		}

		logging::info("watch server stopping, interrupt count={}", signals::interrupt_count());

		// 结束仍在运行的子进程（PDF 浏览器）：否则 join 后台 PDF 线程时会一直等它跑完。
		// 浏览器在 Teardown 阶段可能挂住很久，因此先给 SIGTERM 宽限期，超时再升级 SIGKILL。
		process::terminate_all(SIGTERM);
		const auto grace_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
		while (process::has_running_children() && std::chrono::steady_clock::now() < grace_deadline) {
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
		}

		process::terminate_all(SIGKILL);

		watch_server_.stop();
		if (server_thread.joinable()) {
			server_thread.join();
		}

		// 退出前等待后台 PDF 构建结束，避免线程被强行终止。
		wait_pdf_build();
	}

	namespace
	{
		// 产物类型：按输出文件名与扩展名区分，便于在表格里快速识别渲染结果。
		std::string output_type(const std::filesystem::path &relative)
		{
			const std::string name = relative.filename().string();
			if (relative.extension() == ".html") {
				if (name == "index.html") {
					return relative.parent_path().empty() ? "home" : "toc";
				}

				if (name == "stats.html") {
					return "stats";
				}

				if (name == "friends.html") {
					return "friends";
				}

				if (name == "search.html") {
					return "search";
				}

				if (name == "404.html") {
					return "404";
				}

				return "page";
			}

			if (name == "sitemap.xml") {
				return "sitemap";
			}

			if (name == "feed.xml") {
				return "feed";
			}

			if (relative.extension() == ".webmanifest") {
				return "manifest";
			}

			if (relative.extension() == ".bin") {
				return "index";
			}

			if (!relative.empty() && *relative.begin() == "assets") {
				return "asset";
			}

			return "file";
		}

		// 与磁盘上的文件比较渲染内容：文件不存在为 new，内容一致为 same，否则为 changed。
		std::string compare_with_content(const std::filesystem::path &file, const std::string &content)
		{
			std::error_code ec;
			if (!std::filesystem::is_regular_file(file, ec) || ec) {
				return "new";
			}

			std::ifstream stream(file, std::ios::binary);
			if (!stream.is_open()) {
				return "changed";
			}

			const std::string existing((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
			return existing == content ? "same" : "changed";
		}

	} // namespace

	int writer::check()
	{
		cmd_.dryrun = true;
		std::filesystem::current_path(cmd_.workdir);

		struct check_issue {
			bool error;
			std::string text;
		};

		std::vector<check_issue> issues;
		const auto report_issue = [&issues](const bool error, std::string text) {
			issues.push_back({error, std::move(text)});
		};

		const logging::logging_level previous_level = logging::set_level(logging::ERROR_LEVEL);
		// 干跑构建记录待写文件（不落盘），用于输出最终渲染产物清单
		capture_writes_ = true;
		const int build_code = build();
		logging::set_level(previous_level);

		const auto camus = conf_.camus();

		if (build_code != 0) {
			report_issue(true, std::format("dry-run build failed code={}", build_code));
		}

		size_t directories = 0;
		size_t articles = 0;
		size_t hidden = 0;
		size_t hidden_in_toc = 0;
		size_t words = 0;
		catalog::traverse_catalog_tree(catalog_, [&](const catalog::catalog_node &node, int) {
			if (node.is_directory()) {
				++directories;
				return;
			}

			if (node.path.extension() != ".md") {
				return;
			}

			++articles;
			words += node.render_data_.stats.word_count;

			if (node.property.visibility == catalog::hidden) {
				++hidden;
			} else if (node.property.visibility == catalog::hidden_in_toc) {
				++hidden_in_toc;
			}
		});

		const auto count_files = [](const std::filesystem::path &path) -> int {
			std::error_code ec;
			if (path.empty() || !std::filesystem::is_directory(path, ec) || ec) {
				return -1;
			}

			return filesystem::scan_path_files(path, 10000);
		};

		const int user_assets = count_files(camus.assets_dir);
		const int local_assets = count_files(paths::local_data_dir() / "assets");
		const int data_assets = count_files(paths::resource_assets_dir());

		if (user_assets <= 0 && local_assets <= 0 && data_assets <= 0) {
			report_issue(false, "no assets found; generated pages may have no styles or scripts");
		}

		const uint32_t safe_limit = camus.safe_clean_limit();
		const auto check_output_dir = [&report_issue,
									   safe_limit](const std::filesystem::path &path, const std::string &name) {
			std::error_code ec;
			if (!std::filesystem::is_directory(path, ec) || ec) {
				return;
			}

			const uint32_t scan_limit = std::max<uint32_t>(10000, safe_limit);
			const int files = filesystem::scan_path_files(path, scan_limit);
			if (static_cast<uint32_t>(files) > safe_limit) {
				report_issue(
					true,
					std::format("{} has {} files (>{}); build will abort: {}", name, files, safe_limit, path.string())
				);
			}
		};

		check_output_dir(camus.dest_dir(), "output dir");
		check_output_dir(camus.pdf_dir(), "pdf dir");

		const std::string pdf_engine_name = strings::trim_space(camus.pdf.engine);
		std::string pdf_state = "disabled";
		if (!pdf_engine_name.empty() && strings::to_lower(pdf_engine_name) != "disable") {
			const std::string engine = resolve_pdf_engine(pdf_engine_name);
			if (engine.empty()) {
				report_issue(true, std::format("pdf engine not found name={}", pdf_engine_name));
			}

			const bool has_template = !find_pdf_theme_path(CAMUS_PDF_TEMPLATE_NAME).empty();
			const bool has_style = !find_pdf_theme_path(CAMUS_PDF_STYLE_NAME).empty();
			const bool has_fonts = !find_pdf_theme_path(CAMUS_PDF_FONTS_NAME).empty();

			if (!has_template) {
				report_issue(true, "pdf theme page.html not found");
			}

			if (!has_style) {
				report_issue(true, "pdf theme style.css not found");
			}

			pdf_state = std::format(
				"{} template={} style={} fonts={}",
				engine.empty() ? pdf_engine_name : engine,
				has_template ? "ok" : "missing",
				has_style ? "ok" : "missing",
				has_fonts ? "ok" : "optional"
			);

			if (const std::string cover = strings::trim_space(camus.site.cover); !cover.empty()) {
				if (is_remote_url(cover)) {
					// --check 不下载远程封面，仅记录地址；实际构建时再下载。
					pdf_state += " cover=" + cover;
				} else {
					std::vector<std::filesystem::path> attempted;
					const std::filesystem::path cover_path =
						resolve_cover_image(cmd_.workdir, camus.source_dir, camus.assets_dir, cover, &attempted);

					if (cover_path.empty()) {
						std::string tried;
						for (const auto &path : attempted) {
							if (!tried.empty()) {
								tried += ", ";
							}

							tried += path.string();
						}

						report_issue(false, std::format("pdf cover image not found path={} tried=[{}]", cover, tried));
					} else {
						pdf_state += " cover=" + cover_path.string();
					}
				}
			}
		}

		// 检查 Front Matter：文章缺少整块 / title / create-time，以及目录缺少 SUMMARY.md
		// 或 SUMMARY.md 缺少 title，都记录到独立列表；--fix 时自动补全可修复项。
		std::vector<std::pair<std::string, std::string>> frontmatter_issues;
		std::vector<std::pair<std::string, std::string>> fixes;

		const auto display_path = [this](const std::filesystem::path &path) {
			std::error_code rel_ec;
			std::string result = std::filesystem::relative(path, cmd_.workdir, rel_ec).generic_string();
			return rel_ec ? path.generic_string() : result;
		};

		struct frontmatter_info {
			std::string raw;
			bool has_block = false;
			std::map<std::string, std::string> fields;
		};

		const auto read_frontmatter = [](const std::filesystem::path &path) {
			frontmatter_info info;
			info.raw = filesystem::read_file(path.string());
			auto lines = strings::split(info.raw, '\n');
			if (lines.empty() || strings::trim_space(strings::trim_right(lines.front(), "\r")) != "---") {
				return info;
			}

			info.has_block = true;
			size_t end = lines.size();
			for (size_t i = 1; i < lines.size(); ++i) {
				if (is_front_matter_delimiter(lines[i])) {
					end = i;
					break;
				}
			}

			std::vector<std::string> front_lines;
			front_lines.reserve(end > 1 ? end - 1 : 0);
			for (size_t i = 1; i < end; ++i) {
				front_lines.emplace_back(strings::trim_right(lines[i], "\r"));
			}

			try {
				const YAML::Node node = parse_front_matter_yaml(strings::string_join(front_lines, "\n"));
				if (node && node.IsMap()) {
					for (const auto &entry : node) {
						if (!entry.first.IsScalar() || !entry.second.IsScalar()) {
							continue;
						}

						const std::string key = strings::to_lower(strings::trim_space(entry.first.as<std::string>()));
						const std::string value = strings::trim_space(entry.second.as<std::string>());
						if (!key.empty() && !value.empty()) {
							info.fields.emplace(key, value);
						}
					}
				}
			} catch (const std::exception &) {
				// 非法 YAML 视为无有效字段，交由后续缺失检查报告
			}

			return info;
		};

		catalog::traverse_catalog_tree(catalog_, [&](const catalog::catalog_node &node, int) {
			if (node.is_directory()) {
				const std::filesystem::path dir_path =
					node.path == "/" ? camus.source_dir : camus.source_dir / node.path;
				const std::filesystem::path summary_path = dir_path / CAMUS_SUMMARY_NAME;
				std::error_code ec;
				if (!std::filesystem::is_regular_file(summary_path, ec) || ec) {
					if (cmd_.fix) {
						const std::string title =
							node.path == "/" ? (camus.site.title.empty() ? std::string("Home") : camus.site.title)
											 : node.path.filename().string();
						filesystem::write_file(summary_path.string(), std::format("---\ntitle: {}\n---\n", title));
						fixes.emplace_back(display_path(summary_path), "created");
					} else {
						frontmatter_issues.emplace_back(display_path(summary_path), "missing");
					}
				} else if (!read_frontmatter(summary_path).fields.contains("title")) {
					frontmatter_issues.emplace_back(display_path(summary_path), "title");
				}
				return;
			}

			if (node.path.extension() != ".md") {
				return;
			}

			const std::filesystem::path file_path = camus.source_dir / node.path;
			const frontmatter_info info = read_frontmatter(file_path);

			std::vector<std::string> problems;
			std::vector<std::string> missing_fields;
			bool has_invalid = false;

			if (!info.fields.contains("title")) {
				problems.emplace_back("title");
				missing_fields.emplace_back("title");
			}
			if (!info.fields.contains("create-time")) {
				problems.emplace_back("create-time");
				missing_fields.emplace_back("create-time");
			} else if (!is_valid_datetime(info.fields.at("create-time"))) {
				problems.emplace_back("create-time(invalid)");
				has_invalid = true;
			}

			if (const auto visibility = info.fields.find("visibility"); visibility != info.fields.end()) {
				const std::string value = strings::to_lower(strings::trim_space(visibility->second));
				if (value != "open" && value != "hidden" && value != "hidden_in_toc") {
					problems.emplace_back("visibility(invalid)");
					has_invalid = true;
				}
			}

			if (cmd_.fix && !has_invalid && !missing_fields.empty()) {
				std::vector<std::string> inserted;
				for (const auto &field : missing_fields) {
					if (field == "title") {
						inserted.emplace_back("title: " + title_from_stem(node.path.stem().string()));
					} else {
						time_t created = file_creation_time(file_path);
						if (created <= 0) {
							created = std::time(nullptr);
						}
						inserted.emplace_back("create-time: " + functions::format_time_t(created, "%Y-%m-%d %H:%M:%S"));
					}
				}

				const std::string lines = strings::string_join(inserted, "\n");
				std::string content = info.raw;
				if (info.has_block) {
					const auto newline = content.find('\n');
					content.insert(newline == std::string::npos ? content.size() : newline + 1, lines + "\n");
				} else {
					content = "---\n" + lines + "\n---\n\n" + content;
				}

				filesystem::write_file(file_path.string(), content);
				fixes.emplace_back(display_path(file_path), "added " + strings::string_join(missing_fields, ","));
			} else if (!problems.empty()) {
				frontmatter_issues.emplace_back(display_path(file_path), strings::string_join(problems, ","));
			}
		});

		const auto count_text = [](const int value) { return value < 0 ? std::string("-") : std::to_string(value); };

		// ── 汇总表 ──────────────────────────────────────────────
		table::print(
			"Check:",
			{"Item", "Value"},
			{
				{"workdir", cmd_.workdir.string()},
				{"source", camus.source_dir.string()},
				{"theme", camus.render.theme_name},
				{"public", camus.public_url.url.empty() ? "(none)" : camus.public_url.url},
				{"output", camus.dest_dir().string()},
				{"assets",
				 std::format(
					 "local={} .camus={} data={}",
					 count_text(user_assets),
					 count_text(local_assets),
					 count_text(data_assets)
				 )},
				{"pdf", pdf_state},
				{"catalog",
				 std::format(
					 "dirs={} articles={} hidden={} hidden_in_toc={} words={}",
					 directories,
					 articles,
					 hidden,
					 hidden_in_toc,
					 words
				 )},
				{"build", build_code == 0 ? "ok (dry-run)" : std::format("failed code={}", build_code)},
			}
		);

		// ── 最终渲染产物 ────────────────────────────────────────
		const std::filesystem::path dest_dir = std::filesystem::absolute(camus.dest_dir());
		const std::string path_prefix = camus.public_url.path_prefix;

		struct output_row {
			std::string type;
			std::string title;
			std::string url;
			std::string status;
		};

		std::map<std::string, output_row> outputs;

		// 从目录树取页面标题与相对 URL：目录索引页（toc）与文章页（page）。
		struct page_info {
			std::string title;
			std::string url;
		};

		std::map<std::string, page_info> pages;

		const auto url_path = [&path_prefix](const std::filesystem::path &path) {
			return filesystem::clean_path(path.string(), path_prefix);
		};

		catalog::traverse_catalog_tree(catalog_, [&](const catalog::catalog_node &node, const int depth) {
			if (node.is_directory()) {
				const std::filesystem::path dir_page =
					node.property.output_path.empty()
						? std::filesystem::path(std::format("{}/index.html", node.real_url().string()))
						: node.property.output_path;
				const std::string absolute = filesystem::clean_path(dir_page.string(), dest_dir.string());
				const std::string relative =
					std::filesystem::path(absolute).lexically_relative(dest_dir).generic_string();
				if (relative.empty() || relative.starts_with("..")) {
					return;
				}

				std::string url = url_path(node.real_url());
				if (url.empty()) {
					url = "/";
				}
				if (!url.ends_with('/')) {
					url += '/';
				}

				std::string title = node.property.display_name;
				if (depth == 0) {
					title = camus.site.title.empty() ? "Home" : camus.site.title;
				}
				pages[relative] = {title, url};
				return;
			}

			// 隐藏文章不参与渲染，不进入产物清单。
			if (node.path.extension() != ".md" || node.property.visibility == catalog::hidden) {
				return;
			}

			const std::string url = url_path(node.link_url());
			const std::string relative =
				std::filesystem::path(filesystem::clean_path(node.link_url().string(), "./")).generic_string();
			if (!relative.empty()) {
				pages[relative] = {node.property.display_name, url};
			}
		});

		for (const auto &[path, content] : pending_writes_) {
			const std::filesystem::path relative = path.lexically_relative(dest_dir);
			const std::string relative_path = relative.generic_string();
			if (relative_path.empty() || relative_path.starts_with("..")) {
				continue;
			}

			output_row row;
			row.type = output_type(relative);
			row.status = compare_with_content(dest_dir / relative, content);

			if (row.type == "page" && !pages.contains(relative_path)) {
				// 配置短路径时同一篇文章会同时写入真实 URL 与短路径，只展示规范 URL 一份。
				continue;
			}

			if (const auto found = pages.find(relative_path); found != pages.end()) {
				row.title = found->second.title;
				row.url = found->second.url;
			} else {
				row.url = url_path(std::filesystem::path("/" + relative_path));

				if (row.type == "stats") {
					row.title = "Stats";
				} else if (row.type == "friends") {
					row.title = "Friends";
				} else if (row.type == "search") {
					row.title = "Search";
				}
			}

			outputs[relative_path] = std::move(row);
		}

		// 资源文件按「数据目录 → .camus/assets → 本地 assets」叠加后提升到输出根目录。
		// 构建在扫描/渲染阶段失败时不会执行到资源输出，故仅在构建成功时列出。
		std::map<std::string, std::filesystem::path> asset_sources;
		const std::vector<std::filesystem::path> asset_dirs{
			paths::resource_assets_dir(),
			paths::local_data_dir() / "assets",
			camus.assets_dir
		};

		for (const auto &dir : asset_dirs) {
			if (build_code != 0 || dir.empty()) {
				continue;
			}

			std::error_code ec;
			if (!std::filesystem::is_directory(dir, ec) || ec) {
				continue;
			}

			for (const auto &entry : std::filesystem::recursive_directory_iterator(dir)) {
				std::error_code file_ec;
				if (!std::filesystem::is_regular_file(entry.path(), file_ec) || file_ec) {
					continue;
				}

				asset_sources[entry.path().lexically_relative(dir).generic_string()] = entry.path();
			}
		}

		const std::vector<std::string> removed_assets = removed_asset_names();
		for (const auto &[relative, source] : asset_sources) {
			if (std::ranges::find(removed_assets, relative) != removed_assets.end()) {
				continue;
			}

			const std::filesystem::path target = dest_dir / relative;
			std::error_code ec;
			const std::string extension = source.extension().string();
			const bool templated =
				extension == ".css" || extension == ".js" || extension == ".txt" || extension == ".json";

			std::string status = "new";
			if (std::filesystem::is_regular_file(target, ec) && !ec) {
				if (templated) {
					// 模板资源在构建时会被 inja 渲染，按渲染结果比较。
					const std::string expected =
						render::inja_render(inja_, filesystem::read_file(source.string()), conf_.json());
					status = compare_with_content(target, expected);
				} else {
					std::error_code size_ec;
					const uintmax_t size = std::filesystem::file_size(source, size_ec);
					const uintmax_t target_size = std::filesystem::file_size(target, ec);
					status = (ec || size_ec || target_size != size) ? "changed" : "same";
				}
			}

			outputs[relative] = {.type = "asset", .status = status};
		}

		// 远程 logo 在真实构建时下载并复制到输出根目录，干跑不下载，内容未知。
		const std::string logo = strings::trim_space(camus.site.html_image());
		if (build_code == 0 && camus.html.download_logo && is_remote_url(logo)) {
			const std::string name = "logo" + remote_image_extension(logo);
			std::error_code logo_ec;
			const bool exists = std::filesystem::is_regular_file(dest_dir / name, logo_ec) && !logo_ec;
			outputs[name] = {
				.type = "logo",
				.url = filesystem::clean_path("/" + name, path_prefix),
				.status = exists ? "changed" : "new",
			};
		}

		// 表格只表达渲染后的目录结构与文章，不逐条罗列资源文件：
		// 资源按顶层目录聚合（如 `css/`、`js/`），搜索索引分片整体记为一行。
		std::vector<std::vector<std::string>> rows;

		struct aggregate_row {
			size_t count = 0;
			std::string status = "same";
		};

		std::map<std::string, aggregate_row> asset_groups;
		aggregate_row search_index;

		const auto merge_status = [](std::string &accumulated, const std::string &status) {
			if (status == "changed" || accumulated == "changed") {
				accumulated = "changed";
			} else if (status == "new" || accumulated == "new") {
				accumulated = "new";
			} else {
				accumulated = "same";
			}
		};

		for (const auto &[path, row] : outputs) {
			const std::filesystem::path relative(path);

			if (row.type == "asset") {
				if (relative.has_parent_path()) {
					const std::string group = relative.begin()->string() + "/";
					auto &aggregated = asset_groups[group];
					++aggregated.count;
					merge_status(aggregated.status, row.status);
				} else {
					rows.push_back({path, "-", "-", row.status});
				}
				continue;
			}

			if (row.type == "index") {
				++search_index.count;
				merge_status(search_index.status, row.status);
				continue;
			}

			std::string display = path;
			if (row.type == "home" || row.type == "toc") {
				display = relative.parent_path().empty() ? "/" : relative.parent_path().generic_string() + "/";
			}

			rows.push_back({display, row.title.empty() ? "-" : row.title, row.url.empty() ? "-" : row.url, row.status});
		}

		for (const auto &[group, aggregated] : asset_groups) {
			rows.push_back(
				{group,
				 std::format("{} file{}", aggregated.count, aggregated.count == 1 ? "" : "s"),
				 "-",
				 aggregated.status}
			);
		}

		if (search_index.count > 0) {
			rows.push_back(
				{"search-index",
				 std::format("{} part{}", search_index.count, search_index.count == 1 ? "" : "s"),
				 "-",
				 search_index.status}
			);
		}

		// 输出目录中不在本次渲染结果里的文件（下一次真实构建会被清理）追加为 extra 行。
		std::vector<std::vector<std::string>> extra_rows;
		std::error_code dir_ec;
		if (std::filesystem::is_directory(dest_dir, dir_ec) && !dir_ec) {
			for (const auto &entry : std::filesystem::recursive_directory_iterator(dest_dir)) {
				std::error_code file_ec;
				if (!std::filesystem::is_regular_file(entry.path(), file_ec) || file_ec) {
					continue;
				}

				const std::string relative_path = entry.path().lexically_relative(dest_dir).generic_string();
				if (outputs.contains(relative_path)) {
					continue;
				}

				extra_rows.push_back({relative_path, "-", "-", "extra"});
			}
		}

		rows.insert(rows.end(), extra_rows.begin(), extra_rows.end());

		std::ranges::sort(rows, [](const auto &left, const auto &right) {
			const bool left_root = left.front() == "/";
			const bool right_root = right.front() == "/";
			if (left_root != right_root) {
				return left_root;
			}

			return left.front() < right.front();
		});

		if (!rows.empty()) {
			table::print("Output:", {"Path", "Title", "URL", "Status"}, rows);
		}

		// ── 问题与修复 ──────────────────────────────────────────
		if (!frontmatter_issues.empty()) {
			std::vector<std::vector<std::string>> rows;
			rows.reserve(frontmatter_issues.size());
			for (const auto &[file, missing] : frontmatter_issues) {
				rows.push_back({file, missing});
			}

			table::print("Front Matter:", {"File", "Problem"}, rows);
		} else {
			// 没有问题时也输出标题与结论，避免用户误以为检查被跳过。
			std::cout << '\n' << strings::coloring_bright_yellow("Front Matter:") << '\n';
			std::cout
				<< strings::coloring_green(
					   "OK: title / create-time present for all articles, SUMMARY.md with title for all directories"
				   )
				<< '\n';
		}

		if (!fixes.empty()) {
			std::vector<std::vector<std::string>> rows;
			rows.reserve(fixes.size());
			for (const auto &[file, action] : fixes) {
				rows.push_back({file, action});
			}

			table::print("Fixes:", {"File", "Action"}, rows);
		}

		if (!issues.empty()) {
			std::vector<std::vector<std::string>> rows;
			rows.reserve(issues.size());
			for (const auto &issue : issues) {
				rows.push_back({issue.error ? "error" : "warn", issue.text});
			}

			table::print("Issues:", {"Level", "Message"}, rows);
		}

		bool failed = build_code != 0;
		for (const auto &issue : issues) {
			failed = failed || issue.error;
		}

		std::cout << '\n'
				  << (failed ? strings::coloring_red("Result: FAILED") : strings::coloring_green("Result: OK")) << '\n';
		return failed ? 1 : 0;
	}

	int writer::build()
	{
		// HTML 构建串行执行：监听主循环与控制面板触发的构建不能并发。
		std::unique_lock build_guard(build_mutex_);

		std::filesystem::current_path(cmd_.workdir);

		if (cmd_.dryrun) {
			logging::info("camus running on dryrun mode");
		}

		conf_.reload();

		// HTML 同层排序（html.sort，默认目录优先 + 时间倒序），与 pdf.sort 共用同一套逻辑。
		html_sort_spec_ =
			parse_sort_spec(conf_.camus().html.sort, "html", sort_spec{config::PDF_SORT_DIR_FIRST, true, true});

		// 启动时自动更新：在后台子进程中异步执行，结果不影响构建；watch 重建不重复执行。
		// auto = 下载并安装，check-only = 仅检测并打印链接，disable = 跳过。
		if (!auto_update_checked_ && !cmd_.dryrun) {
			const std::string &mode = conf_.camus().auto_check_update;
			if (mode == "auto" || mode == "check-only") {
				auto_update_checked_ = true;
				run_update_detached(mode == "auto");
			}
		}

		if (catalog_ = catalog::build_catalog_tree(conf_.camus().source_dir); catalog_.empty()) {
			logging::warn("No articles found");
			return 1;
		}

		prepare_remote_cover();

		const auto html_started = std::chrono::steady_clock::now();

		emit_article();
		emit_toc();
		emit_friends();
		emit_search();
		emit_not_found();
		emit_sitemap();
		emit_feed();
		emit_assets();
		emit_pwa();

		// 监听模式：确保输出目录存在控制面板脚本 watch.js。
		ensure_watch_script();

		const size_t html_files = pending_writes_.size();
		size_t html_bytes = 0;
		for (const auto &[path, content] : pending_writes_) {
			html_bytes += content.size();
		}

		flush_writes();

		// html.download_logo：把下载后的 HTML 图片（logo）写入 HTML 输出根目录，供模板本地引用。
		if (conf_.camus().html.download_logo && !remote_logo_path_.empty()) {
			const std::filesystem::path target =
				conf_.camus().dest_dir() / ("logo" + remote_logo_path_.extension().string());
			std::error_code ec;
			std::filesystem::create_directories(target.parent_path(), ec);
			if (!std::filesystem::copy_file(
					remote_logo_path_,
					target,
					std::filesystem::copy_options::overwrite_existing,
					ec
				)) {
				logging::warn(
					"logo image copy to html failed source={} target={} error={}",
					remote_logo_path_.string(),
					target.string(),
					ec.message()
				);
			}
		}

		const double html_elapsed =
			std::chrono::duration<double>(std::chrono::steady_clock::now() - html_started).count();
		logging::info("html build complete files={} bytes={} elapsed={:.2f}s", html_files, html_bytes, html_elapsed);

		// 统计参与构建的文章数（控制面板展示内容数量）。
		size_t article_count = 0;
		catalog::traverse_catalog_tree(catalog_, [&](const catalog::catalog_node &node, int) {
			if (node.is_directory() || node.path.extension() != ".md") {
				return;
			}

			if (node.property.visibility != catalog::hidden) {
				++article_count;
			}
		});

		{
			std::lock_guard guard(status_mutex_);
			++status_.html_seq;
			status_.html_time = std::time(nullptr);
			status_.html_elapsed = html_elapsed;
			status_.html_files = html_files;
			status_.html_bytes = html_bytes;
			status_.html_articles = article_count;
			status_.html_words = content_words_;
		}

		// html.copy_pdf：输出目录每次构建都会被清空，
		// 这里把已生成的 PDF 重新复制到 HTML 输出根目录。
		if (conf_.camus().html.copy_pdf) {
			std::string pdf_source;
			std::string pdf_name;
			{
				std::lock_guard guard(status_mutex_);
				pdf_source = status_.pdf_path;
				pdf_name = status_.pdf_file;
			}

			if (!pdf_source.empty() && !pdf_name.empty()) {
				const std::filesystem::path target = conf_.camus().dest_dir() / pdf_name;
				std::error_code copy_ec;
				if (std::filesystem::exists(pdf_source, copy_ec) && !copy_ec &&
					std::filesystem::copy_file(
						pdf_source,
						target,
						std::filesystem::copy_options::overwrite_existing,
						copy_ec
					) &&
					!copy_ec) {
					logging::debug("pdf copied to html dest={}", target.string());
				}
			}
		}

		// ── PDF 构建 ──────────────────────────────
		// PDF 在后台线程构建：监听模式只在首次构建时自动生成，
		// 之后由控制面板手动触发；非监听模式等待构建完成再返回。
		const std::string pdf_engine = strings::trim_space(conf_.camus().pdf.engine);
		const bool pdf_enabled = !pdf_engine.empty() && strings::to_lower(pdf_engine) != "disable" && !cmd_.dryrun;
		if (pdf_enabled && (!cmd_.watch || !pdf_auto_started_)) {
			if (cmd_.watch) {
				pdf_auto_started_ = true;
			}

			// 释放构建锁：PDF 线程需要读取 HTML 输出目录（字体与样式）。
			build_guard.unlock();

			start_pdf_build();

			if (!cmd_.watch) {
				// 非监听模式：等待 PDF 构建完成后再退出。
				wait_pdf_build();
			}

			build_guard.lock();
		}

		std::error_code cleanup_ec;
		if (!remote_logo_path_.empty() && remote_logo_path_ != remote_cover_path_) {
			std::filesystem::remove(remote_logo_path_, cleanup_ec);
		}

		remote_logo_path_.clear();

		if (!remote_cover_path_.empty()) {
			std::filesystem::remove(remote_cover_path_, cleanup_ec);
			remote_cover_path_.clear();
		}

		return 0;
	}
} // namespace camus
