#ifndef ENGINE_CLIENT_BACKEND_METAL_METAL_TYPES_H
#define ENGINE_CLIENT_BACKEND_METAL_METAL_TYPES_H

#if defined(__METAL_VERSION__)
using SMetalFloat4 = metal::float4;
using SMetalFloat4x4 = metal::float4x4;
#else
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>

enum class EMetalTextureFormat
{
	RGBA8,
	R8,
};

enum class EMetalBlendMode
{
	NONE,
	ALPHA,
	ADDITIVE,
};

enum class EMetalBlendFactor
{
	ZERO,
	ONE,
	SOURCE_ALPHA,
	ONE_MINUS_SOURCE_ALPHA,
};

struct SMetalBlendState
{
	bool m_Enabled = false;
	EMetalBlendFactor m_Source = EMetalBlendFactor::ONE;
	EMetalBlendFactor m_Destination = EMetalBlendFactor::ZERO;
};

inline SMetalBlendState MetalBlendState(EMetalBlendMode Mode)
{
	switch(Mode)
	{
	case EMetalBlendMode::NONE: return {};
	case EMetalBlendMode::ALPHA: return {true, EMetalBlendFactor::SOURCE_ALPHA, EMetalBlendFactor::ONE_MINUS_SOURCE_ALPHA};
	case EMetalBlendMode::ADDITIVE: return {true, EMetalBlendFactor::SOURCE_ALPHA, EMetalBlendFactor::ONE};
	}
	return {};
}

struct SMetalTextureLayout
{
	size_t m_BytesPerPixel = 0;
	size_t m_RowBytes = 0;
	size_t m_DataBytes = 0;
	size_t m_MipLevels = 0;
};

static constexpr size_t METAL_TEXTURE_ARRAY_LAYERS = 16 * 16;

inline size_t MetalTextureBytesPerPixel(EMetalTextureFormat Format)
{
	return Format == EMetalTextureFormat::R8 ? 1 : 4;
}

inline bool MetalCheckedMul(size_t A, size_t B, size_t &Result)
{
	if(A != 0 && B > std::numeric_limits<size_t>::max() / A)
	{
		Result = 0;
		return false;
	}
	Result = A * B;
	return true;
}

inline uint32_t MetalSelectSampleCount(uint32_t RequestedCount, bool Supports2, bool Supports4, bool Supports8)
{
	if(RequestedCount >= 8 && Supports8)
		return 8;
	if(RequestedCount >= 4 && Supports4)
		return 4;
	if(RequestedCount >= 2 && Supports2)
		return 2;
	return 0;
}

inline size_t MetalMipLevelCount(size_t Width, size_t Height, bool NoMipmaps)
{
	if(Width == 0 || Height == 0)
		return 0;
	if(NoMipmaps)
		return 1;

	size_t Levels = 1;
	for(size_t Size = Width > Height ? Width : Height; Size > 1; Size >>= 1)
		++Levels;
	return Levels;
}

inline bool MetalTextureLayout(size_t Width, size_t Height, EMetalTextureFormat Format, bool NoMipmaps, SMetalTextureLayout &Layout)
{
	Layout = {};
	if(Width == 0 || Height == 0)
		return false;

	Layout.m_BytesPerPixel = MetalTextureBytesPerPixel(Format);
	if(!MetalCheckedMul(Width, Layout.m_BytesPerPixel, Layout.m_RowBytes))
		return false;

	Layout.m_MipLevels = MetalMipLevelCount(Width, Height, NoMipmaps);
	if(Layout.m_MipLevels == 0)
		return false;

	for(size_t Mip = 0, MipWidth = Width, MipHeight = Height; Mip < Layout.m_MipLevels; ++Mip)
	{
		size_t RowBytes = 0;
		size_t LevelBytes = 0;
		if(!MetalCheckedMul(MipWidth, Layout.m_BytesPerPixel, RowBytes) || !MetalCheckedMul(RowBytes, MipHeight, LevelBytes) ||
			Layout.m_DataBytes > std::numeric_limits<size_t>::max() - LevelBytes)
		{
			Layout = {};
			return false;
		}
		Layout.m_DataBytes += LevelBytes;
		MipWidth = MipWidth > 1 ? MipWidth / 2 : 1;
		MipHeight = MipHeight > 1 ? MipHeight / 2 : 1;
	}
	return true;
}

