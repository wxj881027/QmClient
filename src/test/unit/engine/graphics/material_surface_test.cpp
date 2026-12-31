#include <engine/client/backend/material_indices.h>
#include <engine/client/material_surface.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <vector>

TEST(MaterialSurface, RoundedPanelCornerFansStayBoundedWhenCoordinatesCollapse)
{
	material::CSurfaceMeshCache Cache;
	IGraphics::SRenderTargetDrawParams Panel;
	Panel.m_W = Panel.m_H = 64.f;
	Panel.m_Rounding = 0.125f;
	Panel.m_Corners = IGraphics::CORNER_ALL;
	Panel.m_TiltX = 0.1f;
	const auto Count = Cache.Prepare(Panel).m_Points.size();
	ASSERT_GT(Count, 0u);
	// 这里的坐标间隔已经大于半径，四个相同的角点不能被当成四边形再次细分。
	Panel.m_X = Panel.m_Y = 16777216.f;
	EXPECT_EQ(Cache.Prepare(Panel).m_Points.size(), Count);
}

TEST(MaterialSurface, EachBatchReferencesItsOwnPointsAndKeepsTheQuadDiagonal)
{
	using namespace material::surface;
	const auto &Table = SDeviceMaterialIndices::Shared();
	for(const auto &Layout : LAYOUTS)
	{
		const unsigned Size = Layout.m_Quads * 6;
		ASSERT_LE(Layout.m_FirstIndex + Size * MAX_BATCH, std::size(Table.m_aSurfaces));
		const auto *pFirst = Table.m_aSurfaces + Layout.m_FirstIndex;
		for(unsigned n = 0; n < MAX_BATCH; ++n)
		{
			const auto *pIndices = pFirst + n * Size;
			for(unsigned i = 0; i < Size; ++i)
			{
				ASSERT_LT(pFirst[i], Layout.m_Vertices);
				ASSERT_EQ(pIndices[i], pFirst[i] + n * Layout.m_Vertices);
			}
			for(unsigned i = 0; i < Size; i += 6)
			{
				ASSERT_EQ(pIndices[i], pIndices[i + 3]);
				ASSERT_EQ(pIndices[i + 2], pIndices[i + 4]);
			}
		}
	}
}

TEST(MaterialSurface, IndexedAndExpandedPathsPreserveTrianglePositionsUvAndColor)
{
	using namespace material;
	CSurfaceMeshCache Cache;
	IGraphics::SRenderTargetDrawParams Panel;
	Panel.m_Y = -6.25f;
	Panel.m_W = 123.125f;
	Panel.m_H = 64.f;
	Panel.m_CornerSmoothing = 0.7f;
	Panel.m_TopShade = 0.875f;
	Panel.m_Alpha = 0.35f;
	Panel.SetTextureCoordinates(0.75f, 0.125f, 0.5f, 0.375f);
	std::array<bool, surface::LAYOUTS.size()> aSeen{};
	const auto Check = [&] {
		const auto Mesh = Cache.Prepare(Panel);
		const auto &Layout = surface::Layout(Mesh.m_Pattern);
		aSeen[static_cast<size_t>(Mesh.m_Pattern)] = true;
		ASSERT_EQ(Mesh.m_Points.size(), Layout.m_Vertices);
		std::vector<GL_SVertex> vUnique(Layout.m_Vertices);
		std::vector<GL_SVertex> vExpanded(Layout.m_Quads * 4);
		CSurfaceMeshCache::Write(Mesh, Panel, true, vUnique.data());
		CSurfaceMeshCache::Write(Mesh, Panel, false, vExpanded.data());
		const auto *pIndices = SDeviceMaterialIndices::Shared().m_aSurfaces + Layout.m_FirstIndex;
		for(unsigned j = 0; j < Layout.m_Quads * 6; ++j)
		{
			constexpr unsigned aCorner[] = {0, 1, 2, 0, 2, 3};
			ASSERT_LT(pIndices[j], vUnique.size());
			const auto &A = vUnique[pIndices[j]];
			const auto &B = vExpanded[j / 6 * 4 + aCorner[j % 6]];
			ASSERT_EQ(A.m_Pos, B.m_Pos);
			ASSERT_EQ(A.m_Tex, B.m_Tex);
			ASSERT_EQ(A.m_Color.r, B.m_Color.r);
			ASSERT_EQ(A.m_Color.g, B.m_Color.g);
			ASSERT_EQ(A.m_Color.b, B.m_Color.b);
			ASSERT_EQ(A.m_Color.a, B.m_Color.a);
		}
	};
	for(int i = 0; i < 256; ++i)
	{
		SCOPED_TRACE(i);
		Panel.m_Corners = i & IGraphics::CORNER_ALL;
		Panel.m_TiltY = i & 16 ? 0.125f : 0.f;
		Panel.m_EdgeFeather = i & 32 ? 1.25f : 0.f;
		Panel.m_X = i & 64 ? 16777216.f : 3.25f;
		Panel.m_Rounding = i & 128 ? 32.f : 0.25f;
		Check();
	}
	Panel.m_Corners = IGraphics::CORNER_ALL;
	Panel.m_X = Panel.m_Y = 0;
	Panel.m_EdgeFeatherCentered = true;
	for(const bool Feather : {false, true})
	{
		// 胶囊端帽的索引由肩部和直边共同决定，极小尺寸会省略直边。
		Panel.m_EdgeFeather = Feather ? 0.75f : 0.f;
		Panel.m_CornerSeam = 1.f;
		Panel.m_W = 0.004f;
		Panel.m_H = 0.003f;
		Check();
		Panel.m_W = 120.f;
		Panel.m_H = 64.f;
		Check();
		Panel.m_CornerSeam = 2.f;
		Panel.m_W = 64.f;
		Panel.m_H = 80.f;
		Check();
		Panel.m_H = 120.f;
		Check();
		Panel.m_CornerSeam = 0.5f;
		Check();
	}
	EXPECT_TRUE(std::all_of(aSeen.begin(), aSeen.end(), [](bool Seen) { return Seen; }));
}

TEST(MaterialSurface, CenteredFeatherRebuildsTheOuterEdgeWithoutChangingTheOriginalMask)
{
	material::CSurfaceMeshCache Cache;
	IGraphics::SRenderTargetDrawParams Panel;
	Panel.m_W = 120.f;
	Panel.m_H = 40.f;
	Panel.m_Rounding = 20.f;
	Panel.m_EdgeFeather = 2.f;
	for(const int Corners : {IGraphics::CORNER_ALL, IGraphics::CORNER_TL})
	{
		Panel.m_Corners = Corners;
		for(const float Seam : {0.f, 2.f})
		{
			Panel.m_CornerSeam = Seam;
			for(const bool Centered : {false, true, false})
			{
				Panel.m_EdgeFeatherCentered = Centered;
				const auto Mesh = Cache.Prepare(Panel);
				ASSERT_FALSE(Mesh.m_Points.empty());
				const auto Top = std::min_element(Mesh.m_Points.begin(), Mesh.m_Points.end(), [](const auto &A, const auto &B) { return A.m_Pos.y < B.m_Pos.y; });
				EXPECT_NEAR(Top->m_Pos.y, Centered ? -1.f : 0.f, 0.0001f);
				EXPECT_EQ(Top->m_Color.a, 0);
			}
		}
	}
}
