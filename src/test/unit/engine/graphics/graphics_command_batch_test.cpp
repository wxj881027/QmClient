// 图形命令合并的生产接口行为回归测试。
#include <engine/client/backend/opengl/render_target_create.h>
#include <engine/client/graphics_threaded.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>

namespace
{
	class CGraphicsCommandBatchTest : public ::testing::Test
	{
	protected:
		CCommandBuffer m_Buffer{8192, CCommandBuffer::MAX_VERTICES * sizeof(CCommandBuffer::SVertex) + 1024};

		CCommandBuffer::SCommand_Render MakeCommand(unsigned PrimCount = 1, EPrimitiveType PrimType = EPrimitiveType::QUADS)
		{
			CCommandBuffer::SCommand_Render Command;
			Command.m_State = {};
			Command.m_State.m_BlendMode = EBlendMode::ALPHA;
			Command.m_State.m_Texture = -1;
			Command.m_State.m_ScreenBR = {1920.0f, 1080.0f};
			Command.m_PrimType = PrimType;
			Command.m_PrimCount = PrimCount;
			const unsigned VerticesPerPrimitive = PrimType == EPrimitiveType::QUADS ? 4 : (PrimType == EPrimitiveType::TRIANGLES ? 3 : 2);
			Command.m_pVertices = static_cast<CCommandBuffer::SVertex *>(m_Buffer.AllocData(PrimCount * VerticesPerPrimitive * sizeof(CCommandBuffer::SVertex)));
			return Command;
		}

		void AddInitial(const CCommandBuffer::SCommand_Render &Command)
		{
			ASSERT_NE(Command.m_pVertices, nullptr);
			ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Command));
			m_Buffer.AddRenderCalls(1);
		}
	};
}

TEST_F(CGraphicsCommandBatchTest, RoundedInstancesKeepOriginalExtentsAndIndependentStyles)
{
	using TRect = CCommandBuffer::SCommand_RenderRoundedRectSdf;
	TRect Rect;
	Rect.m_State.m_BlendMode = EBlendMode::ALPHA;
	Rect.m_State.m_ScreenBR = {1920.f, 1080.f};
	Rect.m_pInstances = static_cast<TRect::SInstance *>(m_Buffer.AllocData(sizeof(TRect::SInstance)));
	ASSERT_NE(Rect.m_pInstances, nullptr);
	IGraphics::SRoundedRectSdfParams Params{};
	Params.m_Rect = {2.25f, -4.5f, 71.5f, 16.75f};
	Params.m_Params.z = 2.5f;
	Params.m_ShapeParams = {4.f, 1.75f, 0.f, 0.f};
	Params.m_FillColor = {1.f, .5f, 0.f, .75f};
	Rect.m_pInstances->Set(Params);
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Rect));

	auto *pNext = m_Buffer.AppendInstances(Rect);
	ASSERT_NE(pNext, nullptr);
	Params.m_Params.z = -2.f;
	Params.m_GradientParams2.y = 1.f;
	pNext->Set(Params);

	const auto &Recorded = *static_cast<const TRect *>(m_Buffer.Head());
	ASSERT_EQ(Recorded.m_Count, 2u);
	const auto &First = Recorded.m_pInstances[0].m_Data;
	EXPECT_EQ(First.m_Rect, vec4(-.25f, -7.f, 71.5f, 16.75f));
	EXPECT_EQ(First.m_ShapeParams, vec4(4.f, 1.75f, 76.25f, 14.75f));
	EXPECT_EQ(First.m_FillColor, Params.m_FillColor);
	EXPECT_EQ(First.m_GradientParams2.y, 0.f);
	const auto &Last = Recorded.m_pInstances[1].m_Data;
	EXPECT_EQ(Last.m_Rect, Params.m_Rect);
	EXPECT_EQ(Last.m_ShapeParams, vec4(4.f, 1.75f, 73.75f, 12.25f));
	EXPECT_EQ(Last.m_GradientParams2.y, 1.f);
	EXPECT_EQ(Params.m_ShapeParams, vec4(4.f, 1.75f, 0.f, 0.f));
}

TEST_F(CGraphicsCommandBatchTest, RoundedRunStopsAtMissingTextureClipViewAndCapacity)
{
	using TRect = CCommandBuffer::SCommand_RenderRoundedRectSdf;
	TRect Rect;
	Rect.m_State.m_BlendMode = EBlendMode::ALPHA;
	Rect.m_State.m_ScreenBR = {1920.f, 1080.f};
	Rect.m_pInstances = static_cast<TRect::SInstance *>(m_Buffer.AllocData(sizeof(TRect::SInstance)));
	ASSERT_NE(Rect.m_pInstances, nullptr);
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Rect));

	auto Different = Rect;
	Different.m_Textured = true;
	EXPECT_EQ(m_Buffer.AppendInstances(Different), nullptr);
	Different = Rect;
	Different.m_State.m_ClipEnable = true;
	EXPECT_EQ(m_Buffer.AppendInstances(Different), nullptr);
	Different = Rect;
	Different.m_State.m_ScreenBR.x = 640.f;
	EXPECT_EQ(m_Buffer.AppendInstances(Different), nullptr);
	for(unsigned i = 1; i < TRect::MAX_INSTANCES; ++i)
		ASSERT_EQ(m_Buffer.AppendInstances(Rect), Rect.m_pInstances + i);
	EXPECT_EQ(m_Buffer.AppendInstances(Rect), nullptr);
	EXPECT_EQ(static_cast<const TRect *>(m_Buffer.Head())->m_Count, TRect::MAX_INSTANCES);
	EXPECT_EQ(m_Buffer.m_DataBuffer.DataUsed(), TRect::MAX_INSTANCES * sizeof(TRect::SInstance));
}

TEST_F(CGraphicsCommandBatchTest, AppendRingStopsAtProjectionDataGapAndPageBoundaries)
{
	using TRing = CCommandBuffer::SCommand_RenderProceduralRing;
	TRing Ring;
	constexpr size_t Bytes = sizeof(TRing::SInstance);
	CCommandBuffer Small(1024, 2 * Bytes);
	Ring.m_pInstances = static_cast<TRing::SInstance *>(Small.AllocData(Bytes));
	ASSERT_NE(Ring.m_pInstances, nullptr);
	ASSERT_TRUE(Small.AddCommandUnsafe(Ring));
	auto Different = Ring;
	Different.m_State.m_ScreenBR = {640.f, 480.f};
	EXPECT_EQ(Small.AppendInstances(Different), nullptr);
	ASSERT_EQ(Small.AppendInstances(Ring), Ring.m_pInstances + 1);
	EXPECT_EQ(Small.AppendInstances(Ring), nullptr);
	EXPECT_EQ(static_cast<const TRing *>(Small.Head())->m_Count, 2u);

	Ring.m_pInstances = static_cast<TRing::SInstance *>(m_Buffer.AllocData(Bytes));
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Ring));
	ASSERT_NE(m_Buffer.AllocData(1), nullptr);
	EXPECT_EQ(m_Buffer.AppendInstances(Ring), nullptr);
	EXPECT_EQ(static_cast<const TRing *>(m_Buffer.Head())->m_Count, 1u);
}

TEST_F(CGraphicsCommandBatchTest, RetainedEntitySurfaceKeepsOldViewAliveUntilReset)
{
	using TCmd = CCommandBuffer::SCommand_RenderProceduralEntityBatch;
	IGraphics::CProceduralEntitySurface Surface;
	std::vector<TCmd::SInstance> vCells(2);
	vCells[0].m_Max = {7.75f, 10.25f};
	auto *pFirst = vCells.data();
	Surface.Publish(vCells);
	const auto Key = Surface.Key();
	ASSERT_NE(Key, 0u);
	TCmd Batch;
	ASSERT_TRUE(m_Buffer.TryRecordSurface(Batch, Surface));
	Surface.Recycle(vCells);
	EXPECT_TRUE(Surface.Instances().empty());
	vCells.resize(3);
	vCells[0].m_Max = {-2.f, 0.25f};
	auto *pSecond = vCells.data();
	Surface.Publish(vCells);
	ASSERT_NE(Surface.Key(), Key);
	ASSERT_TRUE(m_Buffer.TryRecordSurface(Batch, Surface));
	Batch.m_Count = 1;
	EXPECT_EQ(m_Buffer.AppendInstances(Batch), nullptr);
	EXPECT_EQ(m_Buffer.m_DataBuffer.DataUsed(), 0u);
	const auto *pOldDraw = static_cast<const TCmd *>(m_Buffer.Head());
	const auto *pNewDraw = static_cast<const TCmd *>(pOldDraw->m_pNext);
	ASSERT_NE(pNewDraw, nullptr);
	EXPECT_EQ(pOldDraw->m_pInstances, pFirst);
	EXPECT_EQ(pOldDraw->m_Count, 2u);
	EXPECT_EQ(pOldDraw->m_pInstances[0].m_Max, vec2(7.75f, 10.25f));
	EXPECT_EQ(pNewDraw->m_pInstances, pSecond);
	EXPECT_EQ(pNewDraw->m_Count, 3u);
	EXPECT_EQ(pNewDraw->m_pInstances[0].m_Max, vec2(-2.f, 0.25f));
	m_Buffer.Reset();
	Surface.Recycle(vCells);
	EXPECT_EQ(vCells.data(), pSecond);
}

TEST_F(CGraphicsCommandBatchTest, FailedSurfaceAdmissionDoesNotPinTheHostAllocation)
{
	using TCmd = CCommandBuffer::SCommand_RenderProceduralEntityBatch;
	IGraphics::CProceduralEntitySurface Surface;
	std::vector<TCmd::SInstance> vCells(3);
	auto *pData = vCells.data();
	Surface.Publish(vCells);
	CCommandBuffer Full(1, 1);
	EXPECT_FALSE(Full.TryRecordSurface(TCmd(), Surface));
	EXPECT_EQ(Full.Head(), nullptr);
	Surface.Recycle(vCells);
	EXPECT_EQ(vCells.data(), pData);
	vCells.resize(TCmd::MAX_INSTANCES + 1);
	Surface.Publish(vCells);
	EXPECT_FALSE(m_Buffer.TryRecordSurface(TCmd(), Surface));
	EXPECT_EQ(m_Buffer.Head(), nullptr);
}

