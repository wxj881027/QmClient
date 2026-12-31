#include <game/client/components/qmclient/onboarding_ui.h>

#include <gtest/gtest.h>

namespace
{
	bool Contains(const CUIRect &Outer, const CUIRect &Inner, float Tolerance = 0.05f)
	{
		return Outer.w >= -Tolerance && Outer.h >= -Tolerance && Inner.w >= -Tolerance && Inner.h >= -Tolerance &&
		       Inner.x >= Outer.x - Tolerance && Inner.y >= Outer.y - Tolerance &&
		       Inner.x + Inner.w <= Outer.x + Outer.w + Tolerance &&
		       Inner.y + Inner.h <= Outer.y + Outer.h + Tolerance;
	}

	qm_onboarding::SLayout BuildDefaultLayout(const CUIRect &Viewport, const CUIRect *pTarget, int TitleLines = 1, int BodyLines = 3)
	{
		const qm_onboarding::SMetrics Metrics = qm_onboarding::ResolveMetrics(Viewport);
		const float TitleHeight = qm_onboarding::LineHeight(Metrics.m_TitleSize) * TitleLines;
		const float BodyHeight = qm_onboarding::LineHeight(Metrics.m_BodySize) * BodyLines;
		return qm_onboarding::BuildLayout(Viewport, pTarget, Metrics, TitleHeight, BodyHeight);
	}

	void ExpectCardChildrenValid(const qm_onboarding::SLayout &Layout)
	{
		const CUIRect Rects[] = {
			Layout.m_StepLabel,
			Layout.m_CloseButton,
			Layout.m_Title,
			Layout.m_Body,
			Layout.m_Footer,
			Layout.m_Secondary,
			Layout.m_Primary,
		};
		for(const CUIRect &Rect : Rects)
		{
			EXPECT_TRUE(Contains(Layout.m_Card, Rect));
			EXPECT_GE(Rect.w, 0.0f);
			EXPECT_GE(Rect.h, 0.0f);
		}
		EXPECT_FALSE(qm_onboarding::OverlapArea(Layout.m_StepLabel, Layout.m_CloseButton) > 0.01f);
		EXPECT_FALSE(qm_onboarding::OverlapArea(Layout.m_Secondary, Layout.m_Primary) > 0.01f);
		EXPECT_LE(Layout.m_Title.y + Layout.m_Title.h, Layout.m_Body.y + 0.05f);
		EXPECT_LE(Layout.m_Body.y + Layout.m_Body.h, Layout.m_Footer.y + 0.05f);
	}

	bool PointInTriangle(const vec2 &Point, const qm_onboarding::SCutoutTriangle &Triangle)
	{
		const auto Cross = [](const vec2 &A, const vec2 &B, const vec2 &C) {
			return (A.x - C.x) * (B.y - C.y) - (B.x - C.x) * (A.y - C.y);
		};
		const float D1 = Cross(Point, Triangle.m_PointA, Triangle.m_Corner);
		const float D2 = Cross(Point, Triangle.m_PointB, Triangle.m_PointA);
		const float D3 = Cross(Point, Triangle.m_Corner, Triangle.m_PointB);
		const bool HasNegative = D1 < -0.001f || D2 < -0.001f || D3 < -0.001f;
		const bool HasPositive = D1 > 0.001f || D2 > 0.001f || D3 > 0.001f;
		return !(HasNegative && HasPositive);
	}
}

TEST(QmOnboardingLayout, StandardViewportCentersCardWithoutTarget)
{
	const CUIRect Viewport{0.0f, 0.0f, 1200.0f, 600.0f};
	const qm_onboarding::SLayout Layout = BuildDefaultLayout(Viewport, nullptr);

	EXPECT_FALSE(Layout.m_HasTarget);
	EXPECT_TRUE(Contains(Viewport, Layout.m_Card));
	EXPECT_FLOAT_EQ(Layout.m_Card.w, qm_onboarding::CARD_MAX_WIDTH);
	EXPECT_NEAR(Layout.m_Card.x + Layout.m_Card.w * 0.5f, Viewport.w * 0.5f, 0.01f);
	EXPECT_NEAR(Layout.m_Card.y + Layout.m_Card.h * 0.5f, Viewport.h * 0.5f, 0.01f);
	ExpectCardChildrenValid(Layout);
}

