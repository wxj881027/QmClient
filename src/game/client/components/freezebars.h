#ifndef GAME_CLIENT_COMPONENTS_FREEZEBARS_H
#define GAME_CLIENT_COMPONENTS_FREEZEBARS_H
#include <base/vmath.h>

#include <game/client/component.h>

// 进度落在两端时，中段只需要一张贴图。窄片按原宽度裁切，空段水平镜像。
template<typename TDraw>
inline void DrawFreezeBarMiddle(float X, float Width, float EndWidth, float Progress, const TDraw &Draw)
{
	const float FullWidth = Width * Progress;
	const float EmptyWidth = Width - FullWidth;
	if(FullWidth != 0.0f)
		Draw(true, X, FullWidth, 0.0f, FullWidth <= EndWidth ? FullWidth / EndWidth : 1.0f);
	if(EmptyWidth != 0.0f)
		Draw(false, X + FullWidth, EmptyWidth, EmptyWidth <= EndWidth ? EmptyWidth / EndWidth : 1.0f, 0.0f);
}

class CFreezeBars : public CComponent
{
	void RenderFreezeBar(int ClientId);
	void RenderFreezeBarPos(float x, float y, float Width, float Height, float Progress, float Alpha = 1.0f);
	bool IsPlayerInfoAvailable(int ClientId) const;

public:
	int Sizeof() const override { return sizeof(*this); }
	void OnRender() override;

	// 在任意 Tee 位置画一根冻结进度条。查看模式的虚影回放没有服务器角色数据，
	// 但冻结段与进度是可从回放轨迹推出来的，复用同一套外观保持与实机一致。
	// Scale 用于设置页等缩放后的 Tee：世界坐标中的 64×16 条与 32 单位挂点
	// 必须随 Tee 尺寸一起缩放，否则会画得过大且离 Tee 过远。
	void RenderBarAt(vec2 TeePos, float Progress, float Alpha = 1.0f, float Scale = 1.0f);
};

#endif
