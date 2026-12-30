/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef ENGINE_GRAPHICS_H
#define ENGINE_GRAPHICS_H

#include "image.h"
#include "kernel.h"
#include "warning.h"

#include <base/color.h>
#include <base/system.h>
#include <base/vmath.h>

#include <engine/gfx/material_projection.h>
#include <engine/gfx/text_texture_upload.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

// 命令区只复制这两个字段；接收方在像素释放后归还自有上下文。
struct SGraphicsUploadRelease
{
	void *m_pContext = nullptr;
	void (*m_pfnRelease)(void *) noexcept = nullptr;
};

#define GRAPHICS_TYPE_UNSIGNED_BYTE 0x1401
#define GRAPHICS_TYPE_UNSIGNED_SHORT 0x1403
#define GRAPHICS_TYPE_INT 0x1404
#define GRAPHICS_TYPE_UNSIGNED_INT 0x1405
#define GRAPHICS_TYPE_FLOAT 0x1406

namespace graphics_viewport
{
	inline int OpenGLViewportY(int DrawableHeight, int Y, int Height)
	{
		const int EffectiveDrawableHeight = DrawableHeight > 0 ? DrawableHeight : Height;
		return EffectiveDrawableHeight - Y - Height;
	}

	inline vec2 MapTouchPosition(vec2 Position, vec2 DrawableSize, vec2 ScreenSize, float ViewportX = 0.0f)
	{
		if(DrawableSize.x <= 0.0f || DrawableSize.y <= 0.0f || ScreenSize.x <= 0.0f || ScreenSize.y <= 0.0f)
			return Position;
		const vec2 Scaled = (Position * DrawableSize - vec2(ViewportX, 0.0f)) / ScreenSize;
		return vec2(std::clamp(Scaled.x, 0.0f, 1.0f), std::clamp(Scaled.y, 0.0f, 1.0f));
	}

	inline vec2 MapTouchDelta(vec2 Delta, vec2 DrawableSize, vec2 ScreenSize)
	{
		if(DrawableSize.x <= 0.0f || DrawableSize.y <= 0.0f || ScreenSize.x <= 0.0f || ScreenSize.y <= 0.0f)
			return Delta;
		const vec2 Scaled = Delta * DrawableSize / ScreenSize;
		return vec2(std::clamp(Scaled.x, -1.0f, 1.0f), std::clamp(Scaled.y, -1.0f, 1.0f));
	}
}

struct SBufferContainerInfo
{
	int m_Stride;
	int m_VertBufferBindingIndex;

	// the attributes of the container
	struct SAttribute
	{
		int m_DataTypeCount;
		unsigned int m_Type;
		bool m_Normalized;
		void *m_pOffset;

		//0: float, 1:integer
		unsigned int m_FuncType;
	};
	std::vector<SAttribute> m_vAttributes;
};

struct SQuadRenderInfo
{
	ColorRGBA m_Color;
	vec2 m_Offsets;
	float m_Rotation;
	// 三个后端均直接上传两个四分量向量，未使用的末分量也有确定值。
	float m_Padding = 0.f;
};

class CGraphicTile
{
public:
	vec2 m_TopLeft;
	vec2 m_TopRight;
	vec2 m_BottomRight;
	vec2 m_BottomLeft;
};

class CGraphicTileTextureCoords
{
public:
	ubvec4 m_TexCoordTopLeft;
	ubvec4 m_TexCoordTopRight;
	ubvec4 m_TexCoordBottomRight;
	ubvec4 m_TexCoordBottomLeft;
};

/*
	Structure: CVideoMode
*/
class CVideoMode
{
public:
	int m_CanvasWidth, m_CanvasHeight;
	int m_WindowWidth, m_WindowHeight;
	int m_RefreshRate;
};

typedef vec2 GL_SPoint;
typedef vec2 GL_STexCoord;

struct GL_STexCoord3D
{
	GL_STexCoord3D &operator=(const GL_STexCoord &TexCoord)
	{
		u = TexCoord.u;
		v = TexCoord.v;
		return *this;
	}

	GL_STexCoord3D &operator=(const vec3 &TexCoord)
	{
		u = TexCoord.u;
		v = TexCoord.v;
		w = TexCoord.w;
		return *this;
	}

	float u, v, w;
};

typedef ColorRGBA GL_SColorf;
//use normalized color values
typedef vector4_base<unsigned char> GL_SColor;

struct STextCharQuadVertex
{
	STextCharQuadVertex()
	{
		m_Color.r = m_Color.g = m_Color.b = m_Color.a = 255;
	}
	float m_X, m_Y;
	// 图集可以扩容，坐标保留原始像素值。
	float m_U, m_V;
	GL_SColor m_Color;
};

struct STextCharQuad
{
	STextCharQuadVertex m_aVertices[4];
};

// 动态文字渐变的一批字形共用细分数。首向量是列数、行数、每字占用的字数和字形数。
// 每字先放 X/U 与 Y/V 两轴的浮点位模式，再按行放每个网格点的 RGBA8，末尾对齐至四字。
struct STextGridView
{
	static constexpr unsigned MAX_DIVISIONS = 8;
	static constexpr unsigned MAX_VECTORS = 384;
	static constexpr unsigned GlyphWords(unsigned Columns, unsigned Rows)
	{
		return (2 * (Columns + Rows + 2) + (Columns + 1) * (Rows + 1) + 3) & ~3u;
	}

	std::span<const uint32_t> m_Words;
	unsigned Columns() const { return m_Words[0]; }
	unsigned Rows() const { return m_Words[1]; }
	unsigned Count() const { return m_Words[3]; }
	unsigned IndexCount() const { return Columns() * Rows() * 6; }
	bool Valid(unsigned Capacity) const
	{
		return m_Words.size() >= 4 && m_Words.size() <= 4 * std::min(Capacity, MAX_VECTORS) &&
		       Columns() > 0 && Columns() <= MAX_DIVISIONS && Rows() > 0 && Rows() <= MAX_DIVISIONS &&
		       m_Words[2] == GlyphWords(Columns(), Rows()) && Count() > 0 && Count() <= MAX_VECTORS &&
		       m_Words.size() == 4 + m_Words[2] * Count();
	}
};

struct GL_SVertex
{
	GL_SPoint m_Pos;
	GL_STexCoord m_Tex;
	GL_SColor m_Color;
};

// 无贴图图元保持原始坐标精度和 RGBA8 四角颜色，不传输未采样的 UV。
struct GL_SSolidVertex
{
	GL_SPoint m_Pos;
	GL_SColor m_Color;
};
static_assert(sizeof(GL_SSolidVertex) == 12);

struct GL_SVertexTex3D
{
	GL_SPoint m_Pos;
	GL_SColorf m_Color;
	GL_STexCoord3D m_Tex;
};

struct GL_SVertexTex3DStream
{
	GL_SPoint m_Pos;
	GL_SColor m_Color;
	GL_STexCoord3D m_Tex;
};

struct GL_SVertex3D
{
	vec3 m_Pos;
	vec3 m_Normal;
	vec2 m_Tex;
	GL_SColor m_Color;
	float m_KeyIndex = -1.0f;
};

static constexpr size_t gs_GraphicsMaxQuadsRenderCount = 256;
static constexpr size_t gs_GraphicsMaxParticlesRenderCount = 512;

enum EGraphicsDriverAgeType
{
	GRAPHICS_DRIVER_AGE_TYPE_LEGACY = 0,
	GRAPHICS_DRIVER_AGE_TYPE_DEFAULT,
	GRAPHICS_DRIVER_AGE_TYPE_MODERN,

	GRAPHICS_DRIVER_AGE_TYPE_COUNT,
};

enum EBackendType
{
	BACKEND_TYPE_OPENGL = 0,
	BACKEND_TYPE_OPENGL_ES,
	BACKEND_TYPE_VULKAN,
	BACKEND_TYPE_METAL,

	// special value to tell the backend to identify the current backend
	BACKEND_TYPE_AUTO,

	BACKEND_TYPE_COUNT,
};

struct SOpenGLVersion
{
	int m_Major;
	int m_Minor;
	int m_Patch;
};

constexpr SOpenGLVersion AutoOpenGLProbeVersion(EBackendType BackendType)
{
	// 这里只定义渲染后端和平台能够尝试的 API 上限，设置项显示仍以 context 探测结果为准。
	if(BackendType == EBackendType::BACKEND_TYPE_OPENGL_ES)
		return {3, 0, 0};
#if defined(CONF_PLATFORM_MACOS)
	return {4, 1, 0};
#else
	return {4, 6, 0};
#endif
}

constexpr bool IsOpenGLVersionAtLeast(SOpenGLVersion Available, SOpenGLVersion Required)
{
	if(Available.m_Major != Required.m_Major)
		return Available.m_Major > Required.m_Major;
	if(Available.m_Minor != Required.m_Minor)
		return Available.m_Minor > Required.m_Minor;
	return Available.m_Patch >= Required.m_Patch;
}

constexpr bool NextAutoOpenGLProbeVersion(SOpenGLVersion &Version)
{
	if(Version.m_Major == 4 && Version.m_Minor > 0)
	{
		--Version.m_Minor;
		return true;
	}
	if(Version.m_Major == 4)
	{
		Version = {3, 3, 0};
		return true;
	}
	if(Version.m_Major == 3 && Version.m_Minor > 0)
	{
		--Version.m_Minor;
		return true;
	}
	return false;
}

constexpr bool ShouldSyncActualOpenGLVersion(EBackendType BackendType, SOpenGLVersion Requested, SOpenGLVersion Actual)
{
	const bool RequestedModernOpenGL = BackendType == EBackendType::BACKEND_TYPE_OPENGL && ((Requested.m_Major == 3 && Requested.m_Minor == 3) || Requested.m_Major >= 4);
	const bool RequestedModernOpenGLES = BackendType == EBackendType::BACKEND_TYPE_OPENGL_ES && Requested.m_Major >= 3;
	return (RequestedModernOpenGL || RequestedModernOpenGLES) && Actual.m_Major > 0;
}

struct STWGraphicGpu
{
	enum ETWGraphicsGpuType
	{
		GRAPHICS_GPU_TYPE_DISCRETE = 0,
		GRAPHICS_GPU_TYPE_INTEGRATED,
		GRAPHICS_GPU_TYPE_VIRTUAL,
		GRAPHICS_GPU_TYPE_CPU,

		// should stay at last position in this enum
		GRAPHICS_GPU_TYPE_INVALID,
	};

	struct STWGraphicGpuItem
	{
		char m_aName[256] = {};
		ETWGraphicsGpuType m_GpuType = GRAPHICS_GPU_TYPE_INVALID;
	};
	std::vector<STWGraphicGpuItem> m_vGpus;
	STWGraphicGpuItem m_AutoGpu{};
	bool m_CanSelect = true;
};

typedef STWGraphicGpu TTwGraphicsGpuList;

typedef std::function<void()> WINDOW_RESIZE_FUNC;
typedef std::function<void()> WINDOW_PROPS_CHANGED_FUNC;
// 图形资源被整体丢弃时触发（例如 Vulkan 设备丢失后重建了设备）。
// 回调里必须丢弃并重新加载所有 GPU 资源，例如皮肤、字体、图标图集、四边形容器。
typedef std::function<void()> GRAPHICS_RESOURCES_RESET_FUNC;

typedef std::function<bool(uint32_t &Width, uint32_t &Height, CImageInfo::EImageFormat &Format, std::vector<uint8_t> &vDstData)> TGLBackendReadPresentedImageData;

struct CDataSprite;

class CScreenRect
{
public:
	CScreenRect(float Left, float Top, float Width, float Height) :
		m_TopLeft(Left, Top), m_BottomRight(Left + Width, Top + Height) {}

	CScreenRect(const vec2 &TopLeft, const vec2 &BottomRight) :
		m_TopLeft(TopLeft), m_BottomRight(BottomRight) {}