TEST(QmOnboardingLayout, TargetOnLeftPlacesCardBesideWithoutOverlap)
{
	const CUIRect Viewport{0.0f, 0.0f, 1200.0f, 600.0f};
	const CUIRect Target{80.0f, 260.0f, 220.0f, 40.0f};
	const qm_onboarding::SLayout Layout = BuildDefaultLayout(Viewport, &Target);

	ASSERT_TRUE(Layout.m_HasTarget);
	EXPECT_TRUE(Contains(Viewport, Layout.m_Card));
	EXPECT_TRUE(Contains(Viewport, Layout.m_Highlight));
	EXPECT_LE(qm_onboarding::OverlapArea(Layout.m_Card, Layout.m_Highlight), 0.01f);
	ExpectCardChildrenValid(Layout);
	// 高亮按设计内边距包住目标矩形。
	EXPECT_LE(Layout.m_Highlight.x, Target.x);
	EXPECT_LE(Layout.m_Highlight.y, Target.y);
	EXPECT_GE(Layout.m_Highlight.x + Layout.m_Highlight.w, Target.x + Target.w);
	EXPECT_GE(Layout.m_Highlight.y + Layout.m_Highlight.h, Target.y + Target.h);
}

TEST(QmOnboardingLayout, WideTargetUsesBelowOrAboveWithoutOverlap)
{
	const CUIRect Viewport{0.0f, 0.0f, 1200.0f, 600.0f};
	const CUIRect Target{100.0f, 220.0f, 1000.0f, 40.0f};
	const qm_onboarding::SLayout Layout = BuildDefaultLayout(Viewport, &Target);

	ASSERT_TRUE(Layout.m_HasTarget);
	EXPECT_TRUE(Contains(Viewport, Layout.m_Card));
	EXPECT_LE(qm_onboarding::OverlapArea(Layout.m_Card, Layout.m_Highlight), 0.01f);
	ExpectCardChildrenValid(Layout);
}

TEST(QmOnboardingLayout, HugeTargetDocksCardInsideViewport)
{
	const CUIRect Viewport{0.0f, 0.0f, 1200.0f, 600.0f};
	const CUIRect Target{20.0f, 60.0f, 1160.0f, 480.0f};
	const qm_onboarding::SLayout Layout = BuildDefaultLayout(Viewport, &Target);

	ASSERT_TRUE(Layout.m_HasTarget);
	EXPECT_TRUE(Contains(Viewport, Layout.m_Card));
	ExpectCardChildrenValid(Layout);
}

TEST(QmOnboardingLayout, DimRectsLeaveHighlightHoleAndStayInsideScreen)
{
	const CUIRect Viewport{0.0f, 0.0f, 1440.0f, 900.0f};
	const CUIRect Target{520.0f, 320.0f, 400.0f, 48.0f};
	const qm_onboarding::SLayout Layout = BuildDefaultLayout(Viewport, &Target);

	ASSERT_TRUE(Layout.m_HasTarget);
	float DimArea = 0.0f;
	for(const CUIRect &Dim : Layout.m_aDim)
	{
		EXPECT_TRUE(Contains(Viewport, Dim));
		EXPECT_LE(qm_onboarding::OverlapArea(Dim, Layout.m_Highlight), 0.01f);
		DimArea += Dim.w * Dim.h;
	}
	const float ScreenArea = Viewport.w * Viewport.h;
	const float HighlightArea = Layout.m_Highlight.w * Layout.m_Highlight.h;
	EXPECT_NEAR(DimArea + HighlightArea, ScreenArea, 1.0f);
}

