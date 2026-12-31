/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */

#include <base/detect.h>
#include <base/log.h>
#include <base/math.h>
#include <base/system.h>

#include <engine/client/backend/graphics_backend_contract.h>
#include <engine/client/backend/vulkan/backend_vulkan.h>
#include <engine/client/graphics_buffer_pair.h>
#include <engine/client/plausible_sizes.h>
#include <engine/client/qm_tracy.h>
#include <engine/client/quad_container_render.h>
#include <engine/client/rounded_rect_geometry.h>
#include <engine/client/screenshot_path.h>
#include <engine/client/screenshot_save.h>
#include <engine/engine.h>
#include <engine/gfx/image_loader.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/shared/jobs.h>
#include <engine/storage.h>

#include <generated/data_types.h>

#include <game/client/QmUi/QmDitherBanding.h>
#include <game/client/components/qmclient/media_paths.h>
#include <game/client/components/qmclient/smoothness_probe.h>
#include <game/localization.h>

#ifndef BACKEND_NO_SDL
#include <SDL3/SDL_video.h>
#endif

#include <cinttypes>
#include <cmath>
#include <limits>
#include <new>
#include <stdexcept>
#include <thread>

#if defined(CONF_PLATFORM_MACOS)
#include <os/log.h>
#include <os/signpost.h>
#endif

#if defined(CONF_VIDEORECORDER)
#include <engine/shared/video.h>
#endif

#include "graphics_threaded.h"

class CSemaphore;

// 命令缓冲区已接管裸指针所有权；release 后由渲染线程释放，智能指针不再负责。
template<typename T, typename D>
void QmReleaseOwnershipToCommand(std::unique_ptr<T, D> &pOwned)
{
	[[maybe_unused]] T *const pRaw = pOwned.release();
}

static std::thread::id gs_MainThreadId;
static bool gs_MainThreadIdInitialized = false;
// 圆角段数上限（栈数组大小）与预计算表的上限保持同一来源，避免两侧不一致。
static constexpr int RECT_CORNER_SEGMENTS = CQmRoundedRectDirections::MAX_SEGMENTS;
static constexpr int DEFAULT_ROUNDED_RECT_SEGMENTS = 16;
static inline int RoundedRectSegmentCount()
{
	static_assert(DEFAULT_ROUNDED_RECT_SEGMENTS >= CQmRoundedRectDirections::MIN_SEGMENTS);
	static_assert(DEFAULT_ROUNDED_RECT_SEGMENTS <= RECT_CORNER_SEGMENTS);
	static_assert(DEFAULT_ROUNDED_RECT_SEGMENTS % 2 == 0);
	return DEFAULT_ROUNDED_RECT_SEGMENTS;
}
static constexpr float RECT_ANTIALIAS_PIXEL_SIZE = 1.25f;

#if defined(CONF_PLATFORM_MACOS)
static bool MacosGraphicsDiagnosticsEnabled()
{
	return g_Config.m_QmMacosGraphicsDiagnostics != 0;
}

static os_log_t MacosGraphicsSignpostLog()
{
	static os_log_t s_Log = os_log_create("org.ddnet.qmclient", "graphics");
	return s_Log;
}
#endif

static ColorRGBA CommandColorToColorRGBA(const CCommandBuffer::SColor &Color)
{
	return ColorRGBA(Color.r / 255.0f, Color.g / 255.0f, Color.b / 255.0f, Color.a / 255.0f);
}

static ColorRGBA ColorWithAlpha(ColorRGBA Color, float Alpha)
{
	Color.a = Alpha;
	return Color;
}

// 方向向量由 CQmRoundedRectDirections 按档位预计算，这里不再逐段算 cos/sin。
static IGraphics::CFreeformItem RoundedRectAntialiasSegment(float CenterX, float CenterY, float InnerRadius, float OuterRadius, const vec2 &DirectionStart, const vec2 &DirectionEnd, float XDirection, float YDirection)
{
	const float InnerStartX = CenterX + XDirection * DirectionStart.x * InnerRadius;
	const float InnerStartY = CenterY + YDirection * DirectionStart.y * InnerRadius;
	const float OuterStartX = CenterX + XDirection * DirectionStart.x * OuterRadius;
	const float OuterStartY = CenterY + YDirection * DirectionStart.y * OuterRadius;
	const float OuterEndX = CenterX + XDirection * DirectionEnd.x * OuterRadius;
	const float OuterEndY = CenterY + YDirection * DirectionEnd.y * OuterRadius;
	const float InnerEndX = CenterX + XDirection * DirectionEnd.x * InnerRadius;
	const float InnerEndY = CenterY + YDirection * DirectionEnd.y * InnerRadius;
	return IGraphics::CFreeformItem(InnerStartX, InnerStartY, OuterStartX, OuterStartY, OuterEndX, OuterEndY, InnerEndX, InnerEndY);
}

static void EnsureMainThreadIdInitialized()
{
	if(!gs_MainThreadIdInitialized)
	{
		gs_MainThreadId = std::this_thread::get_id();
		gs_MainThreadIdInitialized = true;
	}
}

static bool IsMainThread()
{
	return std::this_thread::get_id() == gs_MainThreadId;
}

static int LogicalWindowSizeFromViewport(int ViewportSize, float HiDPIScale)
{
	if(HiDPIScale > 0.0f)
		return std::max(round_to_int(ViewportSize / HiDPIScale), 1);
	return ViewportSize;
}

static bool CommandBufferCanFitCommands(CCommandBuffer &CommandBuffer, size_t FirstCommandSize, size_t SecondCommandSize)
{
	auto &Buffer = CommandBuffer.m_CmdBuffer;
	size_t Used = Buffer.DataUsed();
	for(const size_t CommandSize : {FirstCommandSize, SecondCommandSize})
	{
		size_t Offset = reinterpret_cast<uintptr_t>(Buffer.DataPtr() + Used) % alignof(std::max_align_t);
		if(Offset != 0)
			Offset = alignof(std::max_align_t) - Offset;
		if(Used + CommandSize + Offset > Buffer.DataSize())
			return false;
		Used += CommandSize + Offset;
	}
	return true;
}

static CVideoMode g_aFakeModes[] = {
	{8192, 4320, 8192, 4320, 0}, {7680, 4320, 7680, 4320, 0}, {5120, 2880, 5120, 2880, 0},
	{4096, 2160, 4096, 2160, 0}, {3840, 2160, 3840, 2160, 0}, {2560, 1440, 2560, 1440, 0},
	{2048, 1536, 2048, 1536, 0}, {1920, 2400, 1920, 2400, 0}, {1920, 1440, 1920, 1440, 0},
	{1920, 1200, 1920, 1200, 0}, {1920, 1080, 1920, 1080, 0}, {1856, 1392, 1856, 1392, 0},
	{1800, 1440, 1800, 1440, 0}, {1792, 1344, 1792, 1344, 0}, {1680, 1050, 1680, 1050, 0},
	{1600, 1200, 1600, 1200, 0}, {1600, 1000, 1600, 1000, 0}, {1440, 1050, 1440, 1050, 0},
	{1440, 900, 1440, 900, 0}, {1400, 1050, 1400, 1050, 0}, {1368, 768, 1368, 768, 0},
	{1280, 1024, 1280, 1024, 0}, {1280, 960, 1280, 960, 0}, {1280, 800, 1280, 800, 0},
	{1280, 768, 1280, 768, 0}, {1152, 864, 1152, 864, 0}, {1024, 768, 1024, 768, 0},
	{1024, 600, 1024, 600, 0}, {800, 600, 800, 600, 0}, {768, 576, 768, 576, 0},
	{720, 400, 720, 400, 0}, {640, 480, 640, 480, 0}, {400, 300, 400, 300, 0},
	{320, 240, 320, 240, 0}};

void CGraphics_Threaded::IncludeHudBounds(vec2 Min, vec2 Max)
{
	if(!m_pHudCapture || !m_pHudCapture->m_Measure)
		return;
	const CScreenRect Screen(m_State.m_ScreenTL, m_State.m_ScreenBR);
	if(!m_State.m_ClipEnable)
	{
		m_pHudCapture->Include(Screen, Min, Max);
		return;
	}
	const vec2 Size(ScreenWidth(), ScreenHeight());
	const vec2 Start(m_State.m_ClipX, ScreenHeight() - m_State.m_ClipY - m_State.m_ClipH);
	m_pHudCapture->Include(Screen, Min, Max, Start / Size, (Start + vec2(m_State.m_ClipW, m_State.m_ClipH)) / Size);
}

void CGraphics_Threaded::IncludeHudVertices(const GL_SVertex *pVertices, size_t Count, float Rotation, vec2 Center)
{
	SGraphicsHudCapture::SBounds Bounds;
	for(size_t i = 0; i < Count; ++i)
	{
		const auto &Vertex = pVertices[i];
		if(Vertex.m_Color.a)
			Bounds.Add(Rotation == 0.0f ? Vertex.m_Pos : Center + rotate(Vertex.m_Pos - Center, Rotation));
	}
	if(Bounds.m_Valid)
		IncludeHudBounds(Bounds.m_Min, Bounds.m_Max);
}

void CGraphics_Threaded::ApplyHudProjection(CCommandBuffer::SState &State) const
{
	// 仅变换发往后端的副本，文字缓存、组件读回的坐标以及下一次绘制不受影响。
	if(!m_pHudCapture->Transformed())
		return;
	const auto Screen = m_pHudCapture->Projection({State.m_ScreenTL, State.m_ScreenBR});
	State.m_ScreenTL = Screen.m_TopLeft;
	State.m_ScreenBR = Screen.m_BottomRight;
	if(State.m_ClipEnable)
	{
		const float Scale = m_pHudCapture->m_Scale;
		const vec2 Offset = m_pHudCapture->m_Offset * vec2(ScreenWidth(), ScreenHeight());
		const int Top = ScreenHeight() - State.m_ClipY - State.m_ClipH;
		const int X0 = std::clamp(round_to_int(State.m_ClipX * Scale + Offset.x), 0, ScreenWidth());
		const int X1 = std::clamp(round_to_int((State.m_ClipX + State.m_ClipW) * Scale + Offset.x), X0, ScreenWidth());
		const int Y0 = std::clamp(round_to_int(Top * Scale + Offset.y), 0, ScreenHeight());
		const int Y1 = std::clamp(round_to_int((Top + State.m_ClipH) * Scale + Offset.y), Y0, ScreenHeight());
		State.m_ClipX = X0;
		State.m_ClipY = ScreenHeight() - Y1;
		State.m_ClipW = X1 - X0;
		State.m_ClipH = Y1 - Y0;
	}
}

// 顶点写入与提交必须选用同一格式。后端自己用索引拆三角形时只写四角。
bool CGraphics_Threaded::ExpandQuadVertices() const
{
	return g_Config.m_GfxQuadAsTriangle && !m_GLUseTrianglesAsQuad;
}

template<typename TCommand, typename TVertex>
void CGraphics_Threaded::FlushVerticesImpl(SImmediateVertices<TVertex> &Vertices, bool KeepVertices)
{
	if(!m_NumVertices)
		return;
	const int Count = m_NumVertices;
	if(!KeepVertices)
		m_NumVertices = 0;

	if constexpr(std::is_same_v<TCommand, CCommandBuffer::SCommand_Render>)
	{
		if(m_Drawing == EDrawing::QUADS && !m_pHudCapture && EmptySpriteTexture(m_State.m_Texture))
		{
			// 调用方仍可换一张纹理重新绘制相同的顶点。
			Vertices.Detach(m_NumVertices);
			return;
		}
	}

	TCommand Cmd;
	if(m_Drawing == EDrawing::QUADS && !ExpandQuadVertices())
	{
		Cmd.m_PrimType = EPrimitiveType::QUADS;
		Cmd.m_PrimCount = Count / 4;
	}
	else if(m_Drawing == EDrawing::LINES)
	{
		Cmd.m_PrimType = EPrimitiveType::LINES;
		Cmd.m_PrimCount = Count / 2;
	}
	else if(m_Drawing == EDrawing::TRIANGLES || m_Drawing == EDrawing::QUADS)
	{
		Cmd.m_PrimType = EPrimitiveType::TRIANGLES;
		Cmd.m_PrimCount = Count / 3;
	}
	else
	{
		Vertices.Detach(m_NumVertices);
		return;
	}

	Cmd.m_State = m_State;
	if(m_pHudCapture)
	{
		ApplyHudProjection(Cmd.m_State);
		if constexpr(std::is_same_v<TVertex, CCommandBuffer::SVertex>)
		{
			if(MeasuringHud())
				IncludeHudVertices(Vertices.Data(), Count);
		}
	}

	if(Vertices.m_pFrame)
	{
		Cmd.m_pVertices = Vertices.m_pFrame;
		if(m_FrameCommands.Current()->TryPublishVertices(Cmd))
		{
			// 重染只改保留副本，不改已经排队的图元。
			Vertices.Detach(m_NumVertices);
			return;
		}
		// 数据区可能还有余量而命令区已满。切换缓冲前先取回尚未发布的顶点。
		Vertices.Detach(Count);
	}
	const size_t Bytes = Count * sizeof(TVertex);
	AddCmdWithData(Cmd, Cmd.m_pVertices, Bytes);
	mem_copy(Cmd.m_pVertices, Vertices.m_aScratch, Bytes);
}

void CGraphics_Threaded::FlushVertices(bool KeepVertices)
{
	FlushVerticesImpl<CCommandBuffer::SCommand_Render>(m_Vertices, KeepVertices);
}

void CGraphics_Threaded::FlushVerticesTex3D()
{
	FlushVerticesImpl<CCommandBuffer::SCommand_RenderTex3D>(m_VerticesTex3D, false);
}

CGraphics_Threaded::CGraphics_Threaded()
{
	EnsureMainThreadIdInitialized();

	m_State.m_ScreenTL.x = 0;
	m_State.m_ScreenTL.y = 0;
	m_State.m_ScreenBR.x = 0;
	m_State.m_ScreenBR.y = 0;
	m_State.m_ClipEnable = false;
	m_State.m_ClipX = 0;
	m_State.m_ClipY = 0;
	m_State.m_ClipW = 0;
	m_State.m_ClipH = 0;
	m_State.m_Texture = -1;
	m_State.m_BlendMode = EBlendMode::ALPHA;
	m_State.m_WrapMode = EWrapMode::REPEAT;

	m_pBackend = nullptr;

	m_NumVertices = 0;

	m_ScreenWidth = -1;
	m_ScreenHeight = -1;
	m_DrawableWidth = -1;
	m_DrawableHeight = -1;
	m_ScreenRefreshRate = -1;

	m_Rotation = 0;
	m_Drawing = EDrawing::NONE;

	m_TextureMemoryUsage = 0;
	m_GLRenderTargetsSupported = false;
	m_GLRenderTargetGaussianBlurSupported = false;
	m_GLBackbufferCaptureSupported = false;
	m_GLRenderTargetMSAASupported = false;
	m_RenderTargetMaxSamples = 1;
	m_ReadbackCompletionSignal = false;
	m_GLRenderTargetExternalPassRequiresSingleSample = false;
	m_MultiSamplingCount = 0;
	m_PendingMultiSamplingCount = -1;
	m_ActiveRenderTarget.Invalidate();

	m_RenderEnable = true;
	m_DoScreenshot = false;
}

void CGraphics_Threaded::ClipEnable(int x, int y, int w, int h)
{
	if(x < 0)
		w += x;
	if(y < 0)
		h += y;

	x = std::clamp(x, 0, ScreenWidth());
	y = std::clamp(y, 0, ScreenHeight());
	w = std::clamp(w, 0, ScreenWidth() - x);
	h = std::clamp(h, 0, ScreenHeight() - y);

	m_State.m_ClipEnable = true;
	m_State.m_ClipX = x;
	m_State.m_ClipY = ScreenHeight() - (y + h);
	m_State.m_ClipW = w;
	m_State.m_ClipH = h;
}

void CGraphics_Threaded::ClipDisable()
{
	m_State.m_ClipEnable = false;
}

void CGraphics_Threaded::BlendNone()
{
	m_State.m_BlendMode = EBlendMode::NONE;
}

void CGraphics_Threaded::BlendNormal()
{
	m_State.m_BlendMode = EBlendMode::ALPHA;
}

void CGraphics_Threaded::BlendAdditive()
{
	m_State.m_BlendMode = EBlendMode::ADDITIVE;
}

void CGraphics_Threaded::WrapNormal()
{
	m_State.m_WrapMode = EWrapMode::REPEAT;
}

void CGraphics_Threaded::WrapClamp()
{
	m_State.m_WrapMode = EWrapMode::CLAMP;
}

uint64_t CGraphics_Threaded::TextureMemoryUsage() const
{
	return m_pBackend->TextureMemoryUsage();
}

uint64_t CGraphics_Threaded::BufferMemoryUsage() const
{
	return m_pBackend->BufferMemoryUsage();
}

uint64_t CGraphics_Threaded::StreamedMemoryUsage() const
{
	return m_pBackend->StreamedMemoryUsage();
}

uint64_t CGraphics_Threaded::StagingMemoryUsage() const
{
	return m_pBackend->StagingMemoryUsage();
}

const TTwGraphicsGpuList &CGraphics_Threaded::GetGpus() const
{
	return m_pBackend->GetGpus();
}

void CGraphics_Threaded::MapScreen(float TopLeftX, float TopLeftY, float BottomRightX, float BottomRightY)
{
	// 注意：分块渲染不能靠这里平移投影。世界几何是「世界坐标 + 相机视图投影」
	// 直接画进目标的，MapScreen 只作用于屏幕空间（UI/文字），所以在分块帧里改
	// 这个矩形只会让界面错位，世界仍然按整幅相机视图重绘——四个块会各画一整幅。
	// 真正的分块必须驱动相机（见 qm_pose::TileView），同时解决文字按整幅逻辑
	// 尺寸光栅化与物理块目标之间的换算，否则文字会随块缩小。
	m_State.m_ScreenTL.x = TopLeftX;
	m_State.m_ScreenTL.y = TopLeftY;
	m_State.m_ScreenBR.x = BottomRightX;
	m_State.m_ScreenBR.y = BottomRightY;
}

void CGraphics_Threaded::GetScreen(float *pTopLeftX, float *pTopLeftY, float *pBottomRightX, float *pBottomRightY) const
{
	*pTopLeftX = m_State.m_ScreenTL.x;
	*pTopLeftY = m_State.m_ScreenTL.y;
	*pBottomRightX = m_State.m_ScreenBR.x;
	*pBottomRightY = m_State.m_ScreenBR.y;
}

void CGraphics_Threaded::LinesBegin()
{
	dbg_assert(m_Drawing == EDrawing::NONE, "called Graphics()->LinesBegin twice");
	m_Drawing = EDrawing::LINES;
	SetColor(ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f));
}

void CGraphics_Threaded::LinesEnd()
{
	dbg_assert(m_Drawing == EDrawing::LINES, "called Graphics()->LinesEnd without begin");
	FlushVertices();
	m_Drawing = EDrawing::NONE;
}

template<EPrimitiveType Type, typename F>
void CGraphics_Threaded::WriteSolidPrimitives(size_t Total, F &&Write)
{
	constexpr size_t PerPrimitive = Type == EPrimitiveType::LINES ? 2 : 3;
	static_assert(Type == EPrimitiveType::LINES || Type == EPrimitiveType::TRIANGLES);
	if(!Total)
		return;
	if(m_NumVertices)
		FlushVertices();

	// 线框和三角网格共用分段、投影与提交逻辑。直接写入最终命令，旧设备只补 UV。
	size_t Offset = 0;
	while(Offset < Total)
	{
		const size_t Count = std::min<size_t>(Total - Offset, CCommandBuffer::MAX_VERTICES / PerPrimitive);
		const size_t Vertices = Count * PerPrimitive;
		CCommandBuffer::SCommand_Render Cmd;
		Cmd.m_State = m_State;
		Cmd.m_PrimType = Type;
		Cmd.m_PrimCount = static_cast<unsigned>(Count);
		if(m_SolidStream && !m_pHudCapture)
		{
			AddCmdWithData(Cmd, Cmd.m_pSolid, Vertices * sizeof(*Cmd.m_pSolid));
			auto *pOut = Cmd.m_pSolid;
			Write(Offset, Count, [&](vec2 Point, GL_SColor Color) {
				*pOut++ = {Point, Color};
			});
			dbg_assert(pOut == Cmd.m_pSolid + Vertices, "solid geometry size mismatch");
		}
		else
		{
			if(m_pHudCapture)
				ApplyHudProjection(Cmd.m_State);
			AddCmdWithData(Cmd, Cmd.m_pVertices, Vertices * sizeof(*Cmd.m_pVertices));
			auto *pOut = Cmd.m_pVertices;
			Write(Offset, Count, [&](vec2 Point, GL_SColor Color) {
				*pOut++ = {Point, vec2(0, 0), Color};
			});
			dbg_assert(pOut == Cmd.m_pVertices + Vertices, "geometry size mismatch");
			if(m_pHudCapture && MeasuringHud())
				IncludeHudVertices(Cmd.m_pVertices, static_cast<int>(Vertices));
		}
		Offset += Count;
	}
}

void CGraphics_Threaded::LinesDrawSolid(std::span<const vec2> Points, std::span<const std::array<int, 2>> Edges, float PointRadius)
{
	dbg_assert(m_Drawing == EDrawing::LINES, "called Graphics()->LinesDrawSolid without begin");
	if(m_State.m_Texture >= 0 || std::any_of(Edges.begin(), Edges.end(), [&](const auto &Edge) {
		   return static_cast<size_t>(Edge[0]) >= Points.size() || static_cast<size_t>(Edge[1]) >= Points.size();
	   }))
	{
		IGraphics::LinesDrawSolid(Points, Edges, PointRadius);
		return;
	}

	const size_t Total = Edges.size() + (PointRadius > 0 ? Points.size() * 2 : 0);
	WriteSolidPrimitives<EPrimitiveType::LINES>(Total, [&](size_t First, size_t Count, auto Emit) {
		const size_t End = First + Count;
		size_t Index = First;
		for(; Index < std::min(End, Edges.size()); ++Index)
		{
			const auto &Edge = Edges[Index];
			Emit(Points[Edge[0]], m_aColor[0]);
			Emit(Points[Edge[1]], m_aColor[1]);
		}
		for(; Index < End; ++Index)
		{
			const size_t Mark = Index - Edges.size();
			const vec2 Point = Points[Mark / 2];
			const vec2 Axis = Mark % 2 ? vec2(0, PointRadius) : vec2(PointRadius, 0);
			Emit(Point - Axis, m_aColor[0]);
			Emit(Point + Axis, m_aColor[1]);
		}
	});
}

void CGraphics_Threaded::LinesDraw(const CLineItem *pArray, size_t Num)
{
	dbg_assert(m_Drawing == EDrawing::LINES, "called Graphics()->LinesDraw without begin");

	if(Num == 0 || pArray == nullptr)
		return;
	if(m_SolidStream && !m_pHudCapture && m_State.m_Texture < 0)
	{
		WriteSolidPrimitives<EPrimitiveType::LINES>(Num, [&](size_t Offset, size_t Count, auto Emit) {
			for(const auto &Line : std::span(pArray + Offset, Count))
			{
				Emit(vec2(Line.m_X0, Line.m_Y0), m_aColor[0]);
				Emit(vec2(Line.m_X1, Line.m_Y1), m_aColor[1]);
			}
		});
		return;
	}
	const auto Write = [&](size_t Offset, int Batch) {
		auto *pVertices = m_Vertices.Prepare(m_FrameCommands.Current(), m_NumVertices, Batch * 2);
		const CLineItem *pItems = pArray + Offset;
		size_t VertexIndex = m_NumVertices;
		for(int i = 0; i < Batch; ++i)
		{
			pVertices[VertexIndex].m_Pos.x = pItems[i].m_X0;
			pVertices[VertexIndex].m_Pos.y = pItems[i].m_Y0;
			pVertices[VertexIndex].m_Tex = m_aTexture[0];
			pVertices[VertexIndex].m_Color = m_aColor[0];
			++VertexIndex;

			pVertices[VertexIndex].m_Pos.x = pItems[i].m_X1;
			pVertices[VertexIndex].m_Pos.y = pItems[i].m_Y1;
			pVertices[VertexIndex].m_Tex = m_aTexture[1];
			pVertices[VertexIndex].m_Color = m_aColor[1];
			++VertexIndex;
		}

		CommitGraphicsVertices(2 * Batch, m_NumVertices, [&] { FlushVertices(); });
	};
	WriteGraphicsVertexBatches(Num, 2, m_NumVertices, Write, [&] { FlushVertices(); });
}

void CGraphics_Threaded::LinesBatchBegin(CLineItemBatch *pBatch)
{
	pBatch->m_NumItems = 0;
	LinesBegin();
}

void CGraphics_Threaded::LinesBatchEnd(CLineItemBatch *pBatch)
{
	if(pBatch->m_NumItems > 0)
	{
		LinesDraw(pBatch->m_aItems, pBatch->m_NumItems);
		pBatch->m_NumItems = 0;
	}
	LinesEnd();
}

void CGraphics_Threaded::LinesBatchDraw(CLineItemBatch *pBatch, const CLineItem *pArray, size_t Num)
{
	if(Num == 0 || pArray == nullptr || pBatch == nullptr || pBatch->m_NumItems > std::size(pBatch->m_aItems))
		return;
	if(Num >= std::size(pBatch->m_aItems) - pBatch->m_NumItems)
	{
		LinesDraw(pBatch->m_aItems, pBatch->m_NumItems);
		pBatch->m_NumItems = 0;
	}
	if(Num >= std::size(pBatch->m_aItems))
	{
		LinesDraw(pArray, Num);
		return;
	}
	std::copy(pArray, pArray + Num, pBatch->m_aItems + pBatch->m_NumItems);
	pBatch->m_NumItems += Num;
}

// 使现存的所有纹理句柄失效，并把全部槽位重新交回空闲链表。
// 图形设备重建时必须调用：此时旧的纹理对象已经随设备一起消失，
// 旧句柄绝不能再被当成有效句柄使用（否则会画出垃圾或触发断言）。
bool CGraphics_Threaded::BumpTextureHandleEpochAndResetSlots()
{
	// 设备重建会丢失引擎自己持有的占位纹理，通知流程负责重新创建。
	m_NullTexture.Invalidate();
	m_BlankTexture.Invalidate();
	return m_TextureSlots.Reset(CCommandBuffer::MAX_TEXTURES);
}

bool CGraphics_Threaded::IsTextureHandleAllocated(IGraphics::CTextureHandle TextureId) const
{
	return m_TextureSlots.IsAllocated(TextureId.Id(), TextureId.Generation());
}

void CGraphics_Threaded::FreeTextureIndex(CTextureHandle *pIndex)
{
	if(!pIndex->IsValid())
		return;

	if(!IsTextureHandleAllocated(*pIndex))
	{
		if(g_Config.m_Debug)
			log_trace("graphics/texture", "Ignoring stale texture handle %d during free.", pIndex->Id());
		pIndex->Invalidate();
		return;
	}

	m_TextureSlots.Release(pIndex->Id(), pIndex->Generation());
	pIndex->Invalidate();
}

void CGraphics_Threaded::UnloadTexture(CTextureHandle *pIndex)
{
	if(pIndex->IsNullTexture() || !pIndex->IsValid())
		return;

	// 越界的精灵共用透明占位纹理，单个素材只放弃自己的句柄。
	if(pIndex->Id() == m_BlankTexture.Id() && pIndex->Generation() == m_BlankTexture.Generation())
	{
		pIndex->Invalidate();
		return;
	}

	if(!IsTextureHandleAllocated(*pIndex))
	{
		if(g_Config.m_Debug)
			log_trace("graphics/texture", "Ignoring unload of stale texture handle %d.", pIndex->Id());
		pIndex->Invalidate();
		return;
	}

	CCommandBuffer::SCommand_Texture_Destroy Cmd;
	Cmd.m_Slot = pIndex->Id();
	AddCmd(Cmd);

	FreeTextureIndex(pIndex);
}

static bool GetSpriteImageRect(const CImageInfo &ImageInfo, const CDataSprite *pSprite, size_t &x, size_t &y, size_t &w, size_t &h, bool *pOutOfBounds = nullptr);

IGraphics::CTextureHandle CGraphics_Threaded::LoadSpriteTexture(const CImageInfo &FromImageInfo, const std::optional<CImageInfo> &FallbackImageInfo, const CDataSprite *pSprite)
{
	const char *pSpriteName = pSprite && pSprite->m_pName ? pSprite->m_pName : "(no name)";
	size_t x = 0;
	size_t y = 0;
	size_t w = 0;
	size_t h = 0;
	bool OutOfBounds = false;
	if(FromImageInfo.m_pData == nullptr || !GetSpriteImageRect(FromImageInfo, pSprite, x, y, w, h, &OutOfBounds))
	{
		if(OutOfBounds)
		{
			// 自定义图集比默认图集小（例如只做了部分区域的空白材质包）：
			// 越界的 sprite 按「未提供」处理，不再让整包被拒而静默回退官方默认图。
			if(FallbackImageInfo.has_value() && g_Config.m_QmBlankAssetFallback != 0)
			{
				log_warn("graphics/texture", "Sprite '%s' exceeds the %" PRIzu "x%" PRIzu " atlas, falling back to the default asset.", pSpriteName, FromImageInfo.m_Width, FromImageInfo.m_Height);
				return LoadSpriteTexture(FallbackImageInfo.value(), std::nullopt, pSprite);
			}
			log_warn("graphics/texture", "Sprite '%s' exceeds the %" PRIzu "x%" PRIzu " atlas, keeping it invisible.", pSpriteName, FromImageInfo.m_Width, FromImageInfo.m_Height);
			return m_BlankTexture;
		}
		log_error("graphics/texture", "Ignoring invalid sprite texture '%s'.", pSpriteName);
		return m_NullTexture;
	}

	// 检查不可见纹理（可能是过时的游戏资源，或用户故意留白的屏蔽材质）。
	// qm_blank_asset_fallback 开启时回退默认资源（官方行为）；
	// 关闭时保持不可见，让空白材质屏蔽雪花等粒子特效的意图生效。
	if(FallbackImageInfo.has_value() && g_Config.m_QmBlankAssetFallback != 0 && IsImageSubFullyTransparent(FromImageInfo, (int)x, (int)y, (int)w, (int)h))
	{
		log_warn("graphics", "Asset '%s' appears to be invisible, falling back to default", pSpriteName);
		return LoadSpriteTexture(FallbackImageInfo.value(), std::nullopt, pSprite);
	}

	CImageInfo SpriteInfo;
	if(!ExtractSpriteImage(FromImageInfo, pSprite, SpriteInfo))
		return m_NullTexture;
	return LoadTextureRawMove(SpriteInfo, 0, pSpriteName);
}

bool CGraphics_Threaded::IsImageSubFullyTransparent(const CImageInfo &FromImageInfo, int x, int y, int w, int h)
{
	if(x < 0 || y < 0 || w <= 0 || h <= 0)
		return false;
	// 判定逻辑复用 engine/gfx 的纯函数，保证与客户端侧的空白 sprite 回退使用同一套语义。
	return IsImageRectFullyTransparent(FromImageInfo, static_cast<size_t>(x), static_cast<size_t>(y), static_cast<size_t>(w), static_cast<size_t>(h));
}

bool CGraphics_Threaded::IsSpriteTextureFullyTransparent(const CImageInfo &FromImageInfo, const CDataSprite *pSprite)
{
	size_t x = 0;
	size_t y = 0;
	size_t w = 0;
	size_t h = 0;
	if(!GetSpriteImageRect(FromImageInfo, pSprite, x, y, w, h) ||
		x > (size_t)std::numeric_limits<int>::max() || y > (size_t)std::numeric_limits<int>::max() ||
		w > (size_t)std::numeric_limits<int>::max() || h > (size_t)std::numeric_limits<int>::max())
	{
		return false;
	}
	return IsImageSubFullyTransparent(FromImageInfo, (int)x, (int)y, (int)w, (int)h);
}

void CGraphics_Threaded::LoadTextureAddWarning(size_t Width, size_t Height, int Flags, const char *pTexName)
{
	if((Flags & IGraphics::TEXLOAD_TO_2D_ARRAY_TEXTURE) != 0 || (Flags & IGraphics::TEXLOAD_TO_3D_TEXTURE) != 0)
	{
		if(Width == 0 || (Width % 16) != 0 || Height == 0 || (Height % 16) != 0)
		{
			SWarning NewWarning;
			char aText[128];
			str_format(aText, sizeof(aText), "\"%s\"", pTexName ? pTexName : "(no name)");
			str_format(NewWarning.m_aWarningMsg, sizeof(NewWarning.m_aWarningMsg), Localize("The width of texture %s is not divisible by %d, or the height is not divisible by %d, which might cause visual bugs."), aText, 16, 16);
			AddWarning(NewWarning);
		}
	}
}

static int TextureMaskFlags(bool Supported, const CImageInfo &Image, int Flags)
{
	if(!Supported || (Flags & ~IGraphics::TEXLOAD_NO_MIPMAPS) != IGraphics::TEXLOAD_MASK)
		return 0;
	if(Image.m_Format == CImageInfo::FORMAT_R)
		return TextureFlag::ALPHA_MASK;
	if(Image.m_Format == CImageInfo::FORMAT_RA)
		return TextureFlag::GRAY_ALPHA_MASK;
	return 0;
}

static CCommandBuffer::SCommand_Texture_Create LoadTextureCreateCommand(int TextureId, size_t Width, size_t Height, int Flags, int MaskFlags)
{
	CCommandBuffer::SCommand_Texture_Create Cmd;
	Cmd.m_Slot = TextureId;
	Cmd.m_Width = Width;
	Cmd.m_Height = Height;

	Cmd.m_Flags = MaskFlags;
	if((Flags & IGraphics::TEXLOAD_TO_2D_ARRAY_TEXTURE) != 0)
		Cmd.m_Flags |= TextureFlag::TO_2D_ARRAY_TEXTURE;
	if((Flags & IGraphics::TEXLOAD_TO_3D_TEXTURE) != 0)
		Cmd.m_Flags |= TextureFlag::TO_3D_TEXTURE;
	if((Flags & IGraphics::TEXLOAD_NO_2D_TEXTURE) != 0)
		Cmd.m_Flags |= TextureFlag::NO_2D_TEXTURE;
	if((Flags & IGraphics::TEXLOAD_NO_MIPMAPS) != 0)
		Cmd.m_Flags |= TextureFlag::NO_MIPMAPS;

	return Cmd;
}

static bool TextureDimensionsFitBackend(size_t Width, size_t Height)
{
	// 渲染后端以 int 接收纹理尺寸。
	constexpr size_t MaxDimension = std::numeric_limits<int>::max();
	return Width > 0 && Width <= MaxDimension && Height > 0 && Height <= MaxDimension;
}

static bool TextureUploadDataSize(size_t Width, size_t Height, size_t PixelSize, size_t &DataSize)
{
	if(!TextureDimensionsFitBackend(Width, Height) || Width > std::numeric_limits<size_t>::max() / Height / PixelSize)
		return false;
	DataSize = Width * Height * PixelSize;
	return true;
}

static bool GetSpriteImageRect(const CImageInfo &ImageInfo, const CDataSprite *pSprite, size_t &x, size_t &y, size_t &w, size_t &h, bool *pOutOfBounds)
{
	if(pSprite == nullptr || pSprite->m_pSet == nullptr)
		return false;
	// 换算规则集中放在 engine/gfx 的纯函数里，客户端侧的单图资源空白回退复用同一实现。
	return ResolveSpritePixelRect(ImageInfo.m_Width, ImageInfo.m_Height,
		pSprite->m_pSet->m_Gridx, pSprite->m_pSet->m_Gridy,
		pSprite->m_X, pSprite->m_Y, pSprite->m_W, pSprite->m_H,
		x, y, w, h, pOutOfBounds);
}

bool CGraphics_Threaded::QueueTextureCreation(CCommandBuffer::SCommand_Texture_Create &Cmd)
{
	// 读取仍归调用方持有的像素。提交后，命令可能立即接管数据，后续仅保留边界。
	if(Cmd.m_pData && (m_SpriteTextureSlots || m_GLQuadContainerBufferingEnabled || m_MaterialGridVectors) &&
		!(Cmd.m_Flags & (TextureFlag::TO_2D_ARRAY_TEXTURE | TextureFlag::TO_3D_TEXTURE | TextureFlag::NO_2D_TEXTURE)) &&
		Cmd.m_Width <= STextureCoverage::MAX_DIMENSION && Cmd.m_Height <= STextureCoverage::MAX_DIMENSION)
	{
		const size_t Stride = Cmd.m_Flags & TextureFlag::ALPHA_MASK ? 1 : Cmd.m_Flags & TextureFlag::GRAY_ALPHA_MASK ? 2 :
															       4;
		const bool AllowBounds = m_SpriteTextureSlots && (m_NonPositiveTextureLodBias || (Cmd.m_Flags & TextureFlag::NO_MIPMAPS));
		const std::span<const uint8_t> Pixels{Cmd.m_pData, Cmd.m_Width * Cmd.m_Height * Stride};
		m_TextureSlots.SetCoverage(Cmd.m_Slot, STextureCoverage::Inspect(Pixels, Cmd.m_Width, Cmd.m_Height, Stride, AllowBounds));
	}
	return TryAddCmd(Cmd);
}

IGraphics::CTextureHandle CGraphics_Threaded::LoadTextureRaw(const CImageInfo &Image, int Flags, const char *pTexName)
{
	dbg_assert(IsMainThread(), "GPU texture upload must be called from main thread");

	if(!m_FrameCommands.Current())
		return {};
	LoadTextureAddWarning(Image.m_Width, Image.m_Height, Flags, pTexName);

	if(!TextureDimensionsFitBackend(Image.m_Width, Image.m_Height))
		return {};
	if(Image.m_pData == nullptr)
	{
		log_error("graphics", "Texture '%s' has no image data.", pTexName ? pTexName : "(no name)");
		return IGraphics::CTextureHandle();
	}

	if(TextureMaskFlags(m_MaskTextures, Image, Flags))
	{
		auto Copy = Image.DeepCopy();
		return LoadTextureRawMove(Copy, Flags, pTexName);
	}

	// Copy texture data and convert if necessary
	uint8_t *pTmpData = nullptr;
	const bool AlreadyRgba = ConvertToRgbaAlloc(pTmpData, Image);
	std::unique_ptr<uint8_t, decltype(&free)> pData(pTmpData, free);
	if(pTmpData == nullptr)
	{
		log_error("graphics", "Failed to allocate texture data for '%s'.", pTexName ? pTexName : "(no name)");
		return IGraphics::CTextureHandle();
	}
	if(!AlreadyRgba && !(Flags & TEXLOAD_MASK))
	{
		log_warn("graphics", "Converted image '%s' to RGBA, consider making its file format RGBA.", pTexName ? pTexName : "(no name)");
	}

	auto Slots = m_TextureSlots.Reserve<1>();
	if(!Slots.IsValid())
		return {};
	try
	{
		CCommandBuffer::SCommand_Texture_Create Cmd = LoadTextureCreateCommand(Slots.Id(), Image.m_Width, Image.m_Height, Flags, 0);
		Cmd.m_pData = pData.get();
		if(!QueueTextureCreation(Cmd))
			return {};
	}
	catch(const std::exception &Error)
	{
		log_error("graphics/texture", "Failed to queue texture upload: %s", Error.what());
		return {};
	}
	QmReleaseOwnershipToCommand(pData);
	Slots.Commit();
	return CreateTextureHandle(Slots.Id(), Slots.Generation());
}

