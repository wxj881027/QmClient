#include <engine/client/glyph_outline.h>

#include <game/client/components/qmclient/music_lyrics/music_world_lyrics.h>
#include <game/client/ui_rect.h>

#include <test/support/prediction_allocation_failure.h>
#include <test/support/qm_real_ui_fixture.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
	enum class EFailure
	{
		NONE,
		ALLOCATION,
		LENGTH,
		OTHER,
	};

	void FailOnce(EFailure &Failure)
	{
		const EFailure Requested = std::exchange(Failure, EFailure::NONE);
		if(Requested == EFailure::ALLOCATION)
			throw std::bad_alloc();
		if(Requested == EFailure::LENGTH)
			throw std::length_error("controlled world lyric device limit");
		if(Requested == EFailure::OTHER)
			throw std::logic_error("unrelated world lyric device failure");
	}

	class CWorldGraphics : public qm_ui_test::CRealUiTestGraphics
	{
	public:
		EFailure m_DrawFailure = EFailure::NONE;
		EFailure m_ContainerDeleteFailure = EFailure::NONE;
		int m_ContainerDeleteCalls = 0;
		int m_VertexColorCalls = 0;
		struct SGlyphUpload
		{
			size_t m_Width;
			size_t m_Height;
			std::vector<uint8_t> m_vPixels;
		};
		bool m_RecordGlyphUploads = false;
		std::vector<SGlyphUpload> m_vGlyphUploads;

		bool UpdateTextTexture(CTextureHandle Texture, CTextTextureUpload Upload) override
		{
			if(m_RecordGlyphUploads)
				Upload.View().Visit([&](const auto &Region, const uint8_t *pData) {
					m_vGlyphUploads.push_back({static_cast<size_t>(Region.m_Width), static_cast<size_t>(Region.m_Height), {pData, pData + Region.Size()}});
					return true;
				});
			return CRealUiTestGraphics::UpdateTextTexture(Texture, std::move(Upload));
		}

		CScreenRect m_LegacyDrawScreen{0, 0, 0, 0};
		bool m_CapturePreview = false;
		CScreenRect m_PreviewScreen{0, 0, 0, 0};

		void MapScreen(float X0, float Y0, float X1, float Y1) override
		{
			CRealUiTestGraphics::MapScreen(X0, Y0, X1, Y1);
			// 记录预览的投影。文字容器绘制时会临时平移屏幕来定位字形。
			if(std::exchange(m_CapturePreview, false))
				m_PreviewScreen = static_cast<const IGraphics &>(*this).GetScreen();
		}

		void QuadsDrawTL(const CQuadItem *pItems, int Num) override
		{
			if(m_RecordLegacyText && Num > 0)
				m_LegacyDrawScreen = static_cast<const IGraphics &>(*this).GetScreen();
			CRealUiTestGraphics::QuadsDrawTL(pItems, Num);
		}

		void SetColorVertex(const CColorVertex *pArray, size_t Num) override { ++m_VertexColorCalls; }

		void DeleteBufferContainer(int &Index, bool DestroyAll = true) override
		{
			++m_ContainerDeleteCalls;
			FailOnce(m_ContainerDeleteFailure);
			CRealUiTestGraphics::DeleteBufferContainer(Index, DestroyAll);
		}

		void RenderText(int Container, int Quads, int TextureSize, CTextureHandle Texture, CTextureHandle Outline, const ColorRGBA &Color, const ColorRGBA &OutlineColor) override
		{
			FailOnce(m_DrawFailure);
			CRealUiTestGraphics::RenderText(Container, Quads, TextureSize, Texture, Outline, Color, OutlineColor);
		}
	};

	class MusicWorldLyricsRenderer : public qm_ui_test::CRealUiFixture
	{
		CWorldGraphics m_Graphics;
		bool m_Ready = false;

	protected:
		QmMusicLyrics::CWorldLyricsState m_State;
		QmMusicLyrics::CWorldLyricsRenderer m_Renderer;
		qm_ui_test::CRealUiTestGraphics *UiGraphics() override { return &m_Graphics; }
		CWorldGraphics &Device() { return m_Graphics; }
		ITextRender &Text() { return *m_Ui.TextRender(); }

		void SetUp() override
		{
			CRealUiFixture::SetUp();
			if(HasFatalFailure())
				return;
			m_Ready = true;
			SetLine("abc");
			ASSERT_TRUE(m_State.Current().m_Active);
			PrepareCallerState();
		}

		void TearDown() override
		{
			if(m_Ready)
			{
				Device().m_DrawFailure = Device().m_ContainerDeleteFailure = EFailure::NONE;
				Device().m_FailBufferObjectCreate = Device().m_FailBufferContainerCreate = false;
				Device().m_BufferObjectDeleteFailure = qm_ui_test::CRealUiTestGraphics::EDeleteFailure::NONE;
				m_Renderer.Reset(Text());
			}
			CRealUiFixture::TearDown();
		}

		void SetLine(std::string_view Original, std::string_view Translation = {}, int Language = 0)
		{
			QmMusicLyrics::SSourceSnapshot Source{42, 1, 100, true, nullptr, Original, Translation, 1000};
			m_State.Update(true, 1, Source, Language, vec2(40, 80), 0.0);
		}

		void PrepareCallerState()
		{
			Device().MapScreen(100, 200, 900, 700);
			Text().SetFontPreset(EFontPreset::DEFAULT_FONT);
			Text().SetRenderFlags(TEXT_RENDER_FLAG_NO_X_BEARING);
			Text().TextColor({0.2f, 0.3f, 0.4f, 0.5f});
			Text().TextOutlineColor({0.6f, 0.7f, 0.8f, 0.9f});
			Text().TextSelectionColor({0.3f, 0.5f, 0.7f, 0.8f});
		}

		void ExpectCallerState()
		{
			float X0, Y0, X1, Y1;
			Device().GetScreen(&X0, &Y0, &X1, &Y1);
			EXPECT_FLOAT_EQ(X0, 100);
			EXPECT_FLOAT_EQ(Y0, 200);
			EXPECT_FLOAT_EQ(X1, 900);
			EXPECT_FLOAT_EQ(Y1, 700);
			EXPECT_EQ(Text().GetFontPreset(), EFontPreset::DEFAULT_FONT);
			EXPECT_EQ(Text().GetRenderFlags(), TEXT_RENDER_FLAG_NO_X_BEARING);
			EXPECT_EQ(Text().GetTextColor(), ColorRGBA(0.2f, 0.3f, 0.4f, 0.5f));
			EXPECT_EQ(Text().GetTextOutlineColor(), ColorRGBA(0.6f, 0.7f, 0.8f, 0.9f));
			EXPECT_EQ(Text().GetTextSelectionColor(), ColorRGBA(0.3f, 0.5f, 0.7f, 0.8f));
		}

		void Draw(QmMusicLyrics::EWorldLyricStyle Style = QmMusicLyrics::EWorldLyricStyle::CLASSIC, bool Effects = false, const QmMusicLyrics::SWorldLyricRenderPass &Pass = {})
		{
			m_Renderer.Render(Text(), Device(), m_State, vec2(40, 80), 2.0f, false, 1.0, Style, Effects, Pass);
		}

		void DrawAt(double Now, float Zoom, bool Zooming, vec2 Camera = vec2(40, 80))
		{
			m_Renderer.Render(Text(), Device(), m_State, Camera, Zoom, Zooming, Now, QmMusicLyrics::EWorldLyricStyle::CLASSIC, false, {});
		}
	};
}

