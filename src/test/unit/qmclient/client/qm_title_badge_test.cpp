#include <engine/shared/json.h>
#include <engine/shared/jsonwriter.h>

#include <game/client/components/qmclient/qm_title_badge.h>
#include <game/client/components/qmclient/qmclient_utils.h>

#include <gtest/gtest.h>

#include <memory>

namespace
{
	using CJson = std::unique_ptr<json_value, decltype(&json_value_free)>;
	CJson ReadJson(const char *pText)
	{
		return CJson(json_parse(pText, str_length(pText)), json_value_free);
	}
}

TEST(QmTitleBadge, LargerLabelKeepsTheCapsuleHeight)
{
	EXPECT_FLOAT_EQ(QmTitleBadgeLabelFontSize(24.0f), 16.0f);
	const vec2 Size = QmTitleBadgeSize(96.0f, 16.0f);
	EXPECT_FLOAT_EQ(Size.x, 150.0f);
	EXPECT_FLOAT_EQ(Size.y, 24.0f);
	const vec2 Large = QmTitleBadgeSize(288.0f, 48.0f);
	EXPECT_FLOAT_EQ(Large.x, 450.0f);
	EXPECT_FLOAT_EQ(Large.y, 72.0f);
}

TEST(QmTitleBadge, DisplayTextKeepsLiteralBracketsInBothStyles)
{
	SQmTitleAppearance Text;
	Text.m_BackdropEnabled = false;
	EXPECT_EQ(QmTitleDisplayText("猫", Text), "「猫」");
	EXPECT_EQ(QmTitleDisplayText("[猫]", Text), "「[猫]」");
	EXPECT_EQ(QmTitleDisplayText("[猫]", {}), "[猫]");
	EXPECT_TRUE(QmTitleDisplayText("", Text).empty());
	EXPECT_TRUE(QmTitleDisplayText(nullptr, Text).empty());
	Text.m_TextBrackets = false;
	EXPECT_EQ(QmTitleDisplayText("猫", Text), "猫");
	EXPECT_TRUE(QmTitleDisplayText("", Text).empty());
	EXPECT_TRUE(QmTitleDisplayText(nullptr, {}).empty());
}

TEST(QmTitleBadge, TextStylesKeepTheirPaletteWhenLocalWaveChanges)
{
	const unsigned aFirstColors[] = {0xff3636, 0x811d95, 0xffdc16, 0x00ffc8, 0x83efff};
	for(int Style = 1; Style <= 5; ++Style)
	{
		SCOPED_TRACE(Style);
		CTextCursor Still, Wave;
		Still.m_FontSize = Wave.m_FontSize = 12.0f;
		auto Appearance = QmLegacyTitleAppearance({EQmTitleBadgeStyle::MOON, 0xa879e8, 100, Style});
		Appearance.m_TextShimmer = false;
		QmPrepareTitleTextCursor(Still, "「猫A」", Appearance, false, 0.0);
		QmPrepareTitleTextCursor(Wave, "「猫A」", Appearance, true, 0.5);
		ASSERT_FALSE(Still.m_vColorSplits.empty());
		EXPECT_EQ(Still.m_vColorSplits.front().m_Color.Pack(false), aFirstColors[Style - 1]);
		if(Style == 5)
			EXPECT_EQ(Still.m_vColorSplits.back().m_ColorEnd.Pack(false), 0x2437e6u);
		ASSERT_EQ(Still.m_vColorSplits.size(), Wave.m_vColorSplits.size());
		for(size_t i = 0; i < Still.m_vColorSplits.size(); ++i)
		{
			EXPECT_EQ(Still.m_vColorSplits[i].m_Color, Wave.m_vColorSplits[i].m_Color);
			EXPECT_EQ(Still.m_vColorSplits[i].m_ColorEnd, Wave.m_vColorSplits[i].m_ColorEnd);
		}
		EXPECT_TRUE(Still.m_vCharOffsets.empty());
		ASSERT_EQ(Wave.m_vCharOffsets.size(), 4u);
		EXPECT_EQ(Wave.m_vCharOffsets[2].m_CharIndex, str_length("「猫"));
		EXPECT_NE(Wave.m_vCharOffsets[0].m_YOffset, Wave.m_vCharOffsets[1].m_YOffset);
	}
}

