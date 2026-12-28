/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "particles.h"

#include <base/dbg.h>
#include <base/math.h>

#include <engine/demo.h>
#include <engine/graphics.h>

#include <generated/client_data.h>

#include <game/client/components/qmclient/collision_position.h>
#include <game/client/components/qmclient/qm_glint.h>
#include <game/client/gameclient.h>

#include <algorithm>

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
	m_ActiveCount = 0;
	for(int Group = 0; Group < GROUP_PREVIEW_EXTRA; ++Group)
		SetGroupActive(Group, false);
	m_FreePageCount = PAGE_COUNT;
	for(int i = 0; i < PAGE_COUNT; ++i)
		m_aFreePages[i] = static_cast<uint16_t>(PAGE_COUNT - 1 - i);
	for(auto &Group : m_aGroups)
		Group.m_Begin = Group.m_End = 0;
}

bool CParticles::Add(int Group, CParticle *pPart, float TimePassed)
{
	if(Group < 0 || Group >= NUM_GROUPS || !pPart || m_ActiveCount == MAX_PARTICLES ||
		!std::isfinite(TimePassed) || !pPart->CanMove(vec2(0.0f, 0.0f)))
		return false;

	if(Group < GROUP_PREVIEW_EXTRA)
	{
		if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
		{
			if(DemoPlayer()->BaseInfo()->m_Paused)
				return false;
		}
		else if(GameClient()->m_Snap.m_pGameInfoObj && GameClient()->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_PAUSED)
			return false;
	}

	auto &Active = m_aGroups[Group];
	const int PageIndex = Active.m_End / PAGE_SIZE;
	const int Slot = Active.m_End % PAGE_SIZE;
	if(Slot == 0)
	{
		dbg_assert(m_FreePageCount > 0 && PageIndex < MAX_GROUP_PAGES, "Particle page capacity exceeded");
		Active.m_aPageIds[PageIndex] = m_aFreePages[--m_FreePageCount];
	}
	SPage &Page = m_aPages[Active.m_aPageIds[PageIndex]];
	Page.m_aMotion[Slot] = {pPart->m_Pos, pPart->m_Vel, TimePassed, pPart->m_LifeSpan,
		pPart->m_Rot, pPart->m_Rotspeed, pPart->m_Gravity, pPart->m_Friction, pPart->m_Collides};
	Page.m_aAppearance[Slot] = {pPart->m_Color, pPart->m_StartSize, pPart->m_EndSize,
		pPart->m_StartAlpha, pPart->m_EndAlpha, pPart->m_Spr, pPart->m_UseAlphaFading};
	if(Active.m_Begin == Active.m_End)
		SetGroupActive(Group, true);
	++Active.m_End;
	++m_ActiveCount;
	return true;
}

template<typename TVisit>
void CParticles::VisitNewestFirst(const SGroup &Group, TVisit &&Visit)
{
	int End = Group.m_End;
	while(End > Group.m_Begin)
	{
		const int PageIndex = (End - 1) / PAGE_SIZE;
		SPage &Page = m_aPages[Group.m_aPageIds[PageIndex]];
		const int First = PageIndex == 0 ? Group.m_Begin : 0;
		for(int Slot = (End - 1) % PAGE_SIZE; Slot >= First; --Slot)
			Visit(Page, Slot, --End);
	}
}

