#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_VOTE_AUTOMATION_COMPONENT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_VOTE_AUTOMATION_COMPONENT_H

#include <game/client/component.h>

// 自动地图投票与 0.7 投票发起人状态。
class CQmVoteAutomation : public CComponent
{
public:
	int Sizeof() const override { return sizeof(*this); }
	void OnReset() override { m_VoteCallerId = -1; }
	void SetVoteCallerId(int ClientId) { m_VoteCallerId = ClientId; }
	void OnMessage(int MsgType, void *pRawMsg) override;

private:
	int m_VoteCallerId = -1;
};

#endif
