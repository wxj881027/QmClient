#include <game/client/QmUi/QmSearchHeader.h>

#include <gtest/gtest.h>

#include <set>
#include <string_view>

TEST(QmSearchHeader, RepeatedFramesKeepTheSameSplash)
{
	qm_search_header::CSession Session;
	Session.Enter(1, 3, 0);
	const char *pFirst = Session.Text();
	Session.Enter(1, 8, 0);
	EXPECT_STREQ(Session.Text(), pFirst);
	EXPECT_FALSE(Session.NeedsEntry(1));
}

TEST(QmSearchHeader, NewDisplayCycleExcludesPreviousSplash)
{
	for(int Choice = 0; Choice < qm_search_header::NUM_SPLASHES; ++Choice)
	{
		qm_search_header::CSession Session;
		Session.Enter(1, Choice, 0);
		const char *pFirst = Session.Text();
		Session.Enter(2, Choice, 0);
		EXPECT_STRNE(Session.Text(), pFirst) << Choice;
	}
}

TEST(QmSearchHeader, ClosingAndReopeningChangesSplashEvenInSameCycle)
{
	qm_search_header::CSession Session;
	Session.Enter(1, 0, 0);
	const char *pFirst = Session.Text();
	Session.Leave();
	EXPECT_TRUE(Session.NeedsEntry(1));
	Session.Enter(1, 0, 0);
	EXPECT_STRNE(Session.Text(), pFirst);
}

TEST(QmSearchHeader, EveryPlaceholderCanBeSelectedOnFirstEntry)
{
	for(int Choice = 0; Choice < qm_search_header::NUM_SEARCH_PLACEHOLDERS; ++Choice)
	{
		SCOPED_TRACE(Choice);
		qm_search_header::CSession Session;
		EXPECT_EQ(Session.PlaceholderChoiceCount(), qm_search_header::NUM_SEARCH_PLACEHOLDERS);
		Session.Enter(1, 0, 0, Choice);
		EXPECT_STREQ(Session.Placeholder(), qm_search_header::SEARCH_PLACEHOLDERS[Choice]);
		EXPECT_STRNE(Session.Placeholder(), "");
	}
}

TEST(QmSearchHeader, TabAcceptsOnlyTheVisiblePlaceholderOnBlankInput)
{
	qm_search_header::CSession Session;
	Session.Enter(1, 0, 0, 3);
	const char *apEmpty[] = {nullptr, ""};
	for(const char *pBlank : apEmpty)
	{
		EXPECT_EQ(Session.PlaceholderForAccept(pBlank, false), nullptr);
		EXPECT_STREQ(Session.PlaceholderForAccept(pBlank, true), Session.Placeholder());
	}
	for(const char *pQuery : {" ", "　", " \t　", "地图", "　我的搜索  ", Session.Placeholder()})
	{
		SCOPED_TRACE(pQuery);
		EXPECT_EQ(Session.PlaceholderForAccept(pQuery, true), nullptr);
	}
}

TEST(QmSearchHeader, ClearingAndResubmittingUsesTheCurrentlyDisplayedPlaceholder)
{
	qm_search_header::CSession Session;
	Session.Enter(1, 0, 0, 5);
	const char *pFirstQuery = Session.PlaceholderForAccept("", true);
	ASSERT_STREQ(pFirstQuery, Session.Placeholder());
	Session.Enter(2, 0, 0, 5);
	EXPECT_EQ(Session.PlaceholderForAccept(pFirstQuery, true), nullptr);
	const char *pNextQuery = Session.PlaceholderForAccept("", true);
	EXPECT_STREQ(pNextQuery, Session.Placeholder());
	EXPECT_STRNE(pNextQuery, pFirstQuery);
}

TEST(QmSearchHeader, RepeatedFramesKeepTheSamePlaceholder)
{
	qm_search_header::CSession Session;
	Session.Enter(1, 0, 0, 2);
	const char *pFirst = Session.Placeholder();
	Session.Enter(1, 0, 0, 5);
	EXPECT_STREQ(Session.Placeholder(), pFirst);
}

