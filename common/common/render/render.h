#pragma once

#include <string>

#include "cmark-gfm.h"
#include "inja/inja.hpp"

namespace render
{
	std::string render_markdown(const char *html, const std::string &engine, const int opt = CMARK_OPT_DEFAULT);

	// 提取 Markdown 的可见文本：去掉标记语法（标题、强调、链接、列表等），
	// 保留正文文字；include_code 为 true 时同时保留代码块与行内代码的内容。
	std::string extract_markdown_text(const std::string &markdown, const bool include_code = false);

	std::string inja_render(inja::Environment env, const std::string &html, const nlohmann::json &data);
	std::string inja_render(const std::string &html, const nlohmann::json &data);
} // namespace render
