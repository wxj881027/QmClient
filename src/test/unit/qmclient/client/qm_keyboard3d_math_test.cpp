#include <game/client/components/qmclient/keyboard3d/math3d.h>

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <vector>

namespace
{
	std::array<float, 4> TransformVec4(const qm_keyboard3d::TMat4 &Mat, float X, float Y, float Z, float W)
	{
		return {
			Mat[0] * X + Mat[4] * Y + Mat[8] * Z + Mat[12] * W,
			Mat[1] * X + Mat[5] * Y + Mat[9] * Z + Mat[13] * W,
			Mat[2] * X + Mat[6] * Y + Mat[10] * Z + Mat[14] * W,
			Mat[3] * X + Mat[7] * Y + Mat[11] * Z + Mat[15] * W,
		};
	}
}

TEST(Keyboard3DMathTest, IdentityAndBasisRotationsAreColumnMajor)
{
	const auto I = qm_keyboard3d::Mat4Identity();
	const auto P = TransformVec4(I, 2.0f, -3.0f, 4.0f, 1.0f);
	EXPECT_FLOAT_EQ(P[0], 2.0f);
	EXPECT_FLOAT_EQ(P[1], -3.0f);
	EXPECT_FLOAT_EQ(P[2], 4.0f);
	EXPECT_FLOAT_EQ(P[3], 1.0f);

	const float HalfPi = 1.57079632679f;
	const auto Rz = TransformVec4(qm_keyboard3d::Mat4RotateZ(HalfPi), 1.0f, 0.0f, 0.0f, 1.0f);
	EXPECT_NEAR(Rz[0], 0.0f, 1e-5f);
	EXPECT_NEAR(Rz[1], 1.0f, 1e-5f);
	EXPECT_NEAR(Rz[2], 0.0f, 1e-5f);

	const auto Rx = TransformVec4(qm_keyboard3d::Mat4RotateX(HalfPi), 0.0f, 1.0f, 0.0f, 1.0f);
	EXPECT_NEAR(Rx[0], 0.0f, 1e-5f);
	EXPECT_NEAR(Rx[1], 0.0f, 1e-5f);
	EXPECT_NEAR(Rx[2], 1.0f, 1e-5f);

	const auto Ry = TransformVec4(qm_keyboard3d::Mat4RotateY(HalfPi), 0.0f, 0.0f, 1.0f, 1.0f);
	EXPECT_NEAR(Ry[0], 1.0f, 1e-5f);
	EXPECT_NEAR(Ry[1], 0.0f, 1e-5f);
	EXPECT_NEAR(Ry[2], 0.0f, 1e-5f);
}

TEST(Keyboard3DMathTest, MultiplyAppliesRightTransformBeforeLeft)
{
	const float HalfPi = 1.57079632679f;
	const auto M = qm_keyboard3d::Mat4Multiply(
		qm_keyboard3d::Mat4Translate(vec3(10.0f, 0.0f, 0.0f)),
		qm_keyboard3d::Mat4Scale(vec3(2.0f, 3.0f, 4.0f)));
	const auto Out = TransformVec4(M, 1.0f, 2.0f, 3.0f, 1.0f);
	EXPECT_NEAR(Out[0], 12.0f, 1e-5f);
	EXPECT_NEAR(Out[1], 6.0f, 1e-5f);
	EXPECT_NEAR(Out[2], 12.0f, 1e-5f);
	EXPECT_NEAR(Out[3], 1.0f, 1e-5f);

	const auto MRotFirst = qm_keyboard3d::Mat4Multiply(
		qm_keyboard3d::Mat4Translate(vec3(5.0f, 0.0f, 0.0f)),
		qm_keyboard3d::Mat4RotateZ(HalfPi));
	const auto OutRotFirst = TransformVec4(MRotFirst, 1.0f, 0.0f, 0.0f, 1.0f);
	EXPECT_NEAR(OutRotFirst[0], 5.0f, 1e-5f);
	EXPECT_NEAR(OutRotFirst[1], 1.0f, 1e-5f);
}

