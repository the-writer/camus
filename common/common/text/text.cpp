#include "text.h"

#include <cmath>
#include <cstddef>
#include <vector>

#include "common/render/render.h"
#include "common/str/str.h"

namespace text
{
	namespace
	{
		struct range {
			uint32_t begin;
			uint32_t end;
		};

		// 标点符号区间：Unicode 通用标点类（P*）的常用部分，覆盖 ASCII 标点、
		// Latin-1 标点、通用标点、CJK 符号与标点、竖排表意标点与全角形式。
		constexpr range PUNCTUATION_RANGES[] = {
			{0x21, 0x2F},	  // ! " # $ % & ' ( ) * + , - . /
			{0x3A, 0x3F},	  // : ; < = > ?
			{0x5B, 0x5D},	  // [ \ ]
			{0x5F, 0x5F},	  // _
			{0x7B, 0x7D},	  // { | }
			{0xA1, 0xA1},	  // ¡
			{0xA7, 0xA7},	  // §
			{0xAB, 0xAB},	  // «
			{0xB6, 0xB7},	  // ¶ ·
			{0xBB, 0xBB},	  // »
			{0xBF, 0xBF},	  // ¿
			{0x2010, 0x2027}, // – — ‘ ’ “ ” … † ‡ • ‰
			{0x2030, 0x205E}, // ‰ ‱ ※ ‼ ⁄ ℃ 々
			{0x3001, 0x303F}, // 、。〈〉《》「」『』【】〔〕〜 …
			{0xFE10, 0xFE19}, // ︐-︙ 竖排标点
			{0xFE30, 0xFE6B}, // ︠-﹯ 表意标点
			{0xFF01, 0xFF20}, // ！＂＃…～ 全角形式
			{0xFF3B, 0xFF40}, // ［＼］＾＿｀
			{0xFF5B, 0xFF65}, // ｛｜｝～｟｠｡｢｣､･
		};

		bool in_ranges(const uint32_t cp, const range *ranges, const size_t count)
		{
			for (size_t i = 0; i < count; i++) {
				if (cp >= ranges[i].begin && cp <= ranges[i].end) {
					return true;
				}
			}

			return false;
		}

		bool is_punctuation(const uint32_t cp)
		{
			return in_ranges(cp, PUNCTUATION_RANGES, std::size(PUNCTUATION_RANGES));
		}

		// 中文字符：CJK 基本区与扩展 A 区（与站点统计口径一致）
		bool is_chinese(const uint32_t cp)
		{
			return (cp >= 0x4E00 && cp <= 0x9FFF) || (cp >= 0x3400 && cp <= 0x4DBF);
		}

		bool is_english_letter(const uint32_t cp)
		{
			return (cp >= 0x41 && cp <= 0x5A) || (cp >= 0x61 && cp <= 0x7A);
		}

		bool is_digit(const uint32_t cp)
		{
			return cp >= 0x30 && cp <= 0x39;
		}

		// 统计行数：以换行符分隔，末尾没有换行时不额外计入空行
		uint64_t count_lines(const std::string &content)
		{
			if (content.empty()) {
				return 0;
			}

			uint64_t lines = 0;
			for (const char c : content) {
				if (c == '\n') {
					lines++;
				}
			}

			if (content.back() != '\n') {
				lines++;
			}

			return lines;
		}

		// 解码一个 UTF-8 字符，返回码点并写入字符长度；非法字节按单字节跳过
		uint32_t decode_utf8(const std::string &str, const size_t index, size_t &length)
		{
			const auto lead = static_cast<unsigned char>(str[index]);
			size_t size = 1;
			uint32_t cp = lead;

			if ((lead & 0x80) == 0) {
				size = 1;
				cp = lead;
			} else if ((lead & 0xE0) == 0xC0) {
				size = 2;
				cp = lead & 0x1F;
			} else if ((lead & 0xF0) == 0xE0) {
				size = 3;
				cp = lead & 0x0F;
			} else if ((lead & 0xF8) == 0xF0) {
				size = 4;
				cp = lead & 0x07;
			} else {
				length = 1;
				return 0xFFFD;
			}

			if (index + size > str.size()) {
				length = 1;
				return 0xFFFD;
			}

			for (size_t i = 1; i < size; i++) {
				const auto next = static_cast<unsigned char>(str[index + i]);
				if ((next & 0xC0) != 0x80) {
					length = 1;
					return 0xFFFD;
				}

				cp = cp << 6 | next & 0x3F;
			}

			length = size;
			return cp;
		}
	} // namespace

	std::string strip_front_matter(const std::string &content)
	{
		// 用字符串分隔版本拆分，保留空行（字符分隔版本会丢掉开头的空行）。
		const std::vector<std::string> lines = strings::split(content, "\n");
		if (lines.empty() || strings::trim_space(lines.front()) != "---") {
			return content;
		}

		for (size_t i = 1; i < lines.size(); i++) {
			if (strings::trim_space(lines[i]) == "---") {
				const std::vector<std::string> body(lines.begin() + static_cast<std::ptrdiff_t>(i) + 1, lines.end());
				return strings::string_join(body, "\n");
			}
		}

		return content;
	}

	metrics count_text(const std::string &content)
	{
		metrics m;
		for (size_t i = 0; i < content.size();) {
			size_t length = 0;
			const uint32_t cp = decode_utf8(content, i, length);
			i += length;

			if (is_chinese(cp)) {
				m.chinese++;
			} else if (is_english_letter(cp)) {
				m.english++;
			} else if (is_digit(cp)) {
				m.digits++;
			} else if (is_punctuation(cp)) {
				m.punctuation++;
			}
		}

		// 字数口径与站点统计页一致：中文按字计，英文字母与数字按 5 个字符折算 1 字
		m.words = m.chinese + static_cast<uint64_t>(std::ceil(static_cast<double>(m.english + m.digits) / 5.0));

		return m;
	}

	metrics count_markdown(const std::string &content)
	{
		const std::string body = strip_front_matter(content);

		metrics m;
		m.lines = count_lines(body);
		m += count_text(render::extract_markdown_text(body, false));

		return m;
	}
} // namespace text
