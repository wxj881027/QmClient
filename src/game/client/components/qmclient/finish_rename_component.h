#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_FINISH_RENAME_COMPONENT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_FINISH_RENAME_COMPONENT_H

#include <engine/client/enums.h>
#include <engine/shared/protocol.h>

#include <game/client/component.h>

#include <cstdint>

// 终点附近临时改名：检测终点砖，发送紧急 ChangeInfo 并在超时/重试内保持 pending。
class CQmFinishRename : public CComponent
{
public:
	int Sizeof() const override { return sizeof(*this); }
	void OnUpdate() override;
	void OnStateChange(int NewState, int OldState) override;

	bool IsFinishRenamePending(int Dummy) const { return Dummy >= 0 && Dummy < NUM_DUMMIES && m_aFinishRenamePending[Dummy]; }

private:
	float m_FinishTextTimeout = 0.0f;
	bool m_aFinishRenamePending[NUM_DUMMIES] = {false, false};
	int m_aFinishRenameAttempts[NUM_DUMMIES] = {0, 0};
	int64_t m_aFinishRenamePendingSince[NUM_DUMMIES] = {0, 0};
	char m_aaFinishRenameTarget[NUM_DUMMIES][MAX_NAME_LENGTH] = {};
	void ResetFinishRenameState(int Dummy = -1);
	void DoFinishCheck();
};

#endif