TEST_F(MusicWorldLyricsRenderer, SuccessfulRowsReuseTheirContainerAndRestoreCallerState)
{
	ASSERT_NO_THROW(Draw());
	ExpectCallerState();
	ASSERT_EQ(Device().m_Buffers.size(), 1u);
	ASSERT_EQ(Device().m_Containers.size(), 1u);
	ASSERT_FALSE(Device().m_vTextSubmissions.empty());
	const int Container = Device().m_Containers.begin()->first;
	const int Buffer = Device().m_Containers.begin()->second;
	const int Deletes = Device().m_ContainerDeleteCalls;
	const auto Draws = Device().m_Draws;
	ASSERT_NO_THROW(DrawAt(1.0, 2.0f, false, {40.3f, 80.45f}));
	ExpectCallerState();
	EXPECT_EQ(Device().m_ContainerDeleteCalls, Deletes);
	ASSERT_EQ(Device().m_Containers.size(), 1u);
	EXPECT_EQ(Device().m_Containers.begin()->first, Container);
	EXPECT_EQ(Device().m_Containers.begin()->second, Buffer);
	EXPECT_GT(Device().m_Draws, Draws);
	m_Renderer.Reset(Text());
	EXPECT_TRUE(Device().m_Buffers.empty());
	EXPECT_TRUE(Device().m_Containers.empty());
}

