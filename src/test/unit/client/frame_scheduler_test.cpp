#include <base/system.h>

#include <game/client/frame_scheduler.h>

#include <gtest/gtest.h>

#include <memory>

namespace
{
	class FrameScheduler : public ::testing::Test
	{
	protected:
		using EConsumer = EFrameSchedulerConsumer;
		using EMode = ESettingsAdaptiveBudgetMode;
		std::unique_ptr<IFrameScheduler> m_pScheduler{CreateFrameScheduler()};
		SSettingsAdaptiveBudgetInput m_Input;

		void SetUp() override
		{
			m_Input.m_TargetFrameMs = 8.0f;
			m_Input.m_FrameMsAverage = 3.0f;
			m_Input.m_FrameMsP95 = 4.0f;
			m_Input.m_BackgroundBacklog = 32;
		}
	};
}

TEST_F(FrameScheduler, RepeatedRequestsAdvanceOneHealthyFrameAndKeepEarlierBacklog)
{
	const auto Consumer = EConsumer::SettingsText;
	m_pScheduler->BeginFrame(0);
	const auto First = m_pScheduler->ComputeBudget(Consumer, m_Input);
	for(int i = 0; i < 5; ++i)
	{
		const auto Again = m_pScheduler->ComputeBudget(Consumer, m_Input);
		EXPECT_EQ(Again.m_TextContainerTokens, First.m_TextContainerTokens);
		EXPECT_EQ(Again.m_BackgroundTokens, First.m_BackgroundTokens);
	}
	auto Empty = m_Input;
	Empty.m_BackgroundBacklog = 0;
	m_pScheduler->ComputeBudget(Consumer, Empty);
	EXPECT_EQ(m_pScheduler->State(Consumer).m_HealthyFrames, 1);
	m_pScheduler->EndFrame();

	// 监控帧号可以复用，实际渲染入口决定新一轮采样。
	m_pScheduler->BeginFrame(0);
	const auto Next = m_pScheduler->ComputeBudget(Consumer, m_Input);
	EXPECT_GT(Next.m_TextContainerTokens, First.m_TextContainerTokens);
	EXPECT_EQ(Next.m_Reason, ESettingsAdaptiveBudgetReason::PROGRESS);
	EXPECT_EQ(m_pScheduler->State(Consumer).m_HealthyFrames, 0);
	m_pScheduler->EndFrame();
}

TEST_F(FrameScheduler, LatePressureReplacesGrowthAndOnlyShrinksOnce)
{
	const auto Consumer = EConsumer::IngameServerInfo;
	for(int Frame = 1; Frame <= 13; ++Frame)
	{
		m_pScheduler->BeginFrame(Frame);
		m_pScheduler->ComputeBudget(Consumer, m_Input);
		m_pScheduler->EndFrame();
	}
	const int Before = m_pScheduler->State(Consumer).m_TextPrebuildWindow;
	ASSERT_GT(Before, 4);
	m_pScheduler->BeginFrame(14);
	const auto Healthy = m_pScheduler->ComputeBudget(Consumer, m_Input);
	EXPECT_GT(Healthy.m_TextContainerTokens, Before);
	auto Pressure = m_Input;
	Pressure.m_GlyphUploadMsEwma = 4.0f;
	const auto Reduced = m_pScheduler->ComputeBudget(Consumer, Pressure);
	EXPECT_EQ(Reduced.m_Mode, EMode::FRAME_PRESSURE);
	EXPECT_EQ(Reduced.m_BackgroundTokens, 0);
	const int After = m_pScheduler->State(Consumer).m_TextPrebuildWindow;
	EXPECT_EQ(After, Before / 2);
	m_pScheduler->ComputeBudget(Consumer, Pressure);
	const auto Later = m_pScheduler->ComputeBudget(Consumer, m_Input);
	EXPECT_EQ(Later.m_Mode, EMode::FRAME_PRESSURE);
	EXPECT_EQ(m_pScheduler->State(Consumer).m_TextPrebuildWindow, After);
	EXPECT_EQ(m_pScheduler->LastOutput(Consumer).m_BackgroundTokens, 0);
	m_pScheduler->EndFrame();

	m_pScheduler->BeginFrame(17);
	EXPECT_EQ(m_pScheduler->ComputeBudget(Consumer, m_Input).m_Mode, EMode::IDLE);
	EXPECT_EQ(m_pScheduler->State(Consumer).m_HealthyFrames, 1);
	m_pScheduler->EndFrame();
}

