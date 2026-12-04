#include "QmFinishSummary.h"

#include "QmColorGradient.h"
#include "QmFinishSummaryMotion.h"
#include "QmPieMenuRender.h"
#include "UiTextRenderState.h"
#include "UiTokens.h"

#include <base/color.h>
#include <base/str.h>
#include <base/time.h>

#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/animstate.h>
#include <game/client/components/qmclient/finish_summary_data.h>
#include <game/client/render.h>
#include <game/localization.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <string>

namespace
{
	using namespace QmFinishSummary;
	using namespace qm_finish_summary;

	struct SScopedPixelClip
	{
		IGraphics &m_Graphics;
		bool m_Enabled = false;

		SScopedPixelClip(IGraphics &Graphics, const CUIRect &Rect) :
			m_Graphics(Graphics)
		{
			float X0, Y0, X1, Y1;
			Graphics.GetScreen(&X0, &Y0, &X1, &Y1);
			const float SpanW = X1 - X0;
			const float SpanH = Y1 - Y0;
			if(SpanW <= 0.0001f || SpanH <= 0.0001f || Graphics.ScreenWidth() <= 0 || Graphics.ScreenHeight() <= 0)
				return;
			const float ScaleX = static_cast<float>(Graphics.ScreenWidth()) / SpanW;
			const float ScaleY = static_cast<float>(Graphics.ScreenHeight()) / SpanH;
			const int PxX = static_cast<int>(std::floor((Rect.x - X0) * ScaleX));
			const int PxY = static_cast<int>(std::floor((Rect.y - Y0) * ScaleY));
			const int PxW = std::max(1, static_cast<int>(std::ceil(Rect.w * ScaleX)));
			const int PxH = std::max(1, static_cast<int>(std::ceil(Rect.h * ScaleY)));
			m_Graphics.ClipEnable(PxX, PxY, PxW, PxH);
			m_Enabled = true;
		}

		~SScopedPixelClip()
		{
			if(m_Enabled)
				m_Graphics.ClipDisable();
		}
	};

	class CTextPainter
	{
		IGraphics &m_Graphics;
		ITextRender &m_TextRender;
		CRenderTools &m_RenderTools;
		const CUIRect *m_pTextScreen;
		CUIRect m_TargetScreen;

		void MapTextScreen() const
		{
			if(m_pTextScreen)
				m_Graphics.MapScreen(m_pTextScreen->x, m_pTextScreen->y, m_pTextScreen->x + m_pTextScreen->w, m_pTextScreen->y + m_pTextScreen->h);
		}

		void RestoreTargetScreen() const
		{
			if(m_pTextScreen)
				m_Graphics.MapScreen(m_TargetScreen.x, m_TargetScreen.y, m_TargetScreen.x + m_TargetScreen.w, m_TargetScreen.y + m_TargetScreen.h);
		}

	public:
		CTextPainter(IGraphics &Graphics, ITextRender &TextRender, CRenderTools &RenderTools, const CUIRect *pTextScreen) :
			m_Graphics(Graphics), m_TextRender(TextRender), m_RenderTools(RenderTools), m_pTextScreen(pTextScreen)
		{
			float Right, Bottom;
			Graphics.GetScreen(&m_TargetScreen.x, &m_TargetScreen.y, &Right, &Bottom);
			m_TargetScreen.w = Right - m_TargetScreen.x;
			m_TargetScreen.h = Bottom - m_TargetScreen.y;
		}

		float Width(float FontSize, const char *pText) const
		{
			MapTextScreen();
			const float Width = m_TextRender.TextWidth(FontSize, pText);
			RestoreTargetScreen();
			return Width;
		}

		float Label(const CUIRect &Rect, float FontSize, const char *pText, const ColorRGBA &Color, float Alignment = 0.0f,
			int MaxLines = 1, const SQmColorGradient *pGradient = nullptr, const CUIRect *pGradientBounds = nullptr, const ColorRGBA *pGlow = nullptr, bool FitWidth = false) const
		{
			if(Rect.w <= 0.0f || Rect.h <= 0.0f || Color.a <= 0.001f || !pText || pText[0] == '\0')
				return 0.0f;
			const float NaturalWidth = Width(FontSize, pText);
			const float TextWidth = std::min(Rect.w, NaturalWidth);
			if(FitWidth && NaturalWidth > Rect.w)
				FontSize *= Rect.w / NaturalWidth;
			CTextCursor Cursor;
			Cursor.m_FontSize = FontSize;
			Cursor.m_LineWidth = Rect.w;
			Cursor.m_MaxLines = MaxLines;
			Cursor.m_Flags = TEXTFLAG_RENDER | TEXTFLAG_ELLIPSIS_AT_END;
			Cursor.SetPosition(vec2(Rect.x + (Rect.w - TextWidth) * Alignment, Rect.y));
			const CUIRect Bounds = pGradientBounds ? *pGradientBounds : CUIRect{Cursor.m_X, Cursor.m_Y, TextWidth, FontSize};
			const SQmGradientTextPaint Paint{pGradient, Bounds.TopLeft(), Bounds.Size(), Color.a};
			if(pGradient)
			{
				const auto Grid = QmGradientTextGrid(*pGradient, Bounds.Size(), FontSize);
				Cursor.m_pfnColorSampler = SQmGradientTextPaint::Sample;
				Cursor.m_pColorSamplerContext = &Paint;
				Cursor.m_ColorSamplerColumns = Grid[0];
				Cursor.m_ColorSamplerRows = Grid[1];
			}
			m_TextRender.TextColor(Color);
			STextContainerIndex Container;
			try
			{
				MapTextScreen();
				const unsigned SavedFlags = m_TextRender.GetRenderFlags();
				m_TextRender.SetRenderFlags(SavedFlags | TEXT_RENDER_FLAG_ONE_TIME_USE);
				m_TextRender.CreateTextContainer(Container, &Cursor, pText);
				m_TextRender.SetRenderFlags(SavedFlags);
				RestoreTargetScreen();
				if(Container.Valid())
				{
					SQmTextEffectRenderStyle Style;
					Style.m_OutlineColor = ui_token::finish_summary::TEXT_OUTLINE;
					if(pGlow)
					{
						Style.m_Effects = QM_TEXT_EFFECT_GLOW;
						Style.m_GlowRange = FontSize * 0.075f;
						Style.m_GlowColor = pGlow->WithAlpha(0.30f * Color.a);
						m_RenderTools.RenderTextContainerWithEffects(Container, Style, 0.0f, 0.0f);
					}
					else
						m_TextRender.RenderTextContainer(Container, m_TextRender.DefaultTextColor(), Style.m_OutlineColor);
				}
				m_TextRender.DeleteTextContainer(Container);
			}
			catch(...)
			{
				m_TextRender.ReleaseTemporaryTextContainer(Container);
				throw;
			}
			return Cursor.Height();
		}
	};

	SQmColorGradient NumberGradient(const ColorRGBA &Accent, float Progress)
	{
		const ColorRGBA Start = ui_token::finish_summary::GRADIENT_START;
		const ColorRGBA End = ui_token::finish_summary::GRADIENT_END;
		SQmColorGradient Gradient;
		Gradient.m_NumColors = 3;
		Gradient.m_HasPalette = true;
		Gradient.m_Direction = vec2(0.35f, 1.0f);
		const auto Interpolate = [Progress](ColorRGBA From, ColorRGBA To) {
			return ColorRGBA(mix(From.r, To.r, Progress), mix(From.g, To.g, Progress), mix(From.b, To.b, Progress), 1.0f);
		};
		Gradient.m_aColors[0] = Interpolate(Start, End);
		Gradient.m_aColors[1] = Interpolate(Start, Accent);
		Gradient.m_aColors[2] = Interpolate(ui_token::finish_summary::NUMBER_ACCENT_DEEP, Accent);
		return Gradient;
	}