TEST_F(CGraphicsCommandBatchTest, IndexGrowthKeepsItsFirstPositionAndRespectsSignalsAndReset)
{
	using SNotify = CCommandBuffer::SCommand_IndicesRequiredNumNotify;
	constexpr unsigned Base = CCommandBuffer::MAX_VERTICES / 4 * 6;
	SNotify Request;
	Request.m_RequiredIndicesNum = Base + 6;
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Request));
	const auto *pFirst = static_cast<const SNotify *>(m_Buffer.Head());
	ASSERT_NE(pFirst, nullptr);
	AddInitial(MakeCommand());
	Request.m_RequiredIndicesNum = Base + 60;
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Request));
	Request.m_RequiredIndicesNum = Base + 12;
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Request));
	ASSERT_EQ(m_Buffer.m_CommandCount, 2u);
	EXPECT_EQ(pFirst->m_RequiredIndicesNum, Base + 60);
	ASSERT_NE(pFirst->m_pNext, nullptr);
	EXPECT_EQ(pFirst->m_pNext->m_Cmd, CCommandBuffer::CMD_RENDER);

	CCommandBuffer::SCommand_Signal Signal;
	Signal.m_pSemaphore = nullptr;
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Signal));
	Request.m_RequiredIndicesNum = Base + 120;
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Request));
	EXPECT_EQ(m_Buffer.m_CommandCount, 4u);
	EXPECT_EQ(pFirst->m_RequiredIndicesNum, Base + 60);
	const auto *pSignal = pFirst->m_pNext->m_pNext;
	ASSERT_NE(pSignal, nullptr);
	ASSERT_EQ(pSignal->m_Cmd, CCommandBuffer::CMD_SIGNAL);
	ASSERT_NE(pSignal->m_pNext, nullptr);
	EXPECT_EQ(static_cast<const SNotify *>(pSignal->m_pNext)->m_RequiredIndicesNum, Base + 120);

	m_Buffer.Reset();
	Request.m_RequiredIndicesNum = Base + 12;
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Request));
	ASSERT_EQ(m_Buffer.m_CommandCount, 1u);
	ASSERT_NE(m_Buffer.Head(), nullptr);
	EXPECT_EQ(static_cast<const SNotify *>(m_Buffer.Head())->m_RequiredIndicesNum, Base + 12);
}

TEST_F(CGraphicsCommandBatchTest, AdjacentBatchesPreserveVerticesAndDrawOrder)
{
	const auto First = MakeCommand();
	AddInitial(First);
	const auto Second = MakeCommand();
	ASSERT_NE(Second.m_pVertices, nullptr);
	for(unsigned i = 0; i < 4; ++i)
	{
		First.m_pVertices[i].m_Pos = {float(i), 1.0f};
		First.m_pVertices[i].m_Color = {255, 0, 0, 128};
		Second.m_pVertices[i].m_Pos = {float(i), 2.0f};
		Second.m_pVertices[i].m_Color = {0, 255, 0, 128};
	}
	ASSERT_TRUE(m_Buffer.TryMergeRenderCommand(Second));
	const auto *pMerged = static_cast<const CCommandBuffer::SCommand_Render *>(m_Buffer.Head());
	EXPECT_EQ(pMerged->m_PrimCount, 2u);
	EXPECT_EQ(pMerged->m_pVertices, First.m_pVertices);
	EXPECT_EQ(pMerged->m_pNext, nullptr);
	EXPECT_EQ(m_Buffer.m_CommandCount, 1u);
	EXPECT_EQ(m_Buffer.m_RenderCallCount, 1u);
	for(unsigned i = 0; i < 8; ++i)
	{
		EXPECT_FLOAT_EQ(pMerged->m_pVertices[i].m_Pos.y, i < 4 ? 1.0f : 2.0f);
		EXPECT_EQ(pMerged->m_pVertices[i].m_Color.r, i < 4 ? 255 : 0);
		EXPECT_EQ(pMerged->m_pVertices[i].m_Color.a, 128);
	}
}

TEST_F(CGraphicsCommandBatchTest, EveryRenderStateDifferenceSeparatesBatches)
{
	const auto First = MakeCommand();
	AddInitial(First);
	const auto Second = MakeCommand();
	const auto RejectChange = [&](const auto &Change) {
		auto Changed = Second;
		Change(Changed.m_State);
		EXPECT_FALSE(m_Buffer.TryMergeRenderCommand(Changed));
	};
	RejectChange([](auto &State) { State.m_Texture = 5; });
	RejectChange([](auto &State) { State.m_BlendMode = EBlendMode::ADDITIVE; });
	RejectChange([](auto &State) { State.m_WrapMode = EWrapMode::CLAMP; });
	RejectChange([](auto &State) { State.m_ScreenTL.x = 1.0f; });
	RejectChange([](auto &State) { State.m_ScreenTL.y = 1.0f; });
	RejectChange([](auto &State) { State.m_ScreenBR.x = 1.0f; });
	RejectChange([](auto &State) { State.m_ScreenBR.y = 1.0f; });
	RejectChange([](auto &State) { State.m_ClipEnable = true; });
	RejectChange([](auto &State) { State.m_ClipX = 1; });
	RejectChange([](auto &State) { State.m_ClipY = 1; });
	RejectChange([](auto &State) { State.m_ClipW = 1; });
	RejectChange([](auto &State) { State.m_ClipH = 1; });
	EXPECT_TRUE(m_Buffer.TryMergeRenderCommand(Second));
}

TEST_F(CGraphicsCommandBatchTest, ResourceReadbackAndPassCommandsSeparateBatches)
{
	for(const unsigned CommandId : {CCommandBuffer::CMD_TEXTURE_UPDATE, CCommandBuffer::CMD_RENDER_TARGET_BEGIN, CCommandBuffer::CMD_RENDER_TARGET_READBACK, CCommandBuffer::CMD_CLEAR, CCommandBuffer::CMD_SWAP, CCommandBuffer::CMD_SIGNAL})
	{
		m_Buffer.Reset();
		AddInitial(MakeCommand());
		ASSERT_TRUE(m_Buffer.AddCommandUnsafe(CCommandBuffer::SCommand(CommandId)));
		EXPECT_FALSE(m_Buffer.TryMergeRenderCommand(MakeCommand()));
		EXPECT_EQ(m_Buffer.m_CommandCount, 2u);
	}
}

TEST_F(CGraphicsCommandBatchTest, DataGapsAndDifferentPrimitivesSeparateBatches)
{
	AddInitial(MakeCommand());
	ASSERT_NE(m_Buffer.AllocData(16), nullptr);
	EXPECT_FALSE(m_Buffer.TryMergeRenderCommand(MakeCommand()));
	m_Buffer.Reset();
	AddInitial(MakeCommand());
	EXPECT_FALSE(m_Buffer.TryMergeRenderCommand(MakeCommand(2, EPrimitiveType::TRIANGLES)));
}

TEST_F(CGraphicsCommandBatchTest, TriangleAndLineBatchesRespectVertexLayout)
{
	for(const auto Primitive : {EPrimitiveType::TRIANGLES, EPrimitiveType::LINES})
	{
		m_Buffer.Reset();
		// 四个图元使下一次分配无需填充对齐字节。
		AddInitial(MakeCommand(4, Primitive));
		EXPECT_TRUE(m_Buffer.TryMergeRenderCommand(MakeCommand(4, Primitive)));
		EXPECT_EQ(static_cast<const CCommandBuffer::SCommand_Render *>(m_Buffer.Head())->m_PrimCount, 8u);
	}
}

TEST_F(CGraphicsCommandBatchTest, VertexLimitAllowsExactFitAndRejectsOverflow)
{
	AddInitial(MakeCommand(CCommandBuffer::MAX_VERTICES / 4 - 1));
	ASSERT_TRUE(m_Buffer.TryMergeRenderCommand(MakeCommand()));
	EXPECT_FALSE(m_Buffer.TryMergeRenderCommand(MakeCommand()));
	EXPECT_EQ(static_cast<const CCommandBuffer::SCommand_Render *>(m_Buffer.Head())->m_PrimCount, unsigned(CCommandBuffer::MAX_VERTICES / 4));
}

TEST_F(CGraphicsCommandBatchTest, ResetDoesNotReuseSubmittedTail)
{
	AddInitial(MakeCommand());
	m_Buffer.Reset();
	EXPECT_FALSE(m_Buffer.TryMergeRenderCommand(MakeCommand()));
	EXPECT_EQ(m_Buffer.Head(), nullptr);
	EXPECT_EQ(m_Buffer.m_CommandCount, 0u);
}

TEST_F(CGraphicsCommandBatchTest, MergeNeedsNoAdditionalCommandStorage)
{
	AddInitial(MakeCommand());
	const unsigned Remaining = m_Buffer.m_CmdBuffer.DataSize() - m_Buffer.m_CmdBuffer.DataUsed();
	ASSERT_NE(m_Buffer.m_CmdBuffer.Alloc(Remaining, 1), nullptr);
	EXPECT_TRUE(m_Buffer.TryMergeRenderCommand(MakeCommand()));
	EXPECT_EQ(m_Buffer.m_CommandCount, 1u);
}

namespace
{
	class CBackdropPyramidTest : public CGraphicsCommandBatchTest
	{
	protected:
		const CCommandBuffer::SCommand_RenderTarget_CaptureBackbuffer *m_pCapture = nullptr;
		std::array<CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass *, 4> m_apPasses{};

