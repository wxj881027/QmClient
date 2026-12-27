#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_CLIENT_RUNTIME_COMPONENT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_CLIENT_RUNTIME_COMPONENT_H

#include <engine/client/enums.h>

#include <game/client/component.h>

// 客户端每帧更新阶段调度、tick 去重、快照联动与性能阶段日志。
class CQmClientRuntime : public CComponent
{
	int m_aLastGameplayLogicTick[NUM_DUMMIES] = {-1, -1};

public:
	int Sizeof() const override { return sizeof(*this); }
	void OnUpdate() override;
	void OnStateChange(int NewState, int OldState) override;
	void OnNewSnapshot() override;
};

#endif
