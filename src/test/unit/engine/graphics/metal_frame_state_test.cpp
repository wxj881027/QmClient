#include <engine/client/backend/metal/metal_frame_state.h>

#include <gtest/gtest.h>

#include <array>

TEST(MetalPassStore, PresentationResolvesOnceAndLeavesNoPendingAction)
{
	CMetalPassStore Pass;
	ASSERT_TRUE(Pass.Begin(true, true, true));
	EXPECT_EQ(Pass.End(CMetalPassStore::EEnd::FRAME), CMetalPassStore::EAction::RESOLVE);
	EXPECT_EQ(Pass.End(CMetalPassStore::EEnd::INTERRUPT), CMetalPassStore::EAction::UNCHANGED);
}

TEST(MetalPassStore, UploadAndOffscreenReadbackPreserveSamplesUntilWindowCapture)
{
	using EEnd = CMetalPassStore::EEnd;
	using EAction = CMetalPassStore::EAction;
	CMetalPassStore Pass;
	for(const auto End : std::array{EEnd::UPLOAD, EEnd::TARGET_READBACK, EEnd::INTERRUPT})
	{
		ASSERT_TRUE(Pass.Begin(true, true, true));
		EXPECT_EQ(Pass.End(End), EAction::STORE_AND_RESOLVE);
	}
	// 截图、录制、准星共用的窗口读回在提交前就要取得解析图。
	ASSERT_TRUE(Pass.Begin(true, true, true));
	EXPECT_EQ(Pass.End(EEnd::WINDOW_READBACK), EAction::RESOLVE);
	EXPECT_EQ(Pass.End(EEnd::FRAME), EAction::UNCHANGED);
}

TEST(MetalPassStore, FixedStoresNeverReceiveADeferredOverride)
{
	CMetalPassStore Pass;
	EXPECT_FALSE(Pass.Begin(false, true, true));
	EXPECT_EQ(Pass.End(CMetalPassStore::EEnd::FRAME), CMetalPassStore::EAction::UNCHANGED);
	EXPECT_FALSE(Pass.Begin(true, false, true));
	EXPECT_EQ(Pass.End(CMetalPassStore::EEnd::INTERRUPT), CMetalPassStore::EAction::UNCHANGED);
	EXPECT_FALSE(Pass.Begin(true, true, false));
	EXPECT_EQ(Pass.End(CMetalPassStore::EEnd::WINDOW_READBACK), CMetalPassStore::EAction::UNCHANGED);
}

TEST(MetalFrameState, FinalizesAFrameOnlyOnce)
{
	CMetalFrameState State;
	ASSERT_TRUE(State.BeginFrame(0));
	EXPECT_EQ(State.FinalizeFrameForPresent(true), CMetalFrameState::EFinalizeResult::PRESENTED);
	EXPECT_EQ(State.FinalizeFrameForPresent(true), CMetalFrameState::EFinalizeResult::ALREADY_FINALIZED);
	EXPECT_EQ(State.LastPresentedFrameId(), 1U);
}

TEST(MetalFrameState, CannotFinalizeBeforeStartingAFrame)
{
	CMetalFrameState State;
	EXPECT_EQ(State.FinalizeFrameForPresent(true), CMetalFrameState::EFinalizeResult::FAILED);
	EXPECT_FALSE(State.CaptureRetained());
}

TEST(MetalFrameState, ReadbackFinalizesWithoutReplacingPresentedCapture)
{
	CMetalFrameState State;
	CMetalFrameState::SFrameCapture Capture;
	ASSERT_TRUE(State.BeginFrame(0));
	ASSERT_EQ(State.FinalizeFrameForPresent(true), CMetalFrameState::EFinalizeResult::PRESENTED);
	ASSERT_TRUE(State.ReadLastPresentedFrame(Capture));
	EXPECT_EQ(Capture.m_FrameId, 1U);

	ASSERT_TRUE(State.BeginFrame(1));
	EXPECT_TRUE(State.FinalizeFrameWithoutPresent());
	EXPECT_TRUE(State.CurrentFrameFinalized());
	EXPECT_TRUE(State.ReadLastPresentedFrame(Capture));
	EXPECT_EQ(Capture.m_FrameId, 1U);
	EXPECT_FALSE(State.FinalizeFrameWithoutPresent());
}

