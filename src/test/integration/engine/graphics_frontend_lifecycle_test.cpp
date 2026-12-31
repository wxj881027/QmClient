#include <engine/client/backend/graphics_backend_contract.h>
#include <engine/client/deferred_target_readback.h>
#include <engine/client/graphics_threaded.h>
#include <engine/client/screenshot_save.h>
#include <engine/client/text_geometry.h>
#include <engine/engine.h>
#include <engine/gfx/material.h>
#include <engine/shared/config.h>
#include <engine/storage.h>

#include <generated/data_types.h>

#include <game/client/components/qmclient/tee_trail_render.h>

#include <gtest/gtest.h>
#include <test/support/prediction_allocation_failure.h>
#include <test/support/threaded_graphics_backend.h>
#include <test/test.h>

#include <algorithm>
#include <array>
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
		CRenderTargetWriteState *m_pWrites = nullptr;
		bool m_FailFrameAllocation = false;
		bool m_SplitFrame = false;
		bool m_ReadbackSignal = false;
		bool m_FailFrameEndAllocation = false;
		uint64_t m_FrameEndAttempts = 0;
		unsigned m_Submissions = 0;
		unsigned m_SpriteTextureSlots = 0;
		unsigned m_MaterialGridVectors = 0;
		unsigned m_MaterialTextureSlots = 1;
		bool m_SolidStream = false;
		bool m_TextBuffering = false;
		bool m_TextStream = false;
		unsigned m_TextGridVectors = 0;
		bool m_TextOutlines = false;
		bool m_MaskTextures = false;
		bool m_QuadContainers = false;
		bool m_ArrayTextures = false;
		std::optional<CPredictionAllocationFailure> m_AllocationFailure;
		int m_Shutdowns = 0;
		int m_RenderTargetCreates = 0;
		bool m_HasRenderTargetDepth = true;
		bool m_HasRender3D = true;
	};

	thread_local SFrameProbe *gs_pFrameProbe = nullptr;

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

		template<typename T>
		std::vector<const T *> Submitted() const
		{
			std::vector<const T *> vCommands;
			for(auto *pCmd = m_Probe.m_pSubmitted ? m_Probe.m_pSubmitted->Head() : nullptr; pCmd; pCmd = pCmd->m_pNext)
			{
				if(pCmd->m_Cmd == T{}.m_Cmd)
					vCommands.push_back(static_cast<const T *>(pCmd));
			}
			return vCommands;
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

TEST_F(CGraphicsFrontendTest, MissingTextBufferUploadsOnFirstUseAndReplacesOnlyFinalGeometry)
{
	m_Probe.m_QuadContainers = true;
	m_Probe.m_TextBuffering = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	IGraphics::CTextureHandle Fill, Outline;
	ASSERT_TRUE(Graphics.LoadTextTextures(1, 1, Fill, Outline, static_cast<uint8_t *>(std::calloc(1, 1)), static_cast<uint8_t *>(std::calloc(1, 1))));
	m_pGraphics->Swap();
	CTextGeometry Mesh;
	STextCharQuad aScratch[8];
	SBufferContainerInfo Layout{sizeof(STextCharQuadVertex), -1, {{2, GRAPHICS_TYPE_FLOAT, false, nullptr, 0}}};
	const auto Append = [&](float X, float Width) {
		auto &Quad = Mesh.AppendGlyph(Width, Width);
		for(int i = 0; i < 4; ++i)
		{
			auto &Corner = Quad.m_aVertices[i];
			Corner.m_X = Corner.m_U = i == 1 || i == 2 ? X + Width : X;
			Corner.m_Y = Corner.m_V = i >= 2 ? Width : 0.f;
		}
	};
	const auto Draw = [&] {
		Mesh.RenderBuffered(Graphics, true, 1, Fill, Outline, ColorRGBA(1, 1, 1, 1), ColorRGBA(0, 0, 0, 0), [&] {
			EXPECT_TRUE(Mesh.Upload(Graphics, Layout, aScratch, false));
		});
	};
	Graphics.MapScreen(0, 0, 320, 240);
	Draw();
	EXPECT_FALSE(Mesh.Upload(Graphics, Layout, aScratch, false));
	Append(1, 10);
	Append(20, 0);
	ASSERT_TRUE(Mesh.NeedsUpload());
	Draw();
	const int Buffer = Mesh.m_QuadBufferObjectIndex;
	const int Container = Mesh.m_QuadBufferContainerIndex;
	ASSERT_GE(Buffer, 0);
	ASSERT_GE(Container, 0);
	EXPECT_EQ(Mesh.ResidentQuads(), 1u);
	Mesh.Clear();
	Mesh.BeginAppend(true);
	Append(5, 2);
	Mesh.BeginAppend(true);
	Append(20, 6);
	Draw();
	Draw();
	EXPECT_EQ(Mesh.m_QuadBufferObjectIndex, Buffer);
	EXPECT_EQ(Mesh.m_QuadBufferContainerIndex, Container);
	EXPECT_EQ(Mesh.ResidentQuads(), 2u);
	Graphics.DeleteBufferContainer(Mesh.m_QuadBufferContainerIndex);
	Graphics.UnloadTextTextures(Fill, Outline);
	m_pGraphics->Swap();

	const auto vCreate = Submitted<CCommandBuffer::SCommand_CreateBufferObject>();
	const auto vReplace = Submitted<CCommandBuffer::SCommand_RecreateBufferObject>();
	const auto vDraw = Submitted<CCommandBuffer::SCommand_RenderText>();
	ASSERT_EQ(vCreate.size(), 1u);
	ASSERT_EQ(vReplace.size(), 1u);
	EXPECT_EQ(Submitted<CCommandBuffer::SCommand_CreateBufferContainer>().size(), 1u);
	EXPECT_EQ(vCreate[0]->m_BufferIndex, Buffer);
	EXPECT_EQ(vCreate[0]->m_DataSize, sizeof(STextCharQuad));
	EXPECT_EQ(vReplace[0]->m_BufferIndex, Buffer);
	EXPECT_EQ(vReplace[0]->m_DataSize, 2 * sizeof(STextCharQuad));
	ASSERT_EQ(vDraw.size(), 3u);
	EXPECT_EQ(vDraw[0]->m_DrawNum, 6u);
	EXPECT_EQ(vDraw[1]->m_DrawNum, 12u);
	EXPECT_EQ(vDraw[2]->m_DrawNum, 12u);
	for(const auto *pDraw : vDraw)
		EXPECT_EQ(pDraw->m_BufferContainerIndex, Container);
	EXPECT_TRUE(Submitted<CCommandBuffer::SCommand_Render>().empty());
}

TEST_F(CGraphicsFrontendTest, ReusedQuadContainerUploadsItsVertexLayoutWithoutHeapAllocation)
{
	m_Probe.m_QuadContainers = true;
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

TEST_F(CGraphicsFrontendTest, TextLayersUseOneCommandAndKeepIndependentProjections)
{
	m_Probe.m_QuadContainers = true;
	m_Probe.m_TextBuffering = true;
	m_Probe.m_TextOutlines = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	IGraphics::CTextureHandle Fill, Outline;
	ASSERT_TRUE(Graphics.LoadTextTextures(1, 1, Fill, Outline, static_cast<uint8_t *>(std::calloc(1, 1)), static_cast<uint8_t *>(std::calloc(1, 1))));
	CCommandBuffer::SVertex aVertices[4]{};
	const int Buffer = Graphics.CreateBufferObject(sizeof(aVertices), aVertices, 0);
	SBufferContainerInfo Info{sizeof(CCommandBuffer::SVertex), Buffer, {{2, GRAPHICS_TYPE_FLOAT, false, nullptr, 0}}};
	int Container = Graphics.CreateBufferContainer(&Info);
	ASSERT_GE(Container, 0);
	m_pGraphics->Swap();

	Graphics.MapScreen(1, 2, 301, 202);
	Graphics.BlendNormal();
	using TDraw = CCommandBuffer::SCommand_RenderText;
	IGraphics::STextOutlineLayer aLayers[] = {
		{{-1.2f, 3.5f}, ColorRGBA(1, 0, 0, 0.5f)},
		{{5.2f, 9.f}, ColorRGBA(0, 1, 0, 0.25f)}};
	IGraphics::STextBody Body{{2.85f, 3.2f}, ColorRGBA(1, 1, 1, 0.7f), ColorRGBA(0, 0, 1, 0.4f)};
	const auto Draw = [&] { return Graphics.RenderTextLayers(Container, 1, 1, Fill, Outline, aLayers, Body); };
	ASSERT_TRUE(Draw());
	Body.m_TextColor.a = 0.f;
	ASSERT_TRUE(Draw());
	Body.m_OutlineColor.a = 0.f;
	ASSERT_TRUE(Draw());
	EXPECT_FALSE(Graphics.RenderTextLayers(Container, 1, 1, Fill, Outline, {}, Body));
	Graphics.BlendNone();
	EXPECT_FALSE(Draw());
	Graphics.BlendNormal();
	Graphics.DeleteBufferContainer(Container);
	EXPECT_FALSE(Draw());
	Graphics.UnloadTextTextures(Fill, Outline);
	m_pGraphics->Swap();

	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 3u);
	EXPECT_EQ(m_Probe.m_pSubmitted->m_RenderCallCount, 5u);
	EXPECT_EQ(vDraws[0]->m_TextColor.a, 0.7f);
	EXPECT_TRUE(vDraws[0]->m_BodyAfterOutlines);
	EXPECT_EQ(vDraws[1]->m_TextColor.a, 0.f);
	EXPECT_EQ(vDraws[1]->m_TextOutlineColor.a, 0.4f);
	EXPECT_TRUE(vDraws[1]->m_BodyAfterOutlines);
	EXPECT_FALSE(vDraws[2]->m_BodyAfterOutlines);
	for(const auto *pDraw : vDraws)
	{
		ASSERT_EQ(pDraw->m_OutlineCount, std::size(aLayers));
		ASSERT_NE(pDraw->m_pOutlines, nullptr);
		EXPECT_EQ(pDraw->m_State.m_ScreenTL, vec2(1, 2) - Body.m_Offset);
		EXPECT_EQ(pDraw->m_State.m_ScreenBR, vec2(301, 202) - Body.m_Offset);
		for(unsigned i = 0; i < pDraw->m_OutlineCount; ++i)
		{
			auto State = pDraw->m_State;
			State.m_ScreenTL = vec2(1, 2) - aLayers[i].m_Offset;
			State.m_ScreenBR = vec2(301, 202) - aLayers[i].m_Offset;
			EXPECT_EQ(pDraw->m_pOutlines[i].m_Transform, State.ScreenTransform());
			EXPECT_EQ(pDraw->m_pOutlines[i].m_Color, aLayers[i].m_Color);
		}
	}
}

TEST_F(CGraphicsFrontendTest, TextRingsShareOnlyBitIdenticalColorsAndKeepEveryProjection)
{
	m_Probe.m_QuadContainers = true;
	m_Probe.m_TextBuffering = true;
	m_Probe.m_TextOutlines = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	IGraphics::CTextureHandle Fill, Outline;
	ASSERT_TRUE(Graphics.LoadTextTextures(1, 1, Fill, Outline, static_cast<uint8_t *>(std::calloc(1, 1)), static_cast<uint8_t *>(std::calloc(1, 1))));
	CCommandBuffer::SVertex aVertices[4]{};
	const int Buffer = Graphics.CreateBufferObject(sizeof(aVertices), aVertices, 0);
	SBufferContainerInfo Info{sizeof(CCommandBuffer::SVertex), Buffer, {{2, GRAPHICS_TYPE_FLOAT, false, nullptr, 0}}};
	const int Container = Graphics.CreateBufferContainer(&Info);
	ASSERT_GE(Container, 0);
	m_pGraphics->Swap();

	Graphics.MapScreen(1, 2, 301, 202);
	Graphics.BlendNormal();
	using TDraw = CCommandBuffer::SCommand_RenderText;
	IGraphics::STextOutlineLayer aLayers[56];
	for(unsigned i = 0; i < std::size(aLayers); ++i)
		aLayers[i] = {{i * 0.37f - 4.f, 6.125f - i * 0.19f}, ColorRGBA(0.3f, 0.25f, 0.125f, (1 + i / 4) * 0.03f)};
	const IGraphics::STextBody Body{{2.85f, 3.2f}, ColorRGBA(1, 1, 1, 0.7f), ColorRGBA(0, 0, 1, 0.4f)};
	ASSERT_TRUE(Graphics.RenderTextLayers(Container, 1, 1, Fill, Outline, aLayers, Body));
	ASSERT_TRUE(Graphics.RenderTextLayers(Container, 1, 1, Fill, Outline, std::span(aLayers).first(55), Body));
	auto &Last = aLayers[55].m_Color;
	Last.a = std::nextafter(Last.a, 1.f);
	ASSERT_TRUE(Graphics.RenderTextLayers(Container, 1, 1, Fill, Outline, aLayers, Body));
	Graphics.DeleteBufferContainer(Container);
	Graphics.UnloadTextTextures(Fill, Outline);
	m_pGraphics->Swap();

	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 3u);
	const auto *pGrouped = vDraws[0];
	ASSERT_TRUE(pGrouped->ValidOutlines());
	ASSERT_TRUE(pGrouped->m_BodyAfterOutlines);
	ASSERT_NE(pGrouped->m_pOutlineGroups, nullptr);
	ASSERT_EQ(pGrouped->m_OutlineCount, std::size(aLayers));
	for(unsigned i = 0; i < pGrouped->m_OutlineCount; ++i)
	{
		const auto &Group = pGrouped->m_pOutlineGroups[i / 4];
		auto State = pGrouped->m_State;
		State.m_ScreenTL = vec2(1, 2) - aLayers[i].m_Offset;
		State.m_ScreenBR = vec2(301, 202) - aLayers[i].m_Offset;
		EXPECT_EQ(Group.m_aTransforms[i % 4], State.ScreenTransform());
		EXPECT_EQ(Group.m_Color, aLayers[i / 4 * 4].m_Color);
	}
	ASSERT_NE(vDraws[1]->m_pOutlines, nullptr);
	EXPECT_EQ(vDraws[1]->m_OutlineCount, 55u);
	ASSERT_NE(vDraws[2]->m_pOutlines, nullptr);
	EXPECT_EQ(vDraws[2]->m_pOutlines[55].m_Color.a, Last.a);
	EXPECT_NE(vDraws[2]->m_pOutlines[54].m_Color.a, Last.a);
}