TEST(QmOnboardingLayout, RoundedCutoutMasksCornersOutsideRoundedHighlight)
{
	const CUIRect Highlight{100.0f, 100.0f, 60.0f, 36.0f};
	const float Radius = ui_token::radius::CARD;
	qm_onboarding::SCutoutTriangle aTriangles[4 * qm_onboarding::ROUNDED_CUTOUT_CORNER_SEGMENTS]{};
	const int Count = qm_onboarding::BuildRoundedCutoutCornerTriangles(Highlight, Radius, aTriangles, std::size(aTriangles));
	ASSERT_EQ(Count, 4 * qm_onboarding::ROUNDED_CUTOUT_CORNER_SEGMENTS);

	for(int i = 0; i < Count; ++i)
	{
		const auto &Triangle = aTriangles[i];
		for(const vec2 &Point : {Triangle.m_Corner, Triangle.m_PointA, Triangle.m_PointB})
		{
			EXPECT_GE(Point.x, Highlight.x - 0.01f);
			EXPECT_GE(Point.y, Highlight.y - 0.01f);
			EXPECT_LE(Point.x, Highlight.x + Highlight.w + 0.01f);
			EXPECT_LE(Point.y, Highlight.y + Highlight.h + 0.01f);
		}
	}

	const auto Covered = [&](const vec2 &Point) {
		return std::any_of(std::begin(aTriangles), std::begin(aTriangles) + Count, [&](const qm_onboarding::SCutoutTriangle &Triangle) {
			return PointInTriangle(Point, Triangle);
		});
	};
	const vec2 CornerProbes[] = {
		{Highlight.x + 0.5f, Highlight.y + 0.5f},
		{Highlight.x + Highlight.w - 0.5f, Highlight.y + 0.5f},
		{Highlight.x + Highlight.w - 0.5f, Highlight.y + Highlight.h - 0.5f},
		{Highlight.x + 0.5f, Highlight.y + Highlight.h - 0.5f},
	};
	const vec2 InnerProbes[] = {
		{Highlight.x + Radius - 0.5f, Highlight.y + Radius - 0.5f},
		{Highlight.x + Highlight.w - Radius + 0.5f, Highlight.y + Radius - 0.5f},
		{Highlight.x + Highlight.w - Radius + 0.5f, Highlight.y + Highlight.h - Radius + 0.5f},
		{Highlight.x + Radius - 0.5f, Highlight.y + Highlight.h - Radius + 0.5f},
	};
	for(const vec2 &Point : CornerProbes)
		EXPECT_TRUE(Covered(Point));
	for(const vec2 &Point : InnerProbes)
		EXPECT_FALSE(Covered(Point));
}

TEST(QmOnboardingLayout, ExtremeViewportsKeepEveryRectInsideScreen)
{
	const CUIRect Viewports[] = {
		{0.0f, 0.0f, 160.0f, 120.0f},
		{0.0f, 0.0f, 320.0f, 200.0f},
		{0.0f, 0.0f, 640.0f, 480.0f},
		{0.0f, 0.0f, 1920.0f, 1080.0f},
		{0.0f, 0.0f, 3840.0f, 2160.0f},
		{0.0f, 0.0f, 800.0f, 300.0f},
	};
	for(const CUIRect &Viewport : Viewports)
	{
		const CUIRect Targets[] = {
			{Viewport.w * 0.5f - 40.0f, Viewport.h * 0.5f - 12.0f, 80.0f, 24.0f},
			{0.0f, 0.0f, 30.0f, 20.0f},
			{Viewport.w - 30.0f, Viewport.h - 20.0f, 30.0f, 20.0f},
		};
		for(const CUIRect &Target : Targets)
		{
			const qm_onboarding::SMetrics Metrics = qm_onboarding::ResolveMetrics(Viewport);
			const float TitleHeight = qm_onboarding::LineHeight(Metrics.m_TitleSize) * 2.0f;
			const float BodyHeight = qm_onboarding::LineHeight(Metrics.m_BodySize) * 6.0f;
			const qm_onboarding::SLayout Layout = qm_onboarding::BuildLayout(Viewport, &Target, Metrics, TitleHeight, BodyHeight);
			EXPECT_TRUE(Contains(Viewport, Layout.m_Card));
			EXPECT_TRUE(Contains(Viewport, Layout.m_Highlight));
			ExpectCardChildrenValid(Layout);
			for(const CUIRect &Dim : Layout.m_aDim)
				EXPECT_TRUE(Contains(Viewport, Dim));
		}
	}
}

