// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <game/client/components/hud_frozen_tee_state.h>
#include <game/client/components/hud_media_island_logic.h>
#include <game/client/components/tclient/pet.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>

TEST(QmHudMediaIslandSdfBounds, PaddingContainsSmoothUnionAndFeatherOverflow)
{
	constexpr float ScreenPixelSize = 0.5f;
	const float StrongSmoothUnion = QmHudMediaIslandBlobBlend(8.0f, 1.0f);
	const float RequiredOverflow = StrongSmoothUnion * 0.25f + ScreenPixelSize * 0.9f;

	SHudMediaIslandSdfRenderState LeftSatelliteState;
	LeftSatelliteState.m_ItemCount = 1;
	LeftSatelliteState.m_Items[0].m_SmoothUnion = StrongSmoothUnion;
	LeftSatelliteState.m_ScreenPixelSize = ScreenPixelSize;
	EXPECT_GE(QmHudMediaIslandSdfPadding(LeftSatelliteState), RequiredOverflow);

	SHudMediaIslandSdfRenderState RightSatelliteState;
	RightSatelliteState.m_HasRightCapsule = true;
	RightSatelliteState.m_RightCapsule.m_SmoothUnion = StrongSmoothUnion;
	RightSatelliteState.m_ScreenPixelSize = ScreenPixelSize;
	EXPECT_GE(QmHudMediaIslandSdfPadding(RightSatelliteState), RequiredOverflow);

	SHudMediaIslandSdfRenderState RestingState;
	RestingState.m_ScreenPixelSize = ScreenPixelSize;
	EXPECT_FLOAT_EQ(QmHudMediaIslandSdfPadding(RestingState), 1.5f);

	SHudMediaIslandSdfRenderState ShadowState;
	ShadowState.m_ScreenPixelSize = ScreenPixelSize;
	ShadowState.m_OuterShadowSize = 3.0f;
	EXPECT_GE(QmHudMediaIslandSdfPadding(ShadowState), 3.0f + ScreenPixelSize * 0.9f);
}

TEST(QmHudMediaIslandSdfBounds, OuterRectKeepsEveryLiquidEdgeInsideTheQuad)
{
	SHudMediaIslandSdfRenderState State;
	State.m_MainRect = {10.0f, 10.0f, 20.0f, 10.0f};
	State.m_ItemCount = 1;
	State.m_Items[0].m_Center = vec2(4.0f, 15.0f);
	State.m_Items[0].m_Radii = vec2(4.0f, 5.0f);
	State.m_Items[0].m_SmoothUnion = 8.0f;
	State.m_HasRightCapsule = true;
	State.m_RightCapsule.m_Rect = {32.0f, 10.0f, 8.0f, 10.0f};
	State.m_RightCapsule.m_SmoothUnion = 8.0f;
	State.m_ScreenPixelSize = 0.5f;

	const float Padding = QmHudMediaIslandSdfPadding(State);
	const CUIRect OuterRect = QmHudMediaIslandSdfOuterRect(State);
	EXPECT_FLOAT_EQ(OuterRect.x, -Padding);
	EXPECT_FLOAT_EQ(OuterRect.y, 10.0f - Padding);
	EXPECT_FLOAT_EQ(OuterRect.x + OuterRect.w, 40.0f + Padding);
	EXPECT_FLOAT_EQ(OuterRect.y + OuterRect.h, 20.0f + Padding);
}

TEST(QmHudMediaIslandBackdrop, TransparentOpacityIncludesPureBlurAndSkipsOpaqueBackground)
{
	EXPECT_TRUE(QmHudMediaIslandShouldPrepareBackdropBlur(0, true));
	EXPECT_TRUE(QmHudMediaIslandShouldPrepareBackdropBlur(1, true));
	EXPECT_TRUE(QmHudMediaIslandShouldPrepareBackdropBlur(99, true));
	EXPECT_FALSE(QmHudMediaIslandShouldPrepareBackdropBlur(100, true));
	EXPECT_FALSE(QmHudMediaIslandShouldPrepareBackdropBlur(0, false));
	EXPECT_FALSE(QmHudMediaIslandShouldPrepareBackdropBlur(99, false));
}

