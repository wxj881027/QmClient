#include <engine/client/input_tsf_sink.h>
#include <engine/shared/qm_ime_policy.h>

#include <gtest/gtest.h>
#include <test/support/qm_tsf_test.h>

#include <limits>
#include <numeric>
#include <string>
#include <vector>

using qm_tsf_test::CreateCandidates;

TEST(QmTsfCandidates, UnequalLastPageAcceptsCompleteSFalsePageTable)
{
	const auto pElement = CreateCandidates();
	pElement->m_vStrings = {L"零", L"一", L"二", L"三", L"四", L"五", L"六"};
	pElement->m_vPageStarts = {0, 2, 5};
	pElement->m_CurrentPage = 2;
	pElement->m_Selection = 6;
	// 微软示例在页表缓冲区恰好够用时仍返回 S_FALSE。
	pElement->m_PageResult = S_FALSE;

	const auto &Result = QmReadTsfCandidates(pElement.Get()).m_Candidates;

	ASSERT_TRUE(Result.has_value());
	EXPECT_EQ(Result->m_vCandidates, (std::vector<std::string>{"五", "六"}));
	EXPECT_EQ(Result->m_SelectedIndex, 1);
	EXPECT_EQ(Result->m_PageStart, 5);
	EXPECT_EQ(Result->m_PageSize, 2);
	EXPECT_EQ(Result->m_PageIndex, 2);
	EXPECT_EQ(Result->m_PageCount, 3);
	EXPECT_EQ(Result->m_TotalCount, 7);
	EXPECT_EQ(pElement->m_StringCalls, 2);
}

TEST(QmTsfCandidates, NoSelectionIgnoresUndefinedOutputIndex)
{
	const auto pElement = CreateCandidates();
	pElement->m_SelectionResult = S_FALSE;
	pElement->m_Selection = std::numeric_limits<UINT>::max();

	const auto &Result = QmReadTsfCandidates(pElement.Get()).m_Candidates;

	ASSERT_TRUE(Result.has_value());
	EXPECT_EQ(Result->m_SelectedIndex, -1);
	EXPECT_EQ(Result->m_vCandidates, (std::vector<std::string>{"你", "好", "吗"}));
}

TEST(QmTsfCandidates, UnavailableSelectionKeepsTheCandidates)
{
	for(const HRESULT SelectionResult : {E_NOTIMPL, E_FAIL, S_OK})
	{
		SCOPED_TRACE(SelectionResult);
		const auto pElement = CreateCandidates();
		pElement->m_SelectionResult = SelectionResult;
		pElement->m_Selection = SelectionResult == S_OK ? std::numeric_limits<UINT>::max() : 1;

		const auto Read = QmReadTsfCandidates(pElement.Get());
		const auto &Result = Read.m_Candidates;

		ASSERT_TRUE(Result.has_value());
		EXPECT_EQ(Read.m_Degraded, SQmTsfCandidateRead::NO_SELECTION);
		EXPECT_EQ(Result->m_SelectedIndex, -1);
		EXPECT_EQ(Result->m_vCandidates, (std::vector<std::string>{"你", "好", "吗"}));
	}
}

TEST(QmTsfCandidates, PageIndexRejectingNullBufferCanReturnItsTableInOneProbe)
{
	for(const HRESULT NullResult : {E_POINTER, E_INVALIDARG})
	{
		SCOPED_TRACE(NullResult);
		const auto pElement = CreateCandidates();
		pElement->m_NullPageIndexResult = NullResult;
		pElement->m_vPageStarts = {0, 1};
		pElement->m_CurrentPage = 1;
		pElement->m_Selection = 2;

		const auto Read = QmReadTsfCandidates(pElement.Get());
		const auto &Result = Read.m_Candidates;

		ASSERT_TRUE(Result.has_value());
		EXPECT_EQ(Read.m_Degraded, SQmTsfCandidateRead::BUFFERED_PAGE_PROBE);
		EXPECT_EQ(Result->m_vCandidates, (std::vector<std::string>{"好", "吗"}));
		EXPECT_EQ(Result->m_SelectedIndex, 1);
		EXPECT_EQ(pElement->m_BufferedPageCalls, 1);
		EXPECT_EQ(pElement->m_FirstPageBufferSize, 64u);
	}
}