TEST(QmTitleBadge, NameplateScaleChangesTheWholeCapsuleAndCanReturnToDefault)
{
	const float NameFontSize = 30.0f;
	for(const int Scale : {100, 50, 200, 125, 100})
	{
		SCOPED_TRACE(Scale);
		const float Height = QmNameplateTitleHeight(NameFontSize, Scale);
		const float LabelFontSize = QmTitleBadgeLabelFontSize(Height);
		const vec2 Size = QmTitleBadgeSize(LabelFontSize * 4.0f, LabelFontSize);
		EXPECT_FLOAT_EQ(Size.y, 24.0f * Scale / 100.0f);
		EXPECT_FLOAT_EQ(Size.x, 118.0f * Scale / 100.0f);
	}
}

TEST(QmTitleBadge, ReusedTitleTracksUtf8BoundariesPrefixAndAppearance)
{
	CQmTitleTextRun Run;
	SQmTitleAppearance Appearance;
	Appearance.m_TextShimmer = false;
	Appearance.m_TextColorMode = EQmTitleTextColorMode::CUSTOM;
	Appearance.m_TextColor = 0x123456;
	CTextCursor First;
	First.m_CharCount = 7;
	Run.Apply(First, "星A", Appearance, false, 0.0);
	ASSERT_EQ(First.m_vColorSplits.size(), 2u);
	EXPECT_EQ(First.m_vColorSplits[0].m_CharIndex, 7);
	EXPECT_EQ(First.m_vColorSplits[0].m_Length, 3);
	EXPECT_EQ(First.m_vColorSplits[1].m_CharIndex, 10);
	EXPECT_TRUE(Run.Matches("星A", Appearance));
	CTextCursor Next;
	Run.Apply(Next, "A星", Appearance, false, 0.0);
	ASSERT_EQ(Next.m_vColorSplits.size(), 2u);
	EXPECT_EQ(Next.m_vColorSplits[1].m_CharIndex, 1);
	EXPECT_EQ(Next.m_vColorSplits[1].m_Length, 3);
	EXPECT_EQ(Next.m_vColorSplits[1].m_Color, ColorRGBA(0x123456));
	Appearance.m_TextColor = 0xff1020;
	EXPECT_FALSE(Run.Matches("A星", Appearance));
	CTextCursor Changed;
	Run.Apply(Changed, "A星", Appearance, false, 0.0);
	ASSERT_EQ(Changed.m_vColorSplits.size(), 2u);
	EXPECT_EQ(Changed.m_vColorSplits[0].m_ColorEnd, ColorRGBA(0xff1020));
}

TEST(QmTitleBadge, MotionUsesCurrentTimeLengthAndFontEvenAfterSeekingBackwards)
{
	CQmTitleTextRun Run;
	SQmTitleAppearance Appearance;
	Appearance.m_TextColorMode = EQmTitleTextColorMode::CUSTOM;
	Appearance.m_TextColor = 0x123456;
	Appearance.m_TextShimmer = true;
	CTextCursor Start, HalfPeriod, Large, Long, Returned;
	Start.m_FontSize = HalfPeriod.m_FontSize = Long.m_FontSize = Returned.m_FontSize = 12.0f;
	Large.m_FontSize = 24.0f;
	Run.Apply(Start, "星A", Appearance, true, 0.0);
	Run.Apply(HalfPeriod, "星A", Appearance, true, 0.5 / 0.28);
	Run.Apply(Large, "星A", Appearance, true, 0.5 / 0.28);
	ASSERT_EQ(Start.m_vColorSplits.size(), 2u);
	ASSERT_EQ(HalfPeriod.m_vColorSplits.size(), 2u);
	ASSERT_EQ(HalfPeriod.m_vCharOffsets.size(), 2u);
	ASSERT_EQ(Large.m_vCharOffsets.size(), 2u);
	EXPECT_GT(Start.m_vColorSplits[0].m_Color.r, HalfPeriod.m_vColorSplits[0].m_Color.r);
	EXPECT_EQ(HalfPeriod.m_vColorSplits, Large.m_vColorSplits);
	EXPECT_FLOAT_EQ(HalfPeriod.m_vCharOffsets[1].m_YOffset * 2.0f, Large.m_vCharOffsets[1].m_YOffset);
	Run.Apply(Long, "0123456789星", Appearance, true, 0.5 / 0.28);
	ASSERT_EQ(Long.m_vColorSplits.size(), 11u);
	ASSERT_EQ(Long.m_vCharOffsets.size(), 11u);
	EXPECT_EQ(Long.m_vColorSplits.back().m_Length, 3);
	EXPECT_EQ(Long.m_vCharOffsets.back().m_CharIndex, 10);
	Run.Apply(Returned, "星A", Appearance, true, 0.0);
	EXPECT_EQ(Returned.m_vColorSplits, Start.m_vColorSplits);
	EXPECT_EQ(Returned.m_vCharOffsets, Start.m_vCharOffsets);
}

