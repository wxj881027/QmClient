#include <engine/shared/config.h>

#include <game/client/animstate.h>
#include <game/client/components/players.h>
#include <game/client/render.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>

#include <cmath>
#include <limits>

namespace
{
	class CScopedGeometryConfig
	{
		int m_FatSkins = g_Config.m_ClFatSkins;
		int m_Dummy = g_Config.m_ClDummy;

	public:
		CScopedGeometryConfig() { g_Config.m_ClFatSkins = g_Config.m_ClDummy = 0; }
		~CScopedGeometryConfig()
		{
			g_Config.m_ClFatSkins = m_FatSkins;
			g_Config.m_ClDummy = m_Dummy;
		}
		CScopedGeometryConfig(const CScopedGeometryConfig &) = delete;
		CScopedGeometryConfig &operator=(const CScopedGeometryConfig &) = delete;
	};

	CTeeRenderInfo MakeInfo()
	{
		CTeeRenderInfo Info;
		Info.m_Size = 64;
		auto &Body = Info.m_SkinMetrics.m_Body;
		Body.m_Width = 64;
		Body.m_Height = 32;
		Body.m_OffsetX = 16;
		Body.m_OffsetY = 8;
		Body.m_MaxWidth = Body.m_MaxHeight = 128;
		auto &Feet = Info.m_SkinMetrics.m_Feet;
		Feet.m_Width = 24;
		Feet.m_Height = 16;
		Feet.m_OffsetX = 8;
		Feet.m_OffsetY = 4;
		Feet.m_MaxWidth = 64;
		Feet.m_MaxHeight = 32;
		return Info;
	}

	// 只提供纹理句柄，不创建图形设备或替换几何计算。
	class CGeometryTextureFactory : public CIconBenchmarkGraphics
	{
	public:
		CTextureHandle BodyTexture() { return CreateTextureHandle(1, 1); }
	};

	void ExpectPose(const CAnimState &Actual, const CAnimState &Expected)
	{
		const auto Check = [](const CAnimKeyframe *pActual, const CAnimKeyframe *pExpected) {
			EXPECT_EQ(pActual->m_X, pExpected->m_X);
			EXPECT_EQ(pActual->m_Y, pExpected->m_Y);
			EXPECT_EQ(pActual->m_Angle, pExpected->m_Angle);
		};
		Check(Actual.GetBody(), Expected.GetBody());
		Check(Actual.GetFrontFoot(), Expected.GetFrontFoot());
		Check(Actual.GetBackFoot(), Expected.GetBackFoot());
		Check(Actual.GetAttach(), Expected.GetAttach());
	}
}

TEST(PlayerRenderPose, WalkingAcrossNegativeCoordinatesPreservesTheStrideAndSwitchesToRunning)
{
	CQmPlayerPose Pose;
	CNetObj_Character Player{};
	Player.m_VelX = -4999;
	Player.m_Weapon = WEAPON_GUN;
	CAnimState Walk;
	Walk.Set(&g_pData->m_aAnimations[ANIM_BASE], 0.f);
	Walk.Add(&g_pData->m_aAnimations[ANIM_WALK], 0.75f, 1.f);
	ExpectPose(Pose.Sample(Player, -25.f, 1.f, false, false, false, 0.f), Walk);
	ExpectPose(Pose.Sample(Player, -25.f, -1.f, false, false, false, 1.f), Walk);

	Player.m_VelX = -5000;
	CAnimState Run;
	Run.Set(&g_pData->m_aAnimations[ANIM_BASE], 0.f);
	Run.Add(&g_pData->m_aAnimations[ANIM_RUN_LEFT], 0.25f, 1.f);
	ExpectPose(Pose.Sample(Player, 250.f, 1.f, false, false, false, 0.f), Run);
	CAnimState Skid;
	Skid.Set(&g_pData->m_aAnimations[ANIM_BASE], 0.f);
	ExpectPose(Pose.Sample(Player, 250.f, 1.f, false, false, true, 0.f), Skid);
}