TEST_F(CGraphicsFrontendTest, RotatedAndClippedTextKeepsAllCornersWithoutCreatingContainers)
{
	m_Probe.m_QuadContainers = true;
	m_Probe.m_TextBuffering = true;
	m_Probe.m_TextStream = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	IGraphics::CTextureHandle Fill, Outline;
	ASSERT_TRUE(Graphics.LoadTextTextures(1, 1, Fill, Outline, static_cast<uint8_t *>(std::calloc(1, 1)), static_cast<uint8_t *>(std::calloc(1, 1))));
	m_pGraphics->Swap();

	STextCharQuad Rect;
	for(int i = 0; i < 4; ++i)
	{
		auto &Corner = Rect.m_aVertices[i];
		Corner.m_X = Corner.m_U = i == 1 || i == 2 ? 16.f : 2.f;
		Corner.m_Y = Corner.m_V = i >= 2 ? 9.f : 1.f;
		Corner.m_Color.a = static_cast<unsigned char>(175 + i);
	}
	auto Rotated = Rect;
	Rotated.m_aVertices[2].m_X += 0.01f;
	auto Cropped = Rect;
	Cropped.m_aVertices[3].m_U += 0.125f;
	const auto Draw = [&](std::span<const STextCharQuad> Quads) {
		return Graphics.RenderTextStream(Quads, 16, Fill, Outline, ColorRGBA(1, 1, 1, 1), ColorRGBA(0, 0, 0, 0));
	};

	using TText = CCommandBuffer::SCommand_RenderText;
	Graphics.MapScreen(0.f, 0.f, 320.f, 240.f);
	ASSERT_TRUE(Draw({&Rect, 1}));
	ASSERT_TRUE(Draw({&Rotated, 1}));
	ASSERT_TRUE(Draw({&Cropped, 1}));
	ASSERT_TRUE(Draw({&Rect, 1}));
	const std::vector<STextCharQuad> vLong(TText::MAX_FREEFORM + 1, Rotated);
	ASSERT_TRUE(Draw(vLong));
	Graphics.UnloadTextTextures(Fill, Outline);
	EXPECT_FALSE(Draw({&Cropped, 1}));
	m_pGraphics->Swap();

	const auto vDraws = Submitted<TText>();
	ASSERT_EQ(vDraws.size(), 5u);
	EXPECT_NE(vDraws[0]->m_pGlyphs, nullptr);
	ASSERT_NE(vDraws[1]->m_pFreeform, nullptr);
	EXPECT_EQ(vDraws[1]->m_DrawNum, 12);
	EXPECT_EQ(mem_comp(vDraws[1]->m_pFreeform, &Rotated, sizeof(Rotated)), 0);
	EXPECT_EQ(mem_comp(vDraws[1]->m_pFreeform + 1, &Cropped, sizeof(Cropped)), 0);
	EXPECT_NE(vDraws[2]->m_pGlyphs, nullptr);
	EXPECT_EQ(vDraws[3]->m_DrawNum, static_cast<int>(TText::MAX_FREEFORM * 6));
	EXPECT_EQ(vDraws[4]->m_DrawNum, 6);
	ASSERT_NE(vDraws[4]->m_pFreeform, nullptr);
	EXPECT_EQ(mem_comp(vDraws[4]->m_pFreeform, &Rotated, sizeof(Rotated)), 0);
	EXPECT_TRUE(Submitted<CCommandBuffer::SCommand_CreateBufferObject>().empty());
	EXPECT_TRUE(Submitted<CCommandBuffer::SCommand_CreateBufferContainer>().empty());
}

TEST_F(CGraphicsFrontendTest, TextGridCopiesOnlyValidDataAndRespectsSamplingAndBlendFallback)
{
	m_Probe.m_QuadContainers = true;
	m_Probe.m_TextBuffering = true;
	m_Probe.m_TextGridVectors = 8;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	IGraphics::CTextureHandle Fill, Outline;
	ASSERT_TRUE(Graphics.LoadTextTextures(1, 1, Fill, Outline, static_cast<uint8_t *>(std::calloc(1, 1)), static_cast<uint8_t *>(std::calloc(1, 1))));
	m_pGraphics->Swap();
	Graphics.MapScreen(1.f, 2.f, 301.f, 202.f);
	Graphics.BlendNormal();
	ASSERT_EQ(Graphics.TextGridVectors(), 8u);
	std::array<uint32_t, 4 + STextGridView::GlyphWords(2, 1)> aGrid{2, 1, STextGridView::GlyphWords(2, 1), 1};
	const auto Draw = [&] { Graphics.RenderTextGrid({aGrid}, 1, Fill, Outline, ColorRGBA(0.5f, 0.7f, 0.8f, 0.9f)); };
	aGrid[4] = 101u;
	Draw();
	aGrid[4] = 202u;
	aGrid[3] = 2;
	Draw();
	aGrid[3] = 1;
	Graphics.BlendNone();
	EXPECT_EQ(Graphics.TextGridVectors(), 0u);
	Draw();
	Graphics.BlendNormal();
	Graphics.UnloadTextTextures(Fill, Outline);
	Draw();
	m_pGraphics->Swap();

	const auto vDraws = Submitted<CCommandBuffer::SCommand_RenderText>();
	ASSERT_EQ(vDraws.size(), 1u);
	const auto Grid = vDraws.front()->m_Grid;
	ASSERT_TRUE(Grid.Valid(8));
	EXPECT_EQ(Grid.m_Words[4], 101u);
	EXPECT_EQ(vDraws.front()->m_DrawNum, 12);
	EXPECT_EQ(vDraws.front()->m_TextColor.a, 0.9f);

	uint32_t Actual = 0;
	m_Probe.m_TextGridVectors = 0;
	ASSERT_TRUE(m_pGraphics->SetMultiSampling(4, Actual));
	EXPECT_EQ(Graphics.TextGridVectors(), 0u);
	m_Probe.m_TextGridVectors = STextGridView::MAX_VECTORS + 1;
	ASSERT_TRUE(m_pGraphics->SetMultiSampling(0, Actual));
	EXPECT_EQ(Graphics.TextGridVectors(), STextGridView::MAX_VECTORS);
}

TEST_F(CGraphicsFrontendTest, SamplingRefreshesOnlyAvailableTextPipelinesAtTheExistingHandoff)
{
	m_Probe.m_QuadContainers = true;
	m_Probe.m_TextBuffering = true;
	m_Probe.m_TextStream = true;
	m_Probe.m_TextOutlines = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	ASSERT_TRUE(m_pGraphics->SupportsTextStream());
	ASSERT_TRUE(m_pGraphics->SupportsTextOutlines());

	const auto Submissions = m_Probe.m_Submissions;
	uint32_t Actual = 0;
	m_Probe.m_TextStream = false;
	ASSERT_TRUE(m_pGraphics->SetMultiSampling(4, Actual));
	EXPECT_EQ(Actual, 4u);
	EXPECT_FALSE(m_pGraphics->SupportsTextStream());
	EXPECT_TRUE(m_pGraphics->SupportsTextOutlines());

	m_Probe.m_TextStream = true;
	m_Probe.m_TextOutlines = false;
	ASSERT_TRUE(m_pGraphics->SetMultiSampling(2, Actual));
	EXPECT_EQ(Actual, 2u);
	EXPECT_TRUE(m_pGraphics->SupportsTextStream());
	EXPECT_FALSE(m_pGraphics->SupportsTextOutlines());

	m_Probe.m_TextOutlines = true;
	ASSERT_TRUE(m_pGraphics->SetMultiSampling(0, Actual));
	EXPECT_EQ(Actual, 0u);
	EXPECT_TRUE(m_pGraphics->SupportsTextStream());
	EXPECT_TRUE(m_pGraphics->SupportsTextOutlines());
	EXPECT_EQ(m_Probe.m_Submissions, Submissions + 3);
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

TEST_F(CGraphicsFrontendTest, ProjectedPanelsShareIndicesButRetainPerPanelOpacityAndOrder)
{
	m_Probe.m_MaterialGridVectors = 512;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	auto Target = Graphics.CreateRenderTarget(320, 240);
	ASSERT_TRUE(Target.IsValid());
	IGraphics::SRenderTargetDrawParams Panel;
	Panel.m_W = 128.f;
	Panel.m_H = 64.f;
	Panel.m_Rounding = 16.f;
	Panel.m_Corners = IGraphics::CORNER_ALL;
	Panel.m_TiltX = 0.25f;
	Panel.m_EdgeFeather = 1.f;
	constexpr unsigned Capacity = material::surface::MAX_BATCH;
	for(unsigned i = 0; i <= Capacity; ++i)
	{
		Panel.m_Alpha = i % 2 ? 0.25f : 0.5f;
		Panel.m_X = 10.f * i;
		Graphics.DrawRenderTarget(Target, Panel);
	}
	Panel.m_Corners = IGraphics::CORNER_TL;
	Graphics.DrawRenderTarget(Target, Panel);
	m_pGraphics->Swap();
	const auto vDraws = Submitted<CCommandBuffer::SCommand_RenderTarget_Draw>();
	ASSERT_EQ(vDraws.size(), 3u);
	const auto &Shape = material::surface::Layout(material::ESurfacePattern::FEATHER_GRID);
	ASSERT_EQ(vDraws[0]->m_Pattern, material::ESurfacePattern::FEATHER_GRID);
	ASSERT_EQ(vDraws[0]->VertexCount(), Shape.m_Vertices * Capacity);
	ASSERT_EQ(vDraws[1]->VertexCount(), Shape.m_Vertices);
	EXPECT_EQ(vDraws[2]->m_Pattern, material::ESurfacePattern::PARTIAL_GRID_1);
	EXPECT_EQ(vDraws[2]->m_pVertices[0].m_Color.a, 0);
	EXPECT_EQ(vDraws[2]->m_pVertices[1].m_Color.a, 128);
	for(unsigned i = 0; i <= Capacity; ++i)
	{
		const auto *pPoints = vDraws[i / Capacity]->m_pVertices + i % Capacity * Shape.m_Vertices;
		EXPECT_EQ(pPoints[0].m_Color.a, 0);
		const auto *pInner = std::find_if(pPoints, pPoints + Shape.m_Vertices, [](const auto &V) { return V.m_Color.a != 0; });
		ASSERT_NE(pInner, pPoints + Shape.m_Vertices);
		EXPECT_EQ(pInner->m_Color.a, i % 2 ? 64 : 128);
		EXPECT_NEAR(pPoints[0].m_Pos.x, vDraws[0]->m_pVertices[0].m_Pos.x + 10.f * i, 0.0001f);
	}
	Graphics.DestroyRenderTarget(&Target);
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
	ASSERT_EQ(vpDraws.size(), 3u);
	EXPECT_EQ(vpDraws[0]->m_TargetId, Target.Id());
	EXPECT_EQ(vpDraws[1]->m_TargetId, Other.Id());
	EXPECT_EQ(vpDraws[2]->m_TargetId, Target.Id());
	EXPECT_NE(vpDraws[0]->m_State.m_BlendMode, vpDraws[1]->m_State.m_BlendMode);
	EXPECT_EQ(vpDraws[0]->m_State.m_ScreenTL, vec2(0, 0));
	EXPECT_EQ(vpDraws[1]->m_State.m_ScreenTL, vec2(40, 20));
	const unsigned Quads = vpDraws[0]->m_PrimCount;
	ASSERT_EQ(vpDraws[1]->m_PrimCount, Quads * 5);
	ASSERT_EQ(vpDraws[2]->m_PrimCount, Quads * 24);
	const unsigned Stride = Quads * 4;
	for(unsigned i = 0; i < Stride; ++i)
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
	EXPECT_EQ(vpDraws[1]->m_pVertices[Stride].m_Color.a, 128);
	EXPECT_EQ(vpDraws[1]->m_pVertices[2 * Stride].m_Tex, vec2(0.5625f, 0.25f));
	EXPECT_EQ(vpDraws[1]->m_pVertices[3 * Stride].m_Pos, vec2(16, 24));
	EXPECT_LT(vpDraws[1]->m_pVertices[4 * Stride].m_Color.r, 255);
	for(unsigned i = 0; i < 24; ++i)
		EXPECT_EQ(vpDraws[2]->m_pVertices[i * Stride].m_Pos, vec2(17.f + i, 24.f));
	Graphics.DestroyRenderTarget(&Other);
	Graphics.DestroyRenderTarget(&Target);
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

TEST_F(CGraphicsFrontendTest, SpriteBatchesExtendAcrossContainersWithoutReusingTheirIndexOffsets)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_SpriteTextureSlots = 3;
	m_Probe.m_QuadContainers = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Atlas(MakePixel());
	const auto Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	ASSERT_TRUE(Texture.IsValid());
	Graphics.MapScreen(0, 0, 800, 600);
	Graphics.SetColor(ColorRGBA(1, 1, 1, 1));
	Graphics.QuadsSetSubset(0, 0, 1, 1);
	const int Large = Graphics.CreateQuadContainer();
	const int Small = Graphics.CreateQuadContainer();
	const IGraphics::CQuadItem aItems[] = {{-4, -4, 8, 8}, {-8, -8, 16, 16}, {-12, -12, 24, 24}};
	ASSERT_EQ(Graphics.QuadContainerAddQuads(Large, aItems, 3), 0);
	ASSERT_EQ(Graphics.QuadContainerAddQuads(Small, aItems, 1), 0);
	Graphics.TextureSet(Texture);
	Graphics.RenderQuadContainerAsSprite(Large, 2, 10, 20);
	Graphics.RenderQuadContainerAsSprite(Large, 2, 30, 40);
	Graphics.RenderQuadContainerAsSprite(Small, 0, 50, 60);
	Graphics.ClipEnable(0, 0, 100, 200);
	Graphics.WrapClamp();
	const IGraphics::SSpriteRect Rect{Texture, {70, 80}, {14, 16}, {1, 0, 0, 1}, 0.5f, {0.25f, 0, 0.75f, 1}};
	Graphics.RenderSpriteRects({&Rect, 1});
	Graphics.RenderQuadContainerAsSprite(Small, 0, 90, 100);
	m_pGraphics->Swap();

	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 2u);
	ASSERT_NE(vDraws[0]->m_pBatch, nullptr);
	ASSERT_EQ(vDraws[0]->m_pBatch->m_Count, 3u);
	EXPECT_FLOAT_EQ(vDraws[0]->m_pBatch->ReadLayer(1).m_Geometry.x, 12.0f);
	EXPECT_FLOAT_EQ(vDraws[0]->m_pBatch->ReadLayer(2).m_Geometry.x, 4.0f);
	EXPECT_TRUE(vDraws[1]->m_State.m_ClipEnable);
	EXPECT_EQ(vDraws[1]->m_BufferContainerIndex, -1);
	EXPECT_EQ(vDraws[1]->m_pOffset, nullptr);
	const auto *pBatch = vDraws[1]->m_pBatch;
	ASSERT_NE(pBatch, nullptr);
	ASSERT_EQ(pBatch->m_Count, 2u);
	EXPECT_EQ(pBatch->ReadLayer(0).m_Geometry, vec4(7, 8, 0.5f, 0));
	EXPECT_EQ(pBatch->ReadLayer(0).m_Uv, Rect.m_Uv);
	EXPECT_EQ(pBatch->ReadLayer(1).m_Geometry, vec4(4, 4, 0.5f, 0));
	EXPECT_EQ(pBatch->ReadLayer(1).m_Color, Rect.m_Color);
}

