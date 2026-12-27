#include <base/mem.h>

#include <engine/shared/snapshot.h>
#include <engine/shared/uuid_manager.h>

#include <generated/protocol.h>

#include <gtest/gtest.h>

#include <limits>
#include <vector>

TEST(Snapshot, FullWidthInternalTypeRoundTrips)
{
	CSnapshotBuilder Builder;
	Builder.Init();
	const int Value = 42;
	ASSERT_TRUE(Builder.NewItem(0xffff, 17, &Value, sizeof(Value)));
	CSnapshotBuffer Buffer;
	Builder.Finish(&Buffer);
	const auto *pItem = Buffer.AsSnapshot()->GetItem(0);
	EXPECT_EQ(pItem->InternalType(), 0xffff);
	EXPECT_EQ(pItem->Id(), 17);
}

TEST(Snapshot, CrcOneInt)
{
	CSnapshotBuilder Builder;
	Builder.Init();

	CNetObj_Flag Flag;
	Flag.m_X = 4;
	Flag.m_Y = 0;
	Flag.m_Team = 0;
	ASSERT_TRUE(Builder.NewItem(NETOBJTYPE_FLAG, 0, &Flag, sizeof(Flag)));

	CSnapshotBuffer Buffer;
	Builder.Finish(&Buffer);
	ASSERT_EQ(Buffer.AsSnapshot()->Crc(), 4);
}

TEST(Snapshot, CrcTwoInts)
{
	CSnapshotBuilder Builder;
	Builder.Init();

	CNetObj_Flag Flag;
	Flag.m_X = 1;
	Flag.m_Y = 1;
	Flag.m_Team = 0;
	ASSERT_TRUE(Builder.NewItem(NETOBJTYPE_FLAG, 0, &Flag, sizeof(Flag)));

	CSnapshotBuffer Buffer;
	Builder.Finish(&Buffer);
	ASSERT_EQ(Buffer.AsSnapshot()->Crc(), 2);
}

TEST(Snapshot, CrcBiggerInts)
{
	CSnapshotBuilder Builder;
	Builder.Init();

	CNetObj_Flag Flag;
	Flag.m_X = 99999999;
	Flag.m_Y = 1;
	Flag.m_Team = 1;
	ASSERT_TRUE(Builder.NewItem(NETOBJTYPE_FLAG, 0, &Flag, sizeof(Flag)));

	CSnapshotBuffer Buffer;
	Builder.Finish(&Buffer);
	ASSERT_EQ(Buffer.AsSnapshot()->Crc(), 100000001);
}

TEST(Snapshot, CrcOverflow)
{
	CSnapshotBuilder Builder;
	Builder.Init();

	CNetObj_Flag Flag;
	Flag.m_X = 0xFFFFFFFF;
	Flag.m_Y = 1;
	Flag.m_Team = 1;
	ASSERT_TRUE(Builder.NewItem(NETOBJTYPE_FLAG, 0, &Flag, sizeof(Flag)));

	CSnapshotBuffer Buffer;
	Builder.Finish(&Buffer);
	ASSERT_EQ(Buffer.AsSnapshot()->Crc(), 1);
}

TEST(Snapshot, RejectsUnalignedItemOffset)
{
	CSnapshotBuffer Buffer;
	mem_zero(&Buffer, sizeof(Buffer));
	int *pData = (int *)Buffer.m_aData;
	pData[0] = sizeof(CSnapshotItem) + sizeof(int32_t);
	pData[1] = 1;
	pData[2] = 1;

	EXPECT_FALSE(Buffer.AsSnapshot()->IsValid(sizeof(CSnapshot) + sizeof(int32_t) + pData[0]));
}

TEST(Snapshot, RejectsUnalignedItemSize)
{
	CSnapshotBuffer Buffer;
	mem_zero(&Buffer, sizeof(Buffer));
	int *pData = (int *)Buffer.m_aData;
	pData[0] = sizeof(CSnapshotItem) + 1;
	pData[1] = 1;
	pData[2] = 0;

	EXPECT_FALSE(Buffer.AsSnapshot()->IsValid(sizeof(CSnapshot) + sizeof(int32_t) + pData[0]));
}

