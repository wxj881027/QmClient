#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_KEYBOARD3D_MATH3D_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_KEYBOARD3D_MATH3D_H

#include <base/vmath.h>

#include <engine/graphics.h>

#include <array>
#include <cmath>
#include <vector>

namespace qm_keyboard3d
{
	// 列主序 4x4 矩阵（与 GLSL mat4 / Vulkan std140 内存布局一致）。
	using TMat4 = std::array<float, 16>;

	inline TMat4 Mat4Identity()
	{
		return {
			1.0f, 0.0f, 0.0f, 0.0f,
			0.0f, 1.0f, 0.0f, 0.0f,
			0.0f, 0.0f, 1.0f, 0.0f,
			0.0f, 0.0f, 0.0f, 1.0f};
	}

	inline TMat4 Mat4Multiply(const TMat4 &A, const TMat4 &B)
	{
		TMat4 Out{};
		for(int Col = 0; Col < 4; ++Col)
		{
			for(int Row = 0; Row < 4; ++Row)
			{
				float Sum = 0.0f;
				for(int K = 0; K < 4; ++K)
					Sum += A[K * 4 + Row] * B[Col * 4 + K];
				Out[Col * 4 + Row] = Sum;
			}
		}
		return Out;
	}

	inline TMat4 Mat4Translate(const vec3 &Offset)
	{
		TMat4 Out = Mat4Identity();
		Out[12] = Offset.x;
		Out[13] = Offset.y;
		Out[14] = Offset.z;
		return Out;
	}

	inline TMat4 Mat4Scale(const vec3 &Scale)
	{
		TMat4 Out = Mat4Identity();
		Out[0] = Scale.x;
		Out[5] = Scale.y;
		Out[10] = Scale.z;
		return Out;
	}

	inline TMat4 Mat4RotateX(float AngleRad)
	{
		const float C = std::cos(AngleRad);
		const float S = std::sin(AngleRad);
		TMat4 Out = Mat4Identity();
		Out[5] = C;
		Out[6] = S;
		Out[9] = -S;
		Out[10] = C;
		return Out;
	}

	inline TMat4 Mat4RotateY(float AngleRad)
	{
		const float C = std::cos(AngleRad);
		const float S = std::sin(AngleRad);
		TMat4 Out = Mat4Identity();
		Out[0] = C;
		Out[2] = -S;
		Out[8] = S;
		Out[10] = C;
		return Out;
	}

	inline TMat4 Mat4RotateZ(float AngleRad)
	{
		const float C = std::cos(AngleRad);
		const float S = std::sin(AngleRad);
		TMat4 Out = Mat4Identity();
		Out[0] = C;
		Out[1] = S;
		Out[4] = -S;
		Out[5] = C;
		return Out;
	}

	inline TMat4 Mat4LookAt(const vec3 &Eye, const vec3 &Center, const vec3 &Up)
	{
		const vec3 ForwardRaw = Center - Eye;
		const float ForwardLen = length(ForwardRaw);
		if(ForwardLen <= 1e-6f)
			return Mat4Identity();
		const vec3 F = ForwardRaw / ForwardLen;

		vec3 SideRaw = cross(F, Up);
		float SideLen = length(SideRaw);
		if(SideLen <= 1e-6f)
		{
			// Eye->Center 与 Up 共线时自动切正交参考轴，避免视图矩阵退化。
			const vec3 AltUp = std::abs(F.z) < 0.9f ? vec3(0.0f, 0.0f, 1.0f) : vec3(1.0f, 0.0f, 0.0f);
			SideRaw = cross(F, AltUp);
			SideLen = length(SideRaw);
			if(SideLen <= 1e-6f)
				return Mat4Identity();
		}
		const vec3 S = SideRaw / SideLen;
		const vec3 U = cross(S, F);

		TMat4 Out = Mat4Identity();
		Out[0] = S.x;
		Out[4] = S.y;
		Out[8] = S.z;
		Out[1] = U.x;
		Out[5] = U.y;
		Out[9] = U.z;
		Out[2] = -F.x;
		Out[6] = -F.y;
		Out[10] = -F.z;
		Out[12] = -dot(S, Eye);
		Out[13] = -dot(U, Eye);
		Out[14] = dot(F, Eye);
		return Out;
	}

	inline TMat4 Mat4Perspective(float FovYRad, float Aspect, float NearZ, float FarZ)
	{
		if(FovYRad <= 1e-4f || FovYRad >= 3.14f || Aspect <= 1e-4f || NearZ <= 1e-5f || FarZ <= NearZ + 1e-5f)
			return Mat4Identity();
		const float TanHalfFov = std::tan(FovYRad * 0.5f);
		if(TanHalfFov <= 1e-6f)
			return Mat4Identity();
		const float F = 1.0f / TanHalfFov;
		const float DepthSpan = NearZ - FarZ;

		TMat4 Out{};
		Out[0] = F / Aspect;
		Out[5] = F;
		Out[10] = (FarZ + NearZ) / DepthSpan;
		Out[11] = -1.0f;
		Out[14] = (2.0f * FarZ * NearZ) / DepthSpan;
		return Out;
	}

