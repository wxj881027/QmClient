#include "model.h"

#include "mouse_shape.h"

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

		// 保证绕序严格朝向 RefNormal 一侧，彻底杜绝背面剔除导致的空心破洞。
		void EmitOrientedTri(std::vector<GL_SVertex3D> &vOut,
			const vec3 &P0, const vec3 &P1, const vec3 &P2,
			const vec3 &N0, const vec3 &N1, const vec3 &N2,
			const vec2 &Uv0, const vec2 &Uv1, const vec2 &Uv2,
			const GL_SColor &Color, float KeyIndex, const vec3 &RefNormal)
		{
			if(dot(cross(P1 - P0, P2 - P0), RefNormal) >= 0.0f)
				EmitTri(vOut, P0, N0, Uv0, P1, N1, Uv1, P2, N2, Uv2, Color, KeyIndex);
			else
				EmitTri(vOut, P0, N0, Uv0, P2, N2, Uv2, P1, N1, Uv1, Color, KeyIndex);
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

		// 从 +Y 俯视沿逆时针采样圆角矩形外圈点与对应的平滑 XZ 外法线。
		struct SRingSample2D
		{
			vec2 m_Pos;
			vec2 m_Normal;
		};

		std::vector<SRingSample2D> SampleRoundedRectRingXZ(float Width, float Depth, float Radius, int CornerSegs)
		{
			const float R = std::clamp(Radius, 0.0f, std::min(Width, Depth) * 0.48f);
			const float Hx = std::max(0.0f, Width * 0.5f - R);
			const float Hz = std::max(0.0f, Depth * 0.5f - R);
			std::vector<SRingSample2D> vPts;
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
					const float Nx = std::cos(A);
					const float Nz = -std::sin(A);
					vPts.push_back({vec2(Center.x + R * Nx, Center.y + R * Nz), vec2(Nx, Nz)});
				}
			}
			return vPts;
		}

		void EmitClosedRoundedPrism(std::vector<GL_SVertex3D> &vOut, const vec3 &Center, float Width, float Depth, float Height, float Radius, float BevelSize, float BevelHeight, int CornerSegs, const ColorRGBA &Color, float MatId, bool RainbowGradient = false)
		{
			struct SProfileRing
			{
				float m_W;
				float m_D;
				float m_R;
				float m_Y;
				float m_Ny;
			};
			const float HalfH = Height * 0.5f;
			const float Bh = std::min(BevelHeight, HalfH * 0.45f);
			const float Bs = std::min(BevelSize, std::min(Width, Depth) * 0.15f);
			const std::array<SProfileRing, 4> aProfile = {{
				{Width - Bs * 2.0f, Depth - Bs * 2.0f, std::max(0.01f, Radius - Bs), -HalfH, -0.58f},
				{Width, Depth, Radius, -HalfH + Bh, -0.18f},
				{Width, Depth, Radius, HalfH - Bh, 0.18f},
				{Width - Bs * 2.0f, Depth - Bs * 2.0f, std::max(0.01f, Radius - Bs), HalfH, 0.58f},
			}};

			struct SRingVert3D
			{
				vec3 m_Pos;
				vec3 m_SmoothNorm;
			};

			std::vector<std::vector<SRingVert3D>> vvRings(aProfile.size());
			for(size_t RingIdx = 0; RingIdx < aProfile.size(); ++RingIdx)
			{
				const auto vPts = SampleRoundedRectRingXZ(aProfile[RingIdx].m_W, aProfile[RingIdx].m_D, aProfile[RingIdx].m_R, CornerSegs);
				vvRings[RingIdx].reserve(vPts.size());
				const float Ny = aProfile[RingIdx].m_Ny;
				const float Horiz = std::sqrt(std::max(0.05f, 1.0f - Ny * Ny));
				for(const auto &Pt : vPts)
				{
					const vec3 Nrm = normalize(vec3(Pt.m_Normal.x * Horiz, Ny, Pt.m_Normal.y * Horiz));
					vvRings[RingIdx].push_back({vec3(Center.x + Pt.m_Pos.x, Center.y + aProfile[RingIdx].m_Y, Center.z + Pt.m_Pos.y), Nrm});
				}
			}

			const size_t N = vvRings[0].size();
			const float InvW = 1.0f / std::max(0.01f, Width);
			const auto ColorAtPos = [&](const vec3 &P) -> GL_SColor {
				if(!RainbowGradient)
					return ToGlColor(Color);
				const float T = std::clamp((P.x - Center.x + Width * 0.5f) * InvW, 0.0f, 1.0f);
				return ToGlColor(SamplePastelRainbowColor(T));
			};

			// 侧面（平滑圆角与倒角高光过渡）。
			for(size_t RingIdx = 0; RingIdx + 1 < vvRings.size(); ++RingIdx)
			{
				for(size_t i = 0; i < N; ++i)
				{
					const size_t Next = (i + 1) % N;
					const auto &A0 = vvRings[RingIdx][i];
					const auto &A1 = vvRings[RingIdx][Next];
					const auto &B0 = vvRings[RingIdx + 1][i];
					const auto &B1 = vvRings[RingIdx + 1][Next];
					const GL_SColor CA0 = ColorAtPos(A0.m_Pos);
					const GL_SColor CA1 = ColorAtPos(A1.m_Pos);
					const GL_SColor CB0 = ColorAtPos(B0.m_Pos);
					const GL_SColor CB1 = ColorAtPos(B1.m_Pos);
					vOut.push_back({A0.m_Pos, A0.m_SmoothNorm, vec2(0.0f, 0.0f), CA0, MatId});
					vOut.push_back({A1.m_Pos, A1.m_SmoothNorm, vec2(1.0f, 0.0f), CA1, MatId});
					vOut.push_back({B0.m_Pos, B0.m_SmoothNorm, vec2(0.0f, 1.0f), CB0, MatId});
					vOut.push_back({A1.m_Pos, A1.m_SmoothNorm, vec2(1.0f, 0.0f), CA1, MatId});
					vOut.push_back({B1.m_Pos, B1.m_SmoothNorm, vec2(1.0f, 1.0f), CB1, MatId});
					vOut.push_back({B0.m_Pos, B0.m_SmoothNorm, vec2(0.0f, 1.0f), CB0, MatId});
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
				const vec3 &T0 = vvRings.back()[i].m_Pos;
				const vec3 &T1 = vvRings.back()[Next].m_Pos;
				EmitTri(vOut, TopCenter, UpN, vec2(0.5f, 0.5f), T0, UpN, vec2(0.0f, 0.0f), T1, UpN, vec2(1.0f, 0.0f), ColorAtPos(T0), MatId);

				const vec3 &D0 = vvRings.front()[i].m_Pos;
				const vec3 &D1 = vvRings.front()[Next].m_Pos;
				EmitTri(vOut, BotCenter, DownN, vec2(0.5f, 0.5f), D1, DownN, vec2(1.0f, 0.0f), D0, DownN, vec2(0.0f, 0.0f), ColorAtPos(D0), MatId);
			}
		}

		// 一体式 CNC 上盖框：带键盘内凹切槽，圆角与倒角采用平滑法线以呈现拉丝金属高光带。
		void EmitHollowFramePrism(std::vector<GL_SVertex3D> &vOut, const vec3 &Center, float OuterW, float OuterD, float InnerW, float InnerD, float YBottom, float YTop, float OuterRadius, float InnerRadius, int CornerSegs, const ColorRGBA &Color, float MatId)
		{
			const auto vOuterPts = SampleRoundedRectRingXZ(OuterW, OuterD, OuterRadius, CornerSegs);
			const auto vInnerPts = SampleRoundedRectRingXZ(InnerW, InnerD, InnerRadius, CornerSegs);
			const size_t N = vOuterPts.size();
			const GL_SColor Col = ToGlColor(Color);
			const GL_SColor DarkerCol = ToGlColor(ScaleColorRgb(Color, 0.86f));

			const float Bevel = 0.030f;
			const float YBevelBottom = YTop - Bevel;
			const auto vOuterTopBevel = SampleRoundedRectRingXZ(OuterW - Bevel * 2.0f, OuterD - Bevel * 2.0f, std::max(0.01f, OuterRadius - Bevel), CornerSegs);
			const auto vInnerTopBevel = SampleRoundedRectRingXZ(InnerW + Bevel * 1.4f, InnerD + Bevel * 1.4f, std::max(0.01f, InnerRadius + Bevel * 0.5f), CornerSegs);

			const vec3 UpN(0.0f, 1.0f, 0.0f);
			const vec3 DownN(0.0f, -1.0f, 0.0f);

			for(size_t i = 0; i < N; ++i)
			{
				const size_t Next = (i + 1) % N;
				const vec3 OutN0(vOuterPts[i].m_Normal.x, 0.0f, vOuterPts[i].m_Normal.y);
				const vec3 OutN1(vOuterPts[Next].m_Normal.x, 0.0f, vOuterPts[Next].m_Normal.y);
				const vec3 OutBevN0 = normalize(vec3(vOuterPts[i].m_Normal.x * 0.72f, 0.69f, vOuterPts[i].m_Normal.y * 0.72f));
				const vec3 OutBevN1 = normalize(vec3(vOuterPts[Next].m_Normal.x * 0.72f, 0.69f, vOuterPts[Next].m_Normal.y * 0.72f));

				// 外直壁
				const vec3 OL0(Center.x + vOuterPts[i].m_Pos.x, YBottom, Center.z + vOuterPts[i].m_Pos.y);
				const vec3 OL1(Center.x + vOuterPts[Next].m_Pos.x, YBottom, Center.z + vOuterPts[Next].m_Pos.y);
				const vec3 OM0(Center.x + vOuterPts[i].m_Pos.x, YBevelBottom, Center.z + vOuterPts[i].m_Pos.y);
				const vec3 OM1(Center.x + vOuterPts[Next].m_Pos.x, YBevelBottom, Center.z + vOuterPts[Next].m_Pos.y);
				EmitTri(vOut, OL0, OutN0, vec2(0.0f, 0.0f), OL1, OutN1, vec2(1.0f, 0.0f), OM0, OutN0, vec2(0.0f, 1.0f), Col, MatId);
				EmitTri(vOut, OL1, OutN1, vec2(1.0f, 0.0f), OM1, OutN1, vec2(1.0f, 1.0f), OM0, OutN0, vec2(0.0f, 1.0f), Col, MatId);

				// 外顶边 CNC 高光斜倒角
				const vec3 OT0(Center.x + vOuterTopBevel[i].m_Pos.x, YTop, Center.z + vOuterTopBevel[i].m_Pos.y);
				const vec3 OT1(Center.x + vOuterTopBevel[Next].m_Pos.x, YTop, Center.z + vOuterTopBevel[Next].m_Pos.y);
				EmitTri(vOut, OM0, OutBevN0, vec2(0.0f, 0.0f), OM1, OutBevN1, vec2(1.0f, 0.0f), OT0, OutBevN0, vec2(0.0f, 1.0f), Col, MatId);
				EmitTri(vOut, OM1, OutBevN1, vec2(1.0f, 0.0f), OT1, OutBevN1, vec2(1.0f, 1.0f), OT0, OutBevN0, vec2(0.0f, 1.0f), Col, MatId);

				// 内切槽顶边斜倒角
				const vec3 InN0(-vInnerPts[i].m_Normal.x, 0.0f, -vInnerPts[i].m_Normal.y);
				const vec3 InN1(-vInnerPts[Next].m_Normal.x, 0.0f, -vInnerPts[Next].m_Normal.y);
				const vec3 InBevN0 = normalize(vec3(InN0.x * 0.70f, 0.71f, InN0.z * 0.70f));
				const vec3 InBevN1 = normalize(vec3(InN1.x * 0.70f, 0.71f, InN1.z * 0.70f));
				const vec3 IT0(Center.x + vInnerTopBevel[i].m_Pos.x, YTop, Center.z + vInnerTopBevel[i].m_Pos.y);
				const vec3 IT1(Center.x + vInnerTopBevel[Next].m_Pos.x, YTop, Center.z + vInnerTopBevel[Next].m_Pos.y);
				const vec3 IM0(Center.x + vInnerPts[i].m_Pos.x, YBevelBottom, Center.z + vInnerPts[i].m_Pos.y);
				const vec3 IM1(Center.x + vInnerPts[Next].m_Pos.x, YBevelBottom, Center.z + vInnerPts[Next].m_Pos.y);
				EmitTri(vOut, IM0, InBevN0, vec2(0.0f, 0.0f), IT0, InBevN0, vec2(0.0f, 1.0f), IM1, InBevN1, vec2(1.0f, 0.0f), DarkerCol, MatId);
				EmitTri(vOut, IM1, InBevN1, vec2(1.0f, 0.0f), IT0, InBevN0, vec2(0.0f, 1.0f), IT1, InBevN1, vec2(1.0f, 1.0f), DarkerCol, MatId);

				// 内框壁面（朝向内槽中心）
				const vec3 IL0(Center.x + vInnerPts[i].m_Pos.x, YBottom, Center.z + vInnerPts[i].m_Pos.y);
				const vec3 IL1(Center.x + vInnerPts[Next].m_Pos.x, YBottom, Center.z + vInnerPts[Next].m_Pos.y);
				EmitTri(vOut, IL0, InN0, vec2(0.0f, 0.0f), IM0, InN0, vec2(0.0f, 1.0f), IL1, InN1, vec2(1.0f, 0.0f), DarkerCol, MatId);
				EmitTri(vOut, IL1, InN1, vec2(1.0f, 0.0f), IM0, InN0, vec2(0.0f, 1.0f), IM1, InN1, vec2(1.0f, 1.0f), DarkerCol, MatId);

				// 上表面环带（内圆角顶边 -> 外圆角顶边）
				EmitTri(vOut, IT0, UpN, vec2(0.0f, 0.0f), OT0, UpN, vec2(0.0f, 1.0f), IT1, UpN, vec2(1.0f, 0.0f), Col, MatId);
				EmitTri(vOut, OT0, UpN, vec2(0.0f, 1.0f), OT1, UpN, vec2(1.0f, 1.0f), IT1, UpN, vec2(1.0f, 0.0f), Col, MatId);

				// 下表面环带
				EmitTri(vOut, OL0, DownN, vec2(0.0f, 0.0f), IL0, DownN, vec2(0.0f, 1.0f), IL1, DownN, vec2(1.0f, 0.0f), DarkerCol, MatId);
				EmitTri(vOut, OL0, DownN, vec2(0.0f, 0.0f), IL1, DownN, vec2(1.0f, 0.0f), OL1, DownN, vec2(1.0f, 1.0f), DarkerCol, MatId);
			}
		}

		void EmitCylinderY(std::vector<GL_SVertex3D> &vOut, const vec3 &Center, float RadiusTop, float RadiusBottom, float Height, int Sides, bool Fluted, const ColorRGBA &Color, float MatId)
		{
			const float HalfH = Height * 0.5f;
			const GL_SColor Col = ToGlColor(Color);
			const int Steps = Fluted ? Sides * 2 : Sides;
			std::vector<vec2> vPts(Steps);
			std::vector<vec3> vSideNorms(Steps);
			for(int i = 0; i < Steps; ++i)
			{
				const float A = (static_cast<float>(i) / static_cast<float>(Steps)) * (PI_F * 2.0f);
				const float RScale = (Fluted && (i % 2) != 0) ? 0.935f : 1.0f;
				const float Ca = std::cos(A);
				const float Sa = -std::sin(A);
				vPts[i] = vec2(Ca * RScale, Sa * RScale);
				vSideNorms[i] = normalize(vec3(Ca, 0.0f, Sa));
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
				const vec3 &N0 = vSideNorms[i];
				const vec3 &N1 = vSideNorms[Next];
				if(Fluted)
				{
					vec3 RawN = cross(B1 - B0, T0 - B0);
					const float Len = length(RawN);
					const vec3 FaceN = Len > 1e-6f ? (RawN / Len) : N0;
					EmitTri(vOut, B0, FaceN, vec2(0.0f, 0.0f), B1, FaceN, vec2(1.0f, 0.0f), T0, FaceN, vec2(0.0f, 1.0f), Col, MatId);
					EmitTri(vOut, B1, FaceN, vec2(1.0f, 0.0f), T1, FaceN, vec2(1.0f, 1.0f), T0, FaceN, vec2(0.0f, 1.0f), Col, MatId);
				}
				else
				{
					EmitTri(vOut, B0, N0, vec2(0.0f, 0.0f), B1, N1, vec2(1.0f, 0.0f), T0, N0, vec2(0.0f, 1.0f), Col, MatId);
					EmitTri(vOut, B1, N1, vec2(1.0f, 0.0f), T1, N1, vec2(1.0f, 1.0f), T0, N0, vec2(0.0f, 1.0f), Col, MatId);
				}

				EmitTri(vOut, TopC, vec3(0.0f, 1.0f, 0.0f), vec2(0.5f, 0.5f), T0, vec3(0.0f, 1.0f, 0.0f), vec2(0.0f, 0.0f), T1, vec3(0.0f, 1.0f, 0.0f), vec2(1.0f, 0.0f), Col, MatId);
				EmitTri(vOut, BotC, vec3(0.0f, -1.0f, 0.0f), vec2(0.5f, 0.5f), B1, vec3(0.0f, -1.0f, 0.0f), vec2(1.0f, 0.0f), B0, vec3(0.0f, -1.0f, 0.0f), vec2(0.0f, 0.0f), Col, MatId);
			}
		}

		// 从 Keyboards-main 的 4 环注塑裙边 + 同心内凹指腹槽水密网格，圆角平滑法线 + 解析顶面法线 + 图集平面 UV。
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
			constexpr int CornerSegs = 4;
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
				float m_NormalY;
			};
			const std::array<SRingDef, 4> aRingDefs = {{
				{Width, Depth, 0.042f, 0.0f, 0.0f, 0.10f},
				{Width - TopShrinkX * 0.42f, Depth - TopShrinkZ * 0.42f, 0.048f, Height * 0.56f, 0.40f, 0.22f},
				{TopW + 0.022f, TopD + 0.022f, 0.052f, Height * 0.90f, 0.92f, 0.52f},
				{TopW, TopD, TopCornerR, Height, 1.0f, 0.74f},
			}};

			struct SSkirtVert
			{
				vec3 m_Pos;
				vec3 m_Normal;
			};

			std::vector<std::vector<SSkirtVert>> vvRings(aRingDefs.size());
			for(size_t R = 0; R < aRingDefs.size(); ++R)
			{
				const auto vPts = SampleRoundedRectRingXZ(aRingDefs[R].m_W, aRingDefs[R].m_D, aRingDefs[R].m_R, CornerSegs);
				vvRings[R].reserve(vPts.size());
				const float HalfD = std::max(0.01f, aRingDefs[R].m_D * 0.5f);
				const float Ny = aRingDefs[R].m_NormalY;
				const float Horiz = std::sqrt(std::max(0.05f, 1.0f - Ny * Ny));
				for(const auto &Pt : vPts)
				{
					const float ZTilt = (-Pt.m_Pos.y / HalfD) * TiltSlope * aRingDefs[R].m_SlopeScale;
					const vec3 Nrm = normalize(vec3(Pt.m_Normal.x * Horiz, Ny, Pt.m_Normal.y * Horiz));
					vvRings[R].push_back({vec3(BasePos.x + Pt.m_Pos.x, BasePos.y + aRingDefs[R].m_Y + ZTilt, BasePos.z + Pt.m_Pos.y), Nrm});
				}
			}

			const size_t RingLen = vvRings[0].size();
			const float KeyIndexF = static_cast<float>(KeyIndex);
			const GL_SColor SkirtColor = ToGlColor(ScaleColorRgb(CapColor, 0.92f));
			const GL_SColor TopBaseColor(255, 255, 255, 255);

			// 侧面裙边（平滑法线让注塑键帽圆角倒角呈现柔和肩部高光）
			for(size_t R = 0; R + 1 < vvRings.size(); ++R)
			{
				for(size_t i = 0; i < RingLen; ++i)
				{
					const size_t Next = (i + 1) % RingLen;
					const auto &A0 = vvRings[R][i];
					const auto &A1 = vvRings[R][Next];
					const auto &B0 = vvRings[R + 1][i];
					const auto &B1 = vvRings[R + 1][Next];
					EmitTri(vSkirtOut, A0.m_Pos, A0.m_Normal, vec2(0.0f, 0.0f), A1.m_Pos, A1.m_Normal, vec2(1.0f, 0.0f), B0.m_Pos, B0.m_Normal, vec2(0.0f, 1.0f), SkirtColor, KeyIndexF);
					EmitTri(vSkirtOut, A1.m_Pos, A1.m_Normal, vec2(1.0f, 0.0f), B1.m_Pos, B1.m_Normal, vec2(1.0f, 1.0f), B0.m_Pos, B0.m_Normal, vec2(0.0f, 1.0f), SkirtColor, KeyIndexF);
				}
			}

			// 顶面同心圆角指腹凹槽：最外圈与第 4 圈裙边顶点严格对齐，实现 100% 水密零裂缝。
			constexpr std::array<float, 4> aDishScales = {1.0f, 0.84f, 0.62f, 0.36f};
			const float HalfTopW = TopW * 0.5f;
			const float HalfTopD = TopD * 0.5f;
			const float InvHalfW = 1.0f / std::max(0.05f, HalfTopW);
			const float InvHalfD = 1.0f / std::max(0.05f, HalfTopD);
			constexpr float DishDepth = 0.022f;

			struct SDishVertex
			{
				vec3 m_Pos;
				vec3 m_Normal;
				vec2 m_Uv;
			};

			const auto MakeDishVertex = [&](float X, float Z, float ScaleFactor) -> SDishVertex {
				const float Nx = std::clamp(X * InvHalfW, -1.0f, 1.0f);
				const float Nz = std::clamp(Z * InvHalfD, -1.0f, 1.0f);
				const float Scoop = ScaleFactor >= 0.999f ? 0.0f : (1.0f - Nx * Nx) * (1.0f - Nz * Nz) * DishDepth;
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
				for(const auto &Pt : vPts)
					vvDishRings[R].push_back(MakeDishVertex(Pt.m_Pos.x, Pt.m_Pos.y, S));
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
			constexpr int Segments = 16;
			const float KeyIndexF = static_cast<float>(KeyIndex);
			const vec3 UpN(0.0f, 1.0f, 0.0f);
			// RGB 发光垫基色置零：消除高光/环境漫反射冲刷，只由着色器叠加纯净 uKeyColor[KeyIndex] 发光并按 alpha 径向衰减。
			const GL_SColor InnerColor(0, 0, 0, 235);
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

		// 烘焙每颗按键下方的定位板接触 AO 阴影腔体 + 边框内缘阴翳（避免定位板呈平涂色块）。
		void AppendSwitchPlateWithAo(
			std::vector<GL_SVertex3D> &vOut,
			const std::vector<SKeyDef> &vKeys,
			float OriginX,
			float OriginZ,
			float PlateW,
			float PlateD,
			float PlateY,
			const ColorRGBA &PlateColor)
		{
			// 底板与上层 AO 网格严格错开 Y 高度（避免透视投影深度缓冲 Z-fighting 闪烁黑斑）。
			EmitBox(vOut, vec3(0.0f, PlateY - 0.030f, 0.0f), vec3(PlateW, 0.036f, PlateD), ScaleColorRgb(PlateColor, 0.55f), MAT_PLATE);

			constexpr int GridX = 56;
			constexpr int GridZ = 24;
			const float HalfW = PlateW * 0.5f;
			const float HalfD = PlateD * 0.5f;
			const float TopY = PlateY;
			const vec3 UpN(0.0f, 1.0f, 0.0f);

			const auto EvalVertexColor = [&](float X, float Z) -> GL_SColor {
				// 边框内缘软阴影
				const float EdgeDistX = HalfW - std::abs(X);
				const float EdgeDistZ = HalfD - std::abs(Z);
				const float EdgeMin = std::min(EdgeDistX, EdgeDistZ);
				float Ao = std::clamp(0.45f + EdgeMin * 2.4f, 0.45f, 1.0f);

				// 每颗键帽底裙在定位板上投射的接触 AO 腔体
				for(const SKeyDef &K : vKeys)
				{
					const float Kx = OriginX + (K.m_X + K.m_W * 0.5f) * KEY_UNIT;
					const float Kz = OriginZ + (K.m_Y + K.m_H * 0.5f) * KEY_UNIT;
					const float Rx = std::max(0.18f, K.m_W * KEY_UNIT * 0.46f);
					const float Rz = std::max(0.18f, K.m_H * KEY_UNIT * 0.46f);
					const float Dx = (X - Kx) / Rx;
					const float Dz = (Z - Kz) / Rz;
					const float D2 = Dx * Dx + Dz * Dz;
					if(D2 < 1.35f)
					{
						const float Cavity = 1.0f - 0.72f * std::exp(-D2 * 1.9f);
						Ao = std::min(Ao, Cavity);
					}
				}
				return ToGlColor(ScaleColorRgb(PlateColor, Ao));
			};

			std::vector<GL_SColor> vGridColors(static_cast<size_t>((GridX + 1) * (GridZ + 1)));
			for(int gz = 0; gz <= GridZ; ++gz)
			{
				const float Tz = static_cast<float>(gz) / static_cast<float>(GridZ);
				const float Z = -HalfD + Tz * PlateD;
				for(int gx = 0; gx <= GridX; ++gx)
				{
					const float Tx = static_cast<float>(gx) / static_cast<float>(GridX);
					const float X = -HalfW + Tx * PlateW;
					vGridColors[static_cast<size_t>(gz * (GridX + 1) + gx)] = EvalVertexColor(X, Z);
				}
			}

			for(int gz = 0; gz < GridZ; ++gz)
			{
				const float Z0 = -HalfD + (static_cast<float>(gz) / static_cast<float>(GridZ)) * PlateD;
				const float Z1 = -HalfD + (static_cast<float>(gz + 1) / static_cast<float>(GridZ)) * PlateD;
				for(int gx = 0; gx < GridX; ++gx)
				{
					const float X0 = -HalfW + (static_cast<float>(gx) / static_cast<float>(GridX)) * PlateW;
					const float X1 = -HalfW + (static_cast<float>(gx + 1) / static_cast<float>(GridX)) * PlateW;
					const GL_SColor &C00 = vGridColors[static_cast<size_t>(gz * (GridX + 1) + gx)];
					const GL_SColor &C10 = vGridColors[static_cast<size_t>(gz * (GridX + 1) + gx + 1)];
					const GL_SColor &C01 = vGridColors[static_cast<size_t>((gz + 1) * (GridX + 1) + gx)];
					const GL_SColor &C11 = vGridColors[static_cast<size_t>((gz + 1) * (GridX + 1) + gx + 1)];

					// +Y 朝上 CCW: (X0, Z1) -> (X1, Z1) -> (X1, Z0)
					vOut.push_back({vec3(X0, TopY, Z1), UpN, vec2(0.0f, 1.0f), C01, MAT_PLATE});
					vOut.push_back({vec3(X1, TopY, Z1), UpN, vec2(1.0f, 1.0f), C11, MAT_PLATE});
					vOut.push_back({vec3(X1, TopY, Z0), UpN, vec2(1.0f, 0.0f), C10, MAT_PLATE});

					vOut.push_back({vec3(X0, TopY, Z1), UpN, vec2(0.0f, 1.0f), C01, MAT_PLATE});
					vOut.push_back({vec3(X1, TopY, Z0), UpN, vec2(1.0f, 0.0f), C10, MAT_PLATE});
					vOut.push_back({vec3(X0, TopY, Z0), UpN, vec2(0.0f, 0.0f), C00, MAT_PLATE});
				}
			}
		}

		// 商业影棚桌垫平面 + 双重软衰减接触阴影（将键盘与右侧人体工学鼠标稳稳落在桌面上）。
		void AppendStudioDeskMatAndShadow(
			std::vector<GL_SVertex3D> &vOut,
			float CaseW,
			float CaseD,
			const vec3 &MouseCenter,
			float MouseW,
			float MouseD,
			EStudioPresetId LightingPreset)
		{
			const bool IsLight = LightingPreset == EStudioPresetId::SOFT_DAY;
			const bool IsWarmDesk = LightingPreset == EStudioPresetId::WARM_DESK;
			const ColorRGBA CenterCol = IsLight ? ColorFromHexRgb(0xf1ecf0) : (IsWarmDesk ? ColorFromHexRgb(0xead6bd) : ColorFromHexRgb(0x161b24));
			const ColorRGBA EdgeCol = IsLight ? ColorFromHexRgb(0xdcd4dc) : (IsWarmDesk ? ColorFromHexRgb(0xc6a989) : ColorFromHexRgb(0x0b0e14));

			constexpr int GridX = 34;
			constexpr int GridZ = 24;
			const float DeskHalfW = std::max(30.0f, CaseW * 3.4f);
			const float DeskHalfD = std::max(24.0f, CaseD * 3.8f);
			const float DeskY = -0.02f;
			const vec3 UpN(0.0f, 1.0f, 0.0f);

			const float ShadowHalfW = CaseW * 0.53f;
			const float ShadowHalfD = CaseD * 0.54f;
			const float MouseShadowHalfW = MouseW * 0.54f;
			const float MouseShadowHalfD = MouseD * 0.54f;

			const auto EvalDeskVertex = [&](float X, float Z) -> GL_SColor {
				const float Rn = std::hypot(X / (DeskHalfW * 0.65f), Z / (DeskHalfD * 0.65f));
				const float SpotT = std::clamp(Rn, 0.0f, 1.0f);
				ColorRGBA Base(
					CenterCol.r + (EdgeCol.r - CenterCol.r) * SpotT,
					CenterCol.g + (EdgeCol.g - CenterCol.g) * SpotT,
					CenterCol.b + (EdgeCol.b - CenterCol.b) * SpotT,
					1.0f);

				// 双重软衰减接触阴影直接烘焙到桌面（零透明排序问题）
				const float Sx = std::abs(X) / std::max(0.2f, ShadowHalfW);
				const float Sz = std::abs(Z) / std::max(0.2f, ShadowHalfD);
				const float BoxDist = std::max(0.0f, std::hypot(std::max(0.0f, Sx - 0.85f), std::max(0.0f, Sz - 0.85f)));
				const float Penumbra = 1.0f - 0.72f * std::exp(-BoxDist * BoxDist * 4.8f);
				const float Umbra = (Sx < 0.96f && Sz < 0.96f) ? 0.22f : 1.0f;
				float ShadowFactor = std::min(Penumbra, 0.25f + 0.75f * Umbra);

				const float Mx = std::abs(X - MouseCenter.x) / std::max(0.2f, MouseShadowHalfW);
				const float Mz = std::abs(Z - MouseCenter.z) / std::max(0.2f, MouseShadowHalfD);
				const float MouseDist = std::max(0.0f, std::hypot(std::max(0.0f, Mx - 0.65f), std::max(0.0f, Mz - 0.65f)));
				const float MousePenumbra = 1.0f - 0.68f * std::exp(-MouseDist * MouseDist * 4.6f);
				const float MouseUmbra = (Mx < 0.90f && Mz < 0.90f) ? 0.26f : 1.0f;
				ShadowFactor = std::min(ShadowFactor, std::min(MousePenumbra, 0.28f + 0.72f * MouseUmbra));
				return ToGlColor(ScaleColorRgb(Base, ShadowFactor));
			};

			std::vector<GL_SColor> vColors(static_cast<size_t>((GridX + 1) * (GridZ + 1)));
			for(int gz = 0; gz <= GridZ; ++gz)
			{
				const float Z = -DeskHalfD + (static_cast<float>(gz) / static_cast<float>(GridZ)) * (DeskHalfD * 2.0f);
				for(int gx = 0; gx <= GridX; ++gx)
				{
					const float X = -DeskHalfW + (static_cast<float>(gx) / static_cast<float>(GridX)) * (DeskHalfW * 2.0f);
					vColors[static_cast<size_t>(gz * (GridX + 1) + gx)] = EvalDeskVertex(X, Z);
				}
			}

			for(int gz = 0; gz < GridZ; ++gz)
			{
				const float Z0 = -DeskHalfD + (static_cast<float>(gz) / static_cast<float>(GridZ)) * (DeskHalfD * 2.0f);
				const float Z1 = -DeskHalfD + (static_cast<float>(gz + 1) / static_cast<float>(GridZ)) * (DeskHalfD * 2.0f);
				for(int gx = 0; gx < GridX; ++gx)
				{
					const float X0 = -DeskHalfW + (static_cast<float>(gx) / static_cast<float>(GridX)) * (DeskHalfW * 2.0f);
					const float X1 = -DeskHalfW + (static_cast<float>(gx + 1) / static_cast<float>(GridX)) * (DeskHalfW * 2.0f);
					const GL_SColor &C00 = vColors[static_cast<size_t>(gz * (GridX + 1) + gx)];
					const GL_SColor &C10 = vColors[static_cast<size_t>(gz * (GridX + 1) + gx + 1)];
					const GL_SColor &C01 = vColors[static_cast<size_t>((gz + 1) * (GridX + 1) + gx)];
					const GL_SColor &C11 = vColors[static_cast<size_t>((gz + 1) * (GridX + 1) + gx + 1)];
					vOut.push_back({vec3(X0, DeskY, Z1), UpN, vec2(0.0f, 1.0f), C01, MAT_DESK_MAT});
					vOut.push_back({vec3(X1, DeskY, Z1), UpN, vec2(1.0f, 1.0f), C11, MAT_DESK_MAT});
					vOut.push_back({vec3(X1, DeskY, Z0), UpN, vec2(1.0f, 0.0f), C10, MAT_DESK_MAT});

					vOut.push_back({vec3(X0, DeskY, Z1), UpN, vec2(0.0f, 1.0f), C01, MAT_DESK_MAT});
					vOut.push_back({vec3(X1, DeskY, Z0), UpN, vec2(1.0f, 0.0f), C10, MAT_DESK_MAT});
					vOut.push_back({vec3(X0, DeskY, Z0), UpN, vec2(0.0f, 0.0f), C00, MAT_DESK_MAT});
				}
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
		case ELegendMode::STANDARD: return Localizable("Standard", "Bind Studio legend");
		case ELegendMode::DDNET_CFG: return Localizable("CFG", "Bind Studio legend");
		case ELegendMode::COMPACT: return Localizable("Minimal", "Bind Studio legend");
		default: return "";
		}
	}

	const char *LegendModeTooltip(ELegendMode Mode)
	{
		switch(Mode)
		{
		case ELegendMode::STANDARD: return Localizable("Show key legends, shift symbols, and bound commands", "Bind Studio legend");
		case ELegendMode::DDNET_CFG: return Localizable("Show DDNet config key names for .cfg scripts", "Bind Studio legend");
		case ELegendMode::COMPACT: return Localizable("Show minimal primary legends only", "Bind Studio legend");
		default: return "";
		}
	}

	void ResolveKeycapPaletteColors(const SKeyDef &Key, const SFinishPalette &Palette, float LayoutNormX, ColorRGBA &OutCapColor, ColorRGBA &OutLegendColor)
	{
		if(Palette.m_RainbowPastel)
		{
			if(Key.m_Category == EKeyCategory::ACCENT)
			{
				OutCapColor = ColorFromHexRgb(LayoutNormX < 0.5f ? 0xe0729d : 0x9a7be0);
				OutLegendColor = ColorFromHexRgb(0xfff8fc);
			}
			else if(Key.m_Category == EKeyCategory::MODIFIER || Key.m_Category == EKeyCategory::FUNCTION || Key.m_Category == EKeyCategory::NAV)
			{
				OutCapColor = ScaleColorRgb(SamplePastelRainbowColor(LayoutNormX), 0.91f);
				OutLegendColor = ColorFromHexRgb(0x312642);
			}
			else
			{
				const ColorRGBA Base = SamplePastelRainbowColor(LayoutNormX);
				const ColorRGBA Cream = ColorFromHexRgb(0xf8f4f8);
				OutCapColor = ColorRGBA(
					Base.r + (Cream.r - Base.r) * 0.24f,
					Base.g + (Cream.g - Base.g) * 0.24f,
					Base.b + (Cream.b - Base.b) * 0.24f,
					1.0f);
				OutLegendColor = ColorFromHexRgb(0x312642);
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

	void BuildKeyboardGeometry(EKeyboardModelId ModelId, EMaterialFinishId FinishId, bool BacklightEnabled, SKeyboardGeometry &OutGeometry, EStudioPresetId LightingPreset)
	{
		OutGeometry = {};
		OutGeometry.m_ModelId = ModelId;
		OutGeometry.m_FinishId = FinishId;
		OutGeometry.m_LightingPreset = LightingPreset;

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
		// 严格对齐 Keyboards-main：casePaddingX/Y 以 U 为单位（需乘以 KEY_UNIT）。
		const float CaseW = InnerW + Spec.m_CasePaddingX * 2.0f * KEY_UNIT;
		const float CaseD = InnerD + Spec.m_CasePaddingY * 2.0f * KEY_UNIT;
		const float CaseH = CASE_HEIGHT;
		const float OriginX = -((MinX + MaxX) * 0.5f) * KEY_UNIT;
		const float OriginZ = -((MinY + MaxY) * 0.5f) * KEY_UNIT;

		OutGeometry.m_AssemblyOffsetY = std::sin(OutGeometry.m_TiltRad) * (CaseD * 0.5f) + 0.055f;

		const float TotalDepthWithRest = CaseD + (Spec.m_HasWristRest ? 1.65f : 0.0f);
		// 桌面阴影与相机取景必须按鼠标的真实俯视尺寸给，否则阴影框和机体对不上。
		const qm_mouse_shape::SParams &DeskMsP = qm_mouse_shape::DefaultParams();
		const float MouseW = DeskMsP.m_Width * qm_mouse_shape::Scale(DeskMsP);
		const float MouseD = DeskMsP.m_Length * qm_mouse_shape::Scale(DeskMsP);
		const vec3 MouseCenter(CaseW * 0.5f + 1.85f, 0.0f, 0.15f);
		OutGeometry.m_MouseCenter = MouseCenter;
		const float EffectiveSpan = std::max(CaseW + 3.2f, TotalDepthWithRest * 1.65f);
		OutGeometry.m_DistScale = std::clamp(EffectiveSpan / 9.4f, 0.66f, 1.56f);

		const ColorRGBA CaseColor = ColorFromHexRgb(Palette.m_CaseColor);
		const ColorRGBA LowerCaseColor = ScaleColorRgb(CaseColor, 0.78f);
		const ColorRGBA PlateColor = ColorFromHexRgb(Palette.m_PlateColor);
		const ColorRGBA PcbColor = ColorFromHexRgb(Palette.m_PcbColor);
		const ColorRGBA BrassColor = ColorFromHexRgb(Palette.m_BrassColor);
		const ColorRGBA SwitchHousingColor = ColorFromHexRgb(0x1c2028);
		const ColorRGBA SwitchStemColor = ColorFromHexRgb(Palette.m_SwitchStemColor);
		const ColorRGBA RubberColor = ColorFromHexRgb(0x16181e);
		const ColorRGBA UsbMetalColor = ColorFromHexRgb(0x9aa3b2);
		const ColorRGBA DiffuserColor = BacklightEnabled ? ColorFromHexRgb(Palette.m_UnderglowHex) : ColorFromHexRgb(0x252a33);

		// 0: 影棚桌面与双层软衰减接触阴影
		AppendStudioDeskMatAndShadow(OutGeometry.m_vDeskVertices, CaseW, TotalDepthWithRest, MouseCenter, MouseW, MouseD, LightingPreset);

		// 1A: 两段式 CNC 铝合金底壳（内缩悬浮底座，严格错开导光环 Y 范围避免共面闪烁）
		EmitClosedRoundedPrism(OutGeometry.m_vCaseVertices, vec3(0.0f, CaseH * 0.21f, 0.0f), CaseW - 0.10f, CaseD - 0.10f, CaseH * 0.42f, 0.20f, 0.036f, 0.032f, 5, LowerCaseColor, MAT_CNC_CASE);

		// 1B: 亚克力导光环带（与底壳、上盖留出安全间隙）
		EmitClosedRoundedPrism(OutGeometry.m_vDiffuserVertices, vec3(0.0f, CaseH * 0.47f, 0.0f), CaseW - 0.03f, CaseD - 0.03f, 0.038f, 0.21f, 0.008f, 0.008f, 4, DiffuserColor, BacklightEnabled ? MAT_DIFFUSER : MAT_MATTE_RUBBER, Palette.m_RainbowPastel && BacklightEnabled);

		// 1C: 一体式无接缝 CNC 上盖边框（内含键区沉孔与倒角）
		const float BezelDepth = 0.29f;
		EmitHollowFramePrism(OutGeometry.m_vCaseVertices, vec3(0.0f, 0.0f, 0.0f), CaseW, CaseD, InnerW + 0.06f, InnerD + 0.06f, CaseH * 0.52f, CaseH * 0.52f + BezelDepth, 0.22f, 0.06f, 5, CaseColor, MAT_CNC_CASE);

		// 1D: 底部防滑橡胶脚垫
		const std::array<vec2, 4> aFootPos = {
			vec2(-CaseW * 0.42f, -CaseD * 0.38f),
			vec2(CaseW * 0.42f, -CaseD * 0.38f),
			vec2(-CaseW * 0.42f, CaseD * 0.38f),
			vec2(CaseW * 0.42f, CaseD * 0.38f),
		};
		for(const vec2 &Fp : aFootPos)
			EmitCylinderY(OutGeometry.m_vCaseVertices, vec3(Fp.x, -0.02f, Fp.y), 0.14f, 0.16f, 0.055f, 18, false, RubberColor, MAT_MATTE_RUBBER);

		// 1E: 右上边框三颗状态指示灯微孔
		for(int i = 0; i < 3; ++i)
		{
			const vec3 LedPos(CaseW * 0.5f - 0.30f - static_cast<float>(i) * 0.10f, CaseH * 0.52f + BezelDepth + 0.008f, -CaseD * 0.5f + 0.12f);
			EmitCylinderY(OutGeometry.m_vCaseVertices, LedPos, 0.022f, 0.022f, 0.018f, 12, false, i == 0 ? ColorFromHexRgb(Palette.m_UnderglowHex) : SwitchHousingColor, i == 0 ? MAT_DIFFUSER : MAT_MATTE_RUBBER);
		}

		// 1F: 后缘倒角黄铜配重饰条（紧贴底壳后缘内嵌倒角，避免俯视角突出）与 Type-C 接口护套
		if(Spec.m_HasBrassWeight)
		{
			const float WeightW = std::min(CaseW * 0.44f, 3.2f);
			EmitClosedRoundedPrism(OutGeometry.m_vCaseVertices, vec3(0.0f, CaseH * 0.34f, -CaseD * 0.5f - 0.008f), WeightW, 0.056f, 0.11f, 0.024f, 0.010f, 0.010f, 4, BrassColor, MAT_BRASS);
		}
		EmitBox(OutGeometry.m_vCaseVertices, vec3(-CaseW * 0.28f, CaseH * 0.34f, -CaseD * 0.5f + 0.015f), vec3(0.36f, 0.11f, 0.06f), UsbMetalColor, MAT_CNC_CASE);
		EmitBox(OutGeometry.m_vCaseVertices, vec3(-CaseW * 0.28f, CaseH * 0.34f, -CaseD * 0.5f - 0.010f), vec3(0.22f, 0.048f, 0.03f), RubberColor, MAT_MATTE_RUBBER);

		// 1G: 单手键盘前方人体工学掌托
		if(Spec.m_HasWristRest)
			EmitClosedRoundedPrism(OutGeometry.m_vCaseVertices, vec3(0.0f, 0.15f, CaseD * 0.5f + 0.80f), CaseW * 0.96f, 1.64f, 0.28f, 0.24f, 0.05f, 0.05f, 5, RubberColor, MAT_MATTE_RUBBER);

		// 2: 内层热插拔 PCB（独立图层以支持爆炸视图）
		EmitBox(OutGeometry.m_vPcbVertices, vec3(0.0f, CaseH * 0.50f, 0.0f), vec3(InnerW + 0.12f, 0.05f, InnerD + 0.12f), PcbColor, MAT_MATTE_RUBBER);

		// 3: 金属定位板（独立图层 + 烘焙逐键接触 AO 腔体）
		AppendSwitchPlateWithAo(OutGeometry.m_vPlateVertices, Spec.m_vKeys, OriginX, OriginZ, InnerW + 0.06f, InnerD + 0.06f, CaseH * 0.62f + 0.0225f, PlateColor);

		// 6: 滚花金属 CNC 旋钮与 OLED 状态屏（严格匹配 Keyboards-main 比例与质感）
		if(Spec.m_HasRotaryKnob)
		{
			const float KnobX = OriginX + Spec.m_KnobPos.x * KEY_UNIT;
			const float KnobZ = OriginZ + Spec.m_KnobPos.y * KEY_UNIT;
			const float KnobBaseY = CaseH * 0.72f;
			EmitCylinderY(OutGeometry.m_vCaseVertices, vec3(KnobX, KnobBaseY + 0.045f, KnobZ), 0.24f, 0.255f, 0.09f, 24, false, LowerCaseColor, MAT_CNC_CASE);
			EmitCylinderY(OutGeometry.m_vCaseVertices, vec3(KnobX, KnobBaseY + 0.26f, KnobZ), 0.215f, 0.215f, 0.34f, 26, true, BrassColor, MAT_BRASS);
			EmitCylinderY(OutGeometry.m_vCaseVertices, vec3(KnobX, KnobBaseY + 0.44f, KnobZ), 0.165f, 0.175f, 0.035f, 24, false, CaseColor, MAT_CNC_CASE);
			EmitBox(OutGeometry.m_vCaseVertices, vec3(KnobX, KnobBaseY + 0.456f, KnobZ - 0.09f), vec3(0.025f, 0.02f, 0.08f), BrassColor, MAT_BRASS);
		}
		if(Spec.m_HasOledBar)
		{
			const float OledX = OriginX + Spec.m_OledPosWidth.x * KEY_UNIT;
			const float OledZ = OriginZ + Spec.m_OledPosWidth.y * KEY_UNIT;
			const float OledW = Spec.m_OledPosWidth.z * KEY_UNIT;
			EmitBox(OutGeometry.m_vCaseVertices, vec3(OledX, CaseH * 0.84f, OledZ), vec3(OledW + 0.05f, 0.14f, 0.16f), LowerCaseColor, MAT_CNC_CASE);
			EmitBox(OutGeometry.m_vCaseVertices, vec3(OledX, CaseH * 0.84f + 0.075f, OledZ), vec3(OledW - 0.01f, 0.008f, 0.11f), ColorFromHexRgb(0x0b0e14), MAT_MATTE_RUBBER);
		}

		// 4 & 5: 等比纹理行打包（键盘按键 + 右侧 5 键人体工学鼠标 + OLED 屏，按物理宽高比分配像素）
		struct SMouseButtonBlueprint
		{
			const char *m_pCode;
			const char *m_pLabel;
			const char *m_pSubLabel;
			int m_DdnetKey;
			float m_CenterOffX;
			float m_CenterOffZ;
			float m_Width;
			float m_Depth;
			float m_BaseY;
			float m_Height;
			float m_FrontSlope;
			bool m_Accent;
			bool m_WheelCylinder;
		};
		static constexpr std::array<SMouseButtonBlueprint, 7> s_aMouseBlueprints = {{
			{"Mouse1", "M1", "Left Click", KEY_MOUSE_1, -0.50f, -0.76f, 0.72f, 1.44f, 0.36f, 0.30f, -0.11f, false, false},
			{"Mouse2", "M2", "Right Click", KEY_MOUSE_2, 0.50f, -0.76f, 0.72f, 1.44f, 0.36f, 0.30f, -0.11f, false, false},
			{"WheelUp", "WU", "", KEY_MOUSE_WHEEL_UP, 0.0f, -1.19f, 0.24f, 0.24f, 0.50f, 0.14f, -0.02f, true, false},
			{"Mouse3", "M3", "Mid", KEY_MOUSE_3, 0.0f, -0.79f, 0.23f, 0.42f, 0.50f, 0.24f, 0.0f, true, true},
			{"WheelDown", "WD", "", KEY_MOUSE_WHEEL_DOWN, 0.0f, -0.40f, 0.24f, 0.24f, 0.52f, 0.14f, 0.02f, true, false},
			{"Mouse5", "M5", "Fwd", KEY_MOUSE_5, -0.92f, -0.42f, 0.18f, 0.44f, 0.33f, 0.19f, 0.0f, true, false},
			{"Mouse4", "M4", "Back", KEY_MOUSE_4, -0.92f, 0.10f, 0.18f, 0.44f, 0.33f, 0.19f, 0.0f, true, false},
		}};

		const size_t MouseBtnCount = s_aMouseBlueprints.size();
		const size_t MaxBuildKeys = std::min<size_t>(Spec.m_vKeys.size(), IGraphics::S3DView::MAX_KEYS - MouseBtnCount);
		const size_t TotalKeyItems = MaxBuildKeys + MouseBtnCount;
		OutGeometry.m_vKeys.reserve(TotalKeyItems);
		OutGeometry.m_BoundingMin = vec3(-CaseW * 0.5f, -0.05f, -CaseD * 0.5f);
		OutGeometry.m_BoundingMax = vec3(CaseW * 0.5f, CaseH + BezelDepth + 0.35f, CaseD * 0.5f + (Spec.m_HasWristRest ? 1.65f : 0.0f));

		struct SPackedUvRect
		{
			float m_U0 = 0.0f;
			float m_V0 = 0.0f;
			float m_U1 = 1.0f;
			float m_V1 = 1.0f;
		};
		std::vector<float> vItemWidths(TotalKeyItems + (Spec.m_HasOledBar ? 1u : 0u), 1.0f);
		for(size_t Idx = 0; Idx < MaxBuildKeys; ++Idx)
		{
			const SKeyDef &K = Spec.m_vKeys[Idx];
			const float CapW = K.m_W * KEY_UNIT - KEY_GAP;
			const float CapD = K.m_H * KEY_UNIT - KEY_GAP;
			const float TopW = std::max(0.16f, CapW - std::min(0.115f, CapW * 0.14f));
			const float TopD = std::max(0.16f, CapD - std::min(0.125f, CapD * 0.16f));
			vItemWidths[Idx] = std::max(0.70f, TopW / TopD);
		}
		for(size_t m = 0; m < MouseBtnCount; ++m)
		{
			const auto &Mb = s_aMouseBlueprints[m];
			vItemWidths[MaxBuildKeys + m] = std::clamp(Mb.m_Width / std::max(0.16f, Mb.m_Depth), 0.72f, 1.65f);
		}
		if(Spec.m_HasOledBar)
			vItemWidths[TotalKeyItems] = 3.2f;

		constexpr float PackGap = 0.10f;
		const auto TryPackShelves = [&](float CapW, std::vector<SPackedUvRect> &vRects, float &OutTotalW, float &OutTotalH) {
			vRects.resize(vItemWidths.size());
			float CursorX = PackGap;
			float CursorY = PackGap;
			float MaxRowW = CapW;
			for(size_t i = 0; i < vItemWidths.size(); ++i)
			{
				const float W = vItemWidths[i];
				if(CursorX > PackGap && CursorX + W + PackGap > CapW)
				{
					MaxRowW = std::max(MaxRowW, CursorX);
					CursorX = PackGap;
					CursorY += 1.0f + PackGap;
				}
				vRects[i] = {CursorX, CursorY, CursorX + W, CursorY + 1.0f};
				CursorX += W + PackGap;
				MaxRowW = std::max(MaxRowW, CursorX);
			}
			OutTotalW = MaxRowW;
			OutTotalH = CursorY + 1.0f + PackGap;
		};

		float BestCap = 14.0f;
		float LoCap = 6.5f;
		float HiCap = 36.0f;
		std::vector<SPackedUvRect> vPackedRaw;
		float PackW = 16.0f;
		float PackH = 8.0f;
		for(int Iter = 0; Iter < 16; ++Iter)
		{
			const float Mid = (LoCap + HiCap) * 0.5f;
			TryPackShelves(Mid, vPackedRaw, PackW, PackH);
			// 图集物理宽高比固定为 2:1 (ATLAS_COLS:ATLAS_ROWS = 16:8)，求 H / W <= 0.50 的最小行宽以榨干像素密度
			if(PackH <= PackW * 0.50f)
			{
				BestCap = Mid;
				HiCap = Mid;
			}
			else
			{
				LoCap = Mid;
			}
		}
		TryPackShelves(BestCap, vPackedRaw, PackW, PackH);
		const float NormW = PackW;
		const float NormH = std::max(PackH, PackW * 0.50f);
		for(SPackedUvRect &R : vPackedRaw)
		{
			R.m_U0 /= NormW;
			R.m_U1 /= NormW;
			R.m_V0 /= NormH;
			R.m_V1 /= NormH;
		}

		if(Spec.m_HasOledBar && vPackedRaw.size() > TotalKeyItems)
		{
			const float OledX = OriginX + Spec.m_OledPosWidth.x * KEY_UNIT;
			const float OledZ = OriginZ + Spec.m_OledPosWidth.y * KEY_UNIT;
			const float OledW = Spec.m_OledPosWidth.z * KEY_UNIT;
			const float ScreenW = std::max(0.18f, OledW - 0.03f);
			const float ScreenD = 0.095f;
			const float ScreenY = CaseH * 0.84f + 0.084f;
			const SPackedUvRect &OledUv = vPackedRaw[TotalKeyItems];
			OutGeometry.m_HasOledDisplay = true;
			OutGeometry.m_OledUvU0 = OledUv.m_U0;
			OutGeometry.m_OledUvV0 = OledUv.m_V0;
			OutGeometry.m_OledUvU1 = OledUv.m_U1;
			OutGeometry.m_OledUvV1 = OledUv.m_V1;

			const vec3 UpN(0.0f, 1.0f, 0.0f);
			const GL_SColor WhiteCol(255, 255, 255, 255);
			const float Hx = ScreenW * 0.5f;
			const float Hz = ScreenD * 0.5f;
			const vec3 P0(OledX - Hx, ScreenY, OledZ + Hz);
			const vec3 P1(OledX + Hx, ScreenY, OledZ + Hz);
			const vec3 P2(OledX + Hx, ScreenY, OledZ - Hz);
			const vec3 P3(OledX - Hx, ScreenY, OledZ - Hz);
			EmitTri(OutGeometry.m_vOledScreenVertices, P0, UpN, vec2(OledUv.m_U0, OledUv.m_V1), P1, UpN, vec2(OledUv.m_U1, OledUv.m_V1), P2, UpN, vec2(OledUv.m_U1, OledUv.m_V0), WhiteCol, MAT_DIFFUSER);
			EmitTri(OutGeometry.m_vOledScreenVertices, P0, UpN, vec2(OledUv.m_U0, OledUv.m_V1), P2, UpN, vec2(OledUv.m_U1, OledUv.m_V0), P3, UpN, vec2(OledUv.m_U0, OledUv.m_V0), WhiteCol, MAT_DIFFUSER);
		}

		for(size_t Idx = 0; Idx < MaxBuildKeys; ++Idx)
		{
			const SKeyDef &KeyDef = Spec.m_vKeys[Idx];
			const int KeyIndex = static_cast<int>(Idx);
			const float Wx = OriginX + (KeyDef.m_X + KeyDef.m_W * 0.5f) * KEY_UNIT;
			const float Wz = OriginZ + (KeyDef.m_Y + KeyDef.m_H * 0.5f) * KEY_UNIT;
			const float LayoutNormX = std::clamp((KeyDef.m_X + KeyDef.m_W * 0.5f - MinX) / WidthU, 0.0f, 1.0f);

			// 轴体底座与十字轴心（不随键帽下移，保证按压/爆炸视图露出真实轴心）
			EmitBox(OutGeometry.m_vSwitchVertices, vec3(Wx, CaseH * 0.70f, Wz), vec3(0.32f, 0.15f, 0.32f), SwitchHousingColor, MAT_MATTE_RUBBER);
			EmitBox(OutGeometry.m_vSwitchVertices, vec3(Wx, CaseH * 0.83f, Wz), vec3(0.145f, 0.12f, 0.044f), SwitchStemColor, MAT_MATTE_RUBBER);
			EmitBox(OutGeometry.m_vSwitchVertices, vec3(Wx, CaseH * 0.83f, Wz), vec3(0.044f, 0.12f, 0.145f), SwitchStemColor, MAT_MATTE_RUBBER);

			const float CapW = KeyDef.m_W * KEY_UNIT - KEY_GAP;
			const float CapD = KeyDef.m_H * KEY_UNIT - KEY_GAP;
			const float ProfileHeight = KeyDef.m_RowProfile == 1 ? 0.305f : (KeyDef.m_RowProfile == 2 ? 0.265f : (KeyDef.m_RowProfile == 3 ? 0.245f : 0.275f));
			const float BaseY = CaseH * 0.74f;

			// 单键底灯散射垫（高于定位板顶面 6mm，消除任何斜视角深度冲突）
			AppendRgbHaloOctagon(OutGeometry.m_vRgbHaloVertices, vec3(Wx, CaseH * 0.62f + 0.0285f, Wz), KeyDef.m_W * KEY_UNIT * 0.60f, KeyDef.m_H * KEY_UNIT * 0.60f, KeyIndex);

			const SPackedUvRect &Uv = vPackedRaw[Idx];
			const float U0 = Uv.m_U0;
			const float U1 = Uv.m_U1;
			const float V0 = Uv.m_V0;
			const float V1 = Uv.m_V1;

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

		// 7: 右侧公模右手鼠标（1:1 移植 MouseCAD 参数化模型）
		//
		// 外形、按键分型线、滚轮槽、侧键位置全部来自 qm_mouse_shape（毫米制，见
		// keyboard3d/mouse_shape.h）。这里只负责把曲面铺成闭环实体。每一行 T 的截面
		// 分三段：
		//   顶面   中线 -> 分型腰线（解析法线，含滚轮槽与指腹浅槽）
		//   侧壁   腰线 -> 轮廓最外沿（BASE_LIP_Y），带一点向外的外鼓
		//   圆角   最外沿 -> 脚贴沿（内收 6%），四分之一圆
		// 一圈圈从鼻尖扫到尾端，底面用一张扇面封口。上一版把壳体拆成「侧裙环 + 底封口
		// + 顶面内承台 + 贴边发光带」四层薄壳，层间只差零点几个单位，深度测试在同一
		// 像素上来回胜出 —— 侧壁里侧那圈闪动的锯齿就是这么来的。这一版每处表面只生成
		// 一次，底光带只是侧壁同一批位置的另一段材质，不额外叠面。
		{
			const ColorRGBA MouseShellColor = CaseColor;
			const ColorRGBA MouseTriggerColor = ColorFromHexRgb(Palette.m_AlphaCapHex);
			const ColorRGBA MouseAccentColor = ColorFromHexRgb(Palette.m_AccentCapHex);

			const qm_mouse_shape::SParams &MsP = qm_mouse_shape::DefaultParams();
			const float MsScale = qm_mouse_shape::Scale(MsP);
			const float SkateY = qm_mouse_shape::SKATE_HEIGHT_MM * MsScale;
			const float CapLiftMm = 0.30f;
			const float CapThicknessMm = 1.45f;
			const float BeltClearance = 0.36f;
			// 底面与分型线共用的俯视中心（毫米）
			const float MsZCenterMm = (MsP.m_ButtonSplitT - 0.5f) * MsP.m_Length;

			const auto MsWorld = [&](const vec3 &Pm) -> vec3 {
				return vec3(MouseCenter.x + Pm.x * MsScale, Pm.y * MsScale, MouseCenter.z + Pm.z * MsScale);
			};
			const auto MsSurface = [&](float T, float U, bool Grooves, bool Wheel) -> vec3 {
				return qm_mouse_shape::EvalSurface(MsP, T, U, Grooves, Wheel);
			};
			const auto MsPoint = [&](float T, float U, bool Grooves = true, bool Wheel = true) -> vec3 {
				return MsWorld(MsSurface(T, U, Grooves, Wheel));
			};
			// 顶面法线：中心差分后统一朝上，避免跨过槽底时翻面。
			const auto MsNormal = [&](float T, float U, bool Grooves, bool Wheel) -> vec3 {
				constexpr float Eps = 1.0f / 256.0f;
				const vec3 Pm0 = MsSurface(std::max(0.0f, T - Eps), U, Grooves, Wheel);
				const vec3 Pm1 = MsSurface(std::min(1.0f, T + Eps), U, Grooves, Wheel);
				const vec3 Pu0 = MsSurface(T, std::max(-1.0f, U - Eps), Grooves, Wheel);
				const vec3 Pu1 = MsSurface(T, std::min(1.0f, U + Eps), Grooves, Wheel);
				vec3 N = cross(Pu1 - Pu0, Pm1 - Pm0);
				const float Len = length(N);
				if(Len <= 1e-9f)
					return vec3(0.0f, 1.0f, 0.0f);
				N = N / Len;
				return N.y < 0.0f ? (-N) : N;
			};

			struct SMsGrid
			{
				int m_Rows = 0;
				int m_Cols = 0;
				std::vector<vec3> m_vPos;
				std::vector<vec3> m_vNormal;
				size_t Index(const int R, const int C) const { return static_cast<size_t>(R) * m_Cols + C; }
				vec3 At(const int R, const int C) const { return m_vPos[Index(R, C)]; }
				vec3 NAt(const int R, const int C) const { return m_vNormal[Index(R, C)]; }
				void Resize(const int Rows, const int Cols)
				{
					m_Rows = Rows;
					m_Cols = Cols;
					m_vPos.assign(static_cast<size_t>(Rows) * Cols, vec3(0.0f, 0.0f, 0.0f));
					m_vNormal.assign(static_cast<size_t>(Rows) * Cols, vec3(0.0f, 1.0f, 0.0f));
				}
			};

			// 只发射给定行列区间的四边形，便于把侧壁底光带切到 diffuser 网格（位置共享）。
			// ColTo / RowTo 是「四边形列/行」的上界，最多到 m_Cols-1 / m_Rows-1。
			const auto EmitGridRange = [&](std::vector<GL_SVertex3D> &vDest, const SMsGrid &G,
							   const int RowFrom, const int RowTo, const int ColFrom, const int ColTo,
							   const GL_SColor &Col, const float MatKey) {
				const float ColSpan = static_cast<float>(std::max(1, G.m_Cols - 1));
				const float RowSpan = static_cast<float>(std::max(1, G.m_Rows - 1));
				const int RowLimit = std::min(RowTo, G.m_Rows - 1);
				const int ColLimit = std::min(ColTo, G.m_Cols - 1);
				for(int R = std::max(0, RowFrom); R < RowLimit; ++R)
				{
					const float V0 = static_cast<float>(R) / RowSpan;
					const float V1 = static_cast<float>(R + 1) / RowSpan;
					for(int C = std::max(0, ColFrom); C < ColLimit; ++C)
					{
						const float S0 = static_cast<float>(C) / ColSpan;
						const float S1 = static_cast<float>(C + 1) / ColSpan;
						const vec3 P00 = G.At(R, C), P10 = G.At(R + 1, C);
						const vec3 P11 = G.At(R + 1, C + 1), P01 = G.At(R, C + 1);
						const vec3 N00 = G.NAt(R, C), N10 = G.NAt(R + 1, C);
						const vec3 N11 = G.NAt(R + 1, C + 1), N01 = G.NAt(R, C + 1);
						EmitOrientedTri(vDest, P00, P10, P11, N00, N10, N11,
							vec2(S0, V0), vec2(S0, V1), vec2(S1, V1), Col, MatKey, N00 + N10 + N11);
						EmitOrientedTri(vDest, P00, P11, P01, N00, N11, N01,
							vec2(S0, V0), vec2(S1, V1), vec2(S1, V0), Col, MatKey, N00 + N11 + N01);
					}
				}
			};

			const GL_SColor BodyTopCol = ToGlColor(MouseShellColor);
			const GL_SColor BodyWallCol = ToGlColor(ScaleColorRgb(LowerCaseColor, 0.95f));
			const GL_SColor BodyBaseCol = ToGlColor(ScaleColorRgb(LowerCaseColor, 0.62f));
			const GL_SColor GlowCol = ToGlColor(DiffuserColor);
			const float GlowMat = BacklightEnabled ? MAT_DIFFUSER : MAT_MATTE_RUBBER;
			const bool Rainbow = Palette.m_RainbowPastel && BacklightEnabled;
			(void)BodyWallCol;

			// 截面列划分：从左侧脚贴沿绕过顶面到右侧脚贴沿的一条闭合弧。
			// 每一列由 q = C / MsQuadCols 参数化，s = 2q - 1 是带符号的横向位置：
			// |s| <= MsTopFrac 走解析顶面（肩部圆弧、侧裙内收、横向倾角全由 EvalSurface
			// 给出），之后走四分之一圆底圆角落到脚贴面。左右严格镜像，中线独占一列。
			constexpr int MsRows = 52;
			constexpr int MsTopCols = 24;
			constexpr int MsFilletCols = 3;
			constexpr int MsQuadCols = 2 * (MsTopCols + MsFilletCols);
			constexpr int MsCols = MsQuadCols + 1;
			constexpr float MsTopFrac = static_cast<float>(MsTopCols) / static_cast<float>(MsTopCols + MsFilletCols);
			// 底光带：两侧最外 2 段顶面（侧裙下沿），与顶面同批位置
			constexpr int MsGlowQuads = 2;

			// 左右键的纵向覆盖范围（顶面下沉与按键板本身共用同一份）。
			// 前唇位置 = 中脊顶面正好升到分型腰线的那一点。
			const float CapFrontT = qm_mouse_shape::SolveFrontLipT(MsP, BeltClearance);
			const float CapRearT = qm_mouse_shape::SplitSeamCurveT(MsP, 0.45f) - 0.007f;
			// 纵向采样区间：MouseCAD 的顶面宽度在 t = 0 / t = 1 收到 0.35mm 保底，
			// 直接采到端点会得到一个针尖。窗口收在保险杠与尾跟之内，两端各补一张
			// 端面，读起来才是圆钝的鼻头与后跟。
			constexpr float MsTStart = 0.020f;
			constexpr float MsTEnd = 0.982f;

			struct SMsRow
			{
				float m_T = 0.0f;
				float m_CapOuterU = 1.0f;
				vec3 m_EdgeMm = vec3(0.0f, 0.0f, 0.0f);
				vec3 m_BaseMm = vec3(0.0f, 0.0f, 0.0f);
				// 按键区顶面下沉量（毫米）：左右键才是那一块真正的外表面，壳体在它们
				// 下面是内凹的微动支架。不沉下去，两片共面就会闪烁。
				float m_TopDropMm = 0.0f;
			};

			std::vector<SMsRow> vRows(static_cast<size_t>(MsRows) + 1);
			for(int R = 0; R <= MsRows; ++R)
			{
				const float F = static_cast<float>(R) / static_cast<float>(MsRows);
				const float T = qm_mouse_shape::Lerp(MsTStart, MsTEnd, F);
				SMsRow &Row = vRows[R];
				Row.m_T = T;
				Row.m_CapOuterU = std::max(0.30f, std::min(
									  qm_mouse_shape::SolveOuterUAtBelt(MsP, false, T, BeltClearance),
									  qm_mouse_shape::SolveOuterUAtBelt(MsP, true, T, BeltClearance)));
				Row.m_EdgeMm = MsSurface(T, 1.0f, false, false);
				// 底圆角低点：轮廓内收 6%，落到脚贴面
				Row.m_BaseMm = vec3(Row.m_EdgeMm.x * 0.94f, qm_mouse_shape::SKATE_HEIGHT_MM,
					MsZCenterMm + (Row.m_EdgeMm.z - MsZCenterMm) * 0.986f);
				// 下沉只在左右键真正盖住的纵向区间内，两端各留一段过渡，避免台阶
				const float DropIn = qm_mouse_shape::SmoothStep(CapFrontT, CapFrontT + 0.018f, T);
				const float DropOut = 1.0f - qm_mouse_shape::SmoothStep(CapRearT - 0.018f, CapRearT, T);
				Row.m_TopDropMm = 1.30f * DropIn * DropOut;
			}

			SMsGrid MsBody;
			MsBody.Resize(MsRows + 1, MsCols);
			std::vector<bool> vAnalyticNormal(static_cast<size_t>(MsRows + 1) * MsCols, false);

			for(int R = 0; R <= MsRows; ++R)
			{
				const SMsRow &Row = vRows[R];
				const float T = Row.m_T;
				for(int C = 0; C <= MsQuadCols; ++C)
				{
					const float Sg = 2.0f * (static_cast<float>(C) / static_cast<float>(MsQuadCols)) - 1.0f;
					const float AbsS = std::abs(Sg);
					const float Side = Sg < 0.0f ? -1.0f : 1.0f;
					vec3 Pm;
					if(AbsS <= MsTopFrac)
					{
						// 顶面：中线 -> 轮廓最外沿。列按 |U| = a^1.14 分布：X 按 |U|^0.88
						// 缩放，反解后边缘采样更密，肩部圆弧与侧裙下沿才不会被拉成折线。
						const float AbsU = std::pow(AbsS / MsTopFrac, 1.14f);
						Pm = MsSurface(T, Side * AbsU, true, true);
						// 按键覆盖区间下沉；越靠外壳沿下沉越少，壳沿始终留在 BASE_LIP_Y。
						const float CapU = std::min(Row.m_CapOuterU, 0.92f);
						const float RimFade = 1.0f - qm_mouse_shape::SmoothStep(CapU - 0.06f, CapU, AbsU);
						const float Drop = Row.m_TopDropMm * RimFade;
						Pm.y = std::max(qm_mouse_shape::BASE_LIP_Y_MM, Pm.y - Drop);
						if(Drop <= 1e-4f)
						{
							MsBody.m_vNormal[MsBody.Index(R, C)] = MsNormal(T, Side * AbsU, true, true);
							vAnalyticNormal[MsBody.Index(R, C)] = true;
						}
					}
					else
					{
						// 底圆角：壳沿 -> 脚贴沿，四分之一圆内收
						const float Ff = (AbsS - MsTopFrac) / (1.0f - MsTopFrac);
						const float Angle = Ff * (PI_F * 0.5f);
						const float Horiz = std::sin(Angle);
						const float Vert = 1.0f - std::cos(Angle);
						Pm = vec3(qm_mouse_shape::Lerp(Row.m_BaseMm.x, Row.m_EdgeMm.x, Horiz) * Side,
							qm_mouse_shape::Lerp(Row.m_BaseMm.y, qm_mouse_shape::BASE_LIP_Y_MM, Vert),
							qm_mouse_shape::Lerp(Row.m_BaseMm.z, Row.m_EdgeMm.z, Horiz));
					}
					MsBody.m_vPos[MsBody.Index(R, C)] = MsWorld(Pm);
				}
			}

			// 下沉段与底圆角用位置差分算法线；顶面其余列保留解析法线，于是分型腰线
			// 与肩部圆弧都保持真实的曲率。
			for(int R = 0; R <= MsRows; ++R)
			{
				for(int C = 0; C < MsCols; ++C)
				{
					if(vAnalyticNormal[MsBody.Index(R, C)])
						continue;
					const int R0 = std::max(0, R - 1), R1 = std::min(MsRows, R + 1);
					const int C0 = std::max(0, C - 1), C1 = std::min(MsCols - 1, C + 1);
					const vec3 Dr = MsBody.At(R1, C) - MsBody.At(R0, C);
					const vec3 Dc = MsBody.At(R, C1) - MsBody.At(R, C0);
					vec3 N = cross(Dc, Dr);
					const float Len = length(N);
					if(Len <= 1e-9f)
						continue;
					N = N / Len;
					const vec3 P = MsBody.At(R, C);
					const vec3 OutW(P.x - MouseCenter.x, 0.0f, P.z - MouseCenter.z);
					if(dot(N, OutW) < 0.0f)
						N = -N;
					MsBody.m_vNormal[MsBody.Index(R, C)] = N;
				}
			}

			// 机身：顶面 + 底圆角（跳开底光带那两段）
			{
				EmitGridRange(OutGeometry.m_vMouseCaseVertices, MsBody, 0, MsRows, 0, MsGlowQuads, BodyTopCol, MAT_CNC_CASE);
				EmitGridRange(OutGeometry.m_vMouseCaseVertices, MsBody, 0, MsRows, MsGlowQuads, MsQuadCols - MsGlowQuads, BodyTopCol, MAT_CNC_CASE);
				EmitGridRange(OutGeometry.m_vMouseCaseVertices, MsBody, 0, MsRows, MsQuadCols - MsGlowQuads, MsQuadCols, BodyTopCol, MAT_CNC_CASE);
			}

			// 底光带：同一批位置换漫射体材质，不与外壳叠面，也就不会有深度竞争
			{
				if(Rainbow)
				{
					for(int R = 0; R < MsRows; ++R)
					{
						const GL_SColor RowCol = ToGlColor(SamplePastelRainbowColor(static_cast<float>(R) / static_cast<float>(MsRows)));
						EmitGridRange(OutGeometry.m_vMouseDiffuserVertices, MsBody, R, R + 1, 0, MsGlowQuads, RowCol, GlowMat);
						EmitGridRange(OutGeometry.m_vMouseDiffuserVertices, MsBody, R, R + 1, MsQuadCols - MsGlowQuads, MsQuadCols, RowCol, GlowMat);
					}
				}
				else
				{
					EmitGridRange(OutGeometry.m_vMouseDiffuserVertices, MsBody, 0, MsRows, 0, MsGlowQuads, GlowCol, GlowMat);
					EmitGridRange(OutGeometry.m_vMouseDiffuserVertices, MsBody, 0, MsRows, MsQuadCols - MsGlowQuads, MsQuadCols, GlowCol, GlowMat);
				}
			}

			// 鼻头 / 后跟端面：把首末两行的截面用一张扇面封住。MouseCAD 的保险杠与尾跟
			// 就是这样收口的（外侧向前/向后微凸 0.6mm，读起来是圆钝的壳口而不是一刀切）。
			for(const int EndRow : {0, MsRows})
			{
				const bool Front = EndRow == 0;
				vec3 Apex(0.0f, 0.0f, 0.0f);
				for(int C = 0; C <= MsQuadCols; ++C)
					Apex = Apex + MsBody.At(EndRow, C);
				Apex = Apex / static_cast<float>(MsQuadCols + 1);
				Apex.z += (Front ? -0.60f : 0.60f) * MsScale;
				const vec3 RefN(0.0f, 0.0f, Front ? -1.0f : 1.0f);
				for(int C = 0; C < MsQuadCols; ++C)
				{
					const vec3 P0 = MsBody.At(EndRow, C);
					const vec3 P1 = MsBody.At(EndRow, C + 1);
					EmitOrientedTri(OutGeometry.m_vMouseCaseVertices, Apex, P0, P1, RefN, RefN, RefN,
						vec2(0.5f, 0.5f), vec2(0.0f, 0.0f), vec2(1.0f, 0.0f), BodyWallCol, MAT_CNC_CASE, RefN);
				}
			}

			// 底面：底圆角低点一圈到中心的一张扇面（与圆角共享同一批位置）。
			// 环直接按行取点，行数改了也不会和底圆角错位。
			{
				const vec3 DownN(0.0f, -1.0f, 0.0f);
				const vec3 BaseCenter(MouseCenter.x, SkateY, MouseCenter.z);
				std::vector<vec3> vRing;
				vRing.reserve(static_cast<size_t>(MsRows) * 2 + 2);
				for(int i = 0; i <= MsRows; ++i)
					vRing.push_back(MsWorld(vRows[i].m_BaseMm));
				for(int i = MsRows; i >= 1; --i)
				{
					const SMsRow &Row = vRows[i];
					vRing.push_back(MsWorld(vec3(-Row.m_BaseMm.x, Row.m_BaseMm.y, Row.m_BaseMm.z)));
				}
				for(size_t i = 0; i < vRing.size(); ++i)
				{
					const vec3 &A = vRing[i];
					const vec3 &B = vRing[(i + 1) % vRing.size()];
					EmitOrientedTri(OutGeometry.m_vMouseCaseVertices, BaseCenter, A, B, DownN, DownN, DownN,
						vec2(0.5f, 0.5f), vec2(0.0f, 0.0f), vec2(1.0f, 0.0f), BodyBaseCol, MAT_CNC_CASE, DownN);
				}
			}

			// ---- 左右键：悬浮 0.30mm 的独立厚板，外缘压住分型腰线 ----
			struct SMouseCapInfo
			{
				vec3 m_Min;
				vec3 m_Max;
				vec3 m_Center;
			};
			SMouseCapInfo aCapInfo[2];

			for(int SideIdx = 0; SideIdx < 2; ++SideIdx)
			{
				const bool IsLeft = SideIdx == 0;
				const float Side = IsLeft ? -1.0f : 1.0f;
				const int KeyIndex = static_cast<int>(MaxBuildKeys + (IsLeft ? 0 : 1));
				const GL_SColor CapCol = ToGlColor(MouseTriggerColor);
				const GL_SColor CapRimCol = ToGlColor(ScaleColorRgb(MouseTriggerColor, 0.86f));
				const GL_SColor CapBotCol = ToGlColor(ScaleColorRgb(MouseTriggerColor, 0.72f));

				const float CapRearTSide = qm_mouse_shape::SplitSeamCurveT(MsP, Side * 0.45f) - 0.007f;
				constexpr int CapRows = 18;
				constexpr int CapCols = 10;
				SMsGrid CapTop;
				CapTop.Resize(CapRows + 1, CapCols + 1);
				SMsGrid CapBottom;
				CapBottom.Resize(CapRows + 1, CapCols + 1);

				for(int R = 0; R <= CapRows; ++R)
				{
					const float RF = static_cast<float>(R) / static_cast<float>(CapRows);
					const float T = qm_mouse_shape::Lerp(CapFrontT, CapRearTSide, RF);
					const float UIn = qm_mouse_shape::InnerButtonEdgeU(T) + 0.004f;
					const float UBelt = std::max(qm_mouse_shape::SolveOuterUAtBelt(MsP, !IsLeft, T, BeltClearance), UIn + 0.05f);
					for(int C = 0; C <= CapCols; ++C)
					{
						const float CF = static_cast<float>(C) / static_cast<float>(CapCols);
						const float AbsU = qm_mouse_shape::Lerp(UIn, std::min(UBelt, 0.99f), CF);
						const vec3 Pm = MsSurface(T, Side * AbsU, true, true);
						const vec3 N = MsNormal(T, Side * AbsU, true, true);
						// 顶面抬 0.30mm；底面下沉一块厚度，但绝不穿到分型腰线以下
						const float BeltFloor = qm_mouse_shape::ButtonBeltY(MsP, T, Side * AbsU) - 0.10f;
						CapTop.m_vPos[CapTop.Index(R, C)] = MsWorld(vec3(Pm.x, Pm.y + CapLiftMm, Pm.z));
						CapTop.m_vNormal[CapTop.Index(R, C)] = N;
						CapBottom.m_vPos[CapBottom.Index(R, C)] = MsWorld(vec3(Pm.x, std::max(BeltFloor, Pm.y - CapThicknessMm), Pm.z));
						CapBottom.m_vNormal[CapBottom.Index(R, C)] = -N;
					}
				}

				EmitGridRange(OutGeometry.m_vMouseSkirtVertices, CapTop, 0, CapRows, 0, CapCols, CapCol, static_cast<float>(KeyIndex));
				EmitGridRange(OutGeometry.m_vMouseSkirtVertices, CapBottom, 0, CapRows, 0, CapCols, CapBotCol, static_cast<float>(KeyIndex));

				// 四周包边：外缘（压分型线）/ 内缘（发丝缝）/ 前唇 / 后缝
				{
					const vec3 OutN(Side, 0.0f, 0.0f);
					const vec3 InN(-Side, 0.0f, 0.0f);
					const vec3 FrontN(0.0f, 0.0f, -1.0f);
					const vec3 RearN(0.0f, 0.0f, 1.0f);
					const auto EmitCapWallCol = [&](const int Col, const vec3 &RefN) {
						for(int R = 0; R < CapRows; ++R)
						{
							const vec3 T0 = CapTop.At(R, Col), T1 = CapTop.At(R + 1, Col);
							const vec3 B0 = CapBottom.At(R, Col), B1 = CapBottom.At(R + 1, Col);
							EmitOrientedTri(OutGeometry.m_vMouseSkirtVertices, B0, T0, T1, RefN, RefN, RefN,
								vec2(0.0f, 0.0f), vec2(0.0f, 1.0f), vec2(1.0f, 1.0f), CapRimCol, static_cast<float>(KeyIndex), RefN);
							EmitOrientedTri(OutGeometry.m_vMouseSkirtVertices, B0, T1, B1, RefN, RefN, RefN,
								vec2(0.0f, 0.0f), vec2(1.0f, 1.0f), vec2(1.0f, 0.0f), CapRimCol, static_cast<float>(KeyIndex), RefN);
						}
					};
					const auto EmitCapWallRow = [&](const int Row, const vec3 &RefN) {
						for(int C = 0; C < CapCols; ++C)
						{
							const vec3 T0 = CapTop.At(Row, C), T1 = CapTop.At(Row, C + 1);
							const vec3 B0 = CapBottom.At(Row, C), B1 = CapBottom.At(Row, C + 1);
							EmitOrientedTri(OutGeometry.m_vMouseSkirtVertices, B0, T0, T1, RefN, RefN, RefN,
								vec2(0.0f, 0.0f), vec2(0.0f, 1.0f), vec2(1.0f, 1.0f), CapRimCol, static_cast<float>(KeyIndex), RefN);
							EmitOrientedTri(OutGeometry.m_vMouseSkirtVertices, B0, T1, B1, RefN, RefN, RefN,
								vec2(0.0f, 0.0f), vec2(1.0f, 1.0f), vec2(1.0f, 0.0f), CapRimCol, static_cast<float>(KeyIndex), RefN);
						}
					};
					EmitCapWallCol(CapCols, OutN);
					EmitCapWallCol(0, InN);
					EmitCapWallRow(0, FrontN);
					EmitCapWallRow(CapRows, RearN);
				}

				// 拾取盒：直接取按键板顶面的实际包络
				vec3 MinP(1e6f, 1e6f, 1e6f), MaxP(-1e6f, -1e6f, -1e6f);
				for(int R = 0; R <= CapRows; ++R)
				{
					for(int C = 0; C <= CapCols; ++C)
					{
						const vec3 P = CapTop.At(R, C);
						MinP = vec3(std::min(MinP.x, P.x), std::min(MinP.y, P.y), std::min(MinP.z, P.z));
						MaxP = vec3(std::max(MaxP.x, P.x), std::max(MaxP.y, P.y), std::max(MaxP.z, P.z));
					}
				}
				aCapInfo[SideIdx].m_Min = MinP;
				aCapInfo[SideIdx].m_Max = MaxP;
				aCapInfo[SideIdx].m_Center = (MinP + MaxP) * 0.5f;

				// 指腹图集贴图：沿按键板顶面弯曲贴合，抬到按键板上方避免与壳体 z-fighting
				const size_t PlacementIdx = MaxBuildKeys + (IsLeft ? 0 : 1);
				const SPackedUvRect &CapUv = vPackedRaw[PlacementIdx];
				{
					constexpr int DecalT = 6;
					constexpr int DecalU = 6;
					const float Dt0 = 0.090f, Dt1 = 0.320f;
					const float Du0 = IsLeft ? -0.82f : 0.25f;
					const float Du1 = IsLeft ? -0.25f : 0.82f;
					const GL_SColor WhiteCol(255, 255, 255, 255);
					// 贴图面板浮在按键板顶面之上 0.12mm：既压得住 z-fighting，又不会读成
					// 一块浮起来的塑料片（旧实现是 0.0155 世界单位，按当前缩放约 0.12mm）。
					const vec3 Lift(0.0f, (CapLiftMm + 0.12f) * MsScale, 0.0f);
					for(int it = 0; it < DecalT; ++it)
					{
						const float Ft0 = static_cast<float>(it) / static_cast<float>(DecalT);
						const float Ft1 = static_cast<float>(it + 1) / static_cast<float>(DecalT);
						const float Ta = Dt0 + (Dt1 - Dt0) * Ft0;
						const float Tb = Dt0 + (Dt1 - Dt0) * Ft1;
						const float Vv0 = CapUv.m_V0 + (CapUv.m_V1 - CapUv.m_V0) * Ft0;
						const float Vv1 = CapUv.m_V0 + (CapUv.m_V1 - CapUv.m_V0) * Ft1;
						for(int iu = 0; iu < DecalU; ++iu)
						{
							const float Fu0 = static_cast<float>(iu) / static_cast<float>(DecalU);
							const float Fu1 = static_cast<float>(iu + 1) / static_cast<float>(DecalU);
							const float Ua = Du0 + (Du1 - Du0) * Fu0;
							const float Ub = Du0 + (Du1 - Du0) * Fu1;
							const float Uu0 = CapUv.m_U0 + (CapUv.m_U1 - CapUv.m_U0) * Fu0;
							const float Uu1 = CapUv.m_U0 + (CapUv.m_U1 - CapUv.m_U0) * Fu1;
							const vec3 Q00 = MsPoint(Ta, Ua, true, true) + Lift;
							const vec3 Q10 = MsPoint(Tb, Ua, true, true) + Lift;
							const vec3 Q11 = MsPoint(Tb, Ub, true, true) + Lift;
							const vec3 Q01 = MsPoint(Ta, Ub, true, true) + Lift;
							const vec3 N00 = MsNormal(Ta, Ua, true, true);
							const vec3 N10 = MsNormal(Tb, Ua, true, true);
							const vec3 N11 = MsNormal(Tb, Ub, true, true);
							const vec3 N01 = MsNormal(Ta, Ub, true, true);
							EmitOrientedTri(OutGeometry.m_vMouseTopVertices, Q00, Q10, Q11, N00, N10, N11,
								vec2(Uu0, Vv0), vec2(Uu0, Vv1), vec2(Uu1, Vv1), WhiteCol, static_cast<float>(KeyIndex), N00);
							EmitOrientedTri(OutGeometry.m_vMouseTopVertices, Q00, Q11, Q01, N00, N11, N01,
								vec2(Uu0, Vv0), vec2(Uu1, Vv1), vec2(Uu1, Vv0), WhiteCol, static_cast<float>(KeyIndex), N00);
						}
					}
				}
			}

			// 内部光学传感器 PCB 与微动开关（只在爆炸视图展开时现身）
			EmitClosedRoundedPrism(OutGeometry.m_vMousePcbVertices, vec3(MouseCenter.x, 0.25f, MouseCenter.z + 0.06f), 1.02f, 2.28f, 0.045f, 0.38f, 0.008f, 0.008f, 4, PcbColor, MAT_MATTE_RUBBER);
			EmitCylinderY(OutGeometry.m_vMousePcbVertices, vec3(MouseCenter.x, 0.28f, MouseCenter.z + 0.14f), 0.16f, 0.16f, 0.05f, 16, false, RubberColor, MAT_MATTE_RUBBER);
			EmitBox(OutGeometry.m_vMouseSwitchVertices, vec3(MouseCenter.x - 0.42f, 0.33f, MouseCenter.z - 0.88f), vec3(0.20f, 0.12f, 0.36f), SwitchHousingColor, MAT_MATTE_RUBBER);
			EmitBox(OutGeometry.m_vMouseSwitchVertices, vec3(MouseCenter.x - 0.42f, 0.405f, MouseCenter.z - 0.90f), vec3(0.06f, 0.04f, 0.06f), SwitchStemColor, MAT_MATTE_RUBBER);
			EmitBox(OutGeometry.m_vMouseSwitchVertices, vec3(MouseCenter.x + 0.42f, 0.33f, MouseCenter.z - 0.88f), vec3(0.20f, 0.12f, 0.36f), SwitchHousingColor, MAT_MATTE_RUBBER);
			EmitBox(OutGeometry.m_vMouseSwitchVertices, vec3(MouseCenter.x + 0.42f, 0.405f, MouseCenter.z - 0.90f), vec3(0.06f, 0.04f, 0.06f), SwitchStemColor, MAT_MATTE_RUBBER);

			// DPI 微指示点（落在滚轮后方中脊上）
			{
				const vec3 DpiPt = MsPoint(0.362f, 0.0f, true, true);
				EmitCylinderY(OutGeometry.m_vMouseSkirtVertices, vec3(DpiPt.x, DpiPt.y + 0.004f, DpiPt.z), 0.022f, 0.022f, 0.012f, 12, false, DiffuserColor, BacklightEnabled ? MAT_DIFFUSER : MAT_MATTE_RUBBER);
			}

			// 商业级静音微纹电竞滚轮（毫米尺寸来自 qm_mouse_shape）
			const auto EmitCommercialScrollWheel = [&](std::vector<GL_SVertex3D> &vOut, const vec3 &Center, float Radius, float Width, int KeyIndex) {
				constexpr int Segs = 48;
				const float HalfW = Width * 0.5f;
				const float ChamferW = HalfW * 0.80f;
				const float BevelR = Radius * 0.90f;
				const float HubOuterR = Radius * 0.72f;
				const float HubInnerR = Radius * 0.44f;

				const GL_SColor TireCol = ToGlColor(ScaleColorRgb(RubberColor, 1.08f));
				const GL_SColor ShoulderCol = ToGlColor(ScaleColorRgb(RubberColor, 0.92f));
				const GL_SColor HubRingCol = ToGlColor(UsbMetalColor);
				const GL_SColor HubCenterCol = ToGlColor(ScaleColorRgb(LowerCaseColor, 0.95f));
				const vec3 LeftC(Center.x - ChamferW, Center.y, Center.z);
				const vec3 RightC(Center.x + ChamferW, Center.y, Center.z);
				const vec3 LeftN(-1.0f, 0.0f, 0.0f);
				const vec3 RightN(1.0f, 0.0f, 0.0f);

				for(int i = 0; i < Segs; ++i)
				{
					const int Next = (i + 1) % Segs;
					const float A0 = (static_cast<float>(i) / static_cast<float>(Segs)) * (PI_F * 2.0f);
					const float A1 = (static_cast<float>(Next) / static_cast<float>(Segs)) * (PI_F * 2.0f);
					const float Tread0 = 1.0f - 0.016f * (0.5f - 0.5f * std::cos(A0 * 24.0f));
					const float Tread1 = 1.0f - 0.016f * (0.5f - 0.5f * std::cos(A1 * 24.0f));
					const float R0 = Radius * Tread0;
					const float R1 = Radius * Tread1;

					const vec3 N0 = normalize(vec3(0.0f, std::cos(A0), std::sin(A0)));
					const vec3 N1 = normalize(vec3(0.0f, std::cos(A1), std::sin(A1)));
					const vec3 ShN0L = normalize(vec3(-0.55f, std::cos(A0), std::sin(A0)));
					const vec3 ShN1L = normalize(vec3(-0.55f, std::cos(A1), std::sin(A1)));
					const vec3 ShN0R = normalize(vec3(0.55f, std::cos(A0), std::sin(A0)));
					const vec3 ShN1R = normalize(vec3(0.55f, std::cos(A1), std::sin(A1)));

					const vec3 TL0(Center.x - ChamferW, Center.y + std::cos(A0) * R0, Center.z + std::sin(A0) * R0);
					const vec3 TL1(Center.x - ChamferW, Center.y + std::cos(A1) * R1, Center.z + std::sin(A1) * R1);
					const vec3 TR0(Center.x + ChamferW, Center.y + std::cos(A0) * R0, Center.z + std::sin(A0) * R0);
					const vec3 TR1(Center.x + ChamferW, Center.y + std::cos(A1) * R1, Center.z + std::sin(A1) * R1);
					const vec3 BL0(Center.x - HalfW, Center.y + std::cos(A0) * BevelR, Center.z + std::sin(A0) * BevelR);
					const vec3 BL1(Center.x - HalfW, Center.y + std::cos(A1) * BevelR, Center.z + std::sin(A1) * BevelR);
					const vec3 BR0(Center.x + HalfW, Center.y + std::cos(A0) * BevelR, Center.z + std::sin(A0) * BevelR);
					const vec3 BR1(Center.x + HalfW, Center.y + std::cos(A1) * BevelR, Center.z + std::sin(A1) * BevelR);
					const vec3 HL0(Center.x - HalfW, Center.y + std::cos(A0) * HubOuterR, Center.z + std::sin(A0) * HubOuterR);
					const vec3 HL1(Center.x - HalfW, Center.y + std::cos(A1) * HubOuterR, Center.z + std::sin(A1) * HubOuterR);
					const vec3 HR0(Center.x + HalfW, Center.y + std::cos(A0) * HubOuterR, Center.z + std::sin(A0) * HubOuterR);
					const vec3 HR1(Center.x + HalfW, Center.y + std::cos(A1) * HubOuterR, Center.z + std::sin(A1) * HubOuterR);
					const vec3 CL0(Center.x - ChamferW * 0.88f, Center.y + std::cos(A0) * HubInnerR, Center.z + std::sin(A0) * HubInnerR);
					const vec3 CL1(Center.x - ChamferW * 0.88f, Center.y + std::cos(A1) * HubInnerR, Center.z + std::sin(A1) * HubInnerR);
					const vec3 CR0(Center.x + ChamferW * 0.88f, Center.y + std::cos(A0) * HubInnerR, Center.z + std::sin(A0) * HubInnerR);
					const vec3 CR1(Center.x + ChamferW * 0.88f, Center.y + std::cos(A1) * HubInnerR, Center.z + std::sin(A1) * HubInnerR);

					EmitOrientedTri(vOut, TL0, TL1, TR0, N0, N1, N0, vec2(0.0f, 0.0f), vec2(0.0f, 1.0f), vec2(1.0f, 0.0f), TireCol, static_cast<float>(KeyIndex), N0);
					EmitOrientedTri(vOut, TR0, TL1, TR1, N0, N1, N1, vec2(1.0f, 0.0f), vec2(0.0f, 1.0f), vec2(1.0f, 1.0f), TireCol, static_cast<float>(KeyIndex), N0);
					EmitOrientedTri(vOut, BL0, BL1, TL0, ShN0L, ShN1L, N0, vec2(0.0f, 0.0f), vec2(1.0f, 0.0f), vec2(0.0f, 1.0f), ShoulderCol, static_cast<float>(KeyIndex), ShN0L);
					EmitOrientedTri(vOut, BL1, TL1, TL0, ShN1L, N1, N0, vec2(1.0f, 0.0f), vec2(1.0f, 1.0f), vec2(0.0f, 1.0f), ShoulderCol, static_cast<float>(KeyIndex), ShN0L);
					EmitOrientedTri(vOut, TR0, TR1, BR0, N0, N1, ShN0R, vec2(0.0f, 0.0f), vec2(1.0f, 0.0f), vec2(0.0f, 1.0f), ShoulderCol, static_cast<float>(KeyIndex), ShN0R);
					EmitOrientedTri(vOut, TR1, BR1, BR0, N1, ShN1R, ShN0R, vec2(1.0f, 0.0f), vec2(1.0f, 1.0f), vec2(0.0f, 1.0f), ShoulderCol, static_cast<float>(KeyIndex), ShN0R);

					EmitOrientedTri(vOut, BL0, HL0, BL1, LeftN, LeftN, LeftN, vec2(0.0f, 0.0f), vec2(0.0f, 1.0f), vec2(1.0f, 0.0f), ShoulderCol, static_cast<float>(KeyIndex), LeftN);
					EmitOrientedTri(vOut, BL1, HL0, HL1, LeftN, LeftN, LeftN, vec2(1.0f, 0.0f), vec2(0.0f, 1.0f), vec2(1.0f, 1.0f), ShoulderCol, static_cast<float>(KeyIndex), LeftN);
					EmitOrientedTri(vOut, HL0, CL0, HL1, LeftN, LeftN, LeftN, vec2(0.0f, 0.0f), vec2(0.0f, 1.0f), vec2(1.0f, 0.0f), HubRingCol, static_cast<float>(KeyIndex), LeftN);
					EmitOrientedTri(vOut, HL1, CL0, CL1, LeftN, LeftN, LeftN, vec2(1.0f, 0.0f), vec2(0.0f, 1.0f), vec2(1.0f, 1.0f), HubRingCol, static_cast<float>(KeyIndex), LeftN);
					EmitOrientedTri(vOut, LeftC, CL1, CL0, LeftN, LeftN, LeftN, vec2(0.5f, 0.5f), vec2(0.0f, 1.0f), vec2(0.0f, 0.0f), HubCenterCol, static_cast<float>(KeyIndex), LeftN);

					EmitOrientedTri(vOut, BR0, BR1, HR0, RightN, RightN, RightN, vec2(0.0f, 0.0f), vec2(1.0f, 0.0f), vec2(0.0f, 1.0f), ShoulderCol, static_cast<float>(KeyIndex), RightN);
					EmitOrientedTri(vOut, BR1, HR1, HR0, RightN, RightN, RightN, vec2(1.0f, 0.0f), vec2(1.0f, 1.0f), vec2(0.0f, 1.0f), ShoulderCol, static_cast<float>(KeyIndex), RightN);
					EmitOrientedTri(vOut, HR0, HR1, CR0, RightN, RightN, RightN, vec2(0.0f, 0.0f), vec2(1.0f, 0.0f), vec2(0.0f, 1.0f), HubRingCol, static_cast<float>(KeyIndex), RightN);
					EmitOrientedTri(vOut, HR1, CR1, CR0, RightN, RightN, RightN, vec2(1.0f, 0.0f), vec2(1.0f, 1.0f), vec2(0.0f, 1.0f), HubRingCol, static_cast<float>(KeyIndex), RightN);
					EmitOrientedTri(vOut, RightC, CR0, CR1, RightN, RightN, RightN, vec2(0.5f, 0.5f), vec2(0.0f, 0.0f), vec2(0.0f, 1.0f), HubCenterCol, static_cast<float>(KeyIndex), RightN);
				}
			};

			for(size_t m = 0; m < MouseBtnCount; ++m)
			{
				const auto &Mb = s_aMouseBlueprints[m];
				const size_t PlacementIdx = MaxBuildKeys + m;
				const int KeyIndex = static_cast<int>(PlacementIdx);
				const SPackedUvRect &Uv = vPackedRaw[PlacementIdx];
				const ColorRGBA PartColor = Mb.m_Accent ? MouseAccentColor : MouseTriggerColor;

				float BoundMinX = 0.0f, BoundMinY = 0.0f, BoundMinZ = 0.0f;
				float BoundMaxX = 0.0f, BoundMaxY = 0.0f, BoundMaxZ = 0.0f;
				vec3 CenterPt(MouseCenter.x, 0.5f, MouseCenter.z);

				if(Mb.m_DdnetKey == KEY_MOUSE_1 || Mb.m_DdnetKey == KEY_MOUSE_2)
				{
					// 左右键的网格与拾取盒在上面按 cap 生成时就已算好，这里只取包络。
					const SMouseCapInfo &Info = aCapInfo[Mb.m_DdnetKey == KEY_MOUSE_1 ? 0 : 1];
					BoundMinX = Info.m_Min.x;
					BoundMinY = Info.m_Min.y - 0.02f;
					BoundMinZ = Info.m_Min.z;
					BoundMaxX = Info.m_Max.x;
					BoundMaxY = Info.m_Max.y + 0.02f;
					BoundMaxZ = Info.m_Max.z;
					CenterPt = Info.m_Center;
				}
				else if(Mb.m_DdnetKey == KEY_MOUSE_3)
				{
					const float WheelT = (qm_mouse_shape::WHEEL_SLOT_T_START + qm_mouse_shape::WHEEL_SLOT_T_END) * 0.5f;
					const vec3 DeckPt = MsPoint(WheelT, 0.0f, false, false);
					const float WheelR = qm_mouse_shape::WHEEL_RADIUS_MM * MsScale;
					const float WheelW = qm_mouse_shape::WHEEL_TIRE_WIDTH_MM * MsScale;
					const float WheelY = DeckPt.y + (qm_mouse_shape::WHEEL_ABOVE_DECK_MM - qm_mouse_shape::WHEEL_RADIUS_MM) * MsScale;
					const float WheelZ = DeckPt.z;
					EmitCommercialScrollWheel(OutGeometry.m_vMouseSkirtVertices, vec3(MouseCenter.x, WheelY, WheelZ), WheelR, WheelW, KeyIndex);
					BoundMinX = MouseCenter.x - WheelW * 0.55f;
					BoundMaxX = MouseCenter.x + WheelW * 0.55f;
					BoundMinY = WheelY - WheelR * 0.35f;
					BoundMaxY = WheelY + WheelR + 0.03f;
					BoundMinZ = WheelZ - WheelR * 0.72f;
					BoundMaxZ = WheelZ + WheelR * 0.72f;
					CenterPt = vec3(MouseCenter.x, WheelY + WheelR * 0.65f, WheelZ);
				}
				else if(Mb.m_DdnetKey == KEY_MOUSE_WHEEL_UP || Mb.m_DdnetKey == KEY_MOUSE_WHEEL_DOWN)
				{
					const bool IsUp = Mb.m_DdnetKey == KEY_MOUSE_WHEEL_UP;
					const float Wt = IsUp ? 0.068f : 0.286f;
					const vec3 DeckPt = MsPoint(Wt, 0.0f, false, false);
					const float Wz = DeckPt.z;
					const float Wy = DeckPt.y + 0.008f;
					EmitClosedRoundedPrism(OutGeometry.m_vMouseSkirtVertices, vec3(MouseCenter.x, Wy, Wz), 0.135f, 0.155f, 0.024f, 0.035f, 0.006f, 0.006f, 4, PartColor, static_cast<float>(KeyIndex));
					const float Hx = 0.060f, Hz = 0.068f, TopY = Wy + 0.014f;
					const vec3 UpN(0.0f, 1.0f, 0.0f);
					const GL_SColor WhiteCol(255, 255, 255, 255);
					const vec3 P0(MouseCenter.x - Hx, TopY, Wz + Hz);
					const vec3 P1(MouseCenter.x + Hx, TopY, Wz + Hz);
					const vec3 P2(MouseCenter.x + Hx, TopY, Wz - Hz);
					const vec3 P3(MouseCenter.x - Hx, TopY, Wz - Hz);
					EmitOrientedTri(OutGeometry.m_vMouseTopVertices, P0, P1, P2, UpN, UpN, UpN, vec2(Uv.m_U0, Uv.m_V1), vec2(Uv.m_U1, Uv.m_V1), vec2(Uv.m_U1, Uv.m_V0), WhiteCol, static_cast<float>(KeyIndex), UpN);
					EmitOrientedTri(OutGeometry.m_vMouseTopVertices, P0, P2, P3, UpN, UpN, UpN, vec2(Uv.m_U0, Uv.m_V1), vec2(Uv.m_U1, Uv.m_V0), vec2(Uv.m_U0, Uv.m_V0), WhiteCol, static_cast<float>(KeyIndex), UpN);
					BoundMinX = MouseCenter.x - 0.085f;
					BoundMaxX = MouseCenter.x + 0.085f;
					BoundMinY = Wy - 0.03f;
					BoundMaxY = TopY + 0.05f;
					BoundMinZ = Wz - 0.095f;
					BoundMaxZ = Wz + 0.095f;
					CenterPt = vec3(MouseCenter.x, TopY, Wz);
				}
				else
				{
					// 贴合左侧腰线的细长倒角侧键（Mouse 5 前侧键 / Mouse 4 后侧键）。
					// 位置与尺寸取自 qm_mouse_shape 的侧键常量，与壳体同一套参数。
					const bool IsFwd = Mb.m_DdnetKey == KEY_MOUSE_5;
					const float SideT = IsFwd ? qm_mouse_shape::SIDE_BUTTON_T_FORWARD : qm_mouse_shape::SIDE_BUTTON_T_BACK;
					const vec3 AnchorMm = MsSurface(SideT, qm_mouse_shape::SIDE_BUTTON_U, false, false);
					const float HalfLenT = (qm_mouse_shape::SIDE_BUTTON_LEN_MM * 0.5f) / MsP.m_Length;
					const float HalfH = qm_mouse_shape::SIDE_BUTTON_HEIGHT_MM * 0.5f;
					const float OuterXMm = AnchorMm.x - qm_mouse_shape::SIDE_BUTTON_PROTRUDE_MM;
					const float InnerXMm = AnchorMm.x + 1.15f;
					constexpr int SideSegs = 24;
					std::vector<vec3> vOuterRing, vInnerRing;
					vOuterRing.reserve(SideSegs);
					vInnerRing.reserve(SideSegs);
					for(int i = 0; i < SideSegs; ++i)
					{
						const float A = (static_cast<float>(i) / static_cast<float>(SideSegs)) * (PI_F * 2.0f);
						// 圆角矩形轮廓：竖向按 6 次方收圆，端部再压 0.35 次方，与 MouseCAD 侧键一致
						const float Cz = std::cos(A);
						const float Cy = std::sin(A);
						const float EndRound = std::pow(std::max(0.06f, 1.0f - std::pow(std::abs(Cy), 6.0f)), 0.35f);
						const float LocalT = SideT + HalfLenT * Cz;
						const float LocalY = AnchorMm.y + 1.05f + HalfH * Cy * EndRound;
						const vec3 Base = MsSurface(LocalT, qm_mouse_shape::SIDE_BUTTON_U, false, false);
						vOuterRing.push_back(MsWorld(vec3(OuterXMm, LocalY, Base.z)));
						vInnerRing.push_back(MsWorld(vec3(InnerXMm, LocalY, Base.z)));
					}
					const vec3 LeftN(-1.0f, 0.0f, 0.0f);
					const vec3 SideRimN(-0.35f, 0.0f, 0.0f);
					const GL_SColor SideCol = ToGlColor(PartColor);
					const GL_SColor SideRimCol = ToGlColor(ScaleColorRgb(PartColor, 0.82f));
					const vec3 FaceCenter = MsWorld(vec3(OuterXMm, AnchorMm.y + 1.05f, AnchorMm.z));
					for(int i = 0; i < SideSegs; ++i)
					{
						const vec3 &A = vOuterRing[i];
						const vec3 &B = vOuterRing[(i + 1) % SideSegs];
						const vec3 &IA = vInnerRing[i];
						const vec3 &IB = vInnerRing[(i + 1) % SideSegs];
						EmitOrientedTri(OutGeometry.m_vMouseSkirtVertices, FaceCenter, A, B, LeftN, LeftN, LeftN,
							vec2(0.5f, 0.5f), vec2(0.0f, 0.0f), vec2(0.0f, 1.0f), SideCol, static_cast<float>(KeyIndex), LeftN);
						EmitOrientedTri(OutGeometry.m_vMouseSkirtVertices, A, IA, IB, SideRimN, SideRimN, SideRimN,
							vec2(0.0f, 0.0f), vec2(1.0f, 0.0f), vec2(1.0f, 1.0f), SideRimCol, static_cast<float>(KeyIndex), SideRimN);
						EmitOrientedTri(OutGeometry.m_vMouseSkirtVertices, A, IB, B, SideRimN, SideRimN, SideRimN,
							vec2(0.0f, 0.0f), vec2(1.0f, 1.0f), vec2(0.0f, 1.0f), SideRimCol, static_cast<float>(KeyIndex), SideRimN);
					}
					vec3 MinP(1e6f, 1e6f, 1e6f), MaxP(-1e6f, -1e6f, -1e6f);
					for(const vec3 &P : vOuterRing)
					{
						MinP = vec3(std::min(MinP.x, P.x), std::min(MinP.y, P.y), std::min(MinP.z, P.z));
						MaxP = vec3(std::max(MaxP.x, P.x), std::max(MaxP.y, P.y), std::max(MaxP.z, P.z));
					}
					BoundMinX = MinP.x - 0.01f;
					BoundMaxX = MaxP.x + 0.05f;
					BoundMinY = MinP.y - 0.01f;
					BoundMaxY = MaxP.y + 0.01f;
					BoundMinZ = MinP.z - 0.01f;
					BoundMaxZ = MaxP.z + 0.01f;
					CenterPt = (MinP + MaxP) * 0.5f;

					// 图集贴图面（贴在侧键外表面上）
					const float Ox = MinP.x - 0.006f;
					const float Hy = (MaxP.y - MinP.y) * 0.4f;
					const float Hz = (MaxP.z - MinP.z) * 0.4f;
					const float Cz = (MinP.z + MaxP.z) * 0.5f;
					const float Cy = (MinP.y + MaxP.y) * 0.5f;
					const GL_SColor WhiteCol(255, 255, 255, 255);
					const vec3 P0(Ox, Cy - Hy, Cz - Hz);
					const vec3 P1(Ox, Cy - Hy, Cz + Hz);
					const vec3 P2(Ox, Cy + Hy, Cz + Hz);
					const vec3 P3(Ox, Cy + Hy, Cz - Hz);
					EmitOrientedTri(OutGeometry.m_vMouseTopVertices, P0, P1, P2, LeftN, LeftN, LeftN, vec2(Uv.m_U0, Uv.m_V1), vec2(Uv.m_U1, Uv.m_V1), vec2(Uv.m_U1, Uv.m_V0), WhiteCol, static_cast<float>(KeyIndex), LeftN);
					EmitOrientedTri(OutGeometry.m_vMouseTopVertices, P0, P2, P3, LeftN, LeftN, LeftN, vec2(Uv.m_U0, Uv.m_V1), vec2(Uv.m_U1, Uv.m_V0), vec2(Uv.m_U0, Uv.m_V0), WhiteCol, static_cast<float>(KeyIndex), LeftN);
				}

				SKeyDef MouseDef;
				MouseDef.m_Code = Mb.m_pCode;
				MouseDef.m_Label = Mb.m_pLabel;
				MouseDef.m_SubLabel = Mb.m_pSubLabel;
				MouseDef.m_DdnetKey = Mb.m_DdnetKey;
				MouseDef.m_W = Mb.m_Width / KEY_UNIT;
				MouseDef.m_H = Mb.m_Depth / KEY_UNIT;
				MouseDef.m_Category = Mb.m_Accent ? EKeyCategory::ACCENT : EKeyCategory::ALPHA;

				SKeyPlacement Placement;
				Placement.m_KeyIndex = KeyIndex;
				Placement.m_DdnetKey = Mb.m_DdnetKey;
				Placement.m_Def = MouseDef;
				Placement.m_CenterPos = CenterPt;
				Placement.m_BoundsMin = vec3(BoundMinX, BoundMinY, BoundMinZ);
				Placement.m_BoundsMax = vec3(BoundMaxX, BoundMaxY, BoundMaxZ);
				Placement.m_NormX = 1.0f;
				Placement.m_RgbZone = ERgbZoneId::ALPHAS;
				Placement.m_IsMouseButton = true;
				Placement.m_TopWidth = Mb.m_Width * 0.86f;
				Placement.m_TopDepth = Mb.m_Depth * 0.86f;
				Placement.m_UvU0 = Uv.m_U0;
				Placement.m_UvV0 = Uv.m_V0;
				Placement.m_UvU1 = Uv.m_U1;
				Placement.m_UvV1 = Uv.m_V1;
				OutGeometry.m_vKeys.push_back(std::move(Placement));
			}
		}
	}

	int PickKeyByWorldRay(const SKeyboardGeometry &Geometry, const vec3 &WorldRayOrigin, const vec3 &WorldRayDir, const TMat4 &AssemblyTransform, const float *pKeyPress, float PressScale, float MouseShellExplodeY)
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
			if(Placement.m_IsMouseButton)
			{
				const vec3 BMin(Placement.m_BoundsMin.x, Placement.m_BoundsMin.y + MouseShellExplodeY - PressY, Placement.m_BoundsMin.z);
				const vec3 BMax(Placement.m_BoundsMax.x, Placement.m_BoundsMax.y + MouseShellExplodeY - PressY, Placement.m_BoundsMax.z);
				float HitT = 0.0f;
				if(RayIntersectsAabb(WorldRayOrigin, WorldRayDir, BMin, BMax, HitT) && HitT < BestT)
				{
					BestT = HitT;
					BestKeyIndex = Placement.m_KeyIndex;
				}
			}
			else
			{
				const vec3 BMin(Placement.m_BoundsMin.x, Placement.m_BoundsMin.y - PressY, Placement.m_BoundsMin.z);
				const vec3 BMax(Placement.m_BoundsMax.x, Placement.m_BoundsMax.y - PressY, Placement.m_BoundsMax.z);
				float HitT = 0.0f;
				if(RayIntersectsAabb(LocalOrigin, LocalDir, BMin, BMax, HitT) && HitT < BestT)
				{
					BestT = HitT;
					BestKeyIndex = Placement.m_KeyIndex;
				}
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