	SQmColorGradient GoldBannerGradient()
	{
		SQmColorGradient Gradient;
		Gradient.m_NumColors = 3;
		Gradient.m_HasPalette = true;
		Gradient.m_Direction = vec2(1.0f, 0.25f);
		Gradient.m_aColors[0] = ui_token::finish_summary::SERVER_BEST_BANNER_START;
		Gradient.m_aColors[1] = ui_token::finish_summary::SERVER_BEST_BANNER_MID;
		Gradient.m_aColors[2] = ui_token::finish_summary::SERVER_BEST_BANNER_END;
		return Gradient;
	}

	std::string Number(int64_t Value)
	{
		std::string Result = std::to_string(Value);
		for(int Position = static_cast<int>(Result.size()) - 3; Position > 0; Position -= 3)
			Result.insert(Position, ",");
		return Result;
	}

	const char *StatusText(EStatus Status)
	{
		switch(Status)
		{
		case EStatus::LOADING:
			return Localize("Loading...");
		default:
			return Localize("No data");
		}
	}

	bool HasValue(const SValue &Value)
	{
		return Value.m_Value >= 0 && (Value.m_Status == EStatus::READY || Value.m_Status == EStatus::STALE);
	}

	double Target(const SValue &Value)
	{
		return HasValue(Value) ? static_cast<double>(Value.m_Value) : -1.0;
	}

	std::string ValueText(const SValue &Value, int64_t Displayed)
	{
		return HasValue(Value) ? Number(Displayed) : StatusText(Value.m_Status);
	}

	std::string RankText(const SValue &Rank, int64_t Displayed, std::optional<int64_t> Change, const SValue *pTotal = nullptr, int64_t DisplayedTotal = 0)
	{
		const bool HasRank = Rank.m_Value > 0 && HasValue(Rank);
		std::string Text = HasRank ? "#" + Number(Displayed) : ValueText(Rank, Displayed);
		if(HasRank && pTotal && HasValue(*pTotal) && pTotal->m_Value > 0)
			Text += "/" + Number(DisplayedTotal);
		if(HasRank && Change)
			Text += (*Change < 0 ? " -" : " +") + Number(std::abs(*Change));
		return Text;
	}

	void DrawRankGain(IGraphics &Graphics, const CTextPainter &Painter, const CUIRect &Cell, const std::string &Label, float Scale, float Age, float Alpha)
	{
		const ColorRGBA Amber(1.0f, 209 / 255.0f, 71 / 255.0f, 1.0f);
		const float Sweep = std::min(Age / 0.18f, 1.0f);
		const float Settle = std::clamp((Age - 0.30f) / 0.45f, 0.0f, 1.0f);
		const float WashAlpha = Sweep * mix(36.0f, 12.0f, Settle) / 255.0f;
		Graphics.DrawRect(Cell.x, Cell.y, Cell.w, Cell.h, Amber.WithAlpha(WashAlpha * Alpha), 0, 0.0f);
		const float LineHeight = mix(2.0f, 1.0f, Settle) * Scale;
		const ColorRGBA Line = Amber.WithAlpha(Sweep * mix(220.0f, 90.0f, Settle) / 255.0f * Alpha);
		for(const float Y : {Cell.y, Cell.y + Cell.h})
			Graphics.DrawRect(Cell.x, Y - LineHeight * 0.5f, Cell.w * Sweep, LineHeight, Line, IGraphics::CORNER_ALL, LineHeight * 0.5f);

		const float Reveal = std::clamp((Age - 0.10f) / 0.20f, 0.0f, 1.0f);
		if(Reveal <= 0.0f)
			return;
		const float Ease = 1.0f - (1.0f - Reveal) * (1.0f - Reveal);
		const float BadgeScale = Scale * mix(0.85f, 1.0f, Ease);
		const float Width = std::min(132.0f * BadgeScale, Painter.Width(11.0f * BadgeScale, Label.c_str()) + 14.0f * BadgeScale);
		const CUIRect Badge{Cell.x + Cell.w - Width, Cell.y - 8.0f * BadgeScale, Width, 16.0f * BadgeScale};
		const float Opacity = Alpha * Ease;
		if(Reveal < 1.0f)
		{
			const float Radius = mix(3.0f, 14.0f, Ease) * Scale;
			qm_pie_menu_ui::DrawSector(&Graphics, vec2(Badge.x, Cell.y), Radius - Scale, Radius, 0.0f, 360.0f, 360.0f,
				Amber.WithAlpha((1.0f - Reveal) * Alpha * (180 / 255.0f)));
		}
		Graphics.DrawRect(Badge.x, Badge.y, Badge.w, Badge.h, Amber.WithAlpha(Opacity), IGraphics::CORNER_ALL, Badge.h * 0.5f);
		CUIRect Inner;
		Badge.Margin(BadgeScale, &Inner);
		Graphics.DrawRect(Inner.x, Inner.y, Inner.w, Inner.h, ColorRGBA(36 / 255.0f, 27 / 255.0f, 5 / 255.0f, Opacity * (230 / 255.0f)), IGraphics::CORNER_ALL, Inner.h * 0.5f);
		const CUIRect Text{Inner.x + BadgeScale, Badge.y + (2.0f + 3.0f * (1.0f - Ease)) * BadgeScale, Inner.w - 2.0f * BadgeScale, Badge.h};
		Painter.Label(Text, 11.0f * BadgeScale, Label.c_str(), ColorRGBA(1.0f, 246 / 255.0f, 214 / 255.0f, Opacity), 0.5f, 1, nullptr, nullptr, &Amber);
	}

	struct SOdometerDrawResult
	{
		float m_Width = 0.0f;
		bool m_Done = false;
		float m_DoneElapsed = 0.0f;
	};

	struct SOdometerDrawOpts
	{
		const char *m_pPrefix = "";
		std::string m_Suffix;
		bool m_UseCommas = false;
		float m_ReserveProgress = 1.0f;
		float m_Alpha = 1.0f;
		const SQmColorGradient *m_pGradient = nullptr;
		const ColorRGBA *m_pGlow = nullptr;
		bool m_AllowClip = true;
	};

