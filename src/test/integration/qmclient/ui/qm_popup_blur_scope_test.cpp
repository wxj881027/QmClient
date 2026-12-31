// 验证真实 UI 模糊作用域的进入、继承、抑制与恢复。
#include <engine/client/optional_backdrop.h>
#include <engine/keys.h>

#include <game/client/QmUi/QmChatLineMenuLayout.h>
#include <game/client/QmUi/SecondaryPanel.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/components/hud_media_island_logic.h>

#include <test/support/qm_anim_test_helpers.h>
#include <test/support/qm_real_ui_fixture.h>
#include <test/support/qm_ui_test_client.h>

#include <array>
#include <limits>
#include <vector>

namespace
{
	class QmPopupBlurScope : public qm_ui_test::CRealUiFixture
	{
	protected:
		qm_ui_test::CTestUiClient m_Client;
		IClient *UiClient() override { return &m_Client; }
	};
}

TEST_F(QmPopupBlurScope, AnchoredConfirmationUsesRequestedPositionAndCanReopen)
{
	CUi::SConfirmPopupContext Context;
	Context.YesNoButtons();
	str_copy(Context.m_aMessage, "Download this asset?");
	m_Ui.ShowPopupConfirm(40, 50, &Context, false);
	const CUIRect *pPopup = m_Ui.GetPopupMenuRect(&Context);
	ASSERT_NE(pPopup, nullptr);
	EXPECT_FLOAT_EQ(pPopup->x, 40);
	EXPECT_FLOAT_EQ(pPopup->y, 50);
	EXPECT_EQ(Context.m_Result, CUi::SConfirmPopupContext::UNSET);
	EXPECT_TRUE(m_Ui.CloseTopPopupMenu());
	EXPECT_FALSE(m_Ui.IsPopupOpen(&Context));
	m_Ui.ShowPopupConfirm(100, 150, &Context, false);
	pPopup = m_Ui.GetPopupMenuRect(&Context);
	ASSERT_NE(pPopup, nullptr);
	EXPECT_FLOAT_EQ(pPopup->x, 100);
	EXPECT_FLOAT_EQ(pPopup->y, 150);
	EXPECT_EQ(Context.m_Result, CUi::SConfirmPopupContext::UNSET);
	m_Ui.ClosePopupMenus();
}

TEST_F(QmPopupBlurScope, AnchoredConfirmationRepositionsAtViewportEdges)
{
	CUi::SConfirmPopupContext Context;
	Context.YesNoButtons();
	str_copy(Context.m_aMessage, "Download this asset?");
	const CUIRect Screen = *m_Ui.Screen();
	m_Ui.ShowPopupConfirm(Screen.w - 1, Screen.h - 1, &Context, false);
	const CUIRect *pPopup = m_Ui.GetPopupMenuRect(&Context);
	ASSERT_NE(pPopup, nullptr);
	EXPECT_GE(pPopup->x, Screen.x);
	EXPECT_GE(pPopup->y, Screen.y);
	EXPECT_LE(pPopup->x + pPopup->w, Screen.x + Screen.w);
	EXPECT_LE(pPopup->y + pPopup->h, Screen.y + Screen.h);
	m_Ui.ClosePopupMenus();
}

TEST_F(QmPopupBlurScope, DefaultConfirmationRetainsCenteredPlacement)
{
	CUi::SConfirmPopupContext Context;
	Context.YesNoButtons();
	str_copy(Context.m_aMessage, "Delete this asset?");
	m_Ui.ShowPopupConfirm(40, 50, &Context);
	const CUIRect *pPopup = m_Ui.GetPopupMenuRect(&Context);
	ASSERT_NE(pPopup, nullptr);
	const CUIRect Screen = *m_Ui.Screen();
	EXPECT_FLOAT_EQ(pPopup->x + pPopup->w * 0.5f, Screen.x + Screen.w * 0.5f);
	EXPECT_FLOAT_EQ(pPopup->y + pPopup->h * 0.5f, Screen.y + Screen.h * 0.5f);
	m_Ui.ClosePopupMenus();
}

TEST_F(QmPopupBlurScope, StandaloneScopeEnablesBlurAndRestoresState)
{
	EXPECT_FALSE(m_Ui.GaussianBlurScopeActive());
	{
		CUiScopedGaussianBlur PopupScope(&m_Ui);
		EXPECT_TRUE(m_Ui.GaussianBlurScopeActive());
		EXPECT_FLOAT_EQ(m_Ui.GaussianBlurScopeAlpha(), 1.0f);
	}
	EXPECT_FALSE(m_Ui.GaussianBlurScopeActive());
}

TEST_F(QmPopupBlurScope, NestedScopePreservesMenuFadeAndRestoresParent)
{
	for(float Alpha : {0.0f, 0.25f, 1.0f})
	{
		SCOPED_TRACE(Alpha);
		CUiScopedGaussianBlur MenuScope(&m_Ui, Alpha);
		{
			CUiScopedGaussianBlur PopupScope(&m_Ui);
			EXPECT_FLOAT_EQ(m_Ui.GaussianBlurScopeAlpha(), Alpha);
		}
		EXPECT_FLOAT_EQ(m_Ui.GaussianBlurScopeAlpha(), Alpha);
	}
	EXPECT_FALSE(m_Ui.GaussianBlurScopeActive());
}

TEST_F(QmPopupBlurScope, PopupCannotEscapeOuterSuppression)
{
	CUiScopedGaussianBlur MenuScope(&m_Ui, 0.25f);
	{
		CUiScopedGaussianBlurSuppression Suppression(&m_Ui);
		{
			CUiScopedGaussianBlur PopupScope(&m_Ui);
			EXPECT_FALSE(m_Ui.GaussianBlurScopeActive());
		}
		EXPECT_FALSE(m_Ui.GaussianBlurScopeActive());
	}
	EXPECT_TRUE(m_Ui.GaussianBlurScopeActive());
	EXPECT_FLOAT_EQ(m_Ui.GaussianBlurScopeAlpha(), 0.25f);
}

TEST_F(QmPopupBlurScope, DisabledPopupSuppressionRestoresIndependentScope)
{
	CUiScopedGaussianBlur PopupScope(&m_Ui);
	{
		CUiScopedGaussianBlurSuppression Suppression(&m_Ui, true);
		EXPECT_FALSE(m_Ui.GaussianBlurScopeActive());
	}
	EXPECT_TRUE(m_Ui.GaussianBlurScopeActive());
}

namespace
{
	// 仅替换 GPU 提交，缓存、失败闩和作用域逻辑均执行生产 CUi。
	class CBlurBoundaryGraphics : public CIconBenchmarkGraphics, public IOptionalBackdrop
	{
		int m_NextTarget = 0;
		uint32_t m_Generation = 0;

	public:
		using IGraphics::SetRenderScreenSize;

		bool m_TargetActive = false;
		void Present() { AdvanceBackdropSwap(); }
		uint64_t BackdropTargetPass() const override { return m_TargetActive ? static_cast<uint64_t>(m_BeginTargets) : 0; }
		int m_OptionalBegin = 0, m_OptionalEnd = 0, m_OptionalUses = 0;
		ivec2 m_TemporaryCopy{0, 0};
		void BeginBackdropCommands(ivec2 TemporaryCopy) override
		{
			++m_OptionalBegin;
			m_TemporaryCopy = TemporaryCopy;
		}
		void EndBackdropCommands() override { ++m_OptionalEnd; }
		void UseBackdropCommands() override { ++m_OptionalUses; }
		std::vector<SBackdropRegion> m_vRegions;
		void UseBackdropRegion(SBackdropRegion Region) override
		{
			++m_OptionalUses;
			m_vRegions.push_back(Region);
		}