	CScreenRect Move(const vec2 &Position) const
	{
		CScreenRect Rect(*this);
		Rect.m_TopLeft += Position;
		Rect.m_BottomRight += Position;
		return Rect;
	}

	constexpr vec2 Size() const
	{
		return m_BottomRight - m_TopLeft;
	}

	constexpr float Width() const
	{
		return m_BottomRight.x - m_TopLeft.x;
	}

	constexpr float Height() const
	{
		return m_BottomRight.y - m_TopLeft.y;
	}

	constexpr bool Inside(const vec2 &Position) const
	{
		return !(!in_range(Position.x, m_TopLeft.x, m_BottomRight.x) || !in_range(Position.y, m_TopLeft.y, m_BottomRight.y));
	}

	void Expand(float Width, float Height)
	{
		m_TopLeft.x -= Width;
		m_BottomRight.x += Width;
		m_TopLeft.y -= Height;
		m_BottomRight.y += Height;
	}

	void Expand(float Size)
	{
		Expand(Size, Size);
	}

	vec2 m_TopLeft;
	vec2 m_BottomRight;
};

// HUD 绘制期间借用。用屏幕比例合并不同投影下的可见范围，不读回像素或保留绘制命令。
struct SGraphicsHudCapture
{
	// 文字和图形顶点格式不同，均直接累计范围，不复制整批顶点。
	struct SBounds
	{
		vec2 m_Min;
		vec2 m_Max;
		bool m_Valid = false;

		void Add(vec2 Point)
		{
			if(!m_Valid)
			{
				m_Min = m_Max = Point;
				m_Valid = true;
				return;
			}
			m_Min.x = std::min(m_Min.x, Point.x);
			m_Min.y = std::min(m_Min.y, Point.y);
			m_Max.x = std::max(m_Max.x, Point.x);
			m_Max.y = std::max(m_Max.y, Point.y);
		}
	};

	bool m_Measure = false;
	float m_Scale = 1.0f;
	vec2 m_Offset = vec2(0.0f, 0.0f);
	vec2 m_Min = vec2(1.0f, 1.0f);
	vec2 m_Max = vec2(0.0f, 0.0f);

	bool Visible() const { return m_Min.x < m_Max.x && m_Min.y < m_Max.y; }
	bool Transformed() const { return m_Scale != 1.0f || m_Offset != vec2(0.0f, 0.0f); }

	CScreenRect Projection(const CScreenRect &Screen) const
	{
		const vec2 Size = Screen.Size() / m_Scale;
		const vec2 Origin = Screen.m_TopLeft - m_Offset * Size;
		return {Origin, Origin + Size};
	}

	void Include(const CScreenRect &Screen, vec2 First, vec2 Last, vec2 ClipMin = vec2(0, 0), vec2 ClipMax = vec2(1, 1))
	{
		if(!m_Measure || Screen.Width() == 0.0f || Screen.Height() == 0.0f)
			return;
		const vec2 A = (First - Screen.m_TopLeft) / Screen.Size();
		const vec2 B = (Last - Screen.m_TopLeft) / Screen.Size();
		const vec2 Min(std::max(ClipMin.x, std::min(A.x, B.x)), std::max(ClipMin.y, std::min(A.y, B.y)));
		const vec2 Max(std::min(ClipMax.x, std::max(A.x, B.x)), std::min(ClipMax.y, std::max(A.y, B.y)));
		if(!(Min.x < Max.x && Min.y < Max.y))
			return;
		m_Min.x = std::min(m_Min.x, Min.x);
		m_Min.y = std::min(m_Min.y, Min.y);
		m_Max.x = std::max(m_Max.x, Max.x);
		m_Max.y = std::max(m_Max.y, Max.y);
	}
};

class IGraphics : public IInterface
{
	MACRO_INTERFACE("graphics")
protected:
	SGraphicsHudCapture *m_pHudCapture = nullptr;
	int m_ScreenWidth;
	int m_ScreenHeight;
	// 离屏帧只覆盖绘制尺寸，窗口逻辑坐标和 drawable 尺寸保持独立。
	ivec2 m_RenderScreenSize = ivec2(0, 0);
	int m_ViewportX = 0;
	int m_DrawableWidth;
	int m_DrawableHeight;
	int m_ScreenRefreshRate;
	float m_ScreenHiDPIScale;
	float m_GameScreenAspectOverride = 0.0f;
	void SetRenderScreenSize(int Width, int Height) { m_RenderScreenSize = ivec2(Width, Height); }

public:
	bool MeasuringHud() const { return m_pHudCapture && m_pHudCapture->m_Measure; }
	SGraphicsHudCapture *HudCapture() const { return m_pHudCapture; }
	void SetHudCapture(SGraphicsHudCapture *pCapture) { m_pHudCapture = pCapture; }
	// 字形顶点归文字渲染器所有，图形后端在此统一应用裁剪。
	virtual void IncludeHudBounds(vec2 Min, vec2 Max)
	{
		if(m_pHudCapture)
			m_pHudCapture->Include(GetScreen(), Min, Max);
	}

	int ScreenRefreshRate() const { return m_ScreenRefreshRate; }

	struct SDeviceMemoryBudget
	{
		uint64_t m_BudgetBytes = 0;
		uint64_t m_UsageBytes = 0;
	};

	static constexpr int MEDIA_ISLAND_SDF_MAX_ITEMS = 12;
	static constexpr int GAUSSIAN_BLUR_MAX_RADIUS = 10;
	// 背景模糊源为屏幕宽高的四分之一，默认继续缩小两级使最小层保持在屏幕的 1/16。
	static constexpr int DUAL_KAWASE_PYRAMID_MIN_LEVELS = 1;
	static constexpr int DUAL_KAWASE_PYRAMID_DEFAULT_LEVELS = 2;
	static constexpr int DUAL_KAWASE_PYRAMID_MAX_LEVELS = 4;
	enum class EBlurMode
	{
		GAUSSIAN = 0,
		KAWASE = 1,
		DUAL = 2,
		NOISE = 3,
	};
	static constexpr int BLUR_MODE_COUNT = 4;
	static constexpr bool UsesDualKawasePyramid(EBlurMode Mode)
	{
		return Mode == EBlurMode::DUAL || Mode == EBlurMode::NOISE;
	}

	struct SGaussianBlurParams
	{
		// The one-dimensional kernel size is m_Radius * 2 + 1 (3 through 21).
		int m_Radius = 4;
		float m_Sigma = 2.0f;
		EBlurMode m_Mode = EBlurMode::GAUSSIAN;
		// Dual Kawase/Noise 金字塔层数；高斯与 Kawase 模式忽略。
		int m_Levels = DUAL_KAWASE_PYRAMID_DEFAULT_LEVELS;
	};

	static constexpr int DualKawasePyramidDimension(int SourceDimension, int Level)
	{
		if(SourceDimension <= 0 || Level < 0)
			return 0;
		for(int CurrentLevel = 0; CurrentLevel <= Level && SourceDimension > 1; ++CurrentLevel)
			SourceDimension = SourceDimension / 2 + SourceDimension % 2;
		return SourceDimension;
	}

	// 捕获与模糊通道按单采样 RT 实现的后端（如 Vulkan），在 MSAA 开启时必须整体报告不支持并回退；
	// MSAA 计数由线程层实时维护，因此该判断可跟随运行时设置变化。
	static constexpr bool SingleSampleFeatureAllowedUnderMsaa(bool BackendSupported, bool ExternalPassRequiresSingleSample, uint32_t MultiSamplingCount)
	{
		return BackendSupported && (!ExternalPassRequiresSingleSample || MultiSamplingCount == 0);
	}

	static bool CalculateGaussianBlurKernel(const SGaussianBlurParams &Params, std::array<float, GAUSSIAN_BLUR_MAX_RADIUS + 1> &aWeights);

	// 命令缓冲与各后端共享 vec4 布局；卫星数组后依次存放底图映射及附卡参数。
	struct SMediaIslandSdfParams
	{
		static constexpr int DATA_RECT = 0;
		static constexpr int DATA_MAIN_RECT = 1;
		static constexpr int DATA_CAPSULE_RECT = 2;
		static constexpr int DATA_BACKGROUND = 3;
		static constexpr int DATA_MAIN_PARAMS = 4; // radius, disabled radius, ring radius, ring thickness
		static constexpr int DATA_METADATA = 5; // item count, corners, has capsule, screen pixel size
		static constexpr int DATA_CAPSULE_PARAMS = 6; // 副岛半径、融合半径、主岛涟漪幅度与相位
		static constexpr int DATA_RESERVED = 7; // outer shadow size, opacity, unused, unused
		static constexpr int DATA_ITEM_BASE = 8;
		static constexpr int DATA_ITEM_STRIDE = 3;
		static constexpr int DATA_BACKDROP_UV = DATA_ITEM_BASE + MEDIA_ISLAND_SDF_MAX_ITEMS * DATA_ITEM_STRIDE;
		static constexpr int DATA_CARD_RECT = DATA_BACKDROP_UV + 1;
		static constexpr int DATA_CARD_PARAMS = DATA_CARD_RECT + 1; // 附卡半径、融合半径、流光描边不透明度、未用
		static constexpr int DATA_GLOW = DATA_CARD_PARAMS + 1; // 相位、透明度、描边宽度、光晕范围
		static constexpr int DATA_GLOW_COLORS = DATA_GLOW + 1;
		static constexpr int DATA_COUNT = DATA_GLOW_COLORS + 4;

		std::array<vec4, DATA_COUNT> m_aData{};

		void Clear()
		{
			m_aData.fill(vec4(0.0f, 0.0f, 0.0f, 0.0f));
		}

		void SetItemCount(int Count)
		{
			m_aData[DATA_METADATA].x = (float)std::clamp(Count, 0, MEDIA_ISLAND_SDF_MAX_ITEMS);
		}
		int ItemCount() const { return std::clamp((int)m_aData[DATA_METADATA].x, 0, MEDIA_ISLAND_SDF_MAX_ITEMS); }

		void SetMainCorners(int Corners) { m_aData[DATA_METADATA].y = (float)Corners; }
		int MainCorners() const { return (int)m_aData[DATA_METADATA].y; }

		void SetHasRightCapsule(bool HasCapsule) { m_aData[DATA_METADATA].z = HasCapsule ? 1.0f : 0.0f; }
		bool HasRightCapsule() const { return m_aData[DATA_METADATA].z > 0.5f; }

		vec4 &Item(int Index, int Field)
		{
			return m_aData[DATA_ITEM_BASE + std::clamp(Index, 0, MEDIA_ISLAND_SDF_MAX_ITEMS - 1) * DATA_ITEM_STRIDE + std::clamp(Field, 0, DATA_ITEM_STRIDE - 1)];
		}
		const vec4 &Item(int Index, int Field) const
		{
			return m_aData[DATA_ITEM_BASE + std::clamp(Index, 0, MEDIA_ISLAND_SDF_MAX_ITEMS - 1) * DATA_ITEM_STRIDE + std::clamp(Field, 0, DATA_ITEM_STRIDE - 1)];
		}
	};
	static_assert(sizeof(vec4) == sizeof(float) * 4);
	static_assert(sizeof(SMediaIslandSdfParams) == SMediaIslandSdfParams::DATA_COUNT * sizeof(vec4));

	enum
	{
		ROUNDED_RECT_SDF_GRADIENT_MAX_COLORS = 7,
		ROUNDED_RECT_SDF_TEXTURE_RGBA = 1,
		ROUNDED_RECT_SDF_TEXTURE_DISTANCE = 2,
	};

