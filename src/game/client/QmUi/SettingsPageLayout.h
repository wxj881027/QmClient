/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_QMUI_SETTINGSPAGELAYOUT_H
#define GAME_CLIENT_QMUI_SETTINGSPAGELAYOUT_H

#include "QmUiFormFactor.h"
#include "UiCacheQuantization.h"
#include "UiTokens.h"

#include <base/color.h>
#include <base/math.h>

#include <generated/protocol.h>

#include <game/client/ui_rect.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

struct SSettingsPageLayoutFrame
{
	CUIRect m_PageRect;
	CUIRect m_UnreservedScrollViewport;
	CUIRect m_ScrollViewport;
	CUIRect m_ContentViewport;
	CUIRect m_SubTabRect;
	CUIRect m_aColumns[2];
	float m_CardGap = 0.0f;
	bool m_TwoColumns = false;
	bool m_SidebarOnLeft = false;
	bool m_SidebarCollapsed = false;
};

struct SSettingsShellLayoutFrame
{
	CUIRect m_ShellRect;
	CUIRect m_ContentPanelRect;
	CUIRect m_ContentRect;
	CUIRect m_TabBarRect;
	CUIRect m_RestartBarRect;
	CUIRect m_ScrollViewport;
	CUIRect m_aColumns[2];
	float m_TabBarWidth = 0.0f;
	float m_UiScale = 1.0f;
	float m_CardGap = 0.0f;
	bool m_TwoColumns = false;
	bool m_SidebarOnLeft = false;
	bool m_SidebarCollapsed = false;
};

enum class ESettingsSecondaryPanelKind
{
	LIBRARY,
	NEWS,
	UPDATE,
};

// 共享布局策略沿用各用途原有尺寸；狭小视口仍夹在可用范围内。
inline CUIRect ResolveSettingsSecondaryPanelRect(const CUIRect &Viewport, const ESettingsSecondaryPanelKind Kind = ESettingsSecondaryPanelKind::LIBRARY, const float UiScale = 1.0f)
{
	const float Scale = std::clamp(UiScale, 0.5f, 2.0f);
	float Width;
	float Height;
	if(Kind == ESettingsSecondaryPanelKind::NEWS)
	{
		Width = std::min(ui_token::secondary_panel::NEWS_WIDTH * Scale, std::max(0.0f, Viewport.w - 2.0f * ui_token::spacing::LG));
		Height = std::max(0.0f, Viewport.h - 4.0f * ui_token::spacing::LG);
	}
	else if(Kind == ESettingsSecondaryPanelKind::UPDATE)
	{
		const float Padding = std::min(ui_token::spacing::LG * Scale, std::max(0.0f, Viewport.w) * 0.04f);
		Width = std::min(ui_token::secondary_panel::UPDATE_WIDTH * Scale, std::max(0.0f, Viewport.w - 2.0f * Padding));
		// 发布说明通常很长，高度与公告面板一致占满可用视口，不再使用固定扁窗。
		Height = std::max(0.0f, Viewport.h - 4.0f * ui_token::spacing::LG);
	}
	else
	{
		Width = std::min(ui_token::secondary_panel::LIBRARY_WIDTH, std::max(0.0f, Viewport.w) * ui_token::secondary_panel::LIBRARY_VIEWPORT_FRACTION);
		Height = std::min(ui_token::secondary_panel::LIBRARY_HEIGHT, std::max(0.0f, Viewport.h) * ui_token::secondary_panel::LIBRARY_VIEWPORT_FRACTION);
	}
	return CUIRect{Viewport.x + (Viewport.w - Width) * 0.5f, Viewport.y + (Viewport.h - Height) * 0.5f, Width, Height};
}

struct SSettingsSubTabLayoutFrame
{
	CUIRect m_TabBarRect;
	CUIRect m_ContentRect;
};

// 文本、预览和多行编辑器消费实际测量高度，不参与单行控件的高度策略。
inline void ConsumeSettingsMeasuredRow(CUIRect &Content, const float RowHeight, CUIRect *pRow)
{
	Content.HSplitTop(RowHeight, pRow, &Content);
}
inline float ResolveSettingsControlFontSize(const float BodySize)
{
	return std::max(ui_token::font::BODY, BodySize);
}

// 单行控件高度 = 正文 + 上下内边距，上下内边距由 control::PadY 从行高反查，
// 所以返回值恒满足 LineHeight = Body + 2 × PadY(LineHeight, Body)：控件内容在
// 框内永远垂直居中，调用点不再另写一套偏移常量。只有正文大过标准行高时才回落到
// settings::CONTROL_PADDING_Y 的历史最小内边距，保证这档高度与改动前逐位一致。
inline float ResolveSettingsControlHeight(const float BodySize, const float UiScale = 1.0f)
{
	const float RowHeight = std::clamp(ui_token::settings::ROW_HEIGHT * UiScale, ui_token::settings::MIN_ROW_HEIGHT, ui_token::settings::ROW_HEIGHT);
	const float Body = ResolveSettingsControlFontSize(BodySize);
	const float PaddingY = std::max(ui_token::settings::CONTROL_PADDING_Y, ui_token::control::PadY(RowHeight, Body));
	return std::max(RowHeight, Body + 2.0f * PaddingY);
}

struct SSettingsContentMetrics
{
	float m_UiScale = 1.0f;
	float m_LineHeight = ResolveSettingsControlHeight(ui_token::font::BODY);
	float m_BodySize = ui_token::font::BODY;
	float m_SmallSize = ui_token::font::SMALL;
	float m_HeadlineSize = ui_token::font::HEADLINE;
	float m_LineSpacing = ui_token::settings::ROW_GAP;
	float m_RowStep = ResolveSettingsControlHeight(ui_token::font::BODY) + ui_token::settings::ROW_GAP;
	float m_InputHeight = ResolveSettingsControlHeight(ui_token::font::BODY);
	float m_ButtonHeight = ResolveSettingsControlHeight(ui_token::font::BODY);
	float m_SectionGap = 2.0f * ui_token::settings::ROW_GAP;
	float m_BadgeHeight = ui_token::settings::BADGE_HEIGHT;
	float m_ListRowHeight = ui_token::settings::ROW_HEIGHT;
	float m_LabelWidth = 120.0f;
	float m_CardGap = ui_token::settings::CARD_GAP;
};

// 普通单行控件由公共 Metrics 决定高度，页面不能另外传入局部数值。
inline void ConsumeSettingsControlRow(CUIRect &Content, const SSettingsContentMetrics &Metrics, CUIRect *pRow)
{
	ConsumeSettingsMeasuredRow(Content, Metrics.m_LineHeight, pRow);
}

struct SSettingsCardDeckDisplayCycleState
{
	bool EnterPage(const int Page)
	{
		return EnterView((uint64_t)(uint32_t)Page);
	}

	bool EnterView(const uint64_t Key)
	{
		const bool StartCycle = !m_Visible || m_Key != Key;
		m_Visible = true;
		m_Key = Key;
		return StartCycle;
	}

	void LeaveSettings()
	{
		m_Visible = false;
	}

private:
	uint64_t m_Key = 0;
	bool m_Visible = false;
};

// 页面和当前子 Tab 共同定义一次 card deck 的可见视图。
// 子 Tab 改变时必须重新播放入场动画，但不能影响卡片在 model 中的持久化顺序。
inline uint64_t ResolveSettingsCardDisplayViewKey(const int Page, const int PlayerTab, const int AppearanceTab, const int TClientTab, const int QmClientTab, const int CreditsTab = 0, const int DdnetTab = 0, const int ControlsTab = 0)
{
	uint64_t Key = 1469598103934665603ULL;
	const auto Mix = [&Key](const int Value) {
		Key ^= static_cast<uint32_t>(Value) + 1u;
		Key *= 1099511628211ULL;
	};
	Mix(Page);
	Mix(PlayerTab);
	Mix(AppearanceTab);
	Mix(TClientTab);
	Mix(QmClientTab);
	Mix(CreditsTab);
	// DDNet 页的页内子页签（常规 / 网络补偿）也要算进视图 key，否则切子页签不重播入场。
	Mix(DdnetTab);
	Mix(ControlsTab);
	return Key;
}

inline uint64_t ResolveSettingsCardDefinitionsRevision(uint64_t DisplayCycle, uint64_t TextGeneration, float ContentWidth, uint64_t LayoutRevision = 0)
{
	const uint64_t QuantizedWidth = static_cast<uint64_t>(UiCacheNonnegativeBucket(ContentWidth, 100.0f));
	uint64_t Revision = 1469598103934665603ULL;
	const auto Mix = [&Revision](uint64_t Value) {
		Revision ^= Value;
		Revision *= 1099511628211ULL;
	};
	Mix(DisplayCycle);
	Mix(TextGeneration);
	Mix(QuantizedWidth);
	Mix(LayoutRevision);
	return Revision;
}

struct SSettingsConfigRowMetrics
{
	float m_ControlLineHeight = 0.0f;
	float m_ControlBlockHeight = 0.0f;
	float m_HelpGap = 0.0f;
	float m_RowHeight = 0.0f;
};

// 胶囊的最长选项宽度按文字、字号与字体版本缓存，稳定帧不重复测字。
class CSettingsChoiceWidthCache
{
	std::vector<std::string> m_vLabels;
	float m_FontSize = -1.0f;
	float m_Width = 0.0f;
	uint64_t m_FontRevision = 0;
	bool m_Initialized = false;

public:
	template<typename TMeasure>
	float Resolve(const std::vector<const char *> &vLabels, const float FontSize, const uint64_t FontRevision, TMeasure &&Measure) noexcept
	{
		return Resolve(vLabels.data(), vLabels.size(), FontSize, FontRevision, std::forward<TMeasure>(Measure));
	}

