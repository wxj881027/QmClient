#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_ASPECT_COMPONENT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_ASPECT_COMPONENT_H

#include <engine/shared/console.h>

#include <game/client/component.h>

// 画面宽高比覆盖：控制台配置触发延迟应用，demo 回放优先使用回放比例。
class CQmAspect : public CComponent
{
public:
	int Sizeof() const override { return sizeof(*this); }
	void OnConsoleInit() override;
	void OnStateChange(int NewState, int OldState) override;

	void QueueAspectApply();
	void SetForcedAspect();
	void ApplyPendingAspect();

private:
	bool m_QmAspectApplyPending = false;
};

#endif
