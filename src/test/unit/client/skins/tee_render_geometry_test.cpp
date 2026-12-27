#include <engine/shared/config.h>

#include <generated/client_data.h>
#include <generated/client_data7.h>

#include <game/client/animstate.h>
#include <game/client/components/players.h>
#include <game/client/components/qmclient/qm_chat_avatar.h>
#include <game/client/render.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>

#include <limits>
#include <memory>
#include <vector>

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

	// 模拟设备重新分配贴图槽位，不创建图形设备或替换几何计算。
	class CGeometryTextureFactory : public CIconBenchmarkGraphics
	{
	public:
		mutable int m_Checks = 0;
		uint32_t m_Generation = 1;
		CTextureHandle BodyTexture() { return CreateTextureHandle(1, 1); }
		CTextureHandle Texture(int Id) { return CreateTextureHandle(Id, m_Generation); }
		bool IsTextureHandleAllocated(CTextureHandle Handle) const override
		{
			++m_Checks;
			return Handle.IsValid() && Handle.Generation() == m_Generation;
		}
	};

	class CSixupBodyGraphics final : public CGeometryTextureFactory
	{
	public:
		using CGeometryTextureFactory::SetColor;
		struct SLayer
		{
			int m_Texture;
			int m_Sprite;
			float m_Rotation;
			ColorRGBA m_Color;
			CQuadItem m_Bounds;
		};

		SLayer m_Current{};
		std::vector<SLayer> m_vLayers;
		int m_Begins = 0;
		int m_Ends = 0;

		void TextureSet(CTextureHandle Handle) override
		{
			EXPECT_EQ(m_Begins, m_Ends);
			m_Current.m_Texture = Handle.Id();
		}
		void QuadsBegin() override
		{
			++m_Begins;
			m_Current.m_Rotation = 0.0f;
		}
		void QuadsEnd() override { ++m_Ends; }
		void QuadsSetRotation(float Angle) override { m_Current.m_Rotation = Angle; }
		void SetColor(ColorRGBA Color) override { m_Current.m_Color = Color; }
		void SelectSprite7(int Id, int) override { m_Current.m_Sprite = Id; }
		void QuadsDrawTL(const CQuadItem *pItems, int Count) override
		{
			ASSERT_EQ(m_Begins, m_Ends + 1);
			ASSERT_EQ(Count, 1);
			m_Current.m_Bounds = pItems[0];
			m_vLayers.push_back(m_Current);
		}
	};
}

TEST(TeeRenderLayers, MissingOrExpiredMarkingKeepsBodyShadowAndRimTogether)
{
	for(bool Expired : {false, true})
	{
		CSixupBodyGraphics Graphics;
		CTeeRenderInfo Info = MakeInfo();
		auto &Sixup = Info.m_aSixup[0];
		if(Expired)
			Sixup.m_aOriginalTextures[protocol7::SKINPART_MARKING] = Graphics.Texture(4);
		++Graphics.m_Generation;
		Sixup.m_aOriginalTextures[protocol7::SKINPART_BODY] = Graphics.Texture(5);
		Sixup.m_aColors[protocol7::SKINPART_BODY] = ColorRGBA(1, 0, 0, 1);
		CTeeRenderLayers(Info).RenderBody7(&Graphics, 0, {4, 8, 40, 16}, 0.3f, 0.5f, false);
		EXPECT_EQ(Graphics.m_Begins, 1);
		EXPECT_EQ(Graphics.m_Ends, 1);
		ASSERT_EQ(Graphics.m_vLayers.size(), 3u);
		EXPECT_EQ(Graphics.m_vLayers[0].m_Sprite, client_data7::SPRITE_TEE_BODY);
		EXPECT_EQ(Graphics.m_vLayers[1].m_Sprite, client_data7::SPRITE_TEE_BODY_SHADOW);
		EXPECT_EQ(Graphics.m_vLayers[2].m_Sprite, client_data7::SPRITE_TEE_BODY_UPPER_OUTLINE);
		EXPECT_EQ(Graphics.m_vLayers[0].m_Color, ColorRGBA(1, 0, 0, 0.5f));
		EXPECT_EQ(Graphics.m_vLayers[1].m_Color, ColorRGBA(1, 1, 1, 0.5f));
		for(const auto &Layer : Graphics.m_vLayers)
		{
			EXPECT_EQ(Layer.m_Texture, 5);
			EXPECT_EQ(Layer.m_Bounds, IGraphics::CQuadItem(-16, 0, 40, 16));
			EXPECT_FLOAT_EQ(Layer.m_Rotation, 0.3f);
		}
	}
}

