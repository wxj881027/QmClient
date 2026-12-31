#include <game/client/QmUi/QmAnimationBackend.h>
#include <game/client/components/qmclient/chat_bubble_state.h>

#include <test/support/icon_benchmark_graphics.h>
#include <test/support/qm_real_ui_fixture.h>

#include <array>
#include <span>
#include <vector>

namespace
{
	class CBubbleGraphics : public CIconBenchmarkGraphics
	{
	public:
		std::vector<std::vector<TQuadVertices>> m_vLayers;
		std::array<ColorRGBA, 4> m_aLastColors{};
		int m_Begins = 0;
		int m_Ends = 0;
		int m_Highlights = 0;

		void QuadsBegin() override { ++m_Begins; }
		void QuadsEnd() override { ++m_Ends; }
		void QuadsDrawVertices(std::span<const TQuadVertices> Quads) override
		{
			EXPECT_EQ(m_Begins, m_Ends + 1);
			m_vLayers.emplace_back(Quads.begin(), Quads.end());
		}
		void SetColor4(ColorRGBA TopLeft, ColorRGBA TopRight, ColorRGBA BottomLeft, ColorRGBA BottomRight) override
		{
			m_aLastColors = {TopLeft, TopRight, BottomLeft, BottomRight};
		}
		void DrawRect(float, float, float, float, ColorRGBA, int, float) override
		{
			EXPECT_EQ(m_Begins, m_Ends);
			++m_Highlights;
		}
	};

	class QmChatBubbleGeometryIntegration : public qm_ui_test::CRealUiFixture
	{
	protected:
		CQmChatBubbleState m_State;
		ITextRender &Text() { return *m_Ui.TextRender(); }
		void SetUp() override
		{
			CRealUiFixture::SetUp();
			if(::testing::Test::HasFatalFailure())
				return;
			Text().SetFontPreset(EFontPreset::DEFAULT_FONT);
			Text().SetRenderFlags(TEXT_RENDER_FLAG_KERNING);
			Graphics().MapScreen(1, 2, 301, 202);
		}
		void TearDown() override
		{
			if(m_Ui.TextRender())
				m_State.Reset(Text());
			CRealUiFixture::TearDown();
		}
		void ExpectRestored()
		{
			EXPECT_EQ(Text().GetRenderFlags(), unsigned(TEXT_RENDER_FLAG_KERNING));
			float X0, Y0, X1, Y1;
			Graphics().GetScreen(&X0, &Y0, &X1, &Y1);
			EXPECT_EQ(X0, 1);
			EXPECT_EQ(Y0, 2);
			EXPECT_EQ(X1, 301);
			EXPECT_EQ(Y1, 202);
		}
	};
}

