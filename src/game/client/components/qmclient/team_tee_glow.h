#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_TEAM_TEE_GLOW_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_TEAM_TEE_GLOW_H

#include <base/color.h>
#include <base/math.h>

#include <algorithm>
#include <cmath>

// 解析 Tee 本体的基础发光色：0.7 与 0.6 分支隔离，未开自定义色时回落到皮肤主色 m_BloodColor。
inline ColorRGBA QmResolveTeeBodyGlowColor(
	bool SixupBodyValid,
	bool SixupUseCustomColor,
	ColorRGBA SixupBodyColor,
	ColorRGBA SixupBloodColor,
	bool CustomColoredSkin,
	ColorRGBA BodyColor,
	ColorRGBA BloodColor)
{
	if(SixupBodyValid)
		return (SixupUseCustomColor ? SixupBodyColor : SixupBloodColor).WithAlpha(1.0f);
	return (CustomColoredSkin ? BodyColor : BloodColor).WithAlpha(1.0f);
}

// 经典红蓝队模式（CTF / TDM）：按与 DDTeam 同档亮度的红/蓝阵营色上色，旁观者不发光。
inline bool QmResolveTeamPlayTeeGlowColor(bool Enabled, bool Active, int PlayerTeam, int RedTeam, int BlueTeam, ColorRGBA &Color)
{
	if(!Enabled || !Active)
		return false;
	if(PlayerTeam == RedTeam)
	{
		Color = color_cast<ColorRGBA>(ColorHSLA(0.0f, 1.0f, 0.60f));
		return true;
	}
	if(PlayerTeam == BlueTeam)
	{
		Color = color_cast<ColorRGBA>(ColorHSLA(215.0f / 360.0f, 1.0f, 0.60f));
		return true;
	}
	return false;
}

// 颜色与强度独立；忽略旧选择器保存的零 alpha，兼容已有配置。
inline bool QmResolveTeamTeeGlowColor(bool Enabled, bool Active, int Team, bool SuperTeam, int Mode, unsigned CustomColor, ColorRGBA TeeColor, ColorRGBA TeamColor, double Seconds, int ClientId, ColorRGBA &Color)
{
	if(!Enabled || !Active || SuperTeam || Team < 0 || ClientId < 0)
		return false;
	if(Team > 0)
		Color = TeamColor.WithAlpha(1.0f);
	else
	{
		switch(Mode)
		{
		case 1: Color = TeeColor.WithAlpha(1.0f); break;
		case 2: Color = color_cast<ColorRGBA>(ColorHSLA(CustomColor)); break;
		case 3:
		{
			// 双精度取相位，避免长时间运行后的时钟精度损失。
			double Hue = std::fmod((std::isfinite(Seconds) ? Seconds : 0.0) / 10.0 + ClientId * static_cast<double>(normalized_golden_angle), 1.0);
			if(Hue < 0.0)
				Hue += 1.0;
			Color = color_cast<ColorRGBA>(ColorHSLA(static_cast<float>(Hue), 1.0f, 0.6f));
			break;
		}
		default: return false;
		}
	}
	return true;
}

struct SQmTeamTeeGlowParams
{
	int m_Radius = 0;
	float m_Alpha = 0.0f;
};

// 强度与光晕半径完全独立；任一为 0 时直接跳过绘制，避免无效提交。
inline SQmTeamTeeGlowParams QmResolveTeamTeeGlowParams(int Strength, int Size, float PlayerAlpha)
{
	const int ClampedStrength = std::clamp(Strength, 0, 100);
	const int ClampedSize = std::clamp(Size, 0, 100);
	const float Alpha = std::isfinite(PlayerAlpha) ? std::clamp(PlayerAlpha, 0.0f, 1.0f) : 0.0f;
	if(ClampedStrength <= 0 || ClampedSize <= 0 || Alpha <= 0.0f)
		return {};
	const int Radius = std::clamp(static_cast<int>(std::lround(2.0f + (static_cast<float>(ClampedSize) / 100.0f) * 20.0f)), 2, 22);
	const float GlowAlpha = Alpha * (static_cast<float>(ClampedStrength) / 100.0f) * 0.95f;
	return {Radius, GlowAlpha};
}

// 敌对列表外发光使用固定的中等半径与高可读性不透明度。
inline constexpr int QM_WAR_LIST_TEE_GLOW_RADIUS = 8;

inline SQmTeamTeeGlowParams QmWarListTeeGlowParams(float PlayerAlpha)
{
	const float Alpha = std::isfinite(PlayerAlpha) ? std::clamp(PlayerAlpha, 0.0f, 1.0f) : 0.0f;
	if(Alpha <= 0.0f)
		return {};
	return {QM_WAR_LIST_TEE_GLOW_RADIUS, Alpha * 0.80f};
}

#endif
