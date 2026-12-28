#include "components/assets_resource_registry.h"
#include "gameclient.h"

#include <base/log.h>
#include <base/str.h>

#include <engine/gfx/image_manipulation.h>
#include <engine/graphics.h>
#include <engine/image.h>
#include <engine/shared/config.h>
#include <engine/storage.h>

#include <generated/client_data.h>
#include <generated/client_data7.h>

#include <optional>
#include <utility>

namespace
{
	// 和 LoadSpriteTexture 采用同样的格坐标及空白格回退条件，截取最终显示的材质。
	qm_glint::SSource GlintSource(const CImageInfo &Image, const std::optional<CImageInfo> &Fallback, const CDataSprite *pSprite)
	{
		if(!pSprite || !pSprite->m_pSet)
			return {};
		const auto Capture = [&](const CImageInfo &Atlas) {
			size_t X, Y, W, H;
			if(!ResolveSpritePixelRect(Atlas.m_Width, Atlas.m_Height, pSprite->m_pSet->m_Gridx, pSprite->m_pSet->m_Gridy,
				   pSprite->m_X, pSprite->m_Y, pSprite->m_W, pSprite->m_H, X, Y, W, H))
				return qm_glint::SSource{};
			return qm_glint::Capture(Atlas, X, Y, W, H);
		};
		auto Source = Capture(Image);
		if(!Source.m_Colors && Fallback && g_Config.m_QmBlankAssetFallback)
			return Capture(*Fallback);
		return Source;
	}
}

CGameClient::CImageAsset CGameClient::LoadAssetFromPath(const char *pPath, bool AsDir, int AssetId, const char *pDirectory) const
{
	CImageAsset LoadedAsset;
	LoadedAsset.m_IsBlank = IsBlankAssetName(pPath);
	LoadedAsset.m_IsDefault = str_comp(pPath, "default") == 0 || LoadedAsset.m_IsBlank;
	if(LoadedAsset.m_IsDefault)
	{
		str_copy(LoadedAsset.m_aPath, g_pData->m_aImages[AssetId].m_pFilename);
	}
	else if(AsDir)
	{
		str_format(LoadedAsset.m_aPath, sizeof(LoadedAsset.m_aPath), "assets/%s/%s/%s", pDirectory, pPath, g_pData->m_aImages[AssetId].m_pFilename);
	}
	else
	{
		str_format(LoadedAsset.m_aPath, sizeof(LoadedAsset.m_aPath), "assets/%s/%s.png", pDirectory, pPath);
	}

	Graphics()->LoadPng(LoadedAsset.m_ImageInfo, LoadedAsset.m_aPath, IStorage::TYPE_ALL);
	return LoadedAsset;
}

