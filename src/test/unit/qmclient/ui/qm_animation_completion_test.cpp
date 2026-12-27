#include <test/support/prediction_allocation_failure.h>
#include <test/support/qm_animation_lifecycle_fixture.h>

#include <array>
#include <limits>

using QmAnimationCompletion = CQmAnimationLifecycle;

TEST_F(QmAnimationCompletion, CollectingSimultaneousCompletionsAllocatesAtMostOnceBeforePublishing)
{
	// 最后一次缓动回调仍在推进阶段，排除对外完成事件队列自身的分配。
	size_t Attempts = std::numeric_limits<size_t>::max();
	m_Runtime.RegisterCustomEasing(1, [](float Progress, void *pUser) {
		*static_cast<size_t *>(pUser) = CPredictionAllocationFailure::ActiveAttempts();
		return Progress; }, &Attempts);
	for(uint32_t i = 0; i < 128; ++i)
	{
		m_Runtime.SetValue(NODE + i, PROPERTY, 0.0f);
		auto Track = Request(10.0f, i + 1);
		Track.m_NodeKey = NODE + i;
		Track.m_Transition.m_Easing = EEasing::CUSTOM;
		Track.m_Transition.m_CustomEasingId = 1;
		ASSERT_TRUE(m_Runtime.RequestAnimation(Track));
	}
	{
		CPredictionAllocationFailure Trace(std::numeric_limits<size_t>::max());
		m_Runtime.Advance(1.0f);
	}
	m_Runtime.UnregisterCustomEasing(1);
	EXPECT_LE(Attempts, 1u);
	EXPECT_EQ(m_Runtime.ActiveTrackCount(), 0);
}

TEST_F(QmAnimationCompletion, SimultaneousCompletionsAdvanceOnlySameClockSuccessors)
{
	constexpr uint32_t COUNT = 64;
	for(uint32_t i = 0; i < COUNT; ++i)
	{
		m_Runtime.SetValue(NODE + i, PROPERTY, 0.0f);
		auto First = Request(10.0f, i + 1);
		First.m_NodeKey = NODE + i;
		ASSERT_TRUE(m_Runtime.RequestAnimation(First));
		auto Next = Request(20.0f, COUNT + i + 1, EUiAnimInterruptPolicy::QUEUE);
		Next.m_NodeKey = NODE + i;
		Next.m_Transition.m_Clock = i % 2 == 0 ? EUiAnimClock::LOGIC : EUiAnimClock::RENDER;
		ASSERT_TRUE(m_Runtime.RequestAnimation(Next));
	}

	m_Runtime.Advance(1.25f, 1.25f);
	EXPECT_EQ(m_Runtime.ActiveTrackCount(), static_cast<int>(COUNT));
	EXPECT_EQ(m_Runtime.QueuedTrackCount(), 0);
	for(uint32_t i = 0; i < COUNT; ++i)
		EXPECT_FLOAT_EQ(m_Runtime.GetValue(NODE + i, PROPERTY), i % 2 == 0 ? 10.0f : 12.5f);

	m_Runtime.Advance(1.0f, 1.0f);
	EXPECT_EQ(m_Runtime.ActiveTrackCount(), 0);
	std::array<bool, 2 * COUNT> aSeen{};
	SUiAnimCompleteEvent Event;
	for(uint32_t i = 0; i < 2 * COUNT; ++i)
	{
		ASSERT_TRUE(m_Runtime.PollCompletedEvent(Event));
		ASSERT_GT(Event.m_TrackId, 0u);
		ASSERT_LE(Event.m_TrackId, 2 * COUNT);
		EXPECT_FALSE(aSeen[Event.m_TrackId - 1]);
		aSeen[Event.m_TrackId - 1] = true;
		EXPECT_EQ(Event.m_NodeKey, NODE + (Event.m_TrackId - 1) % COUNT);
		EXPECT_EQ(Event.m_TrackId <= COUNT, i < COUNT);
	}
	EXPECT_FALSE(m_Runtime.PollCompletedEvent(Event));
}