TEST(QmTitleBadge, NameplateScaleClampsToSupportedRange)
{
	EXPECT_FLOAT_EQ(QmNameplateTitleHeight(30.0f, 0), 12.0f);
	EXPECT_FLOAT_EQ(QmNameplateTitleHeight(30.0f, 300), 48.0f);
	EXPECT_FLOAT_EQ(QmNameplateTitleHeight(-1.0f, 100), 0.0f);
}

TEST(QmTitleBadge, ShortTextKeepsTheIconAndPadding)
{
	EXPECT_FLOAT_EQ(QmTitleBadgeSize(8.0f, 16.0f).x, 66.0f);
	EXPECT_FLOAT_EQ(QmTitleBadgeSize(0.0f, 16.0f).x, 66.0f);
	EXPECT_FLOAT_EQ(QmTitleBadgeSize(-1.0f, -1.0f).y, 0.0f);
}

TEST(QmTitleBadge, VisibleGlyphsAreCenteredDespiteDifferentFontBearings)
{
	const CUIRect Rect{10.0f, 20.0f, 150.0f, 24.0f};
	for(const CUIRect Bounds : {CUIRect{0.0f, 2.0f, 96.0f, 12.0f}, CUIRect{1.0f, 5.0f, 38.0f, 8.0f}, CUIRect{-1.0f, 3.0f, 48.0f, 16.0f}})
	{
		SCOPED_TRACE(::testing::Message() << "Bearing " << Bounds.x << ", " << Bounds.y);
		const vec2 Position = QmTitleBadgeTextPosition(Rect, Bounds);
		EXPECT_FLOAT_EQ(Position.x + Bounds.x + Bounds.w * 0.5f, 84.5f);
		EXPECT_FLOAT_EQ(Position.y + Bounds.y + Bounds.h * 0.5f, 32.0f);
	}
}

TEST(QmTitleBadge, ScaledCapsuleKeepsGlyphsCenteredInItsTextArea)
{
	const CUIRect Bounds{0.5f, 1.0f, 47.0f, 6.0f};
	const vec2 Position = QmTitleBadgeTextPosition({5.0f, 7.0f, 67.5f, 12.0f}, Bounds);
	EXPECT_FLOAT_EQ(Position.x + Bounds.x + Bounds.w * 0.5f, 38.5f);
	EXPECT_FLOAT_EQ(Position.y + Bounds.y + Bounds.h * 0.5f, 13.0f);
}

TEST(QmTitleBadge, VisualBoundsAreRelativeToTheBakedTextOrigin)
{
	CTextCursor Cursor;
	Cursor.SetPosition(vec2(10.0f, 20.0f));
	Cursor.m_HasVisualBoundingBox = true;
	Cursor.m_VisualLeft = 12.0f;
	Cursor.m_VisualRight = 62.0f;
	Cursor.m_VisualTop = 23.0f;
	Cursor.m_VisualBottom = 37.0f;
	const CUIRect Bounds = QmTitleBadgeVisualBounds(Cursor);
	EXPECT_FLOAT_EQ(Bounds.x, 2.0f);
	EXPECT_FLOAT_EQ(Bounds.y, 3.0f);
	EXPECT_FLOAT_EQ(Bounds.w, 50.0f);
	EXPECT_FLOAT_EQ(Bounds.h, 14.0f);
}