void CParticles::TrimFront(SGroup &Group, int NewBegin)
{
	if(NewBegin == Group.m_Begin)
		return;

	m_ActiveCount -= NewBegin - Group.m_Begin;
	const int Pages = (Group.m_End + PAGE_SIZE - 1) / PAGE_SIZE;
	const int Released = NewBegin == Group.m_End ? Pages : NewBegin / PAGE_SIZE;
	for(int i = 0; i < Released; ++i)
		m_aFreePages[m_FreePageCount++] = Group.m_aPageIds[i];
	if(Released == Pages)
	{
		Group.m_Begin = Group.m_End = 0;
		return;
	}
	if(Released > 0)
		std::move(Group.m_aPageIds.begin() + Released, Group.m_aPageIds.begin() + Pages, Group.m_aPageIds.begin());
	Group.m_Begin = NewBegin - Released * PAGE_SIZE;
	Group.m_End -= Released * PAGE_SIZE;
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

	if(m_ActiveCount == 0)
		return;

	const CCollision *pCollision = Collision();
	const bool QuadCollisionEnabled = pCollision->QmAxiomQuadCollisionEnabled();
	const float InverseTime = 1.0f / TimePassed;
	for(int Group = FirstGroup; Group < EndGroup; ++Group)
	{
		auto &Active = m_aGroups[Group];
		if(Active.m_Begin == Active.m_End)
			continue;
		int WriteEnd = Active.m_End;
		VisitNewestFirst(Active, [&](SPage &Page, int Slot, int Index) {
			SMotion &Particle = Page.m_aMotion[Slot];
			Particle.m_Vel.y += Particle.m_Gravity * TimePassed;
			for(int f = 0; f < FrictionCount; ++f)
				Particle.m_Vel *= Particle.m_Friction;

			vec2 Vel = Particle.m_Vel * TimePassed;
			const bool CanMove = CParticle::CanMoveFrom(Particle.m_Pos, Vel, Particle.m_Collides);
			const float NextLife = Particle.m_Life + TimePassed;
			// 即便此帧过期，可移动且启用碰撞的粒子也按原顺序消耗一次随机数。
			const float Elasticity = CanMove && Particle.m_Collides ? random_float(0.1f, 1.0f) : 0.0f;
			if(!CanMove || NextLife > Particle.m_LifeSpan)
				return;
			if(Particle.m_Collides)
			{
				if(QuadCollisionEnabled && !QmCollision::CanQueryLine(Particle.m_Pos, Particle.m_Pos + Vel))
					return;
				pCollision->MovePoint(&Particle.m_Pos, &Vel, Elasticity, nullptr);
			}
			else
			{
				Particle.m_Pos += Vel;
			}
			Particle.m_Vel = Vel * InverseTime;
			Particle.m_Life = NextLife;
			Particle.m_Rot += TimePassed * Particle.m_Rotspeed;

			// 只向已读过的槽位压实，绝不交换末尾粒子。常见的最老一段到期不需要复制。
			--WriteEnd;
			if(WriteEnd != Index)
			{
				SPage &Destination = m_aPages[Active.m_aPageIds[WriteEnd / PAGE_SIZE]];
				Destination.m_aMotion[WriteEnd % PAGE_SIZE] = Particle;
				Destination.m_aAppearance[WriteEnd % PAGE_SIZE] = Page.m_aAppearance[Slot];
			}
		});
		TrimFront(Active, WriteEnd);
		if(Active.m_Begin == Active.m_End)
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
		TrimFront(m_aGroups[GROUP_PREVIEW_EXTRA], m_aGroups[GROUP_PREVIEW_EXTRA].m_End);
	if(!Katana)
		TrimFront(m_aGroups[GROUP_PREVIEW_GENERAL], m_aGroups[GROUP_PREVIEW_GENERAL].m_End);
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

namespace
{
	ColorRGBA ParticleInstanceColor(ColorRGBA Color)
	{
		// 与 SetColor 和 RenderQuadContainerAsSpriteMultiple 一致，先量化，再逐通道除以 255。
		const GL_SColor Channels = IGraphics::NormalizeColor(Color);
		return ColorRGBA(Channels.r / 255.f, Channels.g / 255.f, Channels.b / 255.f, Channels.a / 255.f);
	}
}

void CParticles::RenderGroup(int Group)
{
	const auto &Active = m_aGroups[Group];
	if(Active.m_Begin == Active.m_End)
		return;
	const bool Extra = Group == GROUP_EXTRA || Group == GROUP_TRAIL_EXTRA || Group == GROUP_PREVIEW_EXTRA;
	if(Extra ? !GameClient()->m_ExtrasSkin.m_Loaded : !GameClient()->m_ParticlesSkin.m_Loaded)
		return;

	IGraphics *pGraphics = Graphics();
	const auto *pTextures = Extra ? GameClient()->m_ExtrasSkin.m_aSpriteParticles : GameClient()->m_ParticlesSkin.m_aSpriteParticles;
	const int FirstSprite = Extra ? SPRITE_PART_SNOWFLAKE : SPRITE_PART_SLICE;
	const int LastSprite = Extra ? SPRITE_PART_SPARKLE : SPRITE_PART9;
	const int Container = Extra ? m_ExtraParticleQuadContainerIndex : m_ParticleQuadContainerIndex;
	const bool Buffered = pGraphics->IsQuadContainerBufferingEnabled();
	const bool ColoredInstances = Buffered && pGraphics->IsColoredSpriteBufferingEnabled();
	const bool Instanced = Buffered && (Group != GROUP_TRAIL_EXTRA || ColoredInstances);

	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	pGraphics->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const auto IsVisible = [&](vec2 Pos, float Size) {
		const float Half = (static_cast<float>(std::sqrt(2)) * Size) / 2;
		return Pos.x + Half >= ScreenX0 && Pos.x - Half <= ScreenX1 &&
		       Pos.y + Half >= ScreenY0 && Pos.y - Half <= ScreenY1;
	};

	// 拖影、外壳、原粒子逐层混合，各层均按从新到旧的顺序提交。关闭时只遍历原粒子。
	const auto Target = Extra ? qm_glint::EXTRAS : qm_glint::PARTICLES;
	const auto Settings = qm_glint::Style(g_Config, Target);
	if(Settings.Active())
	{
		const double Time = Client()->GlobalTime();
		const float Exposure = Settings.m_Exposure * 0.001f * (Group >= GROUP_PREVIEW_EXTRA ? 1.0f : GameClient()->GetAnimationPlaybackSpeed());
		const auto DrawLayer = [&](bool Blur) {
			qm_glint::CBatch Batch(*pGraphics);
			VisitNewestFirst(Active, [&](const SPage &Page, int Slot, int) {
				const SMotion &Motion = Page.m_aMotion[Slot];
				const SAppearance &Appearance = Page.m_aAppearance[Slot];
				if(Appearance.m_Spr < FirstSprite || Appearance.m_Spr > LastSprite)
					return;
				const float Life = Motion.m_Life / Motion.m_LifeSpan;
				const float Size = mix(Appearance.m_StartSize, Appearance.m_EndSize, Life);
				if(!IsVisible(Motion.m_Pos, Size * (Blur ? 4 : 2)))
					return;
				const float Alpha = Appearance.m_UseAlphaFading ? mix(Appearance.m_StartAlpha, Appearance.m_EndAlpha, Life) : Appearance.m_Color.a;
				const qm_glint::SPose Pose{Motion.m_Pos, vec2(Size, Size), Motion.m_Rot, Alpha};
				const int Variant = Appearance.m_Spr - FirstSprite;
				if(Blur)
				{
					// 只使用本粒子的速度与寿命，页内压实时不会继承旧槽的拖影。
					const float Dt = std::min(Motion.m_Life, Exposure);
					GameClient()->m_Glint.Blur(*pGraphics, Target, Variant, pTextures[Variant], Pose,
						{Motion.m_Vel * Dt, Motion.m_Rotspeed * Dt}, Appearance.m_Color.WithAlpha(1), &Batch);
				}
				else
					GameClient()->m_Glint.Draw(*pGraphics, Target, Variant, Pose, Time, false, &Batch);
			});
		};
		if(Settings.Blur() && Exposure > 0)
			DrawLayer(true);
		if(Settings.m_Enabled)
			DrawLayer(false);
	}

	const auto VisitVisible = [&](auto &&Draw) {
		VisitNewestFirst(Active, [&](const SPage &Page, int Slot, int Index) {
			const SMotion &Motion = Page.m_aMotion[Slot];
			const SAppearance &Appearance = Page.m_aAppearance[Slot];
			const float Fraction = Motion.m_Life / Motion.m_LifeSpan;
			const float Size = mix(Appearance.m_StartSize, Appearance.m_EndSize, Fraction);
			const vec2 Pos = Motion.m_Pos;
			const bool Visible = IsVisible(Pos, Size);
			// 旧实例路径即使整组都在屏外，也会设置首粒颜色。
			if(!Visible && (!Instanced || Index != Active.m_End - 1))
				return;
			ColorRGBA Color = Appearance.m_Color;
			if(Appearance.m_UseAlphaFading)
				Color.a = mix(Appearance.m_StartAlpha, Appearance.m_EndAlpha, Fraction);
			if(!Visible)
			{
				pGraphics->SetColor(Color);
				return;
			}
			if(Appearance.m_Spr < FirstSprite || Appearance.m_Spr > LastSprite)
				return;
			Draw(Appearance.m_Spr - FirstSprite, IGraphics::SRenderSpriteInfo{Pos, Size, Motion.m_Rot}, Color);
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

	int Count = 0;
	bool Mixed = false;
	ColorRGBA LastColor;
	const auto Flush = [&] {
		if(Count == 0)
			return;
		pGraphics->TextureSet(pTextures[Texture]);
		pGraphics->SetColor(LastColor);
		if(Mixed)
			pGraphics->RenderQuadContainerAsColoredSprites(Container, Texture, Count, m_aColoredSprites.data());
		else
			pGraphics->RenderQuadContainerAsSpriteMultiple(Container, Texture, Count, m_aSprites.data());
		Count = 0;
		Mixed = false;
	};

	VisitVisible([&](int Sprite, const IGraphics::SRenderSpriteInfo &Info, ColorRGBA Color) {
		if(Count != 0 && (Texture != Sprite || (Mixed ? Count == IGraphics::MAX_COLORED_SPRITES : static_cast<size_t>(Count) == m_aSprites.size())))
			Flush();
		if(Count != 0 && !Mixed && Color != LastColor)
		{
			if(ColoredInstances && Count < IGraphics::MAX_COLORED_SPRITES)
			{
				// 只有同贴图内第一次变色时才展开已有实例。纯同色段保留完整的 512 粒容量。
				const ColorRGBA FirstColor = ParticleInstanceColor(LastColor);
				for(int i = 0; i < Count; ++i)
					m_aColoredSprites[i] = {m_aSprites[i], FirstColor};
				Mixed = true;
			}
			else
				Flush();
		}
		Texture = Sprite;
		LastColor = Color;
		if(Mixed)
			m_aColoredSprites[Count] = {Info, ParticleInstanceColor(Color)};
		else
			m_aSprites[Count] = Info;
		++Count;
	});
	Flush();
}
