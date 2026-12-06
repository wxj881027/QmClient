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

vec2 CDamageInd::ItemPosition(const CItem &Item, const float Scale) const
{
	return mix(Item.m_Pos + Item.m_Dir * (75.0f * Scale), Item.m_Pos, std::clamp((Item.m_RemainingLife - 0.60f) / 0.15f, 0.0f, 1.0f));
}

void CDamageInd::DrawItem(const CItem &Item, const vec2 Pos, const float Scale, const float Alpha) const
{
	const float LifeAlpha = std::min(Item.m_RemainingLife / 0.1f, 1.0f);
	Graphics()->SetColor(Item.m_Color.WithMultipliedAlpha(LifeAlpha * Alpha));
	Graphics()->QuadsSetRotation(Item.m_StartAngle + Item.m_RemainingLife * 2.0f);
	Graphics()->RenderQuadContainerAsSprite(m_DamageIndQuadContainerIndex, 0, Pos.x, Pos.y, Scale, Scale);
}

void CDamageInd::AppendFreezeStars(std::vector<CItem> &Items, const vec2 Pos, const int64_t BurstIndex, const int Amount, const int ClientId) const
{
	if(Amount <= 0 || Items.size() + Amount > MAX_ITEMS)
		return;

	const float Mid = 3.0f * pi / 2.0f;
	const float Min = Mid - pi / 3.0f;
	const float Max = Mid + pi / 3.0f;
	for(int Star = 0; Star < Amount; ++Star)
	{
		const float Angle = mix(Min, Max, (Star + 1) / (float)(Amount + 2));
		// 预览逐帧重建同一波星星，旋转角度由波次固定。
		const uint32_t Hash = (uint32_t)BurstIndex * 2654435761u ^ (uint32_t)Star * 3266489917u;
		const float StartAngle = -(Hash & 0xFFFFu) / 65536.0f * 2.0f * pi;
		Items.emplace_back(CItem{Pos, -direction(Angle), FREEZE_STAR_BURST_DURATION, StartAngle, ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f), ClientId});
	}
}

