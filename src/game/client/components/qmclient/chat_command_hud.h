#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_COMMAND_HUD_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_COMMAND_HUD_H

#include "chat_command_context.h"
#include "chat_command_usage.h"

#include <base/str.h>

#include <engine/shared/localization.h>

#include <game/client/QmUi/UiTokens.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

// 命令与参数候选只产生待编辑文本，发送仍由聊天输入框负责。
class CQmChatCommandHud
{
public:
	static constexpr float UI_SCALE = 0.6f;
	static constexpr float ROW_PADDING_Y = 4.0f * UI_SCALE;
	static constexpr float ROW_LINE_GAP = 0.25f * UI_SCALE;

	enum class ESource
	{
		NONE,
		SERVER,
		ARGUMENT,
	};

	struct SCandidate
	{
		std::string m_Name;
		std::string m_Params;
		std::string m_Detail;
		std::string m_Label;
		bool m_HasParams = false;
		std::string m_InsertText;
		unsigned m_UsageCount = 0;
		int m_SortTier = 2;
		int m_SecondaryTier = 100;
		uint64_t m_RecencySeq = 0;
	};

	struct SLayout
	{
		float m_X = 0.0f;
		float m_Y = 0.0f;
		float m_W = 0.0f;
		float m_H = 0.0f;
		float m_HeaderHeight = 0.0f;
		float m_RowHeight = 0.0f;
		float m_FontSize = 0.0f;
		float m_HeaderFontSize = 0.0f;
		float m_DetailFontSize = 0.0f;
		int m_VisibleRows = 0;
		float m_FooterHeight = 0.0f;
	};

private:
	std::vector<SCandidate> m_vCandidates;
	// 候选持有多段文本，排序只移动索引。键盘、鼠标和灰字共用同一顺序。
	std::vector<int> m_vOrder;
	mutable int m_GhostIndex = -1;
	mutable std::string m_GhostText;
	std::string m_Input;
	size_t m_Cursor = 0;
	size_t m_TokenEnd = 0;
	size_t m_ReplaceStart = 0;
	size_t m_ReplaceEnd = 0;
	uint64_t m_CommandRevision = 0;
	bool m_CommandsEnabled = false;
	bool m_Valid = false;
	ESource m_Source = ESource::NONE;
	QmChatCommandContext::EArgKind m_ArgKind = QmChatCommandContext::EArgKind::NONE;
	std::string m_ArgCommandName;
	std::string m_MatchPrefix;
	bool m_ArgQuoted = false;
	bool m_ArgHasRequiredNext = false;
	bool m_ArgExcludesLocal = false;
	std::string m_EmptyGhostText;
	bool m_HasSuppressedCompletion = false;
	std::string m_SuppressedInput;
	size_t m_SuppressedCursor = 0;
	SLayout m_Layout;
	int m_Offset = 0;
	int m_PressedRow = -1;
	int m_Selected = -1;
	float m_InputOffsetX = 0.0f;
	float m_InputOffsetY = 0.0f;
	float m_InputScale = 1.0f;

	template<typename TCompare>
	void SortCandidates(TCompare Compare)
	{
		m_vOrder.resize(m_vCandidates.size());
		std::iota(m_vOrder.begin(), m_vOrder.end(), 0);
		std::stable_sort(m_vOrder.begin(), m_vOrder.end(), [&](int Left, int Right) {
			return Compare(m_vCandidates[Left], m_vCandidates[Right]);
		});
	}

	bool MatchesInput(const char *pInput, size_t Cursor) const
	{
		return m_Valid && pInput != nullptr && m_Input == pInput && m_Cursor == Cursor;
	}

	void KeepSelectionVisible()
	{
		if(m_Selected < 0 || m_Layout.m_VisibleRows <= 0)
			return;
		if(m_Selected < m_Offset)
			m_Offset = m_Selected;
		else if(m_Selected >= m_Offset + m_Layout.m_VisibleRows)
			m_Offset = m_Selected - m_Layout.m_VisibleRows + 1;
	}

	void ResetActiveState()
	{
		m_Valid = false;
		m_Source = ESource::NONE;
		m_ArgKind = QmChatCommandContext::EArgKind::NONE;
		m_ArgCommandName.clear();
		m_MatchPrefix.clear();
		m_ArgQuoted = false;
		m_ArgHasRequiredNext = false;
		m_ArgExcludesLocal = false;
		m_EmptyGhostText.clear();
		m_GhostIndex = -1;
		m_GhostText.clear();
		m_Layout = {};
		m_PressedRow = -1;
		m_Selected = -1;
	}

