#include <engine/client/qm_demo_snapshot.h>

#include <gtest/gtest.h>

#include <array>
#include <vector>

namespace
{
void ReadSnapshot(const CSnapshot &Source, CDemoSnapshotWriter &Writer)
{
	CQmSnapshotReader Reader(Source, &Writer);
	int Index = 0;
	while(Reader.HasNext())
	{
		const auto [pItem, Type, Size] = Reader.Next();
		EXPECT_EQ(pItem, Source.GetItem(Index));
		EXPECT_EQ(Type, Source.GetItemType(Index));
		EXPECT_EQ(Size, Source.GetItemSize(Index));
		++Index;
	}
	EXPECT_EQ(Index, Source.NumItems());
}

struct SGame
{
	int m_Writes = 0;
	int m_Seven = 0;
	int m_Conn = -1;
	bool m_Fail = false;
	std::vector<SDemoSnapshotItem> m_vItems;

	void ProcessDemoSnapshot(CSnapshot *pSnap, std::span<const SDemoSnapshotItem> Items)
	{
		++m_Writes;
		m_vItems.assign(Items.begin(), Items.end());
		for(const auto &Item : Items)
		{
			if(Item.m_Type == SDemoSnapshotItem::EType::PROJECTILE)
				Item.Projectile(*pSnap)->m_X = 42;
			else
			{
				CNetObj_DDNetSpectatorInfo Camera{};
				Camera.m_HasCameraInfo = 1;
				Camera.m_Zoom = 1500;
				Camera.m_Deadzone = 31;
				Camera.m_FollowFactor = 47;
				Item.WriteCamera(*pSnap, Camera);
			}
		}
	}

	int OnDemoRecSnap7(CSnapshot *pFrom, CSnapshotBuffer *pTo, int Conn)
	{
		++m_Seven;
		m_Conn = Conn;
		if(m_Fail)
			return -4;
		CSnapshotBuilder Builder;
		Builder.Init();
		if(!Builder.NewItem(NETOBJTYPE_FLAG, 0, pFrom->GetItem(0)->Data(), sizeof(int)))
			return -1;
		return Builder.Finish(pTo);
	}
};

struct SRecorder
{
	bool m_Active = true;
	int m_Id = 0;
	std::vector<int> *m_pOrder = nullptr;
	int m_Tick = -1;
	int m_Size = 0;
	int m_Type = 0;
	int m_FirstValue = 0;

	bool IsRecording() const { return m_Active; }
	void RecordSnapshot(int Tick, const void *pData, int Size)
	{
		if(m_pOrder)
			m_pOrder->push_back(m_Id);
		const auto *pSnap = static_cast<const CSnapshot *>(pData);
		ASSERT_TRUE(pSnap->IsValid(Size));
		m_Tick = Tick;
		m_Size = Size;
		m_Type = pSnap->GetItemType(0);
		m_FirstValue = pSnap->GetItem(0)->Data()[0];
	}
};
}

TEST(DemoSnapshotWriteGuard, ShortCameraIsSkippedWhileLaterLegacyCameraRemainsWritable)
{
	CSnapshotBuilder Builder;
	Builder.Init();

	const std::array aLocalData{0, 1250, 10, 20};
	ASSERT_TRUE(Builder.NewItem(NETOBJTYPE_DDNETSPECTATORINFO, 0, aLocalData.data(), sizeof(int)));
	ASSERT_TRUE(Builder.NewItem(NETOBJTYPE_DDNETSPECTATORINFO, 1, aLocalData.data(), sizeof(aLocalData)));

	CSnapshotBuffer Buffer;
	const int Size = Builder.Finish(&Buffer);
	ASSERT_GT(Size, 0);
	CSnapshot &Snapshot = *Buffer.AsSnapshot();
	ASSERT_TRUE(Snapshot.IsValid(Size));
	const auto *pShort = static_cast<const int *>(Snapshot.FindItem(NETOBJTYPE_DDNETSPECTATORINFO, 0));
	const auto *pLegacy = static_cast<const int *>(Snapshot.FindItem(NETOBJTYPE_DDNETSPECTATORINFO, 1));
	ASSERT_NE(pShort, nullptr);
	ASSERT_NE(pLegacy, nullptr);

	SGame Game;
	SRecorder aRecorders[1];
	CDemoSnapshotWriter Writer(Snapshot);
	ReadSnapshot(Snapshot, Writer);
	EXPECT_EQ(Writer.Record(Game, aRecorders, 14, Size, 0, false), Size);
	ASSERT_EQ(Game.m_vItems.size(), 1u);
	EXPECT_EQ(Game.m_vItems[0].m_Type, SDemoSnapshotItem::EType::CAMERA);
	EXPECT_EQ(*pShort, 0);
	EXPECT_EQ(pLegacy[0], 1);
	EXPECT_EQ(pLegacy[1], 1500);
	EXPECT_EQ(pLegacy[2], 31);
	EXPECT_EQ(pLegacy[3], 47);
	EXPECT_EQ(Snapshot.FindItem(NETOBJTYPE_DDNETSPECTATORINFO, 0), pShort);
	EXPECT_EQ(Snapshot.FindItem(NETOBJTYPE_DDNETSPECTATORINFO, 1), pLegacy);
	EXPECT_TRUE(Snapshot.IsValid(Size));
}

