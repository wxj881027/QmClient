#include <engine/client/backend/backend_base.h>
#include <engine/client/backend/metal/backend_metal.h>
#include <engine/client/backend_sdl.h>
#include <engine/client/text_gradient.h>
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

#if defined(CONF_PLATFORM_MACOS) && defined(CONF_BACKEND_METAL) && defined(CONF_BACKEND_METAL_READY)
namespace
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

	bool RunCommand(CCommandProcessorFragment_GLBase *pBackend, const CCommandBuffer::SCommand *pCommand)
	{
		return pBackend->RunCommand(pCommand) == RUN_COMMAND_COMMAND_HANDLED;
	}

	bool RenderSolidQuad(CCommandProcessorFragment_GLBase *pBackend, float Width, float Height, CCommandBuffer::SColor Color)
	{
		std::array<CCommandBuffer::SVertex, 4> aVertices{};
		aVertices[0].m_Pos = {0.0f, 0.0f};
		aVertices[1].m_Pos = {Width, 0.0f};
		aVertices[2].m_Pos = {Width, Height};
		aVertices[3].m_Pos = {0.0f, Height};
		for(CCommandBuffer::SVertex &Vertex : aVertices)
			Vertex.m_Color = Color;

		CCommandBuffer::SCommand_Render Render;
		Render.m_State.m_BlendMode = EBlendMode::NONE;
		Render.m_State.m_Texture = -1;
		// 铺满整个目标，不需要裁剪；必须显式关闭，别让这个字段继承别的命令的状态。
		Render.m_State.m_ClipEnable = false;
		Render.m_State.m_ScreenTL = {0.0f, 0.0f};
		Render.m_State.m_ScreenBR = {Width, Height};
		Render.m_PrimType = EPrimitiveType::QUADS;
		Render.m_PrimCount = 1;
		Render.m_pVertices = aVertices.data();
		return RunCommand(pBackend, &Render);
	}

	std::array<CCommandBuffer::SVertex, 4> SdfQuadVertices(float Width, float Height)
	{
		std::array<CCommandBuffer::SVertex, 4> aVertices{};
		aVertices[0].m_Pos = {0.0f, 0.0f};
		aVertices[1].m_Pos = {Width, 0.0f};
		aVertices[2].m_Pos = {Width, Height};
		aVertices[3].m_Pos = {0.0f, Height};
		aVertices[0].m_Tex = {0.0f, 0.0f};
		aVertices[1].m_Tex = {1.0f, 0.0f};
		aVertices[2].m_Tex = {1.0f, 1.0f};
		aVertices[3].m_Tex = {0.0f, 1.0f};
		for(CCommandBuffer::SVertex &Vertex : aVertices)
			Vertex.m_Color = {255, 255, 255, 255};
		return aVertices;
	}

	bool RenderMediaIslandSdf(CCommandProcessorFragment_GLBase *pBackend, float Width, float Height, int BackdropTargetId)
	{
		auto aVertices = SdfQuadVertices(Width, Height);
		CCommandBuffer::SCommand_RenderMediaIslandSdf Render;
		Render.m_State.m_BlendMode = EBlendMode::ALPHA;
		Render.m_State.m_Texture = -1;
		Render.m_State.m_WrapMode = EWrapMode::CLAMP;
		// 岛屿铺满整块 32x32，不需要裁剪；显式关闭，避免被零面积的 scissor 整片裁掉。
		Render.m_State.m_ClipEnable = false;
		Render.m_State.m_ScreenTL = {0.0f, 0.0f};
		Render.m_State.m_ScreenBR = {Width, Height};
		Render.m_Params.Clear();
		Render.m_Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_RECT] = {0.0f, 0.0f, Width, Height};
		Render.m_Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_MAIN_RECT] = {0.0f, 0.0f, Width, Height};
		Render.m_Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_BACKGROUND] = {1.0f, 0.0f, 0.0f, 0.5f};
		Render.m_Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_MAIN_PARAMS] = {4.0f, 0.0f, 0.0f, 0.0f};
		Render.m_Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_METADATA] = {0.0f, static_cast<float>(IGraphics::CORNER_ALL), 0.0f, 1.0f};
		Render.m_Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_BACKDROP_UV] = {0.0f, 0.0f, 1.0f, 1.0f};
		Render.m_BackdropTargetId = BackdropTargetId;
		Render.m_PrimType = EPrimitiveType::QUADS;
		Render.m_PrimCount = 1;
		Render.m_pVertices = aVertices.data();
		return RunCommand(pBackend, &Render);
	}

	bool RenderRoundedRectSdf(CCommandProcessorFragment_GLBase *pBackend, float Width, float Height)
	{
		using TRounded = CCommandBuffer::SCommand_RenderRoundedRectSdf;
		TRounded Render;
		Render.m_State.m_BlendMode = EBlendMode::ALPHA;
		Render.m_State.m_Texture = -1;
		Render.m_State.m_ScreenTL = {0.0f, 0.0f};
		Render.m_State.m_ScreenBR = {Width, Height};
		Render.m_State.m_ClipEnable = true;
		Render.m_State.m_ClipX = 0;
		Render.m_State.m_ClipY = 0;
		Render.m_State.m_ClipW = static_cast<int>(Width / 2);
		Render.m_State.m_ClipH = static_cast<int>(Height);
		// 第一层蓝底，第二层绿色覆盖中间，第三层只画红色描边，三层都受同一裁剪约束。
		TRounded::SInstance aInstances[3];
		IGraphics::SRoundedRectSdfParams Params{};
		Params.m_Rect = {0.0f, 0.0f, Width, Height};
		Params.m_FillColor = {0.0f, 0.0f, 1.0f, 1.0f};
		Params.m_BorderColor = {1.0f, 0.0f, 0.0f, 1.0f};
		Params.m_CornerRadii = {4.0f, 4.0f, 4.0f, 4.0f};
		Params.m_Params = {2.0f, 1.0f, 0.0f, 0.0f};
		aInstances[0].Set(Params);
		Params.m_FillColor = {0.0f, 1.0f, 0.0f, 1.0f};
		Params.m_Params.z = 1.0f;
		aInstances[1].Set(Params);
		Params.m_GradientParams2.y = 1.0f;
		Params.m_FillColor = {1.0f, 0.0f, 0.0f, 1.0f};
		aInstances[2].Set(Params);
		Render.m_pInstances = aInstances;
		Render.m_Count = std::size(aInstances);
		return RunCommand(pBackend, &Render);
	}

	bool RenderProceduralRing(CCommandProcessorFragment_GLBase *pBackend, float Width, float Height, CCommandBuffer::SColor Color)
	{
		using SInstance = CCommandBuffer::SCommand_RenderProceduralRing::SInstance;
		SInstance aRings[]{
			{{0.0f, 0.0f, Width, 0.0f}, {Width, Height, 0.0f, Height}, {0.2f, 0.5f, 0.0f, 6.2831853f}, Color},
			{{0.0f, 0.0f, Width * 0.5f, 0.0f}, {Width * 0.5f, Height, 0.0f, Height}, {0.08f, 0.4f, 0.0f, 6.2831853f}, {255, 0, 0, 128}},
		};
		CCommandBuffer::SCommand_RenderProceduralRing Render;
		Render.m_State.m_BlendMode = EBlendMode::ALPHA;
		Render.m_State.m_WrapMode = EWrapMode::CLAMP;
		Render.m_State.m_Texture = -1;
		Render.m_State.m_ScreenTL = {0.0f, 0.0f};
		Render.m_State.m_ScreenBR = {Width, Height};
		Render.m_State.m_ClipEnable = false;
		Render.m_Count = std::size(aRings);
		Render.m_pInstances = aRings;
		return RunCommand(pBackend, &Render);
	}

	bool CreateStandardQuad(CCommandProcessorFragment_GLBase *pBackend, float Width, float Height)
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

	bool RenderQuadContainerEx(CCommandProcessorFragment_GLBase *pBackend, float Width, float Height, CCommandBuffer::SColorf Color)
	{
		if(!CreateStandardQuad(pBackend, Width, Height))
			return false;

		CCommandBuffer::SCommand_RenderQuadContainerEx Render;
		Render.m_State.m_BlendMode = EBlendMode::NONE;
		Render.m_State.m_Texture = -1;
		Render.m_State.m_WrapMode = EWrapMode::CLAMP;
		Render.m_State.m_ClipEnable = false;
		Render.m_State.m_ScreenTL = {0.0f, 0.0f};
		Render.m_State.m_ScreenBR = {Width, Height};
		Render.m_BufferContainerIndex = 0;
		Render.m_Rotation = 0.0f;
		Render.m_Center = {Width * 0.5f, Height * 0.5f};
		Render.m_VertexColor = Color;
		Render.m_DrawNum = 6;
		Render.m_pOffset = nullptr;
		return RunCommand(pBackend, &Render);
	}

	class CScopedUnavailableMetalDrawable
	{
		Method m_Method = nullptr;
		IMP m_Original = nullptr;
		static inline std::atomic<int> s_AcquireCount{0};

		static id ReturnUnavailable(id Layer, SEL)
		{
			auto ReadBool = reinterpret_cast<BOOL (*)(id, SEL)>(objc_msgSend);
			EXPECT_TRUE(ReadBool(Layer, sel_registerName("allowsNextDrawableTimeout")));
			++s_AcquireCount;
			return nullptr;
		}

	public:
		CScopedUnavailableMetalDrawable() = default;
		CScopedUnavailableMetalDrawable(const CScopedUnavailableMetalDrawable &) = delete;
		CScopedUnavailableMetalDrawable &operator=(const CScopedUnavailableMetalDrawable &) = delete;

		bool Install()
		{
			m_Method = class_getInstanceMethod(reinterpret_cast<Class>(objc_getClass("CAMetalLayer")), sel_registerName("nextDrawable"));
			if(m_Method == nullptr)
				return false;
			s_AcquireCount = 0;
			m_Original = method_setImplementation(m_Method, reinterpret_cast<IMP>(&ReturnUnavailable));
			return true;
		}

		~CScopedUnavailableMetalDrawable()
		{
			if(m_Method != nullptr)
				method_setImplementation(m_Method, m_Original);
		}

		int AcquireCount() const { return s_AcquireCount.load(); }
	};

	bool BeginBlackRenderTarget(CCommandProcessorFragment_GLBase *pBackend)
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

	void CreateTextMasks(CCommandProcessorFragment_GLBase *pBackend, uint8_t Fill, uint8_t Outline)
	{
		std::unique_ptr<uint8_t, decltype(&std::free)> pFill(static_cast<uint8_t *>(std::malloc(1)), std::free);
		std::unique_ptr<uint8_t, decltype(&std::free)> pOutline(static_cast<uint8_t *>(std::malloc(1)), std::free);
		ASSERT_NE(pFill, nullptr);
		ASSERT_NE(pOutline, nullptr);
		*pFill = Fill;
		*pOutline = Outline;
		CCommandBuffer::SCommand_TextTextures_Create Textures;
		Textures.m_Slot = 0;
		Textures.m_SlotOutline = 1;
		Textures.m_Width = Textures.m_Height = 1;
		Textures.m_pTextData = pFill.release();
		Textures.m_pTextOutlineData = pOutline.release();
		ASSERT_TRUE(RunCommand(pBackend, &Textures));
	}

	void CreateRedTexture(CCommandProcessorFragment_GLBase *pBackend)
	{
		std::unique_ptr<uint8_t, decltype(&std::free)> pPixel(static_cast<uint8_t *>(std::malloc(4)), std::free);
		ASSERT_NE(pPixel, nullptr);
		pPixel.get()[0] = 255;
		pPixel.get()[1] = 0;
		pPixel.get()[2] = 0;
		pPixel.get()[3] = 255;
		CCommandBuffer::SCommand_Texture_Create Create;
		Create.m_Slot = 0;
		Create.m_Width = 1;
		Create.m_Height = 1;
		Create.m_Flags = TextureFlag::NO_MIPMAPS;
		Create.m_pData = pPixel.release();
		ASSERT_TRUE(RunCommand(pBackend, &Create));
	}

	void ExpectHalves(CCommandProcessorFragment_GLBase *pBackend, vec3 Left, vec3 Right)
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

	void ExpectRedAndGreenHalves(CCommandProcessorFragment_GLBase *pBackend)
	{
		ExpectHalves(pBackend, {1.f, 0.f, 0.f}, {0.f, 1.f, 0.f});
	}
} // namespace