		bool m_CaptureSupported = true, m_BlurSupported = true;
		bool m_CaptureSucceeds = true, m_BlurSucceeds = true;
		bool m_MultisampleTargets = false;
		int m_Captures = 0, m_Blurs = 0, m_Created = 0, m_Downsamples = 0;
		int m_Destroyed = 0;
		CRenderTargetHandle m_LastDrawn, m_LastCapture, m_LastDownsample, m_LastOutput;
		std::vector<int> m_vSurfacesAtCapture;
		std::vector<ivec2> m_vCreatedSizes;
		SGaussianBlurParams m_LastBlurParams{};
		std::array<CRenderTargetHandle, DUAL_KAWASE_PYRAMID_MAX_LEVELS> m_LastBlurTemporary{};
		int m_MultisampleTargetsCreated = 0;
		int m_BeginTargets = 0, m_EndTargets = 0;
		int m_Surfaces = 0;
		bool m_HasSdf = true;
		std::vector<std::pair<CUIRect, ColorRGBA>> m_vRectangles;
		struct SFreeformDraw
		{
			CFreeformItem m_Item;
			ColorRGBA m_Color;
		};
		std::vector<SFreeformDraw> m_vFreeforms;
		std::vector<std::pair<CUIRect, ColorRGBA>> m_vAntialiasEdges;
		int m_VertexColorCalls = 0;
		// 设备负责外缘羽化；这里记录该边界，不把它当作整面矩形填充。
		void DrawRoundedRectAntialias(float X, float Y, float W, float H, float, int, const ColorRGBA &Color) override
		{
			m_vAntialiasEdges.emplace_back(CUIRect{X, Y, W, H}, Color);
		}
		void DrawRect(float X, float Y, float W, float H, ColorRGBA Color, int, float) override
		{
			++m_Surfaces;
			m_vRectangles.emplace_back(CUIRect{X, Y, W, H}, Color);
		}
		bool HasRoundedRectSdf() override { return m_HasSdf; }
		bool HasRoundedRectSdfTexture() override { return false; }
		void TextureSet(CTextureHandle) override {}
		void QuadsBegin() override {}
		void SetColor(ColorRGBA Color) override { m_CurrentColor = Color; }
		void SetColorVertex(const CColorVertex *, size_t) override { ++m_VertexColorCalls; }
		void QuadsDrawFreeform(const CFreeformItem *pItems, int Count) override
		{
			for(int i = 0; i < Count; ++i)
				m_vFreeforms.push_back({pItems[i], m_CurrentColor});
		}
		void QuadsEnd() override {}
		std::vector<SRoundedRectSdfParams> m_vRoundedSubmissions;
		void RenderRoundedRectSdf(const SRoundedRectSdfParams &Params) override
		{
			++m_Surfaces;
			m_vRoundedSubmissions.push_back(Params);
		}
		std::vector<SRenderTargetDrawParams> m_vDraws;
		bool IsRenderTargetSupported() const override { return true; }
		bool IsBackbufferCaptureSupported() const override { return m_CaptureSupported; }
		bool IsRenderTargetGaussianBlurSupported() const override { return m_BlurSupported; }
		bool IsMultisampleRenderTargetSupported() const override { return m_MultisampleTargets; }
		int MultiSamplingCount() const override { return m_MultisampleTargets ? 4 : 0; }
		uint32_t GraphicsResourcesResetVersion() const override { return m_Generation; }
		void ResetDevice()
		{
			++m_Generation;
			m_TargetActive = false;
			m_NextTarget = 0;
		}
		CRenderTargetHandle CreateRenderTarget(int Width, int Height) override
		{
			EXPECT_GT(Width, 0);
			EXPECT_GT(Height, 0);
			const auto Handle = CreateRenderTargetHandle(m_NextTarget++, m_Generation);
			m_vCreatedSizes.emplace_back(Width, Height);
			++m_Created;
			return Handle;
		}
		CRenderTargetHandle CreateRenderTarget(int Width, int Height, int SampleCount) override
		{
			EXPECT_GT(SampleCount, 1);
			++m_MultisampleTargetsCreated;
			return CreateRenderTarget(Width, Height);
		}
		bool BeginRenderTarget(CRenderTargetHandle Target, ColorRGBA) override
		{
			EXPECT_TRUE(Target.IsValid());
			EXPECT_FALSE(m_TargetActive);
			m_TargetActive = true;
			++m_BeginTargets;
			return true;
		}
		void EndRenderTarget() override
		{
			EXPECT_TRUE(m_TargetActive);
			m_TargetActive = false;
			++m_EndTargets;
		}
		void DestroyRenderTarget(CRenderTargetHandle *pTarget) override
		{
			EXPECT_TRUE(pTarget->IsValid());
			++m_Destroyed;
			pTarget->Invalidate();
		}
		bool CaptureBackbufferToRenderTarget(CRenderTargetHandle Target) override
		{
			EXPECT_TRUE(Target.IsValid());
			++m_Captures;
			m_vSurfacesAtCapture.push_back(m_Surfaces);
			return m_CaptureSucceeds;
		}
		bool GaussianBlurRenderTarget(CRenderTargetHandle Source, const std::array<CRenderTargetHandle, DUAL_KAWASE_PYRAMID_MAX_LEVELS> &aTemporary, CRenderTargetHandle Destination, const SGaussianBlurParams &Params) override
		{
			EXPECT_TRUE(Source.IsValid());
			EXPECT_TRUE(aTemporary.front().IsValid());
			EXPECT_TRUE(Destination.IsValid());
			EXPECT_EQ(Source.Id(), m_LastDownsample.Id());
			EXPECT_NE(aTemporary.front().Id(), Source.Id());
			EXPECT_NE(aTemporary.front().Id(), Destination.Id());
			m_LastOutput = Destination;
			m_LastBlurParams = Params;
			m_LastBlurTemporary = aTemporary;
			++m_Blurs;
			return m_BlurSucceeds;
		}
		bool KarisDownsampleRenderTarget(CRenderTargetHandle Source, CRenderTargetHandle Destination) override
		{
			EXPECT_TRUE(Source.IsValid());
			EXPECT_TRUE(Destination.IsValid());
			EXPECT_NE(Source.Id(), Destination.Id());
			m_LastCapture = Source;
			m_LastDownsample = Destination;
			++m_Downsamples;
			return true;
		}
		void DrawRenderTarget(CRenderTargetHandle Target, const SRenderTargetDrawParams &Params) override
		{
			EXPECT_TRUE(Target.IsValid());
			m_LastDrawn = Target;
			m_vDraws.push_back(Params);
		}
		void GetScreen(float *pX0, float *pY0, float *pX1, float *pY1) const override
		{
			*pX0 = *pY0 = 0;
			*pX1 = 1920;
			*pY1 = 1080;
		}
		bool m_ClipEnabled = false;
		ColorRGBA m_CurrentColor{1.0f, 1.0f, 1.0f, 1.0f};
		void ClipEnable(int, int, int, int) override { m_ClipEnabled = true; }
		void ClipDisable() override { m_ClipEnabled = false; }
		void BlendNormal() override {}
	};

	class QmUiBlurGraphics : public ::testing::Test
	{
		qm_ui_test::CScopedRealUiConfig m_ConfigGuard;

	protected:
		CBlurBoundaryGraphics m_Graphics;
		qm_ui_test::CTestUiClient m_Client;
		qm_ui_test::CRealUiTestKernel m_Kernel{&m_Graphics, nullptr, nullptr, &m_Client};
		CUi m_Ui;
		CUiV2AnimationRuntime m_AnimRuntime;
		CUIRect m_Rect{20, 30, 100, 60};
		void SetUp() override { InitializeUi(true); }
		void InitializeUi(bool AdvanceClientFrame)
		{
			g_Config = CConfig();
			g_Config.m_QmGaussianBlur = 1;
			g_Config.m_QmBlurMode = 0;
			g_Config.m_QmBlurLevels = IGraphics::DUAL_KAWASE_PYRAMID_DEFAULT_LEVELS;
			g_Config.m_QmGraphicsTrace = 0;
			if(AdvanceClientFrame)
				m_Client.AdvanceFrame();
			m_Ui.Init(&m_Kernel);
			// 真实 UI 环境默认挂动画运行时（生产 gameclient 恒挂）；动效等级
			// 默认 0 时资格门仍禁动画，需要动画的测试显式开 FullMotion。
			m_Ui.SetQmAnimationRuntime(&m_AnimRuntime);
			m_Client.AttachAnimRuntime(&m_AnimRuntime);
		}
		void TearDown() override
		{
			m_Ui.ClosePopupMenus();
			m_Ui.SetQmAnimationRuntime(nullptr);
			g_Config.m_QmGaussianBlur = 0;
			{
				CUiScopedGaussianBlur ReleaseTargets(&m_Ui);
			}
			CUIRect::Init(nullptr, nullptr);
			CUIElementBase::Init(nullptr);
			CLineInput::Init(nullptr, nullptr, nullptr, nullptr);
		}
	};

	class QmUiLoadingBlurGraphics : public QmUiBlurGraphics
	{
		void SetUp() override { InitializeUi(false); }
	};
}

TEST_F(QmUiLoadingBlurGraphics, RepeatedLoadingFramesAtTickZeroOnlySampleTheirOwnImage)
{
	ASSERT_EQ(m_Client.PerfFrame(), 0u);
	for(int Step = 1; Step <= 3; ++Step)
	{
		EXPECT_FALSE(m_Ui.BackgroundFrameBegun());
		EXPECT_FALSE(m_Ui.PrepareGaussianBlur());
		m_Ui.BeginLoadingBackgroundFrame();
		m_Ui.BeginBackgroundFrame();
		ASSERT_TRUE(m_Ui.BackgroundFrameBegun());
		ASSERT_TRUE(m_Ui.GaussianBlurTargetReady());
		m_Ui.RenderGaussianBlur(m_Rect);
		EXPECT_EQ(m_Graphics.m_Captures, Step);
		EXPECT_EQ(m_Graphics.m_Blurs, Step);
		EXPECT_EQ(m_Graphics.m_OptionalBegin, Step);
		EXPECT_EQ(m_Graphics.m_OptionalEnd, Step);
		EXPECT_EQ(m_Graphics.m_vRegions.size(), static_cast<size_t>(Step));
		m_Graphics.Present();
		EXPECT_FALSE(m_Ui.BackgroundFrameBegun());
		EXPECT_FALSE(m_Ui.GaussianBlurTargetReady());
		EXPECT_FALSE(m_Ui.GaussianBlurTarget().IsValid());
		EXPECT_FALSE(m_Ui.RefreshGaussianBlurFromCurrentBackbuffer());
		EXPECT_EQ(m_Client.PerfFrame(), 0u);
	}
}

TEST_F(QmUiLoadingBlurGraphics, ReentrantLoadingReplacesMenuAndOverlayBeforePresentation)
{
	m_Ui.BeginBackgroundFrame();
	ASSERT_TRUE(m_Ui.RefreshGaussianBlurFromCurrentBackbuffer());
	ASSERT_TRUE(m_Ui.RefreshGaussianBlurFromCurrentBackbuffer());
	ASSERT_EQ(m_Graphics.m_Captures, 2);
	m_Ui.BeginLoadingBackgroundFrame();
	EXPECT_EQ(m_Graphics.m_Captures, 3);
	ASSERT_TRUE(m_Ui.RefreshGaussianBlurFromCurrentBackbuffer());
	ASSERT_TRUE(m_Ui.RefreshGaussianBlurFromCurrentBackbuffer());
	EXPECT_EQ(m_Graphics.m_Captures, 4);
	EXPECT_EQ(m_Graphics.m_Blurs, 4);
}

TEST_F(QmUiLoadingBlurGraphics, CaptureFailureIsRetriedOnlyOnTheNextImage)
{
	m_Graphics.m_CaptureSucceeds = false;
	m_Ui.BeginBackgroundFrame();
	EXPECT_FALSE(m_Ui.GaussianBlurTargetReady());
	m_Graphics.m_CaptureSucceeds = true;
	m_Ui.BeginBackgroundFrame();
	EXPECT_FALSE(m_Ui.PrepareGaussianBlur());
	EXPECT_FALSE(m_Ui.RefreshGaussianBlurFromCurrentBackbuffer());
	EXPECT_EQ(m_Graphics.m_Captures, 1);
	m_Graphics.Present();
	m_Ui.BeginBackgroundFrame();
	EXPECT_TRUE(m_Ui.GaussianBlurTargetReady());
	EXPECT_EQ(m_Graphics.m_Captures, 2);
	EXPECT_EQ(m_Graphics.m_Blurs, 1);
}

TEST_F(QmUiLoadingBlurGraphics, SameOffscreenHandleIsResampledAfterPresentation)
{
	auto Source = m_Graphics.CreateRenderTarget(1920, 1080);
	ASSERT_TRUE(m_Ui.PrepareGaussianBlurFromTarget(Source));
	ASSERT_TRUE(m_Ui.PrepareGaussianBlurFromTarget(Source));
	ASSERT_EQ(m_Graphics.m_Blurs, 1);
	m_Graphics.Present();
	EXPECT_FALSE(m_Ui.PrepareGaussianBlur());
	EXPECT_FALSE(m_Ui.GaussianBlurTarget().IsValid());
	ASSERT_TRUE(m_Ui.PrepareGaussianBlurFromTarget(Source));
	EXPECT_EQ(m_Graphics.m_Blurs, 2);
	EXPECT_EQ(m_Graphics.m_Captures, 0);
	m_Ui.ResetGaussianBlurFromTarget();
	m_Graphics.DestroyRenderTarget(&Source);
}