TEST_F(CGraphicsFrontendTest, ClippingBeforeSlotSelectionPreservesVisibleOrderAndInheritedStyles)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_SpriteTextureSlots = 1;
	m_Probe.m_QuadContainers = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Atlas(MakePixel());
	const auto A = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	const auto B = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	ASSERT_TRUE(A.IsValid() && B.IsValid());
	Graphics.MapScreen(0, 0, 800, 600);
	Graphics.ClipEnable(100, 50, 100, 80);
	Graphics.SetColor(ColorRGBA(1, 1, 1, 1));
	Graphics.QuadsSetSubset(0, 0, 1, 1);
	const int Container = Graphics.CreateQuadContainer();
	const IGraphics::CQuadItem Quad(-8, -8, 16, 16);
	ASSERT_EQ(Graphics.QuadContainerAddQuads(Container, &Quad, 1), 0);
	const IGraphics::SSpriteLayer aLayers[] = {
		{A, 0, {120, 100}, {1, 1}, {0, 1, 0, 1}, 0},
		{B, 0, {700, 400}, {1, 1}, {1, 0, 0, 1}, 0.5f},
		{A, 0, {202, 110}, {-1, 1}, {0, 0, 1, 1}, 0, true}};
	Graphics.RenderSpriteLayers(Container, aLayers);
	Graphics.TextureSet(B);
	Graphics.RenderQuadContainerAsSprite(Container, 0, 300, 400);
	Graphics.WrapClamp();
	const IGraphics::SSpriteRect aRects[] = {
		{B, {100, 90}, {30, 30}, {1, 1, 1, 0}, 0},
		{B, {450, 90}, {30, 30}, {1, 1, 1, 1}, 0, {0, 0, 0.5f, 1}, true},
		{A, {210, 100}, {-40, 20}, {1, 1, 1, 1}, 0, {0, 0, 1, 1}, true}};
	Graphics.RenderSpriteRects(aRects);
	Graphics.BlendNone();
	Graphics.RenderSpriteRects(std::span(aRects).first(1));
	m_pGraphics->Swap();
	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 2u);
	const auto *pBatch = vDraws[0]->m_pBatch;
	ASSERT_NE(pBatch, nullptr);
	ASSERT_EQ(pBatch->m_Count, 3u);
	EXPECT_EQ(pBatch->m_aTextures[0], A.Id());
	EXPECT_FALSE(pBatch->m_ExplicitUv);
	EXPECT_EQ(pBatch->ReadLayer(0).m_Color.g, 1.f);
	EXPECT_EQ(pBatch->ReadLayer(1).m_Color.r, 1.f);
	EXPECT_EQ(pBatch->ReadLayer(1).m_Geometry.z, 0.5f);
	ASSERT_NE(vDraws[1]->m_pBatch, nullptr);
	EXPECT_EQ(vDraws[1]->m_pBatch->m_aTextures[0], B.Id());
	EXPECT_EQ(vDraws[1]->m_pBatch->ReadLayer(0).m_Color.a, 0.f);
}

TEST_F(CGraphicsFrontendTest, MagnifiedMaskKeepsUvAndRestoresUnclippedBatchWhenAnotherLayerJoins)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_SpriteTextureSlots = 2;
	m_Probe.m_MaskTextures = true;
	m_Probe.m_QuadContainers = true;
	g_Config.m_GfxGLTextureLODBIAS = 0;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Image, Solid(MakePixel());
	ASSERT_TRUE(Image.Allocate(32, 32, CImageInfo::FORMAT_R));
	std::fill_n(Image.Image().m_pData, 32 * 32, 0);
	Image.Image().m_pData[9 * 32 + 22] = 1;
	const auto Mask = Graphics.LoadTextureRawMove(Image.Image(), IGraphics::TEXLOAD_MASK);
	const auto Other = Graphics.LoadTextureRaw(Solid.Image(), 0);
	ASSERT_TRUE(Mask.IsValid() && Other.IsValid());
	Graphics.MapScreen(0, 0, 800, 600);
	Graphics.WrapClamp();
	const IGraphics::SSpriteRect A{Mask, {80, 20}, {320, 320}, {1, 1, 1, 1}, 0, {1, 0, 0, 1}, true};
	const IGraphics::SSpriteRect B{Other, {720, 400}, {16, 16}, {1, 1, 1, 1}, 0};
	Graphics.RenderSpriteRects({&A, 1});
	Graphics.ClipEnable(0, 0, 800, 600);
	Graphics.RenderSpriteRects({&B, 1});
	Graphics.ClipDisable();
	Graphics.RenderSpriteRects({&A, 1});
	Graphics.RenderSpriteRects({&B, 1});
	m_pGraphics->Swap();

	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 3u);
	const auto &First = vDraws[0]->m_State;
	ASSERT_NE(vDraws[0]->m_pBatch, nullptr);
	EXPECT_EQ(vDraws[0]->m_pBatch->ReadLayer(0).m_Uv, A.m_Uv);
	ASSERT_TRUE(First.m_ClipEnable);
	// 翻转后低透明度纹素位于 [170,180]×[110,120]，检查四周至少还有两纹素的过滤带。
	EXPECT_LE(First.m_ClipX, 150);
	EXPECT_GE(First.m_ClipX + First.m_ClipW, 200);
	EXPECT_LE(First.m_ClipY, 460);
	EXPECT_GE(First.m_ClipY + First.m_ClipH, 510);
	EXPECT_LT(First.m_ClipW, 80);
	EXPECT_LT(First.m_ClipH, 80);
	EXPECT_TRUE(vDraws[1]->m_State.m_ClipEnable);
	EXPECT_EQ(vDraws[1]->m_State.m_ClipW, 800);
	ASSERT_NE(vDraws[2]->m_pBatch, nullptr);
	EXPECT_EQ(vDraws[2]->m_pBatch->m_Count, 2u);
	EXPECT_FALSE(vDraws[2]->m_State.m_ClipEnable);

	// 下一层从旧容器入口追加时，也必须撤销前一层的临时裁剪。
	const int Container = Graphics.CreateQuadContainer();
	Graphics.SetColor(ColorRGBA(1, 1, 1, 1));
	Graphics.QuadsSetSubset(0, 0, 1, 1);
	ASSERT_EQ(Graphics.QuadContainerAddSprite(Container, 16.f), 0);
	Graphics.WrapClamp();
	Graphics.RenderSpriteRects({&A, 1});
	Graphics.TextureSet(Other);
	Graphics.RenderQuadContainerAsSprite(Container, 0, 720, 400);
	m_pGraphics->Swap();
	const auto vAppended = Submitted<TDraw>();
	ASSERT_EQ(vAppended.size(), 1u);
	ASSERT_NE(vAppended[0]->m_pBatch, nullptr);
	EXPECT_EQ(vAppended[0]->m_pBatch->m_Count, 2u);
	EXPECT_FALSE(vAppended[0]->m_State.m_ClipEnable);
}

TEST_F(CGraphicsFrontendTest, SpriteCoverageNeverTrimsMipsRotationOrReplacementWrites)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_SpriteTextureSlots = 2;
	g_Config.m_GfxGLTextureLODBIAS = 8000;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Image;
	ASSERT_TRUE(Image.Allocate(32, 32, CImageInfo::FORMAT_RGBA));
	std::fill_n(Image.Image().m_pData, 4 * 32 * 32, 0);
	Image.Image().m_pData[(16 * 32 + 15) * 4 + 3] = 255;
	const auto Mipped = Graphics.LoadTextureRaw(Image.Image(), 0);
	const auto Flat = Graphics.LoadTextureRaw(Image.Image(), IGraphics::TEXLOAD_NO_MIPMAPS);
	ASSERT_TRUE(Mipped.IsValid() && Flat.IsValid());
	Graphics.MapScreen(0, 0, 800, 600);
	Graphics.WrapClamp();
	const auto Check = [&](const IGraphics::SSpriteRect &Rect, bool Cropped) {
		Graphics.RenderSpriteRects({&Rect, 1});
		m_pGraphics->Swap();
		const auto vDraws = Submitted<TDraw>();
		ASSERT_EQ(vDraws.size(), 1u);
		EXPECT_EQ(vDraws[0]->m_State.m_ClipEnable, Cropped);
	};
	IGraphics::SSpriteRect Rect{Mipped, {320, 240}, {320, 320}, {1, 1, 1, 1}, 0};
	Check(Rect, false);
	Rect.m_Texture = Flat;
	Check(Rect, true);
	Rect.m_Size = {24, 24};
	Check(Rect, false);
	Rect.m_Size = {320, 320};
	Rect.m_Rotation = 0.1f;
	Check(Rect, false);
	Rect.m_Rotation = 0.f;
	Rect.m_Uv = {0, 0, 0.9f, 1};
	Check(Rect, false);
	Rect.m_Uv = {0, 0, 1, 1};
	Graphics.BlendNone();
	Check(Rect, false);
}

TEST_F(CGraphicsFrontendTest, EmptyTextureSkipsOnlyAlphaDrawsAndAnyAcceptedUpdateInvalidatesCoverage)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_SpriteTextureSlots = 1;
	g_Config.m_GfxQuadAsTriangle = 0;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Source(MakePixel());
	ASSERT_NE(Source.Image().m_pData, nullptr);
	const auto Solid = Graphics.LoadTextureRaw(Source.Image(), 0);
	Source.Image().m_pData[3] = 0;
	const auto Empty = Graphics.LoadTextureRaw(Source.Image(), 0);
	ASSERT_TRUE(Solid.IsValid() && Empty.IsValid());
	Graphics.MapScreen(0, 0, 800, 600);
	const IGraphics::SSpriteRect Rect{Empty, {50, 50}, {100, 100}, {1, 1, 1, 1}, 0};
	Graphics.TextureSet(Empty);
	const IGraphics::CQuadItem Quad(7, 8, 10, 12);
	Graphics.QuadsBegin();
	Graphics.QuadsDrawTL(&Quad, 1);
	Graphics.QuadsEndKeepVertices();
	Graphics.TextureSet(Solid);
	Graphics.QuadsDrawCurrentVertices(false);

	Graphics.BlendNone();
	Graphics.RenderSpriteRects({&Rect, 1});
	Graphics.BlendNormal();
	Graphics.RenderSpriteRects({&Rect, 1});
	static constexpr uint8_t s_aPixels[] = {255, 0, 0, 1};
	SGraphicsUploadRelease Release{nullptr, [](void *) noexcept {}};
	ASSERT_FALSE(Graphics.TryUpdateTextureBorrowed(Empty, 0, 0, 2, 1, s_aPixels, Release));
	Graphics.RenderSpriteRects({&Rect, 1});
	ASSERT_TRUE(Graphics.TryUpdateTextureBorrowed(Empty, 0, 0, 1, 1, s_aPixels, Release));
	Graphics.RenderSpriteRects({&Rect, 1});
	m_pGraphics->Swap();

	const auto vImmediate = Submitted<CCommandBuffer::SCommand_Render>();
	ASSERT_EQ(vImmediate.size(), 1u);
	EXPECT_EQ(vImmediate[0]->m_State.m_Texture, Solid.Id());
	ASSERT_NE(vImmediate[0]->m_pVertices, nullptr);
	EXPECT_EQ(vImmediate[0]->m_pVertices[0].m_Pos, vec2(7, 8));
	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 2u);
	EXPECT_EQ(vDraws[0]->m_State.m_BlendMode, EBlendMode::NONE);
	EXPECT_EQ(vDraws[1]->m_State.m_BlendMode, EBlendMode::ALPHA);
}

