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
	m_ActiveCount = 0;
	for(int Group = 0; Group < GROUP_PREVIEW_EXTRA; ++Group)
		SetGroupActive(Group, false);
	m_FreePageCount = PAGE_COUNT;
	for(int i = 0; i < PAGE_COUNT; ++i)
		m_aFreePages[i] = static_cast<uint16_t>(PAGE_COUNT - 1 - i);
	for(auto &Group : m_aGroups)
		Group.m_Begin = Group.m_End = 0;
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
	if(Group < 0 || Group >= NUM_GROUPS || !pPart || m_ActiveCount == MAX_PARTICLES ||
		!std::isfinite(TimePassed) || !pPart->CanMove(vec2(0.0f, 0.0f)) || (Group < GROUP_PREVIEW_EXTRA && !CanEmit()))
		return false;

	Append(Group, *pPart, TimePassed);
	return true;
}

void CParticles::Append(int Group, const CParticle &Particle, float TimePassed)
{
	auto &Active = m_aGroups[Group];
	const int PageIndex = Active.m_End / PAGE_SIZE;
	const int Slot = Active.m_End % PAGE_SIZE;
	if(Slot == 0)
	{
		dbg_assert(m_FreePageCount > 0 && PageIndex < MAX_GROUP_PAGES, "Particle page capacity exceeded");
		Active.m_aPageIds[PageIndex] = m_aFreePages[--m_FreePageCount];
	}
	SPage &Page = m_aPages[Active.m_aPageIds[PageIndex]];
	Page.m_aMotion[Slot].Start(Particle, TimePassed, Page.m_aSprites[Slot]);
	if(Active.m_Begin == Active.m_End)
		SetGroupActive(Group, true);
	++Active.m_End;
	++m_ActiveCount;
}

template<typename TVisit>
void CParticles::VisitPages(const SGroup &Group, TVisit &&Visit)
{
	int End = Group.m_End;
	while(End > Group.m_Begin)
	{
		const int PageIndex = (End - 1) / PAGE_SIZE;
		SPage &Page = m_aPages[Group.m_aPageIds[PageIndex]];
		const int First = PageIndex == 0 ? Group.m_Begin : 0;
		Visit(Page, First, (End - 1) % PAGE_SIZE, PageIndex * PAGE_SIZE);
		End = PageIndex * PAGE_SIZE;
	}
}