void CGameClient::LoadGameSkin(const char *pPath, bool AsDir)
{
	CImageAsset LoadedAsset = LoadAssetFromPath(pPath, AsDir, IMAGE_GAME, "game");
	CImageInfo &ImgInfo = LoadedAsset.m_ImageInfo;
	const bool PngLoaded = LoadedAsset.IsLoaded();
	const bool IsDefault = LoadedAsset.m_IsDefault;
	const bool IsBlankAsset = LoadedAsset.m_IsBlank;
	// 开关打开时 blank 直接按默认图加载（不清空、不再另解码一份回退源），结果等价且省一半解码。
	if(IsBlankAsset && PngLoaded && g_Config.m_QmBlankAssetFallback == 0)
		ClearImageToTransparent(ImgInfo);

	const bool ImageValid = PngLoaded &&
				Graphics()->CheckImageDivisibility(LoadedAsset.m_aPath, ImgInfo, g_pData->m_aSprites[SPRITE_HEALTH_FULL].m_pSet->m_Gridx, g_pData->m_aSprites[SPRITE_HEALTH_FULL].m_pSet->m_Gridy, true) &&
				Graphics()->IsImageFormatRgba(LoadedAsset.m_aPath, ImgInfo);
	if(!ImageValid && !IsDefault)
	{
		ImgInfo.Free();
		if(PngLoaded || AsDir)
			LoadGameSkin("default");
		else
			LoadGameSkin(pPath, true);
		return;
	}

	if(ImageValid && m_GameSkin.m_Loaded)
	{
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteHealthFull);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteHealthEmpty);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteArmorFull);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteArmorEmpty);

		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponHammerCursor);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponGunCursor);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponShotgunCursor);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponGrenadeCursor);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponNinjaCursor);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponLaserCursor);

		for(auto &SpriteWeaponCursor : m_GameSkin.m_aSpriteWeaponCursors)
		{
			SpriteWeaponCursor = IGraphics::CTextureHandle();
		}

		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteHookChain);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteHookHead);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponHammer);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponGun);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponShotgun);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponGrenade);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponNinja);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponLaser);

		for(auto &SpriteWeapon : m_GameSkin.m_aSpriteWeapons)
		{
			SpriteWeapon = IGraphics::CTextureHandle();
		}

		for(auto &SpriteParticle : m_GameSkin.m_aSpriteParticles)
		{
			Graphics()->UnloadTexture(&SpriteParticle);
		}

		for(auto &SpriteStar : m_GameSkin.m_aSpriteStars)
		{
			Graphics()->UnloadTexture(&SpriteStar);
		}

		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponGunProjectile);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponShotgunProjectile);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponGrenadeProjectile);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponHammerProjectile);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponNinjaProjectile);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponLaserProjectile);

		for(auto &SpriteWeaponProjectile : m_GameSkin.m_aSpriteWeaponProjectiles)
		{
			SpriteWeaponProjectile = IGraphics::CTextureHandle();
		}

		for(int i = 0; i < 3; ++i)
		{
			Graphics()->UnloadTexture(&m_GameSkin.m_aSpriteWeaponGunMuzzles[i]);
			Graphics()->UnloadTexture(&m_GameSkin.m_aSpriteWeaponShotgunMuzzles[i]);
			Graphics()->UnloadTexture(&m_GameSkin.m_aaSpriteWeaponNinjaMuzzles[i]);

			for(auto &SpriteWeaponsMuzzle : m_GameSkin.m_aaSpriteWeaponsMuzzles)
			{
				SpriteWeaponsMuzzle[i] = IGraphics::CTextureHandle();
			}
		}

		Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupHealth);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupFreeze);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupArmor);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupArmorShotgun);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupArmorGrenade);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupArmorLaser);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupArmorNinja);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupGrenade);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupShotgun);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupLaser);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupNinja);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupGun);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupHammer);

		for(auto &SpritePickupWeapon : m_GameSkin.m_aSpritePickupWeapons)
		{
			SpritePickupWeapon = IGraphics::CTextureHandle();
		}

		for(auto &SpritePickupWeaponArmor : m_GameSkin.m_aSpritePickupWeaponArmor)
		{
			SpritePickupWeaponArmor = IGraphics::CTextureHandle();
		}

		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteFlagBlue);
		Graphics()->UnloadTexture(&m_GameSkin.m_SpriteFlagRed);

		if(m_GameSkin.IsSixup())
		{
			Graphics()->UnloadTexture(&m_GameSkin.m_SpriteNinjaBarFullLeft);
			Graphics()->UnloadTexture(&m_GameSkin.m_SpriteNinjaBarFull);
			Graphics()->UnloadTexture(&m_GameSkin.m_SpriteNinjaBarEmpty);
			Graphics()->UnloadTexture(&m_GameSkin.m_SpriteNinjaBarEmptyRight);
		}

		m_GameSkin.m_Loaded = false;
	}

	const CDataSprite &FreezePickup = g_pData->m_aSprites[SPRITE_PICKUP_FREEZE];
	const bool AllowBlankFallback = g_Config.m_QmBlankAssetFallback != 0;
	const bool ReplaceFreezePickup = ImageValid && NeedsGameFreezePickupFallback(ImgInfo, FreezePickup, !IsDefault && !IsBlankAsset);
	std::optional<CImageInfo> DefaultAtlas;
	if(ImageValid && !IsDefault && (AllowBlankFallback || ReplaceFreezePickup))
	{
		CImageInfo ImgDefaultInfo;
		if(Graphics()->LoadPng(ImgDefaultInfo, g_pData->m_aImages[IMAGE_GAME].m_pFilename, IStorage::TYPE_ALL))
			DefaultAtlas = std::move(ImgDefaultInfo);
	}
	// 仅为缺失雪花解码默认图集时，其余槽位仍遵循空白素材回退设置。
	const std::optional<CImageInfo> NoFallback;
	const auto &FallbackImgInfo = AllowBlankFallback ? DefaultAtlas : NoFallback;

	if(ImageValid)
	{
		m_GameSkin.m_SpriteHealthFull = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HEALTH_FULL]);
		m_GameSkin.m_SpriteHealthEmpty = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HEALTH_EMPTY]);
		m_GameSkin.m_SpriteArmorFull = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_ARMOR_FULL]);
		m_GameSkin.m_SpriteArmorEmpty = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_ARMOR_EMPTY]);

		m_GameSkin.m_SpriteWeaponHammerCursor = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_HAMMER_CURSOR]);
		m_GameSkin.m_SpriteWeaponGunCursor = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_GUN_CURSOR]);
		m_GameSkin.m_SpriteWeaponShotgunCursor = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_SHOTGUN_CURSOR]);
		m_GameSkin.m_SpriteWeaponGrenadeCursor = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_GRENADE_CURSOR]);
		m_GameSkin.m_SpriteWeaponNinjaCursor = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_NINJA_CURSOR]);
		m_GameSkin.m_SpriteWeaponLaserCursor = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_LASER_CURSOR]);

		m_GameSkin.m_aSpriteWeaponCursors[0] = m_GameSkin.m_SpriteWeaponHammerCursor;
		m_GameSkin.m_aSpriteWeaponCursors[1] = m_GameSkin.m_SpriteWeaponGunCursor;
		m_GameSkin.m_aSpriteWeaponCursors[2] = m_GameSkin.m_SpriteWeaponShotgunCursor;
		m_GameSkin.m_aSpriteWeaponCursors[3] = m_GameSkin.m_SpriteWeaponGrenadeCursor;
		m_GameSkin.m_aSpriteWeaponCursors[4] = m_GameSkin.m_SpriteWeaponLaserCursor;
		m_GameSkin.m_aSpriteWeaponCursors[5] = m_GameSkin.m_SpriteWeaponNinjaCursor;

		// weapons and hook
		m_GameSkin.m_SpriteHookChain = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HOOK_CHAIN]);
		m_GameSkin.m_SpriteHookHead = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HOOK_HEAD]);
		m_GameSkin.m_SpriteWeaponHammer = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_HAMMER_BODY]);
		m_GameSkin.m_SpriteWeaponGun = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_GUN_BODY]);
		m_GameSkin.m_SpriteWeaponShotgun = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_SHOTGUN_BODY]);
		m_GameSkin.m_SpriteWeaponGrenade = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_GRENADE_BODY]);
		m_GameSkin.m_SpriteWeaponNinja = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_NINJA_BODY]);
		m_GameSkin.m_SpriteWeaponLaser = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_LASER_BODY]);

		m_GameSkin.m_aSpriteWeapons[0] = m_GameSkin.m_SpriteWeaponHammer;
		m_GameSkin.m_aSpriteWeapons[1] = m_GameSkin.m_SpriteWeaponGun;
		m_GameSkin.m_aSpriteWeapons[2] = m_GameSkin.m_SpriteWeaponShotgun;
		m_GameSkin.m_aSpriteWeapons[3] = m_GameSkin.m_SpriteWeaponGrenade;
		m_GameSkin.m_aSpriteWeapons[4] = m_GameSkin.m_SpriteWeaponLaser;
		m_GameSkin.m_aSpriteWeapons[5] = m_GameSkin.m_SpriteWeaponNinja;

		// particles
		for(int i = 0; i < 9; ++i)
		{
			m_GameSkin.m_aSpriteParticles[i] = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PART1 + i]);
		}

		// stars
		for(int i = 0; i < 3; ++i)
		{
			m_GameSkin.m_aSpriteStars[i] = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_STAR1 + i]);
		}

		// projectiles
		m_GameSkin.m_SpriteWeaponGunProjectile = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_GUN_PROJ]);
		m_GameSkin.m_SpriteWeaponShotgunProjectile = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_SHOTGUN_PROJ]);
		m_GameSkin.m_SpriteWeaponGrenadeProjectile = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_GRENADE_PROJ]);

		// these weapons have no projectiles
		m_GameSkin.m_SpriteWeaponHammerProjectile = IGraphics::CTextureHandle();
		m_GameSkin.m_SpriteWeaponNinjaProjectile = IGraphics::CTextureHandle();

		m_GameSkin.m_SpriteWeaponLaserProjectile = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_LASER_PROJ]);

		m_GameSkin.m_aSpriteWeaponProjectiles[0] = m_GameSkin.m_SpriteWeaponHammerProjectile;
		m_GameSkin.m_aSpriteWeaponProjectiles[1] = m_GameSkin.m_SpriteWeaponGunProjectile;
		m_GameSkin.m_aSpriteWeaponProjectiles[2] = m_GameSkin.m_SpriteWeaponShotgunProjectile;
		m_GameSkin.m_aSpriteWeaponProjectiles[3] = m_GameSkin.m_SpriteWeaponGrenadeProjectile;
		m_GameSkin.m_aSpriteWeaponProjectiles[4] = m_GameSkin.m_SpriteWeaponLaserProjectile;
		m_GameSkin.m_aSpriteWeaponProjectiles[5] = m_GameSkin.m_SpriteWeaponNinjaProjectile;

		// muzzles
		for(int i = 0; i < 3; ++i)
		{
			m_GameSkin.m_aSpriteWeaponGunMuzzles[i] = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_GUN_MUZZLE1 + i]);
			m_GameSkin.m_aSpriteWeaponShotgunMuzzles[i] = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_SHOTGUN_MUZZLE1 + i]);
			m_GameSkin.m_aaSpriteWeaponNinjaMuzzles[i] = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_NINJA_MUZZLE1 + i]);

			m_GameSkin.m_aaSpriteWeaponsMuzzles[1][i] = m_GameSkin.m_aSpriteWeaponGunMuzzles[i];
			m_GameSkin.m_aaSpriteWeaponsMuzzles[2][i] = m_GameSkin.m_aSpriteWeaponShotgunMuzzles[i];
			m_GameSkin.m_aaSpriteWeaponsMuzzles[5][i] = m_GameSkin.m_aaSpriteWeaponNinjaMuzzles[i];
		}

		// pickups
		m_GameSkin.m_SpritePickupHealth = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_HEALTH]);
		m_GameSkin.m_SpritePickupFreeze = ReplaceFreezePickup && DefaultAtlas ?
						      Graphics()->LoadSpriteTexture(*DefaultAtlas, std::nullopt, &FreezePickup) :
						      Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &FreezePickup);
		m_GameSkin.m_SpritePickupArmor = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_ARMOR]);
		m_GameSkin.m_SpritePickupHammer = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_HAMMER]);
		m_GameSkin.m_SpritePickupGun = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_GUN]);
		m_GameSkin.m_SpritePickupShotgun = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_SHOTGUN]);
		m_GameSkin.m_SpritePickupGrenade = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_GRENADE]);
		m_GameSkin.m_SpritePickupLaser = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_LASER]);
		m_GameSkin.m_SpritePickupNinja = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_NINJA]);
		m_GameSkin.m_SpritePickupArmorShotgun = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_ARMOR_SHOTGUN]);
		m_GameSkin.m_SpritePickupArmorGrenade = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_ARMOR_GRENADE]);
		m_GameSkin.m_SpritePickupArmorNinja = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_ARMOR_NINJA]);
		m_GameSkin.m_SpritePickupArmorLaser = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_ARMOR_LASER]);

		m_GameSkin.m_aSpritePickupWeapons[0] = m_GameSkin.m_SpritePickupHammer;
		m_GameSkin.m_aSpritePickupWeapons[1] = m_GameSkin.m_SpritePickupGun;
		m_GameSkin.m_aSpritePickupWeapons[2] = m_GameSkin.m_SpritePickupShotgun;
		m_GameSkin.m_aSpritePickupWeapons[3] = m_GameSkin.m_SpritePickupGrenade;
		m_GameSkin.m_aSpritePickupWeapons[4] = m_GameSkin.m_SpritePickupLaser;
		m_GameSkin.m_aSpritePickupWeapons[5] = m_GameSkin.m_SpritePickupNinja;

		m_GameSkin.m_aSpritePickupWeaponArmor[0] = m_GameSkin.m_SpritePickupArmorShotgun;
		m_GameSkin.m_aSpritePickupWeaponArmor[1] = m_GameSkin.m_SpritePickupArmorGrenade;
		m_GameSkin.m_aSpritePickupWeaponArmor[2] = m_GameSkin.m_SpritePickupArmorNinja;
		m_GameSkin.m_aSpritePickupWeaponArmor[3] = m_GameSkin.m_SpritePickupArmorLaser;

		// flags
		m_GameSkin.m_SpriteFlagBlue = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_FLAG_BLUE]);
		m_GameSkin.m_SpriteFlagRed = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_FLAG_RED]);

		// ninja bar (0.7)
		if(!Graphics()->IsSpriteTextureFullyTransparent(ImgInfo, &client_data7::g_pData->m_aSprites[client_data7::SPRITE_NINJA_BAR_FULL_LEFT]) ||
			!Graphics()->IsSpriteTextureFullyTransparent(ImgInfo, &client_data7::g_pData->m_aSprites[client_data7::SPRITE_NINJA_BAR_FULL]) ||
			!Graphics()->IsSpriteTextureFullyTransparent(ImgInfo, &client_data7::g_pData->m_aSprites[client_data7::SPRITE_NINJA_BAR_EMPTY]) ||
			!Graphics()->IsSpriteTextureFullyTransparent(ImgInfo, &client_data7::g_pData->m_aSprites[client_data7::SPRITE_NINJA_BAR_EMPTY_RIGHT]))
		{
			m_GameSkin.m_SpriteNinjaBarFullLeft = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &client_data7::g_pData->m_aSprites[client_data7::SPRITE_NINJA_BAR_FULL_LEFT]);
			m_GameSkin.m_SpriteNinjaBarFull = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &client_data7::g_pData->m_aSprites[client_data7::SPRITE_NINJA_BAR_FULL]);
			m_GameSkin.m_SpriteNinjaBarEmpty = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &client_data7::g_pData->m_aSprites[client_data7::SPRITE_NINJA_BAR_EMPTY]);
			m_GameSkin.m_SpriteNinjaBarEmptyRight = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &client_data7::g_pData->m_aSprites[client_data7::SPRITE_NINJA_BAR_EMPTY_RIGHT]);
		}

		m_Glint.Replace(*Graphics(), qm_glint::HOOK, 0, GlintSource(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HOOK_HEAD]));
		m_Glint.Replace(*Graphics(), qm_glint::HOOK, 1, GlintSource(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HOOK_CHAIN]));
		static_assert(NUM_WEAPONS == 6 && (int)WEAPON_NINJA == (int)qm_glint::NINJA);
		for(int i = 0; i < NUM_WEAPONS; ++i)
		{
			const auto &Weapon = g_pData->m_Weapons.m_aId[i];
			m_Glint.Replace(*Graphics(), (qm_glint::ETarget)i, 0, GlintSource(ImgInfo, FallbackImgInfo, Weapon.m_pSpriteBody));
			m_Glint.Replace(*Graphics(), qm_glint::CROSSHAIR, i, GlintSource(ImgInfo, FallbackImgInfo, Weapon.m_pSpriteCursor));
		}
		for(int i = 0; i < 3; ++i)
			m_Glint.Replace(*Graphics(), qm_glint::SLASH, i, GlintSource(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_NINJA_MUZZLE1 + i]));
		m_GameSkin.m_Loaded = true;
	}
	ImgInfo.Free();
	if(DefaultAtlas)
		DefaultAtlas->Free();
}

