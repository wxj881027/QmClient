/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "particles.h"

#include <base/dbg.h>
#include <base/math.h>

#include <engine/demo.h>
#include <engine/graphics.h>

#include <generated/client_data.h>

#include <game/client/components/qmclient/collision_position.h>
#include <game/client/gameclient.h>

#include <cstring>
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

void CParticles::OnReset()
{
	m_LastRenderTime = time_get();
	m_LastPreviewTime = 0;
	m_PreviewFrictionFraction = 0.0f;
	// reset particles
	for(int i = 0; i < MAX_PARTICLES; i++)
	{
		m_aParticles[i].m_PrevPart = i - 1;
		m_aParticles[i].m_NextPart = i + 1;
	}

	m_aParticles[0].m_PrevPart = 0;
	m_aParticles[MAX_PARTICLES - 1].m_NextPart = -1;
	m_FirstFree = 0;

	std::fill(std::begin(m_aFirstPart), std::end(m_aFirstPart), -1);
}

bool CParticles::Add(int Group, CParticle *pPart, float TimePassed)
{
	if(!std::isfinite(TimePassed) || !pPart->CanMove(vec2(0.0f, 0.0f)))
		return false;

	if(Group < GROUP_PREVIEW_EXTRA && Client()->State() == IClient::STATE_DEMOPLAYBACK)
	{
		const IDemoPlayer::CInfo *pInfo = DemoPlayer()->BaseInfo();
		if(pInfo->m_Paused)
			return false;
	}
	else if(Group < GROUP_PREVIEW_EXTRA)
	{
		if(GameClient()->m_Snap.m_pGameInfoObj && GameClient()->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_PAUSED)
			return false;
	}

	if(m_FirstFree == -1)
		return false;

	// remove from the free list
	int Id = m_FirstFree;
	m_FirstFree = m_aParticles[Id].m_NextPart;
	if(m_FirstFree != -1)
		m_aParticles[m_FirstFree].m_PrevPart = -1;

	// 调用方只填写粒子参数，链表索引和当前寿命由这里初始化。
	static_assert(std::is_trivially_copyable_v<CParticle>);
	std::memcpy(&m_aParticles[Id], pPart, sizeof(*pPart));
	m_aParticles[Id].m_Life = TimePassed;

	// insert to the group list
	m_aParticles[Id].m_PrevPart = -1;
	m_aParticles[Id].m_NextPart = m_aFirstPart[Group];
	if(m_aFirstPart[Group] != -1)
		m_aParticles[m_aFirstPart[Group]].m_PrevPart = Id;
	m_aFirstPart[Group] = Id;
	return true;
}

void CParticles::Remove(int Group, int Id)
{
	CParticle &Particle = m_aParticles[Id];
	if(Particle.m_PrevPart != -1)
		m_aParticles[Particle.m_PrevPart].m_NextPart = Particle.m_NextPart;
	else
		m_aFirstPart[Group] = Particle.m_NextPart;
	if(Particle.m_NextPart != -1)
		m_aParticles[Particle.m_NextPart].m_PrevPart = Particle.m_PrevPart;

	if(m_FirstFree != -1)
		m_aParticles[m_FirstFree].m_PrevPart = Id;
	Particle.m_PrevPart = -1;
	Particle.m_NextPart = m_FirstFree;
	m_FirstFree = Id;
}

