#ifndef ENGINE_CLIENT_BACKEND_TARGET_READBACK_H
#define ENGINE_CLIENT_BACKEND_TARGET_READBACK_H

#include <base/dbg.h>

#include <engine/client/backend/readback_image.h>
#include <engine/client/backend/screenshot_image.h>
#include <engine/client/graphics_readback_completion.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <utility>

template<typename TAllocate>
bool CompleteGraphicsTargetReadback(CImageInfo &Image, const uint8_t *pSource, uint32_t Width, uint32_t Height,
	uint64_t RowPitch, uint64_t AvailableBytes, readback_image::EChannels Channels, TAllocate &&Allocate)
{
	readback_image::SRgbaLayout Layout;
	if(pSource == nullptr || !readback_image::GetRgbaLayout(Width, Height, RowPitch, AvailableBytes, Layout))
		return false;

	screenshot_image::CaptureRgba(Image, Width, Height, screenshot_image::ERowOrder::TOP_DOWN, [&](uint8_t *pPixels, size_t) {
		readback_image::CopyRgbaRows(pPixels, pSource, Layout, Channels);
		return true; }, std::forward<TAllocate>(Allocate), screenshot_image::EAlphaMode::PRESERVE);
	// GPU 已完成。CPU 像素分配失败时留空，由读回队列报告本次请求失败。
	return true;
}

// 读回命令、提交和取回像素可以分别落在不同的命令缓冲。只有关联的提交完成才能写入借用图像。
class CGraphicsTargetReadback
{
	CGraphicsReadbackCompletion m_Output;
	bool m_Pending = false;
	std::optional<size_t> m_Image;
	uint32_t m_Width = 0;
	uint32_t m_Height = 0;
	bool m_Bgra = false;
	uint64_t m_RowPitch = 0;

public:
	bool Pending() const { return m_Pending; }
	bool Recording() const { return Pending() && !m_Image; }
	bool SubmittedFor(size_t Image) const { return m_Image == Image; }
	std::optional<size_t> SubmittedImage() const { return m_Image; }

	void Record(CGraphicsReadbackCompletion &&Output, uint32_t Width, uint32_t Height, bool Bgra, uint64_t RowPitch)
	{
		dbg_assert(!Pending(), "Render target readback still pending");
		m_Output = std::move(Output);
		m_Pending = true;
		m_Width = Width;
		m_Height = Height;
		m_Bgra = Bgra;
		m_RowPitch = RowPitch;
	}

	void Submit(size_t Image)
	{
		if(Recording())
			m_Image = Image;
	}

	// 取消只解除 CPU 借用，已录制的 GPU 写入仍受原提交保护。
	void Cancel() noexcept { m_Output.Abort(); }

	void Reset() noexcept
	{
		Cancel();
		m_Pending = false;
		m_Image.reset();
	}

	// OpenGL 的映射只在 glMap 与 glUnmap 之间有效，必须等取消映射也成功后才发布。
	template<typename TRead>
	bool Resolve(TRead &&Read)
	{
		if(!Pending())
			return true;
		m_Image.reset();
		m_Pending = false;
		auto Output = std::move(m_Output);
		if(!Output)
			return true;
		if(!Output.Image() || !Read(*Output.Image(), m_Width, m_Height, m_RowPitch))
		{
			Output.Abort();
			return false;
		}
		return true;
	}

	template<typename TInvalidate>
	[[nodiscard]] bool Complete(size_t Image, const uint8_t *pPixels, uint64_t Capacity, TInvalidate &&Invalidate)
	{
		if(!SubmittedFor(Image))
			return true;
		return Resolve([&](CImageInfo &Output, uint32_t Width, uint32_t Height, uint64_t RowPitch) {
			return Invalidate() && CompleteGraphicsTargetReadback(Output, pPixels, Width, Height, RowPitch, Capacity,
						       m_Bgra ? readback_image::EChannels::BGRA : readback_image::EChannels::RGBA, std::malloc);
		});
	}
};