TEST(Snapshot, OversizedRawItemLeavesCapacityForValidItem)
{
	CSnapshotBuilder Builder;
	Builder.Init();

	constexpr int MaxPayloadSize = CSnapshot::MAX_SIZE - sizeof(CSnapshot) - sizeof(CSnapshotItem) - sizeof(int);
	EXPECT_EQ(Builder.NewItemRaw(1, 0, MaxPayloadSize + sizeof(int32_t)), nullptr);
	ASSERT_NE(Builder.NewItemRaw(1, 1, MaxPayloadSize), nullptr);

	CSnapshotBuffer Buffer;
	const int Size = Builder.Finish(&Buffer);
	EXPECT_EQ(Size, CSnapshot::MAX_SIZE);
	ASSERT_TRUE(Buffer.AsSnapshot()->IsValid(Size));
	ASSERT_EQ(Buffer.AsSnapshot()->NumItems(), 1);
	EXPECT_EQ(Buffer.AsSnapshot()->GetItem(0)->Id(), 1);
}

TEST(Snapshot, ExtendedTypeFailsWhenUuidItemExhaustsCapacity)
{
	CSnapshotBuilder Builder;
	Builder.Init();

	const int32_t Data = 0;
	for(int i = 0; i < CSnapshot::MAX_ITEMS - 1; i++)
	{
		ASSERT_TRUE(Builder.NewItem(1, i, &Data, sizeof(Data)));
	}

	// 扩展类型需要额外的 UUID 说明项。说明项占用最后一个槽位后，
	// 实际对象必须被拒绝，而不是越过 m_aOffsets 边界。
	EXPECT_FALSE(Builder.NewItem(OFFSET_UUID, 0, &Data, sizeof(Data)));
	EXPECT_EQ(Builder.FinishIfNoDroppedItems(nullptr), -1);
}

TEST(Snapshot, UnknownUuidTypePreservesBuilderAssertionContract)
{
	CSnapshotBuilder Builder;
	Builder.Init();
	const int Data = 0;
	ASSERT_DEATH(Builder.NewItem(std::numeric_limits<int>::max(), 0, &Data, sizeof(Data)), "");
}

TEST(SnapshotDelta, LargeDeltaNeedsDoubleSizedBuffer)
{
	// 官方 be3e5e6a3：对象多、数据大时 delta 会比快照本身还大，
	// 所以缓冲要用两倍 CSnapshot::MAX_SIZE；容量不足时 CreateDelta 返回 -1，
	// 调用方必须按失败处理，而不是当成“零变化”。
	constexpr int ITEM_DATA_INTS = 8189; // 两个对象刚好把快照填满 64 KiB

	CSnapshotDelta Delta;
	Delta.SetStaticsize(0, 0);
	Delta.SetStaticsize(1, ITEM_DATA_INTS * sizeof(int32_t));

	CSnapshotBuilder Builder;
	Builder.Init();
	const std::vector<int32_t> vItemData(ITEM_DATA_INTS, 7);
	ASSERT_TRUE(Builder.NewItem(1, 0, vItemData.data(), (int)vItemData.size() * sizeof(int32_t)));
	ASSERT_TRUE(Builder.NewItem(1, 1, vItemData.data(), (int)vItemData.size() * sizeof(int32_t)));

	CSnapshotBuffer Snapshot;
	const int SnapshotSize = Builder.Finish(&Snapshot);
	ASSERT_EQ(SnapshotSize, (int)CSnapshot::MAX_SIZE);

	// 一倍缓冲装不下这个 delta，必须返回 -1 而不是写越界。
	std::vector<int32_t> vSmallBuffer(CSnapshot::MAX_SIZE / sizeof(int32_t), 0);
	EXPECT_EQ(Delta.CreateDelta(CSnapshot::EmptySnapshot(), Snapshot.AsSnapshot(), vSmallBuffer.data(), (int)(vSmallBuffer.size() * sizeof(int32_t))), -1);

	// 两倍缓冲足够，并且确实用到了超过一个快照上限的容量。
	CSnapshotDeltaBuffer BigBuffer;
	const int DeltaSize = Delta.CreateDelta(CSnapshot::EmptySnapshot(), Snapshot.AsSnapshot(), BigBuffer.Data(), sizeof(BigBuffer.m_aData));
	EXPECT_GT(DeltaSize, (int)CSnapshot::MAX_SIZE);
	EXPECT_LE(DeltaSize, (int)sizeof(BigBuffer.m_aData));
}