TEST_F(QmUiLoadingBlurGraphics, PreviouslyResolvedLayerIsNotAValidSourceForAnotherPresentation)
{
	m_Graphics.m_CaptureSupported = false;
	m_Graphics.m_MultisampleTargets = true;
	ASSERT_TRUE(m_Ui.BeginBackgroundLayer(ColorRGBA(0, 0, 0, 1)));
	m_Ui.BeginLoadingBackgroundFrame();
	EXPECT_FALSE(m_Ui.BackgroundFrameBegun());
	m_Ui.EndBackgroundLayer();
	m_Ui.BeginBackgroundFrame();
	ASSERT_TRUE(m_Ui.PrepareGaussianBlur());
	ASSERT_EQ(m_Graphics.m_Blurs, 1);
	m_Graphics.Present();
	m_Ui.BeginBackgroundFrame();
	EXPECT_FALSE(m_Ui.PrepareGaussianBlur());
	EXPECT_FALSE(m_Ui.GaussianBlurTargetReady());
	EXPECT_EQ(m_Graphics.m_Blurs, 1);
	EXPECT_EQ(m_Graphics.m_Captures, 0);
	m_Graphics.Present();
	ASSERT_TRUE(m_Ui.BeginBackgroundLayer(ColorRGBA(0, 0, 0, 1)));
	m_Ui.EndBackgroundLayer();
	m_Ui.BeginBackgroundFrame();
	EXPECT_TRUE(m_Ui.PrepareGaussianBlur());
	EXPECT_EQ(m_Graphics.m_Blurs, 2);
}

TEST_F(QmUiLoadingBlurGraphics, NestedTargetCanReadExistingImageButCannotReplaceIt)
{
	auto Target = m_Graphics.CreateRenderTarget(960, 540);
	ASSERT_TRUE(m_Graphics.BeginRenderTarget(Target, ColorRGBA(0, 0, 0, 1)));
	m_Ui.BeginBackgroundFrame();
	EXPECT_TRUE(m_Ui.BackgroundFrameBegun());
	EXPECT_FALSE(m_Ui.PrepareGaussianBlurFromTarget(Target));
	EXPECT_EQ(m_Graphics.m_Captures, 0);
	m_Graphics.EndRenderTarget();
	EXPECT_FALSE(m_Ui.BackgroundFrameBegun());
	ASSERT_TRUE(m_Graphics.BeginRenderTarget(Target, ColorRGBA(0, 0, 0, 1)));
	EXPECT_FALSE(m_Ui.BackgroundFrameBegun());
	m_Graphics.EndRenderTarget();

	m_Ui.BeginBackgroundFrame();
	ASSERT_TRUE(m_Ui.GaussianBlurTargetReady());
	ASSERT_TRUE(m_Graphics.BeginRenderTarget(Target, ColorRGBA(0, 0, 0, 1)));
	m_Ui.BeginLoadingBackgroundFrame();
	EXPECT_FALSE(m_Ui.RefreshGaussianBlurFromCurrentBackbuffer());
	EXPECT_TRUE(m_Ui.PrepareGaussianBlur());
	const vec4 Uv(0.1f, 0.9f, 0.25f, -0.2f);
	EXPECT_TRUE(m_Ui.GaussianBlurTarget(&Uv).IsValid());
	EXPECT_TRUE(m_Graphics.m_vRegions.empty());
	EXPECT_EQ(m_Graphics.m_OptionalUses, 1);
	EXPECT_EQ(m_Graphics.m_Captures, 1);
	m_Graphics.EndRenderTarget();
	EXPECT_TRUE(m_Ui.RefreshGaussianBlurFromCurrentBackbuffer());
	EXPECT_EQ(m_Graphics.m_Captures, 2);
	m_Graphics.DestroyRenderTarget(&Target);
}

TEST_F(QmUiLoadingBlurGraphics, CustomHudMaterialKeepsWholeTexture)
{
	m_Ui.BeginBackgroundFrame();
	SGraphicsHudCapture Hud;
	Hud.m_Scale = 0.45f;
	m_Graphics.SetHudCapture(&Hud);
	const vec4 Uv(0.1f, 0.9f, 0.25f, -0.2f);
	EXPECT_TRUE(m_Ui.GaussianBlurTarget(&Uv).IsValid());
	m_Graphics.SetHudCapture(nullptr);
	EXPECT_EQ(m_Graphics.m_OptionalUses, 1);
	EXPECT_TRUE(m_Graphics.m_vRegions.empty());
	m_Ui.RenderGaussianBlur(m_Rect);
	EXPECT_EQ(m_Graphics.m_OptionalUses, 2);
	EXPECT_EQ(m_Graphics.m_vRegions.size(), 1u);
	EXPECT_EQ(m_Graphics.m_Captures, 1);
}

TEST_F(QmUiLoadingBlurGraphics, TransformedHudPanelReadsOriginalClipWithRoundedEdges)
{
	m_Graphics.SetRenderScreenSize(1920, 1080);
	m_Ui.BeginBackgroundFrame();
	const CUIRect Clip{41.25f, 50.75f, 40.5f, 30.75f};
	m_Ui.ClipEnable(&Clip);
	for(float Scale : {0.45f, 1.0f, 1.75f})
	{
		SGraphicsHudCapture Hud;
		Hud.m_Scale = Scale;
		Hud.m_Offset = {0.57f, 0.28f};
		m_Graphics.SetHudCapture(&Hud);
		m_Ui.RenderGaussianBlur(m_Rect, 1.f, IGraphics::CORNER_ALL, 8.f);
		m_Graphics.SetHudCapture(nullptr);
		ASSERT_EQ(m_Graphics.m_vRegions.size(), 1u);
		const auto &Area = m_Graphics.m_vRegions[0];
		// 平移改变面板画到哪里，不改变其读取的背景 UV。缩小时也要覆盖投影取整的邻居。
		const auto Pixels = Area.Scissor(1920, 1080);
		EXPECT_LE(Pixels.m_X0, 40);
		EXPECT_GE(Pixels.m_X1, 83);
		EXPECT_LE(Pixels.m_Y0, 997);
		EXPECT_GE(Pixels.m_Y1, 1031);
		EXPECT_LT(Pixels.m_X1 - Pixels.m_X0, 54);
		EXPECT_LT(Pixels.m_Y1 - Pixels.m_Y0, 44);
		m_Graphics.m_vRegions.clear();
	}
	m_Ui.ClipDisable();
	EXPECT_EQ(m_Graphics.m_Captures, 1);
	EXPECT_EQ(m_Graphics.m_OptionalUses, 3);
}

TEST_F(QmUiLoadingBlurGraphics, ProjectedPanelsClampBothTextureCornersAtOddSizes)
{
	m_Graphics.SetRenderScreenSize(1921, 1081);
	m_Ui.BeginBackgroundFrame();
	SGraphicsHudCapture Hud;
	Hud.m_Scale = 0.7f;
	Hud.m_Offset = {0.15f, 0.2f};
	m_Graphics.SetHudCapture(&Hud);
	m_Ui.RenderGaussianBlur({-4.5f, -2.5f, 80.f, 40.f});
	m_Ui.RenderGaussianBlur({1840.75f, 1039.5f, 81.f, 45.f});
	m_Graphics.SetHudCapture(nullptr);
	ASSERT_EQ(m_Graphics.m_vRegions.size(), 2u);
	const auto &TopLeft = m_Graphics.m_vRegions.front();
	EXPECT_EQ(TopLeft.m_U0, 0.f);
	EXPECT_EQ(TopLeft.m_V1, 1.f);
	EXPECT_LT(TopLeft.m_U1, 0.05f);
	EXPECT_GT(TopLeft.m_V0, 0.95f);
	const auto &BottomRight = m_Graphics.m_vRegions.back();
	EXPECT_EQ(BottomRight.m_U1, 1.f);
	EXPECT_EQ(BottomRight.m_V0, 0.f);
	EXPECT_GT(BottomRight.m_U0, 0.95f);
	EXPECT_LT(BottomRight.m_V1, 0.05f);
}

TEST_F(QmUiBlurGraphics, ForegroundSurfaceWithoutBackgroundBoundaryDoesNotCapture)
{
	EXPECT_FALSE(m_Ui.RefreshGaussianBlurFromCurrentBackbuffer());
	m_Ui.RenderGaussianBlur(m_Rect);
	EXPECT_FALSE(m_Ui.GaussianBlurTargetReady());
	EXPECT_EQ(m_Graphics.m_Captures, 0);
	EXPECT_EQ(m_Graphics.m_Blurs, 0);
	EXPECT_TRUE(m_Graphics.m_vDraws.empty());
}

TEST_F(QmUiBlurGraphics, IngameBackdropBecomesRequiredOnlyWhenSampled)
{
	m_Ui.BeginBackgroundFrame();
	EXPECT_EQ(m_Graphics.m_TemporaryCopy, ivec2(0, 0));
	EXPECT_EQ(m_Graphics.m_OptionalBegin, 1);
	EXPECT_EQ(m_Graphics.m_OptionalEnd, 1);
	EXPECT_EQ(m_Graphics.m_OptionalUses, 0);

	const CUIRect Clip{0.0f, 0.0f, 10.0f, 10.0f};
	m_Ui.ClipEnable(&Clip);
	m_Ui.RenderGaussianBlur(m_Rect);
	m_Ui.ClipDisable();
	EXPECT_EQ(m_Graphics.m_OptionalUses, 0);
	EXPECT_TRUE(m_Graphics.m_vDraws.empty());

	m_Ui.RenderGaussianBlur(m_Rect);
	EXPECT_EQ(m_Graphics.m_OptionalUses, 1);
	EXPECT_EQ(m_Graphics.m_Captures, 1);
	EXPECT_EQ(m_Graphics.m_Blurs, 1);
	ASSERT_EQ(m_Graphics.m_vDraws.size(), 1u);
}

TEST_F(QmUiBlurGraphics, MovingHudSamplesFollowFullScreenTextureWithoutRecapture)
{
	for(float X : {1600.0f, 130.0f, 1600.0f})
	{
		m_Client.AdvanceFrame();
		m_Ui.BeginBackgroundFrame();
		m_Ui.RenderGaussianBlur({X, 10, 240, 120});
		m_Ui.RenderGaussianBlur({20, 960, 300, 80});
		ASSERT_EQ(m_Graphics.m_vRegions.size(), 2u);
		ASSERT_EQ(m_Graphics.m_vDraws.size(), 2u);
		EXPECT_GT(m_Graphics.m_vRegions.front().m_V0, 0.8f);
		EXPECT_LT(m_Graphics.m_vRegions.back().m_V1, 0.2f);
		EXPECT_FLOAT_EQ(m_Graphics.m_vRegions.front().m_U0, X / 1920.0f);
		for(size_t i = 0; i < 2; ++i)
		{
			const auto &Region = m_Graphics.m_vRegions[i];
			const auto &Draw = m_Graphics.m_vDraws[i];
			EXPECT_FLOAT_EQ(Region.m_U0, Draw.m_U0);
			EXPECT_FLOAT_EQ(Region.m_U1, Draw.m_U1);
			EXPECT_FLOAT_EQ(Region.m_V0, Draw.m_V1);
			EXPECT_FLOAT_EQ(Region.m_V1, Draw.m_V0);
		}
		m_Graphics.m_vRegions.clear();
		m_Graphics.m_vDraws.clear();
	}
	EXPECT_EQ(m_Graphics.m_Captures, 3);
	EXPECT_EQ(m_Graphics.m_Blurs, 3);
}