IGraphics::CTextureHandle CGraphics_Threaded::LoadTextureRawMove(CImageInfo &Image, int Flags, const char *pTexName)
{
	dbg_assert(IsMainThread(), "GPU texture upload must be called from main thread");

	CImageInfo Source = std::move(Image);
	CGraphicsUploadData<uint8_t> pData(Source.m_pData);
	if(!m_FrameCommands.Current())
		return {};
	const int MaskFlags = TextureMaskFlags(m_MaskTextures, Source, Flags);
	if(!MaskFlags && Source.m_Format != CImageInfo::FORMAT_RGBA)
		return LoadTextureRaw(Source, Flags, pTexName);

	const size_t Width = Source.m_Width, Height = Source.m_Height;
	LoadTextureAddWarning(Width, Height, Flags, pTexName);
	size_t DataSize = 0;
	if(!TextureUploadDataSize(Width, Height, Source.PixelSize(), DataSize))
		return {};
	if(pData == nullptr)
	{
		log_error("graphics", "Texture '%s' has no image data.", pTexName ? pTexName : "(no name)");
		return {};
	}

	auto Slots = m_TextureSlots.Reserve<1>();
	if(!Slots.IsValid())
		return {};
	try
	{
		CCommandBuffer::SCommand_Texture_Create Cmd = LoadTextureCreateCommand(Slots.Id(), Width, Height, Flags, MaskFlags);
		Cmd.m_pData = pData.get();
		if(!QueueTextureCreation(Cmd))
			return {};
	}
	catch(const std::exception &Error)
	{
		log_error("graphics/texture", "Failed to queue texture upload: %s", Error.what());
		return {};
	}
	QmReleaseOwnershipToCommand(pData);
	Slots.Commit();
	return CreateTextureHandle(Slots.Id(), Slots.Generation());
}

bool CGraphics_Threaded::TryLoadTextureRawMoveOwned(CImageInfo &Image, int Flags, const char *pTexName, SGraphicsUploadRelease &Release, IGraphics::CTextureHandle &Texture)
{
	dbg_assert(IsMainThread(), "GPU texture upload must be called from main thread");
	Texture.Invalidate();
	if(!m_FrameCommands.Current())
		return false;

	int TextureId = -1;
	uint32_t TextureGeneration = 0;
	try
	{
		LoadTextureAddWarning(Image.m_Width, Image.m_Height, Flags, pTexName);
		const int MaskFlags = TextureMaskFlags(m_MaskTextures, Image, Flags);
		if(!TryQueueGraphicsTextureUploadOwned(Image, Release, m_TextureSlots, [&](int Slot, size_t Width, size_t Height, uint8_t *pData, const SGraphicsUploadRelease &OwnedRelease) {
				   auto Cmd = LoadTextureCreateCommand(Slot, Width, Height, Flags, MaskFlags);
				   Cmd.m_pData = pData;
				   Cmd.m_Release = OwnedRelease;
				   return QueueTextureCreation(Cmd); }, TextureId, TextureGeneration, ConvertToRgbaAlloc, MaskFlags != 0))
			return false;
	}
	catch(const std::bad_alloc &)
	{
		return false;
	}
	catch(const std::length_error &)
	{
		return false;
	}
	if(TextureId >= 0)
		Texture = CreateTextureHandle(TextureId, TextureGeneration);
	return true;
}

IGraphics::CTextureHandle CGraphics_Threaded::LoadTexture(const char *pFilename, int StorageType, int Flags)
{
	dbg_assert(pFilename[0] != '\0', "Cannot load texture from file with empty filename"); // would cause Valgrind to crash otherwise

	CImageInfo Image;
	// Try PNG first
	if(LoadPng(Image, pFilename, StorageType))
	{
		CTextureHandle Id = LoadTextureRawMove(Image, Flags, pFilename);
		if(Id.IsValid())
		{
			if(g_Config.m_Debug)
				log_trace("graphics/texture", "Loaded texture '%s'", pFilename);
			return Id;
		}
	}

	// Try WebP if PNG failed
	if(LoadWebP(Image, pFilename, StorageType))
	{
		CTextureHandle Id = LoadTextureRawMove(Image, Flags, pFilename);
		if(Id.IsValid())
		{
			if(g_Config.m_Debug)
				log_trace("graphics/texture", "Loaded WebP texture '%s'", pFilename);
			return Id;
		}
	}

	return m_NullTexture;
}

bool CGraphics_Threaded::IsRenderTargetSupported() const
{
	return m_GLRenderTargetsSupported;
}

bool CGraphics_Threaded::IsRenderTargetGaussianBlurSupported() const
{
	return IGraphics::SingleSampleFeatureAllowedUnderMsaa(m_GLRenderTargetGaussianBlurSupported, m_GLRenderTargetExternalPassRequiresSingleSample, m_MultiSamplingCount);
}

bool CGraphics_Threaded::IsBackbufferCaptureSupported() const
{
	return IGraphics::SingleSampleFeatureAllowedUnderMsaa(m_GLBackbufferCaptureSupported, m_GLRenderTargetExternalPassRequiresSingleSample, m_MultiSamplingCount);
}

bool CGraphics_Threaded::IsMultisampleRenderTargetSupported() const
{
	// 上限来自设备能力（GL_MAX_SAMPLES / 交换链采样数），不依赖窗口 FSAA 配置：
	// 窗口不开 AA 的机器也要能按 qm_video_fsaa 请求离屏多采样。
	return m_GLRenderTargetsSupported && m_GLRenderTargetMSAASupported && m_RenderTargetMaxSamples > 1;
}

const char *CGraphics_Threaded::RenderTargetSupportReason() const
{
	if(m_GLRenderTargetsSupported)
		return "supported";
	if(m_pBackend != nullptr)
		return m_pBackend->RenderTargetSupportReason();
	return "backend_not_initialized";
}

IGraphics::CRenderTargetHandle CGraphics_Threaded::CreateRenderTarget(int Width, int Height)
{
	return CreateRenderTargetInternal(Width, Height, 1, false);
}

IGraphics::CRenderTargetHandle CGraphics_Threaded::CreateRenderTarget(int Width, int Height, int SampleCount)
{
	return CreateRenderTargetInternal(Width, Height, SampleCount, false);
}

IGraphics::CRenderTargetHandle CGraphics_Threaded::CreateRenderTargetWithDepth(int Width, int Height, int SampleCount)
{
	if(!m_pBackend || !m_pBackend->HasRenderTargetDepth())
		return CRenderTargetHandle();
	return CreateRenderTargetInternal(Width, Height, SampleCount, true);
}

IGraphics::CRenderTargetHandle CGraphics_Threaded::CreateBlurIntermediate(int Width, int Height)
{
	if(!m_FrameCommands.Current() || !IsRenderTargetSupported())
		return {};
	uint32_t Generation;
	const int Id = m_RenderTargets.ShareBlurIntermediate(ivec2(Width, Height), Generation);
	if(Id >= 0)
		return CreateRenderTargetHandle(Id, Generation);
	return CreateRenderTargetInternal(Width, Height, 1, false, true);
}

IGraphics::CRenderTargetHandle CGraphics_Threaded::CreateRenderTargetInternal(int Width, int Height, int SampleCount, bool WithDepth, bool BlurIntermediate)
{
	if(!m_FrameCommands.Current() || !IsRenderTargetSupported() || Width <= 0 || Height <= 0)
		return CRenderTargetHandle();

	const int Samples = std::clamp(SampleCount, 1, m_RenderTargetMaxSamples);
	if(Samples > 1 && !IsMultisampleRenderTargetSupported())
		return CRenderTargetHandle();

	const int TargetId = m_RenderTargets.Allocate(Width, Height, Samples, BlurIntermediate);
	if(TargetId < 0)
		return CRenderTargetHandle();

	CCommandBuffer::SCommand_RenderTarget_Create Cmd;
	Cmd.m_TargetId = TargetId;
	Cmd.m_Width = Width;
	Cmd.m_Height = Height;
	Cmd.m_SampleCount = Samples;
	Cmd.m_WithDepth = WithDepth;

	if(!TryAddCmd(Cmd))
	{
		// 创建命令没有入队，直接归还仅在前端预留的槽位。
		m_RenderTargets.Release(TargetId, false, [](int) {});
		return CRenderTargetHandle();
	}

	return CreateRenderTargetHandle(TargetId, m_RenderTargets.Generation(TargetId));
}

void CGraphics_Threaded::DestroyRenderTarget(CRenderTargetHandle *pTarget)
{
	if(!pTarget || !pTarget->IsValid())
		return;
	const int TargetId = pTarget->Id();
	if(!IsRenderTargetHandleAllocated(*pTarget))
	{
		pTarget->Invalidate();
		return;
	}

	FlushVertices();
	m_RenderTargets.Release(TargetId, pTarget->Generation(), m_ActiveRenderTarget.IsValid(), [this](int Id) {
		CCommandBuffer::SCommand_RenderTarget_Destroy Cmd;
		Cmd.m_TargetId = Id;
		AddCmd(Cmd);
	});
	pTarget->Invalidate();
}

bool CGraphics_Threaded::BeginRenderTarget(CRenderTargetHandle Target, ColorRGBA ClearColor)
{
	if(!IsRenderTargetSupported() || m_ActiveRenderTarget.IsValid() || !Target.IsValid())
		return false;
	const size_t TargetId = Target.Id();
	if(!IsRenderTargetHandleAllocated(Target))
		return false;

	FlushVertices();
	m_RenderTargetSavedState = m_State;
	m_State.m_ClipEnable = false;
	CCommandBuffer::SCommand_RenderTarget_Begin Cmd;
	Cmd.m_TargetId = TargetId;
	Cmd.m_ClearColor.r = ClearColor.r;
	Cmd.m_ClearColor.g = ClearColor.g;
	Cmd.m_ClearColor.b = ClearColor.b;
	Cmd.m_ClearColor.a = ClearColor.a;
	Cmd.m_ClipSpace = {ScreenWidth(), ScreenHeight()};
	Cmd.m_State = m_State;
	Cmd.m_State.m_ClipEnable = false;
	AddCmd(Cmd);
	m_ActiveRenderTarget = Target;
	if(++m_RenderTargetPass == 0)
		++m_RenderTargetPass;
	return true;
}

void CGraphics_Threaded::TracyGpuMarker(const char *pName, bool Begin)
{
#if defined(QMCLIENT_TRACY_ENABLED)
	// 只有采集时才需要在标记前刷批。图层等调用方也会直接走到这里。
	if(!qm_tracy::Enabled() || g_Config.m_QmTracyGpuZones == 0)
		return;
	FlushVertices();
	CCommandBuffer::SCommand_TracyGpuMarker Cmd;
	Cmd.m_Begin = Begin;
	Cmd.m_pName = pName;
	AddCmd(Cmd);
#else
	(void)pName;
	(void)Begin;
#endif
}

void CGraphics_Threaded::EndRenderTarget()
{
	if(!IsRenderTargetSupported() || !m_ActiveRenderTarget.IsValid())
		return;
	if(m_In3DPass)
		End3D();
	FlushVertices();
	m_State = m_RenderTargetSavedState;
	CCommandBuffer::SCommand_RenderTarget_End Cmd;
	Cmd.m_State = m_State;
	AddCmd(Cmd);
	m_ActiveRenderTarget.Invalidate();
	m_RenderTargets.FlushDeferred([this](int Id) {
		CCommandBuffer::SCommand_RenderTarget_Destroy DestroyCmd;
		DestroyCmd.m_TargetId = Id;
		AddCmd(DestroyCmd);
	});
}

void CGraphics_Threaded::DrawRenderTarget(CRenderTargetHandle Target, const SRenderTargetDrawParams &InputParams)
{
	if(!IsRenderTargetSupported() || !Target.IsValid() || Target == m_ActiveRenderTarget || InputParams.m_W <= 0.0f || InputParams.m_H <= 0.0f)
		return;
	const size_t TargetId = Target.Id();
	if(!IsRenderTargetHandleAllocated(Target))
		return;

	SRenderTargetDrawParams Params = InputParams;
	if(Params.m_NativeTextureCoordinates)
		Params.SetNativeTextureCoordinates(m_pBackend->GetBackendType());
	FlushVertices();
	CCommandBuffer::SCommand_RenderTarget_Draw Cmd;
	Cmd.m_TargetId = TargetId;
	Cmd.m_DitherBand = Params.m_DitherBand ? 1 : 0;
	Cmd.m_State = m_State;
	// 采样源只由目标句柄决定，外部遗留纹理不参与绑定或分批。
	Cmd.m_State.m_Texture = -1;
	if(m_pHudCapture && Params.m_Alpha > 0.0f)
	{
		IncludeHudBounds(vec2(Params.m_X, Params.m_Y), vec2(Params.m_X + Params.m_W, Params.m_Y + Params.m_H));
		ApplyHudProjection(Cmd.m_State);
	}
	Cmd.m_State.m_WrapMode = EWrapMode::CLAMP;
	if(Params.m_Opaque)
		Cmd.m_State.m_BlendMode = EBlendMode::NONE;

	const auto Mesh = m_SurfaceMeshes.Prepare(Params);
	if(Mesh.m_Points.empty())
		return;
	// 规则材质网格和面板共用同一份设备索引表。缺少该能力时按原顺序展开。
	if(m_MaterialGridVectors)
		Cmd.m_Pattern = Mesh.m_Pattern;
	Cmd.m_PrimCount = material::surface::Layout(Mesh.m_Pattern).m_Quads;
	AddCmdWithData(Cmd, Cmd.m_pVertices, Cmd.VertexCount() * sizeof(*Cmd.m_pVertices));
	material::CSurfaceMeshCache::Write(Mesh, Params, Cmd.Indexed(), Cmd.m_pVertices);
}

bool CGraphics_Threaded::CaptureBackbufferToRenderTarget(CRenderTargetHandle Target)
{
	if(!IsBackbufferCaptureSupported() || m_ActiveRenderTarget.IsValid() || !Target.IsValid())
		return false;
	const size_t TargetId = Target.Id();
	if(!IsRenderTargetHandleAllocated(Target))
		return false;

	FlushVertices();
	CCommandBuffer::SCommand_RenderTarget_CaptureBackbuffer Cmd;
	Cmd.m_TargetId = (int)TargetId;
	AddCmd(Cmd);
	return true;
}

bool CGraphics_Threaded::KarisDownsampleRenderTarget(CRenderTargetHandle Source, CRenderTargetHandle Destination)
{
	if(!IsRenderTargetGaussianBlurSupported() || !Source.IsValid() || !Destination.IsValid())
		return false;
	if(!IsRenderTargetHandleAllocated(Source) || !IsRenderTargetHandleAllocated(Destination) || Source.Id() == Destination.Id())
		return false;
	const ivec2 SourceSize = m_RenderTargets.Size(Source.Id());
	const ivec2 DestinationSize = m_RenderTargets.Size(Destination.Id());
	if(SourceSize.x <= 0 || SourceSize.y <= 0 || DestinationSize.x <= 0 || DestinationSize.y <= 0)
		return false;
	if(DestinationSize.x != DualKawasePyramidDimension(SourceSize.x, 0) || DestinationSize.y != DualKawasePyramidDimension(SourceSize.y, 0))
		return false;

	FlushVertices();
	if(!BeginRenderTarget(Destination, ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f)))
		return false;
	CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass Command;
	Command.m_SourceTargetId = Source.Id();
	Command.m_Radius = 4;
	Command.m_Mode = EBlurMode::DUAL;
	Command.m_Pass = 0;
	Command.m_Upsample = false;
	Command.m_SourceSize = SourceSize;
	Command.m_DestinationSize = DestinationSize;
	AddCmd(Command);
	EndRenderTarget();
	return true;
}

bool CGraphics_Threaded::GaussianBlurRenderTarget(CRenderTargetHandle Source, const std::array<CRenderTargetHandle, DUAL_KAWASE_PYRAMID_MAX_LEVELS> &aTemporary, CRenderTargetHandle Destination, const SGaussianBlurParams &Params)
{
	const bool DualKawase = UsesDualKawasePyramid(Params.m_Mode);
	if(DualKawase && (Params.m_Levels < DUAL_KAWASE_PYRAMID_MIN_LEVELS || Params.m_Levels > DUAL_KAWASE_PYRAMID_MAX_LEVELS))
		return false;
	const int Levels = DualKawase ? Params.m_Levels : 1;
	const int TemporaryCount = Levels;
	if(!IsRenderTargetGaussianBlurSupported() || !Source.IsValid() || !Destination.IsValid())
		return false;
	for(int Index = 0; Index < TemporaryCount; ++Index)
	{
		if(!aTemporary[Index].IsValid() || aTemporary[Index].Id() == Source.Id() || aTemporary[Index].Id() == Destination.Id())
			return false;
		for(int Previous = 0; Previous < Index; ++Previous)
			if(aTemporary[Index].Id() == aTemporary[Previous].Id())
				return false;
	}
	if(!IsRenderTargetHandleAllocated(Source) || !IsRenderTargetHandleAllocated(Destination))
		return false;
	const ivec2 Size = m_RenderTargets.Size(Source.Id());
	const ivec2 DestinationSize = m_RenderTargets.Size(Destination.Id());
	const bool AllowUpscaledDestination = Params.m_Mode == EBlurMode::NOISE;
	if(Size.x <= 0 || Size.y <= 0 || DestinationSize.x <= 0 || DestinationSize.y <= 0 ||
		(!AllowUpscaledDestination && DestinationSize != Size) ||
		(AllowUpscaledDestination && (DestinationSize.x < Size.x || DestinationSize.y < Size.y)))
		return false;
	ivec2 PreviousExpectedSize = Size;
	for(int Index = 0; Index < TemporaryCount; ++Index)
	{
		if(!IsRenderTargetHandleAllocated(aTemporary[Index]))
			return false;
		const ivec2 ExpectedSize = DualKawase ? ivec2(DualKawasePyramidDimension(Size.x, Index), DualKawasePyramidDimension(Size.y, Index)) : Size;
		if(ExpectedSize.x <= 0 || ExpectedSize.y <= 0 || (DualKawase && (ExpectedSize.x >= PreviousExpectedSize.x || ExpectedSize.y >= PreviousExpectedSize.y)) || m_RenderTargets.Size(aTemporary[Index].Id()) != ExpectedSize)
			return false;
		PreviousExpectedSize = ExpectedSize;
	}

	std::array<float, GAUSSIAN_BLUR_MAX_RADIUS + 1> aWeights{};
	if(Params.m_Mode == EBlurMode::GAUSSIAN && !CalculateGaussianBlurKernel(Params, aWeights))
		return false;

	const auto AddBlurPass = [&](CRenderTargetHandle PassSource, CRenderTargetHandle PassDestination, int Pass, bool Horizontal, bool Upsample) {
		if(!BeginRenderTarget(PassDestination, ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f)))
			return false;
		CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass Command;
		Command.m_SourceTargetId = PassSource.Id();
		Command.m_Radius = Params.m_Radius;
		Command.m_Horizontal = Horizontal;
		Command.m_Mode = Params.m_Mode;
		Command.m_Pass = Pass;
		Command.m_Upsample = Upsample;
		// 提交前句柄可能已被回收复用，裁剪必须使用录制时的尺寸。
		Command.m_SourceSize = m_RenderTargets.Size(PassSource.Id());
		Command.m_DestinationSize = m_RenderTargets.Size(PassDestination.Id());
		Command.m_aWeights = aWeights;
		AddCmd(Command);
		EndRenderTarget();
		return true;
	};

	if(!DualKawase)
	{
		if(!AddBlurPass(Source, aTemporary[0], 0, true, false))
			return false;
		return AddBlurPass(aTemporary[0], Destination, 1, false, false);
	}

	CRenderTargetHandle PassSource = Source;
	for(int Level = 0; Level < Levels; ++Level)
	{
		// Pass 0 是首级降采样，着色器加 Karis 加权抑制高对比边缘闪烁；后续层传 4 保持普通降采样。
		const int Pass = Level == 0 ? 0 : 4;
		if(!AddBlurPass(PassSource, aTemporary[Level], Pass, false, false))
			return false;
		PassSource = aTemporary[Level];
	}
	for(int Level = Levels - 1; Level >= 0; --Level)
	{
		const CRenderTargetHandle PassDestination = Level == 0 ? Destination : aTemporary[Level - 1];
		const int Pass = (Level == 0 && Params.m_Mode == EBlurMode::NOISE) ? 2 : 1;
		if(!AddBlurPass(aTemporary[Level], PassDestination, Pass, false, true))
			return false;
	}
	return true;
}

bool CGraphics_Threaded::DualBlurRenderTarget(CRenderTargetHandle Source, CRenderTargetHandle Downsample, CRenderTargetHandle DownsampleTemporary, CRenderTargetHandle DownsampleBlurred, CRenderTargetHandle Destination, const SGaussianBlurParams &Params)
{
	if(!IsRenderTargetGaussianBlurSupported() || !Source.IsValid() || !Downsample.IsValid() || !DownsampleTemporary.IsValid() || !DownsampleBlurred.IsValid() || !Destination.IsValid())
		return false;
	const std::array<CRenderTargetHandle, 5> aTargets = {Source, Downsample, DownsampleTemporary, DownsampleBlurred, Destination};
	for(size_t i = 0; i < aTargets.size(); ++i)
	{
		for(size_t j = i + 1; j < aTargets.size(); ++j)
		{
			if(aTargets[i].Id() == aTargets[j].Id())
				return false;
		}
	}
	for(const CRenderTargetHandle Target : aTargets)
	{
		if(!IsRenderTargetHandleAllocated(Target))
			return false;
	}
	const ivec2 SourceSize = m_RenderTargets.Size(Source.Id());
	const ivec2 DownsampleSize = m_RenderTargets.Size(Downsample.Id());
	if(SourceSize.x <= 0 || SourceSize.y <= 0 || DownsampleSize.x <= 0 || DownsampleSize.y <= 0 ||
		m_RenderTargets.Size(DownsampleTemporary.Id()) != DownsampleSize || m_RenderTargets.Size(DownsampleBlurred.Id()) != DownsampleSize ||
		m_RenderTargets.Size(Destination.Id()) != SourceSize || DownsampleSize.x > SourceSize.x || DownsampleSize.y > SourceSize.y)
		return false;

	const CCommandBuffer::SPoint SavedScreenTL = m_State.m_ScreenTL;
	const CCommandBuffer::SPoint SavedScreenBR = m_State.m_ScreenBR;
	const auto RestoreScreen = [&]() {
		MapScreen(SavedScreenTL.x, SavedScreenTL.y, SavedScreenBR.x, SavedScreenBR.y);
	};

	// 普通渲染目标绘制使用线性过滤，因此无需新增 shader 即可完成低成本降采样和柔和升采样。
	if(!BeginRenderTarget(Downsample, ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f)))
		return false;
	MapScreen(0.0f, 0.0f, (float)DownsampleSize.x, (float)DownsampleSize.y);
	SRenderTargetDrawParams DownsampleParams;
	DownsampleParams.m_W = (float)DownsampleSize.x;
	DownsampleParams.m_H = (float)DownsampleSize.y;
	DrawRenderTarget(Source, DownsampleParams);
	EndRenderTarget();
	RestoreScreen();

	std::array<CRenderTargetHandle, DUAL_KAWASE_PYRAMID_MAX_LEVELS> aDualBlurTemporary{};
	aDualBlurTemporary[0] = DownsampleTemporary;
	if(!GaussianBlurRenderTarget(Downsample, aDualBlurTemporary, DownsampleBlurred, Params))
		return false;

	if(!BeginRenderTarget(Destination, ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f)))
		return false;
	MapScreen(0.0f, 0.0f, (float)SourceSize.x, (float)SourceSize.y);
	SRenderTargetDrawParams UpsampleParams;
	UpsampleParams.m_W = (float)SourceSize.x;
	UpsampleParams.m_H = (float)SourceSize.y;
	DrawRenderTarget(DownsampleBlurred, UpsampleParams);
	EndRenderTarget();
	RestoreScreen();
	return true;
}

IGraphics::CRenderTargetReadbackHandle CGraphics_Threaded::BeginRenderTargetReadback(CRenderTargetHandle Target)
{
	const auto Handle = QueueRenderTargetReadback(Target);
	if(Handle.IsValid())
		KickCommandBuffer();
	return Handle;
}

IGraphics::CRenderTargetReadbackHandle CGraphics_Threaded::QueueRenderTargetReadback(CRenderTargetHandle Target, ivec2 Extent)
{
	if(!IsRenderTargetSupported() || m_ActiveRenderTarget.IsValid() || !Target.IsValid())
		return CRenderTargetReadbackHandle();
	const size_t TargetId = Target.Id();
	if(!IsRenderTargetHandleAllocated(Target))
		return CRenderTargetReadbackHandle();

	FlushVertices();

	// 读回与完成信号由后端在读回真正结算时点亮（PBO 双缓冲下这发生在后续的
	// 读回/Flush 命令里），不能再把 Signal 捆在同一缓冲提前点亮。
	if(!CommandBufferCanFitCommands(*m_FrameCommands.Current(), sizeof(CCommandBuffer::SCommand_RenderTarget_Readback), 0))
		KickCommandBuffer();

	const auto Allocation = m_RenderTargetReadbacks.Allocate();
	if(Allocation.m_Index < 0)
		return CRenderTargetReadbackHandle();
	const auto Handle = CreateRenderTargetReadbackHandle(Allocation.m_Index, Allocation.m_Generation);

	CCommandBuffer::SCommand_RenderTarget_Readback Cmd;
	Cmd.m_TargetId = (int)TargetId;
	Cmd.m_Extent = Extent;
	Cmd.m_pImage = Allocation.m_pImage;
	Cmd.m_pCompletion = Allocation.m_pCompletion;
	if(!m_FrameCommands.Current()->AddCommandUnsafe(Cmd))
	{
		CGraphicsReadbackCompletion Failure(Allocation.m_pImage, Allocation.m_pCompletion);
		Failure.Abort();
		m_RenderTargetReadbacks.Cancel(Allocation.m_Index, Allocation.m_Generation);
		return CRenderTargetReadbackHandle();
	}

	return Handle;
}

bool CGraphics_Threaded::FlushRenderTargetReadback()
{
	if(!FlushPendingRenderTargetReadback())
		return false;
	if(!m_ReadbackCompletionSignal)
		WaitForIdle();
	return true;
}

bool CGraphics_Threaded::FlushPendingRenderTargetReadback()
{
	if(!IsRenderTargetSupported())
		return false;
	if(!CommandBufferCanFitCommands(*m_FrameCommands.Current(), sizeof(CCommandBuffer::SCommand_RenderTarget_ReadbackFlush), 0))
		KickCommandBuffer();
	CCommandBuffer::SCommand_RenderTarget_ReadbackFlush Cmd;
	if(!m_FrameCommands.Current()->AddCommandUnsafe(Cmd))
		return false;
	KickCommandBuffer();
	return true;
}

IGraphics::ERenderTargetReadbackState CGraphics_Threaded::PollRenderTargetReadback(CRenderTargetReadbackHandle Handle)
{
	return m_RenderTargetReadbacks.Poll(Handle.Id(), Handle.Generation());
}

bool CGraphics_Threaded::ResolveRenderTargetReadback(CRenderTargetReadbackHandle *pHandle, CImageInfo &Image)
{
	if(pHandle == nullptr || !pHandle->IsValid())
		return false;
	if(PollRenderTargetReadback(*pHandle) == ERenderTargetReadbackState::PENDING)
		return false;
	const bool Resolved = m_RenderTargetReadbacks.Resolve(pHandle->Id(), pHandle->Generation(), Image);
	pHandle->Invalidate();
	return Resolved;
}

void CGraphics_Threaded::CancelRenderTargetReadback(CRenderTargetReadbackHandle *pHandle)
{
	if(pHandle == nullptr || !pHandle->IsValid())
		return;
	m_RenderTargetReadbacks.Cancel(pHandle->Id(), pHandle->Generation());
	pHandle->Invalidate();
}

bool CGraphics_Threaded::ReadRenderTarget(CRenderTargetHandle Target, CImageInfo &Image)
{
	CRenderTargetReadbackHandle Readback = BeginRenderTargetReadback(Target);
	if(!Readback.IsValid())
		return false;

	// PBO 双缓冲下排队命令只启动 DMA：等它执行完仍可能没有像素，再补一个
	// Flush 命令结算（此刻 DMA 已跑完一个提交周期，map 基本不等待）。
	WaitForIdle();
	if(PollRenderTargetReadback(Readback) == ERenderTargetReadbackState::PENDING)
	{
		if(!FlushPendingRenderTargetReadback())
		{
			CancelRenderTargetReadback(&Readback);
			return false;
		}
		WaitForIdle();
	}

	const bool Resolved = m_RenderTargetReadbacks.ResolveAfterIdle(Readback.Id(), Readback.Generation(), Image, m_ReadbackCompletionSignal);
	Readback.Invalidate();
	return Resolved;
}

bool CGraphics_Threaded::BeginOffscreenFrame(int Width, int Height)
{
	// 一次画完整幅：逻辑尺寸与物理尺寸相同，没有分块原点。
	return BeginOffscreenTileFrame(Width, Height, Width, Height, 0, 0);
}

bool CGraphics_Threaded::BeginOffscreenTileFrame(int TileWidth, int TileHeight, int LogicalWidth, int LogicalHeight, int TileOriginX, int TileOriginY)
{
	if(TileWidth <= 0 || TileHeight <= 0 || LogicalWidth <= 0 || LogicalHeight <= 0)
		return false;
	// 分块必须完整落在逻辑屏幕内，否则会读出一块越界的空图。
	if(TileOriginX < 0 || TileOriginY < 0 ||
		(int64_t)TileOriginX + TileWidth > LogicalWidth ||
		(int64_t)TileOriginY + TileHeight > LogicalHeight)
		return false;
	// 后端同一时间只能有一个活动渲染目标：已经处在离屏帧或别的离屏层里时不再嵌套。
	if(m_OffscreenFrameTarget.IsValid() || m_ActiveRenderTarget.IsValid())
		return false;
	if(!IsRenderTargetSupported())
		return false;

	// 不请求多采样：分块已经把几何边缘与文字按目标像素重新光栅化，
	// 再叠 MSAA 只会让显存翻倍，对成片没有可见收益。
	m_OffscreenFrameTarget = CreateRenderTarget(TileWidth, TileHeight);
	if(!m_OffscreenFrameTarget.IsValid())
	{
		log_error("graphics", "could not create the %dx%d offscreen target for supersampling", TileWidth, TileHeight);
		return false;
	}
	// 先结束窗口的顶点批，再由 Begin 记录这次绘制的逻辑裁剪范围。
	FlushVertices();
	SetRenderScreenSize(LogicalWidth, LogicalHeight);
	if(!BeginRenderTarget(m_OffscreenFrameTarget, ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f)))
	{
		SetRenderScreenSize(0, 0);
		DestroyRenderTarget(&m_OffscreenFrameTarget);
		return false;
	}

	// 本帧内所有按屏幕尺寸排版与取样的代码都必须看到逻辑尺寸：
	// 否则世界会画在窗口大小的角落里，文字也不会按目标像素重新光栅化。
	// 分块时逻辑尺寸是整幅（N 倍），物理目标只是其中一块。
	m_OffscreenFrameWidth = TileWidth;
	m_OffscreenFrameHeight = TileHeight;
	return true;
}

bool CGraphics_Threaded::EndOffscreenFrame(CImageInfo &Image)
{
	if(!m_OffscreenFrameTarget.IsValid())
		return false;

	// 先结束离屏目标（后端在这里 resolve 并恢复视口）：读回接口要求当前没有活动目标。
	EndRenderTarget();
	// 同步后端命令结束后即可取像素。PBO 仍在途时需要 Flush 结算并发出完成信号。
	bool Read = false;
	CRenderTargetReadbackHandle Readback = BeginRenderTargetReadback(m_OffscreenFrameTarget);
	if(!Readback.IsValid())
	{
		log_error("graphics", "offscreen frame readback could not be started (%dx%d)", m_OffscreenFrameWidth, m_OffscreenFrameHeight);
	}
	else
	{
		WaitForIdle();
		if(PollRenderTargetReadback(Readback) == ERenderTargetReadbackState::PENDING)
		{
			if(FlushPendingRenderTargetReadback() || !m_ReadbackCompletionSignal)
				WaitForIdle();
			else
				CancelRenderTargetReadback(&Readback);
		}
		if(Readback.IsValid())
		{
			Read = m_RenderTargetReadbacks.ResolveAfterIdle(Readback.Id(), Readback.Generation(), Image, m_ReadbackCompletionSignal);
			Readback.Invalidate();
		}
		if(!Read)
			log_error("graphics", "offscreen frame readback produced no pixels (%dx%d)", m_OffscreenFrameWidth, m_OffscreenFrameHeight);
	}
	DestroyRenderTarget(&m_OffscreenFrameTarget);
	// 无论读回成功与否都要退出离屏尺寸，否则下一帧仍会按截图尺寸排版。
	SetRenderScreenSize(0, 0);
	m_OffscreenFrameWidth = 0;
	m_OffscreenFrameHeight = 0;
	return Read;
}

bool CGraphics_Threaded::BeginVideoFrame(int Width, int Height, int SampleCount)
{
	if(Width <= 0 || Height <= 0 || SampleCount < 1)
		return false;
	// 后端同一时间只能有一个活动渲染目标：本帧的视频离屏已开始、静帧离屏或别的
	// 离屏层进行中时不嵌套。目标句柄有效只代表「可跨帧复用」，不是进行中的标志
	//（否则第二帧起会被误判为嵌套，每帧都失败）。
	if(m_VideoFrameActive || m_ActiveRenderTarget.IsValid() || m_OffscreenFrameTarget.IsValid())
		return false;
	if(!IsRenderTargetSupported())
		return false;
	if(SampleCount > 1 && !IsMultisampleRenderTargetSupported())
		SampleCount = 1;

	// 目标跨帧复用：只在尺寸或采样数变化时重建（整段录制通常只建一次）。
	if(!m_VideoFrameTarget.IsValid() ||
		m_VideoFrameWidth != Width || m_VideoFrameHeight != Height || m_VideoFrameSampleCount != SampleCount)
	{
		if(m_VideoFrameTarget.IsValid())
			DestroyRenderTarget(&m_VideoFrameTarget);
		m_VideoFrameTarget = CreateRenderTarget(Width, Height, SampleCount);
		if(!m_VideoFrameTarget.IsValid())
		{
			log_error("graphics", "could not create the %dx%d (%dx) video frame target", Width, Height, SampleCount);
			return false;
		}
		m_VideoFrameWidth = Width;
		m_VideoFrameHeight = Height;
		m_VideoFrameSampleCount = SampleCount;
	}

	// 视频裁剪坐标来自导出尺寸，窗口只负责结束后的预览。
	FlushVertices();
	SetRenderScreenSize(Width, Height);
	if(!BeginRenderTarget(m_VideoFrameTarget, ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f)))
	{
		SetRenderScreenSize(0, 0);
		return false;
	}
	m_VideoFrameActive = true;
	return true;
}

bool CGraphics_Threaded::EndVideoFrame(CImageInfo &Image)
{
	if(!m_VideoFrameTarget.IsValid() || !m_VideoFrameActive)
		return false;
	m_VideoFrameActive = false;
	// 先结束渲染目标（后端在这里 resolve 多采样并恢复视口）：读回接口要求当前没有活动目标。
	EndRenderTarget();

	// 恢复窗口逻辑尺寸，再把成片回绘到窗口：导出期间预览不能冻结。
	// 宽高比与窗口不同的导出按窗口拉伸显示（只是预览，成片仍按目标尺寸读回）。
	SetRenderScreenSize(0, 0);
	const int WindowWidth = ScreenWidth();
	const int WindowHeight = ScreenHeight();

	const CCommandBuffer::SPoint SavedScreenTL = m_State.m_ScreenTL;
	const CCommandBuffer::SPoint SavedScreenBR = m_State.m_ScreenBR;
	MapScreen(0.0f, 0.0f, (float)WindowWidth, (float)WindowHeight);
	SRenderTargetDrawParams PreviewParams;
	PreviewParams.m_W = (float)WindowWidth;
	PreviewParams.m_H = (float)WindowHeight;
	PreviewParams.m_Opaque = true;
	PreviewParams.SetNativeTextureCoordinates(m_pBackend->GetBackendType());
	DrawRenderTarget(m_VideoFrameTarget, PreviewParams);
	MapScreen(SavedScreenTL.x, SavedScreenTL.y, SavedScreenBR.x, SavedScreenBR.y);

	// 支持完成信号的后端按序交付像素。GL 使用 PBO，Vulkan 和 Metal 按关联帧的提交完成。
	// 保留最后两笔请求给停止录制时的显式结算，其他后端继续按同步路径处理。
	CRenderTargetReadbackHandle Readback = BeginRenderTargetReadback(m_VideoFrameTarget);
	if(!Readback.IsValid())
	{
		log_error("graphics", "video frame readback could not be started (%dx%d)", m_VideoFrameWidth, m_VideoFrameHeight);
	}
	return m_VideoFrameReadbacks.Enqueue(m_RenderTargetReadbacks, Readback.Id(), Readback.Generation(),
		m_ReadbackCompletionSignal, Image, [this] { WaitForIdle(); });
}

int CGraphics_Threaded::FlushVideoFrameReadbacks(CImageInfo *pOutImages, int MaxImages)
{
	return m_VideoFrameReadbacks.Flush(m_RenderTargetReadbacks, m_ReadbackCompletionSignal, pOutImages, MaxImages, [this] {
		// 最后一笔 DMA 需要显式结算；无信号后端也要先等渲染线程空闲。
		const bool Queued = FlushPendingRenderTargetReadback();
		WaitForIdle();
		return Queued;
	});
}

void CGraphics_Threaded::StopVideoFrame()
{
	if(m_VideoFrameActive)
	{
		EndRenderTarget();
		SetRenderScreenSize(0, 0);
		m_VideoFrameActive = false;
	}
	if(!m_VideoFrameReadbacks.Empty())
	{
		// 正常收尾在 CVideo::Stop 里经 FlushVideoFrameReadbacks 结算过；走到这里说明
		// 录制以异常顺序结束——补一次结算并丢弃像素，不能带着在途请求销毁目标。
		CImageInfo aDiscard[2];
		FlushVideoFrameReadbacks(aDiscard, 2);
		for(CImageInfo &Discard : aDiscard)
			Discard.Free();
	}
	if(!m_VideoFrameTarget.IsValid())
		return;
	DestroyRenderTarget(&m_VideoFrameTarget);
	m_VideoFrameWidth = 0;
	m_VideoFrameHeight = 0;
	m_VideoFrameSampleCount = 1;
}

