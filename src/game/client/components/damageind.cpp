/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "damageind.h"

#include "freeze_overlay.h"

#include <base/color.h>
#include <base/math.h>
#include <base/vmath.h>

#include <engine/client.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <generated/client_data.h>

#include <game/client/gameclient.h>

#include <algorithm>

CDamageInd::CDamageInd()
{
	m_ExpandSize = 0.0f;
	m_DamageIndQuadContainerIndex = -1;
	std::fill_n(m_aLastFreezeBurst, MAX_CLIENTS, -1);
}

void CDamageInd::Create(vec2 Pos, vec2 Dir, float Alpha)
{
	if(m_vItems.size() >= MAX_ITEMS)
		return;

	m_vItems.emplace_back(CItem{Pos, -Dir, 0.75f, -random_angle(), ColorRGBA(1.0f, 1.0f, 1.0f, Alpha)});
}

namespace
{
	SDamageIndItem FreezeStar(vec2 Pos, int64_t BurstIndex, int Star, int Amount, float RemainingLife, int ClientId)
	{
		const float Mid = 3.0f * pi / 2.0f;
		const float Min = Mid - pi / 3.0f;
		const float Max = Mid + pi / 3.0f;
		const float Angle = mix(Min, Max, (Star + 1) / (float)(Amount + 2));
		// 预览逐帧重建同一波星星，旋转角度由波次固定。
		const uint32_t Hash = (uint32_t)BurstIndex * 2654435761u ^ (uint32_t)Star * 3266489917u;
		const float StartAngle = -(Hash & 0xFFFFu) / 65536.0f * 2.0f * pi;
		return {Pos, -direction(Angle), RemainingLife, StartAngle, ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f), ClientId};
	}
}

void CDamageInd::OnRender()
{
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;

	const float LifeAdjustment = GameClient()->Scene().Animation().Delta();

	Graphics()->TextureSet(GameClient()->m_GameSkin.m_aSpriteStars[0]);

	// 屏外伤害指示器不参与绘制，屏幕范围外扩一屏避免边缘闪烁。
	CScreenRect ScreenRect = Graphics()->GetScreen();
	ScreenRect.Expand(m_ExpandSize);

	CClientIdSet Stars;
	float aFreezeAlpha[MAX_CLIENTS];
	int aFreezeStarAmount[MAX_CLIENTS];
	int64_t aFreezeBurst[MAX_CLIENTS];
	if(g_Config.m_ClFreezeStars && !GameClient()->m_SuppressEvents && !GameClient()->ReplaySessionStatus().ViewMode())
	{
		const int TickSpeed = std::max(1, Client()->GameTickSpeed());
		const bool Practice = GameClient()->m_FastPractice.Enabled();
		const int GameTick = Client()->GameTick(g_Config.m_ClDummy);
		for(const int ClientId : GameClient()->Scene().FreezeCandidates(GameClient()->m_FastPractice.ParticipantIds()))
		{
			const auto &Character = GameClient()->m_Snap.m_aCharacters[ClientId];
			const CCharacterCore *pPracticeCore = nullptr;
			int Tick = GameTick;
			const bool InPractice = Practice && GameClient()->m_FastPractice.ResolvePracticeCharacterCore(ClientId, &pPracticeCore, Tick);
			if(!InPractice && (!Character.m_Active || !Character.m_HasExtendedData))
				continue;

			const auto &Frame = GameClient()->Scene().Character(ClientId);
			// 延续服务端确认门槛。已在提前端点解冻时，星星和冻结皮肤一同消失。
			if(!InPractice && Frame.m_Ahead && Frame.m_AheadEffects.m_FreezeEnd == 0)
				continue;
			const int FreezeEnd = InPractice ? pPracticeCore->m_FreezeEnd : Character.m_ExtendedData.m_FreezeEnd;
			if(!FreezeOverlay(FreezeEnd, g_Config.m_ClShowFreezeBars, g_Config.m_ClFreezeStars).m_Stars ||
				(FreezeEnd >= 0 && FreezeEnd <= Tick))
				continue;

			const bool InFreezeArea = InPractice ? pPracticeCore->m_IsInFreeze :
							       Frame.Effects(GameClient()->m_Predictions.Current(ClientId)).m_IsInFreeze || (Character.m_ExtendedData.m_Flags & CHARACTERFLAG_IN_FREEZE) != 0;
			aFreezeAlpha[ClientId] = FreezeOverlayAlpha(GameClient()->OtherTeamAlpha(ClientId), InFreezeArea, g_Config.m_QmFreezeStarsAlphaInsideFreeze);
			if(aFreezeAlpha[ClientId] > 0.0f)
			{
				aFreezeBurst[ClientId] = FreezeStarBurst(FreezeEnd, Tick, TickSpeed);
				if(aFreezeBurst[ClientId] < 0)
					continue;
				Stars.insert(ClientId);
				aFreezeStarAmount[ClientId] = FreezeStarAmount(FreezeEnd, static_cast<int64_t>(FreezeEnd) - Tick, TickSpeed);
			}
		}
	}

	// 原地保留存活粒子，透明图层的次序不随过期和重触发改变。
	size_t Kept = 0;
	for(CItem &Item : m_vItems)
	{
		Item.m_RemainingLife -= LifeAdjustment;
		const int Id = Item.m_FreezeStarClientId;
		if(Item.m_RemainingLife <= 0.f || (Id >= 0 && (!Stars.contains(Id) || aFreezeBurst[Id] != m_aLastFreezeBurst[Id])))
			continue;
		if(&m_vItems[Kept] != &Item)
			m_vItems[Kept] = Item;
		++Kept;
	}
	m_vItems.erase(m_vItems.begin() + Kept, m_vItems.end());

	for(const int Id : m_LastStars.Without(Stars))
		m_aLastFreezeBurst[Id] = -1;
	m_LastStars = Stars;
	for(const int Id : Stars)
	{
		const int64_t Burst = aFreezeBurst[Id];
		const int Amount = aFreezeStarAmount[Id];
		if(Burst != m_aLastFreezeBurst[Id] && Amount > 0 && m_vItems.size() + Amount <= MAX_ITEMS)
		{
			const vec2 Pos = GameClient()->Scene().Position(Id);
			for(int Star = 0; Star < Amount; ++Star)
				m_vItems.push_back(FreezeStar(Pos, Burst, Star, Amount, FREEZE_STAR_BURST_DURATION, Id));
		}
		m_aLastFreezeBurst[Id] = Burst;
	}

	CDamageIndBatch Batch(*Graphics(), m_DamageIndQuadContainerIndex, GameClient()->m_GameSkin.m_aSpriteStars[0]);
	Batch.DrawWorld(m_vItems, ScreenRect, aFreezeAlpha);
	Graphics()->QuadsSetRotation(0.0f);
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
}