		void SetUp() override
		{
			m_Buffer.BeginBackdropCommands();
			CCommandBuffer::SCommand_RenderTarget_CaptureBackbuffer Capture;
			Capture.m_TargetId = 0;
			ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Capture));
			m_pCapture = static_cast<const CCommandBuffer::SCommand_RenderTarget_CaptureBackbuffer *>(m_Buffer.Head());
			const ivec2 aSizes[] = {{961, 541}, {481, 271}, {241, 136}, {1921, 1081}};
			const int aPath[] = {0, 1, 2, 1, 3};
			auto *pPrevious = m_Buffer.Head();
			for(int i = 0; i < 4; ++i)
			{
				CCommandBuffer::SCommand_RenderTarget_Begin Begin;
				Begin.m_TargetId = aPath[i + 1];
				CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass Pass;
				Pass.m_Mode = IGraphics::EBlurMode::NOISE;
				Pass.m_Pass = i < 2 ? (i == 0 ? 0 : 4) : (i == 3 ? 2 : 1);
				Pass.m_Upsample = i >= 2;
				Pass.m_SourceTargetId = aPath[i];
				Pass.m_SourceSize = aSizes[aPath[i]];
				Pass.m_DestinationSize = aSizes[aPath[i + 1]];
				ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Begin));
				ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Pass));
				ASSERT_TRUE(m_Buffer.AddCommandUnsafe(CCommandBuffer::SCommand_RenderTarget_End{}));
				m_apPasses[i] = static_cast<CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass *>(pPrevious->m_pNext->m_pNext);
				pPrevious = m_apPasses[i]->m_pNext;
			}
			m_Buffer.EndBackdropCommands();
			SelectConsumers();
		}

		virtual void SelectConsumers()
		{
			m_Buffer.UseBackdropRegion({0.0f, 0.0f, 0.1f, 0.1f});
			m_Buffer.UseBackdropRegion({0.9f, 0.9f, 1.0f, 1.0f});
		}
	};

	class CBackdropSinglePanelTest : public CBackdropPyramidTest
	{
		void SelectConsumers() override
		{
			m_Buffer.UseBackdropRegion({0.2f, 0.3f, 0.4f, 0.5f});
		}
	};
}

TEST_F(CBackdropSinglePanelTest, AttachmentBoundsFollowPaddedSamplesUntilTheSizeChanges)
{
	m_Buffer.DiscardUnusedBackdrop(true);
	auto *pPrevious = static_cast<const CCommandBuffer::SCommand *>(m_pCapture);
	for(const auto *pPass : m_apPasses)
	{
		const auto *pBegin = static_cast<const CCommandBuffer::SCommand_RenderTarget_Begin *>(pPrevious->m_pNext);
		const auto Size = pPass->m_DestinationSize;
		ASSERT_EQ(pPass->m_Regions.m_Count, 1);
		const auto Expected = pPass->m_Regions.m_aRects[0].Scissor(Size.x, Size.y);
		ASSERT_TRUE(pBegin->HasFilterArea(Size.x, Size.y));
		EXPECT_EQ(pBegin->m_FilterArea.m_X0, Expected.m_X0);
		EXPECT_EQ(pBegin->m_FilterArea.m_X1, Expected.m_X1);
		EXPECT_EQ(pBegin->m_FilterArea.m_Y0, Expected.m_Y0);
		EXPECT_EQ(pBegin->m_FilterArea.m_Y1, Expected.m_Y1);
		EXPECT_FALSE(pBegin->HasFilterArea(Size.x + 1, Size.y));
		pPrevious = pPass->m_pNext;
	}
}

TEST(GraphicsBackdropAttachment, InvalidOrUnboundedRectanglesUseTheFullAttachment)
{
	CCommandBuffer::SCommand_RenderTarget_Begin Begin;
	Begin.m_FilterSize = ivec2(32, 16);
	Begin.m_FilterArea = {0, 0, 32, 16};
	EXPECT_FALSE(Begin.HasFilterArea(32, 16));
	Begin.m_FilterArea = {-1, 0, 20, 8};
	EXPECT_FALSE(Begin.HasFilterArea(32, 16));
	Begin.m_FilterArea = {4, 3, 20, 17};
	EXPECT_FALSE(Begin.HasFilterArea(32, 16));
	Begin.m_FilterArea = {4, 3, 20, 16};
	EXPECT_TRUE(Begin.HasFilterArea(32, 16));
}

TEST_F(CBackdropSinglePanelTest, InterruptedSourcePreservesFullClears)
{
	m_apPasses[2]->m_SourceTargetId = 7;
	m_Buffer.DiscardUnusedBackdrop(true);
	for(const auto *p = m_Buffer.Head(); p; p = p->m_pNext)
		if(p->m_Cmd == CCommandBuffer::CMD_RENDER_TARGET_BEGIN)
			EXPECT_EQ(static_cast<const CCommandBuffer::SCommand_RenderTarget_Begin *>(p)->m_FilterSize, ivec2(0, 0));
}

namespace
{
	class CFilterLoadTest : public ::testing::Test
	{
	protected:
		std::array<opengl_render_target::STarget, 2> m_aTargets{};
		CCommandBuffer::SCommand_RenderTarget_Begin m_Begin;
		CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass m_Filter;
		CCommandBuffer::SCommand_RenderTarget_End m_End;

		void SetUp() override
		{
			m_aTargets[0].m_Texture = 41;
			m_aTargets[1].m_Texture = 42;
			m_aTargets[1].m_Framebuffer = 5;
			for(auto &Target : m_aTargets)
			{
				Target.m_Width = 320;
				Target.m_Height = 180;
			}
			m_Begin.m_TargetId = 1;
			m_Begin.m_pNext = &m_Filter;
			m_Filter.m_SourceTargetId = 0;
			m_Filter.m_SourceSize = m_Filter.m_DestinationSize = ivec2(320, 180);
			m_Filter.m_Radius = 4;
			m_Filter.m_pNext = &m_End;
		}

		bool Overwrites() const { return CCommandBuffer::CanOverwriteWithFilter(m_Begin, m_aTargets); }
	};
}

TEST_F(CFilterLoadTest, FullPassNeedsContiguousCommandsAndBothTextures)
{
	ASSERT_TRUE(Overwrites());
	m_Filter.m_pNext = nullptr;
	EXPECT_FALSE(Overwrites());
	CCommandBuffer::SCommand_Clear Clear;
	m_Filter.m_pNext = &Clear;
	Clear.m_pNext = &m_End;
	EXPECT_FALSE(Overwrites());
	m_Filter.m_pNext = &m_End;
	m_Begin.m_pNext = &m_End;
	EXPECT_FALSE(Overwrites());
	m_Begin.m_pNext = &m_Filter;
	ASSERT_TRUE(Overwrites());

	m_aTargets[0].m_Texture = m_aTargets[1].m_Texture;
	EXPECT_FALSE(Overwrites());
	m_aTargets[0].m_Texture = 0;
	EXPECT_FALSE(Overwrites());
	m_aTargets[0].m_Texture = 41;
	m_aTargets[1].m_Texture = 0;
	EXPECT_FALSE(Overwrites());
	m_aTargets[1].m_Texture = 42;
	m_aTargets[1].m_Framebuffer = 0;
	EXPECT_FALSE(Overwrites());
}

TEST_F(CFilterLoadTest, RejectsFeedbackMissingTargetsAndInvalidKernels)
{
	m_Filter.m_SourceTargetId = m_Begin.m_TargetId;
	EXPECT_FALSE(m_Filter.CanDraw(1, m_aTargets));
	EXPECT_FALSE(Overwrites());
	m_Filter.m_SourceTargetId = -1;
	EXPECT_FALSE(Overwrites());
	m_Filter.m_SourceTargetId = 2;
	EXPECT_FALSE(Overwrites());
	m_Filter.m_SourceTargetId = 0;
	m_Begin.m_TargetId = 2;
	EXPECT_FALSE(Overwrites());
	m_Begin.m_TargetId = 1;
	m_Filter.m_Radius = 0;
	EXPECT_FALSE(Overwrites());
	m_Filter.m_Radius = IGraphics::GAUSSIAN_BLUR_MAX_RADIUS + 1;
	EXPECT_FALSE(Overwrites());
	m_Filter.m_Radius = IGraphics::GAUSSIAN_BLUR_MAX_RADIUS;
	ASSERT_TRUE(Overwrites());
	m_Filter.m_Pass = 2;
	EXPECT_FALSE(Overwrites());
}

TEST_F(CFilterLoadTest, RetainsClearsForDepthMultisampleAndReusedSlots)
{
	m_aTargets[1].m_HasDepth = true;
	EXPECT_FALSE(Overwrites());
	m_aTargets[1].m_HasDepth = false;
	m_aTargets[1].m_SampleCount = 4;
	EXPECT_FALSE(Overwrites());
	m_aTargets[1].m_SampleCount = 1;
	ASSERT_TRUE(Overwrites());

	m_aTargets[1].m_Height = 181;
	EXPECT_FALSE(m_Filter.CanDraw(1, m_aTargets));
	EXPECT_FALSE(Overwrites());
	m_aTargets[0].m_Height = 181;
	EXPECT_TRUE(m_Filter.CanDraw(1, m_aTargets));
	EXPECT_FALSE(Overwrites());
	m_Filter.m_DestinationSize.y = 181;
	EXPECT_FALSE(Overwrites());
	m_Filter.m_SourceSize.y = 181;
	EXPECT_TRUE(Overwrites());
}

TEST_F(CFilterLoadTest, DualPassNeedsBothAxesAndAConsistentDirection)
{
	m_Filter.m_Mode = IGraphics::EBlurMode::DUAL;
	m_Filter.m_Pass = 4;
	ASSERT_FALSE(Overwrites());
	m_aTargets[1].m_Width = m_Filter.m_DestinationSize.x = 160;
	EXPECT_FALSE(Overwrites());
	m_aTargets[1].m_Height = m_Filter.m_DestinationSize.y = 90;
	EXPECT_TRUE(Overwrites());
	m_Filter.m_Upsample = true;
	m_Filter.m_Pass = 1;
	EXPECT_FALSE(Overwrites());
	m_aTargets[1].m_Width = m_Filter.m_DestinationSize.x = 640;
	m_aTargets[1].m_Height = m_Filter.m_DestinationSize.y = 360;
	EXPECT_TRUE(Overwrites());
	m_Filter.m_Pass = 4;
	EXPECT_FALSE(Overwrites());
}

TEST_F(CFilterLoadTest, PartialFilterNeedsProofThatNoReaderObservesTheGaps)
{
	ASSERT_TRUE(m_Filter.m_Regions.Add({0.125f, 0.125f, 0.875f, 0.875f}));
	EXPECT_FALSE(Overwrites());
	m_Begin.m_FilterArea = m_Filter.m_Regions.m_aRects[0].Scissor(320, 180);
	m_Begin.m_FilterSize = ivec2(320, 179);
	EXPECT_FALSE(Overwrites());
	m_Begin.m_FilterSize = m_Filter.m_DestinationSize;
	EXPECT_TRUE(Overwrites());
	m_Begin.m_FilterArea.m_X1 = 321;
	EXPECT_FALSE(Overwrites());
}