inline bool MetalTextureArrayLayout(size_t SourceWidth, size_t SourceHeight, EMetalTextureFormat Format, bool NoMipmaps, size_t &LayerWidth, size_t &LayerHeight, SMetalTextureLayout &Layout)
{
	LayerWidth = 0;
	LayerHeight = 0;
	Layout = {};
	if(SourceWidth == 0 || SourceHeight == 0 || SourceWidth % 16 != 0 || SourceHeight % 16 != 0)
		return false;
	LayerWidth = SourceWidth / 16;
	LayerHeight = SourceHeight / 16;
	if(!MetalTextureLayout(LayerWidth, LayerHeight, Format, NoMipmaps, Layout) || Layout.m_DataBytes > std::numeric_limits<size_t>::max() / METAL_TEXTURE_ARRAY_LAYERS)
	{
		LayerWidth = 0;
		LayerHeight = 0;
		Layout = {};
		return false;
	}
	Layout.m_DataBytes *= METAL_TEXTURE_ARRAY_LAYERS;
	return true;
}

// 两种纹理都从原始二维像素读取。图集按 16×16 排列，每行可以直接写入最终上传页。
struct SMetalTextureUpload
{
	size_t m_RowBytes = 0;
	size_t m_SourcePitch = 0;
	size_t m_SourceBytes = 0;
	size_t m_RowPitch = 0;
	size_t m_LayerBytes = 0;
	size_t m_Bytes = 0;
	size_t m_Height = 0;
	size_t m_Layers = 0;

	size_t SourceOffset(size_t Layer) const
	{
		return (Layer / 16) * m_Height * m_SourcePitch + (Layer % 16) * m_RowBytes;
	}

	bool CanReadAtlas(size_t Pitch) const
	{
		return m_Layers == METAL_TEXTURE_ARRAY_LAYERS && m_RowBytes % 256 == 0 && Pitch == m_SourcePitch;
	}

	void Write(uint8_t *pDestination, const uint8_t *pSource) const
	{
		if(m_Layers == 1 && m_RowBytes == m_RowPitch)
		{
			std::memcpy(pDestination, pSource, m_Bytes);
			return;
		}
		for(size_t Layer = 0; Layer < m_Layers; ++Layer)
		{
			const uint8_t *pLayer = pSource + SourceOffset(Layer);
			uint8_t *pOut = pDestination + Layer * m_LayerBytes;
			for(size_t Row = 0; Row < m_Height; ++Row)
				std::memcpy(pOut + Row * m_RowPitch, pLayer + Row * m_SourcePitch, m_RowBytes);
		}
	}
};

inline bool MetalTextureUpload(size_t Width, size_t Height, EMetalTextureFormat Format, bool Array, SMetalTextureUpload &Result)
{
	Result = {};
	SMetalTextureUpload Layout;
	if(!Width || !Height || !MetalCheckedMul(Width, MetalTextureBytesPerPixel(Format), Layout.m_RowBytes) ||
		Layout.m_RowBytes > std::numeric_limits<size_t>::max() - 255)
		return false;
	Layout.m_Height = Height;
	Layout.m_Layers = Array ? METAL_TEXTURE_ARRAY_LAYERS : 1;
	Layout.m_RowPitch = (Layout.m_RowBytes + 255) & ~size_t(255);
	if(!MetalCheckedMul(Layout.m_RowPitch, Height, Layout.m_LayerBytes) ||
		!MetalCheckedMul(Layout.m_LayerBytes, Layout.m_Layers, Layout.m_Bytes) ||
		Layout.m_Bytes > static_cast<size_t>(std::numeric_limits<ptrdiff_t>::max()))
		return false;
	// 源行不带对齐填充。总量不超过上面已校验的上传内存。
	Layout.m_SourcePitch = Layout.m_RowBytes * (Array ? 16 : 1);
	Layout.m_SourceBytes = Layout.m_RowBytes * Height * Layout.m_Layers;
	Result = Layout;
	return true;
}

inline bool MetalValidateSubregion(size_t TextureWidth, size_t TextureHeight, size_t X, size_t Y, size_t Width, size_t Height)
{
	return Width > 0 && Height > 0 && X <= TextureWidth && Y <= TextureHeight && Width <= TextureWidth - X && Height <= TextureHeight - Y;
}

// 只在渲染线程创建和结算。帧槽会循环使用，只有代次相同的借用仍然有效。
struct SMetalBufferUsers
{
	uint8_t m_Mask = 0;

