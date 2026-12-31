#include <game/client/QmUi/SettingsCardDeckLogic.h>
#include <game/client/QmUi/cards/QmCardCatalogSkinMetrics.h>
#include <game/client/QmUi/cards/QmCardCatalogTeeMetrics.h>
#include <game/client/components/freeze_overlay.h>
#include <game/client/components/freezebars.h>

#include <gtest/gtest.h>

namespace
{
	void ExpectInside(const CUIRect &Outer, const CUIRect &Inner)
	{
		EXPECT_GE(Inner.w, 0.0f);
		EXPECT_GT(Inner.h, 0.0f);
		EXPECT_GE(Inner.x, Outer.x - 0.01f);
		EXPECT_GE(Inner.y, Outer.y - 0.01f);
		EXPECT_LE(Inner.x + Inner.w, Outer.x + Outer.w + 0.01f);
		EXPECT_LE(Inner.y + Inner.h, Outer.y + Outer.h + 0.01f);
	}

	void ExpectSeparate(const CUIRect &First, const CUIRect &Second)
	{
		EXPECT_TRUE(First.x + First.w <= Second.x + 0.01f || Second.x + Second.w <= First.x + 0.01f ||
			    First.y + First.h <= Second.y + 0.01f || Second.y + Second.h <= First.y + 0.01f);
	}
}

TEST(SettingsTeeLayout, EditorControlsStayInsideMeasuredHeightWithoutOverlapping)
{
	for(const float Width : {200.0f, 320.0f, 540.0f, 699.0f, 700.0f, 1000.0f})
	{
		SCOPED_TRACE(Width);
		const SSettingsContentMetrics Metrics = ResolveSettingsContentMetrics(Width);
		for(const bool Colors : {false, true})
		{
			SCOPED_TRACE(Colors);
			const auto Layout = ResolveSettingsTeeEditorLayout({10.0f, 20.0f, Width, 0.0f}, Metrics, Colors);
			const CUIRect Bounds{10.0f, 20.0f, Width, Layout.m_Height};
			std::vector<CUIRect> vControls{Layout.m_aPreviews[0], Layout.m_aPreviews[1], Layout.m_EyesLabel,
				Layout.m_Identity, Layout.m_SkinLabel, Layout.m_SkinInput, Layout.m_RandomSkin,
				Layout.m_Eyes, Layout.m_CustomColors, Layout.m_RandomColors};
			vControls.insert(vControls.end(), Layout.m_aSkinTransfers.begin(), Layout.m_aSkinTransfers.end());
			if(Colors)
			{
				vControls.push_back(Layout.m_Colors.m_BodyGroup);
				vControls.push_back(Layout.m_Colors.m_FeetGroup);
			}
			for(size_t Index = 0; Index < vControls.size(); ++Index)
			{
				SCOPED_TRACE(Index);
				ExpectInside(Bounds, vControls[Index]);
				for(size_t Other = Index + 1; Other < vControls.size(); ++Other)
					ExpectSeparate(vControls[Index], vControls[Other]);
			}
			EXPECT_FLOAT_EQ(Layout.m_aPreviews[0].w, Layout.m_aPreviews[1].w);
			EXPECT_FLOAT_EQ(Layout.m_aPreviews[0].h, Layout.m_aPreviews[1].h);
			const auto Eyes = ResolveSettingsTeeEmoteSliderLayout(Layout.m_Eyes, Metrics);
			ExpectInside(Layout.m_Eyes, Eyes.m_TrackRect);
			ExpectSeparate(Eyes.m_TrackRect, Layout.m_CustomColors);
		}
	}
}

