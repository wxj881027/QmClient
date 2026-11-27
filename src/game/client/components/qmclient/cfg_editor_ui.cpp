#include <base/system.h>

#include <engine/console.h>
#include <engine/graphics.h>
#include <engine/input.h>
#include <engine/keys.h>
#include <engine/shared/config.h>
#include <engine/shared/localization.h>
#include <engine/storage.h>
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
#include <game/client/components/qmclient/bind_workshop.h>
#include <game/client/components/qmclient/cfg_text_editor.h>
#include <game/client/gameclient.h>
#include <game/client/lineinput.h>
#include <game/client/ui.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace
{
	// 一份 cfg 的正文上限：cfg 之间可以 exec 嵌套，单文件 64KB 足够，
	// 再大就超出「一个按键脚本」的合理范围。
	constexpr size_t CFG_EDITOR_CAPACITY = 64 * 1024 + 1;

	struct SCompletionState
	{
		bool m_Open = false;
		size_t m_WordStart = 0;
		int m_Active = 0;
		std::vector<std::string> m_vCandidates;
	};

	struct SCfgEditorState
	{
		CLineInputBuffered<CFG_EDITOR_CAPACITY> m_Editor;
		// 路径本身可编辑：左上角就是这份 cfg 在 qm_bind/ 下的文件名。
		CLineInputBuffered<192> m_FileName;
		std::string m_LoadedPath;
		uint64_t m_LoadedHash = 0;
		bool m_Initialized = false;
		bool m_Dirty = false;

		std::vector<std::string> m_vFiles;
		std::vector<CButtonContainer> m_vFileRows;
		// 右侧 exec 引用栏：正文里 exec 到的其它 cfg，就是这份脚本的嵌套关系。
		std::vector<qm_cfg_editor::SExecRef> m_vExecRefs;
		std::vector<CButtonContainer> m_vExecRows;

		CButtonContainer m_SaveButton;
		CButtonContainer m_RevertButton;
		CButtonContainer m_RunButton;
		CButtonContainer m_BindButton;
		CButtonContainer m_NewButton;

		std::string m_Message;
		bool m_MessageIsError = false;

		SCompletionState m_Completion;

		// 行号缓存：按「文本指纹 + 行宽 + 字号」失效。
		uint64_t m_CachedHash = 0;
		float m_CachedLineWidth = 0.0f;
		float m_CachedFontSize = 0.0f;
		std::vector<int> m_vVisualRowOfLine;
		// 与行号缓存同一份指纹：着色区间与校验结果一起重算。
		std::vector<STextColorSplit> m_vColorSplits;
		std::vector<qm_cfg_editor::SIssueEntry> m_vIssues;
		bool m_ExecsItself = false;

		// 补全候选的控制台命令表与键名表：进页面时抓一次。
		bool m_SourcesLoaded = false;
		std::vector<qm_bind_editor::SRegisteredCommand> m_vCommands;
		std::vector<std::string> m_vKeyNames;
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

	bool EnsureCfgFolder(IStorage *pStorage)
	{
		if(pStorage == nullptr)
			return false;
		if(pStorage->FolderExists(qm_cfg_editor::CFG_FOLDER, IStorage::TYPE_SAVE))
			return true;
		pStorage->CreateFolder(qm_cfg_editor::CFG_FOLDER, IStorage::TYPE_SAVE);
		return pStorage->FolderExists(qm_cfg_editor::CFG_FOLDER, IStorage::TYPE_SAVE);
	}

	int CollectCfgFile(const char *pName, int IsDir, int, void *pUser)
	{
		auto *pOut = static_cast<std::vector<std::string> *>(pUser);
		if(IsDir || pName == nullptr)
			return 0;
		const std::string_view Name(pName);
		if(Name.size() <= 4 || Name.compare(Name.size() - 4, 4, ".cfg") != 0)
			return 0;
		pOut->emplace_back(Name);
		return 0;
	}

	void ScanCfgFiles(SCfgEditorState &State, IStorage *pStorage)
	{
		State.m_vFiles.clear();
		if(pStorage == nullptr || !EnsureCfgFolder(pStorage))
			return;
		pStorage->ListDirectory(IStorage::TYPE_SAVE, qm_cfg_editor::CFG_FOLDER, CollectCfgFile, &State.m_vFiles);
		std::sort(State.m_vFiles.begin(), State.m_vFiles.end());
	}

	bool ReadCfgText(IStorage *pStorage, const std::string &Path, std::string &rText)
	{
		rText.clear();
		if(pStorage == nullptr || Path.empty())
			return false;
		char *pContent = pStorage->ReadFileStr(Path.c_str(), IStorage::TYPE_SAVE);
		if(pContent == nullptr)
			return false;
		rText.assign(pContent);
		free(pContent);
		return true;
	}

	void LoadCfgDocument(SCfgEditorState &State, const std::string &Path, const std::string &Text)
	{
		State.m_LoadedPath = Path;
		State.m_Editor.Set(Text.c_str());
		State.m_Editor.SetScrollOffsetY(0.0f);
		State.m_Editor.SetScrollOffsetYChange(0.0f);
		State.m_FileName.Set(Path.c_str());
		State.m_LoadedHash = HashText(State.m_Editor.GetString());
		State.m_Dirty = false;
		State.m_Message.clear();
		State.m_MessageIsError = false;
		State.m_Completion.m_Open = false;
		State.m_CachedHash = 0;
	}

	void SetMessage(SCfgEditorState &State, const char *pMessage, bool IsError)
	{
		State.m_Message = pMessage != nullptr ? pMessage : "";
		State.m_MessageIsError = IsError;
	}

	void LoadCompletionSources(SCfgEditorState &State, IConsole *pConsole, IInput *pInput)
	{
		if(State.m_SourcesLoaded || pConsole == nullptr || pInput == nullptr)
			return;
		State.m_vCommands = qm_bind_editor::RegisteredCommands(*pConsole);
		State.m_vKeyNames.clear();
		State.m_vKeyNames.emplace_back("ctrl");
		State.m_vKeyNames.emplace_back("alt");
		State.m_vKeyNames.emplace_back("shift");
		State.m_vKeyNames.emplace_back("gui");
		for(int Key = KEY_FIRST; Key < KEY_LAST; ++Key)
		{
			const char *pName = pInput->KeyName(Key);
			if(pName != nullptr && pName[0] != '\0')
				State.m_vKeyNames.emplace_back(pName);
		}
		std::sort(State.m_vKeyNames.begin(), State.m_vKeyNames.end());
		State.m_vKeyNames.erase(std::unique(State.m_vKeyNames.begin(), State.m_vKeyNames.end()), State.m_vKeyNames.end());
		State.m_SourcesLoaded = true;
	}

	// 光标所在行的第一个词：决定这一行在写 bind 键名、exec 路径，还是普通命令。
	std::string CurrentLineHead(const std::string_view Text, const size_t Cursor)
	{
		const size_t Probe = Cursor == 0 ? 0 : Cursor - 1;
		const size_t LineStart = Text.rfind('\n', Probe);
		const size_t Start = LineStart == std::string_view::npos ? 0 : LineStart + 1;
		const size_t LineEnd = Text.find('\n', Start);
		const std::string_view Line = Text.substr(Start, (LineEnd == std::string_view::npos ? Text.size() : LineEnd) - Start);
		size_t Begin = 0;
		while(Begin < Line.size() && (Line[Begin] == ' ' || Line[Begin] == '\t'))
			++Begin;
		size_t End = Begin;
		while(End < Line.size() && Line[End] != ' ' && Line[End] != '\t')
			++End;
		return std::string(Line.substr(Begin, End - Begin));
	}

	void BuildCandidates(SCfgEditorState &State, const std::string &Prefix)
	{
		State.m_Completion.m_vCandidates.clear();
		if(Prefix.empty())
			return;
		const std::string_view Text(State.m_Editor.GetString());
		const std::string Head = CurrentLineHead(Text, State.m_Editor.GetCursorOffset());
		const bool WantKey = Head == "bind" || Head == "unbind";
		const bool WantFile = Head == "exec" || Prefix.compare(0, 8, "qm_bind/") == 0;
		const size_t MaxRows = static_cast<size_t>(ui_token::cfg_editor::MAX_COMPLETION_ROWS);

		const auto Add = [&State, &Prefix, MaxRows](const std::string &Candidate) {
			if(State.m_Completion.m_vCandidates.size() >= MaxRows)
				return;
			if(!qm_cfg_editor::MatchesCompletion(Candidate, Prefix))
				return;
			if(std::find(State.m_Completion.m_vCandidates.begin(), State.m_Completion.m_vCandidates.end(), Candidate) != State.m_Completion.m_vCandidates.end())
				return;
			State.m_Completion.m_vCandidates.push_back(Candidate);
		};

		if(WantKey)
		{
			for(const std::string &Name : State.m_vKeyNames)
				Add(Name);
		}
		else if(WantFile)
		{
			for(const std::string &Name : State.m_vFiles)
				Add(std::string(qm_cfg_editor::CFG_FOLDER) + "/" + Name);
		}
		else
		{
			static const char *const s_apKeywords[] = {"bind", "unbind", "unbindall", "exec", "echo", "say", "say_team", "toggle"};
			for(const char *pKeyword : s_apKeywords)
				Add(pKeyword);
			for(const qm_bind_editor::SRegisteredCommand &Command : State.m_vCommands)
				Add(Command.m_Name);
		}
	}

	void UpdateCompletion(SCfgEditorState &State)
	{
		if(!State.m_Editor.IsActive())
		{
			State.m_Completion.m_Open = false;
			return;
		}
		const std::string_view Text(State.m_Editor.GetString());
		const size_t Cursor = State.m_Editor.GetCursorOffset();
		size_t WordStart = 0;
		const std::string Prefix = qm_cfg_editor::WordAt(Text, Cursor, WordStart);
		BuildCandidates(State, Prefix);
		State.m_Completion.m_WordStart = WordStart;
		State.m_Completion.m_Open = !State.m_Completion.m_vCandidates.empty();
		if(State.m_Completion.m_Open && State.m_Completion.m_Active >= static_cast<int>(State.m_Completion.m_vCandidates.size()))
			State.m_Completion.m_Active = 0;
	}

	void ApplyCompletionAt(SCfgEditorState &State, const size_t WordStart, const size_t Cursor, const std::string &Suggestion)
	{
		const std::string_view Text(State.m_Editor.GetString());
		const std::string Result = qm_cfg_editor::ApplyCompletion(Text, WordStart, Cursor, Suggestion);
		State.m_Editor.Set(Result.c_str());
		State.m_Editor.SetCursorOffset(WordStart + Suggestion.size());
		State.m_Completion.m_Open = false;
	}

	// 着色只用两种来源：强调色标语法骨架，正文色压暗标注释与字符串。
	// 两者都来自当前主题，编辑器不引入自己的皮肤。
	ColorRGBA SyntaxColor(const qm_cfg_editor::ESyntaxKind Kind, const ColorRGBA &Accent, const ColorRGBA &BodyText)
	{
		switch(Kind)
		{
		case qm_cfg_editor::ESyntaxKind::KEYWORD:
			return Accent;
		case qm_cfg_editor::ESyntaxKind::KEY:
			return ui_token::color::WARNING;
		case qm_cfg_editor::ESyntaxKind::PATH:
			return ui_token::color::SUCCESS;
		case qm_cfg_editor::ESyntaxKind::STRING:
			return BodyText.WithMultipliedAlpha(ui_token::cfg_editor::STRING_ALPHA);
		case qm_cfg_editor::ESyntaxKind::COMMENT:
			return BodyText.WithMultipliedAlpha(ui_token::cfg_editor::COMMENT_ALPHA);
		}
		return BodyText;
	}
} // namespace

void CMenus::RenderSettingsBindCfgEditor(CUIRect MainView, const CBindSlot &BindTarget, const std::function<void(const CBindSlot &, const char *)> *pApplyBind, const bool ReadOnly)
{
	if(MainView.w <= 4.0f || MainView.h <= 4.0f)
		return;

	SCfgEditorState &State = CfgEditorState();
	IStorage *pStorage = Storage();
	IConsole *pConsole = Console();
	IInput *pInput = Input();
	const bool RenderOnly = ReadOnly || Ui()->RenderOnly();
	const IUiContext Ctx = ui_widget::ControlContext(Ui());
	// 与工作室同一套视口缩放：同屏并排的两块 UI 不能各用一把尺子。
	const float Scale = qm_bind_studio::ResolveBindStudioMetrics(MainView.w).m_UiScale;
	const float CodeSize = ui_token::cfg_editor::FONT_CODE * Scale;
	const float UiSize = ui_token::cfg_editor::FONT_UI * Scale;
	const float LineSpacing = CodeSize * ui_token::cfg_editor::LINE_SPACING_RATIO;
	const float RowStep = CodeSize + LineSpacing;
	const float PadX = ui_token::cfg_editor::CODE_PADDING_X * Scale;
	const float Gap = ui_token::cfg_editor::TOOLBAR_GAP * Scale;
	const float RowH = ui_token::cfg_editor::FILE_ROW_HEIGHT * Scale;

	if(!State.m_Initialized)
	{
		ScanCfgFiles(State, pStorage);
		std::string Text;
		if(!State.m_vFiles.empty())
		{
			const std::string Path = std::string(qm_cfg_editor::CFG_FOLDER) + "/" + State.m_vFiles.front();
			ReadCfgText(pStorage, Path, Text);
			LoadCfgDocument(State, Path, Text);
		}
		else
		{
			LoadCfgDocument(State, std::string(qm_cfg_editor::CFG_FOLDER) + "/keys.cfg",
				"// cfg 之间可以互相 exec：一个文件就是一段可嵌套的按键脚本。\n"
				"// 例子：bind h \"exec qm_bind/hammer.cfg\"\n");
		}
		State.m_Initialized = true;
	}

	// ==== 外壳：表面、描边、强调色、文字色全部取当前界面主题 ====
	const SUiTheme &Theme = Ui()->QmControlTheme();
	const ColorRGBA Surface = ResolveConfiguredInterfaceSurface(1.0f, ui_token::panel::SURFACE_COLOR_SCALE);
	const ColorRGBA TextColor = ResolveConfiguredTextColor();
	const ColorRGBA Accent = Theme.m_Accent;
	const ColorRGBA CodeSurface = ResolveConfiguredInputSurface();
	// 正文基础色与 DoEditBoxMultiLine 内部的行为一致：取输入表面的前景色。
	const ColorRGBA CodeText = ResolveUiSurfaceForeground(CodeSurface);
	DrawRoundedSurface(Ui(), MainView, Surface, Theme.m_Border, ui_token::radius::CARD, ui_token::bind_studio::BORDER_WIDTH);
	Ui()->ClipEnable(&MainView);

	CUIRect Body = MainView;
	CUIRect Toolbar, Status, Work;
	Body.HSplitTop(ui_token::cfg_editor::TOOLBAR_HEIGHT * Scale, &Toolbar, &Body);
	Body.HSplitBottom(ui_token::cfg_editor::STATUS_HEIGHT * Scale, &Work, &Status);

	// ==== 左侧文件栏：qm_bind/*.cfg ====
	const float RailWidth = std::min(ui_token::cfg_editor::FILE_RAIL_WIDTH * Scale, MainView.w * ui_token::cfg_editor::FILE_RAIL_RATIO);
	// ==== 右侧 exec 引用栏：这份脚本嵌套了哪些 cfg ====
	// 窄窗口先撤这一栏：文件栏与正文是编辑器的底线，嵌套关系只是辅助信息。
	const float ExecRailWidthRaw = std::min(ui_token::cfg_editor::EXEC_RAIL_WIDTH * Scale, MainView.w * ui_token::cfg_editor::EXEC_RAIL_RATIO);
	const float ExecRailWidth = (Work.w - RailWidth - ExecRailWidthRaw) >= ui_token::cfg_editor::FONT_CODE * Scale * 12.0f ? ExecRailWidthRaw : 0.0f;
	CUIRect Rail, Editor, ExecRail;
	Work.VSplitLeft(RailWidth, &Rail, &Work);
	if(ExecRailWidth > 0.0f)
		Work.VSplitRight(ExecRailWidth, &Work, &ExecRail);
	else
		ExecRail = CUIRect{Work.x + Work.w, Work.y, 0.0f, Work.h};
	Editor = Work;
	{
		CUIRect RailInner = Rail;
		RailInner.Margin(PadX, &RailInner);
		CUIRect RailHeader, RailList;
		RailInner.HSplitTop(RowH, &RailHeader, &RailList);
		RailInner.HSplitTop(Gap, nullptr, &RailList);

		CUIRect RailTitle, NewBtn;
		RailHeader.VSplitRight(RowH * 1.6f, &RailTitle, &NewBtn);
		RailHeader.VSplitRight(Gap, &RailTitle, nullptr);
		TextRender()->TextColor(TextColor.WithMultipliedAlpha(0.68f));
		SLabelProperties RailProps;
		RailProps.m_MaxWidth = std::max(1.0f, RailTitle.w);
		RailProps.m_EllipsisAtEnd = true;
		Ui()->DoLabel(&RailTitle, Localize("CFG files"), UiSize, TEXTALIGN_ML, RailProps);
		TextRender()->TextColor(TextRender()->DefaultTextColor());

		if(ui_widget::SecondaryButton(Ctx, &State.m_NewButton, Localize("New"), NewBtn, RenderOnly))
		{
			// 新建：挑一个没被占用的名字，直接进入编辑态。
			std::string Name = "new.cfg";
			for(int Index = 2; Index < 100; ++Index)
			{
				if(std::find(State.m_vFiles.begin(), State.m_vFiles.end(), Name) == State.m_vFiles.end())
					break;
				Name = "new" + std::to_string(Index) + ".cfg";
			}
			LoadCfgDocument(State, std::string(qm_cfg_editor::CFG_FOLDER) + "/" + Name, "");
			State.m_Dirty = true;
		}

		Ui()->ClipEnable(&RailList);
		float RowY = RailList.y;
		while(State.m_vFileRows.size() < State.m_vFiles.size())
			State.m_vFileRows.emplace_back();
		for(size_t Index = 0; Index < State.m_vFiles.size(); ++Index)
		{
			CUIRect Row{RailList.x, RowY, RailList.w, RowH};
			if(RowY + Row.h > RailList.y + RailList.h)
				break;
			const std::string Path = std::string(qm_cfg_editor::CFG_FOLDER) + "/" + State.m_vFiles[Index];
			ui_widget::SListItemProps Props;
			Props.m_Selected = Path == State.m_LoadedPath;
			if(ui_widget::ListItem(Ctx, &State.m_vFileRows[Index], State.m_vFiles[Index].c_str(), Row, Props))
			{
				std::string Text;
				ReadCfgText(pStorage, Path, Text);
				LoadCfgDocument(State, Path, Text);
			}
			RowY += Row.h + Gap * 0.5f;
		}
		Ui()->ClipDisable();
	}

	Editor.VSplitLeft(PadX, nullptr, &Editor);

	// ==== 工具条：可编辑路径 + 保存 / 还原 / 运行 / 绑定 ====
	{
		CUIRect Inner = Toolbar;
		Inner.Margin(PadX, &Inner);
		CUIRect PathRect, SaveRect, RevertRect, RunRect, BindRect;
		const float ButtonW = ui_token::cfg_editor::TOOLBAR_BUTTON_WIDTH * Scale;
		const bool HasBindTarget = BindTarget.m_Key > 0 && BindTarget.m_Key < KEY_LAST;
		Inner.VSplitRight(ButtonW, &Inner, &SaveRect);
		Inner.VSplitRight(Gap, &Inner, nullptr);
		Inner.VSplitRight(ButtonW * 0.66f, &Inner, &RevertRect);
		Inner.VSplitRight(Gap, &Inner, nullptr);
		Inner.VSplitRight(ButtonW * 0.74f, &Inner, &RunRect);
		Inner.VSplitRight(Gap, &Inner, nullptr);
		if(HasBindTarget)
		{
			Inner.VSplitRight(ButtonW * 0.92f, &Inner, &BindRect);
			Inner.VSplitRight(Gap, &Inner, nullptr);
		}
		PathRect = Inner;

		ui_widget::STextFieldOptions PathOptions;
		PathOptions.m_FontSize = std::min(UiSize, PathRect.h * CUi::ms_FontmodHeight);
		PathOptions.m_TextAlign = TEXTALIGN_ML;
		PathOptions.m_CornerRadius = ui_token::bind_studio::RADIUS_PILL;
		PathOptions.m_pPlaceholder = "qm_bind/keys.cfg";
		ui_widget::InputField(Ctx, &State.m_FileName, PathRect, PathOptions);

		State.m_Dirty = HashText(State.m_Editor.GetString()) != State.m_LoadedHash;
		const bool CanSave = !RenderOnly && State.m_Dirty;

		if(ui_widget::SecondaryButton(Ctx, &State.m_RevertButton, Localize("Revert"), RevertRect, !CanSave, EUiButtonGeometry::CONTROL))
		{
			std::string Text;
			ReadCfgText(pStorage, State.m_LoadedPath, Text);
			LoadCfgDocument(State, State.m_LoadedPath, Text);
		}

		// 运行 = 先落盘再 exec：玩家点「运行」看到的效果必须就是他屏幕上这份脚本。
		const auto SaveNow = [&](const char *pSuccessMessage) {
			const std::string Path = qm_cfg_editor::BuildCfgPath(State.m_FileName.GetString());
			if(!qm_cfg_editor::IsOwnedCfgPath(Path))
			{
				SetMessage(State, Localize("Path must stay inside qm_bind/"), true);
				return false;
			}
			if(!EnsureCfgFolder(pStorage) || !qm_bind_workshop::SaveCfgFile(*pStorage, Path.c_str(), State.m_Editor.GetString()))
			{
				SetMessage(State, Localize("Cannot write cfg file"), true);
				return false;
			}
			State.m_LoadedPath = Path;
			State.m_FileName.Set(Path.c_str());
			State.m_LoadedHash = HashText(State.m_Editor.GetString());
			State.m_Dirty = false;
			ScanCfgFiles(State, pStorage);
			SetMessage(State, pSuccessMessage, false);
			return true;
		};

		if(ui_widget::SecondaryButton(Ctx, &State.m_RunButton, Localize("Run"), RunRect, RenderOnly, EUiButtonGeometry::CONTROL))
		{
			if(SaveNow(Localize("Executed")))
			{
				// 运行走控制台：cfg 里的 exec 嵌套因此按玩家输入的语义展开。
				const std::string Command = qm_cfg_editor::ExecCommandForPath(State.m_LoadedPath);
				if(pConsole != nullptr && !Command.empty())
					pConsole->ExecuteLine(Command.c_str());
			}
		}
		if(HasBindTarget && ui_widget::SecondaryButton(Ctx, &State.m_BindButton, Localize("Bind to key"), BindRect, RenderOnly, EUiButtonGeometry::CONTROL))
		{
			const std::string Path = qm_cfg_editor::BuildCfgPath(State.m_FileName.GetString());
			if(!qm_cfg_editor::IsOwnedCfgPath(Path))
			{
				SetMessage(State, Localize("Path must stay inside qm_bind/"), true);
			}
			else
			{
				const std::string Command = qm_cfg_editor::ExecCommandForPath(Path);
				if(pApplyBind != nullptr && *pApplyBind)
					(*pApplyBind)(BindTarget, Command.c_str());
				else
					GameClient()->m_Binds.Bind(BindTarget.m_Key, Command.c_str(), false, BindTarget.m_ModifierMask);
				SetMessage(State, Localize("Bound exec to the selected key"), false);
			}
		}
		if(ui_widget::PrimaryButton(Ctx, &State.m_SaveButton, Localize("Save"), SaveRect, !CanSave))
			SaveNow(Localize("Saved"));
	}

	// ==== 正文：行号槽 + 当前行高亮 + 语法着色 + 多行输入 ====
	CUIRect Gutter, TextArea;
	Editor.VSplitLeft(ui_token::cfg_editor::GUTTER_MIN_WIDTH * Scale, &Gutter, &TextArea);
	TextArea.VMargin(ui_token::cfg_editor::CODE_PADDING_Y * Scale, &TextArea);
	TextArea.VSplitRight(PadX, &TextArea, nullptr);
	CUIRect EditRect = TextArea;

	// 编辑区底板：比面板沉一档的同一主题表面，描边与输入框同源。
	DrawRoundedSurface(Ui(), Editor, CodeSurface, Theme.m_Border, ui_token::radius::BASE, ui_token::bind_studio::BORDER_WIDTH);
	DrawRoundedSurface(Ui(), Gutter, ResolveConfiguredControlSurface().WithMultipliedAlpha(0.55f), ColorRGBA(), ui_token::radius::BASE);

	const uint64_t TextHash = HashText(State.m_Editor.GetString());
	if(TextHash != State.m_CachedHash || std::abs(EditRect.w - State.m_CachedLineWidth) > 0.5f || std::abs(CodeSize - State.m_CachedFontSize) > 0.01f)
	{
		State.m_vVisualRowOfLine.clear();
		int Row = 0;
		size_t Start = 0;
		const char *pText = State.m_Editor.GetString();
		const size_t Length = State.m_Editor.GetLength();
		while(true)
		{
			State.m_vVisualRowOfLine.push_back(Row);
			const size_t End = std::string_view(pText, Length).find('\n', Start);
			const size_t LineLength = End == std::string_view::npos ? Length - Start : End - Start;
			int Rows = 1;
			if(LineLength > 0)
			{
				const std::string LineText(pText + Start, LineLength);
				const STextBoundingBox Box = TextRender()->TextBoundingBox(CodeSize, LineText.c_str(), -1, std::max(1.0f, EditRect.w), LineSpacing);
				Rows = std::max(1, Box.m_LineCount);
			}
			Row += Rows;
			if(End == std::string_view::npos)
				break;
			Start = End + 1;
		}

		// 语法着色：区间只覆盖有语义的词，其余字符沿用输入框的主题前景色。
		State.m_vColorSplits.clear();
		for(const qm_cfg_editor::SSyntaxSpan &Span : qm_cfg_editor::SyntaxSpans(pText))
		{
			if(Span.m_Length == 0 || Span.m_CharIndex > static_cast<size_t>(INT_MAX) || Span.m_Length > static_cast<size_t>(INT_MAX))
				continue;
			State.m_vColorSplits.emplace_back(static_cast<int>(Span.m_CharIndex), static_cast<int>(Span.m_Length),
				SyntaxColor(Span.m_Kind, Accent, CodeText));
		}

		// 校验：与「保存 / 运行」用同一条逻辑，问题直接标在行号上。
		const qm_cfg_editor::FKeyLookup Lookup = [pInput](const std::string_view KeyName) {
			return pInput != nullptr && !KeyName.empty() && pInput->FindKeyByName(std::string(KeyName).c_str()) > 0;
		};
		State.m_vIssues = qm_cfg_editor::Validate(pText, Lookup);
		State.m_ExecsItself = qm_cfg_editor::ExecsItself(pText, State.m_LoadedPath);
		State.m_vExecRefs = qm_cfg_editor::CollectExecRefs(pText);

		State.m_CachedHash = TextHash;
		State.m_CachedLineWidth = EditRect.w;
		State.m_CachedFontSize = CodeSize;
	}

	size_t CaretLine = 1;
	size_t CaretColumn = 1;
	qm_cfg_editor::CaretLineColumn(State.m_Editor.GetString(), State.m_Editor.GetCursorOffset(), CaretLine, CaretColumn);

	// 当前行高亮：长文里一眼找到输入位置。
	if(CaretLine >= 1 && CaretLine <= State.m_vVisualRowOfLine.size())
	{
		const float ScrollY = State.m_Editor.GetScrollOffsetY();
		const float LineY = EditRect.y - ScrollY + static_cast<float>(State.m_vVisualRowOfLine[CaretLine - 1]) * RowStep;
		CUIRect LineRect{Gutter.x, LineY, Editor.w, RowStep};
		DrawRoundedSurface(Ui(), LineRect, Accent.WithMultipliedAlpha(ui_token::cfg_editor::CURRENT_LINE_ALPHA), ColorRGBA(), ui_token::radius::TIGHT);
	}

	CUi::SEditBoxRenderOptions EditOptions;
	EditOptions.m_DrawBackground = false;
	EditOptions.m_ProcessInput = !RenderOnly;
	EditOptions.m_pColorSplits = State.m_vColorSplits.empty() ? nullptr : &State.m_vColorSplits;
	// 长文编辑时光标必须跟手：输入动效的弹簧会让光标越过真实位置。
	const int SavedMotionLevel = g_Config.m_QmUiMotionLevel;
	g_Config.m_QmUiMotionLevel = 0;
	TextRender()->TextColor(CodeText);
	Ui()->DoEditBoxMultiLine(&State.m_Editor, &EditRect, CodeSize, LineSpacing, TEXTALIGN_TL, EditOptions);
	TextRender()->TextColor(TextRender()->DefaultTextColor());
	g_Config.m_QmUiMotionLevel = SavedMotionLevel;

	// 行号与正文共用同一条滚动偏移；有问题的行号标红。
	{
		const float ScrollY = State.m_Editor.GetScrollOffsetY();
		Ui()->ClipEnable(&Gutter);
		for(size_t Index = 0; Index < State.m_vVisualRowOfLine.size(); ++Index)
		{
			const float NumberY = EditRect.y - ScrollY + static_cast<float>(State.m_vVisualRowOfLine[Index]) * RowStep;
			if(NumberY + RowStep < Gutter.y || NumberY > Gutter.y + Gutter.h)
				continue;
			bool HasIssue = false;
			for(const qm_cfg_editor::SIssueEntry &Issue : State.m_vIssues)
			{
				if(Issue.m_Line == Index + 1)
				{
					HasIssue = true;
					break;
				}
			}
			CUIRect NumberRect{Gutter.x, NumberY, Gutter.w - ui_token::cfg_editor::GUTTER_PADDING * Scale, RowStep};
			TextRender()->TextColor(HasIssue ? ui_token::color::DANGER : TextColor.WithMultipliedAlpha(ui_token::cfg_editor::GUTTER_ALPHA));
			char aNumber[16];
			str_format(aNumber, sizeof(aNumber), "%zu", Index + 1);
			Ui()->DoLabel(&NumberRect, aNumber, CodeSize, TEXTALIGN_MR);
			TextRender()->TextColor(TextRender()->DefaultTextColor());
		}
		Ui()->ClipDisable();
	}

	// ==== 右侧 exec 引用栏：嵌套关系一览，点一下直接跳过去 ====
	if(ExecRailWidth > 0.0f)
	{
		CUIRect RailInner = ExecRail;
		RailInner.Margin(PadX, &RailInner);
		CUIRect RailHeader, RailList;
		RailInner.HSplitTop(RowH, &RailHeader, &RailList);
		RailInner.HSplitTop(Gap, nullptr, &RailList);
		TextRender()->TextColor(TextColor.WithMultipliedAlpha(0.68f));
		SLabelProperties RailProps;
		RailProps.m_MaxWidth = std::max(1.0f, RailHeader.w);
		RailProps.m_EllipsisAtEnd = true;
		Ui()->DoLabel(&RailHeader, Localize("Execs"), UiSize, TEXTALIGN_ML, RailProps);
		TextRender()->TextColor(TextRender()->DefaultTextColor());

		Ui()->ClipEnable(&RailList);
		float RowY = RailList.y;
		while(State.m_vExecRows.size() < State.m_vExecRefs.size())
			State.m_vExecRows.emplace_back();
		if(State.m_ExecsItself)
		{
			CUIRect WarnRow{RailList.x, RowY, RailList.w, RowH};
			TextRender()->TextColor(ui_token::color::DANGER);
			SLabelProperties WarnProps;
			WarnProps.m_MaxWidth = std::max(1.0f, WarnRow.w);
			WarnProps.m_EllipsisAtEnd = true;
			Ui()->DoLabel(&WarnRow, Localize("Execs itself"), UiSize, TEXTALIGN_ML, WarnProps);
			TextRender()->TextColor(TextRender()->DefaultTextColor());
			RowY += RowH;
		}
		for(size_t Index = 0; Index < State.m_vExecRefs.size(); ++Index)
		{
			CUIRect Row{RailList.x, RowY, RailList.w, ui_token::cfg_editor::EXEC_ROW_HEIGHT * Scale};
			if(RowY + Row.h > RailList.y + RailList.h)
				break;
			// 只跳「本库 cfg 目录里真实存在」的目标：外部 cfg 不是编辑器能打开的东西。
			const std::string Target = qm_cfg_editor::BuildCfgPath(State.m_vExecRefs[Index].m_Path);
			const bool Owned = qm_cfg_editor::IsOwnedCfgPath(Target);
			ui_widget::SListItemProps Props;
			Props.m_Disabled = !Owned;
			const std::string Label = std::string("L") + std::to_string(State.m_vExecRefs[Index].m_Line) + "  " + State.m_vExecRefs[Index].m_Path;
			if(ui_widget::ListItem(Ctx, &State.m_vExecRows[Index], Label.c_str(), Row, Props) && Owned)
			{
				std::string Text;
				if(ReadCfgText(pStorage, Target, Text))
					LoadCfgDocument(State, Target, Text);
				else
					SetMessage(State, Localize("That cfg file does not exist yet"), true);
			}
			RowY += Row.h + Gap * 0.5f;
		}
		Ui()->ClipDisable();
	}

	// ==== 补全：光标所在词 → 候选浮层，Tab 接受当前项 ====
	LoadCompletionSources(State, pConsole, pInput);
	UpdateCompletion(State);
	if(State.m_Completion.m_Open && !RenderOnly)
	{
		if(pInput != nullptr && pInput->KeyPress(KEY_TAB))
		{
			ApplyCompletionAt(State, State.m_Completion.m_WordStart, State.m_Editor.GetCursorOffset(), State.m_Completion.m_vCandidates[State.m_Completion.m_Active]);
			State.m_Completion.m_Open = false;
		}
		else
		{
			const vec2 Caret = State.m_Editor.GetCaretPosition();
			const int Count = static_cast<int>(State.m_Completion.m_vCandidates.size());
			const float CompRowH = ui_token::cfg_editor::COMPLETION_ROW_HEIGHT * Scale;
			const float PanelW = std::min(ui_token::cfg_editor::COMPLETION_MAX_WIDTH * Scale, Editor.w);
			const float PanelX = std::clamp(Caret.x, Editor.x, Editor.x + Editor.w - PanelW);
			float PanelY = Caret.y + RowStep;
			if(PanelY + CompRowH * static_cast<float>(Count) > Editor.y + Editor.h)
				PanelY = std::max(Editor.y, Caret.y - CompRowH * static_cast<float>(Count));
			CUIRect Panel{PanelX, PanelY, PanelW, CompRowH * static_cast<float>(Count)};
			DrawRoundedSurface(Ui(), Panel, ResolveConfiguredDropdownSurface(), Theme.m_Border, ui_token::radius::BASE, ui_token::bind_studio::BORDER_WIDTH);
			for(int Index = 0; Index < Count; ++Index)
			{
				CUIRect Row{Panel.x, Panel.y + CompRowH * static_cast<float>(Index), Panel.w, CompRowH};
				if(Ui()->MouseInside(&Row))
					State.m_Completion.m_Active = Index;
				if(Index == State.m_Completion.m_Active)
					DrawRoundedSurface(Ui(), Row, Accent.WithMultipliedAlpha(0.22f), ColorRGBA(), ui_token::radius::TIGHT);
				CUIRect Label = Row;
				Label.VMargin(ui_token::cfg_editor::GUTTER_PADDING * Scale, &Label);
				TextRender()->TextColor(TextRender()->DefaultTextColor().WithMultipliedAlpha(Index == State.m_Completion.m_Active ? 1.0f : 0.8f));
				Ui()->DoLabel(&Label, State.m_Completion.m_vCandidates[Index].c_str(), UiSize, TEXTALIGN_ML);
				TextRender()->TextColor(TextRender()->DefaultTextColor());
			}
		}
	}

	// ==== 状态栏：行列 / 行数 / 字节 / 脏标记 / 校验结果 / 操作反馈 ====
	{
		CUIRect StatusInner = Status;
		StatusInner.Margin(PadX, &StatusInner);
		char aStatus[512];
		str_format(aStatus, sizeof(aStatus), "%s %zu, %s %zu  ·  %zu %s  ·  %zu B%s",
			Localize("Line"), CaretLine, Localize("Column"), CaretColumn,
			qm_cfg_editor::CountLines(State.m_Editor.GetString()), Localize("Lines"),
			State.m_Editor.GetLength(), State.m_Dirty ? "  ·  *" : "");
		bool IsError = State.m_MessageIsError;
		if(!State.m_Message.empty())
		{
			str_append(aStatus, "  ·  ", sizeof(aStatus));
			str_append(aStatus, State.m_Message.c_str(), sizeof(aStatus));
		}
		else if(!State.m_vIssues.empty())
		{
			// 校验问题优先于「一切正常」的空白：有错就要在视线里。
			const qm_cfg_editor::SIssueEntry &Issue = State.m_vIssues.front();
			char aIssue[256];
			str_format(aIssue, sizeof(aIssue), "  ·  %s L%zu: %s", Localize("Problem"), Issue.m_Line, Localize(qm_cfg_editor::IssueMessage(Issue.m_Issue)));
			str_append(aStatus, aIssue, sizeof(aStatus));
			if(State.m_vIssues.size() > 1)
			{
				char aMore[48];
				str_format(aMore, sizeof(aMore), " (+%zu)", State.m_vIssues.size() - 1);
				str_append(aStatus, aMore, sizeof(aStatus));
			}
			IsError = true;
		}
		else if(State.m_ExecsItself)
		{
			str_append(aStatus, "  ·  ", sizeof(aStatus));
			str_append(aStatus, Localize("This cfg execs itself and would loop forever"), sizeof(aStatus));
			IsError = true;
		}
		SLabelProperties StatusProps;
		StatusProps.m_MaxWidth = std::max(1.0f, StatusInner.w);
		StatusProps.m_EllipsisAtEnd = true;
		TextRender()->TextColor(IsError ? ui_token::color::DANGER : TextColor.WithMultipliedAlpha(0.62f));
		Ui()->DoLabel(&StatusInner, aStatus, UiSize, TEXTALIGN_ML, StatusProps);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
	}

	Ui()->ClipDisable();
}