TEST(SnapshotDelta, MalformedDeltaIsRejected)
{
	// 官方 0198e362b 修的是 C++ 解包里的指针加法溢出；
	// 这里用畸形 delta 覆盖同类边界：越界和非法计数都必须返回失败。
	CSnapshotDelta Delta;
	Delta.SetStaticsize(0, 0);

	CSnapshotBuffer To;

	// 空 delta
	{
		EXPECT_LT(Delta.UnpackDelta(CSnapshot::EmptySnapshot(), &To, nullptr, 0), 0);
	}

	// 头部不完整
	{
		std::vector<int32_t> vTruncated = {0};
		EXPECT_LT(Delta.UnpackDelta(CSnapshot::EmptySnapshot(), &To, vTruncated.data(), (int)vTruncated.size() * sizeof(int32_t)), 0);
	}

	// 删除项数量超出剩余数据（官方溢出修复针对的形态）
	{
		std::vector<int32_t> vHugeDeleted = {std::numeric_limits<int32_t>::max(), 0, 0};
		EXPECT_LT(Delta.UnpackDelta(CSnapshot::EmptySnapshot(), &To, vHugeDeleted.data(), (int)vHugeDeleted.size() * sizeof(int32_t)), 0);
	}

	// 更新项或临时项为负：循环会当成零次而静默成功，必须在进入循环前拒绝。
	{
		std::vector<int32_t> vNegativeUpdate = {0, -1, 0};
		EXPECT_LT(Delta.UnpackDelta(CSnapshot::EmptySnapshot(), &To, vNegativeUpdate.data(), (int)vNegativeUpdate.size() * sizeof(int32_t)), 0);
		std::vector<int32_t> vNegativeTemp = {0, 0, -1};
		EXPECT_LT(Delta.UnpackDelta(CSnapshot::EmptySnapshot(), &To, vNegativeTemp.data(), (int)vNegativeTemp.size() * sizeof(int32_t)), 0);
	}
}

TEST(SnapshotDelta, RepeatedUpdatesUseTheFirstOriginalAndFirstOutputSlot)
{
	CSnapshotBuilder Builder;
	Builder.Init();
	const int First = 100, Second = 900, Removed = 30, Other = 300, FullKey = 11;
	ASSERT_TRUE(Builder.NewItem(1, 7, &First, sizeof(First)));
	ASSERT_TRUE(Builder.NewItem(1, 7, &Second, sizeof(Second)));
	ASSERT_TRUE(Builder.NewItem(1, 3, &Removed, sizeof(Removed)));
	ASSERT_TRUE(Builder.NewItem(1, 3, &Other, sizeof(Other)));
	ASSERT_TRUE(Builder.NewItem(0xffff, 0xffff, &FullKey, sizeof(FullKey)));
	CSnapshotBuffer From;
	ASSERT_GT(Builder.Finish(&From), 0);

	// 1 号类型使用固定长度。删除的键仍以旧首项为基准，新键的后一次写入直接覆盖。
	const int aDelta[] = {
		1, 10, 0, (1 << 16) | 3,
		1, 7, 1,
		1, 3, 2,
		1, 9, 400,
		0xffff, 0xffff, 1, 1,
		1, 7, 3,
		1, 3, 0,
		1, 9, 500,
		0xffff, 0xffff, 1, 0,
		0, 0, 0,
		0, 0, 0};
	CSnapshotDelta Delta;
	Delta.SetStaticsize(1, sizeof(int));
	CSnapshotBuffer Output;
	const int Size = Delta.UnpackDelta(From.AsSnapshot(), &Output, aDelta, sizeof(aDelta));
	ASSERT_GT(Size, 0);
	ASSERT_TRUE(Output.AsSnapshot()->IsValid(Size));

	Builder.Init();
	const int Updated = 103, Added = 500;
	ASSERT_TRUE(Builder.NewItem(1, 7, &Updated, sizeof(Updated)));
	ASSERT_TRUE(Builder.NewItem(1, 7, &Second, sizeof(Second)));
	ASSERT_TRUE(Builder.NewItem(0xffff, 0xffff, &FullKey, sizeof(FullKey)));
	ASSERT_TRUE(Builder.NewItem(1, 3, &Removed, sizeof(Removed)));
	ASSERT_TRUE(Builder.NewItem(1, 9, &Added, sizeof(Added)));
	ASSERT_NE(Builder.NewItemRaw(0, 0, 0), nullptr);
	CSnapshotBuffer Expected;
	ASSERT_EQ(Builder.Finish(&Expected), Size);
	EXPECT_EQ(mem_comp(Output.m_aData, Expected.m_aData, Size), 0);
	EXPECT_EQ(Delta.GetDataUpdates(1), 6u);
	// 三个单字节差值、两次完整整数写入和一个零差值。
	EXPECT_EQ(Delta.GetDataRate(1), 3u * 8 + 2u * 32 + 1u);
	EXPECT_EQ(Delta.GetDataUpdates(0xffff), 2u);
	EXPECT_EQ(Delta.GetDataRate(0xffff), 8u + 1u);
	EXPECT_EQ(Delta.GetDataUpdates(0), 2u);
	EXPECT_EQ(Delta.GetDataRate(0), 0u);
}