TEST(QmSearchHeader, NewCycleCanSelectEveryPlaceholderExceptThePreviousOne)
{
	for(int Previous = 0; Previous < qm_search_header::NUM_SEARCH_PLACEHOLDERS; ++Previous)
	{
		SCOPED_TRACE(Previous);
		qm_search_header::CSession FirstEntry;
		FirstEntry.Enter(1, 0, 0, Previous);
		const int ChoiceCount = FirstEntry.PlaceholderChoiceCount();
		ASSERT_EQ(ChoiceCount, qm_search_header::NUM_SEARCH_PLACEHOLDERS - 1);
		std::set<std::string_view> Selected;
		for(int Choice = 0; Choice < ChoiceCount; ++Choice)
		{
			SCOPED_TRACE(Choice);
			auto Session = FirstEntry;
			Session.Enter(2, 0, 0, Choice);
			EXPECT_STRNE(Session.Placeholder(), FirstEntry.Placeholder());
			EXPECT_TRUE(Selected.insert(Session.Placeholder()).second);
		}
	}
}

TEST(QmSearchHeader, ClosingAndReopeningChangesPlaceholderEvenInSameCycle)
{
	qm_search_header::CSession Session;
	Session.Enter(1, 0, 0, 0);
	const char *pFirst = Session.Placeholder();
	Session.Leave();
	Session.Enter(1, 0, 0, 0);
	EXPECT_STRNE(Session.Placeholder(), pFirst);
}

TEST(QmSearchHeader, EmptySearchAnchorsLogoAtQuarterAndInputCardAtHalf)
{
	const CUIRect Viewport{20.0f, 30.0f, 900.0f, 600.0f};
	for(int Image = 0; Image < qm_search_header::NUM_LOGOS; ++Image)
	{
		SCOPED_TRACE(Image);
		const auto Layout = qm_search_header::Layout(Viewport, 100.0f, 1.0f, Image);
		ASSERT_GT(Layout.m_Logo.h, 0.0f);
		EXPECT_FLOAT_EQ(Layout.m_Logo.x + Layout.m_Logo.w * 0.5f, Viewport.x + Viewport.w * 0.5f);
		EXPECT_NEAR(Layout.m_Logo.y + Layout.m_Logo.h * 0.5f, Viewport.y + Viewport.h * 0.25f, 0.001f);
		EXPECT_FLOAT_EQ(Layout.m_InputOffsetY + 50.0f, Viewport.h * 0.5f);
		EXPECT_LT(Layout.m_Logo.y + Layout.m_Logo.h, Layout.m_Subtitle.y);
		EXPECT_LT(Layout.m_Subtitle.y + Layout.m_Subtitle.h, Viewport.y + Layout.m_InputOffsetY);
	}
}

TEST(QmSearchHeader, ChangingInputCardHeightKeepsItsCenterAtHalf)
{
	const CUIRect Viewport{20.0f, 30.0f, 900.0f, 600.0f};
	const float aInputHeights[] = {40.0f, 100.0f, 140.0f};
	for(const float InputHeight : aInputHeights)
	{
		SCOPED_TRACE(InputHeight);
		const auto Layout = qm_search_header::Layout(Viewport, InputHeight, 1.0f, 0);
		ASSERT_GT(Layout.m_Logo.h, 0.0f);
		EXPECT_NEAR(Layout.m_Logo.y + Layout.m_Logo.h * 0.5f, Viewport.y + Viewport.h * 0.25f, 0.001f);
		EXPECT_FLOAT_EQ(Layout.m_InputOffsetY + InputHeight * 0.5f, Viewport.h * 0.5f);
		EXPECT_LT(Layout.m_Subtitle.y + Layout.m_Subtitle.h, Viewport.y + Layout.m_InputOffsetY);
	}
}

