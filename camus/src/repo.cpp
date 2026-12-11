#include "repo.h"

#include <string>
#include <vector>

#include "common/filesystem/filesystem.h"
#include "common/logging/logging.h"
#include "common/process/process.h"

namespace
{
	// 直接执行 argv（不经 shell）：std::system() 会在子进程运行期间把整个进程的
	// SIGINT / SIGQUIT 置为 SIG_IGN，导致 Ctrl+C 失效。
	int run_git(const std::vector<std::string> &args, const bool silent = false)
	{
		logging::debug("git command: {}", process::join(args));

		process::options options;
		options.silent_output = silent;

		const process::result result = process::run(args, options);
		if (!result.started) {
			logging::error("git command failed to start error={}", result.error);
			return -1;
		}

		return result.exit_code;
	}
} // namespace

namespace camus
{
	int init_repository(const std::filesystem::path &workdir, const std::string &remote)
	{
		const std::string path = filesystem::path_abs(workdir);

		if (run_git({"git", "-C", path, "init", "-q"}) != 0) {
			logging::error("git init failed path={}", path);
			return 1;
		}

		if (remote.empty()) {
			logging::info("git repository initialized path={}", path);
			return 0;
		}

		const bool has_origin = run_git({"git", "-C", path, "remote", "get-url", "origin"}, true) == 0;

		std::vector<std::string> args{"git", "-C", path};
		if (has_origin) {
			args.insert(args.end(), {"remote", "set-url", "origin", remote});
		} else {
			args.insert(args.end(), {"remote", "add", "origin", remote});
		}

		if (run_git(args) != 0) {
			logging::error("git remote origin failed path={} remote={}", path, remote);
			return 1;
		}

		logging::info("git repository initialized path={} remote={}", path, remote);
		return 0;
	}
} // namespace camus
