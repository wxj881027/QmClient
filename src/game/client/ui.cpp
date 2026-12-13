/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "ui.h"

#if defined(CONF_PLATFORM_ANDROID) || defined(CONF_PLATFORM_HARMONYOS)
#include <SDL3/SDL.h>
#endif

#include "QmUi/QmDropdown.h"
#include "QmUi/QmUiPerf.h"
#include "QmUi/UiButtons.h"
#include "QmUi/UiForms.h"
#include "QmUi/UiSurface.h"
#include "QmUi/UiSurfaceText.h"
#include "QmUi/UiTextRenderState.h"
#include "QmUi/UiTokens.h"
#include "components/qmclient/perf_logging.h"
#include "components/tooltips.h"
#include "qm_icon.h"
#include "qm_icon_font_render.h"
#include "qm_icon_label.h"
#include "ui_font_fit.h"
#include "ui_scrollregion.h"

#include <base/log.h>
#include <base/math.h>
#include <base/perf_timer.h>
#include <base/system.h>

#if defined(CONF_PLATFORM_WIN64)
#include <windows.h>

#include <intrin.h>
// crashdump 同款：动态加载 dbghelp，避免 DbgHelp.h 与工程宏冲突。
#endif
#include <engine/client.h>
#include <engine/client/optional_backdrop.h>
#include <engine/graphics.h>
#include <engine/input.h>
#include <engine/keys.h>
#include <engine/shared/config.h>

#include <game/client/QmUi/UiSurface.h>
#include <game/localization.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>

using namespace FontIcons;

namespace
{
	void MeasureEditBoxText(ITextRender *pTextRender, CLineInput *pLineInput, float FontSize, float LineWidth = -1.0f, float LineSpacing = 0.0f)
	{
		// 纯测量只收集字形和尺寸，不运行真实输入框的选区、光标及 IME 生命周期。
		if(pLineInput->IsHidden())
			return;
		const char *pText = pLineInput->GetDisplayedString();
		if(pText[0] == '\0' && pLineInput->GetEmptyText() != nullptr)
			pText = pLineInput->GetEmptyText();
		pTextRender->TextBoundingBox(FontSize, pText, -1, LineWidth, LineSpacing);
	}
}

namespace
{
	void UpdateQmUiFormFactor()
	{
#if defined(CONF_PLATFORM_ANDROID) || defined(CONF_PLATFORM_IOS) || defined(CONF_PLATFORM_HARMONYOS)
		float DisplayScale = 1.0f;
#if defined(CONF_PLATFORM_ANDROID) || defined(CONF_PLATFORM_HARMONYOS)
		// 游戏侧没有窗口句柄接口；SDL 单窗口应用缓存首个窗口即可拿到显示缩放。
		static SDL_Window *s_pFormFactorWindow = nullptr;
		if(s_pFormFactorWindow == nullptr)
		{
			int WindowCount = 0;
			SDL_Window **ppWindows = SDL_GetWindows(&WindowCount);
			if(ppWindows != nullptr)
			{
				if(WindowCount > 0)
					s_pFormFactorWindow = ppWindows[0];
				SDL_free(ppWindows);
			}
		}
		if(s_pFormFactorWindow != nullptr)
			DisplayScale = SDL_GetWindowDisplayScale(s_pFormFactorWindow);
#endif
		QmUiSetFormFactor(QmUiResolveFormFactorForDisplay(true, g_Config.m_GfxScreenWidth, g_Config.m_GfxScreenHeight, DisplayScale));
#else
		QmUiSetFormFactor(EQmUiFormFactor::DESKTOP);
#endif
	}
}

void CUIElement::Init(CUi *pUI, int RequestedRectCount)
{
	dbg_assert(m_pUI == nullptr, "UI element can only be registered once.");
	// 矩形和注册表均准备成功后再发布，构造失败时不留下登记。
	if(RequestedRectCount > 0 && !AreRectsInit())
	{
		std::vector<SUIElementRect> vNewRects(RequestedRectCount);
		pUI->AddUIElement(this);
		m_vUIRects.swap(vNewRects);
		for(auto &Rect : m_vUIRects)
			Rect.m_pParent = this;
	}
	else
	{
		dbg_assert(RequestedRectCount <= 0 || m_vUIRects.size() == (size_t)RequestedRectCount, "UI element rect count changed.");
		pUI->AddUIElement(this);
	}
	m_pUI = pUI;
}

bool CUIElement::TryInit(CUi *pUI, int RequestedRectCount)
{
	try
	{
		Init(pUI, RequestedRectCount);
		return true;
	}
	catch(const std::bad_alloc &)
	{
	}
	catch(const std::length_error &)
	{
	}
	return false;
}

CUIElement::~CUIElement()
{
	if(m_pUI != nullptr)
		m_pUI->RemoveUIElement(this);
}

void CUIElement::InitRects(int RequestedRectCount)
{
	dbg_assert(m_vUIRects.empty(), "UI rects can only be initialized once, create another ui element instead.");
	m_vUIRects.resize(RequestedRectCount);
	for(auto &Rect : m_vUIRects)
		Rect.m_pParent = this;
}

CUIElement::SUIElementRect::SUIElementRect() { Reset(); }

CUiScopedClipSuspend::CUiScopedClipSuspend(CUi *pUi) :
	m_pUi(pUi),
	m_vSavedClips(pUi->m_vClips.get_allocator())
{
	// 先提交外层批次，避免待绘制内容使用临时界面的裁剪状态。
	m_pUi->FlushQuadBatch();
	m_vSavedClips.swap(m_pUi->m_vClips);
	m_pUi->UpdateClipping();
}

CUiScopedClipSuspend::~CUiScopedClipSuspend()
{
	m_pUi->FlushQuadBatch();
	m_vSavedClips.swap(m_pUi->m_vClips);
	m_pUi->UpdateClipping();
}

CUiScopedQuadBatch::CUiScopedQuadBatch(CUi *pUi) :
	m_pUi(pUi)
{
	if(m_pUi != nullptr)
		m_pUi->BeginQuadBatch();
}

CUiScopedQuadBatch::~CUiScopedQuadBatch()
{
	if(m_pUi != nullptr)
		m_pUi->EndQuadBatch();
}

// 默认作用域继承外层淡入透明度，独立弹层与菜单内弹层共用同一模糊链。
CUiScopedGaussianBlur::CUiScopedGaussianBlur(CUi *pUi) :
	CUiScopedGaussianBlur(pUi, pUi != nullptr && pUi->GaussianBlurScopeActive() ? pUi->GaussianBlurScopeAlpha() : 1.0f)
{
}

CUiScopedGaussianBlur::CUiScopedGaussianBlur(CUi *pUi, float Alpha) :
	m_pUi(pUi)
{
	if(m_pUi != nullptr)
		m_pUi->BeginGaussianBlurScope(Alpha);
}

CUiScopedGaussianBlur::~CUiScopedGaussianBlur()
{
	if(m_pUi != nullptr)
		m_pUi->EndGaussianBlurScope();
}

CUiScopedGaussianBlurSuppression::CUiScopedGaussianBlurSuppression(CUi *pUi) :
	CUiScopedGaussianBlurSuppression(pUi, true)
{
}

CUiScopedGaussianBlurSuppression::CUiScopedGaussianBlurSuppression(CUi *pUi, bool Active) :
	m_pUi(pUi),
	m_Active(Active)
{
	if(m_pUi != nullptr && m_Active)
		m_pUi->BeginGaussianBlurSuppression();
}

CUiScopedGaussianBlurSuppression::~CUiScopedGaussianBlurSuppression()
{
	if(m_pUi != nullptr && m_Active)
		m_pUi->EndGaussianBlurSuppression();
}

CUiScopedPointerInputSuppression::CUiScopedPointerInputSuppression(CUi *pUi) :
	CUiScopedPointerInputSuppression(pUi, true)
{
}

CUiScopedPointerInputSuppression::CUiScopedPointerInputSuppression(CUi *pUi, bool Active) :
	m_pUi(pUi),
	m_Active(Active)
{
	if(m_pUi != nullptr && m_Active)
		m_pUi->BeginPointerInputSuppression();
}

CUiScopedPointerInputSuppression::~CUiScopedPointerInputSuppression()
{
	if(m_pUi != nullptr && m_Active)
		m_pUi->EndPointerInputSuppression();
}

void CUIElement::SUIElementRect::Reset()
{
	m_UIRectQuadContainer = -1;
	m_UITextContainer.Reset();
	m_X = -1;
	m_Y = -1;
	m_Width = -1;
	m_Height = -1;
	m_Rounding = -1.0f;
	m_Corners = -1;
	m_BackgroundAlphaScale = 1.0f;
	m_Text.clear();
	m_TextLayout = {};
	m_FontSize = -1.0f;
	m_TextAlign = -1;
	m_LabelMaxWidth = -2.0f;
	m_LabelFlags = -1;
	m_LineCount = 0;
	m_BiggestCharacterHeight = 0.0f;
	m_Cursor = CTextCursor();
	m_TextColor = ColorRGBA(-1, -1, -1, -1);
	m_TextOutlineColor = ColorRGBA(-1, -1, -1, -1);
	m_TextColorBaked = false;
	m_TextColorBakedBase = ColorRGBA(-1, -1, -1, -1);
	m_QuadColor = ColorRGBA(-1, -1, -1, -1);
	m_ReadCursorGlyphCount = -1;
	m_aQmIcons.fill(EQmIcon::COUNT);
	m_NumQmIcons = 0;
}

void CUIElement::SUIElementRect::Draw(const CUIRect *pRect, ColorRGBA Color, int Corners, float Rounding)
{
	if(m_pParent->Ui()->DrawingSuppressed())
		return;
	bool NeedsRecreate = false;
	if(m_UIRectQuadContainer == -1 || m_Width != pRect->w || m_Height != pRect->h || m_QuadColor != Color || m_Rounding != Rounding || m_Corners != Corners)
	{
		m_pParent->Ui()->Graphics()->DeleteQuadContainer(m_UIRectQuadContainer);
		NeedsRecreate = true;
	}
	m_X = pRect->x;
	m_Y = pRect->y;
	if(NeedsRecreate)
	{
		m_Width = pRect->w;
		m_Height = pRect->h;
		m_Rounding = Rounding;
		m_Corners = Corners;
		m_QuadColor = Color;

		m_pParent->Ui()->Graphics()->SetColor(Color);
		m_UIRectQuadContainer = m_pParent->Ui()->Graphics()->CreateRectQuadContainer(0, 0, pRect->w, pRect->h, Rounding, Corners);
		m_pParent->Ui()->Graphics()->SetColor(1, 1, 1, 1);
	}

	if(Color.a > 0.0f && Color.a < 1.0f && m_pParent->Ui()->GaussianBlurScopeActive())
		m_pParent->Ui()->RenderGaussianBlur(*pRect, m_pParent->Ui()->GaussianBlurScopeAlpha(), Corners, Rounding);
	// 有 SDF 时所有圆角矩形都走同一条形状：边缘抗锯齿一致、连续曲率生效，
	// 也不再依赖缓存四边形网格（那条网格的圆角环带会出现断续的点状边）。
	if(Rounding > 0.0f && Corners != 0 && m_pParent->Ui()->Graphics()->HasRoundedRectSdf())
	{
		SRoundedSurfaceParams Params;
		Params.m_Radius = Rounding;
		Params.m_Corners = Corners;
		Params.m_PixelSize = 0.0001f;
		DrawRoundedSurface(m_pParent->Ui(), *pRect, Color, ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f), Params);
		return;
	}
	m_pParent->Ui()->Graphics()->TextureClear();
	m_pParent->Ui()->Graphics()->RenderQuadContainerEx(m_UIRectQuadContainer,
		0, -1, m_X, m_Y, 1, 1);
}

void SLabelProperties::SetColor(const ColorRGBA &Color)
{
	m_vColorSplits.clear();
	m_vColorSplits.emplace_back(0, -1, Color);
}

/********************************************************
 UI
*********************************************************/

const CLinearScrollbarScale CUi::ms_LinearScrollbarScale;
const CLogarithmicScrollbarScale CUi::ms_LogarithmicScrollbarScale(25);
const CDarkButtonColorFunction CUi::ms_DarkButtonColorFunction;
const CLightButtonColorFunction CUi::ms_LightButtonColorFunction;
const CScrollBarColorFunction CUi::ms_ScrollBarColorFunction;
const float CUi::ms_FontmodHeight = 0.8f;

CUi *CUIElementBase::ms_pUi = nullptr;

IClient *CUIElementBase::Client() const { return ms_pUi->Client(); }
IGraphics *CUIElementBase::Graphics() const { return ms_pUi->Graphics(); }
IInput *CUIElementBase::Input() const { return ms_pUi->Input(); }
ITextRender *CUIElementBase::TextRender() const { return ms_pUi->TextRender(); }

void CUi::Init(IKernel *pKernel)
{
	m_ControlAlphaScale = 1.0f;
	m_pClient = pKernel->RequestInterface<IClient>();
	m_pGraphics = pKernel->RequestInterface<IGraphics>();
	m_pOptionalBackdrop = dynamic_cast<IOptionalBackdrop *>(m_pGraphics);
	m_pInput = pKernel->RequestInterface<IInput>();
	m_pTextRender = pKernel->RequestInterface<ITextRender>();
	m_LatchedMouseButtons = 0;
	m_MouseEventButtons = 0;
	m_PendingMousePresses = 0;
	CUIRect::Init(m_pGraphics, this);
	CLineInput::Init(m_pClient, m_pGraphics, m_pInput, m_pTextRender);
	CUIElementBase::Init(this);
}

CUi::CUi() :
	CUi(nullptr)
{
}

CUi::CUi(IAllocationResource *pPopupCallbackMemory) :
	CUi(pPopupCallbackMemory, nullptr)
{
}

CUi::CUi(IAllocationResource *pPopupCallbackMemory, IAllocationResource *pClipMemory) :
	m_vClips(CBorrowedAllocator<CUIRect>(pClipMemory)),
	m_vPopupCloseCallbacks(CBorrowedAllocator<std::shared_ptr<FPopupMenuClosedCallback>>(pPopupCallbackMemory))
{
	// 默认构造的 CUi 也常被测试和临时测量作用域使用；未进入 Init 前设备指针
	// 必须为空，否则 CUIElement 在构造失败回滚时会把未初始化指针当成有效设备。
	m_pClient = nullptr;
	m_pGraphics = nullptr;
	m_pInput = nullptr;
	m_pTextRender = nullptr;
	m_Enabled = true;
#if defined(CONF_PLATFORM_ANDROID)
	m_DirectTouchInput = true;
#endif

	m_Screen.x = 0.0f;
	m_Screen.y = 0.0f;
}

CUi::~CUi()
{
	for(CUIElement *pEl : m_vpUIElements)
	{
		if(pEl != nullptr)
			pEl->m_pUI = nullptr;
	}
	m_vpUIElements.clear();

	for(CUIElement *&pEl : m_vpOwnUIElements)
	{
		delete pEl;
	}
	m_vpOwnUIElements.clear();
}

void CUi::OnReset()
{
	if(m_TooltipsInitialized)
		m_Tooltips.OnReset();
}

void CUi::OnRenderTooltip()
{
	if(m_TooltipsInitialized)
		m_Tooltips.OnRender();
}

void CUi::OnShutdown()
{
	if(m_TooltipsInitialized)
		m_Tooltips.OnShutdown();
	if(m_pGraphics == nullptr || m_pTextRender == nullptr)
		return;
	OnElementsReset();
	m_pOptionalBackdrop = nullptr;
	m_pClient = nullptr;
	m_pGraphics = nullptr;
	m_pInput = nullptr;
	m_pTextRender = nullptr;
}

CUIElement *CUi::GetNewUIElement(int RequestedRectCount)
{
	std::unique_ptr<CUIElement> pNewEl(new CUIElement(this, RequestedRectCount));

	m_vpOwnUIElements.push_back(pNewEl.get());

	return pNewEl.release();
}

void CUi::AddUIElement(CUIElement *pElement)
{
	m_vpUIElements.push_back(pElement);
}

void CUi::RemoveUIElement(CUIElement *pElement)
{
	// 元素销毁或缓存淘汰前归还资源，避免留下无人持有的文本容器。
	// OnShutdown 已统一清理资源并解绑设备，之后只需注销元素。
	if(m_pGraphics != nullptr && m_pTextRender != nullptr)
		ResetUIElement(*pElement);
	m_vpUIElements.erase(std::remove(m_vpUIElements.begin(), m_vpUIElements.end(), pElement), m_vpUIElements.end());
	pElement->m_pUI = nullptr;
}

void CUi::ResetUIElement(CUIElement &UIElement) const
{
	for(CUIElement::SUIElementRect &Rect : UIElement.m_vUIRects)
	{
		Graphics()->DeleteQuadContainer(Rect.m_UIRectQuadContainer);
		TextRender()->DeleteTextContainer(Rect.m_UITextContainer);
		Rect.Reset();
	}
}

void CUi::OnElementsReset()
{
	for(auto &Label : m_vQmCachedIconLabels)
		TextRender()->DeleteTextContainer(Label.m_Container);
	m_vQmCachedIconLabels.clear();
	for(CUIElement *pEl : m_vpUIElements)
	{
		ResetUIElement(*pEl);
	}

	for(SQuadBatchRectContainer &Container : m_vQuadBatchRectContainers)
	{
		Graphics()->DeleteQuadContainer(Container.m_QuadContainerIndex);
		Container.m_QuadContainerIndex = -1;
	}
	m_vQuadBatchRectContainers.clear();
	m_vQuadBatchSprites.clear();
	m_QuadBatchContainerIndex = -1;
}

void CUi::OnWindowResize()
{
	if(m_TooltipsInitialized)
		m_Tooltips.OnWindowResize();
	CancelTouchInput();
	DestroyGaussianBlurTargets();
	DestroyBackgroundLayerTarget();
	OnElementsReset();
}

void CUi::DestroyBackgroundLayerTarget()
{
	if(m_BackgroundLayerActive)
		return;
	if(m_pGraphics == nullptr)
	{
		m_BackgroundLayerTarget.Invalidate();
	}
	else if(m_BackgroundLayerTarget.IsValid())
	{
		Graphics()->DestroyRenderTarget(&m_BackgroundLayerTarget);
	}
	m_BackgroundLayerWidth = 0;
	m_BackgroundLayerHeight = 0;
	m_BackgroundLayerSamples = 0;
}

bool CUi::BeginBackgroundLayer(ColorRGBA ClearColor)
{
	if(m_BackgroundLayerActive)
	{
		// 上一帧异常路径未结束离屏层：先收口，避免第二帧嵌套 Begin 被后端忽略。
		Graphics()->EndRenderTarget();
		m_BackgroundLayerActive = false;
	}
	if(Graphics()->IsBackbufferCaptureSupported())
	{
		// 交换链捕获会在背景边界处冻结完整背景；离屏层在部分多采样驱动上
		// resolve 后内容不完整，先优先走捕获路径，离屏层仅作不支持捕获时的回退。
		return false;
	}
	if(!g_Config.m_QmGaussianBlur || !Graphics()->IsRenderTargetSupported() || !Graphics()->IsRenderTargetGaussianBlurSupported() || !Graphics()->IsMultisampleRenderTargetSupported())
	{
		DestroyBackgroundLayerTarget();
		return false;
	}

	const int Width = Graphics()->ScreenWidth();
	const int Height = Graphics()->ScreenHeight();
	const int Samples = Graphics()->MultiSamplingCount();
	if(Width <= 0 || Height <= 0 || Samples <= 1)
	{
		DestroyBackgroundLayerTarget();
		return false;
	}

	if(Width != m_BackgroundLayerWidth || Height != m_BackgroundLayerHeight || Samples != m_BackgroundLayerSamples || !m_BackgroundLayerTarget.IsValid())
	{
		DestroyBackgroundLayerTarget();
		m_BackgroundLayerTarget = Graphics()->CreateRenderTarget(Width, Height, Samples);
		if(!m_BackgroundLayerTarget.IsValid())
			return false;
		m_BackgroundLayerWidth = Width;
		m_BackgroundLayerHeight = Height;
		m_BackgroundLayerSamples = Samples;
	}

	if(!Graphics()->BeginRenderTarget(m_BackgroundLayerTarget, ColorRGBA(ClearColor.r, ClearColor.g, ClearColor.b, 1.0f)))
	{
		DestroyBackgroundLayerTarget();
		return false;
	}
	m_BackgroundLayerActive = true;
	return true;
}

void CUi::EndBackgroundLayer()
{
	if(!m_BackgroundLayerActive)
		return;
	Graphics()->EndRenderTarget();
	m_BackgroundLayerActive = false;
	if(!m_BackgroundLayerTarget.IsValid())
		return;

	// EndRenderTarget 会恢复进入背景层前的裁剪状态；上一帧 UI 可能留下窄裁剪区，
	// 若不清除，全屏背景合成只会画在该区域，表现为背景图只剩左侧一条。
	Graphics()->ClipDisable();
	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const int Width = Graphics()->ScreenWidth();
	const int Height = Graphics()->ScreenHeight();
	Graphics()->MapScreen(0.0f, 0.0f, (float)Width, (float)Height);
	IGraphics::SRenderTargetDrawParams Params;
	Params.m_X = 0.0f;
	Params.m_Y = 0.0f;
	Params.m_W = (float)Width;
	Params.m_H = (float)Height;
	Params.m_Opaque = true;
	Graphics()->DrawRenderTarget(m_BackgroundLayerTarget, Params);
	Graphics()->MapScreen(ScreenX0, ScreenY0, ScreenX1, ScreenY1);
}

void CUi::BeginBackgroundFrame(bool AllowUnusedBackdrop)
{
	const uint64_t Frame = Client()->PerfFrame();
	if(m_BackgroundFrame == Frame)
		return;
	// 上帧登记的淘汰目标集在此真正销毁（边界时刻无标记区打开，避免区内提交破坏录制）。
	if(!m_vGaussianBlurPendingDestroy.empty() && m_pGraphics != nullptr)
	{
		for(auto &Set : m_vGaussianBlurPendingDestroy)
		{
			Graphics()->DestroyRenderTarget(&Set.m_Source);
			for(auto &Target : Set.m_aTemporary)
				Graphics()->DestroyRenderTarget(&Target);
			Graphics()->DestroyRenderTarget(&Set.m_Destination);
		}
		m_vGaussianBlurPendingDestroy.clear();
	}
	// 背景层仍处于活动状态时不能降采样（会嵌套 BeginRenderTarget）；
	// 正常调用顺序保证先 EndBackgroundLayer。
	if(m_BackgroundLayerActive)
		return;
	m_BackgroundFrame = Frame;
	m_BackgroundBlurFrame = 0;
	m_GaussianBlurPrepared = false;
	m_GaussianBlurPreparedFrame = 0;
	m_GaussianBlurSourceTarget.Invalidate();
	m_GaussianBlurFailedFrame = 0;
	if(!g_Config.m_QmGaussianBlur)
	{
		m_BackgroundBlurFrame = Frame;
		DestroyBackgroundLayerTarget();
		return;
	}
	// 离屏背景层已经冻结了本帧背景，模糊可延迟到第一个消费者出现时再做；
	// 没有离屏层（FSAA 关闭/后端不支持）才必须在此刻、文字之前捕获交换链。
	if(m_BackgroundLayerTarget.IsValid())
		return;
	if(AllowUnusedBackdrop && m_pOptionalBackdrop)
		m_pOptionalBackdrop->BeginBackdropCommands();
	PrepareGaussianBlur();
	if(AllowUnusedBackdrop && m_pOptionalBackdrop)
		m_pOptionalBackdrop->EndBackdropCommands();
}

bool CUi::BackgroundFrameBegun() const
{
	return Client() != nullptr && m_BackgroundFrame == Client()->PerfFrame();
}

void CUi::BeginGaussianBlurScope(float Alpha)
{
	m_vGaussianBlurScopeAlphas.push_back(std::clamp(Alpha, 0.0f, 1.0f));
	const bool HasTemporaryTarget = std::any_of(m_aGaussianBlurTemporary.begin(), m_aGaussianBlurTemporary.end(), [](const auto &Target) { return Target.IsValid(); });
	if(!g_Config.m_QmGaussianBlur && (m_GaussianBlurSource.IsValid() || HasTemporaryTarget || m_GaussianBlurTarget.IsValid()))
		DestroyGaussianBlurTargets();
	if(!g_Config.m_QmGaussianBlur)
		DestroyBackgroundLayerTarget();
}

void CUi::EndGaussianBlurScope()
{
	dbg_assert(!m_vGaussianBlurScopeAlphas.empty(), "gaussian blur scope underflow");
	if(!m_vGaussianBlurScopeAlphas.empty())
		m_vGaussianBlurScopeAlphas.pop_back();
}

void CUi::EndGaussianBlurSuppression()
{
	dbg_assert(m_GaussianBlurSuppressionDepth > 0, "gaussian blur suppression scope underflow");
	if(m_GaussianBlurSuppressionDepth > 0)
		--m_GaussianBlurSuppressionDepth;
}

void CUi::RetireCurrentBlurTargetSetToCache()
{
	// 当前目标集整套退役进缓存（句柄转移，不销毁任何 GPU 资源）。
	if(!m_GaussianBlurSource.IsValid())
		return;
	SBlurTargetSet Retired;
	Retired.m_Width = m_GaussianBlurWidth;
	Retired.m_Height = m_GaussianBlurHeight;
	Retired.m_TargetWidth = m_GaussianBlurTargetWidth;
	Retired.m_TargetHeight = m_GaussianBlurTargetHeight;
	Retired.m_Mode = m_GaussianBlurMode;
	Retired.m_Source = m_GaussianBlurSource;
	Retired.m_aTemporary = m_aGaussianBlurTemporary;
	Retired.m_Destination = m_GaussianBlurTarget;
	m_GaussianBlurSource.Invalidate();
	for(auto &Target : m_aGaussianBlurTemporary)
		Target.Invalidate();
	m_GaussianBlurTarget.Invalidate();
	m_GaussianBlurPrepared = false;
	AddBlurTargetSetToCache(std::move(Retired));
}

void CUi::AddBlurTargetSetToCache(SBlurTargetSet &&Set)
{
	if(!Set.m_Source.IsValid())
		return;
	m_vGaussianBlurTargetCache.push_back(std::move(Set));
	if(m_vGaussianBlurTargetCache.size() > 16)
	{
		SBlurTargetSet &Evicted = m_vGaussianBlurTargetCache.front();
		Graphics()->DestroyRenderTarget(&Evicted.m_Source);
		for(auto &Target : Evicted.m_aTemporary)
			Graphics()->DestroyRenderTarget(&Target);
		Graphics()->DestroyRenderTarget(&Evicted.m_Destination);
		m_vGaussianBlurTargetCache.erase(m_vGaussianBlurTargetCache.begin());
	}
}

void CUi::RetirePreparedBlurBoxesToCache()
{
	for(auto &Box : m_vPreparedBlurBoxes)
		AddBlurTargetSetToCache(std::move(Box.m_Set));
	m_vPreparedBlurBoxes.clear();
	m_BlurBoxesFrame = 0;
}

CUi::SBlurTargetSet CUi::AcquireBlurTargetSet(int BlurWidth, int BlurHeight, int DestinationWidth, int DestinationHeight, int BlurMode, bool DualKawase)
{
	const auto CachedIt = std::find_if(m_vGaussianBlurTargetCache.begin(), m_vGaussianBlurTargetCache.end(), [&](const SBlurTargetSet &Set) {
		return Set.m_Width == BlurWidth && Set.m_Height == BlurHeight && Set.m_TargetWidth == DestinationWidth && Set.m_TargetHeight == DestinationHeight && Set.m_Mode == BlurMode && Set.m_Source.IsValid();
	});
	if(CachedIt != m_vGaussianBlurTargetCache.end())
	{
		SBlurTargetSet Set = *CachedIt;
		m_vGaussianBlurTargetCache.erase(CachedIt);
		return Set;
	}
	SBlurTargetSet Set;
	Set.m_Width = BlurWidth;
	Set.m_Height = BlurHeight;
	Set.m_TargetWidth = DestinationWidth;
	Set.m_TargetHeight = DestinationHeight;
	Set.m_Mode = BlurMode;
	Set.m_Source = Graphics()->CreateRenderTarget(BlurWidth, BlurHeight);
	const int TemporaryCount = DualKawase ? IGraphics::DUAL_KAWASE_PYRAMID_LEVELS : 1;
	for(int Level = 0; Level < TemporaryCount; ++Level)
	{
		const int TemporaryWidth = DualKawase ? IGraphics::DualKawasePyramidDimension(BlurWidth, Level) : BlurWidth;
		const int TemporaryHeight = DualKawase ? IGraphics::DualKawasePyramidDimension(BlurHeight, Level) : BlurHeight;
		Set.m_aTemporary[Level] = Graphics()->CreateRenderTarget(TemporaryWidth, TemporaryHeight);
	}
	Set.m_Destination = Graphics()->CreateRenderTarget(DestinationWidth, DestinationHeight);
	return Set;
}