TEST_F(FrameScheduler, ScrollAndFocusRestrictionsStayLocalToTheCurrentConsumerAndFrame)
{
	m_pScheduler->BeginFrame(41);
	auto Scroll = m_Input;
	Scroll.m_JumpScrollActive = true;
	m_pScheduler->ComputeBudget(EConsumer::DemoBrowser, Scroll);
	const auto List = m_pScheduler->ComputeBudget(EConsumer::DemoBrowser, m_Input);
	EXPECT_EQ(List.m_Mode, EMode::SCROLL_ACTIVE);
	EXPECT_EQ(List.m_MetadataLayoutTokens, 0);
	EXPECT_EQ(List.m_TextureUploadTokens, 0);
	auto Inactive = m_Input;
	Inactive.m_WindowActive = false;
	m_pScheduler->ComputeBudget(EConsumer::DemoBrowser, Inactive);
	const auto InactiveAgain = m_pScheduler->ComputeBudget(EConsumer::DemoBrowser, m_Input);
	EXPECT_EQ(InactiveAgain.m_Mode, EMode::WINDOW_INACTIVE);
	EXPECT_EQ(InactiveAgain.m_TextContainerTokens, 0);
	const auto Other = m_pScheduler->ComputeBudget(EConsumer::Assets, m_Input);
	EXPECT_EQ(Other.m_Mode, EMode::IDLE);
	EXPECT_GT(Other.m_TextureUploadTokens, 0);
	m_pScheduler->EndFrame();

	m_pScheduler->BeginFrame(42);
	const auto Reopened = m_pScheduler->ComputeBudget(EConsumer::DemoBrowser, m_Input);
	EXPECT_EQ(Reopened.m_Mode, EMode::IDLE);
	EXPECT_GT(Reopened.m_TextureUploadTokens, 0);
	m_pScheduler->EndFrame();
}

TEST_F(FrameScheduler, RepeatedRequestsApplyCurrentHardCapsAndPreserveTabSwitch)
{
	m_pScheduler->BeginFrame(3);
	auto Tab = m_Input;
	Tab.m_TabSwitchFirstFrame = true;
	m_pScheduler->ComputeBudget(EConsumer::SettingsText, Tab);
	auto Capped = m_Input;
	Capped.m_TextIdleHardCap = 0;
	Capped.m_GlyphIdleHardCap = 0;
	const auto Output = m_pScheduler->ComputeBudget(EConsumer::SettingsText, Capped);
	EXPECT_EQ(Output.m_TextContainerTokens, 0);
	EXPECT_EQ(Output.m_GlyphUploadTokens, 0);
	EXPECT_EQ(Output.m_TextureUploadTokens, 0);
	EXPECT_EQ(Output.m_MetadataLayoutTokens, 0);
	m_pScheduler->EndFrame();
}

TEST_F(FrameScheduler, ResetDiscardsOpenFrameAndLoadingRequestsStillAdvanceIndividually)
{
	const auto Consumer = EConsumer::Assets;
	m_pScheduler->BeginFrame(9);
	auto Inactive = m_Input;
	Inactive.m_WindowActive = false;
	m_pScheduler->ComputeBudget(Consumer, Inactive);
	m_pScheduler->Reset();
	const auto First = m_pScheduler->ComputeBudget(Consumer, m_Input);
	EXPECT_EQ(First.m_Mode, EMode::IDLE);
	const auto Second = m_pScheduler->ComputeBudget(Consumer, m_Input);
	EXPECT_GT(Second.m_VisibleTokens, First.m_VisibleTokens);
	m_pScheduler->BeginFrame(10);
	m_pScheduler->ComputeBudget(Consumer, Inactive);
	m_pScheduler->EndFrame();
	EXPECT_EQ(m_pScheduler->CurrentFrameId(), 10);
	EXPECT_EQ(m_pScheduler->ComputeBudget(Consumer, m_Input).m_Mode, EMode::IDLE);
}