	// A compact rounded-rectangle primitive shared by UI chrome. It intentionally
	// remains separate from the Media Island data layout so UI controls do not
	// inherit HUD-specific shape semantics.
	struct SRoundedRectSdfParams
	{
		vec4 m_Rect{};
		vec4 m_FillColor{};
		vec4 m_BorderColor{};
		// 左上、右上、右下、左下圆角半径
		vec4 m_CornerRadii{};
		// 边框宽度、逻辑像素大小、外部 quad padding、是否让边框取渐变色。
		// 圆角曲线档位放在 m_ShapeParams：两者共用同一分量时，切换曲线会顺带
		// 打开或关闭边框渐变（彩虹光环那类描边会因此变色）。
		vec4 m_Params{};
		// 可选渐变填充：最多七色，和 CPU 端 SQmColorGradient 使用同一套语义。
		vec4 m_aGradientColors[ROUNDED_RECT_SDF_GRADIENT_MAX_COLORS]{};
		// x=类型, y=中心 x, z=中心 y, w=范围
		vec4 m_GradientParams0{};
		// x=方向 x, y=方向 y, z=反向, w=颜色数
		vec4 m_GradientParams1{};
		// x=是否启用渐变, y=只描边, z=边框羽化指数, w=圆角连续曲率强度（0 = 圆弧圆角）
		vec4 m_GradientParams2{};
		// 可选纹理采样：为圆角容器放图时，片元按圆角覆盖度裁剪纹理，四角不再露出方角。
		// x=采样模式：0 关闭，1 RGBA 图片，2 单通道距离场（内侧大于 0.5），
		// y/z=UV 相对矩形本地坐标的缩放, w=UV 偏移 x
		vec4 m_TextureParams0{};
		// x=UV 偏移 y，y=纹理透明度，z=距离场完整编码范围（UV 单位），
		// w=形状外扩像素：整块形状按距离场向外偏移，叠层时才是同一条曲线的等距外扩
		vec4 m_TextureParams1{};
		// 圆角曲线档位：x = 0 原圆弧（旧外观，不扩展），1 超椭圆，2 五次贝塞尔，
		// 3 圆锥贝塞尔。连续曲率强度仍在 m_GradientParams2.w，两者正交。
		// y = 胶囊接缝软化强度（0 = 半圆端头保持硬接缝），z/w 预留。
		vec4 m_ShapeParams{};
		// 纹理由 SState 携带（调用方先 TextureSet），不进入 uniform 块，保证结构体是纯 vec4 数组。
	};
	static_assert(sizeof(SRoundedRectSdfParams) == sizeof(vec4) * 18);

	enum
	{
		TEXLOAD_TO_3D_TEXTURE = 1 << 0,
		TEXLOAD_TO_2D_ARRAY_TEXTURE = 1 << 1,
		TEXLOAD_NO_2D_TEXTURE = 1 << 2,
		TEXLOAD_NO_MIPMAPS = 1 << 3,
		// 只读二维材质遮罩。R 表示白色与透明度，RA 表示灰度与透明度，禁止用 RGBA 局部更新。
		TEXLOAD_MASK = 1 << 4,
	};

	class CTextureHandle
	{
		friend class IGraphics;
		int m_Id;
		uint32_t m_Generation;

	public:
		CTextureHandle() :
			m_Id(-1),
			m_Generation(0)
		{
		}

		bool IsValid() const { return Id() >= 0; }
		bool IsNullTexture() const { return IsValid() && Id() == 0; }
		int Id() const { return m_Id; }
		uint32_t Generation() const { return m_Generation; }
		void Invalidate()
		{
			m_Id = -1;
			m_Generation = 0;
		}
	};

	// 不依赖纹理资源的环形扇区，半径相对于绘制框归一化。
	struct SProceduralRingParams
	{
		vec4 m_Rect{};
		ColorRGBA m_Color{};
		float m_Rotation = 0.0f;
		float m_RingInnerRadius = 0.0f;
		float m_RingOuterRadius = 0.5f;
		float m_RingStartAngle = 0.0f;
		float m_RingEndAngle = 0.0f;
	};

	// 轴对齐的实体矩形只传两条对角坐标。类型、圆角、方向和边界掩码按字节原样交给着色器。
	struct SProceduralEntityInstance
	{
		vec2 m_Min;
		vec2 m_Max;
		GL_SColor m_Material;
	};
	static_assert(sizeof(SProceduralEntityInstance) == 20);

	// 主视图和小窗可共用同一份只读几何。每次发布获得独立编号，内存地址复用时不会误中旧数据。
	class CProceduralEntitySurface
	{
		friend class CCommandBuffer;
		std::shared_ptr<std::vector<SProceduralEntityInstance>> m_pInstances;
		uint64_t m_Key = 0;

	public:
		void Publish(std::vector<SProceduralEntityInstance> &vInstances)
		{
			if(m_pInstances || vInstances.empty())
				return;
			try
			{
				m_pInstances = std::make_shared<std::vector<SProceduralEntityInstance>>(std::move(vInstances));
			}
			catch(const std::bad_alloc &)
			{
				// 容量不足时保留原数组，调用方仍可逐批提交。
				return;
			}
			static std::atomic<uint64_t> s_Next{1};
			m_Key = s_Next.fetch_add(1, std::memory_order_relaxed);
		}

		void Recycle(std::vector<SProceduralEntityInstance> &vInstances)
		{
			// 只有命令缓冲已经放手时才能复用容量，未归还的几何由最后一条命令释放。
			if(m_pInstances.use_count() == 1)
				vInstances.swap(*m_pInstances);
			m_pInstances.reset();
			m_Key = 0;
		}

		std::span<const SProceduralEntityInstance> Instances() const
		{
			return m_pInstances ? std::span<const SProceduralEntityInstance>(*m_pInstances) : std::span<const SProceduralEntityInstance>();
		}
		uint64_t Key() const { return m_pInstances ? m_Key : 0; }
	};

	struct SProceduralEntityBatchParams
	{
		// x = 游戏时间（秒），y = 屏幕缩放，z = 动效等级，w = 噪点强度
		vec4 m_Params0{};
		// x = 渐变强度，y = 本地玩家 x，z = 本地玩家 y，w = 预留
		vec4 m_Params1{};
		// 7 类实体填充色，顺序与 CQmEntityOverlayBuildPlan::ECategory 一致。
		vec4 m_aCategoryColors[7]{};
		// 数字透明/已触发/下一检查点/未来检查点 4 种颜色。
		vec4 m_aDigitColors[4]{};
		// 程序化墙体填充色：0 = 可钩，1 = 不可钩。
		vec4 m_aWallColors[2]{};
	};

	class CRenderTargetHandle
	{
		friend class IGraphics;
		int m_Id;
		uint32_t m_Generation;

	public:
		CRenderTargetHandle() :
			m_Id(-1), m_Generation(0) {}
		bool IsValid() const { return Id() >= 0; }
		int Id() const { return m_Id; }
		uint32_t Generation() const { return m_Generation; }
		void Invalidate() { *this = {}; }
		bool operator==(const CRenderTargetHandle &) const = default;
	};

	enum class ERenderTargetReadbackState
	{
		INVALID = 0,
		PENDING,
		READY,
		FAILED,
	};

	class CRenderTargetReadbackHandle
	{
		friend class IGraphics;
		int m_Id;
		uint32_t m_Generation;

	public:
		CRenderTargetReadbackHandle() :
			m_Id(-1),
			m_Generation(0)
		{
		}

		bool IsValid() const { return Id() >= 0; }
		int Id() const { return m_Id; }
		uint32_t Generation() const { return m_Generation; }
		void Invalidate()
		{
			m_Id = -1;
			m_Generation = 0;
		}
	};

	int ScreenWidth() const { return m_RenderScreenSize.x > 0 ? m_RenderScreenSize.x : m_ScreenWidth; }
	int ScreenHeight() const { return m_RenderScreenSize.y > 0 ? m_RenderScreenSize.y : m_ScreenHeight; }
	vec2 ScreenSize() const { return vec2(ScreenWidth(), ScreenHeight()); }
	vec2 ScreenPixelScale() const
	{
		const vec2 Extent = GetScreen().Size();
		return vec2(Extent.x > 0.0f ? ScreenWidth() / Extent.x : 1.0f,
			Extent.y > 0.0f ? ScreenHeight() / Extent.y : 1.0f);
	}
	float ScreenAspect() const { return (float)ScreenWidth() / (float)ScreenHeight(); }
	float GameScreenAspect() const { return m_GameScreenAspectOverride > 0.0f ? m_GameScreenAspectOverride : ScreenAspect(); }
	float ScreenHiDPIScale() const { return m_ScreenHiDPIScale; }
	// 输入使用窗口逻辑尺寸，不随离屏绘制分辨率变化。
	int WindowWidth() const { return m_ScreenWidth / m_ScreenHiDPIScale; }
	int WindowHeight() const { return m_ScreenHeight / m_ScreenHiDPIScale; }
	// 整张 drawable 的尺寸；强制 viewport 可能只覆盖其中一部分。
	vec2 DrawableSize() const { return vec2(m_DrawableWidth, m_DrawableHeight); }
	int ViewportX() const { return m_ViewportX; }

	virtual void WarnPngliteIncompatibleImages(bool Warn) = 0;
	virtual void SetWindowParams(int FullscreenMode, bool IsBorderless) = 0;
	virtual bool SetWindowScreen(int Index, bool MoveToCenter) = 0;
	virtual bool SwitchWindowScreen(int Index, bool MoveToCenter) = 0;
	virtual bool SetVSync(bool State) = 0;
	virtual bool SetMultiSampling(uint32_t ReqMultiSamplingCount, uint32_t &MultiSamplingCountBackend) = 0;
	virtual int GetWindowScreen() = 0;
	virtual void Move(int x, int y) = 0;
	virtual bool Resize(int w, int h, int RefreshRate) = 0;
	virtual void ResizeToScreen() = 0;
	virtual void GotResized(int w, int h, int RefreshRate) = 0;
	virtual void UpdateViewport(int X, int Y, int W, int H, bool ByResize) = 0;
	virtual bool IsScreenKeyboardShown() = 0;

	/**
	 * Listens to a resize event of the canvas, which is usually caused by a window resize.
	 * Will only be triggered if the actual size changed.
	 */
	virtual void AddWindowResizeListener(WINDOW_RESIZE_FUNC pFunc) = 0;
	/**
	 * Listens to various window property changes, such as minimize, maximize, move, fullscreen mode
	 */
	virtual void AddWindowPropChangeListener(WINDOW_PROPS_CHANGED_FUNC pFunc) = 0;
	/**
	 * 监听「图形资源整体重置」事件。设备重建后所有 GPU 资源都已失效，
	 * 由引擎在安全时机（主线程、非活动渲染目标）统一广播，监听者据此重建自己的资源。
	 */
	virtual void AddGraphicsResourcesResetListener(GRAPHICS_RESOURCES_RESET_FUNC pFunc) = 0;
	/**
	 * 图形资源重置版本号。每次设备重建都会自增，可用于判断自己缓存的资源是否过期。
	 */
	virtual uint32_t GraphicsResourcesResetVersion() const = 0;

	virtual void WindowDestroyNtf(uint32_t WindowId) = 0;
	virtual void WindowCreateNtf(uint32_t WindowId) = 0;

	// ForceClearNow forces the backend to trigger a clear, even at performance cost, else it might be delayed by one frame
	virtual void Clear(float r, float g, float b, bool ForceClearNow = false) = 0;

	virtual void ClipEnable(int x, int y, int w, int h) = 0;
	virtual void ClipDisable() = 0;

	virtual void MapScreen(float TopLeftX, float TopLeftY, float BottomRightX, float BottomRightY) = 0;
	void MapScreen(const CScreenRect &ScreenRect)
	{
		MapScreen(ScreenRect.m_TopLeft.x, ScreenRect.m_TopLeft.y, ScreenRect.m_BottomRight.x, ScreenRect.m_BottomRight.y);
	}

	// helper functions
	void CalcScreenParams(float Aspect, float Zoom, float *pWidth, float *pHeight) const;
	void MapScreenToWorld(float CenterX, float CenterY, float ParallaxX, float ParallaxY,
		float ParallaxZoom, float OffsetX, float OffsetY, float Aspect, float Zoom, float *pPoints) const;
	void MapScreenToInterface(float CenterX, float CenterY, float Zoom = 1.0f);
	void MapScreenToGameInterface(float CenterX, float CenterY, float Zoom = 1.0f);
	void MapScreenToSize(float Width, float Height);

