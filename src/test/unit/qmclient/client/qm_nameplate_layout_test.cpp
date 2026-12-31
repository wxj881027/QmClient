#include <game/client/components/qmclient/nameplate_layout.h>
#include <game/client/components/qmclient/qm_title_badge.h>

#include <gtest/gtest.h>

#include <array>
#include <memory>
#include <new>
#include <vector>

namespace
{
	class CPartLayout : public CQmNameplatePartLayout
	{
	public:
		CPartLayout() :
			CQmNameplatePartLayout(vec2(5.0f, 5.0f))
		{
			m_Size = vec2(80.0f, 28.0f);
		}
		void SetEnabled(bool Enabled) { m_Visible = Enabled; }
		void SetPrivacyHidden(bool Hidden) { m_HiddenForPrivacy = Hidden; }
		void SetSize(vec2 Size) { m_Size = Size; }
		void SetShiftOnInvis(bool Shift) { m_ShiftOnInvis = Shift; }
		void SetReserveLineHeight(bool Reserve) { m_ReserveLineHeight = Reserve; }
		void SetReserveBubbleTop(bool Reserve) { m_ReserveBubbleTop = Reserve; }
	};
}

TEST(QmNameplatePartLayout, DirectionBubbleTopStaysStableWhenKeyIsReleased)
{
	CPartLayout Part;
	Part.SetReserveBubbleTop(true);
	Part.SetShiftOnInvis(true);
	const float PressedTop = Part.BubbleTop(100.0f, 33.0f);
	Part.SetEnabled(false);
	EXPECT_FLOAT_EQ(Part.BubbleTop(100.0f, 33.0f), PressedTop);
	Part.SetShiftOnInvis(false);
	EXPECT_EQ(Part.BubbleTop(100.0f, 33.0f), std::numeric_limits<float>::infinity());
}

TEST(QmNameplatePartLayout, PrivacyHiddenContentKeepsMeasuredSpaceWithoutDrawing)
{
	CPartLayout Part;
	ASSERT_TRUE(Part.Visible());
	const vec2 Before = Part.LayoutSize();
	Part.SetPrivacyHidden(true);
	EXPECT_FALSE(Part.Visible());
	EXPECT_TRUE(Part.HasLayout());
	EXPECT_TRUE(Part.ShiftOnInvis());
	EXPECT_EQ(Part.LayoutSize(), Before);
}

TEST(QmNameplatePartLayout, DisabledContentDoesNotLeavePrivacyPlaceholder)
{
	CPartLayout Part;
	Part.SetPrivacyHidden(true);
	Part.SetEnabled(false);
	EXPECT_FALSE(Part.Visible());
	EXPECT_FALSE(Part.HasLayout());
	EXPECT_FALSE(Part.ShiftOnInvis());
	EXPECT_EQ(Part.LayoutSize(), vec2(0.0f, 0.0f));
}

TEST(QmNameplatePartLayout, HiddenContentUsesCurrentSizeAfterFirstAppearanceOrResize)
{
	CPartLayout Part;
	Part.SetPrivacyHidden(true);
	EXPECT_EQ(Part.LayoutSize(), vec2(85.0f, 33.0f));
	Part.SetSize(vec2(120.0f, 42.0f));
	EXPECT_FALSE(Part.Visible());
	EXPECT_EQ(Part.LayoutSize(), vec2(125.0f, 47.0f));
}

TEST(QmNameplatePartLayout, RepeatedPrivacyChangesRestoreDrawingWithoutChangingSpace)
{
	CPartLayout Part;
	const vec2 Before = Part.LayoutSize();
	for(int Toggle = 0; Toggle < 4; ++Toggle)
	{
		Part.SetPrivacyHidden(true);
		EXPECT_FALSE(Part.Visible());
		EXPECT_EQ(Part.LayoutSize(), Before);
		Part.SetPrivacyHidden(false);
		EXPECT_TRUE(Part.Visible());
		EXPECT_EQ(Part.LayoutSize(), Before);
	}
}

TEST(QmNameplatePartLayout, InactiveDirectionKeepsHorizontalAndVerticalSpace)
{
	CPartLayout Part;
	Part.SetEnabled(false);
	Part.SetShiftOnInvis(true);
	EXPECT_FALSE(Part.Visible());
	EXPECT_TRUE(Part.HasLayout());
	EXPECT_TRUE(Part.ShiftOnInvis());
	EXPECT_EQ(Part.LayoutSize(), vec2(85.0f, 33.0f));
}

