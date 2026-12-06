/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_CONSOLE_H
#define GAME_CLIENT_COMPONENTS_CONSOLE_H

#include <base/lock.h>

#include <engine/console.h>
#include <engine/shared/ringbuffer.h>

#include <game/client/QmUi/QmConsoleScroll.h>
#include <game/client/QmUi/QmConsoleUi.h>
#include <game/client/component.h>
#include <game/client/components/qm_console_log_filter.h>
#include <game/client/components/qmclient/console_search_input.h>
#include <game/client/components/qmclient/console_search_results.h>
#include <game/client/components/qmclient/console_selection.h>
#include <game/client/components/qmclient/qm_chat_export_metadata.h>
#include <game/client/lineinput.h>
#include <game/client/ui.h>
#include <game/client/ui_scrollregion.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

enum
{
	CONSOLE_CLOSED,
	CONSOLE_OPENING,
	CONSOLE_OPEN,
	CONSOLE_CLOSING,
};

namespace QmConsoleCompletion
{
	inline void CollectSuggestion(int, const char *pText, void *pUser)
	{
		auto &vSuggestions = *static_cast<std::vector<std::string> *>(pUser);
		vSuggestions.emplace_back(pText);
	}

	// 远程指令仍在下发时，本地同版本的服务端指令表可以立即提供标准命令；
	// 下发完成后必须切回服务器清单，避免把服务器未注册的本地命令当成候选。
	inline bool ShouldAppendLocalCommandFallback(bool RemoteConsoleCompletion, bool UseTempRconCommands, bool ReceivingRconCommands)
	{
		return RemoteConsoleCompletion && UseTempRconCommands && ReceivingRconCommands;
	}

	inline void AppendMissingSuggestions(std::vector<std::string> &Target, const std::vector<std::string> &Fallback)
	{
		for(const std::string &Suggestion : Fallback)
		{
			const bool Exists = std::any_of(Target.begin(), Target.end(), [&](const std::string &Existing) {
				return str_comp_nocase(Existing.c_str(), Suggestion.c_str()) == 0;
			});
			if(!Exists)
				Target.push_back(Suggestion);
		}
	}

	struct SSuggestions
	{
		std::vector<std::string> m_vCommands;
		std::vector<std::string> m_vArguments;
	};

	template<typename FCollect>
	std::optional<SSuggestions> TryCollectSuggestions(const FCollect &Collect)
	try
	{
		std::optional<SSuggestions> Result(std::in_place);
		Collect(*Result);
		return Result;
	}
	catch(const std::bad_alloc &)
	{
		return std::nullopt;
	}
	catch(const std::length_error &)
	{
		return std::nullopt;
	}
}

class CConsoleLogger;
class CQmChatExportJob;

class CGameConsole : public CComponent
{
public:
	struct SColorSpan
	{
		int m_CharIndex;
		int m_Length;
		ColorRGBA m_Color;
	};

private:
	enum
	{
		TOOLBAR_ACTION_MOTION_COUNT = 10,
	};

	friend class CConsoleLogger;
	class CInstance
	{
	public:
		enum
		{
			LOG_FILTER_BUTTON_COUNT = 5,
		};

		// 单行日志的类别与筛选掩码见 qm_console_log_filter.h；顶栏按钮是多选，
		// 点亮哪些类别就显示哪些，全部点亮等价于不筛选。
		struct CBacklogEntry
		{
			float m_YOffset;
			int m_LineCount;
			ColorRGBA m_PrintColor;
			size_t m_Length;
			int m_LogCategory;
			int m_ExportId;
			bool m_ExportSelected;
			bool m_CommandEcho;
			bool m_ColorPreparationPending;
			uint64_t m_StreamerWordsRevision;
			char m_aText[1];
		};
		CStaticRingBuffer<CBacklogEntry, 1024 * 1024, CRingBufferBase::FLAG_RECYCLE> m_Backlog;
		CLock m_BacklogPendingLock;
		CStaticRingBuffer<CBacklogEntry, 1024 * 1024, CRingBufferBase::FLAG_RECYCLE> m_BacklogPending GUARDED_BY(m_BacklogPendingLock);
		std::unordered_map<int, std::vector<SColorSpan>> m_ColorSpansByExportId;
		std::unordered_map<int, std::vector<SColorSpan>> m_PendingColorSpansByExportId GUARDED_BY(m_BacklogPendingLock);
		// 聊天导出的身份与头像快照：随日志条目一起保存，导出时不再按当前名字反查皮肤。
		std::unordered_map<int, std::shared_ptr<const QmChatExport::SMetadata>> m_ChatMetadataByExportId;
		std::unordered_map<int, std::shared_ptr<const QmChatExport::SMetadata>> m_PendingChatMetadataByExportId GUARDED_BY(m_BacklogPendingLock);
		CStaticRingBuffer<char, 64 * 1024, CRingBufferBase::FLAG_RECYCLE> m_History;
		char *m_pHistoryEntry;

