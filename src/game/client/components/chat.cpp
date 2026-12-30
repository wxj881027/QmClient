/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */

#include "chat.h"

#include <base/log.h>
#include <base/log_color.h>

#include <engine/config.h>
#include <engine/editor.h>
#include <engine/external/regex.h>
#include <engine/graphics.h>
#include <engine/keys.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>
#include <engine/shared/csv.h>
#include <engine/shared/qm_legacy_config.h>
#include <engine/shared/qm_storage_layout.h>
#include <engine/textrender.h>

#include <generated/protocol.h>
#include <generated/protocol7.h>

#include <game/client/QmUi/QmChatLineMenuLayout.h>
#include <game/client/QmUi/UiButtonStyle.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/animstate.h>
#include <game/client/components/censor.h>
#include <game/client/components/console.h>
#include <game/client/components/qmclient/chat_command_hud_render.h>
#include <game/client/components/qmclient/chat_command_preview.h>
#include <game/client/components/qmclient/chat_emoji_hud_render.h>
#include <game/client/components/qmclient/chat_gradient.h>
#include <game/client/components/qmclient/chat_input_layout.h>
#include <game/client/components/qmclient/chat_line_target.h>
#include <game/client/components/qmclient/chat_message_filter.h>
#include <game/client/components/qmclient/chat_scrollbar.h>
#include <game/client/components/qmclient/chat_wheel_shortcuts.h>
#include <game/client/components/qmclient/chat_whisper_targets.h>
#include <game/client/components/qmclient/colored_parts.h>
#include <game/client/components/qmclient/demo_display.h>
#include <game/client/components/qmclient/friend_heart_icon.h>
#include <game/client/components/qmclient/modes.h>
#include <game/client/components/qmclient/perf_logging.h>
#include <game/client/components/qmclient/qm_chat_avatar.h>
#include <game/client/components/qmclient/streamer_word_filter.h>
#include <game/client/components/skins.h>
#include <game/client/components/sounds.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/localization.h>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <new>
#include <string>
#include <unordered_set>

using QmWordFilterList::EWordFilterMode;

char CChat::ms_aDisplayText[MAX_LINE_LENGTH] = "";

struct SQmChatEmojiCursorLayout
{
	CUIRect m_Rect;
	float m_RequiredHeight;
};

static void MeasureSolidFriendHeart(ITextRender *pTextRender, CTextCursor *pCursor)
{
	const EFontPreset PreviousPreset = pTextRender->GetFontPreset();
	pTextRender->SetFontPreset(EFontPreset::DEFAULT_FONT);
	pTextRender->TextEx(pCursor, QM_FRIEND_HEART_ICON_WITH_SPACE);
	pTextRender->SetFontPreset(PreviousPreset);
}

static void AppendSolidFriendHeart(ITextRender *pTextRender, STextContainerIndex &TextContainerIndex, CTextCursor *pCursor, const ColorRGBA &Color)
{
	const ColorRGBA PreviousColor = pTextRender->GetTextColor();
	const EFontPreset PreviousPreset = pTextRender->GetFontPreset();
	pTextRender->TextColor(Color);
	pTextRender->SetFontPreset(EFontPreset::DEFAULT_FONT);
	pTextRender->CreateOrAppendTextContainer(TextContainerIndex, pCursor, QM_FRIEND_HEART_ICON_WITH_SPACE);
	pTextRender->SetFontPreset(PreviousPreset);
	pTextRender->TextColor(PreviousColor);
}

static SQmChatEmojiCursorLayout LayoutQmChatEmoji(CTextCursor &Cursor, float Size)
{
	// 图片作为一个不可拆分的字符参与聊天行的换行和高度计算。
	const float TextLineHeight = Cursor.m_AlignedFontSize + Cursor.m_AlignedLineSpacing > 0.0f ?
					     Cursor.m_AlignedFontSize + Cursor.m_AlignedLineSpacing :
					     Cursor.m_FontSize;
	const float LineRight = Cursor.m_StartX + Cursor.m_LineWidth;
	float EmojiSize = QmChatEmojiFitSize(Size, LineRight - Cursor.m_X);
	if(EmojiSize <= 0.0f)
	{
		if(Cursor.m_LineWidth > 0.0f && Cursor.m_X > Cursor.m_StartX)
		{
			Cursor.m_X = Cursor.m_StartX;
			Cursor.m_Y += TextLineHeight;
			++Cursor.m_LineCount;
			EmojiSize = QmChatEmojiFitSize(Size, Cursor.m_LineWidth);
		}
		if(EmojiSize <= 0.0f)
			EmojiSize = Size;
	}

	const float AlignedFontSize = Cursor.m_AlignedFontSize > 0.0f ? Cursor.m_AlignedFontSize : Cursor.m_FontSize;
	// 表情按文字基线对齐时会向光标顶部伸出；把光标的图片位置下移同样的
	// 伸出量，使图片完整落在本行的垂直预算内，而不侵入上一行。
	Cursor.m_Y += std::max(0.0f, EmojiSize - AlignedFontSize);
	const CUIRect Rect = {Cursor.m_X, Cursor.m_Y + QmChatEmojiBaselineOffset(AlignedFontSize, EmojiSize), EmojiSize, EmojiSize};
	Cursor.m_X += EmojiSize;
	Cursor.m_LongestLineWidth = std::max(Cursor.m_LongestLineWidth, Cursor.m_X - Cursor.m_StartX);
	Cursor.m_MaxCharacterHeight = std::max(Cursor.m_MaxCharacterHeight, EmojiSize);
	return {Rect, std::max(Cursor.Height(), Rect.y - Cursor.m_StartY + EmojiSize)};
}

static void PushUniqueWord(std::vector<std::string> &OutWords, const std::string &Word)
{
	if(std::find(OutWords.begin(), OutWords.end(), Word) == OutWords.end())
		OutWords.push_back(Word);
}

namespace
{
	struct CBlockWordsCache
	{
		std::string m_List;
		EWordFilterMode m_Mode = EWordFilterMode::BOTH;
		uint64_t m_FileRevision = 0;
		std::vector<std::string> m_Words;
		std::vector<Regex> m_Regexes;
	};

	static constexpr const char *QM_CHAT_LOG_DIR = qm_storage::CONTENT_CHAT_LOG_DIR;
	static constexpr const char *QM_CHAT_LOG_PREFIX = "auto_chat_";
	static constexpr const char *QM_CHAT_LOG_EXTENSION = ".txt";

	struct SChatLogCleanupData
	{
		IStorage *m_pStorage = nullptr;
		time_t m_CutoffDate = 0;
	};

	static bool ExtractChatLogDate(const char *pFilename, time_t *pTimestamp)
	{
		const char *pDate = str_startswith(pFilename, QM_CHAT_LOG_PREFIX);
		if(pDate == nullptr || !str_endswith(pFilename, QM_CHAT_LOG_EXTENSION))
			return false;

		if(str_length(pFilename) != str_length(QM_CHAT_LOG_PREFIX) + 10 + str_length(QM_CHAT_LOG_EXTENSION))
			return false;

		char aDate[11];
		str_truncate(aDate, sizeof(aDate), pDate, 10);
		return timestamp_from_str(aDate, "%Y-%m-%d", pTimestamp);
	}

	static int ChatLogCleanupCallback(const char *pName, int IsDir, int DirType, void *pUser)
	{
		if(IsDir)
			return 0;

		SChatLogCleanupData *pData = (SChatLogCleanupData *)pUser;
		time_t FileDate = 0;
		if(!ExtractChatLogDate(pName, &FileDate) || FileDate >= pData->m_CutoffDate)
			return 0;

		char aFilename[IO_MAX_PATH_LENGTH];
		str_format(aFilename, sizeof(aFilename), "%s/%s", QM_CHAT_LOG_DIR, pName);
		if(!pData->m_pStorage->RemoveFile(aFilename, DirType))
			log_error("chat", "Failed to remove old chat log '%s'", aFilename);
		return 0;
	}

	static const char *ChatLogKind(int ClientId, int Team)
	{
		if(ClientId == -1)
			return "system";
		if(ClientId == -2)
			return "client";
		if(Team == TEAM_WHISPER_SEND)
			return "whisper-send";
		if(Team == TEAM_WHISPER_RECV)
			return "whisper-recv";
		if(Team == 1)
			return "team";
		return "public";
	}
} // namespace

static void UpdateBlockWordsCache(CBlockWordsCache &Cache, const QmWordFilterList::CFileList &File)
{
	const auto Mode = static_cast<EWordFilterMode>(g_Config.m_QmBlockWordsMode);
	if(Cache.m_List == g_Config.m_QmBlockWordsList && Cache.m_Mode == Mode && Cache.m_FileRevision == File.Revision())
		return;

	Cache.m_List = g_Config.m_QmBlockWordsList;
	Cache.m_Mode = Mode;
	Cache.m_FileRevision = File.Revision();

	QmWordFilterList::ParseInline(Cache.m_List.c_str(), Cache.m_Words);
	std::unordered_set<std::string> Seen(Cache.m_Words.begin(), Cache.m_Words.end());
	for(const std::string &Word : File.Words())
		if(Seen.insert(Word).second)
			Cache.m_Words.push_back(Word);
	Cache.m_Regexes.clear();

	if(Mode == EWordFilterMode::REGEX || Mode == EWordFilterMode::BOTH)
	{
		Cache.m_Regexes.reserve(Cache.m_Words.size());
		for(const auto &Pattern : Cache.m_Words)
		{
			Regex Re(Pattern);
			if(!Re.error().empty())
			{
				log_error("blocklist", "Invalid regex: %s", Pattern.c_str());
				continue;
			}
			Cache.m_Regexes.push_back(std::move(Re));
		}
	}
}

static bool ReplaceLiteralWords(std::string &Text, const std::vector<std::string> &Words, char Replacement, bool MultiReplace, std::vector<std::string> *pMatched)
{
	bool AnyReplaced = false;

	for(const auto &Word : Words)
	{
		if(Word.empty())
			continue;

		std::string Result;
		const char *pCursor = Text.c_str();
		const char *pMatchEnd = nullptr;
		bool WordReplaced = false;

		while(const char *pMatch = str_utf8_find_nocase(pCursor, Word.c_str(), &pMatchEnd))
		{
			Result.append(pCursor, pMatch - pCursor);
			if(MultiReplace)
				Result.append(pMatchEnd - pMatch, Replacement);
			else
				Result.push_back(Replacement);
			pCursor = pMatchEnd;
			WordReplaced = true;
		}

		if(WordReplaced)
		{
			Result.append(pCursor);
			Text.swap(Result);
			AnyReplaced = true;
			if(pMatched)
				PushUniqueWord(*pMatched, Word);
		}
	}

	return AnyReplaced;
}

static bool ReplaceRegexWords(std::string &Text, std::vector<Regex> &Regexes, char Replacement, bool MultiReplace, std::vector<std::string> *pMatched)
{
	bool AnyReplaced = false;

	for(Regex &Re : Regexes)
	{
		bool RegexMatched = false;
		std::string Result = Re.replace(Text, true, [&](const std::string &Str, int, int Group) {
			if(Group != 0)
				return std::string();
			RegexMatched = true;
			if(pMatched)
				PushUniqueWord(*pMatched, Str);
			if(MultiReplace)
				return std::string(Str.size(), Replacement);
			return std::string(1, Replacement);
		});

		if(RegexMatched)
		{
			Text.swap(Result);
			AnyReplaced = true;
		}
	}

	return AnyReplaced;
}

static bool ApplyBlockWords(std::string &Text, std::vector<std::string> *pMatched, const QmWordFilterList::CFileList &File)
{
	if(!g_Config.m_QmBlockWordsEnabled || (g_Config.m_QmBlockWordsList[0] == '\0' && File.Words().empty()))
		return false;

	static CBlockWordsCache s_Cache;
	UpdateBlockWordsCache(s_Cache, File);
	if(s_Cache.m_Words.empty())
		return false;

	const char Replacement = g_Config.m_QmBlockWordsReplacementChar[0] != '\0' ? g_Config.m_QmBlockWordsReplacementChar[0] : '*';
	const bool MultiReplace = g_Config.m_QmBlockWordsMultiReplace != 0;
	const auto Mode = s_Cache.m_Mode;

	bool Replaced = false;
	if(Mode == EWordFilterMode::REGEX || Mode == EWordFilterMode::BOTH)
		Replaced |= ReplaceRegexWords(Text, s_Cache.m_Regexes, Replacement, MultiReplace, pMatched);
	if(Mode == EWordFilterMode::LITERAL || Mode == EWordFilterMode::BOTH)
		Replaced |= ReplaceLiteralWords(Text, s_Cache.m_Words, Replacement, MultiReplace, pMatched);

	return Replaced;
}

CChat::CLine::CLine()
{
	m_TextContainerIndex.Reset();
	m_BodyTextContainerIndex.Reset();
	m_TextYOffset = 0.0f;
	m_ContentWidth = 0.0f;
	CChat::ResetPresentationState(m_Presentation);
	m_DiagnosticPresentationState = -1;
	m_DiagnosticCollapsedSkipLogged = false;
	m_DiagnosticInvalidTextLogged = false;
	m_ForceVisible = false;
	m_ConsoleSuppressed = false;
	m_ServerMessageClass = QmHudNotifications::EServerMessageClass::None;
}

void CChat::CLine::DeleteTextContainers(ITextRender *pTextRender)
{
	pTextRender->DeleteTextContainer(m_TextContainerIndex);
	pTextRender->DeleteTextContainer(m_BodyTextContainerIndex);
	for(auto &Badge : m_vTitleBadges)
		Badge.DeleteText(pTextRender);
	m_vDeveloperBadgeRects.clear();
	m_vTitleBadges.clear();
	m_vInlineEmojis.clear();
}

void CChat::CLine::Reset(CChat &This)
{
	DeleteTextContainers(This.TextRender());
	// 气泡几何按行缓存：清行时一起清掉，避免旧半径/旧矩形被下一帧继续用。
	m_BackgroundRect = {};
	m_BackgroundRounding = 0.0f;
	m_Initialized = false;
	m_Time = 0;
	m_aText[0] = '\0';
	m_aName[0] = '\0';
	m_aWhisperPeer[0] = '\0';
	m_aQmTitle[0] = '\0';
	m_DeveloperBadge = false;
	m_LocalTitleAuthor = false;
	m_TitleAppearance = {};
	m_EmojiMessage = {};
	m_LocalOriginalEmojiMask = 0;
	m_ChatEmojiImageLayout = false;
	m_ChatEmojiRect = {};
	m_ReadyInlineEmojiMask = 0;
	m_SponsorChatStyle = EQmSponsorChatStyle::NONE;
	m_RenderSponsorChatStyle = EQmSponsorChatStyle::NONE;
	m_ColorPreparationPending = false;
	m_QmTitleBobPadding = 0.0f;
	m_Layout = {};
	m_TextYOffset = 0.0f;
	m_ContentWidth = 0.0f;
	CChat::ResetPresentationState(m_Presentation);
	m_DiagnosticPresentationState = -1;
	m_DiagnosticCollapsedSkipLogged = false;
	m_DiagnosticInvalidTextLogged = false;
	m_Friend = false;
	m_ForceVisible = false;
	m_ConsoleSuppressed = false;
	m_ServerMessageClass = QmHudNotifications::EServerMessageClass::None;
	m_TimesRepeated = 0;
	m_vMergedAuthors.clear();
	m_pManagedTeeRenderInfo = nullptr;
	m_pExportMetadata.reset();
	m_pTranslateResponse = nullptr;
	m_LocalOriginal.clear();

	// 递增翻译 ID，标记内容已变更
	// 溢出保护：跳过 0，避免与默认值冲突
	if(m_TranslationId < std::numeric_limits<unsigned int>::max())
		m_TranslationId++;
	else
		m_TranslationId = 1;
}

static float ClampPresentationProgress(float Value)
{
	return std::clamp(Value, 0.0f, 1.0f);
}

static bool ShouldCensorChatInput(const char *pInput)
{
	return CQmIslandMessages::PrivateMode() &&
	       (str_startswith(pInput, "/login ") ||
		       str_startswith(pInput, "/register ") ||
		       str_startswith(pInput, "/code ") ||
		       str_startswith(pInput, "/timeout ") ||
		       str_startswith(pInput, "/save ") ||
		       str_startswith(pInput, "/load "));
}

CChat::CChat()
{
	QmTrackChatHistoryCursor(m_History, m_pHistoryEntry);
	m_Mode = MODE_NONE;
	m_WhisperClientId = -1;
	m_aWhisperName[0] = '\0';
	m_LargeAreaOpenTick = 0;
	m_LastPresentationShowLargeArea = false;
	m_PendingConsoleLineIndex = -1;
	ResetPendingEchoRepeat();
	m_BacklogCurLine = 0;
	m_HistoryScrollAppliedLine = 0;
	m_HistoryWheelSteps = 0;

	m_Input.SetCalculateOffsetCallback([this]() { return m_IsInputCensored; });
	m_Input.SetDisplayTextCallback([this](char *pStr, size_t NumChars) {
		m_IsInputCensored = false;
		if(ShouldCensorChatInput(pStr))
		{
			bool Censor = false;
			const size_t NumLetters = std::min(NumChars, sizeof(ms_aDisplayText) - 1);
			for(size_t i = 0; i < NumLetters; ++i)
			{
				if(Censor)
					ms_aDisplayText[i] = '*';
				else
					ms_aDisplayText[i] = pStr[i];
				if(pStr[i] == ' ')
				{
					Censor = true;
					m_IsInputCensored = true;
				}
			}
			ms_aDisplayText[NumLetters] = '\0';
			return ms_aDisplayText;
		}
		return pStr;
	});

	m_EmojiCompletionListLength = 0;
	m_aEmojiCompletionColon[0] = '\0';
}

void CChat::RegisterCommand(const char *pName, const char *pParams, const char *pHelpText)
{
	// Don't allow duplicate commands.
	for(const auto &Command : m_vServerCommands)
		if(str_comp(Command.m_aName, pName) == 0)
			return;

	m_vServerCommands.emplace_back(pName, pParams, pHelpText);
	m_ServerCommandsNeedSorting = true;
	++m_ServerCommandsRevision;
}

void CChat::UnregisterCommand(const char *pName)
{
	m_vServerCommands.erase(std::remove_if(m_vServerCommands.begin(), m_vServerCommands.end(), [pName](const CCommand &Command) { return str_comp(Command.m_aName, pName) == 0; }), m_vServerCommands.end());
	++m_ServerCommandsRevision;
}

const CChat::CCommand *CChat::FindServerCommand(const char *pName) const
{
	for(const CCommand &Command : m_vServerCommands)
	{
		if(str_comp_nocase(Command.m_aName, pName) == 0)
			return &Command;
	}
	return nullptr;
}

bool CChat::BuildCommandUsagePreview(const char *pInput, char *pBuf, size_t BufSize) const
{
	// 先按命令名查服务端下发的指令说明，再交给纯格式化模块生成提示文本
	char aCommand[QmChatCommandPreview::TOKEN_LENGTH];
	const QmChatCommandPreview::SCommandInfo *pCommandInfo = nullptr;
	QmChatCommandPreview::SCommandInfo CommandInfo;
	if(QmChatCommandPreview::ReadCommandName(pInput, aCommand, sizeof(aCommand)))
	{
		if(const CCommand *pCommand = FindServerCommand(aCommand))
		{
			CommandInfo.m_pName = pCommand->m_aName;
			CommandInfo.m_pParams = pCommand->m_aParams;
			CommandInfo.m_pHelpText = pCommand->m_aHelpText;
			pCommandInfo = &CommandInfo;
		}
	}
	return QmChatCommandPreview::Build(pInput, pCommandInfo, pBuf, BufSize);
}

void CChat::HideCompletionHuds(bool KeepEmojiButtonPress)
{
	m_CommandHud.Hide();
	m_EmojiHud.Hide();
	m_InlineEmoji.Hide();
	if(!KeepEmojiButtonPress)
	{
		m_EmojiButtonInput.Reset();
		m_TouchEmojiPressed = false;
	}
	m_TouchEmojiPanelPressed = false;
}

void CChat::ToggleEmojiBrowser()
{
	if(Input()->HasComposition())
	{
		Input()->StopTextInput();
		Input()->StartTextInput();
	}
	m_EmojiHud.ToggleBrowser(m_Input.GetString(), m_Input.GetCursorOffset());
	m_InlineEmoji.Hide();
}

bool CChat::InlineEmojiAvailable() const
{
	return g_Config.m_QmChatInlineEmoji && m_Input.IsActive() && !m_CompletionUsed &&
	       !m_CommandHud.HasCandidates() && !m_EmojiHud.OwnsEmojiInput();
}

void CChat::RenderCompletionHuds(float FontSize)
{
	const vec2 MousePos = GetChatMousePos();
	QmRenderChatCommandHud(m_CommandHud, Ui(), TextRender(), MousePos);
	QmRenderChatEmojiHud(m_EmojiHud, Ui(), TextRender(), MousePos, &GameClient()->m_QmChatEmoji);
	QmRenderChatInlineEmoji(m_InlineEmoji, *Ui(), m_Input.GetCaretPosition(), m_InputTextRect, FontSize);
}

void CChat::RefreshPlayerRosterRevision()
{
	uint64_t Hash = 14695981039346656037ULL;
	const auto MixByte = [&](uint8_t Byte) {
		Hash ^= Byte;
		Hash *= 1099511628211ULL;
	};
	const auto MixInt = [&](int Value) {
		const uint32_t Bits = static_cast<uint32_t>(Value);
		MixByte(static_cast<uint8_t>(Bits & 0xFF));
		MixByte(static_cast<uint8_t>((Bits >> 8) & 0xFF));
		MixByte(static_cast<uint8_t>((Bits >> 16) & 0xFF));
		MixByte(static_cast<uint8_t>((Bits >> 24) & 0xFF));
	};

	const int LocalClientId = GameClient()->m_Snap.m_LocalClientId;
	const int LocalTeam = LocalClientId >= 0 && LocalClientId < MAX_CLIENTS ? GameClient()->m_Teams.Team(LocalClientId) : TEAM_FLOCK;
	MixInt(LocalClientId);
	MixInt(LocalTeam);
	for(const auto *pPlayerInfo : GameClient()->m_Snap.m_apInfoByName)
	{
		if(pPlayerInfo == nullptr)
			continue;
		const int ClientId = pPlayerInfo->m_ClientId;
		if(ClientId < 0 || ClientId >= MAX_CLIENTS)
			continue;
		const CGameClient::CClientData &ClientData = GameClient()->m_aClients[ClientId];
		if(!ClientData.m_Active || ClientData.m_aName[0] == '\0')
			continue;
		MixInt(ClientId);
		MixByte(ClientData.m_Friend ? 1 : 0);
		MixInt(GameClient()->m_Teams.Team(ClientId));
		for(const unsigned char *pCur = reinterpret_cast<const unsigned char *>(ClientData.m_aName); *pCur != '\0'; ++pCur)
			MixByte(*pCur);
		MixByte(0xFF);
		for(const unsigned char *pCur = reinterpret_cast<const unsigned char *>(ClientData.m_aClan); *pCur != '\0'; ++pCur)
			MixByte(*pCur);
		MixByte(0xFE);
	}
	if(Hash != m_LastPlayerRosterHash)
	{
		m_LastPlayerRosterHash = Hash;
		++m_PlayerRosterRevision;
	}
}

bool CChat::ServerSupportsWhisperCommand() const
{
	return !m_ServerSupportsCommandInfo || FindServerCommand("w") != nullptr || FindServerCommand("whisper") != nullptr;
}

uint64_t CChat::CommandHudSourceRevision(bool *pOutHasPendingWhisper) const
{
	const auto GetLiveName = [this](int ClientId) -> const char * {
		if(ClientId < 0 || ClientId >= MAX_CLIENTS || GameClient()->IsLocalClientId(ClientId))
			return nullptr;
		const auto &ClientData = GameClient()->m_aClients[ClientId];
		return ClientData.m_Active && ClientData.m_aName[0] != '\0' ? ClientData.m_aName : nullptr;
	};
	const bool HasPendingWhisper = m_InteractionTracker.PendingWhisperClientId(time(), time_freq(), GetLiveName) >= 0;
	if(pOutHasPendingWhisper != nullptr)
		*pOutHasPendingWhisper = HasPendingWhisper;

	uint64_t Hash = 14695981039346656037ULL;
	const auto Mix64 = [&](uint64_t Value) {
		Hash ^= Value;
		Hash *= 1099511628211ULL;
	};
	Mix64(m_ServerCommandsRevision);
	Mix64(m_CommandUsage.Revision());
	Mix64(m_InteractionTracker.Revision());
	Mix64(m_PlayerRosterRevision);
	Mix64(static_cast<uint64_t>(m_Mode));
	Mix64(HasPendingWhisper ? 1ULL : 0ULL);
	Mix64(m_ServerSupportsCommandInfo ? 1ULL : 0ULL);
	return Hash;
}

bool CChat::HandleCommandHudInput(const IInput::CEvent &Event)
{
	if(!m_CommandHud.MatchesSource(CommandHudSourceRevision()))
		m_CommandHud.Hide();
	const char *pInput = m_Input.GetString();
	const size_t Cursor = m_Input.GetCursorOffset();
	if(Event.m_Flags & IInput::FLAG_PRESS)
	{
		if(Event.m_Key == KEY_ESCAPE && m_EmojiHud.Active())
		{
			m_EmojiHud.Dismiss();
			return true;
		}
		if(Event.m_Key == KEY_UP || Event.m_Key == KEY_DOWN)
		{
			const int Direction = Event.m_Key == KEY_UP ? -1 : 1;
			if(m_CommandHud.MoveSelection(Direction, pInput, Cursor, !m_EditingNewLine))
				return true;
			return m_EmojiHud.MoveSelection(Direction, pInput, Cursor, !m_EditingNewLine);
		}
		if(Event.m_Key == KEY_LEFT || Event.m_Key == KEY_RIGHT)
		{
			if(m_EmojiHud.MoveSelectionHorizontal(Event.m_Key == KEY_LEFT ? -1 : 1, pInput, Cursor, !m_EditingNewLine))
				return true;
			if(Event.m_Key == KEY_RIGHT && !Input()->ShiftIsPressed() && !Input()->ModifierIsPressed() && !Input()->AltIsPressed() && !m_Input.HasSelection())
			{
				std::string Completion;
				size_t NewCursor = 0;
				if(m_CommandHud.AcceptGhost(pInput, Cursor, Completion, NewCursor, !m_EditingNewLine))
				{
					ApplyCommandHudCompletion(Completion, NewCursor);
					return true;
				}
			}
			return false;
		}
		if(Event.m_Key == KEY_TAB && !m_Input.HasSelection())
		{
			if(Input()->ShiftIsPressed())
			{
				if(m_CommandHud.MoveSelection(-1, pInput, Cursor, !m_EditingNewLine))
					return true;
			}
			else
			{
				std::string Completion;
				size_t NewCursor = 0;
				if(m_CommandHud.AcceptCompletion(pInput, Cursor, Completion, NewCursor, !m_EditingNewLine) ||
					m_EmojiHud.CompleteSelected(pInput, Cursor, Completion, NewCursor))
				{
					ApplyCommandHudCompletion(Completion, NewCursor);
					return true;
				}
			}
		}
		if((Event.m_Key == KEY_RETURN || Event.m_Key == KEY_KP_ENTER) && !Input()->KeyIsPressed(KEY_LCTRL) && !Input()->KeyIsPressed(KEY_RCTRL))
		{
			std::string Completion;
			size_t NewCursor = 0;
			if(m_CommandHud.CompleteSelected(pInput, Cursor, Completion, NewCursor) ||
				m_EmojiHud.CompleteSelected(pInput, Cursor, Completion, NewCursor))
			{
				ApplyCommandHudCompletion(Completion, NewCursor);
				return true;
			}
			return false;
		}
	}
	const vec2 MousePos = GetChatMousePos();
	if((Event.m_Flags & IInput::FLAG_PRESS) && (Event.m_Key == KEY_MOUSE_WHEEL_UP || Event.m_Key == KEY_MOUSE_WHEEL_DOWN))
	{
		const int Direction = Event.m_Key == KEY_MOUSE_WHEEL_UP ? -1 : 1;
		if(m_CommandHud.Scroll(MousePos.x, MousePos.y, Direction, pInput, Cursor))
			return true;
		return m_EmojiHud.Scroll(MousePos.x, MousePos.y, Direction, pInput, Cursor);
	}
	if(Event.m_Key != KEY_MOUSE_1)
		return false;

	if(Event.m_Flags & IInput::FLAG_PRESS)
	{
		const bool CommandPressed = m_CommandHud.Press(MousePos.x, MousePos.y, pInput, Cursor);
		const bool EmojiPressed = m_EmojiHud.Press(MousePos.x, MousePos.y, pInput, Cursor);
		if(!CommandPressed && !EmojiPressed)
		{
			if(m_EmojiHud.Active())
			{
				m_EmojiHud.Dismiss();
				// 翻译按钮仍需收到这次按下，松手即可切换弹层。
				return !m_TranslateButton.m_RectValid || !CUIRect{m_TranslateButton.m_X, m_TranslateButton.m_Y, m_TranslateButton.m_W, m_TranslateButton.m_H}.Inside(GetChatLocalMousePos());
			}
			return false;
		}
		// 补全浮层按下不能同时开始输入框选字或聊天记录拖选。
		m_Input.GetMouseSelection()->m_Selecting = false;
		m_MouseIsPress = false;
		return true;
	}
	if(Event.m_Flags & IInput::FLAG_RELEASE)
	{
		const bool WasPressed = m_CommandHud.IsPressed() || m_EmojiHud.IsPressed();
		std::string Completion;
		size_t NewCursor = 0;
		if(m_CommandHud.Release(MousePos.x, MousePos.y, pInput, Cursor, Completion, NewCursor) ||
			m_EmojiHud.Release(MousePos.x, MousePos.y, pInput, Cursor, Completion, NewCursor))
			ApplyCommandHudCompletion(Completion, NewCursor);
		return WasPressed;
	}
	return false;
}

void CChat::ApplyCommandHudCompletion(const std::string &Completion, size_t Cursor)
{
	// 容量不足时保留原草稿和后半段文字，不插入半个短码。
	size_t Bytes, Chars;
	str_utf8_stats(Completion.c_str(), m_Input.GetMaxSize(), m_Input.GetMaxChars(), &Bytes, &Chars);
	if(Bytes != Completion.size())
		return;
	m_Input.Set(Completion.c_str());
	m_Input.SetCursorOffset(std::min(Cursor, m_Input.GetLength()));
	m_Input.SelectNothing();
	m_CompletionChosen = -1;
	m_CompletionUsed = false;
	m_EmojiCompletionListLength = 0;
	m_aEmojiCompletionColon[0] = '\0';
}

void CChat::UpdateCommandHudCandidates()
{
	const char *pInput = m_Input.GetString();
	const size_t Cursor = m_Input.GetCursorOffset();
	if(g_Config.m_QmChatEmojiCompletion && m_EmojiHud.Browsing(pInput, Cursor))
	{
		m_CommandHud.Hide();
		return;
	}
	bool HasPendingWhisper = false;
	const uint64_t SourceRevision = CommandHudSourceRevision(&HasPendingWhisper);
	const auto GetLiveName = [this](int ClientId) -> const char * {
		if(ClientId < 0 || ClientId >= MAX_CLIENTS || GameClient()->IsLocalClientId(ClientId))
			return nullptr;
		const auto &ClientData = GameClient()->m_aClients[ClientId];
		return ClientData.m_Active && ClientData.m_aName[0] != '\0' ? ClientData.m_aName : nullptr;
	};

	if(m_CommandHud.BeginUpdate(pInput, Cursor, g_Config.m_QmChatCommandCompletion != 0, SourceRevision))
	{
		const int PendingWhisperId = m_InteractionTracker.PendingWhisperClientId(time(), time_freq(), GetLiveName);
		if(m_CommandHud.Source() == CQmChatCommandHud::ESource::SERVER)
		{
			// 仅在收到私信后的首次聊天会话内（待回复未消费）把 /w A 置顶到 / 与 /w，
			// 关闭后再呼出恢复常规命令列表，手动输入 /w 后仍可在玩家候选顶部找到最近私聊对象。
			if(m_Mode != MODE_WHISPER && PendingWhisperId >= 0 && ServerSupportsWhisperCommand())
			{
				if(const char *pPeerName = GetLiveName(PendingWhisperId))
				{
					const char *pPrefix = pInput + 1;
					size_t PrefixLen = 0;
					while(pPrefix[PrefixLen] != '\0' && !str_isspace(pPrefix[PrefixLen]))
						++PrefixLen;
					const std::string Prefix(pPrefix, PrefixLen);
					const bool HasShortW = !m_ServerSupportsCommandInfo || FindServerCommand("w") != nullptr;
					const bool HasLongWhisper = !m_ServerSupportsCommandInfo || FindServerCommand("whisper") != nullptr;
					const char *pQuickDetail = Localize("Reply to whisper");
					if(HasShortW && (Prefix.empty() || str_startswith_nocase("w", Prefix.c_str())))
					{
						const std::string QuickCmd = QmChatCommandContext::FormatWhisperCommand("w", pPeerName, false);
						m_CommandHud.AddQuickCommand("w", QuickCmd.c_str(), pQuickDetail, true);
						m_OfferedPendingWhisperSeq = m_InteractionTracker.PendingWhisperSeq();
					}
					else if(HasLongWhisper && str_startswith_nocase("whisper", Prefix.c_str()))
					{
						const std::string QuickCmd = QmChatCommandContext::FormatWhisperCommand("whisper", pPeerName, false);
						m_CommandHud.AddQuickCommand("whisper", QuickCmd.c_str(), pQuickDetail, true);
						m_OfferedPendingWhisperSeq = m_InteractionTracker.PendingWhisperSeq();
					}
				}
			}
			for(const auto &Command : m_vServerCommands)
				m_CommandHud.AddServerCommand(Command.m_aName, Command.m_aParams, Localize(Command.m_aHelpText), m_CommandUsage.Lookup(Command.m_aName));
		}
		else if(m_CommandHud.Source() == CQmChatCommandHud::ESource::ARGUMENT)
		{
			const std::string &CmdName = m_CommandHud.ArgumentCommandName();
			const CCommand *pCommand = FindServerCommand(CmdName.c_str());
			const bool IsWhisperAlias = str_comp_nocase(CmdName.c_str(), "w") == 0 || str_comp_nocase(CmdName.c_str(), "whisper") == 0;
			if(pCommand != nullptr || !m_ServerSupportsCommandInfo || IsWhisperAlias)
			{
				const char *pParams = pCommand != nullptr ? pCommand->m_aParams : nullptr;
				const char *pHelp = pCommand != nullptr ? Localize(pCommand->m_aHelpText) : "";
				if(m_CommandHud.ResolveArgumentSpec(pParams, pHelp))
				{
					if(m_CommandHud.ArgumentKind() == QmChatCommandContext::EArgKind::PLAYER)
					{
						const int LocalClientId = GameClient()->m_Snap.m_LocalClientId;
						const int LocalTeam = LocalClientId >= 0 && LocalClientId < MAX_CLIENTS ? GameClient()->m_Teams.Team(LocalClientId) : TEAM_FLOCK;
						const bool ExcludeLocal = m_CommandHud.ArgumentExcludesLocal();
						for(const auto *pPlayerInfo : GameClient()->m_Snap.m_apInfoByName)
						{
							if(pPlayerInfo == nullptr)
								continue;
							const int ClientId = pPlayerInfo->m_ClientId;
							if(ClientId < 0 || ClientId >= MAX_CLIENTS)
								continue;
							const CGameClient::CClientData &ClientData = GameClient()->m_aClients[ClientId];
							if(!ClientData.m_Active || ClientData.m_aName[0] == '\0')
								continue;
							const bool IsLocal = GameClient()->IsLocalClientId(ClientId);
							if(ExcludeLocal && IsLocal)
								continue;

							const auto &Entry = m_InteractionTracker.Entry(ClientId);
							int ContextTier = 6;
							uint64_t RecencySeq = 0;
							const char *pDetail = ClientData.m_aClan[0] != '\0' ? ClientData.m_aClan : Localize("Player");
							if(ClientId == PendingWhisperId)
							{
								ContextTier = 0;
								RecencySeq = Entry.m_WhisperRecvSeq;
								pDetail = Localize("Reply to whisper");
							}
							else if(Entry.m_WhisperRecvSeq > 0 && Entry.m_WhisperRecvSeq >= Entry.m_WhisperSendSeq)
							{
								ContextTier = 1;
								RecencySeq = Entry.m_WhisperRecvSeq;
								pDetail = Localize("Recent whisper");
							}
							else if(Entry.m_WhisperSendSeq > 0)
							{
								ContextTier = 2;
								RecencySeq = Entry.m_WhisperSendSeq;
								pDetail = Localize("Recent whisper");
							}
							else if(Entry.m_MentionSeq > 0)
							{
								ContextTier = 3;
								RecencySeq = Entry.m_MentionSeq;
								pDetail = Localize("Mentioned you");
							}
							else if(!IsLocal && LocalTeam != TEAM_FLOCK && LocalTeam != TEAM_SUPER && GameClient()->m_Teams.Team(ClientId) == LocalTeam)
							{
								ContextTier = 4;
								pDetail = Localize("Same team");
							}
							else if(ClientData.m_Friend)
							{
								ContextTier = 5;
								pDetail = Localize("Friend");
							}
							m_CommandHud.AddPlayerCandidate(ClientData.m_aName, pDetail, ContextTier, RecencySeq);
						}
					}
					else if(m_CommandHud.ArgumentKind() == QmChatCommandContext::EArgKind::COMMAND)
					{
						for(const auto &Command : m_vServerCommands)
							m_CommandHud.AddCommandArgumentCandidate(Command.m_aName, Localize(Command.m_aHelpText));
					}
				}
			}
		}
		else if(m_CommandHud.NeedsEmptyInputGhost())
		{
			if(m_Mode == MODE_ALL && HasPendingWhisper && ServerSupportsWhisperCommand())
			{
				if(const char *pPeerName = GetLiveName(PendingWhisperId))
				{
					const char *pWhisperCmd = (!m_ServerSupportsCommandInfo || FindServerCommand("w") != nullptr) ? "w" : "whisper";
					const std::string Ghost = QmChatCommandContext::FormatWhisperCommand(pWhisperCmd, pPeerName, true);
					m_CommandHud.SetEmptyInputGhost(Ghost.c_str());
					m_OfferedPendingWhisperSeq = m_InteractionTracker.PendingWhisperSeq();
				}
			}
		}
		m_CommandHud.EndUpdate();
	}
	// 命令/参数候选激活时优先由命令补全处理，不叠加表情宫格；自由正文参数位仍交给表情补全。
	if(m_CommandHud.HasCandidates())
	{
		m_EmojiHud.Hide();
		return;
	}
	if(m_EmojiHud.BeginUpdate(pInput, Cursor, g_Config.m_QmChatEmojiCompletion != 0))
	{
		for(const auto &Emoji : QM_CHAT_EMOJI_DEFINITIONS)
			m_EmojiHud.AddEmoji(Emoji);
		m_EmojiHud.EndUpdate();
	}
}

