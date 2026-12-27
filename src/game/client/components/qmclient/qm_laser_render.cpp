#include "qm_laser_render.h"

#include <base/math.h>

#include <engine/graphics.h>

#include <generated/protocol.h>

#include <game/client/components/qmclient/trail_band_geometry.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>

namespace qm_laser
{
	namespace
	{
		constexpr float MIN_ALPHA = 0.002f;
		constexpr float MIN_LENGTH = 0.01f;
		constexpr ColorRGBA WHITE(1, 1, 1, 1);

		class CLaserQuadBatch
		{
			IGraphics &m_Graphics;
			std::array<IGraphics::TQuadVertices, 48> m_aBatch;
			std::array<ColorRGBA, 4> m_aColors;
			size_t m_Count = 0;

			void Flush()
			{
				m_Graphics.QuadsDrawVertices({m_aBatch.data(), m_Count});
				m_Count = 0;
			}

		public:
			explicit CLaserQuadBatch(IGraphics &Graphics) :
				m_Graphics(Graphics) {}

			void Add(const SQuad &Quad)
			{
				if(m_Count == m_aBatch.size())
					Flush();
				for(size_t i = 0; i < m_aColors.size(); ++i)
					m_aColors[i] = Quad.m_Color.WithMultipliedAlpha(Quad.m_aAlphaFactors[i]);

				// 自由四边形按 0、1、3、2 的顺序读取位置、纹理坐标与颜色。
				auto &Vertices = m_aBatch[m_Count++];
				Vertices[0] = {Quad.m_aPositions[0], {0, 0}, IGraphics::NormalizeColor(m_aColors[0])};
				Vertices[1] = {Quad.m_aPositions[1], {1, 0}, IGraphics::NormalizeColor(m_aColors[1])};
				Vertices[2] = {Quad.m_aPositions[3], {0, 1}, IGraphics::NormalizeColor(m_aColors[3])};
				Vertices[3] = {Quad.m_aPositions[2], {1, 1}, IGraphics::NormalizeColor(m_aColors[2])};
			}

			void Finish()
			{
				if(m_Count == 0)
					return;
				Flush();
				// 批量顶点不改变绘制状态，保留原来最后一个四边形的四角颜色。
				m_Graphics.SetColor4(m_aColors[0], m_aColors[1], m_aColors[3], m_aColors[2]);
			}
		};

		bool IsFinite(ColorRGBA Color)
		{
			return std::isfinite(Color.r) && std::isfinite(Color.g) && std::isfinite(Color.b) && std::isfinite(Color.a);
		}

		bool IsWeapon(int Type)
		{
			return Type == LASERTYPE_RIFLE || Type == LASERTYPE_SHOTGUN;
		}

		vec2 Perpendicular(vec2 Dir)
		{
			return vec2(-Dir.y, Dir.x);
		}

		float Chroma(ColorRGBA Color)
		{
			return std::max({Color.r, Color.g, Color.b}) - std::min({Color.r, Color.g, Color.b});
		}

		ColorRGBA MixColor(ColorRGBA A, ColorRGBA B, float T, float Alpha)
		{
			return ColorRGBA(mix(A.r, B.r, T), mix(A.g, B.g, T), mix(A.b, B.b, T), Alpha);
		}

		ColorRGBA LiftToLuminous(ColorRGBA Color, float TargetMax, float Vibrance)
		{
			const float Max = std::max({Color.r, Color.g, Color.b});
			if(Max < 0.001f)
				return ColorRGBA(0.75f, 0.85f, 1.0f, Color.a);
			const float Scale = std::max(1.0f, TargetMax / Max);
			const float R = std::clamp(Color.r * Scale, 0.0f, 1.0f);
			const float G = std::clamp(Color.g * Scale, 0.0f, 1.0f);
			const float B = std::clamp(Color.b * Scale, 0.0f, 1.0f);
			const float Luminance = 0.2126f * R + 0.7152f * G + 0.0722f * B;
			const auto Boost = [Luminance, Vibrance](float Channel) {
				return std::clamp(Luminance + (Channel - Luminance) * (1.0f + Vibrance), 0.0f, 1.0f);
			};
			return ColorRGBA(Boost(R), Boost(G), Boost(B), Color.a);
		}

		float Squared(float X)
		{
			return X * X;
		}

		float SmoothStep(float Start, float End, float X)
		{
			const float T = std::clamp((X - Start) / (End - Start), 0.0f, 1.0f);
			return T * T * (3.0f - 2.0f * T);
		}

		uint32_t WrapU32(double Cell)
		{
			// 对齐原型哈希的 32 位回绕，转整数前先处理超出范围的相位。
			constexpr double PERIOD = 4294967296.0;
			if(std::abs(Cell) >= PERIOD)
				Cell = std::fmod(Cell, PERIOD);
			return static_cast<uint32_t>(static_cast<int64_t>(Cell));
		}