TEST_F(MusicWorldLyricsRenderer, OpacityModulatesOriginalTranslationHeadingAndGlowWithoutRebaking)
{
	using namespace QmMusicLyrics;
	m_State.Reset();
	SWorldLyricSettings Settings;
	Settings.m_Effects = true;
	Settings.m_Title = "Song";
	const SSourceSnapshot Source{42, 1, 100, true, nullptr, "Original", "Translation", 1000};
	m_State.Update(true, 1, Source, 2, vec2(40, 80), 0.0, Settings);
	SWorldLyricRenderPass Pass;
	Draw(EWorldLyricStyle::CLASSIC, true, Pass);
	const auto vFull = Device().m_vTextSubmissions;
	ASSERT_GE(vFull.size(), 6u);
	const auto Containers = Device().m_Containers;
	Device().m_vTextSubmissions.clear();
	Pass.m_Opacity = 0.4f;
	Draw(EWorldLyricStyle::CLASSIC, true, Pass);
	ASSERT_EQ(Device().m_vTextSubmissions.size(), vFull.size());
	for(size_t i = 0; i < vFull.size(); ++i)
	{
		const auto &Partial = Device().m_vTextSubmissions[i];
		EXPECT_NEAR(Partial.m_TextColor.a, vFull[i].m_TextColor.a * 0.4f, 0.0001f);
		EXPECT_NEAR(Partial.m_OutlineColor.a, vFull[i].m_OutlineColor.a * 0.4f, 0.0001f);
	}
	EXPECT_EQ(Device().m_Containers, Containers);
	const int Decorations = Device().m_VertexColorCalls;
	Device().m_vTextSubmissions.clear();
	Pass.m_Opacity = 0;
	Draw(EWorldLyricStyle::CLASSIC, true, Pass);
	EXPECT_TRUE(Device().m_vTextSubmissions.empty());
	EXPECT_EQ(Device().m_VertexColorCalls, Decorations);
	EXPECT_EQ(Device().m_Containers, Containers);
	ExpectCallerState();
}

TEST_F(MusicWorldLyricsRenderer, HudScalingKeepsTheWorldAnchorAndReusesTextDuringEditing)
{
	using namespace QmMusicLyrics;
	const auto Bounds = [&](float Scale) {
		SGraphicsHudCapture Capture;
		Capture.m_Measure = true;
		Device().SetHudCapture(&Capture);
		SWorldLyricRenderPass Pass;
		Pass.m_Scale = Scale;
		m_Renderer.Render(Text(), Device(), m_State, vec2(40, 80), 2.0f, true, 1.0, EWorldLyricStyle::CLASSIC, false, Pass);
		Device().SetHudCapture(nullptr);
		return Capture;
	};
	const auto Normal = Bounds(1.0f);
	ASSERT_TRUE(Normal.Visible());
	const auto Containers = Device().m_Containers;
	const auto Double = Bounds(2.0f);
	ASSERT_TRUE(Double.Visible());
	EXPECT_NEAR(Double.m_Max.x - Double.m_Min.x, (Normal.m_Max.x - Normal.m_Min.x) * 2.0f, 0.0001f);
	EXPECT_NEAR(Double.m_Max.y - Double.m_Min.y, (Normal.m_Max.y - Normal.m_Min.y) * 2.0f, 0.0001f);
	const auto NormalCenter = (Normal.m_Min + Normal.m_Max) * 0.5f;
	const auto DoubleCenter = (Double.m_Min + Double.m_Max) * 0.5f;
	EXPECT_NEAR(DoubleCenter.x, NormalCenter.x, 0.01f);
	EXPECT_NEAR(DoubleCenter.y, NormalCenter.y, 0.01f);
	EXPECT_EQ(Device().m_Containers, Containers);
	ExpectCallerState();
}

TEST_F(MusicWorldLyricsRenderer, PlayerClearanceMovesBothRowsAtDoubleHudScaleWithoutRebaking)
{
	using namespace QmMusicLyrics;
	SetLine("Original", "Translation", 2);
	SWorldLyricRenderPass Pass;
	Pass.m_Scale = 2.0f;
	const auto Measure = [&] {
		SGraphicsHudCapture Capture;
		Capture.m_Measure = true;
		Device().SetHudCapture(&Capture);
		Draw(EWorldLyricStyle::CLASSIC, false, Pass);
		Device().SetHudCapture(nullptr);
		return Capture;
	};
	const auto Before = Measure();
	ASSERT_TRUE(Before.Visible());
	const auto Containers = Device().m_Containers;
	Pass.m_Player = {{40, 90}, 60};
	const auto After = Measure();
	ASSERT_TRUE(After.Visible());
	EXPECT_LT(After.m_Max.y, Before.m_Min.y);
	EXPECT_NEAR(After.m_Min.x, Before.m_Min.x, 0.01f);
	EXPECT_EQ(Device().m_Containers, Containers);
	EXPECT_EQ(m_State.Current().m_Anchor, vec2(40, 80));
	ExpectCallerState();
}