TEST(MetalBackendRuntime, RenderTargetGaussianBlurAndReadbackUseNativeGpu)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	CCommandProcessorFragment_GLBase *pBackend = Runtime.Backend();
	ASSERT_NE(pBackend, nullptr);

	Runtime.StartCommands();
	for(int TargetId = 0; TargetId < 3; ++TargetId)
	{
		CCommandBuffer::SCommand_RenderTarget_Create Create;
		Create.m_TargetId = TargetId;
		Create.m_Width = 16;
		Create.m_Height = 16;
		ASSERT_TRUE(RunCommand(pBackend, &Create));
	}

	CCommandBuffer::SCommand_RenderTarget_Begin BeginSource;
	BeginSource.m_TargetId = 0;
	BeginSource.m_ClearColor = {1.0f, 0.0f, 0.0f, 1.0f};
	ASSERT_TRUE(RunCommand(pBackend, &BeginSource));
	CCommandBuffer::SCommand_RenderTarget_End EndSource;
	ASSERT_TRUE(RunCommand(pBackend, &EndSource));

	IGraphics::SGaussianBlurParams Params;
	Params.m_Radius = 2;
	Params.m_Sigma = 1.0f;
	std::array<float, IGraphics::GAUSSIAN_BLUR_MAX_RADIUS + 1> aWeights{};
	ASSERT_TRUE(IGraphics::CalculateGaussianBlurKernel(Params, aWeights));

	CCommandBuffer::SCommand_RenderTarget_Begin BeginTemporary;
	BeginTemporary.m_TargetId = 1;
	BeginTemporary.m_ClearColor = {0.0f, 0.0f, 0.0f, 0.0f};
	CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass Horizontal;
	Horizontal.m_SourceTargetId = 0;
	Horizontal.m_Radius = Params.m_Radius;
	Horizontal.m_Horizontal = true;
	Horizontal.m_aWeights = aWeights;
	Horizontal.m_SourceSize = Horizontal.m_DestinationSize = ivec2(16, 16);
	CCommandBuffer::SCommand_RenderTarget_End EndTemporary;
	// 第一遍在同一命令链内省略清空，第二遍保留没有后继信息的独立命令路径。
	BeginTemporary.m_pNext = &Horizontal;
	Horizontal.m_pNext = &EndTemporary;
	ASSERT_TRUE(RunCommand(pBackend, &BeginTemporary));
	ASSERT_TRUE(RunCommand(pBackend, &Horizontal));
	ASSERT_TRUE(RunCommand(pBackend, &EndTemporary));

	CCommandBuffer::SCommand_RenderTarget_Begin BeginDestination;
	BeginDestination.m_TargetId = 2;
	BeginDestination.m_ClearColor = {0.0f, 0.0f, 0.0f, 0.0f};
	ASSERT_TRUE(RunCommand(pBackend, &BeginDestination));
	CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass Vertical;
	Vertical.m_SourceTargetId = 1;
	Vertical.m_Radius = Params.m_Radius;
	Vertical.m_Horizontal = false;
	Vertical.m_Pass = 1;
	Vertical.m_aWeights = aWeights;
	Vertical.m_SourceSize = Vertical.m_DestinationSize = ivec2(16, 16);
	ASSERT_TRUE(RunCommand(pBackend, &Vertical));
	CCommandBuffer::SCommand_RenderTarget_End EndDestination;
	ASSERT_TRUE(RunCommand(pBackend, &EndDestination));

	CImageInfo Image;
	CCommandBuffer::SCommand_RenderTarget_Readback Readback;
	Readback.m_TargetId = 2;
	Readback.m_pImage = &Image;
	ASSERT_TRUE(RunCommand(pBackend, &Readback));
	pBackend->EndCommands();

	ASSERT_NE(Image.m_pData, nullptr);
	ASSERT_EQ(Image.m_Width, 16);
	ASSERT_EQ(Image.m_Height, 16);
	ASSERT_EQ(Image.m_Format, CImageInfo::FORMAT_RGBA);
	const auto *pPixels = static_cast<const uint8_t *>(Image.m_pData);
	for(size_t i = 0; i < 16 * 16; ++i)
	{
		EXPECT_GE(pPixels[4 * i], 250);
		EXPECT_LE(pPixels[4 * i + 1], 2);
		EXPECT_LE(pPixels[4 * i + 2], 2);
		EXPECT_GE(pPixels[4 * i + 3], 250);
	}
	Image.Free();
}

TEST(MetalBackendRuntime, RenderTargetKeepsBothCommandBufferSlices)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	CCommandProcessorFragment_GLBase *pBackend = Runtime.Backend();
	ASSERT_NE(pBackend, nullptr);

	Runtime.StartCommands();
	CCommandBuffer::SCommand_RenderTarget_Create Create;
	Create.m_TargetId = 0;
	Create.m_Width = 16;
	Create.m_Height = 16;
	ASSERT_TRUE(RunCommand(pBackend, &Create));
	CCommandBuffer::SCommand_RenderTarget_Begin Begin;
	Begin.m_TargetId = Create.m_TargetId;
	Begin.m_ClearColor = {1.0f, 0.0f, 0.0f, 1.0f};
	ASSERT_TRUE(RunCommand(pBackend, &Begin));
	pBackend->EndCommands();

	Runtime.StartCommands();
	auto aVertices = SdfQuadVertices(8.0f, 16.0f);
	for(auto &Vertex : aVertices)
		Vertex.m_Color = {0, 255, 0, 255};
	CCommandBuffer::SCommand_Render Render;
	Render.m_State = {};
	Render.m_State.m_BlendMode = EBlendMode::NONE;
	Render.m_State.m_Texture = -1;
	Render.m_State.m_ScreenBR = {16.0f, 16.0f};
	Render.m_PrimType = EPrimitiveType::QUADS;
	Render.m_PrimCount = 1;
	Render.m_pVertices = aVertices.data();
	ASSERT_TRUE(RunCommand(pBackend, &Render));
	CCommandBuffer::SCommand_RenderTarget_End End;
	ASSERT_TRUE(RunCommand(pBackend, &End));

	CImageInfo Image;
	CCommandBuffer::SCommand_RenderTarget_Readback Readback;
	Readback.m_TargetId = Create.m_TargetId;
	Readback.m_pImage = &Image;
	const bool Read = RunCommand(pBackend, &Readback);
	pBackend->EndCommands();

	const std::unique_ptr<uint8_t, decltype(&std::free)> pPixels(Image.m_pData, &std::free);
	ASSERT_TRUE(Read);
	ASSERT_NE(pPixels, nullptr);
	ASSERT_EQ(Image.m_Width, 16U);
	ASSERT_EQ(Image.m_Height, 16U);
	ASSERT_EQ(Image.m_Format, CImageInfo::FORMAT_RGBA);
	const uint8_t *pLeft = pPixels.get() + (8U * Image.m_Width + 4U) * 4U;
	const uint8_t *pRight = pPixels.get() + (8U * Image.m_Width + 12U) * 4U;
	EXPECT_LE(pLeft[0], 2);
	EXPECT_GE(pLeft[1], 250);
	EXPECT_LE(pLeft[2], 2);
	EXPECT_GE(pLeft[3], 250);
	EXPECT_GE(pRight[0], 250);
	EXPECT_LE(pRight[1], 2);
	EXPECT_LE(pRight[2], 2);
	EXPECT_GE(pRight[3], 250);
}

TEST(MetalBackendRuntime, BackbufferCaptureAndTrySwapReadbacksShareNativePresentedFrame)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	CCommandProcessorFragment_GLBase *pBackend = Runtime.Backend();
	ASSERT_NE(pBackend, nullptr);

	Runtime.StartCommands();
	CCommandBuffer::SCommand_RenderTarget_Create Create;
	Create.m_TargetId = 0;
	Create.m_Width = 16;
	Create.m_Height = 16;
	ASSERT_TRUE(RunCommand(pBackend, &Create));
	CCommandBuffer::SCommand_Clear ClearGreen;
	ClearGreen.m_Color = {0.0f, 1.0f, 0.0f, 1.0f};
	ClearGreen.m_ForceClear = true;
	ASSERT_TRUE(RunCommand(pBackend, &ClearGreen));
	CCommandBuffer::SCommand_RenderTarget_CaptureBackbuffer Capture;
	Capture.m_TargetId = 0;
	ASSERT_TRUE(RunCommand(pBackend, &Capture));
	CImageInfo CapturedImage;
	CCommandBuffer::SCommand_RenderTarget_Readback Readback;
	Readback.m_TargetId = 0;
	Readback.m_pImage = &CapturedImage;
	ASSERT_TRUE(RunCommand(pBackend, &Readback));
	EXPECT_FALSE(pBackend->FramePresented());
	pBackend->EndCommands();

	ASSERT_NE(CapturedImage.m_pData, nullptr);
	const auto *pCapturedPixels = static_cast<const uint8_t *>(CapturedImage.m_pData);
	EXPECT_LE(pCapturedPixels[0], 2);
	EXPECT_GE(pCapturedPixels[1], 250);
	EXPECT_LE(pCapturedPixels[2], 2);
	CapturedImage.Free();

	Runtime.StartCommands();
	CImageInfo ScreenshotImage;
	bool Swapped = false;
	CCommandBuffer::SCommand_TrySwapAndScreenshot Screenshot;
	Screenshot.m_pImage = &ScreenshotImage;
	Screenshot.m_pSwapped = &Swapped;
	ASSERT_TRUE(RunCommand(pBackend, &Screenshot));
	ASSERT_TRUE(Swapped);
	CCommandBuffer::SColorf PixelColor;
	CCommandBuffer::SCommand_TrySwapAndReadPixel ReadPixel;
	ReadPixel.m_Position = {0, 0};
	ReadPixel.m_pColor = &PixelColor;
	ReadPixel.m_pSwapped = &Swapped;
	ASSERT_TRUE(RunCommand(pBackend, &ReadPixel));
	pBackend->EndCommands();

	ASSERT_NE(ScreenshotImage.m_pData, nullptr);
	const auto *pScreenshotPixels = static_cast<const uint8_t *>(ScreenshotImage.m_pData);
	EXPECT_LE(pScreenshotPixels[0], 2);
	EXPECT_GE(pScreenshotPixels[1], 250);
	EXPECT_LE(pScreenshotPixels[2], 2);
	EXPECT_NEAR(PixelColor.r, 0.0f, 0.01f);
	EXPECT_NEAR(PixelColor.g, 1.0f, 0.01f);
	EXPECT_NEAR(PixelColor.b, 0.0f, 0.01f);
	EXPECT_NEAR(PixelColor.a, 1.0f, 0.01f);
	uint32_t VideoWidth = 0;
	uint32_t VideoHeight = 0;
	CImageInfo::EImageFormat VideoFormat = static_cast<CImageInfo::EImageFormat>(-1);
	std::vector<uint8_t> vVideoData;
	ASSERT_TRUE(Runtime.ReadPresentedImageData(VideoWidth, VideoHeight, VideoFormat, vVideoData));
	EXPECT_EQ(VideoWidth, ScreenshotImage.m_Width);
	EXPECT_EQ(VideoHeight, ScreenshotImage.m_Height);
	EXPECT_EQ(VideoFormat, CImageInfo::FORMAT_RGBA);
	ASSERT_EQ(vVideoData.size(), static_cast<size_t>(VideoWidth) * VideoHeight * 4);
	EXPECT_LE(vVideoData[0], 2);
	EXPECT_GE(vVideoData[1], 250);
	EXPECT_LE(vVideoData[2], 2);
	ScreenshotImage.Free();
}