TEST(PlayerRenderPose, SittingAndInAirKeepSeparateSwingPhasesAndFeet)
{
	CQmPlayerPose Pose;
	CNetObj_Character Player{};
	Player.m_VelX = 1;
	Player.m_Weapon = WEAPON_HAMMER;
	CAnimState Seated;
	Seated.Set(&g_pData->m_aAnimations[ANIM_BASE], 0.f);
	Seated.Add(&g_pData->m_aAnimations[ANIM_SIT_LEFT], 0.f, 1.f);
	Seated.Add(&g_pData->m_aAnimations[ANIM_HAMMER_SWING], 0.5f, 1.f);
	ExpectPose(Pose.Sample(Player, 0.f, -1.f, false, true, false, 0.1f), Seated);
	EXPECT_TRUE(Pose.Sitting());

	Player.m_Weapon = WEAPON_NINJA;
	CAnimState Jump;
	Jump.Set(&g_pData->m_aAnimations[ANIM_BASE], 0.f);
	Jump.Add(&g_pData->m_aAnimations[ANIM_INAIR], 0.f, 1.f);
	Jump.Add(&g_pData->m_aAnimations[ANIM_NINJA_SWING], 0.25f, 1.f);
	ExpectPose(Pose.Sample(Player, 0.f, -1.f, true, true, false, 0.125f), Jump);
	EXPECT_FALSE(Pose.Sitting());
	Player.m_Weapon = WEAPON_GUN;
	ExpectPose(Pose.Sample(Player, 0.f, 1.f, false, false, false, 0.f), *CAnimState::GetIdle());
}

TEST(TeeRenderAppearance, UnchangedWeaponAndEmoteBorrowTheCurrentCharacter)
{
	CNetObj_Character Current{};
	Current.m_Weapon = WEAPON_GUN;
	Current.m_Emote = EMOTE_NORMAL;
	CNetObj_Character Scratch{};
	Scratch.m_X = 123;
	const SQmTeeRenderAppearance Appearance{Current.m_Weapon, Current.m_Emote};
	EXPECT_EQ(&Appearance.Resolve(Current, Scratch), &Current);
	EXPECT_EQ(Scratch.m_X, 123);
}

TEST(TeeRenderAppearance, FrozenKatanaAndBlinkLeaveTheSourceAndOtherFieldsUntouched)
{
	CNetObj_Character Current{};
	Current.m_Weapon = WEAPON_HAMMER;
	Current.m_Emote = EMOTE_HAPPY;
	Current.m_AttackTick = 72;
	Current.m_Angle = 48;
	Current.m_HookedPlayer = 5;
	CNetObj_Character Scratch{};
	constexpr SQmTeeRenderAppearance aAppearances[] = {
		{WEAPON_HAMMER, EMOTE_BLINK},
		{WEAPON_NINJA, EMOTE_HAPPY},
		{WEAPON_NINJA, EMOTE_BLINK},
	};
	for(const auto &Appearance : aAppearances)
	{
		SCOPED_TRACE(::testing::Message() << "weapon=" << Appearance.m_Weapon << " emote=" << Appearance.m_Emote);
		const auto &Tee = Appearance.Resolve(Current, Scratch);
		EXPECT_EQ(&Tee, &Scratch);
		EXPECT_EQ(Tee.m_Weapon, Appearance.m_Weapon);
		EXPECT_EQ(Tee.m_Emote, Appearance.m_Emote);
		EXPECT_EQ(Tee.m_AttackTick, 72);
		EXPECT_EQ(Tee.m_Angle, 48);
		EXPECT_EQ(Tee.m_HookedPlayer, 5);
		EXPECT_EQ(Current.m_Weapon, WEAPON_HAMMER);
		EXPECT_EQ(Current.m_Emote, EMOTE_HAPPY);
	}
}

TEST(TeeRenderOverride, UnchangedAppearanceBorrowsOnlyTheCurrentPlayersSkin)
{
	CQmTeeRenderOverride Tee;
	EXPECT_EQ(Tee.Get(), nullptr);
	const CTeeRenderInfo Original = MakeInfo();
	Tee.SetSource(&Original);
	Tee.SetFlags(0);
	EXPECT_EQ(Tee.Get(), &Original);
	Tee.SetFlags(TEE_EFFECT_FROZEN | TEE_NO_WEAPON);
	ASSERT_NE(Tee.Get(), &Original);
	EXPECT_EQ(Tee.Get()->m_TeeRenderFlags, TEE_EFFECT_FROZEN | TEE_NO_WEAPON);
	EXPECT_EQ(Original.m_TeeRenderFlags, 0);
	Tee.SetSource(nullptr);
	EXPECT_EQ(Tee.Get(), nullptr);
}

TEST(TeeRenderOverride, SameSlotDropsLastFramesEffectsWhenTheSkinSourceIsReused)
{
	CTeeRenderInfo Original = MakeInfo();
	CQmTeeRenderOverride Tee(&Original);
	Tee.SetFlags(TEE_EFFECT_FROZEN | TEE_NO_WEAPON);
	Tee.Edit().m_QmSkinOutlineWidth = 2;

	Original.m_ColorBody = ColorRGBA(0, 0, 1, 1);
	Tee.SetSource(&Original);
	EXPECT_EQ(Tee.Get(), &Original);
	EXPECT_EQ(Tee.Get()->m_TeeRenderFlags, 0);
	EXPECT_EQ(Tee.Get()->m_QmSkinOutlineWidth, 0);
	EXPECT_EQ(Tee.Get()->m_ColorBody, ColorRGBA(0, 0, 1, 1));
}