TEST(QmHudMediaIslandBackdrop, MapsTheAnimatedOuterRectToTheCapturedScreenTexture)
{
	const CUIRect OuterRect = {120.0f, 30.0f, 80.0f, 40.0f};
	const CUIRect ScreenRect = {0.0f, 0.0f, 400.0f, 200.0f};
	const vec4 BackdropUv = QmHudMediaIslandBackdropUv(OuterRect, ScreenRect);

	EXPECT_FLOAT_EQ(BackdropUv.x, 0.3f);
	EXPECT_FLOAT_EQ(BackdropUv.y, 0.85f);
	EXPECT_FLOAT_EQ(BackdropUv.z, 0.2f);
	EXPECT_FLOAT_EQ(BackdropUv.w, -0.2f);
	const vec4 InvalidBackdropUv = QmHudMediaIslandBackdropUv(OuterRect, CUIRect());
	EXPECT_FLOAT_EQ(InvalidBackdropUv.x, 0.0f);
	EXPECT_FLOAT_EQ(InvalidBackdropUv.y, 0.0f);
	EXPECT_FLOAT_EQ(InvalidBackdropUv.z, 0.0f);
	EXPECT_FLOAT_EQ(InvalidBackdropUv.w, 0.0f);
}

TEST(QmHudMediaIslandSdfGpuPacking, CopiesAllShapeAndAnimationInputs)
{
	SHudMediaIslandSdfRenderState State;
	State.m_Rect = {1.0f, 2.0f, 80.0f, 24.0f};
	State.m_MainRect = {10.0f, 2.0f, 50.0f, 20.0f};
	State.m_MainRadius = 10.0f;
	State.m_MainCorners = IGraphics::CORNER_T | IGraphics::CORNER_BR;
	State.m_MainDisabledCornerRadius = 2.0f;
	State.m_ItemCount = 1;
	State.m_Items[0].m_Center = vec2(5.0f, 12.0f);
	State.m_Items[0].m_Radii = vec2(8.0f, 9.0f);
	State.m_Items[0].m_SmoothUnion = 3.0f;
	State.m_Items[0].m_ContentAlpha = 0.8f;
	State.m_Items[0].m_ContentScale = 0.7f;
	State.m_Items[0].m_CountdownProgress = 0.6f;
	State.m_Items[0].m_RingColor = ColorRGBA(0.1f, 0.9f, 1.0f, 0.7f);
	State.m_HasRightCapsule = true;
	State.m_RightCapsule.m_Rect = {62.0f, 2.0f, 20.0f, 20.0f};
	State.m_RightCapsule.m_Radius = 10.0f;
	State.m_RightCapsule.m_SmoothUnion = 4.0f;
	State.m_RingRadius = 6.0f;
	State.m_RingThickness = 1.5f;
	State.m_BackgroundColor = ColorRGBA(0.02f, 0.03f, 0.05f, 0.9f);
	State.m_ScreenPixelSize = 0.5f;
	State.m_OuterShadowSize = 1.0f;
	State.m_OuterShadowOpacity = 0.14f;
	State.m_BackdropUv = vec4(0.1f, 0.9f, 0.2f, -0.3f);

	IGraphics::SMediaIslandSdfParams Params;
	ASSERT_TRUE(QmHudMediaIslandBuildGpuSdfParams(State, Params));
	EXPECT_EQ(Params.ItemCount(), 1);
	EXPECT_TRUE(Params.HasRightCapsule());
	EXPECT_EQ(Params.MainCorners(), State.m_MainCorners);
	EXPECT_FLOAT_EQ(Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_RECT].z, 80.0f);
	EXPECT_FLOAT_EQ(Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_RESERVED].x, 1.0f);
	EXPECT_FLOAT_EQ(Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_RESERVED].y, 0.14f);
	EXPECT_FLOAT_EQ(Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_RESERVED].z, 0.0f);
	EXPECT_FLOAT_EQ(Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_RESERVED].w, 0.0f);
	EXPECT_FLOAT_EQ(Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_BACKDROP_UV].x, State.m_BackdropUv.x);
	EXPECT_FLOAT_EQ(Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_BACKDROP_UV].y, State.m_BackdropUv.y);
	EXPECT_FLOAT_EQ(Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_BACKDROP_UV].z, State.m_BackdropUv.z);
	EXPECT_FLOAT_EQ(Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_BACKDROP_UV].w, State.m_BackdropUv.w);
	EXPECT_FLOAT_EQ(Params.Item(0, 0).z, 8.0f);
	EXPECT_FLOAT_EQ(Params.Item(0, 1).w, 0.6f);
	EXPECT_FLOAT_EQ(Params.Item(0, 2).g, 0.9f);
	EXPECT_FLOAT_EQ(Params.Item(0, 2).a, 0.7f);
}