TEST_F(CGraphicsFrontendTest, UnitSpriteSkipsConsumeTheOriginalRunsWithoutOccupyingSlots)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_MaterialGridVectors = 512;
	m_Probe.m_MaterialTextureSlots = 2;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Source(MakePixel());
	ASSERT_NE(Source.Image().m_pData, nullptr);
	const auto A = Graphics.LoadTextureRaw(Source.Image(), 0);
	const auto B = Graphics.LoadTextureRaw(Source.Image(), 0);
	Source.Image().m_pData[3] = 0;
	IGraphics::CTextureHandle Empty;
	SGraphicsUploadRelease Release{};
	ASSERT_TRUE(Graphics.TryLoadTextureRawMoveOwned(Source.Image(), 0, "empty", Release, Empty));
	ASSERT_TRUE(A.IsValid() && B.IsValid() && Empty.IsValid());
	const IGraphics::SRenderSpriteInfo aSprites[] = {
		{{1, 2}, 3, 4}, {{5, 6}, 7, 8}, {{9, 10}, 11, 12}, {{13, 14}, 15, 16}, {{17, 18}, 19, 20}};
	const IGraphics::SUnitSpriteRun aRuns[] = {
		{A, {1, 2, 3, 255}, 1}, {Empty, {21, 22, 23, 255}, 2}, {A, {255, 255, 255, 0}, 1}, {B, {4, 5, 6, 7}, 1}};
	ASSERT_EQ(Graphics.TryRenderUnitSprites(aSprites, aRuns), 4u);
	ASSERT_EQ(Graphics.TryRenderUnitSprites(std::span(aSprites).subspan(1, 3), std::span(aRuns).subspan(1, 2)), 2u);
	Graphics.BlendNone();
	ASSERT_EQ(Graphics.TryRenderUnitSprites(std::span(aSprites).subspan(1, 3), std::span(aRuns).subspan(1, 2)), 2u);
	m_pGraphics->Swap();

	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 2u);
	const auto *pBatch = vDraws[0]->m_pBatch;
	ASSERT_NE(pBatch, nullptr);
	ASSERT_TRUE(pBatch->ValidGrid(512));
	ASSERT_EQ(pBatch->m_Count, 2u);
	ASSERT_EQ(pBatch->m_NumTextures, 2u);
	EXPECT_EQ(pBatch->m_aTextures[0], A.Id());
	EXPECT_EQ(pBatch->m_aTextures[1], B.Id());
	EXPECT_EQ(pBatch->m_pGridData[2], vec4(1, 2, 3, 4));
	EXPECT_EQ(pBatch->m_pGridData[3], vec4(17, 18, 19, 20));
	EXPECT_EQ(pBatch->m_pGridData[4], vec4(258, 1023, 66565, 1543));
	ASSERT_NE(vDraws[1]->m_pBatch, nullptr);
	EXPECT_EQ(vDraws[1]->m_pBatch->m_Count, 3u);
}

TEST_F(CGraphicsFrontendTest, MaterialClipKeepsThePartOfATrailInsideTheReversedView)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_MaterialGridVectors = 512;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Atlas(MakePixel());
	const auto Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	ASSERT_TRUE(Texture.IsValid());
	Graphics.MapScreen(100, 100, 0, 0);
	Graphics.TextureSet(Texture);
	const std::array<ColorRGBA, 4> aColors{};
	Graphics.QuadsBegin();
	Graphics.QuadsDrawMaterial({{120, 10}, {8, 0}, {0, 8}, 1, {1, aColors}});
	Graphics.QuadsDrawMaterial({{104, 10}, {-8, 0}, {0, 8}, 1, {1, aColors}});
	IGraphics::SMaterialTrail Trail{{120, 50}, {4, 4}, {60, 0}, 0, 0.5f, 1, 1, {1, 1, 1, 1}, 4};
	Graphics.QuadsDrawTrail(Trail);
	Trail.m_Center.x = 200;
	Graphics.QuadsDrawTrail(Trail);
	Graphics.QuadsEnd();
	m_pGraphics->Swap();
	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 2u);
	for(const auto *pDraw : vDraws)
	{
		ASSERT_NE(pDraw->m_pBatch, nullptr);
		EXPECT_EQ(pDraw->m_pBatch->m_Count, 1u);
	}
	EXPECT_EQ(vDraws[0]->m_pBatch->GridInstanceCount(), 1u);
	EXPECT_EQ(vDraws[1]->m_pBatch->GridInstanceCount(), 4u);
}

TEST_F(CGraphicsFrontendTest, FullSpritesUseThreeVectorsUntilTheFirstArbitraryCrop)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_SpriteTextureSlots = 3;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	Graphics.MapScreen(0, 0, 800, 600);
	COwnedImage Atlas(MakePixel());
	const auto A = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	const auto B = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	ASSERT_TRUE(A.IsValid());
	ASSERT_TRUE(B.IsValid());
	const IGraphics::SSpriteRect aRects[] = {
		{A, {90, 30}, {80, 60}, {1, 0, 1, 1}, 0.f, {0, 0, 1, 1}},
		{B, {24, 23}, {40, 20}, {1, 1, 0, 1}, 0.4f, {1, 0, 0, 1}},
		{A, {75, 13}, {24, 14}, {0, 1, 1, 1}, 0.7f, {0, 1, 1, 0}},
		{B, {10, 20}, {36, 12}, {0, 0, 0, 1}, -0.7f, {1, 1, 0, 0}},
	};
	Graphics.RenderSpriteRects(aRects);
	Graphics.ClipEnable(0, 0, 512, 256);
	Graphics.RenderSpriteRects(aRects);
	auto Crop = aRects[0];
	Crop.m_Uv = vec4(0.1234567f, 0.2345678f, 0.8765432f, 1.0f);
	Graphics.RenderSpriteRects({&Crop, 1});
	Graphics.RenderSpriteRects(aRects);
	m_pGraphics->Swap();
	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 2u);
	const auto *pCompact = vDraws[0]->m_pBatch;
	const auto *pExpanded = vDraws[1]->m_pBatch;
	ASSERT_NE(pCompact, nullptr);
	ASSERT_NE(pExpanded, nullptr);
	ASSERT_EQ(pCompact->m_Count, 4u);
	ASSERT_EQ(pExpanded->m_Count, 9u);
	EXPECT_EQ(pCompact->LayerBytes(), 4u * 48u);
	EXPECT_EQ(pExpanded->LayerBytes(), 9u * 64u);
	EXPECT_EQ(pExpanded->ReadLayer(4).m_Uv, Crop.m_Uv);
	for(unsigned i = 0; i < 4; ++i)
	{
		const auto Full = pCompact->ReadLayer(i);
		EXPECT_EQ(Full.m_Uv, aRects[i].m_Uv);
		EXPECT_EQ(Full.m_Color, aRects[i].m_Color);
		EXPECT_EQ(pCompact->LayerSlot(i), i % 2);
		for(unsigned j : {i, i + 5})
		{
			const auto Expanded = pExpanded->ReadLayer(j);
			EXPECT_EQ(Full.m_Uv, Expanded.m_Uv);
			EXPECT_EQ(Full.m_Projection, Expanded.m_Projection);
			EXPECT_EQ(Full.m_Geometry, Expanded.m_Geometry);
			EXPECT_EQ(Full.m_Color, Expanded.m_Color);
		}
	}
}

TEST_F(CGraphicsFrontendTest, SevenTexturesShareOneOrderedStreamBeforeTheEighthStartsAnother)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_SpriteTextureSlots = 7;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	Graphics.MapScreen(0, 0, 800, 600);
	COwnedImage Atlas(MakePixel());
	std::array<IGraphics::CTextureHandle, 8> aTextures;
	for(auto &Texture : aTextures)
	{
		Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
		ASSERT_TRUE(Texture.IsValid());
	}
	std::vector<IGraphics::SSpriteRect> vRects;
	for(unsigned i : {0u, 1u, 2u, 3u, 4u, 5u, 6u, 0u, 6u, 7u, 0u})
		vRects.push_back({aTextures[i], {50, 80}, {10, 10}, {1, 1, 1, 1}, 0, {1, 1, 0, 0}});
	Graphics.RenderSpriteRects(vRects);
	m_pGraphics->Swap();

	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 2u);
	unsigned Index = 0;
	for(const auto *pDraw : vDraws)
	{
		const auto *pBatch = pDraw->m_pBatch;
		ASSERT_NE(pBatch, nullptr);
		ASSERT_EQ(pBatch->m_NumTextures, Index == 0 ? 7u : 2u);
		ASSERT_EQ(pBatch->m_Count, Index == 0 ? 9u : 2u);
		for(unsigned i = 0; i < pBatch->m_Count; ++i, ++Index)
		{
			const unsigned Slot = pBatch->LayerSlot(i);
			ASSERT_LT(Slot, pBatch->m_NumTextures);
			EXPECT_EQ(pBatch->m_aTextures[Slot], vRects[Index].m_Texture.Id());
			EXPECT_EQ(pBatch->ReadLayer(i).m_Uv, vRects[Index].m_Uv);
		}
	}
	EXPECT_EQ(Index, vRects.size());
}

TEST_F(CGraphicsFrontendTest, SpriteStreamSplitsAtTextureAndInstanceLimitsWithoutChangingLayerOrder)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_SpriteTextureSlots = 3;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	Graphics.MapScreen(0, 0, 800, 600);
	COwnedImage Atlas(MakePixel());
	std::array<IGraphics::CTextureHandle, 4> aTextures;
	for(auto &Texture : aTextures)
	{
		Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
		ASSERT_TRUE(Texture.IsValid());
	}

	std::vector<IGraphics::SSpriteRect> vRects;
	for(unsigned i = 0; i < TDraw::MAX_LAYERS + 7; ++i)
		vRects.push_back({aTextures[std::min(3u, i)], {100, 100}, {float(2 * i + 2), 8}, {1, 1, 1, 1}, 0});
	// 第二次调用先尝试延长已有批次，第四张纹理和第 129 个实例必须各自切段。
	Graphics.RenderSpriteRects({vRects.data(), 2});
	Graphics.RenderSpriteRects(std::span(vRects).subspan(2));
	m_pGraphics->Swap();

	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 3u);
	const unsigned aCounts[] = {3, TDraw::MAX_LAYERS, 4};
	size_t Next = 0;
	for(size_t i = 0; i < vDraws.size(); ++i)
	{
		const auto *pBatch = vDraws[i]->m_pBatch;
		ASSERT_NE(pBatch, nullptr);
		ASSERT_EQ(pBatch->m_Count, aCounts[i]);
		ASSERT_LE(pBatch->m_NumTextures, 3u);
		for(unsigned Layer = 0; Layer < pBatch->m_Count; ++Layer, ++Next)
		{
			const auto Geometry = pBatch->ReadLayer(Layer).m_Geometry;
			const auto Slot = static_cast<unsigned>(Geometry.w);
			ASSERT_LT(Slot, pBatch->m_NumTextures);
			EXPECT_EQ(pBatch->m_aTextures[Slot], vRects[Next].m_Texture.Id());
			EXPECT_FLOAT_EQ(Geometry.x, float(Next + 1));
		}
	}
	EXPECT_EQ(Next, vRects.size());
}

