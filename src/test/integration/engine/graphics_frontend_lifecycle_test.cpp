#include <engine/client/deferred_target_readback.h>
#include <engine/client/screenshot_save.h>
#include <engine/client/text_geometry.h>
#include <engine/gfx/material.h>

#include <generated/data_types.h>

#include <game/client/backdrop_graph.h>

#include <test/support/graphics_frontend.h>
#include <test/support/threaded_graphics_backend.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <string>

using graphics_frontend_test::CGraphicsFrontendTest;
using graphics_frontend_test::gs_pFrameProbe;
using graphics_frontend_test::MakePixel;
using graphics_frontend_test::SFrameProbe;

namespace
{
	class CFrameProbeBackend final : public CTestGraphicsBackend
	{
	public:
		CFrameProbeBackend(SFrameProbe &Probe, TTranslateFunc &&Translate) :
			CTestGraphicsBackend(std::move(Translate)), m_Probe(Probe) {}

		int Init(const char *, int *, int *pWidth, int *pHeight, int *pRefreshRate, int *, int, int *pDesktopWidth, int *pDesktopHeight, int *pCurrentWidth, int *pCurrentHeight, IStorage *) override
		{
			m_Probe.m_pWrites = &m_RenderTargetWrites;
			*pWidth = *pDesktopWidth = *pCurrentWidth = 800;
			*pHeight = *pDesktopHeight = *pCurrentHeight = 600;
			*pRefreshRate = 60;
			if(m_Probe.m_FailFrameAllocation)
			{
				// 第一块缓冲对象及其两段存储分配完成，下一块缓冲的分配失败。
				m_Probe.m_AllocationFailure.emplace(3);
			}
			return 0;
		}

		int Shutdown() override
		{
			WaitForIdle();
			m_Probe.m_pWrites = nullptr;
			++m_Probe.m_Shutdowns;
			return 0;
		}

		EBackendType GetBackendType() const override { return BACKEND_TYPE_OPENGL; }
		bool HasRenderTargets() override { return true; }
		bool HasRenderTargetGaussianBlur() override { return true; }
		unsigned SpriteTextureSlots() const override { return m_Probe.m_SpriteTextureSlots; }
		unsigned MaterialGridVectors() const override { return m_Probe.m_MaterialGridVectors; }
		unsigned MaterialTextureSlots() const override { return m_Probe.m_MaterialTextureSlots; }
		bool HasMaskTextures() const override { return m_Probe.m_MaskTextures; }
		bool ReadbackCompletionSignal() const override { return m_Probe.m_ReadbackSignal; }
		bool HasSolidStream() const override { return m_Probe.m_SolidStream; }
		bool HasTextBuffering() override { return m_Probe.m_TextBuffering; }
		bool HasTextStream() const override { return m_Probe.m_TextStream; }
		unsigned TextGridVectors() const override { return m_Probe.m_TextGridVectors; }
		bool HasTextOutlines() const override { return m_Probe.m_TextOutlines; }
		bool HasQuadContainerBuffering() override { return m_Probe.m_QuadContainers; }
		bool Uses2DTextureArrays() override { return m_Probe.m_ArrayTextures; }
		bool HasRenderTargetDepth() override { return m_Probe.m_HasRenderTargetDepth; }
		bool HasRender3D() override { return m_Probe.m_HasRender3D; }
		int WindowActive() override { return 1; }

		bool SupportsSplitFrame() const override
		{
			if(m_Probe.m_FailFrameEndAllocation)
				m_Probe.m_AllocationFailure.emplace();
			return m_Probe.m_SplitFrame;
		}

		bool IsIdle() const override { return m_Probe.m_pSubmitted == nullptr; }

		bool TryQueueFrameEnd(CCommandBuffer *pWorld, CCommandBuffer *pEnd) override
		{
			// 模拟提交时前半帧恰好完成，改由普通 RunBuffer 消费剩余命令。
			EXPECT_EQ(pWorld, m_Probe.m_pSubmitted);
			EXPECT_NE(pWorld, pEnd);
			++m_Probe.m_FrameEndAttempts;
			return false;
		}

		void RunBuffer(CCommandBuffer *pBuffer) override
		{
			// 像线程后端一样保留对前端缓冲的借用，直到下次等待或提交。
			WaitForIdle();
			m_Probe.m_pSubmitted = pBuffer;
			++m_Probe.m_Submissions;
		}

		void WaitForIdle() override
		{
			auto *pBuffer = std::exchange(m_Probe.m_pSubmitted, nullptr);
			if(pBuffer == nullptr)
				return;
			for(const auto *pCommand = pBuffer->Head(); pCommand != nullptr; pCommand = pCommand->m_pNext)
			{
				if(pCommand->m_Cmd == CCommandBuffer::CMD_TRY_SWAP_AND_SCREENSHOT)
				{
					const auto *pScreenshot = static_cast<const CCommandBuffer::SCommand_TrySwapAndScreenshot *>(pCommand);
					*pScreenshot->m_pImage = MakePixel();
					*pScreenshot->m_pSwapped = true;
				}
				else if(pCommand->m_Cmd == CCommandBuffer::CMD_MULTISAMPLING)
				{
					const auto *pSampling = static_cast<const CCommandBuffer::SCommand_MultiSampling *>(pCommand);
					*pSampling->m_pRetMultiSamplingCount = pSampling->m_RequestedMultiSamplingCount;
					*pSampling->m_pRetOk = true;
				}
				else if(pCommand->m_Cmd == CCommandBuffer::CMD_RENDER_TARGET_CREATE)
				{
					++m_Probe.m_RenderTargetCreates;
				}
			}
		}

	private:
		SFrameProbe &m_Probe;
	};

}

IGraphicsBackend *CreateGraphicsBackend(TTranslateFunc &&Translate)
{
	dbg_assert(gs_pFrameProbe != nullptr, "Graphics frontend test has no active backend probe");
	return new CFrameProbeBackend(*gs_pFrameProbe, std::move(Translate));
}

TEST_F(CGraphicsFrontendTest, ShutsDownAfterFrameBufferAllocationFailure)
{
	m_Probe.m_FailFrameAllocation = true;
	const int Result = m_pGraphics->Init();
	ASSERT_TRUE(m_Probe.m_AllocationFailure.has_value());
	const bool FaultTriggered = m_Probe.m_AllocationFailure->Triggered();
	m_Probe.m_AllocationFailure.reset();

	EXPECT_TRUE(FaultTriggered);
	EXPECT_NE(Result, 0);
	EXPECT_FALSE(m_pGraphics->IsBackendInitialized());
	EXPECT_EQ(m_Probe.m_Shutdowns, 1);

	m_Probe.m_FailFrameAllocation = false;
	EXPECT_EQ(m_pGraphics->Init(), 0);
}