bool CGraphics_Threaded::LoadTextTextures(size_t Width, size_t Height, CTextureHandle &TextTexture, CTextureHandle &TextOutlineTexture, uint8_t *pTextData, uint8_t *pTextOutlineData)
{
	std::unique_ptr<uint8_t, decltype(&free)> pFill(pTextData, free);
	std::unique_ptr<uint8_t, decltype(&free)> pOutline(pTextOutlineData, free);
	if(!m_FrameCommands.Current())
		return false;

	size_t MemSize = 0;
	if(pTextData == nullptr || pTextOutlineData == nullptr || !TextureUploadDataSize(Width, Height, 1, MemSize))
	{
		log_error("graphics/texture", "Ignoring text texture create with invalid data or size.");
		return false;
	}

	auto Slots = m_TextureSlots.Reserve<2>();
	if(!Slots.IsValid())
		return false;
	try
	{
		CCommandBuffer::SCommand_TextTextures_Create Cmd;
		Cmd.m_Slot = Slots.Id(0);
		Cmd.m_SlotOutline = Slots.Id(1);
		Cmd.m_Width = Width;
		Cmd.m_Height = Height;
		Cmd.m_pTextData = pFill.get();
		Cmd.m_pTextOutlineData = pOutline.get();
		if(!TryAddCmd(Cmd))
			return false;
	}
	catch(const std::exception &Error)
	{
		log_error("graphics/texture", "Failed to queue text texture upload: %s", Error.what());
		return false;
	}
	QmReleaseOwnershipToCommand(pFill);
	QmReleaseOwnershipToCommand(pOutline);
	Slots.Commit();
	TextTexture = CreateTextureHandle(Slots.Id(0), Slots.Generation(0));
	TextOutlineTexture = CreateTextureHandle(Slots.Id(1), Slots.Generation(1));
	return true;
}

bool CGraphics_Threaded::UnloadTextTextures(CTextureHandle &TextTexture, CTextureHandle &TextOutlineTexture)
{
	UnloadTexture(&TextTexture);
	UnloadTexture(&TextOutlineTexture);
	return true;
}

bool CGraphics_Threaded::UpdateTextTexture(CTextureHandle TextureId, CTextTextureUpload Upload)
{
	if(!Upload)
		return false;
	if(!IsTextureHandleAllocated(TextureId))
	{
		if(g_Config.m_Debug && TextureId.IsValid())
			log_trace("graphics/texture", "Ignoring update of stale text texture handle %d.", TextureId.Id());
		return false;
	}

	CCommandBuffer::SCommand_TextTexture_Update Cmd;
	Cmd.m_Slot = TextureId.Id();
	Cmd.m_Count = Upload.View().m_Regions.size();
	Cmd.m_Bytes = Upload.View().m_Bytes;
	Cmd.m_pData = Upload.Data();
	try
	{
		if(!TryAddCmd(Cmd))
			return false;
	}
	catch(const std::exception &Error)
	{
		log_error("graphics/texture", "Failed to queue text texture update: %s", Error.what());
		return false;
	}
	m_TextureSlots.SetCoverage(TextureId.Id(), {});
	Upload.TransferToCommand();
	return true;
}

bool CGraphics_Threaded::TryUpdateTextureBorrowed(CTextureHandle TextureId, int x, int y, size_t Width, size_t Height, std::span<const uint8_t> Pixels, SGraphicsUploadRelease &Release)
{
	size_t Bytes = 0;
	dbg_assert(IsMainThread(), "GPU texture upload must be called from main thread");
	if(!Release.m_pfnRelease || !m_FrameCommands.Current() || !IsTextureHandleAllocated(TextureId) ||
		!TextureUploadDataSize(Width, Height, 4, Bytes) || Bytes != Pixels.size() || !Pixels.data())
		return false;

	CCommandBuffer::SCommand_Texture_Update Cmd;
	Cmd.m_Slot = TextureId.Id();
	Cmd.m_X = x;
	Cmd.m_Y = y;
	Cmd.m_Width = Width;
	Cmd.m_Height = Height;
	Cmd.m_pBorrowed = Pixels.data();
	Cmd.m_Release = Release;
	try
	{
		if(!TryAddCmd(Cmd))
			return false;
	}
	catch(const std::exception &Error)
	{
		log_error("graphics/texture", "Failed to queue borrowed texture update: %s", Error.what());
		return false;
	}
	m_TextureSlots.SetCoverage(TextureId.Id(), {});
	Release = {};
	return true;
}

bool CGraphics_Threaded::UpdateTexture(CTextureHandle TextureId, int x, int y, size_t Width, size_t Height, uint8_t *pData, bool IsMovedPointer)
{
	CGraphicsUploadData<uint8_t> pUpload(IsMovedPointer ? pData : nullptr);
	size_t MemSize = 0;
	if(pData == nullptr || !TextureUploadDataSize(Width, Height, 4, MemSize))
	{
		log_error("graphics/texture", "Ignoring texture update with invalid data or size.");
		return false;
	}

	if(!IsTextureHandleAllocated(TextureId))
	{
		if(g_Config.m_Debug && TextureId.IsValid())
			log_trace("graphics/texture", "Ignoring update of stale texture handle %d.", TextureId.Id());
		return false;
	}

	CCommandBuffer::SCommand_Texture_Update Cmd;
	Cmd.m_Slot = TextureId.Id();
	Cmd.m_X = x;
	Cmd.m_Y = y;
	Cmd.m_Width = Width;
	Cmd.m_Height = Height;

	if(!IsMovedPointer)
	{
		pUpload.reset(static_cast<uint8_t *>(malloc(MemSize)));
		if(pUpload == nullptr)
		{
			log_error("graphics/texture", "Failed to allocate texture update buffer.");
			return false;
		}
		mem_copy(pUpload.get(), pData, MemSize);
	}
	Cmd.m_pData = pUpload.get();
	try
	{
		if(!TryAddCmd(Cmd))
			return false;
	}
	catch(const std::exception &Error)
	{
		log_error("graphics/texture", "Failed to queue texture update: %s", Error.what());
		return false;
	}
	m_TextureSlots.SetCoverage(TextureId.Id(), {});
	QmReleaseOwnershipToCommand(pUpload);

	return true;
}

static SWarning FormatPngliteIncompatibilityWarning(int PngliteIncompatible, const char *pContextName)
{
	SWarning Warning;
	str_format(Warning.m_aWarningMsg, sizeof(Warning.m_aWarningMsg), Localize("\"%s\" is not compatible with pnglite and cannot be loaded by old DDNet versions:"), pContextName);
	str_append(Warning.m_aWarningMsg, " ");
	static const int FLAGS[] = {CImageLoader::PNGLITE_COLOR_TYPE, CImageLoader::PNGLITE_BIT_DEPTH, CImageLoader::PNGLITE_INTERLACE_TYPE, CImageLoader::PNGLITE_COMPRESSION_TYPE, CImageLoader::PNGLITE_FILTER_TYPE};
	static const char *const EXPLANATION[] = {"color type", "bit depth", "interlace type", "compression type", "filter type"};

	bool First = true;
	for(size_t i = 0; i < std::size(FLAGS); ++i)
	{
		if((PngliteIncompatible & FLAGS[i]) != 0)
		{
			if(!First)
			{
				str_append(Warning.m_aWarningMsg, ", ");
			}
			str_append(Warning.m_aWarningMsg, EXPLANATION[i]);
			First = false;
		}
	}
	str_append(Warning.m_aWarningMsg, " unsupported");
	return Warning;
}

IGraphics::CTextureHandle CGraphics_Threaded::FinishExternalTexture(CImageInfo &Image, int Flags, const char *pName, int PngliteIncompatible)
{
	if(!Image.m_pData)
		return m_NullTexture;
	if(m_WarnPngliteIncompatibleImages && PngliteIncompatible != 0)
		AddWarning(FormatPngliteIncompatibilityWarning(PngliteIncompatible, pName));
	const auto Texture = LoadTextureRawMove(Image, Flags, pName);
	return Texture.IsValid() ? Texture : m_NullTexture;
}

bool CGraphics_Threaded::LoadPng(CImageInfo &Image, const char *pFilename, int StorageType)
{
	IOHANDLE File = m_pStorage->OpenFile(pFilename, IOFLAG_READ, StorageType);

	int PngliteIncompatible;
	if(!CImageLoader::LoadPng(File, pFilename, Image, PngliteIncompatible))
		return false;

	if(m_WarnPngliteIncompatibleImages && PngliteIncompatible != 0)
	{
		AddWarning(FormatPngliteIncompatibilityWarning(PngliteIncompatible, pFilename));
	}

	return true;
}

bool CGraphics_Threaded::LoadPng(CImageInfo &Image, const uint8_t *pData, size_t DataSize, const char *pContextName)
{
	CByteBufferReader Reader(pData, DataSize);
	int PngliteIncompatible;
	if(!CImageLoader::LoadPng(Reader, pContextName, Image, PngliteIncompatible))
		return false;

	if(m_WarnPngliteIncompatibleImages && PngliteIncompatible != 0)
	{
		AddWarning(FormatPngliteIncompatibilityWarning(PngliteIncompatible, pContextName));
	}

	return true;
}

bool CGraphics_Threaded::LoadWebP(CImageInfo &Image, const char *pFilename, int StorageType)
{
	IOHANDLE File = m_pStorage->OpenFile(pFilename, IOFLAG_READ, StorageType);
	if(!File)
		return false;

	return CImageLoader::LoadWebP(File, pFilename, Image);
}

bool CGraphics_Threaded::LoadWebP(CImageInfo &Image, const uint8_t *pData, size_t DataSize, const char *pContextName)
{
	CByteBufferReader Reader(pData, DataSize);
	return CImageLoader::LoadWebP(Reader, pContextName, Image);
}

bool CGraphics_Threaded::CheckImageDivisibility(const char *pContextName, CImageInfo &Image, int DivX, int DivY, bool AllowResize)
{
	dbg_assert(DivX != 0 && DivY != 0, "Passing 0 to this function is not allowed.");
	bool ImageIsValid = true;
	bool WidthBroken = Image.m_Width == 0 || (Image.m_Width % DivX) != 0;
	bool HeightBroken = Image.m_Height == 0 || (Image.m_Height % DivY) != 0;
	if(WidthBroken || HeightBroken)
	{
		SWarning NewWarning;
		char aContextNameQuoted[128];
		str_format(aContextNameQuoted, sizeof(aContextNameQuoted), "\"%s\"", pContextName);
		str_format(NewWarning.m_aWarningMsg, sizeof(NewWarning.m_aWarningMsg),
			Localize("The width of texture %s is not divisible by %d, or the height is not divisible by %d, which might cause visual bugs."), aContextNameQuoted, DivX, DivY);
		AddWarning(NewWarning);
		ImageIsValid = false;
	}

	if(AllowResize && !ImageIsValid && Image.m_Width > 0 && Image.m_Height > 0)
	{
		int NewWidth = DivX;
		int NewHeight = DivY;
		if(WidthBroken)
		{
			NewWidth = std::max<int>(HighestBit(Image.m_Width), DivX);
			NewHeight = (NewWidth / DivX) * DivY;
		}
		else
		{
			NewHeight = std::max<int>(HighestBit(Image.m_Height), DivY);
			NewWidth = (NewHeight / DivY) * DivX;
		}
		ResizeImage(Image, NewWidth, NewHeight);
		ImageIsValid = Image.m_pData != nullptr && Image.m_Width == (size_t)NewWidth && Image.m_Height == (size_t)NewHeight;
		if(!ImageIsValid)
		{
			log_error("graphics", "Failed to resize image '%s'.", pContextName);
		}
	}

	return ImageIsValid;
}

bool CGraphics_Threaded::IsImageFormatRgba(const char *pContextName, const CImageInfo &Image)
{
	if(Image.m_Format != CImageInfo::FORMAT_RGBA)
	{
		SWarning NewWarning;
		char aContextNameQuoted[128];
		str_format(aContextNameQuoted, sizeof(aContextNameQuoted), "\"%s\"", pContextName);
		str_format(NewWarning.m_aWarningMsg, sizeof(NewWarning.m_aWarningMsg),
			Localize("The format of texture %s is not RGBA which will cause visual bugs."), aContextNameQuoted);
		AddWarning(NewWarning);
		return false;
	}
	return true;
}

bool CFrameCommandStream::Initialize(const IGraphicsBackend &Backend)
{
	Release();
	try
	{
		for(auto &pSlot : m_apSlots)
			pSlot = std::make_unique<CCommandBuffer>(CMD_BUFFER_CMD_BUFFER_SIZE, CMD_BUFFER_DATA_BUFFER_SIZE);
	}
	catch(const std::bad_alloc &)
	{
		Release();
		log_error("graphics", "Failed to allocate frame command buffers.");
		return false;
	}
	// 先建好普通交换所需的槽。后端查询和可选的帧尾缓冲都不应使普通模式初始化失败。
	try
	{
		if(Backend.SupportsSplitFrame())
			m_pEnd = std::make_unique<CCommandBuffer>(CMD_BUFFER_CMD_BUFFER_SIZE, CMD_BUFFER_DATA_BUFFER_SIZE);
	}
	catch(const std::bad_alloc &)
	{
		log_warn("graphics", "Could not allocate optional frame command buffer.");
	}
	m_pWriter = m_apSlots[m_Current].get();
	return true;
}

void CFrameCommandStream::Release()
{
	m_pWriter = nullptr;
	m_Current = 0;
	m_pEnd.reset();
	for(auto &pSlot : m_apSlots)
		pSlot.reset();
}

bool CFrameCommandStream::BeginOverlay(IGraphicsBackend &Backend)
{
	if(!m_pEnd || !m_pWriter || m_pWriter == m_pEnd.get() || m_pWriter->m_RenderCallCount == 0 || !Backend.IsIdle())
		return false;
	m_pEnd->Reset();
	m_pWriter->m_ContinuesOnOverlay = true;
	Backend.RunBuffer(m_pWriter);
	m_pWriter = m_pEnd.get();
	return true;
}

void CFrameCommandStream::Submit(IGraphicsBackend &Backend, bool FrameEnd)
{
	if(!m_pWriter->Head())
	{
		// 数据区预留失败也会走这里。只回收未提交的预留空间，保持世界和帧尾的配对。
		m_pWriter->Reset();
		return;
	}
	if(!FrameEnd || m_pWriter != m_pEnd.get() || !Backend.TryQueueFrameEnd(m_apSlots[m_Current].get(), m_pWriter))
		Backend.RunBuffer(m_pWriter);
	m_Current ^= 1;
	m_pWriter = m_apSlots[m_Current].get();
	m_pWriter->Reset();
}

void CFrameCommandStream::CompleteSubmittedReadbacks()
{
	// 同步后端返回空闲后，已提交但不再轮转的帧尾缓冲也必须交还信号。
	for(auto &pSlot : m_apSlots)
		if(pSlot && pSlot.get() != m_pWriter)
			pSlot->CompleteReadbacks();
	if(m_pEnd && m_pEnd.get() != m_pWriter)
		m_pEnd->CompleteReadbacks();
}

void CGraphics_Threaded::SubmitWorldCommands()
{
	if(!g_Config.m_GfxAsyncRenderOld || m_Drawing != EDrawing::NONE || m_NumVertices != 0 ||
		m_In3DPass || m_VideoFrameActive || m_ActiveRenderTarget.IsValid() || m_OffscreenFrameTarget.IsValid())
		return;
#if defined(CONF_VIDEORECORDER)
	if(IVideo::Current())
		return;
#endif
	m_FrameCommands.BeginOverlay(*m_pBackend);
}

void CGraphics_Threaded::KickCommandBuffer(bool FrameEnd)
{
	// 资源命令也可能在 Begin 和 End 之间触发提交。
	m_Vertices.Detach(m_NumVertices);
	m_VerticesTex3D.Detach(m_NumVertices);
	m_FrameCommands.Submit(*m_pBackend, FrameEnd);
	try
	{
		std::vector<std::string> WarningStrings;
		if(m_pBackend->GetWarning(WarningStrings))
		{
			SWarning NewWarning;
			std::string WarningStr;
			for(const auto &WarnStr : WarningStrings)
				WarningStr.append((WarnStr + "\n"));
			str_copy(NewWarning.m_aWarningMsg, WarningStr.c_str());
			AddWarning(NewWarning);
		}
	}
	catch(const std::exception &Error)
	{
		log_error("graphics", "Failed to collect graphics warning: %s", Error.what());
	}
}

// 等待窗口激活的上限（帧）。60 fps 下约 5 秒；超时说明窗口确实长时间不在前台，
// 继续挂着只会让请求永远悬空，不如报错让调用方知道这次没出图。
static constexpr int SCREENSHOT_MAX_WAIT_FRAMES = 300;

void CGraphics_Threaded::ScreenshotDirect(bool *pSwapped)
{
	if(!m_DoScreenshot)
		return;
	// 窗口没有输入焦点时（后台、最小化、被别的窗口盖住）不能立刻抓帧：
	// 此时交换链可能没有刚画好的内容。但不能像以前那样静默丢弃——那会让
	// 「渲染成功却没图」变成一个无日志、无文件的谜（1 倍合影渲染与普通
	// screenshot 都会中招）。这里保留请求，下一帧交换时再试，超时后才放弃并报错。
	if(!WindowActive())
	{
		m_ScreenshotWaitFrames++;
		if(m_ScreenshotWaitFrames <= SCREENSHOT_MAX_WAIT_FRAMES)
			return;
		log_error("graphics", "dropping the screenshot request after waiting %d frames for the window to become active", m_ScreenshotWaitFrames);
		m_DoScreenshot = false;
		m_ScreenshotWaitFrames = 0;
		m_pfnScreenshotCallback = nullptr;
		m_pfnScreenshotProcessor = nullptr;
		return;
	}
	m_DoScreenshot = false;
	m_ScreenshotWaitFrames = 0;
	// 先取走本次回调，异常或回调中发起下一次截图都不会复用旧请求。
	auto Preview = std::move(m_pfnScreenshotCallback);
	m_pfnScreenshotCallback = nullptr;
	auto Processor = std::move(m_pfnScreenshotProcessor);
	m_pfnScreenshotProcessor = nullptr;
	char aScreenshotName[sizeof(m_aScreenshotName)];
	str_copy(aScreenshotName, m_aScreenshotName);

	CImageInfo Image;

	CCommandBuffer::SCommand_TrySwapAndScreenshot Cmd;
	Cmd.m_pImage = &Image;
	Cmd.m_pSwapped = pSwapped;
	AddCmd(Cmd);

	KickCommandBuffer();
	WaitForIdle();

	if(Image.m_pData)
	{
		// 在预览回调、保存处理和下一帧之前复用截图的原始 RGBA，避免重复传输与等待。
		if(Image.m_Format == CImageInfo::FORMAT_RGBA)
		{
			auto InBounds = [&](ivec2 P) {
				return static_cast<size_t>(P.x) < Image.m_Width && static_cast<size_t>(P.y) < Image.m_Height;
			};
			if(m_PendingSample && InBounds(m_PendingSample.m_Position))
			{
				const ivec2 P = m_PendingSample.m_Position;
				const auto *pPixel = Image.m_pData + (Image.m_Width * P.y + P.x) * 4;
				m_PendingSample.Publish(pPixel[0], pPixel[1], pPixel[2]);
				m_PendingSample = {};
			}
			if(m_pReadPixelColor && InBounds(m_ReadPixelPosition))
			{
				*m_pReadPixelColor = Image.PixelColor(m_ReadPixelPosition.x, m_ReadPixelPosition.y);
				m_pReadPixelColor->a = 1.f;
				m_pReadPixelColor = nullptr;
			}
		}
		screenshot_save::Finish(Image, Preview, Processor, [&](CImageInfo &&Captured, IGraphics::FScreenshotProcessor &&SaveProcessor) {
			SWarning FailureWarning;
			str_copy(FailureWarning.m_aWarningMsg, Localize("Failed to save screenshot"));
			// 本地化在主线程完成，后台只通过已有同步入口发布提示。
			return std::make_shared<screenshot_save::CSaveJob>(m_pStorage, aScreenshotName, std::move(Captured), std::move(SaveProcessor), [this, FailureWarning]() { AddWarning(FailureWarning); }); }, [this](const auto &pJob) { return m_pEngine->TryAddJob(pJob); }, [this]() {
			SWarning FailureWarning;
			str_copy(FailureWarning.m_aWarningMsg, Localize("Failed to save screenshot"));
			AddWarning(FailureWarning); }, aScreenshotName);
	}
	else
	{
		log_error("graphics", "Failed to create screenshot");
	}
}

void CGraphics_Threaded::TextureSet(CTextureHandle TextureId)
{
	dbg_assert(m_Drawing == EDrawing::NONE, "called Graphics()->TextureSet within begin");
	if(TextureId.IsValid() && !IsTextureHandleAllocated(TextureId))
	{
		if(g_Config.m_Debug)
			log_trace("graphics/texture", "Ignoring stale texture handle %d during bind.", TextureId.Id());
		TextureId.Invalidate();
	}
	m_State.m_Texture = TextureId.Id();
}

void CGraphics_Threaded::Clear(float r, float g, float b, bool ForceClearNow)
{
	if(m_ActiveRenderTarget.IsValid())
		FlushVertices();
	CCommandBuffer::SCommand_Clear Cmd;
	Cmd.m_Color.r = r;
	Cmd.m_Color.g = g;
	Cmd.m_Color.b = b;
	Cmd.m_Color.a = 0;
	Cmd.m_ForceClear = ForceClearNow;
	AddCmd(Cmd);
}

void CGraphics_Threaded::QuadsBegin()
{
	dbg_assert(m_Drawing == EDrawing::NONE, "called Graphics()->QuadsBegin twice");
	m_Drawing = EDrawing::QUADS;

	QuadsSetSubset(0, 0, 1, 1);
	QuadsSetRotation(0);
	SetColor(ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f));
}

void CGraphics_Threaded::QuadsEnd()
{
	dbg_assert(m_Drawing == EDrawing::QUADS, "called Graphics()->QuadsEnd without begin");
	FlushVertices();
	m_Drawing = EDrawing::NONE;
}

void CGraphics_Threaded::QuadsTex3DBegin()
{
	QuadsBegin();
}

void CGraphics_Threaded::QuadsTex3DEnd()
{
	dbg_assert(m_Drawing == EDrawing::QUADS, "called Graphics()->QuadsEnd without begin");
	FlushVerticesTex3D();
	m_Drawing = EDrawing::NONE;
}

void CGraphics_Threaded::TrianglesBegin()
{
	dbg_assert(m_Drawing == EDrawing::NONE, "called Graphics()->TrianglesBegin twice");
	m_Drawing = EDrawing::TRIANGLES;

	QuadsSetSubset(0, 0, 1, 1);
	QuadsSetRotation(0);
	SetColor(ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f));
}

void CGraphics_Threaded::TrianglesEnd()
{
	dbg_assert(m_Drawing == EDrawing::TRIANGLES, "called Graphics()->TrianglesEnd without begin");
	FlushVertices();
	m_Drawing = EDrawing::NONE;
}

void CGraphics_Threaded::QuadsEndKeepVertices()
{
	dbg_assert(m_Drawing == EDrawing::QUADS, "called Graphics()->QuadsEndKeepVertices without begin");
	FlushVertices(true);
	m_Drawing = EDrawing::NONE;
}

void CGraphics_Threaded::QuadsDrawCurrentVertices(bool KeepVertices)
{
	m_Drawing = EDrawing::QUADS;
	FlushVertices(KeepVertices);
	m_Drawing = EDrawing::NONE;
}

void CGraphics_Threaded::QuadsSetRotation(float Angle)
{
	m_Rotation = Angle;
}

void CGraphics_Threaded::SetColorVertex(const CColorVertex *pArray, size_t Num)
{
	dbg_assert(m_Drawing != EDrawing::NONE, "called Graphics()->SetColorVertex without begin");

	for(size_t i = 0; i < Num; ++i)
	{
		const CColorVertex &Vertex = pArray[i];
		m_aColor[Vertex.m_Index] = NormalizeColor(ColorRGBA(Vertex.m_R, Vertex.m_G, Vertex.m_B, Vertex.m_A));
	}
}

void CGraphics_Threaded::SetColor(float r, float g, float b, float a)
{
	SetColor(ColorRGBA(r, g, b, a));
}

void CGraphics_Threaded::SetColor(ColorRGBA Color)
{
	std::fill(std::begin(m_aColor), std::end(m_aColor), NormalizeColor(Color));
}

void CGraphics_Threaded::SetColor2(ColorRGBA First, ColorRGBA Second)
{
	dbg_assert(m_Drawing == EDrawing::LINES, "Called Graphics()->SetColor2 while not drawing lines");

	m_aColor[0] = NormalizeColor(First);
	m_aColor[1] = NormalizeColor(Second);
}

void CGraphics_Threaded::SetColor4Raw(ColorRGBA TopLeft, ColorRGBA TopRight, ColorRGBA BottomLeft, ColorRGBA BottomRight)
{
	m_aColor[0] = NormalizeColor(TopLeft);
	m_aColor[1] = NormalizeColor(TopRight);
	m_aColor[2] = NormalizeColor(BottomRight);
	m_aColor[3] = NormalizeColor(BottomLeft);
}

void CGraphics_Threaded::SetColor4(ColorRGBA TopLeft, ColorRGBA TopRight, ColorRGBA BottomLeft, ColorRGBA BottomRight)
{
	dbg_assert(m_Drawing == EDrawing::QUADS || m_Drawing == EDrawing::TRIANGLES, "Called Graphics()->SetColor4 while not drawing quads or triangles");

	SetColor4Raw(TopLeft, TopRight, BottomLeft, BottomRight);
}

void CGraphics_Threaded::ChangeColorOfQuadVertices(size_t QuadOffset, unsigned char r, unsigned char g, unsigned char b, unsigned char a)
{
	const CCommandBuffer::SColor Color(r, g, b, a);
	const size_t VertNum = ExpandQuadVertices() ? 6 : 4;
	if(!GraphicsCanRecolorQuad(QuadOffset, m_NumVertices, VertNum))
		return;
	for(size_t i = 0; i < VertNum; ++i)
	{
		m_Vertices.Data()[QuadOffset * VertNum + i].m_Color = Color;
	}
}

void CGraphics_Threaded::QuadsSetSubset(float TlU, float TlV, float BrU, float BrV)
{
	m_aTexture[0].u = TlU;
	m_aTexture[1].u = BrU;
	m_aTexture[0].v = TlV;
	m_aTexture[1].v = TlV;

	m_aTexture[3].u = TlU;
	m_aTexture[2].u = BrU;
	m_aTexture[3].v = BrV;
	m_aTexture[2].v = BrV;
}

void CGraphics_Threaded::QuadsSetSubsetFree(
	float x0, float y0, float x1, float y1,
	float x2, float y2, float x3, float y3, int Index)
{
	m_aTexture[0].u = x0;
	m_aTexture[0].v = y0;
	m_aTexture[1].u = x1;
	m_aTexture[1].v = y1;
	m_aTexture[2].u = x2;
	m_aTexture[2].v = y2;
	m_aTexture[3].u = x3;
	m_aTexture[3].v = y3;
	m_CurIndex = Index;
}

void CGraphics_Threaded::QuadsDraw(CQuadItem *pArray, int Num)
{
	if(Num <= 0 || pArray == nullptr)
		return;
	for(int i = 0; i < Num; ++i)
	{
		pArray[i].m_X -= pArray[i].m_Width / 2;
		pArray[i].m_Y -= pArray[i].m_Height / 2;
	}

	QuadsDrawTL(pArray, Num);
}

template<typename TVertex, typename TItem>
void CGraphics_Threaded::DrawImmediateQuads(SImmediateVertices<TVertex> &Vertices, const TItem *pItems, size_t Count)
{
	constexpr bool Tex3D = std::is_same_v<TVertex, CCommandBuffer::SVertexTex3DStream>;
	constexpr bool Freeform = std::is_same_v<TItem, CFreeformItem>;
	constexpr bool Explicit = std::is_same_v<TItem, TQuadVertices>;
	static_assert(Freeform || Explicit || std::is_same_v<TItem, CQuadItem>);
	dbg_assert(m_Drawing == EDrawing::QUADS || (Freeform && m_Drawing == EDrawing::TRIANGLES), "called quad drawing without begin");
	if(!pItems || !Count)
		return;

	const bool Triangles = ExpandQuadVertices() || (Freeform && m_Drawing == EDrawing::TRIANGLES);
	const int VerticesPerQuad = Triangles ? 6 : 4;
	float Layer = 0.0f;
	if constexpr(Tex3D)
		Layer = Uses2DTextureArrays() ? m_CurIndex : (m_CurIndex + 0.5f) / 256.0f;
	const auto WriteVertex = [&](TVertex &Vertex, float X, float Y, int Corner) {
		Vertex.m_Pos = vec2(X, Y);
		Vertex.m_Tex = m_aTexture[Corner];
		if constexpr(Tex3D)
			Vertex.m_Tex.w = Layer;
		Vertex.m_Color = m_aColor[Corner];
	};
	const auto Flush = [&] {
		if constexpr(Tex3D)
			FlushVerticesTex3D();
		else
			FlushVertices();
	};
	const auto Write = [&](size_t Offset, int Batch) {
		const int VertexCount = Batch * VerticesPerQuad;
		auto *pDst = Vertices.Prepare(m_FrameCommands.Current(), m_NumVertices, VertexCount) + m_NumVertices;
		const auto *pSrc = pItems + Offset;
		if constexpr(Explicit)
		{
			static_assert(sizeof(TQuadVertices) == 4 * sizeof(TVertex));
			if(!Triangles)
			{
				mem_copy(pDst, pSrc, Batch * sizeof(TQuadVertices));
				CommitGraphicsVertices(VertexCount, m_NumVertices, Flush);
				return;
			}
		}
		for(int i = 0; i < Batch; ++i, pDst += VerticesPerQuad)
		{
			const auto &Item = pSrc[i];
			if constexpr(Explicit)
				mem_copy(pDst, &Item, sizeof(Item));
			else if constexpr(Freeform)
			{
				// 自由四边形按 0,1,3,2 走周界，UV 和颜色跟随原角点。
				WriteVertex(pDst[0], Item.m_X0, Item.m_Y0, 0);
				WriteVertex(pDst[1], Item.m_X1, Item.m_Y1, 1);
				WriteVertex(pDst[2], Item.m_X3, Item.m_Y3, 3);
				WriteVertex(pDst[3], Item.m_X2, Item.m_Y2, 2);
			}
			else
			{
				const float Right = Item.m_X + Item.m_Width;
				const float Bottom = Item.m_Y + Item.m_Height;
				WriteVertex(pDst[0], Item.m_X, Item.m_Y, 0);
				WriteVertex(pDst[1], Right, Item.m_Y, 1);
				WriteVertex(pDst[2], Right, Bottom, 2);
				WriteVertex(pDst[3], Item.m_X, Bottom, 3);
				if(m_Rotation != 0.0f)
					Rotate(vec2(Item.m_X + Item.m_Width / 2, Item.m_Y + Item.m_Height / 2), pDst, 4);
			}
			// 变换和纹理层只计算四次。三角形模式复用相同的两个对角顶点。
			if(Triangles)
			{
				pDst[5] = pDst[3];
				pDst[4] = pDst[2];
				pDst[3] = pDst[0];
			}
		}
		CommitGraphicsVertices(VertexCount, m_NumVertices, Flush);
	};
	WriteGraphicsVertexBatches(Count, VerticesPerQuad, m_NumVertices, Write, Flush);
}

void CGraphics_Threaded::QuadsDrawTL(const CQuadItem *pArray, int Num)
{
	if(Num > 0)
		DrawImmediateQuads(m_Vertices, pArray, Num);
}

void CGraphics_Threaded::QuadsTex3DDrawTL(const CQuadItem *pArray, int Num)
{
	if(Num > 0)
		DrawImmediateQuads(m_VerticesTex3D, pArray, Num);
}

void CGraphics_Threaded::QuadsDrawFreeform(const CFreeformItem *pArray, int Num)
{
	if(Num > 0)
		DrawImmediateQuads(m_Vertices, pArray, Num);
}

void CGraphics_Threaded::QuadsDrawVertices(std::span<const TQuadVertices> Quads)
{
	DrawImmediateQuads(m_Vertices, Quads.data(), Quads.size());
}

void CGraphics_Threaded::TrianglesDrawSolid(std::span<const SSolidTriangleList> Lists)
{
	dbg_assert(m_Drawing == EDrawing::TRIANGLES && m_State.m_Texture < 0, "solid triangles require untextured TrianglesBegin");
	size_t Total = 0;
	for(const auto &List : Lists)
		Total += List.m_Triangles.size();
	size_t Offset = 0;
	WriteSolidPrimitives<EPrimitiveType::TRIANGLES>(Total, [&](size_t, size_t Count, auto Emit) {
		while(Count)
		{
			const auto &List = Lists.front();
			const size_t Take = std::min(Count, List.m_Triangles.size() - Offset);
			for(const auto &Triangle : List.m_Triangles.subspan(Offset, Take))
			{
				for(const auto &Vertex : Triangle)
					Emit(List.m_Origin + Vertex.m_Pos, Vertex.m_Color);
			}
			Count -= Take;
			Offset += Take;
			if(Offset == List.m_Triangles.size())
			{
				Offset = 0;
				Lists = Lists.subspan(1);
			}
		}
	});
}

void CGraphics_Threaded::QuadsDrawSolid(std::span<const TSolidQuad> Quads)
{
	dbg_assert(m_Drawing == EDrawing::QUADS, "solid quads outside of QuadsBegin");
	if(!m_SolidStream || m_pHudCapture || m_State.m_Texture >= 0 || ExpandQuadVertices())
	{
		IGraphics::QuadsDrawSolid(Quads);
		return;
	}
	if(Quads.empty())
		return;
	if(m_NumVertices)
		FlushVertices();
	static_assert(sizeof(TSolidQuad) == 4 * sizeof(GL_SSolidVertex));
	static_assert(alignof(GL_SSolidVertex) == alignof(CCommandBuffer::SVertex));
	while(!Quads.empty())
	{
		const auto Batch = Quads.first(std::min<size_t>(Quads.size(), CCommandBuffer::MAX_VERTICES / 4));
		CCommandBuffer::SCommand_Render Cmd;
		Cmd.m_State = m_State;
		Cmd.m_PrimType = EPrimitiveType::QUADS;
		Cmd.m_PrimCount = static_cast<unsigned>(Batch.size());
		AddCmdWithData(Cmd, Cmd.m_pSolid, Batch.size_bytes());
		mem_copy(Cmd.m_pSolid, Batch.data(), Batch.size_bytes());
		Quads = Quads.subspan(Batch.size());
	}
}

namespace
{
	// 在 GPU 实际使用的裁剪空间判定，反向投影和负缩放也适用。
	// 离屏目标可能另有缩放，不能直接使用窗口像素推断其裁剪区。
	class CSpriteClip
	{
		float m_Left = -1.f, m_Right = 1.f, m_Top = -1.f, m_Bottom = 1.f;

		bool Outside(float X, float Y, float HalfX, float HalfY) const
		{
			return X + HalfX < m_Left || X - HalfX > m_Right || Y + HalfY < m_Top || Y - HalfY > m_Bottom;
		}

	public:
		CSpriteClip(const CCommandBuffer::SState &State, int Width, int Height, bool Offscreen)
		{
			if(State.m_ClipEnable && !Offscreen && Width > 0 && Height > 0)
			{
				const float PixelX = 2.f / Width;
				const float PixelY = 2.f / Height;
				m_Left = State.m_ClipX * PixelX - 1.f - PixelX;
				m_Right = (State.m_ClipX + State.m_ClipW) * PixelX - 1.f + PixelX;
				m_Bottom = 1.f - State.m_ClipY * PixelY + PixelY;
				m_Top = 1.f - (State.m_ClipY + State.m_ClipH) * PixelY - PixelY;
			}
		}

		bool Excludes(const CCommandBuffer::SCommand_RenderQuadContainerEx::SLayer &Layer) const
		{
			const vec4 &P = Layer.m_Projection;
			const vec4 &G = Layer.m_Geometry;
			if(P.x == 0.f)
			{
				// 直接记录端点的图集切片，左右与上下均可能翻转。
				return (P.z < m_Left && G.x < m_Left) || (P.z > m_Right && G.x > m_Right) ||
				       (P.w < m_Top && G.y < m_Top) || (P.w > m_Bottom && G.y > m_Bottom);
			}
			if(!Outside(P.z, P.w, 0.f, 0.f))
				return false;
			// 旋转发生在缩放之前。用半宽与半高之和覆盖所有角度，留出浮点舍入余量。
			const float Radius = std::abs(G.x) + std::abs(G.y);
			const float HalfX = std::abs(P.x) * (G.z == 0.f ? std::abs(G.x) : Radius);
			const float HalfY = std::abs(P.y) * (G.z == 0.f ? std::abs(G.y) : Radius);
			return Outside(P.z, P.w, HalfX * 1.00001f + 0.00001f, HalfY * 1.00001f + 0.00001f);
		}

		bool Excludes(vec4 P, vec2 Center, vec2 Half) const
		{
			// 世界坐标较大而观察范围很小时，按投影前的量级放宽判断，不能只用固定像素误差。
			const float X = P.x * Center.x;
			const float Y = P.y * Center.y;
			const float MarginX = (std::abs(X) + std::abs(P.z) + 1.f) * 0.00001f;
			const float MarginY = (std::abs(Y) + std::abs(P.w) + 1.f) * 0.00001f;
			return Outside(X + P.z, Y + P.w, std::abs(P.x) * Half.x * 1.00001f + MarginX,
				std::abs(P.y) * Half.y * 1.00001f + MarginY);
		}
	};
}

bool CCommandBuffer::ExtendMaterialGrid(SCommand_RenderQuadContainerEx::SBatch &Batch, unsigned Extra, unsigned Capacity)
{
	const unsigned Used = Batch.GridVectorCount();
	if(Batch.m_Count >= SCommand_RenderQuadContainerEx::MAX_LAYERS || Used + Extra > Capacity ||
		reinterpret_cast<const unsigned char *>(Batch.m_pGridData + Used) != m_DataBuffer.DataPtr() + m_DataBuffer.DataUsed())
		return false;
	return m_DataBuffer.Alloc(Extra * sizeof(vec4), alignof(vec4)) != nullptr;
}

void CGraphics_Threaded::QuadsDrawMaterial(const SMaterialGrid &Grid)
{
	if(!Grid.Valid())
		return;
	const vec4 Projection = m_State.ScreenTransform();
	if(!m_pHudCapture)
	{
		if(EmptySpriteTexture(m_State.m_Texture))
			return;
		const CSpriteClip Clip(m_State, ScreenWidth(), ScreenHeight(), m_ActiveRenderTarget.IsValid());
		const vec2 Half((std::abs(Grid.m_X.x) + std::abs(Grid.m_Y.x)) * 0.5f, (std::abs(Grid.m_X.y) + std::abs(Grid.m_Y.y)) * 0.5f);
		if(Clip.Excludes(Projection, Grid.m_Origin + (Grid.m_X + Grid.m_Y) * 0.5f, Half))
			return;
	}
	// 单色四边形直接携带独立的原始浮点颜色，连续变色也不必扩展色表。
	const auto [pData, Selector] = BeginMaterialInstance(Grid.m_Samples, 0, Projection);
	if(!pData)
	{
		IGraphics::QuadsDrawMaterial(Grid);
		return;
	}
	pData[0] = vec4(Grid.m_X.x, Grid.m_X.y, Grid.m_Y.x, Grid.m_Y.y);
	pData[1] = vec4(Grid.m_Origin.x, Grid.m_Origin.y, Grid.m_Alpha, Selector);
	if(Grid.m_Samples.m_Layout == SMaterialSamples::ELayout::SOLID)
		mem_copy(pData + 2, Grid.m_Samples.m_Colors.data(), sizeof(vec4));
}

