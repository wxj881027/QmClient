#ifndef ENGINE_CLIENT_GRAPHICS_THREADED_H
#define ENGINE_CLIENT_GRAPHICS_THREADED_H

#include <base/dbg.h>
#include <base/sphore.h>
#include <base/system.h>

#include <engine/client/backend/render_target_geometry.h>
#include <engine/client/buffer_container_pool.h>
#include <engine/client/buffer_object_pool.h>
#include <engine/client/graphics_readback_completion.h>
#include <engine/client/graphics_upload_data.h>
#include <engine/client/graphics_vertex_budget.h>
#include <engine/client/material_surface.h>
#include <engine/client/optional_backdrop.h>
#include <engine/client/quad_rotation_cache.h>
#include <engine/client/render_target_pool.h>
#include <engine/client/render_target_readback_queue.h>
#include <engine/client/rounded_rect_directions.h>
#include <engine/client/texture_slot_pool.h>
#include <engine/client/video_frame_readbacks.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

struct SDL_Window;
namespace qm_smoothness
{
	struct SPresent;
}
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
	inline constexpr uint32_t ALPHA_MASK = 1 << 4;
	inline constexpr uint32_t GRAY_ALPHA_MASK = 1 << 5;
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

		void Rewind(unsigned Used)
		{
			dbg_assert(Used <= m_Used, "Invalid command data checkpoint");
			m_Used = Used;
		}

		unsigned char *DataPtr() { return m_pData; }
		const unsigned char *DataPtr() const { return m_pData; }
		unsigned DataSize() const { return m_Size; }
		unsigned DataUsed() const { return m_Used; }
	};