TEST_F(CGraphicsFrontendTest, SplitFrameKeepsWorldAndHudSeparateAndPresentsOnlyOnce)
{
	m_Probe.m_SplitFrame = true;
	g_Config.m_GfxAsyncRenderOld = 1;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->Swap();
	m_pGraphics->WaitForIdle();
	m_pGraphics->SubmitWorldCommands();
	EXPECT_EQ(m_Probe.m_pSubmitted, nullptr);

	const auto InitialSwaps = m_pGraphics->BackdropSwapCount();
	const IGraphics::CQuadItem World(80, 90, 17, 12), Hud(20, 40, 30, 10);
	for(uint64_t Frame = 1; Frame <= 3; ++Frame)
	{
		m_pGraphics->QuadsBegin();
		m_pGraphics->QuadsDrawTL(&World, 1);
		m_pGraphics->SubmitWorldCommands();
		EXPECT_EQ(m_Probe.m_pSubmitted, nullptr);
		m_pGraphics->QuadsEnd();
		g_Config.m_GfxAsyncRenderOld = 0;
		m_pGraphics->SubmitWorldCommands();
		EXPECT_EQ(m_Probe.m_pSubmitted, nullptr);
		g_Config.m_GfxAsyncRenderOld = 1;
		m_pGraphics->SubmitWorldCommands();
		const auto *pWorld = m_Probe.m_pSubmitted;
		ASSERT_NE(pWorld, nullptr);
		EXPECT_TRUE(pWorld->m_ContinuesOnOverlay);
		EXPECT_EQ(m_pGraphics->BackdropSwapCount(), InitialSwaps + Frame - 1);
		m_pGraphics->QuadsBegin();
		m_pGraphics->QuadsDrawTL(&Hud, 1);
		m_pGraphics->QuadsEnd();
		m_pGraphics->SubmitWorldCommands();
		ASSERT_EQ(m_Probe.m_pSubmitted, pWorld);
		ASSERT_NE(pWorld->Head(), nullptr);
		ASSERT_EQ(pWorld->Head()->m_Cmd, CCommandBuffer::CMD_RENDER);
		EXPECT_EQ(pWorld->Head()->m_pNext, nullptr);
		EXPECT_EQ(static_cast<const CCommandBuffer::SCommand_Render *>(pWorld->Head())->m_pVertices[0].m_Pos, vec2(80, 90));
		EXPECT_EQ(m_pGraphics->BackdropSwapCount(), InitialSwaps + Frame - 1);
		m_pGraphics->Swap(Frame);
		EXPECT_EQ(m_pGraphics->BackdropSwapCount(), InitialSwaps + Frame);
		ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
		ASSERT_NE(m_Probe.m_pSubmitted, pWorld);
		EXPECT_FALSE(m_Probe.m_pSubmitted->m_ContinuesOnOverlay);
		const auto *pFirst = m_Probe.m_pSubmitted->Head();
		ASSERT_NE(pFirst, nullptr);
		ASSERT_EQ(pFirst->m_Cmd, CCommandBuffer::CMD_RENDER);
		EXPECT_EQ(static_cast<const CCommandBuffer::SCommand_Render *>(pFirst)->m_pVertices[0].m_Pos, vec2(20, 40));
		const auto *pLast = pFirst->m_pNext;
		ASSERT_NE(pLast, nullptr);
		ASSERT_EQ(pLast->m_Cmd, CCommandBuffer::CMD_SWAP);
		EXPECT_EQ(static_cast<const CCommandBuffer::SCommand_Swap *>(pLast)->m_ClientFrame, Frame);
		EXPECT_EQ(pLast->m_pNext, nullptr);
		EXPECT_EQ(m_Probe.m_FrameEndAttempts, Frame);
		m_pGraphics->WaitForIdle();
	}
}

TEST_F(CGraphicsFrontendTest, OnlyUnpacedAsyncFramesAskForGpuQueueBackpressure)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	for(int Async : {0, 1})
	{
		for(int VSync : {0, 1})
		{
			g_Config.m_GfxAsyncRenderOld = Async;
			g_Config.m_GfxVsync = VSync;
			m_pGraphics->Swap();
			const auto vCommands = Submitted<CCommandBuffer::SCommand_Swap>();
			ASSERT_EQ(vCommands.size(), 1u);
			EXPECT_EQ(vCommands.front()->m_LimitGpuQueue, Async && !VSync);
			m_pGraphics->WaitForIdle();
		}
	}
}

TEST_F(CGraphicsFrontendTest, SplitFrameWindowScreenshotWaitsForDrawingAndPresentsOnce)
{
	m_Probe.m_SplitFrame = true;
	g_Config.m_GfxAsyncRenderOld = 1;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->Swap();
	m_pGraphics->WaitForIdle();
	const IGraphics::CQuadItem Item(10, 20, 16, 18);
	m_pGraphics->QuadsBegin();
	m_pGraphics->QuadsDrawTL(&Item, 1);
	m_pGraphics->QuadsEnd();
	m_pGraphics->SubmitWorldCommands();
	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
	m_pGraphics->QuadsBegin();
	m_pGraphics->QuadsDrawTL(&Item, 1);
	m_pGraphics->QuadsEnd();
	int Captures = 0;
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	Graphics.TakeScreenshot("split", [&](CImageInfo &&Image, const char *pPath) {
		EXPECT_NE(Image.m_pData, nullptr);
		++Captures;
	});
	const unsigned Before = m_Probe.m_Submissions;
	m_pGraphics->Swap(12);
	EXPECT_EQ(Captures, 1);
	EXPECT_EQ(m_Probe.m_FrameEndAttempts, 0u);
	// 同步截图已交换窗口，后面不再补一次空提交。
	EXPECT_EQ(m_Probe.m_Submissions, Before + 1);
	EXPECT_EQ(m_Probe.m_pSubmitted, nullptr);
}

TEST_F(CGraphicsFrontendTest, ScreenshotPreviewCommandsStillSubmitWithoutASecondSwap)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	Graphics.TakeScreenshot("queued", [&](CImageInfo &&Image, const char *) {
		ASSERT_NE(Image.m_pData, nullptr);
		Graphics.Clear(0.25f, 0.5f, 0.75f);
	});
	const unsigned Before = m_Probe.m_Submissions;
	m_pGraphics->Swap();
	EXPECT_EQ(m_Probe.m_Submissions, Before + 2);
	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
	const auto *pCmd = m_Probe.m_pSubmitted->Head();
	ASSERT_NE(pCmd, nullptr);
	EXPECT_EQ(pCmd->m_Cmd, CCommandBuffer::CMD_CLEAR);
	EXPECT_EQ(pCmd->m_pNext, nullptr);
}

TEST_F(CGraphicsFrontendTest, ScreenshotSuppliesBothPixelConsumersBeforePreview)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	ColorRGBA Editor(0, 0, 0, 0), Pointer;
	const auto Ticket = Graphics.RequestPixelSample({0, 0});
	ASSERT_NE(Ticket, 0u);
	Graphics.ReadPixel({0, 0}, &Editor);
	EXPECT_FALSE(Graphics.ReadPixelSample(Ticket, Pointer));
	bool Captured = false;
	Graphics.TakeScreenshot("pixel", [&](CImageInfo &&Image, const char *pPath) {
		Captured = true;
		ASSERT_TRUE(Graphics.ReadPixelSample(Ticket, Pointer));
		EXPECT_EQ(Editor, Pointer);
		EXPECT_FLOAT_EQ(Pointer.r, 20 / 255.f);
		EXPECT_FLOAT_EQ(Pointer.g, 40 / 255.f);
		EXPECT_FLOAT_EQ(Pointer.b, 60 / 255.f);
		EXPECT_FLOAT_EQ(Pointer.a, 1.f);
	});
	m_pGraphics->Swap();
	EXPECT_TRUE(Captured);
}

TEST_F(CGraphicsFrontendTest, OptionalFrameEndAllocationFailurePreservesNormalSwap)
{
	m_Probe.m_SplitFrame = true;
	m_Probe.m_FailFrameEndAllocation = true;
	g_Config.m_GfxAsyncRenderOld = 1;
	const int Result = m_pGraphics->Init();
	ASSERT_TRUE(m_Probe.m_AllocationFailure);
	const bool Triggered = m_Probe.m_AllocationFailure->Triggered();
	m_Probe.m_AllocationFailure.reset();
	ASSERT_TRUE(Triggered);
	ASSERT_EQ(Result, 0);
	m_pGraphics->Swap();
	m_pGraphics->WaitForIdle();
	const IGraphics::CQuadItem Item(20, 30, 10, 10);
	m_pGraphics->QuadsBegin();
	m_pGraphics->QuadsDrawTL(&Item, 1);
	m_pGraphics->QuadsEnd();
	m_pGraphics->SubmitWorldCommands();
	EXPECT_EQ(m_Probe.m_pSubmitted, nullptr);
	m_pGraphics->Swap();
	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
	const auto *pFirst = m_Probe.m_pSubmitted->Head();
	ASSERT_NE(pFirst, nullptr);
	EXPECT_EQ(pFirst->m_Cmd, CCommandBuffer::CMD_RENDER);
	ASSERT_NE(pFirst->m_pNext, nullptr);
	EXPECT_EQ(pFirst->m_pNext->m_Cmd, CCommandBuffer::CMD_SWAP);
	EXPECT_EQ(m_Probe.m_FrameEndAttempts, 0u);
}

TEST_F(CGraphicsFrontendTest, ReinitializationPreservesFirstSubmittedFrame)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->Swap();
	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);

	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->Swap();
	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);

	// 首帧交换命令在后端尚未结束借用时仍可执行。
	bool HasSwap = false;
	for(const auto *pCommand = m_Probe.m_pSubmitted->Head(); pCommand != nullptr; pCommand = pCommand->m_pNext)
		HasSwap |= pCommand->m_Cmd == CCommandBuffer::CMD_SWAP;
	EXPECT_TRUE(HasSwap);
}