void CGraphics_Threaded::QuadsDrawTrail(const SMaterialTrail &Trail)
{
	if(!Trail.m_Steps)
		return;
	const vec4 Projection = m_State.ScreenTransform();
	if(!m_pHudCapture)
	{
		if(EmptySpriteTexture(m_State.m_Texture))
			return;
		// 连同两端之间全部旋转姿态一起判断。本体在画面外时，较早的样本仍可能可见。
		const CSpriteClip Clip(m_State, ScreenWidth(), ScreenHeight(), m_ActiveRenderTarget.IsValid());
		const float Extent = std::abs(Trail.m_Size.x) + std::abs(Trail.m_Size.y);
		const vec2 Half((Extent + std::abs(Trail.m_Delta.x)) * 0.5f, (Extent + std::abs(Trail.m_Delta.y)) * 0.5f);
		if(Clip.Excludes(Projection, Trail.m_Center - Trail.m_Delta * 0.5f, Half))
			return;
	}
	// 只在主屏普通透明混合下剔除。保留 HUD 捕获、离屏目标和覆盖写入的全部几何。
	const bool DiscardTransparent = !m_pHudCapture && !m_In3DPass && !m_ActiveRenderTarget.IsValid() && m_State.m_BlendMode == EBlendMode::ALPHA &&
					Trail.m_Alpha >= 0.f && Trail.m_Alpha <= 1.f && Trail.m_Weight >= 0.f && Trail.m_Weight <= 1.f &&
					Trail.m_Tint.a >= 0.f && Trail.m_Tint.a <= 1.f &&
					std::isfinite(Trail.m_Tint.r) && std::isfinite(Trail.m_Tint.g) && std::isfinite(Trail.m_Tint.b);
	const auto [pData, Selector] = Trail.m_Steps <= 16 ? BeginMaterialInstance({1, {}}, Trail.m_Steps, Projection) : SMaterialInstance{};
	if(!pData)
	{
		// 超长拖影也可能逐个样本交回 GPU。仅当设备不用材质网格时才能按 CPU 量化结果剔除。
		DrawTrailSamples(Trail, DiscardTransparent && !m_MaterialGridVectors);
		return;
	}
	pData[0] = vec4(Trail.m_Center.x, Trail.m_Center.y, Trail.m_Size.x, Trail.m_Size.y);
	pData[1] = vec4(Trail.m_Delta.x, Trail.m_Delta.y, Trail.m_Angle, Trail.m_Rotation);
	pData[2] = vec4(Trail.m_Tint.r, Trail.m_Tint.g, Trail.m_Tint.b, Trail.m_Tint.a);
	pData[3] = vec4(Trail.m_Alpha, Trail.m_Weight, DiscardTransparent ? 1.f : 0.f, Selector);
}

CGraphics_Threaded::SMaterialInstance CGraphics_Threaded::BeginMaterialInstance(const SMaterialSamples &Samples, unsigned TrailSteps, const vec4 &Projection)
{
	using TCommand = CCommandBuffer::SCommand_RenderQuadContainerEx;
	using TBatch = TCommand::SBatch;
	static_assert(sizeof(ColorRGBA) == sizeof(vec4) && sizeof(vec4) == 4 * sizeof(float));
	// 捕获中的 HUD 必须保留可重放的顶点。容量不足时保持原网格密度和残影样本数。
	const unsigned Divisions = Samples.m_Divisions;
	const auto Colors = Samples.m_Layout == TBatch::ELayout::SOLID ? std::span<const ColorRGBA>() : Samples.m_Colors;
	const unsigned PaletteSize = static_cast<unsigned>(Colors.size());
	const unsigned Stride = TBatch::RecordSize(TrailSteps, Samples.m_Layout);
	const unsigned Vectors = 2 + PaletteSize + Stride;
	if(Vectors > m_MaterialGridVectors || m_pHudCapture || m_State.m_Texture < 0)
		return {};
	if(m_NumVertices)
		FlushVertices();

	TCommand Cmd{};
	Cmd.m_State = m_State;
	Cmd.m_DrawNum = 6 * Divisions * Divisions;
	auto *pBuffer = m_FrameCommands.Current();
	auto *pLast = pBuffer->PreviousSprite(Cmd, true);
	auto *pBatch = pLast ? pLast->m_pBatch : nullptr;
	unsigned Slot = pBatch ? pBatch->TextureSlot(m_State.m_Texture) : 0;
	unsigned View = 0;
	unsigned Palette = 0;
	if(pBatch && pBatch->m_TrailSteps == TrailSteps && pBatch->m_GridLayout == Samples.m_Layout && Slot < m_MaterialTextureSlots)
	{
		const auto *pData = pBatch->m_pGridData;
		const unsigned Start = pBatch->GridStart();
		while(View < pBatch->m_NumProjections && mem_comp(pData + Start - 1 - View, &Projection, sizeof(vec4)) != 0)
			++View;
		if(PaletteSize)
		{
			// 先查上一个实例。同一地址的颜色可能已被改写，不能只比较指针。
			const auto Match = [&](unsigned Index) {
				return mem_comp(pData + 1 + Index * PaletteSize, Colors.data(), Colors.size_bytes()) == 0;
			};
			const unsigned Last = pBatch->m_LastPalette;
			if(Match(Last))
				Palette = Last;
			else
				while(Palette < pBatch->m_NumPalettes && (Palette == Last || !Match(Palette)))
					++Palette;
		}
		const unsigned Extra = (View == pBatch->m_NumProjections ? 1u : 0u) + (Palette == pBatch->m_NumPalettes ? PaletteSize : 0u);
		// 先预留完整空间，失败时上一批的头、记录和纹理编号全部保持有效。
		if(View >= TBatch::MAX_TABLE_ENTRIES || Palette >= TBatch::MAX_TABLE_ENTRIES ||
			!pBuffer->ExtendMaterialGrid(*pBatch, Stride + Extra, m_MaterialGridVectors))
			pBatch = nullptr;
		else if(Extra)
		{
			auto *pInsert = pBatch->m_pGridData + Start - pBatch->m_NumProjections;
			mem_move(pInsert + Extra, pInsert, (pBatch->m_NumProjections + Stride * pBatch->m_Count) * sizeof(vec4));
		}
	}
	else
		pBatch = nullptr;

	if(!pBatch)
	{
		AddCmdWithData(Cmd, Cmd.m_pBatch, sizeof(TBatch) + Vectors * sizeof(vec4));
		pBatch = new(Cmd.m_pBatch) TBatch{};
		Slot = View = Palette = 0;
		pBatch->m_GridDivisions = Divisions;
		pBatch->m_GridLayout = Samples.m_Layout;
		pBatch->m_TrailSteps = TrailSteps;
		pBatch->m_pGridData = reinterpret_cast<vec4 *>(pBatch + 1);
		pBatch->m_pGridData[0] = vec4(static_cast<float>(Divisions), static_cast<float>(TrailSteps), pBatch->GridSampling(), 0);
		m_FrameCommands.Current()->AddRenderCalls(1);
	}
	if(Slot == pBatch->m_NumTextures)
		pBatch->m_aTextures[pBatch->m_NumTextures++] = m_State.m_Texture;
	if(PaletteSize && Palette == pBatch->m_NumPalettes)
	{
		mem_copy(pBatch->m_pGridData + 1 + Palette * PaletteSize, Colors.data(), Colors.size_bytes());
		++pBatch->m_NumPalettes;
	}
	pBatch->m_LastPalette = static_cast<unsigned char>(Palette);
	if(View == pBatch->m_NumProjections)
	{
		// 新投影插入表头，着色器从表尾倒数，已有实例的索引无需重写。
		pBatch->m_pGridData[1 + pBatch->m_NumPalettes * PaletteSize] = Projection;
		++pBatch->m_NumProjections;
	}
	pBatch->m_pGridData[0].w = pBatch->GridHeader();
	auto *pInstance = pBatch->m_pGridData + pBatch->GridVectorCount();
	++pBatch->m_Count;
	// 低三位为纹理，随后三位为视图，其余为色表向量偏移。整数可由 float 精确表示。
	return {pInstance, static_cast<float>(Slot | (View << 3) | ((Palette * PaletteSize) << 6))};
}

void CGraphics_Threaded::QuadsText(float x, float y, float Size, const char *pText)
{
	float StartX = x;

	while(*pText)
	{
		char c = *pText;
		pText++;

		if(c == '\n')
		{
			x = StartX;
			y += Size;
		}
		else
		{
			QuadsSetSubset(
				(c % 16) / 16.0f,
				(c / 16) / 16.0f,
				(c % 16) / 16.0f + 1.0f / 16.0f,
				(c / 16) / 16.0f + 1.0f / 16.0f);

			CQuadItem QuadItem(x, y, Size, Size);
			QuadsDrawTL(&QuadItem, 1);
			x += Size / 2;
		}
	}
}

float CGraphics_Threaded::RoundedRectAntialiasSize() const
{
	const float MappedWidth = absolute(m_State.m_ScreenBR.x - m_State.m_ScreenTL.x);
	const float MappedHeight = absolute(m_State.m_ScreenBR.y - m_State.m_ScreenTL.y);
	if(MappedWidth <= 0.0f || MappedHeight <= 0.0f || ScreenWidth() <= 0 || ScreenHeight() <= 0)
		return 0.0f;
	return std::max(MappedWidth / (float)ScreenWidth(), MappedHeight / (float)ScreenHeight()) * RECT_ANTIALIAS_PIXEL_SIZE;
}

void CGraphics_Threaded::DrawRectExtAntialias(float x, float y, float w, float h, float r, int Corners, ColorRGBA Color, bool ResolveGeometry)
{
	if(ResolveGeometry && Corners != 0 && r > 0.0f)
	{
		const SRoundedRectGeometry Geometry = ResolveRoundedRectGeometry(x, y, w, h, r, RoundedRectAntialiasSize() / RECT_ANTIALIAS_PIXEL_SIZE);
		x = Geometry.m_X;
		y = Geometry.m_Y;
		w = Geometry.m_W;
		h = Geometry.m_H;
		r = Geometry.m_Rounding;
	}
	if(Corners == 0 || r <= 0.0f || Color.a <= 0.0f)
		return;

	// 这里只补外缘羽化，形状必须和调用方已经画好的那一块完全一致：无 SDF 时填充走
	// DrawRect/DrawRectExt、边框走固定方向表，两者都是圆弧，而且都不做连续曲率的
	// 沿边生长。若这里按全局配置再生长一次，羽化边会落在形状外 0.3–1.3 倍半径处，
	// 看起来是一圈脱离面板的软边；HUD 边框也走这条路径，同样会错位。
	// 连续曲率的形状只由携带显式参数的路径决定（SDF 片元、离屏掩码顶点）。
	const float Inset = r;
	const float AntialiasSize = std::min(RoundedRectAntialiasSize(), Inset);
	if(AntialiasSize <= 0.0f)
		return;

	CCommandBuffer::SColor aOldColor[4];
	std::copy(std::begin(m_aColor), std::end(m_aColor), std::begin(aOldColor));

	const ColorRGBA TransparentColor = ColorWithAlpha(Color, 0.0f);
	const float TopX = (Corners & CORNER_TL) ? x + Inset : x;
	const float TopWidth = ((Corners & CORNER_TR) ? x + w - Inset : x + w) - TopX;
	if(TopWidth > 0.0f && (Corners & CORNER_T))
	{
		SetColor4(TransparentColor, TransparentColor, Color, Color);
		CQuadItem Quad(TopX, y - AntialiasSize, TopWidth, AntialiasSize);
		QuadsDrawTL(&Quad, 1);
	}

	const float BottomX = (Corners & CORNER_BL) ? x + Inset : x;
	const float BottomWidth = ((Corners & CORNER_BR) ? x + w - Inset : x + w) - BottomX;
	if(BottomWidth > 0.0f && (Corners & CORNER_B))
	{
		SetColor4(Color, Color, TransparentColor, TransparentColor);
		CQuadItem Quad(BottomX, y + h, BottomWidth, AntialiasSize);
		QuadsDrawTL(&Quad, 1);
	}

	const float LeftY = (Corners & CORNER_TL) ? y + Inset : y;
	const float LeftHeight = ((Corners & CORNER_BL) ? y + h - Inset : y + h) - LeftY;
	if(LeftHeight > 0.0f && (Corners & CORNER_L))
	{
		SetColor4(TransparentColor, Color, TransparentColor, Color);
		CQuadItem Quad(x - AntialiasSize, LeftY, AntialiasSize, LeftHeight);
		QuadsDrawTL(&Quad, 1);
	}

	const float RightY = (Corners & CORNER_TR) ? y + Inset : y;
	const float RightHeight = ((Corners & CORNER_BR) ? y + h - Inset : y + h) - RightY;
	if(RightHeight > 0.0f && (Corners & CORNER_R))
	{
		SetColor4(Color, TransparentColor, Color, TransparentColor);
		CQuadItem Quad(x + w, RightY, AntialiasSize, RightHeight);
		QuadsDrawTL(&Quad, 1);
	}

	const float OuterRadius = Inset + AntialiasSize;
	const int NumSegments = RoundedRectSegmentCount();
	IGraphics::CFreeformItem aFreeform[RECT_CORNER_SEGMENTS * 4];
	size_t NumItems = 0;

	for(int Segment = 0; Segment < NumSegments; ++Segment)
	{
		// 圆弧方向表：第 0 个采样点落在竖直边上，最后一个落在水平边上，
		// 与 DrawRectExt 使用的那张缓存方向表同源。
		const float StartAngle = (float)Segment / (float)NumSegments * (float)pi * 0.5f;
		const float EndAngle = (float)(Segment + 1) / (float)NumSegments * (float)pi * 0.5f;
		const vec2 DirectionStart(std::cos(StartAngle), std::sin(StartAngle));
		const vec2 DirectionEnd(std::cos(EndAngle), std::sin(EndAngle));

		if(Corners & CORNER_TL)
			aFreeform[NumItems++] = RoundedRectAntialiasSegment(x + Inset, y + Inset, Inset, OuterRadius, DirectionStart, DirectionEnd, -1.0f, -1.0f);
		if(Corners & CORNER_TR)
			aFreeform[NumItems++] = RoundedRectAntialiasSegment(x + w - Inset, y + Inset, Inset, OuterRadius, DirectionStart, DirectionEnd, 1.0f, -1.0f);
		if(Corners & CORNER_BL)
			aFreeform[NumItems++] = RoundedRectAntialiasSegment(x + Inset, y + h - Inset, Inset, OuterRadius, DirectionStart, DirectionEnd, -1.0f, 1.0f);
		if(Corners & CORNER_BR)
			aFreeform[NumItems++] = RoundedRectAntialiasSegment(x + w - Inset, y + h - Inset, Inset, OuterRadius, DirectionStart, DirectionEnd, 1.0f, 1.0f);
	}

	if(NumItems > 0)
	{
		SetColor4(Color, TransparentColor, Color, TransparentColor);
		QuadsDrawFreeform(aFreeform, NumItems);
	}

	std::copy(std::begin(aOldColor), std::end(aOldColor), std::begin(m_aColor));
}

void CGraphics_Threaded::DrawRectExt(float x, float y, float w, float h, float r, int Corners)
{
	// 半径为零时，中心四边形已经覆盖整个矩形，四条边和四个角都没有面积。
	if(r == 0.0f)
	{
		const CQuadItem Quad(x, y, w, h);
		QuadsDrawTL(&Quad, 1);
		return;
	}
	if(Corners != 0 && r > 0.0f)
	{
		const SRoundedRectGeometry Geometry = ResolveRoundedRectGeometry(x, y, w, h, r, RoundedRectAntialiasSize() / RECT_ANTIALIAS_PIXEL_SIZE);
		x = Geometry.m_X;
		y = Geometry.m_Y;
		w = Geometry.m_W;
		h = Geometry.m_H;
		r = Geometry.m_Rounding;
	}
	const int NumSegments = RoundedRectSegmentCount();
	const vec2 *pDirections = m_RoundedRectDirections.Get(NumSegments);
	IGraphics::CFreeformItem aFreeform[RECT_CORNER_SEGMENTS * 4];
	size_t NumItems = 0;

	for(int i = 0; i < NumSegments; i += 2)
	{
		const float Ca1 = pDirections[i].x;
		const float Ca2 = pDirections[i + 1].x;
		const float Ca3 = pDirections[i + 2].x;
		const float Sa1 = pDirections[i].y;
		const float Sa2 = pDirections[i + 1].y;
		const float Sa3 = pDirections[i + 2].y;

		if(Corners & CORNER_TL)
			aFreeform[NumItems++] = IGraphics::CFreeformItem(
				x + r, y + r,
				x + (1 - Ca1) * r, y + (1 - Sa1) * r,
				x + (1 - Ca3) * r, y + (1 - Sa3) * r,
				x + (1 - Ca2) * r, y + (1 - Sa2) * r);

		if(Corners & CORNER_TR)
			aFreeform[NumItems++] = IGraphics::CFreeformItem(
				x + w - r, y + r,
				x + w - r + Ca1 * r, y + (1 - Sa1) * r,
				x + w - r + Ca3 * r, y + (1 - Sa3) * r,
				x + w - r + Ca2 * r, y + (1 - Sa2) * r);

		if(Corners & CORNER_BL)
			aFreeform[NumItems++] = IGraphics::CFreeformItem(
				x + r, y + h - r,
				x + (1 - Ca1) * r, y + h - r + Sa1 * r,
				x + (1 - Ca3) * r, y + h - r + Sa3 * r,
				x + (1 - Ca2) * r, y + h - r + Sa2 * r);

		if(Corners & CORNER_BR)
			aFreeform[NumItems++] = IGraphics::CFreeformItem(
				x + w - r, y + h - r,
				x + w - r + Ca1 * r, y + h - r + Sa1 * r,
				x + w - r + Ca3 * r, y + h - r + Sa3 * r,
				x + w - r + Ca2 * r, y + h - r + Sa2 * r);
	}
	QuadsDrawFreeform(aFreeform, NumItems);

	CQuadItem aQuads[9];
	NumItems = 0;
	aQuads[NumItems++] = CQuadItem(x + r, y + r, w - r * 2, h - r * 2); // center
	aQuads[NumItems++] = CQuadItem(x + r, y, w - r * 2, r); // top
	aQuads[NumItems++] = CQuadItem(x + r, y + h - r, w - r * 2, r); // bottom
	aQuads[NumItems++] = CQuadItem(x, y + r, r, h - r * 2); // left
	aQuads[NumItems++] = CQuadItem(x + w - r, y + r, r, h - r * 2); // right

	if(!(Corners & CORNER_TL))
		aQuads[NumItems++] = CQuadItem(x, y, r, r);
	if(!(Corners & CORNER_TR))
		aQuads[NumItems++] = CQuadItem(x + w, y, -r, r);
	if(!(Corners & CORNER_BL))
		aQuads[NumItems++] = CQuadItem(x, y + h, r, -r);
	if(!(Corners & CORNER_BR))
		aQuads[NumItems++] = CQuadItem(x + w, y + h, -r, -r);

	QuadsDrawTL(aQuads, NumItems);
	DrawRectExtAntialias(x, y, w, h, r, Corners, CommandColorToColorRGBA(m_aColor[0]), false);
}

void CGraphics_Threaded::DrawRectExt4Antialias(float x, float y, float w, float h, float r, int Corners, ColorRGBA ColorTopLeft, ColorRGBA ColorTopRight, ColorRGBA ColorBottomLeft, ColorRGBA ColorBottomRight, bool ResolveGeometry)
{
	if(ResolveGeometry && Corners != 0 && r > 0.0f)
	{
		const SRoundedRectGeometry Geometry = ResolveRoundedRectGeometry(x, y, w, h, r, RoundedRectAntialiasSize() / RECT_ANTIALIAS_PIXEL_SIZE);
		x = Geometry.m_X;
		y = Geometry.m_Y;
		w = Geometry.m_W;
		h = Geometry.m_H;
		r = Geometry.m_Rounding;
	}
	if(Corners == 0 || r <= 0.0f)
		return;

	const float AntialiasSize = std::min(RoundedRectAntialiasSize(), r);
	if(AntialiasSize <= 0.0f)
		return;

	CCommandBuffer::SColor aOldColor[4];
	std::copy(std::begin(m_aColor), std::end(m_aColor), std::begin(aOldColor));

	const ColorRGBA TransparentTopLeft = ColorWithAlpha(ColorTopLeft, 0.0f);
	const ColorRGBA TransparentTopRight = ColorWithAlpha(ColorTopRight, 0.0f);
	const ColorRGBA TransparentBottomLeft = ColorWithAlpha(ColorBottomLeft, 0.0f);
	const ColorRGBA TransparentBottomRight = ColorWithAlpha(ColorBottomRight, 0.0f);

	const float TopX = (Corners & CORNER_TL) ? x + r : x;
	const float TopWidth = ((Corners & CORNER_TR) ? x + w - r : x + w) - TopX;
	if(TopWidth > 0.0f && (Corners & CORNER_T) && (ColorTopLeft.a > 0.0f || ColorTopRight.a > 0.0f))
	{
		SetColor4(TransparentTopLeft, TransparentTopRight, ColorTopLeft, ColorTopRight);
		CQuadItem Quad(TopX, y - AntialiasSize, TopWidth, AntialiasSize);
		QuadsDrawTL(&Quad, 1);
	}

	const float BottomX = (Corners & CORNER_BL) ? x + r : x;
	const float BottomWidth = ((Corners & CORNER_BR) ? x + w - r : x + w) - BottomX;
	if(BottomWidth > 0.0f && (Corners & CORNER_B) && (ColorBottomLeft.a > 0.0f || ColorBottomRight.a > 0.0f))
	{
		SetColor4(ColorBottomLeft, ColorBottomRight, TransparentBottomLeft, TransparentBottomRight);
		CQuadItem Quad(BottomX, y + h, BottomWidth, AntialiasSize);
		QuadsDrawTL(&Quad, 1);
	}

	const float LeftY = (Corners & CORNER_TL) ? y + r : y;
	const float LeftHeight = ((Corners & CORNER_BL) ? y + h - r : y + h) - LeftY;
	if(LeftHeight > 0.0f && (Corners & CORNER_L) && (ColorTopLeft.a > 0.0f || ColorBottomLeft.a > 0.0f))
	{
		SetColor4(TransparentTopLeft, ColorTopLeft, TransparentBottomLeft, ColorBottomLeft);
		CQuadItem Quad(x - AntialiasSize, LeftY, AntialiasSize, LeftHeight);
		QuadsDrawTL(&Quad, 1);
	}

	const float RightY = (Corners & CORNER_TR) ? y + r : y;
	const float RightHeight = ((Corners & CORNER_BR) ? y + h - r : y + h) - RightY;
	if(RightHeight > 0.0f && (Corners & CORNER_R) && (ColorTopRight.a > 0.0f || ColorBottomRight.a > 0.0f))
	{
		SetColor4(ColorTopRight, TransparentTopRight, ColorBottomRight, TransparentBottomRight);
		CQuadItem Quad(x + w, RightY, AntialiasSize, RightHeight);
		QuadsDrawTL(&Quad, 1);
	}

	const float OuterRadius = r + AntialiasSize;
	const int NumSegments = RoundedRectSegmentCount();
	const vec2 *pDirections = m_RoundedRectDirections.Get(NumSegments);
	auto DrawCorner = [&](int Corner, ColorRGBA CornerColor, float CenterX, float CenterY, float XDirection, float YDirection) {
		if(!(Corners & Corner) || CornerColor.a <= 0.0f)
			return;

		IGraphics::CFreeformItem aFreeform[RECT_CORNER_SEGMENTS];
		for(int Segment = 0; Segment < NumSegments; ++Segment)
		{
			const vec2 &DirectionStart = pDirections[Segment];
			const vec2 &DirectionEnd = pDirections[Segment + 1];
			aFreeform[Segment] = RoundedRectAntialiasSegment(CenterX, CenterY, r, OuterRadius, DirectionStart, DirectionEnd, XDirection, YDirection);
		}

		const ColorRGBA TransparentColor = ColorWithAlpha(CornerColor, 0.0f);
		SetColor4(CornerColor, TransparentColor, CornerColor, TransparentColor);
		QuadsDrawFreeform(aFreeform, NumSegments);
	};

	DrawCorner(CORNER_TL, ColorTopLeft, x + r, y + r, -1.0f, -1.0f);
	DrawCorner(CORNER_TR, ColorTopRight, x + w - r, y + r, 1.0f, -1.0f);
	DrawCorner(CORNER_BL, ColorBottomLeft, x + r, y + h - r, -1.0f, 1.0f);
	DrawCorner(CORNER_BR, ColorBottomRight, x + w - r, y + h - r, 1.0f, 1.0f);

	std::copy(std::begin(aOldColor), std::end(aOldColor), std::begin(m_aColor));
}

void CGraphics_Threaded::DrawRectExt4(float x, float y, float w, float h, ColorRGBA ColorTopLeft, ColorRGBA ColorTopRight, ColorRGBA ColorBottomLeft, ColorRGBA ColorBottomRight, float r, int Corners)
{
	if(Corners != 0 && r > 0.0f)
	{
		const SRoundedRectGeometry Geometry = ResolveRoundedRectGeometry(x, y, w, h, r, RoundedRectAntialiasSize() / RECT_ANTIALIAS_PIXEL_SIZE);
		x = Geometry.m_X;
		y = Geometry.m_Y;
		w = Geometry.m_W;
		h = Geometry.m_H;
		r = Geometry.m_Rounding;
	}
	if(Corners == 0 || r == 0.0f)
	{
		SetColor4(ColorTopLeft, ColorTopRight, ColorBottomLeft, ColorBottomRight);
		CQuadItem ItemQ = CQuadItem(x, y, w, h);
		QuadsDrawTL(&ItemQ, 1);
		return;
	}

	const int NumSegments = RoundedRectSegmentCount();
	const vec2 *pDirections = m_RoundedRectDirections.Get(NumSegments);
	for(int i = 0; i < NumSegments; i += 2)
	{
		const float Ca1 = pDirections[i].x;
		const float Ca2 = pDirections[i + 1].x;
		const float Ca3 = pDirections[i + 2].x;
		const float Sa1 = pDirections[i].y;
		const float Sa2 = pDirections[i + 1].y;
		const float Sa3 = pDirections[i + 2].y;

		if(Corners & CORNER_TL)
		{
			SetColor(ColorTopLeft);
			IGraphics::CFreeformItem ItemF = IGraphics::CFreeformItem(
				x + r, y + r,
				x + (1 - Ca1) * r, y + (1 - Sa1) * r,
				x + (1 - Ca3) * r, y + (1 - Sa3) * r,
				x + (1 - Ca2) * r, y + (1 - Sa2) * r);
			QuadsDrawFreeform(&ItemF, 1);
		}

		if(Corners & CORNER_TR)
		{
			SetColor(ColorTopRight);
			IGraphics::CFreeformItem ItemF = IGraphics::CFreeformItem(
				x + w - r, y + r,
				x + w - r + Ca1 * r, y + (1 - Sa1) * r,
				x + w - r + Ca3 * r, y + (1 - Sa3) * r,
				x + w - r + Ca2 * r, y + (1 - Sa2) * r);
			QuadsDrawFreeform(&ItemF, 1);
		}

		if(Corners & CORNER_BL)
		{
			SetColor(ColorBottomLeft);
			IGraphics::CFreeformItem ItemF = IGraphics::CFreeformItem(
				x + r, y + h - r,
				x + (1 - Ca1) * r, y + h - r + Sa1 * r,
				x + (1 - Ca3) * r, y + h - r + Sa3 * r,
				x + (1 - Ca2) * r, y + h - r + Sa2 * r);
			QuadsDrawFreeform(&ItemF, 1);
		}

		if(Corners & CORNER_BR)
		{
			SetColor(ColorBottomRight);
			IGraphics::CFreeformItem ItemF = IGraphics::CFreeformItem(
				x + w - r, y + h - r,
				x + w - r + Ca1 * r, y + h - r + Sa1 * r,
				x + w - r + Ca3 * r, y + h - r + Sa3 * r,
				x + w - r + Ca2 * r, y + h - r + Sa2 * r);
			QuadsDrawFreeform(&ItemF, 1);
		}
	}

	SetColor4(ColorTopLeft, ColorTopRight, ColorBottomLeft, ColorBottomRight);
	CQuadItem ItemQ = CQuadItem(x + r, y + r, w - r * 2, h - r * 2); // center
	QuadsDrawTL(&ItemQ, 1);

	SetColor4(ColorTopLeft, ColorTopRight, ColorTopLeft, ColorTopRight);
	ItemQ = CQuadItem(x + r, y, w - r * 2, r); // top
	QuadsDrawTL(&ItemQ, 1);

	SetColor4(ColorBottomLeft, ColorBottomRight, ColorBottomLeft, ColorBottomRight);
	ItemQ = CQuadItem(x + r, y + h - r, w - r * 2, r); // bottom
	QuadsDrawTL(&ItemQ, 1);

	SetColor4(ColorTopLeft, ColorTopLeft, ColorBottomLeft, ColorBottomLeft);
	ItemQ = CQuadItem(x, y + r, r, h - r * 2); // left
	QuadsDrawTL(&ItemQ, 1);

	SetColor4(ColorTopRight, ColorTopRight, ColorBottomRight, ColorBottomRight);
	ItemQ = CQuadItem(x + w - r, y + r, r, h - r * 2); // right
	QuadsDrawTL(&ItemQ, 1);

	if(!(Corners & CORNER_TL))
	{
		SetColor(ColorTopLeft);
		ItemQ = CQuadItem(x, y, r, r);
		QuadsDrawTL(&ItemQ, 1);
	}

	if(!(Corners & CORNER_TR))
	{
		SetColor(ColorTopRight);
		ItemQ = CQuadItem(x + w, y, -r, r);
		QuadsDrawTL(&ItemQ, 1);
	}

	if(!(Corners & CORNER_BL))
	{
		SetColor(ColorBottomLeft);
		ItemQ = CQuadItem(x, y + h, r, -r);
		QuadsDrawTL(&ItemQ, 1);
	}

	if(!(Corners & CORNER_BR))
	{
		SetColor(ColorBottomRight);
		ItemQ = CQuadItem(x + w, y + h, -r, -r);
		QuadsDrawTL(&ItemQ, 1);
	}

	DrawRectExt4Antialias(x, y, w, h, r, Corners, ColorTopLeft, ColorTopRight, ColorBottomLeft, ColorBottomRight, false);
}

void CGraphics_Threaded::AddRectExtAntialiasToContainer(int ContainerIndex, float x, float y, float w, float h, float r, int Corners, ColorRGBA Color)
{
	if(Corners == 0 || r <= 0.0f || Color.a <= 0.0f)
		return;

	const float AntialiasSize = std::min(RoundedRectAntialiasSize(), r);
	if(AntialiasSize <= 0.0f)
		return;

	CCommandBuffer::SColor aOldColor[4];
	std::copy(std::begin(m_aColor), std::end(m_aColor), std::begin(aOldColor));

	const ColorRGBA TransparentColor = ColorWithAlpha(Color, 0.0f);
	const float TopX = (Corners & CORNER_TL) ? x + r : x;
	const float TopWidth = ((Corners & CORNER_TR) ? x + w - r : x + w) - TopX;
	if(TopWidth > 0.0f && (Corners & CORNER_T))
	{
		SetColor4Raw(TransparentColor, TransparentColor, Color, Color);
		CQuadItem Quad(TopX, y - AntialiasSize, TopWidth, AntialiasSize);
		QuadContainerAddQuads(ContainerIndex, &Quad, 1);
	}

	const float BottomX = (Corners & CORNER_BL) ? x + r : x;
	const float BottomWidth = ((Corners & CORNER_BR) ? x + w - r : x + w) - BottomX;
	if(BottomWidth > 0.0f && (Corners & CORNER_B))
	{
		SetColor4Raw(Color, Color, TransparentColor, TransparentColor);
		CQuadItem Quad(BottomX, y + h, BottomWidth, AntialiasSize);
		QuadContainerAddQuads(ContainerIndex, &Quad, 1);
	}

	const float LeftY = (Corners & CORNER_TL) ? y + r : y;
	const float LeftHeight = ((Corners & CORNER_BL) ? y + h - r : y + h) - LeftY;
	if(LeftHeight > 0.0f && (Corners & CORNER_L))
	{
		SetColor4Raw(TransparentColor, Color, TransparentColor, Color);
		CQuadItem Quad(x - AntialiasSize, LeftY, AntialiasSize, LeftHeight);
		QuadContainerAddQuads(ContainerIndex, &Quad, 1);
	}

	const float RightY = (Corners & CORNER_TR) ? y + r : y;
	const float RightHeight = ((Corners & CORNER_BR) ? y + h - r : y + h) - RightY;
	if(RightHeight > 0.0f && (Corners & CORNER_R))
	{
		SetColor4Raw(Color, TransparentColor, Color, TransparentColor);
		CQuadItem Quad(x + w, RightY, AntialiasSize, RightHeight);
		QuadContainerAddQuads(ContainerIndex, &Quad, 1);
	}

	const float OuterRadius = r + AntialiasSize;
	const int NumSegments = RoundedRectSegmentCount();
	const vec2 *pDirections = m_RoundedRectDirections.Get(NumSegments);
	IGraphics::CFreeformItem aFreeform[RECT_CORNER_SEGMENTS * 4];
	size_t NumItems = 0;

	for(int Segment = 0; Segment < NumSegments; ++Segment)
	{
		const vec2 &DirectionStart = pDirections[Segment];
		const vec2 &DirectionEnd = pDirections[Segment + 1];

		if(Corners & CORNER_TL)
			aFreeform[NumItems++] = RoundedRectAntialiasSegment(x + r, y + r, r, OuterRadius, DirectionStart, DirectionEnd, -1.0f, -1.0f);
		if(Corners & CORNER_TR)
			aFreeform[NumItems++] = RoundedRectAntialiasSegment(x + w - r, y + r, r, OuterRadius, DirectionStart, DirectionEnd, 1.0f, -1.0f);
		if(Corners & CORNER_BL)
			aFreeform[NumItems++] = RoundedRectAntialiasSegment(x + r, y + h - r, r, OuterRadius, DirectionStart, DirectionEnd, -1.0f, 1.0f);
		if(Corners & CORNER_BR)
			aFreeform[NumItems++] = RoundedRectAntialiasSegment(x + w - r, y + h - r, r, OuterRadius, DirectionStart, DirectionEnd, 1.0f, 1.0f);
	}

	if(NumItems > 0)
	{
		SetColor4Raw(Color, TransparentColor, Color, TransparentColor);
		QuadContainerAddQuads(ContainerIndex, aFreeform, NumItems);
	}

	std::copy(std::begin(aOldColor), std::end(aOldColor), std::begin(m_aColor));
}

int CGraphics_Threaded::CreateRectQuadContainer(float x, float y, float w, float h, float r, int Corners)
{
	int ContainerIndex = CreateQuadContainer(false);

	if(Corners != 0 && r > 0.0f)
	{
		const SRoundedRectGeometry Geometry = ResolveRoundedRectGeometry(x, y, w, h, r, RoundedRectAntialiasSize() / RECT_ANTIALIAS_PIXEL_SIZE);
		x = Geometry.m_X;
		y = Geometry.m_Y;
		w = Geometry.m_W;
		h = Geometry.m_H;
		r = Geometry.m_Rounding;
	}
	if(Corners == 0 || r == 0.0f)
	{
		CQuadItem ItemQ = CQuadItem(x, y, w, h);
		QuadContainerAddQuads(ContainerIndex, &ItemQ, 1);
		QuadContainerUpload(ContainerIndex);
		QuadContainerChangeAutomaticUpload(ContainerIndex, true);
		return ContainerIndex;
	}

	const int NumSegments = RoundedRectSegmentCount();
	const vec2 *pDirections = m_RoundedRectDirections.Get(NumSegments);
	IGraphics::CFreeformItem aFreeform[RECT_CORNER_SEGMENTS * 4];
	size_t NumItems = 0;

	for(int i = 0; i < NumSegments; i += 2)
	{
		const float Ca1 = pDirections[i].x;
		const float Ca2 = pDirections[i + 1].x;
		const float Ca3 = pDirections[i + 2].x;
		const float Sa1 = pDirections[i].y;
		const float Sa2 = pDirections[i + 1].y;
		const float Sa3 = pDirections[i + 2].y;

		if(Corners & CORNER_TL)
			aFreeform[NumItems++] = IGraphics::CFreeformItem(
				x + r, y + r,
				x + (1 - Ca1) * r, y + (1 - Sa1) * r,
				x + (1 - Ca3) * r, y + (1 - Sa3) * r,
				x + (1 - Ca2) * r, y + (1 - Sa2) * r);

		if(Corners & CORNER_TR)
			aFreeform[NumItems++] = IGraphics::CFreeformItem(
				x + w - r, y + r,
				x + w - r + Ca1 * r, y + (1 - Sa1) * r,
				x + w - r + Ca3 * r, y + (1 - Sa3) * r,
				x + w - r + Ca2 * r, y + (1 - Sa2) * r);

		if(Corners & CORNER_BL)
			aFreeform[NumItems++] = IGraphics::CFreeformItem(
				x + r, y + h - r,
				x + (1 - Ca1) * r, y + h - r + Sa1 * r,
				x + (1 - Ca3) * r, y + h - r + Sa3 * r,
				x + (1 - Ca2) * r, y + h - r + Sa2 * r);

		if(Corners & CORNER_BR)
			aFreeform[NumItems++] = IGraphics::CFreeformItem(
				x + w - r, y + h - r,
				x + w - r + Ca1 * r, y + h - r + Sa1 * r,
				x + w - r + Ca3 * r, y + h - r + Sa3 * r,
				x + w - r + Ca2 * r, y + h - r + Sa2 * r);
	}

	if(NumItems > 0)
		QuadContainerAddQuads(ContainerIndex, aFreeform, NumItems);

	CQuadItem aQuads[9];
	NumItems = 0;
	aQuads[NumItems++] = CQuadItem(x + r, y + r, w - r * 2, h - r * 2); // center
	aQuads[NumItems++] = CQuadItem(x + r, y, w - r * 2, r); // top
	aQuads[NumItems++] = CQuadItem(x + r, y + h - r, w - r * 2, r); // bottom
	aQuads[NumItems++] = CQuadItem(x, y + r, r, h - r * 2); // left
	aQuads[NumItems++] = CQuadItem(x + w - r, y + r, r, h - r * 2); // right

	if(!(Corners & CORNER_TL))
		aQuads[NumItems++] = CQuadItem(x, y, r, r);
	if(!(Corners & CORNER_TR))
		aQuads[NumItems++] = CQuadItem(x + w, y, -r, r);
	if(!(Corners & CORNER_BL))
		aQuads[NumItems++] = CQuadItem(x, y + h, r, -r);
	if(!(Corners & CORNER_BR))
		aQuads[NumItems++] = CQuadItem(x + w, y + h, -r, -r);

	if(NumItems > 0)
		QuadContainerAddQuads(ContainerIndex, aQuads, NumItems);

	AddRectExtAntialiasToContainer(ContainerIndex, x, y, w, h, r, Corners, CommandColorToColorRGBA(m_aColor[0]));

	QuadContainerUpload(ContainerIndex);
	QuadContainerChangeAutomaticUpload(ContainerIndex, true);

	return ContainerIndex;
}