TEST(SnapshotDelta, EmptySourceReusesOneFullWidthKeyAcrossBatchSizes)
{
	CSnapshotBuffer Output;
	for(const int Count : {0, 1, 7, 8, 32})
	{
		SCOPED_TRACE(Count);
		std::vector<int> vDelta = {0, Count, 0};
		for(int i = 1; i <= Count; ++i)
			vDelta.insert(vDelta.end(), {0xffff, 0xffff, 1, i});
		CSnapshotDelta Delta;
		const int Size = Delta.UnpackDelta(CSnapshot::EmptySnapshot(), &Output, vDelta.data(), (int)(vDelta.size() * sizeof(int)));
		ASSERT_GT(Size, 0);
		ASSERT_TRUE(Output.AsSnapshot()->IsValid(Size));
		ASSERT_EQ(Output.AsSnapshot()->NumItems(), Count ? 1 : 0);
		if(Count)
		{
			ASSERT_EQ(Output.AsSnapshot()->GetItemSize(0), (int)sizeof(int));
			const auto *pItem = Output.AsSnapshot()->GetItem(0);
			EXPECT_EQ(pItem->Key(), -1);
			EXPECT_EQ(pItem->Data()[0], Count);
		}
		EXPECT_EQ(Delta.GetDataUpdates(0xffff), (unsigned)Count);
		EXPECT_EQ(Delta.GetDataRate(0xffff), Count * 32u);
	}
}

TEST(SnapshotDelta, FullCollisionChainKeepsFirstAndLastItemsAndRejectsOverflow)
{
	CSnapshotBuilder Builder;
	Builder.Init();
	std::vector<int> vDelta = {0, CSnapshot::MAX_ITEMS + 1, 0};
	// 类型和编号都以 1024 为步长，所有键落在同一条链，且彼此不同。
	for(int i = 0; i < CSnapshot::MAX_ITEMS; ++i)
	{
		const int Type = 65 + i / 32 * 1024;
		const int Id = 17 + i % 32 * 1024;
		const int Value = 100 + i;
		ASSERT_TRUE(Builder.NewItem(Type, Id, &Value, sizeof(Value)));
		vDelta.insert(vDelta.end(), {Type, Id, 1, 1});
	}
	CSnapshotBuffer From, Output;
	const int Size = Builder.Finish(&From);
	ASSERT_GT(Size, 0);
	vDelta.insert(vDelta.end(), {65, 17, 1, 2});
	const CSnapshot *apSources[] = {CSnapshot::EmptySnapshot(), From.AsSnapshot()};
	for(const auto *pSource : apSources)
	{
		CSnapshotDelta Delta;
		ASSERT_EQ(Delta.UnpackDelta(pSource, &Output, vDelta.data(), (int)(vDelta.size() * sizeof(int))), Size);
		ASSERT_TRUE(Output.AsSnapshot()->IsValid(Size));
		ASSERT_EQ(Output.AsSnapshot()->NumItems(), CSnapshot::MAX_ITEMS);
		for(int i = 0; i < CSnapshot::MAX_ITEMS; ++i)
		{
			ASSERT_EQ(Output.AsSnapshot()->GetItemSize(i), (int)sizeof(int));
			const auto *pItem = Output.AsSnapshot()->GetItem(i);
			EXPECT_EQ(pItem->Key(), From.AsSnapshot()->GetItem(i)->Key());
			const int Base = pSource->NumItems() ? 100 + i : 0;
			EXPECT_EQ(pItem->Data()[0], Base + (i == 0 ? 2 : 1));
		}
	}
	++vDelta[1];
	vDelta.insert(vDelta.end(), {65, 17 + 32 * 1024, 1, 7});
	CSnapshotDelta Delta;
	EXPECT_EQ(Delta.UnpackDelta(From.AsSnapshot(), &Output, vDelta.data(), (int)(vDelta.size() * sizeof(int))), -302);
	EXPECT_EQ(Delta.GetDataUpdates(65), 33u);
}

