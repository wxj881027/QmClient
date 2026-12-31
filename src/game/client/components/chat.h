/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_CHAT_H
#define GAME_CLIENT_COMPONENTS_CHAT_H
#include <base/system.h>

#include <engine/console.h>
#include <engine/shared/config.h>
#include <engine/shared/protocol.h>
#include <engine/shared/ringbuffer.h>

#include <generated/protocol7.h>

#include <game/client/QmUi/QmScroll.h>
#include <game/client/component.h>
#include <game/client/components/qmclient/chat_command_hud.h>
#include <game/client/components/qmclient/chat_emoji.h>
#include <game/client/components/qmclient/chat_emoji_hud.h>
#include <game/client/components/qmclient/chat_history.h>
#include <game/client/components/qmclient/chat_history_layout.h>
#include <game/client/components/qmclient/chat_translate_button.h>
#include <game/client/components/qmclient/chat_translation_notes.h>
#include <game/client/components/qmclient/hud_notifications/hud_notifications.h>
#include <game/client/components/qmclient/pending_chat_messages.h>
#include <game/client/components/qmclient/public_word_filter.h>
#include <game/client/components/qmclient/qm_chat_export_metadata.h>
#include <game/client/components/qmclient/qm_chat_log_jobs.h>
#include <game/client/components/qmclient/qm_chat_text_layout.h>
#include <game/client/components/qmclient/qm_title_badge.h>
#include <game/client/components/qmclient/sponsor_chat_render.h>
#include <game/client/components/qmclient/translate/translate_jobs.h>
#include <game/client/components/qmclient/translate/translate_ui_popup.h>
#include <game/client/components/qmclient/word_filter_list.h>
#include <game/client/lineinput.h>
#include <game/client/render.h>
#include <game/client/ui.h>
#include <game/client/ui_scrollregion.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

constexpr auto SAVES_FILE = "ddnet-saves.txt";

struct SQmFocusModeDecisions;

class CChat : public CComponent
{
public:
	// SENT/QUEUED 表示消息已接纳；HANDLED 仅表示其他入口已处理，不能当作原文已发送。
	enum class EChatSendResult
	{
		REJECTED,
		SENT,
		QUEUED,
		HANDLED,
	};

	// 敏感登录命令绕过可持久化的普通消息入口，也不进入翻译队列。
	template<typename TSendSensitive, typename TSendOrdinary>
	static EChatSendResult DispatchChatMessage(const char *pLine, TSendSensitive &&SendSensitive, TSendOrdinary &&SendOrdinary)
	{
		if(pLine == nullptr || pLine[0] == '\0')
			return EChatSendResult::REJECTED;
		if(IsSensitiveChatCommand(pLine))
			return SendSensitive() ? EChatSendResult::SENT : EChatSendResult::REJECTED;
		return SendOrdinary();
	}

	// 与实际发送共用额度预留策略，时间由调用者提供，便于验证限流边界与恢复。
	static EChatSendResult ReserveChatMessage(int64_t LastSend, int64_t Now, int64_t Frequency, int &PendingCount)
	{
		return static_cast<EChatSendResult>(CPendingChatMessages::Reserve(LastSend, Now, Frequency, PendingCount));
	}

	enum
	{
		// client IDs for special messages
		CLIENT_MSG = -2,
		SERVER_MSG = -1,
	};

	enum class EBlockWordsAction
	{
		REPLACE = 0,
		HIDE_MESSAGE = 1,
	};

	enum class EPresentationState
	{
		ENTERING,
		VISIBLE,
		EXITING,
		COLLAPSED,
	};

	struct SPresentationState
	{
		int64_t m_PresentationBirthTick = 0;
		float m_EntryProgress = 0.0f;
		float m_LayoutVisibility = 0.0f;
		float m_RenderY = 0.0f;
		float m_TargetY = 0.0f;
		float m_RenderOffsetX = 0.0f;
		float m_RenderOffsetY = 0.0f;
		float m_RenderAlpha = 0.0f;
		float m_RenderScale = 1.0f;
		bool m_RenderYInitialized = false;
		bool m_AnimationsSuppressed = false;
		EPresentationState m_State = EPresentationState::COLLAPSED;
	};

	struct SRecallTiming
	{
		float m_StaggerSeconds = CHAT_RECALL_STAGGER_SECONDS;
		float m_DurationSeconds = CHAT_RECALL_DURATION;
	};

	static void ResetPresentationState(SPresentationState &Presentation);
	static void BeginLinePresentation(SPresentationState &Presentation, int64_t Now, bool GentleRefresh);
	static SRecallTiming ResolveRecallTiming(int RecallLineCount);
	static void UpdateLinePresentation(SPresentationState &Presentation, int64_t LineTime, int64_t Now, float DeltaSeconds, bool ShowLargeArea, bool ForceVisible, int64_t LargeAreaOpenTick, float RecallDelaySeconds, bool ExtraAnimations = true, int ClientId = SERVER_MSG, float RecallDurationSeconds = CHAT_RECALL_DURATION);
	static float SmoothPresentationY(float CurrentY, float TargetY, float DeltaSeconds);
	static bool CanMergePlayerMessages(int PreviousClientId, int PreviousTeam, const char *pPreviousText, int64_t PreviousTime, int ClientId, int Team, const char *pText, int64_t Now, bool Highlighted = false);

	// 聊天行和控制台共用昵称拼接。按字节追加，只有控制台需要逐个昵称统计颜色区间的字符数。
	template<int Size, typename TAuthors, typename TSpan = std::nullptr_t>
	static void FormatMergedAuthorNames(char (&aBuffer)[Size], const TAuthors &Authors, TSpan WriteSpan = nullptr)
	{
		aBuffer[0] = '\0';
		int Bytes = 0;
		int Chars = 0;
		for(size_t i = 0; i < Authors.size(); ++i)
		{
			if(i > 0 && Bytes < Size - 1)
			{
				aBuffer[Bytes++] = ',';
				++Chars;
			}
			const int NameBytes = str_copy(aBuffer + Bytes, Authors[i].m_aName, Size - Bytes);
			if constexpr(!std::is_same_v<TSpan, std::nullptr_t>)
			{
				const int NameChars = static_cast<int>(str_utf8_offset_bytes_to_chars(aBuffer + Bytes, NameBytes));
				WriteSpan(Chars, NameChars, Authors[i].m_NameColor);
				Chars += NameChars;
			}
			Bytes += NameBytes;
		}
	}

