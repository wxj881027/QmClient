// This file can be included several times.
#if (!defined(BACKEND_AS_OPENGL_ES) && !defined(ENGINE_CLIENT_BACKEND_OPENGL_BACKEND_OPENGL_H)) || \
	(defined(BACKEND_AS_OPENGL_ES) && !defined(ENGINE_CLIENT_BACKEND_OPENGL_BACKEND_OPENGL_H_AS_ES))

#if !defined(BACKEND_AS_OPENGL_ES) && !defined(ENGINE_CLIENT_BACKEND_OPENGL_BACKEND_OPENGL_H)
#define ENGINE_CLIENT_BACKEND_OPENGL_BACKEND_OPENGL_H
#endif

#if defined(BACKEND_AS_OPENGL_ES) && !defined(ENGINE_CLIENT_BACKEND_OPENGL_BACKEND_OPENGL_H_AS_ES)
#define ENGINE_CLIENT_BACKEND_OPENGL_BACKEND_OPENGL_H_AS_ES
#endif

#include <base/sphore.h>
#include <base/system.h>

#include <engine/client/backend/backend_base.h>
#include <engine/client/backend/opengl/buffer_data.h>
#include <engine/client/backend/opengl/render_target_state.h>
#include <engine/client/backend/target_readback.h>
#include <engine/client/backend_sdl.h>
#include <engine/client/graphics_defines.h>
#include <engine/client/graphics_readback_completion.h>
#include <engine/client/graphics_upload_data.h>
#include <engine/graphics.h>

#include <array>
#include <cstdlib>
#include <cstring>
#include <limits>

class CGLSLTWProgram;
class CGLSLPrimitiveProgram;
class CGLSLTileProgram;
class CGLSLCompiler;

#if defined(BACKEND_AS_OPENGL_ES) && defined(CONF_BACKEND_OPENGL_ES3)
#define BACKEND_GL_MODERN_API 1
#endif

// takes care of opengl related rendering
class CCommandProcessorFragment_OpenGL : public CCommandProcessorFragment_GLBase
{
protected:
	struct CTexture
	{
		CTexture() :
			m_Tex(0), m_Tex2DArray(0), m_Sampler(0), m_Sampler2DArray(0), m_LastWrapMode(EWrapMode::REPEAT), m_MemSize(0), m_Width(0), m_Height(0), m_RescaleCount(0), m_ResizeWidth(0), m_ResizeHeight(0)
		{
		}

		TWGLuint m_Tex;
		TWGLuint m_Tex2DArray; // or 3D texture as fallback
		TWGLuint m_Sampler;
		TWGLuint m_Sampler2DArray; // or 3D texture as fallback
		EWrapMode m_LastWrapMode;

		int m_MemSize;

		int m_Width;
		int m_Height;
		int m_RescaleCount;
		float m_ResizeWidth;
		float m_ResizeHeight;
	};
	std::vector<CTexture> m_vTextures;

	// 记录 GL 对象名，避免纹理表扩容时保留失效的元素地址。目标为 0 表示需要重新绑定。
	struct SSampledTexture
	{
		TWGLuint m_Target = 0;
		TWGLuint m_Texture = 0;
		TWGLuint m_Sampler = 0;
	};
	std::array<SSampledTexture, CCommandBuffer::SCommand_RenderQuadContainerEx::MAX_TEXTURES> m_aSampledTextures{};
	unsigned m_ActiveTextureUnit = 0;
	std::atomic<uint64_t> *m_pTextureMemoryUsage = nullptr;
	// OpenGL viewport 原点在 drawable 左下角，记录转换后的实际原点。
	int m_ViewportX = 0;
	int m_ViewportY = 0;

	using SOpenGLRenderTarget = opengl_render_target::STarget;
	std::vector<SOpenGLRenderTarget> m_vRenderTargets;
	opengl_render_target::COffscreenState m_OffscreenState;
	opengl_render_target::CResolveBudget m_ResolveBudget;
	SOpenGLRenderTarget m_BackbufferResolve;
	uint64_t m_ResourceFrame = 0;
	void DestroyBackbufferCaptureResolveTarget();
	opengl_render_target::SWindowState ReadWindowState();
	static void RestoreFramebuffers(const opengl_render_target::SWindowState &Window);
	bool m_RenderTargetActive = false;
	// 旧版 GL 不创建滤镜程序，离屏入口也必须据此保留清空。
	bool m_GaussianBlurProgramValid = false;
	int m_ActiveRenderTargetId = -1;

