#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_ONBOARDING_UI_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_ONBOARDING_UI_H

#include <game/client/QmUi/UiTokens.h>
#include <game/client/ui_rect.h>

#include <algorithm>
#include <cmath>
#include <utility>

// 新手引导的步骤表、页面锚点与纯几何布局。
// 目标矩形、视口与实测文字高度进来，所有矩形出去；渲染和单元测试共用同一份。
namespace qm_onboarding
{
	inline constexpr float CARD_MAX_WIDTH = ui_token::onboarding::CARD_MAX_WIDTH;
	inline constexpr float BASE_VIEWPORT_HEIGHT = ui_token::onboarding::BASE_VIEWPORT_HEIGHT;
	inline constexpr float MIN_UI_SCALE = ui_token::onboarding::MIN_UI_SCALE;

	enum ETarget
	{
		TARGET_NONE = 0,
		TARGET_START_PLAY,
		TARGET_START_SETTINGS,
		TARGET_START_TUTORIAL,
		TARGET_BROWSER_SEARCH,
		TARGET_BROWSER_FILTERS,
		TARGET_BROWSER_LIST,
		TARGET_SETTINGS_SIDEBAR,
		TARGET_SETTINGS_SEARCH_INPUT,
		TARGET_SETTINGS_SEARCH_RESULTS,
		TARGET_SETTINGS_SEARCH_LOCATE,
		TARGET_COUNT,
	};

	enum EStepPage
	{
		PAGE_START = 0,
		PAGE_INTERNET,
		PAGE_SETTINGS,
	};

	enum ETour
	{
		TOUR_MAIN = 0,
		TOUR_SETTINGS,
		TOUR_COUNT,
	};

	struct SStepDef
	{
		int m_Target;
		int m_Page;
		bool m_EnsureFilterTab;
	};

	inline constexpr SStepDef MAIN_STEPS[] = {
		{TARGET_NONE, PAGE_START, false},
		{TARGET_START_PLAY, PAGE_START, false},
		{TARGET_START_TUTORIAL, PAGE_START, false},
		{TARGET_BROWSER_SEARCH, PAGE_INTERNET, false},
		{TARGET_BROWSER_FILTERS, PAGE_INTERNET, true},
		{TARGET_BROWSER_LIST, PAGE_INTERNET, false},
		{TARGET_NONE, PAGE_INTERNET, false},
	};

	inline constexpr SStepDef SETTINGS_STEPS[] = {
		{TARGET_NONE, PAGE_SETTINGS, false},
		{TARGET_SETTINGS_SIDEBAR, PAGE_SETTINGS, false},
		{TARGET_SETTINGS_SEARCH_INPUT, PAGE_SETTINGS, false},
		{TARGET_SETTINGS_SEARCH_LOCATE, PAGE_SETTINGS, false},
		{TARGET_NONE, PAGE_SETTINGS, false},
	};

	struct STourDef
	{
		const SStepDef *m_pSteps;
		int m_StepCount;
	};

	inline constexpr STourDef TOURS[TOUR_COUNT] = {
		{MAIN_STEPS, (int)(sizeof(MAIN_STEPS) / sizeof(MAIN_STEPS[0]))},
		{SETTINGS_STEPS, (int)(sizeof(SETTINGS_STEPS) / sizeof(SETTINGS_STEPS[0]))},
	};

	inline constexpr int MAX_STEP_COUNT = 7;

	inline constexpr int StepCount(int Tour)
	{
		return Tour >= 0 && Tour < TOUR_COUNT ? TOURS[Tour].m_StepCount : 0;
	}

	inline constexpr const SStepDef *TourSteps(int Tour)
	{
		return Tour >= 0 && Tour < TOUR_COUNT ? TOURS[Tour].m_pSteps : nullptr;
	}

	enum EStepAction
	{
		ACTION_NONE = 0,
		ACTION_NEXT,
		ACTION_BACK,
		ACTION_CLOSE,
	};

	struct SStepTransition
	{
		int m_Step = 0;
		bool m_Close = false;
	};