void CDamageInd::RenderFreezeStarsPreview(const vec2 Pos, const int64_t BurstIndex, const int Amount, const float TimeSinceBurst, const float Alpha, const float Scale) const
{
	if(!g_Config.m_ClFreezeStars || m_DamageIndQuadContainerIndex < 0 || Scale <= 0.0f || Alpha <= 0.0f)
		return;

	const float RemainingLife = FREEZE_STAR_BURST_DURATION - TimeSinceBurst;
	if(RemainingLife <= 0.0f || Amount <= 0 || Amount > MAX_ITEMS)
		return;

	const auto Texture = GameClient()->m_GameSkin.m_aSpriteStars[0];
	Graphics()->TextureSet(Texture);
	CDamageIndBatch Batch(*Graphics(), m_DamageIndQuadContainerIndex, Texture);
	for(int Star = 0; Star < Amount; ++Star)
	{
		const auto Item = FreezeStar(Pos, BurstIndex, Star, Amount, RemainingLife, -1);
		Batch.Add(Item, Item.Position(Scale), Scale, Alpha);
	}
	Batch.Flush();
	Graphics()->QuadsSetRotation(0.0f);
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
}

void CDamageInd::OnInit()
{
	Graphics()->QuadsSetRotation(0);
	Graphics()->SetColor(1.f, 1.f, 1.f, 1.f);

	m_DamageIndQuadContainerIndex = Graphics()->CreateQuadContainer(false);
	float ScaleX, ScaleY;
	Graphics()->GetSpriteScale(SPRITE_STAR1, ScaleX, ScaleY);
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	Graphics()->QuadContainerAddSprite(m_DamageIndQuadContainerIndex, 48.f * ScaleX, 48.f * ScaleY);
	Graphics()->QuadContainerUpload(m_DamageIndQuadContainerIndex);
	m_ExpandSize = std::max(ScaleX, ScaleY) * 24.0f;
}

void CDamageInd::OnReset()
{
	m_vItems.clear();
	m_LastStars.clear();
	std::fill_n(m_aLastFreezeBurst, MAX_CLIENTS, -1);
}