TEST(QmChatBubbleDraw, ComicPreservesLayerOrderTailAndFeatherColorsInOnePass)
{
	using namespace qm_chat_bubble;
	CBubbleGraphics Graphics;
	const vec2 Anchor(100, 200);
	const auto Bubble = Layout(Anchor, vec2(80, 20), 20, 0.5f, EStyle::COMIC);
	const auto Colors = Palette(EStyle::COMIC, false, {}, {}, 0.6f);
	Render(&Graphics, Bubble, Colors);
	EXPECT_EQ(Graphics.m_Begins, 1);
	EXPECT_EQ(Graphics.m_Ends, 1);
	EXPECT_EQ(Graphics.m_Highlights, 0);
	ASSERT_EQ(Graphics.m_vLayers.size(), 5u);
	const auto &Shadow = Graphics.m_vLayers[0];
	ASSERT_FALSE(Shadow.empty());
	EXPECT_EQ(Shadow.front()[0].m_Color, IGraphics::NormalizeColor(Colors.m_Shadow));
	EXPECT_EQ(Shadow.front()[2].m_Color.a, 0);
	EXPECT_EQ(Shadow.front()[2].m_Pos, Shadow.front()[1].m_Pos + vec2(1.25f, 1.5f));
	const auto &Fill = Graphics.m_vLayers[1];
	const auto &Inner = Graphics.m_vLayers[2];
	const auto &Border = Graphics.m_vLayers[3];
	const auto &Feather = Graphics.m_vLayers[4];
	const auto Outer = Contour(Bubble);
	ASSERT_EQ(Fill.size(), static_cast<size_t>(Outer.m_Count));
	ASSERT_EQ(Inner.size(), Fill.size());
	ASSERT_EQ(Border.size(), Fill.size());
	ASSERT_EQ(Feather.size(), Fill.size());
	const auto Outline = IGraphics::NormalizeColor(Colors.m_Outline);
	bool ReachedAnchor = false;
	for(size_t i = 0; i < Fill.size(); ++i)
	{
		SCOPED_TRACE(i);
		EXPECT_EQ(Fill[i][0].m_Pos, Bubble.m_Position + Bubble.m_Size * 0.5f);
		EXPECT_EQ(Fill[i][1].m_Color, IGraphics::NormalizeColor(Colors.m_Fill));
		EXPECT_EQ(Fill[i][2].m_Pos, Fill[i][3].m_Pos);
		EXPECT_EQ(Fill[i][1].m_Pos, Inner[i][3].m_Pos);
		EXPECT_EQ(Fill[i][2].m_Pos, Inner[i][2].m_Pos);
		EXPECT_EQ(Inner[i][0].m_Pos, Border[i][3].m_Pos);
		EXPECT_EQ(Inner[i][1].m_Pos, Border[i][2].m_Pos);
		EXPECT_EQ(Border[i][0].m_Pos, Outer.m_aPoints[i]);
		EXPECT_EQ(Border[i][0].m_Pos, Feather[i][0].m_Pos);
		EXPECT_EQ(Border[i][1].m_Pos, Feather[i][1].m_Pos);
		EXPECT_EQ(Feather[i][1].m_Pos, Feather[(i + 1) % Feather.size()][0].m_Pos);
		EXPECT_EQ(Feather[i][0].m_Color, Outline);
		EXPECT_EQ(Feather[i][1].m_Color, Outline);
		EXPECT_EQ(Feather[i][2].m_Color.a, 0);
		EXPECT_EQ(Feather[i][3].m_Color.a, 0);
		ReachedAnchor |= Feather[i][0].m_Pos == Anchor;
	}
	EXPECT_TRUE(ReachedAnchor);
	EXPECT_EQ(Feather.front()[0].m_Tex, vec2(0, 0));
	EXPECT_EQ(Feather.front()[1].m_Tex, vec2(1, 0));
	EXPECT_EQ(Feather.front()[2].m_Tex, vec2(0, 1));
	EXPECT_EQ(Feather.front()[3].m_Tex, vec2(1, 1));
	EXPECT_EQ(Graphics.m_aLastColors[0], Colors.m_Outline);
	EXPECT_EQ(Graphics.m_aLastColors[1], Colors.m_Outline);
	EXPECT_EQ(Graphics.m_aLastColors[2], Colors.m_Outline.WithAlpha(0));
	EXPECT_EQ(Graphics.m_aLastColors[3], Colors.m_Outline.WithAlpha(0));
}

TEST(QmChatBubbleDraw, CandyGradientMatchesItsInnerFeatherAcrossTheClosingEdge)
{
	using namespace qm_chat_bubble;
	CBubbleGraphics Graphics;
	const auto Bubble = Layout(vec2(100, 200), vec2(60, 24), 16, 1.0f, EStyle::CANDY);
	const auto Colors = Palette(EStyle::CANDY, false, {}, {}, 0.75f);
	Render(&Graphics, Bubble, Colors);
	ASSERT_EQ(Graphics.m_vLayers.size(), 5u);
	const auto &Fill = Graphics.m_vLayers[1];
	const auto &Inner = Graphics.m_vLayers[2];
	ASSERT_FALSE(Fill.empty());
	ASSERT_EQ(Fill.size(), Inner.size());
	bool ReachedBottomColor = false;
	for(size_t i = 0; i < Fill.size(); ++i)
	{
		SCOPED_TRACE(i);
		EXPECT_EQ(Fill[i][1].m_Color, Inner[i][3].m_Color);
		EXPECT_EQ(Fill[i][2].m_Color, Inner[i][2].m_Color);
		EXPECT_EQ(Fill[i][2].m_Color, Fill[(i + 1) % Fill.size()][1].m_Color);
		EXPECT_EQ(Fill[i][1].m_Color.a, IGraphics::NormalizeColor(Colors.m_Fill).a);
		EXPECT_EQ(Inner[i][0].m_Color, IGraphics::NormalizeColor(Colors.m_Outline));
		ReachedBottomColor |= Fill[i][1].m_Color == IGraphics::NormalizeColor(Colors.m_FillBottom);
	}
	EXPECT_TRUE(ReachedBottomColor);
	EXPECT_GT(Fill.front()[1].m_Color.g, Fill.front()[0].m_Color.g);
	EXPECT_EQ(Graphics.m_Highlights, 1);
}