TEST(QmTitleBadge, MissingVisualBoundsUsesTheMeasuredCursorHeight)
{
	CTextCursor Cursor;
	Cursor.SetPosition(vec2(10.0f, 20.0f));
	Cursor.m_LongestLineWidth = 55.0f;
	Cursor.m_LineCount = 3;
	Cursor.m_AlignedFontSize = 14.0f;
	Cursor.m_AlignedLineSpacing = 2.0f;
	const CUIRect Bounds = QmTitleBadgeVisualBounds(Cursor);
	EXPECT_FLOAT_EQ(Bounds.x, 0.0f);
	EXPECT_FLOAT_EQ(Bounds.y, 0.0f);
	EXPECT_FLOAT_EQ(Bounds.w, 55.0f);
	EXPECT_FLOAT_EQ(Bounds.h, 48.0f);
}

TEST(QmTitleBadge, ExtremeThemeColorsKeepDarkSurfacesAndReadableText)
{
	const auto Luminance = [](ColorRGBA Color) {
		const auto Linear = [](float Channel) {
			return Channel <= 0.04045f ? Channel / 12.92f : std::pow((Channel + 0.055f) / 1.055f, 2.4f);
		};
		return Linear(Color.r) * 0.2126f + Linear(Color.g) * 0.7152f + Linear(Color.b) * 0.0722f;
	};
	for(size_t Style = 0; Style < QM_TITLE_BADGE_THEMES.size(); ++Style)
	{
		for(unsigned Rgb : {0xffffffu, 0x000000u, 0xffff00u, 0x78797au})
		{
			SCOPED_TRACE(Rgb);
			const auto P = QmTitleBadgePalette({static_cast<EQmTitleBadgeStyle>(Style), Rgb, 40}, 0.5f);
			EXPECT_LT(Luminance(P.m_BgDeep), Luminance(P.m_BgGlow));
			EXPECT_GT((Luminance(P.m_TextOnBgEnd) + 0.05f) / (Luminance(P.m_BgGlow) + 0.05f), 4.5f);
			EXPECT_GT((Luminance(P.m_TextNoBgEnd) + 0.05f) / 0.05f, 4.5f);
			for(const ColorRGBA Color : {P.m_BgDeep, P.m_BgGlow, P.m_NebulaDeep, P.m_Border, P.m_BorderBright, P.m_Accent,
				    P.m_CoreBright, P.m_TextOnBgStart, P.m_TextOnBgEnd, P.m_TextNoBgStart, P.m_TextNoBgEnd})
			{
				EXPECT_FLOAT_EQ(Color.a, 0.2f);
				if(Rgb != 0xffff00)
					EXPECT_LT(color_cast<ColorHSLA>(Color).s, 0.06f);
			}
		}
	}
}

TEST(QmTitleBadge, ThemeChangesOnlyReplaceDefaultConfigColor)
{
	const auto Moon = EQmTitleBadgeStyle::MOON;
	const auto Earth = EQmTitleBadgeStyle::EARTH;
	EXPECT_EQ(QmTitleThemeConfigColor(Moon), 0xbcb4b1u);
	EXPECT_EQ(QmTitleThemeRgb(Earth, QmTitleThemeConfigAfterStyleChange(Moon, Earth, QmTitleThemeConfigColor(Moon))), 0x3fa0e8u);
	EXPECT_EQ(QmTitleThemeConfigAfterStyleChange(Moon, Earth, 0x3c9980u), 0x3c9980u);
}

