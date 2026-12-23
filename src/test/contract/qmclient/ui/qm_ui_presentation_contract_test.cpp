#include <gtest/gtest.h>
#include <test/support/qmclient_source_contract_test.h>

#include <string>

TEST(QmUiPresentationSource, OverlaysUsePresentationState)
{
	const std::string ResolveSource = ReadTestSourceFile("src/game/client/QmUi/QmAnimResolve.cpp");
	const std::string IslandNoticeSource = ReadTestSourceFile("src/game/client/QmUi/QmIslandNotice.h");

	EXPECT_NE(ResolveSource.find("ResolveUiPresentationStateValue"), std::string::npos);
	EXPECT_NE(ResolveSource.find("SetUiPresentationStateValue"), std::string::npos);
	EXPECT_NE(IslandNoticeSource.find("ResolveUiPresentationStateValue"), std::string::npos);
	EXPECT_EQ(IslandNoticeSource.find("->SetValue("), std::string::npos);
}
