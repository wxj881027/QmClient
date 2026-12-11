#include "tooltips.h"

#include <engine/shared/config.h>

#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/UiConfigHint.h>
#include <game/client/QmUi/UiSwitchTipPolicy.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/gameclient.h>
#include <game/client/ui.h>
#include <game/localization.h>

#include <algorithm>

CTooltips::CTooltips()
{
	CTooltips::OnReset();
}

void CTooltips::Init(CUi *pUi, CGameClient *pClient)
{
	m_pUi = pUi;
	if(pClient != nullptr)
		OnInterfacesInit(pClient);
}

ITextRender *CTooltips::TextRender() const
{
	return Ui()->TextRender();
}

IGraphics *CTooltips::Graphics() const
{
	return Ui()->Graphics();
}

bool CTooltips::SettingsPageActive() const
{
	return GameClient() != nullptr && GameClient()->m_Menus.IsSettingsPageActive();
}

std::array<int, 9> CTooltips::TooltipContext() const
{
	return GameClient() != nullptr ? GameClient()->m_Menus.TooltipContext() : std::array<int, 9>{};
}

void CTooltips::OnReset()
{
	m_Frame = 1;
	m_ConfigHelpInitialized = false;
	m_ConfigHelp.clear();
	m_Tooltips.clear();
	m_ConfigHints.clear();
	m_CardLabelTexts.Clear();
	m_CardLabelHint = {};
	m_Context.reset();
	ClearActiveTooltip();
}

void STooltipImage::Release()
{
	if(m_pGraphics != nullptr && m_Texture.IsValid())
		m_pGraphics->UnloadTexture(&m_Texture);
	m_Texture.Invalidate();
	m_pGraphics = nullptr;
}

std::shared_ptr<STooltipImage> QmCreateTooltipImage(IGraphics *pGraphics, const IGraphics::CTextureHandle &Texture, int Width, int Height)
{
	if(pGraphics == nullptr || !Texture.IsValid() || Width <= 0 || Height <= 0)
		return {};
	auto pImage = std::make_shared<STooltipImage>();
	pImage->m_pGraphics = pGraphics;
	pImage->m_Texture = Texture;
	pImage->m_Width = Width;
	pImage->m_Height = Height;
	return pImage;
}

void CTooltips::SetActiveTooltip(CTooltip &Tooltip)
{
	if(!m_ActiveTooltip || QmTooltipMayReplace(Tooltip, m_ActiveTooltip->get(), m_Frame, m_ActiveTooltip->get().m_OnScreen && QmTooltipHovered(m_ActiveTooltip->get(), *Ui())))
		m_ActiveTooltip.emplace(Tooltip);
}

void CTooltips::RecordSource(const void *pId, const CUIRect &Rect)
{
	// 配置入口即使不悬浮也能提供几何证据；只更新已有来源，不为未显示控件分配缓存。
	const auto Source = m_Tooltips.find(reinterpret_cast<uintptr_t>(pId));
	if(Source != m_Tooltips.end() && !QmTooltipSourceInvalidated(Source->second, m_Frame))
		QmTooltipRecordSource(Source->second, m_Frame, Rect, Ui()->IsClipped() ? Ui()->ClipArea() : nullptr, Ui()->MousePos());
}

void CTooltips::ResetPresentation()
{
	m_HoverState.Clear();
	m_MotionState.Clear();
	m_DisplayTooltip = {};
	if(m_TextCache.Index().m_Index >= 0)
		m_TextCache.Clear(*TextRender());
}

void CTooltips::ClearActiveTooltip()
{
	m_ActiveTooltip.reset();
	m_CardLabelHint.m_OnScreen = false;
	ResetPresentation();
}