TEST(QmSearchHeader, LargeScaleKeepsQuarterAndHalfAnchorsWhenSpaceAllows)
{
	const CUIRect Viewport{20.0f, 30.0f, 1400.0f, 1200.0f};
	const auto Layout = qm_search_header::Layout(Viewport, 240.0f, 2.0f, 1);
	ASSERT_GT(Layout.m_Logo.h, 0.0f);
	EXPECT_NEAR(Layout.m_Logo.y + Layout.m_Logo.h * 0.5f, Viewport.y + Viewport.h * 0.25f, 0.001f);
	EXPECT_FLOAT_EQ(Layout.m_InputOffsetY + 120.0f, Viewport.h * 0.5f);
	EXPECT_LT(Layout.m_Subtitle.y + Layout.m_Subtitle.h, Viewport.y + Layout.m_InputOffsetY);
}

TEST(QmSearchHeader, SmallViewportAndLargeScaleKeepHeaderInsideViewport)
{
	const CUIRect Viewport{20.0f, 30.0f, 180.0f, 260.0f};
	const auto Layout = qm_search_header::Layout(Viewport, 120.0f, 2.0f, 0);
	EXPECT_GT(Layout.m_Logo.h, 0.0f);
	EXPECT_GE(Layout.m_Logo.x, Viewport.x);
	EXPECT_GE(Layout.m_Logo.y, Viewport.y);
	EXPECT_LE(Layout.m_Logo.x + Layout.m_Logo.w, Viewport.x + Viewport.w);
	EXPECT_LT(Layout.m_Logo.y + Layout.m_Logo.h, Layout.m_Subtitle.y);
	EXPECT_LT(Layout.m_Subtitle.y + Layout.m_Subtitle.h, Viewport.y + Layout.m_InputOffsetY);
	EXPECT_LE(Layout.m_InputOffsetY + 120.0f, Viewport.h);
}

TEST(QmSearchHeader, VeryShortViewportReservesSpaceForInput)
{
	const auto Layout = qm_search_header::Layout({0.0f, 0.0f, 200.0f, 130.0f}, 100.0f, 1.0f, 0);
	EXPECT_FLOAT_EQ(Layout.m_Logo.h, 0.0f);
	EXPECT_FLOAT_EQ(Layout.m_InputOffsetY, 15.0f);
}

TEST(QmSearchHeader, EveryImageCanBeSelectedIndependentlyOfSplash)
{
	for(int Image = 0; Image < qm_search_header::NUM_LOGOS; ++Image)
	{
		qm_search_header::CSession Session;
		Session.Enter(1, 0, Image);
		EXPECT_EQ(Session.LogoIndex(), Image);
		EXPECT_STREQ(Session.Text(), qm_search_header::SPLASHES[0]);
	}
}

TEST(QmSearchHeader, RepeatedFramesKeepTheSameImage)
{
	qm_search_header::CSession Session;
	Session.Enter(1, 0, 2);
	Session.Enter(1, 4, 0);
	EXPECT_EQ(Session.LogoIndex(), 2);
}

TEST(QmSearchHeader, ReenteringSelectsAnotherImage)
{
	qm_search_header::CSession Session;
	Session.Enter(1, 0, 0);
	Session.Enter(2, 0, 1);
	EXPECT_EQ(Session.LogoIndex(), 1);
	Session.Leave();
	Session.Enter(2, 0, 2);
	EXPECT_EQ(Session.LogoIndex(), 2);
}

TEST(QmSearchHeader, EachImageKeepsItsVisibleArtworkAspectRatio)
{
	const float aExpectedAspects[] = {1505.0f / 497.0f, 1505.0f / 634.0f, 1285.0f / 431.0f};
	for(int Image = 0; Image < qm_search_header::NUM_LOGOS; ++Image)
	{
		const auto Layout = qm_search_header::Layout({0.0f, 0.0f, 600.0f, 400.0f}, 100.0f, 1.0f, Image);
		ASSERT_GT(Layout.m_Logo.h, 0.0f);
		EXPECT_EQ(Layout.m_LogoIndex, Image);
		EXPECT_NEAR(Layout.m_Logo.w / Layout.m_Logo.h, aExpectedAspects[Image], 0.001f) << Image;
	}
}