TEST_F(CGraphicsFrontendTest, MaterialGridSharesProjectionsAndExactPalettesWithoutReordering)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_MaterialGridVectors = 512;
	m_Probe.m_MaterialTextureSlots = 3;
	m_Probe.m_SpriteTextureSlots = 3;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Atlas(MakePixel());
	const auto First = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	const auto Second = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	ASSERT_TRUE(First.IsValid() && Second.IsValid());
	ASSERT_NE(First.Id(), Second.Id());
	const std::array<ColorRGBA, 4> aColors{ColorRGBA(1, 0, 0, 1), ColorRGBA(0, 1, 0, 1),
		ColorRGBA(0, 0, 1, 1), ColorRGBA(0.5f, -0.5f, 1.5f, 0.75f)};
	auto aCopy = aColors;
	IGraphics::SMaterialGrid Grid{{1, 2}, {4, -3}, {-2, 7}, 0.5f, {1, aColors}};
	Graphics.MapScreen(0, 0, 128, 64);
	Graphics.TextureSet(First);
	Graphics.QuadsBegin();
	Graphics.QuadsDrawMaterial(Grid);
	Graphics.MapScreen(-64, -16, 64, 16);
	Grid.m_Samples.m_Colors = aCopy;
	Grid.m_Origin = vec2(11, 12);
	Grid.m_X = vec2(-5, 6);
	Grid.m_Alpha = 0.25f;
	Graphics.QuadsDrawMaterial(Grid);
	// 同一地址的颜色只改变不到一个字节的量，不能按量化后的结果复用色表。
	aCopy[3].r = 0.5001f;
	Graphics.QuadsDrawMaterial(Grid);
	Graphics.QuadsEnd();
	Graphics.TextureSet(Second);
	Graphics.QuadsBegin();
	Graphics.QuadsDrawMaterial(Grid);
	Grid.m_Samples.m_Colors = aColors;
	Graphics.MapScreen(0, 0, 128, 64);
	Graphics.QuadsDrawMaterial(Grid);
	Grid.m_Samples.m_Colors = aCopy;
	Graphics.QuadsEnd();
	// 一格网格和普通图层都有六个顶点，前后均须独立提交。
	const IGraphics::SSpriteRect Rect{Second, {7, 9}, {10, 12}, {1, 1, 1, 1}, 0};
	Graphics.RenderSpriteRects({&Rect, 1});
	Graphics.QuadsBegin();
	Graphics.QuadsDrawMaterial(Grid);
	Graphics.QuadsEnd();
	aCopy[3].r = 0;
	m_pGraphics->Swap();

	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 3u);
	for(const auto *pDraw : vDraws)
	{
		ASSERT_NE(pDraw->m_pBatch, nullptr);
		EXPECT_EQ(pDraw->m_DrawNum, 6u);
	}
	const auto &Batch = *vDraws[0]->m_pBatch;
	ASSERT_TRUE(Batch.ValidGrid(512));
	ASSERT_EQ(Batch.m_Count, 5u);
	ASSERT_EQ(Batch.m_NumTextures, 2u);
	EXPECT_EQ(Batch.m_aTextures[0], First.Id());
	EXPECT_EQ(Batch.m_aTextures[1], Second.Id());
	EXPECT_EQ(Batch.m_pLayers, nullptr);
	ASSERT_EQ(Batch.GridVectorCount(), 21u);
	const auto *pData = Batch.m_pGridData;
	EXPECT_EQ(pData[0], vec4(1, 0, 0, 11));
	EXPECT_EQ(pData[4], vec4(0.5f, -0.5f, 1.5f, 0.75f));
	EXPECT_EQ(pData[8], vec4(0.5001f, -0.5f, 1.5f, 0.75f));
	EXPECT_EQ(pData[9], vec4(1.0f / 64, 1.0f / 16, 0, 0));
	EXPECT_EQ(pData[10], vec4(1.0f / 64, 1.0f / 32, -1, -1));
	EXPECT_EQ(pData[11], vec4(4, -3, -2, 7));
	EXPECT_EQ(pData[12], vec4(1, 2, 0.5f, 0));
	EXPECT_EQ(pData[13], vec4(-5, 6, -2, 7));
	EXPECT_EQ(pData[14], vec4(11, 12, 0.25f, 8));
	EXPECT_EQ(pData[16], vec4(11, 12, 0.25f, 264));
	EXPECT_EQ(pData[18], vec4(11, 12, 0.25f, 265));
	EXPECT_EQ(pData[20], vec4(11, 12, 0.25f, 1));
	const auto &RectBatch = *vDraws[1]->m_pBatch;
	ASSERT_EQ(RectBatch.m_Count, 1u);
	EXPECT_EQ(RectBatch.m_aTextures[0], Second.Id());
	EXPECT_EQ(RectBatch.m_GridDivisions, 0u);
	EXPECT_EQ(RectBatch.m_pGridData, nullptr);
	ASSERT_NE(RectBatch.m_pLayers, nullptr);
	EXPECT_EQ(RectBatch.ReadLayer(0).m_Geometry, vec4(5, 6, 0, 0));
	const auto &Last = *vDraws.back()->m_pBatch;
	ASSERT_TRUE(Last.ValidGrid(512));
	ASSERT_EQ(Last.m_Count, 1u);
	EXPECT_EQ(Last.m_aTextures[0], Second.Id());
	EXPECT_EQ(Last.m_pGridData[4], vec4(0.5001f, -0.5f, 1.5f, 0.75f));
}

TEST_F(CGraphicsFrontendTest, PaletteAndProjectionGrowthIsAtomicAtUniformLimit)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_MaterialGridVectors = 15;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Atlas(MakePixel());
	const auto Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	ASSERT_TRUE(Texture.IsValid());
	std::array<ColorRGBA, 4> aColors{};
	Graphics.TextureSet(Texture);
	Graphics.QuadsBegin();
	for(int i = 0; i < 3; ++i)
	{
		Graphics.MapScreen(0, 0, 64.f * (i + 1), 64);
		aColors[3] = ColorRGBA(1, 0, 0, 0.5f + i * 0.0001f);
		Graphics.QuadsDrawMaterial({{0, 0}, {1, 0}, {0, 1}, 1, {1, aColors}});
	}
	for(int i = 0; i < 5; ++i)
	{
		aColors.fill(ColorRGBA(0, 1, 0, 0.6f + i * 0.0001f));
		Graphics.QuadsDrawMaterial({{0, 0}, {1, 0}, {0, 1}, 0.75f, {1, std::span(aColors).first(1), IGraphics::SMaterialSamples::ELayout::SOLID}});
	}
	Graphics.QuadsEnd();
	m_pGraphics->Swap();

	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 4u);
	for(const auto *pDraw : vDraws)
	{
		ASSERT_NE(pDraw->m_pBatch, nullptr);
		ASSERT_TRUE(pDraw->m_pBatch->ValidGrid(15));
	}
	const auto &First = *vDraws[0]->m_pBatch;
	ASSERT_EQ(First.GridVectorCount(), 15u);
	EXPECT_FALSE(First.ValidGrid(14));
	EXPECT_EQ(First.m_pGridData[4].w, 0.5f);
	EXPECT_EQ(First.m_pGridData[8].w, 0.5f + 0.0001f);
	EXPECT_EQ(First.m_pGridData[14].w, 264.f);
	ASSERT_EQ(vDraws[1]->m_pBatch->GridVectorCount(), 8u);
	EXPECT_EQ(vDraws[1]->m_pBatch->m_pGridData[4].w, 0.5f + 2 * 0.0001f);
	int Next = 0;
	for(int i : {2, 3})
	{
		const auto &Batch = *vDraws[i]->m_pBatch;
		ASSERT_EQ(Batch.m_Count, i == 2 ? 4u : 1u);
		EXPECT_EQ(Batch.m_pGridData[0].w, -2.f);
		for(unsigned j = 0; j < Batch.m_Count; ++j, ++Next)
		{
			EXPECT_EQ(Batch.m_pGridData[3 + j * 3].z, 0.75f);
			EXPECT_EQ(Batch.m_pGridData[4 + j * 3], vec4(0, 1, 0, 0.6f + Next * 0.0001f));
		}
	}
}

TEST_F(CGraphicsFrontendTest, GridAndMotionReuseTextureSlotsInSubmissionOrderUntilFull)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_MaterialGridVectors = 512;
	m_Probe.m_MaterialTextureSlots = 3;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Atlas(MakePixel());
	std::array<IGraphics::CTextureHandle, 4> aTextures;
	for(auto &Texture : aTextures)
	{
		Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
		ASSERT_TRUE(Texture.IsValid());
	}
	const std::array<ColorRGBA, 4> aColors{};
	for(const bool Motion : {false, true})
	{
		for(const int Id : {1, 2, 0, 1, 0, 3, 1})
		{
			Graphics.TextureSet(aTextures[Id]);
			Graphics.QuadsBegin();
			if(Motion)
				Graphics.QuadsDrawTrail({{20, 10}, {8, -2}, {8, 4}, 0, 0, 1, 1, {1, 0, 0, 1}, 4});
			else
				Graphics.QuadsDrawMaterial({{0, 0}, {1, 0}, {0, 1}, 1, {1, aColors}});
			Graphics.QuadsEnd();
		}
	}
	m_pGraphics->Swap();
	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 4u);
	for(unsigned i = 0; i < vDraws.size(); ++i)
	{
		SCOPED_TRACE(i);
		const bool Motion = i >= 2;
		const bool Full = i % 2 == 0;
		const auto *pBatch = vDraws[i]->m_pBatch;
		ASSERT_NE(pBatch, nullptr);
		ASSERT_NE(pBatch->m_pGridData, nullptr);
		ASSERT_EQ(pBatch->m_NumTextures, Full ? 3u : 2u);
		ASSERT_EQ(pBatch->m_Count, Full ? 5u : 2u);
		EXPECT_EQ(pBatch->GridInstanceCount(), pBatch->m_Count * (Motion ? 4u : 1u));
		EXPECT_EQ(pBatch->m_aTextures[0], aTextures[Full ? 1 : 3].Id());
		EXPECT_EQ(pBatch->m_aTextures[1], aTextures[Full ? 2 : 1].Id());
		if(Full)
			EXPECT_EQ(pBatch->m_aTextures[2], aTextures[0].Id());
		constexpr float aSlots[] = {0, 1, 2, 0, 2};
		for(unsigned j = 0; j < pBatch->m_Count; ++j)
			EXPECT_EQ(pBatch->m_pGridData[Motion ? 5 + j * 4 : 7 + j * 2].w, aSlots[j]);
	}
}

TEST_F(CGraphicsFrontendTest, SharedRowsAndColumnsUseOriginalGridEvenOnSmallUniformBuffers)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	using ELayout = IGraphics::SMaterialSamples::ELayout;
	m_Probe.m_MaterialGridVectors = 21;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Atlas(MakePixel());
	const auto Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	ASSERT_TRUE(Texture.IsValid());
	std::array<ColorRGBA, 17> aColors;
	for(unsigned i = 0; i < aColors.size(); ++i)
		aColors[i] = ColorRGBA(i / 16.f, 0, 1, 1);
	Graphics.TextureSet(Texture);
	Graphics.QuadsBegin();
	for(auto Layout : {ELayout::COLUMNS, ELayout::ROWS})
	{
		IGraphics::SMaterialGrid Grid{{0, 0}, {16, 0}, {0, 16}, 1, {16, aColors, Layout}};
		Graphics.QuadsDrawMaterial(Grid);
		Grid.m_Samples.m_Colors = std::span(aColors).first(16);
		EXPECT_FALSE(Grid.Valid());
		Graphics.QuadsDrawMaterial(Grid);
	}
	Graphics.QuadsEnd();
	m_pGraphics->Swap();
	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 2u);
	for(unsigned i = 0; i < 2; ++i)
	{
		EXPECT_EQ(vDraws[i]->m_DrawNum, 6u * 16 * 16);
		const auto *pBatch = vDraws[i]->m_pBatch;
		ASSERT_NE(pBatch, nullptr);
		ASSERT_TRUE(pBatch->ValidGrid(21));
		EXPECT_FALSE(pBatch->ValidGrid(20));
		EXPECT_EQ(pBatch->m_pGridData[0], vec4(16, 0, i ? -2.f : -1.f, 19));
		for(unsigned j = 0; j < aColors.size(); ++j)
			EXPECT_EQ(pBatch->m_pGridData[j + 1], vec4(j / 16.f, 0, 1, 1));
	}
	EXPECT_TRUE(Submitted<CCommandBuffer::SCommand_Render>().empty());
}

TEST_F(CGraphicsFrontendTest, MaterialGridSplitsAtUniformAndInstanceLimitsWithoutDroppingCells)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_MaterialGridVectors = 512;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Atlas(MakePixel());
	const auto Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	ASSERT_TRUE(Texture.IsValid());
	Graphics.MapScreen(0, 0, 800, 600);
	Graphics.TextureSet(Texture);
	std::array<ColorRGBA, 17 * 17> aColors;
	aColors.fill(ColorRGBA(1, 1, 1, 1));
	IGraphics::SMaterialGrid Grid{{0, 0}, {16, 0}, {0, 16}, 1, {16, aColors}};
	Graphics.QuadsBegin();
	// 16 × 16 格的色表占 289 个向量，加头、投影和 110 个实例共占 511 个向量。
	// 第 111 个仍用这张色表，确保触发容量拆批，之后再用纯色触发实例数拆批。
	for(unsigned i = 0; i < 111; ++i)
	{
		Grid.m_Origin.x = static_cast<float>(i);
		Graphics.QuadsDrawMaterial(Grid);
	}
	Grid.m_Samples = {1, std::span(aColors).first(1), IGraphics::SMaterialSamples::ELayout::SOLID};
	for(unsigned i = 0; i <= TDraw::MAX_LAYERS; ++i)
	{
		Grid.m_Origin.x = static_cast<float>(111 + i);
		Graphics.QuadsDrawMaterial(Grid);
	}
	Graphics.QuadsEnd();
	m_pGraphics->Swap();

	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 4u);
	const unsigned aCounts[] = {110, 1, TDraw::MAX_LAYERS, 1};
	unsigned Next = 0;
	for(size_t i = 0; i < vDraws.size(); ++i)
	{
		const auto *pBatch = vDraws[i]->m_pBatch;
		ASSERT_NE(pBatch, nullptr);
		ASSERT_NE(pBatch->m_pGridData, nullptr);
		ASSERT_EQ(pBatch->m_Count, aCounts[i]);
		EXPECT_EQ(pBatch->m_GridDivisions, i < 2 ? 16u : 1u);
		EXPECT_EQ(vDraws[i]->m_DrawNum, i < 2 ? 1536u : 6u);
		const unsigned Start = i < 2 ? 291u : 2u;
		const unsigned Stride = i < 2 ? 2u : 3u;
		ASSERT_TRUE(pBatch->ValidGrid(512));
		ASSERT_EQ(pBatch->GridVectorCount(), Start + Stride * aCounts[i]);
		for(unsigned j = 0; j < aCounts[i]; ++j, ++Next)
			EXPECT_EQ(pBatch->m_pGridData[Start + Stride * j + 1].x, static_cast<float>(Next));
	}
	EXPECT_TRUE(Submitted<CCommandBuffer::SCommand_Render>().empty());
}

