#include <base/os.h>
#include <base/system.h>

#include <engine/client/qm_storage_mode.h>
#include <engine/console.h>
#include <engine/graphics.h>
#include <engine/input.h>
#include <engine/keys.h>
#include <engine/shared/localization.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <game/client/QmUi/SecondaryPanel.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiInlineEdit.h>
#include <game/client/QmUi/UiNavigation.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiSurfaceText.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/binds.h>
#include <game/client/components/key_binder.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/bind_editor.h>
#include <game/client/components/qmclient/bind_studio_layout.h>
#include <game/client/components/qmclient/bind_workshop.h>
#include <game/client/components/qmclient/cfg_text_editor.h>
#include <game/client/components/qmclient/console_text.h>
#include <game/client/gameclient.h>
#include <game/client/lineinput.h>
#include <game/client/qm_icon.h>
#include <game/client/ui.h>
#include <game/client/ui_scrollregion.h>

#include <algorithm>
#include <climits>
#include <cstdlib>
#include <map>
#include <string>
#include <string_view>
#include <vector>

using namespace FontIcons;

namespace
{
	// 一份 cfg 的正文上限：cfg 之间可以 exec 嵌套，单文件 64KB 足够，
	// 再大就超出「一个按键脚本」的合理范围。
	constexpr size_t CFG_EDITOR_CAPACITY = 64 * 1024 + 1;

	struct SCompletionState
	{
		bool m_Open = false;
		bool m_Dismissed = false;
		std::string m_Prefix;
		std::string m_CommandPrefix;
		size_t m_Cursor = 0;
		size_t m_WordStart = 0;
		int m_Active = 0;
		std::vector<std::string> m_vCandidates;
	};

	struct SCfgEditorState
	{
		CLineInputBuffered<CFG_EDITOR_CAPACITY> m_Editor;
		qm_cfg_editor::CEditHistory m_History;
		struct SView
		{
			std::string m_Text;
			bool m_Bom;
			float m_Scroll;
			size_t m_Cursor, m_Start, m_End;
			qm_cfg_editor::CEditHistory m_History;
		};
		std::map<std::string, SView> m_Views;
		CLineInputBuffered<256> m_Find, m_Replace, m_Line;
		int m_Tool = 0;
		bool m_FocusTool = false;
		int m_FindDirection = 0;
		CButtonContainer m_FindButton, m_NextMatch, m_ReplaceMatch, m_ReplaceAll;
		std::vector<CButtonContainer> m_vIssueButtons;
		bool m_SaveRequested = false;
		std::vector<QmConsoleText::SRange> m_vLinks;
		std::string m_PressedLink;
		vec2 m_LinkPressPosition = {};
		// 顶部标题：双击就地改名，容器宽度跟着文字走（不是常驻输入框）。
		ui_widget::SInlineEditState m_TitleEdit;
		// 文件树里正在重命名的那一行。
		std::string m_RenamePath;
		ui_widget::SInlineEditState m_RenameEdit;
		std::string m_LoadedPath;
		std::string m_LoadedText;
		bool m_HasBom = false;
		bool m_Initialized = false;

		bool IsDirty() const
		{
			return m_LoadedText != m_Editor.GetString();
		}

		void RememberView()
		{
			if(m_LoadedPath.empty())
				return;
			m_Views.erase(m_LoadedPath);
			if(IsDirty())
				return;
			if(m_Views.size() >= 16)
				m_Views.erase(m_Views.begin());
			m_Views.emplace(m_LoadedPath, SView{m_LoadedText, m_HasBom, m_Editor.GetScrollOffsetY(),
							      m_Editor.GetCursorOffset(), m_Editor.GetSelectionStart(), m_Editor.GetSelectionEnd(), std::move(m_History)});
		}

		void RecordEdit()
		{
			if(m_LoadedPath.empty())
				return;
			m_History.Record({m_Editor.GetString(), m_Editor.GetLength()}, m_Editor.GetCursorOffset(), m_Editor.GetSelectionStart(), m_Editor.GetSelectionEnd());
		}

		void Step(bool Redo)
		{
			const auto *pRevision = m_History.Step(Redo);
			if(pRevision == nullptr)
				return;
			m_Editor.Set(pRevision->m_Text.c_str());
			m_Editor.SetCursorOffset(pRevision->m_Cursor);
			m_Editor.SetSelection(pRevision->m_Start, pRevision->m_End);
			m_Completion = {};
		}

		// 树形展开状态：根与 qm_bind 都可以收折，和 Obsidian 一样点箭头收起。
		bool m_FolderExpanded = true;

		std::vector<std::string> m_vFiles;
		std::vector<CButtonContainer> m_vFileRows;
		// 文件行的悬停动作（重命名 / 删除）：每行各一份，尺寸与行同高。
		std::vector<CButtonContainer> m_vRenameButtons;
		std::vector<CButtonContainer> m_vDeleteButtons;
		CButtonContainer m_FolderNewButton;

		// 右侧 exec 引用栏：正文里 exec 到的其它 cfg，就是这份脚本的嵌套关系。
		std::vector<qm_cfg_editor::SExecRef> m_vExecRefs;
		std::vector<CButtonContainer> m_vExecRows;
		std::vector<bool> m_vExecCanOpen;
		CScrollRegion m_ExecScroll;

		CButtonContainer m_RefreshButton;
		CButtonContainer m_SaveButton;
		CButtonContainer m_RevertButton;
		CButtonContainer m_UndoButton;
		CButtonContainer m_RedoButton;
		CButtonContainer m_BindButton;

		std::string m_Message;
		bool m_MessageIsError = false;

		SCompletionState m_Completion;

		// 行号缓存：按「文本指纹 + 行宽 + 字号」失效。
		uint64_t m_CachedHash = 0;
		float m_CachedLineWidth = 0.0f;
		float m_CachedFontSize = 0.0f;
		float m_CachedRowStep = 0.0f;
		unsigned m_CachedTextFlags = 0;
		EFontPreset m_CachedFontPreset = EFontPreset::DEFAULT_FONT;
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

	void SelectCfgText(SCfgEditorState &State, CUi *pUi, size_t Start, size_t End)
	{
		State.m_Editor.SetCursorOffset(End);
		State.m_Editor.SetSelection(Start, End);
		pUi->SetActiveItem(&State.m_Editor);
		State.m_Completion = {};
	}

	size_t CfgLineOffset(std::string_view Text, size_t Line)
	{
		size_t Offset = 0;
		for(; Line > 1; --Line)
		{
			const size_t Next = Text.find('\n', Offset);
			if(Next == std::string_view::npos)
				break;
			Offset = Next + 1;
		}
		return Offset;
	}

	void ToggleCfgComment(SCfgEditorState &State, CUi *pUi)
	{
		std::string Text = State.m_Editor.GetString();
		const size_t Start = State.m_Editor.GetSelectionStart();
		const size_t End = State.m_Editor.GetSelectionEnd();
		const size_t First = Start == 0 ? 0 : Text.rfind('\n', Start - 1) + 1;
		const size_t Last = Text.find('\n', End > Start && Text[End - 1] == '\n' ? End - 1 : End);
		const size_t Limit = std::min(Last, Text.size());
		std::vector<size_t> vStarts;
		bool Remove = true;
		for(size_t Pos = First; Pos <= Limit;)
		{
			const size_t Indent = Text.find_first_not_of(" \t", Pos);
			const size_t Next = Text.find('\n', Pos);
			if(Indent != std::string::npos && Indent < Next && Text[Indent] != '\r')
			{
				vStarts.push_back(Indent);
				Remove &= Text[Indent] == '#';
			}
			if(Next >= Limit)
				break;
			Pos = Next + 1;
		}
		if(vStarts.empty())
			return;
		size_t NewStart = Start, NewEnd = End;
		for(auto It = vStarts.rbegin(); It != vStarts.rend(); ++It)
		{
			const size_t Pos = *It;
			const size_t Count = Remove && Pos + 1 < Text.size() && Text[Pos + 1] == ' ' ? 2 : 1;
			const auto Adjust = [&](size_t &Offset) {
				if(Offset >= Pos)
					Offset = Remove ? Offset - std::min(Count, Offset - Pos) : Offset + 2;
			};
			Adjust(NewStart);
			Adjust(NewEnd);
			if(Remove)
				Text.erase(Pos, Count);
			else
				Text.insert(Pos, "# ");
		}
		if(Text.size() >= CFG_EDITOR_CAPACITY)
			return;
		State.m_Editor.Set(Text.c_str());
		SelectCfgText(State, pUi, NewStart, NewEnd);
	}

	std::vector<qm_cfg_editor::SIssueEntry> ValidateCfg(std::string_view Text, CBinds &Binds, IConsole &Console)
	{
		return qm_cfg_editor::Validate(Text, [&Binds](std::string_view KeyName) { return Binds.GetBindSlot(std::string(KeyName).c_str()).m_Key > 0; }, [&Console](const char *pCommand) { return Console.LineIsValid(pCommand); });
	}

	SCfgEditorState &CfgEditorState()
	{
		static SCfgEditorState s_State;
		return s_State;
	}

	// 「绑定到该键」二级面板：选按键 + 编辑要写入的 bind 命令。
	// Bind 不是「把 cfg 贴到某个键」这么一件事：DDNet 里 bind <key> <command> 的
	// command 可以是任意控制台命令串（含 exec 另一个 cfg），所以这里既要能改键，
	// 也要能改命令正文。
	class CBindCfgPopup : public SPopupMenuId
	{
	public:
		CMenus *m_pMenus = nullptr;
		// 按值拷贝调用方的写回回调：弹层在本帧稍后渲染，栈上的引用会失效。
		std::function<void(const CBindSlot &, const char *)> m_ApplyBind;
		CBindSlot m_Slot = EMPTY_BIND_SLOT;
		CLineInputBuffered<512> m_Command;
		CButtonContainer m_ReaderButton;
		CButtonContainer m_ReaderClearButton;
		CButtonContainer m_ConfirmButton;
		CButtonContainer m_CancelButton;
		bool m_PendingOpen = false;
	};
	CBindCfgPopup g_BindCfgPopup;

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
		if(Name.size() <= 4 || !str_endswith_nocase(pName, ".cfg"))
			return 0;
		pOut->emplace_back(Name);
		return 0;
	}

	void ScanCfgFiles(SCfgEditorState &State, IStorage *pStorage)
	{
		State.m_CachedHash = 0;
		State.m_vFiles.clear();
		if(pStorage == nullptr || !pStorage->FolderExists(qm_cfg_editor::CFG_FOLDER, IStorage::TYPE_SAVE))
			return;
		pStorage->ListDirectory(IStorage::TYPE_SAVE, qm_cfg_editor::CFG_FOLDER, CollectCfgFile, &State.m_vFiles);
		std::sort(State.m_vFiles.begin(), State.m_vFiles.end());
	}

	bool ReadCfgText(IStorage *pStorage, const std::string &Path, std::string &rText, bool &rHasBom)
	{
		if(pStorage == nullptr || Path.empty())
			return false;
		void *pContent = nullptr;
		unsigned Size = 0;
		if(pStorage->ReadFileCheckedBounded(Path.c_str(), IStorage::TYPE_SAVE, &pContent, &Size, CFG_EDITOR_CAPACITY - 1 + 3) != IStorage::EReadFileResult::SUCCESS)
			return false;
		const char *pText = static_cast<const char *>(pContent);
		const std::string_view Text(pText, Size);
		const bool HasBom = Text.starts_with("\xef\xbb\xbf");
		const std::string_view Body = Text.substr(HasBom ? 3 : 0);
		const bool Valid = Body.size() < CFG_EDITOR_CAPACITY && Body.find('\0') == std::string_view::npos &&
				   str_utf8_check(Body.data());
		if(Valid)
		{
			rText.assign(Body);
			rHasBom = HasBom;
		}
		free(pContent);
		return Valid;
	}

