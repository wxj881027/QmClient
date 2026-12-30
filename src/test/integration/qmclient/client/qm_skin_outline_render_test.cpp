#include <game/client/components/qmclient/qm_skin_outline.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>

#include <array>
#include <vector>

namespace
{
	thread_local bool s_FailAllocation = false;
	void *Allocate(size_t Size) noexcept { return s_FailAllocation ? nullptr : std::malloc(Size); }
	class CAllocationScope
	{
		bool m_Previous = s_FailAllocation;

	public:
		CAllocationScope() { s_FailAllocation = false; }
		~CAllocationScope() { s_FailAllocation = m_Previous; }
	};
	class CGraphics : public CIconBenchmarkGraphics
	{
	public:
		int m_Unloads = 0;
		uint32_t m_Generation = 1;
		bool m_FailUpload = false;
		SSpriteRect m_LastRect{};
		std::vector<SSpriteRect> m_vRects;
		int m_Batches = 0;
		vec4 m_LastSubset{};
		CTextureHandle LoadTextureRawMove(CImageInfo &Image, int Flags, const char *pTexName) override
		{
			const auto Texture = CIconBenchmarkGraphics::LoadTextureRawMove(Image, Flags, pTexName);
			return CreateTextureHandle(m_FailUpload ? 0 : Texture.Id(), m_Generation);
		}
		bool IsTextureHandleAllocated(CTextureHandle Texture) const override
		{
			return Texture.IsValid() && Texture.Generation() == m_Generation;
		}
		void UnloadTexture(CTextureHandle *pTexture) override
		{
			++m_Unloads;
			pTexture->Invalidate();
		}
		void RenderSpriteRects(std::span<const SSpriteRect> Rects) override
		{
			++m_Batches;
			m_vRects.insert(m_vRects.end(), Rects.begin(), Rects.end());
			if(!Rects.empty())
				m_LastRect = Rects.back();
			IGraphics::RenderSpriteRects(Rects);
		}
		void QuadsSetSubset(float U0, float V0, float U1, float V1) override { m_LastSubset = vec4(U0, V0, U1, V1); }
		void QuadsDraw(CQuadItem *, int Num) override { m_Quads += Num; }
	};
}

class CQmSkinOutlineRenderTest : public ::testing::Test
{
protected:
	std::array<uint8_t, 16> m_aPixels;
	CImageInfo m_Source;
	CAllocationScope m_Scope;
	CGraphics m_Graphics;
	void SetUp() override
	{
		m_aPixels.fill(255);
		m_Source.m_Width = m_Source.m_Height = 2;
		m_Source.m_Format = CImageInfo::FORMAT_RGBA;
		m_Source.m_pData = m_aPixels.data();
	}
	void Render(CQmSkinOutline &Outline, int Width) { Outline.Render(&m_Graphics, {0, 0}, {2, 2}, 0, {1, 1, 1, 1}, Width); }
};

TEST_F(CQmSkinOutlineRenderTest, FailedReplacementDoesNotUnloadCachedTextureAndCanRetry)
{
	CQmSkinOutline Outline(m_Source, {0, 0}, {0, 0}, {2, 2}, {2, 2}, Allocate);
	Render(Outline, 1);
	ASSERT_EQ(m_Graphics.m_Uploads, 1u);
	const int Unloads = m_Graphics.m_Unloads;
	const uint64_t Draws = m_Graphics.m_Quads;
	s_FailAllocation = true;
	Render(Outline, 2);
	EXPECT_EQ(m_Graphics.m_Uploads, 1u);
	EXPECT_EQ(m_Graphics.m_Unloads, Unloads);
	EXPECT_EQ(m_Graphics.m_Quads, Draws);
	s_FailAllocation = false;
	Render(Outline, 2);
	EXPECT_EQ(m_Graphics.m_Uploads, 2u);
	EXPECT_EQ(m_Graphics.m_Unloads, Unloads + 1);
	EXPECT_EQ(m_Graphics.m_Quads, Draws + 1);
	Outline.Unload(&m_Graphics);
}