	// echo 合并的窗口判定：上一次同文本 echo 发生在 LastTime，当前时间为 Now，
	// 窗口为 WindowMs 毫秒（0 表示关闭合并）。时间倒流或超出窗口都返回 false。
	static bool EchoRepeatWithinWindow(int64_t Now, int64_t LastTime, int WindowMs);
	// 行堆叠公式：在当前 y 基础上消耗本行高度与额外行间隔，随 LayoutVisibility 同步缩放。
	static float AdvanceChatLineStack(float Y, float LineHeight, float ExtraLineSpacing, float LayoutVisibility)
	{
		return QmChatAdvanceLineStack(Y, LineHeight, ExtraLineSpacing, LayoutVisibility);
	}
	static bool IsSensitiveChatCommand(const char *pLine)
	{
		if(pLine == nullptr)
			return false;

		const char *pCommand = str_utf8_skip_whitespaces(pLine);
		const char *pArguments = str_startswith_nocase(pCommand, "/login");
		if(pArguments == nullptr || pArguments == str_utf8_skip_whitespaces(pArguments))
			return false;

		return *str_utf8_skip_whitespaces(pArguments) != '\0';
	}

private:
	static constexpr float CHAT_HEIGHT_FULL = 200.0f;
	static constexpr float CHAT_HEIGHT_MIN = 50.0f;
	static constexpr float CHAT_FONTSIZE_WIDTH_RATIO = 2.5f;

	static constexpr float CHAT_ENTRY_DURATION = 0.22f;
	static constexpr float CHAT_ENTRY_OFFSET_X = -24.0f;
	static constexpr float CHAT_RECALL_TIME_SCALE = 2.5f;
	static constexpr float CHAT_RECALL_DURATION = 0.12f * CHAT_RECALL_TIME_SCALE;
	static constexpr float CHAT_RECALL_STAGGER_SECONDS = 0.022f * CHAT_RECALL_TIME_SCALE;
	static constexpr float CHAT_EXIT_DURATION = 0.20f;
	static constexpr float CHAT_MESSAGE_VISIBLE_DURATION = 14.0f;
	static constexpr float CHAT_PRESENTATION_MAX_DELTA_SECONDS = 0.20f;
	static constexpr float CHAT_RENDER_Y_SMOOTHING = 24.0f;

	static bool ShouldRecallLine(bool ShowLargeArea, bool ForceVisible, int64_t LargeAreaOpenTick, int64_t LineTime, int ClientId);

	enum
	{
		MAX_LINES = 64,
		MAX_LINE_LENGTH = 256
	};

	CLineInputBuffered<MAX_LINE_LENGTH> m_Input;
	struct SMergedAuthor
	{
		int m_ClientId = -1;
		char m_aName[MAX_NAME_LENGTH] = "";
		char m_aPlayerName[MAX_NAME_LENGTH] = "";
		char m_aQmTitle[QM_TITLE_TEXT_SIZE] = "";
		bool m_DeveloperBadge = false;
		bool m_LocalAuthor = false;
		SQmTitleAppearance m_TitleAppearance;
		ColorRGBA m_NameColor;
	};

	class CLine
	{
	public:
		CLine();
		void Reset(CChat &This);
		void DeleteTextContainers(ITextRender *pTextRender);

		bool m_Initialized = false;
		int64_t m_Time;
		SQmChatLineLayout m_Layout;
		int m_ClientId;
		int m_TeamNumber;
		bool m_Team;
		bool m_Whisper;
		int m_NameColor;
		char m_aName[MAX_CLIENTS * (MAX_NAME_LENGTH + 1)];
		char m_aWhisperPeer[MAX_NAME_LENGTH] = "";
		char m_aQmTitle[QM_TITLE_TEXT_SIZE] = "";
		bool m_DeveloperBadge = false;
		bool m_LocalAuthor = false;
		SQmTitleAppearance m_TitleAppearance;
		char m_aText[MAX_LINE_LENGTH];
		// 合并比较保留内置显示过滤前的文本，避免不同原文都变成星号后合并。
		char m_aMergeText[MAX_LINE_LENGTH] = "";
		SQmChatEmojiMessage m_EmojiMessage;
		uint32_t m_LocalOriginalEmojiMask = 0;
		bool m_ChatEmojiImageLayout = false;
		CUIRect m_ChatEmojiRect = {};
		uint32_t m_ReadyInlineEmojiMask = 0;
		struct SInlineEmoji
		{
			EQmChatEmoji m_Emoji;
			CUIRect m_Rect;
		};
		std::vector<SInlineEmoji> m_vInlineEmojis;
		std::vector<SMergedAuthor> m_vMergedAuthors;
		bool m_Friend;
		bool m_Highlighted;
		bool m_ForceVisible;
		bool m_ConsoleSuppressed;
		QmHudNotifications::EServerMessageClass m_ServerMessageClass;
		std::optional<ColorRGBA> m_CustomColor;
		EQmSponsorChatStyle m_SponsorChatStyle = EQmSponsorChatStyle::NONE;
		EQmSponsorChatStyle m_RenderSponsorChatStyle = EQmSponsorChatStyle::NONE;
		bool m_ColorPreparationPending = false;

		STextContainerIndex m_TextContainerIndex;
		STextContainerIndex m_BodyTextContainerIndex;
		// 气泡底色几何：布局趟写入，绘制趟按它走公共圆角表面链（不再缓存直绘四边形容器）。
		CUIRect m_BackgroundRect = {};
		float m_BackgroundRounding = 0.0f;
		std::vector<SQmTitleBadgePlacement> m_vTitleBadges;
		std::vector<CUIRect> m_vDeveloperBadgeRects;

		std::shared_ptr<CManagedTeeRenderInfo> m_pManagedTeeRenderInfo;

		// 聊天导出的身份与头像快照：在收到消息时固化，导出时不再按当前名字反查皮肤。
		std::shared_ptr<const QmChatExport::SMetadata> m_pExportMetadata;

		float m_TextYOffset;
		float m_QmTitleBobPadding = 0.0f;
		// 当前消息实际占用的水平宽度，用于鼠标命中和选中高亮。
		float m_ContentWidth;
		SPresentationState m_Presentation;
		int m_DiagnosticPresentationState;
		bool m_DiagnosticCollapsedSkipLogged;
		bool m_DiagnosticInvalidTextLogged;

		int m_TimesRepeated;

		// 翻译标识符（每次内容变更时递增）
		unsigned int m_TranslationId = 0;

		std::shared_ptr<CTranslateResponse> m_pTranslateResponse;
		// 本地专用附注，不写入聊天网络消息或日志。
		std::string m_LocalOriginal;
	};

	bool m_PrevShowChat;
	std::array<int, 7> m_aPrevTitleVisibility = {};
	bool m_PrevSponsorChatEffects = true;
	int m_LastStreamerFilterWords = -1;
	bool m_LastSavePrivacy = false;
	uint64_t m_LastStreamerFilterRevision = 0;
	QmPublicWordFilter::CClient m_PublicWords;
	QmWordFilterList::CFileList m_BlockWordsFile;
	QmWordFilterList::CFileList m_StreamerWordsFile;
	uint64_t m_PreparedGlyphAtlasRevision = 0;
	std::array<int, 12> m_aPreparedChatTextSettings = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
	int64_t m_LargeAreaOpenTick;
	bool m_LastPresentationShowLargeArea;
	int m_PendingConsoleLineIndex;

	// echo 合并：与玩家消息合并（qm_message_merge）无关，始终生效。
	// 相同文本在 qm_echo_merge_window_ms 内连续出现时，直接就地刷新上一行计数。
	char m_aPendingEchoRepeat[1024];
	int64_t m_PendingEchoRepeatTime;
	int m_PendingEchoRepeatCount;
	int m_PendingEchoLineIndex;

