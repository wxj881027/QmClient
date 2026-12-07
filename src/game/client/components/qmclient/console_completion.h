#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_CONSOLE_COMPLETION_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_CONSOLE_COMPLETION_H

#include "console_syntax.h"

namespace QmConsoleSyntax
{
	bool Equal(std::string_view Left, std::string_view Right);
	bool StartsWith(std::string_view Text, std::string_view Prefix);
	void RankCandidates(std::vector<std::string> &vCandidates, std::string_view Prefix);
	std::string SuggestCommand(std::string_view Name, const std::vector<std::string> &vCommands);
	void CollectCandidates(SCompletion &Completion, const SSources &Sources, std::vector<std::string> vLiterals = {});

	struct SEdit
	{
		std::string m_Text;
		size_t m_Cursor;
	};

	std::optional<SEdit> ApplyCompletion(std::string_view Text, const SCompletion &Completion,
		std::string_view Candidate, const SSources &Sources, size_t Capacity, bool Final = true);

	class CCompletionCycle
	{
		std::optional<SCompletion> m_Original;
		int m_Selected = -1;
		bool m_AppliedPrefix = false;

	public:
		void Reset();
		int Selected() const { return m_Selected; }
		// 返回引用只为避免每帧复制候选列表；调用方传入的都是生命周期覆盖本次使用的左值。
		// NOLINTNEXTLINE(bugprone-return-const-ref-from-parameter)
		const SCompletion &Current(const SCompletion &Completion) const { return m_Original ? *m_Original : Completion; }
		std::optional<SEdit> Tab(std::string_view Text, const SCompletion &Completion, const SSources &Sources, size_t Capacity, bool Reverse);
	};

	struct SGhostInput
	{
		bool m_Searching = false;
		bool m_Hidden = false;
		bool m_HasSelection = false;
		bool m_Composing = false;
		bool m_Cycling = false;
	};

	std::string GhostText(std::string_view Text, size_t Cursor, const SCompletion &Completion, const SGhostInput &Input);
	std::optional<SEdit> AcceptGhost(std::string_view Text, size_t Cursor, const SCompletion &Completion,
		const SGhostInput &Input, const SSources &Sources, size_t Capacity);
}

#endif
