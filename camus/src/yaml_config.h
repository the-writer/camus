#pragma once

#include <cstdint>
#include <expected>
#include <iostream>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include "common/filesystem/filesystem.h"
#include "nlohmann/json.hpp"

namespace camus::config
{
	// 站点默认标题：camus.yaml 未配置 site.title 时使用
	inline constexpr const char *default_site_title = "A mysterious site";

	struct friend_link_conf {
		std::string title;
		std::string desc;
		std::string link_url;
		std::string image_url;

		NLOHMANN_DEFINE_TYPE_INTRUSIVE(friend_link_conf, title, desc, link_url, image_url);
	};

	struct route_transfer_conf {
		std::filesystem::path source;
		std::filesystem::path target;

		NLOHMANN_DEFINE_TYPE_INTRUSIVE(route_transfer_conf, source, target);
	};

	struct route_conf {
		std::string path;
		std::string title;
		std::string subtitle;
		std::string description;
		// PDF 封面图（Front Matter `cover`，兼容旧键 `cover_image`）
		std::string cover;
		// HTML 主题用图（Front Matter `logo`，为空时回退 `cover`）
		std::string logo;
		std::vector<route_transfer_conf> transfers;

		NLOHMANN_DEFINE_TYPE_INTRUSIVE(route_conf, path, title, subtitle, description, cover, logo, transfers);

		// HTML 实际使用的图片：优先 logo，未设置时回退 cover（兼容旧站点的封面图）。
		[[nodiscard]] std::string html_image() const
		{
			return logo.empty() ? cover : logo;
		}

		[[nodiscard]] std::filesystem::path match_transfer(const std::filesystem::path &path) const
		{
			for (const auto &[source, target] : transfers) {
				if (filesystem::path_equal(path, source, true)) {
					return target;
				}
			}

			return {};
		}
	};

	// SUMMARY.md Front Matter 的 exclude 字段：控制目录的排除范围
	enum class summary_exclude : uint8_t {
		none = 0,  // 未设置或取值非法
		stats = 1, // 仅从内容统计中排除该目录
		all = 2,   // 与 private 同等处理：任何环节都忽略该目录
	};

	inline constexpr const char *pdf_page_size_default = "A4";
	inline constexpr const char *pdf_page_margin_default = "20mm 18mm";
	inline constexpr const char *pdf_page_font_size_default = "10pt";

	struct pdf_page_conf {
		std::string size = pdf_page_size_default;
		std::string margin = pdf_page_margin_default;
		// 正文字号，仅支持 pt；其它字号由模板基于该值按比例计算
		std::string font_size = pdf_page_font_size_default;
		// 标题下的信息行：words / read-times / created-time 的组合，空则不显示。
		std::vector<std::string> meta;

		NLOHMANN_DEFINE_TYPE_INTRUSIVE(pdf_page_conf, size, margin, font_size, meta);
	};

	struct pdf_toc_conf {
		// 为 true 时目录与书签标题带 "1. " 序号，正文标题不变。
		bool index = false;

		NLOHMANN_DEFINE_TYPE_INTRUSIVE(pdf_toc_conf, index);
	};

	enum pdf_sort_mode : uint8_t {
		PDF_SORT_FILE_FIRST = 0,
		PDF_SORT_DIR_FIRST = 1,
		PDF_SORT_MIXED = 2,
	};

	inline void to_json(nlohmann::json &json, const pdf_sort_mode &mode)
	{
		switch (mode) {
		case PDF_SORT_DIR_FIRST:
			json = "dir_first";
			break;
		case PDF_SORT_MIXED:
			json = "mixed";
			break;
		case PDF_SORT_FILE_FIRST:
		default:
			json = "file_first";
			break;
		}
	}

	inline void from_json(const nlohmann::json &json, pdf_sort_mode &mode)
	{
		const std::string value = json.is_string() ? json.get<std::string>() : "";
		if (value == "dir_first") {
			mode = PDF_SORT_DIR_FIRST;
		} else if (value == "mixed") {
			mode = PDF_SORT_MIXED;
		} else {
			mode = PDF_SORT_FILE_FIRST;
		}
	}

	struct pdf_conf {
		std::string engine;
		std::vector<std::string> build;
		pdf_page_conf page;
		pdf_toc_conf toc;
		// 自动分卷：by_year（默认，含时间键时按 UTC 年份自动分卷）/ disable（不自动分卷，
		// 仅沿用已有的目录结构）。见 §3.3.1。
		std::string auto_volume = "by_year";
		// 排序键数组：组顺序（file_first / dir_first / mixed）+ 可选的二次时间排序
		// （time_asc / time_desc）。默认文件优先、时间正序。
		std::vector<std::string> sort = {"file_first", "time_asc"};

		NLOHMANN_DEFINE_TYPE_INTRUSIVE(pdf_conf, engine, build, page, toc, auto_volume, sort);
	};

	enum camus_theme_type : uint8_t {
		CAMUS_THEME_TYPE_HOME,
		CAMUS_THEME_TYPE_PAGE,
		CAMUS_THEME_TYPE_STATS,
		CAMUS_THEME_TYPE_FRIENDS,
		CAMUS_THEME_TYPE_SEARCH,
		CAMUS_THEME_TYPE_NOT_FOUND,
	};

