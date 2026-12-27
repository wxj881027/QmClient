#include <engine/client/backend/graphics_backend_contract.h>
#include <engine/client/graphics_threaded.h>
#include <engine/client/screenshot_save.h>
#include <engine/engine.h>
#include <engine/shared/config.h>
#include <engine/storage.h>

#include <generated/data_types.h>

#include <game/client/components/qmclient/tee_trail_render.h>

#include <gtest/gtest.h>
#include <test/support/prediction_allocation_failure.h>
#include <test/support/threaded_graphics_backend.h>
#include <test/test.h>

#include <cmath>
#include <cstdlib>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace
{
	CImageInfo MakePixel()
	{
		const uint8_t aPixel[] = {20, 40, 60, 255};
		CImageInfo Image;
		Image.m_pData = static_cast<uint8_t *>(std::malloc(sizeof(aPixel)));
		if(Image.m_pData != nullptr)
		{
			mem_copy(Image.m_pData, aPixel, sizeof(aPixel));
			Image.m_Width = 1;
			Image.m_Height = 1;
			Image.m_Format = CImageInfo::FORMAT_RGBA;
		}
		return Image;
	}

	class CCaptureQueueEngine final : public IEngine
	{
	public:
		std::vector<std::shared_ptr<IJob>> m_vJobs;
		void Init() override {}
		void AddJob(std::shared_ptr<IJob> pJob) override { m_vJobs.push_back(std::move(pJob)); }
		void ShutdownJobs() override { m_vJobs.clear(); }
		void SetAdditionalLogger(std::shared_ptr<ILogger> &&pLogger) override {}
	};

	struct SFrameProbe
	{
		CCommandBuffer *m_pSubmitted = nullptr;
		bool m_FailFrameAllocation = false;
		bool m_SplitFrame = false;
		bool m_FailFrameEndAllocation = false;
		uint64_t m_FrameEndAttempts = 0;
		std::optional<CPredictionAllocationFailure> m_AllocationFailure;
		int m_Shutdowns = 0;
		int m_RenderTargetCreates = 0;
		bool m_HasRenderTargetDepth = true;
		bool m_HasRender3D = true;
		bool m_HasQuadContainers = false;
		bool m_UseTrianglesAsQuad = false;
	};

	thread_local SFrameProbe *gs_pFrameProbe = nullptr;

	class CFrameProbeBackend final : public CTestGraphicsBackend
	{
	public:
		CFrameProbeBackend(SFrameProbe &Probe, TTranslateFunc &&Translate) :
			CTestGraphicsBackend(std::move(Translate)), m_Probe(Probe) {}

		int Init(const char *, int *, int *pWidth, int *pHeight, int *pRefreshRate, int *, int, int *pDesktopWidth, int *pDesktopHeight, int *pCurrentWidth, int *pCurrentHeight, IStorage *) override
		{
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
			++m_Probe.m_Shutdowns;
			return 0;
		}

		EBackendType GetBackendType() const override { return BACKEND_TYPE_OPENGL; }
		bool HasRenderTargets() override { return true; }
		bool HasRenderTargetDepth() override { return m_Probe.m_HasRenderTargetDepth; }
		bool HasRender3D() override { return m_Probe.m_HasRender3D; }
		bool HasQuadContainerBuffering() override { return m_Probe.m_HasQuadContainers; }
		bool UseTrianglesAsQuad() override { return m_Probe.m_UseTrianglesAsQuad; }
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
				else if(pCommand->m_Cmd == CCommandBuffer::CMD_RENDER_TARGET_CREATE)
				{
					++m_Probe.m_RenderTargetCreates;
				}
			}
		}

	private:
		SFrameProbe &m_Probe;
	};

	class CGraphicsFrontendTest : public ::testing::Test
	{
	protected:
		SFrameProbe m_Probe;
		CTestInfo m_TestInfo;
		std::unique_ptr<IStorage> m_pStorage;
		CCaptureQueueEngine m_Engine;
		std::unique_ptr<IKernel> m_pKernel;
		std::unique_ptr<CGraphics_Threaded> m_pGraphics;
		const std::unique_ptr<CConfig> m_pOriginalConfig = std::make_unique<CConfig>(g_Config);

		void SetUp() override
		{
			m_pStorage = m_TestInfo.CreateTestStorage();
			ASSERT_NE(m_pStorage, nullptr);
			m_pKernel.reset(IKernel::Create());
			m_pGraphics = std::make_unique<CGraphics_Threaded>();
			m_pKernel->RegisterInterface(m_pStorage.get(), false);
			m_pKernel->RegisterInterface<IEngine>(&m_Engine, false);
			m_pKernel->RegisterInterface<IEngineGraphics>(m_pGraphics.get(), false);
			g_Config.m_QmGraphicsMode = graphics_backend::GRAPHICS_MODE_COMPATIBILITY;
			g_Config.m_QmGraphicsTrace = 0;
			g_Config.m_QmScreenshotDirectory[0] = '\0';
			gs_pFrameProbe = &m_Probe;
		}

		void TearDown() override
		{
			m_Probe.m_AllocationFailure.reset();
			m_Engine.ShutdownJobs();
			if(m_pGraphics)
				m_pGraphics->Shutdown();
			gs_pFrameProbe = nullptr;
			g_Config = *m_pOriginalConfig;
		}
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
		m_pGraphics->QuadsBegin();
		m_pGraphics->QuadsDrawTL(&Hud, 1);
		m_pGraphics->QuadsEnd();
		m_pGraphics->SubmitWorldCommands();
		ASSERT_EQ(m_Probe.m_pSubmitted, pWorld);
		ASSERT_NE(pWorld->Head(), nullptr);
		ASSERT_EQ(pWorld->Head()->m_Cmd, CCommandBuffer::CMD_RENDER);
		EXPECT_EQ(pWorld->Head()->m_pNext, nullptr);
		EXPECT_EQ(static_cast<const CCommandBuffer::SCommand_Render *>(pWorld->Head())->m_pVertices[0].m_Pos, vec2(80, 90));
		m_pGraphics->Swap(Frame);
		ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
		ASSERT_NE(m_Probe.m_pSubmitted, pWorld);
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
	m_pGraphics->Swap(12);
	EXPECT_EQ(Captures, 1);
	EXPECT_EQ(m_Probe.m_FrameEndAttempts, 0u);
	// 同步截图已交换窗口，最后提交不能再带一条交换命令。
	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
	for(const auto *pCmd = m_Probe.m_pSubmitted->Head(); pCmd; pCmd = pCmd->m_pNext)
		EXPECT_NE(pCmd->m_Cmd, CCommandBuffer::CMD_SWAP);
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

TEST_F(CGraphicsFrontendTest, QuadIndexGrowthStaysInOrderAndIsRequestedAgainAfterBufferReuse)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	m_pGraphics->Swap();
	constexpr unsigned Initial = CCommandBuffer::MAX_VERTICES / 4 * 6;
	// 三次提交会重新使用第一块命令缓冲，不能继承它上次排队的容量。
	for(int Frame = 0; Frame < 3; ++Frame)
	{
		Graphics.IndicesNumRequiredNotify(6);
		Graphics.IndicesNumRequiredNotify(Initial);
		Graphics.IndicesNumRequiredNotify(Initial + 12);
		Graphics.Clear(0, 0, 0);
		Graphics.IndicesNumRequiredNotify(Initial + 6);
		Graphics.IndicesNumRequiredNotify(Initial + 12);
		Graphics.IndicesNumRequiredNotify(Initial + 18);
		m_pGraphics->Swap();

		ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
		const auto *pCmd = m_Probe.m_pSubmitted->Head();
		ASSERT_NE(pCmd, nullptr);
		ASSERT_EQ(pCmd->m_Cmd, CCommandBuffer::CMD_INDICES_REQUIRED_NUM_NOTIFY);
		EXPECT_EQ(static_cast<const CCommandBuffer::SCommand_IndicesRequiredNumNotify *>(pCmd)->m_RequiredIndicesNum, Initial + 12);
		pCmd = pCmd->m_pNext;
		ASSERT_NE(pCmd, nullptr);
		ASSERT_EQ(pCmd->m_Cmd, CCommandBuffer::CMD_CLEAR);
		pCmd = pCmd->m_pNext;
		ASSERT_NE(pCmd, nullptr);
		ASSERT_EQ(pCmd->m_Cmd, CCommandBuffer::CMD_INDICES_REQUIRED_NUM_NOTIFY);
		EXPECT_EQ(static_cast<const CCommandBuffer::SCommand_IndicesRequiredNumNotify *>(pCmd)->m_RequiredIndicesNum, Initial + 18);
		ASSERT_NE(pCmd->m_pNext, nullptr);
		EXPECT_EQ(pCmd->m_pNext->m_Cmd, CCommandBuffer::CMD_SWAP);
	}
}