	// 逐列裁剪滚筒数字渲染：提前预留新增位数，低位快先锁定后逐位进位/退位至最高位，减位结束后平滑收口。
	SOdometerDrawResult DrawOdometerNumber(IGraphics &Graphics, const CTextPainter &Painter, const SOdometerPlan &Plan, float RollElapsed,
		float AnchorX, float TopY, float FontSize, const ColorRGBA &Color, bool AlignRight, const SOdometerDrawOpts &Opts)
	{
		SOdometerDrawResult Result;
		if(Opts.m_Alpha <= 0.005f || Plan.m_MaxDigits <= 0)
			return Result;

		const float DigitW = Painter.Width(FontSize, "0") * 1.02f;
		const float CommaW = Opts.m_UseCommas ? Painter.Width(FontSize, ",") * 0.92f : 0.0f;
		const float PrefixW = (Opts.m_pPrefix && Opts.m_pPrefix[0] != '\0') ? Painter.Width(FontSize, Opts.m_pPrefix) : 0.0f;
		const float SuffixW = !Opts.m_Suffix.empty() ? Painter.Width(FontSize, Opts.m_Suffix.c_str()) : 0.0f;

		const bool Done = RollElapsed >= Plan.m_TotalDuration;
		const float DoneElapsed = std::max(0.0f, RollElapsed - Plan.m_TotalDuration);
		const int LostDigits = std::max(0, Plan.m_MaxDigits - Plan.m_ToLen);
		const float Compact = (LostDigits > 0 && Done) ? detail::SmoothStep01(DoneElapsed / 0.24f) : 0.0f;

		struct SSlot
		{
			bool m_IsComma = false;
			int m_Place = 0;
			float m_CommaVis = 0.0f;
			float m_W = 0.0f;
			float m_X = 0.0f;
		};
		std::array<SSlot, 32> aSlots{};
		int SlotCount = 0;
		float TotalW = PrefixW;
		for(int p = Plan.m_MaxDigits - 1; p >= 0 && SlotCount < static_cast<int>(aSlots.size()); --p)
		{
			const SOdometerColumn &Col = Plan.m_aColumns[p];
			const bool VanishedLead = Col.m_ToDigit < 0;
			const bool AddedLead = Col.m_FromDigit < 0;
			float WScale = 1.0f;
			if(VanishedLead)
				WScale = 1.0f - Compact;
			else if(AddedLead)
				WScale = Opts.m_ReserveProgress;
			const float W = DigitW * WScale;
			aSlots[SlotCount++] = {false, p, 0.0f, W, TotalW};
			TotalW += W;
			if(Opts.m_UseCommas && p > 0 && p % 3 == 0 && SlotCount < static_cast<int>(aSlots.size()))
			{
				float CVis = 0.0f;
				if(Col.m_FromDigit >= 0 && Col.m_ToDigit >= 0)
					CVis = 1.0f;
				else if(Col.m_FromDigit < 0 && Col.m_ToDigit >= 0)
					CVis = Col.m_End > Col.m_Start ? detail::SmoothStep01((RollElapsed - Col.m_Start) / (Col.m_End - Col.m_Start)) : (RollElapsed >= Col.m_Start ? 1.0f : 0.0f);
				else if(Col.m_FromDigit >= 0 && Col.m_ToDigit < 0)
					CVis = Col.m_End > Col.m_Start ? 1.0f - detail::SmoothStep01((RollElapsed - Col.m_Start) / (Col.m_End - Col.m_Start)) : 0.0f;
				const float CW = CommaW * WScale;
				aSlots[SlotCount++] = {true, p, CVis, CW, TotalW};
				TotalW += CW;
			}
		}
		const float SuffixX = TotalW;
		TotalW += SuffixW;

		const float StartX = AlignRight ? (AnchorX - TotalW) : AnchorX;
		const CUIRect GradBounds{StartX, TopY, std::max(1.0f, TotalW), FontSize};
		if(PrefixW > 0.0f)
		{
			Painter.Label({StartX, TopY, PrefixW + FontSize * 0.2f, FontSize * 1.2f}, FontSize, Opts.m_pPrefix,
				Color.WithAlpha(Opts.m_Alpha), 0.0f, 1, Opts.m_pGradient, &GradBounds, Opts.m_pGlow);
		}

		const float ClipY = TopY - FontSize * 0.06f;
		const float ClipH = FontSize * 1.18f;
		const float RollStride = FontSize * 1.06f;

		for(int i = 0; i < SlotCount; ++i)
		{
			const SSlot &Slot = aSlots[i];
			if(Slot.m_W <= 0.05f)
				continue;
			const float SX = StartX + Slot.m_X;
			if(Slot.m_IsComma)
			{
				if(Slot.m_CommaVis > 0.02f)
				{
					Painter.Label({SX, TopY, Slot.m_W + FontSize * 0.2f, FontSize * 1.2f}, FontSize, ",",
						Color.WithAlpha(Opts.m_Alpha * Slot.m_CommaVis), 0.0f, 1, Opts.m_pGradient, &GradBounds, Opts.m_pGlow);
				}
				continue;
			}

			const SOdometerColumn &Col = Plan.m_aColumns[Slot.m_Place];
			int8_t GlyphA = Col.m_FromDigit;
			int8_t GlyphB = Col.m_FromDigit;
			float Frac = 0.0f;
			if(Col.m_SeqLen <= 1 || RollElapsed <= Col.m_Start)
			{
				GlyphA = Col.m_FromDigit;
				GlyphB = Col.m_FromDigit;
				Frac = 0.0f;
			}
			else if(RollElapsed >= Col.m_End)
			{
				GlyphA = Col.m_ToDigit;
				GlyphB = Col.m_ToDigit;
				Frac = 0.0f;
			}
			else
			{
				const float RawU = (RollElapsed - Col.m_Start) / std::max(0.001f, Col.m_End - Col.m_Start);
				const float U = detail::EaseOutCubic(RawU);
				const float Pos = U * static_cast<float>(Col.m_SeqLen - 1);
				const int Idx = std::min(Col.m_SeqLen - 2, static_cast<int>(Pos));
				Frac = Pos - static_cast<float>(Idx);
				GlyphA = Col.m_aSeq[Idx];
				GlyphB = Col.m_aSeq[Idx + 1];
			}

			const auto DrawDigitGlyph = [&](int8_t Digit, float OffsetY, float MulAlpha) {
				if(Digit < 0 || MulAlpha <= 0.01f)
					return;
				char aBuf[2] = {static_cast<char>('0' + Digit), '\0'};
				const float GW = Painter.Width(FontSize, aBuf);
				Painter.Label({SX + (Slot.m_W - GW) * 0.5f, TopY + OffsetY, std::max(GW + FontSize * 0.2f, Slot.m_W), FontSize * 1.2f},
					FontSize, aBuf, Color.WithAlpha(Opts.m_Alpha * MulAlpha), 0.0f, 1, Opts.m_pGradient, &GradBounds, Opts.m_pGlow);
			};

			if(Frac <= 0.001f)
			{
				DrawDigitGlyph(GlyphA, 0.0f, 1.0f);
			}
			else
			{
				const float OffsetA = -static_cast<float>(Plan.m_Dir) * Frac * RollStride;
				const float OffsetB = static_cast<float>(Plan.m_Dir) * (1.0f - Frac) * RollStride;
				if(Opts.m_AllowClip)
				{
					const SScopedPixelClip Clip(Graphics, {SX - FontSize * 0.08f, ClipY, Slot.m_W + FontSize * 0.16f, ClipH});
					DrawDigitGlyph(GlyphA, OffsetA, std::max(0.0f, 1.0f - Frac * 1.15f));
					DrawDigitGlyph(GlyphB, OffsetB, std::min(1.0f, Frac * 1.25f));
				}
				else
				{
					DrawDigitGlyph(GlyphA, OffsetA, std::max(0.0f, 1.0f - Frac * 1.15f));
					DrawDigitGlyph(GlyphB, OffsetB, std::min(1.0f, Frac * 1.25f));
				}
			}
		}

		if(SuffixW > 0.0f)
		{
			Painter.Label({StartX + SuffixX, TopY, SuffixW + FontSize * 0.2f, FontSize * 1.2f}, FontSize, Opts.m_Suffix.c_str(),
				Color.WithAlpha(Opts.m_Alpha), 0.0f, 1, Opts.m_pGradient, &GradBounds, Opts.m_pGlow);
		}

		Result.m_Width = TotalW;
		Result.m_Done = Done;
		Result.m_DoneElapsed = DoneElapsed;
		return Result;
	}
}