TEST_F(CBackdropPyramidTest, EveryLevelOverwritesTheProvenRegionsEvenWhenTheirEnvelopeIsFullScreen)
{
	std::array<opengl_render_target::STarget, 4> aTargets{};
	for(auto *pPass : m_apPasses)
	{
		pPass->m_Radius = 4;
		auto &Source = aTargets[pPass->m_SourceTargetId];
		Source.m_Texture = pPass->m_SourceTargetId + 1;
		Source.m_Width = pPass->m_SourceSize.x;
		Source.m_Height = pPass->m_SourceSize.y;
	}
	aTargets[3].m_Texture = 4;
	aTargets[3].m_Width = 1921;
	aTargets[3].m_Height = 1081;
	for(auto &Target : aTargets)
		Target.m_Framebuffer = Target.m_Texture;
	m_Buffer.DiscardUnusedBackdrop(true);
	ASSERT_EQ(m_apPasses.back()->m_Regions.m_Count, 2);
	int Passes = 0;
	for(const auto *p = m_Buffer.Head(); p; p = p->m_pNext)
	{
		if(p->m_Cmd != CCommandBuffer::CMD_RENDER_TARGET_BEGIN)
			continue;
		const auto &Begin = *static_cast<const CCommandBuffer::SCommand_RenderTarget_Begin *>(p);
		EXPECT_TRUE(CCommandBuffer::CanOverwriteWithFilter(Begin, aTargets));
		++Passes;
	}
	EXPECT_EQ(Passes, 4);
}

TEST_F(CBackdropPyramidTest, FourSeparateHudAreasStayClippedThroughTheWholePyramid)
{
	m_Buffer.UseBackdropRegion({0.9f, 0.0f, 1.0f, 0.1f});
	m_Buffer.UseBackdropRegion({0.0f, 0.9f, 0.1f, 1.0f});
	m_Buffer.DiscardUnusedBackdrop(true);
	for(const auto *pPass : m_apPasses)
	{
		const auto &Regions = pPass->m_Regions;
		ASSERT_EQ(Regions.m_Count, 4);
		for(int i = 0; i < Regions.m_Count; ++i)
		{
			const auto Clip = Regions.m_aRects[i].Scissor(pPass->m_DestinationSize.x, pPass->m_DestinationSize.y);
			EXPECT_GE(Clip.m_X0, 0);
			EXPECT_LT(Clip.m_X0, Clip.m_X1);
			EXPECT_LE(Clip.m_X1, pPass->m_DestinationSize.x);
			EXPECT_GE(Clip.m_Y0, 0);
			EXPECT_LT(Clip.m_Y0, Clip.m_Y1);
			EXPECT_LE(Clip.m_Y1, pPass->m_DestinationSize.y);
		}
	}
	EXPECT_EQ(m_pCapture->m_Regions.m_Count, 4);
}

TEST_F(CBackdropPyramidTest, MergingNearbyPanelsOnSmallerLevelsKeepsTheirEntireFootprint)
{
	const SBackdropRegion aPanels[] = {{0.0f, 0.0f, 0.1f, 0.1f}, {0.9f, 0.9f, 1.0f, 1.0f}, {0.88f, 0.05f, 1.0f, 0.18f}, {0.88f, 0.29f, 1.0f, 0.47f}};
	m_Buffer.UseBackdropRegion(aPanels[2]);
	m_Buffer.UseBackdropRegion(aPanels[3]);
	m_Buffer.DiscardUnusedBackdrop(true);
	EXPECT_EQ(m_apPasses.back()->m_Regions.m_Count, 4);
	EXPECT_EQ(m_apPasses.front()->m_Regions.m_Count, 3);
	const auto CheckCoverage = [&](const SBackdropRegions &Regions) {
		for(const auto &Panel : aPanels)
			EXPECT_TRUE(std::any_of(Regions.m_aRects.begin(), Regions.m_aRects.begin() + Regions.m_Count, [&](const SBackdropRegion &Region) {
				return Region.m_U0 <= Panel.m_U0 && Region.m_V0 <= Panel.m_V0 && Region.m_U1 >= Panel.m_U1 && Region.m_V1 >= Panel.m_V1;
			}));
	};
	for(const auto *pPass : m_apPasses)
		CheckCoverage(pPass->m_Regions);
	CheckCoverage(m_pCapture->m_Regions);
}

TEST_F(CBackdropPyramidTest, KeepsBothCornersAndExpandsSamplesBackToCaptureAtOddSizes)
{
	m_Buffer.DiscardUnusedBackdrop(true);
	ASSERT_EQ(m_Buffer.m_CommandCount, 13u);
	ASSERT_EQ(m_pCapture->m_Regions.m_Count, 2);
	const auto Near = m_pCapture->m_Regions.m_aRects[0].Scissor(961, 541);
	EXPECT_EQ(Near.m_X0, 0);
	EXPECT_EQ(Near.m_Y0, 0);
	EXPECT_GT(Near.m_X1, 100);
	EXPECT_LT(Near.m_X1, 480);
	for(const auto *pPass : m_apPasses)
	{
		ASSERT_EQ(pPass->m_Regions.m_Count, 2);
		const auto &Far = pPass->m_Regions.m_aRects[1];
		EXPECT_LE(Far.m_U0, 0.9f);
		EXPECT_GT(Far.m_U0, 0.5f);
		EXPECT_EQ(Far.m_U1, 1.0f);
		EXPECT_EQ(Far.m_V1, 1.0f);
	}
	EXPECT_EQ(m_apPasses.back()->m_Regions.m_aRects[0].m_U1, 0.1f);
}

TEST_F(CBackdropPyramidTest, DisconnectedSourceLeavesAllInputsUnclipped)
{
	m_apPasses[2]->m_SourceTargetId = 8;
	m_Buffer.DiscardUnusedBackdrop(true);
	EXPECT_EQ(m_pCapture->m_Regions.m_Count, 0);
	for(int i = 0; i < 3; ++i)
		EXPECT_EQ(m_apPasses[i]->m_Regions.m_Count, 0);
	EXPECT_EQ(m_apPasses.back()->m_Regions.m_Count, 2);
}

TEST_F(CBackdropPyramidTest, WholeTextureConsumerOverridesEveryPanel)
{
	m_Buffer.UseBackdropCommands();
	m_Buffer.DiscardUnusedBackdrop(true);
	EXPECT_EQ(m_pCapture->m_Regions.m_Count, 0);
	for(const auto *pPass : m_apPasses)
		EXPECT_EQ(pPass->m_Regions.m_Count, 0);
}

TEST(BackdropRegions, UpsampleCoversNoiseAndBothBilinearNeighbors)
{
	SBackdropRegions Regions;
	ASSERT_TRUE(Regions.Add({0.25f, 0.25f, 0.5f, 0.5f}));
	const auto Source = Regions.DualKawaseSource({128, 64}, {256, 128}, true);
	ASSERT_EQ(Source.m_Count, 1);
	const auto Rect = Source.m_aRects[0].Scissor(128, 64);
	EXPECT_LE(Rect.m_X0, 29);
	EXPECT_LE(Rect.m_Y0, 13);
	EXPECT_GE(Rect.m_X1, 67);
	EXPECT_GE(Rect.m_Y1, 35);
	EXPECT_EQ(Regions.DualKawaseSource({0, 64}, {256, 128}, true).m_Count, 0);
}

TEST_F(CGraphicsCommandBatchTest, OnlyFinalBlurPassUsesCurrentFrameSamples)
{
	m_Buffer.BeginBackdropCommands();
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass{}));
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass{}));
	m_Buffer.EndBackdropCommands();
	m_Buffer.UseBackdropRegion({0.8f, 0.9f, 1.0f, 1.0f});
	m_Buffer.UseBackdropRegion({0.0f, 0.0f, 0.2f, 0.1f});
	m_Buffer.DiscardUnusedBackdrop();
	ASSERT_EQ(m_Buffer.m_CommandCount, 2u);
	const auto *pFirst = static_cast<const CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass *>(m_Buffer.Head());
	EXPECT_EQ(pFirst->m_Regions.m_Count, 0);
	const auto &Regions = static_cast<const CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass *>(pFirst->m_pNext)->m_Regions;
	ASSERT_EQ(Regions.m_Count, 2);
	const auto Top = Regions.m_aRects[0].Scissor(961, 541);
	EXPECT_LT(Top.m_X0, 769);
	EXPECT_GT(Top.m_Y0, 480);
	EXPECT_EQ(Top.m_X1, 961);
	EXPECT_EQ(Top.m_Y1, 541);
	const auto Bottom = Regions.m_aRects[1].Scissor(961, 541);
	EXPECT_EQ(Bottom.m_X0, 0);
	EXPECT_EQ(Bottom.m_Y0, 0);
	EXPECT_GT(Bottom.m_X1, 192);
	EXPECT_GT(Bottom.m_Y1, 54);
}

TEST_F(CGraphicsCommandBatchTest, StackedHudPanelsLeaveRoomForChatAndAnotherCorner)
{
	using TPass = CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass;
	m_Buffer.BeginBackdropCommands();
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(TPass{}));
	m_Buffer.EndBackdropCommands();

	// 右下角三块面板有小间距，聊天和右上角需要各自独立的裁剪区域。
	const SBackdropRegion aPanels[] = {
		{0.88f, 0.31f, 1.0f, 0.57f},
		{0.89f, 0.16f, 1.0f, 0.21f},
		{0.89f, 0.09f, 1.0f, 0.14f},
		{0.02f, 0.10f, 0.16f, 0.14f},
		{0.02f, 0.14f, 0.42f, 0.21f},
		{0.84f, 0.88f, 0.98f, 0.96f},
	};
	for(const auto &Panel : aPanels)
		m_Buffer.UseBackdropRegion(Panel);
	m_Buffer.DiscardUnusedBackdrop();

	ASSERT_NE(m_Buffer.Head(), nullptr);
	const auto &Regions = static_cast<const TPass *>(m_Buffer.Head())->m_Regions;
	ASSERT_EQ(Regions.m_Count, 3);
	for(const auto &Panel : aPanels)
	{
		const auto Required = Panel.Scissor(961, 541);
		bool Covered = false;
		for(int i = 0; i < Regions.m_Count; ++i)
		{
			const auto Clip = Regions.m_aRects[i].Scissor(961, 541);
			Covered |= Clip.m_X0 <= Required.m_X0 && Clip.m_X1 >= Required.m_X1 && Clip.m_Y0 <= Required.m_Y0 && Clip.m_Y1 >= Required.m_Y1;
		}
		EXPECT_TRUE(Covered);
	}
}