TEST_F(QmUiBlurGraphics, SlidingPanelsOnlyRequestVisibleBackdropWithoutStretching)
{
	g_Config.m_QmDitherBanding = 1;
	g_Config.m_QmBlurMode = static_cast<int>(IGraphics::EBlurMode::DUAL);
	m_Ui.BeginBackgroundFrame();
	m_Ui.RenderGaussianBlur({-40, -20, 160, 100});
	m_Ui.RenderGaussianBlur({1800, 1000, 160, 100});
	ASSERT_EQ(m_Graphics.m_vRegions.size(), 2u);
	ASSERT_EQ(m_Graphics.m_vDraws.size(), 2u);
	const auto &First = m_Graphics.m_vRegions.front();
	const auto &Last = m_Graphics.m_vRegions.back();
	EXPECT_FLOAT_EQ(First.m_U0, 0.0f);
	EXPECT_FLOAT_EQ(First.m_U1, 120.0f / 1920.0f);
	EXPECT_FLOAT_EQ(First.m_V0, 1.0f - 80.0f / 1080.0f);
	EXPECT_FLOAT_EQ(First.m_V1, 1.0f);
	EXPECT_FLOAT_EQ(Last.m_U0, 1800.0f / 1920.0f);
	EXPECT_FLOAT_EQ(Last.m_U1, 1.0f);
	EXPECT_FLOAT_EQ(Last.m_V0, 0.0f);
	EXPECT_FLOAT_EQ(Last.m_V1, 1.0f - 1000.0f / 1080.0f);
	EXPECT_LT(m_Graphics.m_vDraws.front().m_U0, 0.0f);
	EXPECT_GT(m_Graphics.m_vDraws.front().m_V0, 1.0f);
	EXPECT_GT(m_Graphics.m_vDraws.back().m_U1, 1.0f);
	EXPECT_LT(m_Graphics.m_vDraws.back().m_V1, 0.0f);
	for(const auto &Draw : m_Graphics.m_vDraws)
		EXPECT_TRUE(Draw.m_DitherBand);
	EXPECT_EQ(m_Graphics.m_Captures, 1);
	EXPECT_EQ(m_Graphics.m_Blurs, 1);
}

TEST_F(QmUiBlurGraphics, NoiseBackdropDoesNotApplyCompositeDitherTwice)
{
	g_Config.m_QmDitherBanding = 1;
	g_Config.m_QmBlurMode = static_cast<int>(IGraphics::EBlurMode::NOISE);
	m_Ui.BeginBackgroundFrame();
	m_Ui.RenderGaussianBlur(m_Rect);
	ASSERT_EQ(m_Graphics.m_vDraws.size(), 1u);
	EXPECT_FALSE(m_Graphics.m_vDraws.front().m_DitherBand);
}

TEST_F(QmUiBlurGraphics, RequestingBlurTextureDirectlyKeepsPreparedBackdrop)
{
	m_Ui.BeginBackgroundFrame();
	ASSERT_TRUE(m_Ui.PrepareGaussianBlur());
	ASSERT_TRUE(m_Ui.GaussianBlurTargetReady());
	EXPECT_EQ(m_Graphics.m_OptionalUses, 0);

	EXPECT_TRUE(m_Ui.GaussianBlurTarget().IsValid());
	EXPECT_EQ(m_Graphics.m_OptionalUses, 1);
}

TEST_F(QmUiBlurGraphics, IslandAndMovingLyricsShareOnlyTheirTransformedTextureRegions)
{
	const CUIRect Screen{-40.f, -10.f, 400.f, 200.f};
	const vec4 Island = QmHudMediaIslandBackdropUv({80.f, 0.f, 100.f, 25.f}, Screen);
	const vec4 Lyrics = QmHudMediaIslandBackdropUv({180.25f, 125.5f, 90.f, 13.f}, Screen);
	for(const ivec2 Size : std::array{ivec2(1920, 1080), ivec2(3839, 2159)})
	{
		m_Client.AdvanceFrame();
		m_Graphics.SetRenderScreenSize(Size.x, Size.y);
		m_Ui.BeginBackgroundFrame();
		const auto Target = m_Ui.GaussianBlurTarget(&Island);
		ASSERT_TRUE(Target.IsValid());
		EXPECT_EQ(m_Ui.GaussianBlurTarget(&Lyrics), Target);
		ASSERT_EQ(m_Graphics.m_vRegions.size(), 2u);
		const auto &First = m_Graphics.m_vRegions.front();
		EXPECT_NEAR(First.m_U0, 0.3f - 1.f / Size.x, 0.01f / Size.x);
		EXPECT_NEAR(First.m_V1, 0.95f + 1.f / Size.y, 0.01f / Size.y);
		const auto &Last = m_Graphics.m_vRegions.back();
		EXPECT_LT(Last.m_V0, Lyrics.y + Lyrics.w);
		EXPECT_GT(Last.m_V1, Lyrics.y);
		EXPECT_GT(Last.m_U0, 0.54f);
		EXPECT_LT(Last.m_U1, 0.79f);
		m_Graphics.m_vRegions.clear();
	}
	EXPECT_EQ(m_Graphics.m_Captures, 2);
	EXPECT_EQ(m_Graphics.m_Blurs, 2);
	EXPECT_EQ(m_Graphics.m_OptionalUses, 4);
}

TEST_F(QmUiBlurGraphics, EdgeSamplingKeepsBothBilinearNeighborsAtFractionalPixels)
{
	m_Ui.BeginBackgroundFrame();
	const vec4 Uv = QmHudMediaIslandBackdropUv({-4.5f, -0.5f, 16.f, 10.f}, {0.f, 0.f, 1920.f, 1080.f});
	ASSERT_TRUE(m_Ui.GaussianBlurTarget(&Uv).IsValid());
	ASSERT_EQ(m_Graphics.m_vRegions.size(), 1u);
	const auto &Region = m_Graphics.m_vRegions.front();
	EXPECT_EQ(Region.m_U0, 0.f);
	EXPECT_EQ(Region.m_V1, 1.f);
	const auto Pixels = Region.Scissor(1920, 1080);
	EXPECT_EQ(Pixels.m_X0, 0);
	EXPECT_GE(Pixels.m_X1, 13);
	EXPECT_LE(Pixels.m_Y0, 1069);
	EXPECT_EQ(Pixels.m_Y1, 1080);
}

TEST_F(QmUiBlurGraphics, InvalidOrStaleUvKeepsWholeTextureUntilDeviceReset)
{
	m_Ui.BeginBackgroundFrame();
	const vec4 Uv(0.2f, 0.8f, 0.5f, -0.25f);
	const vec4 Invalid(std::numeric_limits<float>::quiet_NaN(), 0.7f, 0.4f, -0.1f);
	ASSERT_TRUE(m_Ui.GaussianBlurTarget(&Invalid).IsValid());
	m_Graphics.SetRenderScreenSize(2560, 1440);
	ASSERT_TRUE(m_Ui.GaussianBlurTarget(&Uv).IsValid());
	EXPECT_EQ(m_Graphics.m_OptionalUses, 2);
	EXPECT_TRUE(m_Graphics.m_vRegions.empty());
	m_Graphics.ResetDevice();
	EXPECT_FALSE(m_Ui.GaussianBlurTarget(&Uv).IsValid());
	EXPECT_EQ(m_Graphics.m_OptionalUses, 2);
}

TEST_F(QmUiBlurGraphics, DeviceResetDiscardsPublishedBackdropBeforeSameSlotIsReused)
{
	m_Ui.BeginBackgroundFrame();
	const auto Previous = m_Ui.GaussianBlurTarget();
	ASSERT_TRUE(Previous.IsValid());
	m_Graphics.ResetDevice();
	EXPECT_FALSE(m_Ui.GaussianBlurTargetReady());
	EXPECT_FALSE(m_Ui.GaussianBlurTarget().IsValid());
	EXPECT_FALSE(m_Ui.PrepareGaussianBlur());
	m_Client.AdvanceFrame();
	m_Ui.BeginBackgroundFrame();
	ASSERT_TRUE(m_Ui.GaussianBlurTargetReady());
	const auto Restored = m_Ui.GaussianBlurTarget();
	EXPECT_EQ(Restored.Id(), Previous.Id());
	EXPECT_NE(Restored.Generation(), Previous.Generation());
	EXPECT_EQ(m_Graphics.m_Blurs, 2);
	EXPECT_EQ(m_Graphics.m_Destroyed, 0);
	m_Ui.OnShutdown();
	EXPECT_EQ(m_Graphics.m_Destroyed, 3);
}

TEST_F(QmUiBlurGraphics, DeviceResetDoesNotEndOrSampleAnAbandonedMultisampleLayer)
{
	m_Graphics.m_CaptureSupported = false;
	m_Graphics.m_MultisampleTargets = true;
	ASSERT_TRUE(m_Ui.BeginBackgroundLayer(ColorRGBA(0, 0, 0, 1)));
	m_Graphics.ResetDevice();
	m_Ui.EndBackgroundLayer();
	EXPECT_TRUE(m_Graphics.m_vDraws.empty());
	EXPECT_EQ(m_Graphics.m_EndTargets, 0);
	ASSERT_TRUE(m_Ui.BeginBackgroundLayer(ColorRGBA(0, 0, 0, 1)));
	m_Ui.EndBackgroundLayer();
	EXPECT_EQ(m_Graphics.m_EndTargets, 1);
	EXPECT_EQ(m_Graphics.m_vDraws.size(), 1u);
	EXPECT_EQ(m_Graphics.m_Destroyed, 0);
}

TEST_F(QmUiBlurGraphics, ExplicitInputAliasingInternalOutputIsRejectedBeforeResize)
{
	m_Ui.BeginBackgroundFrame();
	const auto Previous = m_Ui.GaussianBlurTarget();
	ASSERT_TRUE(Previous.IsValid());
	m_Graphics.SetRenderScreenSize(3840, 2160);
	EXPECT_FALSE(m_Ui.PrepareGaussianBlurFromTarget(Previous));
	EXPECT_FALSE(m_Ui.GaussianBlurTargetReady());
	EXPECT_EQ(m_Graphics.m_Destroyed, 0);
	EXPECT_EQ(m_Graphics.m_Created, 3);
	EXPECT_EQ(m_Graphics.m_Downsamples, 1);
	EXPECT_TRUE(m_Graphics.m_vDraws.empty());
	m_Client.AdvanceFrame();
	m_Ui.BeginBackgroundFrame();
	EXPECT_TRUE(m_Ui.GaussianBlurTargetReady());
	EXPECT_EQ(m_Graphics.m_Blurs, 2);
}

TEST_F(QmUiBlurGraphics, CaptureSupportedBackgroundSkipsOffscreenLayer)
{
	m_Graphics.m_MultisampleTargets = true;
	EXPECT_FALSE(m_Ui.BeginBackgroundLayer(ColorRGBA(0.1f, 0.2f, 0.3f, 1.0f)));
	m_Ui.BeginBackgroundFrame();
	m_Ui.RenderGaussianBlur(m_Rect);
	EXPECT_EQ(m_Graphics.m_MultisampleTargetsCreated, 0);
	EXPECT_EQ(m_Graphics.m_Captures, 1);
	EXPECT_EQ(m_Graphics.m_Blurs, 1);
	EXPECT_TRUE(m_Ui.GaussianBlurTargetReady());
}

