#ifndef ENGINE_CLIENT_QM_DEMO_SNAPSHOT_H
#define ENGINE_CLIENT_QM_DEMO_SNAPSHOT_H

#include "qm_snapshot_lookup.h"

#include <base/dbg.h>
#include <base/mem.h>

#include <generated/protocol.h>
#include <generated/protocol7.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <span>

// 只把容量足够的待改写对象交给游戏侧，保留原始顺序和重复 ID。
struct SDemoSnapshotItem
{
	enum class EType : uint8_t
	{
		PROJECTILE,
		CAMERA,
	};

	uint16_t m_Index;
	EType m_Type;

	// 旧服务器只发送相机的前四个字段，末尾的 SpectatorCount 可选。
	static constexpr int CAMERA_SIZE = offsetof(CNetObj_DDNetSpectatorInfo, m_SpectatorCount);

	CNetObj_Projectile *Projectile(CSnapshot &Snapshot) const
	{
		dbg_assert(m_Type == EType::PROJECTILE, "Not a projectile");
		return reinterpret_cast<CNetObj_Projectile *>(const_cast<int *>(Snapshot.GetItem(m_Index)->Data()));
	}

	void WriteCamera(CSnapshot &Snapshot, const CNetObj_DDNetSpectatorInfo &Camera) const
	{
		dbg_assert(m_Type == EType::CAMERA, "Not a camera");
		mem_copy(const_cast<int *>(Snapshot.GetItem(m_Index)->Data()), &Camera, CAMERA_SIZE);
	}
};

// 借用已通过 CSnapshot::IsValid 的接收缓冲。入库前仅收集改写范围，不能改变增量基准。
// 0.6 和 0.7 都在初次读取对象时收集，录制仍以原始快照为准。
class CDemoSnapshotWriter
{
	friend class CQmSnapshotReader;

	CSnapshot &m_Snapshot;
	SDemoSnapshotItem m_aItems[CSnapshot::MAX_ITEMS];
	int m_Count = 0;

	void Inspect(int Index, int Type, int Size)
	{
		if(Type == NETOBJTYPE_PROJECTILE && Size >= static_cast<int>(sizeof(CNetObj_Projectile)))
			m_aItems[m_Count++] = {static_cast<uint16_t>(Index), SDemoSnapshotItem::EType::PROJECTILE};
		else if(Type == NETOBJTYPE_DDNETSPECTATORINFO && Size >= SDemoSnapshotItem::CAMERA_SIZE)
			m_aItems[m_Count++] = {static_cast<uint16_t>(Index), SDemoSnapshotItem::EType::CAMERA};
	}

public:
	explicit CDemoSnapshotWriter(CSnapshot &Snapshot) :
		m_Snapshot(Snapshot) {}
	CDemoSnapshotWriter(const CDemoSnapshotWriter &) = delete;
	CDemoSnapshotWriter &operator=(const CDemoSnapshotWriter &) = delete;

	template<typename TGameClient, typename TRecorders>
	int Record(TGameClient &Game, TRecorders &aRecorders, int Tick, int Size, int Conn, bool Sixup)
	{
		const auto Last = std::end(aRecorders);
		const auto First = std::find_if(std::begin(aRecorders), Last, [](const auto &Recorder) { return Recorder.IsRecording(); });
		if(First == Last)
			return 0;

		if(m_Count)
			Game.ProcessDemoSnapshot(&m_Snapshot, std::span<const SDemoSnapshotItem>(m_aItems, m_Count));

		CSnapshotBuffer Seven;
		if(Sixup)
		{
			Size = Game.OnDemoRecSnap7(&m_Snapshot, &Seven, Conn);
			if(Size < 0)
				return Size;
		}
		for(auto It = First; It != Last; ++It)
			if(It->IsRecording())
				It->RecordSnapshot(Tick, Sixup ? Seven.AsSnapshot() : &m_Snapshot, Size);
		return Size;
	}
};

// 校验和翻译按原始顺序读取一次。录像只关心原始对象容量，不依赖校验器产出的替代对象。
class CQmSnapshotReader
{
	const CSnapshot &m_Source;
	CQmSnapshotTypes m_Types;
	CDemoSnapshotWriter *m_pDemo;
	int m_Next = 0;

public:
	struct SItem
	{
		const CSnapshotItem *m_pItem;
		int m_Type;
		int m_Size;
	};

	explicit CQmSnapshotReader(const CSnapshot &Source, CDemoSnapshotWriter *pDemo = nullptr) :
		m_Source(Source),
		m_Types(&Source),
		m_pDemo(pDemo)
	{
		dbg_assert(!pDemo || &pDemo->m_Snapshot == &Source, "Demo and validation must use the same snapshot");
		if(pDemo)
			pDemo->m_Count = 0;
	}
	CQmSnapshotReader(const CQmSnapshotReader &) = delete;
	CQmSnapshotReader &operator=(const CQmSnapshotReader &) = delete;

	bool HasNext() const { return m_Next < m_Source.NumItems(); }

	SItem Next()
	{
		dbg_assert(HasNext(), "No more snapshot items");
		const int Index = m_Next++;
		const CSnapshotItem *pItem = m_Source.GetItem(Index);
		const int Type = m_Types.ItemType(m_Source, pItem->InternalType());
		const int Size = m_Source.GetItemSize(Index);
		if(m_pDemo)
			m_pDemo->Inspect(Index, Type, Size);
		return {pItem, Type, Size};
	}
};

// 0.7 扩展对象在首趟单独安全解包。这里仅登记原校验器认可的普通对象。
// 回放仍原位标记无效键，在线原帧要保留为增量基准，不能更改。
class CQmValidatedSevenItems
{
	CSnapshot *m_pPlayback;
	uint16_t m_aIndices[CSnapshot::MAX_ITEMS];
	int m_Count = 0;

public:
	explicit CQmValidatedSevenItems(CSnapshot *pPlayback) :
		m_pPlayback(pPlayback) {}

	bool Validate(protocol7::CNetObjHandler &Handler, int Index, const CQmSnapshotReader::SItem &Item)
	{
		dbg_assert(Item.m_Type > 0 && Item.m_Type < OFFSET_UUID, "Not a standard 0.7 item");
		if(Handler.ValidateObj(Item.m_Type, Item.m_pItem->Data(), Item.m_Size) != 0)
		{
			dbg_msg("sixup", "invalidated index=%d type=%d (%s) size=%d id=%d",
				Index, Item.m_Type, Handler.GetObjName(Item.m_Type), Item.m_Size, Item.m_pItem->Id());
			if(m_pPlayback)
				m_pPlayback->InvalidateItem(Index);
			return false;
		}
		m_aIndices[m_Count++] = static_cast<uint16_t>(Index);
		return true;
	}

	std::span<const uint16_t> Indices() const { return {m_aIndices, static_cast<size_t>(m_Count)}; }
};

#endif