	std::string LeafName(const std::string_view Path)
	{
		const size_t Slash = Path.find_last_of("/\\");
		return std::string(Slash == std::string_view::npos ? Path : Path.substr(Slash + 1));
	}

	// 便携包的存档根目录跟着程序走，标签必须能区分，否则玩家会以为写进了系统目录。
	void BuildRootLabel(char *pBuf, const size_t Size)
	{
		str_format(pBuf, Size, "%s / %s",
			IsQmClientPortableBuild() ? Localize("DDNet (portable)") : Localize("DDNet"),
			qm_cfg_editor::CFG_FOLDER);
	}

	void LoadCfgDocument(SCfgEditorState &State, const std::string &Path, const std::string &Text, bool HasBom = false)
	{
		State.m_LoadedPath = Path;
		State.m_Editor.Set(Text.c_str());
		State.m_Editor.SetCursorOffset(0);
		State.m_Editor.SetSelection(0, 0);
		State.m_Editor.SetScrollOffsetY(0.0f);
		State.m_Editor.SetScrollOffsetYChange(0.0f);
		// 标题与文件树的重命名状态一起归零：换文件时不能还停在上一份的改名状态。
		State.m_RenamePath.clear();
		State.m_RenameEdit.m_Editing = false;
		State.m_TitleEdit.m_Editing = false;
		State.m_LoadedText = Text;
		State.m_HasBom = HasBom;
		State.m_History = {};
		State.m_SaveRequested = false;
		State.m_FindDirection = 0;
		State.m_Tool = 0;
		State.m_FocusTool = false;
		State.m_PressedLink.clear();
		State.RecordEdit();
		State.m_Message.clear();
		State.m_MessageIsError = false;
		State.m_Completion = {};
		State.m_ExecScroll.Reset();
		State.m_CachedHash = 0;
	}

	void SetMessage(SCfgEditorState &State, const char *pMessage, bool IsError)
	{
		State.m_Message = pMessage != nullptr ? pMessage : "";
		State.m_MessageIsError = IsError;
	}

	bool OpenCfgDocument(SCfgEditorState &State, IStorage *pStorage, const std::string &Path, bool RestoreView)
	{
		std::string Text;
		bool HasBom = false;
		if(!ReadCfgText(pStorage, Path, Text, HasBom))
		{
			SetMessage(State, Localize("Cannot read cfg file"), true);
			return false;
		}
		if(RestoreView)
			State.RememberView();
		LoadCfgDocument(State, Path, Text, HasBom);
		if(auto It = State.m_Views.find(Path); It != State.m_Views.end())
		{
			auto &View = It->second;
			if(RestoreView && View.m_Text == Text && View.m_Bom == HasBom)
			{
				State.m_Editor.SetCursorOffset(View.m_Cursor);
				State.m_Editor.SetSelection(View.m_Start, View.m_End);
				State.m_Editor.SetScrollOffsetY(View.m_Scroll);
				State.m_History = std::move(View.m_History);
			}
			State.m_Views.erase(It);
		}
		return true;
	}

	// 重命名的唯一入口：树上双击改名与顶部标题改名都走这里，规则只有一份。
	bool CommitRename(SCfgEditorState &State, IStorage *pStorage, const std::string &OldPath, const char *pNewName)
	{
		const std::string NewPath = qm_cfg_editor::BuildCfgPath(pNewName != nullptr ? pNewName : "");
		if(!qm_cfg_editor::IsOwnedCfgPath(NewPath))
		{
			SetMessage(State, Localize("Name must be a plain .cfg file name"), true);
			return false;
		}
		if(NewPath == OldPath)
			return true;
		if(pStorage->FileExists(NewPath.c_str(), IStorage::TYPE_SAVE) ||
			pStorage->FolderExists(NewPath.c_str(), IStorage::TYPE_SAVE))
		{
			SetMessage(State, Localize("A cfg with that name already exists"), true);
			return false;
		}
		const bool Active = State.m_LoadedPath == OldPath;
		if(!pStorage->MoveFileNoReplace(OldPath.c_str(), NewPath.c_str(), IStorage::TYPE_SAVE))
		{
			SetMessage(State, Localize("Cannot rename cfg file"), true);
			return false;
		}
		// 正在编辑的就是被改名的那份时，一起把文档路径换掉，避免下次保存又写回旧名。
		ScanCfgFiles(State, pStorage);
		State.m_Views.erase(NewPath);
		if(auto View = State.m_Views.extract(OldPath); !View.empty())
		{
			View.key() = NewPath;
			State.m_Views.insert(std::move(View));
		}
		if(Active)
		{
			State.m_LoadedPath = NewPath;
			State.m_CachedHash = 0;
			SetMessage(State, Localize("Renamed"), false);
		}
		return true;
	}

