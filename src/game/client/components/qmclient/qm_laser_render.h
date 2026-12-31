#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_QM_LASER_RENDER_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_QM_LASER_RENDER_H

#include <base/color.h>
#include <base/vmath.h>

#include <array>
#include <optional>

class IGraphics;

namespace qm_laser
{
	enum class EStyle
	{
		OPTICAL,
		PULSE,
		PLASMA,
		PRISM,
	};

	struct SSettings
	{
		EStyle m_Style;
		float m_Glow;
		float m_Size;
		float m_Opacity;
		float m_PulseSpeed;
		float m_PulseAmplitude;
		bool m_RoundCaps;
	};

	struct SOpticalPalette
	{
		ColorRGBA m_BodyOuter, m_BodyInner;
		ColorRGBA m_Halo, m_Corona, m_HotCore, m_Rail;
		bool m_OuterIsDark;
	};

	// 普通光束、增强光束和端点共用同一次长度计算。
	struct SBeam
	{
		vec2 m_From, m_Pos;
		ColorRGBA m_Outer, m_Inner;
		float m_TicksHead;
		int m_Type;
		float m_Length = distance(m_Pos, m_From);
	};

	struct SLaser
	{
		vec2 m_From, m_Pos, m_Direction, m_Normal;
		float m_Length, m_VisibleFraction;
		float m_TicksBody, m_FreezePulsation;
		double m_Time;
		float m_OuterRadius, m_InnerRadius, m_SpineRadius;
		float m_Brightness, m_FreshKick, m_ImpactScale;
		int m_Type;
		SSettings m_Settings;
		SOpticalPalette m_Palette;
	};

	enum class EPass
	{
		NORMAL,
		ADDITIVE,
	};

	// 坐标顺序遵循 CFreeformItem。透明度系数乘以 m_Color.a 后提交给后端。
	struct SQuad
	{
		std::array<vec2, 4> m_aPositions;
		std::array<float, 4> m_aAlphaFactors;
		ColorRGBA m_Color;
	};

	struct SQuadSink
	{
		void *m_pContext;
		void (*m_pEmit)(void *, const SQuad &);
	};

	struct SPlasmaArc
	{
		int m_Count = 0;
		std::array<vec2, 17> m_aPoints;
	};

	bool CanMatchPredictedWeapon(int NetObjType, const void *pData);
	SOpticalPalette DeriveOpticalPalette(ColorRGBA Outer, ColorRGBA Inner);
	std::optional<SLaser> PrepareLaser(const SBeam &Beam, float TicksBody, int TickSpeed, float VisibleFraction, SSettings Settings);
	SPlasmaArc BuildPlasmaArc(const SLaser &Laser, int Strand);
	float FreezePulsation(float TicksHead);

	void BuildLaserPass(const SLaser &Laser, EPass Pass, const SQuadSink &Sink);
	void DrawRoundCaps(IGraphics &Graphics, vec2 From, vec2 Pos, float Radius, ColorRGBA Color);
	void DrawLaserPass(IGraphics &Graphics, const SLaser &Laser, EPass Pass);
}

#endif
