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

#include <algorithm>
#include <array>
#include <cinttypes>
#include <cmath>
#include <limits>
#include <new>
#include <stdexcept>
#include <thread>
#include <vector>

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

// 与 data/shader/vulkan/rounded_rect_sdf.frag 的胶囊端头公式保持一致：
// 用于生成 Apple/丝滑胶囊的离屏模糊掩码轮廓，避免 CPU 圆形胶囊与 SDF 肩部错位。
static float QmSilkyCapsuleSdf(vec2 Point, vec2 HalfSize, float Radius)
{
	const float Drop = 0.04894348f;
	const float Span = 0.32669f;
	const float Power = 2.16882f;
	const bool Horizontal = HalfSize.x >= HalfSize.y;
	const float LongHalf = Horizontal ? HalfSize.x : HalfSize.y;
	const float Along = std::abs(Horizontal ? Point.x : Point.y);
	const float Across = std::abs(Horizontal ? Point.y : Point.x);
	const float R = Radius;
	const float Junction = LongHalf - R * (1.0f - 0.30901699f);
	if(Along >= Junction)
		return length(vec2(Along - (LongHalf - R), Across)) - R;
	const float Start = Junction - R * Span;
	if(Along <= Start)
		return Across - R;
	const float U = (Along - Start) / (R * Span);
	const float Edge = R * (1.0f - Drop * std::pow(U, Power));
	const float Slope = Drop * Power * std::pow(U, Power - 1.0f) / Span;
	return (Across - Edge) / std::sqrt(1.0f + Slope * Slope);
}

static float QmAppleCapsuleSdf(vec2 Point, vec2 HalfSize, float Radius, float Strength)
{
	const float Shoulder = 0.4154f;
	const float Phi0 = 0.5976f;
	const float HandleEdge = 0.2591f;
	const float HandleCap = 0.3102f;
	const bool Horizontal = HalfSize.x >= HalfSize.y;
	const float LongHalf = Horizontal ? HalfSize.x : HalfSize.y;
	const float Along = std::abs(Horizontal ? Point.x : Point.y);
	const float Across = std::abs(Horizontal ? Point.y : Point.x);
	const float R = Radius;
	const float Center = LongHalf - R;
	float A = std::clamp(Strength, 0.0f, 1.0f);
	A = std::min(A, std::max(Center, 0.0f) / std::max(Shoulder * R, 0.0001f));
	if(A <= 0.001f)
		return length(vec2(std::max(Along - Center, 0.0f), Across)) - R;
	const float Lambda = Shoulder * A * R;
	const float Phi = Phi0 * A;
	const float CapX = Center + R * std::sin(Phi);
	const float CapY = R * std::cos(Phi);
	const vec2 P0(Center - Lambda, R);
	const vec2 P1(P0.x + HandleEdge * A * R, R);
	const vec2 P3(CapX, CapY);
	const vec2 P2 = P3 - vec2(std::cos(Phi), -std::sin(Phi)) * (HandleCap * A * R);
	if(Along >= CapX)
		return length(vec2(Along - Center, Across)) - R;
	if(Along <= P0.x)
		return Across - R;
	float U = std::clamp((Along - P0.x) / std::max(P3.x - P0.x, 0.0001f), 0.0f, 1.0f);
	for(int i = 0; i < 3; i++)
	{
		const float V = 1.0f - U;
		const float X = V * V * V * P0.x + 3.0f * V * V * U * P1.x + 3.0f * V * U * U * P2.x + U * U * U * P3.x;
		const float DX = 3.0f * (V * V * (P1.x - P0.x) + 2.0f * V * U * (P2.x - P1.x) + U * U * (P3.x - P2.x));
		U = std::clamp(U - (X - Along) / (std::abs(DX) > 0.0001f ? DX : 0.0001f), 0.0f, 1.0f);
	}
	const float V = 1.0f - U;
	const vec2 Q = P0 * (V * V * V) + P1 * (3.0f * V * V * U) + P2 * (3.0f * V * U * U) + P3 * (U * U * U);
	const vec2 D = ((P1 - P0) * (V * V) + (P2 - P1) * (2.0f * V * U) + (P3 - P2) * (U * U)) * 3.0f;
	const float Slope = D.y / (std::abs(D.x) > 0.0001f ? D.x : 0.0001f);
	return (Across - Q.y) / std::sqrt(1.0f + Slope * Slope);
}

static float QmCapsuleSeamSdf(vec2 Point, vec2 HalfSize, float Radius, float Seam)
{
	if(Seam > 0.9f)
		return QmAppleCapsuleSdf(Point, HalfSize, Radius, std::clamp(Seam - 1.0f, 0.0f, 1.0f));
	return QmSilkyCapsuleSdf(Point, HalfSize, Radius);
}

static constexpr int CAPSULE_SEAM_MAX_CONTOUR_POINTS = 68;

// 采样胶囊上半象限轮廓（从顶边中点到最右端），再镜像成完整闭合轮廓。
// 固定容量栈数组：调用点在 RenderGaussianBlur 热路径，不能每次分配 vector。
static int QmBuildCapsuleSeamContour(vec2 HalfSize, float Radius, float Seam, bool Horizontal, std::array<vec2, CAPSULE_SEAM_MAX_CONTOUR_POINTS> &Contour)
{
	const float LongHalf = Horizontal ? HalfSize.x : HalfSize.y;
	const float Center = LongHalf - Radius;
	std::array<vec2, CAPSULE_SEAM_MAX_CONTOUR_POINTS> Half{};
	int QuarterCount = 0;
	Half[QuarterCount++] = vec2(0.0f, Radius);
	constexpr int SHOULDER_STEPS = 8;
	constexpr int CAP_STEPS = 8;
	const float Pi = 3.14159265358979323846f;
	if(Seam > 0.9f)
	{
		const float Shoulder = 0.4154f;
		const float Phi0 = 0.5976f;
		const float HandleEdge = 0.2591f;
		const float HandleCap = 0.3102f;
		float A = std::clamp(Seam - 1.0f, 0.0f, 1.0f);
		A = std::min(A, std::max(Center, 0.0f) / std::max(Shoulder * Radius, 0.0001f));
		if(A <= 0.001f)
		{
			if(Center > 0.001f)
				Half[QuarterCount++] = vec2(Center, Radius);
			for(int i = 1; i <= CAP_STEPS; ++i)
			{
				const float Angle = (float)i / (float)CAP_STEPS * Pi * 0.5f;
				Half[QuarterCount++] = vec2(Center + Radius * std::sin(Angle), Radius * std::cos(Angle));
			}
		}
		else
		{
			const float Lambda = Shoulder * A * Radius;
			const float Phi = Phi0 * A;
			const float CapX = Center + Radius * std::sin(Phi);
			const float CapY = Radius * std::cos(Phi);
			const vec2 P0(Center - Lambda, Radius);
			const vec2 P1(P0.x + HandleEdge * A * Radius, Radius);
			const vec2 P3(CapX, CapY);
			const vec2 P2 = P3 - vec2(std::cos(Phi), -std::sin(Phi)) * (HandleCap * A * Radius);
			if(P0.x > 0.001f)
				Half[QuarterCount++] = P0;
			for(int i = 1; i <= SHOULDER_STEPS; ++i)
			{
				const float U = (float)i / (float)SHOULDER_STEPS;
				const float V = 1.0f - U;
				Half[QuarterCount++] = P0 * (V * V * V) + P1 * (3.0f * V * V * U) + P2 * (3.0f * V * U * U) + P3 * (U * U * U);
			}
			for(int i = 1; i <= CAP_STEPS; ++i)
			{
				const float Beta = Phi + (float)i / (float)CAP_STEPS * (Pi * 0.5f - Phi);
				Half[QuarterCount++] = vec2(Center + Radius * std::sin(Beta), Radius * std::cos(Beta));
			}
		}
	}
	else
	{
		const float Drop = 0.04894348f;
		const float Span = 0.32669f;
		const float Power = 2.16882f;
		const float Junction = LongHalf - Radius * (1.0f - 0.30901699f);
		const float Start = Junction - Radius * Span;
		if(Start > 0.001f)
			Half[QuarterCount++] = vec2(Start, Radius);
		for(int i = 1; i <= SHOULDER_STEPS; ++i)
		{
			const float U = (float)i / (float)SHOULDER_STEPS;
			Half[QuarterCount++] = vec2(Start + U * (Junction - Start), Radius * (1.0f - Drop * std::pow(U, Power)));
		}
		const float Alpha0 = std::acos(0.30901699f);
		for(int i = 1; i <= CAP_STEPS; ++i)
		{
			const float Alpha = (1.0f - (float)i / (float)CAP_STEPS) * Alpha0;
			Half[QuarterCount++] = vec2(Center + Radius * std::cos(Alpha), Radius * std::sin(Alpha));
		}
	}
	// 先沿 x 轴镜像出上半轮廓，再沿 y 轴镜像成整圈。
	int HalfCount = QuarterCount;
	for(int i = QuarterCount - 2; i >= 0; --i)
		Half[HalfCount++] = vec2(Half[i].x, -Half[i].y);
	const auto MapPoint = [Horizontal](const vec2 &AC) { return Horizontal ? vec2(AC.x, AC.y) : vec2(AC.y, AC.x); };
	int Count = 0;
	for(int i = 0; i < HalfCount; ++i)
		Contour[Count++] = MapPoint(Half[i]);
	for(int i = HalfCount - 2; i >= 1; --i)
		Contour[Count++] = MapPoint(vec2(-Half[i].x, Half[i].y));
	return Count;
}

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

void CGraphics_Threaded::FlushVertices(bool KeepVertices)
{
	CCommandBuffer::SCommand_Render Cmd;
	EPrimitiveType PrimType;
	size_t PrimCount, NumVerts;
	FlushVerticesImpl(KeepVertices, PrimType, PrimCount, NumVerts, Cmd, sizeof(CCommandBuffer::SVertex));

	if(Cmd.m_pVertices != nullptr)
	{
		if(MeasuringHud())
			IncludeHudVertices(m_aVertices, NumVerts);
		mem_copy(Cmd.m_pVertices, m_aVertices, sizeof(CCommandBuffer::SVertex) * NumVerts);
	}
}

void CGraphics_Threaded::FlushVerticesTex3D()
{
	CCommandBuffer::SCommand_RenderTex3D Cmd;
	EPrimitiveType PrimType;
	size_t PrimCount, NumVerts;
	FlushVerticesImpl(false, PrimType, PrimCount, NumVerts, Cmd, sizeof(CCommandBuffer::SVertexTex3DStream));

	if(Cmd.m_pVertices != nullptr)
	{
		mem_copy(Cmd.m_pVertices, m_aVerticesTex3D, sizeof(CCommandBuffer::SVertexTex3DStream) * NumVerts);
	}
}

void CGraphics_Threaded::AddVertices(int Count)
{
	CommitGraphicsVertices(Count, m_NumVertices, [&] { FlushVertices(); });
}

void CGraphics_Threaded::AddVertices(int Count, CCommandBuffer::SVertex *pVertices)
{
	AddVertices(Count);
}

