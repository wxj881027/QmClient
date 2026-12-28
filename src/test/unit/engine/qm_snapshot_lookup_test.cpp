#include <engine/client/qm_snapshot_lookup.h>

#include <engine/shared/protocol.h>

#include <generated/protocol.h>

#include <gtest/gtest.h>

TEST(QmSnapshotLookup, ReceiveRespectsFirstUuidDescriptionAndLateDeclarations)
{
	constexpr int Short = CSnapshot::OFFSET_UUID_TYPE + 3;
	constexpr int Valid = Short + 32;
	constexpr int Missing = Short + 64;
	int aUuid[UUID_INT_SIZE];
	UuidToInts(g_UuidManager.GetUuid(NETOBJTYPE_DDNETCHARACTER), aUuid);

	CSnapshotBuilder Builder;
	Builder.Init();
	const int Data = 11;
	ASSERT_TRUE(Builder.NewItem(Valid, 1, &Data, sizeof(Data)));
	ASSERT_TRUE(Builder.NewItem(0, Short, &Data, sizeof(Data)));
	ASSERT_TRUE(Builder.NewItem(0, Short, aUuid, sizeof(aUuid)));
	ASSERT_TRUE(Builder.NewItem(0, Valid, aUuid, sizeof(aUuid)));
	ASSERT_TRUE(Builder.NewItem(Short, 2, &Data, sizeof(Data)));
	ASSERT_TRUE(Builder.NewItem(Missing, 3, &Data, sizeof(Data)));
	ASSERT_TRUE(Builder.NewItem(Valid, 4, &Data, sizeof(Data)));
	CSnapshotBuffer Buffer;
	const int Size = Builder.Finish(&Buffer);
	ASSERT_GT(Size, 0);
	const CSnapshot &Snapshot = *Buffer.AsSnapshot();
	ASSERT_TRUE(Snapshot.IsValid(Size));

	CQmSnapshotTypes Types(&Snapshot);
	for(int i = 0; i < Snapshot.NumItems(); ++i)
	{
		const int Internal = Snapshot.GetItem(i)->InternalType();
		EXPECT_EQ(Types.ItemType(Snapshot, Internal), Snapshot.GetItemType(i));
	}
	EXPECT_EQ(Types.ItemType(Snapshot, Valid), NETOBJTYPE_DDNETCHARACTER);
	EXPECT_EQ(Types.ItemType(*CSnapshot::EmptySnapshot(), Valid), -1);
	EXPECT_EQ(Types.ItemType(Snapshot, Valid), NETOBJTYPE_DDNETCHARACTER);
	EXPECT_EQ(Types.ItemType(Snapshot, Short), -1);
	EXPECT_EQ(Types.ItemType(Snapshot, Short), -1);
	EXPECT_EQ(Types.ItemType(Snapshot, Missing), -1);
}

TEST(QmSnapshotLookup, PreviousPlayerAndCharacterUseTheFirstMatchingItem)
{
	CSnapshotBuilder Builder;
	Builder.Init();
	const int Value = 17;
	for(const int Id : {0, MAX_CLIENTS - 1, (int)MAX_CLIENTS})
	{
		ASSERT_TRUE(Builder.NewItem(NETOBJTYPE_PLAYERINFO, Id, &Value, sizeof(Value)));
		ASSERT_TRUE(Builder.NewItem(NETOBJTYPE_CHARACTER, Id, &Value, sizeof(Value)));
	}
	ASSERT_TRUE(Builder.NewItem(NETOBJTYPE_PLAYERINFO, 0, &Value, sizeof(Value)));
	ASSERT_TRUE(Builder.NewItem(NETOBJTYPE_FLAG, 0, &Value, sizeof(Value)));
	CSnapshotBuffer Buffer;
	ASSERT_GT(Builder.Finish(&Buffer), 0);
	const auto &Previous = *Buffer.AsSnapshot();
	CQmSnapshotLookup *pActive = nullptr;
	CQmSnapshotLookup Lookup(pActive, CSnapshot::EmptySnapshot(), &Previous);
	for(const int Type : {NETOBJTYPE_PLAYERINFO, NETOBJTYPE_CHARACTER, NETOBJTYPE_FLAG})
	{
		for(const int Id : {-1, 0, 1, MAX_CLIENTS - 1, (int)MAX_CLIENTS})
		{
			EXPECT_EQ(Lookup.Find(Previous, Type, Id), Previous.FindItem(Type, Id));
			EXPECT_EQ(Lookup.Find(*CSnapshot::EmptySnapshot(), Type, Id), nullptr);
		}
	}
}

