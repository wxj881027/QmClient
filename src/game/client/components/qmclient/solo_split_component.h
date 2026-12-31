#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SOLO_SPLIT_COMPONENT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SOLO_SPLIT_COMPONENT_H

#include <engine/client/enums.h>
#include <engine/shared/console.h>

#include <game/client/component.h>
#include <game/client/components/qmclient/solo_split_state.h>

#include <array>

struct CNetMsg_Sv_Chat;

// 单刷模式：本体/分身一键分到不同 team，并处理自动锁队重试。
class CQmSoloSplit : public CComponent
{
public:
	int Sizeof() const override { return sizeof(*this); }
	void OnConsoleInit() override;
	void OnUpdate() override;
	void OnStateChange(int NewState, int OldState) override;
	void OnReset() override { CancelSoloSplit(); }

	void SoloSplitToggle();
	void SoloSplitEnter();
	void SoloSplitLeave();
	void CancelSoloSplit();
	bool IsSoloSplitPending() const { return m_SoloSplit.Pending(); }
	uint64_t SoloSplitLockRevision() const { return m_SoloSplitLockHints.Revision(); }
	bool IsSoloSplitTeamLocked(int Team) const { return m_SoloSplitLockHints.IsTeamLocked(Team); }
	// 由聊天消息确认 /lock 是否被服务端接受；保持原聊天入口调用顺序。
	void OnChatMessage(const CNetMsg_Sv_Chat *pMsg, int Connection);

private:
	static void ConSoloSplit(IConsole::IResult *pResult, void *pUserData);
	static void ConSoloSplitEnter(IConsole::IResult *pResult, void *pUserData);
	static void ConSoloSplitLeave(IConsole::IResult *pResult, void *pUserData);
	void SoloSplitStart(int Action);
	void SoloSplitUpdate();
	void ResetSoloSplitLockRetries();
	void ScheduleSoloSplitLockRetry(int Connection, int Team);
	void UpdateSoloSplitLockRetries();

	CQmSoloSplitState m_SoloSplit;
	CQmSoloSplitLockHints m_SoloSplitLockHints;
	std::array<int64_t, NUM_DUMMIES> m_aSoloSplitLockRetryAt = {};
	std::array<int, NUM_DUMMIES> m_aSoloSplitLockRetryAttempts = {};
};

#endif