		CLineInputBuffered<IConsole::CMDLINE_LENGTH> m_Input;
		const char *m_pName;
		int m_Type;
		int m_BacklogCurLine = 0;
		int m_BacklogLastActiveLine = -1;
		int m_LinesRendered = 0;
		// 顶栏筛选是多选掩码，见 qm_console_log_filter.h
		int m_LogFilterMask = QM_CONSOLE_LOG_CATEGORY_ALL;
		QmConsoleUi::CFilterContentMotion m_FilterContentMotion;
		int m_ChatExportPreviousFilterMask = QM_CONSOLE_LOG_CATEGORY_ALL;
		int m_NextExportId = 1;
		int m_ChatExportAnchorId = -1;
		bool m_ChatExportMode = false;
		std::shared_ptr<CQmChatExportJob> m_pChatExportJob;

		STextBoundingBox m_BoundingBox = {0.0f, 0.0f, 0.0f, 0.0f};
		// 当前实例最近一次排版使用的字号；本地/远程各自记录，
		// 字号设置变化或切换控制台时按需重排各自日志。
		float m_LastFontSize = -1.0f;

		bool m_MouseIsPress = false;
		vec2 m_MousePress = vec2(0.0f, 0.0f);
		vec2 m_MouseRelease = vec2(0.0f, 0.0f);
		CQmConsoleSelection m_Selection;
		CQmConsoleCaretMotion m_LogCaretMotion;
		int m_NewLineCounter = 0;
		bool m_ScrollbarDragging = false;
		float m_ScrollbarDragOffset = 0.0f;
		int m_TotalBacklogLines = 0;
		mutable bool m_TotalBacklogLinesValid = false;

		CGameConsole *m_pGameConsole;
		// 日志滚动态跟着实例走（本地 / 远程各一份），不再用按类型索引的文件级静态数组。
		CQmConsoleScrollRuntime m_Scroll;

		char m_aCompletionBuffer[IConsole::CMDLINE_LENGTH];
		int m_CompletionChosen;
		char m_aCompletionBufferArgument[IConsole::CMDLINE_LENGTH];
		int m_CompletionChosenArgument;
		int m_CompletionFlagmask;
		float m_CompletionRenderOffset;
		float m_CompletionRenderOffsetChange;
		int m_CompletionArgumentPosition;
		int m_CompletionCommandStart = 0;
		int m_CompletionCommandEnd = 0;

		char m_aUser[64];
		bool m_UserGot;
		bool m_UsernameReq;

		struct SCommandHint
		{
			std::string m_Name;
			std::string m_Help;
			std::string m_Params;
		};
		std::optional<SCommandHint> m_CommandHint;
		bool m_CommandHintCopyFailed = false;

		bool m_CompletionDirty;
		bool m_QueueResetAnimation;
		std::vector<std::string> m_vCommandSuggestions;
		std::vector<std::string> m_vArgumentSuggestions;

		CQmConsoleSearchInput m_SearchInput;
		mutable QmConsoleSearch::CResults<IConsole::CMDLINE_LENGTH> m_SearchResults;

		CInstance(int t);
		void Init(CGameConsole *pGameConsole);

		void ClearBacklog() REQUIRES(!m_BacklogPendingLock);
		void UpdateBacklogTextAttributes();
		void PumpBacklogPending() REQUIRES(!m_BacklogPendingLock);
		void ClearHistory();
		void Reset();

		void ExecuteLine(const char *pLine);