TEST(SettingsTeeLayout, PreviewHeadingClearsRoundedCornersAndReservesTheSkinNameLine)
{
	for(const float Scale : {0.75f, 1.0f, 1.5f})
	{
		SSettingsContentMetrics Metrics;
		Metrics.m_UiScale = Scale;
		Metrics.m_LineHeight *= Scale;
		Metrics.m_LineSpacing *= Scale;
		for(const float Width : {80.0f, 160.0f, 360.0f})
		{
			const CUIRect Preview{10.0f, 20.0f, Width * Scale, 112.0f * Scale};
			const auto Layout = ResolveSettingsTeePreviewLayout(Preview, Metrics, Scale);
			ExpectInside(Preview, Layout.m_Heading);
			ExpectInside(Preview, Layout.m_Flag);
			ExpectInside(Preview, Layout.m_Tee);
			ExpectInside(Preview, Layout.m_SkinName);
			ExpectSeparate(Layout.m_Heading, Layout.m_Flag);
			ExpectSeparate(Layout.m_Heading, Layout.m_Tee);
			ExpectSeparate(Layout.m_Tee, Layout.m_SkinName);
			EXPECT_GE(Layout.m_Heading.y - Preview.y, ui_token::settings::CARD_PADDING * Scale);
			EXPECT_GE(Layout.m_Heading.x - Preview.x, Layout.m_Radius * 0.3f);
			EXPECT_LT(Layout.m_Radius, std::min(Preview.w, Preview.h) * 0.5f);
			EXPECT_FLOAT_EQ(Layout.m_SkinName.h, Metrics.m_LineHeight);
		}
	}
}

TEST(SettingsTeeLayout, WideEditorUsesAvailableWidthAndNarrowEditorStacksFields)
{
	const SSettingsContentMetrics Metrics;
	const auto Narrow = ResolveSettingsTeeEditorLayout({0.0f, 0.0f, 320.0f, 0.0f}, Metrics, false);
	const auto Wide = ResolveSettingsTeeEditorLayout({0.0f, 0.0f, 900.0f, 0.0f}, Metrics, false);
	EXPECT_GE(Narrow.m_Identity.y, Narrow.m_aPreviews[0].y + Narrow.m_aPreviews[0].h);
	EXPECT_GT(Wide.m_Identity.x, Wide.m_aPreviews[1].x + Wide.m_aPreviews[1].w);
	EXPECT_LT(Wide.m_Height, Narrow.m_Height);
	EXPECT_TRUE(Narrow.m_StackIdentity);
	const auto Identity = ResolveSettingsTeeIdentityFieldsLayout(Narrow.m_Identity, Metrics, true);
	EXPECT_GE(Identity.m_ClanInput.y, Identity.m_NameInput.y + Identity.m_NameInput.h);
	ExpectInside(Narrow.m_Identity, Identity.m_NameInput);
	ExpectInside(Narrow.m_Identity, Identity.m_ClanInput);
	ExpectInside(Narrow.m_Identity, Identity.m_FlagButton);
	EXPECT_FLOAT_EQ(Identity.m_FlagButton.y, Identity.m_NameInput.y);
	EXPECT_FLOAT_EQ(Identity.m_FlagButton.y + Identity.m_FlagButton.h, Identity.m_ClanInput.y + Identity.m_ClanInput.h);
	EXPECT_LE(Identity.m_NameInput.x + Identity.m_NameInput.w, Identity.m_FlagButton.x);
	EXPECT_LE(Identity.m_ClanInput.x + Identity.m_ClanInput.w, Identity.m_FlagButton.x);
}