	template<typename TMeasure>
	float Resolve(const char *const *ppLabels, const size_t Count, const float FontSize, const uint64_t FontRevision, TMeasure &&Measure) noexcept
	{
		bool Changed = !m_Initialized || m_FontSize != FontSize || m_FontRevision != FontRevision || m_vLabels.size() != Count;
		for(size_t i = 0; !Changed && i < Count; ++i)
			Changed = m_vLabels[i] != (ppLabels[i] != nullptr ? ppLabels[i] : "");
		if(!Changed)
			return m_Width;
		try
		{
			std::vector<std::string> vLabels;
			vLabels.reserve(Count);
			float Width = 0.0f;
			for(size_t i = 0; i < Count; ++i)
			{
				vLabels.emplace_back(ppLabels[i] != nullptr ? ppLabels[i] : "");
				if(!vLabels.back().empty())
					Width = std::max(Width, Measure(vLabels.back().c_str(), FontSize));
			}
			// 标签、测量结果和字体键一并发布，失败时保持旧缓存并允许下帧重试。
			m_vLabels.swap(vLabels);
			m_Width = Width;
			m_FontSize = FontSize;
			m_FontRevision = FontRevision;
			m_Initialized = true;
		}
		catch(...)
		{
		}
		return m_Width;
	}
};

struct SSettingsRadioRowLayout
{
	CUIRect m_LabelRect{};
	CUIRect m_ButtonsRect{};
	float m_Height = 0.0f;
	bool m_UseDropdown = false;
};

// 字号放大会牵连行高、标签列宽和控制区宽度；只放大字号会立刻把卡片排版压坏
// （标签互相压行、控件变窄到点不中）。手机与桌面字号保持一致，排版靠单列适配。
constexpr float QM_SETTINGS_MOBILE_TEXT_SCALE = 1.0f;

// 设置页只对手机强制单列；平板/展开态折叠屏按实际内容宽度决定列数，窄屏仍会
// 自然落入单列。这样不会把“是否为移动端”误当成“是否为小屏”。
inline bool QmSettingsMobilePlatform()
{
	return QmUiPhoneLayout();
}

constexpr float ResolveSettingsTextScale(bool MobilePlatform)
{
	return MobilePlatform ? QM_SETTINGS_MOBILE_TEXT_SCALE : 1.0f;
}

inline float ResolveSettingsUiScale(const float ContentWidth)
{
	// 在窄窗口保留紧凑基线，并平滑过渡到 800px 处的标准缩放，避免跨阈值跳变。
	const float CompactBaseline = 0.78f + std::clamp((ContentWidth - 680.0f) / 120.0f, 0.0f, 1.0f) * 0.07f;
	return std::clamp(std::max(ContentWidth / 1000.0f, CompactBaseline), 0.78f, 1.0f);
}

inline float ResolveSettingsSmallFontSize(const float UiScale)
{
	return std::clamp(ui_token::font::SMALL * std::max(0.0f, UiScale), 9.0f, ui_token::font::SMALL);
}

inline SSettingsContentMetrics ResolveSettingsContentMetrics(const float ContentWidth, const float TextScale)
{
	SSettingsContentMetrics Metrics;
	// TextScale 只放大字号与行高，不改变密度缩放本身的语义：桌面传 1.0 时与旧行为逐位一致。
	const float Scale = std::max(0.01f, TextScale);
	Metrics.m_UiScale = ResolveSettingsUiScale(ContentWidth);
	Metrics.m_BodySize = std::clamp(ui_token::font::BODY * Metrics.m_UiScale * Scale, 10.0f * Scale, ui_token::font::BODY * Scale);
	// 所有单行控件共用高度；窄视口保留胶囊文字的可读下限和上下内边距。
	Metrics.m_LineHeight = ResolveSettingsControlHeight(Metrics.m_BodySize, Metrics.m_UiScale * Scale);
	Metrics.m_SmallSize = std::clamp(ResolveSettingsSmallFontSize(Metrics.m_UiScale) * Scale, 9.0f * Scale, ui_token::font::SMALL * Scale);
	Metrics.m_HeadlineSize = std::clamp(ui_token::font::HEADLINE * Metrics.m_UiScale * Scale, 12.0f * Scale, ui_token::font::HEADLINE * Scale);
	Metrics.m_LineSpacing = std::clamp(ui_token::settings::ROW_GAP * Metrics.m_UiScale * Scale, 3.0f * Scale, ui_token::settings::ROW_GAP * Scale);
	Metrics.m_RowStep = Metrics.m_LineHeight + Metrics.m_LineSpacing;
	Metrics.m_InputHeight = Metrics.m_LineHeight;
	Metrics.m_ButtonHeight = Metrics.m_LineHeight;
	Metrics.m_SectionGap = 2.0f * Metrics.m_LineSpacing;
	Metrics.m_BadgeHeight = std::max(12.0f, Metrics.m_LineHeight - Metrics.m_LineSpacing);
	Metrics.m_ListRowHeight = Metrics.m_RowStep;
	Metrics.m_CardGap = ui_token::settings::CARD_GAP * Metrics.m_UiScale;
	const float MinimumControlWidth = 160.0f * Metrics.m_UiScale;
	const float Gap = 8.0f * Metrics.m_UiScale;
	const float PreferredLabelWidth = ContentWidth * 0.32f;
	Metrics.m_LabelWidth = std::clamp(PreferredLabelWidth, 96.0f * Metrics.m_UiScale, std::max(96.0f * Metrics.m_UiScale, ContentWidth - MinimumControlWidth - Gap));
	return Metrics;
}

inline SSettingsContentMetrics ResolveSettingsContentMetrics(const float ContentWidth)
{
	return ResolveSettingsContentMetrics(ContentWidth, ResolveSettingsTextScale(QmSettingsMobilePlatform()));
}

inline float ResolveSettingsCardLabelWidth(const float CardContentWidth, const SSettingsContentMetrics &Metrics)
{
	const float Scale = Metrics.m_UiScale > 0.0f ? Metrics.m_UiScale : 1.0f;
	const float MinimumControlWidth = 160.0f * Scale;
	const float Gap = 8.0f * Scale;
	const float MinimumLabelWidth = 96.0f * Scale;
	const float PreferredLabelWidth = std::max(0.0f, CardContentWidth) * 0.32f;
	return std::min(std::max(0.0f, CardContentWidth) * 0.45f, std::clamp(PreferredLabelWidth, MinimumLabelWidth, std::max(MinimumLabelWidth, CardContentWidth - MinimumControlWidth - Gap)));
}

// 普通设置行只声明控件用途；同一用途由公共列布局决定宽度和对齐。
enum class ESettingsControlWidth
{
	NUMBER,
	SHORT_CHOICE,
	LONG_CHOICE,
	ACTION,
	FILL,
};

struct SSettingsControlRowLayout
{
	CUIRect m_LabelRect{};
	CUIRect m_ControlRect{};
};

inline float ResolveSettingsControlWidth(float AvailableWidth, const SSettingsContentMetrics &Metrics, ESettingsControlWidth Role, float MeasuredWidth = 0.0f)
{
	const float Available = std::max(0.0f, AvailableWidth);
	const float Scale = Metrics.m_UiScale > 0.0f ? Metrics.m_UiScale : 1.0f;
	if(Role == ESettingsControlWidth::NUMBER)
	{
		// 数值框沿用 26%、上限 128 的口径；行内单位统一预留一档计入下限，
		// 且不随当前行是否带单位变化，同一卡片里混合有无单位的数值行才能共用同一数值列宽。
		const float MinWidth = std::min(ui_token::settings::NUMBER_CONTROL_MAX_WIDTH,
			ui_token::settings::NUMBER_CONTROL_BASE_WIDTH + ui_token::settings::NUMBER_CONTROL_UNIT_RESERVE_WIDTH);
		return std::min(Available, std::clamp(Available * ui_token::settings::NUMBER_CONTROL_WIDTH_RATIO,
						   MinWidth, ui_token::settings::NUMBER_CONTROL_MAX_WIDTH));
	}
	if(Role == ESettingsControlWidth::SHORT_CHOICE)
		return std::min(Available, std::max(ui_token::settings::SHORT_CHOICE_MIN_WIDTH * Scale, MeasuredWidth));
	if(Role == ESettingsControlWidth::ACTION)
		return std::min(Available, std::max(ui_token::settings::ACTION_MIN_WIDTH * Scale, MeasuredWidth));
	return Available;
}

inline SSettingsControlRowLayout ResolveSettingsControlRowLayout(const CUIRect &Row, const SSettingsContentMetrics &Metrics, ESettingsControlWidth Role = ESettingsControlWidth::FILL, float MeasuredWidth = 0.0f)
{
	SSettingsControlRowLayout Layout;
	const float Width = std::max(0.0f, Row.w);
	const float LabelWidth = ResolveSettingsCardLabelWidth(Width, Metrics);
	const float Gap = std::min(std::max(0.0f, Metrics.m_LineSpacing), std::max(0.0f, Width - LabelWidth));
	const float ControlX = Row.x + LabelWidth + Gap;
	const float Available = std::max(0.0f, Row.x + Width - ControlX);
	const float ControlWidth = ResolveSettingsControlWidth(Available, Metrics, Role, MeasuredWidth);
	Layout.m_LabelRect = {Row.x, Row.y, LabelWidth, Row.h};
	Layout.m_ControlRect = {ControlX, Row.y, ControlWidth, Row.h};
	return Layout;
}

inline void SplitSettingsControlRow(const CUIRect &Row, const SSettingsContentMetrics &Metrics, CUIRect *pLabel, CUIRect *pControl, ESettingsControlWidth Role = ESettingsControlWidth::FILL, float MeasuredWidth = 0.0f)
{
	const auto Layout = ResolveSettingsControlRowLayout(Row, Metrics, Role, MeasuredWidth);
	if(pLabel != nullptr)
		*pLabel = Layout.m_LabelRect;
	if(pControl != nullptr)
		*pControl = Layout.m_ControlRect;
}

struct SControlsFooterLayout
{
	CUIRect m_Search;
	CUIRect m_Matches;
	CUIRect m_Undo;
	CUIRect m_Redo;
	CUIRect m_Reset;
};

inline SControlsFooterLayout ResolveControlsFooterLayout(CUIRect Row, const SSettingsContentMetrics &Metrics)
{
	SControlsFooterLayout Layout;
	const float Size = std::min(Row.h, Row.w / 6.0f);
	const float Gap = std::min(Metrics.m_LineSpacing, Size * 0.5f);
	const auto TakeButton = [&](CUIRect &Button) {
		Row.VSplitRight(Size, &Row, &Button);
		Button.HMargin((Row.h - Size) * 0.5f, &Button);
		Row.VSplitRight(Gap, &Row, nullptr);
	};
	TakeButton(Layout.m_Reset);
	TakeButton(Layout.m_Redo);
	TakeButton(Layout.m_Undo);
	const float SearchWidth = std::min(Metrics.m_BodySize * 22.0f, Row.w * 0.65f);
	Row.VSplitLeft(SearchWidth, &Layout.m_Search, &Row);
	Row.VSplitLeft(std::min(Row.w, Gap), nullptr, &Row);
	Row.VSplitLeft(std::min(Row.w, Metrics.m_BodySize * 12.0f), &Layout.m_Matches, nullptr);
	return Layout;
}