void CChat::RenderCommandHud(float X, float Bottom, float Width, float FontSize, const CUIRect &ChatRect, const CUIRect &TargetRect)
{
	UpdateCommandHudCandidates();
	const float Scale = ChatRect.w > 0.0f ? TargetRect.w / ChatRect.w : 1.0f;
	const float OffsetX = TargetRect.x - ChatRect.x * Scale;
	const float OffsetY = TargetRect.y - ChatRect.y * Scale;
	m_CommandHud.SetInputTransform(OffsetX, OffsetY, Scale);
	m_EmojiHud.SetInputTransform(OffsetX, OffsetY, Scale);
	float ScreenLeft, ScreenTop, ScreenRight, ScreenBottom;
	Graphics()->GetScreen(&ScreenLeft, &ScreenTop, &ScreenRight, &ScreenBottom);
	const float ScreenMargin = 4.0f / std::max(Scale, 0.01f);
	Bottom = std::min(Bottom, ScreenBottom - ScreenMargin);
	const float AvailableHeight = std::max(0.0f, Bottom - ScreenTop - ScreenMargin);
	m_CommandHud.SetLayout(X, Bottom, Width, AvailableHeight, FontSize, ScreenLeft + ScreenMargin, ScreenRight - ScreenMargin);
	m_EmojiHud.SetLayout(X, Bottom, AvailableHeight, FontSize, ScreenLeft + ScreenMargin, ScreenRight - ScreenMargin);
	m_InlineEmoji.Update(m_Input, *Input(), InlineEmojiAvailable(), GameClient()->UiRuntimeV2()->AnimRuntime());
}

void CChat::RebuildChat()
{
	for(auto &Line : m_aLines)
	{
		if(!Line.m_Initialized)
			continue;
		RefreshMessageNamePrefix(Line.m_ClientId, Line.m_aName, sizeof(Line.m_aName), g_Config.m_QmChatHideSystemPrefix != 0);
		Line.DeleteTextContainers(TextRender());
		Line.m_BackgroundRect = {};
		Line.m_BackgroundRounding = 0.0f;
		// recalculate sizes
		Line.m_Layout = {};
		Line.m_ChatEmojiRect = {};
		Line.m_ContentWidth = 0.0f;
		Line.m_Presentation.m_RenderYInitialized = false;
	}
}

void CChat::ClearLines()
{
	FlushPendingConsoleLine(true);
	for(auto &Line : m_aLines)
		Line.Reset(*this);
	m_BacklogCurLine = 0;
	m_HistoryScroll.Reset();
	m_HistoryScrollAppliedLine = 0;
	m_HistoryWheelSteps = 0;
	m_ScrollbarDragging = false;
	m_ScrollbarDragOffset = 0.0f;
	m_ChatInputMapRect = {};
	m_EmojiButtonRect = {};
	m_TranslateButton.m_RectValid = false;
	m_TranslateButton.m_Input.Reset();
	m_LastMousePos.reset();
	m_MouseIsPress = false;
	m_MousePress = vec2(0.0f, 0.0f);
	m_MouseRelease = vec2(0.0f, 0.0f);
	m_PrevShowChat = false;
	m_LargeAreaOpenTick = 0;
	m_LastPresentationShowLargeArea = false;
	// 清屏时直接丢弃上一段 echo 连续计数目标，避免清空后仍指向旧行。
	ResetPendingEchoRepeat();
}

int CChat::GetLineIndex(const CLine *pLine) const
{
	if(pLine == nullptr)
		return -1;

	// 计算指针在数组中的偏移量
	const CLine *pBegin = m_aLines;
	const CLine *pEnd = pBegin + MAX_LINES;

	if(pLine < pBegin || pLine >= pEnd)
		return -1; // 指针不在数组范围内

	return static_cast<int>(pLine - pBegin);
}

CChat::CLine *CChat::GetLineByIndex(int Index)
{
	if(Index < 0 || Index >= MAX_LINES)
		return nullptr;

	return &m_aLines[Index];
}

int CChat::CountInitializedLines() const
{
	int Count = 0;
	for(const CLine &Line : m_aLines)
	{
		if(Line.m_Initialized)
			++Count;
	}
	return Count;
}

float CChat::HistoryStartX() const
{
	// 手机端左侧有系统手势/边缘误触区，整体右移 10 个聊天单位（约 40px），
	// 否则输入行最左侧的翻译按钮有一半落在边缘区域，点不到。
	return QmChatHistoryStartX(g_Config.m_QmChatShowScrollbar != 0, g_Config.m_QmChatScrollbarRight != 0) + (QmUiMobilePlatform() ? 10.0f : 0.0f);
}

void CChat::UpdatePointerState()
{
	// 聊天不在 CUi 的菜单树里，游戏内 CUi 的鼠标帧不保证每帧推进；
	// 直接读原始触摸/鼠标，鼠标和触摸共用同一套聊天指针状态。
	const auto &vFingers = Input()->TouchFingerStates();
	if(!vFingers.empty())
	{
		const IInput::CTouchFingerState &Finger = vFingers.front();
		const bool NewFinger = !m_PointerFinger.has_value() || *m_PointerFinger != Finger.m_Finger;
		m_Pointer.m_LocalPos = SQmChatViewport{m_ChatInputMapRect, vec2(1, 1)}.ToLocal(Finger.m_Position);
		m_Pointer.m_Down = true;
		m_Pointer.m_Pressed = NewFinger;
		m_Pointer.m_SecondaryPressed = false;
		m_PointerFinger = Finger.m_Finger;
		return;
	}

	const vec2 WindowSize = vec2(std::max(1, Graphics()->WindowWidth()), std::max(1, Graphics()->WindowHeight()));
	if(!m_PointerFinger.has_value())
		m_Pointer.m_LocalPos = SQmChatViewport{m_ChatInputMapRect, WindowSize}.ToLocal(Ui()->UpdatedMousePos());
	m_Pointer.m_Down = Input()->KeyIsPressed(KEY_MOUSE_1);
	m_Pointer.m_Pressed = Input()->KeyPress(KEY_MOUSE_1);
	m_Pointer.m_SecondaryPressed = Input()->KeyPress(KEY_MOUSE_2);
	if(m_PointerFinger.has_value())
	{
		// 触摸刚结束：这一帧不把残留鼠标状态当成新点击；m_Down=false 负责收尾输入框选择。
		m_Pointer.m_Down = false;
		m_Pointer.m_Pressed = false;
		m_Pointer.m_SecondaryPressed = false;
		m_PointerFinger.reset();
	}
}

static bool ChatLinePassesFocusFilter(const SQmFocusModeDecisions &Focus, int ClientId, bool ForceVisible, QmHudNotifications::EServerMessageClass MessageClass)
{
	return ShouldRenderFocusFilteredChatLine(Focus.m_HidePlayerMessages, Focus.m_HideSystemInfoMessages, Focus.m_HideSystemPromptMessages,
		Focus.m_HideEchoMessages, ClientId, ForceVisible, MessageClass == QmHudNotifications::EServerMessageClass::BasicInfo);
}

static bool SkipChatHistoryLine(const SQmFocusModeDecisions &Focus, int ClientId, bool ForceVisible, QmHudNotifications::EServerMessageClass MessageClass, int &LinesToSkip)
{
	if(!ChatLinePassesFocusFilter(Focus, ClientId, ForceVisible, MessageClass))
		return true;
	// 滚动偏移按通过专注模式过滤的消息计数。
	if(LinesToSkip == 0)
		return false;
	--LinesToSkip;
	return true;
}

CChat::SQmChatHistoryExtent CChat::MeasureVisibleHistory(int BacklogLine, bool ShowLargeArea, float ExtraLineSpacing, float SplitGap, float ViewportHeight) const
{
	const SQmFocusModeDecisions Focus = GetQmFocusModeDecisions();
	const float Spacing = std::max(0.0f, ExtraLineSpacing);
	int aIndices[MAX_LINES];
	const int VisibleCount = CollectVisibleHistoryLineIndices(ShowLargeArea, BacklogLine, Focus, aIndices);

	SQmChatHistoryExtent Extent;
	float aRowExtents[MAX_LINES];
	int RowCount = 0;
	bool HasServerLine = false;
	bool HasPlayerLine = false;
	for(int VisibleIndex = 0; VisibleIndex < VisibleCount; ++VisibleIndex)
	{
		const CLine &Line = m_aLines[aIndices[VisibleIndex]];
		++Extent.m_Lines;
		const float LineFontSize = FontSizeForLine(Line.m_ClientId);
		const float FallbackHeight = LineFontSize + (g_Config.m_ClChatOld ? 0.0f : PaddingYForFontSize(LineFontSize));
		// 行高来自上一次排版（消息首次出现在可见区时量到的），与绘制用的是同一个值；
		// 还没量过的行按一行高估，宁可让滑块略长也不让它凭空缩短。
		const float MeasuredHeight = Line.m_Layout.HeightFor(ShowLargeArea);
		const float RowExtent = (MeasuredHeight >= 0.0f ? MeasuredHeight : FallbackHeight) + Spacing;
		Extent.m_Height += RowExtent;
		if(RowCount < MAX_LINES)
			aRowExtents[RowCount++] = RowExtent;
		if(ChatSplitViewEnabled())
		{
			if(IsServerInfoChatLine(Line.m_ClientId))
				HasServerLine = true;
			else
				HasPlayerLine = true;
		}
	}
	if(ChatSplitViewEnabled() && HasServerLine && HasPlayerLine)
		Extent.m_Height += std::max(0.0f, SplitGap);
	float FittingViewport = ViewportHeight;
	if(FittingViewport >= 0.0f && ChatSplitViewEnabled() && HasServerLine && HasPlayerLine)
		FittingViewport = std::max(0.0f, FittingViewport - std::max(0.0f, SplitGap));
	Extent.m_FittingLines = FittingViewport >= 0.0f ? QmChatOldestFittingLineCount(aRowExtents, RowCount, FittingViewport) : Extent.m_Lines;
	return Extent;
}

int CChat::CollectVisibleHistoryLineIndices(bool ShowLargeArea, int BacklogLine, const SQmFocusModeDecisions &Focus, int *paIndices) const
{
	int Count = 0;
	for(int i = 0, LinesToSkip = std::max(0, BacklogLine); i < MAX_LINES; ++i)
	{
		const int LineIndex = ((m_CurrentLine - i) + MAX_LINES) % MAX_LINES;
		const CLine &Line = m_aLines[LineIndex];
		if(!Line.m_Initialized)
			break;
		if(SkipChatHistoryLine(Focus, Line.m_ClientId, Line.m_ForceVisible, Line.m_ServerMessageClass, LinesToSkip))
			continue;
		if(!ShowLargeArea && Line.m_Presentation.m_State == EPresentationState::COLLAPSED)
			continue;
		paIndices[Count++] = LineIndex;
	}
	return Count;
}

bool CChat::UpdateHistoryTouchScroll(const CUIRect &ChatRect, float HeightLimit, float HistoryBottom, float LineHeight, int TotalVisibleLines, int VisibleLineCapacity, bool StartAllowed)
{
	// 手机端聊天历史：单指在历史区上下拖动按行滚动，最终仍修改 m_BacklogCurLine，
	// 与滚轮完全共用同一套状态和 ClampBacklogLine/RebuildChat 语义。
	const auto &vFingers = Input()->TouchFingerStates();
	if(vFingers.size() != 1 || LineHeight <= 0.0f)
	{
		m_HistoryTouchDrag.m_Active = false;
		return false;
	}
	const IInput::CTouchFingerState &Finger = vFingers.front();
	const vec2 ChatSize = vec2(m_ChatInputMapRect.w, m_ChatInputMapRect.h);
	if(ChatSize.x <= 0.0f || ChatSize.y <= 0.0f)
	{
		m_HistoryTouchDrag.m_Active = false;
		return false;
	}
	const vec2 TouchPos = Finger.m_Position * ChatSize;
	const bool InsideHistory =
		TouchPos.x >= ChatRect.x && TouchPos.x <= ChatRect.x + ChatRect.w &&
		TouchPos.y >= HeightLimit && TouchPos.y <= HistoryBottom;
	if(!m_HistoryTouchDrag.m_Active)
	{
		if(!StartAllowed || !InsideHistory)
			return false;
		m_HistoryTouchDrag.m_Active = true;
		m_HistoryTouchDrag.m_Finger = Finger.m_Finger;
		m_HistoryTouchDrag.m_AccumY = 0.0f;
	}
	else if(m_HistoryTouchDrag.m_Finger != Finger.m_Finger)
	{
		// 手指换人（多指操作）：本次拖动作废，等下一帧重新判定。
		m_HistoryTouchDrag.m_Active = false;
		return false;
	}

	// m_Delta 是当前帧的位移，换算到聊天坐标空间后按行高累积。
	m_HistoryTouchDrag.m_AccumY += Finger.m_Delta.y * ChatSize.y;
	int Lines = 0;
	while(m_HistoryTouchDrag.m_AccumY >= LineHeight)
	{
		m_HistoryTouchDrag.m_AccumY -= LineHeight;
		++Lines;
	}
	while(m_HistoryTouchDrag.m_AccumY <= -LineHeight)
	{
		m_HistoryTouchDrag.m_AccumY += LineHeight;
		--Lines;
	}
	if(Lines == 0)
		return false;
	// 手指下拖 = 内容下移 = 看更早的历史行，与滚轮上滚同向。
	// 拖动与滚动条是同一语义：直接跟手写进公共滚动状态（SetOffset），松手后
	// 由 QmScroll 的越界回弹收回合法范围，不再各自维护一份整数偏移。
	const SQmScrollMetrics Metrics = QmChatHistoryScrollMetrics(TotalVisibleLines, VisibleLineCapacity);
	const SQmScrollConfig Config = QmChatHistoryScrollConfig(LineHeight, VisibleLineCapacity);
	const int CurrentLine = QmChatHistoryScrollLine(m_HistoryScroll.Offset(), Metrics);
	const int NewBacklogLine = ClampBacklogLine(CurrentLine + Lines, TotalVisibleLines, VisibleLineCapacity);
	if(NewBacklogLine == m_BacklogCurLine)
		return false;
	QmChatHistoryDragToLine(m_HistoryScroll, NewBacklogLine, Metrics, Config);
	m_BacklogCurLine = NewBacklogLine;
	m_HistoryScrollAppliedLine = NewBacklogLine;
	return true;
}

void CChat::UpdatePresentationStates(int64_t Now, float DeltaSeconds, bool ShowLargeArea, bool ExtraAnimations, const SQmFocusModeDecisions &Focus)
{
	if(ShowLargeArea && !m_LastPresentationShowLargeArea)
		m_LargeAreaOpenTick = Now;
	else if(!ShowLargeArea)
		m_LargeAreaOpenTick = 0;
	m_LastPresentationShowLargeArea = ShowLargeArea;

	bool aRecallLines[MAX_LINES] = {};
	int RecallLineCount = 0;
	if(ExtraAnimations && m_LargeAreaOpenTick > 0)
	{
		for(int i = 0; i < MAX_LINES; ++i)
		{
			const CLine &Line = m_aLines[((m_CurrentLine - i) + MAX_LINES) % MAX_LINES];
			if(!Line.m_Initialized)
				break;
			aRecallLines[i] = !Line.m_Presentation.m_AnimationsSuppressed &&
					  ShouldRecallLine(ShowLargeArea, Line.m_ForceVisible, m_LargeAreaOpenTick, Line.m_Time, Line.m_ClientId) &&
					  ChatLinePassesFocusFilter(Focus, Line.m_ClientId, Line.m_ForceVisible, Line.m_ServerMessageClass);
			if(aRecallLines[i])
				++RecallLineCount;
		}
	}
	const SRecallTiming RecallTiming = ResolveRecallTiming(RecallLineCount);
	int RecallIndex = 0;
	for(int i = 0; i < MAX_LINES; ++i)
	{
		CLine &Line = m_aLines[((m_CurrentLine - i) + MAX_LINES) % MAX_LINES];
		if(!Line.m_Initialized)
			break;

		const float RecallDelaySeconds = aRecallLines[i] ? RecallIndex++ * RecallTiming.m_StaggerSeconds : 0.0f;
		UpdateLinePresentation(
			Line.m_Presentation,
			Line.m_Time,
			Now,
			DeltaSeconds,
			ShowLargeArea,
			Line.m_ForceVisible,
			m_LargeAreaOpenTick,
			RecallDelaySeconds,
			ExtraAnimations,
			Line.m_ClientId,
			RecallTiming.m_DurationSeconds);

		if(Line.m_ClientId == SERVER_MSG && QmMacosGraphicsDiagnosticsEnabled())
		{
			const int PresentationState = static_cast<int>(Line.m_Presentation.m_State);
			if(Line.m_DiagnosticPresentationState != PresentationState)
			{
				char aPayload[384];
				str_format(aPayload, sizeof(aPayload), "event=server_message_presentation line_age_ms=%.0f class=%d state=%d force_visible=%d show_large=%d text_container=%d text_container_valid=%d render_alpha=%.3f layout_visibility=%.3f",
					ChatPresentationTicksToSeconds(Now - Line.m_Time) * 1000.0f,
					static_cast<int>(Line.m_ServerMessageClass), PresentationState, Line.m_ForceVisible ? 1 : 0, ShowLargeArea ? 1 : 0,
					Line.m_TextContainerIndex.m_Index, Line.m_TextContainerIndex.Valid() ? 1 : 0,
					Line.m_Presentation.m_RenderAlpha, Line.m_Presentation.m_LayoutVisibility);
				QmMacosGraphicsDiagnosticsLogPayload("perf/autodiag_chat", aPayload, Client());
				Line.m_DiagnosticPresentationState = PresentationState;
				Line.m_DiagnosticCollapsedSkipLogged = false;
			}
		}
	}
}

void CChat::InvalidateLineTranslation(CLine &Line)
{
	++Line.m_TranslationId;
}

void CChat::OnWindowResize()
{
	HideCompletionHuds();
	RebuildChat();
}

void CChat::OnShutdown()
{
	if(!m_InlineEmoji.SaveUsage(*Storage()))
		dbg_msg("chat", "Failed to save inline emoji usage");
	m_PublicWords.Shutdown();
	for(auto &Line : m_aLines)
		Line.DeleteTextContainers(TextRender());
}

void CChat::Reset()
{
	ClearLines();
	m_OutgoingAnnotations.Clear();

	m_Show = false;
	m_CompletionUsed = false;
	m_CompletionChosen = -1;
	m_aCompletionBuffer[0] = 0;
	m_PlaceholderOffset = 0;
	m_PlaceholderLength = 0;
	m_EmojiCompletionListLength = 0;
	m_aEmojiCompletionColon[0] = '\0';
	m_pHistoryEntry = nullptr;
	m_PendingChatMessages.Clear();
	m_LastChatSend = 0;
	m_CurrentLine = 0;
	m_IsInputCensored = false;
	m_EditingNewLine = true;
	m_aSavedInputText[0] = '\0';
	m_SavedInputPending = false;
	m_ServerSupportsCommandInfo = false;
	m_ServerCommandsNeedSorting = false;
	m_aCurrentInputText[0] = '\0';
	DisableMode();
	m_vServerCommands.clear();
	++m_ServerCommandsRevision;
	m_InteractionTracker.Reset();
	m_OfferedPendingWhisperSeq = 0;
	m_LastPlayerRosterHash = 0;
	++m_PlayerRosterRevision;

	std::fill(std::begin(m_aLastSoundPlayed), std::end(m_aLastSoundPlayed), 0);
}

void CChat::OnRelease()
{
	HideCompletionHuds();
	FlushPendingConsoleLine(true);
	m_Show = false;
}

void CChat::OnStateChange(int NewState, int OldState)
{
	FlushPendingConsoleLine(true);
	if(OldState <= IClient::STATE_CONNECTING)
		Reset();
}

void CChat::ConSay(IConsole::IResult *pResult, void *pUserData)
{
	((CChat *)pUserData)->SendChat(0, pResult->GetString(0), nullptr, -1, pResult->GetString(0));
}

void CChat::ConSayTeam(IConsole::IResult *pResult, void *pUserData)
{
	((CChat *)pUserData)->SendChat(1, pResult->GetString(0), nullptr, -1, pResult->GetString(0));
}

void CChat::ConChat(IConsole::IResult *pResult, void *pUserData)
{
	CChat *pChat = (CChat *)pUserData;
	const char *pMode = pResult->GetString(0);
	if(str_comp(pMode, "all") == 0)
		pChat->EnableMode(0);
	else if(str_comp(pMode, "team") == 0)
		pChat->EnableMode(1);
	else
		log_error("chat", "expected all or team as mode");

	if(pResult->GetString(1)[0])
	{
		pChat->m_Input.Set(pResult->GetString(1));
	}
	else if(g_Config.m_ClChatReset)
	{
		if(g_Config.m_QmChatSaveDraft && pChat->m_SavedInputPending)
		{
			pChat->m_Input.Set(pChat->m_aSavedInputText);
		}
		else
		{
			pChat->m_Input.Clear();
		}
	}

	pChat->m_CompletionChosen = -1;
	pChat->m_CompletionUsed = false;
	if(!g_Config.m_QmChatSaveDraft)
	{
		pChat->m_SavedInputPending = false;
		pChat->m_aSavedInputText[0] = '\0';
	}
}

void CChat::ConShowChat(IConsole::IResult *pResult, void *pUserData)
{
	((CChat *)pUserData)->m_Show = pResult->GetInteger(0) != 0;
}

void CChat::SaveDraft()
{
	if(!g_Config.m_QmChatSaveDraft)
	{
		m_SavedInputPending = false;
		m_aSavedInputText[0] = '\0';
		return;
	}

	if(m_Input.GetString()[0] != '\0')
	{
		str_copy(m_aSavedInputText, m_Input.GetString(), sizeof(m_aSavedInputText));
		m_SavedInputPending = true;
	}
	else
	{
		m_SavedInputPending = false;
		m_aSavedInputText[0] = '\0';
	}
}

void CChat::ConEcho(IConsole::IResult *pResult, void *pUserData)
{
	((CChat *)pUserData)->Echo(pResult->GetString(0));
}

void CChat::ConEchoConfig(IConsole::IResult *pResult, void *pUserData)
{
	((CChat *)pUserData)->EchoConfig(pResult->GetString(0));
}

void CChat::EchoConfig(const char *pName)
{
	char aBuf[2048];
	const SConfigVariable *pVariable = GameClient()->ConfigManager()->FindVariable(QmLegacyConfig::CanonicalName(pName));
	if(pVariable == nullptr)
	{
		str_format(aBuf, sizeof(aBuf), "Invalid config variable: %s", pName);
	}
	else
	{
		pVariable->SerializeHumanReadable(aBuf, sizeof(aBuf));
	}
	Echo(aBuf);
}

void CChat::ConClearChat(IConsole::IResult *pResult, void *pUserData)
{
	((CChat *)pUserData)->ClearLines();
}

void CChat::ConchainChatOld(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	pfnCallback(pResult, pCallbackUserData);
	((CChat *)pUserData)->RebuildChat();
}

void CChat::ConchainChatFontSize(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	pfnCallback(pResult, pCallbackUserData);
	CChat *pChat = (CChat *)pUserData;
	pChat->EnsureCoherentWidth();
	pChat->RebuildChat();
}

void CChat::ConchainChatWidth(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	pfnCallback(pResult, pCallbackUserData);
	CChat *pChat = (CChat *)pUserData;
	pChat->EnsureCoherentFontSize();
	pChat->RebuildChat();
}

void CChat::EchoLine(const char *pString, bool ForceVisible)
{
	const int PreviousLineIndex = m_CurrentLine;
	AddLine(CLIENT_MSG, 0, pString, ForceVisible);
	// 只有确实写入新行时才建立可累计的目标；空文本/被过滤行不建立悬空目标。
	if(m_CurrentLine != PreviousLineIndex && pString != nullptr && pString[0] != '\0' &&
		std::clamp(g_Config.m_QmEchoMergeWindowMs, 0, 60000) > 0)
	{
		str_copy(m_aPendingEchoRepeat, pString);
		m_PendingEchoRepeatCount = 1;
		m_PendingEchoRepeatTime = time();
		m_PendingEchoLineIndex = m_CurrentLine;
	}
}

bool CChat::GateEchoRepeat(const char *pString)
{
	const int WindowMs = std::clamp(g_Config.m_QmEchoMergeWindowMs, 0, 60000);
	const int64_t Now = time();
	if(WindowMs > 0 && pString != nullptr && pString[0] != '\0' && str_comp(m_aPendingEchoRepeat, pString) == 0 &&
		EchoRepeatWithinWindow(Now, m_PendingEchoRepeatTime, WindowMs) &&
		m_PendingEchoLineIndex >= 0 && m_PendingEchoLineIndex < MAX_LINES)
	{
		CLine &Line = m_aLines[m_PendingEchoLineIndex];
		if(Line.m_Initialized && Line.m_ClientId == CLIENT_MSG)
		{
			++m_PendingEchoRepeatCount;
			m_PendingEchoRepeatTime = Now;
			// 连续 echo 直接刷新同一行，计数随按键实时变化，不再等窗口结束补一条统计线。
			Line.m_TimesRepeated = m_PendingEchoRepeatCount - 1;
			Line.DeleteTextContainers(TextRender());
			Line.m_BackgroundRect = {};
			Line.m_BackgroundRounding = 0.0f;
			Line.m_Time = Now;
			Line.m_Layout = {};
			Line.m_ChatEmojiRect = {};
			Line.m_ContentWidth = 0.0f;
			BeginLinePresentation(Line.m_Presentation, Line.m_Time, true);
			return true;
		}
	}

	ResetPendingEchoRepeat();
	return false;
}

void CChat::Echo(const char *pString)
{
	// 合并判定放在最外层：被抑制的重复 echo 连 Console()->Print 都不会走到。
	if(GateEchoRepeat(pString))
		return;
	const bool FocusHideEcho = GetQmFocusModeDecisions().m_HideEchoMessages;
	const unsigned EchoColor = g_Config.m_ClMessageClientColor;
	if(!FocusHideEcho && GameClient()->m_QmHudNotifications.QueueEcho(pString, EchoColor))
	{
		char aBuf[1024];
		str_format(aBuf, sizeof(aBuf), "— %s", pString);
		Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "chat/client", aBuf, color_cast<ColorRGBA>(ColorHSLA(EchoColor)));
		return;
	}
	EchoLine(pString, false);
}

void CChat::Echo(const char *pString, bool ForceVisible)
{
	if(GateEchoRepeat(pString))
		return;
	const bool FocusHideEcho = GetQmFocusModeDecisions().m_HideEchoMessages && !ForceVisible;
	const unsigned EchoColor = g_Config.m_ClMessageClientColor;
	if(!FocusHideEcho && GameClient()->m_QmHudNotifications.QueueEcho(pString, EchoColor, ForceVisible))
	{
		char aBuf[1024];
		str_format(aBuf, sizeof(aBuf), "— %s", pString);
		Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "chat/client", aBuf, color_cast<ColorRGBA>(ColorHSLA(EchoColor)));
		return;
	}
	EchoLine(pString, ForceVisible);
}

void CChat::SaveBlockWords(IConfigManager *pConfig, void *)
{
	static_assert(sizeof(g_Config.m_QmBlockWordsList) == QmWordFilterList::INLINE_CAPACITY);
	std::vector<std::string> vLines;
	if(!QmWordFilterList::SerializeInline(g_Config.m_QmBlockWordsList, vLines))
	{
		pConfig->MarkSaveFailed();
		return;
	}
	for(const std::string &Line : vLines)
		pConfig->WriteLine(Line.c_str());
}

void CChat::ConAppendBlockWords(IConsole::IResult *pResult, void *pUserData)
{
	if(!QmWordFilterList::AppendInlineHexChunk(g_Config.m_QmBlockWordsList, sizeof(g_Config.m_QmBlockWordsList), pResult->GetString(0)))
		static_cast<CChat *>(pUserData)->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "blocklist", "Cannot append word list: invalid UTF-8 or capacity exceeded");
}

void CChat::ConReloadWordFiles(IConsole::IResult *, void *pUserData)
{
	auto *pThis = static_cast<CChat *>(pUserData);
	pThis->ReloadWordFilterFile(false);
	pThis->ReloadWordFilterFile(true);
}

void CChat::ReloadWordFilterFile(bool Streamer, bool Force)
{
	auto &File = Streamer ? m_StreamerWordsFile : m_BlockWordsFile;
	File.Refresh(Storage(), Streamer ? g_Config.m_QmStreamerWordsFile : g_Config.m_QmBlockWordsFile, Force);
	if(Streamer)
		File.PublishStreamerWords(Force);
}

void CChat::OnConsoleInit()
{
	ConfigManager()->RegisterCallback(SaveBlockWords, this);
	Console()->Register("qm_block_words_list_append", "s[hex]", CFGFLAG_CLIENT, ConAppendBlockWords, this, "Append saved word list chunk");
	Console()->Register("qm_reload_word_files", "", CFGFLAG_CLIENT, ConReloadWordFiles, this, "Reload word list files");
	Console()->Register("say", "r[message]", CFGFLAG_CLIENT, ConSay, this, "Say in chat");
	Console()->Register("say_team", "r[message]", CFGFLAG_CLIENT, ConSayTeam, this, "Say in team chat");
	Console()->Register("chat", "s['team'|'all'] ?r[message]", CFGFLAG_CLIENT, ConChat, this, "Enable chat with all/team mode");
	Console()->Register("+show_chat", "", CFGFLAG_CLIENT, ConShowChat, this, "Show chat");
	Console()->Register("echo", "r[message]", CFGFLAG_CLIENT | CFGFLAG_STORE, ConEcho, this, "Echo the text in chat window");
	Console()->Register("echo_config", "r[config]", CFGFLAG_CLIENT | CFGFLAG_STORE, ConEchoConfig, this, "Echo the config value in chat window");
	Console()->Register("clear_chat", "", CFGFLAG_CLIENT | CFGFLAG_STORE, ConClearChat, this, "Clear chat messages");
}

void CChat::OnInit()
{
	Reset();
	m_CommandUsage.Load(*Storage());
	m_InlineEmoji.LoadUsage(*Storage());
	m_PublicWords.Initialize(Storage(), g_Config.m_QmPublicBlockWords != 0);
	ReloadWordFilterFile(false);
	ReloadWordFilterFile(true);
	Console()->Chain("cl_chat_old", ConchainChatOld, this);
	Console()->Chain("cl_chat_size", ConchainChatFontSize, this);
	Console()->Chain("cl_chat_width", ConchainChatWidth, this);
	const char *apRoles[] = {"system", "client", "highlight", "team", "friend", "normal"};
	const char *apProperties[] = {"type", "angle", "center_x", "center_y", "range", "reverse"};
	for(const char *pRole : apRoles)
	{
		for(const char *pProperty : apProperties)
		{
			char aCommand[64];
			str_format(aCommand, sizeof(aCommand), "qm_chat_%s_gradient_%s", pRole, pProperty);
			Console()->Chain(aCommand, ConchainChatOld, this);
		}
	}
}

