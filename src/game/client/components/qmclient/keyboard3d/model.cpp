#include "model.h"

#include <engine/keys.h>
#include <engine/shared/localization.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace qm_keyboard3d
{
	namespace
	{
		constexpr float PI_F = 3.14159265f;

		GL_SColor ToGlColor(const ColorRGBA &Color)
		{
			return GL_SColor(
				static_cast<uint8_t>(std::clamp(Color.r, 0.0f, 1.0f) * 255.0f + 0.5f),
				static_cast<uint8_t>(std::clamp(Color.g, 0.0f, 1.0f) * 255.0f + 0.5f),
				static_cast<uint8_t>(std::clamp(Color.b, 0.0f, 1.0f) * 255.0f + 0.5f),
				static_cast<uint8_t>(std::clamp(Color.a, 0.0f, 1.0f) * 255.0f + 0.5f));
		}

		ColorRGBA ScaleColorRgb(const ColorRGBA &Color, float Factor)
		{
			return ColorRGBA(
				std::clamp(Color.r * Factor, 0.0f, 1.0f),
				std::clamp(Color.g * Factor, 0.0f, 1.0f),
				std::clamp(Color.b * Factor, 0.0f, 1.0f),
				Color.a);
		}

		void EmitTri(std::vector<GL_SVertex3D> &vOut, const vec3 &P0, const vec3 &N0, const vec2 &Uv0,
			const vec3 &P1, const vec3 &N1, const vec2 &Uv1,
			const vec3 &P2, const vec3 &N2, const vec2 &Uv2,
			const GL_SColor &Color, float KeyIndex)
		{
			vOut.push_back({P0, N0, Uv0, Color, KeyIndex});
			vOut.push_back({P1, N1, Uv1, Color, KeyIndex});
			vOut.push_back({P2, N2, Uv2, Color, KeyIndex});
		}

		void EmitBox(std::vector<GL_SVertex3D> &vOut, const vec3 &Center, const vec3 &Size, const ColorRGBA &Color, float KeyIndex = -1.0f)
		{
			const float Hx = Size.x * 0.5f;
			const float Hy = Size.y * 0.5f;
			const float Hz = Size.z * 0.5f;
			const GL_SColor Col = ToGlColor(Color);
			const struct
			{
				vec3 m_Normal;
				vec3 m_Right;
				vec3 m_Up;
				float m_HalfN;
				float m_HalfR;
				float m_HalfU;
			} aFaces[6] = {
				{vec3(0.0f, 0.0f, 1.0f), vec3(1.0f, 0.0f, 0.0f), vec3(0.0f, 1.0f, 0.0f), Hz, Hx, Hy},
				{vec3(0.0f, 0.0f, -1.0f), vec3(-1.0f, 0.0f, 0.0f), vec3(0.0f, 1.0f, 0.0f), Hz, Hx, Hy},
				{vec3(1.0f, 0.0f, 0.0f), vec3(0.0f, 0.0f, -1.0f), vec3(0.0f, 1.0f, 0.0f), Hx, Hz, Hy},
				{vec3(-1.0f, 0.0f, 0.0f), vec3(0.0f, 0.0f, 1.0f), vec3(0.0f, 1.0f, 0.0f), Hx, Hz, Hy},
				{vec3(0.0f, 1.0f, 0.0f), vec3(1.0f, 0.0f, 0.0f), vec3(0.0f, 0.0f, -1.0f), Hy, Hx, Hz},
				{vec3(0.0f, -1.0f, 0.0f), vec3(1.0f, 0.0f, 0.0f), vec3(0.0f, 0.0f, 1.0f), Hy, Hx, Hz},
			};
			for(const auto &Face : aFaces)
			{
				const vec3 FC = Center + Face.m_Normal * Face.m_HalfN;
				const vec3 P0 = FC - Face.m_Right * Face.m_HalfR - Face.m_Up * Face.m_HalfU;
				const vec3 P1 = FC + Face.m_Right * Face.m_HalfR - Face.m_Up * Face.m_HalfU;
				const vec3 P2 = FC + Face.m_Right * Face.m_HalfR + Face.m_Up * Face.m_HalfU;
				const vec3 P3 = FC - Face.m_Right * Face.m_HalfR + Face.m_Up * Face.m_HalfU;
				EmitTri(vOut, P0, Face.m_Normal, vec2(0.0f, 0.0f), P1, Face.m_Normal, vec2(1.0f, 0.0f), P2, Face.m_Normal, vec2(1.0f, 1.0f), Col, KeyIndex);
				EmitTri(vOut, P0, Face.m_Normal, vec2(0.0f, 0.0f), P2, Face.m_Normal, vec2(1.0f, 1.0f), P3, Face.m_Normal, vec2(0.0f, 1.0f), Col, KeyIndex);
			}
		}

		// 从 +Y 俯视沿逆时针采样圆角矩形外圈点，保证后续侧壁与顶底面三角绕向一致向外。
		std::vector<vec2> SampleRoundedRectRingXZ(float Width, float Depth, float Radius, int CornerSegs)
		{
			const float R = std::clamp(Radius, 0.0f, std::min(Width, Depth) * 0.48f);
			const float Hx = std::max(0.0f, Width * 0.5f - R);
			const float Hz = std::max(0.0f, Depth * 0.5f - R);
			std::vector<vec2> vPts;
			vPts.reserve(static_cast<size_t>(4 * (CornerSegs + 1)));
			const std::array<vec2, 4> aCenters = {
				vec2(Hx, -Hz),
				vec2(-Hx, -Hz),
				vec2(-Hx, Hz),
				vec2(Hx, Hz),
			};
			for(int Corner = 0; Corner < 4; ++Corner)
			{
				const float A0 = static_cast<float>(Corner) * (PI_F * 0.5f);
				const vec2 &Center = aCenters[Corner];
				for(int Seg = 0; Seg <= CornerSegs; ++Seg)
				{
					const float A = A0 + (static_cast<float>(Seg) / static_cast<float>(CornerSegs)) * (PI_F * 0.5f);
					vPts.emplace_back(Center.x + R * std::cos(A), Center.y - R * std::sin(A));
				}
			}
			return vPts;
		}

		void EmitClosedRoundedPrism(std::vector<GL_SVertex3D> &vOut, const vec3 &Center, float Width, float Depth, float Height, float Radius, float BevelSize, float BevelHeight, int CornerSegs, const ColorRGBA &Color, bool RainbowGradient = false)
		{
			struct SProfileRing
			{
				float m_W;
				float m_D;
				float m_R;
				float m_Y;
			};
			const float HalfH = Height * 0.5f;
			const float Bh = std::min(BevelHeight, HalfH * 0.45f);
			const float Bs = std::min(BevelSize, std::min(Width, Depth) * 0.15f);
			const std::array<SProfileRing, 4> aProfile = {{
				{Width - Bs * 2.0f, Depth - Bs * 2.0f, std::max(0.01f, Radius - Bs), -HalfH},
				{Width, Depth, Radius, -HalfH + Bh},
				{Width, Depth, Radius, HalfH - Bh},
				{Width - Bs * 2.0f, Depth - Bs * 2.0f, std::max(0.01f, Radius - Bs), HalfH},
			}};

			std::vector<std::vector<vec3>> vvRings(aProfile.size());
			for(size_t RingIdx = 0; RingIdx < aProfile.size(); ++RingIdx)
			{
				const auto vPts = SampleRoundedRectRingXZ(aProfile[RingIdx].m_W, aProfile[RingIdx].m_D, aProfile[RingIdx].m_R, CornerSegs);
				vvRings[RingIdx].reserve(vPts.size());
				for(const vec2 &Pt : vPts)
					vvRings[RingIdx].emplace_back(Center.x + Pt.x, Center.y + aProfile[RingIdx].m_Y, Center.z + Pt.y);
			}

			const size_t N = vvRings[0].size();
			const float InvW = 1.0f / std::max(0.01f, Width);
			const auto ColorAtPos = [&](const vec3 &P) -> GL_SColor {
				if(!RainbowGradient)
					return ToGlColor(Color);
				const float T = std::clamp((P.x - Center.x + Width * 0.5f) * InvW, 0.0f, 1.0f);
				return ToGlColor(SamplePastelRainbowColor(T));
			};

			// 侧面（三圈分段，自带上下倒角高光过渡）。
			for(size_t RingIdx = 0; RingIdx + 1 < vvRings.size(); ++RingIdx)
			{
				for(size_t i = 0; i < N; ++i)
				{
					const size_t Next = (i + 1) % N;
					const vec3 &A0 = vvRings[RingIdx][i];
					const vec3 &A1 = vvRings[RingIdx][Next];
					const vec3 &B0 = vvRings[RingIdx + 1][i];
					const vec3 &B1 = vvRings[RingIdx + 1][Next];
					vec3 RawN = cross(A1 - A0, B0 - A0);
					const float Len = length(RawN);
					const vec3 Nrm = Len > 1e-6f ? (RawN / Len) : vec3(0.0f, 1.0f, 0.0f);
					const GL_SColor C0 = ColorAtPos(A0);
					EmitTri(vOut, A0, Nrm, vec2(0.0f, 0.0f), A1, Nrm, vec2(1.0f, 0.0f), B0, Nrm, vec2(0.0f, 1.0f), C0, -1.0f);
					EmitTri(vOut, A1, Nrm, vec2(1.0f, 0.0f), B1, Nrm, vec2(1.0f, 1.0f), B0, Nrm, vec2(0.0f, 1.0f), C0, -1.0f);
				}
			}

			// 顶面与底面盖。
			const vec3 TopCenter(Center.x, Center.y + HalfH, Center.z);
			const vec3 BotCenter(Center.x, Center.y - HalfH, Center.z);
			const vec3 UpN(0.0f, 1.0f, 0.0f);
			const vec3 DownN(0.0f, -1.0f, 0.0f);
			for(size_t i = 0; i < N; ++i)
			{
				const size_t Next = (i + 1) % N;
				const vec3 &T0 = vvRings.back()[i];
				const vec3 &T1 = vvRings.back()[Next];
				EmitTri(vOut, TopCenter, UpN, vec2(0.5f, 0.5f), T0, UpN, vec2(0.0f, 0.0f), T1, UpN, vec2(1.0f, 0.0f), ColorAtPos(T0), -1.0f);

				const vec3 &D0 = vvRings.front()[i];
				const vec3 &D1 = vvRings.front()[Next];
				EmitTri(vOut, BotCenter, DownN, vec2(0.5f, 0.5f), D1, DownN, vec2(1.0f, 0.0f), D0, DownN, vec2(0.0f, 0.0f), ColorAtPos(D0), -1.0f);
			}
		}

		// 一体式 CNC 上盖框：带键盘内凹切槽，同步按相同角度段采样外框与内框以保证水密闭合。
		void EmitHollowFramePrism(std::vector<GL_SVertex3D> &vOut, const vec3 &Center, float OuterW, float OuterD, float InnerW, float InnerD, float YBottom, float YTop, float OuterRadius, float InnerRadius, int CornerSegs, const ColorRGBA &Color)
		{
			const auto vOuterPts = SampleRoundedRectRingXZ(OuterW, OuterD, OuterRadius, CornerSegs);
			const auto vInnerPts = SampleRoundedRectRingXZ(InnerW, InnerD, InnerRadius, CornerSegs);
			const size_t N = vOuterPts.size();
			const GL_SColor Col = ToGlColor(Color);
			const GL_SColor DarkerCol = ToGlColor(ScaleColorRgb(Color, 0.90f));

			const float Bevel = 0.028f;
			const float YBevelBottom = YTop - Bevel;
			const auto vOuterTopBevel = SampleRoundedRectRingXZ(OuterW - Bevel * 2.0f, OuterD - Bevel * 2.0f, std::max(0.01f, OuterRadius - Bevel), CornerSegs);
			const auto vInnerTopBevel = SampleRoundedRectRingXZ(InnerW + Bevel * 1.4f, InnerD + Bevel * 1.4f, std::max(0.01f, InnerRadius + Bevel * 0.5f), CornerSegs);

			const vec3 UpN(0.0f, 1.0f, 0.0f);
			const vec3 DownN(0.0f, -1.0f, 0.0f);

			for(size_t i = 0; i < N; ++i)
			{
				const size_t Next = (i + 1) % N;

				// 外直壁
				const vec3 OL0(Center.x + vOuterPts[i].x, YBottom, Center.z + vOuterPts[i].y);
				const vec3 OL1(Center.x + vOuterPts[Next].x, YBottom, Center.z + vOuterPts[Next].y);
				const vec3 OM0(Center.x + vOuterPts[i].x, YBevelBottom, Center.z + vOuterPts[i].y);
				const vec3 OM1(Center.x + vOuterPts[Next].x, YBevelBottom, Center.z + vOuterPts[Next].y);
				{
					vec3 RawN = cross(OL1 - OL0, OM0 - OL0);
					const float L = length(RawN);
					const vec3 Nrm = L > 1e-6f ? (RawN / L) : vec3(0.0f, 0.0f, 1.0f);
					EmitTri(vOut, OL0, Nrm, vec2(0.0f, 0.0f), OL1, Nrm, vec2(1.0f, 0.0f), OM0, Nrm, vec2(0.0f, 1.0f), Col, -1.0f);
					EmitTri(vOut, OL1, Nrm, vec2(1.0f, 0.0f), OM1, Nrm, vec2(1.0f, 1.0f), OM0, Nrm, vec2(0.0f, 1.0f), Col, -1.0f);
				}

				// 外顶边斜倒角
				const vec3 OT0(Center.x + vOuterTopBevel[i].x, YTop, Center.z + vOuterTopBevel[i].y);
				const vec3 OT1(Center.x + vOuterTopBevel[Next].x, YTop, Center.z + vOuterTopBevel[Next].y);
				{
					vec3 RawN = cross(OM1 - OM0, OT0 - OM0);
					const float L = length(RawN);
					const vec3 Nrm = L > 1e-6f ? (RawN / L) : UpN;
					EmitTri(vOut, OM0, Nrm, vec2(0.0f, 0.0f), OM1, Nrm, vec2(1.0f, 0.0f), OT0, Nrm, vec2(0.0f, 1.0f), Col, -1.0f);
					EmitTri(vOut, OM1, Nrm, vec2(1.0f, 0.0f), OT1, Nrm, vec2(1.0f, 1.0f), OT0, Nrm, vec2(0.0f, 1.0f), Col, -1.0f);
				}

				// 内切槽顶边斜倒角
				const vec3 IT0(Center.x + vInnerTopBevel[i].x, YTop, Center.z + vInnerTopBevel[i].y);
				const vec3 IT1(Center.x + vInnerTopBevel[Next].x, YTop, Center.z + vInnerTopBevel[Next].y);
				const vec3 IM0(Center.x + vInnerPts[i].x, YBevelBottom, Center.z + vInnerPts[i].y);
				const vec3 IM1(Center.x + vInnerPts[Next].x, YBevelBottom, Center.z + vInnerPts[Next].y);
				{
					vec3 RawN = cross(IT0 - IM0, IM1 - IM0);
					const float L = length(RawN);
					const vec3 Nrm = L > 1e-6f ? (RawN / L) : UpN;
					EmitTri(vOut, IM0, Nrm, vec2(0.0f, 0.0f), IT0, Nrm, vec2(0.0f, 1.0f), IM1, Nrm, vec2(1.0f, 0.0f), DarkerCol, -1.0f);
					EmitTri(vOut, IM1, Nrm, vec2(1.0f, 0.0f), IT0, Nrm, vec2(0.0f, 1.0f), IT1, Nrm, vec2(1.0f, 1.0f), DarkerCol, -1.0f);
				}

				// 内框壁面（朝向内槽中心）
				const vec3 IL0(Center.x + vInnerPts[i].x, YBottom, Center.z + vInnerPts[i].y);
				const vec3 IL1(Center.x + vInnerPts[Next].x, YBottom, Center.z + vInnerPts[Next].y);
				{
					vec3 RawN = cross(IM0 - IL0, IL1 - IL0);
					const float L = length(RawN);
					const vec3 Nrm = L > 1e-6f ? (RawN / L) : vec3(0.0f, 0.0f, -1.0f);
					EmitTri(vOut, IL0, Nrm, vec2(0.0f, 0.0f), IM0, Nrm, vec2(0.0f, 1.0f), IL1, Nrm, vec2(1.0f, 0.0f), DarkerCol, -1.0f);
					EmitTri(vOut, IL1, Nrm, vec2(1.0f, 0.0f), IM0, Nrm, vec2(0.0f, 1.0f), IM1, Nrm, vec2(1.0f, 1.0f), DarkerCol, -1.0f);
				}

				// 上表面环带（内圆角顶边 -> 外圆角顶边）
				EmitTri(vOut, IT0, UpN, vec2(0.0f, 0.0f), OT0, UpN, vec2(0.0f, 1.0f), IT1, UpN, vec2(1.0f, 0.0f), Col, -1.0f);
				EmitTri(vOut, OT0, UpN, vec2(0.0f, 1.0f), OT1, UpN, vec2(1.0f, 1.0f), IT1, UpN, vec2(1.0f, 0.0f), Col, -1.0f);

				// 下表面环带
				EmitTri(vOut, OL0, DownN, vec2(0.0f, 0.0f), IL0, DownN, vec2(0.0f, 1.0f), IL1, DownN, vec2(1.0f, 0.0f), DarkerCol, -1.0f);
				EmitTri(vOut, OL0, DownN, vec2(0.0f, 0.0f), IL1, DownN, vec2(1.0f, 0.0f), OL1, DownN, vec2(1.0f, 1.0f), DarkerCol, -1.0f);
			}
		}

		void EmitCylinderY(std::vector<GL_SVertex3D> &vOut, const vec3 &Center, float RadiusTop, float RadiusBottom, float Height, int Sides, bool Fluted, const ColorRGBA &Color)
		{
			const float HalfH = Height * 0.5f;
			const GL_SColor Col = ToGlColor(Color);
			const int Steps = Fluted ? Sides * 2 : Sides;
			std::vector<vec2> vPts(Steps);
			for(int i = 0; i < Steps; ++i)
			{
				const float A = (static_cast<float>(i) / static_cast<float>(Steps)) * (PI_F * 2.0f);
				const float RScale = (Fluted && (i % 2) != 0) ? 0.935f : 1.0f;
				vPts[i] = vec2(std::cos(A) * RScale, -std::sin(A) * RScale);
			}
			const vec3 TopC(Center.x, Center.y + HalfH, Center.z);
			const vec3 BotC(Center.x, Center.y - HalfH, Center.z);
			for(int i = 0; i < Steps; ++i)
			{
				const int Next = (i + 1) % Steps;
				const vec3 B0(Center.x + vPts[i].x * RadiusBottom, Center.y - HalfH, Center.z + vPts[i].y * RadiusBottom);
				const vec3 B1(Center.x + vPts[Next].x * RadiusBottom, Center.y - HalfH, Center.z + vPts[Next].y * RadiusBottom);
				const vec3 T0(Center.x + vPts[i].x * RadiusTop, Center.y + HalfH, Center.z + vPts[i].y * RadiusTop);
				const vec3 T1(Center.x + vPts[Next].x * RadiusTop, Center.y + HalfH, Center.z + vPts[Next].y * RadiusTop);
				vec3 RawN = cross(B1 - B0, T0 - B0);
				const float Len = length(RawN);
				const vec3 Nrm = Len > 1e-6f ? (RawN / Len) : vec3(1.0f, 0.0f, 0.0f);
				EmitTri(vOut, B0, Nrm, vec2(0.0f, 0.0f), B1, Nrm, vec2(1.0f, 0.0f), T0, Nrm, vec2(0.0f, 1.0f), Col, -1.0f);
				EmitTri(vOut, B1, Nrm, vec2(1.0f, 0.0f), T1, Nrm, vec2(1.0f, 1.0f), T0, Nrm, vec2(0.0f, 1.0f), Col, -1.0f);

				EmitTri(vOut, TopC, vec3(0.0f, 1.0f, 0.0f), vec2(0.5f, 0.5f), T0, vec3(0.0f, 1.0f, 0.0f), vec2(0.0f, 0.0f), T1, vec3(0.0f, 1.0f, 0.0f), vec2(1.0f, 0.0f), Col, -1.0f);
				EmitTri(vOut, BotC, vec3(0.0f, -1.0f, 0.0f), vec2(0.5f, 0.5f), B1, vec3(0.0f, -1.0f, 0.0f), vec2(1.0f, 0.0f), B0, vec3(0.0f, -1.0f, 0.0f), vec2(0.0f, 0.0f), Col, -1.0f);
			}
		}

		// 从 wuqiexuanzhao/Keyboards 的 4 环注塑裙边 + 同心内凹指腹槽水密网格，含解析光滑法线与图集平面 UV。
		void AppendSculptedKeycap(
			std::vector<GL_SVertex3D> &vSkirtOut,
			std::vector<GL_SVertex3D> &vTopOut,
			const vec3 &BasePos,
			float Width,
			float Depth,
			float Height,
			int RowProfile,
			const ColorRGBA &CapColor,
			int KeyIndex,
			float U0,
			float V0,
			float U1,
			float V1)
		{
			constexpr int CornerSegs = 3;
			const float TiltSlope = RowProfile == 1 ? 0.045f : (RowProfile == 2 ? 0.025f : (RowProfile == 3 ? 0.0f : -0.02f));
			const float TopShrinkX = std::min(0.115f, Width * 0.14f);
			const float TopShrinkZ = std::min(0.125f, Depth * 0.16f);
			const float TopW = std::max(0.16f, Width - TopShrinkX);
			const float TopD = std::max(0.16f, Depth - TopShrinkZ);
			constexpr float TopCornerR = 0.044f;

			struct SRingDef
			{
				float m_W;
				float m_D;
				float m_R;
				float m_Y;
				float m_SlopeScale;
			};
			const std::array<SRingDef, 4> aRingDefs = {{
				{Width, Depth, 0.042f, 0.0f, 0.0f},
				{Width - TopShrinkX * 0.42f, Depth - TopShrinkZ * 0.42f, 0.048f, Height * 0.56f, 0.40f},
				{TopW + 0.022f, TopD + 0.022f, 0.052f, Height * 0.90f, 0.92f},
				{TopW, TopD, TopCornerR, Height, 1.0f},
			}};

			std::vector<std::vector<vec3>> vvRings(aRingDefs.size());
			for(size_t R = 0; R < aRingDefs.size(); ++R)
			{
				const auto vPts = SampleRoundedRectRingXZ(aRingDefs[R].m_W, aRingDefs[R].m_D, aRingDefs[R].m_R, CornerSegs);
				vvRings[R].reserve(vPts.size());
				const float HalfD = std::max(0.01f, aRingDefs[R].m_D * 0.5f);
				for(const vec2 &Pt : vPts)
				{
					const float ZTilt = (-Pt.y / HalfD) * TiltSlope * aRingDefs[R].m_SlopeScale;
					vvRings[R].emplace_back(BasePos.x + Pt.x, BasePos.y + aRingDefs[R].m_Y + ZTilt, BasePos.z + Pt.y);
				}
			}

			const size_t RingLen = vvRings[0].size();
			const float KeyIndexF = static_cast<float>(KeyIndex);
			const GL_SColor SkirtColor = ToGlColor(ScaleColorRgb(CapColor, 0.90f));
			const GL_SColor TopBaseColor(255, 255, 255, 255);

			// 侧面裙边（略压暗形成自然自遮蔽质感）
			for(size_t R = 0; R + 1 < vvRings.size(); ++R)
			{
				for(size_t i = 0; i < RingLen; ++i)
				{
					const size_t Next = (i + 1) % RingLen;
					const vec3 &A0 = vvRings[R][i];
					const vec3 &A1 = vvRings[R][Next];
					const vec3 &B0 = vvRings[R + 1][i];
					const vec3 &B1 = vvRings[R + 1][Next];
					vec3 RawN = cross(A1 - A0, B0 - A0);
					const float Len = length(RawN);
					const vec3 Nrm = Len > 1e-6f ? (RawN / Len) : vec3(0.0f, 1.0f, 0.0f);
					EmitTri(vSkirtOut, A0, Nrm, vec2(0.0f, 0.0f), A1, Nrm, vec2(1.0f, 0.0f), B0, Nrm, vec2(0.0f, 1.0f), SkirtColor, KeyIndexF);
					EmitTri(vSkirtOut, A1, Nrm, vec2(1.0f, 0.0f), B1, Nrm, vec2(1.0f, 1.0f), B0, Nrm, vec2(0.0f, 1.0f), SkirtColor, KeyIndexF);
				}
			}

			// 顶面同心圆角指腹凹槽：最外圈与第 4 圈裙边顶点严格对齐，实现 100% 水密零裂缝。
			constexpr std::array<float, 4> aDishScales = {1.0f, 0.84f, 0.62f, 0.36f};
			const float HalfTopW = TopW * 0.5f;
			const float HalfTopD = TopD * 0.5f;
			const float InvHalfW = 1.0f / std::max(0.05f, HalfTopW);
			const float InvHalfD = 1.0f / std::max(0.05f, HalfTopD);
			constexpr float DishDepth = 0.018f;

			struct SDishVertex
			{
				vec3 m_Pos;
				vec3 m_Normal;
				vec2 m_Uv;
			};

			const auto MakeDishVertex = [&](float X, float Z, float ScaleFactor) -> SDishVertex {
				const float Nx = std::clamp(X * InvHalfW, -1.0f, 1.0f);
				const float Nz = std::clamp(Z * InvHalfD, -1.0f, 1.0f);
				const float Scoop = ScaleFactor >= 0.999f ? 0.0f : (1.0f - Nx * Nx) * (1.0f - Nz * Nz) * 0.022f;
				const float ZTilt = (-Z / std::max(0.001f, HalfTopD)) * TiltSlope;
				const float Y = Height + ZTilt - Scoop;

				// 精确解析法线，消除宽键/大键中心扇面 X 形折痕。
				const float DyDx = 2.0f * Nx * InvHalfW * (1.0f - Nz * Nz) * DishDepth;
				const float DyDz = -TiltSlope * InvHalfD + 2.0f * Nz * InvHalfD * (1.0f - Nx * Nx) * DishDepth;
				const vec3 Nrm = normalize(vec3(-DyDx, 1.0f, -DyDz));

				// 内缩 1.5% 图集单元格边界，杜绝相邻键位双线性滤波溢色。
				const float ULocal = (X + HalfTopW) / std::max(0.01f, TopW);
				const float VLocal = (Z + HalfTopD) / std::max(0.01f, TopD);
				const float U = U0 + (ULocal * 0.97f + 0.015f) * (U1 - U0);
				const float V = V0 + (VLocal * 0.97f + 0.015f) * (V1 - V0);
				return {BasePos + vec3(X, Y, Z), Nrm, vec2(U, V)};
			};

			std::vector<std::vector<SDishVertex>> vvDishRings(aDishScales.size());
			for(size_t R = 0; R < aDishScales.size(); ++R)
			{
				const float S = aDishScales[R];
				const auto vPts = SampleRoundedRectRingXZ(TopW * S, TopD * S, TopCornerR * S, CornerSegs);
				vvDishRings[R].reserve(vPts.size());
				for(const vec2 &Pt : vPts)
					vvDishRings[R].push_back(MakeDishVertex(Pt.x, Pt.y, S));
			}

			for(size_t R = 0; R + 1 < vvDishRings.size(); ++R)
			{
				for(size_t i = 0; i < RingLen; ++i)
				{
					const size_t Next = (i + 1) % RingLen;
					const auto &O0 = vvDishRings[R][i];
					const auto &O1 = vvDishRings[R][Next];
					const auto &I0 = vvDishRings[R + 1][i];
					const auto &I1 = vvDishRings[R + 1][Next];
					EmitTri(vTopOut, I0.m_Pos, I0.m_Normal, I0.m_Uv, O0.m_Pos, O0.m_Normal, O0.m_Uv, I1.m_Pos, I1.m_Normal, I1.m_Uv, TopBaseColor, KeyIndexF);
					EmitTri(vTopOut, O0.m_Pos, O0.m_Normal, O0.m_Uv, O1.m_Pos, O1.m_Normal, O1.m_Uv, I1.m_Pos, I1.m_Normal, I1.m_Uv, TopBaseColor, KeyIndexF);
				}
			}

			const SDishVertex CenterV = MakeDishVertex(0.0f, 0.0f, 0.0f);
			const auto &InnerRing = vvDishRings.back();
			for(size_t i = 0; i < RingLen; ++i)
			{
				const size_t Next = (i + 1) % RingLen;
				const auto &I0 = InnerRing[i];
				const auto &I1 = InnerRing[Next];
				EmitTri(vTopOut, CenterV.m_Pos, CenterV.m_Normal, CenterV.m_Uv, I0.m_Pos, I0.m_Normal, I0.m_Uv, I1.m_Pos, I1.m_Normal, I1.m_Uv, TopBaseColor, KeyIndexF);
			}
		}

		void AppendRgbHaloOctagon(std::vector<GL_SVertex3D> &vOut, const vec3 &Center, float HalfW, float HalfD, int KeyIndex)
		{
			constexpr int Segments = 12;
			const float KeyIndexF = static_cast<float>(KeyIndex);
			const vec3 UpN(0.0f, 1.0f, 0.0f);
			// RGB 发光垫基色置零：消除高光/环境漫反射冲刷，只由着色器叠加纯净 uKeyColor[KeyIndex] 发光并按 alpha 径向衰减。
			const GL_SColor InnerColor(0, 0, 0, 225);
			const GL_SColor OuterColor(0, 0, 0, 0);
			for(int i = 0; i < Segments; ++i)
			{
				const float A0 = (static_cast<float>(i) / static_cast<float>(Segments)) * (PI_F * 2.0f);
				const float A1 = (static_cast<float>(i + 1) / static_cast<float>(Segments)) * (PI_F * 2.0f);
				const vec3 P0(Center.x + HalfW * std::cos(A0), Center.y, Center.z - HalfD * std::sin(A0));
				const vec3 P1(Center.x + HalfW * std::cos(A1), Center.y, Center.z - HalfD * std::sin(A1));
				EmitTri(vOut, Center, UpN, vec2(0.5f, 0.5f), P0, UpN, vec2(0.0f, 0.0f), P1, UpN, vec2(1.0f, 0.0f), InnerColor, KeyIndexF);
				vOut[vOut.size() - 2].m_Color = OuterColor;
				vOut[vOut.size() - 1].m_Color = OuterColor;
			}
		}

		void AppendMainAlphas(std::vector<SKeyDef> &vKeys, float RowOffsetY)
		{
			const float R1 = RowOffsetY;
			const float R2 = RowOffsetY + 1.0f;
			const float R3 = RowOffsetY + 2.0f;
			const float R4 = RowOffsetY + 3.0f;

			const struct
			{
				const char *m_pCode;
				const char *m_pLabel;
				const char *m_pSub;
				int m_DdnetKey;
				float m_W;
				EKeyCategory m_Category;
			} aNumRow[] = {
				{"Backquote", "`", "~", KEY_GRAVE, 1.0f, EKeyCategory::MODIFIER},
				{"Digit1", "1", "!", KEY_1, 1.0f, EKeyCategory::ALPHA},
				{"Digit2", "2", "@", KEY_2, 1.0f, EKeyCategory::ALPHA},
				{"Digit3", "3", "#", KEY_3, 1.0f, EKeyCategory::ALPHA},
				{"Digit4", "4", "$", KEY_4, 1.0f, EKeyCategory::ALPHA},
				{"Digit5", "5", "%", KEY_5, 1.0f, EKeyCategory::ALPHA},
				{"Digit6", "6", "^", KEY_6, 1.0f, EKeyCategory::ALPHA},
				{"Digit7", "7", "&", KEY_7, 1.0f, EKeyCategory::ALPHA},
				{"Digit8", "8", "*", KEY_8, 1.0f, EKeyCategory::ALPHA},
				{"Digit9", "9", "(", KEY_9, 1.0f, EKeyCategory::ALPHA},
				{"Digit0", "0", ")", KEY_0, 1.0f, EKeyCategory::ALPHA},
				{"Minus", "-", "_", KEY_MINUS, 1.0f, EKeyCategory::ALPHA},
				{"Equal", "=", "+", KEY_EQUALS, 1.0f, EKeyCategory::ALPHA},
				{"Backspace", "BKSP", "", KEY_BACKSPACE, 2.0f, EKeyCategory::MODIFIER},
			};
			float Cx = 0.0f;
			for(const auto &K : aNumRow)
			{
				vKeys.push_back({K.m_pCode, K.m_pLabel, K.m_pSub, K.m_DdnetKey, Cx, R1, K.m_W, 1.0f, 1, K.m_Category, false});
				Cx += K.m_W;
			}

			const struct
			{
				const char *m_pCode;
				const char *m_pLabel;
				const char *m_pSub;
				int m_DdnetKey;
				float m_W;
				EKeyCategory m_Category;
			} aQwertyRow[] = {
				{"Tab", "TAB", "", KEY_TAB, 1.5f, EKeyCategory::MODIFIER},
				{"KeyQ", "Q", "", KEY_Q, 1.0f, EKeyCategory::ALPHA},
				{"KeyW", "W", "", KEY_W, 1.0f, EKeyCategory::ALPHA},
				{"KeyE", "E", "", KEY_E, 1.0f, EKeyCategory::ALPHA},
				{"KeyR", "R", "", KEY_R, 1.0f, EKeyCategory::ALPHA},
				{"KeyT", "T", "", KEY_T, 1.0f, EKeyCategory::ALPHA},
				{"KeyY", "Y", "", KEY_Y, 1.0f, EKeyCategory::ALPHA},
				{"KeyU", "U", "", KEY_U, 1.0f, EKeyCategory::ALPHA},
				{"KeyI", "I", "", KEY_I, 1.0f, EKeyCategory::ALPHA},
				{"KeyO", "O", "", KEY_O, 1.0f, EKeyCategory::ALPHA},
				{"KeyP", "P", "", KEY_P, 1.0f, EKeyCategory::ALPHA},
				{"BracketLeft", "[", "{", KEY_LEFTBRACKET, 1.0f, EKeyCategory::ALPHA},
				{"BracketRight", "]", "}", KEY_RIGHTBRACKET, 1.0f, EKeyCategory::ALPHA},
				{"Backslash", "\\", "|", KEY_BACKSLASH, 1.5f, EKeyCategory::MODIFIER},
			};
			Cx = 0.0f;
			for(const auto &K : aQwertyRow)
			{
				vKeys.push_back({K.m_pCode, K.m_pLabel, K.m_pSub, K.m_DdnetKey, Cx, R2, K.m_W, 1.0f, 2, K.m_Category, false});
				Cx += K.m_W;
			}

			const struct
			{
				const char *m_pCode;
				const char *m_pLabel;
				const char *m_pSub;
				int m_DdnetKey;
				float m_W;
				EKeyCategory m_Category;
				bool m_Homing;
			} aHomeRow[] = {
				{"CapsLock", "CAPS", "", KEY_CAPSLOCK, 1.75f, EKeyCategory::MODIFIER, false},
				{"KeyA", "A", "", KEY_A, 1.0f, EKeyCategory::ALPHA, false},
				{"KeyS", "S", "", KEY_S, 1.0f, EKeyCategory::ALPHA, false},
				{"KeyD", "D", "", KEY_D, 1.0f, EKeyCategory::ALPHA, false},
				{"KeyF", "F", "", KEY_F, 1.0f, EKeyCategory::ALPHA, true},
				{"KeyG", "G", "", KEY_G, 1.0f, EKeyCategory::ALPHA, false},
				{"KeyH", "H", "", KEY_H, 1.0f, EKeyCategory::ALPHA, false},
				{"KeyJ", "J", "", KEY_J, 1.0f, EKeyCategory::ALPHA, true},
				{"KeyK", "K", "", KEY_K, 1.0f, EKeyCategory::ALPHA, false},
				{"KeyL", "L", "", KEY_L, 1.0f, EKeyCategory::ALPHA, false},
				{"Semicolon", ";", ":", KEY_SEMICOLON, 1.0f, EKeyCategory::ALPHA, false},
				{"Quote", "'", "\"", KEY_APOSTROPHE, 1.0f, EKeyCategory::ALPHA, false},
				{"Enter", "ENTER", "", KEY_RETURN, 2.25f, EKeyCategory::ACCENT, false},
			};
			Cx = 0.0f;
			for(const auto &K : aHomeRow)
			{
				vKeys.push_back({K.m_pCode, K.m_pLabel, K.m_pSub, K.m_DdnetKey, Cx, R3, K.m_W, 1.0f, 3, K.m_Category, K.m_Homing});
				Cx += K.m_W;
			}

			const struct
			{
				const char *m_pCode;
				const char *m_pLabel;
				const char *m_pSub;
				int m_DdnetKey;
				float m_W;
				EKeyCategory m_Category;
			} aShiftRow[] = {
				{"ShiftLeft", "SHIFT", "", KEY_LSHIFT, 2.25f, EKeyCategory::MODIFIER},
				{"KeyZ", "Z", "", KEY_Z, 1.0f, EKeyCategory::ALPHA},
				{"KeyX", "X", "", KEY_X, 1.0f, EKeyCategory::ALPHA},
				{"KeyC", "C", "", KEY_C, 1.0f, EKeyCategory::ALPHA},
				{"KeyV", "V", "", KEY_V, 1.0f, EKeyCategory::ALPHA},
				{"KeyB", "B", "", KEY_B, 1.0f, EKeyCategory::ALPHA},
				{"KeyN", "N", "", KEY_N, 1.0f, EKeyCategory::ALPHA},
				{"KeyM", "M", "", KEY_M, 1.0f, EKeyCategory::ALPHA},
				{"Comma", ",", "<", KEY_COMMA, 1.0f, EKeyCategory::ALPHA},
				{"Period", ".", ">", KEY_PERIOD, 1.0f, EKeyCategory::ALPHA},
				{"Slash", "/", "?", KEY_SLASH, 1.0f, EKeyCategory::ALPHA},
			};
			Cx = 0.0f;
			for(const auto &K : aShiftRow)
			{
				vKeys.push_back({K.m_pCode, K.m_pLabel, K.m_pSub, K.m_DdnetKey, Cx, R4, K.m_W, 1.0f, 4, K.m_Category, false});
				Cx += K.m_W;
			}
		}

		void AppendNumpadCluster(std::vector<SKeyDef> &vKeys, float OffsetX, float OffsetY)
		{
			vKeys.push_back({"NumLock", "NUM", "", KEY_NUMLOCKCLEAR, OffsetX, OffsetY, 1.0f, 1.0f, 1, EKeyCategory::MODIFIER, false});
			vKeys.push_back({"NumpadDivide", "/", "", KEY_KP_DIVIDE, OffsetX + 1.0f, OffsetY, 1.0f, 1.0f, 1, EKeyCategory::MODIFIER, false});
			vKeys.push_back({"NumpadMultiply", "*", "", KEY_KP_MULTIPLY, OffsetX + 2.0f, OffsetY, 1.0f, 1.0f, 1, EKeyCategory::MODIFIER, false});
			vKeys.push_back({"NumpadSubtract", "-", "", KEY_KP_MINUS, OffsetX + 3.0f, OffsetY, 1.0f, 1.0f, 1, EKeyCategory::MODIFIER, false});

			vKeys.push_back({"Numpad7", "7", "HOME", KEY_KP_7, OffsetX, OffsetY + 1.0f, 1.0f, 1.0f, 2, EKeyCategory::ALPHA, false});
			vKeys.push_back({"Numpad8", "8", "\xE2\x86\x91", KEY_KP_8, OffsetX + 1.0f, OffsetY + 1.0f, 1.0f, 1.0f, 2, EKeyCategory::ALPHA, false});
			vKeys.push_back({"Numpad9", "9", "PGUP", KEY_KP_9, OffsetX + 2.0f, OffsetY + 1.0f, 1.0f, 1.0f, 2, EKeyCategory::ALPHA, false});
			vKeys.push_back({"NumpadAdd", "+", "", KEY_KP_PLUS, OffsetX + 3.0f, OffsetY + 1.0f, 1.0f, 2.0f, 2, EKeyCategory::MODIFIER, false});

			vKeys.push_back({"Numpad4", "4", "\xE2\x86\x90", KEY_KP_4, OffsetX, OffsetY + 2.0f, 1.0f, 1.0f, 3, EKeyCategory::ALPHA, false});
			vKeys.push_back({"Numpad5", "5", "", KEY_KP_5, OffsetX + 1.0f, OffsetY + 2.0f, 1.0f, 1.0f, 3, EKeyCategory::ALPHA, true});
			vKeys.push_back({"Numpad6", "6", "\xE2\x86\x92", KEY_KP_6, OffsetX + 2.0f, OffsetY + 2.0f, 1.0f, 1.0f, 3, EKeyCategory::ALPHA, false});

			vKeys.push_back({"Numpad1", "1", "END", KEY_KP_1, OffsetX, OffsetY + 3.0f, 1.0f, 1.0f, 4, EKeyCategory::ALPHA, false});
			vKeys.push_back({"Numpad2", "2", "\xE2\x86\x93", KEY_KP_2, OffsetX + 1.0f, OffsetY + 3.0f, 1.0f, 1.0f, 4, EKeyCategory::ALPHA, false});
			vKeys.push_back({"Numpad3", "3", "PGDN", KEY_KP_3, OffsetX + 2.0f, OffsetY + 3.0f, 1.0f, 1.0f, 4, EKeyCategory::ALPHA, false});
			vKeys.push_back({"NumpadEnter", "ENT", "", KEY_KP_ENTER, OffsetX + 3.0f, OffsetY + 3.0f, 1.0f, 2.0f, 4, EKeyCategory::ACCENT, false});

			vKeys.push_back({"Numpad0", "0", "INS", KEY_KP_0, OffsetX, OffsetY + 4.0f, 2.0f, 1.0f, 4, EKeyCategory::ALPHA, false});
			vKeys.push_back({"NumpadDecimal", ".", "DEL", KEY_KP_PERIOD, OffsetX + 2.0f, OffsetY + 4.0f, 1.0f, 1.0f, 4, EKeyCategory::ALPHA, false});
		}

		SKeyboardModelSpec BuildCompact60Spec()
		{
			SKeyboardModelSpec Spec;
			Spec.m_Id = EKeyboardModelId::COMPACT_60;
			Spec.m_pLabel = Localizable("60% Compact");
			Spec.m_pShortLabel = Localizable("60%");
			Spec.m_TiltDegrees = 6.0f;
			Spec.m_CasePaddingX = 0.42f;
			Spec.m_CasePaddingY = 0.42f;
			AppendMainAlphas(Spec.m_vKeys, 0.0f);
			if(!Spec.m_vKeys.empty())
			{
				Spec.m_vKeys[0].m_Code = "Escape";
				Spec.m_vKeys[0].m_Label = "ESC";
				Spec.m_vKeys[0].m_SubLabel.clear();
				Spec.m_vKeys[0].m_DdnetKey = KEY_ESCAPE;
				Spec.m_vKeys[0].m_Category = EKeyCategory::ACCENT;
			}
			Spec.m_vKeys.push_back({"ShiftRight", "SHIFT", "", KEY_RSHIFT, 12.25f, 3.0f, 2.75f, 1.0f, 4, EKeyCategory::MODIFIER, false});
			const struct
			{
				const char *m_pCode;
				const char *m_pLabel;
				int m_DdnetKey;
				float m_W;
				EKeyCategory m_Category;
			} aBottom[] = {
				{"ControlLeft", "CTRL", KEY_LCTRL, 1.25f, EKeyCategory::MODIFIER},
				{"MetaLeft", "WIN", KEY_LGUI, 1.25f, EKeyCategory::MODIFIER},
				{"AltLeft", "ALT", KEY_LALT, 1.25f, EKeyCategory::MODIFIER},
				{"Space", "SPACE", KEY_SPACE, 6.25f, EKeyCategory::ALPHA},
				{"AltRight", "ALT", KEY_RALT, 1.25f, EKeyCategory::MODIFIER},
				{"Fn", "FN", KEY_UNKNOWN, 1.25f, EKeyCategory::MODIFIER},
				{"ControlRight", "CTRL", KEY_RCTRL, 2.5f, EKeyCategory::MODIFIER},
			};
			float Cx = 0.0f;
			for(const auto &K : aBottom)
			{
				Spec.m_vKeys.push_back({K.m_pCode, K.m_pLabel, "", K.m_DdnetKey, Cx, 4.0f, K.m_W, 1.0f, 4, K.m_Category, false});
				Cx += K.m_W;
			}
			return Spec;
		}

		SKeyboardModelSpec BuildPro75Spec()
		{
			SKeyboardModelSpec Spec;
			Spec.m_Id = EKeyboardModelId::PRO_75;
			Spec.m_pLabel = Localizable("75% Rotary Knob");
			Spec.m_pShortLabel = Localizable("75%");
			Spec.m_TiltDegrees = 6.5f;
			Spec.m_CasePaddingX = 0.48f;
			Spec.m_CasePaddingY = 0.45f;
			Spec.m_HasRotaryKnob = true;
			Spec.m_KnobPos = vec2(15.75f, 0.5f);
			Spec.m_HasOledBar = true;
			Spec.m_OledPosWidth = vec3(15.75f, 1.05f, 0.85f);

			Spec.m_vKeys.push_back({"Escape", "ESC", "", KEY_ESCAPE, 0.0f, 0.0f, 1.0f, 1.0f, 1, EKeyCategory::ACCENT, false});
			for(int i = 1; i <= 12; ++i)
			{
				const float Gap = i <= 4 ? 0.25f : (i <= 8 ? 0.5f : 0.75f);
				char aCode[8], aLabel[8];
				str_format(aCode, sizeof(aCode), "F%d", i);
				str_format(aLabel, sizeof(aLabel), "F%d", i);
				Spec.m_vKeys.push_back({aCode, aLabel, "", KEY_F1 + (i - 1), static_cast<float>(i) + Gap, 0.0f, 1.0f, 1.0f, 1, EKeyCategory::FUNCTION, false});
			}
			Spec.m_vKeys.push_back({"Delete", "DEL", "", KEY_DELETE, 14.0f, 0.0f, 1.0f, 1.0f, 1, EKeyCategory::NAV, false});
			AppendMainAlphas(Spec.m_vKeys, 1.25f);
			Spec.m_vKeys.push_back({"ShiftRight", "SHIFT", "", KEY_RSHIFT, 12.25f, 4.25f, 1.75f, 1.0f, 4, EKeyCategory::MODIFIER, false});
			Spec.m_vKeys.push_back({"ArrowUp", "\xE2\x86\x91", "", KEY_UP, 14.0f, 4.25f, 1.0f, 1.0f, 4, EKeyCategory::NAV, false});
			Spec.m_vKeys.push_back({"End", "END", "", KEY_END, 15.25f, 4.25f, 1.0f, 1.0f, 4, EKeyCategory::NAV, false});

			Spec.m_vKeys.push_back({"Home", "HOME", "", KEY_HOME, 15.25f, 1.25f, 1.0f, 1.0f, 1, EKeyCategory::NAV, false});
			Spec.m_vKeys.push_back({"PageUp", "PGUP", "", KEY_PAGEUP, 15.25f, 2.25f, 1.0f, 1.0f, 2, EKeyCategory::NAV, false});
			Spec.m_vKeys.push_back({"PageDown", "PGDN", "", KEY_PAGEDOWN, 15.25f, 3.25f, 1.0f, 1.0f, 3, EKeyCategory::NAV, false});

			const struct
			{
				const char *m_pCode;
				const char *m_pLabel;
				int m_DdnetKey;
				float m_W;
			} aBottom[] = {
				{"ControlLeft", "CTRL", KEY_LCTRL, 1.25f},
				{"MetaLeft", "WIN", KEY_LGUI, 1.25f},
				{"AltLeft", "ALT", KEY_LALT, 1.25f},
				{"Space", "SPACE", KEY_SPACE, 6.25f},
				{"AltRight", "ALT", KEY_RALT, 1.0f},
				{"Fn", "FN", KEY_UNKNOWN, 1.0f},
				{"ControlRight", "CTRL", KEY_RCTRL, 1.0f},
			};
			float Cx = 0.0f;
			for(const auto &K : aBottom)
			{
				Spec.m_vKeys.push_back({K.m_pCode, K.m_pLabel, "", K.m_DdnetKey, Cx, 5.25f, K.m_W, 1.0f, 4, K.m_DdnetKey == KEY_SPACE ? EKeyCategory::ALPHA : EKeyCategory::MODIFIER, false});
				Cx += K.m_W;
			}
			Spec.m_vKeys.push_back({"ArrowLeft", "\xE2\x86\x90", "", KEY_LEFT, 13.0f, 5.25f, 1.0f, 1.0f, 4, EKeyCategory::NAV, false});
			Spec.m_vKeys.push_back({"ArrowDown", "\xE2\x86\x93", "", KEY_DOWN, 14.0f, 5.25f, 1.0f, 1.0f, 4, EKeyCategory::NAV, false});
			Spec.m_vKeys.push_back({"ArrowRight", "\xE2\x86\x92", "", KEY_RIGHT, 15.0f, 5.25f, 1.0f, 1.0f, 4, EKeyCategory::NAV, false});
			return Spec;
		}

		SKeyboardModelSpec BuildTkl80Spec()
		{
			SKeyboardModelSpec Spec;
			Spec.m_Id = EKeyboardModelId::TKL_80;
			Spec.m_pLabel = Localizable("80% TKL");
			Spec.m_pShortLabel = Localizable("80%");
			Spec.m_TiltDegrees = 7.0f;
			Spec.m_CasePaddingX = 0.50f;
			Spec.m_CasePaddingY = 0.48f;

			Spec.m_vKeys.push_back({"Escape", "ESC", "", KEY_ESCAPE, 0.0f, 0.0f, 1.0f, 1.0f, 1, EKeyCategory::ACCENT, false});
			for(int i = 1; i <= 12; ++i)
			{
				const float BaseOffset = i <= 4 ? 1.0f : (i <= 8 ? 1.5f : 2.0f);
				char aCode[8], aLabel[8];
				str_format(aCode, sizeof(aCode), "F%d", i);
				str_format(aLabel, sizeof(aLabel), "F%d", i);
				Spec.m_vKeys.push_back({aCode, aLabel, "", KEY_F1 + (i - 1), BaseOffset + static_cast<float>(i), 0.0f, 1.0f, 1.0f, 1, EKeyCategory::FUNCTION, false});
			}
			Spec.m_vKeys.push_back({"PrintScreen", "PRT", "", KEY_PRINTSCREEN, 15.5f, 0.0f, 1.0f, 1.0f, 1, EKeyCategory::NAV, false});
			Spec.m_vKeys.push_back({"ScrollLock", "SCR", "", KEY_SCROLLLOCK, 16.5f, 0.0f, 1.0f, 1.0f, 1, EKeyCategory::NAV, false});
			Spec.m_vKeys.push_back({"Pause", "PAU", "", KEY_PAUSE, 17.5f, 0.0f, 1.0f, 1.0f, 1, EKeyCategory::NAV, false});

			AppendMainAlphas(Spec.m_vKeys, 1.35f);
			Spec.m_vKeys.push_back({"ShiftRight", "SHIFT", "", KEY_RSHIFT, 12.25f, 4.35f, 2.75f, 1.0f, 4, EKeyCategory::MODIFIER, false});

			const struct
			{
				const char *m_pCode;
				const char *m_pLabel;
				int m_DdnetKey;
				float m_W;
			} aBottom[] = {
				{"ControlLeft", "CTRL", KEY_LCTRL, 1.25f},
				{"MetaLeft", "WIN", KEY_LGUI, 1.25f},
				{"AltLeft", "ALT", KEY_LALT, 1.25f},
				{"Space", "SPACE", KEY_SPACE, 6.25f},
				{"AltRight", "ALT", KEY_RALT, 1.25f},
				{"Fn", "FN", KEY_UNKNOWN, 1.25f},
				{"ControlRight", "CTRL", KEY_RCTRL, 2.5f},
			};
			float Cx = 0.0f;
			for(const auto &K : aBottom)
			{
				Spec.m_vKeys.push_back({K.m_pCode, K.m_pLabel, "", K.m_DdnetKey, Cx, 5.35f, K.m_W, 1.0f, 4, K.m_DdnetKey == KEY_SPACE ? EKeyCategory::ALPHA : EKeyCategory::MODIFIER, false});
				Cx += K.m_W;
			}

			Spec.m_vKeys.push_back({"Insert", "INS", "", KEY_INSERT, 15.5f, 1.35f, 1.0f, 1.0f, 1, EKeyCategory::NAV, false});
			Spec.m_vKeys.push_back({"Home", "HOME", "", KEY_HOME, 16.5f, 1.35f, 1.0f, 1.0f, 1, EKeyCategory::NAV, false});
			Spec.m_vKeys.push_back({"PageUp", "PGUP", "", KEY_PAGEUP, 17.5f, 1.35f, 1.0f, 1.0f, 1, EKeyCategory::NAV, false});
			Spec.m_vKeys.push_back({"Delete", "DEL", "", KEY_DELETE, 15.5f, 2.35f, 1.0f, 1.0f, 2, EKeyCategory::NAV, false});
			Spec.m_vKeys.push_back({"End", "END", "", KEY_END, 16.5f, 2.35f, 1.0f, 1.0f, 2, EKeyCategory::NAV, false});
			Spec.m_vKeys.push_back({"PageDown", "PGDN", "", KEY_PAGEDOWN, 17.5f, 2.35f, 1.0f, 1.0f, 2, EKeyCategory::NAV, false});

			Spec.m_vKeys.push_back({"ArrowUp", "\xE2\x86\x91", "", KEY_UP, 16.5f, 4.35f, 1.0f, 1.0f, 4, EKeyCategory::ACCENT, false});
			Spec.m_vKeys.push_back({"ArrowLeft", "\xE2\x86\x90", "", KEY_LEFT, 15.5f, 5.35f, 1.0f, 1.0f, 4, EKeyCategory::ACCENT, false});
			Spec.m_vKeys.push_back({"ArrowDown", "\xE2\x86\x93", "", KEY_DOWN, 16.5f, 5.35f, 1.0f, 1.0f, 4, EKeyCategory::ACCENT, false});
			Spec.m_vKeys.push_back({"ArrowRight", "\xE2\x86\x92", "", KEY_RIGHT, 17.5f, 5.35f, 1.0f, 1.0f, 4, EKeyCategory::ACCENT, false});
			return Spec;
		}

		SKeyboardModelSpec BuildFull104Spec()
		{
			SKeyboardModelSpec Spec = BuildTkl80Spec();
			Spec.m_Id = EKeyboardModelId::FULL_104;
			Spec.m_pLabel = Localizable("100% Full Size");
			Spec.m_pShortLabel = Localizable("100%");
			Spec.m_TiltDegrees = 6.5f;
			Spec.m_CasePaddingX = 0.52f;
			Spec.m_CasePaddingY = 0.48f;
			AppendNumpadCluster(Spec.m_vKeys, 19.0f, 1.35f);
			return Spec;
		}

		SKeyboardModelSpec BuildNumpad21Spec()
		{
			SKeyboardModelSpec Spec;
			Spec.m_Id = EKeyboardModelId::NUMPAD_21;
			Spec.m_pLabel = Localizable("20-Key Numpad");
			Spec.m_pShortLabel = Localizable("Numpad");
			Spec.m_TiltDegrees = 7.0f;
			Spec.m_CasePaddingX = 0.55f;
			Spec.m_CasePaddingY = 0.50f;
			Spec.m_HasRotaryKnob = true;
			Spec.m_KnobPos = vec2(3.5f, 0.5f);
			Spec.m_HasOledBar = true;
			Spec.m_OledPosWidth = vec3(3.5f, 1.0f, 0.85f);

			Spec.m_vKeys.push_back({"Escape", "ESC", "", KEY_ESCAPE, 0.0f, 0.0f, 1.0f, 1.0f, 1, EKeyCategory::ACCENT, false});
			Spec.m_vKeys.push_back({"Tab", "TAB", "", KEY_TAB, 1.0f, 0.0f, 1.0f, 1.0f, 1, EKeyCategory::FUNCTION, false});
			Spec.m_vKeys.push_back({"Backspace", "BKSP", "", KEY_BACKSPACE, 2.0f, 0.0f, 1.0f, 1.0f, 1, EKeyCategory::FUNCTION, false});
			AppendNumpadCluster(Spec.m_vKeys, 0.0f, 1.2f);
			return Spec;
		}

		SKeyboardModelSpec BuildKeypadLeftSpec()
		{
			SKeyboardModelSpec Spec;
			Spec.m_Id = EKeyboardModelId::KEYPAD_LEFT;
			Spec.m_pLabel = Localizable("Left FPS Keypad");
			Spec.m_pShortLabel = Localizable("Keypad");
			Spec.m_TiltDegrees = 8.0f;
			Spec.m_HasWristRest = true;
			Spec.m_CasePaddingX = 0.55f;
			Spec.m_CasePaddingY = 0.48f;

			Spec.m_vKeys = {
				{"Escape", "ESC", "", KEY_ESCAPE, 0.0f, 0.0f, 1.0f, 1.0f, 1, EKeyCategory::ACCENT, false},
				{"F1", "F1", "", KEY_F1, 1.25f, 0.0f, 1.0f, 1.0f, 1, EKeyCategory::FUNCTION, false},
				{"F2", "F2", "", KEY_F2, 2.25f, 0.0f, 1.0f, 1.0f, 1, EKeyCategory::FUNCTION, false},
				{"F3", "F3", "", KEY_F3, 3.25f, 0.0f, 1.0f, 1.0f, 1, EKeyCategory::FUNCTION, false},
				{"F4", "F4", "", KEY_F4, 4.25f, 0.0f, 1.0f, 1.0f, 1, EKeyCategory::FUNCTION, false},
				{"F5", "F5", "", KEY_F5, 5.25f, 0.0f, 1.0f, 1.0f, 1, EKeyCategory::FUNCTION, false},

				{"Backquote", "`", "~", KEY_GRAVE, 0.0f, 1.2f, 1.0f, 1.0f, 1, EKeyCategory::MODIFIER, false},
				{"Digit1", "1", "!", KEY_1, 1.0f, 1.2f, 1.0f, 1.0f, 1, EKeyCategory::ALPHA, false},
				{"Digit2", "2", "@", KEY_2, 2.0f, 1.2f, 1.0f, 1.0f, 1, EKeyCategory::ALPHA, false},
				{"Digit3", "3", "#", KEY_3, 3.0f, 1.2f, 1.0f, 1.0f, 1, EKeyCategory::ALPHA, false},
				{"Digit4", "4", "$", KEY_4, 4.0f, 1.2f, 1.0f, 1.0f, 1, EKeyCategory::ALPHA, false},
				{"Digit5", "5", "%", KEY_5, 5.0f, 1.2f, 1.25f, 1.0f, 1, EKeyCategory::ALPHA, false},

				{"Tab", "TAB", "", KEY_TAB, 0.0f, 2.2f, 1.25f, 1.0f, 2, EKeyCategory::MODIFIER, false},
				{"KeyQ", "Q", "", KEY_Q, 1.25f, 2.2f, 1.0f, 1.0f, 2, EKeyCategory::ALPHA, false},
				{"KeyW", "W", "", KEY_W, 2.25f, 2.2f, 1.0f, 1.0f, 2, EKeyCategory::ACCENT, false},
				{"KeyE", "E", "", KEY_E, 3.25f, 2.2f, 1.0f, 1.0f, 2, EKeyCategory::ALPHA, false},
				{"KeyR", "R", "", KEY_R, 4.25f, 2.2f, 1.0f, 1.0f, 2, EKeyCategory::ALPHA, false},
				{"KeyT", "T", "", KEY_T, 5.25f, 2.2f, 1.0f, 1.0f, 2, EKeyCategory::ALPHA, false},

				{"CapsLock", "CAPS", "", KEY_CAPSLOCK, 0.0f, 3.2f, 1.25f, 1.0f, 3, EKeyCategory::MODIFIER, false},
				{"KeyA", "A", "", KEY_A, 1.25f, 3.2f, 1.0f, 1.0f, 3, EKeyCategory::ACCENT, false},
				{"KeyS", "S", "", KEY_S, 2.25f, 3.2f, 1.0f, 1.0f, 3, EKeyCategory::ACCENT, false},
				{"KeyD", "D", "", KEY_D, 3.25f, 3.2f, 1.0f, 1.0f, 3, EKeyCategory::ACCENT, false},
				{"KeyF", "F", "", KEY_F, 4.25f, 3.2f, 1.0f, 1.0f, 3, EKeyCategory::ALPHA, true},
				{"KeyG", "G", "", KEY_G, 5.25f, 3.2f, 1.0f, 1.0f, 3, EKeyCategory::ALPHA, false},

				{"ShiftLeft", "SHIFT", "", KEY_LSHIFT, 0.0f, 4.2f, 1.5f, 1.0f, 4, EKeyCategory::MODIFIER, false},
				{"KeyZ", "Z", "", KEY_Z, 1.5f, 4.2f, 1.0f, 1.0f, 4, EKeyCategory::ALPHA, false},
				{"KeyX", "X", "", KEY_X, 2.5f, 4.2f, 1.0f, 1.0f, 4, EKeyCategory::ALPHA, false},
				{"KeyC", "C", "", KEY_C, 3.5f, 4.2f, 1.0f, 1.0f, 4, EKeyCategory::ALPHA, false},
				{"KeyV", "V", "", KEY_V, 4.5f, 4.2f, 1.0f, 1.0f, 4, EKeyCategory::ALPHA, false},
				{"KeyB", "B", "", KEY_B, 5.5f, 4.2f, 0.75f, 1.0f, 4, EKeyCategory::ALPHA, false},

				{"ControlLeft", "CTRL", "", KEY_LCTRL, 0.0f, 5.2f, 1.5f, 1.0f, 4, EKeyCategory::MODIFIER, false},
				{"AltLeft", "ALT", "", KEY_LALT, 1.5f, 5.2f, 1.5f, 1.0f, 4, EKeyCategory::MODIFIER, false},
				{"Space", "SPACE", "", KEY_SPACE, 3.25f, 5.2f, 3.0f, 1.0f, 4, EKeyCategory::ACCENT, false},
			};
			return Spec;
		}
	} // namespace

	ColorRGBA ColorFromHexRgb(uint32_t Hex, float Alpha)
	{
		return ColorRGBA(
			static_cast<float>((Hex >> 16) & 0xff) / 255.0f,
			static_cast<float>((Hex >> 8) & 0xff) / 255.0f,
			static_cast<float>(Hex & 0xff) / 255.0f,
			Alpha);
	}

	ColorRGBA SamplePastelRainbowColor(float T)
	{
		static const std::array<uint32_t, 6> s_aStops = {
			0xeea2bd, 0xf2b996, 0xece09b, 0xa0dec2, 0x99c8f2, 0xc5a8f0};
		const float Clamped = std::clamp(T, 0.0f, 1.0f);
		const float Scaled = Clamped * static_cast<float>(s_aStops.size() - 1);
		const size_t Idx = std::min(s_aStops.size() - 2, static_cast<size_t>(std::floor(Scaled)));
		const float Frac = Scaled - static_cast<float>(Idx);
		const ColorRGBA A = ColorFromHexRgb(s_aStops[Idx]);
		const ColorRGBA B = ColorFromHexRgb(s_aStops[Idx + 1]);
		return ColorRGBA(
			A.r + (B.r - A.r) * Frac,
			A.g + (B.g - A.g) * Frac,
			A.b + (B.b - A.b) * Frac,
			1.0f);
	}

	const SFinishPalette &FinishPaletteSpec(EMaterialFinishId Id)
	{
		static const std::array<SFinishPalette, static_cast<size_t>(EMaterialFinishId::NUM_FINISHES)> s_aPalettes = {{
			{EMaterialFinishId::OBSIDIAN, Localizable("Obsidian Black"), false, 0x1a1e26, 0x1a1e26, 0xb99345, 0x252a34, 0xdfe4ec, 0x1b1f28, 0xa6b1c2, 0xc2741a, 0xfff6eb, 0xe59524, 0xd95632, 0x13201a, 0xc9a04c, 0xffa63b},
			{EMaterialFinishId::TITANIUM, Localizable("Titanium Silver"), false, 0xa8b1be, 0xaab3c0, 0x2b323f, 0xd5dae2, 0x1e242e, 0x3a4252, 0xdce2ec, 0x2d66a8, 0xf0f6fc, 0x3b82f6, 0x3b82f6, 0x142130, 0xc4a45e, 0x7ab8ff},
			{EMaterialFinishId::RETRO, Localizable("Retro Beige"), false, 0xc9c1b2, 0xc8bfb0, 0x6f685d, 0xdcd5c7, 0x262421, 0xa69e8e, 0x24211e, 0xa63d29, 0xf7f3ea, 0xc25624, 0xa63d29, 0x1a3526, 0xb6934e, 0xffbe73},
			{EMaterialFinishId::TACTICAL, Localizable("Tactical Olive"), false, 0x3c463e, 0x343e36, 0x1f2421, 0x2e342f, 0xd2dbd0, 0x232824, 0x9ba999, 0xc9821e, 0x151814, 0xe59524, 0xc9821e, 0x19221b, 0xbf9744, 0xf2a538},
			{EMaterialFinishId::SAKURA_DOLL, Localizable("Sakura Pink"), false, 0xebafc2, 0xe6afc1, 0xdda7a0, 0xf4e8ec, 0x6e324b, 0xe5a8be, 0x592038, 0xd96f96, 0xfff6fa, 0xd94b82, 0xee8bb0, 0x2c1b26, 0xe4b09d, 0xff85b8},
			{EMaterialFinishId::SWEET_MACARON, Localizable("Cream Macaron"), false, 0xeed8d2, 0xe8ded7, 0xdcb4a2, 0xf3eae4, 0x5d3c4a, 0xdcb7cc, 0x4e2d45, 0xdf8b97, 0xfff8f7, 0xd85e7a, 0xe895a0, 0x291e24, 0xe2b79c, 0xffa6b8},
			{EMaterialFinishId::LILAC_DREAM, Localizable("Lilac Dream"), false, 0xc2b1df, 0xbdaed9, 0xc8bfd8, 0xebe6f5, 0x463466, 0xbfb0dd, 0x352454, 0xd67eb5, 0xfff6fc, 0x9a63db, 0xb788eb, 0x1e1930, 0xddd1e6, 0xc299ff},
			{EMaterialFinishId::PASTEL_RAINBOW, Localizable("Pastel Rainbow"), true, 0xf0a8c8, 0xe4e6ec, 0xd9dce6, 0xefe8f0, 0x312942, 0xe0d6eb, 0x2c223d, 0xe37ba8, 0xfff8fb, 0xd9468f, 0xee85c4, 0x201d2e, 0xe2d4cc, 0xffa6e8},
		}};
		const size_t Index = std::min(static_cast<size_t>(Id), s_aPalettes.size() - 1);
		return s_aPalettes[Index];
	}

	const char *LegendModeLabel(ELegendMode Mode)
	{
		switch(Mode)
		{
		case ELegendMode::STANDARD: return Localizable("Standard");
		case ELegendMode::DDNET_CFG: return Localizable("CFG");
		case ELegendMode::COMPACT: return Localizable("Compact");
		default: return "";
		}
	}

	void ResolveKeycapPaletteColors(const SKeyDef &Key, const SFinishPalette &Palette, float LayoutNormX, ColorRGBA &OutCapColor, ColorRGBA &OutLegendColor)
	{
		if(Palette.m_RainbowPastel)
		{
			if(Key.m_Category == EKeyCategory::ACCENT)
			{
				OutCapColor = ColorFromHexRgb(Palette.m_AccentCapHex);
				OutLegendColor = ColorFromHexRgb(Palette.m_AccentLegendHex);
			}
			else
			{
				OutCapColor = SamplePastelRainbowColor(LayoutNormX);
				OutLegendColor = ColorFromHexRgb(Palette.m_AlphaLegendHex);
			}
			return;
		}
		if(Key.m_Category == EKeyCategory::ACCENT)
		{
			OutCapColor = ColorFromHexRgb(Palette.m_AccentCapHex);
			OutLegendColor = ColorFromHexRgb(Palette.m_AccentLegendHex);
		}
		else if(Key.m_Category == EKeyCategory::MODIFIER || Key.m_Category == EKeyCategory::FUNCTION || Key.m_Category == EKeyCategory::NAV)
		{
			OutCapColor = ColorFromHexRgb(Palette.m_ModCapHex);
			OutLegendColor = ColorFromHexRgb(Palette.m_ModLegendHex);
		}
		else
		{
			OutCapColor = ColorFromHexRgb(Palette.m_AlphaCapHex);
			OutLegendColor = ColorFromHexRgb(Palette.m_AlphaLegendHex);
		}
	}

	SKeyboardModelSpec BuildKeyboardModelSpec(EKeyboardModelId Id)
	{
		switch(Id)
		{
		case EKeyboardModelId::COMPACT_60: return BuildCompact60Spec();
		case EKeyboardModelId::PRO_75: return BuildPro75Spec();
		case EKeyboardModelId::TKL_80: return BuildTkl80Spec();
		case EKeyboardModelId::FULL_104: return BuildFull104Spec();
		case EKeyboardModelId::NUMPAD_21: return BuildNumpad21Spec();
		case EKeyboardModelId::KEYPAD_LEFT: return BuildKeypadLeftSpec();
		default: return BuildPro75Spec();
		}
	}

	void BuildKeyboardGeometry(EKeyboardModelId ModelId, EMaterialFinishId FinishId, bool BacklightEnabled, SKeyboardGeometry &OutGeometry)
	{
		OutGeometry = {};
		OutGeometry.m_ModelId = ModelId;
		OutGeometry.m_FinishId = FinishId;

		const SKeyboardModelSpec Spec = BuildKeyboardModelSpec(ModelId);
		const SFinishPalette &Palette = FinishPaletteSpec(FinishId);
		OutGeometry.m_TiltRad = Spec.m_TiltDegrees * (PI_F / 180.0f);

		float MinX = 1e6f, MaxX = -1e6f, MinY = 1e6f, MaxY = -1e6f;
		for(const SKeyDef &K : Spec.m_vKeys)
		{
			MinX = std::min(MinX, K.m_X);
			MaxX = std::max(MaxX, K.m_X + K.m_W);
			MinY = std::min(MinY, K.m_Y);
			MaxY = std::max(MaxY, K.m_Y + K.m_H);
		}
		if(Spec.m_HasRotaryKnob)
			MaxX = std::max(MaxX, Spec.m_KnobPos.x + 0.5f);

		const float WidthU = std::max(1.0f, MaxX - MinX);
		const float DepthU = std::max(1.0f, MaxY - MinY);
		const float InnerW = WidthU * KEY_UNIT;
		const float InnerD = DepthU * KEY_UNIT;
		const float CaseW = InnerW + Spec.m_CasePaddingX * 2.0f;
		const float CaseD = InnerD + Spec.m_CasePaddingY * 2.0f;
		const float CaseH = CASE_HEIGHT;
		const float OriginX = -((MinX + MaxX) * 0.5f) * KEY_UNIT;
		const float OriginZ = -((MinY + MaxY) * 0.5f) * KEY_UNIT;

		const float EffectiveSpan = std::max(CaseW, CaseD * 1.65f);
		OutGeometry.m_DistScale = std::clamp(EffectiveSpan / 8.7f, 0.58f, 1.52f);

		const ColorRGBA CaseColor = ColorFromHexRgb(Palette.m_CaseColor);
		const ColorRGBA LowerCaseColor = ScaleColorRgb(CaseColor, 0.85f);
		const ColorRGBA PlateColor = ColorFromHexRgb(Palette.m_PlateColor);
		const ColorRGBA PcbColor = ColorFromHexRgb(Palette.m_PcbColor);
		const ColorRGBA BrassColor = ColorFromHexRgb(Palette.m_BrassColor);
		const ColorRGBA SwitchHousingColor = ColorFromHexRgb(0x1c2028);
		const ColorRGBA SwitchStemColor = ColorFromHexRgb(Palette.m_SwitchStemColor);
		const ColorRGBA RubberColor = ColorFromHexRgb(0x16181e);
		const ColorRGBA UsbMetalColor = ColorFromHexRgb(0x9aa3b2);
		const ColorRGBA DiffuserColor = BacklightEnabled ? ColorFromHexRgb(Palette.m_UnderglowHex) : ColorFromHexRgb(0x252a33);

		// 1A: 两段式 CNC 铝合金底壳（内缩悬浮底座）
		EmitClosedRoundedPrism(OutGeometry.m_vCaseVertices, vec3(0.0f, CaseH * 0.22f, 0.0f), CaseW - 0.10f, CaseD - 0.10f, CaseH * 0.44f, 0.20f, 0.036f, 0.032f, 4, LowerCaseColor);

		// 1B: 亚克力导光环带
		EmitClosedRoundedPrism(OutGeometry.m_vDiffuserVertices, vec3(0.0f, CaseH * 0.47f, 0.0f), CaseW - 0.03f, CaseD - 0.03f, 0.044f, 0.21f, 0.008f, 0.008f, 3, DiffuserColor, Palette.m_RainbowPastel && BacklightEnabled);

		// 1C: 一体式无接缝上盖边框（内含键区沉孔与倒角）
		const float BezelDepth = 0.29f;
		EmitHollowFramePrism(OutGeometry.m_vCaseVertices, vec3(0.0f, 0.0f, 0.0f), CaseW, CaseD, InnerW + 0.06f, InnerD + 0.06f, CaseH * 0.50f, CaseH * 0.50f + BezelDepth, 0.22f, 0.06f, 4, CaseColor);

		// 1D: 底部防滑橡胶脚垫
		const std::array<vec2, 4> aFootPos = {
			vec2(-CaseW * 0.42f, -CaseD * 0.38f),
			vec2(CaseW * 0.42f, -CaseD * 0.38f),
			vec2(-CaseW * 0.42f, CaseD * 0.38f),
			vec2(CaseW * 0.42f, CaseD * 0.38f),
		};
		for(const vec2 &Fp : aFootPos)
			EmitCylinderY(OutGeometry.m_vCaseVertices, vec3(Fp.x, -0.02f, Fp.y), 0.14f, 0.16f, 0.055f, 16, false, RubberColor);

		// 1E: 右上边框三颗状态指示灯微孔
		for(int i = 0; i < 3; ++i)
		{
			const vec3 LedPos(CaseW * 0.5f - 0.34f - static_cast<float>(i) * 0.11f, CaseH * 0.50f + BezelDepth + 0.01f, -CaseD * 0.5f + 0.14f);
			EmitCylinderY(OutGeometry.m_vCaseVertices, LedPos, 0.024f, 0.024f, 0.022f, 10, false, i == 0 ? ColorFromHexRgb(Palette.m_UnderglowHex) : SwitchHousingColor);
		}

		// 1F: 后缘倒角黄铜配重条 & Type-C 接口护套
		if(Spec.m_HasBrassWeight)
		{
			const float WeightW = std::min(CaseW * 0.48f, 3.6f);
			EmitClosedRoundedPrism(OutGeometry.m_vCaseVertices, vec3(0.0f, CaseH * 0.48f, -CaseD * 0.5f - 0.04f), WeightW, 0.13f, 0.12f, 0.03f, 0.012f, 0.012f, 3, BrassColor);
		}
		EmitBox(OutGeometry.m_vCaseVertices, vec3(-CaseW * 0.28f, CaseH * 0.34f, -CaseD * 0.5f - 0.01f), vec3(0.38f, 0.13f, 0.14f), UsbMetalColor);
		EmitBox(OutGeometry.m_vCaseVertices, vec3(-CaseW * 0.28f, CaseH * 0.34f, -CaseD * 0.5f - 0.025f), vec3(0.24f, 0.055f, 0.13f), RubberColor);

		// 1G: 单手键盘前方人体工学掌托
		if(Spec.m_HasWristRest)
			EmitClosedRoundedPrism(OutGeometry.m_vCaseVertices, vec3(0.0f, 0.16f, CaseD * 0.5f + 0.80f), CaseW * 0.96f, 1.64f, 0.28f, 0.24f, 0.05f, 0.05f, 4, RubberColor);

		// 2 & 3: PCB 底板与定位板
		EmitBox(OutGeometry.m_vCaseVertices, vec3(0.0f, CaseH * 0.50f, 0.0f), vec3(InnerW + 0.14f, 0.05f, InnerD + 0.14f), PcbColor);
		EmitBox(OutGeometry.m_vCaseVertices, vec3(0.0f, CaseH * 0.62f, 0.0f), vec3(InnerW + 0.08f, 0.045f, InnerD + 0.08f), PlateColor);

		// 6: 滚花金属 CNC 旋钮与 OLED 状态屏
		if(Spec.m_HasRotaryKnob)
		{
			const float KnobX = OriginX + Spec.m_KnobPos.x * KEY_UNIT;
			const float KnobZ = OriginZ + Spec.m_KnobPos.y * KEY_UNIT;
			EmitCylinderY(OutGeometry.m_vCaseVertices, vec3(KnobX, CaseH * 0.72f, KnobZ), 0.29f, 0.30f, 0.10f, 20, false, SwitchHousingColor);
			EmitCylinderY(OutGeometry.m_vCaseVertices, vec3(KnobX, CaseH * 0.96f, KnobZ), 0.23f, 0.24f, 0.32f, 22, true, BrassColor);
			EmitCylinderY(OutGeometry.m_vCaseVertices, vec3(KnobX, CaseH * 1.29f, KnobZ), 0.20f, 0.23f, 0.04f, 22, false, ScaleColorRgb(BrassColor, 1.05f));
		}
		if(Spec.m_HasOledBar)
		{
			const float OledX = OriginX + Spec.m_OledPosWidth.x * KEY_UNIT;
			const float OledZ = OriginZ + Spec.m_OledPosWidth.y * KEY_UNIT;
			const float OledW = Spec.m_OledPosWidth.z * KEY_UNIT;
			EmitBox(OutGeometry.m_vCaseVertices, vec3(OledX, CaseH * 0.70f, OledZ), vec3(OledW + 0.06f, 0.06f, 0.28f), CaseColor);
			EmitBox(OutGeometry.m_vCaseVertices, vec3(OledX, CaseH * 0.74f, OledZ), vec3(OledW, 0.02f, 0.22f), ColorFromHexRgb(0x101824));
		}

		// 4 & 5: 轴体 + 独立模塑键帽 + 单键 RGB 光晕
		const size_t MaxBuildKeys = std::min<size_t>(Spec.m_vKeys.size(), IGraphics::S3DView::MAX_KEYS);
		OutGeometry.m_vKeys.reserve(MaxBuildKeys);
		OutGeometry.m_BoundingMin = vec3(-CaseW * 0.5f, -0.05f, -CaseD * 0.5f);
		OutGeometry.m_BoundingMax = vec3(CaseW * 0.5f, CaseH + BezelDepth + 0.35f, CaseD * 0.5f + (Spec.m_HasWristRest ? 1.65f : 0.0f));

		for(size_t Idx = 0; Idx < MaxBuildKeys; ++Idx)
		{
			const SKeyDef &KeyDef = Spec.m_vKeys[Idx];
			const int KeyIndex = static_cast<int>(Idx);
			const float Wx = OriginX + (KeyDef.m_X + KeyDef.m_W * 0.5f) * KEY_UNIT;
			const float Wz = OriginZ + (KeyDef.m_Y + KeyDef.m_H * 0.5f) * KEY_UNIT;
			const float LayoutNormX = std::clamp((KeyDef.m_X + KeyDef.m_W * 0.5f - MinX) / WidthU, 0.0f, 1.0f);

			// 轴体底座与十字轴心（不随键帽下移，保证按压露出轴心）
			EmitBox(OutGeometry.m_vCaseVertices, vec3(Wx, CaseH * 0.70f, Wz), vec3(0.32f, 0.15f, 0.32f), SwitchHousingColor);
			EmitBox(OutGeometry.m_vCaseVertices, vec3(Wx, CaseH * 0.83f, Wz), vec3(0.13f, 0.12f, 0.13f), SwitchStemColor);

			const float CapW = KeyDef.m_W * KEY_UNIT - KEY_GAP;
			const float CapD = KeyDef.m_H * KEY_UNIT - KEY_GAP;
			const float ProfileHeight = KeyDef.m_RowProfile == 1 ? 0.305f : (KeyDef.m_RowProfile == 2 ? 0.265f : (KeyDef.m_RowProfile == 3 ? 0.245f : 0.275f));
			const float BaseY = CaseH * 0.74f;

			// 单键底灯散射垫（使用 additive 透明混合与独立 uKeyColor[KeyIndex]）
			AppendRgbHaloOctagon(OutGeometry.m_vRgbHaloVertices, vec3(Wx, CaseH * 0.678f, Wz), KeyDef.m_W * KEY_UNIT * 0.56f, KeyDef.m_H * KEY_UNIT * 0.56f, KeyIndex);

			const int AtlasCol = KeyIndex % ATLAS_COLS;
			const int AtlasRow = KeyIndex / ATLAS_COLS;
			const float U0 = static_cast<float>(AtlasCol) / static_cast<float>(ATLAS_COLS);
			const float U1 = static_cast<float>(AtlasCol + 1) / static_cast<float>(ATLAS_COLS);
			const float V0 = static_cast<float>(AtlasRow) / static_cast<float>(ATLAS_ROWS);
			const float V1 = static_cast<float>(AtlasRow + 1) / static_cast<float>(ATLAS_ROWS);

			ColorRGBA CapColor, LegendColor;
			ResolveKeycapPaletteColors(KeyDef, Palette, LayoutNormX, CapColor, LegendColor);
			(void)LegendColor;

			AppendSculptedKeycap(OutGeometry.m_vKeySkirtVertices, OutGeometry.m_vKeyTopVertices,
				vec3(Wx, BaseY, Wz), CapW, CapD, ProfileHeight, KeyDef.m_RowProfile, CapColor,
				KeyIndex, U0, V0, U1, V1);

			const float TopShrinkX = std::min(0.115f, CapW * 0.14f);
			const float TopShrinkZ = std::min(0.125f, CapD * 0.16f);

			SKeyPlacement Placement;
			Placement.m_KeyIndex = KeyIndex;
			Placement.m_DdnetKey = KeyDef.m_DdnetKey;
			Placement.m_Def = KeyDef;
			Placement.m_CenterPos = vec3(Wx, BaseY + ProfileHeight * 0.65f, Wz);
			Placement.m_BoundsMin = vec3(Wx - CapW * 0.5f, BaseY, Wz - CapD * 0.5f);
			Placement.m_BoundsMax = vec3(Wx + CapW * 0.5f, BaseY + ProfileHeight + 0.055f, Wz + CapD * 0.5f);
			Placement.m_NormX = LayoutNormX;
			Placement.m_RgbZone = ClassifyKeyRgbZone(KeyDef.m_DdnetKey, KeyDef.m_Code.c_str());
			Placement.m_TopWidth = std::max(0.16f, CapW - TopShrinkX);
			Placement.m_TopDepth = std::max(0.16f, CapD - TopShrinkZ);
			Placement.m_UvU0 = U0;
			Placement.m_UvV0 = V0;
			Placement.m_UvU1 = U1;
			Placement.m_UvV1 = V1;
			OutGeometry.m_vKeys.push_back(std::move(Placement));
		}
	}

	int PickKeyByWorldRay(const SKeyboardGeometry &Geometry, const vec3 &WorldRayOrigin, const vec3 &WorldRayDir, const TMat4 &AssemblyTransform, const float *pKeyPress, float PressScale)
	{
		TMat4 InvAssembly{};
		if(!Mat4Inverse(AssemblyTransform, InvAssembly))
			return -1;

		const vec3 LocalOrigin = TransformPoint(InvAssembly, WorldRayOrigin);
		const vec3 LocalTip = TransformPoint(InvAssembly, WorldRayOrigin + WorldRayDir);
		const vec3 LocalDelta = LocalTip - LocalOrigin;
		const float Len = length(LocalDelta);
		if(Len <= 1e-6f)
			return -1;
		const vec3 LocalDir = LocalDelta / Len;

		int BestKeyIndex = -1;
		float BestT = 1e6f;
		for(const SKeyPlacement &Placement : Geometry.m_vKeys)
		{
			const float PressY = pKeyPress != nullptr ? pKeyPress[Placement.m_KeyIndex] * PressScale : 0.0f;
			const vec3 BMin(Placement.m_BoundsMin.x, Placement.m_BoundsMin.y - PressY, Placement.m_BoundsMin.z);
			const vec3 BMax(Placement.m_BoundsMax.x, Placement.m_BoundsMax.y - PressY, Placement.m_BoundsMax.z);
			float HitT = 0.0f;
			if(RayIntersectsAabb(LocalOrigin, LocalDir, BMin, BMax, HitT) && HitT < BestT)
			{
				BestT = HitT;
				BestKeyIndex = Placement.m_KeyIndex;
			}
		}
		return BestKeyIndex;
	}

	int FindKeyIndexByDdnetKey(const SKeyboardGeometry &Geometry, int DdnetKey)
	{
		if(DdnetKey == KEY_UNKNOWN)
			return -1;
		for(const SKeyPlacement &Placement : Geometry.m_vKeys)
		{
			if(Placement.m_DdnetKey == DdnetKey)
				return Placement.m_KeyIndex;
		}
		return -1;
	}
} // namespace qm_keyboard3d