	bool ShouldAppendSpace(const SCandidate &Candidate) const
	{
		if(!Candidate.m_HasParams)
			return false;
		return m_ReplaceEnd >= m_Input.size() || !str_isspace(m_Input[m_ReplaceEnd]);
	}

	std::string CandidateReplacement(const SCandidate &Candidate) const
	{
		std::string Replacement = Candidate.m_InsertText.empty() ? Candidate.m_Name : Candidate.m_InsertText;
		if(ShouldAppendSpace(Candidate))
			Replacement += ' ';
		return Replacement;
	}

	bool Complete(int Index, const char *pInput, size_t Cursor, std::string &Completion, size_t &NewCursor)
	{
		Completion.clear();
		if(!MatchesInput(pInput, Cursor) || Index < 0 || Index >= Count())
			return false;
		const SCandidate &Candidate = this->Candidate(Index);
		const bool AppendSpace = ShouldAppendSpace(Candidate);
		const std::string Replacement = CandidateReplacement(Candidate);
		Completion.assign(m_Input, 0, m_ReplaceStart);
		Completion += Replacement;
		NewCursor = Completion.size();
		Completion.append(m_Input, m_ReplaceEnd, std::string::npos);
		// 补全只编辑一次；再次 Enter 交还聊天发送路径。
		ResetActiveState();
		// 无后续参数槽位的最终补全（如 /race、/lock 1、/spec A）完成后不再立即重弹自身。
		if(!AppendSpace)
		{
			m_HasSuppressedCompletion = true;
			m_SuppressedInput = Completion;
			m_SuppressedCursor = NewCursor;
		}
		else
		{
			m_HasSuppressedCompletion = false;
			m_SuppressedInput.clear();
			m_SuppressedCursor = 0;
		}
		return true;
	}

public:
	void Hide()
	{
		if(!m_Valid && !m_HasSuppressedCompletion && m_Input.empty() && m_vCandidates.empty())
			return;
		ResetActiveState();
		m_Input.clear();
		m_vCandidates.clear();
		m_vOrder.clear();
		m_HasSuppressedCompletion = false;
		m_SuppressedInput.clear();
		m_SuppressedCursor = 0;
	}

	// 普通聊天正文只交给表情候选。空输入仍可能有待回复的私信。
	static bool NeedsCommandSource(const char *pInput, bool CommandsEnabled)
	{
		return CommandsEnabled && pInput && (pInput[0] == '/' || pInput[0] == '\0');
	}

	bool BeginUpdate(const char *pInput, size_t Cursor, bool CommandsEnabled, uint64_t CommandRevision)
	{
		if(MatchesInput(pInput, Cursor) && m_CommandsEnabled == CommandsEnabled && m_CommandRevision == CommandRevision)
			return false;

		const char *pNextInput = pInput != nullptr ? pInput : "";
		const bool KeepSuppressed = m_HasSuppressedCompletion &&
					    m_CommandsEnabled == CommandsEnabled &&
					    m_CommandRevision == CommandRevision &&
					    m_SuppressedInput == pNextInput &&
					    m_SuppressedCursor == Cursor;

		m_Input = pNextInput;
		ResetActiveState();
		if(!KeepSuppressed)
		{
			m_HasSuppressedCompletion = false;
			m_SuppressedInput.clear();
			m_SuppressedCursor = 0;
		}

		m_Valid = true;
		m_Cursor = Cursor;
		m_CommandsEnabled = CommandsEnabled;
		m_CommandRevision = CommandRevision;
		m_Offset = 0;
		m_vCandidates.clear();
		m_vOrder.clear();
		m_TokenEnd = 0;
		m_ReplaceStart = 0;
		m_ReplaceEnd = 0;
		if(!CommandsEnabled || Cursor > m_Input.size() || KeepSuppressed)
			return true;

		while(m_TokenEnd < m_Input.size() && !str_isspace(m_Input[m_TokenEnd]))
			++m_TokenEnd;

		if(Cursor > 0 && m_Input[0] == '/')
		{
			if(Cursor <= m_TokenEnd)
			{
				m_Source = ESource::SERVER;
				m_MatchPrefix.assign(m_Input, 1, m_TokenEnd - 1);
				m_ReplaceStart = 0;
				m_ReplaceEnd = m_TokenEnd;
			}
			else if(m_TokenEnd > 1)
			{
				m_Source = ESource::ARGUMENT;
				m_ArgCommandName = m_Input.substr(1, m_TokenEnd - 1);
			}
		}
		return true;
	}