	inline SStepTransition ApplyStepAction(int CurrentStep, EStepAction Action, int StepCount)
	{
		const int SafeCount = std::max(1, StepCount);
		const int Step = std::clamp(CurrentStep, 0, SafeCount - 1);
		if(Action == ACTION_NEXT)
			return Step >= SafeCount - 1 ? SStepTransition{Step, true} : SStepTransition{Step + 1, false};
		if(Action == ACTION_BACK)
			return Step == 0 ? SStepTransition{Step, true} : SStepTransition{Step - 1, false};
		if(Action == ACTION_CLOSE)
			return {Step, true};
		return {Step, false};
	}

	struct SAnchors
	{
		CUIRect m_aRects[TARGET_COUNT]{};
		bool m_aValid[TARGET_COUNT]{};

		void Reset()
		{
			for(int i = 0; i < TARGET_COUNT; ++i)
			{
				m_aRects[i] = {};
				m_aValid[i] = false;
			}
		}

		void Set(int Target, const CUIRect &Rect)
		{
			if(Target <= 0 || Target >= TARGET_COUNT)
				return;
			m_aRects[Target] = Rect;
			m_aValid[Target] = Rect.w > 0.0f && Rect.h > 0.0f;
		}

		const CUIRect *Get(int Target) const
		{
			if(Target <= 0 || Target >= TARGET_COUNT || !m_aValid[Target])
				return nullptr;
			return &m_aRects[Target];
		}
	};

	struct SAnimState
	{
		CUIRect m_FromCard{};
		CUIRect m_LastCard{};
		CUIRect m_FromHighlight{};
		CUIRect m_LastHighlight{};
		bool m_HasFromCard = false;
		bool m_HasLastCard = false;
		bool m_FromHasTarget = false;
		bool m_LastHasTarget = false;
		int m_Tour = -1;
		int m_Step = -1;
		int m_Serial = 0;

		void Reset()
		{
			const int Serial = m_Serial;
			*this = SAnimState{};
			m_Serial = Serial;
		}
	};

	struct SMetrics
	{
		float m_Scale = 1.0f;
		float m_ViewportMargin = ui_token::onboarding::VIEWPORT_MARGIN;
		float m_CardPadding = ui_token::onboarding::CARD_PADDING;
		float m_TitleSize = ui_token::onboarding::TITLE_FONT_SIZE;
		float m_BodySize = ui_token::onboarding::BODY_FONT_SIZE;
		float m_SmallSize = ui_token::onboarding::SMALL_FONT_SIZE;
		float m_ButtonHeight = ui_token::onboarding::BUTTON_HEIGHT;
		float m_ButtonGap = ui_token::onboarding::BUTTON_GAP;
		float m_HeaderGap = ui_token::onboarding::HEADER_GAP;
		float m_TitleGap = ui_token::onboarding::TITLE_GAP;
		float m_BodyGap = ui_token::onboarding::BODY_GAP;
		float m_CardGap = ui_token::onboarding::CARD_GAP;
		float m_TargetPadding = ui_token::onboarding::TARGET_PADDING;
		float m_HighlightBorderWidth = ui_token::onboarding::HIGHLIGHT_BORDER_WIDTH;
		float m_CloseButtonSize = ui_token::onboarding::CLOSE_BUTTON_SIZE;
	};

	struct SLayout
	{
		SMetrics m_Metrics{};
		bool m_HasTarget = false;
		CUIRect m_Highlight{};
		CUIRect m_aDim[4]{};
		CUIRect m_Card{};
		CUIRect m_StepLabel{};
		CUIRect m_CloseButton{};
		CUIRect m_Title{};
		CUIRect m_Body{};
		CUIRect m_Footer{};
		CUIRect m_Secondary{};
		CUIRect m_Primary{};
		float m_ContentWidth = 0.0f;
	};

	inline float Extent(float Value)
	{
		return std::isfinite(Value) ? std::max(0.0f, Value) : 0.0f;
	}

	inline float LineHeight(float FontSize)
	{
		return Extent(FontSize) * ui_token::onboarding::LINE_HEIGHT_RATIO;
	}

	inline float TextLineSpacing(float FontSize)
	{
		return Extent(FontSize) * ui_token::onboarding::LINE_SPACING_RATIO;
	}

