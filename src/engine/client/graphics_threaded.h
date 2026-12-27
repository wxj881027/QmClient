#ifndef ENGINE_CLIENT_GRAPHICS_THREADED_H
#define ENGINE_CLIENT_GRAPHICS_THREADED_H

#include <base/dbg.h>
#include <base/sphore.h>
#include <base/system.h>

#include <engine/client/buffer_container_pool.h>
#include <engine/client/buffer_object_pool.h>
#include <engine/client/graphics_readback_completion.h>
#include <engine/client/graphics_upload_data.h>
#include <engine/client/graphics_vertex_budget.h>
#include <engine/client/optional_backdrop.h>
#include <engine/client/quad_container_render.h>
#include <engine/client/quad_rotation_cache.h>
#include <engine/client/render_target_pool.h>
#include <engine/client/render_target_readback_queue.h>
#include <engine/client/rounded_rect_directions.h>
#include <engine/client/texture_slot_pool.h>
#include <engine/client/video_frame_readbacks.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

struct SDL_Window;
namespace screenshot_save
{
	class CCompletionQueue;
}

constexpr int CMD_BUFFER_DATA_BUFFER_SIZE = 1024 * 1024 * 2;
constexpr int CMD_BUFFER_CMD_BUFFER_SIZE = 1024 * 256;

namespace TextureFlag
{
	inline constexpr uint32_t NO_MIPMAPS = 1 << 0;
	inline constexpr uint32_t TO_3D_TEXTURE = 1 << 1;
	inline constexpr uint32_t TO_2D_ARRAY_TEXTURE = 1 << 2;
	inline constexpr uint32_t NO_2D_TEXTURE = 1 << 3;
};

enum class EPrimitiveType
{
	LINES,
	QUADS,
	TRIANGLES,
};

enum class EBlendMode
{
	NONE,
	ALPHA,
	ADDITIVE,
};

enum class EWrapMode
{
	REPEAT,
	CLAMP,
};

class CCommandBuffer
{
	class CBuffer
	{
		unsigned char *m_pData;
		unsigned m_Size;
		unsigned m_Used;

	public:
		CBuffer(unsigned BufferSize)
		{
			m_Size = BufferSize;
			m_pData = new unsigned char[m_Size];
			m_Used = 0;
		}

		~CBuffer()
		{
			delete[] m_pData;
			m_pData = nullptr;
			m_Used = 0;
			m_Size = 0;
		}

		void Reset()
		{
			m_Used = 0;
		}

		void *Alloc(size_t Requested, size_t Alignment = alignof(std::max_align_t))
		{
			if(Alignment == 0)
				return nullptr;
			size_t Offset = reinterpret_cast<uintptr_t>(m_pData + m_Used) % Alignment;
			if(Offset)
				Offset = Alignment - Offset;

			const size_t Remaining = m_Size - m_Used;
			if(Offset > Remaining || Requested > Remaining - Offset)
				return nullptr;

			void *pPtr = &m_pData[m_Used + Offset];
			m_Used += static_cast<unsigned>(Requested + Offset);
			return pPtr;
		}

		unsigned char *DataPtr() { return m_pData; }
		unsigned DataSize() const { return m_Size; }
		unsigned DataUsed() const { return m_Used; }
	};

public:
	CBuffer m_CmdBuffer;
	size_t m_CommandCount = 0;
	size_t m_RenderCallCount = 0;

	CBuffer m_DataBuffer;

	enum
	{
		MAX_TEXTURES = 1024 * 8,
		MAX_VERTICES = GRAPHICS_VERTEX_CAPACITY,
	};
	static constexpr unsigned INITIAL_QUAD_INDICES = MAX_VERTICES / 4 * 6;
	unsigned m_RequestedIndicesNum = INITIAL_QUAD_INDICES;

	enum
	{
		// command groups
		CMDGROUP_CORE = 0, // commands that everyone has to implement
		CMDGROUP_PLATFORM_GL = 10000, // commands specific to a platform
		CMDGROUP_PLATFORM_SDL = 20000,

		CMD_FIRST = CMDGROUP_CORE,
	};

	enum ECommandBufferCMD
	{
		// synchronization
		CMD_SIGNAL = CMD_FIRST,

		// texture commands
		CMD_TEXTURE_CREATE,
		CMD_TEXTURE_DESTROY,
		CMD_TEXTURE_UPDATE,
		CMD_TEXT_TEXTURES_CREATE,
		CMD_TEXT_TEXTURES_DESTROY,
		CMD_TEXT_TEXTURE_UPDATE,

		// rendering
		CMD_CLEAR,
		CMD_RENDER,
		CMD_RENDER_TEX3D,
		CMD_RENDER_TARGET_CREATE,
		CMD_RENDER_TARGET_DESTROY,
		CMD_RENDER_TARGET_BEGIN,
		CMD_RENDER_TARGET_END,
		CMD_RENDER_TARGET_DRAW,
		CMD_RENDER_TARGET_CAPTURE_BACKBUFFER,
		CMD_RENDER_TARGET_GAUSSIAN_BLUR_PASS,
		CMD_RENDER_TARGET_READBACK,
		CMD_RENDER_TARGET_READBACK_FLUSH, // 结算在途的 PBO 异步读回（像素拷出并点亮完成信号）

		// opengl 2.0+ commands (some are just emulated and only exist in opengl 3.3+)
		CMD_CREATE_BUFFER_OBJECT, // create vbo
		CMD_RECREATE_BUFFER_OBJECT, // recreate vbo
		CMD_UPDATE_BUFFER_OBJECT, // update vbo
		CMD_COPY_BUFFER_OBJECT, // copy vbo to another
		CMD_DELETE_BUFFER_OBJECT, // delete vbo

		CMD_CREATE_BUFFER_CONTAINER, // create vao
		CMD_DELETE_BUFFER_CONTAINER, // delete vao
		CMD_UPDATE_BUFFER_CONTAINER, // update vao

		CMD_INDICES_REQUIRED_NUM_NOTIFY, // create indices that are required

		CMD_RENDER_TILE_LAYER, // render a tilelayer
		CMD_RENDER_BORDER_TILE, // render one tile multiple times
		CMD_RENDER_QUAD_LAYER, // render a quad layer
		CMD_RENDER_QUAD_LAYER_GROUPED, // render a quad layer in groups meaning they all share the same envelope and offset (which can be none)
		CMD_RENDER_TEXT, // render text
		CMD_RENDER_QUAD_CONTAINER, // render a quad buffer container
		CMD_RENDER_QUAD_CONTAINER_EX, // render a quad buffer container with extended parameters
		CMD_RENDER_QUAD_CONTAINER_SPRITE_MULTIPLE, // render a quad buffer container as sprite multiple times

		// swap
		CMD_SWAP,

		// misc
		CMD_MULTISAMPLING,
		CMD_VSYNC,
		CMD_TRY_SWAP_AND_READ_PIXEL,
		CMD_TRY_SWAP_AND_SCREENSHOT,
		CMD_UPDATE_VIEWPORT,

		// in Android a window that minimizes gets destroyed
		CMD_WINDOW_CREATE_NTF,
		CMD_WINDOW_DESTROY_NTF,

		CMD_RENDER_MEDIA_ISLAND_SDF,
		CMD_RENDER_ROUNDED_RECT_SDF,
		CMD_RENDER_PROCEDURAL_RING,
		CMD_RENDER_PROCEDURAL_ENTITY_BATCH,
		CMD_CREATE_MESH_3D,
		CMD_DELETE_MESH_3D,
		CMD_BEGIN_3D,
		CMD_DRAW_MESH_3D,
		CMD_END_3D,
		CMD_TRACY_GPU_MARKER, // 诊断专用：命令流内 GPU 区起止标记（仅构建开启 Tracy 时有后端实现）

		CMD_COUNT,
	};

	typedef vec2 SPoint;
	typedef vec2 STexCoord;
	typedef GL_SColorf SColorf;
	typedef GL_SColor SColor;
	typedef GL_SVertex SVertex;
	typedef GL_SVertexTex3D SVertexTex3D;
	typedef GL_SVertexTex3DStream SVertexTex3DStream;

	struct SCommand
	{
	public:
		SCommand(unsigned Cmd) :
			m_Cmd(Cmd), m_pNext(nullptr) {}
		unsigned m_Cmd;
		SCommand *m_pNext;
	};

	struct SCommand_Upload : public SCommand
	{
		SCommand_Upload(unsigned Cmd) :
			SCommand(Cmd) {}
		SCommand_Upload *m_pNextUpload = nullptr;
	};

	// 纯传输结构，构造时一律给出确定的初值：命令结构里的 m_State 是裸成员，
	// 少数调用点（含测试）只填需要的字段，剩下的若靠栈残留取值，就会表现为
	// 「同一份绘制代码在某些栈布局下被裁成空、在另一些下正常」的偶发空白。
	struct SState
	{
		EBlendMode m_BlendMode = EBlendMode::NONE;
		EWrapMode m_WrapMode = EWrapMode::REPEAT;
		int m_Texture = -1;
		SPoint m_ScreenTL = SPoint(0.0f, 0.0f);
		SPoint m_ScreenBR = SPoint(0.0f, 0.0f);

		// clip
		bool m_ClipEnable = false;
		int m_ClipX = 0;
		int m_ClipY = 0;
		int m_ClipW = 0;
		int m_ClipH = 0;
	};

	struct SCommand_Clear : public SCommand
	{
		SCommand_Clear() :
			SCommand(CMD_CLEAR) {}
		SColorf m_Color;
		bool m_ForceClear;
	};

	struct SCommand_Signal : public SCommand
	{
		SCommand_Signal() :
			SCommand(CMD_SIGNAL) {}
		CSemaphore *m_pSemaphore;
	};

	struct SCommand_Render : public SCommand
	{
		SCommand_Render() :
			SCommand(CMD_RENDER) {}
		SState m_State;
		EPrimitiveType m_PrimType;
		unsigned m_PrimCount;
		SVertex *m_pVertices; // you should use the command buffer data to allocate vertices for this command
	};

	struct SCommand_RenderMediaIslandSdf : public SCommand
	{
		SCommand_RenderMediaIslandSdf() :
			SCommand(CMD_RENDER_MEDIA_ISLAND_SDF) {}
		SState m_State;
		IGraphics::SMediaIslandSdfParams m_Params;
		int m_BackdropTargetId = -1;
		EPrimitiveType m_PrimType = EPrimitiveType::QUADS;
		unsigned m_PrimCount = 1;
		SVertex *m_pVertices = nullptr;
	};

	struct SCommand_RenderRoundedRectSdf : public SCommand
	{
		SCommand_RenderRoundedRectSdf() :
			SCommand(CMD_RENDER_ROUNDED_RECT_SDF) {}
		SState m_State;
		IGraphics::SRoundedRectSdfParams m_Params;
		EPrimitiveType m_PrimType = EPrimitiveType::QUADS;
		unsigned m_PrimCount = 1;
		SVertex *m_pVertices = nullptr;
	};

	struct SCommand_RenderProceduralRing : public SCommand
	{
		SCommand_RenderProceduralRing() :
			SCommand(CMD_RENDER_PROCEDURAL_RING) {}
		SState m_State;
		vec4 m_RingParams{};
		EPrimitiveType m_PrimType = EPrimitiveType::QUADS;
		unsigned m_PrimCount = 1;
		SVertex *m_pVertices = nullptr;
	};

	struct SCommand_RenderProceduralEntityBatch : public SCommand
	{
		SCommand_RenderProceduralEntityBatch() :
			SCommand(CMD_RENDER_PROCEDURAL_ENTITY_BATCH) {}
		SState m_State;
		IGraphics::SProceduralEntityBatchParams m_Params{};
		EPrimitiveType m_PrimType = EPrimitiveType::QUADS;
		unsigned m_PrimCount = 1;
		SVertex *m_pVertices = nullptr;
	};

	struct SCommand_CreateMesh3D : public SCommand_Upload
	{
		SCommand_CreateMesh3D() :
			SCommand_Upload(CMD_CREATE_MESH_3D) {}
		int m_MeshId = -1;
		int m_VertexCount = 0;
		bool m_DeletePointer = false;
		mutable GL_SVertex3D *m_pVertices = nullptr;
	};

	struct SCommand_DeleteMesh3D : public SCommand
	{
		SCommand_DeleteMesh3D() :
			SCommand(CMD_DELETE_MESH_3D) {}
		int m_MeshId = -1;
	};