		float HashFloat(uint32_t X)
		{
			X ^= X >> 16;
			X *= 0x7feb352du;
			X ^= X >> 15;
			X *= 0x846ca68bu;
			X ^= X >> 16;
			return (X & 0xffffffu) / float(0xffffffu);
		}

		float ValueNoise(double Pos, uint32_t Seed)
		{
			const double Cell = std::floor(Pos);
			const uint32_t Index = WrapU32(Cell) + Seed * 131u;
			const float T = SmoothStep(0.0f, 1.0f, static_cast<float>(Pos - Cell));
			return mix(HashFloat(Index), HashFloat(Index + 1u), T) * 2.0f - 1.0f;
		}

		void Quad(const SQuadSink &Sink, vec2 A, vec2 B, vec2 C, vec2 D, ColorRGBA Color, std::array<float, 4> aAlphaFactors = {1, 1, 1, 1})
		{
			Sink.m_pEmit(Sink.m_pContext, {{A, B, C, D}, aAlphaFactors, Color});
		}

		void Rectangle(const SQuadSink &Sink, vec2 Center, float Left, float Top, float Right, float Bottom, ColorRGBA Color)
		{
			if(Color.a > MIN_ALPHA)
				Quad(Sink, Center + vec2(Left, Top), Center + vec2(Right, Top), Center + vec2(Left, Bottom), Center + vec2(Right, Bottom), Color);
		}

		void Ribbon(const SQuadSink &Sink, vec2 From, vec2 Pos, vec2 Normal, float Inner, float Outer, ColorRGBA Color)
		{
			if(Outer <= MIN_LENGTH || Color.a <= MIN_ALPHA)
				return;
			const vec2 Edge = Normal * Outer;
			const vec2 Solid = Normal * Inner;
			Quad(Sink, From - Edge, Pos - Edge, From - Solid, Pos - Solid, Color, {0, 0, 1, 1});
			if(Inner > 0.0f)
				Quad(Sink, From - Solid, Pos - Solid, From + Solid, Pos + Solid, Color);
			Quad(Sink, From + Solid, Pos + Solid, From + Edge, Pos + Edge, Color, {1, 1, 0, 0});
		}

		template<int Segments, bool Half = false>
		const std::array<vec2, Segments + 1> &Circle()
		{
			static const auto s_aDirections = [] {
				std::array<vec2, Segments + 1> aDirections;
				for(int i = 0; i <= Segments; ++i)
				{
					const float Angle = Half ? -pi / 2.0f + pi * i / Segments : 2.0f * pi * i / Segments;
					aDirections[i] = direction(Angle);
				}
				// 半圆直径与光束截面共边，避免三角函数误差使两层交叠。
				aDirections.front() = Half ? vec2(0, -1) : vec2(1, 0);
				aDirections.back() = Half ? vec2(0, 1) : vec2(1, 0);
				return aDirections;
			}();
			return s_aDirections;
		}

		void Radial(const SQuadSink &Sink, vec2 Center, vec2 Axis, vec2 Cross, std::span<const vec2> vDirections, float InnerRatio, float InnerAlpha, ColorRGBA Color)
		{
			if(Color.a <= MIN_ALPHA)
				return;
			const auto Offset = [Axis, Cross](vec2 Unit) {
				return Axis * Unit.x + Cross * Unit.y;
			};
			vec2 Previous = Offset(vDirections.front());
			for(size_t i = 1; i < vDirections.size(); ++i)
			{
				const vec2 Current = Offset(vDirections[i]);
				if(InnerRatio > 0.0f)
				{
					const vec2 A = Center + Previous * InnerRatio;
					const vec2 B = Center + Current * InnerRatio;
					Quad(Sink, Center, A, Center, B, Color, {1, InnerAlpha, 1, InnerAlpha});
					Quad(Sink, A, B, Center + Previous, Center + Current, Color, {InnerAlpha, InnerAlpha, 0, 0});
				}
				else
					Quad(Sink, Center, Center + Previous, Center, Center + Current, Color, {1, 0, 1, 0});
				Previous = Current;
			}
		}