TEST_F(CQmSkinOutlineRenderTest, FailedInitialExpansionDoesNotSubmitEmptyTexture)
{
	CQmSkinOutline Outline(m_Source, {0, 0}, {0, 0}, {2, 2}, {2, 2}, Allocate);
	s_FailAllocation = true;
	Render(Outline, 1);
	EXPECT_EQ(m_Graphics.m_Uploads, 0u);
	EXPECT_EQ(m_Graphics.m_Unloads, 0);
	EXPECT_EQ(m_Graphics.m_Quads, 0u);
	s_FailAllocation = false;
	Render(Outline, 1);
	EXPECT_EQ(m_Graphics.m_Uploads, 1u);
	EXPECT_EQ(m_Graphics.m_Quads, 1u);
	Outline.Unload(&m_Graphics);
}

TEST_F(CQmSkinOutlineRenderTest, RenderGlowCachesTextureAndRetriesAfterFailedReplacement)
{
	CQmSkinOutline Outline(m_Source, {0, 0}, {0, 0}, {2, 2}, {2, 2}, Allocate);
	Outline.RenderGlow(&m_Graphics, {0, 0}, {2, 2}, 0, {1, 0, 0, 0.8f}, 3);
	ASSERT_EQ(m_Graphics.m_Uploads, 1u);
	ASSERT_EQ(m_Graphics.m_Quads, 1u);

	// 同一半径复用已上传纹理，不重复上传。
	Outline.RenderGlow(&m_Graphics, {0, 0}, {2, 2}, 0, {0, 1, 0, 0.8f}, 3);
	EXPECT_EQ(m_Graphics.m_Uploads, 1u);
	EXPECT_EQ(m_Graphics.m_Quads, 2u);

	// 替换半径分配失败时保留已有纹理缓存，后续恢复可正常替换。
	const int Unloads = m_Graphics.m_Unloads;
	s_FailAllocation = true;
	Outline.RenderGlow(&m_Graphics, {0, 0}, {2, 2}, 0, {0, 0, 1, 0.8f}, 5);
	EXPECT_EQ(m_Graphics.m_Uploads, 1u);
	EXPECT_EQ(m_Graphics.m_Unloads, Unloads);
	EXPECT_EQ(m_Graphics.m_Quads, 2u);

	s_FailAllocation = false;
	Outline.RenderGlow(&m_Graphics, {0, 0}, {2, 2}, 0, {0, 0, 1, 0.8f}, 5);
	EXPECT_EQ(m_Graphics.m_Uploads, 2u);
	EXPECT_EQ(m_Graphics.m_Unloads, Unloads + 1);
	EXPECT_EQ(m_Graphics.m_Quads, 3u);
	Outline.Unload(&m_Graphics);
}

TEST_F(CQmSkinOutlineRenderTest, RenderGlowSkipsZeroRadiusAndZeroAlphaWithoutUpload)
{
	CQmSkinOutline Outline(m_Source, {0, 0}, {0, 0}, {2, 2}, {2, 2}, Allocate);
	Outline.RenderGlow(&m_Graphics, {0, 0}, {2, 2}, 0, {1, 1, 1, 1}, 0);
	Outline.RenderGlow(&m_Graphics, {0, 0}, {2, 2}, 0, {1, 1, 1, 0}, 4);
	EXPECT_EQ(m_Graphics.m_Uploads, 0u);
	EXPECT_EQ(m_Graphics.m_Quads, 0u);
	Outline.Unload(&m_Graphics);
}