	struct S3DViewUniformData
	{
		std::array<float, 16> m_aViewProj{};
		vec3 m_CameraPos{};
		vec3 m_LightDir{};
		vec3 m_LightColor{};
		vec3 m_SkyColor{};
		vec3 m_GroundColor{};
		float m_Exposure = 1.0f;
		float m_PressScale = 1.0f;
		float m_KeyBrightness = 1.0f;
		int m_HoverKey = -1;
		int m_SelectedKey = -1;
		int m_AtlasTexture = -1;
		int m_KeyCount = 0;
		std::array<float, IGraphics::S3DView::MAX_KEYS> m_aKeyPress{};
		std::array<vec4, IGraphics::S3DView::MAX_KEYS> m_aKeyColor{};
	};

	struct SCommand_Begin3D : public SCommand
	{
		SCommand_Begin3D() :
			SCommand(CMD_BEGIN_3D) {}
		SState m_State;
		S3DViewUniformData *m_pView = nullptr;
	};

	struct SCommand_TracyGpuMarker : public SCommand
	{
		SCommand_TracyGpuMarker() :
			SCommand(CMD_TRACY_GPU_MARKER) {}
		bool m_Begin = true;
		const char *m_pName = nullptr; // 静态字符串字面量，生命周期不限
	};

	struct SCommand_DrawMesh3D : public SCommand
	{
		SCommand_DrawMesh3D() :
			SCommand(CMD_DRAW_MESH_3D) {}
		int m_MeshId = -1;
		IGraphics::S3DMeshDrawOptions m_Options{};
	};

	struct SCommand_End3D : public SCommand
	{
		SCommand_End3D() :
			SCommand(CMD_END_3D) {}
		SState m_State;
	};

	struct SCommand_RenderTex3D : public SCommand
	{
		SCommand_RenderTex3D() :
			SCommand(CMD_RENDER_TEX3D) {}
		SState m_State;
		EPrimitiveType m_PrimType;
		unsigned m_PrimCount;
		SVertexTex3DStream *m_pVertices; // you should use the command buffer data to allocate vertices for this command
	};

	struct SCommand_RenderTarget_Create : public SCommand
	{
		SCommand_RenderTarget_Create() :
			SCommand(CMD_RENDER_TARGET_CREATE) {}
		int m_TargetId = -1;
		int m_Width = 0;
		int m_Height = 0;
		int m_SampleCount = 1;
		bool m_WithDepth = false;
	};

	struct SCommand_RenderTarget_Destroy : public SCommand
	{
		SCommand_RenderTarget_Destroy() :
			SCommand(CMD_RENDER_TARGET_DESTROY) {}
		int m_TargetId = -1;
	};

	struct SCommand_RenderTarget_Begin : public SCommand
	{
		SCommand_RenderTarget_Begin() :
			SCommand(CMD_RENDER_TARGET_BEGIN) {}
		int m_TargetId = -1;
		SColorf m_ClearColor;
		SState m_State;
	};

	struct SCommand_RenderTarget_End : public SCommand
	{
		SCommand_RenderTarget_End() :
			SCommand(CMD_RENDER_TARGET_END) {}
		SState m_State;
	};

	struct SCommand_RenderTarget_Draw : public SCommand
	{
		SCommand_RenderTarget_Draw() :
			SCommand(CMD_RENDER_TARGET_DRAW) {}
		int m_TargetId = -1;
		float m_X = 0.0f;
		float m_Y = 0.0f;
		float m_W = 0.0f;
		float m_H = 0.0f;
		float m_Alpha = 1.0f;
		unsigned m_PrimCount = 0;
		SVertex *m_pVertices = nullptr;
		SState m_State;
		// 8-bit 帧缓冲输出前的静态 IGN 抖动开关（UI 模糊最终全分辨率合成使用）。
		int m_DitherBand = 0;
	};

	struct SCommand_RenderTarget_CaptureBackbuffer : public SCommand
	{
		SCommand_RenderTarget_CaptureBackbuffer() :
			SCommand(CMD_RENDER_TARGET_CAPTURE_BACKBUFFER) {}
		int m_TargetId = -1;
		SBackdropRegions m_Regions;
	};

	struct SCommand_RenderTarget_GaussianBlurPass : public SCommand
	{
		SCommand_RenderTarget_GaussianBlurPass() :
			SCommand(CMD_RENDER_TARGET_GAUSSIAN_BLUR_PASS) {}
		int m_SourceTargetId = -1;
		int m_Radius = 0;
		bool m_Horizontal = false;
		IGraphics::EBlurMode m_Mode = IGraphics::EBlurMode::GAUSSIAN;
		int m_Pass = 0;
		bool m_Upsample = false;
		ivec2 m_SourceSize = ivec2(0, 0);
		ivec2 m_DestinationSize = ivec2(0, 0);
		SBackdropRegions m_Regions;
		std::array<float, IGraphics::GAUSSIAN_BLUR_MAX_RADIUS + 1> m_aWeights{};
	};

	struct SCommand_RenderTarget_Readback : public SCommand
	{
		SCommand_RenderTarget_Readback() :
			SCommand(CMD_RENDER_TARGET_READBACK) {}
		int m_TargetId = -1;
		CImageInfo *m_pImage = nullptr;
		// 读回真正结算（像素落地）时点亮的完成信号；空表示调用方不轮询。
		// PBO 双缓冲下结算发生在后续的读回/Flush 命令里，不能在命令返回时提前点亮。
		// 接纳后由命令缓冲持有；异步后端取走并清空此指针。
		mutable CSemaphore *m_pCompletion = nullptr;
		SCommand_RenderTarget_Readback *m_pNextReadback = nullptr;
	};

	struct SCommand_RenderTarget_ReadbackFlush : public SCommand
	{
		SCommand_RenderTarget_ReadbackFlush() :
			SCommand(CMD_RENDER_TARGET_READBACK_FLUSH) {}
	};

	struct SCommand_CreateBufferObject : public SCommand_Upload
	{
		SCommand_CreateBufferObject() :
			SCommand_Upload(CMD_CREATE_BUFFER_OBJECT) {}

		int m_BufferIndex;

		bool m_DeletePointer = false;
		mutable void *m_pUploadData = nullptr;
		size_t m_DataSize;

		int m_Flags; // @see EBufferObjectCreateFlags
	};

	struct SCommand_RecreateBufferObject : public SCommand_Upload
	{
		SCommand_RecreateBufferObject() :
			SCommand_Upload(CMD_RECREATE_BUFFER_OBJECT) {}

		int m_BufferIndex;

		bool m_DeletePointer = false;
		mutable void *m_pUploadData = nullptr;
		size_t m_DataSize;

		int m_Flags; // @see EBufferObjectCreateFlags
	};

	struct SCommand_UpdateBufferObject : public SCommand_Upload
	{
		SCommand_UpdateBufferObject() :
			SCommand_Upload(CMD_UPDATE_BUFFER_OBJECT) {}

		int m_BufferIndex;

		bool m_DeletePointer = false;
		void *m_pOffset;
		mutable void *m_pUploadData = nullptr;
		size_t m_DataSize;
	};

	struct SCommand_CopyBufferObject : public SCommand
	{
		SCommand_CopyBufferObject() :
			SCommand(CMD_COPY_BUFFER_OBJECT) {}

		int m_WriteBufferIndex;
		int m_ReadBufferIndex;

		size_t m_ReadOffset;
		size_t m_WriteOffset;
		size_t m_CopySize;
	};

	struct SCommand_DeleteBufferObject : public SCommand
	{
		SCommand_DeleteBufferObject() :
			SCommand(CMD_DELETE_BUFFER_OBJECT) {}

		int m_BufferIndex;
	};

	struct SCommand_CreateBufferContainer : public SCommand
	{
		SCommand_CreateBufferContainer() :
			SCommand(CMD_CREATE_BUFFER_CONTAINER) {}

		int m_BufferContainerIndex;

		int m_Stride;
		int m_VertBufferBindingIndex;

		size_t m_AttrCount;
		SBufferContainerInfo::SAttribute *m_pAttributes;
	};

	struct SCommand_UpdateBufferContainer : public SCommand
	{
		SCommand_UpdateBufferContainer() :
			SCommand(CMD_UPDATE_BUFFER_CONTAINER) {}

		int m_BufferContainerIndex;

		int m_Stride;
		int m_VertBufferBindingIndex;

		size_t m_AttrCount;
		SBufferContainerInfo::SAttribute *m_pAttributes;
	};

	struct SCommand_DeleteBufferContainer : public SCommand
	{
		SCommand_DeleteBufferContainer() :
			SCommand(CMD_DELETE_BUFFER_CONTAINER) {}

		int m_BufferContainerIndex;
		bool m_DestroyAllBO;
	};

	struct SCommand_IndicesRequiredNumNotify : public SCommand
	{
		SCommand_IndicesRequiredNumNotify() :
			SCommand(CMD_INDICES_REQUIRED_NUM_NOTIFY) {}

		unsigned int m_RequiredIndicesNum;
	};

	struct SCommand_RenderTileLayer : public SCommand
	{
		SCommand_RenderTileLayer() :
			SCommand(CMD_RENDER_TILE_LAYER) {}
		SState m_State;
		SColorf m_Color; // the color of the whole tilelayer -- already enveloped

		int m_BufferContainerIndex;
		bool m_Repeated = false;
		unsigned int m_RangeCount = 0;
		STileLayerDrawRange m_InlineRange{};
		const STileLayerDrawRange *m_pRanges = nullptr;

		std::span<const STileLayerDrawRange> Ranges() const
		{
			// 命令会被复制进缓冲区，单段的地址只能在读取时取得。
			if(m_RangeCount == 1)
				return {&m_InlineRange, 1};
			if(!m_pRanges)
				return {};
			return {m_pRanges, m_RangeCount};
		}
	};

	struct SCommand_RenderBorderTile : public SCommand
	{
		SCommand_RenderBorderTile() :
			SCommand(CMD_RENDER_BORDER_TILE) {}
		SState m_State;
		SColorf m_Color; // the color of the whole tilelayer -- already enveloped
		char *m_pIndicesOffset;
		uint32_t m_DrawNum;
		int m_BufferContainerIndex;

		vec2 m_Offset;
		vec2 m_Scale;
	};

	struct SCommand_RenderQuadLayer : public SCommand
	{
		SCommand_RenderQuadLayer(bool Grouped) :
			SCommand(Grouped ? CMD_RENDER_QUAD_LAYER_GROUPED : CMD_RENDER_QUAD_LAYER) {}
		SState m_State;

		int m_BufferContainerIndex;
		SQuadRenderInfo *m_pQuadInfo;
		size_t m_QuadNum;
		int m_QuadOffset;
		// 8-bit 帧缓冲输出前的静态 IGN 抖动开关（仅无贴图顶点色 Quad 分支使用）。
		int m_DitherBand = 0;
	};

	struct SCommand_RenderText : public SCommand
	{
		SCommand_RenderText() :
			SCommand(CMD_RENDER_TEXT) {}
		SState m_State;

		int m_BufferContainerIndex;
		int m_TextureSize;

		int m_TextTextureIndex;
		int m_TextOutlineTextureIndex;

		int m_DrawNum;
		ColorRGBA m_TextColor;
		ColorRGBA m_TextOutlineColor;
	};

	struct SCommand_RenderQuadContainer : public SCommand
	{
		SCommand_RenderQuadContainer() :
			SCommand(CMD_RENDER_QUAD_CONTAINER) {}
		SState m_State;

		int m_BufferContainerIndex;

		unsigned int m_DrawNum;
		void *m_pOffset;
	};

	struct SCommand_RenderQuadContainerEx : public SCommand
	{
		SCommand_RenderQuadContainerEx() :
			SCommand(CMD_RENDER_QUAD_CONTAINER_EX) {}
		SState m_State;

		int m_BufferContainerIndex;

		float m_Rotation;
		SPoint m_Center;

		SColorf m_VertexColor;

		unsigned int m_DrawNum;
		void *m_pOffset;
	};

	struct SCommand_RenderQuadContainerAsSpriteMultiple : public SCommand
	{
		SCommand_RenderQuadContainerAsSpriteMultiple() :
			SCommand(CMD_RENDER_QUAD_CONTAINER_SPRITE_MULTIPLE) {}
		SState m_State;