TEST(QmTsfCandidates, PageIndexProbeCanGrowToTheReportedPageCount)
{
	const auto pElement = CreateCandidates();
	pElement->m_NullPageIndexResult = E_POINTER;
	pElement->m_PageResult = S_FALSE;
	pElement->m_vStrings.resize(65, L"候选");
	pElement->m_vPageStarts.resize(66);
	std::iota(pElement->m_vPageStarts.begin(), pElement->m_vPageStarts.end(), 0u);
	pElement->m_CurrentPage = pElement->m_Selection = 64;

	const auto &Result = QmReadTsfCandidates(pElement.Get()).m_Candidates;

	ASSERT_TRUE(Result.has_value());
	EXPECT_EQ(Result->m_vCandidates, (std::vector<std::string>{"候选"}));
	EXPECT_EQ(Result->m_SelectedIndex, 0);
	EXPECT_EQ(Result->m_PageCount, 65);
	EXPECT_EQ(pElement->m_BufferedPageCalls, 2);
}

TEST(QmTsfCandidates, MissingPageTableSlicesTheWindowContainingTheSelection)
{
	for(const HRESULT PageResult : {E_NOTIMPL, E_FAIL, S_OK})
	{
		SCOPED_TRACE(PageResult);
		const auto pElement = CreateCandidates();
		pElement->m_PageResult = PageResult;
		if(PageResult == S_OK)
			pElement->m_vPageStarts.clear();
		pElement->m_vStrings.assign(35, L"其他候选");
		pElement->m_vStrings[32] = L"页首";
		pElement->m_vStrings[33] = L"选中";
		pElement->m_vStrings[34] = L"页尾";
		pElement->m_Selection = 33;

		const auto Read = QmReadTsfCandidates(pElement.Get());
		const auto &Result = Read.m_Candidates;

		ASSERT_TRUE(Result.has_value());
		EXPECT_EQ(Read.m_Degraded, SQmTsfCandidateRead::FIXED_PAGE);
		EXPECT_EQ(Result->m_vCandidates, (std::vector<std::string>{"页首", "选中", "页尾"}));
		EXPECT_EQ(Result->m_SelectedIndex, 1);
		EXPECT_EQ(Result->m_PageStart, 32);
		EXPECT_EQ(Result->m_PageSize, 3);
		EXPECT_EQ(Result->m_PageIndex, 2);
		EXPECT_EQ(Result->m_PageCount, 3);
		EXPECT_EQ(Result->m_TotalCount, 35);
		EXPECT_EQ(pElement->m_StringCalls, 3);
	}
}

TEST(QmTsfCandidates, MissingPageTableAndSelectionReadAtMostSixteenCandidates)
{
	const auto pElement = CreateCandidates();
	pElement->m_vStrings.resize(20, L"候选");
	pElement->m_vPageStarts.clear();
	pElement->m_SelectionResult = E_NOTIMPL;

	const auto &Result = QmReadTsfCandidates(pElement.Get()).m_Candidates;

	ASSERT_TRUE(Result.has_value());
	EXPECT_EQ(Result->m_vCandidates.size(), 16u);
	EXPECT_EQ(Result->m_SelectedIndex, -1);
	EXPECT_EQ(Result->m_PageStart, 0);
	EXPECT_EQ(Result->m_PageCount, 2);
	EXPECT_EQ(pElement->m_StringCalls, 16);
}

TEST(QmTsfCandidates, MissingCurrentPageUsesTheSelectionOrTheFirstPage)
{
	for(const HRESULT SelectionResult : {S_OK, S_FALSE})
	{
		SCOPED_TRACE(SelectionResult);
		const auto pElement = CreateCandidates();
		pElement->m_vPageStarts = {0, 1, 3};
		pElement->m_CurrentPageResult = E_NOTIMPL;
		pElement->m_CurrentPage = std::numeric_limits<UINT>::max();
		pElement->m_SelectionResult = SelectionResult;
		pElement->m_Selection = 2;

		const auto Read = QmReadTsfCandidates(pElement.Get());
		const auto &Result = Read.m_Candidates;

		ASSERT_TRUE(Result.has_value());
		EXPECT_EQ(Read.m_Degraded, SQmTsfCandidateRead::DERIVED_PAGE);
		if(SelectionResult == S_OK)
		{
			EXPECT_EQ(Result->m_vCandidates, (std::vector<std::string>{"好", "吗"}));
			EXPECT_EQ(Result->m_SelectedIndex, 1);
			EXPECT_EQ(Result->m_PageIndex, 1);
		}
		else
		{
			EXPECT_EQ(Result->m_vCandidates, (std::vector<std::string>{"你"}));
			EXPECT_EQ(Result->m_SelectedIndex, -1);
			EXPECT_EQ(Result->m_PageIndex, 0);
		}
		EXPECT_EQ(Result->m_PageCount, 2);
	}
}