TEST(SnapshotDelta, SizeErrorsPreserveOutputAndCountOnlyCompletedUpdates)
{
	CSnapshotBuilder Builder;
	Builder.Init();
	const int Value = 10;
	ASSERT_TRUE(Builder.NewItem(2, 5, &Value, sizeof(Value)));
	CSnapshotBuffer From, Output;
	const int Size = Builder.Finish(&From);
	ASSERT_GT(Size, 0);
	for(const int Deleted : {0, 1})
	{
		std::vector<int> vDelta = {Deleted, 8, 0};
		if(Deleted)
			vDelta.push_back((2 << 16) | 5);
		for(int i = 0; i < 7; ++i)
			vDelta.insert(vDelta.end(), {5, 9, 1, i});
		vDelta.insert(vDelta.end(), {2, 5, 2, 1, 2});
		CSnapshotDelta Delta;
		mem_copy(Output.m_aData, From.m_aData, Size);
		EXPECT_EQ(Delta.UnpackDelta(From.AsSnapshot(), &Output, vDelta.data(), (int)(vDelta.size() * sizeof(int))), Deleted ? -207 : -206);
		EXPECT_EQ(mem_comp(Output.m_aData, From.m_aData, Size), 0);
		EXPECT_EQ(Delta.GetDataUpdates(5), 7u);
		EXPECT_EQ(Delta.GetDataRate(5), 7u * 32);
		EXPECT_EQ(Delta.GetDataUpdates(2), 0u);
		EXPECT_EQ(Delta.GetDataRate(2), 0u);
	}
}

TEST(SnapshotDelta, CreateRejectsSizeChangeForExistingKey)
{
	CSnapshotBuilder Builder;
	CSnapshotBuffer Small{};
	CSnapshotBuffer Large{};
	const int SmallData = 7;
	const int aLargeData[] = {7, 9};
	constexpr int TYPE = 1;
	constexpr int ID = 0;

	Builder.Init();
	ASSERT_TRUE(Builder.NewItem(TYPE, ID, &SmallData, sizeof(SmallData)));
	Builder.Finish(&Small);
	Builder.Init();
	ASSERT_TRUE(Builder.NewItem(TYPE, ID, aLargeData, sizeof(aLargeData)));
	const int LargeSize = Builder.Finish(&Large);

	CSnapshotDelta Delta;
	EXPECT_EQ(Delta.GetDataRate(TYPE), 0u);
	EXPECT_EQ(Delta.GetDataUpdates(TYPE), 0u);
	int aDeltaData[16];
	EXPECT_EQ(Delta.CreateDelta(Small.AsSnapshot(), Large.AsSnapshot(), aDeltaData, sizeof(aDeltaData)), -1);
	EXPECT_EQ(Delta.CreateDelta(Large.AsSnapshot(), Small.AsSnapshot(), aDeltaData, sizeof(aDeltaData)), -1);

	const int DeltaSize = Delta.CreateDelta(CSnapshot::EmptySnapshot(), Large.AsSnapshot(), aDeltaData, sizeof(aDeltaData));
	ASSERT_GT(DeltaSize, 0);
	CSnapshotBuffer Reconstructed;
	ASSERT_EQ(Delta.UnpackDelta(CSnapshot::EmptySnapshot(), &Reconstructed, aDeltaData, DeltaSize), LargeSize);
	EXPECT_EQ(mem_comp(Reconstructed.m_aData, Large.m_aData, LargeSize), 0);
	const CSnapshotDelta Copy(Delta);
	EXPECT_EQ(Copy.GetDataUpdates(TYPE), 1u);
	EXPECT_EQ(Copy.GetDataRate(TYPE), sizeof(aLargeData) * 8);
}

