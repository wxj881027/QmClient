#ifndef TEST_SUPPORT_METAL_RUNTIME_BACKEND_H
#define TEST_SUPPORT_METAL_RUNTIME_BACKEND_H

#include <engine/client/backend/backend_base.h>
#include <engine/client/backend/metal/backend_metal.h>
#include <engine/client/backend_sdl.h>
#include <engine/graphics.h>
#include <engine/storage.h>

#include <SDL3/SDL.h>
#include <SDL3/SDL_metal.h>
#include <gtest/gtest.h>
#include <test/test.h>

#include <array>
#include <atomic>
#include <cstdlib>
#include <memory>
#include <new>
#include <string>
#include <vector>

#if defined(CONF_PLATFORM_MACOS) && defined(CONF_BACKEND_METAL) && defined(CONF_BACKEND_METAL_READY)
namespace metal_runtime_test
{
	class CMetalRuntimeBackend
	{
		CCommandBuffer m_Commands{1024, 1024};
		SDL_Window *m_pWindow = nullptr;
		std::unique_ptr<CCommandProcessorFragment_GLBase> m_pBackend;
		std::unique_ptr<IStorage> m_pStorage;
		std::atomic<uint64_t> m_TextureMemoryUsage{0};
		std::atomic<uint64_t> m_BufferMemoryUsage{0};
		std::atomic<uint64_t> m_StreamMemoryUsage{0};
		std::atomic<uint64_t> m_StagingMemoryUsage{0};
		TTwGraphicsGpuList m_GpuList{};
		TGLBackendReadPresentedImageData m_ReadPresentedImageData;
		SBackendCapabilities m_Capabilities;
		std::string m_Error;

	public:
		~CMetalRuntimeBackend()
		{
			if(m_pBackend)
			{
				CCommandProcessorFragment_GLBase::SCommand_Shutdown Shutdown;
				m_pBackend->RunCommand(&Shutdown);
				CCommandProcessorFragment_GLBase::SCommand_PostShutdown PostShutdown;
				m_pBackend->RunCommand(&PostShutdown);
			}
			m_pBackend.reset();
			if(m_pWindow != nullptr)
				SDL_DestroyWindow(m_pWindow);
			SDL_QuitSubSystem(SDL_INIT_VIDEO);
		}

		bool Init()
		{
			if(!SDL_InitSubSystem(SDL_INIT_VIDEO))
			{
				m_Error = SDL_GetError();
				return false;
			}

			m_pWindow = SDL_CreateWindow("QmClient Metal runtime test", 32, 32, SDL_WINDOW_HIDDEN | SDL_WINDOW_METAL);
			if(m_pWindow == nullptr)
			{
				m_Error = SDL_GetError();
				return false;
			}

			CTestInfo TestInfo;
			m_pStorage = TestInfo.CreateTestStorage();
			if(!m_pStorage)
			{
				m_Error = "failed to create test storage";
				return false;
			}
			if(!m_pStorage->FileExists("shader/metal/qmclient.metallib", IStorage::TYPE_ALL))
			{
				m_Error = "Metal shader library is not visible from the data root";
				return false;
			}

			m_pBackend.reset(CreateMetalCommandProcessorFragment());
			if(!m_pBackend)
			{
				m_Error = "failed to create Metal command processor";
				return false;
			}

			std::array<char, 256> aVendor{};
			std::array<char, 256> aVersion{};
			std::array<char, 256> aRenderer{};
			int InitError = 0;
			const char *pErrorString = nullptr;
			CCommandProcessorFragment_GLBase::SCommand_PreInit PreInit;
			PreInit.m_pWindow = m_pWindow;
			PreInit.m_Width = 32;
			PreInit.m_Height = 32;
			PreInit.m_pVendorString = aVendor.data();
			PreInit.m_pVersionString = aVersion.data();
			PreInit.m_pRendererString = aRenderer.data();
			PreInit.m_pGpuList = &m_GpuList;
			PreInit.m_VSync = true;
			PreInit.m_pInitError = &InitError;
			PreInit.m_pErrStringPtr = &pErrorString;
			if(m_pBackend->RunCommand(&PreInit) != RUN_COMMAND_COMMAND_HANDLED || InitError != 0)
			{
				m_Error = pErrorString ? pErrorString : "Metal pre-init failed";
				return false;
			}

			CCommandProcessorFragment_GLBase::SCommand_Init Init;
			Init.m_pWindow = m_pWindow;
			Init.m_Width = 32;
			Init.m_Height = 32;
			Init.m_pStorage = m_pStorage.get();
			Init.m_pTextureMemoryUsage = &m_TextureMemoryUsage;
			Init.m_pBufferMemoryUsage = &m_BufferMemoryUsage;
			Init.m_pStreamMemoryUsage = &m_StreamMemoryUsage;
			Init.m_pStagingMemoryUsage = &m_StagingMemoryUsage;
			Init.m_pGpuList = &m_GpuList;
			Init.m_pReadPresentedImageDataFunc = &m_ReadPresentedImageData;
			Init.m_pCapabilities = &m_Capabilities;
			Init.m_pInitError = &InitError;
			Init.m_pErrStringPtr = &pErrorString;
			Init.m_pVendorString = aVendor.data();
			Init.m_pVersionString = aVersion.data();
			Init.m_pRendererString = aRenderer.data();
			Init.m_RequestedMajor = 0;
			Init.m_RequestedMinor = 0;
			Init.m_RequestedPatch = 0;
			Init.m_RequestedBackend = BACKEND_TYPE_METAL;
			Init.m_GlewMajor = 0;
			Init.m_GlewMinor = 0;
			Init.m_GlewPatch = 0;
			if(m_pBackend->RunCommand(&Init) != RUN_COMMAND_COMMAND_HANDLED || InitError != 0)
			{
				m_Error = pErrorString ? pErrorString : "Metal init failed";
				return false;
			}

			if(!m_Capabilities.m_RenderTargets || !m_Capabilities.m_ReadbackCompletionSignal || !m_Capabilities.m_RenderTargetGaussianBlur || !m_Capabilities.m_BackbufferCapture || !m_Capabilities.m_MediaIslandSdf || !m_Capabilities.m_RoundedRectSdf || !m_Capabilities.m_ProceduralRing.load(std::memory_order_acquire))
			{
				m_Error = "Metal did not publish P3/P4 SDF and procedural-ring capabilities";
				return false;
			}
			return true;
		}

