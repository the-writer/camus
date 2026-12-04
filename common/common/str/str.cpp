#include "str.h"

#include <algorithm>
#include <iomanip>
#include <iostream>
#include <random>
#include <regex>
#include <sstream>

#include <openssl/evp.h>

namespace strings
{
	static std::random_device rand_dev;
	static std::mt19937 rand_generator(rand_dev());

	std::vector<std::string> split(const std::string_view &s, const char delimiter)
	{
		std::vector<std::string> tokens;
		std::string token;
		std::istringstream token_stream(std::string(s.begin(), s.end()));

		while (std::getline(token_stream, token, delimiter)) {
			tokens.push_back(token);
		}

		return tokens;
	}

	std::vector<std::string> split(std::string_view s, const std::string_view delimiter, const size_t n)
	{
		std::vector<std::string> result;
		if (delimiter.empty()) {
			result.emplace_back(s);
			return result;
		}

		constexpr size_t unlimited = std::string_view::npos;
		const size_t max_parts = n == 0 ? unlimited : n;
		size_t pos = 0;
		while (result.size() + 1 < max_parts) {
			const auto found = s.find(delimiter, pos);
			if (found == std::string_view::npos) {
				break;
			}

			result.emplace_back(s.substr(pos, found - pos));
			pos = found + delimiter.size();
		}

		result.emplace_back(s.substr(pos));
		return result;
	}

	std::string rand_string(const uint16_t len)
	{
		const std::string str = "wasdijklnm";
		std::uniform_int_distribution digit(0, 9);

		std::string res;
		for (int i = 0; i < len; ++i) {
			res.append(std::to_string(digit(rand_generator)));
		}

		return res;
	}

	std::string uuid_v4()
	{
		std::uniform_int_distribution hex_digit(0, 15); // 16个值: 0-15
		std::uniform_int_distribution variant(8, 11);	// 4个值: 8,9,10,11

		std::string uuid;
		uuid.reserve(36);

		for (int i = 0; i < 36; ++i) {
			if (i == 8 || i == 13 || i == 18 || i == 23) {
				uuid += '-'; // 分隔符
			} else {
				int digit;
				if (i == 14) {						 // 版本号位置 (第15个字符, 索引14)
					digit = 4;						 // UUID v4 固定为4
				} else if (i == 19) {				 // 变体位置 (第20个字符, 索引19)
					digit = variant(rand_generator); // 8, 9, 10(a), 11(b)
				} else {
					digit = hex_digit(rand_generator); // 0-15
				}

				uuid += "0123456789abcdef"[digit];
			}
		}

		return uuid;
	}

	std::string sha1_hex(const std::string &data)
	{
		unsigned char digest[EVP_MAX_MD_SIZE];
		unsigned int digest_length = 0;

		EVP_MD_CTX *ctx = EVP_MD_CTX_new();
		if (ctx == nullptr) {
			error::panic("failed to create sha1 context");
		}

		if (EVP_DigestInit_ex(ctx, EVP_sha1(), nullptr) != 1 || EVP_DigestUpdate(ctx, data.data(), data.size()) != 1 ||
			EVP_DigestFinal_ex(ctx, digest, &digest_length) != 1) {
			EVP_MD_CTX_free(ctx);
			error::panic("failed to compute sha1");
		}

		EVP_MD_CTX_free(ctx);

		static constexpr char hex[] = "0123456789abcdef";
		std::string result;
		result.reserve(digest_length * 2);
		for (unsigned int i = 0; i < digest_length; ++i) {
			result += hex[digest[i] >> 4];
			result += hex[digest[i] & 0x0F];
		}
		return result;
	}

	std::string trim_space(const std::string &str)
	{
		const size_t first = str.find_first_not_of(" \n\r\t\f\v");
		if (first == std::string::npos) {
			return ""; // 如果全是空白字符，则返回空字符串
		}

		const size_t last = str.find_last_not_of(" \n\r\t\f\v");
		return str.substr(first, last - first + 1);
	}

	std::string trim_left(const std::string &s, const std::string &remove)
	{
		if (remove.empty()) {
			return s;
		}

		size_t pos = 0;
		const size_t len = remove.size();
		const size_t n = s.size();
		while (pos + len <= n && s.compare(pos, len, remove) == 0) {
			pos += len;
		}

		return s.substr(pos);
	}

	std::string trim_right(const std::string &s, const std::string &remove)
	{
		if (remove.empty()) {
			return s;
		}

		const size_t len = remove.size();
		size_t pos = s.size();
		while (pos >= len && s.compare(pos - len, len, remove) == 0) {
			pos -= len;
		}

		return s.substr(0, pos);
	}

