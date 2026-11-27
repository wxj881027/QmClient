#include <base/system.h>

#include <engine/input.h>
#include <engine/shared/config.h>
#include <engine/shared/localization.h>
#include <engine/textrender.h>

#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiNavigation.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiSurfaceText.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/binds.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/bind_editor.h>
#include <game/client/components/qmclient/bind_studio_layout.h>
#include <game/client/components/qmclient/cfg_text_editor.h>
#include <game/client/gameclient.h>
#include <game/client/lineinput.h>
#include <game/client/ui.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

namespace
{
	// 编辑器正文容量沿用绑定编辑器的上限：一条 bind 行 + 若干注释足够，
	// 再大就会与控制台的 16KB 单行上限脱节。
	constexpr size_t CFG_EDITOR_CAPACITY = qm_bind_editor::INPUT_CAPACITY;

	struct SCfgEditorState
	{
		CLineInputBuffered<CFG_EDITOR_CAPACITY> m_Input;
		CButtonContainer m_ValidateBtn;
		CButtonContainer m_ApplyBtn;
		CButtonContainer m_ReloadBtn;
		bool m_Initialized = false;
		// 初始化时用的槽位：换选中键后自动重载，避免把 A 的 cfg 写到 B 上。
		CBindSlot m_DocSlot = CBindSlot(KEY_UNKNOWN, KeyModifier::NONE);
		std::string m_Message;
		bool m_MessageIsError = false;
		// 行号槽缓存：按「文本哈希 + 换行宽度」失效，换文本才重新量视觉行数。
		uint64_t m_CachedHash = 0;
		float m_CachedLineWidth = 0.0f;
		float m_CachedFontSize = 0.0f;
		// 每条逻辑行在屏幕上的首行行号（0 起，按视觉行计）。
		std::vector<int> m_vVisualRowOfLine;
	};

	SCfgEditorState &CfgEditorState()
	{
		static SCfgEditorState s_State;
		return s_State;
	}

	uint64_t HashText(const char *pText)
	{
		uint64_t Hash = 1469598103934665603ull;
		for(const char *pCursor = pText; *pCursor != '\0'; ++pCursor)
		{
			Hash ^= static_cast<unsigned char>(*pCursor);
			Hash *= 1099511628211ull;
		}
		return Hash;
	}

	// 逐逻辑行量视觉行数：自动换行的长行也能让行号停在自己那一行的首个视觉行上，
	// 不会出现行号一路错位到编辑器末尾。
	void RebuildGutterCache(SCfgEditorState &State, ITextRender *pTextRender, float FontSize, float LineWidth, float LineSpacing)
	{
		State.m_vVisualRowOfLine.clear();
		int Row = 0;
		size_t Start = 0;
		const char *pText = State.m_Input.GetString();
		const size_t Length = State.m_Input.GetLength();
		while(true)
		{
			State.m_vVisualRowOfLine.push_back(Row);
			const size_t End = std::string_view(pText, Length).find('\n', Start);
			const size_t LineLength = End == std::string_view::npos ? Length - Start : End - Start;
			std::string LineText(pText + Start, LineLength);
			int Rows = 1;
			if(!LineText.empty() && pTextRender != nullptr)
			{
				const STextBoundingBox Box = pTextRender->TextBoundingBox(FontSize, LineText.c_str(), -1, std::max(1.0f, LineWidth), LineSpacing);
				Rows = std::max(1, Box.m_LineCount);
			}
			Row += Rows;
			if(End == std::string_view::npos)
				break;
			Start = End + 1;
		}
	}

	void LoadDocumentFromBind(SCfgEditorState &State, CBinds &Binds, const CBindSlot &Slot)
	{
		char aKeyName[64] = {};
		Binds.GetKeyBindName(Slot.m_Key, Slot.m_ModifierMask, aKeyName, sizeof(aKeyName));
		const std::string Document = qm_cfg_editor::BuildDocument(aKeyName, Binds.Get(Slot));
		State.m_Input.Set(Document.c_str());
		State.m_Input.SetScrollOffsetY(0.0f);
		State.m_Input.SetScrollOffsetYChange(0.0f);
		State.m_DocSlot = Slot;
		State.m_Message.clear();
		State.m_MessageIsError = false;
		State.m_CachedHash = 0;
	}
} // namespace

