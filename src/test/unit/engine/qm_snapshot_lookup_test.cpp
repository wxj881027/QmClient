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
	CQmSnapshotLookup Lookup;
	Lookup.Reset(CSnapshot::EmptySnapshot(), &Previous);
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
	const CQmSnapshotLookup *pActive = nullptr;
	CQmSnapshotLookup Lookup;
	for(const int Type : {NETOBJTYPE_DDNETCHARACTER, NETOBJTYPE_DDNETPLAYER})
	{
		CSnapshotBuilder Builder;
		Builder.Init();
		const int Value = 23;
		ASSERT_TRUE(Builder.NewItem(Type, 7, &Value, sizeof(Value)));
		ASSERT_GT(Builder.Finish(&Buffer), 0);
		const auto &Current = *Buffer.AsSnapshot();
		const int Internal = Current.GetItem(Current.NumItems() - 1)->InternalType();
		Lookup.Reset(&Current);
		CQmSnapshotLookup::CScope Scope(pActive, Lookup);
		ASSERT_EQ(pActive, &Lookup);
		EXPECT_EQ(Lookup.ItemType(Current, Internal), Type);
		EXPECT_EQ(Lookup.ItemType(Current, Internal), Type);
		EXPECT_EQ(Lookup.ItemType(Current, Internal - 32), Current.GetExternalItemType(Internal - 32));
		EXPECT_EQ(Lookup.ItemType(Current, Internal), Type);
		EXPECT_EQ(Lookup.ItemType(Current, NETOBJTYPE_CHARACTER), NETOBJTYPE_CHARACTER);
		EXPECT_EQ(Lookup.ItemType(*CSnapshot::EmptySnapshot(), Internal), -1);
		EXPECT_EQ(Lookup.Find(Current, Type, 7), Current.FindItem(Type, 7));
		{
			CQmSnapshotLookup Nested;
			Nested.Reset(CSnapshot::EmptySnapshot(), &Current);
			CQmSnapshotLookup::CScope NestedScope(pActive, Nested);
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
	CQmSnapshotLookup Lookup;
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
		Lookup.Reset(CSnapshot::EmptySnapshot(), &Previous);
		for(int Id = 0; Id < 65; ++Id)
		{
			for(int Key : {int(NETOBJTYPE_CHARACTER), int(NETOBJTYPE_DDNETPLAYER), int(NETOBJTYPE_DDNETCHARACTER)})
				EXPECT_EQ(Lookup.Find(Previous, Key, Id), Previous.FindItem(Key, Id));
		}
		EXPECT_EQ(Lookup.Find(Previous, Type, -1), nullptr);
		EXPECT_EQ(Lookup.Find(Previous, Type, CSnapshot::MAX_ID + 1), nullptr);
	}
}

TEST(QmSnapshotLookup, InvalidatingTheFirstDuplicateExposesTheNextMatch)
{
	CSnapshotBuffer Buffer;
	CSnapshotBuilder Builder;
	Builder.Init();
	for(int Id = 0; Id < 32; ++Id)
		ASSERT_TRUE(Builder.NewItem(NETOBJTYPE_CHARACTER, Id, &Id, sizeof(Id)));
	const int Duplicate = 999;
	ASSERT_TRUE(Builder.NewItem(NETOBJTYPE_CHARACTER, 8, &Duplicate, sizeof(Duplicate)));
	ASSERT_GT(Builder.Finish(&Buffer), 0);
	auto &Snapshot = *Buffer.AsSnapshot();
	CQmSnapshotLookup Lookup;
	Lookup.Reset(&Snapshot);
	EXPECT_EQ(Lookup.Find(Snapshot, NETOBJTYPE_CHARACTER, 7), Snapshot.GetItem(7)->Data());
	EXPECT_EQ(Lookup.Find(Snapshot, NETOBJTYPE_CHARACTER, 8), Snapshot.GetItem(8)->Data());

	Snapshot.InvalidateItem(8);
	EXPECT_EQ(Lookup.Find(Snapshot, NETOBJTYPE_CHARACTER, 8), Snapshot.GetItem(32)->Data());
	EXPECT_EQ(Lookup.Find(Snapshot, CSnapshot::MAX_TYPE, CSnapshot::MAX_ID), Snapshot.FindItem(CSnapshot::MAX_TYPE, CSnapshot::MAX_ID));
	Snapshot.InvalidateItem(32);
	EXPECT_EQ(Lookup.Find(Snapshot, NETOBJTYPE_CHARACTER, 8), nullptr);
	EXPECT_EQ(Lookup.Find(Snapshot, NETOBJTYPE_CHARACTER, 9), Snapshot.GetItem(9)->Data());
}

