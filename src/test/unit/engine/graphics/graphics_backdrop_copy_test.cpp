#include <engine/client/graphics_threaded.h>

#include <gtest/gtest.h>

#include <array>

namespace
{
	class CBackdropCopyTest : public ::testing::Test
	{
	protected:
		using TBegin = CCommandBuffer::SCommand_RenderTarget_Begin;
		using TDraw = CCommandBuffer::SCommand_RenderTarget_Draw;
		using TEnd = CCommandBuffer::SCommand_RenderTarget_End;
		using TFilter = CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass;
		CCommandBuffer m_Buffer{8192, 1024};
		std::array<CCommandBuffer::SVertex, 4> m_aVertices{};
		const TBegin *m_pBegin = nullptr;
		const TDraw *m_pDraw = nullptr;

		void Record(EBackendType Backend, ivec2 CopySize = ivec2(961, 541), int Source = 2, bool RecreateAtlas = false, bool Temporary = false)
		{
			m_Buffer.Reset();
			if(Temporary)
				m_Buffer.BeginBackdropCommands(Backend, CopySize, true);
			TBegin Snapshot;
			Snapshot.m_TargetId = 2;
			Snapshot.m_ClipSpace = {1921, 1081};
			ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Snapshot));
			if(!Temporary)
				m_Buffer.BeginBackdropCommands(Backend, CopySize);
			TDraw Copy;
			Copy.m_TargetId = 1;
			Copy.m_State.m_ScreenBR = vec2(961.f, 541.f);
			Copy.m_State.m_BlendMode = EBlendMode::ALPHA;
			Copy.m_PrimCount = 1;
			Copy.m_pVertices = m_aVertices.data();
			ASSERT_TRUE(m_Buffer.TryPublishVertices(Copy));
			ASSERT_TRUE(m_Buffer.AddCommandUnsafe(TEnd{}));

			if(RecreateAtlas)
			{
				CCommandBuffer::SCommand_TextTextures_Create Atlas;
				Atlas.m_Slot = 1;
				Atlas.m_SlotOutline = 2;
				Atlas.m_Width = Atlas.m_Height = 256;
				ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Atlas));
			}

			TBegin Downsample;
			Downsample.m_TargetId = 3;
			TFilter First;
			First.m_SourceTargetId = Source;
			First.m_Mode = IGraphics::EBlurMode::DUAL;
			First.m_Pass = 0;
			First.m_Radius = 4;
			First.m_SourceSize = ivec2(961, 541);
			First.m_DestinationSize = ivec2(481, 271);
			ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Downsample));
			ASSERT_TRUE(m_Buffer.AddCommandUnsafe(First));
			ASSERT_TRUE(m_Buffer.AddCommandUnsafe(TEnd{}));
			m_Buffer.EndBackdropCommands();
			m_pBegin = static_cast<const TBegin *>(m_Buffer.Head());
			m_pDraw = static_cast<const TDraw *>(m_pBegin->m_pNext);
		}

		void UseTwoPanels()
		{
			m_Buffer.UseBackdropRegion({0.05f, 0.15f, 0.1f, 0.25f});
			m_Buffer.UseBackdropRegion({0.8f, 0.75f, 0.9f, 0.85f});
		}
	};
}

TEST(BackdropRegions, SuccessiveDownsamplesKeepCornerTapsWithoutExpandingUnusedHalfPixels)
{
	SBackdropRegions Panels;
	ASSERT_TRUE(Panels.Add({0.25f, 0.25f, 0.5f, 0.5f}));
	// 64 像素的目标包含第 15 到 32 个片元，三级二倍降采样实际需要源像素 [120, 264)。
	for(int Size : std::array{64, 128, 256})
	{
		Panels = Panels.DualKawaseSource({Size * 2, Size * 2}, {Size, Size}, false);
		ASSERT_EQ(Panels.m_Count, 1);
	}
	const auto Source = Panels.m_aRects[0].Scissor(512, 512);
	EXPECT_LE(Source.m_X0, 120);
	EXPECT_LE(Source.m_Y0, 120);
	EXPECT_GE(Source.m_X1, 264);
	EXPECT_GE(Source.m_Y1, 264);
	// 每级仍可向外预留一个双线性邻居，总计至多 1 + 2 + 4。
	EXPECT_GE(Source.m_X0, 113);
	EXPECT_GE(Source.m_Y0, 113);
	EXPECT_LE(Source.m_X1, 271);
	EXPECT_LE(Source.m_Y1, 271);
}

