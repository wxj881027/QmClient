#include "material.h"

#include <algorithm>
#include <cmath>

namespace material
{
	static ColorRGBA Ramp(ColorRGBA A, ColorRGBA B, float T)
	{
		T = T * T * (3 - 2 * T);
		auto Channel = [T](float X, float Y) { return std::sqrt(mix(X * X, Y * Y, T)); };
		return ColorRGBA(Channel(A.r, B.r), Channel(A.g, B.g), Channel(A.b, B.b), 1);
	}

	void CColorProgram::CompileCoordinates(SMapping Mapping)
	{
		// 只在遮罩或方向变化时分析实际采样值。角度接近整周也不能用误差阈值合并。
		const unsigned N = Mapping.m_Divisions;
		const unsigned Side = N + 1;
		const vec2 Axis = direction(Mapping.m_Angle);
		bool SameRows = true;
		bool SameColumns = true;
		m_vCoordinates.resize(Side * Side);
		for(unsigned y = 0; y <= N; ++y)
		{
			for(unsigned x = 0; x <= N; ++x)
			{
				const vec2 P = (vec2(static_cast<float>(x) / N, static_cast<float>(y) / N) - vec2(0.5f, 0.5f)) * Mapping.m_Extent;
				const float T = Mapping.m_Radial ? (std::atan2(P.y, P.x) - Mapping.m_Angle) / (2 * pi) : dot(Axis, P) + 0.25f;
				m_vCoordinates[y * Side + x] = T;
				SameRows &= T == m_vCoordinates[x];
				SameColumns &= T == m_vCoordinates[y * Side];
			}
		}
		using ELayout = TSamples::ELayout;
		if(SameRows)
			m_Layout = SameColumns ? ELayout::SOLID : ELayout::COLUMNS;
		else if(SameColumns)
		{
			m_Layout = ELayout::ROWS;
			for(unsigned y = 1; y <= N; ++y)
				m_vCoordinates[y] = m_vCoordinates[y * Side];
		}
		else
			m_Layout = ELayout::GRID;
		const unsigned Count = TSamples::Count(N, m_Layout);
		m_vCoordinates.resize(Count);
		m_vColors.resize(Count);
	}

	TSamples CColorProgram::Evaluate(SMapping Mapping, SBrush Brush, std::span<const ColorRGBA> Palette, float Offset)
	{
		const unsigned N = Mapping.m_Divisions;
		if(!N || N > IGraphics::SMaterialGrid::MAX_DIVISIONS ||
			!std::isfinite(Mapping.m_Angle) || !std::isfinite(Mapping.m_Extent.x) || !std::isfinite(Mapping.m_Extent.y) || !std::isfinite(Offset))
			return {};
		if(Brush.m_Source == EColorSource::SOLID && !Brush.m_Highlight)
		{
			Mapping = {N, vec2(0, 0), 0.f, false};
			Offset = 0.f;
		}
		if(Brush.m_Source != EColorSource::GRADIENT)
			Brush.m_Secondary = 0;
		if(Brush.m_Source == EColorSource::PALETTE || Brush.m_Source == EColorSource::HUE)
			Brush.m_Primary = 0;
		if(Brush.m_Source != EColorSource::PALETTE)
			Palette = {};
		else if(Palette.empty())
			return {};

		const bool NewMapping = m_Mapping != Mapping;
		if(!NewMapping && m_Brush == Brush && m_Offset == Offset &&
			std::equal(m_vPalette.begin(), m_vPalette.end(), Palette.begin(), Palette.end()))
			return {N, m_vColors, m_Layout};

		// 重新分配中断后不能把旧参数和已改变的网格误判为命中。
		m_Mapping.m_Divisions = 0;
		if(NewMapping)
			CompileCoordinates(Mapping);

		if(!Palette.empty())
			m_vPalette.assign(Palette.begin(), Palette.end());
		else
			m_vPalette.clear();
		m_Mapping = Mapping;
		m_Brush = Brush;
		m_Offset = Offset;
		const ColorRGBA A = color_cast<ColorRGBA>(ColorHSLA(Brush.m_Primary));
		const ColorRGBA B = color_cast<ColorRGBA>(ColorHSLA(Brush.m_Secondary));
		for(size_t i = 0; i < m_vCoordinates.size(); ++i)
		{
			float T = m_vCoordinates[i] - Offset;
			T -= std::floor(T);
			ColorRGBA C = A;
			switch(Brush.m_Source)
			{
			case EColorSource::SOLID: break;
			case EColorSource::GRADIENT:
				C = Ramp(A, B, 1 - std::abs(2 * T - 1));
				break;
			case EColorSource::HUE:
				C = color_cast<ColorRGBA>(ColorHSVA(T, 0.88f, 1.0f));
				break;
			case EColorSource::PALETTE:
			{
				const float Index = std::isfinite(T) ? T * static_cast<float>(Palette.size()) : 0.f;
				const size_t I = static_cast<size_t>(Index) % Palette.size();
				C = Ramp(Palette[I], Palette[(I + 1) % Palette.size()], Index - std::floor(Index));
				break;
			}
			}
			if(Brush.m_Highlight)
			{
				const float Band = std::max(0.0f, 1 - std::abs(T - 0.5f) * 6);
				C = Ramp(C, ColorRGBA(1, 1, 1, 1), Band * 0.72f);
				C.a = 0.78f + 0.22f * Band;
			}
			m_vColors[i] = C;
		}
		return {N, m_vColors, m_Layout};
	}