bool CChat::OnInput(const IInput::CEvent &Event)
{
	const bool ChatInputActive = m_Mode != MODE_NONE;
	if(!ChatInputActive)
	{
		m_TranslateButton.m_Input.Reset();
		return false;
	}

	const bool LanguageMenuOpen = m_LanguageMenuOpen || Ui()->IsPopupOpen(&m_LanguagePopupContext);
	const bool ChatLineMenuOpen = Ui()->IsPopupOpen(&m_ChatLinePopupContext);
	const bool TargetMenuOpen = Ui()->IsPopupOpen(&m_TargetPopupContext);
	const bool AnyChatPopupOpen = LanguageMenuOpen || ChatLineMenuOpen || TargetMenuOpen;
	const bool CompletionEnabled = g_Config.m_QmChatCommandCompletion || g_Config.m_QmChatEmojiCompletion || g_Config.m_QmChatInlineEmoji;
	const bool CompletionBlocked = AnyChatPopupOpen || GameClient()->m_Menus.IsActive() || GameClient()->m_HudEditor.IsActive() || !CompletionEnabled;
	if(CompletionBlocked || Input()->HasComposition())
		HideCompletionHuds(!CompletionBlocked && g_Config.m_QmChatEmojiCompletion != 0);
	else
		// 同一批输入可能包含前缀和方向键，候选不能依赖上一帧渲染。
		UpdateCommandHudCandidates();

	if(!CompletionBlocked && g_Config.m_QmChatEmojiCompletion)
	{
		// 桌面按钮按下与释放配对；触屏由同一帧的指针状态处理。
		if(Event.m_Key == KEY_MOUSE_1 && Input()->TouchFingerStates().empty() && !m_PointerFinger.has_value())
		{
			const bool Inside = m_EmojiButtonRect.w > 0 && m_EmojiButtonRect.Inside(GetChatLocalMousePos());
			const auto Action = m_EmojiButtonInput.Update(Event.m_Key, Event.m_Flags, Inside, m_EmojiButtonRect.w > 0);
			if(Action != CQmChatTranslateButton::EAction::NONE)
			{
				if(Action == CQmChatTranslateButton::EAction::OPEN_SETTINGS)
					ToggleEmojiBrowser();
				return true;
			}
		}
		// 原始触摸已由 UpdatePointerState 采样，合成的左键不能再完成一次选择。
		if(Event.m_Key == KEY_MOUSE_1 && (!Input()->TouchFingerStates().empty() || m_PointerFinger.has_value()) &&
			(m_TouchEmojiPressed || m_TouchEmojiPanelPressed || m_EmojiHud.Active()))
			return true;
	}
	if(!CompletionBlocked && !Input()->HasComposition() && HandleCommandHudInput(Event))
		return true;
	if(!CompletionBlocked && m_InlineEmoji.TryAccept(Event, m_Input, *Input(), InlineEmojiAvailable()))
		return true;
	const bool IsWheelEvent = Event.m_Key == KEY_MOUSE_WHEEL_UP || Event.m_Key == KEY_MOUSE_WHEEL_DOWN;
	// 聊天弹层由公共弹层栈绘制，滚轮增量只在 CUi 的滚轮归属帧里从 CUi 热键取；
	// 聊天组件不向 CUi 转发按键，弹层里的列表因此只能拖动滚动条。只转发滚轮，
	// 方向键、回车、Esc 仍走聊天原有路径；弹层关闭时滚轮继续滚聊天记录。
	if(AnyChatPopupOpen && (Event.m_Flags & IInput::FLAG_PRESS) && IsWheelEvent)
		Ui()->OnInput(Event);
	if(!AnyChatPopupOpen && (Event.m_Flags & IInput::FLAG_PRESS) && IsWheelEvent)
	{
		const float Height = 300.0f;
		const float Width = Height * Graphics()->ScreenAspect();
		const CUIRect ChatRect = {0.0f, 50.0f, std::min(Width, std::max(190.0f, g_Config.m_ClChatWidth + 32.0f)), 250.0f};
		float HistoryBottom = Height - (20.0f * FontSize() / 6.0f + (g_Config.m_QmStatusBar ? g_Config.m_QmStatusBarHeight : 0.0f));
		HistoryBottom -= FontSize() * (8.0f / 6.0f);
		const float HeightLimit = m_PrevShowChat ? CHAT_HEIGHT_MIN : CHAT_HEIGHT_FULL;
		const vec2 MousePos = PointerLocalPos();
		const bool InsideHistory = MousePos.x >= ChatRect.x && MousePos.x <= ChatRect.x + ChatRect.w && MousePos.y >= HeightLimit && MousePos.y <= HistoryBottom;
		const bool InsideTranslateButton =
			m_TranslateButton.m_RectValid &&
			MousePos.x >= m_TranslateButton.m_X &&
			MousePos.x <= m_TranslateButton.m_X + m_TranslateButton.m_W &&
			MousePos.y >= m_TranslateButton.m_Y &&
			MousePos.y <= m_TranslateButton.m_Y + m_TranslateButton.m_H;
		if(InsideHistory && !InsideTranslateButton && !m_ScrollbarDragging)
		{
			// 这里只知道方向、不知道这一次能显示多少行（视口要等绘制趟算出来），
			// 所以只累积步数；推进器按公共 QmScroll 的弹簧/惯性档在渲染帧统一推进。
			m_HistoryWheelSteps = std::clamp(
				m_HistoryWheelSteps + (Event.m_Key == KEY_MOUSE_WHEEL_UP ? 1 : -1),
				-QM_CHAT_WHEEL_MAX_PENDING_STEPS, QM_CHAT_WHEEL_MAX_PENDING_STEPS);
			return true;
		}
	}

	// 翻译按钮只按鼠标按钮分工，不依据聊天内容切换左键的动作。
	const vec2 ButtonMousePos = GetChatLocalMousePos();
	const bool InsideButton = m_TranslateButton.m_RectValid &&
				  ButtonMousePos.x >= m_TranslateButton.m_X && ButtonMousePos.x <= m_TranslateButton.m_X + m_TranslateButton.m_W &&
				  ButtonMousePos.y >= m_TranslateButton.m_Y && ButtonMousePos.y <= m_TranslateButton.m_Y + m_TranslateButton.m_H;
	const auto ButtonAction = m_TranslateButton.m_Input.Update(Event.m_Key, Event.m_Flags, InsideButton, !AnyChatPopupOpen && m_TranslateButton.m_RectValid);
	if(ButtonAction != CQmChatTranslateButton::EAction::NONE)
	{
		if(ButtonAction == CQmChatTranslateButton::EAction::OPEN_SETTINGS)
			OpenLanguageMenu();
		else if(ButtonAction == CQmChatTranslateButton::EAction::TOGGLE_AUTO)
			ToggleAutoTranslate();
		else if(Event.m_Flags & IInput::FLAG_PRESS)
		{
			if(CLineInput::SMouseSelection *pMouseSel = m_Input.GetMouseSelection())
			{
				pMouseSel->m_Selecting = false;
				pMouseSel->m_PressMouse = vec2(0, 0);
				pMouseSel->m_ReleaseMouse = vec2(0, 0);
			}
		}
		return true;
	}

	// 聊天弹窗打开时，键盘确认/取消只作用于弹窗，不能穿透到聊天提交/关闭。
	if(AnyChatPopupOpen && (Event.m_Flags & IInput::FLAG_PRESS) && (Event.m_Key == KEY_ESCAPE || Event.m_Key == KEY_RETURN || Event.m_Key == KEY_KP_ENTER))
	{
		if(LanguageMenuOpen)
			CloseLanguageMenu();
		if(ChatLineMenuOpen)
			CloseChatLineMenu();
		if(TargetMenuOpen)
			CloseChatTargetMenu();
		return true;
	}

	// ESC 键处理：优先关闭弹出菜单
	if(Event.m_Flags & IInput::FLAG_PRESS && Event.m_Key == KEY_ESCAPE)
	{
		if(m_LanguageMenuOpen || Ui()->IsPopupOpen(&m_LanguagePopupContext))
		{
			CloseLanguageMenu();
			return true;
		}
		if(Ui()->IsPopupOpen(&m_ChatLinePopupContext))
		{
			CloseChatLineMenu();
			return true;
		}
		if(TargetMenuOpen)
		{
			CloseChatTargetMenu();
			return true;
		}

		DisableMode();
		GameClient()->OnRelease();
		if(g_Config.m_ClChatReset)
		{
			SaveDraft();
			m_Input.Clear();
			m_pHistoryEntry = nullptr;
			m_EditingNewLine = true;
		}
		else if(!g_Config.m_QmChatSaveDraft)
		{
			m_SavedInputPending = false;
			m_aSavedInputText[0] = '\0';
		}
	}
	else if(Event.m_Flags & IInput::FLAG_PRESS && (Event.m_Key == KEY_RETURN || Event.m_Key == KEY_KP_ENTER))
	{
		if(Input()->HasComposition())
		{
			return true;
		}

		if(m_ServerCommandsNeedSorting)
		{
			std::sort(m_vServerCommands.begin(), m_vServerCommands.end());
			m_ServerCommandsNeedSorting = false;
		}

		const bool InvertTranslation = Input()->KeyIsPressed(KEY_LCTRL) || Input()->KeyIsPressed(KEY_RCTRL);
		bool SelectedWhisperTarget = false;
		const auto Shortcut = qm_chat_wheel_shortcuts::Resolve(m_Input.GetString(), m_Mode == MODE_TEAM, m_Mode == MODE_WHISPER, [this](const char *pTitle) { return GameClient()->m_BindWheel.FindChatShortcut(pTitle); }, [this](const char *pText) { return GameClient()->m_BindChat.ChatDoBinds(pText); });
		if(Shortcut.m_pPreset)
		{
			const auto Options = ResolveTranslateSendOptions(g_Config.m_QmTranslateAutoOutgoing != 0, InvertTranslation);
			if(SendChatQueued(Shortcut.m_TeamChat ? 1 : 0, Shortcut.m_pPreset->m_Chat.c_str(), Options.m_AllowTranslation, nullptr, -1, true, Options.m_TranslateOnce) == EChatSendResult::REJECTED)
				return true;
		}
		else if(Shortcut.m_LegacyHandled)
			; // 旧绑定已执行。
		else if(GameClient()->m_QmClientCommands.ChatDoSpecId(m_Input.GetString()))
			; // Do nothing as specid was executed
		else if(m_Mode != MODE_TEAM && TryHandleWhisperCommand(m_Input.GetString()))
			SelectedWhisperTarget = true;
		else if(SendChatQueued(m_Input.GetString(), InvertTranslation) == EChatSendResult::REJECTED && *str_utf8_skip_whitespaces(m_Input.GetString()) != '\0')
			return true;
		m_SavedInputPending = false;
		m_aSavedInputText[0] = '\0';
		m_pHistoryEntry = nullptr;
		m_EditingNewLine = true;
		if(!SelectedWhisperTarget)
		{
			DisableMode();
			GameClient()->OnRelease();
		}
		m_Input.Clear();
	}
	if(Event.m_Flags & IInput::FLAG_PRESS && Event.m_Key == KEY_TAB)
	{
		const bool ShiftPressed = Input()->ShiftIsPressed();

		if(m_CompletionUsed && m_Input.GetCursorOffset() != static_cast<size_t>(m_PlaceholderOffset + m_PlaceholderLength))
		{
			m_CompletionUsed = false;
			m_CompletionChosen = -1;
		}
		if(!m_CompletionUsed)
		{
			m_PlayerCompletionListLength = 0;
			m_EmojiCompletionListLength = 0;
			const char *pCursor = m_Input.GetString() + m_Input.GetCursorOffset();
			for(size_t Count = 0; Count < m_Input.GetCursorOffset() && *(pCursor - 1) != ' '; --pCursor, ++Count)
				;
			m_PlaceholderOffset = pCursor - m_Input.GetString();

			for(m_PlaceholderLength = 0; *pCursor && *pCursor != ' '; ++pCursor)
				++m_PlaceholderLength;

			str_truncate(m_aCompletionBuffer, sizeof(m_aCompletionBuffer), m_Input.GetString() + m_PlaceholderOffset, m_PlaceholderLength);
		}

		const char *pSuffix = m_Input.GetString() + m_PlaceholderOffset + m_PlaceholderLength;
		const auto ApplyTabCompletion = [&](char (&aBuf)[MAX_LINE_LENGTH]) {
			// 输入可能截断补全项。下一次 Tab 从实际写入的末尾继续替换。
			const int CompletionEnd = str_length(aBuf);
			str_append(aBuf, pSuffix);
			m_Input.Set(aBuf);
			m_Input.SetCursorOffset(CompletionEnd);
			m_PlaceholderLength = std::max(0, static_cast<int>(m_Input.GetCursorOffset()) - m_PlaceholderOffset);
		};

		// 表情补全：半角/全角冒号前缀，行为对齐官方 Tab 循环补全
		const int EmojiColonLength = QmChatEmojiColonUtf8Length(m_aCompletionBuffer);
		const bool EmojiCompletionCandidate = EmojiColonLength > 0;
		if(EmojiCompletionCandidate && !m_CompletionUsed)
		{
			const char *pEmojiPrefix = m_aCompletionBuffer + EmojiColonLength;
			m_EmojiCompletionListLength = QmChatEmojiCollectByPrefix(pEmojiPrefix, m_apEmojiCompletionList, (int)QM_CHAT_EMOJI_COUNT);
			str_truncate(m_aEmojiCompletionColon, sizeof(m_aEmojiCompletionColon), m_aCompletionBuffer, EmojiColonLength);
		}

		// 无命令前缀时构建玩家名候选；表情有匹配时优先走表情补全，否则仍可回退到玩家名
		if(!m_CompletionUsed && m_aCompletionBuffer[0] != '/' && !(EmojiCompletionCandidate && m_EmojiCompletionListLength > 0))
		{
			// Create the completion list of player names through which the player can iterate
			const char *PlayerName, *FoundInput;
			for(auto &PlayerInfo : GameClient()->m_Snap.m_apInfoByName)
			{
				if(PlayerInfo)
				{
					PlayerName = GameClient()->m_aClients[PlayerInfo->m_ClientId].m_aName;
					FoundInput = str_utf8_find_nocase(PlayerName, m_aCompletionBuffer);
					if(FoundInput != nullptr)
					{
						m_aPlayerCompletionList[m_PlayerCompletionListLength].m_ClientId = PlayerInfo->m_ClientId;
						// The score for suggesting a player name is determined by the distance of the search input to the beginning of the player name
						m_aPlayerCompletionList[m_PlayerCompletionListLength].m_Score = (int)(FoundInput - PlayerName);
						m_PlayerCompletionListLength++;
					}
				}
			}
			std::stable_sort(m_aPlayerCompletionList, m_aPlayerCompletionList + m_PlayerCompletionListLength,
				[](const CRateablePlayer &Player1, const CRateablePlayer &Player2) -> bool {
					return Player1.m_Score < Player2.m_Score;
				});
		}

		if(m_aCompletionBuffer[0] == '/' && !m_vServerCommands.empty())
		{
			CCommand *pCompletionCommand = nullptr;

			const size_t NumCommands = m_vServerCommands.size();

			if(ShiftPressed && m_CompletionUsed)
				m_CompletionChosen--;
			else if(!ShiftPressed)
				m_CompletionChosen++;
			m_CompletionChosen = (m_CompletionChosen + 2 * NumCommands) % (2 * NumCommands);

			m_CompletionUsed = true;

			const char *pCommandStart = m_aCompletionBuffer + 1;
			for(size_t i = 0; i < 2 * NumCommands; ++i)
			{
				int SearchType;
				int Index;

				if(ShiftPressed)
				{
					SearchType = ((m_CompletionChosen - i + 2 * NumCommands) % (2 * NumCommands)) / NumCommands;
					Index = (m_CompletionChosen - i + NumCommands) % NumCommands;
				}
				else
				{
					SearchType = ((m_CompletionChosen + i) % (2 * NumCommands)) / NumCommands;
					Index = (m_CompletionChosen + i) % NumCommands;
				}

				auto &Command = m_vServerCommands[Index];

				if(str_startswith_nocase(Command.m_aName, pCommandStart))
				{
					pCompletionCommand = &Command;
					m_CompletionChosen = Index + SearchType * NumCommands;
					break;
				}
			}

			// 插入命令
			if(pCompletionCommand)
			{
				char aBuf[MAX_LINE_LENGTH];
				// 添加补全项之前的内容
				str_truncate(aBuf, sizeof(aBuf), m_Input.GetString(), m_PlaceholderOffset);

				// 添加命令
				str_append(aBuf, "/");
				str_append(aBuf, pCompletionCommand->m_aName);

				// 添加分隔符
				const char *pSeparator = pCompletionCommand->m_aParams[0] == '\0' ? "" : " ";
				str_append(aBuf, pSeparator);

				ApplyTabCompletion(aBuf);
			}
		}
		else if(EmojiCompletionCandidate && m_EmojiCompletionListLength > 0)
		{
			const int NumEmojis = m_EmojiCompletionListLength;
			if(ShiftPressed && m_CompletionUsed)
				m_CompletionChosen--;
			else if(!ShiftPressed)
				m_CompletionChosen++;
			if(m_CompletionChosen < 0)
				m_CompletionChosen += NumEmojis;
			m_CompletionChosen %= NumEmojis;
			m_CompletionUsed = true;

			const SQmChatEmojiDefinition *pCompletionEmoji = m_apEmojiCompletionList[m_CompletionChosen];
			if(pCompletionEmoji != nullptr && pCompletionEmoji->m_pText != nullptr)
			{
				char aBuf[MAX_LINE_LENGTH];
				str_truncate(aBuf, sizeof(aBuf), m_Input.GetString(), m_PlaceholderOffset);

				// 保留用户输入的半角/全角冒号类型
				str_append(aBuf, m_aEmojiCompletionColon);
				str_append(aBuf, pCompletionEmoji->m_pText + 1);
				ApplyTabCompletion(aBuf);
			}
		}
		else
		{
			// find next possible name
			const char *pCompletionString = nullptr;
			if(m_PlayerCompletionListLength > 0)
			{
				// We do this in a loop, if a player left the game during the repeated pressing of Tab, they are skipped
				CGameClient::CClientData *pCompletionClientData;
				for(int i = 0; i < m_PlayerCompletionListLength; ++i)
				{
					if(ShiftPressed && m_CompletionUsed)
					{
						m_CompletionChosen--;
					}
					else if(!ShiftPressed)
					{
						m_CompletionChosen++;
					}
					if(m_CompletionChosen < 0)
					{
						m_CompletionChosen += m_PlayerCompletionListLength;
					}
					m_CompletionChosen %= m_PlayerCompletionListLength;
					m_CompletionUsed = true;

					pCompletionClientData = &GameClient()->m_aClients[m_aPlayerCompletionList[m_CompletionChosen].m_ClientId];
					if(!pCompletionClientData->m_Active)
					{
						continue;
					}

					pCompletionString = pCompletionClientData->m_aName;
					break;
				}
			}

			// insert the name
			if(pCompletionString)
			{
				char aBuf[MAX_LINE_LENGTH];
				// add part before the name
				str_truncate(aBuf, sizeof(aBuf), m_Input.GetString(), m_PlaceholderOffset);

				// 必要时为命令参数中的玩家名加引号
				char aQuoted[128];
				if(m_Input.GetString()[0] == '/' && (str_find(pCompletionString, " ") || str_find(pCompletionString, "\"")))
				{
					// 转义玩家名
					str_copy(aQuoted, "\"");
					char *pDst = aQuoted + str_length(aQuoted);
					str_escape(&pDst, pCompletionString, aQuoted + sizeof(aQuoted));
					str_append(aQuoted, "\"");

					pCompletionString = aQuoted;
				}

				// add the name
				str_append(aBuf, pCompletionString);

				// add separator
				const char *pSeparator = "";
				if(*pSuffix != ' ')
					pSeparator = m_PlaceholderOffset == 0 ? ": " : " ";
				else if(m_PlaceholderOffset == 0)
					pSeparator = ":";
				if(*pSeparator)
					str_append(aBuf, pSeparator);

				ApplyTabCompletion(aBuf);
			}
		}
	}
	else
	{
		// reset name completion process
		if((Event.m_Flags & IInput::FLAG_TEXT) ||
			((Event.m_Flags & IInput::FLAG_PRESS) && Event.m_Key != KEY_TAB && Event.m_Key != KEY_LSHIFT && Event.m_Key != KEY_RSHIFT))
		{
			m_CompletionChosen = -1;
			m_CompletionUsed = false;
			m_EmojiCompletionListLength = 0;
			m_aEmojiCompletionColon[0] = '\0';
		}

		m_Input.ProcessInput(Event);
	}

	if(Event.m_Flags & IInput::FLAG_PRESS && Event.m_Key == KEY_UP)
	{
		if(m_pHistoryEntry)
		{
			CHistoryEntry *pTest = m_History.Prev(m_pHistoryEntry);

			if(pTest)
			{
				m_pHistoryEntry = pTest;
			}
		}
		else
		{
			m_pHistoryEntry = m_History.Last();
		}

		if(m_pHistoryEntry)
		{
			if(m_EditingNewLine)
			{
				str_copy(m_aCurrentInputText, m_Input.GetString());
				m_EditingNewLine = false;
			}
			m_Input.Set(m_pHistoryEntry->InputText());
		}
	}
	else if(Event.m_Flags & IInput::FLAG_PRESS && Event.m_Key == KEY_DOWN)
	{
		if(m_pHistoryEntry)
			m_pHistoryEntry = m_History.Next(m_pHistoryEntry);

		if(m_pHistoryEntry)
		{
			m_Input.Set(m_pHistoryEntry->InputText());
		}
		else if(!m_EditingNewLine)
		{
			m_Input.Set(m_aCurrentInputText);
			m_EditingNewLine = true;
		}
	}

	return true;
}

void CChat::EnableMode(int Team)
{
	if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
		return;

	if(m_Mode == MODE_NONE)
	{
		if(Team)
			m_Mode = MODE_TEAM;
		else
			m_Mode = MODE_ALL;

		m_CompletionChosen = -1;
		m_CompletionUsed = false;
		m_EmojiCompletionListLength = 0;
		m_aEmojiCompletionColon[0] = '\0';
		// 首次以空输入呼出全体聊天框时登记当前待回复私信序号；即使立刻 Esc 关闭，
		// 也会在 DisableMode 中消费掉，保证第二次呼出不再出现。
		m_OfferedPendingWhisperSeq = (m_Mode == MODE_ALL && m_Input.IsEmpty()) ? m_InteractionTracker.PendingWhisperSeq() : 0;
		RefreshPlayerRosterRevision();
		m_Input.Activate(EInputPriority::CHAT);
		// 手机上没有物理键盘：进入聊天必须主动拉起软键盘，不能只等输入框点击。
		Input()->EnsureScreenKeyboardShown();
	}
}

void CChat::DisableMode()
{
	// 合并同一轮聊天里的多次采纳，切换候选不写盘。
	if(!m_InlineEmoji.SaveUsage(*Storage()))
		dbg_msg("chat", "Failed to save inline emoji usage");
	HideCompletionHuds();
	CloseLanguageMenu();
	CloseChatLineMenu();
	CloseChatTargetMenu();
	if(m_Mode != MODE_NONE)
	{
		if(m_OfferedPendingWhisperSeq != 0)
		{
			m_InteractionTracker.ConsumePendingWhisper(m_OfferedPendingWhisperSeq);
			m_OfferedPendingWhisperSeq = 0;
		}
		ClearInvalidWhisperDraft();
		m_Mode = MODE_NONE;
		m_Input.Deactivate();
	}
}

// ===== 发送对象：全体 / 队伍 / 私聊 =====

const char *CChat::WhisperTargetName() const
{
	// 目标仍在服务器上时以服务器里的当前名称为准，改名后私聊不会发到旧名字上。
	if(m_WhisperClientId >= 0 && m_WhisperClientId < MAX_CLIENTS)
	{
		const CGameClient::CClientData &ClientData = GameClient()->m_aClients[m_WhisperClientId];
		if(ClientData.m_Active && ClientData.m_aName[0] != '\0')
			return ClientData.m_aName;
	}
	return m_aWhisperName;
}

bool CChat::WhisperTargetValid() const
{
	if(m_WhisperClientId < 0 || m_WhisperClientId >= MAX_CLIENTS)
		return false;
	const auto &ClientData = GameClient()->m_aClients[m_WhisperClientId];
	return ClientData.m_Active && ClientData.m_aName[0] != '\0' && !GameClient()->IsLocalClientId(m_WhisperClientId);
}

void CChat::ClearInvalidWhisperDraft()
{
	if(m_Mode != MODE_WHISPER || WhisperTargetValid())
		return;

	// 关闭失效的私聊或转向全体、队伍时，清除正文和旧的历史浏览状态。
	m_Input.Clear();
	m_CompletionChosen = -1;
	m_CompletionUsed = false;
	m_pHistoryEntry = nullptr;
	m_EditingNewLine = true;
}

void CChat::ClearWhisperTarget()
{
	m_WhisperClientId = -1;
	m_aWhisperName[0] = '\0';
}

void CChat::SetWhisperTarget(int ClientId, const char *pName)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || pName == nullptr || pName[0] == '\0')
		return;
	const auto &ClientData = GameClient()->m_aClients[ClientId];
	// 弹层名单可能已经过期，按下时仍需核对当时显示的玩家名。
	if(!ClientData.m_Active || GameClient()->IsLocalClientId(ClientId) || str_comp(ClientData.m_aName, pName) != 0)
		return;
	m_WhisperClientId = ClientId;
	str_copy(m_aWhisperName, pName);
	SetChatMode(MODE_WHISPER);
}

void CChat::SetChatMode(int Mode, bool ShowKeyboard)
{
	if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
		return;
	if(Mode != MODE_ALL && Mode != MODE_TEAM && Mode != MODE_WHISPER)
		return;
	// 私聊必须有一个仍在服务器上的目标，否则保持当前模式。
	if(Mode == MODE_WHISPER && !WhisperTargetValid())
		return;
	if(Mode != m_Mode)
	{
		// 切回公开/队伍发送时丢弃私聊目标，前缀不会继续显示不再使用的玩家。
		if(Mode != MODE_WHISPER)
		{
			ClearInvalidWhisperDraft();
			ClearWhisperTarget();
		}
		m_Mode = Mode;
	}
	m_Input.Activate(EInputPriority::CHAT);
	// 只有「确实要开始输入」的调用方才重新拉起软键盘：点前缀按钮切换 全体/队伍 时
	// 反复开关输入法会闪屏，那种场景传 false。
	if(ShowKeyboard)
		Input()->EnsureScreenKeyboardShown();
}

void CChat::ToggleChannelMode()
{
	// 一个按钮在「全体 / 队伍」之间来回切；正处于私聊时回到全体。
	// 这里不碰软键盘：切发送对象不需要重新输入，反复拉起/收起只会闪。
	SetChatMode(m_Mode == MODE_ALL ? MODE_TEAM : MODE_ALL, false);
}

const char *CChat::ChatTargetLabel() const
{
	if(m_Mode == MODE_ALL)
		return Localize("All");
	if(m_Mode == MODE_TEAM)
		return Localize("Team");
	if(m_Mode == MODE_WHISPER && WhisperTargetName()[0] != '\0')
	{
		// 前缀与正文共享输入行宽度，名称过长时只保留开头，正文仍有可用空间。
		char aName[MAX_NAME_LENGTH];
		str_utf8_truncate(aName, sizeof(aName), WhisperTargetName(), 12);
		static char s_aLabel[MAX_NAME_LENGTH + 24];
		str_format(s_aLabel, sizeof(s_aLabel), "%s %s", Localize("Whisper"), aName);
		return s_aLabel;
	}
	return Localize("Chat");
}

void CChat::OpenChatTargetMenu()
{
	if(Ui()->IsPopupOpen(&m_TargetPopupContext))
	{
		CloseChatTargetMenu();
		return;
	}
	CloseLanguageMenu();
	CloseChatLineMenu();

	CChatTargetPopupContext &Context = m_TargetPopupContext;
	Context.m_pChat = this;
	// 只列出服务器上的其他玩家：跳过自己的主/副连接，私聊不会发给自己。
	SQmChatWhisperCandidate aCandidates[MAX_CLIENTS];
	int NumCandidates = 0;
	for(auto &pPlayerInfo : GameClient()->m_Snap.m_apInfoByName)
	{
		if(pPlayerInfo == nullptr || NumCandidates >= MAX_CLIENTS)
			continue;
		const int ClientId = pPlayerInfo->m_ClientId;
		if(ClientId < 0 || ClientId >= MAX_CLIENTS)
			continue;
		const CGameClient::CClientData &ClientData = GameClient()->m_aClients[ClientId];
		SQmChatWhisperCandidate &Candidate = aCandidates[NumCandidates++];
		Candidate.m_ClientId = ClientId;
		Candidate.m_pName = ClientData.m_aName;
		Candidate.m_Active = ClientData.m_Active;
		Candidate.m_Local = GameClient()->IsLocalClientId(ClientId);
	}
	SQmChatWhisperTarget aTargets[MAX_CLIENTS];
	Context.m_NumPlayers = QmChatCollectWhisperTargets(aCandidates, NumCandidates, aTargets, MAX_CLIENTS);
	for(int i = 0; i < Context.m_NumPlayers; ++i)
	{
		Context.m_aPlayerIds[i] = aTargets[i].m_ClientId;
		str_copy(Context.m_aaPlayerNames[i], aTargets[i].m_pName);
	}

	constexpr float MenuWidth = 190.0f;
	constexpr float RowHeight = 24.0f;
	constexpr float RowSpacing = 3.0f;
	constexpr float HeaderHeight = 20.0f;
	constexpr float MaxListHeight = 210.0f;
	const float FixedHeight = HeaderHeight + 12.0f + 2.0f * (RowHeight + RowSpacing) + 10.0f;
	const float ListHeight = std::min(Context.m_NumPlayers * (RowHeight + RowSpacing), MaxListHeight);
	const float MenuHeight = FixedHeight + ListHeight + 4.0f;

	// 前缀在聊天自己的 300 高坐标系里，弹层要锚到 UI 屏幕坐标。
	const SQmChatViewport Viewport{m_ChatInputMapRect, vec2(std::max(1, Graphics()->WindowWidth()), std::max(1, Graphics()->WindowHeight()))};
	const CUIRect Anchor = Viewport.ToUi(m_InputPrefixRect, *Ui()->Screen());
	Ui()->DoPopupMenu(&m_TargetPopupContext, Anchor.x, Anchor.y, MenuWidth, MenuHeight, &m_TargetPopupContext, PopupChatTargetMenu);
}

void CChat::CloseChatTargetMenu()
{
	if(Ui()->IsPopupOpen(&m_TargetPopupContext))
		Ui()->ClosePopupMenu(&m_TargetPopupContext, true);
	m_TargetMenuOpen = false;
	// 关掉之后这根手指不能再把列表弹回来。
	m_TouchTargetPressed = false;
}

CUi::EPopupMenuFunctionResult CChat::PopupChatTargetMenu(void *pContext, CUIRect View, bool Active)
{
	CChatTargetPopupContext *pPopupContext = static_cast<CChatTargetPopupContext *>(pContext);
	CChat *pChat = pPopupContext->m_pChat;
	CUi *pUi = pChat->Ui();
	const SUiTheme Theme = ResolveConfiguredDropdownListTheme();

	constexpr float RowHeight = 24.0f;
	constexpr float RowSpacing = 3.0f;
	constexpr float FontSize = 10.5f;
	constexpr float HeaderHeight = 20.0f;

	View.Margin(5.0f, &View);

	CUIRect Header, Divider;
	View.HSplitTop(HeaderHeight, &Header, &View);
	View.HSplitTop(4.0f, &Divider, &View);
	pUi->DoLabel(&Header, Localize("Send to"), 10.0f, TEXTALIGN_ML);
	Divider.HMargin(1.5f, &Divider);
	Divider.Draw(Theme.m_Border, IGraphics::CORNER_NONE, 1.0f);
	View.HSplitTop(5.0f, nullptr, &View);

	auto DoRow = [&](CButtonContainer *pButton, const CUIRect &Row, const char *pText, bool Selected, ColorRGBA AccentColor) {
		CUiScopedGaussianBlurSuppression GaussianBlurSuppression(pUi);
		const CUIRect ButtonHitRect = Row;
		const bool Hovered = Active && pUi->MouseHovered(&ButtonHitRect);
		const ColorRGBA BackgroundColor = Selected ? Theme.m_SurfaceFocused : (Hovered ? Theme.m_SurfaceHovered : ColorRGBA(1.0f, 1.0f, 1.0f, 0.05f));
		CUIRect RowRect = Row;
		// 行背景占满整行，文字左右内退与弹层/列表条目同一条公式：否则文字贴着行左缘。
		// 轴向由 token 收口：左右必须用 VMargin，HMargin 在这个仓库改的是上下。
		RowRect.Draw(BackgroundColor, IGraphics::CORNER_ALL, ui_token::list::RowRadius(RowRect.h));
		const CUIRect LabelRect = ui_token::dropdown::EntryLabelRect(RowRect, 0.0f, FontSize);
		SLabelProperties LabelProps;
		LabelProps.m_MaxWidth = LabelRect.w;
		LabelProps.m_EllipsisAtEnd = true;
		LabelProps.SetColor(Selected ? AccentColor : ColorRGBA(1.0f, 1.0f, 1.0f, 0.92f));
		pUi->DoLabel(&LabelRect, pText, FontSize, TEXTALIGN_ML, LabelProps);
		return Active && pUi->DoButtonLogic(pButton, 0, &ButtonHitRect, BUTTONFLAG_LEFT);
	};

	CUIRect AllRow, TeamRow;
	View.HSplitTop(RowHeight, &AllRow, &View);
	View.HSplitTop(RowSpacing, nullptr, &View);
	View.HSplitTop(RowHeight, &TeamRow, &View);
	View.HSplitTop(RowSpacing, nullptr, &View);

	const ColorRGBA Accent = Theme.m_Accent;
	if(DoRow(&pPopupContext->m_AllButton, AllRow, Localize("All"), pChat->m_Mode == MODE_ALL, Accent))
	{
		pChat->SetChatMode(MODE_ALL);
		return CUi::POPUP_CLOSE_CURRENT;
	}
	if(DoRow(&pPopupContext->m_TeamButton, TeamRow, Localize("Team"), pChat->m_Mode == MODE_TEAM, Accent))
	{
		pChat->SetChatMode(MODE_TEAM);
		return CUi::POPUP_CLOSE_CURRENT;
	}

	if(pPopupContext->m_NumPlayers > 0)
	{
		CUIRect DividerView;
		View.HSplitTop(4.0f, &DividerView, &View);
		DividerView.HMargin(1.5f, &DividerView);
		DividerView.Draw(Theme.m_Border, IGraphics::CORNER_NONE, 1.0f);
		View.HSplitTop(3.0f, nullptr, &View);
	}

	CUIRect ListRect = View;
	CScrollRegionParams ScrollParams;
	ScrollParams.m_ScrollUnit = 3.0f * (RowHeight + RowSpacing);
	ScrollParams.m_Interactive = Active;
	ScrollParams.m_pWheelOwnerId = &pPopupContext->m_ScrollRegion;
	pPopupContext->m_ScrollRegion.Begin(&ListRect, &ScrollParams);

	int ClickedIndex = -1;
	for(int i = 0; i < pPopupContext->m_NumPlayers; i++)
	{
		CUIRect Row;
		ListRect.HSplitTop(RowHeight, &Row, &ListRect);
		ListRect.HSplitTop(RowSpacing, nullptr, &ListRect);
		// 超出弹层可视范围的行只登记内容高度，不绘制也不参与命中。
		if(!pPopupContext->m_ScrollRegion.AddRect(Row))
			continue;
		const bool Selected = pChat->m_Mode == MODE_WHISPER && pChat->m_WhisperClientId == pPopupContext->m_aPlayerIds[i];
		if(DoRow(&pPopupContext->m_aPlayerButtons[i], Row, pPopupContext->m_aaPlayerNames[i], Selected, Accent))
			ClickedIndex = i;
	}
	pPopupContext->m_ScrollRegion.End();

	if(ClickedIndex >= 0)
	{
		pChat->SetWhisperTarget(pPopupContext->m_aPlayerIds[ClickedIndex], pPopupContext->m_aaPlayerNames[ClickedIndex]);
		return CUi::POPUP_CLOSE_CURRENT;
	}
	return CUi::POPUP_KEEP_OPEN;
}

void CChat::OnNewSnapshot()
{
	// 观察到目标离开后，后续进入同一槽位的玩家不能继承这次私聊。
	if(m_Mode == MODE_WHISPER && m_WhisperClientId >= 0 && !WhisperTargetValid())
		m_WhisperClientId = -1;
	m_InteractionTracker.PruneInactive([this](int ClientId) {
		return ClientId >= 0 && ClientId < MAX_CLIENTS &&
		       GameClient()->m_aClients[ClientId].m_Active &&
		       GameClient()->m_aClients[ClientId].m_aName[0] != '\0' &&
		       !GameClient()->IsLocalClientId(ClientId);
	});
	if(IsActive())
		RefreshPlayerRosterRevision();
}

void CChat::OnMessage(int MsgType, void *pRawMsg)
{
	OnMessage(MsgType, pRawMsg, -1);
}

void CChat::OnMessage(int MsgType, void *pRawMsg, int SourceConnection)
{
	if(GameClient()->m_SuppressEvents)
		return;

	if(MsgType == NETMSGTYPE_SV_CHAT)
	{
		CNetMsg_Sv_Chat *pMsg = (CNetMsg_Sv_Chat *)pRawMsg;
		if(Client()->State() != IClient::STATE_DEMOPLAYBACK &&
			GameClient()->IsLocalClientId(pMsg->m_ClientId) &&
			IsSensitiveChatCommand(pMsg->m_pMessage))
			return;

		auto &Re = GameClient()->m_QmChatAutomation.RegexChatIgnore();
		if(Re.error().empty() && Re.test(pMsg->m_pMessage))
			return;

		if(Client()->State() != IClient::STATE_DEMOPLAYBACK && pMsg->m_ClientId >= 0 && pMsg->m_ClientId < MAX_CLIENTS)
		{
			const CGameClient::CClientData &Sender = GameClient()->m_aClients[pMsg->m_ClientId];
			if(Sender.m_Active && Sender.m_aName[0] != '\0')
			{
				if(pMsg->m_Team == TEAM_WHISPER_RECV && !GameClient()->IsLocalClientId(pMsg->m_ClientId))
				{
					m_InteractionTracker.RecordWhisperReceived(pMsg->m_ClientId, Sender.m_aName, time());
				}
				else if(pMsg->m_Team == TEAM_WHISPER_SEND && !GameClient()->IsLocalClientId(pMsg->m_ClientId))
				{
					m_InteractionTracker.RecordWhisperSent(pMsg->m_ClientId, Sender.m_aName);
				}
				else if((pMsg->m_Team == 0 || pMsg->m_Team == 1) && !GameClient()->IsLocalClientId(pMsg->m_ClientId))
				{
					for(int LocalId : GameClient()->m_aLocalIds)
					{
						if(LocalId >= 0 && LineShouldHighlight(pMsg->m_pMessage, GameClient()->m_aClients[LocalId].m_aName))
						{
							m_InteractionTracker.RecordMention(pMsg->m_ClientId, Sender.m_aName);
							break;
						}
					}
				}
			}
		}

		if(pMsg->m_ClientId == SERVER_MSG && g_Config.m_ClShowChatSystem)
		{
			const auto PrintSuppressedServerMessage = [this, pMsg]() {
				if(Client()->State() != IClient::STATE_DEMOPLAYBACK)
					StoreSave(pMsg->m_pMessage);
				char aBuf[1024];
				str_copy(aBuf, pMsg->m_pMessage);
				Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "chat/server", aBuf, color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMessageSystemColor)));
			};
			const SQmFocusModeDecisions Focus = GetQmFocusModeDecisions();
			const bool FocusHideSystemInfoMessages = Focus.m_HideSystemInfoMessages;
			const bool FocusHideSystemPromptMessages = Focus.m_HideSystemPromptMessages;
			QmHudNotifications::SServerMessageAnalysis ServerMessageAnalysis;
			const bool ServerMessageHandled = GameClient()->m_QmHudNotifications.HandleServerChat(pMsg->m_pMessage, g_Config.m_QmHudNotificationsEnabled != 0 && g_Config.m_QmHudNotificationsSystem != 0, &ServerMessageAnalysis);
			char aLocalizedServerMessage[1024];
			const bool ServerMessageLocalized = QmHudNotifications::TryFormatLocalizedServerChatMessage(pMsg->m_pMessage, aLocalizedServerMessage, sizeof(aLocalizedServerMessage));
			const char *pDisplayMessage = ServerMessageLocalized ? aLocalizedServerMessage : pMsg->m_pMessage;
			if(QmMacosGraphicsDiagnosticsEnabled())
			{
				char aPayload[256];
				str_format(aPayload, sizeof(aPayload), "event=server_message_received handled=%d show_chat_system=%d notifications=%d focus_hide_info=%d focus_hide_prompt=%d route=%d class=%d text_len=%d",
					ServerMessageHandled ? 1 : 0, g_Config.m_ClShowChatSystem, g_Config.m_QmHudNotificationsSystem,
					FocusHideSystemInfoMessages ? 1 : 0, FocusHideSystemPromptMessages ? 1 : 0,
					static_cast<int>(ServerMessageAnalysis.m_Route), static_cast<int>(ServerMessageAnalysis.m_Class), str_length(pMsg->m_pMessage));
				QmMacosGraphicsDiagnosticsLogPayload("perf/autodiag_chat", aPayload, Client());
			}
			if(g_Config.m_QmAutoAcceptTeamInvite &&
				Client()->State() != IClient::STATE_DEMOPLAYBACK &&
				ServerMessageAnalysis.m_Domain == QmHudNotifications::EServerMessageDomain::Team &&
				ServerMessageAnalysis.m_Class == QmHudNotifications::EServerMessageClass::Prompt)
			{
				const char *pRaw = pMsg->m_pMessage;
				char aTeamNum[32] = {};
				if(pRaw[0] == '\'' && str_find(pRaw + 1, "' invited you to team ") != nullptr)
				{
					const char *pTeamPos = str_find(pRaw, "' invited you to team ");
					const char *pUsePos = pTeamPos ? str_find(pTeamPos + str_length("' invited you to team "), ". Use /team ") : nullptr;
					if(pTeamPos && pUsePos)
						str_truncate(aTeamNum, sizeof(aTeamNum), pTeamPos + str_length("' invited you to team "), pUsePos - (pTeamPos + str_length("' invited you to team ")));
				}
				else if(pRaw[0] == '\'' && str_find(pRaw + 1, "' 邀请你加入 ") != nullptr && str_find(pRaw, "。输入 /team ") != nullptr)
				{
					const char *pTeamPos = str_find(pRaw, "' 邀请你加入 ");
					const char *pUsePos = pTeamPos ? str_find(pTeamPos + str_length("' 邀请你加入 "), "。输入 /team ") : nullptr;
					if(pTeamPos && pUsePos)
					{
						str_truncate(aTeamNum, sizeof(aTeamNum), pTeamPos + str_length("' 邀请你加入 "), pUsePos - (pTeamPos + str_length("' 邀请你加入 ")));
						if(str_endswith(aTeamNum, " 队"))
							aTeamNum[str_length(aTeamNum) - str_length(" 队")] = '\0';
					}
				}
				if(aTeamNum[0] != '\0')
				{
					char aCmd[64];
					str_format(aCmd, sizeof(aCmd), "/team %s", aTeamNum);
					SendChat(0, aCmd);
				}
			}
			// 通知栏成功接管的服务端消息不再重复进入聊天框；未入队的消息继续显示。
			if(ServerMessageHandled && QmHudNotifications::ShouldSuppressServerMessageChat(ServerMessageAnalysis))
			{
				PrintSuppressedServerMessage();
				return;
			}
			AddLine(pMsg->m_ClientId, pMsg->m_Team, pDisplayMessage, false, ServerMessageAnalysis.m_Class, SourceConnection);
		}
		else
		{
			AddLine(pMsg->m_ClientId, pMsg->m_Team, pMsg->m_pMessage, false, std::nullopt, SourceConnection);
		}

		SaveChatLogLine(pMsg->m_ClientId, pMsg->m_Team, pMsg->m_pMessage);

		if(Client()->State() != IClient::STATE_DEMOPLAYBACK &&
			pMsg->m_ClientId == SERVER_MSG)
		{
			StoreSave(pMsg->m_pMessage);
		}
	}
	else if(MsgType == NETMSGTYPE_SV_COMMANDINFO)
	{
		CNetMsg_Sv_CommandInfo *pMsg = (CNetMsg_Sv_CommandInfo *)pRawMsg;
		if(!m_ServerSupportsCommandInfo)
		{
			m_vServerCommands.clear();
			++m_ServerCommandsRevision;
			m_ServerSupportsCommandInfo = true;
		}
		RegisterCommand(pMsg->m_pName, pMsg->m_pArgsFormat, pMsg->m_pHelpText);
	}
	else if(MsgType == NETMSGTYPE_SV_COMMANDINFOREMOVE)
	{
		CNetMsg_Sv_CommandInfoRemove *pMsg = (CNetMsg_Sv_CommandInfoRemove *)pRawMsg;
		UnregisterCommand(pMsg->m_pName);
	}
}

