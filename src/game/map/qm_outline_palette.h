#ifndef GAME_MAP_QM_OUTLINE_PALETTE_H
#define GAME_MAP_QM_OUTLINE_PALETTE_H

#include <engine/shared/config.h>

#include <game/map/qm_outline_gradient.h>

namespace qm_outline
{
	enum class EType
	{
		SOLID,
		NOHOOK,
		FREEZE,
		DEEP_FREEZE,
		UNFREEZE,
		DEEP_UNFREEZE,
		KILL,
		TELE,
		COUNT,
	};

	struct SPaletteConfig
	{
		int &m_Count;
		std::array<unsigned *, MAX_COLORS> m_apColors;

		int Count() const { return std::clamp(m_Count, 1, MAX_COLORS); }
	};

	inline SPaletteConfig PaletteConfig(EType Type)
	{
		switch(Type)
		{
		case EType::SOLID: return {g_Config.m_QmOutlineColorCountSolid, {&g_Config.m_QmOutlineColorSolid, &g_Config.m_QmOutlineColorSolid2, &g_Config.m_QmOutlineColorSolid3, &g_Config.m_QmOutlineColorSolid4, &g_Config.m_QmOutlineColorSolid5}};
		case EType::NOHOOK: return {g_Config.m_QmOutlineColorCountNoHook, {&g_Config.m_QmOutlineColorNoHook, &g_Config.m_QmOutlineColorNoHook2, &g_Config.m_QmOutlineColorNoHook3, &g_Config.m_QmOutlineColorNoHook4, &g_Config.m_QmOutlineColorNoHook5}};
		case EType::FREEZE: return {g_Config.m_QmOutlineColorCountFreeze, {&g_Config.m_QmOutlineColorFreeze, &g_Config.m_QmOutlineColorFreeze2, &g_Config.m_QmOutlineColorFreeze3, &g_Config.m_QmOutlineColorFreeze4, &g_Config.m_QmOutlineColorFreeze5}};
		case EType::DEEP_FREEZE: return {g_Config.m_QmOutlineColorCountDeepFreeze, {&g_Config.m_QmOutlineColorDeepFreeze, &g_Config.m_QmOutlineColorDeepFreeze2, &g_Config.m_QmOutlineColorDeepFreeze3, &g_Config.m_QmOutlineColorDeepFreeze4, &g_Config.m_QmOutlineColorDeepFreeze5}};
		case EType::UNFREEZE: return {g_Config.m_QmOutlineColorCountUnfreeze, {&g_Config.m_QmOutlineColorUnfreeze, &g_Config.m_QmOutlineColorUnfreeze2, &g_Config.m_QmOutlineColorUnfreeze3, &g_Config.m_QmOutlineColorUnfreeze4, &g_Config.m_QmOutlineColorUnfreeze5}};
		case EType::DEEP_UNFREEZE: return {g_Config.m_QmOutlineColorCountDeepUnfreeze, {&g_Config.m_QmOutlineColorDeepUnfreeze, &g_Config.m_QmOutlineColorDeepUnfreeze2, &g_Config.m_QmOutlineColorDeepUnfreeze3, &g_Config.m_QmOutlineColorDeepUnfreeze4, &g_Config.m_QmOutlineColorDeepUnfreeze5}};
		case EType::KILL: return {g_Config.m_QmOutlineColorCountKill, {&g_Config.m_QmOutlineColorKill, &g_Config.m_QmOutlineColorKill2, &g_Config.m_QmOutlineColorKill3, &g_Config.m_QmOutlineColorKill4, &g_Config.m_QmOutlineColorKill5}};
		case EType::TELE: return {g_Config.m_QmOutlineColorCountTele, {&g_Config.m_QmOutlineColorTele, &g_Config.m_QmOutlineColorTele2, &g_Config.m_QmOutlineColorTele3, &g_Config.m_QmOutlineColorTele4, &g_Config.m_QmOutlineColorTele5}};
		case EType::COUNT: break;
		}
		dbg_assert_failed("invalid outline palette type");
	}

	inline const CGradient *Gradient(EType Type)
	{
		const auto Config = PaletteConfig(Type);
		const int Count = Config.Count();
		if(Count <= 1)
			return nullptr;

		static thread_local std::array<CGradient, (int)EType::COUNT> s_aGradients;
		auto &Gradient = s_aGradients[(int)Type];
		std::array<unsigned, MAX_COLORS> aColors{};
		for(int i = 0; i < Count; ++i)
			aColors[i] = *Config.m_apColors[i];
		Gradient.Update(aColors, Count);
		return &Gradient;
	}
}

#endif
