#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_QM_LASER_RENDER_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_QM_LASER_RENDER_H

#include "item_render_math.h"

#include <base/color.h>
#include <base/vmath.h>

#include <engine/graphics.h>

#include <generated/protocol.h>

#include <array>
#include <optional>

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
	void DrawLaserPass(IGraphics &Graphics, const SLaser &Laser, EPass Pass);
	void DrawRoundCaps(IGraphics &Graphics, vec2 From, vec2 Pos, float Radius, ColorRGBA Color);
	void DrawDraggerHead(IGraphics &Graphics, int ContainerIndex, int PulleyOffset, vec2 From, bool DrawPulley, float TicksHead, ColorRGBA OuterColor, ColorRGBA InnerColor);
	// 偏移在物品容器初始化时填写。每次绘制直接借用当前皮肤，重载后无需刷新纹理副本。
	struct SEndpointQuads
	{
		int m_aParticleSplatOffset[3];
		int m_DoorHeadOffset;
		int m_PulleyHeadOffset;
		int m_FreezeHeadOffset;

		void Draw(IGraphics &Graphics, int Container, const auto &ExtrasSkin, const auto &ParticlesSkin, const SBeam &Beam, const std::optional<SLaser> &Optics) const
		{
			const auto &[From, Pos, Outer, Inner, TicksHead, Type, Length] = Beam;
			switch(Type)
			{
			case LASERTYPE_DOOR:
				Graphics.TextureClear();
				Graphics.QuadsSetRotation(0.0f);
				Graphics.SetColor(Outer);
				Graphics.RenderQuadContainerEx(Container, m_DoorHeadOffset, 1, Pos.x - 8.0f, Pos.y - 8.0f);
				Graphics.SetColor(Inner);
				Graphics.RenderQuadContainerEx(Container, m_DoorHeadOffset, 1, Pos.x - 6.0f, Pos.y - 6.0f, 6.0f / 8.0f, 6.0f / 8.0f);
				break;
			case LASERTYPE_DRAGGER:
				Graphics.TextureSet(ExtrasSkin.m_SpritePulley);
				DrawDraggerHead(Graphics, Container, m_PulleyHeadOffset, From, Length > 0.0f, TicksHead, Outer, Inner);
				break;
			case LASERTYPE_FREEZE:
			{
				const float Pulsation = Optics ? Optics->m_FreezePulsation : FreezePulsation(TicksHead);
				const float OuterScale = 6.0f / 5.0f * Pulsation;
				Graphics.TextureSet(ExtrasSkin.m_SpriteHectagon);
				Graphics.QuadsSetRotation(angle(Pos - From));
				Graphics.SetColor(Outer);
				Graphics.RenderQuadContainerAsSprite(Container, m_FreezeHeadOffset, Pos.x, Pos.y, OuterScale, OuterScale);
				Graphics.TextureSet(ExtrasSkin.m_SpriteParticleSnowflake);
				Graphics.SetColor(ColorRGBA(1.0f, 1.0f, 1.0f, Inner.a));
				Graphics.RenderQuadContainerAsSprite(Container, m_FreezeHeadOffset, Pos.x, Pos.y, Pulsation, Pulsation);
				break;
			}
			default:
			{
				// 武器先画辉光，再在同一混合模式下画命中粒子。透明时不用计算粒子帧。
				float OuterScale = 1.0f;
				float InnerScale = 20.0f / 24.0f;
				ColorRGBA OuterColor = Outer;
				ColorRGBA InnerColor = Inner;
				if(Optics)
				{
					DrawLaserPass(Graphics, *Optics, EPass::ADDITIVE);
					const float Opacity = Optics->m_Settings.m_Opacity;
					if(Opacity <= 0.0f)
						return;
					OuterScale = (22.0f / 24.0f) * Optics->m_ImpactScale;
					InnerScale = (15.0f / 24.0f) * Optics->m_ImpactScale;
					OuterColor = Optics->m_Palette.m_Halo.WithMultipliedAlpha(0.42f * Opacity);
					InnerColor = Optics->m_Palette.m_HotCore.WithMultipliedAlpha(0.86f * Opacity);
				}
				const auto Frame = QmLaserSplatFrame(TicksHead);
				const int Offset = m_aParticleSplatOffset[Frame.m_Index];
				Graphics.TextureSet(ParticlesSkin.m_aSpriteParticleSplat[Frame.m_Index]);
				Graphics.QuadsSetRotation(Frame.m_Rotation);
				Graphics.SetColor(OuterColor);
				Graphics.RenderQuadContainerAsSprite(Container, Offset, Pos.x, Pos.y, OuterScale, OuterScale);
				Graphics.SetColor(InnerColor);
				Graphics.RenderQuadContainerAsSprite(Container, Offset, Pos.x, Pos.y, InnerScale, InnerScale);
				return;
			}
			}
			// 机关在自身图案之后叠加辉光，不绘制武器命中粒子。
			if(Optics)
				DrawLaserPass(Graphics, *Optics, EPass::ADDITIVE);
		}
	};
}

#endif
