#include <engine/client/input_ring.h>

#include <gtest/gtest.h>

namespace
{
	struct SInputRecord
	{
		int m_Tick = -1;
		int m_aData[2] = {0, 0};
	};
}

// 输入环按发送序号写入，槽位与 tick 没有对应关系。
TEST(QmInputRing, FindsTheLatestRecordNotAfterTheRequestedTick)
{
	SInputRecord aRing[8];
	aRing[3] = {106, {106, 0}};
	aRing[5] = {112, {112, 0}};
	aRing[1] = {100, {100, 0}};

	const SInputRecord *pRecord = QmLatestInputRecord(aRing, 108);
	ASSERT_NE(pRecord, nullptr);
	EXPECT_EQ(pRecord->m_Tick, 106);
	EXPECT_EQ(pRecord->m_aData[0], 106);

	pRecord = QmLatestInputRecord(aRing, 200);
	ASSERT_NE(pRecord, nullptr);
	EXPECT_EQ(pRecord->m_Tick, 112);
}

// 回归：记录槽位不等于 tick % 容量时仍然能取到。按 tick 取模定位几乎总是落空，
// 快速练习因此拿不到跳跃/钩子输入，只能靠偶发命中的旧记录。
TEST(QmInputRing, FindsRecordsWhoseSlotDoesNotMatchTheirTick)
{
	SInputRecord aRing[8];
	aRing[2] = {207, {207, 0}};
	ASSERT_NE(207 % 8, 2);

	const SInputRecord *pRecord = QmLatestInputRecord(aRing, 207);
	ASSERT_NE(pRecord, nullptr);
	EXPECT_EQ(pRecord->m_Tick, 207);
}

TEST(QmInputRing, ReturnsNothingBeforeTheOldestRecordOrOnAnEmptyRing)
{
	SInputRecord aRing[8];
	aRing[4] = {300, {300, 0}};

	EXPECT_EQ(QmLatestInputRecord(aRing, 299), nullptr);

	SInputRecord aEmptyRing[8];
	EXPECT_EQ(QmLatestInputRecord(aEmptyRing, 1000), nullptr);
}

// 多 tick 追赶时同一记录会被连续消费：这是保持按键按住的正常语义，不是重复触发。
TEST(QmInputRing, KeepsReturningTheSameRecordForTicksBeyondIt)
{
	SInputRecord aRing[8];
	aRing[0] = {500, {500, 0}};

	for(int Tick = 500; Tick <= 505; Tick++)
	{
		const SInputRecord *pRecord = QmLatestInputRecord(aRing, Tick);
		ASSERT_NE(pRecord, nullptr) << "tick " << Tick;
		EXPECT_EQ(pRecord->m_Tick, 500) << "tick " << Tick;
	}
}

TEST(QmInputRing, RangeCarriesHeldInputsAcrossWrapAndSkipsFutureChanges)
{
	SInputRecord aRing[8];
	aRing[6] = {91, {1, 0}};
	aRing[7] = {98, {2, 0}};
	aRing[0] = {102, {3, 0}};
	aRing[1] = {105, {4, 0}};
	const int *apInputs[5];
	QmInputRange(aRing, 100, apInputs);
	EXPECT_EQ(apInputs[0], &aRing[7].m_aData[0]);
	EXPECT_EQ(apInputs[1], apInputs[0]);
	EXPECT_EQ(apInputs[2], &aRing[0].m_aData[0]);
	EXPECT_EQ(apInputs[4], apInputs[2]);
}

TEST(QmInputRing, RangeMatchesSingleLookupsForUnorderedAndDuplicateTicks)
{
	SInputRecord aRing[8];
	aRing[0] = {113, {1, 0}};
	aRing[1] = {100, {2, 0}};
	aRing[3] = {113, {3, 0}};
	aRing[4] = {101, {4, 0}};
	aRing[7] = {100, {5, 0}};
	const int *apInputs[50];
	for(const int Start : {95, 100, 101, 112, 113, 120})
	{
		QmInputRange(aRing, Start, apInputs);
		for(int Offset = 0; Offset < 50; ++Offset)
		{
			const auto *pRecord = QmLatestInputRecord(aRing, Start + Offset);
			EXPECT_EQ(apInputs[Offset], pRecord ? pRecord->m_aData : nullptr) << Start << " + " << Offset;
		}
	}
}

TEST(QmInputRing, ReusingRangeAfterSwitchAndResetDoesNotCarryOldInputs)
{
	SInputRecord aMain[4];
	SInputRecord aDummy[4];
	aMain[2] = {499, {1, 0}};
	aDummy[0] = {501, {2, 0}};
	const int *apInputs[3];
	QmInputRange(aMain, 500, apInputs);
	EXPECT_EQ(apInputs[2], &aMain[2].m_aData[0]);
	QmInputRange(aDummy, 500, apInputs);
	EXPECT_EQ(apInputs[0], nullptr);
	EXPECT_EQ(apInputs[1], &aDummy[0].m_aData[0]);
	aDummy[0].m_Tick = -1;
	QmInputRange(aDummy, 500, apInputs);
	for(const int *pInput : apInputs)
		EXPECT_EQ(pInput, nullptr);
	QmInputRange(aDummy, 500, {});
}