	inline bool Mat4Inverse(const TMat4 &M, TMat4 &Out)
	{
		float Inv[16]{};
		Inv[0] = M[5] * M[10] * M[15] - M[5] * M[11] * M[14] - M[9] * M[6] * M[15] + M[9] * M[7] * M[14] + M[13] * M[6] * M[11] - M[13] * M[7] * M[10];
		Inv[4] = -M[4] * M[10] * M[15] + M[4] * M[11] * M[14] + M[8] * M[6] * M[15] - M[8] * M[7] * M[14] - M[12] * M[6] * M[11] + M[12] * M[7] * M[10];
		Inv[8] = M[4] * M[9] * M[15] - M[4] * M[11] * M[13] - M[8] * M[5] * M[15] + M[8] * M[7] * M[13] + M[12] * M[5] * M[11] - M[12] * M[7] * M[9];
		Inv[12] = -M[4] * M[9] * M[14] + M[4] * M[10] * M[13] + M[8] * M[5] * M[14] - M[8] * M[6] * M[13] - M[12] * M[5] * M[10] + M[12] * M[6] * M[9];
		Inv[1] = -M[1] * M[10] * M[15] + M[1] * M[11] * M[14] + M[9] * M[2] * M[15] - M[9] * M[3] * M[14] - M[13] * M[2] * M[11] + M[13] * M[3] * M[10];
		Inv[5] = M[0] * M[10] * M[15] - M[0] * M[11] * M[14] - M[8] * M[2] * M[15] + M[8] * M[3] * M[14] + M[12] * M[2] * M[11] - M[12] * M[3] * M[10];
		Inv[9] = -M[0] * M[9] * M[15] + M[0] * M[11] * M[13] + M[8] * M[1] * M[15] - M[8] * M[3] * M[13] - M[12] * M[1] * M[11] + M[12] * M[3] * M[9];
		Inv[13] = M[0] * M[9] * M[14] - M[0] * M[10] * M[13] - M[8] * M[1] * M[14] + M[8] * M[2] * M[13] + M[12] * M[1] * M[10] - M[12] * M[2] * M[9];
		Inv[2] = M[1] * M[6] * M[15] - M[1] * M[7] * M[14] - M[5] * M[2] * M[15] + M[5] * M[3] * M[14] + M[13] * M[2] * M[7] - M[13] * M[3] * M[6];
		Inv[6] = -M[0] * M[6] * M[15] + M[0] * M[7] * M[14] + M[4] * M[2] * M[15] - M[4] * M[3] * M[14] - M[12] * M[2] * M[7] + M[12] * M[3] * M[6];
		Inv[10] = M[0] * M[5] * M[15] - M[0] * M[7] * M[13] - M[4] * M[1] * M[15] + M[4] * M[3] * M[13] + M[12] * M[1] * M[7] - M[12] * M[3] * M[5];
		Inv[14] = -M[0] * M[5] * M[14] + M[0] * M[6] * M[13] + M[4] * M[1] * M[14] - M[4] * M[2] * M[13] - M[12] * M[1] * M[6] + M[12] * M[2] * M[5];
		Inv[3] = -M[1] * M[6] * M[11] + M[1] * M[7] * M[10] + M[5] * M[2] * M[11] - M[5] * M[3] * M[10] - M[9] * M[2] * M[7] + M[9] * M[3] * M[6];
		Inv[7] = M[0] * M[6] * M[11] - M[0] * M[7] * M[10] - M[4] * M[2] * M[11] + M[4] * M[3] * M[10] + M[8] * M[2] * M[7] - M[8] * M[3] * M[6];
		Inv[11] = -M[0] * M[5] * M[11] + M[0] * M[7] * M[9] + M[4] * M[1] * M[11] - M[4] * M[3] * M[9] - M[8] * M[1] * M[7] + M[8] * M[3] * M[5];
		Inv[15] = M[0] * M[5] * M[10] - M[0] * M[6] * M[9] - M[4] * M[1] * M[10] + M[4] * M[2] * M[9] + M[8] * M[1] * M[6] - M[8] * M[2] * M[5];

		float Det = M[0] * Inv[0] + M[1] * Inv[4] + M[2] * Inv[8] + M[3] * Inv[12];
		if(std::abs(Det) <= 1e-8f)
			return false;
		Det = 1.0f / Det;
		for(size_t i = 0; i < 16; ++i)
			Out[i] = Inv[i] * Det;
		return true;
	}

	inline vec3 TransformPoint(const TMat4 &M, const vec3 &Point)
	{
		const float W = M[3] * Point.x + M[7] * Point.y + M[11] * Point.z + M[15];
		const float InvW = std::abs(W) > 1e-7f ? (1.0f / W) : 1.0f;
		return vec3(
			(M[0] * Point.x + M[4] * Point.y + M[8] * Point.z + M[12]) * InvW,
			(M[1] * Point.x + M[5] * Point.y + M[9] * Point.z + M[13]) * InvW,
			(M[2] * Point.x + M[6] * Point.y + M[10] * Point.z + M[14]) * InvW);
	}