TEST(QmNameplatePartLayout, DisabledIconDropsOldSizeAndBubbleTopUntilItReturns)
{
	CPartLayout Icon;
	Icon.SetSize(vec2(24.0f, 24.0f));
	ASSERT_EQ(Icon.LayoutSize(), vec2(29.0f, 29.0f));

	Icon.SetEnabled(false);
	EXPECT_EQ(Icon.LayoutSize(), vec2(0.0f, 0.0f));
	EXPECT_FALSE(Icon.ShiftOnInvis());
	EXPECT_EQ(Icon.BubbleTop(100.0f, 0.0f), std::numeric_limits<float>::infinity());

	Icon.SetEnabled(true);
	Icon.SetSize(vec2(38.0f, 38.0f));
	EXPECT_EQ(Icon.LayoutSize(), vec2(43.0f, 43.0f));
	EXPECT_FLOAT_EQ(Icon.BubbleTop(100.0f, 43.0f), 59.5f);
}

TEST(QmNameplatePartLayout, HookPlaceholderReservesOnlyVerticalSpace)
{
	CPartLayout Part;
	Part.SetEnabled(false);
	Part.SetReserveLineHeight(true);
	EXPECT_FALSE(Part.Visible());
	EXPECT_TRUE(Part.HasLayout());
	EXPECT_FALSE(Part.ShiftOnInvis());
	EXPECT_EQ(Part.LayoutSize(), vec2(0.0f, 33.0f));
}

TEST(QmNameplateLines, MultilineClanUsesTheWidestLineAndStacksOnlyOccupiedHeights)
{
	CQmNameplateLines Layout;
	Layout.AddLine(ENameplateCoreRow::CLAN, 2);
	Layout.AddLine(ENameplateCoreRow::CLAN, 3);
	Layout.AddLine(ENameplateCoreRow::CLAN, 4);
	Layout.AddLine(ENameplateCoreRow::HOOK, 5);
	std::array<CPartLayout, 5> aParts;
	aParts[0].SetSize(vec2(14, 10));
	aParts[1].SetSize(vec2(19, 18));
	aParts[1].SetPrivacyHidden(true);
	aParts[2].SetEnabled(false);
	aParts[3].SetSize(vec2(60, 9));
	aParts[4].SetEnabled(false);
	aParts[4].SetReserveLineHeight(true);
	std::array<int, 5> aVisits{};
	Layout.Update([&](size_t Index) {
		++aVisits[Index];
		return aParts[Index].LayoutSize();
	});

	ASSERT_EQ(Layout.Lines().size(), 4u);
	EXPECT_EQ(Layout.Lines()[0].m_Size, vec2(43, 23));
	EXPECT_EQ(Layout.Lines()[1].m_Size, vec2(0, 0));
	EXPECT_FLOAT_EQ(Layout.Lines()[2].m_OffsetY, -23.0f);
	EXPECT_EQ(Layout.Sizes()[static_cast<size_t>(ENameplateCoreRow::CLAN)], vec2(65, 37));
	EXPECT_EQ(Layout.Sizes()[static_cast<size_t>(ENameplateCoreRow::HOOK)], vec2(0, 33));
	EXPECT_FLOAT_EQ(Layout.Lines()[3].m_OffsetY, 0.0f);
	for(int Count : aVisits)
		EXPECT_EQ(Count, 1);
}

TEST(QmNameplateLines, HiddenOrResizedPartsDoNotLeaveOldOffsetsOnTheNextUpdate)
{
	CQmNameplateLines Layout;
	Layout.AddLine(ENameplateCoreRow::CLAN, 1);
	Layout.AddLine(ENameplateCoreRow::CLAN, 2);
	std::array<CPartLayout, 2> aParts;
	const auto Measure = [&](size_t Index) { return aParts[Index].LayoutSize(); };
	Layout.Update(Measure);
	const size_t Clan = static_cast<size_t>(ENameplateCoreRow::CLAN);
	EXPECT_EQ(Layout.Sizes()[Clan], vec2(85, 66));
	aParts[0].SetEnabled(false);
	aParts[1].SetSize(vec2(10, 15));
	Layout.Update(Measure);
	EXPECT_EQ(Layout.Sizes()[Clan], vec2(15, 20));
	EXPECT_FLOAT_EQ(Layout.Lines()[1].m_OffsetY, 0.0f);
	aParts[0].SetEnabled(true);
	Layout.Update(Measure);
	EXPECT_EQ(Layout.Sizes()[Clan], vec2(85, 53));
	EXPECT_FLOAT_EQ(Layout.Lines()[1].m_OffsetY, -33.0f);
}