bool CChat::LineShouldHighlight(const char *pLine, const char *pName)
{
	return QmChatMessageFilter::MentionsName(pLine, pName, g_Config.m_QmChatRelatedOnly != 0);
}

static constexpr const char *SAVES_HEADER[] = {
	"Time",
	"Player",
	"Map",
	"Code",
};

// TODO: remove this in a few releases (in 2027 or later)
//       it got deprecated by CGameClient::StoreSave
void CChat::StoreSave(const char *pText)
{
	const char *pStart = str_find(pText, "Team successfully saved by ");
	const char *pMid = str_find(pText, ". Use '/load ");
	const char *pOn = str_find(pText, "' on ");
	const char *pEnd = str_find(pText, pOn ? " to continue" : "' to continue");

	if(!pStart || !pMid || !pEnd || pMid < pStart || pEnd < pMid || (pOn && (pOn < pMid || pEnd < pOn)))
		return;

	char aName[16];
	str_truncate(aName, sizeof(aName), pStart + 27, pMid - pStart - 27);

	char aSaveCode[64];

	str_truncate(aSaveCode, sizeof(aSaveCode), pMid + 13, (pOn ? pOn : pEnd) - pMid - 13);
	GameClient()->m_IslandMessages.Post(QmIslandMessages::EKind::SAVED, 0, aSaveCode);

	char aTimestamp[20];
	str_timestamp_format(aTimestamp, sizeof(aTimestamp), FORMAT_SPACE);

	const bool SavesFileExists = Storage()->FileExists(SAVES_FILE, IStorage::TYPE_SAVE);
	IOHANDLE File = Storage()->OpenFile(SAVES_FILE, IOFLAG_APPEND, IStorage::TYPE_SAVE);
	if(!File)
		return;

	const char *apColumns[4] = {
		aTimestamp,
		aName,
		Client()->GetCurrentMap(),
		aSaveCode,
	};

	if(!SavesFileExists)
	{
		CsvWrite(File, 4, SAVES_HEADER);
	}
	CsvWrite(File, 4, apColumns);
	io_close(File);
}

static bool EnsureChatLogFolder(IStorage *pStorage)
{
	if(!qm_storage::EnsureFolder(pStorage, QM_CHAT_LOG_DIR))
	{
		log_error("chat", "Failed to create chat log folder '%s'", QM_CHAT_LOG_DIR);
		return false;
	}
	return true;
}

static void CleanupOldChatLogs(IStorage *pStorage, const char *pToday, int KeepDays, std::string &LastCleanupDate)
{
	if(KeepDays <= 0 || LastCleanupDate == pToday)
		return;

	time_t TodayDate = 0;
	if(!timestamp_from_str(pToday, "%Y-%m-%d", &TodayDate))
		return;

	SChatLogCleanupData Data;
	Data.m_pStorage = pStorage;
	Data.m_CutoffDate = TodayDate - (time_t)std::max(KeepDays - 1, 0) * 24 * 60 * 60;
	pStorage->ListDirectory(IStorage::TYPE_SAVE, QM_CHAT_LOG_DIR, ChatLogCleanupCallback, &Data);
	LastCleanupDate = pToday;
}

void CChat::SaveChatLogLine(int ClientId, int Team, const char *pLine)
try
{
	if(!g_Config.m_QmChatLogAutoSave || Client()->State() == IClient::STATE_DEMOPLAYBACK || pLine == nullptr || pLine[0] == '\0')
		return;

	char aDate[11];
	str_timestamp_format(aDate, sizeof(aDate), "%Y-%m-%d");

	char aTimestamp[20];
	str_timestamp_format(aTimestamp, sizeof(aTimestamp), FORMAT_SPACE);

	char aName[MAX_NAME_LENGTH];
	if(ClientId == SERVER_MSG)
	{
		str_copy(aName, "server");
	}
	else if(ClientId == CLIENT_MSG)
	{
		str_copy(aName, "client");
	}
	else if(ClientId >= 0 && ClientId < MAX_CLIENTS && GameClient()->m_aClients[ClientId].m_aName[0] != '\0')
	{
		GameClient()->FormatStreamerName(ClientId, aName, sizeof(aName));
	}
	else
	{
		str_format(aName, sizeof(aName), "client %d", ClientId);
	}
	str_sanitize_cc(aName);

	char aText[MAX_LINE_LENGTH];
	str_copy(aText, pLine);
	QmStreamerWordFilter::Filter(aText, g_Config.m_QmStreamerFilterWords != 0);
	str_sanitize_cc(aText);

	char aFilename[IO_MAX_PATH_LENGTH];
	str_format(aFilename, sizeof(aFilename), "%s/%s%s%s", QM_CHAT_LOG_DIR, QM_CHAT_LOG_PREFIX, aDate, QM_CHAT_LOG_EXTENSION);
	char aLine[512];
	if(ClientId == SERVER_MSG || ClientId == CLIENT_MSG)
		str_format(aLine, sizeof(aLine), "[%s] [%s] %s", aTimestamp, ChatLogKind(ClientId, Team), aText);
	else
		str_format(aLine, sizeof(aLine), "[%s] [%s] %s: %s", aTimestamp, ChatLogKind(ClientId, Team), aName, aText);

	// 收消息时快照所有输入，worker 不访问组件、配置或玩家状态。
	m_ChatLogWrites.Enqueue([pStorage = Storage(), pLastCleanupDate = m_pChatLogLastCleanupDate,
					Date = std::string(aDate), Filename = std::string(aFilename), Line = std::string(aLine), KeepDays = g_Config.m_QmChatLogKeepDays] {
		if(!EnsureChatLogFolder(pStorage))
			return;
		CleanupOldChatLogs(pStorage, Date.c_str(), KeepDays, *pLastCleanupDate);
		IOHANDLE File = pStorage->OpenFile(Filename.c_str(), IOFLAG_APPEND, IStorage::TYPE_SAVE);
		if(!File)
		{
			log_error("chat", "Failed to open chat log '%s'", Filename.c_str());
			return;
		}
		io_write(File, Line.data(), Line.size());
		io_write_newline(File);
		io_close(File);
	});
	m_ChatLogWrites.TrySubmit([this](std::shared_ptr<IJob> pJob) { return Engine()->TryAddJob(std::move(pJob)); });
}
catch(const std::bad_alloc &)
{
	// 快照或入队分配失败不阻断消息接收，已有队列仍可由后续帧提交。
}

static std::shared_ptr<const QmChatExport::SMetadata> CaptureChatExportMetadata(CGameClient *pGameClient, int ClientId, int Team, const char *pName, const char *pMessage, int SourceConnection);

void CChat::PrintBlockedMessageToConsole(int ClientId, int Team, const char *pLine, int SourceConnection)
{
	char aName[64] = "";
	bool Highlighted = false;
	const char *pFrom = "chat/all";
	ColorRGBA ChatLogColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMessageColor));

	if(ClientId == SERVER_MSG)
	{
		str_copy(aName, "*** ");
		pFrom = "chat/server";
		ChatLogColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMessageSystemColor));
	}
	else if(ClientId == CLIENT_MSG)
	{
		str_copy(aName, "— ");
		pFrom = "chat/client";
		ChatLogColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMessageClientColor));
	}
	else
	{
		const CGameClient::CClientData &LineAuthor = GameClient()->m_aClients[ClientId];
		char aDisplayName[MAX_NAME_LENGTH];
		GameClient()->FormatStreamerName(ClientId, aDisplayName, sizeof(aDisplayName));

		if(Client()->State() != IClient::STATE_DEMOPLAYBACK && !GameClient()->IsLocalClientId(ClientId))
		{
			for(int LocalId : GameClient()->m_aLocalIds)
				Highlighted |= LocalId >= 0 && LineShouldHighlight(pLine, GameClient()->m_aClients[LocalId].m_aName);
		}
		else if(Client()->State() == IClient::STATE_DEMOPLAYBACK && ClientId != GameClient()->m_Snap.m_LocalClientId)
		{
			const int LocalId = GameClient()->m_Snap.m_LocalClientId;
			Highlighted = LocalId >= 0 && LineShouldHighlight(pLine, GameClient()->m_aClients[LocalId].m_aName);
		}

		if(Team == TEAM_WHISPER_SEND || Team == TEAM_WHISPER_RECV)
		{
			str_copy(aName, Team == TEAM_WHISPER_SEND ? "→" : "←");
			if(LineAuthor.m_Active)
			{
				str_append(aName, " ");
				str_append(aName, aDisplayName);
			}
			Highlighted = Team == TEAM_WHISPER_RECV;
			pFrom = "chat/whisper";
		}
		else
		{
			str_copy(aName, aDisplayName);
			if(Team == 1)
				pFrom = "chat/team";
		}

		const bool Friend = LineAuthor.m_Active && LineAuthor.m_Friend;
		if(Highlighted)
			ChatLogColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMessageHighlightColor));
		else if(Friend && g_Config.m_ClMessageFriend)
			ChatLogColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMessageFriendColor));
		else if(Team == 1)
			ChatLogColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMessageTeamColor));
	}

	char aBuf[1024];
	str_format(aBuf, sizeof(aBuf), "%s%s%s", aName, ClientId >= 0 ? ": " : "", pLine);
	GameClient()->m_GameConsole.PrintLineWithColorSpans(IConsole::OUTPUT_LEVEL_STANDARD, pFrom, aBuf, ChatLogColor, nullptr, 0,
		CaptureChatExportMetadata(GameClient(), ClientId, Team, aName, pLine, SourceConnection));
}

ColorRGBA CChat::PlayerNameColor(int ClientId, int NameColor, bool TeamMessage) const
{
	if(ClientId >= 0 && g_Config.m_QmWarList && g_Config.m_QmWarListChat && GameClient()->m_WarList.GetAnyWar(ClientId))
		return GameClient()->m_WarList.GetPriorityColor(ClientId);
	if(TeamMessage)
		return CalculateNameColor(ColorHSLA(g_Config.m_ClMessageTeamColor));
	if(NameColor == TEAM_RED)
		return ColorRGBA(1.0f, 0.5f, 0.5f, 1.0f);
	if(NameColor == TEAM_BLUE)
		return ColorRGBA(0.7f, 0.7f, 1.0f, 1.0f);
	if(NameColor == TEAM_SPECTATORS)
		return ColorRGBA(0.75f, 0.5f, 0.75f, 1.0f);
	if(ClientId >= 0 && g_Config.m_ClChatTeamColors && GameClient()->m_Teams.Team(ClientId))
		return GameClient()->GetDDTeamColor(GameClient()->m_Teams.Team(ClientId), 0.75f);
	return ColorRGBA(0.8f, 0.8f, 0.8f, 1.0f);
}

void CChat::AddMergedAuthor(CLine &Line, int ClientId)
{
	for(const SMergedAuthor &Author : Line.m_vMergedAuthors)
	{
		if(Author.m_ClientId == ClientId)
			return;
	}

	SMergedAuthor Author;
	Author.m_ClientId = ClientId;
	GameClient()->FormatStreamerName(ClientId, Author.m_aName, sizeof(Author.m_aName));
	str_copy(Author.m_aPlayerName, GameClient()->m_aClients[ClientId].m_aName);
	str_copy(Author.m_aQmTitle, GameClient()->m_QmClient.PlayerCustomTitle(ClientId));
	Author.m_DeveloperBadge = GameClient()->m_QmClient.PlayerHasDeveloperBadge(ClientId);
	Author.m_LocalTitleAuthor = GameClient()->IsLocalClientId(ClientId);
	Author.m_TitleAppearance = GameClient()->m_QmClient.PlayerTitleAppearance(ClientId);

	int NameColor = -2;
	const CGameClient::CClientData &LineAuthor = GameClient()->m_aClients[ClientId];
	if(LineAuthor.m_Active)
	{
		if(LineAuthor.m_Team == TEAM_SPECTATORS)
			NameColor = TEAM_SPECTATORS;
		if(GameClient()->IsTeamPlay())
		{
			if(LineAuthor.m_Team == TEAM_RED)
				NameColor = TEAM_RED;
			else if(LineAuthor.m_Team == TEAM_BLUE)
				NameColor = TEAM_BLUE;
		}
	}
	Author.m_NameColor = PlayerNameColor(ClientId, NameColor, false);
	Line.m_vMergedAuthors.push_back(Author);
	RebuildMergedAuthorName(Line);
}

void CChat::RebuildMergedAuthorName(CLine &Line)
{
	Line.m_aName[0] = '\0';
	for(size_t i = 0; i < Line.m_vMergedAuthors.size(); ++i)
	{
		if(i > 0)
			str_append(Line.m_aName, ",", sizeof(Line.m_aName));
		str_append(Line.m_aName, Line.m_vMergedAuthors[i].m_aName, sizeof(Line.m_aName));
	}
}

void CChat::PrintLineToConsole(const CLine &Line) const
{
	if(Line.m_ConsoleSuppressed)
		return;

	ColorRGBA ChatLogColor = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
	if(Line.m_Highlighted)
		ChatLogColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMessageHighlightColor));
	else if(Line.m_Friend && g_Config.m_ClMessageFriend)
		ChatLogColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMessageFriendColor));
	else if(Line.m_Team)
		ChatLogColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMessageTeamColor));
	else if(Line.m_ClientId == SERVER_MSG)
		ChatLogColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMessageSystemColor));
	else if(Line.m_ClientId == CLIENT_MSG)
		ChatLogColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMessageClientColor));
	else
		ChatLogColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMessageColor));

	const char *pFrom;
	if(Line.m_Whisper)
		pFrom = "chat/whisper";
	else if(Line.m_Team)
		pFrom = "chat/team";
	else if(Line.m_ClientId == SERVER_MSG)
		pFrom = "chat/server";
	else if(Line.m_ClientId == CLIENT_MSG)
		pFrom = "chat/client";
	else
		pFrom = "chat/all";

	char aBuf[4096] = "";
	const bool Merged = Line.m_TimesRepeated > 0 && !Line.m_vMergedAuthors.empty();
	if(!Merged)
	{
		str_format(aBuf, sizeof(aBuf), "%s%s%s", Line.m_aName, Line.m_ClientId >= 0 ? ": " : "", Line.m_aText);
		GameClient()->m_GameConsole.PrintLineWithColorSpans(IConsole::OUTPUT_LEVEL_STANDARD, pFrom, aBuf, ChatLogColor, nullptr, 0, Line.m_pExportMetadata);
		return;
	}

	std::vector<CGameConsole::SColorSpan> vColorSpans;
	vColorSpans.reserve(Line.m_vMergedAuthors.size());
	for(size_t i = 0; i < Line.m_vMergedAuthors.size(); ++i)
	{
		if(i > 0)
			str_append(aBuf, ",", sizeof(aBuf));
		const size_t StartByte = str_length(aBuf);
		str_append(aBuf, Line.m_vMergedAuthors[i].m_aName, sizeof(aBuf));
		const size_t EndByte = str_length(aBuf);
		const int StartChar = (int)str_utf8_offset_bytes_to_chars(aBuf, StartByte);
		const int EndChar = (int)str_utf8_offset_bytes_to_chars(aBuf, EndByte);
		vColorSpans.push_back({StartChar, EndChar - StartChar, Line.m_vMergedAuthors[i].m_NameColor});
	}
	char aCount[16];
	str_format(aCount, sizeof(aCount), " [%d]: ", Line.m_TimesRepeated + 1);
	str_append(aBuf, aCount, sizeof(aBuf));
	str_append(aBuf, Line.m_aText, sizeof(aBuf));
	// 导出记录里的发送者带合并次数，导出的聊天记录才能看出这是一条被合并过的重复消息。
	auto pMetadata = std::make_shared<QmChatExport::SMetadata>();
	if(Line.m_pExportMetadata)
		*pMetadata = *Line.m_pExportMetadata;
	char aRepeated[16];
	str_format(aRepeated, sizeof(aRepeated), " [%d]", Line.m_TimesRepeated + 1);
	pMetadata->m_Sender = std::string(Line.m_aName) + aRepeated;
	pMetadata->m_Message = Line.m_aText;
	GameClient()->m_GameConsole.PrintLineWithColorSpans(IConsole::OUTPUT_LEVEL_STANDARD, pFrom, aBuf, ChatLogColor, vColorSpans.data(), vColorSpans.size(), std::move(pMetadata));
}

void CChat::FlushPendingConsoleLine(bool Force)
{
	if(m_PendingConsoleLineIndex < 0 || m_PendingConsoleLineIndex >= MAX_LINES)
		return;
	CLine &Line = m_aLines[m_PendingConsoleLineIndex];
	if(!Line.m_Initialized)
	{
		m_PendingConsoleLineIndex = -1;
		return;
	}
	const int64_t Now = time();
	if(!Force && g_Config.m_QmMessageMerge && Now >= Line.m_Time && Now - Line.m_Time <= time_freq() * 2)
		return;
	PrintLineToConsole(Line);
	m_PendingConsoleLineIndex = -1;
}

// 收到消息时固化身份与头像：之后改名、换皮肤或断线都不影响已导出/待导出的历史消息。
static std::shared_ptr<const QmChatExport::SMetadata> CaptureChatExportMetadata(CGameClient *pGameClient, int ClientId, int Team, const char *pName, const char *pMessage, int SourceConnection)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return nullptr;
	auto pMetadata = std::make_shared<QmChatExport::SMetadata>();
	pMetadata->m_Sender = pName;
	pMetadata->m_Message = pMessage;
	const int LocalId = pGameClient->m_Snap.m_LocalClientId;
	const bool DemoPlayback = pGameClient->Client()->State() == IClient::STATE_DEMOPLAYBACK;
	const int Connection = SourceConnection >= 0 && SourceConnection < NUM_DUMMIES ? SourceConnection : g_Config.m_ClDummy;
	pMetadata->m_Local = Team == TEAM_WHISPER_SEND || pGameClient->IsLocalClientId(ClientId) ||
			     (DemoPlayback && ClientId == LocalId);
	// 发出私聊时协议中的 ClientId 指向收件人，头像应取实际发件人。
	const int SenderId = QmChatExport::ResolveSenderId(ClientId, Team == TEAM_WHISPER_SEND, Connection, pGameClient->m_aLocalIds, std::size(pGameClient->m_aLocalIds), LocalId, DemoPlayback);
	if(SenderId >= 0 && SenderId < MAX_CLIENTS && pGameClient->m_aClients[SenderId].m_Active)
	{
		pMetadata->m_pAvatar = QmChatAvatar::Capture(pGameClient->m_aClients[SenderId].m_RenderInfo, Connection);
		if(Team == TEAM_WHISPER_SEND)
		{
			char aSenderName[MAX_NAME_LENGTH];
			pGameClient->FormatStreamerName(SenderId, aSenderName, sizeof(aSenderName));
			pMetadata->m_Sender = std::string(aSenderName) + " " + pName;
		}
	}
	return pMetadata;
}

void CChat::AddLine(int ClientId, int Team, const char *pLine, bool ForceVisible)
{
	AddLine(ClientId, Team, pLine, ForceVisible, std::nullopt, -1);
}

void CChat::AddLine(int ClientId, int Team, const char *pLine, bool ForceVisible, std::optional<QmHudNotifications::EServerMessageClass> KnownServerMessageClass, int SourceConnection, int TimesRepeated)
{
	if(pLine == nullptr || ClientId < CLIENT_MSG || ClientId >= MAX_CLIENTS)
		return;
	if(ClientId < 0 && CQmIslandMessages::PrivateMode() && CQmIslandMessages::IsSaveCodeLine(pLine, ClientId == SERVER_MSG))
		pLine = Localize("Save details hidden");
	const char *pOriginalLine = pLine;

	// 只领取本地发送者的真实服务器回显；接收连接可以是另一分身连接。
	const int LocalConnection = ClientId >= 0 && ClientId == GameClient()->m_aLocalIds[0] ? 0 : ClientId >= 0 && ClientId == GameClient()->m_aLocalIds[1] ? 1 :
																				-1;
	const std::string LocalOriginal = LocalConnection >= 0 ? m_OutgoingAnnotations.Consume(LocalConnection, ClientId, Team, pLine, time()) : std::string();
	if(*pLine == 0 || (ClientId == SERVER_MSG && !g_Config.m_ClShowChatSystem))
		return;

	const QmChatMessageFilter::SSettings FilterSettings{g_Config.m_QmChatRelatedOnly != 0, g_Config.m_ClShowChatFriends != 0, g_Config.m_ClShowChatTeamMembersOnly != 0};
	QmChatMessageFilter::SMessage Message;
	Message.m_ClientId = ClientId;
	Message.m_Team = Team;
	if(ClientId >= 0)
	{
		const auto &Author = GameClient()->m_aClients[ClientId];
		const bool DemoPlayback = Client()->State() == IClient::STATE_DEMOPLAYBACK;
		Message.m_CurrentLocal = ClientId == GameClient()->m_Snap.m_LocalClientId;
		Message.m_Local = DemoPlayback ? Message.m_CurrentLocal : GameClient()->IsLocalClientId(ClientId);
		Message.m_Blocked = Author.m_aName[0] == '\0' || Author.m_ChatIgnore ||
				    GameClient()->ShouldBlockWarListPlayer(ClientId) ||
				    (!Message.m_CurrentLocal && (Author.m_Foe || (g_Config.m_QmWarListBlockEnemyChat && GameClient()->m_WarList.IsEnemy(ClientId))));
		Message.m_Friend = Author.m_Friend;
		Message.m_OtherTeam = !Message.m_Blocked && !FilterSettings.m_RelatedOnly && !Message.m_CurrentLocal &&
				      (!FilterSettings.m_FriendsOnly || Message.m_Friend) && FilterSettings.m_TeamOnly &&
				      GameClient()->IsOtherTeam(ClientId) && GameClient()->m_Teams.Team(GameClient()->m_Snap.m_LocalClientId) != TEAM_FLOCK;
		if(FilterSettings.m_RelatedOnly && !Message.m_Blocked && !Message.m_Local && Team != TEAM_WHISPER_SEND && Team != TEAM_WHISPER_RECV)
		{
			// 先按原文判断提及，避免后续显示遮蔽把自己的名字替换掉。
			if(DemoPlayback)
			{
				const int LocalId = GameClient()->m_Snap.m_LocalClientId;
				Message.m_Mentioned = LocalId >= 0 && LineShouldHighlight(pLine, GameClient()->m_aClients[LocalId].m_aName);
			}
			else
			{
				for(int LocalId : GameClient()->m_aLocalIds)
					Message.m_Mentioned |= LocalId >= 0 && LineShouldHighlight(pLine, GameClient()->m_aClients[LocalId].m_aName);
			}
		}
	}
	if(!QmChatMessageFilter::ShouldShow(FilterSettings, Message))
		return;

	// 其它消息出现时结束上一段 echo 连续计数，避免后续重复并入已经被隔开的旧行。
	// 必须放在下面「不显示客户端消息」的提前返回之前：被过滤掉的 echo 也要能结束上一段。
	ResetPendingEchoRepeat();

	// TClient
	if(ClientId == CLIENT_MSG && !g_Config.m_QmShowChatClient)
		return;

	char aFilteredLine[MAX_LINE_LENGTH];
	const char *pFilteredLine = pLine;
	std::vector<std::string> BlockedWords;
	bool BlockWordsConsolePrinted = false;
	const EBlockWordsAction BlockWordsAction = static_cast<EBlockWordsAction>(g_Config.m_QmBlockWordsAction);
	bool IsLocalBlockWordsClient = GameClient()->IsLocalClientId(ClientId);
	if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
		IsLocalBlockWordsClient = ClientId == GameClient()->m_Snap.m_LocalClientId;
	const bool CanHideBlockWordsMessage = ShouldHideBlockWordsMessage(BlockWordsAction, true, ClientId, IsLocalBlockWordsClient, Team);
	ReloadWordFilterFile(false, false);
	ReloadWordFilterFile(true, false);
	const bool UsePublicWords = g_Config.m_QmPublicBlockWords && m_PublicWords.State().HasWords() &&
				    QmPublicWordFilter::IsIncomingPlayerChat(ClientId, IsLocalBlockWordsClient, Team == TEAM_WHISPER_SEND, Client()->State() == IClient::STATE_DEMOPLAYBACK);
	if((UsePublicWords || (g_Config.m_QmBlockWordsEnabled && (g_Config.m_QmBlockWordsList[0] != '\0' || !m_BlockWordsFile.Words().empty()))) &&
		(BlockWordsAction == EBlockWordsAction::REPLACE || CanHideBlockWordsMessage))
	{
		std::string Text = pLine;
		std::vector<std::string> *pMatched = g_Config.m_QmBlockWordsShowConsole ? &BlockedWords : nullptr;
		bool Matched = UsePublicWords && m_PublicWords.State().Filter(Text, g_Config.m_QmBlockWordsReplacementChar, g_Config.m_QmBlockWordsMultiReplace != 0, pMatched);
		Matched |= ApplyBlockWords(Text, pMatched, m_BlockWordsFile);
		if(Matched)
		{
			FlushPendingConsoleLine(true);
			if(g_Config.m_QmBlockWordsShowConsole && !BlockedWords.empty())
			{
				std::string Joined;
				for(size_t i = 0; i < BlockedWords.size(); ++i)
				{
					if(i > 0)
						Joined.append(", ");
					Joined.append(BlockedWords[i]);
				}
				char aBuf[512];
				str_format(aBuf, sizeof(aBuf), "屏蔽词: %s", Joined.c_str());
				const ColorRGBA LogColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmBlockWordsConsoleColor));
				Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "chat/blocklist", aBuf, LogColor);
			}
			PrintBlockedMessageToConsole(ClientId, Team, pLine, SourceConnection);
			BlockWordsConsolePrinted = true;
			if(CanHideBlockWordsMessage)
			{
				return;
			}
			str_copy(aFilteredLine, Text.c_str(), sizeof(aFilteredLine));
			pFilteredLine = aFilteredLine;
		}
	}
	pLine = pFilteredLine;
	// 自定义规则先处理原文；提及与重复合并不受新增的显示遮蔽影响。
	char aMergeText[MAX_LINE_LENGTH];
	str_copy(aMergeText, pLine);
	str_utf8_trim_right(aMergeText);
	const char *pUnmaskedLine = pLine;
	char aStreamerLine[MAX_LINE_LENGTH];
	if(g_Config.m_QmStreamerFilterWords)
	{
		str_copy(aStreamerLine, pLine);
		QmStreamerWordFilter::Filter(aStreamerLine, true);
		pLine = aStreamerLine;
	}
	// 显示层的裁剪只写本地副本。调用方可能传入只读字符串，或继续用原文写日志。
	char aDisplayLine[4 * MAX_LINE_LENGTH + 1];
	str_utf8_truncate(aDisplayLine, sizeof(aDisplayLine), pLine, MAX_LINE_LENGTH);
	str_utf8_trim_right(aDisplayLine);
	char aChatBubbleText[MAX_LINE_LENGTH];
	str_copy(aChatBubbleText, aDisplayLine);
	str_utf8_trim_right(aChatBubbleText);
	auto EmojiMessage = QmDescribeChatEmojis(aChatBubbleText);
	// 显示串裁剪可能去掉残缺的 UTF-8 尾部。只在命中表情时校验原文。
	if(EmojiMessage.m_Mask != 0 && !str_utf8_check(pOriginalLine))
		EmojiMessage = {};
	const char *pHighlightLine = g_Config.m_QmStreamerFilterWords ? pUnmaskedLine : aDisplayLine;
	pLine = aDisplayLine;

	if(*pLine == 0)
		return;

	bool Highlighted = false;

	// Custom color for new line
	std::optional<ColorRGBA> CustomColor = std::nullopt;
	if(ClientId == CLIENT_MSG)
		CustomColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMessageClientColor));

	CLine &PreviousLine = m_aLines[m_CurrentLine];
	const int64_t Now = time();
	FlushPendingConsoleLine(false);

	// Team Number:
	// 0 = global; 1 = team; 2 = sending whisper; 3 = receiving whisper
	if(Client()->State() != IClient::STATE_DEMOPLAYBACK)
	{
		if(ClientId >= 0 && ClientId != GameClient()->m_aLocalIds[0] && ClientId != GameClient()->m_aLocalIds[1])
		{
			for(int LocalId : GameClient()->m_aLocalIds)
			{
				Highlighted |= LocalId >= 0 && LineShouldHighlight(pHighlightLine, GameClient()->m_aClients[LocalId].m_aName);
			}
		}
	}
	else
	{
		// on demo playback use local id from snap directly,
		// since m_aLocalIds isn't valid there
		Highlighted |= GameClient()->m_Snap.m_LocalClientId >= 0 && LineShouldHighlight(pHighlightLine, GameClient()->m_aClients[GameClient()->m_Snap.m_LocalClientId].m_aName);
	}

	// 以收到消息时的认证身份为准，之后不按可能复用的玩家编号改变历史消息。
	const EQmSponsorChatStyle SponsorChatStyle = QmSponsorChatMessageStyle(
		GameClient()->m_QmClient.PlayerChatStyle(ClientId), Highlighted, Team == 1, Team >= 2,
		CustomColor.has_value(), EmojiMessage.m_OnlyEmoji);

	if(g_Config.m_QmMessageMerge && !Highlighted &&
		PreviousLine.m_LocalOriginal == LocalOriginal &&
		PreviousLine.m_Initialized &&
		(PreviousLine.m_ConsoleSuppressed || m_PendingConsoleLineIndex == m_CurrentLine) &&
		PreviousLine.m_CustomColor == CustomColor &&
		PreviousLine.m_ForceVisible == ForceVisible &&
		PreviousLine.m_ConsoleSuppressed == BlockWordsConsolePrinted &&
		PreviousLine.m_EmojiMessage.m_Mask == EmojiMessage.m_Mask &&
		PreviousLine.m_EmojiMessage.m_Single == EmojiMessage.m_Single &&
		CanMergePlayerMessages(PreviousLine.m_ClientId, PreviousLine.m_TeamNumber, PreviousLine.m_aMergeText, PreviousLine.m_Time, ClientId, Team, aMergeText, Now, Highlighted))
	{
		PreviousLine.m_TimesRepeated++;
		PreviousLine.m_SponsorChatStyle = QmSponsorChatMergedStyle(PreviousLine.m_SponsorChatStyle, SponsorChatStyle);
		AddMergedAuthor(PreviousLine, ClientId);
		if(PreviousLine.m_vMergedAuthors.size() > 1)
		{
			PreviousLine.m_Friend = false;
			PreviousLine.m_pManagedTeeRenderInfo = nullptr;
			if(PreviousLine.m_pExportMetadata)
			{
				auto pMetadata = std::make_shared<QmChatExport::SMetadata>(*PreviousLine.m_pExportMetadata);
				pMetadata->m_pAvatar.reset();
				pMetadata->m_Local = std::all_of(PreviousLine.m_vMergedAuthors.begin(), PreviousLine.m_vMergedAuthors.end(), [this](const SMergedAuthor &Author) {
					return GameClient()->IsLocalClientId(Author.m_ClientId);
				});
				PreviousLine.m_pExportMetadata = std::move(pMetadata);
			}
		}
		PreviousLine.m_ConsoleSuppressed |= BlockWordsConsolePrinted;
		PreviousLine.DeleteTextContainers(TextRender());
		PreviousLine.m_BackgroundRect = {};
		PreviousLine.m_BackgroundRounding = 0.0f;
		PreviousLine.m_Time = Now;
		PreviousLine.m_Layout = {};
		PreviousLine.m_ChatEmojiRect = {};
		PreviousLine.m_ContentWidth = 0.0f;
		BeginLinePresentation(PreviousLine.m_Presentation, PreviousLine.m_Time, true);

		CGameClient::CClientData &ClientData = GameClient()->m_aClients[ClientId];
		str_copy(ClientData.m_aChatBubbleText, aChatBubbleText, sizeof(ClientData.m_aChatBubbleText));
		ClientData.m_ChatBubbleEmojiMessage = EmojiMessage;
		ClientData.m_ChatBubbleStartTick = Now;
		ClientData.m_ChatBubbleExpireTick = Now + time_freq() * g_Config.m_QmChatBubbleDuration;
		return;
	}

	FlushPendingConsoleLine(true);

	m_CurrentLine = (m_CurrentLine + 1) % MAX_LINES;
	CLine &CurrentLine = m_aLines[m_CurrentLine];
	CurrentLine.Reset(*this);
	CurrentLine.m_LocalOriginal = LocalOriginal;
	CurrentLine.m_LocalOriginalEmojiMask = QmDescribeChatEmojis(LocalOriginal.c_str()).m_Mask;
	CurrentLine.m_Initialized = true;
	CurrentLine.m_Time = Now;
	BeginLinePresentation(CurrentLine.m_Presentation, CurrentLine.m_Time, false);
	CurrentLine.m_ClientId = ClientId;
	CurrentLine.m_TeamNumber = Team;
	CurrentLine.m_Team = Team == 1;
	CurrentLine.m_Whisper = Team >= 2;
	CurrentLine.m_NameColor = -2;
	CurrentLine.m_CustomColor = CustomColor;
	CurrentLine.m_SponsorChatStyle = SponsorChatStyle;
	CurrentLine.m_ForceVisible = ForceVisible;
	CurrentLine.m_ConsoleSuppressed = BlockWordsConsolePrinted;
	// echo 重复段的计数直接落到行上，聊天渲染已有的 [N] 计数显示会负责呈现它。
	CurrentLine.m_TimesRepeated = TimesRepeated;

	CurrentLine.m_Highlighted = Highlighted;

	str_copy(CurrentLine.m_aText, aChatBubbleText);
	str_copy(CurrentLine.m_aMergeText, aMergeText);
	CurrentLine.m_EmojiMessage = EmojiMessage;
	CurrentLine.m_ServerMessageClass = ResolveLineServerMessageClass(ClientId, CurrentLine.m_aText, KnownServerMessageClass);
	if(m_BacklogCurLine > 0 && ChatLinePassesFocusFilter(GetQmFocusModeDecisions(), ClientId, ForceVisible, CurrentLine.m_ServerMessageClass))
		m_BacklogCurLine = ClampBacklogLine(m_BacklogCurLine + 1, CountInitializedLines(), 1);

	if(CurrentLine.m_ClientId == SERVER_MSG || CurrentLine.m_ClientId == CLIENT_MSG)
	{
		RefreshMessageNamePrefix(CurrentLine.m_ClientId, CurrentLine.m_aName, sizeof(CurrentLine.m_aName), g_Config.m_QmChatHideSystemPrefix != 0);
	}
	else
	{
		const auto &LineAuthor = GameClient()->m_aClients[CurrentLine.m_ClientId];
		str_copy(CurrentLine.m_aQmTitle, GameClient()->m_QmClient.PlayerCustomTitle(CurrentLine.m_ClientId));
		CurrentLine.m_DeveloperBadge = GameClient()->m_QmClient.PlayerHasDeveloperBadge(CurrentLine.m_ClientId);
		CurrentLine.m_LocalTitleAuthor = GameClient()->IsLocalClientId(CurrentLine.m_ClientId);
		CurrentLine.m_TitleAppearance = GameClient()->m_QmClient.PlayerTitleAppearance(CurrentLine.m_ClientId);
		char aDisplayName[MAX_NAME_LENGTH];
		GameClient()->FormatStreamerName(CurrentLine.m_ClientId, aDisplayName, sizeof(aDisplayName));

		if(LineAuthor.m_Active)
		{
			if(LineAuthor.m_Team == TEAM_SPECTATORS)
				CurrentLine.m_NameColor = TEAM_SPECTATORS;

			if(GameClient()->IsTeamPlay())
			{
				if(LineAuthor.m_Team == TEAM_RED)
					CurrentLine.m_NameColor = TEAM_RED;
				else if(LineAuthor.m_Team == TEAM_BLUE)
					CurrentLine.m_NameColor = TEAM_BLUE;
			}
		}

		if(Team == TEAM_WHISPER_SEND)
		{
			str_copy(CurrentLine.m_aName, "→");
			if(LineAuthor.m_Active)
			{
				str_append(CurrentLine.m_aName, " ");
				str_append(CurrentLine.m_aName, aDisplayName);
			}
			CurrentLine.m_NameColor = TEAM_BLUE;
			CurrentLine.m_Highlighted = false;
			Highlighted = false;
		}
		else if(Team == TEAM_WHISPER_RECV)
		{
			str_copy(CurrentLine.m_aName, "←");
			if(LineAuthor.m_Active)
			{
				str_append(CurrentLine.m_aName, " ");
				str_append(CurrentLine.m_aName, aDisplayName);
			}
			CurrentLine.m_NameColor = TEAM_RED;
			CurrentLine.m_Highlighted = true;
			Highlighted = true;
		}
		else
		{
			str_copy(CurrentLine.m_aName, aDisplayName);
		}

		if(LineAuthor.m_Active)
		{
			CurrentLine.m_Friend = LineAuthor.m_Friend;
			CurrentLine.m_pManagedTeeRenderInfo = GameClient()->CreateManagedTeeRenderInfo(LineAuthor);
		}

		if(Team < TEAM_WHISPER_SEND)
			AddMergedAuthor(CurrentLine, ClientId);
		else
			str_copy(CurrentLine.m_aWhisperPeer, LineAuthor.m_aName);
	}

	CurrentLine.m_pExportMetadata = CaptureChatExportMetadata(GameClient(), ClientId, Team, CurrentLine.m_aName, CurrentLine.m_aText, SourceConnection);
	if(g_Config.m_QmMessageMerge && ClientId >= 0 && Team < TEAM_WHISPER_SEND && !CurrentLine.m_ConsoleSuppressed)
		m_PendingConsoleLineIndex = m_CurrentLine;
	else
		PrintLineToConsole(CurrentLine);

	// play sound
	if(ClientId == SERVER_MSG)
	{
		if(Now - m_aLastSoundPlayed[CHAT_SERVER] >= time_freq() * 3 / 10)
		{
			if(g_Config.m_SndServerMessage)
			{
				GameClient()->m_Sounds.Play(CSounds::CHN_GUI, SOUND_CHAT_SERVER, 1.0f);
				m_aLastSoundPlayed[CHAT_SERVER] = Now;
			}
		}
	}
	else if(ClientId == CLIENT_MSG)
	{
		// No sound yet
	}
	else if(Highlighted && Client()->State() != IClient::STATE_DEMOPLAYBACK)
	{
		if(Now - m_aLastSoundPlayed[CHAT_HIGHLIGHT] >= time_freq() * 3 / 10)
		{
			char aBuf[1024];
			str_format(aBuf, sizeof(aBuf), "%s: %s", CurrentLine.m_aName, CurrentLine.m_aText);
			Client()->Notify("DDNet Chat", aBuf);
			if(g_Config.m_SndHighlight)
			{
				GameClient()->m_Sounds.Play(CSounds::CHN_GUI, SOUND_CHAT_HIGHLIGHT, 1.0f);
				m_aLastSoundPlayed[CHAT_HIGHLIGHT] = Now;
			}

			if(g_Config.m_ClEditor)
			{
				GameClient()->Editor()->UpdateMentions();
			}
		}
	}
	else if(Team != TEAM_WHISPER_SEND)
	{
		if(Now - m_aLastSoundPlayed[CHAT_CLIENT] >= time_freq() * 3 / 10)
		{
			bool PlaySound = CurrentLine.m_Team ? g_Config.m_SndTeamChat : g_Config.m_SndChat;
#if defined(CONF_VIDEORECORDER)
			if(IVideo::Current())
			{
				PlaySound &= qm_demo_display::Resolve(g_Config, Client()->State() == IClient::STATE_DEMOPLAYBACK, true).m_Chat;
			}
#endif
			if(PlaySound)
			{
				GameClient()->m_Sounds.Play(CSounds::CHN_GUI, SOUND_CHAT_CLIENT, 1.0f);
				m_aLastSoundPlayed[CHAT_CLIENT] = Now;
			}
		}
	}

	// Set chat bubble for player
	if(ClientId >= 0 && ClientId < MAX_CLIENTS)
	{
		CGameClient::CClientData &ClientData = GameClient()->m_aClients[ClientId];
		str_copy(ClientData.m_aChatBubbleText, aChatBubbleText, sizeof(ClientData.m_aChatBubbleText));
		ClientData.m_ChatBubbleEmojiMessage = EmojiMessage;
		const int64_t BubbleStartTick = time();
		ClientData.m_ChatBubbleStartTick = BubbleStartTick;
		ClientData.m_ChatBubbleExpireTick = BubbleStartTick + time_freq() * g_Config.m_QmChatBubbleDuration;
	}

	// 纯表情消息跳过翻译，混合消息保留双语正文。
	if(!CurrentLine.m_EmojiMessage.m_OnlyEmoji)
		GameClient()->m_Translate.AutoTranslate(CurrentLine);
}