TEST_F(CGraphicsFrontendTest, ReusedQuadContainerUploadsItsVertexLayoutWithoutHeapAllocation)
{
	m_Probe.m_HasQuadContainers = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	Graphics.SetColor(1, 1, 1, 1);
	Graphics.QuadsSetRotation(0);
	Graphics.QuadsSetSubset(0, 0, 1, 1);
	int Container = Graphics.CreateQuadContainer(false);
	const IGraphics::CQuadItem Item(1, 2, 3, 4);
	ASSERT_EQ(Graphics.QuadContainerAddQuads(Container, &Item, 1), 0);
	Graphics.QuadContainerUpload(Container);
	Graphics.QuadContainerReset(Container);
	ASSERT_EQ(Graphics.QuadContainerAddQuads(Container, &Item, 1), 0);
	m_pGraphics->Swap();

	size_t Attempts;
	{
		CPredictionAllocationFailure Count(std::numeric_limits<size_t>::max());
		Graphics.QuadContainerUpload(Container);
		Attempts = Count.Attempts();
	}
	EXPECT_EQ(Attempts, 0u);
	m_pGraphics->Swap();
	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
	const auto *pCmd = m_Probe.m_pSubmitted->Head();
	ASSERT_NE(pCmd, nullptr);
	ASSERT_EQ(pCmd->m_Cmd, CCommandBuffer::CMD_CREATE_BUFFER_OBJECT);
	const auto *pObject = static_cast<const CCommandBuffer::SCommand_CreateBufferObject *>(pCmd);
	ASSERT_NE(pCmd->m_pNext, nullptr);
	ASSERT_EQ(pCmd->m_pNext->m_Cmd, CCommandBuffer::CMD_CREATE_BUFFER_CONTAINER);
	const auto *pLayout = static_cast<const CCommandBuffer::SCommand_CreateBufferContainer *>(pCmd->m_pNext);
	EXPECT_EQ(pLayout->m_VertBufferBindingIndex, pObject->m_BufferIndex);
	EXPECT_EQ(pLayout->m_Stride, static_cast<int>(sizeof(GL_SVertex)));
	ASSERT_EQ(pLayout->m_AttrCount, 3u);
	ASSERT_NE(pLayout->m_pAttributes, nullptr);
	for(int i = 0; i < 3; ++i)
	{
		const auto &Attr = pLayout->m_pAttributes[i];
		EXPECT_EQ(Attr.m_DataTypeCount, i == 2 ? 4 : 2);
		EXPECT_EQ(Attr.m_Type, i == 2 ? GRAPHICS_TYPE_UNSIGNED_BYTE : GRAPHICS_TYPE_FLOAT);
		EXPECT_EQ(Attr.m_Normalized, i == 2);
		EXPECT_EQ(Attr.m_FuncType, 0u);
		EXPECT_EQ(reinterpret_cast<uintptr_t>(Attr.m_pOffset), i * 2 * sizeof(float));
	}
	Graphics.DeleteQuadContainer(Container);
}

TEST_F(CGraphicsFrontendTest, AdjacentTileLayersAndSingleLinesKeepVertexOrderAcrossFlushes)
{
	g_Config.m_GfxQuadAsTriangle = 0;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->Swap();
	m_pGraphics->WaitForIdle();
	for(int Layer : {3, 9})
	{
		const IGraphics::CQuadItem Tile(32 * Layer, 0, 32, 32);
		m_pGraphics->QuadsTex3DBegin();
		m_pGraphics->QuadsSetSubsetFree(0, 0, 1, 0, 1, 1, 0, 1, Layer);
		m_pGraphics->QuadsTex3DDrawTL(&Tile, 1);
		m_pGraphics->QuadsTex3DEnd();
	}
	for(int Y : {6, 12, 18})
	{
		const IGraphics::CLineItem Line(0, Y, 16, Y);
		m_pGraphics->LinesBegin();
		m_pGraphics->LinesDraw(&Line, 1);
		m_pGraphics->LinesEnd();
	}
	m_pGraphics->Swap();

	const auto *pBuffer = m_Probe.m_pSubmitted;
	ASSERT_NE(pBuffer, nullptr);
	ASSERT_NE(pBuffer->Head(), nullptr);
	ASSERT_EQ(pBuffer->Head()->m_Cmd, CCommandBuffer::CMD_RENDER_TEX3D);
	const auto *pTiles = static_cast<const CCommandBuffer::SCommand_RenderTex3D *>(pBuffer->Head());
	ASSERT_EQ(pTiles->m_PrimType, EPrimitiveType::QUADS);
	ASSERT_EQ(pTiles->m_PrimCount, 2u);
	ASSERT_NE(pTiles->m_pVertices, nullptr);
	for(int i = 0; i < 8; ++i)
	{
		const float Layer = i < 4 ? 3.0f : 9.0f;
		EXPECT_FLOAT_EQ(pTiles->m_pVertices[i].m_Tex.w, m_pGraphics->Uses2DTextureArrays() ? Layer : (Layer + 0.5f) / 256.0f);
	}
	ASSERT_NE(pTiles->m_pNext, nullptr);
	ASSERT_EQ(pTiles->m_pNext->m_Cmd, CCommandBuffer::CMD_RENDER);
	const auto *pLines = static_cast<const CCommandBuffer::SCommand_Render *>(pTiles->m_pNext);
	ASSERT_EQ(pLines->m_PrimType, EPrimitiveType::LINES);
	ASSERT_EQ(pLines->m_PrimCount, 3u);
	ASSERT_NE(pLines->m_pVertices, nullptr);
	EXPECT_EQ(pLines->m_pVertices[0].m_Pos, vec2(0, 6));
	EXPECT_EQ(pLines->m_pVertices[3].m_Pos, vec2(16, 12));
	EXPECT_EQ(pLines->m_pVertices[5].m_Pos, vec2(16, 18));
	EXPECT_EQ(pBuffer->m_RenderCallCount, 2u);
}