TEST(QmNameplateParts, ToggleReusesTheOriginalSlotAndOnlyMeasuresSelectedParts)
{
	using EPart = ENameplatePart;
	CQmNameplateParts<CPartLayout> Parts;
	const auto &Layout = Parts.Layout();
	CQmNameplateSelection Selection;
	int Creates = 0;
	const auto Prepare = [&] {
		Parts.Select(Selection, [&](EPart) {
			++Creates;
			return std::make_unique<CPartLayout>();
		});
		int Measured = 0;
		Parts.Update([&](const CPartLayout &Part) {
			++Measured;
			return Part.LayoutSize();
		});
		return Measured;
	};

	EXPECT_EQ(Prepare(), 0);
	Selection.Set(EPart::NAME, true);
	EXPECT_EQ(Prepare(), 1);
	ASSERT_EQ(Parts.Active().size(), 1u);
	auto *pName = Parts.Active().front();
	pName->SetPrivacyHidden(true);
	pName->SetSize(vec2(100.0f, 21.0f));
	Selection.SetClientId(true, false);
	EXPECT_EQ(Prepare(), 2);
	EXPECT_EQ(Layout.Sizes()[static_cast<size_t>(ENameplateCoreRow::NAME)], vec2(190.0f, 33.0f));
	Selection.SetClientId(true, true);
	EXPECT_EQ(Prepare(), 2);
	EXPECT_EQ(Layout.Sizes()[static_cast<size_t>(ENameplateCoreRow::NAME)], vec2(105.0f, 26.0f));
	EXPECT_EQ(Layout.Sizes()[static_cast<size_t>(ENameplateCoreRow::CLAN)], vec2(85.0f, 33.0f));

	Selection = {};
	EXPECT_EQ(Prepare(), 0);
	EXPECT_TRUE(Layout.Lines().empty());
	for(const vec2 Size : Layout.Sizes())
		EXPECT_EQ(Size, vec2(0.0f, 0.0f));
	Selection.Set(EPart::NAME, true);
	EXPECT_EQ(Prepare(), 1);
	EXPECT_EQ(Prepare(), 1);
	EXPECT_EQ(Creates, 3);
	ASSERT_EQ(Parts.Active().size(), 1u);
	EXPECT_EQ(Parts.Active().front(), pName);
	EXPECT_FALSE(pName->Visible());
}

TEST(QmNameplateParts, TitleAndDeveloperBadgeKeepTheirOriginalReservation)
{
	using EPart = ENameplatePart;
	CQmNameplateSelection Selection;
	Selection.SetTitle(true, false, true, false, false);
	EXPECT_TRUE(Selection.Contains(EPart::TITLE_SPACE));
	EXPECT_FALSE(Selection.Contains(EPart::TITLE));
	Selection.SetTitle(true, true, false, true, false);
	EXPECT_TRUE(Selection.Contains(EPart::TITLE));
	EXPECT_FALSE(Selection.Contains(EPart::TITLE_SPACE));
	Selection.SetTitle(true, true, false, true, true);
	EXPECT_TRUE(Selection.Contains(EPart::DEVELOPER_BADGE));
	EXPECT_TRUE(Selection.Contains(EPart::TITLE_SPACE));
	EXPECT_FALSE(Selection.Contains(EPart::TITLE));
	Selection.SetTitle(false, false, true, false, false);
	EXPECT_FALSE(Selection.Contains(EPart::DEVELOPER_BADGE));
	EXPECT_FALSE(Selection.Contains(EPart::TITLE_SPACE));
}

TEST(QmNameplateParts, SelectionPreservesTransparentOrderAndSeparateClanLines)
{
	using EPart = ENameplatePart;
	CQmNameplateParts<EPart> Parts;
	const auto &Layout = Parts.Layout();
	CQmNameplateSelection Selection;
	Selection.Set(EPart::WATER_HOOK, true);
	Selection.Set(EPart::WATER_HAMMER, true);
	Selection.SetDirection(true);
	Selection.Set(EPart::CLAN, true);
	Selection.Set(EPart::SKIN, true);
	Selection.Set(EPart::NAME, true);
	Selection.Set(EPart::FRIEND_MARK, true);
	Selection.SetClientId(true, true);
	Parts.Select(Selection, [](EPart Id) { return std::make_unique<EPart>(Id); });
	std::vector<EPart> vOrder;
	Parts.Update([&](EPart Id) {
		vOrder.push_back(Id);
		return vec2(11.0f, 17.0f);
	});
	const std::vector<EPart> vExpected{EPart::FRIEND_MARK, EPart::NAME, EPart::CLAN, EPart::SKIN, EPart::SEPARATE_ID,
		EPart::KEY_RIGHT, EPart::KEY_UP, EPart::KEY_LEFT, EPart::WATER_HAMMER, EPart::WATER_HOOK};
	EXPECT_EQ(vOrder, vExpected);
	ASSERT_EQ(Layout.Lines().size(), 9u);
	EXPECT_EQ(Layout.Sizes()[static_cast<size_t>(ENameplateCoreRow::CLAN)], vec2(11.0f, 51.0f));
	EXPECT_FLOAT_EQ(Layout.Lines()[3].m_OffsetY, -34.0f);
}