void CUi::DestroyGaussianBlurTargets()
{
	m_GaussianBlurPrepared = false;
	m_GaussianBlurSourceTarget.Invalidate();
	m_BlurBoxesFrame = 0;
	if(m_pGraphics == nullptr)
	{
		m_vPreparedBlurBoxes.clear();
		return;
	}
	for(auto &Box : m_vPreparedBlurBoxes)
	{
		Graphics()->DestroyRenderTarget(&Box.m_Set.m_Source);
		for(auto &Target : Box.m_Set.m_aTemporary)
			Graphics()->DestroyRenderTarget(&Target);
		Graphics()->DestroyRenderTarget(&Box.m_Set.m_Destination);
	}
	m_vPreparedBlurBoxes.clear();
	for(auto &Set : m_vGaussianBlurTargetCache)
	{
		Graphics()->DestroyRenderTarget(&Set.m_Source);
		for(auto &Target : Set.m_aTemporary)
			Graphics()->DestroyRenderTarget(&Target);
		Graphics()->DestroyRenderTarget(&Set.m_Destination);
	}
	m_vGaussianBlurTargetCache.clear();
	for(auto &Set : m_vGaussianBlurPendingDestroy)
	{
		Graphics()->DestroyRenderTarget(&Set.m_Source);
		for(auto &Target : Set.m_aTemporary)
			Graphics()->DestroyRenderTarget(&Target);
		Graphics()->DestroyRenderTarget(&Set.m_Destination);
	}
	m_vGaussianBlurPendingDestroy.clear();
	Graphics()->DestroyRenderTarget(&m_GaussianBlurSource);
	for(auto &Target : m_aGaussianBlurTemporary)
		Graphics()->DestroyRenderTarget(&Target);
	Graphics()->DestroyRenderTarget(&m_GaussianBlurTarget);
	m_GaussianBlurWidth = 0;
	m_GaussianBlurHeight = 0;
	m_GaussianBlurTargetWidth = 0;
	m_GaussianBlurTargetHeight = 0;
	m_GaussianBlurMode = -1;
	m_GaussianBlurRoiX = 0;
	m_GaussianBlurRoiY = 0;
	m_GaussianBlurRoiW = 0;
	m_GaussianBlurRoiH = 0;
}

// 半分辨率下，高斯核半径 8 个纹素对应 16 个屏幕像素，标准差对应 8 个屏幕像素。
static constexpr IGraphics::SGaussianBlurParams UiBackdropBlurParams(IGraphics::EBlurMode Mode)
{
	return {8, 4.0f, Mode};
}

// 单 ROI 局部模糊的物理矩形：由批量入口预声明的虚拟坐标并集换算。
// DualKawase 3 级等效支撑半径约 56 个屏幕像素，保守取 64px padding 后
// 向外对齐到 16px 网格（2^(级数+1)）再钳位到屏幕，防各级降采样半像素抖动；
// 面积超过半屏（如全屏菜单）直接回退全屏路径。
struct SBlurRoi
{
	int m_X = 0;
	int m_Y = 0;
	int m_W = 0;
	int m_H = 0;
	bool m_Full = true;
};
static SBlurRoi ResolveBlurRoi(IGraphics *pGraphics, int DeclX, int DeclY, int DeclW, int DeclH)
{
	SBlurRoi Roi;
	const int ScreenW = pGraphics->ScreenWidth();
	const int ScreenH = pGraphics->ScreenHeight();
	Roi.m_W = ScreenW;
	Roi.m_H = ScreenH;
	if(pGraphics == nullptr || ScreenW <= 0 || ScreenH <= 0 || DeclW <= 0 || DeclH <= 0)
		return Roi;
	// 非对称 padding：聊天锚定左下，新气泡向右/向上生长，预测区按生长方向预留；
	// 其余方向只需覆盖模糊核支撑（约 64px）。
	constexpr int PadL = 64;
	constexpr int PadR = 1024;
	constexpr int PadT = 256;
	constexpr int PadB = 64;
	// 对齐到 512px 粗分桶：聊天区每帧微动时 ROI 尺寸基本不变，避免目标逐帧销毁重建。
	constexpr int Align = 512;
	const int X0 = DeclX - PadL;
	const int Y0 = DeclY - PadT;
	const int X1 = DeclX + DeclW + PadR;
	const int Y1 = DeclY + DeclH + PadB;
	Roi.m_X = std::clamp((X0 / Align) * Align, 0, ScreenW);
	Roi.m_Y = std::clamp((Y0 / Align) * Align, 0, ScreenH);
	Roi.m_W = std::clamp(((X1 + Align - 1) / Align) * Align, 0, ScreenW) - Roi.m_X;
	Roi.m_H = std::clamp(((Y1 + Align - 1) / Align) * Align, 0, ScreenH) - Roi.m_Y;
	if(Roi.m_W <= 0 || Roi.m_H <= 0)
	{
		Roi = {};
		Roi.m_W = ScreenW;
		Roi.m_H = ScreenH;
		return Roi;
	}
	const double AreaFrac = (double)Roi.m_W * Roi.m_H / ((double)ScreenW * ScreenH);
	if(AreaFrac > 0.5)
	{
		Roi.m_X = 0;
		Roi.m_Y = 0;
		Roi.m_W = ScreenW;
		Roi.m_H = ScreenH;
		return Roi;
	}
	Roi.m_Full = false;
	return Roi;
}

// 多 ROI 解析：对上一帧声明的每个物理矩形按单框规则（非对称 padding + 512 分桶 + 钳位）成框，
// 重叠合并、超过 3 个时按最近间隙合并；任一框或总面积超过半屏则整帧统一回退全屏（返回单个全屏框）。
static std::vector<SBlurRoi> ResolveBlurRois(IGraphics *pGraphics, const std::vector<SBlurPhysRect> &Declared)
{
	std::vector<SBlurRoi> Boxes;
	if(pGraphics == nullptr)
		return Boxes;
	const int ScreenW = pGraphics->ScreenWidth();
	const int ScreenH = pGraphics->ScreenHeight();
	if(ScreenW <= 0 || ScreenH <= 0)
		return Boxes;
	for(const auto &Rect : Declared)
	{
		if(Rect.m_W <= 0 || Rect.m_H <= 0)
			continue;
		const SBlurRoi Box = ResolveBlurRoi(pGraphics, Rect.m_X, Rect.m_Y, Rect.m_W, Rect.m_H);
		if(Box.m_Full)
		{
			SBlurRoi Full;
			Full.m_W = ScreenW;
			Full.m_H = ScreenH;
			return {Full};
		}
		Boxes.push_back(Box);
	}
	if(Boxes.empty())
		return Boxes;
	const auto Overlaps = [](const SBlurRoi &A, const SBlurRoi &B) {
		return A.m_X < B.m_X + B.m_W && B.m_X < A.m_X + A.m_W && A.m_Y < B.m_Y + B.m_H && B.m_Y < A.m_Y + A.m_H;
	};
	const auto Union = [](const SBlurRoi &A, const SBlurRoi &B) {
		SBlurRoi U;
		U.m_X = std::min(A.m_X, B.m_X);
		U.m_Y = std::min(A.m_Y, B.m_Y);
		U.m_W = std::max(A.m_X + A.m_W, B.m_X + B.m_W) - U.m_X;
		U.m_H = std::max(A.m_Y + A.m_H, B.m_Y + B.m_H) - U.m_Y;
		U.m_Full = false;
		return U;
	};
	bool Merged = true;
	while(Merged)
	{
		Merged = false;
		for(size_t i = 0; i < Boxes.size() && !Merged; ++i)
		{
			for(size_t j = i + 1; j < Boxes.size(); ++j)
			{
				if(Overlaps(Boxes[i], Boxes[j]))
				{
					Boxes[i] = Union(Boxes[i], Boxes[j]);
					Boxes.erase(Boxes.begin() + (long)j);
					Merged = true;
					break;
				}
			}
		}
	}
	while(Boxes.size() > 3)
	{
		size_t BestI = 0, BestJ = 1;
		int BestGap = INT_MAX;
		for(size_t i = 0; i < Boxes.size(); ++i)
		{
			for(size_t j = i + 1; j < Boxes.size(); ++j)
			{
				const int DX = std::max(0, std::max(Boxes[i].m_X, Boxes[j].m_X) - std::min(Boxes[i].m_X + Boxes[i].m_W, Boxes[j].m_X + Boxes[j].m_W));
				const int DY = std::max(0, std::max(Boxes[i].m_Y, Boxes[j].m_Y) - std::min(Boxes[i].m_Y + Boxes[i].m_H, Boxes[j].m_Y + Boxes[j].m_H));
				const int Gap = DX + DY;
				if(Gap < BestGap)
				{
					BestGap = Gap;
					BestI = i;
					BestJ = j;
				}
			}
		}
		Boxes[BestI] = Union(Boxes[BestI], Boxes[BestJ]);
		Boxes.erase(Boxes.begin() + (long)BestJ);
	}
	double AreaFrac = 0.0;
	for(const auto &Box : Boxes)
		AreaFrac += (double)Box.m_W * Box.m_H / ((double)ScreenW * ScreenH);
	if(AreaFrac > 0.5)
	{
		SBlurRoi Full;
		Full.m_W = ScreenW;
		Full.m_H = ScreenH;
		return {Full};
	}
	return Boxes;
}

void CUi::DeclareGaussianBlurRoi(const CUIRect &Rect)
{
	if(Rect.w <= 0.0f || Rect.h <= 0.0f || Client() == nullptr || Graphics() == nullptr)
		return;
	const uint64_t Frame = Client()->PerfFrame();
	if(m_GaussianBlurDeclaredFrame != Frame)
	{
		// 帧滚动：上一帧声明列表已是物理像素（声明时换算），直接冻结供下一帧边界预判。
		m_vGaussianBlurPrevDeclared = m_vGaussianBlurDeclared;
		m_vGaussianBlurDeclared.clear();
		m_GaussianBlurDeclaredFrame = Frame;
	}
	float SX0, SY0, SX1, SY1;
	Graphics()->GetScreen(&SX0, &SY0, &SX1, &SY1);
	const float MW = SX1 - SX0;
	const float MH = SY1 - SY0;
	if(MW <= 0 || MH <= 0)
		return;
	const float PSX = Graphics()->ScreenWidth() / MW;
	const float PSY = Graphics()->ScreenHeight() / MH;
	SBlurPhysRect Phys;
	Phys.m_X = (int)std::floor((Rect.x - SX0) * PSX);
	Phys.m_Y = (int)std::floor((Rect.y - SY0) * PSY);
	Phys.m_W = (int)std::ceil((Rect.x + Rect.w - SX0) * PSX) - Phys.m_X;
	Phys.m_H = (int)std::ceil((Rect.y + Rect.h - SY0) * PSY) - Phys.m_Y;
	if(Phys.m_W <= 0 || Phys.m_H <= 0)
		return;
	if(m_vGaussianBlurDeclared.size() >= 32)
	{
		// 声明爆炸（逐气泡等高频面板）：折叠成一个并集矩形保行为有界。
		SBlurPhysRect Union = m_vGaussianBlurDeclared.front();
		for(const auto &Declared : m_vGaussianBlurDeclared)
		{
			const int X1 = std::max(Union.m_X + Union.m_W, Declared.m_X + Declared.m_W);
			const int Y1 = std::max(Union.m_Y + Union.m_H, Declared.m_Y + Declared.m_H);
			Union.m_X = std::min(Union.m_X, Declared.m_X);
			Union.m_Y = std::min(Union.m_Y, Declared.m_Y);
			Union.m_W = X1 - Union.m_X;
			Union.m_H = Y1 - Union.m_Y;
		}
		m_vGaussianBlurDeclared = {Union};
	}
	m_vGaussianBlurDeclared.push_back(Phys);
}

bool CUi::PrepareGaussianBlurFromTarget(IGraphics::CRenderTargetHandle SourceTarget)
{
	const uint64_t PerfFrame = Client()->PerfFrame();
	if(!g_Config.m_QmGaussianBlur || m_GaussianBlurSuppressionDepth > 0 || !SourceTarget.IsValid())
		return false;
	if(m_pGraphics == nullptr || !Graphics()->IsRenderTargetGaussianBlurSupported())
		return false;
	if(m_GaussianBlurPrepared && m_GaussianBlurPreparedFrame == PerfFrame && m_GaussianBlurSourceTarget.Id() == SourceTarget.Id())
		return true;
	if(m_GaussianBlurFailedFrame == PerfFrame)
		return false;

	const int BlurWidth = UiGaussianBlurTargetDimension(Graphics()->ScreenWidth());
	const int BlurHeight = UiGaussianBlurTargetDimension(Graphics()->ScreenHeight());
	const int BlurMode = std::clamp(g_Config.m_QmBlurMode, 0, 2);
	if(BlurWidth <= 0 || BlurHeight <= 0)
		return false;
	const bool DualKawase = BlurMode == static_cast<int>(IGraphics::EBlurMode::DUAL);
	const int TemporaryCount = DualKawase ? IGraphics::DUAL_KAWASE_PYRAMID_LEVELS : 1;
	const bool TemporaryTargetsValid = std::all_of(m_aGaussianBlurTemporary.begin(), m_aGaussianBlurTemporary.begin() + TemporaryCount, [](const auto &Target) { return Target.IsValid(); });
	if(BlurWidth != m_GaussianBlurWidth || BlurHeight != m_GaussianBlurHeight || BlurMode != m_GaussianBlurMode || !m_GaussianBlurSource.IsValid() || !TemporaryTargetsValid || !m_GaussianBlurTarget.IsValid())
	{
		DestroyGaussianBlurTargets();
		m_GaussianBlurSource = Graphics()->CreateRenderTarget(BlurWidth, BlurHeight);
		for(int Level = 0; Level < TemporaryCount; ++Level)
		{
			const int TemporaryWidth = DualKawase ? IGraphics::DualKawasePyramidDimension(BlurWidth, Level) : BlurWidth;
			const int TemporaryHeight = DualKawase ? IGraphics::DualKawasePyramidDimension(BlurHeight, Level) : BlurHeight;
			m_aGaussianBlurTemporary[Level] = Graphics()->CreateRenderTarget(TemporaryWidth, TemporaryHeight);
		}
		m_GaussianBlurTarget = Graphics()->CreateRenderTarget(BlurWidth, BlurHeight);
		const bool CreatedTemporaryTargets = std::all_of(m_aGaussianBlurTemporary.begin(), m_aGaussianBlurTemporary.begin() + TemporaryCount, [](const auto &Target) { return Target.IsValid(); });
		if(!m_GaussianBlurSource.IsValid() || !CreatedTemporaryTargets || !m_GaussianBlurTarget.IsValid())
		{
			DestroyGaussianBlurTargets();
			m_GaussianBlurFailedFrame = PerfFrame;
			return false;
		}
		m_GaussianBlurWidth = BlurWidth;
		m_GaussianBlurHeight = BlurHeight;
		m_GaussianBlurMode = BlurMode;
	}

	FlushQuadBatch();
	Graphics()->FlushVertices();
	// 视口目标已经在离屏渲染完成，直接降采样到模糊源；不读交换链，
	// 否则拿到的会是「上一帧的交换链内容」或还没画玻璃面板之前的世界画面。
	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	if(!Graphics()->BeginRenderTarget(m_GaussianBlurSource, ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f)))
	{
		m_GaussianBlurFailedFrame = PerfFrame;
		m_GaussianBlurPrepared = false;
		return false;
	}
	Graphics()->MapScreen(0.0f, 0.0f, (float)BlurWidth, (float)BlurHeight);
	IGraphics::SRenderTargetDrawParams DownsampleParams;
	DownsampleParams.m_W = (float)BlurWidth;
	DownsampleParams.m_H = (float)BlurHeight;
	Graphics()->DrawRenderTarget(SourceTarget, DownsampleParams);
	Graphics()->EndRenderTarget();
	Graphics()->MapScreen(ScreenX0, ScreenY0, ScreenX1, ScreenY1);

	const auto BlurParams = UiBackdropBlurParams(static_cast<IGraphics::EBlurMode>(BlurMode));
	if(!Graphics()->GaussianBlurRenderTarget(m_GaussianBlurSource, m_aGaussianBlurTemporary, m_GaussianBlurTarget, BlurParams))
	{
		m_GaussianBlurFailedFrame = PerfFrame;
		m_GaussianBlurPrepared = false;
		return false;
	}
	// 离屏来源单集生效后，本帧多框集失效（退役进缓存，后续面板走单集绘制）。
	RetirePreparedBlurBoxesToCache();
	m_GaussianBlurPreparedFrame = PerfFrame;
	m_GaussianBlurPrepared = true;
	m_GaussianBlurSourceTarget = SourceTarget;
	return true;
}

bool CUi::PrepareGaussianBlur()
{
	return PrepareGaussianBlur(false);
}

bool CUi::RefreshGaussianBlurFromCurrentBackbuffer()
{
	if(!g_Config.m_QmGaussianBlur || m_pGraphics == nullptr || DrawingSuppressed() ||
		m_GaussianBlurSuppressionDepth > 0 || !BackgroundFrameBegun() || m_BackgroundLayerActive)
		return false;

	const uint64_t PerfFrame = Client()->PerfFrame();
	if(m_OverlayBlurFrame == PerfFrame || !Graphics()->IsBackbufferCaptureSupported() ||
		(m_GaussianBlurPrepared && m_GaussianBlurPreparedFrame == PerfFrame && m_GaussianBlurSourceTarget.IsValid()))
		return PrepareGaussianBlur();
	if(m_GaussianBlurFailedFrame == PerfFrame || !Graphics()->IsRenderTargetGaussianBlurSupported())
		return false;

	m_OverlayBlurFrame = PerfFrame;
	return PrepareGaussianBlur(true);
}

bool CUi::PrepareGaussianBlur(bool RefreshFromBackbuffer)
{
	const uint64_t PerfFrame = Client()->PerfFrame();
	// 有显式离屏来源时，后续面板继续复用，避免背景层覆盖已经生成的模糊。
	if(m_GaussianBlurPrepared && m_GaussianBlurPreparedFrame == PerfFrame && m_GaussianBlurSourceTarget.IsValid())
		return true;
	if(!RefreshFromBackbuffer && m_BackgroundBlurFrame == PerfFrame)
		return g_Config.m_QmGaussianBlur != 0 && m_GaussianBlurPrepared;
	if(!g_Config.m_QmGaussianBlur)
	{
		m_GaussianBlurPrepared = false;
		return false;
	}
	if(m_BackgroundFrame != PerfFrame || (!m_BackgroundLayerTarget.IsValid() && !Graphics()->IsBackbufferCaptureSupported()))
	{
		// 没有背景层也没有帧边界时，宁可不模糊，也不能把已经画出的文字捕获进背板。
		m_GaussianBlurPrepared = false;
		const bool HasTemporaryTarget = std::any_of(m_aGaussianBlurTemporary.begin(), m_aGaussianBlurTemporary.end(), [](const auto &Target) { return Target.IsValid(); });
		if(m_GaussianBlurSource.IsValid() || HasTemporaryTarget || m_GaussianBlurTarget.IsValid())
			DestroyGaussianBlurTargets();
		return false;
	}
	if(!Graphics()->IsRenderTargetGaussianBlurSupported())
	{
		m_BackgroundBlurFrame = PerfFrame;
		m_GaussianBlurPrepared = false;
		const bool HasTemporaryTarget = std::any_of(m_aGaussianBlurTemporary.begin(), m_aGaussianBlurTemporary.end(), [](const auto &Target) { return Target.IsValid(); });
		if(m_GaussianBlurSource.IsValid() || HasTemporaryTarget || m_GaussianBlurTarget.IsValid())
			DestroyGaussianBlurTargets();
		return false;
	}
	m_BackgroundBlurFrame = PerfFrame;
	// 捕获或模糊在本帧失败后直接回退到普通表面，避免重复提交。
	if(m_GaussianBlurFailedFrame == PerfFrame)
		return false;

	// 多 ROI：仅交换链捕获路径（Vulkan 能力位）且上帧有声明时生效；解析为全屏（总面积过半等）
	// 或其余情形一律走下方全屏原路径（离屏背景层路径不换算，避免子区 UV 与整图不一致）。
	// 各框在边界/首面板时一次性全部备好（捕获须在任何面板画上背板之前完成），绘制时按包含关系选框；
	// 声明覆盖全部常驻面板后稳态零回退——未声明的越界面板仍走全屏回退（见 RenderGaussianBlur）。
	const bool WillCapture = RefreshFromBackbuffer || !m_BackgroundLayerTarget.IsValid();
	const bool RoiEligible = g_Config.m_QmBlurRoi != 0 && Graphics()->IsRoiBackbufferCaptureSupported() && WillCapture && m_GaussianBlurForceFullFrame != PerfFrame;
	const int BoxesBlurMode = std::clamp(g_Config.m_QmBlurMode, 0, IGraphics::BLUR_MODE_COUNT - 1);
	const IGraphics::EBlurMode BoxesBlurModeEnum = static_cast<IGraphics::EBlurMode>(BoxesBlurMode);
	const bool BoxesDualKawase = IGraphics::UsesDualKawasePyramid(BoxesBlurModeEnum);
	if(RoiEligible && !m_vGaussianBlurPrevDeclared.empty())
	{
		if(m_BlurBoxesFrame == PerfFrame && !m_vPreparedBlurBoxes.empty())
			return true;
		const std::vector<SBlurRoi> Boxes = ResolveBlurRois(Graphics(), m_vGaussianBlurPrevDeclared);
		if(!Boxes.empty() && !(Boxes.size() == 1 && Boxes.front().m_Full))
		{
			RetireCurrentBlurTargetSetToCache();
			RetirePreparedBlurBoxesToCache();
			FlushQuadBatch();
			Graphics()->FlushVertices();
			std::vector<SPreparedBlurBox> Prepared;
			const int TemporaryCount = BoxesDualKawase ? IGraphics::DUAL_KAWASE_PYRAMID_LEVELS : 1;
			for(const auto &Box : Boxes)
			{
				const int BoxBlurW = UiGaussianBlurTargetDimension(Box.m_W);
				const int BoxBlurH = UiGaussianBlurTargetDimension(Box.m_H);
				if(BoxBlurW <= 0 || BoxBlurH <= 0)
					continue;
				SPreparedBlurBox PreparedBox;
				PreparedBox.m_X = Box.m_X;
				PreparedBox.m_Y = Box.m_Y;
				PreparedBox.m_W = Box.m_W;
				PreparedBox.m_H = Box.m_H;
				PreparedBox.m_Set = AcquireBlurTargetSet(BoxBlurW, BoxBlurH, BoxBlurW, BoxBlurH, BoxesBlurMode, BoxesDualKawase);
				SBlurTargetSet &Set = PreparedBox.m_Set;
				const bool TemporaryTargetsValid = std::all_of(Set.m_aTemporary.begin(), Set.m_aTemporary.begin() + TemporaryCount, [](const auto &Target) { return Target.IsValid(); });
				if(!Set.m_Source.IsValid() || !TemporaryTargetsValid || !Set.m_Destination.IsValid())
				{
					for(auto &ReadyBox : Prepared)
						AddBlurTargetSetToCache(std::move(ReadyBox.m_Set));
					AddBlurTargetSetToCache(std::move(Set));
					DestroyGaussianBlurTargets();
					m_GaussianBlurFailedFrame = PerfFrame;
					return false;
				}
				const bool Captured = Graphics()->CaptureBackbufferToRenderTarget(Set.m_Source, Box.m_X, Box.m_Y, Box.m_W, Box.m_H);
				const bool Blurred = Captured && Graphics()->GaussianBlurRenderTarget(Set.m_Source, Set.m_aTemporary, Set.m_Destination, UiBackdropBlurParams(BoxesBlurModeEnum));
				if(!Blurred)
				{
					for(auto &ReadyBox : Prepared)
						AddBlurTargetSetToCache(std::move(ReadyBox.m_Set));
					AddBlurTargetSetToCache(std::move(PreparedBox.m_Set));
					m_GaussianBlurFailedFrame = PerfFrame;
					m_GaussianBlurPrepared = false;
					return false;
				}
				Prepared.push_back(std::move(PreparedBox));
			}
			if(Prepared.empty())
			{
				m_GaussianBlurFailedFrame = PerfFrame;
				return false;
			}
			m_vPreparedBlurBoxes = std::move(Prepared);
			m_BlurBoxesFrame = PerfFrame;
			m_GaussianBlurPreparedFrame = PerfFrame;
			m_GaussianBlurPrepared = true;
			return true;
		}
	}
	SBlurRoi Roi;
	Roi.m_W = Graphics()->ScreenWidth();
	Roi.m_H = Graphics()->ScreenHeight();
	const int BlurWidth = Roi.m_Full ? UiGaussianBlurTargetDimension(Graphics()->ScreenWidth()) : UiGaussianBlurTargetDimension(Roi.m_W);
	const int BlurHeight = Roi.m_Full ? UiGaussianBlurTargetDimension(Graphics()->ScreenHeight()) : UiGaussianBlurTargetDimension(Roi.m_H);
	const int BlurMode = std::clamp(g_Config.m_QmBlurMode, 0, IGraphics::BLUR_MODE_COUNT - 1);
	const IGraphics::EBlurMode BlurModeEnum = static_cast<IGraphics::EBlurMode>(BlurMode);
	const bool DualKawase = IGraphics::UsesDualKawasePyramid(BlurModeEnum);
	const ivec2 DestinationSize = Roi.m_Full ? UiBlurDestinationSize(Graphics()->ScreenWidth(), Graphics()->ScreenHeight(), BlurModeEnum) : ivec2(BlurWidth, BlurHeight);
	const int TemporaryCount = DualKawase ? IGraphics::DUAL_KAWASE_PYRAMID_LEVELS : 1;
	if(BlurWidth <= 0 || BlurHeight <= 0 || DestinationSize.x <= 0 || DestinationSize.y <= 0)
	{
		m_GaussianBlurPrepared = false;
		return false;
	}

	const bool TemporaryTargetsValid = std::all_of(m_aGaussianBlurTemporary.begin(), m_aGaussianBlurTemporary.begin() + TemporaryCount, [](const auto &Target) { return Target.IsValid(); });
	if(BlurWidth != m_GaussianBlurWidth || BlurHeight != m_GaussianBlurHeight ||
		DestinationSize.x != m_GaussianBlurTargetWidth || DestinationSize.y != m_GaussianBlurTargetHeight ||
		BlurMode != m_GaussianBlurMode || !m_GaussianBlurSource.IsValid() || !TemporaryTargetsValid || !m_GaussianBlurTarget.IsValid())
	{
		RetireCurrentBlurTargetSetToCache();
		const auto CachedIt = std::find_if(m_vGaussianBlurTargetCache.begin(), m_vGaussianBlurTargetCache.end(), [&](const SBlurTargetSet &Set) {
			return Set.m_Width == BlurWidth && Set.m_Height == BlurHeight && Set.m_TargetWidth == DestinationSize.x && Set.m_TargetHeight == DestinationSize.y && Set.m_Mode == BlurMode && Set.m_Source.IsValid();
		});
		if(CachedIt != m_vGaussianBlurTargetCache.end())
		{
			m_GaussianBlurSource = CachedIt->m_Source;
			m_aGaussianBlurTemporary = CachedIt->m_aTemporary;
			m_GaussianBlurTarget = CachedIt->m_Destination;
			m_vGaussianBlurTargetCache.erase(CachedIt);
		}
		else
		{
			m_GaussianBlurSource = Graphics()->CreateRenderTarget(BlurWidth, BlurHeight);
			for(int Level = 0; Level < TemporaryCount; ++Level)
			{
				const int TemporaryWidth = DualKawase ? IGraphics::DualKawasePyramidDimension(BlurWidth, Level) : BlurWidth;
				const int TemporaryHeight = DualKawase ? IGraphics::DualKawasePyramidDimension(BlurHeight, Level) : BlurHeight;
				m_aGaussianBlurTemporary[Level] = Graphics()->CreateRenderTarget(TemporaryWidth, TemporaryHeight);
			}
			m_GaussianBlurTarget = Graphics()->CreateRenderTarget(DestinationSize.x, DestinationSize.y);
		}
		const bool CreatedTemporaryTargets = std::all_of(m_aGaussianBlurTemporary.begin(), m_aGaussianBlurTemporary.begin() + TemporaryCount, [](const auto &Target) { return Target.IsValid(); });
		if(!m_GaussianBlurSource.IsValid() || !CreatedTemporaryTargets || !m_GaussianBlurTarget.IsValid())
		{
			DestroyGaussianBlurTargets();
			m_GaussianBlurFailedFrame = PerfFrame;
			return false;
		}
		m_GaussianBlurWidth = BlurWidth;
		m_GaussianBlurHeight = BlurHeight;
		m_GaussianBlurTargetWidth = DestinationSize.x;
		m_GaussianBlurTargetHeight = DestinationSize.y;
		m_GaussianBlurMode = BlurMode;
	}
	m_GaussianBlurRoiX = Roi.m_X;
	m_GaussianBlurRoiY = Roi.m_Y;
	m_GaussianBlurRoiW = Roi.m_W;
	m_GaussianBlurRoiH = Roi.m_H;

	if(!RefreshFromBackbuffer && m_GaussianBlurPrepared && m_GaussianBlurPreparedFrame == PerfFrame)
		return true;

	FlushQuadBatch();
	Graphics()->FlushVertices();
	if(!RefreshFromBackbuffer && m_BackgroundLayerTarget.IsValid())
	{
		// 背景层已经 resolve 成单采样纹理，直接降采样到模糊源，不读取交换链。
		float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
		Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
		if(!Graphics()->BeginRenderTarget(m_GaussianBlurSource, ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f)))
		{
			m_GaussianBlurFailedFrame = PerfFrame;
			m_GaussianBlurPrepared = false;
			return false;
		}
		Graphics()->MapScreen(0.0f, 0.0f, (float)BlurWidth, (float)BlurHeight);
		IGraphics::SRenderTargetDrawParams DownsampleParams;
		DownsampleParams.m_W = (float)BlurWidth;
		DownsampleParams.m_H = (float)BlurHeight;
		Graphics()->DrawRenderTarget(m_BackgroundLayerTarget, DownsampleParams);
		Graphics()->EndRenderTarget();
		Graphics()->MapScreen(ScreenX0, ScreenY0, ScreenX1, ScreenY1);
	}
	else if(!Graphics()->CaptureBackbufferToRenderTarget(m_GaussianBlurSource, Roi.m_Full ? 0 : Roi.m_X, Roi.m_Full ? 0 : Roi.m_Y, Roi.m_Full ? -1 : Roi.m_W, Roi.m_Full ? -1 : Roi.m_H))
	{
		m_GaussianBlurFailedFrame = PerfFrame;
		m_GaussianBlurPrepared = false;
		return false;
	}

	const auto BlurParams = UiBackdropBlurParams(BlurModeEnum);
	if(!Graphics()->GaussianBlurRenderTarget(m_GaussianBlurSource, m_aGaussianBlurTemporary, m_GaussianBlurTarget, BlurParams))
	{
		m_GaussianBlurFailedFrame = PerfFrame;
		m_GaussianBlurPrepared = false;
		return false;
	}
	m_GaussianBlurPreparedFrame = PerfFrame;
	m_GaussianBlurPrepared = true;
	return true;
}