		void CappedRibbon(const SQuadSink &Sink, const SLaser &Laser, float Inner, float Outer, ColorRGBA Color, int Segments, float FlatFade = 0.0f)
		{
			if(Color.a <= MIN_ALPHA)
				return;
			Ribbon(Sink, Laser.m_From, Laser.m_Pos, Laser.m_Normal, Inner, Outer, Color);
			const bool Rounded = Laser.m_Settings.m_RoundCaps;
			const float Depth = Rounded ? Outer : FlatFade;
			if(Depth <= 0.1f)
				return;

			const std::span<const vec2> vDirections = Rounded && Segments == 6 ?
									  std::span<const vec2>(Circle<6, true>()) :
									  std::span<const vec2>(Circle<4, true>());
			const vec2 Cross = Laser.m_Normal * Outer;
			if(!IsWeapon(Laser.m_Type))
				Radial(Sink, Laser.m_From, -Laser.m_Direction * Depth, Cross, vDirections, Inner / Outer, 1.0f, Color);
			if(Laser.m_Type != LASERTYPE_DOOR)
				Radial(Sink, Laser.m_Pos, Laser.m_Direction * Depth, Cross, vDirections, Inner / Outer, 1.0f, Color);
		}

		void RadialGlow(const SQuadSink &Sink, vec2 Center, float Radius, ColorRGBA Color)
		{
			Radial(Sink, Center, vec2(Radius, 0), vec2(0, Radius), Circle<12>(), 0.38f, 0.42f, Color);
		}

		void DiamondStar(const SQuadSink &Sink, vec2 Center, float Major, float Minor, float Thickness, float Rotation, ColorRGBA Color, int Rays)
		{
			if(Color.a <= MIN_ALPHA)
				return;
			for(int i = 0; i < Rays; ++i)
			{
				const vec2 Dir = direction(Rotation + pi * i / Rays);
				const vec2 Tip = Dir * (i == 0 ? Major : Minor);
				const vec2 Side = Perpendicular(Dir) * Thickness * (i == 0 ? 1.0f : 0.78f);
				Quad(Sink, Center - Side, Center - Tip, Center + Tip, Center + Side, Color, {1, 0, 0, 1});
			}
		}

		void Ring(const SQuadSink &Sink, vec2 Center, float Radius, float Width, ColorRGBA Color)
		{
			if(Color.a <= 0.01f)
				return;
			const float Inner = Radius - Width * 0.5f;
			const float Outer = Radius + Width * 0.5f;
			const auto &aDirections = Circle<16>();
			for(size_t i = 1; i < aDirections.size(); ++i)
			{
				Quad(Sink, Center + aDirections[i - 1] * Inner, Center + aDirections[i] * Inner,
					Center + aDirections[i - 1] * Outer, Center + aDirections[i] * Outer, Color);
			}
		}

		void EnergyPacket(const SQuadSink &Sink, const SLaser &Laser, float Distance, float Length, float HalfWidth, ColorRGBA Color)
		{
			if(Length <= 1.0f || HalfWidth <= 0.2f)
				return;
			Radial(Sink, Laser.m_From + Laser.m_Direction * Distance, Laser.m_Direction * (Length * 0.5f),
				Laser.m_Normal * HalfWidth, Circle<8>(), 0.45f, 0.45f, Color);
		}

		void PlasmaStrokes(const SQuadSink &Sink, const SLaser &Laser, const SPlasmaArc &Arc, bool Main, float Alpha)
		{
			const ColorRGBA Halo = Laser.m_Palette.m_Halo.WithMultipliedAlpha(Alpha * (Main ? 0.42f : 0.28f));
			const ColorRGBA Core = Laser.m_Palette.m_HotCore.WithMultipliedAlpha(Alpha * (Main ? 0.78f : 0.52f));
			if(Halo.a <= MIN_ALPHA && Core.a <= MIN_ALPHA)
				return;
			const float HaloWidth = std::max(1.4f, Laser.m_OuterRadius * (Main ? 0.82f : 0.56f));
			const float CoreWidth = std::max(0.75f, Laser.m_OuterRadius * (Main ? 0.30f : 0.20f));
			// 两层都沿同一条电弧对称展开。连接算法独立限宽，左右两个槽分别存光晕和亮芯的半宽。
			struct SBandPoint
			{
				vec2 m_Pos;
				float m_Left, m_Right;
			};
			constexpr size_t MaxPoints = std::tuple_size_v<decltype(Arc.m_aPoints)>;
			std::array<SBandPoint, MaxPoints> aBand;
			std::array<vec2, MaxPoints> aNormals;
			for(int i = 0; i < Arc.m_Count; ++i)
				aBand[i] = {Arc.m_aPoints[i], HaloWidth * 0.5f, CoreWidth * 0.5f};
			QmPrepareTrailBandJoins(aBand.data(), Arc.m_Count, aNormals.data());
			aNormals.front() = aNormals[Arc.m_Count - 1] = Laser.m_Normal;
			const auto Draw = [&](bool DrawHalo, ColorRGBA Color) {
				if(Color.a <= MIN_ALPHA)
					return;
				vec2 Previous = aNormals.front() * (DrawHalo ? aBand.front().m_Left : aBand.front().m_Right);
				for(int i = 1; i < Arc.m_Count; ++i)
				{
					const vec2 Offset = aNormals[i] * (DrawHalo ? aBand[i].m_Left : aBand[i].m_Right);
					const vec2 From = aBand[i - 1].m_Pos;
					const vec2 To = aBand[i].m_Pos;
					Quad(Sink, From - Previous, To - Offset, From + Previous, To + Offset, Color);
					Previous = Offset;
				}
			};
			Draw(true, Halo);
			Draw(false, Core);
		}

