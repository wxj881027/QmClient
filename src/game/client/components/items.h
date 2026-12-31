/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_ITEMS_H
#define GAME_CLIENT_COMPONENTS_ITEMS_H

#include <base/color.h>

#include <engine/graphics.h>

#include <generated/protocol.h>

#include <game/client/client_scene_time.h>
#include <game/client/component.h>

class CProjectileData;
class CLaserData;

class CItems : public CComponent
{
	class CSpriteBatch;
	void RenderProjectile(CSpriteBatch &Sprites, const CProjectileData *pCurrent, int ItemId, const CScreenRect &ScreenRect, int ViewTick = -1);
	void RenderPickup(CSpriteBatch &Sprites, const CNetObj_Pickup *pPrev, const CNetObj_Pickup *pCurrent, bool IsPredicted, int Flags, int ViewTick = -1);
	void RenderFlags();
	void RenderFlag(const CNetObj_Flag *pPrev, const CNetObj_Flag *pCurrent, const CNetObj_GameData *pPrevGameData, const CNetObj_GameData *pCurGameData);
	// ViewTick >= 0：用影子回放播放头计算激光脉动，而不是主世界实时 tick。
	// AlphaScale：影子机关半透明叠在可玩世界上，避免两条时间线的机关互相盖住。
	void RenderLaser(CSpriteBatch &Sprites, const CLaserData *pCurrent, bool IsPredicted = false, float AlphaScale = 1.0f, int ViewTick = -1);

	int m_ItemsQuadContainerIndex;
	CSceneAnimationTime::CPhase m_GrenadeSpin{4.0 * std::numbers::pi};
	CSceneAnimationTime::CPhase m_PickupBob{2.0};

public:
	int Sizeof() const override { return sizeof(*this); }
	void OnReset() override
	{
		m_GrenadeSpin.Reset();
		m_PickupBob.Reset();
	}
	void OnRender() override;
	void RenderView(const CScreenRect &ScreenRect);
	void OnInit() override;

	void ReconstructSmokeTrail(const CProjectileData *pCurrent, int DestroyTick);
	// 编辑器省略辉光参数时继续使用普通光束。
	void RenderLaser(vec2 From, vec2 Pos, ColorRGBA OuterColor, ColorRGBA InnerColor, float TicksBody, float TicksHead, int Type, float GlowIntensity = -1.0f) const;

private:
	int m_BlueFlagOffset;
	int m_RedFlagOffset;
	int m_PickupHealthOffset;
	int m_PickupArmorOffset;
	int m_PickupFreezeOffset;
	int m_aPickupWeaponOffset[NUM_WEAPONS];
	int m_PickupNinjaOffset;
	int m_aPickupWeaponArmorOffset[4];
	int m_ProjectileOffset;
	int m_aParticleSplatOffset[3];
	int m_DoorHeadOffset;
	int m_PulleyHeadOffset;
	int m_FreezeHeadOffset;

	friend class CQmRenderHelpers;
};

#endif