		int m_BufferContainerIndex;

		IGraphics::SRenderSpriteInfo *m_pRenderInfo;

		SPoint m_Center;
		SColorf m_VertexColor;

		unsigned int m_DrawNum;
		unsigned int m_DrawCount;
		void *m_pOffset;
	};

	struct SCommand_TrySwapAndReadPixel : public SCommand
	{
		SCommand_TrySwapAndReadPixel() :
			SCommand(CMD_TRY_SWAP_AND_READ_PIXEL) {}
		ivec2 m_Position;
		SColorf *m_pColor; // processor will fill this out
		bool *m_pSwapped; // processor may set this to true, must be initialized to false by the caller
	};

	struct SCommand_TrySwapAndScreenshot : public SCommand
	{
		SCommand_TrySwapAndScreenshot() :
			SCommand(CMD_TRY_SWAP_AND_SCREENSHOT) {}
		CImageInfo *m_pImage; // processor will fill this out, the one who adds this command must free the data as well
		bool *m_pSwapped; // processor may set this to true, must be initialized to false by the caller
	};

	struct SCommand_Swap : public SCommand
	{
		uint64_t m_ClientFrame = 0;

		SCommand_Swap() :
			SCommand(CMD_SWAP) {}
	};

	struct SCommand_VSync : public SCommand
	{
		SCommand_VSync() :
			SCommand(CMD_VSYNC) {}

		int m_VSync;
		bool *m_pRetOk;
	};

	struct SCommand_MultiSampling : public SCommand
	{
		SCommand_MultiSampling() :
			SCommand(CMD_MULTISAMPLING) {}

		uint32_t m_RequestedMultiSamplingCount;
		uint32_t *m_pRetMultiSamplingCount;
		bool *m_pRetOk;
	};

	struct SCommand_Update_Viewport : public SCommand
	{
		SCommand_Update_Viewport() :
			SCommand(CMD_UPDATE_VIEWPORT) {}

		// viewport 矩形以 drawable 左上角为原点。
		int m_X = 0;
		int m_Y = 0;
		int m_Width = 0;
		int m_Height = 0;
		// viewport 可能小于整张 drawable，需要保留 drawable 尺寸给后端。
		int m_DrawableWidth = 0;
		int m_DrawableHeight = 0;
		bool m_ByResize = false; // resized by an resize event.. a hint to make clear that the viewport update can be deferred if wanted
	};

	struct SCommand_Texture_Create : public SCommand_Upload
	{
		SCommand_Texture_Create() :
			SCommand_Upload(CMD_TEXTURE_CREATE) {}

		// texture information
		int m_Slot;

		size_t m_Width;
		size_t m_Height;
		int m_Flags;
		// data must be in RGBA format
		mutable uint8_t *m_pData = nullptr;
		mutable SGraphicsUploadRelease m_Release;
	};

	struct SCommand_Texture_Destroy : public SCommand
	{
		SCommand_Texture_Destroy() :
			SCommand(CMD_TEXTURE_DESTROY) {}

		// texture information
		int m_Slot;
	};

	struct SCommand_Texture_Update : public SCommand_Upload
	{
		SCommand_Texture_Update() :
			SCommand_Upload(CMD_TEXTURE_UPDATE) {}

		// texture information
		int m_Slot;

		int m_X;
		int m_Y;
		size_t m_Width;
		size_t m_Height;
		mutable uint8_t *m_pData = nullptr;
	};

	struct SCommand_TextTextures_Create : public SCommand_Upload
	{
		SCommand_TextTextures_Create() :
			SCommand_Upload(CMD_TEXT_TEXTURES_CREATE) {}

		// texture information
		int m_Slot;
		int m_SlotOutline;

		size_t m_Width;
		size_t m_Height;

		mutable uint8_t *m_pTextData = nullptr;
		mutable uint8_t *m_pTextOutlineData = nullptr;
	};

	struct SCommand_TextTextures_Destroy : public SCommand
	{
		SCommand_TextTextures_Destroy() :
			SCommand(CMD_TEXT_TEXTURES_DESTROY) {}

		// texture information
		int m_Slot;
		int m_SlotOutline;
	};

	struct SCommand_TextTexture_Update : public SCommand_Upload
	{
		SCommand_TextTexture_Update() :
			SCommand_Upload(CMD_TEXT_TEXTURE_UPDATE) {}

		// texture information
		int m_Slot;

		int m_X;
		int m_Y;
		size_t m_Width;
		size_t m_Height;
		mutable uint8_t *m_pData = nullptr;
	};

	struct SCommand_WindowCreateNtf : public CCommandBuffer::SCommand
	{
		SCommand_WindowCreateNtf() :
			SCommand(CMD_WINDOW_CREATE_NTF) {}

		SDL_Window *m_pWindow = nullptr;
		uint32_t m_WindowId;
	};

	struct SCommand_WindowDestroyNtf : public CCommandBuffer::SCommand
	{
		SCommand_WindowDestroyNtf() :
			SCommand(CMD_WINDOW_DESTROY_NTF) {}

		uint32_t m_WindowId;
	};

	//
	CCommandBuffer(unsigned CmdBufferSize, unsigned DataBufferSize) :
		m_CmdBuffer(CmdBufferSize), m_DataBuffer(DataBufferSize), m_pCmdBufferHead(nullptr), m_pCmdBufferTail(nullptr), m_pUploadHead(nullptr)
	{
	}

	~CCommandBuffer()
	{
		DiscardUploads();
		CompleteReadbacks();
	}

	void *AllocData(size_t WantedSize)
	{
		return m_DataBuffer.Alloc(WantedSize);
	}

	template<typename TVertex>
	TVertex *AllocVertices(size_t Count)
	{
		static_assert(std::is_same_v<TVertex, SVertex> || std::is_same_v<TVertex, SVertexTex3DStream>);
		if(Count > MAX_VERTICES)
			return nullptr;
		// 相邻短线与三角形之间无需填充到资源数据的对齐边界。
		return static_cast<TVertex *>(m_DataBuffer.Alloc(Count * sizeof(TVertex), alignof(TVertex)));
	}

	template<class T>
	bool AddCommandUnsafe(const T &Command)
	{
		// make sure that we don't do something stupid like ->AddCommand(&Cmd);
		(void)static_cast<const SCommand *>(&Command);

		// allocate and copy the command into the buffer
		T *pCmd = (T *)m_CmdBuffer.Alloc(sizeof(*pCmd), alignof(T));
		if(!pCmd)
			return false;
		*pCmd = Command;
		pCmd->m_pNext = nullptr;

		if constexpr(std::is_base_of_v<SCommand_Upload, T>)
		{
			// 借用命令数据区的缓冲对象和网格随整块缓冲复用，无需逐条回收。
			bool OwnsUpload = true;
			if constexpr(std::is_same_v<T, SCommand_CreateBufferObject> || std::is_same_v<T, SCommand_RecreateBufferObject> ||
				     std::is_same_v<T, SCommand_UpdateBufferObject> || std::is_same_v<T, SCommand_CreateMesh3D>)
				OwnsUpload = pCmd->m_DeletePointer;
			pCmd->m_pNextUpload = OwnsUpload ? m_pUploadHead : nullptr;
			if(OwnsUpload)
				m_pUploadHead = pCmd;
		}

		if constexpr(std::is_base_of_v<SCommand_RenderTarget_Readback, T>)
		{
			pCmd->m_pNextReadback = m_pReadbackHead;
			m_pReadbackHead = pCmd;
		}

		if(m_pCmdBufferTail)
			m_pCmdBufferTail->m_pNext = pCmd;
		if(!m_pCmdBufferHead)
			m_pCmdBufferHead = pCmd;
		m_pCmdBufferTail = pCmd;

		++m_CommandCount;

		return true;
	}

	void BeginBackdropCommands()
	{
		m_pBackdropBefore = m_pCmdBufferTail;
		m_pFinalBackdropPass = nullptr;
		m_BackdropRegions = {};
		m_pBackdropLast = nullptr;
		m_RecordingBackdrop = true;
	}

	void EndBackdropCommands()
	{
		// 缓冲满后可能已经提交了前半段。跨提交边界时完整执行原命令。
		if(!m_RecordingBackdrop)
			return;
		m_RecordingBackdrop = false;
		size_t Count = 0;
		SCommand_RenderTarget_GaussianBlurPass *pFinal = nullptr;
		for(SCommand *pCmd = m_pBackdropBefore ? m_pBackdropBefore->m_pNext : Head(); pCmd; pCmd = pCmd->m_pNext)
		{
			if(pCmd->m_Cmd == CMD_RENDER_TARGET_GAUSSIAN_BLUR_PASS)
				pFinal = static_cast<SCommand_RenderTarget_GaussianBlurPass *>(pCmd);
			// 创建、销毁及顺带刷出的世界绘制有独立副作用，整段保留。
			if(pCmd->m_Cmd != CMD_RENDER_TARGET_CAPTURE_BACKBUFFER && pCmd->m_Cmd != CMD_RENDER_TARGET_BEGIN &&
				pCmd->m_Cmd != CMD_RENDER_TARGET_GAUSSIAN_BLUR_PASS && pCmd->m_Cmd != CMD_RENDER_TARGET_END)
				return;
			++Count;
		}
		if(Count)
		{
			m_pBackdropLast = m_pCmdBufferTail;
			m_pFinalBackdropPass = pFinal;
			m_BackdropCommands = Count;
		}
	}

	void UseBackdropCommands()
	{
		m_pBackdropLast = nullptr;
		m_pFinalBackdropPass = nullptr;
	}

	void UseBackdropRegion(SBackdropRegion Region)
	{
		m_pBackdropLast = nullptr;
		if(m_pFinalBackdropPass)
			m_BackdropRegions.Add(Region);
	}

	void DiscardUnusedBackdrop(bool ClipPyramid = false)
	{
		// 提交前才能收齐本帧的采样范围。中途提前提交的命令始终保留全图。
		if(m_pFinalBackdropPass && m_BackdropRegions.m_Count > 0)
		{
			m_pFinalBackdropPass->m_Regions = m_BackdropRegions;
			if(ClipPyramid)
				ClipBackdropPyramid();
		}
		m_pFinalBackdropPass = nullptr;
		if(!m_pBackdropLast)
			return;
		if(m_pBackdropBefore)
			m_pBackdropBefore->m_pNext = m_pBackdropLast->m_pNext;
		else
			m_pCmdBufferHead = m_pBackdropLast->m_pNext;
		if(m_pCmdBufferTail == m_pBackdropLast)
			m_pCmdBufferTail = m_pBackdropBefore;
		m_CommandCount -= m_BackdropCommands;
		m_pBackdropLast = nullptr;
	}

	const SCommand *Head() const { return m_pCmdBufferHead; }
	SCommand *Head() { return m_pCmdBufferHead; }

	template<typename TCommand>
	bool TryMergeRenderCommand(const TCommand &Command)
	{
		static_assert(std::is_same_v<TCommand, SCommand_Render> || std::is_same_v<TCommand, SCommand_RenderTex3D>);
		constexpr auto CommandId = std::is_same_v<TCommand, SCommand_Render> ? CMD_RENDER : CMD_RENDER_TEX3D;
		if(Command.m_Cmd != CommandId || !m_pCmdBufferTail || m_pCmdBufferTail->m_Cmd != CommandId)
			return false;
		auto *pPrevious = static_cast<TCommand *>(m_pCmdBufferTail);
		if(pPrevious->m_PrimType != Command.m_PrimType || !pPrevious->m_pVertices || !Command.m_pVertices ||
			pPrevious->m_PrimCount == 0 || Command.m_PrimCount == 0)
			return false;

		unsigned VerticesPerPrimitive;
		switch(Command.m_PrimType)
		{
		case EPrimitiveType::LINES: VerticesPerPrimitive = 2; break;
		case EPrimitiveType::TRIANGLES: VerticesPerPrimitive = 3; break;
		case EPrimitiveType::QUADS: VerticesPerPrimitive = 4; break;
		default: return false;
		}
		const unsigned MaxPrimitives = MAX_VERTICES / VerticesPerPrimitive;
		if(pPrevious->m_PrimCount > MaxPrimitives || Command.m_PrimCount > MaxPrimitives - pPrevious->m_PrimCount)
			return false;

		const auto &PreviousState = pPrevious->m_State;
		const auto &State = Command.m_State;
		if(PreviousState.m_BlendMode != State.m_BlendMode || PreviousState.m_WrapMode != State.m_WrapMode ||
			PreviousState.m_Texture != State.m_Texture || PreviousState.m_ScreenTL != State.m_ScreenTL ||
			PreviousState.m_ScreenBR != State.m_ScreenBR || PreviousState.m_ClipEnable != State.m_ClipEnable ||
			PreviousState.m_ClipX != State.m_ClipX || PreviousState.m_ClipY != State.m_ClipY ||
			PreviousState.m_ClipW != State.m_ClipW || PreviousState.m_ClipH != State.m_ClipH)
			return false;

		// 只延长当前命令缓冲中连续的尾批次，不改变图元顺序。
		const auto *pPreviousEnd = reinterpret_cast<const unsigned char *>(pPrevious->m_pVertices) +
					   static_cast<size_t>(pPrevious->m_PrimCount) * VerticesPerPrimitive * sizeof(*pPrevious->m_pVertices);
		if(pPreviousEnd != reinterpret_cast<const unsigned char *>(Command.m_pVertices))
			return false;
		pPrevious->m_PrimCount += Command.m_PrimCount;
		return true;
	}

