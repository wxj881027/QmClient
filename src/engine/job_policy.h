#ifndef ENGINE_JOB_POLICY_H
#define ENGINE_JOB_POLICY_H

// 同一优先级按提交顺序取出，不抢占正在运行的作业。
enum class EJobPriority
{
	INTERACTIVE,
	NORMAL,
	BACKGROUND,
};

enum class EJobPoolPolicy
{
	THROUGHPUT,
	INTERACTIVE, // 多线程客户端保留一个可随时领取交互任务的名额。
};

#endif
