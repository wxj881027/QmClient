#include <base/system.h>

#include <engine/keys.h>
#include <engine/shared/localization.h>
#include <engine/sound.h>

#include <game/client/QmUi/QmAnimResolve.h>
#include <game/client/QmUi/QmCardRegistry.h>
#include <game/client/QmUi/SettingsCardDeck.h>
#include <game/client/QmUi/SettingsContentColumns.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/SettingsRowReveal.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiNavigation.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiSurfaceText.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/QmUi/cards/QmCardCatalog.h>
#include <game/client/components/binds.h>
#include <game/client/components/key_binder.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/bind_editor.h>
#include <game/client/components/qmclient/bind_keyboard_2d_renderer.h>
#include <game/client/components/qmclient/bind_mouse_diagram.h>
#include <game/client/components/qmclient/bind_studio_layout.h>
#include <game/client/components/qmclient/keyboard3d/mouse_shape.h>
#include <game/client/components/qmclient/keyboard3d/renderer.h>
#include <game/client/components/qmclient/keyboard3d/switch_sound.h>
#include <game/client/components/sounds.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/localization.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <initializer_list>
#include <iterator>
#include <new>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
	struct SBindKeyTile
	{
		int m_Key;
		const char *m_pLabel;
		const char *m_pImage;
		float m_Units = 1.0f;
		const char *m_pContext = nullptr;
		bool m_Spacer = false;
		// 纵向跨几行（小键盘的 + 和 Enter 各占两行）；横向跨列直接用 m_Units。
		int m_SpanRows = 1;
		// 方向键这类字形走图标绘制路径（按字形包围盒居中），不再当普通文字画：
		// 文字居中按字体的 advance 宽度算，箭头字形自带偏侧留白，视觉重心会偏。
		int m_IconId = -1;
		const char *m_pIconGlyph = nullptr;
	};

	// 绑定撤销栈：每次破坏性写回前记录该槽位的整串命令。捕获换键会同时改旧键（解绑）
	// 和新键（写入），所以一条记录最多带两个槽位。栈深 8，够回退最近几次手滑。
	constexpr int BIND_UNDO_DEPTH = 8;
	struct SBindUndoEntry
	{
		int m_Count = 0;
		int m_aKeys[2] = {};
		int m_aModifierMasks[2] = {};
		std::string m_aBefore[2];
	};

	void PushBindUndo(std::deque<SBindUndoEntry> &vUndo, SBindUndoEntry Entry)
	{
		vUndo.push_back(std::move(Entry));
		while((int)vUndo.size() > BIND_UNDO_DEPTH)
			vUndo.pop_front();
	}

	void RecordBindUndo(std::deque<SBindUndoEntry> &vUndo, const CBinds &Binds, const CBindSlot &Slot)
	{
		SBindUndoEntry Entry;
		Entry.m_Count = 1;
		Entry.m_aKeys[0] = Slot.m_Key;
		Entry.m_aModifierMasks[0] = Slot.m_ModifierMask;
		Entry.m_aBefore[0] = Binds.Get(Slot.m_Key, Slot.m_ModifierMask);
		PushBindUndo(vUndo, std::move(Entry));
	}

	void RecordBindUndoTwo(std::deque<SBindUndoEntry> &vUndo, const CBinds &Binds, const CBindSlot &First, const CBindSlot &Second)
	{
		SBindUndoEntry Entry;
		Entry.m_Count = 2;
		Entry.m_aKeys[0] = First.m_Key;
		Entry.m_aModifierMasks[0] = First.m_ModifierMask;
		Entry.m_aBefore[0] = Binds.Get(First.m_Key, First.m_ModifierMask);
		Entry.m_aKeys[1] = Second.m_Key;
		Entry.m_aModifierMasks[1] = Second.m_ModifierMask;
		Entry.m_aBefore[1] = Binds.Get(Second.m_Key, Second.m_ModifierMask);
		PushBindUndo(vUndo, std::move(Entry));
	}

	// 撤销一次：把记录的槽位整串还原，后写回的覆盖先写回的。
	bool ApplyBindUndo(std::deque<SBindUndoEntry> &vUndo, CBinds &Binds)
	{
		if(vUndo.empty())
			return false;
		const SBindUndoEntry Entry = vUndo.back();
		vUndo.pop_back();
		for(int Index = 0; Index < Entry.m_Count; ++Index)
			Binds.Bind(Entry.m_aKeys[Index], Entry.m_aBefore[Index].c_str(), false, Entry.m_aModifierMasks[Index]);
		return true;
	}

	struct SBindEditorUiState
	{
		struct SActionControls
		{
			CButtonContainer m_Remove;
			// 整行点击：进入这一条命令的就地编辑。
			CButtonContainer m_Row;
			char m_LabelId = 0;
		};

		CBindSlot m_Selected = CBindSlot(KEY_A, KeyModifier::NONE);
		int m_ModifierMask = KeyModifier::NONE;
		bool m_HasSelected = true;
		bool m_CapturePending = false;
		// 选中由用户明确指定（点击某颗键、键位捕获、行跳转）后置位：悬停不再改变选中，
		// 直到左键松开且指针离开键盘区。鼠标按下瞬间也会置位，见键面渲染。
		bool m_KeySelectionHeld = false;
		// 左键在键面上按下期间的一次性冻结：按下置位，抬起就解开并恢复悬停跟随；
		// 真正的点击随后由 DoButtonLogic 重新置 m_KeySelectionHeld，两条语义不混用。
		bool m_KeyPressFrozen = false;
		// 行跳转要求的一次性键位揭示：FocusBindKey 置位，键面画到那颗键时消费。
		// 不复用 m_KeySelectionHeld——鼠标离开键面时那个标记会被清掉。
		bool m_RevealSelectedKey = false;
		CUIRect m_KeyboardRect{};
		int m_KeyButtonCount = 0;
		std::array<CButtonContainer, 128> m_aKeyButtons{};
		std::array<CButtonContainer, 4> m_aModifierButtons{};
		std::deque<SActionControls> m_vActionControls;
		// 就地编辑已绑定动作：m_EditActionIndex 是正在编辑的行，-1 表示列表处于只读态。
		// m_EditActionSlot 记住编辑开始时选中的键位，写回永远用这个槽位，换选中键也不会写错。
		int m_EditActionIndex = -1;
		CBindSlot m_EditActionSlot = CBindSlot(KEY_UNKNOWN, KeyModifier::NONE);
		// 编辑行的屏幕矩形：点在这一块外面就把正在编辑的内容写回并关闭编辑。
		CUIRect m_EditActionRect{};
		bool m_EditActionRectValid = false;
		CLineInputBuffered<qm_bind_editor::INPUT_CAPACITY> m_EditActionInput;
		CButtonContainer m_EditActionCommit;
		CButtonContainer m_EditActionCancel;
		// 撤销栈：最近 8 次写回前的内容，撤销按钮一次回退一条。删除不再走确认气泡，
		// 点了就删、删了能撤——状态机少一套，"取消却也删了"这类路径就不存在了。
		std::deque<SBindUndoEntry> m_vBindUndo;
		CButtonContainer m_UndoButton;
		CButtonContainer m_CaptureButton;
		CButtonContainer m_ClearCaptureButton;
		std::string m_Error;
		// 中性状态提示（如"已删除，可撤销"）：和错误分开，避免把成功操作画成报错。
		std::string m_Status;

		CBindSlot ActiveSlot() const
		{
			return m_Selected.m_Key == KEY_UNKNOWN ? CBindSlot(KEY_A, m_ModifierMask) : m_Selected;
		}
	};

	SBindEditorUiState &BindEditorState()
	{
		static SBindEditorUiState s_State;
		return s_State;
	}

	// 强调色统一取主题里配置的「界面强调色」：键面选中描边、已绑定下划线、行左侧标记、
	// 编辑行描边共用这一个来源，用户改强调色时整页一起变。
	// 固定蓝 token 不会随主题变，之前那种写死颜色的做法已经去掉。
	ColorRGBA BindEditorAccent(CUi *pUi)
	{
		return pUi->QmControlTheme().m_Accent.WithAlpha(1.0f);
	}

	int ModifierBit(const int Modifier)
	{
		return 1 << Modifier;
	}

	void SetBindEditorError(SBindEditorUiState &State, const char *pMessage)
	{
		State.m_Error = pMessage != nullptr ? pMessage : "";
	}

	// 写回成功后的中性提示：文案只用已有翻译键（删除命令 + 撤销），不新增英文条目。
	std::string BindEditorDeletedStatus()
	{
		char aStatus[128];
		str_format(aStatus, sizeof(aStatus), "%s · %s", Localize("Delete command"), Localize("Undo"));
		return aStatus;
	}

	void SetBindEditorDeletedStatus(SBindEditorUiState &State)
	{
		State.m_Status = BindEditorDeletedStatus();
	}

	// 键面二级揭示：卡片级 RequestReveal 只能把整张键盘卡拉进视口，窗口很矮时
	// 目标键仍在折叠线以下。渲染 bind 卡期间把 deck 的滚动区记在这里，DrawKey
	// 就能把具体那颗键再滚一次；渲染结束立刻清空，搜索页等其它入口复用这张卡时
	// 不会拿别的页面的滚动区去滚。
	CScrollRegion *g_pBindDeckScrollRegion = nullptr;
	qm_bind_studio::CKeyboard2DRenderer g_BindKeyboard2DRenderer;
	qm_keyboard3d::CKeyboard3DRenderer g_BindKeyboard3DRenderer;
	CUIRect g_BindViewport3DRect{};
	float g_PendingBindWheelDelta = 0.0f;
	int g_WorkspaceInspectorTab = 0; // 0 = Inspector, 1 = Overview, 2 = RGB
	int g_SelectedRgbPreset = 0;
	using qm_bind_studio::ECanvasMode;
	ECanvasMode g_BindStudioCanvasMode = ECanvasMode::KEYBOARD_2D;
	qm_bind_studio::SChromeState g_BindStudioChrome{};
	qm_bind_studio::SLayoutRects g_BindStudioLayout{};

	ColorRGBA StudioHudSurface(float AlphaScale)
	{
		return ResolveConfiguredInterfaceSurface(std::clamp(AlphaScale, 0.0f, 1.0f), ui_token::panel::SURFACE_COLOR_SCALE);
	}

	ColorRGBA StudioControlSurface(CUi *pUi, bool Selected, bool Hovered, float Alpha)
	{
		const auto &Control = pUi->QmControlTheme();
		if(Selected)
			return Control.m_Accent.WithMultipliedAlpha(0.92f * Alpha);
		if(Hovered)
			return Control.m_SurfaceHovered.WithMultipliedAlpha(Alpha);
		return Control.m_Surface.WithMultipliedAlpha(0.76f * Alpha);
	}

	void DrawStudioGlassPanel(CUi *pUi, const CUIRect &Rect, const ColorRGBA &Fill, const ColorRGBA &Border, float Radius)
	{
		if(pUi == nullptr || Rect.w <= 0.0f || Rect.h <= 0.0f)
			return;
		// CUIRect::Draw 在半透明底色下自动应用高斯模糊背景与全局圆角曲线
		Rect.Draw(Fill, IGraphics::CORNER_ALL, Radius);
		if(Border.a > 0.0f)
		{
			SRoundedSurfaceParams BorderParams;
			BorderParams.m_Radius = Radius;
			BorderParams.m_BorderWidth = ui_token::bind_studio::BORDER_WIDTH;
			BorderParams.m_BorderOnly = true;
			DrawRoundedSurface(pUi, Rect, ui_token::color::COLOR_TRANSPARENT, Border, BorderParams);
		}
	}

	void ResolveStudioKeyLabel(
		const qm_keyboard3d::CKeyboard3DRenderer &Renderer,
		CGameClient *pGameClient,
		int DdnetKey,
		int ModifierMask,
		char *pOut,
		size_t OutSize)
	{
		if(pOut == nullptr || OutSize == 0)
			return;
		pOut[0] = '\0';
		if(DdnetKey == KEY_UNKNOWN)
			return;

		if(g_BindStudioCanvasMode == ECanvasMode::KEYBOARD_3D)
		{
			for(const auto &Placement : Renderer.Geometry().m_vKeys)
			{
				if(Placement.m_DdnetKey != DdnetKey)
					continue;
				const std::string Legend = qm_keyboard3d::ResolveKeyDisplayLegend(Placement, Renderer.LegendMode(), Renderer.ModelId());
				if(Legend.empty())
					break;
				std::string Prefix;
				if((ModifierMask & ModifierBit(KeyModifier::CTRL)) != 0)
					Prefix += "Ctrl+";
				if((ModifierMask & ModifierBit(KeyModifier::ALT)) != 0)
					Prefix += "Alt+";
				if((ModifierMask & ModifierBit(KeyModifier::SHIFT)) != 0)
					Prefix += "Shift+";
				if((ModifierMask & ModifierBit(KeyModifier::GUI)) != 0)
					Prefix += "Win+";
				str_copy(pOut, (Prefix + Legend).c_str(), OutSize);
				return;
			}
		}

		if(pGameClient != nullptr)
			pGameClient->m_Binds.GetKeyBindName(DdnetKey, ModifierMask, pOut, OutSize);
		if(pOut[0] != '\0')
		{
			for(size_t i = 0; pOut[i] != '\0'; ++i)
			{
				if(pOut[i] >= 'a' && pOut[i] <= 'z')
					pOut[i] = static_cast<char>(pOut[i] - 'a' + 'A');
			}
		}
	}

	void PlayBindStudioKeySound(CGameClient *pGameClient, int DdnetKey)
	{
		if(pGameClient == nullptr || pGameClient->Sound() == nullptr || !pGameClient->Sound()->IsSoundEnabled())
			return;

		static ISound *s_pBoundSound = nullptr;
		static int s_aSampleIds[4] = {-1, -1, -1, -1};
		ISound *pSound = pGameClient->Sound();
		if(s_pBoundSound != pSound || s_aSampleIds[0] < 0)
		{
			s_pBoundSound = pSound;
			const auto LoadVariant = [pSound](qm_keyboard3d::ESwitchSoundVariant Variant, const char *pName) -> int {
				const std::vector<int16_t> vPcm = qm_keyboard3d::SynthesizeSwitchClickPcm(Variant, 48000);
				return pSound->LoadRawPcmFromMem(vPcm.data(), static_cast<int64_t>(vPcm.size()), 48000, 1, false, pName);
			};
			s_aSampleIds[0] = LoadVariant(qm_keyboard3d::ESwitchSoundVariant::ALPHA, "qm_key3d_alpha");
			s_aSampleIds[1] = LoadVariant(qm_keyboard3d::ESwitchSoundVariant::MODIFIER, "qm_key3d_mod");
			s_aSampleIds[2] = LoadVariant(qm_keyboard3d::ESwitchSoundVariant::SPACE_THOCK, "qm_key3d_space");
			s_aSampleIds[3] = LoadVariant(qm_keyboard3d::ESwitchSoundVariant::MOUSE_MICROSWITCH, "qm_key3d_mouse");
		}

		int VariantIdx = 0;
		if(DdnetKey >= KEY_MOUSE_1 && DdnetKey <= KEY_MOUSE_WHEEL_RIGHT)
			VariantIdx = 3;
		else if(DdnetKey == KEY_SPACE || DdnetKey == KEY_RETURN || DdnetKey == KEY_BACKSPACE || DdnetKey == KEY_KP_ENTER)
			VariantIdx = 2;
		else if(DdnetKey == KEY_TAB || DdnetKey == KEY_CAPSLOCK || DdnetKey == KEY_ESCAPE || (DdnetKey >= KEY_LCTRL && DdnetKey <= KEY_RGUI))
			VariantIdx = 1;

		const int SampleId = s_aSampleIds[VariantIdx] >= 0 ? s_aSampleIds[VariantIdx] : s_aSampleIds[0];
		if(SampleId >= 0)
			pGameClient->m_Sounds.PlaySample(CSounds::CHN_GUI, SampleId, 0, 0.42f);
	}

	void StudioToolTip(CTooltips *pTooltips, const void *pId, const CUIRect *pRect, const char *pText)
	{
		if(pTooltips == nullptr || pId == nullptr || pRect == nullptr || pText == nullptr || pText[0] == '\0')
			return;
		// 工作室统一通过矩形悬浮触发（禁用按钮同样可提示）并统一悬停延迟与动画曲线。
		pTooltips->DoToolTipForRect(pId, pRect, pText);
		pTooltips->SetFadeTime(pId, ui_token::bind_studio::TOOLTIP_DELAY_SECONDS);
	}

	int RenderStudioIconButton(CUi *pUi, CButtonContainer *pButton, EQmIcon Icon, const char *pFallbackIcon, int Checked, const CUIRect &Rect, bool Enabled = true)
	{
		return ui_widget::DoIconButton(
			ui_widget::ControlContext(pUi),
			pButton,
			Icon,
			pFallbackIcon,
			Checked,
			Rect,
			BUTTONFLAG_LEFT,
			IGraphics::CORNER_ALL,
			Enabled,
			std::nullopt,
			true,
			nullptr,
			nullptr,
			-1.0f,
			std::nullopt);
	}

	bool RenderStudioChipButton(
		CUi *pUi,
		ITextRender *pTextRender,
		CButtonContainer *pButton,
		const char *pLabel,
		const CUIRect &Rect,
		float FontSize,
		float Scale,
		bool Selected,
		float Alpha = 1.0f,
		bool Enabled = true)
	{
		if(Rect.w <= 1.0f || Rect.h <= 1.0f)
			return false;
		const bool Hovered = Enabled && pUi->MouseInside(&Rect);
		const ColorRGBA BaseFill = StudioControlSurface(pUi, Selected, Hovered, Alpha);
		const ColorRGBA Border = Selected ? BindEditorAccent(pUi).WithMultipliedAlpha(Alpha) :
					 Hovered  ? ui_token::bind_studio::BORDER_GLASS_HOVER.WithMultipliedAlpha(Alpha) :
						    ui_token::bind_studio::BORDER_GLASS.WithMultipliedAlpha(Alpha);
		DrawRoundedSurface(pUi, Rect, BaseFill, Border, ui_token::bind_studio::RADIUS_PILL, ui_token::bind_studio::BORDER_WIDTH);
		CUiScopedSurfaceText SurfaceText(pTextRender, BaseFill);
		if(!Enabled)
			pTextRender->TextColor(ui_token::color::TEXT_DISABLED.WithMultipliedAlpha(Alpha));
		SLabelProperties Props;
		Props.m_MaxWidth = std::max(1.0f, Rect.w - 6.0f * Scale);
		Props.m_EllipsisAtEnd = true;
		Props.m_MinimumFontSize = std::max(6.5f, FontSize * 0.78f);
		pUi->DoLabel(&Rect, pLabel, FontSize, TEXTALIGN_MC, Props);
		if(!Enabled)
			pTextRender->TextColor(pTextRender->DefaultTextColor());
		return Enabled && pUi->DoButtonLogic(pButton, Selected ? 1 : 0, &Rect, BUTTONFLAG_LEFT) != 0;
	}

	// 工作室抽屉里的数值：统一走 IntegerField（输入框 + 提交回落 + 范围夹紧），
	// 不再用「- / 值 / +」三段胶囊。单位占右侧固定槽，输入框本体不动。
	// 返回 true 表示本帧值发生了变化。
	bool RenderStudioNumberField(
		const IUiContext &Ctx,
		CLineInputNumber *pInput,
		int *pValue,
		int Min,
		int Max,
		const CUIRect &Rect,
		const char *pSuffix,
		float FontSize,
		float Alpha,
		bool Enabled = true)
	{
		if(Ctx.m_pUi == nullptr || pInput == nullptr || pValue == nullptr || Rect.w <= 1.0f || Rect.h <= 1.0f)
			return false;
		CUiScopedControlAlphaScale AlphaScope(Ctx.m_pUi, Alpha);
		const float FieldSize = std::min(FontSize, Rect.h * CUi::ms_FontmodHeight);
		CUIRect FieldRect = Rect;
		CUIRect SuffixRect;
		if(pSuffix != nullptr && pSuffix[0] != '\0')
		{
			const float SuffixW = std::max(15.0f * Ctx.m_UiScale, FieldSize * 1.9f);
			Rect.VSplitRight(SuffixW, &FieldRect, &SuffixRect);
		}
		ui_widget::STextFieldOptions Options;
		Options.m_FontSize = FieldSize;
		Options.m_TextAlign = TEXTALIGN_MC;
		const int Before = *pValue;
		if(Enabled && !Ctx.m_pUi->RenderOnly())
			ui_widget::IntegerField(Ctx, pInput, pValue, Min, Max, FieldRect, Options);
		if(SuffixRect.w > 0.0f)
		{
			ITextRender *pTextRender = Ctx.m_pUi->TextRender();
			pTextRender->TextColor(ui_token::color::TEXT_TIP);
			Ctx.m_pUi->DoLabel(&SuffixRect, pSuffix, FieldSize, TEXTALIGN_MC);
			pTextRender->TextColor(pTextRender->DefaultTextColor());
		}
		return *pValue != Before;
	}

	// 小数数值（灯效频率 0.2–4.0Hz）：整数输入框无法表达一位小数，
	// 这里走文本输入 + 提交时解析，失焦/回车才写回，输入过程中不覆盖用户按键。
	bool RenderStudioDecimalField(
		const IUiContext &Ctx,
		CLineInputBuffered<32> *pInput,
		float *pValue,
		float Min,
		float Max,
		const CUIRect &Rect,
		const char *pSuffix,
		float FontSize,
		float Alpha,
		bool Enabled = true)
	{
		if(Ctx.m_pUi == nullptr || pInput == nullptr || pValue == nullptr || Rect.w <= 1.0f || Rect.h <= 1.0f)
			return false;
		CUiScopedControlAlphaScale AlphaScope(Ctx.m_pUi, Alpha);
		const float FieldSize = std::min(FontSize, Rect.h * CUi::ms_FontmodHeight);
		CUIRect FieldRect = Rect;
		CUIRect SuffixRect;
		if(pSuffix != nullptr && pSuffix[0] != '\0')
		{
			const float SuffixW = std::max(15.0f * Ctx.m_UiScale, FieldSize * 1.9f);
			Rect.VSplitRight(SuffixW, &FieldRect, &SuffixRect);
		}

		char aFormatted[32];
		str_format(aFormatted, sizeof(aFormatted), "%.1f", std::clamp(*pValue, Min, Max));
		// 未聚焦时只显示「一位小数」的规范值；聚焦时把用户输入原样交给输入框，
		// 不再回写格式化文本（否则每敲一个字符都会被改回上一位小数）。
		if(!pInput->IsActive() && str_comp(pInput->GetString(), aFormatted) != 0)
			pInput->Set(aFormatted);

		const bool Editable = Enabled && !Ctx.m_pUi->RenderOnly();
		ui_widget::SInputFieldOptions Options;
		Options.m_FontSize = FieldSize;
		Options.m_TextAlign = TEXTALIGN_MC;
		Options.m_ProcessInput = Editable;
		ui_widget::InputField(Ctx, pInput, FieldRect, Options);

		bool Changed = false;
		// 边打边解析：文本是合法数字且落在范围内才写回；空串、只有小数点这类
		// 中断态保持不动，避免用户刚输入「0.」就被夹到下限。
		if(Editable && pInput->IsActive())
		{
			const char *pText = pInput->GetString();
			bool Parsable = pText[0] != '\0';
			for(const char *pCursor = pText; Parsable && *pCursor != '\0'; ++pCursor)
				Parsable = (*pCursor >= '0' && *pCursor <= '9') || *pCursor == '.' || *pCursor == '-' || *pCursor == '+';
			if(Parsable)
			{
				const float Parsed = static_cast<float>(strtod(pText, nullptr));
				if(std::isfinite(Parsed))
				{
					const float Clamped = std::round(std::clamp(Parsed, Min, Max) * 10.0f) * 0.1f;
					if(std::abs(Clamped - *pValue) > 0.001f)
					{
						*pValue = Clamped;
						Changed = true;
					}
				}
			}
		}
		if(SuffixRect.w > 0.0f)
		{
			ITextRender *pTextRender = Ctx.m_pUi->TextRender();
			pTextRender->TextColor(ui_token::color::TEXT_TIP);
			Ctx.m_pUi->DoLabel(&SuffixRect, pSuffix, FieldSize, TEXTALIGN_MC);
			pTextRender->TextColor(pTextRender->DefaultTextColor());
		}
		return Changed;
	}

	// 工作室里「一排等分选项」统一走胶囊滑块：容器与滑块由 CapsuleTabBar 画，
	// 文字、悬浮与按下反馈由 DoButton_MenuTab（CapsuleTab=true）画——同一件视觉
	// 在抽屉、灵动岛与设置页里必须来自同一处，不再自绘一排按钮。
	// Alpha 用于灵动岛展开/收起时整排一起淡入淡出。
	int RenderStudioCapsuleStrip(
		CMenus &Menus,
		const IUiContext &Ctx,
		uint64_t GroupId,
		CButtonContainer *pButtons,
		const char *const *ppLabels,
		int Count,
		int CurrentIndex,
		const CUIRect &Rect,
		const ColorRGBA &SurfaceColor,
		float FontSize,
		float Alpha = 1.0f)
	{
		if(Ctx.m_pUi == nullptr || pButtons == nullptr || ppLabels == nullptr || Count <= 0 || Count > 16 ||
			Rect.w <= 1.0f || Rect.h <= 1.0f)
			return CurrentIndex;
		CUIRect aSlots[16];
		CUIRect Remainder = Rect;
		const float SlotWidth = Rect.w / static_cast<float>(Count);
		for(int Index = 0; Index < Count; ++Index)
			Remainder.VSplitLeft(SlotWidth, &aSlots[Index], &Remainder);

		CUiScopedControlAlphaScale AlphaScope(Ctx.m_pUi, Alpha);
		const ui_widget::SCapsuleTabBarStyle Style = Menus.CapsuleTabBarStyleFor(SurfaceColor);
		const int Next = ui_widget::CapsuleTabBar(Ctx, GroupId, aSlots, Count, CurrentIndex, Style);
		for(int Index = 0; Index < Count; ++Index)
			Menus.DoButton_MenuTab(&pButtons[Index], ppLabels[Index], Next == Index, &aSlots[Index], IGraphics::CORNER_ALL,
				nullptr, nullptr, nullptr, nullptr, ui_token::bind_studio::RADIUS_PILL, nullptr, nullptr, FontSize, true);
		return Next;
	}

	// 配列规格只包含键位、名称和尺寸。两种视图共用，不在每帧构造六份键盘。
	const qm_keyboard3d::SKeyboardModelSpec &StudioModelSpec(qm_keyboard3d::EKeyboardModelId Id)
	{
		static const auto s_aModels = [] {
			std::array<qm_keyboard3d::SKeyboardModelSpec, static_cast<size_t>(qm_keyboard3d::EKeyboardModelId::NUM_MODELS)> aModels;
			for(size_t i = 0; i < aModels.size(); ++i)
				aModels[i] = qm_keyboard3d::BuildKeyboardModelSpec(static_cast<qm_keyboard3d::EKeyboardModelId>(i));
			return aModels;
		}();
		return s_aModels[std::clamp(static_cast<int>(Id), 0, static_cast<int>(s_aModels.size()) - 1)];
	}

	void LoadBindStudioConfig()
	{
		const auto ModelId = static_cast<qm_keyboard3d::EKeyboardModelId>(std::clamp(g_Config.m_QmBindStudioModel, 0, static_cast<int>(qm_keyboard3d::EKeyboardModelId::NUM_MODELS) - 1));
		const auto FinishId = static_cast<qm_keyboard3d::EMaterialFinishId>(std::clamp(g_Config.m_QmBindStudioFinish, 0, static_cast<int>(qm_keyboard3d::EMaterialFinishId::NUM_FINISHES) - 1));
		const auto LightId = static_cast<qm_keyboard3d::EStudioPresetId>(std::clamp(g_Config.m_QmBindStudioLighting, 0, static_cast<int>(qm_keyboard3d::EStudioPresetId::NUM_PRESETS) - 1));
		const auto CamId = static_cast<qm_keyboard3d::ECameraPresetId>(std::clamp(g_Config.m_QmBindStudioCamera, 0, static_cast<int>(qm_keyboard3d::ECameraPresetId::NUM_PRESETS) - 1));
		const auto LegendId = static_cast<qm_keyboard3d::ELegendMode>(std::clamp(g_Config.m_QmBindStudioLegend, 0, static_cast<int>(qm_keyboard3d::ELegendMode::COMPACT)));
		const auto MoldId = static_cast<qm_keyboard3d::EMouseMoldId>(std::clamp(g_Config.m_QmBindStudioMouseMold, 0, static_cast<int>(qm_keyboard3d::EMouseMoldId::NUM_MOLDS) - 1));
		const auto MouseFinishId = static_cast<qm_keyboard3d::EMouseFinishId>(std::clamp(g_Config.m_QmBindStudioMouseFinish, 0, static_cast<int>(qm_keyboard3d::EMouseFinishId::NUM_FINISHES) - 1));
		const bool BacklightOn = g_Config.m_QmBindStudioBacklight != 0;

		g_BindKeyboard3DRenderer.SetModel(ModelId);
		g_BindKeyboard3DRenderer.SetFinish(FinishId);
		g_BindKeyboard3DRenderer.SetLightingPreset(LightId);
		g_BindKeyboard3DRenderer.SetCameraPreset(CamId);
		g_BindKeyboard3DRenderer.SetLegendMode(LegendId);
		g_BindKeyboard3DRenderer.SetMouseMold(MoldId);
		g_BindKeyboard3DRenderer.SetMouseFinish(MouseFinishId);
		g_BindKeyboard3DRenderer.SetBacklightEnabled(BacklightOn);

		g_SelectedRgbPreset = std::clamp(g_Config.m_QmBindStudioRgbPreset, -1, qm_keyboard3d::NUM_RGB_PRESETS - 1);
		qm_keyboard3d::SRgbProfile Profile = qm_keyboard3d::PresetRgbProfile(std::max(0, g_SelectedRgbPreset));
		if(g_SelectedRgbPreset < 0)
		{
			qm_keyboard3d::SRgbProfile CustomProfile;
			if(qm_keyboard3d::DeserializeRgbProfile(g_Config.m_QmBindStudioRgbZones, CustomProfile))
				Profile = CustomProfile;
		}
		Profile.m_Enabled = BacklightOn;
		g_BindKeyboard3DRenderer.SetRgbProfile(Profile);
	}

	void SaveBindStudioConfig()
	{
		g_Config.m_QmBindStudioModel = static_cast<int>(g_BindKeyboard3DRenderer.ModelId());
		g_Config.m_QmBindStudioFinish = static_cast<int>(g_BindKeyboard3DRenderer.FinishId());
		g_Config.m_QmBindStudioLighting = static_cast<int>(g_BindKeyboard3DRenderer.LightingPreset());
		g_Config.m_QmBindStudioCamera = static_cast<int>(g_BindKeyboard3DRenderer.CameraPreset());
		g_Config.m_QmBindStudioLegend = static_cast<int>(g_BindKeyboard3DRenderer.LegendMode());
		g_Config.m_QmBindStudioMouseMold = static_cast<int>(g_BindKeyboard3DRenderer.MouseMold());
		g_Config.m_QmBindStudioMouseFinish = static_cast<int>(g_BindKeyboard3DRenderer.MouseFinish());
		g_Config.m_QmBindStudioBacklight = g_BindKeyboard3DRenderer.BacklightEnabled() ? 1 : 0;
		g_Config.m_QmBindStudioRgbPreset = std::clamp(g_SelectedRgbPreset, -1, qm_keyboard3d::NUM_RGB_PRESETS - 1);
		if(g_SelectedRgbPreset < 0)
		{
			const std::string Serialized = qm_keyboard3d::SerializeRgbProfile(g_BindKeyboard3DRenderer.RgbProfile());
			str_copy(g_Config.m_QmBindStudioRgbZones, Serialized.c_str(), sizeof(g_Config.m_QmBindStudioRgbZones));
		}
	}

	void RenderStudioModeSelector(CMenus &Menus, const IUiContext &Ctx, const CUIRect &Rect, ColorRGBA Fill, float FontSize)
	{
		static CButtonContainer s_aModeBtns[static_cast<size_t>(ECanvasMode::NUM_MODES)];
		const char *apModeLabels[] = {"2D", "3D", Localize("CFG")};
		const int Current = static_cast<int>(g_BindStudioCanvasMode);
		const int Next = RenderStudioCapsuleStrip(Menus, Ctx,
			g_BindStudioCanvasMode == ECanvasMode::KEYBOARD_2D ? MakeUiScopeHash("qm_bind_2d_modes") : MakeUiScopeHash("qm_bind_studio_mode_strip"), s_aModeBtns,
			apModeLabels, static_cast<int>(std::size(apModeLabels)), Current, Rect, Fill, FontSize);
		if(Next < 0 || Next >= static_cast<int>(ECanvasMode::NUM_MODES) || Next == Current || Ctx.m_pUi->RenderOnly())
			return;
		if(g_BindStudioCanvasMode == ECanvasMode::KEYBOARD_2D || Next == static_cast<int>(ECanvasMode::KEYBOARD_2D))
		{
			if(g_BindStudioCanvasMode == ECanvasMode::KEYBOARD_2D)
				g_BindKeyboard2DRenderer.Release(Ctx.m_pUi->Graphics());
			else
				g_BindKeyboard2DRenderer.m_Pointer = {};
			g_BindStudioChrome = {};
			g_BindStudioLayout = {};
		}
		g_BindStudioCanvasMode = static_cast<ECanvasMode>(Next);
		g_PendingBindWheelDelta = 0.0f;
		if(g_BindStudioCanvasMode == ECanvasMode::CFG_EDITOR)
			g_BindStudioChrome.m_DrawerPinned = false;
		else
		{
			const bool Use3D = g_BindStudioCanvasMode == ECanvasMode::KEYBOARD_3D;
			if(Use3D && !g_Config.m_QmBindStudio3D)
				LoadBindStudioConfig();
			else if(!Use3D && g_Config.m_QmBindStudio3D)
				SaveBindStudioConfig();
			g_Config.m_QmBindStudio3D = Use3D;
			if(!Use3D && g_WorkspaceInspectorTab == 2)
				g_WorkspaceInspectorTab = 0;
		}
	}

	void RenderStudioModelStrip(CMenus &Menus, const IUiContext &Ctx, const CUIRect &Strip, ColorRGBA Fill, float FontSize, bool In3D, float Alpha = 1.0f)
	{
		using qm_keyboard3d::EKeyboardModelId;
		constexpr int Count = static_cast<int>(EKeyboardModelId::NUM_MODELS);
		static CButtonContainer s_aModelBtns[Count];
		const char *apLabels[Count];
		for(int i = 0; i < Count; ++i)
			apLabels[i] = Localize(StudioModelSpec(static_cast<EKeyboardModelId>(i)).m_pShortLabel);
		const int Current = In3D ? static_cast<int>(g_BindKeyboard3DRenderer.ModelId()) : g_Config.m_QmBindStudio2DModel;
		const int Next = RenderStudioCapsuleStrip(Menus, Ctx,
			In3D ? MakeUiScopeHash("qm_bind_studio_model_strip") : MakeUiScopeHash("qm_bind_2d_models"), s_aModelBtns,
			apLabels, Count, Current, Strip, Fill, FontSize, Alpha);
		if(Next < 0 || Next >= Count || Next == Current || Ctx.m_pUi->RenderOnly())
			return;
		if(In3D)
		{
			g_BindKeyboard3DRenderer.SetModel(static_cast<EKeyboardModelId>(Next));
			SaveBindStudioConfig();
		}
		else
		{
			g_Config.m_QmBindStudio2DModel = Next;
			g_BindKeyboard2DRenderer.m_Pointer = {};
		}
	}

	void RenderStudioModifiers(CUi *pUi, SBindEditorUiState &State, CUIRect &Inner, float FontSize, float Scale, float Gap, bool FillRow, float Alpha = 1.0f)
	{
		static constexpr std::array<const char *, 4> s_apModLabels = {"Ctrl", "Alt", "Shift", "Win"};
		static constexpr std::array<int, 4> s_aModIds = {KeyModifier::CTRL, KeyModifier::ALT, KeyModifier::SHIFT, KeyModifier::GUI};
		const float Count = static_cast<float>(s_apModLabels.size());
		const float ButtonWidth = (Inner.w - Gap * (Count - 1.0f)) / Count;
		for(size_t Idx = 0; Idx < s_apModLabels.size(); ++Idx)
		{
			CUIRect ModBtn;
			Inner.VSplitLeft(FillRow ? ButtonWidth : std::min(34.0f * Scale, Inner.w * 0.12f), &ModBtn, &Inner);
			const bool Checked = (State.m_ModifierMask & ModifierBit(s_aModIds[Idx])) != 0;
			if(RenderStudioChipButton(pUi, pUi->TextRender(), &State.m_aModifierButtons[Idx], s_apModLabels[Idx], ModBtn, FontSize, Scale, Checked, Alpha))
			{
				State.m_ModifierMask ^= ModifierBit(s_aModIds[Idx]);
				if(State.m_HasSelected)
					State.m_Selected.m_ModifierMask = State.m_ModifierMask;
				State.m_Error.clear();
			}
			if(!FillRow || Idx + 1 < s_apModLabels.size())
				Inner.VSplitLeft(Gap, nullptr, &Inner);
		}
	}

	void RenderBindKeyCapture(CGameClient *pGameClient, SBindEditorUiState &State, const CUIRect &CaptureRow, float BodySize, bool ReadOnly)
	{
		const bool KeyCaptureActive = pGameClient->m_KeyBinder.IsActive();
		const CBindSlot PreviousSlot = State.ActiveSlot();
		const CKeyBinder::CKeyReaderResult CaptureResult = pGameClient->m_KeyBinder.DoKeyReader(&State.m_CaptureButton, &State.m_ClearCaptureButton, &CaptureRow, PreviousSlot, false, BodySize);
		const bool CaptureStarted = !KeyCaptureActive && pGameClient->m_KeyBinder.IsActive();
		if(!ReadOnly && CaptureStarted)
		{
			State.m_Selected = PreviousSlot;
			State.m_ModifierMask = PreviousSlot.m_ModifierMask;
			State.m_HasSelected = true;
			State.m_CapturePending = true;
		}
		if(!ReadOnly && !pGameClient->m_KeyBinder.IsActive())
			State.m_CapturePending = false;
		if(!ReadOnly && CaptureResult.m_Bind != PreviousSlot)
		{
			if(CaptureResult.m_Bind.m_Key == KEY_UNKNOWN)
			{
				try
				{
					auto vUndo = State.m_vBindUndo;
					RecordBindUndo(vUndo, pGameClient->m_Binds, PreviousSlot);
					std::string Status = BindEditorDeletedStatus();
					if(pGameClient->m_Binds.Rebind(PreviousSlot, CaptureResult.m_Bind, ""))
					{
						State.m_vBindUndo.swap(vUndo);
						State.m_Status.swap(Status);
						State.m_Error.clear();
					}
				}
				catch(const std::bad_alloc &)
				{
				}
				catch(const std::length_error &)
				{
				}
			}
			else
			{
				char aNewKeyName[128];
				pGameClient->m_Binds.GetKeyBindName(CaptureResult.m_Bind.m_Key, CaptureResult.m_Bind.m_ModifierMask, aNewKeyName, sizeof(aNewKeyName));
				const char *pPreviousBinding = pGameClient->m_Binds.Get(PreviousSlot.m_Key, PreviousSlot.m_ModifierMask);
				try
				{
					if(qm_bind_editor::FitsConfigLine(aNewKeyName, pPreviousBinding))
					{
						auto vUndo = State.m_vBindUndo;
						RecordBindUndoTwo(vUndo, pGameClient->m_Binds, PreviousSlot, CaptureResult.m_Bind);
						if(pGameClient->m_Binds.Rebind(PreviousSlot, CaptureResult.m_Bind, pPreviousBinding))
						{
							State.m_vBindUndo.swap(vUndo);
							State.m_Selected = CaptureResult.m_Bind;
							State.m_ModifierMask = CaptureResult.m_Bind.m_ModifierMask;
							State.m_HasSelected = true;
							State.m_KeySelectionHeld = true;
							State.m_Error.clear();
							if(g_BindStudioCanvasMode == ECanvasMode::KEYBOARD_2D)
								g_BindKeyboard2DRenderer.m_Pointer = {};
							else
								g_BindKeyboard3DRenderer.PulseKeyPress(CaptureResult.m_Bind.m_Key, 1.0f);
						}
					}
					else
						SetBindEditorError(State, Localize("This bind is already over the local config line limit."));
				}
				catch(const std::bad_alloc &)
				{
				}
				catch(const std::length_error &)
				{
				}
			}
		}
	}

	void RenderBindUndoButton(CUi *pUi, CGameClient *pGameClient, SBindEditorUiState &State, const CUIRect &UndoRect, bool Studio)
	{
		const bool CanUndo = !State.m_vBindUndo.empty();
		bool UndoClicked = false;
		if(Studio)
		{
			UndoClicked = RenderStudioIconButton(pUi, &State.m_UndoButton, EQmIcon::ARROW_ROTATE_LEFT, FontIcons::FONT_ICON_ARROW_ROTATE_LEFT, 0, UndoRect, CanUndo) != 0;
			StudioToolTip(&pGameClient->m_Tooltips, &State.m_UndoButton, &UndoRect, CanUndo ? Localize("Undo") : Localize("Nothing to undo"));
		}
		else
		{
			UndoClicked = ui_widget::DoIconButton(ui_widget::ControlContext(pUi), &State.m_UndoButton, EQmIcon::ARROW_ROTATE_LEFT, FontIcons::FONT_ICON_ARROW_ROTATE_LEFT, CanUndo ? 0 : -1, UndoRect, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL) != 0;
			pGameClient->m_Tooltips.DoToolTip(&State.m_UndoButton, &UndoRect, Localize("Undo"));
		}
		if(UndoClicked && ApplyBindUndo(State.m_vBindUndo, pGameClient->m_Binds))
		{
			pUi->ReleaseActiveTextInput(&State.m_EditActionInput);
			State.m_EditActionIndex = -1;
			State.m_EditActionRectValid = false;
			State.m_Error.clear();
			State.m_Status.clear();
		}
	}
}