	// 所有读回统一保存像素打包状态。外部 GL 状态里的行长或跳过量不能写出目标范围。
	enum class EPixelSource
	{
		ATTACHMENT,
		BACKBUFFER,
		PRESENTED,
	};

	class CPixelPackScope
	{
		TWGLint m_OriginalBuffer = 0;
		TWGLuint m_BoundBuffer = 0;
		TWGLint m_Alignment = 0;
#if !defined(BACKEND_AS_OPENGL_ES) || defined(CONF_BACKEND_OPENGL_ES3)
		TWGLint m_RowLength = 0;
		TWGLint m_SkipRows = 0;
		TWGLint m_SkipPixels = 0;
#endif
#ifndef BACKEND_AS_OPENGL_ES
		TWGLint m_ReadBuffer = 0;
#endif

	public:
		CPixelPackScope(const CCommandProcessorFragment_OpenGL &Backend, EPixelSource Source, bool MultipleRows);
		CPixelPackScope(const CPixelPackScope &) = delete;
		CPixelPackScope &operator=(const CPixelPackScope &) = delete;
		~CPixelPackScope();
		void Bind(TWGLuint Buffer);
	};

	struct SReadbackPbo
	{
		TWGLuint m_Pbo = 0;
		size_t m_Capacity = 0;
		void *m_pFence = nullptr;
	};
	using TTargetReadbacks = CGraphicsTargetReadbacks<SReadbackPbo>;
	TTargetReadbacks m_TargetReadbacks;
	SReadbackPbo m_WindowPbo;
	uint64_t m_LastWindowReadback = 0;
	ivec2 m_WindowReadbackSize{};
	bool m_PboMapSupported = false;
	std::atomic<uint64_t> *m_pReadbackMemoryUsage = nullptr;
	bool ReserveReadbackPbo(SReadbackPbo &Buffer, size_t Bytes, CPixelPackScope &Pack);
	void ReleaseReadbackPbo(SReadbackPbo &Buffer);
	static bool CopyReadbackPbo(const SReadbackPbo &Buffer, uint8_t *pDestination, const readback_image::SRgbaLayout &Layout);
	void FinishReadbackPbo(TTargetReadbacks::SSlot &Slot, bool Wait);
	void ReleaseReadbacks();
	void AdvanceReadbacks();
	void AbortReadbacks() noexcept override;

	// 独立于截图和视频导出的读回，按提交顺序在每次换帧前检查。
	struct SPixelSample
	{
		TWGLuint m_Pbo = 0;
		void *m_pFence = nullptr;
		CFramePixelRequest m_Request{};
	};
	std::array<SPixelSample, CFramePixelSamples::SLOT_COUNT> m_aPixelSamples{};
	size_t m_FirstPixelSample = 0;
	size_t m_NumPixelSamples = 0;
	bool m_PixelPackBuffers = false;
	bool m_AsyncPixelSamples = false;
	bool m_PixelWindowActive = true;
	void ReleasePixelSamples();
	void PollPixelSamples();
	void SampleFramePixel(const CFramePixelRequest &Request);

	uint32_t m_CanvasWidth = 0;
	uint32_t m_CanvasHeight = 0;
	bool m_HasDisplayCutout = false;

	TWGLint m_MaxTexSize = 0;

	bool m_Has2DArrayTextures;
	bool m_Has2DArrayTexturesAsExtension;
	TWGLenum m_2DArrayTarget;
	bool m_Has3DTextures;
	bool m_HasMipMaps;
	bool m_HasNPOTTextures;

	bool m_HasShaders;
	EBlendMode m_LastBlendMode; // avoid all possible opengl state changes
	bool m_LastClipEnable;
	std::array<int, 4> m_aLastScissor{};

	int m_OpenGLTextureLodBIAS;