void CMenus::RenderSettingsBindCfgEditor(CUIRect MainView, const CBindSlot &TargetSlot, const std::function<void(const CBindSlot &, const char *)> &OnApplyBind, const bool ReadOnly)
{
	if(MainView.w <= 4.0f || MainView.h <= 4.0f)
		return;

	SCfgEditorState &State = CfgEditorState();
	CBinds &Binds = GameClient()->m_Binds;
	// 与工作室同一套视口缩放：同屏并排的两块 UI 不能各用一把尺子。
	const float Scale = qm_bind_studio::ResolveBindStudioMetrics(MainView.w).m_UiScale;
	const float CodeSize = ui_token::cfg_editor::FONT_CODE * Scale;
	const float UiSize = ui_token::cfg_editor::FONT_UI * Scale;
	const float LineSpacing = CodeSize * ui_token::cfg_editor::LINE_SPACING_RATIO;
	const float RowStep = CodeSize + LineSpacing;

	// 目标键换了就重载正文：编辑器永远是「当前键槽」的 cfg，不保留上一颗键的草稿。
	if(!State.m_Initialized || State.m_DocSlot != TargetSlot)
	{
		LoadDocumentFromBind(State, Binds, TargetSlot);
		State.m_Initialized = true;
	}

	char aKeyName[64] = {};
	Binds.GetKeyBindName(TargetSlot.m_Key, TargetSlot.m_ModifierMask, aKeyName, sizeof(aKeyName));

	// ==== 面板外壳：玻璃底板 + 细描边，深色代码区（VS Code 观感） ====
	DrawRoundedSurface(Ui(), MainView, ui_token::cfg_editor::SURFACE, ui_token::cfg_editor::BORDER, ui_token::radius::CARD, ui_token::bind_studio::BORDER_WIDTH);
	Ui()->ClipEnable(&MainView);

	CUIRect Body = MainView;
	CUIRect Toolbar, Status, EditorArea;
	Body.HSplitTop(ui_token::cfg_editor::TOOLBAR_HEIGHT * Scale, &Toolbar, &Body);
	Body.HSplitBottom(ui_token::cfg_editor::STATUS_HEIGHT * Scale, &EditorArea, &Status);

	// ==== 工具条：文件名 + 校验 + 读回 + 应用到按键 ====
	{
		CUIRect ToolbarInner = Toolbar;
		ToolbarInner.Margin(ui_token::cfg_editor::CODE_PADDING_X * Scale, &ToolbarInner);
		CUIRect ApplyRect, ReloadRect, ValidateRect, FileLabel;
		const float ButtonW = std::min(ui_token::cfg_editor::TOOLBAR_BUTTON_WIDTH * Scale, ToolbarInner.w * 0.3f);
		ToolbarInner.VSplitRight(ButtonW, &ToolbarInner, &ApplyRect);
		ToolbarInner.VSplitRight(ui_token::cfg_editor::TOOLBAR_GAP * Scale, &ToolbarInner, nullptr);
		ToolbarInner.VSplitRight(ButtonW * 0.7f, &ToolbarInner, &ReloadRect);
		ToolbarInner.VSplitRight(ui_token::cfg_editor::TOOLBAR_GAP * Scale, &ToolbarInner, nullptr);
		ToolbarInner.VSplitRight(ButtonW * 0.8f, &ToolbarInner, &ValidateRect);
		ToolbarInner.VSplitRight(ui_token::cfg_editor::TOOLBAR_GAP * Scale, &ToolbarInner, nullptr);
		FileLabel = ToolbarInner;
		FileLabel.VMargin(1.0f * Scale, &FileLabel);

		const IUiContext Ctx = ui_widget::ControlContext(Ui());
		const bool CanApply = !ReadOnly && !Ui()->RenderOnly();
		IInput *pInput = Input();
		const auto FindKey = [pInput](const std::string_view Bare) -> int {
			const std::string BareName(Bare);
			return pInput->FindKeyByName(BareName.c_str());
		};

		// 文件名：qm_bind/<键名>.cfg，与落盘位置同一命名口径。
		char aFileLabel[128];
		str_format(aFileLabel, sizeof(aFileLabel), "qm_bind/%s.cfg", aKeyName[0] != '\0' ? aKeyName : "key");
		SLabelProperties FileProps;
		FileProps.m_MaxWidth = std::max(1.0f, FileLabel.w);
		FileProps.m_EllipsisAtEnd = true;
		TextRender()->TextColor(ui_token::cfg_editor::STATUS_TEXT);
		Ui()->DoLabel(&FileLabel, aFileLabel, UiSize, TEXTALIGN_ML, FileProps);
		TextRender()->TextColor(TextRender()->DefaultTextColor());

		if(ui_widget::SecondaryButton(Ctx, &State.m_ValidateBtn, Localize("Validate"), ValidateRect, !CanApply, EUiButtonGeometry::CONTROL))
		{
			// 键名是否可识别交给真正的输入层键名表（与 CBinds::GetBindSlot 同一口径）。
			const std::vector<qm_cfg_editor::SIssueEntry> vIssues = qm_cfg_editor::Validate(
				State.m_Input.GetString(), [&FindKey](const std::string_view KeyName) -> bool {
					return qm_cfg_editor::ParseKeySlot(KeyName, FindKey).Valid();
				});
			if(vIssues.empty())
			{
				State.m_Message = Localize("No problems found");
				State.m_MessageIsError = false;
			}
			else
			{
				char aBuf[192];
				str_format(aBuf, sizeof(aBuf), "%s %zu: %s",
					Localize("Line"), vIssues.front().m_Line,
					Localize(qm_cfg_editor::IssueMessage(vIssues.front().m_Issue)));
				State.m_Message = aBuf;
				State.m_MessageIsError = true;
			}
		}
		if(ui_widget::SecondaryButton(Ctx, &State.m_ReloadBtn, Localize("Reload"), ReloadRect, !CanApply, EUiButtonGeometry::CONTROL))
			LoadDocumentFromBind(State, Binds, TargetSlot);
		if(ui_widget::PrimaryButton(Ctx, &State.m_ApplyBtn, Localize("Apply to key"), ApplyRect, !CanApply))
		{
			std::vector<qm_cfg_editor::SIssueEntry> vIssues;
			const std::vector<qm_cfg_editor::SBindRequest> vRequests = qm_cfg_editor::CollectBindRequests(State.m_Input.GetString(), &vIssues);
			size_t Applied = 0;
			for(const qm_cfg_editor::SBindRequest &Request : vRequests)
			{
				// 键名走与 CBinds::GetBindSlot 同一套前缀解析，避免「Ctrl+H」被当成未知键。
				const qm_cfg_editor::SKeySlot Parsed = qm_cfg_editor::ParseKeySlot(Request.m_KeyName, FindKey);
				if(!Parsed.Valid())
					continue;
				const CBindSlot Slot(Parsed.m_Key, Parsed.m_ModifierMask);
				if(OnApplyBind)
					OnApplyBind(Slot, Request.m_Command.c_str());
				else
					Binds.Bind(Slot.m_Key, Request.m_Command.c_str(), false, Slot.m_ModifierMask);
				++Applied;
			}
			char aBuf[160];
			if(vRequests.empty())
			{
				str_format(aBuf, sizeof(aBuf), "%s", Localize("No bind lines to apply"));
				State.m_MessageIsError = true;
			}
			else
			{
				str_format(aBuf, sizeof(aBuf), "%s %zu", Localize("Applied binds"), Applied);
				State.m_MessageIsError = vIssues.empty() && Applied == vRequests.size() ? false : true;
			}
			State.m_Message = aBuf;
			State.m_CachedHash = 0;
		}
	}

	// ==== 正文：行号槽 + 多行输入 ====
	const float GutterWidth = std::min(ui_token::cfg_editor::GUTTER_MIN_WIDTH * Scale, EditorArea.w * 0.22f);
	CUIRect Gutter, TextArea;
	EditorArea.VSplitLeft(GutterWidth, &Gutter, &TextArea);
	DrawRoundedSurface(Ui(), Gutter, ui_token::cfg_editor::GUTTER_SURFACE, ui_token::color::COLOR_TRANSPARENT, 0.0f, 0.0f);

	TextArea.Margin(ui_token::cfg_editor::CODE_PADDING_Y * Scale, &TextArea);
	TextArea.VSplitLeft(ui_token::cfg_editor::CODE_PADDING_X * Scale, nullptr, &TextArea);
	TextArea.VSplitRight(ui_token::cfg_editor::CODE_PADDING_X * Scale, &TextArea, nullptr);
	CUIRect EditRect = TextArea;

	// 行号缓存：文本或行宽变了才重量。
	const uint64_t TextHash = HashText(State.m_Input.GetString());
	if(TextHash != State.m_CachedHash || std::abs(EditRect.w - State.m_CachedLineWidth) > 0.5f || std::abs(CodeSize - State.m_CachedFontSize) > 0.01f)
	{
		RebuildGutterCache(State, TextRender(), CodeSize, EditRect.w, LineSpacing);
		State.m_CachedHash = TextHash;
		State.m_CachedLineWidth = EditRect.w;
		State.m_CachedFontSize = CodeSize;
	}

	CUi::SEditBoxRenderOptions EditOptions;
	EditOptions.m_DrawBackground = false;
	EditOptions.m_ProcessInput = !ReadOnly;
	// 长文编辑时光标必须跟手：输入动效的弹簧会让光标越过真实位置，
	// 看起来像新字符插到了光标前面。只在本次绘制内关闭动效。
	const int SavedMotionLevel = g_Config.m_QmUiMotionLevel;
	g_Config.m_QmUiMotionLevel = 0;
	TextRender()->TextColor(ui_token::cfg_editor::CODE_TEXT);
	Ui()->DoEditBoxMultiLine(&State.m_Input, &EditRect, CodeSize, LineSpacing, TEXTALIGN_TL, EditOptions);
	TextRender()->TextColor(TextRender()->DefaultTextColor());
	g_Config.m_QmUiMotionLevel = SavedMotionLevel;

	// 行号槽与正文共用同一条滚动偏移：正文被输入框自身滚动带走多少，行号就抬多少。
	const float ScrollY = State.m_Input.GetScrollOffsetY();
	Ui()->ClipEnable(&Gutter);
	for(size_t Index = 0; Index < State.m_vVisualRowOfLine.size(); ++Index)
	{
		const float RowY = EditRect.y - ScrollY + static_cast<float>(State.m_vVisualRowOfLine[Index]) * RowStep;
		if(RowY + RowStep < Gutter.y || RowY > Gutter.y + Gutter.h)
			continue;
		CUIRect NumberRect{Gutter.x, RowY, Gutter.w - ui_token::cfg_editor::GUTTER_PADDING * Scale, RowStep};
		TextRender()->TextColor(ui_token::cfg_editor::GUTTER_TEXT);
		char aNumber[16];
		str_format(aNumber, sizeof(aNumber), "%zu", Index + 1);
		Ui()->DoLabel(&NumberRect, aNumber, CodeSize, TEXTALIGN_MR);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
	}
	Ui()->ClipDisable();

	// ==== 状态栏：光标行列 / 行数 / 字节 / 校验结果 ====
	{
		CUIRect StatusInner = Status;
		StatusInner.Margin(ui_token::cfg_editor::CODE_PADDING_X * Scale, &StatusInner);
		size_t CaretLine = 1;
		size_t CaretColumn = 1;
		qm_cfg_editor::CaretLineColumn(State.m_Input.GetString(), State.m_Input.GetCursorOffset(), CaretLine, CaretColumn);
		char aStatus[320];
		str_format(aStatus, sizeof(aStatus), "%s %zu, %s %zu  ·  %zu %s  ·  %zu B",
			Localize("Line"), CaretLine, Localize("Column"), CaretColumn,
			qm_cfg_editor::CountLines(State.m_Input.GetString()), Localize("Lines"),
			State.m_Input.GetLength());
		if(!State.m_Message.empty())
		{
			str_append(aStatus, "  ·  ", sizeof(aStatus));
			str_append(aStatus, State.m_Message.c_str(), sizeof(aStatus));
		}
		SLabelProperties StatusProps;
		StatusProps.m_MaxWidth = std::max(1.0f, StatusInner.w);
		StatusProps.m_EllipsisAtEnd = true;
		TextRender()->TextColor(State.m_MessageIsError ? ui_token::cfg_editor::ERROR_TEXT : ui_token::cfg_editor::STATUS_TEXT);
		Ui()->DoLabel(&StatusInner, aStatus, UiSize, TEXTALIGN_ML, StatusProps);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
	}

	Ui()->ClipDisable();
}
