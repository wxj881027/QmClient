#ifndef ENGINE_CLIENT_GRAPHICS_READBACK_COMPLETION_H
#define ENGINE_CLIENT_GRAPHICS_READBACK_COMPLETION_H

#include <base/sphore.h>

#include <engine/graphics.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <utility>

// 颜色和代次一次发布。命令只借用图形前端的固定槽，绝不持有准星或菜单实例的地址。
struct CFramePixelRequest
{
	ivec2 m_Position{};
	std::atomic<uint64_t> *m_pSlot = nullptr;
	uint64_t m_Ticket = 0;

	explicit operator bool() const { return m_pSlot != nullptr; }
	bool Pending() const { return m_pSlot && m_pSlot->load(std::memory_order_relaxed) == (m_Ticket << 25); }

	void Publish(uint8_t R, uint8_t G, uint8_t B) const
	{
		uint64_t Pending = m_Ticket << 25;
		const uint64_t Ready = Pending | (1u << 24) | (R << 16) | (G << 8) | B;
		// 回收较慢的帧不能覆盖新请求。全部数据都在同一个原子字中。
		m_pSlot->compare_exchange_strong(Pending, Ready, std::memory_order_relaxed);
	}
};

class CFramePixelSamples
{
public:
	static constexpr size_t SLOT_COUNT = 8;

private:
	std::array<std::atomic<uint64_t>, SLOT_COUNT> m_aSlots{};
	uint64_t m_Next = 0;

public:
	CFramePixelRequest Request(ivec2 Position)
	{
		m_Next = m_Next == (uint64_t{1} << 39) - 1 ? 1 : m_Next + 1;
		auto &Slot = m_aSlots[m_Next % m_aSlots.size()];
		Slot.store(m_Next << 25, std::memory_order_relaxed);
		return {Position, &Slot, m_Next};
	}

	bool Read(uint64_t Ticket, ColorRGBA &Color) const
	{
		const uint64_t Value = m_aSlots[Ticket % m_aSlots.size()].load(std::memory_order_relaxed);
		if(!Ticket || (Value >> 25) != Ticket || !(Value & (1u << 24)))
			return false;
		Color = ColorRGBA(((Value >> 16) & 255) / 255.f, ((Value >> 8) & 255) / 255.f, (Value & 255) / 255.f, 1.f);
		return true;
	}

	void Reset()
	{
		for(auto &Slot : m_aSlots)
			Slot.store(0, std::memory_order_relaxed);
	}
};

// 完成信号的单一持有者；借用图像和信号量直到完成，不接管图像的最终所有权。
class CGraphicsReadbackCompletion
{
	CImageInfo *m_pImage = nullptr;
	CSemaphore *m_pCompletion = nullptr;

public:
	CGraphicsReadbackCompletion() = default;
	CGraphicsReadbackCompletion(CImageInfo *pImage, CSemaphore *pCompletion) noexcept :
		m_pImage(pImage), m_pCompletion(pCompletion) {}
	CGraphicsReadbackCompletion(const CGraphicsReadbackCompletion &) = delete;
	CGraphicsReadbackCompletion &operator=(const CGraphicsReadbackCompletion &) = delete;
	CGraphicsReadbackCompletion(CGraphicsReadbackCompletion &&Other) noexcept :
		m_pImage(std::exchange(Other.m_pImage, nullptr)),
		m_pCompletion(std::exchange(Other.m_pCompletion, nullptr)) {}
	CGraphicsReadbackCompletion &operator=(CGraphicsReadbackCompletion &&Other) noexcept
	{
		if(this != &Other)
		{
			Abort();
			m_pImage = std::exchange(Other.m_pImage, nullptr);
			m_pCompletion = std::exchange(Other.m_pCompletion, nullptr);
		}
		return *this;
	}
	~CGraphicsReadbackCompletion() { Complete(); }

	explicit operator bool() const { return m_pImage != nullptr || m_pCompletion != nullptr; }
	CImageInfo *Image() const { return m_pImage; }

	void Complete() noexcept
	{
		m_pImage = nullptr;
		if(auto *pCompletion = std::exchange(m_pCompletion, nullptr))
			pCompletion->Signal();
	}
	// 调用前必须结束所有 CPU 写入；取消不能发布未完成的像素。
	void Abort() noexcept
	{
		if(m_pImage != nullptr)
			m_pImage->Free();
		Complete();
	}
};

#endif