void CMenus::ReleaseBindKeyboard3DPreview()
{
	g_BindKeyboard2DRenderer.Release(Graphics());
	g_BindKeyboard3DRenderer.Release(Graphics());
}

void CMenus::OpenBindEditorWorkspace(int FocusKey, int ModifierMask)
{
	if(!m_BindEditorWorkspaceActive)
	{
		m_BindEditorReturnToStart = m_ShowStart;
		g_BindStudioCanvasMode = qm_bind_studio::KeyboardMode(g_Config.m_QmBindStudio3D != 0);
		g_BindKeyboard2DRenderer.m_Pointer = {};
		g_BindStudioChrome = {};
		g_BindStudioLayout = {};
		if(g_BindStudioCanvasMode == ECanvasMode::KEYBOARD_3D)
			LoadBindStudioConfig();
	}
	m_BindEditorWorkspaceActive = true;
	m_ShowStart = false;
	if(!IsActive())
		SetActive(true);
	SBindEditorUiState &State = BindEditorState();
	if(FocusKey > 0 && FocusKey < KEY_LAST)
	{
		State.m_Selected = CBindSlot(FocusKey, ModifierMask);
		State.m_ModifierMask = ModifierMask;
		State.m_HasSelected = true;
		if(g_BindStudioCanvasMode == ECanvasMode::KEYBOARD_3D)
			g_BindKeyboard3DRenderer.PulseKeyPress(FocusKey, 1.0f);
		g_WorkspaceInspectorTab = 0;
		g_BindKeyboard2DRenderer.m_Pointer = {};
		g_BindStudioChrome.m_DrawerHeldByKeyClick = g_BindStudioCanvasMode == ECanvasMode::KEYBOARD_3D;
	}
	else if(State.m_Selected.m_Key == KEY_UNKNOWN)
	{
		State.m_Selected = CBindSlot(KEY_W, State.m_ModifierMask);
	}
	State.m_Error.clear();
}

void CMenus::CloseBindEditorWorkspace()
{
	if(!m_BindEditorWorkspaceActive)
		return;
	if(g_Config.m_QmBindStudio3D)
		SaveBindStudioConfig();
	SBindEditorUiState &State = BindEditorState();
	if(Ui() != nullptr)
		Ui()->ReleaseActiveTextInput(&State.m_EditActionInput);
	State.m_EditActionIndex = -1;
	State.m_EditActionRectValid = false;
	m_BindEditorWorkspaceActive = false;
	g_BindStudioCanvasMode = qm_bind_studio::KeyboardMode(g_Config.m_QmBindStudio3D != 0);
	g_BindStudioChrome = {};
	g_BindStudioLayout = {};
	g_BindKeyboard2DRenderer.m_Pointer = {};
	g_PendingBindWheelDelta = 0.0f;
	if(Graphics() != nullptr)
		ReleaseBindKeyboard3DPreview();
	if(Client() != nullptr && Client()->State() == IClient::STATE_OFFLINE && m_BindEditorReturnToStart)
		m_ShowStart = true;
}

bool CMenus::BindEditorWorkspaceUsesMenuBackground() const
{
	// 2D 的磨砂底和 CFG 共用菜单背景，3D 自己提供模糊源。
	return m_BindEditorWorkspaceActive && g_BindStudioCanvasMode != ECanvasMode::KEYBOARD_3D;
}

void CMenus::FocusBindKey(int Key, int Modifier)
{
	if(Key <= 0 || Key >= KEY_LAST)
		return;
	SBindEditorUiState &State = BindEditorState();
	State.m_Selected = CBindSlot(Key, Modifier);
	State.m_ModifierMask = Modifier;
	State.m_HasSelected = true;
	State.m_KeySelectionHeld = true;
	State.m_Error.clear();
	g_BindKeyboard3DRenderer.PulseKeyPress(Key, 1.0f);
	if(m_BindEditorWorkspaceActive)
	{
		g_WorkspaceInspectorTab = 0;
		g_BindKeyboard2DRenderer.m_Pointer = {};
		g_BindStudioChrome.m_DrawerHeldByKeyClick = g_BindStudioCanvasMode == ECanvasMode::KEYBOARD_3D;
		return;
	}
	m_SettingsCardDeck.RequestReveal("qm:bind_editor");
	State.m_RevealSelectedKey = true;
}