TEST_F(CGraphicsFrontendTest, TargetDrawBatchesKeepDitherClipAndDrawOrder)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	auto A = Graphics.CreateRenderTarget(100, 80);
	ASSERT_TRUE(A.IsValid());
	Graphics.MapScreen(0, 0, 100, 80);
	IGraphics::SRenderTargetDrawParams Panel;
	Panel.m_W = Panel.m_H = 10;
	Graphics.DrawRenderTarget(A, Panel);
	Panel.m_X = 18;
	Graphics.DrawRenderTarget(A, Panel);
	Panel.m_DitherBand = true;
	Graphics.DrawRenderTarget(A, Panel);
	Graphics.ClipEnable(1, 1, 8, 8);
	Graphics.DrawRenderTarget(A, Panel);
	Graphics.ClipDisable();
	Graphics.DrawRenderTarget(A, Panel);
	m_pGraphics->Swap();
	const auto vDraws = Submitted<CCommandBuffer::SCommand_RenderTarget_Draw>();
	ASSERT_EQ(vDraws.size(), 4u);
	ASSERT_EQ(vDraws[0]->m_PrimCount, 2u);
	EXPECT_FLOAT_EQ(vDraws[0]->m_pVertices[0].m_Pos.x, 0.f);
	EXPECT_FLOAT_EQ(vDraws[0]->m_pVertices[4].m_Pos.x, 18.f);
	EXPECT_FALSE(vDraws[0]->m_DitherBand);
	EXPECT_TRUE(vDraws[1]->m_DitherBand);
	EXPECT_FALSE(vDraws[1]->m_State.m_ClipEnable);
	EXPECT_TRUE(vDraws[2]->m_State.m_ClipEnable);
	EXPECT_FALSE(vDraws[3]->m_State.m_ClipEnable);
	Graphics.DestroyRenderTarget(&A);
}

TEST_F(CGraphicsFrontendTest, PrivateBackdropClipsInCapturePixelsAndMeasuresOnlyTheTransformedHudPanel)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	auto Layer = Graphics.CreateRenderTarget(800, 600);
	ASSERT_TRUE(Layer.IsValid());
	Graphics.MapScreen(0, 0, 800, 600);
	SGraphicsHudCapture Hud;
	Hud.m_Measure = true;
	Hud.m_Scale = 0.5f;
	Hud.m_Offset = vec2(0.25f, 0.125f);
	Graphics.SetHudCapture(&Hud);

	CBackdropGraph Graph;
	const auto Params = CBackdropGraph::Parameters(0, 1, true);
	const bool Ready = Graph.Execute(Graphics, Layer, {400, 300}, {200, 150}, {200, 150}, Params, m_pGraphics.get(), [&] {
		EXPECT_EQ(Graphics.HudCapture(), &Hud);
	});
	EXPECT_TRUE(Ready);
	EXPECT_EQ(Graphics.HudCapture(), &Hud);
	EXPECT_FALSE(Hud.Visible());

	IGraphics::SRenderTargetDrawParams Panel;
	Panel.m_X = Panel.m_W = 200.f;
	Panel.m_Y = Panel.m_H = 150.f;
	const SBackdropRegion Region{0.375f, 0.625f, 0.5f, 0.75f};
	Panel.SetTextureCoordinates(Region.m_U0, Region.m_V1, Region.m_U1, Region.m_V0);
	m_pGraphics->UseBackdropRegion(Region);
	Graphics.DrawRenderTarget(Graph.Output(Graphics), Panel);
	Graphics.SetHudCapture(nullptr);
	EXPECT_EQ(Hud.m_Min, vec2(0.25f, 0.25f));
	EXPECT_EQ(Hud.m_Max, vec2(0.5f, 0.5f));

	m_pGraphics->Swap();
	const auto vDraws = Submitted<CCommandBuffer::SCommand_RenderTarget_Draw>();
	ASSERT_EQ(vDraws.size(), 2u);
	EXPECT_EQ(vDraws[0]->m_TargetId, Layer.Id());
	const auto &Copy = vDraws[0]->m_State;
	EXPECT_EQ(Copy.m_ScreenTL, vec2(0, 0));
	EXPECT_EQ(Copy.m_ScreenBR, vec2(400, 300));
	EXPECT_TRUE(Copy.m_ClipEnable);
	const auto Sampled = Region.Scissor(400, 300);
	EXPECT_LE(Copy.m_ClipX, Sampled.m_X0);
	EXPECT_LE(Copy.m_ClipY, Sampled.m_Y0);
	EXPECT_GE(Copy.m_ClipX + Copy.m_ClipW, Sampled.m_X1);
	EXPECT_GE(Copy.m_ClipY + Copy.m_ClipH, Sampled.m_Y1);
	EXPECT_LT(Copy.m_ClipW, 400);
	EXPECT_LT(Copy.m_ClipH, 300);
	EXPECT_EQ(vDraws[1]->m_TargetId, Graph.Output(Graphics).Id());
	EXPECT_EQ(vDraws[1]->m_State.m_ScreenTL, vec2(-400, -150));
	EXPECT_EQ(vDraws[1]->m_State.m_ScreenBR, vec2(1200, 1050));
	EXPECT_FALSE(vDraws[1]->m_State.m_ClipEnable);
	Graph.Release(Graphics);
	Graphics.DestroyRenderTarget(&Layer);
}

TEST_F(CGraphicsFrontendTest, RejectedPrivateBackdropRestoresHudAndLeavesTheOuterPassActive)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	auto Layer = Graphics.CreateRenderTarget(800, 600);
	auto Outer = Graphics.CreateRenderTarget(400, 300);
	ASSERT_TRUE(Layer.IsValid());
	ASSERT_TRUE(Graphics.BeginRenderTarget(Outer, ColorRGBA(0, 0, 0, 0)));
	const auto Pass = m_pGraphics->BackdropTargetPass();
	SGraphicsHudCapture Hud;
	Hud.m_Measure = true;
	Graphics.SetHudCapture(&Hud);
	CBackdropGraph Graph;
	bool Flushed = false;
	const auto Params = CBackdropGraph::Parameters(0, 1, true);
	EXPECT_FALSE(Graph.Execute(Graphics, Layer, {400, 300}, {200, 150}, {200, 150}, Params, m_pGraphics.get(), [&] { Flushed = true; }));
	EXPECT_TRUE(Flushed);
	EXPECT_EQ(Graphics.HudCapture(), &Hud);
	Graphics.SetHudCapture(nullptr);
	EXPECT_FALSE(Hud.Visible());
	EXPECT_EQ(m_pGraphics->BackdropTargetPass(), Pass);
	Graphics.EndRenderTarget();
	Graph.Release(Graphics);
	Graphics.DestroyRenderTarget(&Outer);
	Graphics.DestroyRenderTarget(&Layer);
}

TEST_F(CGraphicsFrontendTest, NestedPassAndSamplingTheBoundAttachmentAreRejected)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	auto A = Graphics.CreateRenderTarget(100, 80);
	auto B = Graphics.CreateRenderTarget(100, 80);
	IGraphics::SRenderTargetDrawParams Panel;
	Panel.m_W = Panel.m_H = 10;
	EXPECT_EQ(m_pGraphics->BackdropTargetPass(), 0u);
	ASSERT_TRUE(Graphics.BeginRenderTarget(A, ColorRGBA(0, 0, 0, 0)));
	const uint64_t FirstPass = m_pGraphics->BackdropTargetPass();
	EXPECT_NE(FirstPass, 0u);
	EXPECT_FALSE(Graphics.BeginRenderTarget(B, ColorRGBA(0, 0, 0, 0)));
	EXPECT_EQ(m_pGraphics->BackdropTargetPass(), FirstPass);
	Graphics.ClipEnable(200, 150, 400, 300);
	Graphics.DrawRenderTarget(A, Panel);
	Graphics.DrawRenderTarget(B, Panel);
	Graphics.EndRenderTarget();
	Graphics.EndRenderTarget();
	EXPECT_EQ(m_pGraphics->BackdropTargetPass(), 0u);
	ASSERT_TRUE(Graphics.BeginRenderTarget(B, ColorRGBA(0, 0, 0, 0)));
	EXPECT_NE(m_pGraphics->BackdropTargetPass(), FirstPass);
	EXPECT_NE(m_pGraphics->BackdropTargetPass(), 0u);
	Graphics.DrawRenderTarget(A, Panel);
	Graphics.EndRenderTarget();
	m_pGraphics->Swap();
	EXPECT_EQ(Submitted<CCommandBuffer::SCommand_RenderTarget_Begin>().size(), 2u);
	EXPECT_EQ(Submitted<CCommandBuffer::SCommand_RenderTarget_End>().size(), 2u);
	const auto vDraws = Submitted<CCommandBuffer::SCommand_RenderTarget_Draw>();
	ASSERT_EQ(vDraws.size(), 2u);
	EXPECT_EQ(vDraws[0]->m_TargetId, B.Id());
	EXPECT_EQ(vDraws[1]->m_TargetId, A.Id());
	const auto vBegins = Submitted<CCommandBuffer::SCommand_RenderTarget_Begin>();
	ASSERT_EQ(vBegins.size(), 2u);
	const auto Clip = vBegins[0]->m_ClipSpace.Map(vDraws[0]->m_State, 100, 80);
	EXPECT_EQ(Clip.m_X, 25);
	EXPECT_EQ(Clip.m_Y, 20);
	EXPECT_EQ(Clip.m_W, 50);
	EXPECT_EQ(Clip.m_H, 40);
	EXPECT_FALSE(vDraws[1]->m_State.m_ClipEnable);
	Graphics.DestroyRenderTarget(&B);
	Graphics.DestroyRenderTarget(&A);
}

