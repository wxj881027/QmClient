/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_DAMAGEIND_H
#define GAME_CLIENT_COMPONENTS_DAMAGEIND_H
#include <base/color.h>
#include <base/vmath.h>

#include <engine/shared/protocol.h>

#include <game/client/component.h>
#include <game/client/components/particles.h>

#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

struct SDamageIndItem
{
	vec2 m_Pos;
	vec2 m_Dir;
	float m_RemainingLife;
	float m_StartAngle;
	ColorRGBA m_Color;
	int m_FreezeStarClientId = -1;

	vec2 Position(float Scale) const
	{
		return mix(m_Pos + m_Dir * (75.0f * Scale), m_Pos, std::clamp((m_RemainingLife - 0.60f) / 0.15f, 0.0f, 1.0f));
	}

	ColorRGBA RenderColor(float Alpha) const
	{
		const float LifeAlpha = std::min(m_RemainingLife / 0.1f, 1.0f);
		return m_Color.WithMultipliedAlpha(LifeAlpha * Alpha);
	}

	float Rotation() const { return m_StartAngle + m_RemainingLife * 2.0f; }
};

class CDamageIndRenderer
{
	CParticleRenderBatch::TInstances m_aInstances;

public:
	void Draw(IGraphics &Graphics, int ContainerIndex, std::span<const SDamageIndItem> Items, const CScreenRect &ScreenRect, const float (&aFreezeAlpha)[MAX_CLIENTS])
	{
		if(Items.empty())
			return;

		// 伤害指示和冻结星星共用一张贴图。只合并相邻同色实例，不改变遮挡顺序。
		const bool Buffered = Graphics.IsQuadContainerBufferingEnabled();
		CParticleRenderBatch Batch(m_aInstances);
		const auto Submit = [&](int Sprite, ColorRGBA Color, IGraphics::SRenderSpriteInfo *pInstances, int Count) {
			Graphics.SetColor(Color);
			if(Count == 1)
			{
				Graphics.QuadsSetRotation(pInstances[0].m_Rotation);
				Graphics.RenderQuadContainerAsSprite(ContainerIndex, Sprite, pInstances[0].m_Pos.x, pInstances[0].m_Pos.y);
			}
			else
				Graphics.RenderQuadContainerAsSpriteMultiple(ContainerIndex, Sprite, Count, pInstances);
		};
		for(const auto &Item : Items)
		{
			const vec2 Pos = Item.Position(1.0f);
			if(!ScreenRect.Inside(Pos))
				continue;
			const float Alpha = Item.m_FreezeStarClientId >= 0 ? aFreezeAlpha[Item.m_FreezeStarClientId] : 1.0f;
			IGraphics::SRenderSpriteInfo Instance{Pos, 1.0f, Item.Rotation()};
			if(Buffered)
				Batch.Add(0, Item.RenderColor(Alpha), Instance, Submit);
			else
				Submit(0, Item.RenderColor(Alpha), &Instance, 1);
		}
		Batch.Flush(Submit);
	}
};

class CDamageInd : public CComponent
{
	using CItem = SDamageIndItem;

	enum
	{
		MAX_ITEMS = 1024,
	};

	std::vector<CItem> m_vItems;
	CDamageIndRenderer m_Renderer;
	int64_t m_aLastFreezeBurst[MAX_CLIENTS];
	float m_ExpandSize;
	int m_DamageIndQuadContainerIndex;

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