	// 空输入框时的轻提示灰字（例如刚收到私信时的 "/w A "），不弹出候选浮层。
	void SetEmptyInputGhost(const char *pGhostText)
	{
		if(!m_Valid || !m_CommandsEnabled || !m_Input.empty() || m_Cursor != 0 || m_HasSuppressedCompletion)
			return;
		if(pGhostText != nullptr && pGhostText[0] != '\0')
			m_EmptyGhostText = pGhostText;
	}

	// 在 / 或 /w 顶部插入上下文快捷建议（如回复最近私信 "/w A"）。
	void AddQuickCommand(const char *pCommandName, const char *pFormattedCommand, const char *pDetail, bool AppendSpace = true)
	{
		if(m_Source != ESource::SERVER || m_TokenEnd != m_Input.size() ||
			pCommandName == nullptr || pCommandName[0] == '\0' ||
			pFormattedCommand == nullptr || pFormattedCommand[0] == '\0')
			return;
		if(!m_MatchPrefix.empty() && !str_startswith_nocase(pCommandName, m_MatchPrefix.c_str()))
			return;
		SCandidate Candidate;
		Candidate.m_Name = pFormattedCommand;
		Candidate.m_Detail = pDetail != nullptr ? pDetail : "";
		Candidate.m_Label = pFormattedCommand;
		Candidate.m_HasParams = AppendSpace;
		Candidate.m_SortTier = 0;
		Candidate.m_SecondaryTier = 0;
		m_vCandidates.push_back(std::move(Candidate));
	}

	void AddServerCommand(const char *pName, const char *pParams, const char *pHelp, SQmChatCommandUsage Usage = {})
	{
		AddServerCommandLazy(pName, pParams, [pHelp] { return pHelp; }, [Usage] { return Usage; });
	}

	// 完成 UTF-8 匹配后才查本地化和使用记录，未命中的服务器命令不构造候选。
	template<typename THelp, typename TUsage>
	void AddServerCommandLazy(const char *pName, const char *pParams, THelp GetHelp, TUsage GetUsage)
	{
		if(m_Source != ESource::SERVER || pName == nullptr || pName[0] == '\0')
			return;
		int MatchRank = 2;
		if(!m_MatchPrefix.empty())
		{
			const int RawRank = QmChatCommandContext::MatchUtf8Rank(pName, m_MatchPrefix.c_str());
			if(RawRank >= 3)
				return;
			MatchRank = RawRank + 1; // 1=精确，2=前缀，3=子串
		}
		const char *pHelp = GetHelp();
		const SQmChatCommandUsage Usage = GetUsage();
		SCandidate Candidate;
		Candidate.m_Name = std::string("/") + pName;
		Candidate.m_Params = pParams != nullptr ? pParams : "";
		Candidate.m_Detail = pHelp != nullptr ? pHelp : "";
		Candidate.m_HasParams = pParams != nullptr && pParams[0] != '\0';
		Candidate.m_Label = Candidate.m_Name;
		if(Candidate.m_HasParams)
		{
			Candidate.m_Label += ' ';
			Candidate.m_Label += Candidate.m_Params;
		}
		Candidate.m_SortTier = MatchRank;
		Candidate.m_UsageCount = Usage.m_UsageCount;
		Candidate.m_RecencySeq = Usage.m_LastUsedSeq;
		m_vCandidates.push_back(std::move(Candidate));
	}

