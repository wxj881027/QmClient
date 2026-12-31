#ifndef ENGINE_CLIENT_BACKEND_VULKAN_VULKAN_RECORDING_BATCH_H
#define ENGINE_CLIENT_BACKEND_VULKAN_VULKAN_RECORDING_BATCH_H

#include <atomic>
#include <condition_variable>
#include <type_traits>
#include <vector>

// 后台段在工作线程锁下通知，调用线程直接录制的尾段不需要唤醒和等待。
struct SVulkanWorkerCompletion
{
	bool &m_IsRendering;
	std::condition_variable &m_Condition;
};

// 队列只借用绘制命令，不拥有上传数据。调用方独占本段及其命令池。
template<typename TCommand, typename TRecord, typename TFinish, typename TAbort>
void RunVulkanRecordingBatch(std::vector<TCommand> &vCommands, const std::atomic<bool> &HasError, TRecord &&Record, TFinish &&Finish, TAbort &&Abort, const SVulkanWorkerCompletion *pCompletion = nullptr) noexcept
{
	static_assert(std::is_nothrow_invocable_v<TAbort, bool>);
	static_assert(std::is_nothrow_destructible_v<TCommand>);
	bool Completed = false;
	bool Exception = false;
	try
	{
		bool Recorded = true;
		for(auto &Command : vCommands)
		{
			if(HasError || !Record(Command))
			{
				Recorded = false;
				break;
			}
		}
		if(Recorded && !HasError)
			Completed = Finish();
	}
	catch(...)
	{
		Exception = true;
	}
	if(!Completed)
		Abort(Exception);
	// 完成通知前释放借用；出错的命令和尾部命令都不能再次执行。
	vCommands.clear();
	if(pCompletion)
	{
		pCompletion->m_IsRendering = false;
		pCompletion->m_Condition.notify_all();
	}
}

#endif