TEST(MetalBackendRuntime, DeferredTransfersKeepBothSourceVersionsAndOnlyTheWindowCommandPresents)
{
	std::array<CSemaphore, 2> aDone;
	std::array<COwnedImage, 2> aImages;
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	auto *pBackend = Runtime.Backend();
	Runtime.StartCommands();
	CCommandBuffer::SCommand_Clear Clear;
	Clear.m_Color = {0.f, 1.f, 0.f, 1.f};
	Clear.m_ForceClear = true;
	ASSERT_TRUE(RunCommand(pBackend, &Clear));
	CCommandBuffer::SCommand_RenderTarget_Create Create;
	Create.m_TargetId = 0;
	Create.m_Width = 5;
	Create.m_Height = 3;
	ASSERT_TRUE(RunCommand(pBackend, &Create));
	for(size_t i = 0; i < aImages.size(); ++i)
	{
		CCommandBuffer::SCommand_RenderTarget_Begin Begin;
		Begin.m_TargetId = 0;
		Begin.m_ClearColor = {i == 0 ? 1.f : 0.f, 0.f, i == 1 ? 1.f : 0.f, i == 0 ? 0.25f : 0.5f};
		ASSERT_TRUE(RunCommand(pBackend, &Begin));
		CCommandBuffer::SCommand_RenderTarget_End End;
		ASSERT_TRUE(RunCommand(pBackend, &End));
		CCommandBuffer::SCommand_RenderTarget_Readback Read;
		Read.m_TargetId = 0;
		Read.m_Extent = {3, 2};
		Read.m_pImage = &aImages[i].Image();
		Read.m_pCompletion = &aDone[i];
		ASSERT_TRUE(RunCommand(pBackend, &Read));
		EXPECT_EQ(Read.m_pCompletion, nullptr);
		EXPECT_FALSE(aDone[i].TryWait());
		EXPECT_FALSE(pBackend->FramePresented());
	}

	CCommandBuffer::SCommand_RenderTarget_ReadbackFlush Flush;
	ASSERT_TRUE(RunCommand(pBackend, &Flush));
	EXPECT_FALSE(pBackend->FramePresented());
	for(size_t i = 0; i < aImages.size(); ++i)
	{
		ASSERT_TRUE(aDone[i].TryWait());
		EXPECT_FALSE(aDone[i].TryWait());
		const auto &Image = aImages[i].Image();
		ASSERT_NE(Image.m_pData, nullptr);
		ASSERT_EQ(Image.m_Width, 3u);
		ASSERT_EQ(Image.m_Height, 2u);
		const auto Pixel = Image.PixelColor(2, 1);
		EXPECT_FLOAT_EQ(Pixel.r, i == 0 ? 1.f : 0.f);
		EXPECT_FLOAT_EQ(Pixel.b, i == 1 ? 1.f : 0.f);
		EXPECT_NEAR(Pixel.a, i == 0 ? 0.25f : 0.5f, 1.f / 255.f);
	}
	// 提前结算不获取 drawable，也不清掉之前画好的窗口。
	bool Swapped = false;
	COwnedImage Window;
	CCommandBuffer::SCommand_TrySwapAndScreenshot Screenshot;
	Screenshot.m_pImage = &Window.Image();
	Screenshot.m_pSwapped = &Swapped;
	ASSERT_TRUE(RunCommand(pBackend, &Screenshot));
	ASSERT_TRUE(Swapped);
	pBackend->EndCommands();
	ASSERT_NE(Window.Image().m_pData, nullptr);
	EXPECT_FLOAT_EQ(Window.Image().PixelColor(0, 0).g, 1.f);
}

TEST(MetalBackendRuntime, AbortReleasesOutputAndShutdownSettlesTheLastTransferWithoutASwap)
{
	CSemaphore Aborted, Finished;
	COwnedImage AbortedImage, FinishedImage;
	{
		CMetalRuntimeBackend Runtime;
		ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
		auto *pBackend = Runtime.Backend();
		Runtime.StartCommands();
		ASSERT_TRUE(BeginBlackRenderTarget(pBackend));
		CCommandBuffer::SCommand_RenderTarget_End End;
		ASSERT_TRUE(RunCommand(pBackend, &End));
		CCommandBuffer::SCommand_RenderTarget_Readback Read;
		Read.m_TargetId = 0;
		Read.m_pImage = &AbortedImage.Image();
		Read.m_pCompletion = &Aborted;
		ASSERT_TRUE(RunCommand(pBackend, &Read));
		pBackend->AbortReadbacks();
		ASSERT_TRUE(Aborted.TryWait());
		ASSERT_TRUE(AbortedImage.AllocateRgba(1, 1));
		AbortedImage.Image().m_pData[0] = 92;
		Read.m_pImage = &FinishedImage.Image();
		Read.m_pCompletion = &Finished;
		ASSERT_TRUE(RunCommand(pBackend, &Read));
		pBackend->EndCommands();
		EXPECT_FALSE(pBackend->FramePresented());
	}
	EXPECT_FALSE(Aborted.TryWait());
	ASSERT_NE(AbortedImage.Image().m_pData, nullptr);
	EXPECT_EQ(AbortedImage.Image().m_pData[0], 92);
	ASSERT_TRUE(Finished.TryWait());
	EXPECT_FALSE(Finished.TryWait());
	ASSERT_NE(FinishedImage.Image().m_pData, nullptr);
	EXPECT_EQ(FinishedImage.Image().m_Width, 32u);
}

TEST(MetalBackendRuntime, NormalSwapDoesNotRetainDrawableForDeferredReadback)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	CCommandProcessorFragment_GLBase *pBackend = Runtime.Backend();
	ASSERT_NE(pBackend, nullptr);

	Runtime.StartCommands();
	CCommandBuffer::SCommand_Clear ClearGreen;
	ClearGreen.m_Color = {0.0f, 1.0f, 0.0f, 1.0f};
	ClearGreen.m_ForceClear = true;
	ASSERT_TRUE(RunCommand(pBackend, &ClearGreen));
	CCommandBuffer::SCommand_Swap Swap;
	ASSERT_TRUE(RunCommand(pBackend, &Swap));
	pBackend->EndCommands();
	Runtime.StartCommands();
	pBackend->EndCommands();

	uint32_t Width = 0;
	uint32_t Height = 0;
	CImageInfo::EImageFormat Format = static_cast<CImageInfo::EImageFormat>(-1);
	std::vector<uint8_t> vData;
	EXPECT_FALSE(Runtime.ReadPresentedImageData(Width, Height, Format, vData));
}

TEST(MetalBackendRuntime, DeferredPixelSamplesKeepTheirOwnFrameWithoutAScreenshot)
{
	CFramePixelSamples Samples;
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	auto *pBackend = Runtime.Backend();
	ASSERT_NE(pBackend, nullptr);
	std::array<uint64_t, 3> aTickets{};
	for(int i = 0; i < 3; ++i)
	{
		Runtime.StartCommands();
		CCommandBuffer::SCommand_Clear Clear;
		Clear.m_Color = {i == 0 ? 1.0f : 0.0f, i == 1 ? 1.0f : 0.0f, i == 2 ? 1.0f : 0.0f, 1.0f};
		Clear.m_ForceClear = true;
		ASSERT_TRUE(RunCommand(pBackend, &Clear));
		CCommandBuffer::SCommand_Swap Swap;
		Swap.m_PixelSample = Samples.Request(ivec2(1, 2));
		aTickets[i] = Swap.m_PixelSample.m_Ticket;
		ASSERT_TRUE(RunCommand(pBackend, &Swap));
		pBackend->EndCommands();
	}
	// 帧槽轮转到原提交时已知对应的 GPU 写入完成，不用固定时间等待。
	for(int i = 0; i < 3; ++i)
	{
		Runtime.StartCommands();
		CCommandBuffer::SCommand_Clear Clear;
		Clear.m_Color = {0, 0, 0, 1};
		Clear.m_ForceClear = true;
		ASSERT_TRUE(RunCommand(pBackend, &Clear));
		pBackend->EndCommands();
		ColorRGBA Pixel;
		ASSERT_TRUE(Samples.Read(aTickets[i], Pixel));
		EXPECT_FLOAT_EQ(Pixel.r, i == 0 ? 1.0f : 0.0f);
		EXPECT_FLOAT_EQ(Pixel.g, i == 1 ? 1.0f : 0.0f);
		EXPECT_FLOAT_EQ(Pixel.b, i == 2 ? 1.0f : 0.0f);
	}
	uint32_t Width = 0;
	uint32_t Height = 0;
	CImageInfo::EImageFormat Format{};
	std::vector<uint8_t> vData;
	EXPECT_FALSE(Runtime.ReadPresentedImageData(Width, Height, Format, vData));
}

TEST(MetalBackendRuntime, NormalSwapInvalidatesEarlierPresentedReadback)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	CCommandProcessorFragment_GLBase *pBackend = Runtime.Backend();
	ASSERT_NE(pBackend, nullptr);

	Runtime.StartCommands();
	CCommandBuffer::SCommand_Clear ClearRed;
	ClearRed.m_Color = {1.0f, 0.0f, 0.0f, 1.0f};
	ClearRed.m_ForceClear = true;
	ASSERT_TRUE(RunCommand(pBackend, &ClearRed));
	CImageInfo FirstImage;
	bool FirstSwapped = false;
	CCommandBuffer::SCommand_TrySwapAndScreenshot FirstScreenshot;
	FirstScreenshot.m_pImage = &FirstImage;
	FirstScreenshot.m_pSwapped = &FirstSwapped;
	ASSERT_TRUE(RunCommand(pBackend, &FirstScreenshot));
	pBackend->EndCommands();
	ASSERT_TRUE(FirstSwapped);
	ASSERT_NE(FirstImage.m_pData, nullptr);
	EXPECT_GE(static_cast<const uint8_t *>(FirstImage.m_pData)[0], 250);
	FirstImage.Free();

	Runtime.StartCommands();
	CCommandBuffer::SCommand_Clear ClearGreen;
	ClearGreen.m_Color = {0.0f, 1.0f, 0.0f, 1.0f};
	ClearGreen.m_ForceClear = true;
	ASSERT_TRUE(RunCommand(pBackend, &ClearGreen));
	CCommandBuffer::SCommand_Swap Swap;
	ASSERT_TRUE(RunCommand(pBackend, &Swap));
	pBackend->EndCommands();
	Runtime.StartCommands();
	pBackend->EndCommands();

	uint32_t Width = 0;
	uint32_t Height = 0;
	CImageInfo::EImageFormat Format = static_cast<CImageInfo::EImageFormat>(-1);
	std::vector<uint8_t> vData;
	EXPECT_FALSE(Runtime.ReadPresentedImageData(Width, Height, Format, vData));
}

TEST(MetalBackendRuntime, ReadPixelSwapInvalidatesEarlierPresentedReadbackWithoutVideoCapture)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	CCommandProcessorFragment_GLBase *pBackend = Runtime.Backend();
	ASSERT_NE(pBackend, nullptr);

	Runtime.StartCommands();
	CCommandBuffer::SCommand_Clear ClearRed;
	ClearRed.m_Color = {1.0f, 0.0f, 0.0f, 1.0f};
	ClearRed.m_ForceClear = true;
	ASSERT_TRUE(RunCommand(pBackend, &ClearRed));
	CImageInfo FirstImage;
	bool FirstSwapped = false;
	CCommandBuffer::SCommand_TrySwapAndScreenshot FirstScreenshot;
	FirstScreenshot.m_pImage = &FirstImage;
	FirstScreenshot.m_pSwapped = &FirstSwapped;
	ASSERT_TRUE(RunCommand(pBackend, &FirstScreenshot));
	pBackend->EndCommands();
	ASSERT_TRUE(FirstSwapped);
	FirstImage.Free();

	Runtime.StartCommands();
	CCommandBuffer::SCommand_Clear ClearGreen;
	ClearGreen.m_Color = {0.0f, 1.0f, 0.0f, 1.0f};
	ClearGreen.m_ForceClear = true;
	ASSERT_TRUE(RunCommand(pBackend, &ClearGreen));
	CCommandBuffer::SColorf PixelColor;
	bool Swapped = false;
	CCommandBuffer::SCommand_TrySwapAndReadPixel ReadPixel;
	ReadPixel.m_Position = {0, 0};
	ReadPixel.m_pColor = &PixelColor;
	ReadPixel.m_pSwapped = &Swapped;
	ASSERT_TRUE(RunCommand(pBackend, &ReadPixel));
	pBackend->EndCommands();
	Runtime.StartCommands();
	pBackend->EndCommands();
	ASSERT_TRUE(Swapped);
	EXPECT_NEAR(PixelColor.r, 0.0f, 0.01f);
	EXPECT_NEAR(PixelColor.g, 1.0f, 0.01f);

	uint32_t Width = 0;
	uint32_t Height = 0;
	CImageInfo::EImageFormat Format = static_cast<CImageInfo::EImageFormat>(-1);
	std::vector<uint8_t> vData;
	EXPECT_FALSE(Runtime.ReadPresentedImageData(Width, Height, Format, vData));
}