TEST(QmTitleBadge, ExplicitTextColorsAndShimmerKeepTheirOwnLayer)
{
	SQmTitleAppearance Appearance;
	Appearance.m_TextShimmer = false;
	Appearance.m_TextColorMode = EQmTitleTextColorMode::FOLLOW_SOLID;
	CTextCursor On, Off, Custom, Lit;
	QmPrepareTitleTextCursor(On, "星", Appearance, false, 0.0);
	Appearance.m_BackdropEnabled = false;
	QmPrepareTitleTextCursor(Off, "星", Appearance, false, 0.0);
	const auto Palette = QmTitleBadgePalette(Appearance);
	ASSERT_EQ(On.m_vColorSplits.size(), 1u);
	ASSERT_EQ(Off.m_vColorSplits.size(), 1u);
	EXPECT_EQ(On.m_vColorSplits[0].m_Color, Palette.m_TextOnBgStart);
	EXPECT_EQ(Off.m_vColorSplits[0].m_Color, Palette.m_TextNoBgEnd);
	Appearance.m_TextColorMode = EQmTitleTextColorMode::CUSTOM;
	Appearance.m_TextColor = 0x003366;
	QmPrepareTitleTextCursor(Custom, "星", Appearance, false, 0.0);
	Appearance.m_Style = EQmTitleBadgeStyle::SUN;
	Appearance.m_TextShimmer = true;
	QmPrepareTitleTextCursor(Lit, "星", Appearance, false, 0.0);
	ASSERT_EQ(Custom.m_vColorSplits.size(), 1u);
	ASSERT_EQ(Lit.m_vColorSplits.size(), 1u);
	EXPECT_EQ(Custom.m_vColorSplits[0].m_Color, ColorRGBA(0x003366));
	EXPECT_GT(Lit.m_vColorSplits[0].m_Color.b, Custom.m_vColorSplits[0].m_Color.b);
	EXPECT_FLOAT_EQ(Lit.m_vColorSplits[0].m_Color.a, Custom.m_vColorSplits[0].m_Color.a);
}

TEST(QmTitleBadge, TextStyleFitsBesideTheNameWithoutCapsulePadding)
{
	CTextCursor Cursor;
	Cursor.m_FontSize = 12.0f;
	Cursor.m_LineWidth = 70.0f;
	Cursor.m_X = 28.0f;
	SQmTitleAppearance Appearance;
	Appearance.m_BackdropEnabled = false;
	const CUIRect Rect = QmLayoutTitleBadge(Cursor, 36.0f, Appearance);
	EXPECT_EQ(Cursor.m_LineCount, 1);
	EXPECT_FLOAT_EQ(Rect.x, 28.0f);
	EXPECT_FLOAT_EQ(Rect.w, 36.0f);
	EXPECT_FLOAT_EQ(Rect.h, 12.0f);
	EXPECT_FLOAT_EQ(Cursor.m_X, 65.8f);
}

TEST(QmTitleBadge, InlinePlacementKeepsTheWholeCapsuleBeforeTheNickname)
{
	CTextCursor Cursor;
	Cursor.SetPosition(vec2(10.0f, 20.0f));
	Cursor.m_FontSize = 24.0f;
	const CUIRect Rect = QmLayoutTitleBadge(Cursor, 96.0f);
	EXPECT_FLOAT_EQ(Rect.x, 10.0f);
	EXPECT_FLOAT_EQ(Rect.y, 20.0f);
	EXPECT_FLOAT_EQ(Rect.w, 150.0f);
	EXPECT_FLOAT_EQ(Rect.h, 24.0f);
	EXPECT_GT(Cursor.m_X, Rect.x + Rect.w);
}

TEST(QmTitleBadge, InsufficientWidthWrapsTheWholeCapsule)
{
	CTextCursor Cursor;
	Cursor.SetPosition(vec2(10.0f, 20.0f));
	Cursor.m_X = 80.0f;
	Cursor.m_LineWidth = 150.0f;
	Cursor.m_FontSize = 24.0f;
	Cursor.m_AlignedFontSize = 26.0f;
	Cursor.m_AlignedLineSpacing = 2.0f;
	const CUIRect Rect = QmLayoutTitleBadge(Cursor, 96.0f);
	EXPECT_EQ(Cursor.m_LineCount, 2);
	EXPECT_FLOAT_EQ(Rect.x, 10.0f);
	EXPECT_FLOAT_EQ(Cursor.m_Y, 48.0f);
}