TEST(QmNameplateParts, FailedActivationKeepsPriorLayoutAndRetriesOnlyMissingSlots)
{
	using EPart = ENameplatePart;
	CQmNameplateParts<EPart> Parts;
	const auto &Layout = Parts.Layout();
	CQmNameplateSelection Selection;
	int Creates = 0;
	const auto Create = [&](EPart Id) {
		++Creates;
		return std::make_unique<EPart>(Id);
	};
	Selection.Set(EPart::NAME, true);
	Parts.Select(Selection, Create);
	Selection.Set(EPart::NAME, false);
	Selection.SetDirection(true);
	EXPECT_THROW(Parts.Select(Selection, [&](EPart Id) {
		if(Id == EPart::KEY_UP)
			throw std::bad_alloc();
		return Create(Id);
	}), std::bad_alloc);
	ASSERT_EQ(Parts.Active().size(), 1u);
	EXPECT_EQ(*Parts.Active().front(), EPart::NAME);
	ASSERT_EQ(Layout.Lines().size(), 1u);
	EXPECT_EQ(Layout.Lines().front().m_Row, ENameplateCoreRow::NAME);
	Parts.Select(Selection, Create);
	EXPECT_EQ(Creates, 4);
	EXPECT_EQ(Parts.Active().size(), 3u);
	EXPECT_EQ(Layout.Lines().size(), 3u);
}

TEST(QmNameplateParts, AtlasChangeAndInterruptedUpdateAlsoCleanHiddenParts)
{
	using EPart = ENameplatePart;
	CQmNameplateParts<EPart> Parts;
	CQmNameplateSelection Selection;
	const auto Create = [](EPart Id) { return std::make_unique<EPart>(Id); };
	Selection.Set(EPart::NAME, true);
	Selection.Set(EPart::SKIN, true);
	Parts.Select(Selection, Create);
	Selection.Set(EPart::SKIN, false);
	Parts.Select(Selection, Create);
	ASSERT_EQ(Parts.Active().size(), 1u);
	int Names = 0, Skins = 0;
	const auto Cleanup = [&](EPart Id) {
		if(Id == EPart::NAME)
			++Names;
		if(Id == EPart::SKIN)
			++Skins;
	};
	Parts.Cleanup(1, false, Cleanup);
	Parts.Cleanup(1, false, Cleanup);
	EXPECT_EQ(Names, 1);
	EXPECT_EQ(Skins, 1);
	EXPECT_THROW(Parts.Cleanup(2, false, [](EPart) { throw std::bad_alloc(); }), std::bad_alloc);
	Parts.Cleanup(2, false, Cleanup);
	EXPECT_EQ(Names, 2);
	EXPECT_EQ(Skins, 2);
	Parts.Cleanup(2, true, Cleanup);
	EXPECT_EQ(Names, 3);
	EXPECT_EQ(Skins, 3);
}

TEST(QmNameplateCoreLayout, DirectionBaselineDoesNotFollowHookHeightChanges)
{
	std::array<float, kNameplateCoreRowCount> Heights{24, 16, 43, 12, 57, 57, 57};
	const size_t Hook = static_cast<size_t>(ENameplateCoreRow::HOOK);
	const auto aOriginalBaselines = QmNameplateCoreRowBaselines(Heights);
	for(float HookHeight : {0.0f, 24.0f, 43.0f, 100.0f})
	{
		SCOPED_TRACE(HookHeight);
		Heights[Hook] = HookHeight;
		const auto aBaselines = QmNameplateCoreRowBaselines(Heights);
		for(const auto Row : {ENameplateCoreRow::KEYS_LEFT, ENameplateCoreRow::KEYS_UP, ENameplateCoreRow::KEYS_RIGHT})
		{
			const size_t Index = static_cast<size_t>(Row);
			SCOPED_TRACE(Index);
			EXPECT_FLOAT_EQ(aBaselines[Index], aOriginalBaselines[Index]);
		}
	}
}

