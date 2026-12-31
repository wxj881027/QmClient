#include <base/mem.h>

#include <engine/shared/compression.h>
#include <engine/shared/snapshot.h>
#include <engine/shared/uuid_manager.h>

#include <generated/protocol.h>

#include <gtest/gtest.h>

#include <iterator>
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

TEST(Snapshot, ValidationPublishesChecksumOnlyAfterTheLastBoundaryIsValid)
{
	CSnapshotBuffer Buffer;
	// 三项，头部有旧格式保留的空隙。第二项没有负载，第一项的校验值会发生无符号绕回。
	const int aWords[] = {
		8 * static_cast<int>(sizeof(int)), 3,
		4, 16, 20,
		12345, 15, -1, 4, 16, 17, 5, 8};
	mem_copy(Buffer.m_aData, aWords, sizeof(aWords));
	unsigned Crc = 111;
	const auto *pSnapshot = Buffer.AsSnapshot();
	ASSERT_TRUE(pSnapshot->IsValid(sizeof(aWords), &Crc));
	EXPECT_EQ(Crc, 16u);
	EXPECT_EQ(Crc, pSnapshot->Crc());

	auto *pWords = reinterpret_cast<int *>(Buffer.m_aData);
	for(int Invalid : {-1, 12, 16, 19, 32, std::numeric_limits<int>::max()})
	{
		pWords[4] = Invalid;
		Crc = 111;
		EXPECT_FALSE(pSnapshot->IsValid(sizeof(aWords), &Crc));
		EXPECT_EQ(Crc, 111u);
	}
	EXPECT_TRUE(CSnapshot::EmptySnapshot()->IsValid(sizeof(CSnapshot), &Crc));
	EXPECT_EQ(Crc, 0u);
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

TEST(SnapshotDelta, FullObjectTablePreservesSurvivorOrderAndAppendsNewObjects)
{
	CSnapshotBuilder Builder;
	CSnapshotBuffer From;
	CSnapshotBuffer To;
	CSnapshotDeltaBuffer Changes;
	CSnapshotDelta Delta;
	Delta.SetStaticsize(1, sizeof(int));

	Builder.Init();
	for(int i = 0; i < CSnapshot::MAX_ITEMS; ++i)
		ASSERT_TRUE(Builder.NewItem(1, i, &i, sizeof(i)));
	Builder.Finish(&From);

	Builder.Init();
	for(int i = 0; i < CSnapshot::MAX_ITEMS; ++i)
	{
		if(i % 3 != 0)
		{
			const int Value = i % 2 ? -i : i;
			ASSERT_TRUE(Builder.NewItem(1, i, &Value, sizeof(Value)));
		}
	}
	for(int i = 0; i < CSnapshot::MAX_ITEMS; i += 3)
		ASSERT_TRUE(Builder.NewItem(0xffff, i, &i, sizeof(i)));
	const int Size = Builder.Finish(&To);

	const int Bytes = Delta.CreateDelta(From.AsSnapshot(), To.AsSnapshot(), Changes.Data());
	ASSERT_GT(Bytes, 0);
	CSnapshotBuffer Result;
	ASSERT_EQ(Delta.UnpackDelta(From.AsSnapshot(), &Result, Changes.Data(), Bytes), Size);
	ASSERT_TRUE(Result.AsSnapshot()->IsValid(Size));
	EXPECT_EQ(mem_comp(To.m_aData, Result.m_aData, Size), 0);
}

TEST(SnapshotDelta, RepeatedKeysKeepFirstOriginalAndLastDifference)
{
	CSnapshotBuilder Builder;
	CSnapshotBuffer From;
	Builder.Init();
	const int First = 10;
	const int Second = 20;
	ASSERT_TRUE(Builder.NewItem(1, 3, &First, sizeof(First)));
	ASSERT_TRUE(Builder.NewItem(1, 5, &First, sizeof(First)));
	ASSERT_TRUE(Builder.NewItem(1, 5, &Second, sizeof(Second)));
	ASSERT_TRUE(Builder.NewItem(1, 3, &Second, sizeof(Second)));
	Builder.Finish(&From);

	const int Key = (1 << 16) | 3;
	const int aDelta[] = {
		2, 4, 0, Key, Key,
		1, 5, 1, 7,
		1, 3, 1, -4,
		1, 5, 1, 9,
		1, 3, 1, 0};
	CSnapshotDelta Delta;
	const int Size = Delta.UnpackDelta(From.AsSnapshot(), &From, aDelta, sizeof(aDelta));
	ASSERT_GT(Size, 0);
	const auto *pResult = From.AsSnapshot();
	ASSERT_TRUE(pResult->IsValid(Size));
	ASSERT_EQ(pResult->NumItems(), 3);
	EXPECT_EQ(pResult->GetItem(0)->Id(), 5);
	EXPECT_EQ(pResult->GetItem(0)->Data()[0], 19);
	EXPECT_EQ(pResult->GetItem(1)->Id(), 5);
	EXPECT_EQ(pResult->GetItem(1)->Data()[0], 20);
	EXPECT_EQ(pResult->GetItem(2)->Id(), 3);
	EXPECT_EQ(pResult->GetItem(2)->Data()[0], 10);
	EXPECT_EQ(Delta.GetDataUpdates(1), 4u);
	EXPECT_EQ(Delta.GetDataRate(1), 25u);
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

TEST(SnapshotDelta, FullTableAcceptsRepeatedKeyButRejectsNewEntry)
{
	CSnapshotBuilder Builder;
	Builder.Init();
	std::vector<int> vDelta = {0, CSnapshot::MAX_ITEMS + 1, 0};
	// 类型和编号的低位相同，仍需区分完整键。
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
	mem_copy(Output.m_aData, From.m_aData, Size);
	++vDelta[1];
	vDelta.insert(vDelta.end(), {65, 17 + 32 * 1024, 1, 7});
	CSnapshotDelta Delta;
	EXPECT_EQ(Delta.UnpackDelta(From.AsSnapshot(), &Output, vDelta.data(), (int)(vDelta.size() * sizeof(int))), -302);
	EXPECT_EQ(mem_comp(Output.m_aData, From.m_aData, Size), 0);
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

TEST(SnapshotDelta, DifferenceStatisticsMatchWireEncodingAtByteBoundaries)
{
	const int aValues[] = {
		0, -1, 63, -64, 64, -65, 8191, -8192, 8192, -8193,
		(1 << 20) - 1, 1 << 20, -(1 << 27), 1 << 27,
		std::numeric_limits<int>::min(), std::numeric_limits<int>::max()};
	const int aZero[std::size(aValues)] = {};
	CSnapshotBuilder Builder;
	CSnapshotBuffer From;
	CSnapshotBuffer To;
	Builder.Init();
	ASSERT_TRUE(Builder.NewItem(3, 7, aZero, sizeof(aZero)));
	Builder.Finish(&From);
	Builder.Init();
	ASSERT_TRUE(Builder.NewItem(3, 7, aValues, sizeof(aValues)));
	const int Size = Builder.Finish(&To);

	CSnapshotDelta Delta;
	int aDelta[64];
	const int Bytes = Delta.CreateDelta(From.AsSnapshot(), To.AsSnapshot(), aDelta, sizeof(aDelta));
	ASSERT_GT(Bytes, 0);
	CSnapshotBuffer Result;
	ASSERT_EQ(Delta.UnpackDelta(From.AsSnapshot(), &Result, aDelta, Bytes), Size);
	EXPECT_EQ(mem_comp(To.m_aData, Result.m_aData, Size), 0);

	uint64_t ExpectedBits = 0;
	for(const int Value : aValues)
	{
		unsigned char aBytes[CVariableInt::MAX_BYTES_PACKED];
		const auto *pEnd = CVariableInt::Pack(aBytes, Value, sizeof(aBytes));
		ASSERT_NE(pEnd, nullptr);
		ExpectedBits += Value ? (pEnd - aBytes) * 8 : 1;
	}
	EXPECT_EQ(Delta.GetDataRate(3), ExpectedBits);
}

TEST(SnapshotDelta, LateInvalidUpdateLeavesDestinationAndNextDecodeIntact)
{
	CSnapshotDelta Delta;
	CSnapshotBuilder Builder;
	CSnapshotBuffer From;
	CSnapshotBuffer Result;
	const int Value = 73;
	Builder.Init();
	ASSERT_TRUE(Builder.NewItem(1, 1, &Value, sizeof(Value)));
	const int Size = Builder.Finish(&From);
	mem_copy(Result.m_aData, From.m_aData, Size);
	const int aInvalid[] = {0, 2, 0, 1, 1, 1, -7, 1, 1, 2, 1, 2};
	EXPECT_LT(Delta.UnpackDelta(From.AsSnapshot(), &Result, aInvalid, sizeof(aInvalid)), 0);
	EXPECT_EQ(mem_comp(From.m_aData, Result.m_aData, Size), 0);

	const int aUpdate[] = {0, 1, 0, 1, 1, 1, 2};
	ASSERT_EQ(Delta.UnpackDelta(From.AsSnapshot(), &Result, aUpdate, sizeof(aUpdate)), Size);
	EXPECT_EQ(Result.AsSnapshot()->GetItem(0)->Data()[0], 75);
	ASSERT_EQ(Delta.UnpackDelta(From.AsSnapshot(), &Result, Delta.EmptyDelta(), 3 * sizeof(int)), Size);
	EXPECT_EQ(mem_comp(From.m_aData, Result.m_aData, Size), 0);
}

TEST(SnapshotDelta, TrafficAccountingKeepsSparseTypesAndIndependentCopies)
{
	CSnapshotDelta Delta;
	CSnapshotBuffer Result;
	const int aChanges[] = {0, 3, 0, 3, 1, 1, 7, 0x7fff, 8, 2, 8, 9, 0xffff, 7, 1, -2};
	ASSERT_GT(Delta.UnpackDelta(CSnapshot::EmptySnapshot(), &Result, aChanges, sizeof(aChanges)), 0);
	const CSnapshotDelta Saved(Delta);
	EXPECT_EQ(Saved.GetDataRate(3), 32u);
	EXPECT_EQ(Saved.GetDataRate(0x7fff), 64u);
	EXPECT_EQ(Saved.GetDataUpdates(0xffff), 1u);
	EXPECT_EQ(Saved.GetDataUpdates(0x7ffe), 0u);
	EXPECT_EQ(Saved.GetDataRate(0x7000), 0u);

	ASSERT_GT(Delta.UnpackDelta(CSnapshot::EmptySnapshot(), &Result, aChanges, sizeof(aChanges)), 0);
	EXPECT_EQ(Delta.GetDataRate(0x7fff), 128u);
	EXPECT_EQ(Delta.GetDataUpdates(0xffff), 2u);
	EXPECT_EQ(Saved.GetDataRate(0x7fff), 64u);
	EXPECT_EQ(Saved.GetDataUpdates(0xffff), 1u);
}

TEST(SnapshotDelta, InPlaceDeltaInputSurvivesWritingTheResultHeader)
{
	CSnapshotDelta Delta;
	CSnapshotBuffer Buffer;
	const int aDelta[] = {0, 2, 0, 4, 13, 1, 25, 4, 19, 1, 30};
	mem_copy(Buffer.m_aData, aDelta, sizeof(aDelta));
	const int Size = Delta.UnpackDelta(CSnapshot::EmptySnapshot(), &Buffer, Buffer.m_aData, sizeof(aDelta));
	ASSERT_GT(Size, 0);
	ASSERT_TRUE(Buffer.AsSnapshot()->IsValid(Size));
	ASSERT_EQ(Buffer.AsSnapshot()->NumItems(), 2);
	EXPECT_EQ(Buffer.AsSnapshot()->GetItem(0)->Data()[0], 25);
	EXPECT_EQ(Buffer.AsSnapshot()->GetItem(1)->Data()[0], 30);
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

TEST(Snapshot, StorageKeepsOlderReferencesUntilTheirTickIsPurged)
{
	CSnapshotStorage Storage;
	const int aTicks[] = {10, 74, 202, 266};
	for(const int Tick : aTicks)
		Storage.Add(Tick, 10 * Tick, sizeof(Tick), &Tick, 0, nullptr);
	const auto *pSecond = Storage.m_pFirst->m_pNext;
	for(const int Tick : aTicks)
	{
		int64_t Tag = 0;
		ASSERT_EQ(Storage.Get(Tick, &Tag, nullptr, nullptr), sizeof(Tick));
		EXPECT_EQ(Tag, 10 * Tick);
	}
	EXPECT_EQ(Storage.Get(138, nullptr, nullptr, nullptr), -1);
	Storage.PurgeUntil(74);
	EXPECT_EQ(Storage.Get(10, nullptr, nullptr, nullptr), -1);
	ASSERT_EQ(Storage.m_pFirst, pSecond);
	EXPECT_EQ(pSecond->m_pPrev, nullptr);
	const int Next = 330;
	Storage.Add(Next, 10 * Next, sizeof(Next), &Next, 0, nullptr);
	const CSnapshot *pRaw = nullptr;
	ASSERT_EQ(Storage.Get(74, nullptr, &pRaw, nullptr), sizeof(int));
	EXPECT_EQ(pRaw, pSecond->m_pSnap);
	EXPECT_EQ(mem_comp(pRaw, &aTicks[1], sizeof(int)), 0);
	EXPECT_EQ(Storage.Get(266, nullptr, nullptr, nullptr), sizeof(int));

	Storage.Init();
	EXPECT_EQ(Storage.m_pFirst, nullptr);
	EXPECT_EQ(Storage.m_pLast, nullptr);
	EXPECT_EQ(Storage.Get(Next, nullptr, nullptr, nullptr), -1);
	Storage.Add(10, 1, sizeof(Next), &Next, 0, nullptr);
	EXPECT_EQ(Storage.Get(10, nullptr, nullptr, nullptr), sizeof(int));
}

TEST(Snapshot, AlternateStorageIsAlignedAndDoesNotSurviveReuse)
{
	CSnapshotStorage Storage;
	const unsigned char aOdd[] = {1, 2, 3};
	Storage.Add(3, 30, sizeof(aOdd), aOdd, sizeof(CSnapshot), CSnapshot::EmptySnapshot());
	const CSnapshot *pAlt = nullptr;
	ASSERT_EQ(Storage.Get(3, nullptr, nullptr, &pAlt), sizeof(aOdd));
	ASSERT_NE(pAlt, nullptr);
	EXPECT_EQ(reinterpret_cast<uintptr_t>(pAlt) % alignof(CSnapshot), 0u);
	EXPECT_TRUE(pAlt->IsValid(sizeof(CSnapshot)));

	Storage.PurgeUntil(4);
	EXPECT_EQ(Storage.m_pFirst, nullptr);
	EXPECT_EQ(Storage.m_pLast, nullptr);
	Storage.Add(4, 40, sizeof(CSnapshot), CSnapshot::EmptySnapshot(), 0, nullptr);
	ASSERT_EQ(Storage.Get(4, nullptr, nullptr, &pAlt), sizeof(CSnapshot));
	EXPECT_EQ(pAlt, nullptr);
	EXPECT_EQ(Storage.Get(3, nullptr, nullptr, nullptr), -1);
}

TEST(Snapshot, SparseHistoryRestoresOlderMatchingTicksAndKeepsLinksValid)
{
	CSnapshotStorage Storage;
	for(int Tick : {2, 3, 4, 66, 67, 130, 196})
		Storage.Add(Tick, Tick, sizeof(Tick), &Tick, 0, nullptr);
	const int aKeep[] = {2, 4};
	Storage.PurgeUntilExcept(150, aKeep);
	EXPECT_EQ(Storage.Get(2, nullptr, nullptr, nullptr), sizeof(int));
	EXPECT_EQ(Storage.Get(3, nullptr, nullptr, nullptr), -1);
	EXPECT_EQ(Storage.Get(4, nullptr, nullptr, nullptr), sizeof(int));
	EXPECT_EQ(Storage.Get(66, nullptr, nullptr, nullptr), -1);
	EXPECT_EQ(Storage.Get(130, nullptr, nullptr, nullptr), -1);
	ASSERT_NE(Storage.m_pFirst, nullptr);
	ASSERT_NE(Storage.m_pLast, nullptr);
	ASSERT_NE(Storage.m_pFirst->m_pNext, nullptr);
	EXPECT_EQ(Storage.m_pFirst->m_Tick, 2);
	EXPECT_EQ(Storage.m_pFirst->m_pNext->m_Tick, 4);
	EXPECT_EQ(Storage.m_pFirst->m_pNext, Storage.m_pLast->m_pPrev);
	EXPECT_EQ(Storage.m_pLast->m_Tick, 196);
	Storage.PurgeUntil(197);
	EXPECT_EQ(Storage.m_pFirst, nullptr);
	EXPECT_EQ(Storage.m_pLast, nullptr);
}

TEST(Snapshot, MissingAlternatePayloadDoesNotPublishAnIncompleteEntry)
{
	CSnapshotStorage Storage;
	Storage.Add(5, 50, sizeof(CSnapshot), CSnapshot::EmptySnapshot(), 0, nullptr);
	const auto *pPrevious = Storage.m_pLast;
	ASSERT_NE(pPrevious, nullptr);
	Storage.Add(6, 60, sizeof(CSnapshot), CSnapshot::EmptySnapshot(), sizeof(CSnapshot), nullptr);
	EXPECT_EQ(Storage.m_pFirst, pPrevious);
	EXPECT_EQ(Storage.m_pLast, pPrevious);
	EXPECT_EQ(pPrevious->m_pNext, nullptr);
	EXPECT_EQ(Storage.Get(6, nullptr, nullptr, nullptr), -1);
	EXPECT_EQ(Storage.Get(5, nullptr, nullptr, nullptr), sizeof(CSnapshot));
}