	inline bool ScreenToWorldRay(const TMat4 &ViewProj, float NdcX, float NdcY, vec3 &OutOrigin, vec3 &OutDir)
	{
		TMat4 InvViewProj{};
		if(!Mat4Inverse(ViewProj, InvViewProj))
			return false;
		const vec3 NearPt = TransformPoint(InvViewProj, vec3(NdcX, NdcY, -1.0f));
		const vec3 FarPt = TransformPoint(InvViewProj, vec3(NdcX, NdcY, 1.0f));
		const vec3 Delta = FarPt - NearPt;
		const float Len = length(Delta);
		if(Len <= 1e-6f)
			return false;
		OutOrigin = NearPt;
		OutDir = Delta / Len;
		return true;
	}

	inline bool RayIntersectsAabb(const vec3 &Origin, const vec3 &Dir, const vec3 &BoxMin, const vec3 &BoxMax, float &OutT)
	{
		float TMin = 0.0f;
		float TMax = 1e6f;
		for(int Axis = 0; Axis < 3; ++Axis)
		{
			const float Orig = Axis == 0 ? Origin.x : (Axis == 1 ? Origin.y : Origin.z);
			const float D = Axis == 0 ? Dir.x : (Axis == 1 ? Dir.y : Dir.z);
			const float BMin = Axis == 0 ? BoxMin.x : (Axis == 1 ? BoxMin.y : BoxMin.z);
			const float BMax = Axis == 0 ? BoxMax.x : (Axis == 1 ? BoxMax.y : BoxMax.z);
			if(std::abs(D) < 1e-7f)
			{
				if(Orig < BMin || Orig > BMax)
					return false;
			}
			else
			{
				const float InvD = 1.0f / D;
				float T0 = (BMin - Orig) * InvD;
				float T1 = (BMax - Orig) * InvD;
				if(T0 > T1)
					std::swap(T0, T1);
				TMin = std::max(TMin, T0);
				TMax = std::min(TMax, T1);
				if(TMax < TMin)
					return false;
			}
		}
		OutT = TMin;
		return true;
	}

	// 生成绕原点对称的 CCW 实心立方体三角形顶点表（每面 2 三角形共 36 顶点）。
	inline void BuildCubeMesh3D(float HalfExtent, std::vector<GL_SVertex3D> &vOutVertices)
	{
		vOutVertices.clear();
		const float H = HalfExtent > 1e-4f ? HalfExtent : 0.5f;
		struct SFace
		{
			vec3 m_Normal;
			vec3 m_Right;
			vec3 m_Up;
			GL_SColor m_Color;
		};
		const std::array<SFace, 6> aFaces = {{
			{vec3(0.0f, 0.0f, 1.0f), vec3(1.0f, 0.0f, 0.0f), vec3(0.0f, 1.0f, 0.0f), GL_SColor(232, 118, 96, 255)},
			{vec3(0.0f, 0.0f, -1.0f), vec3(-1.0f, 0.0f, 0.0f), vec3(0.0f, 1.0f, 0.0f), GL_SColor(98, 174, 232, 255)},
			{vec3(1.0f, 0.0f, 0.0f), vec3(0.0f, 0.0f, -1.0f), vec3(0.0f, 1.0f, 0.0f), GL_SColor(118, 214, 146, 255)},
			{vec3(-1.0f, 0.0f, 0.0f), vec3(0.0f, 0.0f, 1.0f), vec3(0.0f, 1.0f, 0.0f), GL_SColor(238, 198, 98, 255)},
			{vec3(0.0f, 1.0f, 0.0f), vec3(1.0f, 0.0f, 0.0f), vec3(0.0f, 0.0f, -1.0f), GL_SColor(235, 240, 246, 255)},
			{vec3(0.0f, -1.0f, 0.0f), vec3(1.0f, 0.0f, 0.0f), vec3(0.0f, 0.0f, 1.0f), GL_SColor(148, 134, 224, 255)},
		}};
		vOutVertices.reserve(36);
		for(const auto &Face : aFaces)
		{
			const vec3 Center = Face.m_Normal * H;
			const vec3 P0 = Center - Face.m_Right * H - Face.m_Up * H;
			const vec3 P1 = Center + Face.m_Right * H - Face.m_Up * H;
			const vec3 P2 = Center + Face.m_Right * H + Face.m_Up * H;
			const vec3 P3 = Center - Face.m_Right * H + Face.m_Up * H;
			const auto Emit = [&](const vec3 &Pos, const vec2 &Uv) {
				GL_SVertex3D V{};
				V.m_Pos = Pos;
				V.m_Normal = Face.m_Normal;
				V.m_Tex = Uv;
				V.m_Color = Face.m_Color;
				V.m_KeyIndex = -1.0f;
				vOutVertices.push_back(V);
			};
			Emit(P0, vec2(0.0f, 0.0f));
			Emit(P1, vec2(1.0f, 0.0f));
			Emit(P2, vec2(1.0f, 1.0f));
			Emit(P0, vec2(0.0f, 0.0f));
			Emit(P2, vec2(1.0f, 1.0f));
			Emit(P3, vec2(0.0f, 1.0f));
		}
	}
} // namespace qm_keyboard3d

#endif
