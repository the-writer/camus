#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace camus::stats
{
	// 统计项目内容规模并打印统计表格（文件 / 子文件夹 / 项目三个维度）。
	// target 为空时统计整个项目的内容目录（src/ 优先，其次 posts/）；
	// target 非空时只统计指定的文件或目录。
	// excludes 为需要排除的文件或目录（相对工作目录或绝对路径，可重复或用逗号分隔）。
	// 返回 0 表示成功，1 表示失败。
	int run(const std::filesystem::path &workdir, const std::string &target, const std::vector<std::string> &excludes);
} // namespace camus::stats