TEST(SettingsTeeLayout, TransferButtonsStayBetweenPreviewsAtDifferentWidthsAndScales)
{
	for(const float Scale : {0.8f, 1.0f, 1.5f})
	{
		SCOPED_TRACE(Scale);
		for(const float Width : {200.0f, 540.0f, 900.0f})
		{
			SCOPED_TRACE(Width);
			SSettingsContentMetrics Metrics;
			Metrics.m_UiScale = Scale;
			Metrics.m_LineHeight *= Scale;
			Metrics.m_InputHeight *= Scale;
			Metrics.m_ButtonHeight *= Scale;
			Metrics.m_LineSpacing *= Scale;
			Metrics.m_SectionGap *= Scale;
			const auto Layout = ResolveSettingsTeeEditorLayout({10.0f, 20.0f, Width * Scale, 0.0f}, Metrics, false);
			const CUIRect &Player = Layout.m_aPreviews[0];
			const CUIRect &Dummy = Layout.m_aPreviews[1];
			for(size_t Index = 0; Index < Layout.m_aSkinTransfers.size(); ++Index)
			{
				const auto &Button = Layout.m_aSkinTransfers[Index];
				EXPECT_GT(Button.x, Player.x + Player.w);
				EXPECT_LT(Button.x + Button.w, Dummy.x);
				EXPECT_GE(Button.y, Player.y);
				EXPECT_LE(Button.y + Button.h, Player.y + Player.h);
				EXPECT_FLOAT_EQ(Button.w, Button.h);
				EXPECT_FLOAT_EQ(Button.w, Metrics.m_ButtonHeight);
				if(Index > 0)
					EXPECT_GT(Button.y, Layout.m_aSkinTransfers[Index - 1].y + Button.h);
			}
		}
	}
}

TEST(SettingsTeeLayout, CustomColorsKeepBothPartsVisibleWhenResizing)
{
	const SSettingsContentMetrics Metrics;
	const auto Narrow = ResolveSettingsTeeCustomColorsLayout({0.0f, 0.0f, 320.0f, 0.0f}, true, Metrics);
	const auto Wide = ResolveSettingsTeeCustomColorsLayout({0.0f, 0.0f, 800.0f, 0.0f}, true, Metrics);
	EXPECT_GE(Narrow.m_FeetGroup.y, Narrow.m_BodyGroup.y + Narrow.m_BodyGroup.h);
	EXPECT_FLOAT_EQ(Wide.m_BodyGroup.y, Wide.m_FeetGroup.y);
	EXPECT_GT(Wide.m_FeetGroup.x, Wide.m_BodyGroup.x + Wide.m_BodyGroup.w);
	EXPECT_LT(Wide.m_Height, Narrow.m_Height);
	ExpectInside(Wide.m_BodyGroup, Wide.m_BodyControls);
	ExpectInside(Wide.m_FeetGroup, Wide.m_FeetControls);
}

TEST(SettingsTeeLayout, LibraryToolbarWrapsWithoutShrinkingIconTargets)
{
	const SSettingsContentMetrics Metrics;
	for(const float Width : {200.0f, 320.0f, 540.0f, 1000.0f})
	{
		SCOPED_TRACE(Width);
		const auto Layout = ResolveSettingsTeeToolbarLayout({10.0f, 20.0f, Width, 0.0f}, Metrics);
		const CUIRect Bounds{10.0f, 20.0f, Width, Layout.m_Height};
		ExpectInside(Bounds, Layout.m_Search);
		ExpectInside(Bounds, Layout.m_Collection);
		ExpectInside(Bounds, Layout.m_Count);
		ExpectInside(Bounds, Layout.m_FilterLabel);
		ExpectInside(Bounds, Layout.m_Filter);
		ExpectInside(Bounds, Layout.m_SortLabel);
		ExpectInside(Bounds, Layout.m_Sort);
		ExpectSeparate(Layout.m_Search, Layout.m_Collection);
		ExpectSeparate(Layout.m_Collection, Layout.m_Sort);
		ExpectSeparate(Layout.m_Collection, Layout.m_Count);
		ExpectSeparate(Layout.m_Collection, Layout.m_Filter);
		ExpectSeparate(Layout.m_Count, Layout.m_Filter);
		ExpectSeparate(Layout.m_FilterLabel, Layout.m_Filter);
		ExpectSeparate(Layout.m_SortLabel, Layout.m_Sort);
		ExpectSeparate(Layout.m_Filter, Layout.m_Sort);
		for(const auto &Tool : Layout.m_aTools)
		{
			ExpectInside(Bounds, Tool);
			ExpectSeparate(Layout.m_Search, Tool);
			EXPECT_FLOAT_EQ(Tool.w, Metrics.m_ButtonHeight);
			EXPECT_FLOAT_EQ(Tool.h, Metrics.m_ButtonHeight);
		}
	}
}

