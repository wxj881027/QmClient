#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_FIRST_LAUNCH_UI_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_FIRST_LAUNCH_UI_H

#include <game/client/QmUi/UiTokens.h>
#include <game/client/ui_rect.h>

#include <algorithm>
#include <cmath>

// 首次启动欢迎页（语言选择之后的昵称与教学引导）的纯几何布局。
// 视口、排版度量与文字实测高度进来，所有矩形出去；渲染与单元测试共用同一份，
// 不在渲染函数里再写坐标或重复测量宽度。
namespace qm_first_launch
{
	inline constexpr float CARD_MAX_WIDTH = ui_token::first_launch::CARD_MAX_WIDTH;
	inline constexpr float VIEWPORT_MARGIN = ui_token::first_launch::VIEWPORT_MARGIN;
	inline constexpr float BASE_VIEWPORT_HEIGHT = ui_token::first_launch::BASE_VIEWPORT_HEIGHT;
	inline constexpr float MIN_UI_SCALE = ui_token::first_launch::MIN_UI_SCALE;

	struct SMetrics
	{
		float m_Scale = 1.0f;
		float m_CardPadding = ui_token::first_launch::CARD_PADDING;
		float m_TitleSize = ui_token::first_launch::TITLE_FONT_SIZE;
		float m_BodySize = ui_token::first_launch::BODY_FONT_SIZE;
		float m_SmallSize = ui_token::first_launch::SMALL_FONT_SIZE;
		float m_LabelSize = ui_token::first_launch::LABEL_FONT_SIZE;
		float m_ControlHeight = ui_token::first_launch::CONTROL_HEIGHT;
		float m_ButtonHeight = ui_token::first_launch::BUTTON_HEIGHT;
		float m_ButtonMinWidth = ui_token::first_launch::BUTTON_MIN_WIDTH;
		float m_ButtonGap = ui_token::first_launch::BUTTON_GAP;
		float m_TitleGap = ui_token::first_launch::TITLE_GAP;
		float m_BlockGap = ui_token::first_launch::BLOCK_GAP;
		float m_SectionGap = ui_token::first_launch::SECTION_GAP;
		float m_FooterGap = ui_token::first_launch::FOOTER_GAP;
		float m_HintPadding = ui_token::first_launch::HINT_PADDING;
		float m_TipAccentWidth = ui_token::first_launch::TIP_ACCENT_WIDTH;
		float m_TipAccentInset = ui_token::first_launch::TIP_ACCENT_INSET;
		float m_PanelPadding = ui_token::settings::CARD_PADDING;
		float m_FormRowGap = ui_token::spacing::MD;
		float m_InnerGap = ui_token::spacing::XS;
		float m_LabelColumnWidth = ui_token::first_launch::LABEL_COLUMN_WIDTH;
		float m_LabelGap = ui_token::first_launch::LABEL_GAP;
		float m_NameFieldMinWidth = ui_token::first_launch::NAME_FIELD_MIN_WIDTH;
		float m_ToggleGap = ui_token::first_launch::TOGGLE_GAP;
		float m_ToggleHeight = ui_token::first_launch::TOGGLE_HEIGHT;
	};

	struct SMeasurements
	{
		float m_IntroHeight = 0.0f;
		float m_TipHeight = 0.0f;
		float m_RecommendHeight = 0.0f;
		float m_NameLabelHeight = 0.0f;
		float m_ToggleLabelHeight = 0.0f;
		float m_ToggleHintHeight = 0.0f;
		float m_PrimaryButtonWidth = 0.0f;
		float m_SecondaryButtonWidth = 0.0f;
	};

	struct SLayout
	{
		SMetrics m_Metrics{};
		CUIRect m_Card{};
		CUIRect m_Title{};
		CUIRect m_BodyViewport{};
		CUIRect m_Intro{};
		CUIRect m_TipBand{};
		CUIRect m_TipAccent{};
		CUIRect m_TipText{};
		CUIRect m_Recommend{};
		CUIRect m_FormPanel{};
		CUIRect m_NameLabel{};
		CUIRect m_NameField{};
		CUIRect m_ToggleRow{};
		CUIRect m_ToggleLabel{};
		CUIRect m_ToggleHint{};
		CUIRect m_ToggleControl{};
		CUIRect m_SecondaryButton{};
		CUIRect m_PrimaryButton{};
		float m_ContentWidth = 0.0f;
		float m_BodyContentHeight = 0.0f;
		bool m_Scrollable = false;
		bool m_StackButtons = false;
		bool m_NameStacked = false;
	};