TEST(TeeRenderOverride, SuccessiveEffectsShareOneCopyAndLeaveTheSourceUntouched)
{
	CTeeRenderInfo Original = MakeInfo();
	Original.m_TeeRenderFlags = TEE_EFFECT_SPARKLE;
	CQmTeeRenderOverride Tee(&Original);
	Tee.SetFlags(0);
	const auto *pCopy = Tee.Get();
	ASSERT_NE(pCopy, &Original);
	Tee.Edit().m_ColorBody = ColorRGBA(1, 0, 0, 1);
	Tee.Edit().m_QmSkinOutlineWidth = 2;
	EXPECT_EQ(Tee.Get(), pCopy);
	EXPECT_EQ(Tee.Get()->m_ColorBody, ColorRGBA(1, 0, 0, 1));
	EXPECT_EQ(Tee.Get()->m_QmSkinOutlineWidth, 2);
	EXPECT_EQ(Tee.Get()->m_TeeRenderFlags, 0);
	EXPECT_EQ(Original.m_TeeRenderFlags, TEE_EFFECT_SPARKLE);
	EXPECT_EQ(Original.m_ColorBody, ColorRGBA(1, 1, 1, 1));
	EXPECT_EQ(Original.m_QmSkinOutlineWidth, 0);

	const CTeeRenderInfo Other;
	Tee.SetSource(&Other);
	EXPECT_EQ(Tee.Get(), &Other);
	EXPECT_EQ(Tee.Get()->m_QmSkinOutlineWidth, 0);
}

TEST(TeeNinjaAppearance, DisabledColorFreezeUsesTheOriginalNinjaTextureColors)
{
	const CTeeRenderInfo Ninja = MakeInfo();
	CTeeRenderInfo Info;
	Info.m_CustomColoredSkin = true;
	Info.m_ColorBody = ColorRGBA(0.8f, 0.2f, 0.1f, 1);
	Info.m_ColorFeet = ColorRGBA(0.1f, 0.3f, 0.7f, 1);
	Info.m_TeeRenderFlags = TEE_EFFECT_FROZEN | TEE_NO_WEAPON;
	Info.ApplyNinjaSkin(Ninja, Info, 0, false, false, false, 0);
	EXPECT_FALSE(Info.m_CustomColoredSkin);
	EXPECT_EQ(Info.m_ColorBody, ColorRGBA(1, 1, 1, 1));
	EXPECT_EQ(Info.m_ColorFeet, ColorRGBA(1, 1, 1, 1));
	EXPECT_EQ(Info.m_SkinMetrics.m_Body.m_Width, Ninja.m_SkinMetrics.m_Body.m_Width);
	EXPECT_EQ(Info.m_TeeRenderFlags, TEE_EFFECT_FROZEN | TEE_NO_WEAPON);
}

TEST(TeeNinjaAppearance, PreviewAndPlayerShareCustomBodyAndFeetColors)
{
	CTeeRenderInfo Original;
	Original.m_CustomColoredSkin = true;
	Original.m_ColorBody = ColorRGBA(0.8f, 0.4f, 0.2f, 1);
	Original.m_ColorFeet = ColorRGBA(0.1f, 0.3f, 0.7f, 1);
	CTeeRenderInfo Preview = Original;
	CTeeRenderInfo Player = Original;
	const CTeeRenderInfo Ninja = MakeInfo();
	Preview.ApplyNinjaSkin(Ninja, Preview, 0, false, true, true, 0);
	Player.ApplyNinjaSkin(Ninja, Original, 0, false, true, true, 0);
	EXPECT_TRUE(Preview.m_CustomColoredSkin);
	EXPECT_EQ(Preview.m_ColorBody, ColorRGBA(0.4f, 0.2f, 0.1f, 1));
	EXPECT_EQ(Preview.m_ColorBody, Player.m_ColorBody);
	EXPECT_EQ(Preview.m_ColorFeet, Original.m_ColorFeet);
	EXPECT_EQ(Preview.m_ColorFeet, Player.m_ColorFeet);
}

