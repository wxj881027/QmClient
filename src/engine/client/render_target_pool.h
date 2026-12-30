#ifndef ENGINE_CLIENT_RENDER_TARGET_POOL_H
#define ENGINE_CLIENT_RENDER_TARGET_POOL_H

#include <base/vmath.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <vector>

// 图形线程切换状态，前端只读取代次，不等待提交或栅栏。
// 暂停时仍可创建、销毁或上传资源。只有实际跳过了写入，恢复时才让跨帧像素缓存失效。
class CRenderTargetWriteState
{
	std::atomic<uint64_t> m_Published{1};
	uint64_t m_Revision = 1;
	bool m_Skipped = false;

public:
	uint64_t Revision() const { return m_Published.load(std::memory_order_relaxed); }
	void Pause() { m_Published.store(0, std::memory_order_relaxed); }
	void SkipWrite() { m_Skipped = true; }

	void Resume()
	{
		if(m_Skipped)
		{
			if(++m_Revision == 0)
				++m_Revision;
			m_Skipped = false;
		}
		m_Published.store(m_Revision, std::memory_order_relaxed);
	}
};

class CRenderTargetPool
{
	static constexpr int LIVE = -1;
	static constexpr int PENDING_DESTROY = -2;
	static constexpr int NO_DEFERRED = -1;
	struct SSlot
	{
		ivec2 m_Size = ivec2(0, 0);
		int m_SampleCount = 1;
		int m_NextFree = 0;
		int m_NextDeferred = NO_DEFERRED;
		uint32_t m_Generation = 0;
		bool m_BlurIntermediate = false;
		// 只有被多个滤镜共同请求的中间图才需要额外的持有者。
		std::vector<uint32_t> m_vBorrowers;
	};
	std::vector<SSlot> m_vSlots;
	size_t m_FirstFree = 0;
	int m_FirstDeferred = NO_DEFERRED;
	int m_LastDeferred = NO_DEFERRED;
	uint32_t m_NextGeneration = 0;

	uint32_t NextGeneration()
	{
		if(++m_NextGeneration == 0)
			++m_NextGeneration;
		return m_NextGeneration;
	}

	void Recycle(int Id)
	{
		m_vSlots[Id].m_Size = ivec2(0, 0);
		m_vSlots[Id].m_BlurIntermediate = false;
		m_vSlots[Id].m_Generation = 0;
		m_vSlots[Id].m_SampleCount = 1;
		m_vSlots[Id].m_NextFree = static_cast<int>(m_FirstFree);
		m_vSlots[Id].m_NextDeferred = NO_DEFERRED;
		m_FirstFree = Id;
	}

public:
	int Allocate(int Width, int Height, int SampleCount = 1, bool BlurIntermediate = false)
	{
		if(Width <= 0 || Height <= 0 || SampleCount <= 0 || (BlurIntermediate && SampleCount != 1))
			return -1;
		if(m_FirstFree == m_vSlots.size())
		{
			const size_t OldSize = m_vSlots.size();
			const size_t MaxSize = std::min(static_cast<size_t>(std::numeric_limits<int>::max()), m_vSlots.max_size());
			if(OldSize >= MaxSize)
				return -1;
			const size_t NewSize = std::min(OldSize == 0 ? size_t{16} : OldSize * 2, MaxSize);
			try
			{
				m_vSlots.resize(NewSize);
			}
			catch(const std::bad_alloc &)
			{
				return -1;
			}
			for(size_t Index = OldSize; Index < NewSize; ++Index)
				m_vSlots[Index].m_NextFree = static_cast<int>(Index + 1);
		}
		const int Id = static_cast<int>(m_FirstFree);
		m_FirstFree = m_vSlots[Id].m_NextFree;
		m_vSlots[Id].m_NextFree = LIVE;
		m_vSlots[Id].m_Size = ivec2(Width, Height);
		m_vSlots[Id].m_SampleCount = SampleCount;
		m_vSlots[Id].m_BlurIntermediate = BlurIntermediate;
		m_vSlots[Id].m_Generation = NextGeneration();
		return Id;
	}

	bool IsLive(int Id) const
	{
		return Id >= 0 && static_cast<size_t>(Id) < m_vSlots.size() && m_vSlots[Id].m_NextFree == LIVE;
	}