void CGraphics_Threaded::AddVertices(int Count, CCommandBuffer::SVertexTex3DStream *pVertices)
{
	CommitGraphicsVertices(Count, m_NumVertices, [&] { FlushVerticesTex3D(); });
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

	m_CurrentCommandBuffer = 0;
	m_pCommandBuffer = nullptr;
	m_apCommandBuffers[0] = nullptr;
	m_apCommandBuffers[1] = nullptr;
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
	m_RenderTargetActive = false;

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

void CGraphics_Threaded::LinesDraw(const CLineItem *pArray, size_t Num)
{
	dbg_assert(m_Drawing == EDrawing::LINES, "called Graphics()->LinesDraw without begin");

	if(Num == 0 || pArray == nullptr)
		return;
	const auto Write = [&](size_t Offset, int Batch) {
		const CLineItem *pItems = pArray + Offset;
		size_t VertexIndex = m_NumVertices;
		for(int i = 0; i < Batch; ++i)
		{
			m_aVertices[VertexIndex].m_Pos.x = pItems[i].m_X0;
			m_aVertices[VertexIndex].m_Pos.y = pItems[i].m_Y0;
			m_aVertices[VertexIndex].m_Tex = m_aTexture[0];
			m_aVertices[VertexIndex].m_Color = m_aColor[0];
			++VertexIndex;

			m_aVertices[VertexIndex].m_Pos.x = pItems[i].m_X1;
			m_aVertices[VertexIndex].m_Pos.y = pItems[i].m_Y1;
			m_aVertices[VertexIndex].m_Tex = m_aTexture[1];
			m_aVertices[VertexIndex].m_Color = m_aColor[1];
			++VertexIndex;
		}

		AddVertices(2 * Batch);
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

static CCommandBuffer::SCommand_Texture_Create LoadTextureCreateCommand(int TextureId, size_t Width, size_t Height, int Flags)
{
	CCommandBuffer::SCommand_Texture_Create Cmd;
	Cmd.m_Slot = TextureId;
	Cmd.m_Width = Width;
	Cmd.m_Height = Height;

	Cmd.m_Flags = 0;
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

IGraphics::CTextureHandle CGraphics_Threaded::LoadTextureRaw(const CImageInfo &Image, int Flags, const char *pTexName)
{
	dbg_assert(IsMainThread(), "GPU texture upload must be called from main thread");

	if(!m_pCommandBuffer)
		return {};
	LoadTextureAddWarning(Image.m_Width, Image.m_Height, Flags, pTexName);

	if(!TextureDimensionsFitBackend(Image.m_Width, Image.m_Height))
		return {};
	if(Image.m_pData == nullptr)
	{
		log_error("graphics", "Texture '%s' has no image data.", pTexName ? pTexName : "(no name)");
		return IGraphics::CTextureHandle();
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
	if(!AlreadyRgba)
	{
		log_warn("graphics", "Converted image '%s' to RGBA, consider making its file format RGBA.", pTexName ? pTexName : "(no name)");
	}

	auto Slots = m_TextureSlots.Reserve<1>();
	if(!Slots.IsValid())
		return {};
	try
	{
		CCommandBuffer::SCommand_Texture_Create Cmd = LoadTextureCreateCommand(Slots.Id(), Image.m_Width, Image.m_Height, Flags);
		Cmd.m_pData = pData.get();
		AddCmd(Cmd);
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
	if(!m_pCommandBuffer)
		return {};
	if(Source.m_Format != CImageInfo::FORMAT_RGBA)
		return LoadTextureRaw(Source, Flags, pTexName);

	const size_t Width = Source.m_Width, Height = Source.m_Height;
	LoadTextureAddWarning(Width, Height, Flags, pTexName);
	size_t DataSize = 0;
	if(!TextureUploadDataSize(Width, Height, 4, DataSize))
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
		CCommandBuffer::SCommand_Texture_Create Cmd = LoadTextureCreateCommand(Slots.Id(), Width, Height, Flags);
		Cmd.m_pData = pData.get();
		AddCmd(Cmd);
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
	if(!m_pCommandBuffer)
		return false;

	int TextureId = -1;
	uint32_t TextureGeneration = 0;
	try
	{
		LoadTextureAddWarning(Image.m_Width, Image.m_Height, Flags, pTexName);
		if(!TryQueueGraphicsTextureUploadOwned(Image, Release, m_TextureSlots, [&](int Slot, size_t Width, size_t Height, uint8_t *pData, const SGraphicsUploadRelease &OwnedRelease) {
				   auto Cmd = LoadTextureCreateCommand(Slot, Width, Height, Flags);
				   Cmd.m_pData = pData;
				   Cmd.m_Release = OwnedRelease;
				   if(m_pCommandBuffer->AddCommandUnsafe(Cmd))
					   return true;
				   // 只提交旧缓冲；当前命令仍由调用方持有，不使用断言式接收。
				   KickCommandBuffer();
				   return m_pCommandBuffer->AddCommandUnsafe(Cmd); }, TextureId, TextureGeneration))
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

IGraphics::CRenderTargetHandle CGraphics_Threaded::CreateRenderTargetInternal(int Width, int Height, int SampleCount, bool WithDepth)
{
	if(!m_pCommandBuffer || !IsRenderTargetSupported() || Width <= 0 || Height <= 0)
		return CRenderTargetHandle();

	const int Samples = std::clamp(SampleCount, 1, m_RenderTargetMaxSamples);
	if(Samples > 1 && !IsMultisampleRenderTargetSupported())
		return CRenderTargetHandle();

	const int TargetId = m_RenderTargets.Allocate(Width, Height, Samples);
	if(TargetId < 0)
		return CRenderTargetHandle();

	CCommandBuffer::SCommand_RenderTarget_Create Cmd;
	Cmd.m_TargetId = TargetId;
	Cmd.m_Width = Width;
	Cmd.m_Height = Height;
	Cmd.m_SampleCount = Samples;
	Cmd.m_WithDepth = WithDepth;

	bool Queued = m_pCommandBuffer->AddCommandUnsafe(Cmd);
	if(!Queued)
	{
		KickCommandBuffer();
		Queued = m_pCommandBuffer->AddCommandUnsafe(Cmd);
	}
	if(!Queued)
	{
		// 创建命令没有入队，直接归还仅在前端预留的槽位。
		m_RenderTargets.Release(TargetId, false, [](int) {});
		return CRenderTargetHandle();
	}

	return CreateRenderTargetHandle(TargetId);
}

void CGraphics_Threaded::DestroyRenderTarget(CRenderTargetHandle *pTarget)
{
	if(!pTarget || !pTarget->IsValid())
		return;
	const int TargetId = pTarget->Id();
	if(!m_RenderTargets.IsLive(TargetId))
	{
		pTarget->Invalidate();
		return;
	}

	FlushVertices();
	m_RenderTargets.Release(TargetId, m_RenderTargetActive, [this](int Id) {
		CCommandBuffer::SCommand_RenderTarget_Destroy Cmd;
		Cmd.m_TargetId = Id;
		AddCmd(Cmd);
	});
	pTarget->Invalidate();
}

bool CGraphics_Threaded::BeginRenderTarget(CRenderTargetHandle Target, ColorRGBA ClearColor)
{
	if(!IsRenderTargetSupported() || m_RenderTargetActive || !Target.IsValid())
		return false;
	const size_t TargetId = Target.Id();
	if(!m_RenderTargets.IsLive(TargetId))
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
	Cmd.m_State = m_State;
	Cmd.m_State.m_ClipEnable = false;
	AddCmd(Cmd);
	m_RenderTargetActive = true;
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
	if(!IsRenderTargetSupported() || !m_RenderTargetActive)
		return;
	if(m_In3DPass)
		End3D();
	FlushVertices();
	m_State = m_RenderTargetSavedState;
	CCommandBuffer::SCommand_RenderTarget_End Cmd;
	Cmd.m_State = m_State;
	AddCmd(Cmd);
	m_RenderTargetActive = false;
	m_RenderTargets.FlushDeferred([this](int Id) {
		CCommandBuffer::SCommand_RenderTarget_Destroy DestroyCmd;
		DestroyCmd.m_TargetId = Id;
		AddCmd(DestroyCmd);
	});
}

void CGraphics_Threaded::DrawRenderTarget(CRenderTargetHandle Target, const SRenderTargetDrawParams &InputParams)
{
	if(!IsRenderTargetSupported() || !Target.IsValid() || InputParams.m_W <= 0.0f || InputParams.m_H <= 0.0f)
		return;
	const size_t TargetId = Target.Id();
	if(!m_RenderTargets.IsLive(TargetId))
		return;

	SRenderTargetDrawParams Params = InputParams;
	if(Params.m_NativeTextureCoordinates)
		Params.SetNativeTextureCoordinates(m_pBackend->GetBackendType());
	FlushVertices();
	CCommandBuffer::SCommand_RenderTarget_Draw Cmd;
	Cmd.m_TargetId = TargetId;
	Cmd.m_X = Params.m_X;
	Cmd.m_Y = Params.m_Y;
	Cmd.m_W = Params.m_W;
	Cmd.m_H = Params.m_H;
	Cmd.m_Alpha = std::clamp(Params.m_Alpha, 0.0f, 1.0f);
	Cmd.m_DitherBand = Params.m_DitherBand ? 1 : 0;
	Cmd.m_State = m_State;
	if(m_pHudCapture && Cmd.m_Alpha > 0)
	{
		IncludeHudBounds(vec2(Cmd.m_X, Cmd.m_Y), vec2(Cmd.m_X + Cmd.m_W, Cmd.m_Y + Cmd.m_H));
		ApplyHudProjection(Cmd.m_State);
	}
	Cmd.m_State.m_WrapMode = EWrapMode::CLAMP;
	if(Params.m_Opaque)
		Cmd.m_State.m_BlendMode = EBlendMode::NONE;

	// 四角每角至多 NumSegments / 2 个四边形，另有中心和四条边。
	static_assert(RECT_CORNER_SEGMENTS >= 2 && RECT_CORNER_SEGMENTS % 2 == 0);
	constexpr int ProjectionColumns = 4;
	constexpr int ProjectionRows = 2;
	constexpr int CornerRows = 12;
	constexpr int BodyRows = 8;
	constexpr int FeatherRows = CornerRows * 2 + BodyRows;
	constexpr size_t MaxVertices = std::max(RECT_CORNER_SEGMENTS / 2 * 4 + 9 * ProjectionColumns * ProjectionRows,
					       (FeatherRows + 2) * (ProjectionColumns + 2)) *
				       4;
	const uint8_t Alpha = (uint8_t)(Cmd.m_Alpha * 255.0f + 0.5f);
	const bool Projected = Params.m_TopPinch > 0.0f || std::abs(Params.m_TiltX) > 0.0001f || std::abs(Params.m_TiltY) > 0.0001f;
	const auto Submit = [&](const CCommandBuffer::SVertex *pVertices, size_t Count) {
		Cmd.m_PrimCount = Count / 4;
		if(Cmd.m_PrimCount == 0)
			return;
		const size_t VerticesSize = Count * sizeof(CCommandBuffer::SVertex);
		Cmd.m_pVertices = (CCommandBuffer::SVertex *)AllocCommandBufferData(VerticesSize);
		mem_copy(Cmd.m_pVertices, pVertices, VerticesSize);
		AddCmd(Cmd, [&] {
			Cmd.m_pVertices = (CCommandBuffer::SVertex *)m_pCommandBuffer->AllocData(VerticesSize);
			if(Cmd.m_pVertices == nullptr)
				return false;
			mem_copy(Cmd.m_pVertices, pVertices, VerticesSize);
			return true;
		});
	};

	const float Rounding = std::clamp(Params.m_Rounding, 0.0f, std::min(Params.m_W, Params.m_H) * 0.5f);
	// 面板与模糊掩码共用曲线形状，按实际生成顶点的参数匹配。
	const int CornerCurve = (int)Params.m_CornerCurve;
	const SRoundedCornerShape CornerShape = ResolveRoundedCornerShape(Rounding, Params.m_W, Params.m_H, Params.m_CornerSmoothing, CornerCurve, Params.m_CornerSeam);
	const float CornerAmount = CornerShape.m_Amount;
	const float Inset = CornerShape.m_Radius;
	const bool CacheMask = !Projected && Params.m_TopShade == 0.0f && Params.m_Corners == CORNER_ALL && Rounding > 0.0f;
	const SMaskKey Key{{Params.m_X, Params.m_Y}, {Params.m_W, Params.m_H}, {Params.m_U0, Params.m_V0}, {Params.m_U1, Params.m_V1},
		Inset, CornerAmount, Params.m_EdgeFeather, Params.m_CornerSeam, Params.m_EdgeFeatherCentered, CornerCurve, Alpha};
	if(CacheMask)
	{
		for(const auto &Entry : m_aRenderTargetMasks)
		{
			if(Entry.m_pVertices && Entry.m_Key == Key)
			{
				Submit(Entry.m_pVertices->data(), Entry.m_NumVertices);
				return;
			}
		}
	}

	CCommandBuffer::SVertex aVertices[MaxVertices];
	size_t NumVertices = 0;
	const float InvW = 1.0f / Params.m_W;
	const float InvH = 1.0f / Params.m_H;
	auto AddVertices = [&](vec2 Point0, vec2 Point1, vec2 Point2, vec2 Point3, unsigned TransparentMask = 0u) {
		dbg_assert(NumVertices + 4 <= MaxVertices, "render target vertex capacity exceeded");
		const vec2 aPositions[] = {Point0, Point1, Point2, Point3};
		for(unsigned i = 0; i < 4; ++i)
		{
			const vec2 Position = aPositions[i];
			CCommandBuffer::SVertex Vertex{};
			Vertex.m_Pos = Projected ? Params.ProjectPoint(Position) : Position;
			const float LocalU = (Position.x - Params.m_X) * InvW;
			const float LocalV = (Position.y - Params.m_Y) * InvH;
			Vertex.m_Tex = vec2(mix(Params.m_U0, Params.m_U1, LocalU), mix(Params.m_V0, Params.m_V1, LocalV));
			const uint8_t Brightness = Params.m_TopShade > 0.0f ? static_cast<uint8_t>(Params.BrightnessAt(LocalV) * 255.0f + 0.5f) : 255;
			Vertex.m_Color = CCommandBuffer::SColor{Brightness, Brightness, Brightness, static_cast<uint8_t>((TransparentMask & (1u << i)) ? 0 : Alpha)};
			aVertices[NumVertices++] = Vertex;
		}
	};

	const auto AddQuad = [&](vec2 Point0, vec2 Point1, vec2 Point2, vec2 Point3) {
		// 圆角扇形已有密集采样，直边与中心额外细分以近似透视纹理插值。
		const bool Rectangle = Point0.y == Point1.y && Point1.x == Point2.x && Point2.y == Point3.y && Point3.x == Point0.x;
		if(!Projected || !Rectangle)
		{
			AddVertices(Point0, Point1, Point2, Point3);
			return;
		}
		for(int Y = 0; Y < ProjectionRows; ++Y)
			for(int X = 0; X < ProjectionColumns; ++X)
			{
				const float Left = mix(Point0.x, Point1.x, static_cast<float>(X) / ProjectionColumns);
				const float Right = mix(Point0.x, Point1.x, static_cast<float>(X + 1) / ProjectionColumns);
				const float Top = mix(Point0.y, Point3.y, static_cast<float>(Y) / ProjectionRows);
				const float Bottom = mix(Point0.y, Point3.y, static_cast<float>(Y + 1) / ProjectionRows);
				AddVertices(vec2(Left, Top), vec2(Right, Top), vec2(Right, Bottom), vec2(Left, Bottom));
			}
	};

	const float CapsuleMinHalf = std::min(Params.m_W, Params.m_H) * 0.5f;
	const bool SeamCapsule = Params.m_CornerSeam > 0.001f && Inset >= CapsuleMinHalf * 0.9f &&
				 std::max(Params.m_W, Params.m_H) * 0.5f > CapsuleMinHalf * 1.2f;
	const bool SeamContour = Params.m_Corners == CORNER_ALL && Inset > 0.0f && SeamCapsule;
	if(SeamContour)
	{
		// 丝滑/苹果胶囊的肩部与正圆端头不同，掩码必须沿同一轮廓展开；
		// 采样 SDF 边界并按外法线生成居中/内向羽化环带，避免端头肩部漏出模糊。
		// 投影与顶部渐变也走这条路径，轮廓顶点本身由 AddVertices 做投影/明暗插值。
		const float MinDim = std::min(Params.m_W, Params.m_H);
		const float Edge = Params.m_EdgeFeather > 0.0f ? (Params.m_EdgeFeatherCentered ? std::min({Params.m_EdgeFeather, Inset * 2.0f, MinDim}) : std::min(Params.m_EdgeFeather, Inset)) : 0.0f;
		const float Outset = Params.m_EdgeFeatherCentered ? Edge * 0.5f : 0.0f;
		const float InsetAmount = Edge - Outset;
		const vec2 HalfSize(Params.m_W * 0.5f, Params.m_H * 0.5f);
		const bool Horizontal = Params.m_W >= Params.m_H;
		std::array<vec2, CAPSULE_SEAM_MAX_CONTOUR_POINTS> Contour{};
		std::array<vec2, CAPSULE_SEAM_MAX_CONTOUR_POINTS> Outer{};
		std::array<vec2, CAPSULE_SEAM_MAX_CONTOUR_POINTS> Inner{};
		const int ContourCount = QmBuildCapsuleSeamContour(HalfSize, Inset, Params.m_CornerSeam, Horizontal, Contour);
		const vec2 WorldCenter(Params.m_X + HalfSize.x, Params.m_Y + HalfSize.y);
		const float Eps = std::max(0.001f, Inset * 0.001f);
		const auto SdfAt = [&](const vec2 &Point) { return QmCapsuleSeamSdf(Point, HalfSize, Inset, Params.m_CornerSeam); };
		for(int i = 0; i < ContourCount; ++i)
		{
			const vec2 Point = Contour[i];
			const float GX = (SdfAt(Point + vec2(Eps, 0.0f)) - SdfAt(Point - vec2(Eps, 0.0f))) / (2.0f * Eps);
			const float GY = (SdfAt(Point + vec2(0.0f, Eps)) - SdfAt(Point - vec2(0.0f, Eps))) / (2.0f * Eps);
			vec2 Normal(GX, GY);
			const float Len = std::sqrt(Normal.x * Normal.x + Normal.y * Normal.y);
			if(Len > 0.00001f)
				Normal = Normal / Len;
			else
				Normal = vec2(0.0f, 1.0f);
			const vec2 WorldPoint = WorldCenter + Point;
			Outer[i] = WorldPoint + Normal * Outset;
			Inner[i] = WorldPoint - Normal * InsetAmount;
		}
		for(int i = 0; i < ContourCount; ++i)
		{
			const int Next = (i + 1) % ContourCount;
			if(Edge > 0.0f)
				AddVertices(Outer[i], Outer[Next], Inner[Next], Inner[i], 3u);
			AddVertices(WorldCenter, Inner[i], Inner[Next], WorldCenter, 0u);
		}
	}
	else if(Params.m_EdgeFeather > 0.0f && Params.m_Corners == CORNER_ALL && Inset > 0.0f)
	{
		// 横向切片共用端点，边缘和内部纹理一起变形。外圈顶点插值覆盖率。
		// 居中羽化：外轮廓外扩 Edge/2、内轮廓内缩 Edge/2，使边界处覆盖率为 50%，
		// 与 SDF 抗锯齿口径一致；默认仍只向矩形内部羽化，供“从外向内淡出”的调用方使用。
		const float Edge = Params.m_EdgeFeatherCentered ? std::min(Params.m_EdgeFeather, Inset * 2.0f) : std::min(Params.m_EdgeFeather, Inset);
		const float Outset = Params.m_EdgeFeatherCentered ? Edge * 0.5f : 0.0f;
		const float OuterRadius = Inset + Outset;
		const float InnerRadius = std::max(0.0f, Inset - (Edge - Outset));
		struct SRow
		{
			vec2 m_Left, m_Right, m_OuterLeft, m_OuterRight;
		};
		const auto RowAt = [&](int Row) {
			float X = 1.0f, Y = 0.0f;
			const bool Top = Row <= CornerRows;
			const bool Bottom = Row >= CornerRows + BodyRows;
			if(Top || Bottom)
			{
				const int Index = Top ? CornerRows - Row : Row - CornerRows - BodyRows;
				RoundedCornerCurveDirection(CornerCurve, CornerAmount, Index, CornerRows, X, Y);
				Y *= Top ? -1.0f : 1.0f;
			}
			const float CenterY = Params.m_Y + mix(Inset, Params.m_H - Inset, std::clamp((Row - CornerRows) / static_cast<float>(BodyRows), 0.0f, 1.0f));
			const vec2 Left(Params.m_X + Inset, CenterY);
			const vec2 Right(Params.m_X + Params.m_W - Inset, CenterY);
			return SRow{Left + vec2(-X, Y) * InnerRadius, Right + vec2(X, Y) * InnerRadius,
				Left + vec2(-X, Y) * OuterRadius, Right + vec2(X, Y) * OuterRadius};
		};
		const auto Band = [&](vec2 L0, vec2 R0, vec2 L1, vec2 R1, unsigned Mask) {
			const int Columns = Projected ? ProjectionColumns : 1;
			for(int i = 0; i < Columns; ++i)
			{
				const float A = static_cast<float>(i) / Columns, B = static_cast<float>(i + 1) / Columns;
				AddVertices(mix(L0, R0, A), mix(L0, R0, B), mix(L1, R1, B), mix(L1, R1, A), Mask);
			}
		};
		SRow Previous = RowAt(0);
		Band(Previous.m_OuterLeft, Previous.m_OuterRight, Previous.m_Left, Previous.m_Right, 3u);
		for(int i = 1; i <= FeatherRows; ++i)
		{
			const SRow Next = RowAt(i);
			AddVertices(Previous.m_OuterLeft, Previous.m_Left, Next.m_Left, Next.m_OuterLeft, 9u);
			Band(Previous.m_Left, Previous.m_Right, Next.m_Left, Next.m_Right, 0u);
			AddVertices(Previous.m_Right, Previous.m_OuterRight, Next.m_OuterRight, Next.m_Right, 6u);
			Previous = Next;
		}
		Band(Previous.m_Left, Previous.m_Right, Previous.m_OuterLeft, Previous.m_OuterRight, 12u);
	}
	else if(Params.m_EdgeFeather > 0.0f && Inset > 0.0f && Params.m_Corners != CORNER_NONE)
	{
		// 部分圆角同样需要羽化：外轮廓与内缩轮廓之间铺一圈透明到不透明的边带，
		// 再填满内缩后的圆角矩形。居中羽化时外轮廓外扩、内轮廓内缩各半，直边与方角
		// 由四条边带直接围成，圆角由圆弧带补上。
		const float X = Params.m_X, Y = Params.m_Y, W = Params.m_W, H = Params.m_H;
		const float MinDim = std::min(W, H);
		const float Edge = Params.m_EdgeFeatherCentered ? std::min({Params.m_EdgeFeather, Inset * 2.0f, MinDim}) : std::min(Params.m_EdgeFeather, Inset);
		const float Outset = Params.m_EdgeFeatherCentered ? Edge * 0.5f : 0.0f;
		const float InsetAmount = Edge - Outset;
		const float OuterRadius = Inset + Outset;
		const float InnerRadius = std::max(0.0f, Inset - InsetAmount);
		const float OX = X - Outset, OY = Y - Outset, OW = W + Outset * 2.0f, OH = H + Outset * 2.0f;
		const float IX = X + InsetAmount, IY = Y + InsetAmount, IW = std::max(0.0f, W - InsetAmount * 2.0f), IH = std::max(0.0f, H - InsetAmount * 2.0f);
		const bool RoundTL = (Params.m_Corners & CORNER_TL) != 0;
		const bool RoundTR = (Params.m_Corners & CORNER_TR) != 0;
		const bool RoundBL = (Params.m_Corners & CORNER_BL) != 0;
		const bool RoundBR = (Params.m_Corners & CORNER_BR) != 0;

		vec2 aCorner[RECT_CORNER_SEGMENTS + 1];
		for(int i = 0; i <= RECT_CORNER_SEGMENTS; ++i)
		{
			float DirectionX, DirectionY;
			RoundedCornerCurveDirection(CornerCurve, CornerAmount, i, RECT_CORNER_SEGMENTS, DirectionX, DirectionY);
			aCorner[i] = vec2(DirectionX, DirectionY);
		}
		const auto AddFilled = [&](float FX, float FY, float FW, float FH, float Radius, unsigned Corners) {
			if(FW <= 0.0f || FH <= 0.0f)
				return;
			if(Corners == CORNER_NONE || Radius <= 0.0f)
			{
				AddQuad(vec2(FX, FY), vec2(FX + FW, FY), vec2(FX + FW, FY + FH), vec2(FX, FY + FH));
				return;
			}
			const float X0 = FX + Radius, X1 = FX + FW - Radius;
			const float Y0 = FY + Radius, Y1 = FY + FH - Radius;
			for(int i = 0; i < RECT_CORNER_SEGMENTS; i += 2)
			{
				const float Ca1 = aCorner[i].x, Ca2 = aCorner[i + 1].x, Ca3 = aCorner[i + 2].x;
				const float Sa1 = aCorner[i].y, Sa2 = aCorner[i + 1].y, Sa3 = aCorner[i + 2].y;
				if(Corners & CORNER_TL)
					AddQuad(vec2(X0, Y0),
						vec2(FX + (1.0f - Ca1) * Radius, FY + (1.0f - Sa1) * Radius),
						vec2(FX + (1.0f - Ca2) * Radius, FY + (1.0f - Sa2) * Radius),
						vec2(FX + (1.0f - Ca3) * Radius, FY + (1.0f - Sa3) * Radius));
				if(Corners & CORNER_TR)
					AddQuad(vec2(X1, Y0),
						vec2(X1 + Ca1 * Radius, FY + (1.0f - Sa1) * Radius),
						vec2(X1 + Ca2 * Radius, FY + (1.0f - Sa2) * Radius),
						vec2(X1 + Ca3 * Radius, FY + (1.0f - Sa3) * Radius));
				if(Corners & CORNER_BL)
					AddQuad(vec2(X0, Y1),
						vec2(FX + (1.0f - Ca1) * Radius, Y1 + Sa1 * Radius),
						vec2(FX + (1.0f - Ca2) * Radius, Y1 + Sa2 * Radius),
						vec2(FX + (1.0f - Ca3) * Radius, Y1 + Sa3 * Radius));
				if(Corners & CORNER_BR)
					AddQuad(vec2(X1, Y1),
						vec2(X1 + Ca1 * Radius, Y1 + Sa1 * Radius),
						vec2(X1 + Ca2 * Radius, Y1 + Sa2 * Radius),
						vec2(X1 + Ca3 * Radius, Y1 + Sa3 * Radius));
			}
			AddQuad(vec2(X0, Y0), vec2(X1, Y0), vec2(X1, Y1), vec2(X0, Y1));
			AddQuad(vec2(X0, FY), vec2(X1, FY), vec2(X1, Y0), vec2(X0, Y0));
			AddQuad(vec2(X0, Y1), vec2(X1, Y1), vec2(X1, FY + FH), vec2(X0, FY + FH));
			AddQuad(vec2(FX, Y0), vec2(X0, Y0), vec2(X0, Y1), vec2(FX, Y1));
			AddQuad(vec2(X1, Y0), vec2(FX + FW, Y0), vec2(FX + FW, Y1), vec2(X1, Y1));
			if(!(Corners & CORNER_TL))
				AddQuad(vec2(FX, FY), vec2(X0, FY), vec2(X0, Y0), vec2(FX, Y0));
			if(!(Corners & CORNER_TR))
				AddQuad(vec2(X1, FY), vec2(FX + FW, FY), vec2(FX + FW, Y0), vec2(X1, Y0));
			if(!(Corners & CORNER_BL))
				AddQuad(vec2(FX, Y1), vec2(X0, Y1), vec2(X0, FY + FH), vec2(FX, FY + FH));
			if(!(Corners & CORNER_BR))
				AddQuad(vec2(X1, Y1), vec2(FX + FW, Y1), vec2(FX + FW, FY + FH), vec2(X1, FY + FH));
		};

		const auto ArcPoint = [&](bool Top, bool Left, float Radius, int Sample) {
			float DirectionX, DirectionY;
			RoundedCornerCurveDirection(CornerCurve, CornerAmount, Sample, CornerRows, DirectionX, DirectionY);
			const vec2 Center(Left ? X + Inset : X + W - Inset, Top ? Y + Inset : Y + H - Inset);
			return Center + vec2((Left ? -1.0f : 1.0f) * DirectionX * Radius, (Top ? -1.0f : 1.0f) * DirectionY * Radius);
		};
		const auto AddCornerArc = [&](bool Top, bool Left) {
			for(int i = 0; i < CornerRows; ++i)
			{
				const vec2 O0 = ArcPoint(Top, Left, OuterRadius, i);
				const vec2 O1 = ArcPoint(Top, Left, OuterRadius, i + 1);
				const vec2 I0 = ArcPoint(Top, Left, InnerRadius, i);
				const vec2 I1 = ArcPoint(Top, Left, InnerRadius, i + 1);
				AddVertices(O0, O1, I1, I0, 3u);
			}
		};
		if(RoundTL)
			AddCornerArc(true, true);
		if(RoundTR)
			AddCornerArc(true, false);
		if(RoundBL)
			AddCornerArc(false, true);
		if(RoundBR)
			AddCornerArc(false, false);

		// 边带：圆角处端点取角心，方角处外/内轮廓端点各自落到矩形边界。
		const float OuterTopLeftX = RoundTL ? X + Inset : OX;
		const float OuterTopRightX = RoundTR ? X + W - Inset : OX + OW;
		const float InnerTopLeftX = RoundTL ? X + Inset : IX;
		const float InnerTopRightX = RoundTR ? X + W - Inset : IX + IW;
		const float OuterBottomLeftX = RoundBL ? X + Inset : OX;
		const float OuterBottomRightX = RoundBR ? X + W - Inset : OX + OW;
		const float InnerBottomLeftX = RoundBL ? X + Inset : IX;
		const float InnerBottomRightX = RoundBR ? X + W - Inset : IX + IW;
		const float OuterLeftTopY = RoundTL ? Y + Inset : OY;
		const float OuterLeftBottomY = RoundBL ? Y + H - Inset : OY + OH;
		const float InnerLeftTopY = RoundTL ? Y + Inset : IY;
		const float InnerLeftBottomY = RoundBL ? Y + H - Inset : IY + IH;
		const float OuterRightTopY = RoundTR ? Y + Inset : OY;
		const float OuterRightBottomY = RoundBR ? Y + H - Inset : OY + OH;
		const float InnerRightTopY = RoundTR ? Y + Inset : IY;
		const float InnerRightBottomY = RoundBR ? Y + H - Inset : IY + IH;

		AddVertices(vec2(OuterTopLeftX, OY), vec2(OuterTopRightX, OY), vec2(InnerTopRightX, IY), vec2(InnerTopLeftX, IY), 3u);
		AddVertices(vec2(OuterBottomLeftX, OY + OH), vec2(OuterBottomRightX, OY + OH),
			vec2(InnerBottomRightX, IY + IH), vec2(InnerBottomLeftX, IY + IH), 3u);
		AddVertices(vec2(OX, OuterLeftTopY), vec2(OX, OuterLeftBottomY),
			vec2(IX, InnerLeftBottomY), vec2(IX, InnerLeftTopY), 3u);
		AddVertices(vec2(OX + OW, OuterRightTopY), vec2(OX + OW, OuterRightBottomY),
			vec2(IX + IW, InnerRightBottomY), vec2(IX + IW, InnerRightTopY), 3u);

		AddFilled(IX, IY, IW, IH, InnerRadius, Params.m_Corners);
	}
	else if(Params.m_Corners == CORNER_NONE || Rounding <= 0.0f)
	{
		AddQuad(
			vec2(Params.m_X, Params.m_Y),
			vec2(Params.m_X + Params.m_W, Params.m_Y),
			vec2(Params.m_X + Params.m_W, Params.m_Y + Params.m_H),
			vec2(Params.m_X, Params.m_Y + Params.m_H));
	}
	else
	{
		// 角区采样点的归一化坐标（0..1），语义和原来的方向表一致：
		// 第 0 项落在竖直边上，最后一项落在水平边上。
		vec2 aCorner[RECT_CORNER_SEGMENTS + 1];
		for(int i = 0; i <= RECT_CORNER_SEGMENTS; i++)
		{
			float DirectionX, DirectionY;
			RoundedCornerCurveDirection(CornerCurve, CornerAmount, i, RECT_CORNER_SEGMENTS, DirectionX, DirectionY);
			aCorner[i] = vec2(DirectionX, DirectionY);
		}
		constexpr int NumSegments = RECT_CORNER_SEGMENTS;
		for(int i = 0; i < NumSegments; i += 2)
		{
			const float Ca1 = aCorner[i].x;
			const float Ca2 = aCorner[i + 1].x;
			const float Ca3 = aCorner[i + 2].x;
			const float Sa1 = aCorner[i].y;
			const float Sa2 = aCorner[i + 1].y;
			const float Sa3 = aCorner[i + 2].y;
			if(Params.m_Corners & CORNER_TL)
				AddQuad(
					vec2(Params.m_X + Inset, Params.m_Y + Inset),
					vec2(Params.m_X + (1.0f - Ca1) * Inset, Params.m_Y + (1.0f - Sa1) * Inset),
					vec2(Params.m_X + (1.0f - Ca2) * Inset, Params.m_Y + (1.0f - Sa2) * Inset),
					vec2(Params.m_X + (1.0f - Ca3) * Inset, Params.m_Y + (1.0f - Sa3) * Inset));
			if(Params.m_Corners & CORNER_TR)
				AddQuad(
					vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Inset),
					vec2(Params.m_X + Params.m_W - Inset + Ca1 * Inset, Params.m_Y + (1.0f - Sa1) * Inset),
					vec2(Params.m_X + Params.m_W - Inset + Ca2 * Inset, Params.m_Y + (1.0f - Sa2) * Inset),
					vec2(Params.m_X + Params.m_W - Inset + Ca3 * Inset, Params.m_Y + (1.0f - Sa3) * Inset));
			if(Params.m_Corners & CORNER_BL)
				AddQuad(
					vec2(Params.m_X + Inset, Params.m_Y + Params.m_H - Inset),
					vec2(Params.m_X + (1.0f - Ca1) * Inset, Params.m_Y + Params.m_H - Inset + Sa1 * Inset),
					vec2(Params.m_X + (1.0f - Ca2) * Inset, Params.m_Y + Params.m_H - Inset + Sa2 * Inset),
					vec2(Params.m_X + (1.0f - Ca3) * Inset, Params.m_Y + Params.m_H - Inset + Sa3 * Inset));
			if(Params.m_Corners & CORNER_BR)
				AddQuad(
					vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Params.m_H - Inset),
					vec2(Params.m_X + Params.m_W - Inset + Ca1 * Inset, Params.m_Y + Params.m_H - Inset + Sa1 * Inset),
					vec2(Params.m_X + Params.m_W - Inset + Ca2 * Inset, Params.m_Y + Params.m_H - Inset + Sa2 * Inset),
					vec2(Params.m_X + Params.m_W - Inset + Ca3 * Inset, Params.m_Y + Params.m_H - Inset + Sa3 * Inset));
		}

		// 掩码是硬边几何：内部用五块互不重叠的四边形铺满（中心 + 上下左右四条边带），
		// 每块都用上面同一个 Inset 算边，因此与四角扇形共用同一条边界，不会差出缝。
		// 不能用「两条覆盖整高/整宽、互相重叠 1 像素」的写法：那样交集处会把同一块
		// 模糊底合成两次。胶囊的短边正好是两倍圆角，交集就是横贯垂直中线的一条窄带，
		// 合成 alpha 不是 1 时（模糊纹理带透明度）会显出一条亮/暗横条。
		AddQuad(
			vec2(Params.m_X + Inset, Params.m_Y + Inset),
			vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Inset),
			vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Params.m_H - Inset),
			vec2(Params.m_X + Inset, Params.m_Y + Params.m_H - Inset));
		AddQuad(
			vec2(Params.m_X + Inset, Params.m_Y),
			vec2(Params.m_X + Params.m_W - Inset, Params.m_Y),
			vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Inset),
			vec2(Params.m_X + Inset, Params.m_Y + Inset));
		AddQuad(
			vec2(Params.m_X + Inset, Params.m_Y + Params.m_H - Inset),
			vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Params.m_H - Inset),
			vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Params.m_H),
			vec2(Params.m_X + Inset, Params.m_Y + Params.m_H));
		AddQuad(
			vec2(Params.m_X, Params.m_Y + Inset),
			vec2(Params.m_X + Inset, Params.m_Y + Inset),
			vec2(Params.m_X + Inset, Params.m_Y + Params.m_H - Inset),
			vec2(Params.m_X, Params.m_Y + Params.m_H - Inset));
		AddQuad(
			vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Inset),
			vec2(Params.m_X + Params.m_W, Params.m_Y + Inset),
			vec2(Params.m_X + Params.m_W, Params.m_Y + Params.m_H - Inset),
			vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Params.m_H - Inset));
		if(!(Params.m_Corners & CORNER_TL))
			AddQuad(vec2(Params.m_X, Params.m_Y), vec2(Params.m_X + Inset, Params.m_Y), vec2(Params.m_X + Inset, Params.m_Y + Inset), vec2(Params.m_X, Params.m_Y + Inset));
		if(!(Params.m_Corners & CORNER_TR))
			AddQuad(vec2(Params.m_X + Params.m_W - Inset, Params.m_Y), vec2(Params.m_X + Params.m_W, Params.m_Y), vec2(Params.m_X + Params.m_W, Params.m_Y + Inset), vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Inset));
		if(!(Params.m_Corners & CORNER_BL))
			AddQuad(vec2(Params.m_X, Params.m_Y + Params.m_H - Inset), vec2(Params.m_X + Inset, Params.m_Y + Params.m_H - Inset), vec2(Params.m_X + Inset, Params.m_Y + Params.m_H), vec2(Params.m_X, Params.m_Y + Params.m_H));
		if(!(Params.m_Corners & CORNER_BR))
			AddQuad(vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Params.m_H - Inset), vec2(Params.m_X + Params.m_W, Params.m_Y + Params.m_H - Inset), vec2(Params.m_X + Params.m_W, Params.m_Y + Params.m_H), vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Params.m_H));
	}

	if(CacheMask && NumVertices <= SMaskEntry::NUM_VERTICES)
	{
		auto &Entry = m_aRenderTargetMasks[m_NextRenderTargetMask];
		if(!Entry.m_pVertices)
			Entry.m_pVertices.reset(new(std::nothrow) SMaskEntry::TVertices);
		if(Entry.m_pVertices)
		{
			Entry.m_Key = Key;
			Entry.m_NumVertices = NumVertices;
			mem_copy(Entry.m_pVertices->data(), aVertices, NumVertices * sizeof(CCommandBuffer::SVertex));
			m_NextRenderTargetMask = (m_NextRenderTargetMask + 1) % m_aRenderTargetMasks.size();
		}
	}
	Submit(aVertices, NumVertices);
}