const char *CTooltips::PrepareCardLabel(const CUIRect *pRect, const char *pText, bool Render, bool AllowHintSplit)
{
	if(pText == nullptr || !AllowHintSplit || (str_find(pText, "(") == nullptr && str_find(pText, "（") == nullptr))
		return pText;
	const SQmCardLabelText &Text = m_CardLabelTexts.Get(pText);
	// 只刷新已显示的同一标签；本帧已悬浮登记的目标不被后续未悬浮绘制覆盖。
	if(Render && pRect != nullptr && !Text.m_Hint.empty() && m_CardLabelHint.m_pId == &Text && !QmTooltipRegistered(m_CardLabelHint, m_Frame))
		QmTooltipRecordSource(m_CardLabelHint, m_Frame, *pRect, Ui()->IsClipped() ? Ui()->ClipArea() : nullptr, Ui()->MousePos());
	if(Render && pRect != nullptr && Ui()->MouseHovered(pRect) && !Text.m_Hint.empty())
	{
		m_CardLabelHint.m_pId = &Text;
		m_CardLabelHint.m_Rect = m_CardLabelHint.m_Anchor = *pRect;
		m_CardLabelHint.m_Text = Text.m_Hint;
		m_CardLabelHint.m_SmallInstant = true;
		m_CardLabelHint.m_HoverByRect = true;
		m_CardLabelHint.m_Immediate = true;
		m_CardLabelHint.m_OnScreen = true;
		m_CardLabelHint.m_FontSize = ResolveSettingsSmallFontSize(QmUiScaleFactor(g_Config.m_QmUiScale));
		m_CardLabelHint.m_RegisteredFrame = m_Frame;
		m_CardLabelHint.m_RegisteredContext = TooltipContext();
		QmTooltipRecordSource(m_CardLabelHint, m_Frame, *pRect, Ui()->IsClipped() ? Ui()->ClipArea() : nullptr, Ui()->MousePos());
	}
	return Text.m_Label.c_str();
}

// TClient
void CTooltips::SetFadeTime(const void *pId, float Time)
{
	uintptr_t Id = reinterpret_cast<uintptr_t>(pId);
	const auto Iter = m_Tooltips.find(Id);
	if(Iter != m_Tooltips.end())
	{
		Iter->second.m_FadeTime = Time;
	}
}

void CTooltips::DoToolTip(const void *pId, const CUIRect *pNearRect, const char *pText, float WidthHint)
{
	const bool Small = SettingsPageActive();
	DoToolTip(pId, pNearRect, pText, WidthHint, Small ? ResolveSettingsSmallFontSize(QmUiScaleFactor(g_Config.m_QmUiScale)) : ui_token::tooltip::FONT_SIZE, Small, Small);
}

void CTooltips::DoToolTipForRect(const void *pId, const CUIRect *pNearRect, const char *pText, float WidthHint)
{
	const bool Small = SettingsPageActive();
	DoToolTip(pId, pNearRect, pText, WidthHint, Small ? ResolveSettingsSmallFontSize(QmUiScaleFactor(g_Config.m_QmUiScale)) : ui_token::tooltip::FONT_SIZE, Small, true);
}

void CTooltips::DoToolTipDelayed(const void *pId, const CUIRect *pNearRect, const char *pText, float WidthHint)
{
	const bool Small = SettingsPageActive();
	DoToolTip(pId, pNearRect, pText, WidthHint, Small ? ResolveSettingsSmallFontSize(QmUiScaleFactor(g_Config.m_QmUiScale)) : ui_token::tooltip::FONT_SIZE, false, false);
}

void CTooltips::DoToolTipForRectDelayed(const void *pId, const CUIRect *pNearRect, const char *pText, float WidthHint)
{
	const bool Small = SettingsPageActive();
	DoToolTip(pId, pNearRect, pText, WidthHint, Small ? ResolveSettingsSmallFontSize(QmUiScaleFactor(g_Config.m_QmUiScale)) : ui_token::tooltip::FONT_SIZE, false, true);
}

void CTooltips::DoToolTipForRectForced(const void *pId, const CUIRect *pNearRect, const char *pText, float WidthHint)
{
	const bool Small = SettingsPageActive();
	DoToolTip(pId, pNearRect, pText, WidthHint, Small ? ResolveSettingsSmallFontSize(QmUiScaleFactor(g_Config.m_QmUiScale)) : ui_token::tooltip::FONT_SIZE,
		false, true, false, false, nullptr, EQmTooltipPlacement::AUTO, true);
}

