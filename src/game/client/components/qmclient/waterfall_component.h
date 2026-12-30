#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_WATERFALL_COMPONENT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_WATERFALL_COMPONENT_H

#include <engine/client/enums.h>

#include <game/client/component.h>

#include <cstdint>

// 落水表情提示：进入死亡格时按冷却发送配置的表情。
class CQmWaterFall : public CComponent
{
public:
	int Sizeof() const override { return sizeof(*this); }
	void OnStateChange(int NewState, int OldState) override;

	void CheckWaterFall();

private:
	bool m_aWasInDeath[NUM_DUMMIES] = {false, false};
	int64_t m_aLastWaterHeartTime[NUM_DUMMIES] = {0, 0};
};

#endif
