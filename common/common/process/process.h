#pragma once

#include <string>
#include <vector>

namespace process
{
	// 子进程执行结果。
	struct result {
		// 子进程是否成功启动
		bool started = false;
		// 正常退出时的退出码；被信号终止时为 -1
		int exit_code = -1;
		// 被信号终止时的信号编号；正常退出时为 0
		int term_signal = 0;
		// 启动失败时的原因描述
		std::string error;
	};

	// 子进程执行选项。
	struct options {
		// 把子进程的 stdout / stderr 都重定向到 /dev/null（默认 false：继承父进程）
		bool silent_output = false;
		// 把子进程的 stderr 重定向到该文件（为空：继承父进程）
		std::string stderr_file;
		// 把子进程的 stdout 重定向到该文件（为空：继承父进程）
		std::string stdout_file;
	};

	// 执行子进程并等待结束。
	//
	// 与 std::system 的关键差异：std::system() 在子进程运行期间会把**整个进程**的
	// SIGINT / SIGQUIT 处置改成 SIG_IGN，导致 Ctrl+C 被吞掉（监听模式表现为
	// 「Ctrl+C 停不掉、HTTP 服务仍在跑」）。本函数不修改父进程的信号处置，
	// 父进程的 Ctrl+C 始终有效。
	//
	// 另外本函数直接执行 argv，不经过 shell，因此无需对参数做引号转义，
	// 也不受 shell 注入影响。可执行文件名不含 '/' 时按 PATH 查找。
	//
	// 阻塞直到子进程结束；无持久化状态。
	result run(const std::vector<std::string> &argv, const options &opts = {});

	// 把 argv 拼成便于日志阅读的命令行（每个参数单独加引号）；仅用于展示，不用于执行。
	std::string join(const std::vector<std::string> &argv);

	// 终止当前由本模块启动、且仍在运行的子进程。
	//
	// 供父进程收到中断信号时使用（如监听模式 Ctrl+C）：否则父进程 join 后台线程时
	// 会一直等子进程（PDF 浏览器）跑完，表现为「按了 Ctrl+C 但迟迟不退出」。
	// 只发送信号，不等待子进程结束。
	void terminate_all(int signal_number = 15);

	// 当前是否还有由本模块启动、且仍在运行的子进程。
	bool has_running_children();
} // namespace process