		void StyleEmission(const SQuadSink &Sink, const SLaser &Laser)
		{
			const auto &Settings = Laser.m_Settings;
			const auto &Palette = Laser.m_Palette;
			const float Glow = Settings.m_Glow;
			// 牵引器可用负 tick 反转滑轮，但流光始终朝滑轮移动。
			const bool Reverse = Laser.m_Type == LASERTYPE_DRAGGER;
			const double FlowTime = Reverse ? std::abs(Laser.m_Time) : Laser.m_Time;
			switch(Settings.m_Style)
			{
			case EStyle::OPTICAL:
				if(Settings.m_PulseAmplitude > 0.02f && Laser.m_Length > 28.0f)
				{
					const float Pos = static_cast<float>(std::fmod(FlowTime * 170.0 * Settings.m_PulseSpeed, Laser.m_Length + 90.0)) - 45.0f;
					const float Dist = Reverse ? Laser.m_Length - Pos : Pos;
					const float EdgeFade = SmoothStep(-25.0f, 24.0f, Dist) * SmoothStep(Laser.m_Length + 25.0f, Laser.m_Length - 24.0f, Dist);
					EnergyPacket(Sink, Laser, Dist, std::min(95.0f, Laser.m_Length * 0.36f), Laser.m_InnerRadius * 1.35f,
						Palette.m_HotCore.WithMultipliedAlpha(0.34f * Settings.m_PulseAmplitude * Settings.m_Opacity * EdgeFade));
				}
				break;
			case EStyle::PULSE:
				if(Laser.m_Length > 20.0f)
				{
					constexpr float SPACING = 86.0f;
					const int Count = static_cast<int>(std::clamp(std::ceil(Laser.m_Length / SPACING) + 1.0f, 2.0f, 10.0f));
					const float PacketAlpha = (0.28f + 0.72f * Settings.m_PulseAmplitude) * Settings.m_Opacity;
					for(int i = 0; i < Count; ++i)
					{
						const float Pos = static_cast<float>(std::fmod(FlowTime * 195.0 * Settings.m_PulseSpeed + i * SPACING, Count * SPACING)) - 20.0f;
						const float Dist = Reverse ? Laser.m_Length - Pos : Pos;
						const float EdgeFade = SmoothStep(-16.0f, 22.0f, Dist) * SmoothStep(Laser.m_Length + 16.0f, Laser.m_Length - 22.0f, Dist);
						EnergyPacket(Sink, Laser, Dist, 42.0f * Settings.m_Size, Laser.m_OuterRadius * (1.25f + 0.55f * Glow), Palette.m_Corona.WithMultipliedAlpha(0.42f * PacketAlpha * EdgeFade));
						EnergyPacket(Sink, Laser, Dist, 20.0f * Settings.m_Size, Laser.m_InnerRadius * 1.15f, Palette.m_HotCore.WithMultipliedAlpha(0.68f * PacketAlpha * EdgeFade));
					}
				}
				break;
			case EStyle::PLASMA:
			{
				const float Alpha = Settings.m_Opacity * (0.45f + 0.55f * Glow);
				for(int Strand = 0; Strand < 2 && Alpha > 0.004f; ++Strand)
				{
					const auto Arc = BuildPlasmaArc(Laser, Strand);
					if(Arc.m_Count < 2)
						break;
					PlasmaStrokes(Sink, Laser, Arc, Strand == 0, Alpha);
				}
				break;
			}
			case EStyle::PRISM:
			{
				const float Width = std::max(0.55f, 0.95f * Settings.m_Size * Laser.m_VisibleFraction);
				const vec2 Offset = Laser.m_Normal * (Laser.m_OuterRadius * 0.86f);
				const ColorRGBA Color = Palette.m_Rail.WithMultipliedAlpha((0.36f + 0.34f * Glow) * Settings.m_Opacity * Laser.m_Brightness);
				Ribbon(Sink, Laser.m_From + Offset, Laser.m_Pos + Offset, Laser.m_Normal, Width * 0.2f, Width, Color);
				Ribbon(Sink, Laser.m_From - Offset, Laser.m_Pos - Offset, Laser.m_Normal, Width * 0.2f, Width, Color);
				break;
			}
			}
		}