TEST_F(CQmSkinOutlineRenderTest, FailedUploadsDoNotDrawOrReplaceEitherPreviousShape)
{
	CQmSkinOutline Outline(m_Source, {0, 0}, {0, 0}, {2, 2}, {2, 2}, Allocate);
	const auto Glow = [&](int Radius) { Outline.RenderGlow(&m_Graphics, {0, 0}, {2, 2}, 0, {1, 1, 1, 1}, Radius); };
	Render(Outline, 1);
	const int OutlineId = m_Graphics.m_LastRect.m_Texture.Id();
	Glow(1);
	const int GlowId = m_Graphics.m_LastRect.m_Texture.Id();
	ASSERT_NE(OutlineId, GlowId);

	m_Graphics.m_FailUpload = true;
	Render(Outline, 3);
	Glow(3);
	EXPECT_EQ(m_Graphics.m_Uploads, 4u);
	EXPECT_EQ(m_Graphics.m_Unloads, 0);
	EXPECT_EQ(m_Graphics.m_Quads, 2u);
	Render(Outline, 1);
	EXPECT_EQ(m_Graphics.m_LastRect.m_Texture.Id(), OutlineId);
	EXPECT_EQ(m_Graphics.m_LastRect.m_Size, vec2(6, 6));
	Glow(1);
	EXPECT_EQ(m_Graphics.m_LastRect.m_Texture.Id(), GlowId);
	EXPECT_EQ(m_Graphics.m_LastRect.m_Size, vec2(6, 6));
	EXPECT_EQ(m_Graphics.m_Uploads, 4u);
	EXPECT_EQ(m_Graphics.m_Quads, 4u);

	m_Graphics.m_FailUpload = false;
	Glow(3);
	EXPECT_EQ(m_Graphics.m_LastRect.m_Size, vec2(10, 10));
	EXPECT_EQ(m_Graphics.m_Unloads, 1);
	Outline.Unload(&m_Graphics);
	EXPECT_EQ(m_Graphics.m_Unloads, 3);
}

TEST_F(CQmSkinOutlineRenderTest, DeviceResetRebuildsMaskWithoutUnloadingReusedSlot)
{
	CQmSkinOutline Outline(m_Source, {0, 0}, {0, 0}, {2, 2}, {2, 2}, Allocate);
	Render(Outline, 1);
	const auto Previous = m_Graphics.m_LastRect.m_Texture;
	Outline.RenderGlow(&m_Graphics, {0, 0}, {2, 2}, 0, {1, 1, 1, 1}, 2);
	++m_Graphics.m_Generation;
	m_Graphics.m_NextId = Previous.Id();
	Render(Outline, 1);
	EXPECT_EQ(m_Graphics.m_Uploads, 3u);
	EXPECT_EQ(m_Graphics.m_LastRect.m_Texture.Id(), Previous.Id());
	EXPECT_EQ(m_Graphics.m_LastRect.m_Texture.Generation(), m_Graphics.m_Generation);
	EXPECT_EQ(m_Graphics.m_Unloads, 0);
	// 未重建的发光纹理仍是上一代句柄。
	Outline.Unload(&m_Graphics);
	Outline.Unload(&m_Graphics);
	EXPECT_EQ(m_Graphics.m_Unloads, 1);
}

TEST_F(CQmSkinOutlineRenderTest, SpriteRectsPreservePoseFlipAndResetSubsetOnCacheHit)
{
	CQmSkinOutline Outline(m_Source, {0, 0}, {0, 0}, {2, 2}, {2, 2}, Allocate);
	Render(Outline, 1);
	Outline.Render(&m_Graphics, {20, 10}, {4, 3}, 0.5f, {1, 0, 0, 0.6f}, 1, true);
	EXPECT_EQ(m_Graphics.m_Uploads, 1u);
	const auto &Rect = m_Graphics.m_LastRect;
	EXPECT_EQ(Rect.m_Position, vec2(20, 10));
	EXPECT_EQ(Rect.m_Size, vec2(12, 9));
	EXPECT_EQ(Rect.m_Rotation, 0.5f);
	EXPECT_EQ(Rect.m_Color.a, 0.6f);
	EXPECT_EQ(Rect.m_Uv, vec4(1, 0, 0, 1));
	EXPECT_EQ(m_Graphics.m_LastSubset, vec4(0, 0, 1, 1));
	Outline.RenderGlow(&m_Graphics, {20, 10}, {4, 3}, 0.5f, {1, 1, 1, 1}, 1);
	EXPECT_EQ(Rect.m_Uv, vec4(0, 0, 1, 1));
	Outline.Unload(&m_Graphics);
}

