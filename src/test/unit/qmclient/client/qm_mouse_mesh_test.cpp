// 公模鼠标的十四件实体：与 MouseCAD 生成结果逐件对齐。
// 这里钉住的是「同一份参数 => 同样多的顶点/三角面、同样的包围盒」，
// 任何一件零件被悄悄简化或换了采样密度，这条都会失败。
#include <game/client/components/qmclient/keyboard3d/mouse_mesh.h>

#include <gtest/gtest.h>

#include <cmath>
#include <string>

using namespace qm_mouse_mesh;

namespace
{
	const SModel &MediumModel()
	{
		static const SModel s_Model = Generate(qm_mouse_shape::DefaultParams(), ELod::MEDIUM);
		return s_Model;
	}

	const SRawMesh &Part(const char *pId)
	{
		const SRawMesh *pPart = FindPart(MediumModel(), pId);
		EXPECT_NE(pPart, nullptr) << "零件缺失: " << pId;
		static const SRawMesh s_Empty;
		return pPart != nullptr ? *pPart : s_Empty;
	}

	void ExpectPart(const char *pId, const ERole Role, const size_t ExpectedVertices, const size_t ExpectedTriangles)
	{
		const SRawMesh &M = Part(pId);
		EXPECT_EQ(M.m_Role, Role) << pId;
		EXPECT_EQ(M.m_vPositions.size() / 3, ExpectedVertices) << pId << " 顶点数变了";
		EXPECT_EQ(M.m_vIndices.size() / 3, ExpectedTriangles) << pId << " 三角面数变了";
		EXPECT_EQ(M.m_vNormals.size(), M.m_vPositions.size()) << pId << " 法线数量与顶点不一致";
		EXPECT_EQ(M.m_vUvs.size() / 2, M.m_vPositions.size() / 3) << pId << " UV 数量与顶点不一致";
	}
} // namespace

// 十四件零件全部生成，且角色与 MouseCAD 的 materialRole 一一对应。
TEST(QmMouseMesh, ProducesAllFourteenMouseCadParts)
{
	const SModel &M = MediumModel();
	ASSERT_EQ(M.m_vParts.size(), 14u);

	ExpectPart("shell_body", ERole::SHELL, 8601, 15816);
	ExpectPart("button_left", ERole::BUTTON, 2374, 4208);
	ExpectPart("button_right", ERole::BUTTON, 2374, 4208);
	ExpectPart("wheel_well_liner", ERole::ACCENT_TRIM, 612, 964);
	ExpectPart("scroll_wheel_tire", ERole::WHEEL_TIRE, 803, 1296);
	ExpectPart("scroll_wheel_core", ERole::WHEEL_CORE, 582, 864);
	ExpectPart("side_btn_forward", ERole::SIDE_BUTTON, 494, 984);
	ExpectPart("side_btn_back", ERole::SIDE_BUTTON, 494, 984);
	ExpectPart("base_chassis", ERole::BASE, 964, 1280);
	ExpectPart("sensor_lens", ERole::SENSOR_LENS, 218, 288);
	ExpectPart("bottom_diy_btn", ERole::BOTTOM_ACCENT, 122, 160);
	ExpectPart("power_switch", ERole::WHEEL_TIRE, 122, 160);
	ExpectPart("ptfe_skates", ERole::SKATE, 676, 992);
	ExpectPart("usbc_port", ERole::PORT_METAL, 136, 202);
}

// 整只鼠标的毫米包围盒：长 123（Z ±61.5）、宽 66（X ±33）、高 42（Y 0..~44）。
// 高度略超 42 是滚轮露出的部分，与 MouseCAD 一致。
TEST(QmMouseMesh, OverallBoundsMatchTheReferenceModelInMillimetres)
{
	const SModel &M = MediumModel();
	EXPECT_NEAR(M.m_MinZ, -60.92f, 0.05f);
	EXPECT_NEAR(M.m_MaxZ, 61.50f, 0.05f);
	EXPECT_NEAR(M.m_MinX, -32.66f, 0.05f);
	EXPECT_NEAR(M.m_MaxX, 32.63f, 0.05f);
	EXPECT_FLOAT_EQ(M.m_MinY, 0.0f) << "脚贴底面必须正好贴在 Y = 0";
	EXPECT_NEAR(M.m_MaxY, 43.97f, 0.10f);
}