	inline SMetrics ResolveMetrics(const CUIRect &Viewport)
	{
		const float Scale = std::clamp(Extent(Viewport.h) / BASE_VIEWPORT_HEIGHT, MIN_UI_SCALE, 1.0f);
		SMetrics M;
		M.m_Scale = Scale;
		M.m_ViewportMargin *= Scale;
		M.m_CardPadding *= Scale;
		M.m_TitleSize *= Scale;
		M.m_BodySize *= Scale;
		M.m_SmallSize *= Scale;
		M.m_ButtonHeight *= Scale;
		M.m_ButtonGap *= Scale;
		M.m_HeaderGap *= Scale;
		M.m_TitleGap *= Scale;
		M.m_BodyGap *= Scale;
		M.m_CardGap *= Scale;
		M.m_TargetPadding *= Scale;
		M.m_HighlightBorderWidth *= Scale;
		M.m_CloseButtonSize *= Scale;
		return M;
	}

	inline float ResolveCardWidth(const CUIRect &Viewport, const SMetrics &M)
	{
		const float MaxWidth = Extent(Viewport.w) - 2.0f * M.m_ViewportMargin;
		return std::max(0.0f, std::min(CARD_MAX_WIDTH * M.m_Scale, MaxWidth));
	}

	inline float ContentWidth(const CUIRect &Viewport, const SMetrics &M)
	{
		return Extent(ResolveCardWidth(Viewport, M) - 2.0f * M.m_CardPadding);
	}

	inline CUIRect ExpandRect(const CUIRect &Rect, float Pad)
	{
		return {Rect.x - Pad, Rect.y - Pad, Rect.w + 2.0f * Pad, Rect.h + 2.0f * Pad};
	}

	inline CUIRect InterpolateRect(const CUIRect &From, const CUIRect &To, float Amount)
	{
		const float T = std::clamp(Amount, 0.0f, 1.0f);
		return {
			From.x + (To.x - From.x) * T,
			From.y + (To.y - From.y) * T,
			From.w + (To.w - From.w) * T,
			From.h + (To.h - From.h) * T};
	}

	inline void BuildDimRects(const CUIRect &Viewport, const CUIRect &Highlight, CUIRect aDim[4])
	{
		const float ScreenRight = Viewport.x + Extent(Viewport.w);
		const float ScreenBottom = Viewport.y + Extent(Viewport.h);
		aDim[0] = {Viewport.x, Viewport.y, Extent(Viewport.w), Extent(Highlight.y - Viewport.y)};
		aDim[1] = {Viewport.x, Highlight.y + Highlight.h, Extent(Viewport.w), Extent(ScreenBottom - (Highlight.y + Highlight.h))};
		aDim[2] = {Viewport.x, Highlight.y, Extent(Highlight.x - Viewport.x), Highlight.h};
		aDim[3] = {Highlight.x + Highlight.w, Highlight.y, Extent(ScreenRight - (Highlight.x + Highlight.w)), Highlight.h};
	}

	inline constexpr int ROUNDED_CUTOUT_CORNER_SEGMENTS = 12;

	// 圆角亮区外的四个角块；暗层原先只挖方形缺口，四角会在圆角边框外露白。
	struct SCutoutTriangle
	{
		vec2 m_Corner;
		vec2 m_PointA;
		vec2 m_PointB;
	};