TEST(QmOnboardingLayout, StepActionsAdvanceGoBackAndCloseAtBoundaries)
{
	const int MainCount = qm_onboarding::StepCount(qm_onboarding::TOUR_MAIN);
	const auto Next = qm_onboarding::ApplyStepAction(0, qm_onboarding::ACTION_NEXT, MainCount);
	EXPECT_EQ(Next.m_Step, 1);
	EXPECT_FALSE(Next.m_Close);

	const auto BackFromFirst = qm_onboarding::ApplyStepAction(0, qm_onboarding::ACTION_BACK, MainCount);
	EXPECT_TRUE(BackFromFirst.m_Close);

	const int Last = MainCount - 1;
	const auto Finish = qm_onboarding::ApplyStepAction(Last, qm_onboarding::ACTION_NEXT, MainCount);
	EXPECT_TRUE(Finish.m_Close);

	const auto BackFromLast = qm_onboarding::ApplyStepAction(Last, qm_onboarding::ACTION_BACK, MainCount);
	EXPECT_EQ(BackFromLast.m_Step, Last - 1);
	EXPECT_FALSE(BackFromLast.m_Close);

	const auto CloseFromMiddle = qm_onboarding::ApplyStepAction(2, qm_onboarding::ACTION_CLOSE, MainCount);
	EXPECT_TRUE(CloseFromMiddle.m_Close);
	EXPECT_EQ(CloseFromMiddle.m_Step, 2);

	const auto Unchanged = qm_onboarding::ApplyStepAction(3, qm_onboarding::ACTION_NONE, MainCount);
	EXPECT_EQ(Unchanged.m_Step, 3);
	EXPECT_FALSE(Unchanged.m_Close);

	const int SettingsCount = qm_onboarding::StepCount(qm_onboarding::TOUR_SETTINGS);
	EXPECT_GT(SettingsCount, 1);
	const auto SettingsFinish = qm_onboarding::ApplyStepAction(SettingsCount - 1, qm_onboarding::ACTION_NEXT, SettingsCount);
	EXPECT_TRUE(SettingsFinish.m_Close);
	EXPECT_EQ(qm_onboarding::ApplyStepAction(SettingsCount - 1, qm_onboarding::ACTION_BACK, SettingsCount).m_Step, SettingsCount - 2);
}

TEST(QmOnboardingLayout, SettingsTourCoversSidebarSearchAndCardsWithAnchors)
{
	const CUIRect Viewport{0.0f, 0.0f, 1280.0f, 720.0f};
	qm_onboarding::SAnchors Anchors;
	Anchors.Set(qm_onboarding::TARGET_SETTINGS_SIDEBAR, {Viewport.x + 24.0f, Viewport.y + 60.0f, 220.0f, 600.0f});
	Anchors.Set(qm_onboarding::TARGET_SETTINGS_SEARCH_INPUT, {Viewport.x + 300.0f, Viewport.y + 120.0f, 600.0f, 44.0f});
	Anchors.Set(qm_onboarding::TARGET_SETTINGS_SEARCH_RESULTS, {Viewport.x + 300.0f, Viewport.y + 200.0f, 700.0f, 420.0f});
	Anchors.Set(qm_onboarding::TARGET_SETTINGS_SEARCH_LOCATE, {Viewport.x + 900.0f, Viewport.y + 220.0f, 90.0f, 28.0f});

	bool SawSidebar = false;
	bool SawSearch = false;
	const int StepCount = qm_onboarding::StepCount(qm_onboarding::TOUR_SETTINGS);
	ASSERT_EQ(StepCount, 5);
	const qm_onboarding::SStepDef *pSteps = qm_onboarding::TourSteps(qm_onboarding::TOUR_SETTINGS);
	for(int Step = 0; Step < StepCount; ++Step)
	{
		const qm_onboarding::SStepDef &Def = pSteps[Step];
		EXPECT_EQ(Def.m_Page, qm_onboarding::PAGE_SETTINGS);
		SawSidebar = SawSidebar || Def.m_Target == qm_onboarding::TARGET_SETTINGS_SIDEBAR;
		SawSearch = SawSearch || Def.m_Target == qm_onboarding::TARGET_SETTINGS_SEARCH_INPUT || Def.m_Target == qm_onboarding::TARGET_SETTINGS_SEARCH_LOCATE;
		const CUIRect *pTarget = Anchors.Get(Def.m_Target);
		if(Def.m_Target != qm_onboarding::TARGET_NONE)
			ASSERT_NE(pTarget, nullptr);
		const qm_onboarding::SMetrics Metrics = qm_onboarding::ResolveMetrics(Viewport);
		const float TitleHeight = qm_onboarding::LineHeight(Metrics.m_TitleSize) * 2.0f;
		const float BodyHeight = qm_onboarding::LineHeight(Metrics.m_BodySize) * 4.0f;
		const qm_onboarding::SLayout Layout = qm_onboarding::BuildLayout(Viewport, pTarget, Metrics, TitleHeight, BodyHeight);
		EXPECT_TRUE(Contains(Viewport, Layout.m_Card));
		ExpectCardChildrenValid(Layout);
		if(pTarget != nullptr)
			EXPECT_TRUE(Layout.m_HasTarget);
	}
	EXPECT_TRUE(SawSidebar);
	EXPECT_TRUE(SawSearch);
}