TEST_F(QmAnimationCompletion, ImmediateMergeCompletesTheInheritedTrackAndAwaitGroup)
{
	m_Runtime.SetValue(NODE, PROPERTY, 0.0f);
	ASSERT_TRUE(m_Runtime.RequestAnimation(Request(10.0f, 71)));
	const uint32_t Id = 71;
	const uint32_t Group = m_Runtime.AwaitTracks(&Id, 1);
	ASSERT_NE(Group, 0u);
	auto Immediate = Request(20.0f, 0);
	Immediate.m_Transition.m_DurationSec = 0.0f;
	ASSERT_TRUE(m_Runtime.RequestAnimation(Immediate));
	EXPECT_FLOAT_EQ(m_Runtime.GetValue(NODE, PROPERTY), 20.0f);
	EXPECT_FALSE(m_Runtime.HasActiveAnimation(NODE, PROPERTY));
	SUiAnimCompleteEvent TrackEvent;
	ASSERT_TRUE(m_Runtime.PollCompletedEvent(TrackEvent));
	EXPECT_EQ(TrackEvent.m_TrackId, Id);
	SUiAnimGroupCompleteEvent GroupEvent;
	ASSERT_TRUE(m_Runtime.PollGroupCompletedEvent(GroupEvent));
	EXPECT_EQ(GroupEvent.m_GroupId, Group);
	EXPECT_FALSE(m_Runtime.PollGroupCompletedEvent(GroupEvent));
}

TEST_F(QmAnimationCompletion, ImmediateMergeLeavesGroupWaitingOnlyForItsOtherTrack)
{
	m_Runtime.SetValue(NODE, PROPERTY, 0.0f);
	m_Runtime.SetValue(NODE, EUiAnimProperty::POS_Y, 0.0f);
	ASSERT_TRUE(m_Runtime.RequestAnimation(Request(10.0f, 71)));
	auto Peer = Request(30.0f, 72);
	Peer.m_Property = EUiAnimProperty::POS_Y;
	ASSERT_TRUE(m_Runtime.RequestAnimation(Peer));
	const uint32_t aIds[] = {71, 72};
	const uint32_t Group = m_Runtime.AwaitTracks(aIds, 2);
	ASSERT_NE(Group, 0u);
	auto Immediate = Request(20.0f, 0);
	Immediate.m_Transition.m_DurationSec = 0.0f;
	ASSERT_TRUE(m_Runtime.RequestAnimation(Immediate));
	SUiAnimGroupCompleteEvent Event;
	EXPECT_FALSE(m_Runtime.PollGroupCompletedEvent(Event));
	m_Runtime.Advance(1.0f);
	ASSERT_TRUE(m_Runtime.PollGroupCompletedEvent(Event));
	EXPECT_EQ(Event.m_GroupId, Group);
	EXPECT_FALSE(m_Runtime.PollGroupCompletedEvent(Event));
}

TEST_F(QmAnimationCompletion, ImmediateMergeCompletesEveryGroupSharingTheTrack)
{
	m_Runtime.SetValue(NODE, PROPERTY, 0.0f);
	ASSERT_TRUE(m_Runtime.RequestAnimation(Request(10.0f, 71)));
	const uint32_t Id = 71;
	const uint32_t First = m_Runtime.AwaitTracks(&Id, 1);
	const uint32_t Second = m_Runtime.AwaitTracks(&Id, 1);
	ASSERT_NE(First, 0u);
	ASSERT_NE(Second, 0u);
	auto Immediate = Request(20.0f, 0);
	Immediate.m_Transition.m_DurationSec = 0.0f;
	ASSERT_TRUE(m_Runtime.RequestAnimation(Immediate));
	SUiAnimGroupCompleteEvent Event;
	ASSERT_TRUE(m_Runtime.PollGroupCompletedEvent(Event));
	const uint32_t FirstEvent = Event.m_GroupId;
	ASSERT_TRUE(m_Runtime.PollGroupCompletedEvent(Event));
	EXPECT_TRUE((FirstEvent == First && Event.m_GroupId == Second) || (FirstEvent == Second && Event.m_GroupId == First));
	EXPECT_FALSE(m_Runtime.PollGroupCompletedEvent(Event));
}

TEST_F(QmAnimationCompletion, ImmediateReplacementWithAnotherIdStillCancelsTheOldGroup)
{
	m_Runtime.SetValue(NODE, PROPERTY, 0.0f);
	ASSERT_TRUE(m_Runtime.RequestAnimation(Request(10.0f, 71)));
	const uint32_t Id = 71;
	ASSERT_NE(m_Runtime.AwaitTracks(&Id, 1), 0u);
	auto Immediate = Request(20.0f, 72, EUiAnimInterruptPolicy::REPLACE);
	Immediate.m_Transition.m_DurationSec = 0.0f;
	ASSERT_TRUE(m_Runtime.RequestAnimation(Immediate));
	SUiAnimGroupCompleteEvent GroupEvent;
	EXPECT_FALSE(m_Runtime.PollGroupCompletedEvent(GroupEvent));
	SUiAnimCompleteEvent TrackEvent;
	ASSERT_TRUE(m_Runtime.PollCompletedEvent(TrackEvent));
	EXPECT_EQ(TrackEvent.m_TrackId, 72u);
}