void CGraphics_Threaded::DrawRect(float x, float y, float w, float h, ColorRGBA Color, int Corners, float Rounding)
{
	TextureClear();
	QuadsBegin();
	SetColor(Color);
	DrawRectExt(x, y, w, h, Rounding, Corners);
	QuadsEnd();
}

void CGraphics_Threaded::DrawRect4(float x, float y, float w, float h, ColorRGBA ColorTopLeft, ColorRGBA ColorTopRight, ColorRGBA ColorBottomLeft, ColorRGBA ColorBottomRight, int Corners, float Rounding)
{
	TextureClear();
	QuadsBegin();
	DrawRectExt4(x, y, w, h, ColorTopLeft, ColorTopRight, ColorBottomLeft, ColorBottomRight, Rounding, Corners);
	QuadsEnd();
}

void CGraphics_Threaded::DrawCircle(float CenterX, float CenterY, float Radius, int Segments)
{
	IGraphics::CFreeformItem aItems[32];
	size_t NumItems = 0;
	const float SegmentsAngle = 2 * pi / Segments;
	for(int i = 0; i < Segments; i += 2)
	{
		const float a1 = i * SegmentsAngle;
		const float a2 = (i + 1) * SegmentsAngle;
		const float a3 = (i + 2) * SegmentsAngle;
		aItems[NumItems++] = IGraphics::CFreeformItem(
			CenterX, CenterY,
			CenterX + std::cos(a1) * Radius, CenterY + std::sin(a1) * Radius,
			CenterX + std::cos(a3) * Radius, CenterY + std::sin(a3) * Radius,
			CenterX + std::cos(a2) * Radius, CenterY + std::sin(a2) * Radius);
		if(NumItems == std::size(aItems))
		{
			QuadsDrawFreeform(aItems, std::size(aItems));
			NumItems = 0;
		}
	}
	if(NumItems)
		QuadsDrawFreeform(aItems, NumItems);
}

void CGraphics_Threaded::SubmitTileRanges(CCommandBuffer::SCommand_RenderTileLayer &Command, int Container, const ColorRGBA &Color, char *const *ppOffsets, const unsigned *pCounts, size_t Count)
{
	if(!Count || !ppOffsets || !pCounts)
		return;
	Command.m_State = m_State;
	Command.m_BufferContainerIndex = Container;
	Command.m_Color = Color;
	for(size_t First = 0; First < Count;)
	{
		const auto Record = [&] {
			return m_FrameCommands.Current()->TryRecordTileRanges(Command, ppOffsets + First, pCounts + First, Count - First);
		};
		size_t Rows = Record();
		if(!Rows)
		{
			KickCommandBuffer();
			Rows = Record();
			dbg_assert(Rows, "graphics: tile command exceeds empty buffer");
			if(!Rows)
				return;
		}
		First += Rows;
	}
}

void CGraphics_Threaded::RenderTileLayer(int BufferContainerIndex, const ColorRGBA &Color, char **pOffsets, unsigned int *pIndicedVertexDrawNum, size_t NumIndicesOffset)
{
	CCommandBuffer::SCommand_RenderTileLayer Command;
	SubmitTileRanges(Command, BufferContainerIndex, Color, pOffsets, pIndicedVertexDrawNum, NumIndicesOffset);
}

void CGraphics_Threaded::RenderRepeatedTileLayer(int BufferContainerIndex, const ColorRGBA &Color, char *const *ppOffsets, const unsigned *pCounts, size_t Count)
{
	CCommandBuffer::SCommand_RenderTileLayer Command(true);
	SubmitTileRanges(Command, BufferContainerIndex, Color, ppOffsets, pCounts, Count);
}

void CGraphics_Threaded::RenderBorderTiles(int BufferContainerIndex, const ColorRGBA &Color, char *pIndexBufferOffset, const vec2 &Offset, const vec2 &Scale, uint32_t DrawNum)
{
	if(!DrawNum || DrawNum > std::numeric_limits<unsigned>::max() / 6)
		return;
	CCommandBuffer::SCommand_RenderTileLayer Command(true);
	Command.m_Offset = Offset;
	Command.m_Scale = Scale;
	const unsigned Count = DrawNum * 6;
	SubmitTileRanges(Command, BufferContainerIndex, Color, &pIndexBufferOffset, &Count, 1);
}

void CGraphics_Threaded::RenderQuadLayer(int BufferContainerIndex, SQuadRenderInfo *pQuadInfo, size_t QuadNum, int QuadOffset, bool Grouped)
{
	if(QuadNum == 0)
		return;

	// add the VertexArrays and draw
	CCommandBuffer::SCommand_RenderQuadLayer Cmd(Grouped);
	Cmd.m_State = m_State;
	Cmd.m_BufferContainerIndex = BufferContainerIndex;
	Cmd.m_DitherBand = g_Config.m_QmDitherBanding != 0 ? 1 : 0;
	constexpr size_t QuadsPerBatch = CMD_BUFFER_DATA_BUFFER_SIZE / sizeof(SQuadRenderInfo);
	for(size_t First = 0; First < QuadNum;)
	{
		const size_t Count = Grouped ? QuadNum : std::min(QuadNum - First, QuadsPerBatch);
		Cmd.m_QuadNum = Count;
		Cmd.m_QuadOffset = QuadOffset + static_cast<int>(First);
		const size_t Bytes = sizeof(SQuadRenderInfo) * (Grouped ? 1 : Count);
		AddCmdWithData(Cmd, Cmd.m_pQuadInfo, Bytes);
		mem_copy(Cmd.m_pQuadInfo, pQuadInfo + First, Bytes);
		m_FrameCommands.Current()->AddRenderCalls(Grouped ? 1 : (Count - 1) / gs_GraphicsMaxQuadsRenderCount + 1);
		First += Count;
	}
}

bool CGraphics_Threaded::RenderTextStream(std::span<const STextCharQuad> Quads, int TextureSize, CTextureHandle Fill, CTextureHandle Outline, const ColorRGBA &TextColor, const ColorRGBA &OutlineColor)
{
	if(!m_TextStream || Quads.empty() || TextureSize <= 0 || !IsTextureHandleAllocated(Fill) || !IsTextureHandleAllocated(Outline))
		return false;
	using SText = CCommandBuffer::SCommand_RenderText;
	SText Cmd;
	Cmd.m_State = m_State;
	if(m_pHudCapture)
		ApplyHudProjection(Cmd.m_State);
	Cmd.m_BufferContainerIndex = -1;
	Cmd.m_TextureSize = TextureSize;
	Cmd.m_TextTextureIndex = Fill.Id();
	Cmd.m_TextOutlineTextureIndex = Outline.Id();
	Cmd.m_TextColor = TextColor;
	Cmd.m_TextOutlineColor = OutlineColor;
	if(Cmd.EmptyBody())
		return true;
	// 同一批里有任意一个非矩形时，保留原始四角。先选格式，再向命令缓冲写入，避免半途重画。
	const bool Packed = std::all_of(Quads.begin(), Quads.end(), [](const STextCharQuad &Quad) {
		const auto *p = Quad.m_aVertices;
		return p[1].m_X == p[2].m_X && p[1].m_Y == p[0].m_Y && p[3].m_X == p[0].m_X && p[3].m_Y == p[2].m_Y &&
		       p[1].m_U == p[2].m_U && p[1].m_V == p[0].m_V && p[3].m_U == p[0].m_U && p[3].m_V == p[2].m_V;
	});
	const auto Reserve = [&]<typename TGlyph>(TGlyph *SText::*pStream, size_t Count) {
		Cmd.m_DrawNum = static_cast<int>(Count * 6);
		if(auto *pOutput = m_FrameCommands.Current()->AppendTextStream(Cmd, pStream))
			return pOutput;
		AddCmdWithData(Cmd, Cmd.*pStream, Count * sizeof(TGlyph));
		m_FrameCommands.Current()->AddRenderCalls(1);
		return Cmd.*pStream;
	};

	if(!Packed)
	{
		static_assert(SText::MAX_FREEFORM * sizeof(STextCharQuad) <= CMD_BUFFER_DATA_BUFFER_SIZE);
		while(!Quads.empty())
		{
			const auto Chunk = Quads.first(std::min<size_t>(Quads.size(), SText::MAX_FREEFORM));
			mem_copy(Reserve(&SText::m_pFreeform, Chunk.size()), Chunk.data(), Chunk.size_bytes());
			Quads = Quads.subspan(Chunk.size());
		}
		return true;
	}

	while(!Quads.empty())
	{
		const size_t Count = std::min<size_t>(Quads.size(), SText::MAX_GLYPHS);
		auto *pOutput = Reserve(&SText::m_pGlyphs, Count);
		for(size_t i = 0; i < Count; ++i)
		{
			const auto *p = Quads[i].m_aVertices;
			auto &Glyph = pOutput[i];
			Glyph.m_Bounds = vec4(p[0].m_X, p[0].m_Y, p[2].m_X, p[2].m_Y);
			Glyph.m_Uv = vec4(p[0].m_U, p[0].m_V, p[2].m_U, p[2].m_V);
			for(int j = 0; j < 4; ++j)
			{
				const auto Color = p[j].m_Color;
				Glyph.m_aColors[j] = Color.r | (Color.g << 8) | (Color.b << 16) | (static_cast<uint32_t>(Color.a) << 24);
			}
		}
		Quads = Quads.subspan(Count);
	}
	return true;
}

void CGraphics_Threaded::RefreshTextCapabilities()
{
	m_TextOutlines = m_GLTextBufferingEnabled && m_pBackend->HasTextOutlines();
	m_TextStream = m_GLTextBufferingEnabled && m_pBackend->HasTextStream();
	m_TextGridVectors = m_GLTextBufferingEnabled ? std::min(m_pBackend->TextGridVectors(), STextGridView::MAX_VECTORS) : 0;
}

unsigned CGraphics_Threaded::TextGridVectors() const
{
	// 仅普通透明混合允许相邻网格的全透明格子不写入目标。HUD 测量仍需要逐点边界。
	return !m_pHudCapture && m_State.m_BlendMode == EBlendMode::ALPHA ? m_TextGridVectors : 0;
}

void CGraphics_Threaded::RenderTextGrid(STextGridView Grid, int TextureSize, CTextureHandle Fill, CTextureHandle Outline, const ColorRGBA &Tint)
{
	if(!Grid.Valid(TextGridVectors()) || TextureSize <= 0 || !IsTextureHandleAllocated(Fill) || !IsTextureHandleAllocated(Outline) || Tint.a == 0.f)
		return;
	CCommandBuffer::SCommand_RenderText Cmd;
	Cmd.m_State = m_State;
	Cmd.m_BufferContainerIndex = -1;
	Cmd.m_TextureSize = TextureSize;
	Cmd.m_TextTextureIndex = Fill.Id();
	Cmd.m_TextOutlineTextureIndex = Outline.Id();
	Cmd.m_TextColor = Tint;
	Cmd.m_TextOutlineColor = ColorRGBA(0.f, 0.f, 0.f, 0.f);
	Cmd.m_DrawNum = static_cast<int>(Grid.IndexCount());
	RecordCmd(Cmd, Grid.m_Words.size_bytes(), [&](void *pData) {
		mem_copy(pData, Grid.m_Words.data(), Grid.m_Words.size_bytes());
		Cmd.m_Grid.m_Words = {static_cast<uint32_t *>(pData), Grid.m_Words.size()};
	});
	m_FrameCommands.Current()->AddRenderCalls(1);
}

bool CGraphics_Threaded::SupportsTextOutlines() const
{
	return !m_pHudCapture && m_TextOutlines;
}

bool CGraphics_Threaded::RenderTextLayers(int BufferContainerIndex, int TextQuadNum, int TextureSize, CTextureHandle TextTexture, CTextureHandle TextOutlineTexture, std::span<const STextOutlineLayer> Layers, const STextBody &Body)
{
	if(!SupportsTextOutlines() || m_State.m_BlendMode != EBlendMode::ALPHA || Layers.size() < 2 || Layers.size() > MAX_TEXT_OUTLINES ||
		!m_BufferContainers.IsAllocated(BufferContainerIndex) || TextQuadNum <= 0 || TextureSize <= 0 ||
		!GraphicsCanAppendQuads(0, TextQuadNum) || !IsTextureHandleAllocated(TextTexture) || !IsTextureHandleAllocated(TextOutlineTexture))
		return false;

#if defined(CONF_PLATFORM_MACOS)
	if(m_MacosGraphicsDiagnosticsEnabled)
		m_BufferedTextCommandCount++;
#endif

	// 正文和描边共用一次资源验证和一次命令分配。保留两个着色器，发光层只采样描边。
	CCommandBuffer::SCommand_RenderText Cmd;
	Cmd.m_State = m_State;
	Cmd.m_State.m_ScreenTL = m_State.m_ScreenTL - Body.m_Offset;
	Cmd.m_State.m_ScreenBR = m_State.m_ScreenBR - Body.m_Offset;
	Cmd.m_BufferContainerIndex = BufferContainerIndex;
	Cmd.m_DrawNum = static_cast<unsigned>(TextQuadNum) * 6;
	Cmd.m_TextureSize = TextureSize;
	Cmd.m_TextTextureIndex = TextTexture.Id();
	Cmd.m_TextOutlineTextureIndex = TextOutlineTexture.Id();
	Cmd.m_TextColor = Body.m_TextColor;
	Cmd.m_TextOutlineColor = Body.m_OutlineColor;
	Cmd.m_BodyAfterOutlines = !Cmd.CanSkipBody();
	Cmd.m_OutlineCount = static_cast<unsigned>(Layers.size());
	Cmd.m_ExplicitOutlines = true;
	// 效果裁剪或逐层调色可能打断一圈。只在每组四层颜色逐位相同时共享，绝不重排。
	bool Grouped = Layers.size() % 4 == 0;
	for(size_t i = 0; Grouped && i < Layers.size(); i += 4)
	{
		for(size_t j = 1; j < 4; ++j)
		{
			if(mem_comp(&Layers[i].m_Color, &Layers[i + j].m_Color, sizeof(ColorRGBA)) != 0)
			{
				Grouped = false;
				break;
			}
		}
	}
	// 每个偏移都由原始投影计算，保留先平移屏幕两端再求差的舍入顺序。
	auto LayerState = m_State;
	const auto Transform = [&](const STextOutlineLayer &Layer) {
		LayerState.m_ScreenTL = m_State.m_ScreenTL - Layer.m_Offset;
		LayerState.m_ScreenBR = m_State.m_ScreenBR - Layer.m_Offset;
		return LayerState.ScreenTransform();
	};
	if(Grouped)
	{
		AddCmdWithData(Cmd, Cmd.m_pOutlineGroups, Layers.size() / 4 * sizeof(*Cmd.m_pOutlineGroups));
		for(size_t i = 0; i < Layers.size(); i += 4)
		{
			auto &Group = Cmd.m_pOutlineGroups[i / 4];
			for(size_t j = 0; j < 4; ++j)
				Group.m_aTransforms[j] = Transform(Layers[i + j]);
			Group.m_Color = Layers[i].m_Color;
		}
	}
	else
	{
		AddCmdWithData(Cmd, Cmd.m_pOutlines, Layers.size() * sizeof(*Cmd.m_pOutlines));
		for(size_t i = 0; i < Layers.size(); ++i)
			Cmd.m_pOutlines[i] = {Transform(Layers[i]), Layers[i].m_Color};
	}
	m_FrameCommands.Current()->AddRenderCalls(Cmd.RenderCalls());
	return true;
}

void CGraphics_Threaded::RenderText(int BufferContainerIndex, int TextQuadNum, int TextureSize, CTextureHandle TextTexture, CTextureHandle TextOutlineTexture, const ColorRGBA &TextColor, const ColorRGBA &TextOutlineColor)
{
#if defined(CONF_PLATFORM_MACOS)
	if(m_MacosGraphicsDiagnosticsEnabled)
	{
		if(BufferContainerIndex == -1)
		{
			m_BufferedTextNoContainerCount++;
			return;
		}
		m_BufferedTextCommandCount++;
		if(TextQuadNum <= 0)
			m_BufferedTextZeroQuadCount++;
	}
#endif
	if(!m_BufferContainers.IsAllocated(BufferContainerIndex) || TextQuadNum <= 0 || TextureSize <= 0 ||
		!GraphicsCanAppendQuads(0, TextQuadNum) || !IsTextureHandleAllocated(TextTexture) || !IsTextureHandleAllocated(TextOutlineTexture))
		return;

	CCommandBuffer::SCommand_RenderText Cmd;
	Cmd.m_State = m_State;
	if(m_pHudCapture)
		ApplyHudProjection(Cmd.m_State);
	Cmd.m_BufferContainerIndex = BufferContainerIndex;
	Cmd.m_DrawNum = static_cast<unsigned int>(TextQuadNum) * 6;
	Cmd.m_TextureSize = TextureSize;
	Cmd.m_TextTextureIndex = TextTexture.Id();
	Cmd.m_TextOutlineTextureIndex = TextOutlineTexture.Id();
	Cmd.m_TextColor = TextColor;
	Cmd.m_TextOutlineColor = TextOutlineColor;
	if(Cmd.EmptyBody())
		return;

	if(TextColor.a == 0.f && m_TextOutlines && m_FrameCommands.Current()->TryMergeTextOutline(Cmd))
		return;
	AddCmd(Cmd);

	m_FrameCommands.Current()->AddRenderCalls(1);
}

void CGraphics_Threaded::RenderMediaIslandSdf(const IGraphics::SMediaIslandSdfParams &Params, CRenderTargetHandle Backdrop)
{
	const vec4 Rect = Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_RECT];
	if(Rect.z <= 0.0f || Rect.w <= 0.0f)
		return;

	// Finish any pending regular vertices before inserting the dedicated SDF
	// draw, so command order remains identical to the immediate-mode API.
	if(m_NumVertices > 0)
		FlushVertices();

	CCommandBuffer::SCommand_RenderMediaIslandSdf Cmd;
	Cmd.m_State = m_State;
	if(m_pHudCapture)
	{
		IncludeHudBounds(vec2(Rect.x, Rect.y), vec2(Rect.x + Rect.z, Rect.y + Rect.w));
		ApplyHudProjection(Cmd.m_State);
	}
	Cmd.m_State.m_BlendMode = EBlendMode::ALPHA;
	Cmd.m_State.m_WrapMode = EWrapMode::CLAMP;
	Cmd.m_State.m_Texture = m_NullTexture.Id();
	Cmd.m_Params = Params;
	if(Backdrop.IsValid() && IsRenderTargetHandleAllocated(Backdrop))
		Cmd.m_BackdropTargetId = Backdrop.Id();
	else
		Cmd.m_Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_BACKDROP_UV] = vec4();

	CCommandBuffer::SVertex aVertices[4]{};
	aVertices[0].m_Pos = vec2(Rect.x, Rect.y);
	aVertices[1].m_Pos = vec2(Rect.x + Rect.z, Rect.y);
	aVertices[2].m_Pos = vec2(Rect.x + Rect.z, Rect.y + Rect.w);
	aVertices[3].m_Pos = vec2(Rect.x, Rect.y + Rect.w);
	aVertices[0].m_Tex = vec2(0.0f, 0.0f);
	aVertices[1].m_Tex = vec2(1.0f, 0.0f);
	aVertices[2].m_Tex = vec2(1.0f, 1.0f);
	aVertices[3].m_Tex = vec2(0.0f, 1.0f);
	for(auto &Vertex : aVertices)
		Vertex.m_Color = CCommandBuffer::SColor(255, 255, 255, 255);

	AddCmdWithData(Cmd, Cmd.m_pVertices, sizeof(aVertices));
	mem_copy(Cmd.m_pVertices, aVertices, sizeof(aVertices));
	m_FrameCommands.Current()->AddRenderCalls(1);
}

// 圆角绘制统计：只在 qm_perf 启用时累加，用于判断该不该做合批。
static int s_QmPerfSdfRects = 0;
static int s_QmPerfSdfFlushes = 0;
static int64_t s_QmPerfLastLog = 0;

void CGraphics_Threaded::RenderRoundedRectSdf(const IGraphics::SRoundedRectSdfParams &Params)
{
	const vec4 Rect = Params.m_Rect;
	if(Rect.z <= 0.0f || Rect.w <= 0.0f)
		return;

	if(g_Config.m_QmPerfEnabled)
	{
		s_QmPerfSdfRects++;
		if(m_NumVertices > 0)
			s_QmPerfSdfFlushes++;
		const int64_t Now = time_get();
		if(s_QmPerfLastLog == 0)
		{
			s_QmPerfLastLog = Now;
		}
		else if(Now - s_QmPerfLastLog >= time_freq())
		{
			dbg_msg("perf/qm", "rounded_sdf_per_sec=%d sdf_flushes_per_sec=%d frame_sdf_last=%.0f", s_QmPerfSdfRects, s_QmPerfSdfFlushes, (double)s_QmPerfSdfRects);
			s_QmPerfSdfRects = 0;
			s_QmPerfSdfFlushes = 0;
			s_QmPerfLastLog = Now;
		}
	}
	if(m_NumVertices > 0)
	{
#if defined(CONF_PLATFORM_MACOS)
		if(m_MacosGraphicsDiagnosticsEnabled)
			m_RoundedRectSdfFlushCount++;
#endif
		FlushVertices();
	}

	const bool Textured = Params.m_TextureParams0.x > 0.5f;
	CCommandBuffer::SCommand_RenderRoundedRectSdf Cmd;
	Cmd.m_State = m_State;
	if(m_pHudCapture)
	{
		IncludeHudBounds(vec2(Rect.x, Rect.y), vec2(Rect.x + Rect.z, Rect.y + Rect.w));
		ApplyHudProjection(Cmd.m_State);
	}
	Cmd.m_State.m_BlendMode = EBlendMode::ALPHA;
	// 纹理填充沿用调用方 TextureSet 绑定的贴图；未启用纹理时沿用无纹理状态，
	// 后端因此继续选无采样器管线，纯色圆角不受影响。
	if(!Textured)
		Cmd.m_State.m_Texture = -1;
	Cmd.m_Textured = Textured;
	RecordInstances(Cmd)->Set(Params);
}

void CGraphics_Threaded::DrawRoundedRectAntialias(const float x, const float y, const float w, const float h, const float Radius, const int Corners, const ColorRGBA &Color)
{
	TextureClear();
	QuadsBegin();
	SetColor(Color);
	DrawRectExtAntialias(x, y, w, h, Radius, Corners, Color);
	QuadsEnd();
}

void CGraphics_Threaded::RenderProceduralRing(const IGraphics::SProceduralRingParams &Params)
{
	if(Params.m_RingInnerRadius < 0.0f || Params.m_RingOuterRadius <= Params.m_RingInnerRadius || Params.m_RingEndAngle <= Params.m_RingStartAngle || Params.m_Rect.z <= 0.0f || Params.m_Rect.w <= 0.0f || Params.m_Color.a <= 0.0f)
		return;

	if(m_NumVertices > 0)
	{
#if defined(CONF_PLATFORM_MACOS)
		if(m_MacosGraphicsDiagnosticsEnabled)
			m_RingFlushCount++;
#endif
		FlushVertices();
	}

	using TRing = CCommandBuffer::SCommand_RenderProceduralRing;
	TRing Cmd;
	Cmd.m_State = m_State;
	if(m_pHudCapture)
	{
		const vec4 &Rect = Params.m_Rect;
		IncludeHudBounds(vec2(Rect.x, Rect.y), vec2(Rect.x + Rect.z, Rect.y + Rect.w));
		ApplyHudProjection(Cmd.m_State);
	}
	Cmd.m_State.m_BlendMode = EBlendMode::ALPHA;
	Cmd.m_State.m_WrapMode = EWrapMode::CLAMP;
	Cmd.m_State.m_Texture = -1;
	auto *pInstance = RecordInstances(Cmd);

	const float CenterX = Params.m_Rect.x + Params.m_Rect.z * 0.5f;
	const float CenterY = Params.m_Rect.y + Params.m_Rect.w * 0.5f;
	const float CosRotation = std::cos(Params.m_Rotation);
	const float SinRotation = std::sin(Params.m_Rotation);
	auto Rotate = [&](float X, float Y) {
		const float OffsetX = X - CenterX;
		const float OffsetY = Y - CenterY;
		return vec2(OffsetX * CosRotation - OffsetY * SinRotation + CenterX, OffsetX * SinRotation + OffsetY * CosRotation + CenterY);
	};

	const auto &Rect = Params.m_Rect;
	const vec2 P0 = Rotate(Rect.x, Rect.y);
	const vec2 P1 = Rotate(Rect.x + Rect.z, Rect.y);
	const vec2 P2 = Rotate(Rect.x + Rect.z, Rect.y + Rect.w);
	const vec2 P3 = Rotate(Rect.x, Rect.y + Rect.w);
	pInstance->m_Pos01 = vec4(P0.x, P0.y, P1.x, P1.y);
	pInstance->m_Pos23 = vec4(P2.x, P2.y, P3.x, P3.y);
	pInstance->m_Ring = vec4(Params.m_RingInnerRadius, Params.m_RingOuterRadius, Params.m_RingStartAngle, Params.m_RingEndAngle);
	pInstance->m_Color = NormalizeColor(Params.m_Color);
}

void CGraphics_Threaded::RenderProceduralEntityBatch(const IGraphics::SProceduralEntityBatchParams &Params, std::span<const SProceduralEntityInstance> Instances)
{
	QueueEntityInstances(Params, Instances, nullptr);
}

void CGraphics_Threaded::RenderProceduralEntitySurface(const SProceduralEntityBatchParams &Params, const CProceduralEntitySurface &Surface)
{
	QueueEntityInstances(Params, Surface.Instances(), &Surface);
}

void CGraphics_Threaded::QueueEntityInstances(const SProceduralEntityBatchParams &Params, std::span<const SProceduralEntityInstance> Instances, const CProceduralEntitySurface *pSurface)
{
	if(Instances.empty())
		return;

	if(m_NumVertices > 0)
		FlushVertices();

	CCommandBuffer::SCommand_RenderProceduralEntityBatch Cmd;
	Cmd.m_State = m_State;
	Cmd.m_State.m_BlendMode = EBlendMode::ALPHA;
	Cmd.m_State.m_WrapMode = EWrapMode::CLAMP;
	Cmd.m_State.m_Texture = -1;
	Cmd.m_Params = Params;
	if(pSurface && m_FrameCommands.Current()->TryRecordSurface(Cmd, *pSurface))
		return;
	while(!Instances.empty())
	{
		Cmd.m_Count = static_cast<unsigned>(std::min<size_t>(CCommandBuffer::SCommand_RenderProceduralEntityBatch::MAX_INSTANCES, Instances.size()));
		auto *pDestination = RecordInstances(Cmd);
		mem_copy(pDestination, Instances.data(), Cmd.m_Count * sizeof(*pDestination));
		Instances = Instances.subspan(Cmd.m_Count);
	}
}

int CGraphics_Threaded::CreateMesh3D(const GL_SVertex3D *pVertices, int NumVertices)
{
	static_assert(sizeof(GL_SVertex3D) == 40, "GL_SVertex3D must stay tightly packed (40 bytes)");
	if(!m_FrameCommands.Current() || !HasRender3D() || pVertices == nullptr || NumVertices <= 0)
		return -1;
	if(static_cast<size_t>(NumVertices) > std::numeric_limits<size_t>::max() / sizeof(GL_SVertex3D))
		return -1;

	const size_t DataSize = static_cast<size_t>(NumVertices) * sizeof(GL_SVertex3D);
	return m_Meshes3D.Create([&](auto &Creation) {
		const int MeshId = Creation.Index();
		CCommandBuffer::SCommand_CreateMesh3D Cmd;
		Cmd.m_MeshId = MeshId;
		Cmd.m_VertexCount = NumVertices;

		if(DataSize <= CMD_BUFFER_DATA_BUFFER_SIZE)
		{
			Cmd.m_DeletePointer = false;
			AddCmdWithData(Cmd, Cmd.m_pVertices, DataSize);
			mem_copy(Cmd.m_pVertices, pVertices, DataSize);
			Creation.Accepted();
		}
		else
		{
			GL_SVertex3D *pHeapVertices = static_cast<GL_SVertex3D *>(std::malloc(DataSize));
			if(pHeapVertices == nullptr)
				throw std::bad_alloc();
			mem_copy(pHeapVertices, pVertices, DataSize);
			CGraphicsUploadData<void> OwnedUpload(pHeapVertices);
			Cmd.m_DeletePointer = true;
			Cmd.m_pVertices = pHeapVertices;
			AddCmd(Cmd);
			Creation.Accepted();
			QmReleaseOwnershipToCommand(OwnedUpload);
		}
	});
}

void CGraphics_Threaded::DeleteMesh3D(int MeshId)
{
	if(MeshId < 0 || !m_FrameCommands.Current())
		return;
	if(!m_Meshes3D.IsLive(MeshId))
		return;

	CCommandBuffer::SCommand_DeleteMesh3D Cmd;
	Cmd.m_MeshId = MeshId;
	AddCmd(Cmd);
	m_Meshes3D.Release(MeshId);
}

bool CGraphics_Threaded::Begin3D(const IGraphics::S3DView &View)
{
	if(!m_FrameCommands.Current() || !HasRender3D() || m_In3DPass)
		return false;

	if(m_NumVertices > 0)
		FlushVertices();

	const auto FillViewUniform = [&](CCommandBuffer::S3DViewUniformData &Dst) {
		Dst.m_aViewProj = View.m_aViewProj;
		Dst.m_CameraPos = View.m_CameraPos;
		Dst.m_LightDir = View.m_LightDir;
		Dst.m_LightColor = View.m_LightColor;
		Dst.m_SkyColor = View.m_SkyColor;
		Dst.m_GroundColor = View.m_GroundColor;
		Dst.m_Exposure = View.m_Exposure;
		Dst.m_PressScale = View.m_PressScale;
		Dst.m_KeyBrightness = View.m_KeyBrightness;
		Dst.m_HoverKey = View.m_HoverKey;
		Dst.m_SelectedKey = View.m_SelectedKey;
		Dst.m_AtlasTexture = IsTextureHandleAllocated(View.m_AtlasTexture) ? View.m_AtlasTexture.Id() : -1;
		Dst.m_KeyCount = std::clamp(View.m_KeyCount, 0, IGraphics::S3DView::MAX_KEYS);
		Dst.m_aKeyPress = View.m_aKeyPress;
		Dst.m_aKeyColor = View.m_aKeyColor;
	};

	CCommandBuffer::SCommand_Begin3D Cmd;
	Cmd.m_State = m_State;
	AddCmdWithData(Cmd, Cmd.m_pView, sizeof(*Cmd.m_pView));
	FillViewUniform(*Cmd.m_pView);

	m_In3DPass = true;
	return true;
}

void CGraphics_Threaded::DrawMesh3D(int MeshId, const IGraphics::S3DMeshDrawOptions &Options)
{
	if(!m_FrameCommands.Current() || !m_In3DPass || !m_Meshes3D.IsLive(MeshId))
		return;

	CCommandBuffer::SCommand_DrawMesh3D Cmd;
	Cmd.m_MeshId = MeshId;
	Cmd.m_Options = Options;
	AddCmd(Cmd);
	m_FrameCommands.Current()->AddRenderCalls(1);
}

void CGraphics_Threaded::End3D()
{
	if(!m_In3DPass || !m_FrameCommands.Current())
	{
		m_In3DPass = false;
		return;
	}

	CCommandBuffer::SCommand_End3D Cmd;
	Cmd.m_State = m_State;
	AddCmd(Cmd);
	m_In3DPass = false;
}

bool CGraphics_Threaded::IsQuadContainerIndexValid(int ContainerIndex) const
{
	return ContainerIndex >= 0 && (size_t)ContainerIndex < m_vQuadContainers.size() &&
	       m_vQuadContainers[ContainerIndex].m_FreeIndex == ContainerIndex;
}

int CGraphics_Threaded::CreateQuadContainer(bool AutomaticUpload)
{
	int Index = -1;
	if(m_FirstFreeQuadContainer == -1)
	{
		if(m_vQuadContainers.size() >= static_cast<size_t>(std::numeric_limits<int>::max()))
			throw std::length_error("Quad container index capacity exceeded");
		Index = static_cast<int>(m_vQuadContainers.size());
		m_vQuadContainers.emplace_back(AutomaticUpload);
	}
	else
	{
		Index = m_FirstFreeQuadContainer;
		m_FirstFreeQuadContainer = m_vQuadContainers[Index].m_FreeIndex;
	}
	m_vQuadContainers[Index].m_FreeIndex = Index;
	m_vQuadContainers[Index].m_AutomaticUpload = AutomaticUpload;

	return Index;
}

void CGraphics_Threaded::QuadContainerChangeAutomaticUpload(int ContainerIndex, bool AutomaticUpload)
{
	if(!IsQuadContainerIndexValid(ContainerIndex))
		return;

	SQuadContainer &Container = m_vQuadContainers[ContainerIndex];
	Container.m_AutomaticUpload = AutomaticUpload;
}

void CGraphics_Threaded::QuadContainerUpload(int ContainerIndex)
{
	if(!IsQuadContainerIndexValid(ContainerIndex))
		return;

	if(IsQuadContainerBufferingEnabled())
	{
		SQuadContainer &Container = m_vQuadContainers[ContainerIndex];
		if(!Container.m_vQuads.empty())
		{
			if(Container.m_QuadBufferObjectIndex == -1)
			{
				size_t UploadDataSize = Container.m_vQuads.size() * sizeof(SQuadContainer::SQuad);
				Container.m_QuadBufferObjectIndex = CreateBufferObject(UploadDataSize, Container.m_vQuads.data(), 0);
			}
			else
			{
				size_t UploadDataSize = Container.m_vQuads.size() * sizeof(SQuadContainer::SQuad);
				RecreateBufferObject(Container.m_QuadBufferObjectIndex, UploadDataSize, Container.m_vQuads.data(), 0);
			}

			if(Container.m_QuadBufferContainerIndex == -1)
			{
				const SBufferContainerInfo::SAttribute aAttributes[] = {
					{2, GRAPHICS_TYPE_FLOAT, false, nullptr, 0},
					{2, GRAPHICS_TYPE_FLOAT, false, reinterpret_cast<void *>(offsetof(GL_SVertex, m_Tex)), 0},
					{4, GRAPHICS_TYPE_UNSIGNED_BYTE, true, reinterpret_cast<void *>(offsetof(GL_SVertex, m_Color)), 0},
				};
				Container.m_QuadBufferContainerIndex = CreateBufferContainerInternal(Container.m_QuadBufferObjectIndex, sizeof(GL_SVertex), aAttributes);
			}
		}
	}
}

int CGraphics_Threaded::QuadContainerAddQuads(int ContainerIndex, const CQuadItem *pArray, int Num)
{
	if(!IsQuadContainerIndexValid(ContainerIndex))
		return -1;

	SQuadContainer &Container = m_vQuadContainers[ContainerIndex];

	if(Num > 0 && pArray == nullptr)
		return -1;

	const int RetOff = AppendGraphicsQuads(Container.m_vQuads, Num, [&](SQuadContainer::SQuad &Quad, int i) {
		Quad.m_aVertices[0].m_Pos.x = pArray[i].m_X;
		Quad.m_aVertices[0].m_Pos.y = pArray[i].m_Y;
		Quad.m_aVertices[0].m_Tex = m_aTexture[0];
		Quad.m_aVertices[0].m_Color = m_aColor[0];

		Quad.m_aVertices[1].m_Pos.x = pArray[i].m_X + pArray[i].m_Width;
		Quad.m_aVertices[1].m_Pos.y = pArray[i].m_Y;
		Quad.m_aVertices[1].m_Tex = m_aTexture[1];
		Quad.m_aVertices[1].m_Color = m_aColor[1];

		Quad.m_aVertices[2].m_Pos.x = pArray[i].m_X + pArray[i].m_Width;
		Quad.m_aVertices[2].m_Pos.y = pArray[i].m_Y + pArray[i].m_Height;
		Quad.m_aVertices[2].m_Tex = m_aTexture[2];
		Quad.m_aVertices[2].m_Color = m_aColor[2];

		Quad.m_aVertices[3].m_Pos.x = pArray[i].m_X;
		Quad.m_aVertices[3].m_Pos.y = pArray[i].m_Y + pArray[i].m_Height;
		Quad.m_aVertices[3].m_Tex = m_aTexture[3];
		Quad.m_aVertices[3].m_Color = m_aColor[3];

		if(m_Rotation != 0)
		{
			CCommandBuffer::SPoint Center;
			Center.x = pArray[i].m_X + pArray[i].m_Width / 2;
			Center.y = pArray[i].m_Y + pArray[i].m_Height / 2;

			Rotate(Center, Quad.m_aVertices, 4);
		}
	});
	if(RetOff < 0)
		return -1;

	if(Container.m_AutomaticUpload)
		QuadContainerUpload(ContainerIndex);

	return RetOff;
}

int CGraphics_Threaded::QuadContainerAddQuads(int ContainerIndex, const CFreeformItem *pArray, int Num)
{
	if(!IsQuadContainerIndexValid(ContainerIndex))
		return -1;

	SQuadContainer &Container = m_vQuadContainers[ContainerIndex];

	if(Num > 0 && pArray == nullptr)
		return -1;

	const int RetOff = AppendGraphicsQuads(Container.m_vQuads, Num, [&](SQuadContainer::SQuad &Quad, int i) {
		Quad.m_aVertices[0].m_Pos.x = pArray[i].m_X0;
		Quad.m_aVertices[0].m_Pos.y = pArray[i].m_Y0;
		Quad.m_aVertices[0].m_Tex = m_aTexture[0];
		Quad.m_aVertices[0].m_Color = m_aColor[0];

		Quad.m_aVertices[1].m_Pos.x = pArray[i].m_X1;
		Quad.m_aVertices[1].m_Pos.y = pArray[i].m_Y1;
		Quad.m_aVertices[1].m_Tex = m_aTexture[1];
		Quad.m_aVertices[1].m_Color = m_aColor[1];

		Quad.m_aVertices[2].m_Pos.x = pArray[i].m_X3;
		Quad.m_aVertices[2].m_Pos.y = pArray[i].m_Y3;
		Quad.m_aVertices[2].m_Tex = m_aTexture[3];
		Quad.m_aVertices[2].m_Color = m_aColor[3];

		Quad.m_aVertices[3].m_Pos.x = pArray[i].m_X2;
		Quad.m_aVertices[3].m_Pos.y = pArray[i].m_Y2;
		Quad.m_aVertices[3].m_Tex = m_aTexture[2];
		Quad.m_aVertices[3].m_Color = m_aColor[2];
	});
	if(RetOff < 0)
		return -1;

	if(Container.m_AutomaticUpload)
		QuadContainerUpload(ContainerIndex);

	return RetOff;
}

void CGraphics_Threaded::QuadContainerReset(int ContainerIndex)
{
	if(ContainerIndex == -1)
		return;

	if(!IsQuadContainerIndexValid(ContainerIndex))
		return;

	SQuadContainer &Container = m_vQuadContainers[ContainerIndex];
	if(IsQuadContainerBufferingEnabled())
		DeleteGraphicsBufferPair(this, Container.m_QuadBufferContainerIndex, Container.m_QuadBufferObjectIndex);
	Container.m_vQuads.clear();
	Container.m_LayerPrefix = 0;
	Container.m_QuadBufferObjectIndex = -1;
}