void CMenus::RenderSettingsQmClientBindDeck(CUIRect MainView, const bool PrewarmOnly)
{
	const bool ReadOnly = PrewarmOnly || Ui()->RenderOnly();
	const SSettingsContentMetrics Metrics = ResolveSettingsContentMetrics(MainView.w);
	const float UiScale = Metrics.m_UiScale;
	const SSettingsPageLayoutFrame Page = SettingsPageLayout(MainView, UiScale);
	IUiContext CardCtx = SettingsUiContext("settings_controls_bind", UiScale);
	if(ReadOnly)
	{
		CardCtx.m_pAnim = nullptr;
		CardCtx.m_pTree = nullptr;
	}

	static CScrollRegion s_ScrollRegion;
	static qm_card_order::CModel s_PrewarmOrderModel;
	static CSettingsCardDeck s_PrewarmDeck;
	static bool s_PrewarmOrderInitialized = false;
	if(ReadOnly && !s_PrewarmOrderInitialized)
	{
		s_PrewarmOrderModel.LoadMerged("", qm_card_registry::BuildDefaultEntries());
		s_PrewarmOrderInitialized = true;
	}

	qm_card_catalog::SQmCardBuildContext Context;
	Context.m_pMenus = this;
	Context.m_ReadOnly = ReadOnly;
	Context.m_Page = Page;
	Context.m_Metrics = Metrics;
	Context.m_LabelWidth = ResolveSettingsCardLabelWidth(Page.m_TwoColumns ? Page.m_aColumns[0].w : Page.m_ContentViewport.w, Metrics);
	Context.m_UiContext = CardCtx;
	const uint64_t CardLayoutRevision = str_quickhash("settings-controls-bind") ^ GameClient()->m_Binds.Revision();
	const uint64_t DefinitionsRevision = ResolveSettingsCardDefinitionsRevision(m_SettingsCardDeckDisplayCycle, m_MenuTextPoolGeneration, MainView.w, CardLayoutRevision);
	const auto BuildDefinitions = [Context](std::vector<SSettingsCardDefinition> &vCards) {
		SSettingsCardDefinition Definition;
		if(qm_card_catalog::BuildBindCard(Context, Definition))
			vCards.push_back(std::move(Definition));
		if(qm_card_catalog::BuildBindOverviewCard(Context, Definition))
			vCards.push_back(std::move(Definition));
	};

	const SQmResolvedScrollPolicy ScrollPolicy = QmResolveScrollPolicy({EQmScrollProfile::SETTINGS_OUTER}, UiScale, 0.0f);
	const CScrollRegionParams ScrollParams = QmScrollRegionParamsFromPolicy(ScrollPolicy);
	SSettingsCardDeckInput InputState;
	InputState.m_MouseX = ReadOnly ? 0.0f : Ui()->MouseX();
	InputState.m_MouseY = ReadOnly ? 0.0f : Ui()->MouseY();
	InputState.m_MousePressed = !ReadOnly && Ui()->MouseButtonClicked(0);
	InputState.m_MouseDown = !ReadOnly && Ui()->MouseButton(0);
	InputState.m_MouseReleased = !ReadOnly && !InputState.m_MouseDown && Ui()->LastMouseButton(0);
	InputState.m_CtrlPressed = !ReadOnly && Input()->ModifierIsPressed();
	InputState.m_AllowHeaderDrag = !ReadOnly;
	InputState.m_FrameDt = GameClient()->UiRuntimeV2()->FrameDt();
	InputState.m_pScrollParams = Ui()->MeasurementOnly() ? nullptr : &ScrollParams;
	qm_card_order::CModel &OrderModel = Ui()->MeasurementOnly() ? s_PrewarmOrderModel : SettingsCardOrderModel();
	CSettingsCardDeck &CardDeck = Ui()->MeasurementOnly() ? s_PrewarmDeck : m_SettingsCardDeck;
	g_pBindDeckScrollRegion = ReadOnly ? nullptr : &s_ScrollRegion;
	const SSettingsCardDeckResult DeckResult = CardDeck.RenderCached(CardCtx, Page, "controls", DefinitionsRevision, BuildDefinitions, OrderModel, Ui()->MeasurementOnly() ? nullptr : &s_ScrollRegion, InputState, SettingsCardMotionSpec(), SettingsCardDeckVisualOptions());
	g_pBindDeckScrollRegion = nullptr;
	if(!ReadOnly && DeckResult.m_OrderChanged)
		SaveSettingsCardOrderModel();
}