	static ColorRGBA ExpandColor(GL_SColor C)
	{
		return ColorRGBA(C.r / 255.f, C.g / 255.f, C.b / 255.f, C.a / 255.f);
	}

	static bool SameTexture(IGraphics::CTextureHandle A, IGraphics::CTextureHandle B)
	{
		return A.Id() == B.Id() && A.Generation() == B.Generation();
	}

	void CUnitSpriteStream::Add(IGraphics &Graphics, int UnitContainer, IGraphics::CTextureHandle Texture, const IGraphics::SRenderSpriteInfo &Sprite, ColorRGBA Color)
	{
		if(m_Count == m_aSprites.size())
			Flush(Graphics, UnitContainer);
		const GL_SColor Tint = IGraphics::NormalizeColor(Color);
		if(!m_NumRuns || !SameTexture(m_aRuns[m_NumRuns - 1].m_Texture, Texture) || m_aRuns[m_NumRuns - 1].m_Color != Tint)
			m_aRuns[m_NumRuns++] = {Texture, Tint, 0};
		++m_aRuns[m_NumRuns - 1].m_Count;
		m_aSprites[m_Count++] = Sprite;
	}

	// 老设备仍可一次提交同一贴图的多种颜色，只有在回退时才展开颜色。
	static void SubmitColored(IGraphics &Graphics, int UnitContainer, std::span<const IGraphics::SRenderSpriteInfo> Sprites, std::span<const IGraphics::SUnitSpriteRun> Runs)
	{
		IGraphics::SColoredSprite aColored[IGraphics::MAX_COLORED_SPRITES];
		unsigned Count = 0;
		for(const auto &Run : Runs)
		{
			const auto Tint = ExpandColor(Run.m_Color);
			for(unsigned i = 0; i < Run.m_Count; ++i)
			{
				aColored[Count] = {Sprites[Count], Tint};
				++Count;
			}
		}
		Graphics.RenderQuadContainerAsColoredSprites(UnitContainer, 0, static_cast<int>(Count), aColored);
	}

	void CUnitSpriteStream::Flush(IGraphics &Graphics, int UnitContainer)
	{
		auto Sprites = std::span(m_aSprites).first(m_Count);
		auto Runs = std::span(m_aRuns).first(m_NumRuns);
		Reset();
		while(!Runs.empty())
		{
			// 单色长段不拆成小批。异色或多纹理时先尝试按设备上限直接写入材质命令。
			size_t Consumed = Runs.size() > 1 ? Graphics.TryRenderUnitSprites(Sprites, Runs) : 0;
			unsigned Count = 0;
			if(Consumed)
			{
				for(const auto &Run : Runs.first(Consumed))
					Count += Run.m_Count;
			}
			else
			{
				const auto &First = Runs.front();
				Consumed = 1;
				Count = First.m_Count;
				if(Runs.size() > 1 && Graphics.IsColoredSpriteBufferingEnabled())
				{
					while(Consumed < Runs.size() && SameTexture(First.m_Texture, Runs[Consumed].m_Texture) &&
						Count + Runs[Consumed].m_Count <= IGraphics::MAX_COLORED_SPRITES)
						Count += Runs[Consumed++].m_Count;
				}
				Graphics.TextureSet(First.m_Texture);
				Graphics.SetColor(ExpandColor(Runs[Consumed - 1].m_Color));
				if(Consumed == 1)
					Graphics.RenderQuadContainerAsSpriteMultiple(UnitContainer, 0, static_cast<int>(Count), Sprites.data());
				else
					SubmitColored(Graphics, UnitContainer, Sprites.first(Count), Runs.first(Consumed));
			}
			Sprites = Sprites.subspan(Count);
			Runs = Runs.subspan(Consumed);
		}
	}

