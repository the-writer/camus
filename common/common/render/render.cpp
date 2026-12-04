#include "render.h"

#include <cstring>
#include <memory>
#include <mutex>

#include "cmark-gfm-core-extensions.h"
#include "cmark-gfm-extension_api.h"
#include "common/error/error.h"
#include "common/str/str.h"

namespace render
{
	namespace
	{
		// once_flag 同样常驻（进程退出时不销毁）：
		// 退出阶段若仍有线程渲染 Markdown，销毁后的 once_flag 会让
		// std::call_once 抛出 std::system_error 并终止进程。
		std::once_flag &once_registry()
		{
			static std::once_flag *instance = new std::once_flag();
			return *instance;
		}

		void ensure_markdown_extensions()
		{
			std::call_once(once_registry(), [] { cmark_gfm_core_extensions_ensure_registered(); });
		}

		// 递归收集节点下的可见文本
		void collect_text(cmark_node *node, const bool include_code, std::string &out)
		{
			for (cmark_node *child = cmark_node_first_child(node); child != nullptr; child = cmark_node_next(child)) {
				switch (cmark_node_get_type(child)) {
				case CMARK_NODE_TEXT: {
					const char *literal = cmark_node_get_literal(child);
					if (literal != nullptr) {
						out += literal;
					}
					break;
				}
				case CMARK_NODE_CODE:
					if (include_code) {
						const char *literal = cmark_node_get_literal(child);
						if (literal != nullptr) {
							out += literal;
						}
					}
					break;
				case CMARK_NODE_CODE_BLOCK:
					if (include_code) {
						const char *literal = cmark_node_get_literal(child);
						if (literal != nullptr) {
							out += literal;
							out += "\n";
						}
					}
					break;
				case CMARK_NODE_SOFTBREAK:
				case CMARK_NODE_LINEBREAK:
					out += "\n";
					break;
				default:
					collect_text(child, include_code, out);
					break;
				}
			}
		}
	} // namespace

	std::string render_markdown(const char *html, const std::string &engine, const int opt)
	{
		if (engine == "cmark-gfm") {
			ensure_markdown_extensions();

			const std::unique_ptr<cmark_parser, decltype(&cmark_parser_free)> parser{
				cmark_parser_new(opt),
				cmark_parser_free
			};

			if (!parser) {
				return {};
			}

			// 常用 GFM 扩展：表格、删除线、自动链接、任务列表。
			for (const char *name : {"table", "strikethrough", "autolink", "tasklist"}) {
				if (cmark_syntax_extension *extension = cmark_find_syntax_extension(name)) {
					cmark_parser_attach_syntax_extension(parser.get(), extension);
				}
			}

			cmark_parser_feed(parser.get(), html, strlen(html));

			const std::unique_ptr<cmark_node, decltype(&cmark_node_free)> document{
				cmark_parser_finish(parser.get()),
				cmark_node_free
			};

			if (!document) {
				return {};
			}

			const std::unique_ptr<char, decltype(&free)> html_ptr{
				cmark_render_html(document.get(), opt, cmark_parser_get_syntax_extensions(parser.get())),
				free
			};

			if (!html_ptr) {
				return {};
			}

			return std::string{html_ptr.get()};
		}

		logging::fatal("unsupported engine type name={}", engine);
		return "";
	}

	std::string extract_markdown_text(const std::string &markdown, const bool include_code)
	{
		ensure_markdown_extensions();

		const std::unique_ptr<cmark_parser, decltype(&cmark_parser_free)> parser{
			cmark_parser_new(CMARK_OPT_DEFAULT),
			cmark_parser_free
		};

		if (!parser) {
			return {};
		}

		// 与 render_markdown 保持一致：启用常用 GFM 扩展（表格、删除线、自动链接、任务列表）。
		for (const char *name : {"table", "strikethrough", "autolink", "tasklist"}) {
			if (cmark_syntax_extension *extension = cmark_find_syntax_extension(name)) {
				cmark_parser_attach_syntax_extension(parser.get(), extension);
			}
		}

		cmark_parser_feed(parser.get(), markdown.data(), markdown.size());

		const std::unique_ptr<cmark_node, decltype(&cmark_node_free)> document{
			cmark_parser_finish(parser.get()),
			cmark_node_free
		};

		if (!document) {
			return {};
		}

		std::string text;
		collect_text(document.get(), include_code, text);

		return text;
	}

	std::string inja_render(inja::Environment env, const std::string &html, const nlohmann::json &data)
	{
		try {
			return env.render(html, data);
		} catch (const inja::InjaError &e) {
			std::cout << strings::mark_string(html, e.location.line, e.location.column);
			logging::fatal("failed to render html error={}", e.what());
		}

		return "";
	}

	static inja::Environment inja_env;

	std::string inja_render(const std::string &html, const nlohmann::json &data)
	{
		return inja_render(inja_env, html, data);
	}
} // namespace render