TEST(TeeRenderLayers, TranslucentMarkingStaysBetweenTheBodyAndShadow)
{
	CSixupBodyGraphics Graphics;
	auto Info = MakeInfo();
	auto &Sixup = Info.m_aSixup[1];
	Sixup.m_aOriginalTextures[protocol7::SKINPART_BODY] = Graphics.Texture(7);
	Sixup.m_aOriginalTextures[protocol7::SKINPART_MARKING] = Graphics.Texture(8);
	Sixup.m_aColors[protocol7::SKINPART_MARKING] = ColorRGBA(1, 0, 0.5f, 0.5f);
	CTeeRenderLayers(Info).RenderBody7(&Graphics, 1, {0, 0, 32, 32}, -0.2f, 0.25f, false);
	EXPECT_EQ(Graphics.m_Begins, 3);
	EXPECT_EQ(Graphics.m_Ends, 3);
	const auto &vLayers = Graphics.m_vLayers;
	ASSERT_EQ(vLayers.size(), 4u);
	EXPECT_EQ(vLayers[0].m_Texture, 7);
	EXPECT_EQ(vLayers[1].m_Texture, 8);
	EXPECT_EQ(vLayers[1].m_Sprite, client_data7::SPRITE_TEE_MARKING);
	EXPECT_EQ(vLayers[1].m_Color, ColorRGBA(0.5f, 0, 0.25f, 0.125f));
	EXPECT_EQ(vLayers[2].m_Texture, 7);
	EXPECT_EQ(vLayers[2].m_Sprite, client_data7::SPRITE_TEE_BODY_SHADOW);
	EXPECT_EQ(vLayers[3].m_Texture, 7);
	EXPECT_EQ(vLayers[3].m_Sprite, client_data7::SPRITE_TEE_BODY_UPPER_OUTLINE);
	for(const auto &Layer : vLayers)
		EXPECT_FLOAT_EQ(Layer.m_Rotation, -0.2f);
}

TEST(TeeRenderLayers, BodyOutlineSkipsMarkingAndUsesPreviewTint)
{
	CSixupBodyGraphics Graphics;
	auto Info = MakeInfo();
	Info.m_aSixup[0].m_aOriginalTextures[protocol7::SKINPART_BODY] = Graphics.Texture(1);
	Info.m_aSixup[0].m_aOriginalTextures[protocol7::SKINPART_MARKING] = Graphics.Texture(2);
	Info.m_OutlineColor = ColorRGBA(0, 1, 0, 1);
	const CTeeRenderLayers Layers(Info, TEE_PREVIEW_LAYER_BODY_OUTLINE | TEE_CUSTOM_OUTLINE_COLOR);
	Layers.RenderBody7(&Graphics, 0, {0, 0, 64, 64}, 0.0f, 0.25f, true);
	ASSERT_EQ(Graphics.m_vLayers.size(), 1u);
	EXPECT_EQ(Graphics.m_vLayers[0].m_Sprite, client_data7::SPRITE_TEE_BODY_OUTLINE);
	EXPECT_EQ(Graphics.m_vLayers[0].m_Color, ColorRGBA(0, 1, 0, 0.25f));
	EXPECT_EQ(Graphics.m_Checks, 0);
}