	// 解析当前命令参数槽位的语义类型；枚举参数会直接生成候选，玩家/命令参数等待调用方填充。
	bool ResolveArgumentSpec(const char *pServerParams, const char *pCommandHelp)
	{
		if(m_Source != ESource::ARGUMENT)
			return false;
		const auto vSpecs = QmChatCommandContext::ParseParamSpecs(m_ArgCommandName, pServerParams);
		if(vSpecs.empty())
		{
			m_Source = ESource::NONE;
			return false;
		}
		const auto Token = QmChatCommandContext::ParseArgumentAtCursor(m_Input, m_Cursor, vSpecs);
		if(!Token.m_Valid || Token.m_ArgIndex >= vSpecs.size())
		{
			m_Source = ESource::NONE;
			return false;
		}
		const auto &Spec = vSpecs[Token.m_ArgIndex];
		if(Spec.m_Kind == QmChatCommandContext::EArgKind::NONE)
		{
			m_Source = ESource::NONE;
			return false;
		}

		m_ArgKind = Spec.m_Kind;
		m_ReplaceStart = Token.m_ReplaceStart;
		m_ReplaceEnd = Token.m_ReplaceEnd;
		m_MatchPrefix = Token.m_Prefix;
		m_ArgQuoted = Token.m_Quoted;
		m_ArgHasRequiredNext = QmChatCommandContext::HasRequiredNextArg(vSpecs, Token.m_ArgIndex);
		m_ArgExcludesLocal = QmChatCommandContext::CommandExcludesLocalPlayer(m_ArgCommandName);

		if(m_ArgKind == QmChatCommandContext::EArgKind::ENUM)
		{
			const char *pDetail = pCommandHelp != nullptr ? pCommandHelp : "";
			for(const auto &Value : Spec.m_vEnumValues)
			{
				const int Rank = QmChatCommandContext::MatchUtf8Rank(Value.c_str(), m_MatchPrefix.c_str());
				if(Rank >= 3)
					continue;
				SCandidate Candidate;
				Candidate.m_Name = Value;
				Candidate.m_Label = Value;
				Candidate.m_Detail = pDetail;
				Candidate.m_HasParams = m_ArgHasRequiredNext;
				Candidate.m_SortTier = m_MatchPrefix.empty() ? 1 : Rank;
				m_vCandidates.push_back(std::move(Candidate));
			}
		}
		return true;
	}

	struct SPlayerContext
	{
		const char *m_pDetail;
		int m_Tier;
		uint64_t m_RecencySeq;
	};

	void AddPlayerCandidate(const char *pPlayerName, const char *pDetail, int ContextTier, uint64_t RecencySeq = 0)
	{
		AddPlayerCandidateLazy(pPlayerName, [=] { return SPlayerContext{pDetail, ContextTier, RecencySeq}; });
	}

	template<typename TContext>
	void AddPlayerCandidateLazy(const char *pPlayerName, TContext GetContext)
	{
		if(m_Source != ESource::ARGUMENT || m_ArgKind != QmChatCommandContext::EArgKind::PLAYER ||
			pPlayerName == nullptr || pPlayerName[0] == '\0')
			return;
		const int Rank = QmChatCommandContext::MatchUtf8Rank(pPlayerName, m_MatchPrefix.c_str());
		if(Rank >= 3)
			return;
		const SPlayerContext Context = GetContext();
		SCandidate Candidate;
		Candidate.m_Name = pPlayerName;
		Candidate.m_Label = pPlayerName;
		Candidate.m_Detail = Context.m_pDetail != nullptr ? Context.m_pDetail : "";
		Candidate.m_HasParams = m_ArgHasRequiredNext;
		Candidate.m_InsertText = QmChatCommandContext::FormatArgumentToken(pPlayerName, m_ArgQuoted);
		Candidate.m_SortTier = m_MatchPrefix.empty() ? 1 : Rank;
		Candidate.m_SecondaryTier = Context.m_Tier;
		Candidate.m_RecencySeq = Context.m_RecencySeq;
		m_vCandidates.push_back(std::move(Candidate));
	}

	void AddCommandArgumentCandidate(const char *pCommandName, const char *pHelp)
	{
		AddCommandArgumentLazy(pCommandName, [pHelp] { return pHelp; });
	}

	template<typename THelp>
	void AddCommandArgumentLazy(const char *pCommandName, THelp GetHelp)
	{
		if(m_Source != ESource::ARGUMENT || m_ArgKind != QmChatCommandContext::EArgKind::COMMAND ||
			pCommandName == nullptr || pCommandName[0] == '\0')
			return;
		const int Rank = QmChatCommandContext::MatchUtf8Rank(pCommandName, m_MatchPrefix.c_str());
		if(Rank >= 3)
			return;
		const char *pHelp = GetHelp();
		SCandidate Candidate;
		Candidate.m_Name = pCommandName;
		Candidate.m_Label = pCommandName;
		Candidate.m_Detail = pHelp != nullptr ? pHelp : "";
		Candidate.m_HasParams = m_ArgHasRequiredNext;
		Candidate.m_SortTier = m_MatchPrefix.empty() ? 1 : Rank;
		m_vCandidates.push_back(std::move(Candidate));
	}

