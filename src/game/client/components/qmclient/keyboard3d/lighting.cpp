#include "lighting.h"

#include <engine/keys.h>
#include <engine/shared/localization.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace qm_keyboard3d
{
	namespace
	{
		ColorRGBA HexColor(uint32_t Rgb, float Alpha = 1.0f)
		{
			return ColorRGBA(
				static_cast<float>((Rgb >> 16) & 0xff) / 255.0f,
				static_cast<float>((Rgb >> 8) & 0xff) / 255.0f,
				static_cast<float>(Rgb & 0xff) / 255.0f,
				Alpha);
		}

		vec3 HexVec3(uint32_t Rgb, float Intensity = 1.0f)
		{
			return vec3(
				(static_cast<float>((Rgb >> 16) & 0xff) / 255.0f) * Intensity,
				(static_cast<float>((Rgb >> 8) & 0xff) / 255.0f) * Intensity,
				(static_cast<float>(Rgb & 0xff) / 255.0f) * Intensity);
		}

		vec3 HslToRgb01(float H, float S, float L)
		{
			float Hue = std::fmod(H, 1.0f);
			if(Hue < 0.0f)
				Hue += 1.0f;
			const float C = (1.0f - std::abs(2.0f * L - 1.0f)) * S;
			const float X = C * (1.0f - std::abs(std::fmod(Hue * 6.0f, 2.0f) - 1.0f));
			const float M = L - C * 0.5f;
			float R = 0.0f, G = 0.0f, B = 0.0f;
			if(Hue < 1.0f / 6.0f)
			{
				R = C;
				G = X;
			}
			else if(Hue < 2.0f / 6.0f)
			{
				R = X;
				G = C;
			}
			else if(Hue < 3.0f / 6.0f)
			{
				G = C;
				B = X;
			}
			else if(Hue < 4.0f / 6.0f)
			{
				G = X;
				B = C;
			}
			else if(Hue < 5.0f / 6.0f)
			{
				R = X;
				B = C;
			}
			else
			{
				R = C;
				B = X;
			}
			return vec3(R + M, G + M, B + M);
		}
	} // namespace

	const SStudioPresetSpec &StudioPresetSpec(EStudioPresetId Id)
	{
		static const std::array<SStudioPresetSpec, static_cast<size_t>(EStudioPresetId::NUM_PRESETS)> s_aPresets = {{
			{
				EStudioPresetId::STUDIO,
				Localizable("Studio"),
				HexColor(0x0e1117),
				normalize(vec3(6.5f, 11.5f, 6.0f)),
				HexVec3(0xfff4e6, 1.25f),
				HexVec3(0xd0e2ff, 0.85f),
				HexVec3(0x181c24, 0.65f),
				1.02f,
			},
			{
				EStudioPresetId::DRAMATIC,
				Localizable("Dramatic"),
				HexColor(0x080a0e),
				normalize(vec3(8.0f, 9.0f, 4.5f)),
				HexVec3(0xfff0dd, 1.38f),
				HexVec3(0x7da4d9, 0.55f),
				HexVec3(0x0d1016, 0.50f),
				0.96f,
			},
			{
				EStudioPresetId::WARM_DESK,
				Localizable("Warm Desk"),
				HexColor(0xdcc6ac),
				normalize(vec3(-5.5f, 10.5f, 6.5f)),
				HexVec3(0xffdfb8, 1.15f),
				HexVec3(0xfff1dc, 1.05f),
				HexVec3(0xc29e7a, 0.85f),
				0.98f,
			},
			{
				EStudioPresetId::SOFT_DAY,
				Localizable("Soft Day"),
				HexColor(0xebe6eb),
				normalize(vec3(5.8f, 12.0f, 6.8f)),
				HexVec3(0xfff8f5, 1.05f),
				HexVec3(0xffffff, 1.15f),
				HexVec3(0xd8ccd6, 0.90f),
				0.96f,
			},
		}};
		const size_t Index = std::min(static_cast<size_t>(Id), s_aPresets.size() - 1);
		return s_aPresets[Index];
	}

	const SCameraPresetSpec &CameraPresetSpec(ECameraPresetId Id)
	{
		static const std::array<SCameraPresetSpec, static_cast<size_t>(ECameraPresetId::NUM_PRESETS)> s_aPresets = {{
			{ECameraPresetId::ISOMETRIC, Localizable("Isometric"), vec3(4.9f, 7.6f, 9.5f), vec3(0.45f, 0.05f, 0.65f)},
			{ECameraPresetId::TOP, Localizable("Top"), vec3(0.0f, 12.6f, 1.8f), vec3(0.45f, 0.0f, 0.60f)},
			{ECameraPresetId::FRONT, Localizable("Front"), vec3(0.0f, 2.9f, 10.8f), vec3(0.45f, 0.22f, 0.45f)},
			{ECameraPresetId::SIDE, Localizable("Side"), vec3(11.2f, 3.6f, 3.4f), vec3(0.45f, 0.20f, 0.35f)},
			{ECameraPresetId::MOUSE, Localizable("Mouse"), vec3(2.2f, 3.5f, 4.3f), vec3(0.0f, 0.22f, 0.15f)},
			// 仰视：相机压在桌面下方朝上看，鼠标与键盘的底面（脚贴、传感器、
			// 底壳、Type-C）正好铺满画面。
			{ECameraPresetId::BOTTOM, Localizable("Bottom"), vec3(0.45f, -7.4f, 6.4f), vec3(0.45f, 0.30f, 0.35f)},
		}};
		const size_t Index = std::min(static_cast<size_t>(Id), s_aPresets.size() - 1);
		return s_aPresets[Index];
	}

	const char *RgbZoneLabel(ERgbZoneId Zone)
	{
		switch(Zone)
		{
		case ERgbZoneId::WASD: return Localizable("WASD");
		case ERgbZoneId::ALPHAS: return Localizable("Alphas");
		case ERgbZoneId::MODIFIERS: return Localizable("Modifiers");
		case ERgbZoneId::FUNCTION_ROW: return Localizable("Function row");
		case ERgbZoneId::NAVIGATION: return Localizable("Navigation");
		case ERgbZoneId::NUMPAD: return Localizable("Numpad");
		default: return "";
		}
	}

	const char *RgbEffectLabel(ERgbEffect Effect)
	{
		switch(Effect)
		{
		case ERgbEffect::STATIC: return Localizable("Static");
		case ERgbEffect::BREATHE: return Localizable("Breathe");
		case ERgbEffect::BLINK: return Localizable("Blink");
		case ERgbEffect::WAVE: return Localizable("Wave");
		default: return "";
		}
	}

	SRgbProfile DefaultRgbProfile()
	{
		SRgbProfile Profile;
		Profile.m_Enabled = true;
		Profile.m_MasterBrightness = 88;
		Profile.m_SyncUnderglow = true;
		Profile.m_aZones[static_cast<size_t>(ERgbZoneId::WASD)] = {true, HexVec3(0xff6a2b), ERgbEffect::BREATHE, 1.0f, 100};
		Profile.m_aZones[static_cast<size_t>(ERgbZoneId::ALPHAS)] = {true, HexVec3(0x38bdf8), ERgbEffect::STATIC, 0.0f, 78};
		Profile.m_aZones[static_cast<size_t>(ERgbZoneId::MODIFIERS)] = {true, HexVec3(0xa855f7), ERgbEffect::BREATHE, 0.6f, 84};
		Profile.m_aZones[static_cast<size_t>(ERgbZoneId::FUNCTION_ROW)] = {true, HexVec3(0xf43f5e), ERgbEffect::BLINK, 1.8f, 85};
		Profile.m_aZones[static_cast<size_t>(ERgbZoneId::NAVIGATION)] = {true, HexVec3(0x22c55e), ERgbEffect::STATIC, 0.0f, 85};
		Profile.m_aZones[static_cast<size_t>(ERgbZoneId::NUMPAD)] = {true, HexVec3(0xf59e0b), ERgbEffect::BREATHE, 0.8f, 85};
		return Profile;
	}

	SRgbProfile PresetRgbProfile(int PresetIndex)
	{
		SRgbProfile Profile = DefaultRgbProfile();
		if(PresetIndex == 1)
		{
			// Aurora Rainbow Wave
			for(auto &Zone : Profile.m_aZones)
			{
				Zone.m_Effect = ERgbEffect::WAVE;
				Zone.m_BlinkHz = 0.85f;
				Zone.m_Brightness = 95;
			}
			Profile.m_aZones[static_cast<size_t>(ERgbZoneId::WASD)].m_Color = HexVec3(0x22d3ee);
		}
		else if(PresetIndex == 2)
		{
			// Sakura Soft Breathe
			Profile.m_MasterBrightness = 82;
			Profile.m_aZones[static_cast<size_t>(ERgbZoneId::WASD)] = {true, HexVec3(0xff5e9c), ERgbEffect::BREATHE, 0.9f, 100};
			Profile.m_aZones[static_cast<size_t>(ERgbZoneId::ALPHAS)] = {true, HexVec3(0xf9a8d4), ERgbEffect::STATIC, 0.0f, 76};
			Profile.m_aZones[static_cast<size_t>(ERgbZoneId::MODIFIERS)] = {true, HexVec3(0xc084fc), ERgbEffect::BREATHE, 0.5f, 84};
			Profile.m_aZones[static_cast<size_t>(ERgbZoneId::FUNCTION_ROW)] = {true, HexVec3(0xfda4af), ERgbEffect::STATIC, 0.0f, 78};
			Profile.m_aZones[static_cast<size_t>(ERgbZoneId::NAVIGATION)] = {true, HexVec3(0xf472b6), ERgbEffect::BREATHE, 0.7f, 85};
			Profile.m_aZones[static_cast<size_t>(ERgbZoneId::NUMPAD)] = {true, HexVec3(0xe879f9), ERgbEffect::STATIC, 0.0f, 80};
		}
		else if(PresetIndex == 3)
		{
			// Tactical Amber Alert
			Profile.m_MasterBrightness = 90;
			Profile.m_aZones[static_cast<size_t>(ERgbZoneId::WASD)] = {true, HexVec3(0xf97316), ERgbEffect::STATIC, 0.0f, 100};
			Profile.m_aZones[static_cast<size_t>(ERgbZoneId::ALPHAS)] = {true, HexVec3(0x06b6d4), ERgbEffect::STATIC, 0.0f, 68};
			Profile.m_aZones[static_cast<size_t>(ERgbZoneId::MODIFIERS)] = {true, HexVec3(0xf59e0b), ERgbEffect::BLINK, 1.5f, 88};
			Profile.m_aZones[static_cast<size_t>(ERgbZoneId::FUNCTION_ROW)] = {true, HexVec3(0xef4444), ERgbEffect::BLINK, 3.0f, 95};
			Profile.m_aZones[static_cast<size_t>(ERgbZoneId::NAVIGATION)] = {true, HexVec3(0xf97316), ERgbEffect::BREATHE, 1.2f, 85};
			Profile.m_aZones[static_cast<size_t>(ERgbZoneId::NUMPAD)] = {true, HexVec3(0xf59e0b), ERgbEffect::BREATHE, 1.0f, 85};
		}
		return Profile;
	}

	vec3 RgbZoneSwatchColor(size_t Index)
	{
		static constexpr std::array<uint32_t, NUM_RGB_ZONE_SWATCHES> s_aHexes = {
			0xff6a2b, 0x38bdf8, 0xa855f7, 0xf43f5e, 0x22c55e, 0xf59e0b};
		return HexVec3(s_aHexes[Index % s_aHexes.size()]);
	}

	const char *RgbPresetLabel(int PresetIndex)
	{
		switch(PresetIndex)
		{
		case 0: return Localizable("Cyber");
		case 1: return Localizable("Rainbow Wave");
		case 2: return Localizable("Sakura");
		case 3: return Localizable("Tactical");
		default: return Localizable("Custom");
		}
	}

	ERgbZoneId ClassifyKeyRgbZone(int DdnetKey, const char *pCode)
	{
		if(DdnetKey == KEY_W || DdnetKey == KEY_A || DdnetKey == KEY_S || DdnetKey == KEY_D)
			return ERgbZoneId::WASD;
		if((DdnetKey >= KEY_NUMLOCKCLEAR && DdnetKey <= KEY_KP_PERIOD) || (pCode != nullptr && std::strncmp(pCode, "Numpad", 6) == 0))
			return ERgbZoneId::NUMPAD;
		if(DdnetKey == KEY_ESCAPE || (DdnetKey >= KEY_F1 && DdnetKey <= KEY_PAUSE))
			return ERgbZoneId::FUNCTION_ROW;
		if((DdnetKey >= KEY_INSERT && DdnetKey <= KEY_UP))
			return ERgbZoneId::NAVIGATION;
		if(DdnetKey == KEY_TAB || DdnetKey == KEY_CAPSLOCK || DdnetKey == KEY_RETURN || DdnetKey == KEY_BACKSPACE ||
			(DdnetKey >= KEY_LCTRL && DdnetKey <= KEY_RGUI) || (pCode != nullptr && (std::strcmp(pCode, "Fn") == 0 || std::strcmp(pCode, "ContextMenu") == 0)))
			return ERgbZoneId::MODIFIERS;
		return ERgbZoneId::ALPHAS;
	}

	vec3 EvaluateZoneRgb(const SRgbZoneConfig &Zone, int MasterBrightness, float TimeSec, float NormX)
	{
		if(!Zone.m_Enabled || MasterBrightness <= 0 || Zone.m_Brightness <= 0)
			return vec3(0.0f, 0.0f, 0.0f);

		const float BaseGain = (static_cast<float>(MasterBrightness) / 100.0f) * (static_cast<float>(Zone.m_Brightness) / 100.0f);
		const float Hz = std::max(0.0f, Zone.m_BlinkHz);

		if(Zone.m_Effect == ERgbEffect::WAVE)
		{
			const float Speed = Hz > 0.0f ? Hz * 0.45f : 0.25f;
			const float Hue = NormX * 0.85f - TimeSec * Speed;
			return HslToRgb01(Hue, 0.88f, 0.56f) * BaseGain;
		}

		float Mod = 1.0f;
		if(Zone.m_Effect == ERgbEffect::BREATHE && Hz > 0.0f)
		{
			Mod = 0.16f + 0.84f * (0.5f + 0.5f * std::cos(TimeSec * 6.2831853f * Hz));
		}
		else if(Zone.m_Effect == ERgbEffect::BLINK && Hz > 0.0f)
		{
			float Phase = std::fmod(TimeSec * Hz, 1.0f);
			if(Phase < 0.0f)
				Phase += 1.0f;
			Mod = Phase < 0.52f ? 1.0f : 0.06f;
		}
		return Zone.m_Color * (BaseGain * Mod);
	}

	bool HasAnimatedRgbEffect(const SRgbProfile &Profile)
	{
		if(!Profile.m_Enabled || Profile.m_MasterBrightness <= 0)
			return false;
		for(const auto &Zone : Profile.m_aZones)
		{
			if(!Zone.m_Enabled || Zone.m_Brightness <= 0)
				continue;
			if(Zone.m_Effect == ERgbEffect::WAVE)
				return true;
			if((Zone.m_Effect == ERgbEffect::BREATHE || Zone.m_Effect == ERgbEffect::BLINK) && Zone.m_BlinkHz > 0.0f)
				return true;
		}
		return false;
	}

	std::string SerializeRgbProfile(const SRgbProfile &Profile)
	{
		char aBuf[256];
		int Offset = std::snprintf(aBuf, sizeof(aBuf), "%d,%d,%d",
			Profile.m_Enabled ? 1 : 0,
			std::clamp(Profile.m_MasterBrightness, 0, 100),
			Profile.m_SyncUnderglow ? 1 : 0);
		if(Offset < 0 || static_cast<size_t>(Offset) >= sizeof(aBuf))
			return "";
		for(size_t i = 0; i < Profile.m_aZones.size(); ++i)
		{
			const SRgbZoneConfig &Z = Profile.m_aZones[i];
			const unsigned R = static_cast<unsigned>(std::clamp(std::lround(Z.m_Color.x * 255.0f), 0L, 255L));
			const unsigned G = static_cast<unsigned>(std::clamp(std::lround(Z.m_Color.y * 255.0f), 0L, 255L));
			const unsigned B = static_cast<unsigned>(std::clamp(std::lround(Z.m_Color.z * 255.0f), 0L, 255L));
			const unsigned Hex = (R << 16) | (G << 8) | B;
			const int HzTenths = std::clamp(static_cast<int>(std::lround(Z.m_BlinkHz * 10.0f)), 0, 40);
			const int Written = std::snprintf(aBuf + Offset, sizeof(aBuf) - static_cast<size_t>(Offset),
				"%c%d,%d,%d,%d,%06x",
				i == 0 ? '|' : ';',
				Z.m_Enabled ? 1 : 0,
				static_cast<int>(Z.m_Effect),
				std::clamp(Z.m_Brightness, 0, 100),
				HzTenths,
				Hex);
			if(Written < 0 || Offset + Written >= static_cast<int>(sizeof(aBuf)))
				break;
			Offset += Written;
		}
		return std::string(aBuf);
	}

	bool DeserializeRgbProfile(const char *pText, SRgbProfile &OutProfile)
	{
		if(pText == nullptr || pText[0] == '\0')
			return false;
		const char *pPipe = std::strchr(pText, '|');
		if(pPipe == nullptr)
			return false;

		const auto ParseInt = [](const char *&pCursor, const int Base, long &OutValue) {
			char *pEnd = nullptr;
			OutValue = std::strtol(pCursor, &pEnd, Base);
			if(pEnd == pCursor)
				return false;
			pCursor = pEnd;
			return true;
		};
		const char *pCursor = pText;
		long Enabled = 0;
		long Master = 0;
		long Sync = 0;
		if(!ParseInt(pCursor, 10, Enabled) || *pCursor != ',')
			return false;
		const char *pMasterCursor = pCursor + 1;
		if(!ParseInt(pMasterCursor, 10, Master) || *pMasterCursor != ',')
			return false;
		const char *pSyncCursor = pMasterCursor + 1;
		if(!ParseInt(pSyncCursor, 10, Sync) || pSyncCursor != pPipe)
			return false;

		SRgbProfile Parsed = DefaultRgbProfile();
		Parsed.m_Enabled = Enabled != 0;
		Parsed.m_MasterBrightness = std::clamp(static_cast<int>(Master), 0, 100);
		Parsed.m_SyncUnderglow = Sync != 0;

		const char *pZoneCursor = pPipe + 1;
		for(SRgbZoneConfig &Z : Parsed.m_aZones)
		{
			if(pZoneCursor == nullptr || pZoneCursor[0] == '\0')
				return false;
			long ZEn = 0;
			long ZEff = 0;
			long ZBr = 0;
			long ZHzTenths = 0;
			long ZHex = 0;
			if(!ParseInt(pZoneCursor, 10, ZEn) || *pZoneCursor != ',')
				return false;
			const char *pEffCursor = pZoneCursor + 1;
			if(!ParseInt(pEffCursor, 10, ZEff) || *pEffCursor != ',')
				return false;
			const char *pBrCursor = pEffCursor + 1;
			if(!ParseInt(pBrCursor, 10, ZBr) || *pBrCursor != ',')
				return false;
			const char *pHzCursor = pBrCursor + 1;
			if(!ParseInt(pHzCursor, 10, ZHzTenths) || *pHzCursor != ',')
				return false;
			const char *pHexCursor = pHzCursor + 1;
			if(!ParseInt(pHexCursor, 16, ZHex))
				return false;
			pZoneCursor = pHexCursor;
			Z.m_Enabled = ZEn != 0;
			Z.m_Effect = static_cast<ERgbEffect>(std::clamp(static_cast<int>(ZEff), 0, static_cast<int>(ERgbEffect::NUM_EFFECTS) - 1));
			Z.m_Brightness = std::clamp(static_cast<int>(ZBr), 0, 100);
			Z.m_BlinkHz = std::clamp(static_cast<float>(ZHzTenths) * 0.1f, 0.0f, 4.0f);
			Z.m_Color = HexVec3(static_cast<uint32_t>(ZHex));
			const char *pSemi = std::strchr(pZoneCursor, ';');
			pZoneCursor = pSemi != nullptr ? (pSemi + 1) : nullptr;
		}
		OutProfile = Parsed;
		return true;
	}
} // namespace qm_keyboard3d