// 视频前端在发出第三笔请求后等待第一笔。即使中间一笔无效或先完成，
// 也必须按请求顺序复用槽位，否则渲染线程可能永远等不到下一次交换。
template<typename TBuffer>
class CGraphicsTargetReadbacks
{
public:
	struct SSlot
	{
		TBuffer m_Buffer{};
		CGraphicsTargetReadback m_Request;
		uint64_t m_LastFrame = 0;
	};

private:
	std::array<SSlot, 2> m_aSlots{};
	size_t m_Next = 0;

public:
	// 每条读回命令恰好一次，校验参数前先结算即将复用的槽。
	SSlot &Next()
	{
		auto &Slot = m_aSlots[m_Next];
		m_Next = (m_Next + 1) % m_aSlots.size();
		return Slot;
	}

	// 已交付的缓冲可以跟随下一笔请求。只交换空闲存储，不交换请求及其所属帧，
	// 小图与大图交错时优先保留最接近所需尺寸的那块。
	void ReuseStorage(SSlot &Slot, size_t Bytes)
	{
		auto &Other = m_aSlots[m_Next];
		if(Slot.m_Request.Pending() || Other.m_Request.Pending() || Other.m_Buffer.m_Capacity < Bytes)
			return;
		if(Slot.m_Buffer.m_Capacity < Bytes || Other.m_Buffer.m_Capacity < Slot.m_Buffer.m_Capacity)
		{
			std::swap(Slot.m_Buffer, Other.m_Buffer);
			std::swap(Slot.m_LastFrame, Other.m_LastFrame);
		}
	}

	template<typename TVisit>
	void ForPending(TVisit &&Visit)
	{
		for(auto &Slot : m_aSlots)
			if(Slot.m_Request.Pending())
				Visit(Slot);
	}

	void Submit(size_t Frame)
	{
		for(auto &Slot : m_aSlots)
			Slot.m_Request.Submit(Frame);
	}

	bool SubmittedFor(size_t Frame) const
	{
		for(const auto &Slot : m_aSlots)
			if(Slot.m_Request.SubmittedFor(Frame))
				return true;
		return false;
	}

	template<typename TInvalidate>
	[[nodiscard]] bool Publish(size_t Frame, TInvalidate &&Invalidate)
	{
		bool Success = true;
		for(auto &Slot : m_aSlots)
		{
			auto &Buffer = Slot.m_Buffer;
			if(!Slot.m_Request.Complete(Frame, Buffer.m_pMapped, Buffer.m_Capacity, [&] { return Invalidate(Buffer); }))
				Success = false;
		}
		return Success;
	}

	template<typename TWait>
	[[nodiscard]] bool Flush(TWait &&Wait)
	{
		for(auto &Slot : m_aSlots)
		{
			if(Slot.m_Request.Pending() && !Wait(Slot.m_Request))
			{
				Cancel();
				return false;
			}
		}
		return true;
	}

	void Cancel() noexcept
	{
		for(auto &Slot : m_aSlots)
			Slot.m_Request.Cancel();
	}

	template<typename TRelease>
	void Trim(uint64_t Frame, TRelease &&Release)
	{
		for(auto &Slot : m_aSlots)
			if(Slot.m_Buffer.m_Capacity && !Slot.m_Request.Pending() && Frame > Slot.m_LastFrame && Frame - Slot.m_LastFrame > 600)
				Release(Slot.m_Buffer);
	}

	// 只在 GPU 已空闲或设备丢失后回收，普通取消不能提前释放在途缓冲。
	template<typename TRelease>
	void Reset(TRelease &&Release)
	{
		for(auto &Slot : m_aSlots)
		{
			Slot.m_Request.Reset();
			Release(Slot.m_Buffer);
			Slot.m_LastFrame = 0;
		}
		m_Next = 0;
	}
};

#endif