void CGraphics_Threaded::DeleteQuadContainer(int &ContainerIndex)
{
	if(ContainerIndex == -1)
		return;

	// 未领取或已经归还的槽位不能重复接入空闲链。
	if(!IsQuadContainerIndexValid(ContainerIndex))
	{
		ContainerIndex = -1;
		return;
	}

	QuadContainerReset(ContainerIndex);

	// also clear the container index
	m_vQuadContainers[ContainerIndex].m_FreeIndex = m_FirstFreeQuadContainer;
	m_FirstFreeQuadContainer = ContainerIndex;
	ContainerIndex = -1;
}

bool CCommandBuffer::TryMergeQuadContainer(const SCommand_RenderQuadContainer &Command)
{
	if(m_RecordingBackdrop || !m_pCmdBufferTail || m_pCmdBufferTail->m_Cmd != CMD_RENDER_QUAD_CONTAINER ||
		Command.m_Cmd != CMD_RENDER_QUAD_CONTAINER || Command.m_BufferContainerIndex < 0 || !Command.m_DrawNum)
		return false;
	auto &Previous = *static_cast<SCommand_RenderQuadContainer *>(m_pCmdBufferTail);
	if(Previous.m_BufferContainerIndex != Command.m_BufferContainerIndex || !Previous.m_DrawNum ||
		!Previous.m_State.SameRenderState(Command.m_State))
		return false;

	constexpr size_t BytesPerQuad = 6 * sizeof(unsigned);
	const auto First = reinterpret_cast<uintptr_t>(Previous.m_pOffset);
	const auto Next = reinterpret_cast<uintptr_t>(Command.m_pOffset);
	if(First % BytesPerQuad || Next < First || (Next - First) / sizeof(unsigned) != Previous.m_DrawNum ||
		Next % BytesPerQuad || Command.m_DrawNum % 6 || Next / BytesPerQuad > GRAPHICS_MAX_CONTAINER_QUADS ||
		Command.m_DrawNum / 6 > GRAPHICS_MAX_CONTAINER_QUADS - Next / BytesPerQuad)
		return false;
	Previous.m_DrawNum += Command.m_DrawNum;
	return true;
}

template<typename TTransform>
void CGraphics_Threaded::SubmitUnbufferedQuads(const SQuadContainer &Container, int Offset, int Count, bool ChangeWrapMode, TTransform Transform)
{
	FlushVertices(false);
	if(!m_pHudCapture && EmptySpriteTexture(m_State.m_Texture))
	{
		m_Drawing = EDrawing::NONE;
		return;
	}

	// 与立即绘制共用帧内写入区。数据区不足时使用暂存，命令区不足时由 Flush 在切换前取回顶点。
	const auto Prepare = [&](int VertexCount) {
		return m_Vertices.Prepare(m_FrameCommands.Current(), 0, VertexCount);
	};
	const auto Submit = [&](int VertexCount) {
		m_NumVertices = VertexCount;
		m_Drawing = EDrawing::QUADS;
		if(ChangeWrapMode)
			WrapClamp();
		FlushVertices(false);
		m_Drawing = EDrawing::NONE;
	};
	StreamGraphicsQuads<CCommandBuffer::MAX_VERTICES>(Container.m_vQuads, Offset, Count, ExpandQuadVertices(), Prepare, Transform, Submit);
}

void CGraphics_Threaded::RenderQuadContainer(int ContainerIndex, int QuadDrawNum)
{
	RenderQuadContainer(ContainerIndex, 0, QuadDrawNum);
}

void CGraphics_Threaded::RenderQuadContainer(int ContainerIndex, int QuadOffset, int QuadDrawNum, bool ChangeWrapMode)
{
	if(!IsQuadContainerIndexValid(ContainerIndex))
		return;

	SQuadContainer &Container = m_vQuadContainers[ContainerIndex];

	if(!GraphicsResolveQuadRange(Container.m_vQuads.size(), QuadOffset, QuadDrawNum))
		return;

	if(IsQuadContainerBufferingEnabled())
	{
		if(Container.m_QuadBufferContainerIndex == -1)
			return;

		if(!m_pHudCapture && EmptySpriteTexture(m_State.m_Texture))
		{
			WrapNormal();
			return;
		}

		const unsigned int RequiredIndices = GraphicsQuadIndicesToNotify(static_cast<size_t>(QuadOffset) + QuadDrawNum, CCommandBuffer::MAX_VERTICES / 4);
		if(RequiredIndices != 0)
			IndicesNumRequiredNotify(RequiredIndices);

		if(ChangeWrapMode)
			WrapClamp();

		CCommandBuffer::SCommand_RenderQuadContainer Cmd;
		Cmd.m_State = m_State;
		if(m_pHudCapture)
		{
			if(m_pHudCapture->m_Measure)
				for(int i = 0; i < QuadDrawNum; ++i)
					IncludeHudVertices(Container.m_vQuads[QuadOffset + i].m_aVertices, 4);
			ApplyHudProjection(Cmd.m_State);
		}
		Cmd.m_DrawNum = (unsigned int)QuadDrawNum * 6;
		Cmd.m_pOffset = GraphicsQuadIndexOffset(QuadOffset);
		Cmd.m_BufferContainerIndex = Container.m_QuadBufferContainerIndex;

		if(!m_FrameCommands.Current()->TryMergeQuadContainer(Cmd))
		{
			AddCmd(Cmd);
			m_FrameCommands.Current()->AddRenderCalls(1);
		}
	}
	else
		SubmitUnbufferedQuads(Container, QuadOffset, QuadDrawNum, ChangeWrapMode, [](auto *, int) {});
	WrapNormal();
}

CCommandBuffer::SCommand_RenderQuadContainerEx *CCommandBuffer::PreviousSprite(const SCommand_RenderQuadContainerEx &Command, bool Material)
{
	if(m_RecordingBackdrop || !m_pCmdBufferTail || m_pCmdBufferTail->m_Cmd != CMD_RENDER_QUAD_CONTAINER_EX ||
		(!Material && Command.m_DrawNum != 6) || Command.m_State.m_Texture < 0)
		return nullptr;
	auto *pLast = static_cast<SCommand_RenderQuadContainerEx *>(m_pCmdBufferTail);
	const auto &A = pLast->m_State;
	const auto &B = Command.m_State;
	if((pLast->m_pBatch && pLast->m_pBatch->m_UnitSprites) || pLast->m_DrawNum != Command.m_DrawNum ||
		Material != (pLast->m_pBatch && pLast->m_pBatch->m_GridDivisions != 0) ||
		(!pLast->m_pBatch && pLast->m_BufferContainerIndex != Command.m_BufferContainerIndex) ||
		A.m_Texture < 0 || A.m_BlendMode != B.m_BlendMode || A.m_WrapMode != B.m_WrapMode)
		return nullptr;
	// 按调用方的原始状态判断能否追加。追加成功后才允许改写引擎生成的临时裁剪。
	if(pLast->m_pBatch && pLast->m_pBatch->m_TextureScissor)
		return B.m_ClipEnable ? nullptr : pLast;
	if(A.m_ClipEnable != B.m_ClipEnable || A.m_ClipX != B.m_ClipX || A.m_ClipY != B.m_ClipY ||
		A.m_ClipW != B.m_ClipW || A.m_ClipH != B.m_ClipH)
		return nullptr;
	return pLast;
}

// 只接受中心对称、颜色为白、纹理坐标轴对齐的矩形。任意四边形和渐变继续读原始顶点。
static bool CanPackSprite(const GL_SVertex *p)
{
	const GL_SColor White(255, 255, 255, 255);
	return p[0].m_Pos == -p[2].m_Pos && p[1].m_Pos == vec2(p[2].m_Pos.x, p[0].m_Pos.y) &&
	       p[3].m_Pos == vec2(p[0].m_Pos.x, p[2].m_Pos.y) &&
	       p[1].m_Tex == vec2(p[2].m_Tex.x, p[0].m_Tex.y) && p[3].m_Tex == vec2(p[0].m_Tex.x, p[2].m_Tex.y) &&
	       p[0].m_Color == White && p[1].m_Color == White && p[2].m_Color == White && p[3].m_Color == White;
}

bool CCommandBuffer::ExtendSpriteBatch(SCommand_RenderQuadContainerEx::SBatch &Batch, unsigned Count, bool ExplicitUv)
{
	using TCommand = SCommand_RenderQuadContainerEx;
	if(!Batch.m_pLayers || !Count || Batch.m_Count >= TCommand::MAX_LAYERS || Count > TCommand::MAX_LAYERS - Batch.m_Count ||
		reinterpret_cast<const unsigned char *>(Batch.m_pLayers) + Batch.LayerBytes() != m_DataBuffer.DataPtr() + m_DataBuffer.DataUsed())
		return false;
	const bool Expand = ExplicitUv && !Batch.m_ExplicitUv;
	const size_t Vectors = Expand ? Batch.m_Count + Count * 4 : Count * Batch.LayerStride();
	if(!m_DataBuffer.Alloc(sizeof(vec4) * Vectors, alignof(vec4)))
		return false;
	if(Expand)
	{
		// 同批首次出现局部裁切才升为四向量。倒序原地展开，已记录的图层仍保持先后次序。
		auto Compact = Batch;
		Batch.m_ExplicitUv = true;
		for(unsigned i = Batch.m_Count; i > 0; --i)
			Batch.WriteLayer(i - 1, Compact.ReadLayer(i - 1));
	}
	return true;
}

// 在生成图层时只计算一次姿态、继承样式和纹理坐标。裁剪不改变绘图状态的继承顺序。
template<typename TSprite, typename FPack>
void CGraphics_Threaded::RecordSpriteLayers(std::span<const TSprite> Layers, CCommandBuffer::SState State, FPack &&Pack)
{
	const CSpriteClip Clip(State, ScreenWidth(), ScreenHeight(), m_ActiveRenderTarget.IsValid());
	unsigned Count = 0;
	for(const auto &Sprite : Layers)
	{
		const auto Layer = Pack(Sprite);
		if((State.m_BlendMode == EBlendMode::ALPHA && (Layer.m_Color.a == 0.f || m_TextureSlots.Coverage(Sprite.m_Texture.Id()).m_Empty)) ||
			Clip.Excludes(Layer))
			continue;
		m_aPreparedLayers[Count++] = {Sprite.m_Texture.Id(), Layer};
		if(Count == m_aPreparedLayers.size())
		{
			SubmitSpriteLayers(m_aPreparedLayers, State);
			Count = 0;
		}
	}
	if(Count)
		SubmitSpriteLayers(std::span(m_aPreparedLayers).first(Count), State);
}

// 沿用原顶点、纹理坐标和梯度，只收紧硬件裁剪。缩小采样、高级别 mip、旋转、
// 用户已有裁剪以及尺寸不同的离屏目标不根据零级纹素猜测覆盖范围。
CGraphics_Threaded::ESpriteCoverage CGraphics_Threaded::MeasureSpriteCoverage(std::span<const SPreparedLayer> Layers,
	const TSpriteCommand::SBatch &Layout, const CCommandBuffer::SState *pPrevious, CCommandBuffer::SState &State) const
{
	if(State.m_BlendMode != EBlendMode::ALPHA || State.m_ClipEnable || m_ActiveRenderTarget.IsValid())
		return ESpriteCoverage::ORIGINAL;
	// 按槽位检查一次，普通贴图不再逐层做屏幕空间测量。已有裁剪时还要判断新层是否完全落在其中。
	if(!pPrevious && std::none_of(Layout.m_aTextures, Layout.m_aTextures + Layout.m_NumTextures, [this](int Texture) {
		   return m_TextureSlots.Coverage(Texture).m_Width != 0;
	   }))
		return ESpriteCoverage::ORIGINAL;
	const int Width = ScreenWidth(), Height = ScreenHeight();
	if(Width <= 0 || Height <= 0 || Width > 16384 || Height > 16384 ||
		Width != m_DrawableWidth || Height != m_DrawableHeight || ViewportX() != 0)
		return ESpriteCoverage::ORIGINAL;
	const vec2 Size(Width, Height);
	vec2 Min = Size, Max(0.f, 0.f), FullMin = Size, FullMax(0.f, 0.f);
	bool Visible = false;
	const auto Include = [Size](vec2 &Lo, vec2 &Hi, vec2 A, vec2 B) {
		Lo.x = std::max(0.f, std::min(Lo.x, std::min(A.x, B.x)));
		Lo.y = std::max(0.f, std::min(Lo.y, std::min(A.y, B.y)));
		Hi.x = std::min(Size.x, std::max(Hi.x, std::max(A.x, B.x)));
		Hi.y = std::min(Size.y, std::max(Hi.y, std::max(A.y, B.y)));
	};
	for(const auto &Entry : Layers)
	{
		const auto &Layer = Entry.m_Layer;
		const auto &Coverage = m_TextureSlots.Coverage(Entry.m_Texture);
		const auto &P = Layer.m_Projection;
		const auto &G = Layer.m_Geometry;
		if(G.z != 0.f)
			return ESpriteCoverage::ORIGINAL;
		const vec2 Center(P.z, P.w);
		const vec2 Half(G.x * P.x, G.y * P.y);
		const vec2 A = P.x == 0.f ? Center : Center - Half;
		const vec2 B = P.x == 0.f ? vec2(G.x, G.y) : Center + Half;
		// 超远端点可能有明显的浮点消减。两个方向都充分放大才使用零级覆盖记录。
		if(!(std::abs(A.x) <= 8.f && std::abs(A.y) <= 8.f && std::abs(B.x) <= 8.f && std::abs(B.y) <= 8.f))
			return ESpriteCoverage::ORIGINAL;
		const vec2 Start = (A + vec2(1.f, 1.f)) * Size * 0.5f;
		const vec2 End = (B + vec2(1.f, 1.f)) * Size * 0.5f;
		const vec2 Span = End - Start;
		Include(FullMin, FullMax, Start, End);
		// 同批的实心小图标、图集和缩小采样仍保留完整几何范围。
		if(!Coverage.m_Width || !TSpriteCommand::SBatch::FullTexture(Layer.m_Uv) ||
			std::abs(Span.x) < Coverage.m_Width * 4.f || std::abs(Span.y) < Coverage.m_Height * 4.f)
		{
			Visible = true;
			Include(Min, Max, Start, End);
			continue;
		}

		vec2 Front(Coverage.m_Left, Coverage.m_Top);
		vec2 Back(Coverage.m_Right, Coverage.m_Bottom);
		if(State.m_WrapMode == EWrapMode::REPEAT)
		{
			// 重复寻址的最外侧可能读到对边，只有两边都有透明带才收紧该轴。
			if(!Coverage.m_Left || !Coverage.m_Right)
				Front.x = Back.x = 0.f;
			if(!Coverage.m_Top || !Coverage.m_Bottom)
				Front.y = Back.y = 0.f;
		}
		if(Layer.m_Uv.x > Layer.m_Uv.z)
			std::swap(Front.x, Back.x);
		if(Layer.m_Uv.y > Layer.m_Uv.w)
			std::swap(Front.y, Back.y);
		const vec2 Step = Span / vec2(Coverage.m_Width, Coverage.m_Height);
		const vec2 First = Start + Step * Front;
		const vec2 Last = End - Step * Back;
		if(std::max(First.x, Last.x) < -2.f || std::max(First.y, Last.y) < -2.f ||
			std::min(First.x, Last.x) > Size.x + 2.f || std::min(First.y, Last.y) > Size.y + 2.f)
			continue;
		Visible = true;
		Include(Min, Max, First, Last);
	}
	if(!Visible)
		return ESpriteCoverage::HIDDEN;

	// 向外再留两屏幕像素。小块节省不足以抵消额外的裁剪状态切换。
	int Left = std::max(0, static_cast<int>(Min.x) - 2);
	int Top = std::max(0, static_cast<int>(Min.y) - 2);
	int Right = std::min(Width, static_cast<int>(Max.x) + 3);
	int Bottom = std::min(Height, static_cast<int>(Max.y) + 3);
	const float Area = static_cast<float>((Right - Left) * (Bottom - Top));
	const float Original = (FullMax.x - FullMin.x) * (FullMax.y - FullMin.y);
	// 新层已完全包含在原裁剪内时无需扩大范围。否则只合并两次都能节省像素的区域。
	const bool WorthClipping = Original - Area >= 4096.f && Area <= Original * 0.75f;
	if(pPrevious)
	{
		const int X0 = pPrevious->m_ClipX;
		const int X1 = X0 + pPrevious->m_ClipW;
		const int Y1 = Height - pPrevious->m_ClipY;
		const int Y0 = Y1 - pPrevious->m_ClipH;
		if(!WorthClipping && (Left < X0 || Right > X1 || Top < Y0 || Bottom > Y1))
			return ESpriteCoverage::ORIGINAL;
		Left = std::min(Left, X0);
		Top = std::min(Top, Y0);
		Right = std::max(Right, X1);
		Bottom = std::max(Bottom, Y1);
	}
	else if(!WorthClipping)
		return ESpriteCoverage::ORIGINAL;
	State.m_ClipEnable = true;
	State.m_ClipX = Left;
	State.m_ClipY = Height - Bottom;
	State.m_ClipW = Right - Left;
	State.m_ClipH = Bottom - Top;
	return ESpriteCoverage::CLIPPED;
}

// 不按贴图重排。只延长状态兼容且仍在帧内存尾部的批次，空槽用尽即原地切段。
// 写入实例前一次性取得整段空间，跨命令缓冲后不再访问上一个批次的指针。
void CGraphics_Threaded::SubmitSpriteLayers(std::span<SPreparedLayer> Layers, const CCommandBuffer::SState &State)
{
	using TCommand = CCommandBuffer::SCommand_RenderQuadContainerEx;
	const unsigned Slots = std::min(m_SpriteTextureSlots, TCommand::MAX_TEXTURES);
	dbg_assert(Slots > 0, "sprite stream requires at least one texture slot");
	bool CanExtend = true;
	while(!Layers.empty())
	{
		TCommand Cmd{};
		Cmd.m_State = State;
		Cmd.m_State.m_Texture = Layers.front().m_Texture;
		Cmd.m_BufferContainerIndex = -1;
		Cmd.m_DrawNum = 6;
		auto *pBuffer = m_FrameCommands.Current();
		auto *pLast = CanExtend ? pBuffer->PreviousSprite(Cmd) : nullptr;
		auto *pBatch = pLast ? pLast->m_pBatch : nullptr;
		TCommand::SBatch Layout = pBatch ? *pBatch : TCommand::SBatch{};
		const unsigned First = Layout.m_Count;
		unsigned Count = 0;
		while(Count < Layers.size() && First + Count < TCommand::MAX_LAYERS)
		{
			const int Texture = Layers[Count].m_Texture;
			const unsigned Slot = Layout.TextureSlot(Texture);
			if(Slot == Slots)
				break;
			if(Slot == Layout.m_NumTextures)
				Layout.m_aTextures[Layout.m_NumTextures++] = Texture;
			if(!Layout.m_ExplicitUv && !TCommand::SBatch::FullTexture(Layers[Count].m_Layer.m_Uv))
				Layout.m_ExplicitUv = true;
			Layers[Count++].m_Layer.m_Geometry.w = static_cast<float>(Slot);
		}

		CanExtend = false;
		if(!Count)
			continue;
		auto Coverage = ESpriteCoverage::ORIGINAL;
		if(!pBatch || pBatch->m_TextureScissor)
			Coverage = MeasureSpriteCoverage(Layers.first(Count), Layout, pBatch ? &pLast->m_State : nullptr, Cmd.m_State);
		if(Coverage == ESpriteCoverage::HIDDEN)
		{
			// 本次提交只有透明边界入镜，不改变上个批次的实例、纹理槽和裁剪。
			Layers = Layers.subspan(Count);
			CanExtend = true;
			continue;
		}
		Layout.m_TextureScissor = Coverage == ESpriteCoverage::CLIPPED;
		if(pBatch)
		{
			if(!pBuffer->ExtendSpriteBatch(*pBatch, Count, Layout.m_ExplicitUv))
				continue;
			pLast->UpdateSpriteClip(Cmd.m_State);
			*pBatch = Layout;
		}
		else
		{
			AddCmdWithData(Cmd, Cmd.m_pBatch, sizeof(Layout) + sizeof(vec4) * Layout.LayerStride() * Count);
			pBatch = new(Cmd.m_pBatch) TCommand::SBatch(Layout);
			pBatch->m_pLayers = reinterpret_cast<vec4 *>(pBatch + 1);
			m_FrameCommands.Current()->AddRenderCalls(1);
		}
		for(unsigned i = 0; i < Count; ++i)
			pBatch->WriteLayer(First + i, Layers[i].m_Layer);
		pBatch->m_Count += Count;
		Layers = Layers.subspan(Count);
	}
}

void CGraphics_Threaded::RenderSpriteRects(std::span<const SSpriteRect> Rects)
{
	if(Rects.empty())
		return;
	if(!m_SpriteTextureSlots || m_pHudCapture || std::any_of(Rects.begin(), Rects.end(), [this](const auto &Rect) { return !IsTextureHandleAllocated(Rect.m_Texture); }))
	{
		IGraphics::RenderSpriteRects(Rects);
		return;
	}

	const auto Projection = m_State.ScreenTransform();
	RecordSpriteLayers(Rects, m_State, [&](const SSpriteRect &Rect) -> CCommandBuffer::SCommand_RenderQuadContainerEx::SLayer {
		const auto Color = NormalizeColor(Rect.m_Color);
		const ColorRGBA Tint(Color.r / 255.f, Color.g / 255.f, Color.b / 255.f, Color.a / 255.f);
		if(Rect.m_TopLeft && Rect.m_Rotation == 0.f)
		{
			// 相邻切片直接投影两个端点，不经过中心再加减半宽。零投影比例标识已在裁剪空间。
			const vec2 Scale(Projection.x, Projection.y);
			const vec2 Offset(Projection.z, Projection.w);
			const vec2 TL = Rect.m_Position * Scale + Offset;
			const vec2 BR = (Rect.m_Position + Rect.m_Size) * Scale + Offset;
			return {vec4(0.f, 0.f, TL.x, TL.y), vec4(BR.x, BR.y, 0.f, 0.f), Rect.m_Uv, Tint};
		}
		// 使用相机相对坐标，避免大地图中世界坐标变换后再相减的精度损失。
		const vec2 Pos = Rect.m_TopLeft ? Rect.m_Position + Rect.m_Size * 0.5f : Rect.m_Position;
		const vec2 Offset = (Pos - m_State.m_ScreenTL) + (Pos - m_State.m_ScreenBR);
		const vec2 Center = Offset / (m_State.m_ScreenBR - m_State.m_ScreenTL);
		return {vec4(Projection.x, Projection.y, Center.x, Center.y),
			vec4(Rect.m_Size.x * 0.5f, Rect.m_Size.y * 0.5f, Rect.m_Rotation, 0.f), Rect.m_Uv, Tint};
	});
	const auto &Last = Rects.back();
	m_State.m_Texture = Last.m_Texture.Id();
	m_Rotation = Last.m_Rotation;
	SetColor(Last.m_Color);
	QuadsSetSubset(Last.m_Uv.x, Last.m_Uv.y, Last.m_Uv.z, Last.m_Uv.w);
}

void CGraphics_Threaded::RenderSpriteLayers(int ContainerIndex, std::span<const SSpriteLayer> Layers)
{
	if(!m_SpriteTextureSlots || !IsQuadContainerBufferingEnabled() || m_pHudCapture || Layers.size() < 2 || !IsQuadContainerIndexValid(ContainerIndex))
	{
		IGraphics::RenderSpriteLayers(ContainerIndex, Layers);
		return;
	}

	auto &Container = m_vQuadContainers[ContainerIndex];
	if(Container.m_QuadBufferContainerIndex < 0)
	{
		IGraphics::RenderSpriteLayers(ContainerIndex, Layers);
		return;
	}

	size_t MaxOffset = 0;
	for(const auto &Layer : Layers)
	{
		if(static_cast<size_t>(Layer.m_QuadOffset) >= Container.m_vQuads.size() || !IsTextureHandleAllocated(Layer.m_Texture))
		{
			IGraphics::RenderSpriteLayers(ContainerIndex, Layers);
			return;
		}
		MaxOffset = std::max(MaxOffset, static_cast<size_t>(Layer.m_QuadOffset));
	}
	// 容器只追加，已有顶点在 Reset 前不会变化。
	while(Container.m_LayerPrefix <= MaxOffset)
	{
		if(!CanPackSprite(Container.m_vQuads[Container.m_LayerPrefix].m_aVertices))
		{
			IGraphics::RenderSpriteLayers(ContainerIndex, Layers);
			return;
		}
		++Container.m_LayerPrefix;
	}

	auto State = m_State;
	State.m_WrapMode = EWrapMode::CLAMP;
	RecordSpriteLayers(Layers, State, [&](const SSpriteLayer &Layer) -> CCommandBuffer::SCommand_RenderQuadContainerEx::SLayer {
		if(!Layer.m_InheritStyle)
		{
			SetColor(Layer.m_Color);
			m_Rotation = Layer.m_Rotation;
		}
		const auto Color = m_aColor[0];
		const auto *p = Container.m_vQuads[Layer.m_QuadOffset].m_aVertices;
		// 与单独绘制使用同一浮点运算顺序，尤其是眼睛的负缩放。
		State.m_ScreenTL = (m_State.m_ScreenTL - Layer.m_Position) / Layer.m_Scale;
		State.m_ScreenBR = (m_State.m_ScreenBR - Layer.m_Position) / Layer.m_Scale;
		return {State.ScreenTransform(), vec4(p[2].m_Pos.x, p[2].m_Pos.y, m_Rotation, 0.f),
			vec4(p[0].m_Tex.x, p[0].m_Tex.y, p[2].m_Tex.x, p[2].m_Tex.y), ColorRGBA(Color.r / 255.f, Color.g / 255.f, Color.b / 255.f, Color.a / 255.f)};
	});
	m_State.m_Texture = Layers.back().m_Texture.Id();
	WrapNormal();
}

bool CCommandBuffer::AppendSprite(SCommand_RenderQuadContainerEx &Previous, const SCommand_RenderQuadContainerEx &Command,
	const SVertex *pPrevious, const SVertex *pCurrent, unsigned MaxTextures)
{
	using TCommand = SCommand_RenderQuadContainerEx;
	using SBatch = TCommand::SBatch;
	using SLayer = TCommand::SLayer;
	if(!CanPackSprite(pCurrent) || MaxTextures == 0 || MaxTextures > TCommand::MAX_TEXTURES)
		return false;
	const auto Pack = [](const TCommand &Cmd, const SVertex *p, unsigned Slot) -> SLayer {
		return {Cmd.m_State.ScreenTransform(), vec4(p[2].m_Pos.x, p[2].m_Pos.y, Cmd.m_Rotation, static_cast<float>(Slot)),
			vec4(p[0].m_Tex.x, p[0].m_Tex.y, p[2].m_Tex.x, p[2].m_Tex.y), Cmd.m_VertexColor};
	};
	SBatch *pBatch = Previous.m_pBatch;
	const bool Existing = pBatch != nullptr;
	const auto Full = [](const SVertex *p) {
		return SBatch::FullTexture(vec4(p[0].m_Tex.x, p[0].m_Tex.y, p[2].m_Tex.x, p[2].m_Tex.y));
	};
	if(!pBatch)
	{
		if(!pPrevious || !CanPackSprite(pPrevious) || (MaxTextures == 1 && Command.m_State.m_Texture != Previous.m_State.m_Texture))
			return false;
		static_assert(alignof(SBatch) >= alignof(vec4) && sizeof(vec4) == 16);
		const bool Explicit = !Full(pPrevious) || !Full(pCurrent);
		void *pData = m_DataBuffer.Alloc(sizeof(SBatch) + 2 * (Explicit ? 4 : 3) * sizeof(vec4), alignof(SBatch));
		if(!pData)
			return false;
		pBatch = new(pData) SBatch{};
		pBatch->m_ExplicitUv = Explicit;
		pBatch->m_pLayers = reinterpret_cast<vec4 *>(pBatch + 1);
		pBatch->m_aTextures[0] = Previous.m_State.m_Texture;
		pBatch->m_NumTextures = 1;
		pBatch->WriteLayer(pBatch->m_Count++, Pack(Previous, pPrevious, 0));
		Previous.m_pBatch = pBatch;
	}
	const unsigned Slot = pBatch->TextureSlot(Command.m_State.m_Texture);
	if(Slot >= MaxTextures || (Existing && !ExtendSpriteBatch(*pBatch, 1, !Full(pCurrent))))
		return false;
	Previous.UpdateSpriteClip(Command.m_State);
	if(Slot == pBatch->m_NumTextures)
		pBatch->m_aTextures[pBatch->m_NumTextures++] = Command.m_State.m_Texture;
	pBatch->WriteLayer(pBatch->m_Count++, Pack(Command, pCurrent, Slot));
	return true;
}

void CGraphics_Threaded::RenderQuadContainerEx(int ContainerIndex, int QuadOffset, int QuadDrawNum, float X, float Y, float ScaleX, float ScaleY)
{
	if(!IsQuadContainerIndexValid(ContainerIndex))
		return;

	SQuadContainer &Container = m_vQuadContainers[ContainerIndex];

	if(!GraphicsResolveQuadRange(Container.m_vQuads.size(), QuadOffset, QuadDrawNum))
		return;

	if(IsQuadContainerBufferingEnabled())
	{
		if(Container.m_QuadBufferContainerIndex == -1)
			return;

		if(!m_pHudCapture && EmptySpriteTexture(m_State.m_Texture))
		{
			WrapNormal();
			return;
		}

		const unsigned int RequiredIndices = GraphicsQuadIndicesToNotify(static_cast<size_t>(QuadOffset) + QuadDrawNum, CCommandBuffer::MAX_VERTICES / 4);
		if(RequiredIndices != 0)
			IndicesNumRequiredNotify(RequiredIndices);

		SQuadContainer::SQuad &Quad = Container.m_vQuads[QuadOffset];
		CCommandBuffer::SCommand_RenderQuadContainerEx Cmd;

		WrapClamp();

		float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
		GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
		MapScreen((ScreenX0 - X) / ScaleX, (ScreenY0 - Y) / ScaleY, (ScreenX1 - X) / ScaleX, (ScreenY1 - Y) / ScaleY);
		Cmd.m_State = m_State;
		if(m_pHudCapture)
		{
			if(m_pHudCapture->m_Measure && m_aColor[0].a)
			{
				const vec2 Center = (Quad.m_aVertices[0].m_Pos + Quad.m_aVertices[2].m_Pos) * 0.5f;
				for(int i = 0; i < QuadDrawNum; ++i)
					IncludeHudVertices(Container.m_vQuads[QuadOffset + i].m_aVertices, 4, m_Rotation, Center);
			}
			ApplyHudProjection(Cmd.m_State);
		}
		MapScreen(ScreenX0, ScreenY0, ScreenX1, ScreenY1);

		Cmd.m_DrawNum = static_cast<unsigned int>(QuadDrawNum) * 6;
		Cmd.m_pOffset = GraphicsQuadIndexOffset(QuadOffset);
		Cmd.m_BufferContainerIndex = Container.m_QuadBufferContainerIndex;

		Cmd.m_VertexColor.r = (float)m_aColor[0].r / 255.f;
		Cmd.m_VertexColor.g = (float)m_aColor[0].g / 255.f;
		Cmd.m_VertexColor.b = (float)m_aColor[0].b / 255.f;
		Cmd.m_VertexColor.a = (float)m_aColor[0].a / 255.f;

		Cmd.m_Rotation = m_Rotation;

		// rotate before positioning
		Cmd.m_Center.x = Quad.m_aVertices[0].m_Pos.x + (Quad.m_aVertices[1].m_Pos.x - Quad.m_aVertices[0].m_Pos.x) / 2.f;
		Cmd.m_Center.y = Quad.m_aVertices[0].m_Pos.y + (Quad.m_aVertices[2].m_Pos.y - Quad.m_aVertices[0].m_Pos.y) / 2.f;

		// 单独提交的中心对称精灵与图层走相同的可见性判断。保留容器绘制后的寻址模式。
		if(!m_pHudCapture && QuadDrawNum == 1 && Cmd.m_State.m_Texture >= 0 &&
			(static_cast<size_t>(QuadOffset) < Container.m_LayerPrefix || CanPackSprite(Quad.m_aVertices)))
		{
			const vec2 Half = Quad.m_aVertices[2].m_Pos;
			const CSpriteClip Clip(Cmd.m_State, ScreenWidth(), ScreenHeight(), m_ActiveRenderTarget.IsValid());
			if((Cmd.m_VertexColor.a == 0.f && Cmd.m_State.m_BlendMode == EBlendMode::ALPHA) ||
				Clip.Excludes({Cmd.m_State.ScreenTransform(), vec4(Half.x, Half.y, m_Rotation, 0.f), {}, Cmd.m_VertexColor}))
			{
				WrapNormal();
				return;
			}
		}
		bool Merged = false;
		if(m_SpriteTextureSlots)
		{
			auto *pCommands = m_FrameCommands.Current();
			if(auto *pLast = pCommands->PreviousSprite(Cmd))
			{
				// 只有将单次容器绘制转为实例批次才需要回查旧顶点。已有批次可来自另一容器或动态图集。
				const GL_SVertex *pPrevious = nullptr;
				if(!pLast->m_pBatch)
				{
					const size_t LastOffset = GraphicsQuadFirstIndex(pLast->m_pOffset) / 6;
					if(LastOffset < Container.m_vQuads.size())
						pPrevious = Container.m_vQuads[LastOffset].m_aVertices;
				}
				Merged = pCommands->AppendSprite(*pLast, Cmd, pPrevious, Quad.m_aVertices, m_SpriteTextureSlots);
			}
		}
		if(!Merged)
		{
			AddCmd(Cmd);
			m_FrameCommands.Current()->AddRenderCalls(1);
		}
	}
	else
	{
		const auto Transform = [&](auto *pVertices, int VertexCount) {
			for(int n = 0; n < VertexCount; ++n)
			{
				pVertices[n].m_Pos.x *= ScaleX;
				pVertices[n].m_Pos.y *= ScaleY;
				pVertices[n].m_Color = m_aColor[0];
			}
			if(m_Rotation != 0)
			{
				CCommandBuffer::SPoint Center;
				Center.x = pVertices[0].m_Pos.x + (pVertices[1].m_Pos.x - pVertices[0].m_Pos.x) / 2.f;
				Center.y = pVertices[0].m_Pos.y + (pVertices[2].m_Pos.y - pVertices[0].m_Pos.y) / 2.f;
				Rotate(Center, pVertices, VertexCount);
			}
			for(int n = 0; n < VertexCount; ++n)
			{
				pVertices[n].m_Pos.x += X;
				pVertices[n].m_Pos.y += Y;
			}
		};
		SubmitUnbufferedQuads(Container, QuadOffset, QuadDrawNum, true, Transform);
	}
	WrapNormal();
}

void CGraphics_Threaded::RenderQuadContainerAsSprite(int ContainerIndex, int QuadOffset, float X, float Y, float ScaleX, float ScaleY)
{
	RenderQuadContainerEx(ContainerIndex, QuadOffset, 1, X, Y, ScaleX, ScaleY);
}

bool CGraphics_Threaded::IsColoredSpriteBufferingEnabled() const
{
	return m_ColoredSprites;
}

size_t CGraphics_Threaded::TryRenderUnitSprites(std::span<const SRenderSpriteInfo> Sprites, std::span<const SUnitSpriteRun> Runs)
{
	using TCommand = CCommandBuffer::SCommand_RenderQuadContainerEx;
	using TBatch = TCommand::SBatch;
	if(Runs.size() < 2 || m_pHudCapture || m_MaterialGridVectors < TBatch::UnitVectors(2))
		return 0;

	TBatch Layout{};
	Layout.m_GridDivisions = 1;
	Layout.m_UnitSprites = true;
	constexpr uint8_t Skip = TCommand::MAX_TEXTURES;
	uint8_t aSlots[TBatch::MAX_UNIT_SPRITES];
	size_t Consumed = 0;
	size_t Source = 0;
	for(const auto &Run : Runs)
	{
		if(!Run.m_Count || Run.m_Count > Sprites.size() - Source || Consumed >= TBatch::MAX_UNIT_SPRITES ||
			!IsTextureHandleAllocated(Run.m_Texture))
			break;
		// 透明段仍消耗调用方的源区间并继承状态，不占纹理槽和实例空间。
		if(m_State.m_BlendMode == EBlendMode::ALPHA && (!Run.m_Color.a || m_TextureSlots.Coverage(Run.m_Texture.Id()).m_Empty))
		{
			aSlots[Consumed++] = Skip;
			Source += Run.m_Count;
			continue;
		}
		if(Run.m_Count > TBatch::MAX_UNIT_SPRITES - Layout.m_Count || TBatch::UnitVectors(Layout.m_Count + Run.m_Count) > m_MaterialGridVectors)
			break;
		const auto Slot = Layout.TextureSlot(Run.m_Texture.Id());
		if(Slot >= m_MaterialTextureSlots)
			break;
		if(Slot == Layout.m_NumTextures)
			Layout.m_aTextures[Layout.m_NumTextures++] = Run.m_Texture.Id();
		aSlots[Consumed++] = static_cast<uint8_t>(Slot);
		Layout.m_Count += Run.m_Count;
		Source += Run.m_Count;
	}
	const bool Compact = Source != Layout.m_Count;
	if(!Consumed || (!Compact && (Consumed < 2 || (Layout.m_NumTextures == 1 && m_ColoredSprites && Layout.GridVectorCount() > 2 * Layout.m_Count))))
		return 0;

	const auto Finish = [&] {
		const auto &Last = Runs[Consumed - 1];
		m_State.m_Texture = Last.m_Texture.Id();
		std::fill(std::begin(m_aColor), std::end(m_aColor), Last.m_Color);
		WrapNormal();
		return Consumed;
	};
	if(!Layout.m_Count)
		return Finish();

	TCommand Cmd{};
	Cmd.m_State = m_State;
	Cmd.m_State.m_Texture = Layout.m_aTextures[0];
	Cmd.m_State.m_WrapMode = EWrapMode::CLAMP;
	Cmd.m_DrawNum = 6;
	Cmd.m_BufferContainerIndex = -1;
	AddCmdWithData(Cmd, Cmd.m_pBatch, sizeof(TBatch) + Layout.GridVectorCount() * sizeof(vec4));
	auto *pBatch = new(Cmd.m_pBatch) TBatch(Layout);
	auto *pData = pBatch->m_pGridData = reinterpret_cast<vec4 *>(pBatch + 1);
	pData[0] = vec4(1, 0, static_cast<float>(Layout.m_Count), 0);
	pData[1] = m_State.ScreenTransform();
	static_assert(sizeof(SRenderSpriteInfo) == sizeof(vec4) && offsetof(SRenderSpriteInfo, m_Scale) == 2 * sizeof(float) &&
		      offsetof(SRenderSpriteInfo, m_Rotation) == 3 * sizeof(float));
	if(!Compact)
		mem_copy(pData + 2, Sprites.data(), Layout.m_Count * sizeof(vec4));
	Source = 0;

	// 纹理槽和两个 8 位通道共用一个精确整数，最大 458751，浮点数能无损表示。
	// 每次写完整的 vec4，奇数批次的最后两个空分量也会初始化。
	auto *pColors = pData + 2 + Layout.m_Count;
	unsigned Index = 0;
	for(size_t i = 0; i < Consumed; ++i)
	{
		const auto &Run = Runs[i];
		if(Compact)
		{
			const size_t First = Source;
			Source += Run.m_Count;
			if(aSlots[i] == Skip)
				continue;
			mem_copy(pData + 2 + Index, Sprites.data() + First, Run.m_Count * sizeof(vec4));
		}
		const auto Color = Run.m_Color;
		const float RG = static_cast<float>((aSlots[i] << 16) | (Color.r << 8) | Color.g);
		const float BA = static_cast<float>((Color.b << 8) | Color.a);
		for(unsigned j = 0; j < Run.m_Count; ++j, ++Index)
		{
			auto &Pair = pColors[Index / 2];
			if(Index % 2 == 0)
				Pair = vec4(RG, BA, 0, 0);
			else
			{
				Pair.z = RG;
				Pair.w = BA;
			}
		}
	}
	m_FrameCommands.Current()->AddRenderCalls(1);
	return Finish();
}