TEST(MetalBackendRuntime, RoundedBatchKeepsImageAndDistanceFieldTintIndependent)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	ASSERT_TRUE(Runtime.HasRoundedRectSdfTexture());
	auto *pBackend = Runtime.Backend();

	Runtime.StartCommands();
	ASSERT_TRUE(BeginBlackRenderTarget(pBackend));
	ASSERT_NO_FATAL_FAILURE(CreateRedTexture(pBackend));

	// 同一图像左边按图片画红色，右边把红通道当作距离值，只使用绿色填充。
	using TRounded = CCommandBuffer::SCommand_RenderRoundedRectSdf;
	TRounded::SInstance aInstances[2];
	IGraphics::SRoundedRectSdfParams Params{};
	Params.m_Rect = {0.f, 0.f, 16.f, 32.f};
	Params.m_FillColor = {0.f, 1.f, 0.f, 1.f};
	Params.m_CornerRadii = {4.f, 4.f, 4.f, 4.f};
	Params.m_Params = {0.f, 1.f, 1.f, 0.f};
	Params.m_TextureParams0 = {1.f, 1.f / 16.f, 1.f / 32.f, 0.5f};
	Params.m_TextureParams1 = {0.5f, 1.f, 1.f, 0.f};
	aInstances[0].Set(Params);
	Params.m_Rect.x = 16.f;
	Params.m_TextureParams0.x = 2.f;
	aInstances[1].Set(Params);

	TRounded Draw;
	Draw.m_State = {};
	Draw.m_State.m_BlendMode = EBlendMode::ALPHA;
	Draw.m_State.m_WrapMode = EWrapMode::CLAMP;
	Draw.m_State.m_Texture = 0;
	Draw.m_State.m_ScreenBR = {32.f, 32.f};
	Draw.m_pInstances = aInstances;
	Draw.m_Count = std::size(aInstances);
	Draw.m_Textured = true;
	ASSERT_TRUE(RunCommand(pBackend, &Draw));
	ExpectRedAndGreenHalves(pBackend);
}

TEST(MetalBackendRuntime, QmSdfPipelinesRenderBackdropAlphaAndClip)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	CCommandProcessorFragment_GLBase *pBackend = Runtime.Backend();
	ASSERT_NE(pBackend, nullptr);

	Runtime.StartCommands();
	CCommandBuffer::SCommand_RenderTarget_Create CreateBackdrop;
	CreateBackdrop.m_TargetId = 0;
	CreateBackdrop.m_Width = 32;
	CreateBackdrop.m_Height = 32;
	ASSERT_TRUE(RunCommand(pBackend, &CreateBackdrop));
	CCommandBuffer::SCommand_RenderTarget_Begin BeginBackdrop;
	BeginBackdrop.m_TargetId = 0;
	BeginBackdrop.m_ClearColor = {0.0f, 0.0f, 1.0f, 1.0f};
	ASSERT_TRUE(RunCommand(pBackend, &BeginBackdrop));
	CCommandBuffer::SCommand_RenderTarget_End EndBackdrop;
	ASSERT_TRUE(RunCommand(pBackend, &EndBackdrop));
	CCommandBuffer::SCommand_Clear Clear;
	Clear.m_Color = {0.0f, 0.0f, 0.0f, 1.0f};
	Clear.m_ForceClear = true;
	ASSERT_TRUE(RunCommand(pBackend, &Clear));
	ASSERT_TRUE(RenderMediaIslandSdf(pBackend, 32.0f, 32.0f, 0));
	CImageInfo MediaImage;
	bool Swapped = false;
	CCommandBuffer::SCommand_TrySwapAndScreenshot MediaScreenshot;
	MediaScreenshot.m_pImage = &MediaImage;
	MediaScreenshot.m_pSwapped = &Swapped;
	ASSERT_TRUE(RunCommand(pBackend, &MediaScreenshot));
	ASSERT_TRUE(Swapped);
	pBackend->EndCommands();

	ASSERT_NE(MediaImage.m_pData, nullptr);
	const auto *pMediaPixels = static_cast<const uint8_t *>(MediaImage.m_pData);
	const size_t MediaCenter = (16U * MediaImage.m_Width + 16U) * 4U;
	EXPECT_NEAR(pMediaPixels[MediaCenter + 0], 128, 3);
	EXPECT_LE(pMediaPixels[MediaCenter + 1], 2);
	EXPECT_NEAR(pMediaPixels[MediaCenter + 2], 128, 3);
	EXPECT_GE(pMediaPixels[MediaCenter + 3], 250);
	MediaImage.Free();

	Swapped = false;
	Runtime.StartCommands();
	ASSERT_TRUE(RunCommand(pBackend, &Clear));
	ASSERT_TRUE(RenderRoundedRectSdf(pBackend, 32.0f, 32.0f));
	CImageInfo RoundedRectImage;
	CCommandBuffer::SCommand_TrySwapAndScreenshot RoundedRectScreenshot;
	RoundedRectScreenshot.m_pImage = &RoundedRectImage;
	RoundedRectScreenshot.m_pSwapped = &Swapped;
	ASSERT_TRUE(RunCommand(pBackend, &RoundedRectScreenshot));
	ASSERT_TRUE(Swapped);
	pBackend->EndCommands();

	ASSERT_NE(RoundedRectImage.m_pData, nullptr);
	const auto *pRoundedRectPixels = static_cast<const uint8_t *>(RoundedRectImage.m_pData);
	const size_t ClippedCenter = (16U * RoundedRectImage.m_Width + 8U) * 4U;
	const size_t ClearCenter = (16U * RoundedRectImage.m_Width + 24U) * 4U;
	EXPECT_LE(pRoundedRectPixels[ClippedCenter + 0], 2);
	EXPECT_GE(pRoundedRectPixels[ClippedCenter + 1], 250);
	EXPECT_LE(pRoundedRectPixels[ClippedCenter + 2], 2);
	EXPECT_LE(pRoundedRectPixels[ClearCenter + 0], 2);
	EXPECT_LE(pRoundedRectPixels[ClearCenter + 1], 2);
	EXPECT_LE(pRoundedRectPixels[ClearCenter + 2], 2);
	RoundedRectImage.Free();
}

TEST(MetalBackendRuntime, ProceduralRingPipelineRendersTintAndOpacity)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	CCommandProcessorFragment_GLBase *pBackend = Runtime.Backend();
	ASSERT_NE(pBackend, nullptr);

	Runtime.StartCommands();
	CCommandBuffer::SCommand_Clear Clear;
	Clear.m_Color = {0.0f, 0.0f, 0.0f, 1.0f};
	Clear.m_ForceClear = true;
	ASSERT_TRUE(RunCommand(pBackend, &Clear));
	ASSERT_TRUE(RenderProceduralRing(pBackend, 32.0f, 32.0f, {0, 128, 255, 128}));
	CImageInfo Image;
	bool Swapped = false;
	CCommandBuffer::SCommand_TrySwapAndScreenshot Screenshot;
	Screenshot.m_pImage = &Image;
	Screenshot.m_pSwapped = &Swapped;
	ASSERT_TRUE(RunCommand(pBackend, &Screenshot));
	ASSERT_TRUE(Swapped);
	pBackend->EndCommands();

	ASSERT_NE(Image.m_pData, nullptr);
	const auto *pPixels = static_cast<const uint8_t *>(Image.m_pData);
	const size_t Center = (16U * Image.m_Width + 27U) * 4U;
	EXPECT_LE(pPixels[Center + 0], 2);
	EXPECT_NEAR(pPixels[Center + 1], 64, 2);
	EXPECT_NEAR(pPixels[Center + 2], 128, 2);
	EXPECT_GT(pPixels[Center + 3], 0);
	// 左半边第二个椭圆覆盖青色圆环，必须保持提交顺序和独立透明度。
	const size_t Overlap = (16U * Image.m_Width + 4U) * 4U;
	EXPECT_NEAR(pPixels[Overlap + 0], 128, 2);
	EXPECT_NEAR(pPixels[Overlap + 1], 32, 2);
	EXPECT_NEAR(pPixels[Overlap + 2], 64, 2);
	Image.Free();
}

TEST(MetalBackendRuntime, EntityInstancesKeepPaletteBrightnessAndOverlapOrder)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	ASSERT_TRUE(Runtime.HasProceduralEntityBatch());
	auto *pBackend = Runtime.Backend();
	Runtime.StartCommands();
	CCommandBuffer::SCommand_Clear Clear;
	Clear.m_Color = {0.0f, 0.0f, 0.0f, 1.0f};
	Clear.m_ForceClear = true;
	ASSERT_TRUE(RunCommand(pBackend, &Clear));

	using TEntity = CCommandBuffer::SCommand_RenderProceduralEntityBatch;
	// 50% 亮度的墙体、半透明的冻结区和最后一个数字色槽。
	TEntity::SInstance aCells[]{
		{{0, 0}, {16, 32}, {0, 101, 15, 255}},
		{{8, 0}, {24, 32}, {16, 200, 15, 255}},
		{{24, 0}, {32, 32}, {112, 6, 15, 255}},
	};
	TEntity Render;
	Render.m_State.m_BlendMode = EBlendMode::ALPHA;
	Render.m_State.m_WrapMode = EWrapMode::CLAMP;
	Render.m_State.m_Texture = -1;
	Render.m_State.m_ScreenTL = {0, 0};
	Render.m_State.m_ScreenBR = {32, 32};
	Render.m_Params.m_aWallColors[0] = {1.f, 0.f, 0.f, 1.f};
	Render.m_Params.m_aCategoryColors[1] = {0.f, 1.f, 0.f, 0.5f};
	Render.m_Params.m_aDigitColors[3] = {0.f, 0.f, 1.f, 1.f};
	Render.m_Count = std::size(aCells);
	Render.m_pInstances = aCells;
	ASSERT_TRUE(RunCommand(pBackend, &Render));

	CImageInfo Image;
	bool Swapped = false;
	CCommandBuffer::SCommand_TrySwapAndScreenshot Screenshot;
	Screenshot.m_pImage = &Image;
	Screenshot.m_pSwapped = &Swapped;
	ASSERT_TRUE(RunCommand(pBackend, &Screenshot));
	ASSERT_TRUE(Swapped);
	pBackend->EndCommands();
	ASSERT_NE(Image.m_pData, nullptr);
	const auto Pixel = [&](size_t X, int Channel) {
		return static_cast<const uint8_t *>(Image.m_pData)[((Image.m_Height / 2) * Image.m_Width + X * Image.m_Width / 32) * 4 + Channel];
	};
	EXPECT_NEAR(Pixel(4, 0), 128, 2);
	EXPECT_NEAR(Pixel(4, 1), 0, 2);
	EXPECT_NEAR(Pixel(12, 0), 64, 2);
	EXPECT_NEAR(Pixel(12, 1), 128, 2);
	EXPECT_NEAR(Pixel(20, 0), 0, 2);
	EXPECT_NEAR(Pixel(20, 1), 128, 2);
	EXPECT_NEAR(Pixel(28, 2), 255, 2);
	Image.Free();
}

TEST(MetalBackendRuntime, RetainedEntitySharesOnlyGeometryAcrossViewsAndFrames)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	ASSERT_TRUE(Runtime.HasProceduralEntityBatch());
	auto *pBackend = Runtime.Backend();
	using TEntity = CCommandBuffer::SCommand_RenderProceduralEntityBatch;
	std::vector<TEntity::SInstance> vCells{{{0, 0}, {16, 32}, {16, 200, 15, 255}}};
	IGraphics::CProceduralEntitySurface Surface;
	Surface.Publish(vCells);
	CCommandBuffer Commands(2048, 1);
	TEntity Render;
	Render.m_State.m_BlendMode = EBlendMode::ALPHA;
	Render.m_State.m_WrapMode = EWrapMode::CLAMP;
	Render.m_State.m_Texture = -1;
	Render.m_State.m_ScreenTL = {0, 0};
	Render.m_State.m_ScreenBR = {32, 32};
	Render.m_Params.m_aCategoryColors[1] = {1.f, 0.f, 0.f, 1.f};
	ASSERT_TRUE(Commands.TryRecordSurface(Render, Surface));
	Render.m_State.m_ScreenTL = {-16, 0};
	Render.m_State.m_ScreenBR = {16, 32};
	Render.m_Params.m_aCategoryColors[1] = {0.f, 1.f, 0.f, 1.f};
	ASSERT_TRUE(Commands.TryRecordSurface(Render, Surface));
	Surface.Recycle(vCells);

	for(int Frame = 0; Frame < 4; ++Frame)
	{
		Runtime.StartCommands();
		if(!Frame)
			ASSERT_TRUE(BeginBlackRenderTarget(pBackend));
		else
		{
			CCommandBuffer::SCommand_RenderTarget_Begin Begin;
			Begin.m_TargetId = 0;
			Begin.m_ClearColor = {0.f, 0.f, 0.f, 1.f};
			ASSERT_TRUE(RunCommand(pBackend, &Begin));
		}
		for(const auto *pCommand = Commands.Head(); pCommand; pCommand = pCommand->m_pNext)
			ASSERT_TRUE(RunCommand(pBackend, pCommand));
		ASSERT_NO_FATAL_FAILURE(ExpectRedAndGreenHalves(pBackend));
	}
}