TEST(SettingsTeeLayout, WideLibraryToolbarCapsCollectionAndKeepsCountBesideIt)
{
	const SSettingsContentMetrics Metrics;
	const auto Layout = ResolveSettingsTeeToolbarLayout({10.0f, 20.0f, 1400.0f, 0.0f}, Metrics);
	EXPECT_LE(Layout.m_Collection.w, 360.0f * Metrics.m_UiScale + 0.01f);
	EXPECT_FLOAT_EQ(Layout.m_Count.y, Layout.m_Collection.y);
	EXPECT_GE(Layout.m_Count.x, Layout.m_Collection.x + Layout.m_Collection.w);
	EXPECT_FLOAT_EQ(Layout.m_Filter.y, Layout.m_Collection.y);
	EXPECT_FLOAT_EQ(Layout.m_Sort.y, Layout.m_Collection.y);
}

TEST(SettingsTeeLayout, DdStatsHintAndButtonFitBelowFiltersBeforeTheSkinGrid)
{
	const SSettingsContentMetrics Metrics;
	for(const float Width : {200.0f, 540.0f, 1000.0f})
	{
		SCOPED_TRACE(Width);
		const CUIRect View{10.0f, 20.0f, Width, 0.0f};
		auto Layout = ResolveSettingsTeeToolbarLayout(View, Metrics);
		const float FiltersHeight = Layout.m_Height;
		const vec2 TextSize{std::min(Width, 280.0f), Width < 280.0f ? Metrics.m_SmallSize * 2.0f : Metrics.m_SmallSize};
		Layout.AddDdStatsHint(View, Metrics, TextSize, 90.0f);

		const CUIRect Bounds{View.x, View.y + FiltersHeight, Width, Layout.m_Height - FiltersHeight - Metrics.m_LineSpacing};
		ExpectInside(Bounds, Layout.m_DdStatsHint);
		ExpectInside(Bounds, Layout.m_EnableDdStats);
		ExpectSeparate(Layout.m_DdStatsHint, Layout.m_EnableDdStats);
		EXPECT_GE(Layout.m_DdStatsHint.w, TextSize.x);
		EXPECT_GE(Layout.m_DdStatsHint.h, TextSize.y);
		EXPECT_FLOAT_EQ(Layout.m_EnableDdStats.h, Metrics.m_ButtonHeight);
		if(Width == 200.0f)
			EXPECT_GE(Layout.m_EnableDdStats.y, Layout.m_DdStatsHint.y + Layout.m_DdStatsHint.h);
		else
			EXPECT_FLOAT_EQ(Layout.m_EnableDdStats.y, Layout.m_DdStatsHint.y);
	}
}

TEST(SettingsTeeLayout, DrownPreviewKeepsFloorFreezeAndTeeInside)
{
	const SSettingsContentMetrics Metrics;
	for(const float Width : {220.0f, 520.0f, 900.0f})
	{
		for(const float Height : {ui_token::tee_preview::TILE_SIZE * (ui_token::tee_preview::FLOOR_ROWS + 1.0f), ui_token::tee_preview::TILE_SIZE * 6.0f})
		{
			SCOPED_TRACE(Width);
			SCOPED_TRACE(Height);
			const CUIRect View{20.0f, 40.0f, Width, Height};
			const auto Layout = ResolveSettingsTeeDrownPreviewLayout(View, Metrics);
			ExpectInside(Layout.m_Inner, Layout.m_Floor);
			ExpectInside(Layout.m_Inner, Layout.m_Freeze);
			EXPECT_FLOAT_EQ(Layout.m_Floor.w, Layout.m_Inner.w);
			EXPECT_FLOAT_EQ(Layout.m_Freeze.w, Layout.m_Inner.w);
			EXPECT_FLOAT_EQ(Layout.m_Freeze.y + Layout.m_Freeze.h, Layout.m_Floor.y);
			EXPECT_GT(Layout.m_TileSize, 0.0f);
			EXPECT_GT(Layout.m_TeeSize, 0.0f);
			EXPECT_FLOAT_EQ(Layout.m_Floor.h, ui_token::tee_preview::TILE_SIZE * ui_token::tee_preview::FLOOR_ROWS);
			EXPECT_FLOAT_EQ(Layout.m_TeeBase.x, Layout.m_Inner.x + Layout.m_Inner.w * 0.5f);
			EXPECT_GE(Layout.m_TeeBase.y, Layout.m_Inner.y);
			EXPECT_LE(Layout.m_TeeBase.y, Layout.m_Inner.y + Layout.m_Inner.h);
			EXPECT_FLOAT_EQ(Layout.m_TeeBase.y, Layout.m_Floor.y);
			EXPECT_LE(Layout.m_TeeSize, Layout.m_Freeze.h);
		}
	}
}