void CMenus::RenderSettingsQmClientBindCard(CUIRect &Content, const bool PrewarmOnly)
{
	const bool ReadOnly = PrewarmOnly || Ui()->RenderOnly();
	SBindEditorUiState &State = BindEditorState();
	const SSettingsContentMetrics Metrics = ResolveSettingsContentMetrics(Content.w);
	const float LineHeight = Metrics.m_LineHeight;
	const float LineSpacing = Metrics.m_LineSpacing;
	const float BodySize = Metrics.m_BodySize;

	const bool Stacked = Content.w < 760.0f;
	const float Inset = LineSpacing * 0.75f;
	const float LeftWidth = std::min(Content.w * 0.72f, Content.w - 220.0f) - 2.0f * Inset;
	CUIRect Columns = Content;
	Columns.VMargin(Inset, &Columns);
	static SSettingsContentColumnsState s_Columns;
	const auto RenderKeyboard = [&](CUIRect &Left) {
		CSettingsContentLayoutFlow Flow(Left);
		const CUIRect KeyboardStart = Left;
		int KeyRow = 0;
		// 键面唯一网格：键盘排、鼠标排和修饰键共用同一套单元宽、行高与间隙，
		// 同一块键面里所有键因此同高同宽，长键只按 m_Units 拉宽。
		// 22.5 单元：主键区 15 + 间隔 .25 + 导航 3 + 间隔 .25 + 小键盘 4，
		// 六行总和完全一致，最右边缘因此落在同一条竖线上。
		constexpr float KeyGridColumns = 22.5f;
		// 修饰键占 2.5 单元：和普通键同一套几何，宽度只为容纳 Shift 这类整词。
		constexpr float ModifierUnits = 2.5f;
		const float KeyUnit = std::max(1.0f, Left.w / KeyGridColumns);
		// 键帽铺满槽位之后统一用窄缝：缝隙只留 1px 级别的呼吸，不再出现缝比键帽宽。
		const float KeyGap = std::max(2.0f, KeyUnit * 0.10f);
		const float KeyRowHeight = LineHeight * 1.25f;
		// 键与空白走同一套宽度公式，行尾右边缘才不会因为"空白不少减一个缝"而参差。
		const auto KeyTileWidth = [KeyUnit, KeyGap](const float Units) { return std::max(1.0f, KeyUnit * Units - KeyGap); };
		// 按键名沿用键帽标识，避免翻译成普通词义。
		static constexpr std::array<const char *, 4> s_apModifierLabels = {"Ctrl", "Alt", "Shift", "Win"};
		static constexpr std::array<int, 4> s_aModifierIds = {KeyModifier::CTRL, KeyModifier::ALT, KeyModifier::SHIFT, KeyModifier::GUI};
		CUIRect ModifierRow;
		if(Flow.Control("bind-modifiers", KeyRowHeight, ModifierRow))
		{
			for(size_t Index = 0; Index < s_apModifierLabels.size(); ++Index)
			{
				const CUIRect Button{ModifierRow.x + (float)Index * KeyUnit * ModifierUnits, ModifierRow.y, KeyTileWidth(ModifierUnits), ModifierRow.h};
				const bool Checked = (State.m_ModifierMask & ModifierBit(s_aModifierIds[Index])) != 0;
				ui_widget::SButtonSurfaceOptions Options;
				// 修饰键与普通键共用同一套几何，只靠选中填充色区分开关状态。
				Options.m_Selected = Checked;
				const ColorRGBA Fill = ui_widget::DrawButtonSurface(ui_widget::ControlContext(Ui()), &State.m_aModifierButtons[Index], Button, Options);
				CUiScopedSurfaceText SurfaceText(TextRender(), Fill);
				Ui()->DoLabel(&Button, s_apModifierLabels[Index], std::min(BodySize, Button.h * CUi::ms_FontmodHeight), TEXTALIGN_MC);
				if(!ReadOnly && Ui()->DoButtonLogic(&State.m_aModifierButtons[Index], Checked, &Button, BUTTONFLAG_LEFT))
				{
					State.m_ModifierMask ^= ModifierBit(s_aModifierIds[Index]);
					if(State.m_HasSelected)
						State.m_Selected.m_ModifierMask = State.m_ModifierMask;
					State.m_Error.clear();
				}
			}
		}
		Flow.Space(LineSpacing);
		if(!Flow.Declaring())
			State.m_KeyButtonCount = 0;
		// 抬起即解除"按下期间冻结"：按下到松手之间悬停不改变选中，松手后立刻恢复悬停跟随。
		// 真正落在某颗键上的点击会在下面 DoButtonLogic 返回时重新置位，保留用户点选的那颗键。
		if(!ReadOnly && State.m_KeyPressFrozen && !Ui()->MouseButton(0))
		{
			State.m_KeyPressFrozen = false;
			State.m_KeySelectionHeld = false;
		}
		// 松手且指针在键盘区外才解除冻结。鼠标按着不放（拖出键盘区再拖回来）时也保持冻结，
		// 否则拖动中途悬停会重新接管选中，和"按下到松手之间悬停不改变选中"相矛盾。
		if(!ReadOnly && !Ui()->MouseButton(0) && !Ui()->MouseInside(&State.m_KeyboardRect))
			State.m_KeySelectionHeld = false;

		// 键面文字最小字号：键宽不够时一直缩到大约原字号的六成再省略号。
		// Enter / Home / Down / Right 这些名字比单个字母长，只缩到 TIP 会被截成
		// Ent / Ho / Do / Rig，玩家认不出是哪个键，所以下限要低于 TIP。
		const float MinKeyLabelSize = ui_token::font::TIP * 0.62f * Metrics.m_UiScale;
		// 左键在键面上按下就冻结悬停跟随：DoButtonLogic 只在抬起时返回 1，若等它标记，
		// 按住不放把鼠标拖到数字键盘区或别的键上时，悬停会把选中抢走或跳走。
		// 冻结建立在"按下的那颗键"上，所以在键盘空白处、修饰键上按下不会顺手冻住悬停。
		// 鼠标图和键帽共用这一段：两种键面是同一套按下语义。
		const auto NoteZonePress = [this, &State, ReadOnly](const bool Hovered) {
			if(!ReadOnly && Hovered && Ui()->MouseButtonClicked(0) != 0)
			{
				State.m_KeySelectionHeld = true;
				State.m_KeyPressFrozen = true;
			}
		};
		// 键面通用状态层：选中/悬停描边、已绑定下划线、冲突点与点击写回。
		// 键盘键帽和鼠标图共用这一份实现，两边的选中语义、描边宽度和冲突标记不会再各写一套。
		const auto DrawZoneState = [this, &State, ReadOnly](const CBindSlot &Slot, const CUIRect &Rect, const CUIRect &Plate, const float Radius, const int Corners, const bool Hovered, const bool Selected, const float DotInset, const int BoundStyle, const CButtonContainer *pButton) -> int {
			// 选中：沿表面补一圈强调色描边（不按命中矩形画，避免描边离表面一圈）。
			if(Selected)
				DrawRoundedSurface(Ui(), Plate, ui_token::color::COLOR_TRANSPARENT, BindEditorAccent(Ui()), Radius, ui_token::feedback::ICON_BORDER_WIDTH, Corners);
			// 悬停但未选中：白色高亮描边（和其它按钮悬停同源），让「鼠标在这」和「选中了」分得开。
			else if(Hovered)
				DrawRoundedSurface(Ui(), Plate, ui_token::color::COLOR_TRANSPARENT, ui_token::feedback::ACTIVE_BORDER, Radius, ui_token::feedback::ICON_BORDER_WIDTH, Corners);
			// 已绑定标记：键帽贴着底边一条 2px 强调色下划线；鼠标区域改成居中的一小截短划，
			// 贴在圆角底边上会从圆弧两侧戳出去，整条又太抢眼。两种都用主题强调色。
			if(GameClient()->m_Binds.Get(Slot)[0] != '\0')
			{
				if(BoundStyle == 0)
				{
					const float Thickness = 2.0f * ui_token::feedback::ICON_BORDER_WIDTH;
					const float UnderlineInset = std::min(Radius, Plate.w * 0.2f);
					const CUIRect Underline{Plate.x + UnderlineInset, Plate.y + Plate.h - Thickness, std::max(1.0f, Plate.w - 2.0f * UnderlineInset), Thickness};
					DrawRoundedSurface(Ui(), Underline, Ui()->ScaleControlAlpha(BindEditorAccent(Ui())), ui_token::color::COLOR_TRANSPARENT, Thickness * 0.5f);
				}
				else if(BoundStyle == 1)
				{
					// 鼠标区域：居中的一截强调色短划，离底边留一档，不压住板上文字。
					const float Thickness = std::max(1.0f, 1.5f * ui_token::feedback::ICON_BORDER_WIDTH);
					const float UnderlineWidth = std::min(Plate.w * 0.5f, std::max(Thickness, Plate.h * 0.9f));
					const CUIRect Underline{Plate.x + (Plate.w - UnderlineWidth) * 0.5f, Plate.y + Plate.h - Thickness - std::max(1.5f, Plate.h * 0.06f), UnderlineWidth, Thickness};
					DrawRoundedSurface(Ui(), Underline, Ui()->ScaleControlAlpha(BindEditorAccent(Ui())).WithMultipliedAlpha(0.85f), ui_token::color::COLOR_TRANSPARENT, Thickness * 0.5f);
				}
			}
			if(pButton == nullptr)
				return 0;
			return ReadOnly ? 0 : Ui()->DoButtonLogic(pButton, Selected ? 1 : 0, &Rect, BUTTONFLAG_LEFT);
		};
		const auto DrawKey = [this, &State, ReadOnly, BodySize, MinKeyLabelSize, &NoteZonePress, &DrawZoneState, UiScale = Metrics.m_UiScale](const SBindKeyTile &Tile, const CUIRect &Rect) {
			if(Tile.m_Spacer)
				return;
			if(State.m_KeyButtonCount >= (int)State.m_aKeyButtons.size())
				return;
			const CBindSlot Slot(Tile.m_Key, State.m_ModifierMask);
			// 悬停判定用纯几何、且不看趟次：这张卡会走「交互趟 + 背景出图趟」，
			// 最终出图那一趟 RenderOnly() 为真，任何 ReadOnly/MouseHovered 条件都会把
			// 边框高亮挡掉——之前键面看起来「没有悬浮」就是这个原因。
			const bool Hovered = Ui()->MouseInside(&Rect);
			// 悬停只负责视觉反馈，绝不写选中：选中是点击结果，只有点了别的键才换。
			// 早期版本用悬停跟随选中，结果鼠标一移开就"选中没了、右边的已绑定功能也换人"。
			NoteZonePress(Hovered);
			const bool Selected = State.m_HasSelected && State.m_Selected == Slot;
			// 行跳转的二级揭示：先登记这颗键（登记即请求滚动到它），再照常绘制。
			if(Selected && State.m_RevealSelectedKey && !ReadOnly && g_pBindDeckScrollRegion != nullptr)
			{
				State.m_RevealSelectedKey = false;
				g_pBindDeckScrollRegion->AddRect(Rect, true);
			}

			// 键帽底板自己画：圆角矩形直接铺满槽位（左右各内缩 1px），不再拿贴图当底板。
			// 贴图是固定比例的方键帽，放进长键槽位只能缩成一小块白方块，蓝条黄点就像
			// 飘在空中；自绘底板之后键帽本体和槽位同宽同高，长键也是完整的一整条。
			const float PlateInset = std::max(1.0f, std::floor(UiScale * 0.5f));
			const CUIRect Plate{Rect.x + PlateInset, Rect.y + PlateInset, std::max(1.0f, Rect.w - 2.0f * PlateInset), std::max(1.0f, Rect.h - 2.0f * PlateInset)};
			const ColorRGBA PlateFill = Selected ? ui_token::color::TINT_CONTROL_SELECTED : Hovered ? ui_token::color::TINT_CONTROL_HOVER :
														  ui_token::color::SURFACE_ELEVATED;
			DrawRoundedSurface(Ui(), Plate, PlateFill, ui_token::color::SURFACE_SHADOW.WithAlpha(0.45f), ui_token::radius::BASE, ui_token::feedback::ICON_BORDER_WIDTH * 0.5f);
			// 键名/图标居中：文字按可用宽度自动缩字号，方向键用箭头字符，避免 Left/Rig 被截断。
			// 命中判定仍然用整个格子 Rect，边缘也点得中。
			CUIRect LabelRect = Plate;
			LabelRect.VMargin(std::max(2.0f, Plate.w * 0.05f), &LabelRect);
			SLabelProperties Props;
			Props.m_MaxWidth = std::max(1.0f, LabelRect.w);
			Props.m_MinimumFontSize = MinKeyLabelSize;
			Props.m_EllipsisAtEnd = true;
			// 非空表示这颗键的名字被截断了，需要悬浮提示补全名。
			const char *pTooltipText = nullptr;
			if(Tile.m_IconId >= 0)
			{
				// 图标路径：由图标绘制按字形包围盒居中，不手填像素偏移。
				const float IconSize = std::min(BodySize * 1.15f, Plate.h * 0.78f);
				Ui()->DoLabel_QmIcon(&LabelRect, (EQmIcon)Tile.m_IconId, Tile.m_pIconGlyph, IconSize, TEXTALIGN_MC);
			}
			else
			{
				// 键名固定字号优先：先按固定字号量一次宽度，放得下就直接画——只量一次、
				// 只请求一套字形。DoLabel 内部开了宽度收缩时会从当前字号逐级 Size-- 量下去，
				// 113 个键 × 十几级 TextWidth、每个字号还要新字形，首帧足以把字体图集顶到扩容
				// （扩容要全量重传两张 16MB 纹理），这就是"刚打开卡一下"的来源。
				// 只有极少数长标签（Backspace / CapsLock）放不下时才降字号，且最多再试三档，
				// 仍放不下就固定到最小档 + 省略号。
				const char *pKeyLabel = Localize(Tile.m_pLabel, Tile.m_pContext != nullptr ? Tile.m_pContext : "");
				const float FixedLabelSize = std::min(BodySize * 0.9f, Plate.h * CUi::ms_FontmodHeight);
				float LabelSize = FixedLabelSize;
				if(TextRender()->TextWidth(LabelSize, pKeyLabel) > LabelRect.w + 0.5f)
				{
					for(int Step = 0; Step < 3 && LabelSize > MinKeyLabelSize && TextRender()->TextWidth(LabelSize, pKeyLabel) > LabelRect.w + 0.5f; ++Step)
						LabelSize = std::max(MinKeyLabelSize, LabelSize * 0.88f);
				}
				// 缩到最小档还是放不下，键帽上就会带省略号：这种键补一条悬浮提示显示全名。
				if(TextRender()->TextWidth(LabelSize, pKeyLabel) > LabelRect.w + 0.5f)
					pTooltipText = pKeyLabel;
				SLabelProperties FixedProps = Props;
				// 字号已经自己算好，关掉内部收缩，避免又一次逐级搜索。
				FixedProps.m_EnableWidthCheck = false;
				Ui()->DoLabel(&LabelRect, pKeyLabel, LabelSize, TEXTALIGN_MC, FixedProps);
			}
			// 状态层与点击写回统一交给 DrawZoneState：键帽和鼠标图的描边、下划线、
			// 冲突点因此永远同一套，不会一边改了另一边忘了跟。
			const CButtonContainer *pButton = State.m_KeyButtonCount < (int)State.m_aKeyButtons.size() ? &State.m_aKeyButtons[State.m_KeyButtonCount] : nullptr;
			const int ButtonResult = DrawZoneState(Slot, Rect, Plate, ui_token::radius::BASE, IGraphics::CORNER_ALL, Hovered, Selected, PlateInset, 0, pButton);
			if(pButton != nullptr)
			{
				++State.m_KeyButtonCount;
				// 只给被截断的键弹提示：完整键名放得下时再弹一次「A」纯属挡视线。
				if(!ReadOnly && pTooltipText != nullptr)
					GameClient()->m_Tooltips.DoToolTipForRect(pButton, &Rect, pTooltipText);
			}
			if(ButtonResult != 0 && !ReadOnly)
			{
				State.m_Selected = Slot;
				State.m_HasSelected = true;
				// 点击后穿过其他键位前往编辑面板时，保留用户明确选中的键。
				State.m_KeySelectionHeld = true;
				State.m_Error.clear();
				State.m_Status.clear();
			}
		};

		// 鼠标不再排成一排键帽：按顶视图自绘一只鼠标，左右键、滚轮三段、滚轮倾斜和
		// 两个侧键各自独立命中。状态（选中/悬停/已绑定/冲突）全部走键帽那套 DrawZoneState。
		// 区域文字：大键用完整键名，滚轮与侧键放不下，用 M3/M4/M5 与箭头，完整名字在悬停提示里。
		static constexpr std::array<const char *, qm_bind_mouse::ZONE_COUNT> s_apZoneLabels = {"Mouse 1", "Mouse 2", nullptr, "M3", nullptr, nullptr, nullptr, "M5", "M4"};
		static constexpr std::array<const char *, qm_bind_mouse::ZONE_COUNT> s_apZoneNames = {"Mouse 1", "Mouse 2", "Wheel up", "Mouse 3", "Wheel down", "Wheel left", "Wheel right", "Mouse 5", "Mouse 4"};
		static constexpr std::array<int, qm_bind_mouse::ZONE_COUNT> s_aZoneIcons = {-1, -1, (int)EQmIcon::CHEVRON_UP, -1, (int)EQmIcon::CHEVRON_DOWN, (int)EQmIcon::CHEVRON_LEFT, (int)EQmIcon::CHEVRON_RIGHT, -1, -1};
		// 字形常量不是 constexpr（textrender.h 里的 static const char *），这里跟着用 static const。
		static const std::array<const char *, qm_bind_mouse::ZONE_COUNT> s_apZoneIconGlyphs = {nullptr, nullptr, FontIcons::FONT_ICON_CHEVRON_UP, nullptr, FontIcons::FONT_ICON_CHEVRON_DOWN, FontIcons::FONT_ICON_CHEVRON_LEFT, FontIcons::FONT_ICON_CHEVRON_RIGHT, nullptr, nullptr};
		const auto RenderMouseDiagram = [this, &State, ReadOnly, &NoteZonePress, &DrawZoneState, BodySize, PlotScale = Metrics.m_UiScale](const CUIRect &Block) {
			const qm_bind_mouse::SDiagram Diagram = qm_bind_mouse::Layout(Block);
			// 行跳转的二级揭示：选中的是鼠标键时把整张图拉进视口（那颗键不画在键盘排里）。
			if(!ReadOnly && State.m_RevealSelectedKey && State.m_HasSelected && qm_bind_mouse::IsMouseKey(State.m_Selected.m_Key) && g_pBindDeckScrollRegion != nullptr)
			{
				State.m_RevealSelectedKey = false;
				g_pBindDeckScrollRegion->AddRect(Diagram.m_Body, true);
			}
			// 本体：和键帽同一套深色玻璃材质——整只鼠标是一块深色剪影，不再把上半截
			// 单独做成「深色屏幕」。左右键分界和按键区/掌托分界用两道细亮缝表达，
			// 和真实鼠标顶视图一个读法；垫一层下移的阴影让它从卡片上浮起来。
			const float ShadowOffset = std::max(1.0f, BodySize * 0.14f);
			const CUIRect BodyShadow{Diagram.m_Body.x, Diagram.m_Body.y + ShadowOffset, Diagram.m_Body.w, Diagram.m_Body.h};
			DrawRoundedSurface(Ui(), BodyShadow, ui_token::color::SURFACE_OVERLAY.WithMultipliedAlpha(0.5f), ui_token::color::COLOR_TRANSPARENT, Diagram.m_BodyRadius);
			DrawRoundedSurface(Ui(), Diagram.m_Body, ui_token::color::SURFACE_GLASS, ui_token::color::NEUTRAL_WHITE.WithAlpha(0.14f), Diagram.m_BodyRadius, ui_token::feedback::ICON_BORDER_WIDTH);
			const CUIRect &ButtonZone = Diagram.m_aZones[qm_bind_mouse::ZONE_MOUSE1].m_Rect;
			const float SeamWidth = std::max(2.0f, Diagram.m_Body.w * 0.022f);
			const float ButtonBottom = ButtonZone.y + ButtonZone.h;
			const CUIRect VerticalSeam{Diagram.m_Body.x + Diagram.m_Body.w * 0.5f - SeamWidth * 0.5f, ButtonZone.y, SeamWidth, ButtonZone.h};
			DrawRoundedSurface(Ui(), VerticalSeam, ui_token::color::NEUTRAL_WHITE.WithAlpha(0.10f), ui_token::color::COLOR_TRANSPARENT, SeamWidth * 0.5f);
			const float SeamInset = Diagram.m_Body.w * 0.03f;
			const CUIRect HorizontalSeam{Diagram.m_Body.x + SeamInset, ButtonBottom, Diagram.m_Body.w - 2.0f * SeamInset, std::max(1.0f, Diagram.m_Body.w * 0.008f)};
			DrawRoundedSurface(Ui(), HorizontalSeam, ui_token::color::NEUTRAL_WHITE.WithAlpha(0.08f), ui_token::color::COLOR_TRANSPARENT, HorizontalSeam.h * 0.5f);
			// 滚轮整根画成一枚竖胶囊：上滚 / 中键 / 下滚是它里面的三段。三段各画一枚小药丸
			// 会叠成十字，看起来像方向键；整根胶囊才有「滚轮」的样子。
			const auto DrawWheelBackdrop = [this, &Diagram]() {
				DrawRoundedSurface(Ui(), Diagram.m_Wheel, ui_token::color::SURFACE_ELEVATED, ui_token::color::NEUTRAL_WHITE.WithAlpha(0.10f), Diagram.m_WheelRadius, ui_token::feedback::ICON_BORDER_WIDTH * 0.5f);
				DrawRoundedSurface(Ui(), Diagram.m_Wheel, ui_token::color::TINT_PART, ui_token::color::COLOR_TRANSPARENT, Diagram.m_WheelRadius);
				// 段间用浅色细纹分隔：整根胶囊因此像有纹路的滚轮，而不是三块拼起来的按钮。
				const float DividerWidth = Diagram.m_Wheel.w * 0.62f;
				const float DividerThickness = std::max(1.0f, Diagram.m_Wheel.w * 0.035f);
				const float DividerX = Diagram.m_Wheel.x + (Diagram.m_Wheel.w - DividerWidth) * 0.5f;
				for(const int UpperZone : {qm_bind_mouse::ZONE_WHEEL_UP, qm_bind_mouse::ZONE_MOUSE3})
				{
					const CUIRect &Upper = Diagram.m_aZones[UpperZone].m_Rect;
					const CUIRect Divider{DividerX, Upper.y + Upper.h, DividerWidth, DividerThickness};
					DrawRoundedSurface(Ui(), Divider, ui_token::color::NEUTRAL_WHITE.WithAlpha(0.12f), ui_token::color::COLOR_TRANSPARENT, DividerThickness * 0.5f);
				}
			};
			// 悬停按纯几何定唯一区域（滚轮压在左右键上时，底下那颗大键不能跟着亮）；
			// 和键面一样不看趟次，否则最终出图那趟会把反馈盖掉。
			const int TopZone = qm_bind_mouse::HitTest(Diagram, Ui()->MouseX(), Ui()->MouseY());
			const float PlateInset = std::max(1.0f, std::floor(PlotScale * 0.5f));
			for(const int ZoneIndex : qm_bind_mouse::ZONE_DRAW_ORDER)
			{
				if(ZoneIndex == qm_bind_mouse::ZONE_WHEEL_UP)
					DrawWheelBackdrop();
				const qm_bind_mouse::SZone &Zone = Diagram.m_aZones[ZoneIndex];
				const CBindSlot Slot(Zone.m_Key, State.m_ModifierMask);
				// 悬停同样用纯几何 + 命中优先级：MouseHovered 的趟次条件会把反馈盖掉。
				const bool Hovered = TopZone == ZoneIndex;
				NoteZonePress(Hovered);
				const bool Selected = State.m_HasSelected && State.m_Selected == Slot;
				const CUIRect Plate{Zone.m_Rect.x + PlateInset, Zone.m_Rect.y + PlateInset, std::max(1.0f, Zone.m_Rect.w - 2.0f * PlateInset), std::max(1.0f, Zone.m_Rect.h - 2.0f * PlateInset)};
				const bool WheelSegment = ZoneIndex == qm_bind_mouse::ZONE_WHEEL_UP || ZoneIndex == qm_bind_mouse::ZONE_MOUSE3 || ZoneIndex == qm_bind_mouse::ZONE_WHEEL_DOWN;
				const bool TiltPad = ZoneIndex == qm_bind_mouse::ZONE_WHEEL_LEFT || ZoneIndex == qm_bind_mouse::ZONE_WHEEL_RIGHT;
				const bool SideButton = ZoneIndex == qm_bind_mouse::ZONE_MOUSE4 || ZoneIndex == qm_bind_mouse::ZONE_MOUSE5;
				// 左右键直接落在本体剪影上（只靠两道缝区分）；侧键在本体外侧，需要自己一块板；
				// 滚轮段落在整根胶囊上；倾斜键平时不铺底，悬停/选中才浮出一小块底。
				if(SideButton)
					DrawRoundedSurface(Ui(), Plate, ui_token::color::SURFACE_ELEVATED, ui_token::color::NEUTRAL_WHITE.WithAlpha(0.10f), Zone.m_Radius, ui_token::feedback::ICON_BORDER_WIDTH * 0.5f, Zone.m_Corners);
				else if(TiltPad && (Hovered || Selected))
					DrawRoundedSurface(Ui(), Plate, ui_token::color::TINT_PART_ACTIVE, ui_token::color::NEUTRAL_WHITE.WithAlpha(0.10f), Zone.m_Radius, ui_token::feedback::ICON_BORDER_WIDTH * 0.5f);
				if(WheelSegment && (Hovered || Selected))
					DrawRoundedSurface(Ui(), Plate, ui_token::color::SURFACE_HIGHLIGHT, ui_token::color::COLOR_TRANSPARENT, Zone.m_Radius, 0.0f, Zone.m_Corners);
				else if(!WheelSegment && !TiltPad && (Selected || Hovered))
					DrawRoundedSurface(Ui(), Plate, Selected ? ui_token::color::TINT_ZONE_SELECTED : ui_token::color::TINT_ZONE_HOVER, ui_token::color::COLOR_TRANSPARENT, Zone.m_Radius, 0.0f, Zone.m_Corners);
				CUIRect LabelRect = Plate;
				LabelRect.VMargin(std::max(1.0f, Plate.w * 0.06f), &LabelRect);
				// 左右键的名字放在板子下沿：滚轮整簇压在接缝上方，居中写会被滚轮盖住。
				const bool LowerNameBand = ZoneIndex == qm_bind_mouse::ZONE_MOUSE1 || ZoneIndex == qm_bind_mouse::ZONE_MOUSE2;
				if(LowerNameBand)
				{
					LabelRect.y += Plate.h * 0.62f;
					LabelRect.h = std::max(1.0f, Plate.h * 0.34f);
				}
				if(s_apZoneIconGlyphs[ZoneIndex] != nullptr)
				{
					// 倾斜箭头平时压暗一档，悬停/选中才回到正常前景色；字号单独放大一点，
					// 否则它比滚轮里的箭头还小，缩成一个看不见的点。
					const bool FadedTilt = TiltPad && !Hovered && !Selected;
					if(FadedTilt)
						TextRender()->TextColor(ui_token::color::TEXT_SECONDARY);
					const float IconSize = TiltPad ? std::min(BodySize * 0.95f, std::min(LabelRect.w, LabelRect.h) * 0.9f) :
									 std::min(BodySize * 1.15f, std::min(LabelRect.w, LabelRect.h) * 0.72f);
					Ui()->DoLabel_QmIcon(&LabelRect, (EQmIcon)s_aZoneIcons[ZoneIndex], s_apZoneIconGlyphs[ZoneIndex], IconSize, TEXTALIGN_MC);
					if(FadedTilt)
						TextRender()->TextColor(TextRender()->DefaultTextColor());
				}
				else if(s_apZoneLabels[ZoneIndex] != nullptr)
				{
					// 键名走普通标签收缩（最多九颗，不是 113 颗键面，逐级量宽的成本可以接受）。
					SLabelProperties Props;
					Props.m_MaxWidth = std::max(1.0f, LabelRect.w);
					Props.m_MinimumFontSize = ui_token::font::TIP * 0.62f * PlotScale;
					Props.m_EllipsisAtEnd = true;
					const float LabelSize = LowerNameBand ? std::min(BodySize * 0.95f, LabelRect.h * 0.82f) :
										std::min(BodySize * 0.82f, std::min(LabelRect.w, LabelRect.h) * 0.72f);
					Ui()->DoLabel(&LabelRect, s_apZoneLabels[ZoneIndex], LabelSize, TEXTALIGN_MC, Props);
				}
				const CButtonContainer *pButton = nullptr;
				if(State.m_KeyButtonCount < (int)State.m_aKeyButtons.size())
				{
					pButton = &State.m_aKeyButtons[State.m_KeyButtonCount];
					++State.m_KeyButtonCount;
				}
				// 滚轮三段在胶囊里已经有两道纹路，再画已绑定短线会把滚轮变成一排横线，
				// 所以滚轮段不画已绑定标记（左右键、侧键、倾斜键照常画）。
				const int BoundStyle = WheelSegment ? -1 : 1;
				const int ButtonResult = DrawZoneState(Slot, Zone.m_Rect, Plate, Zone.m_Radius, Zone.m_Corners, Hovered, Selected, std::max(1.0f, Zone.m_Radius * 0.2f), BoundStyle, pButton);
				if(pButton != nullptr)
					GameClient()->m_Tooltips.DoToolTip(pButton, &Zone.m_Rect, Localize(s_apZoneNames[ZoneIndex]));
				if(ButtonResult != 0 && !ReadOnly)
				{
					State.m_Selected = Slot;
					State.m_HasSelected = true;
					State.m_KeySelectionHeld = true;
					State.m_Error.clear();
					State.m_Status.clear();
				}
			}
		};
		const auto RenderPhysicalKeyRow = [&](const std::initializer_list<SBindKeyTile> Tiles) {
			if(Tiles.size() == 0)
				return;
			CUIRect Row;
			char aId[64];
			str_format(aId, sizeof(aId), "bind-keyboard-row-%d", KeyRow++);
			const bool HasRow = Flow.Control(aId, KeyRowHeight, Row);
			Flow.Space(LineSpacing);
			if(!HasRow)
				return;
			float X = Row.x;
			for(const SBindKeyTile &Tile : Tiles)
			{
				// 跨行键把下面几行的高度一起吃掉：行高 + 行距逐行累加，正好落在下一行的
				// 边界上（小键盘的 + 和 Enter 各跨两行）。
				const float TileHeight = Row.h + (float)(Tile.m_SpanRows - 1) * (Row.h + LineSpacing);
				CUIRect TileRect{X, Row.y, KeyTileWidth(Tile.m_Units), TileHeight};
				DrawKey(Tile, TileRect);
				X += KeyUnit * Tile.m_Units;
			}
		};

		// 按真实 104 键键盘排列。每行都是 22.5 单元：主键区 15 + 间隔 0.25 + 导航 3 +
		// 间隔 0.25 + 小键盘 4，所以六行最右边缘落在同一条竖线上（F12 对齐 Backspace）。
		// 小键盘的 + 与 Enter 用 m_SpanRows=2 纵向跨两行，0 用 m_Units=2 横向跨两列。
		RenderPhysicalKeyRow({{KEY_ESCAPE, "Esc", nullptr}, {KEY_UNKNOWN, nullptr, nullptr, 0.5f, nullptr, true},
			{KEY_F1, "F1", nullptr}, {KEY_F2, "F2", nullptr}, {KEY_F3, "F3", nullptr}, {KEY_F4, "F4", nullptr},
			{KEY_UNKNOWN, nullptr, nullptr, 0.5f, nullptr, true},
			{KEY_F5, "F5", nullptr}, {KEY_F6, "F6", nullptr}, {KEY_F7, "F7", nullptr}, {KEY_F8, "F8", nullptr},
			{KEY_UNKNOWN, nullptr, nullptr, 0.5f, nullptr, true},
			{KEY_F9, "F9", nullptr}, {KEY_F10, "F10", nullptr}, {KEY_F11, "F11", nullptr}, {KEY_F12, "F12", nullptr},
			{KEY_UNKNOWN, nullptr, nullptr, 0.5f, nullptr, true}, {KEY_UNKNOWN, nullptr, nullptr, 0.25f, nullptr, true},
			{KEY_PRINTSCREEN, "Prt", nullptr}, {KEY_SCROLLLOCK, "Scr", nullptr}, {KEY_PAUSE, "Pau", nullptr},
			{KEY_UNKNOWN, nullptr, nullptr, 0.25f, nullptr, true},
			{KEY_NUMLOCKCLEAR, "Num", nullptr}, {KEY_KP_DIVIDE, "/", nullptr}, {KEY_KP_MULTIPLY, "*", nullptr}, {KEY_KP_MINUS, "-", nullptr}});
		RenderPhysicalKeyRow({{KEY_GRAVE, "~", nullptr}, {KEY_1, "1", nullptr}, {KEY_2, "2", nullptr}, {KEY_3, "3", nullptr},
			{KEY_4, "4", nullptr}, {KEY_5, "5", nullptr}, {KEY_6, "6", nullptr}, {KEY_7, "7", nullptr}, {KEY_8, "8", nullptr},
			{KEY_9, "9", nullptr}, {KEY_0, "0", nullptr}, {KEY_MINUS, "-", nullptr}, {KEY_EQUALS, "=", nullptr},
			{KEY_BACKSPACE, "Backspace", nullptr, 2.0f}, {KEY_UNKNOWN, nullptr, nullptr, 0.25f, nullptr, true},
			{KEY_INSERT, "Ins", nullptr}, {KEY_HOME, "Home", nullptr}, {KEY_PAGEUP, "PgU", nullptr},
			{KEY_UNKNOWN, nullptr, nullptr, 0.25f, nullptr, true},
			{KEY_KP_7, "7", nullptr}, {KEY_KP_8, "8", nullptr}, {KEY_KP_9, "9", nullptr},
			{KEY_KP_PLUS, "+", nullptr, 1.0f, nullptr, false, 2}});
		RenderPhysicalKeyRow({{KEY_TAB, "Tab", nullptr, 1.5f}, {KEY_Q, "Q", nullptr}, {KEY_W, "W", nullptr}, {KEY_E, "E", nullptr},
			{KEY_R, "R", nullptr}, {KEY_T, "T", nullptr}, {KEY_Y, "Y", nullptr}, {KEY_U, "U", nullptr}, {KEY_I, "I", nullptr},
			{KEY_O, "O", nullptr}, {KEY_P, "P", nullptr}, {KEY_LEFTBRACKET, "[", nullptr}, {KEY_RIGHTBRACKET, "]", nullptr},
			{KEY_BACKSLASH, "\\", nullptr, 1.5f}, {KEY_UNKNOWN, nullptr, nullptr, 0.25f, nullptr, true},
			{KEY_DELETE, "Del", nullptr}, {KEY_END, "End", nullptr}, {KEY_PAGEDOWN, "PgD", nullptr},
			{KEY_UNKNOWN, nullptr, nullptr, 0.25f, nullptr, true},
			{KEY_KP_4, "4", nullptr}, {KEY_KP_5, "5", nullptr}, {KEY_KP_6, "6", nullptr},
			{KEY_UNKNOWN, nullptr, nullptr, 1.0f, nullptr, true}});
		RenderPhysicalKeyRow({{KEY_CAPSLOCK, "Caps", nullptr, 1.75f}, {KEY_A, "A", nullptr}, {KEY_S, "S", nullptr}, {KEY_D, "D", nullptr},
			{KEY_F, "F", nullptr}, {KEY_G, "G", nullptr}, {KEY_H, "H", nullptr}, {KEY_J, "J", nullptr}, {KEY_K, "K", nullptr},
			{KEY_L, "L", nullptr}, {KEY_SEMICOLON, ";", nullptr}, {KEY_APOSTROPHE, "'", nullptr}, {KEY_RETURN, "Enter", nullptr, 2.25f},
			{KEY_UNKNOWN, nullptr, nullptr, 0.25f, nullptr, true}, {KEY_UNKNOWN, nullptr, nullptr, 3.0f, nullptr, true},
			{KEY_UNKNOWN, nullptr, nullptr, 0.25f, nullptr, true},
			{KEY_KP_1, "1", nullptr}, {KEY_KP_2, "2", nullptr}, {KEY_KP_3, "3", nullptr},
			{KEY_KP_ENTER, "Ent", nullptr, 1.0f, nullptr, false, 2}});
		// 导航区：上行只有 ↑，两边空位各 1 单元（与下行三颗键同宽、同一条键缝），
		// 因此 ↑ 的槽位矩形与下行的 ↓ 完全重合：x = 15 + 0.25 + 1 单元，w = 1 单元 - 键缝。
		RenderPhysicalKeyRow({{KEY_LSHIFT, "Shift", nullptr, 2.25f}, {KEY_Z, "Z", nullptr}, {KEY_X, "X", nullptr}, {KEY_C, "C", nullptr},
			{KEY_V, "V", nullptr}, {KEY_B, "B", nullptr}, {KEY_N, "N", nullptr}, {KEY_M, "M", nullptr}, {KEY_COMMA, ",", nullptr},
			{KEY_PERIOD, ".", nullptr}, {KEY_SLASH, "/", nullptr}, {KEY_RSHIFT, "Shift", nullptr, 2.75f},
			{KEY_UNKNOWN, nullptr, nullptr, 0.25f, nullptr, true}, {KEY_UNKNOWN, nullptr, nullptr, 1.0f, nullptr, true},
			{KEY_UP, nullptr, nullptr, 1.0f, nullptr, false, 1, (int)EQmIcon::CHEVRON_UP, FontIcons::FONT_ICON_CHEVRON_UP}, {KEY_UNKNOWN, nullptr, nullptr, 1.0f, nullptr, true},
			{KEY_UNKNOWN, nullptr, nullptr, 0.25f, nullptr, true},
			{KEY_KP_0, "0", nullptr, 2.0f}, {KEY_KP_PERIOD, ".", nullptr}, {KEY_UNKNOWN, nullptr, nullptr, 1.0f, nullptr, true}});
		RenderPhysicalKeyRow({{KEY_LCTRL, "Ctrl", nullptr, 1.25f}, {KEY_LGUI, "Win", nullptr, 1.25f}, {KEY_LALT, "Alt", nullptr, 1.25f},
			{KEY_SPACE, "Space", nullptr, 6.25f}, {KEY_RALT, "Alt", nullptr, 1.25f}, {KEY_RGUI, "Win", nullptr, 1.25f},
			{KEY_MENU, Localizable("Menu", "Bind keyboard key"), nullptr, 1.25f}, {KEY_RCTRL, "Ctrl", nullptr, 1.25f},
			{KEY_UNKNOWN, nullptr, nullptr, 0.25f, nullptr, true},
			{KEY_LEFT, nullptr, nullptr, 1.0f, nullptr, false, 1, (int)EQmIcon::CHEVRON_LEFT, FontIcons::FONT_ICON_CHEVRON_LEFT},
			{KEY_DOWN, nullptr, nullptr, 1.0f, nullptr, false, 1, (int)EQmIcon::CHEVRON_DOWN, FontIcons::FONT_ICON_CHEVRON_DOWN},
			{KEY_RIGHT, nullptr, nullptr, 1.0f, nullptr, false, 1, (int)EQmIcon::CHEVRON_RIGHT, FontIcons::FONT_ICON_CHEVRON_RIGHT},
			{KEY_UNKNOWN, nullptr, nullptr, 0.25f, nullptr, true}, {KEY_UNKNOWN, nullptr, nullptr, 4.0f, nullptr, true}});

		CUIRect MouseHeader;
		if(Flow.Control("bind-mouse-header", LineHeight, MouseHeader, LineSpacing * 0.65f))
			DoSettingsMenuLabel(SETTINGS_CONTROLS, -1, -1, "qm-bind-editor-mouse", &MouseHeader, Localize("Mouse"), BodySize, TEXTALIGN_ML, {}, (int)MouseHeader.w);
		// 鼠标图自己占一块固定高度的行：高度只由行高决定，测量和绘制两趟算出来的卡片高度一致。
		CUIRect MouseBlock;
		if(Flow.Control("bind-mouse-diagram", qm_bind_mouse::DiagramHeight(LineHeight), MouseBlock))
			RenderMouseDiagram(MouseBlock);
		Flow.Space(LineSpacing);
		if(!ReadOnly)
			State.m_KeyboardRect = {KeyboardStart.x, KeyboardStart.y, KeyboardStart.w, Left.y - KeyboardStart.y};
	};
	const auto RenderActions = [&](CUIRect &Right) {
		RenderQmBindKeyInspectorColumn(Right, Metrics, ReadOnly);
	};
	RenderSettingsContentColumns("bind-editor-columns", Columns, s_Columns, LeftWidth, Stacked ? LineSpacing : 2.0f * Inset, Stacked,
		TextRender()->GlyphAtlasRevision(),
		[this](const char *pText, float Width, float FontSize) { return TextRender()->TextBoundingBox(FontSize, pText, -1, Width).m_H + FontSize * 0.25f; },
		{RenderKeyboard, RenderActions});
	Content.y = Columns.y;
	Content.h = Columns.h;
}

