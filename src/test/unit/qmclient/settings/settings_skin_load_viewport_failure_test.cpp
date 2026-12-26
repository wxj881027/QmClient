#include <game/client/components/settings_resource_jobs.h>

#include <gtest/gtest.h>
#include <test/support/prediction_allocation_failure.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

TEST(SettingsSkinLoadViewportFailure, OnlyChangedViewportsExchangeThePreviousNames)
{
	CSettingsSkinLoadViewport Viewport;
	Viewport.BeginFrame();
	const std::string LongName(40, 'a');
	ASSERT_TRUE(Viewport.Publish({LongName, "cat"}));
	std::vector<std::string> vNames{LongName, "cat"};
	Viewport.BeginFrame();
	bool Changed;
	bool Allocated;
	{
		CPredictionAllocationFailure Fault;
		Changed = Viewport.Publish(vNames);
		Allocated = Fault.Triggered();
	}
	EXPECT_FALSE(Allocated);
	EXPECT_FALSE(Changed);
	EXPECT_TRUE(Viewport.Contains(LongName));
	ASSERT_EQ(vNames.size(), 2u);
	vNames[0] = "new";
	EXPECT_FALSE(Viewport.Publish(vNames, true));
	EXPECT_EQ(vNames.front(), "new");
	ASSERT_TRUE(Viewport.Publish(vNames));
	EXPECT_EQ(vNames, (std::vector<std::string>{LongName, "cat"}));
	EXPECT_FALSE(Viewport.Contains(LongName));
	EXPECT_TRUE(Viewport.Contains("new"));
	EXPECT_TRUE(Viewport.Contains("cat"));
	vNames.clear();
	ASSERT_TRUE(Viewport.Publish(vNames));
	EXPECT_EQ(vNames, (std::vector<std::string>{"new", "cat"}));
	EXPECT_FALSE(Viewport.Contains("cat"));
}

TEST(SettingsSkinLoadViewportFailure, FailedReplacementPreservesTheCurrentFrameAndCanRetry)
{
	CSettingsSkinLoadViewport Viewport;
	Viewport.BeginFrame();
	Viewport.Publish({"cat", "default"});
	ASSERT_TRUE(Viewport.Contains("cat"));

	std::vector<std::string> vNewNames{"dog", "default"};
	bool Triggered;
	{
		CPredictionAllocationFailure Fault;
		Viewport.Publish(std::move(vNewNames));
		Triggered = Fault.Triggered();
	}
	EXPECT_TRUE(Triggered);
	EXPECT_TRUE(Viewport.Contains("cat"));
	EXPECT_TRUE(Viewport.Contains("default"));
	EXPECT_FALSE(Viewport.Contains("dog"));

	Viewport.Publish(std::move(vNewNames));
	EXPECT_FALSE(Viewport.Contains("cat"));
	EXPECT_TRUE(Viewport.Contains("default"));
	EXPECT_TRUE(Viewport.Contains("dog"));
}

TEST(SettingsSkinLoadViewportFailure, FailedReplacementDoesNotRepublishAnExpiredFrame)
{
	CSettingsSkinLoadViewport Viewport;
	Viewport.BeginFrame();
	Viewport.Publish({"cat"});
	ASSERT_TRUE(Viewport.Contains("cat"));

	Viewport.BeginFrame();
	std::vector<std::string> vNewNames{"dog"};
	bool Triggered;
	{
		CPredictionAllocationFailure Fault;
		Viewport.Publish(std::move(vNewNames));
		Triggered = Fault.Triggered();
	}
	EXPECT_TRUE(Triggered);
	EXPECT_FALSE(Viewport.Contains("cat"));
	EXPECT_FALSE(Viewport.Contains("dog"));

	Viewport.Publish({"dog"});
	EXPECT_TRUE(Viewport.Contains("dog"));
}

TEST(SettingsSkinLoadViewportFailure, FailedRankAllocationDefersRequestsUntilRetry)
{
	CSettingsSkinLoadViewport Viewport;
	Viewport.BeginFrame();
	Viewport.Publish({"current"});

	const std::vector<std::string> vRequests{"prefetch", "previous", "current"};
	std::vector<uint8_t> vRanks;
	std::vector<std::string_view> vVisited;
	vVisited.reserve(vRequests.size());
	const auto VisitBatch = [&] {
		SettingsVisitSkinLoadRequests(
			vRequests, vRanks,
			[](const std::string &Name) { return Name == "prefetch" ? ESettingsResourcePriority::PREFETCH : ESettingsResourcePriority::VISIBLE; },
			[&](const std::string &Name) { return Viewport.Contains(Name); },
			[&](const std::string &Name) { vVisited.emplace_back(Name); });
	};

	bool Triggered;
	{
		CPredictionAllocationFailure Fault;
		VisitBatch();
		Triggered = Fault.Triggered();
	}
	EXPECT_TRUE(Triggered);
	EXPECT_TRUE(vVisited.empty());

	VisitBatch();
	EXPECT_EQ(vVisited, (std::vector<std::string_view>{"current", "previous", "prefetch"}));

	vVisited.clear();
	Viewport.BeginFrame();
	{
		CPredictionAllocationFailure Fault;
		VisitBatch();
		Triggered = Fault.Triggered();
	}
	EXPECT_FALSE(Triggered);
	EXPECT_EQ(vVisited, (std::vector<std::string_view>{"previous", "current", "prefetch"}));
}