TEST_F(CGraphicsFrontendTest, ZeroRadiusRectanglesSubmitOnlyTheirVisibleQuads)
{
	g_Config.m_GfxQuadAsTriangle = 0;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->Swap();

	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	const ColorRGBA Color(1.0f, 0.5f, 0.0f, 0.75f);
	Graphics.DrawRect(10.0f, 20.0f, 80.0f, 40.0f, Color, IGraphics::CORNER_NONE, 0.0f);
	Graphics.DrawRect(100.0f, 20.0f, 80.0f, 40.0f, Color, IGraphics::CORNER_ALL, 0.0f);
	m_pGraphics->Swap();

	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
	unsigned Quads = 0;
	for(const auto *pCommand = m_Probe.m_pSubmitted->Head(); pCommand; pCommand = pCommand->m_pNext)
	{
		if(pCommand->m_Cmd != CCommandBuffer::CMD_RENDER)
			continue;
		const auto *pRender = static_cast<const CCommandBuffer::SCommand_Render *>(pCommand);
		ASSERT_EQ(pRender->m_PrimType, EPrimitiveType::QUADS);
		ASSERT_NE(pRender->m_pVertices, nullptr);
		for(unsigned i = 0; i < pRender->m_PrimCount; ++i)
		{
			ASSERT_LT(Quads, 2u);
			const auto *pQuad = pRender->m_pVertices + i * 4;
			const float Left = Quads == 0 ? 10.0f : 100.0f;
			EXPECT_EQ(pQuad[0].m_Pos, vec2(Left, 20.0f));
			EXPECT_EQ(pQuad[1].m_Pos, vec2(Left + 80.0f, 20.0f));
			EXPECT_EQ(pQuad[2].m_Pos, vec2(Left + 80.0f, 60.0f));
			EXPECT_EQ(pQuad[3].m_Pos, vec2(Left, 60.0f));
			for(int Vertex = 0; Vertex < 4; ++Vertex)
				EXPECT_EQ(pQuad[Vertex].m_Color, CCommandBuffer::SColor(255, 128, 0, 191));
			++Quads;
		}
	}
	EXPECT_EQ(Quads, 2u);
}

TEST_F(CGraphicsFrontendTest, HudCaptureMeasuresTheClippedDrawAndOnlyTransformsItsSubmittedCommands)
{
	g_Config.m_GfxQuadAsTriangle = 0;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->Swap();

	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	ASSERT_EQ(Graphics.ScreenWidth(), 800);
	ASSERT_EQ(Graphics.ScreenHeight(), 600);
	Graphics.MapScreen(10, 20, 410, 320);
	Graphics.TextureClear();
	const IGraphics::CQuadItem Item(50, 50, 280, 240);
	auto Draw = [&]() {
		Graphics.QuadsBegin();
		Graphics.QuadsDrawTL(&Item, 1);
		Graphics.QuadsEnd();
	};

	SGraphicsHudCapture Capture;
	Capture.m_Measure = true;
	Capture.m_Scale = 1.5f;
	Capture.m_Offset = vec2(-0.125f, 0.125f);
	Graphics.SetHudCapture(&Capture);
	Graphics.ClipEnable(200, 120, 320, 180);
	Draw();
	Graphics.SetHudCapture(nullptr);
	Graphics.ClipDisable();
	Draw();
	m_pGraphics->Swap();

	EXPECT_TRUE(Capture.Visible());
	EXPECT_EQ(Capture.m_Min, vec2(0.25f, 0.2f));
	EXPECT_EQ(Capture.m_Max, vec2(0.65f, 0.5f));
	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
	int Renders = 0;
	for(const auto *pCommand = m_Probe.m_pSubmitted->Head(); pCommand; pCommand = pCommand->m_pNext)
	{
		if(pCommand->m_Cmd != CCommandBuffer::CMD_RENDER)
			continue;
		const auto &State = static_cast<const CCommandBuffer::SCommand_Render *>(pCommand)->m_State;
		if(Renders++ == 0)
		{
			EXPECT_NEAR(State.m_ScreenTL.x, 43.33333f, 0.0001f);
			EXPECT_FLOAT_EQ(State.m_ScreenTL.y, -5.0f);
			EXPECT_FLOAT_EQ(State.m_ScreenBR.x, 310.0f);
			EXPECT_FLOAT_EQ(State.m_ScreenBR.y, 195.0f);
			EXPECT_TRUE(State.m_ClipEnable);
			EXPECT_EQ(State.m_ClipX, 200);
			EXPECT_EQ(State.m_ClipY, 75);
			EXPECT_EQ(State.m_ClipW, 480);
			EXPECT_EQ(State.m_ClipH, 270);
		}
		else
		{
			EXPECT_EQ(State.m_ScreenTL, vec2(10, 20));
			EXPECT_EQ(State.m_ScreenBR, vec2(410, 320));
			EXPECT_FALSE(State.m_ClipEnable);
		}
	}
	EXPECT_EQ(Renders, 2);
}

TEST_F(CGraphicsFrontendTest, DisabledTracyKeepsMapAndHudVerticesInOneBatch)
{
	g_Config.m_QmTracy = 0;
	g_Config.m_QmTracyGpuZones = 1;
	g_Config.m_GfxQuadAsTriangle = 0;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->Swap();

	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	const IGraphics::CQuadItem Left(10.0f, 20.0f, 5.0f, 5.0f);
	const IGraphics::CQuadItem Right(30.0f, 20.0f, 5.0f, 5.0f);
	Graphics.TextureClear();
	Graphics.QuadsBegin();
	Graphics.TracyGpuMarker("GpuZoneFgQuad", true);
	Graphics.QuadsDrawTL(&Left, 1);
	Graphics.TracyGpuMarker("GpuZoneFgQuad", false);
	Graphics.TracyGpuMarker("GpuZoneHud", true);
	Graphics.QuadsDrawTL(&Right, 1);
	Graphics.TracyGpuMarker("GpuZoneHud", false);
	Graphics.QuadsEnd();
	m_pGraphics->Swap();

	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
	int RenderCommands = 0;
	for(const auto *pCommand = m_Probe.m_pSubmitted->Head(); pCommand; pCommand = pCommand->m_pNext)
	{
		EXPECT_NE(pCommand->m_Cmd, CCommandBuffer::CMD_TRACY_GPU_MARKER);
		if(pCommand->m_Cmd != CCommandBuffer::CMD_RENDER)
			continue;
		++RenderCommands;
		const auto *pRender = static_cast<const CCommandBuffer::SCommand_Render *>(pCommand);
		ASSERT_EQ(pRender->m_PrimType, EPrimitiveType::QUADS);
		ASSERT_EQ(pRender->m_PrimCount, 2u);
		ASSERT_NE(pRender->m_pVertices, nullptr);
		EXPECT_FLOAT_EQ(pRender->m_pVertices[0].m_Pos.x, 10.0f);
		EXPECT_FLOAT_EQ(pRender->m_pVertices[4].m_Pos.x, 30.0f);
	}
	EXPECT_EQ(RenderCommands, 1);
}