struct SSettingsChoiceLayout
{
	static constexpr int MAX_SEGMENTS = 16;
	std::array<CUIRect, MAX_SEGMENTS> m_aSlots{};
	int m_SegmentCount = 0;
	bool m_UseDropdown = false;
};

// 主控件填充余宽，同行短选项最多占一半，窄行不挤出父区域。
inline void SplitSettingsPairedControls(const CUIRect &Row, const SSettingsContentMetrics &Metrics, CUIRect *pPrimary, CUIRect *pSecondary)
{
	const float Available = std::max(0.0f, Row.w);
	const float Gap = std::min(std::max(0.0f, Metrics.m_LineSpacing), Available * 0.1f);
	const float SecondaryWidth = ResolveSettingsControlWidth((Available - Gap) * 0.5f, Metrics, ESettingsControlWidth::SHORT_CHOICE);
	const CUIRect Primary{Row.x, Row.y, Available - Gap - SecondaryWidth, Row.h};
	const CUIRect Secondary{Row.x + Primary.w + Gap, Row.y, SecondaryWidth, Row.h};
	if(pPrimary != nullptr)
		*pPrimary = Primary;
	if(pSecondary != nullptr)
		*pSecondary = Secondary;
}

struct SSettingsActionGroupLayout
{
	std::array<CUIRect, SSettingsChoiceLayout::MAX_SEGMENTS> m_aButtons{};
	int m_Count = 0;
};

enum class ESettingsActionGroupWidth
{
	FILL,
	CONTENT
};

// 纯按钮行默认等分填满；混合行显式按内容取宽。窄屏保留独立按钮，不新增行高。
inline SSettingsActionGroupLayout ResolveSettingsActionGroupLayout(const CUIRect &Row, int Count, const SSettingsContentMetrics &Metrics, float MeasuredWidth, ESettingsActionGroupWidth WidthPolicy = ESettingsActionGroupWidth::FILL)
{
	SSettingsActionGroupLayout Layout;
	if(Count <= 0 || Count > (int)Layout.m_aButtons.size())
		return Layout;
	Layout.m_Count = Count;
	const float Available = std::max(0.0f, Row.w);
	const float Gap = Count > 1 ? std::min(std::max(0.0f, Metrics.m_LineSpacing), Available / (2.0f * Count - 1.0f)) : 0.0f;
	const float SlotWidth = std::max(0.0f, Available - Gap * (Count - 1)) / Count;
	const float Width = WidthPolicy == ESettingsActionGroupWidth::FILL ? SlotWidth : ResolveSettingsControlWidth(SlotWidth, Metrics, ESettingsControlWidth::ACTION, MeasuredWidth);
	for(int Index = 0; Index < Count; ++Index)
		Layout.m_aButtons[Index] = {Row.x + Index * (Width + Gap), Row.y, Width, std::max(0.0f, Row.h)};
	return Layout;
}

struct SSettingsInputActionsLayout
{
	CUIRect m_Input{};
	SSettingsActionGroupLayout m_Actions;
};

// 输入同行的图标按行高取正方形；窄屏最多占一半，保留输入可用空间。
inline SSettingsInputActionsLayout ResolveSettingsInputActionsLayout(const CUIRect &Controls, int Count, const SSettingsContentMetrics &Metrics, float MeasuredActionWidth = -1.0f)
{
	SSettingsInputActionsLayout Layout;
	Layout.m_Input = Controls;
	Layout.m_Input.w = std::max(0.0f, Controls.w);
	if(Count <= 0 || Count > SSettingsChoiceLayout::MAX_SEGMENTS)
		return Layout;
	const float Gap = std::min(std::max(0.0f, Metrics.m_LineSpacing), Layout.m_Input.w * 0.1f);
	const float PreferredWidth = MeasuredActionWidth >= 0.0f ? MeasuredActionWidth : std::max(0.0f, Controls.h);
	const float ActionWidth = std::min(PreferredWidth * Count + Gap * (Count - 1), std::max(0.0f, Layout.m_Input.w - Gap) * 0.5f);
	Layout.m_Input.w = std::max(0.0f, Layout.m_Input.w - ActionWidth - Gap);
	const CUIRect Actions{Controls.x + Layout.m_Input.w + Gap, Controls.y, ActionWidth, Controls.h};
	Layout.m_Actions = ResolveSettingsActionGroupLayout(Actions, Count, Metrics, PreferredWidth, ESettingsActionGroupWidth::CONTENT);
	return Layout;
}

inline SSettingsChoiceLayout ResolveSettingsChoiceLayout(const CUIRect &Controls, const int Count, const float MeasuredOptionWidth, const bool AllowDropdown = true)
{
	SSettingsChoiceLayout Layout;
	if(Count <= 0)
		return Layout;
	const float MinimumWidth = std::max({72.0f, Controls.h * 3.0f, MeasuredOptionWidth});
	Layout.m_UseDropdown = AllowDropdown && (Count > SSettingsChoiceLayout::MAX_SEGMENTS || std::max(0.0f, Controls.w) / Count < MinimumWidth);
	if(!Layout.m_UseDropdown)
	{
		Layout.m_SegmentCount = Count;
		CUIRect Remaining = Controls;
		for(int i = 0; i < Count; ++i)
			Remaining.VSplitLeft(Remaining.w / (Count - i), &Layout.m_aSlots[i], &Remaining);
	}
	return Layout;
}

inline SSettingsConfigRowMetrics ResolveSettingsConfigRowMetrics(const bool Compact, const bool Stacked, const float LineHeight, const float RowSpacing, const float HelpHeight, const float ColorControlHeight, const float VerticalPadding)
{
	SSettingsConfigRowMetrics Metrics;
	Metrics.m_ControlLineHeight = std::max(std::max(0.0f, LineHeight), std::max(0.0f, ColorControlHeight));
	Metrics.m_ControlBlockHeight = Stacked ? std::max(0.0f, LineHeight) + std::max(0.0f, RowSpacing) + Metrics.m_ControlLineHeight : Metrics.m_ControlLineHeight;
	Metrics.m_HelpGap = Compact ? 0.0f : 2.0f;
	Metrics.m_RowHeight = std::max(0.0f, VerticalPadding) * 2.0f + Metrics.m_ControlBlockHeight;
	if(!Compact)
		Metrics.m_RowHeight += Metrics.m_HelpGap + std::max(0.0f, HelpHeight);
	return Metrics;
}

struct SSettingsConfigEntryLayout
{
	CUIRect m_Name;
	CUIRect m_Description;
	CUIRect m_Editor;
	CUIRect m_Reset;
	float m_Height = 0.0f;
	bool m_Stacked = false;
};

// 配置列表共用名称／说明、编辑、重置三列；不足一行时把编辑区移到说明下方。
inline SSettingsConfigEntryLayout ResolveSettingsConfigEntryLayout(const CUIRect &Area, const SSettingsContentMetrics &Metrics, bool Compact, float ResetWidth, float DescriptionHeight)
{
	SSettingsConfigEntryLayout Layout;
	const float Width = std::max(0.0f, Area.w);
	const float Padding = std::min(Metrics.m_LineSpacing, Width * 0.5f);
	const float InnerWidth = Width - Padding * 2.0f;
	const float Gap = std::min(Metrics.m_LineSpacing, InnerWidth * 0.25f);
	const float LineHeight = Metrics.m_LineHeight;
	const float ControlHeight = std::max(Metrics.m_InputHeight, Metrics.m_ButtonHeight);
	const float PreferredResetWidth = std::max(0.0f, ResetWidth);
	const float MinimumEditorWidth = 100.0f * Metrics.m_UiScale;
	const float MinimumNameWidth = 160.0f * Metrics.m_UiScale;
	Layout.m_Stacked = InnerWidth < MinimumNameWidth + MinimumEditorWidth + PreferredResetWidth + Gap * 2.0f;
	const float ControlWidth = Layout.m_Stacked ? InnerWidth : std::min(InnerWidth * 0.45f, 320.0f * Metrics.m_UiScale);
	const float NameWidth = Layout.m_Stacked ? InnerWidth : InnerWidth - ControlWidth - Gap;
	const float HelpHeight = Compact ? 0.0f : std::max(0.0f, DescriptionHeight);
	const float NameHeight = LineHeight + (Compact ? 0.0f : Gap + HelpHeight);
	Layout.m_Height = Padding * 2.0f + (Layout.m_Stacked ? NameHeight + Gap + ControlHeight : std::max(NameHeight, ControlHeight));
	Layout.m_Name = {Area.x + Padding, Area.y + Padding, NameWidth, LineHeight};
	Layout.m_Description = {Layout.m_Name.x, Layout.m_Name.y + LineHeight + Gap, NameWidth, HelpHeight};
	const float ControlX = Layout.m_Stacked ? Layout.m_Name.x : Area.x + Width - Padding - ControlWidth;
	const float ControlY = Layout.m_Stacked ? Area.y + Padding + NameHeight + Gap : Area.y + (Layout.m_Height - ControlHeight) * 0.5f;
	const float ActualResetWidth = std::min(PreferredResetWidth, std::max(0.0f, (ControlWidth - Gap) * 0.4f));
	Layout.m_Editor = {ControlX, ControlY, std::max(0.0f, ControlWidth - Gap - ActualResetWidth), ControlHeight};
	Layout.m_Reset = {Area.x + Width - Padding - ActualResetWidth, ControlY, ActualResetWidth, ControlHeight};
	return Layout;
}

inline float ResolveSettingsGridHeight(const int ItemCount, const int ItemsPerRow, const float RowHeight, const float RowSpacing)
{
	if(ItemCount <= 0 || ItemsPerRow <= 0)
		return 0.0f;
	const int Rows = (ItemCount + ItemsPerRow - 1) / ItemsPerRow;
	return Rows * std::max(0.0f, RowHeight) + std::max(0, Rows - 1) * std::max(0.0f, RowSpacing);
}