	void EndUpdate()
	{
		m_GhostIndex = -1;
		if(m_Source == ESource::SERVER)
		{
			SortCandidates([](const SCandidate &Left, const SCandidate &Right) {
				if(Left.m_SortTier != Right.m_SortTier)
					return Left.m_SortTier < Right.m_SortTier;
				if(Left.m_UsageCount != Right.m_UsageCount)
					return Left.m_UsageCount > Right.m_UsageCount;
				if(Left.m_RecencySeq != Right.m_RecencySeq)
					return Left.m_RecencySeq > Right.m_RecencySeq;
				return str_comp_nocase(Left.m_Name.c_str(), Right.m_Name.c_str()) < 0;
			});
			return;
		}
		if(m_Source == ESource::ARGUMENT)
		{
			if(m_vCandidates.empty())
			{
				m_Source = ESource::NONE;
				m_ArgKind = QmChatCommandContext::EArgKind::NONE;
				return;
			}
			if(m_ArgKind == QmChatCommandContext::EArgKind::PLAYER)
			{
				SortCandidates([](const SCandidate &Left, const SCandidate &Right) {
					if(Left.m_SortTier != Right.m_SortTier)
						return Left.m_SortTier < Right.m_SortTier;
					if(Left.m_SecondaryTier != Right.m_SecondaryTier)
						return Left.m_SecondaryTier < Right.m_SecondaryTier;
					if(Left.m_RecencySeq != Right.m_RecencySeq)
						return Left.m_RecencySeq > Right.m_RecencySeq;
					return str_utf8_comp_nocase(Left.m_Label.c_str(), Right.m_Label.c_str()) < 0;
				});
			}
			else if(m_ArgKind == QmChatCommandContext::EArgKind::ENUM)
			{
				SortCandidates([](const SCandidate &Left, const SCandidate &Right) {
					return Left.m_SortTier < Right.m_SortTier;
				});
			}
			else if(m_ArgKind == QmChatCommandContext::EArgKind::COMMAND)
			{
				SortCandidates([](const SCandidate &Left, const SCandidate &Right) {
					if(Left.m_SortTier != Right.m_SortTier)
						return Left.m_SortTier < Right.m_SortTier;
					return str_comp_nocase(Left.m_Name.c_str(), Right.m_Name.c_str()) < 0;
				});
			}
		}
	}

private:
	std::string BuildGhost(const SCandidate &Candidate) const
	{
		const std::string Replacement = CandidateReplacement(Candidate);

		if(m_Source == ESource::SERVER)
		{
			const char *pEnd = nullptr;
			const int Rank = QmChatCommandContext::MatchUtf8Rank(Replacement.c_str(), m_Input.c_str(), &pEnd);
			if(Rank <= 1 && pEnd != nullptr && *pEnd != '\0')
				return std::string(pEnd);
			return {};
		}

		if(m_Source == ESource::ARGUMENT)
		{
			const char *pRawTyped = m_Input.c_str() + m_ReplaceStart;
			const char *pEnd = nullptr;
			const int EncodedRank = QmChatCommandContext::MatchUtf8Rank(Replacement.c_str(), pRawTyped, &pEnd);
			if(EncodedRank <= 1 && pEnd != nullptr && *pEnd != '\0')
				return std::string(pEnd);

			// 未加引号输入带空格玩家名前缀时，行内预览续接裸名称，接受后自动补齐引号。
			if(!m_ArgQuoted && !Candidate.m_Name.empty())
			{
				const char *pDisplayEnd = nullptr;
				const int DisplayRank = QmChatCommandContext::MatchUtf8Rank(Candidate.m_Name.c_str(), m_MatchPrefix.c_str(), &pDisplayEnd);
				if(DisplayRank <= 1 && pDisplayEnd != nullptr)
				{
					std::string Tail(pDisplayEnd);
					if(ShouldAppendSpace(Candidate))
						Tail += ' ';
					return Tail;
				}
			}
		}

		return {};
	}

public:
	// 按键选择变化时才重新计算后缀。每次借用前仍校验正文、光标和历史导航状态。
	const std::string &GhostText(const char *pInput, size_t Cursor, bool HistoryNavigationActive = false) const
	{
		static const std::string s_Empty;
		if(HistoryNavigationActive || !MatchesInput(pInput, Cursor) || Cursor != m_Input.size())
			return s_Empty;
		if(m_Input.empty())
			return m_EmptyGhostText;
		if(m_vCandidates.empty())
			return s_Empty;
		const int ActiveIndex = m_Selected >= 0 ? m_Selected : 0;
		if(m_GhostIndex != ActiveIndex)
		{
			m_GhostText = BuildGhost(Candidate(ActiveIndex));
			m_GhostIndex = ActiveIndex;
		}
		return m_GhostText;
	}