TEST_F(MusicWorldLyricsRenderer, SettledHudScaleBakesOnceAtTheActualScreenDensity)
{
	using namespace QmMusicLyrics;
	DrawAt(1.0, 2.0f, false);
	const auto Original = Device().m_Containers;
	ASSERT_EQ(Original.size(), 1u);
	SWorldLyricRenderPass Pass;
	Pass.m_Scale = 2.0f;
	Draw(EWorldLyricStyle::CLASSIC, false, Pass);
	const auto Larger = Device().m_Containers;
	ASSERT_EQ(Larger.size(), 1u);
	EXPECT_NE(Larger, Original);
	const auto Bytes = Device().m_BufferBytes;
	Draw(EWorldLyricStyle::CLASSIC, false, Pass);
	// 两倍字号和相机靠近一倍需要相同的字形密度，不再上传新字形。
	DrawAt(1.1, 1.0f, false);
	EXPECT_EQ(Device().m_Containers, Larger);
	EXPECT_EQ(Device().m_BufferBytes, Bytes);
	ExpectCallerState();
}

TEST_F(MusicWorldLyricsRenderer, PreviewFollowsTheCardAndRestoresTheMenuProjection)
{
	Device().m_TextBuffering = false;
	Device().m_RecordLegacyText = true;
	CUIRect Rect{170.0f, 240.0f, 290.0f, 80.0f};
	QmMusicLyrics::SWorldLyricRenderPass Pass;
	Pass.m_pPreview = &Rect;
	for(const float Top : {240.0f, 410.0f})
	{
		Rect.y = Top;
		Device().m_CapturePreview = true;
		Device().m_vLegacyDraws.clear();
		Draw(QmMusicLyrics::EWorldLyricStyle::CLASSIC, false, Pass);
		ExpectCallerState();
		ASSERT_FALSE(Device().m_vLegacyDraws.empty());
		ASSERT_FALSE(Device().m_CapturePreview);
		const auto &Screen = Device().m_PreviewScreen;
		const vec2 Origin = vec2(100, 200) - Screen.m_TopLeft / Screen.Size() * vec2(800, 500);
		EXPECT_NEAR(Origin.x, Rect.Center().x, 0.01f);
		EXPECT_NEAR(Origin.y, Rect.Center().y, 0.01f);
	}
}

TEST_F(MusicWorldLyricsRenderer, SettledLyricsKeepWorldLineHeightWhileDriftingByFractionalPixels)
{
	m_State.Reset();
	SetLine("H\nH");
	Device().m_TextBuffering = false;
	Device().m_RecordLegacyText = true;
	const vec2 Camera{40.3f, 80.45f};
	DrawAt(1.0, 2.0f, false, Camera);
	ASSERT_GE(Device().m_vLegacyDraws.size(), 2u);
	const auto Quad = Device().m_vLegacyDraws.back().m_Item;
	const auto Screen = Device().m_LegacyDrawScreen;
	const vec2 Scale = Device().ScreenSize() / Screen.Size();
	const auto Previous = Device().m_vLegacyDraws[Device().m_vLegacyDraws.size() - 2].m_Item;
	EXPECT_NEAR(Quad.m_Y - Previous.m_Y, QmMusicLyrics::world_lyrics::MAIN_SIZE, 0.001f);

	Device().m_vLegacyDraws.clear();
	DrawAt(1.0 + 1.0 / 240.0, 2.0f, false, Camera);
	ASSERT_FALSE(Device().m_vLegacyDraws.empty());
	const auto &NextQuad = Device().m_vLegacyDraws.back().m_Item;
	const auto &NextScreen = Device().m_LegacyDrawScreen;
	const float FirstY = (Quad.m_Y - Screen.m_TopLeft.y) * Scale.y;
	const float NextY = (NextQuad.m_Y - NextScreen.m_TopLeft.y) * Scale.y;
	const float DriftPixels = std::abs(NextY - FirstY);
	EXPECT_GT(DriftPixels, 0.001f);
	EXPECT_LT(DriftPixels, 0.999f);
	ExpectCallerState();
}