bool CChat::OnPrepareLines(float y, bool ShowLargeArea)
{
	bool EmojiLayoutChanged = false;
	float x = HistoryStartX();
	const SQmFocusModeDecisions Focus = GetQmFocusModeDecisions();

	// 图集或配置字体变化时，正文、头衔及表情行的布局缓存一起失效。
	const uint64_t GlyphAtlasRevision = TextRender()->GlyphAtlasRevision();
	const std::array<int, 12> aChatTextSettings = {g_Config.m_ClChatFontSize, g_Config.m_ClChatWidth, g_Config.m_QmChatTranslationSize, g_Config.m_QmTranslateOutgoingShowOriginal, g_Config.m_QmChatShowScrollbar, g_Config.m_QmChatScrollbarRight, g_Config.m_QmChatHideSystemPrefix, g_Config.m_QmChatShowIds,
		g_Config.m_QmChatSplitView, g_Config.m_QmChatSplitServerFontSize, g_Config.m_QmChatSplitPlayerFontSize, g_Config.m_QmChatSplitGap};
	if(m_PreparedGlyphAtlasRevision != GlyphAtlasRevision || m_aPreparedChatTextSettings != aChatTextSettings)
	{
		m_PreparedGlyphAtlasRevision = GlyphAtlasRevision;
		m_aPreparedChatTextSettings = aChatTextSettings;
		RebuildChat();
	}

	const auto &QmClient = GameClient()->m_QmClient;
	const bool HasDeveloperCredential = QmClient.HasDeveloperCredential();
	const std::array<int, 7> aTitleVisibility = {g_Config.m_QmShowMainTitle, g_Config.m_QmShowDummyTitle, g_Config.m_QmChatSponsorBadges, g_Config.m_QmDeveloperTitle, HasDeveloperCredential,
		GameClient()->m_aLocalIds[IClient::CONN_MAIN], GameClient()->m_aLocalIds[IClient::CONN_DUMMY]};
	m_PrevShowChat = ShowLargeArea;
	if(aTitleVisibility != m_aPrevTitleVisibility)
	{
		m_aPrevTitleVisibility = aTitleVisibility;
		RebuildChat();
	}
	if(m_PrevSponsorChatEffects != (g_Config.m_QmSponsorChatEffects != 0))
	{
		m_PrevSponsorChatEffects = g_Config.m_QmSponsorChatEffects != 0;
		RebuildChat();
	}
	const bool DeveloperBadgeAvailable = QmClient.DeveloperBadge().Available();
	const auto LocalDeveloperTitle = QmDeveloperTitlePolicy(g_Config.m_QmDeveloperTitle, HasDeveloperCredential);
	// 保留消息原始头衔，重新开启本地显示后可以恢复历史消息。
	const auto VisibleTitle = [&](const auto &Author) {
		return g_Config.m_QmChatSponsorBadges && QmClient.ShouldShowPlayerTitle(Author.m_ClientId) &&
				       !(Author.m_LocalTitleAuthor && LocalDeveloperTitle.m_PreferDeveloperBadge) ?
			       Author.m_aQmTitle :
			       "";
	};

	const float HeightLimit = ShowLargeArea ? CHAT_HEIGHT_MIN : CHAT_HEIGHT_FULL;

	const float Begin = x;
	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const float PixelSize = (ScreenY1 - ScreenY0) / Graphics()->ScreenHeight();
	// 行间隔和分栏间距按配置像素换算到聊天虚拟坐标，0 保持默认。
	const float ExtraLineSpacing = (float)g_Config.m_QmChatLineSpacing * PixelSize;
	const float SplitGap = ChatSplitViewEnabled() ? std::max(0, g_Config.m_QmChatSplitGap) * PixelSize : 0.0f;

	int aVisibleIndices[MAX_LINES];
	const int VisibleCount = CollectVisibleHistoryLineIndices(ShowLargeArea, m_BacklogCurLine, Focus, aVisibleIndices);
	const bool SplitView = ChatSplitViewEnabled();
	const int GroupPasses = SplitView ? 2 : 1;
	float PreviousGroupTop = y;
	bool PlayerGroupHadLines = false;
	for(int GroupPass = 0; GroupPass < GroupPasses; ++GroupPass)
	{
		const bool ServerGroup = SplitView && GroupPass == 1;
		const bool PlayerGroup = SplitView && GroupPass == 0;
		float GroupY = GroupPass == 0 || !PlayerGroupHadLines ? y : PreviousGroupTop - SplitGap;
		float GroupTop = GroupY;
		bool GroupHasVisibleLine = false;
		for(int VisibleIndex = 0; VisibleIndex < VisibleCount; ++VisibleIndex)
		{
			const int LineIndex = aVisibleIndices[VisibleIndex];
			CLine &Line = m_aLines[LineIndex];
			if((ServerGroup && !IsServerInfoChatLine(Line.m_ClientId)) || (PlayerGroup && IsServerInfoChatLine(Line.m_ClientId)))
				continue;
			const float LineFontSize = FontSizeForLine(Line.m_ClientId);
			const float LineTeeSize = TeeSizeForFontSize(LineFontSize);
			float LinePaddingX = PaddingXForFontSize(LineFontSize);
			float LinePaddingY = PaddingYForFontSize(LineFontSize);
			float LinePaddingTee = LineTeeSize + MESSAGE_TEE_PADDING_RIGHT;
			if(g_Config.m_ClChatOld)
			{
				LinePaddingX = 0;
				LinePaddingY = 0;
				LinePaddingTee = 0;
			}
			const float LineWidth = g_Config.m_ClChatWidth - (LinePaddingX * 1.5f) - LinePaddingTee;
			const float TextBegin = Begin + LinePaddingX / 2.0f;

			const auto &Emojis = GameClient()->m_QmChatEmoji;
			const EQmChatEmoji SingleEmoji = Line.m_LocalOriginal.empty() ? Line.m_EmojiMessage.m_Single : EQmChatEmoji::NONE;
			const bool RenderChatEmoji = Emojis.CanRender(SingleEmoji);
			const bool SingleEmojiChanged = QmChatEmojiInvalidateChangedLayout(RenderChatEmoji, Line.m_ChatEmojiImageLayout, Line.m_Layout.m_Height);
			const uint32_t ReadyInlineEmojis = SingleEmoji == EQmChatEmoji::NONE ? Emojis.ReadyMask(Line.m_EmojiMessage.m_Mask | Line.m_LocalOriginalEmojiMask) : 0;
			const bool LineEmojiLayoutChanged = SingleEmojiChanged || ReadyInlineEmojis != Line.m_ReadyInlineEmojiMask;
			Line.m_ReadyInlineEmojiMask = ReadyInlineEmojis;
			EmojiLayoutChanged |= LineEmojiLayoutChanged;
			// 隐藏身份后清除旧消息的头衔，并重新计算包含头衔的布局缓存。
			bool TitleHidden = false;
			if(Line.m_SponsorChatStyle != EQmSponsorChatStyle::NONE && GameClient()->ShouldHideStreamerIdentity(Line.m_ClientId))
			{
				Line.m_SponsorChatStyle = EQmSponsorChatStyle::NONE;
				TitleHidden = true;
			}
			if((Line.m_aQmTitle[0] != '\0' || Line.m_DeveloperBadge) && GameClient()->ShouldHideStreamerIdentity(Line.m_ClientId))
			{
				Line.m_aQmTitle[0] = '\0';
				Line.m_DeveloperBadge = false;
				TitleHidden = true;
			}
			for(auto &Author : Line.m_vMergedAuthors)
			{
				if(Line.m_SponsorChatStyle != EQmSponsorChatStyle::NONE && GameClient()->ShouldHideStreamerIdentity(Author.m_ClientId))
				{
					Line.m_SponsorChatStyle = EQmSponsorChatStyle::NONE;
					TitleHidden = true;
				}
				if((Author.m_aQmTitle[0] != '\0' || Author.m_DeveloperBadge) && GameClient()->ShouldHideStreamerIdentity(Author.m_ClientId))
				{
					Author.m_aQmTitle[0] = '\0';
					Author.m_DeveloperBadge = false;
					TitleHidden = true;
				}
			}
			const bool MergedPlayerMessages = Line.m_TimesRepeated > 0 && !Line.m_vMergedAuthors.empty();
			const auto HasWavyTitle = [&](const auto &Author) {
				return Author.m_TitleAppearance.m_Opacity > 0 &&
				       VisibleTitle(Author)[0] != '\0';
			};
			const bool WaveVisible = g_Config.m_QmTitleTextWave && (MergedPlayerMessages ?
											       std::any_of(Line.m_vMergedAuthors.begin(), Line.m_vMergedAuthors.end(), HasWavyTitle) :
											       HasWavyTitle(Line));
			const float TitleBobPadding = WaveVisible ? LineFontSize * QM_TITLE_TEXT_WAVE_AMPLITUDE : 0.0f;
			if(LineEmojiLayoutChanged || TitleHidden || TitleBobPadding != Line.m_QmTitleBobPadding)
			{
				Line.DeleteTextContainers(TextRender());
				Line.m_ChatEmojiRect = {};
				Line.m_Layout.m_Height = -1.0f;
				Line.m_QmTitleBobPadding = TitleBobPadding;
			}
			Line.m_Layout.SelectView(ShowLargeArea);
			if(Line.m_ColorPreparationPending)
				Line.m_Layout.m_Height = -1.0f;
			const bool PreparedContent = RenderChatEmoji ? Line.m_ChatEmojiRect.w > 0.0f :
								       Line.m_TextContainerIndex.Valid() || !Line.m_vInlineEmojis.empty();
			const bool LinePrepared = !Line.m_ColorPreparationPending && PreparedContent;
			if(LinePrepared && Line.m_Layout.m_Height >= 0.0f)
			{
				const float LayoutBottom = GroupY;
				GroupY = AdvanceChatLineStack(GroupY, Line.m_Layout.m_Height, ExtraLineSpacing, ClampPresentationProgress(Line.m_Presentation.m_LayoutVisibility));
				if(!QmScrollLineVisibleInViewportTop(GroupY, LayoutBottom, HeightLimit))
					break;
				GroupHasVisibleLine = true;
				GroupTop = GroupY;
				continue;
			}

			Line.DeleteTextContainers(TextRender());
			Line.m_ChatEmojiRect = {};
			Line.m_vDeveloperBadgeRects.clear();
			Line.m_vTitleBadges.clear();
			const auto LayoutTitle = [&](CTextCursor &Cursor, const auto &Author, bool Prepare) {
				if(!g_Config.m_QmChatSponsorBadges || !GameClient()->m_QmClient.ShouldShowPlayerTitle(Author.m_ClientId))
					return;
				const char *pTitle = VisibleTitle(Author);
				const bool DeveloperBadge = Author.m_LocalTitleAuthor ?
								    LocalDeveloperTitle.m_ShowDeveloperBadge && !GameClient()->ShouldHideStreamerIdentity(Author.m_ClientId) :
								    Author.m_DeveloperBadge;
				if(QmUseDeveloperBadgeFallback(pTitle, DeveloperBadge, DeveloperBadgeAvailable))
				{
					const CUIRect Rect = QmLayoutDeveloperBadge(Cursor);
					if(Prepare)
						Line.m_vDeveloperBadgeRects.push_back(Rect);
					return;
				}
				if(!pTitle[0])
					return;

				const auto &Appearance = Author.m_TitleAppearance;
				std::string Text = QmTitleDisplayText(pTitle, Appearance);
				const float LabelSize = Appearance.m_BackdropEnabled ? QmTitleBadgeLabelFontSize(Cursor.m_FontSize) : Cursor.m_FontSize;
				const float LabelWidth = QmMeasureTitleText(*TextRender(), Text.c_str(), LabelSize).w;
				const CUIRect Rect = QmLayoutTitleBadge(Cursor, LabelWidth, Appearance);
				if(Prepare)
				{
					auto &Badge = Line.m_vTitleBadges.emplace_back();
					Badge.m_Rect = Rect;
					Badge.m_Appearance = Appearance;
					Badge.m_DisplayText = std::move(Text);
					Badge.m_SweepSeed = str_quickhash(Author.m_aName) | 0x80000000u;
				}
			};
			const bool MultipleAuthors = Line.m_vMergedAuthors.size() > 1;
			// 多人合并的续行只保留第一个人的前缀占位。
			const bool IndentMessage = MultipleAuthors || !g_Config.m_ClChatOld;
			float FirstAuthorPrefixWidth = 0.0f;
			if(MultipleAuthors)
			{
				const SMergedAuthor &FirstAuthor = Line.m_vMergedAuthors.front();
				CTextCursor PrefixCursor;
				PrefixCursor.m_FontSize = LineFontSize;
				PrefixCursor.m_LineWidth = LineWidth;
				LayoutTitle(PrefixCursor, FirstAuthor, false);
				FirstAuthorPrefixWidth = PrefixCursor.m_X +
							 TextRender()->TextWidth(LineFontSize, FirstAuthor.m_aName) + TextRender()->TextWidth(LineFontSize, ": ");
			}

			char aClientId[16] = "";
			if(!MultipleAuthors && g_Config.m_QmChatShowIds && Line.m_ClientId >= 0 && Line.m_aName[0] != '\0' && !GameClient()->ShouldHideStreamerIdentity(Line.m_ClientId))
			{
				GameClient()->FormatClientId(Line.m_ClientId, aClientId, EClientIdFormat::NO_INDENT);
			}

			char aCount[12];
			if(Line.m_ClientId < 0)
				str_format(aCount, sizeof(aCount), "[%d] ", Line.m_TimesRepeated + 1);
			else
				str_format(aCount, sizeof(aCount), " [%d]", Line.m_TimesRepeated + 1);

			const char *pText = Line.m_aText;
			if(Line.m_ClientId < 0 && CQmIslandMessages::PrivateMode() && CQmIslandMessages::IsSaveCodeLine(pText, Line.m_ClientId == SERVER_MSG))
				pText = Localize("Save details hidden");

			const CColoredParts ColoredParts = CColoredParts::ParseOrBorrow(pText, Line.m_ClientId == CLIENT_MSG);
			Line.m_ColorPreparationPending = ColoredParts.ParseFailed();
			if(!ColoredParts.Colors().empty() && ColoredParts.Colors()[0].m_Index == 0)
				Line.m_CustomColor = ColoredParts.Colors()[0].m_Color;
			pText = ColoredParts.Text();
			const bool HideTranslatedText = pText != Line.m_aText;
			char aStreamerText[MAX_LINE_LENGTH];
			bool FilteredAfterColors = false;
			if(g_Config.m_QmStreamerFilterWords)
			{
				str_copy(aStreamerText, pText);
				FilteredAfterColors = QmStreamerWordFilter::Filter(aStreamerText, true);
				pText = aStreamerText;
			}
			Line.m_RenderSponsorChatStyle = QmSponsorChatMessageStyle(
				g_Config.m_QmSponsorChatEffects ? Line.m_SponsorChatStyle : EQmSponsorChatStyle::NONE,
				Line.m_Highlighted, Line.m_Team, Line.m_Whisper,
				Line.m_CustomColor.has_value() || !ColoredParts.Colors().empty(), Line.m_EmojiMessage.m_OnlyEmoji);

			const char *pTranslatedError = nullptr;
			const char *pTranslatedText = nullptr;
			std::string StreamerTranslatedText;
			const char *pTranslatedLanguage = nullptr;
			if(!Line.m_LocalOriginal.empty() && !HideTranslatedText)
			{
				// 网络正文是译文，本地原文复用小字号第二文本块，主播隐藏时不展示。
				pTranslatedText = Line.m_LocalOriginal.c_str();
				if(g_Config.m_QmStreamerFilterWords)
				{
					StreamerTranslatedText = QmChatTranslationDisplayText(Line.m_LocalOriginal, HideTranslatedText, true);
					pTranslatedText = StreamerTranslatedText.c_str();
				}
			}
			else if(Line.m_pTranslateResponse != nullptr && Line.m_pTranslateResponse->m_Text[0])
			{
				// If hidden and there is translated text
				if(HideTranslatedText)
				{
					pTranslatedError = Localize("Translated text hidden due to streamer mode");
				}
				else if(Line.m_pTranslateResponse->m_Error)
				{
					pTranslatedError = Line.m_pTranslateResponse->m_Text;
				}
				else
				{
					pTranslatedText = Line.m_pTranslateResponse->m_Text;
					if(g_Config.m_QmStreamerFilterWords)
					{
						StreamerTranslatedText = QmChatTranslationDisplayText(pTranslatedText, false, true);
						pTranslatedText = StreamerTranslatedText.c_str();
					}
					if(Line.m_pTranslateResponse->m_Language[0] != '\0')
						pTranslatedLanguage = Line.m_pTranslateResponse->m_Language;
				}
			}

			bool PrimaryIsNetworkText = true;
			if(pTranslatedText)
			{
				const auto Blocks = QmChatTranslationTextBlocks(pText, pTranslatedText, !Line.m_LocalOriginal.empty(), g_Config.m_QmTranslateOutgoingShowOriginal != 0);
				pText = Blocks.m_pPrimary;
				pTranslatedText = Blocks.m_pSecondary;
				PrimaryIsNetworkText = Blocks.m_PrimaryIsNetworkText;
			}
			const auto InlineEmojiMask = [&](bool NetworkText) {
				return ReadyInlineEmojis & (NetworkText ? Line.m_EmojiMessage.m_Mask : Line.m_LocalOriginalEmojiMask);
			};
			const auto MeasureMessage = [&](CTextCursor &Cursor, const char *pMessage, bool NetworkText) {
				QmLayoutInlineChatEmojis(Cursor, pMessage, InlineEmojiMask(NetworkText), [&](const char *pSegment, int Length) { TextRender()->TextEx(&Cursor, pSegment, Length); }, [](EQmChatEmoji, const CUIRect &) {});
			};

			// get the y offset (calculate it if we haven't done that yet)
			if(Line.m_Layout.m_Height < 0.0f)
			{
				CTextCursor MeasureCursor;
				MeasureCursor.SetPosition(vec2(TextBegin, 0.0f));
				MeasureCursor.m_FontSize = LineFontSize;
				MeasureCursor.m_Flags = 0;
				MeasureCursor.m_LineWidth = LineWidth;
				MeasureCursor.m_LineSpacing = 2.0f * TitleBobPadding;

				if(!MultipleAuthors && Line.m_ClientId >= 0 && Line.m_aName[0] != '\0')
				{
					MeasureCursor.m_X += LinePaddingTee;

					if(Line.m_Friend && g_Config.m_ClMessageFriend)
					{
						MeasureSolidFriendHeart(TextRender(), &MeasureCursor);
					}
				}

				TextRender()->TextEx(&MeasureCursor, aClientId);
				if(MergedPlayerMessages)
				{
					for(size_t AuthorIndex = 0; AuthorIndex < Line.m_vMergedAuthors.size(); ++AuthorIndex)
					{
						if(AuthorIndex > 0)
							TextRender()->TextEx(&MeasureCursor, ",");
						LayoutTitle(MeasureCursor, Line.m_vMergedAuthors[AuthorIndex], false);
						TextRender()->TextEx(&MeasureCursor, Line.m_vMergedAuthors[AuthorIndex].m_aName);
					}
				}
				else
				{
					LayoutTitle(MeasureCursor, Line, false);
					TextRender()->TextEx(&MeasureCursor, Line.m_aName);
				}
				if(Line.m_TimesRepeated > 0)
					TextRender()->TextEx(&MeasureCursor, aCount);

				// 与行高共用失效时机，绘制时复用同一换行决定。
				Line.m_Layout.m_MergedMessageInline = MultipleAuthors && QmChatMergedMessageFitsInline(MeasureCursor, [&](CTextCursor &InlineCursor) {
					TextRender()->TextEx(&InlineCursor, ": ");
					QmChatApplyMergedMessageIndent(InlineCursor, FirstAuthorPrefixWidth);
					if(RenderChatEmoji)
						LayoutQmChatEmoji(InlineCursor, QmChatEmojiChatDisplaySize(LineFontSize));
					else
						MeasureMessage(InlineCursor, pText, PrimaryIsNetworkText);
				});

				if(Line.m_ClientId >= 0 && Line.m_aName[0] != '\0')
				{
					TextRender()->TextEx(&MeasureCursor, MultipleAuthors && !Line.m_Layout.m_MergedMessageInline ? ":\n" : ": ");
				}

				CTextCursor AppendCursor = MeasureCursor;
				AppendCursor.m_LongestLineWidth = 0.0f;
				if(MultipleAuthors)
				{
					QmChatApplyMergedMessageIndent(AppendCursor, FirstAuthorPrefixWidth);
				}
				else if(IndentMessage)
				{
					QmChatApplyMessageIndent(AppendCursor);
				}

				if(RenderChatEmoji)
				{
					const SQmChatEmojiCursorLayout EmojiLayout = LayoutQmChatEmoji(AppendCursor, QmChatEmojiChatDisplaySize(LineFontSize));
					Line.m_Layout.m_Height = std::max(AppendCursor.Height(), EmojiLayout.m_RequiredHeight + 2.0f * TitleBobPadding) + LinePaddingY;
				}
				else if(pTranslatedText || pTranslatedError)
				{
					Line.m_Layout.m_TextBlocks = QmChatMeasureTextBlocks(AppendCursor, QmChatTranslationFontSize(LineFontSize, g_Config.m_QmChatTranslationSize), [&](CTextCursor &Cursor) { MeasureMessage(Cursor, pText, PrimaryIsNetworkText); }, [&](CTextCursor &Cursor) {
						MeasureMessage(Cursor, pTranslatedText ? pTranslatedText : pTranslatedError, !PrimaryIsNetworkText);
						if(pTranslatedLanguage)
						{
							TextRender()->TextEx(&Cursor, " [");
							TextRender()->TextEx(&Cursor, pTranslatedLanguage);
							TextRender()->TextEx(&Cursor, "]");
						} });
					Line.m_Layout.m_Height = Line.m_Layout.m_TextBlocks.m_Height + LinePaddingY;
				}
				else
				{
					MeasureMessage(AppendCursor, pText, PrimaryIsNetworkText);
				}

				if(!RenderChatEmoji && !pTranslatedText && !pTranslatedError)
					Line.m_Layout.m_Height = AppendCursor.Height() + LinePaddingY;
			}

			const float LineHeight = Line.m_Layout.m_Height;
			const float LayoutVisibility = ClampPresentationProgress(Line.m_Presentation.m_LayoutVisibility);
			const float LayoutBottom = GroupY;
			GroupY = AdvanceChatLineStack(GroupY, LineHeight, ExtraLineSpacing, LayoutVisibility);
			// 超出 HUD 的聊天高度预算：停止准备更旧消息。
			if(!QmScrollLineVisibleInViewportTop(GroupY, LayoutBottom, HeightLimit))
				break;
			GroupHasVisibleLine = true;
			GroupTop = GroupY;
			// 渲染落点必须与上面的堆叠游标同口径减去额外行间隔，否则行距只减少可视行数、不改变行位置。
			const float TargetY = LayoutBottom - (LineHeight + ExtraLineSpacing);

			const float TextYOffset = TargetY + LinePaddingY / 2.0f;
			if(Line.m_TextYOffset != TextYOffset)
				Line.DeleteTextContainers(TextRender());
			Line.m_TextYOffset = TextYOffset;

			int CurRenderFlags = TextRender()->GetRenderFlags();
			TextRender()->SetRenderFlags(CurRenderFlags | ETextRenderFlags::TEXT_RENDER_FLAG_NO_AUTOMATIC_QUAD_UPLOAD);

			// reset the cursor
			CTextCursor LineCursor;
			const float PrimaryVisualOffset = pTranslatedText || pTranslatedError ? Line.m_Layout.m_TextBlocks.m_PrimaryOffset : 0.0f;
			LineCursor.SetPosition(vec2(TextBegin, Line.m_TextYOffset + TitleBobPadding + PrimaryVisualOffset));
			LineCursor.m_FontSize = LineFontSize;
			LineCursor.m_LineWidth = LineWidth;
			LineCursor.m_LineSpacing = 2.0f * TitleBobPadding;
			if(Line.m_TextContainerIndex.Valid())
			{
				CTextCursor ClearCursor = LineCursor;
				TextRender()->RecreateTextContainerSoft(Line.m_TextContainerIndex, &ClearCursor, "");
			}

			// Message is from valid player
			if(!MultipleAuthors && Line.m_ClientId >= 0 && Line.m_aName[0] != '\0')
			{
				LineCursor.m_X += LinePaddingTee;

				if(Line.m_Friend && g_Config.m_ClMessageFriend)
				{
					AppendSolidFriendHeart(
						TextRender(),
						Line.m_TextContainerIndex,
						&LineCursor,
						color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMessageFriendHeartColor)));
				}
			}

			// render name
			ColorRGBA NameColor;
			if(Line.m_CustomColor)
				NameColor = *Line.m_CustomColor;
			else if(Line.m_ClientId == SERVER_MSG)
				NameColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMessageSystemColor));
			else if(Line.m_ClientId == CLIENT_MSG)
				NameColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMessageClientColor));
			else
				NameColor = PlayerNameColor(Line.m_ClientId, Line.m_NameColor, Line.m_Team);

			if(MergedPlayerMessages)
			{
				TextRender()->TextColor(Line.m_vMergedAuthors.front().m_NameColor);
				TextRender()->CreateOrAppendTextContainer(Line.m_TextContainerIndex, &LineCursor, aClientId);
				for(size_t AuthorIndex = 0; AuthorIndex < Line.m_vMergedAuthors.size(); ++AuthorIndex)
				{
					TextRender()->TextColor(Line.m_vMergedAuthors[AuthorIndex].m_NameColor);
					if(AuthorIndex > 0)
						TextRender()->CreateOrAppendTextContainer(Line.m_TextContainerIndex, &LineCursor, ",");
					LayoutTitle(LineCursor, Line.m_vMergedAuthors[AuthorIndex], true);
					TextRender()->CreateOrAppendTextContainer(Line.m_TextContainerIndex, &LineCursor, Line.m_vMergedAuthors[AuthorIndex].m_aName);
				}
				NameColor = Line.m_vMergedAuthors.back().m_NameColor;
			}
			else
			{
				TextRender()->TextColor(NameColor);
				TextRender()->CreateOrAppendTextContainer(Line.m_TextContainerIndex, &LineCursor, aClientId);
				LayoutTitle(LineCursor, Line, true);
				TextRender()->CreateOrAppendTextContainer(Line.m_TextContainerIndex, &LineCursor, Line.m_aName);
			}

			if(Line.m_TimesRepeated > 0)
			{
				TextRender()->TextColor(1.0f, 1.0f, 1.0f, 0.3f);
				TextRender()->CreateOrAppendTextContainer(Line.m_TextContainerIndex, &LineCursor, aCount);
			}

			if(Line.m_ClientId >= 0 && Line.m_aName[0] != '\0')
			{
				TextRender()->TextColor(NameColor);
				TextRender()->CreateOrAppendTextContainer(Line.m_TextContainerIndex, &LineCursor, MultipleAuthors && !Line.m_Layout.m_MergedMessageInline ? ":\n" : ": ");
			}

			ColorRGBA Color;
			EQmChatGradientRole GradientRole = EQmChatGradientRole::NORMAL;
			if(Line.m_CustomColor)
			{
				Color = *Line.m_CustomColor;
			}
			else if(Line.m_ClientId == SERVER_MSG)
			{
				Color = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMessageSystemColor));
				GradientRole = EQmChatGradientRole::SYSTEM;
			}
			else if(Line.m_ClientId == CLIENT_MSG)
			{
				Color = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMessageClientColor));
				GradientRole = EQmChatGradientRole::CLIENT;
			}
			else if(Line.m_Highlighted)
			{
				Color = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMessageHighlightColor));
				GradientRole = EQmChatGradientRole::HIGHLIGHT;
			}
			else if(Line.m_Friend && g_Config.m_ClMessageFriend)
			{
				Color = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMessageFriendColor));
				GradientRole = EQmChatGradientRole::FRIEND;
			}
			else if(Line.m_Team)
			{
				Color = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMessageTeamColor));
				GradientRole = EQmChatGradientRole::TEAM;
			}
			else // regular message
			{
				Color = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMessageColor));
				GradientRole = EQmChatGradientRole::NORMAL;
			}
			if(Line.m_RenderSponsorChatStyle == EQmSponsorChatStyle::PLATINUM)
				Color = QmSponsorChatPlatinumColor(0.0f, Color.a);
			else if(Line.m_RenderSponsorChatStyle == EQmSponsorChatStyle::FLUID)
				Color = ColorRGBA(1, 1, 1, Color.a);
			TextRender()->TextColor(Color);

			CTextCursor AppendCursor = LineCursor;
			AppendCursor.m_TrackLineRanges = Line.m_RenderSponsorChatStyle == EQmSponsorChatStyle::PLATINUM;
			AppendCursor.m_LongestLineWidth = 0.0f;
			if(MultipleAuthors)
			{
				QmChatApplyMergedMessageIndent(AppendCursor, FirstAuthorPrefixWidth);
			}
			else if(IndentMessage)
			{
				QmChatApplyMessageIndent(AppendCursor);
			}

			STextContainerIndex &BodyContainer = Line.m_RenderSponsorChatStyle != EQmSponsorChatStyle::NONE ? Line.m_BodyTextContainerIndex : Line.m_TextContainerIndex;
			if(Line.m_BodyTextContainerIndex.Valid())
			{
				if(Line.m_RenderSponsorChatStyle == EQmSponsorChatStyle::NONE)
					TextRender()->DeleteTextContainer(Line.m_BodyTextContainerIndex);
				else
				{
					CTextCursor ClearCursor = AppendCursor;
					TextRender()->RecreateTextContainerSoft(Line.m_BodyTextContainerIndex, &ClearCursor, "");
				}
			}
			const auto AppendMessage = [&](CTextCursor &Cursor, const char *pMessage, bool UseGradient, bool NetworkText) {
				const bool Platinum = Line.m_RenderSponsorChatStyle == EQmSponsorChatStyle::PLATINUM;
				if(UseGradient && Platinum)
					QmSponsorChatAddPlatinumSplits(Cursor, pMessage, Color.a);
				if(NetworkText && !FilteredAfterColors && !ColoredParts.TryAddSplitsToCursor(Cursor))
					Line.m_ColorPreparationPending = true;
				const bool SpatialGradient = UseGradient && Line.m_RenderSponsorChatStyle == EQmSponsorChatStyle::NONE && Line.m_CustomColor == std::nullopt && ColoredParts.Colors().empty();
				const auto Gradient = QmChatGradientStyle(g_Config, GradientRole, Color);
				const CQmChatGradientPaint Paint(TextRender(), Cursor, pMessage, SpatialGradient ? &Gradient : nullptr);
				const uint32_t InlineMask = InlineEmojiMask(NetworkText);
				const auto EmitText = [&](const char *pSegment, int Length) {
					if(InlineMask != 0 && !Cursor.m_vColorSplits.empty())
					{
						const auto FirstActive = std::find_if(Cursor.m_vColorSplits.begin(), Cursor.m_vColorSplits.end(), [&](const STextColorSplit &Split) {
							return Split.m_Length < 0 || Split.m_CharIndex + Split.m_Length > Cursor.m_CharCount;
						});
						Cursor.m_vColorSplits.erase(Cursor.m_vColorSplits.begin(), FirstActive);
					}
					TextRender()->CreateOrAppendTextContainer(BodyContainer, &Cursor, pSegment, Length);
				};
				QmLayoutInlineChatEmojis(Cursor, pMessage, InlineMask, EmitText, [&](EQmChatEmoji Emoji, const CUIRect &Rect) {
					Line.m_vInlineEmojis.push_back({Emoji, Rect});
				});
				Cursor.m_vColorSplits.clear();
			};

			if(RenderChatEmoji)
			{
				const SQmChatEmojiCursorLayout EmojiLayout = LayoutQmChatEmoji(AppendCursor, QmChatEmojiChatDisplaySize(LineFontSize));
				Line.m_ChatEmojiRect = EmojiLayout.m_Rect;
			}
			else if(pTranslatedText || pTranslatedError)
			{
				AppendCursor.m_CalculateVisualBoundingBox = true;
				AppendMessage(AppendCursor, pText, true, PrimaryIsNetworkText);
				const float OriginalWidth = AppendCursor.m_LongestLineWidth;
				CTextCursor SecondaryCursor = QmChatSecondaryCursor(AppendCursor,
					QmChatTranslationFontSize(LineFontSize, g_Config.m_QmChatTranslationSize), Line.m_Layout.m_TextBlocks.m_SecondaryOffset);
				ColorRGBA ColorSub = Color;
				if(pTranslatedError)
				{
					ColorSub.r = 0.7f;
					ColorSub.g = 0.6f;
					ColorSub.b = 0.6f;
				}
				else
				{
					ColorSub.r *= 0.7f;
					ColorSub.g *= 0.7f;
					ColorSub.b *= 0.7f;
				}
				TextRender()->TextColor(ColorSub);
				AppendMessage(SecondaryCursor, pTranslatedText ? pTranslatedText : pTranslatedError, pTranslatedError == nullptr, !PrimaryIsNetworkText);
				if(pTranslatedLanguage)
				{
					ColorRGBA ColorLang = ColorSub;
					ColorLang.r *= 0.8f;
					ColorLang.g *= 0.8f;
					ColorLang.b *= 0.8f;
					TextRender()->TextColor(ColorLang);
					TextRender()->CreateOrAppendTextContainer(BodyContainer, &SecondaryCursor, " [");
					TextRender()->CreateOrAppendTextContainer(BodyContainer, &SecondaryCursor, pTranslatedLanguage);
					TextRender()->CreateOrAppendTextContainer(BodyContainer, &SecondaryCursor, "]");
				}
				AppendCursor = std::move(SecondaryCursor);
				AppendCursor.m_LongestLineWidth = std::max(OriginalWidth, AppendCursor.m_LongestLineWidth);
				TextRender()->TextColor(Color);
			}
			else
			{
				AppendMessage(AppendCursor, pText, true, true);
			}

			if(Line.m_aText[0] != '\0' || Line.m_aName[0] != '\0')
			{
				float FullWidth = LinePaddingX * 1.5f;
				if(IndentMessage)
				{
					FullWidth += QmChatIndentedContentWidth(LineCursor, AppendCursor);
				}
				else
				{
					FullWidth += std::max(LineCursor.m_LongestLineWidth, AppendCursor.m_LongestLineWidth);
				}
				Line.m_ContentWidth = std::max(0.0f, FullWidth);
				if(!g_Config.m_ClChatOld)
				{
					// 消息气泡：单行取整行高一半 → 完整胶囊，多行保持圆角矩形（圆角比旧的一档大）。
					// 这里只记录几何与圆角，绘制交给 DrawRoundedSurface 走公共圆角曲线链；旧实现
					// 缓存一个直绘四边形容器，只认圆弧，换曲线档位后气泡与它自己的背景模糊会错位，
					// 也没法让单行/多行用两种圆角。
					// 单行气泡高度使用本条消息的字号，不能在分栏模式下沿用全局字号。
					const float SingleLineHeight = LineFontSize + LinePaddingY;
					const bool SingleLineBubble = ui_token::chat::BubbleIsSingleLine(LineHeight, SingleLineHeight);
					Line.m_BackgroundRect = {Begin, TargetY, FullWidth, LineHeight};
					Line.m_BackgroundRounding = ui_token::chat::BubbleRadius(SingleLineBubble, LineHeight, SingleLineHeight);
				}
			}

			TextRender()->SetRenderFlags(CurRenderFlags);
			if(Line.m_TextContainerIndex.Valid())
				TextRender()->UploadTextContainer(Line.m_TextContainerIndex);
			if(Line.m_BodyTextContainerIndex.Valid())
				TextRender()->UploadTextContainer(Line.m_BodyTextContainerIndex);
			if(Line.m_ClientId == SERVER_MSG && Line.m_TextContainerIndex.Valid() && QmMacosGraphicsDiagnosticsEnabled())
			{
				char aPayload[192];
				str_format(aPayload, sizeof(aPayload), "event=server_message_upload_requested class=%d text_container=%d text_buffering=%d",
					static_cast<int>(Line.m_ServerMessageClass), Line.m_TextContainerIndex.m_Index, Graphics()->IsTextBufferingEnabled() ? 1 : 0);
				QmMacosGraphicsDiagnosticsLogPayload("perf/autodiag_chat", aPayload, Client());
			}
		}
		if(GroupPass == 0)
		{
			PreviousGroupTop = GroupTop;
			PlayerGroupHadLines = GroupHasVisibleLine;
		}
	}

	TextRender()->TextColor(TextRender()->DefaultTextColor());
	return EmojiLayoutChanged;
}

