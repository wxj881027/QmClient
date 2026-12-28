/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_PARTICLES_H
#define GAME_CLIENT_COMPONENTS_PARTICLES_H
#include <base/color.h>
#include <base/vmath.h>

#include <engine/gfx/material.h>
#include <engine/graphics.h>

#include <game/client/component.h>
#include <game/client/components/qmclient/collision_position.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>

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

namespace qm_particles
{
	// 同一位置的爆发效果共用一次边界检查。暂停、满池和部分写入都不能改变后续随机序列。
	template<typename TGenerate, typename TAppend>
	int EmitBurst(vec2 Pos, int Count, int Available, TGenerate &&Generate, TAppend &&AppendParticle)
	{
		const int Accepted = Available > 0 && Count > 0 && CParticle::CanCollideAt(Pos) ? std::min(Available, Count) : 0;
		for(int i = 0; i < Count; ++i)
		{
			CParticle Particle;
			Particle.SetDefault();
			Generate(Particle);
			if(i < Accepted)
			{
				Particle.m_Pos = Pos;
				AppendParticle(Particle);
			}
		}
		return Accepted;
	}

	// 当前状态直接包含绘制所需的精灵。主视口与小窗只重新裁剪，不重复按寿命插值。
	struct SSprite
	{
		IGraphics::SRenderSpriteInfo m_Info;
		ColorRGBA m_Color;
		int m_Spr;
	};

	struct SMotion
	{
		vec2 m_Vel;
		float m_Life;
		float m_LifeSpan;
		float m_Rotspeed;
		float m_Gravity;
		float m_Friction;
		float m_StartSize;
		float m_EndSize;
		float m_StartAlpha;
		float m_EndAlpha;
		bool m_UseAlphaFading;
		bool m_Collides;
		bool m_Stationary;

		void UpdateSprite(SSprite &Sprite) const
		{
			const float Life = m_Life / m_LifeSpan;
			Sprite.m_Info.m_Scale = mix(m_StartSize, m_EndSize, Life);
			if(m_UseAlphaFading)
				Sprite.m_Color.a = mix(m_StartAlpha, m_EndAlpha, Life);
		}

		void Start(const CParticle &Particle, float TimePassed, SSprite &Sprite)
		{
			// 子弹和闪光轨迹原地变化尺寸，不经过碰撞，也不消耗碰撞随机数。
			const bool Stationary = !Particle.m_Collides && Particle.m_Vel == vec2(0, 0) &&
						Particle.m_Gravity == 0 && std::isfinite(Particle.m_Friction);
			*this = {Particle.m_Vel, TimePassed, Particle.m_LifeSpan, Particle.m_Rotspeed, Particle.m_Gravity, Particle.m_Friction,
				Particle.m_StartSize, Particle.m_EndSize, Particle.m_StartAlpha, Particle.m_EndAlpha, Particle.m_UseAlphaFading, Particle.m_Collides, Stationary};
			Sprite = {{Particle.m_Pos, 0.f, Particle.m_Rot}, Particle.m_Color, Particle.m_Spr};
			UpdateSprite(Sprite);
		}
	};

	struct SVisibleSlots
	{
		static constexpr int PAGE_SIZE = 32;
		uint32_t m_Body;
		uint32_t m_Shell;

		void Select(int Slot, bool Body, bool Shell)
		{
			const uint32_t Bit = uint32_t{1} << Slot;
			if(Body)
				m_Body |= Bit;
			if(Shell)
				m_Shell |= Bit;
		}

		template<typename TVisit>
		void Visit(bool Shell, TVisit &&VisitSlot) const
		{
			uint32_t Bits = Shell ? m_Shell : m_Body;
			while(Bits)
			{
				const int Slot = PAGE_SIZE - 1 - std::countl_zero(Bits);
				VisitSlot(Slot);
				Bits ^= uint32_t{1} << Slot;
			}
		}
	};
}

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
	template<typename TGenerate>
	int AddGeneralBurst(vec2 Pos, int Count, TGenerate &&Generate)
	{
		const int Available = CanEmit() ? MAX_PARTICLES - m_ActiveCount : 0;
		return qm_particles::EmitBurst(Pos, Count, Available, Generate, [&](const CParticle &Particle) {
			Append(GROUP_GENERAL, Particle, 0.f);
		});
	}

	void OnReset() override;
	void OnRender() override;
	void OnInit() override;
	void RenderGroup(int Group);
	void UpdatePreview(bool Frozen, bool Katana);
	void RenderPreview();

private:
	int m_ParticleQuadContainerIndex;

	static constexpr int MAX_PARTICLES = 1024 * 8;
	static constexpr int PAGE_SIZE = qm_particles::SVisibleSlots::PAGE_SIZE;
	// 每组仅首尾两页可能不满。额外页消化边界空位，所有组仍共用 8192 个名额。
	static constexpr int MAX_GROUP_PAGES = MAX_PARTICLES / PAGE_SIZE + 1;
	static constexpr int PAGE_COUNT = MAX_PARTICLES / PAGE_SIZE + 2 * NUM_GROUPS;

	struct SPage
	{
		qm_particles::SMotion m_aMotion[PAGE_SIZE];
		qm_particles::SSprite m_aSprites[PAGE_SIZE];
		qm_particles::SVisibleSlots m_Visible;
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
	bool CanEmit() const;
	void Append(int Group, const CParticle &Particle, float TimePassed);
	void SetGroupActive(int Group, bool Active);
	uint16_t m_aFreePages[PAGE_COUNT];
	int m_FreePageCount;
	int m_ActiveCount;

	// 同一粒子组可能在世界、HUD 和预览中依次渲染，提交接口同步拷走实例。
	material::CUnitSpriteStream m_SpriteStream;

	float m_FrictionFraction = 0.0f;
	float m_PreviewFrictionFraction = 0.0f;
	int64_t m_LastRenderTime = 0;
	int64_t m_LastPreviewTime = 0;

	void Update(float TimePassed, int FirstGroup, int EndGroup, float &FrictionFraction);
	void TrimFront(SGroup &Group, int NewBegin);
	template<typename TVisit>
	void VisitPages(const SGroup &Group, TVisit &&Visit);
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
