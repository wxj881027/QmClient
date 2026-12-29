#ifndef GAME_CLIENT_QMUI_SETTINGSROWCONTROL_H
#define GAME_CLIENT_QMUI_SETTINGSROWCONTROL_H

#include "SettingsRow.h"

#include <game/client/components/menus.h>
#include <game/client/ui.h>

#include <utility>

// 设置页标准「标签列 + 控件列」行组件：统一声明行、切分列、绘制标签与自动行距。
// 开关/输入等高层行组件复用本文件；专用控件（滑块、取色器、下拉等）只提供控制体回调。
namespace qm_settings_row
{
	struct SSettingsControlRowOptions
	{
		float m_Height = 0.0f;
		float m_SpacingBefore = AUTO_SPACING;
		ESettingsControlWidth m_ControlWidth = ESettingsControlWidth::FILL;
		float m_MeasuredWidth = 0.0f;

		// 标签与搜索/文本计划上下文。m_pTextId 缺省沿用行 ID；m_UseMenuLabel=false 保留纯 DoLabel 行。
		int m_Page = -1;
		int m_Tab = -1;
		int m_Subtab = -1;
		const char *m_pLabel = nullptr;
		const char *m_pTextId = nullptr;
		float m_LabelFontSize = 0.0f;
		int m_LabelMaxWidth = -1;
		bool m_UseMenuLabel = true;
		bool m_DrawSearchBackground = true;
		bool m_AllowHintSplit = true;
		bool m_ShowMetadataTip = true;
	};

	struct SSettingsControlRowResult
	{
		bool m_Visible = false;
		CUIRect m_Row{};
		CUIRect m_LabelRect{};
		CUIRect m_ControlRect{};

		explicit operator bool() const { return m_Visible; }
	};

	template<typename FControl>
	SSettingsControlRowResult SettingsControlRow(CMenus *pMenus, CSettingsContentLayoutFlow &Flow, const char *pId, const SSettingsContentMetrics &Metrics, const SSettingsControlRowOptions &Options, FControl &&Control)
	{
		SSettingsControlRowResult Result;
		const auto Layout = DeclareSettingsInputRow(Flow, pId, Metrics, Options.m_Height, Options.m_SpacingBefore, Options.m_ControlWidth, Options.m_MeasuredWidth);
		if(!Layout)
			return Result;
		Result.m_Visible = true;
		Result.m_Row = Layout.m_Row;
		Result.m_LabelRect = Layout.m_LabelRect;
		Result.m_ControlRect = Layout.m_ControlRect;
		const float LabelFontSize = Options.m_LabelFontSize > 0.0f ? Options.m_LabelFontSize : Metrics.m_BodySize;
		if(pMenus != nullptr && Options.m_pLabel != nullptr)
		{
			if(Options.m_UseMenuLabel)
			{
				SLabelProperties Props;
				Props.m_MaxWidth = Result.m_LabelRect.w;
				const char *pTextId = Options.m_pTextId != nullptr ? Options.m_pTextId : pId;
				pMenus->DoSettingsMenuLabel(Options.m_Page, Options.m_Tab, Options.m_Subtab, pTextId, &Result.m_LabelRect, Options.m_pLabel, LabelFontSize, TEXTALIGN_ML, Props, Options.m_LabelMaxWidth, Options.m_DrawSearchBackground, Options.m_AllowHintSplit, Options.m_ShowMetadataTip);
			}
			else
				pMenus->Ui()->DoLabel(&Result.m_LabelRect, Options.m_pLabel, LabelFontSize, TEXTALIGN_ML);
		}
		Control(Result);
		return Result;
	}

	// 自定义整行（预览、键位、行内说明等）：行声明与行距仍由行组件负责，绘制体只接收已定位行矩形。
	template<typename FDraw>
	bool SettingsCustomRow(CSettingsContentLayoutFlow &Flow, const char *pId, float Height, float SpacingBefore, FDraw &&Draw)
	{
		CUIRect Row;
		if(!Flow.Control(pId, Height, Row, SpacingBefore))
			return false;
		Draw(Row);
		return true;
	}

	// 滑块/数值行的统一入口：行声明与行距由行组件负责，DoSettingsScrollbarOption 继续负责标签、滑杆与数值写回。
	inline bool SettingsScrollbarRow(CMenus *pMenus, CSettingsContentLayoutFlow &Flow, int Page, int Tab, int Subtab, const char *pRowId, const char *pTextId, const char *pLabel, int *pOption, float Height, int Min, int Max, const IScrollbarScale *pScale = &CUi::ms_LinearScrollbarScale, unsigned Flags = 0u, const char *pSuffix = "", const char *pMaxText = nullptr, float SpacingBefore = AUTO_SPACING)
	{
		CUIRect Row;
		if(!Flow.Control(pRowId, Height, Row, SpacingBefore))
			return false;
		return pMenus->DoSettingsScrollbarOption(Page, Tab, Subtab, pTextId, pOption, pOption, &Row, pLabel, Min, Max, pScale, Flags, pSuffix, pMaxText);
	}

	// 颜色行的统一入口：行声明与行距由行组件负责，取色器继续负责标签、色块与重置按钮。
	inline bool SettingsColorRow(CMenus *pMenus, CSettingsContentLayoutFlow &Flow, CButtonContainer *pResetId, const char *pRowId, const SSettingsContentMetrics &Metrics, const char *pLabel, unsigned *pColorValue, const ColorRGBA &DefaultColor, float Height, float SpacingBefore = AUTO_SPACING, bool ToggleSpacing = false, int *pToggleValue = nullptr, bool Alpha = false, bool TrailingSpacing = false, bool AlphaPercent = false)
	{
		CUIRect Row;
		if(!Flow.Control(pRowId, Height, Row, SpacingBefore))
			return false;
		pMenus->DoSettingsColorRow(pResetId, Row, Metrics, pLabel, pColorValue, DefaultColor, ToggleSpacing, pToggleValue, Alpha, TrailingSpacing, AlphaPercent);
		return true;
	}
} // namespace qm_settings_row

#endif