	bool m_IsOpenGLES;
	SBackendCapabilities *m_pBackendCapabilities = nullptr;

	bool IsTexturedState(const CCommandBuffer::SState &State);

	bool InitOpenGL(const SCommand_Init *pCommand);
	static bool FailOpenGLInit(const SCommand_Init *pCommand, const char *pMessage);

	void SetState(const CCommandBuffer::SState &State, bool Use2DArrayTexture = false);
	void SetClipRect(const CCommandBuffer::SState &State);
	void SetScissor(int X, int Y, int Width, int Height);
	virtual bool IsNewApi() { return false; }
	void DestroyTexture(int Slot);

	bool GetPresentedImageData(uint32_t &Width, uint32_t &Height, CImageInfo::EImageFormat &Format, std::vector<uint8_t> &vDstData) override;

	static size_t GLFormatToPixelSize(int GLFormat);
	static bool TextureBufferSize(size_t Width, size_t Height, size_t PixelSize, size_t &BufferSize)
	{
		if(Width == 0 || Height == 0 || PixelSize == 0)
		{
			BufferSize = 0;
			return false;
		}
		if(Width > std::numeric_limits<size_t>::max() / Height)
		{
			BufferSize = 0;
			return false;
		}
		const size_t PixelCount = Width * Height;
		if(PixelCount > std::numeric_limits<size_t>::max() / PixelSize)
		{
			BufferSize = 0;
			return false;
		}
		BufferSize = PixelCount * PixelSize;
		return true;
	}

	void UpdateBoundTexture(int Slot, int X, int Y, int Width, int Height, int GLFormat, const uint8_t *pPixels);
	void TextureCreate(int Slot, int Width, int Height, int GLFormat, int GLStoreFormat, int Flags, CGraphicsUploadData<uint8_t> pTexData);

	virtual bool Cmd_Init(const SCommand_Init *pCommand);
	virtual void Cmd_Shutdown(const SCommand_Shutdown *pCommand) {}
	virtual void Cmd_Texture_Destroy(const CCommandBuffer::SCommand_Texture_Destroy *pCommand);
	virtual void Cmd_Texture_Create(const CCommandBuffer::SCommand_Texture_Create *pCommand);
	virtual void Cmd_Texture_Update(const CCommandBuffer::SCommand_Texture_Update *pCommand);
	virtual void Cmd_TextTexture_Update(const CCommandBuffer::SCommand_TextTexture_Update *pCommand);
	virtual void Cmd_TextTextures_Destroy(const CCommandBuffer::SCommand_TextTextures_Destroy *pCommand);
	virtual void Cmd_TextTextures_Create(const CCommandBuffer::SCommand_TextTextures_Create *pCommand);
	virtual void Cmd_Clear(const CCommandBuffer::SCommand_Clear *pCommand);
	virtual void Cmd_Render(const CCommandBuffer::SCommand_Render *pCommand);
	virtual void Cmd_RenderMediaIslandSdf(const CCommandBuffer::SCommand_RenderMediaIslandSdf *pCommand) {}
	virtual void Cmd_RenderRoundedRectSdf(const CCommandBuffer::SCommand_RenderRoundedRectSdf *pCommand) {}
	virtual void Cmd_RenderProceduralRing(const CCommandBuffer::SCommand_RenderProceduralRing *pCommand) {}
	virtual void Cmd_RenderProceduralEntityBatch(const CCommandBuffer::SCommand_RenderProceduralEntityBatch *pCommand) {}
	virtual void Cmd_CreateMesh3D(const CCommandBuffer::SCommand_CreateMesh3D *pCommand) {}
	virtual void Cmd_DeleteMesh3D(const CCommandBuffer::SCommand_DeleteMesh3D *pCommand) {}
	virtual void Cmd_Begin3D(const CCommandBuffer::SCommand_Begin3D *pCommand) {}
	virtual void Cmd_DrawMesh3D(const CCommandBuffer::SCommand_DrawMesh3D *pCommand) {}
	virtual void Cmd_End3D(const CCommandBuffer::SCommand_End3D *pCommand) {}
	virtual void Cmd_RenderTex3D(const CCommandBuffer::SCommand_RenderTex3D *pCommand) { dbg_assert_failed("Call of unsupported Cmd_RenderTex3D"); }
	virtual void Cmd_RenderTarget_Create(const CCommandBuffer::SCommand_RenderTarget_Create *pCommand);
	virtual void Cmd_RenderTarget_Destroy(const CCommandBuffer::SCommand_RenderTarget_Destroy *pCommand);
	virtual void Cmd_RenderTarget_Begin(const CCommandBuffer::SCommand_RenderTarget_Begin *pCommand);
	virtual void Cmd_RenderTarget_End(const CCommandBuffer::SCommand_RenderTarget_End *pCommand);
	virtual void Cmd_RenderTarget_Draw(const CCommandBuffer::SCommand_RenderTarget_Draw *pCommand);
	virtual void Cmd_RenderTarget_CaptureBackbuffer(const CCommandBuffer::SCommand_RenderTarget_CaptureBackbuffer *pCommand) {}
	virtual void Cmd_RenderTarget_GaussianBlurPass(const CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass *pCommand) {}
	virtual void Cmd_RenderTarget_Readback(const CCommandBuffer::SCommand_RenderTarget_Readback *pCommand);
	virtual void Cmd_RenderTarget_ReadbackFlush(const CCommandBuffer::SCommand_RenderTarget_ReadbackFlush *pCommand);
	virtual void Cmd_ReadPixel(const CCommandBuffer::SCommand_TrySwapAndReadPixel *pCommand);
	virtual void Cmd_Screenshot(const CCommandBuffer::SCommand_TrySwapAndScreenshot *pCommand);