TEST_F(CQmSkinOutlineRenderTest, AlternatingTeamAndWarListPlayersKeepBothMasksOnOneSkin)
{
	CQmSkinOutline Part(m_Source, {0, 0}, {0, 0}, {2, 2}, {2, 2}, Allocate);
	const auto War = QmWarListTeeGlowParams(1.f);
	const auto Team = QmResolveTeamTeeGlowParams(80, 40, 1.f);
	const auto SameRadius = QmResolveTeamTeeGlowParams(50, 30, 0.5f);
	ASSERT_NE(War.m_Radius, Team.m_Radius);
	ASSERT_EQ(War.m_Radius, SameRadius.m_Radius);
	const auto Draw = [&](SQmTeamTeeGlowParams Params, ColorRGBA Color) {
		Part.RenderGlow(&m_Graphics, {0, 0}, {2, 2}, 0, Color.WithAlpha(Params.m_Alpha), Params.m_Radius);
		return m_Graphics.m_LastRect.m_Texture.Id();
	};
	const ColorRGBA Red(1.f, 0.f, 0.f, 1.f), Blue(0.f, 0.f, 1.f, 1.f);
	const int WarTexture = Draw(War, Red);
	const int TeamTexture = Draw(Team, Blue);
	ASSERT_NE(WarTexture, TeamTexture);
	// 禁止新分配，确认两个半径都能继续绘制且不会误用上一次的颜色。
	s_FailAllocation = true;
	constexpr unsigned Rounds = 16;
	for(unsigned i = 0; i < Rounds; ++i)
	{
		EXPECT_EQ(Draw(War, Red), WarTexture);
		EXPECT_FLOAT_EQ(m_Graphics.m_LastRect.m_Color.r, 1.f);
		EXPECT_EQ(Draw(Team, Blue), TeamTexture);
		EXPECT_FLOAT_EQ(m_Graphics.m_LastRect.m_Color.b, 1.f);
	}
	EXPECT_EQ(Draw(SameRadius, Blue), WarTexture);
	EXPECT_FLOAT_EQ(m_Graphics.m_LastRect.m_Color.a, SameRadius.m_Alpha);
	EXPECT_EQ(m_Graphics.m_Quads, 2 * Rounds + 3);
	EXPECT_EQ(m_Graphics.m_Uploads, 2u);
	EXPECT_EQ(m_Graphics.m_Unloads, 0);
	Part.Unload(&m_Graphics);
	Part.Unload(&m_Graphics);
	EXPECT_EQ(m_Graphics.m_Unloads, 2);
}

TEST_F(CQmSkinOutlineRenderTest, ResizingTeamGlowEvictsOnlyTheAdjustableMaskAndHandlesDeviceReset)
{
	CQmSkinOutline Part(m_Source, {0, 0}, {0, 0}, {2, 2}, {2, 2}, Allocate);
	const auto Draw = [&](int Radius) {
		Part.RenderGlow(&m_Graphics, {0, 0}, {2, 2}, 0, {1, 1, 1, 1}, Radius);
		return m_Graphics.m_LastRect.m_Texture;
	};
	const int FixedRadius = QmWarListTeeGlowParams(1.f).m_Radius;
	const auto Fixed = Draw(FixedRadius);
	const auto Team = Draw(10);
	m_Graphics.m_FailUpload = true;
	Draw(14);
	EXPECT_EQ(m_Graphics.m_Quads, 2u);
	EXPECT_EQ(m_Graphics.m_Unloads, 0);
	EXPECT_EQ(Draw(FixedRadius).Id(), Fixed.Id());
	EXPECT_EQ(Draw(10).Id(), Team.Id());
	m_Graphics.m_FailUpload = false;
	EXPECT_NE(Draw(14).Id(), Team.Id());
	EXPECT_EQ(Draw(FixedRadius).Id(), Fixed.Id());
	EXPECT_EQ(m_Graphics.m_Unloads, 1);
	EXPECT_EQ(m_Graphics.m_Uploads, 4u);
	++m_Graphics.m_Generation;
	m_Graphics.m_NextId = Fixed.Id();
	const auto NewFixed = Draw(FixedRadius);
	EXPECT_EQ(NewFixed.Id(), Fixed.Id());
	EXPECT_EQ(NewFixed.Generation(), m_Graphics.m_Generation);
	EXPECT_EQ(m_Graphics.m_Unloads, 1);
	Part.Unload(&m_Graphics);
	EXPECT_EQ(m_Graphics.m_Unloads, 2);
}