TEST(QmSnapshotLookup, ExtendedTypeMappingsBelongToOnePublication)
{
	CSnapshotBuffer Buffer;
	CQmSnapshotLookup *pActive = nullptr;
	for(const int Type : {NETOBJTYPE_DDNETCHARACTER, NETOBJTYPE_DDNETPLAYER})
	{
		CSnapshotBuilder Builder;
		Builder.Init();
		const int Value = 23;
		ASSERT_TRUE(Builder.NewItem(Type, 7, &Value, sizeof(Value)));
		ASSERT_GT(Builder.Finish(&Buffer), 0);
		const auto &Current = *Buffer.AsSnapshot();
		const int Internal = Current.GetItem(Current.NumItems() - 1)->InternalType();
		CQmSnapshotLookup Lookup(pActive, &Current, nullptr);
		ASSERT_EQ(pActive, &Lookup);
		EXPECT_EQ(Lookup.ItemType(Current, Internal), Type);
		EXPECT_EQ(Lookup.ItemType(Current, Internal), Type);
		EXPECT_EQ(Lookup.ItemType(Current, Internal - 32), Current.GetExternalItemType(Internal - 32));
		EXPECT_EQ(Lookup.ItemType(Current, Internal), Type);
		EXPECT_EQ(Lookup.ItemType(Current, NETOBJTYPE_CHARACTER), NETOBJTYPE_CHARACTER);
		EXPECT_EQ(Lookup.ItemType(*CSnapshot::EmptySnapshot(), Internal), -1);
		EXPECT_EQ(Lookup.Find(Current, Type, 7), Current.FindItem(Type, 7));
		{
			CQmSnapshotLookup Nested(pActive, CSnapshot::EmptySnapshot(), &Current);
			EXPECT_EQ(pActive, &Nested);
			EXPECT_EQ(pActive->Find(Current, Type, 7), Current.FindItem(Type, 7));
		}
		EXPECT_EQ(pActive, &Lookup);
	}
	EXPECT_EQ(pActive, nullptr);
}

TEST(QmSnapshotLookup, IndexedPreviousHandlesDuplicatesAndReusedUuidSlots)
{
	CSnapshotBuffer Buffer;
	CQmSnapshotLookup *pActive = nullptr;
	for(const int Type : {NETOBJTYPE_DDNETCHARACTER, NETOBJTYPE_DDNETPLAYER})
	{
		CSnapshotBuilder Builder;
		Builder.Init();
		for(int Id = 0; Id < 64; ++Id)
		{
			const int Value = Id * 3;
			ASSERT_TRUE(Builder.NewItem(NETOBJTYPE_CHARACTER, Id, &Value, sizeof(Value)));
		}
		const int Duplicate = 999;
		ASSERT_TRUE(Builder.NewItem(NETOBJTYPE_CHARACTER, 8, &Duplicate, sizeof(Duplicate)));
		ASSERT_TRUE(Builder.NewItem(Type, 31, &Duplicate, sizeof(Duplicate)));
		ASSERT_GT(Builder.Finish(&Buffer), 0);
		const auto &Previous = *Buffer.AsSnapshot();
		CQmSnapshotLookup Lookup(pActive, CSnapshot::EmptySnapshot(), &Previous);
		for(int Id = 0; Id < 65; ++Id)
		{
			for(int Key : {int(NETOBJTYPE_CHARACTER), int(NETOBJTYPE_DDNETPLAYER), int(NETOBJTYPE_DDNETCHARACTER)})
				EXPECT_EQ(Lookup.Find(Previous, Key, Id), Previous.FindItem(Key, Id));
		}
		EXPECT_EQ(Lookup.Find(Previous, Type, -1), nullptr);
		EXPECT_EQ(Lookup.Find(Previous, Type, CSnapshot::MAX_ID + 1), nullptr);
	}
}