public:
	CBuffer m_CmdBuffer;
	size_t m_CommandCount = 0;
	size_t m_RenderCallCount = 0;
	bool m_FramePresented = false;
	// 前半段交给图形线程后，同一帧还会提交界面。后端可保留正在录制的编码器。
	bool m_ContinuesOnOverlay = false;

	// 主线程交接前一次性快照。录制线程只读本帧的设置，不再直接查询可变的配置。
	struct SFrameDiagnostics
	{
		int m_DebugGfx = 0;
		int m_GraphicsTrace = 0;
		bool m_MacosDiagnostics = false;
		bool m_InputGpuTimestamps = false;
	};
	SFrameDiagnostics m_FrameDiagnostics;

	void CaptureFrameDiagnostics(const CConfig &Config)
	{
		m_FrameDiagnostics = {Config.m_DbgGfx, Config.m_QmGraphicsTrace, Config.m_QmMacosGraphicsDiagnostics != 0, Config.m_QmInputLatencyProbe >= 2};
	}

	CBuffer m_DataBuffer;

	enum
	{
		MAX_TEXTURES = 1024 * 8,
		MAX_VERTICES = GRAPHICS_VERTEX_CAPACITY,
	};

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

		bool SameRenderState(const SState &Other) const
		{
			return m_BlendMode == Other.m_BlendMode && m_WrapMode == Other.m_WrapMode && m_Texture == Other.m_Texture &&
			       m_ScreenTL == Other.m_ScreenTL && m_ScreenBR == Other.m_ScreenBR &&
			       m_ClipEnable == Other.m_ClipEnable && m_ClipX == Other.m_ClipX && m_ClipY == Other.m_ClipY &&
			       m_ClipW == Other.m_ClipW && m_ClipH == Other.m_ClipH;
		}

		vec4 ScreenTransform() const
		{
			const vec2 Size = m_ScreenBR - m_ScreenTL;
			return vec4(2.f / Size.x, 2.f / Size.y,
				-((m_ScreenTL.x + m_ScreenBR.x) / Size.x),
				-((m_ScreenTL.y + m_ScreenBR.y) / Size.y));
		}
	};

	struct SCommand_Clear : public SCommand
	{
		SCommand_Clear() :
			SCommand(CMD_CLEAR) {}
		SColorf m_Color;
		bool m_ForceClear = false;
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
		SVertex *m_pVertices = nullptr;
		GL_SSolidVertex *m_pSolid = nullptr;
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
		static constexpr auto COMMAND = CMD_RENDER_ROUNDED_RECT_SDF;
		SCommand_RenderRoundedRectSdf() :
			SCommand(COMMAND) {}
		// 一组 216 个 vec4，OpenGL 仍按设备实际容量拆分。Vulkan 和 Metal 共用同一块实例数据。
		static constexpr unsigned MAX_INSTANCES = 12;
		struct SInstance
		{
			IGraphics::SRoundedRectSdfParams m_Data;

			void Set(const IGraphics::SRoundedRectSdfParams &Params)
			{
				// 片元只需要原始宽高。左上角和预留的两个分量存精确外扩边界，
				// 省去四个顶点，同时保持各后端相同的浮点加减顺序。
				const vec4 Rect = Params.m_Rect;
				const float Padding = std::max(0.0f, Params.m_Params.z);
				m_Data = Params;
				m_Data.m_Rect.x = Rect.x - Padding;
				m_Data.m_Rect.y = Rect.y - Padding;
				m_Data.m_ShapeParams.z = Rect.x + Rect.z + Padding;
				m_Data.m_ShapeParams.w = Rect.y + Rect.w + Padding;
			}
		};
		static_assert(sizeof(SInstance) == 18 * sizeof(vec4));

		SState m_State;
		unsigned m_Count = 1;
		SInstance *m_pInstances = nullptr;
		bool m_Textured = false;

		bool Valid() const { return m_pInstances && m_Count && m_Count <= MAX_INSTANCES; }
	};

	struct SCommand_RenderProceduralRing : public SCommand
	{
		static constexpr auto COMMAND = CMD_RENDER_PROCEDURAL_RING;
		SCommand_RenderProceduralRing() :
			SCommand(COMMAND) {}
		// 所有后端按实例读取旋转后的四角、半径和角度，颜色沿用原来的归一化字节。
		// 保留四角原值，避免在着色器内以不同的浮点运算顺序重新构造旋转边界。
		struct SInstance
		{
			vec4 m_Pos01;
			vec4 m_Pos23;
			vec4 m_Ring;
			SColor m_Color;
		};
		static_assert(sizeof(SInstance) == 52);
		static constexpr unsigned MAX_INSTANCES = MAX_VERTICES / 4;

		SState m_State;
		unsigned m_Count = 1;
		SInstance *m_pInstances = nullptr;
	};

	struct SCommand_RenderProceduralEntityBatch : public SCommand
	{
		static constexpr auto COMMAND = CMD_RENDER_PROCEDURAL_ENTITY_BATCH;
		SCommand_RenderProceduralEntityBatch() :
			SCommand(COMMAND) {}
		using SInstance = IGraphics::SProceduralEntityInstance;
		static constexpr unsigned MAX_INSTANCES = MAX_VERTICES / 4;

		SState m_State;
		IGraphics::SProceduralEntityBatchParams m_Params{};
		uint64_t m_CacheKey = 0;
		unsigned m_Count = 0;
		SInstance *m_pInstances = nullptr;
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
		render_target_geometry::SClipSpace m_ClipSpace;

		// 仅由完整的背板依赖链设置。没有证实局部取样时，附件操作保留完整范围。
		SBackdropRegion::SScissor m_FilterArea{};
		ivec2 m_FilterSize = ivec2(0, 0);
		bool ValidFilterBounds(int Width, int Height) const
		{
			return m_FilterSize == ivec2(Width, Height) &&
			       m_FilterArea.m_X0 >= 0 && m_FilterArea.m_X0 < m_FilterArea.m_X1 && m_FilterArea.m_X1 <= Width &&
			       m_FilterArea.m_Y0 >= 0 && m_FilterArea.m_Y0 < m_FilterArea.m_Y1 && m_FilterArea.m_Y1 <= Height;
		}

		bool HasFilterArea(int Width, int Height) const
		{
			return ValidFilterBounds(Width, Height) &&
			       (m_FilterArea.m_X0 != 0 || m_FilterArea.m_Y0 != 0 || m_FilterArea.m_X1 != Width || m_FilterArea.m_Y1 != Height);
		}
	};

	// 相邻且可用的离屏附件可以直接交接。后续命令不在同一份提交中时，必须先恢复窗口状态。
	template<typename TTargets, typename F>
	static bool ContinuesOffscreen(const SCommand &Current, const TTargets &Targets, F &&Ready)
	{
		if(!Current.m_pNext || Current.m_pNext->m_Cmd != CMD_RENDER_TARGET_BEGIN)
			return false;
		const int Next = static_cast<const SCommand_RenderTarget_Begin *>(Current.m_pNext)->m_TargetId;
		return Next >= 0 && static_cast<size_t>(Next) < Targets.size() && Ready(Targets[Next]);
	}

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
		// 位置、透明度和 UV 已写入顶点，同一目标的相邻片段可串接。
		static constexpr EPrimitiveType m_PrimType = EPrimitiveType::QUADS;
		material::ESurfacePattern m_Pattern = material::ESurfacePattern::QUADS;
		unsigned m_PrimCount = 0;

		bool Indexed() const { return m_Pattern != material::ESurfacePattern::QUADS; }
		unsigned VertexCount() const
		{
			if(!Indexed())
				return m_PrimCount * 4;
			const auto &Layout = material::surface::Layout(m_Pattern);
			return m_PrimCount / Layout.m_Quads * Layout.m_Vertices;
		}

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

		// 开始离屏绘制时和执行滤镜时使用同一套判断，避免跳过清空后才发现源纹理无法读取。
		template<typename TTargets>
		bool CanDraw(int DestinationId, const TTargets &Targets) const
		{
			if(m_Radius < 1 || m_Radius > IGraphics::GAUSSIAN_BLUR_MAX_RADIUS || DestinationId < 0 || m_SourceTargetId < 0 ||
				m_SourceTargetId == DestinationId || static_cast<size_t>(DestinationId) >= Targets.size() ||
				static_cast<size_t>(m_SourceTargetId) >= Targets.size())
				return false;
			const auto &Source = Targets[m_SourceTargetId];
			const auto &Destination = Targets[DestinationId];
			if(Source.m_Width <= 0 || Source.m_Height <= 0 || Destination.m_Width <= 0 || Destination.m_Height <= 0 ||
				!Source.CanFilterInto(Destination))
				return false;
			if(!IGraphics::UsesDualKawasePyramid(m_Mode))
				return Source.m_Width == Destination.m_Width && Source.m_Height == Destination.m_Height;
			return m_Upsample ? (Source.m_Width < Destination.m_Width && Source.m_Height < Destination.m_Height) :
					    (Source.m_Width > Destination.m_Width && Source.m_Height > Destination.m_Height);
		}

		bool KnownKernel() const
		{
			if(IGraphics::UsesDualKawasePyramid(m_Mode))
				return m_Upsample ? (m_Pass == 1 || m_Pass == 2) : (m_Pass == 0 || m_Pass == 4);
			return (m_Mode == IGraphics::EBlurMode::GAUSSIAN || m_Mode == IGraphics::EBlurMode::KAWASE) &&
			       (m_Pass == 0 || m_Pass == 1);
		}
	};

	// 单采样、无深度的目标仅含一次不混合的滤镜时，所需像素都会被完整覆盖。
	// 局部滤镜必须有反向依赖分析的尺寸标记，跨提交、重建或其他局部绘制仍按原规则清空。
	template<typename TTargets>
	static bool CanOverwriteWithFilter(const SCommand_RenderTarget_Begin &Begin, const TTargets &Targets)
	{
		const SCommand *pNext = Begin.m_pNext;
		if(!pNext || pNext->m_Cmd != CMD_RENDER_TARGET_GAUSSIAN_BLUR_PASS ||
			!pNext->m_pNext || pNext->m_pNext->m_Cmd != CMD_RENDER_TARGET_END)
			return false;
		const auto &Pass = *static_cast<const SCommand_RenderTarget_GaussianBlurPass *>(pNext);
		if(!Pass.KnownKernel() || !Pass.CanDraw(Begin.m_TargetId, Targets))
			return false;
		const auto &Source = Targets[Pass.m_SourceTargetId];
		const auto &Destination = Targets[Begin.m_TargetId];
		if(!Destination.CanDiscardForFilter() ||
			Pass.m_SourceSize != ivec2(static_cast<int>(Source.m_Width), static_cast<int>(Source.m_Height)) ||
			Pass.m_DestinationSize != ivec2(static_cast<int>(Destination.m_Width), static_cast<int>(Destination.m_Height)))
			return false;
		if(Pass.m_Regions.m_Count == 0)
			return Begin.m_FilterSize == ivec2(0, 0);
		return Pass.m_Regions.m_Count > 0 && Pass.m_Regions.m_Count <= SBackdropRegions::MAX_REGIONS &&
		       Begin.ValidFilterBounds(Pass.m_DestinationSize.x, Pass.m_DestinationSize.y);
	}

	struct SCommand_RenderTarget_Readback : public SCommand
	{
		SCommand_RenderTarget_Readback() :
			SCommand(CMD_RENDER_TARGET_READBACK) {}
		int m_TargetId = -1;
		CImageInfo *m_pImage = nullptr;
		ivec2 m_Extent = ivec2(0, 0);
		bool ResolveExtent(uint32_t TargetWidth, uint32_t TargetHeight, uint32_t &Width, uint32_t &Height) const
		{
			if(m_Extent == ivec2(0, 0))
			{
				Width = TargetWidth;
				Height = TargetHeight;
			}
			else
			{
				if(m_Extent.x <= 0 || m_Extent.y <= 0 || static_cast<uint32_t>(m_Extent.x) > TargetWidth || static_cast<uint32_t>(m_Extent.y) > TargetHeight)
					return false;
				Width = m_Extent.x;
				Height = m_Extent.y;
			}
			return Width && Height;
		}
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

	template<unsigned Command>
	struct SCommand_InitBufferObject : public SCommand_Upload
	{
		SCommand_InitBufferObject() :
			SCommand_Upload(Command) {}

		int m_BufferIndex;
		bool m_DeletePointer = false;
		mutable void *m_pUploadData = nullptr;
		size_t m_DataSize;
		int m_Flags;
	};

	using SCommand_CreateBufferObject = SCommand_InitBufferObject<CMD_CREATE_BUFFER_OBJECT>;
	using SCommand_RecreateBufferObject = SCommand_InitBufferObject<CMD_RECREATE_BUFFER_OBJECT>;

	struct SCommand_UpdateBufferObject : public SCommand_Upload
	{
		SCommand_UpdateBufferObject() :
			SCommand_Upload(CMD_UPDATE_BUFFER_OBJECT) {}

		int m_BufferIndex;

		bool m_DeletePointer = false;
		size_t m_Offset = 0;
		mutable void *m_pUploadData = nullptr;
		size_t m_DataSize;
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
		explicit SCommand_RenderTileLayer(bool Repeated = false) :
			SCommand(Repeated ? CMD_RENDER_BORDER_TILE : CMD_RENDER_TILE_LAYER) {}
		SState m_State;
		SColorf m_Color;
		int m_BufferContainerIndex = -1;
		unsigned m_IndicesDrawNum = 0;
		vec2 m_Offset = vec2(0.0f, 0.0f);
		vec2 m_Scale = vec2(1.0f, 1.0f);

		// 偏移按字节存储，数量按索引存储。空指针是索引 0，并不表示空区间。
		struct SRanges
		{
			const void *const *m_ppOffsets;
			const unsigned *m_pCounts;
		};
		static constexpr size_t INLINE_RANGES = 2;
		struct SShort
		{
			const void *m_apOffsets[INLINE_RANGES];
			unsigned m_aCounts[INLINE_RANGES];
		};
		union
		{
			SShort m_Short{};
			SRanges m_Long;
		};

		bool Repeated() const { return m_Cmd == CMD_RENDER_BORDER_TILE; }
		// 短表直接跟随命令复制，只有在命令已经位于最终地址后才能取得表内指针。
		SRanges Ranges() const
		{
			return m_IndicesDrawNum <= INLINE_RANGES ? SRanges{m_Short.m_apOffsets, m_Short.m_aCounts} : m_Long;
		}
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

		// 临时文字直接进入帧内存。保留四角独立颜色和浮点纹理坐标。
		struct SGlyph
		{
			vec4 m_Bounds;
			vec4 m_Uv;
			uint32_t m_aColors[4];
		};
		static constexpr unsigned MAX_GLYPHS = 128;
		SGlyph *m_pGlyphs = nullptr;

		// 旋转、剪裁后的字形仍有完整四角，沿用普通文字的顶点布局和索引。
		static constexpr unsigned MAX_FREEFORM = MAX_VERTICES / 4;
		STextCharQuad *m_pFreeform = nullptr;
		STextGridView m_Grid{};
		bool Streamed() const { return m_pGlyphs || m_pFreeform || !m_Grid.m_Words.empty(); }

		// 同一字形网格的多层描边。第二层才从当前命令缓冲分配实例数据。
		struct SOutline
		{
			vec4 m_Transform;
			ColorRGBA m_Color;
		};
		// 四个相邻方向共用一份未量化颜色。投影各自保留，混合顺序仍以实际图层为单位。
		struct SOutlineGroup
		{
			vec4 m_aTransforms[4];
			ColorRGBA m_Color;
		};
		static_assert(sizeof(SOutlineGroup) == 5 * sizeof(vec4) && offsetof(SOutlineGroup, m_Color) == 4 * sizeof(vec4));
		static constexpr unsigned MAX_OUTLINES = IGraphics::MAX_TEXT_OUTLINES;
		static constexpr unsigned GROUPED_OUTLINES = 1u << 8;
		SOutline *m_pOutlines = nullptr;
		SOutlineGroup *m_pOutlineGroups = nullptr;
		unsigned m_OutlineCount = 0;
		bool HasOutlines() const { return m_pOutlines || m_pOutlineGroups; }
		bool ValidOutlines() const
		{
			return m_OutlineCount && m_OutlineCount <= MAX_OUTLINES && MayDiscardTransparent() && !Streamed() &&
			       (m_pOutlineGroups ? !m_pOutlines && m_OutlineCount % 4 == 0 : m_pOutlines != nullptr);
		}
		unsigned OutlineStart(unsigned First) const { return m_pOutlineGroups ? First | GROUPED_OUTLINES : First; }
		// 描边层按各自的投影绘制。带正文时，m_State 使用正文投影，最后单独绘制一次。
		bool m_BodyAfterOutlines = false;
		// 显式提交的图层已经完整，只有相邻的独立单层绘制允许在命令尾部追加。
		bool m_ExplicitOutlines = false;
		unsigned RenderCalls() const { return m_BodyAfterOutlines ? 2u : 1u; }

		// 关闭混合时零覆盖也要覆盖目标像素，保留原来的透明写入。
		bool MayDiscardTransparent() const { return m_State.m_BlendMode == EBlendMode::ALPHA; }
		bool CanSkipBody() const { return MayDiscardTransparent() && m_TextColor.a == 0.f && m_TextOutlineColor.a == 0.f; }
		bool EmptyBody() const { return !HasOutlines() && CanSkipBody(); }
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
		// 单个精灵继续使用原有顶点缓冲。相邻矩形才在命令数据区连续追加实例。
		struct SLayer
		{
			vec4 m_Projection;
			vec4 m_Geometry;
			vec4 m_Uv;
			SColorf m_Color;
		};
		static constexpr unsigned MAX_TEXTURES = 7;
		static constexpr unsigned MAX_LAYERS = 128;
		struct SBatch
		{
			vec4 *m_pLayers = nullptr;
			int m_aTextures[MAX_TEXTURES];
			unsigned m_NumTextures;
			unsigned m_Count;
			// 普通图层和材质网格共用纹理、裁剪和提交路径。同一批内按原始浮点值复用色表和投影。
			vec4 *m_pGridData = nullptr;
			unsigned m_GridDivisions = 0;
			unsigned m_TrailSteps = 0;
			// [头][色表][逆序投影][实例]。表只在插入新条目时扩展，限制查找和搬移次数。
			static constexpr unsigned MAX_TABLE_ENTRIES = 8;
			static_assert(MAX_TEXTURES <= 8 && MAX_TABLE_ENTRIES <= 8);
			unsigned char m_NumProjections = 0;
			unsigned char m_NumPalettes = 0;
			unsigned char m_LastPalette = 0;
			using ELayout = IGraphics::SMaterialSamples::ELayout;
			ELayout m_GridLayout = ELayout::GRID;
			bool m_UnitSprites = false;
			// 完整贴图的四角可由翻转位重建。任意裁切保留四个原始浮点坐标。
			bool m_ExplicitUv = false;
			// 只收紧无用户裁剪的批次。追加时必须包含新图层，无法确认覆盖时恢复原裁剪。
			bool m_TextureScissor = false;
			unsigned LayerStride() const { return m_ExplicitUv ? 4 : 3; }
			size_t LayerBytes() const { return m_Count * LayerStride() * sizeof(vec4); }
			static bool FullTexture(vec4 Uv)
			{
				return ((Uv.x == 0.f && Uv.z == 1.f) || (Uv.x == 1.f && Uv.z == 0.f)) &&
				       ((Uv.y == 0.f && Uv.w == 1.f) || (Uv.y == 1.f && Uv.w == 0.f));
			}
			static constexpr unsigned SLOT_BITS = 4;
			static_assert(MAX_TEXTURES <= 1u << SLOT_BITS);
			unsigned LayerSlot(unsigned Index) const
			{
				const float Code = m_pLayers[Index * LayerStride() + 1].w;
				return m_ExplicitUv ? static_cast<unsigned>(Code) : static_cast<unsigned>(-Code - 1.f) & ((1u << SLOT_BITS) - 1);
			}
			void WriteLayer(unsigned Index, const SLayer &Layer) const
			{
				auto *p = m_pLayers + Index * LayerStride();
				p[0] = Layer.m_Projection;
				p[1] = Layer.m_Geometry;
				if(m_ExplicitUv)
					p[2] = Layer.m_Uv;
				else
				{
					dbg_assert(FullTexture(Layer.m_Uv), "Unexpected cropped sprite");
					// 负号区分紧凑布局。片段着色器仍收到普通的纹理槽号。
					const unsigned Flip = (Layer.m_Uv.x == 1.f ? 1u : 0u) | (Layer.m_Uv.y == 1.f ? 2u : 0u);
					p[1].w = -(1.f + p[1].w + static_cast<float>(Flip << SLOT_BITS));
				}
				const auto &Color = Layer.m_Color;
				p[LayerStride() - 1] = vec4(Color.r, Color.g, Color.b, Color.a);
			}
			SLayer ReadLayer(unsigned Index) const
			{
				const auto *p = m_pLayers + Index * LayerStride();
				const auto &Color = p[LayerStride() - 1];
				SLayer Result{p[0], p[1], {}, {Color.x, Color.y, Color.z, Color.w}};
				if(m_ExplicitUv)
					Result.m_Uv = p[2];
				else
				{
					const unsigned Flip = static_cast<unsigned>(-p[1].w - 1.f) >> SLOT_BITS;
					const float U = static_cast<float>(Flip & 1u);
					const float V = static_cast<float>((Flip >> 1) & 1u);
					Result.m_Uv = vec4(U, V, 1.f - U, 1.f - V);
					Result.m_Geometry.w = static_cast<float>(LayerSlot(Index));
				}
				return Result;
			}
			// 两个公共向量，每粒一个位置向量，每两粒共用一个颜色与纹理向量。
			static constexpr unsigned UnitVectors(unsigned Count) { return 2 + Count + (Count + 1) / 2; }
			static constexpr unsigned MAX_UNIT_SPRITES = (512 - 2) * 2 / 3;
			// 已占用的槽位固定不动，新纹理只允许在批尾加入。
			unsigned TextureSlot(int Texture) const
			{
				unsigned Slot = 0;
				while(Slot < m_NumTextures && m_aTextures[Slot] != Texture)
					++Slot;
				return Slot;
			}
			unsigned PaletteSize() const { return IGraphics::SMaterialSamples::Count(m_GridDivisions, m_GridLayout); }
			unsigned GridStart() const { return 1 + m_NumPalettes * PaletteSize() + m_NumProjections; }
			bool InlineTint() const { return m_GridLayout == ELayout::SOLID; }
			static unsigned RecordSize(unsigned Steps, ELayout Layout) { return Steps ? 4 : (Layout == ELayout::SOLID ? 3 : 2); }
			unsigned GridStride() const { return RecordSize(m_TrailSteps, m_GridLayout); }
			float GridSampling() const
			{
				if(m_UnitSprites)
					return static_cast<float>(m_Count);
				if(m_GridLayout == ELayout::COLUMNS)
					return -1.f;
				return m_GridLayout == ELayout::ROWS ? -2.f : 0.f;
			}
			float GridHeader() const
			{
				if(m_UnitSprites)
					return 0;
				const float Start = static_cast<float>(GridStart());
				return InlineTint() ? -Start : Start;
			}
			unsigned GridInstanceCount() const { return m_TrailSteps ? m_TrailSteps * m_Count : m_Count; }
			unsigned GridVectorCount() const
			{
				if(m_UnitSprites)
					return UnitVectors(m_Count);
				return GridStart() + GridStride() * m_Count;
			}
			bool ValidGrid(unsigned Capacity) const
			{
				if(!m_pGridData || !m_Count || !m_GridDivisions || m_GridDivisions > IGraphics::SMaterialGrid::MAX_DIVISIONS ||
					m_Count > (m_UnitSprites ? MAX_UNIT_SPRITES : MAX_LAYERS) ||
					m_TrailSteps > 16 || ((m_TrailSteps || m_UnitSprites) && m_GridDivisions != 1) ||
					(m_TrailSteps && m_UnitSprites) || m_NumProjections > MAX_TABLE_ENTRIES ||
					m_NumPalettes > MAX_TABLE_ENTRIES || (m_UnitSprites != (m_NumProjections == 0)) ||
					((m_TrailSteps || m_UnitSprites) && m_GridLayout != ELayout::GRID) ||
					(m_NumPalettes == 0) != (m_UnitSprites || m_TrailSteps || InlineTint()))
					return false;
				return GridVectorCount() <= Capacity && m_pGridData[0].x == static_cast<float>(m_GridDivisions) &&
				       m_pGridData[0].y == static_cast<float>(m_TrailSteps) &&
				       m_pGridData[0].z == GridSampling() &&
				       m_pGridData[0].w == GridHeader();
			}
		};
		SBatch *m_pBatch = nullptr;

		void UpdateSpriteClip(const SState &Source)
		{
			if(m_pBatch && m_pBatch->m_TextureScissor)
			{
				m_pBatch->m_TextureScissor = Source.m_ClipEnable;
				m_State.m_ClipEnable = Source.m_ClipEnable;
				m_State.m_ClipX = Source.m_ClipX;
				m_State.m_ClipY = Source.m_ClipY;
				m_State.m_ClipW = Source.m_ClipW;
				m_State.m_ClipH = Source.m_ClipH;
			}
		}

		SCommand_RenderQuadContainerEx() :
			SCommand(CMD_RENDER_QUAD_CONTAINER_EX) {}
		SState m_State;

		// 直接提交图集矩形时无容器和索引偏移，全部几何信息都在 m_pBatch 中。
		int m_BufferContainerIndex = -1;
		float m_Rotation = 0.0f;
		SPoint m_Center{};
		SColorf m_VertexColor{};
		unsigned int m_DrawNum = 0;
		void *m_pOffset = nullptr;
	};

	struct SCommand_RenderQuadContainerAsSpriteMultiple : public SCommand
	{
		SCommand_RenderQuadContainerAsSpriteMultiple() :
			SCommand(CMD_RENDER_QUAD_CONTAINER_SPRITE_MULTIPLE) {}
		SState m_State;

		int m_BufferContainerIndex;

		// 混色批次交替存放位置、缩放、旋转和逐实例颜色，合计不超过现有 8 KiB 统一缓冲切片。
		using SColoredSprite = IGraphics::SColoredSprite;
		static constexpr unsigned MAX_COLORED_SPRITES = IGraphics::MAX_COLORED_SPRITES;
		IGraphics::SRenderSpriteInfo *m_pRenderInfo = nullptr;
		SColoredSprite *m_pColoredSprites = nullptr;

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
		SColorf *m_pColor = nullptr; // processor will fill this out
		bool *m_pSwapped = nullptr; // processor may set this to true, must be initialized to false by the caller
	};

	struct SCommand_TrySwapAndScreenshot : public SCommand
	{
		SCommand_TrySwapAndScreenshot() :
			SCommand(CMD_TRY_SWAP_AND_SCREENSHOT) {}
		CImageInfo *m_pImage = nullptr; // processor will fill this out, the one who adds this command must free the data as well
		bool *m_pSwapped = nullptr; // processor may set this to true, must be initialized to false by the caller
	};

	struct SCommand_Swap : public SCommand
	{
		CFramePixelRequest m_PixelSample;
		uint64_t m_ClientFrame = 0;
		qm_smoothness::SPresent *m_pProbe = nullptr;
		bool m_LimitGpuQueue = false;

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

	// 只处理控制消息、已提交的读回时，不领取窗口图像，不占用新的 GPU 帧槽。
	static bool RequiresFrame(const SCommand &Command)
	{
		switch(Command.m_Cmd)
		{
		case CMD_SIGNAL:
		case CMD_WINDOW_CREATE_NTF:
		case CMD_WINDOW_DESTROY_NTF:
		case CMD_RENDER_TARGET_READBACK_FLUSH:
		case CMD_VSYNC:
		case CMD_MULTISAMPLING:
			return false;
		case CMD_UPDATE_VIEWPORT:
			return !static_cast<const SCommand_Update_Viewport &>(Command).m_ByResize;
		case CMD_TRY_SWAP_AND_READ_PIXEL:
		{
			const auto *pSwapped = static_cast<const SCommand_TrySwapAndReadPixel &>(Command).m_pSwapped;
			return !pSwapped || !*pSwapped;
		}
		case CMD_TRY_SWAP_AND_SCREENSHOT:
		{
			const auto *pSwapped = static_cast<const SCommand_TrySwapAndScreenshot &>(Command).m_pSwapped;
			return !pSwapped || !*pSwapped;
		}
		default:
			return Command.m_Cmd < CMD_COUNT;
		}
	}

	struct SCommand_Texture_Create : public SCommand_Upload
	{
		SCommand_Texture_Create() :
			SCommand_Upload(CMD_TEXTURE_CREATE) {}

		// texture information
		int m_Slot;

		size_t m_Width;
		size_t m_Height;
		int m_Flags;
		// 默认 RGBA。遮罩命令的标志明确区分 R 和 RA，文字图集另走专用命令。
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
		mutable const uint8_t *m_pBorrowed = nullptr;
		mutable SGraphicsUploadRelease m_Release;

		// 后端只在回调期间读取像素。离开时统一归还解码槽或释放常规上传的内存。
		template<typename TConsume>
		decltype(auto) ConsumePixels(TConsume &&Consume) const
		{
			auto Release = TakeGraphicsUploadRelease(m_Release);
			auto Owned = TakeGraphicsUpload(m_pData);
			const uint8_t *pBorrowed = std::exchange(m_pBorrowed, nullptr);
			return Consume(Owned ? Owned.get() : pBorrowed);
		}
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

		int m_Slot = -1;
		size_t m_Count = 0;
		size_t m_Bytes = 0;
		mutable uint8_t *m_pData = nullptr;

		CTextTextureUpload::SView View(const uint8_t *pOwned) const
		{
			return CTextTextureUpload::View(pOwned, m_Count, m_Bytes);
		}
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

	template<class T>
	bool AddCommandUnsafe(const T &Command)
	{
		// make sure that we don't do something stupid like ->AddCommand(&Cmd);
		(void)static_cast<const SCommand *>(&Command);

		if constexpr(std::is_same_v<T, SCommand_IndicesRequiredNumNotify>)
		{
			// 索引前缀与容量无关。只抬高本次未提交命令中首次扩容的目标，不移动绘制。
			if(m_pPendingIndices && Command.m_RequiredIndicesNum % 6 == 0)
			{
				m_pPendingIndices->m_RequiredIndicesNum = std::max(m_pPendingIndices->m_RequiredIndicesNum, Command.m_RequiredIndicesNum);
				return true;
			}
		}

		// 离屏开始后立即清屏，只需要一次附件加载。只看相邻命令，不跨绘制、上传或提交边界。
		if constexpr(std::is_same_v<T, SCommand_Clear>)
		{
			if(!Command.m_ForceClear && !m_RecordingBackdrop && m_pCmdBufferTail && m_pCmdBufferTail->m_Cmd == CMD_RENDER_TARGET_BEGIN)
			{
				static_cast<SCommand_RenderTarget_Begin *>(m_pCmdBufferTail)->m_ClearColor = Command.m_Color;
				return true;
			}
		}

		// allocate and copy the command into the buffer
		T *pCmd = (T *)m_CmdBuffer.Alloc(sizeof(*pCmd), alignof(T));
		if(!pCmd)
			return false;
		*pCmd = Command;
		pCmd->m_pNext = nullptr;

		if constexpr(std::is_same_v<T, SCommand_IndicesRequiredNumNotify>)
			m_pPendingIndices = pCmd->m_RequiredIndicesNum % 6 == 0 ? pCmd : nullptr;
		else if constexpr(std::is_same_v<T, SCommand_Signal> || std::is_same_v<T, SCommand_Swap> ||
				  std::is_same_v<T, SCommand_TrySwapAndReadPixel> || std::is_same_v<T, SCommand_TrySwapAndScreenshot> ||
				  std::is_same_v<T, SCommand_WindowCreateNtf> || std::is_same_v<T, SCommand_WindowDestroyNtf> ||
				  std::is_same_v<T, SCommand_VSync> || std::is_same_v<T, SCommand_MultiSampling> ||
				  std::is_same_v<T, SCommand_RenderTarget_Readback> || std::is_same_v<T, SCommand_RenderTarget_ReadbackFlush>)
			m_pPendingIndices = nullptr;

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

	// 命令与引用的数据属于同一缓冲。任一区域不足时不发布命令，不遗留已占用的数据。
	// Bind 只写入当前命令的指针；成功后调用方直接填充最终地址，提交前无需二次复制。
	template<typename T, typename F>
	bool TryRecord(T &Command, size_t Bytes, F &&Bind)
	{
		const unsigned Checkpoint = m_DataBuffer.DataUsed();
		constexpr bool IsStream = std::is_same_v<T, SCommand_Render> || std::is_same_v<T, SCommand_RenderTex3D> ||
					  std::is_same_v<T, SCommand_RenderTarget_Draw>;
		void *pData;
		if constexpr(IsStream)
			pData = m_DataBuffer.Alloc(Bytes, alignof(std::remove_pointer_t<decltype(Command.m_pVertices)>));
		else if constexpr(std::is_same_v<T, SCommand_RenderProceduralEntityBatch> || std::is_same_v<T, SCommand_RenderProceduralRing>)
			pData = m_DataBuffer.Alloc(Bytes, alignof(typename T::SInstance));
		else
			pData = AllocData(Bytes);
		if(!pData)
			return false;
		Bind(pData);
		if constexpr(IsStream)
		{
			if(TryPublishVertices(Command))
				return true;
		}
		else if(AddCommandUnsafe(Command))
			return true;
		m_DataBuffer.Rewind(Checkpoint);
		return false;
	}

	// 普通层、重复纹理层和边框都沿用原有范围顺序。只有长表才占用数据区。
	// 返回成功接纳的前缀长度，失败时不留下指向上一提交区的地址。
	size_t TryRecordTileRanges(SCommand_RenderTileLayer Command, char *const *ppOffsets, const unsigned *pCounts, size_t Count)
	{
		if(!Count || !ppOffsets || !pCounts)
			return 0;
		using T = SCommand_RenderTileLayer;
		constexpr size_t RowBytes = sizeof(const void *) + sizeof(unsigned);
		const size_t Capacity = std::max(T::INLINE_RANGES, m_DataBuffer.DataSize() / RowBytes);
		const size_t Rows = std::min(Count, Capacity);
		Command.m_IndicesDrawNum = static_cast<unsigned>(Rows);
		if(Rows <= T::INLINE_RANGES)
		{
			Command.m_Short = {};
			std::copy_n(ppOffsets, Rows, Command.m_Short.m_apOffsets);
			std::copy_n(pCounts, Rows, Command.m_Short.m_aCounts);
			if(!AddCommandUnsafe(Command))
				return 0;
		}
		else
		{
			const void **ppStored = nullptr;
			unsigned *pStoredCounts = nullptr;
			if(!TryRecord(Command, Rows * RowBytes, [&](void *pData) {
				   ppStored = static_cast<const void **>(pData);
				   pStoredCounts = reinterpret_cast<unsigned *>(ppStored + Rows);
				   Command.m_Long = {ppStored, pStoredCounts};
			   }))
				return 0;
			std::copy_n(ppOffsets, Rows, ppStored);
			std::copy_n(pCounts, Rows, pStoredCounts);
		}
		AddRenderCalls(Rows);
		return Rows;
	}

	void BeginBackdropCommands(EBackendType CopyBackend = BACKEND_TYPE_AUTO, ivec2 CopySize = ivec2(0, 0), bool TemporaryCopy = false)
	{
		// 新的背景源即将覆盖旧输出。先按旧消费者完成上一条链，避免混用两次采样区域。
		DiscardUnusedBackdrop(true);
		m_pBackdropBefore = m_pCmdBufferTail;
		m_LayerCopy = {};
		const bool TopLeft = CopyBackend == BACKEND_TYPE_VULKAN || CopyBackend == BACKEND_TYPE_METAL;
		if((TopLeft || CopyBackend == BACKEND_TYPE_OPENGL || CopyBackend == BACKEND_TYPE_OPENGL_ES) && CopySize.x > 0 && CopySize.y > 0)
		{
			if(TemporaryCopy)
				m_LayerCopy = {nullptr, CopySize, TopLeft, nullptr, m_RenderCallCount};
			else if(m_pBackdropBefore && m_pBackdropBefore->m_Cmd == CMD_RENDER_TARGET_BEGIN)
				m_LayerCopy = {static_cast<SCommand_RenderTarget_Begin *>(m_pBackdropBefore), CopySize, TopLeft};
		}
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
		SCommand *pFirst = m_pBackdropBefore ? m_pBackdropBefore->m_pNext : Head();
		if(m_LayerCopy.m_Size.x > 0)
		{
			// 只接受一次完整的 Begin/Draw/End。外部通道仍有其他所有者，不能撤销它的复制。
			const bool Temporary = !m_LayerCopy.m_pBegin;
			if(Temporary)
			{
				if(!pFirst || pFirst->m_Cmd != CMD_RENDER_TARGET_BEGIN)
					return;
				m_LayerCopy.m_pBegin = static_cast<SCommand_RenderTarget_Begin *>(pFirst);
			}
			const auto *pDraw = m_LayerCopy.m_pBegin->m_pNext;
			if(!pDraw || pDraw->m_Cmd != CMD_RENDER_TARGET_DRAW || !pDraw->m_pNext || pDraw->m_pNext->m_Cmd != CMD_RENDER_TARGET_END)
				return;
			if(Temporary)
			{
				m_LayerCopy.m_pOwnedEnd = pDraw->m_pNext;
				m_LayerCopy.m_RenderCalls = m_RenderCallCount - m_LayerCopy.m_RenderCalls;
			}
			else
				m_pBackdropBefore = pDraw->m_pNext;
			pFirst = pDraw->m_pNext->m_pNext;
		}
		size_t Count = 0;
		SCommand_RenderTarget_GaussianBlurPass *pFinal = nullptr;
		for(SCommand *pCmd = pFirst; pCmd; pCmd = pCmd->m_pNext)
		{
			if(pCmd->m_Cmd == CMD_RENDER_TARGET_GAUSSIAN_BLUR_PASS)
				pFinal = static_cast<SCommand_RenderTarget_GaussianBlurPass *>(pCmd);
			// 创建、销毁及顺带刷出的世界绘制有独立副作用，整段保留。
			if(pCmd->m_Cmd != CMD_RENDER_TARGET_CAPTURE_BACKBUFFER && pCmd->m_Cmd != CMD_RENDER_TARGET_BEGIN &&
				pCmd->m_Cmd != CMD_RENDER_TARGET_GAUSSIAN_BLUR_PASS && pCmd->m_Cmd != CMD_RENDER_TARGET_END)
				return;
			++Count;
		}
		if(Count || m_LayerCopy.m_pOwnedEnd)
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
		if(m_pFinalBackdropPass && !m_BackdropRegions.Add(Region))
			m_pFinalBackdropPass = nullptr;
	}

	void DiscardUnusedBackdrop(bool ClipPyramid = false)
	{
		// 提交前才能收齐本帧的采样范围。中途提前提交的命令始终保留全图。
		if(m_pFinalBackdropPass && m_BackdropRegions.m_Count > 0)
		{
			m_pFinalBackdropPass->m_Regions = m_BackdropRegions;
			if(ClipPyramid)
				ClipBackdropInputs();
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
		if(m_LayerCopy.m_pOwnedEnd)
		{
			m_CommandCount -= 3;
			m_RenderCallCount -= m_LayerCopy.m_RenderCalls;
		}
		m_pBackdropLast = nullptr;
	}

	const SCommand *Head() const { return m_pCmdBufferHead; }
	SCommand *Head() { return m_pCmdBufferHead; }

	SCommand_RenderQuadContainerEx *PreviousSprite(const SCommand_RenderQuadContainerEx &Command, bool Material = false);
	bool ExtendMaterialGrid(SCommand_RenderQuadContainerEx::SBatch &Batch, unsigned Extra, unsigned Capacity);
	bool ExtendSpriteBatch(SCommand_RenderQuadContainerEx::SBatch &Batch, unsigned Count, bool ExplicitUv);
	bool AppendSprite(SCommand_RenderQuadContainerEx &Previous, const SCommand_RenderQuadContainerEx &Command,
		const SVertex *pPrevious, const SVertex *pCurrent, unsigned MaxTextures);

	template<typename T>
	T::SInstance *AppendInstances(const T &Command)
	{
		static_assert(std::is_same_v<T, SCommand_RenderProceduralRing> || std::is_same_v<T, SCommand_RenderProceduralEntityBatch> ||
			      std::is_same_v<T, SCommand_RenderRoundedRectSdf>);
		using SInstance = T::SInstance;
		if(m_RecordingBackdrop || Command.m_Cmd != T::COMMAND || !m_pCmdBufferTail || m_pCmdBufferTail->m_Cmd != T::COMMAND)
			return nullptr;
		auto &Previous = *static_cast<T *>(m_pCmdBufferTail);
		if(!Previous.m_pInstances || !Previous.m_Count || Previous.m_Count >= T::MAX_INSTANCES ||
			!Command.m_Count || Command.m_Count > T::MAX_INSTANCES - Previous.m_Count || !Previous.m_State.SameRenderState(Command.m_State))
			return nullptr;
		if constexpr(std::is_same_v<T, SCommand_RenderProceduralEntityBatch>)
		{
			// 只合并着色器收到的参数逐位相同的批次，包括浮点数的符号位。
			static_assert(sizeof(Command.m_Params) == 15 * 4 * sizeof(float));
			const auto PreviousBytes = std::as_bytes(std::span{&Previous.m_Params, 1});
			const auto CurrentBytes = std::as_bytes(std::span{&Command.m_Params, 1});
			if(Previous.m_CacheKey || Command.m_CacheKey || std::memcmp(PreviousBytes.data(), CurrentBytes.data(), CurrentBytes.size()) != 0)
				return nullptr;
		}
		if constexpr(std::is_same_v<T, SCommand_RenderRoundedRectSdf>)
		{
			// 图片丢失时纹理槽也可能是 -1，不能把带纹理的请求降成纯色填充。
			if(Previous.m_Textured != Command.m_Textured)
				return nullptr;
		}
		auto *pEnd = Previous.m_pInstances + Previous.m_Count;
		if(reinterpret_cast<unsigned char *>(pEnd) != m_DataBuffer.DataPtr() + m_DataBuffer.DataUsed() ||
			!m_DataBuffer.Alloc(Command.m_Count * sizeof(SInstance), alignof(SInstance)))
			return nullptr;
		Previous.m_Count += Command.m_Count;
		return pEnd;
	}

	// 命令头是平凡拷贝，几何所有权随整个命令缓冲归还。入队失败时不得遗留借用。
	bool TryRecordSurface(SCommand_RenderProceduralEntityBatch Command, const IGraphics::CProceduralEntitySurface &Surface)
	{
		if(!Surface.Key() || Surface.Instances().size() > SCommand_RenderProceduralEntityBatch::MAX_INSTANCES)
			return false;
		try
		{
			m_vSurfacePins.emplace_back(Surface.m_pInstances);
		}
		catch(const std::bad_alloc &)
		{
			return false;
		}
		Command.m_CacheKey = Surface.Key();
		Command.m_Count = static_cast<unsigned>(Surface.Instances().size());
		Command.m_pInstances = Surface.m_pInstances->data();
		if(!AddCommandUnsafe(Command))
		{
			m_vSurfacePins.pop_back();
			return false;
		}
		AddRenderCalls(1);
		return true;
	}

	template<typename TGlyph>
	TGlyph *AppendTextStream(const SCommand_RenderText &Command, TGlyph *SCommand_RenderText::*pStream)
	{
		using SText = SCommand_RenderText;
		if(m_RecordingBackdrop || !m_pCmdBufferTail || m_pCmdBufferTail->m_Cmd != CMD_RENDER_TEXT)
			return nullptr;
		auto &Prev = *static_cast<SText *>(m_pCmdBufferTail);
		constexpr unsigned Max = std::is_same_v<TGlyph, STextCharQuad> ? SText::MAX_FREEFORM : SText::MAX_GLYPHS;
		auto *pData = Prev.*pStream;
		if(!pData || Prev.m_DrawNum + Command.m_DrawNum > static_cast<int>(Max * 6) ||
			Prev.m_TextureSize != Command.m_TextureSize || Prev.m_TextTextureIndex != Command.m_TextTextureIndex ||
			Prev.m_TextOutlineTextureIndex != Command.m_TextOutlineTextureIndex || Prev.m_TextColor != Command.m_TextColor ||
			Prev.m_TextOutlineColor != Command.m_TextOutlineColor || !Prev.m_State.SameRenderState(Command.m_State))
			return nullptr;
		auto *pEnd = pData + Prev.m_DrawNum / 6;
		if(reinterpret_cast<unsigned char *>(pEnd) != m_DataBuffer.DataPtr() + m_DataBuffer.DataUsed() ||
			!m_DataBuffer.Alloc(sizeof(TGlyph) * (Command.m_DrawNum / 6), alignof(TGlyph)))
			return nullptr;
		Prev.m_DrawNum += Command.m_DrawNum;
		return pEnd;
	}

	bool TryMergeTextOutline(const SCommand_RenderText &Command)
	{
		if(!m_pCmdBufferTail || m_pCmdBufferTail->m_Cmd != CMD_RENDER_TEXT || m_RecordingBackdrop)
			return false;
		auto &Previous = *static_cast<SCommand_RenderText *>(m_pCmdBufferTail);
		if(Previous.m_BodyAfterOutlines || Previous.m_ExplicitOutlines || Previous.m_pOutlineGroups || !Command.MayDiscardTransparent() || Command.HasOutlines() || Command.Streamed() || Previous.Streamed() || Command.m_TextColor.a != 0.f || Previous.m_TextColor.a != 0.f ||
			Previous.m_OutlineCount >= SCommand_RenderText::MAX_OUTLINES ||
			Previous.m_BufferContainerIndex != Command.m_BufferContainerIndex || Previous.m_DrawNum != Command.m_DrawNum ||
			Previous.m_TextureSize != Command.m_TextureSize || Previous.m_TextTextureIndex != Command.m_TextTextureIndex ||
			Previous.m_TextOutlineTextureIndex != Command.m_TextOutlineTextureIndex)
			return false;
		const auto &A = Previous.m_State;
		const auto &B = Command.m_State;
		if(A.m_Texture != B.m_Texture || A.m_BlendMode != B.m_BlendMode || A.m_WrapMode != B.m_WrapMode ||
			A.m_ClipEnable != B.m_ClipEnable || A.m_ClipX != B.m_ClipX || A.m_ClipY != B.m_ClipY ||
			A.m_ClipW != B.m_ClipW || A.m_ClipH != B.m_ClipH)
			return false;

		// 保留每层独立对齐后的投影和浮点颜色，按提交顺序混合，绝不跨资源操作。
		using SOutline = SCommand_RenderText::SOutline;
		if(!Previous.m_pOutlines)
		{
			if(Previous.m_OutlineCount)
				return false;
			// 先只占两层。后续层必须紧接同一段帧内存，容量不足时原命令保持完好。
			Previous.m_pOutlines = static_cast<SOutline *>(m_DataBuffer.Alloc(2 * sizeof(SOutline), alignof(SOutline)));
			if(!Previous.m_pOutlines)
				return false;
			Previous.m_pOutlines[Previous.m_OutlineCount++] = {A.ScreenTransform(), Previous.m_TextOutlineColor};
		}
		else
		{
			const auto *pEnd = Previous.m_pOutlines + Previous.m_OutlineCount;
			if(reinterpret_cast<const unsigned char *>(pEnd) != m_DataBuffer.DataPtr() + m_DataBuffer.DataUsed() ||
				!m_DataBuffer.Alloc(sizeof(SOutline), alignof(SOutline)))
				return false;
		}
		Previous.m_pOutlines[Previous.m_OutlineCount++] = {B.ScreenTransform(), Command.m_TextOutlineColor};
		return true;
	}

	bool TryMergeColoredSprites(const SCommand_RenderQuadContainerAsSpriteMultiple &Command, const IGraphics::SRenderSpriteInfo *pSprites)
	{
		using SBatch = SCommand_RenderQuadContainerAsSpriteMultiple;
		using SInstance = SBatch::SColoredSprite;
		if(!m_pCmdBufferTail || m_pCmdBufferTail->m_Cmd != CMD_RENDER_QUAD_CONTAINER_SPRITE_MULTIPLE || m_RecordingBackdrop ||
			!pSprites || !Command.m_DrawCount || Command.m_pColoredSprites || Command.m_State.m_Texture < 0)
			return false;
		auto &Previous = *static_cast<SBatch *>(m_pCmdBufferTail);
		if(!Previous.m_DrawCount || Previous.m_DrawCount >= SBatch::MAX_COLORED_SPRITES ||
			Command.m_DrawCount > SBatch::MAX_COLORED_SPRITES - Previous.m_DrawCount ||
			Previous.m_BufferContainerIndex != Command.m_BufferContainerIndex || Previous.m_pOffset != Command.m_pOffset ||
			Previous.m_DrawNum != Command.m_DrawNum || Previous.m_Center != Command.m_Center ||
			!Previous.m_State.SameRenderState(Command.m_State))
			return false;

		// 首次遇到不同颜色才转换；同色单批继续使用原来的紧凑布局。
		const bool Convert = Previous.m_pColoredSprites == nullptr;
		if(Convert && (!Previous.m_pRenderInfo || Previous.m_VertexColor == Command.m_VertexColor))
			return false;
		if(!Convert)
		{
			const auto *pEnd = reinterpret_cast<const unsigned char *>(Previous.m_pColoredSprites) + Previous.m_DrawCount * sizeof(SInstance);
			if(pEnd != m_DataBuffer.DataPtr() + m_DataBuffer.DataUsed())
				return false;
		}

		// 每次只为新实例扩展末尾。空间不足时保持原命令和计数不变，走普通提交路径。
		const unsigned CopyCount = Convert ? Previous.m_DrawCount : 0;
		auto *pWrite = static_cast<SInstance *>(m_DataBuffer.Alloc((CopyCount + Command.m_DrawCount) * sizeof(SInstance), alignof(SInstance)));
		if(!pWrite)
			return false;
		if(Convert)
		{
			Previous.m_pColoredSprites = pWrite;
			for(unsigned i = 0; i < CopyCount; ++i)
				*pWrite++ = {Previous.m_pRenderInfo[i], Previous.m_VertexColor};
			Previous.m_pRenderInfo = nullptr;
		}
		for(unsigned i = 0; i < Command.m_DrawCount; ++i)
			*pWrite++ = {pSprites[i], Command.m_VertexColor};
		Previous.m_DrawCount += Command.m_DrawCount;
		return true;
	}

	template<typename T>
	bool TryMergeRenderCommand(const T &Command)
	{
		static_assert(std::is_same_v<T, SCommand_Render> || std::is_same_v<T, SCommand_RenderTex3D> ||
			      std::is_same_v<T, SCommand_RenderTarget_Draw>);
		constexpr auto Id = std::is_same_v<T, SCommand_Render>      ? CMD_RENDER :
				    std::is_same_v<T, SCommand_RenderTex3D> ? CMD_RENDER_TEX3D :
									      CMD_RENDER_TARGET_DRAW;
		if(m_RecordingBackdrop || Command.m_Cmd != Id || !m_pCmdBufferTail || m_pCmdBufferTail->m_Cmd != Id)
			return false;
		auto &Previous = *static_cast<T *>(m_pCmdBufferTail);
		const void *pFirst = Previous.m_pVertices;
		const void *pNext = Command.m_pVertices;
		size_t VertexSize = sizeof(*Command.m_pVertices);
		if constexpr(std::is_same_v<T, SCommand_Render>)
		{
			if(Previous.m_pSolid || Command.m_pSolid)
			{
				pFirst = Previous.m_pSolid;
				pNext = Command.m_pSolid;
				VertexSize = sizeof(GL_SSolidVertex);
			}
		}
		if(Previous.m_PrimType != Command.m_PrimType || !pFirst || !pNext ||
			Previous.m_PrimCount == 0 || Command.m_PrimCount == 0)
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
		if(Previous.m_PrimCount > MaxPrimitives || Command.m_PrimCount > MaxPrimitives - Previous.m_PrimCount ||
			!Previous.m_State.SameRenderState(Command.m_State))
			return false;
		size_t FirstVertices = Previous.m_PrimCount * VerticesPerPrimitive;
		size_t NextVertices = Command.m_PrimCount * VerticesPerPrimitive;
		if constexpr(std::is_same_v<T, SCommand_RenderTarget_Draw>)
		{
			if(Command.m_TargetId < 0 || Previous.m_TargetId != Command.m_TargetId || Previous.m_DitherBand != Command.m_DitherBand ||
				Previous.m_Pattern != Command.m_Pattern)
				return false;
			if(Command.Indexed())
			{
				const auto &Layout = material::surface::Layout(Command.m_Pattern);
				if(Previous.m_PrimCount + Command.m_PrimCount > Layout.m_Quads * material::surface::MAX_BATCH)
					return false;
				FirstVertices = Previous.VertexCount();
				NextVertices = Command.VertexCount();
			}
		}
		// 只能扩展当前帧内存里实际相邻的两个区间。中间有填充、其他上传或已切换缓冲均不合并。
		const auto Offset = reinterpret_cast<uintptr_t>(pFirst) - reinterpret_cast<uintptr_t>(m_DataBuffer.DataPtr());
		if(Offset > m_DataBuffer.DataUsed() || (FirstVertices + NextVertices) * VertexSize > m_DataBuffer.DataUsed() - Offset ||
			m_DataBuffer.DataPtr() + Offset + FirstVertices * VertexSize != static_cast<const unsigned char *>(pNext))
			return false;
		Previous.m_PrimCount += Command.m_PrimCount;
		return true;
	}

	template<typename T>
	bool TryPublishVertices(const T &Command)
	{
		if(TryMergeRenderCommand(Command))
			return true;
		if(!AddCommandUnsafe(Command))
			return false;
		AddRenderCalls(1);
		return true;
	}

	bool TryMergeQuadContainer(const SCommand_RenderQuadContainer &Command);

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
				pUpload->m_pBorrowed = nullptr;
				ReleaseGraphicsUpload(pUpload->m_Release);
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
		m_vSurfacePins.clear();
		m_pCmdBufferHead = m_pCmdBufferTail = nullptr;
		m_pPendingIndices = nullptr;
		m_RecordingBackdrop = false;
		m_pBackdropBefore = m_pBackdropLast = nullptr;
		m_LayerCopy = {};
		m_pFinalBackdropPass = nullptr;
		m_CmdBuffer.Reset();
		m_DataBuffer.Reset();

		m_CommandCount = 0;
		m_RenderCallCount = 0;
		m_FramePresented = false;
		m_ContinuesOnOverlay = false;
		m_FrameDiagnostics = {};
	}

	void AddRenderCalls(size_t RenderCallCountToAdd)
	{
		m_RenderCallCount += RenderCallCountToAdd;
	}

private:
	void ClipBackdropLayerCopy(const SCommand_RenderTarget_GaussianBlurPass &First)
	{
		auto &Begin = *m_LayerCopy.m_pBegin;
		auto &Draw = *static_cast<SCommand_RenderTarget_Draw *>(Begin.m_pNext);
		const auto Size = m_LayerCopy.m_Size;
		if(Begin.m_TargetId != First.m_SourceTargetId || First.m_SourceSize != Size ||
			First.m_Mode != IGraphics::EBlurMode::DUAL || First.m_Pass != 0 || First.m_Upsample ||
			First.m_Radius < 1 || First.m_Radius > IGraphics::GAUSSIAN_BLUR_MAX_RADIUS ||
			First.m_DestinationSize.x >= Size.x || First.m_DestinationSize.y >= Size.y ||
			First.m_DestinationSize != ivec2(IGraphics::DualKawasePyramidDimension(Size.x, 0), IGraphics::DualKawasePyramidDimension(Size.y, 0)) ||
			Draw.m_TargetId < 0 || Draw.m_TargetId == Begin.m_TargetId || Draw.m_PrimCount != 1 || !Draw.m_pVertices || Draw.Indexed() ||
			Draw.m_State.m_ClipEnable || Draw.m_State.m_ScreenTL != vec2(0.f, 0.f) || Draw.m_State.m_ScreenBR != vec2(Size.x, Size.y))
			return;

		// 保持投影、顶点、混合与取样坐标不变。反推的是首级 Karis 的输入纹素，
		// 不把逻辑窗口尺寸、奇数分辨率或原图缩放比例代入这次像素裁剪。
		const auto Required = First.m_Regions.DualKawaseSource(Size, First.m_DestinationSize, false);
		if(Required.m_Count == 0)
			return;
		const SBackdropScissors Areas(Required, Size);
		if(!Areas.m_Count)
			return;
		const auto Bounds = Areas.Bounds();
		const auto Apply = [&](SCommand_RenderTarget_Draw &Part, const SBackdropScissors::SRect &Area) {
			auto &State = Part.m_State;
			State.m_ClipEnable = true;
			State.m_ClipX = Area.m_X0;
			State.m_ClipY = m_LayerCopy.m_TopLeft ? Size.y - Area.m_Y1 : Area.m_Y0;
			State.m_ClipW = Area.m_X1 - Area.m_X0;
			State.m_ClipH = Area.m_Y1 - Area.m_Y0;
		};

		// 分离面板共用四个顶点，按互不重叠的像素区间绘制，透明混合仍然只执行一次。
		// 命令区不足或交叉区域过碎时只裁外框，为帧尾交换命令预留空间。
		using TDraw = SCommand_RenderTarget_Draw;
		const size_t Extra = Areas.m_Count - 1;
		const size_t Bytes = Extra * sizeof(TDraw);
		const size_t Tail = sizeof(SCommand_Swap) + alignof(SCommand_Swap) + alignof(TDraw);
		unsigned char *pCopies = nullptr;
		if(Extra && Areas.m_Count <= SBackdropRegions::MAX_REGIONS && m_CmdBuffer.DataSize() - m_CmdBuffer.DataUsed() >= Bytes + Tail)
			pCopies = static_cast<unsigned char *>(m_CmdBuffer.Alloc(Bytes, alignof(TDraw)));
		if(!pCopies && Bounds.m_X0 == 0 && Bounds.m_Y0 == 0 && Bounds.m_X1 == Size.x && Bounds.m_Y1 == Size.y)
			return;

		Begin.m_FilterArea = Bounds;
		Begin.m_FilterSize = Size;
		Begin.m_ClipSpace = {Size.x, Size.y};
		if(!pCopies)
		{
			Apply(Draw, Bounds);
			return;
		}

		// 从后往前插入。每份副本继承上一条的后继，不改变后面滤镜和实际消费者的顺序。
		for(int i = Areas.m_Count - 1; i >= 1; --i)
		{
			auto *pPart = std::construct_at(reinterpret_cast<TDraw *>(pCopies + (i - 1) * sizeof(TDraw)), Draw);
			Apply(*pPart, Areas.m_aRects[i]);
			Draw.m_pNext = pPart;
		}
		Apply(Draw, Areas.m_aRects[0]);
		m_CommandCount += Extra;
		AddRenderCalls(Extra);
	}

	void ClipBackdropInputs()
	{
		// 从最终消费者反推每一层真正需要的像素。只接受同一提交里的完整线性依赖，
		// 有跨提交、尺寸不符或无关绘制时仍处理完整输入。
		using EMode = IGraphics::EBlurMode;
		constexpr int MaxPasses = 2 * IGraphics::DUAL_KAWASE_PYRAMID_MAX_LEVELS + 1;
		const auto *pBefore = m_LayerCopy.m_pOwnedEnd ? m_LayerCopy.m_pOwnedEnd : m_pBackdropBefore;
		SCommand *pCmd = pBefore ? pBefore->m_pNext : Head();
		if(!pCmd)
			return;
		// 已完成的离屏层从第一次滤镜开始追踪。交换链则还要反推出捕获的范围。
		auto *pCapture = pCmd->m_Cmd == CMD_RENDER_TARGET_CAPTURE_BACKBUFFER ?
					 static_cast<SCommand_RenderTarget_CaptureBackbuffer *>(pCmd) :
					 nullptr;
		const size_t Prefix = pCapture ? 1 : 0;
		if(m_BackdropCommands < Prefix + 3 || (m_BackdropCommands - Prefix) % 3 != 0 || m_BackdropCommands > Prefix + 3 * MaxPasses)
			return;
		const int NumPasses = static_cast<int>((m_BackdropCommands - Prefix) / 3);
		int Source = -1;
		if(pCapture)
		{
			Source = pCapture->m_TargetId;
			pCmd = pCmd->m_pNext;
		}
		std::array<SCommand_RenderTarget_Begin *, MaxPasses> apBegins;
		std::array<SCommand_RenderTarget_GaussianBlurPass *, MaxPasses> apPasses;
		for(int i = 0; i < NumPasses; ++i)
		{
			if(!pCmd || pCmd->m_Cmd != CMD_RENDER_TARGET_BEGIN)
				return;
			apBegins[i] = static_cast<SCommand_RenderTarget_Begin *>(pCmd);
			const int Destination = apBegins[i]->m_TargetId;
			pCmd = pCmd->m_pNext;
			if(!pCmd || pCmd->m_Cmd != CMD_RENDER_TARGET_GAUSSIAN_BLUR_PASS)
				return;
			auto *pPass = static_cast<SCommand_RenderTarget_GaussianBlurPass *>(pCmd);
			if(i == 0 && !pCapture)
				Source = pPass->m_SourceTargetId;
			if(Source < 0 || Destination < 0 || Source == Destination || pPass->m_SourceTargetId != Source ||
				pPass->m_SourceSize.x <= 0 || pPass->m_SourceSize.y <= 0 ||
				pPass->m_DestinationSize.x <= 0 || pPass->m_DestinationSize.y <= 0 ||
				(i > 0 && apPasses[i - 1]->m_DestinationSize != pPass->m_SourceSize))
				return;
			if(!pPass->KnownKernel() || (!IGraphics::UsesDualKawasePyramid(pPass->m_Mode) &&
							    (pPass->m_Radius <= 0 || pPass->m_Radius > IGraphics::GAUSSIAN_BLUR_MAX_RADIUS || pPass->m_SourceSize != pPass->m_DestinationSize)))
				return;
			apPasses[i] = pPass;
			Source = Destination;
			pCmd = pCmd->m_pNext;
			if(!pCmd || pCmd->m_Cmd != CMD_RENDER_TARGET_END)
				return;
			pCmd = pCmd->m_pNext;
		}

		for(int i = NumPasses - 1; i >= (pCapture ? 0 : 1); --i)
		{
			const auto &Pass = *apPasses[i];
			auto &Input = i == 0 ? pCapture->m_Regions : apPasses[i - 1]->m_Regions;
			if(IGraphics::UsesDualKawasePyramid(Pass.m_Mode))
				Input = Pass.m_Regions.DualKawaseSource(Pass.m_SourceSize, Pass.m_DestinationSize, Pass.m_Upsample);
			else
			{
				// 高斯核只向当前轴扩展。Kawase 两次四角采样的跨度分别为 1.5、2.5。
				const float Step = Pass.m_Pass == 0 ? 1.5f : 2.5f;
				const float Radius = static_cast<float>(Pass.m_Radius);
				const vec2 Pad = Pass.m_Mode == EMode::KAWASE ? vec2(Step, Step) :
										(Pass.m_Horizontal ? vec2(Radius, 0.f) : vec2(0.f, Radius));
				Input = Pass.m_Regions.SampledSource(Pass.m_SourceSize, Pass.m_DestinationSize, Pad);
			}
			if(Input.m_Count == 0)
				return;
		}

		if(!pCapture && m_LayerCopy.m_pBegin)
			ClipBackdropLayerCopy(*apPasses[0]);

		// 目标外的像素不被后续滤镜、回贴或整图消费者读取。保持原视口，标记附件实际需要的范围。
		for(int i = 0; i < NumPasses; ++i)
		{
			const auto &Pass = *apPasses[i];
			if(Pass.m_Regions.m_Count == 0)
				continue;
			auto Envelope = Pass.m_Regions.m_aRects[0];
			for(int j = 1; j < Pass.m_Regions.m_Count; ++j)
				Envelope = Envelope.Enclosing(Pass.m_Regions.m_aRects[j]);
			apBegins[i]->m_FilterSize = Pass.m_DestinationSize;
			apBegins[i]->m_FilterArea = Envelope.Scissor(Pass.m_DestinationSize.x, Pass.m_DestinationSize.y);
		}
	}

	std::vector<std::shared_ptr<const std::vector<IGraphics::SProceduralEntityInstance>>> m_vSurfacePins;
	SCommand *m_pCmdBufferHead;
	SCommand *m_pCmdBufferTail;
	SCommand_IndicesRequiredNumNotify *m_pPendingIndices = nullptr;
	struct SBackdropLayerCopy
	{
		SCommand_RenderTarget_Begin *m_pBegin = nullptr;
		ivec2 m_Size{0, 0};
		bool m_TopLeft = false;
		SCommand *m_pOwnedEnd = nullptr;
		size_t m_RenderCalls = 0;
	};
	SBackdropLayerCopy m_LayerCopy;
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
protected:
	CRenderTargetWriteState m_RenderTargetWrites;

public:
	uint64_t RenderTargetWriteRevision() const { return m_RenderTargetWrites.Revision(); }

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
	virtual unsigned MaterialGridVectors() const { return 0; }
	virtual unsigned MaterialTextureSlots() const { return 1; }
	virtual unsigned SpriteTextureSlots() const { return 0; }
	virtual bool HasColoredSprites() const { return false; }
	virtual bool HasTextOutlines() const { return false; }
	virtual bool HasMaskTextures() const { return false; }
	virtual bool HasSolidStream() const { return false; }
	virtual bool HasTextStream() const { return false; }
	virtual unsigned TextGridVectors() const { return 0; }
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

// 主线程只写当前槽。后端只借用上一批和它的同帧尾段，绝不排队下一帧。
// 截图、读回、缓冲溢出仍经串行提交。异常退出也先归还完成信号，再销毁请求。
class CFrameCommandStream
{
	std::array<std::unique_ptr<CCommandBuffer>, 2> m_apSlots;
	std::unique_ptr<CCommandBuffer> m_pEnd;
	CCommandBuffer *m_pWriter = nullptr;
	unsigned m_Current = 0;

public:
	bool Initialize(const IGraphicsBackend &Backend);
	void Release();
	bool BeginOverlay(IGraphicsBackend &Backend);
	void Submit(IGraphicsBackend &Backend, bool FrameEnd);
	void CompleteSubmittedReadbacks();
	CCommandBuffer *Current() const { return m_pWriter; }
};

// 背板能力由 UI 按需查询。计数保留在该接口中，读取换帧次数无需再做虚调用。
class CGraphics_Threaded : public IEngineGraphics, public IOptionalBackdrop // NOLINT(misc-multiple-inheritance)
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
	void IncludeHudVertices(const GL_SVertex *pVertices, size_t Count, float Rotation = 0.0f, vec2 Center = vec2(0, 0));
	void ApplyHudProjection(CCommandBuffer::SState &State) const;
	CCommandBuffer::SState m_RenderTargetSavedState;
	// 必须先置空：Init() 的重复初始化分支会用 nullptr 判断，未初始化垃圾指针会直接虚调用崩溃。
	IGraphicsBackend *m_pBackend = nullptr;
	bool m_GLTileBufferingEnabled;
	bool m_GLQuadBufferingEnabled;
	bool m_GLTextBufferingEnabled;
	bool m_GLQuadContainerBufferingEnabled;
	unsigned m_SpriteTextureSlots = 0;
	// 一次只保留一个硬件批次。筛掉不可见层后才分配命令内存和纹理槽。
	using TSpriteCommand = CCommandBuffer::SCommand_RenderQuadContainerEx;
	struct SPreparedLayer
	{
		int m_Texture;
		TSpriteCommand::SLayer m_Layer;
	};
	std::array<SPreparedLayer, TSpriteCommand::MAX_LAYERS> m_aPreparedLayers;
	enum class ESpriteCoverage
	{
		ORIGINAL,
		CLIPPED,
		HIDDEN,
	};
	ESpriteCoverage MeasureSpriteCoverage(std::span<const SPreparedLayer> Layers, const TSpriteCommand::SBatch &Layout,
		const CCommandBuffer::SState *pPrevious, CCommandBuffer::SState &State) const;
	void SubmitSpriteLayers(std::span<SPreparedLayer> Layers, const CCommandBuffer::SState &State);
	unsigned m_MaterialGridVectors = 0;
	unsigned m_MaterialTextureSlots = 1;
	bool m_ColoredSprites = false;
	bool m_TextOutlines = false;
	bool m_SolidStream = false;
	bool m_MaskTextures = false;
	bool m_TextStream = false;
	unsigned m_TextGridVectors = 0;
	void RefreshTextCapabilities();
	bool m_GLUses2DTextureArrays;
	bool m_GLHasTextureArraysSupport;
	bool m_GLUseTrianglesAsQuad;
	bool ExpandQuadVertices() const;
	bool m_GLRenderTargetsSupported;
	bool m_GLRenderTargetGaussianBlurSupported;
	bool m_GLBackbufferCaptureSupported;
	bool m_GLRenderTargetMSAASupported;
	// 离屏渲染目标的设备最大采样数（GL_MAX_SAMPLES / 交换链采样数），与窗口 FSAA 配置无关。
	int m_RenderTargetMaxSamples = 1;
	bool m_GLRenderTargetExternalPassRequiresSingleSample;
	uint32_t m_MultiSamplingCount;
	int m_PendingMultiSamplingCount;
	CRenderTargetHandle m_ActiveRenderTarget;
	uint64_t m_RenderTargetPass = 0;

	CFrameCommandStream m_FrameCommands;

	//
	class IStorage *m_pStorage;
	class IEngine *m_pEngine;

	int m_CurIndex = 0;

	// 立即图元在 Flush 时才确定投影、裁剪和混合状态。预先占用数据区并直接写入顶点，
	// 不提前发布命令。其他上传打断连续空间、帧切换或调用方保留顶点时退回本地暂存。
	template<typename TVertex>
	struct SImmediateVertices
	{
		TVertex m_aScratch[CCommandBuffer::MAX_VERTICES];
		TVertex *m_pFrame = nullptr;

		TVertex *Data() { return m_pFrame ? m_pFrame : m_aScratch; }

		void Detach(int Pending)
		{
			if(!m_pFrame)
				return;
			if(Pending)
				mem_copy(m_aScratch, m_pFrame, Pending * sizeof(TVertex));
			m_pFrame = nullptr;
		}

		TVertex *Prepare(CCommandBuffer *pBuffer, int Pending, int Count)
		{
			if(!pBuffer || (Pending && !m_pFrame))
				return m_aScratch;
			auto &Arena = pBuffer->m_DataBuffer;
			if(!Pending)
				m_pFrame = static_cast<TVertex *>(Arena.Alloc(Count * sizeof(TVertex), alignof(TVertex)));
			else if(reinterpret_cast<unsigned char *>(m_pFrame + Pending) != Arena.DataPtr() + Arena.DataUsed() ||
				!Arena.Alloc(Count * sizeof(TVertex), 1))
				Detach(Pending);
			return Data();
		}
	};
	SImmediateVertices<CCommandBuffer::SVertex> m_Vertices;
	SImmediateVertices<CCommandBuffer::SVertexTex3DStream> m_VerticesTex3D;
	int m_NumVertices;

	template<typename TCommand, typename TVertex>
	void FlushVerticesImpl(SImmediateVertices<TVertex> &Vertices, bool KeepVertices);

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
	material::CSurfaceMeshCache m_SurfaceMeshes;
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
	bool m_NonPositiveTextureLodBias = false;
	bool QueueTextureCreation(CCommandBuffer::SCommand_Texture_Create &Cmd);
	bool EmptySpriteTexture(int Id) const { return Id >= 0 && m_State.m_BlendMode == EBlendMode::ALPHA && m_TextureSlots.Coverage(Id).m_Empty; }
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
		size_t m_LayerPrefix = 0;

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

	void SubmitTileRanges(CCommandBuffer::SCommand_RenderTileLayer &Command, int Container, const ColorRGBA &Color, char *const *ppOffsets, const unsigned *pCounts, size_t Count);

	template<typename TTransform>
	void SubmitUnbufferedQuads(const SQuadContainer &Container, int Offset, int Count, bool ChangeWrapMode, TTransform Transform);

	template<typename TSprite>
	void SubmitSprites(int ContainerIndex, int QuadOffset, int DrawCount, const TSprite *pSprites);

	template<typename TName>
	void Rotate(const CCommandBuffer::SPoint &Center, TName *pPoints, size_t NumPoints)
	{
		const vec2 Direction = m_QuadRotationCache.Get(m_Rotation);
		const float Cos = Direction.x;
		const float Sin = Direction.y;
		for(size_t i = 0; i < NumPoints; i++)
		{
			const vec2 Offset = pPoints[i].m_Pos - Center;
			pPoints[i].m_Pos.x = Offset.x * Cos - Offset.y * Sin + Center.x;
			pPoints[i].m_Pos.y = Offset.x * Sin + Offset.y * Cos + Center.y;
		}
	}

	// 只提交旧缓冲。新命令被接纳前，上传像素、归还凭据和资源预留都仍归调用方。
	template<typename T>
	[[nodiscard]] bool TryAddCmd(const T &Cmd)
	{
		if(m_FrameCommands.Current()->AddCommandUnsafe(Cmd))
			return true;
		KickCommandBuffer();
		return m_FrameCommands.Current()->AddCommandUnsafe(Cmd);
	}

	template<typename T>
	void AddCmd(const T &Cmd)
	{
		const bool Added = TryAddCmd(Cmd);
		dbg_assert(Added, "graphics: command exceeds empty buffer: %s", typeid(T).name());
	}

	template<typename T, typename F>
	void RecordCmd(T &Cmd, size_t Bytes, F &&Bind)
	{
		if(m_FrameCommands.Current()->TryRecord(Cmd, Bytes, Bind))
			return;
		KickCommandBuffer();
		const bool Added = m_FrameCommands.Current()->TryRecord(Cmd, Bytes, Bind);
		dbg_assert(Added, "graphics: command exceeds empty buffer: %s (%" PRIzu " bytes)", typeid(T).name(), Bytes);
	}

	template<typename T, typename U>
	void AddCmdWithData(T &Cmd, U *&pTarget, size_t Bytes)
	{
		RecordCmd(Cmd, Bytes, [&](void *pData) { pTarget = static_cast<U *>(pData); });
	}

	template<typename T>
	T::SInstance *RecordInstances(T &Cmd)
	{
		static_assert(T::MAX_INSTANCES * sizeof(typename T::SInstance) <= CMD_BUFFER_DATA_BUFFER_SIZE);
		if(auto *pNext = m_FrameCommands.Current()->AppendInstances(Cmd))
			return pNext;
		AddCmdWithData(Cmd, Cmd.m_pInstances, Cmd.m_Count * sizeof(typename T::SInstance));
		m_FrameCommands.Current()->AddRenderCalls(1);
#if defined(CONF_PLATFORM_MACOS)
		if(m_MacosGraphicsDiagnosticsEnabled)
		{
			if constexpr(std::is_same_v<T, CCommandBuffer::SCommand_RenderProceduralRing>)
				m_RingCommandCount++;
			else if constexpr(std::is_same_v<T, CCommandBuffer::SCommand_RenderRoundedRectSdf>)
				m_RoundedRectSdfCommandCount++;
		}
#endif
		return Cmd.m_pInstances;
	}

	void QueueEntityInstances(const SProceduralEntityBatchParams &Params, std::span<const SProceduralEntityInstance> Instances, const CProceduralEntitySurface *pSurface);

	struct SMaterialInstance
	{
		vec4 *m_pData;
		float m_Selector;
	};
	SMaterialInstance BeginMaterialInstance(const SMaterialSamples &Samples, unsigned TrailSteps, const vec4 &Projection);
	void KickCommandBuffer(bool FrameEnd = false);
	template<typename T, typename F>
	void QueueBufferObject(int Index, size_t Size, void *pData, int Flags, CGraphicsUploadData<void> &Owned, F Accepted);
	void FlushPendingBufferObjectDeletes();
	void FlushPendingMesh3DDeletes();

	void AddBackEndWarningIfExists();

	void AdjustViewport(bool SendViewportChangeToBackend);

	CFramePixelSamples m_PixelSamples;
	CFramePixelRequest m_PendingSample;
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
	void LinesDrawSolid(std::span<const vec2> Points, std::span<const std::array<int, 2>> Edges, float PointRadius) override;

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

	uint64_t RenderTargetWriteRevision() const override { return m_pBackend ? m_pBackend->RenderTargetWriteRevision() : 0; }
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
	bool IsRenderTargetHandleAllocated(CRenderTargetHandle Target) const override { return m_RenderTargets.IsLive(Target.Id(), Target.Generation()); }
	CRenderTargetHandle CreateBlurIntermediate(int Width, int Height) override;
	CRenderTargetHandle CreateRenderTargetInternal(int Width, int Height, int SampleCount, bool WithDepth, bool BlurIntermediate = false);
	void DestroyRenderTarget(CRenderTargetHandle *pTarget) override;
	bool BeginRenderTarget(CRenderTargetHandle Target, ColorRGBA ClearColor) override;
	void TracyGpuMarker(const char *pName, bool Begin) override;
	void EndRenderTarget() override;
	void DrawRenderTarget(CRenderTargetHandle Target, const SRenderTargetDrawParams &Params) override;
	uint64_t BackdropTargetPass() const override { return m_ActiveRenderTarget.IsValid() ? m_RenderTargetPass : 0; }
	void BeginBackdropCommands(ivec2 TemporaryCopy = ivec2(0, 0)) override
	{
		if(m_pBackend && !m_ActiveRenderTarget.IsValid() && TemporaryCopy.x > 0 && TemporaryCopy.y > 0)
			m_FrameCommands.Current()->BeginBackdropCommands(m_pBackend->GetBackendType(), TemporaryCopy, true);
		else if(m_pBackend && m_ActiveRenderTarget.IsValid() && IsRenderTargetHandleAllocated(m_ActiveRenderTarget))
			m_FrameCommands.Current()->BeginBackdropCommands(m_pBackend->GetBackendType(), m_RenderTargets.Size(m_ActiveRenderTarget.Id()));
		else
			m_FrameCommands.Current()->BeginBackdropCommands();
	}
	void EndBackdropCommands() override { m_FrameCommands.Current()->EndBackdropCommands(); }
	void UseBackdropCommands() override { m_FrameCommands.Current()->UseBackdropCommands(); }
	void UseBackdropRegion(SBackdropRegion Region) override { m_FrameCommands.Current()->UseBackdropRegion(Region); }
	bool CaptureBackbufferToRenderTarget(CRenderTargetHandle Target) override;
	bool GaussianBlurRenderTarget(CRenderTargetHandle Source, const std::array<CRenderTargetHandle, DUAL_KAWASE_PYRAMID_MAX_LEVELS> &aTemporary, CRenderTargetHandle Destination, const SGaussianBlurParams &Params) override;
	bool KarisDownsampleRenderTarget(CRenderTargetHandle Source, CRenderTargetHandle Destination) override;
	bool DualBlurRenderTarget(CRenderTargetHandle Source, CRenderTargetHandle Downsample, CRenderTargetHandle DownsampleTemporary, CRenderTargetHandle DownsampleBlurred, CRenderTargetHandle Destination, const SGaussianBlurParams &Params) override;
	CRenderTargetReadbackHandle BeginRenderTargetReadback(CRenderTargetHandle Target) override;
	CRenderTargetReadbackHandle QueueRenderTargetReadback(CRenderTargetHandle Target, ivec2 Extent = ivec2(0, 0)) override;
	ERenderTargetReadbackState PollRenderTargetReadback(CRenderTargetReadbackHandle Handle) override;
	bool FlushRenderTargetReadback() override;
	bool ResolveRenderTargetReadback(CRenderTargetReadbackHandle *pHandle, CImageInfo &Image) override;
	void CancelRenderTargetReadback(CRenderTargetReadbackHandle *pHandle) override;
	bool ReadRenderTarget(CRenderTargetHandle Target, CImageInfo &Image) override;

	bool LoadTextTextures(size_t Width, size_t Height, CTextureHandle &TextTexture, CTextureHandle &TextOutlineTexture, uint8_t *pTextData, uint8_t *pTextOutlineData) override;
	bool UnloadTextTextures(CTextureHandle &TextTexture, CTextureHandle &TextOutlineTexture) override;
	bool UpdateTextTexture(CTextureHandle TextureId, CTextTextureUpload Upload) override;
	bool UpdateTexture(CTextureHandle TextureId, int x, int y, size_t Width, size_t Height, uint8_t *pData, bool IsMovedPointer) override;
	bool TryUpdateTextureBorrowed(CTextureHandle TextureId, int x, int y, size_t Width, size_t Height, std::span<const uint8_t> Pixels, SGraphicsUploadRelease &Release) override;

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
	template<EPrimitiveType Type, typename F>
	void WriteSolidPrimitives(size_t Total, F &&Write);
	template<typename TVertex, typename TItem>
	void DrawImmediateQuads(SImmediateVertices<TVertex> &Vertices, const TItem *pItems, size_t Count);

public:
	void QuadsDrawTL(const CQuadItem *pArray, int Num) override;

	void QuadsTex3DDrawTL(const CQuadItem *pArray, int Num) override;

	void QuadsDrawFreeform(const CFreeformItem *pArray, int Num) override;
	void TrianglesDrawSolid(std::span<const SSolidTriangleList> Lists) override;
	void QuadsDrawVertices(std::span<const TQuadVertices> Quads) override;
	void QuadsDrawSolid(std::span<const TSolidQuad> Quads) override;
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
	template<typename TSprite, typename FPack>
	void RecordSpriteLayers(std::span<const TSprite> Layers, CCommandBuffer::SState State, FPack &&Pack);
	void QuadsDrawMaterial(const SMaterialGrid &Grid) override;
	void QuadsDrawTrail(const SMaterialTrail &Trail) override;
	void RenderSpriteRects(std::span<const SSpriteRect> Rects) override;
	void RenderSpriteLayers(int ContainerIndex, std::span<const SSpriteLayer> Layers) override;
	void RenderQuadContainerAsSprite(int ContainerIndex, int QuadOffset, float X, float Y, float ScaleX = 1.f, float ScaleY = 1.f) override;
	bool IsColoredSpriteBufferingEnabled() const override;
	size_t TryRenderUnitSprites(std::span<const SRenderSpriteInfo> Sprites, std::span<const SUnitSpriteRun> Runs) override;
	void RenderQuadContainerAsColoredSprites(int ContainerIndex, int QuadOffset, int DrawCount, const SColoredSprite *pSprites) override;
	void RenderQuadContainerAsSpriteMultiple(int ContainerIndex, int QuadOffset, int DrawCount, SRenderSpriteInfo *pRenderInfo) override;

	// sprites
private:
	float RoundedRectAntialiasSize() const;
	void DrawRectExtAntialias(float x, float y, float w, float h, float r, int Corners, ColorRGBA Color, bool ResolveGeometry = true);
	void DrawRectExt4Antialias(float x, float y, float w, float h, float r, int Corners, ColorRGBA ColorTopLeft, ColorRGBA ColorTopRight, ColorRGBA ColorBottomLeft, ColorRGBA ColorBottomRight, bool ResolveGeometry = true);
	void AddRectExtAntialiasToContainer(int ContainerIndex, float x, float y, float w, float h, float r, int Corners, ColorRGBA Color);
	void SetColor4Raw(ColorRGBA TopLeft, ColorRGBA TopRight, ColorRGBA BottomLeft, ColorRGBA BottomRight);

	vec2 m_SpriteScale = vec2(-1.0f, -1.0f);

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

	void RenderTileLayer(int BufferContainerIndex, const ColorRGBA &Color, char **pOffsets, unsigned int *pIndicedVertexDrawNum, size_t NumIndicesOffset) override;
	void RenderRepeatedTileLayer(int BufferContainerIndex, const ColorRGBA &Color, char *const *ppOffsets, const unsigned *pCounts, size_t Count) override;
	void RenderBorderTiles(int BufferContainerIndex, const ColorRGBA &Color, char *pIndexBufferOffset, const vec2 &Offset, const vec2 &Scale, uint32_t DrawNum) override;
	void RenderQuadLayer(int BufferContainerIndex, SQuadRenderInfo *pQuadInfo, size_t QuadNum, int QuadOffset, bool Grouped = false) override;
	bool SupportsTextStream() const override { return m_TextStream; }
	bool RenderTextStream(std::span<const STextCharQuad> Quads, int TextureSize, CTextureHandle Fill, CTextureHandle Outline, const ColorRGBA &TextColor, const ColorRGBA &OutlineColor) override;
	unsigned TextGridVectors() const override;
	void RenderTextGrid(STextGridView Grid, int TextureSize, CTextureHandle Fill, CTextureHandle Outline, const ColorRGBA &Tint) override;
	bool SupportsTextOutlines() const override;
	bool RenderTextLayers(int BufferContainerIndex, int TextQuadNum, int TextureSize, CTextureHandle TextTexture, CTextureHandle TextOutlineTexture, std::span<const STextOutlineLayer> Layers, const STextBody &Body) override;
	void RenderText(int BufferContainerIndex, int TextQuadNum, int TextureSize, CTextureHandle TextTexture, CTextureHandle TextOutlineTexture, const ColorRGBA &TextColor, const ColorRGBA &TextOutlineColor) override;
	void RenderMediaIslandSdf(const IGraphics::SMediaIslandSdfParams &Params, CRenderTargetHandle Backdrop = CRenderTargetHandle()) override;
	void RenderRoundedRectSdf(const IGraphics::SRoundedRectSdfParams &Params) override;
	void DrawRoundedRectAntialias(float x, float y, float w, float h, float Radius, int Corners, const ColorRGBA &Color) override;
	void RenderProceduralRing(const IGraphics::SProceduralRingParams &Params) override;
	void RenderProceduralEntityBatch(const IGraphics::SProceduralEntityBatchParams &Params, std::span<const SProceduralEntityInstance> Instances) override;
	void RenderProceduralEntitySurface(const SProceduralEntityBatchParams &Params, const CProceduralEntitySurface &Surface) override;
	int CreateMesh3D(const GL_SVertex3D *pVertices, int NumVertices) override;
	void DeleteMesh3D(int MeshId) override;
	bool Begin3D(const IGraphics::S3DView &View) override;
	void DrawMesh3D(int MeshId, const IGraphics::S3DMeshDrawOptions &Options = IGraphics::S3DMeshDrawOptions()) override;
	void End3D() override;

	// modern GL functions
	int CreateBufferObject(size_t UploadDataSize, void *pUploadData, int CreateFlags, bool IsMovedPointer = false) override;
	void RecreateBufferObject(int BufferIndex, size_t UploadDataSize, void *pUploadData, int CreateFlags, bool IsMovedPointer = false) override;
	void DeleteBufferObject(int BufferIndex) override;

	int CreateBufferContainer(SBufferContainerInfo *pContainerInfo) override;
	// destroying all buffer objects means, that all referenced VBOs are destroyed automatically, so the user does not need to save references to them
	void DeleteBufferContainer(int &ContainerIndex, bool DestroyAllBO = true) override;
	int CreateBufferContainerInternal(int BufferObjectIndex, int Stride, std::span<const SBufferContainerInfo::SAttribute> Attributes);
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
	uint64_t RequestPixelSample(ivec2 Position) override;
	bool ReadPixelSample(uint64_t Ticket, ColorRGBA &Color) const override { return m_PixelSamples.Read(Ticket, Color); }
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