TEST_F(FrameScheduler, ResourceWindowCoversUpdateAndBothViewsAndClosesOnEarlyExit)
{
	const uint64_t FrameId = (uint64_t{1} << 41) + 9;
	auto Render = [&] {
		const IFrameScheduler::CFrame Frame(*m_pScheduler, FrameId);
		EXPECT_EQ(m_pScheduler->CurrentFrameId(), FrameId);
		m_pScheduler->Uploads().OnUploaded();
		m_pScheduler->ConfigureResources(true, false, 6, 4, {});
		auto &Settings = m_pScheduler->Settings();
		EXPECT_EQ(Settings.m_MaxGpuUploads, 4);
		EXPECT_EQ(Settings.m_MaxJobResultMerges, 2);
		EXPECT_EQ(m_pScheduler->Uploads().RemainingUploads(), 5);
		--Settings.m_MaxGpuUploads;
		--Settings.m_MaxJobResultMerges;
		m_pScheduler->Uploads().OnUploaded();
		m_pScheduler->ConfigureResources(true, false, 6, 4, {});
		EXPECT_EQ(Settings.m_MaxGpuUploads, 3);
		EXPECT_EQ(Settings.m_MaxJobResultMerges, 1);
		EXPECT_EQ(m_pScheduler->Uploads().RemainingUploads(), 4);
		m_pScheduler->ExpandSettingsUploadLimit(5);
		EXPECT_EQ(Settings.m_MaxGpuUploads, 4);
		m_pScheduler->ExpandSettingsUploadLimit(5);
		EXPECT_EQ(Settings.m_MaxGpuUploads, 4);
		m_pScheduler->ExpandSettingsUploadLimit(1000);
		EXPECT_EQ(Settings.m_MaxGpuUploads, 5);
		m_pScheduler->ComputeBudget(EConsumer::SettingsTee, m_Input);
	};
	Render();
	auto Inactive = m_Input;
	Inactive.m_WindowActive = false;
	m_pScheduler->ComputeBudget(EConsumer::SettingsTee, Inactive);
	EXPECT_EQ(m_pScheduler->ComputeBudget(EConsumer::SettingsTee, m_Input).m_Mode, EMode::IDLE);
	const IFrameScheduler::CFrame Again(*m_pScheduler, FrameId);
	m_pScheduler->ConfigureResources(false, true, 1, 1, {});
	EXPECT_EQ(m_pScheduler->Uploads().UploadsThisFrame(), 0);
	EXPECT_EQ(m_pScheduler->Uploads().RemainingUploads(), 8);
	EXPECT_EQ(m_pScheduler->Settings().m_MaxGpuUploads, 8);
	EXPECT_EQ(m_pScheduler->Settings().m_MaxJobResultMerges, 1);
}

TEST_F(FrameScheduler, TextAndParagraphConsumptionSurvivesRepeatedPasses)
{
	SSettingsAdaptiveBudgetOutput Output;
	Output.m_TextContainerTokens = 2;
	Output.m_ParagraphLayoutTokens = 1;
	auto &Menu = m_pScheduler->Text(false);
	auto &Game = m_pScheduler->Text(true);
	{
		const IFrameScheduler::CFrame Frame(*m_pScheduler, 1);
		Menu.Apply(Output, false);
		EXPECT_TRUE(Menu.TakeContainer());
		EXPECT_TRUE(Menu.TakeParagraph());
		Menu.Apply(Output, false);
		EXPECT_TRUE(Menu.TakeContainer());
		EXPECT_FALSE(Menu.TakeContainer());
		EXPECT_FALSE(Menu.TakeParagraph());
		Menu.Apply({}, false);
		Output.m_TextContainerTokens = 3;
		Menu.Apply(Output, false);
		EXPECT_TRUE(Menu.TakeContainer());
		EXPECT_FALSE(Menu.TakeContainer());
		Game.Apply({}, true);
		EXPECT_TRUE(Game.TakeContainer());
		Game.Apply({}, true);
		EXPECT_FALSE(Game.TakeContainer());
	}
	const IFrameScheduler::CFrame Frame(*m_pScheduler, 2);
	EXPECT_FALSE(Game.CanBuild());
	Game.Apply({}, true);
	EXPECT_TRUE(Game.CanBuild());
	Menu.Apply(Output, false);
	EXPECT_EQ(Menu.Paragraphs(), 1);
}

TEST_F(FrameScheduler, UploadsBeforeSettingsAdmissionRemainChargedAndNewFramesRestoreDefaultCaps)
{
	{
		const IFrameScheduler::CFrame Frame(*m_pScheduler, 10);
		auto &Settings = m_pScheduler->Settings();
		--Settings.m_MaxGpuUploads;
		--Settings.m_MaxJobResultMerges;
		m_pScheduler->Uploads().OnUploaded();
		m_pScheduler->ConfigureResources(true, false, 0, 0, {});
		EXPECT_EQ(Settings.m_MaxGpuUploads, 0);
		EXPECT_EQ(Settings.m_MaxJobResultMerges, 1);
		EXPECT_FALSE(m_pScheduler->Uploads().CanUpload());
		EXPECT_EQ(m_pScheduler->Uploads().UploadsThisFrame(), 1);
	}
	const IFrameScheduler::CFrame Frame(*m_pScheduler, 11);
	m_pScheduler->ConfigureResources(false, false, 0, 0, {});
	EXPECT_EQ(m_pScheduler->Uploads().RemainingUploads(), CGpuUploadLimiter::DefaultMaxUploadsPerFrame());
	EXPECT_EQ(m_pScheduler->Settings().m_MaxGpuUploads, SSettingsWarmupFrameBudget{}.m_MaxGpuUploads);
}