	struct html_conf {
		// cmark-gfm 选项名列表，对应旧顶层 markdown / markdown_options
		std::vector<std::string> build;
		// 为 true 时把生成的 PDF 复制到 HTML 输出根目录
		bool copy_pdf = false;
		// 为 true 时在构建前下载 URL 封面到本地，并让 HTML/PDF 使用本地副本
		bool download_logo = false;
		// 为 true 时输出 PWA 资源（manifest / service worker / 图标）
		bool pwa = true;
		// HTML 同层排序键数组：组顺序（file_first / dir_first / mixed）+ 可选的二次时间排序
		// （time_asc / time_desc）。默认目录优先、时间倒序。
		std::vector<std::string> sort = {"dir_first", "time_desc"};

		NLOHMANN_DEFINE_TYPE_INTRUSIVE(html_conf, build, copy_pdf, download_logo, pwa, sort);
	};

	struct render_conf {
		std::string theme_name = "default";
		std::string html_engine = "default";
		std::string markdown_engine = "cmark-gfm";
		int markdown_options = 0;
		// 主题数据
		std::unordered_map<camus_theme_type, std::string> theme;

		NLOHMANN_DEFINE_TYPE_INTRUSIVE(render_conf, theme_name, html_engine, markdown_engine);
	};

	struct output_conf {
		bool sitemap = true;
		std::string filename_case = "keep";
		bool rss = true;
		std::filesystem::path dest_dir = "dist/html";
		// 构建前安全清理阈值：输出目录条目数超过该值则拒绝自动删除（build.safe_clean_limit）。
		uint32_t safe_clean_limit = 300;
		// 是否读取文章 Front Matter 的 remark 字段（build.with_remark）。
		bool with_remark = false;

		NLOHMANN_DEFINE_TYPE_INTRUSIVE(
			output_conf, sitemap, filename_case, rss, dest_dir, safe_clean_limit, with_remark
		);
	};

	struct public_url_conf {
		std::string url;
		std::string protocol;
		std::string domain_name;
		std::string path_prefix;

		NLOHMANN_DEFINE_TYPE_INTRUSIVE(public_url_conf, url, protocol, domain_name, path_prefix);

		[[nodiscard]] std::string full_prefix() const
		{
			return std::format("{}{}{}", protocol, domain_name, path_prefix);
		}
	};

	struct camus_conf {
		std::filesystem::path source_dir = "";
		std::filesystem::path assets_dir = "";
		// 站点属性
		route_conf site;
		// 输出
		output_conf output;
		// 对外访问地址（自动拆解为 protocol/domain_name/path_prefix）
		public_url_conf public_url;
		// 渲染
		render_conf render;
		// HTML 渲染选项（build）与 PDF 回拷开关（copy_pdf）
		html_conf html;
		// PDF 引擎、参数与排序
		pdf_conf pdf;
		// 启动时自动更新策略：auto（下载并安装）/ check-only（仅检测）/ disable
		std::string auto_check_update = "auto";
		// 友情链接
		std::vector<friend_link_conf> friends;

		[[nodiscard]] std::filesystem::path dest_dir() const
		{
			return output.dest_dir;
		}

		// 输出根目录（dest_dir 的父目录，如 ./dist），PDF 与缓存等同级产物都放在其下。
		[[nodiscard]] std::filesystem::path dist_dir() const
		{
			return output.dest_dir.parent_path();
		}

		[[nodiscard]] std::filesystem::path pdf_dir() const
		{
			return dist_dir() / "pdf";
		}

		[[nodiscard]] uint32_t safe_clean_limit() const
		{
			return output.safe_clean_limit;
		}

		std::string get_theme(const camus_theme_type &theme)
		{
			return render.theme.at(theme);
		}
	};

	class yaml_config
	{
		nlohmann::json public_config_;

		camus_conf camus_;
		std::vector<route_conf> routes_;
		// 展平后的搬运规则（source 已解析为完整源目录路径）
		std::vector<route_transfer_conf> transfers_;

		const std::string filename_;
		std::string yaml_contents_;

		// 监听模式：本地访问时 public_url 无效，解析后清空
		bool watch_mode_ = false;

		void supplement_other_vars();

	  public:
		explicit yaml_config(const std::string &filename);
		void set_watch_mode(bool enabled);
		void reload();

		[[nodiscard]] camus_conf camus() const;
		[[nodiscard]] nlohmann::json json() const;
		// 覆盖模板中的 site.logo（及旧字段 site.cover_image），用于下载后的本地图片路径
		void set_logo_display_path(const std::string &path);
		[[nodiscard]] std::map<std::string, std::string> map() const;
		[[nodiscard]] std::string render_var(const std::string &data) const;
		[[nodiscard]] std::expected<route_conf, std::string> match_route(const std::filesystem::path &path) const;
		// 在所有路由的 transfers 中查找匹配 path 的搬运目标（支持子目录 source）
		[[nodiscard]] std::filesystem::path match_transfer(const std::filesystem::path &path) const;
	};

	// 读取目录 SUMMARY.md 的标题：Front Matter 的 title，缺省回退正文首个一级标题；无标题时返回空串
	[[nodiscard]] std::string read_summary_title(const std::filesystem::path &dir);
	// 读取目录 SUMMARY.md 的 exclude 字段（Front Matter 顶层键 `exclude`）：
	// `stats` 表示该目录不参与内容统计；`all` 表示与 private 同等处理（任何环节都忽略）。
	// 未设置或取值非法时返回 summary_exclude::none。
	[[nodiscard]] summary_exclude read_summary_exclude(const std::filesystem::path &dir);
} // namespace camus::config