	// 仅在该缓冲已经完成执行或尚未提交时回收；链表只包含上传命令，不遍历绘制命令。
	template<typename TRelease = CGraphicsUploadDeleter>
	void DiscardUploads(TRelease &&Release = TRelease{}) noexcept
	{
		static_assert(std::is_nothrow_invocable_v<TRelease &, void *>);
		auto ReleaseData = [&](auto *&pData) noexcept {
			if(pData != nullptr)
				Release(std::exchange(pData, nullptr));
		};
		while(m_pUploadHead != nullptr)
		{
			const SCommand_Upload *pCommand = m_pUploadHead;
			m_pUploadHead = m_pUploadHead->m_pNextUpload;
			switch(pCommand->m_Cmd)
			{
			case CMD_TEXTURE_CREATE:
			{
				const auto *pUpload = static_cast<const SCommand_Texture_Create *>(pCommand);
				ReleaseData(pUpload->m_pData);
				ReleaseGraphicsUpload(pUpload->m_Release);
				break;
			}
			case CMD_TEXTURE_UPDATE:
			{
				const auto *pUpload = static_cast<const SCommand_Texture_Update *>(pCommand);
				ReleaseData(pUpload->m_pData);
				break;
			}
			case CMD_TEXT_TEXTURES_CREATE:
			{
				const auto *pUpload = static_cast<const SCommand_TextTextures_Create *>(pCommand);
				ReleaseData(pUpload->m_pTextData);
				ReleaseData(pUpload->m_pTextOutlineData);
				break;
			}
			case CMD_TEXT_TEXTURE_UPDATE:
			{
				const auto *pUpload = static_cast<const SCommand_TextTexture_Update *>(pCommand);
				ReleaseData(pUpload->m_pData);
				break;
			}
			case CMD_CREATE_BUFFER_OBJECT:
			{
				const auto *pUpload = static_cast<const SCommand_CreateBufferObject *>(pCommand);
				if(pUpload->m_DeletePointer)
					ReleaseData(pUpload->m_pUploadData);
				break;
			}
			case CMD_RECREATE_BUFFER_OBJECT:
			{
				const auto *pUpload = static_cast<const SCommand_RecreateBufferObject *>(pCommand);
				if(pUpload->m_DeletePointer)
					ReleaseData(pUpload->m_pUploadData);
				break;
			}
			case CMD_UPDATE_BUFFER_OBJECT:
			{
				const auto *pUpload = static_cast<const SCommand_UpdateBufferObject *>(pCommand);
				if(pUpload->m_DeletePointer)
					ReleaseData(pUpload->m_pUploadData);
				break;
			}
			case CMD_CREATE_MESH_3D:
			{
				const auto *pUpload = static_cast<const SCommand_CreateMesh3D *>(pCommand);
				if(pUpload->m_DeletePointer)
					ReleaseData(pUpload->m_pVertices);
				break;
			}
			default: break;
			}
		}
	}

	// 命令区尚未提交或 CPU 消费者均已结束时调用；异步后端须先取走完成信号。
	void CompleteReadbacks() noexcept
	{
		while(m_pReadbackHead != nullptr)
		{
			auto *pCommand = m_pReadbackHead;
			m_pReadbackHead = pCommand->m_pNextReadback;
			CGraphicsReadbackCompletion Completion(pCommand->m_pImage, std::exchange(pCommand->m_pCompletion, nullptr));
		}
	}

	void Reset()
	{
		DiscardUploads();
		CompleteReadbacks();
		m_pCmdBufferHead = m_pCmdBufferTail = nullptr;
		m_RecordingBackdrop = false;
		m_pBackdropBefore = m_pBackdropLast = nullptr;
		m_pFinalBackdropPass = nullptr;
		m_CmdBuffer.Reset();
		m_DataBuffer.Reset();

		m_CommandCount = 0;
		m_RenderCallCount = 0;
		m_RequestedIndicesNum = INITIAL_QUAD_INDICES;
	}

	void AddRenderCalls(size_t RenderCallCountToAdd)
	{
		m_RenderCallCount += RenderCallCountToAdd;
	}

private:
	void ClipBackdropPyramid()
	{
		// 只处理一次捕获和紧随其后的完整 Dual Kawase 链；半分辨率捕获先经过一次
		// Karis 降采样再进入常规金字塔，因此允许链首多一个 pass。先验证所有连接，
		// 避免对其他模式、交错绘制或中途失败的链裁剪输入。
		constexpr int MaxLevels = IGraphics::DUAL_KAWASE_PYRAMID_MAX_LEVELS;
		constexpr int MaxPasses = 2 * MaxLevels + 1;
		if(m_BackdropCommands < 1 + 3 * 2 || (m_BackdropCommands - 1) % 3 != 0 ||
			!IGraphics::UsesDualKawasePyramid(m_pFinalBackdropPass->m_Mode))
			return;
		const int NumPasses = static_cast<int>((m_BackdropCommands - 1) / 3);
		const bool HasKarisDownsample = NumPasses % 2 != 0;
		const int RegularPasses = NumPasses - (HasKarisDownsample ? 1 : 0);
		const int Levels = RegularPasses / 2;
		if(RegularPasses < 2 * IGraphics::DUAL_KAWASE_PYRAMID_MIN_LEVELS || RegularPasses > 2 * MaxLevels ||
			NumPasses > MaxPasses || RegularPasses != Levels * 2)
			return;
		SCommand *pCmd = m_pBackdropBefore ? m_pBackdropBefore->m_pNext : Head();
		if(!pCmd || pCmd->m_Cmd != CMD_RENDER_TARGET_CAPTURE_BACKBUFFER)
			return;
		auto *pCapture = static_cast<SCommand_RenderTarget_CaptureBackbuffer *>(pCmd);
		int Source = pCapture->m_TargetId;
		std::array<SCommand_RenderTarget_GaussianBlurPass *, MaxPasses> apPasses{};
		for(int i = 0; i < NumPasses; ++i)
		{
			pCmd = pCmd->m_pNext;
			if(!pCmd || pCmd->m_Cmd != CMD_RENDER_TARGET_BEGIN)
				return;
			const int Destination = static_cast<SCommand_RenderTarget_Begin *>(pCmd)->m_TargetId;
			pCmd = pCmd->m_pNext;
			if(!pCmd || pCmd->m_Cmd != CMD_RENDER_TARGET_GAUSSIAN_BLUR_PASS)
				return;
			auto *pPass = static_cast<SCommand_RenderTarget_GaussianBlurPass *>(pCmd);
			const int ChainIndex = i - (HasKarisDownsample ? 1 : 0);
			const bool LeadingDownsample = HasKarisDownsample && i == 0;
			const bool FinalNoise = ChainIndex == RegularPasses - 1 && pPass->m_Mode == IGraphics::EBlurMode::NOISE;
			const bool ExpectedUpsample = ChainIndex >= Levels;
			const int ExpectedPass = LeadingDownsample ? 0 : (ChainIndex < Levels ? (ChainIndex == 0 ? 0 : 4) : (FinalNoise ? 2 : 1));
			if(Source < 0 || Destination < 0 || Source == Destination || pPass->m_SourceTargetId != Source ||
				pPass->m_Mode != m_pFinalBackdropPass->m_Mode || pPass->m_Upsample != (LeadingDownsample ? false : ExpectedUpsample) ||
				pPass->m_Pass != ExpectedPass ||
				pPass->m_SourceSize.x <= 0 || pPass->m_SourceSize.y <= 0 ||
				pPass->m_DestinationSize.x <= 0 || pPass->m_DestinationSize.y <= 0 ||
				(LeadingDownsample && (pPass->m_DestinationSize.x >= pPass->m_SourceSize.x || pPass->m_DestinationSize.y >= pPass->m_SourceSize.y)) ||
				(i > 0 && apPasses[i - 1]->m_DestinationSize != pPass->m_SourceSize))
				return;
			apPasses[i] = pPass;
			Source = Destination;
			pCmd = pCmd->m_pNext;
			if(!pCmd || pCmd->m_Cmd != CMD_RENDER_TARGET_END)
				return;
		}
		for(int i = NumPasses - 1; i >= 0; --i)
		{
			const auto *pPass = apPasses[i];
			auto &Input = i == 0 ? pCapture->m_Regions : apPasses[i - 1]->m_Regions;
			Input = pPass->m_Regions.DualKawaseSource(pPass->m_SourceSize, pPass->m_DestinationSize, pPass->m_Upsample);
			if(Input.m_Count == 0)
				return;
		}
	}

	SCommand *m_pCmdBufferHead;
	SCommand *m_pCmdBufferTail;
	SCommand *m_pBackdropBefore = nullptr;
	SCommand *m_pBackdropLast = nullptr;
	SCommand_RenderTarget_GaussianBlurPass *m_pFinalBackdropPass = nullptr;
	SBackdropRegions m_BackdropRegions;
	size_t m_BackdropCommands = 0;
	bool m_RecordingBackdrop = false;
	SCommand_Upload *m_pUploadHead;
	SCommand_RenderTarget_Readback *m_pReadbackHead = nullptr;
};

enum EGraphicsBackendErrorCodes
{
	GRAPHICS_BACKEND_ERROR_CODE_NONE = 0,
	GRAPHICS_BACKEND_ERROR_CODE_GL_CONTEXT_FAILED,
	GRAPHICS_BACKEND_ERROR_CODE_GL_VERSION_FAILED,
	GRAPHICS_BACKEND_ERROR_CODE_GLEW_INIT_FAILED,
	GRAPHICS_BACKEND_ERROR_CODE_SDL_INIT_FAILED,
	GRAPHICS_BACKEND_ERROR_CODE_SDL_SCREEN_REQUEST_FAILED,
	GRAPHICS_BACKEND_ERROR_CODE_SDL_SCREEN_INFO_REQUEST_FAILED,
	GRAPHICS_BACKEND_ERROR_CODE_SDL_SCREEN_RESOLUTION_REQUEST_FAILED,
	GRAPHICS_BACKEND_ERROR_CODE_SDL_WINDOW_CREATE_FAILED,
	GRAPHICS_BACKEND_ERROR_CODE_METAL_INIT_FAILED,
	GRAPHICS_BACKEND_ERROR_CODE_THREAD_CREATE_FAILED,
	GRAPHICS_BACKEND_ERROR_CODE_RESOURCE_INIT_FAILED,
};

constexpr bool IsGraphicsBackendOpenGLRetryableError(int ErrorCode)
{
	return ErrorCode == GRAPHICS_BACKEND_ERROR_CODE_GL_CONTEXT_FAILED || ErrorCode == GRAPHICS_BACKEND_ERROR_CODE_GL_VERSION_FAILED;
}

constexpr bool IsGraphicsBackendMetalInitError(int ErrorCode)
{
	return ErrorCode == GRAPHICS_BACKEND_ERROR_CODE_METAL_INIT_FAILED;
}

// interface for the graphics backend
// all these functions are called on the main thread
class IGraphicsBackend
{
public:
	enum
	{
		INITFLAG_FULLSCREEN = 1 << 0,
		INITFLAG_VSYNC = 1 << 1,
		INITFLAG_RESIZABLE = 1 << 2,
		INITFLAG_BORDERLESS = 1 << 3,
		INITFLAG_DESKTOP_FULLSCREEN = 1 << 4,
	};

