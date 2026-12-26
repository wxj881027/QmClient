#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_QM_HOOK_COLL_VISIBILITY_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_QM_HOOK_COLL_VISIBILITY_H

#include <base/vmath.h>

#include <game/mapitems.h>

#include <cstddef>

enum class EQmHookGuide
{
	HIDDEN,
	NORMAL,
	PRESSED,
};

// 一次玩家绘制共用同一份显示设置。Aim 来自快照或无玩家标记支持时的本地输入。
struct SQmHookCollDisplay
{
	int m_LocalId = -1;
	int m_CopyMovesId = -1;
	int m_Own = 0;
	int m_Other = 0;
	bool m_Manual = false;
	bool m_DemoPlayback = false;

	EQmHookGuide Resolve(int ClientId, bool Aim) const
	{
		const bool Local = ClientId == m_LocalId;
		const int Mode = Local ? m_Own : m_Other;
		// 复制操作的分身忽略服务端瞄准标记，回放时也不读取当前按键。
		if(ClientId == m_CopyMovesId)
			Aim = false;
		bool Active = Mode > 0 && (Local && !m_DemoPlayback ? m_Manual : Aim);
		if(ClientId == m_CopyMovesId && !m_DemoPlayback && m_Manual)
			Active = m_Other > 0;
		// 只有常驻模式区分按下色。按键显示模式仍使用普通颜色。
		if(Mode == 2)
			return Active ? EQmHookGuide::PRESSED : EQmHookGuide::NORMAL;
		return Active ? EQmHookGuide::NORMAL : EQmHookGuide::HIDDEN;
	}
};

// 只跳过不可能进入当前视口的提示线，不裁剪真实钩子或预测。
class CQmHookCollVisibility
{
	bool m_HasHookTeleport = true;
	bool m_HasLegacyHookTeleport = true;

public:
	void OnMapLoad(const CTeleTile *pTiles, size_t NumTiles)
	{
		m_HasHookTeleport = false;
		m_HasLegacyHookTeleport = false;
		if(!pTiles)
			return;
		for(size_t Index = 0; Index < NumTiles; ++Index)
		{
			if(pTiles[Index].m_Number == 0)
				continue;
			m_HasHookTeleport |= pTiles[Index].m_Type == TILE_TELEINHOOK;
			m_HasLegacyHookTeleport |= pTiles[Index].m_Type == TILE_TELEIN;
			if(m_HasHookTeleport && m_HasLegacyHookTeleport)
				break;
		}
	}

	bool MayReachView(vec2 Position, float HookLength, float HookFireSpeed, vec2 ScreenMin, vec2 ScreenMax, float LinePadding, bool LegacyTeleport) const
	{
		// 钩子可传送到远处，不能只根据发起者与视口的距离剔除。
		if(LegacyTeleport ? m_HasLegacyHookTeleport : m_HasHookTeleport)
			return true;

		// 分量按 1/256 量化会略增向量长度；1 + 1/128 包住两轴舍入误差。
		// 额外覆盖末次发射步长、玩家圆交点、位置舍入及线宽，不只看角色是否在屏幕内。
		const float MaxDirectionLength = 1.0f + 1.0f / 128.0f;
		const float Reach = (HookLength + HookFireSpeed) * MaxDirectionLength + 100.0f + LinePadding;
		return !(Position.x + Reach < ScreenMin.x || Position.x - Reach > ScreenMax.x ||
			 Position.y + Reach < ScreenMin.y || Position.y - Reach > ScreenMax.y);
	}
};

#endif