	virtual void Cmd_Update_Viewport(const CCommandBuffer::SCommand_Update_Viewport *pCommand);

	virtual void Cmd_CreateBufferObject(const CCommandBuffer::SCommand_CreateBufferObject *pCommand) { dbg_assert_failed("Call of unsupported Cmd_CreateBufferObject"); }
	virtual void Cmd_RecreateBufferObject(const CCommandBuffer::SCommand_RecreateBufferObject *pCommand) { dbg_assert_failed("Call of unsupported Cmd_RecreateBufferObject"); }
	virtual void Cmd_UpdateBufferObject(const CCommandBuffer::SCommand_UpdateBufferObject *pCommand) { dbg_assert_failed("Call of unsupported Cmd_UpdateBufferObject"); }
	virtual void Cmd_DeleteBufferObject(const CCommandBuffer::SCommand_DeleteBufferObject *pCommand) { dbg_assert_failed("Call of unsupported Cmd_DeleteBufferObject"); }

	virtual void Cmd_CreateBufferContainer(const CCommandBuffer::SCommand_CreateBufferContainer *pCommand) { dbg_assert_failed("Call of unsupported Cmd_CreateBufferContainer"); }
	virtual void Cmd_UpdateBufferContainer(const CCommandBuffer::SCommand_UpdateBufferContainer *pCommand) { dbg_assert_failed("Call of unsupported Cmd_UpdateBufferContainer"); }
	virtual void Cmd_DeleteBufferContainer(const CCommandBuffer::SCommand_DeleteBufferContainer *pCommand) { dbg_assert_failed("Call of unsupported Cmd_DeleteBufferContainer"); }
	virtual void Cmd_IndicesRequiredNumNotify(const CCommandBuffer::SCommand_IndicesRequiredNumNotify *pCommand) { dbg_assert_failed("Call of unsupported Cmd_IndicesRequiredNumNotify"); }