TEST_F(CGraphicsFrontendTest, MaterialTrailsUploadOneMotionPerSpriteAndPreserveSampleOrder)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_MaterialGridVectors = 11;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Atlas(MakePixel());
	const auto Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	ASSERT_TRUE(Texture.IsValid());
	Graphics.MapScreen(0, 0, 128, 64);
	Graphics.TextureSet(Texture);
	IGraphics::SMaterialTrail Trail{{7, 9}, {8, -2}, {-2, 6}, 0.5f, 1.5f, 0.4f, 0.25f, {1, 0, 0, 0.9f}, 3};
	Graphics.QuadsBegin();
	Graphics.QuadsDrawTrail(Trail);
	Trail.m_Tint = ColorRGBA(0, 0, 1, 0.3f);
	Trail.m_Center.x = 12;
	Graphics.QuadsDrawTrail(Trail);
	Graphics.QuadsDrawTrail(Trail);
	Trail.m_Steps = 4;
	Graphics.QuadsDrawTrail(Trail);
	Trail.m_Steps = 0;
	Graphics.QuadsDrawTrail(Trail);
	const std::array<ColorRGBA, 4> aColors{};
	Graphics.QuadsDrawMaterial({{0, 0}, {1, 0}, {0, 1}, 1, {1, aColors}});
	Graphics.QuadsEnd();
	// 同一条低透明度拖影在覆盖、叠加和深度目标上都必须保留原样本。
	Trail.m_Steps = 13;
	Trail.m_Weight = 0.001f;
	const auto Draw = [&] {
		Graphics.QuadsBegin();
		Graphics.QuadsDrawTrail(Trail);
		Graphics.QuadsEnd();
	};
	Graphics.BlendNone();
	Draw();
	Graphics.BlendAdditive();
	Draw();
	Graphics.BlendNormal();
	auto Target = Graphics.CreateRenderTargetWithDepth(128, 64);
	ASSERT_TRUE(Graphics.BeginRenderTarget(Target, ColorRGBA(0, 0, 0, 0)));
	Draw();
	Graphics.EndRenderTarget();
	Draw();
	Graphics.DestroyRenderTarget(&Target);
	m_pGraphics->Swap();

	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 8u);
	for(const auto *pDraw : vDraws)
		ASSERT_NE(pDraw->m_pBatch, nullptr);
	const auto &First = *vDraws[0]->m_pBatch;
	EXPECT_EQ(First.m_Count, 2u);
	EXPECT_EQ(First.GridInstanceCount(), 6u);
	EXPECT_EQ(First.GridVectorCount(), 10u);
	ASSERT_NE(First.m_pGridData, nullptr);
	EXPECT_EQ(First.m_pGridData[0], vec4(1, 3, 0, 2));
	EXPECT_EQ(First.m_pGridData[2], vec4(7, 9, 8, -2));
	EXPECT_EQ(First.m_pGridData[3], vec4(-2, 6, 0.5f, 1.5f));
	EXPECT_EQ(First.m_pGridData[4], vec4(1, 0, 0, 0.9f));
	EXPECT_EQ(First.m_pGridData[5], vec4(0.4f, 0.25f, 1, 0));
	EXPECT_EQ(First.m_pGridData[6], vec4(12, 9, 8, -2));
	EXPECT_EQ(First.m_pGridData[8], vec4(0, 0, 1, 0.3f));
	EXPECT_EQ(vDraws[1]->m_pBatch->GridInstanceCount(), 3u);
	EXPECT_EQ(vDraws[2]->m_pBatch->GridInstanceCount(), 4u);
	EXPECT_EQ(vDraws[3]->m_pBatch->m_TrailSteps, 0u);
	for(size_t i = 4; i < vDraws.size(); ++i)
	{
		const auto &Batch = *vDraws[i]->m_pBatch;
		ASSERT_TRUE(Batch.ValidGrid(11));
		EXPECT_EQ(Batch.GridInstanceCount(), 13u);
		EXPECT_EQ(Batch.m_pGridData[5], vec4(0.4f, 0.001f, i == 7 ? 1.f : 0.f, 0));
	}
}

TEST_F(CGraphicsFrontendTest, MixedUnitSpritesShareProjectionKeepPackedColorsAndSplitWithoutReordering)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_MaterialGridVectors = 512;
	m_Probe.m_MaterialTextureSlots = 5;
	m_Probe.m_QuadContainers = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Atlas(MakePixel());
	std::array<IGraphics::CTextureHandle, 5> aTextures;
	for(auto &Texture : aTextures)
	{
		Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
		ASSERT_TRUE(Texture.IsValid());
	}
	Graphics.MapScreen(-64, -16, 64, 16);
	Graphics.SetColor(ColorRGBA(1, 1, 1, 1));
	Graphics.QuadsSetSubset(0, 0, 1, 1);
	const int Unit = Graphics.CreateQuadContainer();
	ASSERT_EQ(Graphics.QuadContainerAddSprite(Unit, 1.f), 0);
	material::CUnitSpriteStream Stream;
	for(unsigned i = 0; i < 343; ++i)
	{
		const auto Tint = i % 5 == 4 ? ColorRGBA(1, 1, 1, 1) : ColorRGBA(0, 1, 0.5f, 0.25f);
		Stream.Add(Graphics, Unit, aTextures[i % 5], {{static_cast<float>(i), 4}, 9, -0.25f}, Tint);
	}
	Stream.Flush(Graphics, Unit);
	// 空提交不改变前一个包。同色的完整长段仍应只上传几何。
	Stream.Flush(Graphics, Unit);
	for(unsigned i = 0; i < 512; ++i)
		Stream.Add(Graphics, Unit, aTextures[1], {{0, 1}, 3, 0}, {1, 0, 0, 0.75f});
	Stream.Flush(Graphics, Unit);
	m_pGraphics->Swap();

	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 2u);
	unsigned Next = 0;
	for(const auto *pDraw : vDraws)
	{
		const auto *pBatch = pDraw->m_pBatch;
		ASSERT_NE(pBatch, nullptr);
		ASSERT_TRUE(pBatch->m_UnitSprites);
		ASSERT_TRUE(pBatch->ValidGrid(512));
		ASSERT_EQ(pBatch->m_Count, Next ? 3u : 340u);
		EXPECT_EQ(pBatch->GridVectorCount(), Next ? 7u : 512u);
		EXPECT_FALSE(pBatch->ValidGrid(pBatch->GridVectorCount() - 1));
		EXPECT_EQ(pDraw->m_State.m_WrapMode, EWrapMode::CLAMP);
		const auto *pData = pBatch->m_pGridData;
		ASSERT_NE(pData, nullptr);
		EXPECT_EQ(pData[1], vec4(1.0f / 64, 1.0f / 16, 0, 0));
		for(unsigned j = 0; j < pBatch->m_Count; ++j, ++Next)
		{
			EXPECT_EQ(pData[2 + j], vec4(static_cast<float>(Next), 4, 9, -0.25f));
			const auto &Pair = pData[2 + pBatch->m_Count + j / 2];
			const auto RG = static_cast<unsigned>(j % 2 ? Pair.z : Pair.x);
			const auto BA = static_cast<unsigned>(j % 2 ? Pair.w : Pair.y);
			ASSERT_LT(RG >> 16, pBatch->m_NumTextures);
			EXPECT_EQ(pBatch->m_aTextures[RG >> 16], aTextures[Next % 5].Id());
			EXPECT_EQ(RG & 65535u, Next % 5 == 4 ? 65535u : 255u);
			EXPECT_EQ(BA, Next % 5 == 4 ? 65535u : 32832u);
		}
	}
	const auto vSingle = Submitted<CCommandBuffer::SCommand_RenderQuadContainerAsSpriteMultiple>();
	ASSERT_EQ(vSingle.size(), 1u);
	EXPECT_EQ(vSingle[0]->m_DrawCount, 512u);
	EXPECT_NE(vSingle[0]->m_pRenderInfo, nullptr);
	EXPECT_EQ(vSingle[0]->m_pColoredSprites, nullptr);
	EXPECT_EQ(vSingle[0]->m_State.m_Texture, aTextures[1].Id());
}

TEST_F(CGraphicsFrontendTest, MaterialTrailFallbackBlendsFromFarthestToNearestWithFlippedHeight)
{
	g_Config.m_GfxQuadAsTriangle = 1;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Atlas(MakePixel());
	const auto Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	ASSERT_TRUE(Texture.IsValid());
	Graphics.MapScreen(0, 0, 128, 64);
	Graphics.TextureSet(Texture);
	Graphics.QuadsBegin();
	Graphics.QuadsDrawTrail({{20, 10}, {8, -2}, {8, 4}, 0, 0, 0.5f, 1, {1, 0, 0.5f, 1}, 3});
	Graphics.QuadsEnd();
	// 原始三个样本的透明度分别为 0.25、0.5、0.75 个量化单位，半个单位仍然向上取整。
	const IGraphics::SMaterialTrail Trail{{20, 10}, {8, -2}, {8, 4}, 0, 0, 1, 1.f / 255.f, {1, 0, 0.5f, 1}, 3};
	const auto Draw = [&] {
		Graphics.QuadsBegin();
		Graphics.QuadsDrawTrail(Trail);
		Graphics.QuadsEnd();
	};
	Graphics.BlendNone();
	Draw();
	Graphics.BlendNormal();
	Draw();
	SGraphicsHudCapture Capture;
	Capture.m_Measure = true;
	Capture.m_Scale = 2.f;
	Graphics.SetHudCapture(&Capture);
	Draw();
	Graphics.SetHudCapture(nullptr);
	m_pGraphics->Swap();

	const auto vFallback = Submitted<CCommandBuffer::SCommand_Render>();
	ASSERT_EQ(vFallback.size(), 4u);
	const auto *pRender = vFallback[0];
	ASSERT_EQ(pRender->m_PrimCount, 6u);
	const auto *pVertices = pRender->m_pVertices;
	ASSERT_NE(pVertices, nullptr);
	EXPECT_EQ(pVertices[0].m_Pos, vec2(10, 8));
	EXPECT_EQ(pVertices[2].m_Pos, vec2(18, 6));
	EXPECT_EQ(pVertices[12].m_Pos, vec2(14, 10));
	EXPECT_EQ(pVertices[0].m_Color, GL_SColor(255, 0, 128, 32));
	EXPECT_EQ(pVertices[6].m_Color, GL_SColor(255, 0, 128, 64));
	EXPECT_EQ(pVertices[12].m_Color, GL_SColor(255, 0, 128, 96));
	ASSERT_EQ(vFallback[1]->m_PrimCount, 6u);
	ASSERT_EQ(vFallback[2]->m_PrimCount, 4u);
	ASSERT_EQ(vFallback[3]->m_PrimCount, 6u);
	EXPECT_TRUE(Capture.Visible());
	const auto *pFull = vFallback[1]->m_pVertices;
	const auto *pVisible = vFallback[2]->m_pVertices;
	ASSERT_NE(pFull, nullptr);
	ASSERT_NE(pVisible, nullptr);
	EXPECT_EQ(pFull[0].m_Color.a, 0);
	for(int i = 0; i < 12; ++i)
	{
		EXPECT_EQ(pVisible[i].m_Color.a, 1);
		EXPECT_EQ(pVisible[i].m_Pos, pFull[i + 6].m_Pos);
		EXPECT_EQ(pVisible[i].m_Tex, pFull[i + 6].m_Tex);
		EXPECT_EQ(pVisible[i].m_Color, pFull[i + 6].m_Color);
	}
}

