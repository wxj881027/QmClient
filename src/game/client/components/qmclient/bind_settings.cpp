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
#include <game/client/components/qmclient/bind_key_guide_renderer.h>
#include <game/client/components/qmclient/bind_keyboard_2d_renderer.h>
#include <game/client/components/qmclient/bind_mouse_diagram.h>
#include <game/client/components/qmclient/bind_studio_layout.h>
#include <game/client/components/qmclient/bind_switch_sound.h>
#include <game/client/components/sounds.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/localization.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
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
	qm_bind_studio::SInspectorPosition g_BindInspectorPosition;
	CButtonContainer g_BindInspectorGrip;
	int g_WorkspaceInspectorTab = 0;
	bool g_BindCfgEditor = false;

	ColorRGBA StudioControlSurface(CUi *pUi, bool Selected, bool Hovered)
	{
		const auto &Control = pUi->QmControlTheme();
		if(Selected)
			return Control.m_Accent.WithMultipliedAlpha(0.92f);
		if(Hovered)
			return Control.m_SurfaceHovered;
		return Control.m_Surface.WithMultipliedAlpha(0.76f);
	}

	void DrawStudioGlassPanel(CUi &Ui, const CUIRect &Rect, ColorRGBA Surface, float Scale)
	{
		using namespace ui_token::bind_studio;
		if(Ui.DrawingSuppressed())
			return;

		// 必须等键盘和景深合成到屏幕后再取样。关掉模糊或后端不能捕获时提高底色不透明度。
		Ui.FlushQuadBatch();
		const bool Blurred = Ui.GaussianBlurScopeAlpha() > 0.0f && Ui.Graphics()->IsBackbufferCaptureSupported() &&
				     Ui.RefreshGaussianBlurFromCurrentBackbuffer();
		SRoundedGlowParams Shadow;
		Shadow.m_Radius = RADIUS_CARD;
		Shadow.m_Spread = 13.0f * Scale;
		Shadow.m_Falloff = 2.0f;
		DrawRoundedSurfaceGlow(&Ui, Rect, ui_token::color::NEUTRAL_BLACK.WithAlpha(0.42f), Shadow);
		if(Blurred)
			Ui.RenderGaussianBlur(Rect, Ui.GaussianBlurScopeAlpha(), IGraphics::CORNER_ALL, RADIUS_CARD);
		else
			Surface.a = PANEL_FALLBACK_ALPHA;
		DrawRoundedSurface(&Ui, Rect, Surface, ResolveUiStaticBorder(BORDER_GLASS_HOVER), RADIUS_CARD, ResolveUiStaticBorderWidth(BORDER_WIDTH));
	}

	void MoveStudioInspector(CUi &Ui, qm_bind_studio::SWorkspaceLayout2D &Layout, float Scale, bool Blocked)
	{
		if(Ui.RenderOnly())
			return;
		if(Blocked)
		{
			if(Ui.IsActiveItem(&g_BindInspectorGrip))
				Ui.SetActiveItem(nullptr);
			return;
		}
		const vec2 Mouse(Ui.MouseX(), Ui.MouseY());
		const CUIRect Grip = Layout.Grip(Scale);
		if(Ui.CheckActiveItem(&g_BindInspectorGrip))
		{
			g_BindInspectorPosition.Drag(Layout, Mouse);
			if(!Ui.MouseButton(0))
				Ui.SetActiveItem(nullptr);
		}
		else if(!Ui.ActiveItem() && Ui.MouseInside(&Grip))
		{
			Ui.SetHotItem(&g_BindInspectorGrip);
			if(Ui.MouseButtonClicked(0))
			{
				Ui.SetActiveItem(&g_BindInspectorGrip);
				g_BindInspectorPosition.Begin(Layout, Mouse);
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
			const auto LoadVariant = [pSound](qm_bind_studio::ESwitchSoundVariant Variant, const char *pName) -> int {
				const std::vector<int16_t> vPcm = qm_bind_studio::SynthesizeSwitchClickPcm(Variant, 48000);
				return pSound->LoadRawPcmFromMem(vPcm.data(), static_cast<int64_t>(vPcm.size()), 48000, 1, false, pName);
			};
			s_aSampleIds[0] = LoadVariant(qm_bind_studio::ESwitchSoundVariant::ALPHA, "qm_bind_alpha");
			s_aSampleIds[1] = LoadVariant(qm_bind_studio::ESwitchSoundVariant::MODIFIER, "qm_bind_mod");
			s_aSampleIds[2] = LoadVariant(qm_bind_studio::ESwitchSoundVariant::SPACE_THOCK, "qm_bind_space");
			s_aSampleIds[3] = LoadVariant(qm_bind_studio::ESwitchSoundVariant::MOUSE_MICROSWITCH, "qm_bind_mouse");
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
		float Radius = ui_token::bind_studio::RADIUS_PILL)
	{
		if(Rect.w <= 1.0f || Rect.h <= 1.0f)
			return false;
		const bool Hovered = pUi->MouseInside(&Rect);
		const ColorRGBA BaseFill = StudioControlSurface(pUi, Selected, Hovered);
		const ColorRGBA Border = Selected ? BindEditorAccent(pUi) :
					 Hovered  ? ui_token::bind_studio::BORDER_GLASS_HOVER :
						    ResolveUiStaticBorder(ui_token::color::BORDER_SUBTLE);
		DrawRoundedSurface(pUi, Rect, BaseFill, Border, Radius, Border.a > 0.0f ? ui_token::bind_studio::BORDER_WIDTH : 0.0f);
		CUiScopedSurfaceText SurfaceText(pTextRender, BaseFill);
		SLabelProperties Props;
		Props.m_MaxWidth = std::max(1.0f, Rect.w - 6.0f * Scale);
		Props.m_EllipsisAtEnd = true;
		Props.m_MinimumFontSize = std::max(6.5f, FontSize * 0.78f);
		pUi->DoLabel(&Rect, pLabel, FontSize, TEXTALIGN_MC, Props);
		return pUi->DoButtonLogic(pButton, Selected ? 1 : 0, &Rect, BUTTONFLAG_LEFT) != 0;
	}

	// 配列和页签共用胶囊滑块。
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
		float FontSize)
	{
		if(Ctx.m_pUi == nullptr || pButtons == nullptr || ppLabels == nullptr || Count <= 0 || Count > 16 ||
			Rect.w <= 1.0f || Rect.h <= 1.0f)
			return CurrentIndex;
		CUIRect aSlots[16];
		CUIRect Remainder = Rect;
		const float SlotWidth = Rect.w / static_cast<float>(Count);
		for(int Index = 0; Index < Count; ++Index)
			Remainder.VSplitLeft(SlotWidth, &aSlots[Index], &Remainder);

		const ui_widget::SCapsuleTabBarStyle Style = Menus.CapsuleTabBarStyleFor(SurfaceColor);
		const int Next = ui_widget::CapsuleTabBar(Ctx, GroupId, aSlots, Count, CurrentIndex, Style);
		for(int Index = 0; Index < Count; ++Index)
			Menus.DoButton_MenuTab(&pButtons[Index], ppLabels[Index], Next == Index, &aSlots[Index], IGraphics::CORNER_ALL,
				nullptr, nullptr, nullptr, nullptr, ui_token::bind_studio::RADIUS_PILL, nullptr, nullptr, FontSize, true);
		return Next;
	}

	// 静态缓存六套配列，悬停和绘制共用同一份键位数据。
	const qm_bind_studio::SKeyboardModelSpec &StudioModelSpec(qm_bind_studio::EKeyboardModelId Id)
	{
		static const auto s_aModels = [] {
			std::array<qm_bind_studio::SKeyboardModelSpec, static_cast<size_t>(qm_bind_studio::EKeyboardModelId::NUM_MODELS)> aModels;
			for(size_t i = 0; i < aModels.size(); ++i)
				aModels[i] = qm_bind_studio::BuildKeyboardModelSpec(static_cast<qm_bind_studio::EKeyboardModelId>(i));
			return aModels;
		}();
		return s_aModels[std::clamp(static_cast<int>(Id), 0, static_cast<int>(s_aModels.size()) - 1)];
	}

	void RenderStudioModelStrip(CMenus &Menus, const IUiContext &Ctx, const CUIRect &Strip, ColorRGBA Fill, float FontSize)
	{
		using qm_bind_studio::EKeyboardModelId;
		constexpr int Count = static_cast<int>(EKeyboardModelId::NUM_MODELS);
		static CButtonContainer s_aModelBtns[Count];
		const char *apLabels[Count];
		for(int i = 0; i < Count; ++i)
			apLabels[i] = Localize(StudioModelSpec(static_cast<EKeyboardModelId>(i)).m_pShortLabel);
		const int Current = g_Config.m_QmBindStudio2DModel;
		const int Next = RenderStudioCapsuleStrip(Menus, Ctx, MakeUiScopeHash("qm_bind_2d_models"), s_aModelBtns,
			apLabels, Count, Current, Strip, Fill, FontSize);
		if(Next < 0 || Next >= Count || Next == Current || Ctx.m_pUi->RenderOnly())
			return;
		g_Config.m_QmBindStudio2DModel = Next;
		g_BindKeyboard2DRenderer.m_Pointer = {};
	}

	void RenderStudioModifiers(CUi *pUi, SBindEditorUiState &State, CUIRect Inner, float FontSize, float Scale, float Gap)
	{
		static constexpr std::array<const char *, 4> s_apModLabels = {"Ctrl", "Alt", "Shift", "Win"};
		static constexpr std::array<int, 4> s_aModIds = {KeyModifier::CTRL, KeyModifier::ALT, KeyModifier::SHIFT, KeyModifier::GUI};
		const float Count = static_cast<float>(s_apModLabels.size());
		const float ButtonWidth = (Inner.w - Gap * (Count - 1.0f)) / Count;
		for(size_t Idx = 0; Idx < s_apModLabels.size(); ++Idx)
		{
			CUIRect ModBtn;
			Inner.VSplitLeft(ButtonWidth, &ModBtn, &Inner);
			const bool Checked = (State.ActiveSlot().m_ModifierMask & ModifierBit(s_aModIds[Idx])) != 0;
			if(RenderStudioChipButton(pUi, pUi->TextRender(), &State.m_aModifierButtons[Idx], s_apModLabels[Idx], ModBtn, FontSize, Scale, Checked, ui_token::radius::TIGHT))
			{
				State.m_ModifierMask = State.ActiveSlot().m_ModifierMask ^ ModifierBit(s_aModIds[Idx]);
				if(State.m_HasSelected)
					State.m_Selected.m_ModifierMask = State.m_ModifierMask;
				State.m_Error.clear();
			}
			if(Idx + 1 < s_apModLabels.size())
				Inner.VSplitLeft(Gap, nullptr, &Inner);
		}
	}

	void DrawStudioActionRow(CUi *pUi, const CUIRect &Row, size_t Index, size_t Count, float Padding, bool Hovered)
	{
		// 相邻行共用直边，只有列表首尾保留圆角。编辑时也保留分隔线和行高。
		const int Corners = (Index == 0 ? IGraphics::CORNER_T : IGraphics::CORNER_NONE) | (Index + 1 == Count ? IGraphics::CORNER_B : IGraphics::CORNER_NONE);
		DrawRoundedSurface(pUi, Row, ResolveConfiguredControlSurface(), ui_token::color::COLOR_TRANSPARENT, ui_token::radius::BASE, 0.0f, Corners);
		if(Hovered)
			DrawRoundedSurface(pUi, Row, ui_token::color::TINT_ROW_ACTIVE, ui_token::color::COLOR_TRANSPARENT, ui_token::radius::BASE, 0.0f, Corners);
		if(Index > 0)
		{
			CUIRect Divider;
			Row.VMargin(Padding, &Divider);
			Divider.h = ui_token::bind_studio::BORDER_WIDTH;
			DrawRoundedSurface(pUi, Divider, ResolveUiStaticBorder(ui_token::color::BORDER_SUBTLE), ui_token::color::COLOR_TRANSPARENT, 0.0f);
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
							if(g_BindKeyboard2DRenderer.m_Pointer.Locked())
								g_BindKeyboard2DRenderer.m_Pointer.LockKey(CaptureResult.m_Bind.m_Key);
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

void CMenus::ReleaseBindKeyboardPreview()
{
	g_BindKeyboard2DRenderer.Release(Graphics());
}

void CMenus::OpenBindEditorWorkspace(int FocusKey, int ModifierMask)
{
	if(!m_BindEditorWorkspaceActive)
	{
		m_BindEditorReturnToStart = m_ShowStart;
		g_BindCfgEditor = false;
		g_BindKeyboard2DRenderer.m_Pointer = {};
		g_BindInspectorPosition = {};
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
		g_WorkspaceInspectorTab = 0;
		g_BindKeyboard2DRenderer.m_Pointer = {};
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
	SBindEditorUiState &State = BindEditorState();
	if(Ui() != nullptr)
		Ui()->ReleaseActiveTextInput(&State.m_EditActionInput);
	State.m_EditActionIndex = -1;
	State.m_EditActionRectValid = false;
	m_BindEditorWorkspaceActive = false;
	g_BindCfgEditor = false;
	g_BindKeyboard2DRenderer.m_Pointer = {};
	if(Ui() != nullptr && Ui()->IsActiveItem(&g_BindInspectorGrip))
		Ui()->SetActiveItem(nullptr);
	if(Graphics() != nullptr)
		ReleaseBindKeyboardPreview();
	if(Client() != nullptr && Client()->State() == IClient::STATE_OFFLINE && m_BindEditorReturnToStart)
		m_ShowStart = true;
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
	if(m_BindEditorWorkspaceActive)
	{
		g_WorkspaceInspectorTab = 0;
		g_BindKeyboard2DRenderer.m_Pointer = {};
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
			const ColorRGBA PlateFill = Selected ? ResolveConfiguredAccentColor().WithAlpha(0.22f) : Hovered ? ui_token::color::SURFACE_HIGHLIGHT :
															   CompositeUiSurface(ResolveConfiguredControlSurface(), ui_token::color::SURFACE_BACKDROP);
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
			const ColorRGBA MouseBodyFill = CompositeUiSurface(ResolveConfiguredInterfaceSurface(1.0f, ui_token::panel::SURFACE_COLOR_SCALE), ui_token::color::SURFACE_BACKDROP);
			const ColorRGBA MousePlateFill = ResolveConfiguredControlSurface();
			DrawRoundedSurface(Ui(), BodyShadow, ui_token::color::SURFACE_OVERLAY.WithMultipliedAlpha(0.5f), ui_token::color::COLOR_TRANSPARENT, Diagram.m_BodyRadius);
			DrawRoundedSurface(Ui(), Diagram.m_Body, MouseBodyFill, ResolveUiStaticBorder(ui_token::color::BORDER_SUBTLE), Diagram.m_BodyRadius, ResolveUiStaticBorderWidth(ui_token::feedback::ICON_BORDER_WIDTH));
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
			const auto DrawWheelBackdrop = [this, &Diagram, MousePlateFill]() {
				DrawRoundedSurface(Ui(), Diagram.m_Wheel, MousePlateFill, ResolveUiStaticBorder(ui_token::color::BORDER_SUBTLE), Diagram.m_WheelRadius, ResolveUiStaticBorderWidth(ui_token::feedback::ICON_BORDER_WIDTH * 0.5f));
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
					DrawRoundedSurface(Ui(), Plate, MousePlateFill, ResolveUiStaticBorder(ui_token::color::BORDER_SUBTLE), Zone.m_Radius, ResolveUiStaticBorderWidth(ui_token::feedback::ICON_BORDER_WIDTH * 0.5f), Zone.m_Corners);
				else if(TiltPad && (Hovered || Selected))
					DrawRoundedSurface(Ui(), Plate, ui_token::color::TINT_PART_ACTIVE, ResolveUiStaticBorder(ui_token::color::BORDER_SUBTLE), Zone.m_Radius, ResolveUiStaticBorderWidth(ui_token::feedback::ICON_BORDER_WIDTH * 0.5f), Zone.m_Corners);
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

void CMenus::RenderQmBindKeyInspectorColumn(CUIRect &Right, const SSettingsContentMetrics &Metrics, const bool ReadOnly, bool Studio)
{
	SBindEditorUiState &State = BindEditorState();
	const float LineHeight = Metrics.m_LineHeight;
	const float LineSpacing = Metrics.m_LineSpacing;
	const float BodySize = Metrics.m_BodySize;

	CSettingsContentLayoutFlow Flow(Right);
	if(!Studio)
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
		if(!Studio)
		{
			CUIRect UndoRect;
			const float UndoSize = std::max(LineHeight, LineHeight * Metrics.m_UiScale);
			BoundHeader.VSplitRight(std::min(UndoSize, BoundHeader.w * 0.4f), &BoundHeader, &UndoRect);
			RenderBindUndoButton(Ui(), GameClient(), State, UndoRect, m_BindEditorWorkspaceActive);
		}
		DoSettingsMenuLabel(SETTINGS_CONTROLS, -1, -1, "qm-bind-editor-current", &BoundHeader, Localize("Bound functions"), BodySize, TEXTALIGN_ML, {}, (int)BoundHeader.w);
	}
	Flow.Space(Studio ? LineSpacing : LineSpacing * 0.4f);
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
	const float NodeHeight = Studio ? Metrics.m_ListRowHeight : LineHeight;
	const float PadX = ui_token::control::PadX(BodySize) + (Studio ? Metrics.m_CardGap * 0.5f : 0.0f);
	if(Parsed.m_vCommands.empty())
	{
		CUIRect EmptyRow;
		if(Flow.Control("bind-empty-functions", NodeHeight, EmptyRow))
		{
			if(Studio)
			{
				DrawStudioActionRow(Ui(), EmptyRow, 0, 1, PadX, false);
				EmptyRow.VMargin(PadX, &EmptyRow);
			}
			CUiScopedSurfaceText EmptyText(TextRender(), ResolveConfiguredControlSurface(), Studio);
			if(Studio)
				TextRender()->TextColor(TextRender()->GetTextColor().WithMultipliedAlpha(0.65f));
			Ui()->DoLabel(&EmptyRow, Localize("No functions bound"), BodySize, TEXTALIGN_ML);
		}
		if(!Studio)
			Flow.Space(LineSpacing);
	}
	else
	{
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
			if(!Studio)
				Flow.Space(LineSpacing * 0.35f);
			if(!HasRow)
				continue;
			SBindEditorUiState::SActionControls *pControls = Index < State.m_vActionControls.size() ? &State.m_vActionControls[Index] : nullptr;
			const bool Editing = State.m_EditActionIndex == (int)Index && State.m_EditActionSlot == ActiveSlot;
			if(Studio)
				DrawStudioActionRow(Ui(), Row, Index, Parsed.m_vCommands.size(), PadX, !Editing && CanEditRows && Ui()->VisualMouseHovered(&Row));
			if(Editing)
			{
				State.m_EditActionRect = Row;
				State.m_EditActionRectValid = true;
				if(Studio)
					Row.Margin((NodeHeight - Metrics.m_ButtonHeight) * 0.5f, &Row);
				const float IconButtonSize = Row.h;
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
			// 命令编辑和删除分别命中，点击垃圾桶不会先进入编辑。
			CUIRect Content, Label, RemoveSlot;
			if(Studio)
			{
				Row.VSplitRight(NodeHeight, &Content, &RemoveSlot);
				Content.VSplitLeft(PadX, nullptr, &Label);
			}
			else
			{
				const float NodeRadius = ui_token::list::RowRadius(Row.h);
				DrawRoundedSurface(Ui(), Row, ResolveConfiguredControlSurface(), ui_token::color::COLOR_TRANSPARENT, NodeRadius);
				if(Ui()->MouseInside(&Row))
				{
					DrawRoundedSurface(Ui(), Row, ui_token::color::TINT_ROW_ACTIVE, ui_token::color::COLOR_TRANSPARENT, NodeRadius);
					DrawRoundedSurface(Ui(), Row, ui_token::color::COLOR_TRANSPARENT, ui_token::feedback::ACTIVE_BORDER, NodeRadius, ui_token::feedback::ICON_BORDER_WIDTH);
				}
				CUIRect Marker;
				Row.VSplitLeft(PadX, nullptr, &Content);
				Content.VSplitRight(ui_token::list::TrailingActionSize(BodySize), &Content, &RemoveSlot);
				Content.VSplitLeft(LineHeight * 0.30f, &Marker, &Label);
				Label.VSplitLeft(ui_token::control::IconTextGap(BodySize), nullptr, &Label);
				Marker.HMargin(LineHeight * 0.30f, &Marker);
				DrawRoundedSurface(Ui(), Marker, BindEditorAccent(Ui()), ui_token::color::COLOR_TRANSPARENT, Marker.w * 0.5f);
			}
			Label.VSplitRight(PadX * 0.5f, &Label, nullptr);
			SLabelProperties Props;
			Props.m_MaxWidth = std::max(1.0f, Label.w);
			Props.m_EllipsisAtEnd = true;
			Props.m_MinimumFontSize = std::max(8.0f, BodySize * 0.82f);
			// 行底是控件表面，正文颜色必须按该表面解析；直接用默认字色会在浅色主题下
			// 变成一块深底上的浅字。
			CUiScopedSurfaceText RowText(TextRender(), ResolveConfiguredControlSurface());
			Ui()->DoLabel(&Label, Parsed.m_vCommands[Index].c_str(), BodySize, TEXTALIGN_ML, Props);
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
			const bool RemoveAvailable = Parsed.m_Complete && !GameClient()->m_KeyBinder.IsActive();
			if(pControls != nullptr)
			{
				char aDeleteMessage[192];
				str_format(aDeleteMessage, sizeof(aDeleteMessage), Localize("Delete \"%s\"?"), Parsed.m_vCommands[Index].c_str());
				const bool RemoveClicked = ui_widget::DoListRowDelete(ui_widget::ControlContext(Ui()), &pControls->m_Remove,
					Row, RemoveSlot, BodySize, true, RemoveAvailable, nullptr, aDeleteMessage, true);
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

	if(Studio)
	{
		CUIRect Divider;
		if(Flow.Control("bind-add-divider", 2.0f * Metrics.m_SectionGap, Divider))
			ui_widget::DrawFadeDivider(Ui(), Divider);
	}
	else
		Flow.Space(LineSpacing * 0.35f);
	RenderQmBindCommandEditor(Right, ActiveSlot, ReadOnly, Metrics, Studio);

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
				TextRender()->TextColor(ui_token::color::DANGER);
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

	auto &Pointer = g_BindKeyboard2DRenderer.m_Pointer;
	if(GameClient()->m_GameConsole.IsActive() || GameClient()->m_KeyBinder.IsActive())
	{
		Pointer.m_PendingModifier = KEY_UNKNOWN;
		return false;
	}

	SBindEditorUiState &State = BindEditorState();
	const bool Blocked = m_Popup != POPUP_NONE || Ui()->IsPopupOpen() || CLineInput::GetActiveInput() || State.m_CapturePending;
	const bool Pressed = (Event.m_Flags & IInput::FLAG_PRESS) != 0;
	const bool TogglePerf = Input()->ModifierIsPressed() && Input()->ShiftIsPressed() && Event.m_Key == KEY_P;
	const bool Undo = !g_BindCfgEditor && Input()->ModifierIsPressed() && Event.m_Key == KEY_Z;
	const int Self = CBinds::GetModifierMaskOfKey(Event.m_Key);
	const bool SelectKey = Pointer.AcceptKey(Event, Self != 0, Blocked || g_BindCfgEditor || State.m_EditActionIndex >= 0 || Ui()->ActiveItem() || Event.m_Key == KEY_ESCAPE || TogglePerf || Undo);
	if(!Blocked && Pressed)
	{
		if(Event.m_Key == KEY_ESCAPE)
		{
			if(g_BindCfgEditor)
				g_BindCfgEditor = false;
			else
				CloseBindEditorWorkspace();
			return true;
		}
		if(TogglePerf)
		{
			g_Config.m_ClShowPerf ^= 1;
			return true;
		}
		if(Undo)
		{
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
	}

	if(SelectKey)
	{
		const int Mask = (State.m_ModifierMask | CBinds::GetModifierMask(Input())) & ~Self;
		State.m_Selected = CBindSlot(Event.m_Key, Mask);
		State.m_HasSelected = true;
		State.m_Error.clear();
		State.m_Status.clear();
		Pointer.LockKey(Event.m_Key);
		g_WorkspaceInspectorTab = 0;
		PlayBindStudioKeySound(GameClient(), Event.m_Key);
		return true;
	}
	Ui()->OnInput(Event);
	return true;
}

void CMenus::RenderBindKeyboard2DWorkspace(CUIRect Screen, const SSettingsContentMetrics &Metrics)
{
	using namespace ui_token::bind_studio;
	const bool ReadOnly = Ui()->RenderOnly();
	const float Scale = Metrics.m_UiScale;
	auto Layout = qm_bind_studio::LayoutWorkspace2D(Screen, Scale, g_BindInspectorPosition);
	if(Layout.m_Inspector.w <= 0.0f || Layout.m_Inspector.h <= 0.0f)
		return;

	Screen.Draw(ResolveConfiguredInterfaceSurface(1.0f, ui_token::panel::SURFACE_COLOR_SCALE), IGraphics::CORNER_NONE, 0.0f);
	IUiContext Ctx = SettingsUiContext("qm_bind_workspace_2d", Scale);
	const ColorRGBA Surface = ResolveConfiguredInterfaceSurface(1.0f, ui_token::panel::SURFACE_COLOR_SCALE);
	{
		CUiScopedGaussianBlurSuppression SuppressBlur(Ui());
		static CButtonContainer s_BackButton, s_CfgButton;
		if(RenderStudioIconButton(Ui(), &s_BackButton, EQmIcon::ARROW_LEFT, FontIcons::FONT_ICON_CHEVRON_LEFT, 0, Layout.m_Back) && !ReadOnly)
		{
			CloseBindEditorWorkspace();
			return;
		}
		StudioToolTip(&GameClient()->m_Tooltips, &s_BackButton, &Layout.m_Back, Localize("Back"));
		RenderStudioModelStrip(*this, Ctx, Layout.m_Models, Surface, Metrics.m_BodySize);
		if(RenderStudioChipButton(Ui(), TextRender(), &s_CfgButton, Localize("CFG"), Layout.m_Cfg, Metrics.m_BodySize, Scale, false) && !ReadOnly)
		{
			g_BindCfgEditor = true;
			g_BindKeyboard2DRenderer.Release(Graphics());
			return;
		}
	}

	SBindEditorUiState &State = BindEditorState();
	const bool Blocked = Ui()->PointerInputBlocked() || Ui()->IsPopupOpen() || GameClient()->m_KeyBinder.IsActive() ||
			     State.m_CapturePending || GameClient()->m_GameConsole.IsActive();
	MoveStudioInspector(*Ui(), Layout, Scale, Blocked);
	const auto &Model = StudioModelSpec(static_cast<qm_bind_studio::EKeyboardModelId>(g_Config.m_QmBindStudio2DModel));
	const qm_bind_studio::SKeyboard2D Keyboard(Model, Layout);
	auto &Pointer = g_BindKeyboard2DRenderer.m_Pointer;
	auto &Anim = GameClient()->UiRuntimeV2()->AnimRuntime();
	int Hovered = KEY_UNKNOWN;
	if(!ReadOnly)
	{
		using EPhase = qm_bind_studio::SKeyboard2DPointer::EPhase;
		EPhase Phase = EPhase::BLOCKED;
		if(!Blocked && !Ui()->ActiveItem() && !CLineInput::GetActiveInput() && State.m_EditActionIndex < 0 &&
			!Ui()->MouseButton(1) && !Ui()->MouseButton(2))
		{
			if(Ui()->MouseButtonClicked(0))
				Phase = EPhase::PRESS;
			else if(Ui()->MouseButton(0))
				Phase = EPhase::DRAG;
			else
				Phase = Ui()->LastMouseButton(0) ? EPhase::RELEASE : EPhase::HOVER;
		}
		const vec2 Mouse(Ui()->MouseX(), Ui()->MouseY());
		Hovered = Pointer.Track(Anim, Keyboard, Mouse, Phase);
		const auto Result = Pointer.Update(Hovered, Keyboard.InInspector(Mouse), Phase);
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

	const CBindSlot Selected = State.ActiveSlot();
	const CUIRect TemporaryKey = Keyboard.TemporaryKey(Selected.m_Key, Pointer.Locked(), Scale);
	{
		CUiScopedGaussianBlurSuppression SuppressBlur(Ui());
		g_BindKeyboard2DRenderer.Render(*Ui(), Anim, Keyboard, GameClient()->m_Binds, Selected.m_ModifierMask, Selected.m_Key, Hovered, TemporaryKey);
	}
	const auto Inspector = qm_bind_studio::LayoutInspector(Layout, Metrics);
	if(Inspector.m_Content.h <= 0.0f)
		return;
	const ColorRGBA Panel = Surface;
	DrawStudioGlassPanel(*Ui(), Layout.m_Inspector, Panel, Scale);
	CUiScopedGaussianBlurSuppression SuppressBlur(Ui());
	const CUIRect Grip = Layout.Grip(Scale);
	const bool GripActive = Ui()->IsActiveItem(&g_BindInspectorGrip) || Ui()->MouseInside(&Grip);
	const float GripWidth = std::min(GRIP_WIDTH * Scale, Grip.w * 0.5f);
	const CUIRect Handle{Grip.Center().x - GripWidth * 0.5f, Grip.Center().y - Scale, GripWidth, Scale * 2.0f};
	DrawRoundedSurface(Ui(), Handle, GripActive ? ui_token::color::TEXT_PRIMARY : ui_token::bind_studio::BORDER_GLASS_HOVER, ui_token::color::COLOR_TRANSPARENT, RADIUS_PILL);

	// 锁定时让状态图标与键帽指示线共用当前界面强调色，不再写死蓝白。
	CUIRect Icon = Inspector.m_Icon;
	const ColorRGBA Accent = ResolveUiSurfaceIconColor(Panel, Ui()->QmControlTheme().m_Accent.WithAlpha(1.0f));
	const ColorRGBA GuideCore = ResolveUiSurfaceForeground(Accent);
	DrawRoundedSurface(Ui(), Icon, Pointer.Locked() ? Accent.WithAlpha(0.24f) : Accent.WithAlpha(0.14f),
		Pointer.Locked() ? Accent : ui_token::color::COLOR_TRANSPARENT, ui_token::radius::BASE, BORDER_WIDTH);
	Icon.Margin(Icon.h * 0.22f, &Icon);
	Ui()->DrawQmIcon(Icon, Pointer.Locked() ? EQmIcon::LOCK : EQmIcon::KEYBOARD,
		Pointer.Locked() ? FontIcons::FONT_ICON_LOCK : FontIcons::FONT_ICON_KEYBOARD, Pointer.Locked() ? GuideCore : Accent);
	RenderBindKeyCapture(GameClient(), State, Inspector.m_Capture, Metrics.m_HeadlineSize, ReadOnly);
	RenderBindUndoButton(Ui(), GameClient(), State, Inspector.m_Undo, true);
	RenderStudioModifiers(Ui(), State, Inspector.m_Modifiers, Metrics.m_BodySize, Scale, CHIP_GAP * Scale);

	static CButtonContainer s_aTabs[2];
	const char *apLabels[] = {Localize("Bind"), Localize("Bind overview")};
	const int Tab = RenderStudioCapsuleStrip(*this, Ctx, MakeUiScopeHash("qm_bind_2d_tabs"), s_aTabs, apLabels,
		2, g_WorkspaceInspectorTab == 1 ? 1 : 0, Inspector.m_Tabs, Panel, Metrics.m_BodySize);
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
	CUIRect Inner = Inspector.m_Content;
	const auto Policy = QmResolveScrollPolicy({EQmScrollProfile::SETTINGS_INNER, EQmScrollAxis::VERTICAL, Metrics.m_ListRowHeight}, Scale, 0.0f);
	const auto Params = QmScrollRegionParamsFromPolicy(Policy);
	Scroll.Begin(&Inner, &Params);
	CUIRect Content = Inner;
	const float StartY = Content.y;
	if(Tab == 1)
		RenderQmBindOverviewContent(Content, ReadOnly, &Metrics);
	else
		RenderQmBindKeyInspectorColumn(Content, Metrics, ReadOnly, true);
	Scroll.AddRect({Inner.x, StartY, Inner.w, std::max(1.0f, Content.y - StartY)});
	Scroll.End();

	const CBindSlot Slot = State.ActiveSlot();
	if(Slot.m_Key == Selected.m_Key)
	{
		const char *pCommand = GameClient()->m_Binds.Get(Slot);
		qm_bind_studio::RenderKeyGuide(*Ui(), Anim, GameClient()->m_Tooltips, Keyboard, Pointer, TemporaryKey,
			Slot.m_Key, pCommand[0] != '\0' ? pCommand : Localize("Unbound"), Scale);
	}
}

void CMenus::RenderBindEditorWorkspace(CUIRect Screen)
{
	AddMenuHitRegion(Screen);
	m_MenuOutsideClickPending = false;
	const SSettingsContentMetrics Metrics = qm_bind_studio::ResolveBindStudioMetrics(Screen.w);
	if(!g_BindCfgEditor)
	{
		RenderBindKeyboard2DWorkspace(Screen, Metrics);
		return;
	}

	const auto Layout = qm_bind_studio::LayoutWorkspace2D(Screen, Metrics.m_UiScale);
	static CButtonContainer s_BackButton;
	if(RenderStudioIconButton(Ui(), &s_BackButton, EQmIcon::ARROW_LEFT, FontIcons::FONT_ICON_CHEVRON_LEFT, 0, Layout.m_Back) && !Ui()->RenderOnly())
	{
		g_BindCfgEditor = false;
		return;
	}
	StudioToolTip(&GameClient()->m_Tooltips, &s_BackButton, &Layout.m_Back, Localize("Back"));
	SBindEditorUiState &State = BindEditorState();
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
	};
	const CBindSlot BindTarget = State.m_Selected.m_Key != KEY_UNKNOWN ? State.m_Selected : CBindSlot(KEY_UNKNOWN, KeyModifier::NONE);
	CUIRect DocumentRect = Layout.m_Canvas;
	RenderSettingsBindCfgEditor(DocumentRect, BindTarget, &OnApplyDocumentBind, Ui()->RenderOnly(), true);
}
