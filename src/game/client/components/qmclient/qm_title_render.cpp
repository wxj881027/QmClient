// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include "qm_title_render.h"

#include "nameplate_text_cache.h"
#include "qm_title_badge.h"
#include "qmclient_utils.h"

#include <base/str.h>
#include <base/system.h>

#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <array>
#include <cmath>
#include <limits>
#include <new>
#include <stdexcept>

namespace
{
	// 同一个动画时刻，波浪只由字序决定，掠光还取决于字符总数。
	// 缓存覆盖常规头衔和两侧括号；更长的预览仍按原公式逐字计算。
	struct STitleMotion
	{
		static constexpr int MAX_CHARS = QM_TITLE_MAX_CODEPOINTS + 2;
		double m_Time = std::numeric_limits<double>::quiet_NaN();
		float m_ShimmerTime = 0.0f;
		int m_Waves = 0;
		std::array<float, MAX_CHARS> m_aWaves;
		std::array<bool, MAX_CHARS + 1> m_aReady{};
		std::array<std::array<float, MAX_CHARS>, MAX_CHARS + 1> m_aaLights;

		void Begin(double Time)
		{
			if(Time == m_Time)
				return;
			constexpr double PERIOD = 1.0 / 0.28;
			m_Time = Time;
			m_ShimmerTime = static_cast<float>(PERIOD - std::fmod(Time, PERIOD));
			m_Waves = 0;
			m_aReady.fill(false);
		}

		float Wave(int Index)
		{
			if(Index < m_Waves)
				return m_aWaves[Index];
			const float Offset = static_cast<float>(std::sin(pi * (m_Time * 1.4 + Index / 3.0)));
			if(Index == m_Waves && Index < MAX_CHARS)
				m_aWaves[m_Waves++] = Offset;
			return Offset;
		}

		const float *Lights(int CharCount)
		{
			if(CharCount > MAX_CHARS)
				return nullptr;
			auto &aLights = m_aaLights[CharCount];
			if(!m_aReady[CharCount])
			{
				for(int i = 0; i < CharCount; ++i)
					aLights[i] = Light(i, CharCount);
				m_aReady[CharCount] = true;
			}
			return aLights.data();
		}

		float Light(int Index, int CharCount) const
		{
			constexpr SQmTitleShimmer Shimmer{true, 28.0f, 0.44f, 0.38f};
			return QmTitleShimmerFactor(Shimmer, Index, CharCount, m_ShimmerTime);
		}
	};
}

void CQmTitleTextRun::Rebuild(const char *pText, const SQmTitleAppearance &Appearance)
{
	// 只在完整构建后发布缓存键。分配失败不允许旧标题命中被部分覆盖的数据。
	m_Text.clear();
	m_vEdges.clear();
	m_vEdges.reserve(QM_TITLE_MAX_CODEPOINTS + 3);
	m_vEdges.push_back({0, {}});
	const char *pNext = pText;
	while(*pNext && str_utf8_decode(&pNext) > 0)
		m_vEdges.push_back({static_cast<int>(pNext - pText), {}});
	const int CharCount = static_cast<int>(m_vEdges.size() - 1);
	if(!CharCount)
		return;
	static const std::array<const SQmTitleStyle *, 5> s_apStyles = {
		QmTitleStyleById("calamity_red"), QmTitleStyleById("crystyl_crusher"), QmTitleStyleById("burnished_auric"),
		QmTitleStyleById("turquoise"), QmTitleStyleById("endogenesis")};
	const auto Palette = QmTitleBadgePalette(Appearance);
	ColorRGBA First = Appearance.m_BackdropEnabled ? Palette.m_TextOnBgStart : Palette.m_TextNoBgStart;
	ColorRGBA Last = Appearance.m_BackdropEnabled ? Palette.m_TextOnBgEnd : Palette.m_TextNoBgEnd;
	switch(Appearance.m_TextColorMode)
	{
	case EQmTitleTextColorMode::FOLLOW_GRADIENT:
		break;
	case EQmTitleTextColorMode::FOLLOW_SOLID:
		First = Last = Appearance.m_BackdropEnabled ? First : Last;
		break;
	case EQmTitleTextColorMode::CLASSIC:
		if(Appearance.m_TextStyle >= 1 && Appearance.m_TextStyle <= static_cast<int>(s_apStyles.size()))
		{
			const SQmTitleStyle &Style = *s_apStyles[Appearance.m_TextStyle - 1];
			First = ColorRGBA(Style.m_pColors[0]);
			Last = ColorRGBA(Style.m_pColors[Style.m_ColorCount - 1]);
		}
		break;
	case EQmTitleTextColorMode::CUSTOM:
		First = Last = ColorRGBA(Appearance.m_TextColor);
		break;
	}

	for(int Index = 0; Index <= CharCount; ++Index)
	{
		const float T = static_cast<float>(Index) / CharCount;
		m_vEdges[Index].m_Color = ColorRGBA(mix(First.r, Last.r, T), mix(First.g, Last.g, T), mix(First.b, Last.b, T));
	}
	m_Appearance = Appearance;
	m_Text = pText;
}