void CChat::OnRender()
{
	m_ChatLogWrites.TrySubmit([this](std::shared_ptr<IJob> pJob) { return Engine()->TryAddJob(std::move(pJob)); });
	m_PublicWords.Update(Http(), Storage(), g_Config.m_QmPublicBlockWords != 0, time_get() / time_freq());
	m_EmojiButtonRect = {};
	m_TranslateButton.m_RectValid = false;
	ReloadWordFilterFile(false, false);
	ReloadWordFilterFile(true, false);
	if(m_LastSavePrivacy != CQmIslandMessages::PrivateMode())
	{
		m_LastSavePrivacy = CQmIslandMessages::PrivateMode();
		RebuildChat();
	}
	if(m_LastStreamerFilterWords != g_Config.m_QmStreamerFilterWords || m_LastStreamerFilterRevision != QmStreamerWordFilter::Revision())
	{
		m_LastStreamerFilterWords = g_Config.m_QmStreamerFilterWords;
		m_LastStreamerFilterRevision = QmStreamerWordFilter::Revision();
		if(g_Config.m_QmStreamerFilterWords)
		{
			for(auto &Line : m_aLines)
			{
				if(!Line.m_Initialized)
					continue;
				if(QmStreamerWordFilter::Filter(Line.m_aText, true) && Line.m_EmojiMessage.m_Mask != 0)
					Line.m_EmojiMessage = QmDescribeChatEmojis(Line.m_aText);
				QmStreamerWordFilter::Filter(Line.m_aName, true);
				for(auto &Author : Line.m_vMergedAuthors)
				{
					QmStreamerWordFilter::Filter(Author.m_aName, true);
					QmStreamerWordFilter::Filter(Author.m_aPlayerName, true);
				}
			}
		}
		RebuildChat();
	}
	FlushPendingConsoleLine(false);
	if(HasPendingEchoLine() && !EchoRepeatWithinWindow(time(), m_PendingEchoRepeatTime, std::clamp(g_Config.m_QmEchoMergeWindowMs, 0, 60000)))
		ResetPendingEchoRepeat();
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
	{
		HideCompletionHuds();
		return;
	}
	// 合影超采样静帧：抓帧那一帧聊天不进成片。开关是 IClient::PoseCaptureActive，
	// 只在抓帧的几帧为真，观看模式（poses_open）仍照常显示聊天。
	if(Client()->PoseCaptureActive())
	{
		HideCompletionHuds();
		return;
	}
	// 专注模式只隐藏聊天显示。待发消息继续按原顺序发送与重试。
	m_PendingChatMessages.ProcessReady(m_LastChatSend, time(), time_freq(), [&](const CPendingChatMessages::SMessage &Pending) {
		// 固定连接的译文排队期间身份变化时丢弃，不能换玩家代发。
		if(Pending.m_Connection >= 0 && (Pending.m_ClientId < 0 || Pending.m_ClientId != GameClient()->m_aLocalIds[Pending.m_Connection]))
			return true;
		return SendChat(Pending.m_Team, Pending.m_Text.c_str(), Pending.m_Original.empty() ? nullptr : Pending.m_Original.c_str(), Pending.m_Connection, Pending.m_RecordCommand ? Pending.m_Text.c_str() : nullptr);
	});

	const SQmFocusModeDecisions Focus = GetQmFocusModeDecisions();
	const bool FocusHideChat = Focus.m_HidePlayerMessages;
	const bool FocusHideSystemInfoMessages = Focus.m_HideSystemInfoMessages;
	const bool FocusHideSystemPromptMessages = Focus.m_HideSystemPromptMessages;
	const bool FocusHideEcho = Focus.m_HideEchoMessages;
	const bool HudEditorPreview = GameClient()->m_HudEditor.IsActive();
	const bool HasForceVisibleLine = std::any_of(std::begin(m_aLines), std::end(m_aLines), [](const CLine &Line) { return Line.m_Initialized && Line.m_ForceVisible; });
	// HUD 编辑器要给聊天元素一份稳定的占位内容：专注模式把所有行都过滤掉时，
	// 不能连元素一起提前返回，否则选框里永远空白。
	if(!HudEditorPreview && !ShouldRenderAnyFocusFilteredChat(FocusHideChat, FocusHideSystemInfoMessages, FocusHideSystemPromptMessages, FocusHideEcho, HasForceVisibleLine))
	{
		HideCompletionHuds();
		return;
	}

	const bool InputActive = m_Mode != MODE_NONE;
	const bool ShowLargeArea = ShouldShowLargeArea(m_Show, InputActive, g_Config.m_ClShowChat, HudEditorPreview);
	const bool ExtraAnimations = g_Config.m_QmUiMotionLevel > 0 && GameClient()->UiRuntimeV2()->Enabled();
	const int64_t Now = time();
	// 动画与滚动物理必须共用渲染帧的真实步长。time() 只有毫秒精度，
	// 60 Hz 下会在 15/16/17 ms 之间跳，弹簧每帧推进不均匀，滚动看起来一顿一顿。
	float DeltaSeconds = GameClient()->UiRuntimeV2()->FrameClock().m_RenderDt;
	if(HudEditorPreview)
		DeltaSeconds = 0.0f;
	else
		UpdatePresentationStates(Now, DeltaSeconds, ShowLargeArea, ExtraAnimations, Focus);

	const float Height = 300.0f;
	const float Width = Height * Graphics()->ScreenAspect();
	Graphics()->MapScreen(0.0f, 0.0f, Width, Height);
	const bool ChatScrollbarEnabled = g_Config.m_QmChatShowScrollbar != 0;
	const bool ChatScrollbarOnRight = g_Config.m_QmChatScrollbarRight != 0;
	const CUIRect ChatRect = {0.0f, 50.0f, std::min(Width, std::max(190.0f, g_Config.m_ClChatWidth + 32.0f)), 250.0f};
	// 聊天是固定区域元素：选框、拖动和位置锚定都按整块区域算。
	// 若按当帧内容包围盒上报，消息一多一少整块就会被重新锚定到保存位置，
	// 实机里最后一条消息永远贴着那个点，改行内留白也看不出变化。
	const float ChatElementBottom = 300.0f - (g_Config.m_QmStatusBar ? g_Config.m_QmStatusBarHeight : 0.0f);
	CUIRect ChatElementRect{ChatRect.x, CHAT_HEIGHT_MIN, ChatRect.w, std::max(0.0f, ChatElementBottom - CHAT_HEIGHT_MIN)};
	const auto HudEditorScope = GameClient()->m_HudEditor.BeginTransform(EHudEditorElement::Chat, ChatRect);
	float MapX0, MapY0, MapX1, MapY1;
	Graphics()->GetScreen(&MapX0, &MapY0, &MapX1, &MapY1);
	m_ChatInputMapRect = {MapX0, MapY0, MapX1 - MapX0, MapY1 - MapY0};
	UpdatePointerState();

	float x = HistoryStartX();
	// 元素宽度按这一帧真正画出来的最右边界收缩：Canvas 的蓝框要和聊天内容同宽，
	// 不能一直顶着配置上限，否则右边会留出一大块空白，元素也挪不到屏幕右侧。
	float ChatContentRight = x;
	CQmChatVisibleBounds VisibleBounds(ChatRect);
	auto ExtendBounds = [&](float X, float Y, float W, float H) {
		VisibleBounds.Extend({X, Y, W, H});
	};

	// TClient
	float y = 300.0f - (20.0f * FontSize() / 6.0f + (g_Config.m_QmStatusBar ? g_Config.m_QmStatusBarHeight : 0.0f));
	// float y = 300.0f - 20.0f * FontSize() / 6.0f;

	float ScaledFontSize = FontSize() * (8.0f / 6.0f);
	const float CommandPreviewFontSize = ScaledFontSize * 0.5f;
	const float InputLineWidth = std::max(Width - 190.0f, 190.0f);
	const char *pInputModeLabel = ChatTargetLabel();
	// 手机：前缀拆成两个按钮——模式（全体/队伍）与发送对象列表（▾）。
	const float InputModeLabelWidth = TextRender()->TextWidth(ScaledFontSize, pInputModeLabel);
	constexpr float InputChannelChipWidth = 14.0f;
	// 只有手机拆成两个按钮；桌面保持「全体: 」原样。
	const bool MobileChannelChips = QmUiMobilePlatform();
	const float InputPrefixWidth = MobileChannelChips ? InputModeLabelWidth + InputChannelChipWidth + 8.0f : InputModeLabelWidth + TextRender()->TextWidth(ScaledFontSize, ": ");
	// 翻译按钮在输入行最左侧，行宽先扣除按钮区，再扣除「全体」等前缀。
	const bool ShowEmojiButton = g_Config.m_QmChatEmojiCompletion != 0;
	const float CommandPreviewMaxWidth = QmChatInputMessageWidth(InputLineWidth, ScaledFontSize, InputPrefixWidth, ShowEmojiButton);
	char aCommandPreview[MAX_LINE_LENGTH];
	const char *pChatInput = m_Input.GetString();
	// 用法提示从原始正文取参数，输入被遮挡时也要隐藏提示。
	const bool HasCommandPreview = m_Mode != MODE_NONE && !ShouldCensorChatInput(pChatInput) && BuildCommandUsagePreview(pChatInput, aCommandPreview, sizeof(aCommandPreview));
	CUIRect InputBlockRect = {};
	bool InputBlockRectValid = false;
	if(HasCommandPreview)
	{
		// 提示显示在输入行下方，先把输入行整体上移，避免与底部历史消息重叠
		const STextBoundingBox PreviewBoundingBox = TextRender()->TextBoundingBox(CommandPreviewFontSize, aCommandPreview, -1, CommandPreviewMaxWidth);
		y -= PreviewBoundingBox.m_H + 4.0f;
	}

	// HUD 编辑器里也画输入行外壳（翻译按钮 + 「全体:」前缀），
	// 这样预览的底边和真正打开聊天框时的最低一行一致；但不激活输入框。
	if(InputActive || HudEditorPreview)
	{
		const SQmChatInputLayout InputLayout = QmChatResolveInputLayout(x, y, InputLineWidth, ScaledFontSize, InputPrefixWidth, ShowEmojiButton);
		ChatContentRight = std::max(ChatContentRight, InputLayout.m_TextStartX + InputPrefixWidth);

		// render chat input
		CTextCursor InputCursor;
		InputCursor.SetPosition(vec2(InputLayout.m_TextStartX, y));
		InputCursor.m_FontSize = ScaledFontSize;
		InputCursor.m_LineWidth = InputLayout.m_CursorLineWidth;

		TextRender()->TextEx(&InputCursor, pInputModeLabel);

		if(MobileChannelChips)
		{
			// 模式按钮与发送对象按钮底板，画在文字下面。高度与左侧翻译按钮同源
			// （QmChatInputRowHeight）：同一行的两个按钮各算一次行高就会一大一小。
			const float ChipHeight = QmChatInputRowHeight(InputCursor.m_FontSize);
			const float ChipY = y - (ChipHeight - InputCursor.m_FontSize) * 0.5f;
			CUIRect ModeChip = {InputLayout.m_TextStartX - 2.0f, ChipY, InputModeLabelWidth + 4.0f, ChipHeight};
			CUIRect TargetChip = {ModeChip.x + ModeChip.w + 2.0f, ChipY, InputChannelChipWidth, ChipHeight};
			ModeChip.Draw(ui_token::color::SURFACE_GLASS, IGraphics::CORNER_ALL, 4.0f);
			TargetChip.Draw(ui_token::color::SURFACE_GLASS, IGraphics::CORNER_ALL, 4.0f);
			Ui()->DoLabel(&TargetChip, FontIcons::FONT_ICON_CHEVRON_DOWN, std::min(9.0f, InputCursor.m_FontSize), TEXTALIGN_MC);
			// 两个按钮之间留出间隔，正文从按钮区右端开始。
			InputCursor.m_X = InputLayout.m_TextStartX + InputPrefixWidth;
		}
		else
			TextRender()->TextEx(&InputCursor, ": ");

		const float MessageMaxWidth = InputLayout.m_MessageMaxWidth;
		const float InputContentHeight = 2.25f * InputCursor.m_FontSize;
		const float InputClipPaddingTop = std::max(1.0f, InputCursor.m_FontSize * 0.18f);
		const float InputClipPaddingBottom = std::max(1.0f, InputCursor.m_FontSize * 0.10f);
		const float InputClipPaddingX = std::max(1.0f, InputCursor.m_FontSize * 0.18f);
		const float InputClipPaddingRight = std::min(InputClipPaddingX, QM_CHAT_TRANSLATE_BUTTON_GAP - 1.0f);
		const CUIRect InputContentRect = {InputCursor.m_X, InputCursor.m_Y, MessageMaxWidth, InputContentHeight};
		const CUIRect InputClippingRect = {InputContentRect.x - InputClipPaddingX, InputContentRect.y - InputClipPaddingTop, InputContentRect.w + InputClipPaddingX + InputClipPaddingRight, InputContentRect.h + InputClipPaddingTop + InputClipPaddingBottom};
		InputBlockRect = {x, InputContentRect.y, InputLineWidth, InputContentRect.h};
		InputBlockRectValid = true;
		// 输入行分三段：翻译按钮、发送对象前缀、正文。手机上一个输入行要同时承担
		// 「切换全体/私聊」和「拉起软键盘」，只有正文区才唤起输入法，点前缀弹出发送对象。
		// 两个按钮只在手机端存在：桌面保留「全体: 」整块前缀，不能留下隐形热区。
		if(MobileChannelChips)
		{
			m_InputModeRect = {InputLayout.m_TextStartX - 2.0f, InputContentRect.y, std::max(1.0f, InputModeLabelWidth + 4.0f), InputContentRect.h};
			m_InputTargetRect = {m_InputModeRect.x + m_InputModeRect.w + 2.0f, InputContentRect.y, InputChannelChipWidth, InputContentRect.h};
		}
		else
		{
			m_InputModeRect = {};
			m_InputTargetRect = {};
		}
		m_InputPrefixRect = {InputLayout.m_TextStartX, InputContentRect.y, std::max(1.0f, InputPrefixWidth), InputContentRect.h};
		m_InputTextRect = {InputContentRect.x, InputContentRect.y, std::max(1.0f, x + InputLineWidth - InputContentRect.x), InputContentRect.h};

		// 触摸点输入行：正文区移动光标并拉起软键盘；前缀打开发送对象；松手补一次软键盘。
		// 聊天输入是自绘的，不像 DoEditBox 会自动维护鼠标选择状态，这里补齐同样的流程。
		const CUIRect InputTranslateButtonRect = {InputLayout.m_ButtonX, InputLayout.m_ButtonY, InputLayout.m_ButtonW, InputLayout.m_ButtonH};
		const CUIRect EmojiButtonRect{InputLayout.m_EmojiButtonX, InputLayout.m_ButtonY, InputLayout.m_ButtonW, InputLayout.m_ButtonH};
		const vec2 InputMousePos = PointerLocalPos();
		const bool AnyChatPopupOpenNow = Ui()->IsPopupOpen(&m_LanguagePopupContext) || Ui()->IsPopupOpen(&m_ChatLinePopupContext) || Ui()->IsPopupOpen(&m_TargetPopupContext);
		const bool PointerInsideText = m_InputTextRect.Inside(InputMousePos);
		const bool PointerInsideTranslate = InputTranslateButtonRect.Inside(InputMousePos);
		CLineInput::SMouseSelection *pMouseSelection = m_Input.GetMouseSelection();
		if(ShowEmojiButton && InputActive && !HudEditorPreview && !AnyChatPopupOpenNow && !m_LanguageMenuOpen &&
			!GameClient()->m_Menus.IsActive() && !GameClient()->m_HudEditor.IsActive())
		{
			const bool InsideEmoji = EmojiButtonRect.Inside(InputMousePos);
			const SQmChatViewport TouchViewport{m_ChatInputMapRect, vec2(300.0f * Graphics()->ScreenAspect(), 300.0f)};
			const CUIRect Touch = TouchViewport.ToPixels({InputMousePos.x, InputMousePos.y, 0, 0});
			if(m_PointerFinger && PointerPressed())
			{
				m_TouchEmojiPressed = InsideEmoji;
				if(!InsideEmoji && m_EmojiHud.Active())
				{
					m_TouchEmojiPanelPressed = m_EmojiHud.Press(Touch.x, Touch.y, m_Input.GetString(), m_Input.GetCursorOffset());
					if(!m_TouchEmojiPanelPressed)
						m_EmojiHud.Dismiss();
				}
			}
			if(!PointerDown())
			{
				if(m_TouchEmojiPressed && InsideEmoji)
					ToggleEmojiBrowser();
				if(m_TouchEmojiPanelPressed)
				{
					std::string Completion;
					size_t Cursor;
					if(m_EmojiHud.Release(Touch.x, Touch.y, m_Input.GetString(), m_Input.GetCursorOffset(), Completion, Cursor))
						ApplyCommandHudCompletion(Completion, Cursor);
				}
				m_TouchEmojiPressed = false;
				m_TouchEmojiPanelPressed = false;
			}
		}
		// 翻译按钮：按下记一笔，松手打开翻译弹窗。这里必须优先于正文区判断，
		// 否则同一根手指会被当成“点正文”，结果弹出输入法而不是二级弹窗。
		if(!AnyChatPopupOpenNow && !HudEditorPreview && !PointerDown() && m_TouchTranslatePressed)
		{
			m_TouchTranslatePressed = false;
			if(PointerInsideTranslate)
				OpenLanguageMenu();
		}
		// ▾ 发送对象列表同样在「抬手」时才打开：按下就开的话，同一次触摸的抬起会被
		// 弹层当成“点外部”，菜单刚出现就闪掉了。
		if(!AnyChatPopupOpenNow && !HudEditorPreview && !PointerDown() && m_TouchTargetPressed)
		{
			m_TouchTargetPressed = false;
			if(m_InputTargetRect.Inside(InputMousePos))
				OpenChatTargetMenu();
		}
		if(!AnyChatPopupOpenNow && !HudEditorPreview && PointerPressed() && PointerInsideTranslate)
		{
			m_TouchTranslatePressed = true;
			if(pMouseSelection != nullptr)
			{
				pMouseSelection->m_Selecting = false;
				pMouseSelection->m_PressMouse = vec2(0, 0);
				pMouseSelection->m_ReleaseMouse = vec2(0, 0);
			}
		}
		else if(MobileChannelChips && !AnyChatPopupOpenNow && !HudEditorPreview && PointerPressed() && m_InputModeRect.Inside(InputMousePos))
		{
			// 点模式块：全体 ↔ 队伍。
			ToggleChannelMode();
		}
		else if(MobileChannelChips && !AnyChatPopupOpenNow && !HudEditorPreview && PointerPressed() && m_InputTargetRect.Inside(InputMousePos))
		{
			// 点 ▾ 块：只记一笔，抬手再弹列表（见上面的抬起处理）。
			m_TouchTargetPressed = true;
			if(pMouseSelection != nullptr)
			{
				pMouseSelection->m_Selecting = false;
				pMouseSelection->m_PressMouse = vec2(0, 0);
				pMouseSelection->m_ReleaseMouse = vec2(0, 0);
			}
		}
		else if(!AnyChatPopupOpenNow && PointerInsideText && PointerPressed())
		{
			pMouseSelection->m_Selecting = true;
			pMouseSelection->m_PressMouse = InputMousePos;
			pMouseSelection->m_ReleaseMouse = InputMousePos;
			pMouseSelection->m_Offset.x = m_Input.GetScrollOffset();
		}
		else if(pMouseSelection->m_Selecting)
		{
			pMouseSelection->m_ReleaseMouse = InputMousePos;
			if(!PointerDown())
			{
				pMouseSelection->m_Selecting = false;
				// 系统可能在这一下点击里把软键盘收起，正文区松手后重新拉起。
				if(PointerInsideText)
					Input()->EnsureScreenKeyboardShown();
			}
		}
		ExtendBounds(x, InputClippingRect.y, InputClippingRect.x + InputClippingRect.w - x, InputClippingRect.h);
		const SQmChatViewport ClipViewport{m_ChatInputMapRect, vec2(Graphics()->ScreenWidth(), Graphics()->ScreenHeight())};
		const auto InputPixelClip = ClipViewport.ClipPixels(InputClippingRect);
		Graphics()->ClipEnable((int)InputPixelClip.x, (int)InputPixelClip.y, (int)InputPixelClip.w, (int)InputPixelClip.h);

		float ScrollOffset = m_Input.GetScrollOffset();
		float ScrollOffsetChange = m_Input.GetScrollOffsetChange();

		// 输入内容与前缀标签（「全体」/「队伍」/「聊天」，见上方 pInputModeLabel 的 TextEx）
		// 共用 InputContentRect.y 作为首行起点。防裁切只需把 InputClippingRect 向上扩
		// InputClipPaddingTop，不能在文本这里再加一次，否则输入内容会比前缀低一个 padding。
		const CUIRect InputCursorRect = {InputContentRect.x, InputContentRect.y - ScrollOffset, 0.0f, 0.0f};
		STextBoundingBox BoundingBox{};
		if(InputActive)
		{
			m_Input.Activate(EInputPriority::CHAT); // Ensure that the input is active
			const bool WasChanged = m_Input.WasChanged();
			const bool WasCursorChanged = m_Input.WasCursorChanged();
			const bool Changed = WasChanged || WasCursorChanged;
			BoundingBox = m_Input.Render(&InputCursorRect, InputCursor.m_FontSize, TEXTALIGN_TL, Changed, MessageMaxWidth, 0.0f);
		}

		Graphics()->ClipDisable();

		if(InputActive)
		{
			// Scroll up or down to keep the caret inside the content rect.
			// 光标与文本同基准（首行起点即 InputContentRect.y），无需再扣除顶部 padding。
			const float CaretPositionY = m_Input.GetCaretPosition().y - ScrollOffsetChange;
			if(CaretPositionY < InputContentRect.y)
				ScrollOffsetChange -= InputContentRect.y - CaretPositionY;
			else if(CaretPositionY + InputCursor.m_FontSize > InputContentRect.y + InputContentRect.h)
				ScrollOffsetChange += CaretPositionY + InputCursor.m_FontSize - (InputContentRect.y + InputContentRect.h);

			Ui()->DoSmoothScrollLogic(&ScrollOffset, &ScrollOffsetChange, InputContentRect.h, BoundingBox.m_H);

			m_Input.SetScrollOffset(ScrollOffset);
			m_Input.SetScrollOffsetChange(ScrollOffsetChange);
		}

		const bool CompletionBlocked = !InputActive || HudEditorPreview || GameClient()->m_HudEditor.IsActive() ||
					       GameClient()->m_Menus.IsActive() || m_LanguageMenuOpen || AnyChatPopupOpenNow;
		const bool CanShowCompletionHuds = !CompletionBlocked && !Input()->HasComposition();
		if(CanShowCompletionHuds)
			UpdateCommandHudCandidates();
		else
			HideCompletionHuds(!CompletionBlocked && ShowEmojiButton);

		// 补全提示也属于正文区域，不能跨过独立的翻译按钮操作区。
		Graphics()->ClipEnable((int)InputPixelClip.x, (int)InputPixelClip.y, (int)InputPixelClip.w, (int)InputPixelClip.h);
		// 自动补全提示：优先展示智能命令/参数/私信行内灰字（与候选浮层实时联动），关闭时回退到官方 DDNet 提示。
		const std::string CommandGhost = (CanShowCompletionHuds && g_Config.m_QmChatCommandCompletion && !m_Input.HasSelection()) ?
							 m_CommandHud.GhostText(m_Input.GetString(), m_Input.GetCursorOffset(), !m_EditingNewLine) :
							 std::string();
		if(!CommandGhost.empty())
		{
			const vec2 CaretPosition = m_Input.GetCaretPosition();
			const float RemainingWidth = std::max(0.0f, InputContentRect.x + MessageMaxWidth - CaretPosition.x);
			if(RemainingWidth > 1.0f)
			{
				CTextCursor GhostCursor;
				GhostCursor.SetPosition(CaretPosition);
				GhostCursor.m_FontSize = InputCursor.m_FontSize;
				GhostCursor.m_LineWidth = RemainingWidth;
				GhostCursor.m_Flags = TEXTFLAG_RENDER | TEXTFLAG_STOP_AT_END | TEXTFLAG_ELLIPSIS_AT_END | TEXTFLAG_DISALLOW_NEWLINE;
				TextRender()->TextColor(1.0f, 1.0f, 1.0f, 0.48f);
				TextRender()->TextEx(&GhostCursor, CommandGhost.c_str());
				TextRender()->TextColor(TextRender()->DefaultTextColor());
			}
		}
		else if(!g_Config.m_QmChatCommandCompletion && m_Input.GetString()[0] == '/' && m_Input.GetString()[1] != '\0' && !m_vServerCommands.empty())
		{
			for(const auto &Command : m_vServerCommands)
			{
				if(str_startswith_nocase(Command.m_aName, m_Input.GetString() + 1))
				{
					InputCursor.m_X = InputCursor.m_X + TextRender()->TextWidth(InputCursor.m_FontSize, m_Input.GetString(), -1, InputCursor.m_LineWidth);
					InputCursor.m_Y = m_Input.GetCaretPosition().y;
					TextRender()->TextColor(1.0f, 1.0f, 1.0f, 0.5f);
					TextRender()->TextEx(&InputCursor, Command.m_aName + str_length(m_Input.GetString() + 1));
					TextRender()->TextColor(TextRender()->DefaultTextColor());
					break;
				}
			}
		}
		else if(!g_Config.m_QmChatEmojiCompletion)
		{
			// 表情补全提示：唯一匹配时显示剩余字符；多候选时以逗号分隔展示所有可能码
			const int HintColonLength = QmChatEmojiColonUtf8Length(m_Input.GetString());
			if(HintColonLength > 0)
			{
				const SQmChatEmojiDefinition *apHintMatches[QM_CHAT_EMOJI_COUNT];
				const int NumHintMatches = QmChatEmojiCollectByPrefix(m_Input.GetString() + HintColonLength, apHintMatches, (int)QM_CHAT_EMOJI_COUNT);
				if(NumHintMatches > 0)
				{
					char aHint[128];
					if(NumHintMatches == 1)
					{
						const char *pTyped = m_Input.GetString() + HintColonLength;
						const char *pMatch = apHintMatches[0]->m_pText + 1;
						str_copy(aHint, pMatch + str_length(pTyped));
					}
					else
					{
						QmChatEmojiFormatCandidates(apHintMatches, NumHintMatches, aHint, sizeof(aHint));
					}
					if(aHint[0] != '\0')
					{
						InputCursor.m_X = InputCursor.m_X + TextRender()->TextWidth(InputCursor.m_FontSize, m_Input.GetString(), -1, InputCursor.m_LineWidth);
						InputCursor.m_Y = m_Input.GetCaretPosition().y;
						TextRender()->TextColor(1.0f, 1.0f, 1.0f, 0.5f);
						TextRender()->TextEx(&InputCursor, aHint);
						TextRender()->TextColor(TextRender()->DefaultTextColor());
					}
				}
			}
		}

		Graphics()->ClipDisable();

		// 斜杠指令用法提示：在输入行下方显示一行小字说明当前指令的作用
		if(HasCommandPreview)
		{
			CTextCursor PreviewCursor;
			const float PreviewY = InputContentRect.y + std::min(BoundingBox.m_H, InputContentRect.h) + 2.0f;
			PreviewCursor.SetPosition(vec2(InputContentRect.x, PreviewY));
			PreviewCursor.m_FontSize = CommandPreviewFontSize;
			PreviewCursor.m_LineWidth = MessageMaxWidth;
			PreviewCursor.m_Flags = TEXTFLAG_RENDER;
			TextRender()->TextColor(0.72f, 0.88f, 1.0f, 0.78f);
			TextRender()->TextEx(&PreviewCursor, aCommandPreview);
			TextRender()->TextColor(TextRender()->DefaultTextColor());
			ExtendBounds(PreviewCursor.m_StartX, PreviewCursor.m_StartY, MessageMaxWidth, PreviewCursor.Height());
		}

		// 渲染翻译按钮：固定在输入行最左侧，「全体: 」等前缀从按钮右侧开始。
		const CUIRect TranslateButtonRect = {InputLayout.m_ButtonX, InputLayout.m_ButtonY, InputLayout.m_ButtonW, InputLayout.m_ButtonH};
		ExtendBounds(TranslateButtonRect.x, TranslateButtonRect.y, TranslateButtonRect.w, TranslateButtonRect.h);
		RenderInputButton(TranslateButtonRect, false);
		if(ShowEmojiButton)
			RenderInputButton(EmojiButtonRect, true);

		// 关闭按钮不画在聊天视口里：这个视口的映射与触摸坐标不一致，
		// 画出来的按钮点不到（实测）。改为由触控聊天按钮承担关闭职责。
		if(CanShowCompletionHuds)
		{
			const vec2 CaretPosition = m_Input.GetCaretPosition();
			RenderCommandHud(CaretPosition.x, CaretPosition.y - ui_token::chat::emoji_hud::ANCHOR_GAP, std::min(InputLineWidth, ChatRect.w - x), ScaledFontSize, ChatRect, HudEditorScope.m_Applied ? HudEditorScope.m_TargetRect : ChatRect);
		}
	}
	else
	{
		m_EmojiButtonRect = {};
		m_TranslateButton.m_RectValid = false;
		m_InputPrefixRect = {};
		m_InputModeRect = {};
		m_InputTargetRect = {};
		m_InputTextRect = {};
		HideCompletionHuds();
	}

#if defined(CONF_VIDEORECORDER)
	const bool VideoRendering = IVideo::Current() != nullptr;
#else
	const bool VideoRendering = false;
#endif
	const bool DemoPlayback = Client()->State() == IClient::STATE_DEMOPLAYBACK;
	const bool DisplayChat = qm_demo_display::Resolve(g_Config, DemoPlayback, VideoRendering).m_Chat;
	// 编辑器预览同样不能被“当前这一局隐藏聊天/录像不录聊天”挡掉，否则选框里没有占位。
	if(!HudEditorPreview && !ShouldRenderHistory(DisplayChat, InputActive, DemoPlayback, VideoRendering))
	{
		RenderCompletionHuds(ScaledFontSize);
		GameClient()->m_HudEditor.EndTransform(HudEditorScope);
		return;
	}

	// 历史底边始终给输入行留出一整行（没输入时这一格是空的），
	// 最后一条消息因此停在「全体」上方，不会贴到输入行或状态栏。
	y = QmChatHistoryBottom(y, ScaledFontSize);

	const float HeightLimit = ShowLargeArea ? CHAT_HEIGHT_MIN : CHAT_HEIGHT_FULL;
	const ColorRGBA ConfigBackgroundColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClChatBackgroundColor, true));
	const ColorRGBA BackgroundBaseColor = QmChatBubbleBackground(ConfigBackgroundColor, g_Config.m_ClChatOld != 0);
	const ColorRGBA DefaultTextColor = TextRender()->DefaultTextColor();
	const ColorRGBA DefaultTextOutlineColor = TextRender()->DefaultTextOutlineColor();
	const float RowHeight = FontSize() + (g_Config.m_ClChatOld ? 0.0f : MessagePaddingY());

	// 行间隔按配置像素换算到聊天虚拟坐标，0 保持默认行距。
	// ChatPixelSize 是一物理像素折成的聊天逻辑单位数，圆角表面也要用它：不传的话
	// DrawRoundedSurface 会按菜单屏幕的像素尺寸抗锯齿，聊天气泡边缘会糊一圈。
	float ExtraLineSpacing = 0.0f;
	float ChatPixelSize = 1.0f;
	{
		float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
		Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
		ChatPixelSize = (ScreenY1 - ScreenY0) / std::max(1, Graphics()->ScreenHeight());
		ExtraLineSpacing = (float)g_Config.m_QmChatLineSpacing * ChatPixelSize;
	}
	const float SplitGap = ChatSplitViewEnabled() ? std::max(0, g_Config.m_QmChatSplitGap) * ChatPixelSize : 0.0f;

	const float HistoryBottom = y;
	const vec2 CommandHudMousePos = GetChatMousePos();
	const bool InsideCommandHud = m_CommandHud.Contains(CommandHudMousePos.x, CommandHudMousePos.y) || m_EmojiHud.Contains(CommandHudMousePos.x, CommandHudMousePos.y);
	const bool CommandHudPressed = m_CommandHud.IsPressed() || m_EmojiHud.IsPressed();
	const float HistoryHeight = std::max(0.0f, HistoryBottom - HeightLimit);
	// 历史内容尺寸一到手就分成两把尺子：
	//   行数 → 滚轮推进、行号夹取、滑块进度（0 = 顶部/最旧）；
	//   总高度 → 滑块长度。消息会换行，"条数"并不等于"高度"，用条数算比例会把
	//   滑块虚长成几乎整条轨道（本次要修的就是这个观感）。
	const SQmChatHistoryExtent HistoryExtent = MeasureVisibleHistory(0, ShowLargeArea, ExtraLineSpacing, SplitGap, HistoryHeight);
	const int TotalVisibleLines = HistoryExtent.m_Lines;
	const float HistoryContentHeight = HistoryExtent.m_Height;
	// 可见容量按最旧一侧的实际行高量出：把末尾几条高消息算进来，
	// 才能保证滚动上限真正覆盖到最旧一条，而不是用默认行高少算一条。
	const int VisibleLineCapacity = std::max(1, HistoryExtent.m_FittingLines);
	const int MaxScroll = std::max(0, TotalVisibleLines - VisibleLineCapacity);
	// 聊天历史的滚动偏移单位是"行"：视口 = 可显示行数、内容 = 总行数，推进一律交给
	// 公共滚动实现（QmScroll 的 CQmScrollState）：滚轮走弹簧/平滑档，拖动直接跟手，
	// 松手后由同一条越界回弹把偏移收回合法范围。聊天不再自己按整数行瞬时跳。
	const SQmScrollMetrics HistoryScrollMetrics = QmChatHistoryScrollMetrics(TotalVisibleLines, VisibleLineCapacity);
	const float HistoryFallbackStepExtent = RowHeight + ExtraLineSpacing;
	const SQmScrollConfig HistoryScrollConfig = QmChatHistoryScrollConfig(HistoryFallbackStepExtent, VisibleLineCapacity);
	if(!InputActive)
	{
		m_HistoryScroll.Reset();
		m_HistoryWheelSteps = 0;
		m_BacklogCurLine = 0;
		m_HistoryScrollAppliedLine = 0;
	}
	else
	{
		if(m_HistoryWheelSteps != 0)
		{
			// Alt 三倍与列表同一个系数：公共滚动的倍率来自 QmScrollAltMultiplier，
			// 聊天此前直连 AddWheelImpulse，绕过了那一层，所以没有三倍。
			const bool AltPressed = Input()->KeyIsPressed(KEY_LALT) || Input()->KeyIsPressed(KEY_RALT);
			const int WheelSteps = AltPressed ? (int)std::lround((float)m_HistoryWheelSteps * QmScrollAltMultiplier()) : m_HistoryWheelSteps;
			QmChatHistoryWheel(m_HistoryScroll, WheelSteps, HistoryScrollMetrics, HistoryScrollConfig);
			m_HistoryWheelSteps = 0;
		}
		// 新消息到达时 AddLine 会把可见行 +1（视图锚定在同一批消息上）。这类外部
		// 改动要同步回推进器，否则下一帧会按旧偏移把视图弹回去。
		if(m_BacklogCurLine != m_HistoryScrollAppliedLine)
			QmChatHistoryDragToLine(m_HistoryScroll, m_BacklogCurLine, HistoryScrollMetrics, HistoryScrollConfig);
		m_HistoryScroll.Advance(DeltaSeconds, HistoryScrollMetrics, HistoryScrollConfig);
		const int NewBacklogLine = QmChatHistoryScrollLine(m_HistoryScroll.Offset(), HistoryScrollMetrics);
		// 滚动只改“从哪一行开始显示”，不改变字体、宽度或文本内容。
		// 保留每行的排版缓存，新进入视口的行由 OnPrepareLines 懒加载。
		if(NewBacklogLine != m_BacklogCurLine)
			m_BacklogCurLine = NewBacklogLine;
		m_HistoryScrollAppliedLine = m_BacklogCurLine;
	}

	// 行锚只解决“从哪条消息开始”，连续余量负责弹簧中间帧与越界回弹。
	// 用当前首条可见消息的真实高度换算，换行消息与统一行高混排时也不会在整数行跳一下。
	const float HistoryScrollStepExtent = [&]() {
		for(int i = 0, LinesToSkip = m_BacklogCurLine; i < MAX_LINES; ++i)
		{
			const CLine &Line = m_aLines[((m_CurrentLine - i) + MAX_LINES) % MAX_LINES];
			if(!Line.m_Initialized)
				break;
			if(SkipChatHistoryLine(Focus, Line.m_ClientId, Line.m_ForceVisible, Line.m_ServerMessageClass, LinesToSkip))
				continue;
			if(!ShowLargeArea && Line.m_Presentation.m_State == EPresentationState::COLLAPSED)
				continue;
			const float MeasuredHeight = Line.m_Layout.HeightFor(ShowLargeArea);
			const float LineFontSize = FontSizeForLine(Line.m_ClientId);
			const float FallbackHeight = LineFontSize + (g_Config.m_ClChatOld ? 0.0f : PaddingYForFontSize(LineFontSize));
			return (MeasuredHeight >= 0.0f ? MeasuredHeight : FallbackHeight) + ExtraLineSpacing;
		}
		return HistoryFallbackStepExtent;
	}();
	y += QmChatHistoryLayoutOffset(m_HistoryScroll.Offset(), m_BacklogCurLine, HistoryScrollStepExtent);
	const CUIRect HistoryClipRect = {ChatRect.x, HeightLimit, ChatRect.w, HistoryHeight};

	// 滚动条几何全部来自公共滚动容器（与列表滚动条同一算法）：聊天只报视口高度、
	// 内容总高度和当前进度。轨道按列表规则两端内缩，滑块按"视口/内容"算长度，
	// 不再有聊天自己的一档上限与反馈内缩；内容装得下就不出现。
	SQmChatScrollbarFrame ScrollbarFrame = QmResolveChatScrollbarFrame(ChatRect, HeightLimit, HistoryHeight, HistoryContentHeight, QmChatHistoryScrollbarValue(m_HistoryScroll.Offset(), HistoryScrollMetrics), ChatScrollbarOnRight);
	const bool ShowChatScrollbar = ChatScrollbarEnabled && InputActive && MaxScroll > 0 && ScrollbarFrame.m_Visible;
	bool ScrollbarHovered = false;
	if(ShowChatScrollbar)
	{
		const CUIRect &Rail = ScrollbarFrame.m_Rail;
		const CUIRect &Thumb = ScrollbarFrame.m_Thumb;
		const vec2 MousePos = PointerLocalPos();
		const bool InsideRail =
			MousePos.x >= Rail.x &&
			MousePos.x <= Rail.x + Rail.w &&
			MousePos.y >= Rail.y &&
			MousePos.y <= Rail.y + Rail.h;
		const bool InsideHandle =
			MousePos.x >= Thumb.x &&
			MousePos.x <= Thumb.x + Thumb.w &&
			MousePos.y >= Thumb.y &&
			MousePos.y <= Thumb.y + Thumb.h;

		ScrollbarHovered = InsideRail && !InsideCommandHud && !CommandHudPressed;
		if(PointerPressed() && ScrollbarHovered)
		{
			m_ScrollbarDragging = true;
			m_ScrollbarDragOffset = InsideHandle ? std::clamp(MousePos.y - Thumb.y, 0.0f, Thumb.h) : Thumb.h * 0.5f;
		}
		if(!PointerDown())
			m_ScrollbarDragging = false;
		// 按下/拖动登记给 CUi 的活动项：公共滑块绘制入口按活动项做按下反馈（放大 + 描边），
		// 松手立刻收回，不占用其它控件（与 ui_widget::ScrollContainer 同一套做法）。
		// 悬浮反馈不能只依赖 CUi 热项：游戏内 HUD 帧没有菜单的 CUi::Update() 去提交它，
		// 所以由 QmDrawChatScrollbar 用同一档参数补齐。
		if(!Ui()->RenderOnly())
		{
			if(m_ScrollbarDragging)
				Ui()->SetActiveItem(QmChatScrollbarId());
			else if(Ui()->CheckActiveItem(QmChatScrollbarId()))
				Ui()->SetActiveItem(nullptr);
		}
		if(m_ScrollbarDragging)
		{
			// 拖动跟手：把指针位置换算成进度后直接写进公共滚动状态（不经过弹簧），
			// 松手后由 Advance 的越界回弹收回合法范围。
			const float Progress = QmChatScrollbarProgressFromPointer(ScrollbarFrame, MousePos.y, m_ScrollbarDragOffset);
			const float NewOffset = (1.0f - Progress) * HistoryScrollMetrics.MaxOffset();
			QmChatHistoryDragToOffset(m_HistoryScroll, NewOffset, HistoryScrollMetrics, HistoryScrollConfig);
			const int NewBacklogCurLine = QmChatHistoryScrollLine(NewOffset, HistoryScrollMetrics);
			if(NewBacklogCurLine != m_BacklogCurLine)
				m_BacklogCurLine = NewBacklogCurLine;
			m_HistoryScrollAppliedLine = m_BacklogCurLine;
			// 滑块跟着新进度重画一次，走同一个几何入口。
			ScrollbarFrame = QmResolveChatScrollbarFrame(ChatRect, HeightLimit, HistoryHeight, HistoryContentHeight, QmChatHistoryScrollbarValue(m_HistoryScroll.Offset(), HistoryScrollMetrics), ChatScrollbarOnRight);
		}
	}
	else
	{
		m_ScrollbarDragging = false;
		if(!Ui()->RenderOnly() && Ui()->CheckActiveItem(QmChatScrollbarId()))
			Ui()->SetActiveItem(nullptr);
	}

	const vec2 MousePos = PointerLocalPos();
	const bool LanguageMenuOpen = m_LanguageMenuOpen || Ui()->IsPopupOpen(&m_LanguagePopupContext);
	const bool ChatLineMenuOpen = Ui()->IsPopupOpen(&m_ChatLinePopupContext);
	// 发送对象弹层打开时，聊天行不再响应点选/拖动，避免隔着弹层改光标或复制。
	m_TargetMenuOpen = Ui()->IsPopupOpen(&m_TargetPopupContext);
	const bool AnyChatPopupOpen = LanguageMenuOpen || ChatLineMenuOpen || m_TargetMenuOpen;
	const bool MouseDown = PointerDown();
	const bool InsideInputBlock = m_EmojiButtonRect.Inside(MousePos) ||
				      (InputBlockRectValid &&
					      MousePos.x >= InputBlockRect.x &&
					      MousePos.x <= InputBlockRect.x + InputBlockRect.w &&
					      MousePos.y >= InputBlockRect.y &&
					      MousePos.y <= InputBlockRect.y + InputBlockRect.h);
	const bool InsideTranslateButton =
		m_TranslateButton.m_RectValid &&
		MousePos.x >= m_TranslateButton.m_X &&
		MousePos.x <= m_TranslateButton.m_X + m_TranslateButton.m_W &&
		MousePos.y >= m_TranslateButton.m_Y &&
		MousePos.y <= m_TranslateButton.m_Y + m_TranslateButton.m_H;
	const bool InsideScrollbar =
		ShowChatScrollbar &&
		MousePos.x >= ScrollbarFrame.m_Rail.x &&
		MousePos.x <= ScrollbarFrame.m_Rail.x + ScrollbarFrame.m_Rail.w &&
		MousePos.y >= ScrollbarFrame.m_Rail.y &&
		MousePos.y <= ScrollbarFrame.m_Rail.y + ScrollbarFrame.m_Rail.h;
	// 触摸没有左右键：轻点翻译按钮打开设置，长按（CUi 合成的右键）切换自动翻译。
	if(!Input()->TouchFingerStates().empty() && InsideTranslateButton && !AnyChatPopupOpen)
	{
		if(PointerPressed())
			OpenLanguageMenu();
		else if(PointerSecondaryPressed())
			ToggleAutoTranslate();
	}
	const bool ChatCopyActive = m_Mode != MODE_NONE && !AnyChatPopupOpen && !InsideInputBlock && !InsideTranslateButton && !InsideScrollbar && !InsideCommandHud && !CommandHudPressed && !m_ScrollbarDragging;
	const bool CopyClickReleased = m_MouseIsPress && !MouseDown && IsCopyClickDrag(m_MousePress, MousePos);
	// 菜单打开时也允许右键：在其它消息行重新定位菜单，在空白处关闭菜单；
	// 菜单自身区域内的右键不处理，避免与菜单按钮交互冲突。
	const CUIRect *pChatLineMenuRect = ChatLineMenuOpen ? Ui()->GetPopupMenuRect(&m_ChatLinePopupContext) : nullptr;
	const bool InsideChatLineMenu = pChatLineMenuRect != nullptr && pChatLineMenuRect->Inside(GetUiMousePos());
	// 手机端：单指拖动历史区滚动聊天记录（复用 m_BacklogCurLine），
	// 点输入行（含「全体:」前缀）重新唤起被系统收起的软键盘。
	if(InputActive)
	{
		const bool HistoryDragStartAllowed =
			!AnyChatPopupOpen && !HudEditorPreview && !InsideInputBlock && !InsideTranslateButton &&
			!InsideScrollbar && !InsideCommandHud && !CommandHudPressed && !m_ScrollbarDragging;
		UpdateHistoryTouchScroll(ChatRect, HeightLimit, HistoryBottom, RowHeight + ExtraLineSpacing, TotalVisibleLines, VisibleLineCapacity, HistoryDragStartAllowed);
	}
	else
	{
		m_HistoryTouchDrag.m_Active = false;
	}

	const bool ChatLineMenuRequested = m_Mode != MODE_NONE && !AnyChatPopupOpen && !InsideInputBlock && !InsideTranslateButton && !InsideScrollbar && !InsideCommandHud && !m_ScrollbarDragging && !InsideChatLineMenu && PointerSecondaryPressed();

	// 菜单打开时，左键按下非菜单区域立即关闭菜单。
	if(ChatLineMenuOpen && !InsideChatLineMenu && PointerPressed())
		CloseChatLineMenu();
	if(ChatCopyActive)
	{
		if(!m_MouseIsPress && MouseDown)
		{
			m_MouseIsPress = true;
			m_MousePress = MousePos;
			m_MouseRelease = MousePos;
		}
		else if(m_MouseIsPress && MouseDown)
		{
			m_MouseRelease = MousePos;
		}
		else if(m_MouseIsPress)
		{
			m_MouseIsPress = false;
			m_MouseRelease = MousePos;
		}
	}
	else if(!MouseDown)
	{
		m_MouseIsPress = false;
	}

	const bool EmojiLayoutChanged = OnPrepareLines(y, ShowLargeArea);
	const SQmChatInputPixelClip HistoryPixelClip = QmChatInputPixelClip(HistoryClipRect,
		m_ChatInputMapRect, Graphics()->ScreenWidth(), Graphics()->ScreenHeight());
	Graphics()->ClipEnable(HistoryPixelClip.m_X, HistoryPixelClip.m_Y, HistoryPixelClip.m_W, HistoryPixelClip.m_H);

	bool RenderedAnyLines = false;
	bool HasVisibleSponsorMessage = false;
	const CLine *pClickedLine = nullptr;
	const CLine *pMenuLine = nullptr;

	int aVisibleIndices[MAX_LINES];
	const int VisibleCount = CollectVisibleHistoryLineIndices(ShowLargeArea, m_BacklogCurLine, Focus, aVisibleIndices);
	const bool SplitView = ChatSplitViewEnabled();
	const int GroupPasses = SplitView ? 2 : 1;
	float PreviousGroupTop = y;
	bool PlayerGroupHadLines = false;
	for(int GroupPass = 0; GroupPass < GroupPasses; ++GroupPass)
	{
		const bool ServerGroup = SplitView && GroupPass == 1;
		const bool PlayerGroup = SplitView && GroupPass == 0;
		float GroupY = GroupPass == 0 || !PlayerGroupHadLines ? y : PreviousGroupTop - SplitGap;
		float GroupTop = GroupY;
		bool GroupHasVisibleLine = false;
		for(int VisibleIndex = 0; VisibleIndex < VisibleCount; ++VisibleIndex)
		{
			const int LineIndex = aVisibleIndices[VisibleIndex];
			CLine &Line = m_aLines[LineIndex];
			// HUD 编辑器只画固定预览内容，不把这一局的实时聊天快照搬进来。
			if(HudEditorPreview)
				continue;
			if((ServerGroup && !IsServerInfoChatLine(Line.m_ClientId)) || (PlayerGroup && IsServerInfoChatLine(Line.m_ClientId)))
				continue;

			const float LineFontSize = FontSizeForLine(Line.m_ClientId);
			const float LineTeeSize = TeeSizeForFontSize(LineFontSize);
			const float LinePaddingX = g_Config.m_ClChatOld ? 0.0f : PaddingXForFontSize(LineFontSize);
			const float LinePaddingY = g_Config.m_ClChatOld ? 0.0f : PaddingYForFontSize(LineFontSize);
			const float LineRowHeight = LineFontSize + LinePaddingY;
			const float MeasuredHeight = Line.m_Layout.HeightFor(ShowLargeArea);
			const bool LineHeightValid = MeasuredHeight >= 0.0f;
			const float LineHeight = LineHeightValid ? MeasuredHeight : LineRowHeight;
			const float LayoutVisibility = ClampPresentationProgress(Line.m_Presentation.m_LayoutVisibility);
			const float LayoutBottom = GroupY;
			GroupY = AdvanceChatLineStack(GroupY, LineHeight, ExtraLineSpacing, LayoutVisibility);
			if(!QmScrollLineVisibleInViewportTop(GroupY, LayoutBottom, HeightLimit))
				break;
			GroupHasVisibleLine = true;
			GroupTop = GroupY;
			Line.m_Presentation.m_TargetY = LayoutBottom - (LineHeight + ExtraLineSpacing);

			// Don't abort the full render pass on a single malformed line.
			if(!LineHeightValid)
			{
				continue;
			}

			if(!Line.m_Presentation.m_RenderYInitialized || HudEditorPreview || !ExtraAnimations || EmojiLayoutChanged)
			{
				Line.m_Presentation.m_RenderY = Line.m_Presentation.m_TargetY;
				Line.m_Presentation.m_RenderYInitialized = true;
			}
			else
				Line.m_Presentation.m_RenderY = SmoothPresentationY(Line.m_Presentation.m_RenderY, Line.m_Presentation.m_TargetY, DeltaSeconds);

			const float RenderY = Line.m_Presentation.m_RenderY + Line.m_Presentation.m_RenderOffsetY;
			// 硬性下边界：滚动弹簧过冲时行会被推过历史区底边，
			// 文本容器不受裁剪约束就会压到输入行/状态栏上。超出就整行不画，
			// 最后一条消息因此始终停在“全体”上方，和 HUD 编辑器预览一致。
			if(RenderY + LineHeight + ExtraLineSpacing > HistoryBottom + 0.5f)
				continue;
			const float AnimAlpha = ClampPresentationProgress(Line.m_Presentation.m_RenderAlpha);
			const float AnimOffsetX = Line.m_Presentation.m_RenderOffsetX;
			const float AnimOffsetY = (RenderY + LinePaddingY / 2.0f) - Line.m_TextYOffset;

			if(AnimAlpha <= 0.001f)
				continue;

			// Fully transparent lines must not receive mouse interaction.
			if(AnimAlpha <= 0.001f)
				continue;

			const float RenderScale = std::max(0.0f, Line.m_Presentation.m_RenderScale);
			const float RenderedContentWidth = Line.m_ContentWidth * RenderScale;
			ChatContentRight = std::max(ChatContentRight, x + AnimOffsetX + RenderedContentWidth);
			const CUIRect RenderedTextRect = {x + AnimOffsetX, RenderY, RenderedContentWidth, LineHeight * RenderScale};
			const bool MouseInsideLine = HistoryClipRect.Inside(MousePos) && IsChatLineHit(RenderedTextRect, MousePos);
			if(CopyClickReleased && MouseInsideLine)
			{
				pClickedLine = &Line;
			}

			if(ChatLineMenuRequested && MouseInsideLine)
			{
				pMenuLine = &Line;
			}
			const bool IsPopupTarget =
				(ChatLineMenuOpen && m_ChatLinePopupContext.m_LineIndex == LineIndex &&
					m_ChatLinePopupContext.m_ClientId == Line.m_ClientId &&
					m_ChatLinePopupContext.m_TeamNumber == Line.m_TeamNumber &&
					str_comp(m_ChatLinePopupContext.m_aText, Line.m_aText) == 0) ||
				(ChatLineMenuRequested && pMenuLine == &Line);

			// 消息气泡底色：与背景模糊用同一个矩形、同一档圆角，一起走公共圆角表面链
			// （曲线档位、圆角强度、SDF 与几何兜底都在里面，和卡片/面板同一条路）。
			if(!g_Config.m_ClChatOld && Line.m_BackgroundRounding > 0.0f && Line.m_BackgroundRect.w > 0.0f)
			{
				const float QuadScale = RenderScale;
				const float QuadY = Line.m_TextYOffset - LinePaddingY / 2.0f;
				const float QuadOffsetX = AnimOffsetX + x * (1.0f - QuadScale);
				const float QuadOffsetY = AnimOffsetY + QuadY * (1.0f - QuadScale);
				const auto &Rect = Line.m_BackgroundRect;
				const CUIRect BubbleRect{Rect.x * QuadScale + QuadOffsetX, Rect.y * QuadScale + QuadOffsetY, Rect.w * QuadScale, Rect.h * QuadScale};
				if(BackgroundBaseColor.a > 0.0f && BubbleRect.w > 0.0f && BubbleRect.h > 0.0f)
				{
					const float BubbleRounding = Line.m_BackgroundRounding * QuadScale;
					const ColorRGBA BubbleColor = BackgroundBaseColor.WithMultipliedAlpha(AnimAlpha);
					// 行距 0 时相邻气泡的矩形数学上贴合，但亚像素边界上两个独立 SDF/模糊掩码各自抗锯齿
					// 会留下一条浅缝：模糊掩码多铺 1 物理像素让两片不透明掩码重叠，填充再按透明度做
					// 极小重叠补偿覆盖率衰减。绘制顺序是新消息在下先画、旧消息在上后画，因此只能向上延伸，
					// 免得后画的上一行把模糊背景盖回下一行已画好的填充上。
					const bool SeamlessStack = ExtraLineSpacing <= 0.0f;
					CUIRect BlurRect = BubbleRect;
					CUIRect FillRect = BubbleRect;
					if(SeamlessStack)
					{
						BlurRect.y -= ChatPixelSize;
						BlurRect.h += ChatPixelSize;
						const float FillOverlap = ChatPixelSize * std::clamp(BubbleColor.a, 0.0f, 1.0f) * 0.5f;
						FillRect.y -= FillOverlap;
						FillRect.h += FillOverlap;
					}
					Ui()->RenderGaussianBlur(BlurRect, AnimAlpha, IGraphics::CORNER_ALL, BubbleRounding, false);
					SRoundedSurfaceParams BubbleParams;
					BubbleParams.m_Radius = BubbleRounding;
					BubbleParams.m_PixelSize = ChatPixelSize;
					// 聊天气泡逐行紧贴且随滚动/入场连续移动，像素对齐会让相邻气泡各自取整出 1px 缝。
					BubbleParams.m_AlignToPixel = false;
					DrawRoundedSurface(Ui(), FillRect, BubbleColor, ui_token::color::COLOR_TRANSPARENT, BubbleParams);
				}
			}
			if(IsPopupTarget && RenderedTextRect.w > 0.0f && RenderedTextRect.h > 0.0f)
			{
				Graphics()->TextureClear();
				const ColorRGBA SelectionColor = ColorRGBA(0.20f, 0.55f, 0.88f, 0.35f * AnimAlpha);
				// 选区与气泡取同一档半径：选区就压在气泡上，两档半径会露出月牙。
				const float Rounding = g_Config.m_ClChatOld ? 0.0f : Line.m_BackgroundRounding;
				SRoundedSurfaceParams SelectionSurface;
				SelectionSurface.m_Radius = Rounding;
				SelectionSurface.m_Corners = IGraphics::CORNER_ALL;
				SelectionSurface.m_PixelSize = ChatPixelSize;
				DrawRoundedSurface(Ui(), CUIRect{RenderedTextRect.x, RenderedTextRect.y, RenderedTextRect.w, RenderedTextRect.h}, SelectionColor, ui_token::color::COLOR_TRANSPARENT, SelectionSurface);
			}

			const bool RenderChatEmoji = Line.m_ChatEmojiRect.w > 0.0f && GameClient()->m_QmChatEmoji.CanRender(Line.m_EmojiMessage.m_Single);
			const bool HasInlineEmojis = !Line.m_vInlineEmojis.empty();
			if(Line.m_ClientId == SERVER_MSG && !RenderChatEmoji && !HasInlineEmojis && !Line.m_TextContainerIndex.Valid() && QmMacosGraphicsDiagnosticsEnabled() && !Line.m_DiagnosticInvalidTextLogged)
			{
				char aPayload[192];
				str_format(aPayload, sizeof(aPayload), "event=server_message_render_skip reason=invalid_text_container class=%d text_container=%d", static_cast<int>(Line.m_ServerMessageClass), Line.m_TextContainerIndex.m_Index);
				QmMacosGraphicsDiagnosticsLogPayload("perf/autodiag_chat", aPayload, Client());
				Line.m_DiagnosticInvalidTextLogged = true;
			}
			if(Line.m_TextContainerIndex.Valid() || RenderChatEmoji || HasInlineEmojis)
			{
				RenderedAnyLines = true;
				// 横向入场动画不改变 HUD 锚点，避免贴边时边界反馈推动整个聊天区域。
				ExtendBounds(x, RenderY, ChatRect.w - x, LineHeight);
				if(Line.m_vMergedAuthors.size() <= 1 && !g_Config.m_ClChatOld && Line.m_pManagedTeeRenderInfo != nullptr)
				{
					CTeeRenderInfo &TeeRenderInfo = Line.m_pManagedTeeRenderInfo->TeeRenderInfo();
					TeeRenderInfo.m_Size = LineTeeSize * Line.m_Presentation.m_RenderScale;

					float OffsetTeeY = LineTeeSize / 2.0f;
					float FullHeightMinusTee = LineRowHeight - LineTeeSize;

					const vec2 TeeCenter(x + AnimOffsetX + (LinePaddingX + LineTeeSize) / 2.0f, RenderY + Line.m_QmTitleBobPadding + OffsetTeeY + FullHeightMinusTee / 2.0f);
					RenderTools()->RenderIdleTeeAtCenter(&TeeRenderInfo, TeeCenter, EMOTE_NORMAL, vec2(1, 0.1f), AnimAlpha);
				}

				if(RenderChatEmoji)
				{
					GameClient()->m_QmChatEmoji.Render(
						Line.m_EmojiMessage.m_Single,
						Line.m_ChatEmojiRect.x + AnimOffsetX,
						Line.m_ChatEmojiRect.y + AnimOffsetY,
						Line.m_ChatEmojiRect.w,
						Line.m_ChatEmojiRect.h,
						AnimAlpha);
				}
				for(const auto &Emoji : Line.m_vInlineEmojis)
					GameClient()->m_QmChatEmoji.Render(Emoji.m_Emoji, Emoji.m_Rect.x + AnimOffsetX, Emoji.m_Rect.y + AnimOffsetY, Emoji.m_Rect.w, Emoji.m_Rect.h, AnimAlpha);

				const float TitleAlpha = AnimAlpha * DefaultTextColor.a;
				if(!Line.m_vTitleBadges.empty() && TitleAlpha > 0.0f)
				{
					const double Time = GameClient()->m_QmClient.TitleAnimationTime();
					for(auto &Badge : Line.m_vTitleBadges)
					{
						if(Badge.m_Appearance.m_Opacity <= 0)
							continue;
						Badge.UpdateText(*TextRender(), Badge.m_DisplayText.c_str(), g_Config.m_QmTitleTextWave != 0, Time);
						GameClient()->m_QmClient.TitleBadge().Render(Graphics(), TextRender(), Badge, TitleAlpha, {AnimOffsetX, AnimOffsetY}, Time, Time);
					}
				}

				for(const CUIRect &Rect : Line.m_vDeveloperBadgeRects)
					GameClient()->m_QmClient.DeveloperBadge().Render(Graphics(),
						{Rect.x + AnimOffsetX, Rect.y + AnimOffsetY, Rect.w, Rect.h}, AnimAlpha * DefaultTextColor.a, GameClient()->m_QmClient.TitleAnimationTime());

				if(Line.m_BodyTextContainerIndex.Valid())
				{
					const bool LatestVisibleSponsor = !HasVisibleSponsorMessage;
					if(Line.m_RenderSponsorChatStyle != EQmSponsorChatStyle::NONE)
						HasVisibleSponsorMessage = true;
					const double AgeSeconds = static_cast<double>(Now - Line.m_Time) / time_freq();
					SQmSponsorChatSweep SweepState;
					if(!HudEditorPreview && Line.m_RenderSponsorChatStyle == EQmSponsorChatStyle::PLATINUM)
						SweepState = QmSponsorChatSweepState(AgeSeconds, TextRender()->GetTextContainerRenderedLineCount(Line.m_BodyTextContainerIndex), LatestVisibleSponsor);
					QmRenderSponsorChatText(Graphics(), TextRender(), Line.m_BodyTextContainerIndex,
						Line.m_RenderSponsorChatStyle, AnimAlpha, AnimOffsetX, AnimOffsetY, LineFontSize, SweepState, HudEditorPreview ? 0.0 : AgeSeconds);
				}

				if(Line.m_TextContainerIndex.Valid())
				{
					const ColorRGBA TextColor = DefaultTextColor.WithMultipliedAlpha(AnimAlpha);
					const ColorRGBA TextOutlineColor = DefaultTextOutlineColor.WithMultipliedAlpha(AnimAlpha);
					TextRender()->RenderTextContainer(Line.m_TextContainerIndex, TextColor, TextOutlineColor, AnimOffsetX, AnimOffsetY);
				}
			}
		}
		if(GroupPass == 0)
		{
			PreviousGroupTop = GroupTop;
			PlayerGroupHadLines = GroupHasVisibleLine;
		}
	}

	if(CopyClickReleased && pClickedLine != nullptr && pClickedLine->m_aText[0] != '\0')
	{
		Input()->SetClipboardText(pClickedLine->m_aText);
	}
	if(ChatLineMenuRequested)
	{
		if(pMenuLine != nullptr && pMenuLine->m_aText[0] != '\0')
			OpenChatLineMenu(*pMenuLine, GetUiMousePos());
		else if(ChatLineMenuOpen)
			CloseChatLineMenu();
	}

	if(ShowChatScrollbar)
	{
		QmDrawChatScrollbar(Ui(), ScrollbarFrame.m_Rail, ScrollbarFrame.m_Thumb, true, ScrollbarHovered, m_ScrollbarDragging);
		ExtendBounds(ScrollbarFrame.m_Rail.x, ScrollbarFrame.m_Rail.y, ScrollbarFrame.m_Rail.w, ScrollbarFrame.m_Rail.h);
	}

	if(HudEditorPreview && !RenderedAnyLines)
	{
		struct SPreviewLine
		{
			const char *m_pPrefix;
			const char *m_pMessage;
			ColorRGBA m_TextColor;
		};

		static const SPreviewLine s_aPreviewLines[] = {
			{"Server", "Welcome to QmClient", ColorRGBA(0.72f, 0.82f, 1.0f, 0.92f)},
			{"Friend", "yo", ColorRGBA(1.0f, 0.92f, 0.72f, 0.92f)},
			{"Teammate", "ready?", ColorRGBA(0.72f, 1.0f, 0.72f, 0.92f)},
			{"Friend", "one sec", ColorRGBA(1.0f, 0.92f, 0.72f, 0.92f)},
			{"Server", "Vote passed: /restart", ColorRGBA(0.72f, 0.82f, 1.0f, 0.92f)},
			{"Teammate", "go", ColorRGBA(0.72f, 1.0f, 0.72f, 0.92f)},
			{"Friend", "gl hf", ColorRGBA(1.0f, 0.92f, 0.72f, 0.92f)},
			{"Server", "Map changed to QmClient", ColorRGBA(0.72f, 0.82f, 1.0f, 0.92f)},
			{"Teammate", "left side is clear", ColorRGBA(0.72f, 1.0f, 0.72f, 0.92f)},
			{"Friend", "nice", ColorRGBA(1.0f, 0.92f, 0.72f, 0.92f)},
			{"Spammer", "Hey, I'm spamming here!", ColorRGBA(1.0f, 0.72f, 0.72f, 0.92f)},
			{"Server", "DYL finished in 01:23.456", ColorRGBA(0.72f, 0.82f, 1.0f, 0.92f)},
			{"Friend", "gg", ColorRGBA(1.0f, 0.92f, 0.72f, 0.92f)},
			{"Teammate", "that was close", ColorRGBA(0.72f, 1.0f, 0.72f, 0.92f)},
			{"Friend", "again?", ColorRGBA(1.0f, 0.92f, 0.72f, 0.92f)},
			{"Server", "Vote started: /map Kobra 2", ColorRGBA(0.72f, 0.82f, 1.0f, 0.92f)},
			{"Teammate", "f3", ColorRGBA(0.72f, 1.0f, 0.72f, 0.92f)},
			{"Friend", "wait for me", ColorRGBA(1.0f, 0.92f, 0.72f, 0.92f)},
			{"Server", "DYL entered and joined the game", ColorRGBA(0.72f, 0.82f, 1.0f, 0.92f)},
			{"Teammate", "welcome", ColorRGBA(0.72f, 1.0f, 0.72f, 0.92f)},
			{"Friend", "hi DYL", ColorRGBA(1.0f, 0.92f, 0.72f, 0.92f)},
			{"Server", "This line is long on purpose so the preview shows a message that wraps at the full chat width", ColorRGBA(0.72f, 0.82f, 1.0f, 0.92f)},
			{"Friend", "lol", ColorRGBA(1.0f, 0.92f, 0.72f, 0.92f)},
			{"Teammate", "ok", ColorRGBA(0.72f, 1.0f, 0.72f, 0.92f)},
			{"Server", "Vote passed: /map Kobra 2", ColorRGBA(0.72f, 0.82f, 1.0f, 0.92f)},
			{"Friend", "loading...", ColorRGBA(1.0f, 0.92f, 0.72f, 0.92f)},
			{"Teammate", "take the top route", ColorRGBA(0.72f, 1.0f, 0.72f, 0.92f)},
			{"Server", "Map changed to Kobra 2", ColorRGBA(0.72f, 0.82f, 1.0f, 0.92f)},
			{"Friend", "go go go", ColorRGBA(1.0f, 0.92f, 0.72f, 0.92f)},
			{"Teammate", "nice one", ColorRGBA(0.72f, 1.0f, 0.72f, 0.92f)},
			{"Server", "DYL finished in 00:58.120", ColorRGBA(0.72f, 0.82f, 1.0f, 0.92f)},
			{"Friend", "new pb?", ColorRGBA(1.0f, 0.92f, 0.72f, 0.92f)},
			{"Teammate", "almost", ColorRGBA(0.72f, 1.0f, 0.72f, 0.92f)},
			{"Server", "Vote passed: /restart", ColorRGBA(0.72f, 0.82f, 1.0f, 0.92f)},
		};

		// 从历史和输入行的交界处往上铺，填满展开后的聊天区，
		// 底边位置与真正聊天时最后一条消息一致；内容仍是固定样例，不取实时快照。
		// 与真实历史同一条底边：给输入行留一整行，预览最后一条消息停在「全体」上方。
		const float PreviewBottom = QmChatHistoryBottom(300.0f - (20.0f * FontSize() / 6.0f + (g_Config.m_QmStatusBar ? g_Config.m_QmStatusBarHeight : 0.0f)), ScaledFontSize);
		const bool SplitPreview = ChatSplitViewEnabled();
		const int PreviewPasses = SplitPreview ? 2 : 1;
		float PreviewPreviousTop = PreviewBottom;
		bool PreviewPlayerHadLines = false;
		// 与真实分栏同一条底边推进顺序：先画下方玩家消息，再把服务器信息放到上方。
		for(int PreviewPass = 0; PreviewPass < PreviewPasses; ++PreviewPass)
		{
			const bool ServerGroup = SplitPreview && PreviewPass == 1;
			const bool PlayerGroup = SplitPreview && PreviewPass == 0;
			const float GroupFontSize = SplitPreview ?
							    SplitFontSize(ServerGroup ? g_Config.m_QmChatSplitServerFontSize : g_Config.m_QmChatSplitPlayerFontSize) :
							    FontSize();
			const float GroupTeeSize = TeeSizeForFontSize(GroupFontSize);
			const float GroupPaddingX = g_Config.m_ClChatOld ? 0.0f : PaddingXForFontSize(GroupFontSize);
			const float GroupPaddingY = g_Config.m_ClChatOld ? 0.0f : PaddingYForFontSize(GroupFontSize);
			const float GroupRowHeight = GroupFontSize + GroupPaddingY;
			// 正文可用宽度与真实消息同一条换算，长句在这里也必须换行，
			// 不能画成一条冲出聊天气泡和蓝框的长线。
			const float PreviewTextMaxWidth = std::max(1.0f, ChatRect.w - x - GroupPaddingX * 2.0f - (g_Config.m_ClChatOld ? 0.0f : GroupTeeSize + 2.0f));
			float PreviewCursorY = PreviewPass == 0 || !PreviewPlayerHadLines ? PreviewBottom : PreviewPreviousTop - SplitGap;
			const float PreviewGroupStart = PreviewCursorY;
			bool PreviewGroupHasLines = false;
			for(int PreviewIndex = 0; PreviewIndex < (int)std::size(s_aPreviewLines) && PreviewCursorY > CHAT_HEIGHT_MIN; ++PreviewIndex)
			{
				// 数组按时间正序排列，底部（最新）从最后一条往前取，预览读起来才像一段真实聊天，
				// 而不是从第一句开始循环。
				const SPreviewLine &Line = s_aPreviewLines[(int)std::size(s_aPreviewLines) - 1 - PreviewIndex % (int)std::size(s_aPreviewLines)];
				const bool ServerLine = str_comp(Line.m_pPrefix, "Server") == 0;
				if(SplitPreview && ((ServerGroup && !ServerLine) || (PlayerGroup && ServerLine)))
					continue;
				char aPreviewText[256];
				str_format(aPreviewText, sizeof(aPreviewText), "%s: %s", Line.m_pPrefix, Line.m_pMessage);
				const STextBoundingBox TextBox = TextRender()->TextBoundingBox(GroupFontSize, aPreviewText, -1, PreviewTextMaxWidth);
				const float LineHeight = std::max(GroupRowHeight, TextBox.m_H + GroupPaddingY);
				const float PreviewY = PreviewCursorY - LineHeight;
				if(PreviewY < CHAT_HEIGHT_MIN)
					break;
				const float PreviewWidth = std::min(ChatRect.w - x, TextBox.m_W + GroupPaddingX * 1.5f + (g_Config.m_ClChatOld ? 0.0f : GroupTeeSize + 2.0f));
				ChatContentRight = std::max(ChatContentRight, x + PreviewWidth);

				if(!g_Config.m_ClChatOld)
				{
					// 气泡按实际行高取单行/多行半径，和实机的换行消息一致。
					const float PreviewRounding = ui_token::chat::BubbleRadius(ui_token::chat::BubbleIsSingleLine(LineHeight, GroupRowHeight), LineHeight, GroupRowHeight);
					if(BackgroundBaseColor.a > 0.0f)
						Ui()->RenderGaussianBlur({x, PreviewY, PreviewWidth, LineHeight}, 1.0f, IGraphics::CORNER_ALL, PreviewRounding, false);
					SRoundedSurfaceParams PreviewSurface;
					PreviewSurface.m_Radius = PreviewRounding;
					PreviewSurface.m_Corners = IGraphics::CORNER_ALL;
					PreviewSurface.m_PixelSize = ChatPixelSize;
					PreviewSurface.m_AlignToPixel = false;
					DrawRoundedSurface(Ui(), CUIRect{x, PreviewY, PreviewWidth, LineHeight}, BackgroundBaseColor, ui_token::color::COLOR_TRANSPARENT, PreviewSurface);
				}

				TextRender()->TextColor(Line.m_TextColor);
				TextRender()->Text(x + GroupPaddingX, PreviewY + GroupPaddingY * 0.5f, GroupFontSize, aPreviewText, PreviewTextMaxWidth);
				TextRender()->TextColor(TextRender()->DefaultTextColor());
				ExtendBounds(x, PreviewY, PreviewWidth, LineHeight);
				PreviewCursorY = PreviewY - ExtraLineSpacing;
				PreviewGroupHasLines = true;
			}
			if(PreviewPass == 0)
			{
				PreviewPreviousTop = PreviewGroupHasLines ? PreviewCursorY : PreviewGroupStart;
				PreviewPlayerHadLines = PreviewGroupHasLines;
			}
		}

		// 实机只有在输入框打开、历史超过视口时才画滚动条；编辑器要预览的就是那个状态，
		// 所以给一份固定几何（内容高度按视口两倍，停在最新一条），左右跟随配置。
		const float PreviewHistoryHeight = std::max(0.0f, PreviewBottom - CHAT_HEIGHT_MIN);
		const SQmChatScrollbarFrame PreviewScrollbar = QmResolveChatScrollbarFrame(ChatRect, CHAT_HEIGHT_MIN, PreviewHistoryHeight, PreviewHistoryHeight * 2.0f, 1.0f, ChatScrollbarOnRight);
		if(ChatScrollbarEnabled && PreviewScrollbar.m_Visible)
			QmDrawChatScrollbar(Ui(), PreviewScrollbar.m_Rail, PreviewScrollbar.m_Thumb, false);
	}
	Graphics()->ClipDisable();

	// 编辑器选框与实机共用同一块占位：上沿是展开时的裁剪线
	// （CHAT_HEIGHT_MIN 在这里是屏幕坐标，不是高度），下沿停在状态栏上边，
	// 右沿贴着这一帧最宽的一条消息，蓝框不再比内容宽出一大截。
	ChatElementRect.w = std::clamp(ChatContentRight - ChatRect.x, 1.0f, ChatRect.w);
	GameClient()->m_HudEditor.UpdateVisibleRect(EHudEditorElement::Chat, ChatElementRect);

	// 与输入法候选栏相同，浮层覆盖聊天记录，不参与记录布局。
	RenderCompletionHuds(ScaledFontSize);
	GameClient()->m_HudEditor.EndTransform(HudEditorScope);

	// 渲染聊天相关弹窗（翻译设置、聊天行菜单、发送对象）。
	if(m_Mode != MODE_NONE && (Ui()->IsPopupOpen(&m_LanguagePopupContext) || Ui()->IsPopupOpen(&m_ChatLinePopupContext) || Ui()->IsPopupOpen(&m_TargetPopupContext)))
	{
		Ui()->StartCheck();
		Ui()->Update();
		Ui()->MapScreen();
		const CUiScopedGaussianBlur PopupBlurScope(Ui());
		Ui()->RenderPopupMenus();
		Ui()->FinishCheck();
		Ui()->ClearHotkeys();
		m_LanguageMenuOpen = Ui()->IsPopupOpen(&m_LanguagePopupContext);
		m_TargetMenuOpen = Ui()->IsPopupOpen(&m_TargetPopupContext);
		Graphics()->MapScreen(0.0f, 0.0f, Width, Height);
	}
	else
	{
		m_LanguageMenuOpen = false;
		m_TargetMenuOpen = false;
	}

	// 渲染鼠标光标（当聊天框激活时）；手机触控不需要可见光标。
	if(m_Mode != MODE_NONE && !QmUiMobilePlatform())
	{
		const vec2 UiMousePos = Ui()->UpdatedMousePos() * vec2(Ui()->Screen()->w, Ui()->Screen()->h) / vec2(Graphics()->WindowWidth(), Graphics()->WindowHeight());
		const vec2 UiToChatScale(Width / Ui()->Screen()->w, Height / Ui()->Screen()->h);
		RenderTools()->RenderCursor(UiMousePos * UiToChatScale, 12.0f);
	}
}