inline float ResolveSettingsRowsHeight(const int RowCount, const float RowHeight, const float RowSpacing)
{
	if(RowCount <= 0)
		return 0.0f;
	return RowCount * std::max(0.0f, RowHeight) + std::max(0, RowCount - 1) * std::max(0.0f, RowSpacing);
}

struct SSettingsContentFlowEntry
{
	float m_Height = 0.0f;
	bool m_Visible = true;
};

inline SSettingsContentFlowEntry MakeSettingsContentFlowEntry(const float Height, const bool Visible = true)
{
	return {Height, Visible};
}

// 卡片内容的行间距只由这个行流消费：首行无前间距，后续每一可见行恰好一个标准间距。
// 条件行在测量、预布局和绘制阶段均省略 NextIf 调用即可，不再手算 RowsRemaining。
class CSettingsContentRowFlow
{
	CUIRect &m_View;
	const SSettingsContentMetrics &m_Metrics;
	bool m_HasPreviousRow = false;

public:
	CSettingsContentRowFlow(CUIRect &View, const SSettingsContentMetrics &Metrics) :
		m_View(View),
		m_Metrics(Metrics)
	{
	}

	CUIRect Next(const float Height)
	{
		if(m_HasPreviousRow)
			m_View.HSplitTop(std::max(0.0f, m_Metrics.m_LineSpacing), nullptr, &m_View);
		CUIRect Row;
		m_View.HSplitTop(std::max(0.0f, Height), &Row, &m_View);
		m_HasPreviousRow = true;
		return Row;
	}

	CUIRect NextLine() { return Next(m_Metrics.m_LineHeight); }
	CUIRect NextButton() { return Next(m_Metrics.m_ButtonHeight); }
	CUIRect NextIf(const bool Visible, const float Height) { return Visible ? Next(Height) : CUIRect{}; }
};

inline float ResolveSettingsContentFlowHeight(const SSettingsContentMetrics &Metrics, const std::initializer_list<float> RowHeights)
{
	float Height = 0.0f;
	bool HasPreviousRow = false;
	for(const float RowHeight : RowHeights)
	{
		if(HasPreviousRow)
			Height += std::max(0.0f, Metrics.m_LineSpacing);
		Height += std::max(0.0f, RowHeight);
		HasPreviousRow = true;
	}
	return Height;
}

inline float ResolveSettingsContentFlowHeight(const SSettingsContentMetrics &Metrics, const std::initializer_list<SSettingsContentFlowEntry> Entries)
{
	float Height = 0.0f;
	bool HasPreviousRow = false;
	for(const SSettingsContentFlowEntry &Entry : Entries)
	{
		if(!Entry.m_Visible)
			continue;
		if(HasPreviousRow)
			Height += std::max(0.0f, Metrics.m_LineSpacing);
		Height += std::max(0.0f, Entry.m_Height);
		HasPreviousRow = true;
	}
	return Height;
}

// 一行控件的最小高度与文本自然高度取较大值。文本测量由调用方提供，
// 这样行流和卡片高度可以共享同一条换行规则。
inline float ResolveSettingsAutoRowHeight(const float MinimumHeight, const float ContentHeight)
{
	return std::max(std::max(0.0f, MinimumHeight), std::max(0.0f, ContentHeight));
}

// 说明文字只保留左侧缩进；测量和绘制共用有效宽度，后续控件从实际文本底部开始。
template<typename TMeasureHeight>
inline CUIRect ConsumeSettingsWrappedTextRow(CUIRect &Content, float Indent, float MinimumHeight, float Spacing, TMeasureHeight MeasureHeight)
{
	const float LeftInset = std::clamp(Indent, 0.0f, std::max(0.0f, Content.w) * 0.3f);
	const float TextWidth = std::max(1.0f, Content.w - LeftInset);
	CUIRect Row;
	Content.HSplitTop(ResolveSettingsAutoRowHeight(MinimumHeight, MeasureHeight(TextWidth)), &Row, &Content);
	Row.x += LeftInset;
	Row.w = TextWidth;
	Content.HSplitTop(std::max(0.0f, Spacing), nullptr, &Content);
	return Row;
}

// 双列内容各自消费自己的矩形后，把较长一列提交回父内容区。
// 父区的底部保持不变，这样后续行和自动测量都能看到最长列的真实高度。
inline void CommitSettingsColumnContentFlow(CUIRect &Content, const CUIRect &LeftColumn, const CUIRect &RightColumn)
{
	const float ContentBottom = Content.y + Content.h;
	Content.y = std::max(LeftColumn.y, RightColumn.y);
	Content.h = std::max(0.0f, ContentBottom - Content.y);
}

inline int ResolveSettingsSelectionWithCustomFallback(const int MatchedIndex, const int SupportedCount)
{
	return MatchedIndex >= 0 && MatchedIndex < SupportedCount ? MatchedIndex : std::max(0, SupportedCount);
}

// 显示策略同时供卡片测高和渲染消费，单卡或枚举失败不显示无可选项的控件。
struct SSettingsGpuControl
{
	bool m_ShowSelector = false;
	bool m_ShowSystemSettings = false;

	int RowCount() const { return (m_ShowSelector ? 1 : 0) + (m_ShowSystemSettings ? 1 : 0); }
};

inline SSettingsGpuControl ResolveSettingsGpuControl(size_t AdapterCount, bool CanSelect, bool HasSystemSettings)
{
	if(AdapterCount <= 1)
		return {};
	return {CanSelect, HasSystemSettings};
}

struct SSettingsGraphicsRuntimeInfo
{
	std::string m_Backend;
	std::string m_Driver;
};

// 后端已有运行时字符串包含 API 与驱动两部分；只拆分已知格式，不猜测缺失的驱动版本。
inline SSettingsGraphicsRuntimeInfo ResolveSettingsGraphicsRuntimeInfo(const char *pVersion, const char *pDetectedBackend, int Major, int Minor, int Patch)
{
	SSettingsGraphicsRuntimeInfo Info;
	const std::string Version = pVersion != nullptr ? pVersion : "";
	const size_t Driver = Version.find(" (driver: ");
	if(Driver != std::string::npos)
	{
		Info.m_Backend = Version.substr(0, Driver);
		const size_t End = Version.find(')', Driver + 10);
		Info.m_Driver = Version.substr(Driver + 10, End == std::string::npos ? std::string::npos : End - Driver - 10);
	}
	else if(Major > 0 && pDetectedBackend != nullptr && pDetectedBackend[0] != '\0')
	{
		Info.m_Backend = std::string(pDetectedBackend) + " " + std::to_string(Major) + "." + std::to_string(Minor) + "." + std::to_string(Patch);
		// OpenGL / GLES 的驱动描述位于 API 版本之后，ES 可带厂商配置前缀。
		const size_t ApiStart = Version.find_first_of("0123456789");
		if(ApiStart != std::string::npos)
		{
			const size_t ApiEnd = Version.find(' ', ApiStart);
			if(ApiEnd != std::string::npos)
			{
				const size_t Description = Version.find_first_not_of(' ', ApiEnd);
				if(Description != std::string::npos)
					Info.m_Driver = Version.substr(Description);
			}
		}
	}
	else
		Info.m_Backend = Version;
	return Info;
}

// 列表 viewport 只允许显示完整行。列表控件的行距由调用方显式消费，
// 不能把卡片剩余高度直接传进去，否则最后会露出半行内容。
// 行数与行高、行距的关系只在 ui_token::list::RowsHeight 里定义一次，卡片测高与
// CListBox 的自适应高度共用它，不会出现测出来 3 行、实际只画得下 2.8 行。
inline float ResolveSettingsListViewportHeight(const int VisibleRows, const float RowHeight, const float RowSpacing)
{
	return ui_token::list::RowsHeight(std::clamp(VisibleRows, 0, ui_token::list::MAX_VISIBLE_ROWS), RowHeight, RowSpacing);
}

struct SSettingsListCardGeometry
{
	int m_VisibleRows = 0;
	float m_ListViewportHeight = 0.0f;
	float m_ContentHeight = 0.0f;
};

inline SSettingsListCardGeometry ResolveSettingsGeneralLanguageListGeometry(const int ItemCount, const SSettingsContentMetrics &Metrics)
{
	// 语言列表按胶囊行渲染（menus_settings.cpp 的 RenderLanguageSelection），行距取列表
	// token 的半档：测高与行布局同一条 RowsHeight，卡片不会比「整数行 + 行距」短一档，
	// 可见行数也不会因为少算行距掉到 7 行。
	SSettingsListCardGeometry Geometry;
	Geometry.m_VisibleRows = std::clamp(ItemCount, 1, 8);
	Geometry.m_ListViewportHeight = ResolveSettingsListViewportHeight(Geometry.m_VisibleRows, Metrics.m_ListRowHeight, ui_token::list::ROW_SPACING);
	// 容器内边距：行胶囊不能贴着容器圆角（实机反馈：最后一行的高亮与容器下缘粘在一起，
	// 看起来从容器里溢出去了）。两档内边距只让卡片变高，可见行数仍由上面那一行决定。
	Geometry.m_ContentHeight = ui_token::list::PaddedRowsHeight(Geometry.m_VisibleRows, Metrics.m_ListRowHeight, ui_token::list::ROW_SPACING, ui_token::list::ContainerPadding(Metrics.m_ListRowHeight));
	return Geometry;
}