TEST_F(CGraphicsFrontendTest, RoundedPanelAllocationFailureStillDrawsAndNextFrameCanReuseTheMask)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	auto Target = Graphics.CreateRenderTarget(320, 240);
	ASSERT_TRUE(Target.IsValid());
	m_pGraphics->Swap();

	IGraphics::SRenderTargetDrawParams Panel;
	Panel.m_W = 100.0f;
	Panel.m_H = 50.0f;
	Panel.m_Rounding = 6.0f;
	Panel.m_Corners = IGraphics::CORNER_ALL;
	for(int Frame = 0; Frame < 3; ++Frame)
	{
		if(Frame == 1)
			Graphics.DrawRenderTarget(Target, Panel);
		else
		{
			bool Failed;
			size_t Attempts;
			{
				CPredictionAllocationFailure Failure;
				Graphics.DrawRenderTarget(Target, Panel);
				Failed = Failure.Triggered();
				Attempts = Failure.Attempts();
			}
			EXPECT_EQ(Failed, Frame == 0);
			EXPECT_EQ(Attempts, Frame == 0 ? 1u : 0u);
		}
		m_pGraphics->Swap();
		ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
		int Draws = 0;
		for(const auto *pCmd = m_Probe.m_pSubmitted->Head(); pCmd; pCmd = pCmd->m_pNext)
		{
			if(pCmd->m_Cmd != CCommandBuffer::CMD_RENDER_TARGET_DRAW)
				continue;
			const auto *pDraw = static_cast<const CCommandBuffer::SCommand_RenderTarget_Draw *>(pCmd);
			ASSERT_GT(pDraw->m_PrimCount, 1u);
			ASSERT_NE(pDraw->m_pVertices, nullptr);
			EXPECT_EQ(pDraw->m_pVertices[0].m_Pos, vec2(6, 6));
			++Draws;
		}
		EXPECT_EQ(Draws, 1);
	}
	Graphics.DestroyRenderTarget(&Target);
}

TEST_F(CGraphicsFrontendTest, SynchronousBackendCanSettleReadbacksFromAnUnreusedOverlayBuffer)
{
	using EState = IGraphics::ERenderTargetReadbackState;
	m_Probe.m_SplitFrame = true;
	g_Config.m_GfxAsyncRenderOld = 1;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	auto Target = Graphics.CreateRenderTarget(16, 16);
	m_pGraphics->Swap();
	m_pGraphics->WaitForIdle();
	const IGraphics::CQuadItem World(10, 10, 10, 10);
	Graphics.QuadsBegin();
	Graphics.QuadsDrawTL(&World, 1);
	Graphics.QuadsEnd();
	m_pGraphics->SubmitWorldCommands();
	CDeferredTargetReadback Request;
	ASSERT_TRUE(Request.Begin(Graphics, Target));
	m_pGraphics->Swap();
	const auto vCommands = Submitted<CCommandBuffer::SCommand_RenderTarget_Readback>();
	ASSERT_EQ(vCommands.size(), 1u);
	*vCommands[0]->m_pImage = MakePixel();
	COwnedImage Output;
	EXPECT_EQ(Request.Poll(Graphics, Output.Image()), EState::PENDING);
	EXPECT_EQ(Request.Poll(Graphics, Output.Image()), EState::PENDING);
	EXPECT_EQ(Request.Poll(Graphics, Output.Image()), EState::READY);
	EXPECT_NE(Output.Image().m_pData, nullptr);
	Graphics.DestroyRenderTarget(&Target);
}

TEST_F(CGraphicsFrontendTest, DeferredReadbackSharesTheDrawSubmissionAndFlushesOnlyOnce)
{
	m_Probe.m_ReadbackSignal = true;
	using EState = IGraphics::ERenderTargetReadbackState;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	auto Target = Graphics.CreateRenderTarget(64, 64);
	ASSERT_TRUE(Target.IsValid());
	ASSERT_TRUE(Graphics.BeginRenderTarget(Target, ColorRGBA(0, 0, 0, 0)));
	Graphics.EndRenderTarget();
	const auto Before = m_Probe.m_Submissions;
	CDeferredTargetReadback Request;
	ASSERT_TRUE(Request.Begin(Graphics, Target, ivec2(27, 35)));
	EXPECT_FALSE(Request.Begin(Graphics, Target));
	EXPECT_EQ(m_Probe.m_Submissions, Before);
	m_pGraphics->Swap();
	const auto vCommands = Submitted<CCommandBuffer::SCommand_RenderTarget_Readback>();
	ASSERT_EQ(vCommands.size(), 1u);
	ASSERT_EQ(Submitted<CCommandBuffer::SCommand_RenderTarget_End>().size(), 1u);
	uint32_t Width, Height;
	ASSERT_TRUE(vCommands[0]->ResolveExtent(64, 64, Width, Height));
	EXPECT_EQ(Width, 27u);
	EXPECT_EQ(Height, 35u);
	EXPECT_FALSE(vCommands[0]->ResolveExtent(26, 64, Width, Height));
	EXPECT_FALSE(vCommands[0]->ResolveExtent(64, 34, Width, Height));
	CGraphicsReadbackCompletion Transfer(vCommands[0]->m_pImage, std::exchange(vCommands[0]->m_pCompletion, nullptr));
	const auto WithDraw = m_Probe.m_Submissions;
	COwnedImage Result;
	EXPECT_EQ(Request.Poll(Graphics, Result.Image()), EState::PENDING);
	EXPECT_EQ(m_Probe.m_Submissions, WithDraw);
	EXPECT_EQ(Request.Poll(Graphics, Result.Image()), EState::PENDING);
	EXPECT_EQ(Submitted<CCommandBuffer::SCommand_RenderTarget_ReadbackFlush>().size(), 1u);
	EXPECT_EQ(Request.Poll(Graphics, Result.Image()), EState::PENDING);
	EXPECT_EQ(m_Probe.m_Submissions, WithDraw + 1);
	*Transfer.Image() = MakePixel();
	Transfer.Complete();
	EXPECT_EQ(Request.Poll(Graphics, Result.Image()), EState::READY);
	ASSERT_NE(Result.Image().m_pData, nullptr);
	EXPECT_EQ(Result.Image().m_pData[2], 60);
	EXPECT_FALSE(Request.Pending());
	EXPECT_EQ(Request.Poll(Graphics, Result.Image()), EState::INVALID);
	Graphics.DestroyRenderTarget(&Target);
}

