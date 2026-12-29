/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "particles.h"

#include <base/math.h>

#include <engine/demo.h>
#include <engine/graphics.h>

#include <generated/client_data.h>

#include <game/client/components/qmclient/collision_position.h>
#include <game/client/components/qmclient/qm_glint.h>
#include <game/client/gameclient.h>

#include <algorithm>
#include <optional>
#include <type_traits>

CParticles::CParticles()
{
	CParticles::OnReset();
	m_RenderTrail.m_pParts = this;
	m_RenderTrailExtra.m_pParts = this;
	m_RenderExplosions.m_pParts = this;
	m_RenderExtra.m_pParts = this;
	m_RenderGeneral.m_pParts = this;
}

void CParticles::SetGroupActive(int Group, bool Active)
{
	switch(Group)
	{
	case GROUP_PROJECTILE_TRAIL: m_RenderTrail.SetRenderActive(Active); break;
	case GROUP_TRAIL_EXTRA: m_RenderTrailExtra.SetRenderActive(Active); break;
	case GROUP_EXPLOSIONS: m_RenderExplosions.SetRenderActive(Active); break;
	case GROUP_EXTRA: m_RenderExtra.SetRenderActive(Active); break;
	case GROUP_GENERAL: m_RenderGeneral.SetRenderActive(Active); break;
	}
}

void CParticles::OnReset()
{
	m_LastRenderTime = time_get();
	m_LastPreviewTime = 0;
	m_PreviewFrictionFraction = 0.0f;
	m_Pool.Reset();
	for(int Group = 0; Group < GROUP_PREVIEW_EXTRA; ++Group)
		SetGroupActive(Group, false);
}

bool CParticles::CanEmit() const
{
	if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
		return !DemoPlayer()->BaseInfo()->m_Paused;
	const auto *pInfo = GameClient()->m_Snap.m_pGameInfoObj;
	return !pInfo || !(pInfo->m_GameStateFlags & GAMESTATEFLAG_PAUSED);
}

bool CParticles::Add(int Group, CParticle *pPart, float TimePassed)
{
	if(Group < 0 || Group >= NUM_GROUPS || !pPart || !m_Pool.Available() ||
		!std::isfinite(TimePassed) || !pPart->CanMove(vec2(0.0f, 0.0f)) || (Group < GROUP_PREVIEW_EXTRA && !CanEmit()))
		return false;

	return Append(Group, *pPart, TimePassed);
}

bool CParticles::Append(int Group, const CParticle &Particle, float TimePassed)
{
	const bool WasEmpty = m_Pool.Empty(Group);
	if(!m_Pool.Append(Group, Particle, TimePassed))
		return false;
	if(WasEmpty)
		SetGroupActive(Group, true);
	return true;
}

void CParticles::Update(float TimePassed, int FirstGroup, int EndGroup, float &FrictionFraction)
{
	if(!std::isfinite(TimePassed) || TimePassed <= 0.0f)
		return;

	FrictionFraction += TimePassed;
	if(FrictionFraction > 2.0f)
		FrictionFraction = 0;

	int FrictionCount = 0;
	while(FrictionFraction > 0.05f)
	{
		++FrictionCount;
		FrictionFraction -= 0.05f;
	}

	if(m_Pool.Empty())
		return;

	const CCollision *pCollision = Collision();
	const bool QuadCollisionEnabled = pCollision->QmAxiomQuadCollisionEnabled();
	const float InverseTime = 1.0f / TimePassed;
	for(int Group = FirstGroup; Group < EndGroup; ++Group)
	{
		if(m_Pool.Empty(Group))
			continue;
		m_Pool.Update(Group, [&](qm_particles::SMotion &Particle, qm_particles::SSprite &Sprite) {
			const float NextLife = Particle.m_Life + TimePassed;
			if(Particle.m_Stationary && std::isfinite(InverseTime))
			{
				if(NextLife > Particle.m_LifeSpan)
					return false;
			}
			else
			{
				if(!std::isfinite(InverseTime))
					Particle.m_Stationary = false;
				Particle.m_Vel.y += Particle.m_Gravity * TimePassed;
				for(int f = 0; f < FrictionCount; ++f)
					Particle.m_Vel *= Particle.m_Friction;

				vec2 Vel = Particle.m_Vel * TimePassed;
				vec2 &Pos = Sprite.m_Info.m_Pos;
				const bool CanMove = CParticle::CanMoveFrom(Pos, Vel, Particle.m_Collides);
				// 即便此帧过期，可移动且启用碰撞的粒子也按原顺序消耗一次随机数。
				const float Elasticity = CanMove && Particle.m_Collides ? random_float(0.1f, 1.0f) : 0.0f;
				if(!CanMove || NextLife > Particle.m_LifeSpan)
					return false;
				if(Particle.m_Collides)
				{
					if(QuadCollisionEnabled && !QmCollision::CanQueryLine(Pos, Pos + Vel))
						return false;
					pCollision->MovePoint(&Pos, &Vel, Elasticity, nullptr);
				}
				else
					Pos += Vel;
				Particle.m_Vel = Vel * InverseTime;
			}
			Particle.m_Life = NextLife;
			Sprite.m_Info.m_Rotation += TimePassed * Particle.m_Rotspeed;
			Particle.UpdateSprite(Sprite);
			return true;
		});
		if(m_Pool.Empty(Group))
			SetGroupActive(Group, false);
	}
}