TEST(DemoSnapshotWriteGuard, InspectedItemsKeepDuplicateOrderAndExcludeShortOrUnrelatedData)
{
	CSnapshotBuilder Builder;
	Builder.Init();
	const int Data = 0;
	ASSERT_TRUE(Builder.NewItem(NETOBJTYPE_PROJECTILE, 0, &Data, sizeof(Data)));
	ASSERT_TRUE(Builder.NewItem(NETOBJTYPE_SPECTATORCOUNT, 0, &Data, sizeof(Data)));
	const CNetObj_Projectile Projectile{};
	CNetObj_DDNetSpectatorInfo Camera{};
	Camera.m_SpectatorCount = 7;
	ASSERT_TRUE(Builder.NewItem(NETOBJTYPE_PROJECTILE, 1, &Projectile, sizeof(Projectile)));
	ASSERT_TRUE(Builder.NewItem(NETOBJTYPE_DDNETSPECTATORINFO, 0, &Camera, sizeof(Camera)));
	ASSERT_TRUE(Builder.NewItem(NETOBJTYPE_PROJECTILE, 1, &Projectile, sizeof(Projectile)));

	CSnapshotBuffer Buffer;
	const int Size = Builder.Finish(&Buffer);
	ASSERT_GT(Size, 0);
	CSnapshot &Snapshot = *Buffer.AsSnapshot();
	ASSERT_TRUE(Snapshot.IsValid(Size));
	CDemoSnapshotWriter Writer(Snapshot);
	ReadSnapshot(Snapshot, Writer);
	EXPECT_EQ(Snapshot.GetItem(0)->Data()[0], 0);

	SGame Game;
	SRecorder aRecorders[1];
	EXPECT_EQ(Writer.Record(Game, aRecorders, 13, Size, 0, false), Size);
	ASSERT_EQ(Game.m_vItems.size(), 3u);
	EXPECT_EQ(Game.m_vItems[0].m_Type, SDemoSnapshotItem::EType::PROJECTILE);
	EXPECT_EQ(Game.m_vItems[1].m_Type, SDemoSnapshotItem::EType::CAMERA);
	EXPECT_EQ(Game.m_vItems[2].m_Type, SDemoSnapshotItem::EType::PROJECTILE);
	EXPECT_LT(Game.m_vItems[0].m_Index, Game.m_vItems[1].m_Index);
	EXPECT_LT(Game.m_vItems[1].m_Index, Game.m_vItems[2].m_Index);
	EXPECT_EQ(Snapshot.GetItem(0)->Data()[0], 0);
	EXPECT_EQ(Snapshot.GetItem(Snapshot.NumItems() - 1)->Data()[0], 42);
	const auto *pCamera = static_cast<const CNetObj_DDNetSpectatorInfo *>(Snapshot.FindItem(NETOBJTYPE_DDNETSPECTATORINFO, 0));
	ASSERT_NE(pCamera, nullptr);
	EXPECT_EQ(pCamera->m_FollowFactor, 47);
	EXPECT_EQ(pCamera->m_SpectatorCount, 7);
	ASSERT_NE(Snapshot.FindItem(NETOBJTYPE_SPECTATORCOUNT, 0), nullptr);
	EXPECT_EQ(*static_cast<const int *>(Snapshot.FindItem(NETOBJTYPE_SPECTATORCOUNT, 0)), 0);
	EXPECT_EQ(aRecorders[0].m_Tick, 13);
	EXPECT_EQ(aRecorders[0].m_Size, Size);
}