TEST_F(CGraphicsFrontendTest, RoundedPanelReusesOnlyGeometryAndKeepsEachDrawIndependent)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	auto Target = Graphics.CreateRenderTarget(320, 240);
	auto Other = Graphics.CreateRenderTarget(320, 240);
	ASSERT_TRUE(Target.IsValid());
	ASSERT_TRUE(Other.IsValid());
	m_pGraphics->Swap();

	IGraphics::SRenderTargetDrawParams Panel;
	Panel.m_X = 8.0f;
	Panel.m_Y = 16.0f;
	Panel.m_W = 128.0f;
	Panel.m_H = 64.0f;
	Panel.m_Rounding = 16.0f;
	Panel.m_Corners = IGraphics::CORNER_ALL;
	Graphics.MapScreen(0, 0, 320, 240);
	Graphics.DrawRenderTarget(Target, Panel);
	Graphics.MapScreen(40, 20, 360, 260);
	Panel.m_Opaque = true;
	Graphics.DrawRenderTarget(Other, Panel);
	Panel.m_Alpha = 0.5f;
	Graphics.DrawRenderTarget(Other, Panel);
	Panel.m_U0 = 0.5f;
	Panel.m_V0 = 0.0f;
	Panel.m_V1 = 1.0f;
	Graphics.DrawRenderTarget(Other, Panel);
	Panel.m_Rounding = 8.0f;
	Graphics.DrawRenderTarget(Other, Panel);
	Panel.m_TopShade = 1.0f;
	Graphics.DrawRenderTarget(Other, Panel);
	// 同一批次绘制更多面板，之前的指令仍须拥有各自的顶点数据。
	Panel.m_TopShade = 0.0f;
	for(int i = 0; i < 24; ++i)
	{
		Panel.m_X += 1.0f;
		Graphics.DrawRenderTarget(Target, Panel);
	}
	m_pGraphics->Swap();

	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
	std::vector<const CCommandBuffer::SCommand_RenderTarget_Draw *> vpDraws;
	for(const auto *pCmd = m_Probe.m_pSubmitted->Head(); pCmd; pCmd = pCmd->m_pNext)
	{
		if(pCmd->m_Cmd == CCommandBuffer::CMD_RENDER_TARGET_DRAW)
		{
			const auto *pDraw = static_cast<const CCommandBuffer::SCommand_RenderTarget_Draw *>(pCmd);
			ASSERT_NE(pDraw->m_pVertices, nullptr);
			ASSERT_GT(pDraw->m_PrimCount, 1u);
			vpDraws.push_back(pDraw);
		}
	}
	ASSERT_EQ(vpDraws.size(), 30u);
	EXPECT_EQ(vpDraws[0]->m_TargetId, Target.Id());
	EXPECT_EQ(vpDraws[1]->m_TargetId, Other.Id());
	EXPECT_NE(vpDraws[0]->m_State.m_BlendMode, vpDraws[1]->m_State.m_BlendMode);
	EXPECT_EQ(vpDraws[0]->m_State.m_ScreenTL, vec2(0, 0));
	EXPECT_EQ(vpDraws[1]->m_State.m_ScreenTL, vec2(40, 20));
	ASSERT_EQ(vpDraws[0]->m_PrimCount, vpDraws[1]->m_PrimCount);
	for(unsigned i = 0; i < vpDraws[0]->m_PrimCount * 4; ++i)
	{
		const auto &First = vpDraws[0]->m_pVertices[i];
		const auto &Second = vpDraws[1]->m_pVertices[i];
		ASSERT_EQ(First.m_Pos, Second.m_Pos);
		ASSERT_EQ(First.m_Tex, Second.m_Tex);
		ASSERT_EQ(First.m_Color, Second.m_Color);
	}
	EXPECT_EQ(vpDraws[0]->m_pVertices[0].m_Pos, vec2(24, 32));
	EXPECT_EQ(vpDraws[0]->m_pVertices[0].m_Tex, vec2(0.125f, 0.75f));
	EXPECT_EQ(vpDraws[0]->m_pVertices[0].m_Color.a, 255);
	EXPECT_EQ(vpDraws[2]->m_pVertices[0].m_Color.a, 128);
	EXPECT_EQ(vpDraws[3]->m_pVertices[0].m_Tex, vec2(0.5625f, 0.25f));
	EXPECT_EQ(vpDraws[4]->m_pVertices[0].m_Pos, vec2(16, 24));
	EXPECT_LT(vpDraws[5]->m_pVertices[0].m_Color.r, 255);
	EXPECT_EQ(vpDraws.back()->m_pVertices[0].m_Pos, vec2(40, 24));
	Graphics.DestroyRenderTarget(&Other);
	Graphics.DestroyRenderTarget(&Target);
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
	ASSERT_TRUE(Graphics.BeginVideoFrame(1600, 1200, 1));

	m_pGraphics->Swap();

	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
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
	screenshot_save::COwnedImage Atlas(MakePixel());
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

TEST_F(CGraphicsFrontendTest, PackedQuadsMatchFreeformCornersAndLeaveFollowingDrawStateIntact)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->Swap();
	const IGraphics::CFreeformItem Item({1, 2}, {12, 3}, {4, 13}, {15, 16});
	const IGraphics::CColorVertex aColors[] = {
		{0, 1.2f, -0.5f, 0.5f, 1.0f},
		{1, 1.0f, 0.0f, 1.0f, 0.0f},
		{2, 0.0f, 0.5f, 1.0f, 0.75f},
		{3, 0.5f, 1.0f, 0.0f, 0.25f}};
	const IGraphics::TQuadVertices Quad = {{
		{{1, 2}, {0, 0}, {255, 0, 128, 255}},
		{{12, 3}, {1, 0}, {255, 0, 255, 0}},
		{{15, 16}, {0, 1}, {128, 255, 0, 64}},
		{{4, 13}, {1, 1}, {0, 128, 255, 191}},
	}};
	for(const int Triangles : {0, 1})
	{
		g_Config.m_GfxQuadAsTriangle = Triangles;
		m_pGraphics->QuadsBegin();
		m_pGraphics->SetColorVertex(aColors, std::size(aColors));
		m_pGraphics->QuadsDrawFreeform(&Item, 1);
		m_pGraphics->SetColor(ColorRGBA(0.0f, 1.0f, 0.0f, 0.5f));
		m_pGraphics->QuadsSetSubset(0.1f, 0.2f, 0.3f, 0.4f);
		m_pGraphics->QuadsDrawVertices({});
		m_pGraphics->QuadsDrawVertices({&Quad, 1});
		m_pGraphics->QuadsDrawFreeform(&Item, 1);
		m_pGraphics->QuadsEnd();
		m_pGraphics->Swap();

		ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
		int Renders = 0;
		for(const auto *pCmd = m_Probe.m_pSubmitted->Head(); pCmd; pCmd = pCmd->m_pNext)
		{
			if(pCmd->m_Cmd != CCommandBuffer::CMD_RENDER)
				continue;
			++Renders;
			const auto *pRender = static_cast<const CCommandBuffer::SCommand_Render *>(pCmd);
			ASSERT_EQ(pRender->m_PrimType, Triangles ? EPrimitiveType::TRIANGLES : EPrimitiveType::QUADS);
			ASSERT_EQ(pRender->m_PrimCount, Triangles ? 6u : 3u);
			const int Count = Triangles ? 6 : 4;
			const auto *pVertices = pRender->m_pVertices;
			ASSERT_NE(pVertices, nullptr);
			for(int i = 0; i < Count; ++i)
			{
				EXPECT_EQ(pVertices[i].m_Pos, pVertices[Count + i].m_Pos);
				EXPECT_EQ(pVertices[i].m_Tex, pVertices[Count + i].m_Tex);
				EXPECT_EQ(pVertices[i].m_Color, pVertices[Count + i].m_Color);
				EXPECT_EQ(pVertices[2 * Count + i].m_Color, GL_SColor(0, 255, 0, 128));
			}
			EXPECT_EQ(pVertices[2 * Count].m_Tex, vec2(0.1f, 0.2f));
		}
		EXPECT_EQ(Renders, 1);
	}
}

TEST(QmTeeTrailColors, MatchesGraphicsAtEveryByteRoundingBoundary)
{
	qm_tee_trail::SQuad Quad{};
	for(int i = 0; i < 255; ++i)
	{
		const float Mid = (static_cast<float>(i) + 0.5f) / 255.0f;
		const float Below = std::nextafter(Mid, 0.0f);
		const float Above = std::nextafter(Mid, 1.0f);
		Quad.m_aColor[0] = ColorRGBA(Below, Mid, Above, 1.0f);
		Quad.m_aColor[1] = ColorRGBA(Mid, Above, -1.0f, Below);
		Quad.m_aColor[2] = ColorRGBA(Above, 0.0f, Below, Mid);
		Quad.m_aColor[3] = ColorRGBA(2.0f, Below, Mid, Above);
		const auto aColors = qm_tee_trail::NormalizeQuadColors(Quad);
		for(size_t j = 0; j < aColors.size(); ++j)
			EXPECT_EQ(aColors[j], IGraphics::NormalizeColor(Quad.m_aColor[j])) << i << " / " << j;
	}
}