	CLine m_aLines[MAX_LINES];
	int m_CurrentLine = 0;
	CQmChatHistoryIndex<MAX_LINES> m_HistoryIndex;
	// 历史滚动偏移：单位是"行"，由 m_HistoryScroll 推进后取整得到。
	// 推进器与列表 / 设置页共用 QmScroll（弹簧、惯性、橡皮筋同一实现），
	// m_BacklogCurLine 只是它每帧取整后的可见行号。
	int m_BacklogCurLine;
	CQmScrollState m_HistoryScroll;
	// 推进器上一次落到 m_BacklogCurLine 的行号。新消息到达时 AddLine 会直接把
	// 可见行 +1（视图锚定在同一批消息上），这类外部改动要靠它识别并同步回推进器。
	int m_HistoryScrollAppliedLine;
	// 滚轮在输入事件里只累积方向（+1 = 往上翻历史），真正推进放到渲染帧：
	// 那里才知道这一次能显示多少行，视口大小必须与绘制同一份。
	int m_HistoryWheelSteps;
	bool m_ScrollbarDragging;
	float m_ScrollbarDragOffset;

	// 手机端聊天历史拖动：单指在历史区上下滑动时按行累积滚动，
	// 最终仍落在 m_BacklogCurLine 上，与滚轮/滚动条共用同一套滚动状态。
	struct SQmHistoryTouchDrag
	{
		bool m_Active = false;
		IInput::CTouchFinger m_Finger;
		float m_AccumY = 0.0f;
	};
	SQmHistoryTouchDrag m_HistoryTouchDrag;

	// 聊天是每帧自绘的 UI，不在 CUi 的菜单树里；CUi 的鼠标状态在游戏内不一定每帧更新，
	// 所以这里直接从原始触摸/鼠标输入维护聊天自己的指针状态。
	struct SQmChatPointer
	{
		bool m_Down = false;
		bool m_Pressed = false;
		bool m_SecondaryPressed = false;
		vec2 m_LocalPos{};
	};
	SQmChatPointer m_Pointer;
	std::optional<IInput::CTouchFinger> m_PointerFinger;
	void UpdatePointerState();
	vec2 PointerLocalPos() const { return m_Pointer.m_LocalPos; }
	bool PointerDown() const { return m_Pointer.m_Down; }
	bool PointerPressed() const { return m_Pointer.m_Pressed; }
	bool PointerSecondaryPressed() const { return m_Pointer.m_SecondaryPressed; }
	CUIRect m_ChatInputMapRect{};
	// 输入行分三段命中：翻译按钮、发送对象前缀、正文区。只有正文区会拉起软键盘。
	CUIRect m_InputPrefixRect{};
	CUIRect m_InputModeRect{};
	CUIRect m_InputTargetRect{};
	CUIRect m_InputTextRect{};
	// 触摸落在翻译按钮上时先记一笔，松手再打开翻译弹窗：这条路径不经过 CUi 鼠标，
	// 避免按钮点击被正文区的“拉起软键盘”逻辑吃掉。
	bool m_TouchTranslatePressed = false;
	// ▾ 发送对象列表：按下只记候选，抬手才弹层，避免同一次触摸把弹层点关。
	bool m_TouchTargetPressed = false;
	std::optional<vec2> m_LastMousePos;
	bool m_MouseIsPress;
	vec2 m_MousePress;
	vec2 m_MouseRelease;

	enum
	{
		MODE_NONE = 0,
		MODE_ALL,
		MODE_TEAM,
		// 私聊：正文拼成 /w "名字" 消息 发送，目标由 m_WhisperClientId/m_aWhisperName 记录。
		MODE_WHISPER,
	};

	enum
	{
		CHAT_SERVER = 0,
		CHAT_HIGHLIGHT,
		CHAT_CLIENT,
		CHAT_NUM,
	};

	int m_Mode;
	// 私聊目标：ClientId 用于目标离开/改名后的失效判断，名称用于拼 /w 指令和前缀显示。
	int m_WhisperClientId;
	char m_aWhisperName[MAX_NAME_LENGTH];
	bool m_Show;
	bool m_CompletionUsed;
	int m_CompletionChosen;
	char m_aCompletionBuffer[MAX_LINE_LENGTH];
	int m_PlaceholderOffset;
	int m_PlaceholderLength;
	// 表情补全：候选列表与用户输入的冒号类型（半角/全角）
	const SQmChatEmojiDefinition *m_apEmojiCompletionList[QM_CHAT_EMOJI_COUNT];
	int m_EmojiCompletionListLength;
	char m_aEmojiCompletionColon[4];
	static char ms_aDisplayText[MAX_LINE_LENGTH];
	class CRateablePlayer
	{
	public:
		int m_ClientId;
		int m_Score;
	};
	CRateablePlayer m_aPlayerCompletionList[MAX_CLIENTS];
	int m_PlayerCompletionListLength;

public:
	struct CCommand
	{
		char m_aName[IConsole::TEMPCMD_NAME_LENGTH];
		char m_aParams[IConsole::TEMPCMD_PARAMS_LENGTH];
		char m_aHelpText[IConsole::TEMPCMD_HELP_LENGTH];

		CCommand() = default;
		CCommand(const char *pName, const char *pParams, const char *pHelpText)
		{
			str_copy(m_aName, pName);
			str_copy(m_aParams, pParams);
			str_copy(m_aHelpText, pHelpText);
		}

		bool operator<(const CCommand &Other) const { return str_comp(m_aName, Other.m_aName) < 0; }
		bool operator<=(const CCommand &Other) const { return str_comp(m_aName, Other.m_aName) <= 0; }
		bool operator==(const CCommand &Other) const { return str_comp(m_aName, Other.m_aName) == 0; }
	};

private:
	std::vector<CCommand> m_vServerCommands;
	bool m_ServerCommandsNeedSorting;
	uint64_t m_ServerCommandsRevision = 0;
	QmChatCommandContext::CInteractionTracker m_InteractionTracker;
	uint64_t m_OfferedPendingWhisperSeq = 0;
	uint64_t m_PlayerRosterRevision = 1;
	uint64_t m_LastPlayerRosterHash = 0;
	CQmChatCommandUsage m_CommandUsage;
	CQmChatCommandHud m_CommandHud;
	CQmChatEmojiHud m_EmojiHud;
	CQmChatInlineEmoji m_InlineEmoji;

	using CHistoryEntry = SQmChatHistoryEntry;
	CHistoryEntry *m_pHistoryEntry = nullptr;
	CStaticRingBuffer<CHistoryEntry, 64 * 1024, CRingBufferBase::FLAG_RECYCLE> m_History;
	COutgoingChatAnnotations m_OutgoingAnnotations;
	CPendingChatMessages m_PendingChatMessages;
	int64_t m_LastChatSend;
	int64_t m_aLastSoundPlayed[CHAT_NUM];
	bool m_IsInputCensored;
	char m_aCurrentInputText[MAX_LINE_LENGTH];
	bool m_EditingNewLine;
	char m_aSavedInputText[MAX_LINE_LENGTH];
	bool m_SavedInputPending;
	CQmChatLogWriteQueue m_ChatLogWrites;
	std::shared_ptr<std::string> m_pChatLogLastCleanupDate = std::make_shared<std::string>();

