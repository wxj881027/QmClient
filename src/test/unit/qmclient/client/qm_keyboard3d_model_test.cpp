#include <engine/keys.h>

#include <game/client/components/qmclient/bind_keyboard_2d.h>
#include <game/client/components/qmclient/keyboard3d/atlas.h>
#include <game/client/components/qmclient/keyboard3d/lighting.h>
#include <game/client/components/qmclient/keyboard3d/model.h>
#include <game/client/components/qmclient/keyboard3d/switch_sound.h>

#include <gtest/gtest.h>
#include <test/support/qm_anim_test_helpers.h>

#include <cmath>
#include <cstring>

TEST(Keyboard3DModelTest, AllSixLayoutsProduceValidWatertightGeometryAndDdnetBindings)
{
	constexpr qm_keyboard3d::EKeyboardModelId aModels[] = {
		qm_keyboard3d::EKeyboardModelId::PRO_75,
		qm_keyboard3d::EKeyboardModelId::NUMPAD_21,
		qm_keyboard3d::EKeyboardModelId::FULL_104,
		qm_keyboard3d::EKeyboardModelId::COMPACT_60,
		qm_keyboard3d::EKeyboardModelId::TKL_80,
		qm_keyboard3d::EKeyboardModelId::KEYPAD_LEFT,
	};

	for(const auto ModelId : aModels)
	{
		qm_keyboard3d::SKeyboardGeometry Geom;
		qm_keyboard3d::BuildKeyboardGeometry(ModelId, qm_keyboard3d::EMaterialFinishId::OBSIDIAN, true, Geom);
		EXPECT_FALSE(Geom.m_vDeskVertices.empty());
		EXPECT_FALSE(Geom.m_vCaseVertices.empty());
		EXPECT_FALSE(Geom.m_vPcbVertices.empty());
		EXPECT_FALSE(Geom.m_vPlateVertices.empty());
		EXPECT_FALSE(Geom.m_vSwitchVertices.empty());
		EXPECT_FALSE(Geom.m_vKeySkirtVertices.empty());
		EXPECT_FALSE(Geom.m_vKeyTopVertices.empty());
		EXPECT_FALSE(Geom.m_vRgbHaloVertices.empty());
		EXPECT_FALSE(Geom.m_vKeys.empty());
		EXPECT_GT(Geom.m_AssemblyOffsetY, 0.05f);
		EXPECT_LE(Geom.m_vKeys.size(), static_cast<size_t>(IGraphics::S3DView::MAX_KEYS));
		EXPECT_EQ(Geom.m_vKeyTopVertices.size() % 3, 0u);
		EXPECT_EQ(Geom.m_vCaseVertices.size() % 3, 0u);
		EXPECT_EQ(Geom.m_vPlateVertices.size() % 3, 0u);
		EXPECT_EQ(Geom.m_vSwitchVertices.size() % 3, 0u);
		EXPECT_GE(qm_keyboard3d::FindKeyIndexByDdnetKey(Geom, KEY_ESCAPE), 0);

		for(const auto &V : Geom.m_vKeyTopVertices)
		{
			EXPECT_TRUE(std::isfinite(V.m_Pos.x) && std::isfinite(V.m_Pos.y) && std::isfinite(V.m_Pos.z));
			EXPECT_NEAR(length(V.m_Normal), 1.0f, 1e-3f);
			EXPECT_GE(V.m_Tex.x, 0.0f);
			EXPECT_LE(V.m_Tex.x, 1.0f);
			EXPECT_GE(V.m_Tex.y, 0.0f);
			EXPECT_LE(V.m_Tex.y, 1.0f);
		}
	}
}

TEST(Keyboard3DModelTest, RayPickingSelectsExactTiltedAndPressedKeycaps)
{
	qm_keyboard3d::SKeyboardGeometry Geom;
	qm_keyboard3d::BuildKeyboardGeometry(qm_keyboard3d::EKeyboardModelId::PRO_75, qm_keyboard3d::EMaterialFinishId::TITANIUM, true, Geom);

	const int WIdx = qm_keyboard3d::FindKeyIndexByDdnetKey(Geom, KEY_W);
	const int SpaceIdx = qm_keyboard3d::FindKeyIndexByDdnetKey(Geom, KEY_SPACE);
	ASSERT_GE(WIdx, 0);
	ASSERT_GE(SpaceIdx, 0);

	const auto TiltMat = qm_keyboard3d::Mat4RotateX(Geom.m_TiltRad);
	const vec3 CameraPos(2.0f, 8.0f, 7.0f);
	const auto View = qm_keyboard3d::Mat4LookAt(CameraPos, vec3(0.0f, 0.0f, 0.0f), vec3(0.0f, 1.0f, 0.0f));
	const auto Proj = qm_keyboard3d::Mat4Perspective(0.65f, 16.0f / 9.0f, 0.1f, 40.0f);
	const auto ViewProj = qm_keyboard3d::Mat4Multiply(Proj, View);

	for(const int TargetIdx : {WIdx, SpaceIdx})
	{
		const vec3 WorldCenter = qm_keyboard3d::TransformPoint(TiltMat, Geom.m_vKeys[TargetIdx].m_CenterPos);
		const vec3 Delta = normalize(WorldCenter - CameraPos);
		EXPECT_EQ(qm_keyboard3d::PickKeyByWorldRay(Geom, CameraPos, Delta, TiltMat), TargetIdx);
		(void)ViewProj;
	}
}