void CTooltips::DoToolTipWithImage(const void *pId, const CUIRect *pNearRect, const char *pText, const std::shared_ptr<const STooltipImage> &pImage, float WidthHint)
{
	const bool Small = SettingsPageActive();
	DoToolTip(pId, pNearRect, pText, WidthHint, Small ? ResolveSettingsSmallFontSize(QmUiScaleFactor(g_Config.m_QmUiScale)) : ui_token::tooltip::FONT_SIZE,
		false, true, false, false, nullptr, EQmTooltipPlacement::AUTO, false, pImage);
}

void CTooltips::DoToolTipFromSide(const void *pId, const CUIRect *pNearRect, const char *pText, EQmTooltipPlacement Placement, float WidthHint)
{
	// 侧向布局只用于普通气泡；设置页的紧凑提示保持即时小字，不引入方向差异。
	const bool Small = SettingsPageActive();
	DoToolTip(pId, pNearRect, pText, WidthHint, Small ? ResolveSettingsSmallFontSize(QmUiScaleFactor(g_Config.m_QmUiScale)) : ui_token::tooltip::FONT_SIZE,
		Small, Small, false, false, nullptr, Small ? EQmTooltipPlacement::AUTO : Placement);
}

void CTooltips::DoInfoToolTipForRect(const void *pId, const CUIRect *pNearRect, const char *pText, float WidthHint, float FontSize)
{
	const bool Small = SettingsPageActive();
	DoToolTip(pId, pNearRect, pText, WidthHint, Small ? ResolveSettingsSmallFontSize(QmUiScaleFactor(g_Config.m_QmUiScale)) : FontSize, Small, true, true);
}

void CTooltips::DoSmallToolTip(const void *pId, const CUIRect *pNearRect, const char *pText, float FontSize, float WidthHint)
{
	const bool Small = SettingsPageActive();
	// 未显式给字号时与普通气泡走同一套解析：设置页取紧凑小字，页面外取 tooltip 令牌。
	// 以前设置页里直接吃调用点的默认值 12，比同页其它气泡明显大一号。
	const float ResolvedFontSize = FontSize > 0.0f ? FontSize : (Small ? ResolveSettingsSmallFontSize(QmUiScaleFactor(g_Config.m_QmUiScale)) : ui_token::tooltip::FONT_SIZE);
	DoToolTip(pId, pNearRect, pText, WidthHint, Small ? ResolvedFontSize : ui_token::tooltip::FONT_SIZE, Small, true, true);
}

void CTooltips::DoConfigToolTip(const void *pId, const CUIRect *pNearRect, const void *pValue, const void *pSecondValue)
{
	if(Ui()->RenderOnly() || pId == nullptr)
		return;
	const bool Small = SettingsPageActive();
	if(Small)
	{
		DoSettingsToolTipForConfig(pId, pNearRect, pValue, nullptr, pSecondValue);
		return;
	}
	RecordSource(pId, *pNearRect);
	if(!Ui()->MouseHovered(pNearRect))
		return;
	const char *pCommand = QmUiConfigCommand(g_Config, pValue);
	const char *pSecondCommand = QmUiConfigCommand(g_Config, pSecondValue);
	if(pCommand == nullptr && pSecondCommand == nullptr)
		return;
	m_ConfigHints[reinterpret_cast<uintptr_t>(pId)].SetCommands(pCommand, pSecondCommand);
	DoToolTip(pId, pNearRect, nullptr, -1.0f, ui_token::tooltip::FONT_SIZE, false, true, false, true);
}

