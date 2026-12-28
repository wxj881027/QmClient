#ifndef ENGINE_CLIENT_SNAPSHOT_ASSEMBLY_H
#define ENGINE_CLIENT_SNAPSHOT_ASSEMBLY_H

#include <engine/shared/protocol.h>
#include <engine/shared/snapshot.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <utility>

namespace client_snapshot
{
	// 传输层可以交错送达多个 tick。只按已经验证入库的 tick 淘汰旧数据，绝不等前一帧补齐。
	class CAssembly
	{
	public:
		using TBytes = std::span<const unsigned char>;
		struct SPart
		{
			int m_Tick;
			int m_DeltaTick;
			unsigned m_Crc;
			int m_Count;
			int m_Index;
			TBytes m_Bytes;
		};
		static constexpr int WINDOW = 4;

	private:
		static constexpr size_t MAX_BYTES = (size_t)CSnapshot::MAX_PARTS * MAX_SNAPSHOT_PACKSIZE;
		static_assert(CSnapshot::MAX_PARTS <= std::numeric_limits<uint64_t>::digits && MAX_BYTES <= CSnapshot::MAX_SIZE);

		struct SSlot
		{
			std::unique_ptr<unsigned char[]> m_pBytes;
			size_t m_Capacity = 0;
			int m_Tick = -1;
			int m_DeltaTick = -1;
			unsigned m_Crc = 0;
			int m_Count = 0;
			size_t m_Size = 0;
			uint64_t m_Parts = 0;

			bool Begin(const SPart &Part)
			{
				const size_t Needed = (size_t)Part.m_Count * MAX_SNAPSHOT_PACKSIZE;
				if(Needed > m_Capacity)
				{
					const size_t Capacity = std::min(MAX_BYTES, std::max(Needed, m_Capacity * 2));
					std::unique_ptr<unsigned char[]> pNew(new(std::nothrow) unsigned char[Capacity]);
					if(!pNew)
						return false;
					m_pBytes = std::move(pNew);
					m_Capacity = Capacity;
				}
				m_Tick = Part.m_Tick;
				m_DeltaTick = Part.m_DeltaTick;
				m_Crc = Part.m_Crc;
				m_Count = Part.m_Count;
				m_Size = 0;
				m_Parts = 0;
				return true;
			}
		};
		std::array<SSlot, WINDOW> m_aSlots;
		int m_Published = -1;

		SSlot *Slot(const SPart &Part)
		{
			SSlot *pOldest = &m_aSlots[0];
			for(auto &Candidate : m_aSlots)
			{
				if(Candidate.m_Tick == Part.m_Tick)
					return &Candidate;
				if(Candidate.m_Tick < pOldest->m_Tick)
					pOldest = &Candidate;
			}
			if(pOldest->m_Tick > Part.m_Tick || !pOldest->Begin(Part))
				return nullptr;
			return pOldest;
		}

	public:
		void Reset() { *this = {}; }
		int PublishedTick() const { return m_Published; }
		void Publish(int Tick) { m_Published = std::max(m_Published, Tick); }

		// 单包直接借用解包器，分包借用当前连接的槽位。返回值仅在下一次接收或重置之前有效。
		std::optional<TBytes> Push(const SPart &Part)
		{
			if(Part.m_Tick <= m_Published || Part.m_Count < 1 || Part.m_Count > CSnapshot::MAX_PARTS ||
				Part.m_Index < 0 || Part.m_Index >= Part.m_Count || Part.m_Bytes.size() > MAX_SNAPSHOT_PACKSIZE)
				return std::nullopt;
			if(Part.m_Count == 1)
				return Part.m_Bytes;

			// 服务器按固定步幅切片。非末片不完整时，不能将缓冲区上次使用留下的字节带入解压。
			const bool Last = Part.m_Index == Part.m_Count - 1;
			if(Part.m_Bytes.empty() || (!Last && Part.m_Bytes.size() != MAX_SNAPSHOT_PACKSIZE))
				return std::nullopt;
			SSlot *pSlot = Slot(Part);
			if(!pSlot || pSlot->m_DeltaTick != Part.m_DeltaTick || pSlot->m_Crc != Part.m_Crc || pSlot->m_Count != Part.m_Count)
				return std::nullopt;

			const uint64_t Mask = uint64_t{1} << Part.m_Index;
			if(pSlot->m_Parts & Mask)
				return std::nullopt;
			const size_t Offset = (size_t)Part.m_Index * MAX_SNAPSHOT_PACKSIZE;
			std::memcpy(pSlot->m_pBytes.get() + Offset, Part.m_Bytes.data(), Part.m_Bytes.size());
			pSlot->m_Parts |= Mask;
			if(Last)
				pSlot->m_Size = Offset + Part.m_Bytes.size();
			const uint64_t Complete = std::numeric_limits<uint64_t>::max() >> (std::numeric_limits<uint64_t>::digits - Part.m_Count);
			if(pSlot->m_Parts != Complete)
				return std::nullopt;

			// 解压、校验或入库失败时允许同 tick 完整重传，同时保留其余槽中的分片。
			pSlot->m_Tick = -1;
			return TBytes(pSlot->m_pBytes.get(), pSlot->m_Size);
		}
	};
}

#endif
