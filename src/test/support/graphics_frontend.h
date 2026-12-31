#ifndef TEST_SUPPORT_GRAPHICS_FRONTEND_H
#define TEST_SUPPORT_GRAPHICS_FRONTEND_H

#include <engine/client/backend/graphics_backend_contract.h>
#include <engine/client/graphics_threaded.h>
#include <engine/engine.h>
#include <engine/shared/config.h>
#include <engine/storage.h>

#include <gtest/gtest.h>
#include <test/support/prediction_allocation_failure.h>
#include <test/test.h>

#include <cstdlib>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

// 单个测试后端工厂由生命周期测试提供。所有提交测试共享同一个线程内探针。
namespace graphics_frontend_test
{
	inline CImageInfo MakePixel()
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

	inline thread_local SFrameProbe *gs_pFrameProbe = nullptr;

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

#endif
