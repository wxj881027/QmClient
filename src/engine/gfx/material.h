#ifndef ENGINE_GFX_MATERIAL_H
#define ENGINE_GFX_MATERIAL_H

#include <engine/graphics.h>

#include <array>
#include <optional>
#include <span>
#include <vector>

namespace material
{
	struct SSurface
	{
		IGraphics::CTextureHandle m_Texture;
		vec2 m_Extent = vec2(1, 1);

		bool Valid(IGraphics &Graphics) const
		{
			return m_Texture.IsValid() && !m_Texture.IsNullTexture() && Graphics.IsTextureHandleAllocated(m_Texture);
		}
	};

	// 一张遮罩只对应一种形状。颜色、位置和时间由绘制时的参数提供，不进入纹理键。
	// 持有者在设备销毁前 Clear，设备已重建时直接丢弃旧记录。
	template<typename TKey>
	class CMaskCache
	{
		TKey m_Key{};
		SSurface m_Surface;
		IGraphics::CTextureHandle m_Retired;

		void ReleaseRetired(IGraphics &Graphics)
		{
			if(m_Retired.IsValid() && Graphics.IsTextureHandleAllocated(m_Retired))
				Graphics.UnloadTexture(&m_Retired);
			m_Retired.Invalidate();
		}

	public:
		const SSurface &Surface() const { return m_Surface; }
		bool Ready(IGraphics &Graphics, const TKey &Key) const { return m_Key == Key && m_Surface.Valid(Graphics); }

		void Clear(IGraphics &Graphics)
		{
			ReleaseRetired(Graphics);
			if(m_Surface.Valid(Graphics))
				Graphics.UnloadTexture(&m_Surface.m_Texture);
			m_Surface = {};
		}

		template<typename TBuild>
		bool Prepare(IGraphics &Graphics, const TKey &Key, TBuild &&Build)
		{
			if(m_Retired.IsValid())
				ReleaseRetired(Graphics);
			if(Ready(Graphics, Key))
				return true;
			// 上传成功后才替换。失败时保留上一种形状，不能拿它画当前请求。
			const SSurface Candidate = Build();
			if(!Candidate.Valid(Graphics))
				return false;
			// 先登记新的所有权。若设备在卸载时抛异常，下一次访问仍能找回两个句柄。
			m_Retired = m_Surface.m_Texture;
			m_Surface = Candidate;
			m_Key = Key;
			ReleaseRetired(Graphics);
			return true;
		}
	};

	struct SPose
	{
		vec2 m_Center, m_Size;
		float m_Angle, m_Alpha;
		bool m_Flip = false;
	};

	// 形状由遮罩决定，着色与流光可以独立组合，曝光残影与当前图层按调用顺序混合。
	enum class EColorSource
	{
		SOLID,
		GRADIENT,
		HUE,
		PALETTE,
	};

	struct SBrush
	{
		EColorSource m_Source;
		unsigned m_Primary, m_Secondary;
		bool m_Highlight;
		bool operator==(const SBrush &) const = default;
	};

	struct SMapping
	{
		unsigned m_Divisions;
		vec2 m_Extent;
		float m_Angle;
		bool m_Radial;
		bool operator==(const SMapping &) const = default;
	};

	using TSamples = IGraphics::SMaterialSamples;

	class CColorProgram
	{
		TSamples::ELayout m_Layout = TSamples::ELayout::GRID;
		void CompileCoordinates(SMapping Mapping);
		SMapping m_Mapping{};
		SBrush m_Brush{};
		float m_Offset = 0;
		std::vector<float> m_vCoordinates;
		std::vector<ColorRGBA> m_vPalette;
		std::vector<ColorRGBA> m_vColors;

	public:
		// 编译不随时间变化的采样坐标，只有实际使用的调色输入变化时才重算颜色。
		TSamples Evaluate(SMapping Mapping, SBrush Brush, std::span<const ColorRGBA> Palette, float Offset);
	};

	// 正方形精灵完整覆盖贴图，先绕中心旋转，再按实例缩放。单色段只上传几何。
	class CUnitSpriteStream
	{
		std::array<IGraphics::SRenderSpriteInfo, gs_GraphicsMaxParticlesRenderCount> m_aSprites;
		std::array<IGraphics::SUnitSpriteRun, gs_GraphicsMaxParticlesRenderCount> m_aRuns;
		unsigned m_Count = 0;
		unsigned m_NumRuns = 0;

	public:
		void Reset() { m_Count = m_NumRuns = 0; }
		void Add(IGraphics &Graphics, int UnitContainer, IGraphics::CTextureHandle Texture, const IGraphics::SRenderSpriteInfo &Sprite, ColorRGBA Color);
		void Flush(IGraphics &Graphics, int UnitContainer);
	};

	// 保留半透明图层生成顺序。相邻同混合模式只记录一个结束位置，不在每个面片里重复存状态。
	class CSolidMesh
	{
		struct SRun
		{
			size_t m_End;
			bool m_Additive;
		};
		std::vector<IGraphics::TSolidQuad> m_vQuads;
		std::vector<SRun> m_vRuns;

	public:
		void clear()
		{
			m_vQuads.clear();
			m_vRuns.clear();
		}

		size_t Size() const { return m_vQuads.size(); }

		void Add(const IGraphics::TSolidQuad &Quad, bool Additive)
		{
			if(m_vRuns.empty() || m_vRuns.back().m_Additive != Additive)
				m_vRuns.push_back({m_vQuads.size(), Additive});
			m_vQuads.push_back(Quad);
			m_vRuns.back().m_End = m_vQuads.size();
		}

		void Draw(IGraphics &Graphics) const
		{
			Graphics.TextureClear();
			Graphics.BlendNormal();
			size_t First = 0;
			for(const auto &Run : m_vRuns)
			{
				if(Run.m_Additive)
					Graphics.BlendAdditive();
				else if(First)
					Graphics.BlendNormal();
				Graphics.QuadsBegin();
				Graphics.QuadsDrawSolid({m_vQuads.data() + First, Run.m_End - First});
				Graphics.QuadsEnd();
				First = Run.m_End;
			}
			Graphics.SetColor(1, 1, 1, 1);
			Graphics.QuadsSetRotation(0);
			Graphics.QuadsSetSubset(0, 0, 1, 1);
			Graphics.BlendNormal();
		}
	};

	class CBatch
	{
		IGraphics &m_Graphics;
		IGraphics::CTextureHandle m_Texture;

		bool Bind(const SSurface &Surface);

	public:
		explicit CBatch(IGraphics &Graphics) : m_Graphics(Graphics) {}
		CBatch(const CBatch &) = delete;
		CBatch &operator=(const CBatch &) = delete;
		~CBatch();

		void Draw(const SSurface &Surface, const SPose &Pose, TSamples Samples);
		void Draw(const SSurface &Surface, const SPose &Pose, ColorRGBA Color);
		void DrawTrail(const SSurface &Surface, const IGraphics::SMaterialTrail &Trail);
	};

	// 在一批实例内复用已求值的材质。颜色借用到对应程序下一次求值或遮罩源销毁为止。
	struct SFillPass
	{
		SSurface m_Surface;
		TSamples m_Samples;
		float m_Opacity = 1.f;

		bool Draw(CBatch &Batch, SPose Pose) const;
	};

	struct STrailPass
	{
		SSurface m_Surface;
		unsigned m_Steps = 0;
		float m_Strength = 0;
		std::optional<ColorRGBA> m_Override;

		void Draw(CBatch &Batch, const SPose &Pose, vec2 Delta, float Rotation, ColorRGBA Tint) const;
	};
}

#endif