	template<typename TFrame, size_t Count>
	static SMetalBufferUsers Capture(const std::array<uint64_t, Count> &aUsed, const std::array<TFrame, Count> &aFrames)
	{
		static_assert(Count <= 8);
		SMetalBufferUsers Result;
		for(size_t Slot = 0; Slot < Count; ++Slot)
			if(aUsed[Slot] && aUsed[Slot] == aFrames[Slot].m_FrameId)
				Result.m_Mask |= static_cast<uint8_t>(1u << Slot);
		return Result;
	}

	explicit operator bool() const { return m_Mask != 0; }

	// 只在最后一个使用者完成时返回 true，重复结算不会再次交还缓冲。
	bool Retire(SMetalBufferUsers Finished)
	{
		if(!m_Mask)
			return false;
		m_Mask &= static_cast<uint8_t>(~Finished.m_Mask);
		return !m_Mask;
	}

	bool Retire(size_t Slot)
	{
		return Slot < 8 && Retire(SMetalBufferUsers{static_cast<uint8_t>(1u << Slot)});
	}
};

inline void MetalWriteSharedBuffer(uint8_t *pOut, const uint8_t *pPrevious, size_t Capacity, size_t Offset, const void *pData, size_t Size)
{
	// 共享顶点只由 CPU 写入。在途绘制仍读取旧版本，只复制本次未覆盖的前缀与后缀。
	if(pPrevious && Offset)
		std::memcpy(pOut, pPrevious, Offset);
	if(pData)
		std::memcpy(pOut + Offset, pData, Size);
	else
		std::memset(pOut + Offset, 0, Size);
	const size_t End = Offset + Size;
	if(pPrevious && End < Capacity)
		std::memcpy(pOut + End, pPrevious + End, Capacity - End);
}

struct SMetalBufferLayout
{
	size_t m_DataBytes = 0;
	bool m_OneTimeUse = false;
};

inline bool MetalBufferLayout(size_t DataBytes, bool OneTimeUse, SMetalBufferLayout &Layout)
{
	Layout = {};
	if(DataBytes == 0)
		return false;
	Layout.m_DataBytes = DataBytes;
	Layout.m_OneTimeUse = OneTimeUse;
	return true;
}

inline bool MetalValidateBufferRange(size_t BufferBytes, size_t Offset, size_t CopyBytes)
{
	return CopyBytes > 0 && Offset <= BufferBytes && CopyBytes <= BufferBytes - Offset;
}

enum : uint32_t
{
	METAL_GRAPHICS_TYPE_UNSIGNED_BYTE = 0x1401,
	METAL_GRAPHICS_TYPE_UNSIGNED_SHORT = 0x1403,
	METAL_GRAPHICS_TYPE_INT = 0x1404,
	METAL_GRAPHICS_TYPE_UNSIGNED_INT = 0x1405,
	METAL_GRAPHICS_TYPE_FLOAT = 0x1406,
};

struct SMetalVertexAttribute
{
	uint32_t m_DataTypeCount = 0;
	uint32_t m_Type = 0;
	bool m_Normalized = false;
	size_t m_Offset = 0;
	uint32_t m_FuncType = 0;
};

inline size_t MetalVertexDataTypeBytes(uint32_t Type)
{
	switch(Type)
	{
	case METAL_GRAPHICS_TYPE_UNSIGNED_BYTE: return 1;
	case METAL_GRAPHICS_TYPE_UNSIGNED_SHORT: return 2;
	case METAL_GRAPHICS_TYPE_INT:
	case METAL_GRAPHICS_TYPE_UNSIGNED_INT:
	case METAL_GRAPHICS_TYPE_FLOAT: return 4;
	}
	return 0;
}

inline bool MetalValidateVertexAttribute(int Stride, const SMetalVertexAttribute &Attribute)
{
	if(Stride <= 0 || Attribute.m_DataTypeCount == 0 || Attribute.m_FuncType > 1)
		return false;
	const size_t TypeBytes = MetalVertexDataTypeBytes(Attribute.m_Type);
	if(TypeBytes == 0 || Attribute.m_Offset > static_cast<size_t>(Stride))
		return false;
	return Attribute.m_DataTypeCount <= (static_cast<size_t>(Stride) - Attribute.m_Offset) / TypeBytes;
}