	bool DeleteCfgFile(SCfgEditorState &State, IStorage *pStorage, const std::string &Path)
	{
		if(pStorage == nullptr || !pStorage->RemoveFile(Path.c_str(), IStorage::TYPE_SAVE))
		{
			SetMessage(State, Localize("Cannot delete cfg file"), true);
			return false;
		}
		ScanCfgFiles(State, pStorage);
		State.m_Views.erase(Path);
		if(State.m_LoadedPath == Path)
			LoadCfgDocument(State, "", "");
		SetMessage(State, Localize("Deleted"), false);
		return true;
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

	void BuildCandidates(SCfgEditorState &State, const std::string &Prefix, const std::string &BeforeWord)
	{
		State.m_Completion.m_vCandidates.clear();
		if(Prefix.empty() || BeforeWord.starts_with('#'))
			return;
		const size_t End = BeforeWord.find_last_not_of(" \t\"");
		const std::string Head = End == std::string::npos ? "" : BeforeWord.substr(0, End + 1);
		const bool WantKey = str_comp_nocase(Head.c_str(), "bind") == 0 || str_comp_nocase(Head.c_str(), "unbind") == 0;
		const bool WantFile = str_comp_nocase(Head.c_str(), "exec") == 0 || Prefix.starts_with("qm_bind/");
		const size_t MaxRows = static_cast<size_t>(ui_token::cfg_editor::MAX_COMPLETION_ROWS);

		const auto Add = [&State, &Prefix, MaxRows](const std::string &Candidate) {
			if(State.m_Completion.m_vCandidates.size() >= MaxRows)
				return;
			if(Candidate == Prefix || !qm_cfg_editor::MatchesCompletion(Candidate, Prefix))
				return;
			if(std::find(State.m_Completion.m_vCandidates.begin(), State.m_Completion.m_vCandidates.end(), Candidate) != State.m_Completion.m_vCandidates.end())
				return;
			State.m_Completion.m_vCandidates.push_back(Candidate);
		};

		if(WantKey)
		{
			const std::string Modifiers = Prefix.substr(0, Prefix.find_last_of('+') + 1);
			for(const std::string &Name : State.m_vKeyNames)
				Add(Modifiers + Name);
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
		const size_t LineStart = WordStart == 0 ? 0 : Text.rfind('\n', WordStart - 1) + 1;
		std::string_view BeforeWord = Text.substr(LineStart, WordStart - LineStart);
		BeforeWord.remove_prefix(std::min(BeforeWord.find_first_not_of(" \t"), BeforeWord.size()));
		if(State.m_Completion.m_Prefix == Prefix && State.m_Completion.m_Cursor == Cursor &&
			State.m_Completion.m_WordStart == WordStart && State.m_Completion.m_CommandPrefix == BeforeWord)
		{
			State.m_Completion.m_Open = !State.m_Completion.m_Dismissed && !State.m_Completion.m_vCandidates.empty();
			return;
		}
		State.m_Completion.m_Prefix = Prefix;
		State.m_Completion.m_CommandPrefix = BeforeWord;
		State.m_Completion.m_Cursor = Cursor;
		State.m_Completion.m_Dismissed = false;
		State.m_Completion.m_Active = 0;
		BuildCandidates(State, Prefix, State.m_Completion.m_CommandPrefix);
		State.m_Completion.m_WordStart = WordStart;
		State.m_Completion.m_Open = !State.m_Completion.m_vCandidates.empty();
	}

	void ApplyCompletionAt(SCfgEditorState &State, const size_t WordStart, const size_t Cursor, const std::string &Suggestion)
	{
		const std::string_view Text(State.m_Editor.GetString());
		const std::string Result = qm_cfg_editor::ApplyCompletion(Text, WordStart, Cursor, Suggestion);
		if(Result.size() >= CFG_EDITOR_CAPACITY)
			return;
		State.m_Editor.Set(Result.c_str());
		State.m_Editor.SetCursorOffset(WordStart + Suggestion.size());
		State.m_Completion.m_Cursor = State.m_Editor.GetCursorOffset();
		State.m_Completion.m_Prefix = Suggestion;
		State.m_Completion.m_Dismissed = true;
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

	void OpenBindPopup(CMenus *pMenus, const CBindSlot &Slot, const std::function<void(const CBindSlot &, const char *)> *pApplyBind, const std::string &DefaultCommand)
	{
		g_BindCfgPopup.m_pMenus = pMenus;
		g_BindCfgPopup.m_ApplyBind = pApplyBind != nullptr ? *pApplyBind : std::function<void(const CBindSlot &, const char *)>();
		g_BindCfgPopup.m_Slot = Slot;
		g_BindCfgPopup.m_Command.Set(DefaultCommand.c_str());
		g_BindCfgPopup.m_PendingOpen = true;
	}
} // namespace

bool CMenus::HandleCfgEditorInput(const IInput::CEvent &Event)
{
	if(!(Event.m_Flags & IInput::FLAG_PRESS) || Input()->HasComposition() ||
		Ui()->IsPopupOpen() || m_Popup != POPUP_NONE)
		return false;
	const int Key = Event.m_Key;
	SCfgEditorState &State = CfgEditorState();
	const bool ToolActive = State.m_Find.IsActive() || State.m_Replace.IsActive() || State.m_Line.IsActive();
	if((!State.m_Editor.IsActive() && !ToolActive) || State.m_LoadedPath.empty())
		return false;
	if(State.m_Tool && Key == KEY_ESCAPE)
	{
		State.m_Tool = 0;
		SelectCfgText(State, Ui(), State.m_Editor.GetSelectionStart(), State.m_Editor.GetSelectionEnd());
		return true;
	}
	if(Key == KEY_F3)
	{
		State.m_FindDirection = Input()->ShiftIsPressed() ? -1 : 1;
		return true;
	}
	State.RecordEdit();
	if(Input()->ModifierIsPressed() && !Input()->AltIsPressed())
	{
		if(Key == KEY_F || Key == KEY_H || Key == KEY_G)
		{
			State.m_Tool = Key == KEY_F ? 1 : Key == KEY_H ? 2 :
									 3;
			State.m_FocusTool = true;
			State.m_Completion.m_Open = false;
			return true;
		}
		if(Key == KEY_SLASH && !ToolActive)
		{
			ToggleCfgComment(State, Ui());
			return true;
		}
		if(!ToolActive && (Key == KEY_Z || Key == KEY_Y))
		{
			State.Step(Key == KEY_Y || Input()->ShiftIsPressed());
			return true;
		}
		if(Key == KEY_S && !Input()->ShiftIsPressed())
		{
			State.m_SaveRequested = true;
			return true;
		}
	}
	if(ToolActive)
		return false;
	if(Key != KEY_UP && Key != KEY_DOWN && Key != KEY_ESCAPE &&
		Key != KEY_RETURN && Key != KEY_KP_ENTER && Key != KEY_TAB)
		return false;
	if(State.m_Editor.HasSelection() ||
		(Key == KEY_TAB && Input()->AltIsPressed()))
		return false;
	UpdateCompletion(State);
	SCompletionState &Completion = State.m_Completion;
	if(!Completion.m_Open)
		return false;
	const int Count = static_cast<int>(Completion.m_vCandidates.size());
	if(Key == KEY_ESCAPE)
	{
		Completion.m_Open = false;
		Completion.m_Dismissed = true;
	}
	else if(Key == KEY_UP || Key == KEY_DOWN)
	{
		Completion.m_Active = (Completion.m_Active + (Key == KEY_UP ? Count - 1 : 1)) % Count;
	}
	else
	{
		ApplyCompletionAt(State, Completion.m_WordStart, State.m_Editor.GetCursorOffset(), Completion.m_vCandidates[Completion.m_Active]);
	}
	return true;
}

void CMenus::RenderSettingsBindCfgEditor(CUIRect MainView, const CBindSlot &BindTarget, const std::function<void(const CBindSlot &, const char *)> *pApplyBind, const bool ReadOnly, const bool BlurBackdrop)
{
	if(MainView.w <= 4.0f || MainView.h <= 4.0f)
		return;

	SCfgEditorState &State = CfgEditorState();
	IStorage *pStorage = Storage();
	IConsole *pConsole = Console();
	IInput *pInput = Input();
	const bool RenderOnly = ReadOnly || Ui()->RenderOnly();
	const IUiContext Ctx = ui_widget::ControlContext(Ui());
	// 工具条、按钮与行高与设置页同源：同一屏里不能出现两套控件尺度。
	const SSettingsContentMetrics Metrics = ResolveSettingsContentMetrics(MainView.w);
	const float Scale = Metrics.m_UiScale;
	const float RowH = Metrics.m_LineHeight;
	const float CodeSize = ui_token::cfg_editor::FONT_CODE * Scale;
	const float UiSize = ui_token::cfg_editor::FONT_UI * Scale;
	const float LineSpacing = CodeSize * ui_token::cfg_editor::LINE_SPACING_RATIO;
	const float PadX = ui_token::cfg_editor::CODE_PADDING_X * Scale;
	const float Gap = ui_token::cfg_editor::TOOLBAR_GAP * Scale;

	if(!State.m_Initialized && !RenderOnly)
	{
		ScanCfgFiles(State, pStorage);
		State.m_Editor.SetAnimateCaretPosition(false);
		State.m_Initialized = true;
	}
	if(!RenderOnly)
		State.RecordEdit();
	if(!RenderOnly && State.m_LoadedPath.empty())
		Ui()->ReleaseActiveTextInput(&State.m_Editor);

	enum class EDocumentAction
	{
		OPEN,
		CREATE,
		REVERT,
	};
	static CUi::SConfirmPopupContext s_DiscardConfirm;
	static EDocumentAction s_PendingAction = EDocumentAction::OPEN;
	static std::string s_PendingPath;
	const auto ChangeDocument = [&](EDocumentAction Action, const std::string &Path) {
		if(Action == EDocumentAction::CREATE)
		{
			std::string Name = "new.cfg";
			std::string NewPath = qm_cfg_editor::BuildCfgPath(Name);
			for(size_t Index = 2; pStorage->FileExists(NewPath.c_str(), IStorage::TYPE_SAVE) ||
					      pStorage->FolderExists(NewPath.c_str(), IStorage::TYPE_SAVE);
				++Index)
			{
				Name = "new" + std::to_string(Index) + ".cfg";
				NewPath = qm_cfg_editor::BuildCfgPath(Name);
			}
			if(!EnsureCfgFolder(pStorage) || !qm_bind_workshop::SaveCfgFile(*pStorage, NewPath.c_str(), "", nullptr, 0, false))
			{
				SetMessage(State, Localize("Cannot write cfg file"), true);
				return;
			}
			State.RememberView();
			LoadCfgDocument(State, NewPath, "");
			ScanCfgFiles(State, pStorage);
			State.m_FolderExpanded = true;
		}
		else
		{
			OpenCfgDocument(State, pStorage, Path, Action == EDocumentAction::OPEN);
		}
	};
	const auto RequestDocument = [&](EDocumentAction Action, const std::string &Path = std::string()) {
		if(RenderOnly || (Action == EDocumentAction::OPEN && Path == State.m_LoadedPath))
			return;
		if(!State.IsDirty())
		{
			ChangeDocument(Action, Path);
			return;
		}
		s_PendingAction = Action;
		s_PendingPath = Path;
		s_DiscardConfirm.Reset();
		s_DiscardConfirm.DefaultButtons();
		s_DiscardConfirm.m_Tone = CUi::SConfirmPopupContext::ETone::DANGER;
		str_copy(s_DiscardConfirm.m_aTitle, Localize("Unsaved changes"));
		str_copy(s_DiscardConfirm.m_aMessage, LeafName(State.m_LoadedPath).c_str());
		str_copy(s_DiscardConfirm.m_aPositiveButtonLabel, Localize("Discard changes"));
		Ui()->ShowPopupConfirm(Ui()->MouseX(), Ui()->MouseY(), &s_DiscardConfirm);
	};
	if(!RenderOnly && s_DiscardConfirm.m_Result != CUi::SConfirmPopupContext::UNSET)
	{
		if(s_DiscardConfirm.m_Result == CUi::SConfirmPopupContext::CONFIRMED)
			ChangeDocument(s_PendingAction, s_PendingPath);
		s_DiscardConfirm.Reset();
		s_PendingPath.clear();
	}

	// ==== 外壳：二级面板主题 + 背景模糊，压在主题地图上 ====
	// 设置页与二级菜单用的就是这一套（弹层底色 + 卡片描边 + 高斯模糊），
	// 不再用 HUD 那一档 0.16 表面系数把整页压成黑块。
	const SUiTheme Theme = ResolveConfiguredSecondaryPanelTheme();
	const ColorRGBA TextColor = ResolveConfiguredTextColor();
	const ColorRGBA Accent = Ui()->QmControlTheme().m_Accent;
	const ColorRGBA CodeSurface = ResolveConfiguredInputSurface();
	// 正文基础色与 DoEditBoxMultiLine 内部的行为一致：取输入表面的前景色。
	const ColorRGBA CodeText = ResolveUiSurfaceForeground(CodeSurface);
	if(BlurBackdrop)
		Ui()->RenderGaussianBlur(MainView, 1.0f, IGraphics::CORNER_ALL, ui_token::radius::CARD);
	DrawRoundedSurface(Ui(), MainView, Theme.m_Surface, Theme.m_Border, ui_token::radius::CARD, ui_token::bind_studio::BORDER_WIDTH);
	Ui()->ClipEnable(&MainView);

	// ==== 内边距 ====
	// 内容不能贴着面板边缘：上一版正文直接铺到圆角上，顶边看起来没有留白。
	// 内边距取面板级令牌（不是正文的 CODE_PADDING_X），工具条、三栏与状态栏
	// 都从这一圈之内起排，四条边才是同一个留白。
	const float PanelPad = ui_token::cfg_editor::PANEL_PADDING * Scale;
	CUIRect Body = MainView;
	Body.Margin(PanelPad, &Body);
	CUIRect Toolbar, Status, Work;
	Body.HSplitTop(RowH, &Toolbar, &Body);
	Body.HSplitTop(Gap, nullptr, &Body);
	Body.HSplitBottom(ui_token::cfg_editor::STATUS_HEIGHT * Scale, &Work, &Status);
	Work.HSplitBottom(Gap, &Work, nullptr);

	// 树形行的 id 与工具提示 id 必须跨帧稳定：栈上地址每帧都变会让 hover 闪烁。
	static const char s_RootTreeRow = 0;
	static const char s_FolderTreeRow = 0;
	static const char s_FolderChevron = 0;
	static const char s_RootPathTooltipId = 0;
	static CUi::SConfirmPopupContext s_DeleteConfirm;
	static std::string s_DeletePath;
	static std::optional<std::string> s_RenameName;
	const auto RequestFileChange = [&](const std::string &Path, const char *pNewName) {
		if(pNewName)
		{
			const std::string NewPath = qm_cfg_editor::BuildCfgPath(pNewName);
			if(NewPath.empty() || NewPath == Path)
			{
				CommitRename(State, pStorage, Path, pNewName);
				return;
			}
		}
		std::string References;
		size_t Omitted = 0;
		const auto RefersToPath = [&](std::string_view Text) {
			auto vRefs = qm_cfg_editor::CollectExecRefs(Text);
			return std::any_of(vRefs.begin(), vRefs.end(), [&](auto &Ref) {
#if defined(CONF_FAMILY_WINDOWS)
				std::replace(Ref.m_Path.begin(), Ref.m_Path.end(), '\\', '/');
				return str_comp_nocase(Ref.m_Path.c_str(), Path.c_str()) == 0;
#else
				return Ref.m_Path == Path;
#endif
			});
		};
		const auto AddReference = [&](const char *pName) {
			if(References.size() + str_length(pName) >= 640)
			{
				++Omitted;
				return;
			}
			References += "\n";
			References += pName;
		};
		auto &Binds = GameClient()->m_Binds;
		for(int Modifier = 0; Modifier < KeyModifier::COMBINATION_COUNT; ++Modifier)
			for(int Key = KEY_FIRST + 1; Key < KEY_LAST; ++Key)
				if(const char *pBind = Binds.Get(Key, Modifier); *pBind && RefersToPath(pBind))
				{
					char aKey[64];
					Binds.GetKeyBindName(Key, Modifier, aKey, sizeof(aKey));
					AddReference(aKey);
				}
		std::vector<std::string> vFiles;
		pStorage->ListDirectory(IStorage::TYPE_SAVE, qm_cfg_editor::CFG_FOLDER, CollectCfgFile, &vFiles);
		std::sort(vFiles.begin(), vFiles.end());
		for(const auto &Name : vFiles)
		{
			const std::string Source = std::string(qm_cfg_editor::CFG_FOLDER) + "/" + Name;
			std::string Text;
			bool Bom = false;
			if(Source != Path && ReadCfgText(pStorage, Source, Text, Bom) && RefersToPath(Text))
				AddReference(Name.c_str());
		}
		if(pNewName && References.empty() && Omitted == 0)
		{
			CommitRename(State, pStorage, Path, pNewName);
			return;
		}
		s_DeletePath = Path;
		s_RenameName = pNewName ? std::optional<std::string>(pNewName) : std::nullopt;
		s_DeleteConfirm.Reset();
		s_DeleteConfirm.DefaultButtons();
		s_DeleteConfirm.m_Tone = CUi::SConfirmPopupContext::ETone::DANGER;
		str_copy(s_DeleteConfirm.m_aTitle, pNewName ? Localize("Rename") : Localize("Delete cfg"));
		char aMessage[256];
		if(pNewName)
			str_format(aMessage, sizeof(aMessage), "%s → %s", LeafName(Path).c_str(), pNewName);
		else
			str_format(aMessage, sizeof(aMessage), Localize("Delete %s? This cannot be undone."), LeafName(Path).c_str());
		std::string Message = aMessage;
		if(!References.empty() || Omitted)
		{
			Message += "\n";
			Message += Localize("These references will stop working:");
			Message += References;
			if(Omitted)
				Message += "\n(+" + std::to_string(Omitted) + ")";
		}
		str_copy(s_DeleteConfirm.m_aMessage, Message.c_str());
		Ui()->ShowPopupConfirm(Ui()->MouseX(), Ui()->MouseY(), &s_DeleteConfirm);
	};

	// ==== 左侧文件树：DDNet → qm_bind → *.cfg ====
	const float RailWidth = std::min(ui_token::cfg_editor::FILE_RAIL_WIDTH * Scale, MainView.w * ui_token::cfg_editor::FILE_RAIL_RATIO);
	// ==== 右侧 exec 引用栏：这份脚本嵌套了哪些 cfg ====
	// 窄窗口先撤这一栏：文件栏与正文是编辑器的底线，嵌套关系只是辅助信息。
	const float ExecRailWidthRaw = std::min(ui_token::cfg_editor::EXEC_RAIL_WIDTH * Scale, MainView.w * ui_token::cfg_editor::EXEC_RAIL_RATIO);
	const float ExecRailWidth = (Work.w - RailWidth - ExecRailWidthRaw) >= CodeSize * 12.0f ? ExecRailWidthRaw : 0.0f;
	CUIRect Rail, Editor, ExecRail;
	Work.VSplitLeft(RailWidth, &Rail, &Work);
	Work.VSplitLeft(Gap, nullptr, &Work);
	if(ExecRailWidth > 0.0f)
		Work.VSplitRight(ExecRailWidth, &Work, &ExecRail);
	else
		ExecRail = CUIRect{Work.x + Work.w, Work.y, 0.0f, Work.h};
	Editor = Work;

	// 面板标题「EXPLORER」与树本体的排版在 VS Code 里是两行：标题一行、
	// 根目录一行。这里把标题单独拎出来，根目录才不会被误读成「可折叠的标题」。
	{
		CUIRect RailInner = Rail;
		RailInner.Margin(Gap * 0.5f, &RailInner);
		CUIRect HeaderRow, RailBody;
		RailInner.HSplitTop(RowH, &HeaderRow, &RailBody);
		RailBody.HSplitTop(Gap * 0.5f, nullptr, &RailBody);

		{
			// 标题行：左侧「EXPLORER」，右侧两个动作（新建文件 / 刷新）。
			CUIRect NewBtn, RefreshBtn, TitleRect = HeaderRow;
			HeaderRow.VSplitRight(RowH, &TitleRect, &RefreshBtn);
			TitleRect.VSplitRight(RowH, &TitleRect, &NewBtn);
			if(ui_widget::DoIconButton(Ctx, &State.m_FolderNewButton, EQmIcon::PLUS, FONT_ICON_PLUS, 0, NewBtn, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL,
				   !RenderOnly, std::nullopt, true, nullptr, nullptr, -1.0f, std::nullopt))
				RequestDocument(EDocumentAction::CREATE);
			GameClient()->m_Tooltips.DoToolTip(&State.m_FolderNewButton, &NewBtn, Localize("New cfg"));
			if(ui_widget::DoIconButton(Ctx, &State.m_RefreshButton, EQmIcon::ARROW_ROTATE_RIGHT, FONT_ICON_ARROW_ROTATE_RIGHT, 0, RefreshBtn, BUTTONFLAG_LEFT,
				   IGraphics::CORNER_ALL, !RenderOnly, std::nullopt, true, nullptr, nullptr, -1.0f, std::nullopt) &&
				!RenderOnly)
				ScanCfgFiles(State, pStorage);
			GameClient()->m_Tooltips.DoToolTip(&State.m_RefreshButton, &RefreshBtn, Localize("Refresh file list"));
			SLabelProperties TitleProps;
			TitleProps.m_MaxWidth = std::max(1.0f, TitleRect.w);
			TitleProps.m_EllipsisAtEnd = true;
			TextRender()->TextColor(TextColor.WithMultipliedAlpha(0.62f));
			Ui()->DoLabel(&TitleRect, Localize("EXPLORER"), Metrics.m_SmallSize, TEXTALIGN_ML, TitleProps);
			TextRender()->TextColor(TextRender()->DefaultTextColor());
		}

		static CScrollRegion s_TreeScroll;
		CScrollRegionParams ScrollParams = QmScrollRegionParamsForSize(EQmScrollSize::SMALL, Scale);
		ScrollParams.m_ScrollbarThickness = ui_token::list::SCROLLBAR_WIDTH;
		ScrollParams.m_ScrollbarMargin = ui_token::list::SCROLLBAR_MARGIN;
		ScrollParams.m_ScrollbarOverlay = true;
		ScrollParams.m_ScrollbarRevealSec = ui_token::list::SCROLLBAR_FADE.m_DurationSec;
		ScrollParams.m_ScrollbarSlide = ui_token::list::SCROLLBAR_SLIDE;
		ScrollParams.m_ScrollbarTrackInset = ui_token::radius::BASE;
		ScrollParams.m_WheelOwnerPriority = EUiWheelOwnerPriority::PAGE;
		vec2 ScrollOffset;
		s_TreeScroll.Begin(&RailBody, &ScrollOffset, &ScrollParams);

		CUIRect RailList = RailBody;
		RailList.y += ScrollOffset.y;
		RailList.w = std::max(1.0f, RailList.w - ui_token::list::OverlayRailReserve());

		float RowY = RailList.y;
		const auto PlaceRow = [&](CUIRect *pRow) {
			*pRow = CUIRect{RailList.x, RowY, RailList.w, RowH};
			RowY += RowH;
			s_TreeScroll.AddRect(*pRow);
			return *pRow;
		};
		const float ChevronW = ui_token::cfg_editor::TREE_CHEVRON_WIDTH * Scale;

		char aRootFull[IO_MAX_PATH_LENGTH];
		pStorage->GetCompletePath(IStorage::TYPE_SAVE, qm_cfg_editor::CFG_FOLDER, aRootFull, sizeof(aRootFull));
		char aRootName[96];
		str_format(aRootName, sizeof(aRootName), "%s", IsQmClientPortableBuild() ? Localize("DDNet (portable)") : Localize("DDNet"));

		// ---- 根目录：DDNet（整行不可改名，仅用于说明文件真实落点）----
		// 这一行没有展开箭头：它下面只有一个 qm_bind，点了没有第二个去处
		// （实机反馈「DDNet 左边的展开折叠图标是干啥的」）。图标本身仍然占
		// 第 0 层的位置，下面的层级才有缩进参照。
		{
			CUIRect RootRow;
			PlaceRow(&RootRow);
			ui_widget::SListItemProps RootProps;
			RootProps.m_pLeadingIcon = FONT_ICON_FOLDER;
			// 根目录不可点：ListItem 只为它画行胶囊与图标排版，点击不改变任何东西。
			ui_widget::ListItem(Ctx, &s_RootTreeRow, aRootName, RootRow, RootProps);
			GameClient()->m_Tooltips.DoToolTip(&s_RootPathTooltipId, &RootRow, aRootFull);
		}

		// ---- qm_bind：唯一可折叠的目录（箭头 + 文件夹图标 + 名字 + 新建）----
		{
			CUIRect FolderRow;
			PlaceRow(&FolderRow);
			// 第 1 层：箭头占掉一层缩进，图标与名字自然右移一格。
			CUIRect Chevron;
			FolderRow.VSplitLeft(ChevronW, &Chevron, &FolderRow);
			if(ui_widget::DoIconButton(Ctx, &s_FolderChevron, State.m_FolderExpanded ? EQmIcon::CHEVRON_DOWN : EQmIcon::CHEVRON_RIGHT,
				   State.m_FolderExpanded ? FONT_ICON_CHEVRON_DOWN : FONT_ICON_CHEVRON_RIGHT, 0, Chevron, BUTTONFLAG_LEFT,
				   IGraphics::CORNER_ALL, !RenderOnly, std::nullopt, true, nullptr, nullptr, -1.0f, std::nullopt))
				State.m_FolderExpanded = !State.m_FolderExpanded;
			ui_widget::SListItemProps FolderProps;
			FolderProps.m_pLeadingIcon = State.m_FolderExpanded ? FONT_ICON_FOLDER_OPEN : FONT_ICON_FOLDER;
			if(ui_widget::ListItem(Ctx, &s_FolderTreeRow, qm_cfg_editor::CFG_FOLDER, FolderRow, FolderProps) && !RenderOnly)
				State.m_FolderExpanded = !State.m_FolderExpanded;
		}

		// ---- 文件行：缩进两层（根 + qm_bind），名字左对齐成一条竖线 ----
		if(State.m_FolderExpanded)
		{
			while(State.m_vFileRows.size() < State.m_vFiles.size())
			{
				State.m_vFileRows.emplace_back();
				State.m_vRenameButtons.emplace_back();
				State.m_vDeleteButtons.emplace_back();
			}
			for(size_t Index = 0; Index < State.m_vFiles.size(); ++Index)
			{
				const std::string Path = std::string(qm_cfg_editor::CFG_FOLDER) + "/" + State.m_vFiles[Index];
				CUIRect Row;
				PlaceRow(&Row);
				const bool Selected = Path == State.m_LoadedPath;
				const bool Renaming = State.m_RenamePath == Path;

				CUIRect Indent, RowBody = Row;
				// 选中行左缘的强调条：它就是「当前正在编辑的是哪一个」的答案。
				// ListItem 的选中底是整行淡色，缩进之后左缘已经没有别的视觉锚点。
				if(Selected)
				{
					CUIRect Bar{Row.x, Row.y + Row.h * 0.22f, ui_token::cfg_editor::TREE_ACTIVE_BAR * Scale, Row.h * 0.56f};
					DrawRoundedSurface(Ui(), Bar, Accent, ColorRGBA(), Bar.w * 0.5f);
				}
				CUIRect RenameRect, DeleteRect;
				// 缩进：与 qm_bind 的箭头列等宽，名字才和父目录图标后的文字对齐。
				// 缩进两层：根目录一层、qm_bind 再一层，文件图标才落在这条竖线上。
				RowBody.VSplitLeft(ChevronW, &Indent, &RowBody);
				RowBody.VSplitLeft(ChevronW, &Indent, &RowBody);
				const bool RowHovered = !RenderOnly && Ui()->MouseInside(&Row);
				// 动作列只在真的会画按钮时才让位。无条件预留两格会把文件名压成
				// 「...」，窄栏里连自己正在编辑哪个文件都看不出来。
				const bool ShowActions = RowHovered || Selected;
				if(ShowActions)
				{
					RowBody.VSplitRight(RowH, &RowBody, &DeleteRect);
					RowBody.VSplitRight(RowH, &RowBody, &RenameRect);
				}
				else
				{
					DeleteRect = CUIRect{RowBody.x + RowBody.w, RowBody.y, 0.0f, RowBody.h};
					RenameRect = DeleteRect;
				}

				if(Renaming)
				{
					ui_widget::SInlineEditOptions RenameOptions;
					RenameOptions.m_FontSize = UiSize;
					RenameOptions.m_MinWidth = std::max(RowH * 3.0f, RowBody.w * 0.5f);
					RenameOptions.m_HitOnlyText = false;
					const ui_widget::EInlineEditResult RenameResult = ui_widget::InlineEditableLabel(Ctx, &State.m_RenameEdit, State.m_vFiles[Index].c_str(), RowBody, RenameOptions);
					if(RenameResult == ui_widget::EInlineEditResult::COMMITTED)
					{
						RequestFileChange(Path, State.m_RenameEdit.m_Input.GetString());
						State.m_RenamePath.clear();
					}
					else if(RenameResult == ui_widget::EInlineEditResult::CANCELED)
					{
						State.m_RenamePath.clear();
					}
				}
				else
				{
					ui_widget::SListItemProps Props;
					Props.m_Selected = Selected;
					Props.m_pLeadingIcon = FONT_ICON_FILE;
					// 行尾不再写「editing」：左缘的强调条 + 高亮底已经指出当前文件，
					// 再占一格文字只会把文件名挤成省略号。
					if(ui_widget::ListItem(Ctx, &State.m_vFileRows[Index], State.m_vFiles[Index].c_str(), RowBody, Props) && !RenderOnly)
					{
						RequestDocument(EDocumentAction::OPEN, Path);
					}
					// 双击行名改名：和 VSCode 的「慢双击重命名」同一套手感。
					if(!RenderOnly && RowHovered && Ui()->MouseButtonClicked(0) && Ui()->DoDoubleClickLogic(&State.m_vFileRows[Index]))
					{
						State.m_RenamePath = Path;
						ui_widget::BeginInlineEdit(&State.m_RenameEdit, State.m_vFiles[Index].c_str());
					}
					if(ShowActions)
					{
						if(ui_widget::DoIconButton(Ctx, &State.m_vRenameButtons[Index], EQmIcon::PENCIL, FONT_ICON_PENCIL, 0, RenameRect, BUTTONFLAG_LEFT,
							   IGraphics::CORNER_ALL, !RenderOnly, std::nullopt, true, nullptr, nullptr, -1.0f, std::nullopt) &&
							!RenderOnly)
						{
							State.m_RenamePath = Path;
							ui_widget::BeginInlineEdit(&State.m_RenameEdit, State.m_vFiles[Index].c_str());
						}
						if(ui_widget::DoIconButton(Ctx, &State.m_vDeleteButtons[Index], EQmIcon::TRASH, FONT_ICON_TRASH, 0, DeleteRect, BUTTONFLAG_LEFT,
							   IGraphics::CORNER_ALL, !RenderOnly, std::nullopt, true, nullptr, nullptr, -1.0f, std::nullopt) &&
							!RenderOnly)
						{
							RequestFileChange(Path, nullptr);
						}
					}
					if(RowHovered)
					{
						GameClient()->m_Tooltips.DoToolTip(&State.m_vRenameButtons[Index], &RenameRect, Localize("Rename"));
						GameClient()->m_Tooltips.DoToolTip(&State.m_vDeleteButtons[Index], &DeleteRect, Localize("Delete"));
					}
				}
			}
			if(State.m_vFiles.empty())
			{
				CUIRect EmptyRow;
				PlaceRow(&EmptyRow);
				EmptyRow.VSplitLeft(ChevronW * 2.0f, nullptr, &EmptyRow);
				SLabelProperties EmptyProps;
				EmptyProps.m_MaxWidth = std::max(1.0f, EmptyRow.w);
				EmptyProps.m_EllipsisAtEnd = true;
				TextRender()->TextColor(TextColor.WithMultipliedAlpha(0.55f));
				Ui()->DoLabel(&EmptyRow, Localize("No cfg files yet"), Metrics.m_SmallSize, TEXTALIGN_ML, EmptyProps);
				TextRender()->TextColor(TextRender()->DefaultTextColor());
			}
		}
		s_TreeScroll.End();
	}

	// 删除确认结果：确认后按精确路径删，取消就什么也不做。
	if(!RenderOnly && s_DeleteConfirm.m_Result == CUi::SConfirmPopupContext::CONFIRMED)
	{
		s_DeleteConfirm.Reset();
		if(!s_DeletePath.empty())
		{
			if(!s_RenameName)
				DeleteCfgFile(State, pStorage, s_DeletePath);
			else
				CommitRename(State, pStorage, s_DeletePath, s_RenameName->c_str());
		}
		s_DeletePath.clear();
		s_RenameName.reset();
	}
	else if(!RenderOnly && s_DeleteConfirm.m_Result == CUi::SConfirmPopupContext::CANCELED)
	{
		s_DeleteConfirm.Reset();
		s_DeletePath.clear();
		s_RenameName.reset();
	}

	// ==== 工具条：只读面包屑 + 双击改名的标题 + 胶囊/图标动作 ====
	bool RequestBindPopup = false;
	{
		CUIRect Inner = Toolbar;
		CUIRect SaveRect, FindRect, RevertRect, BindRect;
		CUIRect UndoRect, RedoRect;
		const float BindWidth = std::min(Inner.w * 0.28f, Metrics.m_BodySize * 10.0f);
		Inner.VSplitRight(RowH, &Inner, &SaveRect);
		Inner.VSplitRight(RowH, &Inner, &FindRect);
		Inner.VSplitRight(Gap, &Inner, nullptr);
		Inner.VSplitRight(RowH, &Inner, &RedoRect);
		Inner.VSplitRight(RowH, &Inner, &UndoRect);
		Inner.VSplitRight(Gap, &Inner, nullptr);
		Inner.VSplitRight(RowH, &Inner, &RevertRect);
		Inner.VSplitRight(Gap, &Inner, nullptr);
		Inner.VSplitRight(BindWidth, &Inner, &BindRect);
		Inner.VSplitRight(Gap, &Inner, nullptr);

		// 面包屑：DDNet 与 qm_bind 都不可改，所以它只是一段文字 + 真实绝对路径的提示。
		char aRootName[96];
		str_format(aRootName, sizeof(aRootName), "%s", IsQmClientPortableBuild() ? Localize("DDNet (portable)") : Localize("DDNet"));
		char aBreadcrumb[192];
		str_format(aBreadcrumb, sizeof(aBreadcrumb), "%s / %s /", aRootName, qm_cfg_editor::CFG_FOLDER);
		const float CrumbWidth = std::min(TextRender()->TextWidth(UiSize, aBreadcrumb) + Gap, Inner.w * 0.55f);
		CUIRect CrumbRect, TitleRect;
		Inner.VSplitLeft(CrumbWidth, &CrumbRect, &TitleRect);
		{
			CUIRect CrumbLabel = CrumbRect;
			CrumbLabel.VMargin(0.0f, &CrumbLabel);
			SLabelProperties CrumbProps;
			CrumbProps.m_MaxWidth = std::max(1.0f, CrumbLabel.w);
			CrumbProps.m_EllipsisAtEnd = true;
			TextRender()->TextColor(TextColor.WithMultipliedAlpha(0.66f));
			Ui()->DoLabel(&CrumbLabel, aBreadcrumb, UiSize, TEXTALIGN_ML, CrumbProps);
			TextRender()->TextColor(TextRender()->DefaultTextColor());
			char aFullPath[IO_MAX_PATH_LENGTH];
			pStorage->GetCompletePath(IStorage::TYPE_SAVE, qm_cfg_editor::CFG_FOLDER, aFullPath, sizeof(aFullPath));
			GameClient()->m_Tooltips.DoToolTip(&s_RootPathTooltipId, &CrumbRect, aFullPath);
		}

		// 标题 = 文件名。空闲态就是一段文字（无外框、无占位宽度），双击才变输入框，
		// 输入框宽度跟着文字长，不会把右侧动作挤走。
		ui_widget::SInlineEditOptions TitleOptions;
		TitleOptions.m_FontSize = UiSize;
		TitleOptions.m_MinWidth = RowH * 4.0f;
		// 内边距取 INPUT_TEXT_PADDING_X 的两倍：一半给胶囊左侧留白，一半给
		// 文字与右边框。直接给 PadX(8) 时，胶囊里的字看起来仍然贴边。
		TitleOptions.m_Padding = ui_token::cfg_editor::INPUT_TEXT_PADDING_X * Scale * 2.0f;
		TitleOptions.m_HitOnlyText = true;
		TitleOptions.m_MaxWidthRatio = 0.9f;
		if(State.m_LoadedPath.empty())
		{
			SLabelProperties EmptyTitle;
			EmptyTitle.m_MaxWidth = maximum(1.0f, TitleRect.w);
			EmptyTitle.m_EllipsisAtEnd = true;
			Ui()->DoLabel(&TitleRect, Localize("No cfg open"), UiSize, TEXTALIGN_ML, EmptyTitle);
		}
		else
		{
			const std::string LoadedLeaf = LeafName(State.m_LoadedPath);
			const auto TitleResult = ui_widget::InlineEditableLabel(Ctx, &State.m_TitleEdit, LoadedLeaf.c_str(), TitleRect, TitleOptions);
			if(!RenderOnly && TitleResult == ui_widget::EInlineEditResult::COMMITTED)
				RequestFileChange(State.m_LoadedPath, State.m_TitleEdit.m_Input.GetString());
			if(!RenderOnly && Ui()->MouseInside(&TitleRect))
				GameClient()->m_Tooltips.DoToolTip(&State.m_TitleEdit.m_Input, &TitleRect, Localize("Double-click to rename"));
		}

		const bool HasDocument = !RenderOnly && !State.m_LoadedPath.empty();
		const auto HistoryButton = [&](bool Redo, CButtonContainer &Button, const CUIRect &Rect, EQmIcon Icon, const char *pIcon, const char *pLabel, const char *pShortcut) {
			if(ui_widget::DoIconButton(Ctx, &Button, Icon, pIcon, 0, Rect, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL,
				   HasDocument && State.m_History.CanStep(Redo), std::nullopt, false, nullptr, nullptr, -1.0f, std::nullopt))
				State.Step(Redo);
			char aTip[128];
			str_format(aTip, sizeof(aTip), "%s (%s)", pLabel, pShortcut);
			GameClient()->m_Tooltips.DoToolTip(&Button, &Rect, aTip);
		};
		HistoryButton(false, State.m_UndoButton, UndoRect, EQmIcon::UNDO, FONT_ICON_UNDO, Localize("Undo"), "Ctrl+Z");
		HistoryButton(true, State.m_RedoButton, RedoRect, EQmIcon::REDO, FONT_ICON_REDO, Localize("Redo"), "Ctrl+Shift+Z");
		const bool CanSave = HasDocument && State.IsDirty();

		// 图标按钮的禁用态用「压暗」而不是红色斜线：斜线是「不可用/被禁止」的
		// 强语义，在没有改动时的「还原/保存」上会读成「这两个功能坏了」。
		if(ui_widget::DoIconButton(Ctx, &State.m_RevertButton, EQmIcon::ARROWS_ROTATE, FONT_ICON_ARROWS_ROTATE, 0, RevertRect, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, HasDocument && State.IsDirty(), std::nullopt, false, nullptr, nullptr, -1.0f, std::nullopt))
		{
			RequestDocument(EDocumentAction::REVERT, State.m_LoadedPath);
		}
		GameClient()->m_Tooltips.DoToolTip(&State.m_RevertButton, &RevertRect, Localize("Revert"));

		const auto SaveNow = [&](const char *pSuccessMessage) {
			const std::string &Path = State.m_LoadedPath;
			if(!qm_cfg_editor::IsOwnedCfgPath(Path))
			{
				SetMessage(State, Localize("Path must stay inside qm_bind/"), true);
				return false;
			}
			std::string DiskText;
			bool DiskHasBom = false;
			if(!ReadCfgText(pStorage, Path, DiskText, DiskHasBom) ||
				DiskText != State.m_LoadedText || DiskHasBom != State.m_HasBom)
			{
				SetMessage(State, Localize("Cfg changed on disk. Revert before saving."), true);
				return false;
			}
			std::string Content = State.m_HasBom ? "\xef\xbb\xbf" : "";
			Content += State.m_Editor.GetString();
			if(!qm_bind_workshop::SaveCfgFile(*pStorage, Path.c_str(), Content))
			{
				SetMessage(State, Localize("Cannot write cfg file"), true);
				return false;
			}
			State.m_LoadedText = State.m_Editor.GetString();
			ScanCfgFiles(State, pStorage);
			SetMessage(State, pSuccessMessage, false);
			return true;
		};

		const bool SaveClicked = ui_widget::DoIconButton(Ctx, &State.m_SaveButton, EQmIcon::CHECK, FONT_ICON_CHECK, 0, SaveRect, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, CanSave, std::nullopt, false, nullptr, nullptr, -1.0f, std::nullopt);
		const bool SaveRequested = HasDocument && State.m_SaveRequested;
		if(!RenderOnly)
			State.m_SaveRequested = false;
		if(CanSave && (SaveClicked || SaveRequested))
			SaveNow(Localize("Saved"));
		if(ui_widget::DoIconButton(Ctx, &State.m_FindButton, EQmIcon::SEARCH, FONT_ICON_MAGNIFYING_GLASS, 0, FindRect, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL,
			   HasDocument, std::nullopt, false, nullptr, nullptr, -1.0f, std::nullopt))
		{
			State.m_Tool = 1;
			State.m_FocusTool = true;
		}
		GameClient()->m_Tooltips.DoToolTip(&State.m_FindButton, &FindRect, Localize("Search"));
		char aSaveTip[128];
		str_format(aSaveTip, sizeof(aSaveTip), "%s (Ctrl+S)", Localize("Save"));
		GameClient()->m_Tooltips.DoToolTip(&State.m_SaveButton, &SaveRect, aSaveTip);

		// 「绑定到该键」是文字动作，按胶囊按钮呈现（长条自动取胶囊端头），
		// 点开的是选键 + 写命令的二级面板。
		const bool SaveBeforeBinding = State.IsDirty();
		if(ui_widget::SecondaryButton(Ctx, &State.m_BindButton, SaveBeforeBinding ? Localize("Save and bind") : Localize("Bind to key"), BindRect, !HasDocument))
			RequestBindPopup = !SaveBeforeBinding || SaveNow(Localize("Saved"));
		GameClient()->m_Tooltips.DoToolTip(&State.m_BindButton, &BindRect, Localize("Pick a key and edit the bind command"));
	}

	if(!State.m_LoadedPath.empty() && State.m_Tool)
	{
		CUIRect ToolRow;
		Editor.HSplitTop(RowH, &ToolRow, &Editor);
		const bool Jump = State.m_Tool == 3;
		const bool Replace = State.m_Tool == 2;
		CUIRect Primary, Next, One, All;
		const float ButtonW = std::min(ToolRow.w * 0.19f, Metrics.m_BodySize * 8.0f);
		ToolRow.VSplitRight(ButtonW, &ToolRow, &Next);
		if(Replace)
		{
			ToolRow.VSplitRight(ButtonW, &ToolRow, &All);
			ToolRow.VSplitRight(ButtonW, &ToolRow, &One);
		}
		ToolRow.VSplitLeft(Replace ? ToolRow.w * 0.5f : ToolRow.w, &Primary, &ToolRow);
		CLineInput *pInput = Jump ? static_cast<CLineInput *>(&State.m_Line) : &State.m_Find;
		if(!RenderOnly && State.m_FocusTool)
		{
			Ui()->SetActiveItem(pInput);
			pInput->SelectAll();
			State.m_FocusTool = false;
		}
		ui_widget::SInputFieldOptions Options;
		Options.m_FontSize = UiSize;
		Options.m_pPlaceholder = Jump ? Localize("Line") : Localize("Search");
		Options.m_ReleaseFocusOnEnter = false;
		ui_widget::InputField(Ctx, pInput, Primary, Options);
		if(Replace)
		{
			Options.m_pPlaceholder = Localize("Replace");
			ui_widget::InputField(Ctx, &State.m_Replace, ToolRow, Options);
		}
		const bool Enter = !RenderOnly && pInput->IsActive() && Ui()->HotkeyPressed(CUi::HOTKEY_ENTER);
		if(Enter)
			Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER);
		if(ui_widget::SecondaryButton(Ctx, &State.m_NextMatch, Jump ? Localize("Go") : Localize("Next"), Next, RenderOnly) || Enter)
		{
			if(Jump)
			{
				const size_t Offset = CfgLineOffset(State.m_Editor.GetString(), std::max(1L, std::strtol(State.m_Line.GetString(), nullptr, 10)));
				State.m_Tool = 0;
				SelectCfgText(State, Ui(), Offset, Offset);
			}
			else
				State.m_FindDirection = 1;
		}
		if(Replace)
		{
			const std::string_view Needle = State.m_Find.GetString();
			const bool OneClicked = ui_widget::SecondaryButton(Ctx, &State.m_ReplaceMatch, Localize("Replace"), One, RenderOnly || Needle.empty());
			const bool AllClicked = ui_widget::SecondaryButton(Ctx, &State.m_ReplaceAll, Localize("Replace all"), All, RenderOnly || Needle.empty());
			if(OneClicked || AllClicked)
			{
				std::string Text = State.m_Editor.GetString();
				const std::string_view Replacement = State.m_Replace.GetString();
				size_t Pos = OneClicked ? Text.find(Needle, State.m_Editor.GetSelectionStart()) : Text.find(Needle);
				if(OneClicked && Pos == std::string::npos)
					Pos = Text.find(Needle);
				const size_t First = Pos;
				while(Pos != std::string::npos && Text.size() - Needle.size() + Replacement.size() < CFG_EDITOR_CAPACITY)
				{
					Text.replace(Pos, Needle.size(), Replacement);
					Pos = AllClicked ? Text.find(Needle, Pos + Replacement.size()) : std::string::npos;
				}
				if(First != std::string::npos && Pos == std::string::npos && Text != State.m_Editor.GetString())
				{
					State.m_Editor.Set(Text.c_str());
					SelectCfgText(State, Ui(), First, First + Replacement.size());
				}
			}
		}
	}
	if(!RenderOnly && State.m_FindDirection)
	{
		const std::string_view Needle = State.m_Find.GetString();
		const std::string_view Text = State.m_Editor.GetString();
		if(!Needle.empty())
		{
			const size_t Start = State.m_Editor.GetSelectionStart();
			size_t Match = State.m_FindDirection > 0 ? Text.find(Needle, State.m_Editor.GetSelectionEnd()) :
				       Start == 0                ? std::string_view::npos :
								   Text.rfind(Needle, Start - 1);
			if(Match == std::string_view::npos)
				Match = State.m_FindDirection > 0 ? Text.find(Needle) : Text.rfind(Needle);
			if(Match != std::string_view::npos)
				SelectCfgText(State, Ui(), Match, Match + Needle.size());
		}
		State.m_FindDirection = 0;
	}

	// ==== 正文：行号槽 + 当前行高亮 + 语法着色 + 多行输入 ====
	// 首行的起点必须比圆角再往里一档：顶边贴圆角起排会读成「没有上边距」。
	const float CodeTopInset = ui_token::cfg_editor::CODE_TOP_INSET * Scale;
	CUIRect Gutter, TextArea;
	// 行号槽必须与正文共用同一条上下边界：只给正文加 CODE_TOP_INSET 会让
	// 行号槽从编辑区最顶上起画，序号整体比正文高一截（实机反馈的错位）。
	// 这里先把整块内容区上下各退一档，再在它内部切行号槽与正文。
	CUIRect ContentArea;
	Editor.HSplitTop(CodeTopInset, nullptr, &ContentArea);
	ContentArea.HSplitBottom(ui_token::cfg_editor::CODE_PADDING_Y * Scale, &ContentArea, nullptr);
	ContentArea.VSplitLeft(ui_token::cfg_editor::GUTTER_MIN_WIDTH * Scale, &Gutter, &TextArea);
	TextArea.VSplitRight(PadX, &TextArea, nullptr);
	// 行号槽与正文之间留半档缝：紧贴时两位行号看起来像正文的第一列。
	TextArea.VSplitLeft(PadX * 0.5f, nullptr, &TextArea);
	CUIRect EditRect = TextArea;
	CUIRect TextBand;
	EditRect.VMargin(ui_token::cfg_editor::EDITBOX_V_SPACING, &TextBand);

	ITextRender *pTextRender = TextRender();
	const unsigned PreviousFlags = pTextRender->GetRenderFlags();
	// 同一帧内按实际行步进摆放三个图层。关闭逐行位置取整，滚动时统一平移。
	const unsigned TextFlags = PreviousFlags | TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT;
	pTextRender->SetRenderFlags(TextFlags);
	const EFontPreset FontPreset = pTextRender->GetFontPreset();
	const float RowStep = pTextRender->TextBoundingBox(CodeSize, "", 0, TextBand.w, LineSpacing).m_H;
	const float FrameScrollY = State.m_Editor.GetScrollOffsetY();

	// 编辑区底板：比面板沉一档的同一主题表面，描边与输入框同源。
	// 正文自身也夹进 Editor：行号槽与正文的裁剪、底板的圆角、输入框的裁剪
	// 三者必须同源，否则正文会从底板圆角外侧露出来（实机看到的背景溢出）。
	Ui()->ClipEnable(&Editor);
	DrawRoundedSurface(Ui(), Editor, CodeSurface, Theme.m_Border, ui_token::radius::BASE, ui_token::bind_studio::BORDER_WIDTH);
	DrawRoundedSurface(Ui(), Gutter, ResolveConfiguredControlSurface().WithMultipliedAlpha(0.55f), ColorRGBA(), ui_token::radius::BASE);
	Ui()->ClipDisable();

	const uint64_t TextHash = HashText(State.m_Editor.GetString());
	const ColorRGBA LinkColor = Accent;
	if(TextHash != State.m_CachedHash || TextBand.w != State.m_CachedLineWidth || CodeSize != State.m_CachedFontSize ||
		RowStep != State.m_CachedRowStep || TextFlags != State.m_CachedTextFlags || FontPreset != State.m_CachedFontPreset)
	{
		const char *pText = State.m_Editor.GetString();
		State.m_vVisualRowOfLine = qm_cfg_editor::VisualLineStarts(pText, [&](std::string_view Span) {
			return pTextRender->TextBoundingBox(CodeSize, Span.data(), static_cast<int>(Span.size()), TextBand.w, LineSpacing).m_LineCount;
		});

		// 语法着色：区间只覆盖有语义的词，其余字符沿用输入框的主题前景色。
		State.m_vColorSplits.clear();
		State.m_vLinks.clear();
		std::vector<QmConsoleText::SRange> vLinks;
		QmConsoleText::CollectLinks(pText, vLinks);
		auto Link = vLinks.begin();
		const auto AddColor = [&](int Begin, int End, ColorRGBA Color) {
			if(Begin < End)
				State.m_vColorSplits.emplace_back(Begin, End - Begin, Color);
		};
		for(const qm_cfg_editor::SSyntaxSpan &Span : qm_cfg_editor::SyntaxSpans(pText))
		{
			if(Span.m_Length == 0 || Span.m_CharIndex > static_cast<size_t>(INT_MAX) || Span.m_Length > static_cast<size_t>(INT_MAX))
				continue;
			int Begin = static_cast<int>(Span.m_CharIndex);
			const int End = Begin + static_cast<int>(Span.m_Length);
			const ColorRGBA Color = SyntaxColor(Span.m_Kind, Accent, CodeText);
			if(Span.m_Kind == qm_cfg_editor::ESyntaxKind::COMMENT)
			{
				while(Link != vLinks.end() && Link->m_StartByte < Begin)
					++Link;
				while(Link != vLinks.end() && Link->m_StartByte < End)
				{
					if(Link->m_EndByte <= End)
					{
						AddColor(Begin, Link->m_StartByte, Color);
						AddColor(Link->m_StartByte, Link->m_EndByte, LinkColor);
						Begin = Link->m_EndByte;
						State.m_vLinks.push_back(*Link);
					}
					++Link;
				}
			}
			AddColor(Begin, End, Color);
		}

		// 校验：与「保存 / 运行」用同一条逻辑，问题直接标在行号上。
		State.m_vIssues = ValidateCfg(pText, GameClient()->m_Binds, *pConsole);
		State.m_ExecsItself = qm_cfg_editor::ExecsItself(pText, State.m_LoadedPath);
		State.m_vExecRefs = qm_cfg_editor::CollectExecRefs(pText);
		State.m_vExecCanOpen.clear();
		for(const auto &Ref : State.m_vExecRefs)
		{
			const bool Available = qm_cfg_editor::IsOwnedCfgPath(Ref.m_Path) && pStorage->FileExists(Ref.m_Path.c_str(), IStorage::TYPE_SAVE);
			State.m_vExecCanOpen.push_back(Available);
		}

		State.m_CachedHash = TextHash;
		State.m_CachedLineWidth = TextBand.w;
		State.m_CachedFontSize = CodeSize;
		State.m_CachedRowStep = RowStep;
		State.m_CachedTextFlags = TextFlags;
		State.m_CachedFontPreset = FontPreset;
	}

	size_t CaretLine = 1;
	size_t CaretColumn = 1;

	// 补全键由菜单输入入口接管，早于多行输入对 Enter 的换行处理。
	if(!RenderOnly)
	{
		LoadCompletionSources(State, pConsole, pInput);
		UpdateCompletion(State);
	}

	CUi::SEditBoxRenderOptions EditOptions;
	EditOptions.m_DrawBackground = false;
	EditOptions.m_ProcessInput = !RenderOnly && !State.m_LoadedPath.empty();
	EditOptions.m_pColorSplits = State.m_vColorSplits.empty() ? nullptr : &State.m_vColorSplits;
	std::string HoveredLink;
	std::vector<IGraphics::CQuadItem> vHoveredLink;
	if(EditOptions.m_ProcessInput && !State.m_vLinks.empty() && pInput->ModifierIsPressed() &&
		!pInput->HasComposition() && !State.m_Completion.m_Open && Ui()->MouseHovered(&TextBand))
	{
		const char *pText = State.m_Editor.GetString();
		const vec2 Mouse = Ui()->MousePos();
		CTextCursor Hit;
		Hit.SetPosition({TextBand.x, TextBand.y - FrameScrollY});
		Hit.m_FontSize = CodeSize;
		Hit.m_LineWidth = TextBand.w;
		Hit.m_LineSpacing = LineSpacing;
		Hit.m_UseByteOffsets = true;
		Hit.m_Flags = 0;
		Hit.m_CursorMode = TEXT_CURSOR_CURSOR_MODE_CALCULATE;
		Hit.m_ReleaseMouse = Mouse;
		pTextRender->TextEx(&Hit, pText);
		for(const auto &Link : State.m_vLinks)
		{
			if(Hit.m_CursorCharacter < Link.m_StartByte || Hit.m_CursorCharacter > Link.m_EndByte)
				continue;
			CTextCursor LinkCursor;
			LinkCursor.SetPosition({TextBand.x, TextBand.y - FrameScrollY});
			LinkCursor.m_FontSize = CodeSize;
			LinkCursor.m_LineWidth = TextBand.w;
			LinkCursor.m_LineSpacing = LineSpacing;
			LinkCursor.m_UseByteOffsets = true;
			LinkCursor.m_Flags = 0;
			LinkCursor.m_CalculateSelectionMode = TEXT_CURSOR_SELECTION_MODE_SET;
			LinkCursor.m_RenderSelection = false;
			LinkCursor.m_SelectionStart = Link.m_StartByte;
			LinkCursor.m_SelectionEnd = Link.m_EndByte;
			pTextRender->TextEx(&LinkCursor, pText);
			if(QmConsoleText::ContainsPoint(LinkCursor.m_vSelectionQuads, Mouse) && QmConsoleText::TryLinkUrl(pText, Link, HoveredLink))
			{
				vHoveredLink = std::move(LinkCursor.m_vSelectionQuads);
				break;
			}
		}
	}
	const bool Held = Ui()->MouseButton(0);
	if(!RenderOnly && Ui()->MouseButtonClicked(0))
	{
		State.m_PressedLink = HoveredLink;
		State.m_LinkPressPosition = Ui()->MousePos();
	}
	const bool LinkGesture = !State.m_PressedLink.empty();
	if(!RenderOnly && LinkGesture && !Held)
	{
		if(Ui()->LastMouseButton(0) && State.m_PressedLink == HoveredLink &&
			length(Ui()->MousePos() - State.m_LinkPressPosition) <= Gap)
		{
			const bool Opened = str_startswith(HoveredLink.c_str(), "http://") ?
						    os_open_link(HoveredLink.c_str()) != 0 :
						    Client()->ViewLink(HoveredLink.c_str());
			if(!Opened)
			{
				char aError[512];
				str_format(aError, sizeof(aError), Localize("Failed to open the link '%s' in the default web browser."), HoveredLink.c_str());
				SetMessage(State, aError, true);
			}
		}
		State.m_PressedLink.clear();
	}
	TextRender()->TextColor(CodeText);
	{
		const CUiScopedPointerInputSuppression SuppressLinkClick(Ui(), LinkGesture);
		if(!State.m_LoadedPath.empty())
			Ui()->DoEditBoxMultiLine(&State.m_Editor, &EditRect, CodeSize, LineSpacing, TEXTALIGN_TL, EditOptions);
	}
	TextRender()->TextColor(TextRender()->DefaultTextColor());
	Ui()->ClipEnable(&TextBand);
	for(const auto &Quad : vHoveredLink)
		CUIRect{Quad.m_X, Quad.m_Y + Quad.m_Height - 1.0f, Quad.m_Width, 1.0f}.Draw(LinkColor, IGraphics::CORNER_NONE, 0.0f);
	Ui()->ClipDisable();
	qm_cfg_editor::CaretLineColumn(State.m_Editor.GetString(), State.m_Editor.GetCursorOffset(), CaretLine, CaretColumn);

	// 输入框在绘制时处理鼠标定位。用它本帧确认的光标偏移标记当前行。
	if(State.m_Editor.IsActive() && CaretLine < State.m_vVisualRowOfLine.size())
	{
		const int FirstRow = State.m_vVisualRowOfLine[CaretLine - 1];
		const int NextRow = State.m_vVisualRowOfLine[CaretLine];
		const float LineY = qm_cfg_editor::RowTopFor(TextBand.y, FrameScrollY, FirstRow, RowStep);
		const CUIRect LineRect{Editor.x, LineY, Editor.w, (NextRow - FirstRow) * RowStep};
		const CUIRect HighlightClip{Editor.x, TextBand.y, Editor.w, TextBand.h};
		Ui()->ClipEnable(&HighlightClip);
		DrawRoundedSurface(Ui(), LineRect, Accent.WithMultipliedAlpha(ui_token::cfg_editor::CURRENT_LINE_ALPHA), ColorRGBA(), ui_token::radius::TIGHT);
		Ui()->ClipDisable();
	}

	// 行号与正文共用同一条滚动偏移；有问题的行号标红。
	if(!Ui()->DrawingSuppressed() && !State.m_LoadedPath.empty())
	{
		Ui()->ClipEnable(&Gutter);
		for(size_t Index = 0; Index + 1 < State.m_vVisualRowOfLine.size(); ++Index)
		{
			const float NumberY = qm_cfg_editor::RowTopFor(TextBand.y, FrameScrollY, State.m_vVisualRowOfLine[Index], RowStep);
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
			TextRender()->TextColor(HasIssue ? ui_token::color::DANGER : TextColor.WithMultipliedAlpha(ui_token::cfg_editor::GUTTER_ALPHA));
			char aNumber[16];
			str_format(aNumber, sizeof(aNumber), "%zu", Index + 1);
			const float NumberRight = Gutter.x + Gutter.w - ui_token::cfg_editor::GUTTER_PADDING * Scale;
			pTextRender->Text(NumberRight - pTextRender->TextWidth(CodeSize, aNumber), NumberY, CodeSize, aNumber);
			TextRender()->TextColor(TextRender()->DefaultTextColor());
		}
		Ui()->ClipDisable();
	}
	pTextRender->SetRenderFlags(PreviousFlags);

	// ==== 补全浮层：正文之后绘制，才能用到渲染后的真实光标位置 ====
	if(State.m_Completion.m_Open && !RenderOnly && !State.m_Completion.m_vCandidates.empty())
	{
		const int Count = static_cast<int>(State.m_Completion.m_vCandidates.size());
		const int VisibleRows = std::min(Count, ui_token::cfg_editor::MAX_COMPLETION_ROWS);
		const vec2 Caret = State.m_Editor.GetCaretPosition();
		const float CompRowH = ui_token::cfg_editor::COMPLETION_ROW_HEIGHT * Scale;
		const float PanelW = std::min(ui_token::cfg_editor::COMPLETION_MAX_WIDTH * Scale, Editor.w);
		const float PanelX = std::clamp(Caret.x, Editor.x, Editor.x + Editor.w - PanelW);
		const float PanelH = CompRowH * static_cast<float>(VisibleRows);
		float PanelY = Caret.y + RowStep;
		if(PanelY + PanelH > Editor.y + Editor.h)
			PanelY = std::max(Editor.y, Caret.y - PanelH);
		CUIRect Panel{PanelX, PanelY, PanelW, PanelH};
		DrawRoundedSurface(Ui(), Panel, ResolveConfiguredDropdownSurface(), Theme.m_Border, ui_token::radius::BASE, ui_token::bind_studio::BORDER_WIDTH);
		// 高亮项必须能看见：候选多于可见行时，把窗口跟着选中项滚动。
		const int FirstRow = State.m_Completion.m_Active >= VisibleRows ? State.m_Completion.m_Active - VisibleRows + 1 : 0;
		Ui()->ClipEnable(&Panel);
		for(int Row = 0; Row < VisibleRows; ++Row)
		{
			const int Index = FirstRow + Row;
			if(Index >= Count)
				break;
			CUIRect RowRect{Panel.x, Panel.y + CompRowH * static_cast<float>(Row), Panel.w, CompRowH};
			if(Ui()->MouseDelta() != vec2(0.0f, 0.0f) && Ui()->MouseInside(&RowRect))
				State.m_Completion.m_Active = Index;
			if(Index == State.m_Completion.m_Active)
				DrawRoundedSurface(Ui(), RowRect, Accent.WithMultipliedAlpha(0.22f), ColorRGBA(), ui_token::radius::TIGHT);
			CUIRect Label = RowRect;
			Label.VMargin(ui_token::cfg_editor::GUTTER_PADDING * Scale, &Label);
			SLabelProperties RowProps;
			RowProps.m_MaxWidth = std::max(1.0f, Label.w);
			RowProps.m_EllipsisAtEnd = true;
			TextRender()->TextColor(TextRender()->DefaultTextColor().WithMultipliedAlpha(Index == State.m_Completion.m_Active ? 1.0f : 0.8f));
			Ui()->DoLabel(&Label, State.m_Completion.m_vCandidates[Index].c_str(), UiSize, TEXTALIGN_ML, RowProps);
			TextRender()->TextColor(TextRender()->DefaultTextColor());
		}
		Ui()->ClipDisable();
	}

	// ==== 右侧 exec 引用栏：嵌套关系一览，点一下直接跳过去 ====
	if(ExecRailWidth > 0.0f && !State.m_LoadedPath.empty())
	{
		CUIRect RailInner = ExecRail;
		RailInner.Margin(PadX, &RailInner);
		CUIRect RailHeader, RailList;
		RailInner.HSplitTop(RowH, &RailHeader, &RailList);
		// 必须从 RailList 继续切：从 RailInner 再切一次会把列表起点拉回标题行，
		// 标题与第一行叠在一起（上一版右侧 exec 栏的「Execs」就被压住了）。
		RailList.HSplitTop(Gap, nullptr, &RailList);
		TextRender()->TextColor(TextColor.WithMultipliedAlpha(0.72f));
		SLabelProperties RailProps;
		RailProps.m_MaxWidth = std::max(1.0f, RailHeader.w);
		RailProps.m_EllipsisAtEnd = true;
		Ui()->DoLabel(&RailHeader, Localize("This cfg runs"), Metrics.m_SmallSize, TEXTALIGN_ML, RailProps);
		TextRender()->TextColor(TextRender()->DefaultTextColor());

		vec2 ScrollOffset;
		CScrollRegionParams ScrollParams = QmScrollRegionParamsForSize(EQmScrollSize::SMALL, Scale);
		State.m_ExecScroll.Begin(&RailList, &ScrollOffset, &ScrollParams);
		std::string OpenPath;
		float RowY = RailList.y + ScrollOffset.y;
		State.m_vIssueButtons.resize(State.m_vIssues.size());
		for(size_t Index = 0; Index < State.m_vIssues.size(); ++Index)
		{
			const auto &Issue = State.m_vIssues[Index];
			CUIRect Row{RailList.x, RowY, RailList.w, RowH};
			RowY += RowH;
			if(!State.m_ExecScroll.AddRect(Row))
				continue;
			char aLine[24];
			str_format(aLine, sizeof(aLine), "L%zu", Issue.m_Line);
			ui_widget::SListItemProps Props;
			Props.m_pTrailingText = aLine;
			Props.m_Disabled = RenderOnly;
			const char *pMessage = Localize(qm_cfg_editor::IssueMessage(Issue.m_Issue));
			if(ui_widget::ListItem(Ctx, &State.m_vIssueButtons[Index], pMessage, Row, Props) && !RenderOnly)
			{
				const size_t Offset = CfgLineOffset(State.m_Editor.GetString(), Issue.m_Line);
				SelectCfgText(State, Ui(), Offset, Offset);
			}
			GameClient()->m_Tooltips.DoToolTipForRect(&State.m_vIssueButtons[Index], &Row, pMessage);
		}
		State.m_vExecRows.resize(State.m_vExecRefs.size());
		if(State.m_ExecsItself)
		{
			CUIRect WarnRow{RailList.x, RowY, RailList.w, RowH};
			State.m_ExecScroll.AddRect(WarnRow);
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
			CUIRect Row{RailList.x, RowY, RailList.w, RowH};
			RowY += Row.h + Gap * 0.5f;
			if(!State.m_ExecScroll.AddRect(Row))
				continue;
			// 只跳「本库 cfg 目录里真实存在」的目标：外部 cfg 不是编辑器能打开的东西。
			const std::string &Target = State.m_vExecRefs[Index].m_Path;
			const bool Owned = State.m_vExecCanOpen[Index];
			ui_widget::SListItemProps Props;
			Props.m_Disabled = !Owned;
			Props.m_pLeadingIcon = FONT_ICON_FILE;
			// 行号走 trailing，正文只留文件名：右侧栏窄，整条 qm_bind/xxx.cfg
			// 从前缀就被裁掉，剩下的半截比行号还没用。
			char aLine[16];
			str_format(aLine, sizeof(aLine), "L%zu", State.m_vExecRefs[Index].m_Line);
			Props.m_pTrailingText = aLine;
			if(ui_widget::ListItem(Ctx, &State.m_vExecRows[Index], LeafName(State.m_vExecRefs[Index].m_Path).c_str(), Row, Props) && Owned)
				OpenPath = Target;
		}
		State.m_ExecScroll.End();
		if(!OpenPath.empty())
			RequestDocument(EDocumentAction::OPEN, OpenPath);
	}

	// ==== 状态栏：行列 / 行数 / 字节 / 脏标记 / 校验结果 / 操作反馈 ====
	{
		CUIRect StatusInner = Status;
		StatusInner.Margin(PadX, &StatusInner);
		char aStatus[512];
		str_format(aStatus, sizeof(aStatus), "%s %zu, %s %zu  ·  %zu %s  ·  %zu B%s",
			Localize("Line"), CaretLine, Localize("Column"), CaretColumn,
			qm_cfg_editor::CountLines(State.m_Editor.GetString()), Localize("Lines"),
			State.m_Editor.GetLength(), State.IsDirty() ? "  ·  *" : "");
		if(State.m_LoadedPath.empty())
			aStatus[0] = '\0';
		bool IsError = State.m_MessageIsError;
		if(!State.m_Message.empty() && (IsError || State.m_vIssues.empty()))
		{
			if(aStatus[0] != '\0')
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

	// ==== 绑定到按键的二级面板 ====
	if(RequestBindPopup && !RenderOnly)
	{
		const std::string Path = State.m_LoadedPath.empty() ? std::string() : State.m_LoadedPath;
		const std::string Command = qm_cfg_editor::ExecCommandForPath(Path);
		OpenBindPopup(this, BindTarget, pApplyBind, Command.empty() ? std::string() : Command);
	}
	if(!RenderOnly && g_BindCfgPopup.m_PendingOpen)
	{
		g_BindCfgPopup.m_PendingOpen = false;
		const CUIRect *pScreen = Ui()->Screen();
		const float Width = std::min(420.0f * Scale, std::max(240.0f, pScreen->w - 40.0f));
		const float Height = std::min(230.0f * Scale, std::max(160.0f, pScreen->h - 40.0f));
		auto Props = ui_widget::SecondaryPanelProperties();
		Props.m_OnClosed = [pMenus = this] { pMenus->Ui()->ReleaseActiveTextInput(&g_BindCfgPopup.m_Command); };
		Ui()->DoPopupMenu(&g_BindCfgPopup, pScreen->x + (pScreen->w - Width) * 0.5f, pScreen->y + (pScreen->h - Height) * 0.5f,
			Width, Height, &g_BindCfgPopup, PopupBindCfgToKey, Props);
	}
}

// 二级面板：选按键（KeyBinder 读键）+ 编辑要写入的 bind 命令。
CUi::EPopupMenuFunctionResult CMenus::PopupBindCfgToKey(void *pContext, CUIRect View, bool Active)
{
	auto *pPopup = static_cast<CBindCfgPopup *>(pContext);
	CMenus *pMenus = pPopup->m_pMenus;
	if(pMenus == nullptr)
		return CUi::POPUP_CLOSE_CURRENT;

	const SSettingsContentMetrics Metrics = pMenus->CurrentSettingsContentMetrics();
	const SUiTheme Theme = ResolveConfiguredSecondaryPanelTheme();
	IUiContext Ctx = pMenus->SettingsUiContext("qm_bind_cfg_to_key", Metrics.m_UiScale);
	Ctx.m_pTheme = &Theme;
	const CUiScopedSurfaceText SurfaceText(pMenus->TextRender(), Theme.m_Surface);
	static ui_widget::SSecondaryPanelLabel s_TitleLabel;
	static CButtonContainer s_CloseButton;
	ui_widget::CSecondaryPanel Panel(Ctx, View, Active, ui_widget::ResolveSecondaryPanelMetrics(pMenus->Ui()->Screen()->w, ESettingsSecondaryPanelKind::LIBRARY, Metrics.m_UiScale), {});
	if(Panel.Header(s_TitleLabel, s_CloseButton, Localize("Bind to key")))
		return CUi::POPUP_CLOSE_CURRENT;
	View = Panel.ContentRect();

	CUIRect KeyRow, CommandRow, HintRow, Footer;
	const float RowGap = Metrics.m_LineSpacing;
	const float ButtonH = Metrics.m_ButtonHeight;
	View.HSplitBottom(ButtonH, &View, &Footer);
	View.HSplitBottom(RowGap, &View, nullptr);
	View.HSplitTop(Metrics.m_LineHeight, &KeyRow, &View);
	View.HSplitTop(RowGap, nullptr, &View);
	View.HSplitTop(Metrics.m_LineHeight, &CommandRow, &View);
	View.HSplitTop(RowGap, nullptr, &View);
	View.HSplitTop(Metrics.m_SmallSize * 2.4f, &HintRow, &View);

	const bool Interactive = Active && !pMenus->Ui()->RenderOnly();

	// 键位：左键名（点一下开始读键）、右清除（垃圾桶），与工坊同一套分段控件。
	CUIRect KeySlot = KeyRow;
	const CKeyBinder::CKeyReaderResult KeyResult = pMenus->GameClient()->m_KeyBinder.DoKeyReader(
		&pPopup->m_ReaderButton, &pPopup->m_ReaderClearButton, &KeySlot, pPopup->m_Slot, false, Metrics.m_BodySize);
	if(Interactive && !pPopup->m_PendingOpen && KeyResult.m_Bind != pPopup->m_Slot)
	{
		// 读键结果直接落到本地槽位；确认时才写回绑定表。
		if(KeyResult.m_Bind.m_Key > 0 && KeyResult.m_Bind.m_Key < KEY_LAST)
			pPopup->m_Slot = KeyResult.m_Bind;
		else if(KeyResult.m_Bind.m_Key == KEY_UNKNOWN)
			pPopup->m_Slot = EMPTY_BIND_SLOT;
	}

	// 命令正文：默认 exec 本 cfg，也可以换成任意命令（如 +fire / say gg）。
	ui_widget::STextFieldOptions CommandOptions;
	CommandOptions.m_FontSize = Metrics.m_BodySize;
	CommandOptions.m_TextAlign = TEXTALIGN_ML;
	CommandOptions.m_CornerRadius = ui_token::radius::BASE;
	CommandOptions.m_pPlaceholder = "exec qm_bind/keys.cfg";
	ui_widget::InputField(Ctx, &pPopup->m_Command, CommandRow, CommandOptions);

	{
		SLabelProperties HintProps;
		HintProps.m_MaxWidth = std::max(1.0f, HintRow.w);
		HintProps.m_EllipsisAtEnd = true;
		pMenus->TextRender()->TextColor(ResolveConfiguredTextColor().WithMultipliedAlpha(0.62f));
		pMenus->Ui()->DoLabel(&HintRow, Localize("Any console command works, e.g. +fire, say gg or exec qm_bind/x.cfg"), Metrics.m_SmallSize, TEXTALIGN_TL, HintProps);
		pMenus->TextRender()->TextColor(pMenus->TextRender()->DefaultTextColor());
	}

	CUIRect CancelRect, ConfirmRect;
	const float ButtonWidth = std::min(Footer.w * 0.5f, Metrics.m_BodySize * 9.0f);
	Footer.VSplitRight(ButtonWidth, &Footer, &ConfirmRect);
	Footer.VSplitRight(RowGap, &Footer, nullptr);
	Footer.VSplitRight(ButtonWidth, &Footer, &CancelRect);

	const bool HasKey = pPopup->m_Slot.m_Key > 0 && pPopup->m_Slot.m_Key < KEY_LAST;
	const bool HasCommand = !pPopup->m_Command.IsEmpty();
	const bool CanConfirm = Interactive && HasKey && HasCommand;
	const char *pExisting = HasKey ? pMenus->GameClient()->m_Binds.Get(pPopup->m_Slot) : "";
	const bool Replacing = *pExisting && str_comp(pExisting, pPopup->m_Command.GetString()) != 0;
	if(Replacing)
	{
		SLabelProperties Props;
		Props.m_MaxWidth = std::max(1.0f, View.w);
		Props.m_EllipsisAtEnd = true;
		pMenus->Ui()->DoLabel(&View, pExisting, Metrics.m_SmallSize, TEXTALIGN_TL, Props);
		pMenus->GameClient()->m_Tooltips.DoToolTipForRect(&pPopup->m_ConfirmButton, &View, pExisting);
	}

	if(ui_widget::SecondaryButton(Ctx, &pPopup->m_CancelButton, Localize("Cancel"), CancelRect, !Interactive))
		return CUi::POPUP_CLOSE_CURRENT;
	if(ui_widget::PrimaryButton(Ctx, &pPopup->m_ConfirmButton, Replacing ? Localize("Replace binding") : Localize("Bind to key"), ConfirmRect, !CanConfirm))
	{
		if(HasKey && HasCommand)
		{
			if(pPopup->m_ApplyBind)
				pPopup->m_ApplyBind(pPopup->m_Slot, pPopup->m_Command.GetString());
			else
				pMenus->GameClient()->m_Binds.Bind(pPopup->m_Slot.m_Key, pPopup->m_Command.GetString(), false, pPopup->m_Slot.m_ModifierMask);
			return CUi::POPUP_CLOSE_CURRENT;
		}
	}
	return CUi::POPUP_KEEP_OPEN;
}