	virtual void GetScreen(float *pTopLeftX, float *pTopLeftY, float *pBottomRightX, float *pBottomRightY) const = 0;
	CScreenRect GetScreen() const
	{
		float TopLeftX, TopLeftY, BottomRightX, BottomRightY;
		GetScreen(&TopLeftX, &TopLeftY, &BottomRightX, &BottomRightY);
		return CScreenRect(vec2(TopLeftX, TopLeftY), vec2(BottomRightX, BottomRightY));
	}

	// TODO: These should perhaps not be virtuals
	virtual void BlendNone() = 0;
	virtual void BlendNormal() = 0;
	virtual void BlendAdditive() = 0;
	virtual void WrapNormal() = 0;
	virtual void WrapClamp() = 0;

	virtual uint64_t TextureMemoryUsage() const = 0;
	virtual uint64_t BufferMemoryUsage() const = 0;
	virtual uint64_t StreamedMemoryUsage() const = 0;
	virtual uint64_t StagingMemoryUsage() const = 0;
	virtual bool GetDeviceMemoryBudget(SDeviceMemoryBudget &Budget) const
	{
		Budget = {};
		return false;
	}

	virtual const TTwGraphicsGpuList &GetGpus() const = 0;

	virtual bool LoadPng(CImageInfo &Image, const char *pFilename, int StorageType) = 0;
	virtual bool LoadPng(CImageInfo &Image, const uint8_t *pData, size_t DataSize, const char *pContextName) = 0;

	virtual bool CheckImageDivisibility(const char *pContextName, CImageInfo &Image, int DivX, int DivY, bool AllowResize) = 0;
	virtual bool IsImageFormatRgba(const char *pContextName, const CImageInfo &Image) = 0;

	virtual void UnloadTexture(CTextureHandle *pIndex) = 0;
	virtual CTextureHandle LoadTextureRaw(const CImageInfo &Image, int Flags, const char *pTexName = nullptr) = 0;
	virtual CTextureHandle LoadTextureRawMove(CImageInfo &Image, int Flags, const char *pTexName = nullptr) = 0;
	// false 保留图像和上下文供延期；true 已接管二者，纹理仍可能创建失败。
	// 调用方在进入前须为原图及格式转换、后端缩放的并存像素预留额度。
	virtual bool TryLoadTextureRawMoveOwned(CImageInfo &, int, const char *, SGraphicsUploadRelease &, CTextureHandle &Texture)
	{
		Texture.Invalidate();
		return false;
	}
	virtual CTextureHandle LoadTexture(const char *pFilename, int StorageType, int Flags = 0) = 0;
	virtual CTextureHandle FinishExternalTexture(CImageInfo &Image, int Flags, const char *pName, int /* PngliteIncompatible */)
	{
		return Image.m_pData ? LoadTextureRawMove(Image, Flags, pName) : CTextureHandle();
	}
	/**
	 * 检查纹理槽位是否仍由该句柄占用。GPU 上传由后端异步执行。
	 *
	 * 贴图被卸载（UnloadTexture）或经历显卡设备重建后，旧句柄的 IsValid() 依旧为真，
	 * 但 TextureSet 会把它降级成「无贴图」，于是绘制出来的是一块没有贴图的实心色块。
	 * 绘制前可用它判断资源是否还活着。
	 */
	virtual bool IsTextureHandleAllocated(CTextureHandle Handle) const = 0;
	// 释放纹理或重建设备后改变。返回 0 表示不提供记录，调用方必须重新校验。
	virtual uint64_t TextureInvalidationRevision() const { return 0; }
	virtual void TextureSet(CTextureHandle Texture) = 0;
	void TextureClear() { TextureSet(CTextureHandle()); }

	// 只用于需要跨帧保留的离屏内容。录制写入前取值，复用前比较，0 表示暂停。
	// 写入被跳过后代次改变，但设备、目标句柄与已上传资源仍然有效。
	virtual uint64_t RenderTargetWriteRevision() const { return 1; }
	virtual bool IsRenderTargetSupported() const = 0;
	virtual bool IsRenderTargetGaussianBlurSupported() const = 0;
	virtual bool IsBackbufferCaptureSupported() const = 0;
	// 仅后端能创建与交换链同采样数的离屏目标时返回 true。背景/文字分层依赖它：
	// 世界先写入多采样离屏目标并 resolve，文字再直接写交换链，模糊只采样已 resolve 的背景。
	virtual bool IsMultisampleRenderTargetSupported() const { return false; }
	// 离屏渲染目标的设备最大采样数（与窗口 FSAA 配置无关）；1 表示只支持单采样目标。
	virtual int MaxMultisampleRenderTargetSamples() const { return 1; }
	virtual int MultiSamplingCount() const { return 0; }
	virtual const char *RenderTargetSupportReason() const = 0;
	virtual CRenderTargetHandle CreateRenderTarget(int Width, int Height) = 0;
	virtual bool IsRenderTargetHandleAllocated(CRenderTargetHandle Target) const { return Target.IsValid(); }
	// 只用作 GaussianBlurRenderTarget 的临时层。调用前后都不能依赖其像素内容。
	virtual CRenderTargetHandle CreateBlurIntermediate(int Width, int Height) { return CreateRenderTarget(Width, Height); }
	// 默认退回单采样，旧后端与测试 fake 不需要感知多采样目标。
	virtual CRenderTargetHandle CreateRenderTarget(int Width, int Height, int SampleCount)
	{
		(void)SampleCount;
		return CreateRenderTarget(Width, Height);
	}
	// 创建带深度附件的离屏目标（供 3D 渲染通道使用）；不支持时返回无效句柄。
	virtual CRenderTargetHandle CreateRenderTargetWithDepth(int Width, int Height, int SampleCount = 1)
	{
		(void)Width;
		(void)Height;
		(void)SampleCount;
		return CRenderTargetHandle();
	}
	virtual void DestroyRenderTarget(CRenderTargetHandle *pTarget) = 0;
	virtual bool BeginRenderTarget(CRenderTargetHandle Target, ColorRGBA ClearColor) = 0;
	virtual void EndRenderTarget() = 0;
	struct SRenderTargetDrawParams
	{
		float m_X = 0.0f;
		float m_Y = 0.0f;
		float m_W = 0.0f;
		float m_H = 0.0f;
		float m_Alpha = 1.0f;
		// 预先绘好圆角的离屏表面可绕中心轻微倾斜，单位为弧度。
		float m_TiltX = 0.0f;
		float m_TiltY = 0.0f;
		float m_TopPinch = 0.0f;
		// 绘制表面边界的覆盖率过渡宽度，使用当前映射坐标。
		float m_EdgeFeather = 0.0f;
		// 置位时羽化带以矩形边界为中心（外扩/内缩各半）；否则只向矩形内侧羽化。
		bool m_EdgeFeatherCentered = false;
		// 整张离屏表面使用后端原生纹理方向；若调用方先给出自定义 UV，
		// 只翻转 V 轴以适配后端原点，不重置裁切范围。
		bool m_NativeTextureCoordinates = false;
		// 已合成背景的实时画面直接复制颜色，避免纹理 Alpha 再混合一次。
		bool m_Opaque = false;
		// 全分辨率离屏纹理写入 8-bit 帧缓冲前加静态 IGN 抖动，抑制暗部渐变色带。
		bool m_DitherBand = false;
		int m_Corners = 0;
		float m_Rounding = 0.0f;
		// 圆角曲线：和 RenderRoundedRectSdf 用同一套形状参数，离屏掩码才不会和面板差一个角。
		float m_CornerSmoothing = 0.0f;
		float m_CornerCurve = 0.0f;
		// 胶囊接缝软化强度：掩码也必须跟面板同形状，否则端头会露出一圈没盖住的边。
		float m_CornerSeam = 0.0f;
		float m_U0 = 0.0f;
		float m_V0 = 1.0f;
		float m_U1 = 1.0f;
		float m_V1 = 0.0f;
		bool m_HasCustomTextureCoordinates = false;
		float m_CustomU0 = 0.0f;
		float m_CustomV0 = 0.0f;
		float m_CustomU1 = 1.0f;
		float m_CustomV1 = 1.0f;

		// 以表面的几何上缘为起点向下减弱黑色，独立于纹理方向与边缘覆盖率。
		float m_TopShade = 0.0f;

		float BrightnessAt(float LocalY) const
		{
			return 1.0f - std::clamp(m_TopShade, 0.0f, 1.0f) * (1.0f - std::clamp(LocalY, 0.0f, 1.0f));
		}

		material::CProjection Projection() const
		{
			return {{m_X, m_Y}, {m_W, m_H}, m_TopPinch, m_TiltX, m_TiltY};
		}

		vec2 ProjectPoint(vec2 Point) const { return Projection().Apply(Point); }

		// 自定义 UV 范围必须走这个入口登记，原生方向才能只翻 V 而不覆盖裁切。
		void SetTextureCoordinates(float U0, float V0, float U1, float V1)
		{
			m_U0 = U0;
			m_V0 = V0;
			m_U1 = U1;
			m_V1 = V1;
			m_CustomU0 = U0;
			m_CustomV0 = V0;
			m_CustomU1 = U1;
			m_CustomV1 = V1;
			m_HasCustomTextureCoordinates = true;
		}

		// 整幅预览按实际后端的纹理原点取样，不改变导出像素的读回方向。
		void SetNativeTextureCoordinates(EBackendType Backend)
		{
			const bool TopLeftOrigin = Backend == BACKEND_TYPE_VULKAN || Backend == BACKEND_TYPE_METAL;
			if(m_HasCustomTextureCoordinates)
			{
				m_U0 = m_CustomU0;
				m_U1 = m_CustomU1;
				m_V0 = TopLeftOrigin ? m_CustomV0 : 1.0f - m_CustomV1;
				m_V1 = TopLeftOrigin ? m_CustomV1 : 1.0f - m_CustomV0;
				return;
			}
			m_U0 = 0.0f;
			m_U1 = 1.0f;
			m_V0 = TopLeftOrigin ? 0.0f : 1.0f;
			m_V1 = TopLeftOrigin ? 1.0f : 0.0f;
		}
	};
	virtual void DrawRenderTarget(CRenderTargetHandle Target, const SRenderTargetDrawParams &Params) = 0;
	// Captures all drawing submitted before this call and scales the current backbuffer
	// into Target without a CPU readback. Must be called outside an active render target.
	virtual bool CaptureBackbufferToRenderTarget(CRenderTargetHandle Target) = 0;
	// 必须在非活动渲染目标状态下调用。高斯和 Kawase 只用第一个同尺寸临时目标。
	// Dual Kawase 和噪点模式逐层减半，再逐层放大到输出尺寸。
	virtual bool GaussianBlurRenderTarget(CRenderTargetHandle Source, const std::array<CRenderTargetHandle, DUAL_KAWASE_PYRAMID_MAX_LEVELS> &aTemporary, CRenderTargetHandle Destination, const SGaussianBlurParams &Params) = 0;
	// 捕获后的 2× Karis 降采样：把半分辨率背板降到模糊源，抑制细文本走样闪烁。
	// 默认实现用于不实现离屏后端的测试替身；真实后端必须覆盖，否则调用方按失败处理。
	virtual bool KarisDownsampleRenderTarget(CRenderTargetHandle Source, CRenderTargetHandle Destination) { return false; }
	// 必须在非活动渲染目标状态下调用。Source 和 Destination 为完整分辨率目标，
	// 三个中间目标必须使用相同的较小尺寸。操作依次执行降采样、模糊和升采样。
	virtual bool DualBlurRenderTarget(CRenderTargetHandle Source, CRenderTargetHandle Downsample, CRenderTargetHandle DownsampleTemporary, CRenderTargetHandle DownsampleBlurred, CRenderTargetHandle Destination, const SGaussianBlurParams &Params) = 0;
	virtual CRenderTargetReadbackHandle BeginRenderTargetReadback(CRenderTargetHandle Target) = 0;
	// 分帧消费者可与本帧后续绘制一同提交，无需立刻唤醒图形线程。
	// Extent 从左上角计量，零向量表示全图。只支持整图的后端可返回包含所需区域的整图。
	virtual CRenderTargetReadbackHandle QueueRenderTargetReadback(CRenderTargetHandle Target, ivec2 Extent = ivec2(0, 0)) { return BeginRenderTargetReadback(Target); }
	virtual ERenderTargetReadbackState PollRenderTargetReadback(CRenderTargetReadbackHandle Handle) = 0;
	// 后端若把读回延迟到后续命令（例如 OpenGL PBO），主线程在轮询若干帧仍
	// PENDING 后调用此入口结算；返回 false 表示 Flush 命令未能入队，调用方
	// 必须取消读回并走失败兜底，不能永久等待。
	virtual bool FlushRenderTargetReadback() = 0;
	virtual bool ResolveRenderTargetReadback(CRenderTargetReadbackHandle *pHandle, CImageInfo &Image) = 0;
	virtual void CancelRenderTargetReadback(CRenderTargetReadbackHandle *pHandle) = 0;
	virtual bool ReadRenderTarget(CRenderTargetHandle Target, CImageInfo &Image) = 0;

