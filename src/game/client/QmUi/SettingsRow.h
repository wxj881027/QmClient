#ifndef GAME_CLIENT_QMUI_SETTINGSROW_H
#define GAME_CLIENT_QMUI_SETTINGSROW_H

#include "SettingsContentLayout.h"
#include "SettingsPageLayout.h"
#include "SettingsRowReveal.h"

#include <algorithm>
#include <string>
#include <type_traits>
#include <utility>

// 设置页行级组件：把「声明行 + 行距 + 行内切分」收进一处。
// 行距默认由 CSettingsContentLayoutFlow 的卡片默认行距给出，调用点不再手写 RowGap / 行后 Space。
namespace qm_settings_row
{
	inline constexpr float AUTO_SPACING = CSettingsContentLayoutFlow::AUTO_SPACING;

	class CSettingsRow
	{
		CUIRect m_Rect{};
		bool m_HasRect = false;

	public:
		CSettingsRow(CSettingsContentLayoutFlow &Flow, const char *pId, float Height, float SpacingBefore = AUTO_SPACING) :
			m_HasRect(Flow.Control(pId, Height, m_Rect, SpacingBefore)) {}

		explicit operator bool() const { return m_HasRect; }
		bool Visible() const { return m_HasRect; }
		CUIRect &Get() { return m_Rect; }
		const CUIRect &Get() const { return m_Rect; }

		void Split(const SSettingsContentMetrics &Metrics, CUIRect &Label, CUIRect &Control, ESettingsControlWidth Width = ESettingsControlWidth::FILL) const
		{
			SplitSettingsControlRow(m_Rect, Metrics, &Label, &Control, Width);
		}
	};

	// 小字说明/状态行：行前自动补默认行距，行尾间距交给下一行声明。
	template<typename FMeasure, typename FDraw>
	void NoteRow(CSettingsContentLayoutFlow &Flow, const char *pId, const char *pText, float Indent, float FontSize, FMeasure &&Measure, FDraw &&Draw, float MinimumHeight = 0.0f, float SpacingBefore = AUTO_SPACING)
	{
		Flow.Text(pId, pText, Indent, FontSize, std::forward<FMeasure>(Measure), std::forward<FDraw>(Draw), MinimumHeight, SpacingBefore);
	}

	// 两列说明行（标签列 / 值列）：行前自动补默认行距，行尾交给下一行。
	template<typename FMeasure, typename FDraw>
	void TextColumnsRow(CSettingsContentLayoutFlow &Flow, const char *pId, const char *pPrimary, const char *pSecondary, float FontSize, float MinimumHeight, float PrimaryFraction, float ColumnGap, FMeasure &&Measure, FDraw &&Draw, float SpacingBefore = AUTO_SPACING)
	{
		Flow.TextColumns(pId, pPrimary, pSecondary, FontSize, MinimumHeight, PrimaryFraction, ColumnGap, std::forward<FMeasure>(Measure), std::forward<FDraw>(Draw), SpacingBefore);
	}

	// 高层说明行：测量基线补偿与绘制属性留在组件里，卡片不再重复写 TextBoundingBox/DoLabel。
	inline void TextNoteRow(CSettingsContentLayoutFlow &Flow, CUi &Ui, ITextRender &TextRender, const char *pId, const char *pText, float Indent, float FontSize, float MinimumHeight = 0.0f, float SpacingBefore = AUTO_SPACING)
	{
		NoteRow(Flow, pId, pText, Indent, FontSize, [&TextRender](const char *pValue, float Width, float Size) { return TextRender.TextBoundingBox(Size, pValue, -1, Width).m_H + Size * 0.25f; }, [&Ui, FontSize](const CUIRect &Row, const char *pValue) {
				SLabelProperties Props;
				Props.m_MaxWidth = Row.w;
				Ui.DoLabel(&Row, pValue, FontSize, TEXTALIGN_ML, Props); }, MinimumHeight, SpacingBefore);
	}

	// 次级说明/状态行：与 TextNoteRow 同一套测量，固定次级文字色。
	inline void SecondaryNoteRow(CSettingsContentLayoutFlow &Flow, CUi &Ui, ITextRender &TextRender, const char *pId, const char *pText, float Indent, float FontSize, float MinimumHeight = 0.0f, float SpacingBefore = AUTO_SPACING)
	{
		NoteRow(Flow, pId, pText, Indent, FontSize, [&TextRender](const char *pValue, float Width, float Size) { return TextRender.TextBoundingBox(Size, pValue, -1, Width).m_H + Size * 0.25f; }, [&Ui, &TextRender, FontSize](const CUIRect &Row, const char *pValue) {
				SLabelProperties Props;
				Props.m_MaxWidth = Row.w;
				QmDrawSettingsSecondaryLabel(Ui, TextRender, Row, pValue, FontSize, TEXTALIGN_ML, Props); }, MinimumHeight, SpacingBefore);
	}