void CParticles::OnRender()
{
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;

	set_new_tick();
	const int64_t Now = time();
	Update((float)((Now - m_LastRenderTime) / (double)time_freq()) * GameClient()->GetAnimationPlaybackSpeed(), 0, GROUP_PREVIEW_EXTRA, m_FrictionFraction);
	m_LastRenderTime = Now;
}

void CParticles::UpdatePreview(bool Frozen, bool Katana)
{
	const int64_t Now = time_get();
	if(m_LastPreviewTime != 0)
		Update((float)((Now - m_LastPreviewTime) / (double)time_freq()), GROUP_PREVIEW_EXTRA, NUM_GROUPS, m_PreviewFrictionFraction);
	m_LastPreviewTime = Now;
	if(!Frozen)
		m_Pool.Clear(GROUP_PREVIEW_EXTRA);
	if(!Katana)
		m_Pool.Clear(GROUP_PREVIEW_GENERAL);
}

void CParticles::RenderPreview()
{
	RenderGroup(GROUP_PREVIEW_EXTRA);
	RenderGroup(GROUP_PREVIEW_GENERAL);
}

void CParticles::OnInit()
{
	Graphics()->QuadsSetRotation(0);
	Graphics()->SetColor(1.f, 1.f, 1.f, 1.f);

	// 所有粒子都有独立纹理，共享同一张满 UV 的单位四边形。
	m_ParticleQuadContainerIndex = Graphics()->CreateQuadContainer(false);
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	Graphics()->QuadContainerAddSprite(m_ParticleQuadContainerIndex, 1.f);
	Graphics()->QuadContainerUpload(m_ParticleQuadContainerIndex);
}