TEST(TeeNinjaAppearance, OriginalSkinUsesBloodColorAndTeamModeKeepsTeamColors)
{
	CTeeRenderInfo Original;
	Original.m_BloodColor = ColorRGBA(0.6f, 0.4f, 0.2f, 1);
	CTeeRenderInfo Info = Original;
	const CTeeRenderInfo Ninja = MakeInfo();
	Info.ApplyNinjaSkin(Ninja, Info, 1, false, true, false, 0);
	EXPECT_EQ(Info.m_ColorBody, ColorRGBA(0.3f, 0.2f, 0.1f, 1));
	EXPECT_EQ(Info.m_ColorFeet, ColorRGBA(1, 1, 1, 1));
	Info.m_ColorBody = ColorRGBA(1, 0, 0, 1);
	Info.m_ColorFeet = ColorRGBA(0, 0, 1, 1);
	Info.ApplyNinjaSkin(Ninja, Original, 1, true, true, false, 0);
	EXPECT_TRUE(Info.m_CustomColoredSkin);
	EXPECT_EQ(Info.m_ColorBody, ColorRGBA(1, 0, 0, 1));
	EXPECT_EQ(Info.m_ColorFeet, ColorRGBA(0, 0, 1, 1));
}

TEST(TeeRenderGeometry, BaseSizeAndAnimationScaleFollowRequestedSize)
{
	const CScopedGeometryConfig Config;
	const struct
	{
		float m_Size;
		float m_Scale;
	} aCases[] = {{0, 0}, {32, 0.5f}, {64, 1}, {96, 1.5f}};
	for(const auto &Case : aCases)
	{
		SCOPED_TRACE(Case.m_Size);
		auto Info = MakeInfo();
		Info.m_Size = Case.m_Size;
		float Scale = -1, Base = -1;
		CRenderTools::GetRenderTeeAnimScaleAndBaseSize(&Info, Scale, Base);
		EXPECT_FLOAT_EQ(Base, Case.m_Size);
		EXPECT_FLOAT_EQ(Scale, Case.m_Scale);
	}
}

TEST(TeeRenderGeometry, BodyMetricsProduceMeasuredSizeAndOffset)
{
	const CScopedGeometryConfig Config;
	const CAnimState Animation{};
	const auto Info = MakeInfo();
	vec2 Offset;
	float Width, Height;
	CRenderTools::GetRenderTeeBodySize(&Animation, &Info, Offset, Width, Height);
	EXPECT_FLOAT_EQ(Width, 32);
	EXPECT_FLOAT_EQ(Height, 16);
	EXPECT_EQ(Offset, vec2(8, 4));
}

TEST(TeeRenderGeometry, FeetMetricsScaleWithTeeSize)
{
	const CScopedGeometryConfig Config;
	const CAnimState Animation{};
	auto Info = MakeInfo();
	Info.m_Size = 32;
	vec2 Offset;
	float Width, Height;
	CRenderTools::GetRenderTeeFeetSize(&Animation, &Info, Offset, Width, Height);
	EXPECT_FLOAT_EQ(Width, 12);
	EXPECT_FLOAT_EQ(Height, 8);
	EXPECT_EQ(Offset, vec2(4, 2));
}

TEST(TeeRenderGeometry, FatSkinChangesBodyMetricsAndKeepsFeetMetrics)
{
	const CScopedGeometryConfig Config;
	const CAnimState Animation{};
	const auto Info = MakeInfo();
	g_Config.m_ClFatSkins = 1;
	vec2 Offset;
	float Width, Height;
	CRenderTools::GetRenderTeeBodySize(&Animation, &Info, Offset, Width, Height);
	EXPECT_FLOAT_EQ(Width, 41.6f);
	EXPECT_FLOAT_EQ(Height, 20.8f);
	EXPECT_FLOAT_EQ(Offset.x, 10.4f);
	EXPECT_FLOAT_EQ(Offset.y, 5.2f);
	CRenderTools::GetRenderTeeFeetSize(&Animation, &Info, Offset, Width, Height);
	EXPECT_FLOAT_EQ(Width, 24);
	EXPECT_FLOAT_EQ(Height, 16);
	EXPECT_EQ(Offset, vec2(8, 4));
}

TEST(TeeRenderGeometry, FatSkinMovesRenderedCenterDownToCoverScaledBody)
{
	const CScopedGeometryConfig Config;
	const CAnimState Animation{};
	const auto Info = MakeInfo();
	vec2 Offset;
	CRenderTools::GetRenderTeeOffsetToRenderedTee(&Animation, &Info, Offset);
	EXPECT_FLOAT_EQ(Offset.x, 0);
	EXPECT_FLOAT_EQ(Offset.y, 12);
	g_Config.m_ClFatSkins = 1;
	CRenderTools::GetRenderTeeOffsetToRenderedTee(&Animation, &Info, Offset);
	EXPECT_FLOAT_EQ(Offset.x, 0);
	EXPECT_NEAR(Offset.y, 16.2f, 0.0001f);
}

