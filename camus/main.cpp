#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "build/build.h"
#include "common/cmdline/cmdline.h"
#include "common/filesystem/filesystem.h"
#include "common/signals/signals.h"
#include "install.h"
#include "open.h"
#include "projects.h"
#include "repo.h"
#include "stats.h"
#include "update.h"
#include "writer.h"

namespace
{
	// cmdline 的带值选项会强制消费下一个参数，这里把可选值选项的裸写法归一化：
	// 裸 --open 等价 --open=project，裸 --repo 等价 --repo=（只执行 git init），
	// 裸 --theme 等价 --theme=（复制整个 theme 目录），
	// 裸 --update 等价 --update=install（检查并安装最新 release），
	// 裸 --stats 等价 --stats=（统计整个项目内容目录）。
	std::vector<std::string> normalize_optional_value_args(const int argc, char **argv)
	{
		std::vector<std::string> args;
		for (int i = 0; i < argc; i++) {
			const std::string current = argv[i];
			if (current != "--open" && current != "--repo" && current != "--new" && current != "--theme" &&
				current != "--update" && current != "--stats" && current != "--exclude") {
				args.push_back(current);
				continue;
			}

			std::string value;
			if (current == "--open") {
				value = CAMUS_OPEN_TARGET_PROJECT;
			} else if (current == "--update") {
				value = camus::update_mode_install;
			}

			if (i + 1 < argc) {
				if (const std::string next = argv[i + 1]; !next.empty() && next.front() != '-') {
					value = next;
					i++;
				}
			}

			args.push_back(current + "=" + value);
		}

		return args;
	}

	void print_version()
	{
		std::cout
			<< std::format("v{} {} with CMake {} and C++ {}", PROJECT_VERSION, BUILD_TYPE, CMAKE_VERSION, CXX_STANDARD)
			<< std::endl
			<< std::format("Build Time: {} hash={}", BUILD_TIMESTAMP, GIT_COMMIT_HASH) << std::endl;
	}
} // namespace