TEST(DemoSnapshotWriteGuard, SevenValidationKeepsOnlineKeysAndInvalidatesOnlyPlaybackFailures)
{
	for(const bool Playback : {false, true})
	{
		CSnapshotBuilder Builder;
		Builder.Init();
		protocol7::CNetObj_Projectile Projectile{};
		const int Short = 0;
		ASSERT_TRUE(Builder.NewItem(protocol7::NETOBJTYPE_PROJECTILE, 1, &Projectile, sizeof(Projectile)));
		ASSERT_TRUE(Builder.NewItem(protocol7::NETOBJTYPE_PROJECTILE, 2, &Short, sizeof(Short)));
		Projectile.m_Type = -1;
		ASSERT_TRUE(Builder.NewItem(protocol7::NETOBJTYPE_PROJECTILE, 3, &Projectile, sizeof(Projectile)));
		Projectile.m_Type = 0;
		ASSERT_TRUE(Builder.NewItem(protocol7::NETOBJTYPE_PROJECTILE, 1, &Projectile, sizeof(Projectile)));
		CSnapshotBuffer Buffer;
		const int Size = Builder.Finish(&Buffer);
		ASSERT_GT(Size, 0);
		CSnapshot &Source = *Buffer.AsSnapshot();
		ASSERT_TRUE(Source.IsValid(Size));
		const int ShortKey = Source.GetItem(1)->Key();
		const int InvalidKey = Source.GetItem(2)->Key();

		protocol7::CNetObjHandler Handler;
		CDemoSnapshotWriter Writer(Source);
		CQmSnapshotReader Reader(Source, Playback ? nullptr : &Writer);
		CQmValidatedSevenItems Valid(Playback ? &Source : nullptr);
		for(int i = 0; Reader.HasNext(); ++i)
			Valid.Validate(Handler, i, Reader.Next());
		ASSERT_EQ(Valid.Indices().size(), 2u);
		EXPECT_EQ(Valid.Indices()[0], 0);
		EXPECT_EQ(Valid.Indices()[1], 3);
		EXPECT_EQ(Source.GetItem(1)->Key(), Playback ? -1 : ShortKey);
		EXPECT_EQ(Source.GetItem(2)->Key(), Playback ? -1 : InvalidKey);

		if(!Playback)
		{
			// 录像仍以原帧为准。完整但类型值不合法的对象不会进入翻译，仍可改写录像字段。
			SGame Game;
			SRecorder aRecorders[1];
			ASSERT_GT(Writer.Record(Game, aRecorders, 36, Size, 0, true), 0);
			ASSERT_EQ(Game.m_vItems.size(), 3u);
			EXPECT_EQ(Game.m_vItems[1].m_Index, 2);
		}
	}
}

TEST(DemoSnapshotWriteGuard, SixupRewritesAndTranslatesOnceForActiveRecordersInOriginalOrder)
{
	CSnapshotBuilder Builder;
	Builder.Init();
	const CNetObj_Projectile Projectile{};
	ASSERT_TRUE(Builder.NewItem(NETOBJTYPE_PROJECTILE, 5, &Projectile, sizeof(Projectile)));
	CSnapshotBuffer Buffer;
	const int Size = Builder.Finish(&Buffer);
	ASSERT_GT(Size, 0);
	CDemoSnapshotWriter Writer(*Buffer.AsSnapshot());
	ReadSnapshot(*Buffer.AsSnapshot(), Writer);

	SGame Game;
	std::vector<int> vOrder;
	SRecorder aRecorders[] = {{false, 0, &vOrder}, {false, 1, &vOrder}, {false, 2, &vOrder}, {false, 3, &vOrder}};
	EXPECT_EQ(Writer.Record(Game, aRecorders, 12, Size, 1, true), 0);
	EXPECT_EQ(Game.m_Writes, 0);
	EXPECT_EQ(Game.m_Seven, 0);
	EXPECT_TRUE(vOrder.empty());

	aRecorders[1].m_Active = true;
	aRecorders[3].m_Active = true;
	const int TranslatedSize = Writer.Record(Game, aRecorders, 17, Size, 1, true);
	ASSERT_GT(TranslatedSize, 0);
	EXPECT_NE(TranslatedSize, Size);
	EXPECT_EQ(Game.m_Writes, 1);
	EXPECT_EQ(Game.m_Seven, 1);
	EXPECT_EQ(Game.m_Conn, 1);
	EXPECT_EQ(vOrder, (std::vector<int>{1, 3}));
	for(int Index : {1, 3})
	{
		EXPECT_EQ(aRecorders[Index].m_Tick, 17);
		EXPECT_EQ(aRecorders[Index].m_Type, NETOBJTYPE_FLAG);
		EXPECT_EQ(aRecorders[Index].m_Size, TranslatedSize);
		EXPECT_EQ(aRecorders[Index].m_FirstValue, 42);
	}
}

TEST(DemoSnapshotWriteGuard, NoWritableItemsStillRecordAndFailedTranslationPublishesNothing)
{
	CSnapshotBuilder Builder;
	Builder.Init();
	const int Value = 19;
	ASSERT_TRUE(Builder.NewItem(NETOBJTYPE_PROJECTILE, 2, &Value, sizeof(Value)));
	CSnapshotBuffer Buffer;
	const int Size = Builder.Finish(&Buffer);
	ASSERT_GT(Size, 0);
	CDemoSnapshotWriter Writer(*Buffer.AsSnapshot());
	ReadSnapshot(*Buffer.AsSnapshot(), Writer);
	SGame Game;
	SRecorder aRecorders[1];
	EXPECT_EQ(Writer.Record(Game, aRecorders, 23, Size, 0, false), Size);
	EXPECT_EQ(Game.m_Writes, 0);
	EXPECT_EQ(aRecorders[0].m_FirstValue, Value);
	EXPECT_EQ(aRecorders[0].m_Tick, 23);

	Game.m_Fail = true;
	EXPECT_EQ(Writer.Record(Game, aRecorders, 24, Size, 0, true), -4);
	EXPECT_EQ(Game.m_Writes, 0);
	EXPECT_EQ(Game.m_Seven, 1);
	EXPECT_EQ(aRecorders[0].m_Tick, 23);
}