TEST(MetalBackendRuntime, TileRangesPreserveGapsAndUseOneBorderTransform)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	auto *pBackend = Runtime.Backend();
	Runtime.StartCommands();

	std::array<vec2, 7 * 4> aVertices{};
	const auto SetQuad = [&](size_t Index, float Left, float Right) {
		aVertices[Index * 4] = {Left, 0.f};
		aVertices[Index * 4 + 1] = {Right, 0.f};
		aVertices[Index * 4 + 2] = {Right, 32.f};
		aVertices[Index * 4 + 3] = {Left, 32.f};
	};
	SetQuad(0, 0.f, 16.f);
	// 绿色的第 3、5 块变换后正好挡住红色，必须跳过。最后一块才能覆盖右侧采样点。
	SetQuad(2, 0.f, 1.f);
	SetQuad(3, -8.f, 0.f);
	SetQuad(4, 1.f, 2.f);
	SetQuad(5, -8.f, 0.f);
	SetQuad(6, 2.f, 8.f);
	CCommandBuffer::SCommand_CreateBufferObject Buffer;
	Buffer.m_BufferIndex = 0;
	Buffer.m_DeletePointer = false;
	Buffer.m_pUploadData = aVertices.data();
	Buffer.m_DataSize = sizeof(aVertices);
	Buffer.m_Flags = IGraphics::EBufferObjectCreateFlags::BUFFER_OBJECT_CREATE_FLAGS_ONE_TIME_USE_BIT;
	ASSERT_TRUE(RunCommand(pBackend, &Buffer));
	SBufferContainerInfo::SAttribute Position{2, GRAPHICS_TYPE_FLOAT, false, nullptr, 0};
	CCommandBuffer::SCommand_CreateBufferContainer Container;
	Container.m_BufferContainerIndex = 0;
	Container.m_Stride = sizeof(vec2);
	Container.m_VertBufferBindingIndex = 0;
	Container.m_AttrCount = 1;
	Container.m_pAttributes = &Position;
	ASSERT_TRUE(RunCommand(pBackend, &Container));
	ASSERT_TRUE(BeginBlackRenderTarget(pBackend));

	CCommandBuffer Commands(4096, 4096);
	char *apOffsets[] = {nullptr, reinterpret_cast<char *>(48u), reinterpret_cast<char *>(96u), reinterpret_cast<char *>(144u)};
	unsigned aCounts[] = {6, 6, 6, 6};
	CCommandBuffer::SCommand_RenderTileLayer Red;
	Red.m_State.m_ScreenBR = {32.f, 32.f};
	Red.m_BufferContainerIndex = 0;
	Red.m_Color = {1.f, 0.f, 0.f, 1.f};
	ASSERT_EQ(Commands.TryRecordTileRanges(Red, apOffsets, aCounts, 1), 1u);
	CCommandBuffer::SCommand_RenderTileLayer Green(true);
	Green.m_State = Red.m_State;
	Green.m_BufferContainerIndex = 0;
	Green.m_Color = {0.f, 1.f, 0.f, 1.f};
	Green.m_Offset = {16.f, 0.f};
	Green.m_Scale = {2.f, 1.f};
	ASSERT_EQ(Commands.TryRecordTileRanges(Green, apOffsets + 1, aCounts + 1, 3), 3u);
	for(const auto *p = Commands.Head(); p; p = p->m_pNext)
		ASSERT_TRUE(RunCommand(pBackend, p));
	ExpectRedAndGreenHalves(pBackend);
}

TEST(MetalBackendRuntime, MapQuadPacketsRespectSharedInfoAndOffsetsPastTheOldArrayEnd)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	auto *pBackend = Runtime.Backend();
	Runtime.StartCommands();

	struct SMapVertex
	{
		vec4 m_PositionCenter;
		GL_SColor m_Color;
	};
	static_assert(sizeof(SMapVertex) == 20);
	constexpr size_t Count = 257;
	constexpr int First = 3;
	std::array<SMapVertex, (First + Count) * 4> aVertices{};
	for(size_t i = 0; i < aVertices.size(); ++i)
	{
		const unsigned Corner = i % 4;
		aVertices[i].m_PositionCenter = {Corner == 1 || Corner == 2 ? 16.f : 0.f, Corner >= 2 ? 32.f : 0.f, 8.f, 16.f};
		aVertices[i].m_Color = {255, 255, 255, 255};
	}
	CCommandBuffer::SCommand_CreateBufferObject Buffer;
	Buffer.m_BufferIndex = 0;
	Buffer.m_DeletePointer = false;
	Buffer.m_pUploadData = aVertices.data();
	Buffer.m_DataSize = sizeof(aVertices);
	Buffer.m_Flags = IGraphics::EBufferObjectCreateFlags::BUFFER_OBJECT_CREATE_FLAGS_ONE_TIME_USE_BIT;
	ASSERT_TRUE(RunCommand(pBackend, &Buffer));
	SBufferContainerInfo::SAttribute aAttributes[] = {
		{4, GRAPHICS_TYPE_FLOAT, false, nullptr, 0},
		{4, GRAPHICS_TYPE_UNSIGNED_BYTE, true, reinterpret_cast<void *>(offsetof(SMapVertex, m_Color)), 0}};
	CCommandBuffer::SCommand_CreateBufferContainer Container;
	Container.m_BufferContainerIndex = 0;
	Container.m_Stride = sizeof(SMapVertex);
	Container.m_VertBufferBindingIndex = 0;
	Container.m_AttrCount = std::size(aAttributes);
	Container.m_pAttributes = aAttributes;
	ASSERT_TRUE(RunCommand(pBackend, &Container));
	ASSERT_TRUE(BeginBlackRenderTarget(pBackend));

	// 两个四边形共用一条红色参数，后续独立段仅最后一条会平移到右半屏。
	SQuadRenderInfo Red{{1.f, 0.f, 0.f, 1.f}, {0.f, 0.f}, 0.f, 0.f};
	CCommandBuffer::SCommand_RenderQuadLayer Grouped(true);
	Grouped.m_State.m_ScreenBR = {32.f, 32.f};
	Grouped.m_BufferContainerIndex = 0;
	Grouped.m_QuadOffset = 1;
	Grouped.m_QuadNum = 2;
	Grouped.m_pQuadInfo = &Red;
	ASSERT_TRUE(RunCommand(pBackend, &Grouped));
	std::array<SQuadRenderInfo, Count> aInfo{};
	aInfo.fill({{0.f, 0.f, 1.f, 1.f}, {64.f, 0.f}, 0.f, 0.f});
	aInfo.back() = {{0.f, 1.f, 0.f, 1.f}, {16.f, 0.f}, 0.f, 0.f};
	CCommandBuffer::SCommand_RenderQuadLayer Draw(false);
	Draw.m_State = Grouped.m_State;
	Draw.m_BufferContainerIndex = 0;
	Draw.m_QuadOffset = First;
	Draw.m_QuadNum = Count;
	Draw.m_pQuadInfo = aInfo.data();
	ASSERT_TRUE(RunCommand(pBackend, &Draw));
	ExpectRedAndGreenHalves(pBackend);
}

TEST(MetalBackendRuntime, SpritePacketsKeepLatePlainAndColoredInstancesInTheirOwnDraw)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	auto *pBackend = Runtime.Backend();
	Runtime.StartCommands();
	ASSERT_TRUE(CreateStandardQuad(pBackend, 16.f, 32.f));
	ASSERT_NO_FATAL_FAILURE(CreateRedTexture(pBackend));
	ASSERT_TRUE(BeginBlackRenderTarget(pBackend));

	std::array<IGraphics::SRenderSpriteInfo, 257> aPoses{};
	aPoses.fill({{64.f, 0.f}, 1.f, 0.f});
	aPoses.back().m_Pos.x = 0.f;
	CCommandBuffer::SCommand_RenderQuadContainerAsSpriteMultiple Draw;
	Draw.m_State.m_ScreenBR = {32.f, 32.f};
	Draw.m_State.m_Texture = 0;
	Draw.m_BufferContainerIndex = 0;
	Draw.m_Center = {8.f, 16.f};
	Draw.m_VertexColor = {1.f, 1.f, 1.f, 1.f};
	Draw.m_DrawNum = 6;
	Draw.m_DrawCount = aPoses.size();
	Draw.m_pRenderInfo = aPoses.data();
	Draw.m_pOffset = nullptr;
	ASSERT_TRUE(RunCommand(pBackend, &Draw));

	std::array<IGraphics::SColoredSprite, 129> aColored{};
	aColored.fill({{{64.f, 0.f}, 1.f, 0.f}, {0.f, 0.f, 1.f, 1.f}});
	aColored.back() = {{{16.f, 0.f}, 1.f, 0.f}, {0.f, 1.f, 0.f, 1.f}};
	Draw.m_State.m_Texture = -1;
	Draw.m_DrawCount = aColored.size();
	Draw.m_pRenderInfo = nullptr;
	Draw.m_pColoredSprites = aColored.data();
	ASSERT_TRUE(RunCommand(pBackend, &Draw));
	ExpectRedAndGreenHalves(pBackend);
}

TEST(MetalBackendRuntime, LayerTextureChangesKeepTheSecondInstanceAndItsOwnTexture)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	ASSERT_TRUE(Runtime.HasSpriteLayers());
	auto *pBackend = Runtime.Backend();

	using TCmd = CCommandBuffer::SCommand_RenderQuadContainerEx;
	CCommandBuffer Commands(4096, 4096);
	for(int Side = 0; Side < 2; ++Side)
	{
		TCmd Cmd;
		Cmd.m_State.m_Texture = Side;
		Cmd.m_State.m_BlendMode = EBlendMode::NONE;
		Cmd.m_State.m_ClipEnable = false;
		Cmd.m_State.m_WrapMode = EWrapMode::CLAMP;
		Cmd.m_DrawNum = 6;
		void *pData = Commands.m_DataBuffer.Alloc(sizeof(TCmd::SBatch) + 3 * sizeof(vec4), alignof(TCmd::SBatch));
		ASSERT_NE(pData, nullptr);
		auto *pBatch = new(pData) TCmd::SBatch{};
		Cmd.m_pBatch = pBatch;
		pBatch->m_pLayers = reinterpret_cast<vec4 *>(pBatch + 1);
		pBatch->m_aTextures[0] = Side;
		pBatch->m_NumTextures = pBatch->m_Count = 1;
		// 第二个批次仍用槽 0，切换到绿色贴图，同时从下一条几何记录读取右半屏。
		pBatch->WriteLayer(0, {{0.f, 0.f, Side - 1.f, -1.f}, {static_cast<float>(Side), 1.f, 0.f, 0.f},
					    {0.f, 0.f, 1.f, 1.f}, {1.f, 1.f, 1.f, 1.f}});
		ASSERT_TRUE(Commands.AddCommandUnsafe(Cmd));
	}
	pBackend->StartCommands(Commands);
	ASSERT_NO_FATAL_FAILURE(CreateRedTexture(pBackend));
	auto *pGreen = static_cast<uint8_t *>(std::calloc(4, 1));
	ASSERT_NE(pGreen, nullptr);
	pGreen[1] = pGreen[3] = 255;
	CCommandBuffer::SCommand_Texture_Create Create;
	Create.m_Slot = 1;
	Create.m_Width = Create.m_Height = 1;
	Create.m_Flags = TextureFlag::NO_MIPMAPS;
	Create.m_pData = pGreen;
	ASSERT_TRUE(RunCommand(pBackend, &Create));
	ASSERT_TRUE(BeginBlackRenderTarget(pBackend));
	for(const auto *p = Commands.Head(); p; p = p->m_pNext)
		ASSERT_TRUE(RunCommand(pBackend, p));
	ExpectRedAndGreenHalves(pBackend);
}