TEST(BackdropRegions, SinglePixelAxisKeepsClampEdgesWhenGaussianRunsOnOtherAxis)
{
	SBackdropRegions Panel;
	ASSERT_TRUE(Panel.Add({0.4f, 0.25f, 0.6f, 0.75f}));
	const auto Required = Panel.SampledSource({1, 64}, {1, 64}, {0.f, 4.f});
	ASSERT_EQ(Required.m_Count, 1);
	const auto Source = Required.m_aRects[0].Scissor(1, 64);
	EXPECT_EQ(Source.m_X0, 0);
	EXPECT_EQ(Source.m_X1, 1);
	EXPECT_LE(Source.m_Y0, 11);
	EXPECT_GE(Source.m_Y1, 53);
	EXPECT_GT(Source.m_Y0, 0);
	EXPECT_LT(Source.m_Y1, 64);
}

TEST_F(CBackdropCopyTest, OddSizeKarisEdgeTapsSurviveBothTextureOrigins)
{
	for(const auto Backend : std::array{BACKEND_TYPE_OPENGL, BACKEND_TYPE_OPENGL_ES, BACKEND_TYPE_VULKAN, BACKEND_TYPE_METAL})
	{
		ASSERT_NO_FATAL_FAILURE(Record(Backend));
		m_Buffer.UseBackdropRegion({0.25f, 0.75f, 0.5f, 0.875f});
		m_Buffer.DiscardUnusedBackdrop(true);
		ASSERT_TRUE(m_pBegin->HasFilterArea(961, 541));
		ASSERT_TRUE(m_pDraw->m_State.m_ClipEnable);
		const auto &Area = m_pBegin->m_FilterArea;
		// 481×271 中被回贴的边缘片元落在 (119,202) 和 (241,238)。
		// 加上 Karis 四角与双线性相邻输入，至少要保留 (237,403) 和 (483,477)。
		EXPECT_LE(Area.m_X0, 237);
		EXPECT_LE(Area.m_Y0, 403);
		EXPECT_GT(Area.m_X1, 483);
		EXPECT_GT(Area.m_Y1, 477);
		const auto Clip = m_pBegin->m_ClipSpace.Map(m_pDraw->m_State, 961, 541);
		EXPECT_EQ(Clip.m_X, Area.m_X0);
		EXPECT_EQ(Clip.m_W, Area.m_X1 - Area.m_X0);
		EXPECT_EQ(Clip.m_H, Area.m_Y1 - Area.m_Y0);
		EXPECT_LT(Clip.m_W, 260);
		EXPECT_LT(Clip.m_H, 85);
		if(Backend == BACKEND_TYPE_OPENGL || Backend == BACKEND_TYPE_OPENGL_ES)
			EXPECT_EQ(Clip.m_Y, 541 - Area.m_Y1);
		else
			EXPECT_EQ(Clip.m_Y, Area.m_Y0);
		EXPECT_EQ(m_pDraw->m_State.m_ScreenBR, vec2(961.f, 541.f));
	}
}

TEST_F(CBackdropCopyTest, DistantPanelsShareVerticesAndKeepAdjacentCommandsInOrder)
{
	ASSERT_NO_FATAL_FAILURE(Record(BACKEND_TYPE_VULKAN));
	const auto *pEnd = m_pDraw->m_pNext;
	UseTwoPanels();
	m_Buffer.DiscardUnusedBackdrop(true);
	ASSERT_EQ(m_Buffer.m_CommandCount, 7u);
	EXPECT_EQ(m_Buffer.m_RenderCallCount, 2u);
	ASSERT_EQ(m_pDraw->m_pNext->m_Cmd, CCommandBuffer::CMD_RENDER_TARGET_DRAW);
	const auto *pOther = static_cast<const TDraw *>(m_pDraw->m_pNext);
	EXPECT_EQ(pOther->m_pNext, pEnd);
	EXPECT_EQ(pOther->m_pVertices, m_aVertices.data());
	EXPECT_EQ(m_pDraw->m_pVertices, m_aVertices.data());
	EXPECT_EQ(pOther->m_TargetId, m_pDraw->m_TargetId);
	EXPECT_EQ(pOther->m_State.m_BlendMode, EBlendMode::ALPHA);
	EXPECT_LT(m_pDraw->m_State.m_ClipW + pOther->m_State.m_ClipW, 170);
}