TEST_F(CGraphicsCommandBatchTest, MoreThanFourPanelsStayIndividuallyClipped)
{
	using TPass = CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass;
	m_Buffer.BeginBackdropCommands();
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(TPass{}));
	m_Buffer.EndBackdropCommands();
	const SBackdropRegion aPanels[] = {
		{0.0f, 0.0f, 0.04f, 0.1f},
		{0.11f, 0.0f, 0.15f, 0.1f},
		{0.22f, 0.0f, 0.26f, 0.1f},
		{0.33f, 0.0f, 0.37f, 0.1f},
		{0.44f, 0.0f, 0.48f, 0.1f},
		{0.55f, 0.0f, 0.59f, 0.1f},
	};
	for(const auto &Panel : aPanels)
		m_Buffer.UseBackdropRegion(Panel);
	m_Buffer.DiscardUnusedBackdrop();
	ASSERT_NE(m_Buffer.Head(), nullptr);
	const auto &Regions = static_cast<const TPass *>(m_Buffer.Head())->m_Regions;
	EXPECT_EQ(Regions.m_Count, 6);
	for(const auto &Panel : aPanels)
		EXPECT_TRUE(std::any_of(Regions.m_aRects.begin(), Regions.m_aRects.begin() + Regions.m_Count, [&](const SBackdropRegion &Region) {
			return Region.m_U0 <= Panel.m_U0 && Region.m_V0 <= Panel.m_V0 && Region.m_U1 >= Panel.m_U1 && Region.m_V1 >= Panel.m_V1;
		}));
}

TEST_F(CGraphicsCommandBatchTest, RegionOverflowMergesOnlyTheCheapestPairAndCoversEveryPanel)
{
	using TPass = CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass;
	m_Buffer.BeginBackdropCommands();
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(TPass{}));
	m_Buffer.EndBackdropCommands();
	SBackdropRegion aPanels[SBackdropRegions::MAX_REGIONS + 1];
	for(int i = 0; i <= SBackdropRegions::MAX_REGIONS; ++i)
	{
		const float X = i * 0.11f;
		aPanels[i] = {X, 0.0f, X + 0.04f, 0.1f};
		m_Buffer.UseBackdropRegion(aPanels[i]);
	}
	m_Buffer.DiscardUnusedBackdrop();
	ASSERT_NE(m_Buffer.Head(), nullptr);
	const auto &Regions = static_cast<const TPass *>(m_Buffer.Head())->m_Regions;
	ASSERT_EQ(Regions.m_Count, SBackdropRegions::MAX_REGIONS);
	float Area = 0;
	for(const auto &Region : Regions.m_aRects)
		Area += Region.Area();
	EXPECT_NEAR(Area, 0.1f * (9.f * 0.04f + 0.07f), 0.00001f);
	for(const auto &Panel : aPanels)
		EXPECT_TRUE(std::any_of(Regions.m_aRects.begin(), Regions.m_aRects.end(), [&](const SBackdropRegion &Region) {
			return Region.m_U0 <= Panel.m_U0 && Region.m_V0 <= Panel.m_V0 &&
			       Region.m_U1 >= Panel.m_U1 && Region.m_V1 >= Panel.m_V1;
		}));
}

TEST_F(CGraphicsCommandBatchTest, ExternalSourceClipsAllBlurStagesAndKeepsEarlierDraws)
{
	using TPass = CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass;
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(CCommandBuffer::SCommand_RenderTarget_Draw{}));
	m_Buffer.BeginBackdropCommands();
	for(int i = 0; i < 2; ++i)
	{
		CCommandBuffer::SCommand_RenderTarget_Begin Begin;
		Begin.m_TargetId = 2 + i;
		TPass Pass;
		Pass.m_SourceTargetId = 1 + i;
		Pass.m_SourceSize = Pass.m_DestinationSize = ivec2(128, 128);
		Pass.m_Horizontal = i == 0;
		Pass.m_Radius = 4;
		Pass.m_Pass = i;
		ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Begin));
		ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Pass));
		ASSERT_TRUE(m_Buffer.AddCommandUnsafe(CCommandBuffer::SCommand_RenderTarget_End{}));
	}
	m_Buffer.EndBackdropCommands();
	m_Buffer.UseBackdropRegion({0.25f, 0.25f, 0.5f, 0.5f});
	m_Buffer.BeginBackdropCommands();
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(TPass{}));
	m_Buffer.EndBackdropCommands();
	m_Buffer.DiscardUnusedBackdrop(true);
	ASSERT_NE(m_Buffer.Head(), nullptr);
	EXPECT_EQ(m_Buffer.Head()->m_Cmd, CCommandBuffer::CMD_RENDER_TARGET_DRAW);
	int Passes = 0;
	for(auto *p = m_Buffer.Head(); p; p = p->m_pNext)
	{
		if(p->m_Cmd != CCommandBuffer::CMD_RENDER_TARGET_GAUSSIAN_BLUR_PASS)
			continue;
		const auto &Regions = static_cast<const TPass *>(p)->m_Regions;
		ASSERT_EQ(Regions.m_Count, 1);
		const auto &Rect = Regions.m_aRects[0];
		if(Passes++ == 0)
		{
			EXPECT_LT(Rect.m_V0, 0.25f);
			EXPECT_GT(Rect.m_V1, 0.5f);
		}
		else
			EXPECT_FLOAT_EQ(Rect.m_V0, 0.25f);
	}
	EXPECT_EQ(Passes, 2);
}

TEST_F(CGraphicsCommandBatchTest, CrossingPanelsRetainBlurTapsWithoutCapturingUnrelatedCorners)
{
	using TCapture = CCommandBuffer::SCommand_RenderTarget_CaptureBackbuffer;
	using TPass = CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass;
	m_Buffer.BeginBackdropCommands();
	TCapture Capture;
	Capture.m_TargetId = 0;
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Capture));
	for(int i = 0; i < 2; ++i)
	{
		CCommandBuffer::SCommand_RenderTarget_Begin Begin;
		Begin.m_TargetId = i + 1;
		TPass Pass;
		Pass.m_SourceTargetId = i;
		Pass.m_SourceSize = Pass.m_DestinationSize = ivec2(128, 128);
		Pass.m_Pass = i;
		Pass.m_Horizontal = i == 0;
		Pass.m_Radius = 4;
		ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Begin));
		ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Pass));
		ASSERT_TRUE(m_Buffer.AddCommandUnsafe(CCommandBuffer::SCommand_RenderTarget_End{}));
	}
	m_Buffer.EndBackdropCommands();
	m_Buffer.UseBackdropRegion({0.f, 0.4375f, 1.f, 0.5625f});
	m_Buffer.UseBackdropRegion({0.4375f, 0.f, 0.5625f, 1.f});
	m_Buffer.DiscardUnusedBackdrop(true);

	const auto Writes = [](const SBackdropRegions &Regions, int X, int Y) {
		const SBackdropScissors Clips(Regions, ivec2(128, 128));
		int Count = 0;
		for(int i = 0; i < Clips.m_Count; ++i)
		{
			const auto &R = Clips.m_aRects[i];
			Count += X >= R.m_X0 && X < R.m_X1 && Y >= R.m_Y0 && Y < R.m_Y1;
		}
		return Count;
	};
	int Stage = 0;
	for(const auto *p = m_Buffer.Head(); p; p = p->m_pNext)
	{
		if(p->m_Cmd != CCommandBuffer::CMD_RENDER_TARGET_CAPTURE_BACKBUFFER && p->m_Cmd != CCommandBuffer::CMD_RENDER_TARGET_GAUSSIAN_BLUR_PASS)
			continue;
		const bool IsCapture = p->m_Cmd == CCommandBuffer::CMD_RENDER_TARGET_CAPTURE_BACKBUFFER;
		ASSERT_EQ(IsCapture, Stage == 0);
		const auto &Regions = IsCapture ? static_cast<const TCapture *>(p)->m_Regions : static_cast<const TPass *>(p)->m_Regions;
		EXPECT_EQ(Writes(Regions, 64, 64), 1);
		EXPECT_EQ(Writes(Regions, 8, 8), 0);
		// 第一遍横向滤镜读左右邻居，第二遍纵向滤镜读上下邻居。
		EXPECT_EQ(Writes(Regions, 51, 8), Stage == 0 ? 1 : 0);
		EXPECT_EQ(Writes(Regions, 8, 51), Stage < 2 ? 1 : 0);
		++Stage;
	}
	EXPECT_EQ(Stage, 3);
}

