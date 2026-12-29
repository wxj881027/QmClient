// 请抬头享受阳光｜日子很好 我很我---------致咩子
/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "UiForms.h"

#include "QmIconSwap.h"
#include "QmPasswordIcon.h"
#include "QmTextSwap.h"
#include "SettingsPageLayout.h"
#include "UiButtons.h"
#include "UiFormLogic.h"
#include "UiMotion.h"
#include "UiSurface.h"
#include "UiSurfaceText.h"
#include "UiTheme.h"

#include <base/log.h>

#include <engine/graphics.h>
#include <engine/keys.h>
#include <engine/shared/config.h>
#include <engine/storage.h>

#include <game/client/QmUi/QmScroll.h>
#include <game/client/components/tooltips.h>
#include <game/client/lineinput.h>
#include <game/client/qm_icon.h>
#include <game/client/ui.h>
#include <game/client/ui_rect.h>
#include <game/localization.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace ui_widget
{

	namespace
	{
		// 表单外观共享父层显隐语义，不再把页面背景透明度乘入控件颜色。
		void DrawControlSurface(const IUiContext &Ctx, const CUIRect &Rect, ColorRGBA Fill, ColorRGBA Border, float Radius, float BorderWidth = 0.0f, int Corners = IGraphics::CORNER_ALL)
		{
			DrawRoundedSurface(Ctx, Rect, Ctx.m_pUi->ScaleControlAlpha(Fill), Ctx.m_pUi->ScaleControlAlpha(Border), Radius, BorderWidth, Corners);
		}

		void DrawTextFieldFocusBorder(const IUiContext &Ctx, const CUIRect &Rect, float Alpha);
		void DrawTextFieldFocusBorder(const IUiContext &Ctx, CLineInput *pInput, const CUIRect &Rect);
		void DrawTextFieldFocusBorder(const IUiContext &Ctx, CLineInput *pInput, const CUIRect &Rect, bool Multiline);
		void DrawTextFieldShell(const IUiContext &Ctx, const CUIRect &Rect, const ColorRGBA &Fill, int Corners, float Radius, const ColorRGBA *pBorderColorOverride = nullptr, float BorderWidthOverride = 1.0f);
		bool InputFieldFocusActive(const IUiContext &Ctx, CLineInput *pInput, const CUIRect &Rect, bool Multiline);

		SUiTheme ThemeFor(const IUiContext &Ctx)
		{
			return Ctx.m_pTheme != nullptr ? *Ctx.m_pTheme : Ctx.m_pUi != nullptr ? Ctx.m_pUi->QmControlTheme() :
												ResolveInputFallbackTheme();
		}

		uint64_t ToggleAnimationKey(const IUiContext &Ctx, const void *pId)
		{
			return BuildUiAnimNodeKey(Ctx.m_ScopeHash ^ 0x5A5Aull, reinterpret_cast<uint64_t>(pId));
		}

		CUiV2AnimationRuntime *ToggleAnimationRuntime(const IUiContext &Ctx)
		{
			return Ctx.m_pAnim != nullptr ? Ctx.m_pAnim : Ctx.m_pUi != nullptr ? Ctx.m_pUi->QmAnimationRuntime() :
											     nullptr;
		}

		float ReadToggleProgress(const IUiContext &Ctx, const void *pId, bool Value)
		{
			const float Default = Value ? 1.0f : 0.0f;
			CUiV2AnimationRuntime *pAnim = ToggleAnimationRuntime(Ctx);
			return pAnim != nullptr ? pAnim->GetValue(ToggleAnimationKey(Ctx, pId), EUiAnimProperty::POS_X, Default) : Default;
		}

		void WriteToggleProgress(const IUiContext &Ctx, const void *pId, float Progress)
		{
			// 拖拽必须在输入趟直接改写轨道值，下一次 DrawToggle 才不会用旧目标
			// 重新拉回弹簧；SetValue 同时取消正在播放的旧轨道。
			CUiV2AnimationRuntime *pAnim = ToggleAnimationRuntime(Ctx);
			if(pAnim != nullptr)
				pAnim->SetValue(ToggleAnimationKey(Ctx, pId), EUiAnimProperty::POS_X, std::clamp(Progress, 0.0f, 1.0f));
		}

		struct STogglePressState
		{
			bool m_Active = false;
			uint64_t m_Key = 0;
			vec2 m_PressPos = vec2(0.0f, 0.0f);
			float m_LastProgress = 0.0f;
			bool m_Dragging = false;
		};

		STogglePressState gs_TogglePressState;

		const STogglePressState *FindTogglePressState(const IUiContext &Ctx, const void *pId)
		{
			if(!gs_TogglePressState.m_Active || Ctx.m_pUi == nullptr || pId == nullptr)
				return nullptr;
			return gs_TogglePressState.m_Key == ToggleAnimationKey(Ctx, pId) ? &gs_TogglePressState : nullptr;
		}

		SInputFieldResult BuildInputFieldResult(const IUiContext &Ctx, CLineInput *pInput, bool Changed, bool WasActive, bool WasEmpty, bool Clearable)
		{
			const bool SubmitPressed = Ctx.m_pUi != nullptr && Ctx.m_pUi->HotkeyPressed(CUi::HOTKEY_ENTER);
			return ui_widget::BuildInputFieldResult(WasActive, pInput->IsActive(), Changed, SubmitPressed, WasEmpty, pInput->IsEmpty(), Clearable);
		}

		void DrawTextFieldShell(const IUiContext &Ctx, const CUIRect &Rect, const ColorRGBA &Fill, const int Corners, const float Radius, const ColorRGBA *pBorderColorOverride, const float BorderWidthOverride)
		{
			const SUiTheme Theme = ThemeFor(Ctx);
			ColorRGBA Border = pBorderColorOverride != nullptr ? *pBorderColorOverride : Theme.m_Border;
			if(pBorderColorOverride == nullptr)
			{
				Border.a = std::max(Border.a, 0.24f);
				Border = ResolveUiStaticBorder(Border);
			}
			const float BorderWidth = pBorderColorOverride != nullptr ? BorderWidthOverride : ResolveUiStaticBorderWidth(BorderWidthOverride);
			// 填充只铺在输入框矩形内；描边以矩形边线为中点向内外各扩一半，
			// 聚焦加粗时外缘与内缘同步变化，与非聚焦态的边框中点对齐。
			DrawControlSurface(Ctx, Rect, Fill, ui_token::color::COLOR_TRANSPARENT, Radius, 0.0f, Corners);
			if(BorderWidth > 0.0f && Border.a > 0.0f)
			{
				const ColorRGBA ScaledBorder = Ctx.m_pUi != nullptr ? Ctx.m_pUi->ScaleControlAlpha(Border) : Border;
				if(ScaledBorder.a > 0.0f)
				{
					// 居中描边一半压在输入框填充上、一半压在外层背景上；直接提交半透明描边时
					// 两种底色各混出不同颜色，看起来像内外双色圈。先在统一的当前表面上把
					// 描边合成为不透明色，再以 alpha=1 提交，整圈覆盖底层且颜色一致。
					const ColorRGBA RingColor = CompositeUiSurface(ScaledBorder, CUiScopedSurfaceText::CurrentSurface()).WithAlpha(1.0f);
					SRoundedSurfaceParams BorderParams;
					BorderParams.m_Radius = Radius;
					BorderParams.m_BorderWidth = BorderWidth;
					BorderParams.m_ShapeExpand = BorderWidth * 0.5f;
					BorderParams.m_BorderOnly = true;
					BorderParams.m_Corners = Corners;
					DrawRoundedSurface(Ctx, Rect, ui_token::color::COLOR_TRANSPARENT, RingColor, BorderParams);
				}
			}
		}

		bool NumericFieldTextIsInfinite(const char *pText)
		{
			const char *pTrimmed = str_utf8_skip_whitespaces(pText);
			char aTrimmed[32];
			str_copy(aTrimmed, pTrimmed);
			str_utf8_trim_right(aTrimmed);
			return str_comp(aTrimmed, "∞") == 0 || str_comp_nocase(aTrimmed, "inf") == 0 || str_comp_nocase(aTrimmed, "infinite") == 0;
		}

		void DrawTextFieldFocusBorder(const IUiContext &Ctx, const CUIRect &Rect, float Alpha)
		{
			if(Alpha <= 0.01f)
				return;

			const SUiTheme &Theme = ThemeFor(Ctx);
			ColorRGBA RingColor = Theme.m_FocusRing;
			RingColor.a *= Alpha;
			// 激活态直接把外壳边框画粗并换成强调色，不做外扩光圈。
			DrawControlSurface(Ctx, Rect, ResolveConfiguredInputSurface(), RingColor, ui_token::radius::BASE, Theme.m_FocusRingWidth);
		}

		void DrawTextFieldFocusBorder(const IUiContext &Ctx, CLineInput *pInput, const CUIRect &Rect)
		{
			DrawTextFieldFocusBorder(Ctx, pInput, Rect, false);
		}

		void DrawTextFieldFocusBorder(const IUiContext &Ctx, CLineInput *pInput, const CUIRect &Rect, bool Multiline)
		{
			if(Ctx.m_pAnim == nullptr)
				return;
			const float TargetAlpha = InputFieldFocusActive(Ctx, pInput, Rect, Multiline) ? 1.0f : 0.0f;
			const float Alpha = AnimateStateValue(Ctx, pInput, EUiAnimProperty::ALPHA, TargetAlpha, ui_token::motion::INPUT_FOCUS_RING);
			DrawTextFieldFocusBorder(Ctx, Rect, Alpha);
		}

		bool InputFieldFocusActive(const IUiContext &Ctx, CLineInput *pInput, const CUIRect &Rect, bool Multiline)
		{
			if(Ctx.m_pUi == nullptr || pInput == nullptr)
				return false;

			bool Active = pInput->IsActive() || Ctx.m_pUi->IsActiveItem(pInput);
			const bool MousePressed = Ctx.m_pUi->MouseButton(0) || Ctx.m_pUi->MouseButton(1);
			// 指针判定用控件外观语义：设置卡片的出图趟是 RenderOnly 的内容 DRAW 回放，
			// MouseHovered 在那里恒为 false，按住鼠标时会把聚焦态误判成失焦。
			if(!Multiline && MousePressed && !Ctx.m_pUi->VisualSurfaceHovered(&Rect))
				Active = false;
			if(!Active && Ctx.m_pUi->HotItem() == pInput && Ctx.m_pUi->MouseButton(0))
				Active = true;
			if(!Multiline && Ctx.m_pUi->HotkeyPressed(CUi::HOTKEY_ENTER))
				Active = false;
			return Active;
		}

		// 显隐过渡的两套驱动：
		// - 形变档用弹簧（300/32，ζ≈0.92，稳定约 0.26s），帧条本身有"呼吸"感，弹性合适；
		// - 淡化档改用 EASE_IN_OUT 补间：弹簧是快起步，交叉淡化在头几帧就把两个字形
		//   同时推上台，观感就是"突兀地糊一下"；补间两头慢、中间快，起步不动声色。
		constexpr SUiSpringConfig PASSWORD_ICON_SPRING{1.0f, 300.0f, 32.0f, 0.01f, 0.05f};
		constexpr float PASSWORD_ICON_FADE_SEC = 0.24f;

		void DrawInputFieldIconGlyph(const IUiContext &Ctx, const CUIRect &Rect, const char *pIcon, float FontSize, const ColorRGBA &Color);

		constexpr float INPUT_ICON_FONT_RATIO = 0.58f * 0.8f;

		void DrawInputFieldIcon(const IUiContext &Ctx, const CUIRect &Rect, const char *pIcon, const ColorRGBA &Color, const int QmIcon = -1, const void *pAnimationId = nullptr)
		{
			const bool HasQmIcon = QmIcon >= 0 && QmIcon < static_cast<int>(EQmIcon::COUNT);
			if((pIcon == nullptr && !HasQmIcon) || Rect.w <= 0.0f || Rect.h <= 0.0f || Ctx.m_pUi == nullptr)
				return;
			// 输入框图标的两档字号：带语义图标沿用 0.58×0.8 倍方框，纯字形图标用 0.65。
			// 静止态、交叉淡化、形变帧条三条路径必须共用同一个值——字号不一致时，
			// 同一帧里重复绘制的第二层会变成「大一圈的影子」。
			const float IconFontSize = std::min(Rect.w, Rect.h) * (HasQmIcon ? INPUT_ICON_FONT_RATIO : 0.65f);
			const bool IsEyeMorphIcon = QmIcon == static_cast<int>(EQmIcon::EYE) || QmIcon == static_cast<int>(EQmIcon::EYE_OFF);
			if(IsEyeMorphIcon && pAnimationId != nullptr && Ctx.m_pUi != nullptr && g_Config.m_QmUiMotionLevel > 0)
			{
				// 设置卡片的内容趟是在 BeginBackgroundRender(true) 里画的，而
				// SettingsUiContext 见到 RenderOnly() 就会把 m_pAnim 置空——照字面用
				// Ctx.m_pAnim 会让这段动画在设置页永远不执行（点一下只看到瞬切）。
				// 与 DrawToggle/DrawButtonSurface 一致：回退到 CUi 的全局运行时。
				CUiV2AnimationRuntime *pAnim = Ctx.m_pAnim != nullptr ? Ctx.m_pAnim : Ctx.m_pUi->QmAnimationRuntime();
				const uint64_t NodeKey = BuildUiAnimNodeKey(Ctx.m_ScopeHash ^ 0xE1E0A11ull, reinterpret_cast<uint64_t>(pAnimationId));
				const float Target = QmIcon == static_cast<int>(EQmIcon::EYE_OFF) ? 1.0f : 0.0f;
				const bool WantMorph = qm_password_icon::ResolveStyle(g_Config.m_QmUiPasswordIconStyle) == qm_password_icon::STYLE_MORPH;
				// 只有真实出图趟推进轨道，测量/纯背景趟只读当前值：一帧内被画多次时，
				// 每次都必须拿到同一个进度，否则两层会停在相邻的两帧上。
				const bool DrawPass = !Ctx.m_pUi->AnimationsBlocked();
				const float Progress = pAnim == nullptr ? Target :
						       !DrawPass ?
									  std::clamp(pAnim->GetValue(NodeKey, EUiAnimProperty::SCALE, Target), 0.0f, 1.0f) :
						       WantMorph ?
									  std::clamp(ResolveUiAnimSpringValue(*pAnim, NodeKey, EUiAnimProperty::SCALE, Target, PASSWORD_ICON_SPRING, 2), 0.0f, 1.0f) :
									  std::clamp(ResolveUiAnimValue(*pAnim, NodeKey, EUiAnimProperty::SCALE, Target, PASSWORD_ICON_FADE_SEC, EEasing::EASE_IN_OUT), 0.0f, 1.0f);
				// 形态只由「样式 + 轨道是否活跃」决定，不看这是第几趟绘制：卡片内容会被
				// 画进多个渲染目标，只要两层画的不是同一种图，就必然叠出重影。两趟共用
				// IconFontSize，所以即便重复绘制也完全重合。
				if(pAnim != nullptr && pAnim->HasActiveAnimation(NodeKey, EUiAnimProperty::SCALE))
				{
					// 有资产走烘焙帧条，否则回落交叉淡化；与设置卡片折叠箭头共用
					// ui_widget::DrawIconSwap，避免两处各写一套过渡。
					ui_widget::DrawIconSwap(Ctx, Rect, EQmIconSwapPair::EYE, IconFontSize, Progress, Color);
					return;
				}
			}
			// 传入 Qm 图标时优先用注册表码位绘制：输入框尾部动作因此能直接使用
			// Phosphor 字形（如正则的 asterisk），不必为每个语义再补一份 FontIcons 常量。
			if(HasQmIcon)
			{
				const int Codepoint = CQmIconRegistry::Codepoint(static_cast<EQmIcon>(QmIcon));
				if(Codepoint != 0)
				{
					char aGlyph[5];
					const int Length = str_utf8_encode(aGlyph, Codepoint);
					aGlyph[Length] = '\0';
					DrawInputFieldIconGlyph(Ctx, Rect, aGlyph, IconFontSize, Color);
					return;
				}
			}
			if(pIcon == nullptr)
				return;
			DrawInputFieldIconGlyph(Ctx, Rect, pIcon, IconFontSize, Color);
		}

		// 统一用 DoLabel 画输入框内图标：字号由调用方给定，取色直接用调用方颜色，
		// 与 DrawQmIcon 的全局图标色管线隔离——输入框里的图标应与框内文字同色。
		void DrawInputFieldIconGlyph(const IUiContext &Ctx, const CUIRect &Rect, const char *pIcon, const float FontSize, const ColorRGBA &Color)
		{
			if(Ctx.m_pUi == nullptr || pIcon == nullptr)
				return;
			ITextRender *pTextRender = Ctx.m_pUi->TextRender();
			const ColorRGBA PreviousColor = pTextRender->GetTextColor();
			const ColorRGBA PreviousOutlineColor = pTextRender->GetTextOutlineColor();
			const ColorRGBA PreviousSelectionColor = pTextRender->GetTextSelectionColor();
			const unsigned PreviousFlags = pTextRender->GetRenderFlags();
			const EFontPreset PreviousPreset = pTextRender->GetFontPreset();
			pTextRender->TextColor(Color);
			pTextRender->SetFontPreset(EFontPreset::ICON_FONT);
			pTextRender->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_OVERSIZE);
			Ctx.m_pUi->DoLabel(&Rect, pIcon, FontSize, TEXTALIGN_MC);
			pTextRender->SetRenderFlags(PreviousFlags);
			pTextRender->SetFontPreset(PreviousPreset);
			pTextRender->TextOutlineColor(PreviousOutlineColor);
			pTextRender->TextSelectionColor(PreviousSelectionColor);
			pTextRender->TextColor(PreviousColor);
		}

	} // namespace

	SInputFieldResult InputField(const IUiContext &Ctx, CLineInput *pInput, const CUIRect &Rect, const SInputFieldOptions &Options, SInputFieldLayout *pLayout)
	{
		if(Ctx.m_pUi == nullptr || pInput == nullptr)
			return {};
		if(Options.m_ProcessInput)
			pInput->SetUndoEnabled(true);
		Ctx.m_pUi->DoConfigTooltip(pInput, &Rect, pInput->GetString());

		const bool WasActive = pInput->IsActive();
		const bool WasEmpty = pInput->IsEmpty();
		const bool Search = Options.m_Mode == EInputFieldMode::SEARCH;
		const bool HasIcon = Options.m_pLeadingIcon != nullptr || Search;
		const bool HasTrailingAction = Options.m_pTrailingActionId != nullptr && Options.m_pTrailingActionIcon != nullptr;
		const bool InlineTrailingText = Options.m_InlineTrailingText && Options.m_pTrailingText != nullptr && Options.m_pTrailingText[0] != '\0';
		// 尾部动作与清除叉默认二选一；搜索框显式开启共存，尾部动作占最右端，
		// 清除叉在它左侧。密码框等旧调用保持原来的单按钮外观。
		// 不可交互（只读、弹层打开、拖拽占用输入）时连槽位都不保留：
		// 画出叉却点不动比没有叉更像坏控件。
		const bool Clearable = Options.m_Clearable && Options.m_ProcessInput &&
				       (Options.m_AllowClearWithTrailingAction || !HasTrailingAction);
		const int64_t NowNs = time_get_nanoseconds().count();
		const bool UndoClear = Clearable && pInput->ResolveClearAction(NowNs) == CLineInput::EClearAction::UNDO;
		const float TrailingWidth = HasTrailingAction ? std::max(Options.m_TrailingWidth, Rect.h) : Options.m_TrailingWidth;
		// 字号只允许「调用方给定」或「行高兜底」二者之一；以前是 min(给定, 0.8h*0.8)，
		// 双 0.8 叠加会把正文压到 0.64 行高，行高一大文字就偏小。
		// 输入框的内边距（PadX / IconTextGap）与文字绘制共用这一个字号，测量与绘制
		// 不会各拿一套字号；调用方没给字号时按 Ctx.m_UiScale 走与其他控件同一条夹取。
		const float FontSize = Options.m_FontSize > 0.0f ? std::min(Options.m_FontSize, Rect.h * CUi::ms_FontmodHeight) :
								   Rect.h * CUi::ms_FontmodHeight * ui_token::control::ICON_INK_RATIO;
		const float BodySize = FontSize > 0.0f ? FontSize : ui_token::control::BodySizeFromScale(Ctx.m_UiScale);
		const float ActionSlotHeight = Options.m_ActionSlotHeight > 0.0f ? Options.m_ActionSlotHeight :
										   (Options.m_Mode == EInputFieldMode::MULTILINE ? std::max(18.0f * std::max(Ctx.m_UiScale, 0.1f), BodySize / CUi::ms_FontmodHeight) : 0.0f);
		const SInputFieldLayout Layout = ResolveInputFieldLayout(Rect, HasIcon, Clearable, Ctx.m_UiScale, InlineTrailingText ? 0.0f : TrailingWidth, BodySize, Options.m_MinTextWidth, ActionSlotHeight);
		if(pLayout != nullptr)
			*pLayout = Layout;
		const bool ShowClear = Layout.m_ClearRect.w > 0.0f &&
				       (QmInputFieldClearVisible(pInput->IsEmpty(), WasActive, WasEmpty) || UndoClear);
		const float ClearAlpha = Clearable ? AnimateStateValue(Ctx, pInput->GetClearButtonId(), EUiAnimProperty::ALPHA, ShowClear ? 1.0f : 0.0f, ui_token::motion::HOVER_FADE) : 0.0f;
		// 编辑框始终拿整块内容框：DoEditBox 自己按行高垂直居中，光标高度按字号算，
		// 若把矩形收成「正文框」会把光标上沿裁掉 1~2px（选区同理）。PadY 只参与
		// 行高构成与内联文字排版，不做为编辑框矩形，避免用内边距去裁字形。
		CUIRect TextRect = Layout.m_ContentRect;
		CUIRect TrailingRect = Layout.m_TrailingRect;
		if(InlineTrailingText)
		{
			const char *pDisplayText = pInput->GetDisplayedString();
			const float TextWidth = Ctx.m_pUi->TextRender()->TextWidth(FontSize, pDisplayText);
			const float TrailingTextWidth = Ctx.m_pUi->TextRender()->TextWidth(FontSize * ui_token::control::SUFFIX_RATIO, Options.m_pTrailingText);
			const SInlineTrailingTextLayout InlineLayout = ResolveInlineTrailingTextLayout(TextRect, TextWidth, TrailingTextWidth, Ctx.m_UiScale);
			TextRect = InlineLayout.m_TextRect;
			TrailingRect = InlineLayout.m_TrailingRect;
		}
		const int TextAlign = InlineTrailingText ? TEXTALIGN_MR : ResolveInputFieldTextAlign(Options);
		const bool RenderOnly = Ctx.m_pUi->RenderOnly();
		const bool ProcessInput = Options.m_ProcessInput && !RenderOnly;
		const ColorRGBA PlateColor = ResolveConfiguredInputSurface(Options.m_ProcessInput);
		CUiScopedSurfaceText SurfaceText(Ctx.m_pUi->TextRender(), PlateColor);
		// 激活态边框单层绘制：颜色与粗细随聚焦动画在常规边框与强调色环之间过渡，
		// 不再叠加第二层描边——半透明强调环叠在常规边框上会让灰边透出（叠色）。
		// 聚焦描边必须算在真正出图的那趟：设置卡片的内容是在 RenderOnly 的 DRAW 回放里出图，
		// 预布局输入趟的圆角面会被 DrawingSuppressed 吃掉，只看 ProcessInput 就永远画不出描边。
		float FocusAlpha = 0.0f;
		const bool FocusPaintPass = Options.m_ProcessInput && !Ctx.m_pUi->MeasurementOnly() && !Ctx.m_pUi->DrawingSuppressed();
		CUiV2AnimationRuntime *pFocusAnim = Ctx.m_pAnim != nullptr ? Ctx.m_pAnim : Ctx.m_pUi->QmAnimationRuntime();
		if(FocusPaintPass && pFocusAnim != nullptr)
		{
			const bool FocusActive = InputFieldFocusActive(Ctx, pInput, Layout.m_ShellRect, Options.m_Mode == EInputFieldMode::MULTILINE);
			const uint64_t FocusKey = BuildUiAnimNodeKey(Ctx.m_ScopeHash, reinterpret_cast<uint64_t>(pInput));
			const float FocusTarget = FocusActive ? 1.0f : 0.0f;
			// 同一帧可能重复出图：只让真实出图的趟推进轨道，其余趟只读当前进度。
			FocusAlpha = Ctx.m_pUi->AnimationsBlocked() ?
					     pFocusAnim->GetValue(FocusKey, EUiAnimProperty::ALPHA, FocusTarget) :
					     pFocusAnim->ResolveTargetValue(FocusKey, EUiAnimProperty::ALPHA, FocusTarget, ui_token::motion::INPUT_FOCUS_RING);
		}
		// 单行输入框 = 胶囊：外壳按行高取圆角（默认夹在 radius::CARD，FullPill 取完整半高），
		// 与列表胶囊行同一族；多行编辑器保持 radius::BASE 方角（首个/末个可见行
		// 贴着矩形边，胶囊会把正文的首尾行切掉一角）。
		float ShellRadius = ResolveInputCapsuleRadius(Layout.m_ShellRect, Options.m_FullPill);
		if(Options.m_Mode == EInputFieldMode::MULTILINE)
			ShellRadius = ui_token::radius::BASE;
		else if(Options.m_ShellRadius >= 0.0f)
			ShellRadius = std::min(std::max(0.0f, Layout.m_ShellRect.h) * 0.5f, Options.m_ShellRadius);
		// 激活态光晕：外壳描边之外再铺两层光晕（内窄而亮、外宽而淡）。
		// 光晕与焦点描边共用同一个判定与同一条淡入轨道，所以**任何**输入框聚焦都发光：
		// 同一张卡片里搜索框、排除框、服务器地址框并排时，焦点落在哪个框上，哪个框就亮——
		// 只给 SEARCH 模式发光会让地址框看起来"点了没反应"，就像它不是一个输入框。
		// 开关在「图像 → 视觉效果 → 界面主题」里（qm_ui_focus_glow）：关掉只影响光晕，
		// 焦点描边照旧，玩家不会因为关掉效果而失去焦点提示。
		// 必须画在外壳之前：光晕最亮处贴着外壳边缘，外壳随后盖住内侧那一半，
		// 剩下的才是「从边缘向外散开」的光，而不是盖在填充上的一层雾。
		if(FocusPaintPass && FocusAlpha > 0.01f && !Ctx.m_pUi->MeasurementOnly())
		{
			const SUiTheme Theme = ThemeFor(Ctx);
			// 浅色卡片上的光晕按表面亮度再压一档：白底上 0.22 的强调色淡光已经接近
			// 参考设计里"贴着边框的一圈淡光"，深底上则保持令牌原强度。
			const float GlowScale = ResolveUiSurfaceGlowScale(Theme.m_Surface);
			const bool GlowEnabled = Options.m_FocusGlow && g_Config.m_QmUiFocusGlow != 0;
			for(const SInputFocusGlowLayer &Layer : ResolveInputFocusGlowLayers(Layout.m_ShellRect, FocusAlpha, GlowEnabled))
			{
				if(Layer.m_Alpha <= 0.004f || Layer.m_Spread <= 0.0f)
					continue;
				SRoundedGlowParams GlowParams;
				GlowParams.m_Radius = ShellRadius;
				GlowParams.m_Spread = Layer.m_Spread;
				GlowParams.m_Falloff = Layer.m_Falloff;
				GlowParams.m_Corners = Options.m_Corners;
				DrawRoundedSurfaceGlow(Ctx, Layout.m_ShellRect, Ctx.m_pUi->ScaleControlAlpha(Theme.m_FocusRing.WithAlpha(Layer.m_Alpha * GlowScale)), GlowParams);
			}
		}
		if(!Ctx.m_pUi->MeasurementOnly() && FocusAlpha > 0.01f)
		{
			const SUiTheme Theme = ThemeFor(Ctx);
			ColorRGBA NormalBorder = Theme.m_Border;
			NormalBorder.a = UiStaticBordersEnabled() ? std::max(NormalBorder.a, 0.24f) : 0.0f;
			const float IdleBorderWidth = UiStaticBordersEnabled() ? 1.0f : 0.0f;
			const float T = FocusAlpha;
			const ColorRGBA FocusBorder{
				NormalBorder.r + (Theme.m_FocusRing.r - NormalBorder.r) * T,
				NormalBorder.g + (Theme.m_FocusRing.g - NormalBorder.g) * T,
				NormalBorder.b + (Theme.m_FocusRing.b - NormalBorder.b) * T,
				NormalBorder.a + (Theme.m_FocusRing.a - NormalBorder.a) * T};
			const float BorderWidth = IdleBorderWidth + T * (Theme.m_FocusRingWidth - IdleBorderWidth);
			DrawTextFieldShell(Ctx, Layout.m_ShellRect, PlateColor, Options.m_Corners, ShellRadius, &FocusBorder, BorderWidth);
		}
		else if(!Ctx.m_pUi->MeasurementOnly())
		{
			DrawTextFieldShell(Ctx, Layout.m_ShellRect, PlateColor, Options.m_Corners, ShellRadius);
		}
		const char *pPreviousPlaceholder = pInput->GetEmptyText();
		pInput->SetEmptyText(Options.m_pPlaceholder != nullptr ? Options.m_pPlaceholder : (Search ? Localize("Search") : nullptr));
		if(!Options.m_ProcessInput && !RenderOnly)
			pInput->Deactivate();
		// 输入框内部文本的默认显隐过渡：占位符 ↔ 输入值以及显示变体（如密码显隐）
		// 切换时旧文本淡出、新文本淡入；同一非空状态下逐字编辑原地更新，不逐键闪烁。
		qm_text_swap::SBinding TextSwap;
		const bool InputEmpty = pInput->IsEmpty();
		bool SwappedContentVariant = false;
		if(Options.m_DefaultTextTransition && !Ctx.m_pUi->MeasurementOnly())
		{
			const char *pSwapText = pInput->GetDisplayedString();
			if(InputEmpty && pInput->GetEmptyText() != nullptr)
				pSwapText = pInput->GetEmptyText();
			const uint64_t ContentId = InputEmpty ? 1ull : 2ull + Options.m_TextSwapVariant;
			const uint64_t TextSwapKey = BuildUiAnimNodeKey(Ctx.m_ScopeHash ^ 0x494E5054u, reinterpret_cast<uint64_t>(pInput));
			TextSwap = qm_text_swap::Resolve(Ctx, pInput->TextSwapState(), TextSwapKey, ContentId, pSwapText, ui_token::motion::TEXT_SWAP);
			// 只有两侧都是非空正文时才回显旧文本；占位符 ↔ 输入值保持既有处理，
			// 密码显隐则在掩码与明文之间完成双向退场/入场。
			const qm_text_swap::SState &SwapState = pInput->TextSwapState();
			SwappedContentVariant = TextSwap.m_Active && !InputEmpty && SwapState.m_PreviousContentId > 1 && SwapState.m_ContentId > 1;
		}

		const ColorRGBA InputIconColor = ResolveUiSurfaceIconColor(PlateColor, Ctx.m_pUi->TextRender()->GetTextColor());
		const char *pLeadingIcon = Options.m_pLeadingIcon != nullptr ? Options.m_pLeadingIcon : (Search ? FontIcons::FONT_ICON_MAGNIFYING_GLASS : nullptr);
		const int LeadingQmIcon = Options.m_LeadingQmIcon >= 0 ? Options.m_LeadingQmIcon : (Search ? static_cast<int>(EQmIcon::SEARCH) : -1);
		if(!Ctx.m_pUi->MeasurementOnly())
		{
			const CUIRect LeadingRect = ResolveInputInlineActionRect(Layout.m_IconRect, Ctx.m_UiScale, Options.m_FullPill);
			DrawInputFieldIcon(Ctx, LeadingRect, pLeadingIcon, InputIconColor, LeadingQmIcon);
		}
		CUi::SEditBoxRenderOptions RenderOptions;
		RenderOptions.m_DrawBackground = false;
		RenderOptions.m_ProcessInput = ProcessInput;
		RenderOptions.m_ReleaseFocusOnEnter = Options.m_ReleaseFocusOnEnter;
		RenderOptions.m_TextAlpha = TextSwap.m_Active ? std::clamp(Options.m_TextAlpha * TextSwap.m_Progress, 0.0f, 1.0f) : Options.m_TextAlpha;
		// 默认过渡复用关键词回复同一套文本切换轨道：旧文本上移淡出，新文本自下浮入。
		const float DefaultSwapOffset = TextSwap.m_Active && Options.m_DefaultTextTransition && Options.m_Mode != EInputFieldMode::MULTILINE ?
							qm_text_swap::ToOffsetY(TextSwap) :
							0.0f;
		RenderOptions.m_TextOffsetY = Options.m_TextOffsetY + DefaultSwapOffset;
		// 带内联单位的是数值框：数字与单位都按各自最大字形居中，视觉中心一致。
		RenderOptions.m_CenterVerticallyByInk = InlineTrailingText;
		CUIRect InputHitRect = Layout.m_ShellRect;
		if(HasTrailingAction && TrailingRect.w > 0.0f)
			InputHitRect.VSplitRight(TrailingRect.w, &InputHitRect, nullptr);
		if(Clearable && ShowClear && Layout.m_ClearRect.w > 0.0f)
			InputHitRect.VSplitRight(Layout.m_ClearRect.w, &InputHitRect, nullptr);
		RenderOptions.m_pHitRect = &InputHitRect;
		RenderOptions.m_pKeepFocusRect = ShowClear ? &Layout.m_ClearRect : nullptr;
		if(ProcessInput && Options.m_SearchHotkeyEnabled && Search && Ctx.m_pUi->Input()->ModifierIsPressed() && Ctx.m_pUi->Input()->KeyPress(KEY_F))
		{
			const CUIRect Visible = Ctx.m_pUi->IsClipped() ? InputHitRect.Intersection(*Ctx.m_pUi->ClipArea()) : InputHitRect;
			if(Visible.w > 0.0f && Visible.h > 0.0f && Ctx.m_pUi->FocusTextInput(pInput))
				pInput->SelectAll();
		}
		bool Changed = false;
		if(!pInput->IsHidden() || !Ctx.m_pUi->MeasurementOnly())
		{
			const CQmCardLabelHintScope PreserveInput(Ctx.m_pUi, !RenderOnly && Ctx.m_pUi->CardLabelHintsEnabled());
			if(Options.m_Mode == EInputFieldMode::MULTILINE)
			{
				// 多行从顶部起排，直接使用内容框（只横向前导/清除槽内缩，不再上下退让）；
				// DoEditBoxMultiLine 自己再加 EDITBOX_V_SPACING，两侧不能重复算内边距。
				CUIRect MultilineRect = Layout.m_ContentRect;
				Changed = Ctx.m_pUi->DoEditBoxMultiLine(pInput, &MultilineRect, FontSize, Options.m_LineSpacing, TextAlign, RenderOptions);
			}
			else
				Changed = Ctx.m_pUi->DoEditBox(pInput, &TextRect, FontSize, Options.m_Corners, {}, TextAlign, RenderOptions);
		}
		// 确认与失焦统一由 DoEditBox 的路由热键处理，避免 IME 已消费的原始按键再次生效。
		if(RenderOnly)
			pInput->SetEmptyText(pPreviousPlaceholder);
		// 清空时旧值仍在场、显隐切换时旧掩码/明文仍在场：叠画一份淡出的旧文本；
		// 占位符淡入由 m_TextAlpha 承担。
		if(TextSwap.m_Active && (InputEmpty || SwappedContentVariant) && !InlineTrailingText && TextSwap.m_pFromText != nullptr &&
			!Ctx.m_pUi->MeasurementOnly() && !Ctx.m_pUi->DrawingSuppressed())
		{
			if(Options.m_Mode == EInputFieldMode::MULTILINE)
			{
				CUIRect EchoTextRect = Layout.m_ContentRect;
				SLabelProperties Props;
				Props.m_MaxWidth = std::max(1.0f, EchoTextRect.w);
				CUiScopedSurfaceText EchoSurfaceText(Ctx.m_pUi->TextRender(), PlateColor);
				CUiScopedControlAlphaScale Fade(Ctx.m_pUi, 1.0f - TextSwap.m_Progress);
				Ctx.m_pUi->ClipEnable(&Layout.m_ShellRect);
				Ctx.m_pUi->DoLabel(&EchoTextRect, TextSwap.m_pFromText, FontSize, TEXTALIGN_TL, Props);
				Ctx.m_pUi->ClipDisable();
			}
			else if(TextAlign == TEXTALIGN_ML)
				qm_text_swap::DrawInputEcho(*Ctx.m_pUi, Layout, FontSize, TextSwap, false, true);
		}

		if(Layout.m_ClearRect.w > 0.0f && !Ctx.m_pUi->MeasurementOnly() && (ShowClear || ClearAlpha > 0.01f))
		{
			const CUIRect ClearRect = ResolveInputInlineActionRect(Layout.m_ClearRect, Ctx.m_UiScale, Options.m_FullPill);
			const bool JoinedActions = !Options.m_FullPill && HasTrailingAction && TrailingRect.w > 0.0f;
			// 清除按钮跟随内容出现/消失；槽位始终保留，文字不因 × 出现而重排。
			CUiScopedControlAlphaScale ClearFade(Ctx.m_pUi, ClearAlpha);
			SButtonSurfaceOptions ActionOptions;
			ActionOptions.m_Role = EUiButtonRole::ICON;
			ActionOptions.m_TransparentInactive = true;
			// 清除叉独占右端时只圆右角，和外壳胶囊共一条曲线；与尾部动作共存时
			// 它是动作带里的矩形中段，不能继续套用独立图标按钮的圆形底。
			ActionOptions.m_Corners = Options.m_FullPill ? IGraphics::CORNER_ALL : JoinedActions ? IGraphics::CORNER_NONE :
													       IGraphics::CORNER_R;
			ActionOptions.m_Radius = Options.m_FullPill ? ClearRect.h * 0.5f : JoinedActions ? ui_token::radius::NONE :
													   ShellRadius;
			// 右侧动作按钮必须沿用外壳自身的圆角形状，不能由图标按钮默认半径改成半高圆。
			ActionOptions.m_UseCallerRadius = true;
			DrawButtonSurface(Ctx, pInput->GetClearButtonId(), ClearRect, ActionOptions);
			const uint64_t MorphKey = BuildUiAnimNodeKey(Ctx.m_ScopeHash ^ 0xC1EA2ull, reinterpret_cast<uint64_t>(pInput->GetClearButtonId()));
			const float Target = UndoClear ? 1.0f : 0.0f;
			bool Morphing = false;
			const float Progress = ResolveIconSwapProgress(Ctx, MorphKey, EQmIconSwapPair::CLEAR_UNDO, Target, &Morphing, ui_token::motion::HOVER_FADE.m_DurationSec);
			const ColorRGBA Accent = Ctx.m_pUi->QmControlTheme().m_Accent;
			const ColorRGBA IconColor(mix(InputIconColor.r, Accent.r, Progress), mix(InputIconColor.g, Accent.g, Progress), mix(InputIconColor.b, Accent.b, Progress), mix(InputIconColor.a, Accent.a, Progress));
			if(!Ctx.m_pUi->DrawingSuppressed())
			{
				const ColorRGBA Color = IconColor.WithMultipliedAlpha(ClearAlpha);
				if(Morphing)
					DrawIconSwap(Ctx, ClearRect, EQmIconSwapPair::CLEAR_UNDO, std::min(ClearRect.w, ClearRect.h) * INPUT_ICON_FONT_RATIO, Progress, Color);
				else
					DrawInputFieldIcon(Ctx, ClearRect, UndoClear ? FontIcons::FONT_ICON_UNDO : FontIcons::FONT_ICON_XMARK, Color, static_cast<int>(UndoClear ? EQmIcon::UNDO : EQmIcon::CLOSE));
			}
			if(Ctx.m_pTooltips != nullptr && ShowClear)
				Ctx.m_pTooltips->DoToolTipForRect(pInput->GetClearButtonId(), &ClearRect, UndoClear ? Localize("Undo") : Localize("Clear"));
			if(ShowClear && ProcessInput && Ctx.m_pUi->DoButtonLogic(pInput->GetClearButtonId(), 0, &ClearRect, BUTTONFLAG_LEFT | BUTTONFLAG_CURRENT_HIT))
			{
				if(UndoClear)
				{
					Changed = pInput->Undo();
					pInput->CancelClearAction();
				}
				else
				{
					pInput->ClearWithUndo(NowNs, 8'000'000'000LL);
					Changed = true;
				}
				Ctx.m_pUi->FocusTextInput(pInput);
			}
		}
		bool TrailingAction = false;
		if(HasTrailingAction && TrailingRect.w > 0.0f && !Ctx.m_pUi->MeasurementOnly())
		{
			const CUIRect ActionRect = ResolveInputInlineActionRect(TrailingRect, Ctx.m_UiScale, Options.m_FullPill);
			const bool JoinedActions = !Options.m_FullPill && Clearable && Layout.m_ClearRect.w > 0.0f;
			SButtonSurfaceOptions ActionOptions;
			ActionOptions.m_Role = EUiButtonRole::ICON;
			ActionOptions.m_TransparentInactive = !Options.m_TrailingActionFill.has_value();
			ActionOptions.m_Selected = Options.m_TrailingActionSelected;
			ActionOptions.m_Color = Options.m_TrailingActionFill;
			// 只有在清空叉真实占位时才把两个槽拼成动作带；窄输入框放不下叉时，
			// 尾部动作仍保留自己的右圆角。
			ActionOptions.m_Corners = Options.m_FullPill ? IGraphics::CORNER_ALL : (JoinedActions ? IGraphics::CORNER_NONE : IGraphics::CORNER_R);
			// 与清除槽同一条口径：普通单行右端与外壳对齐，FullPill 内嵌为同心正圆。
			ActionOptions.m_Radius = Options.m_FullPill ? ActionRect.h * 0.5f : ShellRadius;
			ActionOptions.m_UseCallerRadius = true;
			const ColorRGBA ActionFill = DrawButtonSurface(Ctx, Options.m_pTrailingActionId, ActionRect, ActionOptions);
			const ColorRGBA ActionIconColor = Options.m_TrailingActionSelected ?
								  ResolveUiSurfaceIconColor(CompositeUiSurface(ActionFill, CUiScopedSurfaceText::CurrentSurface()), InputIconColor) :
								  InputIconColor;
			// 尾部图标必须带上动作 id：它是显隐动画的节点键，缺了就一直走静态字形。
			DrawInputFieldIcon(Ctx, ActionRect, Options.m_pTrailingActionIcon,
				ActionIconColor, Options.m_TrailingActionQmIcon,
				Options.m_pTrailingActionId);
			TrailingAction = ProcessInput && Ctx.m_pUi->DoButtonLogic(Options.m_pTrailingActionId, 0, &ActionRect, BUTTONFLAG_LEFT | BUTTONFLAG_CURRENT_HIT) != 0;
		}
		if(Options.m_pTrailingText != nullptr && TrailingRect.w > 0.0f)
		{
			const float SuffixFontSize = FontSize * ui_token::control::SUFFIX_RATIO;
			CUIRect TrailingTextRect = TrailingRect;
			Ctx.m_pUi->DoLabel(&TrailingTextRect, Options.m_pTrailingText, SuffixFontSize, TEXTALIGN_MC);
		}

		if(!ProcessInput)
			return {};
		SInputFieldResult Result = BuildInputFieldResult(Ctx, pInput, Changed, WasActive, WasEmpty, Options.m_Clearable);
		Result.m_TrailingAction = TrailingAction;
		return Result;
	}
	bool InputField(const IUiContext &Ctx, CLineInput *pInput, const CUIRect &Rect, const char *pPlaceholder, float FontSize)
	{
		SInputFieldOptions Options;
		Options.m_pPlaceholder = pPlaceholder;
		Options.m_FontSize = FontSize;
		return InputField(Ctx, pInput, Rect, Options).m_Changed;
	}

	bool InputField(const IUiContext &Ctx, CLineInput *pInput, const CUIRect &Rect, float FontSize, bool SearchHotkeyEnabled)
	{
		SInputFieldOptions Options;
		Options.m_Mode = EInputFieldMode::SEARCH;
		Options.m_Clearable = true;
		Options.m_SearchHotkeyEnabled = SearchHotkeyEnabled;
		Options.m_FontSize = FontSize;
		return InputField(Ctx, pInput, Rect, Options).m_Changed;
	}

	bool InputField(const IUiContext &Ctx, CLineInput *pInput, const CUIRect &Rect, const char *pPlaceholder, float FontSize, const char *pIcon, bool Clearable)
	{
		SInputFieldOptions Options;
		Options.m_pPlaceholder = pPlaceholder;
		Options.m_pLeadingIcon = pIcon;
		Options.m_Clearable = Clearable;
		Options.m_FontSize = FontSize;
		return InputField(Ctx, pInput, Rect, Options).m_Changed;
	}
	bool InputField(const IUiContext &Ctx, CLineInput *pInput, const CUIRect &Rect, const STextFieldOptions &Options)
	{
		SInputFieldOptions InputOptions;
		InputOptions.m_pPlaceholder = Options.m_pPlaceholder;
		InputOptions.m_FontSize = Options.m_FontSize;
		InputOptions.m_Corners = Options.m_Corners;
		InputOptions.m_TextAlign = Options.m_TextAlign;
		return InputField(Ctx, pInput, Rect, InputOptions).m_Changed;
	}
	SInputFieldResult PasswordField(const IUiContext &Ctx, CLineInput *pInput, const CUIRect &Rect, SPasswordFieldState *pState, const SPasswordFieldOptions &Options)
	{
		if(Ctx.m_pUi == nullptr || pInput == nullptr || pState == nullptr)
			return {};

		// 隐藏状态先落到输入框，再交给统一的输入框实现；显隐按钮由尾部动作槽位承担。
		pInput->SetHidden(!pState->m_Visible);
		SInputFieldOptions FieldOptions;
		FieldOptions.m_pPlaceholder = Options.m_pPlaceholder;
		FieldOptions.m_FontSize = Options.m_FontSize;
		FieldOptions.m_Corners = Options.m_Corners;
		FieldOptions.m_pTrailingActionId = &pState->m_Toggle;
		FieldOptions.m_pTrailingActionIcon = pState->m_Visible ? FontIcons::FONT_ICON_EYE_SLASH : FontIcons::FONT_ICON_EYE;
		FieldOptions.m_TrailingActionQmIcon = static_cast<int>(pState->m_Visible ? EQmIcon::EYE_OFF : EQmIcon::EYE);
		// 显隐切换时改变非空文本变体，让掩码 ↔ 明文复用同一套换字过渡。
		FieldOptions.m_TextSwapVariant = pState->m_Visible ? 1ull : 0ull;
		FieldOptions.m_TrailingWidth = Options.m_TrailingWidth > 0.0f ? Options.m_TrailingWidth : std::max(Rect.h, 18.0f * std::max(Ctx.m_UiScale, 0.1f));
		FieldOptions.m_Clearable = Options.m_Clearable;

		const SInputFieldResult Result = InputField(Ctx, pInput, Rect, FieldOptions);
		if(Result.m_TrailingAction)
			pState->m_Visible = !pState->m_Visible;
		return Result;
	}

	void ReadOnlyTextField(const IUiContext &Ctx, CLineInput *pInput, const CUIRect &Rect, const char *pPlaceholder, float FontSize)
	{
		if(Ctx.m_pUi == nullptr || pInput == nullptr)
			return;

		// 只读字段前后台共用文字引擎，保留占位字颜色、内边距和裁剪。
		const char *pPreviousPlaceholder = pInput->GetEmptyText();
		pInput->SetEmptyText(pPlaceholder);
		CUi::SEditBoxRenderOptions RenderOptions;
		RenderOptions.m_DrawBackground = false;
		RenderOptions.m_ProcessInput = false;
		Ctx.m_pUi->DoEditBox(pInput, &Rect, FontSize, IGraphics::CORNER_ALL, {}, TEXTALIGN_ML, RenderOptions);
		if(Ctx.m_pUi->RenderOnly())
			pInput->SetEmptyText(pPreviousPlaceholder);
		else
			DrawTextFieldFocusBorder(Ctx, pInput, Rect);
	}

	SInputFieldResult IntegerField(const IUiContext &Ctx, CLineInputNumber *pInput, int *pValue, int Min, int Max, const CUIRect &Rect, const STextFieldOptions &Options)
	{
		if(Ctx.m_pUi == nullptr || pInput == nullptr || pValue == nullptr)
			return {};
		SInputFieldOptions FieldOptions;
		FieldOptions.m_pPlaceholder = Options.m_pPlaceholder;
		FieldOptions.m_FontSize = Options.m_FontSize;
		FieldOptions.m_Corners = Options.m_Corners;
		FieldOptions.m_TextAlign = Options.m_TextAlign;
		if(Ctx.m_pUi->RenderOnly())
		{
			CLineInputNumber PreviewInput;
			PreviewInput.SetInteger(std::clamp(*pValue, Min, Max));
			// 测量使用提交值；可见后台保留未提交文本，包括全选删除后的空文本。
			return InputField(Ctx, Ctx.m_pUi->MeasurementOnly() ? &PreviewInput : pInput, Rect, FieldOptions);
		}

		const int ClampedValue = std::clamp(*pValue, Min, Max);
		if(ClampedValue != *pValue)
			*pValue = ClampedValue;

		if(!pInput->IsActive() && (pInput->IsEmpty() || pInput->GetInteger() != *pValue))
		{
			pInput->SetInteger(*pValue);
			pInput->SelectAll();
		}

		const SInputFieldResult Result = InputField(Ctx, pInput, Rect, FieldOptions);
		if(!pInput->IsActive())
		{
			if(pInput->GetLength() > 0 && (Result.m_Changed || Result.m_Deactivated || pInput->GetInteger() != *pValue))
				*pValue = std::clamp(pInput->GetInteger(), Min, Max);
			pInput->SetInteger(*pValue);
			pInput->SelectAll();
		}

		return Result;
	}

	CUIRect SliderInputFieldLabelRect(const CUIRect &Rect, bool HasLabel, unsigned Flags)
	{
		if(!HasLabel)
			return {};

		CUIRect Label;
		if(Flags & CUi::SCROLLBAR_OPTION_MULTILINE)
		{
			CUIRect Header;
			Rect.HSplitMid(&Header, nullptr);
			Header.VSplitLeft(Header.w * 0.68f, &Label, nullptr);
			return Label;
		}

		return ResolveSettingsControlRowLayout(Rect, ResolveSettingsContentMetrics(Rect.w)).m_LabelRect;
	}

	bool NumericField(const IUiContext &Ctx, SNumericFieldState *pState, const void *pId, int *pValue, int Min, int Max, const CUIRect &Rect, const SNumericFieldOptions &Options)
	{
		if(Ctx.m_pUi == nullptr || pState == nullptr || pValue == nullptr || Max <= Min)
			return false;
		Ctx.m_pUi->DoConfigTooltip(pId, &Rect, pValue);

		CLineInputNumber *pInput = &pState->m_Input;
		const IScrollbarScale *pScale = Options.m_pScale != nullptr ? Options.m_pScale : &CUi::ms_LinearScrollbarScale;
		const bool Infinite = Options.m_Flags & CUi::SCROLLBAR_OPTION_INFINITE;
		const bool NoClampValue = Options.m_Flags & CUi::SCROLLBAR_OPTION_NOCLAMPVALUE;
		const bool MultiLine = Options.m_Flags & CUi::SCROLLBAR_OPTION_MULTILINE;
		const int Multiplier = std::max(1, Options.m_ValueMultiplier);
		const int ValueStep = std::max(1, Options.m_ValueStep);
		const int SliderMin = SliderInputStoredMinimum(Min, Multiplier);
		const int SliderMax = SliderInputStoredMaximum(Max, Multiplier) + (Infinite ? 1 : 0);
		const int FiniteSliderMax = SliderInputStoredMaximum(Max, Multiplier);
		const int InputMin = Options.m_InputMin >= 0 ? Options.m_InputMin : SliderMin;
		const int InputMax = Options.m_InputMax >= 0 ? std::max(InputMin, Options.m_InputMax) : FiniteSliderMax;
		const bool HasLabel = Options.m_pLabel != nullptr && Options.m_pLabel[0] != '\0';
		const bool RenderOnly = Ctx.m_pUi->RenderOnly();
		// 布局：label | scrollbar | input | suffix
		CUIRect Label{}, Controls{}, ValueRect{}, ScrollBar{}, InputField{};
		if(MultiLine)
		{
			CUIRect Header;
			Rect.HSplitMid(&Header, &ScrollBar);
			Header.VSplitLeft(Header.w * 0.68f, &Label, &ValueRect);
		}
		else if(HasLabel)
		{
			SplitSettingsControlRow(Rect, ResolveSettingsContentMetrics(Rect.w), &Label, &Controls);
		}
		else
		{
			Controls = Rect;
		}

		const bool HasSuffix = Options.m_pSuffix != nullptr && Options.m_pSuffix[0] != '\0';
		// 数值列宽由公共 NUMBER 规则决定，不含当前行单位信息：同卡内有单位与无单位的
		// 数值行共享同一宽度，滑条右端和数值框左缘才能纵向对齐。
		const float ValueWidth = ResolveSettingsControlWidth(MultiLine ? ValueRect.w : Controls.w, ResolveSettingsContentMetrics(Rect.w), ESettingsControlWidth::NUMBER);
		const bool HasSlider = MultiLine || Controls.w > ValueWidth + 42.0f;
		if(!MultiLine && HasSlider)
			Controls.VSplitRight(ValueWidth, &ScrollBar, &InputField);
		else if(!MultiLine)
			InputField = Controls;
		if(InputField.w <= 0.0f)
			InputField = ValueRect;
		// 内缩只留在左侧：外框右边缘必须落在控件列右边界上，数值框才能和同行开关、
		// 下拉右对齐。此前两侧各缩 5px，是单位还占独立尾槽时给「外框—单位」留的间距；
		// 单位已改成框内内联显示，右侧再缩就只剩一条比开关短的错位空隙。
		// 左侧内缩保留，继续用作滑条轨道与输入框之间的间距。
		InputField.VSplitLeft(std::min(5.0f, ValueWidth * 0.1f), nullptr, &InputField);

		if(HasLabel)
		{
			const float LabelFontSize = MultiLine ? std::min(Options.m_FontSize, Label.h * CUi::ms_FontmodHeight * 0.8f) : Options.m_FontSize;
			SLabelProperties Props;
			Props.m_MaxWidth = Label.w;
			Props.m_DisallowNewline = true;
			Props.m_StopAtEnd = true;
			Props.m_MinimumFontSize = 6.0f;
			if(Options.m_pLabelElement != nullptr)
			{
				Ctx.m_pUi->DoLabelStreamed(*Options.m_pLabelElement->Rect(0), &Label, Options.m_pLabel, LabelFontSize, Options.m_LabelAlign, Props, -1, nullptr, !Ctx.m_pUi->MeasurementOnly());
			}
			else
				Ctx.m_pUi->DoLabel(&Label, Options.m_pLabel, LabelFontSize, Options.m_LabelAlign, Props);
		}
		if(RenderOnly)
		{
			const int PreviewStoredValue = !Ctx.m_pUi->MeasurementOnly() && pState->m_HasPendingValue ? pState->m_PendingStoredValue : *pValue;
			const bool IsInfinite = SliderInputIsInfiniteValue(PreviewStoredValue, Infinite);
			int StoredValue = PreviewStoredValue;
			if(!IsInfinite && !NoClampValue)
				StoredValue = std::clamp(StoredValue, SliderMin, SliderInputStoredMaximum(Max, Multiplier));
			const int DisplayValue = IsInfinite ? Max : SliderInputDisplayValue(StoredValue, Multiplier);
			char aValue[64];
			if(IsInfinite)
				str_copy(aValue, "\xe2\x88\x9e");
			else if(Options.m_pMaxText != nullptr && DisplayValue == Max)
				str_copy(aValue, Options.m_pMaxText);
			else
				str_format(aValue, sizeof(aValue), "%d", DisplayValue);
			if(!Ctx.m_pUi->MeasurementOnly())
			{
				if(HasSlider)
					RenderHorizontalSlider(Ctx, pId, ScrollBar, IsInfinite ? 1.0f : std::clamp(pScale->ToRelative(StoredValue, SliderMin, FiniteSliderMax), 0.0f, 1.0f) * (Infinite ? NumericFieldInfiniteEndpointStart(ScrollBar.w, Ctx.m_UiScale) : 1.0f));
			}
			// 数字不能在后台改用 DoLabel：输入框的内边距、字体缩放、后缀排版
			// 和未提交文本都必须沿前台的同一条渲染路径。
			CLineInputNumber PreviewInput;
			PreviewInput.Set(aValue);
			char aNumericValue[32];
			str_format(aNumericValue, sizeof(aNumericValue), "%d", DisplayValue);
			const bool ShowMaxText = !pInput->IsActive() && !IsInfinite && Options.m_pMaxText != nullptr && DisplayValue == Max && str_comp(pInput->GetString(), aNumericValue) == 0;
			CLineInput *pVisibleInput = !Ctx.m_pUi->MeasurementOnly() && pState->m_HasSyncedValue && !ShowMaxText ? pInput : &PreviewInput;
			SInputFieldOptions FieldOptions;
			FieldOptions.m_FontSize = Options.m_FontSize > 0.0f ? std::min(Options.m_FontSize, InputField.h * CUi::ms_FontmodHeight) :
									      InputField.h * CUi::ms_FontmodHeight * ui_token::control::ICON_INK_RATIO;
			FieldOptions.m_TextAlign = TEXTALIGN_MC;
			FieldOptions.m_pTrailingText = HasSuffix ? Options.m_pSuffix : nullptr;
			FieldOptions.m_InlineTrailingText = HasSuffix;
			FieldOptions.m_ProcessInput = !Ctx.m_pUi->CheckActiveItem(pId);
			ui_widget::InputField(Ctx, pVisibleInput, InputField, FieldOptions);
			return false;
		}

		if(Ctx.m_pTooltips != nullptr)
			Ctx.m_pTooltips->DoSettingsToolTipForConfig(pId, &Rect, pValue, HasLabel ? &Label : nullptr);

		const bool SliderOwnsInput = HasSlider && Ctx.m_pUi->CheckActiveItem(pId);
		if(!SliderOwnsInput)
		{
			// 离页等操作可以先清除鼠标捕获，重返页面时不提交上一轮的拖动值。
			pState->m_SliderWasActive = false;
			pState->m_HasPendingValue = false;
		}

		bool Changed = false;
		const int Increment = std::max(ValueStep, (SliderMax - SliderMin) / 35 / ValueStep * ValueStep);
		if(!RenderOnly && ValueStep > 1 && (!Infinite || *pValue != 0))
			*pValue = QuantizeNumericFieldStoredValue(*pValue, InputMin, InputMax, ValueStep);
		const bool WheelEligible = !RenderOnly && Ctx.m_pUi->Input()->ModifierIsPressed() && Ctx.m_pUi->MouseInside(&Rect);
		Ctx.m_pUi->RegisterWheelOwner(pState, EUiWheelOwnerPriority::COMPOSITE_CONTROL, Rect, WheelEligible);
		float WheelDelta = 0.0f;
		if(Ctx.m_pUi->TryConsumeWheel(pState, &WheelDelta))
		{
			const int CurrentValue = !Infinite || *pValue != 0 ? QuantizeNumericFieldStoredValue(*pValue, SliderMin, FiniteSliderMax, ValueStep) : *pValue;
			const int NewValue = SliderInputWheelStoredValue(CurrentValue, SliderMin, SliderMax, Infinite, WheelDelta > 0.0f ? Increment : -Increment);
			Changed = NewValue != *pValue;
			*pValue = NewValue;
		}

		if(!pState->m_HasSyncedValue || (!pState->m_HasPendingValue && pState->m_LastSyncedStoredValue != *pValue))
		{
			pState->m_LastSyncedStoredValue = *pValue;
			pState->m_HasSyncedValue = true;
		}

		const int PreviewStoredValue = pState->m_HasPendingValue ? pState->m_PendingStoredValue : *pValue;
		const bool IsInfinite = SliderInputIsInfiniteValue(PreviewStoredValue, Infinite);
		int StoredValue = PreviewStoredValue;
		if(!IsInfinite && !NoClampValue)
			StoredValue = std::clamp(StoredValue, SliderMin, SliderInputStoredMaximum(Max, Multiplier));

		int DisplayValue = SliderInputDisplayValue(StoredValue, Multiplier);
		if(IsInfinite)
			DisplayValue = Max;

		if(!pInput->IsActive() && IsInfinite)
		{
			if(str_comp(pInput->GetString(), "\xe2\x88\x9e") != 0)
				pInput->Set("\xe2\x88\x9e");
		}
		else if(!pInput->IsActive() && (pInput->IsEmpty() || pInput->GetInteger() != DisplayValue))
		{
			pInput->SetInteger(DisplayValue);
			pInput->SelectAll();
		}

		// 无限值使用末端专属区域，避免与有限最大值共享不足一个像素的命中区。
		int SliderValue = IsInfinite ? SliderMax : StoredValue;
		const float InfiniteEndpointStart = Infinite ? NumericFieldInfiniteEndpointStart(ScrollBar.w, Ctx.m_UiScale) : 1.0f;
		const float Normalized = IsInfinite ? 1.0f : std::clamp(pScale->ToRelative(SliderValue, SliderMin, FiniteSliderMax), 0.0f, 1.0f) * InfiniteEndpointStart;
		const bool SliderWasActive = pState->m_SliderWasActive;
		bool SliderActive = SliderOwnsInput;
		if(HasSlider && !RenderOnly && (!pInput->IsActive() || SliderOwnsInput))
		{
			const float NewNormalized = Ctx.m_pUi->DoScrollbarH(pId, &ScrollBar, Normalized);
			SliderActive = Ctx.m_pUi->CheckActiveItem(pId);
			const bool SliderReleased = SliderWasActive && !SliderActive;
			const bool NewInfiniteValue = Infinite && NewNormalized >= (1.0f + InfiniteEndpointStart) * 0.5f;
			const int NewSliderValue = NewInfiniteValue ? SliderMax : pScale->ToAbsolute(NewNormalized / InfiniteEndpointStart, SliderMin, FiniteSliderMax);
			if(NewSliderValue != SliderValue || SliderReleased)
			{
				int CandidateStored = QuantizeNumericFieldStoredValue(NewSliderValue, SliderMin, FiniteSliderMax, ValueStep);
				if(Infinite && NewSliderValue == SliderMax)
					CandidateStored = 0;

				// 无限值有独立端点，只有有限值参与越界保留。
				const bool KeepStoredValue = NoClampValue && !NewInfiniteValue && !SliderInputIsInfiniteValue(*pValue, Infinite) &&
							     ((CandidateStored <= SliderMin && *pValue < SliderMin) || (CandidateStored >= FiniteSliderMax && *pValue > FiniteSliderMax));
				if(KeepStoredValue)
				{
					// 拖回端点后保留原值，并丢弃拖动途中暂存的值。
					pState->m_HasPendingValue = false;
					DisplayValue = SliderInputDisplayValue(*pValue, Multiplier);
					pInput->SetInteger(DisplayValue);
					pInput->SelectAll();
					pState->m_SliderWasActive = SliderActive;
				}
				else
				{
					Changed = UpdateNumericFieldSliderCommit(*pState, Options.m_CommitPolicy, SliderActive, SliderReleased, CandidateStored, pValue) || Changed;
					const int VisibleStoredValue = pState->m_HasPendingValue ? pState->m_PendingStoredValue : *pValue;
					DisplayValue = SliderInputIsInfiniteValue(VisibleStoredValue, Infinite) ? Max : SliderInputDisplayValue(VisibleStoredValue, Multiplier);
					pInput->SetInteger(DisplayValue);
					pInput->SelectAll();
					pState->m_LastSyncedStoredValue = *pValue;
					pState->m_HasSyncedValue = true;
				}
			}
			else
				pState->m_SliderWasActive = SliderActive;
		}
		else if(HasSlider)
		{
			// 编辑数值时只禁用交互，仍复用全局滑条的当前主题样式。
			Ctx.m_pUi->RenderScrollbarH(pId, &ScrollBar, Normalized);
		}

		// 输入框：特殊值（♾️ 或 pMaxText）在非编辑状态下显示为文本
		const bool bShowMaxText = !pInput->IsActive() && !SliderInputIsInfiniteValue(*pValue, Infinite) && Options.m_pMaxText != nullptr && DisplayValue == Max;
		char aSavedInput[32];
		if(bShowMaxText)
		{
			str_copy(aSavedInput, pInput->GetString(), sizeof(aSavedInput));
			pInput->Set(Options.m_pMaxText);
		}

		SInputFieldOptions FieldOptions;
		const float FieldFontSize = std::min(Options.m_FontSize, InputField.h * CUi::ms_FontmodHeight * 0.8f);
		FieldOptions.m_FontSize = FieldFontSize;
		FieldOptions.m_TextAlign = TEXTALIGN_MC;
		FieldOptions.m_pTrailingText = HasSuffix ? Options.m_pSuffix : nullptr;
		FieldOptions.m_InlineTrailingText = HasSuffix;
		FieldOptions.m_ProcessInput = !SliderActive;
		SInputFieldResult Result = ui_widget::InputField(Ctx, pInput, InputField, FieldOptions);

		if(bShowMaxText)
			pInput->Set(aSavedInput);

		if(!RenderOnly && (Result.m_Deactivated || Result.m_Submitted))
		{
			const bool ParsedInfinite = Infinite && NumericFieldTextIsInfinite(pInput->GetString());
			int Parsed = ParsedInfinite ? 0 : SliderInputStoredValue(pInput->GetInteger(), Multiplier);
			if(!ParsedInfinite && (Options.m_InputMin >= 0 || Options.m_InputMax >= 0))
			{
				Parsed = NumericFieldTextInputStoredValue(pInput->GetInteger(), Multiplier, InputMin, FiniteSliderMax, InputMax, false);
				Parsed = QuantizeNumericFieldStoredValue(Parsed, InputMin, InputMax, ValueStep);
			}
			else if(!ParsedInfinite && NoClampValue && ((Parsed <= SliderMin && *pValue < SliderMin) || (Parsed >= SliderInputStoredMaximum(Max, Multiplier) && *pValue > SliderInputStoredMaximum(Max, Multiplier))))
			{
				// 保留越界值
			}
			else if(!ParsedInfinite)
			{
				Parsed = QuantizeNumericFieldStoredValue(Parsed, SliderMin, FiniteSliderMax, ValueStep);
			}
			if(*pValue != Parsed)
			{
				*pValue = Parsed;
				Result.m_Changed = true;
				Changed = true;
			}
			pState->m_HasPendingValue = false;
			pState->m_LastSyncedStoredValue = *pValue;
			pState->m_HasSyncedValue = true;
			DisplayValue = SliderInputIsInfiniteValue(*pValue, Infinite) ? Max : SliderInputDisplayValue(*pValue, Multiplier);
			pInput->SetInteger(DisplayValue);
			pInput->SelectAll();
		}

		return Result.m_Changed || Changed;
	}

	void DrawToggle(const IUiContext &Ctx, const void *pId, bool Value, const CUIRect &Rect, bool Enabled, bool Animate, const CUIRect *pHitRect)
	{
		if(Ctx.m_pUi == nullptr || Ctx.m_pUi->DrawingSuppressed())
			return;
		if(Ctx.m_pUi->MeasurementOnly())
			return;
		CUiScopedGaussianBlurSuppression GaussianBlurSuppression(Ctx.m_pUi);
		const SUiTheme Theme = ThemeFor(Ctx);
		const ColorRGBA Backdrop = CUiScopedSurfaceText::CurrentSurface();
		const bool Hovered = Enabled && Ctx.m_pUi->Enabled() && Ctx.m_pUi->VisualSurfaceHovered(pHitRect != nullptr ? pHitRect : &Rect);
		const STogglePressState *pPressState = FindTogglePressState(Ctx, pId);
		const bool Dragging = pPressState != nullptr && pPressState->m_Dragging && Ctx.m_pUi->IsActiveItem(pId) && Ctx.m_pUi->MouseButton(0);
		const bool Pressed = Dragging || (Hovered && pId != nullptr && Ctx.m_pUi->IsActiveItem(pId) && Ctx.m_pUi->MouseButton(0));
		float Progress = Value ? 1.0f : 0.0f;
		float Press = Pressed ? 1.0f : 0.0f;
		CUiV2AnimationRuntime *pAnim = Ctx.m_pAnim != nullptr ? Ctx.m_pAnim : Ctx.m_pUi->QmAnimationRuntime();
		if(Dragging)
		{
			// 拖拽期间滑块中心直接跟手，不再让弹簧追踪二值目标；轨道颜色也按
			// 同一进度混合。松开后输入趟会把轨道从最后位置交还给弹簧。
			Progress = pPressState->m_LastProgress;
			Press = 1.0f;
		}
		else if(Animate && Enabled && pId != nullptr && pAnim != nullptr)
		{
			const uint64_t KnobKey = ToggleAnimationKey(Ctx, pId);
			if(!Ctx.m_pUi->AnimationsBlocked())
			{
				Progress = ResolveUiAnimSpringValue(*pAnim, KnobKey, EUiAnimProperty::POS_X, Progress, ui_token::motion::TOGGLE);
				const auto &Transition = ui_token::motion::TOGGLE_PRESS;
				Press = ResolveUiAnimValue(*pAnim, KnobKey, EUiAnimProperty::ALPHA, Press, Transition.m_DurationSec, Transition.m_Easing);
			}
			else if(g_Config.m_QmUiMotionLevel > 0)
			{
				// 纯背景趟只读当前画面，不能用被挡住的指针重定向动画。
				Progress = pAnim->GetValue(KnobKey, EUiAnimProperty::POS_X, Progress);
				Press = pAnim->GetValue(KnobKey, EUiAnimProperty::ALPHA, Press);
			}
		}
		const SToggleLayout Layout = ResolveToggleLayout(Rect, Progress, Press);
		const float ColorProgress = std::clamp(Progress, 0.0f, 1.0f);
		const ColorRGBA ControlSurface = ResolveConfiguredControlSurface();
		const SUiToggleStyle Style = ResolveUiToggleStyle(Theme, ControlSurface, Backdrop, ColorProgress == 1.0f, Enabled);
		ColorRGBA Track = Style.m_Track;
		if(ColorProgress > 0.0f && ColorProgress < 1.0f)
		{
			const auto On = ResolveUiToggleStyle(Theme, ControlSurface, Backdrop, true, Enabled);
			Track = ResolveUiAnimInterpolatedColor(Style.m_Track, On.m_Track, ColorProgress);
		}
		const auto Feedback = ResolveUiToggleFeedbackStyle(Style, Track, Backdrop, Enabled, Hovered, Pressed);
		const float OutlineAlpha = Feedback.m_Border.a * (1.0f - ColorProgress);
		const float OutlineWidth = OutlineAlpha > 0.0f ? Layout.m_Track.h * ui_token::control::SWITCH_OUTLINE_RATIO : 0.0f;
		// 圆角表面将描边和填充画在各自区域。让描边淡到轨道底色，边缘不会透出底层页面。
		const ColorRGBA Border = BlendUiButtonSurface(Feedback.m_Track, Feedback.m_Border.WithAlpha(OutlineAlpha));
		DrawControlSurface(Ctx, Layout.m_Track, Feedback.m_Track, Border, ui_token::radius::PILL, OutlineWidth);
		// 光晕单独画在轨道外，沿用宿主裁剪。滑块和光晕用小数坐标，避免移动时跳像素。
		if(Press > 0.0f)
		{
			const ColorRGBA Halo = Feedback.m_Knob.WithAlpha(Feedback.m_Knob.a * ui_token::control::SWITCH_HALO_PRESS_ALPHA * std::clamp(Press, 0.0f, 1.0f));
			DrawRoundedSurface(Ctx, Layout.m_Halo, Ctx.m_pUi->ScaleControlAlpha(Halo), ColorRGBA(), ui_token::radius::PILL, 0.0f, IGraphics::CORNER_ALL, false);
		}
		DrawRoundedSurface(Ctx, Layout.m_Knob, Ctx.m_pUi->ScaleControlAlpha(Feedback.m_Knob), ColorRGBA(), ui_token::radius::PILL, 0.0f, IGraphics::CORNER_ALL, false);
	}

	void DrawCircleCheck(const IUiContext &Ctx, const void *pId, bool Selected, const CUIRect &Rect, bool Enabled, bool Animate, const CUIRect *pHitRect)
	{
		if(Ctx.m_pUi == nullptr || Ctx.m_pUi->DrawingSuppressed() || Ctx.m_pUi->MeasurementOnly())
			return;
		const SCircleCheckLayout Layout = ResolveCircleCheckLayout(Rect);
		if(Layout.m_Ring.w <= 0.0f)
			return;
		CUiScopedGaussianBlurSuppression GaussianBlurSuppression(Ctx.m_pUi);
		const SUiTheme Theme = ThemeFor(Ctx);
		const bool Hovered = Enabled && Ctx.m_pUi->Enabled() && Ctx.m_pUi->VisualSurfaceHovered(pHitRect != nullptr ? pHitRect : &Rect);
		float Progress = Selected ? 1.0f : 0.0f;
		CUiV2AnimationRuntime *pAnim = Ctx.m_pAnim != nullptr ? Ctx.m_pAnim : Ctx.m_pUi->QmAnimationRuntime();
		if(Animate && Enabled && pId != nullptr && pAnim != nullptr)
		{
			const uint64_t NodeKey = BuildUiAnimNodeKey(Ctx.m_ScopeHash ^ 0x6C6Cull, reinterpret_cast<uint64_t>(pId));
			if(!Ctx.m_pUi->AnimationsBlocked())
				Progress = ResolveUiAnimSpringValue(*pAnim, NodeKey, EUiAnimProperty::POS_X, Progress, ui_token::motion::TOGGLE);
			else if(g_Config.m_QmUiMotionLevel > 0)
				Progress = pAnim->GetValue(NodeKey, EUiAnimProperty::POS_X, Progress);
		}
		Progress = std::clamp(Progress, 0.0f, 1.0f);
		ColorRGBA RingColor;
		if(!Enabled)
			RingColor = ui_token::color::TEXT_DISABLED;
		else if(Progress > 0.0f)
			RingColor = Theme.m_Selected;
		else if(Hovered)
			RingColor = ui_token::feedback::HOVER_BORDER;
		else
			RingColor = ui_token::color::TEXT_SECONDARY.WithAlpha(ui_token::control::CIRCLE_CHECK_RING_ALPHA);
		const float BorderWidth = Layout.m_Ring.w * ui_token::control::CIRCLE_CHECK_BORDER_RATIO;
		DrawControlSurface(Ctx, Layout.m_Ring, ui_token::color::COLOR_TRANSPARENT, RingColor, ui_token::radius::PILL, BorderWidth);
		if(Progress <= 0.0f)
			return;
		// 内圈随选中进度从圆心放大，避免直接跳成实心块。
		const float InnerSize = Layout.m_Inner.w * Progress;
		const CUIRect InnerRect{
			Layout.m_Inner.x + (Layout.m_Inner.w - InnerSize) * 0.5f,
			Layout.m_Inner.y + (Layout.m_Inner.h - InnerSize) * 0.5f,
			InnerSize,
			InnerSize};
		DrawControlSurface(Ctx, InnerRect, (Enabled ? Theme.m_Selected : ui_token::color::TEXT_DISABLED).WithAlpha(Progress), ui_token::color::COLOR_TRANSPARENT, ui_token::radius::PILL);
	}

	// 两端渐隐的细分隔线：分组标题下用它，比整块背景板轻，不会把标题读成按钮。
	void DrawFadeDivider(CUi *pUi, const CUIRect &Rect, EDividerShape Shape)
	{
		if(pUi == nullptr || pUi->DrawingSuppressed() || Rect.w <= 0.0f || Rect.h <= 0.0f)
			return;
		const float Inset = std::min(Rect.w * ui_token::server_filter::DIVIDER_INSET_RATIO, ui_token::server_filter::DIVIDER_INSET_MAX);
		CUIRect Bar{Rect.x + Inset, Rect.y + (Rect.h - ui_token::server_filter::DIVIDER_THICKNESS) * 0.5f, std::max(0.0f, Rect.w - 2.0f * Inset), ui_token::server_filter::DIVIDER_THICKNESS};
		const ColorRGBA Peak = ui_token::color::TEXT_SECONDARY.WithAlpha(0.18f);
		const ColorRGBA Edge = Peak.WithAlpha(0.0f);
		const float Half = Bar.w * 0.5f;
		if(Shape == EDividerShape::TAPERED)
		{
			// 四个三角形共用一个亮点。上下边缘也渐隐，低分辨率下保留至少一像素的半高。
			const vec2 Center = Bar.Center();
			const float HalfHeight = std::min(Rect.h * 0.5f, std::max(Bar.h, pUi->PixelSize()));
			const vec2 Left = Center - vec2(Half, 0.0f);
			const vec2 Right = Center + vec2(Half, 0.0f);
			const vec2 Top = Center - vec2(0.0f, HalfHeight);
			const vec2 Bottom = Center + vec2(0.0f, HalfHeight);
			const IGraphics::CFreeformItem aFan[] = {
				{Center, Left, Center, Top}, {Center, Top, Center, Right},
				{Center, Right, Center, Bottom}, {Center, Bottom, Center, Left}};
			const ColorRGBA Middle = pUi->ScaleControlAlpha(Peak);
			const IGraphics::CColorVertex aColors[] = {{0, Middle}, {1, Edge}, {2, Middle}, {3, Edge}};
			IGraphics *pGraphics = pUi->Graphics();
			pGraphics->TextureClear();
			pGraphics->QuadsBegin();
			pGraphics->SetColorVertex(aColors, std::size(aColors));
			pGraphics->QuadsDrawFreeform(aFan, std::size(aFan));
			pGraphics->QuadsEnd();
			return;
		}
		pUi->Graphics()->DrawRect4(Bar.x, Bar.y, Half, Bar.h, Edge, Peak, Edge, Peak, IGraphics::CORNER_NONE, 0.0f);
		pUi->Graphics()->DrawRect4(Bar.x + Half, Bar.y, Bar.w - Half, Bar.h, Peak, Edge, Peak, Edge, IGraphics::CORNER_NONE, 0.0f);
	}

	void DrawMarkedControl(const IUiContext &Ctx, const void *pId, const char *pMark, const CUIRect &Rect, const CUIRect *pHitRect)
	{
		if(Ctx.m_pUi == nullptr)
			return;
		SButtonSurfaceOptions Options;
		Options.m_Selected = pMark != nullptr && pMark[0] != '\0';
		Options.m_Radius = ui_token::radius::TIGHT;
		Options.m_pHitRect = pHitRect;
		const ColorRGBA Fill = DrawButtonSurface(Ctx, pId, Rect, Options);
		CUiScopedSurfaceText SurfaceText(Ctx.m_pUi->TextRender(), Fill);
		if(pMark != nullptr && pMark[0] != '\0')
			Ctx.m_pUi->DoLabel(&Rect, pMark, Rect.h * CUi::ms_FontmodHeight, TEXTALIGN_MC);
	}

	CLabelResult TruncatedLabel(const IUiContext &Ctx, const void *pId, const CUIRect &Rect, const char *pText, float FontSize, int Align, SLabelProperties Props)
	{
		if(Ctx.m_pUi == nullptr || pText == nullptr)
			return {};
		if(Props.m_MaxWidth < 0.0f)
			Props.m_MaxWidth = std::max(0.0f, Rect.w);
		Props.m_EllipsisAtEnd = true;
		// DoLabel 只在真正触发省略时才弹提示，没截断的标签不会占用 tooltip。
		if(pId != nullptr)
			Props.m_pTooltipId = pId;
		return Ctx.m_pUi->DoLabel(&Rect, pText, FontSize, Align, Props);
	}

	bool FilterChip(const IUiContext &Ctx, const void *pId, const CUIRect &Rect, const char *pLabel, bool Selected, bool Enabled, float FontSize)
	{
		if(Ctx.m_pUi == nullptr || pId == nullptr)
			return false;
		// 禁用时不接输入，也不画选中色：让「这组选项现在不起作用」看得出来。
		const bool Pressed = Enabled && !Ctx.m_pUi->RenderOnly() && Ctx.m_pUi->DoButtonLogic(pId, 0, &Rect, BUTTONFLAG_LEFT) != 0;
		if(Ctx.m_pUi->MeasurementOnly() || Ctx.m_pUi->DrawingSuppressed())
			return Pressed;
		CUiScopedGaussianBlurSuppression GaussianBlurSuppression(Ctx.m_pUi);
		SButtonSurfaceOptions Options;
		Options.m_Enabled = Enabled;
		Options.m_Selected = Selected && Enabled;
		Options.m_Radius = ui_token::radius::PILL;
		// 每个胶囊都带自己的胶囊底（静止态也画），只有选中态换成强调色；
		// 透明底会让整排退化成纯文字，看不出可点区域。
		DrawButtonSurface(Ctx, pId, Rect, Options);
		// 文字色一律取调用点配置的正文色，不按填充亮度反色：选中只换底色，
		// 文字不再翻成深色（用户明确要求芯片/开关不随底色变字色）。
		// 这里也不再挂 CUiScopedSurfaceText——那会把本胶囊的合成底色登记成
		// 当前表面，后面的字形/图标仍可能按它反色。
		SLabelProperties Props;
		// 文字左右各让出一段内边距（按字号比例）：四格一行时胶囊变窄，
		// 没有这段内边距文字会顶到胶囊圆弧上。
		const float TextInset = std::max(ui_token::spacing::XS * 0.5f, FontSize * ui_token::server_filter::CHIP_TEXT_INSET_RATIO);
		CUIRect LabelRect = Rect;
		LabelRect.VMargin(std::min(TextInset, Rect.w * 0.25f), &LabelRect);
		Props.m_MinimumFontSize = std::min(FontSize, ui_token::server_filter::CHIP_MIN_FONT_SIZE);
		Props.SetColor(Enabled ? ui_token::color::TEXT_PRIMARY : ui_token::color::TEXT_DISABLED);
		// 按钮字号由调用点给（设置面板里就是正文档），不再固定一档比正文更大的字号。
		TruncatedLabel(Ctx, pId, LabelRect, pLabel, FontSize, TEXTALIGN_MC, Props);
		return Pressed;
	}

	ETriStateChipAction TriStateFilterChip(const IUiContext &Ctx, const void *pId, const CUIRect &Rect, const char *pLabel, bool Included, bool Excluded, bool Enabled, float FontSize)
	{
		if(Ctx.m_pUi == nullptr || pId == nullptr)
			return ETriStateChipAction::NONE;
		const int Clicked = Enabled && !Ctx.m_pUi->RenderOnly() ? Ctx.m_pUi->DoButtonLogic(pId, 0, &Rect, BUTTONFLAG_LEFT | BUTTONFLAG_RIGHT) : 0;
		const ETriStateChipAction Action = Clicked == 1 ? ETriStateChipAction::PRIMARY : Clicked == 2 ? ETriStateChipAction::SECONDARY :
														ETriStateChipAction::NONE;
		if(Ctx.m_pUi->MeasurementOnly() || Ctx.m_pUi->DrawingSuppressed())
			return Action;
		CUiScopedGaussianBlurSuppression GaussianBlurSuppression(Ctx.m_pUi);
		SButtonSurfaceOptions Options;
		Options.m_Enabled = Enabled;
		Options.m_Selected = (Included || Excluded) && Enabled;
		Options.m_Radius = ui_token::radius::PILL;
		if(Excluded && Enabled)
		{
			// 排除态与包含态区分：填充压暗成危险色，描边也走危险色，文字前加 × 号。
			Options.m_Color = ui_token::color::DANGER.WithAlpha(0.24f);
			Options.m_BorderOverride = ui_token::color::DANGER;
		}
		DrawButtonSurface(Ctx, pId, Rect, Options);
		SLabelProperties Props;
		const float TextInset = std::max(ui_token::spacing::XS * 0.5f, FontSize * ui_token::server_filter::CHIP_TEXT_INSET_RATIO);
		CUIRect LabelRect = Rect;
		LabelRect.VMargin(std::min(TextInset, Rect.w * 0.25f), &LabelRect);
		Props.m_MinimumFontSize = std::min(FontSize, ui_token::server_filter::CHIP_MIN_FONT_SIZE);
		Props.SetColor(!Enabled ? ui_token::color::TEXT_DISABLED : Excluded ? ui_token::color::DANGER :
										      ui_token::color::TEXT_PRIMARY);
		char aExcludedLabel[192];
		const char *pDisplay = pLabel != nullptr ? pLabel : "";
		if(Excluded && Enabled)
		{
			str_format(aExcludedLabel, sizeof(aExcludedLabel), "\xC3\x97 %s", pDisplay);
			pDisplay = aExcludedLabel;
		}
		TruncatedLabel(Ctx, pId, LabelRect, pDisplay, FontSize, TEXTALIGN_MC, Props);
		return Action;
	}

	SToggleInputResult ToggleInput(const IUiContext &Ctx, const void *pId, bool *pValue, const CUIRect &Rect, const CUIRect &HitRect, bool ProcessInput)
	{
		SToggleInputResult Result;
		if(Ctx.m_pUi == nullptr || pId == nullptr || pValue == nullptr || Ctx.m_pUi->RenderOnly() || !ProcessInput)
			return Result;

		CUi *pUi = Ctx.m_pUi;
		const uint64_t Key = ToggleAnimationKey(Ctx, pId);
		const bool WasActive = pUi->CheckActiveItem(pId);
		const int Clicked = pUi->DoButtonLogic(pId, 0, &HitRect, BUTTONFLAG_LEFT);
		const bool Active = pUi->CheckActiveItem(pId);
		if(!WasActive && Active && gs_TogglePressState.m_Active && gs_TogglePressState.m_Key != Key)
			gs_TogglePressState.m_Active = false;
		bool HasPressState = gs_TogglePressState.m_Active && gs_TogglePressState.m_Key == Key;

		// 新按下时确认起点是否落在滑块上。全行点击区仍保留原行为，只有
		// 从滑块按下的手势才进入拖拽。
		if(!WasActive && Active)
		{
			const float PressProgress = ReadToggleProgress(Ctx, pId, *pValue);
			const CUIRect KnobHit = ResolveToggleKnobHitRect(Rect, PressProgress);
			if(KnobHit.Inside(pUi->MousePos()))
			{
				gs_TogglePressState = {true, Key, pUi->MousePos(), PressProgress, false};
				HasPressState = true;
			}
			else if(HasPressState)
			{
				gs_TogglePressState.m_Active = false;
				HasPressState = false;
			}
		}

		if(HasPressState)
		{
			if(WasActive && !pUi->MouseButton(0))
			{
				const float Progress = ResolveToggleDragProgress(Rect, pUi->MouseX());
				const float TrackHeight = ResolveToggleLayout(Rect, 0.0f).m_Track.h;
				const bool Dragged = gs_TogglePressState.m_Dragging ||
						     std::abs(pUi->MouseX() - gs_TogglePressState.m_PressPos.x) >= ui_token::control::SwitchDragThreshold(TrackHeight);
				if(Dragged)
				{
					const bool NewValue = Progress >= 0.5f;
					const bool Changed = NewValue != *pValue;
					*pValue = NewValue;
					WriteToggleProgress(Ctx, pId, Progress);
					gs_TogglePressState.m_Active = false;
					Result.m_Changed = Changed;
					return Result;
				}
				// 滑块上的普通点击仍然走二值切换。
				gs_TogglePressState.m_Active = false;
			}
			else if(!Active)
			{
				// ActiveItem 被页面切换、弹层或其它控件接管，不能继续提交旧手势。
				gs_TogglePressState.m_Active = false;
				return Result;
			}
			else if(pUi->MouseButton(0))
			{
				const float Progress = ResolveToggleDragProgress(Rect, pUi->MouseX());
				gs_TogglePressState.m_LastProgress = Progress;
				const float TrackHeight = ResolveToggleLayout(Rect, 0.0f).m_Track.h;
				if(std::abs(pUi->MouseX() - gs_TogglePressState.m_PressPos.x) >= ui_token::control::SwitchDragThreshold(TrackHeight))
					gs_TogglePressState.m_Dragging = true;
				if(gs_TogglePressState.m_Dragging)
				{
					WriteToggleProgress(Ctx, pId, Progress);
					Result.m_Dragging = true;
					Result.m_DragProgress = Progress;
				}
				return Result;
			}
			else
			{
				gs_TogglePressState.m_Active = false;
				return Result;
			}
		}

		if(Clicked)
		{
			*pValue = !*pValue;
			Result.m_Changed = true;
		}
		return Result;
	}

	bool Toggle(const IUiContext &Ctx, const void *pId, bool *pValue, const CUIRect &Rect, bool ProcessInput, bool Animate)
	{
		if(Ctx.m_pUi == nullptr || pValue == nullptr)
			return false;
		const SToggleInputResult Result = ToggleInput(Ctx, pId, pValue, Rect, Rect, ProcessInput);
		if(!Ctx.m_pUi->DrawingSuppressed())
			Ctx.m_pUi->DoConfigTooltip(pId, &Rect, pId);
		DrawToggle(Ctx, pId, *pValue, Rect, true, Animate);
		return Result.m_Changed;
	}

	void DrawScrollbarHandle(const IUiContext &Ctx, const void *pId, const CUIRect &Rect, bool Enabled, const ColorRGBA *pColorInner, const ColorRGBA *pHandleColorOverride)
	{
		if(Ctx.m_pUi == nullptr || Ctx.m_pUi->MeasurementOnly())
			return;
		// 按压态只看活动项（拖动中热项可能被滚动区域接管）；悬浮态用视觉
		// 语义（内容 DRAW 回放放行），输入语义的 MouseHovered 不用于反馈。
		const bool Pressed = Enabled && Ctx.m_pUi->CheckActiveItem(pId);
		const bool Hot = Pressed || (Enabled && Ctx.m_pUi->VisualHotItem(pId));
		SUiSliderStyle Style = ResolveUiSliderStyle(ThemeFor(Ctx), CUiScopedSurfaceText::CurrentSurface(), Hot, Pressed, Enabled);
		// 宿主显式指定的滑块色优先于对比度兜底，供弹窗与设置页保持同一强调色。
		if(pHandleColorOverride != nullptr)
			Style.m_Handle = *pHandleColorOverride;
		// 静止态描边是静态装饰，跟随边框模式；悬浮/按下保留状态描边反馈。
		if(!Hot)
			Style.m_Border = ResolveUiStaticBorder(Style.m_Border);
		// 悬浮/拖动的几何反馈：滑块向外扩 1~2px，在暗/亮表面上都可直接感知
		//（颜色推导反馈在高透明度卡片上不可靠，几何反馈不依赖底色）。
		CUIRect HandleRect = Rect;
		// 放大档位来自 token：聊天滚动条与列表滑块读同一份，避免两处一边 1px 一边 2px。
		if(Hot)
			HandleRect.Margin(Pressed ? -ui_token::feedback::HANDLE_PRESS_GROW : -ui_token::feedback::HANDLE_HOVER_GROW, &HandleRect);
		// 滑块是前景反馈，背景透明度仅作用于轨道；保留强调色自身 alpha 和禁用态。
		DrawControlSurface(Ctx, HandleRect, Style.m_Handle, Style.m_Border, ui_token::radius::PILL, Style.m_Border.a > 0.0f ? ui_token::feedback::ICON_BORDER_WIDTH : 0.0f);
		if(pColorInner != nullptr)
		{
			CUIRect Inner;
			HandleRect.Margin(std::min(2.0f, std::min(HandleRect.w, HandleRect.h) * 0.25f), &Inner);
			DrawControlSurface(Ctx, Inner, *pColorInner, ColorRGBA(), ui_token::radius::PILL);
		}
	}

	void RenderHorizontalSlider(const IUiContext &Ctx, const void *pId, const CUIRect &Rect, float Current, const ColorRGBA *pColorInner, bool DrawTrack)
	{
		if(Ctx.m_pUi == nullptr || Ctx.m_pUi->MeasurementOnly())
			return;
		const auto Layout = ResolveHorizontalSliderLayout(Rect, Current);
		if(DrawTrack)
		{
			const auto Style = ResolveUiSliderStyle(ThemeFor(Ctx), CUiScopedSurfaceText::CurrentSurface(), Ctx.m_pUi->VisualHotItem(pId), Ctx.m_pUi->CheckActiveItem(pId));
			DrawControlSurface(Ctx, Layout.m_Track, Ctx.m_pUi->ScaleControlAlpha(Style.m_Track), ColorRGBA(), ui_token::radius::PILL);
			DrawControlSurface(Ctx, Layout.m_Fill, Style.m_Fill, ColorRGBA(), ui_token::radius::PILL);
		}
		DrawScrollbarHandle(Ctx, pId, Layout.m_Handle, true, pColorInner);
	}

	bool Slider(const IUiContext &Ctx, const void *pId, float *pValue, float Min, float Max, const CUIRect &Rect, const char *pSuffix)
	{
		if(Ctx.m_pUi == nullptr || pValue == nullptr || Max <= Min)
			return false;

		CUIRect Track, Label;
		Rect.VSplitRight(48.0f, &Track, &Label);
		Track.VSplitRight(ui_token::spacing::SM, &Track, nullptr);

		const float Normalized = std::clamp((*pValue - Min) / (Max - Min), 0.0f, 1.0f);
		if(Ctx.m_pUi->RenderOnly())
			RenderHorizontalSlider(Ctx, pId, Track, Normalized);
		const float NewNormalized = Ctx.m_pUi->RenderOnly() ? Normalized : Ctx.m_pUi->DoScrollbarH(pId, &Track, Normalized);
		const float NewValue = Min + NewNormalized * (Max - Min);
		const bool Changed = !Ctx.m_pUi->RenderOnly() && std::abs(NewValue - *pValue) > 1e-4f;
		if(!Ctx.m_pUi->RenderOnly())
			*pValue = NewValue;

		char aBuf[32];
		if(pSuffix != nullptr && pSuffix[0] != '\0')
			std::snprintf(aBuf, sizeof(aBuf), "%.2f%s", *pValue, pSuffix);
		else
			std::snprintf(aBuf, sizeof(aBuf), "%.2f", *pValue);
		Ctx.m_pUi->DoLabel(&Label, aBuf, ui_token::font::BODY, TEXTALIGN_MR);

		return Changed;
	}

} // namespace ui_widget