bool CGraphics_Threaded::CaptureBackbufferToRenderTarget(CRenderTargetHandle Target)
{
	if(!IsBackbufferCaptureSupported() || m_RenderTargetActive || !Target.IsValid())
		return false;
	const size_t TargetId = Target.Id();
	if(!m_RenderTargets.IsLive(TargetId))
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
	if(!m_RenderTargets.IsLive(Source.Id()) || !m_RenderTargets.IsLive(Destination.Id()) || Source.Id() == Destination.Id())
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
	if(!m_RenderTargets.IsLive(Source.Id()) || !m_RenderTargets.IsLive(Destination.Id()))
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
		if(!m_RenderTargets.IsLive(aTemporary[Index].Id()))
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
		if(!m_RenderTargets.IsLive(Target.Id()))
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
	if(!IsRenderTargetSupported() || m_RenderTargetActive || !Target.IsValid())
		return CRenderTargetReadbackHandle();
	const size_t TargetId = Target.Id();
	if(!m_RenderTargets.IsLive(TargetId))
		return CRenderTargetReadbackHandle();

	FlushVertices();

	// 读回与完成信号由后端在读回真正结算时点亮（PBO 双缓冲下这发生在后续的
	// 读回/Flush 命令里），不能再把 Signal 捆在同一缓冲提前点亮。
	if(!CommandBufferCanFitCommands(*m_pCommandBuffer, sizeof(CCommandBuffer::SCommand_RenderTarget_Readback), 0))
		KickCommandBuffer();

	const auto Allocation = m_RenderTargetReadbacks.Allocate();
	if(Allocation.m_Index < 0)
		return CRenderTargetReadbackHandle();
	const auto Handle = CreateRenderTargetReadbackHandle(Allocation.m_Index, Allocation.m_Generation);

	CCommandBuffer::SCommand_RenderTarget_Readback Cmd;
	Cmd.m_TargetId = (int)TargetId;
	Cmd.m_pImage = Allocation.m_pImage;
	Cmd.m_pCompletion = Allocation.m_pCompletion;
	if(!m_pCommandBuffer->AddCommandUnsafe(Cmd))
	{
		CGraphicsReadbackCompletion Failure(Allocation.m_pImage, Allocation.m_pCompletion);
		Failure.Abort();
		m_RenderTargetReadbacks.Cancel(Allocation.m_Index, Allocation.m_Generation);
		return CRenderTargetReadbackHandle();
	}

	KickCommandBuffer();
	return Handle;
}