TEST(TeeRenderLayers, EyePreviewPreservesCustomOutlineAndDoesNotResolveFeet)
{
	CGeometryTextureFactory Graphics;
	CTeeRenderInfo Info = MakeInfo();
	Info.m_OriginalRenderSkin.m_Feet = Graphics.Texture(1);
	Info.m_aSixup[0].m_aOriginalTextures[protocol7::SKINPART_FEET] = Graphics.Texture(2);
	Info.m_TeeRenderFlags = TEE_CUSTOM_OUTLINE_COLOR | TEE_PREVIEW_LAYER_BODY;
	Info.m_OutlineColor = ColorRGBA(1, 0, 0, 1);
	const CTeeRenderLayers Layers(Info, TEE_PREVIEW_LAYER_EYES);
	EXPECT_TRUE(Layers.Has(TEE_PREVIEW_LAYER_EYES));
	EXPECT_FALSE(Layers.Has(TEE_PREVIEW_LAYER_BODY));
	EXPECT_EQ(Layers.OutlineColor(ColorRGBA(0, 1, 0, 1), 0.5f), ColorRGBA(1, 0, 0, 0.5f));
	EXPECT_FALSE(Layers.ResolveFeet6(&Graphics, true).m_Fill.IsValid());
	EXPECT_FALSE(Layers.ResolveFeet7(&Graphics, 0, true).m_Fill.IsValid());
	EXPECT_EQ(Graphics.m_Checks, 0);
	EXPECT_EQ(Info.m_TeeRenderFlags, TEE_CUSTOM_OUTLINE_COLOR | TEE_PREVIEW_LAYER_BODY);
	EXPECT_TRUE(CTeeRenderLayers(Info, 0).Has(TEE_PREVIEW_LAYER_FEET));
}

TEST(TeeRenderLayers, SizedBodyPreviewBorrowsTheSkinAndKeepsTheWorldPose)
{
	auto Info = MakeInfo();
	Info.m_TeeRenderFlags = TEE_CUSTOM_OUTLINE_COLOR | TEE_PREVIEW_LAYER_EYES;
	Info.m_OutlineColor = ColorRGBA(0, 1, 0, 1);
	Info.m_OriginalRenderSkin.m_QmChatAvatar = std::make_shared<QmChatAvatar::SSource>();
	const CTeeRenderLayers World(Info);
	const CTeeRenderLayers Preview(Info, TEE_PREVIEW_LAYER_BODY, 18.75f);
	EXPECT_EQ(&Preview.m_Info, &Info);
	EXPECT_EQ(Info.m_OriginalRenderSkin.m_QmChatAvatar.use_count(), 1);
	EXPECT_TRUE(Preview.Has(TEE_PREVIEW_LAYER_BODY));
	EXPECT_FALSE(Preview.Has(TEE_PREVIEW_LAYER_EYES));
	EXPECT_EQ(Preview.OutlineColor(ColorRGBA(1, 0, 0, 1), 0.25f), ColorRGBA(0, 1, 0, 0.25f));
	const auto Size = Preview.ResolveSize6(false, 1.15f, vec2(1.0f, 1.0f));
	EXPECT_FLOAT_EQ(Size.m_BaseSize, 18.75f);
	EXPECT_EQ(Size.m_FootSize, vec2(18.75f, 9.375f));
	EXPECT_FLOAT_EQ(Size.m_FootOutlineSize, 18.75f);
	EXPECT_FLOAT_EQ(World.ResolveSize6(false, 1.0f, vec2(1.0f, 1.0f)).m_BaseSize, 64.0f);
	EXPECT_TRUE(World.Has(TEE_PREVIEW_LAYER_EYES));
	EXPECT_FALSE(World.Has(TEE_PREVIEW_LAYER_BODY));
	EXPECT_FLOAT_EQ(Info.m_Size, 64.0f);
}

