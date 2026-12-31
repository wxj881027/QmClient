/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_DAMAGEIND_H
#define GAME_CLIENT_COMPONENTS_DAMAGEIND_H
#include <base/color.h>
#include <base/vmath.h>

#include <engine/graphics.h>
#include <engine/shared/protocol.h>

#include <game/client/component.h>
#include <game/client_id_set.h>

#include <algorithm>
#include <array>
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

// 世界里的伤害和冻结星星、设置页预览共用同一组图层。仅剔除世界视口外的星星。
class CDamageIndBatch
{
	IGraphics &m_Graphics;
	int m_Container;
	IGraphics::CTextureHandle m_Texture;
	std::array<IGraphics::SSpriteLayer, 64> m_aLayers;
	size_t m_Count = 0;

public:
	CDamageIndBatch(IGraphics &Graphics, int Container, IGraphics::CTextureHandle Texture) :
		m_Graphics(Graphics), m_Container(Container), m_Texture(Texture) {}

	void Flush()
	{
		if(m_Count)
			m_Graphics.RenderSpriteLayers(m_Container, {m_aLayers.data(), m_Count});
		m_Count = 0;
	}

	void Add(const SDamageIndItem &Item, vec2 Position, float Scale, float Alpha)
	{
		m_aLayers[m_Count++] = {m_Texture, 0, Position, vec2(Scale, Scale), Item.RenderColor(Alpha), Item.Rotation()};
		if(m_Count == m_aLayers.size())
			Flush();
	}

	void DrawWorld(std::span<const SDamageIndItem> Items, const CScreenRect &Screen, const float (&aFreezeAlpha)[MAX_CLIENTS])
	{
		for(const auto &Item : Items)
		{
			const vec2 Pos = Item.Position(1.f);
			if(Screen.Inside(Pos))
				Add(Item, Pos, 1.f, Item.m_FreezeStarClientId >= 0 ? aFreezeAlpha[Item.m_FreezeStarClientId] : 1.f);
		}
		Flush();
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
	CClientIdSet m_LastStars;
	int64_t m_aLastFreezeBurst[MAX_CLIENTS];
	float m_ExpandSize;
	int m_DamageIndQuadContainerIndex;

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