TEST(QmSnapshotLookup, InvalidatedDeclarationsRefreshBothDirectionsOfTheUuidMapping)
{
	constexpr int First = CSnapshot::MAX_EXTENDED_TYPE;
	constexpr int Second = First - 1;
	int aCharacter[UUID_INT_SIZE];
	int aPlayer[UUID_INT_SIZE];
	UuidToInts(g_UuidManager.GetUuid(NETOBJTYPE_DDNETCHARACTER), aCharacter);
	UuidToInts(g_UuidManager.GetUuid(NETOBJTYPE_DDNETPLAYER), aPlayer);

	CSnapshotBuilder Builder;
	Builder.Init();
	ASSERT_TRUE(Builder.NewItem(0, First, aCharacter, sizeof(aCharacter)));
	ASSERT_TRUE(Builder.NewItem(0, First, aPlayer, sizeof(aPlayer)));
	ASSERT_TRUE(Builder.NewItem(0, Second, aCharacter, sizeof(aCharacter)));
	const int Value = 1;
	ASSERT_TRUE(Builder.NewItem(First, 7, &Value, sizeof(Value)));
	ASSERT_TRUE(Builder.NewItem(Second, 7, &Value, sizeof(Value)));
	for(int Id = 0; Id < 20; ++Id)
		ASSERT_TRUE(Builder.NewItem(NETOBJTYPE_CHARACTER, Id, &Id, sizeof(Id)));

	CSnapshotBuffer Buffer;
	ASSERT_GT(Builder.Finish(&Buffer), 0);
	auto &Snapshot = *Buffer.AsSnapshot();
	CQmSnapshotLookup Lookup;
	Lookup.Reset(&Snapshot);
	EXPECT_EQ(Lookup.ItemType(Snapshot, First), NETOBJTYPE_DDNETCHARACTER);
	EXPECT_EQ(Lookup.Find(Snapshot, NETOBJTYPE_DDNETCHARACTER, 7), Snapshot.GetItem(3)->Data());
	Snapshot.InvalidateItem(0);
	EXPECT_EQ(Lookup.ItemType(Snapshot, First), NETOBJTYPE_DDNETPLAYER);
	EXPECT_EQ(Lookup.Find(Snapshot, NETOBJTYPE_DDNETCHARACTER, 7), Snapshot.GetItem(4)->Data());
	EXPECT_EQ(Lookup.Find(Snapshot, NETOBJTYPE_DDNETPLAYER, 7), Snapshot.GetItem(3)->Data());
	Snapshot.InvalidateItem(1);
	EXPECT_EQ(Lookup.ItemType(Snapshot, First), -1);
	EXPECT_EQ(Lookup.Find(Snapshot, NETOBJTYPE_DDNETPLAYER, 7), nullptr);
}

TEST(QmSnapshotLookup, PlaybackAdvanceAndSeekRefreshARewrittenBufferAtTheSameAddress)
{
	auto Fill = [](CSnapshotBuffer &Buffer, int Type, int Id) {
		CSnapshotBuilder Builder;
		Builder.Init();
		for(int i = 0; i < 16; ++i)
		{
			if(!Builder.NewItem(NETOBJTYPE_PLAYERINFO, i, &i, sizeof(i)))
				return false;
		}
		return Builder.NewItem(Type, Id, &Id, sizeof(Id)) && Builder.Finish(&Buffer) > 0;
	};
	CSnapshotBuffer A;
	CSnapshotBuffer B;
	ASSERT_TRUE(Fill(A, NETOBJTYPE_DDNETCHARACTER, 7));
	ASSERT_TRUE(Fill(B, NETOBJTYPE_DDNETPLAYER, 19));
	CQmSnapshotLookup Lookup;
	Lookup.Reset(A.AsSnapshot());
	const auto *pA = A.AsSnapshot();
	const int Internal = pA->GetItem(pA->NumItems() - 1)->InternalType();
	EXPECT_EQ(Lookup.ItemType(*A.AsSnapshot(), Internal), NETOBJTYPE_DDNETCHARACTER);
	EXPECT_NE(Lookup.Find(*A.AsSnapshot(), NETOBJTYPE_DDNETCHARACTER, 7), nullptr);
	Lookup.Advance(B.AsSnapshot());
	EXPECT_NE(Lookup.Find(*A.AsSnapshot(), NETOBJTYPE_DDNETCHARACTER, 7), nullptr);
	EXPECT_NE(Lookup.Find(*B.AsSnapshot(), NETOBJTYPE_DDNETPLAYER, 19), nullptr);

	Lookup.Advance(A.AsSnapshot());
	ASSERT_TRUE(Fill(A, NETOBJTYPE_DDNETPLAYER, 11));
	EXPECT_EQ(Lookup.ItemType(*A.AsSnapshot(), Internal), NETOBJTYPE_DDNETPLAYER);
	EXPECT_EQ(Lookup.Find(*A.AsSnapshot(), NETOBJTYPE_DDNETCHARACTER, 7), nullptr);
	EXPECT_NE(Lookup.Find(*A.AsSnapshot(), NETOBJTYPE_DDNETPLAYER, 11), nullptr);
	EXPECT_NE(Lookup.Find(*B.AsSnapshot(), NETOBJTYPE_DDNETPLAYER, 19), nullptr);

	ASSERT_TRUE(Fill(A, NETOBJTYPE_DDNETCHARACTER, 23));
	Lookup.Reset(A.AsSnapshot());
	EXPECT_EQ(Lookup.ItemType(*A.AsSnapshot(), Internal), NETOBJTYPE_DDNETCHARACTER);
	EXPECT_EQ(Lookup.Find(*A.AsSnapshot(), NETOBJTYPE_DDNETPLAYER, 11), nullptr);
	EXPECT_NE(Lookup.Find(*A.AsSnapshot(), NETOBJTYPE_DDNETCHARACTER, 23), nullptr);
}