TEST_F(QmUiBlurGraphics, DualKawaseReusesQuarterResolutionTargetsFor4kOverlay)
{
	g_Config.m_QmBlurMode = static_cast<int>(IGraphics::EBlurMode::DUAL);
	m_Graphics.SetRenderScreenSize(3840, 2160);
	m_Ui.BeginBackgroundFrame();
	ASSERT_TRUE(m_Ui.RefreshGaussianBlurFromCurrentBackbuffer());

	EXPECT_EQ(m_Graphics.m_Blurs, 2);
	EXPECT_EQ(m_Graphics.m_LastBlurParams.m_Mode, IGraphics::EBlurMode::DUAL);
	EXPECT_EQ(m_Graphics.m_LastBlurParams.m_Levels, IGraphics::DUAL_KAWASE_PYRAMID_DEFAULT_LEVELS);
	const std::vector<ivec2> vExpectedSizes = {{1920, 1080}, {960, 540}, {480, 270}, {240, 135}};
	EXPECT_EQ(m_Graphics.m_vCreatedSizes, vExpectedSizes);
	EXPECT_EQ(m_Graphics.m_LastOutput.Id(), m_Graphics.m_LastDownsample.Id());
	EXPECT_EQ(m_Graphics.m_Downsamples, 2);
}

TEST_F(QmUiBlurGraphics, DualKawaseLevelsControlPyramidAllocationAndRebuild)
{
	g_Config.m_QmBlurMode = static_cast<int>(IGraphics::EBlurMode::DUAL);
	g_Config.m_QmBlurLevels = IGraphics::DUAL_KAWASE_PYRAMID_MAX_LEVELS;
	m_Ui.BeginBackgroundFrame();
	ASSERT_TRUE(m_Ui.RefreshGaussianBlurFromCurrentBackbuffer());

	ASSERT_EQ(m_Graphics.m_Blurs, 2);
	EXPECT_EQ(m_Graphics.m_LastBlurParams.m_Levels, IGraphics::DUAL_KAWASE_PYRAMID_MAX_LEVELS);
	const std::vector<ivec2> vExpectedSizes = {{960, 540}, {480, 270}, {240, 135}, {120, 68}, {60, 34}, {30, 17}};
	EXPECT_EQ(m_Graphics.m_vCreatedSizes, vExpectedSizes);
	for(int i = 0; i < IGraphics::DUAL_KAWASE_PYRAMID_MAX_LEVELS; ++i)
		EXPECT_TRUE(m_Graphics.m_LastBlurTemporary[i].IsValid());

	m_Graphics.m_vCreatedSizes.clear();
	g_Config.m_QmBlurLevels = IGraphics::DUAL_KAWASE_PYRAMID_MIN_LEVELS;
	m_Client.AdvanceFrame();
	m_Ui.BeginBackgroundFrame();
	ASSERT_TRUE(m_Ui.RefreshGaussianBlurFromCurrentBackbuffer());
	EXPECT_EQ(m_Graphics.m_Blurs, 4);
	EXPECT_EQ(m_Graphics.m_LastBlurParams.m_Levels, IGraphics::DUAL_KAWASE_PYRAMID_MIN_LEVELS);
	EXPECT_TRUE(m_Graphics.m_vCreatedSizes.empty());
	EXPECT_EQ(m_Graphics.m_Destroyed, IGraphics::DUAL_KAWASE_PYRAMID_MAX_LEVELS - IGraphics::DUAL_KAWASE_PYRAMID_MIN_LEVELS);
	EXPECT_TRUE(m_Graphics.m_LastBlurTemporary[0].IsValid());
	EXPECT_FALSE(m_Graphics.m_LastBlurTemporary[1].IsValid());
}

TEST_F(QmUiBlurGraphics, GaussianKeepsScreenSpaceRadiusForBothBackdropSources)
{
	m_Ui.BeginBackgroundFrame();
	ASSERT_EQ(m_Graphics.m_Blurs, 1);
	const std::vector<ivec2> vExpectedSizes = {{960, 540}, {480, 270}, {480, 270}};
	EXPECT_EQ(m_Graphics.m_vCreatedSizes, vExpectedSizes);
	EXPECT_EQ(m_Graphics.m_LastBlurParams.m_Radius, 4);
	EXPECT_FLOAT_EQ(m_Graphics.m_LastBlurParams.m_Sigma, 2.0f);

	auto Source = m_Graphics.CreateRenderTarget(1920, 1080);
	ASSERT_TRUE(m_Ui.PrepareGaussianBlurFromTarget(Source));
	ASSERT_EQ(m_Graphics.m_Blurs, 2);
	EXPECT_EQ(m_Graphics.m_LastDrawn.Id(), Source.Id());
	EXPECT_NE(m_Graphics.m_LastCapture.Id(), Source.Id());
	EXPECT_NE(m_Graphics.m_LastDownsample.Id(), Source.Id());
	EXPECT_NE(m_Graphics.m_LastBlurTemporary[0].Id(), Source.Id());
	EXPECT_EQ(m_Graphics.m_LastOutput.Id(), m_Graphics.m_LastDownsample.Id());
	EXPECT_EQ(m_Graphics.m_Destroyed, 0);
	ASSERT_FALSE(m_Graphics.m_vDraws.empty());
	EXPECT_FLOAT_EQ(m_Graphics.m_vDraws.back().m_W, 960.0f);
	EXPECT_FLOAT_EQ(m_Graphics.m_vDraws.back().m_H, 540.0f);
	EXPECT_EQ(m_Graphics.m_LastBlurParams.m_Radius, 4);
	EXPECT_FLOAT_EQ(m_Graphics.m_LastBlurParams.m_Sigma, 2.0f);
	m_Graphics.DestroyRenderTarget(&Source);
}

TEST_F(QmUiBlurGraphics, NoiseBlurModeAllocatesPyramidAndNativeResolutionDestination)
{
	g_Config.m_QmBlurMode = static_cast<int>(IGraphics::EBlurMode::NOISE);
	m_Ui.BeginBackgroundFrame();
	m_Ui.RenderGaussianBlur(m_Rect);

	ASSERT_EQ(m_Graphics.m_Blurs, 1);
	EXPECT_EQ(m_Graphics.m_LastBlurParams.m_Mode, IGraphics::EBlurMode::NOISE);
	EXPECT_NE(m_Graphics.m_LastOutput.Id(), m_Graphics.m_LastDownsample.Id());
	EXPECT_EQ(m_Graphics.m_LastBlurParams.m_Levels, IGraphics::DUAL_KAWASE_PYRAMID_DEFAULT_LEVELS);
	for(int i = 0; i < m_Graphics.m_LastBlurParams.m_Levels; ++i)
		EXPECT_TRUE(m_Graphics.m_LastBlurTemporary[i].IsValid());
	for(int i = m_Graphics.m_LastBlurParams.m_Levels; i < IGraphics::DUAL_KAWASE_PYRAMID_MAX_LEVELS; ++i)
		EXPECT_FALSE(m_Graphics.m_LastBlurTemporary[i].IsValid());
	const std::vector<ivec2> vExpectedSizes = {{960, 540}, {480, 270}, {240, 135}, {120, 68}, {1920, 1080}};
	EXPECT_EQ(m_Graphics.m_vCreatedSizes, vExpectedSizes);
}

TEST_F(QmUiBlurGraphics, ClippedPanelRequestsOnlyTheVisiblePartOfItsMask)
{
	m_Ui.BeginBackgroundFrame();
	const CUIRect Clip{120.f, 90.f, 80.f, 70.f};
	m_Ui.ClipEnable(&Clip);
	m_Ui.RenderGaussianBlur({10.f, 20.f, 600.f, 450.f});
	m_Ui.ClipDisable();
	ASSERT_EQ(m_Graphics.m_vRegions.size(), 1u);
	const auto &Region = m_Graphics.m_vRegions.front();
	const auto Screen = static_cast<IGraphics &>(m_Graphics).GetScreen();
	const float Width = Screen.m_BottomRight.x - Screen.m_TopLeft.x;
	const float Height = Screen.m_BottomRight.y - Screen.m_TopLeft.y;
	EXPECT_NEAR(Region.m_U0, (Clip.x - Screen.m_TopLeft.x) / Width, 1.1f / m_Graphics.ScreenWidth());
	EXPECT_NEAR(Region.m_U1, (Clip.x + Clip.w - Screen.m_TopLeft.x) / Width, 1.1f / m_Graphics.ScreenWidth());
	EXPECT_NEAR(Region.m_V0, 1.f - (Clip.y + Clip.h - Screen.m_TopLeft.y) / Height, 1.1f / m_Graphics.ScreenHeight());
	EXPECT_NEAR(Region.m_V1, 1.f - (Clip.y - Screen.m_TopLeft.y) / Height, 1.1f / m_Graphics.ScreenHeight());
}

TEST_F(QmUiBlurGraphics, LayerFallbackAvoidsSwapchainCaptureWhenCaptureUnsupported)
{
	m_Graphics.m_CaptureSupported = false;
	m_Graphics.m_MultisampleTargets = true;
	ASSERT_TRUE(m_Ui.BeginBackgroundLayer(ColorRGBA(0.1f, 0.2f, 0.3f, 1.0f)));
	m_Ui.EndBackgroundLayer();
	m_Ui.BeginBackgroundFrame();
	ASSERT_TRUE(m_Ui.RefreshGaussianBlurFromCurrentBackbuffer());
	m_Ui.RenderGaussianBlur(m_Rect);
	EXPECT_EQ(m_Graphics.m_MultisampleTargetsCreated, 1);
	EXPECT_EQ(m_Graphics.m_OptionalBegin, 1);
	EXPECT_EQ(m_Graphics.m_OptionalEnd, 1);
	EXPECT_EQ(m_Graphics.m_vRegions.size(), 1u);
	EXPECT_GT(m_Graphics.m_TemporaryCopy.x, 0);
	EXPECT_GT(m_Graphics.m_TemporaryCopy.y, 0);
	EXPECT_GE(m_Graphics.m_BeginTargets, 2); // 背景层和降采样
	EXPECT_EQ(m_Graphics.m_Captures, 0);
	EXPECT_EQ(m_Graphics.m_Blurs, 1);
	EXPECT_TRUE(m_Ui.GaussianBlurTargetReady());
}