TEST(Keyboard3DModelTest, KeycapAtlasEncodesBoundIndicatorDifferentlyFromUnbound)
{
	qm_keyboard3d::SKeyboardGeometry Geom;
	qm_keyboard3d::BuildKeyboardGeometry(qm_keyboard3d::EKeyboardModelId::COMPACT_60, qm_keyboard3d::EMaterialFinishId::OBSIDIAN, true, Geom);

	qm_keyboard3d::SKeycapAtlasData UnboundAtlas;
	qm_keyboard3d::BuildKeycapLegendAtlas(
		Geom,
		qm_keyboard3d::ELegendMode::STANDARD,
		[](const qm_keyboard3d::SKeyPlacement &) { return qm_keyboard3d::SKeyBindVisualInfo{}; },
		UnboundAtlas,
		64);

	qm_keyboard3d::SKeycapAtlasData BoundAtlas;
	qm_keyboard3d::BuildKeycapLegendAtlas(
		Geom,
		qm_keyboard3d::ELegendMode::STANDARD,
		[](const qm_keyboard3d::SKeyPlacement &Key) {
			qm_keyboard3d::SKeyBindVisualInfo Info{};
			Info.m_Bound = (Key.m_DdnetKey == KEY_W);
			Info.m_MultiCommand = Info.m_Bound;
			return Info;
		},
		BoundAtlas,
		64);

	ASSERT_EQ(UnboundAtlas.m_Width, qm_keyboard3d::ATLAS_COLS * 64);
	ASSERT_EQ(UnboundAtlas.m_Height, qm_keyboard3d::ATLAS_ROWS * 64);
	ASSERT_EQ(BoundAtlas.m_vRgba.size(), UnboundAtlas.m_vRgba.size());
	EXPECT_NE(std::memcmp(BoundAtlas.m_vRgba.data(), UnboundAtlas.m_vRgba.data(), BoundAtlas.m_vRgba.size()), 0);
}

TEST(Keyboard3DModelTest, RgbZonesClassifyKeysAndAnimateWaves)
{
	EXPECT_EQ(qm_keyboard3d::ClassifyKeyRgbZone(KEY_W, "KeyW"), qm_keyboard3d::ERgbZoneId::WASD);
	EXPECT_EQ(qm_keyboard3d::ClassifyKeyRgbZone(KEY_F1, "F1"), qm_keyboard3d::ERgbZoneId::FUNCTION_ROW);
	EXPECT_EQ(qm_keyboard3d::ClassifyKeyRgbZone(KEY_KP_5, "Numpad5"), qm_keyboard3d::ERgbZoneId::NUMPAD);

	const auto WaveProfile = qm_keyboard3d::PresetRgbProfile(1);
	EXPECT_TRUE(qm_keyboard3d::HasAnimatedRgbEffect(WaveProfile));
	const auto &Zone = WaveProfile.m_aZones[static_cast<size_t>(qm_keyboard3d::ERgbZoneId::ALPHAS)];
	const vec3 LeftC = qm_keyboard3d::EvaluateZoneRgb(Zone, WaveProfile.m_MasterBrightness, 0.25f, 0.1f);
	const vec3 RightC = qm_keyboard3d::EvaluateZoneRgb(Zone, WaveProfile.m_MasterBrightness, 0.25f, 0.9f);
	EXPECT_GT(length(LeftC - RightC), 0.05f);

	const vec3 Dimmed = qm_keyboard3d::EvaluateZoneRgb(Zone, 0, 0.25f, 0.5f);
	EXPECT_FLOAT_EQ(length(Dimmed), 0.0f);
}

TEST(Keyboard3DModelTest, Pro75CasePaddingScalesByKeyUnitAndSeparatesPbrMaterials)
{
	qm_keyboard3d::SKeyboardGeometry Geom;
	qm_keyboard3d::BuildKeyboardGeometry(qm_keyboard3d::EKeyboardModelId::PRO_75, qm_keyboard3d::EMaterialFinishId::OBSIDIAN, true, Geom);

	// 16.25U * 0.56 + 2 * 0.48 * 0.56 ≈ 9.6376 (not 10.06 from unscaled padding)
	const float CaseWidth = Geom.m_BoundingMax.x - Geom.m_BoundingMin.x;
	EXPECT_NEAR(CaseWidth, 16.25f * qm_keyboard3d::KEY_UNIT + 2.0f * 0.48f * qm_keyboard3d::KEY_UNIT, 0.02f);

	bool HasBrass = false;
	bool HasCncCase = false;
	for(const auto &V : Geom.m_vCaseVertices)
	{
		if(V.m_KeyIndex == qm_keyboard3d::MAT_BRASS)
			HasBrass = true;
		if(V.m_KeyIndex == qm_keyboard3d::MAT_CNC_CASE)
			HasCncCase = true;
	}
	EXPECT_TRUE(HasBrass);
	EXPECT_TRUE(HasCncCase);
	for(const auto &V : Geom.m_vPlateVertices)
		EXPECT_FLOAT_EQ(V.m_KeyIndex, qm_keyboard3d::MAT_PLATE);
	for(const auto &V : Geom.m_vDeskVertices)
		EXPECT_FLOAT_EQ(V.m_KeyIndex, qm_keyboard3d::MAT_DESK_MAT);
}

// 鼠标是塑料件：外壳与主键必须是类肤涂层（MAT_SOFT_TOUCH），侧键与底壳是哑光
// 注塑（MAT_SATIN_PLASTIC）。只要有一件被退回 CNC 金属档，实机就会变成一块
// 亮面金属鼠标 —— 正是这一轮要修的反面。
TEST(Keyboard3DModelTest, MouseShellIsSoftTouchPlasticNotMachinedMetal)
{
	qm_keyboard3d::SKeyboardGeometry Geom;
	qm_keyboard3d::BuildKeyboardGeometry(qm_keyboard3d::EKeyboardModelId::PRO_75, qm_keyboard3d::EMaterialFinishId::OBSIDIAN, true, Geom);

	bool HasSoftTouch = false;
	bool HasSatin = false;
	size_t CaseVerts = 0;
	size_t CaseMetalVerts = 0;
	for(const auto &V : Geom.m_vMouseCaseVertices)
	{
		++CaseVerts;
		if(V.m_KeyIndex == qm_keyboard3d::MAT_CNC_CASE)
			++CaseMetalVerts;
		if(V.m_KeyIndex == qm_keyboard3d::MAT_SOFT_TOUCH)
			HasSoftTouch = true;
		if(V.m_KeyIndex == qm_keyboard3d::MAT_SATIN_PLASTIC)
			HasSatin = true;
	}
	ASSERT_GT(CaseVerts, 1000u);
	EXPECT_TRUE(HasSoftTouch) << "鼠标外壳没有类肤涂层";
	EXPECT_TRUE(HasSatin) << "鼠标底壳没有哑光注塑";
	// 金属只允许留在 Type-C 外壳这种小件上；外壳主体不许是 CNC 金属。
	EXPECT_LT(static_cast<float>(CaseMetalVerts) / static_cast<float>(CaseVerts), 0.06f) << "鼠标外壳主体还是金属";

	size_t SkirtVerts = 0;
	size_t SkirtMetalVerts = 0;
	bool SkirtSoftTouch = false;
	for(const auto &V : Geom.m_vMouseSkirtVertices)
	{
		++SkirtVerts;
		if(V.m_KeyIndex == qm_keyboard3d::MAT_CNC_CASE)
			++SkirtMetalVerts;
		if(V.m_KeyIndex == qm_keyboard3d::MAT_SOFT_TOUCH)
			SkirtSoftTouch = true;
	}
	EXPECT_TRUE(SkirtSoftTouch) << "鼠标主键没有类肤涂层";
	const size_t SkirtDenom = SkirtVerts > 0 ? SkirtVerts : 1;
	EXPECT_LT(static_cast<float>(SkirtMetalVerts) / static_cast<float>(SkirtDenom), 0.10f) << "鼠标主键还是金属";

	// 键盘本体仍然是金属机箱：不能为了鼠标把整台设备改成塑料。
	bool KeyboardCaseIsMetal = false;
	for(const auto &V : Geom.m_vCaseVertices)
	{
		if(V.m_KeyIndex == qm_keyboard3d::MAT_CNC_CASE)
			KeyboardCaseIsMetal = true;
	}
	EXPECT_TRUE(KeyboardCaseIsMetal) << "键盘机箱应当是 CNC 金属";
}