TEST_F(CGraphicsFrontendTest, SkippedPreviewDrawNeedsRepaintWithoutResetOrIdleWait)
{
	using EProgress = CDeferredTargetReadback::EProgress;
	m_Probe.m_ReadbackSignal = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	const auto Device = Graphics.GraphicsResourcesResetVersion();
	const auto Before = Graphics.RenderTargetWriteRevision();
	ASSERT_NE(Before, 0u);
	auto Target = Graphics.CreateRenderTarget(16, 16);
	ASSERT_TRUE(Graphics.BeginRenderTarget(Target, ColorRGBA()));
	Graphics.EndRenderTarget();
	CDeferredTargetReadback Request;
	ASSERT_TRUE(Request.Begin(Graphics, Target));
	m_pGraphics->Swap();
	const auto vCommands = Submitted<CCommandBuffer::SCommand_RenderTarget_Readback>();
	ASSERT_EQ(vCommands.size(), 1u);
	CGraphicsReadbackCompletion Old(vCommands[0]->m_pImage, std::exchange(vCommands[0]->m_pCompletion, nullptr));

	ASSERT_NE(m_Probe.m_pWrites, nullptr);
	m_Probe.m_pWrites->Pause();
	m_Probe.m_pWrites->SkipWrite();
	COwnedImage Result;
	const auto SubmittedCount = m_Probe.m_Submissions;
	const auto *pInFlight = m_Probe.m_pSubmitted;
	for(int Frame = 0; Frame < 90; ++Frame)
		EXPECT_EQ(Request.Advance(Graphics, Target, Before, Result.Image()), EProgress::PENDING);
	m_Probe.m_pWrites->Resume();
	const auto Now = Graphics.RenderTargetWriteRevision();
	ASSERT_NE(Now, Before);
	EXPECT_EQ(Request.Advance(Graphics, Target, Before, Result.Image()), EProgress::REDRAW);
	EXPECT_FALSE(Request.Pending());
	EXPECT_EQ(Request.Advance(Graphics, Target, Before, Result.Image()), EProgress::REDRAW);
	EXPECT_FALSE(Request.Pending());
	EXPECT_EQ(m_Probe.m_Submissions, SubmittedCount);
	EXPECT_EQ(m_Probe.m_pSubmitted, pInFlight);
	EXPECT_EQ(Graphics.GraphicsResourcesResetVersion(), Device);
	ASSERT_TRUE(Graphics.IsRenderTargetHandleAllocated(Target));

	ASSERT_TRUE(Graphics.BeginRenderTarget(Target, ColorRGBA()));
	Graphics.EndRenderTarget();
	ASSERT_TRUE(Request.Begin(Graphics, Target));
	m_pGraphics->Swap();
	const auto vRetried = Submitted<CCommandBuffer::SCommand_RenderTarget_Readback>();
	ASSERT_EQ(vRetried.size(), 1u);
	CGraphicsReadbackCompletion Retry(vRetried[0]->m_pImage, std::exchange(vRetried[0]->m_pCompletion, nullptr));
	*Old.Image() = MakePixel();
	Old.Complete();
	EXPECT_EQ(Request.Advance(Graphics, Target, Now, Result.Image()), EProgress::PENDING);
	EXPECT_EQ(Result.Image().m_pData, nullptr);
	*Retry.Image() = MakePixel();
	ASSERT_NE(Retry.Image()->m_pData, nullptr);
	Retry.Image()->m_pData[2] = 71;
	Retry.Complete();
	ASSERT_EQ(Request.Advance(Graphics, Target, Now, Result.Image()), EProgress::READY);
	ASSERT_NE(Result.Image().m_pData, nullptr);
	EXPECT_EQ(Result.Image().m_pData[2], 71);
	Graphics.DestroyRenderTarget(&Target);
}

TEST_F(CGraphicsFrontendTest, PausingWithoutDroppedWritesKeepsCompletedPreviewReadback)
{
	using EProgress = CDeferredTargetReadback::EProgress;
	m_Probe.m_ReadbackSignal = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	const auto Before = Graphics.RenderTargetWriteRevision();
	auto Target = Graphics.CreateRenderTarget(16, 16);
	ASSERT_TRUE(Graphics.BeginRenderTarget(Target, ColorRGBA()));
	Graphics.EndRenderTarget();
	CDeferredTargetReadback Request;
	COwnedImage Result;
	EXPECT_EQ(Request.Advance(Graphics, Target, Before, Result.Image()), EProgress::PENDING);
	m_pGraphics->Swap();
	const auto vCommands = Submitted<CCommandBuffer::SCommand_RenderTarget_Readback>();
	ASSERT_EQ(vCommands.size(), 1u);
	CGraphicsReadbackCompletion Transfer(vCommands[0]->m_pImage, std::exchange(vCommands[0]->m_pCompletion, nullptr));
	*Transfer.Image() = MakePixel();
	Transfer.Complete();
	ASSERT_NE(m_Probe.m_pWrites, nullptr);
	m_Probe.m_pWrites->Pause();
	EXPECT_EQ(Request.Advance(Graphics, Target, Before, Result.Image()), EProgress::PENDING);
	m_Probe.m_pWrites->Resume();
	ASSERT_EQ(Request.Advance(Graphics, Target, Before, Result.Image()), EProgress::READY);
	ASSERT_NE(Result.Image().m_pData, nullptr);
	EXPECT_EQ(Result.Image().m_pData[2], 60);
	Graphics.DestroyRenderTarget(&Target);
}

TEST_F(CGraphicsFrontendTest, CompletedSubregionFromASkippedDrawCannotPopulateTheGlyphAtlas)
{
	using EProgress = CDeferredTargetReadback::EProgress;
	m_Probe.m_ReadbackSignal = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	const auto Before = Graphics.RenderTargetWriteRevision();
	auto Target = Graphics.CreateRenderTarget(64, 64);
	ASSERT_TRUE(Graphics.BeginRenderTarget(Target, ColorRGBA()));
	Graphics.EndRenderTarget();
	CDeferredTargetReadback Request;
	ASSERT_TRUE(Request.Begin(Graphics, Target, ivec2(28, 40)));
	m_pGraphics->Swap();
	const auto vCommands = Submitted<CCommandBuffer::SCommand_RenderTarget_Readback>();
	ASSERT_EQ(vCommands.size(), 1u);
	CGraphicsReadbackCompletion Transfer(vCommands[0]->m_pImage, std::exchange(vCommands[0]->m_pCompletion, nullptr));
	ASSERT_NE(m_Probe.m_pWrites, nullptr);
	m_Probe.m_pWrites->Pause();
	m_Probe.m_pWrites->SkipWrite();
	m_Probe.m_pWrites->Resume();

	// 读回请求本身成功也不代表这批字形被画过。
	*Transfer.Image() = MakePixel();
	Transfer.Complete();
	COwnedImage Output;
	EXPECT_EQ(Request.Advance(Graphics, Target, Before, Output.Image()), EProgress::REDRAW);
	EXPECT_EQ(Output.Image().m_pData, nullptr);
	EXPECT_FALSE(Request.Pending());
	Graphics.DestroyRenderTarget(&Target);
}

TEST_F(CGraphicsFrontendTest, CanceledReadbackCannotPublishIntoItsReplacement)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	auto Target = Graphics.CreateRenderTarget(8, 8);
	CDeferredTargetReadback Request;
	ASSERT_TRUE(Request.Begin(Graphics, Target));
	Request.Cancel(&Graphics);
	ASSERT_TRUE(Request.Begin(Graphics, Target));
	m_pGraphics->Swap();
	const auto vCommands = Submitted<CCommandBuffer::SCommand_RenderTarget_Readback>();
	ASSERT_EQ(vCommands.size(), 2u);
	EXPECT_NE(vCommands[0]->m_pImage, vCommands[1]->m_pImage);
	CGraphicsReadbackCompletion Old(vCommands[0]->m_pImage, std::exchange(vCommands[0]->m_pCompletion, nullptr));
	CGraphicsReadbackCompletion Latest(vCommands[1]->m_pImage, std::exchange(vCommands[1]->m_pCompletion, nullptr));
	*Old.Image() = MakePixel();
	Old.Complete();
	COwnedImage Output;
	EXPECT_EQ(Request.Poll(Graphics, Output.Image()), IGraphics::ERenderTargetReadbackState::PENDING);
	Latest.Abort();
	EXPECT_EQ(Request.Poll(Graphics, Output.Image()), IGraphics::ERenderTargetReadbackState::FAILED);
	EXPECT_FALSE(Request.Pending());
	EXPECT_EQ(Output.Image().m_pData, nullptr);
	Graphics.DestroyRenderTarget(&Target);
}

TEST_F(CGraphicsFrontendTest, OldTargetCopiesCannotReadWriteOrReleaseReusedSlots)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	auto Target = Graphics.CreateRenderTarget(128, 96);
	ASSERT_TRUE(Target.IsValid());
	auto Stale = Target;
	Graphics.DestroyRenderTarget(&Target);
	auto Replacement = Graphics.CreateRenderTarget(128, 96);
	ASSERT_EQ(Replacement.Id(), Stale.Id());
	EXPECT_NE(Replacement, Stale);
	EXPECT_FALSE(Graphics.IsRenderTargetHandleAllocated(Stale));
	EXPECT_FALSE(Graphics.BeginRenderTarget(Stale, ColorRGBA(1, 1, 1, 1)));
	EXPECT_FALSE(Graphics.BeginRenderTargetReadback(Stale).IsValid());
	IGraphics::SRenderTargetDrawParams Panel;
	Panel.m_W = 128;
	Panel.m_H = 96;
	Graphics.DrawRenderTarget(Stale, Panel);
	Graphics.DestroyRenderTarget(&Stale);
	EXPECT_TRUE(Graphics.IsRenderTargetHandleAllocated(Replacement));
	ASSERT_TRUE(Graphics.BeginRenderTarget(Replacement, ColorRGBA(0, 0, 0, 0)));
	Graphics.EndRenderTarget();
	Graphics.DrawRenderTarget(Replacement, Panel);
	Graphics.DestroyRenderTarget(&Replacement);
	m_pGraphics->Swap();
	EXPECT_EQ(Submitted<CCommandBuffer::SCommand_RenderTarget_Draw>().size(), 1u);
	EXPECT_EQ(Submitted<CCommandBuffer::SCommand_RenderTarget_Destroy>().size(), 2u);
}

