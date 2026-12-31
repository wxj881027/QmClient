#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_VOLLEYBALL_COMPONENT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_VOLLEYBALL_COMPONENT_H

#include <game/client/component.h>

// 排球地图特殊皮肤判定：标记深度冻结角色用于自定义球体外观。
class CQmVolleyball : public CComponent
{
	bool m_VolleyBallEnabled = false;

public:
	int Sizeof() const override { return sizeof(*this); }
	void UpdateVolleyball();
};

#endif