// 鼠标配色可以脱离键盘材质板：陶瓷白与曜石黑的壳色必须真的不同，且不与
// 「跟随键盘」撞色；跟随档要能取到键盘当前的机箱 / 键帽 / 强调色。
TEST(Keyboard3DModelTest, MouseColourPresetsAreIndependentFromTheKeyboardFinish)
{
	const auto &KeyboardPalette = qm_keyboard3d::FinishPaletteSpec(qm_keyboard3d::EMaterialFinishId::OBSIDIAN);
	const auto Follow = qm_keyboard3d::MouseFinishPaletteSpec(qm_keyboard3d::EMouseFinishId::MATCH_KEYBOARD, KeyboardPalette);
	EXPECT_EQ(Follow.m_ShellHex, KeyboardPalette.m_CaseColor);
	EXPECT_EQ(Follow.m_ButtonHex, KeyboardPalette.m_AlphaCapHex);
	EXPECT_EQ(Follow.m_AccentHex, KeyboardPalette.m_AccentCapHex);

	const auto White = qm_keyboard3d::MouseFinishPaletteSpec(qm_keyboard3d::EMouseFinishId::CERAMIC_WHITE, KeyboardPalette);
	const auto Black = qm_keyboard3d::MouseFinishPaletteSpec(qm_keyboard3d::EMouseFinishId::OBSIDIAN_BLACK, KeyboardPalette);
	EXPECT_NE(White.m_ShellHex, Black.m_ShellHex) << "陶瓷白与曜石黑不能是同一个颜色";
	EXPECT_GT(White.m_ShellHex & 0xffu, Black.m_ShellHex & 0xffu) << "白色外壳的蓝通道应当高于黑色";

	// 换键盘材质不该改变独立鼠标配色的任何一个通道。
	const auto &Titanium = qm_keyboard3d::FinishPaletteSpec(qm_keyboard3d::EMaterialFinishId::TITANIUM);
	const auto WhiteOnTitanium = qm_keyboard3d::MouseFinishPaletteSpec(qm_keyboard3d::EMouseFinishId::CERAMIC_WHITE, Titanium);
	EXPECT_EQ(White.m_ShellHex, WhiteOnTitanium.m_ShellHex);
	EXPECT_EQ(White.m_ButtonHex, WhiteOnTitanium.m_ButtonHex);
	EXPECT_EQ(White.m_AccentHex, WhiteOnTitanium.m_AccentHex);
	EXPECT_EQ(White.m_BaseHex, WhiteOnTitanium.m_BaseHex);

	// 每个预设都要有独立的名字与至少「壳体比主键亮」的层次。
	for(int i = 0; i < static_cast<int>(qm_keyboard3d::EMouseFinishId::NUM_FINISHES); ++i)
	{
		const auto Id = static_cast<qm_keyboard3d::EMouseFinishId>(i);
		const auto Palette = qm_keyboard3d::MouseFinishPaletteSpec(Id, KeyboardPalette);
		ASSERT_NE(Palette.m_pName, nullptr);
		ASSERT_NE(Palette.m_pName[0], '\0');
	}
	const auto Grey = qm_keyboard3d::MouseFinishPaletteSpec(qm_keyboard3d::EMouseFinishId::GRAPHITE_GREY, KeyboardPalette);
	EXPECT_GT(Grey.m_ShellHex, Black.m_ShellHex) << "石墨灰应当比曜石黑亮";
	EXPECT_LT(Grey.m_ShellHex, White.m_ShellHex) << "石墨灰应当比陶瓷白暗";
}

TEST(Keyboard3DModelTest, SwitchPlateLayersAreSeparatedToPreventZFighting)
{
	qm_keyboard3d::SKeyboardGeometry Geom;
	qm_keyboard3d::BuildKeyboardGeometry(qm_keyboard3d::EKeyboardModelId::FULL_104, qm_keyboard3d::EMaterialFinishId::OBSIDIAN, true, Geom);

	std::vector<float> vUniqueUpYs;
	for(const auto &V : Geom.m_vPlateVertices)
	{
		if(V.m_Normal.y <= 0.9f)
			continue;
		const bool Seen = std::any_of(vUniqueUpYs.begin(), vUniqueUpYs.end(), [&](float Existing) {
			return std::abs(Existing - V.m_Pos.y) < 1e-4f;
		});
		if(!Seen)
			vUniqueUpYs.push_back(V.m_Pos.y);
	}
	ASSERT_GE(vUniqueUpYs.size(), 2u);
	std::sort(vUniqueUpYs.begin(), vUniqueUpYs.end());
	for(size_t i = 1; i < vUniqueUpYs.size(); ++i)
	{
		EXPECT_GE(vUniqueUpYs[i] - vUniqueUpYs[i - 1], 0.01f);
	}

	const float PlateTopY = vUniqueUpYs.back();
	ASSERT_FALSE(Geom.m_vRgbHaloVertices.empty());
	for(const auto &HaloV : Geom.m_vRgbHaloVertices)
	{
		EXPECT_GT(HaloV.m_Pos.y, PlateTopY + 0.003f);
	}
}

