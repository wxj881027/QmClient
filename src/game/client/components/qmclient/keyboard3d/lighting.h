#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_KEYBOARD3D_LIGHTING_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_KEYBOARD3D_LIGHTING_H

#include <base/color.h>
#include <base/vmath.h>

#include <array>
#include <cstdint>
#include <string>

namespace qm_keyboard3d
{
	enum class EStudioPresetId
	{
		STUDIO = 0,
		DRAMATIC,
		WARM_DESK,
		SOFT_DAY,
		NUM_PRESETS,
	};

	enum class ECameraPresetId
	{
		ISOMETRIC = 0,
		TOP,
		FRONT,
		SIDE,
		MOUSE,
		NUM_PRESETS,
	};

	enum class ERgbZoneId
	{
		WASD = 0,
		ALPHAS,
		MODIFIERS,
		FUNCTION_ROW,
		NAVIGATION,
		NUMPAD,
		NUM_ZONES,
	};

	enum class ERgbEffect
	{
		STATIC = 0,
		BREATHE,
		BLINK,
		WAVE,
		NUM_EFFECTS,
	};

	struct SStudioPresetSpec
	{
		EStudioPresetId m_Id = EStudioPresetId::STUDIO;
		const char *m_pLabel = "";
		ColorRGBA m_Backdrop;
		vec3 m_LightDir;
		vec3 m_LightColor;
		vec3 m_SkyColor;
		vec3 m_GroundColor;
		float m_Exposure = 1.0f;
	};

	struct SCameraPresetSpec
	{
		ECameraPresetId m_Id = ECameraPresetId::ISOMETRIC;
		const char *m_pLabel = "";
		vec3 m_Position;
		vec3 m_Target;
	};

	struct SRgbZoneConfig
	{
		bool m_Enabled = true;
		vec3 m_Color = vec3(1.0f, 1.0f, 1.0f);
		ERgbEffect m_Effect = ERgbEffect::STATIC;
		float m_BlinkHz = 0.0f;
		int m_Brightness = 85;
	};

	struct SRgbProfile
	{
		bool m_Enabled = true;
		int m_MasterBrightness = 88;
		bool m_SyncUnderglow = true;
		std::array<SRgbZoneConfig, static_cast<size_t>(ERgbZoneId::NUM_ZONES)> m_aZones;
	};

	const SStudioPresetSpec &StudioPresetSpec(EStudioPresetId Id);
	const SCameraPresetSpec &CameraPresetSpec(ECameraPresetId Id);
	const char *RgbZoneLabel(ERgbZoneId Zone);
	const char *RgbEffectLabel(ERgbEffect Effect);

	SRgbProfile DefaultRgbProfile();
	SRgbProfile PresetRgbProfile(int PresetIndex);
	const char *RgbPresetLabel(int PresetIndex);
	constexpr int NUM_RGB_PRESETS = 4;
	constexpr size_t NUM_RGB_ZONE_SWATCHES = 6;
	vec3 RgbZoneSwatchColor(size_t Index);

	ERgbZoneId ClassifyKeyRgbZone(int DdnetKey, const char *pCode);
	vec3 EvaluateZoneRgb(const SRgbZoneConfig &Zone, int MasterBrightness, float TimeSec, float NormX);
	bool HasAnimatedRgbEffect(const SRgbProfile &Profile);
	std::string SerializeRgbProfile(const SRgbProfile &Profile);
	bool DeserializeRgbProfile(const char *pText, SRgbProfile &OutProfile);
} // namespace qm_keyboard3d

#endif