inline bool MetalVertexAttributeEquals(const SMetalVertexAttribute &Attribute, uint32_t DataTypeCount, uint32_t Type, bool Normalized, size_t Offset, uint32_t FuncType)
{
	return Attribute.m_DataTypeCount == DataTypeCount && Attribute.m_Type == Type && Attribute.m_Normalized == Normalized && Attribute.m_Offset == Offset && Attribute.m_FuncType == FuncType;
}

struct SMetalFloat4
{
	float m_v[4];
};

struct alignas(16) SMetalFloat4x4
{
	float m_v[16];
};
#endif

#if defined(__METAL_VERSION__)
struct SMetalUniforms
#else
struct alignas(16) SMetalUniforms
#endif
{
	SMetalFloat4x4 m_MVP;
	SMetalFloat4 m_Color;
	// x: UI 模糊最终合成到 8-bit 帧缓冲前的静态 IGN 抖动开关（0/1），其余绘制为 0。
	SMetalFloat4 m_Params;
};

#if defined(__METAL_VERSION__)
struct SMetalTextUniforms
#else
struct alignas(16) SMetalTextUniforms
#endif
{
	SMetalFloat4x4 m_MVP;
	SMetalFloat4 m_Color;
	SMetalFloat4 m_OutlineColor;
	SMetalFloat4 m_Params;
};

#if defined(__METAL_VERSION__)
struct SMetalTileUniforms
#else
struct alignas(16) SMetalTileUniforms
#endif
{
	SMetalFloat4x4 m_MVP;
	SMetalFloat4 m_Color;
	SMetalFloat4 m_Transform;
};

#if defined(__METAL_VERSION__)
struct SMetalQuadUniforms
#else
struct alignas(16) SMetalQuadUniforms
#endif
{
	SMetalFloat4x4 m_MVP;
	int m_QuadOffset;
	// 无贴图纯顶点色 Quad（主题天空渐变等）写入 8-bit 帧缓冲前的静态 IGN 抖动开关（0/1）。
	float m_Dither;
	int m_Padding[2];
};

// 位置和颜色与命令中 SQuadRenderInfo 的布局一致，紧随固定头按实例数量存储。
struct SMetalQuadInfo
{
	SMetalFloat4 m_Color;
	SMetalFloat4 m_OffsetsRotation;
};

#if defined(__METAL_VERSION__)
struct SMetalQuadContainerUniforms
#else
struct alignas(16) SMetalQuadContainerUniforms
#endif
{
	SMetalFloat4x4 m_MVP;
	SMetalFloat4 m_CenterRotation;
	SMetalFloat4 m_VertexColor;
};

#if defined(__METAL_VERSION__)
struct SMetalSpriteMultipleUniforms
#else
struct alignas(16) SMetalSpriteMultipleUniforms
#endif
{
	SMetalFloat4x4 m_MVP;
	SMetalFloat4 m_Center;
	SMetalFloat4 m_VertexColor;
};

#if defined(__METAL_VERSION__)
struct SMetalGaussianBlurUniforms
#else
struct alignas(16) SMetalGaussianBlurUniforms
#endif
{
	SMetalFloat4 m_TexelOffsetRadius;
	SMetalFloat4 m_Weights0;
	SMetalFloat4 m_Weights1;
	SMetalFloat4 m_Weights2;
};

#if !defined(__METAL_VERSION__)
// 所有离屏滤镜共用同一个满屏四边形和单位变换。Metal 的纹理首行位于上方，
// 顶点按原索引顺序布置，保持每层相同的取样方向，不反复翻转上下两行。
struct SMetalFilterPlane
{
	struct SVertex
	{
		float m_X, m_Y;
		float m_U, m_V;
		uint32_t m_Color = 0xffffffffu;
	};

	std::array<SVertex, 4> m_aVertices{{
		{-1.f, -1.f, 0.f, 1.f},
		{1.f, -1.f, 1.f, 1.f},
		{1.f, 1.f, 1.f, 0.f},
		{-1.f, 1.f, 0.f, 0.f},
	}};
	std::array<uint8_t, 256 - sizeof(m_aVertices)> m_aPadding{};
	SMetalUniforms m_Uniforms{
		{{1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f}},
		{{1.f, 1.f, 1.f, 1.f}},
		{}};
};
inline constexpr SMetalFilterPlane gs_MetalFilterPlane{};
static_assert(offsetof(SMetalFilterPlane, m_Uniforms) == 256);
static_assert(sizeof(SMetalFilterPlane::SVertex) == 20);