	// 设置输入行的纯布局部分：声明行并切分标签/控件列，不依赖 UI 渲染。
	struct SSettingsInputRowLayout
	{
		bool m_Visible = false;
		CUIRect m_Row{};
		CUIRect m_LabelRect{};
		CUIRect m_ControlRect{};

		explicit operator bool() const { return m_Visible; }
	};

	inline SSettingsInputRowLayout DeclareSettingsInputRow(CSettingsContentLayoutFlow &Flow, const char *pId, const SSettingsContentMetrics &Metrics, float Height, float SpacingBefore = AUTO_SPACING, ESettingsControlWidth ControlWidth = ESettingsControlWidth::FILL, float MeasuredWidth = 0.0f)
	{
		SSettingsInputRowLayout Layout;
		if(!Flow.Control(pId, Height, Layout.m_Row, SpacingBefore))
			return Layout;
		Layout.m_Visible = true;
		SplitSettingsControlRow(Layout.m_Row, Metrics, &Layout.m_LabelRect, &Layout.m_ControlRect, ControlWidth, MeasuredWidth);
		return Layout;
	}

	// 条件控制块 reveal：透传当前页动效、从属缩进和行距；默认缩进沿用 SettingsDependentRows
	// 的 SubRowIndent，不把 IndentOverride 缺省成 0。
	inline SettingsDependentRows RevealGroup(const char *pId, CUi *pUi, CSettingsContentLayoutFlow &Flow, bool Visible, float DeltaTime, int MotionLevel, float UiScale, uint64_t Frame = UINT64_MAX, float IndentOverride = -1.0f, float LineSpacing = -1.0f)
	{
		return SettingsDependentRows::Reveal(pId, pUi, Flow, Visible, DeltaTime, MotionLevel, UiScale, Frame, IndentOverride, LineSpacing);
	}

	inline SettingsDependentRows RevealGroup(const char *pId, CMenus *pMenus, CSettingsContentLayoutFlow &Flow, bool Visible, float IndentOverride = -1.0f, float LineSpacing = -1.0f)
	{
		return SettingsDependentRows::Reveal(pId, pMenus, Flow, Visible, IndentOverride, LineSpacing);
	}

	// 条件行/整组 reveal 的统一入口：自动带入当前页动效参数和从属缩进，
	// 卡片只需在回调里声明行内容，不再手工拼 SettingsDependentRows::Reveal。
	template<typename FRow>
	bool RevealRow(CMenus *pMenus, CSettingsContentLayoutFlow &Flow, const char *pId, bool Visible, FRow &&Row, float IndentOverride = -1.0f, float LineSpacing = -1.0f)
	{
		const auto Reveal = RevealGroup(pId, pMenus, Flow, Visible, IndentOverride, LineSpacing);
		if(!Reveal)
			return false;
		if constexpr(std::is_void_v<std::invoke_result_t<FRow, float>>)
		{
			Row(Reveal.Progress());
			return true;
		}
		else
			return static_cast<bool>(Row(Reveal.Progress()));
	}

	// 条件说明行的内容记忆：消失过程中继续显示上一份文本并随 reveal 淡出。
	struct SFadeText
	{
		std::string m_LastText;
	};

	// 带默认显隐动画的说明行：Visible 变化时由 SettingsDependentRows 驱动行高与透明度；
	// 消失时保留最后文本直到收起完成。卡片内直接传 CMenus* 即可复用当前页的动效参数。
	template<typename FMeasure, typename FDraw>
	bool RevealNoteRow(CSettingsContentLayoutFlow &Flow, CMenus *pMenus, const char *pId, bool Visible, const char *pText, SFadeText &State,
		float Indent, float FontSize, FMeasure &&Measure, FDraw &&Draw, float MinimumHeight = 0.0f, float SpacingBefore = AUTO_SPACING,
		float IndentOverride = -1.0f, float LineSpacing = -1.0f)
	{
		if(Visible && pText != nullptr && State.m_LastText != pText)
			State.m_LastText = pText;
		// 即使当前没有任何文本也要进入 Reveal：先把弹簧初始化在隐藏态，首次出现才有淡入。
		const auto Reveal = SettingsDependentRows::Reveal(pId, pMenus, Flow, Visible, IndentOverride, LineSpacing);
		if(!Reveal)
		{
			if(!Visible)
				State.m_LastText.clear();
			return false;
		}
		if(!Visible && State.m_LastText.empty())
			return false;
		NoteRow(Flow, pId, Visible && pText != nullptr ? pText : State.m_LastText.c_str(), Indent, FontSize,
			std::forward<FMeasure>(Measure), std::forward<FDraw>(Draw), MinimumHeight, SpacingBefore);
		return true;
	}
} // namespace qm_settings_row

#endif