void CChat::EnsureCoherentFontSize() const
{
	// Adjust font size based on width
	if(g_Config.m_ClChatWidth / (float)g_Config.m_ClChatFontSize >= CHAT_FONTSIZE_WIDTH_RATIO)
		return;

	// We want to keep a ration between font size and font width so that we don't have a weird rendering
	g_Config.m_ClChatFontSize = g_Config.m_ClChatWidth / CHAT_FONTSIZE_WIDTH_RATIO;
}

void CChat::EnsureCoherentWidth() const
{
	// Adjust width based on font size
	if(g_Config.m_ClChatWidth / (float)g_Config.m_ClChatFontSize >= CHAT_FONTSIZE_WIDTH_RATIO)
		return;

	// We want to keep a ration between font size and font width so that we don't have a weird rendering
	g_Config.m_ClChatWidth = CHAT_FONTSIZE_WIDTH_RATIO * g_Config.m_ClChatFontSize;
}

// ----- send functions -----

static bool ShouldSyncDummyCommandToOther(const char *pLine)
{
	return g_Config.m_ClDummyCopyMoves && CChat::ShouldSyncDummyCommand(pLine);
}

bool CChat::SendAutomaticChat(int Connection, const char *pLine)
{
	int PendingCount = static_cast<int>(m_PendingChatMessages.Size());
	if(Client()->State() != IClient::STATE_ONLINE ||
		CPendingChatMessages::Reserve(m_LastChatSend, time(), time_freq(), PendingCount) != CPendingChatMessages::EAdmission::SENT)
		return false;
	return SendChatOnConn(Connection, 0, pLine, false, false);
}