int main(const int argc, char **argv)
{
	cmdline::parser arg;
	arg.set_program_name("Great writer Camus");
	arg.add("help", 'h', "print this help and exit");
	arg.add("version", 'v', "print version and exit");
	arg.add<std::string>(
		"update",
		0,
		"check the latest GitHub release; value 'check' only prints the download link, 'install' downloads and "
		"installs",
		false,
		""
	);
	arg.add<std::string>("new", 0, "create a new site directory and install the example files", false, "");
	arg.add("copy", 'c', "copy resources into assets (or .camus with --full) from data dir");
	arg.add<std::string>(
		"theme",
		0,
		"with --copy: copy only themes; no value copies all, value copies theme/<name>",
		false,
		""
	);
	arg.add("full", 0, "copy the complete resource tree with --copy");
	arg.add("force", 'f', "overwrite existing .camus or .agents files when copying");
	arg.add<std::string>(
		"create",
		0,
		"create an article under the source directory; last segment is the file name",
		false,
		""
	);
	arg.add("build", 'b', "build the site");
	arg.add("debug", 'd', "enable debugging");
	arg.add("watch", 'W', "automate building when changes occur");
	arg.add("dryrun", 'D', "dry run");
	arg.add("check", 'C', "validate configuration and run a dry build");
	arg.add("fix", 0, "with --check: add missing title/create-time and SUMMARY.md");
	arg.add<std::string>("repo", 0, "git init in workdir; optional value sets remote origin", false, "");
	arg.add<std::string>(
		"open",
		0,
		"open workdir in VS Code; use 'runtime' to open the data directory, "
		"a project id or name to open a recorded project",
		false,
		CAMUS_OPEN_TARGET_PROJECT
	);
	arg.add("project", 0, "list the projects recorded in the data directory");
	arg.add<std::string>("delete", 0, "with --project: delete a recorded project by id or name", false, "");
	arg.add<std::string>(
		"stats",
		0,
		"statistics of the project content; optional value scopes the statistics to a file or directory",
		false,
		""
	);
	arg.adds<std::string>("exclude", 0, "with --stats: exclude a file or directory from the statistics", false, "");
	arg.add<std::string>("workdir", 'w', "work dir", false, ".");

	const std::vector<std::string> args = normalize_optional_value_args(argc, argv);
	if (const bool parse_result = arg.parse(args); !parse_result || arg.exist("help")) {
		std::cout << arg.error_full() << std::endl << arg.usage();
		return 1;
	}

	if (arg.exist("new") && arg.get<std::string>("new").empty()) {
		std::cout << "option needs value: --new" << std::endl << std::endl << arg.usage();
		return 1;
	}

	if (arg.exist("create") && arg.get<std::string>("create").empty()) {
		std::cout << "option needs value: --create" << std::endl << std::endl << arg.usage();
		return 1;
	}

	if (arg.exist("fix") && !arg.exist("check")) {
		std::cout << "option --fix requires --check" << std::endl << std::endl << arg.usage();
		return 1;
	}

	if (arg.exist("delete") && !arg.exist("project")) {
		std::cout << "option --delete requires --project" << std::endl << std::endl << arg.usage();
		return 1;
	}

	if (arg.exist("delete") && arg.get<std::string>("delete").empty()) {
		std::cout << "option needs value: --delete" << std::endl << std::endl << arg.usage();
		return 1;
	}

	if (arg.exist("exclude") && !arg.exist("stats")) {
		std::cout << "option --exclude requires --stats" << std::endl << std::endl << arg.usage();
		return 1;
	}

	if (arg.exist("exclude") && arg.get<std::string>("exclude").empty()) {
		std::cout << "option needs value: --exclude" << std::endl << std::endl << arg.usage();
		return 1;
	}

	if (arg.exist("debug") || WORK_ON_DEBUG) {
		logging::set_level(logging::DEBUG_LEVEL);
	}

	if (arg.exist("version")) {
		print_version();
		return 0;
	}

	if (arg.exist("update")) {
		return camus::run_update_command(arg.get<std::string>("update"));
	}

	if (arg.exist("build") || arg.exist("check")) {
		print_version();
	}

	try {
		std::filesystem::path workdir = filesystem::path_abs(arg.get<std::string>("workdir"));
		if (arg.exist("new")) {
			const std::filesystem::path target(arg.get<std::string>("new"));
			workdir = filesystem::path_abs(target.is_absolute() ? target : workdir / target);
		}

		workdir = workdir.lexically_normal();

		const camus::cmdline cmd{
			.workdir = workdir,
			.dryrun = arg.exist("dryrun"),
			.watch = arg.exist("watch"),
			.fix = arg.exist("fix"),
		};
		camus::copy_report copy_rows;

		// 项目管理：打印已记录项目；--delete 先删除对应记录
		if (arg.exist("project")) {
			const std::string delete_key = arg.exist("delete") ? arg.get<std::string>("delete") : "";
			if (const int managed = camus::projects::manage(delete_key); managed != 0) {
				return managed;
			}
		}

		const bool agents_requested = arg.exist("new") || arg.exist("copy");
		if (agents_requested) {
			// AI 助手目录安装到项目根 .agents/（短入口放到项目根 AGENTS.md）；先做冲突预检，
			// 放在其它复制动作之前，保证冲突时不会留下半安装状态。
			// --copy 下工作目录已有根 AGENTS.md 时跳过该文件并报错（不覆盖用户文件）。
			if (camus::check_agents(cmd.workdir, arg.exist("force"), arg.exist("copy")) != 0) {
				return 1;
			}
		}

		if (arg.exist("new")) {
			if (const int installed = camus::install_templates(cmd.workdir); installed != 0) {
				return installed;
			}
		}

		if (arg.exist("theme") && !arg.exist("copy")) {
			std::cout << "option --theme requires --copy" << std::endl << std::endl << arg.usage();
			return 1;
		}

		if (arg.exist("copy")) {
			const int copied =
				arg.exist("theme")
					? camus::copy_theme(cmd.workdir, arg.get<std::string>("theme"), arg.exist("force"), &copy_rows)
					: camus::copy_resources(cmd.workdir, arg.exist("force"), arg.exist("full"), &copy_rows);
			if (copied != 0) {
				return copied;
			}
		}

		if (agents_requested) {
			if (const int agents =
					camus::install_agents(cmd.workdir, arg.exist("force"), &copy_rows, arg.exist("copy"));
				agents != 0) {
				return agents;
			}
		}

		if (arg.exist("copy")) {
			camus::print_copy_report(copy_rows, cmd.workdir);
		}

		// --new 自动执行 --repo：未显式指定 --repo 时只做 git init。
		if (arg.exist("new") && !arg.exist("repo")) {
			if (const int initialized = camus::init_repository(cmd.workdir, ""); initialized != 0) {
				return initialized;
			}
		}

		if (arg.exist("repo")) {
			if (const int initialized = camus::init_repository(cmd.workdir, arg.get<std::string>("repo"));
				initialized != 0) {
				return initialized;
			}
		}

		if (arg.exist("create")) {
			if (const int created = camus::create_article(cmd.workdir, arg.get<std::string>("create")); created != 0) {
				return created;
			}
		}

		// 内容统计：独立操作，不触发构建；与 --build 同用时先输出统计再构建。
		if (arg.exist("stats")) {
			const std::vector<std::string> excludes = arg.gets<std::string>("exclude", ',');
			const int stats_code = camus::stats::run(cmd.workdir, arg.get<std::string>("stats"), excludes);
			if (stats_code != 0) {
				return stats_code;
			}
		}

		// 构建只由显式请求触发：--build、--watch 或 --check。
		// 其余情况只执行已指定的操作；完全没有操作时打印用法。
		const bool build_requested = arg.exist("build") || arg.exist("watch") || arg.exist("check");
		if (!build_requested) {
			if (arg.exist("open")) {
				return camus::open_target(arg.get<std::string>("open"), cmd.workdir);
			}

			const bool acted = arg.exist("new") || arg.exist("copy") || arg.exist("repo") || arg.exist("create") ||
							   arg.exist("project") || arg.exist("stats");
			if (!acted) {
				std::cout << arg.usage() << std::endl;
			}

			return 0;
		}

		const auto c = new camus::writer(cmd);
		if (arg.exist("check")) {
			return c->check();
		}

		// 监听模式：先注册中断处理再开始首次构建。
		// 否则首次构建期间的 Ctrl+C 会走默认的 SIGINT 行为直接终止进程，
		// 正在运行的浏览器子进程会被遗留成孤儿（继续占用 profile 锁）。
		if (arg.exist("watch")) {
			signals::install_interrupt_handler();
		}

		std::filesystem::current_path(cmd.workdir);
		logging::info("enter work directory: {}", cmd.workdir.string());

		const int code = c->build();
		if (arg.exist("open") && code == 0) {
			if (const int opened = camus::open_target(arg.get<std::string>("open"), cmd.workdir);
				opened != 0 && !arg.exist("watch")) {
				return opened;
			}
		}

		if (!arg.exist("watch")) {
			camus::wait_update();
			return code;
		}

		c->watch();
		camus::wait_update();
	} catch (const std::exception &e) {
		logging::fatal("exception exit error={}", e.what());

		if constexpr (WORK_ON_DEBUG) {
			throw std::runtime_error(std::format("exception error={}", e.what()));
		}
	}

	return 0;
}