TEST(TeeRenderGeometry, LowerFootExtentMovesClassicVerticalCenter)
{
	const CScopedGeometryConfig Config;
	const CAnimState Animation{};
	auto Info = MakeInfo();
	Info.m_SkinMetrics.m_Body.m_Height = 64;
	Info.m_SkinMetrics.m_Body.m_OffsetY = 0;
	Info.m_SkinMetrics.m_Feet.m_OffsetY = 0;
	vec2 Offset;
	CRenderTools::GetRenderTeeOffsetToRenderedTee(&Animation, &Info, Offset);
	EXPECT_EQ(Offset, vec2(0, 16));
	Info.m_SkinMetrics.m_Feet.m_Height = 32;
	CRenderTools::GetRenderTeeOffsetToRenderedTee(&Animation, &Info, Offset);
	EXPECT_EQ(Offset, vec2(0, 8));
}

TEST(TeeRenderGeometry, ClassicAvatarCenterUsesOnlyTheCurrentSkinsVerticalExtents)
{
	const CScopedGeometryConfig Config;
	const CAnimState Animation{};
	auto Info = MakeInfo();
	const auto Offset = [&] { return CRenderTools::ClassicTeeCenterOffset(&Animation, Info.m_SkinMetrics, 32.f); };
	EXPECT_FLOAT_EQ(Offset(), 6.f);
	Info.m_SkinMetrics.m_Body.m_Width = 128;
	Info.m_SkinMetrics.m_Feet.m_OffsetX = 11;
	EXPECT_FLOAT_EQ(Offset(), 6.f);
	g_Config.m_ClFatSkins = 1;
	EXPECT_NEAR(Offset(), 8.1f, 0.0001f);
	Info.m_SkinMetrics.m_Feet.m_Height = 32;
	EXPECT_NEAR(Offset(), 4.1f, 0.0001f);
}

TEST(TeeDrawInfo, ClassicPreviewKeepsUncoloredSkinsWhiteAndUsesTheProtocolLightingFloor)
{
	EXPECT_EQ(CTeeRenderInfo::ClassicTint(false, 0x00ff00), ColorRGBA(1.f, 1.f, 1.f, 1.f));
	EXPECT_EQ(CTeeRenderInfo::ClassicTint(true, 0), ColorRGBA(ColorHSLA::DARKEST_LGT, ColorHSLA::DARKEST_LGT, ColorHSLA::DARKEST_LGT, 1.f));
	EXPECT_EQ(CTeeRenderInfo::ClassicTint(true, 0x0000ff), ColorRGBA(1.f, 1.f, 1.f, 1.f));
	STeeDrawParams Preview;
	EXPECT_TRUE(Preview.m_GotAirJump);
	EXPECT_FALSE(Preview.m_Local);
	EXPECT_EQ(Preview.m_TeeRenderFlags, 0);
	EXPECT_EQ(Preview.m_QmSkinOutlineWidth, 0);
}

TEST(TeeRenderGeometry, SixupBodyOffsetUsesSelectedConnection)
{
	const CScopedGeometryConfig Config;
	const CAnimState Animation{};
	auto Info = MakeInfo();
	CGeometryTextureFactory Textures;
	Info.m_aSixup[1].m_aOriginalTextures[protocol7::SKINPART_BODY] = Textures.BodyTexture();
	g_Config.m_ClDummy = 1;
	vec2 Offset;
	CRenderTools::GetRenderTeeOffsetToRenderedTee(&Animation, &Info, Offset);
	EXPECT_FLOAT_EQ(Offset.x, 0);
	EXPECT_FLOAT_EQ(Offset.y, 7.68f);
	g_Config.m_ClDummy = 0;
	CRenderTools::GetRenderTeeOffsetToRenderedTee(&Animation, &Info, Offset);
	EXPECT_EQ(Offset, vec2(0, 12));
}

TEST(Skins, RenderedTeeOffsetKeepsGlobalHorizontalOffsetStable)
{
	const CScopedGeometryConfig Config;
	const CAnimState Animation{};
	CTeeRenderInfo Info;
	Info.m_Size = 64;
	auto &Body = Info.m_SkinMetrics.m_Body;
	Body.m_Width = 80;
	Body.m_Height = 82;
	Body.m_OffsetX = 16;
	Body.m_OffsetY = 14;
	Body.m_MaxWidth = Body.m_MaxHeight = 96;
	auto &Feet = Info.m_SkinMetrics.m_Feet;
	Feet.m_Width = 44;
	Feet.m_Height = 23;
	Feet.m_OffsetX = 20;
	Feet.m_OffsetY = 9;
	Feet.m_MaxWidth = 64;
	Feet.m_MaxHeight = 32;
	vec2 Offset;
	CRenderTools::GetRenderTeeOffsetToRenderedTee(&Animation, &Info, Offset);
	EXPECT_FLOAT_EQ(Offset.x, 0);
	EXPECT_NEAR(Offset.y, -14.0f / 3.0f, 0.0001f);
}