TEST_F(CGraphicsCommandBatchTest, KarisCapturePrepassStillClipsBackToHalfResolutionCapture)
{
	m_Buffer.BeginBackdropCommands();
	CCommandBuffer::SCommand_RenderTarget_CaptureBackbuffer Capture;
	Capture.m_TargetId = 0;
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Capture));
	const auto *pCapture = static_cast<const CCommandBuffer::SCommand_RenderTarget_CaptureBackbuffer *>(m_Buffer.Head());
	const ivec2 aSizes[] = {{960, 540}, {480, 270}, {240, 135}, {120, 68}};
	const int aPath[] = {0, 1, 2, 3, 2, 1};
	const int aPass[] = {0, 0, 4, 1, 1};
	const bool aUpsample[] = {false, false, false, true, true};
	CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass *apPasses[5]{};
	for(int i = 0; i < 5; ++i)
	{
		CCommandBuffer::SCommand_RenderTarget_Begin Begin;
		Begin.m_TargetId = aPath[i + 1];
		CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass Pass;
		Pass.m_Mode = IGraphics::EBlurMode::DUAL;
		Pass.m_Pass = aPass[i];
		Pass.m_Upsample = aUpsample[i];
		Pass.m_SourceTargetId = aPath[i];
		Pass.m_SourceSize = aSizes[aPath[i]];
		Pass.m_DestinationSize = aSizes[aPath[i + 1]];
		ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Begin));
		ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Pass));
		ASSERT_TRUE(m_Buffer.AddCommandUnsafe(CCommandBuffer::SCommand_RenderTarget_End{}));
		CCommandBuffer::SCommand *pCurrent = m_Buffer.Head();
		for(int Skip = 0; Skip < i * 3; ++Skip)
			pCurrent = pCurrent->m_pNext;
		apPasses[i] = static_cast<CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass *>(pCurrent->m_pNext->m_pNext);
	}
	m_Buffer.EndBackdropCommands();
	m_Buffer.UseBackdropRegion({0.25f, 0.25f, 0.5f, 0.5f});
	m_Buffer.DiscardUnusedBackdrop(true);

	ASSERT_EQ(pCapture->m_Regions.m_Count, 1);
	EXPECT_LE(pCapture->m_Regions.m_aRects[0].m_U0, 0.25f);
	EXPECT_LE(pCapture->m_Regions.m_aRects[0].m_V0, 0.25f);
	EXPECT_GE(pCapture->m_Regions.m_aRects[0].m_U1, 0.5f);
	EXPECT_GE(pCapture->m_Regions.m_aRects[0].m_V1, 0.5f);
	for(const auto *pPass : apPasses)
		EXPECT_EQ(pPass->m_Regions.m_Count, 1);
}

TEST_F(CGraphicsCommandBatchTest, OverlappingRegionOverflowStillCoversUnion)
{
	using TPass = CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass;
	m_Buffer.BeginBackdropCommands();
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(TPass{}));
	m_Buffer.EndBackdropCommands();
	m_Buffer.UseBackdropRegion({0.0f, 0.1f, 0.2f, 0.3f});
	m_Buffer.UseBackdropRegion({0.4f, 0.2f, 0.7f, 0.5f});
	m_Buffer.UseBackdropRegion({0.1f, 0.2f, 0.5f, 0.4f});
	m_Buffer.DiscardUnusedBackdrop();
	ASSERT_NE(m_Buffer.Head(), nullptr);
	const auto &Regions = static_cast<const TPass *>(m_Buffer.Head())->m_Regions;
	ASSERT_EQ(Regions.m_Count, 1);
	EXPECT_FLOAT_EQ(Regions.m_aRects[0].m_U0, 0.0f);
	EXPECT_FLOAT_EQ(Regions.m_aRects[0].m_V0, 0.1f);
	EXPECT_FLOAT_EQ(Regions.m_aRects[0].m_U1, 0.7f);
	EXPECT_FLOAT_EQ(Regions.m_aRects[0].m_V1, 0.5f);
}

TEST_F(CGraphicsCommandBatchTest, DirectTextureReadForcesFullBlurEvenBetweenPanelDraws)
{
	m_Buffer.BeginBackdropCommands();
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass{}));
	m_Buffer.EndBackdropCommands();
	m_Buffer.UseBackdropRegion({0.1f, 0.2f, 0.3f, 0.4f});
	m_Buffer.UseBackdropCommands();
	m_Buffer.UseBackdropRegion({0.7f, 0.8f, 0.9f, 1.0f});
	m_Buffer.DiscardUnusedBackdrop();
	ASSERT_NE(m_Buffer.Head(), nullptr);
	EXPECT_EQ(static_cast<const CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass *>(m_Buffer.Head())->m_Regions.m_Count, 0);
}

TEST_F(CGraphicsCommandBatchTest, UnusedBackdropLeavesWorldAndHudInOrder)
{
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(CCommandBuffer::SCommand_Clear{}));
	m_Buffer.BeginBackdropCommands();
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(CCommandBuffer::SCommand_RenderTarget_CaptureBackbuffer{}));
	m_Buffer.EndBackdropCommands();
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(CCommandBuffer::SCommand_Swap{}));
	m_Buffer.DiscardUnusedBackdrop();
	ASSERT_EQ(m_Buffer.m_CommandCount, 2u);
	EXPECT_EQ(m_Buffer.Head()->m_Cmd, CCommandBuffer::CMD_CLEAR);
	EXPECT_EQ(m_Buffer.Head()->m_pNext->m_Cmd, CCommandBuffer::CMD_SWAP);
	EXPECT_EQ(m_Buffer.Head()->m_pNext->m_pNext, nullptr);
}

TEST_F(CGraphicsCommandBatchTest, BackdropConsumerKeepsCaptureAtOriginalBoundary)
{
	m_Buffer.BeginBackdropCommands();
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(CCommandBuffer::SCommand_RenderTarget_CaptureBackbuffer{}));
	m_Buffer.EndBackdropCommands();
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(CCommandBuffer::SCommand_Clear{}));
	m_Buffer.UseBackdropCommands();
	m_Buffer.DiscardUnusedBackdrop();
	ASSERT_EQ(m_Buffer.m_CommandCount, 2u);
	EXPECT_EQ(m_Buffer.Head()->m_Cmd, CCommandBuffer::CMD_RENDER_TARGET_CAPTURE_BACKBUFFER);
	EXPECT_EQ(m_Buffer.Head()->m_pNext->m_Cmd, CCommandBuffer::CMD_CLEAR);
}

TEST_F(CGraphicsCommandBatchTest, BackdropWithResourceCreationKeepsWholeGroup)
{
	m_Buffer.BeginBackdropCommands();
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(CCommandBuffer::SCommand_RenderTarget_Create{}));
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(CCommandBuffer::SCommand_RenderTarget_CaptureBackbuffer{}));
	m_Buffer.EndBackdropCommands();
	m_Buffer.DiscardUnusedBackdrop();
	ASSERT_EQ(m_Buffer.m_CommandCount, 2u);
	EXPECT_EQ(m_Buffer.Head()->m_Cmd, CCommandBuffer::CMD_RENDER_TARGET_CREATE);
}

TEST_F(CGraphicsCommandBatchTest, BackdropCrossingSubmissionKeepsBothBuffers)
{
	CCommandBuffer NextBuffer{8192, 1024};
	m_Buffer.BeginBackdropCommands();
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(CCommandBuffer::SCommand_RenderTarget_CaptureBackbuffer{}));

	// 捕获已经提交；后半段命令写入另一个缓冲，必须照常执行。
	ASSERT_TRUE(NextBuffer.AddCommandUnsafe(CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass{}));
	NextBuffer.EndBackdropCommands();
	NextBuffer.DiscardUnusedBackdrop();
	ASSERT_EQ(m_Buffer.m_CommandCount, 1u);
	ASSERT_EQ(NextBuffer.m_CommandCount, 1u);
	EXPECT_EQ(NextBuffer.Head()->m_Cmd, CCommandBuffer::CMD_RENDER_TARGET_GAUSSIAN_BLUR_PASS);

	m_Buffer.Reset();
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(CCommandBuffer::SCommand_RenderTarget_End{}));
	m_Buffer.EndBackdropCommands();
	m_Buffer.DiscardUnusedBackdrop();
	ASSERT_EQ(m_Buffer.m_CommandCount, 1u);
	EXPECT_EQ(m_Buffer.Head()->m_Cmd, CCommandBuffer::CMD_RENDER_TARGET_END);
}

namespace
{
	CCommandBuffer::SCommand_RenderText MakeOutline()
	{
		CCommandBuffer::SCommand_RenderText Cmd;
		Cmd.m_State.m_ScreenBR = {40, 20};
		Cmd.m_State.m_BlendMode = EBlendMode::ALPHA;
		Cmd.m_BufferContainerIndex = 5;
		Cmd.m_DrawNum = 24;
		Cmd.m_TextureSize = 1024;
		Cmd.m_TextTextureIndex = 6;
		Cmd.m_TextOutlineTextureIndex = 7;
		Cmd.m_TextColor = ColorRGBA(0, 0, 0, 0);
		Cmd.m_TextOutlineColor = ColorRGBA(1, 0, 1, 0.85f);
		return Cmd;
	}
}

TEST_F(CGraphicsCommandBatchTest, OutlineInstancesPreserveEveryProjectionAndBlendOrder)
{
	auto Cmd = MakeOutline();
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Cmd));
	m_Buffer.AddRenderCalls(1);
	const auto *pBatch = static_cast<const CCommandBuffer::SCommand_RenderText *>(m_Buffer.Head());
	EXPECT_EQ(pBatch->m_pOutlines, nullptr);
	for(unsigned i = 1; i < Cmd.MAX_OUTLINES; ++i)
	{
		Cmd.m_State.m_ScreenTL = vec2(i, 2 * i);
		Cmd.m_State.m_ScreenBR = Cmd.m_State.m_ScreenTL + vec2(40, 20);
		Cmd.m_TextOutlineColor = ColorRGBA(0.125f, 1, 0, 0.85f / (i + 1));
		ASSERT_TRUE(m_Buffer.TryMergeTextOutline(Cmd));
	}
	EXPECT_FALSE(m_Buffer.TryMergeTextOutline(Cmd));
	EXPECT_EQ(m_Buffer.m_RenderCallCount, 1u);
	ASSERT_EQ(pBatch->m_OutlineCount, Cmd.MAX_OUTLINES);
	for(unsigned i = 0; i < pBatch->m_OutlineCount; ++i)
	{
		const auto &Layer = pBatch->m_pOutlines[i];
		EXPECT_EQ(Layer.m_Transform, vec4(0.05f, 0.1f, -(40.f + i * 2) / 40, -(20.f + i * 4) / 20));
		EXPECT_EQ(Layer.m_Color.r, i == 0 ? 1.0f : 0.125f);
		EXPECT_EQ(Layer.m_Color.a, 0.85f / (i + 1));
	}
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Cmd));
	EXPECT_NE(pBatch->m_pNext, nullptr);
}