TEST(QmTitleBadge, NarrowLineScalesTheWholeCapsuleProportionally)
{
	CTextCursor Cursor;
	Cursor.m_FontSize = 24.0f;
	Cursor.m_LineWidth = 30.0f;
	const CUIRect Rect = QmLayoutTitleBadge(Cursor, 96.0f);
	EXPECT_LE(Rect.w, 30.0f);
	EXPECT_NEAR(Rect.w / Rect.h, 150.0f / 24.0f, 0.00001f);
	EXPECT_FLOAT_EQ(Cursor.m_X, 30.0f);
}

TEST(QmTitleBadge, ServerProfilePreservesBlackAndFullyTransparentAppearance)
{
	const auto Json = ReadJson(R"({"style":"sun","color":0,"opacity":0})");
	SQmTitleAppearance Appearance;
	ASSERT_TRUE(ParseQmTitleAppearance(Json.get(), Appearance));
	EXPECT_EQ(Appearance.m_Style, EQmTitleBadgeStyle::SUN);
	EXPECT_EQ(Appearance.m_Color, 0u);
	EXPECT_EQ(Appearance.m_Opacity, 0);
}

TEST(QmTitleBadge, ProfilesKeepLegacyCapsulesAndDetectTextStyleSupport)
{
	SQmTitleAppearance Appearance;
	bool TextStyleSupported = true;
	bool ExtendedSupported = true;
	const auto Legacy = ReadJson(R"({"style":"sun","color":0,"opacity":0})");
	ASSERT_TRUE(ParseQmTitleAppearance(Legacy.get(), Appearance, &TextStyleSupported, &ExtendedSupported));
	EXPECT_FALSE(TextStyleSupported);
	EXPECT_FALSE(ExtendedSupported);
	EXPECT_EQ(Appearance.m_TextStyle, 0);
	for(const int Style : {0, 1, 2, 3, 4, 5})
	{
		SCOPED_TRACE(Style);
		char aJson[128];
		str_format(aJson, sizeof(aJson), R"({"style":"sun","color":0,"opacity":0,"text_style":%d})", Style);
		const auto Profile = ReadJson(aJson);
		ASSERT_TRUE(ParseQmTitleAppearance(Profile.get(), Appearance, &TextStyleSupported, &ExtendedSupported));
		EXPECT_TRUE(TextStyleSupported);
		EXPECT_FALSE(ExtendedSupported);
		EXPECT_EQ(Appearance.m_BackdropEnabled, Style == 0);
		EXPECT_EQ(Appearance.m_TextColorMode, Style > 0 ? EQmTitleTextColorMode::CLASSIC : EQmTitleTextColorMode::FOLLOW_GRADIENT);
		EXPECT_EQ(Appearance.m_TextStyle, Style);
		EXPECT_EQ(Appearance.m_Style, EQmTitleBadgeStyle::SUN);
	}
}

TEST(QmTitleBadge, InvalidOrMissingAppearanceFallsBackAsOneUnit)
{
	for(const char *pJson : {"null", "[]", R"({"style":"sun","color":-1,"opacity":80})",
		    R"({"style":"sun","color":16777216,"opacity":80})", R"({"style":"moon","color":1,"opacity":101})",
		    R"({"style":"unknown","color":1,"opacity":80})", R"({"style":"sun","color":1.5,"opacity":80})",
		    R"({"style":"sun","color":1})", R"({"style":"moon","color":1,"opacity":80,"text_style":-1})",
		    R"({"style":"moon","color":1,"opacity":80,"text_style":6})", R"({"style":"sun","color":1,"opacity":80,"text_style":"1"})",
		    R"({"style":"sun","color":1,"opacity":80,"text_style":null})",
		    R"({"style":"sun","color":1,"opacity":80,"backdrop_enabled":1})",
		    R"({"style":"sun","color":1,"opacity":80,"backdrop_shape":"crest"})",
		    R"({"style":"sun","color":1,"opacity":80,"text_style":0,"text_color_mode":"classic"})",
		    R"({"style":"sun","color":1,"opacity":80,"text_style":5,"text_color_mode":"custom"})",
		    R"({"style":"sun","color":1,"opacity":80,"text_color":16777216})",
		    R"({"style":"sun","color":1,"opacity":80,"text_shimmer":null})"})
	{
		SCOPED_TRACE(pJson);
		const auto Json = ReadJson(pJson);
		SQmTitleAppearance Appearance{EQmTitleBadgeStyle::SUN, 0, 0};
		EXPECT_FALSE(ParseQmTitleAppearance(Json.get(), Appearance));
		EXPECT_EQ(Appearance, SQmTitleAppearance{});
	}
}

