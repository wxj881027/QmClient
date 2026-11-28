#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_KEYBOARD3D_MODEL_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_KEYBOARD3D_MODEL_H

#include "lighting.h"
#include "math3d.h"

#include <base/color.h>
#include <base/vmath.h>

#include <engine/graphics.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace qm_keyboard3d
{
	enum class EKeyboardModelId
	{
		PRO_75 = 0,
		NUMPAD_21,
		FULL_104,
		COMPACT_60,
		TKL_80,
		KEYPAD_LEFT,
		NUM_MODELS,
	};

	// 鼠标模具：与 MouseCAD 内置的六个预设一一对应。参数表在
	// qm_mouse_shape::PresetParams，这里只做枚举与配置项的对应。
	enum class EMouseMoldId
	{
		RAPOO_MAX = 0,
		GPW,
		VIPER,
		XM2,
		EC,
		DEATHADDER,
		NUM_MOLDS,
	};

	enum class EMaterialFinishId
	{
		OBSIDIAN = 0,
		TITANIUM,
		RETRO,
		TACTICAL,
		SAKURA_DOLL,
		SWEET_MACARON,
		LILAC_DREAM,
		PASTEL_RAINBOW,
		NUM_FINISHES,
	};

	enum class EKeyCategory
	{
		ALPHA = 0,
		MODIFIER,
		ACCENT,
		FUNCTION,
		NAV,
	};

	enum class ELegendMode
	{
		STANDARD = 0,
		DDNET_CFG,
		COMPACT,
		NUM_MODES,
	};

	struct SKeyDef
	{
		std::string m_Code;
		std::string m_Label;
		std::string m_SubLabel;
		int m_DdnetKey = 0;
		float m_X = 0.0f;
		float m_Y = 0.0f;
		float m_W = 1.0f;
		float m_H = 1.0f;
		int m_RowProfile = 1;
		EKeyCategory m_Category = EKeyCategory::ALPHA;
		bool m_HomingBar = false;
	};

	struct SKeyboardModelSpec
	{
		EKeyboardModelId m_Id = EKeyboardModelId::PRO_75;
		const char *m_pLabel = "";
		const char *m_pShortLabel = "";
		float m_TiltDegrees = 6.5f;
		float m_CasePaddingX = 0.48f;
		float m_CasePaddingY = 0.45f;
		bool m_HasRotaryKnob = false;
		vec2 m_KnobPos = vec2(0.0f, 0.0f);
		bool m_HasOledBar = false;
		vec3 m_OledPosWidth = vec3(0.0f, 0.0f, 0.85f);
		bool m_HasBrassWeight = true;
		bool m_HasWristRest = false;
		std::vector<SKeyDef> m_vKeys;
	};

	struct SFinishPalette
	{
		EMaterialFinishId m_Id = EMaterialFinishId::OBSIDIAN;
		const char *m_pName = "";
		bool m_RainbowPastel = false;
		uint32_t m_SwatchHex = 0x1a1e26;
		uint32_t m_CaseColor = 0x1a1e26;
		uint32_t m_PlateColor = 0xb99345;
		uint32_t m_AlphaCapHex = 0x252a34;
		uint32_t m_AlphaLegendHex = 0xdfe4ec;
		uint32_t m_ModCapHex = 0x1b1f28;
		uint32_t m_ModLegendHex = 0xa6b1c2;
		uint32_t m_AccentCapHex = 0xc2741a;
		uint32_t m_AccentLegendHex = 0xfff6eb;
		uint32_t m_BoundBarHex = 0xe59524;
		uint32_t m_SwitchStemColor = 0xd95632;
		uint32_t m_PcbColor = 0x13201a;
		uint32_t m_BrassColor = 0xc9a04c;
		uint32_t m_UnderglowHex = 0xffa63b;
	};

	struct SKeyPlacement
	{
		int m_KeyIndex = 0;
		int m_DdnetKey = 0;
		SKeyDef m_Def;
		vec3 m_CenterPos = vec3(0.0f, 0.0f, 0.0f);
		vec3 m_BoundsMin = vec3(0.0f, 0.0f, 0.0f);
		vec3 m_BoundsMax = vec3(0.0f, 0.0f, 0.0f);
		float m_NormX = 0.0f;
		ERgbZoneId m_RgbZone = ERgbZoneId::ALPHAS;
		bool m_IsMouseButton = false;
		float m_TopWidth = 0.45f;
		float m_TopDepth = 0.45f;
		float m_UvU0 = 0.0f;
		float m_UvV0 = 0.0f;
		float m_UvU1 = 1.0f;
		float m_UvV1 = 1.0f;
	};

	// 鼠标配色：与键盘材质板分开。鼠标是「手在摸」的东西，配色不该跟着键盘走；
	// 默认跟随键盘（旧行为），另给陶瓷白与曜石黑两套独立配色。
	enum class EMouseFinishId
	{
		MATCH_KEYBOARD = 0,
		CERAMIC_WHITE,
		OBSIDIAN_BLACK,
		GRAPHITE_GREY,
		NUM_FINISHES,
	};

	struct SMouseFinishPalette
	{
		EMouseFinishId m_Id = EMouseFinishId::MATCH_KEYBOARD;
		const char *m_pName = "";
		// 壳体（上盖 + 掌根穹顶）、主键、侧键与底部装饰、底壳
		uint32_t m_ShellHex = 0x000000;
		uint32_t m_ButtonHex = 0x000000;
		uint32_t m_AccentHex = 0x000000;
		uint32_t m_BaseHex = 0x000000;
	};

	struct SKeyboardGeometry
	{
		EKeyboardModelId m_ModelId = EKeyboardModelId::PRO_75;
		EMaterialFinishId m_FinishId = EMaterialFinishId::OBSIDIAN;
		EStudioPresetId m_LightingPreset = EStudioPresetId::STUDIO;
		EMouseMoldId m_MouseMold = EMouseMoldId::RAPOO_MAX;
		EMouseFinishId m_MouseFinish = EMouseFinishId::MATCH_KEYBOARD;
		float m_TiltRad = 0.0f;
		float m_AssemblyOffsetY = 0.0f;
		float m_DistScale = 1.0f;
		vec3 m_BoundingMin = vec3(0.0f, 0.0f, 0.0f);
		vec3 m_BoundingMax = vec3(0.0f, 0.0f, 0.0f);
		std::vector<GL_SVertex3D> m_vDeskVertices;
		std::vector<GL_SVertex3D> m_vCaseVertices;
		std::vector<GL_SVertex3D> m_vPcbVertices;
		std::vector<GL_SVertex3D> m_vPlateVertices;
		std::vector<GL_SVertex3D> m_vSwitchVertices;
		std::vector<GL_SVertex3D> m_vDiffuserVertices;
		std::vector<GL_SVertex3D> m_vKeySkirtVertices;
		std::vector<GL_SVertex3D> m_vKeyTopVertices;
		std::vector<GL_SVertex3D> m_vRgbHaloVertices;
		std::vector<GL_SVertex3D> m_vOledScreenVertices;
		bool m_HasOledDisplay = false;
		float m_OledUvU0 = 0.0f;
		float m_OledUvV0 = 0.0f;
		float m_OledUvU1 = 0.0f;
		float m_OledUvV1 = 0.0f;
		vec3 m_MouseCenter = vec3(0.0f, 0.0f, 0.0f);
		std::vector<GL_SVertex3D> m_vMouseCaseVertices;
		std::vector<GL_SVertex3D> m_vMouseDiffuserVertices;
		std::vector<GL_SVertex3D> m_vMousePcbVertices;
		std::vector<GL_SVertex3D> m_vMouseSwitchVertices;
		std::vector<GL_SVertex3D> m_vMouseSkirtVertices;
		std::vector<GL_SVertex3D> m_vMouseTopVertices;
		std::vector<SKeyPlacement> m_vKeys;
	};

	inline constexpr float KEY_UNIT = 0.56f;
	inline constexpr float KEY_GAP = 0.042f;
	inline constexpr float CASE_HEIGHT = 0.46f;
	inline constexpr int ATLAS_COLS = 16;
	inline constexpr int ATLAS_ROWS = 8;

	// 负数 m_KeyIndex 用于在着色器内区分 PBR 材质响应（保持顶点格式零改动）。
	inline constexpr float MAT_CNC_CASE = -1.0f;
	inline constexpr float MAT_BRASS = -2.0f;
	inline constexpr float MAT_MATTE_RUBBER = -3.0f;
	inline constexpr float MAT_DIFFUSER = -4.0f;
	inline constexpr float MAT_PLATE = -5.0f;
	inline constexpr float MAT_DESK_MAT = -6.0f;
	// 类肤涂层：低金属度 + 中等粗糙 + 较强细颗粒，手指按上去那种微涩的哑光。
	inline constexpr float MAT_SOFT_TOUCH = -7.0f;
	// 哑光注塑：比类肤更硬更平，用于侧键、底壳、脚贴框等不带涂层的外壳件。
	inline constexpr float MAT_SATIN_PLASTIC = -8.0f;

	SKeyboardModelSpec BuildKeyboardModelSpec(EKeyboardModelId Id);
	const SFinishPalette &FinishPaletteSpec(EMaterialFinishId Id);
	// 鼠标配色：MATCH_KEYBOARD 这一档在求值时读键盘调色板，其余几档自带完整色表。
	// 按值返回：跟随键盘那档需要现算四支颜色，不能返回静态表的引用。
	const SMouseFinishPalette MouseFinishPaletteSpec(EMouseFinishId Id, const SFinishPalette &KeyboardPalette);
	const char *LegendModeLabel(ELegendMode Mode);
	const char *LegendModeTooltip(ELegendMode Mode);
	ColorRGBA ColorFromHexRgb(uint32_t Hex, float Alpha = 1.0f);
	ColorRGBA SamplePastelRainbowColor(float T);
	void ResolveKeycapPaletteColors(const SKeyDef &Key, const SFinishPalette &Palette, float LayoutNormX, ColorRGBA &OutCapColor, ColorRGBA &OutLegendColor);

	// 构建完整的 3D 机械键盘组件网格（底座、PCB、定位板、轴体、CNC旋钮、水密注塑键帽与 RGB 发光垫）。
	void BuildKeyboardGeometry(EKeyboardModelId ModelId, EMaterialFinishId FinishId, bool BacklightEnabled, SKeyboardGeometry &OutGeometry, EStudioPresetId LightingPreset = EStudioPresetId::STUDIO, EMouseMoldId MouseMold = EMouseMoldId::RAPOO_MAX, EMouseFinishId MouseFinish = EMouseFinishId::MATCH_KEYBOARD);

	// 对倾斜后的键盘与平置桌面鼠标分别执行射线-AABB 拾取，返回命中的最近交互索引，未命中返回 -1。
	int PickKeyByWorldRay(const SKeyboardGeometry &Geometry, const vec3 &WorldRayOrigin, const vec3 &WorldRayDir, const TMat4 &AssemblyTransform, const float *pKeyPress = nullptr, float PressScale = 0.075f, float MouseShellExplodeY = 0.0f);
	int FindKeyIndexByDdnetKey(const SKeyboardGeometry &Geometry, int DdnetKey);
} // namespace qm_keyboard3d

#endif