TEST(PlayerRenderAim, LiveAndInterpolatedTargetsCanChangeWithinOneFrame)
{
	CQmPlayerAim Aim;
	const vec2 Live(-321.f, 123.f);
	const vec2 Mixed(-321.f, 123.25f);
	const float Original = Aim.TargetAngle(Live);
	EXPECT_EQ(Original, angle(Live));
	EXPECT_EQ(Aim.Direction(Original), direction(Original));
	EXPECT_EQ(Aim.Direction(Aim.TargetAngle(Mixed)), direction(angle(Mixed)));
	EXPECT_EQ(Aim.Direction(1.25f), direction(1.25f));
	EXPECT_EQ(Aim.Direction(Aim.TargetAngle(Mixed)), direction(angle(Mixed)));
	EXPECT_EQ(Aim.TargetAngle(Live), Original);
	EXPECT_EQ(Aim.TargetAngle(vec2(0.f, 0.f)), 0.f);
}

TEST(PlayerRenderAim, SubpixelChangesAndSignedZerosKeepTheOriginalTrigonometry)
{
	CQmPlayerAim Aim;
	EXPECT_EQ(Aim.Direction(0.f), direction(0.f));
	EXPECT_EQ(std::signbit(Aim.Direction(-0.f).y), std::signbit(direction(-0.f).y));
	const float Next = std::nextafter(0.25f, 1.f);
	EXPECT_EQ(Aim.Direction(0.25f), direction(0.25f));
	EXPECT_EQ(Aim.Direction(Next), direction(Next));
	const vec2 Target(1.f, -0.f);
	EXPECT_EQ(std::signbit(Aim.TargetAngle(Target)), std::signbit(angle(Target)));
	EXPECT_EQ(std::signbit(Aim.TargetAngle(vec2(1.f, 0.f))), std::signbit(angle(vec2(1.f, 0.f))));
}

TEST(TeeDrawInfo, SharingAPlayerSkinDoesNotSharePoseSizeOrPreviewFlags)
{
	auto Skin = MakeInfo();
	Skin.m_Size = 37.f;
	Skin.m_TeeRenderFlags = TEE_EFFECT_FROZEN;
	auto Main = STeeDrawInfo::Player(Skin, false, true);
	const auto Mini = STeeDrawInfo::Player(Skin, true, false);
	Main.m_TeeRenderFlags |= TEE_PREVIEW_LAYER_BODY_OUTLINE;
	Main.m_QmSkinOutlineWidth = 6;

	EXPECT_EQ(&Main.m_Skin, &Skin);
	EXPECT_EQ(&Mini.m_Skin, &Skin);
	EXPECT_EQ(Main.AnimScale(), 1.f);
	EXPECT_EQ(Mini.m_Size, 64.f);
	EXPECT_FALSE(Main.m_GotAirJump);
	EXPECT_TRUE(Main.m_FeetFlipped);
	EXPECT_TRUE(Mini.m_GotAirJump);
	EXPECT_FALSE(Mini.m_FeetFlipped);
	EXPECT_EQ(Mini.m_TeeRenderFlags, TEE_EFFECT_FROZEN);
	EXPECT_EQ(Mini.m_QmSkinOutlineWidth, 0);
	EXPECT_EQ(Skin.m_Size, 37.f);
	EXPECT_EQ(Skin.m_TeeRenderFlags, TEE_EFFECT_FROZEN);
	EXPECT_EQ(Skin.m_QmSkinOutlineWidth, 0);
}