TEST_F(CGraphicsFrontendTest, TeeTrailsPreserveCornersAndBlendOrderAcrossPackedBatches)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->Swap();
	std::vector<qm_tee_trail::SQuad> vFrame(103);
	for(size_t i = 0; i < vFrame.size(); ++i)
	{
		const float X = static_cast<float>(i) * 10;
		vFrame[i] = {
			{{X, 1}, {X + 7, 2}, {X + 8, 6}, {X + 1, 5}},
			{{1, 0, 0, 1}, {0, 1, 0, 0.5f}, {0, 0, 1, 0.25f}, {1, 1, 0, 0.75f}},
			(i >= 49 && i < 101) || i == 102};
	}
	const GL_SColor aColors[] = {{255, 0, 0, 255}, {0, 255, 0, 128}, {255, 255, 0, 191}, {0, 0, 255, 64}};
	const vec2 aTex[] = {{0, 0}, {1, 0}, {0, 1}, {1, 1}};
	const int aTriangles[] = {0, 1, 2, 0, 2, 3};
	for(const int Triangles : {0, 1})
	{
		g_Config.m_GfxQuadAsTriangle = Triangles;
		qm_tee_trail::DrawFrame(*m_pGraphics, vFrame);
		// 最后一层使用加法混合，后续普通绘制必须恢复默认状态。
		m_pGraphics->QuadsBegin();
		const IGraphics::CQuadItem Next(0, 0, 2, 2);
		m_pGraphics->QuadsDrawTL(&Next, 1);
		m_pGraphics->QuadsEnd();
		m_pGraphics->Swap();

		ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
		size_t QuadIndex = 0;
		for(const auto *pCmd = m_Probe.m_pSubmitted->Head(); pCmd; pCmd = pCmd->m_pNext)
		{
			if(pCmd->m_Cmd != CCommandBuffer::CMD_RENDER)
				continue;
			const auto *pRender = static_cast<const CCommandBuffer::SCommand_Render *>(pCmd);
			ASSERT_EQ(pRender->m_PrimType, Triangles ? EPrimitiveType::TRIANGLES : EPrimitiveType::QUADS);
			ASSERT_NE(pRender->m_pVertices, nullptr);
			const auto *pVertex = pRender->m_pVertices;
			const unsigned PrimPerQuad = Triangles ? 2 : 1;
			ASSERT_EQ(pRender->m_PrimCount % PrimPerQuad, 0u);
			for(unsigned i = 0; i < pRender->m_PrimCount; i += PrimPerQuad, ++QuadIndex)
			{
				ASSERT_LE(QuadIndex, vFrame.size());
				if(QuadIndex == vFrame.size())
				{
					EXPECT_EQ(pRender->m_State.m_BlendMode, EBlendMode::ALPHA);
					EXPECT_EQ(pVertex->m_Color, GL_SColor(255, 255, 255, 255));
					continue;
				}
				const auto &Quad = vFrame[QuadIndex];
				EXPECT_EQ(pRender->m_State.m_BlendMode, Quad.m_Additive ? EBlendMode::ADDITIVE : EBlendMode::ALPHA);
				for(int j = 0; j < (Triangles ? 6 : 4); ++j, ++pVertex)
				{
					const int Corner = Triangles ? aTriangles[j] : j;
					EXPECT_EQ(pVertex->m_Pos, Quad.m_aPos[Corner]);
					EXPECT_EQ(pVertex->m_Tex, aTex[Corner]);
					EXPECT_EQ(pVertex->m_Color, aColors[Corner]);
				}
			}
		}
		EXPECT_EQ(QuadIndex, vFrame.size() + 1);
	}
}

TEST_F(CGraphicsFrontendTest, PackedQuadsSurviveVertexBufferRolloverAfterAnImmediateDraw)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->Swap();
	for(const int Triangles : {0, 1})
	{
		g_Config.m_GfxQuadAsTriangle = Triangles;
		const size_t VerticesPerQuad = Triangles ? 6 : 4;
		std::vector<IGraphics::TQuadVertices> vQuads(CCommandBuffer::MAX_VERTICES / VerticesPerQuad + 11);
		for(size_t i = 0; i < vQuads.size(); ++i)
		{
			for(auto &Vertex : vQuads[i])
				Vertex.m_Pos.x = static_cast<float>(i);
		}
		const IGraphics::CQuadItem Prefix(-1, 2, 4, 3);
		m_pGraphics->QuadsBegin();
		m_pGraphics->QuadsDrawTL(&Prefix, 1);
		m_pGraphics->QuadsDrawVertices(vQuads);
		m_pGraphics->QuadsEnd();
		m_pGraphics->Swap();

		ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
		size_t Seen = 0;
		for(const auto *pCmd = m_Probe.m_pSubmitted->Head(); pCmd; pCmd = pCmd->m_pNext)
		{
			if(pCmd->m_Cmd != CCommandBuffer::CMD_RENDER)
				continue;
			const auto *pRender = static_cast<const CCommandBuffer::SCommand_Render *>(pCmd);
			ASSERT_EQ(pRender->m_PrimType, Triangles ? EPrimitiveType::TRIANGLES : EPrimitiveType::QUADS);
			ASSERT_NE(pRender->m_pVertices, nullptr);
			const size_t Count = pRender->m_PrimCount * (Triangles ? 3 : 4);
			ASSERT_EQ(Count % VerticesPerQuad, 0u);
			for(size_t i = 0; i < Count; ++i, ++Seen)
			{
				if(Seen == 0)
					EXPECT_EQ(pRender->m_pVertices[i].m_Pos, vec2(-1, 2));
				if(Seen >= VerticesPerQuad)
					ASSERT_FLOAT_EQ(pRender->m_pVertices[i].m_Pos.x, static_cast<float>(Seen / VerticesPerQuad - 1));
			}
		}
		EXPECT_EQ(Seen, (vQuads.size() + 1) * VerticesPerQuad);
	}
}

TEST_F(CGraphicsFrontendTest, MirroredSpriteMeasuresItsOwnProjectionWithoutChangingTheNextDraw)
{
	m_Probe.m_HasQuadContainers = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	Graphics.MapScreen(0, 0, 128, 128);
	Graphics.SetColor(1, 1, 1, 1);
	Graphics.QuadsSetSubset(0, 0, 1, 1);
	int Container = Graphics.CreateQuadContainer();
	const IGraphics::CQuadItem Item(-4, -2, 8, 4);
	ASSERT_EQ(Graphics.QuadContainerAddQuads(Container, &Item, 1), 0);
	m_pGraphics->Swap();

	SGraphicsHudCapture Capture;
	Capture.m_Measure = true;
	Capture.m_Scale = 2;
	Graphics.SetHudCapture(&Capture);
	Graphics.RenderQuadContainerAsSprite(Container, 0, 48, 32, -2, 4);
	Graphics.SetHudCapture(nullptr);
	EXPECT_EQ(Capture.m_Min, vec2(40.0f / 128, 24.0f / 128));
	EXPECT_EQ(Capture.m_Max, vec2(56.0f / 128, 40.0f / 128));
	EXPECT_EQ(Graphics.GetScreen().m_TopLeft, vec2(0, 0));
	EXPECT_EQ(Graphics.GetScreen().m_BottomRight, vec2(128, 128));
	Graphics.RenderQuadContainer(Container, 0, 1, false);
	m_pGraphics->Swap();

	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
	const auto *pCmd = m_Probe.m_pSubmitted->Head();
	ASSERT_NE(pCmd, nullptr);
	ASSERT_EQ(pCmd->m_Cmd, CCommandBuffer::CMD_RENDER_QUAD_CONTAINER_EX);
	const auto &Sprite = static_cast<const CCommandBuffer::SCommand_RenderQuadContainerEx *>(pCmd)->m_State;
	EXPECT_EQ(Sprite.m_ScreenTL, vec2(24, -8));
	EXPECT_EQ(Sprite.m_ScreenBR, vec2(-8, 8));
	EXPECT_EQ(Sprite.m_WrapMode, EWrapMode::CLAMP);
	pCmd = pCmd->m_pNext;
	ASSERT_NE(pCmd, nullptr);
	ASSERT_EQ(pCmd->m_Cmd, CCommandBuffer::CMD_RENDER_QUAD_CONTAINER);
	const auto &Next = static_cast<const CCommandBuffer::SCommand_RenderQuadContainer *>(pCmd)->m_State;
	EXPECT_EQ(Next.m_ScreenTL, vec2(0, 0));
	EXPECT_EQ(Next.m_ScreenBR, vec2(128, 128));
	EXPECT_EQ(Next.m_WrapMode, EWrapMode::REPEAT);
	Graphics.DeleteQuadContainer(Container);
}