void CQmTitleTextRun::Apply(CTextCursor &Cursor, const char *pText, const SQmTitleAppearance &Appearance, bool Wave, double Time)
{
	if(!pText || !pText[0])
	{
		m_Text.clear();
		m_vEdges.clear();
		m_Appearance = Appearance;
		return;
	}
	if(!Matches(pText, Appearance))
		Rebuild(pText, Appearance);
	if(m_vEdges.size() < 2)
		return;
	const int CharCount = static_cast<int>(m_vEdges.size() - 1);
	Cursor.m_vColorSplits.reserve(Cursor.m_vColorSplits.size() + CharCount);
	if(Wave)
		Cursor.m_vCharOffsets.reserve(Cursor.m_vCharOffsets.size() + CharCount);
	// 每字两侧使用同一掠光强度，字间仍保留原来的颜色分界。
	static thread_local STitleMotion s_Motion;
	if(Appearance.m_TextShimmer || Wave)
		s_Motion.Begin(Time);
	const float *pLights = Appearance.m_TextShimmer ? s_Motion.Lights(CharCount) : nullptr;
	const auto Lighten = [](ColorRGBA Color, float Amount) {
		return ColorRGBA(mix(Color.r, 1.0f, Amount), mix(Color.g, 1.0f, Amount), mix(Color.b, 1.0f, Amount));
	};
	for(int Index = 0; Index < CharCount; ++Index)
	{
		const auto &Left = m_vEdges[Index];
		const auto &Right = m_vEdges[Index + 1];
		const int Byte = Cursor.m_CharCount + Left.m_Byte;
		const float Light = !Appearance.m_TextShimmer ? 0.0f : pLights ? pLights[Index] : s_Motion.Light(Index, CharCount);
		Cursor.m_vColorSplits.emplace_back(Byte, Right.m_Byte - Left.m_Byte, Lighten(Left.m_Color, Light), Lighten(Right.m_Color, Light));
		if(Wave)
		{
			const float Offset = s_Motion.Wave(Index);
			Cursor.m_vCharOffsets.emplace_back(Byte, 0.0f, Offset * Cursor.m_FontSize * QM_TITLE_TEXT_WAVE_AMPLITUDE);
		}
	}
}

void QmPrepareTitleTextCursor(CTextCursor &Cursor, const char *pDisplayText, const SQmTitleAppearance &Appearance, bool Wave, double Time)
{
	CQmTitleTextRun().Apply(Cursor, pDisplayText, Appearance, Wave, Time);
}

CUIRect QmMeasureTitleText(ITextRender &TextRender, const char *pText, float FontSize)
{
	const CUiScopedTextRenderState State(TextRender);
	TextRender.SetRenderFlags(0);
	CTextCursor Cursor;
	Cursor.m_Flags = 0;
	Cursor.m_FontSize = FontSize;
	Cursor.m_CalculateVisualBoundingBox = true;
	TextRender.TextEx(&Cursor, pText);
	return QmTitleBadgeVisualBounds(Cursor);
}