	std::string trim(const std::string &s, const std::string &remove)
	{
		return trim_right(trim_left(s, remove), remove);
	}

	std::string replace(const std::string &str, const std::string &from, const std::string &to)
	{
		std::string data = str;
		size_t start_pos = 0;
		while ((start_pos = data.find(from, start_pos)) != std::string::npos) {
			data.replace(start_pos, from.length(), to);
			start_pos += to.length();
		}

		return data;
	}

	std::string replace(const std::string &str, const std::map<std::string, std::string> &ctx, const bool deep)
	{
		std::string result = str;

		for (const auto &[from, to] : ctx) {
			if (!from.starts_with("{{")) {
				result = replace(result, from, to);
				continue;
			}

			result = replace(result, std::format("{}", from), to);
		}

		if (deep) {
			return replace(result, ctx, false);
		}

		return result;
	}

	static std::unordered_map<std::string, std::regex> regx_history{};

	std::string replace_nocase(const std::string &str, const std::string &from, const std::string &to)
	{
		std::regex pattern;
		if (regx_history.contains(from)) {
			pattern = regx_history.at(from);
		} else {
			pattern = std::regex(from, std::regex_constants::icase);
		}

		return std::regex_replace(str, pattern, to, std::regex_constants::format_default);
	}

	std::string string_join(const std::vector<std::string> &vec, const std::string &delimiter)
	{
		std::string result;

		for (size_t i = 0; i < vec.size(); ++i) {
			result += vec[i];
			// 除了最后一个元素外，添加分隔符
			if (i < vec.size() - 1) {
				result += delimiter;
			}
		}

		return result;
	}

	std::string url_encode(const std::string &value)
	{
		std::ostringstream escaped;
		escaped.fill('0');
		escaped << std::hex;

		for (const char c : value) {
			if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
				escaped << c;
				continue;
			}

			escaped << std::uppercase;
			escaped << '%' << std::setw(2) << static_cast<int>(static_cast<unsigned char>(c));
			escaped << std::nouppercase;
		}