IGraphics::CRenderTargetHandle CUi::GaussianBlurTarget() const
{
	if(m_pOptionalBackdrop)
		m_pOptionalBackdrop->UseBackdropCommands();
	if(m_GaussianBlurTarget.IsValid())
		return m_GaussianBlurTarget;
	// 多框模式下单集目标无效：返回首框目标保句柄有效（外部直读方均有各自的形状/就绪检查兜底）。
	const uint64_t PerfFrame = Client() ? Client()->PerfFrame() : 0;
	if(m_BlurBoxesFrame == PerfFrame && !m_vPreparedBlurBoxes.empty())
		return m_vPreparedBlurBoxes.front().m_Set.m_Destination;
	return m_GaussianBlurTarget;
}

void CUi::RenderGaussianBlur(const CUIRect &Rect, float Alpha, int Corners, float Rounding)
{
	// 诊断采样（qm_blur_roi）：统计真实触发模糊的调用者与物理像素矩形。
	// Rect 是 QmUi 虚拟坐标（600 高），物理像素须经当前屏幕映射换算。
	if(g_Config.m_QmBlurRoiProbe != 0 && Rect.w > 0.0f && Rect.h > 0.0f && Alpha > 0.0f && !DrawingSuppressed() && m_GaussianBlurSuppressionDepth <= 0)
	{
		static uint64_t s_LastFrame = UINT64_MAX;
		static uint64_t s_Frames = 0;
		static uint64_t s_Calls = 0;
		static double s_SumPhysFrac = 0;
		static double s_SumBBoxFrac = 0;
		static double s_FramePhys = 0;
		static float s_MinX = 0, s_MinY = 0, s_MaxX = 0, s_MaxY = 0;
		static bool s_HasRect = false;
		static std::map<const char *, uint64_t> s_ByCaller;
		static std::map<uintptr_t, uint64_t> s_ByAddr;
		const uint64_t Frame = Client() ? Client()->PerfFrame() : 0;
		if(Frame != s_LastFrame)
		{
			if(s_LastFrame != UINT64_MAX)
			{
				const double ScreenPx = (double)Graphics()->ScreenWidth() * Graphics()->ScreenHeight();
				++s_Frames;
				s_SumPhysFrac += s_HasRect && ScreenPx > 0 ? s_FramePhys / ScreenPx : 0;
				s_SumBBoxFrac += s_HasRect && ScreenPx > 0 ? (double)(s_MaxX - s_MinX) * (s_MaxY - s_MinY) / ScreenPx : 0;
				if(s_Frames % 300 == 0)
				{
					dbg_msg("qm_blur_roi", "frames=%llu calls=%llu avg_phys_frac=%.4f avg_bbox_frac=%.4f", (unsigned long long)s_Frames, (unsigned long long)s_Calls, s_SumPhysFrac / s_Frames, s_SumBBoxFrac / s_Frames);
					for(const auto &Pair : s_ByCaller)
						dbg_msg("qm_blur_roi_caller", "%s calls=%llu", Pair.first, (unsigned long long)Pair.second);
					for(const auto &Pair : s_ByAddr)
						dbg_msg("qm_blur_roi_addr", "caller_rva=0x%llx calls=%llu", (unsigned long long)(Pair.first - (uintptr_t)GetModuleHandleA(nullptr)), (unsigned long long)Pair.second);
				}
			}
			s_LastFrame = Frame;
			s_FramePhys = 0;
			s_HasRect = false;
		}
		float SX0, SY0, SX1, SY1;
		Graphics()->GetScreen(&SX0, &SY0, &SX1, &SY1);
		const float MW = SX1 - SX0, MH = SY1 - SY0;
		if(MW > 0 && MH > 0)
		{
			const float PSX = Graphics()->ScreenWidth() / MW;
			const float PSY = Graphics()->ScreenHeight() / MH;
			const float PX0 = (Rect.x - SX0) * PSX;
			const float PY0 = (Rect.y - SY0) * PSY;
			const float PX1 = (Rect.x + Rect.w - SX0) * PSX;
			const float PY1 = (Rect.y + Rect.h - SY0) * PSY;
			s_FramePhys += (double)(PX1 - PX0) * (PY1 - PY0);
			if(!s_HasRect)
			{
				s_MinX = PX0;
				s_MinY = PY0;
				s_MaxX = PX1;
				s_MaxY = PY1;
				s_HasRect = true;
			}
			else
			{
				s_MinX = std::min(s_MinX, PX0);
				s_MinY = std::min(s_MinY, PY0);
				s_MaxX = std::max(s_MaxX, PX1);
				s_MaxY = std::max(s_MaxY, PY1);
			}
			++s_Calls;
			// 调用者符号：帧外返回地址经 DbgHelp 符号化（诊断专用，静态缓存名字符串）。
#if defined(CONF_PLATFORM_WIN64)
			{
				void *aFrames[6];
				const USHORT NumFrames = RtlCaptureStackBackTrace(0, 6, aFrames, nullptr);
				const uintptr_t Addr = NumFrames >= 2 ? (uintptr_t)aFrames[1] : (uintptr_t)_ReturnAddress();
				s_ByAddr[Addr]++;
				s_ByCaller["by_rva"]++;
			}
#else
			s_ByCaller["RenderGaussianBlur"]++;
#endif
		}
	}
	// 多 ROI 预声明：面板绘制时就地声明自身矩形供下一帧边界预判（此处屏幕映射仍是 UI 坐标）。
	if(Rect.w > 0.0f && Rect.h > 0.0f && Alpha > 0.0f && !DrawingSuppressed() && m_GaussianBlurSuppressionDepth <= 0)
		DeclareGaussianBlurRoi(Rect);
	// 调用方（模糊作用域与 HUD 背景）只看作用域，不看 qm_gaussian_blur，因此功能关闭时
	// 每个半透明矩形仍会走到这里。关闭是用户的正常选择、不是失败，不能打 trace——
	// 否则 qm_graphics_trace 一开，加载界面/主菜单每帧都会刷满 "prepare failed"。
	// 预布局输入趟与测量趟只跑逻辑，不能提交任何外观；否则控件底色被 DrawingSuppressed
	// 拦下后，单独提交的模糊层会留在旧位置，表现为拖拽卡片时左侧出现一条条“骨架”。
	if(DrawingSuppressed() || m_GaussianBlurSuppressionDepth > 0 || Rect.w <= 0.0f || Rect.h <= 0.0f || Alpha <= 0.0f || !PrepareGaussianBlur())
	{
		if(!DrawingSuppressed() && g_Config.m_QmGaussianBlur != 0 && g_Config.m_QmGraphicsTrace >= 1 && m_GaussianBlurSuppressionDepth <= 0 && Rect.w > 0.0f && Rect.h > 0.0f && Alpha > 0.0f)
			dbg_msg("ui/blur", "blur unavailable this frame (prepare failed)");
		return;
	}

	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const float MappedWidth = ScreenX1 - ScreenX0;
	const float MappedHeight = ScreenY1 - ScreenY0;
	if(MappedWidth <= 0.0f || MappedHeight <= 0.0f)
		return;

	CUIRect ClippedRect = Rect;
	if(IsClipped())
	{
		const CUIRect &CurrentClip = *ClipArea();
		const float Left = std::max(ClippedRect.x, CurrentClip.x);
		const float Top = std::max(ClippedRect.y, CurrentClip.y);
		const float Right = std::min(ClippedRect.x + ClippedRect.w, CurrentClip.x + CurrentClip.w);
		const float Bottom = std::min(ClippedRect.y + ClippedRect.h, CurrentClip.y + CurrentClip.h);
		ClippedRect = {Left, Top, Right - Left, Bottom - Top};
	}
	if(ClippedRect.w <= 0.0f || ClippedRect.h <= 0.0f)
		return;

	const float PixelScaleX = Graphics()->ScreenWidth() / MappedWidth;
	const float PixelScaleY = Graphics()->ScreenHeight() / MappedHeight;
	const int ClipX0 = std::clamp((int)std::floor((ClippedRect.x - ScreenX0) * PixelScaleX), 0, Graphics()->ScreenWidth());
	const int ClipY0 = std::clamp((int)std::floor((ClippedRect.y - ScreenY0) * PixelScaleY), 0, Graphics()->ScreenHeight());
	const int ClipX1 = std::clamp((int)std::ceil((ClippedRect.x + ClippedRect.w - ScreenX0) * PixelScaleX), 0, Graphics()->ScreenWidth());
	const int ClipY1 = std::clamp((int)std::ceil((ClippedRect.y + ClippedRect.h - ScreenY0) * PixelScaleY), 0, Graphics()->ScreenHeight());
	if(ClipX1 <= ClipX0 || ClipY1 <= ClipY0)
		return;

	// 多框绘制：面板被某个已备小框完整包含时用该框的目标与相对 UV（零额外捕获）；
	// 落在所有框之外（未声明入口的首帧面板）时退役全框、本帧强制全屏重备，声明覆盖后稳态不再发生。
	const SPreparedBlurBox *pCoveringBox = nullptr;
	if(m_BlurBoxesFrame == (Client() ? Client()->PerfFrame() : 0) && !m_vPreparedBlurBoxes.empty())
	{
		for(const auto &Box : m_vPreparedBlurBoxes)
		{
			if(ClipX0 >= Box.m_X && ClipY0 >= Box.m_Y && ClipX1 <= Box.m_X + Box.m_W && ClipY1 <= Box.m_Y + Box.m_H)
			{
				pCoveringBox = &Box;
				break;
			}
		}
		if(pCoveringBox == nullptr)
		{
			RetirePreparedBlurBoxesToCache();
			RetireCurrentBlurTargetSetToCache();
			m_GaussianBlurForceFullFrame = Client() ? Client()->PerfFrame() : 0;
			m_BackgroundBlurFrame = 0;
			m_GaussianBlurPreparedFrame = 0;
			m_GaussianBlurPrepared = false;
			if(!PrepareGaussianBlur())
				return;
		}
	}
	// ROI 安全兜底：已按局部 ROI 备好模糊、而本面板落在 ROI 之外（未预声明入口）时，
	// 销毁局部目标并按全屏重备整帧，任何后续面板都不裁切。
	const bool RoiActive = m_GaussianBlurRoiW > 0 && m_GaussianBlurRoiH > 0 &&
			       (m_GaussianBlurRoiW < Graphics()->ScreenWidth() || m_GaussianBlurRoiH < Graphics()->ScreenHeight());
	if(pCoveringBox == nullptr && RoiActive && (ClipX0 < m_GaussianBlurRoiX || ClipY0 < m_GaussianBlurRoiY || ClipX1 > m_GaussianBlurRoiX + m_GaussianBlurRoiW || ClipY1 > m_GaussianBlurRoiY + m_GaussianBlurRoiH))
	{
		// 不销毁任何目标：当前集退役进缓存，本帧强制全屏重备，下一帧边界重新按声明切回局部集。
		RetireCurrentBlurTargetSetToCache();
		m_GaussianBlurForceFullFrame = Client() ? Client()->PerfFrame() : 0;
		m_BackgroundBlurFrame = 0;
		m_GaussianBlurPreparedFrame = 0;
		if(!PrepareGaussianBlur())
			return;
	}
	const bool UseRoiUV = m_GaussianBlurRoiW > 0 && m_GaussianBlurRoiH > 0 &&
			      (m_GaussianBlurRoiW < Graphics()->ScreenWidth() || m_GaussianBlurRoiH < Graphics()->ScreenHeight());

	Graphics()->ClipEnable(ClipX0, ClipY0, ClipX1 - ClipX0, ClipY1 - ClipY0);
	Graphics()->BlendNormal();
	// 掩码必须和面板落在同一块物理像素矩形上：面板走 SDF 前会把矩形对齐到物理像素，
	// 掩码这层如果还用原始亚像素矩形，两者最多差半个像素——差的那一侧会漏出一条没被
	// 面板盖住的模糊背景（看起来像一条细白线，且随亚像素位置在上/下边之间跳）。
	const float MaskPixelSize = std::max(std::abs(MappedWidth) / std::max((float)Graphics()->ScreenWidth(), 1.0f), 0.0001f);
	const SRoundedRectGeometry MaskGeometry = ResolveRoundedRectGeometry(Rect.x, Rect.y, Rect.w, Rect.h, Rounding, MaskPixelSize);
	const CUIRect MaskRect{MaskGeometry.m_X, MaskGeometry.m_Y, MaskGeometry.m_W, MaskGeometry.m_H};
	IGraphics::SRenderTargetDrawParams DrawParams;
	DrawParams.m_X = MaskRect.x;
	DrawParams.m_Y = MaskRect.y;
	DrawParams.m_W = MaskRect.w;
	DrawParams.m_H = MaskRect.h;
	DrawParams.m_Alpha = std::clamp(Alpha, 0.0f, 1.0f);
	DrawParams.m_Corners = Corners;
	DrawParams.m_Rounding = MaskGeometry.m_Rounding;
	// 模糊掩码跟着面板用的是同一条圆角曲线，否则角上会漏出没模糊的边。
	DrawParams.m_CornerSmoothing = QmEffectiveCornerSmoothing();
	DrawParams.m_CornerCurve = (float)g_Config.m_QmUiCornerCurve;
	DrawParams.m_CornerSeam = QmEffectiveCapsuleSeam();
	if(pCoveringBox != nullptr)
	{
		// 局部框目标只覆盖该框：UV 改为相对框物理矩形的比例，其余与全屏路径一致。
		const float RoiX1 = (MaskRect.x - ScreenX0) * PixelScaleX;
		const float RoiY1 = (MaskRect.y - ScreenY0) * PixelScaleY;
		const float RoiX2 = (MaskRect.x + MaskRect.w - ScreenX0) * PixelScaleX;
		const float RoiY2 = (MaskRect.y + MaskRect.h - ScreenY0) * PixelScaleY;
		// 子矩形目标直接按物理像素从上向下存入纹理（blit dstOffsets 顶部翻转），
		// 与全屏路径的约定一致（不取 1-v）：U/V 均为相对框物理矩形的比例。
		DrawParams.SetTextureCoordinates(
			(RoiX1 - pCoveringBox->m_X) / pCoveringBox->m_W,
			(RoiY1 - pCoveringBox->m_Y) / pCoveringBox->m_H,
			(RoiX2 - pCoveringBox->m_X) / pCoveringBox->m_W,
			(RoiY2 - pCoveringBox->m_Y) / pCoveringBox->m_H);
	}
	else if(UseRoiUV)
	{
		// 局部目标只覆盖 ROI：UV 改为相对 ROI 物理矩形的比例，其余与全屏路径一致。
		const float RoiX1 = (MaskRect.x - ScreenX0) * PixelScaleX;
		const float RoiY1 = (MaskRect.y - ScreenY0) * PixelScaleY;
		const float RoiX2 = (MaskRect.x + MaskRect.w - ScreenX0) * PixelScaleX;
		const float RoiY2 = (MaskRect.y + MaskRect.h - ScreenY0) * PixelScaleY;
		DrawParams.SetTextureCoordinates(
			(RoiX1 - m_GaussianBlurRoiX) / m_GaussianBlurRoiW,
			1.0f - (RoiY1 - m_GaussianBlurRoiY) / m_GaussianBlurRoiH,
			(RoiX2 - m_GaussianBlurRoiX) / m_GaussianBlurRoiW,
			1.0f - (RoiY2 - m_GaussianBlurRoiY) / m_GaussianBlurRoiH);
	}
	else
	{
		DrawParams.SetTextureCoordinates(
			(MaskRect.x - ScreenX0) / MappedWidth,
			1.0f - (MaskRect.y - ScreenY0) / MappedHeight,
			(MaskRect.x + MaskRect.w - ScreenX0) / MappedWidth,
			1.0f - (MaskRect.y + MaskRect.h - ScreenY0) / MappedHeight);
	}
	Graphics()->DrawRenderTarget(pCoveringBox != nullptr ? pCoveringBox->m_Set.m_Destination : GaussianBlurTarget(), DrawParams);
	if(IsClipped())
		UpdateClipping();
	else
		Graphics()->ClipDisable();
}

void CUi::OnCursorMove(float X, float Y)
{
	if(!CheckMouseLock())
	{
		m_UpdatedMousePos.x = std::clamp(m_UpdatedMousePos.x + X, 0.0f, Graphics()->WindowWidth() - 1.0f);
		m_UpdatedMousePos.y = std::clamp(m_UpdatedMousePos.y + Y, 0.0f, Graphics()->WindowHeight() - 1.0f);
	}

	m_UpdatedMouseDelta += vec2(X, Y);
}

void CUi::BeginWheelOwnershipFrame()
{
	const uint64_t FrameId = Client()->PerfFrame();
	if(m_WheelOwnership.FrameStarted(FrameId))
		return;
	float RawDelta = 0.0f;
	if(ConsumeHotkey(HOTKEY_SCROLL_UP))
		RawDelta += 120.0f;
	if(ConsumeHotkey(HOTKEY_SCROLL_DOWN))
		RawDelta -= 120.0f;
	BeginWheelOwnershipFrame(FrameId, RawDelta, Input() != nullptr && Input()->AltIsPressed());
}

void CUi::RegisterWheelOwner(const void *pOwnerId, EUiWheelOwnerPriority Priority, const CUIRect &HotRect, bool Eligible)
{
	QmRegisterWheelOwnerCandidate(m_WheelOwnership, {pOwnerId, Priority, HotRect, Eligible && !WheelInputBlocked(pOwnerId)}, MousePos(), Enabled());
}

bool CUi::TryConsumeWheel(const void *pOwnerId, float *pDelta)
{
	return !WheelInputBlocked(pOwnerId) && QmTryConsumeWheel(m_WheelOwnership, pOwnerId, pDelta);
}

bool CUi::WheelInputBlocked(const void *pOwnerId) const
{
	if(RenderOnly() || !Enabled())
		return true;
	const auto Top = std::find_if(m_vPopupMenus.rbegin(), m_vPopupMenus.rend(), [](const SPopupMenu &Popup) { return !Popup.m_Closing; });
	if(Top == m_vPopupMenus.rend())
		return false;
	// 父回调可为活动子列表预登记，但自己的正文不得抢先消费子层滚轮。
	if(pOwnerId == Top->m_pId)
		return false;
	if(m_RenderingPopupMenus)
		return m_pRenderingPopupId != Top->m_pId;
	return std::any_of(m_vPopupMenus.begin(), m_vPopupMenus.end(), [](const SPopupMenu &Popup) {
		return !Popup.m_Closing && Popup.m_Props.m_CenterInViewport && Popup.m_Props.m_BlockUnderlyingScroll;
	});
}

void CUi::SetKeyboardFocus(const void *pId)
{
	if(RenderOnly() || UnderlyingPointerInputBlocked())
		return;
	m_KeyboardFocus = {};
	m_KeyboardFocus.m_pItem = pId;
	m_KeyboardFocus.m_pPopupId = m_pRenderingPopupId;
	m_KeyboardFocus.m_Source.Assign(m_pInteractionContext, m_pInteractionCardId, PopupSourceFrame());
	m_KeyboardFocus.m_Frame = PopupSourceFrame();
}

void CUi::QueuePopupFocusRestore(const SPopupFocus &Focus)
{
	m_PendingPopupFocus = Focus;
	m_PendingPopupFocus.m_Frame = PopupSourceFrame();
}

void CUi::RestorePopupFocus(const void *pId, CLineInput *pLineInput)
{
	if(RenderOnly() || UnderlyingPointerInputBlocked() || m_PendingPopupFocus.m_pItem != pId ||
		m_PendingPopupFocus.m_pPopupId != m_pRenderingPopupId)
		return;
	if(m_PendingPopupFocus.m_Source.Context() != m_pInteractionContext ||
		(m_PendingPopupFocus.m_Source.CardId() != nullptr ?
				!m_PendingPopupFocus.m_Source.Matches(m_pInteractionContext, m_pInteractionCardId) :
				m_pInteractionCardId != nullptr))
		return;
	const bool RestoreText = pLineInput != nullptr && m_PendingPopupFocus.m_pTextInput == pLineInput;
	const bool FromKeyboard = m_PendingPopupFocus.m_FromKeyboard;
	m_PendingPopupFocus = {};
	SetKeyboardFocus(pId);
	m_KeyboardFocus.m_FromKeyboard = FromKeyboard;
	if(RestoreText)
	{
		// 只在真实控件确认存活后解引用，保留其光标与选择，不模拟鼠标按下。
		FocusTextInput(pLineInput);
	}
}

void CUi::UpdateEditBoxFocus(CLineInput *pLineInput, const CUIRect &HitRect)
{
	if(IsClipped())
	{
		const CUIRect Visible = HitRect.Intersection(*ClipArea());
		if(Visible.w <= 0.0f || Visible.h <= 0.0f)
		{
			// 字段仍在预布局中执行时，也要在完全裁剪后释放文本输入。
			if(m_pLastActiveItem == pLineInput || pLineInput->IsActive())
				ReleaseActiveTextInput(pLineInput);
			return;
		}
	}
	RestorePopupFocus(pLineInput, pLineInput);
}

int CUi::DoButtonGroupKeyboard(const void *const *ppIds, const bool *pEnabled, int Count)
{
	if(RenderOnly() || UnderlyingPointerInputBlocked() || !Enabled() || CLineInput::GetActiveInput() != nullptr || Count <= 0)
		return -1;
	int Focused = -1;
	for(int Index = 0; Index < Count; ++Index)
	{
		RestorePopupFocus(ppIds[Index]);
		if(m_KeyboardFocus.m_pItem == ppIds[Index])
			Focused = Index;
	}
	const bool Tab = CLineInput::GetActiveInput() == nullptr && ConsumeHotkey(HOTKEY_TAB);
	const bool Backward = Tab ? Input()->ShiftIsPressed() : Focused >= 0 && ConsumeHotkey(HOTKEY_LEFT);
	const bool Forward = !Tab && Focused >= 0 && ConsumeHotkey(HOTKEY_RIGHT);
	if(Tab || Backward || Forward || (Focused >= 0 && !pEnabled[Focused]))
	{
		const int Step = Backward ? -1 : 1;
		int Next = Focused >= 0 ? Focused : Backward ? 0 :
							       Count - 1;
		Focused = -1;
		for(int Attempt = 0; Attempt < Count; ++Attempt)
		{
			Next = (Next + Step + Count) % Count;
			if(pEnabled[Next])
			{
				Focused = Next;
				break;
			}
		}
		SetKeyboardFocus(Focused >= 0 ? ppIds[Focused] : nullptr);
		m_KeyboardFocus.m_FromKeyboard = Focused >= 0;
	}
	if(Focused >= 0)
	{
		m_KeyboardFocus.m_Frame = PopupSourceFrame();
		if(pEnabled[Focused] && ConsumeHotkey(HOTKEY_ENTER))
			return Focused;
	}
	return -1;
}

bool CUi::FocusTextInput(CLineInput *pLineInput)
{
	if(!Enabled() || RenderOnly() || UnderlyingPointerInputBlocked())
		return false;
	pLineInput->Activate(EInputPriority::UI);
	if(!pLineInput->IsActive())
		return false;
	m_pLastActiveItem = pLineInput;
	TrackActiveTextInput(pLineInput);
	return true;
}

void CUi::TrackActiveTextInput(CLineInput *pLineInput)
{
	if(RenderOnly())
		return;
	m_pTrackedTextInput = pLineInput;
	m_pTrackedTextPopupId = m_pRenderingPopupId;
	m_TextInputSource.Assign(m_pInteractionContext, m_pInteractionCardId, PopupSourceFrame());
}

void CUi::ReleaseTrackedTextInput()
{
	if(m_pTrackedTextInput == nullptr)
		return;
	// 来源消失时控件可能已经销毁；仅对当前仍存活的活动输入对象调用方法。
	CLineInput *pLineInput = m_pTrackedTextInput;
	if(CLineInput::GetActiveInput() == pLineInput)
		pLineInput->Deactivate();
	if(m_pActiveItem == pLineInput)
		m_pActiveItem = nullptr;
	if(m_pLastActiveItem == pLineInput)
		m_pLastActiveItem = nullptr;
	if(pLineInput == &m_ActiveValueSelectorState.m_NumberInput)
		m_ActiveValueSelectorState.m_pLastTextId = nullptr;
	m_pTrackedTextInput = nullptr;
	m_pTrackedTextPopupId = nullptr;
	m_TextInputSource = {};
}