void CTooltips::DoSettingsToolTipForConfig(const void *pId, const CUIRect *pRect, const void *pConfigValue, const CUIRect *pAnchor, const void *pSecondConfigValue, const char *pSwitchLabel)
{
	if(Ui()->RenderOnly() || pId == nullptr || !SettingsPageActive())
		return;
	RecordSource(pId, *pRect);
	if(!Ui()->MouseHovered(pRect))
		return;
	if(!m_ConfigHelpInitialized)
	{
		if(ConfigManager() == nullptr)
			return;
		// 配置变量由 ConfigManager 持有，其生命周期覆盖客户端组件；只收集一次。
		ConfigManager()->PossibleConfigVariables("", CFGFLAG_CLIENT, [](const SConfigVariable *pVariable, void *pUser) {
			auto &Help = *static_cast<decltype(m_ConfigHelp) *>(pUser);
			const void *pValue = nullptr;
			switch(pVariable->m_Type)
			{
			case SConfigVariable::VAR_INT:
				pValue = static_cast<const SIntConfigVariable *>(pVariable)->m_pVariable;
				break;
			case SConfigVariable::VAR_COLOR:
				pValue = static_cast<const SColorConfigVariable *>(pVariable)->m_pVariable;
				break;
			case SConfigVariable::VAR_STRING:
				pValue = static_cast<const SStringConfigVariable *>(pVariable)->m_pStr;
				break;
			}
			Help.emplace(pValue, pVariable); }, &m_ConfigHelp);
		m_ConfigHelpInitialized = true;
	}
	const char *pCommand = QmUiConfigCommand(g_Config, pConfigValue);
	const char *pSecondCommand = QmUiConfigCommand(g_Config, pSecondConfigValue);
	if(pCommand == nullptr && pSecondCommand == nullptr)
		return;
	m_ConfigHints[reinterpret_cast<uintptr_t>(pId)].SetCommands(pCommand, pSecondCommand);
	auto Iter = m_ConfigHelp.find(pConfigValue);
	if(Iter == m_ConfigHelp.end())
		Iter = m_ConfigHelp.find(pSecondConfigValue);
	const char *pKey = nullptr;
	if(Iter != m_ConfigHelp.end())
	{
		const SConfigVariable &Variable = *Iter->second;
		pKey = Variable.m_pHelpLocalizeKey != nullptr ? Variable.m_pHelpLocalizeKey : Variable.m_pHelp;
	}
	const float FontSize = ResolveSettingsSmallFontSize(QmUiScaleFactor(g_Config.m_QmUiScale));
	// 设置页配置说明一律「可读宽度 + 自动换行」：WidthHint 传 -1 表示随字号缩放的阅读行宽，
	// 绝不退化成行矩形/控件宽度（长说明必须换行成多行，见 QmResolveTooltipText）。
	const char *pHelp = pKey != nullptr ? Localize(pKey) : nullptr;
	if(pSwitchLabel != nullptr && pCommand != nullptr && Iter != m_ConfigHelp.end() && Iter->second->m_Type == SConfigVariable::VAR_INT)
	{
		const auto &Variable = *static_cast<const SIntConfigVariable *>(Iter->second);
		if(Variable.m_Min == 0 && Variable.m_Max == 1)
			pHelp = ui_switch_tip::Fallback(pCommand, pKey, pSwitchLabel, pHelp);
	}
	DoToolTip(pId, pRect, pHelp, -1.0f, FontSize, true, true, true, true, pAnchor);
}