TEST(QmNameplateCoreLayout, PreviewReservationIsStableAcrossHookAndDirectionSizeChanges)
{
	std::array<float, kNameplateCoreRowCount> Heights{24, 16, 43, 12, 57, 57, 57};
	const float Reserved = QmNameplatePreviewContentSpan(Heights);
	for(float HookHeight : {0.0f, 24.0f, 43.0f, 100.0f})
		for(float DirectionHeight : {0.0f, 38.0f, 57.0f, 150.0f})
		{
			SCOPED_TRACE(HookHeight);
			SCOPED_TRACE(DirectionHeight);
			Heights[static_cast<size_t>(ENameplateCoreRow::HOOK)] = HookHeight;
			for(const auto Row : {ENameplateCoreRow::KEYS_LEFT, ENameplateCoreRow::KEYS_UP, ENameplateCoreRow::KEYS_RIGHT})
				Heights[static_cast<size_t>(Row)] = DirectionHeight;
			EXPECT_FLOAT_EQ(QmNameplatePreviewContentSpan(Heights), Reserved);
		}
	Heights[static_cast<size_t>(ENameplateCoreRow::NAME)] += 20.0f;
	EXPECT_GT(QmNameplatePreviewContentSpan(Heights), Reserved);
}

TEST(QmNameplatePartLayout, VisibleTopFollowsTheRenderedLineCenter)
{
	CPartLayout Part;
	EXPECT_FLOAT_EQ(Part.VisibleTop(100.0f, 33.0f), 69.5f);
	// 同行有更高的部件时，文字依旧按整行高度居中。
	EXPECT_FLOAT_EQ(Part.VisibleTop(100.0f, 60.0f), 56.0f);
}

TEST(QmNameplatePartLayout, MovingTheRowMovesItsVisibleTopByTheSameDistance)
{
	CPartLayout Part;
	const float OriginalTop = Part.VisibleTop(100.0f, 33.0f);
	EXPECT_FLOAT_EQ(Part.VisibleTop(140.0f, 33.0f), OriginalTop + 40.0f);
	EXPECT_FLOAT_EQ(Part.VisibleTop(80.0f, 33.0f), OriginalTop - 20.0f);
}

TEST(QmNameplatePartLayout, HiddenPlaceholdersDoNotRaiseTheVisibleTop)
{
	CPartLayout Part;
	Part.SetPrivacyHidden(true);
	EXPECT_EQ(Part.VisibleTop(100.0f, 33.0f), std::numeric_limits<float>::infinity());
	Part.SetPrivacyHidden(false);
	Part.SetEnabled(false);
	Part.SetReserveLineHeight(true);
	EXPECT_TRUE(Part.HasLayout());
	EXPECT_EQ(Part.VisibleTop(100.0f, 33.0f), std::numeric_limits<float>::infinity());
	Part.SetEnabled(true);
	EXPECT_FLOAT_EQ(Part.VisibleTop(100.0f, 33.0f), 69.5f);
}

namespace
{
	std::array<vec2, kNameplateCoreRowCount> NameplateKeyLayoutSizes(float IconSize = 18.0f)
	{
		std::array<vec2, kNameplateCoreRowCount> aSizes{};
		aSizes[static_cast<size_t>(ENameplateCoreRow::NAME)] = vec2(100.0f, 20.0f);
		aSizes[static_cast<size_t>(ENameplateCoreRow::HOOK)] = vec2(0.0f, 29.0f);
		// 方向键与卡键的高亮块与强弱钩同尺寸：图标 + 5px 留白。
		for(const auto Row : {ENameplateCoreRow::KEYS_LEFT, ENameplateCoreRow::KEYS_UP, ENameplateCoreRow::KEYS_RIGHT})
			aSizes[static_cast<size_t>(Row)] = vec2(IconSize + 5.0f, IconSize + 5.0f);
		aSizes[static_cast<size_t>(ENameplateCoreRow::WATER_HAMMER)] = vec2(IconSize + 5.0f, IconSize + 5.0f);
		aSizes[static_cast<size_t>(ENameplateCoreRow::WATER_HOOK)] = vec2(IconSize + 5.0f, IconSize + 5.0f);
		return aSizes;
	}
}

TEST(QmNameplateKeyLayout, DefaultsKeepDirectionKeysSideBySideOnOneBaseline)
{
	const auto aPositions = QmNameplateCoreRowPositions(NameplateKeyLayoutSizes());
	EXPECT_EQ(aPositions[static_cast<size_t>(ENameplateCoreRow::KEYS_LEFT)], vec2(-23.0f, -49.0f));
	EXPECT_EQ(aPositions[static_cast<size_t>(ENameplateCoreRow::KEYS_UP)], vec2(0.0f, -49.0f));
	EXPECT_EQ(aPositions[static_cast<size_t>(ENameplateCoreRow::KEYS_RIGHT)], vec2(23.0f, -49.0f));
	EXPECT_EQ(aPositions[static_cast<size_t>(ENameplateCoreRow::WATER_HAMMER)], vec2(-46.0f, -49.0f));
	EXPECT_EQ(aPositions[static_cast<size_t>(ENameplateCoreRow::WATER_HOOK)], vec2(46.0f, -49.0f));
}