TEST(TeeRenderLayers, TinyClassicUsesThePreviewSizeForBodyFeetAndOutlines)
{
	const CScopedGeometryConfig Config;
	const auto Info = MakeInfo();
	const CTeeRenderLayers Layers(Info, Info.m_TeeRenderFlags, 32.0f);
	const auto Size = Layers.ResolveSize6(true, 1.1f, vec2(1.25f, 0.75f));
	EXPECT_FLOAT_EQ(Size.m_BaseSize, 24.64f);
	EXPECT_FLOAT_EQ(Size.m_AnimScale, 0.385f);
	EXPECT_FLOAT_EQ(Size.m_FootAnimScale, 0.5f);
	EXPECT_FLOAT_EQ(Size.m_FootSize.x, 37.4f);
	EXPECT_FLOAT_EQ(Size.m_FootSize.y, 11.22f);
	EXPECT_FLOAT_EQ(Size.m_FootOutlineSize, 29.92f);
	g_Config.m_ClFatSkins = 1;
	float BodyScale;
	CRenderTools::GetRenderTeeBodyScale(Size.m_BaseSize, BodyScale);
	EXPECT_FLOAT_EQ(BodyScale, 0.5005f);
}

TEST(TeeRenderLayers, ClassicWhiteFeetRecoverTheOriginalOutlineIndependently)
{
	CGeometryTextureFactory Graphics;
	CTeeRenderInfo Info = MakeInfo();
	Info.m_ColorableRenderSkin.m_FeetOutline = Graphics.Texture(2);
	++Graphics.m_Generation;
	Info.m_ColorableRenderSkin.m_Feet = Graphics.Texture(3);
	Info.m_OriginalRenderSkin.m_FeetOutline = Graphics.Texture(4);
	Info.m_OriginalRenderSkin.m_Feet = Graphics.Texture(5);
	const CTeeRenderLayers Layers(Info);
	const auto White = Layers.ResolveFeet6(&Graphics, true);
	EXPECT_EQ(White.m_Fill.Id(), 3);
	EXPECT_EQ(White.m_Outline.Id(), 4);
	EXPECT_TRUE(White.m_White);

	++Graphics.m_Generation;
	Info.m_OriginalRenderSkin.m_Feet = Graphics.Texture(5);
	const auto Reloaded = Layers.ResolveFeet6(&Graphics, true);
	EXPECT_EQ(Reloaded.m_Fill.Id(), 5);
	EXPECT_FALSE(Reloaded.m_Outline.IsValid());
	EXPECT_FALSE(Reloaded.m_White);
}

TEST(TeeRenderLayers, SixupSharesOneLiveTextureBetweenBothPassesAndRespectsTheConnection)
{
	CGeometryTextureFactory Graphics;
	CTeeRenderInfo Info = MakeInfo();
	constexpr int Part = protocol7::SKINPART_FEET;
	Info.m_aSixup[0].m_aOriginalTextures[Part] = Graphics.Texture(1);
	Info.m_aSixup[1].m_aOriginalTextures[Part] = Graphics.Texture(2);
	Info.m_aSixup[1].m_aColorableTextures[Part] = Graphics.Texture(3);
	const CTeeRenderLayers Layers(Info);
	const auto White = Layers.ResolveFeet7(&Graphics, 1, true);
	EXPECT_EQ(White.m_Fill.Id(), 3);
	EXPECT_EQ(White.m_Outline.Id(), 3);
	EXPECT_TRUE(White.m_White);
	EXPECT_EQ(Graphics.m_Checks, 1);
	EXPECT_EQ(Layers.ResolveFeet7(&Graphics, 0, true).m_Fill.Id(), 1);
	EXPECT_EQ(Layers.ResolveFeet7(&Graphics, 1, false).m_Fill.Id(), 2);
	Info.m_aSixup[1].m_aUseCustomColors[Part] = true;
	++Graphics.m_Generation;
	Info.m_aSixup[1].m_aOriginalTextures[Part] = Graphics.Texture(2);
	EXPECT_FALSE(Layers.ResolveFeet7(&Graphics, 1, false).m_Fill.IsValid());
}