void CUi::Update()
{
	UpdateQmUiFormFactor();
	m_PopupSourceClock.Update(Client()->PerfFrame());
	if(!IsPopupOpen() && PopupSourceFrame() > m_KeyboardFocus.m_Frame + 1)
		m_KeyboardFocus = {};
	if(PopupSourceFrame() > m_PendingPopupFocus.m_Frame + 1)
		m_PendingPopupFocus = {};
	PruneInteractionSources(true);
	// 孤儿阻断弹窗兜底清扫：要求来源每帧刷新的弹窗（下拉选择弹层等）若连续
	// 两帧未刷新，说明来源渲染已停止且当前没有任何 RenderPopupMenus 调用方
	// 在运行（如聊天模式退出后弹窗残留），在这里强制关闭，防止底层指针输入
	// 被永久锁死。正常刷新节奏下弹层在前一帧渲染中刚刷新，差值恰为 1，不受影响。
	const uint64_t CurFrame = PopupSourceFrame();
	for(size_t i = 0; i < m_vPopupMenus.size();)
	{
		const SPopupMenu &PopupMenu = m_vPopupMenus[i];
		const bool Stale = !PopupMenu.m_Closing && PopupMenu.m_Props.m_RequireSourceRefresh &&
				   !QmDropdownSourceAlive(CurFrame, PopupMenu.m_Props.m_SourceFrame, true);
		if(!Stale)
		{
			++i;
			continue;
		}
		// ClosePopupMenu 至少移除目标自身（并按栈序连带其上方子弹窗），索引不前进
		ClosePopupMenu(PopupMenu.m_pId, true, false);
	}
	BeginWheelOwnershipFrame();
	m_MenuUiFirstWheelPerf = false;
	const int UiScale = std::clamp(g_Config.m_QmUiScale, 50, 200);
	if(UiScale != m_LastUiScale)
	{
		m_LastUiScale = UiScale;
		Client()->OnWindowResize();
	}
	const vec2 WindowSize = vec2(Graphics()->WindowWidth(), Graphics()->WindowHeight());
	const CUIRect *pScreen = Screen();

	unsigned UpdatedMouseButtonsNext = 0;
	if(m_DirectTouchInput && m_pTouchScrollRegion != nullptr && !m_TouchScrollRegionSeen)
		CancelTouchInput();
	m_TouchScrollRegionSeen = false;
	m_TouchScrollDelta = vec2(0.0f, 0.0f);
	if(Enabled())
	{
		unsigned SampledMouseButtons = 0;
		for(int MouseKey = KEY_MOUSE_1; MouseKey <= KEY_MOUSE_3; ++MouseKey)
		{
			if(Input()->KeyIsPressed(MouseKey))
				SampledMouseButtons |= 1u << (MouseKey - KEY_MOUSE_1);
		}
		m_MouseButtonsBlockedUntilRelease &= SampledMouseButtons;
		// 有事件的按钮以事件锁存状态为准；没有事件时仍按物理状态采样。
		// 待处理按下额外保留一帧，让“按下+抬起”都落在空档时仍能形成一次点击。
		m_UpdatedMouseButtons = (SampledMouseButtons & ~m_MouseEventButtons) |
					(m_LatchedMouseButtons & m_MouseEventButtons) |
					m_PendingMousePresses;
		m_UpdatedMouseButtons &= ~m_MouseButtonsBlockedUntilRelease;
		m_MouseEventButtons = 0;
		m_PendingMousePresses = 0;
	}
	else
	{
		m_LatchedMouseButtons = 0;
		m_MouseEventButtons = 0;
		m_PendingMousePresses = 0;
	}
	if(Enabled() || m_DirectTouchInput)
	{
		// Update mouse position and buttons based on touch finger state
		UpdateTouchState(m_TouchState);
		if(m_DirectTouchInput)
		{
			if(m_TouchState.m_DirectStarted || !m_TouchState.m_AnyPressed || m_TouchState.m_DirectCancelled)
			{
				m_pTouchDragId = nullptr;
				if(!m_TouchState.m_AnyPressed || !m_TouchState.m_DirectTracking || !m_TouchState.m_DirectMoved)
					m_pTouchScrollRegion = nullptr;
			}
			if(m_TouchState.m_DirectCancelled)
				CancelTouchItem();
			if(m_TouchState.m_DirectTracking && m_TouchState.m_DirectMoved && !m_TouchState.m_DirectDragging &&
				!m_TouchState.m_DirectLongPress && m_pTouchScrollRegion != nullptr)
			{
				const vec2 Movement = (m_TouchState.m_PrimaryPosition - m_TouchState.m_DirectStartPosition) * pScreen->Size();
				const float AxisMovement = m_TouchScrollHorizontal ? Movement.x : Movement.y;
				if(m_TouchState.m_DirectScrolling || absolute(AxisMovement) > 8.0f)
				{
					m_TouchScrollDelta = m_TouchState.m_DirectScrolling ? m_TouchState.m_PrimaryDelta * pScreen->Size() : Movement;
					m_TouchState.m_DirectScrolling = true;
					m_TouchState.m_PrimaryPressed = false;
					CancelTouchItem();
				}
			}
		}
		if(m_TouchState.m_AnyPressed)
		{
			if(!CheckMouseLock())
			{
				m_UpdatedMousePos = m_TouchState.m_PrimaryPosition * WindowSize;
				m_UpdatedMousePos.x = std::clamp(m_UpdatedMousePos.x, 0.0f, WindowSize.x - 1.0f);
				m_UpdatedMousePos.y = std::clamp(m_UpdatedMousePos.y, 0.0f, WindowSize.y - 1.0f);
			}
			m_UpdatedMouseDelta += m_TouchState.m_PrimaryDelta * WindowSize;

			// Scroll currently hovered scroll region with touch scroll gesture.
			if(m_TouchState.m_ScrollAmount != vec2(0.0f, 0.0f))
			{
				if(m_pHotScrollRegion != nullptr && !RenderOnly() && !IsPopupOpen())
				{
					m_pHotScrollRegion->ScrollRelativeDirect(-m_TouchState.m_ScrollAmount * pScreen->Size());
				}
				m_TouchState.m_ScrollAmount = vec2(0.0f, 0.0f);
			}

			// We need to delay the click until the next update or it's not possible to use UI
			// elements because click and hover would happen at the same time for touch events.
			if(m_DirectTouchInput)
			{
				// 直接触控按当前坐标命中；不把按下延迟到下一帧或移交给后到的手指。
				m_UpdatedMouseButtons = (m_TouchState.m_PrimaryPressed ? 1u : 0u) | (m_TouchState.m_SecondaryPressed ? 2u : 0u);
			}
			else if(m_TouchState.m_PrimaryPressed)
			{
				m_UpdatedMouseButtons |= 1;
			}
			if(!m_DirectTouchInput && m_TouchState.m_SecondaryPressed)
			{
				m_UpdatedMouseButtons |= 2;
			}
		}
	}

	m_MousePos = m_UpdatedMousePos * vec2(pScreen->w, pScreen->h) / WindowSize;
	m_MouseDelta = m_UpdatedMouseDelta;
	m_UpdatedMouseDelta = vec2(0.0f, 0.0f);
	m_LastMouseButtons = m_MouseButtons;
	m_MouseButtons = m_UpdatedMouseButtons;
	m_UpdatedMouseButtons = UpdatedMouseButtonsNext;
	// 新的一帧允许按钮再次激活。
	m_ButtonActivatedThisFrame = false;

	m_pHotItem = m_pBecomingHotItem;
	if(m_pActiveItem)
		m_pHotItem = m_pActiveItem;
	m_pBecomingHotItem = nullptr;
	m_pHotScrollRegion = m_pBecomingHotScrollRegion;
	m_pBecomingHotScrollRegion = nullptr;
	m_BecomingHotScrollRegionPriority = EUiWheelOwnerPriority::PAGE;
	m_UnderlyingScrollBlocked = false;
	for(const SPopupMenu &PopupMenu : m_vPopupMenus)
	{
		// 出场动画中的弹窗已逻辑关闭，不再锁定下层页面滚动。
		if(PopupMenu.m_Closing)
			continue;
		if(PopupMenu.m_Props.m_BlockUnderlyingScroll && MouseInside(&PopupMenu.m_Rect) && (!PopupMenu.m_Props.m_ClipToViewport || MouseInside(&PopupMenu.m_Props.m_Viewport)))
		{
			m_UnderlyingScrollBlocked = true;
			break;
		}
	}

	if(Enabled())
	{
		CLineInput *pActiveInput = CLineInput::GetActiveInput();
		if(pActiveInput && m_pLastActiveItem && pActiveInput != m_pLastActiveItem)
			pActiveInput->Deactivate();
	}
	else
	{
		m_pHotItem = nullptr;
		m_pActiveItem = nullptr;
		m_pHotScrollRegion = nullptr;
	}
}

void CUi::DebugRender(float X, float Y)
{
	MapScreen();

	const CUiScopedTextRenderState TextState(*TextRender());
	TextRender()->SetFontPreset(ui_token::hud::font::DEBUG_PRESET);
	char aBuf[512];
	str_format(aBuf, sizeof(aBuf), Localize("Hovered: %p   Next hovered: %p   Active: %p   Last active: %p"), HotItem(), NextHotItem(), ActiveItem(), m_pLastActiveItem);
	const float FontSize = ui_token::hud::font::DebugSize(Screen()->w, Screen()->h);
	const float Available = std::max(1.0f, Screen()->w - X);
	const float FittedSize = FontSize * std::min(1.0f, Available / std::max(1.0f, TextRender()->TextWidth(FontSize, aBuf)));
	TextRender()->Text(X, Y, FittedSize, aBuf);
}

bool CUi::MouseInside(const CUIRect *pRect) const
{
	return pRect->Inside(MousePos());
}

bool CUi::UnderlyingPointerInputBlocked() const
{
	// 内容过渡趟读取的是动画中的临时矩形，任何按下/释放都不应在那里结算。
	if(m_PointerInputSuppressDepth > 0)
		return true;

	if(m_PopupInputDepth > 0)
		return false;

	return std::any_of(m_vPopupMenus.begin(), m_vPopupMenus.end(), [](const SPopupMenu &PopupMenu) {
		// 出场动画中的弹窗已逻辑关闭，不再锁定下层页面指针交互。
		return !PopupMenu.m_Closing && PopupMenu.m_Props.m_BlockUnderlyingPointerInput;
	});
}

bool CUi::MouseHovered(const CUIRect *pRect) const
{
	// 输入判定语义：任何非交互趟（测量、背景/回放）一律不响应——
	// click-outside、DoButtonLogic 等输入路径都依赖这一点。
	// 控件外观用 VisualSurfaceHovered / VisualHotItem（内容 DRAW 回放放行），
	// 两者不可混用。
	return !RenderOnly() && !UnderlyingPointerInputBlocked() && MouseInside(pRect) && MouseInsideClip();
}

bool CUi::MouseInsideOpenPopupMenu() const
{
	const vec2 Mouse = MousePos();
	return std::any_of(m_vPopupMenus.begin(), m_vPopupMenus.end(), [Mouse](const SPopupMenu &PopupMenu) {
		return !PopupMenu.m_Closing && PopupMenu.m_Props.m_BlockUnderlyingPointerInput && PopupMenu.m_Rect.Inside(Mouse);
	});
}

bool CUi::TooltipSourceHovered(const CUIRect *pRect, const bool FromPopup) const
{
	if(RenderOnly() || pRect == nullptr || !MouseInside(pRect) || !MouseInsideClip())
		return false;
	if(!UnderlyingPointerInputBlocked())
		return true;
	// 弹窗接管指针期间，只有弹窗自己登记、且整块落在该弹窗内的来源仍算悬浮。
	// 下层控件即使矩形恰好和弹窗重合也不会透出提示。
	if(!FromPopup)
		return false;
	const vec2 Mouse = MousePos();
	const CUIRect Source = *pRect;
	return std::any_of(m_vPopupMenus.begin(), m_vPopupMenus.end(), [Mouse, &Source](const SPopupMenu &PopupMenu) {
		if(PopupMenu.m_Closing || !PopupMenu.m_Props.m_BlockUnderlyingPointerInput || !PopupMenu.m_Rect.Inside(Mouse))
			return false;
		return Source.x >= PopupMenu.m_Rect.x && Source.y >= PopupMenu.m_Rect.y &&
		       Source.x + Source.w <= PopupMenu.m_Rect.x + PopupMenu.m_Rect.w &&
		       Source.y + Source.h <= PopupMenu.m_Rect.y + PopupMenu.m_Rect.h;
	});
}

bool CUi::TooltipSourceHoveredForced(const CUIRect *pRect, const bool FromPopup) const
{
	if(RenderOnly() || pRect == nullptr)
		return false;
	// 强制悬浮的本意是绕过“必须有真实指针”的限制，不是绕过弹层遮挡。
	if(!UnderlyingPointerInputBlocked())
		return true;
	if(!FromPopup)
		return false;
	const vec2 Mouse = MousePos();
	const CUIRect Source = *pRect;
	return std::any_of(m_vPopupMenus.begin(), m_vPopupMenus.end(), [Mouse, &Source](const SPopupMenu &PopupMenu) {
		if(PopupMenu.m_Closing || !PopupMenu.m_Props.m_BlockUnderlyingPointerInput || !PopupMenu.m_Rect.Inside(Mouse))
			return false;
		return Source.x >= PopupMenu.m_Rect.x && Source.y >= PopupMenu.m_Rect.y &&
		       Source.x + Source.w <= PopupMenu.m_Rect.x + PopupMenu.m_Rect.w &&
		       Source.y + Source.h <= PopupMenu.m_Rect.y + PopupMenu.m_Rect.h;
	});
}

void CUi::ConvertMouseMove(float *pX, float *pY, IInput::ECursorType CursorType) const
{
	float Factor = 1.0f;
	switch(CursorType)
	{
	case IInput::CURSOR_MOUSE:
		Factor = g_Config.m_UiMousesens / 100.0f;
		break;
	case IInput::CURSOR_JOYSTICK:
		Factor = g_Config.m_UiControllerSens / 100.0f;
		break;
	default:
		dbg_assert_failed("CUi::ConvertMouseMove CursorType %d", (int)CursorType);
	}

	if(m_MouseSlow)
		Factor *= 0.05f;

	*pX *= Factor;
	*pY *= Factor;
}

void CUi::SetDirectTouchInput(bool Enabled)
{
	if(m_DirectTouchInput == Enabled)
		return;
	CancelTouchInput();
	m_DirectTouchInput = Enabled;
	m_TouchState = CTouchState();
	// 模式切换时已按下的手指必须松开，不能把旧手势当成新点击。
	m_TouchState.m_DirectBlocked = m_pInput != nullptr && !Input()->TouchFingerStates().empty();
}

void CUi::CancelTouchItem()
{
	const void *pCancelledItem = m_pActiveItem;
	// 输入框按下当帧可能尚未 Activate；同时撤销它的待激活焦点，避免滑动后弹出键盘。
	if(m_pTrackedTextInput != nullptr && pCancelledItem == m_pTrackedTextInput)
		ReleaseActiveTextInput(m_pTrackedTextInput);
	if(m_pLastActiveItem == pCancelledItem)
		m_pLastActiveItem = nullptr;
	m_pActiveItem = nullptr;
	m_pHotItem = nullptr;
	m_pBecomingHotItem = nullptr;
	m_ActiveButtonLogicButton = -1;
	m_ActiveDraggableButtonLogicButton = -1;
	DisableMouseLock();
}

void CUi::CancelTouchInput()
{
	if(!m_DirectTouchInput)
		return;
	if(m_TouchState.m_DirectTracking || m_TouchState.m_DirectBlocked)
	{
		CancelTouchItem();
		m_UpdatedMouseButtons = m_MouseButtons = m_LastMouseButtons = 0;
	}
	m_TouchState = CTouchState();
	m_TouchState.m_DirectBlocked = m_pInput != nullptr && !Input()->TouchFingerStates().empty();
	m_pTouchDragId = nullptr;
	m_pTouchScrollRegion = nullptr;
	m_TouchScrollDelta = vec2(0.0f, 0.0f);
	m_TouchScrollRegionSeen = false;
}

void CUi::ResetPointerInputForHandoff()
{
	CancelTouchItem();
	m_UpdatedMouseButtons = m_MouseButtons = m_LastMouseButtons = 0;
	m_LatchedMouseButtons = m_MouseEventButtons = m_PendingMousePresses = 0;
	m_MouseDelta = m_UpdatedMouseDelta = vec2(0.0f, 0.0f);
	m_MouseButtonsBlockedUntilRelease = 0;
	for(int MouseKey = KEY_MOUSE_1; MouseKey <= KEY_MOUSE_3; ++MouseKey)
	{
		if(Input()->KeyIsPressed(MouseKey))
			m_MouseButtonsBlockedUntilRelease |= 1u << (MouseKey - KEY_MOUSE_1);
	}
}

bool CUi::CaptureTouchDrag(const void *pId, const CUIRect *pRect)
{
	if(!m_DirectTouchInput || !m_TouchState.m_PrimaryPressed || RenderOnly() || UnderlyingPointerInputBlocked())
		return false;
	if(m_pTouchDragId == pId)
		return true;
	if(m_pTouchDragId != nullptr || !m_TouchState.m_DirectStarted || !MouseHovered(pRect))
		return false;
	m_pTouchDragId = pId;
	m_TouchState.m_DirectDragging = true;
	m_pTouchScrollRegion = nullptr;
	return true;
}

void CUi::RegisterTouchScrollRegion(CScrollRegion *pRegion, const CUIRect *pRect, bool Horizontal, EUiWheelOwnerPriority Priority, bool Eligible)
{
	if(!m_DirectTouchInput || RenderOnly())
		return;
	if(m_pTouchScrollRegion == pRegion)
	{
		m_TouchScrollRegionSeen = true;
		if(!Eligible || UnderlyingPointerInputBlocked())
			CancelTouchInput();
	}
	if(!Eligible || !m_TouchState.m_DirectStarted || m_pTouchDragId != nullptr || !MouseHovered(pRect))
		return;
	if(m_pTouchScrollRegion == nullptr || QmHotScrollRegionPriorityWins(m_TouchScrollPriority, Priority))
	{
		m_pTouchScrollRegion = pRegion;
		m_TouchScrollPriority = Priority;
		m_TouchScrollHorizontal = Horizontal;
		m_TouchScrollRegionSeen = true;
	}
}

vec2 CUi::ConsumeTouchScroll(CScrollRegion *pRegion)
{
	if(RenderOnly() || !m_DirectTouchInput || !m_TouchState.m_DirectScrolling || m_pTouchScrollRegion != pRegion)
		return vec2(0.0f, 0.0f);
	const vec2 Delta = m_TouchScrollDelta;
	m_TouchScrollDelta = vec2(0.0f, 0.0f);
	return Delta;
}

void CUi::UpdateDirectTouchState(CTouchState &State) const
{
	const auto &vFingers = Input()->TouchFingerStates();
	State.m_TapReleased = State.m_DirectStarted = State.m_DirectCancelled = false;
	State.m_PrimaryDelta = State.m_ScrollAmount = vec2(0.0f, 0.0f);
	State.m_AnyPressed = !vFingers.empty();
	State.m_PrimaryPressed = State.m_SecondaryPressed = false;
	auto *pEngineGraphics = dynamic_cast<IEngineGraphics *>(Graphics());
	const bool Focused = pEngineGraphics == nullptr || pEngineGraphics->WindowActive() != 0;
	const vec2 WindowSize(Graphics()->WindowWidth(), Graphics()->WindowHeight());
	const bool ContextValid = Enabled() && Focused && (!State.m_DirectTracking || State.m_DirectWindowSize == WindowSize);
	if(vFingers.empty())
	{
		State.m_TapReleased = ContextValid && State.m_DirectTracking && !State.m_DirectMoved && !State.m_DirectLongPress &&
				      !State.m_DirectDragging && !State.m_DirectScrolling;
		State.m_DirectCancelled = !ContextValid && State.m_DirectTracking;
		State.m_DirectTracking = State.m_DirectBlocked = State.m_DirectDragging = State.m_DirectScrolling = false;
		return;
	}
	const auto &Finger = vFingers.front();
	const bool Interrupted = !ContextValid || vFingers.size() != 1 ||
				 (State.m_DirectTracking && (State.m_DirectWindowSize != WindowSize || State.m_DirectFinger != Finger.m_Finger || State.m_DirectPressTime != Finger.m_PressTime));
	if(Interrupted)
	{
		State.m_DirectCancelled = State.m_DirectTracking;
		State.m_DirectTracking = State.m_DirectDragging = State.m_DirectScrolling = false;
		State.m_DirectBlocked = true;
		return;
	}
	if(State.m_DirectBlocked)
		return;
	if(!State.m_DirectTracking)
	{
		State.m_DirectTracking = State.m_DirectStarted = true;
		State.m_DirectMoved = State.m_DirectLongPress = false;
		State.m_DirectFinger = Finger.m_Finger;
		State.m_DirectPressTime = Finger.m_PressTime;
		State.m_DirectWindowSize = WindowSize;
		State.m_DirectStartPosition = Finger.m_Position;
		State.m_SecondaryActivationTime = Client()->GlobalTime();
	}
	else
	{
		State.m_PrimaryDelta = Finger.m_Position - State.m_PrimaryPosition;
	}
	State.m_PrimaryPosition = Finger.m_Position;
	const float ScreenHeight = QmUiVirtualScreenHeight(g_Config.m_QmUiScale);
	const vec2 Movement = (State.m_PrimaryPosition - State.m_DirectStartPosition) * vec2(Graphics()->ScreenAspect() * ScreenHeight, ScreenHeight);
	if(!State.m_DirectMoved && length(Movement) > 8.0f)
	{
		State.m_DirectMoved = true;
		State.m_DirectCancelled = !State.m_DirectDragging;
	}
	if(!State.m_DirectMoved && !State.m_DirectDragging && !State.m_DirectScrolling && !State.m_DirectLongPress &&
		Client()->GlobalTime() - State.m_SecondaryActivationTime >= 0.5f)
	{
		// 长按接管前先撤销左键 active，避免右键菜单打开时额外点击原按钮。
		State.m_DirectLongPress = State.m_DirectCancelled = true;
	}
	State.m_PrimaryPressed = !State.m_DirectLongPress && !State.m_DirectScrolling && (!State.m_DirectMoved || State.m_DirectDragging);
	State.m_SecondaryPressed = State.m_DirectLongPress;
}

void CUi::UpdateTouchState(CTouchState &State, bool AllowDirectTouch) const
{
	if(m_DirectTouchInput && AllowDirectTouch)
	{
		UpdateDirectTouchState(State);
		return;
	}
	State.m_TapReleased = false;
	const std::vector<IInput::CTouchFingerState> &vTouchFingerStates = Input()->TouchFingerStates();

	// Updated touch position as long as any finger is beinged pressed.
	const bool WasAnyPressed = State.m_AnyPressed;
	State.m_AnyPressed = !vTouchFingerStates.empty();
	if(State.m_AnyPressed)
	{
		// We always use the position of first finger being pressed down. Multi-touch UI is
		// not possible and always choosing the last finger would cause the cursor to briefly
		// warp without having any effect if multiple fingers are used.
		const IInput::CTouchFingerState &PrimaryTouchFingerState = vTouchFingerStates.front();
		State.m_PrimaryPosition = PrimaryTouchFingerState.m_Position;
		State.m_PrimaryDelta = PrimaryTouchFingerState.m_Delta;
	}

	// Update primary (left click) and secondary (right click) action.
	if(State.m_SecondaryPressedNext)
	{
		// The secondary action is delayed by one frame until the primary has been released,
		// otherwise most UI elements cannot be activated by the secondary action because they
		// never become the hot-item unless all mouse buttons are released for one frame.
		State.m_SecondaryPressedNext = false;
		State.m_SecondaryPressed = true;
	}
	else if(vTouchFingerStates.size() != 1)
	{
		// Consider primary and secondary to be pressed only when exactly one finger is pressed,
		// to avoid UI elements and console text selection being activated while scrolling.
		State.m_PrimaryPressed = false;
		State.m_SecondaryPressed = false;
	}
	else if(!WasAnyPressed)
	{
		State.m_PrimaryPressed = true;
		State.m_SecondaryActivationTime = Client()->GlobalTime();
		State.m_SecondaryActivationDelta = vec2(0.0f, 0.0f);
	}
	else if(State.m_PrimaryPressed)
	{
		// Activate secondary by pressing and holding roughly on the same position for some time.
		const float SecondaryActivationDelay = 0.5f;
		const float SecondaryActivationMaxDistance = 0.001f;
		State.m_SecondaryActivationDelta += State.m_PrimaryDelta;
		if(Client()->GlobalTime() - State.m_SecondaryActivationTime >= SecondaryActivationDelay &&
			length(State.m_SecondaryActivationDelta) <= SecondaryActivationMaxDistance)
		{
			State.m_PrimaryPressed = false;
			State.m_SecondaryPressedNext = true;
		}
	}

	// Handle two fingers being moved roughly in same direction as a scrolling gesture.
	if(vTouchFingerStates.size() == 2)
	{
		const vec2 Delta0 = vTouchFingerStates[0].m_Delta;
		const vec2 Delta1 = vTouchFingerStates[1].m_Delta;
		const float Similarity = dot(normalize(Delta0), normalize(Delta1));
		const float SimilarityThreshold = 0.8f; // How parallel the deltas have to be (1.0f being completely parallel)
		if(Similarity > SimilarityThreshold)
		{
			const float DirectionThreshold = 3.0f; // How much longer the delta of one axis has to be compared to other axis

			// Vertical scrolling (y-delta must be larger than x-delta)
			if(absolute(Delta0.y) > DirectionThreshold * absolute(Delta0.x) &&
				absolute(Delta1.y) > DirectionThreshold * absolute(Delta1.x) &&
				Delta0.y * Delta1.y > 0.0f) // Same y direction required
			{
				// Accumulate average delta of the two fingers
				State.m_ScrollAmount.y += (Delta0.y + Delta1.y) / 2.0f;
			}
			else if(absolute(Delta0.x) > DirectionThreshold * absolute(Delta0.y) && // Horizontal scrolling (x-delta must be larger than y-delta)
				absolute(Delta1.x) > DirectionThreshold * absolute(Delta1.y) &&
				Delta0.x * Delta1.x > 0.0f) // Same x direction required
			{
				// Accumulate average delta of the two fingers
				State.m_ScrollAmount.x += (Delta0.x + Delta1.x) / 2.0f;
			}
		}
	}
	else
	{
		// Scrolling gesture should start from zero again if released.
		State.m_ScrollAmount = vec2(0.0f, 0.0f);
	}
}

bool CUi::ConsumeHotkey(EHotkey Hotkey)
{
	if(RenderOnly())
		return false;
	const bool Pressed = m_HotkeysPressed & Hotkey;
	m_HotkeysPressed &= ~Hotkey;
	return Pressed;
}