	inline float Extent(float Value)
	{
		return std::isfinite(Value) ? std::max(0.0f, Value) : 0.0f;
	}

	inline float LineHeight(float FontSize)
	{
		return Extent(FontSize) * ui_token::first_launch::LINE_HEIGHT_RATIO;
	}

	// 多行正文行距：SLabelProperties::m_LineSpacing 表示字号之上额外增加的间隙，
	// 测量与绘制共用同一值。
	inline float TextLineSpacing(float FontSize)
	{
		return Extent(FontSize) * ui_token::first_launch::LINE_SPACING_RATIO;
	}

	inline SMetrics ResolveMetrics(const CUIRect &Viewport)
	{
		// 虚拟屏高由 UI 缩放决定：按视口高度收缩，保证 200% 界面缩放下排版仍有可读的物理字号。
		const float Scale = std::clamp(Extent(Viewport.h) / BASE_VIEWPORT_HEIGHT, MIN_UI_SCALE, 1.0f);
		SMetrics M;
		M.m_Scale = Scale;
		M.m_CardPadding *= Scale;
		M.m_TitleSize = ui_token::first_launch::TITLE_FONT_SIZE * Scale;
		M.m_BodySize = ui_token::first_launch::BODY_FONT_SIZE * Scale;
		M.m_SmallSize = ui_token::first_launch::SMALL_FONT_SIZE * Scale;
		M.m_LabelSize = ui_token::first_launch::LABEL_FONT_SIZE * Scale;
		M.m_ControlHeight = ui_token::first_launch::CONTROL_HEIGHT * Scale;
		M.m_ButtonHeight = ui_token::first_launch::BUTTON_HEIGHT * Scale;
		M.m_ButtonMinWidth = ui_token::first_launch::BUTTON_MIN_WIDTH * Scale;
		M.m_ButtonGap *= Scale;
		M.m_TitleGap *= Scale;
		M.m_BlockGap *= Scale;
		M.m_SectionGap *= Scale;
		M.m_FooterGap *= Scale;
		M.m_HintPadding *= Scale;
		M.m_TipAccentWidth *= Scale;
		M.m_TipAccentInset *= Scale;
		M.m_PanelPadding *= Scale;
		M.m_FormRowGap *= Scale;
		M.m_InnerGap *= Scale;
		M.m_LabelColumnWidth *= Scale;
		M.m_LabelGap *= Scale;
		M.m_NameFieldMinWidth *= Scale;
		M.m_ToggleGap *= Scale;
		M.m_ToggleHeight *= Scale;
		return M;
	}

	inline float ResolveCardWidth(const CUIRect &Viewport, const SMetrics &M)
	{
		const float MaxWidth = std::max(0.0f, Extent(Viewport.w) - 2.0f * VIEWPORT_MARGIN * M.m_Scale);
		return std::min(CARD_MAX_WIDTH * M.m_Scale, MaxWidth);
	}

	inline float ContentWidth(const CUIRect &Viewport, const SMetrics &M)
	{
		return std::max(0.0f, ResolveCardWidth(Viewport, M) - 2.0f * M.m_CardPadding);
	}

	inline float FormContentWidth(const CUIRect &Viewport, const SMetrics &M)
	{
		return std::max(0.0f, ContentWidth(Viewport, M) - 2.0f * M.m_PanelPadding);
	}

	inline bool NameRowSideBySide(const CUIRect &Viewport, const SMetrics &M)
	{
		return FormContentWidth(Viewport, M) >= M.m_LabelColumnWidth + M.m_LabelGap + M.m_NameFieldMinWidth;
	}

	// 开关轨道宽与 ui_widget::ResolveBooleanControlLayout 同源：轨道高取行高，宽度至少 SwitchMinWidth。
	inline float ToggleControlWidth(const SMetrics &M)
	{
		return std::max(ui_token::control::SwitchMinWidth(M.m_LabelSize), M.m_ToggleHeight * ui_token::control::SwitchTrackAspect());
	}

	inline float ToggleTextWidth(const CUIRect &Viewport, const SMetrics &M)
	{
		return std::max(0.0f, FormContentWidth(Viewport, M) - ToggleControlWidth(M) - M.m_ToggleGap);
	}