bool CGraphics_Threaded::FlushPendingRenderTargetReadback()
{
	if(!IsRenderTargetSupported())
		return false;
	if(!CommandBufferCanFitCommands(*m_pCommandBuffer, sizeof(CCommandBuffer::SCommand_RenderTarget_ReadbackFlush), 0))
		KickCommandBuffer();
	CCommandBuffer::SCommand_RenderTarget_ReadbackFlush Cmd;
	if(!m_pCommandBuffer->AddCommandUnsafe(Cmd))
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
	if(m_OffscreenFrameTarget.IsValid() || m_RenderTargetActive)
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
	if(!BeginRenderTarget(m_OffscreenFrameTarget, ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f)))
	{
		DestroyRenderTarget(&m_OffscreenFrameTarget);
		return false;
	}

	// 本帧内所有按屏幕尺寸排版与取样的代码都必须看到逻辑尺寸：
	// 否则世界会画在窗口大小的角落里，文字也不会按目标像素重新光栅化。
	// 分块时逻辑尺寸是整幅（N 倍），物理目标只是其中一块。
	m_OffscreenFrameWidth = TileWidth;
	m_OffscreenFrameHeight = TileHeight;
	SetRenderScreenSize(LogicalWidth, LogicalHeight);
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
	if(m_VideoFrameActive || m_RenderTargetActive || m_OffscreenFrameTarget.IsValid())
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

	if(!BeginRenderTarget(m_VideoFrameTarget, ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f)))
		return false;
	m_VideoFrameActive = true;

	// 帧内所有按屏幕尺寸排版与取样的代码必须看到导出尺寸（与静帧离屏同因），
	// 否则世界会画在窗口大小的角落里，文字也不会按导出像素重新光栅化。
	SetRenderScreenSize(Width, Height);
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

	// 异步读回（PBO 双缓冲）：本帧只把 DMA 排进队列。有完成信号的后端（GL）维持
	// 两笔在途、阻塞结算「上上帧」——主线程最多领先渲染线程一帧，本帧的命令录制与
	// 渲染线程执行重叠；无信号后端（Vulkan/Metal）逐帧整体等待后结算「上一帧」
	//（与旧节奏一致）。在途帧由 FlushVideoFrameReadbacks（CVideo::Stop 调用）结算补交。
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
	if(!m_pCommandBuffer)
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
		AddCmd(Cmd);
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