void CTooltips::DoToolTip(const void *pId, const CUIRect *pNearRect, const char *pText, float WidthHint, const float FontSize, const bool SmallInstant, const bool HoverByRect, const bool Immediate, const bool Fallback, const CUIRect *pAnchor, const EQmTooltipPlacement Placement, const bool ForceHover, const std::shared_ptr<const STooltipImage> &pImage)
{
	if(Ui()->RenderOnly())
		return;
	// 手机触控没有 hover，触摸点停在哪都会让“悬浮提示”变成一块常驻黑框；
	// 触控界面的信息应直接写在控件上，不在移动端渲染 tooltip。
	if(QmUiMobilePlatform())
		return;
	const uintptr_t Id = reinterpret_cast<uintptr_t>(pId);
	const auto [Entry, WasInserted] = m_Tooltips.try_emplace(Id);
	CTooltip &Tooltip = Entry->second;
	if(!WasInserted && !QmTooltipMayUpdate(Tooltip, m_Frame, Fallback, Tooltip.m_OnScreen && QmTooltipHovered(Tooltip, *Ui()), pAnchor != nullptr))
		return;
	const CUIRect *pClip = Ui()->IsClipped() ? Ui()->ClipArea() : nullptr;
	QmTooltipRecordSource(Tooltip, m_Frame, *pNearRect, pClip, Ui()->MousePos());
	if(pNearRect->w <= 0.0f || pNearRect->h <= 0.0f)
		return;
	auto Hint = m_ConfigHints.find(Id);
	if(Hint == m_ConfigHints.end())
	{
		if(const char *pCommand = QmUiConfigCommand(g_Config, pId); pCommand != nullptr)
		{
			Hint = m_ConfigHints.try_emplace(Id).first;
			Hint->second.SetCommands(pCommand);
		}
	}
	const bool HasConfigHint = Hint != m_ConfigHints.end();
	if(HasConfigHint)
	{
		// 专属说明只对当前帧有效，选项条件或页面改变后不沿用上一帧的文案。
		if(!QmTooltipRegistered(Tooltip, m_Frame))
			Hint->second.SetDescription("");
		if(Fallback)
			Hint->second.SetFallbackDescription(pText);
		else
			Hint->second.SetDescription(pText);
		const bool ShowCommands = SettingsPageActive() && g_Config.m_UiSettingsPage == CMenus::SETTINGS_SEARCH;
		pText = Hint->second.Text(ShowCommands);
	}
	const bool HasImage = pImage != nullptr && pImage->m_Texture.IsValid();
	if((pText == nullptr || pText[0] == '\0') && !HasImage)
	{
		QmTooltipRecordSource(Tooltip, m_Frame, *pNearRect, pClip, Ui()->MousePos(), false);
		return;
	}

	Tooltip.m_pId = pId;
	Tooltip.m_Rect = *pNearRect;
	Tooltip.m_Anchor = pAnchor != nullptr ? *pAnchor : *pNearRect;
	Tooltip.m_HasTextAnchor = pAnchor != nullptr;
	if(pText == nullptr)
		Tooltip.m_Text.clear();
	else if(Tooltip.m_Text != pText)
		Tooltip.m_Text = pText;
	Tooltip.m_pImage = pImage;
	Tooltip.m_FontSize = std::max(1.0f, FontSize);
	Tooltip.m_WidthHint = WidthHint;
	Tooltip.m_HoverByRect = HoverByRect || HasConfigHint;
	Tooltip.m_Immediate = Immediate;
	Tooltip.m_SmallInstant = SmallInstant;
	Tooltip.m_Fallback = Fallback;
	Tooltip.m_ForcedHover = ForceHover;
	Tooltip.m_Placement = Placement;
	Tooltip.m_RegisteredFrame = m_Frame;
	Tooltip.m_RegisteredContext = TooltipContext();
	Tooltip.m_FromPopup = Ui()->RenderingPopupMenus();
	Tooltip.m_OnScreen = QmTooltipHovered(Tooltip, *Ui());

	if(Tooltip.m_OnScreen)
		SetActiveTooltip(Tooltip);
}

namespace
{
	struct STooltipPreviewLayout
	{
		bool m_Visible = false;
		float m_Width = 0.0f;
		float m_Height = 0.0f;
		float m_Gap = 0.0f;
	};