	// Tab 一键接受：有键盘选中项则接受选中项，否则接受置顶候选或空输入框私信灰字。
	bool AcceptCompletion(const char *pInput, size_t Cursor, std::string &Completion, size_t &NewCursor, bool HistoryNavigationActive = false)
	{
		Completion.clear();
		if(HistoryNavigationActive || !MatchesInput(pInput, Cursor))
			return false;
		if(m_Input.empty() && Cursor == 0 && !m_EmptyGhostText.empty())
		{
			Completion = m_EmptyGhostText;
			NewCursor = Completion.size();
			ResetActiveState();
			return true;
		}
		if(m_vCandidates.empty())
			return false;
		const int Index = m_Selected >= 0 ? m_Selected : 0;
		return Complete(Index, pInput, Cursor, Completion, NewCursor);
	}

	// 右方向键接受：仅当行内确有可见灰字时才接管，避免影响正常光标右移。
	bool AcceptGhost(const char *pInput, size_t Cursor, std::string &Completion, size_t &NewCursor, bool HistoryNavigationActive = false)
	{
		Completion.clear();
		if(GhostText(pInput, Cursor, HistoryNavigationActive).empty())
			return false;
		return AcceptCompletion(pInput, Cursor, Completion, NewCursor, HistoryNavigationActive);
	}

	void SetLayout(float X, float Bottom, float Width, float AvailableHeight, float FontSize, float ScreenLeft, float ScreenRight)
	{
		m_Layout = {};
		if(!m_Valid || m_vCandidates.empty() || Width < 60.0f || ScreenRight <= ScreenLeft)
			return;
		const float NameFontSize = FontSize * UI_SCALE;
		const float DetailFontSize = NameFontSize * 0.72f;
		const float RowHeight = ROW_PADDING_Y * 2.0f + NameFontSize + DetailFontSize + ROW_LINE_GAP + 2.0f * UI_SCALE;
		const float HeaderFontSize = NameFontSize * 1.15f;
		const float LayoutScale = NameFontSize / ui_token::font::BODY;
		const float PanelPaddingY = ui_token::chat::command_hud::PANEL_PADDING_Y * LayoutScale;
		const float HeaderHeight = PanelPaddingY + HeaderFontSize + ui_token::chat::command_hud::HEADER_GAP * LayoutScale;
		const float FooterFontSize = NameFontSize * ui_token::chat::command_hud::FOOTER_FONT_RATIO;
		const float FooterHeight = ui_token::chat::command_hud::FOOTER_GAP * LayoutScale + FooterFontSize + PanelPaddingY;
		const int AvailableRows = std::max(0, (int)std::floor((AvailableHeight - HeaderHeight - FooterHeight) / RowHeight));
		const int VisibleRows = std::min({6, (int)m_vCandidates.size(), AvailableRows});
		if(VisibleRows == 0)
			return;
		const float Height = HeaderHeight + VisibleRows * RowHeight + FooterHeight;
		const float PanelWidth = std::min(Width * UI_SCALE, ScreenRight - ScreenLeft);
		// 面板占满可用宽度时，浮点舍入可能让最右位置落到左边界左侧。
		const float RightmostX = std::max(ScreenLeft, ScreenRight - PanelWidth);
		m_Layout = {std::clamp(X, ScreenLeft, RightmostX), Bottom - Height, PanelWidth, Height, HeaderHeight, RowHeight, NameFontSize, HeaderFontSize, DetailFontSize, VisibleRows, FooterHeight};
		m_Offset = std::clamp(m_Offset, 0, (int)m_vCandidates.size() - VisibleRows);
		KeepSelectionVisible();
	}

	void SetInputTransform(float OffsetX, float OffsetY, float Scale)
	{
		m_InputOffsetX = OffsetX;
		m_InputOffsetY = OffsetY;
		m_InputScale = Scale > 0.0f ? Scale : 1.0f;
	}

