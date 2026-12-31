#ifndef ENGINE_CLIENT_TEXT_GEOMETRY_H
#define ENGINE_CLIENT_TEXT_GEOMETRY_H

#include <engine/graphics.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <span>
#include <vector>

// 使用与后端一致的局部投影。必须先按目标像素对齐偏移，再分别平移两端。
// 保留靠近裁剪平面的图元，避免大地图坐标、投影舍入和亚像素边缘被误删。
class CTextViewport
{
	vec2 m_Min{};
	vec2 m_Max{};
	bool m_Enabled = false;

public:
	CTextViewport() = default;
	explicit CTextViewport(const CScreenRect &Local)
	{
		const vec2 Size = Local.Size();
		if(!(Size.x >= 1.f && Size.y >= 1.f && std::isfinite(Size.x) && std::isfinite(Size.y)))
			return;
		const auto Margin = [](float Begin, float End, float Extent) {
			return Extent / 4096.f + (std::abs(Begin) + std::abs(End)) * (32.f * std::numeric_limits<float>::epsilon());
		};
		const vec2 Guard(Margin(Local.m_TopLeft.x, Local.m_BottomRight.x, Size.x), Margin(Local.m_TopLeft.y, Local.m_BottomRight.y, Size.y));
		m_Min = Local.m_TopLeft - Guard;
		m_Max = Local.m_BottomRight + Guard;
		m_Enabled = std::isfinite(Guard.x) && std::isfinite(Guard.y);
	}

	bool Outside(vec2 Min, vec2 Max) const
	{
		return m_Enabled && (Max.x < m_Min.x || Min.x > m_Max.x || Max.y < m_Min.y || Min.y > m_Max.y);
	}

	// 静态字形和渐变格只做平移或围绕中心缩放，两个对角顶点足以确定范围。
	bool OutsideQuad(const STextCharQuad &Quad) const
	{
		const auto &A = Quad.m_aVertices[3];
		const auto &B = Quad.m_aVertices[1];
		if(!std::isfinite(A.m_X) || !std::isfinite(A.m_Y) || !std::isfinite(B.m_X) || !std::isfinite(B.m_Y))
			return false;
		return Outside({std::min(A.m_X, B.m_X), std::min(A.m_Y, B.m_Y)}, {std::max(A.m_X, B.m_X), std::max(A.m_Y, B.m_Y)});
	}

	// 渐变两条轴从 3 号角到 1 号角。按原公式还原最后一个网格点，
	// 取色仍由调用方使用原布局坐标，仅绘制位置减去逐字抬升量。
	bool SkipGrid(const STextCharQuad &Glyph, float Lift) const
	{
		if(!m_Enabled)
			return false;
		const auto &Begin = Glyph.m_aVertices[3];
		const auto &End = Glyph.m_aVertices[1];
		const vec2 A(Begin.m_X, Begin.m_Y - Lift);
		const vec2 B(Begin.m_X + (End.m_X - Begin.m_X), Begin.m_Y + (End.m_Y - Begin.m_Y) - Lift);
		if(!std::isfinite(A.x) || !std::isfinite(A.y) || !std::isfinite(B.x) || !std::isfinite(B.y))
			return false;
		return A.x == B.x || A.y == B.y ||
		       Outside({std::min(A.x, B.x), std::min(A.y, B.y)}, {std::max(A.x, B.x), std::max(A.y, B.y)});
	}
};

// 仅缓存实际顶点覆盖的局部范围，不缓存某个视图的可见性。
// 字形带有图集描边和留白，逐字动画还可超出排版矩形。
class CTextGeometry
{
	vec2 m_Min{};
	vec2 m_Max{};
	bool m_BoundsReady = false;
	enum class EUpdate
	{
		CURRENT,
		ON_DRAW,
		EXPLICIT,
	};
	EUpdate m_Update = EUpdate::CURRENT;
	bool m_MayContainPoints = false;
	size_t m_ResidentQuads = 0;

	void Measure()
	{
		const auto &First = m_vCharacterQuads.front().m_aVertices[0];
		m_Min = m_Max = vec2(First.m_X, First.m_Y);
		for(const auto &Quad : m_vCharacterQuads)
			for(const auto &Vertex : Quad.m_aVertices)
			{
				if(!std::isfinite(Vertex.m_X) || !std::isfinite(Vertex.m_Y))
				{
					constexpr float Inf = std::numeric_limits<float>::infinity();
					m_Min = {-Inf, -Inf};
					m_Max = {Inf, Inf};
					return;
				}
				m_Min.x = std::min(m_Min.x, Vertex.m_X);
				m_Min.y = std::min(m_Min.y, Vertex.m_Y);
				m_Max.x = std::max(m_Max.x, Vertex.m_X);
				m_Max.y = std::max(m_Max.y, Vertex.m_Y);
			}
	}

public:
	int m_QuadBufferObjectIndex = -1;
	int m_QuadBufferContainerIndex = -1;
	int m_SelectionQuadContainerIndex = -1;
	std::vector<STextCharQuad> m_vCharacterQuads;

	void Clear()
	{
		m_vCharacterQuads.clear();
		m_BoundsReady = m_MayContainPoints = false;
		m_Update = EUpdate::CURRENT;
		if(m_QuadBufferContainerIndex == -1)
			m_ResidentQuads = 0;
	}

	// 软重建和分段追加只标记旧缓冲。首次可见提交前再用最终内容覆盖。
	void BeginAppend(bool AutoUpload)
	{
		m_BoundsReady = false;
		if(m_QuadBufferObjectIndex != -1)
			m_Update = AutoUpload ? EUpdate::ON_DRAW : EUpdate::EXPLICIT;
	}