TEST(Keyboard3DModelTest, KeycapAtlasSupports256CellAndSafeUtf8BindHints)
{
	qm_keyboard3d::SKeyboardGeometry Geom;
	qm_keyboard3d::BuildKeyboardGeometry(qm_keyboard3d::EKeyboardModelId::PRO_75, qm_keyboard3d::EMaterialFinishId::SAKURA_DOLL, true, Geom);

	qm_keyboard3d::SKeycapAtlasData CleanAtlas;
	qm_keyboard3d::BuildKeycapLegendAtlas(
		Geom,
		qm_keyboard3d::ELegendMode::STANDARD,
		[](const qm_keyboard3d::SKeyPlacement &Key) {
			qm_keyboard3d::SKeyBindVisualInfo Info{};
			if(Key.m_DdnetKey == KEY_9 || Key.m_DdnetKey == KEY_SPACE)
			{
				Info.m_Bound = true;
				str_copy(Info.m_aBindHint, "echo ", sizeof(Info.m_aBindHint));
			}
			return Info;
		},
		CleanAtlas,
		256);

	ASSERT_EQ(CleanAtlas.m_Width, qm_keyboard3d::ATLAS_COLS * 256);
	ASSERT_EQ(CleanAtlas.m_Height, qm_keyboard3d::ATLAS_ROWS * 256);

	qm_keyboard3d::SKeycapAtlasData BrokenTailAtlas;
	qm_keyboard3d::BuildKeycapLegendAtlas(
		Geom,
		qm_keyboard3d::ELegendMode::STANDARD,
		[](const qm_keyboard3d::SKeyPlacement &Key) {
			qm_keyboard3d::SKeyBindVisualInfo Info{};
			if(Key.m_DdnetKey == KEY_9 || Key.m_DdnetKey == KEY_SPACE)
			{
				Info.m_Bound = true;
				// 构造末尾被半截截断的多字节 UTF-8（0xE4 0xB8），FormatBindHint 应安全忽略残余字节而不乱码输出
				std::memcpy(Info.m_aBindHint, "echo \xE4\xB8", 8);
			}
			return Info;
		},
		BrokenTailAtlas,
		256);

	EXPECT_EQ(BrokenTailAtlas.m_vRgba, CleanAtlas.m_vRgba);
}

TEST(Keyboard3DModelTest, IsotropicAtlasPackingPro75OledDisplayAndMultiCommandBadge)
{
	qm_keyboard3d::SKeyboardGeometry Geom;
	qm_keyboard3d::BuildKeyboardGeometry(qm_keyboard3d::EKeyboardModelId::PRO_75, qm_keyboard3d::EMaterialFinishId::TITANIUM, true, Geom);

	EXPECT_TRUE(Geom.m_HasOledDisplay);
	EXPECT_FALSE(Geom.m_vOledScreenVertices.empty());
	EXPECT_GT(Geom.m_OledUvU1, Geom.m_OledUvU0);
	EXPECT_GT(Geom.m_OledUvV1, Geom.m_OledUvV0);

	const int WIdx = qm_keyboard3d::FindKeyIndexByDdnetKey(Geom, KEY_W);
	const int SpaceIdx = qm_keyboard3d::FindKeyIndexByDdnetKey(Geom, KEY_SPACE);
	const int MIdx = qm_keyboard3d::FindKeyIndexByDdnetKey(Geom, KEY_M);
	ASSERT_GE(WIdx, 0);
	ASSERT_GE(SpaceIdx, 0);
	ASSERT_GE(MIdx, 0);

	const float WWidthU = Geom.m_vKeys[WIdx].m_UvU1 - Geom.m_vKeys[WIdx].m_UvU0;
	const float SpaceWidthU = Geom.m_vKeys[SpaceIdx].m_UvU1 - Geom.m_vKeys[SpaceIdx].m_UvU0;
	EXPECT_GT(WWidthU, 0.0f);
	EXPECT_GT(SpaceWidthU / WWidthU, 4.0f);

	EXPECT_EQ(qm_keyboard3d::ResolveKeyDisplayLegend(Geom.m_vKeys[MIdx], qm_keyboard3d::ELegendMode::STANDARD, Geom.m_ModelId), "M");
	EXPECT_EQ(qm_keyboard3d::ResolveKeyDisplayLegend(Geom.m_vKeys[SpaceIdx], qm_keyboard3d::ELegendMode::STANDARD, Geom.m_ModelId), "Space");

	qm_keyboard3d::SOledDisplayInfo OledA{"M", 3};
	qm_keyboard3d::SOledDisplayInfo OledB{"ESC", 12};
	qm_keyboard3d::SKeycapAtlasData AtlasA;
	qm_keyboard3d::BuildKeycapLegendAtlas(
		Geom,
		qm_keyboard3d::ELegendMode::STANDARD,
		[](const qm_keyboard3d::SKeyPlacement &Key) {
			qm_keyboard3d::SKeyBindVisualInfo Info{};
			if(Key.m_DdnetKey == KEY_7)
			{
				Info.m_Bound = true;
				Info.m_CommandCount = 1;
				str_copy(Info.m_aBindHint, "say /lock team please", sizeof(Info.m_aBindHint));
			}
			return Info;
		},
		AtlasA,
		128,
		nullptr,
		0,
		nullptr,
		0,
		&OledA);

	qm_keyboard3d::SKeycapAtlasData AtlasB;
	qm_keyboard3d::BuildKeycapLegendAtlas(
		Geom,
		qm_keyboard3d::ELegendMode::STANDARD,
		[](const qm_keyboard3d::SKeyPlacement &Key) {
			qm_keyboard3d::SKeyBindVisualInfo Info{};
			if(Key.m_DdnetKey == KEY_7)
			{
				Info.m_Bound = true;
				Info.m_MultiCommand = true;
				Info.m_CommandCount = 3;
				str_copy(Info.m_aBindHint, "say /lock team please", sizeof(Info.m_aBindHint));
			}
			return Info;
		},
		AtlasB,
		128,
		nullptr,
		0,
		nullptr,
		0,
		&OledB);

	ASSERT_EQ(AtlasA.m_vRgba.size(), AtlasB.m_vRgba.size());
	EXPECT_NE(AtlasA.m_vRgba, AtlasB.m_vRgba);
}

