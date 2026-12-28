/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_DAMAGEIND_H
#define GAME_CLIENT_COMPONENTS_DAMAGEIND_H
#include <base/color.h>
#include <base/vmath.h>

#include <engine/shared/protocol.h>

#include <game/client/client_scene.h>
#include <game/client/component.h>

#include <cstdint>
#include <vector>

class CDamageInd : public CComponent
{
	struct CItem
	{
		vec2 m_Pos;
		vec2 m_Dir;
		float m_RemainingLife;
		float m_StartAngle;
		ColorRGBA m_Color;
		int m_FreezeStarClientId = -1;
	};

	enum
	{
		MAX_ITEMS = 1024,
	};

	std::vector<CItem> m_vItems;
	CClientScene::CIds m_LastStars;
	int64_t m_aLastFreezeBurst[MAX_CLIENTS];
	float m_ExpandSize;
	int m_DamageIndQuadContainerIndex;

	vec2 ItemPosition(const CItem &Item, float Scale) const;
	void DrawItem(const CItem &Item, vec2 Pos, float Scale, float Alpha = 1.0f) const;
	void AppendFreezeStars(std::vector<CItem> &Items, vec2 Pos, int64_t BurstIndex, int Amount, int ClientId = -1) const;

public:
	CDamageInd();
	int Sizeof() const override { return sizeof(*this); }

	void Create(vec2 Pos, vec2 Dir, float Alpha);
	// 设置页预览：用同一套 CItem 生成与绘制逻辑，仅按 UI 尺寸缩放。
	void RenderFreezeStarsPreview(vec2 Pos, int64_t BurstIndex, int Amount, float TimeSinceBurst, float Alpha, float Scale = 1.0f) const;
	void OnReset() override;
	void OnRender() override;
	void OnInit() override;
};
#endif