TEST_F(CGraphicsFrontendTest, BufferedSpritesMeasureRadiansAroundTheSelectedQuad)
{
	m_Probe.m_HasQuadContainers = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	screenshot_save::COwnedImage Image(MakePixel());
	ASSERT_NE(Image.Image().m_pData, nullptr);
	auto Texture = Graphics.LoadTextureRaw(Image.Image(), 0);
	ASSERT_TRUE(Texture.IsValid());
	Graphics.TextureSet(Texture);
	Graphics.MapScreen(0, 0, 128, 128);
	Graphics.SetColor(1, 1, 1, 1);
	Graphics.QuadsSetSubset(0, 0, 1, 1);
	Graphics.QuadsSetRotation(0);
	int Container = Graphics.CreateQuadContainer();
	const IGraphics::CQuadItem aItems[] = {{-1, -1, 2, 2}, {2, 4, 8, 4}};
	ASSERT_EQ(Graphics.QuadContainerAddQuads(Container, aItems, 2), 0);
	m_pGraphics->Swap();

	// 第二个图块绕 (6, 6) 转四分之一圈后，局部范围为 (4, 2) 到 (8, 10)。
	SGraphicsHudCapture Single;
	Single.m_Measure = true;
	Graphics.SetHudCapture(&Single);
	Graphics.QuadsSetRotation(pi / 2);
	Graphics.RenderQuadContainerAsSprite(Container, 1, 10, 20, 2, 2);
	Graphics.SetHudCapture(nullptr);
	EXPECT_NEAR(Single.m_Min.x * 128, 18, 0.0001f);
	EXPECT_NEAR(Single.m_Min.y * 128, 24, 0.0001f);
	EXPECT_NEAR(Single.m_Max.x * 128, 26, 0.0001f);
	EXPECT_NEAR(Single.m_Max.y * 128, 40, 0.0001f);

	SGraphicsHudCapture Multiple;
	Multiple.m_Measure = true;
	IGraphics::SRenderSpriteInfo aSprites[] = {{{10, 20}, 2, pi / 2}, {{60, 60}, -1, pi / 2}, {{25, 74}, 1, 0}};
	Graphics.SetHudCapture(&Multiple);
	Graphics.RenderQuadContainerAsSpriteMultiple(Container, 1, 3, aSprites);
	Graphics.SetHudCapture(nullptr);
	EXPECT_NEAR(Multiple.m_Min.x * 128, 18, 0.0001f);
	EXPECT_NEAR(Multiple.m_Min.y * 128, 24, 0.0001f);
	EXPECT_NEAR(Multiple.m_Max.x * 128, 56, 0.0001f);
	EXPECT_NEAR(Multiple.m_Max.y * 128, 82, 0.0001f);

	m_pGraphics->Swap();
	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
	const auto *pCmd = m_Probe.m_pSubmitted->Head();
	ASSERT_NE(pCmd, nullptr);
	ASSERT_EQ(pCmd->m_Cmd, CCommandBuffer::CMD_RENDER_QUAD_CONTAINER_EX);
	EXPECT_EQ(static_cast<const CCommandBuffer::SCommand_RenderQuadContainerEx *>(pCmd)->m_Center, vec2(6, 6));
	pCmd = pCmd->m_pNext;
	ASSERT_NE(pCmd, nullptr);
	ASSERT_EQ(pCmd->m_Cmd, CCommandBuffer::CMD_RENDER_QUAD_CONTAINER_SPRITE_MULTIPLE);
	const auto *pBatch = static_cast<const CCommandBuffer::SCommand_RenderQuadContainerAsSpriteMultiple *>(pCmd);
	EXPECT_EQ(pBatch->m_Center, vec2(6, 6));
	EXPECT_EQ(pBatch->m_State.m_Texture, Texture.Id());
	EXPECT_EQ(pBatch->m_DrawCount, 3u);
	Graphics.TextureClear();
	Graphics.UnloadTexture(&Texture);
	Graphics.DeleteQuadContainer(Container);
}

TEST_F(CGraphicsFrontendTest, BufferedSpritesWithoutTextureKeepTransformsAndRestoreRotation)
{
	m_Probe.m_HasQuadContainers = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	Graphics.MapScreen(0, 0, 128, 128);
	Graphics.SetColor(1, 1, 1, 1);
	Graphics.QuadsSetSubset(0, 0, 1, 1);
	int Container = Graphics.CreateQuadContainer();
	const IGraphics::CQuadItem Item(-4, -2, 8, 4);
	ASSERT_EQ(Graphics.QuadContainerAddQuads(Container, &Item, 1), 0);
	m_pGraphics->Swap();

	// 启动时激光预览可能先于滑轮贴图就绪。零缩放实例不产生可见图元。
	Graphics.TextureClear();
	Graphics.QuadsSetRotation(0.25f);
	IGraphics::SRenderSpriteInfo aSprites[] = {
		{{16, 24}, 1, 0}, {{20, 20}, 0, 1}, {{48, 64}, -2, pi / 2}};
	Graphics.RenderQuadContainerAsSpriteMultiple(Container, 0, 3, aSprites);
	Graphics.RenderQuadContainerAsSprite(Container, 0, 0, 0);
	m_pGraphics->Swap();

	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
	const auto *pCmd = m_Probe.m_pSubmitted->Head();
	const vec2 aOrigins[] = {{-16, -24}, {24, 32}, {0, 0}};
	const float aAngles[] = {0, pi / 2, 0.25f};
	for(size_t i = 0; i < std::size(aOrigins); ++i)
	{
		ASSERT_NE(pCmd, nullptr);
		ASSERT_EQ(pCmd->m_Cmd, CCommandBuffer::CMD_RENDER_QUAD_CONTAINER_EX);
		const auto *pDraw = static_cast<const CCommandBuffer::SCommand_RenderQuadContainerEx *>(pCmd);
		EXPECT_EQ(pDraw->m_State.m_Texture, -1);
		EXPECT_EQ(pDraw->m_State.m_ScreenTL, aOrigins[i]);
		EXPECT_EQ(pDraw->m_Rotation, aAngles[i]);
		pCmd = pCmd->m_pNext;
	}
	ASSERT_NE(pCmd, nullptr);
	EXPECT_EQ(pCmd->m_Cmd, CCommandBuffer::CMD_SWAP);
	Graphics.DeleteQuadContainer(Container);
}