void QmRenderTitleText(ITextRender &TextRender, const STextContainerIndex &Index, const CUIRect &Rect,
	const CUIRect &VisualBounds, const SQmTitleAppearance &Appearance, float Alpha)
{
	const float Opacity = QmTitleOpacity(Appearance, Alpha);
	if(!Index.Valid() || Opacity <= 0.0f)
		return;
	const vec2 Position = QmTitleBadgeTextPosition(Rect, VisualBounds, Appearance);
	ColorRGBA Outline = ui_token::color::COLOR_TRANSPARENT;
	if(!Appearance.m_BackdropEnabled)
		Outline = ColorRGBA(0.0f, 0.0f, 0.0f, 0.5f * Opacity);
	else if(Appearance.m_BackdropShape != EQmTitleBackdropShape::PILL)
		Outline = ColorRGBA(0x06080f).WithAlpha(0.62f * Opacity);
	TextRender.RenderTextContainer(Index, ui_token::color::NEUTRAL_WHITE.WithAlpha(Opacity), Outline, Position.x, Position.y);
}

void SQmTitleBadgePlacement::UpdateText(ITextRender &TextRender, const char *pText, bool Wave, double Time)
{
	if(!pText)
		pText = "";
	STextContainerLayout Layout = TextRender.GetTextContainerLayout();
	Layout.m_RenderFlags = 0;
	const int Frame = QmTitleTextFrame(m_Appearance, Wave, Time);
	if(m_TextContainerIndex.Valid() && m_LastFrame == Frame && m_LastWave == Wave && m_LastHeight == m_Rect.h &&
		m_LastLayout == Layout && m_TextRun.Matches(pText, m_Appearance) && (m_DisplayText.c_str() == pText || m_DisplayText == pText))
		return;
	m_LastFrame = -2;
	try
	{
		if(m_DisplayText.c_str() != pText && m_DisplayText != pText)
			m_DisplayText = pText;
		const CUiScopedTextRenderState State(TextRender);
		// 与聊天正文使用同一物理像素网格，避免小字号笔画落到相邻像素之间。
		TextRender.SetRenderFlags(Layout.m_RenderFlags);
		TextRender.TextColor(ui_token::color::NEUTRAL_WHITE);
		CQmNameplateStyledCursor Storage;
		CTextCursor &Cursor = Storage.Get();
		Cursor.m_FontSize = m_Appearance.m_BackdropEnabled ? QmTitleBadgeLabelFontSize(m_Rect.h) : m_Rect.h;
		Cursor.m_CalculateVisualBoundingBox = true;
		m_TextRun.Apply(Cursor, m_DisplayText.c_str(), m_Appearance, Wave, std::max(0, Frame) / static_cast<double>(QM_TITLE_TEXT_WAVE_FPS));
		TextRender.RecreateTextContainerSoft(m_TextContainerIndex, &Cursor, m_DisplayText.c_str());
		if(m_TextContainerIndex.Valid())
			TextRender.PublishTextContainer(m_TextContainerIndex);
		m_TextVisualBounds = QmTitleBadgeVisualBounds(Cursor);
		m_LastFrame = Frame;
		m_LastWave = Wave;
		m_LastHeight = m_Rect.h;
		m_LastLayout = Layout;
	}
	catch(const std::bad_alloc &)
	{
		TextRender.ReleaseTemporaryTextContainer(m_TextContainerIndex);
	}
	catch(const std::length_error &)
	{
		TextRender.ReleaseTemporaryTextContainer(m_TextContainerIndex);
	}
}

void SQmTitleBadgePlacement::DeleteText(ITextRender *pTextRender)
{
	pTextRender->DeleteTextContainer(m_TextContainerIndex);
}

SQmTitleRenderStyle QmTitleResolveRenderStyle(const char *pServerStyleId)
{
	// 本地兜底 id 只在 qm_title_style_enabled 打开时才参与，语义与设置页下拉框一致。
	return QmTitleResolveRenderStyle(pServerStyleId, g_Config.m_QmTitleStyleEnabled != 0, g_Config.m_QmTitleStyle);
}