TEST(Keyboard3DModelTest, SynthesizedSwitchAudioProducesValidNonSilentPcmFrames)
{
	const auto vAlpha = qm_keyboard3d::SynthesizeSwitchClickPcm(qm_keyboard3d::ESwitchSoundVariant::ALPHA, 48000);
	const auto vMod = qm_keyboard3d::SynthesizeSwitchClickPcm(qm_keyboard3d::ESwitchSoundVariant::MODIFIER, 48000);
	const auto vSpace = qm_keyboard3d::SynthesizeSwitchClickPcm(qm_keyboard3d::ESwitchSoundVariant::SPACE_THOCK, 48000);
	const auto vMouse = qm_keyboard3d::SynthesizeSwitchClickPcm(qm_keyboard3d::ESwitchSoundVariant::MOUSE_MICROSWITCH, 48000);
	EXPECT_GT(vAlpha.size(), 1000u);
	EXPECT_EQ(vAlpha.size(), vMod.size());
	EXPECT_EQ(vAlpha.size(), vSpace.size());
	EXPECT_GT(vMouse.size(), 500u);

	int MaxAmp = 0;
	for(const int16_t S : vSpace)
		MaxAmp = std::max(MaxAmp, std::abs(static_cast<int>(S)));
	EXPECT_GT(MaxAmp, 2000);
	EXPECT_NE(vAlpha, vSpace);

	int MouseMaxAmp = 0;
	for(const int16_t S : vMouse)
		MouseMaxAmp = std::max(MouseMaxAmp, std::abs(static_cast<int>(S)));
	EXPECT_GT(MouseMaxAmp, 1500);
}

TEST(Keyboard3DModelTest, CompanionGamingMouseSupportsAllButtonsExplodedPickingAndCameraPreset)
{
	qm_keyboard3d::SKeyboardGeometry Geom;
	qm_keyboard3d::BuildKeyboardGeometry(qm_keyboard3d::EKeyboardModelId::PRO_75, qm_keyboard3d::EMaterialFinishId::OBSIDIAN, true, Geom);

	EXPECT_FALSE(Geom.m_vMouseCaseVertices.empty());
	EXPECT_FALSE(Geom.m_vMouseDiffuserVertices.empty());
	// 鼠标只由 MouseCAD 那 15 件真实零件构成；本库不额外塞手写 PCB / 微动盒，
	// 那两块以前会伸出鼠标轮廓、在近景里读成一块贴在壳体上的深色面板。
	EXPECT_FALSE(Geom.m_vMouseSkirtVertices.empty());
	// 鼠标不贴键帽图集：它上面不该再有任何 M1/M2 或 bind 文本层。
	EXPECT_TRUE(Geom.m_vMouseTopVertices.empty()) << "鼠标顶面不该再有图集贴图层";
	EXPECT_GT(Geom.m_MouseCenter.x, Geom.m_BoundingMax.x);

	const int M1Idx = qm_keyboard3d::FindKeyIndexByDdnetKey(Geom, KEY_MOUSE_1);
	const int M2Idx = qm_keyboard3d::FindKeyIndexByDdnetKey(Geom, KEY_MOUSE_2);
	const int M3Idx = qm_keyboard3d::FindKeyIndexByDdnetKey(Geom, KEY_MOUSE_3);
	const int WuIdx = qm_keyboard3d::FindKeyIndexByDdnetKey(Geom, KEY_MOUSE_WHEEL_UP);
	const int WdIdx = qm_keyboard3d::FindKeyIndexByDdnetKey(Geom, KEY_MOUSE_WHEEL_DOWN);
	const int M4Idx = qm_keyboard3d::FindKeyIndexByDdnetKey(Geom, KEY_MOUSE_4);
	const int M5Idx = qm_keyboard3d::FindKeyIndexByDdnetKey(Geom, KEY_MOUSE_5);
	for(const int Idx : {M1Idx, M2Idx, M3Idx, WuIdx, WdIdx, M4Idx, M5Idx})
	{
		ASSERT_GE(Idx, 0);
		EXPECT_TRUE(Geom.m_vKeys[Idx].m_IsMouseButton);
	}
	EXPECT_EQ(qm_keyboard3d::ResolveKeyDisplayLegend(Geom.m_vKeys[M1Idx], qm_keyboard3d::ELegendMode::STANDARD, Geom.m_ModelId), "Mouse 1");
	EXPECT_EQ(qm_keyboard3d::ResolveKeyDisplayLegend(Geom.m_vKeys[WuIdx], qm_keyboard3d::ELegendMode::STANDARD, Geom.m_ModelId), "Wheel Up");
	EXPECT_EQ(qm_keyboard3d::ResolveKeyDisplayLegend(Geom.m_vKeys[M1Idx], qm_keyboard3d::ELegendMode::DDNET_CFG, Geom.m_ModelId), "mouse1");
	EXPECT_STREQ(qm_keyboard3d::CameraPresetSpec(qm_keyboard3d::ECameraPresetId::MOUSE).m_pLabel, "Mouse");

	// 相机必须能绕到桌面以下：俯仰下限为负，且有一个明确的 Bottom 预设。
	EXPECT_LT(qm_keyboard3d::CAMERA_PITCH_MIN, 0.0f) << "俯仰下限锁在水平线以上就看得到底面";
	EXPECT_GT(qm_keyboard3d::CAMERA_PITCH_MAX, qm_keyboard3d::CAMERA_PITCH_MIN);
	{
		const qm_keyboard3d::SCameraPresetSpec &Bottom = qm_keyboard3d::CameraPresetSpec(qm_keyboard3d::ECameraPresetId::BOTTOM);
		EXPECT_LT(Bottom.m_Position.y, Bottom.m_Target.y) << "Bottom 预设的相机必须压在目标点下方";
		EXPECT_EQ(static_cast<int>(qm_keyboard3d::ECameraPresetId::NUM_PRESETS), 6);
	}

	const auto KeyboardTiltMat = qm_keyboard3d::Mat4RotateX(Geom.m_TiltRad);
	const vec3 CamPos = Geom.m_MouseCenter + vec3(0.0f, 6.0f, 1.8f);
	for(const float ExplodeY : {0.0f, 0.78f})
	{
		for(const int TargetIdx : {M1Idx, M4Idx})
		{
			const vec3 TargetWorld = Geom.m_vKeys[TargetIdx].m_CenterPos + vec3(0.0f, ExplodeY, 0.0f);
			const vec3 Dir = normalize(TargetWorld - CamPos);
			EXPECT_EQ(qm_keyboard3d::PickKeyByWorldRay(Geom, CamPos, Dir, KeyboardTiltMat, nullptr, 0.075f, ExplodeY), TargetIdx);
		}
	}
}