TEST_F(QmUiBlurGraphics, EnablingBackbufferCaptureRetiresPreviousMultisampleLayer)
{
	m_Graphics.m_CaptureSupported = false;
	m_Graphics.m_MultisampleTargets = true;
	ASSERT_TRUE(m_Ui.BeginBackgroundLayer(ColorRGBA(0, 0, 0, 1)));
	m_Ui.EndBackgroundLayer();
	m_Ui.BeginBackgroundFrame();
	ASSERT_TRUE(m_Ui.PrepareGaussianBlur());
	EXPECT_EQ(m_Graphics.m_Captures, 0);
	m_Client.AdvanceFrame();
	m_Graphics.m_CaptureSupported = true;
	ASSERT_FALSE(m_Ui.BeginBackgroundLayer(ColorRGBA(0, 0, 0, 1)));
	m_Ui.BeginBackgroundFrame();
	ASSERT_TRUE(m_Ui.PrepareGaussianBlur());
	EXPECT_EQ(m_Graphics.m_Destroyed, 1);
	EXPECT_EQ(m_Graphics.m_Captures, 1);
	EXPECT_EQ(m_Graphics.m_Blurs, 2);
}

TEST_F(QmUiBlurGraphics, ExplicitPreviewUsesTheConfiguredDualKawaseLevelsWithoutNoiseUpscale)
{
	g_Config.m_QmBlurMode = static_cast<int>(IGraphics::EBlurMode::NOISE);
	g_Config.m_QmBlurLevels = IGraphics::DUAL_KAWASE_PYRAMID_MIN_LEVELS;
	auto Source = m_Graphics.CreateRenderTarget(1920, 1080);
	ASSERT_TRUE(m_Ui.PrepareGaussianBlurFromTarget(Source));
	EXPECT_EQ(m_Graphics.m_LastBlurParams.m_Mode, IGraphics::EBlurMode::DUAL);
	EXPECT_EQ(m_Graphics.m_LastBlurParams.m_Levels, IGraphics::DUAL_KAWASE_PYRAMID_MIN_LEVELS);
	EXPECT_EQ(m_Graphics.m_LastOutput.Id(), m_Graphics.m_LastDownsample.Id());
	m_Ui.ResetGaussianBlurFromTarget();
	g_Config.m_QmBlurLevels = IGraphics::DUAL_KAWASE_PYRAMID_MAX_LEVELS;
	ASSERT_TRUE(m_Ui.PrepareGaussianBlurFromTarget(Source));
	EXPECT_EQ(m_Graphics.m_LastBlurParams.m_Levels, IGraphics::DUAL_KAWASE_PYRAMID_MAX_LEVELS);
	EXPECT_EQ(m_Graphics.m_Blurs, 2);
	m_Graphics.DestroyRenderTarget(&Source);
}

TEST_F(QmUiBlurGraphics, ClippedBlurRectDoesNotPrepareDeferredBackdrop)
{
	m_Graphics.m_CaptureSupported = false;
	m_Graphics.m_MultisampleTargets = true;
	ASSERT_TRUE(m_Ui.BeginBackgroundLayer(ColorRGBA(0.1f, 0.2f, 0.3f, 1.0f)));
	m_Ui.EndBackgroundLayer();
	m_Ui.BeginBackgroundFrame();
	m_Graphics.m_vDraws.clear();

	const CUIRect Clip{0.0f, 0.0f, 10.0f, 10.0f};
	m_Ui.ClipEnable(&Clip);
	m_Ui.RenderGaussianBlur(m_Rect);
	m_Ui.ClipDisable();
	EXPECT_FALSE(m_Ui.GaussianBlurTargetReady());
	EXPECT_EQ(m_Graphics.m_Blurs, 0);
	EXPECT_TRUE(m_Graphics.m_vDraws.empty());

	m_Ui.RenderGaussianBlur(m_Rect);
	EXPECT_TRUE(m_Ui.GaussianBlurTargetReady());
	EXPECT_EQ(m_Graphics.m_Blurs, 1);
	EXPECT_FALSE(m_Graphics.m_vDraws.empty());
}

TEST_F(QmUiBlurGraphics, ResetClipStateClearsEmptyAndActiveClip)
{
	m_Graphics.m_ClipEnabled = true;
	m_Ui.ResetClipState();
	EXPECT_FALSE(m_Graphics.m_ClipEnabled);
	EXPECT_FALSE(m_Ui.IsClipped());

	CUIRect Clip = {0.0f, 0.0f, 100.0f, 100.0f};
	m_Ui.ClipEnable(&Clip);
	ASSERT_TRUE(m_Ui.IsClipped());
	m_Ui.ResetClipState();
	EXPECT_FALSE(m_Ui.IsClipped());
	EXPECT_FALSE(m_Graphics.m_ClipEnabled);
}

TEST_F(QmUiBlurGraphics, BackgroundCompositeClearsStaleClipBeforeFullScreenDraw)
{
	m_Graphics.m_CaptureSupported = false;
	m_Graphics.m_MultisampleTargets = true;
	m_Graphics.m_ClipEnabled = true;
	ASSERT_TRUE(m_Ui.BeginBackgroundLayer(ColorRGBA(0.0f, 0.0f, 0.0f, 1.0f)));
	m_Ui.EndBackgroundLayer();
	EXPECT_FALSE(m_Graphics.m_ClipEnabled);
	ASSERT_FALSE(m_Graphics.m_vDraws.empty());
}

TEST_F(QmUiBlurGraphics, BeginBackgroundFrameIsIdempotentPerFrame)
{
	m_Ui.BeginBackgroundFrame();
	m_Ui.BeginBackgroundFrame();
	EXPECT_TRUE(m_Ui.BackgroundFrameBegun());
	EXPECT_EQ(m_Graphics.m_Captures, 1);
	EXPECT_EQ(m_Graphics.m_Blurs, 1);
}

TEST_F(QmUiBlurGraphics, MultipleSurfacesCaptureAndBlurOnlyOncePerFrame)
{
	m_Ui.BeginBackgroundFrame();
	ASSERT_TRUE(m_Ui.GaussianBlurTargetReady());
	m_Ui.RenderGaussianBlur(m_Rect, 0.3f);
	m_Ui.RenderGaussianBlur({150, 30, 80, 40}, 0.7f);
	EXPECT_EQ(m_Graphics.m_Captures, 1);
	EXPECT_EQ(m_Graphics.m_Blurs, 1);
	ASSERT_EQ(m_Graphics.m_vDraws.size(), 2u);
	EXPECT_FLOAT_EQ(m_Graphics.m_vDraws[0].m_Alpha, 0.3f);
	EXPECT_FLOAT_EQ(m_Graphics.m_vDraws[1].m_Alpha, 0.7f);
	m_Client.AdvanceFrame();
	m_Ui.BeginBackgroundFrame();
	m_Ui.RenderGaussianBlur(m_Rect);
	EXPECT_EQ(m_Graphics.m_Captures, 2);
	EXPECT_EQ(m_Graphics.m_Blurs, 2);
	EXPECT_EQ(m_Graphics.m_vDraws.size(), 3u);
}

TEST_F(QmUiBlurGraphics, PreLayoutInputDoesNotSubmitBlurMasks)
{
	m_Ui.BeginBackgroundFrame();
	ASSERT_TRUE(m_Ui.GaussianBlurTargetReady());
	const int Captures = m_Graphics.m_Captures;
	const int Blurs = m_Graphics.m_Blurs;
	const size_t Draws = m_Graphics.m_vDraws.size();

	m_Ui.BeginPreLayoutInput();
	m_Ui.RenderGaussianBlur(m_Rect, 0.3f);
	m_Ui.EndPreLayoutInput();

	EXPECT_EQ(m_Graphics.m_Captures, Captures);
	EXPECT_EQ(m_Graphics.m_Blurs, Blurs);
	EXPECT_EQ(m_Graphics.m_vDraws.size(), Draws);
}

TEST_F(QmUiBlurGraphics, MeasurementOnlyDoesNotSubmitBlurMasks)
{
	m_Ui.BeginBackgroundFrame();
	ASSERT_TRUE(m_Ui.GaussianBlurTargetReady());
	const int Captures = m_Graphics.m_Captures;
	const int Blurs = m_Graphics.m_Blurs;
	const size_t Draws = m_Graphics.m_vDraws.size();

	m_Ui.BeginRenderOnly();
	m_Ui.RenderGaussianBlur(m_Rect, 0.7f);
	m_Ui.EndRenderOnly();

	EXPECT_EQ(m_Graphics.m_Captures, Captures);
	EXPECT_EQ(m_Graphics.m_Blurs, Blurs);
	EXPECT_EQ(m_Graphics.m_vDraws.size(), Draws);
}

TEST_F(QmUiBlurGraphics, CaptureFailureDoesNotRetryUntilNextFrameThenRecovers)
{
	m_Graphics.m_CaptureSucceeds = false;
	m_Ui.BeginBackgroundFrame();
	EXPECT_FALSE(m_Ui.PrepareGaussianBlur());
	m_Graphics.m_CaptureSucceeds = true;
	EXPECT_FALSE(m_Ui.RefreshGaussianBlurFromCurrentBackbuffer());
	m_Ui.RenderGaussianBlur(m_Rect);
	EXPECT_FALSE(m_Ui.PrepareGaussianBlur());
	EXPECT_EQ(m_Graphics.m_Captures, 1);
	EXPECT_EQ(m_Graphics.m_Blurs, 0);
	EXPECT_TRUE(m_Graphics.m_vDraws.empty());
	m_Client.AdvanceFrame();
	m_Ui.BeginBackgroundFrame();
	m_Ui.RenderGaussianBlur(m_Rect);
	EXPECT_TRUE(m_Ui.GaussianBlurTargetReady());
	EXPECT_EQ(m_Graphics.m_Captures, 2);
	EXPECT_EQ(m_Graphics.m_Blurs, 1);
	EXPECT_EQ(m_Graphics.m_vDraws.size(), 1u);
}

TEST_F(QmUiBlurGraphics, BlurFailureDoesNotRetryUntilNextFrameThenRecovers)
{
	m_Graphics.m_BlurSucceeds = false;
	m_Ui.BeginBackgroundFrame();
	EXPECT_FALSE(m_Ui.PrepareGaussianBlur());
	m_Graphics.m_BlurSucceeds = true;
	m_Ui.RenderGaussianBlur(m_Rect);
	EXPECT_EQ(m_Graphics.m_Captures, 1);
	EXPECT_EQ(m_Graphics.m_Blurs, 1);
	EXPECT_TRUE(m_Graphics.m_vDraws.empty());
	m_Client.AdvanceFrame();
	m_Ui.BeginBackgroundFrame();
	m_Ui.RenderGaussianBlur(m_Rect);
	EXPECT_EQ(m_Graphics.m_Captures, 2);
	EXPECT_EQ(m_Graphics.m_Blurs, 2);
	EXPECT_EQ(m_Graphics.m_vDraws.size(), 1u);
}