TEST_F(CBackdropCopyTest, CrossingPanelsNeverBlendTheSamePixelTwice)
{
	ASSERT_NO_FATAL_FAILURE(Record(BACKEND_TYPE_METAL));
	m_Buffer.UseBackdropRegion({0.1f, 0.45f, 0.9f, 0.55f});
	m_Buffer.UseBackdropRegion({0.44f, 0.1f, 0.56f, 0.9f});
	m_Buffer.DiscardUnusedBackdrop(true);
	const auto Coverage = [&](int X, int Y) {
		int Count = 0;
		for(auto *p = m_pBegin->m_pNext; p && p->m_Cmd == CCommandBuffer::CMD_RENDER_TARGET_DRAW; p = p->m_pNext)
		{
			const auto Clip = m_pBegin->m_ClipSpace.Map(static_cast<const TDraw *>(p)->m_State, 961, 541);
			if(X >= Clip.m_X && X < Clip.m_X + Clip.m_W && Y >= Clip.m_Y && Y < Clip.m_Y + Clip.m_H)
				++Count;
		}
		return Count;
	};
	EXPECT_EQ(Coverage(480, 270), 1);
	EXPECT_EQ(Coverage(480, 91), 1);
	EXPECT_EQ(Coverage(128, 270), 1);
	EXPECT_EQ(Coverage(128, 91), 0);
}

TEST_F(CBackdropCopyTest, FullCommandArenaKeepsBothPanelsInOneConservativeClip)
{
	ASSERT_NO_FATAL_FAILURE(Record(BACKEND_TYPE_VULKAN));
	auto &Arena = m_Buffer.m_CmdBuffer;
	ASSERT_NE(Arena.Alloc(Arena.DataSize() - Arena.DataUsed(), 1), nullptr);
	UseTwoPanels();
	m_Buffer.DiscardUnusedBackdrop(true);
	EXPECT_EQ(m_Buffer.m_CommandCount, 6u);
	EXPECT_EQ(m_Buffer.m_RenderCallCount, 1u);
	EXPECT_EQ(m_pDraw->m_pNext->m_Cmd, CCommandBuffer::CMD_RENDER_TARGET_END);
	const auto Clip = m_pBegin->m_ClipSpace.Map(m_pDraw->m_State, 961, 541);
	EXPECT_GT(Clip.m_X, 0);
	EXPECT_LT(Clip.m_X, 49);
	EXPECT_LE(Clip.m_Y, 81);
	EXPECT_GT(Clip.m_X + Clip.m_W, 864);
	EXPECT_GT(Clip.m_Y + Clip.m_H, 459);
}

TEST_F(CBackdropCopyTest, MismatchedSizeOrInputKeepsOriginalCopyUnclipped)
{
	for(bool Resize : std::array{false, true})
	{
		ASSERT_NO_FATAL_FAILURE(Record(BACKEND_TYPE_VULKAN, Resize ? ivec2(960, 540) : ivec2(961, 541), Resize ? 2 : 4));
		UseTwoPanels();
		m_Buffer.DiscardUnusedBackdrop(true);
		EXPECT_FALSE(m_pDraw->m_State.m_ClipEnable);
		EXPECT_FALSE(m_pBegin->HasFilterArea(961, 541));
		EXPECT_EQ(m_pBegin->m_ClipSpace.m_Width, 1921);
		EXPECT_EQ(m_Buffer.m_CommandCount, 6u);
	}
}

