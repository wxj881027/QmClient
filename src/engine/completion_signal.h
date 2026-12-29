#ifndef ENGINE_COMPLETION_SIGNAL_H
#define ENGINE_COMPLETION_SIGNAL_H

#include <atomic>
#include <cstdint>
#include <memory>

// 工作线程只置位，不访问组件。多个结果可合并成一次唤醒，消费者仍检查自己当前持有的任务。
class CCompletionMask;
class CCompletionSignal
{
	friend class CCompletionMask;
	struct SBinding
	{
		std::shared_ptr<std::atomic<uint64_t>> m_pPending;
		uint64_t m_Bit;
	};
	std::shared_ptr<const SBinding> m_pBinding;

public:
	explicit operator bool() const { return m_pBinding != nullptr; }

	void Post() const noexcept
	{
		if(m_pBinding)
			m_pBinding->m_pPending->fetch_or(m_pBinding->m_Bit, std::memory_order_release);
	}
};

class CCompletionMask
{
	std::shared_ptr<std::atomic<uint64_t>> m_pPending;

public:
	CCompletionSignal Bind(uint64_t Bit)
	{
		if(!m_pPending)
			m_pPending = std::make_shared<std::atomic<uint64_t>>(0);
		CCompletionSignal Signal;
		Signal.m_pBinding = std::make_shared<CCompletionSignal::SBinding>(CCompletionSignal::SBinding{m_pPending, Bit});
		return Signal;
	}

	// 空闲轮不写共享缓存行。与取走动作并发的新结果会保留到下一轮。
	uint64_t Take() const noexcept
	{
		if(!m_pPending || !m_pPending->load(std::memory_order_relaxed))
			return 0;
		return m_pPending->exchange(0, std::memory_order_acquire);
	}
};

// 同一组请求共用一个信号。接收方先取走通知，再消费当前结果，期间到达的完成事件不会丢失。
class CCompletionEvent
{
	CCompletionMask m_Mask;
	CCompletionSignal m_Signal = m_Mask.Bind(1);

public:
	CCompletionEvent() = default;
	CCompletionEvent(const CCompletionEvent &) = delete;
	CCompletionEvent &operator=(const CCompletionEvent &) = delete;

	const CCompletionSignal &Signal() const { return m_Signal; }
	bool Take() const { return m_Mask.Take() != 0; }
};

#endif