TEST_F(QmUiBlurGraphics, UnsupportedCaptureOrBlurReturnsFalseWithoutBackdropDraw)
{
	for(int Capability : {0, 1})
	{
		SCOPED_TRACE(Capability);
		m_Client.AdvanceFrame();
		m_Graphics.m_CaptureSupported = Capability != 0;
		m_Graphics.m_BlurSupported = Capability != 1;
		m_Ui.BeginBackgroundFrame();
		EXPECT_FALSE(m_Ui.PrepareGaussianBlur());
		m_Ui.RenderGaussianBlur(m_Rect);
		EXPECT_FALSE(m_Ui.GaussianBlurTargetReady());
		EXPECT_EQ(m_Graphics.m_Created, 0);
		EXPECT_EQ(m_Graphics.m_Captures, 0);
		EXPECT_EQ(m_Graphics.m_Blurs, 0);
		EXPECT_TRUE(m_Graphics.m_vDraws.empty());
	}
}

TEST_F(QmUiBlurGraphics, NestedScopePassesFadeAlphaToGpuAndRestoresParent)
{
	m_Ui.BeginBackgroundFrame();
	{
		CUiScopedGaussianBlur Parent(&m_Ui, 0.25f);
		{
			CUiScopedGaussianBlur Popup(&m_Ui);
			m_Ui.RenderGaussianBlur(m_Rect, m_Ui.GaussianBlurScopeAlpha());
		}
		EXPECT_FLOAT_EQ(m_Ui.GaussianBlurScopeAlpha(), 0.25f);
		{
			CUiScopedGaussianBlur Explicit(&m_Ui, 0.6f);
			m_Ui.RenderGaussianBlur(m_Rect, m_Ui.GaussianBlurScopeAlpha());
		}
		m_Ui.RenderGaussianBlur(m_Rect, m_Ui.GaussianBlurScopeAlpha());
	}
	EXPECT_FALSE(m_Ui.GaussianBlurScopeActive());
	ASSERT_EQ(m_Graphics.m_vDraws.size(), 3u);
	EXPECT_FLOAT_EQ(m_Graphics.m_vDraws[0].m_Alpha, 0.25f);
	EXPECT_FLOAT_EQ(m_Graphics.m_vDraws[1].m_Alpha, 0.6f);
	EXPECT_FLOAT_EQ(m_Graphics.m_vDraws[2].m_Alpha, 0.25f);
	EXPECT_EQ(m_Graphics.m_Captures, 1);
	EXPECT_EQ(m_Graphics.m_Blurs, 1);
}

namespace
{
	CUi::EPopupMenuFunctionResult KeepCenteredPopupOpen(void *, CUIRect, bool)
	{
		return CUi::POPUP_KEEP_OPEN;
	}
}

TEST_F(QmUiBlurGraphics, ChatMenuKeepsItsBorderlessRoundedSurfaceThroughExit)
{
	CScopedQmFullMotion FullMotion;
	g_Config.m_QmGaussianBlur = 0;
	// 菜单底板取动态岛背景：灰 0x40（64/255）± 0、80% 不透明度。
	g_Config.m_QmHudIslandBgColor = 0x000040;
	g_Config.m_QmHudIslandBgOpacity = 80;
	SPopupMenuId Id;
	const auto Props = qm_chat_line_menu::PopupProperties(ResolveConfiguredHudIslandBackground());
	const CUIRect Menu = qm_chat_line_menu::PopupRect({20.0f, 30.0f}, *m_Ui.Screen());
	m_Ui.DoPopupMenu(&Id, Menu.x, Menu.y, Menu.w, Menu.h, nullptr, KeepCenteredPopupOpen, Props);
	m_Ui.RenderPopupMenus();
	for(int Frame = 0; Frame < 20; ++Frame)
		m_Client.AdvanceFrame();
	m_Graphics.m_vRoundedSubmissions.clear();
	m_Ui.RenderPopupMenus();
	ASSERT_FALSE(m_Graphics.m_vRoundedSubmissions.empty());
	const auto Open = m_Graphics.m_vRoundedSubmissions.back();
	EXPECT_GT(Open.m_CornerRadii.x, ui_token::radius::BASE);
	EXPECT_FLOAT_EQ(Open.m_Params.x, 0.0f);
	EXPECT_NEAR(Open.m_FillColor.r, 64.0f / 255.0f, 0.01f);
	EXPECT_NEAR(Open.m_FillColor.g, 64.0f / 255.0f, 0.01f);
	EXPECT_NEAR(Open.m_FillColor.b, 64.0f / 255.0f, 0.01f);
	EXPECT_NEAR(Open.m_FillColor.a, 0.8f, 0.02f);

	m_Ui.ClosePopupMenu(&Id);
	m_Client.AdvanceFrame();
	m_Graphics.m_vRoundedSubmissions.clear();
	m_Ui.RenderPopupMenus();
	ASSERT_FALSE(m_Graphics.m_vRoundedSubmissions.empty());
	const auto &Closing = m_Graphics.m_vRoundedSubmissions.back();
	EXPECT_EQ(Closing.m_CornerRadii, Open.m_CornerRadii);
	EXPECT_FLOAT_EQ(Closing.m_Params.x, 0.0f);
}

TEST_F(QmUiBlurGraphics, ChatMenuHighlightsOnlyTheHoveredInteractiveRow)
{
	// 指针落在第一行的左内边距里，仍应高亮整行。
	const vec2 Mouse = m_Ui.MousePos();
	const auto Layout = qm_chat_line_menu::LayoutContent({Mouse.x - 1.0f, Mouse.y - 50.0f, 180.0f, 240.0f});
	const auto &Copy = Layout.m_aButtons[qm_chat_line_menu::COPY];
	const auto &Repeat = Layout.m_aButtons[qm_chat_line_menu::ADD_ONE];
	const ColorRGBA Highlight = ui_token::chat::line_menu::Hover(ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f));
	ASSERT_TRUE(Copy.Inside(Mouse));
	EXPECT_FALSE(qm_chat_line_menu::DrawEntryHighlight(m_Ui, Repeat, true, Highlight));
	EXPECT_FALSE(qm_chat_line_menu::DrawEntryHighlight(m_Ui, Copy, false, Highlight));
	EXPECT_TRUE(m_Graphics.m_vRoundedSubmissions.empty());

	EXPECT_TRUE(qm_chat_line_menu::DrawEntryHighlight(m_Ui, Copy, true, Highlight));
	ASSERT_EQ(m_Graphics.m_vRoundedSubmissions.size(), 1u);
	const auto &Surface = m_Graphics.m_vRoundedSubmissions.front();
	EXPECT_NEAR(Surface.m_Rect.z, Copy.w, m_Ui.PixelSize());
	EXPECT_GT(Surface.m_FillColor.a, 0.0f);
	EXPECT_FLOAT_EQ(Surface.m_Params.x, 0.0f);
}

TEST_F(QmUiBlurGraphics, CenteredExplicitNoAnimationClosesTopImmediatelyWithoutExitDraw)
{
	SPopupMenuId Id;
	auto Props = ui_widget::SecondaryPanelProperties();
	Props.m_Animate = false;
	m_Ui.DoPopupMenu(&Id, 0, 0, 160, 100, nullptr, KeepCenteredPopupOpen, Props);
	ASSERT_TRUE(m_Ui.IsPopupOpen(&Id));
	EXPECT_TRUE(m_Ui.CloseTopPopupMenu());
	EXPECT_FALSE(m_Ui.IsPopupOpen());
	EXPECT_FALSE(m_Ui.CloseTopPopupMenu());
	m_Ui.RenderPopupMenus();
	EXPECT_EQ(m_Graphics.m_Surfaces, 0);
	EXPECT_TRUE(m_Graphics.m_vDraws.empty());
}

TEST_F(QmUiBlurGraphics, SecondaryPanelDefaultAnimationCanRenderExitAfterLogicalClose)
{
	CScopedQmFullMotion FullMotion;
	SPopupMenuId Id;
	auto Props = ui_widget::SecondaryPanelProperties();
	// 关闭遮罩以只观察弹层背板，保留默认居中与动画策略。
	Props.m_BlockUnderlyingPointerInput = false;
	g_Config.m_QmGaussianBlur = 0;
	m_Ui.DoPopupMenu(&Id, 0, 0, 160, 100, nullptr, KeepCenteredPopupOpen, Props);
	ASSERT_TRUE(m_Ui.IsPopupOpen(&Id));
	m_Ui.RenderPopupMenus();
	EXPECT_TRUE(m_Ui.IsPopupOpen(&Id));
	for(int Frame = 0; Frame < 10; ++Frame)
		m_Client.AdvanceFrame();
	m_Ui.RenderPopupMenus();
	// 输入阶段逻辑关闭立即生效，背板继续由公共栈绘制到退场结束。
	EXPECT_TRUE(m_Ui.CloseTopPopupMenu());
	EXPECT_TRUE(m_Ui.IsPopupVisible(&Id));
	EXPECT_FALSE(m_Ui.IsPopupOpen());
	m_Client.AdvanceFrame();
	m_Graphics.m_vRoundedSubmissions.clear();
	m_Ui.RenderPopupMenus();
	EXPECT_GT(m_Graphics.m_Surfaces, 0);
	ASSERT_FALSE(m_Graphics.m_vRoundedSubmissions.empty());
	// 居中模态弹层退场保持原宽高并向下微沉，不向内缩窄宽高。
	// 引擎轨道接管后，退场首帧从当前实际值续接（若入场尚在收尾则略小于 1），
	// 宽高与全开值差在亚像素级——用 NEAR 断言几何形状而非精确数值。
	EXPECT_NEAR(m_Graphics.m_vRoundedSubmissions.back().m_Rect.z, 160.0f, 0.01f);
	EXPECT_NEAR(m_Graphics.m_vRoundedSubmissions.back().m_Rect.w, 100.0f, 0.01f);
	for(int Frame = 0; Frame < 60; ++Frame)
		m_Client.AdvanceFrame();
	m_Ui.RenderPopupMenus();
	EXPECT_FALSE(m_Ui.IsPopupVisible(&Id));
	const int CompletedDraws = m_Graphics.m_Surfaces;
	m_Ui.RenderPopupMenus();
	EXPECT_EQ(m_Graphics.m_Surfaces, CompletedDraws);
}

TEST_F(QmUiBlurGraphics, LogicalCloseStopsContentCallbacksWhileExitRemainsVisible)
{
	CScopedQmFullMotion FullMotion;
	g_Config.m_QmGaussianBlur = 0;
	SPopupMenuId Id;
	int Calls = 0;
	auto Props = ui_widget::SecondaryPanelProperties();
	m_Ui.DoPopupMenu(&Id, 0, 0, 160, 100, &Calls, [](void *pContext, CUIRect, bool) {
		++*static_cast<int *>(pContext);
		return CUi::POPUP_KEEP_OPEN; }, Props);
	m_Ui.RenderPopupMenus();
	for(int Frame = 0; Frame < 20; ++Frame)
		m_Client.AdvanceFrame();
	m_Ui.RenderPopupMenus();
	ASSERT_GT(Calls, 0);
	const int CallsBeforeClose = Calls;
	m_Ui.ClosePopupMenu(&Id);
	ASSERT_FALSE(m_Ui.IsPopupOpen(&Id));
	ASSERT_TRUE(m_Ui.IsPopupVisible(&Id));
	for(int Frame = 0; Frame < 20; ++Frame)
	{
		m_Client.AdvanceFrame();
		m_Ui.RenderPopupMenus();
	}
	EXPECT_EQ(Calls, CallsBeforeClose);
	EXPECT_FALSE(m_Ui.IsPopupVisible(&Id));
}