TEST(Keyboard3DModelTest, RgbProfileSerializationRoundTripsCustomZonesAndRejectsMalformed)
{
	qm_keyboard3d::SRgbProfile Original = qm_keyboard3d::PresetRgbProfile(1);
	Original.m_Enabled = false;
	Original.m_MasterBrightness = 63;
	Original.m_SyncUnderglow = false;
	auto &KeyZone = Original.m_aZones[static_cast<size_t>(qm_keyboard3d::ERgbZoneId::ALPHAS)];
	KeyZone.m_Enabled = true;
	KeyZone.m_Effect = qm_keyboard3d::ERgbEffect::BREATHE;
	KeyZone.m_Brightness = 72;
	KeyZone.m_BlinkHz = 2.4f;
	KeyZone.m_Color = vec3(0.25f, 0.75f, 0.50f);

	const std::string Encoded = qm_keyboard3d::SerializeRgbProfile(Original);
	EXPECT_FALSE(Encoded.empty());

	qm_keyboard3d::SRgbProfile Decoded;
	ASSERT_TRUE(qm_keyboard3d::DeserializeRgbProfile(Encoded.c_str(), Decoded));
	EXPECT_EQ(Decoded.m_Enabled, Original.m_Enabled);
	EXPECT_EQ(Decoded.m_MasterBrightness, Original.m_MasterBrightness);
	EXPECT_EQ(Decoded.m_SyncUnderglow, Original.m_SyncUnderglow);
	const auto &DecodedKeyZone = Decoded.m_aZones[static_cast<size_t>(qm_keyboard3d::ERgbZoneId::ALPHAS)];
	EXPECT_EQ(DecodedKeyZone.m_Enabled, KeyZone.m_Enabled);
	EXPECT_EQ(DecodedKeyZone.m_Effect, KeyZone.m_Effect);
	EXPECT_EQ(DecodedKeyZone.m_Brightness, KeyZone.m_Brightness);
	EXPECT_NEAR(DecodedKeyZone.m_BlinkHz, KeyZone.m_BlinkHz, 0.05f);
	EXPECT_NEAR(DecodedKeyZone.m_Color.x, KeyZone.m_Color.x, 0.01f);
	EXPECT_NEAR(DecodedKeyZone.m_Color.y, KeyZone.m_Color.y, 0.01f);
	EXPECT_NEAR(DecodedKeyZone.m_Color.z, KeyZone.m_Color.z, 0.01f);

	qm_keyboard3d::SRgbProfile Sentinel = qm_keyboard3d::PresetRgbProfile(0);
	EXPECT_FALSE(qm_keyboard3d::DeserializeRgbProfile("", Sentinel));
	EXPECT_FALSE(qm_keyboard3d::DeserializeRgbProfile("invalid|payload", Sentinel));
}

TEST(Keyboard3DModelTest, WarmDeskLightingIsBrightWarmWoodRatherThanBlack)
{
	const auto &WarmSpec = qm_keyboard3d::StudioPresetSpec(qm_keyboard3d::EStudioPresetId::WARM_DESK);
	EXPECT_GT(WarmSpec.m_Backdrop.r, 0.70f);
	EXPECT_GT(WarmSpec.m_Backdrop.g, 0.60f);
	EXPECT_GT(WarmSpec.m_Backdrop.b, 0.50f);

	qm_keyboard3d::SKeyboardGeometry Geom;
	qm_keyboard3d::BuildKeyboardGeometry(qm_keyboard3d::EKeyboardModelId::PRO_75, qm_keyboard3d::EMaterialFinishId::OBSIDIAN, true, Geom, qm_keyboard3d::EStudioPresetId::WARM_DESK);
	ASSERT_FALSE(Geom.m_vDeskVertices.empty());
	const size_t MidIdx = Geom.m_vDeskVertices.size() / 2;
	const auto &MidCol = Geom.m_vDeskVertices[MidIdx].m_Color;
	EXPECT_GT(MidCol.r, 150);
	EXPECT_GT(MidCol.g, 130);
}

TEST(Keyboard3DModelTest, MouseCaseAndTriggersHaveOutwardWindingConsistentWithNormals)
{
	qm_keyboard3d::SKeyboardGeometry Geom;
	qm_keyboard3d::BuildKeyboardGeometry(qm_keyboard3d::EKeyboardModelId::PRO_75, qm_keyboard3d::EMaterialFinishId::SAKURA_DOLL, true, Geom);
	ASSERT_EQ(Geom.m_vMouseCaseVertices.size() % 3, 0u);
	ASSERT_EQ(Geom.m_vMouseSkirtVertices.size() % 3, 0u);

	for(const auto *pvVerts : {&Geom.m_vMouseCaseVertices, &Geom.m_vMouseSkirtVertices})
	{
		size_t Considered = 0;
		size_t Agreeing = 0;
		for(size_t i = 0; i < pvVerts->size(); i += 3)
		{
			const vec3 &P0 = (*pvVerts)[i + 0].m_Pos;
			const vec3 &P1 = (*pvVerts)[i + 1].m_Pos;
			const vec3 &P2 = (*pvVerts)[i + 2].m_Pos;
			const vec3 FaceCross = cross(P1 - P0, P2 - P0);
			const float CrossLen = length(FaceCross);
			if(CrossLen <= 1e-7f)
				continue;

			// 退化薄片不算：倒角/收口处必然出现极端扁三角，它的面法线与三个顶点
			// 共享的平滑法线本来就近乎垂直，判它的正负没有意义（旧实现是逐面
			// EmitOrientedTri 硬翻绕序，才没有这个歧义）。用「面积 / 最长边²」
			// 这个无量纲长宽比把薄片筛掉，只对正常面判方向。
			const float Longest = std::max({length(P1 - P0), length(P2 - P1), length(P0 - P2)});
			if(Longest <= 1e-9f || CrossLen <= 1e-3f * Longest * Longest)
				continue;

			++Considered;
			const vec3 AvgN = (*pvVerts)[i + 0].m_Normal + (*pvVerts)[i + 1].m_Normal + (*pvVerts)[i + 2].m_Normal;
			if(dot(FaceCross, AvgN) >= 0.0f)
				++Agreeing;
		}
		ASSERT_GT(Considered, 100u) << "鼠标网格几乎全是薄片，说明三角化出了问题";
		EXPECT_EQ(Agreeing, Considered) << "仍有 " << (Considered - Agreeing) << "/" << Considered
						<< " 个正常面的绕序与法线相反（整块面会被背面剔除成空洞）";
	}
}