		void BeamEmission(const SQuadSink &Sink, const SLaser &Laser)
		{
			const auto &Settings = Laser.m_Settings;
			const auto &Palette = Laser.m_Palette;
			const float Glow = Settings.m_Glow;
			const float Brightness = Settings.m_Opacity * Laser.m_Brightness;
			const bool Prism = Settings.m_Style == EStyle::PRISM;
			if(Glow > 0.005f)
			{
				const float HaloSpread = Prism ? 1.35f + 1.35f * Glow : 1.80f + 2.85f * Glow;
				const float CoronaSpread = Prism ? 1.05f + 0.65f * Glow : 1.22f + 1.18f * Glow;
				const float Halo = Laser.m_OuterRadius * HaloSpread * Laser.m_FreshKick;
				const float Corona = Laser.m_OuterRadius * CoronaSpread * Laser.m_FreshKick;
				const float GlowAlpha = Glow * Brightness * Laser.m_FreshKick;
				CappedRibbon(Sink, Laser, 0.0f, Halo, Palette.m_Halo.WithMultipliedAlpha((Prism ? 0.16f : 0.30f) * GlowAlpha), 6, std::min(10.0f, Halo * 0.65f));
				CappedRibbon(Sink, Laser, 0.0f, Corona, Palette.m_Corona.WithMultipliedAlpha((Prism ? 0.34f : 0.56f) * GlowAlpha), 4, std::min(7.0f, Corona * 0.6f));
			}

			CappedRibbon(Sink, Laser, Laser.m_SpineRadius * 0.25f, Laser.m_SpineRadius * 1.45f, Palette.m_HotCore.WithMultipliedAlpha((0.48f + 0.38f * Glow) * Brightness), 4);
			StyleEmission(Sink, Laser);

			if(IsWeapon(Laser.m_Type) && Glow > 0.05f && Laser.m_Length > 24.0f)
			{
				constexpr float MUZZLE_INSET = 16.0f;
				const float Radius = std::min(MUZZLE_INSET, (7.0f + 6.0f * Glow) * Settings.m_Size);
				RadialGlow(Sink, Laser.m_From + Laser.m_Direction * MUZZLE_INSET, Radius, Palette.m_Corona.WithMultipliedAlpha(0.32f * Glow * Settings.m_Opacity * Laser.m_FreshKick));
			}
		}

		void EndpointEmission(const SQuadSink &Sink, const SLaser &Laser)
		{
			const auto &Settings = Laser.m_Settings;
			const auto &Palette = Laser.m_Palette;
			const float Glow = Settings.m_Glow;
			const float GlowOpacity = Glow * Settings.m_Opacity;
			const vec2 Pos = Laser.m_Pos;
			switch(Laser.m_Type)
			{
			case LASERTYPE_DOOR:
				if(Glow > 0.02f)
				{
					RadialGlow(Sink, Pos, 14.0f + 10.0f * Glow, Palette.m_Halo.WithMultipliedAlpha(0.34f * GlowOpacity));
					const ColorRGBA Edge = Palette.m_Corona.WithMultipliedAlpha(0.55f * GlowOpacity);
					const float Inner = 8.5f - (1.0f + 0.75f * Glow);
					const float Outer = 8.5f + (1.0f + 0.75f * Glow);
					Rectangle(Sink, Pos, -Outer, -Outer, Outer, -Inner, Edge);
					Rectangle(Sink, Pos, -Outer, Inner, Outer, Outer, Edge);
					Rectangle(Sink, Pos, -Outer, -Inner, -Inner, Inner, Edge);
					Rectangle(Sink, Pos, Inner, -Inner, Outer, Inner, Edge);
				}
				Rectangle(Sink, Pos, -4.0f, -4.0f, 4.0f, 4.0f, Palette.m_HotCore.WithMultipliedAlpha(0.28f * Settings.m_Opacity));
				break;
			case LASERTYPE_DRAGGER:
				if(Glow > 0.02f)
					RadialGlow(Sink, Laser.m_From, 15.0f + 10.0f * Glow, Palette.m_Halo.WithMultipliedAlpha(0.36f * GlowOpacity));
				break;
			case LASERTYPE_FREEZE:
				if(Glow > 0.02f)
				{
					const float Pulsation = Laser.m_FreezePulsation;
					const float StarScale = Pulsation * (0.7f + 0.4f * Glow);
					RadialGlow(Sink, Pos, 14.0f + 10.0f * Glow * Pulsation * 0.85f, Palette.m_Halo.WithMultipliedAlpha(0.38f * GlowOpacity));
					DiamondStar(Sink, Pos, 13.0f * StarScale, 10.0f * StarScale, 1.6f, angle(Laser.m_Direction) + pi * 0.25f, Palette.m_HotCore.WithMultipliedAlpha(0.42f * GlowOpacity), 2);
				}
				break;
			default:
			{
				const float Opacity = Settings.m_Opacity * Laser.m_Brightness;
				if(Glow > 0.01f)
					RadialGlow(Sink, Pos, (11.0f + 14.0f * Glow) * Laser.m_ImpactScale, Palette.m_Halo.WithMultipliedAlpha(0.56f * Glow * Opacity));

				const bool Plasma = Settings.m_Style == EStyle::PLASMA;
				const float StarLength = (Settings.m_Style == EStyle::PRISM ? 11.0f : 13.0f + 7.0f * Glow) * Laser.m_ImpactScale;
				DiamondStar(Sink, Pos, StarLength, StarLength * 0.72f, 1.45f * Settings.m_Size,
					angle(Laser.m_Direction) + (Plasma ? static_cast<float>(std::fmod(Laser.m_Time * 4.0, 2.0 * pi)) : pi * 0.25f),
					Palette.m_HotCore.WithMultipliedAlpha((0.45f + 0.45f * Glow) * Opacity), Plasma ? 3 : 2);

				const bool Fresh = Laser.m_TicksBody < 3.2f;
				if(Settings.m_Style == EStyle::PULSE && (Fresh || Settings.m_PulseAmplitude > 0.15f))
				{
					const float T = Fresh ? Laser.m_TicksBody / 3.2f : static_cast<float>(std::fmod(std::abs(Laser.m_Time) * 1.5 * Settings.m_PulseSpeed, 1.0));
					const float Alpha = Squared(1.0f - T) * (Fresh ? 0.65f : 0.35f * Settings.m_PulseAmplitude);
					Ring(Sink, Pos, (5.0f + 15.0f * T) * Settings.m_Size, std::max(1.0f, (2.2f - 1.4f * T) * Settings.m_Size),
						Palette.m_Corona.WithMultipliedAlpha(Alpha * Settings.m_Opacity));
				}
				break;
			}
			}
		}
	}