	virtual ~IGraphicsBackend() = default;

	virtual int Init(const char *pName, int *pScreen, int *pWidth, int *pHeight, int *pRefreshRate, int *pFsaaSamples, int Flags, int *pDesktopWidth, int *pDesktopHeight, int *pCurrentWidth, int *pCurrentHeight, class IStorage *pStorage) = 0;
	virtual int Shutdown() = 0;

	virtual uint64_t TextureMemoryUsage() const = 0;
	virtual uint64_t BufferMemoryUsage() const = 0;
	virtual uint64_t StreamedMemoryUsage() const = 0;
	virtual uint64_t StagingMemoryUsage() const = 0;
	virtual bool GetDeviceMemoryBudget(IGraphics::SDeviceMemoryBudget &Budget) const
	{
		Budget = {};
		return false;
	}

	virtual const TTwGraphicsGpuList &GetGpus() const = 0;

	virtual void GetVideoModes(CVideoMode *pModes, int MaxModes, int *pNumModes, float HiDPIScale, int MaxWindowWidth, int MaxWindowHeight, int Index) = 0;
	virtual bool GetCurrentVideoMode(CVideoMode &CurMode, float HiDPIScale, int MaxWindowWidth, int MaxWindowHeight, int Index) = 0;

	virtual int GetNumScreens() const = 0;
	virtual const char *GetScreenName(int Index) const = 0;

	virtual void Minimize() = 0;
	virtual void HideWindow() = 0;
	virtual void ShowWindow() = 0;
	virtual void SetWindowParams(int FullscreenMode, bool IsBorderless) = 0;
	virtual bool SetWindowScreen(int Index, bool MoveToCenter, ivec2 *pDesktopSize) = 0;
	virtual bool UpdateDisplayMode(int Index, ivec2 *pDesktopSize) = 0;
	virtual int GetWindowScreen() = 0;
	virtual uint32_t GetWindowId() const = 0;
	virtual int WindowActive() = 0;
	virtual int WindowOpen() = 0;
	virtual void SetWindowGrab(bool Grab) = 0;
	// returns true, if the video mode changed
	virtual bool ResizeWindow(int w, int h, int RefreshRate) = 0;
	virtual void GetViewportSize(int &w, int &h) = 0;
	// Insets of the drawable area which are covered by the cutout of the display,
	// in pixels. Only determined on iOS, zero on all other platforms.
	virtual void GetDisplayCutoutInsets(int &Left, int &Right) = 0;
	virtual void NotifyWindow() = 0;
	virtual bool IsScreenKeyboardShown() = 0;

	virtual void WindowDestroyNtf(uint32_t WindowId) = 0;
	virtual void WindowCreateNtf(uint32_t WindowId) = 0;

	virtual void RunBuffer(CCommandBuffer *pBuffer) = 0;
	virtual bool SupportsSplitFrame() const { return false; }
	virtual bool TryQueueFrameEnd(CCommandBuffer *pWorld, CCommandBuffer *pEnd) { return false; }
	virtual void RunBufferSingleThreadedUnsafe(CCommandBuffer *pBuffer) = 0;
	virtual bool IsIdle() const = 0;
	virtual void WaitForIdle() = 0;

	virtual bool GetDriverVersion(EGraphicsDriverAgeType DriverAgeType, int &Major, int &Minor, int &Patch, const char *&pName, EBackendType BackendType) = 0;
	virtual bool GetDetectedContextVersion(int &Major, int &Minor, int &Patch, const char *&pName)
	{
		Major = 0;
		Minor = 0;
		Patch = 0;
		pName = "";
		return false;
	}
	// checks if the current values of the config are a graphics modern API
	virtual bool IsConfigModernAPI() { return false; }
	virtual bool HasMediaIslandSdf() { return false; }
	virtual bool HasRoundedRectSdf() { return false; }
	virtual bool HasRoundedRectSdfTexture() { return false; }
	virtual bool HasProceduralRing() { return false; }
	virtual bool HasProceduralEntityBatch() { return false; }
	virtual bool HasRender3D() { return false; }
	virtual bool HasRenderTargetDepth() { return false; }
	virtual bool UseTrianglesAsQuad() { return false; }
	virtual bool HasTileBuffering() { return false; }
	virtual bool HasQuadBuffering() { return false; }
	virtual bool HasTextBuffering() { return false; }
	virtual bool HasQuadContainerBuffering() { return false; }
	virtual bool HasRenderTargets() { return false; }
	virtual bool HasRenderTargetGaussianBlur() { return false; }
	virtual bool HasBackbufferCapture() { return false; }
	virtual bool HasRenderTargetMSAA() { return false; }
	virtual int RenderTargetMaxSamples() { return 1; }
	// 读回命令是否保证点亮完成信号（GL 是；Vulkan/Metal 的命令表没有完成回调，
	// 只能靠整体空闲定序）。决定视频离屏读回能否用阻塞结算做帧间重叠。
	virtual bool ReadbackCompletionSignal() const { return false; }
	virtual bool RenderTargetExternalPassRequiresSingleSample() { return false; }
	virtual const char *RenderTargetSupportReason() { return HasRenderTargets() ? "supported" : "unsupported_by_backend"; }
	virtual bool Uses2DTextureArrays() { return false; }
	virtual bool HasTextureArraysSupport() const { return false; }
	virtual const char *GetErrorString() { return nullptr; }

	virtual const char *GetVendorString() = 0;
	virtual const char *GetVersionString() = 0;
	virtual const char *GetRendererString() = 0;
	virtual const char *GetFatalError() const = 0;
	// 非破坏性查询：后端是否已记录致命错误。提交（ProcessError）致命错误会断言退出，
	// 因此必须在提交之前轮询此接口才有机会做恢复。
	// @see CGraphicsBackend_Threaded::HasFatalError
	virtual bool HasFatalError() const { return false; }
	// 检查并清除致命错误标记：返回 true 表示刚刚消费掉一个致命错误。
	// @see CGraphicsBackend_Threaded::TakeFatalError
	virtual bool TakeFatalError() { return false; }
	virtual void SetBackendOverride(EBackendType BackendType) { (void)BackendType; }
	virtual EBackendType GetBackendType() const = 0;

	// be aware that this function should only be called from the graphics thread, and even then you should really know what you are doing
	virtual TGLBackendReadPresentedImageData &GetReadPresentedImageDataFuncUnsafe() = 0;

	virtual bool GetWarning(std::vector<std::string> &WarningStrings) = 0;

	/**
	 * @see IGraphics::ShowMessageBox
	 */
	virtual std::optional<int> ShowMessageBox(const IGraphics::CMessageBox &MessageBox) = 0;
};

class CGraphics_Threaded : public IEngineGraphics, public IOptionalBackdrop
{
	enum class EDrawing
	{
		NONE,
		QUADS,
		LINES,
		TRIANGLES,
	};

	CCommandBuffer::SState m_State;
	void IncludeHudBounds(vec2 Min, vec2 Max) override;
	void IncludeHudBounds(const CCommandBuffer::SState &State, vec2 Min, vec2 Max);
	SGraphicsHudCapture::SBounds MeasureHudVertices(const GL_SVertex *pVertices, size_t Count, float Rotation, vec2 Center);
	void IncludeHudVertices(const CCommandBuffer::SState &State, const GL_SVertex *pVertices, size_t Count, float Rotation = 0.0f, vec2 Center = vec2(0, 0));
	void ApplyHudProjection(CCommandBuffer::SState &State) const;
	CCommandBuffer::SState m_RenderTargetSavedState;
	// 必须先置空：Init() 的重复初始化分支会用 nullptr 判断，未初始化垃圾指针会直接虚调用崩溃。
	IGraphicsBackend *m_pBackend = nullptr;
	bool m_GLTileBufferingEnabled;
	bool m_GLQuadBufferingEnabled;
	bool m_GLTextBufferingEnabled;
	bool m_GLQuadContainerBufferingEnabled;
	bool m_GLUses2DTextureArrays;
	bool m_GLHasTextureArraysSupport;
	bool m_GLUseTrianglesAsQuad;
	bool m_GLRenderTargetsSupported;
	bool m_GLRenderTargetGaussianBlurSupported;
	bool m_GLBackbufferCaptureSupported;
	bool m_GLRenderTargetMSAASupported;
	// 离屏渲染目标的设备最大采样数（GL_MAX_SAMPLES / 交换链采样数），与窗口 FSAA 配置无关。
	int m_RenderTargetMaxSamples = 1;
	bool m_GLRenderTargetExternalPassRequiresSingleSample;
	uint32_t m_MultiSamplingCount;
	int m_PendingMultiSamplingCount;
	bool m_RenderTargetActive;

	CCommandBuffer *m_apCommandBuffers[2];
	// 分段时普通缓冲保留世界命令，独立缓冲在同一帧内接续名牌和 HUD。
	std::unique_ptr<CCommandBuffer> m_pFrameEndBuffer;
	CCommandBuffer *m_pCommandBuffer;
	unsigned m_CurrentCommandBuffer;

	//
	class IStorage *m_pStorage;
	class IEngine *m_pEngine;

	int m_CurIndex;

	CCommandBuffer::SVertex m_aVertices[CCommandBuffer::MAX_VERTICES];
	CCommandBuffer::SVertexTex3DStream m_aVerticesTex3D[CCommandBuffer::MAX_VERTICES];
	int m_NumVertices;

	CCommandBuffer::SColor m_aColor[4];
	CCommandBuffer::STexCoord m_aTexture[4];

	bool m_RenderEnable;
	ivec2 m_DesktopSize = ivec2(0, 0);
	// SDL 首次枚举全屏模式会同步初始化显示后端，实测可达 300ms 以上。
	// 设置页只读这份缓存，预热入口固定在启动阶段调用。
	static constexpr int QM_MAX_CACHED_VIDEO_MODES = 256;
	CVideoMode m_aCachedVideoModes[QM_MAX_CACHED_VIDEO_MODES] = {};
	int m_NumCachedVideoModes = 0;
	int m_CachedVideoModeScreen = -1;
	bool m_CachedVideoModeAll = false;
	int m_CachedVideoModeFullscreen = -1;
	int m_CachedVideoModeDesktopWidth = -1;
	int m_CachedVideoModeDesktopHeight = -1;
	float m_CachedVideoModeHiDpiScale = -1.0f;
	void InvalidateVideoModeCache();

	float m_Rotation;
	CQmQuadRotationCache m_QuadRotationCache;
	// QmClient：圆角每段方向按档位预计算并复用，避免每个圆角逐段重算 cos/sin。
	CQmRoundedRectDirections m_RoundedRectDirections;
	// 仅复用四角齐全、无投影和渐变的面板几何，不保留纹理句柄或命令缓冲地址。
	struct SMaskKey
	{
		vec2 m_Position, m_Size, m_TexTL, m_TexBR;
		float m_Inset, m_CornerAmount;
		int m_CornerCurve;
		uint8_t m_Alpha;

		bool operator==(const SMaskKey &) const = default;
	};
	struct SMaskEntry
	{
		// 四个角各占一半采样段数的四边形，另有中心和四条边。
		static constexpr size_t NUM_VERTICES = (CQmRoundedRectDirections::MAX_SEGMENTS * 2 + 5) * 4;
		using TVertices = std::array<CCommandBuffer::SVertex, NUM_VERTICES>;
		SMaskKey m_Key{};
		std::unique_ptr<TVertices> m_pVertices;
	};
	std::array<SMaskEntry, 16> m_aRenderTargetMasks;
	size_t m_NextRenderTargetMask = 0;
	EDrawing m_Drawing;
	bool m_DoScreenshot;
	// 等待窗口获得输入焦点的帧数。超时后放弃并报错，避免请求永远挂着。
	int m_ScreenshotWaitFrames = 0;
	char m_aScreenshotName[IO_MAX_PATH_LENGTH];
	std::shared_ptr<screenshot_save::CCompletionQueue> m_pScreenshotCompletions;
	FScreenshotCallback m_pfnScreenshotCallback;
	FScreenshotProcessor m_pfnScreenshotProcessor;
	// 合影超采样静帧的离屏帧状态：目标失效表示当前没有离屏帧在渲染。
	CRenderTargetHandle m_OffscreenFrameTarget;
	int m_OffscreenFrameWidth = 0;
	int m_OffscreenFrameHeight = 0;