TEST_F(CGraphicsFrontendTest, MaterialGridOverDeviceCapacityFallsBackBetweenAdjacentInstances)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	g_Config.m_GfxQuadAsTriangle = 1;
	m_Probe.m_MaterialGridVectors = 12;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Atlas(MakePixel());
	const auto Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	ASSERT_TRUE(Texture.IsValid());
	Graphics.MapScreen(0, 0, 800, 600);
	Graphics.TextureSet(Texture);
	std::array<ColorRGBA, 9> aColors;
	aColors.fill(ColorRGBA(1, 1, 1, 1));
	aColors[0] = ColorRGBA(1.25f, 0.5f, -0.5f, 0.5f);
	aColors[4] = ColorRGBA(0, 0.25f, 0.75f, 1);
	aColors[8] = ColorRGBA(1, 1, 0, 0);
	const IGraphics::SMaterialGrid Large{{7, 9}, {8, 2}, {-2, 6}, 0.5f, {2, aColors}};
	const IGraphics::SMaterialGrid Small{{0, 0}, {1, 0}, {0, 1}, 1, {1, std::span(aColors).first(4)}};
	Graphics.QuadsBegin();
	Graphics.QuadsDrawMaterial(Small);
	Graphics.QuadsDrawMaterial(Large);
	Graphics.QuadsDrawMaterial(Small);
	Graphics.QuadsEnd();
	m_pGraphics->Swap();

	const auto vDraws = Submitted<TDraw>();
	const auto vFallback = Submitted<CCommandBuffer::SCommand_Render>();
	ASSERT_EQ(vDraws.size(), 2u);
	ASSERT_EQ(vFallback.size(), 1u);
	const auto *pRender = vFallback[0];
	EXPECT_EQ(vDraws[0]->m_pNext, pRender);
	EXPECT_EQ(pRender->m_pNext, vDraws[1]);
	EXPECT_EQ(pRender->m_State.m_Texture, Texture.Id());
	ASSERT_EQ(pRender->m_PrimType, EPrimitiveType::TRIANGLES);
	ASSERT_EQ(pRender->m_PrimCount, 8u);
	const auto *pVertices = pRender->m_pVertices;
	ASSERT_NE(pVertices, nullptr);
	EXPECT_EQ(pVertices[0].m_Pos, vec2(7, 9));
	EXPECT_EQ(pVertices[0].m_Color, GL_SColor(255, 128, 0, 64));
	EXPECT_EQ(pVertices[2].m_Pos, vec2(10, 13));
	EXPECT_EQ(pVertices[2].m_Tex, vec2(0.5f, 0.5f));
	EXPECT_EQ(pVertices[2].m_Color, GL_SColor(0, 64, 191, 128));
	EXPECT_EQ(pVertices[20].m_Pos, vec2(13, 17));
	EXPECT_EQ(pVertices[20].m_Tex, vec2(1, 1));
	EXPECT_EQ(pVertices[20].m_Color, GL_SColor(255, 255, 0, 0));
}

TEST_F(CGraphicsFrontendTest, TopLeftSpriteSlicesKeepSharedEndpointsAcrossWorldProjections)
{
	m_Probe.m_SpriteTextureSlots = 3;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Atlas(MakePixel());
	const auto Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	ASSERT_TRUE(Texture.IsValid());
	const IGraphics::SSpriteRect aSlices[] = {
		{Texture, {131136, 65568}, {32.375f, 16}, {1, 1, 1, 1}, 0, {0, 0, 0.75f, 1}, true},
		{Texture, {131168.375f, 65568}, {31.625f, 16}, {1, 1, 1, 1}, 0, {0.25f, 0, 0, 1}, true}};
	Graphics.MapScreen(131072, 65536, 131328, 65664);
	Graphics.RenderSpriteRects(aSlices);
	Graphics.MapScreen(131072, 65536, 131584, 65792);
	Graphics.RenderSpriteRects(aSlices);
	m_pGraphics->Swap();

	const auto vDraws = Submitted<CCommandBuffer::SCommand_RenderQuadContainerEx>();
	ASSERT_EQ(vDraws.size(), 1u);
	const auto *pBatch = vDraws.front()->m_pBatch;
	ASSERT_NE(pBatch, nullptr);
	ASSERT_EQ(pBatch->m_Count, 4u);
	for(int i : {0, 2})
	{
		const auto &Left = pBatch->ReadLayer(i);
		const auto &Right = pBatch->ReadLayer(i + 1);
		EXPECT_EQ(Left.m_Projection, i == 0 ? vec4(0, 0, -0.5f, -0.5f) : vec4(0, 0, -0.75f, -0.75f));
		EXPECT_EQ(Left.m_Geometry.x, Right.m_Projection.z);
		EXPECT_EQ(Left.m_Geometry.y, Right.m_Geometry.y);
		EXPECT_EQ(Right.m_Geometry, i == 0 ? vec4(0, -0.25f, 0, 0) : vec4(-0.5f, -0.625f, 0, 0));
		EXPECT_EQ(Left.m_Uv, aSlices[0].m_Uv);
		EXPECT_EQ(Right.m_Uv, aSlices[1].m_Uv);
	}
}

TEST_F(CGraphicsFrontendTest, TopLeftSpriteOnLegacyBackendUsesOriginalWorldVerticesAndMirroredUv)
{
	g_Config.m_GfxQuadAsTriangle = 0;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Atlas(MakePixel());
	const auto Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	ASSERT_TRUE(Texture.IsValid());
	Graphics.MapScreen(131072, 65536, 131328, 65664);
	const IGraphics::SSpriteRect Rect{Texture, {131168.375f, 65568}, {31.625f, 16}, {1, 1, 1, 1}, 0, {0.25f, 0, 0, 1}, true};
	Graphics.RenderSpriteRects({&Rect, 1});
	m_pGraphics->Swap();

	EXPECT_TRUE(Submitted<CCommandBuffer::SCommand_RenderQuadContainerEx>().empty());
	const auto vDraws = Submitted<CCommandBuffer::SCommand_Render>();
	ASSERT_EQ(vDraws.size(), 1u);
	const auto *pVertices = vDraws[0]->m_pVertices;
	ASSERT_NE(pVertices, nullptr);
	EXPECT_EQ(pVertices[0].m_Pos, Rect.m_Position);
	EXPECT_EQ(pVertices[2].m_Pos, vec2(131200, 65584));
	EXPECT_EQ(pVertices[0].m_Tex, vec2(0.25f, 0));
	EXPECT_EQ(pVertices[2].m_Tex, vec2(0, 1));
}

TEST_F(CGraphicsFrontendTest, HudSpriteRectUsesClippedCaptureAndDoesNotChangeFollowingWorldProjection)
{
	g_Config.m_GfxQuadAsTriangle = 0;
	m_Probe.m_SpriteTextureSlots = 3;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	Graphics.MapScreen(0, 0, 800, 600);
	COwnedImage Atlas(MakePixel());
	const auto Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	ASSERT_TRUE(Texture.IsValid());
	const IGraphics::SSpriteRect Rect{Texture, {250, 150}, {300, 200}, {1, 0.5f, 0, 1}, 0, {0.5f, 0, 1, 0.25f}};
	SGraphicsHudCapture Capture;
	Capture.m_Measure = true;
	Capture.m_Scale = 2.0f;
	Graphics.SetHudCapture(&Capture);
	Graphics.ClipEnable(200, 120, 120, 60);
	Graphics.RenderSpriteRects({&Rect, 1});
	Graphics.SetHudCapture(nullptr);
	Graphics.ClipDisable();
	Graphics.RenderSpriteRects({&Rect, 1});
	m_pGraphics->Swap();

	ASSERT_TRUE(Capture.Visible());
	EXPECT_EQ(Capture.m_Min, vec2(0.25f, 0.2f));
	EXPECT_EQ(Capture.m_Max, vec2(0.4f, 0.3f));
	const auto vHud = Submitted<CCommandBuffer::SCommand_Render>();
	ASSERT_EQ(vHud.size(), 1u);
	EXPECT_TRUE(vHud[0]->m_State.m_ClipEnable);
	EXPECT_EQ(vHud[0]->m_State.m_ClipW, 240);
	EXPECT_EQ(vHud[0]->m_pVertices[0].m_Tex, vec2(0.5f, 0));
	const auto vWorld = Submitted<CCommandBuffer::SCommand_RenderQuadContainerEx>();
	ASSERT_EQ(vWorld.size(), 1u);
	EXPECT_FALSE(vWorld[0]->m_State.m_ClipEnable);
	EXPECT_EQ(vWorld[0]->m_State.m_ScreenBR, vec2(800, 600));
	ASSERT_NE(vWorld[0]->m_pBatch, nullptr);
	EXPECT_EQ(vWorld[0]->m_pBatch->ReadLayer(0).m_Uv, Rect.m_Uv);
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
		material::CSolidMesh Mesh;
		qm_tee_trail::AppendVisible(Mesh, vFrame, {-1, -1}, {1200, 20});
		Mesh.Draw(*m_pGraphics);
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

TEST_F(CGraphicsFrontendTest, ImmutableMasksKeepCoverageAndShadingWhileOrdinaryTexturesStayRgba)
{
	m_Probe.m_MaskTextures = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->Swap();

	COwnedImage White, Gray;
	ASSERT_TRUE(White.Allocate(3, 1, CImageInfo::FORMAT_R));
	ASSERT_TRUE(Gray.Allocate(3, 1, CImageInfo::FORMAT_RA));
	const uint8_t aAlpha[] = {0, 135, 255};
	const uint8_t aShade[] = {0, 255, 121, 135, 255, 0};
	mem_copy(White.Image().m_pData, aAlpha, sizeof(aAlpha));
	mem_copy(Gray.Image().m_pData, aShade, sizeof(aShade));
	auto *pAlpha = White.Image().m_pData;
	auto *pShade = Gray.Image().m_pData;
	auto Color = m_pGraphics->LoadTextureRaw(Gray.Image(), 0);
	auto Mask = m_pGraphics->LoadTextureRawMove(White.Image(), IGraphics::TEXLOAD_MASK);
	SGraphicsUploadRelease Release{};
	IGraphics::CTextureHandle Shaded;
	ASSERT_TRUE(m_pGraphics->TryLoadTextureRawMoveOwned(Gray.Image(), IGraphics::TEXLOAD_MASK, "gray", Release, Shaded));
	EXPECT_EQ(White.Image().m_pData, nullptr);
	EXPECT_EQ(Gray.Image().m_pData, nullptr);
	m_pGraphics->Swap();

	const auto vCommands = Submitted<CCommandBuffer::SCommand_Texture_Create>();
	ASSERT_EQ(vCommands.size(), 3u);
	EXPECT_EQ(vCommands[0]->m_Flags, 0);
	const uint8_t aExpanded[] = {0, 0, 0, 255, 121, 121, 121, 135, 255, 255, 255, 0};
	EXPECT_EQ(mem_comp(vCommands[0]->m_pData, aExpanded, sizeof(aExpanded)), 0);
	EXPECT_EQ(vCommands[1]->m_Flags, TextureFlag::ALPHA_MASK);
	EXPECT_EQ(vCommands[1]->m_pData, pAlpha);
	EXPECT_EQ(vCommands[2]->m_Flags, TextureFlag::GRAY_ALPHA_MASK);
	EXPECT_EQ(vCommands[2]->m_pData, pShade);
	m_pGraphics->UnloadTexture(&Color);
	m_pGraphics->UnloadTexture(&Mask);
	m_pGraphics->UnloadTexture(&Shaded);
}

TEST_F(CGraphicsFrontendTest, LegacyMaskUploadExpandsWhitePixelsWithoutChangingAlpha)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->Swap();
	COwnedImage Image;
	ASSERT_TRUE(Image.Allocate(1, 1, CImageInfo::FORMAT_R));
	Image.Image().m_pData[0] = 23;
	auto Mask = m_pGraphics->LoadTextureRawMove(Image.Image(), IGraphics::TEXLOAD_MASK);
	m_pGraphics->Swap();
	const auto vCommands = Submitted<CCommandBuffer::SCommand_Texture_Create>();
	ASSERT_EQ(vCommands.size(), 1u);
	EXPECT_EQ(vCommands[0]->m_Flags, 0);
	const uint8_t aWhite[] = {255, 255, 255, 23};
	EXPECT_EQ(mem_comp(vCommands[0]->m_pData, aWhite, sizeof(aWhite)), 0);
	m_pGraphics->UnloadTexture(&Mask);
}

TEST_F(CGraphicsFrontendTest, WireMeshAndOrdinaryLinesPreserveEndpointColorsAndMarkerOrder)
{
	m_Probe.m_SolidStream = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->Swap();
	m_pGraphics->TextureClear();
	m_pGraphics->LinesBegin();
	m_pGraphics->SetColor2(ColorRGBA(1, 0, 0, 1), ColorRGBA(0, 1, 0, 1));
	const vec2 aPoints[] = {{1, 2}, {3, 4}};
	const std::array<int, 2> aEdges[] = {{1, 0}};
	m_pGraphics->LinesDrawSolid(aPoints, aEdges, 0.5f);
	const IGraphics::CLineItem Extra(7, 8, 9, 10);
	m_pGraphics->LinesDraw(&Extra, 1);
	m_pGraphics->LinesEnd();
	m_pGraphics->Swap();
	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
	unsigned Count = 0;
	for(const auto *pCmd = m_Probe.m_pSubmitted->Head(); pCmd; pCmd = pCmd->m_pNext)
	{
		if(pCmd->m_Cmd != CCommandBuffer::CMD_RENDER)
			continue;
		const auto &Draw = *static_cast<const CCommandBuffer::SCommand_Render *>(pCmd);
		ASSERT_EQ(Draw.m_PrimType, EPrimitiveType::LINES);
		ASSERT_NE(Draw.m_pSolid, nullptr);
		ASSERT_EQ(Draw.m_PrimCount, 6u);
		EXPECT_EQ(Draw.m_pSolid[0].m_Color, GL_SColor(255, 0, 0, 255));
		EXPECT_EQ(Draw.m_pSolid[1].m_Color, GL_SColor(0, 255, 0, 255));
		EXPECT_EQ(Draw.m_pSolid[0].m_Pos, aPoints[1]);
		EXPECT_EQ(Draw.m_pSolid[1].m_Pos, aPoints[0]);
		EXPECT_EQ(Draw.m_pSolid[2].m_Pos, vec2(0.5f, 2));
		EXPECT_EQ(Draw.m_pSolid[5].m_Pos, vec2(1, 2.5f));
		EXPECT_EQ(Draw.m_pSolid[9].m_Pos, vec2(3, 4.5f));
		EXPECT_EQ(Draw.m_pSolid[11].m_Pos, vec2(9, 10));
		++Count;
	}
	EXPECT_EQ(Count, 1u);
}