TEST_F(MusicWorldLyricsRenderer, AtlasOutlineUsesFivePercentAcrossBothUiThresholds)
{
	using namespace QmMusicLyrics;
	m_State.Reset();
	SetLine("H");
	Device().MapScreenToGameInterface(0.0f, 0.0f, 1.0f);
	const float DefaultPixels = world_lyrics::MAIN_SIZE * Device().ScreenPixelScale().y;
	PrepareCallerState();
	DrawAt(1.0, 1.0f, false);
	Device().m_RecordGlyphUploads = true;
	for(int Pixels : {17, 18, 48, 49})
	{
		SCOPED_TRACE(Pixels);
		Device().m_vGlyphUploads.clear();
		// 取像素档位的中间值，避免缩放换算后截断到相邻档位。
		DrawAt(1.0, DefaultPixels / (Pixels + 0.5f), false);
		ASSERT_EQ(Device().m_vGlyphUploads.size(), 2u);
		const auto &Fill = Device().m_vGlyphUploads.front();
		const auto &Outline = Device().m_vGlyphUploads.back();
		ASSERT_EQ(Fill.m_Width, Outline.m_Width);
		ASSERT_EQ(Fill.m_Height, Outline.m_Height);
		ASSERT_FALSE(Fill.m_vPixels.empty());
		ASSERT_GT(*std::max_element(Fill.m_vPixels.begin(), Fill.m_vPixels.end()), 0);
		std::vector<uint8_t> vExpected(Fill.m_vPixels.size());
		QmGrowGlyphOutlineContinuous(Fill.m_vPixels.data(), vExpected.data(), Fill.m_Width, Fill.m_Height, Pixels / 20.0f);
		EXPECT_EQ(Outline.m_vPixels, vExpected);
		ExpectCallerState();
	}
}

TEST_F(MusicWorldLyricsRenderer, FadeAndZoomFromNonDefaultDensityKeepTheBakedRows)
{
	using namespace QmMusicLyrics;
	m_State.Reset();
	SetLine("main", "translation", static_cast<int>(EDisplayLanguage::BILINGUAL));
	DrawAt(0.1, 1.6f, false);
	ASSERT_EQ(Device().m_Containers.size(), 2u);
	const auto Containers = Device().m_Containers;
	DrawAt(1.0, 1.6f, false);
	EXPECT_EQ(Device().m_Containers, Containers);
	DrawAt(1.1, 1.7f, true);
	EXPECT_EQ(Device().m_Containers, Containers);
	DrawAt(1.2, 2.0f, true);
	EXPECT_EQ(Device().m_Containers, Containers);
	DrawAt(1.3, 2.0f, false);
	ASSERT_EQ(Device().m_Containers.size(), 2u);
	for(const auto &Entry : Containers)
		EXPECT_FALSE(Device().m_Containers.contains(Entry.first));
	ExpectCallerState();
}

TEST_F(MusicWorldLyricsRenderer, ZoomFramesReuseTheContainerUntilTheZoomSettles)
{
	DrawAt(1.0, 1.5f, true);
	ASSERT_EQ(Device().m_Containers.size(), 1u);
	const int Container = Device().m_Containers.begin()->first;
	const auto Bytes = Device().m_BufferBytes;
	DrawAt(1.1, 2.0f, true);
	ASSERT_EQ(Device().m_Containers.size(), 1u);
	EXPECT_EQ(Device().m_Containers.begin()->first, Container);
	EXPECT_EQ(Device().m_BufferBytes, Bytes);
	DrawAt(1.2, 2.0f, false);
	ASSERT_EQ(Device().m_Containers.size(), 1u);
	EXPECT_GT(Device().m_BufferBytes, Bytes);
	ExpectCallerState();
}

TEST_F(MusicWorldLyricsRenderer, NewTranslationDuringZoomUsesTheExistingLyricDensity)
{
	using namespace QmMusicLyrics;
	DrawAt(1.0, 1.6f, false);
	SetLine("abc", "translation", static_cast<int>(EDisplayLanguage::BILINGUAL));
	DrawAt(1.1, 2.0f, true);
	ASSERT_EQ(Device().m_Containers.size(), 2u);
	const auto Containers = Device().m_Containers;
	DrawAt(1.2, 1.6f, false);
	EXPECT_EQ(Device().m_Containers, Containers);
	ExpectCallerState();
}