	bool m_ServerSupportsCommandInfo;
	static void ConSay(IConsole::IResult *pResult, void *pUserData);
	static void ConSayTeam(IConsole::IResult *pResult, void *pUserData);
	static void ConChat(IConsole::IResult *pResult, void *pUserData);
	static void ConShowChat(IConsole::IResult *pResult, void *pUserData);
	static void ConEcho(IConsole::IResult *pResult, void *pUserData);
	static void ConEchoConfig(IConsole::IResult *pResult, void *pUserData);
	void EchoConfig(const char *pName);
	static void ConClearChat(IConsole::IResult *pResult, void *pUserData);
	static void ConAppendBlockWords(IConsole::IResult *pResult, void *pUserData);
	static void ConReloadWordFiles(IConsole::IResult *pResult, void *pUserData);
	static void SaveBlockWords(class IConfigManager *pConfig, void *pUserData);

	static void ConchainChatOld(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	static void ConchainChatFontSize(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	static void ConchainChatWidth(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);

	bool LineShouldHighlight(const char *pLine, const char *pName);
	void StoreSave(const char *pText);
	void SaveChatLogLine(int ClientId, int Team, const char *pLine);
	void PrintBlockedMessageToConsole(int ClientId, int Team, const char *pLine, int SourceConnection);
	const CCommand *FindServerCommand(const char *pName) const;
	// 斜杠指令用法提示：/xxx 下方显示的一行小字说明
	bool BuildCommandUsagePreview(const char *pInput, char *pBuf, size_t BufSize) const;
	void HideCompletionHuds(bool KeepEmojiButtonPress = false);
	void ToggleEmojiBrowser();
	bool InlineEmojiAvailable() const;
	void RenderCompletionHuds(float FontSize);
	void RefreshPlayerRosterRevision();
	bool ServerSupportsWhisperCommand() const;
	uint64_t CommandHudSourceRevision(int *pOutPendingWhisperId = nullptr) const;
	bool HandleCommandHudInput(const IInput::CEvent &Event);
	void UpdateCommandHudCandidates();
	void ApplyCommandHudCompletion(const std::string &Completion, size_t Cursor);
	void RenderCommandHud(float X, float Bottom, float Width, float FontSize, const CUIRect &ChatRect, const CUIRect &TargetRect);

	std::span<const int> VisibleHistory(const SQmFocusModeDecisions &Focus);
	bool OnPrepareLines(std::span<const int> Indices, bool ShowLargeArea, float ExtraLineSpacing, float SplitGap, CQmChatHistoryLayout<MAX_LINES> &Layout);
	float FallbackLineHeight(int ClientId) const
	{
		const float Size = FontSizeForLine(ClientId);
		return Size + (g_Config.m_ClChatOld ? 0.0f : PaddingYForFontSize(Size));
	}
	// 历史"内容尺寸"：行数与总高度一趟量完。滚轮推进与行号夹取用行数；
	// 滚动条滑块要用总高度——消息会换行，"条数"不等于"高度"，两把尺子必须分开量。
	struct SQmChatHistoryExtent
	{
		int m_Lines = 0;
		float m_Height = 0.0f;
		// 从最旧一端量出的屏幕容量：滚到顶时这组消息必须完整可见。
		int m_FittingLines = 1;
	};
	SQmChatHistoryExtent MeasureVisibleHistory(std::span<const int> Indices, bool ShowLargeArea, float ExtraLineSpacing, float SplitGap, float ViewportHeight) const;
	void UpdatePresentationStates(int64_t Now, float DeltaSeconds, bool ShowLargeArea, bool ExtraAnimations, const SQmFocusModeDecisions &Focus);
	bool UpdateHistoryTouchScroll(const CUIRect &ChatRect, float HeightLimit, float HistoryBottom, float LineHeight, int TotalVisibleLines, int VisibleLineCapacity, bool StartAllowed);

	friend class CBindChat;
	friend class CTranslate;
	friend class CQmChatAutomation;
	friend class CQmClientCommands;
	friend class CPieMenu;

	// 翻译按钮状态
	struct STranslateButtonState
	{
		CQmChatTranslateButton m_Input;
		bool m_RectValid = false;
		float m_X = 0.0f;
		float m_Y = 0.0f;
		float m_W = 0.0f;
		float m_H = 0.0f;
		bool m_AutoTranslateEnabled = false;
	};
	STranslateButtonState m_TranslateButton;
	CUIRect m_EmojiButtonRect{};
	bool m_TouchEmojiPressed = false;
	bool m_TouchEmojiPanelPressed = false;
	CQmChatTranslateButton m_EmojiButtonInput;

	CTranslateSettingsPopup m_LanguagePopupContext;
	bool m_LanguageMenuOpen = false;

	class CChatLinePopupContext : public SPopupMenuId
	{
	public:
		CChat *m_pChat = nullptr;
		int m_ClientId = CLIENT_MSG;
		int m_TeamNumber = 0;
		int m_LineIndex = -1;
		char m_aName[64] = "";
		char m_aPlayerName[MAX_NAME_LENGTH] = "";
		char m_aText[MAX_LINE_LENGTH] = "";
		bool m_PlayerLine = false;
		bool m_CanAddBlockedWords = false;

		CButtonContainer m_CopyButton;
		CButtonContainer m_AddOneButton;
		CButtonContainer m_ReplyButton;
		CButtonContainer m_WhisperButton;
		CButtonContainer m_SpectateButton;
		CButtonContainer m_MutePlayerButton;
		CButtonContainer m_AddBlockedWordButton;
		CButtonContainer m_CopyNameButton;
	};
	CChatLinePopupContext m_ChatLinePopupContext;

	// 发送对象弹层：全体 / 队伍 / 服务器上的其他玩家（私聊目标）。
	// 手机上点输入行的前缀即可打开，不必依赖键盘快捷键。
	class CChatTargetPopupContext : public SPopupMenuId
	{
	public:
		CChat *m_pChat = nullptr;
		CButtonContainer m_AllButton;
		CButtonContainer m_TeamButton;
		CButtonContainer m_aPlayerButtons[MAX_CLIENTS];
		int m_aPlayerIds[MAX_CLIENTS] = {};
		char m_aaPlayerNames[MAX_CLIENTS][MAX_NAME_LENGTH] = {};
		int m_NumPlayers = 0;
		CScrollRegion m_ScrollRegion;
	};
	CChatTargetPopupContext m_TargetPopupContext;
	bool m_TargetMenuOpen = false;

	void ClearInvalidWhisperDraft();

public:
	CChat();
	int Sizeof() const override { return sizeof(*this); }

	static constexpr float MESSAGE_TEE_PADDING_RIGHT = 0.5f;
	// 将变换后的 HUD 坐标反算回聊天默认坐标空间。
	static vec2 InverseHudTransformPoint(const vec2 &Point, const CUIRect &DefaultRect, const CUIRect &TargetRect)
	{
		if(DefaultRect.w <= 0.0f || TargetRect.w <= 0.0f)
			return Point;
		const float Scale = TargetRect.w / DefaultRect.w;
		return {
			DefaultRect.x + (Point.x - TargetRect.x) / Scale,
			DefaultRect.y + (Point.y - TargetRect.y) / Scale};
	}
	static bool IsChatLineHit(const CUIRect &Rect, const vec2 &Point)
	{
		return Rect.w > 0.0f && Rect.h > 0.0f && Rect.Inside(Point);
	}

	static int ClampBacklogLine(int Line, int TotalLines, int VisibleLines)
	{
		const int MaxScroll = std::max(0, TotalLines - VisibleLines);
		return std::clamp(Line, 0, MaxScroll);
	}
	static int ScrollbarValueToBacklogLine(float Value, int MaxScroll)
	{
		const float ClampedValue = std::clamp(Value, 0.0f, 1.0f);
		return std::clamp((int)std::round((1.0f - ClampedValue) * MaxScroll), 0, MaxScroll);
	}
	static float BacklogLineToScrollbarValue(int Line, int MaxScroll)
	{
		if(MaxScroll <= 0)
			return 1.0f;
		return 1.0f - std::clamp(Line, 0, MaxScroll) / (float)MaxScroll;
	}
	static bool IsCopyClickDrag(vec2 Press, vec2 Release)
	{
		return length(Release - Press) <= 5.0f;
	}
	static bool BuildWhisperCommand(char *pBuf, size_t BufSize, const char *pName, const char *pMessage)
	{
		if(pBuf == nullptr || pName == nullptr || pName[0] == '\0' || pMessage == nullptr || BufSize == 0)
			return false;

		str_copy(pBuf, "/w \"", BufSize);
		char *pDst = pBuf + str_length(pBuf);
		str_escape(&pDst, pName, pBuf + BufSize);
		str_append(pBuf, "\" ", BufSize);
		str_append(pBuf, pMessage, BufSize);
		return true;
	}
	static bool BuildSpectateCommand(char *pBuf, size_t BufSize, const char *pName)
	{
		if(pBuf == nullptr || pName == nullptr || pName[0] == '\0' || BufSize == 0)
			return false;

		str_copy(pBuf, "say /spec \"", BufSize);
		char *pDst = pBuf + str_length(pBuf);
		str_escape(&pDst, pName, pBuf + BufSize);
		str_append(pBuf, "\"", BufSize);
		return true;
	}
	static const char *MessageNamePrefixForClientId(int ClientId, bool HideSystemPrefix = true)
	{
		if(ClientId == SERVER_MSG)
			return HideSystemPrefix ? "" : "*** ";
		if(ClientId == CLIENT_MSG)
			return HideSystemPrefix ? "" : "— ";
		return "";
	}
	// 配置切换时刷新已有系统/echo 行，玩家名称保持原有身份与合并语义。
	static void RefreshMessageNamePrefix(int ClientId, char *pName, int NameSize, bool HideSystemPrefix)
	{
		if(ClientId == SERVER_MSG || ClientId == CLIENT_MSG)
			str_copy(pName, MessageNamePrefixForClientId(ClientId, HideSystemPrefix), NameSize);
	}
	static const char *ClientMessageNamePrefix(bool HideSystemPrefix = true)
	{
		return MessageNamePrefixForClientId(CLIENT_MSG, HideSystemPrefix);
	}
	static const char *SystemMessageNamePrefix(bool HideSystemPrefix = true)
	{
		return MessageNamePrefixForClientId(SERVER_MSG, HideSystemPrefix);
	}
	static bool ShouldHideBlockWordsMessage(EBlockWordsAction Action, bool Matched, int ClientId, bool IsLocalClient, int Team)
	{
		return Action == EBlockWordsAction::HIDE_MESSAGE && Matched &&
		       ClientId >= 0 && ClientId < MAX_CLIENTS && !IsLocalClient && Team != TEAM_WHISPER_SEND;
	}
	static bool ShouldSyncDummyCommand(const char *pLine)
	{
		if(pLine == nullptr)
			return false;

		const char *pTeamArgument = str_startswith_nocase(pLine, "/team ");
		if(pTeamArgument != nullptr)
			return *str_utf8_skip_whitespaces(pTeamArgument) != '\0';

		return str_comp_nocase(pLine, "/vote particle") == 0;
	}
	static QmHudNotifications::EServerMessageClass ResolveLineServerMessageClass(int ClientId, const char *pLine, std::optional<QmHudNotifications::EServerMessageClass> KnownServerMessageClass = std::nullopt)
	{
		if(ClientId != SERVER_MSG)
			return QmHudNotifications::EServerMessageClass::None;
		if(KnownServerMessageClass.has_value())
			return *KnownServerMessageClass;
		return QmHudNotifications::ServerMessageClass(pLine, QmHudNotifications::ESoloPrompt::None);
	}

	bool IsActive() const { return m_Mode != MODE_NONE; }
	// 常驻聊天区由 cl_showchat 控制；输入中必须展开历史，否则 cl_showchat=0
	// 会在用户准备发言时隐藏刚收到、但在控制台仍可追溯的消息。
	static bool ShouldShowLargeArea(bool ShowChatHeld, bool InputActive, int ShowChatSetting, bool HudEditorPreview = false)
	{
		return HudEditorPreview || ShowChatHeld || InputActive || ShowChatSetting == 2;
	}
	static bool ShouldRenderHistory(bool DisplayChat, bool InputActive, bool DemoPlayback, bool VideoRendering)
	{
		return DisplayChat || (InputActive && !DemoPlayback && !VideoRendering);
	}
	const char *GetInputText() const { return m_Input.GetString(); }
	void AddLine(int ClientId, int Team, const char *pLine, bool ForceVisible = false);
	void AddLine(int ClientId, int Team, const char *pLine, bool ForceVisible, std::optional<QmHudNotifications::EServerMessageClass> KnownServerMessageClass, int SourceConnection = -1, int TimesRepeated = 0);
	void EnableMode(int Team);
	void DisableMode();
	void SaveDraft();
	void RegisterCommand(const char *pName, const char *pParams, const char *pHelpText);
	void UnregisterCommand(const char *pName);
	void Echo(const char *pString);
	void Echo(const char *pString, bool ForceVisible);
	// echo 合并闸门：相同文本在 qm_echo_merge_window_ms 内再次出现时，就地累计上一行并返回 true，
	// 调用方跳过新增行与控制台/通知重复项。始终生效，不受 qm_message_merge 影响。
	bool GateEchoRepeat(const char *pString);

	void OnWindowResize() override;
	void OnConsoleInit() override;
	void OnStateChange(int NewState, int OldState) override;
	void OnRender() override;
	void Reset();
	void OnRelease() override;
	void OnNewSnapshot() override;
	void OnMessage(int MsgType, void *pRawMsg) override;
	void OnMessage(int MsgType, void *pRawMsg, int SourceConnection);
	bool OnCursorMove(float x, float y, IInput::ECursorType CursorType) override;
	bool OnInput(const IInput::CEvent &Event) override;
	void OnInit() override;
	void OnShutdown() override;

	const QmPublicWordFilter::CState &PublicWordFilter() const { return m_PublicWords.State(); }
	void ReloadWordFilterFile(bool Streamer, bool Force = true);
	const QmWordFilterList::CFileList &WordFilterFile(bool Streamer) const { return Streamer ? m_StreamerWordsFile : m_BlockWordsFile; }
	void RebuildChat();
	void ClearLines();

	void EnsureCoherentFontSize() const;
	void EnsureCoherentWidth() const;

	// 聊天使用独立的 300 高虚拟屏，不随 qm_ui_scale 放大；手机端默认把字号整体提高，
	// 让聊天正文和输入行与 1.3 倍的菜单尺度接近。
	static constexpr float QM_CHAT_MOBILE_FONT_SCALE = 1.3f;
	float FontSize() const { return g_Config.m_ClChatFontSize / 10.0f * (QmUiMobilePlatform() ? QM_CHAT_MOBILE_FONT_SCALE : 1.0f); }
	bool ChatSplitViewEnabled() const { return g_Config.m_QmChatSplitView != 0; }
	static bool IsServerInfoChatLine(int ClientId) { return ClientId < 0; }
	float SplitFontSize(int ConfiguredSize) const { return std::clamp(ConfiguredSize, 10, 100) / 10.0f * (QmUiMobilePlatform() ? QM_CHAT_MOBILE_FONT_SCALE : 1.0f); }
	float FontSizeForLine(int ClientId) const
	{
		if(!ChatSplitViewEnabled())
			return FontSize();
		return SplitFontSize(IsServerInfoChatLine(ClientId) ? g_Config.m_QmChatSplitServerFontSize : g_Config.m_QmChatSplitPlayerFontSize);
	}
	static float PaddingXForFontSize(float Size) { return Size * (5 / 6.f); }
	static float PaddingYForFontSize(float Size) { return Size * (1 / 6.f); }
	static float TeeSizeForFontSize(float Size) { return Size * (7 / 6.f); }
	// 手机端左侧有系统手势/边缘误触区，聊天整体右移，给最左侧的翻译按钮留出可点击空间。
	float HistoryStartX() const;
	float MessagePaddingX() const { return PaddingXForFontSize(FontSize()); }
	float MessagePaddingY() const { return PaddingYForFontSize(FontSize()); }
	float MessageTeeSize() const { return TeeSizeForFontSize(FontSize()); }

	// 翻译按钮相关方法
	vec2 GetChatMousePos() const;
	vec2 GetChatLocalMousePos() const;
	vec2 GetUiMousePos() const;
	void RenderInputButton(const CUIRect &ButtonRect, bool Emoji);
	void ToggleAutoTranslate();
	void OpenLanguageMenu();
	void CloseLanguageMenu();
	bool IsLanguageMenuOpen() const { return m_LanguageMenuOpen; }
	bool TranslateVisibleChatLines();
	static bool IsManualVisibleTranslateCandidate(int ClientId, bool HasText, bool HasTranslateResponse, const int *pLocalIds, size_t NumLocalIds)
	{
		return IsTranslatePlayerCandidate(ClientId, true, HasText, HasTranslateResponse, pLocalIds, NumLocalIds);
	}
	void OpenChatLineMenu(const CLine &Line, vec2 UiMousePos);
	void CloseChatLineMenu();
	static CUi::EPopupMenuFunctionResult PopupChatLineMenu(void *pContext, CUIRect View, bool Active);
	// 发送对象（全体 / 队伍 / 私聊）：前缀显示与触摸切换共用同一份模式状态。
	const char *WhisperTargetName() const;
	const char *ChatTargetLabel() const;
	// 手机：模式按钮在 全体 / 队伍 之间切换；处于私聊时先退回全体。
	void ToggleChannelMode();
	// /w 名字 [内容]：能对上在场玩家就在本地处理，否则交给服务器。
	bool TryHandleWhisperCommand(const char *pLine);
	void SetChatMode(int Mode, bool ShowKeyboard = true);
	void SetWhisperTarget(int ClientId, const char *pName);
	void ClearWhisperTarget();
	bool WhisperTargetValid() const;
	void OpenChatTargetMenu();
	void CloseChatTargetMenu();
	static CUi::EPopupMenuFunctionResult PopupChatTargetMenu(void *pContext, CUIRect View, bool Active);
	std::string ChatBlockWordChunk(const CChatLinePopupContext &Context) const;
	std::string_view ChatLineActiveName(int ClientId) const;
	int ChatLinePlayerId(const CChatLinePopupContext &Context) const;
	void ReplyToChatLine(const CChatLinePopupContext &Context);
	void RepeatChatLine(const CChatLinePopupContext &Context);
	void SpectateChatLine(const CChatLinePopupContext &Context);

	// 聊天行索引辅助方法（用于翻译任务的内存安全）
	int GetLineIndex(const CLine *pLine) const;
	CLine *GetLineByIndex(int Index);
	void InvalidateLineTranslation(CLine &Line);
	ColorRGBA PlayerNameColor(int ClientId, int NameColor, bool TeamMessage) const;
	void AddMergedAuthor(CLine &Line, int ClientId);
	void PrintLineToConsole(const CLine &Line) const;
	void FlushPendingConsoleLine(bool Force = false);
	// echo 落地路径（两个 Echo 重载共用）：窗口开启时登记这一段重复文本。
	void EchoLine(const char *pString, bool ForceVisible);
	bool HasPendingEchoLine() const { return m_aPendingEchoRepeat[0] != '\0'; }
	void ResetPendingEchoRepeat()
	{
		m_aPendingEchoRepeat[0] = '\0';
		m_PendingEchoRepeatCount = 0;
		m_PendingEchoRepeatTime = 0;
		m_PendingEchoLineIndex = -1;
	}

	// ----- send functions -----

	// Sends a chat message to the server.
	//
	// @param Team MODE_ALL=0 MODE_TEAM=1
	// @param pLine the chat message
	// 返回是否已发送或由本地命令处理，失败时调用方可保留消息。
	bool SendChat(int Team, const char *pLine, const char *pLocalOriginal = nullptr, int Connection = -1, const char *pUsageLine = nullptr);
	bool SendAutomaticChat(int Connection, const char *pLine);
	void InvalidateOutgoingConnection(int Connection)
	{
		m_PendingChatMessages.InvalidateConnection(Connection);
		m_OutgoingAnnotations.InvalidateConnection(Connection);
	}
	EChatSendResult SendChatQueued(int Team, const char *pLine, bool AllowOutgoingTranslation, const char *pLocalOriginal = nullptr, int Connection = -1, bool ManualInput = false, bool TranslateOnce = false);
	// Sends a chat message using the specified connection (main/dummy).
	bool SendChatOnConn(int Conn, int Team, const char *pLine, bool AllowWhitespaceOnly = false, bool HandleLocalSaveForLoadCommand = true, const char *pLocalOriginal = nullptr);

	// Sends a chat message to the server.
	//
	// It uses a queue with a maximum of 3 entries
	// that ensures there is a minimum delay of one second
	// between sent messages.
	//
	// It uses team or public chat depending on m_Mode.
	EChatSendResult SendChatQueued(const char *pLine, bool InvertTranslation = false);
};

static inline float ChatPresentationClamp(float Value)
{
	return std::clamp(Value, 0.0f, 1.0f);
}

static inline float ChatPresentationCubicBezierSample(float A, float B, float T)
{
	const float InvT = 1.0f - T;
	return 3.0f * InvT * InvT * T * A + 3.0f * InvT * T * T * B + T * T * T;
}

static inline float ChatPresentationEaseOut(float Progress)
{
	const float X = ChatPresentationClamp(Progress);
	float Low = 0.0f;
	float High = 1.0f;
	float T = X;
	for(int i = 0; i < 8; ++i)
	{
		T = (Low + High) * 0.5f;
		const float SampleX = ChatPresentationCubicBezierSample(0.16f, 0.30f, T);
		if(SampleX < X)
			Low = T;
		else
			High = T;
	}
	return ChatPresentationClamp(ChatPresentationCubicBezierSample(1.0f, 1.0f, T));
}

static inline float ChatPresentationTicksToSeconds(int64_t Ticks)
{
	return Ticks <= 0 ? 0.0f : Ticks / (float)time_freq();
}

inline bool CChat::CanMergePlayerMessages(int PreviousClientId, int PreviousTeam, const char *pPreviousText, int64_t PreviousTime, int ClientId, int Team, const char *pText, int64_t Now, bool Highlighted)
{
	if(Highlighted || PreviousClientId < 0 || ClientId < 0 || PreviousTeam >= TEAM_WHISPER_SEND || Team >= TEAM_WHISPER_SEND)
		return false;
	if(PreviousTeam != Team)
		return false;
	if(pPreviousText == nullptr || pText == nullptr || str_comp(pPreviousText, pText) != 0)
		return false;
	if(Now < PreviousTime)
		return false;
	return Now - PreviousTime <= time_freq() * 2;
}

inline bool CChat::EchoRepeatWithinWindow(int64_t Now, int64_t LastTime, int WindowMs)
{
	if(WindowMs <= 0)
		return false;
	if(Now < LastTime)
		return false;
	// 时间戳单位是 time_freq() 计数，比较前先把毫秒窗口换算成同一单位。
	return Now - LastTime <= time_freq() * WindowMs / 1000;
}

inline void CChat::ResetPresentationState(SPresentationState &Presentation)
{
	Presentation.m_PresentationBirthTick = 0;
	Presentation.m_EntryProgress = 0.0f;
	Presentation.m_LayoutVisibility = 0.0f;
	Presentation.m_RenderY = 0.0f;
	Presentation.m_TargetY = 0.0f;
	Presentation.m_RenderOffsetX = 0.0f;
	Presentation.m_RenderOffsetY = 0.0f;
	Presentation.m_RenderAlpha = 0.0f;
	Presentation.m_RenderScale = 1.0f;
	Presentation.m_RenderYInitialized = false;
	Presentation.m_AnimationsSuppressed = false;
	Presentation.m_State = EPresentationState::COLLAPSED;
}

inline void CChat::BeginLinePresentation(SPresentationState &Presentation, int64_t Now, bool GentleRefresh)
{
	const float StartProgress = GentleRefresh ? std::max(Presentation.m_EntryProgress, 0.72f) : 0.0f;
	Presentation.m_PresentationBirthTick = Now - (int64_t)(StartProgress * CHAT_ENTRY_DURATION * time_freq());
	Presentation.m_LayoutVisibility = 1.0f;
	Presentation.m_RenderOffsetY = 0.0f;
	Presentation.m_RenderYInitialized = false;
	Presentation.m_AnimationsSuppressed = false;
	Presentation.m_State = EPresentationState::ENTERING;
	Presentation.m_EntryProgress = StartProgress;
	const float EntryEase = ChatPresentationEaseOut(Presentation.m_EntryProgress);
	Presentation.m_RenderOffsetX = CHAT_ENTRY_OFFSET_X * (1.0f - EntryEase);
	Presentation.m_RenderAlpha = EntryEase;
	Presentation.m_RenderScale = 1.0f;
}

inline CChat::SRecallTiming CChat::ResolveRecallTiming(int RecallLineCount)
{
	constexpr int BASELINE_LINE_COUNT = 4;
	constexpr float MIN_DURATION_SECONDS = 0.045f * CHAT_RECALL_TIME_SCALE;
	if(RecallLineCount <= BASELINE_LINE_COUNT)
		return {};

	const int LineCount = std::min(RecallLineCount, static_cast<int>(MAX_LINES));
	const float Density = static_cast<float>(LineCount - BASELINE_LINE_COUNT) / (MAX_LINES - BASELINE_LINE_COUNT);
	const float DurationSpeed = 1.0f + Density * (CHAT_RECALL_DURATION / MIN_DURATION_SECONDS - 1.0f);
	const float DurationSeconds = CHAT_RECALL_DURATION / DurationSpeed;
	// 只把缩短的单行时长中的一部分分给交错跨度，让整批动画也提前结束。
	const float StaggerSpanSeconds = (BASELINE_LINE_COUNT - 1) * CHAT_RECALL_STAGGER_SECONDS + 0.8f * (CHAT_RECALL_DURATION - DurationSeconds);
	return {StaggerSpanSeconds / (LineCount - 1), DurationSeconds};
}

inline bool CChat::ShouldRecallLine(bool ShowLargeArea, bool ForceVisible, int64_t LargeAreaOpenTick, int64_t LineTime, int ClientId)
{
	return ShowLargeArea && !(ForceVisible && ClientId != CLIENT_MSG) && LargeAreaOpenTick > 0 && LineTime < LargeAreaOpenTick;
}

inline void CChat::UpdateLinePresentation(
	SPresentationState &Presentation,
	int64_t LineTime,
	int64_t Now,
	float DeltaSeconds,
	bool ShowLargeArea,
	bool ForceVisible,
	int64_t LargeAreaOpenTick,
	float RecallDelaySeconds,
	bool ExtraAnimations,
	int ClientId,
	float RecallDurationSeconds)
{
	const bool HistoricalRecall = ShouldRecallLine(ShowLargeArea, ForceVisible, LargeAreaOpenTick, LineTime, ClientId);
	// 强制显示仍可绕过专注模式过滤；客户端 echo 的展示时长保持有限。
	ForceVisible = ForceVisible && ClientId != CLIENT_MSG;
	DeltaSeconds = std::clamp(DeltaSeconds, 0.0f, CHAT_PRESENTATION_MAX_DELTA_SECONDS);
	(void)DeltaSeconds;

	// 系统时间回拨时，避免动画年龄变成异常值。
	if(Now < Presentation.m_PresentationBirthTick || Now < LineTime)
		Presentation.m_PresentationBirthTick = Now;

	const float LineAge = ChatPresentationTicksToSeconds(Now - LineTime);
	const bool VisibleWithoutAnimations = ForceVisible || ShowLargeArea || LineAge <= CHAT_MESSAGE_VISIBLE_DURATION;
	const auto ApplySettledState = [&] {
		Presentation.m_EntryProgress = 1.0f;
		Presentation.m_LayoutVisibility = VisibleWithoutAnimations ? 1.0f : 0.0f;
		Presentation.m_RenderOffsetX = 0.0f;
		Presentation.m_RenderOffsetY = 0.0f;
		Presentation.m_RenderAlpha = VisibleWithoutAnimations ? 1.0f : 0.0f;
		Presentation.m_RenderScale = 1.0f;
		Presentation.m_State = VisibleWithoutAnimations ? EPresentationState::VISIBLE : EPresentationState::COLLAPSED;
	};
	if(!ExtraAnimations)
	{
		Presentation.m_AnimationsSuppressed = true;
		ApplySettledState();
		return;
	}
	if(Presentation.m_AnimationsSuppressed)
	{
		Presentation.m_PresentationBirthTick = Now - (int64_t)(CHAT_ENTRY_DURATION * time_freq());
		ApplySettledState();
		if((VisibleWithoutAnimations && !HistoricalRecall) || (!VisibleWithoutAnimations && LineAge >= CHAT_MESSAGE_VISIBLE_DURATION + CHAT_EXIT_DURATION))
			Presentation.m_AnimationsSuppressed = false;
		return;
	}

	const float EntryAge = ChatPresentationTicksToSeconds(Now - Presentation.m_PresentationBirthTick);
	Presentation.m_EntryProgress = ChatPresentationClamp(EntryAge / CHAT_ENTRY_DURATION);

	Presentation.m_RenderOffsetY = 0.0f;
	Presentation.m_RenderScale = 1.0f;

	if(HistoricalRecall)
	{
		const float RecallAge = ChatPresentationTicksToSeconds(Now - LargeAreaOpenTick) - std::max(0.0f, RecallDelaySeconds);
		const float RecallProgress = ChatPresentationClamp(RecallAge / std::max(0.001f, RecallDurationSeconds));
		const float RecallEase = RecallProgress > 0.0f && RecallProgress < 1.0f ? ChatPresentationEaseOut(RecallProgress) : RecallProgress;
		// 首次占据布局时按当前堆叠对齐，避免从折叠前或等待期间缓存的 Y 滑入。
		if(RecallProgress > 0.0f && Presentation.m_LayoutVisibility <= 0.0f)
			Presentation.m_RenderYInitialized = false;
		Presentation.m_LayoutVisibility = RecallProgress > 0.0f ? 1.0f : 0.0f;
		Presentation.m_RenderOffsetX = CHAT_ENTRY_OFFSET_X * (1.0f - RecallEase);
		Presentation.m_RenderOffsetY = 0.0f;
		Presentation.m_RenderAlpha = RecallEase;
		Presentation.m_RenderScale = 1.0f;
		Presentation.m_State = RecallProgress >= 1.0f ? EPresentationState::VISIBLE : EPresentationState::ENTERING;
		return;
	}

	// 入场阶段优先级最高，避免刚出现的消息直接进入退场状态。
	if(Presentation.m_EntryProgress < 1.0f)
	{
		const float EntryEase = ChatPresentationEaseOut(Presentation.m_EntryProgress);
		Presentation.m_LayoutVisibility = 1.0f;
		Presentation.m_RenderOffsetX = CHAT_ENTRY_OFFSET_X * (1.0f - EntryEase);
		Presentation.m_RenderOffsetY = 0.0f;
		Presentation.m_RenderAlpha = EntryEase;
		Presentation.m_State = EPresentationState::ENTERING;
		return;
	}

	// 强制显示的非客户端消息不参与普通聊天超时逻辑。
	if(ForceVisible)
	{
		Presentation.m_LayoutVisibility = 1.0f;
		Presentation.m_RenderOffsetX = 0.0f;
		Presentation.m_RenderOffsetY = 0.0f;
		Presentation.m_RenderAlpha = 1.0f;
		Presentation.m_RenderScale = 1.0f;
		Presentation.m_State = EPresentationState::VISIBLE;
		return;
	}

	// 展开聊天历史时，恢复所有历史消息，不让它们按普通 HUD 生命周期消失。
	if(ShowLargeArea)
	{
		Presentation.m_LayoutVisibility = 1.0f;
		Presentation.m_RenderOffsetX = 0.0f;
		Presentation.m_RenderOffsetY = 0.0f;
		Presentation.m_RenderAlpha = 1.0f;
		Presentation.m_RenderScale = 1.0f;
		Presentation.m_State = EPresentationState::VISIBLE;
		return;
	}

	// 对齐官方语义：
	// 0~14 秒：完全显示。
	// 14 秒后：整条消息横向滑出。
	// 滑出后：折叠，不再参与正常 HUD 绘制。
	const float FadeProgress = ChatPresentationClamp(
		(LineAge - CHAT_MESSAGE_VISIBLE_DURATION) / CHAT_EXIT_DURATION);

	if(FadeProgress > 0.0f)
	{
		const float FadeEase =
			FadeProgress * FadeProgress * (3.0f - 2.0f * FadeProgress);

		if(FadeProgress >= 1.0f)
		{
			Presentation.m_LayoutVisibility = 0.0f;
			Presentation.m_RenderOffsetX = CHAT_ENTRY_OFFSET_X;
			Presentation.m_RenderOffsetY = 0.0f;
			Presentation.m_RenderAlpha = 0.0f;
			Presentation.m_RenderScale = 1.0f;
			Presentation.m_State = EPresentationState::COLLAPSED;
			return;
		}

		Presentation.m_LayoutVisibility = 1.0f;
		Presentation.m_RenderOffsetX = CHAT_ENTRY_OFFSET_X * FadeEase;
		Presentation.m_RenderOffsetY = 0.0f;
		Presentation.m_RenderAlpha = 1.0f - FadeEase;
		Presentation.m_RenderScale = 1.0f;
		Presentation.m_State = EPresentationState::EXITING;
		return;
	}

	Presentation.m_LayoutVisibility = 1.0f;
	Presentation.m_RenderOffsetX = 0.0f;
	Presentation.m_RenderOffsetY = 0.0f;
	Presentation.m_RenderAlpha = 1.0f;
	Presentation.m_RenderScale = 1.0f;
	Presentation.m_State = EPresentationState::VISIBLE;
}

inline float CChat::SmoothPresentationY(float CurrentY, float TargetY, float DeltaSeconds)
{
	DeltaSeconds = std::clamp(DeltaSeconds, 0.0f, CHAT_PRESENTATION_MAX_DELTA_SECONDS);
	if(!std::isfinite(CurrentY) || !std::isfinite(TargetY))
		return TargetY;
	const float Blend = 1.0f - std::exp(-CHAT_RENDER_Y_SMOOTHING * DeltaSeconds);
	return CurrentY + (TargetY - CurrentY) * std::clamp(Blend, 0.0f, 1.0f);
}
#endif