TEST_F(CGraphicsCommandBatchTest, BodyOutlineIsAnOrderBarrierEvenWithTransparentFill)
{
	auto Cmd = MakeOutline();
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Cmd));
	ASSERT_TRUE(m_Buffer.TryMergeTextOutline(Cmd));
	auto *pBatch = static_cast<CCommandBuffer::SCommand_RenderText *>(m_Buffer.Head());
	EXPECT_EQ(pBatch->RenderCalls(), 1u);
	ASSERT_FALSE(pBatch->CanSkipBody());
	pBatch->m_BodyAfterOutlines = true;
	EXPECT_EQ(pBatch->RenderCalls(), 2u);
	EXPECT_FALSE(m_Buffer.TryMergeTextOutline(Cmd));
	EXPECT_EQ(pBatch->m_OutlineCount, 2u);
}

TEST_F(CGraphicsCommandBatchTest, UnblendedOutlinesMustWriteTransparentPixels)
{
	auto Cmd = MakeOutline();
	Cmd.m_State.m_BlendMode = EBlendMode::NONE;
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Cmd));
	EXPECT_FALSE(m_Buffer.TryMergeTextOutline(Cmd));
}

TEST_F(CGraphicsCommandBatchTest, OutlineNeverCrossesBodyAtlasClipOrPassBoundary)
{
	const auto First = MakeOutline();
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(First));
	const auto RejectChange = [&](auto Change) {
		auto Next = First;
		Change(Next);
		EXPECT_FALSE(m_Buffer.TryMergeTextOutline(Next));
	};
	RejectChange([](auto &Cmd) { Cmd.m_TextColor.a = 0.001f; });
	RejectChange([](auto &Cmd) { Cmd.m_TextureSize *= 2; });
	RejectChange([](auto &Cmd) { Cmd.m_BufferContainerIndex++; });
	RejectChange([](auto &Cmd) { Cmd.m_DrawNum += 6; });
	RejectChange([](auto &Cmd) { Cmd.m_TextTextureIndex++; });
	RejectChange([](auto &Cmd) { Cmd.m_TextOutlineTextureIndex++; });
	RejectChange([](auto &Cmd) { Cmd.m_State.m_BlendMode = EBlendMode::ADDITIVE; });
	RejectChange([](auto &Cmd) { Cmd.m_State.m_ClipEnable = true; });
	RejectChange([](auto &Cmd) { Cmd.m_State.m_ClipW++; });
	m_Buffer.BeginBackdropCommands();
	EXPECT_FALSE(m_Buffer.TryMergeTextOutline(First));
	m_Buffer.EndBackdropCommands();
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(CCommandBuffer::SCommand(CCommandBuffer::CMD_TEXT_TEXTURE_UPDATE)));
	EXPECT_FALSE(m_Buffer.TryMergeTextOutline(First));
	m_Buffer.Reset();
	EXPECT_FALSE(m_Buffer.TryMergeTextOutline(First));
	auto Body = First;
	Body.m_TextColor.a = 1.0f;
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(Body));
	EXPECT_FALSE(m_Buffer.TryMergeTextOutline(First));
}

TEST(GraphicsOutline, TransparentBodyOnlySkipsWhenBlendingKeepsTheDestination)
{
	auto Draw = MakeOutline();
	EXPECT_FALSE(Draw.EmptyBody());
	Draw.m_TextOutlineColor.a = 0.f;
	EXPECT_TRUE(Draw.EmptyBody());
	Draw.m_State.m_BlendMode = EBlendMode::NONE;
	EXPECT_FALSE(Draw.EmptyBody());
	Draw.m_State.m_BlendMode = EBlendMode::ALPHA;
	Draw.m_TextColor.a = 0.001f;
	EXPECT_FALSE(Draw.EmptyBody());
	Draw.m_TextColor.a = 0.f;
	CCommandBuffer::SCommand_RenderText::SOutline aLayers[2]{};
	Draw.m_pOutlines = aLayers;
	Draw.m_OutlineCount = 2;
	EXPECT_FALSE(Draw.EmptyBody());
}

TEST(GraphicsOutline, GrowOnlyForActualLayersAndStopBeforeUnrelatedFrameData)
{
	using T = CCommandBuffer::SCommand_RenderText;
	constexpr unsigned Bytes = sizeof(T::SOutline);
	CCommandBuffer Buffer{4096, 4 * Bytes};
	auto Cmd = MakeOutline();
	ASSERT_TRUE(Buffer.AddCommandUnsafe(Cmd));
	ASSERT_TRUE(Buffer.TryMergeTextOutline(Cmd));
	EXPECT_EQ(Buffer.m_DataBuffer.DataUsed(), 2 * Bytes);
	Cmd.m_TextOutlineColor.a = .125f;
	ASSERT_TRUE(Buffer.TryMergeTextOutline(Cmd));
	EXPECT_EQ(Buffer.m_DataBuffer.DataUsed(), 3 * Bytes);
	ASSERT_NE(Buffer.AllocData(1), nullptr);
	EXPECT_FALSE(Buffer.TryMergeTextOutline(Cmd));
	const auto *pBatch = static_cast<const T *>(Buffer.Head());
	ASSERT_EQ(pBatch->m_OutlineCount, 3u);
	EXPECT_EQ(pBatch->m_pOutlines[2].m_Color.a, .125f);
}

TEST(GraphicsOutline, NoDataSpaceLeavesTheOriginalDrawIntact)
{
	CCommandBuffer Buffer{4096, 2 * sizeof(CCommandBuffer::SCommand_RenderText::SOutline) - 1};
	auto Cmd = MakeOutline();
	ASSERT_TRUE(Buffer.AddCommandUnsafe(Cmd));
	Cmd.m_TextOutlineColor.a = 0.2f;
	EXPECT_FALSE(Buffer.TryMergeTextOutline(Cmd));
	const auto *pFirst = static_cast<const CCommandBuffer::SCommand_RenderText *>(Buffer.Head());
	EXPECT_EQ(pFirst->m_pOutlines, nullptr);
	EXPECT_EQ(pFirst->m_OutlineCount, 0u);
	EXPECT_EQ(pFirst->m_TextOutlineColor.a, 0.85f);
	ASSERT_TRUE(Buffer.AddCommandUnsafe(Cmd));
	EXPECT_NE(pFirst->m_pNext, nullptr);
}

namespace
{
	using SSpriteBatch = CCommandBuffer::SCommand_RenderQuadContainerAsSpriteMultiple;

	SSpriteBatch MakeSpriteBatch(IGraphics::SRenderSpriteInfo *pInfo, unsigned Count = 1)
	{
		SSpriteBatch Cmd;
		Cmd.m_State.m_ScreenBR = {1920, 1080};
		Cmd.m_State.m_Texture = 11;
		Cmd.m_State.m_WrapMode = EWrapMode::CLAMP;
		Cmd.m_State.m_BlendMode = EBlendMode::ALPHA;
		Cmd.m_BufferContainerIndex = 5;
		Cmd.m_DrawNum = 6;
		Cmd.m_DrawCount = Count;
		Cmd.m_pOffset = nullptr;
		Cmd.m_pRenderInfo = pInfo;
		Cmd.m_Center = {7.25f, 13.5f};
		Cmd.m_VertexColor = ColorRGBA(18.f / 255.f, 90.f / 255.f, 1.f, 143.f / 255.f);
		return Cmd;
	}
}

TEST_F(CGraphicsCommandBatchTest, MixedSpriteRunsPreserveTransformsColorsAndOrder)
{
	std::array<IGraphics::SRenderSpriteInfo, 5> aInfo;
	for(unsigned i = 0; i < aInfo.size(); ++i)
		aInfo[i] = {vec2(37.f + i, 125.f - i), 3.f + i, 0.125f * i};
	const auto First = MakeSpriteBatch(aInfo.data(), 2);
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(First));
	m_Buffer.AddRenderCalls(1);
	const auto *pBatch = static_cast<const SSpriteBatch *>(m_Buffer.Head());
	auto Next = MakeSpriteBatch(nullptr, 2);
	EXPECT_FALSE(m_Buffer.TryMergeColoredSprites(Next, &aInfo[2]));
	EXPECT_EQ(m_Buffer.m_DataBuffer.DataUsed(), 0u);
	EXPECT_EQ(pBatch->m_pRenderInfo, aInfo.data());
	ASSERT_EQ(pBatch->m_pColoredSprites, nullptr);

	Next.m_VertexColor.a = 142.f / 255.f;
	ASSERT_TRUE(m_Buffer.TryMergeColoredSprites(Next, &aInfo[2]));
	auto Last = MakeSpriteBatch(nullptr);
	Last.m_VertexColor = ColorRGBA(1.f, 0.25f, 0.f, 0.f);
	ASSERT_TRUE(m_Buffer.TryMergeColoredSprites(Last, &aInfo[4]));
	ASSERT_NE(pBatch->m_pColoredSprites, nullptr);
	ASSERT_EQ(pBatch->m_DrawCount, aInfo.size());
	ASSERT_EQ(pBatch->m_pRenderInfo, nullptr);
	EXPECT_EQ(pBatch->m_Center, First.m_Center);
	EXPECT_EQ(m_Buffer.m_DataBuffer.DataUsed(), aInfo.size() * sizeof(SSpriteBatch::SColoredSprite));
	EXPECT_EQ(m_Buffer.m_CommandCount, 1u);
	EXPECT_EQ(m_Buffer.m_RenderCallCount, 1u);
	for(unsigned i = 0; i < aInfo.size(); ++i)
	{
		const auto &Instance = pBatch->m_pColoredSprites[i];
		EXPECT_EQ(Instance.m_Sprite.m_Pos, aInfo[i].m_Pos);
		EXPECT_EQ(Instance.m_Sprite.m_Scale, aInfo[i].m_Scale);
		EXPECT_EQ(Instance.m_Sprite.m_Rotation, aInfo[i].m_Rotation);
		EXPECT_EQ(Instance.m_Color, i < 2 ? First.m_VertexColor : (i < 4 ? Next.m_VertexColor : Last.m_VertexColor));
	}
}