TEST_F(QmChatBubbleGeometryIntegration, NativeMetricsProduceFiniteAnimatedTextAndBackground)
{
	CQmChatBubbleRenderContext Context(Text(), Graphics());
	Context.Apply([&] { Graphics().MapScreen(10, 20, 310, 220); });
	m_State.PrepareLayout(Text(), 14, 230, "same message");
	const auto Anchor = QmChatBubbleProjectAnchor({-100, -50, 100, 50}, {10, 20, 310, 220}, vec2(0, -25));
	ASSERT_TRUE(Anchor);
	const auto Geometry = QmChatBubbleGeometry(*Anchor, vec2(m_State.m_CachedTextWidth, m_State.m_CachedTextHeight), 0.92f, 12, 5, false);
	ASSERT_TRUE(Geometry);
	ASSERT_TRUE(QmChatBubbleTextSizeSafe(14 * 0.92f, 200, Graphics().ScreenHeight()));
	const size_t Before = Graphics().m_vRectSubmissions.size();
	Graphics().DrawRect(Geometry->m_Position.x, Geometry->m_Position.y, Geometry->m_Size.x, Geometry->m_Size.y, ColorRGBA(0, 0, 0, 1), IGraphics::CORNER_ALL, 10);
	CTextCursor Cursor;
	Cursor.m_FontSize = 14 * 0.92f;
	Cursor.m_LineWidth = 230 * 0.92f;
	Cursor.m_Flags = TEXTFLAG_RENDER;
	Cursor.SetPosition(Geometry->m_ContentPosition);
	Text().TextEx(&Cursor, "same message");
	EXPECT_EQ(Graphics().m_vRectSubmissions.size(), Before + 1);
	EXPECT_TRUE(std::isfinite(Cursor.m_AlignedFontSize));
	EXPECT_GT(Cursor.m_AlignedFontSize, 0);
	Context.Finish();
	ExpectRestored();
}

TEST_F(QmChatBubbleGeometryIntegration, CachedNativeLayoutRemainsUnscaledNearUnitScale)
{
	m_State.PrepareLayout(Text(), 14, 230, "same message");
	ASSERT_TRUE(m_State.m_TextContainerIndex.Valid());
	const auto Usage = m_State.m_TextContainerIndex.m_UseCount;
	const auto Geometry = QmChatBubbleGeometry(vec2(100, 80), vec2(m_State.m_CachedTextWidth, m_State.m_CachedTextHeight), 1.0005f, 0, 5, true);
	ASSERT_TRUE(Geometry);
	EXPECT_EQ(Geometry->m_ContentSize, Text().GetBoundingBoxTextContainer(m_State.m_TextContainerIndex).Size());
	Text().RenderTextContainer(m_State.m_TextContainerIndex, ColorRGBA(1, 1, 1, 1), ColorRGBA(0, 0, 0, 1), Geometry->m_ContentPosition.x, Geometry->m_ContentPosition.y);
	EXPECT_EQ(m_State.m_TextContainerIndex.m_UseCount, Usage);
	EXPECT_TRUE(m_State.m_TextContainerIndex.Valid());
}

TEST_F(QmChatBubbleGeometryIntegration, AnimationValueCanRecoverBeforeUtf8CharacterSelection)
{
	CQmAnimationBackend Animation;
	Animation.SetValue(1, EUiAnimProperty::WIDTH, std::numeric_limits<float>::quiet_NaN());
	EXPECT_FALSE(QmChatBubbleVisibleCharacters(Animation.GetValue(1, EUiAnimProperty::WIDTH), 4));
	Animation.SetValue(1, EUiAnimProperty::WIDTH, 2.6f);
	const auto Visible = QmChatBubbleVisibleCharacters(Animation.GetValue(1, EUiAnimProperty::WIDTH), 4);
	ASSERT_TRUE(Visible);
	char aVisible[32];
	str_utf8_copy_num(aVisible, "中abc", sizeof(aVisible), *Visible);
	EXPECT_STREQ(aVisible, "中ab");
}

TEST_F(QmChatBubbleGeometryIntegration, RejectedProjectionRestoresNativeContextWithoutDrawing)
{
	const auto Before = Graphics().m_Draws;
	{
		CQmChatBubbleRenderContext Context(Text(), Graphics());
		Context.Apply([&] { Graphics().MapScreen(10, 20, 310, 220); });
		EXPECT_FALSE(QmChatBubbleProjectAnchor({0, 0, 0, 100}, {10, 20, 310, 220}, vec2(0, 0)));
	}
	EXPECT_EQ(Graphics().m_Draws, Before);
	ExpectRestored();
}

TEST_F(QmChatBubbleGeometryIntegration, SubunitViewportGuardAgreesWithNativePixelFallback)
{
	CQmChatBubbleRenderContext Context(Text(), Graphics());
	Context.Apply([&] { Graphics().MapScreen(0, 0, 300, 0.5f); });
	ASSERT_TRUE(QmChatBubbleTextSizeSafe(14, 0.5f, Graphics().ScreenHeight()));
	CTextCursor Cursor;
	Cursor.m_FontSize = 14;
	Cursor.m_LineWidth = 230;
	Text().TextEx(&Cursor, "message");
	EXPECT_FLOAT_EQ(Cursor.m_AlignedFontSize, 14);
	Context.Finish();
	ExpectRestored();
}