	// pTextData & pTextOutlineData are automatically free'd
	// 始终接管两份 malloc 缓冲；失败不修改输出句柄，成功仅表示前端命令已接收。
	virtual bool LoadTextTextures(size_t Width, size_t Height, CTextureHandle &TextTexture, CTextureHandle &TextOutlineTexture, uint8_t *pTextData, uint8_t *pTextOutlineData) = 0;
	virtual bool UnloadTextTextures(CTextureHandle &TextTexture, CTextureHandle &TextOutlineTexture) = 0;
	// moved 模式始终接管 malloc 缓冲，包含拒绝和异常；成功仅表示前端命令已接收。
	virtual bool UpdateTextTexture(CTextureHandle TextureId, CTextTextureUpload Upload) = 0;
	virtual bool UpdateTexture(CTextureHandle TextureId, int x, int y, size_t Width, size_t Height, uint8_t *pData, bool IsMovedPointer) = 0;
	// 借用只读 RGBA 像素。接管成功时清空归还凭据，在复制完成或取消后归还一次。
	// 返回 false 保留凭据和像素，允许调用方回退到普通更新。
	virtual bool TryUpdateTextureBorrowed(CTextureHandle, int, int, size_t, size_t, std::span<const uint8_t>, SGraphicsUploadRelease &) { return false; }

	virtual CTextureHandle LoadSpriteTexture(const CImageInfo &FromImageInfo, const std::optional<CImageInfo> &FallbackImageInfo, const struct CDataSprite *pSprite) = 0;

	virtual bool IsImageSubFullyTransparent(const CImageInfo &FromImageInfo, int x, int y, int w, int h) = 0;
	virtual bool IsSpriteTextureFullyTransparent(const CImageInfo &FromImageInfo, const struct CDataSprite *pSprite) = 0;

	virtual void FlushVertices(bool KeepVertices = false) = 0;
	virtual void FlushVerticesTex3D() = 0;

	// specific render functions
	virtual void RenderTileLayer(int BufferContainerIndex, const ColorRGBA &Color, char **pOffsets, unsigned int *pIndicedVertexDrawNum, size_t NumIndicesOffset) = 0;
	virtual void RenderBorderTiles(int BufferContainerIndex, const ColorRGBA &Color, char *pIndexBufferOffset, const vec2 &Offset, const vec2 &Scale, uint32_t DrawNum) = 0;
	// 可见区中的连续地砖需要边框着色器的重复采样和梯度，世界坐标保持不变。
	// 支持范围表的后端直接消费整层。其他实现仍可沿用单区间绘制。
	virtual void RenderRepeatedTileLayer(int BufferContainerIndex, const ColorRGBA &Color, char *const *ppOffsets, const unsigned *pCounts, size_t Count)
	{
		for(size_t i = 0; i < Count; ++i)
			RenderBorderTiles(BufferContainerIndex, Color, ppOffsets[i], vec2(0.0f, 0.0f), vec2(1.0f, 1.0f), pCounts[i] / 6);
	}
	virtual void RenderQuadLayer(int BufferContainerIndex, SQuadRenderInfo *pQuadInfo, size_t QuadNum, int QuadOffset, bool Grouped = false) = 0;
	// 保留完整纹理句柄，前端校验代数后才生成后端编号命令。
	struct STextOutlineLayer
	{
		vec2 m_Offset;
		ColorRGBA m_Color;
	};
	struct STextBody
	{
		vec2 m_Offset;
		ColorRGBA m_TextColor;
		ColorRGBA m_OutlineColor;
	};
	static constexpr unsigned MAX_TEXT_OUTLINES = 64;
	virtual bool SupportsTextStream() const { return false; }
	virtual bool RenderTextStream(std::span<const STextCharQuad> Quads, int TextureSize, CTextureHandle Fill, CTextureHandle Outline, const ColorRGBA &TextColor, const ColorRGBA &OutlineColor) { return false; }
	virtual unsigned TextGridVectors() const { return 0; }
	virtual void RenderTextGrid(STextGridView Grid, int TextureSize, CTextureHandle Fill, CTextureHandle Outline, const ColorRGBA &Tint) {}
	virtual bool SupportsTextOutlines() const { return false; }
	virtual bool RenderTextLayers(int BufferContainerIndex, int TextQuadNum, int TextureSize, CTextureHandle TextTexture, CTextureHandle TextOutlineTexture, std::span<const STextOutlineLayer> Layers, const STextBody &Body) { return false; }

	virtual void RenderText(int BufferContainerIndex, int TextQuadNum, int TextureSize, CTextureHandle TextTexture, CTextureHandle TextOutlineTexture, const ColorRGBA &TextColor, const ColorRGBA &TextOutlineColor) = 0;
	// Render a media-island SDF quad in a supported programmable backend.
	// Callers use a geometry approximation when HasMediaIslandSdf() is false.
	virtual void RenderMediaIslandSdf(const SMediaIslandSdfParams &Params, CRenderTargetHandle Backdrop = CRenderTargetHandle()) = 0;
	// Render a fill and optional border in one anti-aliased rounded-rectangle pass.
	virtual void RenderRoundedRectSdf(const SRoundedRectSdfParams &Params) = 0;
	// Draw only the outward anti-alias fringe of a rounded rectangle.
	virtual void DrawRoundedRectAntialias(float x, float y, float w, float h, float Radius, int Corners, const ColorRGBA &Color) = 0;
	// 绘制不依赖图集的解析环形扇区。
	virtual void RenderProceduralRing(const SProceduralRingParams &Params) = 0;
	// 批量提交实体层程序化填充；四个顶点描述一格，m_Tex.z 携带打包位。
	virtual void RenderProceduralEntityBatch(const SProceduralEntityBatchParams &Params, std::span<const SProceduralEntityInstance> Instances) = 0;
	virtual void RenderProceduralEntitySurface(const SProceduralEntityBatchParams &Params, const CProceduralEntitySurface &Surface)
	{
		RenderProceduralEntityBatch(Params, Surface.Instances());
	}
	// 诊断专用：命令流内 GPU 区标记（仅 Vulkan+Tracy 构建有后端实现，其余后端空转）。
	virtual void TracyGpuMarker(const char *pName, bool Begin) {}

	// 实时 3D 几何渲染通道（阶段 0–7 逐步打通 GL3 / Metal / Vulkan）
	struct S3DView
	{
		static constexpr int MAX_KEYS = 128;
		std::array<float, 16> m_aViewProj = {
			1.0f, 0.0f, 0.0f, 0.0f,
			0.0f, 1.0f, 0.0f, 0.0f,
			0.0f, 0.0f, 1.0f, 0.0f,
			0.0f, 0.0f, 0.0f, 1.0f};
		vec3 m_CameraPos = vec3(0.0f, 0.0f, 1.0f);
		vec3 m_LightDir = vec3(0.4f, 0.8f, 0.5f);
		vec3 m_LightColor = vec3(1.0f, 0.98f, 0.95f);
		vec3 m_SkyColor = vec3(0.55f, 0.62f, 0.72f);
		vec3 m_GroundColor = vec3(0.18f, 0.18f, 0.22f);
		float m_Exposure = 1.0f;
		float m_PressScale = 1.0f;
		float m_KeyBrightness = 1.0f;
		int m_HoverKey = -1;
		int m_SelectedKey = -1;
		CTextureHandle m_AtlasTexture;
		int m_KeyCount = 0;
		std::array<float, MAX_KEYS> m_aKeyPress{};
		std::array<vec4, MAX_KEYS> m_aKeyColor{};
	};

	struct S3DMeshDrawOptions
	{
		std::array<float, 16> m_aModel;
		bool m_DepthTest;
		bool m_DepthWrite;
		bool m_Additive;
		bool m_CullBackface;
		bool m_UseAtlas;

		// 不用默认成员初始化器：GCC 在默认参数处构造本类型时会报
		// "default member initializer ... required before the end of its enclosing class"。
		S3DMeshDrawOptions() :
			m_aModel{1.0f, 0.0f, 0.0f, 0.0f,
				0.0f, 1.0f, 0.0f, 0.0f,
				0.0f, 0.0f, 1.0f, 0.0f,
				0.0f, 0.0f, 0.0f, 1.0f},
			m_DepthTest(true),
			m_DepthWrite(true),
			m_Additive(false),
			m_CullBackface(true),
			m_UseAtlas(false)
		{
		}
	};

	virtual bool HasRender3D() { return false; }
	virtual int CreateMesh3D(const GL_SVertex3D *pVertices, int NumVertices)
	{
		(void)pVertices;
		(void)NumVertices;
		return -1;
	}
	virtual void DeleteMesh3D(int MeshId) { (void)MeshId; }
	virtual bool Begin3D(const S3DView &View)
	{
		(void)View;
		return false;
	}
	virtual void DrawMesh3D(int MeshId, const S3DMeshDrawOptions &Options = S3DMeshDrawOptions())
	{
		(void)MeshId;
		(void)Options;
	}
	virtual void End3D() {}

	// opengl 3.3 functions

	enum EBufferObjectCreateFlags
	{
		// tell the backend that the buffer only needs to be valid for the span of one frame. Buffer size is not allowed to be bigger than GL_SVertex * MAX_VERTICES
		BUFFER_OBJECT_CREATE_FLAGS_ONE_TIME_USE_BIT = 1 << 0,
	};

	// if a pointer is passed as moved pointer, it requires to be allocated with malloc()
	virtual int CreateBufferObject(size_t UploadDataSize, void *pUploadData, int CreateFlags, bool IsMovedPointer = false) = 0;
	virtual void RecreateBufferObject(int BufferIndex, size_t UploadDataSize, void *pUploadData, int CreateFlags, bool IsMovedPointer = false) = 0;
	virtual void DeleteBufferObject(int BufferIndex) = 0;

	virtual int CreateBufferContainer(struct SBufferContainerInfo *pContainerInfo) = 0;
	// destroying all buffer objects means, that all referenced VBOs are destroyed automatically, so the user does not need to save references to them
	virtual void DeleteBufferContainer(int &ContainerIndex, bool DestroyAllBO = true) = 0;
	virtual void IndicesNumRequiredNotify(unsigned int RequiredIndicesCount) = 0;

