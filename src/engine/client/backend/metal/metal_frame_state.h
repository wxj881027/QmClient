#ifndef ENGINE_CLIENT_BACKEND_METAL_METAL_FRAME_STATE_H
#define ENGINE_CLIENT_BACKEND_METAL_METAL_FRAME_STATE_H

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <utility>
#include <vector>

// 一个逻辑帧可能经过多次上传、离屏绘制或分段提交。仅最后一次窗口读回或
// 帧尾会结束该帧，之前的中断仍要为下一次 LOAD 保存全部多采样数据。
class CMetalPassStore
{
	bool m_Deferred = false;

public:
	enum class EEnd
	{
		INTERRUPT,
		UPLOAD,
		TARGET_READBACK,
		WINDOW_READBACK,
		FRAME,
	};
	enum class EAction
	{
		UNCHANGED,
		STORE_AND_RESOLVE,
		RESOLVE,
	};

	// 只有窗口多采样通道需要等到结束时决定，其他通道保持创建时的存储动作。
	[[nodiscard]] bool Begin(bool Window, bool HasResolve, bool SupportsDeferred)
	{
		m_Deferred = Window && HasResolve && SupportsDeferred;
		return m_Deferred;
	}

	[[nodiscard]] EAction End(EEnd Reason)
	{
		if(!std::exchange(m_Deferred, false))
			return EAction::UNCHANGED;
		return Reason == EEnd::FRAME || Reason == EEnd::WINDOW_READBACK ? EAction::RESOLVE : EAction::STORE_AND_RESOLVE;
	}
};

class CMetalFrameState
{
public:
	struct SFrameCapture
	{
		uint64_t m_FrameId = 0;
		size_t m_Slot = 0;
	};

	enum class EFinalizeResult
	{
		PRESENTED,
		ALREADY_FINALIZED,
		FAILED,
	};

	enum class ESlotState
	{
		AVAILABLE,
		IN_FLIGHT,
		COMPLETED,
		FAILED,
	};

	explicit CMetalFrameState(size_t SlotCount = 3);

	bool BeginFrame(size_t Slot) { return BeginFrame(Slot, {}) != 0; }
	// 一次锁定取得全部可回收帧号和新帧号。返回零表示未取得槽位，不能消费输出。
	[[nodiscard]] uint64_t BeginFrame(size_t Slot, std::span<uint64_t> Finished);
	EFinalizeResult FinalizeFrameForPresent(bool DrawableAvailable);
	bool FinalizeFrameWithoutPresent();
	bool CompleteFrame(const SFrameCapture &Capture, bool Success);
	bool DiscardCurrentFrame();
	size_t DrainFrames();
	bool ReadLastPresentedFrame(SFrameCapture &Capture) const;

	uint64_t CurrentFrameId() const;
	uint64_t LastPresentedFrameId() const;
	bool CurrentFrameFailed() const;
	bool CurrentFrameFinalized() const;
	bool CaptureRetained() const;
	ESlotState SlotState(size_t Slot) const;

private:
	size_t m_SlotCount;
	size_t m_CurrentSlot = 0;
	uint64_t m_NextFrameId = 1;
	uint64_t m_CurrentFrameId = 0;
	uint64_t m_LastPresentedFrameId = 0;
	size_t m_LastPresentedSlot = 0;
	bool m_CurrentFrameFinalized = false;
	bool m_CurrentFrameFailed = false;
	bool m_CaptureRetained = false;
	struct SSlot
	{
		uint64_t m_FrameId = 0;
		ESlotState m_State = ESlotState::AVAILABLE;
	};
	std::vector<SSlot> m_vSlots;
	mutable std::mutex m_Mutex;
};

#endif