TEST(MetalFrameState, NonPresentedSubmissionKeepsSlotInFlightUntilGpuCompletion)
{
	CMetalFrameState State;
	ASSERT_TRUE(State.BeginFrame(0));
	ASSERT_TRUE(State.FinalizeFrameWithoutPresent());
	EXPECT_EQ(State.SlotState(0), CMetalFrameState::ESlotState::IN_FLIGHT);

	const CMetalFrameState::SFrameCapture Capture{1, 0};
	EXPECT_TRUE(State.CompleteFrame(Capture, true));
	EXPECT_EQ(State.SlotState(0), CMetalFrameState::ESlotState::COMPLETED);
}

TEST(MetalFrameState, OffscreenTransfersDoNotPresentOrReplaceTheWindowCapture)
{
	CMetalFrameState State;
	ASSERT_TRUE(State.BeginFrame(0));
	ASSERT_EQ(State.FinalizeFrameForPresent(true), CMetalFrameState::EFinalizeResult::PRESENTED);
	CMetalFrameState::SFrameCapture First;
	ASSERT_TRUE(State.ReadLastPresentedFrame(First));
	ASSERT_TRUE(State.BeginFrame(1));
	ASSERT_TRUE(State.FinalizeFrameWithoutPresent());
	const CMetalFrameState::SFrameCapture Copy{State.CurrentFrameId(), 1};
	ASSERT_TRUE(State.CompleteFrame(Copy, true));
	CMetalFrameState::SFrameCapture After;
	ASSERT_TRUE(State.ReadLastPresentedFrame(After));
	EXPECT_EQ(First.m_FrameId, After.m_FrameId);
	EXPECT_EQ(First.m_Slot, After.m_Slot);
	ASSERT_TRUE(State.BeginFrame(2));
	ASSERT_EQ(State.FinalizeFrameForPresent(true), CMetalFrameState::EFinalizeResult::PRESENTED);
	EXPECT_EQ(State.LastPresentedFrameId(), State.CurrentFrameId());
}

TEST(MetalFrameState, DrainingFramesClearsPresentedCapture)
{
	CMetalFrameState State;
	CMetalFrameState::SFrameCapture Capture;
	ASSERT_TRUE(State.BeginFrame(0));
	ASSERT_EQ(State.FinalizeFrameForPresent(true), CMetalFrameState::EFinalizeResult::PRESENTED);
	ASSERT_TRUE(State.ReadLastPresentedFrame(Capture));
	EXPECT_EQ(State.DrainFrames(), 1U);
	EXPECT_FALSE(State.CaptureRetained());
	EXPECT_FALSE(State.ReadLastPresentedFrame(Capture));
}

TEST(MetalFrameState, ScreenshotAndReadPixelSharePresentedFrame)
{
	CMetalFrameState State;
	CMetalFrameState::SFrameCapture Capture;
	ASSERT_TRUE(State.BeginFrame(1));
	EXPECT_EQ(State.FinalizeFrameForPresent(true), CMetalFrameState::EFinalizeResult::PRESENTED);
	ASSERT_TRUE(State.ReadLastPresentedFrame(Capture));
	EXPECT_EQ(Capture.m_FrameId, State.CurrentFrameId());
	EXPECT_EQ(Capture.m_Slot, 1U);
	EXPECT_EQ(State.FinalizeFrameForPresent(true), CMetalFrameState::EFinalizeResult::ALREADY_FINALIZED);
}

TEST(MetalFrameState, ScreenshotAndReadPixelCommandsFinalizeOnlyOnePresent)
{
	CMetalFrameState State;
	CMetalFrameState::SFrameCapture Capture;
	ASSERT_TRUE(State.BeginFrame(0));
	EXPECT_EQ(State.FinalizeFrameForPresent(true), CMetalFrameState::EFinalizeResult::PRESENTED);
	ASSERT_TRUE(State.ReadLastPresentedFrame(Capture));
	EXPECT_EQ(Capture.m_FrameId, 1U);
	EXPECT_EQ(State.FinalizeFrameForPresent(true), CMetalFrameState::EFinalizeResult::ALREADY_FINALIZED);
	EXPECT_TRUE(State.ReadLastPresentedFrame(Capture));
	EXPECT_EQ(Capture.m_FrameId, 1U);
}