TEST(MetalBackendRuntime, TextOutlineInstancesUseOnlyOutlineMaskAndPreserveLayerOrder)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	ASSERT_TRUE(Runtime.HasTextOutlines());
	auto *pBackend = Runtime.Backend();
	Runtime.StartCommands();
	ASSERT_TRUE(CreateStandardQuad(pBackend, 32.0f, 32.0f));

	ASSERT_NO_FATAL_FAILURE(CreateTextMasks(pBackend, 0, 255));
	ASSERT_TRUE(BeginBlackRenderTarget(pBackend));

	// 红层覆盖整块，绿层只覆盖右半。若顺序错误，右半会被红层遮住。
	CCommandBuffer::SCommand_RenderText Render;
	Render.m_State.m_BlendMode = EBlendMode::ALPHA;
	Render.m_State.m_Texture = -1;
	Render.m_State.m_WrapMode = EWrapMode::CLAMP;
	Render.m_State.m_ClipEnable = false;
	Render.m_State.m_ScreenTL = {0.0f, 0.0f};
	Render.m_State.m_ScreenBR = {32.0f, 32.0f};
	Render.m_TextureSize = 1;
	Render.m_TextTextureIndex = 0;
	Render.m_TextOutlineTextureIndex = 1;
	Render.m_BufferContainerIndex = 0;
	Render.m_DrawNum = 6;
	auto Shifted = Render.m_State;
	Shifted.m_ScreenTL.x -= 16.0f;
	Shifted.m_ScreenBR.x -= 16.0f;
	CCommandBuffer::SCommand_RenderText::SOutline aLayers[] = {
		{Render.m_State.ScreenTransform(), ColorRGBA(1.f, 0.f, 0.f, 1.f)},
		{Shifted.ScreenTransform(), ColorRGBA(0.f, 1.f, 0.f, 1.f)}};
	Render.m_pOutlines = aLayers;
	Render.m_OutlineCount = std::size(aLayers);
	ASSERT_TRUE(RunCommand(pBackend, &Render));
	ExpectRedAndGreenHalves(pBackend);
}

TEST(MetalBackendRuntime, TextBodyDrawsLastWithItsOwnProjectionAfterOutlineInstances)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	ASSERT_TRUE(Runtime.HasTextOutlines());
	auto *pBackend = Runtime.Backend();
	Runtime.StartCommands();
	ASSERT_TRUE(CreateStandardQuad(pBackend, 32.f, 32.f));
	ASSERT_NO_FATAL_FAILURE(CreateTextMasks(pBackend, 255, 255));
	ASSERT_TRUE(BeginBlackRenderTarget(pBackend));

	using TDraw = CCommandBuffer::SCommand_RenderText;
	TDraw Draw;
	Draw.m_State = {};
	Draw.m_State.m_BlendMode = EBlendMode::ALPHA;
	Draw.m_State.m_Texture = -1;
	Draw.m_State.m_WrapMode = EWrapMode::CLAMP;
	Draw.m_State.m_ScreenBR = {32.f, 32.f};
	const auto Projection = Draw.m_State.ScreenTransform();
	TDraw::SOutline aLayers[] = {
		{Projection, ColorRGBA(0.f, 0.f, 1.f, 1.f)},
		{Projection, ColorRGBA(1.f, 0.f, 0.f, 1.f)}};
	Draw.m_pOutlines = aLayers;
	Draw.m_OutlineCount = std::size(aLayers);
	Draw.m_TextureSize = 1;
	Draw.m_TextTextureIndex = 0;
	Draw.m_TextOutlineTextureIndex = 1;
	Draw.m_BufferContainerIndex = 0;
	Draw.m_DrawNum = 6;
	Draw.m_BodyAfterOutlines = true;
	Draw.m_TextColor = ColorRGBA(0.f, 1.f, 0.f, 1.f);
	Draw.m_TextOutlineColor = ColorRGBA(0.f, 0.f, 0.f, 0.f);
	Draw.m_State.m_ScreenTL.x -= 16.f;
	Draw.m_State.m_ScreenBR.x -= 16.f;
	ASSERT_TRUE(RunCommand(pBackend, &Draw));
	ExpectRedAndGreenHalves(pBackend);
}

TEST(MetalBackendRuntime, ConsecutiveOutlinesRetainTheirInstanceOffsetAcrossABodyDraw)
{
	CCommandBuffer Commands(4096, 4096);
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	ASSERT_TRUE(Runtime.HasTextOutlines());
	auto *pBackend = Runtime.Backend();
	using TText = CCommandBuffer::SCommand_RenderText;
	for(unsigned Half = 0; Half < 2; ++Half)
	{
		TText Draw;
		Draw.m_State = {};
		Draw.m_State.m_BlendMode = EBlendMode::ALPHA;
		Draw.m_State.m_WrapMode = EWrapMode::CLAMP;
		Draw.m_State.m_Texture = -1;
		Draw.m_State.m_ScreenBR = {32.f, 32.f};
		if(Half)
		{
			Draw.m_State.m_ScreenTL.x -= 16.f;
			Draw.m_State.m_ScreenBR.x -= 16.f;
		}
		Draw.m_TextureSize = 1;
		Draw.m_TextTextureIndex = 0;
		Draw.m_TextOutlineTextureIndex = 1;
		Draw.m_BufferContainerIndex = 0;
		Draw.m_DrawNum = 6;
		Draw.m_BodyAfterOutlines = Half == 0;
		Draw.m_TextColor = ColorRGBA(1.f, 0.f, 0.f, 1.f);
		Draw.m_TextOutlineColor = ColorRGBA(0.f, 0.f, 0.f, 0.f);
		Draw.m_OutlineCount = 2;
		Draw.m_pOutlines = static_cast<TText::SOutline *>(Commands.m_DataBuffer.Alloc(2 * sizeof(TText::SOutline), alignof(TText::SOutline)));
		ASSERT_NE(Draw.m_pOutlines, nullptr);
		const auto Transform = Draw.m_State.ScreenTransform();
		Draw.m_pOutlines[0] = {Transform, ColorRGBA(0.f, 0.f, 1.f, 1.f)};
		Draw.m_pOutlines[1] = {Transform, Half ? ColorRGBA(0.f, 1.f, 0.f, 1.f) : ColorRGBA(0.f, 0.f, 1.f, 1.f)};
		ASSERT_TRUE(Commands.AddCommandUnsafe(Draw));
		Commands.AddRenderCalls(Draw.RenderCalls());
	}
	pBackend->StartCommands(Commands);
	ASSERT_TRUE(CreateStandardQuad(pBackend, 32.f, 32.f));
	ASSERT_NO_FATAL_FAILURE(CreateTextMasks(pBackend, 255, 255));
	ASSERT_TRUE(BeginBlackRenderTarget(pBackend));
	for(const auto *pDraw = Commands.Head(); pDraw; pDraw = pDraw->m_pNext)
		ASSERT_TRUE(RunCommand(pBackend, pDraw));
	ExpectRedAndGreenHalves(pBackend);
}

TEST(MetalBackendRuntime, TemporaryFreeformTextUsesFullVertexPositionsAndAllIndices)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	auto *pBackend = Runtime.Backend();
	Runtime.StartCommands();
	ASSERT_NO_FATAL_FAILURE(CreateTextMasks(pBackend, 255, 0));
	ASSERT_TRUE(BeginBlackRenderTarget(pBackend));

	STextCharQuad aQuads[2];
	for(int Side = 0; Side < 2; ++Side)
	{
		for(int i = 0; i < 4; ++i)
		{
			auto &Vertex = aQuads[Side].m_aVertices[i];
			Vertex.m_X = Side * 16.f + (i == 1 || i == 2 ? 16.f : 0.f) + (i >= 2 ? 2.f : -2.f);
			Vertex.m_Y = i >= 2 ? 32.f : 0.f;
			Vertex.m_U = Vertex.m_V = 0.5f;
			Vertex.m_Color = Side == 0 ? GL_SColor(255, 0, 0, 255) : GL_SColor(0, 255, 0, 255);
		}
	}

	CCommandBuffer::SCommand_RenderText Draw;
	Draw.m_State = {};
	Draw.m_State.m_BlendMode = EBlendMode::ALPHA;
	Draw.m_State.m_Texture = -1;
	Draw.m_State.m_ScreenBR = {32.f, 32.f};
	Draw.m_BufferContainerIndex = -1;
	Draw.m_TextureSize = 1;
	Draw.m_TextTextureIndex = 0;
	Draw.m_TextOutlineTextureIndex = 1;
	Draw.m_TextColor = ColorRGBA(1.f, 1.f, 1.f, 1.f);
	Draw.m_TextOutlineColor = ColorRGBA(0.f, 0.f, 0.f, 0.f);
	Draw.m_pFreeform = aQuads;
	Draw.m_DrawNum = 12;
	ASSERT_TRUE(RunCommand(pBackend, &Draw));
	ExpectRedAndGreenHalves(pBackend);
}

TEST(MetalBackendRuntime, FreeformTextThenUnalignedGeometryKeepTheirOwnProjection)
{
	CCommandBuffer Commands(4096, 4096);
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	auto *pBackend = Runtime.Backend();

	CCommandBuffer::SCommand_RenderText Label;
	Label.m_State = {};
	Label.m_State.m_BlendMode = EBlendMode::ALPHA;
	Label.m_State.m_Texture = -1;
	Label.m_State.m_ScreenBR = {32.f, 32.f};
	Label.m_TextureSize = 1;
	Label.m_TextTextureIndex = 0;
	Label.m_TextOutlineTextureIndex = 1;
	Label.m_BufferContainerIndex = -1;
	Label.m_TextColor = ColorRGBA(1.f, 0.f, 0.f, 1.f);
	Label.m_TextOutlineColor = ColorRGBA(0.f, 0.f, 0.f, 0.f);
	Label.m_DrawNum = 6;
	Label.m_pFreeform = static_cast<STextCharQuad *>(Commands.m_DataBuffer.Alloc(sizeof(STextCharQuad), alignof(STextCharQuad)));
	ASSERT_NE(Label.m_pFreeform, nullptr);
	for(unsigned i = 0; i < 4; ++i)
	{
		auto &Vertex = Label.m_pFreeform->m_aVertices[i];
		Vertex.m_X = i == 1 || i == 2 ? 16.f : 0.f;
		Vertex.m_Y = i >= 2 ? 32.f : 0.f;
		Vertex.m_U = Vertex.m_V = 0.5f;
		Vertex.m_Color = GL_SColor(255, 255, 255, 255);
	}
	ASSERT_TRUE(Commands.AddCommandUnsafe(Label));

	// 三个重合点不覆盖像素，但把后面的绿色矩形推到第七个顶点。普通绘制的视口宽度是文字的两倍。
	using SVertex = CCommandBuffer::SVertex;
	CCommandBuffer::SCommand_Render Shape;
	Shape.m_State = Label.m_State;
	Shape.m_State.m_ScreenBR.x = 64.f;
	Shape.m_PrimType = EPrimitiveType::TRIANGLES;
	Shape.m_PrimCount = 1;
	Shape.m_pVertices = static_cast<SVertex *>(Commands.m_DataBuffer.Alloc(7 * sizeof(SVertex), alignof(SVertex)));
	ASSERT_NE(Shape.m_pVertices, nullptr);
	for(unsigned i = 0; i < 7; ++i)
		Shape.m_pVertices[i] = {};
	ASSERT_TRUE(Commands.AddCommandUnsafe(Shape));
	Shape.m_pVertices += 3;
	Shape.m_PrimType = EPrimitiveType::QUADS;
	for(unsigned i = 0; i < 4; ++i)
	{
		Shape.m_pVertices[i].m_Pos = {i == 1 || i == 2 ? 64.f : 32.f, i >= 2 ? 32.f : 0.f};
		Shape.m_pVertices[i].m_Color = GL_SColor(0, 255, 0, 255);
	}
	ASSERT_TRUE(Commands.AddCommandUnsafe(Shape));
	Commands.AddRenderCalls(3);

	pBackend->StartCommands(Commands);
	ASSERT_NO_FATAL_FAILURE(CreateTextMasks(pBackend, 255, 0));
	ASSERT_TRUE(BeginBlackRenderTarget(pBackend));
	for(const auto *pDraw = Commands.Head(); pDraw; pDraw = pDraw->m_pNext)
		ASSERT_TRUE(RunCommand(pBackend, pDraw));
	ExpectRedAndGreenHalves(pBackend);
}