	// 视频导出离屏帧状态：目标跨帧复用（整段录制只建一次），尺寸或采样数变化时重建。
	// 与静帧离屏不同，视频每帧都要回绘窗口保持预览，并从 resolve 后的单采样纹理读回。
	// m_VideoFrameActive 标记「本帧已 Begin 未 End」，与句柄有效性分家：句柄有效只代表可复用。
	// 读回在途环形缓冲：有完成信号的后端（GL）稳态两笔在途，EndVideoFrame 结算「上上帧」，
	// 主线程领先渲染线程一帧，本帧命令录制与渲染执行重叠；无信号后端（Vulkan/Metal）
	// 稳态一笔，逐帧整体等待后结算。录制收尾由 FlushVideoFrameReadbacks 排空全部在途。
	CRenderTargetHandle m_VideoFrameTarget;
	bool m_VideoFrameActive = false;
	CVideoFrameReadbacks m_VideoFrameReadbacks;
	bool m_ReadbackCompletionSignal = false;
	int m_VideoFrameWidth = 0;
	int m_VideoFrameHeight = 0;
	int m_VideoFrameSampleCount = 1;

	// 截图命名与目录解析（screenshots/ + 时间戳 + media_paths），
	// 供 TakeScreenshot 与「从内存图像落盘」共用，保证两条路径落盘规则一致。
	bool PrepareScreenshotPath(const char *pFilename, char (&aScreenshotName)[IO_MAX_PATH_LENGTH]);
	// 保存完成后在主线程的 Swap 中回调。
	bool QueueScreenshotSave(CImageInfo &&Image, const char *pScreenshotName, FScreenshotProcessor pfnProcessor, FScreenshotCallback pfnCallback = nullptr);
#if defined(CONF_PLATFORM_MACOS)
	bool m_MacosGraphicsDiagnosticsEnabled = false;
	uint32_t m_MacosGraphicsDiagnosticFrameCount = 0;
	double m_MacosGraphicsDiagnosticSubmitMsSum = 0.0;
	double m_MacosFrameSerializationWaitMsSum = 0.0;
	uint64_t m_MacosFrameSerializationWaitCount = 0;
	uint64_t m_RingCommandCount = 0;
	uint64_t m_RingFlushCount = 0;
	uint64_t m_RoundedRectSdfCommandCount = 0;
	uint64_t m_RoundedRectSdfFlushCount = 0;
	uint64_t m_BufferedTextCommandCount = 0;
	uint64_t m_BufferedTextNoContainerCount = 0;
	uint64_t m_BufferedTextZeroQuadCount = 0;
#endif

	CTextureHandle m_NullTexture;
	// 全透明占位纹理：sprite 超出自定义图集范围时按「未提供 = 不可见」处理用。
	CTextureHandle m_BlankTexture;

	CTextureSlotPool<> m_TextureSlots;
	int m_TextureMemoryUsage;

	CRenderTargetPool m_RenderTargets;

	CRenderTargetReadbackQueue m_RenderTargetReadbacks;

	std::atomic<bool> m_WarnPngliteIncompatibleImages = false;

	std::mutex m_WarningsMutex;
	std::vector<SWarning> m_vWarnings;

	// is a non full windowed (in a sense that the viewport won't include the whole window),
	// forced viewport, so that it justifies our UI ratio needs
	bool m_IsForcedViewport = false;

	CBufferContainerPool<> m_BufferContainers;

	CBufferObjectPool<> m_BufferObjects;
	CBufferObjectPool<> m_Meshes3D;
	bool m_In3DPass = false;

	struct SQuadContainer
	{
		SQuadContainer(bool AutomaticUpload = true)
		{
			m_vQuads.clear();
			m_QuadBufferObjectIndex = m_QuadBufferContainerIndex = -1;
			m_FreeIndex = -1;

			m_AutomaticUpload = AutomaticUpload;
		}

		struct SQuad
		{
			CCommandBuffer::SVertex m_aVertices[4];
		};

		std::vector<SQuad> m_vQuads;

		int m_QuadBufferObjectIndex;
		int m_QuadBufferContainerIndex;

		int m_FreeIndex;

		bool m_AutomaticUpload;
	};
	std::vector<SQuadContainer> m_vQuadContainers;
	int m_FirstFreeQuadContainer;

	std::vector<WINDOW_RESIZE_FUNC> m_vResizeListeners;
	std::vector<WINDOW_PROPS_CHANGED_FUNC> m_vPropChangeListeners;
	std::vector<GRAPHICS_RESOURCES_RESET_FUNC> m_vGraphicsResourcesResetListeners;
	// 「GPU 资源已经被丢弃」的版本号：设备重建、以及引擎自身重建内部资源时都会自增。
	uint32_t m_GraphicsResourcesResetVersion = 0;

	void *AllocCommandBufferData(size_t AllocSize);
	int CreateBufferContainerInternal(int BufferObjectIndex, int Stride, std::span<const SBufferContainerInfo::SAttribute> Attributes);
	bool ExpandQuadsToTriangles() const { return g_Config.m_GfxQuadAsTriangle && !m_GLUseTrianglesAsQuad; }
	void ScaleAndRotateQuad(GL_SVertex *pVertices, int Count, vec2 Scale);

	template<typename TCommand>
	void ReserveRenderVertices(TCommand &Command, EDrawing Drawing, unsigned NumVerts);
	template<typename TCommand, typename TVertex>
	void FlushVerticesImpl(bool KeepVertices, const TVertex *pVertices);
	void AddVertices(int Count);
	void AddVertices(int Count, CCommandBuffer::SVertex *pVertices);
	void AddVertices(int Count, CCommandBuffer::SVertexTex3DStream *pVertices);

	static vec2 RotatePoint(vec2 Point, vec2 Center, vec2 Direction)
	{
		const vec2 Offset = Point - Center;
		return vec2(Offset.x * Direction.x - Offset.y * Direction.y + Center.x,
			Offset.x * Direction.y + Offset.y * Direction.x + Center.y);
	}

	template<typename TName>
	void Rotate(const CCommandBuffer::SPoint &Center, TName *pPoints, size_t NumPoints)
	{
		const vec2 Direction = m_QuadRotationCache.Get(m_Rotation);
		for(size_t i = 0; i < NumPoints; i++)
			pPoints[i].m_Pos = RotatePoint(pPoints[i].m_Pos, Center, Direction);
	}

	template<typename TName, typename TFailFunc = bool (*)()>
	void AddCmd(TName &Cmd, TFailFunc FailFunc = [] { return true; })
	{
		if(m_pCommandBuffer->AddCommandUnsafe(Cmd))
			return;

		// kick command buffer and try again
		KickCommandBuffer();

		dbg_assert(FailFunc(), "graphics: failed to run fail handler for command '%s'", typeid(TName).name());
		dbg_assert(m_pCommandBuffer->AddCommandUnsafe(Cmd), "graphics: failed to add command '%s' to command buffer", typeid(TName).name());
	}

	void KickCommandBuffer(bool FrameEnd = false);
	void FlushPendingBufferObjectDeletes();
	void FlushPendingMesh3DDeletes();

	void AddBackEndWarningIfExists();

	void AdjustViewport(bool SendViewportChangeToBackend);

	ivec2 m_ReadPixelPosition = ivec2(0, 0);
	ColorRGBA *m_pReadPixelColor = nullptr;
	void ReadPixelDirect(bool *pSwapped);
	void ScreenshotDirect(bool *pSwapped);
	bool TakeScreenshotFromImage(CImageInfo &&Image, const char *pFilename, FScreenshotCallback pfnCallback, FScreenshotProcessor pfnProcessor = nullptr) override;
	bool BeginOffscreenFrame(int Width, int Height) override;
	bool BeginOffscreenTileFrame(int TileWidth, int TileHeight, int LogicalWidth, int LogicalHeight, int TileOriginX, int TileOriginY) override;
	bool EndOffscreenFrame(CImageInfo &Image) override;
	bool BeginVideoFrame(int Width, int Height, int SampleCount) override;
	bool EndVideoFrame(CImageInfo &Image) override;
	int FlushVideoFrameReadbacks(CImageInfo *pOutImages, int MaxImages) override;
	void StopVideoFrame() override;
	bool FlushPendingRenderTargetReadback();

	int IssueInit();
	int InitWindow();
	bool CreateNullTexture();
	void NotifyGraphicsResourcesReset();

public:
	CGraphics_Threaded();

	void ClipEnable(int x, int y, int w, int h) override;
	void ClipDisable() override;

	void BlendNone() override;
	void BlendNormal() override;
	void BlendAdditive() override;

	void WrapNormal() override;
	void WrapClamp() override;

	uint64_t TextureMemoryUsage() const override;
	uint64_t BufferMemoryUsage() const override;
	uint64_t StreamedMemoryUsage() const override;
	uint64_t StagingMemoryUsage() const override;
	bool GetDeviceMemoryBudget(IGraphics::SDeviceMemoryBudget &Budget) const override { return m_pBackend->GetDeviceMemoryBudget(Budget); }

	const TTwGraphicsGpuList &GetGpus() const override;

	void MapScreen(float TopLeftX, float TopLeftY, float BottomRightX, float BottomRightY) override;
	void GetScreen(float *pTopLeftX, float *pTopLeftY, float *pBottomRightX, float *pBottomRightY) const override;

	void LinesBegin() override;
	void LinesEnd() override;
	void LinesDraw(const CLineItem *pArray, size_t Num) override;

	void LinesBatchBegin(CLineItemBatch *pBatch) override;
	void LinesBatchEnd(CLineItemBatch *pBatch) override;
	void LinesBatchDraw(CLineItemBatch *pBatch, const CLineItem *pArray, size_t Num) override;

	bool BumpTextureHandleEpochAndResetSlots();
	bool IsTextureHandleAllocated(IGraphics::CTextureHandle TextureId) const override;
	uint64_t TextureInvalidationRevision() const override { return m_TextureSlots.InvalidationRevision(); }
	void FreeTextureIndex(CTextureHandle *pIndex);
	// 检查范围与当前领取状态；整数编号复用后不区分旧别名。
	bool IsQuadContainerIndexValid(int ContainerIndex) const;
	void UnloadTexture(IGraphics::CTextureHandle *pIndex) override;
	void LoadTextureAddWarning(size_t Width, size_t Height, int Flags, const char *pTexName);
	IGraphics::CTextureHandle LoadTextureRaw(const CImageInfo &Image, int Flags, const char *pTexName = nullptr) override;
	CTextureHandle FinishExternalTexture(CImageInfo &Image, int Flags, const char *pName, int PngliteIncompatible) override;
	IGraphics::CTextureHandle LoadTextureRawMove(CImageInfo &Image, int Flags, const char *pTexName = nullptr) override;
	bool TryLoadTextureRawMoveOwned(CImageInfo &Image, int Flags, const char *pTexName, SGraphicsUploadRelease &Release, IGraphics::CTextureHandle &Texture) override;