void CParticles::RenderGroup(int Group)
{
	if(m_Pool.Empty(Group))
		return;
	const bool Extra = Group == GROUP_EXTRA || Group == GROUP_TRAIL_EXTRA || Group == GROUP_PREVIEW_EXTRA;
	if(Extra ? !GameClient()->m_ExtrasSkin.m_Loaded : !GameClient()->m_ParticlesSkin.m_Loaded)
		return;

	IGraphics *pGraphics = Graphics();
	const auto *pTextures = Extra ? GameClient()->m_ExtrasSkin.m_aSpriteParticles : GameClient()->m_ParticlesSkin.m_aSpriteParticles;
	const int FirstSprite = Extra ? SPRITE_PART_SNOWFLAKE : SPRITE_PART_SLICE;
	// 粒子图集以 HIT01 结束，后面的 SPRITE_PART1 至 SPRITE_PART9 属于另一张游戏图集。
	const int LastSprite = Extra ? SPRITE_PART_SPARKLE : SPRITE_PART_HIT01;
	constexpr size_t Variants = SPRITE_PART_HIT01 - SPRITE_PART_SLICE + 1;
	static_assert(Variants == std::extent_v<decltype(GameClient()->m_ParticlesSkin.m_aSpriteParticles)>);
	const bool Buffered = pGraphics->IsQuadContainerBufferingEnabled();
	const bool ColoredInstances = Buffered && pGraphics->IsColoredSpriteBufferingEnabled();
	const bool Instanced = Buffered && (Group != GROUP_TRAIL_EXTRA || ColoredInstances);

	qm_particles::SView View;
	pGraphics->GetScreen(&View.m_Min.x, &View.m_Min.y, &View.m_Max.x, &View.m_Max.y);

	const auto Target = Extra ? qm_glint::EXTRAS : qm_glint::PARTICLES;
	const auto Settings = qm_glint::Style(g_Config, Target);
	const bool Shell = Settings.m_Enabled && Settings.m_Strength;
	const float Exposure = Settings.Blur() && Settings.m_Strength ?
		Settings.m_Exposure * 0.001f * (Group >= GROUP_PREVIEW_EXTRA ? 1.0f : GameClient()->GetAnimationPlaybackSpeed()) : 0.f;
	const bool Blur = Exposure > 0;
	// 每页只保留本视口的两个可见位集。每次进入先重建，避免小窗继承主视口的裁剪结果。
	const auto VisitSelected = [&](bool ShellPass, auto &&Draw) {
		m_Pool.VisitPages(Group, [&](const qm_particles::SPage &Page) {
			Page.m_Visible.Visit(ShellPass, [&](int Slot) {
				const auto &Sprite = Page.m_aSprites[Slot];
				Draw(Sprite.m_Spr - FirstSprite, Sprite.m_Info, Sprite.m_Color);
			});
		});
	};
	if(Blur || Shell)
	{
		static_assert(Variants >= SPRITE_PART_SPARKLE - SPRITE_PART_SNOWFLAKE + 1);
		const auto MakePose = [](const IGraphics::SRenderSpriteInfo &Info, float Alpha) {
			return material::SPose{Info.m_Pos, vec2(Info.m_Scale, Info.m_Scale), Info.m_Rotation, Alpha};
		};
		auto &Glint = GameClient()->m_Glint;
		const auto FirstPass = [&](auto &&Draw) {
			m_Pool.VisitPages(Group, [&](qm_particles::SPage &Page) {
				Page.m_Visible = {};
				Page.VisitVisible(View, Blur ? 4.f : 2.f, [&](int Slot, bool Body) {
					const auto &Sprite = Page.m_aSprites[Slot];
					if(Sprite.m_Spr < FirstSprite || Sprite.m_Spr > LastSprite)
						return;
					Page.m_Visible.Select(Slot, Body, Blur && Shell && (Body || View.Visible(Sprite.m_Info, 2.f)));
					Draw(Sprite.m_Spr - FirstSprite, Sprite.m_Info, Sprite.m_Color, Page.m_aMotion[Slot]);
				});
			});
		};
		if(Blur)
		{
			std::array<std::optional<material::STrailPass>, Variants> aTrails;
			material::CBatch Batch(*pGraphics);
			FirstPass([&](int Variant, const auto &Info, ColorRGBA Color, const auto &Motion) {
				if(Info.m_Scale > 0 && Color.a > 0)
				{
					auto &Pass = aTrails[Variant];
					if(!Pass)
						Pass = Glint.PrepareTrail(*pGraphics, Target, Variant, pTextures[Variant]);
					const float Dt = std::min(Motion.m_Life, Exposure);
					Pass->Draw(Batch, MakePose(Info, Color.a), Motion.m_Vel * Dt, Motion.m_Rotspeed * Dt, Color.WithAlpha(1));
				}
			});
		}
		if(Shell)
		{
			const double Time = Client()->GlobalTime();
			std::array<std::optional<material::SFillPass>, Variants> aFills;
			material::CBatch Batch(*pGraphics);
			const auto DrawShell = [&](int Variant, const auto &Info, ColorRGBA Color) {
				if(Info.m_Scale <= 0 || Color.a <= 0)
					return;
				auto &Pass = aFills[Variant];
				if(!Pass)
					Pass = Glint.PrepareShell(*pGraphics, Target, Variant, Time);
				Pass->Draw(Batch, MakePose(Info, Color.a));
			};
			if(Blur)
				VisitSelected(true, DrawShell);
			else
				FirstPass([&](int Variant, const auto &Info, ColorRGBA Color, const auto &) { DrawShell(Variant, Info, Color); });
		}
	}

	// 即使最新一页整页被剔除，也保留原有的首粒颜色状态。
	if(Instanced)
	{
		const auto &Newest = m_Pool.Newest(Group);
		if(!View.Visible(Newest.m_Info))
			pGraphics->SetColor(Newest.m_Color);
	}
	const auto VisitVisible = [&](auto &&Draw) {
		if(Blur || Shell)
		{
			VisitSelected(false, Draw);
			return;
		}
		m_Pool.VisitPages(Group, [&](const qm_particles::SPage &Page) {
			Page.VisitVisible(View, 1.f, [&](int Slot, bool) {
				const auto &Sprite = Page.m_aSprites[Slot];
				if(Sprite.m_Spr >= FirstSprite && Sprite.m_Spr <= LastSprite)
					Draw(Sprite.m_Spr - FirstSprite, Sprite.m_Info, Sprite.m_Color);
			});
		});
	};

	int Texture = -1;
	if(!Instanced)
	{
		// 无实例支持的后端，以及没有逐实例颜色的闪光拖尾，沿用顶点颜色与原旋转顺序。
		pGraphics->WrapClamp();
		VisitVisible([&](int Sprite, const IGraphics::SRenderSpriteInfo &Info, ColorRGBA Color) {
			if(Texture != Sprite)
			{
				if(Texture != -1)
					pGraphics->QuadsEnd();
				Texture = Sprite;
				pGraphics->TextureSet(pTextures[Texture]);
				pGraphics->QuadsBegin();
			}
			pGraphics->QuadsSetRotation(Info.m_Rotation);
			pGraphics->SetColor(Color);
			IGraphics::CQuadItem Item(Info.m_Pos.x, Info.m_Pos.y, Info.m_Scale, Info.m_Scale);
			pGraphics->QuadsDraw(&Item, 1);
		});
		if(Texture != -1)
			pGraphics->QuadsEnd();
		pGraphics->WrapNormal();
		return;
	}

	m_SpriteStream.Reset();
	VisitVisible([&](int Sprite, const IGraphics::SRenderSpriteInfo &Info, ColorRGBA Color) {
		m_SpriteStream.Add(*pGraphics, m_ParticleQuadContainerIndex, pTextures[Sprite], Info, Color);
	});
	m_SpriteStream.Flush(*pGraphics, m_ParticleQuadContainerIndex);
}