inline SSettingsListCardGeometry ResolveSettingsGeneralThemeListGeometry(const int ItemCount, const SSettingsContentMetrics &Metrics)
{
	// 主题列表按胶囊行渲染（RenderThemeSelection 里 SetCapsuleRows），所以可见行数只能取
	// 整数行、行距必须用列表 token 的半档，和高度的唯一来源 RowsHeight 对齐。
	// 之前这里直接复用语言列表那份（行距 0、可见行数 clamp(ItemCount, 1, 8)）再补
	// 「LineHeight + LineSpacing」当标题，和 DoHeader 实际消费的「LineHeight + 2 × LineSpacing」
	// 差一档，列表体拿到的高度既不是整数行、也不够最后一行的行距，底部就会露出半行。
	SSettingsListCardGeometry Geometry;
	Geometry.m_VisibleRows = ui_token::list::VisibleRows(ItemCount, 1, ui_token::list::THEME_MIN_VISIBLE_ROWS, ui_token::list::MAX_VISIBLE_ROWS);
	Geometry.m_ListViewportHeight = ResolveSettingsListViewportHeight(Geometry.m_VisibleRows, Metrics.m_ListRowHeight, ui_token::list::ROW_SPACING);
	// 标题行与列表体共用同一个容器背景：两段高度相加必须正好等于卡片给这个控件的高度，
	// 否则列表体比背景短/长一截（滚动条滑块也会压在容器圆角外）。DoHeader 实际消费
	// LineHeight + 2 × LineSpacing，和 CListBox 的自适应高度上限（PaddedRowsHeight）拼起来
	// 才是整容器。两档内边距同时让标题之后、列表体的四边各留出留白，末行高亮不再贴容器下缘。
	Geometry.m_ContentHeight = ui_token::list::PaddedRowsHeight(Geometry.m_VisibleRows, Metrics.m_ListRowHeight, ui_token::list::ROW_SPACING, ui_token::list::ContainerPadding(Metrics.m_ListRowHeight)) + ui_token::list::HEADER_TOP_PADDING + Metrics.m_LineHeight + 2.0f * Metrics.m_LineSpacing;
	return Geometry;
}

inline SSettingsListCardGeometry ResolveSettingsGraphicsModesGeometry(const int ModeCount, const SSettingsContentMetrics &Metrics)
{
	SSettingsListCardGeometry Geometry;
	// 显示模式列表按胶囊行渲染：可见行上限 8、行距取列表 token。测高和 CListBox
	// 的自适应高度用同一组事实，超出的行交给覆盖式滚动条。
	Geometry.m_VisibleRows = ui_token::list::VisibleRows(ModeCount, 1, 1, ui_token::list::MAX_VISIBLE_ROWS);
	// 容器内边距与 CListBox 同一档：卡片测高必须把它算进去（否则列表拿到的矩形正好是
	// 整数行、内边距被兜底退回 0，首/末行的胶囊会压在容器圆角上）。
	Geometry.m_ListViewportHeight = ui_token::list::PaddedRowsHeight(Geometry.m_VisibleRows, Metrics.m_ListRowHeight, ui_token::list::ROW_SPACING, ui_token::list::ContainerPadding(Metrics.m_ListRowHeight));
	// 窗口模式和当前显示模式各消费一行，模式列表使用剩余 viewport。
	Geometry.m_ContentHeight = Geometry.m_ListViewportHeight + Metrics.m_RowStep * 2.0f;
	return Geometry;
}

inline int ResolveSettingsSoundAudioPackVisibleRows(const int ItemCount)
{
	return std::clamp(ItemCount, 1, 8);
}

inline SSettingsListCardGeometry ResolveSettingsSoundAudioPackGeometry(const int ItemCount, const SSettingsContentMetrics &Metrics)
{
	SSettingsListCardGeometry Geometry;
	Geometry.m_VisibleRows = ResolveSettingsSoundAudioPackVisibleRows(ItemCount);
	// 音频包列表按胶囊行渲染（卡片里 SetCapsuleRows）：行距取列表 token 的半档，
	// 与 CListBox 的自适应高度（RowsHeight）用同一组事实，否则测高少掉行间的缝，
	// 最后一行会被裁一半。容器内边距与组件同一档（PaddedRowsHeight）：卡片测高把它
	// 算进去，末行的选中填充才不会压在容器圆角上。下面的 OuterPadding / ListPadding
	// 是面板外边距与面板到行区的留白，和这条内边距是两回事，不要混算。
	Geometry.m_ListViewportHeight = ui_token::list::PaddedRowsHeight(Geometry.m_VisibleRows, Metrics.m_ListRowHeight, ui_token::list::ROW_SPACING, ui_token::list::ContainerPadding(Metrics.m_ListRowHeight));
	// 外层 Margin(2) 与列表 Margin(6) 各作用于上下两侧。
	constexpr float OuterPadding = 2.0f;
	constexpr float ListPadding = 6.0f;
	Geometry.m_ContentHeight = Metrics.m_LineHeight + Metrics.m_LineSpacing + Geometry.m_ListViewportHeight + 2.0f * (OuterPadding + ListPadding);
	return Geometry;
}

inline uint64_t ResolveSettingsGeneralLayoutRevision(const bool RenderOnly, const uint64_t ToggleMask, const float ContentHeight, const int LanguageCount, const int ThemeCount)
{
	uint64_t Revision = 1469598103934665603ULL;
	const auto Mix = [&Revision](const uint64_t Value) {
		Revision ^= Value;
		Revision *= 1099511628211ULL;
	};
	Mix(RenderOnly ? 1u : 0u);
	Mix(ToggleMask);
	Mix((uint64_t)std::max(0, (int)(ContentHeight * 100.0f + 0.5f)));
	Mix((uint64_t)std::max(0, LanguageCount));
	Mix((uint64_t)std::max(0, ThemeCount));
	return Revision;
}

inline float ResolveSettingsProfilesListHeight(const SSettingsContentMetrics &Metrics, const float ContentWidth, const int ProfileCount)
{
	const float ItemWidth = std::max(Metrics.m_ListRowHeight * 6.0f, Metrics.m_LabelWidth + Metrics.m_ButtonHeight * 2.0f);
	const int ItemsPerRow = std::max(1, (int)(std::max(0.0f, ContentWidth) / ItemWidth));
	const int RequiredRows = ProfileCount > 0 ? (ProfileCount + ItemsPerRow - 1) / ItemsPerRow : 0;
	const int VisibleRows = std::clamp(RequiredRows, 1, 3);
	const float ItemHeight = std::max(Metrics.m_ListRowHeight * 3.0f, Metrics.m_ButtonHeight * 3.0f + Metrics.m_LineSpacing * 2.0f);
	// 行距必须算进来：列表按「行高 + 行距」步进（行距并进行高的多列网格），只按
	// VisibleRows × ItemHeight 测高会少掉行与行之间的缝，卡片底部最后一行被裁一截。
	// 容器内边距与 CListBox 同一档（PaddedRowsHeight）：卡片测高把它算进去，行胶囊
	// 才不会压在容器圆角上（列数是按整宽推导的，可见行数不随留白变化）。
	const float PaddedListHeight = ui_token::list::PaddedRowsHeight(VisibleRows, ItemHeight, ui_token::list::ROW_SPACING, ui_token::list::ContainerPadding(ItemHeight));
	// 空列表仍按原来的两行高占位（提示文字的位置），不额外加留白。
	const float ListHeight = ProfileCount > 0 ? PaddedListHeight : Metrics.m_ListRowHeight * 2.0f;
	return Metrics.m_ButtonHeight + Metrics.m_LineSpacing + ListHeight;
}

inline float ResolveSettingsTeeQueuePresetHeight(const SSettingsContentMetrics &Metrics, const int VisiblePresetRows)
{
	// 操作图标与标题同一行，列表区域仅保留必要内边距。行距取列表 token，
	// 与 CListBox 的胶囊行距一致，否则测出来的高度会少掉行与行之间的缝。
	// 容器内边距与组件同一档（PaddedRowsHeight）：预设栏的末行高亮不再贴着容器下缘。
	return Metrics.m_LineSpacing * 5.0f + Metrics.m_LineHeight + Metrics.m_ButtonHeight +
	       ui_token::list::PaddedRowsHeight(VisiblePresetRows, Metrics.m_ListRowHeight, ui_token::list::ROW_SPACING, ui_token::list::ContainerPadding(Metrics.m_ListRowHeight));
}

inline int ResolveSettingsTeeVisiblePresetRows(const int PresetCount)
{
	return std::clamp(PresetCount, ui_token::list::PRESET_MIN_VISIBLE_ROWS, ui_token::list::PRESET_MAX_VISIBLE_ROWS);
}

inline int ResolveSettingsTeeVisibleQueueRows(const int QueueCount)
{
	// 皮肤队列最多 6 行：再多就交给覆盖式滚动条，卡片高度不再随队列长度长高。
	return std::clamp(QueueCount, 1, ui_token::list::SKIN_QUEUE_MAX_VISIBLE_ROWS);
}

inline uint64_t ResolveSettingsSoundLayoutRevision(const bool RenderOnly, const bool SoundEnabled, const int AudioPackCount)
{
	return ((uint64_t)(RenderOnly ? 1 : 0) << 63) |
	       ((uint64_t)(SoundEnabled ? 1 : 0) << 32) |
	       (uint64_t)ResolveSettingsSoundAudioPackVisibleRows(AudioPackCount);
}

struct SSettingsTeeQueuePanelGeometry
{
	int m_VisibleQueueRows = 0;
	int m_VisiblePresetRows = 0;
	bool m_StackInterval = false;
	float m_IntervalHeight = 0.0f;
	float m_QueueListViewportHeight = 0.0f;
	float m_QueueShowcaseHeight = 0.0f;
	float m_QueueListSurfaceHeight = 0.0f;
	float m_QueuePresetHeight = 0.0f;
	float m_ContentHeight = 0.0f;
};

inline SSettingsTeeQueuePanelGeometry ResolveSettingsTeeQueuePanelGeometry(const SSettingsContentMetrics &Metrics, const int QueueCount, const int PresetCount, float ContentWidth = 0.0f, bool Showcase = false)
{
	SSettingsTeeQueuePanelGeometry Geometry;
	Geometry.m_VisibleQueueRows = ResolveSettingsTeeVisibleQueueRows(QueueCount);
	Geometry.m_VisiblePresetRows = ResolveSettingsTeeVisiblePresetRows(PresetCount);
	Geometry.m_QueueListViewportHeight = ui_token::list::PaddedRowsHeight(Geometry.m_VisibleQueueRows, Metrics.m_ListRowHeight, ui_token::list::ROW_SPACING, ui_token::list::ContainerPadding(Metrics.m_ListRowHeight));
	// 列表 Surface 包含上下内边距、标题与标题到首行的标准间距，viewport 始终只显示完整行；
	// viewport 里的两档容器内边距和 CListBox 的自适应上限同源，末行的胶囊不贴容器圆角。
	Geometry.m_QueueShowcaseHeight = Metrics.m_ListRowHeight * 3.0f;
	Geometry.m_QueueListSurfaceHeight = Metrics.m_LineSpacing * 3.0f + Metrics.m_LineHeight + (Showcase ? Geometry.m_QueueShowcaseHeight : Geometry.m_QueueListViewportHeight);
	Geometry.m_QueuePresetHeight = ResolveSettingsTeeQueuePresetHeight(Metrics, Geometry.m_VisiblePresetRows);
	Geometry.m_StackInterval = ContentWidth < 250.0f * Metrics.m_UiScale;
	Geometry.m_IntervalHeight = Metrics.m_InputHeight + (Geometry.m_StackInterval ? Metrics.m_LineHeight + Metrics.m_LineSpacing : 0.0f);
	const float RequiredHeight =
		// 根容器只直接排三行文字：目标切换、启用轮换、进图随机换肤。
		// 队列标题和预设标题已经在各自的 Surface 高度里计入，重复相加会让卡片
		// 底部凭空多出两行多的空白（实机反馈：预设栏下方一条大空档）。
		Metrics.m_LineSpacing * 5.0f + Metrics.m_LineHeight * 3.0f + Geometry.m_IntervalHeight +
		Geometry.m_QueueListSurfaceHeight + Geometry.m_QueuePresetHeight;
	Geometry.m_ContentHeight = RequiredHeight;
	return Geometry;
}