	bool IsRenderTargetSupported() const override;
	bool IsRenderTargetGaussianBlurSupported() const override;
	bool IsBackbufferCaptureSupported() const override;
	bool IsMultisampleRenderTargetSupported() const override;
	int MaxMultisampleRenderTargetSamples() const override { return m_RenderTargetMaxSamples; }
	int MultiSamplingCount() const override { return (int)m_MultiSamplingCount; }
	const char *RenderTargetSupportReason() const override;
	CRenderTargetHandle CreateRenderTarget(int Width, int Height) override;
	CRenderTargetHandle CreateRenderTarget(int Width, int Height, int SampleCount) override;
	CRenderTargetHandle CreateRenderTargetWithDepth(int Width, int Height, int SampleCount = 1) override;
	CRenderTargetHandle CreateRenderTargetInternal(int Width, int Height, int SampleCount, bool WithDepth);
	void DestroyRenderTarget(CRenderTargetHandle *pTarget) override;
	bool BeginRenderTarget(CRenderTargetHandle Target, ColorRGBA ClearColor) override;
	void TracyGpuMarker(const char *pName, bool Begin) override;
	void EndRenderTarget() override;
	void DrawRenderTarget(CRenderTargetHandle Target, const SRenderTargetDrawParams &Params) override;
	void BeginBackdropCommands() override { m_pCommandBuffer->BeginBackdropCommands(); }
	void EndBackdropCommands() override { m_pCommandBuffer->EndBackdropCommands(); }
	void UseBackdropCommands() override { m_pCommandBuffer->UseBackdropCommands(); }
	void UseBackdropRegion(SBackdropRegion Region) override { m_pCommandBuffer->UseBackdropRegion(Region); }
	bool CaptureBackbufferToRenderTarget(CRenderTargetHandle Target) override;
	bool GaussianBlurRenderTarget(CRenderTargetHandle Source, const std::array<CRenderTargetHandle, DUAL_KAWASE_PYRAMID_MAX_LEVELS> &aTemporary, CRenderTargetHandle Destination, const SGaussianBlurParams &Params) override;
	bool KarisDownsampleRenderTarget(CRenderTargetHandle Source, CRenderTargetHandle Destination) override;
	bool DualBlurRenderTarget(CRenderTargetHandle Source, CRenderTargetHandle Downsample, CRenderTargetHandle DownsampleTemporary, CRenderTargetHandle DownsampleBlurred, CRenderTargetHandle Destination, const SGaussianBlurParams &Params) override;
	CRenderTargetReadbackHandle BeginRenderTargetReadback(CRenderTargetHandle Target) override;
	ERenderTargetReadbackState PollRenderTargetReadback(CRenderTargetReadbackHandle Handle) override;
	bool FlushRenderTargetReadback() override { return FlushPendingRenderTargetReadback(); }
	bool ResolveRenderTargetReadback(CRenderTargetReadbackHandle *pHandle, CImageInfo &Image) override;
	void CancelRenderTargetReadback(CRenderTargetReadbackHandle *pHandle) override;
	bool ReadRenderTarget(CRenderTargetHandle Target, CImageInfo &Image) override;

	bool LoadTextTextures(size_t Width, size_t Height, CTextureHandle &TextTexture, CTextureHandle &TextOutlineTexture, uint8_t *pTextData, uint8_t *pTextOutlineData) override;
	bool UnloadTextTextures(CTextureHandle &TextTexture, CTextureHandle &TextOutlineTexture) override;
	bool UpdateTextTexture(CTextureHandle TextureId, int x, int y, size_t Width, size_t Height, uint8_t *pData, bool IsMovedPointer) override;
	bool UpdateTexture(CTextureHandle TextureId, int x, int y, size_t Width, size_t Height, uint8_t *pData, bool IsMovedPointer) override;

	CTextureHandle LoadSpriteTexture(const CImageInfo &FromImageInfo, const std::optional<CImageInfo> &FallbackImageInfo, const struct CDataSprite *pSprite) override;

	bool IsImageSubFullyTransparent(const CImageInfo &FromImageInfo, int x, int y, int w, int h) override;
	bool IsSpriteTextureFullyTransparent(const CImageInfo &FromImageInfo, const struct CDataSprite *pSprite) override;

	// simple uncompressed RGBA loaders
	IGraphics::CTextureHandle LoadTexture(const char *pFilename, int StorageType, int Flags = 0) override;
	bool LoadPng(CImageInfo &Image, const char *pFilename, int StorageType) override;
	bool LoadPng(CImageInfo &Image, const uint8_t *pData, size_t DataSize, const char *pContextName) override;
	bool LoadWebP(CImageInfo &Image, const char *pFilename, int StorageType);
	bool LoadWebP(CImageInfo &Image, const uint8_t *pData, size_t DataSize, const char *pContextName);

	bool CheckImageDivisibility(const char *pContextName, CImageInfo &Image, int DivX, int DivY, bool AllowResize) override;
	bool IsImageFormatRgba(const char *pContextName, const CImageInfo &Image) override;

	void TextureSet(CTextureHandle TextureId) override;

	void Clear(float r, float g, float b, bool ForceClearNow = false) override;

	void QuadsBegin() override;
	void QuadsEnd() override;
	void QuadsTex3DBegin() override;
	void QuadsTex3DEnd() override;
	void TrianglesBegin() override;
	void TrianglesEnd() override;
	void QuadsEndKeepVertices() override;
	void QuadsDrawCurrentVertices(bool KeepVertices = true) override;
	void QuadsSetRotation(float Angle) override;

	void SetColorVertex(const CColorVertex *pArray, size_t Num) override;
	void SetColor(float r, float g, float b, float a) override;
	void SetColor(ColorRGBA Color) override;
	void SetColor2(ColorRGBA First, ColorRGBA Second) override;
	void SetColor4(ColorRGBA TopLeft, ColorRGBA TopRight, ColorRGBA BottomLeft, ColorRGBA BottomRight) override;

	void ChangeColorOfQuadVertices(size_t QuadOffset, unsigned char r, unsigned char g, unsigned char b, unsigned char a) override;

	void QuadsSetSubset(float TlU, float TlV, float BrU, float BrV) override;
	void QuadsSetSubsetFree(
		float x0, float y0, float x1, float y1,
		float x2, float y2, float x3, float y3, int Index = -1) override;

	void QuadsDraw(CQuadItem *pArray, int Num) override;

private:
	template<typename TName>
	void QuadsDrawTLBatch(TName *pVertices, const CQuadItem *pArray, int Num)
	{
		CCommandBuffer::SPoint Center;

		dbg_assert(m_Drawing == EDrawing::QUADS, "called Graphics()->QuadsDrawTL without begin");

		if constexpr(std::is_same_v<TName, CCommandBuffer::SVertexTex3DStream>)
		{
			const int VerticesPerItem = ExpandQuadsToTriangles() ? 6 : 4;
			const float CurIndex = Uses2DTextureArrays() ? m_CurIndex : (m_CurIndex + 0.5f) / 256.0f;
			for(int i = 0; i < Num * VerticesPerItem; ++i)
				pVertices[m_NumVertices + i].m_Tex.w = CurIndex;
		}

		if(ExpandQuadsToTriangles())
		{
			for(int i = 0; i < Num; ++i)
			{
				// first triangle
				pVertices[m_NumVertices + 6 * i].m_Pos.x = pArray[i].m_X;
				pVertices[m_NumVertices + 6 * i].m_Pos.y = pArray[i].m_Y;
				pVertices[m_NumVertices + 6 * i].m_Tex = m_aTexture[0];
				pVertices[m_NumVertices + 6 * i].m_Color = m_aColor[0];

				pVertices[m_NumVertices + 6 * i + 1].m_Pos.x = pArray[i].m_X + pArray[i].m_Width;
				pVertices[m_NumVertices + 6 * i + 1].m_Pos.y = pArray[i].m_Y;
				pVertices[m_NumVertices + 6 * i + 1].m_Tex = m_aTexture[1];
				pVertices[m_NumVertices + 6 * i + 1].m_Color = m_aColor[1];

				pVertices[m_NumVertices + 6 * i + 2].m_Pos.x = pArray[i].m_X + pArray[i].m_Width;
				pVertices[m_NumVertices + 6 * i + 2].m_Pos.y = pArray[i].m_Y + pArray[i].m_Height;
				pVertices[m_NumVertices + 6 * i + 2].m_Tex = m_aTexture[2];
				pVertices[m_NumVertices + 6 * i + 2].m_Color = m_aColor[2];

				// second triangle
				pVertices[m_NumVertices + 6 * i + 3].m_Pos.x = pArray[i].m_X;
				pVertices[m_NumVertices + 6 * i + 3].m_Pos.y = pArray[i].m_Y;
				pVertices[m_NumVertices + 6 * i + 3].m_Tex = m_aTexture[0];
				pVertices[m_NumVertices + 6 * i + 3].m_Color = m_aColor[0];

				pVertices[m_NumVertices + 6 * i + 4].m_Pos.x = pArray[i].m_X + pArray[i].m_Width;
				pVertices[m_NumVertices + 6 * i + 4].m_Pos.y = pArray[i].m_Y + pArray[i].m_Height;
				pVertices[m_NumVertices + 6 * i + 4].m_Tex = m_aTexture[2];
				pVertices[m_NumVertices + 6 * i + 4].m_Color = m_aColor[2];

				pVertices[m_NumVertices + 6 * i + 5].m_Pos.x = pArray[i].m_X;
				pVertices[m_NumVertices + 6 * i + 5].m_Pos.y = pArray[i].m_Y + pArray[i].m_Height;
				pVertices[m_NumVertices + 6 * i + 5].m_Tex = m_aTexture[3];
				pVertices[m_NumVertices + 6 * i + 5].m_Color = m_aColor[3];

				if(m_Rotation != 0)
				{
					Center.x = pArray[i].m_X + pArray[i].m_Width / 2;
					Center.y = pArray[i].m_Y + pArray[i].m_Height / 2;

					Rotate(Center, &pVertices[m_NumVertices + 6 * i], 6);
				}
			}

			AddVertices(3 * 2 * Num, pVertices);
		}
		else
		{
			for(int i = 0; i < Num; ++i)
			{
				pVertices[m_NumVertices + 4 * i].m_Pos.x = pArray[i].m_X;
				pVertices[m_NumVertices + 4 * i].m_Pos.y = pArray[i].m_Y;
				pVertices[m_NumVertices + 4 * i].m_Tex = m_aTexture[0];
				pVertices[m_NumVertices + 4 * i].m_Color = m_aColor[0];

				pVertices[m_NumVertices + 4 * i + 1].m_Pos.x = pArray[i].m_X + pArray[i].m_Width;
				pVertices[m_NumVertices + 4 * i + 1].m_Pos.y = pArray[i].m_Y;
				pVertices[m_NumVertices + 4 * i + 1].m_Tex = m_aTexture[1];
				pVertices[m_NumVertices + 4 * i + 1].m_Color = m_aColor[1];

				pVertices[m_NumVertices + 4 * i + 2].m_Pos.x = pArray[i].m_X + pArray[i].m_Width;
				pVertices[m_NumVertices + 4 * i + 2].m_Pos.y = pArray[i].m_Y + pArray[i].m_Height;
				pVertices[m_NumVertices + 4 * i + 2].m_Tex = m_aTexture[2];
				pVertices[m_NumVertices + 4 * i + 2].m_Color = m_aColor[2];

				pVertices[m_NumVertices + 4 * i + 3].m_Pos.x = pArray[i].m_X;
				pVertices[m_NumVertices + 4 * i + 3].m_Pos.y = pArray[i].m_Y + pArray[i].m_Height;
				pVertices[m_NumVertices + 4 * i + 3].m_Tex = m_aTexture[3];
				pVertices[m_NumVertices + 4 * i + 3].m_Color = m_aColor[3];

				if(m_Rotation != 0)
				{
					Center.x = pArray[i].m_X + pArray[i].m_Width / 2;
					Center.y = pArray[i].m_Y + pArray[i].m_Height / 2;

					Rotate(Center, &pVertices[m_NumVertices + 4 * i], 4);
				}
			}

			AddVertices(4 * Num, pVertices);
		}
	}

public:
	template<typename TName>
	void QuadsDrawTLImpl(TName *pVertices, const CQuadItem *pArray, int Num)
	{
		if(Num <= 0 || pArray == nullptr)
			return;
		const int VerticesPerItem = ExpandQuadsToTriangles() ? 6 : 4;
		const auto Write = [&](size_t Offset, int Batch) {
			QuadsDrawTLBatch(pVertices, pArray + Offset, Batch);
		};
		const auto Flush = [&] {
			if constexpr(std::is_same_v<TName, CCommandBuffer::SVertexTex3DStream>)
				FlushVerticesTex3D();
			else
				FlushVertices();
		};
		WriteGraphicsVertexBatches(static_cast<size_t>(Num), VerticesPerItem, m_NumVertices, Write, Flush);
	}

	void QuadsDrawTL(const CQuadItem *pArray, int Num) override;

	void QuadsTex3DDrawTL(const CQuadItem *pArray, int Num) override;

	void QuadsDrawFreeform(const CFreeformItem *pArray, int Num) override;
	void QuadsDrawVertices(std::span<const TQuadVertices> Quads) override;
	void QuadsText(float x, float y, float Size, const char *pText) override;

	void DrawRectExt(float x, float y, float w, float h, float r, int Corners) override;
	void DrawRectExt4(float x, float y, float w, float h, ColorRGBA ColorTopLeft, ColorRGBA ColorTopRight, ColorRGBA ColorBottomLeft, ColorRGBA ColorBottomRight, float r, int Corners) override;
	int CreateRectQuadContainer(float x, float y, float w, float h, float r, int Corners) override;
	void DrawRect(float x, float y, float w, float h, ColorRGBA Color, int Corners, float Rounding) override;
	void DrawRect4(float x, float y, float w, float h, ColorRGBA ColorTopLeft, ColorRGBA ColorTopRight, ColorRGBA ColorBottomLeft, ColorRGBA ColorBottomRight, int Corners, float Rounding) override;
	void DrawCircle(float CenterX, float CenterY, float Radius, int Segments) override;

