#include "cfg_editor_ui.h"

#include <base/system.h>

#include <engine/client/qm_storage_mode.h>
#include <engine/console.h>
#include <engine/graphics.h>
#include <engine/input.h>
#include <engine/keys.h>
#include <engine/shared/config.h>
#include <engine/shared/localization.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <game/client/QmUi/QmConsoleUi.h>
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
#include <game/client/components/qmclient/console_completion.h>
#include <game/client/components/qmclient/console_language.h>
#include <game/client/components/qmclient/console_syntax_ui.h>
#include <game/client/gameclient.h>
#include <game/client/lineinput.h>
#include <game/client/qm_icon.h>
#include <game/client/ui.h>
#include <game/client/ui_scrollregion.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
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
		QmConsoleSyntax::SCompletion m_Context;
		vec2 m_LastMousePosition = vec2(-1.0f, -1.0f);
		int m_Active = 0;
	};

	struct SCfgTreeRow
	{
		bool m_Expanded = false;
		CButtonContainer m_Row;
		CButtonContainer m_Chevron;
		CButtonContainer m_Rename;
		CButtonContainer m_Delete;
	};

	struct SCodeLine
	{
		size_t m_Start;
		size_t m_Length;
		qm_cfg_editor::SLineAnalysis m_Analysis;
		std::vector<QmConsoleText::SRange> m_vGlyphRanges;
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
			size_t m_Cursor;
			size_t m_Start;
			size_t m_End;
			qm_cfg_editor::CEditHistory m_History;
		};
		std::map<std::string, SView> m_Views;
		CLineInputBuffered<256> m_Find;
		CLineInputBuffered<256> m_Replace;
		CLineInputBuffered<256> m_Line;
		int m_Tool = 0;
		bool m_FocusTool = false;
		int m_FindDirection = 0;
		CButtonContainer m_FindButton;
		CButtonContainer m_UndoButton;
		CButtonContainer m_RedoButton;
		CButtonContainer m_NextMatch;
		CButtonContainer m_ReplaceMatch;
		CButtonContainer m_ReplaceAll;
		bool m_SaveRequested = false;
		// 顶部标题：双击就地改名，容器宽度跟着文字走（不是常驻输入框）。
		ui_widget::SInlineEditState m_TitleEdit;
		// 文件树里正在重命名的那一行。
		std::string m_RenamePath;
		ui_widget::SInlineEditState m_RenameEdit;
		std::string m_LoadedPath;
		std::string m_LoadedText;
		bool m_HasBom = false;
		uint64_t m_LoadedHash = 0;
		bool m_Initialized = false;
		bool m_Dirty = false;

		SCfgTreeRow m_RootFolder{.m_Expanded = true};
		std::vector<qm_cfg_editor::SCfgTreeEntry> m_vTree;
		std::vector<std::string> m_vFiles;
		// 按完整路径保留展开状态与控件身份，刷新时不会串到同名文件或相邻行。
		std::map<std::string, SCfgTreeRow, std::less<>> m_TreeRows;
		CButtonContainer m_NewButton;
		CButtonContainer m_FolderNewButton;

		// 右侧 exec 引用栏：正文里 exec 到的其它 cfg，就是这份脚本的嵌套关系。
		std::vector<qm_cfg_editor::SExecRef> m_vExecRefs;
		std::vector<CButtonContainer> m_vExecRows;
		std::vector<CButtonContainer> m_vIssueButtons;
		CScrollRegion m_ExecScroll;
		CScrollRegion m_EditorScroll;

		CButtonContainer m_RefreshButton;
		CButtonContainer m_SaveButton;
		CButtonContainer m_RevertButton;
		CButtonContainer m_BindButton;

		std::string m_Message;
		bool m_MessageIsError = false;

		SCompletionState m_Completion;

		// 行号缓存：按「文本指纹 + 行宽 + 字号」失效。
		uint64_t m_CachedHash = 0;
		float m_CachedLineWidth = 0.0f;
		float m_CachedFontSize = 0.0f;
		// 一行在屏幕上的实际步进（含像素对齐后的行距）。行号槽、当前行高亮、
		// 可视行映射全部用它，否则行号与正文每行都会累积一点偏移。
		float m_CachedRowStep = 0.0f;
		float m_CachedContentHeight = 0.0f;
		float m_CachedPixelScale = 0.0f;
		std::vector<int> m_vVisualRowOfLine;
		std::vector<STextColorSplit> m_vColorSplits;
		std::vector<SCodeLine> m_vCodeLines;
		std::optional<SCodeLine> m_EditingLine;
		size_t m_EditingLineIndex = 0;
		std::vector<qm_cfg_editor::SIssueEntry> m_vIssues;
		bool m_ExecsItself = false;
		QmConsoleLanguage::CCfgFiles m_CfgFiles;
		std::string m_AnalyzedText;
		std::string m_AnalyzedPath;
		uint64_t m_AnalyzedRemoteRevision = 0;
		bool m_AnalyzedRemoteReady = false;
		std::optional<size_t> m_AnalyzedCursor;
		ColorRGBA m_AnalyzedAccent;
		ColorRGBA m_AnalyzedCodeText;
		ColorRGBA m_AnalyzedCodeSurface;
		bool m_LanguageDirty = true;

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
			m_History.Record({m_Editor.GetString(), m_Editor.GetLength()}, m_Editor.GetCursorOffset(),
				m_Editor.GetSelectionStart(), m_Editor.GetSelectionEnd());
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
			m_LanguageDirty = true;
		}
	};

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

	void ScanCfgFiles(SCfgEditorState &State, IStorage *pStorage)
	{
		State.m_vFiles.clear();
		State.m_vTree.clear();
		State.m_CfgFiles.Invalidate();
		State.m_LanguageDirty = true;
		if(EnsureCfgFolder(pStorage))
		{
			char aFolder[IO_MAX_PATH_LENGTH];
			pStorage->GetCompletePath(IStorage::TYPE_SAVE, qm_cfg_editor::CFG_FOLDER, aFolder, sizeof(aFolder));
			State.m_vTree = qm_cfg_editor::ScanCfgTree(aFolder);
		}
		std::unordered_set<std::string_view> Paths;
		for(const auto &Entry : State.m_vTree)
		{
			Paths.insert(Entry.m_Path);
			State.m_TreeRows.try_emplace(Entry.m_Path);
			if(!Entry.m_IsDirectory)
				State.m_vFiles.push_back(Entry.m_Path);
		}
		std::erase_if(State.m_TreeRows, [&Paths](const auto &Row) { return !Paths.contains(Row.first); });
		std::sort(State.m_vFiles.begin(), State.m_vFiles.end());
	}

	const std::string &FirstCfgFile(const SCfgEditorState &State)
	{
		const auto RootFile = std::find_if(State.m_vFiles.begin(), State.m_vFiles.end(), [](const std::string &Path) {
			return Path.find('/', Path.find('/') + 1) == std::string::npos;
		});
		return RootFile != State.m_vFiles.end() ? *RootFile : State.m_vFiles.front();
	}

	bool ReadCfgText(IStorage *pStorage, const std::string &Path, std::string &rText, bool &rHasBom);

	[[maybe_unused]] bool ReadCfgText(IStorage *pStorage, const std::string &Path, std::string &rText)
	{
		bool HasBom = false;
		return ReadCfgText(pStorage, Path, rText, HasBom);
	}

	bool ReadCfgText(IStorage *pStorage, const std::string &Path, std::string &rText, bool &rHasBom)
	{
		rText.clear();
		if(pStorage == nullptr || !qm_cfg_editor::IsOwnedCfgPath(Path))
			return false;
		void *pContent = nullptr;
		unsigned Size = 0;
		if(pStorage->ReadFileCheckedBounded(Path.c_str(), IStorage::TYPE_SAVE, &pContent, &Size, CFG_EDITOR_CAPACITY - 1 + 3) != IStorage::EReadFileResult::SUCCESS)
			return false;
		const char *pText = static_cast<const char *>(pContent);
		const std::string_view Text(pText, Size);
		const bool HasBom = Text.starts_with("\xef\xbb\xbf");
		const std::string_view Body = Text.substr(HasBom ? 3 : 0);
		std::string BodyText(Body);
		const bool Valid = BodyText.size() < CFG_EDITOR_CAPACITY && BodyText.find('\0') == std::string::npos &&
				   str_utf8_check(BodyText.c_str());
		if(Valid)
		{
			rText = std::move(BodyText);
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

	void LoadCfgDocument(SCfgEditorState &State, const std::string &Path, const std::string &Text, bool HasBom = false)
	{
		State.m_LoadedPath = Path;
		if(const size_t Slash = Path.rfind('/'); Slash != std::string::npos)
		{
			// 从文件向上展开祖先，直接跳转到子目录文件时也能在树上找到它。
			std::string_view Parent = std::string_view(Path).substr(0, Slash);
			while(!Parent.empty() && Parent != qm_cfg_editor::CFG_FOLDER)
			{
				const auto Folder = State.m_TreeRows.find(Parent);
				if(Folder != State.m_TreeRows.end())
					Folder->second.m_Expanded = true;
				Parent = Parent.substr(0, Parent.rfind('/'));
			}
			State.m_RootFolder.m_Expanded = true;
		}
		State.m_Editor.Set(Text.c_str());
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
		State.RecordEdit();
		State.m_LoadedHash = HashText(State.m_Editor.GetString());
		State.m_Dirty = false;
		State.m_Message.clear();
		State.m_MessageIsError = false;
		State.m_Completion.m_Open = false;
		State.m_LanguageDirty = true;
		State.m_CachedHash = 0;
		State.m_ExecScroll.Reset();
		State.m_EditorScroll.Reset();
	}

	bool OpenCfgDocument(SCfgEditorState &State, IStorage *pStorage, const std::string &Path)
	{
		std::string Text;
		bool HasBom = false;
		if(!ReadCfgText(pStorage, Path, Text, HasBom))
			return false;
		State.RememberView();
		LoadCfgDocument(State, Path, Text, HasBom);
		if(auto It = State.m_Views.find(Path); It != State.m_Views.end())
		{
			auto &View = It->second;
			if(View.m_Text == Text && View.m_Bom == HasBom)
			{
				State.m_Editor.SetCursorOffset(View.m_Cursor);
				State.m_Editor.SetSelection(View.m_Start, View.m_End);
				State.m_Editor.SetScrollOffsetY(View.m_Scroll);
				State.m_EditorScroll.SetScrollOffsetY(-View.m_Scroll);
				State.m_History = std::move(View.m_History);
			}
			State.m_Views.erase(It);
		}
		return true;
	}

	void SetMessage(SCfgEditorState &State, const char *pMessage, bool IsError)
	{
		State.m_Message = pMessage != nullptr ? pMessage : "";
		State.m_MessageIsError = IsError;
	}

	// 像素比例：TextRender 内部用「物理像素 / UI 像素」把字号与行距截断取整。
	float CurrentPixelScale(CUi *pUi, IGraphics *pGraphics)
	{
		if(pUi == nullptr || pGraphics == nullptr)
			return 1.0f;
		const float ScreenHeight = pUi->Screen()->h;
		const float GraphicsHeight = static_cast<float>(pGraphics->ScreenHeight());
		if(ScreenHeight > 0.0f && std::isfinite(ScreenHeight) && GraphicsHeight > 0.0f && std::isfinite(GraphicsHeight))
			return GraphicsHeight / ScreenHeight;
		return 1.0f;
	}

	// 重命名的唯一入口：树上双击改名与顶部标题改名都走这里，规则只有一份。
	bool CommitRename(SCfgEditorState &State, IStorage *pStorage, const std::string &OldPath, const char *pNewName)
	{
		const std::string_view Parent = std::string_view(OldPath).substr(0, OldPath.rfind('/'));
		const std::string NewPath = qm_cfg_editor::BuildCfgPath(pNewName != nullptr ? pNewName : "", Parent);
		if(!qm_cfg_editor::IsOwnedCfgPath(OldPath) || !qm_cfg_editor::IsOwnedCfgPath(NewPath))
		{
			SetMessage(State, Localize("Name must be a plain .cfg file name"), true);
			return false;
		}
		if(NewPath == OldPath)
			return true;
		if(pStorage != nullptr && (pStorage->FileExists(NewPath.c_str(), IStorage::TYPE_SAVE) ||
						  pStorage->FolderExists(NewPath.c_str(), IStorage::TYPE_SAVE)))
		{
			SetMessage(State, Localize("A cfg with that name already exists"), true);
			return false;
		}
		if(pStorage == nullptr || !pStorage->RenameFile(OldPath.c_str(), NewPath.c_str(), IStorage::TYPE_SAVE, false))
		{
			SetMessage(State, Localize("Cannot rename cfg file"), true);
			return false;
		}
		// 正在编辑的就是被改名的那份时，一起把文档路径换掉，避免下次保存又写回旧名。
		if(State.m_LoadedPath == OldPath)
		{
			State.m_LoadedPath = NewPath;
			State.m_CachedHash = 0;
			SetMessage(State, Localize("Renamed"), false);
		}
		ScanCfgFiles(State, pStorage);
		State.m_Views.erase(NewPath);
		if(auto View = State.m_Views.extract(OldPath); !View.empty())
		{
			View.key() = NewPath;
			State.m_Views.insert(std::move(View));
		}
		return true;
	}

	bool DeleteCfgFile(SCfgEditorState &State, IStorage *pStorage, const std::string &Path)
	{
		if(pStorage == nullptr || !qm_cfg_editor::IsOwnedCfgPath(Path) || !pStorage->RemoveFile(Path.c_str(), IStorage::TYPE_SAVE))
		{
			SetMessage(State, Localize("Cannot delete cfg file"), true);
			return false;
		}
		ScanCfgFiles(State, pStorage);
		State.m_Views.erase(Path);
		if(State.m_LoadedPath == Path)
		{
			if(!State.m_vFiles.empty())
			{
				const std::string &Next = FirstCfgFile(State);
				OpenCfgDocument(State, pStorage, Next);
			}
			else
			{
				LoadCfgDocument(State, "", "");
			}
		}
		SetMessage(State, Localize("Deleted"), false);
		return true;
	}

	const SCodeLine &CodeLine(const SCfgEditorState &State, size_t Index)
	{
		if(State.m_EditingLine && Index == State.m_EditingLineIndex)
			return *State.m_EditingLine;
		return State.m_vCodeLines[Index];
	}

	SCodeLine AnalyzeCodeLine(std::string_view Text, size_t Start, size_t Index, const QmConsoleSyntax::SSources &Sources,
		std::optional<size_t> Cursor = std::nullopt)
	{
		SCodeLine Line{Start, Text.size(), qm_cfg_editor::AnalyzeLine(Text, Index + 1, Sources, Cursor), {}};
		const std::string Terminated(Text);
		QmConsoleText::CRangeCursor Glyphs(Terminated.c_str());
		for(const auto &[Begin, End] : QmConsoleSyntaxUi::ErrorRanges(Line.m_Analysis.m_Syntax))
			Line.m_vGlyphRanges.push_back(Glyphs.Next(Terminated.c_str() + Begin, Terminated.c_str() + End));
		return Line;
	}

	ColorRGBA SyntaxColor(const QmConsoleSyntax::SToken &Token, ColorRGBA Accent, ColorRGBA BodyText, const QmConsoleAppearance::TNestingColors &NestingColors)
	{
		using QmConsoleSyntax::EToken;
		if(Token.m_NestingDepth > 0)
			return QmConsoleAppearance::NestingColor(NestingColors, Token.m_NestingDepth);
		switch(Token.m_Kind)
		{
		case EToken::COMMAND: return Accent;
		case EToken::KEY: return ui_token::color::WARNING;
		case EToken::PATH: return ui_token::color::SUCCESS;
		case EToken::STRING: return BodyText.WithMultipliedAlpha(ui_token::cfg_editor::STRING_ALPHA);
		case EToken::COMMENT: return BodyText.WithMultipliedAlpha(ui_token::cfg_editor::COMMENT_ALPHA);
		default: return BodyText;
		}
	}

	void RefreshLanguage(SCfgEditorState &State, const QmConsoleSyntax::SSources &Sources, uint64_t RemoteRevision,
		std::optional<size_t> Cursor, ColorRGBA Accent, ColorRGBA CodeText, ColorRGBA CodeSurface)
	{
		const std::string_view Text(State.m_Editor.GetString());
		const bool Rebuild = State.m_LanguageDirty || Text != State.m_AnalyzedText || State.m_LoadedPath != State.m_AnalyzedPath ||
				     RemoteRevision != State.m_AnalyzedRemoteRevision || Sources.m_RemoteReady != State.m_AnalyzedRemoteReady;
		if(!Rebuild && Cursor == State.m_AnalyzedCursor && Accent == State.m_AnalyzedAccent &&
			CodeText == State.m_AnalyzedCodeText && CodeSurface == State.m_AnalyzedCodeSurface)
			return;
		if(Rebuild)
		{
			State.m_vCodeLines.clear();
			for(size_t Start = 0;;)
			{
				const size_t End = Text.find('\n', Start);
				const auto Line = Text.substr(Start, End - Start);
				State.m_vCodeLines.push_back(AnalyzeCodeLine(Line, Start, State.m_vCodeLines.size(), Sources));
				if(End == std::string_view::npos)
					break;
				Start = End + 1;
			}
			State.m_vExecRefs = qm_cfg_editor::CollectExecRefs(Text);
			State.m_ExecsItself = qm_cfg_editor::ExecsItself(Text, State.m_LoadedPath);
		}
		if(Rebuild || Cursor != State.m_AnalyzedCursor)
		{
			State.m_EditingLine.reset();
			State.m_Completion.m_Open = false;
			if(Cursor)
			{
				const auto Line = std::upper_bound(State.m_vCodeLines.begin(), State.m_vCodeLines.end(), *Cursor,
							  [](size_t Offset, const SCodeLine &Item) { return Offset < Item.m_Start; }) -
						  1;
				const size_t Index = Line - State.m_vCodeLines.begin();
				State.m_EditingLineIndex = Index;
				State.m_EditingLine = AnalyzeCodeLine(Text.substr(Line->m_Start, Line->m_Length), Line->m_Start, Index, Sources, *Cursor - Line->m_Start);
				auto Context = std::move(State.m_EditingLine->m_Analysis.m_Syntax.m_Completion);
				Context.m_Replace.m_RawStart += Line->m_Start;
				Context.m_Replace.m_RawEnd += Line->m_Start;
				State.m_Completion.m_Open = !Context.m_Prefix.empty() && !Context.m_vCandidates.empty();
				State.m_Completion.m_Context = std::move(Context);
				State.m_Completion.m_Active = 0;
			}
		}
		State.m_vColorSplits.clear();
		State.m_vIssues.clear();
		const auto Terminal = QmConsoleAppearance::ResolvePalette(0, 100, {});
		const auto NestingColors = QmConsoleAppearance::ResolveNestingColors(
			{ui_token::color::SUCCESS, Terminal.m_aColors[QmConsoleAppearance::NUMBER], Accent,
				Terminal.m_aColors[QmConsoleAppearance::PARAMETER], ui_token::color::WARNING},
			ui_token::color::DANGER, CodeSurface);
		std::vector<STextColorSplit> vLayers;
		std::vector<STextColorSplit> vLineColors;
		for(size_t Index = 0; Index < State.m_vCodeLines.size(); ++Index)
		{
			const auto &Line = CodeLine(State, Index);
			const auto &Analysis = Line.m_Analysis;
			State.m_vIssues.insert(State.m_vIssues.end(), Analysis.m_vIssues.begin(), Analysis.m_vIssues.end());
			if(Line.m_Length == 0)
				continue;
			vLayers.clear();
			for(const auto &Token : Analysis.m_Syntax.m_vTokens)
			{
				const auto [Start, End] = Token.m_Range;
				vLayers.emplace_back(static_cast<int>(Start), static_cast<int>(End - Start), SyntaxColor(Token, Accent, CodeText, NestingColors));
			}
			QmConsoleSyntaxUi::AppendErrors(QmConsoleSyntaxUi::ErrorRanges(Analysis.m_Syntax), ui_token::color::DANGER, vLayers);
			const std::string LineText(Text.substr(Line.m_Start, Line.m_Length));
			QmConsoleText::ComposeColorSplits(LineText.c_str(), vLayers, vLineColors);
			QmConsoleSyntaxUi::AppendLineSplits(vLineColors, Line.m_Start, State.m_vColorSplits);
		}
		State.m_AnalyzedText = Text;
		State.m_AnalyzedPath = State.m_LoadedPath;
		State.m_AnalyzedRemoteRevision = RemoteRevision;
		State.m_AnalyzedRemoteReady = Sources.m_RemoteReady;
		State.m_AnalyzedCursor = Cursor;
		State.m_AnalyzedAccent = Accent;
		State.m_AnalyzedCodeText = CodeText;
		State.m_AnalyzedCodeSurface = CodeSurface;
		State.m_LanguageDirty = false;
	}

	void SelectCfgText(SCfgEditorState &State, CUi *pUi, size_t Start, size_t End)
	{
		State.m_Editor.SetCursorOffset(End);
		State.m_Editor.SetSelection(Start, End);
		pUi->SetActiveItem(&State.m_Editor);
		State.m_Completion = {};
		State.m_LanguageDirty = true;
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
		size_t NewStart = Start;
		size_t NewEnd = End;
		// 逆序调整偏移：后出现的缩进位置先处理，range-for 无法表达这个顺序。
		for(size_t Index = vStarts.size(); Index-- > 0;)
		{
			const size_t Pos = vStarts[Index];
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

	void OpenBindPopup(CMenus *pMenus, const CBindSlot &Slot, const std::function<void(const CBindSlot &, const char *)> *pApplyBind, const std::string &DefaultCommand)
	{
		g_BindCfgPopup.m_pMenus = pMenus;
		g_BindCfgPopup.m_ApplyBind = pApplyBind != nullptr ? *pApplyBind : std::function<void(const CBindSlot &, const char *)>();
		g_BindCfgPopup.m_Slot = Slot;
		g_BindCfgPopup.m_Command.Set(DefaultCommand.c_str());
		g_BindCfgPopup.m_PendingOpen = true;
	}
} // namespace

bool qm_cfg_editor_ui::HandleInput(CGameClient &GameClient, const IInput::CEvent &Event)
{
	if(!GameClient.Ui()->Enabled() || GameClient.Ui()->IsPopupOpen())
		return false;

	auto &State = CfgEditorState();
	auto &Input = *GameClient.Input();
	if((Event.m_Flags & IInput::FLAG_TEXT) && State.m_Editor.IsActive() && !State.m_LoadedPath.empty() &&
		!Input.HasComposition() && str_comp(Event.m_aText, "\"") == 0)
	{
		const auto Edit = qm_cfg_editor::ApplyQuotePair(State.m_Editor.GetString(), State.m_Editor.GetCursorOffset(),
			State.m_Editor.GetSelectionStart(), State.m_Editor.GetSelectionEnd(), State.m_Editor.GetMaxSize());
		if(Edit)
		{
			State.RecordEdit();
			State.m_Editor.Set(Edit->m_Text.c_str());
			State.m_Editor.SetCursorOffset(Edit->m_Cursor);
			State.m_Completion.m_Open = false;
			State.m_LanguageDirty = true;
			return true;
		}
	}
	if(!(Event.m_Flags & IInput::FLAG_PRESS) || Input.HasComposition())
		return false;

	const bool ToolActive = State.m_Find.IsActive() || State.m_Replace.IsActive() || State.m_Line.IsActive();
	if((!State.m_Editor.IsActive() && !ToolActive) || State.m_LoadedPath.empty())
		return false;
	if(State.m_Tool != 0 && Event.m_Key == KEY_ESCAPE)
	{
		State.m_Tool = 0;
		SelectCfgText(State, GameClient.Ui(), State.m_Editor.GetSelectionStart(), State.m_Editor.GetSelectionEnd());
		return true;
	}
	if(Event.m_Key == KEY_F3)
	{
		State.m_FindDirection = Input.ShiftIsPressed() ? -1 : 1;
		return true;
	}
	if(Input.ModifierIsPressed() && !Input.AltIsPressed())
	{
		if(Event.m_Key == KEY_F || Event.m_Key == KEY_H || Event.m_Key == KEY_G)
		{
			State.m_Tool = Event.m_Key == KEY_F ? 1 : Event.m_Key == KEY_H ? 2 :
											 3;
			State.m_FocusTool = true;
			State.m_Completion.m_Open = false;
			return true;
		}
		if(Event.m_Key == KEY_SLASH && !ToolActive)
		{
			State.RecordEdit();
			ToggleCfgComment(State, GameClient.Ui());
			return true;
		}
		if(!ToolActive && (Event.m_Key == KEY_Z || Event.m_Key == KEY_Y))
		{
			State.Step(Event.m_Key == KEY_Y || Input.ShiftIsPressed());
			return true;
		}
		if(Event.m_Key == KEY_S && !Input.ShiftIsPressed())
		{
			State.m_SaveRequested = true;
			return true;
		}
	}
	if(ToolActive)
		return false;
	if(Event.m_Key != KEY_TAB && Event.m_Key != KEY_RETURN && Event.m_Key != KEY_KP_ENTER &&
		Event.m_Key != KEY_UP && Event.m_Key != KEY_DOWN && Event.m_Key != KEY_ESCAPE)
		return false;
	if(State.m_Editor.HasSelection() || Input.HasComposition() || Input.ModifierIsPressed() || Input.AltIsPressed())
		return false;

	// CUi::OnInput 会先把 Enter 交给 CLineInput，浮层必须提前处理。
	const auto Sources = QmConsoleLanguage::Sources(*GameClient.Console(), *GameClient.ConfigManager(),
		Input, *GameClient.Client(), *GameClient.Storage(), State.m_CfgFiles);
	const auto Revision = GameClient.m_GameConsole.RemoteCommandsRevision();
	RefreshLanguage(State, Sources, Revision, State.m_Editor.GetCursorOffset(),
		State.m_AnalyzedAccent, State.m_AnalyzedCodeText, State.m_AnalyzedCodeSurface);
	auto &Completion = State.m_Completion;
	if(!Completion.m_Open)
		return false;

	const auto &vCandidates = Completion.m_Context.m_vCandidates;
	const int Count = static_cast<int>(vCandidates.size());
	if(Event.m_Key == KEY_UP || Event.m_Key == KEY_DOWN)
	{
		Completion.m_Active = (Completion.m_Active + (Event.m_Key == KEY_DOWN ? 1 : Count - 1)) % Count;
		return true;
	}
	if(Event.m_Key != KEY_ESCAPE)
	{
		const auto Edit = QmConsoleSyntax::ApplyCompletion(State.m_Editor.GetString(), Completion.m_Context,
			vCandidates[Completion.m_Active], Sources, State.m_Editor.GetMaxSize());
		if(Edit)
		{
			State.RecordEdit();
			State.m_Editor.Set(Edit->m_Text.c_str());
			State.m_Editor.SetCursorOffset(Edit->m_Cursor);
			State.m_Editor.SelectNothing();
			RefreshLanguage(State, Sources, Revision, Edit->m_Cursor,
				State.m_AnalyzedAccent, State.m_AnalyzedCodeText, State.m_AnalyzedCodeSurface);
		}
	}
	Completion.m_Open = false;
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
	const auto Sources = QmConsoleLanguage::Sources(*pConsole, *ConfigManager(), *pInput, *Client(), *pStorage, State.m_CfgFiles);
	const auto RemoteRevision = GameClient()->m_GameConsole.RemoteCommandsRevision();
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

	if(!State.m_Initialized)
	{
		ScanCfgFiles(State, pStorage);
		if(!State.m_vFiles.empty())
		{
			const std::string &Path = FirstCfgFile(State);
			OpenCfgDocument(State, pStorage, Path);
		}
		else
		{
			// 目录里还没有文件：把示例脚本真正落盘，再打开它。
			// 只在内存里摆一份示例正文的话，左侧文件树里根本没有这一项 ——
			// 实机看到的就是「我正在编辑一个树上不存在的文件」（文件栏一片空）。
			const std::string Path = std::string(qm_cfg_editor::CFG_FOLDER) + "/keys.cfg";
			const char *pTemplate =
				"// cfg 之间可以互相 exec：一个文件就是一段可嵌套的按键脚本。\n"
				"// 例子：bind h \"exec qm_bind/hammer.cfg\"\n";
			LoadCfgDocument(State, Path, pTemplate);
			if(EnsureCfgFolder(pStorage) && qm_bind_workshop::SaveCfgFile(*pStorage, Path.c_str(), pTemplate))
			{
				ScanCfgFiles(State, pStorage);
				State.m_LoadedHash = HashText(State.m_Editor.GetString());
				State.m_Dirty = false;
			}
			else
			{
				// 落盘失败（只读目录等）：仍按未保存的新文件处理，保存时再报错。
				State.m_Dirty = true;
			}
		}
		State.m_Initialized = true;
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
	static const char s_RootPathTooltipId = 0;
	static CUi::SConfirmPopupContext s_DeleteConfirm;
	static std::string s_DeletePath;
	static std::optional<std::string> s_RenameName;

	// 改名和删除共用一个确认入口：先收集当前按键绑定和其它 cfg 中对目标文件的引用，
	// 让玩家在会破坏嵌套关系时仍能明确决定是否继续。
	const auto RequestFileChange = [&](const std::string &Path, const char *pNewName) {
		const size_t Slash = Path.rfind('/');
		const std::string Parent = Slash == std::string::npos ? std::string(qm_cfg_editor::CFG_FOLDER) : Path.substr(0, Slash);
		const std::string NewPath = pNewName != nullptr ? qm_cfg_editor::BuildCfgPath(pNewName, Parent) : std::string();
		if(pNewName != nullptr &&
			(NewPath.empty() || NewPath == Path ||
				(pStorage != nullptr && (pStorage->FileExists(NewPath.c_str(), IStorage::TYPE_SAVE) ||
								pStorage->FolderExists(NewPath.c_str(), IStorage::TYPE_SAVE)))))
		{
			CommitRename(State, pStorage, Path, pNewName);
			return;
		}

		std::string References;
		size_t Omitted = 0;
		const auto AddReference = [&](const std::string &Name) {
			if(References.size() + Name.size() >= 640)
			{
				++Omitted;
				return;
			}
			References += "\n";
			References += Name;
		};
		auto &Binds = GameClient()->m_Binds;
		for(int Modifier = 0; Modifier < KeyModifier::COMBINATION_COUNT; ++Modifier)
		{
			for(int Key = KEY_FIRST + 1; Key < KEY_LAST; ++Key)
			{
				const char *pBind = Binds.Get(Key, Modifier);
				if(pBind == nullptr || pBind[0] == '\0' || !qm_cfg_editor::ReferencesCfgPath(pBind, Path))
					continue;
				char aKey[64];
				Binds.GetKeyBindName(Key, Modifier, aKey, sizeof(aKey));
				AddReference(aKey);
			}
		}
		for(const std::string &Source : State.m_vFiles)
		{
			if(Source == Path)
				continue;
			std::string Text;
			if(ReadCfgText(pStorage, Source, Text) && qm_cfg_editor::ReferencesCfgPath(Text, Path))
				AddReference(Source);
		}

		if(pNewName != nullptr && References.empty() && Omitted == 0)
		{
			CommitRename(State, pStorage, Path, pNewName);
			return;
		}

		s_DeletePath = Path;
		s_RenameName = pNewName != nullptr ? std::optional<std::string>(pNewName) : std::nullopt;
		s_DeleteConfirm.Reset();
		s_DeleteConfirm.DefaultButtons();
		s_DeleteConfirm.m_Tone = CUi::SConfirmPopupContext::ETone::DANGER;
		str_copy(s_DeleteConfirm.m_aTitle, pNewName != nullptr ? Localize("Rename") : Localize("Delete cfg"));
		char aMessage[256];
		if(pNewName != nullptr)
			str_format(aMessage, sizeof(aMessage), "%s → %s", LeafName(Path).c_str(), pNewName);
		else
			str_format(aMessage, sizeof(aMessage), Localize("Delete %s? This cannot be undone."), LeafName(Path).c_str());
		std::string Message = aMessage;
		if(!References.empty() || Omitted > 0)
		{
			Message += "\n";
			Message += Localize("These references will stop working:");
			Message += References;
			if(Omitted > 0)
				Message += "\n(+" + std::to_string(Omitted) + ")";
		}
		str_copy(s_DeleteConfirm.m_aMessage, Message.c_str());
		Ui()->ShowPopupConfirm(Ui()->MouseX(), Ui()->MouseY(), &s_DeleteConfirm);
	};

	// ==== 左侧文件树：DDNet → qm_bind → 子目录与 cfg ====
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

	enum class EDocumentAction
	{
		OPEN,
		CREATE,
		REVERT,
	};
	static CUi::SConfirmPopupContext s_DiscardConfirm;
	static EDocumentAction s_PendingDocumentAction = EDocumentAction::OPEN;
	static std::string s_PendingDocumentPath;
	const auto ChangeDocument = [&](EDocumentAction Action, const std::string &Path) {
		if(Action == EDocumentAction::CREATE)
		{
			std::string Name = "new.cfg";
			std::string NewPath = qm_cfg_editor::BuildCfgPath(Name);
			for(int Index = 2;
				pStorage != nullptr && (pStorage->FileExists(NewPath.c_str(), IStorage::TYPE_SAVE) ||
							       pStorage->FolderExists(NewPath.c_str(), IStorage::TYPE_SAVE));
				++Index)
			{
				Name = "new" + std::to_string(Index) + ".cfg";
				NewPath = qm_cfg_editor::BuildCfgPath(Name);
			}
			if(pStorage == nullptr || !EnsureCfgFolder(pStorage) ||
				!qm_bind_workshop::SaveCfgFile(*pStorage, NewPath.c_str(), ""))
			{
				SetMessage(State, Localize("Cannot write cfg file"), true);
				return;
			}
			State.RememberView();
			LoadCfgDocument(State, NewPath, "");
			ScanCfgFiles(State, pStorage);
			// 新建后直接进入改名：玩家刚建的文件名几乎总要改。
			State.m_RenamePath = NewPath;
			ui_widget::BeginInlineEdit(&State.m_RenameEdit, Name.c_str());
			State.m_RootFolder.m_Expanded = true;
			return;
		}
		if(!OpenCfgDocument(State, pStorage, Path))
			SetMessage(State, Localize("That cfg file does not exist yet"), true);
	};
	const auto RequestDocument = [&](EDocumentAction Action, const std::string &Path = std::string()) {
		if(RenderOnly || (Action == EDocumentAction::OPEN && Path == State.m_LoadedPath))
			return;
		if(!State.IsDirty())
		{
			ChangeDocument(Action, Path);
			return;
		}
		s_PendingDocumentAction = Action;
		s_PendingDocumentPath = Path;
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
			ChangeDocument(s_PendingDocumentAction, s_PendingDocumentPath);
		s_DiscardConfirm.Reset();
		s_PendingDocumentPath.clear();
	}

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
			if(ui_widget::DoIconButton(Ctx, &State.m_NewButton, EQmIcon::PLUS, FONT_ICON_PLUS, 0, NewBtn, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL,
				   !RenderOnly, std::nullopt, true, nullptr, nullptr, -1.0f, std::nullopt))
				RequestDocument(EDocumentAction::CREATE);
			GameClient()->m_Tooltips.DoToolTip(&State.m_NewButton, &NewBtn, Localize("New cfg"));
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
			return s_TreeScroll.AddRect(*pRow);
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

		const auto RenderFolder = [&](SCfgTreeRow &Controls, const std::string_view Path, int Depth, bool IsRootFolder) {
			CUIRect FolderRow;
			if(!PlaceRow(&FolderRow))
				return;
			const float MaxIndent = std::max(0.0f, FolderRow.w - ChevronW - RowH * 2.0f);
			FolderRow.VSplitLeft(std::min(ChevronW * Depth, MaxIndent), nullptr, &FolderRow);
			CUIRect Chevron;
			FolderRow.VSplitLeft(ChevronW, &Chevron, &FolderRow);
			if(IsRootFolder)
			{
				CUIRect NewBtn;
				FolderRow.VSplitRight(RowH, &FolderRow, &NewBtn);
				if(ui_widget::DoIconButton(Ctx, &State.m_FolderNewButton, EQmIcon::PLUS, FONT_ICON_PLUS, 0, NewBtn, BUTTONFLAG_LEFT,
					   IGraphics::CORNER_ALL, !RenderOnly, std::nullopt, true, nullptr, nullptr, -1.0f, std::nullopt) &&
					!RenderOnly)
					RequestDocument(EDocumentAction::CREATE);
				GameClient()->m_Tooltips.DoToolTip(&State.m_FolderNewButton, &NewBtn, Localize("New cfg"));
			}
			const bool ChevronClicked = ui_widget::DoIconButton(Ctx, &Controls.m_Chevron, Controls.m_Expanded ? EQmIcon::CHEVRON_DOWN : EQmIcon::CHEVRON_RIGHT,
				Controls.m_Expanded ? FONT_ICON_CHEVRON_DOWN : FONT_ICON_CHEVRON_RIGHT, 0, Chevron, BUTTONFLAG_LEFT,
				IGraphics::CORNER_ALL, !RenderOnly, std::nullopt, true, nullptr, nullptr, -1.0f, std::nullopt);
			ui_widget::SListItemProps FolderProps;
			FolderProps.m_pLeadingIcon = Controls.m_Expanded ? FONT_ICON_FOLDER_OPEN : FONT_ICON_FOLDER;
			if((ui_widget::ListItem(Ctx, &Controls.m_Row, LeafName(Path).c_str(), FolderRow, FolderProps) || ChevronClicked) && !RenderOnly)
			{
				Controls.m_Expanded = !Controls.m_Expanded;
				if(!Controls.m_Expanded && State.m_RenamePath.size() > Path.size() &&
					State.m_RenamePath.starts_with(Path) && State.m_RenamePath[Path.size()] == '/')
				{
					Ui()->ReleaseActiveTextInput(&State.m_RenameEdit.m_Input);
					State.m_RenameEdit.m_Editing = false;
					State.m_RenamePath.clear();
				}
			}
		};
		RenderFolder(State.m_RootFolder, qm_cfg_editor::CFG_FOLDER, 0, true);

		std::string PendingRenamePath;
		if(State.m_RootFolder.m_Expanded)
		{
			int CollapsedDepth = 0;
			for(const auto &Entry : State.m_vTree)
			{
				if(CollapsedDepth != 0 && Entry.m_Depth > CollapsedDepth)
					continue;
				CollapsedDepth = 0;
				const std::string &Path = Entry.m_Path;
				SCfgTreeRow &Controls = State.m_TreeRows.at(Path);
				if(Entry.m_IsDirectory)
				{
					RenderFolder(Controls, Path, Entry.m_Depth, false);
					if(!Controls.m_Expanded)
						CollapsedDepth = Entry.m_Depth;
					continue;
				}
				CUIRect Row;
				if(!PlaceRow(&Row))
					continue;
				const char *pName = Path.c_str() + Path.rfind('/') + 1;
				const bool Selected = Path == State.m_LoadedPath;
				const bool Renaming = State.m_RenamePath == Path;

				CUIRect RowBody = Row;
				// 选中行左缘的强调条：它就是「当前正在编辑的是哪一个」的答案。
				// ListItem 的选中底是整行淡色，缩进之后左缘已经没有别的视觉锚点。
				if(Selected)
				{
					CUIRect Bar{Row.x, Row.y + Row.h * 0.22f, ui_token::cfg_editor::TREE_ACTIVE_BAR * Scale, Row.h * 0.56f};
					DrawRoundedSurface(Ui(), Bar, Accent, ColorRGBA(), Bar.w * 0.5f);
				}
				CUIRect RenameRect, DeleteRect;
				const bool RowHovered = !RenderOnly && Ui()->MouseInside(&Row);
				// 动作列只在真的会画按钮时才让位。无条件预留两格会把文件名压成
				// 「...」，窄栏里连自己正在编辑哪个文件都看不出来。
				const bool ShowActions = RowHovered || Selected;
				const float MaxIndent = std::max(0.0f, RowBody.w - RowH * (ShowActions ? 4.0f : 2.0f));
				RowBody.VSplitLeft(std::min(ChevronW * (Entry.m_Depth + 1), MaxIndent), nullptr, &RowBody);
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
					const ui_widget::EInlineEditResult RenameResult = ui_widget::InlineEditableLabel(Ctx, &State.m_RenameEdit, pName, RowBody, RenameOptions);
					if(RenameResult == ui_widget::EInlineEditResult::COMMITTED)
					{
						// 改名会刷新树，等遍历结束后再提交。
						PendingRenamePath = Path;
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
					if(ui_widget::ListItem(Ctx, &Controls.m_Row, pName, RowBody, Props) && !RenderOnly)
						RequestDocument(EDocumentAction::OPEN, Path);
					// 双击行名改名：和 VSCode 的「慢双击重命名」同一套手感。
					if(!RenderOnly && RowHovered && Ui()->MouseButtonClicked(0) && Ui()->DoDoubleClickLogic(&Controls.m_Row))
					{
						State.m_RenamePath = Path;
						ui_widget::BeginInlineEdit(&State.m_RenameEdit, pName);
					}
					if(ShowActions)
					{
						if(ui_widget::DoIconButton(Ctx, &Controls.m_Rename, EQmIcon::PENCIL, FONT_ICON_PENCIL, 0, RenameRect, BUTTONFLAG_LEFT,
							   IGraphics::CORNER_ALL, !RenderOnly, std::nullopt, true, nullptr, nullptr, -1.0f, std::nullopt) &&
							!RenderOnly)
						{
							State.m_RenamePath = Path;
							ui_widget::BeginInlineEdit(&State.m_RenameEdit, pName);
						}
						if(ui_widget::DoIconButton(Ctx, &Controls.m_Delete, EQmIcon::TRASH, FONT_ICON_TRASH, 0, DeleteRect, BUTTONFLAG_LEFT,
							   IGraphics::CORNER_ALL, !RenderOnly, std::nullopt, true, nullptr, nullptr, -1.0f, std::nullopt) &&
							!RenderOnly)
							RequestFileChange(Path, nullptr);
					}
					if(RowHovered)
					{
						GameClient()->m_Tooltips.DoToolTip(&Controls.m_Rename, &RenameRect, Localize("Rename"));
						GameClient()->m_Tooltips.DoToolTip(&Controls.m_Delete, &DeleteRect, Localize("Delete"));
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
		if(!PendingRenamePath.empty())
			RequestFileChange(PendingRenamePath, State.m_RenameEdit.m_Input.GetString());
	}

	// 删除确认结果：确认后按精确路径删，取消就什么也不做。
	if(s_DeleteConfirm.m_Result == CUi::SConfirmPopupContext::CONFIRMED)
	{
		s_DeleteConfirm.Reset();
		if(!s_DeletePath.empty())
		{
			if(s_RenameName)
				CommitRename(State, pStorage, s_DeletePath, s_RenameName->c_str());
			else
				DeleteCfgFile(State, pStorage, s_DeletePath);
		}
		s_DeletePath.clear();
		s_RenameName.reset();
	}
	else if(s_DeleteConfirm.m_Result == CUi::SConfirmPopupContext::CANCELED)
	{
		s_DeleteConfirm.Reset();
		s_DeletePath.clear();
		s_RenameName.reset();
	}

	// ==== 工具条：只读面包屑 + 双击改名的标题 + 胶囊/图标动作 ====
	bool RequestBindPopup = false;
	{
		CUIRect Inner = Toolbar;
		CUIRect SaveRect, RevertRect, RedoRect, UndoRect, FindRect, BindRect;
		const float BindWidth = std::min(Inner.w * 0.22f, Metrics.m_BodySize * 9.0f);
		Inner.VSplitRight(RowH, &Inner, &SaveRect);
		Inner.VSplitRight(Gap, &Inner, nullptr);
		Inner.VSplitRight(RowH, &Inner, &RevertRect);
		Inner.VSplitRight(Gap, &Inner, nullptr);
		Inner.VSplitRight(RowH, &Inner, &RedoRect);
		Inner.VSplitRight(Gap, &Inner, nullptr);
		Inner.VSplitRight(RowH, &Inner, &UndoRect);
		Inner.VSplitRight(Gap, &Inner, nullptr);
		Inner.VSplitRight(RowH, &Inner, &FindRect);
		Inner.VSplitRight(Gap, &Inner, nullptr);
		Inner.VSplitRight(BindWidth, &Inner, &BindRect);
		Inner.VSplitRight(Gap, &Inner, nullptr);

		// 面包屑显示完整目录层级，文件名由右侧标题单独编辑。
		const std::string Folder = State.m_LoadedPath.empty() ?
						   qm_cfg_editor::CFG_FOLDER :
						   State.m_LoadedPath.substr(0, State.m_LoadedPath.rfind('/'));
		char aRootName[96];
		str_format(aRootName, sizeof(aRootName), "%s", IsQmClientPortableBuild() ? Localize("DDNet (portable)") : Localize("DDNet"));
		std::string Breadcrumb = std::string(aRootName) + " / ";
		for(const char Character : Folder)
		{
			if(Character == '/')
				Breadcrumb += " / ";
			else
				Breadcrumb += Character;
		}
		Breadcrumb += " /";
		const float CrumbWidth = std::min(TextRender()->TextWidth(UiSize, Breadcrumb.c_str()) + Gap, Inner.w * 0.55f);
		CUIRect CrumbRect, TitleRect;
		Inner.VSplitLeft(CrumbWidth, &CrumbRect, &TitleRect);
		{
			CUIRect CrumbLabel = CrumbRect;
			CrumbLabel.VMargin(0.0f, &CrumbLabel);
			SLabelProperties CrumbProps;
			CrumbProps.m_MaxWidth = std::max(1.0f, CrumbLabel.w);
			CrumbProps.m_EllipsisAtEnd = true;
			TextRender()->TextColor(TextColor.WithMultipliedAlpha(0.66f));
			Ui()->DoLabel(&CrumbLabel, Breadcrumb.c_str(), UiSize, TEXTALIGN_ML, CrumbProps);
			TextRender()->TextColor(TextRender()->DefaultTextColor());
			char aFullPath[IO_MAX_PATH_LENGTH];
			pStorage->GetCompletePath(IStorage::TYPE_SAVE, Folder.c_str(), aFullPath, sizeof(aFullPath));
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
		const std::string LoadedLeaf = State.m_LoadedPath.empty() ? std::string(Localize("untitled.cfg")) : LeafName(State.m_LoadedPath);
		State.m_Dirty = HashText(State.m_Editor.GetString()) != State.m_LoadedHash;
		const ui_widget::EInlineEditResult TitleResult = ui_widget::InlineEditableLabel(Ctx, &State.m_TitleEdit, LoadedLeaf.c_str(), TitleRect, TitleOptions);
		if(TitleResult == ui_widget::EInlineEditResult::COMMITTED)
		{
			if(State.m_LoadedPath.empty())
				SetMessage(State, Localize("Save the file first"), true);
			else if(State.m_Dirty)
				SetMessage(State, Localize("Save before renaming"), true);
			else
				RequestFileChange(State.m_LoadedPath, State.m_TitleEdit.m_Input.GetString());
		}
		if(!RenderOnly && Ui()->MouseInside(&TitleRect))
			GameClient()->m_Tooltips.DoToolTip(&State.m_TitleEdit.m_Input, &TitleRect, Localize("Double-click to rename"));

		const bool HasDocument = !RenderOnly && !State.m_LoadedPath.empty();
		const bool CanSave = !RenderOnly && State.m_Dirty;
		const auto HistoryButton = [&](bool Redo, CButtonContainer &Button, const CUIRect &Rect,
						   EQmIcon Icon, const char *pIcon, const char *pLabel, const char *pShortcut) {
			if(ui_widget::DoIconButton(Ctx, &Button, Icon, pIcon, 0, Rect, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL,
				   HasDocument && State.m_History.CanStep(Redo), std::nullopt, false, nullptr, nullptr, -1.0f, std::nullopt))
				State.Step(Redo);
			char aTip[128];
			str_format(aTip, sizeof(aTip), "%s (%s)", pLabel, pShortcut);
			GameClient()->m_Tooltips.DoToolTip(&Button, &Rect, aTip);
		};
		HistoryButton(false, State.m_UndoButton, UndoRect, EQmIcon::UNDO, FONT_ICON_UNDO, Localize("Undo"), "Ctrl+Z");
		HistoryButton(true, State.m_RedoButton, RedoRect, EQmIcon::REDO, FONT_ICON_REDO, Localize("Redo"), "Ctrl+Shift+Z");
		if(ui_widget::DoIconButton(Ctx, &State.m_FindButton, EQmIcon::SEARCH, FONT_ICON_MAGNIFYING_GLASS, 0, FindRect,
			   BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, HasDocument, std::nullopt, false, nullptr, nullptr, -1.0f, std::nullopt))
		{
			State.m_Tool = 1;
			State.m_FocusTool = true;
		}
		GameClient()->m_Tooltips.DoToolTip(&State.m_FindButton, &FindRect, Localize("Search"));

		// 图标按钮的禁用态用「压暗」而不是红色斜线：斜线是「不可用/被禁止」的
		// 强语义，在没有改动时的「还原/保存」上会读成「这两个功能坏了」。
		if(ui_widget::DoIconButton(Ctx, &State.m_RevertButton, EQmIcon::ARROW_ROTATE_LEFT, FONT_ICON_ARROW_ROTATE_LEFT, 0, RevertRect, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, CanSave, std::nullopt, false, nullptr, nullptr, -1.0f, std::nullopt))
		{
			RequestDocument(EDocumentAction::REVERT, State.m_LoadedPath);
		}
		GameClient()->m_Tooltips.DoToolTip(&State.m_RevertButton, &RevertRect, Localize("Revert"));

		const auto SaveNow = [&](const char *pSuccessMessage) {
			const std::string Path = State.m_LoadedPath.empty() ? qm_cfg_editor::BuildCfgPath(LoadedLeaf) : State.m_LoadedPath;
			if(!qm_cfg_editor::IsOwnedCfgPath(Path))
			{
				SetMessage(State, Localize("Path must stay inside qm_bind/"), true);
				return false;
			}
			// 另存为一份新名字时，先确认没有同名文件，避免静默覆盖别人的脚本。
			if(State.m_LoadedPath.empty() && pStorage != nullptr && pStorage->FileExists(Path.c_str(), IStorage::TYPE_SAVE))
			{
				SetMessage(State, Localize("A cfg with that name already exists"), true);
				return false;
			}
			if(!State.m_LoadedPath.empty())
			{
				std::string DiskText;
				bool DiskHasBom = false;
				if(!ReadCfgText(pStorage, Path, DiskText, DiskHasBom) || DiskText != State.m_LoadedText || DiskHasBom != State.m_HasBom)
				{
					SetMessage(State, Localize("Cfg changed on disk. Revert before saving."), true);
					return false;
				}
			}
			std::string Content = State.m_HasBom ? "\xef\xbb\xbf" : "";
			Content += State.m_Editor.GetString();
			if(!EnsureCfgFolder(pStorage) || !qm_bind_workshop::SaveCfgFile(*pStorage, Path.c_str(), Content))
			{
				SetMessage(State, Localize("Cannot write cfg file"), true);
				return false;
			}
			State.m_LoadedPath = Path;
			State.m_LoadedText = State.m_Editor.GetString();
			State.m_LoadedHash = HashText(State.m_Editor.GetString());
			State.m_Dirty = false;
			ScanCfgFiles(State, pStorage);
			SetMessage(State, pSuccessMessage, false);
			return true;
		};

		const bool SaveClicked = ui_widget::DoIconButton(Ctx, &State.m_SaveButton, EQmIcon::CHECK, FONT_ICON_CHECK, 0,
			SaveRect, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, CanSave, std::nullopt, false, nullptr, nullptr, -1.0f, std::nullopt);
		const bool SaveRequested = HasDocument && State.m_SaveRequested;
		if(!RenderOnly)
			State.m_SaveRequested = false;
		if(CanSave && (SaveClicked || SaveRequested))
			SaveNow(Localize("Saved"));
		GameClient()->m_Tooltips.DoToolTip(&State.m_SaveButton, &SaveRect, Localize("Save (Ctrl+S)"));

		// 「绑定到该键」是文字动作，按胶囊按钮呈现（长条自动取胶囊端头），
		// 点开的是选键 + 写命令的二级面板。
		const bool SaveBeforeBinding = State.IsDirty();
		if(ui_widget::SecondaryButton(Ctx, &State.m_BindButton, SaveBeforeBinding ? Localize("Save and bind") : Localize("Bind to key"),
			   BindRect, !HasDocument))
			RequestBindPopup = !SaveBeforeBinding || SaveNow(Localize("Saved"));
		GameClient()->m_Tooltips.DoToolTip(&State.m_BindButton, &BindRect, Localize("Pick a key and edit the bind command"));
	}

	if(!State.m_LoadedPath.empty() && State.m_Tool != 0)
	{
		CUIRect ToolRow;
		Editor.HSplitTop(RowH, &ToolRow, &Editor);
		Editor.HSplitTop(Gap, nullptr, &Editor);
		const bool Jump = State.m_Tool == 3;
		const bool Replace = State.m_Tool == 2;
		CUIRect Primary;
		CUIRect Next;
		CUIRect One;
		CUIRect All;
		const float ButtonW = std::min(ToolRow.w * 0.19f, Metrics.m_BodySize * 8.0f);
		ToolRow.VSplitRight(ButtonW, &ToolRow, &Next);
		if(Replace)
		{
			ToolRow.VSplitRight(ButtonW, &ToolRow, &All);
			ToolRow.VSplitRight(ButtonW, &ToolRow, &One);
		}
		ToolRow.VSplitLeft(Replace ? ToolRow.w * 0.5f : ToolRow.w, &Primary, &ToolRow);
		CLineInput *pToolInput = Jump ? static_cast<CLineInput *>(&State.m_Line) : &State.m_Find;
		if(!RenderOnly && State.m_FocusTool)
		{
			Ui()->SetActiveItem(pToolInput);
			pToolInput->SelectAll();
			State.m_FocusTool = false;
		}
		ui_widget::SInputFieldOptions Options;
		Options.m_FontSize = UiSize;
		Options.m_pPlaceholder = Jump ? Localize("Line") : Localize("Search");
		Options.m_ReleaseFocusOnEnter = false;
		ui_widget::InputField(Ctx, pToolInput, Primary, Options);
		if(Replace)
		{
			Options.m_pPlaceholder = Localize("Replace");
			ui_widget::InputField(Ctx, &State.m_Replace, ToolRow, Options);
		}
		const bool Enter = !RenderOnly && pToolInput->IsActive() && Ui()->HotkeyPressed(CUi::HOTKEY_ENTER);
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
					State.RecordEdit();
					State.m_Editor.Set(Text.c_str());
					SelectCfgText(State, Ui(), First, First + Replacement.size());
				}
			}
		}
	}

	if(!RenderOnly && State.m_FindDirection != 0)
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
	// 行号 / 当前行高亮必须用「TextRender 实际步进」：绘制推进是
	// AlignedFontSize + AlignedLineSpacing（两项都按物理像素截断取整），
	// 拿 FontSize + LineSpacing 或包围盒高度差算都会逐行漂移。
	const float PixelScale = CurrentPixelScale(Ui(), Graphics());
	const float RowStep = qm_cfg_editor::RowStepFor(CodeSize, LineSpacing, PixelScale);
	const float LineHeight = qm_cfg_editor::LineHeightFor(CodeSize, PixelScale);
	State.m_CachedRowStep = RowStep;
	// TextRender 的字形墨迹在字框里并不对称，只按字框中心排会显得正文偏高。
	// 让引擎直接测量代表性字形（升部 + 降部）的可见边界，再反求字框起点。
	float VisualTop = 0.0f;
	float VisualBottom = LineHeight;
	STextSizeProperties InkMetrics;
	InkMetrics.m_pVisualTop = &VisualTop;
	InkMetrics.m_pVisualBottom = &VisualBottom;
	TextRender()->TextWidth(CodeSize, "Ag", -1, -1.0f, 0, InkMetrics);

	// 视觉行框的顶部仍从 VMargin 后开始，行号、当前行高亮和滚动都按它推进。
	const float RowOriginY = EditRect.y + ui_token::cfg_editor::EDITBOX_V_SPACING;
	const float RowContentInsetY = qm_cfg_editor::RowContentInsetFor(RowStep, LineHeight, VisualTop, VisualBottom);
	// 正文排版矩形从完整行中心对应的文字顶端开始；点击命中仍使用 EditRect，
	// 所以缩进只影响文字与光标，不会缩小整块编辑区的交互范围。
	const float TextOriginY = RowOriginY + RowContentInsetY;
	CUIRect TextRect = EditRect;
	TextRect.y += RowContentInsetY;
	TextRect.h = std::max(0.0f, TextRect.h - RowContentInsetY);

	// 编辑区底板：比面板沉一档的同一主题表面，描边与输入框同源。
	// 正文自身也夹进 Editor：行号槽与正文的裁剪、底板的圆角、输入框的裁剪
	// 三者必须同源，否则正文会从底板圆角外侧露出来（实机看到的背景溢出）。
	Ui()->ClipEnable(&Editor);
	DrawRoundedSurface(Ui(), Editor, CodeSurface, Theme.m_Border, ui_token::radius::BASE, ui_token::bind_studio::BORDER_WIDTH);
	DrawRoundedSurface(Ui(), Gutter, ResolveConfiguredControlSurface().WithMultipliedAlpha(0.55f), ColorRGBA(), ui_token::radius::BASE);
	Ui()->ClipDisable();

	if(!RenderOnly)
		State.RecordEdit();
	const bool Composing = State.m_Editor.IsActive() && pInput->HasComposition();
	const auto EditingCursor = State.m_Editor.IsActive() && !State.m_Editor.HasSelection() ?
					   std::optional<size_t>(State.m_Editor.GetCursorOffset()) :
					   std::nullopt;
	RefreshLanguage(State, Sources, RemoteRevision, EditingCursor, Accent, CodeText, CodeSurface);
	const uint64_t TextHash = HashText(State.m_Editor.GetString());
	if(TextHash != State.m_CachedHash || std::abs(EditRect.w - State.m_CachedLineWidth) > 0.5f ||
		std::abs(CodeSize - State.m_CachedFontSize) > 0.01f || std::abs(PixelScale - State.m_CachedPixelScale) > 0.001f)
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

		const STextBoundingBox DocumentBox = TextRender()->TextBoundingBox(
			CodeSize, pText, static_cast<int>(Length), std::max(1.0f, EditRect.w), LineSpacing);
		State.m_CachedContentHeight = std::max(RowStep, DocumentBox.m_H);
		State.m_CachedHash = TextHash;
		State.m_CachedLineWidth = EditRect.w;
		State.m_CachedFontSize = CodeSize;
		State.m_CachedPixelScale = PixelScale;
	}

	CUIRect EditorView = Editor;
	vec2 EditorScrollOffset;
	CScrollRegionParams EditorScrollParams = QmScrollRegionParamsForSize(EQmScrollSize::SMALL, Scale);
	EditorScrollParams.m_ScrollbarOverlay = true;
	EditorScrollParams.m_ScrollbarRevealSec = ui_token::list::SCROLLBAR_FADE.m_DurationSec;
	EditorScrollParams.m_ScrollbarSlide = ui_token::list::SCROLLBAR_SLIDE;
	EditorScrollParams.m_ScrollbarTrackInset = ui_token::radius::BASE;
	EditorScrollParams.m_WheelOwnerPriority = EUiWheelOwnerPriority::COMPOSITE_CONTROL;
	State.m_EditorScroll.Begin(&EditorView, &EditorScrollOffset, &EditorScrollParams);
	State.m_EditorScroll.SetContentHeightForNextFrame(State.m_CachedContentHeight);
	const float ManagedScrollY = -EditorScrollOffset.y;
	State.m_Editor.SetScrollOffsetY(ManagedScrollY);
	State.m_Editor.SetScrollOffsetYChange(0.0f);
	CUIRect DocumentRect{EditRect.x, TextOriginY + EditorScrollOffset.y, EditRect.w, State.m_CachedContentHeight};
	State.m_EditorScroll.AddRect(DocumentRect);

	size_t CaretLine = 1;
	size_t CaretColumn = 1;
	qm_cfg_editor::CaretLineColumn(State.m_Editor.GetString(), State.m_Editor.GetCursorOffset(), CaretLine, CaretColumn);

	// 当前行高亮：长文里一眼找到输入位置。
	if(CaretLine >= 1 && CaretLine <= State.m_vVisualRowOfLine.size())
	{
		const float ScrollY = State.m_Editor.GetScrollOffsetY();
		const float LineY = qm_cfg_editor::RowTopFor(RowOriginY, ScrollY, State.m_vVisualRowOfLine[CaretLine - 1], RowStep);
		CUIRect LineRect{Gutter.x, LineY, Editor.w, RowStep};
		DrawRoundedSurface(Ui(), LineRect, Accent.WithMultipliedAlpha(ui_token::cfg_editor::CURRENT_LINE_ALPHA), ColorRGBA(), ui_token::radius::TIGHT);
	}

	CUi::SEditBoxRenderOptions EditOptions;
	EditOptions.m_DrawBackground = false;
	EditOptions.m_ProcessInput = !RenderOnly;
	EditOptions.m_pHitRect = &EditRect;
	EditOptions.m_HandleMultilineWheel = false;
	std::vector<STextColorSplit> vCompositionColors;
	if(Composing)
	{
		const int At = static_cast<int>(State.m_Editor.GetCursorOffset());
		const int Length = pInput->GetCompositionLength();
		for(auto Split : State.m_vColorSplits)
		{
			const int End = Split.m_CharIndex + Split.m_Length;
			if(Split.m_CharIndex < At)
			{
				auto Before = Split;
				Before.m_Length = std::min(End, At) - Split.m_CharIndex;
				vCompositionColors.push_back(Before);
			}
			if(End > At)
			{
				Split.m_CharIndex = std::max(Split.m_CharIndex, At) + Length;
				Split.m_Length = End + Length - Split.m_CharIndex;
				vCompositionColors.push_back(Split);
			}
		}
	}
	EditOptions.m_pColorSplits = Composing ? &vCompositionColors : &State.m_vColorSplits;
	const float RenderedScrollY = State.m_Editor.GetScrollOffsetY();
	TextRender()->TextColor(CodeText);
	Ui()->DoEditBoxMultiLine(&State.m_Editor, &TextRect, CodeSize, LineSpacing, TEXTALIGN_TL, EditOptions);
	TextRender()->TextColor(TextRender()->DefaultTextColor());

	// 行号与正文共用同一条滚动偏移；有问题的行号标红。
	{
		// 本趟正文先绘制后推进滚动，装饰沿用实际绘制时的偏移。
		if(!Composing)
		{
			Ui()->ClipEnable(&EditRect);
			for(size_t Index = 0; Index < State.m_vCodeLines.size(); ++Index)
			{
				const auto &Line = CodeLine(State, Index);
				if(Line.m_vGlyphRanges.empty())
					continue;
				const int Row = State.m_vVisualRowOfLine[Index];
				const float Top = qm_cfg_editor::RowTopFor(TextOriginY, RenderedScrollY, Row, RowStep);
				const bool Last = Index + 1 == State.m_vVisualRowOfLine.size();
				const float Bottom = Last ? EditRect.y + EditRect.h :
							    qm_cfg_editor::RowTopFor(TextOriginY, RenderedScrollY, State.m_vVisualRowOfLine[Index + 1], RowStep);
				if(Bottom < EditRect.y || Top >= EditRect.y + EditRect.h)
					continue;
				const std::string Text = State.m_AnalyzedText.substr(Line.m_Start, Line.m_Length);
				CTextCursor Layout;
				Layout.SetPosition({EditRect.x, Top});
				Layout.m_FontSize = CodeSize;
				Layout.m_LineWidth = EditRect.w;
				Layout.m_LineSpacing = LineSpacing;
				QmConsoleUi::DrawDiagnosticUnderlines(*TextRender(), Layout, Text.c_str(), Line.m_vGlyphRanges, ui_token::color::DANGER, CurrentPixelScale(Ui(), Graphics()));
			}
			Ui()->ClipDisable();
		}
		Ui()->ClipEnable(&Gutter);
		for(size_t Index = 0; Index < State.m_vVisualRowOfLine.size(); ++Index)
		{
			// 行号与正文必须从同一个 TextRender 排版原点起算。DoLabel 会按自身包围盒
			// 再做一次垂直居中，和正文/光标的实际字框中心不是同一条基线。
			const float NumberY = qm_cfg_editor::RowTopFor(TextOriginY, RenderedScrollY, State.m_vVisualRowOfLine[Index], RowStep);
			if(NumberY + RowStep < Gutter.y || NumberY > Gutter.y + Gutter.h)
				continue;
			const bool HasIssue = !CodeLine(State, Index).m_Analysis.m_vIssues.empty();
			TextRender()->TextColor(HasIssue ? ui_token::color::DANGER : TextColor.WithMultipliedAlpha(ui_token::cfg_editor::GUTTER_ALPHA));
			char aNumber[16];
			str_format(aNumber, sizeof(aNumber), "%zu", Index + 1);
			const float NumberRight = Gutter.x + Gutter.w - ui_token::cfg_editor::GUTTER_PADDING * Scale;
			const float NumberWidth = TextRender()->TextWidth(CodeSize, aNumber);
			TextRender()->Text(NumberRight - NumberWidth, NumberY, CodeSize, aNumber);
			TextRender()->TextColor(TextRender()->DefaultTextColor());
		}
		Ui()->ClipDisable();
	}
	if(std::abs(State.m_Editor.GetScrollOffsetY() - ManagedScrollY) > 0.5f)
		State.m_EditorScroll.SetScrollOffsetY(-State.m_Editor.GetScrollOffsetY());
	State.m_EditorScroll.End();

	// ==== 补全浮层：正文之后绘制，才能用到渲染后的真实光标位置 ====
	if(State.m_Completion.m_Open && !RenderOnly && !Composing && !State.m_Completion.m_Context.m_vCandidates.empty())
	{
		const int Count = static_cast<int>(State.m_Completion.m_Context.m_vCandidates.size());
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
		const vec2 Mouse = Ui()->MousePos();
		const bool MouseMoved = Mouse != State.m_Completion.m_LastMousePosition;
		State.m_Completion.m_LastMousePosition = Mouse;
		const int FirstRow = State.m_Completion.m_Active >= VisibleRows ? State.m_Completion.m_Active - VisibleRows + 1 : 0;
		Ui()->ClipEnable(&Panel);
		for(int Row = 0; Row < VisibleRows; ++Row)
		{
			const int Index = FirstRow + Row;
			if(Index >= Count)
				break;
			CUIRect RowRect{Panel.x, Panel.y + CompRowH * static_cast<float>(Row), Panel.w, CompRowH};
			if(MouseMoved && Ui()->MouseInside(&RowRect))
				State.m_Completion.m_Active = Index;
			if(Index == State.m_Completion.m_Active)
				DrawRoundedSurface(Ui(), RowRect, Accent.WithMultipliedAlpha(0.22f), ColorRGBA(), ui_token::radius::TIGHT);
			CUIRect Label = RowRect;
			Label.VMargin(ui_token::cfg_editor::GUTTER_PADDING * Scale, &Label);
			SLabelProperties RowProps;
			RowProps.m_MaxWidth = std::max(1.0f, Label.w);
			RowProps.m_EllipsisAtEnd = true;
			TextRender()->TextColor(TextRender()->DefaultTextColor().WithMultipliedAlpha(Index == State.m_Completion.m_Active ? 1.0f : 0.8f));
			Ui()->DoLabel(&Label, State.m_Completion.m_Context.m_vCandidates[Index].c_str(), UiSize, TEXTALIGN_ML, RowProps);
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
			const std::string Message = Issue.m_Diagnostic ? QmConsoleLanguage::DiagnosticText(*Issue.m_Diagnostic) :
									 Localize(qm_cfg_editor::IssueMessage(Issue.m_Issue));
			if(ui_widget::ListItem(Ctx, &State.m_vIssueButtons[Index], Message.c_str(), Row, Props) && !RenderOnly)
			{
				const size_t Offset = CfgLineOffset(State.m_Editor.GetString(), Issue.m_Line);
				SelectCfgText(State, Ui(), Offset, Offset);
			}
			GameClient()->m_Tooltips.DoToolTipForRect(&State.m_vIssueButtons[Index], &Row, Message.c_str());
		}
		while(State.m_vExecRows.size() < State.m_vExecRefs.size())
			State.m_vExecRows.emplace_back();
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
			const std::string Target = qm_cfg_editor::ExecRefCfgPath(State.m_vExecRefs[Index].m_Path);
			const bool Owned = std::binary_search(State.m_vFiles.begin(), State.m_vFiles.end(), Target);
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
			const auto AtCaret = std::find_if(State.m_vIssues.begin(), State.m_vIssues.end(), [CaretLine](const auto &Issue) { return Issue.m_Line == CaretLine; });
			const qm_cfg_editor::SIssueEntry &Issue = AtCaret == State.m_vIssues.end() ? State.m_vIssues.front() : *AtCaret;
			const std::string Message = Issue.m_Diagnostic ? QmConsoleLanguage::DiagnosticText(*Issue.m_Diagnostic) :
									 Localize(qm_cfg_editor::IssueMessage(Issue.m_Issue));
			char aIssue[256];
			str_format(aIssue, sizeof(aIssue), "  ·  %s L%zu: %s", Localize("Problem"), Issue.m_Line, Message.c_str());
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
	if(g_BindCfgPopup.m_PendingOpen)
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

	const bool HasKey = pPopup->m_Slot.m_Key > 0 && pPopup->m_Slot.m_Key < KEY_LAST;
	const char *pExisting = HasKey ? pMenus->GameClient()->m_Binds.Get(pPopup->m_Slot) : "";
	const bool Replacing = pExisting != nullptr && pExisting[0] != '\0' && str_comp(pExisting, pPopup->m_Command.GetString()) != 0;
	if(Replacing)
	{
		SLabelProperties Props;
		Props.m_MaxWidth = std::max(1.0f, HintRow.w);
		Props.m_EllipsisAtEnd = true;
		pMenus->Ui()->DoLabel(&HintRow, pExisting, Metrics.m_SmallSize, TEXTALIGN_TL, Props);
		pMenus->GameClient()->m_Tooltips.DoToolTipForRect(&pPopup->m_ConfirmButton, &HintRow, pExisting);
	}
	else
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

	const bool HasCommand = !pPopup->m_Command.IsEmpty();
	const bool CanConfirm = Interactive && HasKey && HasCommand;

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