TEST(SnapshotDelta, CreateRejectsTooSmallOutput)
{
	// 目标容量连 delta 头部（三个 int）都放不下时，必须在写入前失败。
	CSnapshotDelta Delta;
	char aBuffer[sizeof(int32_t)];
	EXPECT_EQ(Delta.CreateDelta(CSnapshot::EmptySnapshot(), CSnapshot::EmptySnapshot(), aBuffer, sizeof(aBuffer)), -1);
}

TEST(Snapshot, StorageGet)
{
	CSnapshotStorage Storage;
	const char aData[8] = {};
	Storage.Add(10, 1000, 1, aData, 0, nullptr);
	Storage.Add(20, 2000, 2, aData, 0, nullptr);
	Storage.Add(30, 3000, 3, aData, 0, nullptr);
	Storage.Add(40, 4000, 4, aData, 0, nullptr);

	int64_t Tagtime = -1;
	EXPECT_EQ(Storage.Get(40, &Tagtime, nullptr, nullptr), 4);
	EXPECT_EQ(Tagtime, 4000);
	EXPECT_EQ(Storage.Get(10, &Tagtime, nullptr, nullptr), 1);
	EXPECT_EQ(Tagtime, 1000);
	EXPECT_EQ(Storage.Get(30, &Tagtime, nullptr, nullptr), 3);
	EXPECT_EQ(Tagtime, 3000);
	EXPECT_EQ(Storage.Get(50, nullptr, nullptr, nullptr), -1);
	EXPECT_EQ(Storage.Get(5, nullptr, nullptr, nullptr), -1);
	EXPECT_EQ(Storage.Get(25, nullptr, nullptr, nullptr), -1);
}

TEST(Snapshot, StorageOwnsOriginalAndAlternateSnapshots)
{
	CSnapshotStorage Storage;
	CSnapshotBuilder Builder;
	CSnapshotBuffer Original;
	CSnapshotBuffer Alternate;
	CNetObj_Flag Flag{};

	Builder.Init();
	Flag.m_X = 7;
	ASSERT_TRUE(Builder.NewItem(NETOBJTYPE_FLAG, 0, &Flag, sizeof(Flag)));
	const int OriginalSize = Builder.Finish(&Original);

	Builder.Init();
	Flag.m_X = 13;
	ASSERT_TRUE(Builder.NewItem(NETOBJTYPE_FLAG, 0, &Flag, sizeof(Flag)));
	const int AlternateSize = Builder.Finish(&Alternate);

	Storage.Add(10, 1000, OriginalSize, Original.AsSnapshot(), AlternateSize, Alternate.AsSnapshot());
	mem_zero(Original.m_aData, OriginalSize);
	mem_zero(Alternate.m_aData, AlternateSize);

	const CSnapshot *pOriginal = nullptr;
	const CSnapshot *pAlternate = nullptr;
	ASSERT_EQ(Storage.Get(10, nullptr, &pOriginal, &pAlternate), OriginalSize);
	ASSERT_NE(pOriginal, nullptr);
	ASSERT_NE(pAlternate, nullptr);
	ASSERT_TRUE(pOriginal->IsValid(OriginalSize));
	ASSERT_TRUE(pAlternate->IsValid(AlternateSize));
	EXPECT_EQ(pOriginal->Crc(), 7u);
	EXPECT_EQ(pAlternate->Crc(), 13u);
}