	inline int BuildRoundedCutoutCornerTriangles(const CUIRect &Highlight, float Radius, SCutoutTriangle *pOut, int MaxOut)
	{
		if(pOut == nullptr || Highlight.w <= 0.0f || Highlight.h <= 0.0f)
			return 0;
		const float R = std::min(Radius, std::min(Highlight.w, Highlight.h) * 0.5f);
		if(R <= 0.0f)
			return 0;
		const int Needed = 4 * ROUNDED_CUTOUT_CORNER_SEGMENTS;
		if(MaxOut < Needed)
			return 0;
		const struct
		{
			vec2 m_Corner;
			vec2 m_Center;
			float m_StartAngle;
		} aCorners[4] = {
			{{Highlight.x, Highlight.y}, {Highlight.x + R, Highlight.y + R}, 3.14159265358979f},
			{{Highlight.x + Highlight.w, Highlight.y}, {Highlight.x + Highlight.w - R, Highlight.y + R}, 1.5f * 3.14159265358979f},
			{{Highlight.x + Highlight.w, Highlight.y + Highlight.h}, {Highlight.x + Highlight.w - R, Highlight.y + Highlight.h - R}, 0.0f},
			{{Highlight.x, Highlight.y + Highlight.h}, {Highlight.x + R, Highlight.y + Highlight.h - R}, 0.5f * 3.14159265358979f},
		};
		constexpr float Step = 0.5f * 3.14159265358979f / ROUNDED_CUTOUT_CORNER_SEGMENTS;
		int Count = 0;
		for(const auto &Corner : aCorners)
		{
			for(int i = 0; i < ROUNDED_CUTOUT_CORNER_SEGMENTS; ++i)
			{
				const float A0 = Corner.m_StartAngle + Step * i;
				const float A1 = A0 + Step;
				pOut[Count++] = {
					Corner.m_Corner,
					{Corner.m_Center.x + std::cos(A0) * R, Corner.m_Center.y + std::sin(A0) * R},
					{Corner.m_Center.x + std::cos(A1) * R, Corner.m_Center.y + std::sin(A1) * R}};
			}
		}
		return Count;
	}

	inline float OverlapArea(const CUIRect &A, const CUIRect &B)
	{
		const float Left = std::max(A.x, B.x);
		const float Top = std::max(A.y, B.y);
		const float Right = std::min(A.x + A.w, B.x + B.w);
		const float Bottom = std::min(A.y + A.h, B.y + B.h);
		return Extent(Right - Left) * Extent(Bottom - Top);
	}