	virtual void Cmd_RenderTileLayer(const CCommandBuffer::SCommand_RenderTileLayer *pCommand) { dbg_assert_failed("Call of unsupported Cmd_RenderTileLayer"); }
	virtual void Cmd_RenderBorderTile(const CCommandBuffer::SCommand_RenderBorderTile *pCommand) { dbg_assert_failed("Call of unsupported Cmd_RenderBorderTile"); }
	virtual void Cmd_RenderQuadLayer(const CCommandBuffer::SCommand_RenderQuadLayer *pCommand, bool Grouped) { dbg_assert_failed("Call of unsupported Cmd_RenderQuadLayer"); }
	virtual void Cmd_RenderText(const CCommandBuffer::SCommand_RenderText *pCommand) { dbg_assert_failed("Call of unsupported Cmd_RenderText"); }
	virtual void Cmd_RenderQuadContainer(const CCommandBuffer::SCommand_RenderQuadContainer *pCommand) { dbg_assert_failed("Call of unsupported Cmd_RenderQuadContainer"); }
	virtual void Cmd_RenderQuadContainerEx(const CCommandBuffer::SCommand_RenderQuadContainerEx *pCommand) { dbg_assert_failed("Call of unsupported Cmd_RenderQuadContainerEx"); }
	virtual void Cmd_RenderQuadContainerAsSpriteMultiple(const CCommandBuffer::SCommand_RenderQuadContainerAsSpriteMultiple *pCommand) { dbg_assert_failed("Call of unsupported Cmd_RenderQuadContainerAsSpriteMultiple"); }

public:
	CCommandProcessorFragment_OpenGL();
	~CCommandProcessorFragment_OpenGL() override { AbortReadbacks(); }

	ERunCommandReturnTypes RunCommand(const CCommandBuffer::SCommand *pBaseCommand) override;
};

class CCommandProcessorFragment_OpenGL2 : public CCommandProcessorFragment_OpenGL
{
	struct SBufferContainer
	{
		SBufferContainerInfo m_ContainerInfo;
	};
	std::vector<SBufferContainer> m_vBufferContainers;

#ifndef BACKEND_AS_OPENGL_ES
	GL_SVertexTex3D m_aStreamVertices[1024 * 4];
#endif

	struct SBufferObject
	{
		TWGLuint m_BufferObjectId = 0;
		COpenGLBufferData m_Data;
	};

	std::vector<SBufferObject> m_vBufferObjectIndices;

#ifndef BACKEND_GL_MODERN_API
	bool DoAnalyzeStep(size_t CheckCount, size_t VerticesCount, uint8_t aFakeTexture[], size_t SingleImageSize);
	bool IsTileMapAnalysisSucceeded();
	void BufferObjectError(const char *pReason);
	void DeleteBufferObject(int Index);
#endif

	void UseProgram(CGLSLTWProgram *pProgram);

protected:
	template<typename TProgram, typename TShader>
	static bool AttachProgramStages(TProgram &Program, TShader &Vertex, TShader &Fragment)
	{
		if(!Vertex.IsLoaded() || !Fragment.IsLoaded() || Vertex.GetShaderId() == 0 || Fragment.GetShaderId() == 0)
			return false;
		Program.CreateProgram();
		return Program.GetProgramId() != 0 && Program.AddShader(&Vertex) && Program.AddShader(&Fragment);
	}

#ifndef BACKEND_GL_MODERN_API
	static constexpr size_t TILE_PROBE_LAYER_SIDE = 64;
	static constexpr size_t TILE_PROBE_LAYER_COUNT = 256;
	static constexpr size_t TILE_PROBE_LAYER_BYTES = TILE_PROBE_LAYER_SIDE * TILE_PROBE_LAYER_SIDE * 4;
	static constexpr size_t TILE_PROBE_COLOR_STEPS = 5;
	static constexpr size_t TILE_PROBE_CHECK_COUNT = TILE_PROBE_COLOR_STEPS * TILE_PROBE_COLOR_STEPS * TILE_PROBE_COLOR_STEPS;