void qm_finish_summary::CContentCache::Update(const QmFinishSummary::SSnapshot &Snapshot, double NowSeconds, bool FullyExpanded, int MotionLevel)
{
	const double Progress = HasValue(Snapshot.m_CompletedMaps) && HasValue(Snapshot.m_TotalMaps) && Snapshot.m_TotalMaps.m_Value > 0 ?
					std::clamp(static_cast<double>(Snapshot.m_CompletedMaps.m_Value) / Snapshot.m_TotalMaps.m_Value, 0.0, 1.0) :
					-1.0;
	const TNumberTargets Targets = {
		static_cast<double>((Snapshot.m_TimeMs + 5) / 10), static_cast<double>((std::abs(Snapshot.m_DifferenceMs) + 5) / 10),
		Target(Snapshot.m_LocalRank), Target(Snapshot.m_LocalRankTotal), Target(Snapshot.m_ChinaRank), Target(Snapshot.m_Rank),
		Target(Snapshot.m_CompletedMaps), Target(Snapshot.m_TotalMaps), Target(Snapshot.m_Points), Target(Snapshot.m_PointsGained), Progress};
	m_Presentation.Update(Snapshot.m_Id, NowSeconds, FullyExpanded, MotionLevel, Targets, Snapshot.m_Stars, Snapshot.m_RankPointsGained > 0, Snapshot.m_FirstFinishBasePoints);
	const bool Changed = !m_Valid || m_Id != Snapshot.m_Id || m_Revision != Snapshot.m_Revision || m_Language != g_Config.m_ClLanguagefile;
	// 文案分配失败时整份缓存失效，下帧会重建所有字段。
	m_Valid = false;
	std::array<int64_t, static_cast<size_t>(ENumber::COUNT)> aNumbers{};
	constexpr int64_t MaxNumber = std::numeric_limits<int64_t>::max();
	for(size_t i = 0; i < aNumbers.size(); ++i)
	{
		const double Displayed = m_Presentation.Number(static_cast<ENumber>(i));
		// 最大积分转换成 double 后会舍入到 2^63，超出 llround 的返回范围。
		aNumbers[i] = Displayed >= static_cast<double>(MaxNumber) ? MaxNumber : std::llround(Displayed);
	}
	const auto Value = [&](ENumber Number) { return aNumbers[static_cast<size_t>(Number)]; };
	const auto NumberChanged = [&](ENumber Number) { return Changed || Value(Number) != m_aDisplayedNumbers[static_cast<size_t>(Number)]; };

	if(Changed)
	{
		m_Id = Snapshot.m_Id;
		m_Revision = Snapshot.m_Revision;
		m_Language = g_Config.m_ClLanguagefile;
		if(Snapshot.m_RankPointsGained > 0)
		{
			char aRankGain[64];
			str_format(aRankGain, sizeof(aRankGain), Localize("+%s Rank"), Number(Snapshot.m_RankPointsGained).c_str());
			m_RankGain = aRankGain;
		}
		else
		{
			m_RankGain.clear();
		}
		m_Type = Snapshot.m_Category.empty() ? Localize("No data") : Localize(Snapshot.m_Category.c_str());
		if(Snapshot.m_Stars >= 0)
			m_Type += " ·";
		switch(Snapshot.m_Comparison)
		{
		case EComparison::FIRST:
			m_Comparison = Localize("First finish");
			break;
		case EComparison::BEST:
		case EComparison::IMPROVED:
			m_Comparison = Localize("Personal best");
			break;
		case EComparison::TIED:
			m_Comparison = Localize("Matched personal best");
			break;
		case EComparison::SLOWER:
			m_Comparison = Localize("Slower than personal best");
			break;
		case EComparison::UNKNOWN:
			m_Comparison = Localize("Personal best pending");
			break;
		}
	}
	if(NumberChanged(ENumber::TIME))
	{
		char aTime[64];
		str_time(Value(ENumber::TIME), TIME_HOURS_CENTISECS, aTime, sizeof(aTime));
		const std::string Time(aTime);
		const size_t Dot = Time.find_last_of('.');
		m_TimeMajor = Dot == std::string::npos ? Time : Time.substr(0, Dot);
		m_TimeMinor = Dot == std::string::npos ? "" : Time.substr(Dot);
	}
	if(NumberChanged(ENumber::DIFFERENCE))
	{
		m_Difference.clear();
		if(Snapshot.m_Comparison == EComparison::IMPROVED || Snapshot.m_Comparison == EComparison::SLOWER)
		{
			char aTime[64];
			str_time(Value(ENumber::DIFFERENCE), TIME_HOURS_CENTISECS, aTime, sizeof(aTime));
			char aDifference[128];
			str_format(aDifference, sizeof(aDifference), Snapshot.m_Comparison == EComparison::IMPROVED ? Localize("Improved -%s") : Localize("Slower +%s"), aTime);
			m_Difference = aDifference;
		}
	}
	if(NumberChanged(ENumber::LOCAL_RANK) || NumberChanged(ENumber::LOCAL_TOTAL))
		m_LocalRank = RankText(Snapshot.m_LocalRank, Value(ENumber::LOCAL_RANK), Snapshot.m_LocalRankChange, &Snapshot.m_LocalRankTotal, Value(ENumber::LOCAL_TOTAL));
	if(NumberChanged(ENumber::CHINA_RANK))
		m_ChinaRank = RankText(Snapshot.m_ChinaRank, Value(ENumber::CHINA_RANK), Snapshot.m_ChinaRankChange);
	if(NumberChanged(ENumber::RANK))
		m_Rank = RankText(Snapshot.m_Rank, Value(ENumber::RANK), Snapshot.m_RankChange);
	if(NumberChanged(ENumber::COMPLETED) || NumberChanged(ENumber::TOTAL))
	{
		const std::string Category = Snapshot.m_Category.empty() ? Localize("No data") : Localize(Snapshot.m_Category.c_str());
		m_Completion = Category + " " + Localize("Completed") + " ";
		if(HasValue(Snapshot.m_CompletedMaps) && HasValue(Snapshot.m_TotalMaps))
			m_Completion += Number(Value(ENumber::COMPLETED)) + "/" + Number(Value(ENumber::TOTAL));
		else
			m_Completion += HasValue(Snapshot.m_CompletedMaps) ? StatusText(Snapshot.m_TotalMaps.m_Status) : StatusText(Snapshot.m_CompletedMaps.m_Status);
	}
	if(NumberChanged(ENumber::POINTS))
		m_Points = std::string(Localize("Total points")) + " " + ValueText(Snapshot.m_Points, Value(ENumber::POINTS));
	if(NumberChanged(ENumber::GAIN))
		m_Gain = HasValue(Snapshot.m_PointsGained) ? "+" + Number(Value(ENumber::GAIN)) : StatusText(Snapshot.m_PointsGained.m_Status);
	m_aDisplayedNumbers = aNumbers;
	m_Valid = true;
}