	inline SLayout BuildLayout(const CUIRect &Viewport, const CUIRect *pTarget, const SMetrics &M, float TitleHeight, float BodyHeight)
	{
		SLayout L;
		L.m_Metrics = M;

		const float ScreenW = Extent(Viewport.w);
		const float ScreenH = Extent(Viewport.h);
		const float ScreenRight = Viewport.x + ScreenW;
		const float ScreenBottom = Viewport.y + ScreenH;
		const float CardWidth = ResolveCardWidth(Viewport, M);
		const float InWidth = ContentWidth(Viewport, M);
		L.m_ContentWidth = InWidth;

		if(pTarget != nullptr && pTarget->w > 0.0f && pTarget->h > 0.0f)
		{
			const CUIRect Expanded = ExpandRect(*pTarget, M.m_TargetPadding);
			const float Left = std::clamp(Expanded.x, Viewport.x, ScreenRight);
			const float Top = std::clamp(Expanded.y, Viewport.y, ScreenBottom);
			const float Right = std::clamp(Expanded.x + Expanded.w, Left, ScreenRight);
			const float Bottom = std::clamp(Expanded.y + Expanded.h, Top, ScreenBottom);
			L.m_Highlight = {Left, Top, Right - Left, Bottom - Top};
			L.m_HasTarget = L.m_Highlight.w > 0.5f && L.m_Highlight.h > 0.5f;
		}

		const float HeaderHeight = std::max(LineHeight(M.m_SmallSize), M.m_CloseButtonSize);
		const float TitleH = std::max(Extent(TitleHeight), LineHeight(M.m_TitleSize));
		const float BodyH = std::max(Extent(BodyHeight), LineHeight(M.m_BodySize));
		const float FixedHeight = 2.0f * M.m_CardPadding + HeaderHeight + M.m_HeaderGap + TitleH + M.m_TitleGap + M.m_BodyGap + M.m_ButtonHeight;
		const float MaxCardHeight = std::max(0.0f, ScreenH - 2.0f * M.m_ViewportMargin);
		const float CardHeight = std::min(MaxCardHeight, FixedHeight + BodyH);
		const float ActualBodyHeight = std::max(0.0f, CardHeight - FixedHeight);

		const float MinX = Viewport.x + M.m_ViewportMargin;
		const float MaxX = std::max(MinX, ScreenRight - M.m_ViewportMargin - CardWidth);
		const float MinY = Viewport.y + M.m_ViewportMargin;
		const float MaxY = std::max(MinY, ScreenBottom - M.m_ViewportMargin - CardHeight);
		const auto ClampPos = [&](float X, float Y) {
			return std::pair<float, float>{std::clamp(X, MinX, MaxX), std::clamp(Y, MinY, MaxY)};
		};

		float CardX = Viewport.x + (ScreenW - CardWidth) * 0.5f;
		float CardY = Viewport.y + (ScreenH - CardHeight) * 0.5f;
		if(L.m_HasTarget)
		{
			const CUIRect &H = L.m_Highlight;
			const std::pair<float, float> Candidates[] = {
				ClampPos(H.x + H.w + M.m_CardGap, H.y + (H.h - CardHeight) * 0.5f),
				ClampPos(H.x - M.m_CardGap - CardWidth, H.y + (H.h - CardHeight) * 0.5f),
				ClampPos(H.x + (H.w - CardWidth) * 0.5f, H.y + H.h + M.m_CardGap),
				ClampPos(H.x + (H.w - CardWidth) * 0.5f, H.y - M.m_CardGap - CardHeight),
				ClampPos(Viewport.x + (ScreenW - CardWidth) * 0.5f, ScreenBottom - M.m_ViewportMargin - CardHeight),
				ClampPos(Viewport.x + (ScreenW - CardWidth) * 0.5f, Viewport.y + M.m_ViewportMargin),
				ClampPos(Viewport.x + (ScreenW - CardWidth) * 0.5f, Viewport.y + (ScreenH - CardHeight) * 0.5f),
			};
			float BestOverlap = -1.0f;
			for(const auto &Candidate : Candidates)
			{
				const CUIRect Card{Candidate.first, Candidate.second, CardWidth, CardHeight};
				const float Overlap = OverlapArea(Card, H);
				if(BestOverlap < 0.0f || Overlap < BestOverlap)
				{
					BestOverlap = Overlap;
					CardX = Candidate.first;
					CardY = Candidate.second;
				}
			}
		}
		L.m_Card = {CardX, CardY, CardWidth, CardHeight};

		const float InnerX = CardX + M.m_CardPadding;
		const float InnerY = CardY + M.m_CardPadding;
		const float InnerBottom = CardY + CardHeight - M.m_CardPadding;
		const float CloseSize = std::min(M.m_CloseButtonSize, HeaderHeight);
		L.m_StepLabel = {InnerX, InnerY, std::max(0.0f, InWidth - CloseSize - M.m_HeaderGap), HeaderHeight};
		L.m_CloseButton = {InnerX + InWidth - CloseSize, InnerY + (HeaderHeight - CloseSize) * 0.5f, CloseSize, CloseSize};

		float Y = InnerY + HeaderHeight + M.m_HeaderGap;
		L.m_Title = {InnerX, Y, InWidth, TitleH};
		Y += TitleH + M.m_TitleGap;
		L.m_Body = {InnerX, Y, InWidth, std::min(ActualBodyHeight, std::max(0.0f, InnerBottom - M.m_ButtonHeight - M.m_BodyGap - Y))};
		const float FooterY = std::max(InnerY, InnerBottom - M.m_ButtonHeight);
		const float BodyRoom = std::max(0.0f, FooterY - M.m_BodyGap - Y);
		L.m_Body.h = std::min(L.m_Body.h, BodyRoom);
		L.m_Footer = {InnerX, FooterY, InWidth, M.m_ButtonHeight};
		const float ButtonWidth = std::max(0.0f, (InWidth - M.m_ButtonGap) * 0.5f);
		L.m_Secondary = {InnerX, FooterY, ButtonWidth, M.m_ButtonHeight};
		L.m_Primary = {InnerX + ButtonWidth + M.m_ButtonGap, FooterY, std::max(0.0f, InWidth - ButtonWidth - M.m_ButtonGap), M.m_ButtonHeight};

		if(L.m_HasTarget)
			BuildDimRects(Viewport, L.m_Highlight, L.m_aDim);
		return L;
	}
} // namespace qm_onboarding

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_ONBOARDING_UI_H