TEST(QmNameplateIdentityLayout, TitleDefaultsAboveNameAndBothOffsetsAreIndependent)
{
	constexpr size_t Name = static_cast<size_t>(ENameplateCoreRow::NAME);
	constexpr size_t Title = static_cast<size_t>(ENameplateCoreRow::TITLE);
	constexpr size_t Clan = static_cast<size_t>(ENameplateCoreRow::CLAN);
	auto aSizes = NameplateKeyLayoutSizes();
	aSizes[Title] = vec2(72.0f, 16.0f);
	aSizes[Clan] = vec2(80.0f, 18.0f);
	const auto aDefaults = QmNameplateCoreRowPositions(aSizes);
	EXPECT_EQ(aDefaults[Name], vec2(0.0f, 0.0f));
	EXPECT_EQ(aDefaults[Title], vec2(0.0f, -20.0f));
	EXPECT_EQ(aDefaults[Clan], vec2(0.0f, -36.0f));

	std::array<vec2, kNameplateCoreRowCount> aOffsets{};
	aOffsets[Title] = vec2(24.0f, -8.0f);
	const auto aTitleMoved = QmNameplateCoreRowPositions(aSizes, aOffsets);
	EXPECT_EQ(aTitleMoved[Title], vec2(24.0f, -28.0f));
	EXPECT_EQ(aTitleMoved[Name], aDefaults[Name]);
	EXPECT_EQ(aTitleMoved[Clan], aDefaults[Clan]);

	aOffsets[Name] = vec2(-16.0f, 12.0f);
	const auto aBothMoved = QmNameplateCoreRowPositions(aSizes, aOffsets);
	EXPECT_EQ(aBothMoved[Name], vec2(-16.0f, 12.0f));
	EXPECT_EQ(aBothMoved[Title], aTitleMoved[Title]);
	EXPECT_EQ(aBothMoved[Clan], aDefaults[Clan]);
}

TEST(QmNameplateIdentityLayout, HiddenNamesDoNotGainAnEmptyTitleRow)
{
	EXPECT_FALSE(QmReserveNameplateTitleRow(false, true, true));
	EXPECT_FALSE(QmReserveNameplateTitleRow(true, false, false));
	EXPECT_TRUE(QmReserveNameplateTitleRow(true, false, true));
	EXPECT_TRUE(QmReserveNameplateTitleRow(true, true, false));
}

TEST(QmNameplateIdentityLayout, RemovingTitleLeavesOtherDraggedRowsAndPreviewHeightInPlace)
{
	constexpr size_t Title = static_cast<size_t>(ENameplateCoreRow::TITLE);
	std::array<vec2, kNameplateCoreRowCount> aOffsets{};
	aOffsets[static_cast<size_t>(ENameplateCoreRow::CLAN)] = vec2(-6.0f, 55.0f);
	aOffsets[static_cast<size_t>(ENameplateCoreRow::KEYS_UP)] = vec2(4.0f, 40.0f);
	for(const int Scale : {50, 100, 200})
	{
		for(const bool Wave : {false, true})
		{
			CPartLayout Part;
			Part.SetReserveLineHeight(QmReserveNameplateTitleRow(true, true, true));
			auto aSizes = NameplateKeyLayoutSizes();
			std::array<float, kNameplateCoreRowCount> aHeights{};
			for(size_t i = 0; i < aHeights.size(); ++i)
				aHeights[i] = aSizes[i].y;
			Part.SetSize(QmNameplateTitleSlot(30.0f, Scale, Wave, 90.0f));
			aSizes[Title] = Part.LayoutSize();
			aHeights[Title] = aSizes[Title].y;
			const auto WithTitle = QmNameplateCoreRowPositions(aSizes, aOffsets);
			const float Span = QmNameplatePreviewContentSpan(aHeights);
			Part.SetEnabled(false);
			Part.SetSize(QmNameplateTitleSlot(30.0f, Scale, Wave, 0.0f));
			aSizes[Title] = Part.LayoutSize();
			aHeights[Title] = aSizes[Title].y;
			EXPECT_FALSE(Part.Visible());
			EXPECT_FLOAT_EQ(aSizes[Title].x, 0.0f);
			EXPECT_GE(aSizes[Title].y, QmNameplateTitleHeight(30.0f, Scale));
			EXPECT_EQ(QmNameplateCoreRowPositions(aSizes, aOffsets), WithTitle);
			EXPECT_FLOAT_EQ(QmNameplatePreviewContentSpan(aHeights), Span);
		}
	}
}