TEST(QmTitleBadge, PresenceCarriesAppearanceForMainAndDummy)
{
	const auto Json = ReadJson(R"({"server_time":1000,"presences":[
		{"server_address":"test:8303","player_id":3,"player_name":"Main","title":"自选文字","appearance":{"style":"sun","color":1193046,"opacity":35,"text_style":5},"issued_at":1000,"expires_at":1015},
		{"server_address":"test:8303","player_id":4,"player_name":"Dummy","title":"Legacy","issued_at":1000,"expires_at":1015}
	]})");
	SQmTitlePresenceParseResult Result;
	ASSERT_TRUE(ParseQmTitlePresencesJson(Json.get(), "test:8303", Result));
	const auto &Presences = Result.m_vPresences;
	ASSERT_EQ(Presences.size(), 2u);
	EXPECT_EQ(Presences[0].m_Appearance, QmLegacyTitleAppearance({EQmTitleBadgeStyle::SUN, 0x123456, 35, 5}));
	EXPECT_EQ(Presences[0].m_Title, "自选文字");
	EXPECT_EQ(Presences[1].m_Appearance, SQmTitleAppearance{});
	SQmTitlePresenceParseResult Other;
	ASSERT_TRUE(ParseQmTitlePresencesJson(Json.get(), "other:8303", Other));
	EXPECT_TRUE(Other.m_vPresences.empty());
}

TEST(QmTitleBadge, ExtendedAppearanceRoundTripsAcrossEveryThemeAndMode)
{
	for(size_t Style = 0; Style < QM_TITLE_BADGE_THEMES.size(); ++Style)
	{
		for(size_t Mode = 0; Mode < QM_TITLE_TEXT_COLOR_IDS.size(); ++Mode)
		{
			SQmTitleAppearance Original{static_cast<EQmTitleBadgeStyle>(Style), 0x123456, 35};
			Original.m_BackdropShape = static_cast<EQmTitleBackdropShape>((Style + Mode) % QM_TITLE_BACKDROP_IDS.size());
			Original.m_BackdropEnabled = Style % 2 == 0;
			Original.m_ShowLogo = false;
			Original.m_TextColorMode = static_cast<EQmTitleTextColorMode>(Mode);
			Original.m_TextStyle = Original.m_TextColorMode == EQmTitleTextColorMode::CLASSIC ? 4 : 0;
			Original.m_TextColor = 0x234567;
			Original.m_TextBrackets = false;
			Original.m_TextShimmer = false;
			CJsonStringWriter Writer;
			WriteQmTitleAppearance(Writer, Original, true, true);
			const auto Json = ReadJson(Writer.GetOutputString().c_str());
			bool Extended = false;
			SQmTitleAppearance Actual;
			ASSERT_TRUE(ParseQmTitleAppearance(Json.get(), Actual, nullptr, &Extended));
			EXPECT_TRUE(Extended);
			EXPECT_EQ(Original, Actual);
		}
	}
}

TEST(QmTitleBadge, LegacySerializationDoesNotClaimExtendedSupport)
{
	auto Original = QmLegacyTitleAppearance({EQmTitleBadgeStyle::SUN, 0x123456, 35, 2});
	EXPECT_FALSE(QmTitleNeedsExtendedAppearance(Original));
	CJsonStringWriter Writer;
	WriteQmTitleAppearance(Writer, Original, true, false);
	const auto Json = ReadJson(Writer.GetOutputString().c_str());
	bool Extended = true;
	SQmTitleAppearance Actual;
	ASSERT_TRUE(ParseQmTitleAppearance(Json.get(), Actual, nullptr, &Extended));
	EXPECT_FALSE(Extended);
	EXPECT_EQ(Actual, Original);
	Original.m_BackdropEnabled = true;
	EXPECT_TRUE(QmTitleNeedsExtendedAppearance(Original));
}