void CDamageInd::OnRender()
{
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;

	static float s_LastLocalTime = LocalTime();
	const float LifeAdjustment = (LocalTime() - s_LastLocalTime) * GameClient()->GetAnimationPlaybackSpeed();
	s_LastLocalTime = LocalTime();

	Graphics()->TextureSet(GameClient()->m_GameSkin.m_aSpriteStars[0]);

	// 屏外伤害指示器不参与绘制，屏幕范围外扩一屏避免边缘闪烁。
	CScreenRect ScreenRect = Graphics()->GetScreen();
	ScreenRect.Expand(m_ExpandSize);

	float aFreezeAlpha[MAX_CLIENTS]{};
	int aFreezeStarAmount[MAX_CLIENTS]{};
	int64_t aFreezeBurst[MAX_CLIENTS];
	std::fill_n(aFreezeBurst, MAX_CLIENTS, -1);
	if(g_Config.m_ClShowFreezeBars && g_Config.m_ClFreezeStars && !GameClient()->m_SuppressEvents && !GameClient()->ReplaySessionStatus().ViewMode())
	{
		const int TickSpeed = std::max(1, Client()->GameTickSpeed());
		for(int ClientId = 0; ClientId < MAX_CLIENTS; ++ClientId)
		{
			const auto &Character = GameClient()->m_Snap.m_aCharacters[ClientId];
			const CCharacterCore *pPracticeCore = nullptr;
			int Tick = Client()->GameTick(g_Config.m_ClDummy);
			const bool InPractice = GameClient()->m_FastPractice.ResolvePracticeCharacterCore(ClientId, &pPracticeCore, Tick);
			if(!InPractice && (!Character.m_Active || !Character.m_HasExtendedData))
				continue;

			const int FreezeEnd = InPractice ? pPracticeCore->m_FreezeEnd : Character.m_ExtendedData.m_FreezeEnd;
			if(FreezeOverlay(FreezeEnd, g_Config.m_ClShowFreezeBars, g_Config.m_ClFreezeStars) != EFreezeOverlay::STARS || FreezeEnd <= Tick)
				continue;

			const auto &ClientData = GameClient()->m_aClients[ClientId];
			const bool InFreezeArea = InPractice ? pPracticeCore->m_IsInFreeze :
							       ClientData.m_Predicted.m_IsInFreeze || (Character.m_ExtendedData.m_Flags & CHARACTERFLAG_IN_FREEZE) != 0;
			aFreezeAlpha[ClientId] = FreezeOverlayAlpha(GameClient()->OtherTeamAlpha(ClientId), InFreezeArea, g_Config.m_ClFreezeBarsAlphaInsideFreeze);
			if(aFreezeAlpha[ClientId] > 0.0f)
			{
				const int64_t Seconds = FreezeCountdownStars(static_cast<int64_t>(FreezeEnd) - Tick, TickSpeed);
				aFreezeBurst[ClientId] = FreezeEnd - (Seconds - 1) * TickSpeed;
				aFreezeStarAmount[ClientId] = static_cast<int>(std::min<int64_t>(Seconds, MAX_ITEMS));
			}
		}
	}

	for(CItem &Item : m_vItems)
		Item.m_RemainingLife -= LifeAdjustment;
	m_vItems.erase(std::remove_if(m_vItems.begin(), m_vItems.end(),
			       [&](const CItem &Item) {
				       const int ClientId = Item.m_FreezeStarClientId;
				       const bool BurstEnded = ClientId >= 0 && aFreezeBurst[ClientId] != m_aLastFreezeBurst[ClientId];
				       return Item.m_RemainingLife <= 0.0f || BurstEnded;
			       }),
		m_vItems.end());

	for(int ClientId = 0; ClientId < MAX_CLIENTS; ++ClientId)
	{
		const int64_t Burst = aFreezeBurst[ClientId];
		if(Burst >= 0 && Burst != m_aLastFreezeBurst[ClientId])
			AppendFreezeStars(m_vItems, GameClient()->m_aClients[ClientId].m_RenderPos, Burst, aFreezeStarAmount[ClientId], ClientId);
		m_aLastFreezeBurst[ClientId] = Burst;
	}

	for(const CItem &Item : m_vItems)
	{
		const vec2 Pos = ItemPosition(Item, 1.0f);
		if(!ScreenRect.Inside(Pos))
			continue;

		const float Alpha = Item.m_FreezeStarClientId >= 0 ? aFreezeAlpha[Item.m_FreezeStarClientId] : 1.0f;
		DrawItem(Item, Pos, 1.0f, Alpha);
	}

	Graphics()->QuadsSetRotation(0.0f);
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
}

void CDamageInd::RenderFreezeStarsPreview(const vec2 Pos, const int64_t BurstIndex, const int Amount, const float TimeSinceBurst, const float Alpha, const float Scale) const
{
	if(!g_Config.m_ClFreezeStars || m_DamageIndQuadContainerIndex < 0 || Scale <= 0.0f || Alpha <= 0.0f)
		return;

	const float RemainingLife = FREEZE_STAR_BURST_DURATION - TimeSinceBurst;
	if(RemainingLife <= 0.0f)
		return;

	std::vector<CItem> Items;
	Items.reserve(Amount);
	AppendFreezeStars(Items, Pos, BurstIndex, Amount);

	Graphics()->TextureSet(GameClient()->m_GameSkin.m_aSpriteStars[0]);
	for(CItem &Item : Items)
	{
		Item.m_RemainingLife = RemainingLife;
		DrawItem(Item, ItemPosition(Item, Scale), Scale, Alpha);
	}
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
	std::fill_n(m_aLastFreezeBurst, MAX_CLIENTS, -1);
}
