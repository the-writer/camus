#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "common/text/text.h"
#include "nlohmann/json.hpp"

namespace camus::stats
{
	// 内容统计行：目录或文章
	struct row {
		size_t depth = 0;		// 层级深度（顶层为 0，用于表格缩进）
		std::string name;		// 显示名（目录取 SUMMARY.md 标题，文章取 Front Matter 标题）
		bool directory = false; // 是否为目录
		uint64_t articles = 0;	// 目录下的文章数（含子目录）
		text::metrics metrics;	// 文本指标
	};

	// 一次统计的完整结果
	struct report {
		std::string scope;	   // 统计范围（相对工作目录）
		std::string project;   // 项目名
		uint64_t dirs = 0;	   // 子目录数量
		uint64_t articles = 0; // 文章总数
		text::metrics metrics; // 汇总指标
		std::vector<row> rows; // 内容行（展示顺序：目录优先，同级按路径升序）
	};

	// 采集内容统计：target 为空时统计整个项目的内容目录（src/ 优先，其次 posts/）；
	// target 非空时只统计指定的文件或目录；excludes 为需要排除的文件或目录。
	// 成功返回 true；失败时 error 给出原因。
	bool collect(
		const std::filesystem::path &workdir, const std::string &target, const std::vector<std::string> &excludes,
		report &result, std::string &error
	);

	// 统计项目内容规模并打印统计表格（概览统计 + 内容统计）。
	// 返回 0 表示成功，1 表示失败。
	int run(const std::filesystem::path &workdir, const std::string &target, const std::vector<std::string> &excludes);

	// 序列化为 JSON（控制面板接口使用）
	nlohmann::json to_json(const report &result);
} // namespace camus::stats