TEST(Keyboard3DMathTest, LookAtAndPerspectiveMapNearAndFarToNdcRange)
{
	const auto View = qm_keyboard3d::Mat4LookAt(vec3(0.0f, 0.0f, 5.0f), vec3(0.0f, 0.0f, 0.0f), vec3(0.0f, 1.0f, 0.0f));
	const auto Proj = qm_keyboard3d::Mat4Perspective(1.04719755f, 16.0f / 9.0f, 1.0f, 11.0f);
	const auto ViewProj = qm_keyboard3d::Mat4Multiply(Proj, View);

	// Eye=(0,0,5), Near=1 => world z=4 maps to NDC z=-1; Target z=0 => eye z=-5 maps within (-1,1)
	const auto NearClip = TransformVec4(ViewProj, 0.0f, 0.0f, 4.0f, 1.0f);
	const auto FarClip = TransformVec4(ViewProj, 0.0f, 0.0f, -6.0f, 1.0f);
	const auto MidClip = TransformVec4(ViewProj, 0.0f, 0.0f, 0.0f, 1.0f);
	EXPECT_NEAR(NearClip[2] / NearClip[3], -1.0f, 1e-4f);
	EXPECT_NEAR(FarClip[2] / FarClip[3], 1.0f, 1e-4f);
	EXPECT_GT(MidClip[2] / MidClip[3], -1.0f);
	EXPECT_LT(MidClip[2] / MidClip[3], 1.0f);

	// 退化参数不应产生 NaN
	const auto DegenerateLookAt = qm_keyboard3d::Mat4LookAt(vec3(0.0f, 2.0f, 0.0f), vec3(0.0f, 0.0f, 0.0f), vec3(0.0f, 1.0f, 0.0f));
	const auto DegenerateProj = qm_keyboard3d::Mat4Perspective(0.0f, 0.0f, -1.0f, -5.0f);
	for(float V : DegenerateLookAt)
		EXPECT_FALSE(std::isnan(V));
	for(float V : DegenerateProj)
		EXPECT_FALSE(std::isnan(V));
}

TEST(Keyboard3DMathTest, BuildCubeMeshProduces36CcwOutwardTriangles)
{
	std::vector<GL_SVertex3D> vCube;
	qm_keyboard3d::BuildCubeMesh3D(0.75f, vCube);
	ASSERT_EQ(vCube.size(), 36u);

	for(size_t i = 0; i < vCube.size(); i += 3)
	{
		const vec3 E1 = vCube[i + 1].m_Pos - vCube[i].m_Pos;
		const vec3 E2 = vCube[i + 2].m_Pos - vCube[i].m_Pos;
		const vec3 Cross = cross(E1, E2);
		EXPECT_NEAR(length(vCube[i].m_Normal), 1.0f, 1e-4f);
		EXPECT_GT(dot(Cross, vCube[i].m_Normal), 0.0f) << "Triangle " << (i / 3) << " must be CCW outward";
		EXPECT_GT(dot(vCube[i].m_Pos, vCube[i].m_Normal), 0.0f);
	}

	std::vector<GL_SVertex3D> vFallback;
	qm_keyboard3d::BuildCubeMesh3D(0.0f, vFallback);
	ASSERT_EQ(vFallback.size(), 36u);
	EXPECT_FLOAT_EQ(std::abs(vFallback[0].m_Pos.x), 0.5f);
}

TEST(Keyboard3DMathTest, InverseScreenRayIntersectsTargetBoxAndMissesOffset)
{
	const auto View = qm_keyboard3d::Mat4LookAt(vec3(0.0f, 3.0f, 6.0f), vec3(0.0f, 0.0f, 0.0f), vec3(0.0f, 1.0f, 0.0f));
	const auto Proj = qm_keyboard3d::Mat4Perspective(0.8f, 16.0f / 9.0f, 0.5f, 30.0f);
	const auto ViewProj = qm_keyboard3d::Mat4Multiply(Proj, View);

	vec3 Origin, Dir;
	ASSERT_TRUE(qm_keyboard3d::ScreenToWorldRay(ViewProj, 0.0f, 0.0f, Origin, Dir));
	float HitT = 0.0f;
	EXPECT_TRUE(qm_keyboard3d::RayIntersectsAabb(Origin, Dir, vec3(-0.5f, -0.5f, -0.5f), vec3(0.5f, 0.5f, 0.5f), HitT));
	EXPECT_GT(HitT, 0.0f);

	vec3 FarOrigin, FarDir;
	ASSERT_TRUE(qm_keyboard3d::ScreenToWorldRay(ViewProj, 0.95f, 0.95f, FarOrigin, FarDir));
	float MissT = 0.0f;
	EXPECT_FALSE(qm_keyboard3d::RayIntersectsAabb(FarOrigin, FarDir, vec3(-0.25f, -0.25f, -0.25f), vec3(0.25f, 0.25f, 0.25f), MissT));
}