TEST(QmHudMediaIslandSdfGpuPacking, ShellRippleWorksWithoutRightSatelliteAndDefaultsToOff)
{
	SHudMediaIslandSdfRenderState State;
	State.m_MainRect = {10.0f, 0.0f, 100.0f, 20.0f};
	State.m_Rect = QmHudMediaIslandSdfOuterRect(State);
	IGraphics::SMediaIslandSdfParams Params;
	ASSERT_TRUE(QmHudMediaIslandBuildGpuSdfParams(State, Params));
	EXPECT_FLOAT_EQ(Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_CAPSULE_PARAMS].z, 0.0f);
	State.m_ShellRippleAmplitude = 0.15f;
	State.m_ShellRipplePhase = 1.2f;
	ASSERT_TRUE(QmHudMediaIslandBuildGpuSdfParams(State, Params));
	EXPECT_FALSE(Params.HasRightCapsule());
	EXPECT_FLOAT_EQ(Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_CAPSULE_PARAMS].z, 0.15f);
	EXPECT_FLOAT_EQ(Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_CAPSULE_PARAMS].w, 1.2f);
}

TEST(QmHudMediaIslandSdfGpuPacking, GrowingCardAndSpectatorCapsuleShareOneSurface)
{
	SHudMediaIslandSdfRenderState State;
	State.m_MainRect = {40, 4, 60, 20};
	State.m_HasRightCapsule = true;
	State.m_RightCapsule = {{110, 4, 30, 20}, 10, 2};
	State.m_AttachedCard = {{22, 20, 100, 45}, 6, 4};
	State.m_Glow.m_RimOpacity = 0.6f;
	State.m_Rect = QmHudMediaIslandSdfOuterRect(State);
	EXPECT_LT(State.m_Rect.x, 22.0f);
	EXPECT_GT(State.m_Rect.x + State.m_Rect.w, 140.0f);
	EXPECT_GT(State.m_Rect.y + State.m_Rect.h, 65.0f);
	IGraphics::SMediaIslandSdfParams Params;
	ASSERT_TRUE(QmHudMediaIslandBuildGpuSdfParams(State, Params));
	EXPECT_TRUE(Params.HasRightCapsule());
	EXPECT_FLOAT_EQ(Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_CARD_RECT].w, 45.0f);
	EXPECT_FLOAT_EQ(Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_CARD_PARAMS].y, 4.0f);
	EXPECT_FLOAT_EQ(Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_CARD_PARAMS].z, 0.6f);
}

TEST(QmHudMediaIslandSdfBounds, RipplePaddingAlsoContainsTheDisplacedShadow)
{
	SHudMediaIslandSdfRenderState State;
	State.m_MainRect = {10.0f, 0.0f, 100.0f, 20.0f};
	State.m_OuterShadowSize = 3.0f;
	State.m_ScreenPixelSize = 0.25f;
	const CUIRect Rest = QmHudMediaIslandSdfOuterRect(State);
	State.m_ShellRippleAmplitude = 0.175f;
	const CUIRect Moving = QmHudMediaIslandSdfOuterRect(State);
	EXPECT_NEAR(Rest.x - Moving.x, 0.175f, 0.0001f);
	EXPECT_NEAR(Rest.y - Moving.y, 0.175f, 0.0001f);
	EXPECT_NEAR(Moving.w - Rest.w, 0.35f, 0.0001f);
	EXPECT_NEAR(Moving.h - Rest.h, 0.35f, 0.0001f);
}