bool qm_finish_summary::Render(IGraphics &Graphics, ITextRender &TextRender, CRenderTools &RenderTools, const CUIRect &Rect,
	const QmFinishSummary::SSnapshot &Snapshot, const CManagedTeeRenderInfo *pTeeRenderInfo, const CContentCache &Content,
	float Alpha, const CUIRect *pTextScreen, const SMorphRenderState *pMorphState)
{
	if(Rect.w <= 0.0f || Rect.h <= 0.0f)
		return false;
	if(Alpha <= 0.001f)
		return Content.m_Presentation.Complete();

	const CTextPainter Painter(Graphics, TextRender, RenderTools, pTextScreen);
	const CUiScopedTextRenderState TextState(TextRender);
	TextRender.SetFontPreset(EFontPreset::DEFAULT_FONT);
	TextRender.TextOutlineColor(0, 0, 0, 0.25f * Alpha);

	const bool ReducedMotion = Content.m_Presentation.MotionDisabled();
	const uint32_t Seed = Content.m_Presentation.ScrambleSeed();
	const double NowSec = Content.m_Presentation.NowSeconds();
	const bool HeightReached = !pMorphState || pMorphState->m_HeightReached || ReducedMotion;
	const bool WidthStarted = pMorphState && pMorphState->m_WidthExpandStarted;
	const float SeqTime = pMorphState ? pMorphState->m_SeqTime : CIslandMorph::T_HEIGHT_END;

	const ColorRGBA White(0.98f, 0.99f, 1.0f, 1.0f);
	const ColorRGBA Muted(0.82f, 0.86f, 0.92f, 1.0f);
	const ColorRGBA Gold(1.0f, 0.88f, 0.42f, 1.0f);

	// 阶段 A（本服最高）：黑色岛开始扩宽瞬间出现金色 Congratulations!，扩至结算卡高度时随机字符消失。
	if(Snapshot.m_IsServerBest && WidthStarted && !ReducedMotion)
	{
		const float Appear = detail::SmoothStep01((SeqTime - CIslandMorph::T_WIDTH_START) / 0.18f);
		const float Disappear = SeqTime >= CIslandMorph::T_HEIGHT_END ? std::clamp((SeqTime - CIslandMorph::T_HEIGHT_END) / 0.34f, 0.0f, 1.0f) : 0.0f;
		if(Disappear < 1.0f)
		{
			const std::string Banner = Disappear > 0.0f ? ScrambleOut("Congratulations!", Disappear, Seed + 777u, NowSec) : std::string("Congratulations!");
			const float BannerAlpha = Appear * (1.0f - Disappear * 0.65f) * Alpha;
			const float BaseH = std::max(1.0f, pMorphState->m_BaseIslandHeight);
			const float FullH = std::max(BaseH + 1.0f, Rect.w * (216.0f / 480.0f));
			const float ExpandRatio = std::clamp((Rect.h - BaseH) / (FullH - BaseH), 0.0f, 1.0f);
			const float BannerSize = std::min(Rect.h * 0.56f, BaseH * (0.56f + 0.40f * ExpandRatio));
			const float BannerW = Painter.Width(BannerSize, "Congratulations!");
			const CUIRect BannerBox{Rect.x + (Rect.w - BannerW) * 0.5f, Rect.y + (Rect.h - BannerSize) * 0.5f, BannerW + BannerSize * 0.2f, BannerSize * 1.2f};
			const SQmColorGradient BannerGrad = GoldBannerGradient();
			const SScopedPixelClip Clip(Graphics, Rect);
			Painter.Label(BannerBox, BannerSize, Banner.c_str(), Gold.WithAlpha(BannerAlpha), 0.0f, 1, &BannerGrad, &BannerBox, &Gold);
		}
	}

	if(!HeightReached)
		return false;

	const float Scale = std::min(Rect.w / 480.0f, Rect.h / 216.0f);
	const float OriginX = Rect.x + (Rect.w - 480.0f * Scale) * 0.5f;
	const float OriginY = Rect.y + (Rect.h - 216.0f * Scale) * 0.5f;
	const auto Box = [&](float X, float Y, float Width, float Height) {
		return CUIRect{OriginX + X * Scale, OriginY + Y * Scale, Width * Scale, Height * Scale};
	};
	const auto FieldReveal = [&](EField Field) { return Content.m_Presentation.FieldAlpha(Field); };
	const auto RevealOpacity = [&](float Reveal) { return std::min(1.0f, Reveal * 2.2f) * Alpha; };
	const auto FieldOpacity = [&](EField Field) { return RevealOpacity(FieldReveal(Field)); };
	const auto MaybeScramble = [&](std::string_view Text, EField Field, uint32_t Offset) -> std::string {
		const float P = FieldReveal(Field);
		if(ReducedMotion || P >= 1.0f)
			return std::string(Text);
		return ScrambleIn(Text, P, Seed + Offset, NowSec);
	};

	// 1) "完成时间"：在达到结算卡片高度的同一时刻从底边（保留底边距 y=146）出现，一路滑向右上角（x=464 右对齐, y=14）。
	const float TimeAppear = Content.m_Presentation.TimeAppear();
	const float Placement = Content.m_Presentation.TimePlacement();
	const float TimeAlpha = TimeAppear * Alpha;
	if(TimeAlpha > 0.005f)
	{
		const char *pTimeLabel = Localize("Time to finish");
		const float LabelW = Painter.Width(12.0f * Scale, pTimeLabel);
		const float StartLabelX = OriginX + 240.0f * Scale - LabelW * 0.5f;
		const float EndLabelX = OriginX + 464.0f * Scale - LabelW;
		const float CurLabelX = mix(StartLabelX, EndLabelX, Placement);
		const float CurLabelY = OriginY + mix(146.0f, 14.0f, Placement) * Scale;
		Painter.Label({CurLabelX, CurLabelY, LabelW + 4.0f * Scale, 16.0f * Scale}, 12.0f * Scale, pTimeLabel, Muted.WithAlpha(0.88f * TimeAlpha));

		char aTimeFinal[64];
		str_time((Snapshot.m_TimeMs + 5) / 10, TIME_HOURS_CENTISECS, aTimeFinal, sizeof(aTimeFinal));
		const std::string TimeFinal(aTimeFinal);
		const size_t Dot = TimeFinal.find_last_of('.');
		const std::string Major = Dot == std::string::npos ? TimeFinal : TimeFinal.substr(0, Dot);
		const std::string Minor = Dot == std::string::npos ? std::string() : TimeFinal.substr(Dot);

		float TimeSize = mix(36.0f, 30.0f, Placement) * Scale;
		float MajorW = Painter.Width(TimeSize, Major.c_str());
		float MinorW = Painter.Width(TimeSize * 0.58f, Minor.c_str());
		float TotalTimeW = MajorW + MinorW;
		const float MaxTimeW = 216.0f * Scale;
		if(TotalTimeW > MaxTimeW && TotalTimeW > 0.01f)
		{
			TimeSize *= MaxTimeW / TotalTimeW;
			MajorW = Painter.Width(TimeSize, Major.c_str());
			MinorW = Painter.Width(TimeSize * 0.58f, Minor.c_str());
			TotalTimeW = MajorW + MinorW;
		}
		const float StartTimeX = OriginX + 240.0f * Scale - TotalTimeW * 0.5f;
		const float EndTimeX = OriginX + 464.0f * Scale - TotalTimeW;
		const float CurTimeX = mix(StartTimeX, EndTimeX, Placement);
		const float CurTimeY = CurLabelY + 18.0f * Scale;
		const SQmColorGradient TimeGradient = NumberGradient(Gold, 1.0f);
		const CUIRect TimeBounds{CurTimeX, CurTimeY, TotalTimeW, TimeSize};
		Painter.Label({CurTimeX, CurTimeY, MajorW + 2.0f * Scale, TimeSize * 1.2f}, TimeSize, Major.c_str(), White.WithAlpha(TimeAlpha), 0.0f, 1, &TimeGradient, &TimeBounds, &Gold);
		if(!Minor.empty())
		{
			Painter.Label({CurTimeX + MajorW, CurTimeY + TimeSize * 0.42f, MinorW + 2.0f * Scale, TimeSize}, TimeSize * 0.58f, Minor.c_str(), White.WithAlpha(TimeAlpha), 0.0f, 1, &TimeGradient, &TimeBounds, &Gold);
		}
	}

	// 2) 左上角地图信息：图名与对应作者严格同向左对齐（x=16），以随机字符拼凑成型。
	const CUIRect MapBox = Box(16, 16, 220, 22);
	const std::string MapShown = MaybeScramble(Snapshot.m_Map, EField::MAP, 11u);
	const float MapHeight = Painter.Label(MapBox, 18.0f * Scale, MapShown.c_str(), White.WithAlpha(FieldOpacity(EField::MAP)), 0.0f, 1, nullptr, nullptr, nullptr, true);

	const std::string MapperRaw = Snapshot.m_Mapper.empty() ? std::string(Localize("No data")) : Snapshot.m_Mapper;
	const std::string MapperShown = MaybeScramble(MapperRaw, EField::MAPPER, 23u);
	const CUIRect AuthorBox{MapBox.x, OriginY + 38.0f * Scale, MapBox.w, 15.0f * Scale};
	(void)MapHeight;
	Painter.Label(AuthorBox, 12.0f * Scale, MapperShown.c_str(), Muted.WithAlpha(FieldOpacity(EField::MAPPER)), 0.0f);

	const CUIRect TypeRow = Box(16, 74, 220, 15);
	const float TypeSize = 12.0f * Scale;
	const int Stars = Snapshot.m_Stars < 0 ? 0 : Snapshot.m_MaxStars;
	const float StarWidth = Stars > 0 ? std::max(Painter.Width(TypeSize, "★"), Painter.Width(TypeSize, "☆")) + 1.0f * Scale : 0.0f;
	const float TypeWidth = std::max(0.0f, TypeRow.w - StarWidth * Stars - 4.0f * Scale);
	const std::string TypeShown = MaybeScramble(Content.m_Type, EField::TYPE, 37u);
	Painter.Label({TypeRow.x, TypeRow.y, TypeWidth, TypeRow.h}, TypeSize, TypeShown.c_str(), White.WithAlpha(FieldOpacity(EField::TYPE)));
	const float StarX = TypeRow.x + std::min(TypeWidth, Painter.Width(TypeSize, Content.m_Type.c_str())) + 4.0f * Scale;
	for(int i = 0; i < Stars; ++i)
	{
		const float Reveal = Content.m_Presentation.StarAppearance(i);
		if(Reveal > 0.01f)
		{
			const CUIRect Cell{StarX + i * StarWidth, TypeRow.y + (1.0f - Reveal) * 2.5f * Scale, StarWidth, TypeRow.h};
			Painter.Label(Cell, TypeSize * mix(0.76f, 1.0f, Reveal), i < Snapshot.m_Stars ? "★" : "☆",
				Gold.WithAlpha(Reveal * FieldOpacity(EField::TYPE)), 0.5f);
		}
	}
	const std::string DateRaw = Snapshot.m_FinishedAt.empty() ? std::string(Localize("No data")) : Snapshot.m_FinishedAt;
	const std::string DateShown = MaybeScramble(DateRaw, EField::FINISHED_AT, 49u);
	Painter.Label(Box(16, 94, 220, 15), 12.0f * Scale, DateShown.c_str(), Muted.WithAlpha(FieldOpacity(EField::FINISHED_AT)));

	// 右上对比徽章与进步差值（右对齐到 x=464）。
	const bool PersonalBest = Snapshot.m_IsServerBest || Snapshot.m_Comparison == EComparison::FIRST || Snapshot.m_Comparison == EComparison::BEST || Snapshot.m_Comparison == EComparison::IMPROVED;
	const ColorRGBA ComparisonColor = PersonalBest ? Gold : Muted;
	const float CompAlpha = FieldOpacity(EField::COMPARISON);
	if(CompAlpha > 0.005f)
	{
		const std::string CompShown = MaybeScramble(Content.m_Comparison, EField::COMPARISON, 61u);
		const float BadgeWidth = std::min(216.0f * Scale, Painter.Width(12.0f * Scale, Content.m_Comparison.c_str()) + 14.0f * Scale);
		const CUIRect Badge{OriginX + 464.0f * Scale - BadgeWidth, OriginY + 74.0f * Scale, BadgeWidth, 18.0f * Scale};
		Graphics.DrawRect(Badge.x, Badge.y, Badge.w, Badge.h, ComparisonColor.WithAlpha(0.16f * CompAlpha), IGraphics::CORNER_ALL, Badge.h * 0.5f);
		Painter.Label({Badge.x + 7.0f * Scale, Badge.y + 2.0f * Scale, Badge.w - 14.0f * Scale, Badge.h}, 12.0f * Scale,
			CompShown.c_str(), ComparisonColor.WithAlpha(CompAlpha));
	}
	if(!Content.m_Difference.empty())
	{
		const float DiffAlpha = FieldOpacity(EField::DIFFERENCE);
		const std::string DiffShown = MaybeScramble(Content.m_Difference, EField::DIFFERENCE, 73u);
		const ColorRGBA DifferenceColor = Snapshot.m_Comparison == EComparison::IMPROVED ? ui_token::finish_summary::DIFFERENCE_IMPROVED : ui_token::finish_summary::DIFFERENCE_REGRESSED;
		Painter.Label(Box(248, 97, 216, 15), 12.0f * Scale, DiffShown.c_str(), DifferenceColor.WithAlpha(DiffAlpha), 1.0f);
	}

	// 两条从中心向两侧展开的分隔线。
	const auto DrawDivider = [&](float Y, EField Field) {
		const float Reveal = detail::SmoothStep01(FieldReveal(Field));
		const float Width = 448.0f * Reveal;
		const CUIRect Line = Box(240.0f - Width * 0.5f, Y, Width, 0.8f);
		if(Width > 0.0f)
			Graphics.DrawRect(Line.x, Line.y, Line.w, Line.h, White.WithAlpha(0.18f * Reveal * Alpha), 0, 0.0f);
	};
	DrawDivider(118.0f, EField::LOCAL_RANK);
	const bool Ddnet = Snapshot.m_Community == ECommunity::DDNET;
	DrawDivider(171.0f, EField::PLAYER);

	// 3) 中间三列排名：首通的名次随数据到达逐列拼凑成型，非首通沿用旧名次的逐位滚动。
	const float RankRollElapsed = Content.m_Presentation.RankRollElapsed();
	const auto RenderRankColumn = [&](float X, float Width, const char *pTitle, EField Field, uint32_t SeedOff,
					      const SValue &Rank, std::optional<int64_t> PrevRank, std::optional<int64_t> Change, const SValue *pTotal,
					      const std::string &FallbackText, const ColorRGBA &Color, bool ShowGlobalGain) {
		const float RAlpha = FieldOpacity(Field);
		if(RAlpha <= 0.005f)
			return;
		const std::string TitleShown = MaybeScramble(pTitle, Field, SeedOff);
		Painter.Label(Box(X, 126, Width, 15), 12.0f * Scale, TitleShown.c_str(), ColorRGBA(0.92f, 0.95f, 1.0f, 0.72f * RAlpha));

		const bool ValidRank = HasValue(Rank) && Rank.m_Value > 0;
		const std::string Suffix = (ValidRank && pTotal && HasValue(*pTotal) && pTotal->m_Value > 0) ? ("/" + Number(pTotal->m_Value)) : std::string();
		const bool ShouldRoll = !Snapshot.m_IsFirstFinish && !ReducedMotion && ValidRank && PrevRank && *PrevRank > 0 && *PrevRank != Rank.m_Value;
		const SQmColorGradient Grad = NumberGradient(Color, 1.0f);

		if(!ValidRank)
		{
			const std::string Shown = MaybeScramble(FallbackText, Field, SeedOff + 7u);
			Painter.Label(Box(X, 144, Width, 23), 13.0f * Scale, Shown.c_str(), Color.WithAlpha(RAlpha), 0.0f, 1, nullptr, nullptr, nullptr, false);
			return;
		}

		if(!ShouldRoll)
		{
			const std::string FinalCore = "#" + Number(Rank.m_Value) + Suffix;
			const float Reveal = Snapshot.m_IsFirstFinish ? Content.m_Presentation.RankValueReveal(Field) : FieldReveal(Field);
			const std::string Shown = Reveal < 1.0f ? ScrambleIn(FinalCore, Reveal, Seed + SeedOff + 7u, NowSec) : FinalCore;
			Painter.Label(Box(X, 144, Width, 23), 18.0f * Scale, Shown.c_str(), Color.WithAlpha(RevealOpacity(Reveal)), 0.0f, 1, &Grad, nullptr, &Color, true);
			if(ShowGlobalGain && Ddnet && !Content.m_RankGain.empty())
			{
				if(const auto RankGainTime = Content.m_Presentation.RankGainTime())
					DrawRankGain(Graphics, Painter, Box(332, 118, 132, 53), Content.m_RankGain, Scale, *RankGainTime, Alpha);
			}
			return;
		}

		// 非首通且存在旧名次：先拼凑出旧名次停留一拍，再按高慢低快逐位滚动到新名次。
		if(FieldReveal(Field) < 1.0f || RankRollElapsed < 0.0f)
		{
			const std::string PrevCore = "#" + Number(*PrevRank) + Suffix;
			const std::string Shown = FieldReveal(Field) < 1.0f ? ScrambleIn(PrevCore, FieldReveal(Field), Seed + SeedOff + 7u, NowSec) : PrevCore;
			Painter.Label(Box(X, 144, Width, 23), 18.0f * Scale, Shown.c_str(), Color.WithAlpha(RAlpha), 0.0f, 1, &Grad, nullptr, &Color, true);
			return;
		}

		const SOdometerPlan Plan = BuildOdometerPlan(*PrevRank, Rank.m_Value);
		SOdometerDrawOpts Opts;
		Opts.m_pPrefix = "#";
		Opts.m_Suffix = Suffix;
		Opts.m_UseCommas = true;
		Opts.m_Alpha = RAlpha;
		Opts.m_pGradient = &Grad;
		Opts.m_pGlow = &Color;
		Opts.m_AllowClip = true;
		const SOdometerDrawResult OdoRes = DrawOdometerNumber(Graphics, Painter, Plan, RankRollElapsed, OriginX + X * Scale, OriginY + 144.0f * Scale, 18.0f * Scale, Color, false, Opts);
		const int64_t Delta = Change ? *Change : (*PrevRank - Rank.m_Value);
		if(OdoRes.m_Done && Delta != 0)
		{
			const float DA = detail::SmoothStep01(OdoRes.m_DoneElapsed / 0.24f) * RAlpha;
			const std::string DeltaStr = (Delta > 0 ? "+" : "-") + Number(std::abs(Delta));
			const ColorRGBA DeltaCol = Delta > 0 ? ui_token::finish_summary::DIFFERENCE_IMPROVED : ui_token::finish_summary::DIFFERENCE_REGRESSED;
			const float RemainingW = std::max(0.0f, Width * Scale - OdoRes.m_Width - 5.0f * Scale);
			Painter.Label({OriginX + X * Scale + OdoRes.m_Width + 5.0f * Scale, OriginY + 148.0f * Scale, RemainingW, 16.0f * Scale}, 12.0f * Scale, DeltaStr.c_str(), DeltaCol.WithAlpha(DA));
		}
		if(ShowGlobalGain && Ddnet && OdoRes.m_Done && !Content.m_RankGain.empty())
		{
			DrawRankGain(Graphics, Painter, Box(332, 118, 132, 53), Content.m_RankGain, Scale, std::min(OdoRes.m_DoneElapsed, 0.75f), Alpha);
		}
	};

	const float RankWidth = Ddnet ? 136.0f : 216.0f;
	RenderRankColumn(16.0f, RankWidth, Localize("Server rank"), EField::LOCAL_RANK, 101u,
		Snapshot.m_LocalRank, Snapshot.m_PreviousLocalRank, Snapshot.m_LocalRankChange, &Snapshot.m_LocalRankTotal,
		Content.m_LocalRank, Gold, false);
	if(Ddnet)
	{
		RenderRankColumn(174.0f, 132.0f, Localize("China rank"), EField::CHINA_RANK, 131u,
			Snapshot.m_ChinaRank, Snapshot.m_PreviousChinaRank, Snapshot.m_ChinaRankChange, nullptr,
			Content.m_ChinaRank, White, false);
	}
	RenderRankColumn(Ddnet ? 332.0f : 250.0f, RankWidth, Ddnet ? Localize("Global rank") : Localize("Axiom rank"), EField::RANK, 167u,
		Snapshot.m_Rank, Snapshot.m_PreviousRank, Snapshot.m_RankChange, nullptr,
		Content.m_Rank, White, true);

	// 4) 左下侧：Tee + 玩家名 + 战队名。
	const float PlayerAlpha = FieldOpacity(EField::PLAYER);
	if(PlayerAlpha > 0.005f)
	{
		if(pTeeRenderInfo)
		{
			CTeeRenderInfo TeeInfo = pTeeRenderInfo->TeeRenderInfo();
			TeeInfo.m_Size = 30.0f * Scale;
			vec2 Offset;
			CRenderTools::GetRenderTeeOffsetToRenderedTee(CAnimState::GetIdle(), &TeeInfo, Offset);
			RenderTools.RenderTee(CAnimState::GetIdle(), &TeeInfo, EMOTE_NORMAL, vec2(1.0f, 0.0f),
				vec2(OriginX + 31.0f * Scale, OriginY + 193.0f * Scale + Offset.y), PlayerAlpha);
		}
		const std::string NameShown = MaybeScramble(Snapshot.m_Player, EField::PLAYER, 211u);
		if(!Snapshot.m_Clan.empty())
		{
			const std::string ClanShown = MaybeScramble(Snapshot.m_Clan, EField::PLAYER, 229u);
			Painter.Label(Box(52, 177, 104, 16), 13.5f * Scale, NameShown.c_str(), White.WithAlpha(PlayerAlpha));
			Painter.Label(Box(52, 194, 104, 14), 11.0f * Scale, ClanShown.c_str(), Muted.WithAlpha(0.86f * PlayerAlpha));
		}
		else
		{
			Painter.Label(Box(52, 183, 104, 18), 14.0f * Scale, NameShown.c_str(), White.WithAlpha(PlayerAlpha));
		}
	}

	// 5) 底部中间：地图难度完成度与进度条。
	const float ComplAlpha = FieldOpacity(EField::COMPLETION);
	if(ComplAlpha > 0.005f)
	{
		const std::string CompShown = MaybeScramble(Content.m_Completion, EField::COMPLETION, 251u);
		const SQmColorGradient CompletionGradient = NumberGradient(Gold, 1.0f);
		Painter.Label(Box(160, 180, 162, 16), 12.0f * Scale, CompShown.c_str(), White.WithAlpha(ComplAlpha), 0.5f, 1, &CompletionGradient);
		const CUIRect Bar = Box(160, 201, 162, 3);
		Graphics.DrawRect(Bar.x, Bar.y, Bar.w, Bar.h, White.WithAlpha(0.20f * ComplAlpha), IGraphics::CORNER_ALL, Bar.h * 0.5f);
		const float Progress = std::clamp(static_cast<float>(Content.m_Presentation.Number(ENumber::PROGRESS)), 0.0f, 1.0f);
		Graphics.DrawRect(Bar.x, Bar.y, Bar.w * Progress, Bar.h, Gold.WithAlpha(ComplAlpha), IGraphics::CORNER_ALL, Bar.h * 0.5f);
	}

	// 6) 右下 1/3 总分区（x=332..464, 宽 132）：先显示旧总分与加分胶囊，再高慢低快逐位滚动，滚完后放大铺满右部 1/3！
	const float PtsAlpha = FieldOpacity(EField::POINTS);
	if(PtsAlpha > 0.005f)
	{
		const bool ValidPoints = HasValue(Snapshot.m_Points) && Snapshot.m_Points.m_Value >= 0;
		const bool ValidGain = HasValue(Snapshot.m_PointsGained) && Snapshot.m_PointsGained.m_Value > 0;
		std::optional<int64_t> StartPoints = Snapshot.m_PreviousPoints ? Snapshot.m_PreviousPoints : Snapshot.m_FirstFinishBasePoints;
		if(!StartPoints && ValidPoints && ValidGain && Snapshot.m_Points.m_Value >= Snapshot.m_PointsGained.m_Value)
			StartPoints = Snapshot.m_Points.m_Value - Snapshot.m_PointsGained.m_Value;
		const int64_t FromPoints = StartPoints ? *StartPoints : (ValidPoints ? Snapshot.m_Points.m_Value : 0);
		const int64_t ToPoints = ValidPoints ? Snapshot.m_Points.m_Value : FromPoints;
		const bool HasPointRoll = ValidPoints && (ToPoints > FromPoints || ValidGain);

		if(!ValidPoints)
		{
			const std::string PtShown = MaybeScramble(Content.m_Points, EField::POINTS, 263u);
			Painter.Label(Box(332, 179, 132, 16), 12.0f * Scale, PtShown.c_str(), White.WithAlpha(PtsAlpha), 1.0f);
			const std::string GShown = MaybeScramble(Content.m_Gain, EField::POINTS, 277u);
			const float GainWidth = std::min(132.0f * Scale, Painter.Width(12.0f * Scale, Content.m_Gain.c_str()) + 14.0f * Scale);
			const CUIRect GainBadge{OriginX + 464.0f * Scale - GainWidth, OriginY + 196.0f * Scale, GainWidth, 16.0f * Scale};
			Graphics.DrawRect(GainBadge.x, GainBadge.y, GainBadge.w, GainBadge.h, Gold.WithAlpha(0.90f * PtsAlpha), IGraphics::CORNER_ALL, GainBadge.h * 0.5f);
			Painter.Label({GainBadge.x + 7.0f * Scale, GainBadge.y + Scale, GainBadge.w - 14.0f * Scale, GainBadge.h}, 12.0f * Scale, GShown.c_str(), ui_token::finish_summary::GAIN_TEXT_SOFT.WithAlpha(PtsAlpha), 0.5f);
		}
		else
		{
			const float RollElapsed = Content.m_Presentation.PointsRollElapsed(Snapshot.m_IsFirstFinish);
			const float ReserveProg = Content.m_Presentation.PointsReserveProgress(Snapshot.m_IsFirstFinish);
			const SOdometerPlan Plan = BuildOdometerPlan(FromPoints, ToPoints);
			const float EnlargeClamp = HasPointRoll ? Content.m_Presentation.PointsEnlargeClamp(RollElapsed, Plan.m_TotalDuration) : 0.0f;
			const float EnlargeScale = HasPointRoll ? Content.m_Presentation.PointsEnlargeScale(RollElapsed, Plan.m_TotalDuration) : 0.0f;

			// 加分胶囊：初始按现有样式展示；进入总分滚动后上浮汇入并淡出。
			const float GainFade = (!HasPointRoll || RollElapsed < 0.0f) ? 1.0f : (ReducedMotion ? 0.0f : std::max(0.0f, 1.0f - detail::SmoothStep01(RollElapsed / 0.34f)));
			if(GainFade > 0.01f)
			{
				const std::string GainShown = MaybeScramble(Content.m_Gain, EField::POINTS, 277u);
				const float GainWidth = std::min(132.0f * Scale, Painter.Width(12.0f * Scale, Content.m_Gain.c_str()) + 14.0f * Scale);
				const float Lift = (1.0f - GainFade) * 8.0f * Scale;
				const float GA = PtsAlpha * GainFade;
				const CUIRect GainBadge{OriginX + 464.0f * Scale - GainWidth, OriginY + 196.0f * Scale - Lift, GainWidth, 16.0f * Scale};
				Graphics.DrawRect(GainBadge.x, GainBadge.y, GainBadge.w, GainBadge.h, Gold.WithAlpha(0.90f * GA), IGraphics::CORNER_ALL, GainBadge.h * 0.5f);
				const SQmColorGradient GainGradient = NumberGradient(ui_token::finish_summary::GAIN_TEXT_DEEP, 1.0f);
				Painter.Label({GainBadge.x + 7.0f * Scale, GainBadge.y + Scale, GainBadge.w - 14.0f * Scale, GainBadge.h},
					12.0f * Scale, GainShown.c_str(), ui_token::finish_summary::GAIN_TEXT_SOFT.WithAlpha(GA), 0.5f, 1, &GainGradient);
			}

			const float RightThirdW = 132.0f * Scale;
			const std::string FinalNumStr = Number(ToPoints);
			const float ProbeW = Painter.Width(26.0f * Scale, FinalNumStr.c_str());
			const float TargetBigSz = std::min(28.0f * Scale, 26.0f * Scale * (RightThirdW / std::max(1.0f, ProbeW)));
			const float BaseSmallSz = 12.0f * Scale;
			const float CurNumSz = BaseSmallSz + (TargetBigSz - BaseSmallSz) * EnlargeScale;
			const char *pTotalLabel = Localize("Total points");

			if(!ReducedMotion && FieldReveal(EField::POINTS) < 1.0f)
			{
				const std::string PtFull = std::string(pTotalLabel) + " " + Number(FromPoints);
				const std::string Shown = ScrambleIn(PtFull, FieldReveal(EField::POINTS), Seed + 263u, NowSec);
				Painter.Label(Box(332, 179, 132, 16), BaseSmallSz, Shown.c_str(), White.WithAlpha(PtsAlpha), 1.0f);
			}
			else
			{
				const float NumY = OriginY + mix(179.0f, 183.5f, EnlargeClamp) * Scale;
				const SQmColorGradient PtsGrad = NumberGradient(Gold, EnlargeClamp);
				const ColorRGBA *pPtsGlow = EnlargeClamp > 0.05f ? &Gold : nullptr;
				SOdometerDrawOpts Opts;
				Opts.m_UseCommas = true;
				Opts.m_ReserveProgress = HasPointRoll ? ReserveProg : 1.0f;
				Opts.m_Alpha = PtsAlpha;
				Opts.m_pGradient = EnlargeClamp > 0.01f ? &PtsGrad : nullptr;
				Opts.m_pGlow = pPtsGlow;
				Opts.m_AllowClip = true;
				const float EffectiveRoll = HasPointRoll ? std::max(0.0f, RollElapsed) : Plan.m_TotalDuration;
				const SOdometerDrawResult OdoRes = DrawOdometerNumber(Graphics, Painter, Plan, EffectiveRoll, OriginX + 464.0f * Scale, NumY, CurNumSz, White, true, Opts);

				// “总分”标签：滚完放大时平滑移至右上方紧凑对齐，腾出整块右部 1/3 给放大后的总分数字。
				const float LblSz = mix(12.0f, 9.5f, EnlargeClamp) * Scale;
				const float LblW = Painter.Width(LblSz, pTotalLabel);
				const float LblInlineX = OriginX + 464.0f * Scale - OdoRes.m_Width - LblW - 4.0f * Scale;
				const float LblTopX = OriginX + 464.0f * Scale - LblW;
				const float LblX = mix(LblInlineX, LblTopX, EnlargeClamp);
				const float LblY = OriginY + mix(179.0f, 173.5f, EnlargeClamp) * Scale;
				Painter.Label({LblX, LblY, LblW + 4.0f * Scale, LblSz * 1.3f}, LblSz, pTotalLabel,
					ColorRGBA(0.86f, 0.90f, 0.96f, (0.95f - 0.18f * EnlargeClamp) * PtsAlpha));
			}
		}
	}

	return Content.m_Presentation.Complete();
}