	uint32_t Generation(int Id) const
	{
		return IsLive(Id) ? m_vSlots[Id].m_Generation : 0;
	}

	bool IsLive(int Id, uint32_t Generation) const
	{
		if(!Generation || !IsLive(Id))
			return false;
		const auto &Slot = m_vSlots[Id];
		return Slot.m_Generation == Generation || (Slot.m_BlurIntermediate &&
			std::find(Slot.m_vBorrowers.begin(), Slot.m_vBorrowers.end(), Generation) != Slot.m_vBorrowers.end());
	}

	// 每次滤镜调用先写后读中间图，录制结束后只保留输出。相同尺寸可共享物理附件，
	// 但每个持有者拿到独立代次，过期副本不能再销毁其他滤镜正在使用的附件。
	int ShareBlurIntermediate(ivec2 Size, uint32_t &Generation)
	{
		for(size_t Index = 0; Index < m_vSlots.size(); ++Index)
		{
			auto &Slot = m_vSlots[Index];
			if(!Slot.m_BlurIntermediate || Slot.m_NextFree != LIVE || Slot.m_Size != Size)
				continue;
			do
				Generation = NextGeneration();
			while(IsLive(static_cast<int>(Index), Generation));
			try
			{
				Slot.m_vBorrowers.push_back(Generation);
			}
			catch(const std::bad_alloc &)
			{
				break;
			}
			return static_cast<int>(Index);
		}
		Generation = 0;
		return -1;
	}

	ivec2 Size(int Id) const
	{
		return IsLive(Id) ? m_vSlots[Id].m_Size : ivec2(0, 0);
	}

	int SampleCount(int Id) const
	{
		return IsLive(Id) ? m_vSlots[Id].m_SampleCount : 1;
	}

	template<typename TDestroy>
	void Release(int Id, bool Defer, TDestroy &&Destroy)
	{
		Release(Id, Generation(Id), Defer, Destroy);
	}

	template<typename TDestroy>
	void Release(int Id, uint32_t Generation, bool Defer, TDestroy &&Destroy)
	{
		if(!IsLive(Id))
			return;
		auto &Slot = m_vSlots[Id];
		if(Slot.m_Generation != Generation)
		{
			auto It = std::find(Slot.m_vBorrowers.begin(), Slot.m_vBorrowers.end(), Generation);
			if(It != Slot.m_vBorrowers.end())
			{
				*It = Slot.m_vBorrowers.back();
				Slot.m_vBorrowers.pop_back();
			}
			return;
		}
		if(!Slot.m_vBorrowers.empty())
		{
			Slot.m_Generation = Slot.m_vBorrowers.back();
			Slot.m_vBorrowers.pop_back();
			return;
		}
		Slot.m_NextFree = PENDING_DESTROY;
		if(Defer)
		{
			// 用现有槽位排队，延迟释放不需要分配内存。
			if(m_LastDeferred == NO_DEFERRED)
				m_FirstDeferred = Id;
			else
				m_vSlots[m_LastDeferred].m_NextDeferred = Id;
			m_LastDeferred = Id;
			return;
		}
		try
		{
			Destroy(Id);
		}
		catch(...)
		{
			m_vSlots[Id].m_NextFree = LIVE;
			throw;
		}
		Recycle(Id);
	}

	template<typename TDestroy>
	void FlushDeferred(TDestroy &&Destroy)
	{
		// 先在 End 命令之后排入销毁，再允许新建命令复用同一槽位。
		while(m_FirstDeferred != NO_DEFERRED)
		{
			const int Id = m_FirstDeferred;
			Destroy(Id);
			m_FirstDeferred = m_vSlots[Id].m_NextDeferred;
			if(m_FirstDeferred == NO_DEFERRED)
				m_LastDeferred = NO_DEFERRED;
			Recycle(Id);
		}
	}

	void Clear()
	{
		// 后端已负责旧设备的资源清理，不能向新设备发送旧销毁请求。
		m_vSlots.clear();
		m_FirstFree = 0;
		m_FirstDeferred = NO_DEFERRED;
		m_LastDeferred = NO_DEFERRED;
	}
};

#endif
