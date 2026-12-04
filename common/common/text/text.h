#pragma once

#include <cstdint>
#include <string>

namespace text
{
	// 文本统计指标
	struct metrics {
		uint64_t lines = 0;		  // 行数
		uint64_t words = 0;		  // 字数（中文按字计，英文字母与数字按 5 个字符折算 1 字）
		uint64_t chinese = 0;	  // 中文字数（CJK 字符数量）
		uint64_t english = 0;	  // 英文字数（英文字母数量）
		uint64_t digits = 0;	  // 数字字符数量
		uint64_t punctuation = 0; // 标点符号数量

		metrics &operator+=(const metrics &other)
		{
			lines += other.lines;
			words += other.words;
			chinese += other.chinese;
			english += other.english;
			digits += other.digits;
			punctuation += other.punctuation;

			return *this;
		}
	};

	// 数字与标点合计：统计表格中作为同一个指标展示
	inline uint64_t symbol_count(const metrics &m)
	{
		return m.digits + m.punctuation;
	}

	// 去掉开头的 YAML Front Matter，返回正文内容；没有 Front Matter 时原样返回
	std::string strip_front_matter(const std::string &content);
	// 统计纯文本内容（不统计行数）
	metrics count_text(const std::string &content);
	// 统计 Markdown 正文：行数按去掉 Front Matter 后的源文件行数统计，
	// 其余指标按解析后的可见文本统计（不含标记语法、HTML 注释与代码）
	metrics count_markdown(const std::string &content);
} // namespace text
