#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_QM_TEXT_EFFECT_RENDER_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_QM_TEXT_EFFECT_RENDER_H

#include <game/client/components/nameplate_text_effects.h>
#include <game/client/render.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>

// 布局只依赖有效半径和原有绘制预算。颜色、动画、容器位置与屏幕对齐留给本次绘制。
class CQmTextOutlineLayout
{
	struct SPass
	{
		unsigned m_End;
		float m_Attenuation;
	};

	static constexpr unsigned MAX_LAYERS =
		QM_NAMEPLATE_EFFECT_GLOW_MAX_PASSES * QM_NAMEPLATE_EFFECT_GLOW_DRAWS_PER_PASS +
		QM_NAMEPLATE_EFFECT_BORDER_MAX_PASSES * QM_NAMEPLATE_EFFECT_BORDER_DRAWS_PER_PASS;
	static_assert(MAX_LAYERS <= IGraphics::MAX_TEXT_OUTLINES);
	std::array<vec2, MAX_LAYERS> m_aOffsets;
	std::array<SPass, QM_NAMEPLATE_EFFECT_GLOW_MAX_PASSES + QM_NAMEPLATE_EFFECT_BORDER_MAX_PASSES> m_aPasses;
	float m_BorderRange = 0.f;
	float m_GlowRange = 0.f;
	int m_MaxDraws = QM_TEXT_EFFECT_DRAWS_UNLIMITED;
	int m_GlowPasses = 0;
	int m_Count = 0;

public:
	bool Prepare(float BorderRange, float GlowRange, int MaxDraws)
	{
		if(m_BorderRange == BorderRange && m_GlowRange == GlowRange && m_MaxDraws == MaxDraws)
			return false;
		m_BorderRange = BorderRange;
		m_GlowRange = GlowRange;
		m_MaxDraws = MaxDraws;
		const int BorderPasses = BorderRange > 0.f ? std::clamp(round_to_int(BorderRange), 1, QM_NAMEPLATE_EFFECT_BORDER_MAX_PASSES) : 0;
		const int GlowPasses = GlowRange > 0.f ? std::clamp(round_to_int(GlowRange), 1, QM_NAMEPLATE_EFFECT_GLOW_MAX_PASSES) : 0;
		const auto Passes = QmNameplateEffectResolvePasses(MaxDraws, BorderPasses, GlowPasses);
		// 辉光只用前四个方向。每圈半径与衰减仍以未裁剪圈数为分母。
		static constexpr vec2 s_aDirections[] = {
			vec2(1.f, 0.f), vec2(-1.f, 0.f), vec2(0.f, 1.f), vec2(0.f, -1.f),
			vec2(0.70710677f, 0.70710677f), vec2(-0.70710677f, 0.70710677f),
			vec2(0.70710677f, -0.70710677f), vec2(-0.70710677f, -0.70710677f)};
		static_assert(std::size(s_aDirections) == QM_NAMEPLATE_EFFECT_BORDER_DRAWS_PER_PASS);
		static_assert(QM_NAMEPLATE_EFFECT_GLOW_DRAWS_PER_PASS <= QM_NAMEPLATE_EFFECT_BORDER_DRAWS_PER_PASS);
		m_Count = 0;
		m_GlowPasses = Passes.m_GlowPasses;
		unsigned Layer = 0;
		const auto AddPass = [&](int Directions, float Radius, float Attenuation) {
			for(int i = 0; i < Directions; ++i)
				m_aOffsets[Layer++] = vec2(s_aDirections[i].x * Radius, s_aDirections[i].y * Radius);
			m_aPasses[m_Count++] = {Layer, Attenuation};
		};
		for(int Pass = 0; Pass < Passes.m_GlowPasses; ++Pass)
			AddPass(QM_NAMEPLATE_EFFECT_GLOW_DRAWS_PER_PASS, GlowRange * (float)(Pass + 1) / (float)GlowPasses, 1.f - (float)Pass / (float)(GlowPasses + 1));
		if(BorderRange > 1.f)
		{
			for(int Pass = 0; Pass < Passes.m_BorderPasses; ++Pass)
				AddPass(QM_NAMEPLATE_EFFECT_BORDER_DRAWS_PER_PASS, (float)(Pass + 1), 1.f - (float)Pass / (float)(BorderPasses + 1));
		}
		return true;
	}

	unsigned Place(float X, float Y, const ColorRGBA &Glow, const ColorRGBA &Border, IGraphics::STextOutlineLayer (&aLayers)[IGraphics::MAX_TEXT_OUTLINES]) const
	{
		unsigned Layer = 0;
		for(int Pass = 0; Pass < m_Count; ++Pass)
		{
			const auto &Ring = m_aPasses[Pass];
			const auto Color = (Pass < m_GlowPasses ? Glow : Border).WithMultipliedAlpha(Ring.m_Attenuation);
			for(; Layer < Ring.m_End; ++Layer)
				aLayers[Layer] = {vec2(X + m_aOffsets[Layer].x, Y + m_aOffsets[Layer].y), Color};
		}
		return Layer;
	}
};

// 同步借用文字接口与句柄；世界歌词和通用渲染入口共用同一份特效绘制。
inline void QmRenderTextContainerWithEffects(ITextRender &TextRender, const STextContainerIndex &TextContainerIndex, const SQmTextEffectRenderStyle &Style, float X, float Y)
{
	if(!TextContainerIndex.Valid())
		return;

	const float Alpha = std::clamp(Style.m_TextColor.a, 0.0f, 1.0f);
	if(Alpha <= 0.0f)
		return;

	const bool BorderEnabled = (Style.m_Effects & QM_TEXT_EFFECT_BORDER) != 0 && Style.m_BorderColor.a > 0.0f && Style.m_BorderRange > 0.0f;
	const bool GlowEnabled = (Style.m_Effects & QM_TEXT_EFFECT_GLOW) != 0 && Style.m_GlowColor.a > 0.0f && Style.m_GlowRange > 0.0f;
	const bool RainbowEnabled = (Style.m_Effects & QM_TEXT_EFFECT_RAINBOW) != 0;
	const ColorRGBA OutlineColor = (BorderEnabled ? Style.m_BorderColor : Style.m_OutlineColor).WithMultipliedAlpha(Alpha);
	ColorRGBA TextColor = Style.m_TextColor;
	if(RainbowEnabled)
	{
		const float Hue = std::fmod(Style.m_Time * 0.15f, 1.0f);
		TextColor = color_cast<ColorRGBA>(ColorHSLA(Hue, 0.7f, 0.65f, Alpha));
	}

	if(GlowEnabled || (BorderEnabled && Style.m_BorderRange > 1.f))
	{
		// 相同样式可在不同文字容器之间复用。只向渲染接口借出本次调用的栈上数据。
		static thread_local CQmTextOutlineLayout s_Layout;
		s_Layout.Prepare(BorderEnabled ? Style.m_BorderRange : 0.f, GlowEnabled ? Style.m_GlowRange : 0.f, Style.m_MaxEffectDraws);
		IGraphics::STextOutlineLayer aLayers[IGraphics::MAX_TEXT_OUTLINES];
		const unsigned Count = s_Layout.Place(X, Y, Style.m_GlowColor.WithMultipliedAlpha(Alpha), OutlineColor, aLayers);
		if(Count)
		{
			TextRender.RenderTextLayersInPlace(TextContainerIndex, {aLayers, Count}, {{X, Y}, TextColor, OutlineColor});
			return;
		}
	}

	TextRender.RenderTextContainer(TextContainerIndex, TextColor, OutlineColor, X, Y);
}

#endif