	// returns true if the driver age type is supported, passing BACKEND_TYPE_AUTO for BackendType will query the values for the currently used backend
	virtual bool GetDriverVersion(EGraphicsDriverAgeType DriverAgeType, int &Major, int &Minor, int &Patch, const char *&pName, EBackendType BackendType) = 0;
	// 返回当前图形后端实际生效的 API 版本，不能用配置请求版本代替。
	virtual bool GetDetectedContextVersion(int &Major, int &Minor, int &Patch, const char *&pName)
	{
		Major = 0;
		Minor = 0;
		Patch = 0;
		pName = "";
		return false;
	}
	virtual bool IsConfigModernAPI() = 0;
	virtual bool HasMediaIslandSdf() = 0;
	virtual bool HasRoundedRectSdf() = 0;
	// 圆角 SDF 能否直接采样纹理：可用时把图放进圆角容器不会再露出方角；
	// 不可用时调用方回退到 CPU 预烘焙的圆角 alpha（放大后仍会露方角）。
	virtual bool HasRoundedRectSdfTexture() = 0;
	virtual bool HasProceduralRing() = 0;
	virtual bool HasProceduralEntityBatch() = 0;
	virtual bool IsTileBufferingEnabled() = 0;
	virtual bool IsQuadBufferingEnabled() = 0;
	virtual bool IsTextBufferingEnabled() = 0;
	virtual bool IsQuadContainerBufferingEnabled() = 0;
	virtual bool Uses2DTextureArrays() = 0;
	/** 纹理加载时统一使用的目标类型标志，避免各调用点重复判断 2D 数组 / 3D 纹理。 */
	virtual int TextureLoadFlags() = 0;
	virtual bool HasTextureArraysSupport() const = 0;

	virtual const char *GetVendorString() = 0;
	virtual const char *GetVersionString() = 0;
	virtual const char *GetRendererString() = 0;
	virtual const char *GetFatalError() const = 0;
	/**
	 * 查询后端是否记录了尚未消费的致命错误。
	 * 线程后端会先等待当前渲染命令执行结束。主循环用 TakeFatalError() 轮询。
	 *
	 * @return true 表示存在尚未消费的致命错误。
	 */
	virtual bool HasFatalError() const { return false; }
	/**
	 * 渲染线程空闲时消费致命错误，保留首份诊断并停止正常命令提交。
	 * 渲染线程忙时立即返回 false，主循环可在后续帧继续轮询。
	 *
	 * @return true 表示刚刚消费掉一个致命错误。
	 */
	virtual bool TakeFatalError() { return false; }

	class CLineItem
	{
	public:
		float m_X0, m_Y0, m_X1, m_Y1;
		CLineItem() = default;
		CLineItem(float x0, float y0, float x1, float y1) :
			m_X0(x0), m_Y0(y0), m_X1(x1), m_Y1(y1) {}
		CLineItem(vec2 From, vec2 To)
		{
			m_X0 = From.x;
			m_Y0 = From.y;
			m_X1 = To.x;
			m_Y1 = To.y;
		}
	};
	virtual void LinesBegin() = 0;
	virtual void LinesEnd() = 0;
	virtual void LinesDraw(const CLineItem *pArray, size_t Num) = 0;
	// 无贴图线框。先按给定顺序画边，再按顶点顺序画横、竖标记。
	virtual void LinesDrawSolid(std::span<const vec2> Points, std::span<const std::array<int, 2>> Edges, float PointRadius)
	{
		std::array<CLineItem, 128> aLines;
		size_t Count = 0;
		const auto Add = [&](vec2 A, vec2 B) {
			aLines[Count++] = CLineItem(A, B);
			if(Count == aLines.size())
			{
				LinesDraw(aLines.data(), Count);
				Count = 0;
			}
		};
		for(const auto &Edge : Edges)
			if(static_cast<size_t>(Edge[0]) < Points.size() && static_cast<size_t>(Edge[1]) < Points.size())
				Add(Points[Edge[0]], Points[Edge[1]]);
		if(PointRadius > 0)
			for(const auto &Point : Points)
			{
				Add(Point - vec2(PointRadius, 0), Point + vec2(PointRadius, 0));
				Add(Point - vec2(0, PointRadius), Point + vec2(0, PointRadius));
			}
		if(Count)
			LinesDraw(aLines.data(), Count);
	}

	class CLineItemBatch
	{
	public:
		IGraphics::CLineItem m_aItems[256];
		size_t m_NumItems = 0;
	};
	virtual void LinesBatchBegin(CLineItemBatch *pBatch) = 0;
	virtual void LinesBatchEnd(CLineItemBatch *pBatch) = 0;
	virtual void LinesBatchDraw(CLineItemBatch *pBatch, const CLineItem *pArray, size_t Num) = 0;

	virtual void QuadsBegin() = 0;
	virtual void QuadsEnd() = 0;
	virtual void QuadsTex3DBegin() = 0;
	virtual void QuadsTex3DEnd() = 0;
	virtual void TrianglesBegin() = 0;
	virtual void TrianglesEnd() = 0;
	virtual void QuadsEndKeepVertices() = 0;
	virtual void QuadsDrawCurrentVertices(bool KeepVertices = true) = 0;
	virtual void QuadsSetRotation(float Angle) = 0;
	virtual void QuadsSetSubset(float TopLeftU, float TopLeftV, float BottomRightU, float BottomRightV) = 0;
	virtual void QuadsSetSubsetFree(float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3, int Index = -1) = 0;

	struct CFreeformItem
	{
		float m_X0, m_Y0, m_X1, m_Y1, m_X2, m_Y2, m_X3, m_Y3;
		CFreeformItem() = default;
		CFreeformItem(float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3) :
			m_X0(x0), m_Y0(y0), m_X1(x1), m_Y1(y1), m_X2(x2), m_Y2(y2), m_X3(x3), m_Y3(y3) {}
		CFreeformItem(vec2 Point1, vec2 Point2, vec2 Point3, vec2 Point4) :
			m_X0(Point1.x), m_Y0(Point1.y), m_X1(Point2.x), m_Y1(Point2.y), m_X2(Point3.x), m_Y2(Point3.y), m_X3(Point4.x), m_Y3(Point4.y) {}
	};

	struct CQuadItem
	{
		float m_X, m_Y, m_Width, m_Height;
		CQuadItem() = default;
		bool operator==(const CQuadItem &) const = default;
		CQuadItem(float x, float y, float w, float h) :
			m_X(x), m_Y(y), m_Width(w), m_Height(h) {}
		CQuadItem(vec2 Position, vec2 Size) :
			m_X(Position.x), m_Y(Position.y), m_Width(Size.x), m_Height(Size.y) {}
	};
	virtual void QuadsDraw(CQuadItem *pArray, int Num) = 0;
	virtual void QuadsDrawTL(const CQuadItem *pArray, int Num) = 0;

	virtual void QuadsTex3DDrawTL(const CQuadItem *pArray, int Num) = 0;

	virtual int CreateQuadContainer(bool AutomaticUpload = true) = 0;
	virtual void QuadContainerChangeAutomaticUpload(int ContainerIndex, bool AutomaticUpload) = 0;
	virtual void QuadContainerUpload(int ContainerIndex) = 0;
	virtual int QuadContainerAddQuads(int ContainerIndex, const CQuadItem *pArray, int Num) = 0;
	virtual int QuadContainerAddQuads(int ContainerIndex, const CFreeformItem *pArray, int Num) = 0;
	virtual void QuadContainerReset(int ContainerIndex) = 0;
	virtual void DeleteQuadContainer(int &ContainerIndex) = 0;
	virtual void RenderQuadContainer(int ContainerIndex, int QuadDrawNum) = 0;
	virtual void RenderQuadContainer(int ContainerIndex, int QuadOffset, int QuadDrawNum, bool ChangeWrapMode = true) = 0;
	virtual void RenderQuadContainerEx(int ContainerIndex, int QuadOffset, int QuadDrawNum, float X, float Y, float ScaleX = 1.f, float ScaleY = 1.f) = 0;
	virtual void RenderQuadContainerAsSprite(int ContainerIndex, int QuadOffset, float X, float Y, float ScaleX = 1.f, float ScaleY = 1.f) = 0;

	struct SRenderSpriteInfo
	{
		vec2 m_Pos;
		float m_Scale;
		float m_Rotation;
	};

	// 连续相同的纹理和颜色只记一次。接收方按原顺序消费完整的段，返回已经提交的段数。
	struct SUnitSpriteRun
	{
		CTextureHandle m_Texture;
		GL_SColor m_Color;
		unsigned m_Count;
	};
	virtual size_t TryRenderUnitSprites(std::span<const SRenderSpriteInfo> Sprites, std::span<const SUnitSpriteRun> Runs) { return 0; }

	// 旋转、平移、缩放与独立颜色组成一个有序的实例，直接匹配 GPU 的两个 vec4。
	struct SColoredSprite
	{
		SRenderSpriteInfo m_Sprite;
		ColorRGBA m_Color;
	};
	static constexpr int MAX_COLORED_SPRITES = 256;
	virtual bool IsColoredSpriteBufferingEnabled() const { return false; }
	virtual void RenderQuadContainerAsColoredSprites(int ContainerIndex, int QuadOffset, int DrawCount, const SColoredSprite *pSprites) {}
	// 复用同一容器的几何，按给定顺序绘制不同贴图，不能按颜色或贴图重排。
	struct SSpriteLayer
	{
		CTextureHandle m_Texture;
		int m_QuadOffset;
		vec2 m_Position;
		vec2 m_Scale;
		ColorRGBA m_Color;
		float m_Rotation;
		bool m_InheritStyle = false;
	};
	// 图集矩形先确定尺寸再旋转，和容器中先旋转再做非等比缩放的精灵不同。
	struct SSpriteRect
	{
		CTextureHandle m_Texture;
		vec2 m_Position;
		vec2 m_Size;
		ColorRGBA m_Color;
		float m_Rotation;
		vec4 m_Uv = vec4(0.f, 0.f, 1.f, 1.f);
		bool m_TopLeft = false;
	};

	virtual void RenderSpriteRects(std::span<const SSpriteRect> Rects)
	{
		for(const auto &Rect : Rects)
		{
			TextureSet(Rect.m_Texture);
			QuadsBegin();
			QuadsSetRotation(Rect.m_Rotation);
			SetColor(Rect.m_Color);
			QuadsSetSubset(Rect.m_Uv.x, Rect.m_Uv.y, Rect.m_Uv.z, Rect.m_Uv.w);
			CQuadItem Item(Rect.m_Position, Rect.m_Size);
			if(Rect.m_TopLeft)
				QuadsDrawTL(&Item, 1);
			else
				QuadsDraw(&Item, 1);
			QuadsEnd();
		}
	}

	virtual void RenderSpriteLayers(int ContainerIndex, std::span<const SSpriteLayer> Layers)
	{
		for(const auto &Layer : Layers)
		{
			if(!Layer.m_InheritStyle)
			{
				QuadsSetRotation(Layer.m_Rotation);
				SetColor(Layer.m_Color);
			}
			TextureSet(Layer.m_Texture);
			RenderQuadContainerAsSprite(ContainerIndex, Layer.m_QuadOffset, Layer.m_Position.x, Layer.m_Position.y, Layer.m_Scale.x, Layer.m_Scale.y);
		}
	}
	virtual void RenderQuadContainerAsSpriteMultiple(int ContainerIndex, int QuadOffset, int DrawCount, SRenderSpriteInfo *pRenderInfo) = 0;

	virtual void QuadsDrawFreeform(const CFreeformItem *pArray, int Num) = 0;
	// 每组沿轮廓依次给出四个完整顶点。颜色和纹理坐标随顶点提交，保留当前绘制状态。
	using TQuadVertices = std::array<GL_SVertex, 4>;
	virtual void QuadsDrawVertices(std::span<const TQuadVertices> Quads) = 0;

	// 无贴图三角形在局部坐标中准备，提交时只做平移；批次内保留顶点与图层顺序。
	using TSolidTriangle = std::array<GL_SSolidVertex, 3>;
	struct SSolidTriangleList
	{
		std::span<const TSolidTriangle> m_Triangles;
		vec2 m_Origin;
	};
	virtual void TrianglesDrawSolid(std::span<const SSolidTriangleList> Lists) = 0;