	CBatch::~CBatch()
	{
		if(m_Texture.IsValid())
			m_Graphics.QuadsEnd();
	}

	bool CBatch::Bind(const SSurface &Surface)
	{
		if(!Surface.m_Texture.IsValid() || Surface.m_Texture.IsNullTexture())
			return false;
		if(!SameTexture(m_Texture, Surface.m_Texture))
		{
			if(m_Texture.IsValid())
				m_Graphics.QuadsEnd();
			m_Texture = Surface.m_Texture;
			m_Graphics.TextureSet(m_Texture);
			m_Graphics.QuadsBegin();
		}
		return true;
	}

	void CBatch::DrawTrail(const SSurface &Surface, const IGraphics::SMaterialTrail &Trail)
	{
		if(Bind(Surface))
			m_Graphics.QuadsDrawTrail(Trail);
	}

	void CBatch::Draw(const SSurface &Surface, const SPose &Pose, TSamples Samples)
	{
		if(Samples.m_Colors.empty() || !Bind(Surface))
			return;
		const vec2 Size = Pose.m_Size * Surface.m_Extent;
		const vec2 Axis = direction(Pose.m_Angle);
		const vec2 X = Axis * Size.x;
		const vec2 Y = vec2(-Axis.y, Axis.x) * (Pose.m_Flip ? -Size.y : Size.y);
		m_Graphics.QuadsDrawMaterial({Pose.m_Center - (X + Y) * 0.5f, X, Y, Pose.m_Alpha, Samples});
	}

	void CBatch::Draw(const SSurface &Surface, const SPose &Pose, ColorRGBA Color)
	{
		Draw(Surface, Pose, TSamples{1, {&Color, 1}, TSamples::ELayout::SOLID});
	}

	bool SFillPass::Draw(CBatch &Batch, SPose Pose) const
	{
		if(m_Samples.m_Colors.empty() || Pose.m_Size.x <= 0 || Pose.m_Size.y <= 0 || Pose.m_Alpha <= 0)
			return false;
		Pose.m_Alpha *= m_Opacity;
		Batch.Draw(m_Surface, Pose, m_Samples);
		return true;
	}

	void STrailPass::Draw(CBatch &Batch, const SPose &Pose, vec2 Delta, float Rotation, ColorRGBA Tint) const
	{
		if(!m_Steps || Pose.m_Size.x <= 0 || Pose.m_Size.y <= 0 || Pose.m_Alpha <= 0)
			return;
		const float Size = std::max(Pose.m_Size.x, Pose.m_Size.y);
		const float Travel = length(Delta);
		const float Limit = 1.5f * Size;
		if(Travel > Limit)
			Delta *= Limit / Travel;
		Rotation = std::clamp(Rotation, -1.3f, 1.3f);
		const float Amount = std::min(1.0f, (Travel / Size + std::abs(Rotation) * 0.5f) * 5.0f);
		if(Amount < 0.025f)
			return;
		if(m_Override)
			Tint = *m_Override;
		const float Weight = Amount * m_Strength * 0.0145f / m_Steps;
		vec2 Dimensions = Pose.m_Size * m_Surface.m_Extent;
		if(Pose.m_Flip)
			Dimensions.y = -Dimensions.y;
		Batch.DrawTrail(m_Surface, {Pose.m_Center, Dimensions, Delta, Pose.m_Angle, Rotation, Pose.m_Alpha, Weight, Tint, m_Steps});
	}
}