void CGameClient::LoadEmoticonsSkin(const char *pPath, bool AsDir)
{
	CImageAsset LoadedAsset = LoadAssetFromPath(pPath, AsDir, IMAGE_EMOTICONS, "emoticons");
	CImageInfo &ImgInfo = LoadedAsset.m_ImageInfo;
	const bool PngLoaded = LoadedAsset.IsLoaded();
	const bool IsDefault = LoadedAsset.m_IsDefault;
	const bool IsBlankAsset = LoadedAsset.m_IsBlank;
	// 开关打开时 blank 直接按默认图加载（不清空、不再另解码一份回退源），结果等价且省一半解码。
	if(IsBlankAsset && PngLoaded && g_Config.m_QmBlankAssetFallback == 0)
		ClearImageToTransparent(ImgInfo);

	const bool ImageValid = PngLoaded &&
				Graphics()->CheckImageDivisibility(LoadedAsset.m_aPath, ImgInfo, g_pData->m_aSprites[SPRITE_OOP].m_pSet->m_Gridx, g_pData->m_aSprites[SPRITE_OOP].m_pSet->m_Gridy, true) &&
				Graphics()->IsImageFormatRgba(LoadedAsset.m_aPath, ImgInfo);
	if(!ImageValid && !IsDefault)
	{
		ImgInfo.Free();
		if(PngLoaded || AsDir)
			LoadEmoticonsSkin("default");
		else
			LoadEmoticonsSkin(pPath, true);
		return;
	}

	if(ImageValid && m_EmoticonsSkin.m_Loaded)
	{
		for(auto &SpriteEmoticon : m_EmoticonsSkin.m_aSpriteEmoticons)
			Graphics()->UnloadTexture(&SpriteEmoticon);

		m_EmoticonsSkin.m_Loaded = false;
	}

	// 为不可见资源准备默认图回退。回退图必须是**同一图集**的默认文件：
	// sprite 的格坐标按各自 set 的网格换算，换成别的图集（列数不同）会取到完全不相干的区域。
	std::optional<CImageInfo> FallbackImgInfo;
	// 只有开关打开时才需要回退来源；关闭时（默认）不解码这张默认图集，省下它的内存与解码时间。
	if(g_Config.m_QmBlankAssetFallback != 0 && ImageValid && !IsDefault)
	{
		CImageInfo ImgDefaultInfo;
		if(Graphics()->LoadPng(ImgDefaultInfo, g_pData->m_aImages[IMAGE_EMOTICONS].m_pFilename, IStorage::TYPE_ALL))
			FallbackImgInfo = std::move(ImgDefaultInfo);
	}

	if(ImageValid)
	{
		// 表情属装饰性资源：默认（qm_blank_asset_fallback 关闭）时皮肤作者有意留空的格子保持空白；
		// 打开开关才按官方行为用同图集默认图的同位置贴图补齐。回退成功的那条日志由引擎打印。
		for(int i = 0; i < 16; ++i)
		{
			const auto *pSprite = &g_pData->m_aSprites[SPRITE_OOP + i];
			// 空白材质整张留空是用户显式选择的结果，不必逐格告警。
			if(!IsBlankAsset && Graphics()->IsSpriteTextureFullyTransparent(ImgInfo, pSprite) &&
				(g_Config.m_QmBlankAssetFallback == 0 || !FallbackImgInfo.has_value()))
				log_warn("graphics", "Emoticon asset '%s' is empty and stays blank", pSprite->m_pName);
			m_EmoticonsSkin.m_aSpriteEmoticons[i] = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, pSprite);
			m_Emoticon.SetCollisionMask(i, ImgInfo, *pSprite, FallbackImgInfo.has_value() ? &FallbackImgInfo.value() : nullptr);
		}

		m_EmoticonsSkin.m_Loaded = true;
	}
	ImgInfo.Free();
	if(FallbackImgInfo.has_value())
		FallbackImgInfo.value().Free();
}