TEST_F(CQmSkinOutlineRenderTest, OneBatchPreservesOverlappingFeetDecorationAndBodyInInsertionOrder)
{
	CQmSkinOutline Feet(m_Source, {0, 0}, {0, 0}, {2, 2}, {2, 2}, Allocate);
	CQmSkinOutline Decoration(m_Source, {0, 0}, {0, 0}, {2, 2}, {2, 2}, Allocate);
	CQmSkinOutline Body(m_Source, {0, 0}, {0, 0}, {2, 2}, {2, 2}, Allocate);
	CQmSkinOutline::CBatch Batch(&m_Graphics, CQmSkinOutline::EMask::GLOW, {1, 0, 0, 0.4f}, 1);
	Batch.Add(Feet, {2, 0}, {4, 2}, 0.2f, true);
	Batch.Add(Feet, {-2, 0}, {5, 2}, -0.1f);
	Batch.Add(Decoration, {0, 1}, {7, 7}, 0.3f);
	Batch.Add(Body, {0, 0}, {9, 9}, 0.5f);
	EXPECT_EQ(m_Graphics.m_Batches, 0);
	Batch.Submit();
	Batch.Submit();
	EXPECT_EQ(m_Graphics.m_Batches, 1);
	EXPECT_EQ(m_Graphics.m_Uploads, 3u);
	EXPECT_EQ(m_Graphics.m_Quads, 4u);
	const auto &vRects = m_Graphics.m_vRects;
	ASSERT_EQ(vRects.size(), 4u);
	EXPECT_EQ(vRects[0].m_Position, vec2(2, 0));
	EXPECT_EQ(vRects[0].m_Size, vec2(12, 6));
	EXPECT_EQ(vRects[0].m_Uv, vec4(1, 0, 0, 1));
	EXPECT_EQ(vRects[1].m_Position, vec2(-2, 0));
	EXPECT_EQ(vRects[1].m_Uv, vec4(0, 0, 1, 1));
	EXPECT_EQ(vRects[1].m_Texture.Id(), vRects[0].m_Texture.Id());
	EXPECT_NE(vRects[2].m_Texture.Id(), vRects[1].m_Texture.Id());
	EXPECT_NE(vRects[3].m_Texture.Id(), vRects[2].m_Texture.Id());
	EXPECT_EQ(vRects[2].m_Position, vec2(0, 1));
	EXPECT_EQ(vRects[3].m_Position, vec2(0, 0));
	EXPECT_FLOAT_EQ(vRects[3].m_Rotation, 0.5f);
	for(const auto &Rect : vRects)
		EXPECT_FLOAT_EQ(Rect.m_Color.a, 0.4f);
	EXPECT_EQ(m_Graphics.m_LastSubset, vec4(0, 0, 1, 1));
	Feet.Unload(&m_Graphics);
	Decoration.Unload(&m_Graphics);
	Body.Unload(&m_Graphics);
	EXPECT_EQ(m_Graphics.m_Unloads, 3);
}

TEST_F(CQmSkinOutlineRenderTest, FailedPartDoesNotDropItsNeighborsOrRetainAStaleFlip)
{
	CQmSkinOutline Feet(m_Source, {0, 0}, {0, 0}, {2, 2}, {2, 2}, Allocate);
	CQmSkinOutline Body(m_Source, {0, 0}, {0, 0}, {2, 2}, {2, 2}, Allocate);
	CQmSkinOutline::CBatch Batch(&m_Graphics, CQmSkinOutline::EMask::OUTLINE, {0, 1, 0, 0.7f}, 2);
	Batch.Add(Body, {1, 0}, {4, 4}, 1.f);
	s_FailAllocation = true;
	Batch.Add(Feet, {2, 0}, {4, 2}, 0.f);
	s_FailAllocation = false;
	Batch.Add(Feet, {3, 0}, {4, 2}, 0.f, true);
	Batch.Submit();
	ASSERT_EQ(m_Graphics.m_vRects.size(), 2u);
	EXPECT_EQ(m_Graphics.m_vRects[0].m_Position, vec2(1, 0));
	EXPECT_EQ(m_Graphics.m_vRects[1].m_Position, vec2(3, 0));
	EXPECT_EQ(m_Graphics.m_vRects[1].m_Uv, vec4(1, 0, 0, 1));
	EXPECT_EQ(m_Graphics.m_LastSubset, vec4(0, 0, 1, 1));
	EXPECT_EQ(m_Graphics.m_Uploads, 2u);
	Feet.Unload(&m_Graphics);
	Body.Unload(&m_Graphics);
}