bool CGraphics_Threaded::UpdateTextTexture(CTextureHandle TextureId, int x, int y, size_t Width, size_t Height, uint8_t *pData, bool IsMovedPointer)
{
	std::unique_ptr<uint8_t, decltype(&free)> pUpload(IsMovedPointer ? pData : nullptr, free);
	size_t MemSize = 0;
	if(pData == nullptr || !TextureUploadDataSize(Width, Height, 1, MemSize))
	{
		log_error("graphics/texture", "Ignoring text texture update with invalid data or size.");
		return false;
	}

	if(!IsTextureHandleAllocated(TextureId))
	{
		if(g_Config.m_Debug && TextureId.IsValid())
			log_trace("graphics/texture", "Ignoring update of stale text texture handle %d.", TextureId.Id());
		return false;
	}

	CCommandBuffer::SCommand_TextTexture_Update Cmd;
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
			log_error("graphics/texture", "Failed to allocate text texture update buffer.");
			return false;
		}
		mem_copy(pUpload.get(), pData, MemSize);
	}
	Cmd.m_pData = pUpload.get();
	try
	{
		AddCmd(Cmd);
	}
	catch(const std::exception &Error)
	{
		log_error("graphics/texture", "Failed to queue text texture update: %s", Error.what());
		return false;
	}
	QmReleaseOwnershipToCommand(pUpload);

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
		AddCmd(Cmd);
	}
	catch(const std::exception &Error)
	{
		log_error("graphics/texture", "Failed to queue texture update: %s", Error.what());
		return false;
	}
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

void CGraphics_Threaded::SubmitWorldCommands()
{
	if(!m_pFrameEndBuffer || m_pCommandBuffer == m_pFrameEndBuffer.get() || !g_Config.m_GfxAsyncRenderOld ||
		m_Drawing != EDrawing::NONE || m_NumVertices != 0 || m_In3DPass || m_VideoFrameActive || m_RenderTargetActive ||
		m_OffscreenFrameTarget.IsValid() || m_pCommandBuffer->m_RenderCallCount == 0 || !m_pBackend->IsIdle())
		return;
#if defined(CONF_VIDEORECORDER)
	if(IVideo::Current())
		return;
#endif

	m_pFrameEndBuffer->Reset();
	m_pBackend->RunBuffer(m_pCommandBuffer);
	m_pCommandBuffer = m_pFrameEndBuffer.get();
}