	STooltipPreviewLayout ResolveTooltipPreview(const CTooltip &Tooltip, const CUIRect &Screen, float FontSize)
	{
		STooltipPreviewLayout Result;
		const STooltipImage *pImage = Tooltip.m_pImage.get();
		if(pImage == nullptr || !pImage->m_Texture.IsValid() || pImage->m_Width <= 0 || pImage->m_Height <= 0)
			return Result;
		const float UiScale = std::max(0.01f, FontSize / ui_token::tooltip::FONT_SIZE);
		const float MaxWidth = std::min(ui_token::tooltip::PREVIEW_MAX_WIDTH * UiScale, Screen.w * ui_token::tooltip::PREVIEW_MAX_SCREEN_WIDTH_RATIO);
		const float MinWidth = std::min(ui_token::tooltip::PREVIEW_MIN_WIDTH * UiScale, MaxWidth);
		float Width = std::clamp(static_cast<float>(pImage->m_Width), MinWidth, MaxWidth);
		float Height = Width * static_cast<float>(pImage->m_Height) / static_cast<float>(pImage->m_Width);
		const float MaxHeight = Screen.h * ui_token::tooltip::PREVIEW_MAX_SCREEN_HEIGHT_RATIO;
		if(Height > MaxHeight)
		{
			Height = MaxHeight;
			Width = Height * static_cast<float>(pImage->m_Width) / static_cast<float>(pImage->m_Height);
		}
		if(Width <= 0.0f || Height <= 0.0f)
			return Result;
		Result.m_Visible = true;
		Result.m_Width = Width;
		Result.m_Height = Height;
		Result.m_Gap = ui_token::tooltip::PREVIEW_GAP * UiScale;
		return Result;
	}
} // namespace