void CGraphics_Threaded::RenderQuadContainerAsColoredSprites(int ContainerIndex, int QuadOffset, int DrawCount, const SColoredSprite *pSprites)
{
	if(IsColoredSpriteBufferingEnabled())
		SubmitSprites(ContainerIndex, QuadOffset, DrawCount, pSprites);
}

void CGraphics_Threaded::RenderQuadContainerAsSpriteMultiple(int ContainerIndex, int QuadOffset, int DrawCount, SRenderSpriteInfo *pRenderInfo)
{
	SubmitSprites(ContainerIndex, QuadOffset, DrawCount, pRenderInfo);
}

template<typename TSprite>
void CGraphics_Threaded::SubmitSprites(int ContainerIndex, int QuadOffset, int DrawCount, const TSprite *pSprites)
{
	constexpr bool Colored = std::is_same_v<TSprite, SColoredSprite>;
	if(!IsQuadContainerIndexValid(ContainerIndex))
		return;

	SQuadContainer &Container = m_vQuadContainers[ContainerIndex];

	int QuadCount = 1;
	if(DrawCount <= 0 || !pSprites ||
		!GraphicsResolveQuadRange(Container.m_vQuads.size(), QuadOffset, QuadCount))
		return;

	if(IsQuadContainerBufferingEnabled())
	{
		if(Container.m_QuadBufferContainerIndex == -1)
			return;

		if(!m_pHudCapture && (EmptySpriteTexture(m_State.m_Texture) ||
					     (!Colored && !m_aColor[0].a && m_State.m_BlendMode == EBlendMode::ALPHA)))
		{
			WrapNormal();
			return;
		}

		const unsigned int RequiredIndices = GraphicsQuadIndicesToNotify(static_cast<size_t>(QuadOffset) + 1, CCommandBuffer::MAX_VERTICES / 4);
		if(RequiredIndices != 0)
			IndicesNumRequiredNotify(RequiredIndices);

		WrapClamp();
		SQuadContainer::SQuad &Quad = Container.m_vQuads[0];
		CCommandBuffer::SCommand_RenderQuadContainerAsSpriteMultiple Cmd;

		Cmd.m_State = m_State;
		if(m_pHudCapture)
		{
			if(m_pHudCapture->m_Measure && (Colored || m_aColor[0].a))
			{
				const auto &aVertices = Container.m_vQuads[QuadOffset].m_aVertices;
				const vec2 Center = (aVertices[0].m_Pos + aVertices[2].m_Pos) * 0.5f;
				for(int i = 0; i < DrawCount; ++i)
				{
					const auto &Sprite = [&]() -> const SRenderSpriteInfo & {
						if constexpr(Colored)
							return pSprites[i].m_Sprite;
						else
							return pSprites[i];
					}();
					if constexpr(Colored)
						if(!pSprites[i].m_Color.a)
							continue;
					GL_SVertex aScaled[4];
					for(size_t j = 0; j < 4; ++j)
					{
						aScaled[j] = aVertices[j];
						aScaled[j].m_Pos = Sprite.m_Pos + aVertices[j].m_Pos * Sprite.m_Scale;
					}
					IncludeHudVertices(aScaled, 4, Sprite.m_Rotation, Sprite.m_Pos + Center * Sprite.m_Scale);
				}
			}
			ApplyHudProjection(Cmd.m_State);
		}

		Cmd.m_DrawNum = 1 * 6;
		Cmd.m_DrawCount = DrawCount;
		Cmd.m_pOffset = GraphicsQuadIndexOffset(QuadOffset);
		Cmd.m_BufferContainerIndex = Container.m_QuadBufferContainerIndex;

		Cmd.m_VertexColor.r = (float)m_aColor[0].r / 255.f;
		Cmd.m_VertexColor.g = (float)m_aColor[0].g / 255.f;
		Cmd.m_VertexColor.b = (float)m_aColor[0].b / 255.f;
		Cmd.m_VertexColor.a = (float)m_aColor[0].a / 255.f;

		// rotate before positioning
		Cmd.m_Center.x = Quad.m_aVertices[0].m_Pos.x + (Quad.m_aVertices[1].m_Pos.x - Quad.m_aVertices[0].m_Pos.x) / 2.f;
		Cmd.m_Center.y = Quad.m_aVertices[0].m_Pos.y + (Quad.m_aVertices[2].m_Pos.y - Quad.m_aVertices[0].m_Pos.y) / 2.f;

		// 连续数据只写入命令区一次，混色批次直接使用顶点着色器布局。
		constexpr int Limit = Colored ? MAX_COLORED_SPRITES : CMD_BUFFER_DATA_BUFFER_SIZE / sizeof(TSprite);
		for(int First = 0; First < DrawCount;)
		{
			const int Count = std::min(Limit, DrawCount - First);
			Cmd.m_DrawCount = Count;
			const size_t Bytes = Count * sizeof(TSprite);
			if constexpr(Colored)
			{
				AddCmdWithData(Cmd, Cmd.m_pColoredSprites, Bytes);
				mem_copy(Cmd.m_pColoredSprites, pSprites + First, Bytes);
				m_FrameCommands.Current()->AddRenderCalls(1);
			}
			else if(!IsColoredSpriteBufferingEnabled() || !m_FrameCommands.Current()->TryMergeColoredSprites(Cmd, pSprites + First))
			{
				AddCmdWithData(Cmd, Cmd.m_pRenderInfo, Bytes);
				mem_copy(Cmd.m_pRenderInfo, pSprites + First, Bytes);
				m_FrameCommands.Current()->AddRenderCalls((Count - 1) / gs_GraphicsMaxParticlesRenderCount + 1);
			}
			First += Count;
		}
		WrapNormal();
	}
	else if constexpr(!Colored)
	{
		for(int i = 0; i < DrawCount; ++i)
		{
			const auto &Sprite = pSprites[i];
			QuadsSetRotation(Sprite.m_Rotation);
			RenderQuadContainerAsSprite(ContainerIndex, QuadOffset, Sprite.m_Pos.x, Sprite.m_Pos.y, Sprite.m_Scale, Sprite.m_Scale);
		}
	}
}

template<typename T, typename F>
void CGraphics_Threaded::QueueBufferObject(int Index, size_t Size, void *pData, int Flags, CGraphicsUploadData<void> &Owned, F Accepted)
{
	constexpr size_t MaxStreamBytes = CCommandBuffer::MAX_VERTICES * std::max(sizeof(CCommandBuffer::SVertexTex3DStream), sizeof(CCommandBuffer::SVertexTex3D));
	dbg_assert(!(Flags & EBufferObjectCreateFlags::BUFFER_OBJECT_CREATE_FLAGS_ONE_TIME_USE_BIT) || Size <= MaxStreamBytes, "One-time buffer exceeds the vertex stream capacity");

	T Cmd;
	Cmd.m_BufferIndex = Index;
	Cmd.m_DataSize = Size;
	Cmd.m_Flags = Flags;
	Cmd.m_DeletePointer = Owned != nullptr;
	if(Owned || !pData || !Size)
	{
		Cmd.m_pUploadData = Owned.get();
		AddCmd(Cmd);
		Accepted();
		QmReleaseOwnershipToCommand(Owned);
		return;
	}

	if(Size <= CMD_BUFFER_DATA_BUFFER_SIZE)
	{
		AddCmdWithData(Cmd, Cmd.m_pUploadData, Size);
		Accepted();
		mem_copy(Cmd.m_pUploadData, pData, Size);
		return;
	}

	// 大块借用数据只在调用期间有效。创建命令一旦入队，即使分块中途失败也必须先删除再回收编号。
	AddCmd(Cmd);
	Accepted();
	for(size_t Offset = 0; Offset < Size;)
	{
		CCommandBuffer::SCommand_UpdateBufferObject Update;
		Update.m_BufferIndex = Index;
		Update.m_Offset = Offset;
		Update.m_DataSize = std::min<size_t>(Size - Offset, CMD_BUFFER_DATA_BUFFER_SIZE);
		AddCmdWithData(Update, Update.m_pUploadData, Update.m_DataSize);
		mem_copy(Update.m_pUploadData, static_cast<const unsigned char *>(pData) + Offset, Update.m_DataSize);
		Offset += Update.m_DataSize;
	}
}

int CGraphics_Threaded::CreateBufferObject(size_t UploadDataSize, void *pUploadData, int CreateFlags, bool IsMovedPointer)
{
	CGraphicsUploadData<void> Owned(IsMovedPointer ? pUploadData : nullptr);
	return m_BufferObjects.Create([&](auto &Creation) {
		QueueBufferObject<CCommandBuffer::SCommand_CreateBufferObject>(Creation.Index(), UploadDataSize, pUploadData, CreateFlags, Owned, [&] { Creation.Accepted(); });
	});
}

void CGraphics_Threaded::RecreateBufferObject(int BufferIndex, size_t UploadDataSize, void *pUploadData, int CreateFlags, bool IsMovedPointer)
{
	CGraphicsUploadData<void> Owned(IsMovedPointer ? pUploadData : nullptr);
	if(!m_BufferObjects.IsLive(BufferIndex))
	{
		log_error("graphics/buffer", "Ignoring stale buffer object index %d during recreate.", BufferIndex);
		return;
	}
	QueueBufferObject<CCommandBuffer::SCommand_RecreateBufferObject>(BufferIndex, UploadDataSize, pUploadData, CreateFlags, Owned, [] {});
}

void CGraphics_Threaded::DeleteBufferObject(int BufferIndex)
{
	if(BufferIndex == -1)
		return;
	if(!m_BufferObjects.IsLive(BufferIndex))
	{
		log_error("graphics/buffer", "Ignoring stale buffer object index %d during delete.", BufferIndex);
		return;
	}

	CCommandBuffer::SCommand_DeleteBufferObject Cmd;
	Cmd.m_BufferIndex = BufferIndex;
	AddCmd(Cmd);

	// also clear the buffer object index
	m_BufferObjects.Release(BufferIndex);
}

void CGraphics_Threaded::FlushPendingBufferObjectDeletes()
{
	try
	{
		m_BufferObjects.FlushPending([&](int Index) {
			CCommandBuffer::SCommand_DeleteBufferObject Cmd;
			Cmd.m_BufferIndex = Index;
			AddCmd(Cmd);
		});
	}
	catch(const std::bad_alloc &)
	{
	}
	catch(const std::length_error &)
	{
	}
}

void CGraphics_Threaded::FlushPendingMesh3DDeletes()
{
	try
	{
		m_Meshes3D.FlushPending([&](int MeshId) {
			CCommandBuffer::SCommand_DeleteMesh3D Cmd;
			Cmd.m_MeshId = MeshId;
			AddCmd(Cmd);
		});
	}
	catch(const std::bad_alloc &)
	{
	}
	catch(const std::length_error &)
	{
	}
}

int CGraphics_Threaded::CreateBufferContainer(SBufferContainerInfo *pContainerInfo)
{
	return CreateBufferContainerInternal(pContainerInfo->m_VertBufferBindingIndex, pContainerInfo->m_Stride, pContainerInfo->m_vAttributes);
}

int CGraphics_Threaded::CreateBufferContainerInternal(int BufferObjectIndex, int Stride, std::span<const SBufferContainerInfo::SAttribute> Attributes)
{
	return m_BufferContainers.Create(BufferObjectIndex, [&](int Index) {
		CCommandBuffer::SCommand_CreateBufferContainer Cmd;
		Cmd.m_BufferContainerIndex = Index;
		Cmd.m_AttrCount = Attributes.size();
		Cmd.m_Stride = Stride;
		Cmd.m_VertBufferBindingIndex = BufferObjectIndex;
		AddCmdWithData(Cmd, Cmd.m_pAttributes, Attributes.size_bytes());
		if(!Attributes.empty())
			mem_copy(Cmd.m_pAttributes, Attributes.data(), Attributes.size_bytes());
	});
}

void CGraphics_Threaded::DeleteBufferContainer(int &ContainerIndex, bool DestroyAllBO)
{
	if(ContainerIndex == -1)
		return;

	// 尚未分配或已归还的容器不能再次接入空闲链。
	if(!m_BufferContainers.IsAllocated(ContainerIndex))
	{
		log_error("graphics/buffer", "Ignoring stale buffer container index %d during delete.", ContainerIndex);
		ContainerIndex = -1;
		return;
	}

	CCommandBuffer::SCommand_DeleteBufferContainer Cmd;
	Cmd.m_BufferContainerIndex = ContainerIndex;
	Cmd.m_DestroyAllBO = DestroyAllBO;
	AddCmd(Cmd);

	if(DestroyAllBO)
	{
		// delete all associated references
		int BufferObjectIndex = m_BufferContainers.AssociatedBufferObject(ContainerIndex);
		if(BufferObjectIndex != -1)
		{
			// clear the buffer object index
			m_BufferObjects.Release(BufferObjectIndex);
		}
	}
	// also clear the buffer object index
	m_BufferContainers.Release(ContainerIndex);
	ContainerIndex = -1;
}

void CGraphics_Threaded::UpdateBufferContainerInternal(int ContainerIndex, SBufferContainerInfo *pContainerInfo)
{
	// 未分配的容器不能再修改关联对象。
	if(!m_BufferContainers.IsAllocated(ContainerIndex))
	{
		log_error("graphics/buffer", "Ignoring stale buffer container index %d during update.", ContainerIndex);
		return;
	}

	CCommandBuffer::SCommand_UpdateBufferContainer Cmd;
	Cmd.m_BufferContainerIndex = ContainerIndex;
	Cmd.m_AttrCount = pContainerInfo->m_vAttributes.size();
	Cmd.m_Stride = pContainerInfo->m_Stride;
	Cmd.m_VertBufferBindingIndex = pContainerInfo->m_VertBufferBindingIndex;
	AddCmdWithData(Cmd, Cmd.m_pAttributes, Cmd.m_AttrCount * sizeof(*Cmd.m_pAttributes));
	mem_copy(Cmd.m_pAttributes, pContainerInfo->m_vAttributes.data(), Cmd.m_AttrCount * sizeof(SBufferContainerInfo::SAttribute));

	m_BufferContainers.Bind(ContainerIndex, pContainerInfo->m_VertBufferBindingIndex);
}

void CGraphics_Threaded::IndicesNumRequiredNotify(unsigned int RequiredIndicesCount)
{
	// 所有使用缓冲索引的后端在初始化阶段均已准备好流式四边形的固定前缀。
	if(RequiredIndicesCount <= CCommandBuffer::MAX_VERTICES / 4 * 6 && RequiredIndicesCount % 6 == 0)
		return;
	CCommandBuffer::SCommand_IndicesRequiredNumNotify Cmd;
	Cmd.m_RequiredIndicesNum = RequiredIndicesCount;
	AddCmd(Cmd);
}

int CGraphics_Threaded::IssueInit()
{
	// The flags have to be kept consistent with flags set in the CGraphicsBackend_SDL_GL::SetWindowParams function!

	bool IsPurelyWindowed = g_Config.m_GfxFullscreen == 0;
	bool IsExclusiveFullscreen = g_Config.m_GfxFullscreen == 1;
	bool IsDesktopFullscreen = g_Config.m_GfxFullscreen == 2;
#ifndef CONF_FAMILY_WINDOWS
	//  Windowed fullscreen is only available on Windows, use desktop fullscreen on other platforms
	IsDesktopFullscreen |= g_Config.m_GfxFullscreen == 3;
#endif

	int Flags = 0;
	if(IsExclusiveFullscreen)
	{
		Flags |= IGraphicsBackend::INITFLAG_FULLSCREEN;
	}
	else if(IsDesktopFullscreen)
	{
		Flags |= IGraphicsBackend::INITFLAG_DESKTOP_FULLSCREEN;
	}
	else if(IsPurelyWindowed)
	{
		Flags |= IGraphicsBackend::INITFLAG_RESIZABLE;
		if(g_Config.m_GfxBorderless)
		{
			Flags |= IGraphicsBackend::INITFLAG_BORDERLESS;
		}
	}
	if(g_Config.m_GfxVsync)
	{
		Flags |= IGraphicsBackend::INITFLAG_VSYNC;
	}

	const int Result = m_pBackend->Init("DDNet Client", &g_Config.m_GfxScreen, &g_Config.m_GfxScreenWidth, &g_Config.m_GfxScreenHeight, &g_Config.m_GfxScreenRefreshRate, &g_Config.m_GfxFsaaSamples, Flags, &m_DesktopSize.x, &m_DesktopSize.y, &m_ScreenWidth, &m_ScreenHeight, m_pStorage);
	m_DrawableWidth = m_ScreenWidth;
	m_DrawableHeight = m_ScreenHeight;
	AddBackEndWarningIfExists();
	if(Result == 0)
	{
		m_GLUseTrianglesAsQuad = m_pBackend->UseTrianglesAsQuad();
		m_GLTileBufferingEnabled = m_pBackend->HasTileBuffering();
		m_GLQuadBufferingEnabled = m_pBackend->HasQuadBuffering();
		m_GLQuadContainerBufferingEnabled = m_pBackend->HasQuadContainerBuffering();
		m_SpriteTextureSlots = m_pBackend->SpriteTextureSlots();
		m_NonPositiveTextureLodBias = g_Config.m_GfxGLTextureLODBIAS <= 0;
		m_MaterialGridVectors = std::min(m_pBackend->MaterialGridVectors(), 512u);
		m_MaterialTextureSlots = std::clamp(m_pBackend->MaterialTextureSlots(), 1u, CCommandBuffer::SCommand_RenderQuadContainerEx::MAX_TEXTURES);
		m_GLTextBufferingEnabled = (m_GLQuadContainerBufferingEnabled && m_pBackend->HasTextBuffering());
		m_ColoredSprites = m_GLQuadContainerBufferingEnabled && m_pBackend->HasColoredSprites();
		RefreshTextCapabilities();
		m_SolidStream = m_pBackend->HasSolidStream();
		m_MaskTextures = m_pBackend->HasMaskTextures();
		m_GLUses2DTextureArrays = m_pBackend->Uses2DTextureArrays();
		m_GLHasTextureArraysSupport = m_pBackend->HasTextureArraysSupport();
		m_GLRenderTargetsSupported = m_pBackend->HasRenderTargets();
		m_GLRenderTargetGaussianBlurSupported = m_pBackend->HasRenderTargetGaussianBlur();
		m_GLBackbufferCaptureSupported = m_pBackend->HasBackbufferCapture();
		m_GLRenderTargetMSAASupported = m_pBackend->HasRenderTargetMSAA();
		m_RenderTargetMaxSamples = std::max(m_pBackend->RenderTargetMaxSamples(), 1);
		m_ReadbackCompletionSignal = m_pBackend->ReadbackCompletionSignal();
		m_GLRenderTargetExternalPassRequiresSingleSample = m_pBackend->RenderTargetExternalPassRequiresSingleSample();
		m_MultiSamplingCount = (uint32_t)std::max(g_Config.m_GfxFsaaSamples, 0);
		m_PendingMultiSamplingCount = -1;
		m_ScreenHiDPIScale = m_ScreenWidth / (float)g_Config.m_GfxScreenWidth;
		m_ScreenRefreshRate = g_Config.m_GfxScreenRefreshRate;
	}
	return Result;
}

// TClient
bool g_GraphicsForcedAspect = true;
void CGraphics_Threaded::SetForcedAspect(bool Force)
{
	if(!IsBackendInitialized())
		return;
	if(g_GraphicsForcedAspect == Force)
		return;
	g_GraphicsForcedAspect = Force;
	m_pBackend->GetViewportSize(m_DrawableWidth, m_DrawableHeight);
	m_ScreenHeight = m_DrawableHeight;
	AdjustViewport(false);
	UpdateViewport(m_ViewportX, 0, m_ScreenWidth, m_ScreenHeight, false);

	// kick the command buffer and wait
	KickCommandBuffer();
	WaitForIdle();

	for(auto &ResizeListener : m_vResizeListeners)
		ResizeListener();
}

void CGraphics_Threaded::SetGameScreenAspectOverride(float Aspect)
{
	Aspect = std::max(0.0f, Aspect);
	if(absolute(m_GameScreenAspectOverride - Aspect) < 0.0001f)
		return;

	m_GameScreenAspectOverride = Aspect;
	if(!IsBackendInitialized())
		return;

	for(auto &ResizeListener : m_vResizeListeners)
		ResizeListener();
}

void CGraphics_Threaded::AdjustViewport(bool SendViewportChangeToBackend)
{
	int InsetLeft = 0;
	int InsetRight = 0;
	m_pBackend->GetDisplayCutoutInsets(InsetLeft, InsetRight);
	m_ViewportX = InsetLeft;
	m_ScreenWidth = m_DrawableWidth - InsetLeft - InsetRight;

	// adjust the viewport to only allow certain aspect ratios
	// keep this in sync with backend_vulkan GetSwapImageSize's check
	if(m_ScreenHeight > 4 * m_ScreenWidth / 5 && g_GraphicsForcedAspect)
	{
		m_IsForcedViewport = true;
		m_ScreenHeight = 4 * m_ScreenWidth / 5;
	}
	else
	{
		m_IsForcedViewport = false;
	}

	if(SendViewportChangeToBackend && (m_ScreenWidth != m_DrawableWidth || m_ScreenHeight != m_DrawableHeight))
		UpdateViewport(m_ViewportX, 0, m_ScreenWidth, m_ScreenHeight, true);
}

void CGraphics_Threaded::UpdateViewport(int X, int Y, int W, int H, bool ByResize)
{
	CCommandBuffer::SCommand_Update_Viewport Cmd;
	Cmd.m_X = X;
	Cmd.m_Y = Y;
	Cmd.m_Width = W;
	Cmd.m_Height = H;
	Cmd.m_DrawableWidth = m_DrawableWidth;
	Cmd.m_DrawableHeight = m_DrawableHeight;
	Cmd.m_ByResize = ByResize;
	AddCmd(Cmd);
}

void CGraphics_Threaded::AddBackEndWarningIfExists()
{
	const char *pErrStr = m_pBackend->GetErrorString();
	if(pErrStr == nullptr)
		return;

	try
	{
		SWarning NewWarning;
		str_copy(NewWarning.m_aWarningMsg, Localize(pErrStr));
		AddWarning(NewWarning);
	}
	catch(const std::exception &Error)
	{
		log_error("graphics", "Failed to collect graphics warning: %s", Error.what());
	}
}

int CGraphics_Threaded::InitWindow()
{
	if(g_Config.m_QmGraphicsMode == graphics_backend::GRAPHICS_MODE_COMPATIBILITY || g_Config.m_QmGraphicsMode == graphics_backend::GRAPHICS_MODE_PERFORMANCE)
	{
		const char *pModeBackend = graphics_backend::BackendNameForGraphicsMode(g_Config.m_QmGraphicsMode);
		if(str_comp_nocase(g_Config.m_GfxBackend, pModeBackend) != 0)
		{
			str_copy(g_Config.m_GfxBackend, pModeBackend);
			g_Config.m_GfxGLMajor = 0;
			g_Config.m_GfxGLMinor = 0;
			g_Config.m_GfxGLPatch = 0;
		}
	}
#if defined(CONF_BACKEND_VULKAN) && !defined(BACKEND_NO_SDL)
	const char *pEnvDriver = SDL_getenv("DDNET_DRIVER");
	const bool VulkanForcedByEnvironment = pEnvDriver != nullptr && str_comp_nocase(pEnvDriver, "Vulkan") == 0;
	const bool VulkanConfigured = pEnvDriver == nullptr && str_comp_nocase(g_Config.m_GfxBackend, "Vulkan") == 0;
#else
	const bool VulkanForcedByEnvironment = false;
	const bool VulkanConfigured = false;
#endif
	const bool VulkanRequested = VulkanForcedByEnvironment || VulkanConfigured;
	const SOpenGLVersion ForcedVulkanConfigVersion{g_Config.m_GfxGLMajor, g_Config.m_GfxGLMinor, g_Config.m_GfxGLPatch};
	const auto SetAutomaticVulkanVersion = [=]() {
		if(VulkanRequested)
		{
			g_Config.m_GfxGLMajor = 0;
			g_Config.m_GfxGLMinor = 0;
			g_Config.m_GfxGLPatch = 0;
		}
	};
	const auto RestoreAutomaticVulkanConfig = [=]() {
		if(VulkanConfigured && str_comp_nocase(g_Config.m_GfxBackend, "Vulkan") == 0)
		{
			g_Config.m_GfxGLMajor = 0;
			g_Config.m_GfxGLMinor = 0;
			g_Config.m_GfxGLPatch = 0;
		}
	};
	const auto RestoreForcedVulkanConfig = [=]() {
		if(VulkanForcedByEnvironment)
		{
			g_Config.m_GfxGLMajor = ForcedVulkanConfigVersion.m_Major;
			g_Config.m_GfxGLMinor = ForcedVulkanConfigVersion.m_Minor;
			g_Config.m_GfxGLPatch = ForcedVulkanConfigVersion.m_Patch;
		}
	};
	SetAutomaticVulkanVersion();
	bool RestoreAutomaticOpenGLConfig = g_Config.m_GfxGLMajor == 0 && (str_comp_nocase(g_Config.m_GfxBackend, "OpenGL") == 0 || str_comp_nocase(g_Config.m_GfxBackend, "GLES") == 0);
	const auto RestoreAutomaticOpenGLConfigFn = [&RestoreAutomaticOpenGLConfig]() {
		if(RestoreAutomaticOpenGLConfig)
		{
			g_Config.m_GfxGLMajor = 0;
			g_Config.m_GfxGLMinor = 0;
			g_Config.m_GfxGLPatch = 0;
		}
	};
	const auto FinishSuccessfulInit = [&]() {
		if(VulkanConfigured && (str_comp_nocase(g_Config.m_GfxBackend, "OpenGL") == 0 || str_comp_nocase(g_Config.m_GfxBackend, "GLES") == 0))
			RestoreAutomaticOpenGLConfig = true;
		RestoreAutomaticOpenGLConfigFn();
		RestoreAutomaticVulkanConfig();
		RestoreForcedVulkanConfig();
		return 0;
	};
	int ErrorCode = IssueInit();
	if(ErrorCode == 0)
		return FinishSuccessfulInit();

	bool MetalFallbackAttempted = false;
	if(IsGraphicsBackendMetalInitError(ErrorCode))
	{
		MetalFallbackAttempted = true;
		// DDNET_DRIVER has precedence over the config, so force the fallback backend
		// explicitly for this second initialization attempt.
#if defined(CONF_BACKEND_OPENGL_ES)
		// iOS/Android 只有 OpenGL ES；显式 override 会绕过 DetectBackend 的 GLES 收敛。
		m_pBackend->SetBackendOverride(BACKEND_TYPE_OPENGL_ES);
#else
		m_pBackend->SetBackendOverride(BACKEND_TYPE_OPENGL);
#endif
		const auto SafeConfig = graphics_backend::SafeBackendConfig();
		str_copy(g_Config.m_GfxBackend, SafeConfig.m_pBackend);
		g_Config.m_GfxGLMajor = SafeConfig.m_GLMajor;
		g_Config.m_GfxGLMinor = SafeConfig.m_GLMinor;
		g_Config.m_GfxGLPatch = SafeConfig.m_GLPatch;
		g_Config.m_GfxFsaaSamples = SafeConfig.m_FsaaSamples;
		g_Config.m_GfxFullscreen = SafeConfig.m_Fullscreen;
		g_Config.m_GfxBorderless = SafeConfig.m_Borderless;
		log_warn("gfx", "Failed to initialize Metal. Falling back once to %s %d.%d.%d in windowed mode without FSAA.", SafeConfig.m_pBackend, SafeConfig.m_GLMajor, SafeConfig.m_GLMinor, SafeConfig.m_GLPatch);
		ErrorCode = IssueInit();
		if(ErrorCode == 0)
			return FinishSuccessfulInit();
	}

	// try disabling fsaa
	while(!MetalFallbackAttempted && g_Config.m_GfxFsaaSamples)
	{
		// 4 is the minimum required by OpenGL ES spec (GL_MAX_SAMPLES - https://www.khronos.org/registry/OpenGL-Refpages/es3.0/html/glGet.xhtml),
		// so can probably also be assumed for OpenGL
		if(g_Config.m_GfxFsaaSamples > 4)
			g_Config.m_GfxFsaaSamples = 4;
		else
			g_Config.m_GfxFsaaSamples = 0;

		if(g_Config.m_GfxFsaaSamples)
			log_warn("gfx", "Failed to initialize graphics. Lowering FSAA to %d and trying again.", g_Config.m_GfxFsaaSamples);
		else
			log_warn("gfx", "Failed to initialize graphics. Disabling FSAA and trying again.");

		ErrorCode = IssueInit();
		if(ErrorCode == 0)
			return FinishSuccessfulInit();
	}

	if(VulkanRequested)
	{
		// 环境变量优先于配置，回退时必须显式覆盖它选择的 Vulkan。
		if(VulkanForcedByEnvironment)
		{
#if defined(CONF_BACKEND_OPENGL_ES)
			m_pBackend->SetBackendOverride(BACKEND_TYPE_OPENGL_ES);
#else
			m_pBackend->SetBackendOverride(BACKEND_TYPE_OPENGL);
#endif
		}
		str_copy(g_Config.m_GfxBackend, "OpenGL");
		g_Config.m_GfxGLMajor = 0;
		g_Config.m_GfxGLMinor = 0;
		g_Config.m_GfxGLPatch = 0;
		RestoreAutomaticOpenGLConfig = true;
		log_warn("gfx", "Failed to initialize Vulkan. Falling back to automatically detected OpenGL.");
		ErrorCode = IssueInit();
		if(ErrorCode == 0)
			return FinishSuccessfulInit();
	}

	size_t GLInitTryCount = 0;
	while(IsGraphicsBackendOpenGLRetryableError(ErrorCode))
	{
		if(ErrorCode == EGraphicsBackendErrorCodes::GRAPHICS_BACKEND_ERROR_CODE_GL_CONTEXT_FAILED)
		{
			// try next smaller major/minor or patch version
			SOpenGLVersion AutoProbeVersion{g_Config.m_GfxGLMajor, g_Config.m_GfxGLMinor, g_Config.m_GfxGLPatch};
			if(RestoreAutomaticOpenGLConfig && NextAutoOpenGLProbeVersion(AutoProbeVersion))
			{
				g_Config.m_GfxGLMajor = AutoProbeVersion.m_Major;
				g_Config.m_GfxGLMinor = AutoProbeVersion.m_Minor;
				g_Config.m_GfxGLPatch = AutoProbeVersion.m_Patch;
			}
			else if(g_Config.m_GfxGLMajor >= 4)
			{
				g_Config.m_GfxGLMajor = 3;
				g_Config.m_GfxGLMinor = 3;
				g_Config.m_GfxGLPatch = 0;
			}
			else if(g_Config.m_GfxGLMajor == 3 && g_Config.m_GfxGLMinor >= 1)
			{
				g_Config.m_GfxGLMajor = 3;
				g_Config.m_GfxGLMinor = 0;
				g_Config.m_GfxGLPatch = 0;
			}
			else if(g_Config.m_GfxGLMajor == 3 && g_Config.m_GfxGLMinor == 0)
			{
				g_Config.m_GfxGLMajor = 2;
				g_Config.m_GfxGLMinor = 1;
				g_Config.m_GfxGLPatch = 0;
			}
			else if(g_Config.m_GfxGLMajor == 2 && g_Config.m_GfxGLMinor >= 1)
			{
				g_Config.m_GfxGLMajor = 2;
				g_Config.m_GfxGLMinor = 0;
				g_Config.m_GfxGLPatch = 0;
			}
			else if(g_Config.m_GfxGLMajor == 2 && g_Config.m_GfxGLMinor == 0)
			{
				g_Config.m_GfxGLMajor = 1;
				g_Config.m_GfxGLMinor = 5;
				g_Config.m_GfxGLPatch = 0;
			}
			else if(g_Config.m_GfxGLMajor == 1 && g_Config.m_GfxGLMinor == 5)
			{
				g_Config.m_GfxGLMajor = 1;
				g_Config.m_GfxGLMinor = 4;
				g_Config.m_GfxGLPatch = 0;
			}
			else if(g_Config.m_GfxGLMajor == 1 && g_Config.m_GfxGLMinor == 4)
			{
				g_Config.m_GfxGLMajor = 1;
				g_Config.m_GfxGLMinor = 3;
				g_Config.m_GfxGLPatch = 0;
			}
			else if(g_Config.m_GfxGLMajor == 1 && g_Config.m_GfxGLMinor == 3)
			{
				g_Config.m_GfxGLMajor = 1;
				g_Config.m_GfxGLMinor = 2;
				g_Config.m_GfxGLPatch = 1;
			}
			else if(g_Config.m_GfxGLMajor == 1 && g_Config.m_GfxGLMinor == 2)
			{
				g_Config.m_GfxGLMajor = 1;
				g_Config.m_GfxGLMinor = 1;
				g_Config.m_GfxGLPatch = 0;
			}
		}
		log_warn("gfx", "Failed to initialize graphics. Setting GL version %d.%d.%d and trying again.", g_Config.m_GfxGLMajor, g_Config.m_GfxGLMinor, g_Config.m_GfxGLPatch);

		// new gl version was set by backend, try again
		ErrorCode = IssueInit();
		if(ErrorCode == 0)
		{
			return FinishSuccessfulInit();
		}

		if(++GLInitTryCount >= 16)
		{
			// try something else
			break;
		}
	}

	// try lowering the resolution
	if(g_Config.m_GfxScreenWidth != 640 || g_Config.m_GfxScreenHeight != 480)
	{
		g_Config.m_GfxScreenWidth = 640;
		g_Config.m_GfxScreenHeight = 480;
		log_warn("gfx", "Failed to initialize graphics. Setting resolution to %dx%d and trying again.", g_Config.m_GfxScreenWidth, g_Config.m_GfxScreenHeight);

		if(IssueInit() == 0)
			return FinishSuccessfulInit();
	}

	// at the very end, just try to set to gl 1.4
	{
		g_Config.m_GfxGLMajor = 1;
		g_Config.m_GfxGLMinor = 4;
		g_Config.m_GfxGLPatch = 0;
		log_warn("gfx", "Failed to initialize graphics. Setting GL version %d.%d.%d and trying again.", g_Config.m_GfxGLMajor, g_Config.m_GfxGLMinor, g_Config.m_GfxGLPatch);

		if(IssueInit() == 0)
			return FinishSuccessfulInit();
	}

	log_error("gfx", "Failed to initialize graphics. Out of ideas.");
	return -1;
}

int CGraphics_Threaded::Init()
{
	const bool WasInitialized = m_pBackend != nullptr;
	// 设备重建后显示器/后端可能已经变化，旧模式缓存不能跨设备沿用。
	InvalidateVideoModeCache();

	// fetch pointers
	m_pStorage = Kernel()->RequestInterface<IStorage>();
	m_pEngine = Kernel()->RequestInterface<IEngine>();

	// 允许在同一个实例上重复初始化（图形设备故障恢复会走到这里）。
	// 之前这里直接覆盖 m_pBackend，会把旧 backend、SDL 窗口和渲染线程一起泄漏。
	if(m_pBackend != nullptr)
		Shutdown();

	// 设备可能已经换了一个：先让所有现存纹理句柄失效，再把槽位全部回收。
	// 必须在重建 backend 之前做，保证此后创建的资源都是新纪元的。
	if(!BumpTextureHandleEpochAndResetSlots())
	{
		log_error("graphics", "Failed to allocate texture slots.");
		return -1;
	}

	// 这三类资源由 vector 自身保存对象，没有独立的代数校验，因此必须连容器一起清空。
	// 只把空闲链表头置 -1 会把旧条目留成「看起来仍然已分配」的孤儿：
	// 旧的 GPU 对象已经随设备消失，但索引仍会被当作有效值返回。
	m_vQuadContainers.clear();
	m_FirstFreeQuadContainer = -1;
	m_BufferObjects.Clear();
	m_Meshes3D.Clear();
	m_In3DPass = false;
	m_BufferContainers.Clear();

	try
	{
		m_pBackend = CreateGraphicsBackend(Localize);
	}
	catch(const std::bad_alloc &)
	{
		log_error("graphics", "Failed to allocate graphics backend.");
		return -1;
	}
	if(InitWindow() != 0)
	{
		Shutdown();
		return -1;
	}

	for(auto &FakeMode : g_aFakeModes)
	{
		FakeMode.m_WindowWidth = FakeMode.m_CanvasWidth / m_ScreenHiDPIScale;
		FakeMode.m_WindowHeight = FakeMode.m_CanvasHeight / m_ScreenHiDPIScale;
		FakeMode.m_RefreshRate = g_Config.m_GfxScreenRefreshRate;
	}

	if(!m_FrameCommands.Initialize(*m_pBackend))
	{
		Shutdown();
		return -1;
	}

	if(!CreateNullTexture())
	{
		log_error("graphics", "Failed to queue placeholder textures.");
		// 已排队的占位纹理上传尚未提交，直接释放它们。
		m_FrameCommands.Current()->Reset();
		Shutdown();
		return -1;
	}
	if(WasInitialized)
		NotifyGraphicsResourcesReset();

	static constexpr LOG_COLOR GPU_INFO_LOG_COLOR = LOG_COLOR{153, 127, 255};
	log_info_color(GPU_INFO_LOG_COLOR, "gfx", "GPU vendor: %s", GetVendorString());
	log_info_color(GPU_INFO_LOG_COLOR, "gfx", "GPU renderer: %s", GetRendererString());
	log_info_color(GPU_INFO_LOG_COLOR, "gfx", "GPU version: %s", GetVersionString());

	AdjustViewport(true);

	return 0;
}