void CMenus::RenderQmBindKeyInspectorColumn(CUIRect &Right, const SSettingsContentMetrics &Metrics, const bool ReadOnly, bool FixedHeader)
{
	SBindEditorUiState &State = BindEditorState();
	const float LineHeight = Metrics.m_LineHeight;
	const float LineSpacing = Metrics.m_LineSpacing;
	const float BodySize = Metrics.m_BodySize;

	CSettingsContentLayoutFlow Flow(Right);
	if(!FixedHeader)
	{
		const CBindSlot ActiveSlot = State.ActiveSlot();
		char aActiveKeyName[128];
		GameClient()->m_Binds.GetKeyBindName(ActiveSlot.m_Key, ActiveSlot.m_ModifierMask, aActiveKeyName, sizeof(aActiveKeyName));
		const std::string FormattedActiveKey = qm_bind_editor::FormatStandardBindKeyName(ActiveSlot.m_Key, ActiveSlot.m_ModifierMask, aActiveKeyName);
		CUIRect HeadingGap;
		Flow.Control("bind-actions-top-gap", LineHeight * 0.35f, HeadingGap);
		CUIRect SelectedLabel;
		if(Flow.Control("bind-selected-key", LineHeight, SelectedLabel))
			DoSettingsMenuLabel(SETTINGS_CONTROLS, -1, -1, "qm-bind-editor-selected-key", &SelectedLabel, FormattedActiveKey.c_str(), BodySize, TEXTALIGN_ML, {}, (int)SelectedLabel.w);
		CUIRect CaptureRow;
		if(Flow.Control("bind-key-capture", LineHeight, CaptureRow))
			RenderBindKeyCapture(GameClient(), State, CaptureRow, BodySize, ReadOnly);
	}
	const CBindSlot ActiveSlot = State.ActiveSlot();
	const std::string ExistingBinding = GameClient()->m_Binds.Get(ActiveSlot.m_Key, ActiveSlot.m_ModifierMask);
	qm_bind_editor::SCommands Parsed = qm_bind_editor::SplitCommands(ExistingBinding);
	if(!ReadOnly && !Parsed.m_Complete)
		SetBindEditorError(State, Localize("This bind contains an unfinished quote and cannot be edited safely."));

	CUIRect BoundHeader;
	if(Flow.Control("bind-bound-functions", LineHeight, BoundHeader, LineSpacing))
	{
		if(!FixedHeader)
		{
			CUIRect UndoRect;
			const float UndoSize = std::max(LineHeight, LineHeight * Metrics.m_UiScale);
			BoundHeader.VSplitRight(std::min(UndoSize, BoundHeader.w * 0.4f), &BoundHeader, &UndoRect);
			RenderBindUndoButton(Ui(), GameClient(), State, UndoRect, m_BindEditorWorkspaceActive);
		}
		DoSettingsMenuLabel(SETTINGS_CONTROLS, -1, -1, "qm-bind-editor-current", &BoundHeader, Localize("Bound functions"), BodySize, TEXTALIGN_ML, {}, (int)BoundHeader.w);
	}
	Flow.Space(LineSpacing * 0.4f);
	const auto ApplyActionEdit = [&](const int EditIndex) {
		const CBindSlot EditSlot = State.m_EditActionSlot;
		qm_bind_editor::SCommands Current = qm_bind_editor::SplitCommands(GameClient()->m_Binds.Get(EditSlot.m_Key, EditSlot.m_ModifierMask));
		const std::string EditedText = State.m_EditActionInput.GetString();
		const qm_bind_editor::SCommands Edited = qm_bind_editor::SplitCommands(EditedText);
		if(!Current.m_Complete)
		{
			SetBindEditorError(State, Localize("This bind contains an unfinished quote and cannot be edited safely."));
			return false;
		}
		if(!Edited.m_Complete || Edited.m_vCommands.empty() || !Console()->LineIsValid(EditedText.c_str()))
		{
			SetBindEditorError(State, Localize("The command is empty, incomplete, or exceeds the local config line limit."));
			return false;
		}
		if(EditIndex < 0 || EditIndex >= (int)Current.m_vCommands.size())
			return false;
		std::vector<std::string> vCommands = Current.m_vCommands;
		vCommands.erase(vCommands.begin() + EditIndex);
		vCommands.insert(vCommands.begin() + EditIndex, Edited.m_vCommands.begin(), Edited.m_vCommands.end());
		const std::string Updated = qm_bind_editor::JoinCommands(vCommands);
		char aKeyName[128];
		GameClient()->m_Binds.GetKeyBindName(EditSlot.m_Key, EditSlot.m_ModifierMask, aKeyName, sizeof(aKeyName));
		if(!qm_bind_editor::FitsConfigLine(aKeyName, Updated))
		{
			SetBindEditorError(State, Localize("This bind is already over the local config line limit."));
			return false;
		}
		RecordBindUndo(State.m_vBindUndo, GameClient()->m_Binds, EditSlot);
		GameClient()->m_Binds.Bind(EditSlot.m_Key, Updated.c_str(), false, EditSlot.m_ModifierMask);
		State.m_Error.clear();
		return true;
	};
	const auto CommitActionEdit = [&]() -> bool {
		if(State.m_EditActionIndex < 0)
			return false;
		if(!ApplyActionEdit(State.m_EditActionIndex))
			return false;
		State.m_EditActionIndex = -1;
		State.m_EditActionRectValid = false;
		Ui()->ReleaseActiveTextInput(&State.m_EditActionInput);
		return true;
	};
	if(!ReadOnly && State.m_EditActionIndex >= 0 && State.m_EditActionSlot != ActiveSlot)
	{
		if(!CommitActionEdit())
		{
			Ui()->ReleaseActiveTextInput(&State.m_EditActionInput);
			State.m_EditActionIndex = -1;
			State.m_EditActionRectValid = false;
		}
	}
	const bool ContentDraw = !ReadOnly || Ui()->BackgroundRender();
	if(ContentDraw)
		State.m_vActionControls.resize(Parsed.m_vCommands.size());
	if(!ReadOnly && State.m_EditActionIndex >= (int)Parsed.m_vCommands.size())
	{
		Ui()->ReleaseActiveTextInput(&State.m_EditActionInput);
		State.m_EditActionIndex = -1;
		State.m_EditActionRectValid = false;
	}
	if(Parsed.m_vCommands.empty())
	{
		CUIRect EmptyRow;
		if(Flow.Control("bind-empty-functions", LineHeight, EmptyRow))
			Ui()->DoLabel(&EmptyRow, Localize("No functions bound"), BodySize, TEXTALIGN_ML);
		Flow.Space(LineSpacing);
	}
	else
	{
		// 已绑定功能行必须与下方「添加功能」下拉、命令输入框同高：旧版把它单独
		// 放大到 1.55×行高，于是每一条 hook 都比输入框高出一截，右侧 ✕ 也跟着
		// 撑大。行高统一取 Metrics.m_LineHeight。
		const float NodeHeight = LineHeight;
		const bool CanEditRows = ContentDraw && Parsed.m_Complete && !Ui()->IsPopupOpen() && !GameClient()->m_KeyBinder.IsActive();
		IUiContext ActionCtx = SettingsUiContext("qm_bind_editor_action_edit", Metrics.m_UiScale);
		if(ReadOnly)
		{
			ActionCtx.m_pAnim = nullptr;
			ActionCtx.m_pTree = nullptr;
		}
		if(!ReadOnly && State.m_EditActionIndex >= 0 && State.m_EditActionRectValid && Ui()->MouseButtonClicked(0) != 0)
		{
			CUIRect Hit = State.m_EditActionRect;
			const float Margin = 2.0f * Metrics.m_UiScale;
			Hit.x -= Margin;
			Hit.y -= Margin;
			Hit.w += 2.0f * Margin;
			Hit.h += 2.0f * Margin;
			if(!Ui()->MouseInside(&Hit))
				CommitActionEdit();
		}
		int RemoveRow = -1;
		for(size_t Index = 0; Index < Parsed.m_vCommands.size(); ++Index)
		{
			CUIRect Row;
			char aId[64];
			str_format(aId, sizeof(aId), "bind-flow-node-%d", (int)Index);
			const bool HasRow = Flow.Control(aId, NodeHeight, Row);
			Flow.Space(LineSpacing * 0.35f);
			if(!HasRow)
				continue;
			SBindEditorUiState::SActionControls *pControls = Index < State.m_vActionControls.size() ? &State.m_vActionControls[Index] : nullptr;
			if(State.m_EditActionIndex == (int)Index && State.m_EditActionSlot == ActiveSlot)
			{
				// 编辑态 = 「一条输入框 + 两个同高图标按钮」，不再给整行套一层行底、
				// 再给输入框描一圈强调色（旧版两层轮廓叠在一起，读成一个臃肿的深色块）。
				// 输入框自己带外壳与焦点环，行底留给非编辑态。
				State.m_EditActionRect = Row;
				State.m_EditActionRectValid = true;
				const float IconButtonSize = NodeHeight;
				const float IconGap = ui_token::spacing::XS * Metrics.m_UiScale;
				CUIRect InputRect, ActionArea, ConfirmIcon, CancelIcon;
				Row.VSplitRight(2.0f * IconButtonSize + 2.0f * IconGap, &InputRect, &ActionArea);
				ActionArea.VSplitLeft(IconGap, nullptr, &ActionArea);
				ActionArea.VSplitLeft(IconButtonSize, &ConfirmIcon, &ActionArea);
				ActionArea.VSplitLeft(IconGap, nullptr, &ActionArea);
				ActionArea.VSplitLeft(IconButtonSize, &CancelIcon, nullptr);
				ui_widget::SInputFieldOptions EditOptions;
				EditOptions.m_FontSize = BodySize;
				EditOptions.m_ProcessInput = true;
				// 编辑行右侧已经有独立的取消按钮：输入框再挂一个清除 ✕ 就是两个
				// 长得一样的叉，玩家分不清哪个是「清空正文」哪个是「放弃这次编辑」。
				EditOptions.m_Clearable = false;
				EditOptions.m_pPlaceholder = Localize("Command");
				const ui_widget::SInputFieldResult EditResult = ui_widget::InputField(ActionCtx, &State.m_EditActionInput, InputRect, EditOptions);
				bool Commit = EditResult.m_Submitted;
				bool CancelRow = false;
				if(ContentDraw)
				{
					if(m_BindEditorWorkspaceActive)
					{
						Commit = Commit || RenderStudioIconButton(Ui(), &State.m_EditActionCommit, EQmIcon::CHECK, "\xEE\x86\x82", 0, ConfirmIcon) != 0;
						CancelRow = (!Ui()->RenderOnly() && Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE)) ||
							    RenderStudioIconButton(Ui(), &State.m_EditActionCancel, EQmIcon::CLOSE, FontIcons::FONT_ICON_XMARK, 0, CancelIcon) != 0;
						StudioToolTip(&GameClient()->m_Tooltips, &State.m_EditActionCommit, &ConfirmIcon, Localize("Save"));
						StudioToolTip(&GameClient()->m_Tooltips, &State.m_EditActionCancel, &CancelIcon, Localize("Cancel"));
					}
					else
					{
						Commit = Commit || ui_widget::DoIconButton(ui_widget::ControlContext(Ui()), &State.m_EditActionCommit, EQmIcon::CHECK, "\xEE\x86\x82", 0, ConfirmIcon, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL) != 0;
						CancelRow = (!Ui()->RenderOnly() && Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE)) ||
							    ui_widget::DoIconButton(ui_widget::ControlContext(Ui()), &State.m_EditActionCancel, EQmIcon::CLOSE, FontIcons::FONT_ICON_XMARK, 0, CancelIcon, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL) != 0;
						GameClient()->m_Tooltips.DoToolTip(&State.m_EditActionCommit, &ConfirmIcon, Localize("Save"));
						GameClient()->m_Tooltips.DoToolTip(&State.m_EditActionCancel, &CancelIcon, Localize("Cancel"));
					}
				}
				if(Commit)
				{
					if(CommitActionEdit())
						Parsed.m_vCommands[Index] = State.m_EditActionInput.GetString();
				}
				else if(CancelRow)
				{
					State.m_EditActionIndex = -1;
					State.m_EditActionRectValid = false;
					Ui()->ReleaseActiveTextInput(&State.m_EditActionInput);
				}
				continue;
			}
			// 行胶囊占满整行（含右侧删除键位）：删除键是行内动作，不能落在胶囊外面
			// 自成一块，否则同一行会出现两个高度不同的表面。
			CUIRect Node = Row;
			const float NodeRadius = ui_token::list::RowRadius(Node.h);
			// 行底与「添加功能」下拉、命令输入框同一层：都取控件底 token，圆角都取列表
			// 胶囊档，行高不再自己收内退——早先这里用 SURFACE_ELEVATED + radius::BASE
			// 并 VMargin 掉 4px，于是同一条命令比输入框矮一截、底色也深一档。
			DrawRoundedSurface(Ui(), Node, ResolveConfiguredControlSurface(), ui_token::color::COLOR_TRANSPARENT, NodeRadius);
			const bool RowHovered = Ui()->MouseInside(&Node);
			if(RowHovered)
			{
				DrawRoundedSurface(Ui(), Node, ui_token::color::TINT_ROW_ACTIVE, ui_token::color::COLOR_TRANSPARENT, NodeRadius);
				DrawRoundedSurface(Ui(), Node, ui_token::color::COLOR_TRANSPARENT, ui_token::feedback::ACTIVE_BORDER, NodeRadius, ui_token::feedback::ICON_BORDER_WIDTH);
			}
			// 正文与「命令」输入框同一条内退：输入框正文从 PadX 起排，行这里先退 PadX
			// 再放强调点，两行左缘因此落在同一条竖线上。
			const float PadX = ui_token::control::PadX(BodySize);
			const float RemoveSize = ui_token::list::TrailingActionSize(BodySize);
			CUIRect Content, Marker, Label, RemoveSlot;
			Node.VSplitLeft(PadX, nullptr, &Content);
			Content.VSplitRight(RemoveSize, &Content, &RemoveSlot);
			Content.VSplitLeft(LineHeight * 0.30f, &Marker, &Label);
			Label.VSplitLeft(ui_token::control::IconTextGap(BodySize), nullptr, &Label);
			Label.VSplitRight(PadX * 0.5f, &Label, nullptr);
			// 强调点是一条竖向小胶囊：HMargin 才是纵向收（VMargin 改的是 x/w），
			// 写成 VMargin 会把它横向压扁、高度仍是整行高。
			Marker.HMargin(LineHeight * 0.30f, &Marker);
			DrawRoundedSurface(Ui(), Marker, BindEditorAccent(Ui()), ui_token::color::COLOR_TRANSPARENT, Marker.w * 0.5f);
			SLabelProperties Props;
			Props.m_MaxWidth = std::max(1.0f, Label.w);
			Props.m_EllipsisAtEnd = true;
			Props.m_MinimumFontSize = std::max(8.0f, BodySize * 0.82f);
			// 行底是控件表面，正文颜色必须按该表面解析；直接用默认字色会在浅色主题下
			// 变成一块深底上的浅字。
			CUiScopedSurfaceText RowText(TextRender(), ResolveConfiguredControlSurface());
			Ui()->DoLabel(&Label, Parsed.m_vCommands[Index].c_str(), BodySize, TEXTALIGN_ML, Props);
			// 整行点击的命中区必须排除删除槽：胶囊把删除键包进来了，用整条 Node
			// 做命中会让「点删除」先被判成「进入编辑」，删除永远点不到。
			if(pControls != nullptr && CanEditRows && Ui()->DoButtonLogic(&pControls->m_Row, 0, &Content, BUTTONFLAG_LEFT) && Ui()->MouseHovered(&Content))
			{
				State.m_EditActionIndex = (int)Index;
				State.m_EditActionSlot = ActiveSlot;
				State.m_EditActionRectValid = false;
				State.m_EditActionInput.Set(Parsed.m_vCommands[Index].c_str());
				State.m_EditActionInput.Activate(EInputPriority::UI);
				Ui()->SetActiveItem(&State.m_EditActionInput);
				State.m_Error.clear();
			}
			// 删除键与「添加功能」的 chevron 同一条口径：圆形图标按钮、透明底，
			// 静止态不描边；整行胶囊已经把删除槽包在里面。
			const bool RemoveAvailable = Parsed.m_Complete && !GameClient()->m_KeyBinder.IsActive();
			if(pControls != nullptr)
			{
				char aDeleteMessage[192];
				str_format(aDeleteMessage, sizeof(aDeleteMessage), Localize("Delete \"%s\"?"), Parsed.m_vCommands[Index].c_str());
				const bool RemoveClicked = ui_widget::DoListRowDelete(ui_widget::ControlContext(Ui()), &pControls->m_Remove,
					Node, RemoveSlot, BodySize, true, RemoveAvailable, nullptr, aDeleteMessage, true);
				TextRender()->TextColor(TextRender()->DefaultTextColor());
				StudioToolTip(&GameClient()->m_Tooltips, &pControls->m_Remove, &RemoveSlot, Localize("Delete"));
				if(RemoveClicked && RemoveRow < 0)
					RemoveRow = (int)Index;
			}
		}
		if(!ReadOnly && RemoveRow >= 0 && RemoveRow < (int)Parsed.m_vCommands.size())
		{
			RecordBindUndo(State.m_vBindUndo, GameClient()->m_Binds, ActiveSlot);
			qm_bind_editor::SCommands Remaining = Parsed;
			Remaining.m_vCommands.erase(Remaining.m_vCommands.begin() + RemoveRow);
			const std::string Updated = qm_bind_editor::JoinCommands(Remaining.m_vCommands);
			GameClient()->m_Binds.Bind(ActiveSlot.m_Key, Updated.c_str(), false, ActiveSlot.m_ModifierMask);
			Ui()->ReleaseActiveTextInput(&State.m_EditActionInput);
			State.m_EditActionIndex = -1;
			State.m_EditActionRectValid = false;
			State.m_Error.clear();
			SetBindEditorDeletedStatus(State);
		}
	}

	Flow.Space(LineSpacing * 0.35f);
	RenderQmBindCommandEditor(Right, ActiveSlot, ReadOnly, &Metrics);

	const bool HasStatusLine = !State.m_Error.empty() || !State.m_Status.empty();
	if(HasStatusLine)
	{
		CUIRect ErrorRow;
		if(Flow.Control(State.m_Error.empty() ? "bind-editor-status" : "bind-editor-error", LineHeight, ErrorRow, LineSpacing * 0.4f))
		{
			if(State.m_Error.empty())
			{
				TextRender()->TextColor(ui_token::color::TEXT_TIP);
				Ui()->DoLabel(&ErrorRow, State.m_Status.c_str(), BodySize * 0.86f, TEXTALIGN_ML);
			}
			else
			{
				TextRender()->TextColor(ui_token::bind_studio::STATUS_ERROR);
				Ui()->DoLabel(&ErrorRow, State.m_Error.c_str(), BodySize * 0.86f, TEXTALIGN_ML);
			}
			TextRender()->TextColor(TextRender()->DefaultTextColor());
		}
	}
}

bool CMenus::HandleBindEditorWorkspaceInput(const IInput::CEvent &Event)
{
	if(!m_BindEditorWorkspaceActive)
		return false;

	if(GameClient()->m_GameConsole.IsActive())
		return false;

	if(GameClient()->m_KeyBinder.IsActive())
		return false;

	const bool InCfgEditor = (g_BindStudioCanvasMode == ECanvasMode::CFG_EDITOR);
	const bool InsideViewport3D = g_BindStudioCanvasMode == ECanvasMode::KEYBOARD_3D &&
				      Ui()->MouseX() >= g_BindViewport3DRect.x && Ui()->MouseX() <= g_BindViewport3DRect.x + g_BindViewport3DRect.w &&
				      Ui()->MouseY() >= g_BindViewport3DRect.y && Ui()->MouseY() <= g_BindViewport3DRect.y + g_BindViewport3DRect.h &&
				      !g_BindStudioLayout.m_PointerOccludes3D;
	if((Event.m_Flags & IInput::FLAG_PRESS) && InsideViewport3D && !Ui()->IsPopupOpen() &&
		(Event.m_Key == KEY_MOUSE_WHEEL_UP || Event.m_Key == KEY_MOUSE_WHEEL_DOWN))
	{
		g_PendingBindWheelDelta += Event.m_Key == KEY_MOUSE_WHEEL_UP ? 1.0f : -1.0f;
		return true;
	}

	if(!Ui()->IsPopupOpen() && CLineInput::GetActiveInput() == nullptr && !GameClient()->m_GameConsole.IsActive() &&
		(Event.m_Flags & IInput::FLAG_PRESS))
	{
		if(Event.m_Key == KEY_ESCAPE)
		{
			// 离开 CFG 编辑器时恢复上次使用的键盘。
			if(g_BindStudioCanvasMode == ECanvasMode::CFG_EDITOR)
			{
				g_BindStudioCanvasMode = qm_bind_studio::KeyboardMode(g_Config.m_QmBindStudio3D != 0);
				g_BindStudioChrome.m_TopPinned = false;
			}
			else
			{
				CloseBindEditorWorkspace();
			}
			return true;
		}
		if(Input()->ModifierIsPressed() && Input()->ShiftIsPressed() && Event.m_Key == KEY_P)
		{
			g_Config.m_ClShowPerf ^= 1;
			return true;
		}
		if(!InCfgEditor && Input()->ModifierIsPressed() && Event.m_Key == KEY_Z)
		{
			SBindEditorUiState &State = BindEditorState();
			if(ApplyBindUndo(State.m_vBindUndo, GameClient()->m_Binds))
			{
				Ui()->ReleaseActiveTextInput(&State.m_EditActionInput);
				State.m_EditActionIndex = -1;
				State.m_EditActionRectValid = false;
				State.m_Error.clear();
				State.m_Status.clear();
			}
			return true;
		}
		if(!InCfgEditor && Event.m_Key > KEY_UNKNOWN && Event.m_Key < KEY_MOUSE_1)
		{
			if(g_BindStudioCanvasMode == ECanvasMode::KEYBOARD_3D)
				g_BindKeyboard3DRenderer.PulseKeyPress(Event.m_Key, 1.0f);
			PlayBindStudioKeySound(GameClient(), Event.m_Key);
		}
	}

	Ui()->OnInput(Event);
	return true;
}