inline float ResolveSettingsTeeQueuePanelHeight(const SSettingsContentMetrics &Metrics, const int QueueCount, const int PresetCount, float ContentWidth = 0.0f, bool Showcase = false)
{
	return ResolveSettingsTeeQueuePanelGeometry(Metrics, QueueCount, PresetCount, ContentWidth, Showcase).m_ContentHeight;
}

struct SSettingsTeeEmoteSliderLayout
{
	CUIRect m_TrackRect{};
	std::array<CUIRect, NUM_EMOTES> m_aSlotRects{};
	float m_TeeSize = 0.0f;
	float m_Height = 0.0f;
};

inline SSettingsTeeEmoteSliderLayout ResolveSettingsTeeEmoteSliderLayout(const CUIRect &View, const SSettingsContentMetrics &Metrics)
{
	SSettingsTeeEmoteSliderLayout Layout;
	const float BaseHeight = std::max(44.0f * Metrics.m_UiScale, Metrics.m_LineHeight * 1.5f);
	Layout.m_Height = BaseHeight;
	Layout.m_TrackRect = {View.x, View.y, View.w, BaseHeight};
	CUIRect Remainder = Layout.m_TrackRect;
	for(int i = 0; i < NUM_EMOTES; ++i)
	{
		Remainder.VSplitLeft(Remainder.w / static_cast<float>(NUM_EMOTES - i), &Layout.m_aSlotRects[i], &Remainder);
	}
	Layout.m_TeeSize = std::clamp(BaseHeight - 10.0f * Metrics.m_UiScale, 26.0f * Metrics.m_UiScale, 34.0f * Metrics.m_UiScale);
	return Layout;
}

inline int ResolveTeeEmoteSliderTargetFromPoint(const CUIRect &TrackRect, float MouseX)
{
	if(TrackRect.w <= 0.0f)
		return 0;
	const float RelX = std::clamp(MouseX - TrackRect.x, 0.0f, TrackRect.w - 0.001f);
	const int Index = static_cast<int>(RelX / (TrackRect.w / static_cast<float>(NUM_EMOTES)));
	return std::clamp(Index, 0, NUM_EMOTES - 1);
}

inline int StepTeeEmoteSlider(int CurrentEmote, int Delta)
{
	const int Current = std::clamp(CurrentEmote, 0, NUM_EMOTES - 1);
	return (Current + Delta % NUM_EMOTES + NUM_EMOTES) % NUM_EMOTES;
}

inline float ResolveSettingsHslaRowsHeight(const SSettingsContentMetrics &Metrics, const bool Alpha)
{
	return ResolveSettingsRowsHeight(Alpha ? 4 : 3, Metrics.m_LineHeight, Metrics.m_LineSpacing);
}

struct SSettingsTeeCustomColorsLayout
{
	CUIRect m_BodyGroup{};
	CUIRect m_BodyTitle{};
	CUIRect m_BodyControls{};
	CUIRect m_FeetGroup{};
	CUIRect m_FeetTitle{};
	CUIRect m_FeetControls{};
	float m_Height = 0.0f;
};

inline SSettingsTeeCustomColorsLayout ResolveSettingsTeeCustomColorsLayout(const CUIRect &View, const bool Enabled, const SSettingsContentMetrics &Metrics)
{
	SSettingsTeeCustomColorsLayout Layout;
	const float Spacing = std::max(0.0f, Metrics.m_LineSpacing);
	Layout.m_Height = Spacing * 2.0f;
	if(!Enabled)
		return Layout;

	const float ControlsHeight = ResolveSettingsHslaRowsHeight(Metrics, false);
	const float GroupHeight = Spacing * 2.0f + Metrics.m_LineHeight + Spacing + ControlsHeight;
	const bool SideBySide = View.w >= 540.0f * Metrics.m_UiScale;
	const float GroupWidth = SideBySide ? (View.w - Metrics.m_SectionGap) * 0.5f : View.w;
	Layout.m_BodyGroup = {View.x, View.y + Spacing, GroupWidth, GroupHeight};
	Layout.m_FeetGroup = SideBySide ?
				     CUIRect{View.x + GroupWidth + Metrics.m_SectionGap, Layout.m_BodyGroup.y, GroupWidth, GroupHeight} :
				     CUIRect{View.x, Layout.m_BodyGroup.y + GroupHeight + Metrics.m_SectionGap, GroupWidth, GroupHeight};
	const auto ResolveGroup = [&](const CUIRect &Group, CUIRect &Title, CUIRect &Controls) {
		CUIRect Inner;
		Group.Margin(Spacing, &Inner);
		Inner.HSplitTop(Metrics.m_LineHeight, &Title, &Inner);
		Inner.HSplitTop(Spacing, nullptr, &Inner);
		Inner.HSplitTop(ControlsHeight, &Controls, nullptr);
	};
	ResolveGroup(Layout.m_BodyGroup, Layout.m_BodyTitle, Layout.m_BodyControls);
	ResolveGroup(Layout.m_FeetGroup, Layout.m_FeetTitle, Layout.m_FeetControls);
	Layout.m_Height = Layout.m_FeetGroup.y + Layout.m_FeetGroup.h - View.y + Spacing;
	return Layout;
}

struct SSettingsColorRowLayout
{
	CUIRect m_RowRect{};
	CUIRect m_LabelRect{};
	CUIRect m_ColorButtonRect{};
	CUIRect m_ResetButtonRect{};
	float m_ConsumedHeight = 0.0f;
};

inline SSettingsColorRowLayout ResolveSettingsColorRowLayout(const CUIRect &View, const SSettingsContentMetrics &Metrics, const bool ReserveCheckboxIndent, const bool TrailingSpacing = true)
{
	SSettingsColorRowLayout Layout;
	const float RowHeight = std::max(0.0f, Metrics.m_ButtonHeight);
	const float ColorButtonWidth = std::min(RowHeight, std::max(0.0f, View.w * 0.20f));
	const float StandardHorizontalGap = std::clamp(ui_token::settings::ROW_GAP * Metrics.m_UiScale, 3.0f, ui_token::settings::ROW_GAP);
	const float Gap = std::min(StandardHorizontalGap, std::max(0.0f, (View.w - ColorButtonWidth) * 0.10f));
	Layout.m_RowRect = {View.x, View.y, View.w, RowHeight};
	Layout.m_ConsumedHeight = RowHeight + (TrailingSpacing ? std::max(0.0f, Metrics.m_LineSpacing) : 0.0f);

	// 色块和重置是右侧的一小组动作按钮：都按行高做成方形，紧挨着贴住行右缘。
	// 以前按百分比分配宽度，中间会空出一大片，看着像没对齐。
	const float ButtonSide = std::min(RowHeight, std::max(0.0f, (View.w - Gap * 2.0f) * 0.5f));
	CUIRect Remaining = Layout.m_RowRect;
	Remaining.VSplitRight(ButtonSide, &Remaining, &Layout.m_ResetButtonRect);
	Remaining.VSplitRight(Gap, &Remaining, nullptr);
	Remaining.VSplitRight(ButtonSide, &Remaining, &Layout.m_ColorButtonRect);
	Remaining.VSplitRight(Gap, &Layout.m_LabelRect, nullptr);
	if(ReserveCheckboxIndent)
	{
		const float Indent = std::min(Layout.m_LabelRect.w, RowHeight + Gap);
		Layout.m_LabelRect.VSplitLeft(Indent, nullptr, &Layout.m_LabelRect);
	}
	return Layout;
}

// 单选/分段行的文字必须和标签、输入框、下拉框同一个正文字号。
// 这里以前回落到未缩放的 ui_token::font::BODY，窗口把排版缩小时，
// 只有这一行（及其降级下拉框）的字不跟着缩，同页文字大小不一致。
inline float ResolveSettingsRadioFontSize(const SSettingsContentMetrics &Metrics)
{
	return Metrics.m_BodySize;
}

inline float ResolveSettingsRadioButtonHeight(const SSettingsContentMetrics &Metrics)
{
	// 胶囊与输入框、下拉及按钮消费同一个尺寸，不能另算一套行高。
	return Metrics.m_ButtonHeight;
}

inline SSettingsRadioRowLayout ResolveSettingsRadioRowLayout(const CUIRect &View, const int OptionCount, const SSettingsContentMetrics &Metrics, const float MeasuredOptionWidth = 0.0f)
{
	SSettingsRadioRowLayout Layout;
	if(OptionCount <= 0 || View.w <= 0.0f)
		return Layout;

	const float ButtonHeight = ResolveSettingsRadioButtonHeight(Metrics);
	// 标签和控件始终同一行。文字放不下时切换共享下拉，不叠行或压缩字号。
	Layout.m_Height = std::max(Metrics.m_LineHeight, ButtonHeight);
	const auto Columns = ResolveSettingsControlRowLayout({View.x, View.y, View.w, Layout.m_Height}, Metrics, ESettingsControlWidth::LONG_CHOICE);
	Layout.m_LabelRect = Columns.m_LabelRect;
	Layout.m_ButtonsRect = Columns.m_ControlRect;
	Layout.m_ButtonsRect.h = ButtonHeight;
	Layout.m_UseDropdown = ResolveSettingsChoiceLayout(Layout.m_ButtonsRect, OptionCount, MeasuredOptionWidth).m_UseDropdown;
	return Layout;
}