TEST(MetalBackendRuntime, TextGridUsesEachGlyphsCoordinatesPaletteAndLift)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	auto *pBackend = Runtime.Backend();
	Runtime.StartCommands();
	ASSERT_NO_FATAL_FAILURE(CreateTextMasks(pBackend, 255, 0));
	ASSERT_TRUE(BeginBlackRenderTarget(pBackend));

	using TText = CCommandBuffer::SCommand_RenderText;
	TText Draw;
	Draw.m_State = {};
	Draw.m_State.m_BlendMode = EBlendMode::ALPHA;
	Draw.m_State.m_Texture = -1;
	Draw.m_State.m_ScreenBR = {32.f, 32.f};
	Draw.m_BufferContainerIndex = -1;
	Draw.m_TextureSize = 1;
	Draw.m_TextTextureIndex = 0;
	Draw.m_TextOutlineTextureIndex = 1;
	Draw.m_TextColor = ColorRGBA(1.f, 1.f, 1.f, 1.f);
	Draw.m_TextOutlineColor = ColorRGBA(0.f, 0.f, 0.f, 0.f);
	unsigned Calls = 0;
	auto Batch = CTextGridBatch(2, 1, Runtime.TextGridVectors(), [&](STextGridView Grid) {
		ASSERT_EQ(Grid.Count(), 2u);
		Draw.m_Grid = Grid;
		Draw.m_DrawNum = static_cast<int>(Grid.IndexCount());
		ASSERT_TRUE(RunCommand(pBackend, &Draw));
		++Calls;
	});
	ASSERT_TRUE(Batch.Supported());
	for(int Side = 0; Side <= 1; ++Side)
	{
		STextCharQuad Glyph;
		Glyph.m_aVertices[3].m_X = Side * 16.f;
		Glyph.m_aVertices[1].m_X = Side * 16.f + 16.f;
		Glyph.m_aVertices[3].m_Y = 32.f;
		Glyph.m_aVertices[1].m_Y = 64.f;
		for(auto &Vertex : Glyph.m_aVertices)
			Vertex.m_U = Vertex.m_V = 0.5f;
		const auto White = [](vec2, const void *) { return ColorRGBA(1.f, 1.f, 1.f, 1.f); };
		Batch.Append(Glyph, White, nullptr, Side == 0 ? GL_SColor(255, 0, 0, 255) : GL_SColor(0, 255, 0, 255), 32.f, true);
	}
	Batch.Flush();
	ASSERT_EQ(Calls, 1u);
	ExpectRedAndGreenHalves(pBackend);
}

TEST(MetalBackendRuntime, TemporaryTextUsesPackedGlyphsWithoutAContainer)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	ASSERT_TRUE(Runtime.HasTextStream());
	auto *pBackend = Runtime.Backend();
	Runtime.StartCommands();
	ASSERT_NO_FATAL_FAILURE(CreateTextMasks(pBackend, 255, 0));
	ASSERT_TRUE(BeginBlackRenderTarget(pBackend));

	// 两个独立字形的颜色按 RGBA 小端打包，轮廓颜色不能替代填充。
	using TText = CCommandBuffer::SCommand_RenderText;
	TText::SGlyph aGlyphs[2]{};
	aGlyphs[0].m_Bounds = {0.f, 0.f, 16.f, 32.f};
	aGlyphs[1].m_Bounds = {16.f, 0.f, 32.f, 32.f};
	for(int Corner = 0; Corner < 4; ++Corner)
	{
		aGlyphs[0].m_aColors[Corner] = 0xff0000ffu;
		aGlyphs[1].m_aColors[Corner] = 0xff00ff00u;
	}
	TText Draw;
	Draw.m_State.m_BlendMode = EBlendMode::ALPHA;
	Draw.m_State.m_ScreenBR = {32.f, 32.f};
	Draw.m_TextureSize = 1;
	Draw.m_TextTextureIndex = 0;
	Draw.m_TextOutlineTextureIndex = 1;
	Draw.m_BufferContainerIndex = -1;
	Draw.m_DrawNum = 12;
	Draw.m_TextColor = ColorRGBA(1.f, 1.f, 1.f, 1.f);
	Draw.m_TextOutlineColor = ColorRGBA(0.f, 0.f, 1.f, 1.f);
	Draw.m_pGlyphs = aGlyphs;
	ASSERT_TRUE(RunCommand(pBackend, &Draw));
	ExpectRedAndGreenHalves(pBackend);
}

TEST(MetalBackendRuntime, ConsecutiveGlyphTintsUseTheirOwnInstanceOffsets)
{
	CCommandBuffer Commands(4096, 4096);
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	ASSERT_TRUE(Runtime.HasTextStream());
	auto *pBackend = Runtime.Backend();
	using TText = CCommandBuffer::SCommand_RenderText;
	for(unsigned Half = 0; Half < 2; ++Half)
	{
		TText Draw;
		Draw.m_State.m_BlendMode = EBlendMode::ALPHA;
		Draw.m_State.m_ScreenBR = {32.f, 32.f};
		Draw.m_TextureSize = 1;
		Draw.m_TextTextureIndex = 0;
		Draw.m_TextOutlineTextureIndex = 1;
		Draw.m_BufferContainerIndex = -1;
		Draw.m_DrawNum = 24;
		Draw.m_TextColor = Half ? ColorRGBA(0.f, 1.f, 0.f, 1.f) : ColorRGBA(1.f, 0.f, 0.f, 1.f);
		Draw.m_TextOutlineColor = ColorRGBA(0.f, 0.f, 0.f, 0.f);
		Draw.m_pGlyphs = static_cast<TText::SGlyph *>(Commands.m_DataBuffer.Alloc(4 * sizeof(TText::SGlyph), alignof(TText::SGlyph)));
		ASSERT_NE(Draw.m_pGlyphs, nullptr);
		for(unsigned i = 0; i < 4; ++i)
		{
			const float X = static_cast<float>(16 * Half + 4 * i);
			auto &Glyph = Draw.m_pGlyphs[i];
			Glyph.m_Bounds = {X, 0.f, X + 4.f, 32.f};
			Glyph.m_Uv = {0.f, 0.f, 1.f, 1.f};
			for(auto &Color : Glyph.m_aColors)
				Color = 0xffffffffu;
		}
		ASSERT_TRUE(Commands.AddCommandUnsafe(Draw));
		Commands.AddRenderCalls(1);
	}

	pBackend->StartCommands(Commands);
	ASSERT_NO_FATAL_FAILURE(CreateTextMasks(pBackend, 255, 0));
	ASSERT_TRUE(BeginBlackRenderTarget(pBackend));
	for(const auto *pDraw = Commands.Head(); pDraw; pDraw = pDraw->m_pNext)
		ASSERT_TRUE(RunCommand(pBackend, pDraw));
	ExpectRedAndGreenHalves(pBackend);
}

TEST(MetalBackendRuntime, OpaqueFillWinsAndTransparentWritesRespectBlendMode)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	auto *pBackend = Runtime.Backend();
	Runtime.StartCommands();
	ASSERT_TRUE(CreateStandardQuad(pBackend, 32.0f, 32.0f));
	ASSERT_NO_FATAL_FAILURE(CreateTextMasks(pBackend, 255, 255));
	ASSERT_TRUE(BeginBlackRenderTarget(pBackend));

	CCommandBuffer::SCommand_RenderText Draw;
	Draw.m_State.m_BlendMode = EBlendMode::ALPHA;
	Draw.m_State.m_ScreenBR = {32.0f, 32.0f};
	Draw.m_TextureSize = 1;
	Draw.m_TextTextureIndex = 0;
	Draw.m_TextOutlineTextureIndex = 1;
	Draw.m_BufferContainerIndex = 0;
	Draw.m_DrawNum = 6;
	Draw.m_TextColor = ColorRGBA(1.f, 0.f, 0.f, 1.f);
	Draw.m_TextOutlineColor = ColorRGBA(0.f, 1.f, 0.f, 1.f);
	ASSERT_TRUE(RunCommand(pBackend, &Draw));

	// 透明混合保持整块红色。关闭混合后右半必须写入透明黑。
	Draw.m_TextColor.a = 0.f;
	Draw.m_TextOutlineColor.a = 0.f;
	ASSERT_TRUE(RunCommand(pBackend, &Draw));
	Draw.m_State.m_BlendMode = EBlendMode::NONE;
	Draw.m_State.m_ScreenTL.x = -16.f;
	Draw.m_State.m_ScreenBR.x = 16.f;
	ASSERT_TRUE(RunCommand(pBackend, &Draw));
	ExpectHalves(pBackend, {1.f, 0.f, 0.f}, {0.f, 0.f, 0.f});
}

TEST(MetalBackendRuntime, MultiSamplingAndResizeRecreateNativePresentedResources)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	CCommandProcessorFragment_GLBase *pBackend = Runtime.Backend();
	ASSERT_NE(pBackend, nullptr);

	for(uint32_t RequestedCount : {4U, 0U, 4U, 0U})
	{
		Runtime.StartCommands();
		uint32_t ActualCount = 0;
		bool Changed = false;
		CCommandBuffer::SCommand_MultiSampling MultiSampling;
		MultiSampling.m_RequestedMultiSamplingCount = RequestedCount;
		MultiSampling.m_pRetMultiSamplingCount = &ActualCount;
		MultiSampling.m_pRetOk = &Changed;
		ASSERT_TRUE(RunCommand(pBackend, &MultiSampling));
		ASSERT_TRUE(Changed);
		if(RequestedCount == 4 && ActualCount != 4)
			GTEST_SKIP() << "Metal device does not support 4x MSAA";
		ASSERT_EQ(ActualCount, RequestedCount);
		pBackend->EndCommands();
		ASSERT_TRUE(Runtime.HasProceduralRing());
		ASSERT_TRUE(Runtime.HasProceduralEntityBatch());
		ASSERT_TRUE(Runtime.HasTextOutlines());
		ASSERT_TRUE(Runtime.HasTextStream());
		ASSERT_GT(Runtime.TextGridVectors(), 0u);
		ASSERT_TRUE(Runtime.HasRoundedRectSdfTexture());

		Runtime.StartCommands();
		CCommandBuffer::SCommand_Clear Clear;
		Clear.m_Color = RequestedCount == 0 ? CCommandBuffer::SColorf{0.0f, 0.0f, 1.0f, 1.0f} : CCommandBuffer::SColorf{1.0f, 0.0f, 0.0f, 1.0f};
		Clear.m_ForceClear = true;
		ASSERT_TRUE(RunCommand(pBackend, &Clear));
		ASSERT_TRUE(RenderSolidQuad(pBackend, 32.0f, 32.0f, RequestedCount == 0 ? CCommandBuffer::SColor{0, 0, 255, 255} : CCommandBuffer::SColor{255, 0, 0, 255}));
		CImageInfo Image;
		bool Swapped = false;
		CCommandBuffer::SCommand_TrySwapAndScreenshot Screenshot;
		Screenshot.m_pImage = &Image;
		Screenshot.m_pSwapped = &Swapped;
		ASSERT_TRUE(RunCommand(pBackend, &Screenshot));
		ASSERT_TRUE(Swapped);
		pBackend->EndCommands();

		ASSERT_NE(Image.m_pData, nullptr);
		const auto *pPixels = static_cast<const uint8_t *>(Image.m_pData);
		if(RequestedCount == 0)
		{
			EXPECT_LE(pPixels[0], 2);
			EXPECT_LE(pPixels[1], 2);
			EXPECT_GE(pPixels[2], 250);
		}
		else
		{
			EXPECT_GE(pPixels[0], 250);
			EXPECT_LE(pPixels[1], 2);
			EXPECT_LE(pPixels[2], 2);
		}
		Image.Free();
	}

	ASSERT_TRUE(Runtime.ResizeWindow(48, 24));
	int DrawableWidth = 0;
	int DrawableHeight = 0;
	ASSERT_TRUE(Runtime.DrawableSize(DrawableWidth, DrawableHeight));
	EXPECT_NE(DrawableWidth, 32);
	EXPECT_NE(DrawableHeight, 32);

	Runtime.StartCommands();
	CCommandBuffer::SCommand_Clear Clear;
	Clear.m_Color = {0.0f, 1.0f, 0.0f, 1.0f};
	Clear.m_ForceClear = true;
	ASSERT_TRUE(RunCommand(pBackend, &Clear));
	CImageInfo Image;
	bool Swapped = false;
	CCommandBuffer::SCommand_TrySwapAndScreenshot Screenshot;
	Screenshot.m_pImage = &Image;
	Screenshot.m_pSwapped = &Swapped;
	ASSERT_TRUE(RunCommand(pBackend, &Screenshot));
	ASSERT_TRUE(Swapped);
	pBackend->EndCommands();

	ASSERT_NE(Image.m_pData, nullptr);
	EXPECT_EQ(Image.m_Width, DrawableWidth);
	EXPECT_EQ(Image.m_Height, DrawableHeight);
	const auto *pPixels = static_cast<const uint8_t *>(Image.m_pData);
	EXPECT_LE(pPixels[0], 2);
	EXPECT_GE(pPixels[1], 250);
	EXPECT_LE(pPixels[2], 2);
	Image.Free();
}

