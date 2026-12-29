#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SWAP_COUNTDOWN_COMPONENT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SWAP_COUNTDOWN_COMPONENT_H

#include <engine/client/enums.h>
#include <engine/shared/protocol.h>

#include <game/client/component.h>
#include <game/client/components/tclient/swap_countdown_message.h>

#include <vector>

// 交换倒计时：从服务端聊天消息解析开始/取消/完成事件，按本地 tick 供 HUD 显示。
class CQmSwapCountdown : public CComponent
{
public:
	int Sizeof() const override { return sizeof(*this); }
	void OnStateChange(int NewState, int OldState) override;

	void HandleSwapCountdownMessage(const char *pText, int Dummy);
	void StartSwapCountdown(int Dummy, const char *pCounterpart, bool Outgoing);
	void ClearSwapCountdown(int Dummy = -1);
	bool HasSwapCountdown(int Dummy = -1) const;
	const std::vector<SSwapCountdownState> &GetSwapCountdowns(int Dummy) const;

private:
	CSwapCountdownTracker m_aSwapCountdownTrackers[NUM_DUMMIES];
};

#endif