TEST_F(QmUiBlurGraphics, ClosingPopupGroupKeepsAnchoredDrawerVisibleWithoutCallingContent)
{
	CScopedQmFullMotion FullMotion;
	g_Config.m_QmGaussianBlur = 0;
	SPopupMenuId Id;
	int Calls = 0;
	SPopupMenuProperties Props;
	Props.m_Animate = true;
	Props.m_AutoReposition = false;
	Props.m_HasAnchorSurface = true;
	Props.m_AnchorSurface = {20, 10, 100, 20};
	m_Ui.DoPopupMenu(&Id, 20, 30, 100, 60, &Calls, [](void *pContext, CUIRect, bool) {
		++*static_cast<int *>(pContext);
		return CUi::POPUP_KEEP_OPEN; }, Props);
	m_Ui.RenderPopupMenus();
	for(int Frame = 0; Frame < 20; ++Frame)
		m_Client.AdvanceFrame();
	m_Ui.RenderPopupMenus();
	ASSERT_GT(Calls, 0);
	const int CallsBeforeClose = Calls;
	m_Ui.ClosePopupMenus(true, true);
	EXPECT_FALSE(m_Ui.IsPopupOpen(&Id));
	EXPECT_TRUE(m_Ui.IsPopupVisible(&Id));
	for(int Frame = 0; Frame < 20; ++Frame)
	{
		m_Client.AdvanceFrame();
		m_Ui.RenderPopupMenus();
	}
	EXPECT_EQ(Calls, CallsBeforeClose);
	EXPECT_FALSE(m_Ui.IsPopupVisible(&Id));
}

TEST_F(QmUiBlurGraphics, CenteredAnimatedPanelKeepsContentSizeAcrossEntranceFrames)
{
	struct SProbe
	{
		CUIRect m_Rect;
		int m_Calls = 0;
	} Probe;
	SPopupMenuId Id;
	auto Props = ui_widget::SecondaryPanelProperties();
	m_Ui.DoPopupMenu(&Id, 20, 20, 300, 200, &Probe, [](void *pContext, CUIRect View, bool) {
		auto *pProbe = static_cast<SProbe *>(pContext);
		pProbe->m_Rect = View;
		++pProbe->m_Calls;
		return CUi::POPUP_KEEP_OPEN; }, Props);
	m_Ui.RenderPopupMenus();
	const CUIRect First = Probe.m_Rect;
	EXPECT_FLOAT_EQ(First.w, 300.0f - CUi::PopupMenuContentInset());
	EXPECT_FLOAT_EQ(First.h, 200.0f - CUi::PopupMenuContentInset());
	for(int Frame = 0; Frame < 10; ++Frame)
	{
		m_Client.AdvanceFrame();
		m_Ui.RenderPopupMenus();
		EXPECT_FLOAT_EQ(Probe.m_Rect.w, First.w);
		EXPECT_FLOAT_EQ(Probe.m_Rect.h, First.h);
	}
	EXPECT_EQ(Probe.m_Calls, 11);
	EXPECT_LE(Probe.m_Rect.y, First.y);
}

TEST_F(QmPopupBlurScope, BackgroundRenderBlocksControlsAndHotkeysWithoutClipping)
{
	IInput::CEvent Event{};
	Event.m_Key = KEY_RETURN;
	Event.m_Flags = IInput::FLAG_PRESS;
	m_Ui.OnInput(Event);
	const bool WasClipped = m_Ui.IsClipped();
	m_Ui.BeginBackgroundRender();
	EXPECT_TRUE(m_Ui.RenderOnly());
	EXPECT_EQ(m_Ui.IsClipped(), WasClipped);
	EXPECT_FALSE(m_Ui.ConsumeHotkey(CUi::HOTKEY_ENTER));
	m_Ui.EndBackgroundRender();
	EXPECT_FALSE(m_Ui.RenderOnly());
	EXPECT_TRUE(m_Ui.ConsumeHotkey(CUi::HOTKEY_ENTER));
	EXPECT_FALSE(m_Ui.ConsumeHotkey(CUi::HOTKEY_ENTER));
}

TEST_F(QmUiBlurGraphics, PopupStackRefreshesPageSnapshotAndReusesItAcrossDropdowns)
{
	m_Ui.BeginBackgroundFrame();
	ASSERT_TRUE(m_Ui.GaussianBlurTargetReady());
	EXPECT_EQ(m_Graphics.m_Captures, 1);
	m_Graphics.DrawRect(0, 0, 500, 500, ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f), IGraphics::CORNER_NONE, 0.0f);
	SPopupMenuId Panel, First, Second;
	auto PanelProps = ui_widget::SecondaryPanelProperties();
	PanelProps.m_Animate = false;
	m_Ui.DoPopupMenu(&Panel, 20, 30, 360, 200, nullptr, KeepCenteredPopupOpen, PanelProps);
	SPopupMenuProperties Props;
	Props.m_Animate = false;
	Props.m_HasAnchorSurface = true;
	Props.m_AnchorSurface = {20, 10, 160, 20};
	m_Ui.DoPopupMenu(&First, 20, 30, 160, 100, nullptr, KeepCenteredPopupOpen, Props);
	Props.m_AnchorSurface = {200, 10, 160, 20};
	m_Ui.DoPopupMenu(&Second, 200, 30, 160, 100, nullptr, KeepCenteredPopupOpen, Props);
	m_Ui.RenderPopupMenus();
	EXPECT_EQ(m_Graphics.m_vSurfacesAtCapture, (std::vector<int>{0, 1}));
	EXPECT_EQ(m_Graphics.m_Blurs, 2);
	EXPECT_GE(m_Graphics.m_vDraws.size(), 3u);
	EXPECT_TRUE(m_Ui.RefreshGaussianBlurFromCurrentBackbuffer());
	EXPECT_EQ(m_Graphics.m_Captures, 2);
}

TEST_F(QmUiBlurGraphics, OverlayRefreshReusesExplicitOffscreenSource)
{
	m_Ui.BeginBackgroundFrame();
	auto Source = m_Graphics.CreateRenderTarget(1920, 1080);
	ASSERT_TRUE(m_Ui.PrepareGaussianBlurFromTarget(Source));
	EXPECT_TRUE(m_Ui.RefreshGaussianBlurFromCurrentBackbuffer());
	EXPECT_EQ(m_Graphics.m_Captures, 1);
	EXPECT_EQ(m_Graphics.m_Blurs, 2);
	m_Graphics.DestroyRenderTarget(&Source);
}

TEST_F(QmUiBlurGraphics, DisabledBackdropBlurDoesNotRefreshOrDrawCachedMenuBlur)
{
	m_Ui.BeginBackgroundFrame();
	ASSERT_TRUE(m_Ui.GaussianBlurTargetReady());
	g_Config.m_QmGaussianBlur = 0;
	SPopupMenuId Id;
	SPopupMenuProperties Props;
	Props.m_Animate = false;
	m_Ui.DoPopupMenu(&Id, 20, 30, 160, 100, nullptr, KeepCenteredPopupOpen, Props);
	m_Ui.RenderPopupMenus();
	EXPECT_EQ(m_Graphics.m_Captures, 1);
	EXPECT_EQ(m_Graphics.m_Blurs, 1);
	EXPECT_TRUE(m_Graphics.m_vDraws.empty());
}

TEST_F(QmUiBlurGraphics, FallbackBorderNeverFillsTranslucentInputInterior)
{
	m_Graphics.m_HasSdf = false;
	for(int Corners : std::array<int, 3>{0, IGraphics::CORNER_TL, IGraphics::CORNER_ALL})
	{
		for(float Alpha : {0.0f, 0.3f, 1.0f})
		{
			SCOPED_TRACE(Corners);
			SCOPED_TRACE(Alpha);
			m_Graphics.m_vRectangles.clear();
			m_Graphics.m_vFreeforms.clear();
			m_Graphics.m_vAntialiasEdges.clear();
			m_Graphics.m_VertexColorCalls = 0;
			const ColorRGBA Fill(0.1f, 0.1f, 0.1f, Alpha), Accent(1, 0, 0, 0.8f);
			ASSERT_TRUE(DrawRoundedSurface(&m_Ui, m_Rect, Fill, Accent, 8, 2, Corners));
			// 无 SDF 时不再有「整块底色 + 边框垫底」的矩形提交。
			EXPECT_TRUE(m_Graphics.m_vRectangles.empty());
			ASSERT_FALSE(m_Graphics.m_vFreeforms.empty());
			const vec2 Center = m_Rect.Center();
			bool SawFill = false, SawBorder = false;
			for(const auto &Draw : m_Graphics.m_vFreeforms)
			{
				const IGraphics::CFreeformItem &Quad = Draw.m_Item;
				if(Draw.m_Color == Fill)
					SawFill = true;
				if(Draw.m_Color != Accent)
					continue;
				SawBorder = true;
				const float Left = std::min({Quad.m_X0, Quad.m_X1, Quad.m_X2, Quad.m_X3});
				const float Right = std::max({Quad.m_X0, Quad.m_X1, Quad.m_X2, Quad.m_X3});
				const float Top = std::min({Quad.m_Y0, Quad.m_Y1, Quad.m_Y2, Quad.m_Y3});
				const float Bottom = std::max({Quad.m_Y0, Quad.m_Y1, Quad.m_Y2, Quad.m_Y3});
				EXPECT_FALSE(Center.x > Left && Center.x < Right && Center.y > Top && Center.y < Bottom);
			}
			EXPECT_TRUE(SawFill);
			EXPECT_TRUE(SawBorder);
			// 外缘羽化由逐顶点透明到实色的自由网格完成。
			EXPECT_GT(m_Graphics.m_VertexColorCalls, 0);
		}
	}
}

TEST_F(QmUiBlurGraphics, PopupBlurRecoversWhenMasterSwitchIsEnabledAgain)
{
	g_Config.m_QmGaussianBlur = 0;
	SPopupMenuId Id;
	SPopupMenuProperties Props;
	Props.m_Animate = false;
	m_Ui.DoPopupMenu(&Id, 20, 30, 160, 100, nullptr, KeepCenteredPopupOpen, Props);
	m_Ui.RenderPopupMenus();
	EXPECT_EQ(m_Graphics.m_Captures, 0);
	EXPECT_TRUE(m_Graphics.m_vDraws.empty());
	g_Config.m_QmGaussianBlur = 1;
	m_Client.AdvanceFrame();
	m_Ui.BeginBackgroundFrame();
	m_Ui.RenderPopupMenus();
	EXPECT_EQ(m_Graphics.m_Captures, 2);
	EXPECT_FALSE(m_Graphics.m_vDraws.empty());
}