	bool CanMatchPredictedWeapon(int NetObjType, const void *pData)
	{
		// FindMatch 不读取 EntityEx，只有原始 DDNet 武器激光可能返回 CLaser。
		// 机关匹配即使命中也不能用于武器去重，省去逐束遍历同类实体链表。
		return NetObjType == NETOBJTYPE_DDNETLASER && IsWeapon(static_cast<const CNetObj_DDNetLaser *>(pData)->m_Type);
	}

	SOpticalPalette DeriveOpticalPalette(ColorRGBA Outer, ColorRGBA Inner)
	{
		const float OuterMax = std::max({Outer.r, Outer.g, Outer.b});
		const float InnerMax = std::max({Inner.r, Inner.g, Inner.b});
		const ColorRGBA LiftedInner = InnerMax < 0.78f ? LiftToLuminous(Inner, 0.92f, 0.12f) : Inner;
		ColorRGBA Halo;
		if(OuterMax >= 0.78f)
			Halo = LiftToLuminous(Outer, 0.94f, 0.10f);
		else if(Chroma(Outer) > 0.055f)
			Halo = MixColor(LiftToLuminous(Outer, 0.90f, 0.22f), LiftedInner, std::clamp((Chroma(Inner) - 0.10f) * 1.1f, 0.0f, 0.42f), Outer.a);
		else
			Halo = LiftToLuminous(Inner, 0.90f, 0.18f).WithAlpha(Outer.a);

		return {
			Outer,
			Inner,
			Halo,
			MixColor(Halo, LiftedInner, 0.50f, mix(Outer.a, Inner.a, 0.50f)),
			MixColor(LiftedInner, WHITE, 0.62f, Inner.a),
			MixColor(Halo, WHITE, 0.32f, Outer.a),
			OuterMax < 0.45f,
		};
	}