TEST(QmNameplateKeyLayout, MovingEachInputOnlyChangesItsOwnPosition)
{
	const auto aSizes = NameplateKeyLayoutSizes();
	const auto aOriginal = QmNameplateCoreRowPositions(aSizes);
	for(const auto Target : {ENameplateCoreRow::KEYS_LEFT, ENameplateCoreRow::KEYS_UP, ENameplateCoreRow::KEYS_RIGHT, ENameplateCoreRow::WATER_HAMMER, ENameplateCoreRow::WATER_HOOK})
	{
		SCOPED_TRACE(static_cast<size_t>(Target));
		std::array<vec2, kNameplateCoreRowCount> aOffsets{};
		aOffsets[static_cast<size_t>(Target)] = vec2(30.0f, -15.0f);
		const auto aMoved = QmNameplateCoreRowPositions(aSizes, aOffsets);
		for(size_t Row = 0; Row < aMoved.size(); ++Row)
		{
			if(Row == static_cast<size_t>(Target))
				EXPECT_EQ(aMoved[Row], aOriginal[Row] + vec2(30.0f, -15.0f));
			else
				EXPECT_EQ(aMoved[Row], aOriginal[Row]);
		}
	}
}

TEST(QmNameplateKeyLayout, ClearingIndependentOffsetsRestoresDefaultPositions)
{
	const auto aSizes = NameplateKeyLayoutSizes();
	std::array<vec2, kNameplateCoreRowCount> aOffsets{};
	aOffsets[static_cast<size_t>(ENameplateCoreRow::WATER_HAMMER)] = vec2(100.0f, -30.0f);
	aOffsets[static_cast<size_t>(ENameplateCoreRow::WATER_HOOK)] = vec2(-75.0f, 40.0f);
	const auto aMoved = QmNameplateCoreRowPositions(aSizes, aOffsets);
	EXPECT_EQ(aMoved[static_cast<size_t>(ENameplateCoreRow::WATER_HAMMER)], vec2(54.0f, -79.0f));
	EXPECT_EQ(aMoved[static_cast<size_t>(ENameplateCoreRow::WATER_HOOK)], vec2(-29.0f, -9.0f));
	aOffsets = {};
	EXPECT_EQ(QmNameplateCoreRowPositions(aSizes, aOffsets), QmNameplateCoreRowPositions(aSizes));
}

TEST(QmNameplateKeyLayout, LargerKeyIconsKeepTheSameVerticalBaseline)
{
	const auto aSmall = QmNameplateCoreRowPositions(NameplateKeyLayoutSizes(10.0f));
	const auto aLarge = QmNameplateCoreRowPositions(NameplateKeyLayoutSizes(38.0f));
	EXPECT_EQ(aSmall[static_cast<size_t>(ENameplateCoreRow::WATER_HAMMER)], vec2(-30.0f, -49.0f));
	EXPECT_EQ(aLarge[static_cast<size_t>(ENameplateCoreRow::WATER_HAMMER)], vec2(-86.0f, -49.0f));
	EXPECT_EQ(aSmall[static_cast<size_t>(ENameplateCoreRow::WATER_HOOK)], vec2(30.0f, -49.0f));
	EXPECT_EQ(aLarge[static_cast<size_t>(ENameplateCoreRow::WATER_HOOK)], vec2(86.0f, -49.0f));
}

TEST(QmNameplateKeyLayout, DisabledWaterIconsDoNotMoveOtherRowsOrGrowPreview)
{
	auto aSizes = NameplateKeyLayoutSizes();
	const auto aWithIcons = QmNameplateCoreRowPositions(aSizes);
	std::array<float, kNameplateCoreRowCount> aHeights{};
	for(size_t Row = 0; Row < aSizes.size(); ++Row)
		aHeights[Row] = aSizes[Row].y;
	const float WithIconsSpan = QmNameplatePreviewContentSpan(aHeights);
	for(const auto Row : {ENameplateCoreRow::WATER_HAMMER, ENameplateCoreRow::WATER_HOOK})
	{
		aSizes[static_cast<size_t>(Row)] = vec2(0.0f, 0.0f);
		aHeights[static_cast<size_t>(Row)] = 0.0f;
	}
	const auto aWithoutIcons = QmNameplateCoreRowPositions(aSizes);
	for(size_t Row = 0; Row < kNameplateStackedRowCount; ++Row)
		EXPECT_EQ(aWithoutIcons[Row], aWithIcons[Row]);
	EXPECT_FLOAT_EQ(QmNameplatePreviewContentSpan(aHeights), WithIconsSpan);
}

