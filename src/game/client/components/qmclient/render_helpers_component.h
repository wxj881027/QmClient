#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_RENDER_HELPERS_COMPONENT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_RENDER_HELPERS_COMPONENT_H

#include <base/math.h>

#include <game/client/component.h>

// 客户端辅助绘制：屏幕中心线提示与伪造 CTF 旗帜。
class CQmRenderHelpers : public CComponent
{
public:
	int Sizeof() const override { return sizeof(*this); }
	void RenderCenterLines();
	void RenderCtfFlag(vec2 Pos, float Alpha, float Scale = 1.0f);
};

#endif
