#pragma once

namespace signals
{
	// 安装 SIGINT / SIGTERM 处理器。
	//
	// 处理器只做 async-signal-safe 的操作（原子计数），不打印日志、不加锁，
	// 因此可以在任意线程触发时安全调用。
	//
	// 安装后 Ctrl+C 不再直接终止进程，由调用方轮询 interrupted() 决定如何退出；
	// 需要恢复默认行为时调用 restore_default()。
	void install_interrupt_handler();

	// 恢复 SIGINT / SIGTERM 的默认处置（终止进程）。
	void restore_default();

	// 是否已收到中断信号（SIGINT / SIGTERM）。
	bool interrupted();

	// 收到的中断信号次数（SIGINT 与 SIGTERM 累计）。
	int interrupt_count();
} // namespace signals