TEST_F(CGraphicsFrontendTest, BlurIntermediatesShareStorageButRetainSeparateLifetimes)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	auto First = Graphics.CreateBlurIntermediate(64, 48);
	auto Second = Graphics.CreateBlurIntermediate(64, 48);
	auto Output = Graphics.CreateRenderTarget(64, 48);
	ASSERT_TRUE(First.IsValid() && Second.IsValid() && Output.IsValid());
	EXPECT_EQ(First.Id(), Second.Id());
	EXPECT_NE(First, Second);
	EXPECT_NE(First.Id(), Output.Id());
	auto Stale = First;
	Graphics.DestroyRenderTarget(&First);
	Graphics.DestroyRenderTarget(&Stale);
	EXPECT_TRUE(Graphics.IsRenderTargetHandleAllocated(Second));
	Graphics.DestroyRenderTarget(&Second);
	Graphics.DestroyRenderTarget(&Output);
	m_pGraphics->Swap();
	EXPECT_EQ(Submitted<CCommandBuffer::SCommand_RenderTarget_Create>().size(), 2u);
	EXPECT_EQ(Submitted<CCommandBuffer::SCommand_RenderTarget_Destroy>().size(), 2u);
}

TEST_F(CGraphicsFrontendTest, AppleCapsuleCenteredFeatherMaskReusesCache)
{
	m_Probe.m_MaterialGridVectors = 512;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	auto Target = Graphics.CreateRenderTarget(320, 240);
	ASSERT_TRUE(Target.IsValid());
	m_pGraphics->Swap();

	IGraphics::SRenderTargetDrawParams Panel;
	Panel.m_X = 10.0f;
	Panel.m_Y = 16.0f;
	Panel.m_W = 120.0f;
	Panel.m_H = 40.0f;
	Panel.m_Rounding = 20.0f;
	Panel.m_Corners = IGraphics::CORNER_ALL;
	Panel.m_EdgeFeather = 0.75f;
	Panel.m_EdgeFeatherCentered = true;
	Panel.m_CornerSeam = 2.5f;
	for(int Frame = 0; Frame < 3; ++Frame)
	{
		if(Frame == 1)
		{
			Graphics.DrawRenderTarget(Target, Panel);
		}
		else
		{
			bool Failed;
			size_t Attempts;
			{
				CPredictionAllocationFailure Failure;
				Graphics.DrawRenderTarget(Target, Panel);
				Failed = Failure.Triggered();
				Attempts = Failure.Attempts();
			}
			EXPECT_EQ(Failed, Frame == 0);
			EXPECT_EQ(Attempts, Frame == 0 ? 1u : 0u);
		}
		m_pGraphics->Swap();
		ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
		int Draws = 0;
		for(const auto *pCmd = m_Probe.m_pSubmitted->Head(); pCmd; pCmd = pCmd->m_pNext)
		{
			if(pCmd->m_Cmd != CCommandBuffer::CMD_RENDER_TARGET_DRAW)
				continue;
			const auto *pDraw = static_cast<const CCommandBuffer::SCommand_RenderTarget_Draw *>(pCmd);
			ASSERT_NE(pDraw->m_pVertices, nullptr);
			EXPECT_GT(pDraw->m_PrimCount, 1u);
			bool HasTransparent = false, HasOpaque = false;
			for(unsigned i = 0; i < pDraw->VertexCount(); ++i)
			{
				const uint8_t Alpha = pDraw->m_pVertices[i].m_Color.a;
				HasTransparent = HasTransparent || Alpha == 0;
				HasOpaque = HasOpaque || Alpha == 255;
			}
			EXPECT_TRUE(HasTransparent);
			EXPECT_TRUE(HasOpaque);
			++Draws;
		}
		EXPECT_EQ(Draws, 1);
	}
	Graphics.DestroyRenderTarget(&Target);
}

TEST_F(CGraphicsFrontendTest, RenderTargetAllocationFailureLeavesNoCreateCommand)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	IGraphics::CRenderTargetHandle Target;
	bool AllocationFailed;
	{
		CPredictionAllocationFailure Failure;
		Target = m_pGraphics->CreateRenderTarget(320, 240);
		AllocationFailed = Failure.Triggered();
	}
	EXPECT_TRUE(AllocationFailed);
	EXPECT_FALSE(Target.IsValid());
	m_pGraphics->Swap();
	m_pGraphics->WaitForIdle();
	EXPECT_EQ(m_Probe.m_RenderTargetCreates, 0);

	Target = m_pGraphics->CreateRenderTarget(320, 240);
	ASSERT_TRUE(Target.IsValid());
	m_pGraphics->Swap();
	m_pGraphics->WaitForIdle();
	EXPECT_EQ(m_Probe.m_RenderTargetCreates, 1);
}

TEST_F(CGraphicsFrontendTest, SwapClosesInterruptedVideoFrameBeforePresenting)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	auto Source = Graphics.CreateRenderTarget(64, 64);
	ASSERT_TRUE(Source.IsValid());
	ASSERT_TRUE(Graphics.BeginVideoFrame(1600, 1200, 1));
	Graphics.ClipEnable(1000, 100, 200, 300);
	IGraphics::SRenderTargetDrawParams Panel;
	Panel.m_W = Panel.m_H = 64;
	Graphics.DrawRenderTarget(Source, Panel);

	m_pGraphics->Swap();

	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
	const auto vBegins = Submitted<CCommandBuffer::SCommand_RenderTarget_Begin>();
	const auto vDraws = Submitted<CCommandBuffer::SCommand_RenderTarget_Draw>();
	ASSERT_EQ(vBegins.size(), 1u);
	ASSERT_EQ(vDraws.size(), 1u);
	const auto Clip = vBegins.front()->m_ClipSpace.Map(vDraws.front()->m_State, 1600, 1200);
	EXPECT_EQ(Clip.m_X, 1000);
	EXPECT_EQ(Clip.m_Y, 100);
	EXPECT_EQ(Clip.m_W, 200);
	EXPECT_EQ(Clip.m_H, 300);
	std::vector<unsigned> vCommands;
	for(const auto *pCommand = m_Probe.m_pSubmitted->Head(); pCommand != nullptr; pCommand = pCommand->m_pNext)
	{
		if(pCommand->m_Cmd == CCommandBuffer::CMD_RENDER_TARGET_END ||
			pCommand->m_Cmd == CCommandBuffer::CMD_RENDER_TARGET_DESTROY ||
			pCommand->m_Cmd == CCommandBuffer::CMD_SWAP)
			vCommands.push_back(pCommand->m_Cmd);
	}
	const std::vector<unsigned> vExpectedCommands{
		CCommandBuffer::CMD_RENDER_TARGET_END,
		CCommandBuffer::CMD_RENDER_TARGET_DESTROY,
		CCommandBuffer::CMD_SWAP,
	};
	EXPECT_EQ(vCommands, vExpectedCommands);
	EXPECT_EQ(m_pGraphics->ScreenWidth(), 800);
	EXPECT_EQ(m_pGraphics->ScreenHeight(), 600);
	EXPECT_TRUE(Graphics.BeginVideoFrame(1600, 1200, 1));
	Graphics.StopVideoFrame();
	Graphics.DestroyRenderTarget(&Source);
}

TEST_F(CGraphicsFrontendTest, ShutdownClearsInterruptedOffscreenFrameBeforeReinitialization)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	ASSERT_TRUE(Graphics.BeginOffscreenFrame(1600, 1200));

	m_pGraphics->Shutdown();

	EXPECT_FALSE(m_pGraphics->IsRenderTargetSupported());
	EXPECT_EQ(m_pGraphics->ScreenWidth(), 800);
	EXPECT_EQ(m_pGraphics->ScreenHeight(), 600);
	ASSERT_EQ(m_pGraphics->Init(), 0);
	EXPECT_TRUE(Graphics.BeginOffscreenFrame(1600, 1200));
}

