#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_AUTO_REPLY_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_AUTO_REPLY_H

#include <base/str.h>
#include <base/time.h>

#include <engine/shared/protocol.h>

#include <generated/protocol.h>

#include <array>
#include <cstdint>
#include <new>
#include <string>
#include <utility>

namespace qm_auto_reply
{
	enum class EKind
	{
		NONE,
		MUTED,
		AWAY,
	};

	// 只接受公屏里的整句邀请，允许末尾标点，不从讨论、拒绝或命令里截取「恰分」。
	inline bool IsQiaFenInvitation(int Team, const char *pMessage)
	{
		if(Team != 0 || !pMessage)
			return false;
		const char *pStart = str_utf8_skip_whitespaces(pMessage);
		if(!str_find(pStart, "恰"))
			return false;
		static constexpr const char *s_apInvitations[] = {
			"恰分", "恰分吗", "有人恰分吗", "有人要恰分吗", "谁要恰分",
			"恰的改名", "恰分的改名", "要恰的改名", "要恰分的改名",
			"想恰的改名", "想恰分的改名", "恰的加恰", "恰分的加恰",
			"恰的名字加恰", "恰分的名字加恰", "恰的名字后面加恰", "恰分的名字后面加恰"};
		const auto IsEnding = [](const char *pRest) {
			while(*pRest)
			{
				const int Codepoint = str_utf8_decode(&pRest);
				if(!str_utf8_isspace(Codepoint) && Codepoint != '?' && Codepoint != '!' && Codepoint != '.' &&
					Codepoint != 0xff1f && Codepoint != 0xff01 && Codepoint != 0x3002)
					return false;
			}
			return true;
		};
		for(const char *pInvitation : s_apInvitations)
		{
			const char *pRest = str_startswith(pStart, pInvitation);
			if(pRest && IsEnding(pRest))
				return true;
		}
		return false;
	}

	template<size_t Size>
	bool AppendQia(char (&aName)[Size])
	{
		constexpr char aSuffix[] = "恰";
		if(!aName[0] || str_endswith(aName, aSuffix) || str_length(aName) + sizeof(aSuffix) > Size)
			return false;
		str_append(aName, aSuffix);
		return true;
	}

	inline std::string Whisper(const char *pName, const char *pText, bool LongCommand = false)
	{
		if(!pName || !*pName || !pText || !*str_utf8_skip_whitespaces(pText))
			return {};
		std::string Result = LongCommand ? "/whisper \"" : "/w \"";
		for(const char *pCursor = pName; *pCursor; ++pCursor)
		{
			if(*pCursor == '\\' || *pCursor == '"')
				Result += '\\';
			Result += *pCursor;
		}
		return Result + "\" " + pText;
	}

	// 同一公屏消息只处理当前连接的一份；收到的私聊始终由来源连接处理。
	inline bool ShouldHandle(int Connection, int ActiveConnection, int Team, bool OwnMessage)
	{
		return Connection >= 0 && Connection < 2 && !OwnMessage &&
		       (Team == TEAM_WHISPER_RECV || ((Team == 0 || Team == 1) && Connection == ActiveConnection));
	}

	class CSendState
	{
		struct SReply
		{
			EKind m_Kind = EKind::NONE;
			std::string m_Identity;
			std::string m_Text;
		};
		std::array<std::array<SReply, MAX_CLIENTS>, 2> m_aReplies;
		int64_t m_LastSent = -1;
		int64_t m_LastQiaFen = -1;
		bool m_MutedEnabled = false;
		bool m_Away = false;

	public:
		// 换图或重连只清理会话状态，恰分的 600 秒冷却跨会话保留。
		void ResetSession()
		{
			m_aReplies = {};
			m_LastSent = -1;
			m_MutedEnabled = false;
			m_Away = false;
		}

		void UpdateStatus(bool MutedEnabled, bool Away)
		{
			if(m_MutedEnabled == MutedEnabled && m_Away == Away)
				return;
			m_MutedEnabled = MutedEnabled;
			m_Away = Away;
			for(auto &aConnection : m_aReplies)
				for(auto &Reply : aConnection)
					if((Reply.m_Kind == EKind::MUTED && !MutedEnabled) || (Reply.m_Kind == EKind::AWAY && !Away))
						Reply = {};
		}

		bool Ready(int64_t Now, int64_t Cooldown) const
		{
			return m_LastSent < 0 || (Now >= m_LastSent && Now - m_LastSent >= Cooldown);
		}

		template<typename F>
		bool TryQiaFen(int64_t Now, int64_t Cooldown, F &&Send)
		{
			if(!Ready(Now, Cooldown) || (m_LastQiaFen >= 0 && Now - m_LastQiaFen < 600 * time_freq()) || !Send())
				return false;
			m_LastSent = Now;
			m_LastQiaFen = Now;
			return true;
		}

		template<typename F>
		bool TrySend(int Connection, int Sender, const std::string &Identity, EKind Kind, const std::string &Text, int64_t Now, int64_t Cooldown, F &&Send)
		{
			if(Connection < 0 || Connection >= 2 || Sender < 0 || Sender >= MAX_CLIENTS || Text.empty() || !Ready(Now, Cooldown))
				return false;
			auto &Previous = m_aReplies[Connection][Sender];
			if(Previous.m_Kind == Kind && Previous.m_Identity == Identity && Previous.m_Text == Text)
				return false;
			SReply Candidate;
			try
			{
				Candidate = {Kind, Identity, Text};
			}
			catch(const std::bad_alloc &)
			{
				return false;
			}
			if(!Send())
				return false;
			m_LastSent = Now;
			Previous = std::move(Candidate);
			return true;
		}
	};
}

#endif