TEST_F(CGraphicsCommandBatchTest, MixedSpritesRespectMeshStateAndPassBoundaries)
{
	IGraphics::SRenderSpriteInfo Sprite{{1.f, 2.f}, 8.f, 0.f};
	auto First = MakeSpriteBatch(&Sprite);
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(First));
	auto Next = MakeSpriteBatch(nullptr);
	Next.m_VertexColor.r = 0.f;
	const auto Reject = [&](auto Change) {
		auto Other = Next;
		Change(Other);
		EXPECT_FALSE(m_Buffer.TryMergeColoredSprites(Other, &Sprite));
	};
	Reject([](auto &Cmd) { Cmd.m_DrawNum += 6; });
	Reject([](auto &Cmd) { Cmd.m_DrawCount = 0; });
	Reject([](auto &Cmd) { Cmd.m_DrawCount = SSpriteBatch::MAX_COLORED_SPRITES; });
	Reject([](auto &Cmd) { Cmd.m_pOffset = &Cmd; });
	Reject([](auto &Cmd) { Cmd.m_Center.y += 1.f; });
	Reject([](auto &Cmd) { ++Cmd.m_BufferContainerIndex; });
	Reject([](auto &Cmd) { ++Cmd.m_State.m_Texture; });
	Reject([](auto &Cmd) { Cmd.m_State.m_ScreenTL.x += 1.f; });
	Reject([](auto &Cmd) { Cmd.m_State.m_ScreenBR.y -= 1.f; });
	Reject([](auto &Cmd) { Cmd.m_State.m_BlendMode = EBlendMode::ADDITIVE; });
	Reject([](auto &Cmd) { Cmd.m_State.m_WrapMode = EWrapMode::REPEAT; });
	Reject([](auto &Cmd) { Cmd.m_State.m_ClipEnable = true; });
	Reject([](auto &Cmd) { ++Cmd.m_State.m_ClipW; });
	EXPECT_FALSE(m_Buffer.TryMergeColoredSprites(Next, nullptr));
	m_Buffer.BeginBackdropCommands();
	EXPECT_FALSE(m_Buffer.TryMergeColoredSprites(Next, &Sprite));
	m_Buffer.EndBackdropCommands();
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(CCommandBuffer::SCommand(CCommandBuffer::CMD_RENDER_TARGET_END)));
	EXPECT_FALSE(m_Buffer.TryMergeColoredSprites(Next, &Sprite));
	EXPECT_EQ(m_Buffer.m_DataBuffer.DataUsed(), 0u);
	m_Buffer.Reset();
	EXPECT_FALSE(m_Buffer.TryMergeColoredSprites(Next, &Sprite));
}

TEST_F(CGraphicsCommandBatchTest, MixedSpritesStopAtOneUniformSlice)
{
	IGraphics::SRenderSpriteInfo Sprite{{10.f, 1.f}, 6.f, 0.25f};
	auto First = MakeSpriteBatch(&Sprite);
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(First));
	auto Next = MakeSpriteBatch(nullptr);
	Next.m_VertexColor.b = 0.f;
	for(unsigned i = 1; i < SSpriteBatch::MAX_COLORED_SPRITES; ++i)
	{
		Sprite.m_Pos.x += 1.f;
		ASSERT_TRUE(m_Buffer.TryMergeColoredSprites(Next, &Sprite));
	}
	EXPECT_FALSE(m_Buffer.TryMergeColoredSprites(Next, &Sprite));
	const auto *pBatch = static_cast<const SSpriteBatch *>(m_Buffer.Head());
	EXPECT_EQ(pBatch->m_DrawCount, SSpriteBatch::MAX_COLORED_SPRITES);
	EXPECT_EQ(pBatch->m_pColoredSprites[pBatch->m_DrawCount - 1].m_Sprite.m_Pos, Sprite.m_Pos);
	EXPECT_EQ(m_Buffer.m_DataBuffer.DataUsed(), 8192u);
	ASSERT_TRUE(m_Buffer.AddCommandUnsafe(First));
	ASSERT_NE(pBatch->m_pNext, nullptr);
}

TEST(GraphicsMixedSprites, FailedPromotionOrAppendLeavesEveryExistingInstanceIntact)
{
	IGraphics::SRenderSpriteInfo Sprite{{12.f, 1.f}, 7.f, -0.56f};
	const auto First = MakeSpriteBatch(&Sprite);
	auto Next = MakeSpriteBatch(nullptr);
	Next.m_VertexColor.g = 0.f;
	CCommandBuffer Small(1024, 63);
	ASSERT_TRUE(Small.AddCommandUnsafe(First));
	EXPECT_FALSE(Small.TryMergeColoredSprites(Next, &Sprite));
	const auto *pFirst = static_cast<const SSpriteBatch *>(Small.Head());
	EXPECT_EQ(pFirst->m_pRenderInfo, &Sprite);
	EXPECT_EQ(pFirst->m_DrawCount, 1u);
	EXPECT_EQ(pFirst->m_pColoredSprites, nullptr);
	EXPECT_EQ(Small.m_DataBuffer.DataUsed(), 0u);
	for(const unsigned Capacity : {64u, 512u})
	{
		CCommandBuffer Buffer(1024, Capacity);
		ASSERT_TRUE(Buffer.AddCommandUnsafe(First));
		ASSERT_TRUE(Buffer.TryMergeColoredSprites(Next, &Sprite));
		EXPECT_EQ(Buffer.m_DataBuffer.DataUsed(), 64u);
		if(Capacity > 64)
			ASSERT_NE(Buffer.AllocData(4), nullptr);
		const unsigned Used = Buffer.m_DataBuffer.DataUsed();
		EXPECT_FALSE(Buffer.TryMergeColoredSprites(Next, &Sprite));
		const auto *pBatch = static_cast<const SSpriteBatch *>(Buffer.Head());
		EXPECT_EQ(pBatch->m_DrawCount, 2u);
		EXPECT_EQ(pBatch->m_pColoredSprites[0].m_Color, First.m_VertexColor);
		EXPECT_EQ(pBatch->m_pColoredSprites[1].m_Color, Next.m_VertexColor);
		EXPECT_EQ(Buffer.m_DataBuffer.DataUsed(), Used);
		ASSERT_TRUE(Buffer.AddCommandUnsafe(First));
		EXPECT_NE(pBatch->m_pNext, nullptr);
	}
}

TEST(GraphicsFrameCommands, AdjacentClearBecomesAttachmentLoadWithoutMovingLaterClears)
{
	CCommandBuffer Commands(4096, 128);
	CCommandBuffer::SCommand_RenderTarget_Begin Begin;
	Begin.m_TargetId = 1;
	Begin.m_ClearColor = {};
	CCommandBuffer::SCommand_Clear Clear;
	Clear.m_Color = {0.1f, 0.25f, 0.5f, 0.0f};
	ASSERT_TRUE(Commands.AddCommandUnsafe(Begin));
	ASSERT_TRUE(Commands.AddCommandUnsafe(Clear));
	const auto *pBegin = static_cast<const CCommandBuffer::SCommand_RenderTarget_Begin *>(Commands.Head());
	ASSERT_NE(pBegin, nullptr);
	EXPECT_EQ(pBegin->m_pNext, nullptr);
	EXPECT_EQ(pBegin->m_ClearColor.r, 0.1f);
	EXPECT_EQ(pBegin->m_ClearColor.g, 0.25f);
	EXPECT_EQ(pBegin->m_ClearColor.b, 0.5f);

	ASSERT_TRUE(Commands.AddCommandUnsafe(CCommandBuffer::SCommand_RenderTarget_Draw{}));
	Clear.m_Color = {};
	ASSERT_TRUE(Commands.AddCommandUnsafe(Clear));
	ASSERT_NE(pBegin->m_pNext, nullptr);
	ASSERT_NE(pBegin->m_pNext->m_pNext, nullptr);
	EXPECT_EQ(pBegin->m_pNext->m_pNext->m_Cmd, CCommandBuffer::CMD_CLEAR);
	EXPECT_EQ(pBegin->m_ClearColor.r, 0.1f);
	Commands.Reset();
	ASSERT_TRUE(Commands.AddCommandUnsafe(Begin));
	Clear.m_ForceClear = true;
	ASSERT_TRUE(Commands.AddCommandUnsafe(Clear));
	ASSERT_NE(Commands.Head()->m_pNext, nullptr);
	EXPECT_EQ(Commands.Head()->m_pNext->m_Cmd, CCommandBuffer::CMD_CLEAR);
}

TEST(GraphicsFrameCommands, ControlsAndCompletedReadbacksDoNotAcquireAnotherGpuFrame)
{
	using TCmd = CCommandBuffer;
	EXPECT_FALSE(TCmd::RequiresFrame(TCmd::SCommand_Signal{}));
	EXPECT_FALSE(TCmd::RequiresFrame(TCmd::SCommand_VSync{}));
	EXPECT_FALSE(TCmd::RequiresFrame(TCmd::SCommand_MultiSampling{}));
	EXPECT_FALSE(TCmd::RequiresFrame(TCmd::SCommand_RenderTarget_ReadbackFlush{}));
	TCmd::SCommand_Update_Viewport Viewport;
	EXPECT_TRUE(TCmd::RequiresFrame(Viewport));
	Viewport.m_ByResize = true;
	EXPECT_FALSE(TCmd::RequiresFrame(Viewport));

	bool Swapped = false;
	TCmd::SCommand_TrySwapAndScreenshot Screenshot;
	TCmd::SCommand_TrySwapAndReadPixel Pixel;
	Screenshot.m_pSwapped = Pixel.m_pSwapped = &Swapped;
	EXPECT_TRUE(TCmd::RequiresFrame(Screenshot));
	EXPECT_TRUE(TCmd::RequiresFrame(Pixel));
	Swapped = true;
	EXPECT_FALSE(TCmd::RequiresFrame(Screenshot));
	EXPECT_FALSE(TCmd::RequiresFrame(Pixel));
	EXPECT_TRUE(TCmd::RequiresFrame(TCmd::SCommand_Clear{}));
	EXPECT_TRUE(TCmd::RequiresFrame(TCmd::SCommand_Swap{}));
}

TEST(GraphicsFrameCommands, RecyclingWorldBufferClearsContinuationAndPresentationState)
{
	CCommandBuffer Commands(256, 128);
	Commands.m_ContinuesOnOverlay = true;
	Commands.m_FramePresented = true;
	Commands.Reset();
	EXPECT_FALSE(Commands.m_ContinuesOnOverlay);
	EXPECT_FALSE(Commands.m_FramePresented);
}
