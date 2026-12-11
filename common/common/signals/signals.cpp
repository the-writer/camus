#include "signals.h"

#include <atomic>
#include <csignal>

namespace
{
	// 中断计数：信号处理函数里只允许 async-signal-safe 的操作，
	// std::atomic<int> 的读写是 lock-free 的，可安全用于信号处理函数。
	std::atomic<int> interrupt_counter{0};

	extern "C" void handle_interrupt(const int signal_number)
	{
		(void)signal_number;
		interrupt_counter.fetch_add(1, std::memory_order_relaxed);
	}
} // namespace

namespace signals
{
	void install_interrupt_handler()
	{
		struct sigaction action{};
		action.sa_handler = handle_interrupt;
		sigemptyset(&action.sa_mask);
		// 不设置 SA_RESTART：阻塞中的系统调用（accept / poll）被信号打断后立即返回，
		// 由主循环尽快退出并关闭监听套接字。
		action.sa_flags = 0;

		sigaction(SIGINT, &action, nullptr);
		sigaction(SIGTERM, &action, nullptr);
	}

	void restore_default()
	{
		struct sigaction action{};
		action.sa_handler = SIG_DFL;
		sigemptyset(&action.sa_mask);
		action.sa_flags = 0;

		sigaction(SIGINT, &action, nullptr);
		sigaction(SIGTERM, &action, nullptr);
	}

	bool interrupted()
	{
		return interrupt_counter.load(std::memory_order_relaxed) > 0;
	}

	int interrupt_count()
	{
		return interrupt_counter.load(std::memory_order_relaxed);
	}
} // namespace signals