	using TSolidQuad = std::array<GL_SSolidVertex, 4>;
	// 在无贴图的 QuadsBegin/End 内即时提交。旧设备和 HUD 测量沿用完整顶点。
	virtual void QuadsDrawSolid(std::span<const TSolidQuad> Quads)
	{
		std::array<TQuadVertices, 48> aExpanded;
		const vec2 aTex[] = {{0, 0}, {1, 0}, {0, 1}, {1, 1}};
		while(!Quads.empty())
		{
			const size_t Count = std::min(Quads.size(), aExpanded.size());
			for(size_t i = 0; i < Count; ++i)
				for(size_t j = 0; j < 4; ++j)
					aExpanded[i][j] = {Quads[i][j].m_Pos, aTex[j], Quads[i][j].m_Color};
			QuadsDrawVertices({aExpanded.data(), Count});
			Quads = Quads.subspan(Count);
		}
	}
	// 颜色按行给出，局部两条轴可独立缩放、旋转、翻转和错切。纹理及混合状态继承当前四边形批次。
	// 采样表只描述顶点取色。共享同一行或同一列时仍保留原网格、纹理坐标和三角形顺序。
	struct SMaterialSamples
	{
		enum class ELayout : unsigned char
		{
			GRID,
			COLUMNS,
			ROWS,
			SOLID,
		};
		unsigned m_Divisions = 0;
		std::span<const ColorRGBA> m_Colors;
		ELayout m_Layout = ELayout::GRID;

		static constexpr unsigned Count(unsigned N, ELayout Layout)
		{
			switch(Layout)
			{
			case ELayout::GRID: return (N + 1) * (N + 1);
			case ELayout::COLUMNS:
			case ELayout::ROWS: return N + 1;
			case ELayout::SOLID: return 1;
			}
			return 0;
		}

		const ColorRGBA &At(unsigned X, unsigned Y) const
		{
			switch(m_Layout)
			{
			case ELayout::GRID: return m_Colors[Y * (m_Divisions + 1) + X];
			case ELayout::COLUMNS: return m_Colors[X];
			case ELayout::ROWS: return m_Colors[Y];
			case ELayout::SOLID: return m_Colors[0];
			}
			return m_Colors[0];
		}
	};

	struct SMaterialGrid
	{
		static constexpr unsigned MAX_DIVISIONS = 16;
		vec2 m_Origin, m_X, m_Y;
		float m_Alpha;
		SMaterialSamples m_Samples;

		bool Valid() const
		{
			const unsigned N = m_Samples.m_Divisions;
			return N && N <= MAX_DIVISIONS && !m_Samples.m_Colors.empty() &&
			       m_Samples.m_Colors.size() == SMaterialSamples::Count(N, m_Samples.m_Layout);
		}
	};

	virtual void QuadsDrawMaterial(const SMaterialGrid &Grid)
	{
		if(!Grid.Valid())
			return;
		// 兼容后端保留同样的三角形对角线、逐顶点量化和透明顺序。相邻行共享顶点。
		const unsigned N = Grid.m_Samples.m_Divisions;
		std::array<TQuadVertices, SMaterialGrid::MAX_DIVISIONS> aRow;
		std::array<GL_SVertex, SMaterialGrid::MAX_DIVISIONS + 1> aaPoints[2];
		for(unsigned y = 0; y <= N; ++y)
		{
			auto &aCurrent = aaPoints[y % 2];
			for(unsigned x = 0; x <= N; ++x)
			{
				const vec2 Uv(static_cast<float>(x) / N, static_cast<float>(y) / N);
				const auto Color = Grid.m_Samples.At(x, y).WithMultipliedAlpha(Grid.m_Alpha);
				aCurrent[x] = {Grid.m_Origin + Grid.m_X * Uv.x + Grid.m_Y * Uv.y, {Uv.x, Uv.y}, NormalizeColor(Color)};
			}
			if(y)
			{
				const auto &aPrevious = aaPoints[(y - 1) % 2];
				for(unsigned x = 0; x < N; ++x)
					aRow[x] = {aPrevious[x], aPrevious[x + 1], aCurrent[x + 1], aCurrent[x]};
				QuadsDrawVertices({aRow.data(), N});
			}
		}
	}
	struct SMaterialTrail
	{
		vec2 m_Center, m_Size, m_Delta;
		float m_Angle, m_Rotation, m_Alpha, m_Weight;
		ColorRGBA m_Tint;
		unsigned m_Steps;
	};

	// 一个运动实例按远到近的顺序混合全部样本。负高度表示沿精灵局部纵轴翻转。
	virtual void QuadsDrawTrail(const SMaterialTrail &Trail)
	{
		DrawTrailSamples(Trail, false);
	}

protected:
	void DrawTrailSamples(const SMaterialTrail &Trail, bool DiscardTransparent)
	{
		if(!Trail.m_Steps)
			return;
		const auto Color = Trail.m_Tint.WithAlpha(1.f);
		const SMaterialSamples Tint{1, {&Color, 1}, SMaterialSamples::ELayout::SOLID};
		for(unsigned i = Trail.m_Steps; i > 0; --i)
		{
			const float T = static_cast<float>(i) / (static_cast<float>(Trail.m_Steps) + 1.f);
			const float Alpha = Trail.m_Tint.a * ((1.f - T) * Trail.m_Weight) * Trail.m_Alpha;
			// 采用即时顶点的量化结果。跳过零覆盖样本时保留原分母、位移和衰减。
			if(DiscardTransparent && NormalizeColor(Color.WithAlpha(Alpha)).a == 0)
				continue;
			const vec2 Center = Trail.m_Center - Trail.m_Delta * T;
			const vec2 Axis = direction(Trail.m_Angle - Trail.m_Rotation * T);
			const vec2 X = Axis * Trail.m_Size.x;
			const vec2 Y = vec2(-Axis.y, Axis.x) * Trail.m_Size.y;
			QuadsDrawMaterial({Center - (X + Y) * 0.5f, X, Y, Alpha, Tint});
		}
	}

public:
	virtual void QuadsText(float x, float y, float Size, const char *pText) = 0;

	// sprites
	enum
	{
		SPRITE_FLAG_FLIP_Y = 1,
		SPRITE_FLAG_FLIP_X = 2,
	};
	// 与即时绘制共用半像素收边和翻转规则。模板仅用于避免图形接口依赖生成的数据头。
	template<typename TSprite>
	static vec4 SpriteUv(const TSprite &Sprite, int Flags = 0)
	{
		const int GridX = Sprite.m_pSet->m_Gridx;
		const int GridY = Sprite.m_pSet->m_Gridy;
		const float Dx = 0.5f / (GridX * 32);
		const float Dy = 0.5f / (GridY * 32);
		vec4 Uv(Sprite.m_X / static_cast<float>(GridX) + Dx, Sprite.m_Y / static_cast<float>(GridY) + Dy,
			(Sprite.m_X + Sprite.m_W) / static_cast<float>(GridX) - Dx, (Sprite.m_Y + Sprite.m_H) / static_cast<float>(GridY) - Dy);
		if(Flags & SPRITE_FLAG_FLIP_X)
			std::swap(Uv.x, Uv.z);
		if(Flags & SPRITE_FLAG_FLIP_Y)
			std::swap(Uv.y, Uv.w);
		return Uv;
	}

	virtual void SelectSprite(int Id, int Flags = 0) = 0;
	virtual void SelectSprite7(int Id, int Flags = 0) = 0;

	virtual void GetSpriteScale(const CDataSprite *pSprite, float &ScaleX, float &ScaleY) const = 0;
	virtual void GetSpriteScale(int Id, float &ScaleX, float &ScaleY) const = 0;
	virtual void GetSpriteScaleImpl(int Width, int Height, float &ScaleX, float &ScaleY) const = 0;

	virtual void DrawSprite(float x, float y, float Size) = 0;
	virtual void DrawSprite(float x, float y, float ScaledWidth, float ScaledHeight) = 0;

	virtual int QuadContainerAddSprite(int QuadContainerIndex, float x, float y, float Size) = 0;
	virtual int QuadContainerAddSprite(int QuadContainerIndex, float Size) = 0;
	virtual int QuadContainerAddSprite(int QuadContainerIndex, float Width, float Height) = 0;
	virtual int QuadContainerAddSprite(int QuadContainerIndex, float X, float Y, float Width, float Height) = 0;

	enum
	{
		CORNER_NONE = 0,
		CORNER_TL = 1,
		CORNER_TR = 2,
		CORNER_BL = 4,
		CORNER_BR = 8,

		CORNER_T = CORNER_TL | CORNER_TR,
		CORNER_B = CORNER_BL | CORNER_BR,
		CORNER_R = CORNER_TR | CORNER_BR,
		CORNER_L = CORNER_TL | CORNER_BL,

		CORNER_ALL = CORNER_T | CORNER_B,
	};
	virtual void DrawRectExt(float x, float y, float w, float h, float r, int Corners) = 0;
	virtual void DrawRectExt4(float x, float y, float w, float h, ColorRGBA ColorTopLeft, ColorRGBA ColorTopRight, ColorRGBA ColorBottomLeft, ColorRGBA ColorBottomRight, float r, int Corners) = 0;
	virtual int CreateRectQuadContainer(float x, float y, float w, float h, float r, int Corners) = 0;
	virtual void DrawRect(float x, float y, float w, float h, ColorRGBA Color, int Corners, float Rounding) = 0;
	virtual void DrawRect4(float x, float y, float w, float h, ColorRGBA ColorTopLeft, ColorRGBA ColorTopRight, ColorRGBA ColorBottomLeft, ColorRGBA ColorBottomRight, int Corners, float Rounding) = 0;
	virtual void DrawCircle(float CenterX, float CenterY, float Radius, int Segments) = 0;

	/**
	 * @deprecated Use @link SetColor(ColorRGBA) @endlink instead of this function (avoid primitive obsession code smell).
	 */
	// QmClient：角点颜色提交单元。m_Index 为角点槽位（0=左上、1=右上、2=右下、3=左下）。
	struct CColorVertex
	{
		int m_Index;
		float m_R, m_G, m_B, m_A;
		CColorVertex() = default;
		CColorVertex(int i, float r, float g, float b, float a) :
			m_Index(i), m_R(r), m_G(g), m_B(b), m_A(a) {}
		CColorVertex(int i, ColorRGBA Color) :
			m_Index(i), m_R(Color.r), m_G(Color.g), m_B(Color.b), m_A(Color.a) {}
	};

	// 即时绘制和预先生成的顶点使用相同的取整规则。
	static constexpr GL_SColor NormalizeColor(ColorRGBA Color)
	{
		const auto Channel = [](float Value) {
			return static_cast<unsigned char>(std::clamp(Value, 0.0f, 1.0f) * 255.0f + 0.5f);
		};
		return {Channel(Color.r), Channel(Color.g), Channel(Color.b), Channel(Color.a)};
	}

	// QmClient：按 CColorVertex 的 m_Index 逐槽提交角点颜色，
	// 供需要在一次绘制里指定任意角点颜色的调用点使用；未指定的槽位保持原值。
	virtual void SetColorVertex(const CColorVertex *pArray, size_t Num) = 0;
	virtual void SetColor(float r, float g, float b, float a) = 0;
	virtual void SetColor(ColorRGBA Color) = 0;
	virtual void SetColor2(ColorRGBA First, ColorRGBA Second) = 0;
	virtual void SetColor4(ColorRGBA TopLeft, ColorRGBA TopRight, ColorRGBA BottomLeft, ColorRGBA BottomRight) = 0;
	virtual void ChangeColorOfQuadVertices(size_t QuadOffset, unsigned char r, unsigned char g, unsigned char b, unsigned char a) = 0;