SQmTitleRenderStyle QmTitleResolveRenderStyle(const char *pServerStyleId, const bool LocalStyleEnabled, const char *pLocalStyleId)
{
	SQmTitleRenderStyle Style;
	// 服务端分配的风格优先；未知 id 会被 QmTitleStyleById 拒绝（返回 nullptr）后回退到本地配置。
	if(pServerStyleId != nullptr && pServerStyleId[0] != '\0')
		Style.m_pStyle = QmTitleStyleById(pServerStyleId);
	if(Style.m_pStyle == nullptr && LocalStyleEnabled)
		Style.m_pStyle = QmTitleStyleById(pLocalStyleId);
	if(Style.m_pStyle == nullptr)
		return Style;

	// 配色优先级：本地配色档（单色/彩虹）压过风格自带颜色，风格只保留浮动/掠光/插值。
	// 「跟随服务器」档不覆盖，保持既有表现：服务端下发什么颜色就是什么颜色。
	Style.m_ColorOverride = g_Config.m_QmTitleColorMode == (int)EQmTitleColorMode::SINGLE ||
				g_Config.m_QmTitleColorMode == (int)EQmTitleColorMode::RAINBOW;

	// 服务端只下发风格 id，浮动与相位强度仍由本地配置决定。
	Style.m_Interpolation = EQmTitleInterpolation::Smooth;
	Style.m_Bob.m_Mode = (EQmTitleMotionMode)g_Config.m_QmTitleMotionMode;
	Style.m_Bob.m_Amplitude = (float)g_Config.m_QmTitleBobAmplitude;
	Style.m_Bob.m_WaveLength = (float)g_Config.m_QmTitleBobWavelength;
	Style.m_Bob.m_Speed = (float)g_Config.m_QmTitleBobSpeed / 100.0f;
	Style.m_Bob.m_QuantizeStep = g_Config.m_QmTitleBobPixelSnap != 0 ? 1.0f : 0.0f;
	Style.m_PhasePerPxOverride = (float)g_Config.m_QmTitlePhase / 1000.0f;
	return Style;
}

namespace
{
	float QmTitlePrefixWidth(ITextRender *pTextRender, const char *pText, int PrefixBytes, float FontSize, float LeftX, const CQmTitleTextMetrics *pMetrics)
	{
		if(pMetrics != nullptr)
			return pMetrics->PrefixWidth(PrefixBytes, LeftX);
		char aPrefix[QM_TITLE_TEXT_SIZE + 2];
		if(PrefixBytes >= (int)sizeof(aPrefix))
			return LeftX;
		mem_copy(aPrefix, pText, PrefixBytes);
		aPrefix[PrefixBytes] = '\0';
		return pTextRender->TextWidth(FontSize, aPrefix);
	}

	// 向白色插值：只动 RGB，透明度由调用方保持（名牌淡入淡出依赖它）。
	ColorRGBA QmTitleLighten(const ColorRGBA &Color, const float Amount)
	{
		return ColorRGBA(
			Color.r + (1.0f - Color.r) * Amount,
			Color.g + (1.0f - Color.g) * Amount,
			Color.b + (1.0f - Color.b) * Amount,
			Color.a);
	}
}