void CMenus::RenderBindKeyboard2DWorkspace(CUIRect Screen, const SSettingsContentMetrics &Metrics)
{
	using namespace ui_token::bind_studio;
	const bool ReadOnly = Ui()->RenderOnly();
	if(!ReadOnly)
	{
		g_BindViewport3DRect = {};
		if(g_BindKeyboard3DRenderer.Target().IsValid())
			g_BindKeyboard3DRenderer.Release(Graphics());
	}

	// 整屏只采样一次菜单背景，键盘底板、侧栏和控件叠在同一层磨砂底上。
	Screen.Draw(BACKDROP_2D, IGraphics::CORNER_NONE, 0.0f);
	CUiScopedGaussianBlurSuppression SuppressBlur(Ui());
	const float Scale = Metrics.m_UiScale;
	const float Gap = ISLAND_GAP * Scale;
	const auto Layout = qm_bind_studio::LayoutWorkspace2D(Screen, Scale);
	if(Layout.m_Inspector.w <= 0.0f || Layout.m_Inspector.h <= 0.0f)
		return;
	IUiContext Ctx = SettingsUiContext("qm_bind_workspace_2d", Scale);
	const ColorRGBA Surface = CompositeUiSurface(StudioHudSurface(0.08f), PANEL_2D.WithAlpha(1.0f)).WithAlpha(PANEL_2D.a);
	static CButtonContainer s_BackButton;
	if(RenderStudioIconButton(Ui(), &s_BackButton, EQmIcon::ARROW_LEFT, FontIcons::FONT_ICON_CHEVRON_LEFT, 0, Layout.m_Back))
	{
		CloseBindEditorWorkspace();
		return;
	}
	StudioToolTip(&GameClient()->m_Tooltips, &s_BackButton, &Layout.m_Back, Localize("Back"));
	RenderStudioModelStrip(*this, Ctx, Layout.m_Models, Surface, Metrics.m_BodySize, false);

	SBindEditorUiState &State = BindEditorState();
	const auto &Model = StudioModelSpec(static_cast<qm_keyboard3d::EKeyboardModelId>(g_Config.m_QmBindStudio2DModel));
	const qm_bind_studio::SKeyboard2D Keyboard(Model, Layout.m_Canvas);
	auto &Pointer = g_BindKeyboard2DRenderer.m_Pointer;
	int Hovered = KEY_UNKNOWN;
	if(!ReadOnly)
	{
		using EPhase = qm_bind_studio::SKeyboard2DPointer::EPhase;
		EPhase Phase = EPhase::BLOCKED;
		if(!Ui()->PointerInputBlocked() && !Ui()->IsPopupOpen() && !Ui()->ActiveItem() &&
			!GameClient()->m_KeyBinder.IsActive() && !State.m_CapturePending && !GameClient()->m_GameConsole.IsActive() &&
			!CLineInput::GetActiveInput() && State.m_EditActionIndex < 0 && !Ui()->MouseButton(1) && !Ui()->MouseButton(2))
		{
			if(Ui()->MouseButtonClicked(0))
				Phase = EPhase::PRESS;
			else if(Ui()->MouseButton(0))
				Phase = EPhase::DRAG;
			else
				Phase = Ui()->LastMouseButton(0) ? EPhase::RELEASE : EPhase::HOVER;
		}
		Hovered = Pointer.Track(GameClient()->UiRuntimeV2()->AnimRuntime(), Keyboard, vec2(Ui()->MouseX(), Ui()->MouseY()), Phase);
		const auto Result = Pointer.Update(Hovered, Ui()->MouseInside(&Layout.m_Inspector), Phase);
		if(Result.m_Focus != KEY_UNKNOWN && State.m_Selected != CBindSlot(Result.m_Focus, State.m_ModifierMask))
		{
			State.m_Selected = CBindSlot(Result.m_Focus, State.m_ModifierMask);
			State.m_HasSelected = true;
			State.m_Error.clear();
			State.m_Status.clear();
		}
		if(Result.m_Clicked)
		{
			g_WorkspaceInspectorTab = 0;
			PlayBindStudioKeySound(GameClient(), Result.m_Focus);
		}
	}

	DrawStudioGlassPanel(Ui(), Layout.m_Inspector, Surface, BORDER_GLASS, RADIUS_CARD);
	CUIRect Inner, Header, Modifiers, Tabs;
	Layout.m_Inspector.Margin(MARGIN_2D * Scale, &Inner);
	Inner.HSplitTop(HEADER_HEIGHT_2D * Scale, &Header, &Inner);
	Inner.HSplitTop(Gap, nullptr, &Inner);
	Inner.HSplitTop(Metrics.m_ButtonHeight, &Modifiers, &Inner);
	Inner.HSplitTop(2.0f * Gap, nullptr, &Inner);
	Inner.HSplitTop(DRAWER_TAB_HEIGHT * Scale, &Tabs, &Inner);
	Inner.HSplitTop(Gap, nullptr, &Inner);

	// 键位输入、修饰键和撤销始终可用，滚动长命令列表不会把它们带出视口。
	CUIRect Icon, Undo;
	Header.VSplitLeft(Header.h, &Icon, &Header);
	Header.VSplitLeft(Gap, nullptr, &Header);
	Header.VSplitRight(Header.h, &Header, &Undo);
	Header.VSplitRight(Gap, &Header, nullptr);
	const ColorRGBA Accent = ResolveUiSurfaceIconColor(Surface, Ui()->QmControlTheme().m_Accent.WithAlpha(1.0f));
	DrawRoundedSurface(Ui(), Icon, Accent.WithAlpha(0.14f), ui_token::color::COLOR_TRANSPARENT, Icon.h * 0.32f);
	Icon.Margin(Icon.h * 0.22f, &Icon);
	Ui()->DrawQmIcon(Icon, Pointer.Locked() ? EQmIcon::LOCK : EQmIcon::KEYBOARD,
		Pointer.Locked() ? FontIcons::FONT_ICON_LOCK : FontIcons::FONT_ICON_KEYBOARD, Accent);
	RenderBindKeyCapture(GameClient(), State, Header, Metrics.m_HeadlineSize, ReadOnly);
	RenderBindUndoButton(Ui(), GameClient(), State, Undo, true);
	RenderStudioModifiers(Ui(), State, Modifiers, Metrics.m_SmallSize, Scale, CHIP_GAP * Scale, true);

	static CButtonContainer s_aTabs[2];
	const char *apLabels[] = {Localize("Bind"), Localize("Bind overview")};
	const int Tab = RenderStudioCapsuleStrip(*this, Ctx, MakeUiScopeHash("qm_bind_2d_tabs"), s_aTabs, apLabels,
		2, g_WorkspaceInspectorTab == 1 ? 1 : 0, Tabs, Surface, Metrics.m_BodySize);
	if(!ReadOnly)
		g_WorkspaceInspectorTab = Tab;

	static CScrollRegion s_BindScroll, s_OverviewScroll;
	static CBindSlot s_ScrolledSlot(KEY_UNKNOWN, KeyModifier::NONE);
	if(!ReadOnly && s_ScrolledSlot != State.ActiveSlot())
	{
		s_BindScroll.Reset();
		s_ScrolledSlot = State.ActiveSlot();
	}
	CScrollRegion &Scroll = Tab == 1 ? s_OverviewScroll : s_BindScroll;
	const auto Policy = QmResolveScrollPolicy({EQmScrollProfile::SETTINGS_OUTER}, Scale, 0.0f);
	const auto Params = QmScrollRegionParamsFromPolicy(Policy);
	vec2 Offset(0.0f, 0.0f);
	Scroll.Begin(&Inner, &Offset, &Params);
	CUIRect Content = Inner;
	Content.y += Offset.y;
	const float StartY = Content.y;
	if(Tab == 1)
		RenderQmBindOverviewContent(Content, ReadOnly, &Metrics);
	else
		RenderQmBindKeyInspectorColumn(Content, Metrics, ReadOnly, true);
	Scroll.AddRect({Inner.x, StartY, Inner.w, std::max(1.0f, Content.y - StartY)});
	Scroll.End();

	g_BindKeyboard2DRenderer.Render(*Ui(), GameClient()->UiRuntimeV2()->AnimRuntime(), Keyboard, GameClient()->m_Binds,
		State.m_ModifierMask, State.m_Selected.m_Key, Hovered);
	RenderStudioModeSelector(*this, Ctx, Layout.m_Modes, Surface, Metrics.m_BodySize);
}