TEST_F(CBackdropCopyTest, InterleavedAtlasRecreationPreservesAllCommandsAndOriginalProjection)
{
	for(bool Read : std::array{false, true})
	{
		ASSERT_NO_FATAL_FAILURE(Record(BACKEND_TYPE_OPENGL, ivec2(961, 541), 2, true));
		if(Read)
			UseTwoPanels();
		m_Buffer.DiscardUnusedBackdrop(true);
		ASSERT_EQ(m_Buffer.m_CommandCount, 7u);
		EXPECT_FALSE(m_pDraw->m_State.m_ClipEnable);
		EXPECT_EQ(m_pBegin->m_ClipSpace.m_Width, 1921);
		const auto *pUpload = m_pDraw->m_pNext->m_pNext;
		ASSERT_EQ(pUpload->m_Cmd, CCommandBuffer::CMD_TEXT_TEXTURES_CREATE);
		ASSERT_EQ(pUpload->m_pNext->m_Cmd, CCommandBuffer::CMD_RENDER_TARGET_BEGIN);
		const auto *pFirst = pUpload->m_pNext->m_pNext;
		ASSERT_EQ(pFirst->m_Cmd, CCommandBuffer::CMD_RENDER_TARGET_GAUSSIAN_BLUR_PASS);
		EXPECT_EQ(static_cast<const TFilter *>(pFirst)->m_Regions.m_Count, 0);
	}
}

TEST_F(CBackdropCopyTest, WholeTextureReadOrUnusedOutputNeverSeparatesCopyFromItsEnd)
{
	for(bool Read : std::array{false, true})
	{
		ASSERT_NO_FATAL_FAILURE(Record(BACKEND_TYPE_VULKAN));
		if(Read)
		{
			UseTwoPanels();
			m_Buffer.UseBackdropCommands();
		}
		m_Buffer.DiscardUnusedBackdrop(true);
		EXPECT_EQ(m_Buffer.m_CommandCount, Read ? 6u : 3u);
		EXPECT_EQ(m_Buffer.m_RenderCallCount, 1u);
		EXPECT_FALSE(m_pDraw->m_State.m_ClipEnable);
		ASSERT_NE(m_pDraw->m_pNext, nullptr);
		EXPECT_EQ(m_pDraw->m_pNext->m_Cmd, CCommandBuffer::CMD_RENDER_TARGET_END);
		EXPECT_EQ(m_pDraw->m_pNext->m_pNext != nullptr, Read);
	}
}

TEST_F(CBackdropCopyTest, UnusedPrivateSnapshotIsRemovedTogetherWithItsFilter)
{
	ASSERT_NO_FATAL_FAILURE(Record(BACKEND_TYPE_VULKAN, {961, 541}, 2, false, true));
	ASSERT_EQ(m_Buffer.m_RenderCallCount, 1u);
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(CCommandBuffer::SCommand_Swap{}));
	m_Buffer.DiscardUnusedBackdrop(true);
	ASSERT_EQ(m_Buffer.m_CommandCount, 1u);
	EXPECT_EQ(m_Buffer.m_RenderCallCount, 0u);
	ASSERT_NE(m_Buffer.Head(), nullptr);
	EXPECT_EQ(m_Buffer.Head()->m_Cmd, CCommandBuffer::CMD_SWAP);
	EXPECT_EQ(m_Buffer.Head()->m_pNext, nullptr);

	// 通道恰好位于尾部时，后续命令仍能接到原位置。
	ASSERT_NO_FATAL_FAILURE(Record(BACKEND_TYPE_OPENGL, {961, 541}, 2, false, true));
	m_Buffer.DiscardUnusedBackdrop(true);
	EXPECT_EQ(m_Buffer.Head(), nullptr);
	EXPECT_EQ(m_Buffer.m_CommandCount, 0u);
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(CCommandBuffer::SCommand_Swap{}));
	ASSERT_NE(m_Buffer.Head(), nullptr);
	EXPECT_EQ(m_Buffer.Head()->m_Cmd, CCommandBuffer::CMD_SWAP);
}

