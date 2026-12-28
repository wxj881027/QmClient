/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_PARTICLES_H
#define GAME_CLIENT_COMPONENTS_PARTICLES_H
#include <base/color.h>
#include <base/vmath.h>

#include <engine/graphics.h>

#include <game/client/component.h>
#include <game/client/components/qmclient/collision_position.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

// particles
struct CParticle
{
	static bool CanCollideAt(vec2 Pos)
	{
		return QmCollision::CanRoundPosition(Pos);
	}

	static bool CanMoveFrom(vec2 Pos, vec2 Displacement, bool Collides)
	{
		const vec2 NextPos = Pos + Displacement;
		if(!std::isfinite(Pos.x) || !std::isfinite(Pos.y) ||
			!std::isfinite(Displacement.x) || !std::isfinite(Displacement.y) ||
			!std::isfinite(NextPos.x) || !std::isfinite(NextPos.y))
			return false;
		return !Collides || (CanCollideAt(Pos) && CanCollideAt(NextPos));
	}

	bool CanMove(vec2 Displacement) const
	{
		return CanMoveFrom(m_Pos, Displacement, m_Collides);
	}

	void SetDefault()
	{
		m_Pos = vec2(0, 0);
		m_Vel = vec2(0, 0);
		m_LifeSpan = 0;
		m_StartSize = 32;
		m_EndSize = 32;
		m_UseAlphaFading = false;
		m_StartAlpha = 1;
		m_EndAlpha = 1;
		m_Rot = 0;
		m_Rotspeed = 0;
		m_Gravity = 0;
		m_Friction = 0;
		m_FlowAffected = 1.0f;
		m_Color = ColorRGBA(1, 1, 1, 1);
		m_Collides = true;
	}

	vec2 m_Pos;
	vec2 m_Vel;

	int m_Spr;

	float m_FlowAffected;

	float m_LifeSpan;

	float m_StartSize;
	float m_EndSize;

	bool m_UseAlphaFading;
	float m_StartAlpha;
	float m_EndAlpha;

	float m_Rot;
	float m_Rotspeed;

	float m_Gravity;
	float m_Friction;

	ColorRGBA m_Color;

	bool m_Collides;

	// 保留发射参数的旧字段，活跃粒子的寿命和顺序由粒子池管理。
	float m_Life = 0.f;
	int m_PrevPart = -1;
	int m_NextPart = -1;
};

class CParticles : public CComponent
{
	friend class CGameClient;

public:
	enum
	{
		GROUP_PROJECTILE_TRAIL = 0,
		GROUP_TRAIL_EXTRA,
		GROUP_EXPLOSIONS,
		GROUP_EXTRA,
		GROUP_GENERAL,
		// 设置页冻结预览专用；只由 RenderPreview 在 UI 坐标系里绘制。
		GROUP_PREVIEW_EXTRA,
		GROUP_PREVIEW_GENERAL,
		NUM_GROUPS
	};

	CParticles();
	int Sizeof() const override { return sizeof(*this); }

	bool Add(int Group, CParticle *pPart, float TimePassed = 0.f);

	void OnReset() override;
	void OnRender() override;
	void OnInit() override;
	void RenderGroup(int Group);
	void UpdatePreview(bool Frozen, bool Katana);
	void RenderPreview();

private:
	int m_ParticleQuadContainerIndex;

	static constexpr int MAX_PARTICLES = 1024 * 8;
	static constexpr int PAGE_SIZE = 32;
	// 每组仅首尾两页可能不满。额外页消化边界空位，所有组仍共用 8192 个名额。
	static constexpr int MAX_GROUP_PAGES = MAX_PARTICLES / PAGE_SIZE + 1;
	static constexpr int PAGE_COUNT = MAX_PARTICLES / PAGE_SIZE + 2 * NUM_GROUPS;

	struct SMotion
	{
		vec2 m_Pos;
		vec2 m_Vel;
		float m_Life;
		float m_LifeSpan;
		float m_Rot;
		float m_Rotspeed;
		float m_Gravity;
		float m_Friction;
		bool m_Collides;
	};

	struct SAppearance
	{
		ColorRGBA m_Color;
		float m_StartSize;
		float m_EndSize;
		float m_StartAlpha;
		float m_EndAlpha;
		int m_Spr;
		bool m_UseAlphaFading;
	};

	struct SPage
	{
		SMotion m_aMotion[PAGE_SIZE];
		SAppearance m_aAppearance[PAGE_SIZE];
	};

	struct SGroup
	{
		// 页内从旧到新追加，更新与绘制都从最新粒子向前走。
		int m_Begin;
		int m_End;
		std::array<uint16_t, MAX_GROUP_PAGES> m_aPageIds;
	};

	SPage m_aPages[PAGE_COUNT];
	SGroup m_aGroups[NUM_GROUPS];
	void SetGroupActive(int Group, bool Active);
	uint16_t m_aFreePages[PAGE_COUNT];
	int m_FreePageCount;
	int m_ActiveCount;

	// 同一粒子组可能在世界、HUD 和预览中依次渲染，提交接口同步拷走实例。
	std::array<IGraphics::SRenderSpriteInfo, gs_GraphicsMaxParticlesRenderCount> m_aSprites;
	std::array<IGraphics::SColoredSprite, IGraphics::MAX_COLORED_SPRITES> m_aColoredSprites;

	// 仅多层特效组需要暂存后续通道，所有粒子组和视图共用同一段连续内存。
	struct SPreparedParticle
	{
		IGraphics::SRenderSpriteInfo m_Info;
		ColorRGBA m_Color;
		int m_Variant;
		bool m_Visible;
	};
	std::vector<SPreparedParticle> m_vPrepared;

	float m_FrictionFraction = 0.0f;
	float m_PreviewFrictionFraction = 0.0f;
	int64_t m_LastRenderTime = 0;
	int64_t m_LastPreviewTime = 0;

	void Update(float TimePassed, int FirstGroup, int EndGroup, float &FrictionFraction);
	void TrimFront(SGroup &Group, int NewBegin);
	template<typename TVisit>
	void VisitNewestFirst(const SGroup &Group, TVisit &&Visit);

	template<int TGROUP>
	class CRenderGroup : public COnDemandComponent
	{
	public:
		CParticles *m_pParts;
		using COnDemandComponent::SetRenderActive;
		int Sizeof() const override { return sizeof(*this); }
		void OnRender() override { m_pParts->RenderGroup(TGROUP); }
	};

	// behind players
	CRenderGroup<GROUP_PROJECTILE_TRAIL> m_RenderTrail;
	CRenderGroup<GROUP_TRAIL_EXTRA> m_RenderTrailExtra;
	// in front of players
	CRenderGroup<GROUP_EXPLOSIONS> m_RenderExplosions;
	CRenderGroup<GROUP_EXTRA> m_RenderExtra;
	CRenderGroup<GROUP_GENERAL> m_RenderGeneral;
};
#endif