bool CUi::OnInput(const IInput::CEvent &Event)
{
	if(!Enabled())
		return false;

	if(Event.m_Key >= KEY_MOUSE_1 && Event.m_Key <= KEY_MOUSE_3)
	{
		const unsigned Button = 1u << (Event.m_Key - KEY_MOUSE_1);
		if((Event.m_Flags & IInput::FLAG_PRESS) && !(Event.m_Flags & IInput::FLAG_REPEAT))
		{
			m_LatchedMouseButtons |= Button;
			m_MouseEventButtons |= Button;
			m_PendingMousePresses |= Button & ~m_MouseButtonsBlockedUntilRelease;
		}
		else if(Event.m_Flags & IInput::FLAG_RELEASE)
		{
			m_MouseButtonsBlockedUntilRelease &= ~Button;
			m_LatchedMouseButtons &= ~Button;
			m_MouseEventButtons |= Button;
		}
	}

	CLineInput *pActiveInput = CLineInput::GetActiveInput();
	if(pActiveInput && pActiveInput->ProcessInput(Event))
		return true;

	if(Event.m_Flags & IInput::FLAG_PRESS)
	{
		unsigned LastHotkeysPressed = m_HotkeysPressed;
		if(Event.m_Key == KEY_RETURN || Event.m_Key == KEY_KP_ENTER)
			m_HotkeysPressed |= HOTKEY_ENTER;
		else if(Event.m_Key == KEY_ESCAPE)
			m_HotkeysPressed |= HOTKEY_ESCAPE;
		else if(Event.m_Key == KEY_TAB && !Input()->AltIsPressed())
			m_HotkeysPressed |= HOTKEY_TAB;
		else if(Event.m_Key == KEY_DELETE)
			m_HotkeysPressed |= HOTKEY_DELETE;
		else if(Event.m_Key == KEY_UP)
			m_HotkeysPressed |= HOTKEY_UP;
		else if(Event.m_Key == KEY_DOWN)
			m_HotkeysPressed |= HOTKEY_DOWN;
		else if(Event.m_Key == KEY_LEFT)
			m_HotkeysPressed |= HOTKEY_LEFT;
		else if(Event.m_Key == KEY_RIGHT)
			m_HotkeysPressed |= HOTKEY_RIGHT;
		else if(Event.m_Key == KEY_MOUSE_WHEEL_UP)
			m_HotkeysPressed |= HOTKEY_SCROLL_UP;
		else if(Event.m_Key == KEY_MOUSE_WHEEL_DOWN)
			m_HotkeysPressed |= HOTKEY_SCROLL_DOWN;
		else if(Event.m_Key == KEY_PAGEUP)
			m_HotkeysPressed |= HOTKEY_PAGE_UP;
		else if(Event.m_Key == KEY_PAGEDOWN)
			m_HotkeysPressed |= HOTKEY_PAGE_DOWN;
		else if(Event.m_Key == KEY_HOME)
			m_HotkeysPressed |= HOTKEY_HOME;
		else if(Event.m_Key == KEY_END)
			m_HotkeysPressed |= HOTKEY_END;
		return LastHotkeysPressed != m_HotkeysPressed;
	}
	return false;
}

float CUi::ButtonColorMul(const void *pId)
{
	if(CheckActiveItem(pId))
		return ButtonColorMulActive();
	else if(HotItem() == pId)
		return ButtonColorMulHot();
	return ButtonColorMulDefault();
}

const CUIRect *CUi::Screen()
{
	UpdateQmUiFormFactor();
	m_Screen.h = QmUiVirtualScreenHeight(g_Config.m_QmUiScale);
	m_Screen.w = Graphics()->ScreenAspect() * m_Screen.h;
	return &m_Screen;
}

void CUi::MapScreen()
{
	const CUIRect *pScreen = Screen();
	Graphics()->MapScreen(pScreen->x, pScreen->y, pScreen->w, pScreen->h);
}

float CUi::PixelSize()
{
	return Screen()->w / Graphics()->ScreenWidth();
}

void CUi::BeginRenderOnly()
{
	if(m_RenderOnlyDepth == 0)
	{
		CUIRect RenderOnlyClip = IsClipped() ? *ClipArea() : *Screen();
		// 锚定在现有裁剪区右下角，确保后续嵌套裁剪不会产生负宽高。
		RenderOnlyClip.x += RenderOnlyClip.w;
		RenderOnlyClip.y += RenderOnlyClip.h;
		RenderOnlyClip.w = 0.0f;
		RenderOnlyClip.h = 0.0f;
		ClipEnable(&RenderOnlyClip);
	}
	// 裁剪准备失败时尚未进入测量，构造失败的RAII对象无需恢复深度。
	++m_RenderOnlyDepth;
}

void CUi::EndRenderOnly()
{
	dbg_assert(m_RenderOnlyDepth > 0, "render-only UI scope underflow");
	if(--m_RenderOnlyDepth == 0)
		ClipDisable();
}

void CUi::ClipEnable(const CUIRect *pRect)
{
	FlushQuadBatch();
	if(IsClipped())
	{
		const CUIRect *pOldRect = ClipArea();
		m_vClips.push_back(pRect->Intersection(*pOldRect));
	}
	else
	{
		m_vClips.push_back(*pRect);
	}
	UpdateClipping();
}

void CUi::ClipDisable()
{
	FlushQuadBatch();
	dbg_assert(IsClipped(), "no clip region");
	m_vClips.pop_back();
	UpdateClipping();
}

void CUi::ResetClipState()
{
	while(IsClipped())
		ClipDisable();
	Graphics()->ClipDisable();
}

const CUIRect *CUi::ClipArea() const
{
	dbg_assert(IsClipped(), "no clip region");
	return &m_vClips.back();
}

const CUIRect *CUi::OutermostClipArea() const
{
	dbg_assert(IsClipped(), "no clip region");
	return &m_vClips.front();
}

void CUi::UpdateClipping()
{
	if(IsClipped())
	{
		const CUIRect *pRect = ClipArea();
		const float XScale = Graphics()->ScreenWidth() / Screen()->w;
		const float YScale = Graphics()->ScreenHeight() / Screen()->h;

		const float ScaledX = pRect->x * XScale;
		const float ScaledY = pRect->y * YScale;
		const float RoundX = std::round(ScaledX);
		const float RoundY = std::round(ScaledY);
		Graphics()->ClipEnable(RoundX, RoundY, std::round(pRect->w * XScale + (ScaledX - RoundX)), std::round(pRect->h * YScale + (ScaledY - RoundY)));
	}
	else
	{
		Graphics()->ClipDisable();
	}
}

void CUi::RegisterPassiveHotItem(const void *pId, const CUIRect *pRect)
{
	if(MouseHovered(pRect))
		SetHotItem(pId);
}

int CUi::QuadBatchRectContainer(float Width, float Height, float Rounding, int Corners) const
{
	if(!UiBatchableRectHasPositiveSize(Width, Height))
		return -1;

	for(const SQuadBatchRectContainer &Container : m_vQuadBatchRectContainers)
	{
		if(Container.m_Width == Width && Container.m_Height == Height && Container.m_Rounding == Rounding && Container.m_Corners == Corners)
			return Container.m_QuadContainerIndex;
	}

	SQuadBatchRectContainer &Container = m_vQuadBatchRectContainers.emplace_back();
	Container.m_Width = Width;
	Container.m_Height = Height;
	Container.m_Rounding = Rounding;
	Container.m_Corners = Corners;
	Container.m_QuadContainerIndex = Graphics()->CreateRectQuadContainer(-Width / 2.0f, -Height / 2.0f, Width, Height, Rounding, Corners);
	return Container.m_QuadContainerIndex;
}

void CUi::RenderQuadContainerBatchable(int QuadContainerIndex, float X, float Y, const ColorRGBA &Color) const
{
	const SUiQuadBatchSubmissionPlan Plan = UiPlanQuadBatchSubmission(IsQuadBatchActive(), m_QuadBatchContainerIndex, m_QuadBatchColor, QuadContainerIndex, Color);
	if(Plan.m_LeavesBatchUntouched)
		return;

	if(Plan.m_RenderImmediately)
	{
		Graphics()->TextureClear();
		Graphics()->SetColor(Color);
		Graphics()->RenderQuadContainerEx(QuadContainerIndex, 0, -1, X, Y);
		Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
		return;
	}

	if(Plan.m_FlushBeforeQueue)
		FlushQuadBatch();

	if(Plan.m_QueueSprite)
	{
		m_QuadBatchContainerIndex = QuadContainerIndex;
		m_QuadBatchColor = Color;
		IGraphics::SRenderSpriteInfo &Info = m_vQuadBatchSprites.emplace_back();
		Info.m_Pos = vec2(X, Y);
		Info.m_Scale = 1.0f;
		Info.m_Rotation = 0.0f;
	}
}

void CUi::BeginQuadBatch() const
{
	++m_QuadBatchDepth;
}

void CUi::FlushQuadBatch() const
{
	if(!UiQuadBatchHasPendingSubmission(m_QuadBatchContainerIndex, m_vQuadBatchSprites.size()))
		return;

	Graphics()->TextureClear();
	Graphics()->SetColor(m_QuadBatchColor);
	for(const IGraphics::SRenderSpriteInfo &Info : m_vQuadBatchSprites)
		Graphics()->RenderQuadContainerEx(m_QuadBatchContainerIndex, 0, -1, Info.m_Pos.x, Info.m_Pos.y);
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
	m_vQuadBatchSprites.clear();
	m_QuadBatchContainerIndex = -1;
}

void CUi::EndQuadBatch() const
{
	if(m_QuadBatchDepth <= 0)
		return;

	--m_QuadBatchDepth;
	if(m_QuadBatchDepth == 0)
		FlushQuadBatch();
}

void CUi::RenderBatchableRect(const CUIRect *pRect, ColorRGBA Color, int Corners, float Rounding) const
{
	if(DrawingSuppressed())
		return;
	if(Color.a > 0.0f && Color.a < 1.0f && GaussianBlurScopeActive())
		const_cast<CUi *>(this)->RenderGaussianBlur(*pRect, GaussianBlurScopeAlpha(), Corners, Rounding);
	const int QuadContainerIndex = QuadBatchRectContainer(pRect->w, pRect->h, Rounding, Corners);
	RenderQuadContainerBatchable(QuadContainerIndex, pRect->x + pRect->w / 2.0f, pRect->y + pRect->h / 2.0f, Color);
}

int CUi::DoButtonLogic(const void *pId, int Checked, const CUIRect *pRect, const unsigned Flags)
{
	if(RenderOnly())
		return 0;
	// 过渡趟内命中不在动画中的临时矩形上结算：本控件若还留着按下状态，
	// 直接释放，不能等过渡结束后在目标位置补发一次点击。
	if(PointerInputSuppressed())
	{
		if(m_pActiveItem == pId)
		{
			SetActiveItem(nullptr);
			m_ActiveButtonLogicButton = -1;
		}
		return 0;
	}
	// 同一帧内只允许一个按钮激活。触摸按下后页面立刻切换时（例如游戏内点「设置」
	// 打开设置页），原位置下方的另一个按钮会在同一帧读到同一次按下/抬起，
	// 造成「点设置却退出游戏」这类双重点击。
	if(m_ButtonActivatedThisFrame)
		return 0;
	RestorePopupFocus(pId);

	int ReturnValue = 0;
	const bool Inside = MouseHovered(pRect);
	const bool UseCurrentHit = m_DirectTouchInput || (Flags & BUTTONFLAG_CURRENT_HIT) != 0;
	const bool AllowCurrentPress = UseCurrentHit || (PreLayoutInput() && !IsPopupOpen());
	const int CurrentPress = AllowCurrentPress ? QmButtonCurrentPress(QmResolvePointerButtons(m_MouseButtons, m_LastMouseButtons, UnderlyingPointerInputBlocked()), Flags, Inside) : -1;
	// 预布局及显式启用的下拉触发器按当前矩形接管新按下；释放仍由原状态机处理。
	// MouseHovered 和按钮状态共同保留裁剪与弹层输入屏蔽。
	if(CurrentPress >= 0)
	{
		// 新按下意味着旧控件不应继续占用 ActiveItem。被裁剪的卡片可能
		// 没有机会在上一帧处理释放，此处同时释放陈旧状态和文本输入焦点。
		if(m_pActiveItem != nullptr || m_pLastActiveItem != nullptr)
		{
			CLineInput *pActiveInput = CLineInput::GetActiveInput();
			if(pActiveInput == nullptr || pActiveInput->GetClearButtonId() != pId)
			{
				if(pActiveInput != nullptr)
					pActiveInput->Deactivate();
				m_pLastActiveItem = nullptr;
			}
			SetActiveItem(nullptr);
		}
		m_pHotItem = pId;
		m_pBecomingHotItem = pId;
	}

	if(CheckActiveItem(pId))
	{
		dbg_assert(m_ActiveButtonLogicButton >= 0, "m_ActiveButtonLogicButton invalid");
		if(!MouseButton(m_ActiveButtonLogicButton))
		{
			if(Inside && Checked >= 0)
			{
				ReturnValue = 1 + m_ActiveButtonLogicButton;
				m_ButtonActivatedThisFrame = true;
			}
			SetActiveItem(nullptr);
			m_ActiveButtonLogicButton = -1;
		}
	}

	// 触摸没有 hover：第一次按下的位置就是当前指针位置，不能再依赖上一帧的
	// HotItem（否则第一次只点亮、第二次才激活）。鼠标仍走原来的 HotItem 路径，
	// 避免多控件重叠时按下未悬停的控件。
	// 无输入后端的宿主（离屏测量、无输入的测试镜像）没有触摸状态可言，
	// 与 m_TouchState 的判定保持同一口径：拿不到输入接口就不算触摸活跃。
	const bool TouchInputActive = Input() != nullptr && !Input()->TouchFingerStates().empty();
	bool NoRelevantButtonsPressed = true;
	for(int Button = 0; Button < 3; ++Button)
	{
		if((Flags & (BUTTONFLAG_LEFT << Button)) && MouseButton(Button))
		{
			NoRelevantButtonsPressed = false;
			if(UseCurrentHit ? CurrentPress == Button : (TouchInputActive ? Inside : HotItem() == pId))
			{
				SetActiveItem(pId);
				if(CLineInput *pActiveInput = CLineInput::GetActiveInput(); pActiveInput != nullptr && pActiveInput->GetClearButtonId() == pId)
					m_pLastActiveItem = pActiveInput;
				m_ActiveButtonLogicButton = Button;
			}
		}
	}

	if(Inside && NoRelevantButtonsPressed)
		SetHotItem(pId);

	if(ReturnValue != 0)
		SetKeyboardFocus(pId);
	return ReturnValue;
}

int CUi::DoDraggableButtonLogic(const void *pId, int Checked, const CUIRect *pRect, bool *pClicked, bool *pAbrupted)
{
	if(RenderOnly())
	{
		if(pClicked != nullptr)
			*pClicked = false;
		if(pAbrupted != nullptr)
			*pAbrupted = false;
		return 0;
	}

	// logic
	int ReturnValue = 0;
	const bool Inside = MouseHovered(pRect);

	if(pClicked != nullptr)
		*pClicked = false;
	if(pAbrupted != nullptr)
		*pAbrupted = false;

	CaptureTouchDrag(pId, pRect);
	if(CheckActiveItem(pId))
	{
		dbg_assert(m_ActiveDraggableButtonLogicButton >= 0, "m_ActiveDraggableButtonLogicButton invalid");
		if(m_ActiveDraggableButtonLogicButton == 0)
		{
			if(Checked >= 0)
				ReturnValue = 1 + m_ActiveDraggableButtonLogicButton;
			if(!MouseButton(m_ActiveDraggableButtonLogicButton))
			{
				if(pClicked != nullptr)
					*pClicked = true;
				SetActiveItem(nullptr);
				m_ActiveDraggableButtonLogicButton = -1;
			}
			if(MouseButton(1))
			{
				if(pAbrupted != nullptr)
					*pAbrupted = true;
				SetActiveItem(nullptr);
				m_ActiveDraggableButtonLogicButton = -1;
			}
		}
		else if(!MouseButton(m_ActiveDraggableButtonLogicButton))
		{
			if(Inside && Checked >= 0)
				ReturnValue = 1 + m_ActiveDraggableButtonLogicButton;
			if(pClicked != nullptr)
				*pClicked = true;
			SetActiveItem(nullptr);
			m_ActiveDraggableButtonLogicButton = -1;
		}
	}
	// 直接触控没有 hover：第一下按在控件上就要能开始拖动，不依赖上一帧的 HotItem。
	else if(HotItem() == pId || (m_DirectTouchInput && Inside && MouseButtonClicked(0)))
	{
		for(int i = 0; i < 3; ++i)
		{
			if(MouseButton(i))
			{
				SetActiveItem(pId);
				m_ActiveDraggableButtonLogicButton = i;
			}
		}
	}

	if(Inside && !MouseButton(0) && !MouseButton(1) && !MouseButton(2))
		SetHotItem(pId);

	return ReturnValue;
}

bool CUi::DoDoubleClickLogic(const void *pId)
{
	if(RenderOnly())
		return false;

	return m_DoubleClickState.Click(pId, Client()->GlobalTime(), MousePos(), 32.0f * Screen()->h / Graphics()->ScreenHeight());
}

EEditState CUi::DoPickerLogic(const void *pId, const CUIRect *pRect, float *pX, float *pY)
{
	if(RenderOnly())
		return EEditState::NONE;

	const bool Inside = MouseHovered(pRect);
	CaptureTouchDrag(pId, pRect);
	if(Inside)
		SetHotItem(pId);

	if(!CheckActiveItem(pId))
	{
		if(Inside && MouseButtonClicked(0))
		{
			SetActiveItem(pId);
		}
		else
		{
			return EEditState::NONE;
		}
	}

	EEditState Res = EEditState::EDITING;
	if(!MouseButton(0))
	{
		SetActiveItem(nullptr);
		Res = EEditState::END;
	}
	else if(MouseButtonClicked(0))
		Res = EEditState::START;

	if(Input()->ShiftIsPressed())
		m_MouseSlow = true;

	if(pX)
		*pX = std::clamp(MouseX() - pRect->x, 0.0f, pRect->w);
	if(pY)
		*pY = std::clamp(MouseY() - pRect->y, 0.0f, pRect->h);

	return Res;
}

void CUi::DoSmoothScrollLogic(float *pScrollOffset, float *pScrollOffsetChange, float ViewPortSize, float TotalSize, bool SmoothClamp, float ScrollSpeed) const
{
	// reset scrolling if it's not necessary anymore
	if(TotalSize < ViewPortSize)
	{
		*pScrollOffsetChange = -*pScrollOffset;
	}

	// instant scrolling if distance too long
	if(absolute(*pScrollOffsetChange) > 2.0f * ViewPortSize)
	{
		*pScrollOffset += *pScrollOffsetChange;
		*pScrollOffsetChange = 0.0f;
	}

	// smooth scrolling
	if(*pScrollOffsetChange)
	{
		const float Delta = *pScrollOffsetChange * std::clamp(QmUiRenderDeltaSeconds(Client()->RenderFrameTime()) * ScrollSpeed, 0.0f, 1.0f);
		*pScrollOffset += Delta;
		*pScrollOffsetChange -= Delta;
	}

	// clamp to first item
	if(*pScrollOffset < 0.0f)
	{
		if(SmoothClamp && *pScrollOffset < -0.1f)
		{
			*pScrollOffsetChange = -*pScrollOffset;
		}
		else
		{
			*pScrollOffset = 0.0f;
			*pScrollOffsetChange = 0.0f;
		}
	}

	// clamp to last item
	if(TotalSize > ViewPortSize && *pScrollOffset > TotalSize - ViewPortSize)
	{
		if(SmoothClamp && *pScrollOffset - (TotalSize - ViewPortSize) > 0.1f)
		{
			*pScrollOffsetChange = (TotalSize - ViewPortSize) - *pScrollOffset;
		}
		else
		{
			*pScrollOffset = TotalSize - ViewPortSize;
			*pScrollOffsetChange = 0.0f;
		}
	}
}

// NOLINTNEXTLINE(misc-use-internal-linkage)
struct SCursorAndBoundingBox
{
	vec2 m_TextSize;
	float m_BiggestCharacterHeight;
	int m_LineCount;
};

static SCursorAndBoundingBox CalcFontSizeCursorHeightAndBoundingBox(ITextRender *pTextRender, const char *pText, int Flags, float &Size, float MaxWidth, const SLabelProperties &LabelProps)
{
	const float MaxTextWidth = LabelProps.m_MaxWidth != -1.0f ? LabelProps.m_MaxWidth : MaxWidth;
	const int FlagsWithoutStop = Flags & ~(TEXTFLAG_STOP_AT_END | TEXTFLAG_ELLIPSIS_AT_END);
	const float MaxTextWidthWithoutStop = Flags == FlagsWithoutStop ? LabelProps.m_MaxWidth : -1.0f;

	float TextBoundingHeight = 0.0f;
	float TextHeight = 0.0f;
	int LineCount = 0;
	STextSizeProperties TextSizeProps{};
	TextSizeProps.m_pHeight = &TextHeight;
	TextSizeProps.m_pMaxCharacterHeightInLine = &TextBoundingHeight;
	TextSizeProps.m_pLineCount = &LineCount;

	const float Minimum = maximum(0.0f, LabelProps.m_MinimumFontSize);
	Size = maximum(Size, Minimum);
	const float StartSize = Size;

	// 一次测量：宽度按候选字号算，同时把高度 / 行高 / 行数出参刷新到最新一档。
	// 测量次数就是这个函数的全部成本，所以绝大多数标签只走下面第一次调用。
	// 只有真正落在下限时才放开 STOP/ELLIPSIS（判据换成含省略号的真实宽度）；
	// 二分中间档必须和起点用同一套 flags，否则宽度不再随字号单调。
	auto Measure = [&](const float Candidate, const bool AtMinimum) {
		Size = Candidate;
		if((AtMinimum || !LabelProps.m_EnableWidthCheck) && Flags != FlagsWithoutStop)
			return pTextRender->TextWidth(Candidate, pText, -1, LabelProps.m_MaxWidth, Flags, TextSizeProps);
		return pTextRender->TextWidth(Candidate, pText, -1, MaxTextWidthWithoutStop, FlagsWithoutStop, TextSizeProps);
	};

	float TextWidth = Measure(StartSize, StartSize <= Minimum + 0.0001f);
	// 起始字号已经贴着下限（例如「不缩字号」的元数据行）时没有可行区间，
	// 直接交给截断/省略号，省掉一次无意义的下限测量。
	if(LabelProps.m_EnableWidthCheck && StartSize > Minimum + 0.0001f && TextWidth > MaxTextWidth + 0.001f)
	{
		// 需要缩字号。先探下限：连最下一档也放不下时没有可行解，
		// 再逐档递减只是白花测量，直接交给调用方的截断 / 省略号。
		const float MinimumWidth = Measure(Minimum, true);
		if(MinimumWidth > MaxTextWidth + 0.001f)
		{
			TextWidth = MinimumWidth;
		}
		else
		{
			// 可行区间 [Minimum, StartSize] 上二分夹逼。档位只当精度用：
			// 步进 0.5 时字号可以落在半档上，视觉上是连续缩放而不是一格一格跳；
			// 步进 1 时最后量化回整数档，与历史行为逐值相同。
			Size = ResolveFittedFontSize(StartSize, Minimum, MaxTextWidth, LabelProps.m_FontSizeStep, [&](const float Candidate) {
				return Measure(Candidate, false);
			});
			TextWidth = Measure(Size, Size <= Minimum + 0.0001f);
		}
	}

	// 测量用的 TextWidth 不带行距，多行标签按调用方的行距补齐总高，
	// 否则 MC/MR 对齐会按更矮的盒子居中。
	if(LineCount > 1 && LabelProps.m_LineSpacing > 0.0f)
		TextHeight += (LineCount - 1) * LabelProps.m_LineSpacing;
	SCursorAndBoundingBox Res{};
	Res.m_TextSize = vec2(TextWidth, TextHeight);
	Res.m_BiggestCharacterHeight = TextBoundingHeight;
	Res.m_LineCount = LineCount;
	return Res;
}

static int GetFlagsForLabelProperties(const SLabelProperties &LabelProps, const CTextCursor *pReadCursor)
{
	if(pReadCursor != nullptr)
		return pReadCursor->m_Flags & ~TEXTFLAG_RENDER;

	int Flags = 0;
	Flags |= LabelProps.m_DisallowNewline ? TEXTFLAG_DISALLOW_NEWLINE : 0;
	Flags |= LabelProps.m_StopAtEnd ? TEXTFLAG_STOP_AT_END : 0;
	Flags |= LabelProps.m_EllipsisAtEnd ? TEXTFLAG_ELLIPSIS_AT_END : 0;
	return Flags;
}

int CUi::GetLabelFlagsForProperties(const SLabelProperties &LabelProps, const CTextCursor *pReadCursor) const
{
	return GetFlagsForLabelProperties(LabelProps, pReadCursor);
}

vec2 CUi::CalcAlignedCursorPos(const CUIRect *pRect, vec2 TextSize, int Align, const float *pBiggestCharHeight)
{
	vec2 Cursor(pRect->x, pRect->y);

	const int HorizontalAlign = Align & TEXTALIGN_MASK_HORIZONTAL;
	if(HorizontalAlign == TEXTALIGN_CENTER)
	{
		Cursor.x += (pRect->w - TextSize.x) / 2.0f;
	}
	else if(HorizontalAlign == TEXTALIGN_RIGHT)
	{
		Cursor.x += pRect->w - TextSize.x;
	}

	const int VerticalAlign = Align & TEXTALIGN_MASK_VERTICAL;
	if(VerticalAlign == TEXTALIGN_MIDDLE)
	{
		Cursor.y += pBiggestCharHeight != nullptr ? ((pRect->h - *pBiggestCharHeight) / 2.0f - (TextSize.y - *pBiggestCharHeight)) : (pRect->h - TextSize.y) / 2.0f;
	}
	else if(VerticalAlign == TEXTALIGN_BOTTOM)
	{
		Cursor.y += pRect->h - TextSize.y;
	}

	return Cursor;
}

bool CUi::DrawCachedQmIconLabel(const CUIRect &Rect, const char *pText, float Size, int Align, int Count) const
{
	if(Count <= 0 || !std::isfinite(Size) || Size <= 0.0f)
		return false;
	float X0, Y0, X1, Y1;
	Graphics()->GetScreen(&X0, &Y0, &X1, &Y1);
	const float PixelScale = Y1 > Y0 ? Graphics()->ScreenHeight() / (Y1 - Y0) : 1.0f;
	const float PixelScaleX = X1 > X0 ? Graphics()->ScreenWidth() / (X1 - X0) : 1.0f;
	const int Weight = NormalizeQmIconWeight(g_Config.m_QmUiIconWeight);
	const EFontPreset Preset = TextRender()->GetFontPreset();
	const unsigned Flags = TextRender()->GetRenderFlags() & ~TEXT_RENDER_FLAG_ONE_TIME_USE;
	SQmCachedIconLabel *pLabel = nullptr;
	for(auto &Label : m_vQmCachedIconLabels)
	{
		if(Label.m_FontSize == Size && Label.m_PixelScale == PixelScale && Label.m_PixelScaleX == PixelScaleX && Label.m_Weight == Weight && Label.m_Preset == Preset && Label.m_Flags == Flags && Label.m_Text == pText)
		{
			pLabel = &Label;
			break;
		}
	}
	if(pLabel == nullptr)
	{
		// 动画连续字号不能让容器无限增长；淘汰时先归还对应 GPU 资源。
		if(m_vQmCachedIconLabels.size() >= 256)
		{
			TextRender()->DeleteTextContainer(m_vQmCachedIconLabels.front().m_Container);
			m_vQmCachedIconLabels.erase(m_vQmCachedIconLabels.begin());
		}
		m_vQmCachedIconLabels.push_back({pText, Size, PixelScale, PixelScaleX, Weight, Preset, Flags, {}, {}, 0.0f});
		pLabel = &m_vQmCachedIconLabels.back();
	}
	if(!pLabel->m_Container.Valid())
	{
		CTextCursor Cursor;
		Cursor.m_FontSize = Size;
		const ColorRGBA PreviousColor = TextRender()->GetTextColor();
		const ColorRGBA PreviousOutline = TextRender()->GetTextOutlineColor();
		const unsigned PreviousFlags = TextRender()->GetRenderFlags();
		TextRender()->TextColor(ColorRGBA(1, 1, 1, 1));
		TextRender()->TextOutlineColor(ColorRGBA(1, 1, 1, 1));
		TextRender()->SetRenderFlags(Flags);
		try
		{
			TextRender()->CreateTextContainer(pLabel->m_Container, &Cursor, pText);
		}
		catch(...)
		{
			// CreateTextContainer 也可能在自动上传阶段失败；失败身份不能留在缓存里。
			try
			{
				TextRender()->DeleteTextContainer(pLabel->m_Container);
			}
			catch(...)
			{
			}
			pLabel->m_Container = {};
			pLabel->m_Size = {};
			pLabel->m_BiggestCharacterHeight = 0.0f;
			TextRender()->SetRenderFlags(PreviousFlags);
			TextRender()->TextColor(PreviousColor);
			TextRender()->TextOutlineColor(PreviousOutline);
			throw;
		}
		TextRender()->SetRenderFlags(PreviousFlags);
		TextRender()->TextColor(PreviousColor);
		TextRender()->TextOutlineColor(PreviousOutline);
		pLabel->m_Size = vec2(Cursor.m_LongestLineWidth, Cursor.Height());
		pLabel->m_BiggestCharacterHeight = Cursor.m_MaxCharacterHeight;
	}
	if(!pLabel->m_Container.Valid())
		return false;
	const vec2 Pos = CalcAlignedCursorPos(&Rect, pLabel->m_Size, Align, &pLabel->m_BiggestCharacterHeight);
	const EQmIcon Icon = Count == 1 ? CQmIconRegistry::IconFromGlyph(pText) : EQmIcon::COUNT;
	// 连接质量图标的颜色由调用方按"档位/全局/自定义"三模式算好，经
	// TextRender 当前色传入；这里不能再套全局图标色，否则档位色与自定义色
	// 被覆盖（用户实测自定义不生效、弱档恒白）。
	const ColorRGBA Color = QmSignalIconFamily(Icon) ? TextRender()->GetTextColor() : ConfiguredQmUiIconColor(TextRender()->GetTextColor(), Icon);
	const CQmIconSemanticColorScope SemanticColorScope(QmUiIconHasSemanticColor(Icon));
	try
	{
		FlushQuadBatch();
		TextRender()->RenderTextContainer(pLabel->m_Container, Color, ConfiguredQmUiIconContrastColor(Color), Pos.x, Pos.y);
	}
	catch(...)
	{
		// 绘制中途失败时清掉缓存身份，避免下一帧复用只有半套 GPU 资源的容器。
		try
		{
			TextRender()->DeleteTextContainer(pLabel->m_Container);
		}
		catch(...)
		{
		}
		pLabel->m_Container = {};
		throw;
	}
	CQmIconDrawDiagnostics::Record(Count);
	return true;
}