void CGameClient::LoadParticlesSkin(const char *pPath, bool AsDir)
{
	CImageAsset LoadedAsset = LoadAssetFromPath(pPath, AsDir, IMAGE_PARTICLES, "particles");
	CImageInfo &ImgInfo = LoadedAsset.m_ImageInfo;
	const bool PngLoaded = LoadedAsset.IsLoaded();
	const bool IsDefault = LoadedAsset.m_IsDefault;
	const bool IsBlankAsset = LoadedAsset.m_IsBlank;
	// 开关打开时 blank 直接按默认图加载（不清空、不再另解码一份回退源），结果等价且省一半解码。
	if(IsBlankAsset && PngLoaded && g_Config.m_QmBlankAssetFallback == 0)
		ClearImageToTransparent(ImgInfo);

	// 为不可见资源准备默认图回退。回退图必须是**同一图集**的默认文件：
	// sprite 的格坐标按各自 set 的网格换算，换成别的图集（列数不同）会取到完全不相干的区域。
	std::optional<CImageInfo> FallbackImgInfo;
	// 只有开关打开时才需要回退来源；关闭时（默认）不解码这张默认图集，省下它的内存与解码时间。
	if(g_Config.m_QmBlankAssetFallback != 0 && PngLoaded && !IsDefault)
	{
		CImageInfo ImgDefaultInfo;
		if(Graphics()->LoadPng(ImgDefaultInfo, g_pData->m_aImages[IMAGE_PARTICLES].m_pFilename, IStorage::TYPE_ALL))
			FallbackImgInfo = std::move(ImgDefaultInfo);
	}
	const bool ValidImage = PngLoaded && Graphics()->CheckImageDivisibility(LoadedAsset.m_aPath, ImgInfo, g_pData->m_aSprites[SPRITE_PART_SLICE].m_pSet->m_Gridx, g_pData->m_aSprites[SPRITE_PART_SLICE].m_pSet->m_Gridy, true) && Graphics()->IsImageFormatRgba(LoadedAsset.m_aPath, ImgInfo);
	if(!ValidImage && !IsDefault)
	{
		ImgInfo.Free();
		if(AsDir)
			LoadParticlesSkin("default");
		else
			LoadParticlesSkin(pPath, true);
	}
	else if(ValidImage)
	{
		auto UnloadParticleSkin = [this](CParticlesSkin &Skin) {
			Graphics()->UnloadTexture(&Skin.m_SpriteParticleSlice);
			Graphics()->UnloadTexture(&Skin.m_SpriteParticleBall);
			for(auto &Texture : Skin.m_aSpriteParticleSplat)
				Graphics()->UnloadTexture(&Texture);
			Graphics()->UnloadTexture(&Skin.m_SpriteParticleSmoke);
			Graphics()->UnloadTexture(&Skin.m_SpriteParticleShell);
			Graphics()->UnloadTexture(&Skin.m_SpriteParticleExpl);
			Graphics()->UnloadTexture(&Skin.m_SpriteParticleAirJump);
			Graphics()->UnloadTexture(&Skin.m_SpriteParticleHit);
		};
		CParticlesSkin Candidate;
		Candidate.m_SpriteParticleSlice = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PART_SLICE]);
		Candidate.m_SpriteParticleBall = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PART_BALL]);
		for(int i = 0; i < 3; ++i)
			Candidate.m_aSpriteParticleSplat[i] = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PART_SPLAT01 + i]);
		Candidate.m_SpriteParticleSmoke = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PART_SMOKE]);
		Candidate.m_SpriteParticleShell = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PART_SHELL]);
		Candidate.m_SpriteParticleExpl = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PART_EXPL01]);
		Candidate.m_SpriteParticleAirJump = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PART_AIRJUMP]);
		Candidate.m_SpriteParticleHit = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PART_HIT01]);

		Candidate.m_aSpriteParticles[0] = Candidate.m_SpriteParticleSlice;
		Candidate.m_aSpriteParticles[1] = Candidate.m_SpriteParticleBall;
		for(int i = 0; i < 3; ++i)
			Candidate.m_aSpriteParticles[2 + i] = Candidate.m_aSpriteParticleSplat[i];
		Candidate.m_aSpriteParticles[5] = Candidate.m_SpriteParticleSmoke;
		Candidate.m_aSpriteParticles[6] = Candidate.m_SpriteParticleShell;
		Candidate.m_aSpriteParticles[7] = Candidate.m_SpriteParticleExpl;
		Candidate.m_aSpriteParticles[8] = Candidate.m_SpriteParticleAirJump;
		Candidate.m_aSpriteParticles[9] = Candidate.m_SpriteParticleHit;

		bool CandidateValid = true;
		for(const auto &Texture : Candidate.m_aSpriteParticles)
			CandidateValid &= Texture.IsValid();
		if(CandidateValid)
		{
			if(m_ParticlesSkin.m_Loaded)
				UnloadParticleSkin(m_ParticlesSkin);
			m_ParticlesSkin = Candidate;
			m_ParticlesSkin.m_Loaded = true;
			for(int i = 0; i < (int)std::size(Candidate.m_aSpriteParticles); ++i)
				m_Glint.Replace(*Graphics(), qm_glint::PARTICLES, i, GlintSource(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PART_SLICE + i]));
		}
		else
		{
			UnloadParticleSkin(Candidate);
			if(!IsDefault)
				LoadParticlesSkin("default");
		}
	}
	ImgInfo.Free();
	if(FallbackImgInfo.has_value())
		FallbackImgInfo.value().Free();
}