TEST(QmOnboardingLayout, FlowWalksEveryStepWithAnchorsAndFitsViewport)
{
	const CUIRect Viewports[] = {{0.0f, 0.0f, 1280.0f, 720.0f}, {0.0f, 0.0f, 800.0f, 600.0f}};
	for(const CUIRect &Viewport : Viewports)
	{
		qm_onboarding::SAnchors Anchors;
		Anchors.Set(qm_onboarding::TARGET_START_PLAY, {Viewport.w * 0.3f, Viewport.h * 0.82f, Viewport.w * 0.4f, Viewport.h * 0.06f});
		Anchors.Set(qm_onboarding::TARGET_START_SETTINGS, {Viewport.w * 0.3f, Viewport.h * 0.75f, Viewport.w * 0.4f, Viewport.h * 0.06f});
		Anchors.Set(qm_onboarding::TARGET_START_TUTORIAL, {Viewport.x + 10.0f, Viewport.y + Viewport.h - 80.0f, 100.0f, 20.0f});
		Anchors.Set(qm_onboarding::TARGET_BROWSER_SEARCH, {Viewport.x + 20.0f, Viewport.y + Viewport.h - 90.0f, Viewport.w * 0.35f, 26.0f});
		Anchors.Set(qm_onboarding::TARGET_BROWSER_FILTERS, {Viewport.x + Viewport.w - 340.0f, Viewport.y + 100.0f, 320.0f, 360.0f});
		Anchors.Set(qm_onboarding::TARGET_BROWSER_LIST, {Viewport.x + 20.0f, Viewport.y + 60.0f, Viewport.w * 0.6f, Viewport.h * 0.65f});

		int Step = 0;
		int ForwardTransitions = 0;
		for(;;)
		{
			const qm_onboarding::SStepDef &Def = qm_onboarding::TOURS[qm_onboarding::TOUR_MAIN].m_pSteps[Step];
			const CUIRect *pTarget = Anchors.Get(Def.m_Target);
			if(Def.m_Target != qm_onboarding::TARGET_NONE)
				EXPECT_NE(pTarget, nullptr);
			const qm_onboarding::SMetrics Metrics = qm_onboarding::ResolveMetrics(Viewport);
			const float TitleHeight = qm_onboarding::LineHeight(Metrics.m_TitleSize);
			const float BodyHeight = qm_onboarding::LineHeight(Metrics.m_BodySize) * 3.0f;
			const qm_onboarding::SLayout Layout = qm_onboarding::BuildLayout(Viewport, pTarget, Metrics, TitleHeight, BodyHeight);
			EXPECT_TRUE(Contains(Viewport, Layout.m_Card));
			ExpectCardChildrenValid(Layout);
			if(pTarget != nullptr)
			{
				EXPECT_TRUE(Layout.m_HasTarget);
				EXPECT_TRUE(Contains(Viewport, Layout.m_Highlight));
			}

			const qm_onboarding::SStepTransition Transition = qm_onboarding::ApplyStepAction(Step, qm_onboarding::ACTION_NEXT, qm_onboarding::StepCount(qm_onboarding::TOUR_MAIN));
			if(Transition.m_Close)
				break;
			EXPECT_EQ(Transition.m_Step, Step + 1);
			Step = Transition.m_Step;
			++ForwardTransitions;
			if(ForwardTransitions > qm_onboarding::StepCount(qm_onboarding::TOUR_MAIN))
				break;
		}
		EXPECT_EQ(Step, qm_onboarding::StepCount(qm_onboarding::TOUR_MAIN) - 1);
		EXPECT_EQ(ForwardTransitions, qm_onboarding::StepCount(qm_onboarding::TOUR_MAIN) - 1);

		int Back = Step;
		while(Back > 0)
		{
			const qm_onboarding::SStepTransition Transition = qm_onboarding::ApplyStepAction(Back, qm_onboarding::ACTION_BACK, qm_onboarding::StepCount(qm_onboarding::TOUR_MAIN));
			EXPECT_FALSE(Transition.m_Close);
			EXPECT_EQ(Transition.m_Step, Back - 1);
			Back = Transition.m_Step;
			const qm_onboarding::SStepDef &Def = qm_onboarding::TOURS[qm_onboarding::TOUR_MAIN].m_pSteps[Back];
			if(Def.m_Target != qm_onboarding::TARGET_NONE)
				EXPECT_NE(Anchors.Get(Def.m_Target), nullptr);
		}
		const qm_onboarding::SStepTransition BackHome = qm_onboarding::ApplyStepAction(0, qm_onboarding::ACTION_BACK, qm_onboarding::StepCount(qm_onboarding::TOUR_MAIN));
		EXPECT_TRUE(BackHome.m_Close);
	}
}

