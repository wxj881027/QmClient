#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_KEYBOARD3D_MATH3D_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_KEYBOARD3D_MATH3D_H

#include <base/vmath.h>

#include <engine/graphics.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace qm_keyboard3d
{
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

	inline TMat4 Mat4Translate(const vec3 &T)
	{
		TMat4 Out = Mat4Identity();
		Out[12] = T.x;
		Out[13] = T.y;
		Out[14] = T.z;
		return Out;
	}

	inline TMat4 Mat4Scale(const vec3 &S)
	{
		TMat4 Out = Mat4Identity();
		Out[0] = S.x;
		Out[5] = S.y;
		Out[10] = S.z;
		return Out;
	}

	inline TMat4 Mat4RotateX(float Radians)
	{
		const float C = std::cos(Radians);
		const float S = std::sin(Radians);
		TMat4 Out = Mat4Identity();
		Out[5] = C;
		Out[6] = S;
		Out[9] = -S;
		Out[10] = C;
		return Out;
	}

	inline TMat4 Mat4RotateY(float Radians)
	{
		const float C = std::cos(Radians);
		const float S = std::sin(Radians);
		TMat4 Out = Mat4Identity();
		Out[0] = C;
		Out[2] = -S;
		Out[8] = S;
		Out[10] = C;
		return Out;
	}

	inline TMat4 Mat4RotateZ(float Radians)
	{
		const float C = std::cos(Radians);
		const float S = std::sin(Radians);
		TMat4 Out = Mat4Identity();
		Out[0] = C;
		Out[1] = S;
		Out[4] = -S;
		Out[5] = C;
		return Out;
	}

	inline TMat4 Mat4Perspective(float FovYRadians, float Aspect, float NearZ, float FarZ)
	{
		const float SafeAspect = Aspect > 0.0001f ? Aspect : 1.0f;
		const float SafeNear = NearZ > 0.0001f ? NearZ : 0.01f;
		const float SafeFar = FarZ > SafeNear + 0.001f ? FarZ : SafeNear + 100.0f;
		const float TanHalfFov = std::tan(FovYRadians * 0.5f);
		const float F = TanHalfFov > 0.0001f ? 1.0f / TanHalfFov : 1.0f;

		TMat4 Out{};
		Out[0] = F / SafeAspect;
		Out[5] = F;
		Out[10] = -(SafeFar + SafeNear) / (SafeFar - SafeNear);
		Out[11] = -1.0f;
		Out[14] = -(2.0f * SafeFar * SafeNear) / (SafeFar - SafeNear);
		return Out;
	}

	inline TMat4 Mat4LookAt(const vec3 &Eye, const vec3 &Target, const vec3 &Up)
	{
		const vec3 F = normalize(Target - Eye);
		vec3 S = cross(F, Up);
		if(length(S) <= 0.0001f)
			S = vec3(1.0f, 0.0f, 0.0f);
		else
			S = normalize(S);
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

	// 阶段 0–1 验证用：生成带外向法线与六面区分色的单位立方体（逆时针绕序，36 顶点）。
	inline void BuildCubeMesh3D(float HalfExtent, std::vector<GL_SVertex3D> &vOut)
	{
		vOut.clear();
		vOut.reserve(36);
		const float H = HalfExtent > 0.001f ? HalfExtent : 0.5f;

		struct SFace
		{
			vec3 m_Normal;
			vec3 m_A;
			vec3 m_B;
			vec3 m_C;
			vec3 m_D;
			GL_SColor m_Color;
		};

		const std::array<SFace, 6> aFaces = {{
			{{0.0f, 0.0f, 1.0f}, {-H, -H, H}, {H, -H, H}, {H, H, H}, {-H, H, H}, {78, 152, 232, 255}},
			{{0.0f, 0.0f, -1.0f}, {H, -H, -H}, {-H, -H, -H}, {-H, H, -H}, {H, H, -H}, {226, 108, 92, 255}},
			{{1.0f, 0.0f, 0.0f}, {H, -H, H}, {H, -H, -H}, {H, H, -H}, {H, H, H}, {96, 196, 134, 255}},
			{{-1.0f, 0.0f, 0.0f}, {-H, -H, -H}, {-H, -H, H}, {-H, H, H}, {-H, H, -H}, {236, 186, 84, 255}},
			{{0.0f, 1.0f, 0.0f}, {-H, H, H}, {H, H, H}, {H, H, -H}, {-H, H, -H}, {236, 240, 246, 255}},
			{{0.0f, -1.0f, 0.0f}, {-H, -H, -H}, {H, -H, -H}, {H, -H, H}, {-H, -H, H}, {148, 124, 214, 255}},
		}};

		for(const SFace &Face : aFaces)
		{
			const GL_SVertex3D V0{Face.m_A, Face.m_Normal, vec2(0.0f, 0.0f), Face.m_Color, -1.0f};
			const GL_SVertex3D V1{Face.m_B, Face.m_Normal, vec2(1.0f, 0.0f), Face.m_Color, -1.0f};
			const GL_SVertex3D V2{Face.m_C, Face.m_Normal, vec2(1.0f, 1.0f), Face.m_Color, -1.0f};
			const GL_SVertex3D V3{Face.m_D, Face.m_Normal, vec2(0.0f, 1.0f), Face.m_Color, -1.0f};
			vOut.push_back(V0);
			vOut.push_back(V1);
			vOut.push_back(V2);
			vOut.push_back(V0);
			vOut.push_back(V2);
			vOut.push_back(V3);
		}
	}
} // namespace qm_keyboard3d

#endif