void CGraphics_Threaded::KickCommandBuffer(bool FrameEnd)
{
	// 中途刷满、截图及同步读取仍由 RunBuffer 等候上一批。只有最后一次交换可以接续提交。
	if(!FrameEnd || m_pCommandBuffer != m_pFrameEndBuffer.get() ||
		!m_pBackend->TryQueueFrameEnd(m_apCommandBuffers[m_CurrentCommandBuffer], m_pCommandBuffer))
		m_pBackend->RunBuffer(m_pCommandBuffer);

	// 提交后立即切走在途缓冲，诊断字符串分配失败不能让后续命令继续改写它。
	m_CurrentCommandBuffer ^= 1;
	m_pCommandBuffer = m_apCommandBuffers[m_CurrentCommandBuffer];
	m_pCommandBuffer->Reset();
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
	const size_t VertNum = g_Config.m_GfxQuadAsTriangle && !m_GLUseTrianglesAsQuad ? 6 : 4;
	if(!GraphicsCanRecolorQuad(QuadOffset, m_NumVertices, VertNum))
		return;
	for(size_t i = 0; i < VertNum; ++i)
	{
		m_aVertices[QuadOffset * VertNum + i].m_Color = Color;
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

void CGraphics_Threaded::QuadsDrawTL(const CQuadItem *pArray, int Num)
{
	QuadsDrawTLImpl(m_aVertices, pArray, Num);
}

void CGraphics_Threaded::QuadsTex3DDrawTL(const CQuadItem *pArray, int Num)
{
	QuadsDrawTLImpl(m_aVerticesTex3D, pArray, Num);
}

void CGraphics_Threaded::QuadsDrawFreeform(const CFreeformItem *pArray, int Num)
{
	dbg_assert(m_Drawing == EDrawing::QUADS || m_Drawing == EDrawing::TRIANGLES, "called Graphics()->QuadsDrawFreeform without begin");

	if(Num <= 0 || pArray == nullptr)
		return;
	const int VerticesPerItem = ((g_Config.m_GfxQuadAsTriangle && !m_GLUseTrianglesAsQuad) || m_Drawing == EDrawing::TRIANGLES) ? 6 : 4;
	const auto Write = [&](size_t Offset, int Batch) {
		const CFreeformItem *pItems = pArray + Offset;
		if((g_Config.m_GfxQuadAsTriangle && !m_GLUseTrianglesAsQuad) || m_Drawing == EDrawing::TRIANGLES)
		{
			for(int i = 0; i < Batch; ++i)
			{
				m_aVertices[m_NumVertices + 6 * i].m_Pos.x = pItems[i].m_X0;
				m_aVertices[m_NumVertices + 6 * i].m_Pos.y = pItems[i].m_Y0;
				m_aVertices[m_NumVertices + 6 * i].m_Tex = m_aTexture[0];
				m_aVertices[m_NumVertices + 6 * i].m_Color = m_aColor[0];

				m_aVertices[m_NumVertices + 6 * i + 1].m_Pos.x = pItems[i].m_X1;
				m_aVertices[m_NumVertices + 6 * i + 1].m_Pos.y = pItems[i].m_Y1;
				m_aVertices[m_NumVertices + 6 * i + 1].m_Tex = m_aTexture[1];
				m_aVertices[m_NumVertices + 6 * i + 1].m_Color = m_aColor[1];

				m_aVertices[m_NumVertices + 6 * i + 2].m_Pos.x = pItems[i].m_X3;
				m_aVertices[m_NumVertices + 6 * i + 2].m_Pos.y = pItems[i].m_Y3;
				m_aVertices[m_NumVertices + 6 * i + 2].m_Tex = m_aTexture[3];
				m_aVertices[m_NumVertices + 6 * i + 2].m_Color = m_aColor[3];

				m_aVertices[m_NumVertices + 6 * i + 3].m_Pos.x = pItems[i].m_X0;
				m_aVertices[m_NumVertices + 6 * i + 3].m_Pos.y = pItems[i].m_Y0;
				m_aVertices[m_NumVertices + 6 * i + 3].m_Tex = m_aTexture[0];
				m_aVertices[m_NumVertices + 6 * i + 3].m_Color = m_aColor[0];

				m_aVertices[m_NumVertices + 6 * i + 4].m_Pos.x = pItems[i].m_X3;
				m_aVertices[m_NumVertices + 6 * i + 4].m_Pos.y = pItems[i].m_Y3;
				m_aVertices[m_NumVertices + 6 * i + 4].m_Tex = m_aTexture[3];
				m_aVertices[m_NumVertices + 6 * i + 4].m_Color = m_aColor[3];

				m_aVertices[m_NumVertices + 6 * i + 5].m_Pos.x = pItems[i].m_X2;
				m_aVertices[m_NumVertices + 6 * i + 5].m_Pos.y = pItems[i].m_Y2;
				m_aVertices[m_NumVertices + 6 * i + 5].m_Tex = m_aTexture[2];
				m_aVertices[m_NumVertices + 6 * i + 5].m_Color = m_aColor[2];
			}

			AddVertices(3 * 2 * Batch);
		}
		else
		{
			for(int i = 0; i < Batch; ++i)
			{
				m_aVertices[m_NumVertices + 4 * i].m_Pos.x = pItems[i].m_X0;
				m_aVertices[m_NumVertices + 4 * i].m_Pos.y = pItems[i].m_Y0;
				m_aVertices[m_NumVertices + 4 * i].m_Tex = m_aTexture[0];
				m_aVertices[m_NumVertices + 4 * i].m_Color = m_aColor[0];

				m_aVertices[m_NumVertices + 4 * i + 1].m_Pos.x = pItems[i].m_X1;
				m_aVertices[m_NumVertices + 4 * i + 1].m_Pos.y = pItems[i].m_Y1;
				m_aVertices[m_NumVertices + 4 * i + 1].m_Tex = m_aTexture[1];
				m_aVertices[m_NumVertices + 4 * i + 1].m_Color = m_aColor[1];

				m_aVertices[m_NumVertices + 4 * i + 2].m_Pos.x = pItems[i].m_X3;
				m_aVertices[m_NumVertices + 4 * i + 2].m_Pos.y = pItems[i].m_Y3;
				m_aVertices[m_NumVertices + 4 * i + 2].m_Tex = m_aTexture[3];
				m_aVertices[m_NumVertices + 4 * i + 2].m_Color = m_aColor[3];

				m_aVertices[m_NumVertices + 4 * i + 3].m_Pos.x = pItems[i].m_X2;
				m_aVertices[m_NumVertices + 4 * i + 3].m_Pos.y = pItems[i].m_Y2;
				m_aVertices[m_NumVertices + 4 * i + 3].m_Tex = m_aTexture[2];
				m_aVertices[m_NumVertices + 4 * i + 3].m_Color = m_aColor[2];
			}

			AddVertices(4 * Batch);
		}
	};
	WriteGraphicsVertexBatches(static_cast<size_t>(Num), VerticesPerItem, m_NumVertices, Write, [&] { FlushVertices(); });
}

void CGraphics_Threaded::QuadsDrawVertices(std::span<const TQuadVertices> Quads)
{
	dbg_assert(m_Drawing == EDrawing::QUADS, "called Graphics()->QuadsDrawVertices without QuadsBegin");
	const bool Triangles = g_Config.m_GfxQuadAsTriangle && !m_GLUseTrianglesAsQuad;
	const int VerticesPerQuad = Triangles ? 6 : 4;
	const auto Write = [&](size_t Offset, int Batch) {
		auto *pDst = m_aVertices + m_NumVertices;
		const auto *pSrc = Quads.data() + Offset;
		if(Triangles)
		{
			for(int i = 0; i < Batch; ++i, pDst += 6)
			{
				const auto &Quad = pSrc[i];
				pDst[0] = Quad[0];
				pDst[1] = Quad[1];
				pDst[2] = Quad[2];
				pDst[3] = Quad[0];
				pDst[4] = Quad[2];
				pDst[5] = Quad[3];
			}
		}
		else
		{
			static_assert(sizeof(TQuadVertices) == 4 * sizeof(GL_SVertex));
			mem_copy(pDst, pSrc, Batch * sizeof(TQuadVertices));
		}
		AddVertices(Batch * VerticesPerQuad);
	};
	WriteGraphicsVertexBatches(Quads.size(), VerticesPerQuad, m_NumVertices, Write, [&] { FlushVertices(); });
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

void CGraphics_Threaded::RenderTileLayer(int BufferContainerIndex, const ColorRGBA &Color, char **pOffsets, unsigned int *pIndicedVertexDrawNum, size_t NumIndicesOffset)
{
	if(NumIndicesOffset == 0)
		return;

	// add the VertexArrays and draw
	CCommandBuffer::SCommand_RenderTileLayer Cmd;
	Cmd.m_State = m_State;
	Cmd.m_IndicesDrawNum = NumIndicesOffset;
	Cmd.m_BufferContainerIndex = BufferContainerIndex;
	Cmd.m_Color = Color;

	void *pData = m_pCommandBuffer->AllocData((sizeof(char *) + sizeof(unsigned int)) * NumIndicesOffset);
	if(pData == nullptr)
	{
		// kick command buffer and try again
		KickCommandBuffer();

		pData = m_pCommandBuffer->AllocData((sizeof(char *) + sizeof(unsigned int)) * NumIndicesOffset);
		if(pData == nullptr)
		{
			log_error("graphics", "Failed to allocate data for tile layer vertices. NumIndicesOffset=%" PRIzu, NumIndicesOffset);
			return;
		}
	}
	Cmd.m_pIndicesOffsets = (char **)pData;
	Cmd.m_pDrawCount = (unsigned int *)(((char *)pData) + (sizeof(char *) * NumIndicesOffset));

	AddCmd(Cmd, [&] {
		pData = m_pCommandBuffer->AllocData((sizeof(char *) + sizeof(unsigned int)) * NumIndicesOffset);
		if(pData == nullptr)
			return false;
		Cmd.m_pIndicesOffsets = (char **)pData;
		Cmd.m_pDrawCount = (unsigned int *)(((char *)pData) + (sizeof(char *) * NumIndicesOffset));
		return true;
	});

	mem_copy(Cmd.m_pIndicesOffsets, pOffsets, sizeof(char *) * NumIndicesOffset);
	mem_copy(Cmd.m_pDrawCount, pIndicedVertexDrawNum, sizeof(unsigned int) * NumIndicesOffset);

	m_pCommandBuffer->AddRenderCalls(NumIndicesOffset);
	// todo max indices group check!!
}

void CGraphics_Threaded::RenderBorderTiles(int BufferContainerIndex, const ColorRGBA &Color, char *pIndexBufferOffset, const vec2 &Offset, const vec2 &Scale, uint32_t DrawNum)
{
	if(DrawNum == 0)
		return;
	// Draw a border tile a lot of times
	CCommandBuffer::SCommand_RenderBorderTile Cmd;
	Cmd.m_State = m_State;
	Cmd.m_DrawNum = DrawNum;
	Cmd.m_BufferContainerIndex = BufferContainerIndex;
	Cmd.m_Color = Color;

	Cmd.m_pIndicesOffset = pIndexBufferOffset;

	Cmd.m_Offset = Offset;
	Cmd.m_Scale = Scale;

	AddCmd(Cmd);

	m_pCommandBuffer->AddRenderCalls(1);
}

void CGraphics_Threaded::RenderQuadLayer(int BufferContainerIndex, SQuadRenderInfo *pQuadInfo, size_t QuadNum, int QuadOffset, bool Grouped)
{
	if(QuadNum == 0)
		return;

	// add the VertexArrays and draw
	CCommandBuffer::SCommand_RenderQuadLayer Cmd(Grouped);
	Cmd.m_State = m_State;
	Cmd.m_QuadNum = QuadNum;
	Cmd.m_QuadOffset = QuadOffset;
	Cmd.m_BufferContainerIndex = BufferContainerIndex;
	Cmd.m_DitherBand = g_Config.m_QmDitherBanding != 0 ? 1 : 0;
	if(!Grouped)
	{
		Cmd.m_pQuadInfo = (SQuadRenderInfo *)AllocCommandBufferData(Cmd.m_QuadNum * sizeof(SQuadRenderInfo));
		AddCmd(Cmd, [&] {
			Cmd.m_pQuadInfo = (SQuadRenderInfo *)m_pCommandBuffer->AllocData(QuadNum * sizeof(SQuadRenderInfo));
			return Cmd.m_pQuadInfo != nullptr;
		});

		mem_copy(Cmd.m_pQuadInfo, pQuadInfo, sizeof(SQuadRenderInfo) * QuadNum);
		m_pCommandBuffer->AddRenderCalls(((QuadNum - 1) / gs_GraphicsMaxQuadsRenderCount) + 1);
	}
	else
	{
		Cmd.m_pQuadInfo = (SQuadRenderInfo *)AllocCommandBufferData(sizeof(SQuadRenderInfo));
		AddCmd(Cmd, [&] {
			Cmd.m_pQuadInfo = (SQuadRenderInfo *)m_pCommandBuffer->AllocData(sizeof(SQuadRenderInfo));
			return Cmd.m_pQuadInfo != nullptr;
		});

		*Cmd.m_pQuadInfo = *pQuadInfo;
		m_pCommandBuffer->AddRenderCalls(1);
	}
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

	AddCmd(Cmd);

	m_pCommandBuffer->AddRenderCalls(1);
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
	if(Backdrop.IsValid() && m_RenderTargets.IsLive(Backdrop.Id()))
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

	Cmd.m_pVertices = (CCommandBuffer::SVertex *)AllocCommandBufferData(sizeof(aVertices));
	AddCmd(Cmd, [&] {
		Cmd.m_pVertices = (CCommandBuffer::SVertex *)m_pCommandBuffer->AllocData(sizeof(aVertices));
		return Cmd.m_pVertices != nullptr;
	});
	mem_copy(Cmd.m_pVertices, aVertices, sizeof(aVertices));
	m_pCommandBuffer->AddRenderCalls(1);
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
	Cmd.m_Params = Params;

	const float Padding = std::max(0.0f, Params.m_Params.z);
	CCommandBuffer::SVertex aVertices[4]{};
	aVertices[0].m_Pos = vec2(Rect.x - Padding, Rect.y - Padding);
	aVertices[1].m_Pos = vec2(Rect.x + Rect.z + Padding, Rect.y - Padding);
	aVertices[2].m_Pos = vec2(Rect.x + Rect.z + Padding, Rect.y + Rect.w + Padding);
	aVertices[3].m_Pos = vec2(Rect.x - Padding, Rect.y + Rect.w + Padding);
	aVertices[0].m_Tex = vec2(0.0f, 0.0f);
	aVertices[1].m_Tex = vec2(1.0f, 0.0f);
	aVertices[2].m_Tex = vec2(1.0f, 1.0f);
	aVertices[3].m_Tex = vec2(0.0f, 1.0f);
	for(auto &Vertex : aVertices)
		Vertex.m_Color = CCommandBuffer::SColor(255, 255, 255, 255);

	Cmd.m_pVertices = (CCommandBuffer::SVertex *)AllocCommandBufferData(sizeof(aVertices));
	AddCmd(Cmd, [&] {
		Cmd.m_pVertices = (CCommandBuffer::SVertex *)m_pCommandBuffer->AllocData(sizeof(aVertices));
		return Cmd.m_pVertices != nullptr;
	});
	mem_copy(Cmd.m_pVertices, aVertices, sizeof(aVertices));
	m_pCommandBuffer->AddRenderCalls(1);
#if defined(CONF_PLATFORM_MACOS)
	if(m_MacosGraphicsDiagnosticsEnabled)
		m_RoundedRectSdfCommandCount++;
#endif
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

	CCommandBuffer::SCommand_RenderProceduralRing Cmd;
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
	Cmd.m_RingParams = vec4(Params.m_RingInnerRadius, Params.m_RingOuterRadius, Params.m_RingStartAngle, Params.m_RingEndAngle);

	const float CenterX = Params.m_Rect.x + Params.m_Rect.z * 0.5f;
	const float CenterY = Params.m_Rect.y + Params.m_Rect.w * 0.5f;
	const float CosRotation = std::cos(Params.m_Rotation);
	const float SinRotation = std::sin(Params.m_Rotation);
	auto Rotate = [&](float X, float Y) {
		const float OffsetX = X - CenterX;
		const float OffsetY = Y - CenterY;
		return vec2(OffsetX * CosRotation - OffsetY * SinRotation + CenterX, OffsetX * SinRotation + OffsetY * CosRotation + CenterY);
	};

	CCommandBuffer::SVertex aVertices[4]{};
	aVertices[0].m_Pos = Rotate(Params.m_Rect.x, Params.m_Rect.y);
	aVertices[1].m_Pos = Rotate(Params.m_Rect.x + Params.m_Rect.z, Params.m_Rect.y);
	aVertices[2].m_Pos = Rotate(Params.m_Rect.x + Params.m_Rect.z, Params.m_Rect.y + Params.m_Rect.w);
	aVertices[3].m_Pos = Rotate(Params.m_Rect.x, Params.m_Rect.y + Params.m_Rect.w);
	const vec4 UvRect = vec4(0.0f, 0.0f, 1.0f, 1.0f);
	aVertices[0].m_Tex = vec2(UvRect.x, UvRect.y);
	aVertices[1].m_Tex = vec2(UvRect.z, UvRect.y);
	aVertices[2].m_Tex = vec2(UvRect.z, UvRect.w);
	aVertices[3].m_Tex = vec2(UvRect.x, UvRect.w);
	const CCommandBuffer::SColor Color = NormalizeColor(Params.m_Color);
	for(auto &Vertex : aVertices)
		Vertex.m_Color = Color;

	Cmd.m_pVertices = (CCommandBuffer::SVertex *)AllocCommandBufferData(sizeof(aVertices));
	AddCmd(Cmd, [&] {
		Cmd.m_pVertices = (CCommandBuffer::SVertex *)m_pCommandBuffer->AllocData(sizeof(aVertices));
		return Cmd.m_pVertices != nullptr;
	});
	mem_copy(Cmd.m_pVertices, aVertices, sizeof(aVertices));
	m_pCommandBuffer->AddRenderCalls(1);
#if defined(CONF_PLATFORM_MACOS)
	if(m_MacosGraphicsDiagnosticsEnabled)
		m_RingCommandCount++;
#endif
}

void CGraphics_Threaded::RenderProceduralEntityBatch(const IGraphics::SProceduralEntityBatchParams &Params, const GL_SVertex *pVertices, int NumQuads)
{
	if(pVertices == nullptr || NumQuads <= 0)
		return;

	if(m_NumVertices > 0)
		FlushVertices();

	CCommandBuffer::SCommand_RenderProceduralEntityBatch Cmd;
	Cmd.m_State = m_State;
	Cmd.m_State.m_BlendMode = EBlendMode::ALPHA;
	Cmd.m_State.m_WrapMode = EWrapMode::CLAMP;
	Cmd.m_State.m_Texture = -1;
	Cmd.m_Params = Params;
	constexpr int VerticesPerQuad = 4;
	constexpr int MaxQuads = CCommandBuffer::MAX_VERTICES / VerticesPerQuad;
	constexpr size_t BytesPerQuad = VerticesPerQuad * sizeof(GL_SVertex);
	static_assert(MaxQuads * BytesPerQuad <= CMD_BUFFER_DATA_BUFFER_SIZE);
	if(static_cast<size_t>(NumQuads) > std::numeric_limits<size_t>::max() / BytesPerQuad)
		return;

	for(int FirstQuad = 0; FirstQuad < NumQuads;)
	{
		const int BatchQuads = std::min(MaxQuads, NumQuads - FirstQuad);
		const size_t VertexDataSize = BatchQuads * BytesPerQuad;
		Cmd.m_PrimCount = static_cast<unsigned>(BatchQuads);
		Cmd.m_pVertices = static_cast<CCommandBuffer::SVertex *>(AllocCommandBufferData(VertexDataSize));
		AddCmd(Cmd, [&] {
			Cmd.m_pVertices = static_cast<CCommandBuffer::SVertex *>(m_pCommandBuffer->AllocData(VertexDataSize));
			return Cmd.m_pVertices != nullptr;
		});
		mem_copy(Cmd.m_pVertices, pVertices + static_cast<size_t>(FirstQuad) * VerticesPerQuad, VertexDataSize);
		m_pCommandBuffer->AddRenderCalls(1);
		FirstQuad += BatchQuads;
	}
}

int CGraphics_Threaded::CreateMesh3D(const GL_SVertex3D *pVertices, int NumVertices)
{
	static_assert(sizeof(GL_SVertex3D) == 40, "GL_SVertex3D must stay tightly packed (40 bytes)");
	if(!m_pCommandBuffer || !HasRender3D() || pVertices == nullptr || NumVertices <= 0)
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
			Cmd.m_pVertices = static_cast<GL_SVertex3D *>(AllocCommandBufferData(DataSize));
			mem_copy(Cmd.m_pVertices, pVertices, DataSize);
			AddCmd(Cmd, [&] {
				Cmd.m_pVertices = static_cast<GL_SVertex3D *>(m_pCommandBuffer->AllocData(DataSize));
				if(Cmd.m_pVertices == nullptr)
					return false;
				mem_copy(Cmd.m_pVertices, pVertices, DataSize);
				return true;
			});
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
	if(MeshId < 0 || !m_pCommandBuffer)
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
	if(!m_pCommandBuffer || !HasRender3D() || m_In3DPass)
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

	auto *pViewData = static_cast<CCommandBuffer::S3DViewUniformData *>(AllocCommandBufferData(sizeof(CCommandBuffer::S3DViewUniformData)));
	FillViewUniform(*pViewData);
	CCommandBuffer::SCommand_Begin3D Cmd;
	Cmd.m_State = m_State;
	Cmd.m_pView = pViewData;
	AddCmd(Cmd, [&] {
		Cmd.m_pView = static_cast<CCommandBuffer::S3DViewUniformData *>(m_pCommandBuffer->AllocData(sizeof(CCommandBuffer::S3DViewUniformData)));
		if(Cmd.m_pView == nullptr)
			return false;
		FillViewUniform(*Cmd.m_pView);
		return true;
	});

	m_In3DPass = true;
	return true;
}

void CGraphics_Threaded::DrawMesh3D(int MeshId, const IGraphics::S3DMeshDrawOptions &Options)
{
	if(!m_pCommandBuffer || !m_In3DPass || !m_Meshes3D.IsLive(MeshId))
		return;

	CCommandBuffer::SCommand_DrawMesh3D Cmd;
	Cmd.m_MeshId = MeshId;
	Cmd.m_Options = Options;
	AddCmd(Cmd);
	m_pCommandBuffer->AddRenderCalls(1);
}

void CGraphics_Threaded::End3D()
{
	if(!m_In3DPass || !m_pCommandBuffer)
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
				SBufferContainerInfo Info;
				Info.m_Stride = sizeof(CCommandBuffer::SVertex);
				Info.m_VertBufferBindingIndex = Container.m_QuadBufferObjectIndex;

				Info.m_vAttributes.emplace_back();
				SBufferContainerInfo::SAttribute *pAttr = &Info.m_vAttributes.back();
				pAttr->m_DataTypeCount = 2;
				pAttr->m_FuncType = 0;
				pAttr->m_Normalized = false;
				pAttr->m_pOffset = nullptr;
				pAttr->m_Type = GRAPHICS_TYPE_FLOAT;
				Info.m_vAttributes.emplace_back();
				pAttr = &Info.m_vAttributes.back();
				pAttr->m_DataTypeCount = 2;
				pAttr->m_FuncType = 0;
				pAttr->m_Normalized = false;
				pAttr->m_pOffset = (void *)(sizeof(float) * 2);
				pAttr->m_Type = GRAPHICS_TYPE_FLOAT;
				Info.m_vAttributes.emplace_back();
				pAttr = &Info.m_vAttributes.back();
				pAttr->m_DataTypeCount = 4;
				pAttr->m_FuncType = 0;
				pAttr->m_Normalized = true;
				pAttr->m_pOffset = (void *)(sizeof(float) * 2 + sizeof(float) * 2);
				pAttr->m_Type = GRAPHICS_TYPE_UNSIGNED_BYTE;

				Container.m_QuadBufferContainerIndex = CreateBufferContainer(&Info);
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

		AddCmd(Cmd);
		m_pCommandBuffer->AddRenderCalls(1);
	}
	else
	{
		FlushVertices(false);
		const auto Submit = [&](int VertexCount) {
			m_NumVertices = VertexCount;
			m_Drawing = EDrawing::QUADS;
			if(ChangeWrapMode)
				WrapClamp();
			FlushVertices(false);
			m_Drawing = EDrawing::NONE;
		};
		StreamGraphicsQuads(Container.m_vQuads, QuadOffset, QuadDrawNum, g_Config.m_GfxQuadAsTriangle, m_aVertices, [](auto *, int) {}, Submit);
	}
	WrapNormal();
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

		AddCmd(Cmd);
		m_pCommandBuffer->AddRenderCalls(1);
	}
	else
	{
		FlushVertices(false);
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
		const auto Submit = [&](int VertexCount) {
			m_NumVertices = VertexCount;
			m_Drawing = EDrawing::QUADS;
			WrapClamp();
			FlushVertices(false);
			m_Drawing = EDrawing::NONE;
		};
		StreamGraphicsQuads(Container.m_vQuads, QuadOffset, QuadDrawNum, g_Config.m_GfxQuadAsTriangle, m_aVertices, Transform, Submit);
	}
	WrapNormal();
}

void CGraphics_Threaded::RenderQuadContainerAsSprite(int ContainerIndex, int QuadOffset, float X, float Y, float ScaleX, float ScaleY)
{
	RenderQuadContainerEx(ContainerIndex, QuadOffset, 1, X, Y, ScaleX, ScaleY);
}

void CGraphics_Threaded::RenderQuadContainerAsSpriteMultiple(int ContainerIndex, int QuadOffset, int DrawCount, SRenderSpriteInfo *pRenderInfo)
{
	if(!IsQuadContainerIndexValid(ContainerIndex))
		return;

	SQuadContainer &Container = m_vQuadContainers[ContainerIndex];

	int QuadCount = 1;
	if(DrawCount <= 0 || pRenderInfo == nullptr ||
		static_cast<size_t>(DrawCount) > std::numeric_limits<size_t>::max() / sizeof(SRenderSpriteInfo) ||
		!GraphicsResolveQuadRange(Container.m_vQuads.size(), QuadOffset, QuadCount))
		return;

	if(IsQuadContainerBufferingEnabled())
	{
		if(Container.m_QuadBufferContainerIndex == -1)
			return;

		const unsigned int RequiredIndices = GraphicsQuadIndicesToNotify(static_cast<size_t>(QuadOffset) + 1, CCommandBuffer::MAX_VERTICES / 4);
		if(RequiredIndices != 0)
			IndicesNumRequiredNotify(RequiredIndices);

		WrapClamp();
		SQuadContainer::SQuad &Quad = Container.m_vQuads[0];
		CCommandBuffer::SCommand_RenderQuadContainerAsSpriteMultiple Cmd;

		Cmd.m_State = m_State;
		if(m_pHudCapture)
		{
			if(m_pHudCapture->m_Measure && m_aColor[0].a)
			{
				const auto &aVertices = Container.m_vQuads[QuadOffset].m_aVertices;
				const vec2 Center = (aVertices[0].m_Pos + aVertices[2].m_Pos) * 0.5f;
				for(int i = 0; i < DrawCount; ++i)
				{
					const auto &Sprite = pRenderInfo[i];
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

		Cmd.m_pRenderInfo = (IGraphics::SRenderSpriteInfo *)m_pCommandBuffer->AllocData(sizeof(IGraphics::SRenderSpriteInfo) * DrawCount);
		if(Cmd.m_pRenderInfo == nullptr)
		{
			// kick command buffer and try again
			KickCommandBuffer();

			Cmd.m_pRenderInfo = (IGraphics::SRenderSpriteInfo *)m_pCommandBuffer->AllocData(sizeof(IGraphics::SRenderSpriteInfo) * DrawCount);
			if(Cmd.m_pRenderInfo == nullptr)
			{
				log_error("graphics", "Failed to allocate data for quad container render info. DrawCount=%d", DrawCount);
				return;
			}
		}

		AddCmd(Cmd, [&] {
			Cmd.m_pRenderInfo = (IGraphics::SRenderSpriteInfo *)m_pCommandBuffer->AllocData(sizeof(IGraphics::SRenderSpriteInfo) * DrawCount);
			return Cmd.m_pRenderInfo != nullptr;
		});

		mem_copy(Cmd.m_pRenderInfo, pRenderInfo, sizeof(IGraphics::SRenderSpriteInfo) * DrawCount);

		m_pCommandBuffer->AddRenderCalls(((DrawCount - 1) / gs_GraphicsMaxParticlesRenderCount) + 1);

		WrapNormal();
	}
	else
	{
		for(int i = 0; i < DrawCount; ++i)
		{
			QuadsSetRotation(pRenderInfo[i].m_Rotation);
			RenderQuadContainerAsSprite(ContainerIndex, QuadOffset, pRenderInfo[i].m_Pos.x, pRenderInfo[i].m_Pos.y, pRenderInfo[i].m_Scale, pRenderInfo[i].m_Scale);
		}
	}
}

void *CGraphics_Threaded::AllocCommandBufferData(size_t AllocSize)
{
	void *pData = m_pCommandBuffer->AllocData(AllocSize);
	if(pData == nullptr)
	{
		// kick command buffer and try again
		KickCommandBuffer();

		pData = m_pCommandBuffer->AllocData(AllocSize);
		dbg_assert(pData, "graphics: failed to allocate data (size %" PRIzu ") for command buffer", AllocSize);
	}
	return pData;
}

int CGraphics_Threaded::CreateBufferObject(size_t UploadDataSize, void *pUploadData, int CreateFlags, bool IsMovedPointer)
{
	CGraphicsUploadData<void> OwnedUpload(IsMovedPointer ? pUploadData : nullptr);
	dbg_assert((CreateFlags & EBufferObjectCreateFlags::BUFFER_OBJECT_CREATE_FLAGS_ONE_TIME_USE_BIT) == 0 || (UploadDataSize <= CCommandBuffer::MAX_VERTICES * std::max(sizeof(CCommandBuffer::SVertexTex3DStream), sizeof(CCommandBuffer::SVertexTex3D))),
		"If BUFFER_OBJECT_CREATE_FLAGS_ONE_TIME_USE_BIT is used, then the buffer size must not exceed max(sizeof(CCommandBuffer::SVertexTex3DStream), sizeof(CCommandBuffer::SVertexTex3D)) * CCommandBuffer::MAX_VERTICES");

	return m_BufferObjects.Create([&](auto &Creation) {
		const int Index = Creation.Index();
		CCommandBuffer::SCommand_CreateBufferObject Cmd;
		Cmd.m_BufferIndex = Index;
		Cmd.m_DataSize = UploadDataSize;
		Cmd.m_DeletePointer = IsMovedPointer;
		Cmd.m_Flags = CreateFlags;

		if(IsMovedPointer)
		{
			Cmd.m_pUploadData = pUploadData;
			AddCmd(Cmd);
			Creation.Accepted();
			QmReleaseOwnershipToCommand(OwnedUpload);
		}
		else
		{
			if(UploadDataSize <= CMD_BUFFER_DATA_BUFFER_SIZE)
			{
				Cmd.m_pUploadData = AllocCommandBufferData(UploadDataSize);

				AddCmd(Cmd, [&] {
					Cmd.m_pUploadData = m_pCommandBuffer->AllocData(UploadDataSize);
					return Cmd.m_pUploadData != nullptr;
				});
				Creation.Accepted();
				mem_copy(Cmd.m_pUploadData, pUploadData, UploadDataSize);
			}
			else
			{
				Cmd.m_pUploadData = nullptr;
				AddCmd(Cmd);
				Creation.Accepted();

				// update the buffer instead
				size_t UploadDataOffset = 0;
				while(UploadDataSize > 0)
				{
					size_t UpdateSize = (UploadDataSize > CMD_BUFFER_DATA_BUFFER_SIZE ? CMD_BUFFER_DATA_BUFFER_SIZE : UploadDataSize);

					UpdateBufferObjectInternal(Index, UpdateSize, (((char *)pUploadData) + UploadDataOffset), (void *)UploadDataOffset);

					UploadDataOffset += UpdateSize;
					UploadDataSize -= UpdateSize;
				}
			}
		}
	});
}

void CGraphics_Threaded::RecreateBufferObject(int BufferIndex, size_t UploadDataSize, void *pUploadData, int CreateFlags, bool IsMovedPointer)
{
	CGraphicsUploadData<void> OwnedUpload(IsMovedPointer ? pUploadData : nullptr);
	if(!m_BufferObjects.IsLive(BufferIndex))
	{
		log_error("graphics/buffer", "Ignoring stale buffer object index %d during recreate.", BufferIndex);
		return;
	}
	CCommandBuffer::SCommand_RecreateBufferObject Cmd;
	Cmd.m_BufferIndex = BufferIndex;
	Cmd.m_DataSize = UploadDataSize;
	Cmd.m_DeletePointer = IsMovedPointer;
	Cmd.m_Flags = CreateFlags;

	dbg_assert((CreateFlags & EBufferObjectCreateFlags::BUFFER_OBJECT_CREATE_FLAGS_ONE_TIME_USE_BIT) == 0 || (UploadDataSize <= CCommandBuffer::MAX_VERTICES * std::max(sizeof(CCommandBuffer::SVertexTex3DStream), sizeof(CCommandBuffer::SVertexTex3D))),
		"If BUFFER_OBJECT_CREATE_FLAGS_ONE_TIME_USE_BIT is used, then the buffer size must not exceed max(sizeof(CCommandBuffer::SVertexTex3DStream), sizeof(CCommandBuffer::SVertexTex3D)) * CCommandBuffer::MAX_VERTICES");

	if(IsMovedPointer)
	{
		Cmd.m_pUploadData = pUploadData;
		AddCmd(Cmd);
		QmReleaseOwnershipToCommand(OwnedUpload);
	}
	else
	{
		if(UploadDataSize <= CMD_BUFFER_DATA_BUFFER_SIZE)
		{
			Cmd.m_pUploadData = AllocCommandBufferData(UploadDataSize);

			AddCmd(Cmd, [&] {
				Cmd.m_pUploadData = m_pCommandBuffer->AllocData(UploadDataSize);
				return Cmd.m_pUploadData != nullptr;
			});

			mem_copy(Cmd.m_pUploadData, pUploadData, UploadDataSize);
		}
		else
		{
			Cmd.m_pUploadData = nullptr;
			AddCmd(Cmd);

			// update the buffer instead
			size_t UploadDataOffset = 0;
			while(UploadDataSize > 0)
			{
				size_t UpdateSize = (UploadDataSize > CMD_BUFFER_DATA_BUFFER_SIZE ? CMD_BUFFER_DATA_BUFFER_SIZE : UploadDataSize);

				UpdateBufferObjectInternal(BufferIndex, UpdateSize, (((char *)pUploadData) + UploadDataOffset), (void *)UploadDataOffset);

				UploadDataOffset += UpdateSize;
				UploadDataSize -= UpdateSize;
			}
		}
	}
}

void CGraphics_Threaded::UpdateBufferObjectInternal(int BufferIndex, size_t UploadDataSize, void *pUploadData, void *pOffset, bool IsMovedPointer)
{
	CGraphicsUploadData<void> OwnedUpload(IsMovedPointer ? pUploadData : nullptr);
	if(!m_BufferObjects.IsLive(BufferIndex))
	{
		log_error("graphics/buffer", "Ignoring stale buffer object index %d during update.", BufferIndex);
		return;
	}
	CCommandBuffer::SCommand_UpdateBufferObject Cmd;
	Cmd.m_BufferIndex = BufferIndex;
	Cmd.m_DataSize = UploadDataSize;
	Cmd.m_pOffset = pOffset;
	Cmd.m_DeletePointer = IsMovedPointer;

	if(IsMovedPointer)
	{
		Cmd.m_pUploadData = pUploadData;
		AddCmd(Cmd);
		QmReleaseOwnershipToCommand(OwnedUpload);
	}
	else
	{
		Cmd.m_pUploadData = AllocCommandBufferData(UploadDataSize);

		AddCmd(Cmd, [&] {
			Cmd.m_pUploadData = m_pCommandBuffer->AllocData(UploadDataSize);
			return Cmd.m_pUploadData != nullptr;
		});

		mem_copy(Cmd.m_pUploadData, pUploadData, UploadDataSize);
	}
}

void CGraphics_Threaded::CopyBufferObjectInternal(int WriteBufferIndex, int ReadBufferIndex, size_t WriteOffset, size_t ReadOffset, size_t CopyDataSize)
{
	if(!m_BufferObjects.IsLive(WriteBufferIndex) || !m_BufferObjects.IsLive(ReadBufferIndex))
	{
		log_error("graphics/buffer", "Ignoring stale buffer object during copy.");
		return;
	}
	CCommandBuffer::SCommand_CopyBufferObject Cmd;
	Cmd.m_WriteBufferIndex = WriteBufferIndex;
	Cmd.m_ReadBufferIndex = ReadBufferIndex;
	Cmd.m_WriteOffset = WriteOffset;
	Cmd.m_ReadOffset = ReadOffset;
	Cmd.m_CopySize = CopyDataSize;
	AddCmd(Cmd);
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
	return m_BufferContainers.Create(pContainerInfo->m_VertBufferBindingIndex, [&](int Index) {
		CCommandBuffer::SCommand_CreateBufferContainer Cmd;
		Cmd.m_BufferContainerIndex = Index;
		Cmd.m_AttrCount = pContainerInfo->m_vAttributes.size();
		Cmd.m_Stride = pContainerInfo->m_Stride;
		Cmd.m_VertBufferBindingIndex = pContainerInfo->m_VertBufferBindingIndex;
		Cmd.m_pAttributes = (SBufferContainerInfo::SAttribute *)AllocCommandBufferData(Cmd.m_AttrCount * sizeof(SBufferContainerInfo::SAttribute));

		AddCmd(Cmd, [&] {
			Cmd.m_pAttributes = (SBufferContainerInfo::SAttribute *)m_pCommandBuffer->AllocData(Cmd.m_AttrCount * sizeof(SBufferContainerInfo::SAttribute));
			return Cmd.m_pAttributes != nullptr;
		});

		mem_copy(Cmd.m_pAttributes, pContainerInfo->m_vAttributes.data(), Cmd.m_AttrCount * sizeof(SBufferContainerInfo::SAttribute));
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
	Cmd.m_pAttributes = (SBufferContainerInfo::SAttribute *)AllocCommandBufferData(Cmd.m_AttrCount * sizeof(SBufferContainerInfo::SAttribute));

	AddCmd(Cmd, [&] {
		Cmd.m_pAttributes = (SBufferContainerInfo::SAttribute *)m_pCommandBuffer->AllocData(Cmd.m_AttrCount * sizeof(SBufferContainerInfo::SAttribute));
		return Cmd.m_pAttributes != nullptr;
	});

	mem_copy(Cmd.m_pAttributes, pContainerInfo->m_vAttributes.data(), Cmd.m_AttrCount * sizeof(SBufferContainerInfo::SAttribute));

	m_BufferContainers.Bind(ContainerIndex, pContainerInfo->m_VertBufferBindingIndex);
}

void CGraphics_Threaded::IndicesNumRequiredNotify(unsigned int RequiredIndicesCount)
{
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
		m_GLTextBufferingEnabled = (m_GLQuadContainerBufferingEnabled && m_pBackend->HasTextBuffering());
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

	try
	{
		for(auto &pCommandBuffer : m_apCommandBuffers)
			pCommandBuffer = new CCommandBuffer(CMD_BUFFER_CMD_BUFFER_SIZE, CMD_BUFFER_DATA_BUFFER_SIZE);
	}
	catch(const std::bad_alloc &)
	{
		log_error("graphics", "Failed to allocate frame command buffers.");
		Shutdown();
		return -1;
	}
	if(m_pBackend->SupportsSplitFrame())
	{
		try
		{
			m_pFrameEndBuffer = std::make_unique<CCommandBuffer>(CMD_BUFFER_CMD_BUFFER_SIZE, CMD_BUFFER_DATA_BUFFER_SIZE);
		}
		catch(const std::bad_alloc &)
		{
			// 分段只影响提交效率，内存不足时保留原有两块缓冲。
			log_warn("graphics", "Could not allocate optional frame command buffer.");
		}
	}
	m_CurrentCommandBuffer = 0;
	m_pCommandBuffer = m_apCommandBuffers[m_CurrentCommandBuffer];

	if(!CreateNullTexture())
	{
		log_error("graphics", "Failed to queue placeholder textures.");
		// 已排队的占位纹理上传尚未提交，直接释放它们。
		m_pCommandBuffer->Reset();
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
	if(m_pCommandBuffer != nullptr)
	{
		if(m_In3DPass)
			End3D();
		FlushPendingBufferObjectDeletes();
		FlushPendingMesh3DDeletes();
	}

	// 游戏与文本模块在关闭时会追加资源销毁命令。先提交并等候，保证命令在 backend
	// 仍然存活时执行，不能直接丢弃当前 command buffer。
	if(m_pCommandBuffer != nullptr && m_pCommandBuffer->m_CommandCount > 0)
	{
		KickCommandBuffer();
		m_pBackend->WaitForIdle();
	}

	// shutdown the backend
	m_pBackend->Shutdown();
	// 后端已结束所有借用；命令里的未接管信号必须先于请求存储完成清理。
	m_pFrameEndBuffer.reset();
	for(auto *pCommandBuffer : m_apCommandBuffers)
		if(pCommandBuffer != nullptr)
			pCommandBuffer->CompleteReadbacks();

	m_RenderTargetReadbacks.Clear();
	m_VideoFrameReadbacks.Reset();
	m_RenderTargets.Clear();
	if(m_RenderTargetActive)
		m_State = m_RenderTargetSavedState;
	m_RenderTargetActive = false;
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
	m_pCommandBuffer = nullptr;
	m_NullTexture.Invalidate();
	m_BlankTexture.Invalidate();
	m_TextureSlots.Reset(0);
	m_State.m_Texture = -1;
	m_BufferObjects.Clear();
	m_Meshes3D.Clear();
	m_In3DPass = false;
	m_BufferContainers.Clear();

	// delete the command buffers
	for(auto &pCommandBuffer : m_apCommandBuffers)
	{
		delete pCommandBuffer;
		pCommandBuffer = nullptr;
	}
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
	m_pCommandBuffer->DiscardUnusedBackdrop(true);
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
		Cmd.m_ClientFrame = ClientFrame;
		Cmd.m_pProbe = qm_smoothness::g_pPresent;
		AddCmd(Cmd);
	}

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
	if(!m_pCommandBuffer)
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
	if(!m_pCommandBuffer)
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
