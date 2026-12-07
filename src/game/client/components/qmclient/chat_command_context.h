#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_COMMAND_CONTEXT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_COMMAND_CONTEXT_H

#include <base/str.h>
#include <engine/shared/protocol.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace QmChatCommandContext
{
	// 待回复私信在空输入框轻提示的有效时长（秒）；超时后仅隐去空框灰字，/ 与 /w 仍保留历史置顶。
	constexpr int64_t PENDING_WHISPER_TIMEOUT_SECONDS = 120;

	enum class EArgKind
	{
		NONE,
		PLAYER,
		ENUM,
		COMMAND,
	};

	struct SParamSpec
	{
		char m_Type = '\0';
		bool m_Optional = false;
		bool m_IsRest = false;
		EArgKind m_Kind = EArgKind::NONE;
		std::vector<std::string> m_vEnumValues;
	};

	struct SArgTokenContext
	{
		bool m_Valid = false;
		std::string m_CommandName;
		size_t m_CommandEnd = 0;
		size_t m_ArgIndex = 0;
		size_t m_ReplaceStart = 0;
		size_t m_ReplaceEnd = 0;
		std::string m_Prefix;
		bool m_Quoted = false;
		bool m_IsRest = false;
	};

	struct SInteractionEntry
	{
		uint64_t m_WhisperRecvSeq = 0;
		uint64_t m_WhisperSendSeq = 0;
		uint64_t m_MentionSeq = 0;
		char m_aName[MAX_NAME_LENGTH] = "";
	};

	// 会话级聊天互动追踪器：记录最近私信与提及顺序，并在快照发现玩家离场时立即清理，
	// 避免新加入同一槽位的玩家继承旧私信上下文。
	class CInteractionTracker
	{
		std::array<SInteractionEntry, MAX_CLIENTS> m_aEntries{};
		uint64_t m_NextSeq = 1;
		uint64_t m_Revision = 1;
		int m_PendingWhisperClientId = -1;
		char m_aPendingWhisperName[MAX_NAME_LENGTH] = "";
		int64_t m_PendingWhisperTime = 0;
		uint64_t m_PendingWhisperSeq = 0;

		static bool ValidClientId(int ClientId)
		{
			return ClientId >= 0 && ClientId < MAX_CLIENTS;
		}

		void ClearPendingWhisper()
		{
			m_PendingWhisperClientId = -1;
			m_aPendingWhisperName[0] = '\0';
			m_PendingWhisperTime = 0;
			m_PendingWhisperSeq = 0;
		}

	public:
		void Reset()
		{
			m_aEntries = {};
			m_NextSeq = 1;
			ClearPendingWhisper();
			++m_Revision;
		}

		void RecordWhisperReceived(int ClientId, const char *pName, int64_t Now)
		{
			if(!ValidClientId(ClientId) || pName == nullptr || pName[0] == '\0')
				return;
			auto &Entry = m_aEntries[ClientId];
			Entry.m_WhisperRecvSeq = m_NextSeq++;
			str_copy(Entry.m_aName, pName);
			m_PendingWhisperClientId = ClientId;
			str_copy(m_aPendingWhisperName, pName);
			m_PendingWhisperTime = Now;
			m_PendingWhisperSeq = Entry.m_WhisperRecvSeq;
			++m_Revision;
		}

		void RecordWhisperSent(int ClientId, const char *pName)
		{
			if(ClientId < 0)
			{
				if(m_PendingWhisperClientId >= 0)
				{
					ClearPendingWhisper();
					++m_Revision;
				}
				return;
			}
			if(!ValidClientId(ClientId) || pName == nullptr || pName[0] == '\0')
				return;
			auto &Entry = m_aEntries[ClientId];
			Entry.m_WhisperSendSeq = m_NextSeq++;
			str_copy(Entry.m_aName, pName);
			if(m_PendingWhisperClientId == ClientId)
				ClearPendingWhisper();
			++m_Revision;
		}

		// 聊天框首次展示该条待回复私信后，在关闭聊天框时消费掉，第二次呼出不再主动提示。
		// 若聊天框关闭前又收到了更新的私信（序号不同），则保留新私信给下一次呼出。
		void ConsumePendingWhisper(uint64_t OfferedSeq)
		{
			if(OfferedSeq != 0 && m_PendingWhisperClientId >= 0 && m_PendingWhisperSeq == OfferedSeq)
			{
				ClearPendingWhisper();
				++m_Revision;
			}
		}

		uint64_t PendingWhisperSeq() const { return m_PendingWhisperSeq; }

		void RecordMention(int ClientId, const char *pName)
		{
			if(!ValidClientId(ClientId) || pName == nullptr || pName[0] == '\0')
				return;
			auto &Entry = m_aEntries[ClientId];
			Entry.m_MentionSeq = m_NextSeq++;
			str_copy(Entry.m_aName, pName);
			++m_Revision;
		}

		template<typename FIsActive>
		void PruneInactive(FIsActive &&IsActive)
		{
			bool Changed = false;
			for(int ClientId = 0; ClientId < MAX_CLIENTS; ++ClientId)
			{
				auto &Entry = m_aEntries[ClientId];
				const bool HasData = Entry.m_WhisperRecvSeq != 0 || Entry.m_WhisperSendSeq != 0 || Entry.m_MentionSeq != 0;
				const bool IsPending = m_PendingWhisperClientId == ClientId;
				if(!HasData && !IsPending)
					continue;
				if(!IsActive(ClientId))
				{
					Entry = {};
					if(IsPending)
						ClearPendingWhisper();
					Changed = true;
				}
			}
			if(Changed)
				++m_Revision;
		}

		template<typename FGetLiveName>
		int PendingWhisperClientId(int64_t Now, int64_t Freq, FGetLiveName &&GetLiveName) const
		{
			if(!ValidClientId(m_PendingWhisperClientId))
				return -1;
			if(Freq <= 0 || Now < m_PendingWhisperTime || (Now - m_PendingWhisperTime) > PENDING_WHISPER_TIMEOUT_SECONDS * Freq)
				return -1;
			const char *pLiveName = GetLiveName(m_PendingWhisperClientId);
			if(pLiveName == nullptr || pLiveName[0] == '\0')
				return -1;
			return m_PendingWhisperClientId;
		}

		template<typename FGetLiveName>
		int MostRecentWhisperPeer(FGetLiveName &&GetLiveName, bool *pOutReceivedLast = nullptr) const
		{
			int BestClientId = -1;
			uint64_t BestSeq = 0;
			bool BestRecv = false;
			for(int ClientId = 0; ClientId < MAX_CLIENTS; ++ClientId)
			{
				const auto &Entry = m_aEntries[ClientId];
				const uint64_t Seq = std::max(Entry.m_WhisperRecvSeq, Entry.m_WhisperSendSeq);
				if(Seq == 0)
					continue;
				const char *pLiveName = GetLiveName(ClientId);
				if(pLiveName == nullptr || pLiveName[0] == '\0')
					continue;
				const bool RecvLast = Entry.m_WhisperRecvSeq >= Entry.m_WhisperSendSeq;
				if(Seq > BestSeq || (Seq == BestSeq && RecvLast && !BestRecv))
				{
					BestSeq = Seq;
					BestClientId = ClientId;
					BestRecv = RecvLast;
				}
			}
			if(pOutReceivedLast != nullptr)
				*pOutReceivedLast = BestRecv;
			return BestClientId;
		}

		const SInteractionEntry &Entry(int ClientId) const
		{
			static constexpr SInteractionEntry EMPTY{};
			return ValidClientId(ClientId) ? m_aEntries[ClientId] : EMPTY;
		}

		uint64_t Revision() const { return m_Revision; }
	};

	inline bool NeedsQuoting(std::string_view Value)
	{
		if(Value.empty())
			return true;
		if(Value.front() == '"')
			return true;
		for(char Byte : Value)
		{
			if(Byte == ' ' || Byte == '\t' || Byte == '"')
				return true;
		}
		return false;
	}

	// 将玩家名按 DDNet 聊天命令语法编码：包含空格或双引号时自动加引号并转义 \" 与 \\。
	inline std::string FormatArgumentToken(std::string_view Value, bool ForceQuote = false)
	{
		if(!ForceQuote && !NeedsQuoting(Value))
			return std::string(Value);
		std::string Result;
		Result.reserve(Value.size() + 4);
		Result.push_back('"');
		for(char Byte : Value)
		{
			if(Byte == '"' || Byte == '\\')
				Result.push_back('\\');
			Result.push_back(Byte);
		}
		Result.push_back('"');
		return Result;
	}

	inline std::string FormatWhisperCommand(std::string_view CommandName, std::string_view PlayerName, bool TrailingSpace = true)
	{
		std::string Result;
		Result.reserve(CommandName.size() + PlayerName.size() + 6);
		Result.push_back('/');
		Result.append(CommandName);
		Result.push_back(' ');
		Result.append(FormatArgumentToken(PlayerName));
		if(TrailingSpace)
			Result.push_back(' ');
		return Result;
	}

	// 解析类似 'on'|'off'|'toggle' 或 '0'|'1' 的单引号枚举描述。
	inline bool ParseQuotedEnumValues(std::string_view Description, std::vector<std::string> &vOut)
	{
		vOut.clear();
		size_t Pos = 0;
		while(Pos < Description.size())
		{
			while(Pos < Description.size() && (Description[Pos] == ' ' || Description[Pos] == '\t'))
				++Pos;
			if(Pos >= Description.size() || Description[Pos] != '\'')
			{
				vOut.clear();
				return false;
			}
			++Pos;
			const size_t Start = Pos;
			while(Pos < Description.size() && Description[Pos] != '\'')
				++Pos;
			if(Pos >= Description.size() || Pos == Start)
			{
				vOut.clear();
				return false;
			}
			vOut.emplace_back(Description.substr(Start, Pos - Start));
			++Pos;
			while(Pos < Description.size() && (Description[Pos] == ' ' || Description[Pos] == '\t'))
				++Pos;
			if(Pos == Description.size())
				break;
			if(Description[Pos] != '|')
			{
				vOut.clear();
				return false;
			}
			++Pos;
		}
		return !vOut.empty();
	}

	inline bool DescriptionIndicatesPlayer(std::string_view Description)
	{
		if(Description.empty())
			return false;
		std::string Lower(Description);
		for(char &Byte : Lower)
		{
			if(Byte >= 'A' && Byte <= 'Z')
				Byte = static_cast<char>(Byte + ('a' - 'A'));
		}
		return Lower == "player" || Lower == "player name" || Lower == "name" ||
		       Lower == "victim" || Lower == "target" ||
		       Lower.find("player") != std::string::npos;
	}

	inline bool DescriptionIndicatesCommand(std::string_view Description)
	{
		if(Description.empty())
			return false;
		std::string Lower(Description);
		for(char &Byte : Lower)
		{
			if(Byte >= 'A' && Byte <= 'Z')
				Byte = static_cast<char>(Byte + ('a' - 'A'));
		}
		return Lower == "command" || Lower == "cmd";
	}

	inline bool DescriptionIndicatesEmote(std::string_view Description)
	{
		if(Description.empty())
			return false;
		std::string Lower(Description);
		for(char &Byte : Lower)
		{
			if(Byte >= 'A' && Byte <= 'Z')
				Byte = static_cast<char>(Byte + ('a' - 'A'));
		}
		return Lower == "emote" || Lower == "emote name";
	}

	inline const char *BuiltinFallbackParams(std::string_view CommandName)
	{
		const auto Is = [&](const char *pName) {
			return CommandName.size() == static_cast<size_t>(str_length(pName)) &&
			       str_comp_nocase_num(CommandName.data(), pName, static_cast<int>(CommandName.size())) == 0;
		};
		if(Is("w") || Is("whisper"))
			return "s[player name] r[message]";
		if(Is("c") || Is("converse"))
			return "r[message]";
		if(Is("invite") || Is("join"))
			return "r[player name]";
		if(Is("spec") || Is("pause") || Is("swap") || Is("tp") || Is("teleport") || Is("tc") || Is("telecursor") ||
			Is("rank") || Is("rankteam") || Is("teamrank") || Is("points") || Is("timecp") || Is("saytime"))
			return "?r[player name]";
		if(Is("top5team") || Is("teamtop5") || Is("times"))
			return "?s[player name] ?i[number]";
		if(Is("lock") || Is("dnd") || Is("whispers") || Is("practice") || Is("team0mode") ||
			Is("showall") || Is("specteam") || Is("ninjajetpack") || Is("invincible"))
			return "?i['0'|'1']";
		if(Is("showothers"))
			return "?i['0'|'1'|'2']";
		if(Is("eyeemote"))
			return "?s['on'|'off'|'toggle']";
		if(Is("timer"))
			return "?s['gametimer'|'broadcast'|'both'|'none'|'cycle']";
		if(Is("rescuemode"))
			return "?r['auto'|'manual']";
		if(Is("hitothers"))
			return "?s['all'|'hammer'|'shotgun'|'grenade'|'laser']";
		if(Is("emote"))
			return "?s[emote name] i[duration in seconds]";
		if(Is("help"))
			return "?r[command]";
		return nullptr;
	}

	inline bool CommandExcludesLocalPlayer(std::string_view CommandName)
	{
		const auto Is = [&](const char *pName) {
			return CommandName.size() == static_cast<size_t>(str_length(pName)) &&
			       str_comp_nocase_num(CommandName.data(), pName, static_cast<int>(CommandName.size())) == 0;
		};
		return Is("w") || Is("whisper") || Is("invite") || Is("join") || Is("swap") ||
		       Is("spec") || Is("tp") || Is("teleport") || Is("tc") || Is("telecursor") || Is("timecp");
	}

	// 将 DDNet 命令参数格式串（例如 "s[player name] r[message]" 或 "?i['0'|'1']"）解析为结构化参数表。
	inline std::vector<SParamSpec> ParseParamSpecs(std::string_view CommandName, const char *pServerParams)
	{
		std::vector<SParamSpec> vSpecs;
		const char *pParams = (pServerParams != nullptr && pServerParams[0] != '\0') ? pServerParams : BuiltinFallbackParams(CommandName);
		if(pParams == nullptr || pParams[0] == '\0')
			return vSpecs;

		const auto ParseFrom = [&](const char *pFormat, std::vector<SParamSpec> &vOut) {
			vOut.clear();
			const char *pCur = pFormat;
			while(*pCur != '\0')
			{
				while(*pCur != '\0' && str_isspace(*pCur))
					++pCur;
				if(*pCur == '\0')
					break;
				SParamSpec Spec;
				if(*pCur == '?')
				{
					Spec.m_Optional = true;
					++pCur;
				}
				if(*pCur == '\0')
					break;
				Spec.m_Type = *pCur++;
				Spec.m_IsRest = Spec.m_Type == 'r';
				std::string_view Description;
				if(*pCur == '[')
				{
					++pCur;
					const char *pDescStart = pCur;
					while(*pCur != '\0' && *pCur != ']')
						++pCur;
					Description = std::string_view(pDescStart, static_cast<size_t>(pCur - pDescStart));
					if(*pCur == ']')
						++pCur;
				}

				if(ParseQuotedEnumValues(Description, Spec.m_vEnumValues))
				{
					Spec.m_Kind = EArgKind::ENUM;
				}
				else if(DescriptionIndicatesEmote(Description))
				{
					Spec.m_Kind = EArgKind::ENUM;
					Spec.m_vEnumValues = {"normal", "pain", "happy", "surprise", "angry", "blink", "close"};
				}
				else if(Spec.m_Type == 'v' || DescriptionIndicatesPlayer(Description))
				{
					Spec.m_Kind = EArgKind::PLAYER;
				}
				else if(DescriptionIndicatesCommand(Description))
				{
					Spec.m_Kind = EArgKind::COMMAND;
				}

				vOut.push_back(std::move(Spec));
			}
		};

		ParseFrom(pParams, vSpecs);

		// 若服务端下发了简略格式（如无 [player name] 描述的 "s r"），用已知 DDNet 规格补充语义类型。
		if(pServerParams != nullptr && pServerParams[0] != '\0')
		{
			if(const char *pFallback = BuiltinFallbackParams(CommandName))
			{
				std::vector<SParamSpec> vFallback;
				ParseFrom(pFallback, vFallback);
				const size_t Limit = std::min(vSpecs.size(), vFallback.size());
				for(size_t i = 0; i < Limit; ++i)
				{
					if(vSpecs[i].m_Kind == EArgKind::NONE && vFallback[i].m_Kind != EArgKind::NONE)
					{
						vSpecs[i].m_Kind = vFallback[i].m_Kind;
						vSpecs[i].m_vEnumValues = vFallback[i].m_vEnumValues;
					}
				}
			}
		}

		return vSpecs;
	}

	inline bool HasRequiredNextArg(const std::vector<SParamSpec> &vSpecs, size_t ArgIndex)
	{
		return ArgIndex + 1 < vSpecs.size() && !vSpecs[ArgIndex + 1].m_Optional;
	}

	// 解析输入行中光标所在的参数槽位，支持引号与 \" / \\ 转义，也支持 r[...] 整段剩余参数。
	inline SArgTokenContext ParseArgumentAtCursor(std::string_view Input, size_t Cursor, const std::vector<SParamSpec> &vSpecs)
	{
		SArgTokenContext Context;
		if(Input.empty() || Input[0] != '/' || Cursor > Input.size())
			return Context;

		size_t CommandEnd = 1;
		while(CommandEnd < Input.size() && !str_isspace(Input[CommandEnd]))
			++CommandEnd;
		if(CommandEnd <= 1 || Cursor <= CommandEnd)
			return Context;

		Context.m_CommandName = std::string(Input.substr(1, CommandEnd - 1));
		Context.m_CommandEnd = CommandEnd;

		size_t Pos = CommandEnd;
		size_t ArgIndex = 0;
		while(true)
		{
			while(Pos < Input.size() && str_isspace(Input[Pos]))
				++Pos;

			const bool CurrentIsRest = ArgIndex < vSpecs.size() && vSpecs[ArgIndex].m_IsRest;

			// 光标落在当前参数槽位前的空白中，或落在行尾空槽位
			if(Cursor < Pos || (Cursor == Pos && Pos >= Input.size()))
			{
				Context.m_Valid = true;
				Context.m_ArgIndex = ArgIndex;
				Context.m_ReplaceStart = Cursor;
				Context.m_ReplaceEnd = Cursor;
				Context.m_Prefix.clear();
				Context.m_Quoted = false;
				Context.m_IsRest = CurrentIsRest;
				return Context;
			}

			if(Pos >= Input.size())
				return Context;

			const size_t TokenStart = Pos;
			if(Input[Pos] == '"')
			{
				// 引号包裹的参数（无论 s 还是 r 都支持双引号与转义）
				++Pos;
				std::string UnescapedBeforeCursor;
				while(Pos < Input.size())
				{
					if(Input[Pos] == '"')
					{
						++Pos;
						break;
					}
					if(Input[Pos] == '\\' && Pos + 1 < Input.size() && (Input[Pos + 1] == '\\' || Input[Pos + 1] == '"'))
					{
						if(Pos + 1 < Cursor)
							UnescapedBeforeCursor.push_back(Input[Pos + 1]);
						Pos += 2;
						continue;
					}
					if(Pos < Cursor)
						UnescapedBeforeCursor.push_back(Input[Pos]);
					++Pos;
				}
				const size_t TokenEnd = Pos;
				if(Cursor <= TokenEnd)
				{
					Context.m_Valid = true;
					Context.m_ArgIndex = ArgIndex;
					Context.m_ReplaceStart = TokenStart;
					Context.m_ReplaceEnd = TokenEnd;
					Context.m_Prefix = std::move(UnescapedBeforeCursor);
					Context.m_Quoted = true;
					Context.m_IsRest = CurrentIsRest;
					return Context;
				}
				++ArgIndex;
				continue;
			}

			if(CurrentIsRest)
			{
				// 未加引号的 r[...] 参数占据行尾剩余全部内容（允许带空格的玩家名）
				Context.m_Valid = true;
				Context.m_ArgIndex = ArgIndex;
				Context.m_ReplaceStart = TokenStart;
				Context.m_ReplaceEnd = Input.size();
				Context.m_Prefix = std::string(Input.substr(TokenStart, Cursor - TokenStart));
				Context.m_Quoted = false;
				Context.m_IsRest = true;
				return Context;
			}

			while(Pos < Input.size() && !str_isspace(Input[Pos]))
				++Pos;
			const size_t TokenEnd = Pos;
			if(Cursor <= TokenEnd)
			{
				Context.m_Valid = true;
				Context.m_ArgIndex = ArgIndex;
				Context.m_ReplaceStart = TokenStart;
				Context.m_ReplaceEnd = TokenEnd;
				Context.m_Prefix = std::string(Input.substr(TokenStart, Cursor - TokenStart));
				Context.m_Quoted = false;
				Context.m_IsRest = false;
				return Context;
			}
			++ArgIndex;
		}
	}

	// UTF-8 大小写无关匹配等级：0=精确匹配，1=前缀匹配，2=子串匹配，3=不匹配。
	inline int MatchUtf8Rank(const char *pCandidate, const char *pPrefix, const char **ppPrefixEnd = nullptr)
	{
		if(ppPrefixEnd != nullptr)
			*ppPrefixEnd = nullptr;
		if(pCandidate == nullptr || pCandidate[0] == '\0')
			return 3;
		if(pPrefix == nullptr || pPrefix[0] == '\0')
		{
			if(ppPrefixEnd != nullptr)
				*ppPrefixEnd = pCandidate;
			return 1;
		}
		if(str_utf8_comp_nocase(pCandidate, pPrefix) == 0)
		{
			if(ppPrefixEnd != nullptr)
				*ppPrefixEnd = pCandidate + str_length(pCandidate);
			return 0;
		}
		const char *pEnd = nullptr;
		const char *pFound = str_utf8_find_nocase(pCandidate, pPrefix, &pEnd);
		if(pFound == nullptr)
			return 3;
		if(pFound == pCandidate)
		{
			if(ppPrefixEnd != nullptr)
				*ppPrefixEnd = pEnd;
			return 1;
		}
		return 2;
	}
}

#endif