TEST(MetalBackendRuntime, CroppedViewportKeepsScreenshotsAtCanvasSize)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	auto *pBackend = Runtime.Backend();
	CCommandBuffer::SCommand_Update_Viewport Viewport;
	ASSERT_TRUE(Runtime.DrawableSize(Viewport.m_DrawableWidth, Viewport.m_DrawableHeight));
	ASSERT_GT(Viewport.m_DrawableWidth, 2);
	ASSERT_GT(Viewport.m_DrawableHeight, 2);
	Viewport.m_X = 1;
	Viewport.m_Y = 1;
	Viewport.m_Width = Viewport.m_DrawableWidth - 2;
	Viewport.m_Height = Viewport.m_DrawableHeight - 2;
	Viewport.m_ByResize = true;
	Runtime.StartCommands();
	ASSERT_TRUE(RunCommand(pBackend, &Viewport));
	CCommandBuffer::SCommand_Clear Clear;
	Clear.m_Color = {0.0f, 1.0f, 0.0f, 1.0f};
	Clear.m_ForceClear = true;
	ASSERT_TRUE(RunCommand(pBackend, &Clear));
	CImageInfo Image;
	bool Swapped = false;
	CCommandBuffer::SCommand_TrySwapAndScreenshot Screenshot;
	Screenshot.m_pImage = &Image;
	Screenshot.m_pSwapped = &Swapped;
	ASSERT_TRUE(RunCommand(pBackend, &Screenshot));
	pBackend->EndCommands();
	EXPECT_TRUE(Swapped);
	ASSERT_NE(Image.m_pData, nullptr);
	EXPECT_EQ(Image.m_Width, Viewport.m_Width);
	EXPECT_EQ(Image.m_Height, Viewport.m_Height);
	const auto *pPixels = static_cast<const uint8_t *>(Image.m_pData);
	EXPECT_GE(pPixels[1], 250);
	Image.Free();
}

TEST(MetalBackendRuntime, QuadContainerExBindsFragmentUniforms)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	CCommandProcessorFragment_GLBase *pBackend = Runtime.Backend();
	ASSERT_NE(pBackend, nullptr);

	Runtime.StartCommands();
	ASSERT_TRUE(RenderQuadContainerEx(pBackend, 32.0f, 32.0f, {0.0f, 0.5f, 1.0f, 1.0f}));
	CImageInfo Image;
	bool Swapped = false;
	CCommandBuffer::SCommand_TrySwapAndScreenshot Screenshot;
	Screenshot.m_pImage = &Image;
	Screenshot.m_pSwapped = &Swapped;
	ASSERT_TRUE(RunCommand(pBackend, &Screenshot));
	ASSERT_TRUE(Swapped);
	pBackend->EndCommands();

	ASSERT_NE(Image.m_pData, nullptr);
	const auto *pPixels = static_cast<const uint8_t *>(Image.m_pData);
	EXPECT_LE(pPixels[0], 2);
	EXPECT_NEAR(pPixels[1], 128, 2);
	EXPECT_GE(pPixels[2], 250);
	EXPECT_GE(pPixels[3], 250);
	Image.Free();
}

TEST(MetalBackendRuntime, UnavailableDrawableAllowsSwapAndNextFrameReadback)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	auto *pBackend = Runtime.Backend();
	CScopedUnavailableMetalDrawable Drawable;
	ASSERT_TRUE(Drawable.Install());

	Runtime.StartCommands();
	CCommandBuffer::SCommand_Clear Clear;
	Clear.m_Color = {1.0f, 0.0f, 0.0f, 1.0f};
	Clear.m_ForceClear = true;
	ASSERT_TRUE(RunCommand(pBackend, &Clear));
	CCommandBuffer::SCommand_Swap Swap;
	ASSERT_TRUE(RunCommand(pBackend, &Swap));
	pBackend->EndCommands();

	Runtime.StartCommands();
	Clear.m_Color = {0.0f, 1.0f, 0.0f, 1.0f};
	ASSERT_TRUE(RunCommand(pBackend, &Clear));
	CCommandBuffer::SColorf Color{};
	bool Swapped = false;
	CCommandBuffer::SCommand_TrySwapAndReadPixel ReadPixel;
	ReadPixel.m_Position = {0, 0};
	ReadPixel.m_pColor = &Color;
	ReadPixel.m_pSwapped = &Swapped;
	ASSERT_TRUE(RunCommand(pBackend, &ReadPixel));
	pBackend->EndCommands();
	EXPECT_TRUE(Swapped);
	EXPECT_EQ(Drawable.AcquireCount(), 2);
	EXPECT_FLOAT_EQ(Color.r, 0.0f);
	EXPECT_FLOAT_EQ(Color.g, 1.0f);
	EXPECT_FLOAT_EQ(Color.b, 0.0f);
}

TEST(MetalBackendRuntime, TextureUpdatePreservesEarlierDrawInSameBatch)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	auto *pBackend = Runtime.Backend();

	Runtime.StartCommands();
	ASSERT_TRUE(BeginBlackRenderTarget(pBackend));

	ASSERT_NO_FATAL_FAILURE(CreateRedTexture(pBackend));

	auto aVertices = SdfQuadVertices(16.0f, 32.0f);
	CCommandBuffer::SCommand_Render Render;
	Render.m_State = {};
	Render.m_State.m_BlendMode = EBlendMode::NONE;
	Render.m_State.m_WrapMode = EWrapMode::CLAMP;
	Render.m_State.m_Texture = 0;
	Render.m_State.m_ScreenBR = {32.0f, 32.0f};
	Render.m_PrimType = EPrimitiveType::QUADS;
	Render.m_PrimCount = 1;
	Render.m_pVertices = aVertices.data();
	ASSERT_TRUE(RunCommand(pBackend, &Render));

	std::unique_ptr<uint8_t, decltype(&std::free)> pPixel(static_cast<uint8_t *>(std::malloc(4)), std::free);
	ASSERT_NE(pPixel, nullptr);
	pPixel.get()[0] = 0;
	pPixel.get()[1] = 255;
	pPixel.get()[2] = 0;
	pPixel.get()[3] = 255;
	CCommandBuffer::SCommand_Texture_Update Update;
	Update.m_Slot = 0;
	Update.m_X = 0;
	Update.m_Y = 0;
	Update.m_Width = 1;
	Update.m_Height = 1;
	Update.m_pData = pPixel.release();
	ASSERT_TRUE(RunCommand(pBackend, &Update));

	for(auto &Vertex : aVertices)
		Vertex.m_Pos.x += 16.0f;
	ASSERT_TRUE(RunCommand(pBackend, &Render));
	ExpectRedAndGreenHalves(pBackend);
}

static void DrawTwoBufferVersions(bool Recreate, int Flags, bool Split = false)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	auto *pBackend = Runtime.Backend();

	Runtime.StartCommands(Split);
	ASSERT_TRUE(BeginBlackRenderTarget(pBackend));
	auto aVertices = SdfQuadVertices(16.0f, 32.0f);
	for(auto &Vertex : aVertices)
		Vertex.m_Color = {255, 0, 0, 255};
	CCommandBuffer::SCommand_CreateBufferObject Create;
	Create.m_BufferIndex = 0;
	Create.m_DataSize = sizeof(aVertices);
	Create.m_pUploadData = aVertices.data();
	Create.m_Flags = Flags;
	ASSERT_TRUE(RunCommand(pBackend, &Create));

	std::array<SBufferContainerInfo::SAttribute, 3> aAttributes{};
	aAttributes[0] = {2, GRAPHICS_TYPE_FLOAT, false, reinterpret_cast<void *>(offsetof(CCommandBuffer::SVertex, m_Pos)), 0};
	aAttributes[1] = {2, GRAPHICS_TYPE_FLOAT, false, reinterpret_cast<void *>(offsetof(CCommandBuffer::SVertex, m_Tex)), 0};
	aAttributes[2] = {4, GRAPHICS_TYPE_UNSIGNED_BYTE, true, reinterpret_cast<void *>(offsetof(CCommandBuffer::SVertex, m_Color)), 0};
	CCommandBuffer::SCommand_CreateBufferContainer Container;
	Container.m_BufferContainerIndex = 0;
	Container.m_Stride = sizeof(CCommandBuffer::SVertex);
	Container.m_VertBufferBindingIndex = 0;
	Container.m_AttrCount = aAttributes.size();
	Container.m_pAttributes = aAttributes.data();
	ASSERT_TRUE(RunCommand(pBackend, &Container));

	CCommandBuffer::SCommand_RenderQuadContainer Render;
	Render.m_State = {};
	Render.m_State.m_BlendMode = EBlendMode::NONE;
	Render.m_State.m_WrapMode = EWrapMode::CLAMP;
	Render.m_State.m_Texture = -1;
	Render.m_State.m_ScreenBR = {32.0f, 32.0f};
	Render.m_BufferContainerIndex = 0;
	Render.m_DrawNum = 6;
	Render.m_pOffset = nullptr;
	ASSERT_TRUE(RunCommand(pBackend, &Render));
	if(Split)
	{
		pBackend->EndCommands();
		Runtime.StartCommands();
	}

	for(auto &Vertex : aVertices)
	{
		Vertex.m_Pos.x += 16.0f;
		Vertex.m_Color = {0, 255, 0, 255};
	}
	if(Recreate)
	{
		CCommandBuffer::SCommand_RecreateBufferObject Replacement;
		Replacement.m_BufferIndex = 0;
		Replacement.m_DataSize = sizeof(aVertices);
		Replacement.m_pUploadData = aVertices.data();
		Replacement.m_Flags = Flags;
		ASSERT_TRUE(RunCommand(pBackend, &Replacement));
	}
	else
	{
		// 两次局部修改需要沿用前一次修改后的其余顶点。先前已编码的一半仍应保持红色。
		for(size_t i = 0; i < 2; ++i)
		{
			CCommandBuffer::SCommand_UpdateBufferObject Update;
			Update.m_BufferIndex = 0;
			Update.m_DataSize = sizeof(aVertices) / 2;
			Update.m_Offset = i * Update.m_DataSize;
			Update.m_pUploadData = aVertices.data() + i * 2;
			ASSERT_TRUE(RunCommand(pBackend, &Update));
		}
	}
	ASSERT_TRUE(RunCommand(pBackend, &Render));
	CCommandBuffer::SCommand_DeleteBufferObject Delete;
	Delete.m_BufferIndex = 0;
	ASSERT_TRUE(RunCommand(pBackend, &Delete));
	// 删除后立即重用槽号，旧绘制引用的对象不能提前进入可写缓存。
	Create.m_pUploadData = nullptr;
	ASSERT_TRUE(RunCommand(pBackend, &Create));
	ExpectRedAndGreenHalves(pBackend);
}

TEST(MetalBackendRuntime, RecreatingSharedBufferPreservesEarlierDrawInSameBatch)
{
	DrawTwoBufferVersions(true, 0);
}

TEST(MetalBackendRuntime, UpdatingSharedBufferPreservesEarlierDrawInSameBatch)
{
	DrawTwoBufferVersions(false, 0);
}

TEST(MetalBackendRuntime, WorldAndOverlayKeepTheirOwnBufferDataAcrossCommandBatches)
{
	DrawTwoBufferVersions(false, 0, true);
}

TEST(MetalBackendRuntime, TransientBufferVersionsSurviveEarlySlotReuse)
{
	DrawTwoBufferVersions(false, IGraphics::EBufferObjectCreateFlags::BUFFER_OBJECT_CREATE_FLAGS_ONE_TIME_USE_BIT);
}
#endif