TEST(SettingsTeeLayout, EmptyQueueDoesNotReserveSpaceForCappedVisibleRows)
{
	const SSettingsContentMetrics Metrics;
	const auto Empty = ResolveSettingsTeeQueuePanelGeometry(Metrics, 0, 2, 400.0f);
	const auto Full = ResolveSettingsTeeQueuePanelGeometry(Metrics, 8, 2, 400.0f);
	const auto More = ResolveSettingsTeeQueuePanelGeometry(Metrics, 50, 2, 400.0f);
	EXPECT_EQ(Empty.m_VisibleQueueRows, 1);
	// 队列可见行数封顶在 token 上；空队列只占 1 行，封顶后高度不再随条目数增长。
	EXPECT_EQ(Full.m_VisibleQueueRows, ui_token::list::SKIN_QUEUE_MAX_VISIBLE_ROWS);
	EXPECT_EQ(More.m_VisibleQueueRows, ui_token::list::SKIN_QUEUE_MAX_VISIBLE_ROWS);
	EXPECT_EQ(Empty.m_VisiblePresetRows, 2);
	const float CappedQueueViewport = ResolveSettingsListViewportHeight(ui_token::list::SKIN_QUEUE_MAX_VISIBLE_ROWS, Metrics.m_ListRowHeight, ui_token::list::ROW_SPACING);
	const float SingleRowViewport = ResolveSettingsListViewportHeight(1, Metrics.m_ListRowHeight, ui_token::list::ROW_SPACING);
	EXPECT_FLOAT_EQ(Full.m_ContentHeight - Empty.m_ContentHeight, CappedQueueViewport - SingleRowViewport);
	EXPECT_FLOAT_EQ(More.m_ContentHeight, Full.m_ContentHeight);
	const auto Narrow = ResolveSettingsTeeQueuePanelGeometry(Metrics, 0, 2, 200.0f);
	EXPECT_TRUE(Narrow.m_StackInterval);
	EXPECT_FALSE(Empty.m_StackInterval);
	EXPECT_GT(Narrow.m_ContentHeight, Empty.m_ContentHeight);
}

TEST(SettingsTeeLayout, LibraryColumnsAdaptToUsableWidth)
{
	EXPECT_EQ(ResolveSettingsTeeSkinColumns(220.0f, 1.0f), 1);
	EXPECT_EQ(ResolveSettingsTeeSkinColumns(550.0f, 1.0f), 3);
	EXPECT_EQ(ResolveSettingsTeeSkinColumns(730.0f, 1.0f), 4);
	EXPECT_EQ(ResolveSettingsTeeSkinColumns(1500.0f, 1.0f), 6);
	EXPECT_EQ(ResolveSettingsTeeSkinColumns(550.0f * 0.8f, 0.8f), 3);
}

