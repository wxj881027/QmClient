#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_FOCUS_MODE_COMPONENT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_FOCUS_MODE_COMPONENT_H

#include <game/client/component.h>
#include <game/client/components/qmclient/modes.h>

// 禅模式对实时 HUD/名字板配置的运行时覆盖。
class CQmFocusMode : public CComponent
{
public:
	int Sizeof() const override { return sizeof(*this); }
	void ApplyFocusModeEffects();

private:
	bool m_FocusModeStateKnown = false;
	bool m_PrevFocusModeActive = false;
	SQmFocusConfigOverrideState m_FocusHudOverrideState;
	SQmFocusConfigOverrideState m_FocusStatusBarOverrideState;
	SQmFocusConfigOverrideState m_FocusNamePlatesOverrideState;
	SQmFocusConfigOverrideState m_FocusNamePlatesOwnOverrideState;
	SQmFocusConfigOverrideState m_FocusNameplateShowScopeOverrideState;
	SQmFocusConfigOverrideState m_FocusNameplateCoordsOverrideState;
	SQmFocusConfigOverrideState m_FocusNameplateCoordsOwnOverrideState;
	SQmFocusConfigOverrideState m_FocusNameplateCoordXOverrideState;
	SQmFocusConfigOverrideState m_FocusNameplateCoordYOverrideState;
	SQmFocusConfigOverrideState m_FocusDirectionOverrideState;
};

#endif