TEST(QmHudIslandGlow, TrackChangeMakesOneTurnAndLateCoverDoesNotRestartIt)
{
	CHudIslandGlow Glow;
	CHudIslandGlow::SInput Input;
	Input.m_Mode = 1;
	Input.m_MotionLevel = 2;
	Input.m_Now = 1000000.0;
	EXPECT_FLOAT_EQ(Glow.Update(Input).m_Alpha, 0.0f);
	Input.m_TrackChanged = true;
	Glow.Update(Input);
	Input.m_TrackChanged = false;
	Input.m_Now += 0.45;
	const auto Quarter = Glow.Update(Input);
	EXPECT_GT(Quarter.m_Alpha, 0.0f);
	EXPECT_NEAR(Quarter.m_Phase, 0.25f, 0.0001f);
	const ColorRGBA Album(1.0f, 0.05f, 0.05f, 1.0f);
	Input.m_pAlbumColor = &Album;
	Input.m_Now += 0.45;
	const auto Half = Glow.Update(Input);
	EXPECT_NEAR(Half.m_Phase, 0.5f, 0.0001f);
	EXPECT_GT(Half.m_aColors[0].r, Quarter.m_aColors[0].r);
	Input.m_Now += 0.91;
	EXPECT_FLOAT_EQ(Glow.Update(Input).m_Alpha, 0.0f);
}

TEST(QmHudIslandGlow, ReplacementMessageExtendsPulseWithoutRestartingFromBlack)
{
	CHudIslandGlow Glow;
	CHudIslandGlow::SInput Input;
	Input.m_Mode = 1;
	Input.m_MotionLevel = 2;
	Input.m_MessageStart = 100;
	Glow.Update(Input);
	Input.m_Now = 0.6;
	const auto First = Glow.Update(Input);
	ASSERT_GT(First.m_Alpha, 0.0f);
	Input.m_MessageStart = 700;
	const auto Next = Glow.Update(Input);
	EXPECT_FLOAT_EQ(Next.m_Alpha, First.m_Alpha);
	EXPECT_FLOAT_EQ(Next.m_Phase, First.m_Phase);
	Input.m_Now = 1.1;
	EXPECT_GT(Glow.Update(Input).m_Alpha, 0.0f);
	Input.m_Now = 1.6;
	EXPECT_FLOAT_EQ(Glow.Update(Input).m_Alpha, 0.0f);
	Input.m_MessageStart = 900;
	Input.m_MessageAge = 1.4;
	Glow.Update(Input);
	Input.m_Now += 0.2;
	EXPECT_FLOAT_EQ(Glow.Update(Input).m_Alpha, 0.0f);
}

TEST(QmHudIslandGlow, FinishKeepsFullPaletteAndIgnoresOverlappingEvents)
{
	CHudIslandGlow Glow;
	CHudIslandGlow::SInput Input;
	Input.m_Mode = 1;
	Input.m_MotionLevel = 2;
	Input.m_FinishId = 7;
	const ColorRGBA Album(0, 0, 0, 1);
	Input.m_pAlbumColor = &Album;
	Glow.Update(Input);
	Input.m_Now = 0.4;
	const auto Finish = Glow.Update(Input);
	EXPECT_FLOAT_EQ(Finish.m_Alpha, 1.0f);
	EXPECT_FLOAT_EQ(Finish.m_aColors[0].b, ui_token::island_glow::COLORS[0].b);
	Input.m_Now = 1.2;
	Input.m_TrackChanged = true;
	Input.m_MessageStart = 200;
	Glow.Update(Input);
	Input.m_Now = 1.9;
	Input.m_TrackChanged = false;
	EXPECT_FLOAT_EQ(Glow.Update(Input).m_Alpha, 0.0f);
	Input.m_FinishId = 8;
	Glow.Update(Input);
	Input.m_Now = 2.1;
	EXPECT_GT(Glow.Update(Input).m_Alpha, 0.0f);
}

