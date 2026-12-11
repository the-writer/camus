#include "process.h"

#include <cerrno>
#include <cstring>
#include <mutex>
#include <set>

#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

namespace
{
	// 运行中的子进程登记表。
	//
	// 互斥量用「泄漏单例」：进程退出阶段仍可能有后台线程在登记 / 注销子进程，
	// 若互斥量随静态对象销毁，线程再去 lock 会得到 EINVAL 并抛出未捕获异常。
	std::mutex &registry_mutex()
	{
		static std::mutex *instance = new std::mutex();
		return *instance;
	}

	std::set<pid_t> &running_children()
	{
		static std::set<pid_t> *instance = new std::set<pid_t>();
		return *instance;
	}

	void track_child(const pid_t pid)
	{
		std::lock_guard guard(registry_mutex());
		running_children().insert(pid);
	}

	void untrack_child(const pid_t pid)
	{
		std::lock_guard guard(registry_mutex());
		running_children().erase(pid);
	}

	// 打开重定向目标文件；失败返回 -1（调用方回退为「继承父进程」）。
	int open_redirect(const std::string &path, const int flags)
	{
		if (path.empty()) {
			return -1;
		}

		return ::open(path.c_str(), flags, 0644);
	}
} // namespace

namespace process
{
	result run(const std::vector<std::string> &argv, const options &opts)
	{
		result res;
		if (argv.empty()) {
			res.error = "empty command";
			return res;
		}

		std::vector<char *> args;
		args.reserve(argv.size() + 1);
		for (const auto &item : argv) {
			args.push_back(const_cast<char *>(item.c_str()));
		}

		args.push_back(nullptr);

		posix_spawn_file_actions_t actions;
		posix_spawn_file_actions_init(&actions);

		// 重定向用的 fd 必须在 posix_spawn 之后才关闭：file actions 记录的是 fd 编号，
		// 提前关闭会让子进程拿到无效 fd（posix_spawn 返回 EBADF）。
		int stdout_fd = -1;
		int stderr_fd = -1;
		int devnull_fd = -1;

		if (opts.silent_output) {
			devnull_fd = ::open("/dev/null", O_RDWR);
			if (devnull_fd >= 0) {
				posix_spawn_file_actions_adddup2(&actions, devnull_fd, STDOUT_FILENO);
				posix_spawn_file_actions_adddup2(&actions, devnull_fd, STDERR_FILENO);
			}
		} else {
			stdout_fd = open_redirect(opts.stdout_file, O_WRONLY | O_CREAT | O_TRUNC);
			if (stdout_fd >= 0) {
				posix_spawn_file_actions_adddup2(&actions, stdout_fd, STDOUT_FILENO);
			}

			stderr_fd = open_redirect(opts.stderr_file, O_WRONLY | O_CREAT | O_TRUNC);
			if (stderr_fd >= 0) {
				posix_spawn_file_actions_adddup2(&actions, stderr_fd, STDERR_FILENO);
			}
		}

		pid_t pid = -1;
		// posix_spawnp：可执行文件名不含 '/' 时按 PATH 查找（与原来经 shell 执行的语义一致）。
		const int spawn_status = posix_spawnp(&pid, args[0], &actions, nullptr, args.data(), environ);

		posix_spawn_file_actions_destroy(&actions);
		if (stdout_fd >= 0) {
			::close(stdout_fd);
		}

		if (stderr_fd >= 0) {
			::close(stderr_fd);
		}

		if (devnull_fd >= 0) {
			::close(devnull_fd);
		}

		if (spawn_status != 0) {
			res.error = std::strerror(spawn_status);
			return res;
		}

		res.started = true;
		track_child(pid);

		int status = 0;
		pid_t waited = -1;
		do {
			waited = ::waitpid(pid, &status, 0);
		} while (waited == -1 && errno == EINTR);

		untrack_child(pid);

		if (waited == -1) {
			res.error = std::strerror(errno);
			return res;
		}

		if (WIFEXITED(status)) {
			res.exit_code = WEXITSTATUS(status);
		} else if (WIFSIGNALED(status)) {
			res.term_signal = WTERMSIG(status);
			res.exit_code = -1;
		}

		return res;
	}

	std::string join(const std::vector<std::string> &argv)
	{
		std::string text;
		for (const auto &item : argv) {
			if (!text.empty()) {
				text += " ";
			}

			text += "'";
			for (const char c : item) {
				text += c == '\'' ? "'\\''" : std::string(1, c);
			}

			text += "'";
		}

		return text;
	}

	void terminate_all(const int signal_number)
	{
		std::vector<pid_t> targets;
		{
			std::lock_guard guard(registry_mutex());
			targets.assign(running_children().begin(), running_children().end());
		}

		for (const pid_t pid : targets) {
			// 子进程可能已退出，kill 返回 ESRCH 属于正常情况。
			::kill(pid, signal_number);
		}
	}

	bool has_running_children()
	{
		std::lock_guard guard(registry_mutex());
		return !running_children().empty();
	}
} // namespace process