	std::optional<SLaser> PrepareLaser(const SBeam &Beam, float TicksBody, int TickSpeed, float VisibleFraction, SSettings Settings)
	{
		const auto &[From, Pos, Outer, Inner, TicksHead, Type, Length] = Beam;
		if(!std::isfinite(Length) || !IsFinite(Outer) || !IsFinite(Inner) ||
			!std::isfinite(TicksBody) || !std::isfinite(TicksHead) || !std::isfinite(VisibleFraction) ||
			!std::isfinite(Settings.m_Glow) || !std::isfinite(Settings.m_Size) || !std::isfinite(Settings.m_Opacity) ||
			!std::isfinite(Settings.m_PulseSpeed) || !std::isfinite(Settings.m_PulseAmplitude))
			return std::nullopt;

		Settings.m_Glow = std::clamp(Settings.m_Glow, 0.0f, 1.0f);
		Settings.m_Size = std::clamp(Settings.m_Size, 0.5f, 2.0f);
		Settings.m_Opacity = std::clamp(Settings.m_Opacity, 0.0f, 1.0f);
		Settings.m_PulseSpeed = std::clamp(Settings.m_PulseSpeed, 0.1f, 3.0f);
		Settings.m_PulseAmplitude = std::clamp(Settings.m_PulseAmplitude, 0.0f, 1.0f);
		TicksBody = std::max(TicksBody, 0.0f);
		VisibleFraction = std::clamp(VisibleFraction, 0.0f, 1.0f);
		const vec2 Direction = Length > MIN_LENGTH ? (Pos - From) / Length : vec2(1, 0);
		const double Time = TicksHead / std::max(1.0, static_cast<double>(TickSpeed));
		const float Breath = 0.5f + 0.5f * static_cast<float>(std::sin(Time * 2.0 * pi * Settings.m_PulseSpeed));
		const float WidthScale = VisibleFraction * Settings.m_Size * (1.0f + Settings.m_PulseAmplitude * 0.06f * (Breath - 0.5f));
		const bool Prism = Settings.m_Style == EStyle::PRISM;
		const float FreshKick = IsWeapon(Type) && TicksBody < 1.6f ? 1.0f + 0.30f * Squared(1.0f - TicksBody / 1.6f) : 1.0f;
		const float ImpactScale = Settings.m_Size * (TicksBody < 1.8f ? 1.0f + 0.45f * Squared(1.0f - TicksBody / 1.8f) : 1.0f);
		return SLaser{
			From,
			Pos,
			Direction,
			Perpendicular(Direction),
			Length,
			VisibleFraction,
			TicksBody,
			Type == LASERTYPE_FREEZE ? FreezePulsation(TicksHead) : 1.0f,
			Time,
			std::max(0.8f, (Prism ? 5.6f : 6.0f) * WidthScale),
			std::max(0.5f, (Prism ? 3.4f : 3.8f) * WidthScale),
			std::max(0.35f, (Prism ? 1.55f : 1.95f) * VisibleFraction * Settings.m_Size * (1.0f + 0.08f * Settings.m_PulseAmplitude * Breath)),
			1.0f - Settings.m_PulseAmplitude * 0.14f + Settings.m_PulseAmplitude * 0.22f * Breath,
			FreshKick,
			ImpactScale,
			Type,
			Settings,
			DeriveOpticalPalette(Outer, Inner),
		};
	}

	SPlasmaArc BuildPlasmaArc(const SLaser &Laser, int Strand)
	{
		SPlasmaArc Arc;
		if(Laser.m_Length < 12.0f || Strand < 0 || Strand > 1)
			return Arc;

		const int Segments = static_cast<int>(std::clamp(std::round(Laser.m_Length / 20.0f), 6.0f, static_cast<float>(Arc.m_aPoints.size() - 1)));
		Arc.m_Count = Segments + 1;
		Arc.m_aPoints[0] = Laser.m_From;
		Arc.m_aPoints[Segments] = Laser.m_Pos;
		const uint32_t Seed = (static_cast<uint32_t>(Laser.m_Type) + 1u) * 997u + WrapU32(std::floor(Laser.m_From.x * 0.1 + 0.5)) * 31u + Strand * 53u;
		const double Phase = Laser.m_Time * (3.6 * Laser.m_Settings.m_PulseSpeed);
		const float Amp = std::max(0.08f, Laser.m_Settings.m_PulseAmplitude);
		const float Jitter = Laser.m_OuterRadius * (1.25f + 1.05f * Amp) * (Strand == 0 ? 1.0f : 0.72f);
		const vec2 Delta = Laser.m_Pos - Laser.m_From;
		for(int i = 1; i < Segments; ++i)
		{
			const float T = static_cast<float>(i) / Segments;
			const float Envelope = std::pow(std::sin(T * pi), 0.75f);
			const float Noise = ValueNoise(T * 7.5 + Phase * (Strand == 0 ? 1.0 : -1.25), Seed);
			const float Wave = static_cast<float>(std::sin(T * pi * (3.0 + Strand * 2.0) - Phase * 1.45 * (Strand == 0 ? 1.0 : -1.0))) * 0.42f;
			Arc.m_aPoints[i] = Laser.m_From + Delta * T + Laser.m_Normal * ((Noise * 0.72f + Wave) * Jitter * Envelope);
		}
		return Arc;
	}

	float FreezePulsation(float TicksHead)
	{
		return 6.0f / 5.0f + 0.1f * std::sin(TicksHead / 2.0f);
	}