	inline float NameLabelMeasureWidth(const CUIRect &Viewport, const SMetrics &M)
	{
		return NameRowSideBySide(Viewport, M) ? M.m_LabelColumnWidth : FormContentWidth(Viewport, M);
	}

	// 文字块在提示条内的可用宽度：左侧让给强调竖条与间距，右侧留一档内边距。
	inline float TipTextWidth(const CUIRect &Viewport, const SMetrics &M)
	{
		return std::max(0.0f, ContentWidth(Viewport, M) - M.m_TipAccentWidth - M.m_HintPadding);
	}

	inline SLayout BuildLayout(const CUIRect &Viewport, const SMetrics &M, const SMeasurements &Meas)
	{
		SLayout L;
		L.m_Metrics = M;

		const float ViewW = Extent(Viewport.w);
		const float ViewH = Extent(Viewport.h);
		const float CardWidth = ResolveCardWidth(Viewport, M);
		const float InWidth = ContentWidth(Viewport, M);
		L.m_ContentWidth = InWidth;

		const float TitleHeight = LineHeight(M.m_TitleSize);
		const float IntroHeight = std::max(Extent(Meas.m_IntroHeight), LineHeight(M.m_BodySize));
		const float TipHeight = std::max(Extent(Meas.m_TipHeight), LineHeight(M.m_SmallSize));
		const float RecommendHeight = std::max(Extent(Meas.m_RecommendHeight), LineHeight(M.m_SmallSize));
		const float LabelLineHeight = LineHeight(M.m_LabelSize);
		const float ToggleLabelHeight = std::max(Extent(Meas.m_ToggleLabelHeight), LabelLineHeight);
		const float ToggleHintHeight = std::max(Extent(Meas.m_ToggleHintHeight), LineHeight(M.m_SmallSize));

		L.m_NameStacked = !NameRowSideBySide(Viewport, M);
		const float NameLabelHeight = std::max(Extent(Meas.m_NameLabelHeight), LabelLineHeight);
		const float NameRowHeight = L.m_NameStacked ? NameLabelHeight + M.m_InnerGap + M.m_ControlHeight : std::max(M.m_ControlHeight, LabelLineHeight);
		const float ToggleControlW = std::min(FormContentWidth(Viewport, M), ToggleControlWidth(M));
		const float ToggleControlH = M.m_ToggleHeight;
		const float ToggleHeadHeight = std::max(ToggleLabelHeight, ToggleControlH);
		const float ToggleRowHeight = ToggleHeadHeight + M.m_InnerGap + ToggleHintHeight;
		const float FormHeight = 2.0f * M.m_PanelPadding + NameRowHeight + M.m_FormRowGap + ToggleRowHeight;

		const float BodyContentHeight = IntroHeight + M.m_BlockGap +
						(TipHeight + 2.0f * M.m_HintPadding) + M.m_BlockGap +
						RecommendHeight + M.m_SectionGap + FormHeight;
		L.m_BodyContentHeight = BodyContentHeight;

		const float PrimaryW = std::min(InWidth, std::max(M.m_ButtonMinWidth, Extent(Meas.m_PrimaryButtonWidth)));
		const float SecondaryW = std::min(InWidth, std::max(M.m_ButtonMinWidth, Extent(Meas.m_SecondaryButtonWidth)));
		L.m_StackButtons = InWidth < PrimaryW + SecondaryW + M.m_ButtonGap;
		const float FooterHeight = L.m_StackButtons ? 2.0f * M.m_ButtonHeight + M.m_ButtonGap : M.m_ButtonHeight;

		const float FixedChrome = 2.0f * M.m_CardPadding + TitleHeight + M.m_TitleGap + M.m_FooterGap + FooterHeight;
		const float MaxCardHeight = std::max(0.0f, ViewH - 2.0f * VIEWPORT_MARGIN * M.m_Scale);
		const float CardHeight = std::min(MaxCardHeight, FixedChrome + BodyContentHeight);
		L.m_Card = {
			Viewport.x + (ViewW - CardWidth) * 0.5f,
			Viewport.y + (ViewH - CardHeight) * 0.5f,
			CardWidth,
			CardHeight};

		const float Left = L.m_Card.x + M.m_CardPadding;
		const float Top = L.m_Card.y + M.m_CardPadding;
		const float CardBottom = L.m_Card.y + L.m_Card.h;

		L.m_Title = {Left, Top, InWidth, TitleHeight};

		const float BodyTop = Top + TitleHeight + M.m_TitleGap;
		const float FooterY = std::max(Top, CardBottom - M.m_CardPadding - FooterHeight);
		const float BodyBottom = std::max(BodyTop, FooterY - M.m_FooterGap);
		const float BodyViewportHeight = std::max(0.0f, BodyBottom - BodyTop);
		L.m_BodyViewport = {Left, BodyTop, InWidth, BodyViewportHeight};
		L.m_Scrollable = BodyContentHeight > BodyViewportHeight + 0.5f;

		float Y = BodyTop;
		L.m_Intro = {Left, Y, InWidth, IntroHeight};
		Y += IntroHeight + M.m_BlockGap;

		L.m_TipBand = {Left, Y, InWidth, TipHeight + 2.0f * M.m_HintPadding};
		L.m_TipAccent = {Left, Y + M.m_TipAccentInset, M.m_TipAccentWidth, std::max(0.0f, L.m_TipBand.h - 2.0f * M.m_TipAccentInset)};
		L.m_TipText = {Left + M.m_TipAccentWidth + M.m_HintPadding, Y + M.m_HintPadding, TipTextWidth(Viewport, M), TipHeight};
		Y += L.m_TipBand.h + M.m_BlockGap;

		L.m_Recommend = {Left, Y, InWidth, RecommendHeight};
		Y += RecommendHeight + M.m_SectionGap;

		L.m_FormPanel = {Left, Y, InWidth, FormHeight};
		const float FormInnerW = FormContentWidth(Viewport, M);
		const float FormX = Left + M.m_PanelPadding;
		const float FormY = Y + M.m_PanelPadding;

		if(L.m_NameStacked)
		{
			L.m_NameLabel = {FormX, FormY, FormInnerW, NameLabelHeight};
			L.m_NameField = {FormX, FormY + NameLabelHeight + M.m_InnerGap, FormInnerW, M.m_ControlHeight};
		}
		else
		{
			const float FieldX = FormX + M.m_LabelColumnWidth + M.m_LabelGap;
			L.m_NameLabel = {FormX, FormY, M.m_LabelColumnWidth, NameRowHeight};
			L.m_NameField = {FieldX, FormY + (NameRowHeight - M.m_ControlHeight) * 0.5f, std::max(0.0f, FormX + FormInnerW - FieldX), M.m_ControlHeight};
		}

		const float ToggleY = FormY + NameRowHeight + M.m_FormRowGap;
		L.m_ToggleRow = {FormX, ToggleY, FormInnerW, ToggleRowHeight};
		L.m_ToggleLabel = {FormX, ToggleY, std::max(0.0f, ToggleTextWidth(Viewport, M)), ToggleLabelHeight};
		L.m_ToggleHint = {FormX, ToggleY + ToggleHeadHeight + M.m_InnerGap, std::max(0.0f, ToggleTextWidth(Viewport, M)), ToggleHintHeight};
		L.m_ToggleControl = {
			FormX + std::max(0.0f, FormInnerW - ToggleControlW),
			ToggleY,
			ToggleControlW,
			ToggleControlH};

		if(L.m_StackButtons)
		{
			L.m_SecondaryButton = {Left, FooterY, InWidth, M.m_ButtonHeight};
			L.m_PrimaryButton = {Left, FooterY + M.m_ButtonHeight + M.m_ButtonGap, InWidth, M.m_ButtonHeight};
		}
		else
		{
			const float PrimaryX = Left + InWidth - PrimaryW;
			L.m_PrimaryButton = {PrimaryX, FooterY, PrimaryW, M.m_ButtonHeight};
			L.m_SecondaryButton = {PrimaryX - M.m_ButtonGap - SecondaryW, FooterY, SecondaryW, M.m_ButtonHeight};
		}

		// 极端低高度视口：页脚夹回卡片内，避免越出可视区域。
		const auto ClampToCardVertical = [&](CUIRect &Rect) {
			const float CardTop = L.m_Card.y;
			const float CardBottomEdge = L.m_Card.y + L.m_Card.h;
			const float ClampedTop = std::clamp(Rect.y, CardTop, CardBottomEdge);
			const float ClampedBottom = std::clamp(Rect.y + Rect.h, ClampedTop, CardBottomEdge);
			Rect.y = ClampedTop;
			Rect.h = ClampedBottom - ClampedTop;
		};
		ClampToCardVertical(L.m_SecondaryButton);
		ClampToCardVertical(L.m_PrimaryButton);

		return L;
	}
}

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_FIRST_LAUNCH_UI_H