		CCommandProcessorFragment_GLBase *Backend() const { return m_pBackend.get(); }
		void StartCommands(bool ContinuesOnOverlay = false)
		{
			m_Commands.m_ContinuesOnOverlay = ContinuesOnOverlay;
			m_pBackend->StartCommands(m_Commands);
		}
		bool ResizeWindow(int Width, int Height)
		{
			if(m_pWindow == nullptr || m_pBackend == nullptr)
				return false;
			if(!SDL_SetWindowSize(m_pWindow, Width, Height) || !SDL_SyncWindow(m_pWindow))
				return false;
			SDL_PumpEvents();
			CCommandBuffer::SCommand_Update_Viewport UpdateViewport;
			UpdateViewport.m_X = 0;
			UpdateViewport.m_Y = 0;
			if(!SDL_GetWindowSizeInPixels(m_pWindow, &UpdateViewport.m_DrawableWidth, &UpdateViewport.m_DrawableHeight))
				return false;
			UpdateViewport.m_Width = UpdateViewport.m_DrawableWidth;
			UpdateViewport.m_Height = UpdateViewport.m_DrawableHeight;
			UpdateViewport.m_ByResize = true;
			return m_pBackend->RunCommand(&UpdateViewport) == RUN_COMMAND_COMMAND_HANDLED;
		}

		bool DrawableSize(int &Width, int &Height) const
		{
			if(m_pWindow == nullptr)
				return false;
			return SDL_GetWindowSizeInPixels(m_pWindow, &Width, &Height) && Width > 0 && Height > 0;
		}

		bool ReadPresentedImageData(uint32_t &Width, uint32_t &Height, CImageInfo::EImageFormat &Format, std::vector<uint8_t> &vData) const
		{
			return m_ReadPresentedImageData && m_ReadPresentedImageData(Width, Height, Format, vData);
		}

		bool HasRoundedRectSdfTexture() const { return m_Capabilities.m_RoundedRectSdfTexture.load(std::memory_order_acquire); }
		unsigned TextGridVectors() const { return m_Capabilities.m_TextGridVectors; }
		bool HasSpriteLayers() const { return m_Capabilities.m_SpriteTextureSlots != 0; }
		bool HasTextStream() const { return m_Capabilities.m_TextStream; }
		bool HasTextOutlines() const { return m_Capabilities.m_TextOutlines; }
		bool HasProceduralEntityBatch() const { return m_Capabilities.m_ProceduralEntityBatch.load(std::memory_order_acquire); }
		bool HasProceduralRing() const { return m_Capabilities.m_ProceduralRing.load(std::memory_order_acquire); }
		const std::string &Error() const { return m_Error; }
	};

	inline bool RunCommand(CCommandProcessorFragment_GLBase *pBackend, const CCommandBuffer::SCommand *pCommand)
	{
		return pBackend->RunCommand(pCommand) == RUN_COMMAND_COMMAND_HANDLED;
	}