TEST_F(CGraphicsFrontendTest, UnbufferedSpriteBatchMatchesIndividualRotatedDrawsInBothPrimitiveModes)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	ASSERT_FALSE(Graphics.IsQuadContainerBufferingEnabled());
	Graphics.MapScreen(0, 0, 128, 128);
	Graphics.SetColor(1, 1, 1, 1);
	Graphics.QuadsSetSubset(0.25f, 0.5f, 0.75f, 1.0f);
	int Container = Graphics.CreateQuadContainer();
	const IGraphics::CQuadItem aItems[] = {{0, 0, 2, 3}, {-4, -2, 8, 4}};
	ASSERT_EQ(Graphics.QuadContainerAddQuads(Container, aItems, 2), 0);
	IGraphics::SRenderSpriteInfo aSprites[] = {
		{{12, 30}, 1, 0},
		{{40, 50}, -2, 1.5f},
		{{45, 59}, -2, 1.5f},
		{{50, 64}, 0.5f, 1.5f},
		{{75, 60}, 0.5f, -0.25f},
		{{79, 41}, 0.5f, -0.25f}};
	Graphics.SetColor(0.2f, 0.4f, 0.6f, 0.5f);
	m_pGraphics->Swap();
	const auto ReadVertices = [&]() {
		std::vector<GL_SVertex> vResult;
		m_pGraphics->Swap();
		if(!m_Probe.m_pSubmitted)
			return vResult;
		for(const auto *pCmd = m_Probe.m_pSubmitted->Head(); pCmd; pCmd = pCmd->m_pNext)
		{
			if(pCmd->m_Cmd != CCommandBuffer::CMD_RENDER)
				continue;
			const auto *pRender = static_cast<const CCommandBuffer::SCommand_Render *>(pCmd);
			const size_t Count = pRender->m_PrimCount * (pRender->m_PrimType == EPrimitiveType::QUADS ? 4 : 3);
			vResult.insert(vResult.end(), pRender->m_pVertices, pRender->m_pVertices + Count);
		}
		return vResult;
	};
	for(int Triangles : {0, 1})
	{
		g_Config.m_GfxQuadAsTriangle = Triangles;
		for(const auto &Sprite : aSprites)
		{
			Graphics.QuadsSetRotation(Sprite.m_Rotation);
			Graphics.RenderQuadContainerAsSprite(Container, 1, Sprite.m_Pos.x, Sprite.m_Pos.y, Sprite.m_Scale, Sprite.m_Scale);
		}
		const auto vExpected = ReadVertices();
		ASSERT_EQ(vExpected.size(), std::size(aSprites) * (Triangles ? 6u : 4u));
		Graphics.RenderQuadContainerAsSpriteMultiple(Container, 1, static_cast<int>(std::size(aSprites)), aSprites);
		const auto vActual = ReadVertices();
		ASSERT_EQ(vActual.size(), vExpected.size());
		for(size_t i = 0; i < vExpected.size(); ++i)
		{
			EXPECT_EQ(vActual[i].m_Pos, vExpected[i].m_Pos);
			EXPECT_EQ(vActual[i].m_Tex, vExpected[i].m_Tex);
			EXPECT_EQ(vActual[i].m_Color, vExpected[i].m_Color);
		}
	}
	Graphics.DeleteQuadContainer(Container);
}

TEST_F(CGraphicsFrontendTest, UnbufferedSpriteBatchContinuesAtTheNextWholeQuad)
{
	g_Config.m_GfxQuadAsTriangle = 1;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	Graphics.SetColor(1, 1, 1, 1);
	Graphics.QuadsSetSubset(0, 0, 1, 1);
	int Container = Graphics.CreateQuadContainer();
	const IGraphics::CQuadItem Item(0, 0, 4, 4);
	ASSERT_EQ(Graphics.QuadContainerAddQuads(Container, &Item, 1), 0);
	// 同一组精灵跨越顶点上限和实际命令数据缓冲的边界。
	constexpr int Count = CMD_BUFFER_DATA_BUFFER_SIZE / (6 * sizeof(GL_SVertex)) + 3;
	std::vector<IGraphics::SRenderSpriteInfo> vSprites(Count);
	for(int i = 0; i < Count; ++i)
		vSprites[i] = {vec2(static_cast<float>(i), 12), 1, 0};
	m_pGraphics->Swap();
	m_pGraphics->WaitForIdle();
	Graphics.RenderQuadContainerAsSpriteMultiple(Container, 0, Count, vSprites.data());
	unsigned int Seen = 0;
	const auto CheckSubmitted = [&]()
	{
		ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
		for(const auto *pCmd = m_Probe.m_pSubmitted->Head(); pCmd; pCmd = pCmd->m_pNext)
		{
			if(pCmd->m_Cmd != CCommandBuffer::CMD_RENDER)
				continue;
			const auto *pRender = static_cast<const CCommandBuffer::SCommand_Render *>(pCmd);
			ASSERT_EQ(pRender->m_PrimType, EPrimitiveType::TRIANGLES);
			ASSERT_EQ(pRender->m_PrimCount % 2, 0u);
			ASSERT_LE(pRender->m_PrimCount, CCommandBuffer::MAX_VERTICES / 3u);
			for(unsigned int n = 0; n < pRender->m_PrimCount / 2; ++n)
			{
				ASSERT_LT(Seen, vSprites.size());
				ASSERT_EQ(pRender->m_pVertices[n * 6].m_Pos, vSprites[Seen].m_Pos);
				++Seen;
			}
		}
	};
	CheckSubmitted();
	ASSERT_GT(Seen, 0u);
	ASSERT_LT(Seen, static_cast<unsigned int>(Count));
	m_pGraphics->Swap();
	CheckSubmitted();
	EXPECT_EQ(Seen, static_cast<unsigned int>(Count));
	Graphics.DeleteQuadContainer(Container);
}

TEST_F(CGraphicsFrontendTest, BackendQuadExpansionKeepsFourVerticesPerUnbufferedSprite)
{
	g_Config.m_GfxQuadAsTriangle = 1;
	m_Probe.m_UseTrianglesAsQuad = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	Graphics.SetColor(1, 1, 1, 1);
	Graphics.QuadsSetRotation(0);
	Graphics.QuadsSetSubset(0, 0, 1, 1);
	int Container = Graphics.CreateQuadContainer();
	const IGraphics::CQuadItem aItems[] = {{0, 0, 4, 4}, {4, 0, 4, 4}};
	ASSERT_EQ(Graphics.QuadContainerAddQuads(Container, aItems, 2), 0);
	m_pGraphics->Swap();

	Graphics.RenderQuadContainer(Container, 0, 2, true);
	Graphics.RenderQuadContainerAsSprite(Container, 1, 4, 0, 1, 1);
	IGraphics::SRenderSpriteInfo aSprites[] = {{{12, 0}, 1, 0}, {{16, 0}, 1, 0}};
	Graphics.RenderQuadContainerAsSpriteMultiple(Container, 0, 2, aSprites);
	m_pGraphics->Swap();
	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
	const auto *pCmd = m_Probe.m_pSubmitted->Head();
	ASSERT_NE(pCmd, nullptr);
	ASSERT_EQ(pCmd->m_Cmd, CCommandBuffer::CMD_RENDER);
	const auto *pRender = static_cast<const CCommandBuffer::SCommand_Render *>(pCmd);
	ASSERT_EQ(pRender->m_PrimType, EPrimitiveType::QUADS);
	ASSERT_EQ(pRender->m_PrimCount, 5u);
	ASSERT_NE(pRender->m_pVertices, nullptr);
	for(int i = 0; i < 5; ++i)
	{
		EXPECT_EQ(pRender->m_pVertices[i * 4].m_Pos, vec2(i * 4, 0));
		EXPECT_EQ(pRender->m_pVertices[i * 4 + 3].m_Pos, vec2(i * 4, 4));
	}
	Graphics.DeleteQuadContainer(Container);
}