void CMenus::RenderBindEditorWorkspace(CUIRect Screen)
{
	AddMenuHitRegion(Screen);
	m_MenuOutsideClickPending = false;

	SBindEditorUiState &State = BindEditorState();
	const SSettingsContentMetrics Metrics = qm_bind_studio::ResolveBindStudioMetrics(Screen.w, g_BindStudioCanvasMode);
	if(g_BindStudioCanvasMode == ECanvasMode::KEYBOARD_2D)
	{
		RenderBindKeyboard2DWorkspace(Screen, Metrics);
		return;
	}
	const float Scale = Metrics.m_UiScale;
	const float FrameDt = GameClient()->UiRuntimeV2()->FrameDt();
	const float TitleSize = ui_token::bind_studio::FONT_TITLE * Scale;
	const float SmallSize = ui_token::bind_studio::FONT_SMALL * Scale;
	const float MicroSize = ui_token::bind_studio::FONT_MICRO * Scale;
	const float ChipGap = ui_token::bind_studio::CHIP_GAP * Scale;

	IUiContext Ctx = SettingsUiContext("qm_bind_workspace", Scale);
	CUiV2AnimationRuntime &AnimRuntime = GameClient()->UiRuntimeV2()->AnimRuntime();
	const uint64_t AnimScope = MakeUiScopeHash("bind_editor_studio");

	const bool InCfgEditor = g_BindStudioCanvasMode == ECanvasMode::CFG_EDITOR;
	const bool In3D = g_BindStudioCanvasMode == ECanvasMode::KEYBOARD_3D;
	if(!InCfgEditor)
		DrawRoundedSurface(Ui(), Screen, ui_token::color::SURFACE_BACKDROP.WithAlpha(1.0f), ui_token::color::COLOR_TRANSPARENT, 0.0f);

	const bool TextInputActive = CLineInput::GetActiveInput() != nullptr;
	const bool KeyBinderActive = GameClient()->m_KeyBinder.IsActive();
	const bool PopupOpen = Ui()->IsPopupOpen();
	const auto Targets = qm_bind_studio::EvaluateBindStudioTargets(
		Screen, Scale, g_BindStudioChrome, g_BindStudioLayout,
		Ui()->MouseX(), Ui()->MouseY(),
		TextInputActive, KeyBinderActive, PopupOpen,
		FrameDt, &g_BindStudioChrome);

	const float TopProgress = ResolveUiPresentationStateValue(
		AnimRuntime, BuildUiAnimNodeKey(AnimScope, 1), EUiAnimProperty::ALPHA,
		Targets.m_TopExpanded ? 1.0f : 0.0f, ui_token::bind_studio::ISLAND_SPRING, 2, 0.005f);
	const float BottomProgress = ResolveUiPresentationStateValue(
		AnimRuntime, BuildUiAnimNodeKey(AnimScope, 2), EUiAnimProperty::ALPHA,
		(In3D && Targets.m_BottomExpanded) ? 1.0f : 0.0f, ui_token::bind_studio::ISLAND_SPRING, 2, 0.005f);
	const float DrawerProgress = ResolveUiPresentationStateValue(
		AnimRuntime, BuildUiAnimNodeKey(AnimScope, 3), EUiAnimProperty::ALPHA,
		(!InCfgEditor && Targets.m_DrawerVisible) ? 1.0f : 0.0f, ui_token::bind_studio::DRAWER_SPRING, 2, 0.005f);
	const float SubIslandProgress = ResolveUiPresentationStateValue(
		AnimRuntime, BuildUiAnimNodeKey(AnimScope, 4), EUiAnimProperty::ALPHA,
		(In3D && g_BindKeyboard3DRenderer.IsCameraModified()) ? 1.0f : 0.0f, ui_token::bind_studio::ISLAND_SPRING, 2, 0.005f);

	const auto Layout = qm_bind_studio::ComputeBindStudioLayout(
		Screen, Scale, TopProgress, BottomProgress, DrawerProgress, Ui()->MouseX(), Ui()->MouseY(), SubIslandProgress);
	g_BindStudioLayout = Layout;

	// 键盘画布与 CFG 编辑器共用当前绑定槽位。
	qm_keyboard3d::SViewportInteractionResult Interaction{};
	if(InCfgEditor)
	{
		g_BindViewport3DRect = {};
		const float TopReserve = (ui_token::bind_studio::EDGE_MARGIN + ui_token::bind_studio::TOP_ISLAND_HEIGHT_EXPANDED + 8.0f) * Scale;
		const float SideMargin = ui_token::bind_studio::EDGE_MARGIN * Scale;
		CUIRect DocumentRect{
			Screen.x + SideMargin,
			Screen.y + TopReserve,
			std::max(120.0f, Screen.w - SideMargin * 2.0f),
			std::max(120.0f, Screen.h - TopReserve - SideMargin),
		};
		// 「绑定 exec 到该键」走工作室撤销栈，与键面点击写回同一条路径。
		const std::function<void(const CBindSlot &, const char *)> OnApplyDocumentBind = [this, &State](const CBindSlot &Slot, const char *pCmd) {
			if(Slot.m_Key <= 0 || Slot.m_Key >= KEY_LAST)
				return;
			RecordBindUndo(State.m_vBindUndo, GameClient()->m_Binds, Slot);
			GameClient()->m_Binds.Bind(Slot.m_Key, pCmd, false, Slot.m_ModifierMask);
			State.m_Selected = Slot;
			State.m_ModifierMask = Slot.m_ModifierMask;
			State.m_HasSelected = true;
			State.m_Error.clear();
			g_BindKeyboard3DRenderer.InvalidateAtlas();
			g_BindKeyboard3DRenderer.PulseKeyPress(Slot.m_Key, 1.0f);
		};
		const CBindSlot BindTarget = State.m_Selected.m_Key != KEY_UNKNOWN ? State.m_Selected : CBindSlot(KEY_UNKNOWN, KeyModifier::NONE);
		RenderSettingsBindCfgEditor(DocumentRect, BindTarget, &OnApplyDocumentBind, Ui()->RenderOnly(), true);
	}
	else
	{
		g_BindViewport3DRect = Screen;
		const bool CanInteract = !Ui()->RenderOnly() && !PopupOpen && !KeyBinderActive && !TextInputActive && !Layout.m_PointerOccludes3D;
		const bool MouseDown = Ui()->MouseButton(0) != 0;
		const bool MousePressed = Ui()->MouseButtonClicked(0) != 0;
		const bool MouseReleased = !MouseDown && Ui()->LastMouseButton(0) != 0;
		const float WheelDelta = g_PendingBindWheelDelta;
		g_PendingBindWheelDelta = 0.0f;

		Interaction = g_BindKeyboard3DRenderer.HandlePointer(
			Screen, Ui()->MouseX(), Ui()->MouseY(), MouseDown, MousePressed, MouseReleased, WheelDelta, CanInteract,
			Ui()->MouseButton(1) != 0, Ui()->MouseButton(2) != 0);
		if(Interaction.m_KeyClicked && Interaction.m_ClickedDdnetKey != KEY_UNKNOWN)
		{
			State.m_Selected = CBindSlot(Interaction.m_ClickedDdnetKey, State.m_ModifierMask);
			State.m_HasSelected = true;
			State.m_KeySelectionHeld = true;
			State.m_Error.clear();
			g_WorkspaceInspectorTab = 0;
			g_BindStudioChrome.m_DrawerHeldByKeyClick = true;
			PlayBindStudioKeySound(GameClient(), Interaction.m_ClickedDdnetKey);
		}
		else if(CanInteract && MouseReleased && !Interaction.m_KeyClicked && !Interaction.m_OrbitedOrZoomed)
		{
			g_BindStudioChrome.m_DrawerHeldByKeyClick = false;
		}

		{
			const auto QueryBindVisual = [this, &State](const qm_keyboard3d::SKeyPlacement &Placement) -> qm_keyboard3d::SKeyBindVisualInfo {
				qm_keyboard3d::SKeyBindVisualInfo Info{};
				if(Placement.m_DdnetKey != KEY_UNKNOWN)
				{
					const char *pCmd = GameClient()->m_Binds.Get(Placement.m_DdnetKey, State.m_ModifierMask);
					if(pCmd != nullptr && pCmd[0] != '\0')
					{
						const auto Split = qm_bind_editor::SplitCommands(pCmd);
						Info.m_Bound = true;
						Info.m_CommandCount = static_cast<int>(Split.m_vCommands.size());
						Info.m_MultiCommand = Split.m_vCommands.size() > 1;
						if(!Split.m_vCommands.empty())
						{
							str_copy(Info.m_aBindHint, Split.m_vCommands[0].c_str());
							str_utf8_fix_truncation(Info.m_aBindHint);
						}
					}
					Info.m_Selected = (State.m_Selected.m_Key == Placement.m_DdnetKey);
				}
				return Info;
			};

			const uint64_t BindRev = GameClient()->m_Binds.Revision() ^ (static_cast<uint64_t>(State.m_ModifierMask) << 32);
			g_BindKeyboard3DRenderer.SetStorage(Storage());
			g_BindKeyboard3DRenderer.SetTextRender(TextRender());
			g_BindKeyboard3DRenderer.Render(
				Graphics(),
				Screen,
				State.m_Selected.m_Key,
				BindRev,
				QueryBindVisual,
				Ui()->ControlAlphaScale(),
				FrameDt,
				!Ui()->RenderOnly(),
				0.0f,
				QmEffectiveCornerSmoothing(),
				(float)g_Config.m_QmUiCornerCurve,
				QmEffectiveCapsuleSeam());
		}
	}

	// ==== 玻璃岛的模糊源：3D 视口自己的离屏目标 ====
	// 3D 工作区铺满整屏，CMenus::RenderBackgroundLayer 在该模式下直接 return，
	// 所以菜单壳层那条「背景层 → 降采样 → blur」的链路在这里根本没有源；只开
	// blur scope 而不给源，玻璃岛只会拿到交换链上一帧的内容（或干脆不模糊）。
	// 视口目标此刻已经把本帧 3D 画完（CKeyboard3DRenderer::Render 内部 EndRenderTarget
	// 已 resolve），正是岛上玻璃要模糊的那一层。
	if(In3D && g_BindKeyboard3DRenderer.Target().IsValid())
		Ui()->PrepareGaussianBlurFromTarget(g_BindKeyboard3DRenderer.Target());

	// 实时键值摘要（供顶部灵动岛与右侧抽屉头共用）
	const int HudKey = Interaction.m_HoveredDdnetKey != KEY_UNKNOWN ? Interaction.m_HoveredDdnetKey : State.m_Selected.m_Key;
	char aHudKeyName[128] = "";
	if(HudKey != KEY_UNKNOWN)
		ResolveStudioKeyLabel(g_BindKeyboard3DRenderer, GameClient(), HudKey, State.m_ModifierMask, aHudKeyName, sizeof(aHudKeyName));
	const char *pHudCmd = HudKey != KEY_UNKNOWN ? GameClient()->m_Binds.Get(HudKey, State.m_ModifierMask) : "";
	char aHudSummary[256];
	if(aHudKeyName[0] != '\0' && pHudCmd != nullptr && pHudCmd[0] != '\0')
		str_format(aHudSummary, sizeof(aHudSummary), "%s · %s", aHudKeyName, pHudCmd);
	else if(aHudKeyName[0] != '\0')
		str_format(aHudSummary, sizeof(aHudSummary), "%s · %s", aHudKeyName, Localize("Unbound"));
	else
		str_copy(aHudSummary, Localize("Bind editor"));

	// 顶栏切换 2D、3D 和 CFG。返回按钮和视角重置独立于主栏。
	{
		const CUIRect &LeftSubRect = Layout.m_TopLeftSubIsland;
		if(LeftSubRect.w > 4.0f)
		{
			const bool HoveredLeftSub = Ui()->MouseInside(&LeftSubRect);
			const ColorRGBA LeftSubFill = StudioHudSurface(ui_token::bind_studio::SURFACE_ALPHA_COLLAPSED);
			const ColorRGBA LeftSubBorder = HoveredLeftSub ? ui_token::bind_studio::BORDER_GLASS_HOVER : ui_token::bind_studio::BORDER_GLASS;
			DrawStudioGlassPanel(Ui(), LeftSubRect, LeftSubFill, LeftSubBorder, LeftSubRect.h * 0.5f);

			CUIRect BackIconRect = LeftSubRect;
			BackIconRect.Margin(2.0f * Scale, &BackIconRect);
			static CButtonContainer s_BackButton;
			if(RenderStudioIconButton(Ui(), &s_BackButton, EQmIcon::ARROW_LEFT, FontIcons::FONT_ICON_CHEVRON_LEFT, 0, BackIconRect) != 0)
			{
				if(g_BindStudioCanvasMode == ECanvasMode::CFG_EDITOR)
				{
					g_BindStudioCanvasMode = qm_bind_studio::KeyboardMode(g_Config.m_QmBindStudio3D != 0);
					g_BindStudioChrome.m_TopPinned = false;
				}
				else
				{
					CloseBindEditorWorkspace();
				}
				return;
			}
			StudioToolTip(&GameClient()->m_Tooltips, &s_BackButton, &LeftSubRect, Localize("Back"));
		}

		const CUIRect &TopRect = Layout.m_TopIsland;
		const ColorRGBA IslandFill = StudioHudSurface(qm_bind_studio::LerpFloat(ui_token::bind_studio::SURFACE_ALPHA_COLLAPSED, ui_token::bind_studio::SURFACE_ALPHA_EXPANDED, TopProgress));
		const ColorRGBA IslandBorder = Targets.m_TopExpanded ? ui_token::bind_studio::BORDER_GLASS_HOVER : ui_token::bind_studio::BORDER_GLASS;
		const float TopRadius = qm_bind_studio::LerpFloat(TopRect.h * 0.5f, ui_token::bind_studio::RADIUS_CARD, TopProgress);
		DrawStudioGlassPanel(Ui(), TopRect, IslandFill, IslandBorder, TopRadius);

		Ui()->ClipEnable(&TopRect);
		CUIRect Inner = TopRect;
		Inner.Margin(ui_token::bind_studio::ISLAND_PADDING * Scale, &Inner);

		if(TopProgress < 0.35f)
		{
			const CUIRect Selector = qm_bind_studio::CompactCanvasSelector(TopRect, Scale);
			RenderStudioModeSelector(*this, Ctx, Selector, IslandFill, SmallSize);
			CUIRect SummaryRect = Inner;
			SummaryRect.w = std::max(0.0f, Selector.x - ChipGap - SummaryRect.x);
			CUIRect KeyIconRect;
			SummaryRect.VSplitLeft(Inner.h * 0.9f, &KeyIconRect, &SummaryRect);
			TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
			TextRender()->TextColor(BindEditorAccent(Ui()));
			Ui()->DoLabel(&KeyIconRect, FontIcons::FONT_ICON_KEYBOARD, SmallSize, TEXTALIGN_MC);
			TextRender()->TextColor(TextRender()->DefaultTextColor());
			TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);

			char aTopLabel[280];
			if(InCfgEditor)
				str_format(aTopLabel, sizeof(aTopLabel), "%s · %s", aHudKeyName[0] != '\0' ? aHudKeyName : "H", Localize("CFG"));
			else
				str_copy(aTopLabel, aHudSummary);
			SLabelProperties Props;
			Props.m_MaxWidth = std::max(1.0f, SummaryRect.w);
			Props.m_EllipsisAtEnd = true;
			{
				CUiScopedSurfaceText SurfaceText(TextRender(), IslandFill);
				Ui()->DoLabel(&SummaryRect, aTopLabel, SmallSize, TEXTALIGN_ML, Props);
			}
		}
		else
		{
			CUIRect PinBtnRect, ModeSegRect;
			const float IconSquare = Inner.h;
			Inner.VSplitRight(IconSquare, &Inner, &PinBtnRect);
			Inner.VSplitRight(ChipGap, &Inner, nullptr);
			static CButtonContainer s_TopPinBtn;
			if(RenderStudioIconButton(Ui(), &s_TopPinBtn, EQmIcon::LOCK, FontIcons::FONT_ICON_LOCK, g_BindStudioChrome.m_TopPinned ? 1 : 0, PinBtnRect) != 0)
				g_BindStudioChrome.m_TopPinned = !g_BindStudioChrome.m_TopPinned;
			StudioToolTip(&GameClient()->m_Tooltips, &s_TopPinBtn, &PinBtnRect, g_BindStudioChrome.m_TopPinned ? Localize("Unlock") : Localize("Lock"));

			Inner.VSplitRight(std::min(120.0f * Scale, Inner.w * 0.34f), &Inner, &ModeSegRect);
			Inner.VSplitRight(ChipGap, &Inner, nullptr);
			RenderStudioModeSelector(*this, Ctx, ModeSegRect, IslandFill, SmallSize);

			if(InCfgEditor)
			{
				SLabelProperties TargetProps;
				TargetProps.m_MaxWidth = std::max(1.0f, Inner.w);
				TargetProps.m_EllipsisAtEnd = true;
				CUiScopedSurfaceText SurfaceText(TextRender(), IslandFill);
				Ui()->DoLabel(&Inner, aHudSummary, SmallSize, TEXTALIGN_ML, TargetProps);
			}
			else
			{
				RenderStudioModifiers(Ui(), State, Inner, SmallSize, Scale, ChipGap * 0.7f, false, TopProgress);
				CUIRect UndoBtnRect, ExplodeRect, BacklightBtnRect, LegendSegRect;
				Inner.VSplitRight(IconSquare, &Inner, &UndoBtnRect);
				Inner.VSplitRight(ChipGap, &Inner, nullptr);
				RenderBindUndoButton(Ui(), GameClient(), State, UndoBtnRect, true);

				Inner.VSplitRight(48.0f * Scale, &Inner, &ExplodeRect);
				Inner.VSplitRight(ChipGap, &Inner, nullptr);
				static CButtonContainer s_ExplodeButton;
				const bool Exploded = g_BindKeyboard3DRenderer.ExplodedTarget() > 0.5f;
				if(RenderStudioChipButton(Ui(), TextRender(), &s_ExplodeButton, Localize("Explode"), ExplodeRect, SmallSize, Scale, Exploded, TopProgress))
					g_BindKeyboard3DRenderer.SetExploded(Exploded ? 0.0f : 1.0f);

				Inner.VSplitRight(34.0f * Scale, &Inner, &BacklightBtnRect);
				Inner.VSplitRight(ChipGap, &Inner, nullptr);
				static CButtonContainer s_HeaderBacklightButton;
				const bool BacklightOn = g_BindKeyboard3DRenderer.BacklightEnabled();
				if(RenderStudioChipButton(Ui(), TextRender(), &s_HeaderBacklightButton, "RGB", BacklightBtnRect, SmallSize, Scale, BacklightOn, TopProgress))
				{
					g_BindKeyboard3DRenderer.SetBacklightEnabled(!BacklightOn);
					g_BindKeyboard3DRenderer.RgbProfileMutable().m_Enabled = !BacklightOn;
					SaveBindStudioConfig();
				}
				StudioToolTip(&GameClient()->m_Tooltips, &s_HeaderBacklightButton, &BacklightBtnRect, BacklightOn ? Localize("Backlight: On") : Localize("Backlight: Off"));

				Inner.VSplitRight(std::min(126.0f * Scale, std::max(56.0f * Scale, Inner.w)), &Inner, &LegendSegRect);
				static CButtonContainer s_aLegendBtns[3];
				const char *apLegendLabels[3] = {
					Localize(qm_keyboard3d::LegendModeLabel(qm_keyboard3d::ELegendMode::STANDARD), "Bind Studio legend"),
					Localize(qm_keyboard3d::LegendModeLabel(qm_keyboard3d::ELegendMode::DDNET_CFG), "Bind Studio legend"),
					Localize(qm_keyboard3d::LegendModeLabel(qm_keyboard3d::ELegendMode::COMPACT), "Bind Studio legend"),
				};
				const int CurLegend = static_cast<int>(g_BindKeyboard3DRenderer.LegendMode());
				const int NextLegend = RenderStudioCapsuleStrip(*this, Ctx, MakeUiScopeHash("qm_bind_studio_legend_strip"), s_aLegendBtns,
					apLegendLabels, 3, CurLegend, LegendSegRect, IslandFill, SmallSize, TopProgress);
				if(NextLegend >= 0 && NextLegend < 3 && NextLegend != CurLegend)
				{
					g_BindKeyboard3DRenderer.SetLegendMode(static_cast<qm_keyboard3d::ELegendMode>(NextLegend));
					SaveBindStudioConfig();
				}
			}
		}
		Ui()->ClipDisable();
	}

	if(InCfgEditor)
		return;

	// ==== 2.5 顶部右副灵动岛（拖拽/缩放偏离相机预设时弹出视角重置胶囊，回归预设自动收回） ====
	if(In3D && Layout.m_SubIslandAlpha > 0.02f && Layout.m_TopSubIsland.w > 4.0f)
	{
		const CUIRect &SubRect = Layout.m_TopSubIsland;
		const bool HoveredSub = Ui()->MouseInside(&SubRect);
		const ColorRGBA SubFill = StudioHudSurface(ui_token::bind_studio::SURFACE_ALPHA_COLLAPSED * Layout.m_SubIslandAlpha);
		const ColorRGBA SubBorder = (HoveredSub ? ui_token::bind_studio::BORDER_GLASS_HOVER : ui_token::bind_studio::BORDER_GLASS).WithMultipliedAlpha(Layout.m_SubIslandAlpha);
		DrawStudioGlassPanel(Ui(), SubRect, SubFill, SubBorder, SubRect.h * 0.5f);

		CUIRect ResetBtnRect = SubRect;
		ResetBtnRect.Margin(2.0f * Scale, &ResetBtnRect);
		static CButtonContainer s_ResetCamBtn;
		if(RenderStudioIconButton(Ui(), &s_ResetCamBtn, EQmIcon::ARROWS_ROTATE, FontIcons::FONT_ICON_ARROW_ROTATE_LEFT, 0, ResetBtnRect) != 0)
			g_BindKeyboard3DRenderer.ResetCameraView();
		StudioToolTip(&GameClient()->m_Tooltips, &s_ResetCamBtn, &SubRect, Localize("Reset camera view"));
	}

	// ==== 3. 底部悬浮控制灵动岛（折叠时是一枚单行苹果胶囊，悬停/点击平滑展成双排材质/视角/RGB 坞） ====
	{
		const CUIRect &BotRect = Layout.m_BottomIsland;
		const ColorRGBA IslandFill = StudioHudSurface(qm_bind_studio::LerpFloat(ui_token::bind_studio::SURFACE_ALPHA_COLLAPSED, ui_token::bind_studio::SURFACE_ALPHA_EXPANDED, BottomProgress));
		const ColorRGBA IslandBorder = Targets.m_BottomExpanded ? ui_token::bind_studio::BORDER_GLASS_HOVER : ui_token::bind_studio::BORDER_GLASS;
		const float BotRadius = qm_bind_studio::LerpFloat(BotRect.h * 0.5f, ui_token::bind_studio::RADIUS_CARD, BottomProgress);
		DrawStudioGlassPanel(Ui(), BotRect, IslandFill, IslandBorder, BotRadius);

		Ui()->ClipEnable(&BotRect);
		CUIRect DockInner = BotRect;
		DockInner.Margin(ui_token::bind_studio::ISLAND_PADDING * Scale, &DockInner);

		const auto &CurPalette = qm_keyboard3d::FinishPaletteSpec(g_BindKeyboard3DRenderer.FinishId());

		if(BottomProgress < 0.35f)
		{
			const auto &CurModelSpec = StudioModelSpec(g_BindKeyboard3DRenderer.ModelId());
			const auto CurCamId = g_BindKeyboard3DRenderer.CameraPreset();
			const auto CurLightId = g_BindKeyboard3DRenderer.LightingPreset();
			const int RgbIdx = std::clamp(g_SelectedRgbPreset, -1, qm_keyboard3d::NUM_RGB_PRESETS - 1);

			CUIRect SwatchDot;
			CUIRect SummaryLabel = DockInner;
			SummaryLabel.VSplitLeft(ui_token::bind_studio::SWATCH_SIZE * Scale, &SwatchDot, &SummaryLabel);
			SummaryLabel.VSplitLeft(ChipGap * 1.5f, nullptr, &SummaryLabel);

			SwatchDot = {SwatchDot.x, SwatchDot.y + (SwatchDot.h - ui_token::bind_studio::SWATCH_SIZE * Scale) * 0.5f, ui_token::bind_studio::SWATCH_SIZE * Scale, ui_token::bind_studio::SWATCH_SIZE * Scale};
			DrawRoundedSurface(Ui(), SwatchDot, qm_keyboard3d::ColorFromHexRgb(CurPalette.m_SwatchHex), BindEditorAccent(Ui()), SwatchDot.w * 0.5f, 1.5f);

			char aDockSummary[128];
			const qm_keyboard3d::SMouseFinishPalette CurMousePalette = qm_keyboard3d::MouseFinishPaletteSpec(g_BindKeyboard3DRenderer.MouseFinish(), CurPalette);
			str_format(aDockSummary, sizeof(aDockSummary), "%s · %s · %s · %s · %s · %s",
				Localize(CurModelSpec.m_pShortLabel),
				qm_mouse_shape::PresetCode(static_cast<qm_mouse_shape::EPreset>(static_cast<int>(g_BindKeyboard3DRenderer.MouseMold()))),
				Localize(CurMousePalette.m_pName),
				Localize(qm_keyboard3d::CameraPresetSpec(CurCamId).m_pLabel),
				Localize(qm_keyboard3d::StudioPresetSpec(CurLightId).m_pLabel),
				Localize(qm_keyboard3d::RgbPresetLabel(RgbIdx)));
			SLabelProperties Props;
			Props.m_MaxWidth = std::max(1.0f, SummaryLabel.w);
			Props.m_EllipsisAtEnd = true;
			{
				CUiScopedSurfaceText SurfaceText(TextRender(), IslandFill);
				Ui()->DoLabel(&SummaryLabel, aDockSummary, SmallSize, TEXTALIGN_MC, Props);
			}
		}
		else
		{
			CUIRect DockRow1, DockRow2;
			DockInner.HSplitTop(DockInner.h * 0.5f - 1.5f * Scale, &DockRow1, &DockRow2);
			DockRow2.HSplitTop(3.0f * Scale, nullptr, &DockRow2);

			CUIRect PinRect;
			DockRow1.VSplitRight(DockRow1.h, &DockRow1, &PinRect);
			DockRow1.VSplitRight(ChipGap, &DockRow1, nullptr);
			static CButtonContainer s_BottomPinBtn;
			if(RenderStudioIconButton(Ui(), &s_BottomPinBtn, EQmIcon::LOCK, FontIcons::FONT_ICON_LOCK, g_BindStudioChrome.m_BottomPinned ? 1 : 0, PinRect) != 0)
				g_BindStudioChrome.m_BottomPinned = !g_BindStudioChrome.m_BottomPinned;
			StudioToolTip(&GameClient()->m_Tooltips, &s_BottomPinBtn, &PinRect, g_BindStudioChrome.m_BottomPinned ? Localize("Unlock") : Localize("Lock"));

			// 第一排：键盘配列 + 鼠标模具 + 鼠标配色 + 键盘材质板。配列与模具同属
			// 「换哪一只」，鼠标配色紧跟模具（换完形状就换颜色），色板吃剩下的宽度。
			CUIRect ModelStrip, MoldStrip, MouseColorStrip, SwatchStrip, Row1Rest;
			DockRow1.VSplitLeft(std::min(DockRow1.w * 0.26f, 176.0f * Scale), &ModelStrip, &Row1Rest);
			Row1Rest.VSplitLeft(ChipGap, nullptr, &Row1Rest);
			Row1Rest.VSplitLeft(std::min(Row1Rest.w * 0.34f, 214.0f * Scale), &MoldStrip, &Row1Rest);
			Row1Rest.VSplitLeft(ChipGap, nullptr, &Row1Rest);
			{
				// 鼠标配色只占四个小圆片：跟随键盘 / 陶瓷白 / 曜石黑 / 石墨灰。
				constexpr int MouseFinishCount = static_cast<int>(qm_keyboard3d::EMouseFinishId::NUM_FINISHES);
				const float ChipSize = std::min(DockRow1.h * 0.80f, ui_token::bind_studio::SWATCH_SIZE * Scale);
				const float ChipSpace = ChipSize * static_cast<float>(MouseFinishCount) + ChipGap * static_cast<float>(MouseFinishCount - 1);
				Row1Rest.VSplitLeft(std::min(ChipSpace, Row1Rest.w), &MouseColorStrip, &Row1Rest);
				Row1Rest.VSplitLeft(ChipGap, nullptr, &Row1Rest);
				SwatchStrip = Row1Rest;
			}
			RenderStudioModelStrip(*this, Ctx, ModelStrip, IslandFill, SmallSize, true, BottomProgress);

			{
				static CButtonContainer s_aMoldBtns[static_cast<size_t>(qm_keyboard3d::EMouseMoldId::NUM_MOLDS)];
				const char *apMoldShort[static_cast<size_t>(qm_keyboard3d::EMouseMoldId::NUM_MOLDS)] = {
					qm_mouse_shape::PresetCode(qm_mouse_shape::EPreset::RAPOO_MAX),
					qm_mouse_shape::PresetCode(qm_mouse_shape::EPreset::GPW),
					qm_mouse_shape::PresetCode(qm_mouse_shape::EPreset::VIPER),
					qm_mouse_shape::PresetCode(qm_mouse_shape::EPreset::XM2),
					qm_mouse_shape::PresetCode(qm_mouse_shape::EPreset::EC),
					qm_mouse_shape::PresetCode(qm_mouse_shape::EPreset::DEATHADDER),
				};
				const int CurMold = static_cast<int>(g_BindKeyboard3DRenderer.MouseMold());
				const int NextMold = RenderStudioCapsuleStrip(*this, Ctx, MakeUiScopeHash("qm_bind_studio_mold_strip"), s_aMoldBtns,
					apMoldShort, static_cast<int>(qm_keyboard3d::EMouseMoldId::NUM_MOLDS), CurMold, MoldStrip, IslandFill, SmallSize, BottomProgress);
				if(NextMold >= 0 && NextMold < static_cast<int>(qm_keyboard3d::EMouseMoldId::NUM_MOLDS) && NextMold != CurMold)
				{
					g_BindKeyboard3DRenderer.SetMouseMold(static_cast<qm_keyboard3d::EMouseMoldId>(NextMold));
					SaveBindStudioConfig();
				}
			}

			{
				// 鼠标配色：四个小圆片。鼠标是独立的塑料件，配色与键盘材质板解耦，
				// 「跟随键盘」那一档才去读键盘调色板。
				const float ChipSize = std::min(DockRow1.h * 0.80f, ui_token::bind_studio::SWATCH_SIZE * Scale);
				const float ChipStep = ChipSize + ChipGap;
				static CButtonContainer s_aMouseFinishBtns[static_cast<size_t>(qm_keyboard3d::EMouseFinishId::NUM_FINISHES)];
				const int CurMouseFinish = static_cast<int>(g_BindKeyboard3DRenderer.MouseFinish());
				for(int Idx = 0; Idx < static_cast<int>(qm_keyboard3d::EMouseFinishId::NUM_FINISHES); ++Idx)
				{
					const auto FinishId = static_cast<qm_keyboard3d::EMouseFinishId>(Idx);
					const qm_keyboard3d::SMouseFinishPalette MousePalette = qm_keyboard3d::MouseFinishPaletteSpec(FinishId, CurPalette);
					const bool ActiveChip = CurMouseFinish == Idx;
					CUIRect Chip{
						MouseColorStrip.x + static_cast<float>(Idx) * ChipStep,
						MouseColorStrip.y + (MouseColorStrip.h - ChipSize) * 0.5f,
						ChipSize,
						ChipSize};
					if(Chip.x + Chip.w > MouseColorStrip.x + MouseColorStrip.w + 0.5f)
						break;
					const bool HoveredChip = Ui()->MouseInside(&Chip);
					const ColorRGBA ChipColor = qm_keyboard3d::ColorFromHexRgb(MousePalette.m_ShellHex).WithMultipliedAlpha(BottomProgress);
					const ColorRGBA ChipBorder = ActiveChip  ? BindEditorAccent(Ui()).WithMultipliedAlpha(BottomProgress) :
								     HoveredChip ? ui_token::bind_studio::BORDER_GLASS_HOVER.WithMultipliedAlpha(BottomProgress) :
										   ui_token::bind_studio::BORDER_GLASS.WithMultipliedAlpha(BottomProgress);
					DrawRoundedSurface(Ui(), Chip, ChipColor, ChipBorder, ChipSize * 0.5f, ActiveChip ? 2.0f : 1.0f);
					// 「跟随键盘」那档画一枚细小的高光缺口，提示它不是固定色。
					if(FinishId == qm_keyboard3d::EMouseFinishId::MATCH_KEYBOARD)
					{
						CUIRect Dot = Chip;
						Dot.w = ChipSize * 0.30f;
						Dot.h = ChipSize * 0.30f;
						Dot.x += ChipSize * 0.35f;
						Dot.y += ChipSize * 0.35f;
						DrawRoundedSurface(Ui(), Dot, ui_token::bind_studio::BORDER_GLASS_HOVER.WithMultipliedAlpha(BottomProgress * 0.85f), ColorRGBA(0, 0, 0, 0), Dot.w * 0.5f, 0.0f);
					}
					StudioToolTip(&GameClient()->m_Tooltips, &s_aMouseFinishBtns[Idx], &Chip, Localize(MousePalette.m_pName));
					if(Ui()->DoButtonLogic(&s_aMouseFinishBtns[Idx], ActiveChip, &Chip, BUTTONFLAG_LEFT))
					{
						g_BindKeyboard3DRenderer.SetMouseFinish(FinishId);
						SaveBindStudioConfig();
					}
				}
			}

			{
				static CButtonContainer s_aFinishBtns[static_cast<size_t>(qm_keyboard3d::EMaterialFinishId::NUM_FINISHES)];
				const float SwatchSize = std::min(DockRow1.h * 0.80f, ui_token::bind_studio::SWATCH_SIZE * Scale);
				const float SwatchGap = 3.5f * Scale;
				const float TotalSwatchesW = SwatchSize * 8.0f + SwatchGap * 7.0f;
				CUIRect FinishLabelRect, ChipsRect;
				if(SwatchStrip.w > TotalSwatchesW + 64.0f * Scale)
				{
					SwatchStrip.VSplitRight(TotalSwatchesW, &FinishLabelRect, &ChipsRect);
					FinishLabelRect.VSplitRight(4.0f * Scale, &FinishLabelRect, nullptr);
					CUiScopedSurfaceText FinishSurfaceText(TextRender(), IslandFill);
					TextRender()->TextColor(TextRender()->DefaultTextColor().WithMultipliedAlpha(0.68f * BottomProgress));
					SLabelProperties FinishProps;
					FinishProps.m_MaxWidth = std::max(1.0f, FinishLabelRect.w);
					FinishProps.m_EllipsisAtEnd = true;
					Ui()->DoLabel(&FinishLabelRect, Localize(CurPalette.m_pName), MicroSize, TEXTALIGN_MR, FinishProps);
					TextRender()->TextColor(TextRender()->DefaultTextColor());
				}
				else
				{
					ChipsRect = SwatchStrip;
				}
				float Sx = ChipsRect.x + std::max(0.0f, ChipsRect.w - TotalSwatchesW);
				const float Sy = ChipsRect.y + (ChipsRect.h - SwatchSize) * 0.5f;
				for(int Idx = 0; Idx < static_cast<int>(qm_keyboard3d::EMaterialFinishId::NUM_FINISHES); ++Idx)
				{
					const auto FinishId = static_cast<qm_keyboard3d::EMaterialFinishId>(Idx);
					const auto &Palette = qm_keyboard3d::FinishPaletteSpec(FinishId);
					CUIRect Chip{Sx, Sy, SwatchSize, SwatchSize};
					const bool ActiveFinish = g_BindKeyboard3DRenderer.FinishId() == FinishId;
					const bool HoveredChip = Ui()->MouseInside(&Chip);
					const ColorRGBA ChipColor = qm_keyboard3d::ColorFromHexRgb(Palette.m_SwatchHex).WithMultipliedAlpha(BottomProgress);
					const ColorRGBA Border = ActiveFinish ? BindEditorAccent(Ui()).WithMultipliedAlpha(BottomProgress) :
								 HoveredChip  ? ui_token::bind_studio::BORDER_GLASS_HOVER.WithMultipliedAlpha(BottomProgress) :
										ui_token::bind_studio::BORDER_GLASS.WithMultipliedAlpha(BottomProgress);
					DrawRoundedSurface(Ui(), Chip, ChipColor, Border, SwatchSize * 0.5f, ActiveFinish ? 2.0f : 1.0f);
					StudioToolTip(&GameClient()->m_Tooltips, &s_aFinishBtns[Idx], &Chip, Localize(Palette.m_pName));
					if(Ui()->DoButtonLogic(&s_aFinishBtns[Idx], ActiveFinish, &Chip, BUTTONFLAG_LEFT))
					{
						g_BindKeyboard3DRenderer.SetFinish(FinishId);
						SaveBindStudioConfig();
					}
					Sx += SwatchSize + SwatchGap;
				}
			}

			CUIRect RgbTuneRect, CamStrip, LightStrip, RgbStrip;
			DockRow2.VSplitRight(DockRow2.h, &DockRow2, &RgbTuneRect);
			DockRow2.VSplitRight(ChipGap, &DockRow2, nullptr);
			static CButtonContainer s_RgbTuneBtn;
			const bool RgbInspectorOpen = g_BindStudioChrome.m_DrawerPinned && g_WorkspaceInspectorTab == 2;
			if(RenderStudioIconButton(Ui(), &s_RgbTuneBtn, EQmIcon::GEAR, FontIcons::FONT_ICON_GEAR, RgbInspectorOpen ? 1 : 0, RgbTuneRect) != 0)
			{
				g_WorkspaceInspectorTab = 2;
				g_BindStudioChrome.m_DrawerPinned = true;
			}
			StudioToolTip(&GameClient()->m_Tooltips, &s_RgbTuneBtn, &RgbTuneRect, Localize("Customize RGB lighting"));

			const float UsableRow2W = std::max(60.0f, DockRow2.w - 2.0f * ChipGap);
			const float CamW = UsableRow2W * 0.40f;
			const float LightW = UsableRow2W * 0.30f;
			DockRow2.VSplitLeft(CamW, &CamStrip, &LightStrip);
			LightStrip.VSplitLeft(ChipGap, nullptr, &LightStrip);
			LightStrip.VSplitLeft(LightW, &LightStrip, &RgbStrip);
			RgbStrip.VSplitLeft(ChipGap, nullptr, &RgbStrip);
			{
				static CButtonContainer s_aCamBtns[6];
				const char *apCamLabels[6] = {
					Localize(qm_keyboard3d::CameraPresetSpec(qm_keyboard3d::ECameraPresetId::ISOMETRIC).m_pLabel),
					Localize(qm_keyboard3d::CameraPresetSpec(qm_keyboard3d::ECameraPresetId::TOP).m_pLabel),
					Localize(qm_keyboard3d::CameraPresetSpec(qm_keyboard3d::ECameraPresetId::FRONT).m_pLabel),
					Localize(qm_keyboard3d::CameraPresetSpec(qm_keyboard3d::ECameraPresetId::SIDE).m_pLabel),
					Localize(qm_keyboard3d::CameraPresetSpec(qm_keyboard3d::ECameraPresetId::MOUSE).m_pLabel),
					Localize(qm_keyboard3d::CameraPresetSpec(qm_keyboard3d::ECameraPresetId::BOTTOM).m_pLabel),
				};
				const int CurCam = static_cast<int>(g_BindKeyboard3DRenderer.CameraPreset());
				const int NextCam = RenderStudioCapsuleStrip(*this, Ctx, MakeUiScopeHash("qm_bind_studio_cam_strip"), s_aCamBtns,
					apCamLabels, 6, CurCam, CamStrip, IslandFill, MicroSize, BottomProgress);
				if(NextCam >= 0 && NextCam < 6)
				{
					g_BindKeyboard3DRenderer.SetCameraPreset(static_cast<qm_keyboard3d::ECameraPresetId>(NextCam));
					SaveBindStudioConfig();
				}
			}
			{
				static CButtonContainer s_aLightBtns[4];
				const char *apLightLabels[4] = {
					Localize(qm_keyboard3d::StudioPresetSpec(qm_keyboard3d::EStudioPresetId::STUDIO).m_pLabel),
					Localize(qm_keyboard3d::StudioPresetSpec(qm_keyboard3d::EStudioPresetId::DRAMATIC).m_pLabel),
					Localize(qm_keyboard3d::StudioPresetSpec(qm_keyboard3d::EStudioPresetId::WARM_DESK).m_pLabel),
					Localize(qm_keyboard3d::StudioPresetSpec(qm_keyboard3d::EStudioPresetId::SOFT_DAY).m_pLabel),
				};
				const int CurLight = static_cast<int>(g_BindKeyboard3DRenderer.LightingPreset());
				const int NextLight = RenderStudioCapsuleStrip(*this, Ctx, MakeUiScopeHash("qm_bind_studio_light_strip"), s_aLightBtns,
					apLightLabels, 4, CurLight, LightStrip, IslandFill, MicroSize, BottomProgress);
				if(NextLight >= 0 && NextLight < 4 && NextLight != CurLight)
				{
					g_BindKeyboard3DRenderer.SetLightingPreset(static_cast<qm_keyboard3d::EStudioPresetId>(NextLight));
					SaveBindStudioConfig();
				}
			}
			{
				static CButtonContainer s_aRgbBtns[qm_keyboard3d::NUM_RGB_PRESETS];
				const char *apRgbLabels[qm_keyboard3d::NUM_RGB_PRESETS] = {
					Localize(qm_keyboard3d::RgbPresetLabel(0)),
					Localize(qm_keyboard3d::RgbPresetLabel(1)),
					Localize(qm_keyboard3d::RgbPresetLabel(2)),
					Localize(qm_keyboard3d::RgbPresetLabel(3)),
				};
				const int NextRgb = RenderStudioCapsuleStrip(*this, Ctx, MakeUiScopeHash("qm_bind_studio_bottom_rgb_strip"), s_aRgbBtns,
					apRgbLabels, qm_keyboard3d::NUM_RGB_PRESETS, g_SelectedRgbPreset, RgbStrip, IslandFill, MicroSize, BottomProgress);
				if(NextRgb >= 0 && NextRgb < qm_keyboard3d::NUM_RGB_PRESETS && NextRgb != g_SelectedRgbPreset)
				{
					g_SelectedRgbPreset = NextRgb;
					g_BindKeyboard3DRenderer.SetRgbProfile(qm_keyboard3d::PresetRgbProfile(NextRgb));
					g_BindKeyboard3DRenderer.SetBacklightEnabled(true);
					SaveBindStudioConfig();
				}
			}
		}
		Ui()->ClipDisable();
	}

	// ==== 4. 右侧悬停抽屉（常态折叠为极窄竖向苹果胶囊，悬停右边缘或点击键帽平滑滑出） ====
	if(Layout.m_CollapsedTabAlpha > 0.02f)
	{
		const CUIRect &TabRect = Layout.m_RightCollapsedTab;
		const bool HoveredTab = Ui()->MouseInside(&TabRect);
		const ColorRGBA TabFill = StudioHudSurface((HoveredTab ? ui_token::bind_studio::SURFACE_ALPHA_EXPANDED : ui_token::bind_studio::SURFACE_ALPHA_COLLAPSED) * Layout.m_CollapsedTabAlpha);
		const ColorRGBA TabBorder = (HoveredTab ? ui_token::bind_studio::BORDER_GLASS_HOVER : ui_token::bind_studio::BORDER_GLASS).WithMultipliedAlpha(Layout.m_CollapsedTabAlpha);
		DrawStudioGlassPanel(Ui(), TabRect, TabFill, TabBorder, ui_token::bind_studio::RADIUS_PILL);

		CUIRect TopChev, KeyGlyph;
		TabRect.HSplitTop(TabRect.h * 0.48f, &TopChev, &KeyGlyph);
		TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
		TextRender()->TextColor(BindEditorAccent(Ui()).WithMultipliedAlpha(Layout.m_CollapsedTabAlpha));
		Ui()->DoLabel(&TopChev, FontIcons::FONT_ICON_CHEVRON_LEFT, SmallSize, TEXTALIGN_MC);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
		TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);

		char aShortKey[32] = "";
		if(State.m_Selected.m_Key != KEY_UNKNOWN)
			ResolveStudioKeyLabel(g_BindKeyboard3DRenderer, GameClient(), State.m_Selected.m_Key, State.m_ModifierMask, aShortKey, sizeof(aShortKey));
		SLabelProperties KeyProps;
		KeyProps.m_MaxWidth = std::max(1.0f, KeyGlyph.w - 4.0f * Scale);
		KeyProps.m_EllipsisAtEnd = true;
		{
			CUiScopedSurfaceText SurfaceText(TextRender(), TabFill);
			TextRender()->TextColor(TextRender()->DefaultTextColor().WithMultipliedAlpha(Layout.m_CollapsedTabAlpha));
			Ui()->DoLabel(&KeyGlyph, aShortKey[0] != '\0' ? aShortKey : Localize("Bind"), MicroSize, TEXTALIGN_MC, KeyProps);
			TextRender()->TextColor(TextRender()->DefaultTextColor());
		}

		static CButtonContainer s_EdgeTabBtn;
		if(Ui()->DoButtonLogic(&s_EdgeTabBtn, 0, &TabRect, BUTTONFLAG_LEFT))
			g_BindStudioChrome.m_DrawerPinned = true;
	}

	if(Layout.m_DrawerAlpha > 0.02f)
	{
		const CUIRect &DrawerRect = Layout.m_RightDrawer;
		const ColorRGBA DrawerFill = StudioHudSurface(ui_token::bind_studio::SURFACE_ALPHA_DRAWER * Layout.m_DrawerAlpha);
		DrawStudioGlassPanel(Ui(), DrawerRect, DrawerFill, ui_token::bind_studio::BORDER_GLASS.WithMultipliedAlpha(Layout.m_DrawerAlpha), ui_token::bind_studio::RADIUS_CARD);

		Ui()->ClipEnable(&DrawerRect);
		CUIRect InspectorInner = DrawerRect;
		InspectorInner.Margin(ui_token::bind_studio::DRAWER_PADDING * Scale, &InspectorInner);

		// 抽屉顶行：当前键位标签 + 图钉固定（悬停/外部点击自动收起，无冗余折叠按钮）
		CUIRect DrawerHeader, TabRow, ScrollViewport;
		InspectorInner.HSplitTop(ui_token::bind_studio::DRAWER_TAB_HEIGHT * Scale, &DrawerHeader, &InspectorInner);
		InspectorInner.HSplitTop(ChipGap * 1.2f, nullptr, &InspectorInner);
		{
			CUIRect PinBtn, BlueprintBtn, KeyTitleRect;
			DrawerHeader.VSplitRight(DrawerHeader.h, &DrawerHeader, &PinBtn);
			DrawerHeader.VSplitRight(ChipGap, &DrawerHeader, nullptr);
			DrawerHeader.VSplitRight(46.0f * Scale, &DrawerHeader, &BlueprintBtn);
			DrawerHeader.VSplitRight(ChipGap, &DrawerHeader, nullptr);
			KeyTitleRect = DrawerHeader;

			SLabelProperties TitleProps;
			TitleProps.m_MaxWidth = std::max(1.0f, KeyTitleRect.w);
			TitleProps.m_EllipsisAtEnd = true;
			{
				CUiScopedSurfaceText SurfaceText(TextRender(), DrawerFill);
				Ui()->DoLabel(&KeyTitleRect, aHudSummary, TitleSize, TEXTALIGN_ML, TitleProps);
			}

			static CButtonContainer s_DrawerCfgBtn;
			// 从 3D 抽屉进入 CFG，返回时保持上次的键盘模式。
			if(RenderStudioChipButton(Ui(), TextRender(), &s_DrawerCfgBtn, Localize("CFG"), BlueprintBtn, MicroSize, Scale, InCfgEditor, Layout.m_DrawerAlpha))
				g_BindStudioCanvasMode = InCfgEditor ? qm_bind_studio::KeyboardMode(g_Config.m_QmBindStudio3D != 0) : ECanvasMode::CFG_EDITOR;

			static CButtonContainer s_DrawerPinBtn;
			if(RenderStudioIconButton(Ui(), &s_DrawerPinBtn, EQmIcon::LOCK, FontIcons::FONT_ICON_LOCK, g_BindStudioChrome.m_DrawerPinned ? 1 : 0, PinBtn) != 0)
				g_BindStudioChrome.m_DrawerPinned = !g_BindStudioChrome.m_DrawerPinned;
			StudioToolTip(&GameClient()->m_Tooltips, &s_DrawerPinBtn, &PinBtn, g_BindStudioChrome.m_DrawerPinned ? Localize("Unlock") : Localize("Lock"));
		}

		InspectorInner.HSplitTop(ui_token::bind_studio::DRAWER_TAB_HEIGHT * Scale, &TabRow, &ScrollViewport);
		ScrollViewport.HSplitTop(ChipGap * 1.5f, nullptr, &ScrollViewport);
		{
			static CButtonContainer s_aInspectorTabs[3];
			const char *apTabLabels[3] = {Localize("Bind"), Localize("Bind overview"), Localize("RGB")};
			constexpr int TabCount = 3;
			if(g_WorkspaceInspectorTab >= TabCount)
				g_WorkspaceInspectorTab = 0;
			g_WorkspaceInspectorTab = RenderStudioCapsuleStrip(*this, Ctx, MakeUiScopeHash("qm_bind_workspace_inspector_tabs"),
				s_aInspectorTabs, apTabLabels, TabCount, g_WorkspaceInspectorTab, TabRow, DrawerFill, SmallSize);
		}

		static CScrollRegion s_InspectorScroll;
		const SQmResolvedScrollPolicy ScrollPolicy = QmResolveScrollPolicy({EQmScrollProfile::SETTINGS_OUTER}, Scale, 0.0f);
		const CScrollRegionParams ScrollParams = QmScrollRegionParamsFromPolicy(ScrollPolicy);
		vec2 ScrollOffset(0.0f, 0.0f);
		s_InspectorScroll.Begin(&ScrollViewport, &ScrollOffset, &ScrollParams);
		CUIRect ScrollContent = ScrollViewport;
		ScrollContent.y += ScrollOffset.y;
		const float InitialContentY = ScrollContent.y;

		if(g_WorkspaceInspectorTab == 0)
		{
			RenderQmBindKeyInspectorColumn(ScrollContent, Metrics, Ui()->RenderOnly());
		}
		else if(g_WorkspaceInspectorTab == 1)
		{
			RenderQmBindOverviewContent(ScrollContent, Ui()->RenderOnly(), &Metrics);
		}
		else
		{
			qm_keyboard3d::SRgbProfile &Profile = g_BindKeyboard3DRenderer.RgbProfileMutable();
			bool RgbDirty = false;

			// 快捷灯效预设条
			CUIRect PresetRow;
			ScrollContent.HSplitTop(Metrics.m_ButtonHeight, &PresetRow, &ScrollContent);
			ScrollContent.HSplitTop(Metrics.m_LineSpacing, nullptr, &ScrollContent);
			{
				static CButtonContainer s_aDrawerRgbBtns[qm_keyboard3d::NUM_RGB_PRESETS];
				const char *apRgbLabels[qm_keyboard3d::NUM_RGB_PRESETS] = {
					Localize(qm_keyboard3d::RgbPresetLabel(0)),
					Localize(qm_keyboard3d::RgbPresetLabel(1)),
					Localize(qm_keyboard3d::RgbPresetLabel(2)),
					Localize(qm_keyboard3d::RgbPresetLabel(3)),
				};
				const int NextRgb = RenderStudioCapsuleStrip(*this, Ctx, MakeUiScopeHash("qm_bind_studio_drawer_rgb_strip"), s_aDrawerRgbBtns,
					apRgbLabels, qm_keyboard3d::NUM_RGB_PRESETS, g_SelectedRgbPreset, PresetRow, DrawerFill, SmallSize, Layout.m_DrawerAlpha);
				if(NextRgb >= 0 && NextRgb < qm_keyboard3d::NUM_RGB_PRESETS && NextRgb != g_SelectedRgbPreset)
				{
					g_SelectedRgbPreset = NextRgb;
					g_BindKeyboard3DRenderer.SetRgbProfile(qm_keyboard3d::PresetRgbProfile(NextRgb));
					g_BindKeyboard3DRenderer.SetBacklightEnabled(true);
					RgbDirty = true;
				}
			}

			// 全局总开关 + 总亮度（亮度是输入框，不再是 -/+ 步进）
			CUIRect MasterRow;
			ScrollContent.HSplitTop(Metrics.m_ButtonHeight, &MasterRow, &ScrollContent);
			ScrollContent.HSplitTop(Metrics.m_LineSpacing, nullptr, &ScrollContent);

			CUIRect EnableBtnRect, MasterBrightRect;
			MasterRow.VSplitLeft(MasterRow.w * 0.46f, &EnableBtnRect, &MasterRow);
			MasterRow.VSplitLeft(ChipGap * 1.5f, nullptr, &MasterRow);
			MasterBrightRect = MasterRow;

			static CButtonContainer s_MasterEnableBtn, s_SyncUnderglowBtn;
			static CLineInputNumber s_MasterBrightInput;
			const bool ActiveBg = g_BindKeyboard3DRenderer.BacklightEnabled() && Profile.m_Enabled;
			if(RenderStudioChipButton(Ui(), TextRender(), &s_MasterEnableBtn, ActiveBg ? Localize("Backlight: On") : Localize("Backlight: Off"), EnableBtnRect, SmallSize, Scale, ActiveBg, Layout.m_DrawerAlpha))
			{
				Profile.m_Enabled = !ActiveBg;
				g_BindKeyboard3DRenderer.SetBacklightEnabled(Profile.m_Enabled);
				RgbDirty = true;
			}
			if(RenderStudioNumberField(Ctx, &s_MasterBrightInput, &Profile.m_MasterBrightness, 0, 100, MasterBrightRect, "%", SmallSize, Layout.m_DrawerAlpha))
				RgbDirty = true;

			// 底灯同步开关
			CUIRect UnderglowRow;
			ScrollContent.HSplitTop(Metrics.m_ButtonHeight, &UnderglowRow, &ScrollContent);
			ScrollContent.HSplitTop(Metrics.m_LineSpacing, nullptr, &ScrollContent);
			if(RenderStudioChipButton(Ui(), TextRender(), &s_SyncUnderglowBtn, Localize("Sync underglow"), UnderglowRow, SmallSize, Scale, Profile.m_SyncUnderglow, Layout.m_DrawerAlpha))
			{
				Profile.m_SyncUnderglow = !Profile.m_SyncUnderglow;
				RgbDirty = true;
			}

			static CButtonContainer s_aZoneToggleBtns[static_cast<size_t>(qm_keyboard3d::ERgbZoneId::NUM_ZONES)];
			static CUi::SDropDownState s_aZoneEffectStates[static_cast<size_t>(qm_keyboard3d::ERgbZoneId::NUM_ZONES)];
			static CLineInputNumber s_aZoneBrightInputs[static_cast<size_t>(qm_keyboard3d::ERgbZoneId::NUM_ZONES)];
			static CLineInputBuffered<32> s_aZoneSpeedInputs[static_cast<size_t>(qm_keyboard3d::ERgbZoneId::NUM_ZONES)];
			static CButtonContainer s_aaZoneColorBtns[static_cast<size_t>(qm_keyboard3d::ERgbZoneId::NUM_ZONES)][qm_keyboard3d::NUM_RGB_ZONE_SWATCHES];
			static unsigned int s_aZonePackedHsla[static_cast<size_t>(qm_keyboard3d::ERgbZoneId::NUM_ZONES)]{};

			// 灯效选项表只列一次：下拉框与展示文案共用同一份 RgbEffectLabel。
			static const char *s_apEffectLabels[static_cast<size_t>(qm_keyboard3d::ERgbEffect::NUM_EFFECTS)] = {
				Localize(qm_keyboard3d::RgbEffectLabel(qm_keyboard3d::ERgbEffect::STATIC)),
				Localize(qm_keyboard3d::RgbEffectLabel(qm_keyboard3d::ERgbEffect::BREATHE)),
				Localize(qm_keyboard3d::RgbEffectLabel(qm_keyboard3d::ERgbEffect::BLINK)),
				Localize(qm_keyboard3d::RgbEffectLabel(qm_keyboard3d::ERgbEffect::WAVE)),
			};

			for(size_t Z = 0; Z < static_cast<size_t>(qm_keyboard3d::ERgbZoneId::NUM_ZONES); ++Z)
			{
				const auto ZoneId = static_cast<qm_keyboard3d::ERgbZoneId>(Z);
				qm_keyboard3d::SRgbZoneConfig &Zone = Profile.m_aZones[Z];
				CUIRect ZoneCard;
				ScrollContent.HSplitTop(Metrics.m_LineHeight * 3.35f, &ZoneCard, &ScrollContent);
				ScrollContent.HSplitTop(Metrics.m_LineSpacing, nullptr, &ScrollContent);
				const ColorRGBA ZoneCardBg = StudioControlSurface(Ui(), false, false, Layout.m_DrawerAlpha * 0.65f);
				DrawRoundedSurface(Ui(), ZoneCard, ZoneCardBg, ui_token::bind_studio::BORDER_GLASS.WithMultipliedAlpha(Layout.m_DrawerAlpha), ui_token::radius::BASE, ui_token::bind_studio::BORDER_WIDTH);

				CUIRect Inner = ZoneCard;
				Inner.Margin(4.0f * Scale, &Inner);
				CUIRect RowTop, RowMid, RowBot;
				const float RowH = (Inner.h - 4.0f * Scale) / 3.0f;
				Inner.HSplitTop(RowH, &RowTop, &RowMid);
				RowMid.HSplitTop(2.0f * Scale, nullptr, &RowMid);
				RowMid.HSplitTop(RowH, &RowMid, &RowBot);
				RowBot.HSplitTop(2.0f * Scale, nullptr, &RowBot);

				// 第一行：分区开关 + 灯效模式下拉框
				CUIRect NameToggle, EffectDropDown;
				RowTop.VSplitRight(std::min(88.0f * Scale, RowTop.w * 0.5f), &NameToggle, &EffectDropDown);
				NameToggle.VSplitRight(ChipGap, &NameToggle, nullptr);

				if(RenderStudioChipButton(Ui(), TextRender(), &s_aZoneToggleBtns[Z], Localize(qm_keyboard3d::RgbZoneLabel(ZoneId)), NameToggle, MicroSize, Scale, Zone.m_Enabled, Layout.m_DrawerAlpha))
				{
					Zone.m_Enabled = !Zone.m_Enabled;
					g_SelectedRgbPreset = -1;
					RgbDirty = true;
				}
				{
					CUi::SDropDownProperties Props;
					Props.m_FontSize = MicroSize;
					Props.m_Enabled = !Ui()->RenderOnly();
					// 触发器仍须在抽屉内可见；弹层可以离开抽屉，但不能越过整屏安全区。
					Props.m_pAnchorViewport = &DrawerRect;
					Props.m_pPopupViewport = Ui()->Screen();
					const int PrevEffect = static_cast<int>(Zone.m_Effect);
					const int NextEffect = Ui()->DoDropDown(&EffectDropDown, PrevEffect, s_apEffectLabels,
						static_cast<int>(qm_keyboard3d::ERgbEffect::NUM_EFFECTS), s_aZoneEffectStates[Z], Props);
					if(NextEffect != PrevEffect && NextEffect >= 0 && NextEffect < static_cast<int>(qm_keyboard3d::ERgbEffect::NUM_EFFECTS))
					{
						Zone.m_Effect = static_cast<qm_keyboard3d::ERgbEffect>(NextEffect);
						if(Zone.m_BlinkHz < 0.2f && Zone.m_Effect != qm_keyboard3d::ERgbEffect::STATIC)
							Zone.m_BlinkHz = 1.0f;
						g_SelectedRgbPreset = -1;
						RgbDirty = true;
					}
				}

				// 第二行：分区亮度与动态速率都是输入框（速率仅动态灯效可用）
				CUIRect ZBrightArea, ZSpeedArea;
				RowMid.VSplitLeft((RowMid.w - ChipGap) * 0.5f, &ZBrightArea, &ZSpeedArea);
				ZSpeedArea.VSplitLeft(ChipGap, nullptr, &ZSpeedArea);
				if(RenderStudioNumberField(Ctx, &s_aZoneBrightInputs[Z], &Zone.m_Brightness, 0, 100, ZBrightArea, "%", MicroSize, Layout.m_DrawerAlpha, Zone.m_Enabled))
				{
					g_SelectedRgbPreset = -1;
					RgbDirty = true;
				}
				{
					const bool SpeedActive = Zone.m_Enabled && Zone.m_Effect != qm_keyboard3d::ERgbEffect::STATIC;
					if(RenderStudioDecimalField(Ctx, &s_aZoneSpeedInputs[Z], &Zone.m_BlinkHz, 0.2f, 4.0f, ZSpeedArea, "Hz", MicroSize, Layout.m_DrawerAlpha, SpeedActive))
					{
						g_SelectedRgbPreset = -1;
						RgbDirty = true;
					}
				}

				// 第三行：6 个快捷色板 + 自定义取色器按钮
				const float SwSize = std::min(RowBot.h * 0.84f, ui_token::bind_studio::SWATCH_SIZE * Scale);
				float Sx = RowBot.x;
				const float Sy = RowBot.y + (RowBot.h - SwSize) * 0.5f;
				for(size_t C = 0; C < qm_keyboard3d::NUM_RGB_ZONE_SWATCHES; ++C)
				{
					const vec3 SwVec = qm_keyboard3d::RgbZoneSwatchColor(C);
					const ColorRGBA SwColor(SwVec.x, SwVec.y, SwVec.z, Layout.m_DrawerAlpha);
					CUIRect Sw{Sx, Sy, SwSize, SwSize};
					const bool SameColor = std::abs(Zone.m_Color.x - SwVec.x) < 0.05f &&
							       std::abs(Zone.m_Color.y - SwVec.y) < 0.05f &&
							       std::abs(Zone.m_Color.z - SwVec.z) < 0.05f;
					DrawRoundedSurface(Ui(), Sw, SwColor, SameColor ? BindEditorAccent(Ui()).WithMultipliedAlpha(Layout.m_DrawerAlpha) : ui_token::bind_studio::BORDER_GLASS.WithMultipliedAlpha(Layout.m_DrawerAlpha), SwSize * 0.5f, SameColor ? 1.8f : 1.0f);
					if(Ui()->DoButtonLogic(&s_aaZoneColorBtns[Z][C], SameColor, &Sw, BUTTONFLAG_LEFT))
					{
						Zone.m_Color = SwVec;
						Zone.m_Enabled = true;
						g_SelectedRgbPreset = -1;
						RgbDirty = true;
					}
					Sx += SwSize + 4.0f * Scale;
				}
				{
					CUIRect CustomSw{RowBot.x + RowBot.w - SwSize * 1.35f, Sy, SwSize * 1.35f, SwSize};
					const bool PickerActive = Ui()->IsPopupOpen(&m_ColorPickerPopupContext) && m_ColorPickerPopupContext.m_pHslaColor == &s_aZonePackedHsla[Z];
					if(!PickerActive)
						s_aZonePackedHsla[Z] = color_cast<ColorHSLA>(ColorRGBA(Zone.m_Color.x, Zone.m_Color.y, Zone.m_Color.z, 1.0f)).Pack(false);
					const ColorRGBA CurZoneColor(Zone.m_Color.x, Zone.m_Color.y, Zone.m_Color.z, Layout.m_DrawerAlpha);
					DrawRoundedSurface(Ui(), CustomSw, CurZoneColor, BindEditorAccent(Ui()).WithMultipliedAlpha(Layout.m_DrawerAlpha), SwSize * 0.35f, PickerActive ? 2.0f : 1.2f);
					{
						CUiScopedSurfaceText PickerText(TextRender(), CurZoneColor);
						Ui()->DoLabel(&CustomSw, "#", MicroSize * 0.9f, TEXTALIGN_MC);
					}
					StudioToolTip(&GameClient()->m_Tooltips, &s_aZonePackedHsla[Z], &CustomSw, Localize("Custom color"));
					const unsigned int PrevPacked = s_aZonePackedHsla[Z];
					const ColorHSLA PickedHsla = DoButton_ColorPickerLogic(&CustomSw, &s_aZonePackedHsla[Z], false, false);
					if(PickerActive || s_aZonePackedHsla[Z] != PrevPacked)
					{
						const ColorRGBA PickedRgba = color_cast<ColorRGBA>(PickedHsla);
						Zone.m_Color = vec3(PickedRgba.r, PickedRgba.g, PickedRgba.b);
						Zone.m_Enabled = true;
						g_SelectedRgbPreset = -1;
						if(s_aZonePackedHsla[Z] != PrevPacked)
							RgbDirty = true;
					}
				}
			}

			if(RgbDirty)
				SaveBindStudioConfig();
		}

		const CUIRect ScrollBounds{ScrollViewport.x, InitialContentY, ScrollViewport.w, std::max(1.0f, ScrollContent.y - InitialContentY)};
		s_InspectorScroll.AddRect(ScrollBounds);
		s_InspectorScroll.End();
		Ui()->ClipDisable();
	}
}