TEST(QmSearchHeader, SubtitleUsesMiddleSeventyPercentOfViewport)
{
	for(const float Width : {180.0f, 900.0f, 1400.0f})
	{
		SCOPED_TRACE(Width);
		const CUIRect Viewport{20.0f, 30.0f, Width, 600.0f};
		const auto Layout = qm_search_header::Layout(Viewport, 100.0f, 1.0f, 0);
		ASSERT_GT(Layout.m_Subtitle.h, 0.0f);
		EXPECT_FLOAT_EQ(Layout.m_Subtitle.w, Width * 0.7f);
		EXPECT_NEAR(Layout.m_Subtitle.x - Viewport.x, Width * 0.15f, 0.001f);
		EXPECT_NEAR(Layout.m_Subtitle.x + Layout.m_Subtitle.w * 0.5f, Viewport.x + Width * 0.5f, 0.001f);
	}
}

TEST(QmSearchHeader, MultilineSubtitleReservesHeightBeforeInput)
{
	for(const float Scale : {1.0f, 2.0f})
	{
		SCOPED_TRACE(Scale);
		const CUIRect Viewport{20.0f, 30.0f, 900.0f, 600.0f * Scale};
		const float TextHeight = 80.0f * Scale;
		const float InputHeight = 100.0f * Scale;
		const auto Layout = qm_search_header::Layout(Viewport, InputHeight, Scale, 0, TextHeight);
		ASSERT_GT(Layout.m_Logo.h, 0.0f);
		EXPECT_FLOAT_EQ(Layout.m_Subtitle.h, TextHeight);
		EXPECT_GT(Layout.m_Subtitle.y, Layout.m_Logo.y + Layout.m_Logo.h);
		EXPECT_LT(Layout.m_Subtitle.y + Layout.m_Subtitle.h, Viewport.y + Layout.m_InputOffsetY);
		EXPECT_LE(Layout.m_InputOffsetY + InputHeight, Viewport.h);
	}
}

TEST(QmSearchHeader, WrappingSubtitleKeepsLogoSizeAndMovesInputBelowText)
{
	const CUIRect Viewport{20.0f, 30.0f, 900.0f, 600.0f};
	const float InputHeight = 100.0f;
	for(int Image = 0; Image < qm_search_header::NUM_LOGOS; ++Image)
	{
		SCOPED_TRACE(Image);
		const auto SingleLine = qm_search_header::Layout(Viewport, InputHeight, 1.0f, Image);
		for(const float TextHeight : {50.0f, 80.0f, 300.0f})
		{
			SCOPED_TRACE(TextHeight);
			const auto Wrapped = qm_search_header::Layout(Viewport, InputHeight, 1.0f, Image, TextHeight);
			EXPECT_FLOAT_EQ(Wrapped.m_Logo.w, SingleLine.m_Logo.w);
			EXPECT_FLOAT_EQ(Wrapped.m_Logo.h, SingleLine.m_Logo.h);
			EXPECT_GE(Wrapped.m_Logo.y, Viewport.y);
			EXPECT_LT(Wrapped.m_Logo.y + Wrapped.m_Logo.h, Wrapped.m_Subtitle.y);
			EXPECT_FLOAT_EQ(Wrapped.m_Subtitle.h, TextHeight);
			EXPECT_LT(Wrapped.m_Subtitle.y + TextHeight, Viewport.y + Wrapped.m_InputOffsetY);
			EXPECT_GT(Wrapped.m_InputOffsetY, SingleLine.m_InputOffsetY);
			EXPECT_LE(Wrapped.m_InputOffsetY + InputHeight, Viewport.h);
		}
	}
}