	bool NeedsUpload() const { return m_QuadBufferContainerIndex == -1 || m_Update == EUpdate::ON_DRAW; }
	void Uploaded(size_t Count)
	{
		m_ResidentQuads = Count;
		m_Update = EUpdate::CURRENT;
	}
	size_t ResidentQuads() const { return m_ResidentQuads; }

	STextCharQuad &AppendGlyph(float Width, float Height)
	{
		m_BoundsReady = false;
		m_MayContainPoints |= Width == 0.f && Height == 0.f;
		return m_vCharacterQuads.emplace_back();
	}

	// 空字形仍参与排版、扫光定位和 HUD 测量。只在送往显卡的副本上去掉四角重合的点。
	// 小块工作区随渲染器复用，长文本直接借用原数组，不在上传热路径分配内存。
	std::span<STextCharQuad> UploadData(std::span<STextCharQuad> Scratch)
	{
		std::span<STextCharQuad> Source = m_vCharacterQuads;
		if(!m_MayContainPoints || Source.size() < 2 || Source.size() > Scratch.size())
			return Source;
		size_t Count = 0;
		for(const auto &Quad : Source)
		{
			const auto &V = Quad.m_aVertices;
			if(V[0].m_X == V[1].m_X && V[0].m_Y == V[1].m_Y &&
				V[0].m_X == V[2].m_X && V[0].m_Y == V[2].m_Y &&
				V[0].m_X == V[3].m_X && V[0].m_Y == V[3].m_Y &&
				std::isfinite(V[0].m_X) && std::isfinite(V[0].m_Y))
				continue;
			Scratch[Count++] = Quad;
		}
		// 全为空格时保留单个退化记录，沿用原有非空缓冲的生命周期。
		return Count ? Scratch.first(Count) : Source.first(1);
	}

	bool Upload(IGraphics &Graphics, SBufferContainerInfo &Layout, std::span<STextCharQuad> Scratch, bool Temporary)
	{
		if(m_vCharacterQuads.empty())
			return false;
		// 一次性文字不为去掉空字形再复制整行。持久缓冲的压紧结果供正文和各层描边共享。
		const auto Data = Temporary ? std::span(m_vCharacterQuads) : UploadData(Scratch);
		const int Flags = Temporary ? IGraphics::EBufferObjectCreateFlags::BUFFER_OBJECT_CREATE_FLAGS_ONE_TIME_USE_BIT : 0;
		if(m_QuadBufferObjectIndex == -1)
		{
			m_QuadBufferObjectIndex = Graphics.CreateBufferObject(Data.size_bytes(), Data.data(), Flags);
			if(m_QuadBufferObjectIndex == -1)
				return false;
		}
		else
			Graphics.RecreateBufferObject(m_QuadBufferObjectIndex, Data.size_bytes(), Data.data(), Flags);

		if(m_QuadBufferContainerIndex == -1)
		{
			Layout.m_VertBufferBindingIndex = m_QuadBufferObjectIndex;
			m_QuadBufferContainerIndex = Graphics.CreateBufferContainer(&Layout);
			if(m_QuadBufferContainerIndex == -1)
				return false;
		}
		Graphics.IndicesNumRequiredNotify(Data.size() * 6);
		Uploaded(Data.size());
		return true;
	}

	template<typename TUpload>
	void RenderBuffered(IGraphics &Graphics, bool TryStream, int Dimension, IGraphics::CTextureHandle Fill, IGraphics::CTextureHandle Outline,
		const ColorRGBA &TextColor, const ColorRGBA &OutlineColor, TUpload UploadMissing)
	{
		if(m_vCharacterQuads.empty())
			return;
		if(TryStream && m_QuadBufferContainerIndex == -1 &&
			Graphics.RenderTextStream(m_vCharacterQuads, Dimension, Fill, Outline, TextColor, OutlineColor))
			return;
		if(NeedsUpload())
			UploadMissing();
		if(!NeedsUpload() && m_ResidentQuads)
			Graphics.RenderText(m_QuadBufferContainerIndex, m_ResidentQuads, Dimension, Fill, Outline, TextColor, OutlineColor);
	}

	bool Outside(const CScreenRect &Local)
	{
		// 手动上传前，处理器正在构造的新正文可能与显卡里的旧正文完全不同。
		if(m_SelectionQuadContainerIndex != -1 || m_Update == EUpdate::EXPLICIT || m_vCharacterQuads.empty())
			return false;
		// 常见的整行可见路径只检查首顶点，避免为一次性文字额外遍历整个网格。
		const auto &First = m_vCharacterQuads.front().m_aVertices[0];
		if(Local.Inside(vec2(First.m_X, First.m_Y)))
			return false;
		if(!m_BoundsReady)
		{
			Measure();
			m_BoundsReady = true;
		}
		return CTextViewport(Local).Outside(m_Min, m_Max);
	}

	// 正文完全在屏外时，仍逐层保留能伸进画面的辉光和描边。允许原地压紧，
	// 同色和重复偏移也必须按原顺序保存，不能改变透明混合次数。
	std::span<IGraphics::STextOutlineLayer> KeepVisible(const CScreenRect &Screen, std::span<IGraphics::STextOutlineLayer> Layers)
	{
		size_t Count = 0;
		for(const auto &Layer : Layers)
		{
			const CScreenRect Local(Screen.m_TopLeft - Layer.m_Offset, Screen.m_BottomRight - Layer.m_Offset);
			if(!Outside(Local))
				Layers[Count++] = Layer;
		}
		return Layers.first(Count);
	}
};

#endif