void CGameClient::LoadHudSkin(const char *pPath, bool AsDir)
{
	CImageAsset LoadedAsset = LoadAssetFromPath(pPath, AsDir, IMAGE_HUD, "hud");
	CImageInfo &ImgInfo = LoadedAsset.m_ImageInfo;
	const bool PngLoaded = LoadedAsset.IsLoaded();
	const bool IsDefault = LoadedAsset.m_IsDefault;
	const bool IsBlankAsset = LoadedAsset.m_IsBlank;
	// 开关打开时 blank 直接按默认图加载（不清空、不再另解码一份回退源），结果等价且省一半解码。
	if(IsBlankAsset && PngLoaded && g_Config.m_QmBlankAssetFallback == 0)
		ClearImageToTransparent(ImgInfo);

	const bool ImageValid = PngLoaded &&
				Graphics()->CheckImageDivisibility(LoadedAsset.m_aPath, ImgInfo, g_pData->m_aSprites[SPRITE_HUD_AIRJUMP].m_pSet->m_Gridx, g_pData->m_aSprites[SPRITE_HUD_AIRJUMP].m_pSet->m_Gridy, true) &&
				Graphics()->IsImageFormatRgba(LoadedAsset.m_aPath, ImgInfo);
	if(!ImageValid && !IsDefault)
	{
		ImgInfo.Free();
		if(PngLoaded || AsDir)
			LoadHudSkin("default");
		else
			LoadHudSkin(pPath, true);
		return;
	}

	if(ImageValid && m_HudSkin.m_Loaded)
	{
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudAirjump);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudAirjumpEmpty);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudSolo);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudCollisionDisabled);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudEndlessJump);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudEndlessHook);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudJetpack);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudFreezeBarFullLeft);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudFreezeBarFull);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudFreezeBarEmpty);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudFreezeBarEmptyRight);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudNinjaBarFullLeft);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudNinjaBarFull);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudNinjaBarEmpty);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudNinjaBarEmptyRight);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudHookHitDisabled);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudHammerHitDisabled);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudShotgunHitDisabled);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudGrenadeHitDisabled);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudLaserHitDisabled);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudGunHitDisabled);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudDeepFrozen);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudLiveFrozen);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudTeleportGrenade);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudTeleportGun);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudTeleportLaser);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudPracticeMode);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudLockMode);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudTeam0Mode);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudDummyHammer);
		Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudDummyCopy);
		m_HudSkin.m_Loaded = false;
	}

	// 为不可见资源准备默认图回退。回退图必须是**同一图集**的默认文件：
	// sprite 的格坐标按各自 set 的网格换算，换成别的图集（列数不同）会取到完全不相干的区域。
	std::optional<CImageInfo> FallbackImgInfo;
	// 只有开关打开时才需要回退来源；关闭时（默认）不解码这张默认图集，省下它的内存与解码时间。
	if(g_Config.m_QmBlankAssetFallback != 0 && ImageValid && !IsDefault)
	{
		CImageInfo ImgDefaultInfo;
		if(Graphics()->LoadPng(ImgDefaultInfo, g_pData->m_aImages[IMAGE_HUD].m_pFilename, IStorage::TYPE_ALL))
			FallbackImgInfo = std::move(ImgDefaultInfo);
	}

	if(ImageValid)
	{
		// HUD 图标是装饰性状态提示，且 set_hud 一直在新增 sprite（lock / team0 / practice /
		// dummy 等都是后加的），旧皮肤这些格子空白属常态，不是资源损坏。皮肤是"完整替换"
		// 语义：回退默认图会让作者有意留空（想隐藏某图标）的格子又冒出来，还会混入默认皮肤
		// 的风格。因此这里有意偏离上游（上游会把全透明区域换成同图集默认图）——保持空白，
		// 只在日志中提示，便于排查真正损坏的资源。
		// 是否回退由 qm_blank_asset_fallback 决定：默认关闭时保持上面的「留空即隐藏某图标」语义，
		// 打开时按官方行为用同图集默认图同位置的贴图补齐空白格（回退成功的日志由引擎打印）。
		for(int SpriteId = SPRITE_HUD_AIRJUMP; SpriteId <= SPRITE_HUD_TEAM0_MODE; SpriteId++)
		{
			const auto *pSprite = &g_pData->m_aSprites[SpriteId];
			// 空白材质整张留空是用户显式选择的结果，不必逐格告警。
			if(!IsBlankAsset && Graphics()->IsSpriteTextureFullyTransparent(ImgInfo, pSprite) &&
				(g_Config.m_QmBlankAssetFallback == 0 || !FallbackImgInfo.has_value()))
				log_warn("graphics", "HUD asset '%s' is empty and stays blank", pSprite->m_pName);
		}

		m_HudSkin.m_SpriteHudAirjump = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_AIRJUMP]);
		m_HudSkin.m_SpriteHudAirjumpEmpty = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_AIRJUMP_EMPTY]);
		m_HudSkin.m_SpriteHudSolo = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_SOLO]);
		m_HudSkin.m_SpriteHudCollisionDisabled = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_COLLISION_DISABLED]);
		m_HudSkin.m_SpriteHudEndlessJump = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_ENDLESS_JUMP]);
		m_HudSkin.m_SpriteHudEndlessHook = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_ENDLESS_HOOK]);
		m_HudSkin.m_SpriteHudJetpack = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_JETPACK]);
		m_HudSkin.m_SpriteHudFreezeBarFullLeft = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_FREEZE_BAR_FULL_LEFT]);
		m_HudSkin.m_SpriteHudFreezeBarFull = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_FREEZE_BAR_FULL]);
		m_HudSkin.m_SpriteHudFreezeBarEmpty = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_FREEZE_BAR_EMPTY]);
		m_HudSkin.m_SpriteHudFreezeBarEmptyRight = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_FREEZE_BAR_EMPTY_RIGHT]);
		m_HudSkin.m_SpriteHudNinjaBarFullLeft = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_NINJA_BAR_FULL_LEFT]);
		m_HudSkin.m_SpriteHudNinjaBarFull = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_NINJA_BAR_FULL]);
		m_HudSkin.m_SpriteHudNinjaBarEmpty = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_NINJA_BAR_EMPTY]);
		m_HudSkin.m_SpriteHudNinjaBarEmptyRight = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_NINJA_BAR_EMPTY_RIGHT]);
		m_HudSkin.m_SpriteHudHookHitDisabled = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_HOOK_HIT_DISABLED]);
		m_HudSkin.m_SpriteHudHammerHitDisabled = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_HAMMER_HIT_DISABLED]);
		m_HudSkin.m_SpriteHudShotgunHitDisabled = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_SHOTGUN_HIT_DISABLED]);
		m_HudSkin.m_SpriteHudGrenadeHitDisabled = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_GRENADE_HIT_DISABLED]);
		m_HudSkin.m_SpriteHudLaserHitDisabled = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_LASER_HIT_DISABLED]);
		m_HudSkin.m_SpriteHudGunHitDisabled = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_GUN_HIT_DISABLED]);
		m_HudSkin.m_SpriteHudDeepFrozen = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_DEEP_FROZEN]);
		m_HudSkin.m_SpriteHudLiveFrozen = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_LIVE_FROZEN]);
		m_HudSkin.m_SpriteHudTeleportGrenade = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_TELEPORT_GRENADE]);
		m_HudSkin.m_SpriteHudTeleportGun = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_TELEPORT_GUN]);
		m_HudSkin.m_SpriteHudTeleportLaser = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_TELEPORT_LASER]);
		m_HudSkin.m_SpriteHudPracticeMode = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_PRACTICE_MODE]);
		m_HudSkin.m_SpriteHudLockMode = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_LOCK_MODE]);
		m_HudSkin.m_SpriteHudTeam0Mode = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_TEAM0_MODE]);
		m_HudSkin.m_SpriteHudDummyHammer = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_DUMMY_HAMMER]);
		m_HudSkin.m_SpriteHudDummyCopy = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_HUD_DUMMY_COPY]);

		m_HudSkin.m_Loaded = true;
	}
	ImgInfo.Free();
	if(FallbackImgInfo.has_value())
		FallbackImgInfo.value().Free();
}