TEST_F(CGraphicsFrontendTest, UnloadingOneMissingSpriteKeepsTheOtherSpriteOnTheBlankTexture)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	CDataSpriteset Set{nullptr, 1, 1};
	const CDataSprite Sprite{"test", &Set, 1, 0, 1, 1};
	COwnedImage Atlas(MakePixel());
	ASSERT_NE(Atlas.Image().m_pData, nullptr);
	auto First = m_pGraphics->LoadSpriteTexture(Atlas.Image(), std::nullopt, &Sprite);
	const auto Second = m_pGraphics->LoadSpriteTexture(Atlas.Image(), std::nullopt, &Sprite);
	ASSERT_TRUE(First.IsValid());
	ASSERT_FALSE(First.IsNullTexture());
	ASSERT_EQ(First.Id(), Second.Id());
	ASSERT_EQ(First.Generation(), Second.Generation());

	m_pGraphics->UnloadTexture(&First);
	EXPECT_FALSE(First.IsValid());
	m_pGraphics->TextureSet(Second);
	m_pGraphics->QuadsBegin();
	const IGraphics::CQuadItem Quad(0.0f, 0.0f, 1.0f, 1.0f);
	m_pGraphics->QuadsDrawTL(&Quad, 1);
	m_pGraphics->QuadsEnd();
	m_pGraphics->Swap();

	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
	const auto *pCommand = m_Probe.m_pSubmitted->Head();
	while(pCommand != nullptr && pCommand->m_Cmd != CCommandBuffer::CMD_RENDER)
		pCommand = pCommand->m_pNext;
	ASSERT_NE(pCommand, nullptr);
	const auto *pRender = static_cast<const CCommandBuffer::SCommand_Render *>(pCommand);
	EXPECT_EQ(pRender->m_State.m_Texture, Second.Id());
}

TEST_F(CGraphicsFrontendTest, IndexCapacityRequestsUseTheFixedPrefixAndMergeOnlyBeforeSubmission)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	using SNotify = CCommandBuffer::SCommand_IndicesRequiredNumNotify;
	constexpr unsigned Initial = CCommandBuffer::MAX_VERTICES / 4 * 6;
	Graphics.IndicesNumRequiredNotify(0);
	Graphics.IndicesNumRequiredNotify(Initial);
	m_pGraphics->Swap();
	EXPECT_TRUE(Submitted<SNotify>().empty());

	Graphics.IndicesNumRequiredNotify(Initial + 6);
	Graphics.Clear(1, 0, 0);
	Graphics.IndicesNumRequiredNotify(Initial + 600);
	Graphics.IndicesNumRequiredNotify(Initial + 60);
	m_pGraphics->Swap();
	const auto vFirst = Submitted<SNotify>();
	ASSERT_EQ(vFirst.size(), 1u);
	EXPECT_EQ(vFirst.front()->m_RequiredIndicesNum, Initial + 600);
	ASSERT_NE(vFirst.front()->m_pNext, nullptr);
	EXPECT_EQ(vFirst.front()->m_pNext->m_Cmd, CCommandBuffer::CMD_CLEAR);

	Graphics.IndicesNumRequiredNotify(Initial + 12);
	m_pGraphics->Swap();
	const auto vNext = Submitted<SNotify>();
	ASSERT_EQ(vNext.size(), 1u);
	EXPECT_EQ(vNext.front()->m_RequiredIndicesNum, Initial + 12);
}

TEST_F(CGraphicsFrontendTest, ImmediateVerticesSurviveSubmissionInsideBeginAndRecolorOnlyRetainedCopy)
{
	g_Config.m_GfxQuadAsTriangle = 0;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->Swap();
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	const IGraphics::CQuadItem First(7, 8, 10, 12), Second(30, 40, 5, 6);
	Graphics.QuadsBegin();
	Graphics.SetColor(ColorRGBA(1, 0, 0, 1));
	Graphics.QuadsDrawTL(&First, 1);
	// 插入足够多的无顶点命令，在第一组顶点发布之前触发一次真实提交。
	const auto Before = m_Probe.m_Submissions;
	for(size_t i = 0; m_Probe.m_Submissions == Before && i <= CMD_BUFFER_CMD_BUFFER_SIZE / sizeof(CCommandBuffer::SCommand_Clear); ++i)
		Graphics.Clear(0, 0, 0);
	EXPECT_EQ(m_Probe.m_Submissions, Before + 1);
	EXPECT_TRUE(Submitted<CCommandBuffer::SCommand_Render>().empty());
	Graphics.QuadsDrawTL(&Second, 1);
	Graphics.QuadsEndKeepVertices();
	Graphics.ChangeColorOfQuadVertices(1, 1, 2, 3, 4);
	Graphics.QuadsDrawCurrentVertices(false);
	m_pGraphics->Swap();

	const auto vDraws = Submitted<CCommandBuffer::SCommand_Render>();
	ASSERT_EQ(vDraws.size(), 1u);
	ASSERT_EQ(vDraws[0]->m_PrimCount, 4u);
	const auto *p = vDraws[0]->m_pVertices;
	ASSERT_NE(p, nullptr);
	EXPECT_EQ(p[0].m_Pos, vec2(7, 8));
	EXPECT_EQ(p[4].m_Pos, vec2(30, 40));
	for(int i = 0; i < 8; ++i)
	{
		EXPECT_EQ(p[i].m_Pos, p[8 + i].m_Pos);
		EXPECT_EQ(p[i].m_Color, GL_SColor(255, 0, 0, 255));
		EXPECT_EQ(p[8 + i].m_Color, i < 4 ? GL_SColor(255, 0, 0, 255) : GL_SColor(1, 2, 3, 4));
	}
}

TEST_F(CGraphicsFrontendTest, StorageOnlyCreationAndBorrowedReplacementKeepIndependentPayloads)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->Swap();
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	const int Index = Graphics.CreateBufferObject(64, nullptr, 0);
	unsigned char aBytes[] = {12, 25, 46, 88};
	Graphics.RecreateBufferObject(Index, sizeof(aBytes), aBytes, 0);
	aBytes[0] = 0;
	Graphics.DeleteBufferObject(Index);
	m_pGraphics->Swap();

	const auto vCreate = Submitted<CCommandBuffer::SCommand_CreateBufferObject>();
	const auto vReplace = Submitted<CCommandBuffer::SCommand_RecreateBufferObject>();
	ASSERT_EQ(vCreate.size(), 1u);
	ASSERT_EQ(vReplace.size(), 1u);
	EXPECT_EQ(vCreate.front()->m_BufferIndex, Index);
	EXPECT_EQ(vCreate.front()->m_DataSize, 64u);
	EXPECT_EQ(vCreate.front()->m_pUploadData, nullptr);
	EXPECT_EQ(vReplace.front()->m_BufferIndex, Index);
	EXPECT_EQ(vReplace.front()->m_DataSize, sizeof(aBytes));
	ASSERT_NE(vReplace.front()->m_pUploadData, nullptr);
	EXPECT_EQ(static_cast<unsigned char *>(vReplace.front()->m_pUploadData)[0], 12);
	EXPECT_FALSE(vReplace.front()->m_DeletePointer);
}

TEST_F(CGraphicsFrontendTest, ArrayTextureVerticesKeepLayerAndOrderAcrossUploadAndAdjacentDraws)
{
	m_Probe.m_ArrayTextures = true;
	g_Config.m_GfxQuadAsTriangle = 0;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->Swap();
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	auto Tile = [&](int Layer) {
		Graphics.QuadsSetSubsetFree(0, 0, 1, 0, 1, 1, 0, 1, Layer);
		const IGraphics::CQuadItem Item(32.0f * Layer, 12, 32, 32);
		Graphics.QuadsTex3DDrawTL(&Item, 1);
	};
	Graphics.QuadsTex3DBegin();
	const IGraphics::CQuadItem DefaultTile(0, 12, 32, 32);
	Graphics.QuadsTex3DDrawTL(&DefaultTile, 1);
	Tile(1);
	unsigned char aUpload[] = {55, 66, 77};
	const int Buffer = Graphics.CreateBufferObject(sizeof(aUpload), aUpload, 0);
	Tile(2);
	Graphics.QuadsTex3DEnd();
	Graphics.QuadsTex3DBegin();
	Tile(3);
	Graphics.QuadsTex3DEnd();
	Graphics.DeleteBufferObject(Buffer);
	m_pGraphics->Swap();

	const auto vUploads = Submitted<CCommandBuffer::SCommand_CreateBufferObject>();
	ASSERT_EQ(vUploads.size(), 1u);
	ASSERT_NE(vUploads[0]->m_pUploadData, nullptr);
	EXPECT_EQ(mem_comp(vUploads[0]->m_pUploadData, aUpload, sizeof(aUpload)), 0);
	const auto vDraws = Submitted<CCommandBuffer::SCommand_RenderTex3D>();
	ASSERT_EQ(vDraws.size(), 1u);
	ASSERT_EQ(vDraws[0]->m_PrimCount, 4u);
	for(int i = 0; i < 16; ++i)
	{
		const auto &Vertex = vDraws[0]->m_pVertices[i];
		EXPECT_FLOAT_EQ(Vertex.m_Tex.w, float(i / 4));
		EXPECT_FLOAT_EQ(Vertex.m_Pos.x, 32.0f * (i / 4 + (i % 4 == 1 || i % 4 == 2)));
	}
}