const char *CUi::PrepareCardLabel(const CUIRect *pRect, const char *pText, bool Render, bool AllowHintSplit) const
{
	return m_TooltipsInitialized && m_CardLabelHintsEnabled && TextRender()->GetFontPreset() != EFontPreset::ICON_FONT ?
		       m_Tooltips.PrepareCardLabel(pRect, pText, Render && !RenderOnly(), AllowHintSplit) :
		       pText;
}

void CUi::DoText(float X, float Y, float Size, const char *pText, float LineWidth) const
{
	if(DrawingSuppressed())
		return;
	FlushQuadBatch();
	TextRender()->Text(X, Y, Size, pText, LineWidth);
}

CLabelResult CUi::DoLabel(const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &LabelProps) const
{
	if(PreLayoutInput())
		return {};
	// 括号拆分提示会改写实际绘制的标签，提示气泡仍要展示调用方传入的完整文本。
	const char *pFullText = pText;
	pText = PrepareCardLabel(pRect, pText);
	const SQmIconLabelGlyphs Icons = QmIconLabelGlyphs(TextRender()->GetFontPreset(), pText);
	const CQmIconLabelFontScope FontScope(*TextRender(), Icons);
	if(!DrawingSuppressed() && Icons.m_Count > 0 && pRect->w >= Size * Icons.m_Count && pRect->h >= Size && LabelProps.m_vColorSplits.empty() && LabelProps.m_MaxWidth < 0 && DrawCachedQmIconLabel(*pRect, pText, Size, Align, Icons.m_Count))
		return CLabelResult{};

	const int Flags = GetFlagsForLabelProperties(LabelProps, nullptr) & (MeasurementOnly() ? ~TEXTFLAG_RENDER : ~0);
	const SCursorAndBoundingBox TextBounds = CalcFontSizeCursorHeightAndBoundingBox(TextRender(), pText, Flags, Size, pRect->w, LabelProps);
	const vec2 CursorPos = CalcAlignedCursorPos(pRect, TextBounds.m_TextSize, Align, TextBounds.m_LineCount == 1 ? &TextBounds.m_BiggestCharacterHeight : nullptr);

	CTextCursor Cursor;
	Cursor.SetPosition(CursorPos);
	Cursor.m_FontSize = Size;
	Cursor.m_Flags |= Flags;
	if(MeasurementOnly())
		Cursor.m_Flags &= ~TEXTFLAG_RENDER;
	Cursor.m_vColorSplits = LabelProps.m_vColorSplits;
	Cursor.m_LineWidth = (float)LabelProps.m_MaxWidth;
	Cursor.m_LineSpacing = LabelProps.m_LineSpacing;
	FlushQuadBatch();
	if(Icons.m_Count > 0 && !MeasurementOnly())
	{
		const EQmIcon Icon = Icons.m_Count == 1 ? Icons.m_aIcons[0] : EQmIcon::COUNT;
		// 信号家族颜色由调用方决定（经 TextRender 当前色），不叠加全局图标色。
		const ColorRGBA IconColor = QmSignalIconFamily(Icon) ? TextRender()->GetTextColor() : ConfiguredQmUiIconColor(TextRender()->GetTextColor(), Icon);
		const CQmIconSemanticColorScope SemanticColorScope(QmUiIconHasSemanticColor(Icon));
		QmRenderImmediateFontIcon(*TextRender(), &Cursor, pText, -1, IconColor, ConfiguredQmUiIconContrastColor(IconColor));
		CQmIconDrawDiagnostics::Record(Icons.m_Count);
	}
	else
		TextRender()->TextEx(&Cursor, pText, -1);
	if(Cursor.m_Truncated && LabelProps.m_pTooltipId != nullptr && !DrawingSuppressed())
		DoButtonTooltip(LabelProps.m_pTooltipId, pRect, LabelProps.m_pTooltipText != nullptr ? LabelProps.m_pTooltipText : pFullText);
	return CLabelResult{.m_Truncated = Cursor.m_Truncated};
}

void CUi::DoLabel(CUIElement::SUIElementRect &RectEl, const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &LabelProps, int StrLen, const CTextCursor *pReadCursor) const
{
	if(StrLen < 0 && pReadCursor == nullptr)
		pText = PrepareCardLabel(pRect, pText);
	const auto Icons = pReadCursor == nullptr ? QmIconLabelGlyphs(TextRender()->GetFontPreset(), pText, StrLen) : SQmIconLabelGlyphs{};
	const CQmIconLabelFontScope FontScope(*TextRender(), Icons);
	RectEl.m_aQmIcons = Icons.m_aIcons;
	RectEl.m_NumQmIcons = Icons.m_Count;
	RectEl.m_TextLayout = TextRender()->GetTextContainerLayout();
	// 缓存比较请求字号；排版时为窄行缩小的实际字号保存在光标里。
	RectEl.m_FontSize = Size;
	const int Flags = GetFlagsForLabelProperties(LabelProps, pReadCursor);
	const SCursorAndBoundingBox TextBounds = CalcFontSizeCursorHeightAndBoundingBox(TextRender(), pText, Flags, Size, pRect->w, LabelProps);

	CTextCursor Cursor;
	if(pReadCursor)
	{
		Cursor = *pReadCursor;
	}
	else
	{
		const float *pBiggestCharHeight = TextBounds.m_LineCount == 1 ? &TextBounds.m_BiggestCharacterHeight : nullptr;
		Cursor.SetPosition(CalcAlignedCursorPos(pRect, TextBounds.m_TextSize, Align, pBiggestCharHeight));
		Cursor.m_FontSize = Size;
		Cursor.m_Flags |= Flags;
	}
	Cursor.m_LineWidth = LabelProps.m_MaxWidth;
	// 与立即路径同源：行距也是本次标签的排版参数，缓存容器重建时一并生效。
	Cursor.m_LineSpacing = LabelProps.m_LineSpacing;
	// 与立即路径同源：色段是本次标签的权威着色。读光标自带的色段属于上一段
	// 布局的残留，套用到本段会整体错位，所以这里总是按本次调用重新指定。
	Cursor.m_vColorSplits = LabelProps.m_vColorSplits;

	RectEl.m_TextAlign = Align;
	RectEl.m_LabelMaxWidth = LabelProps.m_MaxWidth;
	RectEl.m_LabelFlags = Flags;
	RectEl.m_LineCount = TextBounds.m_LineCount;
	RectEl.m_BiggestCharacterHeight = TextBounds.m_BiggestCharacterHeight;
	RectEl.m_TextColor = TextRender()->GetTextColor();
	RectEl.m_TextOutlineColor = TextRender()->GetTextOutlineColor();
	// 有逐字色段的标签把颜色烘进容器顶点：未被色段覆盖的字符沿用调用方当前
	// 文字颜色（与立即路径 TextEx 一致），绘制时底色回到白色，不再「白底 + 乘色」。
	// 没有色段时保持旧模型：容器烘默认白底，绘制时乘 m_TextColor 即可换色。
	RectEl.m_TextColorBaked = !LabelProps.m_vColorSplits.empty();
	const CUiScopedTextRenderState TextState(*TextRender());
	TextRender()->SetRenderFlags(RectEl.m_TextLayout.m_RenderFlags);
	if(!RectEl.m_TextColorBaked)
		TextRender()->TextColor(TextRender()->DefaultTextColor());
	TextRender()->CreateTextContainer(RectEl.m_UITextContainer, &Cursor, pText, StrLen);
	// 底色只在烘色时参与重建判定（色段没覆盖全文才有字符用它）。
	RectEl.m_TextColorBakedBase = RectEl.m_TextColorBaked ? RectEl.m_TextColor : ColorRGBA(-1, -1, -1, -1);
	RectEl.m_Cursor = Cursor;
}

void CUi::RenderLabelTextContainerAligned(const CUIElement::SUIElementRect &RectEl, const CUIRect *pRect, int Align) const
{
	if(DrawingSuppressed() || pRect == nullptr || !RectEl.m_UITextContainer.Valid())
		return;

	const float *pBiggestCharHeight = RectEl.m_LineCount == 1 ? &RectEl.m_BiggestCharacterHeight : nullptr;
	const vec2 CursorPos = CalcAlignedCursorPos(pRect, vec2(RectEl.m_Cursor.m_LongestLineWidth, RectEl.m_Cursor.Height()), Align, pBiggestCharHeight);
	FlushQuadBatch();
	// 没有逐字色段时颜色在绘制时解析，彩虹和即时切换无需重建缓存文本容器；
	// 烘了色段的容器颜色已固定在顶点里，改色走重建（见 DoLabelStreamed 的样式判定）。
	// 父层显隐系数（ControlAlphaScale）在此一并生效：列表行淡入、弹窗内容
	// 淡出等层级行为对 streamed 标签与裸 TextRender 文字一视同仁。
	const EQmIcon Icon = RectEl.m_NumQmIcons == 1 ? RectEl.m_aQmIcons[0] : EQmIcon::COUNT;
	// 底色取 TextContainerTint()：烘了逐字色段的容器已经自带调用方要的颜色，
	// 底色必须是白色，否则色段会被调用方颜色再乘一次（那就是本次修复前的
	// 「SetColor() 静默失效」）。
	// 图标预设色与表面对比色只在未烘色的容器上生效：烘色容器的顶点色已经由
	// 色段确定，再乘一次图标预设色就是双重染色。烘色 + 单图标时图标本体和普通
	// 文字一样由色段决定，描边继续用调用方描边色，不再另算图标对比色。
	const bool IconTintApplies = RectEl.m_NumQmIcons > 0 && !QmSignalIconFamily(Icon) && !RectEl.m_TextColorBaked;
	const ColorRGBA BaseTint = RectEl.TextContainerTint();
	// 信号家族颜色由调用方决定（RectEl.m_TextColor 即调用方算好的最终色），
	// 不叠加全局图标色；对比色也直接跟随，避免弱档琥珀被解析成黑描边。
	ColorRGBA Color = IconTintApplies ? ConfiguredQmUiIconColor(BaseTint, Icon) : BaseTint;
	// streamed 标签每次绘制前会缓存当前 TextRender 颜色，未烘色容器和描边已经
	// 包含 CUiScopedControlAlphaScale 的系数。只有烘色容器以白色为底色，需要
	// 在这里单独应用一次父层显隐；否则正文会二次淡出、描边会三次淡出。
	if(RectEl.m_TextColorBaked)
		Color = ScaleControlAlpha(Color);
	const CQmIconSemanticColorScope SemanticColorScope(QmUiIconHasSemanticColor(Icon));
	const ColorRGBA OutlineColor = IconTintApplies ? ConfiguredQmUiIconContrastColor(Color) : RectEl.m_TextOutlineColor;
	TextRender()->RenderTextContainer(RectEl.m_UITextContainer, Color, OutlineColor, CursorPos.x, CursorPos.y);
	CQmIconDrawDiagnostics::Record(RectEl.m_NumQmIcons);
}

bool CUi::LabelStreamedNeedsBuild(const CUIElement::SUIElementRect &RectEl, const CUIRect &Rect, const char *pText, float Size, int Align, const SLabelProperties &LabelProps, int StrLen, const CTextCursor *pReadCursor) const
{
	const int Flags = GetFlagsForLabelProperties(LabelProps, pReadCursor);
	const int ReadCursorGlyphCount = pReadCursor == nullptr ? -1 : pReadCursor->m_GlyphCount;
	auto Layout = TextRender()->GetTextContainerLayout();
	const auto Icons = pReadCursor == nullptr ? QmIconLabelGlyphs(Layout.m_FontPreset, pText, StrLen) : SQmIconLabelGlyphs{};
	Layout.m_FontPreset = Icons.FontPreset(Layout.m_FontPreset);
	if((!RectEl.m_UITextContainer.Valid() && pText[0] != '\0' && StrLen != 0) ||
		RectEl.m_Width != Rect.w || RectEl.m_Height != Rect.h ||
		RectEl.m_ReadCursorGlyphCount != ReadCursorGlyphCount || RectEl.m_TextLayout != Layout ||
		RectEl.m_NumQmIcons != Icons.m_Count || RectEl.m_aQmIcons != Icons.m_aIcons ||
		RectEl.m_FontSize != Size || RectEl.m_TextAlign != Align || RectEl.m_LabelMaxWidth != LabelProps.m_MaxWidth || RectEl.m_LabelFlags != Flags ||
		!RectEl.BakedColorMatches(LabelProps.m_vColorSplits, TextRender()->GetTextColor()))
		return true;

	if(StrLen < 0)
		return str_comp(RectEl.m_Text.c_str(), pText) != 0;
	return StrLen != (int)RectEl.m_Text.size() || str_comp_num(RectEl.m_Text.c_str(), pText, StrLen) != 0;
}

void CUi::DoLabelStreamed(CUIElement::SUIElementRect &RectEl, const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &LabelProps, int StrLen, const CTextCursor *pReadCursor, bool Render, bool *pTextContainerRecreated) const
{
	Render = Render && !DrawingSuppressed();
	// 分段流式绘制只把当前分段交给容器，提示气泡要用调用方传入的完整文本。
	const char *pFullText = pText;
	if(StrLen < 0 && pReadCursor == nullptr)
		pText = PrepareCardLabel(pRect, pText, Render);
	const bool NeedsRecreate = LabelStreamedNeedsBuild(RectEl, *pRect, pText, Size, Align, LabelProps, StrLen, pReadCursor);
	RectEl.m_TextColor = TextRender()->GetTextColor();
	RectEl.m_TextOutlineColor = TextRender()->GetTextOutlineColor();
	if(pTextContainerRecreated != nullptr)
		*pTextContainerRecreated = NeedsRecreate;
	RectEl.m_X = pRect->x;
	RectEl.m_Y = pRect->y;
	if(NeedsRecreate)
	{
		TextRender()->DeleteTextContainer(RectEl.m_UITextContainer);

		RectEl.m_Width = pRect->w;
		RectEl.m_Height = pRect->h;

		if(StrLen > 0)
			RectEl.m_Text = std::string(pText, StrLen);
		else if(StrLen < 0)
			RectEl.m_Text = pText;
		else
			RectEl.m_Text.clear();

		RectEl.m_ReadCursorGlyphCount = pReadCursor == nullptr ? -1 : pReadCursor->m_GlyphCount;

		CUIRect TmpRect;
		TmpRect.x = 0;
		TmpRect.y = 0;
		TmpRect.w = pRect->w;
		TmpRect.h = pRect->h;

		DoLabel(RectEl, &TmpRect, pText, Size, TEXTALIGN_TL, LabelProps, StrLen, pReadCursor);
		// 容器按左上角创建，缓存记录调用者的实际对齐，避免每帧重复重建。
		RectEl.m_TextAlign = Align;
	}

	if(Render && RectEl.m_UITextContainer.Valid())
	{
		RenderLabelTextContainerAligned(RectEl, pRect, Align);
		if(RectEl.m_Cursor.m_Truncated && LabelProps.m_pTooltipId != nullptr)
			DoButtonTooltip(LabelProps.m_pTooltipId, pRect, LabelProps.m_pTooltipText != nullptr ? LabelProps.m_pTooltipText : pFullText);
	}
}

CLabelResult CUi::DoLabel_AutoLineSize(const char *pText, float FontSize, int Align, CUIRect *pRect, float LineSize, const SLabelProperties &LabelProps) const
{
	CUIRect LabelRect;
	pRect->HSplitTop(LineSize, &LabelRect, pRect);

	return DoLabel(&LabelRect, pText, FontSize, Align);
}

bool CUi::DoEditBox(CLineInput *pLineInput, const CUIRect *pRect, float FontSize, int Corners, const std::vector<STextColorSplit> &vColorSplits, int Align)
{
	return DoEditBox(pLineInput, pRect, FontSize, Corners, vColorSplits, Align, {});
}

bool CUi::DoEditBox(CLineInput *pLineInput, const CUIRect *pRect, float FontSize, int Corners, const std::vector<STextColorSplit> &vColorSplits, int Align, const SEditBoxRenderOptions &RenderOptions)
{
	// 单行输入：回车不进入缓冲区（同一控件复用时关掉多行标记）。
	pLineInput->SetMultiline(false);
	DoConfigTooltip(pLineInput, RenderOptions.m_pHitRect != nullptr ? RenderOptions.m_pHitRect : pRect, pLineInput->GetString());
	CUiScopedSurfaceText SurfaceText(TextRender(), ResolveConfiguredInputSurface(), RenderOptions.m_DrawBackground);
	if(RenderOptions.m_TextAlpha < 0.999f)
	{
		const float Alpha = std::clamp(RenderOptions.m_TextAlpha, 0.0f, 1.0f);
		TextRender()->TextColor(TextRender()->GetTextColor().WithMultipliedAlpha(Alpha));
		// 描边比正文退得更快：换字淡出时黑色轮廓若和正文同速，会先糊成一层
		// 灰黑边，看起来像文字在变黑而不是变透明。与 CUiScopedControlAlphaScale
		// 的从属行退场保持同一条口径。
		TextRender()->TextOutlineColor(TextRender()->GetTextOutlineColor().WithMultipliedAlpha(Alpha * Alpha));
	}
	const float VSpacing = 2.0f;
	const float EditBoxRounding = ui_token::radius::BASE;
	const CUIRect *pHitRect = RenderOptions.m_pHitRect != nullptr ? RenderOptions.m_pHitRect : pRect;
	// 左右内边距归调用方：UiForms::InputField 传进来的已是 ShellRect 内退过
	// control::PadX 的内容框，这里再加一层就是双重留白。需要留白的调用点
	// （例如就地编辑标题）自己在外面缩一次矩形。
	CUIRect Textbox;
	pRect->VMargin(VSpacing, &Textbox);
	Textbox.y += RenderOptions.m_TextOffsetY;
	if(MeasurementOnly())
	{
		MeasureEditBoxText(TextRender(), pLineInput, FontSize);
		return false;
	}
	if(RenderOnly() || !RenderOptions.m_ProcessInput)
	{
		if(RenderOptions.m_DrawBackground)
			DrawRoundedSurface(this, *pRect, ResolveConfiguredInputSurface(), ColorRGBA(), EditBoxRounding, 0.0f, Corners);
		ClipEnable(pRect);
		Textbox.x -= pLineInput->IsEmpty() ? 0.0f : pLineInput->GetScrollOffset();
		pLineInput->Render(&Textbox, FontSize, Align, false, -1.0f, 0.0f, vColorSplits, PreLayoutInput() ? CLineInput::ERenderMode::GEOMETRY : CLineInput::ERenderMode::DRAW, RenderOptions.m_CenterVerticallyByInk);
		ClipDisable();
		return false;
	}

	UpdateEditBoxFocus(pLineInput, *pHitRect);
	const bool Inside = MouseHovered(pHitRect);
	bool Active = m_pLastActiveItem == pLineInput;
	const bool Changed = pLineInput->WasChanged();
	const bool CursorChanged = pLineInput->WasCursorChanged();
	// 只查看已路由的确认事件，保留给外层提交；IME 已消费的 Enter 不应从原始按键状态绕回来。
	const bool SubmitPressed = Active && RenderOptions.m_ReleaseFocusOnEnter && HotkeyPressed(HOTKEY_ENTER);
	const bool ClickedOutside = (MouseButtonClicked(0) || MouseButtonClicked(1)) && !Inside &&
				    !(RenderOptions.m_pKeepFocusRect && MouseHovered(RenderOptions.m_pKeepFocusRect));

	if(Inside && MouseButtonClicked(0) && pLineInput->IsActive() && (Input()->HasComposition() || Input()->GetCandidateCount()))
	{
		// 点击当帧取消组合，不依赖按住鼠标进入下一帧。
		Input()->StopTextInput();
		Input()->StartTextInput();
	}
	bool JustGotActive = false;
	if(CheckActiveItem(pLineInput))
	{
		if(!MouseButton(0))
		{
			SetActiveItem(nullptr);
		}
	}
	else if(QmEditBoxShouldStartActivation(Inside, MouseButtonClicked(0)))
	{
		if(!Active)
			JustGotActive = true;
		// 本帧按下已经命中输入框，后画的按钮不能用上一帧的悬停项抢走这次按下。
		m_pHotItem = pLineInput;
		SetActiveItem(pLineInput);
	}

	if(Inside && !MouseButton(0))
		SetHotItem(pLineInput);

	Active = m_pLastActiveItem == pLineInput;
	if(Active && (SubmitPressed || ClickedOutside))
	{
		ReleaseActiveTextInput(pLineInput);
		Active = false;
	}
	if(Enabled() && (Active || m_pLastActiveItem == pLineInput))
		TrackActiveTextInput(pLineInput);
	// 鼠标按下应立即激活；直接触控必须先确认这次手势不是列表滚动，等下一帧再激活。
	if(Enabled() && Active && !(JustGotActive && m_DirectTouchInput))
		pLineInput->Activate(EInputPriority::UI);
	else
		pLineInput->Deactivate();

	float ScrollOffset = pLineInput->GetScrollOffset();
	float ScrollOffsetChange = pLineInput->GetScrollOffsetChange();

	// Update mouse selection information
	CLineInput::SMouseSelection *pMouseSelection = pLineInput->GetMouseSelection();
	if(Inside)
	{
		if(!pMouseSelection->m_Selecting && MouseButtonClicked(0))
		{
			pMouseSelection->m_Selecting = true;
			pMouseSelection->m_PressMouse = MousePos();
			pMouseSelection->m_Offset.x = ScrollOffset;
		}
	}
	if(pMouseSelection->m_Selecting)
	{
		pMouseSelection->m_ReleaseMouse = MousePos();
		if(!MouseButton(0))
		{
			pMouseSelection->m_Selecting = false;
			if(Active)
			{
				Input()->EnsureScreenKeyboardShown();
			}
		}
	}
	if(ScrollOffset != pMouseSelection->m_Offset.x)
	{
		// When the scroll offset is changed, update the position that the mouse was pressed at,
		// so the existing text selection still stays mostly the same.
		// TODO: The selection may change by one character temporarily, due to different character widths.
		//       Needs text render adjustment: keep selection start based on character.
		pMouseSelection->m_PressMouse.x -= ScrollOffset - pMouseSelection->m_Offset.x;
		pMouseSelection->m_Offset.x = ScrollOffset;
	}

	// Render
	if(RenderOptions.m_DrawBackground)
		DrawRoundedSurface(this, *pRect, ResolveConfiguredInputSurface(), ColorRGBA(), EditBoxRounding, 0.0f, Corners);
	ClipEnable(pRect);
	Textbox.x -= ScrollOffset;
	const STextBoundingBox BoundingBox = pLineInput->Render(&Textbox, FontSize, Align, Changed || CursorChanged, -1.0f, 0.0f, vColorSplits, PreLayoutInput() ? CLineInput::ERenderMode::GEOMETRY : CLineInput::ERenderMode::DRAW, RenderOptions.m_CenterVerticallyByInk);
	ClipDisable();

	// Scroll left or right if necessary
	if(Active && !JustGotActive && (Changed || CursorChanged || Input()->HasComposition()))
	{
		const float CaretPositionX = pLineInput->GetCaretPosition().x - Textbox.x - ScrollOffset - ScrollOffsetChange;
		if(CaretPositionX > Textbox.w)
			ScrollOffsetChange += CaretPositionX - Textbox.w;
		else if(CaretPositionX < 0.0f)
			ScrollOffsetChange += CaretPositionX;
	}

	DoSmoothScrollLogic(&ScrollOffset, &ScrollOffsetChange, Textbox.w, BoundingBox.m_W, true);

	pLineInput->SetScrollOffset(ScrollOffset);
	pLineInput->SetScrollOffsetChange(ScrollOffsetChange);

	return Changed;
}