bool QmTitleRenderFillCursor(ITextRender *pTextRender, CTextCursor &Cursor, const char *pText, const float FontSize, const SQmTitleRenderStyle &Style, const float TimeSec, const float Alpha, const SQmTitleShimmer &Shimmer, const CQmTitleTextMetrics *pMetrics, const ColorRGBA &Color, const ColorRGBA &ColorEnd)
{
	if(pTextRender == nullptr || pText == nullptr || pText[0] == '\0' || Style.m_pStyle == nullptr)
		return false;

	const SQmTitleStyle &SourceStyle = *Style.m_pStyle;
	// 相位系数可被调用方覆盖：多数风格自带值为 0（整行同步变色），
	// 只有提高该值才能让短头衔也看出从左向右扫过的光带。
	SQmTitleStyle TitleStyle = SourceStyle;
	TitleStyle.m_PhasePerPx = QmTitleStyleEffectivePhasePerPx(SourceStyle, Style.m_PhasePerPxOverride);
	const bool UseBob = Style.m_Bob.m_Amplitude != 0.0f && Style.m_Bob.m_WaveLength > 0.0f;

	// 掠光按字符总数分配相位，因此这里按 UTF-8 字符计数（ByteIndex 仍按字节，与引擎语义一致）。
	const int CharCount = QmTitleShimmerUtf8CharCount(pText);

	// 色段与偏移都使用字节偏移作为字符序号，与引擎的 m_CharCount 语义（按字节累加）一致。
	const int BaseIndex = Cursor.m_CharCount;
	const char *pCurrent = pText;
	float PixelX = 0.0f;
	int CharIndex = 0;

	while(*pCurrent != '\0')
	{
		const char *pNext = pCurrent;
		if(str_utf8_decode(&pNext) <= 0)
			break;

		// 当前字符的左边缘等于它的前缀宽度，右边缘等于含入当前字符后的宽度。
		// 这与 Calamity 的 pos.X = MeasureString(已绘制前缀).X 语义一致，也保留了字形间距。
		const float LeftX = PixelX;
		const float RightX = QmTitlePrefixWidth(pTextRender, pText, (int)(pNext - pText), FontSize, LeftX, pMetrics);

		ColorRGBA LeftColor;
		ColorRGBA RightColor;
		if(Style.m_ColorOverride)
		{
			// 本地配色档优先：不采样风格颜色，直接用调用方给的颜色（单色为同一个色，彩虹为逐字符色）。
			LeftColor = Color.WithAlpha(Alpha);
			RightColor = ColorEnd.WithAlpha(Alpha);
		}
		else
		{
			LeftColor = QmTitleStyleSampleWithInterpolation(TitleStyle, TimeSec, LeftX, Style.m_Interpolation).WithAlpha(Alpha);
			RightColor = QmTitleStyleSampleWithInterpolation(TitleStyle, TimeSec, RightX, Style.m_Interpolation).WithAlpha(Alpha);
		}

		if(Shimmer.m_Enabled)
		{
			const float Factor = QmTitleShimmerFactor(Shimmer, CharIndex, CharCount, TimeSec);
			if(Factor > 0.0f)
			{
				// 只提亮 RGB，逐字符透明度（名牌淡入淡出）保持不变。
				LeftColor = QmTitleLighten(LeftColor, Factor);
				RightColor = QmTitleLighten(RightColor, Factor);
			}
		}

		const int ByteIndex = (int)(pCurrent - pText);
		Cursor.m_vColorSplits.emplace_back(BaseIndex + ByteIndex, (int)(pNext - pCurrent), LeftColor, RightColor);

		if(UseBob)
			Cursor.m_vCharOffsets.emplace_back(BaseIndex + ByteIndex, 0.0f, QmTitleStyleBobOffset(Style.m_Bob, TimeSec, LeftX), QmTitleStyleBobScale(Style.m_Bob, TimeSec, LeftX));

		PixelX = RightX;
		pCurrent = pNext;
		++CharIndex;
	}

	// 静态单色且不浮动时内容不随时间变化，调用方无需逐帧重建；
	// 掠光逐帧改变顶点色，必须逐帧重建。
	// 颜色被本地配色档接管时也不能按静态处理：彩虹档逐字符颜色依赖本函数生成的色段。
	return UseBob || Shimmer.m_Enabled || Style.m_ColorOverride || TitleStyle.m_Mode != EQmTitleStyleMode::Static;
}

void QmTitleRenderFillMotionOffsets(ITextRender *pTextRender, CTextCursor &Cursor, const char *pText, const float FontSize, const SQmTitleRenderStyle &Style, const float TimeSec, const SQmTitleShimmer &Shimmer, const CQmTitleTextMetrics *pMetrics)
{
	if(pTextRender == nullptr || pText == nullptr || pText[0] == '\0' || Style.m_pStyle == nullptr)
		return;
	if(Style.m_Bob.m_Amplitude == 0.0f || Style.m_Bob.m_WaveLength <= 0.0f)
		return;

	// 相位与 QmTitleRenderFillCursor 一致（按字符左边缘的累计像素宽度），
	// 否则同一风格在「颜色被本地配色档接管」与「用风格颜色」两种情况下波纹位置会不一致。
	const int BaseIndex = Cursor.m_CharCount;
	const char *pCurrent = pText;
	float PixelX = 0.0f;
	while(*pCurrent != '\0')
	{
		const char *pNext = pCurrent;
		if(str_utf8_decode(&pNext) <= 0)
			break;

		const float LeftX = PixelX;
		const float RightX = QmTitlePrefixWidth(pTextRender, pText, (int)(pNext - pText), FontSize, LeftX, pMetrics);

		Cursor.m_vCharOffsets.emplace_back(BaseIndex + (int)(pCurrent - pText), 0.0f, QmTitleStyleBobOffset(Style.m_Bob, TimeSec, LeftX), QmTitleStyleBobScale(Style.m_Bob, TimeSec, LeftX));
		PixelX = RightX;
		pCurrent = pNext;
	}
}