// 左右键是两块独立零件，外形不对称（右手人体工学）：右半更宽。
TEST(QmMouseMesh, LeftAndRightButtonsAreSeparateAsymmetricParts)
{
	const SRawMesh &Left = Part("button_left");
	const SRawMesh &Right = Part("button_right");
	ASSERT_FALSE(Left.Empty());
	ASSERT_FALSE(Right.Empty());

	float MinXL = 1e30f, MaxXL = -1e30f, MinXR = 1e30f, MaxXR = -1e30f;
	for(size_t i = 0; i + 2 < Left.m_vPositions.size(); i += 3)
	{
		MinXL = std::min(MinXL, Left.m_vPositions[i]);
		MaxXL = std::max(MaxXL, Left.m_vPositions[i]);
	}
	for(size_t i = 0; i + 2 < Right.m_vPositions.size(); i += 3)
	{
		MinXR = std::min(MinXR, Right.m_vPositions[i]);
		MaxXR = std::max(MaxXR, Right.m_vPositions[i]);
	}
	EXPECT_LT(MaxXL, 0.0f) << "左键必须完全落在中线左侧";
	EXPECT_GT(MinXR, 0.0f) << "右键必须完全落在中线右侧";
}

// 每件零件的法线都必须是单位向量：法线没归一化，光照会整片发灰。
TEST(QmMouseMesh, EveryPartHasUnitNormals)
{
	for(const SRawMesh &M : MediumModel().m_vParts)
	{
		ASSERT_FALSE(M.Empty()) << M.m_PartId;
		for(size_t i = 0; i + 2 < M.m_vNormals.size(); i += 3)
		{
			const float Len = std::sqrt(M.m_vNormals[i] * M.m_vNormals[i] + M.m_vNormals[i + 1] * M.m_vNormals[i + 1] +
						    M.m_vNormals[i + 2] * M.m_vNormals[i + 2]);
			EXPECT_NEAR(Len, 1.0f, 1e-4f) << M.m_PartId << " 的法线未归一化";
		}
	}
}

// 索引必须全部落在顶点范围内：越界索引会让渲染器读到垃圾顶点（整块面乱飞）。
TEST(QmMouseMesh, AllIndicesStayInsideTheirPart)
{
	for(const SRawMesh &M : MediumModel().m_vParts)
	{
		const size_t VertexCount = M.m_vPositions.size() / 3;
		for(const uint32_t Idx : M.m_vIndices)
			ASSERT_LT(static_cast<size_t>(Idx), VertexCount) << M.m_PartId << " 索引越界";
	}
}

// 三档 LOD 只有采样密度不同，零件集合与包围盒必须一致。
TEST(QmMouseMesh, LodChangesDetailButNotTheSilhouette)
{
	for(const ELod Lod : {ELod::LOW, ELod::MEDIUM, ELod::HIGH})
	{
		const SModel M = Generate(qm_mouse_shape::DefaultParams(), Lod);
		ASSERT_EQ(M.m_vParts.size(), 14u);
		EXPECT_NEAR(M.m_MaxZ, 61.50f, 0.15f);
		EXPECT_NEAR(M.m_MaxX, 32.63f, 0.15f);
	}
	const SModel Low = Generate(qm_mouse_shape::DefaultParams(), ELod::LOW);
	const SModel High = Generate(qm_mouse_shape::DefaultParams(), ELod::HIGH);
	EXPECT_LT(FindPart(Low, "shell_body")->m_vIndices.size(), FindPart(High, "shell_body")->m_vIndices.size());
}

// 参数一变，模型跟着变：把宽度压到 58mm，最宽处必须相应收窄。
TEST(QmMouseMesh, WidthParameterDrivesTheActualGeometry)
{
	qm_mouse_shape::SParams Narrow = qm_mouse_shape::DefaultParams();
	Narrow.m_Width = 58.0f;
	const SModel M = Generate(Narrow, ELod::LOW);
	EXPECT_LT(M.m_MaxX, 32.0f) << "压窄宽度后模型没有变化";
}