TEST_F(MusicWorldLyricsRenderer, MetadataAllocationFailureKeepsTheOldContainerUntilTheSameChangeCanRetry)
{
	const std::string Original(96, 'o');
	const std::string Translation(96, 't');
	m_State.Reset();
	SetLine(Original, Translation);
	ASSERT_NO_THROW(Draw());
	ASSERT_EQ(Device().m_Containers.size(), 1u);
	const int Container = Device().m_Containers.begin()->first;
	const int Buffer = Device().m_Containers.begin()->second;
	const int Deletes = Device().m_ContainerDeleteCalls;
	const auto Draws = Device().m_Draws;
	SetLine(Original, Translation, 1);
	bool Triggered;
	{
		CPredictionAllocationFailure Failure(0);
		Draw();
		Triggered = Failure.Triggered();
	}
	ASSERT_TRUE(Triggered);
	ExpectCallerState();
	EXPECT_EQ(Device().m_ContainerDeleteCalls, Deletes);
	EXPECT_EQ(Device().m_Draws, Draws);
	ASSERT_EQ(Device().m_Containers.size(), 1u);
	EXPECT_EQ(Device().m_Containers.begin()->first, Container);
	EXPECT_EQ(Device().m_Containers.begin()->second, Buffer);
	ASSERT_NO_THROW(Draw());
	ExpectCallerState();
	ASSERT_EQ(Device().m_Containers.size(), 1u);
	EXPECT_NE(Device().m_Containers.begin()->first, Container);
	EXPECT_FALSE(Device().m_Buffers.contains(Buffer));
	EXPECT_GT(Device().m_Draws, Draws);
}

TEST_F(MusicWorldLyricsRenderer, NativePoolRefusalReturnsFalseAndTheSameRowRetries)
{
	STextContainerIndex Occupied;
	CTextCursor Probe;
	Probe.m_Flags = 0;
	Probe.m_FontSize = 22.0f;
	// 保持唯一已分配槽位存活，使下一次领取必须经过真实pool的make_unique。
	ASSERT_TRUE(Text().CreateTextContainer(Occupied, &Probe, ""));
	ASSERT_EQ(Occupied.m_Index, 0);
	g_Config.m_QmPerfEnabled = true;
	Text().FlushQmTextRuntimeBudgetLog();
	bool Triggered;
	std::size_t Attempts;
	{
		CPredictionAllocationFailure Failure(0);
		Draw();
		Triggered = Failure.Triggered();
		Attempts = Failure.Attempts();
	}
	ASSERT_TRUE(Triggered);
	EXPECT_EQ(Attempts, 1u);
	// 真实Create的计数在pool领取前递增，排除前面的文本候选先抛异常。
	Text().FlushQmTextRuntimeBudgetLog();
	EXPECT_EQ(Text().QmTextRuntimeBudgetSnapshot().m_TextContainerNew, 1);
	ExpectCallerState();
	EXPECT_TRUE(Device().m_Buffers.empty());
	EXPECT_TRUE(Device().m_Containers.empty());
	EXPECT_TRUE(Device().m_vTextSubmissions.empty());
	ASSERT_NO_THROW(Draw());
	ExpectCallerState();
	EXPECT_EQ(Device().m_Buffers.size(), 1u);
	EXPECT_EQ(Device().m_Containers.size(), 1u);
	EXPECT_FALSE(Device().m_vTextSubmissions.empty());
	m_Renderer.Reset(Text());
	Text().DeleteTextContainer(Occupied);
	EXPECT_TRUE(Device().m_Buffers.empty());
	EXPECT_TRUE(Device().m_Containers.empty());
}

TEST_F(MusicWorldLyricsRenderer, BufferSubmissionFailuresKeepPartialOwnershipAndRetryWithoutLeaks)
{
	for(const bool FailContainer : {false, true})
	{
		SCOPED_TRACE(FailContainer);
		if(FailContainer)
			Device().m_FailBufferContainerCreate = true;
		else
			Device().m_FailBufferObjectCreate = true;
		ASSERT_NO_THROW(Draw());
		ExpectCallerState();
		EXPECT_EQ(Device().m_Buffers.size(), FailContainer ? 1u : 0u);
		EXPECT_TRUE(Device().m_Containers.empty());
		EXPECT_TRUE(Device().m_vTextSubmissions.empty());
		ASSERT_NO_THROW(Draw());
		ExpectCallerState();
		EXPECT_EQ(Device().m_Buffers.size(), 1u);
		EXPECT_EQ(Device().m_Containers.size(), 1u);
		EXPECT_FALSE(Device().m_vTextSubmissions.empty());
		m_Renderer.Reset(Text());
		EXPECT_TRUE(Device().m_Buffers.empty());
		EXPECT_TRUE(Device().m_Containers.empty());
		Device().m_vTextSubmissions.clear();
	}
}