TEST(QmNameplateParts, FullFrameAndFilteredRowsShareOnlyPreparedParts)
{
	using EPart = ENameplatePart;
	CQmNameplateParts<CPartLayout> Frame, Visible;
	CQmNameplateSelection Full, Filtered;
	Full.Set(EPart::NAME, true);
	Full.Set(EPart::CLAN, true);
	Full.Set(EPart::SKIN, true);
	Full.Set(EPart::COORD_X, true);
	Filtered.Set(EPart::SKIN, true);
	Filtered.Set(EPart::COORD_X, true);
	Frame.Select(Full, [](EPart) { return std::make_unique<CPartLayout>(); });
	const auto Measure = [](const CPartLayout &Part) { return Part.LayoutSize(); };
	Frame.Update(Measure);
	ASSERT_TRUE(Visible.Project(Full, Frame));
	EXPECT_EQ(&Visible.Layout(), &Frame.Layout());
	EXPECT_EQ(Visible.Active().data(), Frame.Active().data());

	ASSERT_TRUE(Visible.Project(Filtered, Frame));
	ASSERT_EQ(Visible.Active().size(), 2u);
	EXPECT_EQ(Visible.Active().front(), Frame.Active()[2]);
	EXPECT_EQ(Visible.Active().back(), Frame.Active()[3]);
	ASSERT_EQ(Visible.Layout().Lines().size(), 2u);
	EXPECT_EQ(Visible.Layout().Lines()[0].m_Row, ENameplateCoreRow::CLAN);
	EXPECT_EQ(Visible.Layout().Lines()[0].m_OffsetY, 0.f);
	const size_t Clan = static_cast<size_t>(ENameplateCoreRow::CLAN);
	EXPECT_EQ(Frame.Layout().Sizes()[Clan].y, 66.f);
	EXPECT_EQ(Visible.Layout().Sizes()[Clan].y, 33.f);

	Frame.Active()[2]->SetPrivacyHidden(true);
	Frame.Active()[2]->SetSize(vec2(125.f, 17.f));
	Frame.Update(Measure);
	ASSERT_TRUE(Visible.Project(Filtered, Frame));
	EXPECT_FALSE(Visible.Active()[0]->Visible());
	EXPECT_EQ(Visible.Layout().Sizes()[Clan], vec2(130.f, 22.f));
	EXPECT_EQ(Frame.Layout().Sizes()[Clan], vec2(130.f, 55.f));
	int Owned = 0;
	Visible.ForEachAllocated([&](CPartLayout &) { ++Owned; });
	EXPECT_EQ(Owned, 0);
	ASSERT_TRUE(Visible.Project(Full, Frame));
	EXPECT_EQ(&Visible.Layout(), &Frame.Layout());
}

TEST(QmNameplateParts, SwitchingDensityRestoresOwnedSlotsAndFailedFallbackKeepsProjection)
{
	using EPart = ENameplatePart;
	CQmNameplateParts<CPartLayout> Frame, Visible;
	CQmNameplateSelection Selection;
	Selection.Set(EPart::NAME, true);
	const auto Create = [](EPart) { return std::make_unique<CPartLayout>(); };
	const auto Measure = [](const CPartLayout &Part) { return Part.LayoutSize(); };
	Frame.Select(Selection, Create);
	Frame.Update(Measure);
	Visible.Select(Selection, Create);
	auto *pOriginal = Visible.Active().front();
	pOriginal->SetSize(vec2(143.f, 20.f));
	Visible.Update(Measure);

	ASSERT_TRUE(Visible.Project(Selection, Frame));
	EXPECT_NE(Visible.Active().front(), pOriginal);
	CQmNameplateSelection Extra = Selection;
	Extra.Set(EPart::HOOK_ID, true);
	EXPECT_FALSE(Visible.Project(Extra, Frame));
	EXPECT_THROW(Visible.Select(Extra, [](EPart) -> std::unique_ptr<CPartLayout> { throw std::bad_alloc(); }), std::bad_alloc);
	ASSERT_TRUE(Visible.Projected());
	ASSERT_EQ(Visible.Active().size(), 1u);
	EXPECT_EQ(Visible.Active().front(), Frame.Active().front());

	Visible.Select(Selection, Create);
	Visible.Update(Measure);
	EXPECT_FALSE(Visible.Projected());
	EXPECT_EQ(Visible.Active().front(), pOriginal);
	EXPECT_EQ(Visible.Layout().Lines().front().m_Size, vec2(148.f, 25.f));
	EXPECT_EQ(Frame.Layout().Lines().front().m_Size, vec2(85.f, 33.f));
}