TEST(PlayerRenderList, OffscreenHookNeedsAHandButAnIncomingGuideNeedsNoSkin)
{
	CQmPlayerRenderList List(1, 1, false);
	EXPECT_FALSE(List.Add(0, 0, false, EQmHookGuide::HIDDEN));
	EXPECT_TRUE(List.Add(2, 1, false, EQmHookGuide::HIDDEN));
	EXPECT_FALSE(List.Add(3, -1, false, EQmHookGuide::PRESSED));
	ASSERT_EQ(List.Hooks().size(), 1u);
	EXPECT_EQ(List.Hooks()[0], 2);
	EXPECT_FALSE(List.LocalHook());
	ASSERT_EQ(List.Players().size(), 1u);
	EXPECT_EQ(List.Players()[0].m_ClientId, 3);
	EXPECT_EQ(List.Players()[0].m_Guide, EQmHookGuide::PRESSED);
	EXPECT_FALSE(List.Players()[0].m_Tee);
	EXPECT_FALSE(List.LastPlayer());
}

TEST(PlayerRenderList, HooksEndWithLocalAndBodiesEndWithSpectatedPlayer)
{
	CQmPlayerRenderList List(1, 2, false);
	EXPECT_TRUE(List.Add(0, 1, true, EQmHookGuide::NORMAL));
	EXPECT_TRUE(List.Add(1, 1, true, EQmHookGuide::HIDDEN));
	EXPECT_TRUE(List.Add(2, 1, false, EQmHookGuide::PRESSED));
	EXPECT_TRUE(List.Add(3, 0, true, EQmHookGuide::HIDDEN));
	ASSERT_EQ(List.Hooks().size(), 2u);
	EXPECT_EQ(List.Hooks()[0], 0);
	EXPECT_EQ(List.Hooks()[1], 2);
	EXPECT_TRUE(List.LocalHook());
	ASSERT_EQ(List.Players().size(), 3u);
	EXPECT_EQ(List.Players()[0].m_ClientId, 0);
	EXPECT_EQ(List.Players()[1].m_ClientId, 1);
	EXPECT_EQ(List.Players()[2].m_ClientId, 3);
	ASSERT_TRUE(List.LastPlayer());
	EXPECT_EQ(List.LastPlayer()->m_ClientId, 2);
	EXPECT_TRUE(List.LastPlayer()->m_Tee);
	EXPECT_EQ(List.LastPlayer()->m_Guide, EQmHookGuide::PRESSED);
}