TEST_F(MusicWorldLyricsRenderer, DrawFailuresRestoreCallerStateAndOnlyUnknownErrorsPropagate)
{
	ASSERT_NO_THROW(Draw());
	ASSERT_EQ(Device().m_Containers.size(), 1u);
	const int Container = Device().m_Containers.begin()->first;
	for(const EFailure Failure : {EFailure::ALLOCATION, EFailure::LENGTH, EFailure::OTHER})
	{
		SCOPED_TRACE(static_cast<int>(Failure));
		const auto Draws = Device().m_Draws;
		Device().m_DrawFailure = Failure;
		if(Failure == EFailure::OTHER)
			EXPECT_THROW(Draw(), std::logic_error);
		else
			EXPECT_NO_THROW(Draw());
		ExpectCallerState();
		EXPECT_EQ(Device().m_Draws, Draws);
		ASSERT_EQ(Device().m_Containers.size(), 1u);
		EXPECT_EQ(Device().m_Containers.begin()->first, Container);
		ASSERT_NO_THROW(Draw());
		ExpectCallerState();
		EXPECT_GT(Device().m_Draws, Draws);
		EXPECT_EQ(Device().m_Containers.begin()->first, Container);
	}
}

TEST_F(MusicWorldLyricsRenderer, ResetDeletionFailuresKeepTheOwnerAndRebuildTheSameContent)
{
	for(const EFailure Failure : {EFailure::ALLOCATION, EFailure::LENGTH, EFailure::OTHER})
	{
		SCOPED_TRACE(static_cast<int>(Failure));
		ASSERT_NO_THROW(Draw());
		ASSERT_EQ(Device().m_Containers.size(), 1u);
		const int Container = Device().m_Containers.begin()->first;
		const int Buffer = Device().m_Containers.begin()->second;
		Device().m_ContainerDeleteFailure = Failure;
		if(Failure == EFailure::OTHER)
			EXPECT_THROW(m_Renderer.Reset(Text()), std::logic_error);
		else
			EXPECT_NO_THROW(m_Renderer.Reset(Text()));
		ExpectCallerState();
		ASSERT_EQ(Device().m_Containers.size(), 1u);
		EXPECT_TRUE(Device().m_Containers.contains(Container));
		EXPECT_TRUE(Device().m_Buffers.contains(Buffer));
		ASSERT_NO_THROW(Draw());
		ExpectCallerState();
		ASSERT_EQ(Device().m_Containers.size(), 1u);
		EXPECT_NE(Device().m_Containers.begin()->first, Container);
		EXPECT_FALSE(Device().m_Buffers.contains(Buffer));
		m_Renderer.Reset(Text());
		EXPECT_TRUE(Device().m_Buffers.empty());
		EXPECT_TRUE(Device().m_Containers.empty());
	}
}

TEST_F(MusicWorldLyricsRenderer, FeatheredRevealSubmitsNoTextOrOutlineAtZeroAndReusesLayoutAcrossSeeks)
{
	using namespace QmMusicLyrics;
	m_State.Reset();
	const std::string Wording = "lyrics that wrap onto another row with variable width and words";
	SSourceSnapshot Source{42, 1, 100, true, nullptr, Wording, {}, 1000, 4000, 1000};
	m_State.Update(true, 1, Source, 0, vec2(40, 80), 0.0);
	Draw(EWorldLyricStyle::REVEAL);
	ExpectCallerState();
	EXPECT_TRUE(Device().m_vTextSubmissions.empty());
	// 完成排版后仍不可见的文字不应触发显存分配。
	EXPECT_TRUE(m_Renderer.HasRows());
	EXPECT_TRUE(Device().m_Containers.empty());
	EXPECT_TRUE(Device().m_Buffers.empty());

	Source.m_PositionMs = 1700;
	m_State.Update(true, 1, Source, 0, vec2(40, 80), 0.1);
	Draw(EWorldLyricStyle::REVEAL);
	ASSERT_FALSE(Device().m_vTextSubmissions.empty());
	ASSERT_EQ(Device().m_Containers.size(), 1u);
	const int Container = Device().m_Containers.begin()->first;
	const int Deletes = Device().m_ContainerDeleteCalls;
	Device().m_vTextSubmissions.clear();
	Source.m_PositionMs = 3000;
	m_State.Update(true, 1, Source, 0, vec2(40, 80), 0.2);
	// 提前留出设备替身的记录容量，只统计真实渲染路径上的分配。
	Device().m_vTextSubmissions.reserve(16);
	size_t Allocations;
	{
		CPredictionAllocationFailure Failure(0);
		Draw(EWorldLyricStyle::KARAOKE);
		Allocations = Failure.Attempts();
	}
	EXPECT_EQ(Allocations, 0u);
	EXPECT_FALSE(Device().m_vTextSubmissions.empty());
	Device().m_vTextSubmissions.clear();
	Source.m_PositionMs = 1000;
	m_State.Update(true, 1, Source, 0, vec2(40, 80), 0.3);
	Draw(EWorldLyricStyle::REVEAL);
	EXPECT_TRUE(Device().m_vTextSubmissions.empty());
	EXPECT_TRUE(Device().m_Containers.contains(Container));
	EXPECT_EQ(Device().m_ContainerDeleteCalls, Deletes);
	ExpectCallerState();
}