template<typename TVisit>
void CParticles::VisitNewestFirst(const SGroup &Group, TVisit &&Visit)
{
	VisitPages(Group, [&](SPage &Page, int First, int Last, int Offset) {
		for(int Slot = Last; Slot >= First; --Slot)
			Visit(Page, Slot, Offset + Slot);
	});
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
			auto &Particle = Page.m_aMotion[Slot];
			auto &Sprite = Page.m_aSprites[Slot];
			const float NextLife = Particle.m_Life + TimePassed;
			if(Particle.m_Stationary && std::isfinite(InverseTime))
			{
				if(NextLife > Particle.m_LifeSpan)
					return;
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
					return;
				if(Particle.m_Collides)
				{
					if(QuadCollisionEnabled && !QmCollision::CanQueryLine(Pos, Pos + Vel))
						return;
					pCollision->MovePoint(&Pos, &Vel, Elasticity, nullptr);
				}
				else
					Pos += Vel;
				Particle.m_Vel = Vel * InverseTime;
			}
			Particle.m_Life = NextLife;
			Sprite.m_Info.m_Rotation += TimePassed * Particle.m_Rotspeed;
			Particle.UpdateSprite(Sprite);

			// 只向已读过的槽位压实，绝不交换末尾粒子。常见的最老一段到期不需要复制。
			--WriteEnd;
			if(WriteEnd != Index)
			{
				SPage &Destination = m_aPages[Active.m_aPageIds[WriteEnd / PAGE_SIZE]];
				Destination.m_aMotion[WriteEnd % PAGE_SIZE] = Particle;
				Destination.m_aSprites[WriteEnd % PAGE_SIZE] = Sprite;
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

	// 所有粒子都有独立纹理，共享同一张满 UV 的单位四边形。
	m_ParticleQuadContainerIndex = Graphics()->CreateQuadContainer(false);
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	Graphics()->QuadContainerAddSprite(m_ParticleQuadContainerIndex, 1.f);
	Graphics()->QuadContainerUpload(m_ParticleQuadContainerIndex);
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
	// 粒子图集以 HIT01 结束，后面的 SPRITE_PART1 至 SPRITE_PART9 属于另一张游戏图集。
	const int LastSprite = Extra ? SPRITE_PART_SPARKLE : SPRITE_PART_HIT01;
	constexpr size_t Variants = SPRITE_PART_HIT01 - SPRITE_PART_SLICE + 1;
	static_assert(Variants == std::extent_v<decltype(GameClient()->m_ParticlesSkin.m_aSpriteParticles)>);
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

	const auto Target = Extra ? qm_glint::EXTRAS : qm_glint::PARTICLES;
	const auto Settings = qm_glint::Style(g_Config, Target);
	const bool Shell = Settings.m_Enabled && Settings.m_Strength;
	const float Exposure = Settings.Blur() && Settings.m_Strength ?
		Settings.m_Exposure * 0.001f * (Group >= GROUP_PREVIEW_EXTRA ? 1.0f : GameClient()->GetAnimationPlaybackSpeed()) : 0.f;
	const bool Blur = Exposure > 0;
	// 每页只保留本视口的两个可见位集。每次进入先重建，避免小窗继承主视口的裁剪结果。
	const auto VisitSelected = [&](bool ShellPass, auto &&Draw) {
		VisitPages(Active, [&](const SPage &Page, int, int, int) {
			Page.m_Visible.Visit(ShellPass, [&](int Slot) {
				const auto &Sprite = Page.m_aSprites[Slot];
				Draw(Sprite.m_Spr - FirstSprite, Sprite.m_Info, Sprite.m_Color);
			});
		});
	};
	std::optional<ColorRGBA> FirstColor;
	if(Blur || Shell)
	{
		static_assert(Variants >= SPRITE_PART_SPARKLE - SPRITE_PART_SNOWFLAKE + 1);
		const auto MakePose = [](const IGraphics::SRenderSpriteInfo &Info, float Alpha) {
			return material::SPose{Info.m_Pos, vec2(Info.m_Scale, Info.m_Scale), Info.m_Rotation, Alpha};
		};
		auto &Glint = GameClient()->m_Glint;
		const auto FirstPass = [&](auto &&Draw) {
			VisitPages(Active, [&](SPage &Page, int First, int Last, int Offset) {
				Page.m_Visible = {};
				for(int Slot = Last; Slot >= First; --Slot)
				{
					const auto &Sprite = Page.m_aSprites[Slot];
					const auto &Info = Sprite.m_Info;
					const bool Visible = IsVisible(Info.m_Pos, Info.m_Scale);
					if(!Visible && Instanced && Offset + Slot == Active.m_End - 1)
						FirstColor = Sprite.m_Color;
					if(Sprite.m_Spr < FirstSprite || Sprite.m_Spr > LastSprite ||
						(!Visible && !IsVisible(Info.m_Pos, Info.m_Scale * (Blur ? 4 : 2))))
						continue;
					Page.m_Visible.Select(Slot, Visible, Blur && Shell && (Visible || IsVisible(Info.m_Pos, Info.m_Scale * 2)));
					Draw(Sprite.m_Spr - FirstSprite, Info, Sprite.m_Color, Page.m_aMotion[Slot]);
				}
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

	const auto VisitVisible = [&](auto &&Draw) {
		if(Blur || Shell)
		{
			if(FirstColor)
				pGraphics->SetColor(*FirstColor);
			VisitSelected(false, Draw);
			return;
		}
		// 单层直接从页写入实例，整组都在屏外时保留首粒颜色。
		VisitNewestFirst(Active, [&](const SPage &Page, int Slot, int Index) {
			const auto &Sprite = Page.m_aSprites[Slot];
			if(!IsVisible(Sprite.m_Info.m_Pos, Sprite.m_Info.m_Scale))
			{
				if(Instanced && Index == Active.m_End - 1)
					pGraphics->SetColor(Sprite.m_Color);
				return;
			}
			if(Sprite.m_Spr >= FirstSprite && Sprite.m_Spr <= LastSprite)
				Draw(Sprite.m_Spr - FirstSprite, Sprite.m_Info, Sprite.m_Color);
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