bool CUi::DoEditBoxMultiLine(CLineInput *pLineInput, const CUIRect *pRect, float FontSize, float LineSpacing, int TextAlign, const SEditBoxRenderOptions &RenderOptions)
{
	if(pLineInput == nullptr || pRect == nullptr)
		return false;
	// 多行输入：回车换行、粘贴保留换行（见 CLineInput::SetMultiline）。
	pLineInput->SetMultiline(true);
	DoConfigTooltip(pLineInput, RenderOptions.m_pHitRect != nullptr ? RenderOptions.m_pHitRect : pRect, pLineInput->GetString());
	CUiScopedSurfaceText SurfaceText(TextRender(), ResolveConfiguredInputSurface(), RenderOptions.m_DrawBackground);
	if(RenderOptions.m_TextAlpha < 0.999f)
	{
		const float Alpha = std::clamp(RenderOptions.m_TextAlpha, 0.0f, 1.0f);
		TextRender()->TextColor(TextRender()->GetTextColor().WithMultipliedAlpha(Alpha));
		// 多行编辑器的换字过渡与单行共用同一条描边退场口径。
		TextRender()->TextOutlineColor(TextRender()->GetTextOutlineColor().WithMultipliedAlpha(Alpha * Alpha));
	}

	// 上下内边距由 ui_token::cfg_editor::EDITBOX_V_SPACING 统一给：行号槽与
	// 当前行高亮要叠加同一个值才能和正文逐行对齐，所以不能在这里各写一份 2.0f。
	const float VSpacing = ui_token::cfg_editor::EDITBOX_V_SPACING;
	CUIRect Textbox;
	pRect->VMargin(VSpacing, &Textbox);
	Textbox.y += RenderOptions.m_TextOffsetY;
	const float LineWidth = Textbox.w;
	if(MeasurementOnly())
	{
		MeasureEditBoxText(TextRender(), pLineInput, FontSize, LineWidth, LineSpacing);
		return false;
	}
	if(RenderOnly() || !RenderOptions.m_ProcessInput)
	{
		if(RenderOptions.m_DrawBackground)
			DrawRoundedSurface(this, *pRect, ResolveConfiguredInputSurface(), ColorRGBA(), ui_token::radius::TIGHT);
		ClipEnable(pRect);
		pLineInput->Render(&Textbox, FontSize, TextAlign, false, LineWidth, LineSpacing,
			RenderOptions.m_pColorSplits != nullptr ? *RenderOptions.m_pColorSplits : std::vector<STextColorSplit>{},
			PreLayoutInput() ? CLineInput::ERenderMode::GEOMETRY : CLineInput::ERenderMode::DRAW);
		ClipDisable();
		return false;
	}
	const CUIRect *pHitRect = RenderOptions.m_pHitRect != nullptr ? RenderOptions.m_pHitRect : pRect;
	UpdateEditBoxFocus(pLineInput, *pHitRect);
	const bool Inside = MouseHovered(pHitRect);
	bool Active = ActiveItem() == pLineInput || pLineInput->IsActive();
	const bool ClickedOutside = (MouseButtonClicked(0) || MouseButtonClicked(1)) && !Inside &&
				    !(RenderOptions.m_pKeepFocusRect && MouseHovered(RenderOptions.m_pKeepFocusRect));
	const bool Changed = pLineInput->WasChanged();
	const bool CursorChanged = pLineInput->WasCursorChanged();

	if(Inside && MouseButtonClicked(0) && pLineInput->IsActive() && (Input()->HasComposition() || Input()->GetCandidateCount()))
	{
		// 多行输入与单行输入使用相同的点击取消时机。
		Input()->StopTextInput();
		Input()->StartTextInput();
	}
	bool JustGotActive = false;
	if(CheckActiveItem(pLineInput))
	{
		if(!MouseButton(0))
		{
			SetActiveItem(nullptr);
		}
	}
	else if(QmEditBoxShouldStartActivation(Inside, MouseButtonClicked(0)))
	{
		if(!Active)
			JustGotActive = true;
		SetActiveItem(pLineInput);
	}

	if(Inside && !MouseButton(0))
		SetHotItem(pLineInput);
	if(Active && ClickedOutside)
	{
		ReleaseActiveTextInput(pLineInput);
		Active = false;
	}

	if(Enabled() && (Active || m_pLastActiveItem == pLineInput))
		TrackActiveTextInput(pLineInput);
	// 与单行输入一致：触控按下先挂起，鼠标按下当帧立即激活。
	if(Enabled() && Active && !(JustGotActive && m_DirectTouchInput))
		pLineInput->Activate(EInputPriority::UI);
	else
		pLineInput->Deactivate();

	CLineInput::SMouseSelection *pMouseSelection = pLineInput->GetMouseSelection();
	if(Inside)
	{
		if(!pMouseSelection->m_Selecting && MouseButtonClicked(0))
		{
			pMouseSelection->m_Selecting = true;
			pMouseSelection->m_PressMouse = MousePos();
			pMouseSelection->m_Offset = vec2(0.0f, 0.0f);
		}
	}
	if(pMouseSelection->m_Selecting)
	{
		pMouseSelection->m_ReleaseMouse = MousePos();
		if(!MouseButton(0))
		{
			pMouseSelection->m_Selecting = false;
			if(Active)
				Input()->EnsureScreenKeyboardShown();
		}
	}

	if(RenderOptions.m_DrawBackground)
		DrawRoundedSurface(this, *pRect, ResolveConfiguredInputSurface(), ColorRGBA(), ui_token::radius::TIGHT);
	// 可视带保持排版区本身，滚动只移动带内的文字，不移动带的边界。
	// 纵向偏移由 CLineInput::Render 自己应用（它决定文字排版起点），这里不能再平移一次。
	const CUIRect VisibleBand = Textbox;
	float ScrollOffsetY = pLineInput->GetScrollOffsetY();
	float ScrollOffsetYChange = pLineInput->GetScrollOffsetYChange();
	ClipEnable(pRect);
	const STextBoundingBox BoundingBox = pLineInput->Render(&Textbox, FontSize, TextAlign, Changed || CursorChanged, LineWidth, LineSpacing,
		RenderOptions.m_pColorSplits != nullptr ? *RenderOptions.m_pColorSplits : std::vector<STextColorSplit>{},
		PreLayoutInput() ? CLineInput::ERenderMode::GEOMETRY : CLineInput::ERenderMode::DRAW);
	ClipDisable();

	// 滚动到光标：沿用单行输入「本帧定位、平滑逼近」的做法。只有光标真的离开
	// 可视带才追加位移，否则每敲一个字都会把整段文本顶到最上面。
	if(Active && !JustGotActive && (Changed || CursorChanged || Input()->HasComposition()))
	{
		const float CaretBand = std::max(FontSize, LineSpacing);
		const float CaretTop = pLineInput->GetCaretPosition().y;
		const float CaretBottom = CaretTop + CaretBand;
		if(CaretTop < VisibleBand.y)
			ScrollOffsetYChange += CaretTop - VisibleBand.y;
		else if(CaretBottom > VisibleBand.y + VisibleBand.h)
			ScrollOffsetYChange += CaretBottom - (VisibleBand.y + VisibleBand.h);
	}
	// 滚轮：固定高度的多行输入框没有外层滚动区可借，滚轮必须自己消费，
	// 否则回顾上文只能靠光标跟随被动移动，往上翻根本没人接手。
	if(!MeasurementOnly() && Active && RenderOptions.m_HandleMultilineWheel)
	{
		const bool ContentOverflows = BoundingBox.m_H > VisibleBand.h;
		RegisterWheelOwner(pLineInput, EUiWheelOwnerPriority::POPUP, VisibleBand, ContentOverflows);
		float WheelDelta = 0.0f;
		if(ContentOverflows && TryConsumeWheel(pLineInput, &WheelDelta))
			ScrollOffsetYChange -= WheelDelta * FontSize * 1.5f;
	}
	DoSmoothScrollLogic(&ScrollOffsetY, &ScrollOffsetYChange, VisibleBand.h, BoundingBox.m_H, true);
	pLineInput->SetScrollOffsetY(ScrollOffsetY);
	pLineInput->SetScrollOffsetYChange(ScrollOffsetYChange);

	pLineInput->SetScrollOffset(0.0f);
	pLineInput->SetScrollOffsetChange(0.0f);

	return Changed;
}

bool CUi::DoClearableEditBox(CLineInput *pLineInput, const CUIRect *pRect, float FontSize, int Corners, const std::vector<STextColorSplit> &vColorSplits)
{
	return DoClearableEditBox(pLineInput, pRect, FontSize, Corners, vColorSplits, {});
}

bool CUi::DoClearableEditBox(CLineInput *pLineInput, const CUIRect *pRect, float FontSize, int Corners, const std::vector<STextColorSplit> &vColorSplits, const SEditBoxRenderOptions &RenderOptions)
{
	CUiScopedGaussianBlurSuppression GaussianBlurSuppression(this);
	const ColorRGBA PreviousTextColor = TextRender()->GetTextColor();
	const ColorRGBA PreviousTextOutlineColor = TextRender()->GetTextOutlineColor();
	const ColorRGBA PreviousTextSelectionColor = TextRender()->GetTextSelectionColor();
	const unsigned PreviousRenderFlags = TextRender()->GetRenderFlags();
	const EFontPreset PreviousFontPreset = TextRender()->GetFontPreset();

	const float EditBoxRounding = ui_token::radius::BASE;
	CUIRect EditBox, ClearButton;
	pRect->VSplitRight(pRect->h, &EditBox, &ClearButton);

	bool ReturnValue = DoEditBox(pLineInput, &EditBox, FontSize, Corners & ~IGraphics::CORNER_R, vColorSplits, TEXTALIGN_ML, RenderOptions);

	DrawRoundedSurface(this, ClearButton, ScaleControlAlpha(ColorRGBA(1.0f, 1.0f, 1.0f, 0.33f * ButtonColorMul(pLineInput->GetClearButtonId()))), ColorRGBA(), EditBoxRounding, 0.0f, Corners & ~IGraphics::CORNER_L);
	TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_OVERSIZE);
	DoLabel(&ClearButton, "×", ClearButton.h * CUi::ms_FontmodHeight * 0.8f, TEXTALIGN_MC);
	TextRender()->SetRenderFlags(PreviousRenderFlags);
	TextRender()->SetFontPreset(PreviousFontPreset);
	TextRender()->TextOutlineColor(PreviousTextOutlineColor);
	TextRender()->TextSelectionColor(PreviousTextSelectionColor);
	TextRender()->TextColor(PreviousTextColor);
	if(DoButtonLogic(pLineInput->GetClearButtonId(), 0, &ClearButton, BUTTONFLAG_LEFT))
	{
		pLineInput->Clear();
		SetActiveItem(pLineInput);
		ReturnValue = true;
	}

	return ReturnValue;
}

void CUi::DoConfigTooltip(const void *pId, const CUIRect *pRect, const void *pValue, const void *pSecondValue)
{
	if(m_TooltipsInitialized)
		m_Tooltips.DoConfigToolTip(pId, pRect, pValue, pSecondValue);
}

void CUi::DoButtonTooltip(const void *pId, const CUIRect *pRect, const char *pText) const
{
	if(m_TooltipsInitialized && !RenderOnly() && pText != nullptr)
		m_Tooltips.DoToolTipForRect(pId, pRect, pText);
}

void CUi::DoTooltip(const void *pId, const CUIRect *pNearRect, const char *pText, float WidthHint)
{
	if(m_TooltipsInitialized)
		m_Tooltips.DoToolTip(pId, pNearRect, pText, WidthHint);
}

void CUi::DoSmallTooltip(const void *pId, const CUIRect *pNearRect, const char *pText, float FontSize, float WidthHint)
{
	if(m_TooltipsInitialized)
		m_Tooltips.DoSmallToolTip(pId, pNearRect, pText, FontSize, WidthHint);
}

const SUiTheme &CUi::QmControlTheme()
{
	const std::array<unsigned, 6> aConfig = {
		g_Config.m_QmUiColor, static_cast<unsigned>(g_Config.m_QmUiOpacity),
		g_Config.m_QmUiAccentColor, static_cast<unsigned>(g_Config.m_QmUiAccentOpacity),
		static_cast<unsigned>(g_Config.m_QmUiTextColorMode), g_Config.m_QmUiTextCustomColor};
	// 同帧所有控件复用主题；配置变化时才重新解析颜色与前景。
	if(!m_HasQmControlTheme || m_aQmControlThemeConfig != aConfig)
	{
		m_QmControlTheme = ResolveInputFallbackTheme();
		m_aQmControlThemeConfig = aConfig;
		m_HasQmControlTheme = true;
	}
	return m_QmControlTheme;
}

int CUi::DoButton_Menu(CUIElement &UIElement, const CButtonContainer *pId, const std::function<const char *()> &GetTextLambda, const CUIRect *pRect, const SMenuButtonProperties &Props)
{
	if(PreLayoutInput())
		return Props.m_Enabled && Props.m_Checked >= 0 ? DoButtonLogic(pId, Props.m_Checked, pRect, Props.m_Flags) : 0;
	CUiScopedGaussianBlurSuppression GaussianBlurSuppression(this);
	ui_widget::SButtonSurfaceOptions SurfaceOptions;
	SurfaceOptions.m_Enabled = Props.m_Enabled && Props.m_Checked >= 0;
	SurfaceOptions.m_Selected = Props.m_Checked > 0;
	SurfaceOptions.m_Corners = Props.m_Corners;
	SurfaceOptions.m_CornerRadiusScale = Props.m_CornerRadiusScale;
	SurfaceOptions.m_Radius = Props.m_Rounding;
	SurfaceOptions.m_Color = Props.m_Color;
	const ColorRGBA Fill = ui_widget::DrawButtonSurface(ui_widget::ControlContext(this), pId, *pRect, SurfaceOptions);
	CUiScopedSurfaceText SurfaceText(TextRender(), Fill);
	CUIRect Text = *pRect, DropDownIcon;
	Text.HMargin(pRect->h >= 20.0f ? 2.0f : 1.0f, &Text);
	Text.HMargin((Text.h * Props.m_FontFactor) / 2.0f, &Text);
	const float FontSize = Props.m_FontSize > 0.0f ? Props.m_FontSize : Text.h * CUi::ms_FontmodHeight;
	// chevron 与标签同字号：图标 em 就是正文字号，盒子按 0.8 反推。
	// 以前按行高反推（盒 0.75h、字形 0.8×(h−4)），行高越大箭头越大，
	// 26–28 高的行会比文字大 1.5 倍。
	const float IconFontSize = FontSize;
	const float IconBox = std::clamp(IconFontSize / CUi::ms_FontmodHeight, 0.0f, pRect->h);
	if(Props.m_ShowDropDownIcon)
	{
		Text.VSplitRight(pRect->h * 0.25f, &Text, nullptr);
		Text.VSplitRight(IconBox, &Text, &DropDownIcon);
	}

	if(RenderOnly())
	{
		// 后台保留触发器完整外观，不初始化或改写菜单输入缓存。
		const EFontPreset PreviousPreset = TextRender()->GetFontPreset();
		if(Props.m_UseIconFont)
			TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
		if(!SurfaceOptions.m_Enabled)
		{
			TextRender()->TextColor(TextRender()->GetTextColor().WithAlpha(TextRender()->GetTextColor().a * 0.65f));
			TextRender()->TextOutlineColor(TextRender()->GetTextOutlineColor().WithAlpha(TextRender()->GetTextOutlineColor().a * 0.65f));
		}
		DoLabel(&Text, GetTextLambda(), FontSize, TEXTALIGN_MC);
		TextRender()->SetFontPreset(PreviousPreset);
		if(Props.m_ShowDropDownIcon)
			DoLabel_QmIcon(&DropDownIcon, EQmIcon::CIRCLE_CHEVRON_DOWN, FONT_ICON_CIRCLE_CHEVRON_DOWN, IconFontSize, TEXTALIGN_MR);
		return 0;
	}

	// 只缓存文字。背景和状态反馈由公共按钮绘制，避免为每个状态重复缓存矩形。
	bool NeedsRecalc = !UIElement.AreRectsInit() || !UIElement.Rect(0)->m_UITextContainer.Valid();
	const char *pText = m_CardLabelHintsEnabled && !Props.m_UseIconFont ? GetTextLambda() : nullptr;
	if(pText != nullptr)
		PrepareCardLabel(&Text, pText);
	if(UIElement.AreRectsInit())
	{
		const CUIElement::SUIElementRect &Cached = *UIElement.Rect(0);
		auto Layout = TextRender()->GetTextContainerLayout();
		if(Props.m_UseIconFont)
			Layout.m_FontPreset = EFontPreset::ICON_FONT;
		const auto Icons = QmIconLabelGlyphs(Layout.m_FontPreset, pText != nullptr ? pText : Cached.m_Text.c_str());
		Layout.m_FontPreset = Icons.FontPreset(Layout.m_FontPreset);
		NeedsRecalc |= Cached.m_FontSize != FontSize || Cached.m_TextLayout != Layout;
		if(Props.m_HintCanChangePositionOrSize)
			NeedsRecalc |= Cached.m_X != pRect->x || Cached.m_Y != pRect->y || Cached.m_Width != pRect->w || Cached.m_Height != pRect->h;
		if(Props.m_HintRequiresStringCheck || pText != nullptr)
		{
			if(pText == nullptr)
				pText = GetTextLambda();
			NeedsRecalc |= str_comp(Cached.m_Text.c_str(), pText) != 0;
		}
	}
	if(NeedsRecalc)
	{
		if(!UIElement.AreRectsInit())
			UIElement.InitRects(1);
		ResetUIElement(UIElement);
		CUIElement::SUIElementRect &Cached = *UIElement.Rect(0);
		Cached.m_X = pRect->x;
		Cached.m_Y = pRect->y;
		Cached.m_Width = pRect->w;
		Cached.m_Height = pRect->h;
		if(pText == nullptr)
			pText = GetTextLambda();
		Cached.m_Text = pText;
		const EFontPreset PreviousPreset = TextRender()->GetFontPreset();
		if(Props.m_UseIconFont)
			TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
		DoLabel(Cached, &Text, pText, FontSize, TEXTALIGN_MC);
		TextRender()->SetFontPreset(PreviousPreset);
	}
	if(Props.m_ShowDropDownIcon)
		DoLabel_QmIcon(&DropDownIcon, EQmIcon::CIRCLE_CHEVRON_DOWN, FONT_ICON_CIRCLE_CHEVRON_DOWN, IconFontSize, TEXTALIGN_MR);
	ColorRGBA ColorText = TextRender()->GetTextColor();
	ColorRGBA ColorTextOutline = TextRender()->GetTextOutlineColor();
	if(!SurfaceOptions.m_Enabled)
	{
		ColorText.a *= 0.65f;
		ColorTextOutline.a *= 0.65f;
	}
	if(UIElement.Rect(0)->m_UITextContainer.Valid())
	{
		FlushQuadBatch();
		const CUIElement::SUIElementRect &Label = *UIElement.Rect(0);
		const EQmIcon Icon = Label.m_NumQmIcons == 1 ? Label.m_aQmIcons[0] : EQmIcon::COUNT;
		const ColorRGBA LabelColor = Label.m_NumQmIcons > 0 ? ConfiguredQmUiIconColor(ColorText, Icon) : ColorText;
		const CQmIconSemanticColorScope SemanticColorScope(QmUiIconHasSemanticColor(Icon));
		const ColorRGBA LabelOutlineColor = Label.m_NumQmIcons > 0 ? ConfiguredQmUiIconContrastColor(LabelColor) : ColorTextOutline;
		TextRender()->RenderTextContainer(Label.m_UITextContainer, LabelColor, LabelOutlineColor, 0.0f, 0.0f);
		CQmIconDrawDiagnostics::Record(Label.m_NumQmIcons);
	}
	return SurfaceOptions.m_Enabled ? DoButtonLogic(pId, Props.m_Checked, pRect, Props.m_Flags) : 0;
}

void CUi::DrawButton_FontIcon(const char *pText, const CUIRect *pRect, ColorRGBA Color, int Corners, bool Enabled)
{
	const CUIRect ButtonRect = QmUiSquareIconButtonRect(*pRect);
	pRect = &ButtonRect;
	CUiScopedGaussianBlurSuppression GaussianBlurSuppression(this);
	ui_widget::SButtonSurfaceOptions Options;
	Options.m_Role = EUiButtonRole::ICON;
	Options.m_Enabled = Enabled;
	Options.m_Color = Color;
	Options.m_Corners = Corners;
	Color = ui_widget::DrawButtonSurface(ui_widget::ControlContext(this), nullptr, *pRect, Options);

	CUiScopedSurfaceText SurfaceText(TextRender(), Color);
	const ColorRGBA PreviousColor = TextRender()->GetTextColor();
	const ColorRGBA PreviousOutlineColor = TextRender()->GetTextOutlineColor();
	const unsigned PreviousFlags = TextRender()->GetRenderFlags();
	const EFontPreset PreviousPreset = TextRender()->GetFontPreset();
	TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
	TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING);

	TextRender()->TextColor(ResolveUiSurfaceForeground(SurfaceText.Surface()).WithAlpha(TextRender()->GetTextColor().a));

	CUIRect Label;
	pRect->HMargin(2.0f, &Label);
	DoLabel(&Label, pText, Label.h * ms_FontmodHeight, TEXTALIGN_MC);

	if(!Enabled)
	{
		const CQmIconSemanticColorScope SemanticColorScope;
		TextRender()->TextColor(ColorRGBA(1.0f, 0.0f, 0.0f, 1.0f));
		TextRender()->TextOutlineColor(ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f));
		DoLabel_QmIcon(&Label, EQmIcon::SLASH, FONT_ICON_SLASH, Label.h * ms_FontmodHeight, TEXTALIGN_MC);
		TextRender()->TextOutlineColor(TextRender()->DefaultTextOutlineColor());
		TextRender()->TextColor(TextRender()->DefaultTextColor());
	}

	TextRender()->SetRenderFlags(PreviousFlags);
	TextRender()->SetFontPreset(PreviousPreset);
	TextRender()->TextOutlineColor(PreviousOutlineColor);
	TextRender()->TextColor(PreviousColor);
	(void)Enabled;
}

int CUi::DoButton_FontIcon(CButtonContainer *pButtonContainer, const char *pText, int Checked, const CUIRect *pRect, const unsigned Flags, int Corners, bool Enabled, const std::optional<ColorRGBA> ButtonColor)
{
	return ui_widget::DoIconButton(ui_widget::ControlContext(this), pButtonContainer, EQmIcon::COUNT, pText, Checked, *pRect, Flags, Corners, Enabled, ButtonColor);
}

bool CUi::DrawQmIcon(const CUIRect &Rect, const EQmIcon Icon, const char *pFallbackIcon, const ColorRGBA &Color, const bool ForceOutlineStyle) const
{
	if(pFallbackIcon == nullptr || pFallbackIcon[0] == '\0')
		return false;

	ITextRender *pTextRender = TextRender();
	const CUiScopedTextRenderState TextState(*pTextRender);
	// 连接质量图标的颜色由调用方按"档位/全局/自定义"三模式算好传入
	//（ConfiguredQmSignalIconColor），这里不再叠加全局图标色，否则档位色
	// 与自定义色会被内部策略覆盖回全局色（用户实测自定义不生效）。
	pTextRender->TextColor(QmSignalIconFamily(Icon) ? Color : ConfiguredQmUiIconColor(Color, Icon));
	const CQmIconSemanticColorScope SemanticColorScope(QmUiIconHasSemanticColor(Icon));
	// 实心态切换 Fill 字面渲染同一码位；字形文本与度量不变，缓存按预设自然隔离。
	pTextRender->SetFontPreset(ForceOutlineStyle ? EFontPreset::ICON_FONT : QmUiIconFilledStyle(Icon) ? EFontPreset::ICON_FONT_FILL :
													    EFontPreset::ICON_FONT);
	pTextRender->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING);
	// 信号柱家族按 bbox 占比补足字号，四档可视尺寸趋近常规图标；其余图标走通用字号。
	const float FontSize = QmSignalIconFamily(Icon) ? QmSignalIconFontSize(Rect, Icon) : QmIconFontSize(Rect);
	DoLabel(&Rect, pFallbackIcon, FontSize, TEXTALIGN_MC);
	return true;
}

CLabelResult CUi::DoLabel_QmIcon(const CUIRect *pRect, EQmIcon Icon, const char *pFallbackIcon, float Size, int Align, const SLabelProperties &LabelProps) const
{
	const CUIRect IconRect = QmIconLabelRect(*pRect, Size, Align);

	if(DrawQmIcon(IconRect, Icon, pFallbackIcon, TextRender()->GetTextColor()))
		return CLabelResult{};

	return DoLabel(pRect, pFallbackIcon, Size, Align, LabelProps);
}

int CUi::DoButton_QmIcon(CButtonContainer *pButtonContainer, EQmIcon Icon, const char *pFallbackIcon, int Checked, const CUIRect *pRect, const unsigned Flags, int Corners, bool Enabled, const std::optional<ColorRGBA> ButtonColor, bool TransparentInactive, const ui_widget::SIconButtonIconDraw *pIconDraw, float Radius, float IconSize)
{
	return ui_widget::DoIconButton(ui_widget::ControlContext(this), pButtonContainer, Icon, pFallbackIcon, Checked, *pRect, Flags, Corners, Enabled, ButtonColor, TransparentInactive, nullptr, pIconDraw, Radius, std::nullopt, IconSize);
}

int CUi::DoButton_PopupMenu(CButtonContainer *pButtonContainer, const char *pText, const CUIRect *pRect, float Size, int Align, float Padding, bool TransparentInactive, bool Enabled, const std::optional<ColorRGBA> ButtonColor, float MinimumFontSize, float TextInsetX, bool CenterTextInk, float MinimumTextContrast)
{
	CUiScopedGaussianBlurSuppression GaussianBlurSuppression(this);
	ui_widget::SButtonSurfaceOptions Options;
	Options.m_Role = EUiButtonRole::LIST_ENTRY;
	// 弹层条目、列表胶囊行现在是同一个视觉件：圆角统一由行高推导（半角 ≤ CARD），
	// 不再一边 radius::BASE(8)、一边 list::RowRadius(24→12)。
	Options.m_Radius = ui_token::list::RowRadius(pRect->h);
	Options.m_AlignToPixel = !CenterTextInk;
	Options.m_Enabled = Enabled;
	Options.m_TransparentInactive = TransparentInactive;
	Options.m_Color = ButtonColor;
	const ColorRGBA Fill = ui_widget::DrawButtonSurface(ui_widget::ControlContext(this), pButtonContainer, *pRect, Options);
	CUiScopedSurfaceText SurfaceText(TextRender(), Fill);
	if(MinimumTextContrast > 0.0f)
	{
		const ColorRGBA Preferred = TextRender()->GetTextColor();
		const float Background = UiSurfaceLuminance(SurfaceText.Surface());
		const float Foreground = UiSurfaceLuminance(Preferred);
		const float Contrast = (std::max(Background, Foreground) + 0.05f) / (std::min(Background, Foreground) + 0.05f);
		if(Contrast < MinimumTextContrast)
		{
			const ColorRGBA Fallback = ResolveUiSurfaceForeground(SurfaceText.Surface());
			TextRender()->TextColor(Fallback.WithAlpha(Preferred.a));
			TextRender()->TextOutlineColor(ResolveUiSurfaceForeground(Fallback).WithAlpha(TextRender()->GetTextOutlineColor().a));
		}
	}

	// 行背景仍占满整行；只把文字从左右边缘退开，避免贴着胶囊圆角。
	// 左右方向必须用 VMargin（HMargin 在这个仓库是上下），轴向与档位都在 token 里算好；
	// 调用点没显式给值时按字号与行高派生——弹层条目一律带内退，不靠调用点记得传参。
	const CUIRect EntryLabel = ui_token::dropdown::EntryLabelRect(*pRect, Padding, Size, TextInsetX);
	if(CenterTextInk)
	{
		if(!DrawingSuppressed() && EntryLabel.w > 0.0f)
		{
			ITextRender *pTextRender = TextRender();
			const CUiScopedTextRenderState TextState(*pTextRender);
			// 先找字形墨迹中心，绘制时再由文字渲染器将基线对齐到当前投影的物理像素。
			const unsigned RenderFlags = pTextRender->GetRenderFlags() & ~(TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT | TEXT_RENDER_FLAG_QM_FLOAT_FONT_SIZE);
			pTextRender->SetRenderFlags(RenderFlags | TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT);
			constexpr int LabelFlags = TEXTFLAG_DISALLOW_NEWLINE | TEXTFLAG_ELLIPSIS_AT_END;
			CTextCursor Measured;
			Measured.m_FontSize = Size;
			Measured.m_LineWidth = EntryLabel.w;
			Measured.m_Flags = LabelFlags;
			Measured.m_CalculateVisualBoundingBox = true;
			pTextRender->TextEx(&Measured, pText);
			if(Measured.m_HasVisualBoundingBox)
			{
				pTextRender->SetRenderFlags(RenderFlags);
				const vec2 InkCenter((Measured.m_VisualLeft + Measured.m_VisualRight) * 0.5f, (Measured.m_VisualTop + Measured.m_VisualBottom) * 0.5f);
				CTextCursor Cursor;
				Cursor.SetPosition(EntryLabel.Center() - InkCenter);
				Cursor.m_FontSize = Size;
				Cursor.m_LineWidth = EntryLabel.w;
				Cursor.m_Flags |= LabelFlags;
				FlushQuadBatch();
				pTextRender->TextEx(&Cursor, pText);
			}
		}
	}
	else if(MinimumFontSize > 0.0f)
	{
		SLabelProperties Props;
		Props.m_MaxWidth = EntryLabel.w;
		Props.m_MinimumFontSize = MinimumFontSize;
		Props.m_EllipsisAtEnd = true;
		DoLabel(&EntryLabel, pText, Size, Align, Props);
	}
	else
		DoLabel(&EntryLabel, pText, Size, Align);

	return Enabled && pButtonContainer != nullptr ? DoButtonLogic(pButtonContainer, 0, pRect, BUTTONFLAG_LEFT) : 0;
}

int64_t CUi::DoValueSelector(const void *pId, const CUIRect *pRect, const char *pLabel, int64_t Current, int64_t Min, int64_t Max, const SValueSelectorProperties &Props)
{
	return DoValueSelectorWithState(pId, pRect, pLabel, Current, Min, Max, Props).m_Value;
}