TEST_F(MusicWorldLyricsRenderer, CharacterPositionsUseRealWrappedLayoutAndUtf8Codepoints)
{
	Text().SetRenderFlags(TEXT_RENDER_FLAG_QM_NAMEPLATE | TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT | TEXT_RENDER_FLAG_QM_SUBPIXEL_OFFSET);
	STextContainerIndex Index;
	CTextCursor Cursor;
	Cursor.m_FontSize = 22.0f;
	Cursor.m_LineWidth = 90.0f;
	Cursor.m_TrackGlyphPositions = true;
	ASSERT_TRUE(Text().CreateTextContainer(Index, &Cursor, "écho echo echo echo echo echo"));
	EXPECT_GT(Text().GetTextContainerRenderedLineCount(Index), 1);
	vec2 First{}, Fraction{}, Last{};
	EXPECT_TRUE(Text().GetTextContainerCharacterPosition(Index, 0.0f, First));
	EXPECT_TRUE(Text().GetTextContainerCharacterPosition(Index, 0.5f, Fraction));
	EXPECT_TRUE(Text().GetTextContainerCharacterPosition(Index, 26.0f, Last));
	EXPECT_GT(Fraction.x, First.x);
	EXPECT_FLOAT_EQ(Fraction.y, First.y);
	EXPECT_GT(Last.y, First.y);
	Text().DeleteTextContainer(Index);
}

TEST_F(MusicWorldLyricsRenderer, OnlyTheSelectedLayerSubmitsLyricsAndOfflineSubmitsNeither)
{
	using namespace QmMusicLyrics;
	for(const auto Selected : {EWorldLyricLayer::FOREGROUND, EWorldLyricLayer::BACKGROUND})
		for(const auto Layer : {EWorldLyricLayer::BACKGROUND, EWorldLyricLayer::FOREGROUND})
			for(const bool Online : {false, true})
			{
				Device().m_vTextSubmissions.clear();
				Draw(EWorldLyricStyle::CLASSIC, false, {Selected, Layer, Online});
				EXPECT_EQ(Device().m_vTextSubmissions.empty(), !Online || Layer != Selected);
			}
}

TEST_F(MusicWorldLyricsRenderer, DisablingAtmosphereReleasesHeadingContainersWithoutRebuildingLyrics)
{
	using namespace QmMusicLyrics;
	m_State.Reset();
	SWorldLyricSettings Settings;
	Settings.m_Effects = true;
	Settings.m_Title = "Test song";
	const SSourceSnapshot Source{42, 1, 100, true, nullptr, "abc", {}, 1000};
	m_State.Update(true, 1, Source, 0, vec2(40, 80), 0.0, Settings);
	Draw(EWorldLyricStyle::CLASSIC, true);
	ASSERT_EQ(Device().m_Containers.size(), 3u);
	ASSERT_GT(Device().m_VertexColorCalls, 0);
	const int Deletes = Device().m_ContainerDeleteCalls;
	const int Decorations = Device().m_VertexColorCalls;
	Draw(EWorldLyricStyle::CLASSIC, false);
	EXPECT_EQ(Device().m_VertexColorCalls, Decorations);
	EXPECT_EQ(Device().m_Containers.size(), 1u);
	EXPECT_EQ(Device().m_ContainerDeleteCalls, Deletes + 2);
	ExpectCallerState();
}

TEST_F(MusicWorldLyricsRenderer, ClassicFloatCanUseTheOrangeGradientWithoutRebuildingTheLyric)
{
	using namespace QmMusicLyrics;
	Draw(EWorldLyricStyle::CLASSIC);
	ASSERT_EQ(Device().m_Containers.size(), 1u);
	const int LyricContainer = Device().m_Containers.begin()->first;
	const int Deletes = Device().m_ContainerDeleteCalls;
	Device().m_vTextSubmissions.clear();
	SWorldLyricSettings Settings;
	Settings.m_Palette = WorldLyricPalette(1);
	const SSourceSnapshot Source{42, 1, 100, true, nullptr, "abc", {}, 1000};
	m_State.Update(true, 1, Source, 0, vec2(40, 80), 0.2, Settings);
	Draw(EWorldLyricStyle::CLASSIC);
	EXPECT_EQ(Device().m_ContainerDeleteCalls, Deletes);
	EXPECT_TRUE(Device().m_Containers.contains(LyricContainer));
	EXPECT_EQ(Device().m_vTextSubmissions.size(), 3u);
	ExpectCallerState();
}