TEST_F(CGraphicsFrontendTest, BorrowedTextureUpdateKeepsThePixelAddressAndRejectsTruncatedFrames)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	COwnedImage Source(MakePixel());
	ASSERT_NE(Source.Image().m_pData, nullptr);
	auto Texture = m_pGraphics->LoadTextureRawMove(Source.Image(), 0);
	ASSERT_TRUE(Texture.IsValid());

	static constexpr uint8_t s_aPixels[] = {1, 2, 3, 4};
	SGraphicsUploadRelease Release{nullptr, [](void *) noexcept {}};
	EXPECT_FALSE(m_pGraphics->TryUpdateTextureBorrowed(Texture, 0, 0, 2, 1, s_aPixels, Release));
	ASSERT_NE(Release.m_pfnRelease, nullptr);
	EXPECT_TRUE(m_pGraphics->TryUpdateTextureBorrowed(Texture, 0, 0, 1, 1, s_aPixels, Release));
	EXPECT_EQ(Release.m_pfnRelease, nullptr);
	EXPECT_FALSE(m_pGraphics->TryUpdateTextureBorrowed(Texture, 0, 0, 1, 1, s_aPixels, Release));
	m_pGraphics->Swap();
	const auto vUpdates = Submitted<CCommandBuffer::SCommand_Texture_Update>();
	ASSERT_EQ(vUpdates.size(), 1u);
	EXPECT_EQ(vUpdates[0]->m_pData, nullptr);
	EXPECT_TRUE(vUpdates[0]->ConsumePixels([](const uint8_t *pPixels) { return pPixels == s_aPixels; }));
	EXPECT_EQ(vUpdates[0]->m_pBorrowed, nullptr);
	m_pGraphics->UnloadTexture(&Texture);
}

TEST_F(CGraphicsFrontendTest, MovedTextureWithUnrepresentableWidthIsRejected)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	COwnedImage Source(MakePixel());
	ASSERT_NE(Source.Image().m_pData, nullptr);
	Source.Image().m_Width = static_cast<size_t>(std::numeric_limits<int>::max()) + 1;

	const auto Texture = m_pGraphics->LoadTextureRawMove(Source.Image(), 0);

	EXPECT_FALSE(Texture.IsValid());
	EXPECT_EQ(Source.Image().m_pData, nullptr);
}

TEST_F(CGraphicsFrontendTest, OffscreenSaveKeepsPendingWindowScreenshotPath)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	std::string WindowPath;
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	Graphics.TakeScreenshot("window", [&](CImageInfo &&Image, const char *pPath) {
		WindowPath = pPath;
	});

	COwnedImage Pose(MakePixel());
	ASSERT_NE(Pose.Image().m_pData, nullptr);
	ASSERT_TRUE(Graphics.TakeScreenshotFromImage(std::move(Pose.Image()), "pose", nullptr));

	// 离屏合影先提交，窗口截图在同帧 Swap 时读取挂起的路径。
	m_pGraphics->Swap();
	EXPECT_TRUE(WindowPath.starts_with("screenshots/window_")) << WindowPath;
	EXPECT_EQ(m_Engine.m_vJobs.size(), 2u);
}

TEST_F(CGraphicsFrontendTest, Render3DDepthTargetAndSwapAutoCloseEnd3DBeforeSwap)
{
	m_Probe.m_HasRenderTargetDepth = false;
	m_Probe.m_HasRender3D = false;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);

	EXPECT_FALSE(Graphics.HasRender3D());
	EXPECT_FALSE(Graphics.CreateRenderTargetWithDepth(64, 64, 1).IsValid());
	m_pGraphics->Shutdown();

	m_Probe.m_HasRenderTargetDepth = true;
	m_Probe.m_HasRender3D = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	EXPECT_TRUE(Graphics.HasRender3D());

	auto DepthTarget = Graphics.CreateRenderTargetWithDepth(128, 96, 1);
	ASSERT_TRUE(DepthTarget.IsValid());

	const GL_SVertex3D aTri[3] = {
		{{-0.5f, -0.5f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}, {255, 255, 255, 255}, -1.0f},
		{{0.5f, -0.5f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}, {255, 255, 255, 255}, -1.0f},
		{{0.0f, 0.5f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.5f, 1.0f}, {255, 255, 255, 255}, -1.0f},
	};
	const int MeshId = Graphics.CreateMesh3D(aTri, 3);
	ASSERT_GE(MeshId, 0);

	const IGraphics::S3DView View;
	const IGraphics::S3DMeshDrawOptions Options;
	ASSERT_TRUE(Graphics.Begin3D(View));
	EXPECT_FALSE(Graphics.Begin3D(View));
	Graphics.DrawMesh3D(MeshId, Options);
	// 故意跳过 End3D()，验证 Swap 会先补发 CMD_END_3D 再提交帧。
	m_pGraphics->Swap();

	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
	bool SawDepthCreate = false;
	bool SawMeshCreate = false;
	bool SawBegin3D = false;
	bool SawDrawMesh3D = false;
	bool SawEnd3D = false;
	bool SawSwap = false;
	for(const auto *pCmd = m_Probe.m_pSubmitted->Head(); pCmd != nullptr; pCmd = pCmd->m_pNext)
	{
		switch(pCmd->m_Cmd)
		{
		case CCommandBuffer::CMD_RENDER_TARGET_CREATE:
			SawDepthCreate |= static_cast<const CCommandBuffer::SCommand_RenderTarget_Create *>(pCmd)->m_WithDepth;
			break;
		case CCommandBuffer::CMD_CREATE_MESH_3D:
			SawMeshCreate = true;
			break;
		case CCommandBuffer::CMD_BEGIN_3D:
			SawBegin3D = true;
			break;
		case CCommandBuffer::CMD_DRAW_MESH_3D:
			SawDrawMesh3D = true;
			break;
		case CCommandBuffer::CMD_END_3D:
			EXPECT_FALSE(SawSwap);
			SawEnd3D = true;
			break;
		case CCommandBuffer::CMD_SWAP:
			SawSwap = true;
			break;
		default:
			break;
		}
	}
	EXPECT_TRUE(SawDepthCreate);
	EXPECT_TRUE(SawMeshCreate);
	EXPECT_TRUE(SawBegin3D);
	EXPECT_TRUE(SawDrawMesh3D);
	EXPECT_TRUE(SawEnd3D);
	EXPECT_TRUE(SawSwap);

	// 前台状态已退出 3D pass，下一帧可以重新 Begin3D 并删除网格。
	Graphics.DeleteMesh3D(MeshId);
	ASSERT_TRUE(Graphics.Begin3D(View));
	Graphics.End3D();
	m_pGraphics->Swap();
}

TEST_F(CGraphicsFrontendTest, CreateMesh3DOwnedUploadIsReleasedWhenCommandBufferDiscards)
{
	CCommandBuffer Buffer(1024, 1024);
	GL_SVertex3D FakeVertex{};
	CCommandBuffer::SCommand_CreateMesh3D Cmd;
	Cmd.m_MeshId = 0;
	Cmd.m_pVertices = &FakeVertex;
	Cmd.m_VertexCount = 1;
	Cmd.m_DeletePointer = true;
	ASSERT_TRUE(Buffer.AddCommandUnsafe(Cmd));

	int Released = 0;
	const void *pReleasedPtr = nullptr;
	Buffer.DiscardUploads([&](void *pData) noexcept {
		++Released;
		pReleasedPtr = pData;
	});
	EXPECT_EQ(Released, 1);
	EXPECT_EQ(pReleasedPtr, &FakeVertex);
}