TEST(SettingsTeeLayout, LeadingCardsPreserveTheOrderOfTheRemainingColumns)
{
	const std::array<std::vector<int>, 3> Columns{{{30, 31, 32}, {10, 11}, {20}}};
	const auto Order = [&](int Leading) {
		std::vector<int> Result;
		ForEachSettingsCardDeckVisualOrder(Columns, [&](int Index, int) { Result.push_back(Index); }, Leading);
		return Result;
	};
	EXPECT_EQ(Order(0), (std::vector<int>{10, 20, 30, 11, 31, 32}));
	EXPECT_EQ(Order(2), (std::vector<int>{30, 31, 10, 20, 32, 11}));
	EXPECT_EQ(Order(-1), Order(0));
	EXPECT_EQ(Order(99), (std::vector<int>{30, 31, 32, 10, 20, 11}));
}

TEST(SettingsTeeLayout, GlowPreviewLayoutFitsTwoSlotsAcrossScalesAndNarrowWidths)
{
	for(const float Scale : {0.75f, 1.0f, 1.5f})
	{
		SCOPED_TRACE(Scale);
		SSettingsContentMetrics Metrics;
		Metrics.m_UiScale = Scale;
		Metrics.m_LineHeight = 20.0f * Scale;
		Metrics.m_SmallSize = 10.0f * Scale;
		const float Height = ResolveSettingsTeeGlowPreviewHeight(Metrics);
		ASSERT_GT(Height, 0.0f);

		for(const float Width : {120.0f * Scale, 320.0f * Scale})
		{
			const CUIRect Box{10.0f, 20.0f, Width, Height};
			const auto Layout = ResolveSettingsTeeGlowPreviewLayout(Box, Metrics);
			EXPECT_GT(Layout.m_TeeSize, 0.0f);
			EXPECT_LE(Layout.m_TeeSize, 44.0f * Scale);
			EXPECT_LT(Layout.m_aTeeCenters[0].x, Layout.m_aTeeCenters[1].x);
			for(size_t Index = 0; Index < Layout.m_aSlots.size(); ++Index)
			{
				EXPECT_GE(Layout.m_aSlots[Index].x, Box.x);
				EXPECT_LE(Layout.m_aSlots[Index].x + Layout.m_aSlots[Index].w, Box.x + Box.w + 0.01f);
				EXPECT_GE(Layout.m_aLabelRects[Index].y, Box.y);
				EXPECT_LE(Layout.m_aLabelRects[Index].y + Layout.m_aLabelRects[Index].h, Box.y + Box.h + 0.01f);
				EXPECT_GT(Layout.m_aTeeCenters[Index].y, Box.y);
				EXPECT_LT(Layout.m_aTeeCenters[Index].y, Layout.m_aLabelRects[Index].y);
			}
		}

		const auto Empty = ResolveSettingsTeeGlowPreviewLayout({0.0f, 0.0f, 0.0f, Height}, Metrics);
		EXPECT_FLOAT_EQ(Empty.m_TeeSize, 0.0f);
	}
}
TEST(SettingsTeeLayout, TimedFreezeShowsEachEnabledOverlay)
{
	for(bool ShowBar : {false, true})
		for(bool ShowStars : {false, true})
		{
			const auto Overlay = FreezeOverlay(150, ShowBar, ShowStars);
			EXPECT_EQ(Overlay.m_Bar, ShowBar);
			EXPECT_EQ(Overlay.m_Stars, ShowStars);
		}
}

TEST(SettingsTeeLayout, DeepFreezeShowsStarsWithoutFakingProgress)
{
	const auto WithStars = FreezeOverlay(-1, true, true);
	EXPECT_FALSE(WithStars.m_Bar);
	EXPECT_TRUE(WithStars.m_Stars);
	const auto WithoutStars = FreezeOverlay(-1, true, false);
	EXPECT_FALSE(WithoutStars.m_Bar);
	EXPECT_FALSE(WithoutStars.m_Stars);
}

TEST(SettingsTeeLayout, UnfrozenTeeShowsNeitherOverlay)
{
	const auto Overlay = FreezeOverlay(0, true, true);
	EXPECT_FALSE(Overlay.m_Bar);
	EXPECT_FALSE(Overlay.m_Stars);
}