// 最后一项是滤镜遍数。逐向量填充，避免从第一个四元素数组跨成员写入。
inline SMetalGaussianBlurUniforms MetalFilterUniforms(float TexelX, float TexelY, int Radius, int Mode, int Pass, const std::array<float, 11> &Weights)
{
	return {{{TexelX, TexelY, static_cast<float>(Radius), static_cast<float>(Mode)}},
		{{Weights[0], Weights[1], Weights[2], Weights[3]}},
		{{Weights[4], Weights[5], Weights[6], Weights[7]}},
		{{Weights[8], Weights[9], Weights[10], static_cast<float>(Pass)}}};
}

// 常量和实例在同一页内连续分配。零长度和溢出均不能向帧分配器申请内存。
constexpr size_t MetalInstanceBytes(size_t Header, size_t Count, size_t Stride)
{
	if(!Count || !Stride || Count > (std::numeric_limits<size_t>::max() - Header) / Stride)
		return 0;
	return Header + Count * Stride;
}

constexpr size_t MetalQuadPacketBytes(size_t Count, bool Grouped)
{
	return MetalInstanceBytes(sizeof(SMetalQuadUniforms), Count && Grouped ? 1 : Count, sizeof(SMetalQuadInfo));
}

constexpr size_t MetalSpritePacketBytes(size_t Count, bool Colored)
{
	// 着色器用 32 位实例索引。独立颜色紧随各自的变换，普通实例只占一个向量。
	if(Count > std::numeric_limits<uint32_t>::max() / (Colored ? 2u : 1u))
		return 0;
	return MetalInstanceBytes(sizeof(SMetalSpriteMultipleUniforms), Count, (Colored ? 2u : 1u) * sizeof(SMetalFloat4));
}

struct SMetalStreamLayout
{
	size_t m_Uniform;
	size_t m_Params;
	size_t m_Bytes;
};

// 顶点和两段参数需要在同一页中，保持绑定偏移的 256 字节对齐。
inline bool MetalStreamLayout(size_t VertexBytes, size_t ParamBytes, SMetalStreamLayout &Out)
{
	constexpr size_t Mask = 255;
	constexpr size_t Limit = std::numeric_limits<size_t>::max();
	constexpr size_t ParamStart = (sizeof(SMetalUniforms) + Mask) & ~Mask;
	if(VertexBytes > Limit - Mask)
		return false;
	const size_t Uniform = (VertexBytes + Mask) & ~Mask;
	const size_t Header = ParamBytes ? ParamStart : sizeof(SMetalUniforms);
	if(Uniform > Limit - Header || ParamBytes > Limit - Header - Uniform)
		return false;
	Out = {Uniform, ParamBytes ? Uniform + Header : 0, Uniform + Header + ParamBytes};
	return true;
}

static_assert(alignof(SMetalUniforms) == 16);
static_assert(sizeof(SMetalFloat4x4) == 64);
static_assert(sizeof(SMetalFloat4) == 16);
static_assert(sizeof(SMetalUniforms) == 96);
static_assert(offsetof(SMetalUniforms, m_MVP) == 0);
static_assert(offsetof(SMetalUniforms, m_Color) == 64);
static_assert(offsetof(SMetalUniforms, m_Params) == 80);
static_assert(alignof(SMetalTextUniforms) == 16);
static_assert(sizeof(SMetalTextUniforms) == 112);
static_assert(offsetof(SMetalTextUniforms, m_OutlineColor) == 80);
static_assert(offsetof(SMetalTextUniforms, m_Params) == 96);
static_assert(sizeof(SMetalTileUniforms) == 96);
static_assert(offsetof(SMetalTileUniforms, m_Transform) == 80);
static_assert(sizeof(SMetalQuadUniforms) == 80);
static_assert(offsetof(SMetalQuadUniforms, m_QuadOffset) == 64);
static_assert(offsetof(SMetalQuadUniforms, m_Dither) == 68);
static_assert(sizeof(SMetalQuadInfo) == 32 && offsetof(SMetalQuadInfo, m_OffsetsRotation) == 16);
static_assert(sizeof(SMetalQuadContainerUniforms) == 96);
static_assert(sizeof(SMetalSpriteMultipleUniforms) == 96);
static_assert(sizeof(SMetalGaussianBlurUniforms) == 64);
static_assert(offsetof(SMetalGaussianBlurUniforms, m_TexelOffsetRadius) == 0);
static_assert(offsetof(SMetalGaussianBlurUniforms, m_Weights0) == 16);
#endif

#endif