TEST(MetalFrameState, DrawableFailureDoesNotPresentOrRetainCapture)
{
	CMetalFrameState State;
	ASSERT_TRUE(State.BeginFrame(0));
	EXPECT_EQ(State.FinalizeFrameForPresent(false), CMetalFrameState::EFinalizeResult::FAILED);
	EXPECT_TRUE(State.CurrentFrameFailed());
	EXPECT_FALSE(State.CaptureRetained());
	CMetalFrameState::SFrameCapture Capture;
	EXPECT_FALSE(State.ReadLastPresentedFrame(Capture));
	EXPECT_EQ(State.FinalizeFrameForPresent(true), CMetalFrameState::EFinalizeResult::FAILED);
}

TEST(MetalFrameState, PreviousCaptureLivesUntilNextSuccessfulFinalize)
{
	CMetalFrameState State;
	CMetalFrameState::SFrameCapture Capture;
	ASSERT_TRUE(State.BeginFrame(0));
	ASSERT_EQ(State.FinalizeFrameForPresent(true), CMetalFrameState::EFinalizeResult::PRESENTED);
	ASSERT_TRUE(State.ReadLastPresentedFrame(Capture));
	EXPECT_EQ(Capture.m_FrameId, 1U);

	ASSERT_TRUE(State.BeginFrame(1));
	EXPECT_TRUE(State.CaptureRetained());
	EXPECT_EQ(State.FinalizeFrameForPresent(false), CMetalFrameState::EFinalizeResult::FAILED);
	EXPECT_TRUE(State.CaptureRetained());
	ASSERT_TRUE(State.BeginFrame(2));
	EXPECT_EQ(State.FinalizeFrameForPresent(true), CMetalFrameState::EFinalizeResult::PRESENTED);
	ASSERT_TRUE(State.ReadLastPresentedFrame(Capture));
	EXPECT_EQ(Capture.m_FrameId, 3U);
	EXPECT_EQ(Capture.m_Slot, 2U);
}

TEST(MetalFrameState, CannotStartAnotherFrameBeforeFinalization)
{
	CMetalFrameState State;
	ASSERT_TRUE(State.BeginFrame(0));
	EXPECT_FALSE(State.BeginFrame(1));
	EXPECT_EQ(State.FinalizeFrameForPresent(true), CMetalFrameState::EFinalizeResult::PRESENTED);
	EXPECT_TRUE(State.BeginFrame(1));
}

TEST(MetalFrameState, SlotCannotBeReusedBeforeGpuCompletion)
{
	CMetalFrameState State(2);
	ASSERT_TRUE(State.BeginFrame(0));
	ASSERT_EQ(State.FinalizeFrameForPresent(true), CMetalFrameState::EFinalizeResult::PRESENTED);

	ASSERT_TRUE(State.BeginFrame(1));
	ASSERT_EQ(State.FinalizeFrameForPresent(true), CMetalFrameState::EFinalizeResult::PRESENTED);
	EXPECT_FALSE(State.BeginFrame(0));

	const CMetalFrameState::SFrameCapture Capture{1, 0};
	EXPECT_TRUE(State.CompleteFrame(Capture, true));
	EXPECT_EQ(State.SlotState(0), CMetalFrameState::ESlotState::COMPLETED);
	EXPECT_TRUE(State.BeginFrame(0));
}

TEST(MetalFrameState, CompletionErrorMarksTheSlotFailed)
{
	CMetalFrameState State;
	ASSERT_TRUE(State.BeginFrame(0));
	ASSERT_EQ(State.FinalizeFrameForPresent(true), CMetalFrameState::EFinalizeResult::PRESENTED);

	const CMetalFrameState::SFrameCapture Capture{1, 0};
	EXPECT_TRUE(State.CompleteFrame(Capture, false));
	EXPECT_TRUE(State.CurrentFrameFailed());
	EXPECT_EQ(State.SlotState(0), CMetalFrameState::ESlotState::FAILED);
	EXPECT_FALSE(State.CompleteFrame(Capture, false));
}

