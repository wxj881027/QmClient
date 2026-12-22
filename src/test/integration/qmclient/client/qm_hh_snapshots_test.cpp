#include <qm/hh_bot/snapshots.h>

#include <engine/shared/compression.h>
#include <engine/shared/packer.h>

#include <game/collision.h>
#include <game/layers.h>

#include <gtest/gtest.h>
#include <test/support/prediction_collision_map.h>

#include <algorithm>
#include <iterator>
#include <memory>

namespace
{
using namespace hh_bot;
using EResult = CSnapshots::EResult;

class QmHhSnapshots : public testing::Test
{
protected:
	CSnapshots m_Receiver;
	CSnapshotBuffer m_Buffer;
	CSnapshotDeltaBuffer m_DeltaData;
	unsigned char m_aPacked[CSnapshot::MAX_SIZE];
	int m_Size = 0;
	int m_Parts = 0;

	void MakeSnapshot(int PlayerCount)
	{
		CSnapshotBuilder Builder;
		Builder.Init();
		for(int Id = 0; Id < PlayerCount; ++Id)
		{
			CNetObj_PlayerInfo Info{};
			Info.m_ClientId = Id;
			Info.m_Local = Id == 0;
			ASSERT_TRUE(Builder.NewItem(NETOBJTYPE_PLAYERINFO, Id, &Info, sizeof(Info)));
			CNetObj_Character Char{};
			Char.m_Tick = 98;
			Char.m_X = 64 + Id * 40;
			Char.m_Y = 100;
			Char.m_VelY = -5 * 256;
			Char.m_HookedPlayer = -1;
			ASSERT_TRUE(Builder.NewItem(NETOBJTYPE_CHARACTER, Id, &Char, sizeof(Char)));
			CNetObj_DDNetCharacter Ext{};
			Ext.m_FreezeEnd = Id == 0 ? 245 : 0;
			ASSERT_TRUE(Builder.NewItem(NETOBJTYPE_DDNETCHARACTER, Id, &Ext, sizeof(Ext)));
		}
		CNetEvent_HammerHit Hit{};
		Hit.m_X = 78;
		Hit.m_Y = 95;
		ASSERT_TRUE(Builder.NewItem(NETEVENTTYPE_HAMMERHIT, 0, &Hit, sizeof(Hit)));
		ASSERT_GT(Builder.Finish(&m_Buffer), 0);
		CSnapshotDelta Delta;
		CNetObjHandler Handler;
		for(int i = 0; i < NUM_NETOBJTYPES; ++i)
			Delta.SetStaticsize(i, Handler.GetObjSize(i));
		const int DeltaSize = Delta.CreateDelta(CSnapshot::EmptySnapshot(), m_Buffer.AsSnapshot(), m_DeltaData.Data());
		ASSERT_GT(DeltaSize, 0);
		m_Size = CVariableInt::Compress(m_DeltaData.Data(), DeltaSize, m_aPacked, sizeof(m_aPacked));
		ASSERT_GT(m_Size, 0);
		m_Parts = (m_Size + MAX_SNAPSHOT_PACKSIZE - 1) / MAX_SNAPSHOT_PACKSIZE;
	}

	EResult Deliver(int Part, int Tick = 100, bool Corrupt = false)
	{
		CPacker Message;
		Message.Reset();
		Message.AddInt(Tick);
		Message.AddInt(Tick + 1);
		if(m_Parts > 1)
		{
			Message.AddInt(m_Parts);
			Message.AddInt(Part);
		}
		const int Start = Part * MAX_SNAPSHOT_PACKSIZE;
		const int Size = std::min<int>(m_Size - Start, MAX_SNAPSHOT_PACKSIZE);
		Message.AddInt(m_Buffer.AsSnapshot()->Crc() ^ (Corrupt ? 1u : 0u));
		Message.AddInt(Size);
		Message.AddRaw(m_aPacked + Start, Size);
		CUnpacker Packet;
		Packet.Reset(Message.Data(), Message.Size());
		return m_Receiver.Receive(m_Parts > 1 ? NETMSG_SNAP : NETMSG_SNAPSINGLE, Packet);
	}

	EResult DeliverEmpty(int Tick, int Base)
	{
		CPacker Message;
		Message.Reset();
		Message.AddInt(Tick);
		Message.AddInt(Tick - Base);
		CUnpacker Packet;
		Packet.Reset(Message.Data(), Message.Size());
		return m_Receiver.Receive(NETMSG_SNAPEMPTY, Packet);
	}
};

TEST_F(QmHhSnapshots, DecodesPlayerFreezeHammerAndEvolvesBothPositionsToCurrentTick)
{
	ASSERT_NO_FATAL_FAILURE(MakeSnapshot(2));
	ASSERT_EQ(Deliver(0), EResult::READY);
	CPredictionCollisionMap Map;
	CLayers Layers;
	Layers.Init(&Map, true);
	CCollision Collision;
	Collision.Init(&Layers);
	CTeamsCore Teams;
	Teams.Team(1, 3);
	SFrame Frame;
	m_Receiver.ReadFrame(Collision, Teams, Frame);
	EXPECT_EQ(Frame.m_LocalId, 0);
	EXPECT_EQ(Frame.m_aTees[0].m_Ext.m_FreezeEnd, 245);
	EXPECT_EQ(Frame.m_aTees[1].m_Team, 3);
	EXPECT_EQ(Frame.m_aTees[1].m_Ext.m_FreezeEnd, 0);
	EXPECT_EQ(Frame.m_aTees[0].m_Char.m_Tick, 100);
	EXPECT_LT(Frame.m_aTees[1].Pos().y, 100.0f);
	ASSERT_EQ(Frame.m_NumHammerHits, 1);
	EXPECT_EQ(Frame.m_aHammerHits[0], vec2(78, 95));
}

TEST_F(QmHhSnapshots, OutOfOrderPartsPublishOnceAfterAllArrive)
{
	ASSERT_NO_FATAL_FAILURE(MakeSnapshot(32));
	ASSERT_GT(m_Parts, 1);
	EXPECT_EQ(Deliver(m_Parts - 1), EResult::IGNORE);
	EXPECT_EQ(Deliver(m_Parts - 1), EResult::IGNORE);
	for(int i = m_Parts - 2; i > 0; --i)
		EXPECT_EQ(Deliver(i), EResult::IGNORE);
	EXPECT_EQ(m_Receiver.Tick(), -1);
	EXPECT_EQ(Deliver(0), EResult::READY);
	EXPECT_EQ(m_Receiver.Tick(), 100);
	EXPECT_EQ(Deliver(0), EResult::IGNORE);
}

TEST_F(QmHhSnapshots, CrcFailurePreservesLastGoodBaseAndResetForgetsIt)
{
	ASSERT_NO_FATAL_FAILURE(MakeSnapshot(2));
	ASSERT_EQ(Deliver(0), EResult::READY);
	EXPECT_EQ(Deliver(0, 102, true), EResult::RESYNC);
	EXPECT_EQ(m_Receiver.Tick(), 100);
	EXPECT_EQ(DeliverEmpty(104, 100), EResult::READY);
	m_Receiver.Reset();
	EXPECT_EQ(m_Receiver.Tick(), -1);
	EXPECT_EQ(DeliverEmpty(106, 104), EResult::RESYNC);
	EXPECT_EQ(Deliver(0, 108), EResult::READY);
}
}