TEST(SettingsTeeLayout, FreezeStarsCountDownByRemainingSeconds)
{
	EXPECT_EQ(FreezeCountdownStars(150, 50), 3);
	EXPECT_EQ(FreezeCountdownStars(101, 50), 3);
	EXPECT_EQ(FreezeCountdownStars(100, 50), 2);
	EXPECT_EQ(FreezeCountdownStars(50, 50), 1);
	EXPECT_EQ(FreezeCountdownStars(0, 50), 0);
}

TEST(SettingsTeeLayout, DeepFreezeEmitsThreeStarsPerWave)
{
	EXPECT_EQ(FreezeStarAmount(-1, 0, 50), 3);
	EXPECT_EQ(FreezeStarAmount(150, 150, 50), 3);
	EXPECT_EQ(FreezeStarAmount(150, 100, 50), 2);
	EXPECT_EQ(FreezeStarAmount(150, 50, 50), 1);
	EXPECT_EQ(FreezeStarBurst(-1, 151, 50), 3);
	EXPECT_EQ(FreezeStarBurst(150, 149, 50), 150);
	EXPECT_EQ(FreezeStarBurst(150, 99, 50), 100);
}

TEST(SettingsTeeLayout, FreezeOverlayAlphaRespondsToSliderAndCurrentTile)
{
	EXPECT_FLOAT_EQ(FreezeOverlayAlpha(0.5f, true, 100), 0.5f);
	EXPECT_FLOAT_EQ(FreezeOverlayAlpha(0.5f, true, 50), 0.25f);
	EXPECT_FLOAT_EQ(FreezeOverlayAlpha(0.5f, true, 0), 0.0f);
	EXPECT_FLOAT_EQ(FreezeOverlayAlpha(0.5f, false, 0), 0.5f);
}

TEST(QmFreezeBarMiddle, EndCapsLeaveOnlyOneVisibleMiddlePiece)
{
	for(const bool Filled : {false, true})
	{
		int Draws = 0;
		DrawFreezeBarMiddle(10, 32, 16, Filled ? 1.0f : 0.0f, [&](bool Full, float X, float Width, float U0, float U1) {
			++Draws;
			EXPECT_EQ(Full, Filled);
			EXPECT_FLOAT_EQ(X, 10);
			EXPECT_FLOAT_EQ(Width, 32);
			EXPECT_FLOAT_EQ(U0, Filled ? 0.0f : 1.0f);
			EXPECT_FLOAT_EQ(U1, Filled ? 1.0f : 0.0f);
		});
		EXPECT_EQ(Draws, 1);
	}
}

TEST(QmFreezeBarMiddle, NarrowSectionsKeepTheirTextureCropAndDrawOrder)
{
	for(const bool NearEnd : {false, true})
	{
		int Draws = 0;
		DrawFreezeBarMiddle(10, 32, 16, NearEnd ? 0.875f : 0.125f, [&](bool Full, float X, float Width, float U0, float U1) {
			EXPECT_EQ(Full, Draws == 0);
			++Draws;
			if(Full)
			{
				EXPECT_FLOAT_EQ(X, 10);
				EXPECT_FLOAT_EQ(Width, NearEnd ? 28.0f : 4.0f);
				EXPECT_FLOAT_EQ(U0, 0);
				EXPECT_FLOAT_EQ(U1, NearEnd ? 1.0f : 0.25f);
			}
			else
			{
				EXPECT_FLOAT_EQ(X, NearEnd ? 38.0f : 14.0f);
				EXPECT_FLOAT_EQ(Width, NearEnd ? 4.0f : 28.0f);
				EXPECT_FLOAT_EQ(U0, NearEnd ? 0.25f : 1.0f);
				EXPECT_FLOAT_EQ(U1, 0);
			}
		});
		EXPECT_EQ(Draws, 2);
	}
}