TEST(MetalFrameState, CompletionBeforePresentIsRejected)
{
	CMetalFrameState State;
	ASSERT_TRUE(State.BeginFrame(0));
	const CMetalFrameState::SFrameCapture Capture{1, 0};
	EXPECT_FALSE(State.CompleteFrame(Capture, true));
	EXPECT_EQ(State.SlotState(0), CMetalFrameState::ESlotState::IN_FLIGHT);
	ASSERT_EQ(State.FinalizeFrameForPresent(true), CMetalFrameState::EFinalizeResult::PRESENTED);
	EXPECT_TRUE(State.CompleteFrame(Capture, true));
}

TEST(MetalFrameState, ShutdownDrainReleasesInFlightSlots)
{
	CMetalFrameState State(3);
	ASSERT_TRUE(State.BeginFrame(0));
	ASSERT_EQ(State.FinalizeFrameForPresent(true), CMetalFrameState::EFinalizeResult::PRESENTED);
	ASSERT_TRUE(State.BeginFrame(1));
	ASSERT_EQ(State.FinalizeFrameForPresent(true), CMetalFrameState::EFinalizeResult::PRESENTED);

	EXPECT_EQ(State.DrainFrames(), 2U);
	EXPECT_EQ(State.SlotState(0), CMetalFrameState::ESlotState::AVAILABLE);
	EXPECT_EQ(State.SlotState(1), CMetalFrameState::ESlotState::AVAILABLE);
	EXPECT_EQ(State.CurrentFrameId(), 0U);
	EXPECT_TRUE(State.BeginFrame(2));
}

TEST(MetalFrameState, DiscardedRecordingReleasesOnlyTheCurrentSlot)
{
	CMetalFrameState State;
	ASSERT_TRUE(State.BeginFrame(0));
	ASSERT_TRUE(State.DiscardCurrentFrame());
	EXPECT_TRUE(State.CurrentFrameFailed());
	EXPECT_EQ(State.SlotState(0), CMetalFrameState::ESlotState::FAILED);
	EXPECT_FALSE(State.CompleteFrame({1, 0}, true));
	EXPECT_TRUE(State.BeginFrame(0));
}

TEST(MetalFrameState, DiscardKeepsOtherSubmittedFramesAndTheirCapture)
{
	CMetalFrameState State;
	ASSERT_TRUE(State.BeginFrame(0));
	ASSERT_EQ(State.FinalizeFrameForPresent(true), CMetalFrameState::EFinalizeResult::PRESENTED);
	ASSERT_TRUE(State.BeginFrame(1));
	ASSERT_TRUE(State.DiscardCurrentFrame());
	EXPECT_EQ(State.SlotState(0), CMetalFrameState::ESlotState::IN_FLIGHT);
	CMetalFrameState::SFrameCapture Capture;
	ASSERT_TRUE(State.ReadLastPresentedFrame(Capture));
	EXPECT_EQ(Capture.m_FrameId, 1U);
	EXPECT_TRUE(State.CompleteFrame(Capture, true));
}

TEST(MetalFrameState, DiscardAfterFinalizationRemovesTheUnsubmittedCapture)
{
	CMetalFrameState State;
	ASSERT_TRUE(State.BeginFrame(0));
	ASSERT_EQ(State.FinalizeFrameForPresent(true), CMetalFrameState::EFinalizeResult::PRESENTED);
	ASSERT_TRUE(State.DiscardCurrentFrame());
	CMetalFrameState::SFrameCapture Capture;
	EXPECT_FALSE(State.ReadLastPresentedFrame(Capture));
	EXPECT_EQ(State.LastPresentedFrameId(), 0U);
}

TEST(MetalFrameState, RepeatedDiscardDoesNotChangeCompletedSlots)
{
	CMetalFrameState State;
	EXPECT_FALSE(State.DiscardCurrentFrame());
	ASSERT_TRUE(State.BeginFrame(0));
	ASSERT_TRUE(State.DiscardCurrentFrame());
	EXPECT_FALSE(State.DiscardCurrentFrame());
	ASSERT_TRUE(State.BeginFrame(1));
	ASSERT_TRUE(State.FinalizeFrameWithoutPresent());
	ASSERT_TRUE(State.CompleteFrame({2, 1}, true));
	EXPECT_FALSE(State.DiscardCurrentFrame());
	EXPECT_EQ(State.SlotState(1), CMetalFrameState::ESlotState::COMPLETED);
}