TEST_F(CBackdropCopyTest, FailedFilterDropsOnlyItsPrivateCopyAndLeavesNeighborDrawsInOrder)
{
	TDraw Before;
	Before.m_TargetId = 1;
	Before.m_PrimCount = 1;
	Before.m_pVertices = m_aVertices.data();
	ASSERT_TRUE(m_Buffer.TryPublishVertices(Before));
	m_Buffer.BeginBackdropCommands(BACKEND_TYPE_METAL, {961, 541}, true);
	TBegin Begin;
	Begin.m_TargetId = 2;
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Begin));
	ASSERT_TRUE(m_Buffer.TryPublishVertices(Before));
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(TEnd{}));
	// 降采样在进入第一层滤镜前失败。
	m_Buffer.EndBackdropCommands();
	auto After = Before;
	After.m_TargetId = 3;
	ASSERT_TRUE(m_Buffer.TryPublishVertices(After));
	m_Buffer.DiscardUnusedBackdrop(true);
	ASSERT_EQ(m_Buffer.m_CommandCount, 2u);
	EXPECT_EQ(m_Buffer.m_RenderCallCount, 2u);
	ASSERT_NE(m_Buffer.Head(), nullptr);
	ASSERT_EQ(m_Buffer.Head()->m_Cmd, CCommandBuffer::CMD_RENDER_TARGET_DRAW);
	EXPECT_EQ(static_cast<const TDraw *>(m_Buffer.Head())->m_TargetId, 1);
	const auto *pNext = m_Buffer.Head()->m_pNext;
	ASSERT_NE(pNext, nullptr);
	ASSERT_EQ(pNext->m_Cmd, CCommandBuffer::CMD_RENDER_TARGET_DRAW);
	EXPECT_EQ(static_cast<const TDraw *>(pNext)->m_TargetId, 3);
	EXPECT_EQ(pNext->m_pNext, nullptr);
}

TEST_F(CBackdropCopyTest, PrivateCaptureClipsUsedPixelsButPreservesUnrelatedWork)
{
	ASSERT_NO_FATAL_FAILURE(Record(BACKEND_TYPE_VULKAN, {961, 541}, 2, false, true));
	UseTwoPanels();
	m_Buffer.DiscardUnusedBackdrop(true);
	ASSERT_EQ(m_Buffer.m_CommandCount, 7u);
	EXPECT_EQ(m_Buffer.m_RenderCallCount, 2u);
	EXPECT_TRUE(m_pBegin->HasFilterArea(961, 541));
	EXPECT_TRUE(m_pDraw->m_State.m_ClipEnable);

	ASSERT_NO_FATAL_FAILURE(Record(BACKEND_TYPE_OPENGL, {961, 541}, 2, true, true));
	m_Buffer.DiscardUnusedBackdrop(true);
	EXPECT_EQ(m_Buffer.m_CommandCount, 7u);
	EXPECT_EQ(m_Buffer.m_RenderCallCount, 1u);
	EXPECT_FALSE(m_pDraw->m_State.m_ClipEnable);
	EXPECT_EQ(m_pDraw->m_pNext->m_pNext->m_Cmd, CCommandBuffer::CMD_TEXT_TEXTURES_CREATE);
}

TEST_F(CBackdropCopyTest, SplittingTheSubmissionDuringTheCopyKeepsTheWholeImage)
{
	TBegin Snapshot;
	Snapshot.m_TargetId = 2;
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Snapshot));
	m_Buffer.BeginBackdropCommands(BACKEND_TYPE_OPENGL, {961, 541});
	TDraw Draw;
	Draw.m_TargetId = 1;
	Draw.m_PrimCount = 1;
	Draw.m_pVertices = m_aVertices.data();
	ASSERT_TRUE(m_Buffer.TryPublishVertices(Draw));
	CCommandBuffer Next(8192, 1024);
	ASSERT_TRUE(Next.AddCommandUnsafe(TEnd{}));
	ASSERT_TRUE(Next.AddCommandUnsafe(TFilter{}));
	Next.EndBackdropCommands();
	Next.UseBackdropRegion({0.3f, 0.4f, 0.5f, 0.6f});
	Next.DiscardUnusedBackdrop(true);
	EXPECT_EQ(Next.m_CommandCount, 2u);
	EXPECT_EQ(m_Buffer.m_CommandCount, 2u);
	EXPECT_FALSE(static_cast<const TDraw *>(m_Buffer.Head()->m_pNext)->m_State.m_ClipEnable);
}