	/**
	 * Reads the color at the specified position from the backbuffer once,
	 * after the next swap operation.
	 *
	 * @param Position The pixel position to read.
	 * @param pColor Pointer that will receive the read pixel color.
	 * The pointer must be valid until the next swap operation.
	 */
	virtual void ReadPixel(ivec2 Position, ColorRGBA *pColor) = 0;
	// 延迟取色只用于允许保留上次颜色的显示效果。返回零时使用原有的同步接口。
	virtual uint64_t RequestPixelSample(ivec2 Position) { return 0; }
	virtual bool ReadPixelSample(uint64_t Ticket, ColorRGBA &Color) const { return false; }
	// 回调同时给出落盘路径：界面用它显示「查看截图」，不靠猜文件名。
	using FScreenshotCallback = std::function<void(CImageInfo &&, const char *pPath)>;
	// 保存任务持有处理器的值快照；处理失败时不保存未按用户选择处理的图片。
	using FScreenshotProcessor = std::function<bool(CImageInfo &, std::string &)>;
	virtual void TakeScreenshot(const char *pFilename) = 0;
	virtual void TakeScreenshot(const char *pFilename, FScreenshotCallback pfnCallback, FScreenshotProcessor pfnProcessor = nullptr) = 0;
	// 把内存里的图像按 TakeScreenshot 的命名、目录与水印流程落盘（扩展名决定编码）。
	// 合影超采样静帧用：图像来自离屏渲染目标，而不是窗口帧缓冲。
	// 默认实现返回 false，表示后端不支持从外部图像落盘。
	// 虚函数的默认实现什么都不做，但后端实现要把回调 move 进保存任务，
	// 所以这里保持按值接收，调用方一次移动即可，改成引用反而多一次拷贝。
	virtual bool TakeScreenshotFromImage(CImageInfo &&Image, const char *pFilename, FScreenshotCallback pfnCallback, FScreenshotProcessor pfnProcessor = nullptr) // NOLINT(performance-unnecessary-value-param)
	{
		(void)Image;
		(void)pFilename;
		(void)pfnCallback;
		(void)pfnProcessor;
		return false;
	}
	virtual void TakeCustomScreenshot(const char *pFilename) = 0;

	// 合影超采样静帧：把接下来的这一帧整幅画面渲染到 Width×Height 的离屏目标，
	// 期间 ScreenWidth()/ScreenHeight() 报告该尺寸，于是几何、皮肤与文字都按目标
	// 尺寸重新光栅化（世界投影只由宽高比与相机缩放决定，取景不变）。
	// 必须在帧的绘制命令之前调用，并在同一帧的 EndOffscreenFrame 收尾。
	// 默认实现返回 false：后端不支持离屏帧时调用方退回窗口截图。
	virtual bool BeginOffscreenFrame(int Width, int Height)
	{
		(void)Width;
		(void)Height;
		return false;
	}
	// 结束离屏帧并把像素读回 Image。无论成功与否都会恢复窗口尺寸与渲染目标状态。
	virtual bool EndOffscreenFrame(CImageInfo &Image)
	{
		(void)Image;
		return false;
	}
	// 分块渲染的一帧：物理目标只有一块（TileWidth×TileHeight），但布局、文字与
	// 世界投影看到的逻辑屏幕是整幅 LogicalWidth×LogicalHeight（N 倍）。
	// 逻辑屏幕里 (TileOriginX, TileOriginY) 起的那一块落进这块物理目标，
	// 因此整幅图要靠 N×N 次这样的帧拼出来。
	//
	// 与 BeginOffscreenFrame 的区别只在"逻辑尺寸"与"物理尺寸"分家：
	// 前者两者相等（一次画完整幅），后者把整幅切块，从而绕开后端纹理上限，
	// 显存占用也从"整幅 N 倍"降到"一块窗口"。
	// 收尾同样用 EndOffscreenFrame（读回的是这一块）。
	//
	// 尚未完成的部分（调用方必须自己解决，否则四个块会各画一整幅）：
	//   1. 世界几何是"世界坐标 + 相机视图投影"直接画进目标的，改 MapScreen 只影响
	//      屏幕空间（UI/文字），所以必须按块驱动相机（qm_pose::TileView）。
	//   2. 文字按逻辑屏高度光栅化，与"物理块只有窗口大"之间存在换算关系，
	//      相机分块与文字 N 倍放大目前不能同时成立。
	// 本接口提供"逻辑/物理分家"这一层，TileOriginX/Y 目前只做边界校验。
	virtual bool BeginOffscreenTileFrame(int TileWidth, int TileHeight, int LogicalWidth, int LogicalHeight, int TileOriginX, int TileOriginY)
	{
		(void)TileWidth;
		(void)TileHeight;
		(void)LogicalWidth;
		(void)LogicalHeight;
		(void)TileOriginX;
		(void)TileOriginY;
		return false;
	}

	// 视频导出离屏帧：与静帧离屏同一思路，但目标跨帧复用（整段录制只建一次），
	// 且可选多采样（SampleCount > 1 时按 qm_video_fsaa 请求 MSAA，后端在结束时 resolve）。
	// 期间 ScreenWidth()/ScreenHeight() 报告目标尺寸，几何与文字按导出分辨率光栅化。
	// 必须在帧的绘制命令之前调用，同一帧用 EndVideoFrame 收尾；录制结束时调 StopVideoFrame。
	// 默认实现返回 false：后端不支持时调用方退回读窗口帧缓冲的旧路径。
	virtual bool BeginVideoFrame(int Width, int Height, int SampleCount)
	{
		(void)Width;
		(void)Height;
		(void)SampleCount;
		return false;
	}
	// 结束视频离屏帧：结束渲染目标（含 MSAA resolve）、恢复窗口尺寸、把成片按原始
	// 宽高比回绘到窗口（导出期间预览不冻结）。读回是 PBO 异步的：这里排队本帧 DMA；
	// 有完成信号的后端维持两笔在途并返回「上上帧」的像素（主线程与渲染线程按帧重叠），
	// 其余后端逐帧等待并返回「上一帧」。在途帧由 FlushVideoFrameReadbacks 收尾。
	// true 且图像为空表示正常预热；false 表示本帧申请或较早帧读回失败。
	virtual bool EndVideoFrame(CImageInfo &Image)
	{
		(void)Image;
		return false;
	}
	// 结算离屏视频的全部在途读回（录制收尾时调用）：按序把成功帧写入 pOutImages
	// （最多 MaxImages 帧），返回写入数；没有在途请求返回 0。失败返回 -1，
	// 调用方仍需释放输出数组中已转移的图像。
	virtual int FlushVideoFrameReadbacks(CImageInfo *pOutImages, int MaxImages)
	{
		(void)pOutImages;
		(void)MaxImages;
		return 0;
	}
	// 销毁复用的视频离屏目标；录制结束（或降级回窗口路径）时调用，可重复调用。
	virtual void StopVideoFrame() {}
	virtual int GetVideoModes(CVideoMode *pModes, int MaxModes, int Screen) = 0;
	// 显示模式枚举首次调用可能触发 SDL 的显示器初始化，必须在主线程且不能落在
	// 设置页渲染路径。启动阶段调用一次，后续 GetVideoModes 只读缓存。
	virtual void PrewarmVideoModes() {}
	virtual bool GetCurrentVideoMode(CVideoMode &CurMode, int Screen) = 0;
	// 世界绘制完成后，后端可以提前录制本帧已有的命令。只有 Swap 才呈现。
	virtual void SubmitWorldCommands() {}
	virtual void Swap(uint64_t ClientFrame = 0) = 0;
	virtual int GetNumScreens() const = 0;
	virtual const char *GetScreenName(int Screen) const = 0;

	// synchronization
	virtual void InsertSignal(class CSemaphore *pSemaphore) = 0;
	virtual bool IsIdle() const = 0;
	virtual void WaitForIdle() = 0;

	virtual void SetWindowGrab(bool Grab) = 0;
	virtual void NotifyWindow() = 0;

	// 仅在图形线程调用。读回成功时，回调输出 RGBA 像素、宽高和格式。
	virtual TGLBackendReadPresentedImageData &GetReadPresentedImageDataFuncUnsafe() = 0;

	virtual std::optional<SWarning> CurrentWarning() = 0;

	/**
	 * Type of a message box popup.
	 *
	 * @see CMessageBox
	 */
	enum class EMessageBoxType
	{
		ERROR,
		WARNING,
		INFO,
	};
	enum class EMessageBoxStyle
	{
		SYSTEM,
		QM_FESTIVE,
	};
	/**
	 * Description of a message box popup button.
	 *
	 * @see CMessageBox
	 */
	class CMessageBoxButton
	{
	public:
		/**
		 * The label of this button.
		 *
		 * @remark This needs to be short because some systems do not increase the button sizes.
		 */
		const char *m_pLabel = nullptr;
		/**
		 * Whether the enter key activates this button.
		 */
		bool m_Confirm = false;
		/**
		 * Whether the escape key activates this button.
		 *
		 * @remark Closing the popup with the window manager will also cause this button to be activated.
		 */
		bool m_Cancel = false;
	};
	/**
	 * Description of a message box popup.
	 *
	 * @see ShowMessageBox
	 */
	class CMessageBox
	{
	public:
		/**
		 * Title of the message box.
		 */
		const char *m_pTitle = nullptr;
		/**
		 * Main message of the message box.
		 */
		const char *m_pMessage = nullptr;
		/**
		 * Type of the message box.
		 */
		EMessageBoxType m_Type = EMessageBoxType::ERROR;
		/**
		 * Visual style of the message box. Unsupported styles fall back to the system style.
		 */
		EMessageBoxStyle m_Style = EMessageBoxStyle::SYSTEM;
		/**
		 * Buttons shown in the message box. At least one button is required.
		 * The buttons are laid out from left to right.
		 */
		std::vector<CMessageBoxButton> m_vButtons = {{.m_pLabel = "OK", .m_Confirm = true, .m_Cancel = true}};
	};
	/**
	 * Shows a modal message box with configuration title, message and buttons.
	 *
	 * @param MessageBox Description of the message box.
	 *
	 * @return Optional containing the index of the pressed button if the popup was shown successfully.
	 * @return Empty optional if the message box was not shown successfully.
	 *
	 * @remark Note that calling this function will destroy the current window,
	 *         so it only makes sense for fatal errors at the moment.
	 */
	virtual std::optional<int> ShowMessageBox(const CMessageBox &MessageBox) = 0;

	virtual bool IsBackendInitialized() = 0;

protected:
	CTextureHandle CreateTextureHandle(int Index, uint32_t Generation = 0)
	{
		CTextureHandle Tex;
		Tex.m_Id = Index;
		Tex.m_Generation = Generation;
		return Tex;
	}

	CRenderTargetHandle CreateRenderTargetHandle(int Index, uint32_t Generation = 0)
	{
		CRenderTargetHandle Target;
		Target.m_Id = Index;
		Target.m_Generation = Generation;
		return Target;
	}

	CRenderTargetReadbackHandle CreateRenderTargetReadbackHandle(int Index, uint32_t Generation)
	{
		CRenderTargetReadbackHandle Readback;
		Readback.m_Id = Index;
		Readback.m_Generation = Generation;
		return Readback;
	}

public:
	// TClient
	virtual void SetForcedAspect(bool Force) = 0;
	virtual void SetGameScreenAspectOverride(float Aspect) = 0;
};

class IEngineGraphics : public IGraphics
{
	MACRO_INTERFACE("enginegraphics")
public:
	virtual int Init() = 0;
	void Shutdown() override = 0;

	virtual void Minimize() = 0;
	// QmClient: 直接隐藏窗口（不经渲染线程），供退出清理前使用。
	virtual void HideWindow() = 0;
	// QmClient: 显示窗口。启动时窗口以隐藏状态创建，等第一帧真有内容
	// （加载界面 + 主题背景）present 之后再显示，避免启动先闪一帧纯黑。
	virtual void ShowWindow() = 0;

	virtual int WindowActive() = 0;
	virtual int WindowOpen() = 0;

	/**
	 * @return The id of the game window, or `0` if there is currently no window.
	 */
	virtual uint32_t GetWindowId() const = 0;
};

extern IEngineGraphics *CreateEngineGraphicsThreaded();

/**
 * This function should only be used when the graphics are not initialized or when @link IGraphics::ShowMessageBox @endlink failed.
 *
 * @see IGraphics::ShowMessageBox
 */
extern std::optional<int> ShowMessageBoxWithoutGraphics(const IGraphics::CMessageBox &MessageBox);

#endif
