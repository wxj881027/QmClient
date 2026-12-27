#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_PRACTICE_RESCUE_COMPONENT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_PRACTICE_RESCUE_COMPONENT_H

#include <game/client/component.h>
#include <game/client/components/qmclient/practice_rescue.h>

// 双人练习同时冻结后的自动 /r 救援观察。
class CQmPracticeRescue : public CComponent
{
public:
	int Sizeof() const override { return sizeof(*this); }
	void OnStateChange(int NewState, int OldState) override;

	void CheckDuoPracticeRescue();

private:
	CQmDuoPracticeRescue m_ServerDuoRescue;
};

#endif