TEST(PlayerRenderList, SwappedGhostsKeepAllOffscreenBodiesEvenInFreeview)
{
	CQmPlayerRenderList List(-1, -1, true);
	for(int Id = 0; Id < MAX_CLIENTS; ++Id)
		ASSERT_TRUE(List.Add(Id, 1, false, EQmHookGuide::HIDDEN));
	ASSERT_EQ(List.Players().size(), static_cast<size_t>(MAX_CLIENTS));
	ASSERT_EQ(List.Hooks().size(), static_cast<size_t>(MAX_CLIENTS));
	EXPECT_EQ(List.Hooks().back(), MAX_CLIENTS - 1);
	EXPECT_TRUE(List.Players().back().m_Tee);
	EXPECT_FALSE(List.LocalHook());
	EXPECT_FALSE(List.LastPlayer());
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

TEST(TeeGroundSample, RenderingOverrideKeepsFractionalPositionAndLeavesTheGhostOnItsSnapshot)
{
	CNetObj_Character Current{};
	Current.m_X = 32;
	Current.m_Y = -16;
	const vec2 Position(51.5f, 3.25f);
	const auto Body = QmTeeGroundSample(Current, &Position);
	const auto Ghost = QmTeeGroundSample(Current);
	ASSERT_TRUE(Body);
	ASSERT_TRUE(Ghost);
	EXPECT_EQ(*Body, vec2(51.5f, 19.25f));
	EXPECT_EQ(*Ghost, vec2(32, 0));
}

TEST(TeeGroundSample, InvalidCoordinatesNeverFallBackToTheOtherPosition)
{
	CNetObj_Character Current{};
	const vec2 Invalid(std::numeric_limits<float>::infinity(), 0);
	EXPECT_FALSE(QmTeeGroundSample(Current, &Invalid));
	Current.m_Y = std::numeric_limits<int>::max();
	EXPECT_FALSE(QmTeeGroundSample(Current));
	const vec2 Valid(6, 8);
	const auto Sample = QmTeeGroundSample(Current, &Valid);
	ASSERT_TRUE(Sample);
	EXPECT_EQ(*Sample, vec2(6, 24));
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

TEST(TeeRenderOverride, StandingAndGhostPosesBorrowTheSkinUntilTheyDiffer)
{
	CTeeRenderInfo Original = MakeInfo();
	Original.m_OriginalRenderSkin.m_QmChatAvatar = std::make_shared<QmChatAvatar::SSource>();
	CQmTeeRenderOverride Tee(&Original);
	Tee.SetPlayerPose(true, false);
	CQmTeeRenderOverride Ghost(Tee.Get());
	Ghost.SetPlayerPose(true, false);
	EXPECT_EQ(Ghost.Get(), &Original);
	EXPECT_EQ(Original.m_OriginalRenderSkin.m_QmChatAvatar.use_count(), 1);

	Ghost.SetPlayerPose(false, false);
	EXPECT_FALSE(Ghost.Get()->m_GotAirJump);
	EXPECT_TRUE(Tee.Get()->m_GotAirJump);
	Tee.SetPlayerPose(true, true);
	EXPECT_TRUE(Tee.Get()->m_FeetFlipped);
	EXPECT_FALSE(Ghost.Get()->m_FeetFlipped);
	EXPECT_FALSE(Original.m_FeetFlipped);
}

TEST(TeeRenderOverride, PlayerPoseRestoresWorldScaleAndKeepsExistingEffects)
{
	CTeeRenderInfo Original = MakeInfo();
	Original.m_Size = 24.0f;
	CQmTeeRenderOverride Tee(&Original);
	Tee.SetPlayerPose(true, false);
	const auto *pWorld = Tee.Get();
	EXPECT_FLOAT_EQ(pWorld->m_Size, 64.0f);
	EXPECT_FLOAT_EQ(Original.m_Size, 24.0f);
	Tee.SetFlags(TEE_EFFECT_FROZEN);
	Tee.SetPlayerPose(false, true);
	Tee.SetPlayerPose(true, false);
	EXPECT_EQ(Tee.Get(), pWorld);
	EXPECT_TRUE(pWorld->m_GotAirJump);
	EXPECT_FALSE(pWorld->m_FeetFlipped);
	EXPECT_EQ(pWorld->m_TeeRenderFlags, TEE_EFFECT_FROZEN);
}

TEST(TeeRenderOverride, UnbindingAnOffscreenPlayerReleasesTheLastAvatarReference)
{
	CTeeRenderInfo Original = MakeInfo();
	Original.m_OriginalRenderSkin.m_QmChatAvatar = std::make_shared<QmChatAvatar::SSource>();
	const std::weak_ptr<const QmChatAvatar::SSource> Avatar = Original.m_OriginalRenderSkin.m_QmChatAvatar;
	CQmTeeRenderOverride Tee(&Original);
	Tee.Edit().m_QmSkinOutlineWidth = 2;
	Original.m_OriginalRenderSkin.m_QmChatAvatar.reset();
	ASSERT_FALSE(Avatar.expired());
	Tee.SetSource(nullptr);
	EXPECT_TRUE(Avatar.expired());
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

namespace
{
	void ExpectPose(const CAnimState &State, int Animation, float Time)
	{
		CAnimState Reference;
		Reference.Set(&g_pData->m_aAnimations[ANIM_BASE], 0.0f);
		if(Animation != ANIM_BASE)
			Reference.Add(&g_pData->m_aAnimations[Animation], Time, 1.0f);
		for(auto Part : {&CAnimState::GetBody, &CAnimState::GetBackFoot, &CAnimState::GetFrontFoot, &CAnimState::GetAttach})
		{
			const auto *pExpected = (Reference.*Part)();
			const auto *pActual = (State.*Part)();
			EXPECT_FLOAT_EQ(pActual->m_Time, pExpected->m_Time);
			EXPECT_FLOAT_EQ(pActual->m_X, pExpected->m_X);
			EXPECT_FLOAT_EQ(pActual->m_Y, pExpected->m_Y);
			EXPECT_FLOAT_EQ(pActual->m_Angle, pExpected->m_Angle);
		}
	}
}

TEST(PlayerAnimation, LandingAndTurningSelectTheSameBaseAndIdlePoses)
{
	CAnimState State;
	State.SetPlayerMovement({17.0f, 1, -1.0f, true, true, false});
	ExpectPose(State, ANIM_INAIR, 0.0f);
	State.SetPlayerMovement({17.0f, 1, -1.0f, false, true, false});
	ExpectPose(State, ANIM_SIT_LEFT, 0.0f);
	State.SetPlayerMovement({17.0f, -1, 0.0f, false, true, false});
	ExpectPose(State, ANIM_SIT_RIGHT, 0.0f);
	State.SetPlayerMovement({17.0f, 0, 1.0f, false, false, true});
	ExpectPose(State, ANIM_IDLE, 0.0f);
	State.SetPlayerMovement({17.0f, 2, 1.0f, false, false, true});
	ExpectPose(State, ANIM_BASE, 0.0f);
}

TEST(PlayerAnimation, WalkAndRunWrapOnTheLeftOfTheMap)
{
	CAnimState State;
	State.SetPlayerMovement({-125.0f, 4999, 1.0f, false, false, false});
	ExpectPose(State, ANIM_WALK, 0.75f);
	State.SetPlayerMovement({-125.0f, -5000, 1.0f, false, false, false});
	ExpectPose(State, ANIM_RUN_LEFT, 0.375f);
	State.SetPlayerMovement({275.0f, 5000, -1.0f, false, false, false});
	ExpectPose(State, ANIM_RUN_RIGHT, 0.375f);
}

TEST(PlayerAnimation, SwingOnlyChangesAttachmentAndNeverLeaksIntoNextPlayer)
{
	const CAnimState::SPlayerMotion Standing{42.0f, 0, 1.0f, false, false, false};
	CAnimState State;
	State.SetPlayerMovement(Standing);
	State.Add(&g_pData->m_aAnimations[ANIM_HAMMER_SWING], 0.4f, 0.5f);
	EXPECT_FLOAT_EQ(State.GetAttach()->m_Angle, 0.15f);
	EXPECT_FLOAT_EQ(State.GetBody()->m_Y, -4.0f);
	EXPECT_FLOAT_EQ(State.GetBackFoot()->m_X, -7.0f);
	EXPECT_FLOAT_EQ(State.GetFrontFoot()->m_X, 7.0f);
	State.SetPlayerMovement(Standing);
	ExpectPose(State, ANIM_IDLE, 0.0f);
	EXPECT_FLOAT_EQ(CAnimState::GetIdle()->GetAttach()->m_Angle, 0.0f);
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

TEST(TeeRenderGeometry, BorrowedSizeMatchesResizedIdleSkinOnBothConnections)
{
	const CScopedGeometryConfig Config;
	auto Info = MakeInfo();
	CGeometryTextureFactory Textures;
	Info.m_aSixup[1].m_aOriginalTextures[protocol7::SKINPART_BODY] = Textures.BodyTexture();
	const CAnimState *pIdle = CAnimState::GetIdle();
	for(int Dummy : {0, 1})
	{
		SCOPED_TRACE(Dummy);
		g_Config.m_ClDummy = Dummy;
		for(int Fat : {0, 1})
		{
			SCOPED_TRACE(Fat);
			g_Config.m_ClFatSkins = Fat;
			for(float Size : {0.0f, 11.37f, 16.0f, 32.125f, 80.0f})
			{
				SCOPED_TRACE(Size);
				auto Resized = Info;
				Resized.m_Size = Size;
				vec2 Expected, Actual;
				CRenderTools::GetRenderTeeOffsetToRenderedTee(pIdle, &Resized, Expected);
				const CTeeRenderLayers Layers(Info, Info.m_TeeRenderFlags, Size);
				CRenderTools::GetRenderTeeOffsetToRenderedTee(pIdle, Layers, Actual);
				EXPECT_EQ(Actual, Expected);
			}
		}
	}
	EXPECT_FLOAT_EQ(Info.m_Size, 64.0f);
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