		bool OnInput(const IInput::CEvent &Event);
		void PrintLine(const char *pLine, int Len, ColorRGBA PrintColor, const SColorSpan *pColorSpans = nullptr, size_t NumColorSpans = 0, std::shared_ptr<const QmChatExport::SMetadata> pChatMetadata = nullptr, bool CommandEcho = false) REQUIRES(!m_BacklogPendingLock);
		int GetLinesToScroll(int Direction, int LinesToScroll);
		void ScrollToCenter(int StartLine, int EndLine);
		void Dump() REQUIRES(!m_BacklogPendingLock);
		void SetChatExportMode(bool Enable) REQUIRES(!m_BacklogPendingLock);
		void ClearChatExportSelection();
		void SelectAllChatExportable() REQUIRES(!m_BacklogPendingLock);
		int SelectedChatExportCount();
		bool IsChatExportableEntry(const CBacklogEntry *pEntry) const;
		void ToggleChatExportEntry(CBacklogEntry *pEntry, bool RangeSelect);
		bool ExportSelectedChat() REQUIRES(!m_BacklogPendingLock);
		void UpdateChatExport();
		void CancelChatExport();

		const char *GetString() const { return m_Input.GetString(); }
		/**
		 * Gets the command at the current cursor including trailing spaces.
		 * Commands are split by semicolons.
		 *
		 * So if the current console input is for example "hello; world ;foo"
		 *                                                        ^
		 *                   and the cursor is here  -------------/
		 * The result would be "world "
		 *
		 * @param pInput the console input line
		 * @param aCmd the command the cursor is at
		 */
		void GetCommand(const char *pInput, char (&aCmd)[IConsole::CMDLINE_LENGTH]);

		void UpdateEntryTextAttributes(CBacklogEntry *pEntry) const;
		QmConsoleUi::SLogTextLayout BacklogTextLayout() const;
		float FontSize() const;
		bool ParseEntryColors(const CBacklogEntry *pEntry) const;
		CQmConsoleSelection::CPosition SelectionPositionAt(vec2 Position, float LogBottom, float LineHeight);
		bool BuildSelectionText(std::string &Result);

		bool IsInputHidden() const;
		bool UpdateCompletionSuggestions();
		void UpdateCommandHint();
		void UpdateInputState(bool ResetCompletion);

		/** 顶栏筛选按钮对应的日志类别位；下标即按钮顺序。 */
		static int LogFilterCategoryForButton(int ButtonIndex);

	private:
		void SetLogFilterMask(int Mask);
		bool MatchesLogFilter(const CBacklogEntry *pEntry) const;
		void SetSearching(bool Searching);
		void ClearSearch();
		void UpdateSearch();
		int TotalBacklogLines();
		void InvalidateTotalBacklogLines();

		friend class CGameConsole;
	};

	class IConsole *m_pConsole;
	CConsoleLogger *m_pConsoleLogger = nullptr;

	CInstance m_LocalConsole;
	CInstance m_RemoteConsole;

	CInstance *ConsoleForType(int ConsoleType);
	CInstance *CurrentConsole();

	int m_ConsoleType;
	int m_ConsoleState;
	float m_StateChangeEnd;
	float m_StateChangeDuration;
	// 下拉/收回弹簧轨道的关闭兜底截止时刻（time_get）：轨道异常不收敛时强制收起。
	int64_t m_ConsoleSlideDeadline = 0;

	bool m_WantsSelectionCopy = false;
	bool m_LocalConsoleFullscreen = false;
	SPopupMenuId m_SettingsPopupId;
	CScrollRegion m_SettingsScrollRegion;
	CButtonContainer m_SettingsCloseButton;
	void OpenSettings();
	static CUi::EPopupMenuFunctionResult PopupSettings(void *pContext, CUIRect View, bool Active);
	CUi::CTouchState m_TouchState;
	vec2 m_ButtonPressPosition = vec2(0.0f, 0.0f);
	QmConsoleUi::CToolbarPresenceMotion<CInstance::LOG_FILTER_BUTTON_COUNT> m_ToolbarFilterMotion;
	QmConsoleUi::CToolbarPresenceMotion<TOOLBAR_ACTION_MOTION_COUNT> m_ToolbarActionMotion;
	QmConsoleUi::CToolbarPresenceMotion<1> m_HeaderPresenceMotion;