SEditResult<int64_t> CUi::DoValueSelectorWithState(const void *pId, const CUIRect *pRect, const char *pLabel, int64_t Current, int64_t Min, int64_t Max, const SValueSelectorProperties &Props)
{
	CUiScopedSurfaceText SurfaceText(TextRender(), ResolveConfiguredInputSurface());
	CUiScopedGaussianBlurSuppression GaussianBlurSuppression(this);
	// logic
	const bool Inside = MouseInside(pRect);
	const int Base = Props.m_IsHex ? 16 : 10;
	auto RenderValueSelectorDisplay = [&](bool RenderText = true) {
		CUIRect Textbox;
		pRect->VMargin(2.0f, &Textbox);
		char aBuf[128];
		if(Props.m_pfnFormatValue != nullptr)
		{
			char aValueBuf[64];
			Props.m_pfnFormatValue(Current, aValueBuf, sizeof(aValueBuf), Base, Props.m_HexPrefix);
			if(pLabel[0] != '\0')
				str_format(aBuf, sizeof(aBuf), "%s %s", pLabel, aValueBuf);
			else
				str_copy(aBuf, aValueBuf);
		}
		else if(pLabel[0] != '\0')
		{
			if(Props.m_IsHex)
				str_format(aBuf, sizeof(aBuf), "%s #%0*" PRIX64, pLabel, Props.m_HexPrefix, Current);
			else
				str_format(aBuf, sizeof(aBuf), "%s %" PRId64, pLabel, Current);
		}
		else if(Props.m_IsHex)
			str_format(aBuf, sizeof(aBuf), "#%0*" PRIX64, Props.m_HexPrefix, Current);
		else
			str_format(aBuf, sizeof(aBuf), "%" PRId64, Current);
		DrawRoundedSurface(this, *pRect, ResolveConfiguredInputSurface(), ColorRGBA(), ui_token::radius::BASE);
		SLabelProperties ValueLabelProps;
		ValueLabelProps.m_MaxWidth = Textbox.w;
		ValueLabelProps.m_DisallowNewline = true;
		ValueLabelProps.m_StopAtEnd = true;
		if(RenderText)
		{
			const char *pDisplayText = m_ActiveValueSelectorState.m_pLastTextId == pId ? m_ActiveValueSelectorState.m_NumberInput.GetDisplayedString() : aBuf;
			const float ValueFontSize = QmFitSingleLineFontSize(10.0f, 6.0f, TextRender()->TextWidth(10.0f, pDisplayText), Textbox.w);
			ValueLabelProps.m_MinimumFontSize = ValueFontSize;
			DoLabel(&Textbox, pDisplayText, ValueFontSize, Props.m_TextAlign, ValueLabelProps);
		}
	};

	if(m_DirectTouchInput && Inside && (MouseButtonClicked(0) || MouseButtonClicked(1)))
		m_pHotItem = pId;
	if(Props.m_UseScroll)
		CaptureTouchDrag(pId, pRect);
	if(CheckActiveItem(pId))
	{
		if(m_ActiveValueSelectorState.m_Button < 0)
		{
			DisableMouseLock();
			SetActiveItem(nullptr);
		}
		else if(!MouseButton(m_ActiveValueSelectorState.m_Button))
		{
			DisableMouseLock();
			SetActiveItem(nullptr);
			if(Inside && ((m_ActiveValueSelectorState.m_Button == 0 && !m_ActiveValueSelectorState.m_DidScroll) || m_ActiveValueSelectorState.m_Button == 1))
			{
				m_ActiveValueSelectorState.m_pLastTextId = pId;
				if(Props.m_pfnFormatValue != nullptr)
				{
					char aEditBuf[64];
					Props.m_pfnFormatValue(Current, aEditBuf, sizeof(aEditBuf), Base, Props.m_HexPrefix);
					m_ActiveValueSelectorState.m_NumberInput.Set(aEditBuf);
				}
				else
				{
					m_ActiveValueSelectorState.m_NumberInput.SetInteger64(Current, Base, Props.m_HexPrefix);
				}
				if(Props.m_SelectAllOnActivate)
				{
					m_ActiveValueSelectorState.m_NumberInput.SelectAll();
				}
				else
				{
					m_ActiveValueSelectorState.m_NumberInput.SetCursorOffset(m_ActiveValueSelectorState.m_NumberInput.GetLength());
					m_ActiveValueSelectorState.m_NumberInput.SelectNothing();
				}
			}
			m_ActiveValueSelectorState.m_Button = -1;
		}
	}

	if(m_ActiveValueSelectorState.m_pLastTextId == pId)
	{
		SetActiveItem(&m_ActiveValueSelectorState.m_NumberInput);
		TrackActiveTextInput(&m_ActiveValueSelectorState.m_NumberInput);
		m_ActiveValueSelectorState.m_NumberInput.Activate(EInputPriority::UI);
		// 编辑态同步鼠标选择状态到行输入：CLineInput::Render 只在
		// m_MouseSelection.m_Selecting 时按鼠标位置反算光标/选区，不同步的
		// 话点击文本之间无法把插入条放到对应位置（DoEditBox 同款机制）。
		// 值选择器没有水平滚动，偏移恒为 0。
		CLineInput::SMouseSelection *pMouseSelection = m_ActiveValueSelectorState.m_NumberInput.GetMouseSelection();
		if(Inside)
		{
			if(!pMouseSelection->m_Selecting && MouseButtonClicked(0))
			{
				pMouseSelection->m_Selecting = true;
				pMouseSelection->m_PressMouse = MousePos();
				pMouseSelection->m_Offset.x = 0.0f;
			}
		}
		if(pMouseSelection->m_Selecting)
		{
			pMouseSelection->m_ReleaseMouse = MousePos();
			if(!MouseButton(0))
			{
				pMouseSelection->m_Selecting = false;
				Input()->EnsureScreenKeyboardShown();
			}
		}
		RenderValueSelectorDisplay(false);
		const ColorRGBA PreviousTextColor = TextRender()->GetTextColor();
		const char *pEditText = m_ActiveValueSelectorState.m_NumberInput.GetDisplayedString();
		CUIRect Textbox;
		pRect->VMargin(2.0f, &Textbox);
		const float EditFontSize = QmFitSingleLineFontSize(10.0f, 6.0f, TextRender()->TextWidth(10.0f, pEditText), Textbox.w);
		m_ActiveValueSelectorState.m_NumberInput.Render(&Textbox, EditFontSize, Props.m_TextAlign, false, -1.0f, 0.0f, {});
		TextRender()->TextColor(PreviousTextColor);

		if(ConsumeHotkey(HOTKEY_ENTER) || ((MouseButtonClicked(1) || MouseButtonClicked(0)) && !Inside))
		{
			int64_t ParsedValue = 0;
			if(Props.m_pfnParseValue != nullptr)
			{
				if(Props.m_pfnParseValue(m_ActiveValueSelectorState.m_NumberInput.GetString(), ParsedValue, Base))
					Current = std::clamp(ParsedValue, Min, Max);
			}
			else
				Current = std::clamp(m_ActiveValueSelectorState.m_NumberInput.GetInteger64(Base), Min, Max);
			DisableMouseLock();
			ReleaseActiveTextInput(&m_ActiveValueSelectorState.m_NumberInput);
			m_ActiveValueSelectorState.m_pLastTextId = nullptr;
		}

		if(ConsumeHotkey(HOTKEY_ESCAPE))
		{
			DisableMouseLock();
			ReleaseActiveTextInput(&m_ActiveValueSelectorState.m_NumberInput);
			m_ActiveValueSelectorState.m_pLastTextId = nullptr;
		}
	}
	else
	{
		if(CheckActiveItem(pId))
		{
			dbg_assert(m_ActiveValueSelectorState.m_Button >= 0, "m_ActiveValueSelectorState.m_Button invalid");
			if(Props.m_UseScroll && m_ActiveValueSelectorState.m_Button == 0 && MouseButton(0))
			{
				m_ActiveValueSelectorState.m_ScrollValue += MouseDeltaX() * (Input()->ShiftIsPressed() ? 0.05f : 1.0f);

				if(absolute(m_ActiveValueSelectorState.m_ScrollValue) > Props.m_Scale)
				{
					const int64_t Count = (int64_t)(m_ActiveValueSelectorState.m_ScrollValue / Props.m_Scale);
					m_ActiveValueSelectorState.m_ScrollValue = std::fmod(m_ActiveValueSelectorState.m_ScrollValue, Props.m_Scale);
					Current += Props.m_Step * Count;
					Current = std::clamp(Current, Min, Max);
					m_ActiveValueSelectorState.m_DidScroll = true;

					// Constrain to discrete steps
					if(Count > 0)
						Current = Current / Props.m_Step * Props.m_Step;
					else
						Current = std::ceil(Current / (float)Props.m_Step) * Props.m_Step;
				}
			}
		}
		// 触摸没有 hover：第一下按在数值框上就要进入拖动/滚轮状态。
		else if(HotItem() == pId || (!Input()->TouchFingerStates().empty() && Inside))
		{
			if(MouseButton(0))
			{
				m_ActiveValueSelectorState.m_Button = 0;
				m_ActiveValueSelectorState.m_DidScroll = false;
				m_ActiveValueSelectorState.m_ScrollValue = 0.0f;
				SetActiveItem(pId);
				if(Props.m_UseScroll)
					EnableMouseLock(pId);
			}
			else if(MouseButton(1))
			{
				m_ActiveValueSelectorState.m_Button = 1;
				SetActiveItem(pId);
			}
		}
	}

	if(m_ActiveValueSelectorState.m_pLastTextId != pId)
		RenderValueSelectorDisplay();

	if(Inside && !MouseButton(0) && !MouseButton(1))
		SetHotItem(pId);

	EEditState State = EEditState::NONE;
	if(m_pLastEditingItem == pId)
	{
		State = EEditState::EDITING;
	}
	if(((CheckActiveItem(pId) && CheckMouseLock()) || m_ActiveValueSelectorState.m_pLastTextId == pId) && m_pLastEditingItem != pId)
	{
		State = EEditState::START;
		m_pLastEditingItem = pId;
	}
	if(!CheckMouseLock() && m_ActiveValueSelectorState.m_pLastTextId != pId && m_pLastEditingItem == pId)
	{
		State = EEditState::END;
		m_pLastEditingItem = nullptr;
	}

	return SEditResult<int64_t>{State, Current};
}

void CUi::RenderScrollbarH(const void *pId, const CUIRect *pRect, float Current, const ColorRGBA *pColorInner)
{
	if(QmAnimationRuntime() != nullptr)
	{
		ui_widget::RenderHorizontalSlider(ui_widget::ControlContext(this), pId, *pRect, Current, pColorInner);
		return;
	}
	Current = std::clamp(Current, 0.0f, 1.0f);

	// layout
	CUIRect Rail = *pRect;
	const float HandleSize = std::clamp(Rail.h * 0.75f, 8.0f, 16.0f);
	CUIRect Handle;
	Rail.VSplitLeft(HandleSize, &Handle, nullptr);
	Handle.h = HandleSize;
	Handle.y = Rail.y + (Rail.h - Handle.h) * 0.5f;
	Handle.x += (Rail.w - Handle.w) * Current;

	const ColorRGBA HandleColor = ms_ScrollBarColorFunction.GetColor(CheckActiveItem(pId), HotItem() == pId);
	CUIRect VisualRail = Rail;
	VisualRail.VMargin(HandleSize * 0.5f, &VisualRail);
	VisualRail.h = std::clamp(pRect->h * 0.12f, 2.0f, 3.0f);
	VisualRail.y = pRect->y + (pRect->h - VisualRail.h) * 0.5f;
	VisualRail.Draw(ScaleControlAlpha(ColorRGBA(1.0f, 1.0f, 1.0f, 0.28f)), IGraphics::CORNER_ALL, VisualRail.h * 0.5f);
	if(pColorInner)
	{
		Handle.Draw(ScaleControlAlpha(ColorRGBA(0.08f, 0.08f, 0.08f, 0.75f)), IGraphics::CORNER_ALL, HandleSize * 0.5f);
		CUIRect InnerHandle;
		Handle.Margin(2.0f, &InnerHandle);
		InnerHandle.Draw(ScaleControlAlpha(pColorInner->Multiply(HandleColor)), IGraphics::CORNER_ALL, InnerHandle.h * 0.5f);
	}
	else
	{
		Handle.Draw(ScaleControlAlpha(HandleColor), IGraphics::CORNER_ALL, HandleSize * 0.5f);
	}
}

float CUi::DoScrollbarHLogic(const void *pId, const CUIRect *pRect, float Current)
{
	Current = std::clamp(Current, 0.0f, 1.0f);

	// layout
	CUIRect Rail = *pRect;
	const float HandleSize = std::clamp(Rail.h * 0.75f, 8.0f, 16.0f);
	CUIRect Handle;
	Rail.VSplitLeft(HandleSize, &Handle, nullptr);
	Handle.h = HandleSize;
	Handle.y = Rail.y + (Rail.h - Handle.h) * 0.5f;
	Handle.x += (Rail.w - Handle.w) * Current;

	CUIRect HandleArea = Handle;
	HandleArea.h = pRect->h * 0.9f;
	HandleArea.y = pRect->y + pRect->h * 0.05f;
	HandleArea.w += 6.0f;
	HandleArea.x -= 3.0f;
	if(QmAnimationRuntime() != nullptr)
	{
		const auto Layout = ui_widget::ResolveHorizontalSliderLayout(*pRect, Current);
		Handle = Layout.m_Handle;
		HandleArea = Layout.m_HandleArea;
	}

	const bool InsideRail = MouseHovered(&Rail);
	const bool InsideHandle = MouseHovered(&HandleArea);
	bool Grabbed = false;
	if(CaptureTouchDrag(pId, &Rail) && !IsActiveItem(pId))
	{
		SetActiveItem(pId);
		m_pLastActiveScrollbar = pId;
		m_ActiveScrollbarOffset = InsideHandle ? MouseX() - Handle.x : Handle.w / 2.0f;
	}
	if(CheckActiveItem(pId))
	{
		if(MouseButton(0))
		{
			Grabbed = true;
			if(Input()->ShiftIsPressed())
				m_MouseSlow = true;
		}
		else
		{
			SetActiveItem(nullptr);
		}
	}
	else if(HotItem() == pId || (!Input()->TouchFingerStates().empty() && InsideRail))
	{
		if(InsideHandle)
		{
			if(MouseButton(0))
			{
				SetActiveItem(pId);
				m_pLastActiveScrollbar = pId;
				m_ActiveScrollbarOffset = MouseX() - Handle.x;
				Grabbed = true;
			}
		}
		else if(MouseButtonClicked(0))
		{
			SetActiveItem(pId);
			m_pLastActiveScrollbar = pId;
			m_ActiveScrollbarOffset = Handle.w / 2.0f;
			Grabbed = true;
		}
	}

	if(InsideRail && !MouseButton(0))
		SetHotItem(pId);

	float ReturnValue = Current;
	if(Grabbed)
	{
		const float Max = Rail.w - Handle.w;
		const float Cur = MouseX() - m_ActiveScrollbarOffset;
		ReturnValue = QmAnimationRuntime() != nullptr && Max <= 0.0f ? Current : std::clamp((Cur - Rail.x) / Max, 0.0f, 1.0f);
		// 拖动时提示 Shift 精确拖动；按住 Shift 后 ConvertMouseMove 把指针位移压到 5%。
		DoSmallTooltip(pId, &Handle, Localize("Hold Shift to be more precise."));
	}

	return ReturnValue;
}

float CUi::DoScrollbarH(const void *pId, const CUIRect *pRect, float Current, const ColorRGBA *pColorInner)
{
	const float ReturnValue = DoScrollbarHLogic(pId, pRect, Current);
	RenderScrollbarH(pId, pRect, ReturnValue, pColorInner);
	return ReturnValue;
}

bool CUi::DoScrollbarOption(const void *pId, int *pOption, const CUIRect *pRect, const char *pStr, int Min, int Max, const IScrollbarScale *pScale, unsigned Flags, const char *pSuffix, const char *pMaxText)
{
	DoConfigTooltip(pId, pRect, pOption);
	const bool Infinite = Flags & CUi::SCROLLBAR_OPTION_INFINITE;
	const bool NoClampValue = Flags & CUi::SCROLLBAR_OPTION_NOCLAMPVALUE;
	const bool MultiLine = Flags & CUi::SCROLLBAR_OPTION_MULTILINE;
	const bool DelayUpdate = Flags & CUi::SCROLLBAR_OPTION_DELAYUPDATE;

	int PrevValue = (DelayUpdate && m_pLastActiveScrollbar == pId && CheckActiveItem(pId)) ? m_ScrollbarValue : *pOption;
	int Value = PrevValue;
	if(Infinite)
	{
		Max += 1;
		if(Value == 0)
			Value = Max;
	}

	// Allow adjustment of slider options when ctrl is pressed (to avoid scrolling, or accidentally adjusting the value)
	int Increment = std::max(1, (Max - Min) / 35);
	if(Input()->ModifierIsPressed() && Input()->KeyPress(KEY_MOUSE_WHEEL_UP) && MouseInside(pRect))
	{
		Value += Increment;
		Value = std::clamp(Value, Min, Max);
	}
	if(Input()->ModifierIsPressed() && Input()->KeyPress(KEY_MOUSE_WHEEL_DOWN) && MouseInside(pRect))
	{
		Value -= Increment;
		Value = std::clamp(Value, Min, Max);
	}

	char aBuf[256];
	if(!Infinite || Value != Max)
	{
		if(pMaxText != nullptr && Value == Max)
			str_format(aBuf, sizeof(aBuf), "%s: %s", pStr, pMaxText);
		else
			str_format(aBuf, sizeof(aBuf), "%s: %i%s", pStr, Value, pSuffix);
	}
	else
	{
		str_format(aBuf, sizeof(aBuf), "%s: ∞", pStr);
	}

	if(NoClampValue)
	{
		// clamp the value internally for the scrollbar
		Value = std::clamp(Value, Min, Max);
	}

	CUIRect Label, ScrollBar;
	if(MultiLine)
		pRect->HSplitMid(&Label, &ScrollBar);
	else
		pRect->VSplitMid(&Label, &ScrollBar, minimum(10.0f, pRect->w * 0.05f));

	const float FontSize = Label.h * CUi::ms_FontmodHeight * 0.8f;
	DoLabel(&Label, aBuf, FontSize, TEXTALIGN_ML);

	Value = pScale->ToAbsolute(DoScrollbarH(pId, &ScrollBar, pScale->ToRelative(Value, Min, Max)), Min, Max);
	if(NoClampValue && ((Value == Min && PrevValue < Min) || (Value == Max && PrevValue > Max)))
	{
		Value = PrevValue; // use previous out of range value instead if the scrollbar is at the edge
	}
	else if(Infinite)
	{
		if(Value == Max)
			Value = 0;
	}

	if(DelayUpdate && m_pLastActiveScrollbar == pId && CheckActiveItem(pId))
	{
		m_ScrollbarValue = Value;
		return false;
	}

	if(*pOption != Value)
	{
		*pOption = Value;
		return true;
	}
	return false;
}

void CUi::RenderProgressBar(CUIRect ProgressBar, float Progress)
{
	// 进度条是典型的横条，端头直接给半圆：TIGHT 的小圆角在长条上会显得方。
	const float Rounding = minimum(ui_token::radius::PILL, ProgressBar.h / 2.0f);
	DrawRoundedSurface(this, ProgressBar, ColorRGBA(1.0f, 1.0f, 1.0f, 0.25f), ColorRGBA(), Rounding);
	ProgressBar.w = maximum(ProgressBar.w * Progress, 2 * Rounding);
	DrawRoundedSurface(this, ProgressBar, ColorRGBA(1.0f, 1.0f, 1.0f, 0.5f), ColorRGBA(), Rounding);
}

void CCachedText::Update(ITextRender *pTextRender, const char *pText, float FontSize, float LineWidth, int CursorFlags)
{
	// 非空缓存还必须属于当前图集，不能仅凭文本和布局参数跳过重建。
	const auto Layout = pTextRender->GetTextContainerLayout();
	if(m_FontSize == FontSize && m_LineWidth == LineWidth && m_CursorFlags == CursorFlags && m_TextLayout == Layout && m_Text == pText &&
		(m_TextContainerIndex.Valid() || (m_Text.empty() && m_TextContainerIndex.m_Index < 0)))
		return;

	pTextRender->DeleteTextContainer(m_TextContainerIndex);
	m_pTextContainerOwner = nullptr;

	m_Text = pText;
	m_FontSize = FontSize;
	m_LineWidth = LineWidth;
	m_CursorFlags = CursorFlags;
	m_TextLayout = Layout;

	CTextCursor Cursor;
	Cursor.m_FontSize = FontSize;
	Cursor.m_LineWidth = LineWidth;
	Cursor.m_Flags = CursorFlags;

	// 颜色在渲染时应用，因此不能烘焙进 quad。
	const CUiScopedTextRenderState TextState(*pTextRender);
	pTextRender->SetRenderFlags(Layout.m_RenderFlags);
	pTextRender->TextColor(pTextRender->DefaultTextColor());
	pTextRender->CreateTextContainer(m_TextContainerIndex, &Cursor, m_Text.c_str());

	// 空文本不会留下容器，此时不记录所有者，析构时也就无需归还。
	if(m_TextContainerIndex.Valid())
		m_pTextContainerOwner = pTextRender;

	m_BoundingBox = Cursor.BoundingBox();
	m_MaxCharacterHeight = Cursor.m_MaxCharacterHeight;
	m_AlignedFontSize = Cursor.m_AlignedFontSize;
}

void CCachedText::Render(ITextRender *pTextRender, vec2 Pos, ColorRGBA Color) const
{
	if(!m_TextContainerIndex.Valid())
		return;
	// quad 用默认颜色构建，因此描边需在此处随 alpha 淡出而非继承烘焙的顶点色。
	pTextRender->RenderTextContainer(m_TextContainerIndex, Color, pTextRender->GetTextOutlineColor().WithMultipliedAlpha(Color.a), Pos.x, Pos.y);
}

void CCachedText::Reset(ITextRender *pTextRender)
{
	pTextRender->DeleteTextContainer(m_TextContainerIndex);
	m_pTextContainerOwner = nullptr;
	m_Text.clear();
	m_FontSize = -1.0f;
	m_LineWidth = -1.0f;
	m_CursorFlags = 0;
	m_BoundingBox = {0.0f, 0.0f, 0.0f, 0.0f};
	m_MaxCharacterHeight = 0.0f;
}

CCachedText::~CCachedText()
{
	// 由 Update/Reset 传入的渲染器归还容器；渲染器生命周期长于所有 CCachedText
	// （客户端关闭时 CUi 会先清空缓存并停止使用文本渲染器）。
	if(m_pTextContainerOwner != nullptr)
		m_pTextContainerOwner->DeleteTextContainer(m_TextContainerIndex);
}

void CUi::RenderTime(CUIRect TimeRect, float FontSize, int Seconds, bool NotFinished, int Millis, bool TrueMilliseconds, CCachedText &SecondsText, CCachedText &MillisText, ColorRGBA Color) const
{
	if(NotFinished)
		return;

	char aBuf[128];
	str_time(absolute(static_cast<int64_t>(Seconds)) * 100, TIME_HOURS, aBuf, sizeof(aBuf));
	SecondsText.Update(TextRender(), aBuf, FontSize);

	// 垂直居中
	vec2 Cursor = TimeRect.TopLeft();
	const float SecondsWidth = std::min(SecondsText.Width(), TimeRect.w);
	Cursor.x += TimeRect.w - SecondsWidth; // 右对齐
	Cursor.y += ((TimeRect.h - SecondsText.MaxCharacterHeight()) / 2.0f - (FontSize - SecondsText.MaxCharacterHeight()));

	// 显示毫秒或百分秒（不足一小时时）
	if(Millis >= 0 && Seconds < 60 * 60)
	{
		constexpr float Ratio = 0.7f;
		const float CentisecondFontSize = FontSize * Ratio;

		// 小数点加 2 或 3 位数字
		char aMillis[5];
		Millis %= 1000;
		if(!TrueMilliseconds)
			str_format(aMillis, sizeof(aMillis), ".%02d", (int)std::round(Millis / 10));
		else
			str_format(aMillis, sizeof(aMillis), ".%03d", Millis);
		MillisText.Update(TextRender(), aMillis, CentisecondFontSize);

		const float MillisWidth = MillisText.Width();

		// 把「小数点 + 小数位」整体向秒数靠拢，但保留可读间距。
		constexpr float FractionKern = 0.35f;
		const float DotWidth = MillisWidth / (TrueMilliseconds ? 4 : 3);
		const float Kern = DotWidth * FractionKern;
		Cursor.x -= MillisWidth - Kern;

		vec2 CursorMillis = TimeRect.TopLeft();
		CursorMillis.x += TimeRect.w - MillisWidth; // 右对齐

		// 小数块底线与秒数对齐
		CursorMillis.y = Cursor.y + (SecondsText.AlignedFontSize() - MillisText.AlignedFontSize());

		SecondsText.Render(TextRender(), Cursor, Color);
		MillisText.Render(TextRender(), CursorMillis, Color);
	}
	else
	{
		SecondsText.Render(TextRender(), Cursor, Color);
	}
}

void CUi::DoBackButton()
{
	if(!g_Config.m_ClBackButton)
		return;

	MapScreen();
	const CUIRect *pScreen = Screen();
	const float Size = pScreen->h * 0.1f;
	constexpr float PositionScale = 1000000.0f;
	const auto ClampPos = [&](vec2 Pos) {
		Pos.x = std::clamp(Pos.x, 0.0f, pScreen->w - Size);
		Pos.y = std::clamp(Pos.y, 0.0f, pScreen->h - Size);
		return Pos;
	};

	vec2 ButtonPos = ClampPos({g_Config.m_ClBackButtonX / PositionScale * pScreen->w, g_Config.m_ClBackButtonY / PositionScale * pScreen->h});
	CUIRect ButtonRect{ButtonPos.x, ButtonPos.y, Size, Size};

	bool Clicked = false;
	bool Abrupted = false;
	const int Result = DoDraggableButtonLogic(&m_BackButtonId, 0, &ButtonRect, &Clicked, &Abrupted);

	// Detect the press transition. DoDraggableButtonLogic sets the active item on the
	// press frame but returns 0 there, so check CheckActiveItem to catch it.
	if(m_BackButtonOp == EBackButtonOp::NONE && CheckActiveItem(&m_BackButtonId))
	{
		m_BackButtonInitialMouse = MousePos();
		m_BackButtonDragOffset = ButtonPos - MousePos();
		m_BackButtonOp = EBackButtonOp::CLICKED;
		if(m_OnBackButtonPressedFunction)
			m_OnBackButtonPressedFunction();
	}

	if(m_BackButtonOp == EBackButtonOp::CLICKED && length(MousePos() - m_BackButtonInitialMouse) > 5.0f)
	{
		m_BackButtonOp = EBackButtonOp::DRAGGING;
	}

	if(m_BackButtonOp == EBackButtonOp::DRAGGING)
	{
		ButtonPos = ClampPos(MousePos() + m_BackButtonDragOffset);
		g_Config.m_ClBackButtonX = round_to_int(ButtonPos.x / pScreen->w * PositionScale);
		g_Config.m_ClBackButtonY = round_to_int(ButtonPos.y / pScreen->h * PositionScale);
		ButtonRect.x = ButtonPos.x;
		ButtonRect.y = ButtonPos.y;
	}

	if(Clicked || Abrupted)
	{
		if(Result && Clicked && m_BackButtonOp == EBackButtonOp::CLICKED && m_DispatchInputFunction)
		{
			IInput::CEvent Event;
			Event.m_Key = KEY_ESCAPE;
			Event.m_InputCount = 0;
			Event.m_aText[0] = '\0';
			Event.m_Flags = IInput::FLAG_PRESS;
			m_DispatchInputFunction(Event);
			Event.m_Flags = IInput::FLAG_RELEASE;
			m_DispatchInputFunction(Event);
		}
		m_BackButtonOp = EBackButtonOp::NONE;
	}

	m_BackButtonRect = ButtonRect;
}

void CUi::RenderBackButton()
{
	if(!g_Config.m_ClBackButton)
		return;

	MapScreen();

	// Override hot/active claims made by UI rendered between DoBackButton and RenderBackButton.
	if(m_BackButtonOp != EBackButtonOp::NONE)
		SetActiveItem(&m_BackButtonId);
	else if(MouseHovered(&m_BackButtonRect) && !MouseButton(0) && !MouseButton(1) && !MouseButton(2))
		SetHotItem(&m_BackButtonId);

	const bool Pressed = m_BackButtonOp != EBackButtonOp::NONE;
	const bool Hovered = !Pressed && HotItem() == &m_BackButtonId;
	const float Alpha = Pressed ? 0.9f : (Hovered ? 0.35f : 0.5f);
	m_BackButtonRect.Draw({0.0f, 0.0f, 0.0f, Alpha}, IGraphics::CORNER_ALL, 12.0f);

	TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
	TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH |
				     ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING |
				     ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING);
	DoLabel_QmIcon(&m_BackButtonRect, EQmIcon::CHEVRON_LEFT, FONT_ICON_CHEVRON_LEFT, m_BackButtonRect.w * 0.5f, TEXTALIGN_MC);
	TextRender()->SetRenderFlags(0);
	TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
}