void CParticles::Update(float TimePassed, int FirstGroup, int EndGroup, float &FrictionFraction)
{
	if(!std::isfinite(TimePassed) || TimePassed <= 0.0f)
		return;

	FrictionFraction += TimePassed;

	if(FrictionFraction > 2.0f) // safety measure
		FrictionFraction = 0;

	int FrictionCount = 0;
	while(FrictionFraction > 0.05f)
	{
		FrictionCount++;
		FrictionFraction -= 0.05f;
	}

	const CCollision *pCollision = Collision();
	const bool QuadCollisionEnabled = pCollision->QmAxiomQuadCollisionEnabled();
	for(int Group = FirstGroup; Group < EndGroup; ++Group)
	{
		int i = m_aFirstPart[Group];
		while(i != -1)
		{
			int Next = m_aParticles[i].m_NextPart;
			m_aParticles[i].m_Vel.y += m_aParticles[i].m_Gravity * TimePassed;

			for(int f = 0; f < FrictionCount; f++) // apply friction
				m_aParticles[i].m_Vel *= m_aParticles[i].m_Friction;

			// move the point
			CParticle &Particle = m_aParticles[i];
			vec2 Vel = Particle.m_Vel * TimePassed;
			const bool CanMove = Particle.CanMove(Vel);
			const float NextLife = Particle.m_Life + TimePassed;
			const bool Expired = NextLife > Particle.m_LifeSpan;
			// 过期粒子跳过碰撞查询，保留同帧其余粒子的随机数顺序。
			const float Elasticity = CanMove && Particle.m_Collides ? random_float(0.1f, 1.0f) : 0.0f;
			// Axiom 四边形命中后，MovePoint 还会沿线段逐点查询图块。
			if(CanMove && !Expired &&
				(!Particle.m_Collides || !QuadCollisionEnabled || QmCollision::CanQueryLine(Particle.m_Pos, Particle.m_Pos + Vel)))
			{
				if(Particle.m_Collides)
				{
					pCollision->MovePoint(&Particle.m_Pos, &Vel, Elasticity, nullptr);
				}
				else
				{
					Particle.m_Pos += Vel;
				}
				Particle.m_Vel = Vel * (1.0f / TimePassed);
				Particle.m_Life = NextLife;
				Particle.m_Rot += TimePassed * Particle.m_Rotspeed;
			}
			else
			{
				Remove(Group, i);
			}

			i = Next;
		}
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
		while(m_aFirstPart[GROUP_PREVIEW_EXTRA] != -1)
			Remove(GROUP_PREVIEW_EXTRA, m_aFirstPart[GROUP_PREVIEW_EXTRA]);
	if(!Katana)
		while(m_aFirstPart[GROUP_PREVIEW_GENERAL] != -1)
			Remove(GROUP_PREVIEW_GENERAL, m_aFirstPart[GROUP_PREVIEW_GENERAL]);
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

	m_ParticleQuadContainerIndex = Graphics()->CreateQuadContainer(false);

	for(int i = 0; i <= (SPRITE_PART9 - SPRITE_PART_SLICE); ++i)
	{
		Graphics()->QuadsSetSubset(0, 0, 1, 1);
		Graphics()->QuadContainerAddSprite(m_ParticleQuadContainerIndex, 1.f);
	}
	Graphics()->QuadContainerUpload(m_ParticleQuadContainerIndex);

	m_ExtraParticleQuadContainerIndex = Graphics()->CreateQuadContainer(false);

	for(int i = 0; i <= (SPRITE_PART_SPARKLE - SPRITE_PART_SNOWFLAKE); ++i)
	{
		Graphics()->QuadsSetSubset(0, 0, 1, 1);
		Graphics()->QuadContainerAddSprite(m_ExtraParticleQuadContainerIndex, 1.f);
	}

	Graphics()->QuadContainerUpload(m_ExtraParticleQuadContainerIndex);
}

void CParticles::RenderGroup(int Group)
{
	if(m_aFirstPart[Group] == -1)
		return;
	const bool IsExtraGroup = Group == GROUP_EXTRA || Group == GROUP_TRAIL_EXTRA || Group == GROUP_PREVIEW_EXTRA;
	if((IsExtraGroup && !GameClient()->m_ExtrasSkin.m_Loaded) || (!IsExtraGroup && !GameClient()->m_ParticlesSkin.m_Loaded))
		return;
	IGraphics::CTextureHandle *aParticles = GameClient()->m_ParticlesSkin.m_aSpriteParticles;
	int FirstParticleOffset = SPRITE_PART_SLICE;
	int ParticleQuadContainerIndex = m_ParticleQuadContainerIndex;
	if(IsExtraGroup)
	{
		aParticles = GameClient()->m_ExtrasSkin.m_aSpriteParticles;
		FirstParticleOffset = SPRITE_PART_SNOWFLAKE;
		ParticleQuadContainerIndex = m_ExtraParticleQuadContainerIndex;
	}

	// 一组粒子共用屏幕范围，避免每个粒子重复调用图形接口；旋转包围盒公式不变。
	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const auto ParticleIsVisibleOnScreen = [&](const vec2 &CurPos, float CurSize) {
		const float SqrtOf2 = std::sqrt(2);
		CurSize = SqrtOf2 * CurSize;
		const float SizeHalf = CurSize / 2;
		return CurPos.x + SizeHalf >= ScreenX0 && CurPos.x - SizeHalf <= ScreenX1 && CurPos.y + SizeHalf >= ScreenY0 && CurPos.y - SizeHalf <= ScreenY1;
	};

	// 在原粒子批次下面分别画拖影和外壳，两次遍历均可合并相邻的同贴图粒子。
	const auto Target = IsExtraGroup ? qm_glint::EXTRAS : qm_glint::PARTICLES;
	const auto Settings = qm_glint::Style(g_Config, Target);
	if(Settings.Active())
	{
		const double Time = Client()->GlobalTime();
		const float Exposure = Settings.m_Exposure * 0.001f * (Group >= GROUP_PREVIEW_EXTRA ? 1.0f : GameClient()->GetAnimationPlaybackSpeed());
		const auto DrawLayer = [&](bool Blur) {
			qm_glint::CBatch Batch(*Graphics());
			for(int i = m_aFirstPart[Group]; i != -1; i = m_aParticles[i].m_NextPart)
			{
				const auto &Part = m_aParticles[i];
				const float Life = Part.m_Life / Part.m_LifeSpan;
				const float Size = mix(Part.m_StartSize, Part.m_EndSize, Life);
				if(!ParticleIsVisibleOnScreen(Part.m_Pos, Size * (Blur ? 4 : 2)))
					continue;
				const float Alpha = Part.m_UseAlphaFading ? mix(Part.m_StartAlpha, Part.m_EndAlpha, Life) : Part.m_Color.a;
				const qm_glint::SPose Pose{Part.m_Pos, vec2(Size, Size), Part.m_Rot, Alpha};
				const int Variant = Part.m_Spr - FirstParticleOffset;
				if(Blur)
				{
					// 使用粒子自身速度，避免粒子槽复用时拖影串到新粒子上。
					const float Dt = std::min(Part.m_Life, Exposure);
					GameClient()->m_Glint.Blur(*Graphics(), Target, Variant, aParticles[Variant], Pose,
						{Part.m_Vel * Dt, Part.m_Rotspeed * Dt}, Part.m_Color.WithAlpha(1), &Batch);
				}
				else
					GameClient()->m_Glint.Draw(*Graphics(), Target, Variant, Pose, Time, false, &Batch);
			}
		};
		if(Settings.Blur() && Exposure > 0)
			DrawLayer(true);
		if(Settings.m_Enabled)
			DrawLayer(false);
	}

	// 闪光拖尾逐颗淡出，共享颜色的实例批次会随透明度变化拆开。
	// 使用下方的顶点颜色批处理，保留粒子顺序并合并相邻同贴图的绘制。
	if(Graphics()->IsQuadContainerBufferingEnabled() && Group != GROUP_TRAIL_EXTRA)
	{
		int i = m_aFirstPart[Group];

		static IGraphics::SRenderSpriteInfo s_aParticleRenderInfo[MAX_PARTICLES];

		int CurParticleRenderCount = 0;

		// batching makes sense for stuff like ninja particles
		ColorRGBA LastColor;
		int LastQuadOffset = 0;

		if(i != -1)
		{
			float Alpha = m_aParticles[i].m_Color.a;
			if(m_aParticles[i].m_UseAlphaFading)
			{
				float a = m_aParticles[i].m_Life / m_aParticles[i].m_LifeSpan;
				Alpha = mix(m_aParticles[i].m_StartAlpha, m_aParticles[i].m_EndAlpha, a);
			}
			LastColor.r = m_aParticles[i].m_Color.r;
			LastColor.g = m_aParticles[i].m_Color.g;
			LastColor.b = m_aParticles[i].m_Color.b;
			LastColor.a = Alpha;

			Graphics()->SetColor(
				m_aParticles[i].m_Color.r,
				m_aParticles[i].m_Color.g,
				m_aParticles[i].m_Color.b,
				Alpha);

			LastQuadOffset = m_aParticles[i].m_Spr;
		}

		while(i != -1)
		{
			int QuadOffset = m_aParticles[i].m_Spr;
			float a = m_aParticles[i].m_Life / m_aParticles[i].m_LifeSpan;
			vec2 p = m_aParticles[i].m_Pos;
			float Size = mix(m_aParticles[i].m_StartSize, m_aParticles[i].m_EndSize, a);
			float Alpha = m_aParticles[i].m_Color.a;
			if(m_aParticles[i].m_UseAlphaFading)
			{
				Alpha = mix(m_aParticles[i].m_StartAlpha, m_aParticles[i].m_EndAlpha, a);
			}

			// the current position, respecting the size, is inside the viewport, render it, else ignore
			if(ParticleIsVisibleOnScreen(p, Size))
			{
				if((size_t)CurParticleRenderCount == gs_GraphicsMaxParticlesRenderCount || LastColor.r != m_aParticles[i].m_Color.r || LastColor.g != m_aParticles[i].m_Color.g || LastColor.b != m_aParticles[i].m_Color.b || LastColor.a != Alpha || LastQuadOffset != QuadOffset)
				{
					dbg_assert(LastQuadOffset >= FirstParticleOffset, "Invalid particle offsets: %d < %d", LastQuadOffset, FirstParticleOffset);
					Graphics()->TextureSet(aParticles[LastQuadOffset - FirstParticleOffset]);
					Graphics()->RenderQuadContainerAsSpriteMultiple(ParticleQuadContainerIndex, LastQuadOffset - FirstParticleOffset, CurParticleRenderCount, s_aParticleRenderInfo);
					CurParticleRenderCount = 0;
					LastQuadOffset = QuadOffset;

					Graphics()->SetColor(
						m_aParticles[i].m_Color.r,
						m_aParticles[i].m_Color.g,
						m_aParticles[i].m_Color.b,
						Alpha);

					LastColor.r = m_aParticles[i].m_Color.r;
					LastColor.g = m_aParticles[i].m_Color.g;
					LastColor.b = m_aParticles[i].m_Color.b;
					LastColor.a = Alpha;
				}

				s_aParticleRenderInfo[CurParticleRenderCount].m_Pos[0] = p.x;
				s_aParticleRenderInfo[CurParticleRenderCount].m_Pos[1] = p.y;
				s_aParticleRenderInfo[CurParticleRenderCount].m_Scale = Size;
				s_aParticleRenderInfo[CurParticleRenderCount].m_Rotation = m_aParticles[i].m_Rot;

				++CurParticleRenderCount;
			}

			i = m_aParticles[i].m_NextPart;
		}

		if(CurParticleRenderCount > 0)
		{
			dbg_assert(LastQuadOffset >= FirstParticleOffset, "Invalid particle offsets: %d < %d", LastQuadOffset, FirstParticleOffset);
			Graphics()->TextureSet(aParticles[LastQuadOffset - FirstParticleOffset]);
			Graphics()->RenderQuadContainerAsSpriteMultiple(ParticleQuadContainerIndex, LastQuadOffset - FirstParticleOffset, CurParticleRenderCount, s_aParticleRenderInfo);
		}
	}
	else
	{
		int i = m_aFirstPart[Group];
		int LastSprite = -1;

		Graphics()->WrapClamp();

		while(i != -1)
		{
			float a = m_aParticles[i].m_Life / m_aParticles[i].m_LifeSpan;
			vec2 p = m_aParticles[i].m_Pos;
			float Size = mix(m_aParticles[i].m_StartSize, m_aParticles[i].m_EndSize, a);
			float Alpha = m_aParticles[i].m_Color.a;
			if(m_aParticles[i].m_UseAlphaFading)
			{
				Alpha = mix(m_aParticles[i].m_StartAlpha, m_aParticles[i].m_EndAlpha, a);
			}

			// the current position, respecting the size, is inside the viewport, render it, else ignore
			if(ParticleIsVisibleOnScreen(p, Size))
			{
				// 仅合并相邻同贴图粒子，保留透明混合顺序和每个顶点的颜色。
				if(LastSprite != m_aParticles[i].m_Spr)
				{
					if(LastSprite != -1)
						Graphics()->QuadsEnd();
					LastSprite = m_aParticles[i].m_Spr;
					Graphics()->TextureSet(aParticles[LastSprite - FirstParticleOffset]);
					Graphics()->QuadsBegin();
				}

				Graphics()->QuadsSetRotation(m_aParticles[i].m_Rot);

				Graphics()->SetColor(
					m_aParticles[i].m_Color.r,
					m_aParticles[i].m_Color.g,
					m_aParticles[i].m_Color.b,
					Alpha);

				IGraphics::CQuadItem QuadItem(p.x, p.y, Size, Size);
				Graphics()->QuadsDraw(&QuadItem, 1);
			}

			i = m_aParticles[i].m_NextPart;
		}
		if(LastSprite != -1)
			Graphics()->QuadsEnd();
		Graphics()->WrapNormal();
	}
}