	static CGraphicsUploadData<uint8_t> CreateTileProbePixels(void *(*pfnAllocate)(size_t) = std::malloc)
	{
		CGraphicsUploadData<uint8_t> pPixels(static_cast<uint8_t *>(pfnAllocate(TILE_PROBE_LAYER_COUNT * TILE_PROBE_LAYER_BYTES)));
		if(pPixels == nullptr)
			return nullptr;

		for(size_t Layer = 0; Layer < TILE_PROBE_CHECK_COUNT; ++Layer)
		{
			const uint8_t aColor[] = {
				static_cast<uint8_t>(25 + 50 * (Layer / (TILE_PROBE_COLOR_STEPS * TILE_PROBE_COLOR_STEPS))),
				static_cast<uint8_t>(25 + 50 * (Layer / TILE_PROBE_COLOR_STEPS % TILE_PROBE_COLOR_STEPS)),
				static_cast<uint8_t>(25 + 50 * (Layer % TILE_PROBE_COLOR_STEPS)),
				255};
			uint8_t *pLayer = pPixels.get() + Layer * TILE_PROBE_LAYER_BYTES;
			for(size_t Offset = 0; Offset < TILE_PROBE_LAYER_BYTES; Offset += sizeof(aColor))
				std::memcpy(pLayer + Offset, aColor, sizeof(aColor));
		}

		// 驱动会读取全部 256 层，即使探测只采样前 125 层。
		std::memset(pPixels.get() + TILE_PROBE_CHECK_COUNT * TILE_PROBE_LAYER_BYTES, 0,
			(TILE_PROBE_LAYER_COUNT - TILE_PROBE_CHECK_COUNT) * TILE_PROBE_LAYER_BYTES);
		return pPixels;
	}
#endif

	void SetBlendAndClip(const CCommandBuffer::SState &State);
	void SelectTextureUnit(unsigned Unit);
	void BindSampledTexture(unsigned Unit, TWGLuint Target, TWGLuint Texture, TWGLuint Sampler);
	void BindTexture2D(CTexture &Texture, EWrapMode WrapMode, unsigned Unit);
	void SetState(const CCommandBuffer::SState &State, CGLSLTWProgram *pProgram, bool Use2DArrayTextures = false);
	bool InitTileProgram(CGLSLTileProgram *pProgram, CGLSLCompiler &Compiler, IStorage *pStorage, bool Textured, bool Border);

#ifndef BACKEND_GL_MODERN_API
	bool Cmd_Init(const SCommand_Init *pCommand) override;
	void Cmd_Shutdown(const SCommand_Shutdown *pCommand) override;

	void Cmd_RenderTex3D(const CCommandBuffer::SCommand_RenderTex3D *pCommand) override;

	void Cmd_CreateBufferObject(const CCommandBuffer::SCommand_CreateBufferObject *pCommand) override;
	void Cmd_RecreateBufferObject(const CCommandBuffer::SCommand_RecreateBufferObject *pCommand) override;
	void Cmd_UpdateBufferObject(const CCommandBuffer::SCommand_UpdateBufferObject *pCommand) override;
	void Cmd_DeleteBufferObject(const CCommandBuffer::SCommand_DeleteBufferObject *pCommand) override;

	void Cmd_CreateBufferContainer(const CCommandBuffer::SCommand_CreateBufferContainer *pCommand) override;
	void Cmd_UpdateBufferContainer(const CCommandBuffer::SCommand_UpdateBufferContainer *pCommand) override;
	void Cmd_DeleteBufferContainer(const CCommandBuffer::SCommand_DeleteBufferContainer *pCommand) override;
	void Cmd_IndicesRequiredNumNotify(const CCommandBuffer::SCommand_IndicesRequiredNumNotify *pCommand) override;

	void Cmd_RenderTileLayer(const CCommandBuffer::SCommand_RenderTileLayer *pCommand) override;
	void Cmd_RenderBorderTile(const CCommandBuffer::SCommand_RenderBorderTile *pCommand) override;
#endif

	CGLSLTileProgram *m_pTileProgram = nullptr;
	CGLSLTileProgram *m_pTileProgramTextured = nullptr;
	CGLSLTileProgram *m_pBorderTileProgram = nullptr;
	CGLSLTileProgram *m_pBorderTileProgramTextured = nullptr;
	CGLSLPrimitiveProgram *m_pPrimitive3DProgram = nullptr;
	CGLSLPrimitiveProgram *m_pPrimitive3DProgramTextured = nullptr;
};

class CCommandProcessorFragment_OpenGL3 : public CCommandProcessorFragment_OpenGL2
{
};

#if defined(BACKEND_AS_OPENGL_ES) && defined(CONF_BACKEND_OPENGL_ES3)
#undef BACKEND_GL_MODERN_API
#endif

#endif