TEST(QmSearchHeader, GlobalSearchLayoutCentersHeroFieldAndDocksResultsAboveComposer)
{
	const CUIRect Viewport{20.0f, 30.0f, 900.0f, 600.0f};
	const float BodySize = 20.0f;
	const auto Hero = qm_search_header::ResolveGlobalSearchLayout(Viewport, BodySize, 1.0f, false, 220.0f);
	EXPECT_FALSE(Hero.m_Docked);
	EXPECT_FLOAT_EQ(Hero.m_Field.y, Viewport.y + 220.0f);
	EXPECT_FLOAT_EQ(Hero.m_Field.x + Hero.m_Field.w * 0.5f, Viewport.x + Viewport.w * 0.5f);
	EXPECT_FLOAT_EQ(Hero.m_Field.h, 60.0f);
	EXPECT_FLOAT_EQ(Hero.m_ResultsViewport.h, 0.0f);

	const auto Docked = qm_search_header::ResolveGlobalSearchLayout(Viewport, BodySize, 1.0f, true);
	EXPECT_TRUE(Docked.m_Docked);
	EXPECT_FLOAT_EQ(Docked.m_Field.x + Docked.m_Field.w * 0.5f, Viewport.x + Viewport.w * 0.5f);
	EXPECT_FLOAT_EQ(Docked.m_Field.y + Docked.m_Field.h + ui_token::global_search::DOCKED_BOTTOM_MARGIN, Viewport.y + Viewport.h);
	EXPECT_FLOAT_EQ(Docked.m_ResultsViewport.y, Viewport.y);
	EXPECT_FLOAT_EQ(Docked.m_ResultsViewport.h + ui_token::global_search::RESULTS_GAP + Docked.m_Field.h + ui_token::global_search::DOCKED_BOTTOM_MARGIN, Viewport.h);
	EXPECT_LE(Docked.m_ResultsViewport.y + Docked.m_ResultsViewport.h, Docked.m_Field.y);
}

TEST(QmSearchHeader, GlobalSearchFieldNeverExceedsNarrowViewport)
{
	const CUIRect Viewport{10.0f, 20.0f, 180.0f, 260.0f};
	for(const bool Docked : {false, true})
	{
		SCOPED_TRACE(Docked);
		const auto Layout = qm_search_header::ResolveGlobalSearchLayout(Viewport, 20.0f, 2.0f, Docked, 80.0f);
		EXPECT_FLOAT_EQ(Layout.m_Field.w, Viewport.w);
		EXPECT_GE(Layout.m_Field.x, Viewport.x);
		EXPECT_LE(Layout.m_Field.x + Layout.m_Field.w, Viewport.x + Viewport.w + 0.001f);
		EXPECT_GE(Layout.m_Field.y, Viewport.y);
		EXPECT_LE(Layout.m_Field.y + Layout.m_Field.h, Viewport.y + Viewport.h + 0.001f);
	}
}

TEST(QmSearchHeader, SearchHintKeepsSuggestionAndTabChipInsideTheField)
{
	const CUIRect Content{100.0f, 40.0f, 500.0f, 60.0f};
	const auto Hint = qm_search_header::ResolveSearchHintLayout(Content, 180.0f, 48.0f, 36.0f, 28.0f, 1.0f);
	EXPECT_FLOAT_EQ(Hint.m_Suggestion.x, Content.x);
	EXPECT_FLOAT_EQ(Hint.m_Key.x, Content.x + 180.0f + ui_token::global_search::HINT_GAP);
	EXPECT_GE(Hint.m_Key.x, Hint.m_Suggestion.x + Hint.m_Suggestion.w);
	EXPECT_LE(Hint.m_Action.x + Hint.m_Action.w, Content.x + Content.w + 0.001f);
	EXPECT_GE(Hint.m_Key.y, Content.y);
	EXPECT_LE(Hint.m_Key.y + Hint.m_Key.h, Content.y + Content.h);
}

TEST(QmSearchHeader, LongSuggestionLeavesTheTabChipVisible)
{
	const CUIRect Content{100.0f, 40.0f, 300.0f, 60.0f};
	const auto Hint = qm_search_header::ResolveSearchHintLayout(Content, 900.0f, 48.0f, 36.0f, 28.0f, 1.0f);
	EXPECT_LT(Hint.m_Suggestion.w, Content.w);
	EXPECT_GE(Hint.m_Key.x, Content.x);
	EXPECT_LE(Hint.m_Key.x + Hint.m_Key.w, Content.x + Content.w + 0.001f);
	EXPECT_LE(Hint.m_Action.x + Hint.m_Action.w, Content.x + Content.w + 0.001f);
}