void CTooltips::OnRender()
{
	const uint64_t Frame = m_Frame++;
	// 来源条目会长期留在缓存里；预览纹理只在登记帧由来源持有，
	// 否则关闭弹层后单个工具提示缓存会让纹理永远无法释放。
	for(auto &Entry : m_Tooltips)
	{
		CTooltip &Cached = Entry.second;
		if(Cached.m_RegisteredFrame != Frame)
			Cached.m_pImage.reset();
	}
	const double Now = time_get() / static_cast<double>(time_freq());
	const auto Context = TooltipContext();
	if(!m_Context || *m_Context != Context)
	{
		ResetPresentation();
		m_Context = Context;
	}
	// 弹窗打开时指针被弹窗接管，但弹窗自己的控件提示仍要显示：
	// 只有当指针既不在任何弹窗内、又被弹窗阻断时才清空。
	const bool PointerBlocked = Ui()->PointerInputBlocked() && !Ui()->MouseInsideOpenPopupMenu();
	if(!Ui()->Enabled() || PointerBlocked || (Ui()->DirectTouchInput() && !Ui()->TouchInputActive()))
	{
		ClearActiveTooltip();
		return;
	}

	const bool LabelHintActive = QmTooltipActive(m_CardLabelHint, Frame, Context, *Ui());
	const CTooltip *pTarget = m_ActiveTooltip && QmTooltipActive(m_ActiveTooltip->get(), Frame, Context, *Ui()) ? &m_ActiveTooltip->get() : nullptr;
	if(pTarget == nullptr && LabelHintActive)
		pTarget = &m_CardLabelHint;
	if(pTarget != nullptr)
	{
		// 只处理本帧最终目标，保留专属帮助和配置命令，再补充当前标签的括号说明。
		if(m_HoverState.Update(*pTarget, Now) < 0.0f)
			return;
		m_DisplayTooltip = *pTarget;
		if(LabelHintActive && m_DisplayTooltip.m_Text.find(m_CardLabelHint.m_Text) == std::string::npos)
		{
			m_DisplayTooltip.m_Text += '\n';
			m_DisplayTooltip.m_Text += m_CardLabelHint.m_Text;
		}
	}
	else
	{
		m_ActiveTooltip.reset();
		const auto Source = m_Tooltips.find(reinterpret_cast<uintptr_t>(m_DisplayTooltip.m_pId));
		const CTooltip *pSource = m_DisplayTooltip.m_pId != nullptr && m_DisplayTooltip.m_pId == m_CardLabelHint.m_pId ? &m_CardLabelHint :
																 (Source != m_Tooltips.end() ? &Source->second : nullptr);
		if(!m_HoverState.Retain(Now, pSource, Frame))
		{
			ResetPresentation();
			return;
		}
	}

	const CTooltip &Tooltip = m_DisplayTooltip;
	const float VisibleSeconds = m_HoverState.VisibleSeconds(Now);
	const bool MotionEnabled = g_Config.m_QmUiMotionLevel > 0;
	const bool Animate = QmTooltipAnimate(Tooltip, MotionEnabled);
	const float SecondsFadeIn = !Animate || Tooltip.m_Immediate ? 0.0f : CQmTooltipHoverState::FADE_IN_SECONDS;
	const float FadeInAlpha = SecondsFadeIn > 0.0f ? std::min(VisibleSeconds / SecondsFadeIn, 1.0f) : 1.0f;
	const float AlphaFactor = FadeInAlpha * m_HoverState.RetainAlpha(Now, Animate);
	if(AlphaFactor <= 0.001f)
		return;
	CUiScopedGaussianBlur GaussianBlurScope(Ui(), AlphaFactor);

	// 尺寸唯一来源 ui_token::tooltip：设置页紧凑小字气泡是全局标准，
	// 普通气泡不再另写一套更大的字号/内边距/外边距/宽度。
	const float BaseFontSize = std::max(1.0f, Tooltip.m_FontSize);
	const CUIRect *pScreen = Ui()->Screen();
	const bool HasText = !Tooltip.m_Text.empty();
	const STooltipPreviewLayout Preview = ResolveTooltipPreview(Tooltip, *pScreen, BaseFontSize);
	const float PreviewHeight = Preview.m_Visible ? Preview.m_Height + (HasText ? Preview.m_Gap : 0.0f) : 0.0f;
	// 测量与绘制共用同一份排版事实：行宽、正文行数上限、是否画省略号都只在这里决定。
	const SQmTooltipTextFacts Facts = QmResolveTooltipText(*TextRender(), Tooltip.m_Text.c_str(), BaseFontSize, Tooltip.m_WidthHint, *pScreen, PreviewHeight);
	const SQmTooltipTextLayout &Layout = Facts.m_Layout;
	if((!HasText || Layout.m_VisibleLines <= 0) && !Preview.m_Visible)
		return;
	const float UiScale = Facts.m_UiScale;
	const float Margin = Facts.m_Margin;
	const float PreviewContentWidth = Preview.m_Visible ? Preview.m_Width + 2.0f * Facts.m_Padding : 0.0f;
	const vec2 ContentSize(HasText ? std::max(Layout.m_Size.x, PreviewContentWidth) : PreviewContentWidth,
		(HasText ? Layout.m_Size.y : 2.0f * Facts.m_Padding) + PreviewHeight);
	const CUIRect FixedRect = QmTooltipRect(Tooltip.m_Anchor, *pScreen, ContentSize, Margin, Tooltip.m_Placement);
	if(FixedRect.w <= 0.0f || FixedRect.h <= 0.0f)
		return;
	const CUIRect MovingRect = m_MotionState.Update(FixedRect, Now, MotionEnabled);
	// 贴在卡片左侧时，缩放支点落在贴卡片的一边，入场再向离开卡片的方向滑出一小段。
	const bool SidePlaced = QmTooltipSidePlaced(Tooltip, FixedRect);
	const vec2 ScalePivot = SidePlaced ? vec2(1.0f, 0.5f) : vec2(0.5f, 0.5f);
	CUIRect Rect = QmTooltipAnimatedRect(MovingRect, *pScreen, QmTooltipScale(VisibleSeconds, Animate), ScalePivot);
	if(SidePlaced)
		Rect.x += QmTooltipSidePopOffset(VisibleSeconds, Animate);
	const float Scale = QmTooltipTextScale(FixedRect, Rect);
	if(Scale <= 0.0f)
		return;

	const bool Subpixel = QmTooltipTextIsMoving(FixedRect, Rect);
	const CQmTooltipTextScope TextScope(*TextRender(), Subpixel);
	const float ImageTop = Facts.m_Padding;
	const vec2 TextPosition(Layout.m_Padding + Layout.m_TextOffsetX, Facts.m_Padding + PreviewHeight + Layout.m_TextOffsetY);
	int BodyGlyphCount = 1;
	if(HasText)
	{
		const CTextCursor Cursor = QmTooltipTextCursor({}, Facts.m_FontSize, Facts.m_WrapWidth, Facts.m_BodyMaxLines, Facts.m_LineSpacing);
		m_TextCache.Update(*TextRender(), Cursor, Tooltip.m_Text);
		BodyGlyphCount = m_TextCache.Index().Valid() ? m_TextCache.LayoutCursor().m_GlyphCount : 0;
	}
	// 正文一个字形都排不出来（行宽/字形异常把所有字都丢了）时整帧不出气泡：
	// 宁可没有提示，也不画一个只剩 … 或全空的说明框。
	if(HasText && BodyGlyphCount <= 0)
		return;

	if(GameClient() != nullptr && GameClient()->m_Menus.IsActive())
		Ui()->RefreshGaussianBlurFromCurrentBackbuffer();
	const SUiTheme Theme = ResolveConfiguredSecondaryPanelTheme();
	ColorRGBA Background = Theme.m_Surface;
	Background.a *= AlphaFactor;
	Rect.Draw(Background, IGraphics::CORNER_ALL, ui_token::tooltip::RADIUS * UiScale * Scale);

	const ITextRender::CScopedDrawCache SettingsText(*TextRender(), SettingsPageActive());
	STextContainerIndex EllipsisIndex;
	const STextContainerIndex *pCachedEllipsis = nullptr;
	if(HasText && QmTooltipDrawEllipsis(Facts, BodyGlyphCount))
		QmTooltipCreateText(*TextRender(), Layout, "…", TextPosition + vec2(0.0f, (Layout.m_VisibleLines - 1) * Layout.m_LineHeight), EllipsisIndex, true, &pCachedEllipsis, Subpixel);

	ColorRGBA TextColor = Theme.m_TextBody;
	TextColor.a *= AlphaFactor;
	ColorRGBA OutlineColor = TextRender()->DefaultTextOutlineColor();
	OutlineColor.a *= AlphaFactor;
	// 字形下伸部与描边可使用完整气泡内边距；动画只改变投影，不重新断行。
	const CUIRect ClipRect = Rect;
	Ui()->ClipEnable(&ClipRect);
	const auto Screen = Graphics()->GetScreen();
	if(Subpixel)
	{
		const CUIRect Projection = QmTooltipTextProjection({Screen.m_TopLeft.x, Screen.m_TopLeft.y, Screen.Width(), Screen.Height()}, FixedRect, Rect);
		Graphics()->MapScreen(Projection.x, Projection.y, Projection.x + Projection.w, Projection.y + Projection.h);
	}
	if(Preview.m_Visible)
	{
		const STooltipImage *pImage = Tooltip.m_pImage.get();
		const CUIRect ImageRect{FixedRect.x + (FixedRect.w - Preview.m_Width) * 0.5f, FixedRect.y + ImageTop, Preview.m_Width, Preview.m_Height};
		Graphics()->TextureSet(pImage->m_Texture);
		Graphics()->QuadsBegin();
		Graphics()->QuadsSetSubset(0.0f, 0.0f, 1.0f, 1.0f);
		Graphics()->SetColor(1.0f, 1.0f, 1.0f, AlphaFactor);
		const IGraphics::CQuadItem PreviewQuad(ImageRect.x, ImageRect.y, ImageRect.w, ImageRect.h);
		Graphics()->QuadsDrawTL(&PreviewQuad, 1);
		Graphics()->QuadsEnd();
		Graphics()->TextureClear();
	}
	if(HasText)
	{
		TextRender()->RenderTextContainer(m_TextCache.Index(), TextColor, OutlineColor, FixedRect.x + TextPosition.x, FixedRect.y + TextPosition.y);
		const auto &Marker = pCachedEllipsis ? *pCachedEllipsis : EllipsisIndex;
		if(Marker.Valid())
			TextRender()->RenderTextContainer(Marker, TextColor, OutlineColor, FixedRect.x, FixedRect.y);
	}
	if(Subpixel)
		Graphics()->MapScreen(Screen);
	Ui()->ClipDisable();
	TextRender()->DeleteTextContainer(EllipsisIndex);
}
