#include "snapshots.h"

#include <base/mem.h>

#include <engine/client/snapshot_ticks.h>
#include <engine/shared/compression.h>

#include <game/collision.h>

#include <iterator>

namespace hh_bot
{
CSnapshots::CSnapshots()
{
	for(int i = 0; i < NUM_NETOBJTYPES; ++i)
		m_Delta.SetStaticsize(i, m_Handler.GetObjSize(i));
}

void CSnapshots::Reset()
{
	m_Storage.PurgeAll();
	m_IncomingTick = -1;
	m_Parts.reset();
}

CSnapshots::EResult CSnapshots::Receive(int Msg, CUnpacker &Packet)
{
	client_snapshot::STicks Ticks;
	if(!client_snapshot::UnpackTicks(Packet, Ticks) || Ticks.m_GameTick < MIN_TICK || Ticks.m_GameTick >= MAX_TICK ||
		Ticks.m_GameTick <= Tick() || Ticks.m_GameTick < m_IncomingTick || Ticks.m_DeltaTick < -1 || Ticks.m_DeltaTick >= Ticks.m_GameTick)
		return EResult::IGNORE;

	const int Parts = Msg == NETMSG_SNAP ? Packet.GetInt() : 1;
	const int Part = Msg == NETMSG_SNAP ? Packet.GetInt() : 0;
	const bool Empty = Msg == NETMSG_SNAPEMPTY;
	const unsigned Crc = Empty ? 0 : Packet.GetInt();
	const int Size = Empty ? 0 : Packet.GetInt();
	if(Packet.Error() || Parts < 1 || Parts > CSnapshot::MAX_PARTS || Part < 0 || Part >= Parts ||
		Size < (Empty ? 0 : 1) || Size > MAX_SNAPSHOT_PACKSIZE || Size != Packet.RemainingSize() ||
		(Part != Parts - 1 && Size != MAX_SNAPSHOT_PACKSIZE))
		return EResult::IGNORE;

	if(m_IncomingTick != Ticks.m_GameTick)
	{
		m_IncomingTick = Ticks.m_GameTick;
		m_BaseTick = Ticks.m_DeltaTick;
		m_NumParts = Parts;
		m_Crc = Crc;
		m_Parts.reset();
	}
	if(Parts != m_NumParts || m_Crc != Crc || m_BaseTick != Ticks.m_DeltaTick || m_Parts.test(Part))
		return EResult::IGNORE;
	if(Size > 0)
		mem_copy(m_aPacked + Part * MAX_SNAPSHOT_PACKSIZE, Packet.GetRaw(Size), Size);
	m_Parts.set(Part);
	if(Part == Parts - 1)
		m_Size = Part * MAX_SNAPSHOT_PACKSIZE + Size;
	if(m_Parts.count() != static_cast<size_t>(Parts))
		return EResult::IGNORE;

	const CSnapshot *pBase = CSnapshot::EmptySnapshot();
	if(m_BaseTick >= 0 && m_Storage.Get(m_BaseTick, nullptr, &pBase, nullptr) < 0)
		return EResult::RESYNC;

	const void *pDelta = m_Delta.EmptyDelta();
	int DeltaSize = 3 * sizeof(int);
	if(m_Size > 0)
	{
		DeltaSize = CVariableInt::Decompress(m_aPacked, m_Size, m_Unpacked.Data(), sizeof(m_Unpacked.m_aData));
		if(DeltaSize < 0)
			return EResult::RESYNC;
		pDelta = m_Unpacked.Data();
	}
	const int SnapSize = m_Delta.UnpackDelta(pBase, &m_Snapshot, pDelta, DeltaSize);
	const CSnapshot *pSnapshot = m_Snapshot.AsSnapshot();
	if(SnapSize < 0 || !pSnapshot->IsValid(SnapSize) || (!Empty && pSnapshot->Crc() != Crc))
		return EResult::RESYNC;

	m_Storage.Add(m_IncomingTick, 0, SnapSize, pSnapshot, 0, nullptr);
	if(Tick() != m_IncomingTick)
		return EResult::RESYNC;
	m_Storage.PurgeUntil(Tick() - 3 * SERVER_TICK_SPEED);
	return EResult::READY;
}

static bool Evolve(CNetObj_Character &Char, int Tick, CCollision &Collision)
{
	if(Char.m_Tick == 0 || Char.m_Tick == Tick)
		return true;
	if(Char.m_Tick < Tick - 3 * SERVER_TICK_SPEED || Char.m_Tick > Tick)
		return false;

	// 服务端只在推演出现偏差时刷新基准，沿用客户端的无输入补帧。
	CWorldCore World;
	CTeamsCore Teams;
	CCharacterCore Core{};
	Core.Init(&World, &Collision, &Teams);
	Core.Reset();
	Core.Read(&Char);
	Core.m_ActiveWeapon = Char.m_Weapon;
	while(Char.m_Tick < Tick)
	{
		++Char.m_Tick;
		Core.Tick(false);
		Core.Move();
		Core.Quantize();
	}
	Core.Write(&Char);
	return true;
}

void CSnapshots::ReadFrame(CCollision &Collision, const CTeamsCore &Teams, SFrame &Frame)
{
	Frame = {};
	if(!m_Storage.m_pLast)
		return;
	Frame.m_Tick = Tick();
	const CSnapshot *pSnapshot = m_Storage.m_pLast->m_pSnap;
	for(int i = 0; i < pSnapshot->NumItems(); ++i)
	{
		const int Type = pSnapshot->GetItemType(i);
		if(Type != NETOBJTYPE_PLAYERINFO && Type != NETOBJTYPE_CLIENTINFO && Type != NETOBJTYPE_CHARACTER &&
			Type != NETOBJTYPE_DDNETCHARACTER && Type != NETEVENTTYPE_HAMMERHIT)
			continue;
		const CSnapshotItem *pItem = pSnapshot->GetItem(i);
		CUnpacker Data;
		Data.Reset(pItem->Data(), pSnapshot->GetItemSize(i));
		const void *pObject = m_Handler.SecureUnpackObj(Type, &Data);
		if(!pObject)
			continue;
		if(Type == NETEVENTTYPE_HAMMERHIT)
		{
			const auto &Hit = *static_cast<const CNetEvent_HammerHit *>(pObject);
			if(Frame.m_NumHammerHits < MAX_CLIENTS)
				Frame.m_aHammerHits[Frame.m_NumHammerHits++] = vec2(Hit.m_X, Hit.m_Y);
			continue;
		}
		const int Id = pItem->Id();
		if(Id >= MAX_CLIENTS)
			continue;
		STee &Tee = Frame.m_aTees[Id];
		if(Type == NETOBJTYPE_PLAYERINFO)
		{
			const auto &Player = *static_cast<const CNetObj_PlayerInfo *>(pObject);
			if(Player.m_ClientId != Id)
				continue;
			Tee.m_Playing = Player.m_Team != TEAM_SPECTATORS;
			Tee.m_Team = Teams.Team(Id);
			if(Player.m_Local)
				Frame.m_LocalId = Id;
		}
		else if(Type == NETOBJTYPE_CLIENTINFO)
		{
			const auto &Info = *static_cast<const CNetObj_ClientInfo *>(pObject);
			IntsToStr(Info.m_aName, std::size(Info.m_aName), Tee.m_aName.data(), Tee.m_aName.size());
		}
		else if(Type == NETOBJTYPE_CHARACTER)
		{
			Tee.m_Char = *static_cast<const CNetObj_Character *>(pObject);
			Tee.m_HasCharacter = Evolve(Tee.m_Char, Tick(), Collision);
		}
		else
		{
			Tee.m_Ext = *static_cast<const CNetObj_DDNetCharacter *>(pObject);
			Tee.m_HasExtended = true;
		}
	}
}
}