TEST(TeeDrawInfo, MiniatureScopeIsAttachedToTheDrawAndSurvivesASkinTransition)
{
	const auto Skin = MakeInfo();
	const auto OtherSkin = MakeInfo();
	const auto Local = STeeDrawInfo::Player(Skin, true, false, true);
	const auto Other = STeeDrawInfo::Player(Skin, true, false, false);
	const auto Small = Local.ClassicScale(true, false, 110);
	EXPECT_TRUE(Small.m_Tiny);
	EXPECT_FLOAT_EQ(Small.m_Body, 0.77f);
	EXPECT_FLOAT_EQ(Small.m_Feet, 0.935f);
	EXPECT_FALSE(Other.ClassicScale(true, false, 110).m_Tiny);
	EXPECT_FLOAT_EQ(Other.ClassicScale(true, true, 110).m_Feet, Small.m_Feet);
	EXPECT_FALSE(Local.ClassicScale(false, true, 110).m_Tiny);
	EXPECT_FLOAT_EQ(Local.Previous(OtherSkin).ClassicScale(true, false, 110).m_Body, Small.m_Body);
	EXPECT_FALSE(STeeDrawInfo(Skin).ClassicScale(true, false, 110).m_Tiny);
}

TEST(TeeDrawInfo, FrozenHudTeeBorrowsSkinWithoutSharingSizeOrTint)
{
	const CScopedGeometryConfig Config;
	const CAnimState Animation{};
	auto Skin = MakeInfo();
	Skin.m_ColorBody = ColorRGBA(1.f, 0.5f, 0.25f, 0.75f);
	const STeeDrawInfo Live(Skin);
	STeeDrawInfo Hud(Skin);
	Hud.m_Size = 32.f;
	Hud.m_ClassicBrightness = 0.4f;
	EXPECT_EQ(Hud.ClassicColor(Skin.m_ColorBody), ColorRGBA(0.4f, 0.2f, 0.1f, 0.75f));
	EXPECT_EQ(Live.ClassicColor(Skin.m_ColorBody), ColorRGBA(1.f, 0.5f, 0.25f, 0.75f));
	vec2 Offset;
	float Width, Height;
	CRenderTools::GetRenderTeeFeetSize(&Animation, Hud, Offset, Width, Height);
	EXPECT_FLOAT_EQ(Width, 12.f);
	EXPECT_FLOAT_EQ(Height, 8.f);
	CRenderTools::GetRenderTeeFeetSize(&Animation, Live, Offset, Width, Height);
	EXPECT_FLOAT_EQ(Width, 24.f);
	EXPECT_FLOAT_EQ(Height, 16.f);
	EXPECT_FLOAT_EQ(Skin.m_Size, 64.f);
}

TEST(TeeDrawInfo, TransitionUsesTheOldPoseAndOnlySharesEnabledOutlines)
{
	const auto Skin = MakeInfo();
	auto PreviousSkin = MakeInfo();
	PreviousSkin.m_Size = 32.f;
	PreviousSkin.m_QmSkinOutlineWidth = 2;
	PreviousSkin.m_QmSkinOutlineColor = ColorRGBA(0.f, 1.f, 0.f, 1.f);

	auto Current = STeeDrawInfo::Player(Skin, false, true);
	const auto Disabled = Current.Previous(PreviousSkin);
	EXPECT_EQ(Disabled.m_QmSkinOutlineWidth, 2);
	EXPECT_EQ(Disabled.m_QmSkinOutlineColor, PreviousSkin.m_QmSkinOutlineColor);

	Current.m_QmSkinOutlineWidth = 4;
	Current.m_QmSkinOutlineColor = ColorRGBA(1.f, 0.f, 0.f, 0.7f);
	const auto Old = Current.Previous(PreviousSkin);
	EXPECT_EQ(&Old.m_Skin, &PreviousSkin);
	EXPECT_EQ(Old.m_QmSkinOutlineWidth, 4);
	EXPECT_EQ(Old.m_QmSkinOutlineColor, Current.m_QmSkinOutlineColor);
	EXPECT_EQ(Old.AnimScale(), 0.5f);
	EXPECT_TRUE(Old.m_GotAirJump);
	EXPECT_FALSE(Old.m_FeetFlipped);
	EXPECT_EQ(PreviousSkin.m_QmSkinOutlineWidth, 2);
	EXPECT_EQ(PreviousSkin.m_QmSkinOutlineColor.g, 1.f);
}

TEST(QmPlayerView, SecondaryViewsNeverSpawnWeaponOrMovementEffects)
{
	const auto Main = SQmPlayerEffects::ForView(EQmPlayerView::MAIN, true, false);
	EXPECT_TRUE(Main.m_Emit);
	EXPECT_TRUE(Main.m_Muzzle);
	EXPECT_TRUE(Main.m_LocalWeapon);
	EXPECT_FALSE(SQmPlayerEffects::ForView(EQmPlayerView::MAIN, false, false).m_LocalWeapon);

	for(const bool Local : {false, true})
	{
		const auto Inset = SQmPlayerEffects::ForView(EQmPlayerView::INSET, Local, false);
		EXPECT_FALSE(Inset.m_Emit);
		EXPECT_TRUE(Inset.m_Muzzle);
		EXPECT_FALSE(Inset.m_LocalWeapon);
		const auto Ghost = SQmPlayerEffects::ForView(EQmPlayerView::GHOST, Local, false);
		EXPECT_FALSE(Ghost.m_Emit);
		EXPECT_FALSE(Ghost.m_Muzzle);
		EXPECT_FALSE(Ghost.m_LocalWeapon);
		for(const auto View : {EQmPlayerView::MAIN, EQmPlayerView::INSET, EQmPlayerView::GHOST})
			EXPECT_FALSE(SQmPlayerEffects::ForView(View, Local, true).m_Muzzle);
	}
}