	void BuildLaserPass(const SLaser &Laser, EPass Pass, const SQuadSink &Sink)
	{
		if(Laser.m_Settings.m_Opacity <= 0.0f)
			return;
		const bool HasBody = Laser.m_Length > MIN_LENGTH && Laser.m_VisibleFraction > 0.001f;
		if(Pass == EPass::NORMAL)
		{
			if(!HasBody)
				return;
			const auto &Palette = Laser.m_Palette;
			const float OuterSolid = std::max(0.0f, Laser.m_OuterRadius - std::max(0.7f, Laser.m_OuterRadius * 0.30f));
			const float InnerSolid = std::max(0.0f, Laser.m_InnerRadius - std::max(0.5f, Laser.m_InnerRadius * 0.36f));
			CappedRibbon(Sink, Laser, OuterSolid, Laser.m_OuterRadius,
				Palette.m_BodyOuter.WithMultipliedAlpha((Palette.m_OuterIsDark ? 0.86f : 0.72f) * Laser.m_Settings.m_Opacity), 6);
			CappedRibbon(Sink, Laser, InnerSolid, Laser.m_InnerRadius, Palette.m_BodyInner.WithMultipliedAlpha(0.94f * Laser.m_Settings.m_Opacity), 4);
		}
		else
		{
			if(HasBody)
				BeamEmission(Sink, Laser);
			EndpointEmission(Sink, Laser);
		}
	}

	void DrawLaserPass(IGraphics &Graphics, const SLaser &Laser, EPass Pass)
	{
		if(Pass == EPass::NORMAL)
			Graphics.BlendNormal();
		else
			Graphics.BlendAdditive();
		Graphics.TextureClear();
		Graphics.QuadsBegin();
		CLaserQuadBatch Batch(Graphics);
		BuildLaserPass(Laser, Pass, {&Batch, [](void *pContext, const SQuad &Quad) {
						     static_cast<CLaserQuadBatch *>(pContext)->Add(Quad);
					     }});
		Batch.Finish();
		Graphics.QuadsEnd();
	}

	void DrawRoundCaps(IGraphics &Graphics, vec2 From, vec2 Pos, float Radius, ColorRGBA Color)
	{
		constexpr int SEGMENTS = 16;
		// 对齐 DrawCircle 的采样角和顶点顺序，末点也保留原始 2π 的浮点结果。
		static const auto s_aDirections = [] {
			std::array<vec2, SEGMENTS + 1> aDirections;
			constexpr float Step = 2 * pi / SEGMENTS;
			for(int i = 0; i <= SEGMENTS; ++i)
				aDirections[i] = direction(i * Step);
			return aDirections;
		}();

		// 同色两端共用径向偏移，先起点后终点，每个自由四边形覆盖两个扇区。
		std::array<IGraphics::CFreeformItem, SEGMENTS> aCaps;
		vec2 Previous = s_aDirections.front() * Radius;
		for(int i = 0; i < SEGMENTS / 2; ++i)
		{
			const vec2 Middle = s_aDirections[2 * i + 1] * Radius;
			const vec2 Next = s_aDirections[2 * i + 2] * Radius;
			aCaps[i] = {From, From + Previous, From + Next, From + Middle};
			aCaps[SEGMENTS / 2 + i] = {Pos, Pos + Previous, Pos + Next, Pos + Middle};
			Previous = Next;
		}
		Graphics.SetColor(Color);
		Graphics.QuadsDrawFreeform(aCaps.data(), SEGMENTS);
	}

	void DrawDraggerHead(IGraphics &Graphics, int ContainerIndex, int PulleyOffset, vec2 From, bool DrawPulley, float TicksHead, ColorRGBA OuterColor, ColorRGBA InnerColor)
	{
		// 滑轮在三个光球之前绘制。光球公转按度数计算，自转沿用弧度。
		std::array<IGraphics::SRenderSpriteInfo, 4> aSprites;
		aSprites[0] = {From, 1.0f, 0.0f};
		for(int Orb = 0; Orb < 3; ++Orb)
		{
			const vec2 Offset = rotate(vec2(10.0f, 0.0f), Orb * 120.0f + TicksHead);
			aSprites[Orb + 1] = {From + Offset, 0.75f, TicksHead + Orb * pi * 2.0f / 3.0f};
		}

		const int First = DrawPulley ? 0 : 1;
		const int Count = static_cast<int>(aSprites.size()) - First;
		Graphics.SetColor(OuterColor);
		Graphics.RenderQuadContainerAsSpriteMultiple(ContainerIndex, PulleyOffset, Count, aSprites.data() + First);
		aSprites[0].m_Scale = 4.0f / 5.0f;
		for(size_t i = 1; i < aSprites.size(); ++i)
			aSprites[i].m_Scale = 0.75f - 1.0f / 5.0f;
		Graphics.SetColor(InnerColor);
		Graphics.RenderQuadContainerAsSpriteMultiple(ContainerIndex, PulleyOffset, Count, aSprites.data() + First);
		Graphics.QuadsSetRotation(aSprites.back().m_Rotation);
	}
}