TEST(QmTsfCandidates, CountSentinelDoesNotCreateAnEmptyLastPage)
{
	const auto pElement = CreateCandidates();
	pElement->m_vStrings = {L"甲", L"乙", L"丙", L"丁"};
	pElement->m_vPageStarts = {0, 2, 4};
	pElement->m_CurrentPage = 1;
	pElement->m_Selection = 3;

	const auto &Result = QmReadTsfCandidates(pElement.Get()).m_Candidates;

	ASSERT_TRUE(Result.has_value());
	EXPECT_EQ(Result->m_vCandidates, (std::vector<std::string>{"丙", "丁"}));
	EXPECT_EQ(Result->m_PageStart, 2);
	EXPECT_EQ(Result->m_PageSize, 2);
	EXPECT_EQ(Result->m_PageIndex, 1);
	EXPECT_EQ(Result->m_PageCount, 2);
	EXPECT_EQ(Result->m_SelectedIndex, 1);
}

TEST(QmTsfCandidates, EmptyListDoesNotReadUnavailablePageMetadata)
{
	const auto pElement = CreateCandidates();
	pElement->m_vStrings.clear();
	pElement->m_SelectionResult = E_FAIL;
	pElement->m_PageResult = E_FAIL;

	const auto &Result = QmReadTsfCandidates(pElement.Get()).m_Candidates;

	ASSERT_TRUE(Result.has_value());
	EXPECT_TRUE(Result->m_vCandidates.empty());
	EXPECT_EQ(Result->m_TotalCount, 0);
	EXPECT_EQ(Result->m_SelectedIndex, -1);
	EXPECT_EQ(pElement->m_MetadataCalls, 0);
	EXPECT_EQ(pElement->m_StringCalls, 0);
}

TEST(QmTsfCandidates, FailedStringDiscardsAlreadyReadCandidates)
{
	const auto pElement = CreateCandidates();
	pElement->m_FailedStringIndex = 1;

	const auto Read = QmReadTsfCandidates(pElement.Get());

	EXPECT_FALSE(Read.m_Candidates.has_value());
	EXPECT_EQ(Read.m_ReadHr, E_FAIL);
	EXPECT_EQ(Read.m_FailedIndex, 1u);
	EXPECT_EQ(pElement->m_StringCalls, 2);
}

TEST(QmTsfCandidates, InvalidPageStartsRejectTheSnapshot)
{
	const std::vector<std::vector<UINT>> vvInvalidPages{{1}, {0, 0}, {0, 4}};
	for(size_t i = 0; i < vvInvalidPages.size(); ++i)
	{
		SCOPED_TRACE(i);
		const auto pElement = CreateCandidates();
		pElement->m_vPageStarts = vvInvalidPages[i];

		EXPECT_FALSE(QmReadTsfCandidates(pElement.Get()).m_Candidates.has_value());
		EXPECT_EQ(pElement->m_StringCalls, 0);
	}
}

TEST(QmTsfCandidates, PageCountGrowthRejectsIncompletePageTable)
{
	const auto pElement = CreateCandidates();
	pElement->m_ExtraReturnedPages = 1;
	pElement->m_PageResult = S_FALSE;

	EXPECT_FALSE(QmReadTsfCandidates(pElement.Get()).m_Candidates.has_value());
	EXPECT_EQ(pElement->m_StringCalls, 0);
}

TEST(QmTsfCandidates, PageCountBeyondTheCandidateCountAndSentinelIsRejected)
{
	for(const HRESULT NullResult : {S_OK, E_POINTER})
	{
		SCOPED_TRACE(NullResult);
		const auto pElement = CreateCandidates();
		pElement->m_NullPageIndexResult = NullResult;
		pElement->m_vPageStarts = {0, 1, 2, 3, 4};

		EXPECT_FALSE(QmReadTsfCandidates(pElement.Get()).m_Candidates.has_value());
		EXPECT_EQ(pElement->m_StringCalls, 0);
	}
}

TEST(QmTsfCandidates, CurrentPageOutsidePageTableRejectsTheSnapshot)
{
	const auto pElement = CreateCandidates();
	pElement->m_CurrentPage = 1;

	EXPECT_FALSE(QmReadTsfCandidates(pElement.Get()).m_Candidates.has_value());
	EXPECT_EQ(pElement->m_StringCalls, 0);
}