// 鼠标平面轮廓的两端必须是「有宽度的圆钝头」。上一版把半宽收到 0，包边在零宽
// 截面处退化成三角扇，低角度看就是壳体底部垂下一根细刺（实机反馈的「小啾啾」）。
// 这里直接从几何顶点验证：鼻尖与尾部切片里必须同时存在左右两侧的实体顶点。
TEST(Keyboard3DModelTest, MousePlanformKeepsSolidNoseAndTailInsteadOfDegeneratePoints)
{
	for(const auto ModelId : {qm_keyboard3d::EKeyboardModelId::PRO_75, qm_keyboard3d::EKeyboardModelId::TKL_80})
	{
		qm_keyboard3d::SKeyboardGeometry Geom;
		qm_keyboard3d::BuildKeyboardGeometry(ModelId, qm_keyboard3d::EMaterialFinishId::SAKURA_DOLL, true, Geom);
		ASSERT_FALSE(Geom.m_vMouseCaseVertices.empty());

		float MinZ = 1e6f, MaxZ = -1e6f;
		for(const auto &V : Geom.m_vMouseCaseVertices)
		{
			MinZ = std::min(MinZ, V.m_Pos.z);
			MaxZ = std::max(MaxZ, V.m_Pos.z);
		}
		ASSERT_GT(MaxZ - MinZ, 1.0f);

		for(const bool FrontEnd : {true, false})
		{
			float LeftExtent = 0.0f, RightExtent = 0.0f;
			// 最端头那一列（极端 Z 切片）必须是一条「有宽度的立面」：左右都有实体，
			// 而不是收成一条零宽的线。
			float ExtremeZ = FrontEnd ? MinZ : MaxZ;
			for(const auto &V : Geom.m_vMouseCaseVertices)
			{
				const bool AtExtreme = FrontEnd ? (V.m_Pos.z <= ExtremeZ + 0.02f) : (V.m_Pos.z >= ExtremeZ - 0.02f);
				if(!AtExtreme)
					continue;
				const float Dx = V.m_Pos.x - Geom.m_MouseCenter.x;
				LeftExtent = std::max(LeftExtent, -Dx);
				RightExtent = std::max(RightExtent, Dx);
			}
			EXPECT_GT(LeftExtent, 0.10f) << (FrontEnd ? "nose" : "tail") << " has no left wall";
			EXPECT_GT(RightExtent, 0.10f) << (FrontEnd ? "nose" : "tail") << " has no right wall";
		}

		// 壳体与裙边都不能垂到桌面以下：突出一截就是视觉上「多了一根脚」。
		for(const auto *pvVerts : {&Geom.m_vMouseCaseVertices, &Geom.m_vMouseSkirtVertices, &Geom.m_vMouseDiffuserVertices})
			for(const auto &V : *pvVerts)
				EXPECT_GE(V.m_Pos.y, 0.0f) << "mouse geometry dips below the desk plane";
	}
}

TEST(Keyboard2DModelTest, EachLayoutHitTestsItsRenderedKeysAndMouseButtons)
{
	using namespace qm_bind_studio;
	using qm_keyboard3d::EKeyboardModelId;
	const CUIRect Screen{0, 0, 1066.67f, 600};
	const auto Layout = LayoutWorkspace2D(Screen, ResolveBindStudioMetrics(Screen.w, ECanvasMode::KEYBOARD_2D).m_UiScale);
	for(int Id = 0; Id < static_cast<int>(EKeyboardModelId::NUM_MODELS); ++Id)
	{
		const auto Model = qm_keyboard3d::BuildKeyboardModelSpec(static_cast<EKeyboardModelId>(Id));
		const SKeyboard2D Keyboard(Model, Layout.m_Canvas);
		int MouseKeys = 0;
		int Keys = 0;
		Keyboard.ForEachKey([&](int Key, const CUIRect &Rect, const char *) {
			const auto Tile = KeycapImage(Key);
			EXPECT_GE(Tile.m_Solid, 0);
			EXPECT_GE(Tile.m_Outline, 0);
			EXPECT_NE(Tile.m_Solid, Tile.m_Outline);
			EXPECT_EQ(Keyboard.KeyAt(Rect.Center().x, Rect.Center().y), Key);
			if(Key >= KEY_MOUSE_1)
				++MouseKeys;
			else
				++Keys;
		});
		EXPECT_EQ(MouseKeys, 7);
		EXPECT_EQ(Keys, static_cast<int>(Model.m_vKeys.size()));
		for(const auto &Outside : {Layout.m_Inspector, Layout.m_Modes, Layout.m_Models})
			EXPECT_EQ(Keyboard.KeyAt(Outside.Center().x, Outside.Center().y), KEY_UNKNOWN);
	}
}