	inline bool CreateStandardQuad(CCommandProcessorFragment_GLBase *pBackend, float Width, float Height)
	{
		std::array<CCommandBuffer::SVertex, 4> aVertices{};
		aVertices[0].m_Pos = {0.0f, 0.0f};
		aVertices[1].m_Pos = {Width, 0.0f};
		aVertices[2].m_Pos = {Width, Height};
		aVertices[3].m_Pos = {0.0f, Height};
		for(CCommandBuffer::SVertex &Vertex : aVertices)
		{
			Vertex.m_Tex = {0.0f, 0.0f};
			Vertex.m_Color = {255, 255, 255, 255};
		}

		CCommandBuffer::SCommand_CreateBufferObject CreateBuffer;
		CreateBuffer.m_BufferIndex = 0;
		CreateBuffer.m_DeletePointer = false;
		CreateBuffer.m_pUploadData = aVertices.data();
		CreateBuffer.m_DataSize = sizeof(aVertices);
		CreateBuffer.m_Flags = IGraphics::EBufferObjectCreateFlags::BUFFER_OBJECT_CREATE_FLAGS_ONE_TIME_USE_BIT;
		if(!RunCommand(pBackend, &CreateBuffer))
			return false;

		std::array<SBufferContainerInfo::SAttribute, 3> aAttributes{};
		aAttributes[0] = {2, GRAPHICS_TYPE_FLOAT, false, reinterpret_cast<void *>(offsetof(CCommandBuffer::SVertex, m_Pos)), 0};
		aAttributes[1] = {2, GRAPHICS_TYPE_FLOAT, false, reinterpret_cast<void *>(offsetof(CCommandBuffer::SVertex, m_Tex)), 0};
		aAttributes[2] = {4, GRAPHICS_TYPE_UNSIGNED_BYTE, true, reinterpret_cast<void *>(offsetof(CCommandBuffer::SVertex, m_Color)), 0};
		CCommandBuffer::SCommand_CreateBufferContainer CreateContainer;
		CreateContainer.m_BufferContainerIndex = 0;
		CreateContainer.m_Stride = sizeof(CCommandBuffer::SVertex);
		CreateContainer.m_VertBufferBindingIndex = 0;
		CreateContainer.m_AttrCount = aAttributes.size();
		CreateContainer.m_pAttributes = aAttributes.data();
		return RunCommand(pBackend, &CreateContainer);
	}

	inline bool BeginBlackRenderTarget(CCommandProcessorFragment_GLBase *pBackend)
	{
		CCommandBuffer::SCommand_RenderTarget_Create Create;
		Create.m_TargetId = 0;
		Create.m_Width = 32;
		Create.m_Height = 32;
		if(!RunCommand(pBackend, &Create))
			return false;
		CCommandBuffer::SCommand_RenderTarget_Begin Begin;
		Begin.m_TargetId = 0;
		Begin.m_ClearColor = {0.0f, 0.0f, 0.0f, 1.0f};
		return RunCommand(pBackend, &Begin);
	}

	inline void ExpectHalves(CCommandProcessorFragment_GLBase *pBackend, vec3 Left, vec3 Right)
	{
		CCommandBuffer::SCommand_RenderTarget_End End;
		ASSERT_TRUE(RunCommand(pBackend, &End));
		CImageInfo Image;
		CCommandBuffer::SCommand_RenderTarget_Readback Readback;
		Readback.m_TargetId = 0;
		Readback.m_pImage = &Image;
		const bool Read = RunCommand(pBackend, &Readback);
		std::unique_ptr<uint8_t, decltype(&std::free)> pPixels(Image.m_pData, std::free);
		pBackend->EndCommands();
		ASSERT_TRUE(Read);
		ASSERT_NE(pPixels, nullptr);
		ASSERT_EQ(Image.m_Width, 32);
		ASSERT_EQ(Image.m_Height, 32);
		ASSERT_EQ(Image.m_Format, CImageInfo::FORMAT_RGBA);
		const auto LeftPixel = Image.PixelColor(8, 16);
		const auto RightPixel = Image.PixelColor(24, 16);
		EXPECT_FLOAT_EQ(LeftPixel.r, Left.x);
		EXPECT_FLOAT_EQ(LeftPixel.g, Left.y);
		EXPECT_FLOAT_EQ(LeftPixel.b, Left.z);
		EXPECT_FLOAT_EQ(RightPixel.r, Right.x);
		EXPECT_FLOAT_EQ(RightPixel.g, Right.y);
		EXPECT_FLOAT_EQ(RightPixel.b, Right.z);
	}

	inline void ExpectRedAndGreenHalves(CCommandProcessorFragment_GLBase *pBackend)
	{
		ExpectHalves(pBackend, {1.f, 0.f, 0.f}, {0.f, 1.f, 0.f});
	}
} // namespace metal_runtime_test
#endif

#endif