TEST_F(CGraphicsFrontendTest, UnbufferedSpritesOnOppositeSidesDoNotEnlargeHudCapture)
{
	g_Config.m_GfxQuadAsTriangle = 0;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	Graphics.MapScreen(0, 0, 100, 100);
	Graphics.SetColor(1, 1, 1, 1);
	Graphics.QuadsSetSubset(0, 0, 1, 1);
	int Container = Graphics.CreateQuadContainer();
	const IGraphics::CQuadItem Item(-4, -2, 8, 4);
	ASSERT_EQ(Graphics.QuadContainerAddQuads(Container, &Item, 1), 0);
	IGraphics::SRenderSpriteInfo aSprites[] = {{{-10, 50}, 1, 0}, {{110, 50}, 1, 0}};
	SGraphicsHudCapture Capture;
	Capture.m_Measure = true;
	Graphics.SetHudCapture(&Capture);
	Graphics.RenderQuadContainerAsSpriteMultiple(Container, 0, 2, aSprites);
	Graphics.SetHudCapture(nullptr);
	EXPECT_FALSE(Capture.Visible());
	Graphics.DeleteQuadContainer(Container);
}

TEST_F(CGraphicsFrontendTest, TileLayerCommandsOwnSingleAndDisjointRangesAfterTheSourceChanges)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	const ColorRGBA Color(0.2f, 0.4f, 0.6f, 0.8f);
	STileLayerDrawRange aRanges[] = {{7, 3}, {51, 5}, {89, 2}};
	m_pGraphics->MapScreen(10, 20, 300, 400);
	m_pGraphics->RenderTileLayer(1, Color, {}, true);
	m_pGraphics->RenderTileLayer(2, Color, {aRanges, 1}, false);
	m_pGraphics->MapScreen(30, 40, 500, 600);
	m_pGraphics->RenderTileLayer(3, Color, aRanges, true);
	for(auto &Range : aRanges)
		Range = {};
	m_pGraphics->Swap();

	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
	std::vector<const CCommandBuffer::SCommand_RenderTileLayer *> vpDraws;
	for(const auto *pCmd = m_Probe.m_pSubmitted->Head(); pCmd; pCmd = pCmd->m_pNext)
		if(pCmd->m_Cmd == CCommandBuffer::CMD_RENDER_TILE_LAYER)
			vpDraws.push_back(static_cast<const CCommandBuffer::SCommand_RenderTileLayer *>(pCmd));
	ASSERT_EQ(vpDraws.size(), 2u);
	EXPECT_FALSE(vpDraws[0]->m_Repeated);
	EXPECT_EQ(vpDraws[0]->m_BufferContainerIndex, 2);
	EXPECT_EQ(vpDraws[0]->m_State.m_ScreenTL, vec2(10, 20));
	const auto Single = vpDraws[0]->Ranges();
	ASSERT_EQ(Single.size(), 1u);
	EXPECT_EQ(Single[0].FirstIndex(), 42u);
	EXPECT_EQ(Single[0].IndexCount(), 18u);
	EXPECT_TRUE(vpDraws[1]->m_Repeated);
	EXPECT_EQ(vpDraws[1]->m_BufferContainerIndex, 3);
	EXPECT_EQ(vpDraws[1]->m_State.m_ScreenTL, vec2(30, 40));
	EXPECT_EQ(vpDraws[1]->m_Color, Color);
	const auto Multiple = vpDraws[1]->Ranges();
	ASSERT_EQ(Multiple.size(), 3u);
	EXPECT_EQ(Multiple[0].m_FirstQuad, 7u);
	EXPECT_EQ(Multiple[1].IndexBufferByteOffset(), 51u * 6 * sizeof(uint32_t));
	EXPECT_EQ(Multiple[1].IndexCount(), 30u);
	EXPECT_EQ(Multiple[2].m_FirstQuad, 89u);
	EXPECT_EQ(Multiple[2].m_QuadCount, 2u);
}

TEST_F(CGraphicsFrontendTest, TileLayerSpanningTwoDataBuffersKeepsBothEndsInOrder)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	constexpr size_t BatchSize = CMD_BUFFER_DATA_BUFFER_SIZE / sizeof(STileLayerDrawRange);
	std::vector<STileLayerDrawRange> vRanges(BatchSize + 2);
	for(size_t i = 0; i < vRanges.size(); ++i)
		vRanges[i] = {static_cast<uint32_t>(i * 2), 1};
	m_pGraphics->RenderTileLayer(3, ColorRGBA(1, 1, 1, 1), vRanges, true);

	const auto SubmittedRanges = [&]() -> std::span<const STileLayerDrawRange> {
		if(m_Probe.m_pSubmitted)
			for(const auto *pCmd = m_Probe.m_pSubmitted->Head(); pCmd; pCmd = pCmd->m_pNext)
				if(pCmd->m_Cmd == CCommandBuffer::CMD_RENDER_TILE_LAYER)
					return static_cast<const CCommandBuffer::SCommand_RenderTileLayer *>(pCmd)->Ranges();
		return {};
	};
	const auto First = SubmittedRanges();
	ASSERT_EQ(First.size(), BatchSize);
	EXPECT_EQ(First.front().m_FirstQuad, 0u);
	EXPECT_EQ(First.back().m_FirstQuad, (BatchSize - 1) * 2);
	m_pGraphics->Swap();
	const auto Last = SubmittedRanges();
	ASSERT_EQ(Last.size(), 2u);
	EXPECT_EQ(Last.front().m_FirstQuad, BatchSize * 2);
	EXPECT_EQ(Last.back().m_FirstQuad, (BatchSize + 1) * 2);
}

TEST_F(CGraphicsFrontendTest, OversizedProceduralEntityBatchPreservesQuadOrderAcrossCommands)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	constexpr int MaxQuads = CCommandBuffer::MAX_VERTICES / 4;
	constexpr int TotalQuads = MaxQuads + 17;
	std::vector<GL_SVertex> vVertices(TotalQuads * 4);
	for(size_t Index = 0; Index < vVertices.size(); ++Index)
		vVertices[Index].m_Pos.x = static_cast<float>(Index);
	IGraphics::SProceduralEntityBatchParams Params{};
	Params.m_Params0.x = 42.0f;
	m_pGraphics->RenderProceduralEntityBatch(Params, vVertices.data(), TotalQuads);
	m_pGraphics->Swap();

	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
	size_t SeenVertices = 0;
	int SeenCommands = 0;
	for(const auto *pCommand = m_Probe.m_pSubmitted->Head(); pCommand != nullptr; pCommand = pCommand->m_pNext)
	{
		if(pCommand->m_Cmd != CCommandBuffer::CMD_RENDER_PROCEDURAL_ENTITY_BATCH)
			continue;
		const auto *pBatch = static_cast<const CCommandBuffer::SCommand_RenderProceduralEntityBatch *>(pCommand);
		ASSERT_GT(pBatch->m_PrimCount, 0u);
		ASSERT_LE(pBatch->m_PrimCount, static_cast<unsigned>(MaxQuads));
		const size_t VertexCount = static_cast<size_t>(pBatch->m_PrimCount) * 4;
		ASSERT_LE(SeenVertices + VertexCount, vVertices.size());
		EXPECT_FLOAT_EQ(pBatch->m_Params.m_Params0.x, Params.m_Params0.x);
		for(size_t Index = 0; Index < VertexCount; ++Index)
			ASSERT_FLOAT_EQ(pBatch->m_pVertices[Index].m_Pos.x, vVertices[SeenVertices + Index].m_Pos.x);
		SeenVertices += VertexCount;
		++SeenCommands;
	}
	EXPECT_EQ(SeenCommands, 2);
	EXPECT_EQ(SeenVertices, vVertices.size());
}

TEST_F(CGraphicsFrontendTest, MovedTextureWithUnrepresentableWidthIsRejected)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	screenshot_save::COwnedImage Source(MakePixel());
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

	screenshot_save::COwnedImage Pose(MakePixel());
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