TEST_F(CGraphicsFrontendTest, SolidTrianglesKeepThreeVerticesAcrossStreamBoundaryAndEmptyLists)
{
	m_Probe.m_SolidStream = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->Swap();

	const size_t Limit = CCommandBuffer::MAX_VERTICES / 3;
	std::vector<IGraphics::TSolidTriangle> vMesh(Limit + 1);
	vMesh.front()[0] = {{1, 2}, {1, 2, 3, 4}};
	vMesh.back()[2] = {{5, 6}, {7, 8, 9, 10}};
	const IGraphics::SSolidTriangleList aLists[] = {{{}, {0, 0}}, {vMesh, {3, 4}}, {{vMesh.data(), 1}, {8, 9}}};
	m_pGraphics->TextureClear();
	m_pGraphics->TrianglesBegin();
	m_pGraphics->TrianglesDrawSolid(aLists);
	m_pGraphics->TrianglesEnd();
	m_pGraphics->Swap();
	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
	unsigned Index = 0;
	for(const auto *pCmd = m_Probe.m_pSubmitted->Head(); pCmd; pCmd = pCmd->m_pNext)
	{
		if(pCmd->m_Cmd != CCommandBuffer::CMD_RENDER)
			continue;
		const auto &Draw = *static_cast<const CCommandBuffer::SCommand_Render *>(pCmd);
		ASSERT_EQ(Draw.m_PrimType, EPrimitiveType::TRIANGLES);
		ASSERT_NE(Draw.m_pSolid, nullptr);
		if(Index++ == 0)
		{
			ASSERT_EQ(Draw.m_PrimCount, Limit);
			EXPECT_EQ(Draw.m_pSolid[0].m_Pos, vec2(4, 6));
			EXPECT_EQ(Draw.m_pSolid[0].m_Color, GL_SColor(1, 2, 3, 4));
		}
		else
		{
			ASSERT_EQ(Draw.m_PrimCount, 2u);
			EXPECT_EQ(Draw.m_pSolid[2].m_Pos, vec2(8, 10));
			EXPECT_EQ(Draw.m_pSolid[2].m_Color, GL_SColor(7, 8, 9, 10));
			EXPECT_EQ(Draw.m_pSolid[3].m_Pos, vec2(9, 11));
		}
	}
	EXPECT_EQ(Index, 2u);
}

TEST_F(CGraphicsFrontendTest, SolidStreamKeepsIntersectingGeometryAndSplitsFormatsAndBlendModes)
{
	m_Probe.m_SolidStream = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	g_Config.m_GfxQuadAsTriangle = 0;
	m_pGraphics->Swap();

	const qm_tee_trail::SQuad Across = {
		{{-10, 1}, {20, 2}, {20, 6}, {-10, 5}},
		{{1, 0, 0, 1}, {0, 1, 0, 0.5f}, {0, 0, 1, 0.25f}, {1, 1, 0, 0.75f}},
		false};
	auto Outside = Across;
	for(auto &Point : Outside.m_aPos)
		Point.y += 30;
	auto Glow = Across;
	Glow.m_Additive = true;
	const qm_tee_trail::SQuad aQuads[] = {Outside, Across, Glow, Outside, Glow, Across};
	material::CSolidMesh Mesh;
	qm_tee_trail::AppendVisible(Mesh, aQuads, {0, 0}, {10, 10});
	ASSERT_EQ(Mesh.Size(), 4u);
	Mesh.Draw(*m_pGraphics);
	Mesh.clear();

	// 相同混合模式的相邻压缩提交能合并，普通顶点不能拼进压缩数据。
	m_pGraphics->QuadsBegin();
	const IGraphics::TSolidQuad Solid = {{{{2, 3}, {1, 2, 3, 4}}, {}, {}, {}}};
	m_pGraphics->QuadsDrawSolid({&Solid, 1});
	const IGraphics::CQuadItem Next(0, 0, 2, 2);
	m_pGraphics->QuadsDrawTL(&Next, 1);
	m_pGraphics->QuadsEnd();
	m_pGraphics->Swap();

	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
	unsigned Index = 0;
	for(const auto *pCmd = m_Probe.m_pSubmitted->Head(); pCmd; pCmd = pCmd->m_pNext)
	{
		if(pCmd->m_Cmd != CCommandBuffer::CMD_RENDER)
			continue;
		const auto &Draw = *static_cast<const CCommandBuffer::SCommand_Render *>(pCmd);
		ASSERT_EQ(Draw.m_PrimType, EPrimitiveType::QUADS);
		EXPECT_EQ(Draw.m_State.m_BlendMode, Index == 1 ? EBlendMode::ADDITIVE : EBlendMode::ALPHA);
		if(Index < 3)
		{
			ASSERT_NE(Draw.m_pSolid, nullptr);
			EXPECT_EQ(Draw.m_pVertices, nullptr);
			ASSERT_EQ(Draw.m_PrimCount, Index == 0 ? 1u : 2u);
			EXPECT_EQ(Draw.m_pSolid[2].m_Pos, Across.m_aPos[2]);
			EXPECT_EQ(Draw.m_pSolid[2].m_Color, GL_SColor(255, 255, 0, 191));
			EXPECT_EQ(Draw.m_pSolid[3].m_Color, GL_SColor(0, 0, 255, 64));
			if(Index == 2)
				EXPECT_EQ(Draw.m_pSolid[4].m_Color, GL_SColor(1, 2, 3, 4));
		}
		else
		{
			EXPECT_EQ(Draw.m_pSolid, nullptr);
			EXPECT_NE(Draw.m_pVertices, nullptr);
		}
		++Index;
	}
	EXPECT_EQ(Index, 4u);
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

TEST_F(CGraphicsFrontendTest, RingInstancesKeepIndependentRotationTintAndSweepInSubmissionOrder)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->MapScreen(0, 0, 100, 100);
	IGraphics::SProceduralRingParams Ring{};
	Ring.m_Rect = {10.f, 20.f, 8.f, 4.f};
	Ring.m_Color = ColorRGBA(0.f, 0.5f, 1.f, 0.25f);
	Ring.m_RingEndAngle = 6.2831853f;
	m_pGraphics->RenderProceduralRing(Ring);
	Ring.m_Color = ColorRGBA(1.f, 0.f, 0.f, 0.5f);
	Ring.m_RingInnerRadius = 0.25f;
	Ring.m_RingStartAngle = -1.25f;
	Ring.m_RingEndAngle = 1.25f;
	Ring.m_Rotation = 1.5707963f;
	m_pGraphics->RenderProceduralRing(Ring);
	m_pGraphics->ClipEnable(1, 2, 20, 30);
	m_pGraphics->RenderProceduralRing(Ring);
	m_pGraphics->Clear(0.f, 0.f, 0.f, true);
	m_pGraphics->RenderProceduralRing(Ring);
	m_pGraphics->Swap();

	const auto vDraws = Submitted<CCommandBuffer::SCommand_RenderProceduralRing>();
	ASSERT_EQ(vDraws.size(), 3u);
	ASSERT_EQ(vDraws[0]->m_Count, 2u);
	EXPECT_EQ(vDraws[1]->m_Count, 1u);
	EXPECT_EQ(vDraws[2]->m_Count, 1u);
	EXPECT_FALSE(vDraws[0]->m_State.m_ClipEnable);
	EXPECT_TRUE(vDraws[1]->m_State.m_ClipEnable);
	const auto &First = vDraws[0]->m_pInstances[0];
	const auto &Second = vDraws[0]->m_pInstances[1];
	EXPECT_EQ(First.m_Pos01, vec4(10.f, 20.f, 18.f, 20.f));
	EXPECT_EQ(First.m_Pos23, vec4(18.f, 24.f, 10.f, 24.f));
	EXPECT_EQ(First.m_Color, GL_SColor(0, 128, 255, 64));
	EXPECT_EQ(First.m_Ring, vec4(0.f, 0.5f, 0.f, 6.2831853f));
	EXPECT_NEAR(Second.m_Pos01.x, 16.f, 0.0001f);
	EXPECT_NEAR(Second.m_Pos01.y, 18.f, 0.0001f);
	EXPECT_NEAR(Second.m_Pos23.x, 12.f, 0.0001f);
	EXPECT_NEAR(Second.m_Pos23.y, 26.f, 0.0001f);
	EXPECT_EQ(Second.m_Color, GL_SColor(255, 0, 0, 128));
	EXPECT_EQ(Second.m_Ring, vec4(0.25f, 0.5f, -1.25f, 1.25f));
}

TEST_F(CGraphicsFrontendTest, ProceduralInstancesOnlyMergeAcrossUnchangedPaletteAndTime)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	IGraphics::SProceduralEntityBatchParams Params{};
	IGraphics::SProceduralEntityInstance aCells[] = {
		{{-0.25f, 3.75f}, {31.75f, 35.75f}, {15, 201, 42, 255}},
		{{31.75f, 3.75f}, {63.75f, 35.75f}, {128, 101, 15, 255}},
	};
	m_pGraphics->RenderProceduralEntityBatch(Params, {});
	m_pGraphics->RenderProceduralEntityBatch(Params, std::span(aCells).first(1));
	m_pGraphics->RenderProceduralEntityBatch(Params, aCells);
	Params.m_aWallColors[1].w = 0.25f;
	m_pGraphics->RenderProceduralEntityBatch(Params, aCells);
	Params.m_Params0.x = 1.0f;
	m_pGraphics->RenderProceduralEntityBatch(Params, std::span(aCells).last(1));
	IGraphics::CProceduralEntitySurface Surface;
	std::vector<IGraphics::SProceduralEntityInstance> vCells{aCells[1]};
	Surface.Publish(vCells);
	const auto *pGeometry = Surface.Instances().data();
	const uint64_t Key = Surface.Key();
	m_pGraphics->RenderProceduralEntitySurface(Params, Surface);
	Surface.Recycle(vCells);
	aCells[1].m_Min = {};
	m_pGraphics->Swap();

	const auto vDraws = Submitted<CCommandBuffer::SCommand_RenderProceduralEntityBatch>();
	ASSERT_EQ(vDraws.size(), 4u);
	ASSERT_EQ(vDraws[3]->m_Count, 1u);
	EXPECT_EQ(vDraws[3]->m_pInstances, pGeometry);
	EXPECT_EQ(vDraws[3]->m_CacheKey, Key);
	EXPECT_NE(Key, 0u);
	ASSERT_EQ(vDraws[0]->m_Count, 3u);
	ASSERT_EQ(vDraws[1]->m_Count, 2u);
	ASSERT_EQ(vDraws[2]->m_Count, 1u);
	EXPECT_EQ(vDraws[0]->m_pInstances[0].m_Material, GL_SColor(15, 201, 42, 255));
	EXPECT_EQ(vDraws[0]->m_pInstances[1].m_Min, vec2(-0.25f, 3.75f));
	EXPECT_EQ(vDraws[0]->m_pInstances[2].m_Max, vec2(63.75f, 35.75f));
	EXPECT_EQ(vDraws[2]->m_pInstances[0].m_Min, vec2(31.75f, 3.75f));
	EXPECT_FLOAT_EQ(vDraws[0]->m_Params.m_aWallColors[1].w, 0.0f);
	EXPECT_FLOAT_EQ(vDraws[1]->m_Params.m_aWallColors[1].w, 0.25f);
	EXPECT_FLOAT_EQ(vDraws[1]->m_Params.m_Params0.x, 0.0f);
	EXPECT_FLOAT_EQ(vDraws[2]->m_Params.m_Params0.x, 1.0f);
}

TEST_F(CGraphicsFrontendTest, OversizedProceduralEntityBatchPreservesQuadOrderAcrossCommands)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	constexpr int MaxQuads = CCommandBuffer::MAX_VERTICES / 4;
	constexpr int TotalQuads = MaxQuads + 17;
	std::vector<IGraphics::SProceduralEntityInstance> vCells(TotalQuads);
	for(size_t Index = 0; Index < vCells.size(); ++Index)
	{
		const float X = static_cast<float>(Index);
		vCells[Index] = {{X, -1.75f}, {X + 0.25f, 2.0f}, {15, 200, static_cast<unsigned char>(Index), 255}};
	}
	IGraphics::SProceduralEntityBatchParams Params{};
	Params.m_Params0.x = 42.0f;
	m_pGraphics->RenderProceduralEntityBatch(Params, vCells);
	m_pGraphics->Swap();

	const auto vDraws = Submitted<CCommandBuffer::SCommand_RenderProceduralEntityBatch>();
	ASSERT_EQ(vDraws.size(), 2u);
	size_t Seen = 0;
	for(const auto *pBatch : vDraws)
	{
		ASSERT_GT(pBatch->m_Count, 0u);
		ASSERT_LE(pBatch->m_Count, static_cast<unsigned>(MaxQuads));
		ASSERT_LE(Seen + pBatch->m_Count, vCells.size());
		EXPECT_FLOAT_EQ(pBatch->m_Params.m_Params0.x, Params.m_Params0.x);
		for(size_t Index = 0; Index < pBatch->m_Count; ++Index)
		{
			const auto &Expected = vCells[Seen++];
			const auto &Actual = pBatch->m_pInstances[Index];
			ASSERT_EQ(Actual.m_Min, Expected.m_Min);
			ASSERT_EQ(Actual.m_Max, Expected.m_Max);
			ASSERT_EQ(Actual.m_Material, Expected.m_Material);
		}
	}
	EXPECT_EQ(Seen, vCells.size());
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