TEST(QmHudIslandGlow, RimOpacityComesFromItsOwnSettingNotPulseAlpha)
{
	const int SavedOpacity = g_Config.m_QmHudIslandGlowOpacity;
	g_Config.m_QmHudIslandGlowOpacity = 45;
	CHudIslandGlow Glow;
	CHudIslandGlow::SInput Input;
	Input.m_Mode = 2;
	Input.m_MotionLevel = 2;
	const auto Idle = Glow.Update(Input);
	EXPECT_FLOAT_EQ(Idle.m_RimOpacity, 0.45f);
	Input.m_Now = 0.3;
	Input.m_TrackChanged = true;
	Glow.Update(Input);
	Input.m_Now = 0.42;
	Input.m_TrackChanged = false;
	const auto Pulsing = Glow.Update(Input);
	EXPECT_FLOAT_EQ(Pulsing.m_RimOpacity, 0.45f);
	EXPECT_GT(Pulsing.m_Alpha, Idle.m_Alpha);
	g_Config.m_QmHudIslandGlowOpacity = 0;
	Input.m_Now = 0.6;
	EXPECT_FLOAT_EQ(Glow.Update(Input).m_RimOpacity, 0.0f);
	g_Config.m_QmHudIslandGlowOpacity = SavedOpacity;
}

TEST(QmHudIslandGlow, DisabledModesConsumeEventsAndReducedMotionStopsRotation)
{
	CHudIslandGlow Glow;
	CHudIslandGlow::SInput Input;
	Input.m_Mode = 2;
	Input.m_MotionLevel = 2;
	const auto Idle = Glow.Update(Input);
	ASSERT_GT(Idle.m_Alpha, 0.0f);
	Input.m_Now = 1.5;
	const auto Moving = Glow.Update(Input);
	EXPECT_NEAR(Moving.m_Phase, 0.25f, 0.0001f);
	Input.m_MotionLevel = 1;
	Input.m_Now = 1.9;
	const auto Reduced = Glow.Update(Input);
	EXPECT_FLOAT_EQ(Reduced.m_Phase, Moving.m_Phase);
	EXPECT_LT(Reduced.m_Alpha, Moving.m_Alpha);
	Input.m_MotionLevel = 0;
	Input.m_FinishId = 2;
	EXPECT_FLOAT_EQ(Glow.Update(Input).m_Alpha, 0.0f);
	Input.m_MotionLevel = 2;
	Input.m_Mode = 1;
	Input.m_Now = 2.2;
	EXPECT_FLOAT_EQ(Glow.Update(Input).m_Alpha, 0.0f);
	Input.m_FinishId = 0;
	Input.m_MessageStart = 11;
	Input.m_Mode = 0;
	EXPECT_FLOAT_EQ(Glow.Update(Input).m_Alpha, 0.0f);
	Input.m_Mode = 1;
	Input.m_Now += 0.3;
	EXPECT_FLOAT_EQ(Glow.Update(Input).m_Alpha, 0.0f);
}