void CGraphics_Threaded::Shutdown()
{
	m_pScreenshotCompletions.reset();
	// 关闭流程可能由错误恢复和正常退出分别触发。backend 已释放后必须成为无操作。
	if(m_pBackend == nullptr)
		return;
	if(m_FrameCommands.Current() != nullptr)
	{
		if(m_In3DPass)
			End3D();
		FlushPendingBufferObjectDeletes();
		FlushPendingMesh3DDeletes();
	}

	// 游戏与文本模块在关闭时会追加资源销毁命令。先提交并等候，保证命令在 backend
	// 仍然存活时执行，不能直接丢弃当前 command buffer。
	if(m_FrameCommands.Current() != nullptr && m_FrameCommands.Current()->m_CommandCount > 0)
	{
		KickCommandBuffer();
		m_pBackend->WaitForIdle();
	}

	// shutdown the backend
	m_pBackend->Shutdown();
	m_PendingSample = {};
	m_PixelSamples.Reset();
	// 后端已结束所有借用；命令里的未接管信号必须先于请求存储完成清理。
	m_Vertices.Detach(0);
	m_VerticesTex3D.Detach(0);
	m_NumVertices = 0;
	m_FrameCommands.Release();

	m_RenderTargetReadbacks.Clear();
	m_VideoFrameReadbacks.Reset();
	m_RenderTargets.Clear();
	if(m_ActiveRenderTarget.IsValid())
		m_State = m_RenderTargetSavedState;
	m_ActiveRenderTarget.Invalidate();
	m_GLRenderTargetsSupported = false;
	m_GLRenderTargetGaussianBlurSupported = false;
	m_GLBackbufferCaptureSupported = false;
	m_GLRenderTargetMSAASupported = false;
	m_ReadbackCompletionSignal = false;
	m_OffscreenFrameTarget.Invalidate();
	m_OffscreenFrameWidth = 0;
	m_OffscreenFrameHeight = 0;
	m_VideoFrameTarget.Invalidate();
	m_VideoFrameActive = false;
	m_VideoFrameWidth = 0;
	m_VideoFrameHeight = 0;
	m_VideoFrameSampleCount = 1;
	SetRenderScreenSize(0, 0);

	delete m_pBackend;
	m_pBackend = nullptr;
	m_NullTexture.Invalidate();
	m_BlankTexture.Invalidate();
	m_TextureSlots.Reset(0);
	m_State.m_Texture = -1;
	m_BufferObjects.Clear();
	m_Meshes3D.Clear();
	m_In3DPass = false;
	m_BufferContainers.Clear();
}

int CGraphics_Threaded::GetNumScreens() const
{
	return m_pBackend->GetNumScreens();
}

const char *CGraphics_Threaded::GetScreenName(int Index) const
{
	return m_pBackend->GetScreenName(Index);
}

void CGraphics_Threaded::Minimize()
{
	m_pBackend->Minimize();

	for(auto &PropChangedListener : m_vPropChangeListeners)
		PropChangedListener();
}

void CGraphics_Threaded::HideWindow()
{
	// QmClient: 退出清理前隐藏窗口。直接转发到后端的 SDL 调用，不经过渲染线程，
	// 避免渲染队列卡住时窗口无法隐藏。
	m_pBackend->HideWindow();
}

void CGraphics_Threaded::ShowWindow()
{
	// 先把首个有效帧绘入后缓冲，再显示窗口；由调用方在可见窗口上交换帧。
	// 只同步首次显示，普通帧与失焦恢复不增加等待。
	KickCommandBuffer();
	WaitForIdle();
	m_pBackend->ShowWindow();
}

void CGraphics_Threaded::WarnPngliteIncompatibleImages(bool Warn)
{
	m_WarnPngliteIncompatibleImages = Warn;
}

void CGraphics_Threaded::SetWindowParams(int FullscreenMode, bool IsBorderless)
{
	InvalidateVideoModeCache();
	g_Config.m_GfxFullscreen = std::clamp(FullscreenMode, 0, 3);
	g_Config.m_GfxBorderless = (int)IsBorderless;

	m_pBackend->SetWindowParams(g_Config.m_GfxFullscreen, g_Config.m_GfxBorderless);
	CVideoMode CurMode;
	if(m_pBackend->GetCurrentVideoMode(CurMode, m_ScreenHiDPIScale, m_DesktopSize.x, m_DesktopSize.y, g_Config.m_GfxScreen))
		GotResized(CurMode.m_WindowWidth, CurMode.m_WindowHeight, CurMode.m_RefreshRate);

	for(auto &PropChangedListener : m_vPropChangeListeners)
		PropChangedListener();
}

bool CGraphics_Threaded::SetWindowScreen(int Index, bool MoveToCenter)
{
	InvalidateVideoModeCache();
	if(!m_pBackend->SetWindowScreen(Index, MoveToCenter, &m_DesktopSize))
	{
		return false;
	}

	// send a got resized event so that the current canvas size is requested
	GotResized(g_Config.m_GfxScreenWidth, g_Config.m_GfxScreenHeight, g_Config.m_GfxScreenRefreshRate);

	for(auto &PropChangedListener : m_vPropChangeListeners)
		PropChangedListener();

	return true;
}

bool CGraphics_Threaded::SwitchWindowScreen(int Index, bool MoveToCenter)
{
	const int IsFullscreen = g_Config.m_GfxFullscreen;
	const int IsBorderless = g_Config.m_GfxBorderless;
	const bool IsPurelyWindowed = IsFullscreen == 0 && !IsBorderless;

	if(!SetWindowScreen(Index, !IsPurelyWindowed || MoveToCenter))
	{
		return false;
	}

	if(IsFullscreen != 3 && !IsPurelyWindowed)
	{
		// Prevent window from being stretched over multiple monitors by temporarily switching to
		// windowed fullscreen mode on Windows, which is desktop fullscreen mode on other systems.
		SetWindowParams(3, false);
	}

	// In purely windowed mode we preserve the window's size instead of resizing to the screen.
	if(!IsPurelyWindowed)
	{
		CVideoMode CurMode;
		if(GetCurrentVideoMode(CurMode, Index))
		{
			g_Config.m_GfxScreenWidth = CurMode.m_WindowWidth;
			g_Config.m_GfxScreenHeight = CurMode.m_WindowHeight;
			g_Config.m_GfxScreenRefreshRate = CurMode.m_RefreshRate;

			ResizeToScreen();
		}
	}

	SetWindowParams(IsFullscreen, IsBorderless);
	return true;
}

void CGraphics_Threaded::Move(int x, int y)
{
#if defined(CONF_VIDEORECORDER)
	if(IVideo::Current() && IVideo::Current()->IsRecording())
		return;
#endif

	// Only handling CurScreen != m_GfxScreen doesn't work reliably
	const int CurScreen = m_pBackend->GetWindowScreen();
	// 拖动窗口会高频调用 Move()；只有跨屏才改变有效模式集合。不能为每次
	// 鼠标移动丢掉昂贵的显示模式枚举缓存，否则设置页拖动会再次冻结。
	if(m_CachedVideoModeScreen >= 0 && m_CachedVideoModeScreen != CurScreen)
		InvalidateVideoModeCache();
	if(!m_pBackend->UpdateDisplayMode(CurScreen, &m_DesktopSize))
		return;

	// send a got resized event so that the current canvas size is requested
	GotResized(g_Config.m_GfxScreenWidth, g_Config.m_GfxScreenHeight, g_Config.m_GfxScreenRefreshRate);

	for(auto &PropChangedListener : m_vPropChangeListeners)
		PropChangedListener();
}

void CGraphics_Threaded::SetScreenSize(int Width, int Height)
{
	m_ScreenWidth = Width;
	m_ScreenHeight = Height;
	UpdateViewport(0, 0, m_ScreenWidth, m_ScreenHeight, true);
}

bool CGraphics_Threaded::Resize(int w, int h, int RefreshRate)
{
#if defined(CONF_VIDEORECORDER)
	if(IVideo::Current() && IVideo::Current()->IsRecording())
		return false;
#endif

	if(WindowWidth() == w && WindowHeight() == h && RefreshRate == m_ScreenRefreshRate)
		return false;

	// if the size is changed manually, only set the window resize, a window size changed event is triggered anyway
	if(m_pBackend->ResizeWindow(w, h, RefreshRate))
	{
		CVideoMode CurMode;
		m_pBackend->GetCurrentVideoMode(CurMode, m_ScreenHiDPIScale, m_DesktopSize.x, m_DesktopSize.y, g_Config.m_GfxScreen);
		GotResized(w, h, RefreshRate);
		return true;
	}
	return false;
}

void CGraphics_Threaded::ResizeToScreen()
{
	if(Resize(g_Config.m_GfxScreenWidth, g_Config.m_GfxScreenHeight, g_Config.m_GfxScreenRefreshRate))
		return;

	// Revert config variables if the change was not accepted
	g_Config.m_GfxScreenWidth = ScreenWidth();
	g_Config.m_GfxScreenHeight = ScreenHeight();
	g_Config.m_GfxScreenRefreshRate = m_ScreenRefreshRate;
}

void CGraphics_Threaded::GotResized(int w, int h, int RefreshRate)
{
#if defined(CONF_VIDEORECORDER)
	if(IVideo::Current() && IVideo::Current()->IsRecording())
		return;
#endif

	// if RefreshRate is -1 use the current config refresh rate
	if(RefreshRate == -1)
		RefreshRate = g_Config.m_GfxScreenRefreshRate;
	if(!IsPlausibleRefreshRate(RefreshRate))
	{
		log_warn("gfx", "Ignoring implausible refresh rate during resize: %d", RefreshRate);
		RefreshRate = m_ScreenRefreshRate;
	}
	if(!IsPlausibleWindowSize(w, h))
	{
		log_warn("gfx", "Ignoring implausible resize dimensions: %dx%d", w, h);
		if(IsPlausibleWindowSize(g_Config.m_GfxScreenWidth, g_Config.m_GfxScreenHeight))
		{
			w = g_Config.m_GfxScreenWidth;
			h = g_Config.m_GfxScreenHeight;
		}
		else
		{
			w = LogicalWindowSizeFromViewport(m_ScreenWidth, m_ScreenHiDPIScale);
			h = LogicalWindowSizeFromViewport(m_ScreenHeight, m_ScreenHiDPIScale);
		}
	}

	// if the size change event is triggered, set all parameters and change the viewport
	auto PrevCanvasWidth = m_ScreenWidth;
	auto PrevCanvasHeight = m_ScreenHeight;
	const int PrevViewportX = m_ViewportX;
	m_pBackend->GetViewportSize(m_ScreenWidth, m_ScreenHeight);
	m_DrawableWidth = m_ScreenWidth;
	m_DrawableHeight = m_ScreenHeight;

	AdjustViewport(false);

	// SDL sends a window resize and a pixel size change for the same resize, so this is
	// called twice and the second call has nothing left to update.
	if(PrevCanvasWidth == m_ScreenWidth && PrevCanvasHeight == m_ScreenHeight && PrevViewportX == m_ViewportX &&
		w == g_Config.m_GfxScreenWidth && h == g_Config.m_GfxScreenHeight &&
		RefreshRate == m_ScreenRefreshRate)
	{
		return;
	}

	m_ScreenRefreshRate = RefreshRate;

	g_Config.m_GfxScreenWidth = w;
	g_Config.m_GfxScreenHeight = h;
	g_Config.m_GfxScreenRefreshRate = m_ScreenRefreshRate;

	auto OldDpi = m_ScreenHiDPIScale;
	m_ScreenHiDPIScale = m_ScreenWidth / (float)g_Config.m_GfxScreenWidth;

	// A DPI change must notify the listeners, since e.g. video modes
	// currently depend on it.
	if(OldDpi != m_ScreenHiDPIScale)
	{
		for(auto &PropChangedListener : m_vPropChangeListeners)
			PropChangedListener();
	}

	UpdateViewport(m_ViewportX, 0, m_ScreenWidth, m_ScreenHeight, true);

	// kick the command buffer and wait
	KickCommandBuffer();
	WaitForIdle();

	if(PrevCanvasWidth != m_ScreenWidth || PrevCanvasHeight != m_ScreenHeight)
	{
		for(auto &ResizeListener : m_vResizeListeners)
			ResizeListener();
	}
}

bool CGraphics_Threaded::IsScreenKeyboardShown()
{
	return m_pBackend->IsScreenKeyboardShown();
}

void CGraphics_Threaded::AddWindowResizeListener(WINDOW_RESIZE_FUNC pFunc)
{
	m_vResizeListeners.emplace_back(pFunc);
}

void CGraphics_Threaded::AddWindowPropChangeListener(WINDOW_PROPS_CHANGED_FUNC pFunc)
{
	m_vPropChangeListeners.emplace_back(pFunc);
}

void CGraphics_Threaded::AddGraphicsResourcesResetListener(GRAPHICS_RESOURCES_RESET_FUNC pFunc)
{
	m_vGraphicsResourcesResetListeners.emplace_back(pFunc);
}

bool CGraphics_Threaded::CreateNullTexture()
{
	// create null texture, will get id=0
	const size_t PixelSize = 4;
	const unsigned char aRed[] = {0xff, 0x00, 0x00, 0xff};
	const unsigned char aGreen[] = {0x00, 0xff, 0x00, 0xff};
	const unsigned char aBlue[] = {0x00, 0x00, 0xff, 0xff};
	const unsigned char aYellow[] = {0xff, 0xff, 0x00, 0xff};
	constexpr size_t NullTextureDimension = 16;
	unsigned char aNullTextureData[NullTextureDimension * NullTextureDimension * PixelSize];
	for(size_t y = 0; y < NullTextureDimension; ++y)
	{
		for(size_t x = 0; x < NullTextureDimension; ++x)
		{
			const unsigned char *pColor;
			if(x < NullTextureDimension / 2 && y < NullTextureDimension / 2)
				pColor = aRed;
			else if(x >= NullTextureDimension / 2 && y < NullTextureDimension / 2)
				pColor = aGreen;
			else if(x < NullTextureDimension / 2 && y >= NullTextureDimension / 2)
				pColor = aBlue;
			else
				pColor = aYellow;
			mem_copy(&aNullTextureData[(y * NullTextureDimension + x) * PixelSize], pColor, PixelSize);
		}
	}
	CImageInfo NullTextureInfo;
	NullTextureInfo.m_Width = NullTextureDimension;
	NullTextureInfo.m_Height = NullTextureDimension;
	NullTextureInfo.m_Format = CImageInfo::FORMAT_RGBA;
	NullTextureInfo.m_pData = aNullTextureData;
	const CTextureHandle NullTexture = LoadTextureRaw(NullTextureInfo, TextureLoadFlags(), "null-texture");
	if(!NullTexture.IsNullTexture())
		return false;

	// 全透明占位纹理（16x16，与空纹理同尺寸以满足整除校验，避免触发警告弹窗）：
	// sprite 超出自定义图集范围时按「不可见」处理用。
	constexpr size_t BlankTextureDimension = 16;
	unsigned char aBlankData[BlankTextureDimension * BlankTextureDimension * PixelSize] = {0};
	CImageInfo BlankTextureInfo;
	BlankTextureInfo.m_Width = BlankTextureDimension;
	BlankTextureInfo.m_Height = BlankTextureDimension;
	BlankTextureInfo.m_Format = CImageInfo::FORMAT_RGBA;
	BlankTextureInfo.m_pData = aBlankData;
	const CTextureHandle BlankTexture = LoadTextureRaw(BlankTextureInfo, TextureLoadFlags(), "blank-texture");
	if(!BlankTexture.IsValid())
		return false;

	m_NullTexture = NullTexture;
	m_BlankTexture = BlankTexture;
	return true;
}

void CGraphics_Threaded::NotifyGraphicsResourcesReset()
{
	++m_GraphicsResourcesResetVersion;
	for(const GRAPHICS_RESOURCES_RESET_FUNC &Listener : m_vGraphicsResourcesResetListeners)
	{
		if(Listener)
			Listener();
	}
}

int CGraphics_Threaded::GetWindowScreen()
{
	return m_pBackend->GetWindowScreen();
}

uint32_t CGraphics_Threaded::GetWindowId() const
{
	// 输入模块可能在图形后端关闭后才清理 SDL 文本输入。
	return m_pBackend == nullptr ? 0 : m_pBackend->GetWindowId();
}

void CGraphics_Threaded::WindowDestroyNtf(uint32_t WindowId)
{
	m_pBackend->WindowDestroyNtf(WindowId);

	CCommandBuffer::SCommand_WindowDestroyNtf Cmd;
	Cmd.m_WindowId = WindowId;
	AddCmd(Cmd);

	// wait
	KickCommandBuffer();
	WaitForIdle();
}

void CGraphics_Threaded::WindowCreateNtf(uint32_t WindowId)
{
	m_pBackend->WindowCreateNtf(WindowId);

	CCommandBuffer::SCommand_WindowCreateNtf Cmd;
#ifndef BACKEND_NO_SDL
	Cmd.m_pWindow = SDL_GetWindowFromID(WindowId);
#endif
	Cmd.m_WindowId = WindowId;
	AddCmd(Cmd);

	// wait
	KickCommandBuffer();
	WaitForIdle();
}

int CGraphics_Threaded::WindowActive()
{
	return m_pBackend->WindowActive();
}

int CGraphics_Threaded::WindowOpen()
{
	return m_pBackend->WindowOpen();
}

void CGraphics_Threaded::SetWindowGrab(bool Grab)
{
	m_pBackend->SetWindowGrab(Grab);
}

void CGraphics_Threaded::NotifyWindow()
{
	m_pBackend->NotifyWindow();
}

uint64_t CGraphics_Threaded::RequestPixelSample(ivec2 Position)
{
	const auto Backend = m_pBackend->GetBackendType();
	if((Backend != BACKEND_TYPE_VULKAN && Backend != BACKEND_TYPE_OPENGL && Backend != BACKEND_TYPE_OPENGL_ES && Backend != BACKEND_TYPE_METAL) ||
		Position.x < 0 || Position.x >= ScreenWidth() || Position.y < 0 || Position.y >= ScreenHeight())
		return 0;
	m_PendingSample = m_PixelSamples.Request(Position);
	return m_PendingSample.m_Ticket;
}

void CGraphics_Threaded::ReadPixel(ivec2 Position, ColorRGBA *pColor)
{
	dbg_assert(Position.x >= 0 && Position.x < ScreenWidth(), "ReadPixel position x out of range");
	dbg_assert(Position.y >= 0 && Position.y < ScreenHeight(), "ReadPixel position y out of range");

	m_ReadPixelPosition = Position;
	m_pReadPixelColor = pColor;
}

void CGraphics_Threaded::ReadPixelDirect(bool *pSwapped)
{
	if(m_pReadPixelColor == nullptr)
		return;

	CCommandBuffer::SCommand_TrySwapAndReadPixel Cmd;
	Cmd.m_Position = m_ReadPixelPosition;
	Cmd.m_pColor = m_pReadPixelColor;
	Cmd.m_pSwapped = pSwapped;
	AddCmd(Cmd);

	KickCommandBuffer();
	WaitForIdle();

	m_pReadPixelColor = nullptr;
}

void CGraphics_Threaded::TakeScreenshot(const char *pFilename)
{
	TakeScreenshot(pFilename, nullptr);
}

bool CGraphics_Threaded::PrepareScreenshotPath(const char *pFilename, char (&aScreenshotName)[IO_MAX_PATH_LENGTH])
{
	char aDate[20];
	str_timestamp(aDate, sizeof(aDate));
	if(screenshot_path::Prepare(m_pStorage, g_Config, pFilename, aDate, aScreenshotName))
		return true;
	try
	{
		SWarning Warning;
		str_copy(Warning.m_aWarningMsg, Localize("Failed to save screenshot"));
		AddWarning(Warning);
	}
	catch(const std::bad_alloc &)
	{
		// 失败提示本身申请失败时保留旧请求，避免再次退出截图入口。
	}
	catch(const std::length_error &)
	{
	}
	return false;
}

bool CGraphics_Threaded::QueueScreenshotSave(CImageInfo &&Image, const char *pScreenshotName, FScreenshotProcessor Processor, FScreenshotCallback Callback)
{
	FScreenshotCallback NoPreview;
	return screenshot_save::Finish(Image, NoPreview, Processor, [&](CImageInfo &&Captured, FScreenshotProcessor &&SaveProcessor) {
		FScreenshotCallback Completion;
		if(Callback)
		{
			if(!m_pScreenshotCompletions)
				m_pScreenshotCompletions = std::make_shared<screenshot_save::CCompletionQueue>();
			std::weak_ptr<screenshot_save::CCompletionQueue> Queue = m_pScreenshotCompletions;
			Completion = [Queue, OnSaved = std::move(Callback)](CImageInfo &&Result, const char *pPath) mutable {
				if(auto pQueue = Queue.lock())
					pQueue->Enqueue(std::move(Result), pPath, std::move(OnSaved));
			};
		}
		SWarning Warning;
		str_copy(Warning.m_aWarningMsg, Localize("Failed to save screenshot"));
		return std::make_shared<screenshot_save::CSaveJob>(m_pStorage, pScreenshotName, std::move(Captured), std::move(SaveProcessor), [this, Warning] { AddWarning(Warning); }, std::move(Completion)); }, [this](const auto &pJob) { return m_pEngine->TryAddJob(pJob); }, [this] {
		SWarning Warning;
		str_copy(Warning.m_aWarningMsg, Localize("Failed to save screenshot"));
		AddWarning(Warning); });
}

void CGraphics_Threaded::TakeScreenshot(const char *pFilename, FScreenshotCallback pfnCallback, FScreenshotProcessor pfnProcessor)
{
	if(!PrepareScreenshotPath(pFilename, m_aScreenshotName))
		return;
	m_pfnScreenshotCallback = std::move(pfnCallback);
	m_pfnScreenshotProcessor = std::move(pfnProcessor);
	m_DoScreenshot = true;
}

bool CGraphics_Threaded::TakeScreenshotFromImage(CImageInfo &&Image, const char *pFilename, FScreenshotCallback pfnCallback, FScreenshotProcessor pfnProcessor)
{
	if(Image.m_pData == nullptr || Image.m_Width == 0 || Image.m_Height == 0)
		return false;
	char aScreenshotName[IO_MAX_PATH_LENGTH];
	if(!PrepareScreenshotPath(pFilename, aScreenshotName))
		return false;
	// 大图在后台编码，保存完成后在 Swap 中从主线程交付图像和路径。
	return QueueScreenshotSave(std::move(Image), aScreenshotName, std::move(pfnProcessor), std::move(pfnCallback));
}

void CGraphics_Threaded::TakeCustomScreenshot(const char *pFilename)
{
	str_copy(m_aScreenshotName, pFilename);
	m_pfnScreenshotCallback = nullptr;
	m_pfnScreenshotProcessor = nullptr;
	m_DoScreenshot = true;
}

void CGraphics_Threaded::ReadFramebuffer(CImageInfo &Image)
{
	CCommandBuffer::SCommand_TrySwapAndScreenshot Cmd;
	Cmd.m_pImage = &Image;
	bool Swapped = false;
	Cmd.m_pSwapped = &Swapped;
	AddCmd(Cmd);
	KickCommandBuffer();
	WaitForIdle();
}

void CGraphics_Threaded::Swap(uint64_t ClientFrame)
{
	// 从这里起本帧的取样区域已经封闭，后续回调不能继续扩大旧画面的取样范围。
	AdvanceBackdropSwap();
	m_FrameCommands.Current()->DiscardUnusedBackdrop(true);
	if(m_In3DPass)
		End3D();
	// 回放菜单可以在渲染中停录。交换窗口前结束被放弃的离屏帧。
	if(m_VideoFrameActive)
		StopVideoFrame();

	FlushPendingBufferObjectDeletes();
	FlushPendingMesh3DDeletes();
	if(m_pScreenshotCompletions)
		m_pScreenshotCompletions->Flush();
#if defined(CONF_PLATFORM_IOS)
	int InsetLeft = 0;
	int InsetRight = 0;
	m_pBackend->GetDisplayCutoutInsets(InsetLeft, InsetRight);
	if(InsetLeft != m_ViewportX || m_DrawableWidth - InsetLeft - InsetRight != m_ScreenWidth)
		GotResized(g_Config.m_GfxScreenWidth, g_Config.m_GfxScreenHeight, -1);
#endif

#if defined(CONF_PLATFORM_MACOS)
	const bool PreviousMacosDiagnostics = m_MacosGraphicsDiagnosticsEnabled;
	const bool MacosDiagnostics = MacosGraphicsDiagnosticsEnabled();
	m_MacosGraphicsDiagnosticsEnabled = MacosDiagnostics;
	const auto SubmitStart = MacosDiagnostics ? time_get_nanoseconds() : std::chrono::nanoseconds::zero();
	double SubmitMs = 0.0;
	double FrameSerializationWaitMs = 0.0;
	bool FrameSerializationWait = false;
#endif
	bool Swapped = false;
	ScreenshotDirect(&Swapped);
	ReadPixelDirect(&Swapped);

	if(!Swapped)
	{
		CCommandBuffer::SCommand_Swap Cmd;
		Cmd.m_PixelSample = std::exchange(m_PendingSample, CFramePixelRequest{});
		Cmd.m_ClientFrame = ClientFrame;
		Cmd.m_pProbe = qm_smoothness::g_pPresent;
		// 只有主循环可在图形线程忙碌时继续处理输入，才提前回收前一帧。
		Cmd.m_LimitGpuQueue = g_Config.m_GfxAsyncRenderOld && !g_Config.m_GfxVsync;
#if defined(CONF_VIDEORECORDER)
		if(IVideo::Current())
			Cmd.m_LimitGpuQueue = false;
#endif
#if defined(CONF_PLATFORM_MACOS)
		if(graphics_backend::RequiresFrameSerializationWorkaround(m_pBackend->GetBackendType()))
			Cmd.m_LimitGpuQueue = false;
#endif
		AddCmd(Cmd);
	}
	else
		m_PendingSample = {};

	// 同步截图或取色已完成交换并归还命令区。仅在回调又追加命令时需要再次提交。
	if(!Swapped || m_FrameCommands.Current()->m_CommandCount != 0)
		KickCommandBuffer(!Swapped);
#if defined(CONF_PLATFORM_MACOS)
	if(MacosDiagnostics)
		SubmitMs = std::chrono::duration<double, std::milli>(time_get_nanoseconds() - SubmitStart).count();

	// MoltenVK needs serialized frame submission while SDL may destroy a drawable.
	// Native Metal must not inherit this Vulkan-only workaround.
	if(graphics_backend::RequiresFrameSerializationWorkaround(m_pBackend->GetBackendType()))
	{
		FrameSerializationWait = true;
		const auto WaitForIdleStart = MacosDiagnostics ? time_get_nanoseconds() : std::chrono::nanoseconds::zero();
		WaitForIdle();
		if(MacosDiagnostics)
			FrameSerializationWaitMs = std::chrono::duration<double, std::milli>(time_get_nanoseconds() - WaitForIdleStart).count();
	}

	if(!MacosDiagnostics)
	{
		if(PreviousMacosDiagnostics)
		{
			m_MacosGraphicsDiagnosticFrameCount = 0;
			m_MacosGraphicsDiagnosticSubmitMsSum = 0.0;
			m_MacosFrameSerializationWaitMsSum = 0.0;
			m_MacosFrameSerializationWaitCount = 0;
			m_RingCommandCount = 0;
			m_RingFlushCount = 0;
			m_RoundedRectSdfCommandCount = 0;
			m_RoundedRectSdfFlushCount = 0;
			m_BufferedTextCommandCount = 0;
			m_BufferedTextNoContainerCount = 0;
			m_BufferedTextZeroQuadCount = 0;
		}
	}
	else
	{
		const char *pBackend = GetVersionString();
		os_signpost_event_emit(MacosGraphicsSignpostLog(), OS_SIGNPOST_ID_EXCLUSIVE, "frame_submit", "submit_duration_ms=%{public}.3f frame_serialization_wait_ms=%{public}.3f backend=%{public}s drawable=%dx%d hidpi=%.3f", SubmitMs, FrameSerializationWaitMs, pBackend, m_ScreenWidth, m_ScreenHeight, m_ScreenHiDPIScale);

		if(PreviousMacosDiagnostics)
		{
			++m_MacosGraphicsDiagnosticFrameCount;
			m_MacosGraphicsDiagnosticSubmitMsSum += SubmitMs;
			if(FrameSerializationWait)
			{
				m_MacosFrameSerializationWaitMsSum += FrameSerializationWaitMs;
				m_MacosFrameSerializationWaitCount++;
			}
			if(m_MacosGraphicsDiagnosticFrameCount == 120)
			{
				const double FrameSerializationWaitMsAvg = m_MacosFrameSerializationWaitCount > 0 ? m_MacosFrameSerializationWaitMsSum / (double)m_MacosFrameSerializationWaitCount : 0.0;
				const int UnlimitedConfig = g_Config.m_GfxVsync == 0 && g_Config.m_GfxRefreshRate == 0 && g_Config.m_ClRefreshRate == 0;
				dbg_msg("perf/macos_graphics", "event=frame_submit sample_frames=120 submit_duration_ms_sum=%.3f submit_duration_ms_avg=%.3f frame_serialization_wait_count=%" PRIu64 " frame_serialization_wait_ms_sum=%.3f frame_serialization_wait_ms_avg=%.3f unlimited_config=%d vsync=%d gfx_refresh_rate=%d cl_refresh_rate=%d cl_refresh_rate_inactive=%d debug=%d cl_show_perf=%d async_render_old=%d backend=%s renderer=%s vendor=%s drawable_width=%d drawable_height=%d hidpi_scale=%.3f fullscreen=%d fsaa=%u refresh_hz=%d ring_commands_sum=%" PRIu64 " ring_flushes_sum=%" PRIu64 " rounded_sdf_commands_sum=%" PRIu64 " rounded_sdf_flushes_sum=%" PRIu64 " buffered_text_commands_sum=%" PRIu64 " buffered_text_no_container_sum=%" PRIu64 " buffered_text_zero_quad_sum=%" PRIu64,
					m_MacosGraphicsDiagnosticSubmitMsSum, m_MacosGraphicsDiagnosticSubmitMsSum / 120.0, m_MacosFrameSerializationWaitCount, m_MacosFrameSerializationWaitMsSum, FrameSerializationWaitMsAvg, UnlimitedConfig, g_Config.m_GfxVsync, g_Config.m_GfxRefreshRate, g_Config.m_ClRefreshRate, g_Config.m_ClRefreshRateInactive, g_Config.m_Debug, g_Config.m_ClShowPerf, g_Config.m_GfxAsyncRenderOld, pBackend, GetRendererString(), GetVendorString(), m_ScreenWidth, m_ScreenHeight, m_ScreenHiDPIScale, g_Config.m_GfxFullscreen, m_MultiSamplingCount, m_ScreenRefreshRate, m_RingCommandCount, m_RingFlushCount, m_RoundedRectSdfCommandCount, m_RoundedRectSdfFlushCount, m_BufferedTextCommandCount, m_BufferedTextNoContainerCount, m_BufferedTextZeroQuadCount);
				m_MacosGraphicsDiagnosticFrameCount = 0;
				m_MacosGraphicsDiagnosticSubmitMsSum = 0.0;
				m_MacosFrameSerializationWaitMsSum = 0.0;
				m_MacosFrameSerializationWaitCount = 0;
				m_RingCommandCount = 0;
				m_RingFlushCount = 0;
				m_RoundedRectSdfCommandCount = 0;
				m_RoundedRectSdfFlushCount = 0;
				m_BufferedTextCommandCount = 0;
				m_BufferedTextNoContainerCount = 0;
				m_BufferedTextZeroQuadCount = 0;
			}
		}
	}
#endif
	if(m_PendingMultiSamplingCount >= 0)
	{
		m_MultiSamplingCount = (uint32_t)m_PendingMultiSamplingCount;
		m_PendingMultiSamplingCount = -1;
	}
}

bool CGraphics_Threaded::SetVSync(bool State)
{
	if(!m_FrameCommands.Current())
		return true;

	// 切换垂直同步会让后端重建交换链。以前这里同步等待后端确认，
	// 等于把整条渲染管线在当前帧掐住——正好掐在开关动画中间，必卡。
	// 改成照常下发命令、配置乐观更新：重建发生在渲染线程自己的帧边界上，
	// 界面线程继续跑动画；真失败了下一帧的能力查询会把配置纠正回来。
	// 回执只由图形线程写入；界面不消费结果，重复提交前不重置旧命令仍可能写入的值。
	CCommandBuffer::SCommand_VSync Cmd;
	Cmd.m_VSync = State ? 1 : 0;
	Cmd.m_pRetOk = &m_QmVSyncAck;
	AddCmd(Cmd);
	KickCommandBuffer();

	g_Config.m_GfxVsync = State;
	return true;
}

bool CGraphics_Threaded::SetMultiSampling(uint32_t ReqMultiSamplingCount, uint32_t &MultiSamplingCountBackend)
{
	if(!m_FrameCommands.Current())
		return true;

	// add multisampling command
	bool RetOk = false;
	CCommandBuffer::SCommand_MultiSampling Cmd;
	Cmd.m_RequestedMultiSamplingCount = ReqMultiSamplingCount;
	Cmd.m_pRetMultiSamplingCount = &MultiSamplingCountBackend;
	Cmd.m_pRetOk = &RetOk;
	AddCmd(Cmd);

	// kick the command buffer
	KickCommandBuffer();
	WaitForIdle();
	if(RetOk)
	{
		// 切换前的命令已完成交接。仅在这个已有的同步点重新读取可用文字变体。
		RefreshTextCapabilities();
		if(MultiSamplingCountBackend > 0 || m_MultiSamplingCount == 0)
		{
			m_MultiSamplingCount = MultiSamplingCountBackend;
			m_PendingMultiSamplingCount = -1;
		}
		else
		{
			// Vulkan applies a change to zero samples when the next frame recreates
			// the swapchain. Keep capture disabled until that Swap command is queued.
			m_PendingMultiSamplingCount = 0;
		}
	}
	return RetOk;
}

// synchronization
void CGraphics_Threaded::InsertSignal(CSemaphore *pSemaphore)
{
	CCommandBuffer::SCommand_Signal Cmd;
	Cmd.m_pSemaphore = pSemaphore;
	AddCmd(Cmd);
}

bool CGraphics_Threaded::IsIdle() const
{
	return m_pBackend->IsIdle();
}

void CGraphics_Threaded::WaitForIdle()
{
	const bool GraphicsTrace = g_Config.m_QmGraphicsTrace >= 2;
	const auto WaitStart = GraphicsTrace ? time_get_nanoseconds() : std::chrono::nanoseconds::zero();
	m_pBackend->WaitForIdle();
	if(!m_ReadbackCompletionSignal)
		m_FrameCommands.CompleteSubmittedReadbacks();
	if(GraphicsTrace)
	{
		const double WaitMs = std::chrono::duration<double, std::milli>(time_get_nanoseconds() - WaitStart).count();
		if(WaitMs >= 8.0)
			dbg_msg("perf/graphics/thread", "event=wait_for_idle duration_ms=%.3f backend=%s", WaitMs, GetVersionString());
	}
}

void CGraphics_Threaded::AddWarning(const SWarning &Warning)
{
	const std::unique_lock<std::mutex> Lock(m_WarningsMutex);
	m_vWarnings.emplace_back(Warning);
}

std::optional<SWarning> CGraphics_Threaded::CurrentWarning()
{
	const std::unique_lock<std::mutex> Lock(m_WarningsMutex);
	if(m_vWarnings.empty())
	{
		return std::nullopt;
	}
	else
	{
		std::optional<SWarning> Result = std::make_optional(m_vWarnings[0]);
		m_vWarnings.erase(m_vWarnings.begin());
		return Result;
	}
}

std::optional<int> CGraphics_Threaded::ShowMessageBox(const CMessageBox &MessageBox)
{
	if(m_pBackend == nullptr)
	{
		return std::nullopt;
	}
	m_pBackend->WaitForIdle();
	return m_pBackend->ShowMessageBox(MessageBox);
}

bool CGraphics_Threaded::IsBackendInitialized()
{
	return m_pBackend != nullptr;
}

const char *CGraphics_Threaded::GetVendorString()
{
	return m_pBackend->GetVendorString();
}

const char *CGraphics_Threaded::GetVersionString()
{
	return m_pBackend->GetVersionString();
}

const char *CGraphics_Threaded::GetRendererString()
{
	return m_pBackend->GetRendererString();
}

const char *CGraphics_Threaded::GetFatalError() const
{
	return m_pBackend == nullptr ? "" : m_pBackend->GetFatalError();
}

bool CGraphics_Threaded::HasFatalError() const
{
	return m_pBackend != nullptr && m_pBackend->HasFatalError();
}

bool CGraphics_Threaded::TakeFatalError()
{
	return m_pBackend != nullptr && m_pBackend->TakeFatalError();
}

TGLBackendReadPresentedImageData &CGraphics_Threaded::GetReadPresentedImageDataFuncUnsafe()
{
	return m_pBackend->GetReadPresentedImageDataFuncUnsafe();
}

int CGraphics_Threaded::GetVideoModes(CVideoMode *pModes, int MaxModes, int Index)
{
	if(pModes == nullptr || MaxModes <= 0 || m_pBackend == nullptr)
		return 0;

	const bool DisplayAll = g_Config.m_GfxDisplayAllVideoModes != 0;
	if(m_CachedVideoModeScreen != Index ||
		m_CachedVideoModeAll != DisplayAll ||
		m_CachedVideoModeFullscreen != g_Config.m_GfxFullscreen ||
		m_CachedVideoModeDesktopWidth != m_DesktopSize.x ||
		m_CachedVideoModeDesktopHeight != m_DesktopSize.y ||
		m_CachedVideoModeHiDpiScale != m_ScreenHiDPIScale)
	{
		m_NumCachedVideoModes = 0;
		if(DisplayAll)
		{
			m_NumCachedVideoModes = std::min<size_t>(std::size(g_aFakeModes), QM_MAX_CACHED_VIDEO_MODES);
			mem_copy(m_aCachedVideoModes, g_aFakeModes, m_NumCachedVideoModes * sizeof(CVideoMode));
		}
		else
		{
			m_pBackend->GetVideoModes(m_aCachedVideoModes, QM_MAX_CACHED_VIDEO_MODES, &m_NumCachedVideoModes,
				m_ScreenHiDPIScale, m_DesktopSize.x, m_DesktopSize.y, Index);
		}
		m_CachedVideoModeScreen = Index;
		m_CachedVideoModeAll = DisplayAll;
		m_CachedVideoModeFullscreen = g_Config.m_GfxFullscreen;
		m_CachedVideoModeDesktopWidth = m_DesktopSize.x;
		m_CachedVideoModeDesktopHeight = m_DesktopSize.y;
		m_CachedVideoModeHiDpiScale = m_ScreenHiDPIScale;
	}

	const int Count = std::min(MaxModes, m_NumCachedVideoModes);
	mem_copy(pModes, m_aCachedVideoModes, Count * sizeof(CVideoMode));
	return Count;
}

void CGraphics_Threaded::InvalidateVideoModeCache()
{
	m_NumCachedVideoModes = 0;
	m_CachedVideoModeScreen = -1;
	m_CachedVideoModeAll = false;
	m_CachedVideoModeFullscreen = -1;
	m_CachedVideoModeDesktopWidth = -1;
	m_CachedVideoModeDesktopHeight = -1;
	m_CachedVideoModeHiDpiScale = -1.0f;
}

void CGraphics_Threaded::PrewarmVideoModes()
{
	CVideoMode aModes[QM_MAX_CACHED_VIDEO_MODES];
	(void)GetVideoModes(aModes, QM_MAX_CACHED_VIDEO_MODES, g_Config.m_GfxScreen);
}

bool CGraphics_Threaded::GetCurrentVideoMode(CVideoMode &CurMode, int Index)
{
	return m_pBackend->GetCurrentVideoMode(CurMode, m_ScreenHiDPIScale, m_DesktopSize.x, m_DesktopSize.y, Index);
}

extern IEngineGraphics *CreateEngineGraphicsThreaded()
{
	return new CGraphics_Threaded();
}