	bool Contains(float X, float Y) const
	{
		X = (X - m_InputOffsetX) / m_InputScale;
		Y = (Y - m_InputOffsetY) / m_InputScale;
		return m_Layout.m_VisibleRows > 0 && X >= m_Layout.m_X && X < m_Layout.m_X + m_Layout.m_W && Y >= m_Layout.m_Y && Y < m_Layout.m_Y + m_Layout.m_H;
	}

	int HoveredRow(float X, float Y) const
	{
		if(!Contains(X, Y))
			return -1;
		Y = (Y - m_InputOffsetY) / m_InputScale - m_Layout.m_Y - m_Layout.m_HeaderHeight;
		const float RowsHeight = m_Layout.m_VisibleRows * m_Layout.m_RowHeight;
		if(Y < 0.0f || Y >= RowsHeight)
			return -1;
		return m_Offset + std::min(m_Layout.m_VisibleRows - 1, (int)(Y / m_Layout.m_RowHeight));
	}

	bool Scroll(float X, float Y, int Direction, const char *pInput, size_t Cursor)
	{
		if(!MatchesInput(pInput, Cursor) || !Contains(X, Y))
			return false;
		m_Offset = std::clamp(m_Offset + Direction, 0, std::max(0, (int)m_vCandidates.size() - m_Layout.m_VisibleRows));
		m_PressedRow = -1;
		m_Selected = -1;
		return true;
	}

	bool MoveSelection(int Direction, const char *pInput, size_t Cursor, bool HistoryNavigationActive = false)
	{
		// 从历史回填的命令或表情仍可显示候选，上下键继续交给历史浏览。
		if(HistoryNavigationActive || !MatchesInput(pInput, Cursor) || m_vCandidates.empty() || Direction == 0)
			return false;
		if(m_Selected < 0)
			m_Selected = Direction > 0 ? 0 : Count() - 1;
		else
			m_Selected = (m_Selected + (Direction > 0 ? 1 : -1) + Count()) % Count();
		m_PressedRow = -1;
		KeepSelectionVisible();
		return true;
	}

	bool CompleteSelected(const char *pInput, size_t Cursor, std::string &Completion, size_t &NewCursor)
	{
		return Complete(m_Selected, pInput, Cursor, Completion, NewCursor);
	}

	bool Press(float X, float Y, const char *pInput, size_t Cursor)
	{
		m_PressedRow = -1;
		m_Selected = -1;
		if(!MatchesInput(pInput, Cursor) || !Contains(X, Y))
			return false;
		m_PressedRow = HoveredRow(X, Y);
		return true;
	}

	bool Release(float X, float Y, const char *pInput, size_t Cursor, std::string &Completion, size_t &NewCursor)
	{
		Completion.clear();
		const int PressedRow = m_PressedRow;
		m_PressedRow = -1;
		if(!MatchesInput(pInput, Cursor) || PressedRow < 0 || PressedRow != HoveredRow(X, Y))
			return false;
		return Complete(PressedRow, pInput, Cursor, Completion, NewCursor);
	}

	const char *HeaderLabelKey() const
	{
		if(m_Source == ESource::ARGUMENT)
		{
			if(m_ArgKind == QmChatCommandContext::EArgKind::PLAYER)
				return Localizable("Player completion");
			return Localizable("Parameter completion");
		}
		return Localizable("Command completion");
	}

	bool IsPressed() const { return m_PressedRow >= 0; }
	const std::string &MatchPrefix() const { return m_MatchPrefix; }
	bool MatchesSource(uint64_t CommandRevision) const { return m_CommandRevision == CommandRevision; }
	bool NeedsEmptyInputGhost() const { return m_Valid && m_CommandsEnabled && m_Input.empty() && m_Cursor == 0 && !m_HasSuppressedCompletion; }
	bool HasCandidates() const { return m_Valid && !m_vCandidates.empty(); }
	const std::string &ArgumentCommandName() const { return m_ArgCommandName; }
	QmChatCommandContext::EArgKind ArgumentKind() const { return m_ArgKind; }
	bool ArgumentExcludesLocal() const { return m_ArgExcludesLocal; }
	const SLayout &Layout() const { return m_Layout; }
	ESource Source() const { return m_Source; }
	int Offset() const { return m_Offset; }
	int Selected() const { return m_Selected; }
	int Count() const { return (int)m_vCandidates.size(); }
	const SCandidate &Candidate(int Index) const { return m_vCandidates[Index < (int)m_vOrder.size() ? m_vOrder[Index] : Index]; }
};

#endif