TEST(QmOnboardingLayout, InterpolatedRectsAndDimFollowTransitionAmount)
{
	const CUIRect Viewport{0.0f, 0.0f, 1280.0f, 720.0f};
	const CUIRect From{100.0f, 120.0f, 200.0f, 80.0f};
	const CUIRect To{500.0f, 320.0f, 400.0f, 160.0f};
	const CUIRect Middle = qm_onboarding::InterpolateRect(From, To, 0.5f);
	EXPECT_FLOAT_EQ(Middle.x, 300.0f);
	EXPECT_FLOAT_EQ(Middle.y, 220.0f);
	EXPECT_FLOAT_EQ(Middle.w, 300.0f);
	EXPECT_FLOAT_EQ(Middle.h, 120.0f);
	EXPECT_FLOAT_EQ(qm_onboarding::InterpolateRect(From, To, -2.0f).x, From.x);
	EXPECT_FLOAT_EQ(qm_onboarding::InterpolateRect(From, To, 3.0f).x, To.x);

	CUIRect aDim[4]{};
	qm_onboarding::BuildDimRects(Viewport, Middle, aDim);
	float DimArea = 0.0f;
	for(const CUIRect &Dim : aDim)
	{
		EXPECT_TRUE(Contains(Viewport, Dim));
		EXPECT_LE(qm_onboarding::OverlapArea(Dim, Middle), 0.01f);
		DimArea += Dim.w * Dim.h;
	}
	EXPECT_NEAR(DimArea + Middle.w * Middle.h, Viewport.w * Viewport.h, 1.0f);

	qm_onboarding::SAnimState Anim;
	Anim.m_Serial = 7;
	Anim.m_Tour = 1;
	Anim.m_HasLastCard = true;
	Anim.Reset();
	EXPECT_EQ(Anim.m_Serial, 7);
	EXPECT_EQ(Anim.m_Tour, -1);
	EXPECT_FALSE(Anim.m_HasLastCard);
}

TEST(QmOnboardingLayout, AnchorsRejectInvalidRectsAndResetCleanly)
{
	qm_onboarding::SAnchors Anchors;
	EXPECT_EQ(Anchors.Get(qm_onboarding::TARGET_START_PLAY), nullptr);

	const CUIRect Valid{10.0f, 20.0f, 100.0f, 30.0f};
	Anchors.Set(qm_onboarding::TARGET_START_PLAY, Valid);
	ASSERT_NE(Anchors.Get(qm_onboarding::TARGET_START_PLAY), nullptr);
	EXPECT_FLOAT_EQ(Anchors.Get(qm_onboarding::TARGET_START_PLAY)->w, Valid.w);

	Anchors.Set(qm_onboarding::TARGET_START_SETTINGS, CUIRect{0.0f, 0.0f, 0.0f, 30.0f});
	EXPECT_EQ(Anchors.Get(qm_onboarding::TARGET_START_SETTINGS), nullptr);

	Anchors.Reset();
	EXPECT_EQ(Anchors.Get(qm_onboarding::TARGET_START_PLAY), nullptr);
}