// 两级分段选择行（例：昵称显示范围）：一级选项等宽排布，激活的一级选项按子项数加宽，
// 子级菜单就在同一行内、紧跟在激活的一级标签右侧 —— 对应设计稿的「主滑块 + 子级菜单」。
// 行高固定为「标签一行 + 控件一行」：一级选项带不带子级都不改行高，卡片高度因此不随选择跳动。
struct SSettingsNestedRadioRowLayout
{
	CUIRect m_LabelRect{};
	CUIRect m_ContainerRect{};
	float m_Height = 0.0f;
};

inline SSettingsNestedRadioRowLayout ResolveSettingsNestedRadioRowLayout(const CUIRect &View, const SSettingsContentMetrics &Metrics)
{
	SSettingsNestedRadioRowLayout Layout;
	if(View.w <= 0.0f)
		return Layout;

	Layout.m_LabelRect = {View.x, View.y, View.w, Metrics.m_LineHeight};
	const float ButtonHeight = ResolveSettingsRadioButtonHeight(Metrics);
	Layout.m_ContainerRect = {View.x, View.y + Metrics.m_LineHeight + Metrics.m_LineSpacing, View.w, ButtonHeight};
	Layout.m_Height = Metrics.m_LineHeight + Metrics.m_LineSpacing + ButtonHeight;
	return Layout;
}

inline float ResolveSettingsControllerAxisPickerHeight(const int AxisCount, const int MaxAxisCount, const float RowHeight, const float RowSpacing)
{
	return (std::clamp(AxisCount, 0, std::max(0, MaxAxisCount)) + 1) * (std::max(0.0f, RowHeight) + std::max(0.0f, RowSpacing));
}

inline int ResolveSettingsStatusCodeRows(const int ItemCount, const float ContentWidth)
{
	if(ItemCount <= 0)
		return 0;
	return ContentWidth > 360.0f ? (ItemCount + 1) / 2 : ItemCount;
}

inline float ResolveSettingsInlineRowMinimumWidth(const float FixedControlsWidth, const float Gap, const int GapCount)
{
	return std::max(0.0f, FixedControlsWidth) + std::max(0.0f, Gap) * std::max(0, GapCount);
}

inline float ResolveAppearanceChatMessagesHeight(const SSettingsContentMetrics &Metrics)
{
	constexpr int MessageGradientCount = 6;
	const float ControlHeight = std::max(Metrics.m_LineHeight, Metrics.m_ButtonHeight);
	const float MessageGradientHeight = 2.0f * ControlHeight + 2.0f * Metrics.m_LineSpacing;
	const float ColorPickerHeight = ControlHeight + Metrics.m_LineSpacing;
	const float SystemPrefixToggleHeight = Metrics.m_LineHeight + Metrics.m_LineSpacing;
	const float GeometryEditorHeight = 8.0f * (ControlHeight + Metrics.m_LineSpacing);
	return MessageGradientCount * MessageGradientHeight + SystemPrefixToggleHeight + ColorPickerHeight + GeometryEditorHeight;
}

inline float ResolveQmHudCoordsHeight(const SSettingsContentMetrics &Metrics)
{
	// 六个复选框和一个数值输入保留行距；末尾颜色行不再追加卡片底部空白。
	return 7.0f * Metrics.m_RowStep + Metrics.m_ButtonHeight;
}

inline float ResolveQmHudNotificationsHeight(const SSettingsContentMetrics &Metrics, const bool Advanced, const bool CategoryFilters)
{
	// 基础区域：两个开关、两个数值输入和高级选项开关。
	float Height = 5.0f * Metrics.m_RowStep;
	if(!Advanced)
		return Height - Metrics.m_LineSpacing;

	// 高级区域固定消费十行；分类过滤启用后再显示四个分类开关。
	Height += (10.0f + (CategoryFilters ? 4.0f : 0.0f)) * Metrics.m_RowStep;
	// 说明文字使用 Small 语义，并保留与其他行相同的安全间距。
	return Height + Metrics.m_SmallSize + Metrics.m_LineSpacing;
}

inline float ResolveQmHudPlayerStatsHeight(const SSettingsContentMetrics &Metrics, const bool MapProgress, const bool EmbeddedProgress)
{
	if(!MapProgress)
		return 3.0f * Metrics.m_RowStep - Metrics.m_LineSpacing;
	return (EmbeddedProgress ? 6.0f : 10.0f) * Metrics.m_RowStep - Metrics.m_LineSpacing;
}

inline float ResolveQmHudInputOverlayHeight(const SSettingsContentMetrics &Metrics, const bool Enabled)
{
	if(!Enabled)
		return Metrics.m_LineHeight;
	// 桌宠显示皮肤和整体大小，普通布局分别显示键盘和鼠标大小。
	return 13.0f * Metrics.m_RowStep;
}

inline float ResolveQmHudDummyMiniViewHeight(const SSettingsContentMetrics &Metrics, const bool Expanded)
{
	const float PreviewGap = Metrics.m_LineHeight * 0.8f + Metrics.m_LineSpacing;
	return Expanded ? 4.0f * Metrics.m_RowStep + PreviewGap : Metrics.m_RowStep;
}

inline float ResolveQmHudVoiceHeight(const SSettingsContentMetrics &Metrics, const bool Enabled, const bool Advanced, const bool ShowStatus, const int NoiseSuppressMode, const bool VadEnabled, const bool StereoEnabled)
{
	if(!Enabled)
		return Metrics.m_LineHeight;

	// 常规区域：启用、房间密码、静音、麦克风音量、VAD 和高级选项。
	float Height = 6.0f * Metrics.m_RowStep;
	if(!Advanced)
		return Height - Metrics.m_LineSpacing;

	// 高级固定区域：状态开关、服务器/设备/编码/降噪、AGC、播放、立体声、半径和房间范围。
	Height += 11.0f * Metrics.m_RowStep + Metrics.m_LineSpacing * 1.15f;
	// 可选 WebSocket endpoint 与 UDP 地址并列显示，始终占一行避免配置切换时卡片跳动。
	Height += Metrics.m_RowStep;
	if(NoiseSuppressMode == 1)
		Height += Metrics.m_RowStep;
	if(VadEnabled)
		Height += 2.0f * Metrics.m_RowStep;
	if(StereoEnabled)
		Height += Metrics.m_RowStep;
	if(ShowStatus)
	{
		// 标题、提示、十个稳定状态行以及状态区尾间距。
		Height += Metrics.m_LineHeight * 1.46f + Metrics.m_LineSpacing * 0.75f;
		Height += 10.0f * (Metrics.m_LineHeight + Metrics.m_LineSpacing * 0.75f);
		Height += Metrics.m_LineSpacing * 0.5f;
	}
	return Height - Metrics.m_LineSpacing;
}

inline float ResolveQmHudBackground3DHeight(const SSettingsContentMetrics &Metrics, const float ContentWidth, const bool Enabled, const bool CustomColor, const bool Glow, const bool Trail, const bool Pulse, const bool Twinkle)
{
	if(!Enabled)
		return Metrics.m_LineHeight;
	const SSettingsRadioRowLayout Radio = ResolveSettingsRadioRowLayout({0.0f, 0.0f, ContentWidth, Metrics.m_LineHeight * 2.0f + Metrics.m_LineSpacing}, 2, Metrics);
	float Height = 18.0f * Metrics.m_RowStep + Radio.m_Height + Metrics.m_LineSpacing;
	Height += CustomColor ? Metrics.m_RowStep : 0.0f;
	Height += Glow ? 2.0f * Metrics.m_RowStep : 0.0f;
	Height += Trail ? 2.0f * Metrics.m_RowStep : 0.0f;
	Height += Pulse ? 2.0f * Metrics.m_RowStep : 0.0f;
	Height += Twinkle ? Metrics.m_RowStep : 0.0f;
	return Height - Metrics.m_LineSpacing;
}

inline uint64_t ResolveQmHudVoiceRevision(const bool Enabled, const bool Advanced, const bool ShowStatus, const int NoiseSuppressMode, const bool VadEnabled, const bool StereoEnabled)
{
	return (Enabled ? 1u : 0u) |
	       (Advanced ? 1u << 1 : 0u) |
	       (ShowStatus ? 1u << 2 : 0u) |
	       ((uint64_t)std::clamp(NoiseSuppressMode, 0, 3) << 3) |
	       (VadEnabled ? 1u << 5 : 0u) |
	       (StereoEnabled ? 1u << 6 : 0u);
}

inline uint64_t ResolveQmHudBackground3DRevision(const bool Enabled, const bool CustomColor, const bool Glow, const bool Trail, const bool Pulse, const bool Twinkle)
{
	return (Enabled ? 1u : 0u) |
	       (CustomColor ? 1u << 1 : 0u) |
	       (Glow ? 1u << 2 : 0u) |
	       (Trail ? 1u << 3 : 0u) |
	       (Pulse ? 1u << 4 : 0u) |
	       (Twinkle ? 1u << 5 : 0u);
}

inline SSettingsSubTabLayoutFrame ResolveSettingsSubTabLayout(const CUIRect &MainView, const float UiScale = 1.0f)
{
	const float Scale = UiScale > 0.0f ? UiScale : 1.0f;
	const float TabHeight = std::min(ui_token::settings::SUB_TAB_HEIGHT * Scale, std::max(0.0f, MainView.h));
	const float Gap = std::min(ui_token::settings::SUB_TAB_GAP * Scale, std::max(0.0f, MainView.h - TabHeight));
	SSettingsSubTabLayoutFrame Frame;
	Frame.m_TabBarRect = {MainView.x, MainView.y, MainView.w, TabHeight};
	Frame.m_ContentRect = {MainView.x, MainView.y + TabHeight + Gap, MainView.w, std::max(0.0f, MainView.h - TabHeight - Gap)};
	return Frame;
}