void CGameClient::LoadExtrasSkin(const char *pPath, bool AsDir)
{
	auto UnloadExtrasSkin = [this](CExtrasSkin &Skin) {
		Graphics()->UnloadTexture(&Skin.m_SpriteParticleSnowflake);
		Graphics()->UnloadTexture(&Skin.m_SpriteParticleSparkle);
		Graphics()->UnloadTexture(&Skin.m_SpritePulley);
		Graphics()->UnloadTexture(&Skin.m_SpriteHectagon);
	};

	CImageAsset LoadedAsset = LoadAssetFromPath(pPath, AsDir, IMAGE_EXTRAS, "extras");
	CImageInfo &ImgInfo = LoadedAsset.m_ImageInfo;
	const bool PngLoaded = LoadedAsset.IsLoaded();
	const bool IsDefault = LoadedAsset.m_IsDefault;
	const bool IsBlankAsset = LoadedAsset.m_IsBlank;
	// 开关打开时 blank 直接按默认图加载（不清空、不再另解码一份回退源），结果等价且省一半解码。
	if(IsBlankAsset && PngLoaded && g_Config.m_QmBlankAssetFallback == 0)
		ClearImageToTransparent(ImgInfo);

	// 为不可见资源准备默认图回退。回退图必须是**同一图集**的默认文件：
	// sprite 的格坐标按各自 set 的网格换算，换成别的图集（列数不同）会取到完全不相干的区域。
	std::optional<CImageInfo> FallbackImgInfo;
	// 只有开关打开时才需要回退来源；关闭时（默认）不解码这张默认图集，省下它的内存与解码时间。
	if(g_Config.m_QmBlankAssetFallback != 0 && PngLoaded && !IsDefault)
	{
		CImageInfo ImgDefaultInfo;
		if(Graphics()->LoadPng(ImgDefaultInfo, g_pData->m_aImages[IMAGE_EXTRAS].m_pFilename, IStorage::TYPE_ALL))
			FallbackImgInfo = std::move(ImgDefaultInfo);
	}
	const bool ValidImage = PngLoaded && Graphics()->CheckImageDivisibility(LoadedAsset.m_aPath, ImgInfo, g_pData->m_aSprites[SPRITE_PART_SNOWFLAKE].m_pSet->m_Gridx, g_pData->m_aSprites[SPRITE_PART_SNOWFLAKE].m_pSet->m_Gridy, true) && Graphics()->IsImageFormatRgba(LoadedAsset.m_aPath, ImgInfo);
	// 回退图是手动管理的 CImageInfo（没有析构函数），而本函数有多条提前返回路径，
	// 统一用这个幂等的 lambda 释放，避免漏掉某条路径造成整张解码图集泄漏。
	auto &&FreeFallback = [&FallbackImgInfo]() {
		if(FallbackImgInfo.has_value())
		{
			FallbackImgInfo.value().Free();
			FallbackImgInfo.reset();
		}
	};
	if(!ValidImage && !IsDefault)
	{
		ImgInfo.Free();
		FreeFallback();
		if(AsDir)
			LoadExtrasSkin("default");
		else
			LoadExtrasSkin(pPath, true);
		return;
	}
	else if(ValidImage)
	{
		CExtrasSkin Candidate;
		Candidate.m_SpriteParticleSnowflake = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PART_SNOWFLAKE]);
		Candidate.m_SpriteParticleSparkle = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PART_SPARKLE]);
		Candidate.m_SpritePulley = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PART_PULLEY]);
		Candidate.m_SpriteHectagon = Graphics()->LoadSpriteTexture(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PART_HECTAGON]);
		Candidate.m_aSpriteParticles[0] = Candidate.m_SpriteParticleSnowflake;
		Candidate.m_aSpriteParticles[1] = Candidate.m_SpriteParticleSparkle;
		Candidate.m_aSpriteParticles[2] = Candidate.m_SpritePulley;
		Candidate.m_aSpriteParticles[3] = Candidate.m_SpriteHectagon;
		bool CandidateValid = true;
		for(const auto &Texture : Candidate.m_aSpriteParticles)
			CandidateValid &= Texture.IsValid();
		if(CandidateValid)
		{
			if(m_ExtrasSkin.m_Loaded)
				UnloadExtrasSkin(m_ExtrasSkin);
			m_ExtrasSkin = Candidate;
			m_ExtrasSkin.m_Loaded = true;
			for(int i = 0; i < (int)std::size(Candidate.m_aSpriteParticles); ++i)
				m_Glint.Replace(*Graphics(), qm_glint::EXTRAS, i, GlintSource(ImgInfo, FallbackImgInfo, &g_pData->m_aSprites[SPRITE_PART_SNOWFLAKE + i]));
		}
		else
		{
			UnloadExtrasSkin(Candidate);
			if(IsDefault)
			{
				if(m_ExtrasSkin.m_Loaded)
					UnloadExtrasSkin(m_ExtrasSkin);
				m_ExtrasSkin = {};
				m_ExtrasSkin.m_Loaded = false;
			}
			else
			{
				ImgInfo.Free();
				FreeFallback();
				if(AsDir)
					LoadExtrasSkin("default");
				else
					LoadExtrasSkin(pPath, true);
				return;
			}
		}
	}
	else if(!IsDefault)
	{
		ImgInfo.Free();
		FreeFallback();
		if(AsDir)
			LoadExtrasSkin("default");
		else
			LoadExtrasSkin(pPath, true);
		return;
	}
	else if(IsDefault)
	{
		if(m_ExtrasSkin.m_Loaded)
			UnloadExtrasSkin(m_ExtrasSkin);
		m_ExtrasSkin = {};
		m_ExtrasSkin.m_Loaded = false;
	}
	ImgInfo.Free();
	FreeFallback();
}
