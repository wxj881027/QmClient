#ifndef ENGINE_CLIENT_SNAPSHOT_ASSEMBLY_H
#define ENGINE_CLIENT_SNAPSHOT_ASSEMBLY_H

#include "qm_snapshot_lookup.h"

#include <engine/client.h>
#include <engine/shared/compression.h>
#include <engine/shared/protocol.h>
#include <engine/shared/snapshot.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <iterator>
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
		size_t m_LastSlot = 0;

		SSlot *Slot(const SPart &Part)
		{
			// 同一快照的连续分片只查最近的槽。交错抵达时仍按完整 tick 匹配。
			if(m_aSlots[m_LastSlot].m_Tick == Part.m_Tick)
				return &m_aSlots[m_LastSlot];

			size_t Best = m_LastSlot;
			for(size_t i = 0; i < m_aSlots.size(); ++i)
			{
				const SSlot &Candidate = m_aSlots[i];
				if(Candidate.m_Tick == Part.m_Tick)
				{
					m_LastSlot = i;
					return &m_aSlots[i];
				}
				const SSlot &Selected = m_aSlots[Best];
				if(Selected.m_Tick > m_Published ? Candidate.m_Tick < Selected.m_Tick :
								   Candidate.m_Tick <= m_Published && Candidate.m_Capacity > Selected.m_Capacity)
					Best = i;
			}
			SSlot &Selected = m_aSlots[Best];
			if(Selected.m_Tick > Part.m_Tick || !Selected.Begin(Part))
				return nullptr;
			m_LastSlot = Best;
			return &Selected;
		}

	public:
		void Reset() { *this = {}; }
		int PublishedTick() const { return m_Published; }
		void Publish(int Tick) { m_Published = std::max(m_Published, Tick); }

		// 较新的快照可能比刚刚入库的快照更早开始传输，暂时保留它们引用的原包。
		size_t CollectBases(int Tick, int Before, std::span<int, WINDOW> Output) const
		{
			size_t Count = 0;
			for(const auto &Slot : m_aSlots)
			{
				if(Slot.m_Tick > Tick && Slot.m_DeltaTick >= 0 && Slot.m_DeltaTick < Before)
					Output[Count++] = Slot.m_DeltaTick;
			}
			return Count;
		}

		// 单包直接借用解包器，分包借用当前连接的槽位。返回值仅在下一次接收或重置之前有效。
		std::optional<TBytes> Push(const SPart &Part, SClientSnapshotStats *pStats = nullptr)
		{
			if(Part.m_Count < 1 || Part.m_Count > CSnapshot::MAX_PARTS ||
				Part.m_Index < 0 || Part.m_Index >= Part.m_Count || Part.m_Bytes.size() > MAX_SNAPSHOT_PACKSIZE)
				return std::nullopt;
			// 统计包括迟到、重复以及未拼齐的协议有效分片。
			if(pStats)
			{
				++pStats->m_PartCount;
				pStats->m_PayloadBytes += Part.m_Bytes.size();
			}
			// 可用的增量基准只能早于自身。无效的自引用或未来引用不能占掉乱序槽，也不能触发重同步。
			if(Part.m_Tick <= m_Published || Part.m_DeltaTick >= Part.m_Tick)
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

	// 主号和分身各自拥有一条接收流。入库、确认、插值游标和分片的生命周期一起切换。
	class CStream
	{
		struct SDeltaScratch
		{
			std::unique_ptr<int[]> m_pData;
			size_t m_Capacity = 0;
		};

		CAssembly m_Assembly;
		CSnapshotStorage m_Storage;
		SDeltaScratch m_DeltaScratch;
		CQmSnapshotLookup m_Lookup;
		bool m_Detached = false;
		uint64_t m_Generation = 0;

		void Purge(int Tick, int DeltaTick)
		{
			// 首两份快照用来建立插值区间。全量包不带基准 tick，沿用服务端的三秒保留窗口。
			if(m_Stats.m_SnapshotCount < 2)
				return;
			int Before = std::max(DeltaTick, Tick - 3 * SERVER_TICK_SPEED);
			for(const auto *pView : m_apView)
			{
				if(pView)
					Before = std::min(Before, pView->m_Tick);
			}
			if(!m_Storage.m_pFirst || m_Storage.m_pFirst->m_Tick >= Before)
				return;
			std::array<int, CAssembly::WINDOW + 1> aKeep;
			size_t Count = m_Assembly.CollectBases(Tick, Before, std::span(aKeep).first<CAssembly::WINDOW>());
			if(DeltaTick >= 0 && DeltaTick < Before)
				aKeep[Count++] = DeltaTick;
			m_Storage.PurgeUntilExcept(Before, std::span(aKeep).first(Count));
		}

		SClientSnapshotStats m_Stats;
		int64_t m_LastTime = 0;
		int m_AckTick = -1;
		int m_CrcErrors = 0;
		std::array<CSnapshotStorage::CHolder *, IClient::NUM_SNAPSHOT_TYPES> m_apView{};
		int64_t m_CurrentStart = 0;
		int64_t m_PreviousStart = 0;

	public:
		const CQmSnapshotLookup &Lookup() const { return m_Lookup; }
		const SClientSnapshotStats &Stats() const { return m_Stats; }
		int64_t LastTime() const { return m_LastTime; }

		struct SClockSample
		{
			int64_t m_Previous;
			int64_t m_Current;
		};

		SClockSample ClockSample(int64_t FrameTime, int64_t Frequency) const
		{
			// 同一数据报可能因处理预算跨帧交付。只补偿客户端已经看见整份数据后实际排队的时间，
			// 分片尚未凑齐的时间仍属于到达抖动。当前帧内出队的样本不向过去校时。
			const int64_t Queued = m_LastTime >= 0 && FrameTime > m_LastTime ? FrameTime - m_LastTime : 0;
			const int64_t Tick = PublishedTick();
			return {(Tick - 1) * Frequency / SERVER_TICK_SPEED + Queued, Tick * Frequency / SERVER_TICK_SPEED + Queued};
		}
		int AckTick() const { return m_AckTick; }
		int CrcErrors() const { return m_CrcErrors; }
		const CSnapshotStorage::CHolder *Current() const { return m_apView[IClient::SNAP_CURRENT]; }
		const CSnapshotStorage::CHolder *Previous() const { return m_apView[IClient::SNAP_PREV]; }
		int64_t CurrentStart() const { return m_CurrentStart; }
		int64_t PreviousStart() const { return m_PreviousStart; }
		uint64_t Generation() const { return m_Generation; }
		int PublishedTick() const { return m_Assembly.PublishedTick(); }
		bool IsCurrent(uint64_t Generation, int Tick) const { return m_Generation == Generation && PublishedTick() == Tick; }

		bool Acknowledge(uint64_t Generation, int Tick)
		{
			if(Tick < 0 || !IsCurrent(Generation, Tick))
				return false;
			m_AckTick = Tick;
			return true;
		}

		// 录像和合影借用外部持有的两个槽，不能把它们当成网络历史释放。
		void BindDemo(std::span<CSnapshotStorage::CHolder, IClient::NUM_SNAPSHOT_TYPES> Holders)
		{
			++m_Generation;
			for(size_t i = 0; i < Holders.size(); ++i)
				m_apView[i] = &Holders[i];
			m_Lookup.Reset(Current()->m_pAltSnap, Previous()->m_pAltSnap);
		}

		CSnapshotStorage::CHolder *NextDemo(uint64_t ExpectedGeneration)
		{
			if(ExpectedGeneration != m_Generation || !Current() || !Previous())
				return nullptr;
			std::swap(m_apView[IClient::SNAP_PREV], m_apView[IClient::SNAP_CURRENT]);
			m_Lookup.Advance(Current()->m_pAltSnap);
			return m_apView[IClient::SNAP_CURRENT];
		}

		void Reset()
		{
			++m_Generation;
			m_apView.fill(nullptr);
			m_Lookup.Reset();
			m_CurrentStart = m_PreviousStart = 0;
			m_Stats = {};
			m_LastTime = 0;
			m_AckTick = -1;
			m_CrcErrors = 0;
			m_Assembly.Reset();
			m_DeltaScratch = {};
			// 断开可能来自正在读旧快照的游戏回调，先撤掉游标，到安全点才释放内存。
			m_Detached = true;
		}

		bool Detached() const { return m_Detached; }
		void Reclaim()
		{
			if(m_Detached)
			{
				m_Storage.PurgeAll();
				m_Detached = false;
			}
		}

		std::optional<CAssembly::TBytes> Receive(const CAssembly::SPart &Part)
		{
			if(m_Detached)
				return std::nullopt;
			return m_Assembly.Push(Part, &m_Stats);
		}

		const CSnapshot *Base(int Tick) const
		{
			if(Tick < 0)
				return CSnapshot::EmptySnapshot();
			const CSnapshot *pResult = nullptr;
			if(!m_Detached)
				m_Storage.Get(Tick, nullptr, &pResult, nullptr);
			return pResult;
		}

		struct SDecoded
		{
			int m_Size = -1;
			int m_DeltaSize = -1;
			bool m_MissingBase = false;
		};

		SDecoded Decode(CSnapshotDelta &Delta, int DeltaTick, CAssembly::TBytes Compressed, CSnapshotBuffer &Raw)
		{
			if(m_Detached || Compressed.size() > CSnapshot::MAX_SIZE)
				return {};
			const CSnapshot *pBase = Base(DeltaTick);
			if(!pBase)
			{
				m_AckTick = -1;
				return {-1, -1, true};
			}
			if(Compressed.empty())
			{
				constexpr int EMPTY_SIZE = 3 * sizeof(int);
				return {Delta.UnpackDelta(pBase, &Raw, Delta.EmptyDelta(), EMPTY_SIZE), EMPTY_SIZE};
			}

			const auto Expand = [&](int *pData, size_t Capacity) -> SDecoded {
				const int Size = static_cast<int>(CVariableInt::Decompress(Compressed.data(), static_cast<int>(Compressed.size()), pData, static_cast<int>(Capacity * sizeof(int))));
				if(Size < 0)
					return {};
				return {Delta.UnpackDelta(pBase, &Raw, pData, Size), Size};
			};

			// 每个整数至少占一字节。单包最多展开为 900 个整数，不必为每次调用预留 128 KiB 栈空间。
			if(Compressed.size() <= MAX_SNAPSHOT_PACKSIZE)
			{
				int aWords[MAX_SNAPSHOT_PACKSIZE];
				return Expand(aWords, std::size(aWords));
			}

			// 多包暂存随实际峰值扩容。解码期间独占缓冲，重入的接收不能覆盖当前差值。
			const uint64_t Generation = m_Generation;
			auto Scratch = std::exchange(m_DeltaScratch, SDeltaScratch{});
			constexpr size_t MAX_WORDS = sizeof(CSnapshotDeltaBuffer) / sizeof(int);
			const size_t Required = std::min(MAX_WORDS, std::bit_ceil(Compressed.size()));
			if(Required > Scratch.m_Capacity)
			{
				std::unique_ptr<int[]> pNew(new(std::nothrow) int[Required]);
				if(!pNew)
				{
					m_DeltaScratch = std::move(Scratch);
					return {};
				}
				Scratch = {std::move(pNew), Required};
			}
			const auto Result = Expand(Scratch.m_pData.get(), Scratch.m_Capacity);
			if(Generation != m_Generation)
				return {};
			m_DeltaScratch = std::move(Scratch);
			return Result;
		}

		enum class EStore
		{
			OK,
			INVALID,
			CRC_ERROR,
			INVALID_ALT,
			STALE,
			NO_MEMORY,
		};

		struct SResult
		{
			EStore m_Status;
			unsigned m_ActualCrc = 0;
			int m_AltSize = -1;
			bool m_Resync = false;
		};

		// 只有完整校验并成功保存两份数据后才推进发布位置。翻译器可能同步触发切图或断开。
		template<typename TTranslate, typename TClock>
		SResult Store(int Tick, int DeltaTick, const CSnapshot &Raw, int Size, std::optional<unsigned> Crc, TTranslate &&Translate, TClock &&Clock)
		{
			if(m_Detached || Tick <= PublishedTick())
				return {EStore::STALE};
			unsigned Actual = 0;
			if(Size < 0 || !Raw.IsValid(Size, Crc ? &Actual : nullptr))
				return {EStore::INVALID};
			if(Crc && Actual != *Crc)
			{
				const bool Resync = ++m_CrcErrors > 10;
				if(Resync)
				{
					m_CrcErrors = 0;
					m_AckTick = -1;
				}
				return {EStore::CRC_ERROR, Actual, -1, Resync};
			}
			if(m_CrcErrors)
				--m_CrcErrors;

			const uint64_t Generation = m_Generation;
			CSnapshotBuffer Alternate;
			const int AltSize = Translate(Alternate);
			if(Generation != m_Generation || Tick <= PublishedTick())
				return {EStore::STALE};
			if(AltSize < static_cast<int>(sizeof(CSnapshot)) || AltSize > CSnapshot::MAX_SIZE)
				return {EStore::INVALID_ALT, 0, AltSize};

			const int64_t Now = Clock();
			if(Generation != m_Generation || Tick <= PublishedTick())
				return {EStore::STALE};
			const auto *pPreviousLast = m_Storage.m_pLast;
			m_Storage.Add(Tick, Now, Size, &Raw, AltSize, Alternate.AsSnapshot());
			if(m_Storage.m_pLast == pPreviousLast)
				return {EStore::NO_MEMORY};
			Purge(Tick, DeltaTick);
			if(m_Stats.m_SnapshotCount > 0)
				m_Stats.m_LastTickGap = Tick - PublishedTick();
			++m_Stats.m_SnapshotCount;
			m_LastTime = Now;
			m_Assembly.Publish(Tick);
			return {EStore::OK};
		}

		bool BeginPlayback(int64_t Frequency)
		{
			if(m_Detached || m_Stats.m_SnapshotCount != 2)
				return false;
			m_apView[IClient::SNAP_PREV] = m_Storage.m_pFirst;
			m_apView[IClient::SNAP_CURRENT] = m_Storage.m_pLast;
			m_Lookup.Reset(Current()->m_pAltSnap, Previous()->m_pAltSnap);
			m_PreviousStart = m_Storage.m_pFirst->m_Tick * Frequency / SERVER_TICK_SPEED;
			m_CurrentStart = m_Storage.m_pLast->m_Tick * Frequency / SERVER_TICK_SPEED;
			return true;
		}

		bool HasNext() const
		{
			const auto *pCurrent = m_apView[IClient::SNAP_CURRENT];
			return pCurrent && pCurrent->m_pNext;
		}

		bool Advance(int64_t Now, int64_t Frequency)
		{
			if(!HasNext() || m_CurrentStart >= Now)
				return false;
			auto *&pCurrent = m_apView[IClient::SNAP_CURRENT];
			m_apView[IClient::SNAP_PREV] = pCurrent;
			m_PreviousStart = m_CurrentStart;
			pCurrent = pCurrent->m_pNext;
			m_Lookup.Advance(pCurrent->m_pAltSnap);
			m_CurrentStart = pCurrent->m_Tick * Frequency / SERVER_TICK_SPEED;
			return true;
		}
	};

	// 分身收到连接确认时还没有游戏时钟。预测余量和延迟查询都等第二份快照发布后再切换。
	inline int PredictionConnection(std::span<const CStream, NUM_DUMMIES> Streams, int View)
	{
		return Streams[View].Current() ? View : IClient::CONN_MAIN;
	}
}

#endif