TEST(MetalFrameState, OldCompletionCannotCompleteAReusedDiscardedSlot)
{
	CMetalFrameState State;
	ASSERT_TRUE(State.BeginFrame(0));
	ASSERT_TRUE(State.DiscardCurrentFrame());
	ASSERT_TRUE(State.BeginFrame(0));
	ASSERT_TRUE(State.FinalizeFrameWithoutPresent());
	EXPECT_FALSE(State.CompleteFrame({1, 0}, true));
	EXPECT_EQ(State.SlotState(0), CMetalFrameState::ESlotState::IN_FLIGHT);
	EXPECT_TRUE(State.CompleteFrame({2, 0}, true));
}

TEST(MetalFrameState, FailedBeginCannotDiscardAnOlderInFlightSlot)
{
	CMetalFrameState State(2);
	ASSERT_TRUE(State.BeginFrame(0));
	ASSERT_TRUE(State.FinalizeFrameWithoutPresent());
	ASSERT_TRUE(State.BeginFrame(1));
	ASSERT_TRUE(State.FinalizeFrameWithoutPresent());
	ASSERT_FALSE(State.BeginFrame(0));
	EXPECT_FALSE(State.DiscardCurrentFrame());
	EXPECT_EQ(State.SlotState(0), CMetalFrameState::ESlotState::IN_FLIGHT);
}

TEST(MetalFrameState, BeginReturnsOnlyCompletedGenerationsIncludingTheReusedSlot)
{
	CMetalFrameState State;
	std::array<uint64_t, 3> aFinished;
	ASSERT_EQ(State.BeginFrame(0, aFinished), 1u);
	EXPECT_EQ(aFinished, (std::array<uint64_t, 3>{0, 0, 0}));
	ASSERT_TRUE(State.FinalizeFrameWithoutPresent());
	ASSERT_EQ(State.BeginFrame(1, aFinished), 2u);
	ASSERT_TRUE(State.FinalizeFrameWithoutPresent());
	ASSERT_EQ(State.BeginFrame(2, aFinished), 3u);
	ASSERT_TRUE(State.FinalizeFrameWithoutPresent());
	ASSERT_TRUE(State.CompleteFrame({3, 2}, true));
	ASSERT_TRUE(State.CompleteFrame({1, 0}, false));
	EXPECT_EQ(State.BeginFrame(1, aFinished), 0u);
	ASSERT_EQ(State.BeginFrame(0, aFinished), 4u);
	EXPECT_EQ(aFinished, (std::array<uint64_t, 3>{1, 0, 3}));
	EXPECT_FALSE(State.CompleteFrame({1, 0}, true));
	ASSERT_TRUE(State.FinalizeFrameWithoutPresent());
	ASSERT_TRUE(State.CompleteFrame({2, 1}, true));
	ASSERT_EQ(State.BeginFrame(1, aFinished), 5u);
	EXPECT_EQ(aFinished, (std::array<uint64_t, 3>{0, 2, 3}));
}

TEST(MetalFrameState, FailedAcquisitionDoesNotPublishPartialRetirements)
{
	CMetalFrameState State(2);
	std::array<uint64_t, 1> aShort{9};
	EXPECT_EQ(State.BeginFrame(0, aShort), 0u);
	EXPECT_EQ(aShort[0], 9u);
	ASSERT_TRUE(State.BeginFrame(0));
	ASSERT_TRUE(State.FinalizeFrameWithoutPresent());
	std::array<uint64_t, 2> aFinished{7, 8};
	EXPECT_EQ(State.BeginFrame(0, aFinished), 0u);
	EXPECT_EQ(aFinished, (std::array<uint64_t, 2>{7, 8}));
	ASSERT_EQ(State.DrainFrames(), 1u);
	ASSERT_EQ(State.BeginFrame(0, aFinished), 2u);
	EXPECT_EQ(aFinished, (std::array<uint64_t, 2>{0, 0}));
}