TEST(QmHudMediaIslandSdfGpuPacking, GlowExpandsFusedBoundsInPixelsAndLeavesCountdownIntact)
{
	SHudMediaIslandSdfRenderState State;
	State.m_MainRect = {40, 4, 60, 20};
	State.m_AttachedCard = {{22, 20, 100, 45}, 6, 8};
	State.m_ItemCount = 1;
	State.m_Items[0].m_CountdownProgress = 0.75f;
	State.m_Items[0].m_RingColor = ColorRGBA(0.1f, 0.5f, 0.9f, 1.0f);
	State.m_ShellRippleAmplitude = 0.3f;
	State.m_ScreenPixelSize = 0.5f;
	const auto Rest = QmHudMediaIslandSdfOuterRect(State);
	State.m_Glow.m_Alpha = 0.7f;
	State.m_Glow.m_Phase = 0.375f;
	State.m_Glow.m_aColors[3] = ColorRGBA(1.0f, 0.4f, 0.2f, 1.0f);
	State.m_Rect = QmHudMediaIslandSdfOuterRect(State);
	EXPECT_NEAR(Rest.x - State.m_Rect.x, 3.0f, 0.001f);
	EXPECT_NEAR(State.m_Rect.h - Rest.h, 6.0f, 0.001f);
	using TParams = IGraphics::SMediaIslandSdfParams;
	TParams Params;
	ASSERT_TRUE(QmHudMediaIslandBuildGpuSdfParams(State, Params));
	const auto &Glow = Params.m_aData[TParams::DATA_GLOW];
	EXPECT_FLOAT_EQ(Glow.x, 0.375f);
	EXPECT_FLOAT_EQ(Glow.y, 0.7f);
	EXPECT_FLOAT_EQ(Glow.z, 0.675f);
	EXPECT_FLOAT_EQ(Glow.w, 3.0f);
	EXPECT_FLOAT_EQ(Params.m_aData[TParams::DATA_GLOW_COLORS + 3].y, 0.4f);
	EXPECT_FLOAT_EQ(Params.Item(0, 1).w, 0.75f);
	EXPECT_FLOAT_EQ(Params.Item(0, 2).z, 0.9f);
	State.m_Glow.m_RimPixels = 2.7f;
	ASSERT_TRUE(QmHudMediaIslandBuildGpuSdfParams(State, Params));
	EXPECT_FLOAT_EQ(Params.m_aData[TParams::DATA_GLOW].z, 1.35f);
	State.m_Glow = {};
	ASSERT_TRUE(QmHudMediaIslandBuildGpuSdfParams(State, Params));
	EXPECT_FLOAT_EQ(Params.m_aData[TParams::DATA_GLOW].y, 0.0f);
	EXPECT_FLOAT_EQ(Params.m_aData[TParams::DATA_GLOW_COLORS + 3].y, 0.0f);
}

TEST(QmMediaIslandGpuSdfContract, UsesFixedStd140FriendlyParameterBlock)
{
	static_assert(IGraphics::MEDIA_ISLAND_SDF_MAX_ITEMS == 12);
	static_assert(IGraphics::SMediaIslandSdfParams::DATA_RESERVED == 7);
	static_assert(IGraphics::SMediaIslandSdfParams::DATA_ITEM_STRIDE == 3);
	static_assert(IGraphics::SMediaIslandSdfParams::DATA_BACKDROP_UV == 44);
	static_assert(IGraphics::SMediaIslandSdfParams::DATA_GLOW == 47);
	static_assert(IGraphics::SMediaIslandSdfParams::DATA_GLOW_COLORS == 48);
	static_assert(IGraphics::SMediaIslandSdfParams::DATA_COUNT == 52);
	static_assert(sizeof(vec4) == sizeof(float) * 4);
	static_assert(sizeof(IGraphics::SMediaIslandSdfParams) == IGraphics::SMediaIslandSdfParams::DATA_COUNT * sizeof(vec4));

	IGraphics::SMediaIslandSdfParams Params;
	Params.Clear();
	Params.SetItemCount(12);
	Params.SetHasRightCapsule(true);
	Params.SetMainCorners(IGraphics::CORNER_ALL);
	EXPECT_EQ(Params.ItemCount(), 12);
	EXPECT_TRUE(Params.HasRightCapsule());
	EXPECT_EQ(Params.MainCorners(), IGraphics::CORNER_ALL);

	Params.SetItemCount(13);
	EXPECT_EQ(Params.ItemCount(), IGraphics::MEDIA_ISLAND_SDF_MAX_ITEMS);
}