	// 主页右下角终端按钮：主页每帧登记矩形，控制台在自己的输入趟用同一份几何
	// 判定开合，因此打开/关闭动画期间也能被同一次点击折返。
	struct SStartMenuToggleHit
	{
		const void *m_pButtonId = nullptr;
		CUIRect m_Rect = {};
		uint64_t m_Frame = 0;
		bool m_Valid = false;
	};
	SStartMenuToggleHit m_StartMenuToggle;
	QmConsoleUi::CStartMenuTogglePress m_StartMenuTogglePress;
	bool m_StartMenuToggleHovered = false;
	void UpdateStartMenuToggle();

	bool DoButton(const CUIRect &Rect, const char *pIcon, vec2 MousePosition, bool Released);

	static constexpr ColorRGBA ms_SearchHighlightColor = ColorRGBA(1.0f, 0.0f, 0.0f, 1.0f);
	static constexpr ColorRGBA ms_SearchSelectedColor = ColorRGBA(1.0f, 1.0f, 0.0f, 1.0f);

	int PossibleMaps(const char *pStr, IConsole::FPossibleCallback pfnCallback = IConsole::EmptyPossibleCommandCallback, void *pUser = nullptr);
	void PossibleSettings(const char *pStr, int FlagMask, IConsole::FPossibleCallback pfnCallback, void *pUser);

	static void PossibleCommandsRenderCallback(int Index, const char *pStr, void *pUser);
	static void ConToggleLocalConsole(IConsole::IResult *pResult, void *pUserData);
	static void ConLocalConsoleSettings(IConsole::IResult *pResult, void *pUserData);
	static void ConToggleRemoteConsole(IConsole::IResult *pResult, void *pUserData);
	static void ConClearLocalConsole(IConsole::IResult *pResult, void *pUserData);
	static void ConClearRemoteConsole(IConsole::IResult *pResult, void *pUserData);
	static void ConDumpLocalConsole(IConsole::IResult *pResult, void *pUserData);
	static void ConDumpRemoteConsole(IConsole::IResult *pResult, void *pUserData);
	static void ConConsolePageUp(IConsole::IResult *pResult, void *pUserData);
	static void ConConsolePageDown(IConsole::IResult *pResult, void *pUserData);
	static void ConConsolePageTop(IConsole::IResult *pResult, void *pUserData);
	static void ConConsolePageBottom(IConsole::IResult *pResult, void *pUserData);
	static void ConchainConsoleOutputLevel(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);

public:
	enum
	{
		CONSOLETYPE_LOCAL = 0,
		CONSOLETYPE_REMOTE,
		NUM_CONSOLETYPES
	};

	CGameConsole();
	~CGameConsole() override;
	int Sizeof() const override { return sizeof(*this); }

	void PrintLine(int Type, const char *pLine);
	void PrintLineWithColorSpans(int Level, const char *pFrom, const char *pLine, ColorRGBA PrintColor, const SColorSpan *pColorSpans, size_t NumColorSpans, std::shared_ptr<const QmChatExport::SMetadata> pChatMetadata = nullptr);
	void RequireUsername(bool UsernameReq);

	void OnStateChange(int NewState, int OldState) override;
	void OnConsoleInit() override;
	void OnInit() override;
	void OnReset() override;
	void OnRender() override;
	void OnMessage(int MsgType, void *pRawMsg) override;
	bool OnInput(const IInput::CEvent &Event) override;
	bool OnCursorMove(float x, float y, IInput::ECursorType CursorType) override;
	void Prompt(char (&aPrompt)[32]);

	void Toggle(int Type);
	bool ConsoleSettingsOpen() const { return Ui()->IsPopupOpen(&m_SettingsPopupId); }
	bool IsActive() const { return m_ConsoleState != CONSOLE_CLOSED; }
	bool IsClosing() const { return m_ConsoleState == CONSOLE_CLOSING; }
	void RegisterStartMenuToggle(const void *pButtonId, const CUIRect &Rect);
	bool StartMenuToggleHovered() const { return m_StartMenuToggleHovered; }

	void ForceUpdateRemoteCompletionSuggestions();
};
#endif