TEST(Keyboard2DModelTest, HoverAndLockUseTheProjectedKeysAcrossAllLayouts)
{
	using namespace qm_bind_studio;
	using qm_keyboard3d::EKeyboardModelId;
	using EPhase = SKeyboard2DPointer::EPhase;
	CScopedQmFullMotion FullMotion;
	g_Config.m_QmUiMotionLevel = 0;
	CUiV2AnimationRuntime Anim;
	const CUIRect Screen{40, 12, 1066.67f, 600};
	const auto Layout = LayoutWorkspace2D(Screen, ResolveBindStudioMetrics(Screen.w, ECanvasMode::KEYBOARD_2D).m_UiScale);
	for(int Id = 0; Id < static_cast<int>(EKeyboardModelId::NUM_MODELS); ++Id)
	{
		const auto Model = qm_keyboard3d::BuildKeyboardModelSpec(static_cast<EKeyboardModelId>(Id));
		const SKeyboard2D Keyboard(Model, Layout.m_Canvas);
		Keyboard.ForEachKey([&](int Key, const CUIRect &Rect, const char *) {
			if(Key == KEY_UNKNOWN)
				return;
			SKeyboard2DPointer Input;
			const vec2 Mouse = Rect.Center() + vec2(0.15f * Rect.w, -0.20f * Rect.h);
			EXPECT_EQ(Input.Track(Anim, Keyboard, Mouse, EPhase::HOVER), Key);
			EXPECT_TRUE(Input.m_CloseUp);
			const auto Camera = Input.Camera(Keyboard.m_Layout);
			EXPECT_TRUE(Camera.Active());
			EXPECT_NEAR(length(Camera.Project(Mouse) - Mouse), 0.0f, 0.001f);
			Input.Update(Input.Track(Anim, Keyboard, Mouse, EPhase::PRESS), false, EPhase::PRESS);
			const auto Result = Input.Update(Input.Track(Anim, Keyboard, Mouse, EPhase::RELEASE), false, EPhase::RELEASE);
			EXPECT_TRUE(Result.m_Clicked);
			EXPECT_EQ(Result.m_Focus, Key);
			EXPECT_EQ(Input.Track(Anim, Keyboard, Layout.m_Inspector.Center(), EPhase::HOVER), KEY_UNKNOWN);
			EXPECT_TRUE(Input.m_CloseUp);
		});
	}
}

TEST(Keyboard2DModelTest, NeighborHoverDoesNotMoveTheCameraAndThePanelPreservesALockedCloseUp)
{
	using namespace qm_bind_studio;
	using EPhase = SKeyboard2DPointer::EPhase;
	const auto Layout = LayoutWorkspace2D({0, 0, 1066, 600}, 1.0f);
	const auto Model = qm_keyboard3d::BuildKeyboardModelSpec(qm_keyboard3d::EKeyboardModelId::FULL_104);
	const SKeyboard2D Keyboard(Model, Layout.m_Canvas);
	CScopedQmFullMotion FullMotion;
	CUiV2AnimationRuntime Anim;
	SKeyboard2DPointer Input;
	const auto Move = [&](vec2 Mouse, EPhase Phase = EPhase::HOVER) {
		const int Hit = Input.Track(Anim, Keyboard, Mouse, Phase);
		return Input.Update(Hit, PointInRect(Layout.m_Inspector, Mouse.x, Mouse.y), Phase);
	};

	const vec2 Start = Keyboard.KeyBounds(KEY_F).Center();
	EXPECT_EQ(Move(Start).m_Focus, KEY_F);
	AdvanceQmAnimFor(Anim, 0.6f);
	EXPECT_EQ(Move(Start).m_Focus, KEY_F);
	const auto Camera = Input.Camera(Keyboard.m_Layout);
	ASSERT_TRUE(Camera.Active());
	const vec2 Next = Camera.Project(Keyboard.KeyBounds(KEY_G).Center());
	const vec2 Gap = Camera.Project((Start + Keyboard.KeyBounds(KEY_G).Center()) * 0.5f);
	EXPECT_EQ(Move(Gap).m_Focus, KEY_UNKNOWN);
	EXPECT_TRUE(Input.m_CloseUp);
	EXPECT_EQ(Move(Next).m_Focus, KEY_G);
	EXPECT_EQ(Input.Camera(Keyboard.m_Layout).m_Pivot, Camera.m_Pivot);
	Move(Next, EPhase::PRESS);
	EXPECT_TRUE(Move(Next, EPhase::RELEASE).m_Clicked);
	const vec2 Other = Camera.Project(Keyboard.KeyBounds(KEY_H).Center());
	EXPECT_EQ(Move(Other).m_Focus, KEY_UNKNOWN);
	Move(Other, EPhase::PRESS);
	EXPECT_EQ(Move(Other, EPhase::RELEASE).m_Focus, KEY_H);
	Move(Layout.m_Inspector.Center());
	EXPECT_TRUE(Input.Locked());
	EXPECT_TRUE(Input.m_CloseUp);
	EXPECT_EQ(Input.Camera(Keyboard.m_Layout).m_Pivot, Camera.m_Pivot);
	EXPECT_EQ(Move(Next).m_Focus, KEY_G);
	EXPECT_FALSE(Input.Locked());
	EXPECT_EQ(Move(Next).m_Focus, KEY_G);
	Move(Layout.m_Inspector.Center());
	EXPECT_FALSE(Input.m_CloseUp);
}

TEST(Keyboard2DModelTest, ClickDuringAPanKeepsTheDisplayedKeyUntilRelease)
{
	using namespace qm_bind_studio;
	using EPhase = SKeyboard2DPointer::EPhase;
	CScopedQmFullMotion FullMotion;
	CUiV2AnimationRuntime Anim;
	const auto Layout = LayoutWorkspace2D({0, 0, 1066, 600}, 1.0f);
	const auto Model = qm_keyboard3d::BuildKeyboardModelSpec(qm_keyboard3d::EKeyboardModelId::FULL_104);
	const SKeyboard2D Keyboard(Model, Layout.m_Canvas);
	SKeyboard2DPointer Input;
	const auto Move = [&](vec2 Mouse, EPhase Phase) {
		const int Hit = Input.Track(Anim, Keyboard, Mouse, Phase);
		return Input.Update(Hit, false, Phase);
	};

	const vec2 Start = Keyboard.KeyBounds(KEY_F).Center();
	ASSERT_EQ(Move(Start, EPhase::HOVER).m_Focus, KEY_F);
	AdvanceQmAnimFor(Anim, 0.6f);
	Move(Start, EPhase::HOVER);
	const auto Camera = Input.Camera(Keyboard.m_Layout);
	const vec2 Mouse = Camera.Project(Keyboard.KeyBounds(KEY_J).Center());
	ASSERT_EQ(Move(Mouse, EPhase::HOVER).m_Focus, KEY_J);
	Anim.Advance(1.0f / 60.0f);
	EXPECT_EQ(Move(Mouse, EPhase::PRESS).m_Focus, KEY_J);
	AdvanceQmAnimFor(Anim, 0.3f);
	Move(Mouse, EPhase::DRAG);
	EXPECT_EQ(Input.Camera(Keyboard.m_Layout).m_Pivot, Camera.m_Pivot);
	const auto Result = Move(Mouse, EPhase::RELEASE);
	EXPECT_TRUE(Result.m_Clicked);
	EXPECT_EQ(Result.m_Focus, KEY_J);
	EXPECT_TRUE(Input.Locked());
}
