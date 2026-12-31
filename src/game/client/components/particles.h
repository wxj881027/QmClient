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
#include <limits>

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
		m_Color = ColorRGBA(1, 1, 1, 1);
		m_Collides = true;
	}

	vec2 m_Pos;
	vec2 m_Vel;

	int m_Spr;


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
};

namespace qm_particles
{
	// 即时模式下，同贴图的无旋转粒子可以逐顶点着色。换贴图前由调用方提交。
	class CQuadBatch
	{
		IGraphics &m_Graphics;
		std::array<IGraphics::TQuadVertices, 48> m_aQuads;
		size_t m_Count = 0;
		ColorRGBA m_LastColor;

	public:
		explicit CQuadBatch(IGraphics &Graphics) :
			m_Graphics(Graphics) {}

		void Flush()
		{
			if(!m_Count)
				return;
			// QuadsDrawVertices 不改变绘制状态，保留末颗粒子的颜色和角度。
			m_Graphics.QuadsSetRotation(0.0f);
			m_Graphics.SetColor(m_LastColor);
			m_Graphics.QuadsDrawVertices({m_aQuads.data(), m_Count});
			m_Count = 0;
		}

		void Add(vec2 Pos, float Size, float Rotation, ColorRGBA Color)
		{
			if(Rotation != 0.0f)
			{
				Flush();
				m_Graphics.QuadsSetRotation(Rotation);
				m_Graphics.SetColor(Color);
				IGraphics::CQuadItem Quad(Pos.x, Pos.y, Size, Size);
				m_Graphics.QuadsDraw(&Quad, 1);
				return;
			}

			// 与 QuadsDraw 一样，先求左上角，再加宽高，保持浮点取整顺序。
			const float X = Pos.x - Size / 2;
			const float Y = Pos.y - Size / 2;
			const auto VertexColor = IGraphics::NormalizeColor(Color);
			auto &Quad = m_aQuads[m_Count++];
			Quad[0] = {{X, Y}, {0, 0}, VertexColor};
			Quad[1] = {{X + Size, Y}, {1, 0}, VertexColor};
			Quad[2] = {{X + Size, Y + Size}, {1, 1}, VertexColor};
			Quad[3] = {{X, Y + Size}, {0, 1}, VertexColor};
			m_LastColor = Color;
			if(m_Count == m_aQuads.size())
				Flush();
		}
	};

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
			VisitNewest(Shell ? m_Shell : m_Body, VisitSlot);
		}

		template<typename TVisit>
		static void VisitNewest(uint32_t Bits, TVisit &&VisitSlot)
		{
			while(Bits)
			{
				const int Slot = PAGE_SIZE - 1 - std::countl_zero(Bits);
				VisitSlot(Slot);
				Bits ^= uint32_t{1} << Slot;
			}
		}
	};

	struct SView
	{
		vec2 m_Min, m_Max;

		static float HalfSize(float Scale) { return (static_cast<float>(std::sqrt(2)) * Scale) / 2; }

		bool Visible(const IGraphics::SRenderSpriteInfo &Info, float Factor = 1.f) const
		{
			const float Half = HalfSize(Info.m_Scale * Factor);
			return Info.m_Pos.x + Half >= m_Min.x && Info.m_Pos.x - Half <= m_Max.x &&
			       Info.m_Pos.y + Half >= m_Min.y && Info.m_Pos.y - Half <= m_Max.y;
		}
	};

	// 一页只发布中心范围和最大尺寸，主视口、小窗和各层的外扩倍数分别判断。
	struct SPageBounds
	{
		static constexpr float LIMIT = std::numeric_limits<float>::max();
		vec2 m_Min = vec2(LIMIT, LIMIT);
		vec2 m_Max = vec2(-LIMIT, -LIMIT);
		float m_MaxScale = 0.f;
		bool m_Valid = true;

		void Include(const IGraphics::SRenderSpriteInfo &Info)
		{
			// 带初始年龄的粒子可能已经超过寿命，负尺寸仍走逐粒的原始判定。
			if(!(Info.m_Scale >= 0.f) || !std::isfinite(Info.m_Pos.x) || !std::isfinite(Info.m_Pos.y))
				m_Valid = false;
			m_Min.x = std::min(m_Min.x, Info.m_Pos.x);
			m_Min.y = std::min(m_Min.y, Info.m_Pos.y);
			m_Max.x = std::max(m_Max.x, Info.m_Pos.x);
			m_Max.y = std::max(m_Max.y, Info.m_Pos.y);
			m_MaxScale = std::max(m_MaxScale, Info.m_Scale);
		}

		bool AllInside(const SView &View) const
		{
			return m_Valid && m_Min.x >= View.m_Min.x && m_Min.y >= View.m_Min.y &&
			       m_Max.x <= View.m_Max.x && m_Max.y <= View.m_Max.y;
		}

		bool Outside(const SView &View, float Factor) const
		{
			const float Half = SView::HalfSize(m_MaxScale * Factor);
			return m_Valid &&
			       (m_Max.x + Half < View.m_Min.x || m_Min.x - Half > View.m_Max.x ||
				       m_Max.y + Half < View.m_Min.y || m_Min.y - Half > View.m_Max.y);
		}
	};

	struct SPage
	{
		static constexpr int SIZE = SVisibleSlots::PAGE_SIZE;
		uint32_t m_Live;
		SPageBounds m_Bounds;
		SVisibleSlots m_Visible;
		SMotion m_aMotion[SIZE];
		SSprite m_aSprites[SIZE];

		void Publish(int Slot)
		{
			m_Live |= uint32_t{1} << Slot;
			m_Bounds.Include(m_aSprites[Slot].m_Info);
		}

		template<typename TVisit>
		void VisitVisible(const SView &View, float Factor, TVisit &&Visit) const
		{
			const bool Inside = m_Bounds.AllInside(View);
			if(!Inside && m_Bounds.Outside(View, Factor))
				return;
			SVisibleSlots::VisitNewest(m_Live, [&](int Slot) {
				const auto &Info = m_aSprites[Slot].m_Info;
				const bool Body = Inside || View.Visible(Info);
				if(Body || (Factor > 1.f && View.Visible(Info, Factor)))
					Visit(Slot, Body);
			});
		}
	};

	// 页按出生顺序排列，组内空洞只清位。追加耗尽空页时才按原顺序压实，
	// 避免每帧为一个较新的过期粒子搬动所有较老的运动参数和颜色。
	template<int TGroups, int TCapacity = 8192>
	class CParticlePool
	{
		// 每组压实后至多浪费一页，另留一轮追加空间。所有组共用原来的名额。
		static constexpr int PAGE_COUNT = (TCapacity + SPage::SIZE - 1) / SPage::SIZE + 2 * TGroups;
		static_assert(TGroups > 0 && TCapacity > 0 && PAGE_COUNT <= std::numeric_limits<uint16_t>::max());

		struct SGroup
		{
			int m_Count;
			std::array<uint16_t, PAGE_COUNT> m_aIds;
		};
		SPage m_aPages[PAGE_COUNT];
		SGroup m_aGroups[TGroups];
		uint16_t m_aFreePages[PAGE_COUNT];
		int m_FreePageCount;
		int m_ActiveCount;

		SPage &Last(const SGroup &Group) { return m_aPages[Group.m_aIds[Group.m_Count - 1]]; }

		void ReleaseAfter(SGroup &Group, int Count)
		{
			while(Group.m_Count > Count)
				m_aFreePages[m_FreePageCount++] = Group.m_aIds[--Group.m_Count];
		}

		void Compact()
		{
			for(auto &Group : m_aGroups)
			{
				// 单页组无法归还整页。密集前缀也无需重算边界或重写槽位。
				if(Group.m_Count < 2)
					continue;
				int Write = 0;
				for(int i = 0; i < Group.m_Count; ++i)
				{
					auto &Source = m_aPages[Group.m_aIds[i]];
					// 写入位置永远不超过当前读取位置。同页覆盖前先取出旧位集。
					uint32_t Bits = Source.m_Live;
					if(Write == i * SPage::SIZE && Bits == std::numeric_limits<uint32_t>::max())
					{
						Write += SPage::SIZE;
						continue;
					}
					while(Bits)
					{
						const int Slot = std::countr_zero(Bits);
						Bits &= Bits - 1;
						auto &Dest = m_aPages[Group.m_aIds[Write / SPage::SIZE]];
						const int To = Write++ % SPage::SIZE;
						if(To == 0)
						{
							Dest.m_Live = 0;
							Dest.m_Bounds = {};
						}
						if(&Source != &Dest || Slot != To)
						{
							Dest.m_aMotion[To] = Source.m_aMotion[Slot];
							Dest.m_aSprites[To] = Source.m_aSprites[Slot];
						}
						Dest.Publish(To);
					}
				}
				ReleaseAfter(Group, (Write + SPage::SIZE - 1) / SPage::SIZE);
			}
		}

	public:
		CParticlePool() { Reset(); }

		void Reset()
		{
			m_ActiveCount = 0;
			m_FreePageCount = PAGE_COUNT;
			for(int i = 0; i < PAGE_COUNT; ++i)
				m_aFreePages[i] = static_cast<uint16_t>(PAGE_COUNT - 1 - i);
			for(auto &Group : m_aGroups)
				Group.m_Count = 0;
		}

		int Available() const { return TCapacity - m_ActiveCount; }
		bool Empty() const { return !m_ActiveCount; }
		bool Empty(int Group) const { return m_aGroups[Group].m_Count == 0; }

		void Clear(int Group)
		{
			auto &Active = m_aGroups[Group];
			for(int i = 0; i < Active.m_Count; ++i)
				m_ActiveCount -= std::popcount(m_aPages[Active.m_aIds[i]].m_Live);
			ReleaseAfter(Active, 0);
		}

		bool Append(int Group, const CParticle &Particle, float TimePassed)
		{
			if(!Available())
				return false;
			auto &Active = m_aGroups[Group];
			const auto NextSlot = [&]() -> int {
				return Empty(Group) ? SPage::SIZE : std::bit_width(Last(Active).m_Live);
			};
			int Slot = NextSlot();
			if(Slot == SPage::SIZE && !m_FreePageCount)
			{
				Compact();
				Slot = NextSlot();
			}
			if(Slot == SPage::SIZE)
			{
				Active.m_aIds[Active.m_Count++] = m_aFreePages[--m_FreePageCount];
				auto &Page = Last(Active);
				Page.m_Live = 0;
				Page.m_Bounds = {};
				Slot = 0;
			}
			auto &Page = Last(Active);
			Page.m_aMotion[Slot].Start(Particle, TimePassed, Page.m_aSprites[Slot]);
			Page.Publish(Slot);
			++m_ActiveCount;
			return true;
		}

		template<typename TUpdate>
		void Update(int Group, TUpdate &&Advance)
		{
			auto &Active = m_aGroups[Group];
			int First = Active.m_Count;
			for(int i = Active.m_Count - 1; i >= 0; --i)
			{
				const uint16_t Id = Active.m_aIds[i];
				auto &Page = m_aPages[Id];
				Page.m_Bounds = {};
				SVisibleSlots::VisitNewest(Page.m_Live, [&](int Slot) {
					if(Advance(Page.m_aMotion[Slot], Page.m_aSprites[Slot]))
						Page.m_Bounds.Include(Page.m_aSprites[Slot].m_Info);
					else
					{
						Page.m_Live &= ~(uint32_t{1} << Slot);
						--m_ActiveCount;
					}
				});
				if(Page.m_Live)
					Active.m_aIds[--First] = Id;
				else
					m_aFreePages[m_FreePageCount++] = Id;
			}
			if(First)
			{
				auto &Ids = Active.m_aIds;
				std::move(Ids.begin() + First, Ids.begin() + Active.m_Count, Ids.begin());
				Active.m_Count -= First;
			}
		}

		const SSprite &Newest(int Group)
		{
			const auto &Page = Last(m_aGroups[Group]);
			return Page.m_aSprites[std::bit_width(Page.m_Live) - 1];
		}

		template<typename TVisit>
		void VisitPages(int Group, TVisit &&Visit)
		{
			const auto &Active = m_aGroups[Group];
			for(int i = Active.m_Count - 1; i >= 0; --i)
				Visit(m_aPages[Active.m_aIds[i]]);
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
		const int Available = CanEmit() ? m_Pool.Available() : 0;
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

	qm_particles::CParticlePool<NUM_GROUPS> m_Pool;
	bool CanEmit() const;
	bool Append(int Group, const CParticle &Particle, float TimePassed);
	void SetGroupActive(int Group, bool Active);

	// 同一粒子组可能在世界、HUD 和预览中依次渲染，提交接口同步拷走实例。
	material::CUnitSpriteStream m_SpriteStream;

	float m_FrictionFraction = 0.0f;
	float m_PreviewFrictionFraction = 0.0f;
	int64_t m_LastPreviewTime = 0;

	void Update(float TimePassed, int FirstGroup, int EndGroup, float &FrictionFraction);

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