TEST(QmVolleyBallRotation, FrameCountAndSecondaryViewsDoNotChangeTravel)
{
	const auto Roll = [](int Frames) {
		CQmVolleyBallRotation Ball;
		float Angle = 0.0f;
		for(int Frame = 1; Frame <= Frames; ++Frame)
		{
			Angle = Ball.Sample(Frame, 1.0f / Frames, 50, 4.0f);
			EXPECT_FLOAT_EQ(Ball.Sample(Frame, 1.0f / Frames, 50, 4.0f), Angle);
		}
		return Angle;
	};
	EXPECT_FLOAT_EQ(Roll(50), 200.0f / 64.0f);
	EXPECT_FLOAT_EQ(Roll(2000), Roll(50));
}

TEST(QmVolleyBallRotation, PausingAndReversingRespectTheSceneClock)
{
	CQmVolleyBallRotation Ball;
	const float First = Ball.Sample(1, 0.5f, 50, -2.0f);
	EXPECT_NEAR(First, 2.0f * pi - 50.0f / 64.0f, 0.000001f);
	EXPECT_FLOAT_EQ(Ball.Sample(2, 0.0f, 50, 100.0f), First);
	EXPECT_FLOAT_EQ(Ball.Sample(3, 0.25f, 50, 4.0f), 0.0f);
	const float AcrossTurns = Ball.Sample(4, 2.0f, 50, -32.0f);
	EXPECT_GE(AcrossTurns, 0.0f);
	EXPECT_LT(AcrossTurns, 2.0f * pi);
}

namespace
{
	struct SPlayerFootingMap
	{
		uint64_t m_Revision = 1;
		bool m_Moving = false;
		bool m_Solid = true;
		mutable int m_Reads = 0;
		mutable vec2 m_Last{};

		uint64_t PredictionRevision() const { return m_Revision; }
		bool QmAxiomQuadCollisionEnabled() const { return m_Moving; }
		bool CheckPoint(vec2 Point) const
		{
			++m_Reads;
			m_Last = Point;
			return m_Solid;
		}
	};
}

TEST(QmPlayerGround, AllViewsReuseStaticSupportUntilMovementOrMapChange)
{
	CQmPlayerGround Ground;
	SPlayerFootingMap Map;
	CNetObj_Character Player{};
	Player.m_X = -4;
	Player.m_Y = 16;
	for(int Frame = 0; Frame < 40; ++Frame)
	{
		Player.m_Angle = Frame;
		EXPECT_FALSE(Ground.InAir(&Map, Player));
	}
	EXPECT_EQ(Map.m_Reads, 1);
	EXPECT_EQ(Map.m_Last, vec2(-4, 32));
	++Player.m_X;
	EXPECT_FALSE(Ground.InAir(&Map, Player));
	EXPECT_EQ(Map.m_Reads, 2);
	++Map.m_Revision;
	Map.m_Solid = false;
	EXPECT_TRUE(Ground.InAir(&Map, Player));
	EXPECT_EQ(Map.m_Reads, 3);
}

TEST(QmPlayerGround, MovingSurfacesAndUnrepresentablePositionsNeverReuseStaticSupport)
{
	CQmPlayerGround Ground;
	SPlayerFootingMap Map;
	CNetObj_Character Player{};
	ASSERT_FALSE(Ground.InAir(&Map, Player));
	Map.m_Moving = true;
	Map.m_Solid = false;
	EXPECT_TRUE(Ground.InAir(&Map, Player));
	Map.m_Solid = true;
	EXPECT_FALSE(Ground.InAir(&Map, Player));
	Map.m_Moving = false;
	Map.m_Solid = false;
	EXPECT_TRUE(Ground.InAir(&Map, Player));
	EXPECT_EQ(Map.m_Reads, 4);
	Player.m_Y = std::numeric_limits<int>::max();
	EXPECT_TRUE(Ground.InAir(&Map, Player));
	EXPECT_EQ(Map.m_Reads, 4);
}