		return escaped.str();
	}

	std::string to_lower(const std::string_view &s)
	{
		std::string s1(s.begin(), s.end());
		std::ranges::transform(s1, s1.begin(), [](const uint8_t c) { return std::tolower(c); });
		return s1;
	}

	std::string coloring(const std::string &text, const std::string &color)
	{
		return std::format("\033[{}{}\033[0m", color, text);
	}

	// clang-format off
	std::string coloring_black(const std::string &t) {return coloring(t, "30m");}
	std::string coloring_bright_black(const std::string &t) {return coloring(t, "90m");}
	std::string coloring_red(const std::string &t) {return coloring(t, "31m");}
	std::string coloring_bright_red(const std::string &t) {return coloring(t, "91m");}
	std::string coloring_green(const std::string &t) {return coloring(t, "32m");}
	std::string coloring_bright_green(const std::string &t) {return coloring(t, "92m");}
	std::string coloring_yellow(const std::string &t) {return coloring(t, "33m");}
	std::string coloring_bright_yellow(const std::string &t) {return coloring(t, "93m");}
	std::string coloring_blue(const std::string &t) {return coloring(t, "34m");}
	std::string coloring_bright_blue(const std::string &t) {return coloring(t, "94m");}
	std::string coloring_purple(const std::string &t) {return coloring(t, "35m");}
	std::string coloring_bright_purple(const std::string &t) {return coloring(t, "95m");}
	std::string coloring_cyan(const std::string &t) {return coloring(t, "36m");}
	std::string coloring_bright_cyan(const std::string &t) {return coloring(t, "96m");}
	std::string coloring_white(const std::string &t) {return coloring(t, "37m");}
	std::string coloring_bright_white(const std::string &t) {return coloring(t, "97m");}
	std::string coloring_simple(const std::string &t) {return coloring(t, "39m");}

	// clang-format on

	namespace
	{
		struct codepoint_range {
			uint32_t begin;
			uint32_t end;
		};

		// East Asian Wide / Fullwidth 字符：终端按 2 列显示
		// （CJK、假名、全角形式与常用 emoji；不含 East Asian Ambiguous 区）。
		constexpr codepoint_range WIDE_RANGES[] = {
			{0x1100, 0x115F},	// 谚文字母
			{0x2E80, 0x303E},	// CJK 部首、康熙部首、CJK 符号与标点
			{0x3041, 0x33FF},	// 假名、注音、CJK 兼容
			{0x3400, 0x4DBF},	// CJK 扩展 A
			{0x4E00, 0x9FFF},	// CJK 基本区
			{0xA000, 0xA4CF},	// 彝文
			{0xA960, 0xA97F},	// 谚文扩展 A
			{0xAC00, 0xD7A3},	// 谚文音节
			{0xF900, 0xFAFF},	// CJK 兼容表意文字
			{0xFE10, 0xFE19},	// 竖排标点
			{0xFE30, 0xFE6F},	// CJK 兼容形式
			{0xFF00, 0xFF60},	// 全角形式
			{0xFFE0, 0xFFE6},	// 全角货币符号
			{0x1B000, 0x1B16F}, // 假名补充、假名扩展
			{0x1F004, 0x1F004}, // 万花筒
			{0x1F0CF, 0x1F0CF}, // 扑克牌
			{0x1F18E, 0x1F18E}, // 抽象字母
			{0x1F191, 0x1F19A}, // 装饰符号
			{0x1F200, 0x1F320}, // 杂项符号与图形、emoji
			{0x1F32D, 0x1F335}, {0x1F337, 0x1F37C}, {0x1F37E, 0x1F393}, {0x1F3A0, 0x1F3CA}, {0x1F3CF, 0x1F3D3},
			{0x1F3E0, 0x1F3F0}, {0x1F3F4, 0x1F3F4}, {0x1F3F8, 0x1F43E}, {0x1F440, 0x1F440}, {0x1F442, 0x1F4FC},
			{0x1F4FF, 0x1F53D}, {0x1F54B, 0x1F54E}, {0x1F550, 0x1F567}, {0x1F57A, 0x1F57A}, {0x1F595, 0x1F596},
			{0x1F5A4, 0x1F5A4}, {0x1F5FB, 0x1F64F}, {0x1F680, 0x1F6C5}, {0x1F6CC, 0x1F6CC}, {0x1F6D0, 0x1F6D2},
			{0x1F6EB, 0x1F6EC}, {0x1F6F4, 0x1F6F9}, {0x1F910, 0x1F9FF}, // 补充 emoji 与符号
			{0x20000, 0x2FFFD},											// CJK 扩展 B-F
			{0x30000, 0x3FFFD},											// CJK 扩展 G-H
		};

		// 组合记号与零宽字符：不占显示列
		constexpr codepoint_range ZERO_WIDTH_RANGES[] = {
			{0x0300, 0x036F},	// 组合附加符号
			{0x200B, 0x200F},	// 零宽空格、零宽连接符、方向标记
			{0x2060, 0x2064},	// 单词连接符、不可见运算符
			{0xFE00, 0xFE0F},	// 变体选择符
			{0xFEFF, 0xFEFF},	// 零宽不换行空格
			{0xE0100, 0xE01EF}, // 变体选择符补充
		};

		bool in_ranges(const uint32_t cp, const codepoint_range *ranges, const size_t count)
		{
			for (size_t i = 0; i < count; i++) {
				if (cp >= ranges[i].begin && cp <= ranges[i].end) {
					return true;
				}
			}

			return false;
		}

		bool is_wide(const uint32_t cp)
		{
			return in_ranges(cp, WIDE_RANGES, std::size(WIDE_RANGES));
		}

		bool is_zero_width(const uint32_t cp)
		{
			return in_ranges(cp, ZERO_WIDTH_RANGES, std::size(ZERO_WIDTH_RANGES));
		}
	} // namespace

	uint32_t utf8_decode(const std::string &str, const size_t index, size_t &length)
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

	size_t get_display_width(const std::string &str)
	{
		size_t width = 0;
		for (size_t i = 0; i < str.size();) {
			size_t length = 0;
			const uint32_t cp = utf8_decode(str, i, length);
			i += length;

			if (cp == 0xFFFD && length == 1) {
				// 非法字节按 1 列处理
				width += 1;
				continue;
			}

			if (is_zero_width(cp)) {
				continue;
			}

			// East Asian Wide / Fullwidth 占 2 列，其余（含 Ambiguous 区）占 1 列
			width += is_wide(cp) ? 2 : 1;
		}

		return width;
	}

	std::string padding_left(const std::string &str, const size_t resize_width)
	{
		const size_t w = get_display_width(str);
		if (w >= resize_width) {
			// 如果字符串宽度已经达到或超过目标宽度，直接返回
			// 注意：如果超过，可以考虑截断，这里简单返回原字符串
			return str;
		}

		// 返回左对齐并填充空格的字符串
		return str + std::string(resize_width - w, ' ');
	}

	constexpr float_t READING_SPEED = 300.0;

	uint16_t estimate_reading_minutes(const std::string &text)
	{
		const size_t effective_len = estimate_effective_length(text);
		return static_cast<float_t>(effective_len) / READING_SPEED * 10.0f / 10.0f;
	}

	uint16_t estimate_effective_length(const std::string &str)
	{
		size_t cjk_count = 0;	 // 中文字符（CJK 表意文字）数量
		size_t letter_count = 0; // 英文字母数量 (a-z, A-Z)
		size_t digit_count = 0;	 // 数字数量 (0-9)

		for (size_t i = 0; i < str.size();) {
			const auto c = static_cast<unsigned char>(str[i]);
			uint32_t cp = 0;	 // 当前 Unicode 码点
			size_t char_len = 0; // 当前字符的 UTF-8 字节数

			// UTF-8 解码
			if ((c & 0x80) == 0) { // 1 字节 ASCII (0xxxxxxx)
				cp = c;
				char_len = 1;
			} else if ((c & 0xE0) == 0xC0) { // 2 字节 (110xxxxx)
				cp = c & 0x1F;
				char_len = 2;
			} else if ((c & 0xF0) == 0xE0) { // 3 字节 (1110xxxx)
				cp = c & 0x0F;
				char_len = 3;
			} else if ((c & 0xF8) == 0xF0) { // 4 字节 (11110xxx)
				cp = c & 0x07;
				char_len = 4;
			} else {
				// 非法 UTF-8 首字节，跳过
				++i;
				continue;
			}

			// 提取后续的 continuation bytes (10xxxxxx)
			for (size_t j = 1; j < char_len; ++j) {
				if (i + j >= str.size()) {
					break;
				}

				if (const auto next = static_cast<unsigned char>(str[i + j]); (next & 0xC0) == 0x80) {
					cp = cp << 6 | next & 0x3F;
				} else {
					// 序列不完整，回退并退出当前字符解析
					break;
				}
			}

			// ----- 按 Unicode 范围分类统计 -----
			// 1. 中文（CJK 统一表意文字：基本区 4E00-9FFF，扩展A区 3400-4DBF）
			if ((cp >= 0x4E00 && cp <= 0x9FFF) || (cp >= 0x3400 && cp <= 0x4DBF)) {
				cjk_count++;
			}
			// 2. 英文字母 (A-Z / a-z)
			else if ((cp >= 0x41 && cp <= 0x5A) || (cp >= 0x61 && cp <= 0x7A)) {
				letter_count++;
			}
			// 3. 数字 (0-9)
			else if (cp >= 0x30 && cp <= 0x39) {
				digit_count++;
			}
			// 其他字符（标点、空格、emoji等）直接忽略，不影响有效长度

			i += char_len; // 移动到下一个 UTF-8 字符
		}

		// ----- 加权公式 -----
		// 有效长度 = 中文数 + ceil( (英文字母数 + 数字数) / 5.0 )
		const double effective_length =
			static_cast<double>(cjk_count) + static_cast<double>(letter_count + digit_count) / 5.0;

		// 向上取整，保证最小单位为 1
		return static_cast<uint16_t>(std::ceil(effective_length));
	}

	std::string mark_string(const std::string &text, const int target_line, const int column)
	{
		const std::vector<std::string> lines = split(text, '\n');
		if (lines.empty()) {
			return "";
		}

		std::stringstream ss;
		// 前后三行打印
		for (int i = std::max(target_line - 3, 0); i < std::min(target_line + 3, static_cast<int>(lines.size())); ++i) {
			const int line = i + 1;
			const std::string line_number = std::format("{:<4}", line);

			if (line != target_line) {
				ss << std::format("{}: {}", coloring_green(line_number), lines[i]) << std::endl;
				continue;
			}

			// 修改颜色并输出内容
			ss << std::format("{}: {}", coloring_red(line_number), lines[i]) << std::endl;

			if constexpr (WORK_ON_DEBUG) {
				// 行从0开始，行号的宽度是6
				ss << " col: " << std::string(std::max(column - 1, 0), ' ') << coloring_bright_red("^") << std::endl;
				ss << " hex: ";
				for (const unsigned char c : lines[i]) {
					ss << std::format("{:02x} ", c);
				}
				ss << std::endl;
			}
		}

		return ss.str();
	}
} // namespace strings