inline SSettingsPageLayoutFrame ResolveSettingsPageLayout(const CUIRect &PageRect, const bool HasSubTabs, const float UiScale = 1.0f)
{
	const float Scale = UiScale > 0.0f ? UiScale : 1.0f;
	const float Inset = ui_token::settings::PAGE_INSET * Scale;
	SSettingsPageLayoutFrame Frame{};
	Frame.m_PageRect = PageRect;
	float ContentTop = PageRect.y;
	float ContentHeight = std::max(0.0f, PageRect.h);
	if(HasSubTabs)
	{
		const SSettingsSubTabLayoutFrame SubTab = ResolveSettingsSubTabLayout(PageRect, Scale);
		Frame.m_SubTabRect = SubTab.m_TabBarRect;
		ContentTop = SubTab.m_ContentRect.y;
		ContentHeight = SubTab.m_ContentRect.h;
	}
	Frame.m_ScrollViewport = {
		PageRect.x + Inset,
		ContentTop + Inset,
		std::max(0.0f, PageRect.w - Inset * 2.0f),
		std::max(0.0f, ContentHeight - Inset * 2.0f),
	};
	Frame.m_UnreservedScrollViewport = Frame.m_ScrollViewport;
	Frame.m_ContentViewport = Frame.m_ScrollViewport;
	Frame.m_CardGap = ui_token::settings::CARD_GAP * Scale;
	// 手机端卡片单列：屏幕窄、触摸目标大，双列会把每张卡压得又窄又难读。
	Frame.m_TwoColumns = !QmSettingsMobilePlatform() && Frame.m_ContentViewport.w >= ui_token::settings::TWO_COLUMN_MIN_WIDTH;
	if(Frame.m_TwoColumns)
	{
		const float ColumnWidth = std::max(0.0f, (Frame.m_ContentViewport.w - Frame.m_CardGap) * 0.5f);
		Frame.m_aColumns[0] = {Frame.m_ContentViewport.x, Frame.m_ContentViewport.y, ColumnWidth, Frame.m_ContentViewport.h};
		Frame.m_aColumns[1] = {Frame.m_aColumns[0].x + ColumnWidth + Frame.m_CardGap, Frame.m_ContentViewport.y, ColumnWidth, Frame.m_ContentViewport.h};
	}
	else
		Frame.m_aColumns[0] = Frame.m_ContentViewport;
	return Frame;
}

// 滚动条占用空间后，基于有效 viewport 重新计算内容列，避免卡片落入滚动条轨道。
inline SSettingsPageLayoutFrame ResolveSettingsPageLayoutForScrollViewport(const SSettingsPageLayoutFrame &Layout, const CUIRect &ScrollViewport, const float UiScale = 1.0f)
{
	(void)UiScale;
	SSettingsPageLayoutFrame Frame = Layout;
	Frame.m_ScrollViewport = ScrollViewport;
	Frame.m_ContentViewport = ScrollViewport;
	Frame.m_TwoColumns = !QmSettingsMobilePlatform() && Frame.m_ContentViewport.w >= ui_token::settings::TWO_COLUMN_MIN_WIDTH;
	Frame.m_aColumns[0] = {};
	Frame.m_aColumns[1] = {};
	if(Frame.m_TwoColumns)
	{
		const float ColumnWidth = std::max(0.0f, (Frame.m_ContentViewport.w - Frame.m_CardGap) * 0.5f);
		Frame.m_aColumns[0] = {Frame.m_ContentViewport.x, Frame.m_ContentViewport.y, ColumnWidth, Frame.m_ContentViewport.h};
		Frame.m_aColumns[1] = {Frame.m_aColumns[0].x + ColumnWidth + Frame.m_CardGap, Frame.m_ContentViewport.y, ColumnWidth, Frame.m_ContentViewport.h};
	}
	else
		Frame.m_aColumns[0] = Frame.m_ContentViewport;
	return Frame;
}

// 设置页壳层（页签条 + 内容面板）的宽度公式同时被其它菜单页用来对齐左右边界，
// 两处必须共用同一份常量，避免某天调整设置页宽度后其它页面重新错位。
// 设置页壳层的两栏缝隙与面板内边距取全局面板档：与服务器列表面板同一条基准，
// 各页面之间不再各写 8/10/12。
inline constexpr float SETTINGS_SHELL_GAP = ui_token::panel::GAP;
inline constexpr float SETTINGS_SIDEBAR_TOGGLE_FRAME_HEIGHT = 12.0f;
inline constexpr float SETTINGS_SIDEBAR_TOGGLE_CHEVRON_BOX = SETTINGS_SIDEBAR_TOGGLE_FRAME_HEIGHT * 0.68f;
// 设置页内容区相对可用区的内缩（10）：这是设置页壳层自己的排版档，不是页面面板
// 到窗口的外距（那是 panel::MARGIN，8）。两处数值不同，不能互相顶替。
inline constexpr float SETTINGS_PANEL_MARGIN = ui_token::panel::PADDING;

inline constexpr float SETTINGS_SHELL_TABBAR_COLLAPSED_WIDTH = 52.0f;

inline float ResolveSettingsShellTabBarWidth(float AvailableWidth, const bool Collapsed = false)
{
	if(Collapsed)
		return std::min(SETTINGS_SHELL_TABBAR_COLLAPSED_WIDTH, std::max(0.0f, AvailableWidth * 0.25f));
	return std::clamp(AvailableWidth * 0.16f, 132.0f, 168.0f);
}

inline float ResolveSettingsShellTabBarWidthAnimated(const float AvailableWidth, const float CollapsedProgress)
{
	const float Expanded = ResolveSettingsShellTabBarWidth(AvailableWidth, false);
	const float Collapsed = ResolveSettingsShellTabBarWidth(AvailableWidth, true);
	return mix(Expanded, Collapsed, std::clamp(CollapsedProgress, 0.0f, 1.0f));
}

// 低端机降级：把连续布局进度吸附到有限步，避免侧栏过渡期间每帧重建整页卡片文本布局。
// 端点保持精确的 0/1，保证动画结束后与静态布局逐位一致。
inline float ResolveSettingsShellQuantizedProgress(const float CollapsedProgress, const float Steps)
{
	const float Clamped = std::clamp(CollapsedProgress, 0.0f, 1.0f);
	if(Steps <= 1.0f)
		return Clamped;
	return std::clamp(std::round(Clamped * Steps) / Steps, 0.0f, 1.0f);
}

inline SSettingsShellLayoutFrame ResolveSettingsShellLayoutAnimated(const CUIRect &AvailableRect, const float BottomReservedHeight = 0.0f, const bool SidebarOnLeft = false, const float CollapsedProgress = 0.0f)
{
	constexpr float RestartBarHeight = 20.0f;
	SSettingsShellLayoutFrame Frame;
	CUIRect ShellAvailable = AvailableRect;
	ShellAvailable.h = std::max(0.0f, ShellAvailable.h - std::max(0.0f, BottomReservedHeight));
	Frame.m_SidebarOnLeft = SidebarOnLeft;
	Frame.m_SidebarCollapsed = false;
	Frame.m_TabBarWidth = ResolveSettingsShellTabBarWidthAnimated(AvailableRect.w, CollapsedProgress);
	const float AvailablePanelWidth = std::max(0.0f, ShellAvailable.w - Frame.m_TabBarWidth - SETTINGS_SHELL_GAP);
	const float MaxPanelWidth = ui_token::settings::MAX_CONTENT_WIDTH + SETTINGS_PANEL_MARGIN * 2.0f;
	const float PanelWidth = std::min(AvailablePanelWidth, MaxPanelWidth);
	const float ShellWidth = PanelWidth + SETTINGS_SHELL_GAP + Frame.m_TabBarWidth;
	ShellAvailable.VMargin(std::max(0.0f, (ShellAvailable.w - ShellWidth) * 0.5f), &Frame.m_ShellRect);
	if(SidebarOnLeft)
	{
		Frame.m_ShellRect.VSplitLeft(Frame.m_TabBarWidth, &Frame.m_TabBarRect, &Frame.m_ContentPanelRect);
		Frame.m_ContentPanelRect.VSplitLeft(SETTINGS_SHELL_GAP, nullptr, &Frame.m_ContentPanelRect);
	}
	else
	{
		Frame.m_ShellRect.VSplitRight(Frame.m_TabBarWidth, &Frame.m_ContentPanelRect, &Frame.m_TabBarRect);
		Frame.m_ContentPanelRect.VSplitRight(SETTINGS_SHELL_GAP, &Frame.m_ContentPanelRect, nullptr);
	}
	Frame.m_ContentRect = Frame.m_ContentPanelRect;
	Frame.m_ContentRect.Margin(SETTINGS_PANEL_MARGIN, &Frame.m_ContentRect);
	if(BottomReservedHeight >= RestartBarHeight)
		Frame.m_RestartBarRect = {Frame.m_ContentPanelRect.x, AvailableRect.y + AvailableRect.h - RestartBarHeight, Frame.m_ContentPanelRect.w, RestartBarHeight};

	const SSettingsContentMetrics Metrics = ResolveSettingsContentMetrics(Frame.m_ContentRect.w);
	const SSettingsPageLayoutFrame Page = ResolveSettingsPageLayout(Frame.m_ContentRect, false, Metrics.m_UiScale);
	Frame.m_UiScale = Metrics.m_UiScale;
	Frame.m_ScrollViewport = Page.m_ScrollViewport;
	Frame.m_ScrollViewport.w = std::max(0.0f, Frame.m_ScrollViewport.w - ui_token::settings::OUTER_SCROLLBAR_SLOT);
	const SSettingsPageLayoutFrame EffectivePage = ResolveSettingsPageLayoutForScrollViewport(Page, Frame.m_ScrollViewport, Metrics.m_UiScale);
	Frame.m_aColumns[0] = EffectivePage.m_aColumns[0];
	Frame.m_aColumns[1] = EffectivePage.m_aColumns[1];
	Frame.m_CardGap = Page.m_CardGap;
	Frame.m_TwoColumns = EffectivePage.m_TwoColumns;
	return Frame;
}

inline SSettingsShellLayoutFrame ResolveSettingsShellLayout(const CUIRect &AvailableRect, const float BottomReservedHeight = 0.0f, const bool SidebarOnLeft = false, const bool SidebarCollapsed = false)
{
	SSettingsShellLayoutFrame Frame = ResolveSettingsShellLayoutAnimated(AvailableRect, BottomReservedHeight, SidebarOnLeft, SidebarCollapsed ? 1.0f : 0.0f);
	Frame.m_SidebarCollapsed = SidebarCollapsed;
	return Frame;
}

#endif
