#include "swap_countdown_component.h"

#include <base/str.h>

#include <engine/client.h>
#include <engine/shared/config.h>

#include <game/client/gameclient.h>

void CQmSwapCountdown::OnStateChange(int NewState, int OldState)
{
	if(NewState != IClient::STATE_ONLINE)
		ClearSwapCountdown();
}

void CQmSwapCountdown::HandleSwapCountdownMessage(const char *pText, int Dummy)
{
	if(Dummy < 0 || Dummy >= NUM_DUMMIES || pText == nullptr)
		return;

	ESwapCountdownMessageAction Action = ESwapCountdownMessageAction::None;
	ESwapCountdownMessageDirection Direction = ESwapCountdownMessageDirection::Incoming;
	char aCounterpart[MAX_NAME_LENGTH] = "";
	if(!ParseSwapCountdownMessage(pText, Action, Direction, aCounterpart, sizeof(aCounterpart)))
		return;

	if(Action == ESwapCountdownMessageAction::Start)
		StartSwapCountdown(Dummy, aCounterpart, Direction == ESwapCountdownMessageDirection::Outgoing);
	else if(Action == ESwapCountdownMessageAction::Cancel)
		m_aSwapCountdownTrackers[Dummy].Cancel(aCounterpart, Direction == ESwapCountdownMessageDirection::Outgoing);
	else if(Action == ESwapCountdownMessageAction::Complete)
	{
		char aFirst[MAX_NAME_LENGTH];
		char aSecond[MAX_NAME_LENGTH];
		if(!ParseSwapCompletionMessage(pText, aFirst, sizeof(aFirst), aSecond, sizeof(aSecond)))
			return;

		const int LocalClientId = GameClient()->m_aLocalIds[Dummy];
		const char *pLocalName = LocalClientId >= 0 && LocalClientId < MAX_CLIENTS ? GameClient()->m_aClients[LocalClientId].m_aName :
											     (Dummy == 0 ? g_Config.m_PlayerName : g_Config.m_ClDummyName);
		if(str_comp_nocase(aFirst, pLocalName) == 0)
			m_aSwapCountdownTrackers[Dummy].Remove(aSecond);
		else if(str_comp_nocase(aSecond, pLocalName) == 0)
			m_aSwapCountdownTrackers[Dummy].Remove(aFirst);
	}
}

void CQmSwapCountdown::StartSwapCountdown(int Dummy, const char *pCounterpart, bool Outgoing)
{
	if(Dummy < 0 || Dummy >= NUM_DUMMIES)
		return;

	m_aSwapCountdownTrackers[Dummy].Start(pCounterpart, Outgoing, Client()->GameTick(Dummy));
}

void CQmSwapCountdown::ClearSwapCountdown(int Dummy)
{
	if(Dummy < 0)
	{
		for(int i = 0; i < NUM_DUMMIES; ++i)
			ClearSwapCountdown(i);
		return;
	}
	if(Dummy >= NUM_DUMMIES)
		return;

	m_aSwapCountdownTrackers[Dummy].Clear();
}

bool CQmSwapCountdown::HasSwapCountdown(int Dummy) const
{
	if(Dummy >= 0 && Dummy < NUM_DUMMIES)
		return !m_aSwapCountdownTrackers[Dummy].Entries().empty();

	for(int i = 0; i < NUM_DUMMIES; ++i)
	{
		if(!m_aSwapCountdownTrackers[i].Entries().empty())
			return true;
	}
	return false;
}

const std::vector<SSwapCountdownState> &CQmSwapCountdown::GetSwapCountdowns(int Dummy) const
{
	static const std::vector<SSwapCountdownState> s_Empty;
	if(Dummy >= 0 && Dummy < NUM_DUMMIES)
		return m_aSwapCountdownTrackers[Dummy].Entries();
	return s_Empty;
}