bool CChat::SendChat(int Team, const char *pLine, const char *pLocalOriginal, int Connection, const char *pUsageLine)
{
	if(pLine && GameClient()->m_QmLocalSaves.TryHandleLocalSaveReply(pLine))
		return true;

	// don't send empty messages
	if(pLine == nullptr || *str_utf8_skip_whitespaces(pLine) == '\0')
		return false;
	if(GameClient()->m_FastPractice.ConsumePracticeChatCommand(Team, pLine))
		return true;

	if(!SendChatOnConn(Connection >= 0 ? Connection : g_Config.m_ClDummy, Team, pLine, false, true, pLocalOriginal))
		return false;

	// 当前连接成功后再同步另一连接，避免重试时重复执行已同步的命令。
	if(pUsageLine && m_CommandUsage.Record(pUsageLine) && !m_CommandUsage.Save(*Storage()))
		dbg_msg("chat", "Failed to save chat command usage");
	if(Connection < 0 && Client()->DummyConnected() && ShouldSyncDummyCommandToOther(pLine))
		SendChatOnConn(!g_Config.m_ClDummy, Team, pLine);
	return true;
}

bool CChat::SendChatOnConn(int Conn, int Team, const char *pLine, bool AllowWhitespaceOnly, bool HandleLocalSaveForLoadCommand, const char *pLocalOriginal)
{
	if(HandleLocalSaveForLoadCommand && pLine && GameClient()->m_QmLocalSaves.TryHandleLocalSaveReply(pLine))
		return true;

	if(pLine == nullptr || pLine[0] == '\0')
		return false;

	// don't send empty messages
	if(!AllowWhitespaceOnly && *str_utf8_skip_whitespaces(pLine) == '\0')
		return false;

	if(Conn < IClient::CONN_MAIN || Conn > IClient::CONN_DUMMY || (Conn == IClient::CONN_DUMMY && !Client()->DummyConnected()))
		return false;

	int SendResult;

	if(GameClient()->Client()->IsSixup())
	{
		protocol7::CNetMsg_Cl_Say Msg7;
		Msg7.m_Mode = Team == 1 ? protocol7::CHAT_TEAM : protocol7::CHAT_ALL;
		Msg7.m_Target = -1;
		Msg7.m_pMessage = pLine;
		SendResult = Client()->SendPackMsg(Conn, &Msg7, MSGFLAG_VITAL, true);
	}
	else
	{
		// send chat message
		CNetMsg_Cl_Say Msg;
		Msg.m_Team = Team;
		Msg.m_pMessage = pLine;
		SendResult = Client()->SendPackMsg(Conn, &Msg, MSGFLAG_VITAL);
	}

	if(SendResult != 0)
		return false;

	m_LastChatSend = time();
	if(HandleLocalSaveForLoadCommand)
		GameClient()->m_QmLocalSaves.TrackLocalSaveLoadCommand(Conn, pLine);
	if(pLine[0] != '/')
		m_OutgoingAnnotations.Record(Conn, GameClient()->m_aLocalIds[Conn], Team, pLine, pLocalOriginal, time(), time_freq() * 30);
	return true;
}

struct SChatWhisperCommandTarget
{
	int m_ClientId;
	const char *m_pMessage;
};

// 无匹配时由服务器解释原指令，包括服务器支持的 /w id 语法。
static std::optional<SChatWhisperCommandTarget> FindWhisperCommandTarget(const CGameClient &GameClient, const char *pLine)
{
	if(pLine == nullptr)
		return std::nullopt;
	const char *pRest = str_startswith_nocase(pLine, "/w ");
	if(pRest == nullptr)
		pRest = str_startswith_nocase(pLine, "/whisper ");
	if(pRest == nullptr)
		return std::nullopt;
	pRest = str_skip_whitespaces_const(pRest);
	if(*pRest == '\0')
		return std::nullopt;

	// 名字可能带空格：优先匹配最长前缀，剩下的当消息内容。
	int MatchedId = -1;
	size_t MatchedLength = 0;
	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		const CGameClient::CClientData &ClientData = GameClient.m_aClients[ClientId];
		if(!ClientData.m_Active || ClientData.m_aName[0] == '\0')
			continue;
		const size_t NameLength = str_length(ClientData.m_aName);
		if(NameLength <= MatchedLength)
			continue;
		if(str_startswith_nocase(pRest, ClientData.m_aName) && (pRest[NameLength] == '\0' || pRest[NameLength] == ' '))
		{
			MatchedId = ClientId;
			MatchedLength = NameLength;
		}
	}
	if(MatchedId < 0)
		return std::nullopt;
	return SChatWhisperCommandTarget{MatchedId, str_skip_whitespaces_const(pRest + MatchedLength)};
}

bool CChat::TryHandleWhisperCommand(const char *pLine)
{
	const auto Target = FindWhisperCommandTarget(*GameClient(), pLine);
	if(!Target || *Target->m_pMessage != '\0' || GameClient()->IsLocalClientId(Target->m_ClientId))
		return false;

	const char *pName = GameClient()->m_aClients[Target->m_ClientId].m_aName;
	SetWhisperTarget(Target->m_ClientId, pName);
	char aBuf[96];
	str_format(aBuf, sizeof(aBuf), "%s %s", Localize("Whisper"), pName);
	Echo(aBuf);
	return true;
}

CChat::EChatSendResult CChat::SendChatQueued(int Team, const char *pLine, bool AllowOutgoingTranslation, const char *pLocalOriginal, int Connection, bool ManualInput, bool TranslateOnce)
{
	if(Connection < -1 || Connection > IClient::CONN_DUMMY || (Connection >= 0 && (GameClient()->m_aLocalIds[Connection] < 0 || (Connection == IClient::CONN_DUMMY && !Client()->DummyConnected()))))
		return EChatSendResult::REJECTED;
	if(pLine && GameClient()->m_QmLocalSaves.TryHandleLocalSaveReply(pLine))
		return EChatSendResult::HANDLED;
	if(pLine == nullptr || *str_utf8_skip_whitespaces(pLine) == '\0')
		return EChatSendResult::REJECTED;
	// /w 名字 只在用户手打回车时本地解析：翻译回填、bind、队友频道等自动路径
	// 直接交给服务器，避免绕过服务端的 whispers 开关与会话记录。
	if(ManualInput && Team == 0)
	{
		const auto Target = FindWhisperCommandTarget(*GameClient(), pLine);
		if(Target && *Target->m_pMessage != '\0')
		{
			char aLine[MAX_LINE_LENGTH];
			const char *pName = GameClient()->m_aClients[Target->m_ClientId].m_aName;
			if(!BuildWhisperCommand(aLine, sizeof(aLine), pName, Target->m_pMessage) || !SendChat(0, aLine, nullptr, Connection, pLine))
				return EChatSendResult::REJECTED;
			return EChatSendResult::HANDLED;
		}
	}

	const auto SendSensitive = [&] { return SendChat(Team, pLine, nullptr, Connection, ManualInput ? pLine : nullptr); };
	const auto SendOrdinary = [&] {
		const bool Translate = AllowOutgoingTranslation && QmChatEmojiShouldTranslate(pLine);
		// 显式语言后缀先于自动检测，已识别请求的失败也不能漏发原文。
		if(Translate && GameClient()->m_Translate.TryTranslateOutgoingChat(Team, pLine, TranslateOnce))
			return EChatSendResult::HANDLED;
		// 自动出站翻译
		if(Translate && GameClient()->m_Translate.ShouldAutoTranslateOutgoing(pLine))
		{
			GameClient()->m_Translate.StartAutoOutgoingTranslate(Team, pLine);
			return EChatSendResult::HANDLED;
		}

		const auto PrepareMessage = [&] {
			return CPendingChatMessages::SMessage{Team, Connection, Connection >= 0 ? GameClient()->m_aLocalIds[Connection] : -1, pLine, pLocalOriginal != nullptr ? pLocalOriginal : "", ManualInput};
		};
		auto Message = CPendingChatMessages::TryPrepare(PrepareMessage);
		if(!Message)
			return EChatSendResult::REJECTED;
		const auto SendMessage = [&](const CPendingChatMessages::SMessage &Pending) {
			return SendChat(Pending.m_Team, Pending.m_Text.c_str(), Pending.m_Original.empty() ? nullptr : Pending.m_Original.c_str(), Pending.m_Connection, Pending.m_RecordCommand ? Pending.m_Text.c_str() : nullptr);
		};
		const EChatSendResult Result = static_cast<EChatSendResult>(m_PendingChatMessages.Admit(m_LastChatSend, time(), time_freq(), std::move(*Message), SendMessage));

		if(Result != EChatSendResult::REJECTED)
		{
			QmAppendChatHistory(m_History, Team, pLine, pLocalOriginal != nullptr ? std::string_view(pLocalOriginal) : std::string_view{});
		}
		return Result;
	};
	return DispatchChatMessage(pLine, SendSensitive, SendOrdinary);
}

CChat::EChatSendResult CChat::SendChatQueued(const char *pLine, bool InvertTranslation)
{
	if(m_Mode == MODE_WHISPER)
	{
		// 自己输入的斜杠指令原样发送，不能再包一层 /w（否则变成 /w "名字" /w ...）。
		if(pLine != nullptr && pLine[0] == '/')
			return SendChatQueued(0, pLine, true, nullptr, -1, true);
		// 私聊模式下空输入直接丢弃：否则会向服务器发一条只有目标的空 /w 命令。
		if(pLine == nullptr || *str_utf8_skip_whitespaces(pLine) == '\0')
			return EChatSendResult::REJECTED;
		if(!WhisperTargetValid())
		{
			// 保留私聊模式和输入，等待玩家重新选择发送对象。
			m_WhisperClientId = -1;
			Echo(Localize("Whisper target left the game"));
			return EChatSendResult::REJECTED;
		}
		char aLine[MAX_LINE_LENGTH];
		if(!BuildWhisperCommand(aLine, sizeof(aLine), WhisperTargetName(), pLine))
			return EChatSendResult::REJECTED;
		return SendChatQueued(0, aLine, true);
	}
	const auto Options = ResolveTranslateSendOptions(g_Config.m_QmTranslateAutoOutgoing != 0, InvertTranslation);
	return SendChatQueued(m_Mode == MODE_ALL ? 0 : 1, pLine, Options.m_AllowTranslation, nullptr, -1, true, Options.m_TranslateOnce);
}

// ===== 翻译按钮相关方法 =====

vec2 CChat::GetChatMousePos() const
{
	const float Height = 300.0f;
	const float Width = Height * Graphics()->ScreenAspect();
	const vec2 WindowSize(std::max(1.0f, (float)Graphics()->WindowWidth()), std::max(1.0f, (float)Graphics()->WindowHeight()));
	const vec2 UiMousePos = Ui()->UpdatedMousePos() * vec2(Ui()->Screen()->w, Ui()->Screen()->h) / WindowSize;
	const vec2 UiToChatScale(Width / Ui()->Screen()->w, Height / Ui()->Screen()->h);
	return UiMousePos * UiToChatScale;
}

vec2 CChat::GetChatLocalMousePos() const
{
	if(m_ChatInputMapRect.w <= 0.0f || m_ChatInputMapRect.h <= 0.0f)
		return GetChatMousePos();
	const SQmChatViewport Viewport{m_ChatInputMapRect, vec2(std::max(1, Graphics()->WindowWidth()), std::max(1, Graphics()->WindowHeight()))};
	return Viewport.ToLocal(Ui()->UpdatedMousePos());
}

vec2 CChat::GetUiMousePos() const
{
	const CUIRect *pScreen = Ui()->Screen();
	const vec2 WindowSize(std::max(1.0f, (float)Graphics()->WindowWidth()), std::max(1.0f, (float)Graphics()->WindowHeight()));
	return vec2(pScreen->x, pScreen->y) + Ui()->UpdatedMousePos() * vec2(pScreen->w, pScreen->h) / WindowSize;
}

void CChat::RenderInputButton(const CUIRect &ButtonRect, bool Emoji)
{
	using namespace FontIcons;
	CUiScopedGaussianBlurSuppression GaussianBlurSuppression(Ui());

	if(Emoji)
		m_EmojiButtonRect = ButtonRect;
	else
	{
		m_TranslateButton.m_X = ButtonRect.x;
		m_TranslateButton.m_Y = ButtonRect.y;
		m_TranslateButton.m_W = ButtonRect.w;
		m_TranslateButton.m_H = ButtonRect.h;
		m_TranslateButton.m_RectValid = true;
	}

	const vec2 MousePos = PointerLocalPos();
	const bool Hovered = !Ui()->IsPopupOpen() && ButtonRect.Inside(MousePos);

	const bool IsOpen = Emoji ? m_EmojiHud.Active() : m_LanguageMenuOpen;
	m_TranslateButton.m_AutoTranslateEnabled = g_Config.m_QmTranslateAutoOutgoing != 0;
	const bool IsEnabled = Emoji ? IsOpen : m_TranslateButton.m_AutoTranslateEnabled;

	// 圆形图标按钮：按钮区本身就是正方形（宽高都取输入行行高），按胶囊档绘制即正圆。
	const float Diameter = std::min(ButtonRect.w, ButtonRect.h);
	const CUIRect Circle{ButtonRect.x + (ButtonRect.w - Diameter) * 0.5f, ButtonRect.y + (ButtonRect.h - Diameter) * 0.5f, Diameter, Diameter};
	// 描边与图标都由同一个直径按 token 派生：描边只占直径的零头（细勾边），
	// 图标墨迹接近内圈，不会再出现「粗框套小点」。
	const float BorderWidth = QmChatTranslateButtonBorderWidth(Diameter);
	const float IconSize = QmChatTranslateIconBoxSize(Diameter);
	// 底色只有「自动翻译启用/关闭」两条玩家配置；悬浮、按下、展开三种反馈统一走公共
	// 按钮样式与反馈 token（主题强调色 + ui_token::feedback），这里不再写裸 ColorRGBA。
	const SUiTheme &Theme = Ui()->QmControlTheme();
	const bool Pressed = Hovered && PointerDown();
	SUiButtonState ButtonState;
	ButtonState.m_Hovered = Hovered;
	ButtonState.m_Pressed = Pressed;
	ButtonState.m_Selected = IsOpen;
	const ColorRGBA ButtonSurface = IsEnabled ? Theme.m_Selected : ResolveConfiguredControlSurface();
	const SUiSecondaryButtonStyle ButtonStyle = ResolveUiButtonStyle(EUiButtonRole::ICON, ButtonSurface, Theme.m_Surface, Theme, ButtonState);
	DrawRoundedSurface(Ui(), Circle, ButtonStyle.m_Fill, ButtonStyle.m_Border, ui_token::radius::PILL, BorderWidth);

	// 图标盒子就是整个圆：字形尺寸已按内径 × ICON_INK_RATIO 反推过，
	// 这里再内缩一圈等于把图标重新缩小一次。
	const CUIRect IconRect = Circle;

	TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
	TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH |
				     ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING |
				     ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING |
				     ETextRenderFlags::TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT |
				     ETextRenderFlags::TEXT_RENDER_FLAG_NO_OVERSIZE);
	TextRender()->TextColor(1.0f, 1.0f, 1.0f, 0.95f);
	// 图标走图集（失败回退 FONT_ICON_LANGUAGE）；单字形无需 streamed 文本缓存。
	if(Emoji && GameClient()->m_QmChatEmoji.CanRender(EQmChatEmoji::HEHE))
	{
		const float Size = QmChatTranslateIconGlyphSize(Diameter);
		GameClient()->m_QmChatEmoji.Render(EQmChatEmoji::HEHE, Circle.x + (Diameter - Size) * 0.5f, Circle.y + (Diameter - Size) * 0.5f, Size, Size, 1.0f);
	}
	else
		Ui()->DoLabel_QmIcon(&IconRect, Emoji ? EQmIcon::HEART : EQmIcon::LANGUAGE, Emoji ? FONT_ICON_HEART : FONT_ICON_LANGUAGE, IconSize, TEXTALIGN_MC);
	TextRender()->SetRenderFlags(0);
	TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
	TextRender()->TextColor(TextRender()->DefaultTextColor());

	if(Hovered)
	{
		const char *pTooltip = Emoji ? (IsOpen ? Localize("Close") : Localize("Emoticons")) : IsEnabled ? Localize("Right-click to disable auto-translate") :
														  Localize("Right-click to enable auto-translate");
		const SQmChatViewport Viewport{m_ChatInputMapRect, vec2(std::max(1, Graphics()->WindowWidth()), std::max(1, Graphics()->WindowHeight()))};
		const CUIRect TooltipRect = Viewport.ToUi(ButtonRect, *Ui()->Screen());
		GameClient()->m_Tooltips.DoToolTipForRect(Emoji ? static_cast<const void *>(&m_EmojiButtonRect) : static_cast<const void *>(&m_TranslateButton), &TooltipRect, pTooltip);
	}
}

bool CChat::TranslateVisibleChatLines()
{
	const SQmFocusModeDecisions Focus = GetQmFocusModeDecisions();
	const bool InputActive = m_Mode != MODE_NONE;
	const bool ShowLargeArea = ShouldShowLargeArea(m_Show, InputActive, g_Config.m_ClShowChat);

	int aLineIndices[MAX_LINES];
	int NumLineIndices = 0;
	for(int i = 0, LinesToSkip = m_BacklogCurLine; i < MAX_LINES; ++i)
	{
		const int LineIndex = ((m_CurrentLine - i) + MAX_LINES) % MAX_LINES;
		CLine &Line = m_aLines[LineIndex];
		if(!Line.m_Initialized)
			break;
		if(SkipChatHistoryLine(Focus, Line.m_ClientId, Line.m_ForceVisible, Line.m_ServerMessageClass, LinesToSkip))
			continue;
		if(!ShowLargeArea && Line.m_Presentation.m_State == EPresentationState::COLLAPSED)
			continue;
		if(!ShowLargeArea && Line.m_Presentation.m_LayoutVisibility <= 0.001f && Line.m_Presentation.m_RenderAlpha <= 0.001f)
			continue;
		if(Line.m_Layout.HeightFor(ShowLargeArea) < 0.0f)
			continue;
		if(Line.m_EmojiMessage.m_OnlyEmoji)
			continue;
		if(!IsManualVisibleTranslateCandidate(Line.m_ClientId, Line.m_aText[0] != '\0', TranslateResponseBlocksRequest(Line.m_pTranslateResponse.get()), GameClient()->m_aLocalIds, std::size(GameClient()->m_aLocalIds)))
			continue;

		aLineIndices[NumLineIndices++] = LineIndex;
	}
	for(int i = 0; i < NumLineIndices; i++)
		GameClient()->m_Translate.Translate(m_aLines[aLineIndices[i]]);
	return NumLineIndices > 0;
}

void CChat::ToggleAutoTranslate()
{
	m_TranslateButton.m_AutoTranslateEnabled = !m_TranslateButton.m_AutoTranslateEnabled;
	g_Config.m_QmTranslateAutoOutgoing = m_TranslateButton.m_AutoTranslateEnabled ? 1 : 0;
}

void CChat::OpenLanguageMenu()
{
	if(m_LanguageMenuOpen || Ui()->IsPopupOpen(&m_LanguagePopupContext))
	{
		CloseLanguageMenu();
		return;
	}
	HideCompletionHuds();
	m_LanguageMenuOpen = true;
	// 打开/关闭都会走这里：先把「按下翻译按钮」的候选状态清掉，
	// 否则关掉菜单后同一根手指的抬起会把菜单又弹回来。
	m_TouchTranslatePressed = false;
	m_TouchTargetPressed = false;
	// 翻译二级菜单是纯触控操作：弹出时必须收掉软键盘，否则菜单被键盘顶掉一半。
	Input()->StopTextInput();
	const SQmChatViewport Viewport{m_ChatInputMapRect, vec2(std::max(1, Graphics()->WindowWidth()), std::max(1, Graphics()->WindowHeight()))};
	const CUIRect Button = Viewport.ToUi({m_TranslateButton.m_X, m_TranslateButton.m_Y, m_TranslateButton.m_W, m_TranslateButton.m_H}, *Ui()->Screen());
	m_LanguagePopupContext.Open(Ui(), vec2(Button.x + Button.w, Button.y), GameClient());
}

void CChat::CloseLanguageMenu()
{
	if(Ui()->IsPopupOpen(&m_LanguagePopupContext))
		Ui()->ClosePopupMenu(&m_LanguagePopupContext, true);
	m_LanguageMenuOpen = false;
	m_TranslateButton.m_Input.Reset();
	// 关掉之后这根手指不能再把菜单弹回来。
	m_TouchTranslatePressed = false;
	m_TouchTargetPressed = false;
}

void CChat::OpenChatLineMenu(const CLine &Line, vec2 UiMousePos)
{
	CloseLanguageMenu();

	auto &Context = m_ChatLinePopupContext;
	Context.m_pChat = this;
	Context.m_ClientId = Line.m_ClientId;
	Context.m_TeamNumber = Line.m_TeamNumber;
	Context.m_LineIndex = GetLineIndex(&Line);
	str_copy(Context.m_aText, Line.m_aText);
	Context.m_CanAddBlockedWords = !ChatBlockWordChunk(Context).empty();
	str_copy(Context.m_aName, Line.m_aName);
	Context.m_aPlayerName[0] = '\0';
	if(Line.m_ClientId == SERVER_MSG)
	{
		// 隐藏存档密码不等于隐藏玩家身份。直接查询当前名单，不要求对方先发过言。
		const auto Name = qm_chat_line_target::ServerMenuName(Line.m_ClientId, Line.m_TeamNumber, Line.m_aText, MAX_CLIENTS, [this](int Id) { return ChatLineActiveName(Id); }, [this](int Id) { return Id < 0 ? g_Config.m_QmStreamerHideNames != 0 : GameClient()->ShouldHideStreamerIdentity(Id); });
		str_copy(Context.m_aPlayerName, Name.c_str());
	}
	else if(Line.m_ClientId >= 0 && Line.m_ClientId < MAX_CLIENTS && Line.m_vMergedAuthors.size() <= 1)
	{
		if(Line.m_Whisper)
			str_copy(Context.m_aPlayerName, Line.m_aWhisperPeer);
		else if(!Line.m_vMergedAuthors.empty())
			str_copy(Context.m_aPlayerName, Line.m_vMergedAuthors.front().m_aPlayerName);
	}
	Context.m_PlayerLine = Context.m_aPlayerName[0] != '\0';
	if(Context.m_PlayerLine)
	{
		if(Line.m_ClientId >= 0 && GameClient()->ShouldHideStreamerIdentity(Line.m_ClientId))
			str_format(Context.m_aName, sizeof(Context.m_aName), "%d", Line.m_ClientId);
		else
			str_copy(Context.m_aName, Context.m_aPlayerName);
		QmStreamerWordFilter::Filter(Context.m_aName, g_Config.m_QmStreamerFilterWords != 0);
	}

	const CUIRect Menu = qm_chat_line_menu::PopupRect(UiMousePos, *Ui()->Screen());
	const auto Props = qm_chat_line_menu::PopupProperties(ResolveConfiguredHudIslandBackground());
	Ui()->DoPopupMenu(&m_ChatLinePopupContext, Menu.x, Menu.y, Menu.w, Menu.h, &m_ChatLinePopupContext, PopupChatLineMenu, Props);
}

void CChat::CloseChatLineMenu()
{
	if(Ui()->IsPopupOpen(&m_ChatLinePopupContext))
		Ui()->ClosePopupMenu(&m_ChatLinePopupContext, true);
	m_ChatLinePopupContext.m_LineIndex = -1;
}

std::string CChat::ChatBlockWordChunk(const CChatLinePopupContext &Context) const
{
	return QmWordFilterList::ChatAppendChunk(Context.m_ClientId, Context.m_aText, g_Config.m_QmBlockWordsList,
		sizeof(g_Config.m_QmBlockWordsList), m_BlockWordsFile.Words(), static_cast<EWordFilterMode>(g_Config.m_QmBlockWordsMode));
}

void CChat::ReplyToChatLine(const CChatLinePopupContext &Context)
{
	if(!Context.m_PlayerLine || Context.m_aName[0] == '\0')
		return;

	m_CompletionChosen = -1;
	m_CompletionUsed = false;
	if(Context.m_TeamNumber == TEAM_WHISPER_SEND || Context.m_TeamNumber == TEAM_WHISPER_RECV)
	{
		SetChatMode(MODE_ALL);
		char aReply[MAX_LINE_LENGTH];
		BuildWhisperCommand(aReply, sizeof(aReply), Context.m_aName, "");
		m_Input.Set(aReply);
		m_Input.SetCursorOffset(m_Input.GetLength());
		m_Input.SelectNothing();
		return;
	}

	SetChatMode(Context.m_TeamNumber == 1 ? MODE_TEAM : MODE_ALL);
	char aReply[MAX_LINE_LENGTH];
	str_format(aReply, sizeof(aReply), "%s: ", Context.m_aName);
	m_Input.Set(aReply);
	m_Input.SetCursorOffset(m_Input.GetLength());
	m_Input.SelectNothing();
}

void CChat::RepeatChatLine(const CChatLinePopupContext &Context)
{
	if(Context.m_aText[0] == '\0')
		return;

	if(Context.m_TeamNumber == TEAM_WHISPER_SEND || Context.m_TeamNumber == TEAM_WHISPER_RECV)
	{
		if(!Context.m_PlayerLine || Context.m_aName[0] == '\0')
			return;

		char aLine[MAX_LINE_LENGTH];
		if(BuildWhisperCommand(aLine, sizeof(aLine), Context.m_aName, Context.m_aText))
			SendChat(0, aLine);
		return;
	}

	SendChat(Context.m_TeamNumber == 1 ? 1 : 0, Context.m_aText);
}

std::string_view CChat::ChatLineActiveName(int ClientId) const
{
	if(Client()->State() != IClient::STATE_ONLINE)
		return {};
	const auto &ClientData = GameClient()->m_aClients[ClientId];
	return ClientData.m_Active ? std::string_view(ClientData.m_aName) : std::string_view();
}

int CChat::ChatLinePlayerId(const CChatLinePopupContext &Context) const
{
	if(!Context.m_PlayerLine || Client()->State() != IClient::STATE_ONLINE)
		return -1;
	return qm_chat_line_target::Resolve(Context.m_ClientId, Context.m_aPlayerName, MAX_CLIENTS,
		[this](int Id) { return ChatLineActiveName(Id); });
}

void CChat::SpectateChatLine(const CChatLinePopupContext &Context)
{
	const int Target = ChatLinePlayerId(Context);
	if(Target < 0 || GameClient()->IsLocalClientId(Target))
		return;

	if(GameClient()->m_Snap.m_SpecInfo.m_Active)
	{
		GameClient()->m_Spectator.Spectate(Target);
		return;
	}

	char aCommand[2 * MAX_NAME_LENGTH + 32];
	if(BuildSpectateCommand(aCommand, sizeof(aCommand), Context.m_aPlayerName))
		Console()->ExecuteLine(aCommand);
}

CUi::EPopupMenuFunctionResult CChat::PopupChatLineMenu(void *pContext, CUIRect View, bool Active)
{
	CChatLinePopupContext *pPopupContext = static_cast<CChatLinePopupContext *>(pContext);
	CChat *pChat = pPopupContext->m_pChat;
	CUi *pUi = pChat->Ui();

	// 弹层打开后玩家可能离开、重新加入或改名，每帧按完整昵称重新核对。
	const int Target = pChat->ChatLinePlayerId(*pPopupContext);
	const bool Local = Target >= 0 && pChat->GameClient()->IsLocalClientId(Target);
	const bool PrivateLine = pPopupContext->m_TeamNumber == TEAM_WHISPER_SEND || pPopupContext->m_TeamNumber == TEAM_WHISPER_RECV;
	const qm_chat_line_target::SMenuActions Actions{Target, Local, PrivateLine,
		Target >= 0 && !Local && pChat->ServerSupportsWhisperCommand()};
	const auto Layout = qm_chat_line_menu::LayoutContent(View);
	CUIRect Header = Layout.m_Header;

	DrawRoundedSurface(pUi, Header, pUi->ScaleControlAlpha(ui_token::chat::line_menu::HEADER), ui_token::color::COLOR_TRANSPARENT, ui_token::radius::MENU);
	Header.VMargin(ui_token::spacing::SM, &Header);
	Header.HMargin(ui_token::spacing::XS, &Header);

	CUIRect NameRow, PreviewRow;
	Header.HSplitTop(13.0f, &NameRow, &PreviewRow);
	PreviewRow.HSplitTop(2.0f, nullptr, &PreviewRow);
	char aName[96];
	if(pPopupContext->m_aName[0] != '\0')
		str_copy(aName, pPopupContext->m_aName);
	else
		str_copy(aName, Localize("Chat"));

	SLabelProperties LabelProps;
	LabelProps.m_MaxWidth = NameRow.w;
	LabelProps.m_EllipsisAtEnd = true;
	LabelProps.SetColor(ui_token::chat::completion::TEXT);
	pUi->DoLabel(&NameRow, aName, 11.0f, TEXTALIGN_ML, LabelProps);

	LabelProps.m_MaxWidth = PreviewRow.w;
	LabelProps.SetColor(ui_token::chat::completion::TEXT_MUTED);
	pUi->DoLabel(&PreviewRow, pPopupContext->m_aText, 9.5f, TEXTALIGN_ML, LabelProps);

	ui_widget::DrawFadeDivider(pUi, Layout.m_HeaderDivider, ui_widget::EDividerShape::TAPERED);
	ui_widget::DrawFadeDivider(pUi, Layout.m_GroupDivider, ui_widget::EDividerShape::TAPERED);

	constexpr float FontSize = 10.5f;
	constexpr float IconSize = 10.5f;
	constexpr float IconWidth = 22.0f;
	const ColorRGBA HighlightFill = ui_token::chat::line_menu::Hover(ResolveConfiguredAccentColor());

	auto DoEntry = [&](qm_chat_line_menu::EEntry Entry, CButtonContainer *pButton, EQmIcon Icon, const char *pIcon, const char *pText, bool Enabled, ColorRGBA AccentColor) {
		CUiScopedGaussianBlurSuppression GaussianBlurSuppression(pUi);
		const CUIRect &Button = Layout.m_aButtons[Entry];
		CUIRect IconRect, LabelRect;

		const bool Interactive = Active && Enabled;
		const bool Hovered = qm_chat_line_menu::DrawEntryHighlight(*pUi, Button, Interactive, HighlightFill);
		const ColorRGBA IconColor = Enabled ? (Hovered ? ui_token::chat::completion::TEXT_SELECTED : AccentColor) : ui_token::color::TEXT_DISABLED;
		const ColorRGBA LabelColor = Enabled ? (Hovered ? ui_token::chat::completion::TEXT_SELECTED : ui_token::chat::completion::TEXT) : ui_token::color::TEXT_DISABLED;

		// 只内缩图标和文字，悬浮与点击仍共用完整行。
		const CUIRect Content = ui_token::dropdown::EntryLabelRect(Button, 0.0f, FontSize);
		Content.VSplitLeft(IconWidth, &IconRect, &LabelRect);

		pChat->TextRender()->TextColor(IconColor);
		pUi->DoLabel_QmIcon(&IconRect, Icon, pIcon, IconSize, TEXTALIGN_MC);
		pChat->TextRender()->TextColor(LabelColor);
		pUi->DoLabel(&LabelRect, pText, FontSize, TEXTALIGN_ML);
		pChat->TextRender()->TextColor(pChat->TextRender()->DefaultTextColor());

		return Interactive && pUi->DoButtonLogic(pButton, 0, &Button, BUTTONFLAG_LEFT);
	};

	if(DoEntry(qm_chat_line_menu::COPY, &pPopupContext->m_CopyButton, EQmIcon::COPY, FontIcons::FONT_ICON_COPY, Localize("Copy"), pPopupContext->m_aText[0] != '\0', ui_token::chat::completion::TEXT))
	{
		pChat->Input()->SetClipboardText(pPopupContext->m_aText);
		return CUi::POPUP_CLOSE_CURRENT;
	}
	if(DoEntry(qm_chat_line_menu::ADD_ONE, &pPopupContext->m_AddOneButton, EQmIcon::ARROWS_ROTATE, FontIcons::FONT_ICON_ARROWS_ROTATE, Localize("Add one"), Actions.CanRepeat() && pPopupContext->m_aText[0] != '\0', ui_token::chat::completion::TEXT))
	{
		pChat->RepeatChatLine(*pPopupContext);
		return CUi::POPUP_CLOSE_CURRENT;
	}
	if(DoEntry(qm_chat_line_menu::REPLY, &pPopupContext->m_ReplyButton, EQmIcon::COMMENT, FontIcons::FONT_ICON_COMMENT, Localize("Reply"), Actions.CanReply() && pPopupContext->m_aName[0] != '\0', ui_token::chat::completion::TEXT))
	{
		pChat->ReplyToChatLine(*pPopupContext);
		return CUi::POPUP_CLOSE_CURRENT;
	}
	if(DoEntry(qm_chat_line_menu::WHISPER, &pPopupContext->m_WhisperButton, EQmIcon::LOCK, FontIcons::FONT_ICON_LOCK, Localize("Whisper"), Actions.CanWhisper(), ui_token::chat::completion::TEXT))
	{
		pChat->SetWhisperTarget(Target, pPopupContext->m_aPlayerName);
		return CUi::POPUP_CLOSE_CURRENT;
	}
	if(DoEntry(qm_chat_line_menu::SPECTATE, &pPopupContext->m_SpectateButton, EQmIcon::EYE, FontIcons::FONT_ICON_EYE, Localize("Spectate"), Actions.OnlinePeer(), ui_token::chat::completion::TEXT))
	{
		pChat->SpectateChatLine(*pPopupContext);
		return CUi::POPUP_CLOSE_CURRENT;
	}

	if(DoEntry(qm_chat_line_menu::MUTE_PLAYER, &pPopupContext->m_MutePlayerButton, EQmIcon::BAN, FontIcons::FONT_ICON_BAN, Localize("Mute player"), Actions.OnlinePeer(), ui_token::color::DANGER))
	{
		pChat->GameClient()->m_aClients[Target].m_ChatIgnore = true;
		return CUi::POPUP_CLOSE_CURRENT;
	}
	if(DoEntry(qm_chat_line_menu::ADD_BLOCKED_WORD, &pPopupContext->m_AddBlockedWordButton, EQmIcon::COMMENT_SLASH, FontIcons::FONT_ICON_COMMENT_SLASH, Localize("Add to blocked words"), pPopupContext->m_CanAddBlockedWords, ui_token::color::WARNING))
	{
		// 打开时只缓存可用性，点击时按最新词表重新查重并一次写入。
		const auto Chunk = pChat->ChatBlockWordChunk(*pPopupContext);
		if(!Chunk.empty() && QmWordFilterList::AppendInlineChunk(g_Config.m_QmBlockWordsList, sizeof(g_Config.m_QmBlockWordsList), Chunk.c_str()))
			g_Config.m_QmBlockWordsEnabled = 1;
		return CUi::POPUP_CLOSE_CURRENT;
	}
	if(DoEntry(qm_chat_line_menu::COPY_NAME, &pPopupContext->m_CopyNameButton, EQmIcon::USER, FontIcons::FONT_ICON_USER, Localize("Copy name"), pPopupContext->m_PlayerLine && pPopupContext->m_aName[0] != '\0', ui_token::chat::completion::TEXT))
	{
		pChat->Input()->SetClipboardText(pPopupContext->m_aName);
		return CUi::POPUP_CLOSE_CURRENT;
	}

	return CUi::POPUP_KEEP_OPEN;
}

bool CChat::OnCursorMove(float x, float y, IInput::ECursorType CursorType)
{
	if(m_Mode == MODE_NONE)
		return false;

	Ui()->ConvertMouseMove(&x, &y, CursorType);
	Ui()->OnCursorMove(x, y);
	return true;
}