	int CreateQuadContainer(bool AutomaticUpload = true) override;
	void QuadContainerChangeAutomaticUpload(int ContainerIndex, bool AutomaticUpload) override;
	void QuadContainerUpload(int ContainerIndex) override;
	int QuadContainerAddQuads(int ContainerIndex, const CQuadItem *pArray, int Num) override;
	int QuadContainerAddQuads(int ContainerIndex, const CFreeformItem *pArray, int Num) override;
	void QuadContainerReset(int ContainerIndex) override;
	void DeleteQuadContainer(int &ContainerIndex) override;
	void RenderQuadContainer(int ContainerIndex, int QuadDrawNum) override;
	void RenderQuadContainer(int ContainerIndex, int QuadOffset, int QuadDrawNum, bool ChangeWrapMode = true) override;
	void RenderQuadContainerEx(int ContainerIndex, int QuadOffset, int QuadDrawNum, float X, float Y, float ScaleX = 1.f, float ScaleY = 1.f) override;
	void RenderQuadContainerAsSprite(int ContainerIndex, int QuadOffset, float X, float Y, float ScaleX = 1.f, float ScaleY = 1.f) override;
	void RenderQuadContainerAsSpriteMultiple(int ContainerIndex, int QuadOffset, int DrawCount, SRenderSpriteInfo *pRenderInfo) override;

	// sprites
private:
	float RoundedRectAntialiasSize() const;
	void DrawRectExtAntialias(float x, float y, float w, float h, float r, int Corners, ColorRGBA Color, bool ResolveGeometry = true);
	void DrawRectExt4Antialias(float x, float y, float w, float h, float r, int Corners, ColorRGBA ColorTopLeft, ColorRGBA ColorTopRight, ColorRGBA ColorBottomLeft, ColorRGBA ColorBottomRight, bool ResolveGeometry = true);
	void AddRectExtAntialiasToContainer(int ContainerIndex, float x, float y, float w, float h, float r, int Corners, ColorRGBA Color);
	void SetColor4Raw(ColorRGBA TopLeft, ColorRGBA TopRight, ColorRGBA BottomLeft, ColorRGBA BottomRight);

	vec2 m_SpriteScale = vec2(-1.0f, -1.0f);
	CGraphicsSpriteCache m_SpriteCache;

protected:
	void SelectSprite(const CDataSprite *pSprite, int Flags);

public:
	void SelectSprite(int Id, int Flags = 0) override;
	void SelectSprite7(int Id, int Flags = 0) override;

	void GetSpriteScale(const CDataSprite *pSprite, float &ScaleX, float &ScaleY) const override;
	void GetSpriteScale(int Id, float &ScaleX, float &ScaleY) const override;
	void GetSpriteScaleImpl(int Width, int Height, float &ScaleX, float &ScaleY) const override;

	void DrawSprite(float x, float y, float Size) override;
	void DrawSprite(float x, float y, float ScaledWidth, float ScaledHeight) override;

	int QuadContainerAddSprite(int QuadContainerIndex, float x, float y, float Size) override;
	int QuadContainerAddSprite(int QuadContainerIndex, float Size) override;
	int QuadContainerAddSprite(int QuadContainerIndex, float Width, float Height) override;
	int QuadContainerAddSprite(int QuadContainerIndex, float X, float Y, float Width, float Height) override;

	void FlushVertices(bool KeepVertices = false) override;
	void FlushVerticesTex3D() override;

	void RenderTileLayer(int BufferContainerIndex, const ColorRGBA &Color, std::span<const STileLayerDrawRange> Ranges, bool Repeated) override;
	void RenderBorderTiles(int BufferContainerIndex, const ColorRGBA &Color, char *pIndexBufferOffset, const vec2 &Offset, const vec2 &Scale, uint32_t DrawNum) override;
	void RenderQuadLayer(int BufferContainerIndex, SQuadRenderInfo *pQuadInfo, size_t QuadNum, int QuadOffset, bool Grouped = false) override;
	void RenderText(int BufferContainerIndex, int TextQuadNum, int TextureSize, CTextureHandle TextTexture, CTextureHandle TextOutlineTexture, const ColorRGBA &TextColor, const ColorRGBA &TextOutlineColor) override;
	void RenderMediaIslandSdf(const IGraphics::SMediaIslandSdfParams &Params, CRenderTargetHandle Backdrop = CRenderTargetHandle()) override;
	void RenderRoundedRectSdf(const IGraphics::SRoundedRectSdfParams &Params) override;
	void DrawRoundedRectAntialias(float x, float y, float w, float h, float Radius, int Corners, const ColorRGBA &Color) override;
	void RenderProceduralRing(const IGraphics::SProceduralRingParams &Params) override;
	void RenderProceduralEntityBatch(const IGraphics::SProceduralEntityBatchParams &Params, const GL_SVertex *pVertices, int NumQuads) override;
	int CreateMesh3D(const GL_SVertex3D *pVertices, int NumVertices) override;
	void DeleteMesh3D(int MeshId) override;
	bool Begin3D(const IGraphics::S3DView &View) override;
	void DrawMesh3D(int MeshId, const IGraphics::S3DMeshDrawOptions &Options = IGraphics::S3DMeshDrawOptions()) override;
	void End3D() override;

	// modern GL functions
	int CreateBufferObject(size_t UploadDataSize, void *pUploadData, int CreateFlags, bool IsMovedPointer = false) override;
	void RecreateBufferObject(int BufferIndex, size_t UploadDataSize, void *pUploadData, int CreateFlags, bool IsMovedPointer = false) override;
	void UpdateBufferObjectInternal(int BufferIndex, size_t UploadDataSize, void *pUploadData, void *pOffset, bool IsMovedPointer = false);
	void CopyBufferObjectInternal(int WriteBufferIndex, int ReadBufferIndex, size_t WriteOffset, size_t ReadOffset, size_t CopyDataSize);
	void DeleteBufferObject(int BufferIndex) override;

	int CreateBufferContainer(SBufferContainerInfo *pContainerInfo) override;
	// destroying all buffer objects means, that all referenced VBOs are destroyed automatically, so the user does not need to save references to them
	void DeleteBufferContainer(int &ContainerIndex, bool DestroyAllBO = true) override;
	void UpdateBufferContainerInternal(int ContainerIndex, SBufferContainerInfo *pContainerInfo);
	void IndicesNumRequiredNotify(unsigned int RequiredIndicesCount) override;

	int GetNumScreens() const override;
	const char *GetScreenName(int Index) const override;

	void Minimize() override;
	void HideWindow() override;
	void ShowWindow() override;
	void WarnPngliteIncompatibleImages(bool Warn) override;
	void SetWindowParams(int FullscreenMode, bool IsBorderless) override;
	bool SetWindowScreen(int Index, bool MoveToCenter) override;
	bool SwitchWindowScreen(int Index, bool MoveToCenter) override;
	void Move(int x, int y) override;
	bool Resize(int w, int h, int RefreshRate) override;
	void ResizeToScreen() override;
	void GotResized(int w, int h, int RefreshRate) override;
	void UpdateViewport(int X, int Y, int W, int H, bool ByResize) override;
	bool IsScreenKeyboardShown() override;

	void AddWindowResizeListener(WINDOW_RESIZE_FUNC pFunc) override;
	void AddWindowPropChangeListener(WINDOW_PROPS_CHANGED_FUNC pFunc) override;
	void AddGraphicsResourcesResetListener(GRAPHICS_RESOURCES_RESET_FUNC pFunc) override;
	uint32_t GraphicsResourcesResetVersion() const override { return m_GraphicsResourcesResetVersion; }
	int GetWindowScreen() override;
	uint32_t GetWindowId() const override;

	void WindowDestroyNtf(uint32_t WindowId) override;
	void WindowCreateNtf(uint32_t WindowId) override;

	int WindowActive() override;
	int WindowOpen() override;

	void SetWindowGrab(bool Grab) override;
	void NotifyWindow() override;

	int Init() override;
	void Shutdown() override;

	void ReadPixel(ivec2 Position, ColorRGBA *pColor) override;
	void TakeScreenshot(const char *pFilename) override;
	void TakeScreenshot(const char *pFilename, FScreenshotCallback pfnCallback, FScreenshotProcessor pfnProcessor = nullptr) override;
	void TakeCustomScreenshot(const char *pFilename) override;
	void ReadFramebuffer(CImageInfo &Image);
	void SetScreenSize(int Width, int Height);
	void Swap(uint64_t ClientFrame = 0) override;
	bool SetVSync(bool State) override;
	// 垂直同步命令的后端回执：不在界面线程等待，避免重建交换链时卡住动画。
	bool m_QmVSyncAck = false;
	bool SetMultiSampling(uint32_t ReqMultiSamplingCount, uint32_t &MultiSamplingCountBackend) override;

	int GetVideoModes(CVideoMode *pModes, int MaxModes, int Index) override;
	void PrewarmVideoModes() override;
	bool GetCurrentVideoMode(CVideoMode &CurMode, int Index) override;

	// synchronization
	void SubmitWorldCommands() override;
	void InsertSignal(CSemaphore *pSemaphore) override;
	bool IsIdle() const override;
	void WaitForIdle() override;

	void AddWarning(const SWarning &Warning);
	std::optional<SWarning> CurrentWarning() override;

	std::optional<int> ShowMessageBox(const CMessageBox &MessageBox) override;

	bool IsBackendInitialized() override;

	bool GetDriverVersion(EGraphicsDriverAgeType DriverAgeType, int &Major, int &Minor, int &Patch, const char *&pName, EBackendType BackendType) override { return m_pBackend->GetDriverVersion(DriverAgeType, Major, Minor, Patch, pName, BackendType); }
	bool GetDetectedContextVersion(int &Major, int &Minor, int &Patch, const char *&pName) override { return m_pBackend->GetDetectedContextVersion(Major, Minor, Patch, pName); }
	bool IsConfigModernAPI() override { return m_pBackend->IsConfigModernAPI(); }
	bool HasMediaIslandSdf() override { return m_pBackend->HasMediaIslandSdf(); }
	bool HasRoundedRectSdf() override { return m_pBackend->HasRoundedRectSdf(); }
	bool HasRoundedRectSdfTexture() override { return m_pBackend->HasRoundedRectSdfTexture(); }
	bool HasProceduralRing() override { return m_pBackend->HasProceduralRing(); }
	bool HasProceduralEntityBatch() override { return m_pBackend->HasProceduralEntityBatch(); }
	bool HasRender3D() override { return m_pBackend != nullptr && m_pBackend->HasRender3D(); }
	bool IsTileBufferingEnabled() override { return m_GLTileBufferingEnabled; }
	bool IsQuadBufferingEnabled() override { return m_GLQuadBufferingEnabled; }
	bool IsTextBufferingEnabled() override { return m_GLTextBufferingEnabled; }
	bool IsQuadContainerBufferingEnabled() override { return m_GLQuadContainerBufferingEnabled; }
	bool Uses2DTextureArrays() override { return m_GLUses2DTextureArrays; }
	int TextureLoadFlags() override { return Uses2DTextureArrays() ? IGraphics::TEXLOAD_TO_2D_ARRAY_TEXTURE : IGraphics::TEXLOAD_TO_3D_TEXTURE; }
	bool HasTextureArraysSupport() const override { return m_GLHasTextureArraysSupport; }

	const char *GetVendorString() override;
	const char *GetVersionString() override;
	const char *GetRendererString() override;
	const char *GetFatalError() const override;
	bool HasFatalError() const override;
	bool TakeFatalError() override;

	TGLBackendReadPresentedImageData &GetReadPresentedImageDataFuncUnsafe() override;

	// TClient
	void SetForcedAspect(bool Force) override;
	void SetGameScreenAspectOverride(float Aspect) override;
};

extern bool g_GraphicsForcedAspect;

typedef std::function<const char *(const char *, const char *)> TTranslateFunc;
extern IGraphicsBackend *CreateGraphicsBackend(TTranslateFunc &&TranslateFunc);

#endif // ENGINE_CLIENT_GRAPHICS_THREADED_H
