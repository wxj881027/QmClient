#ifndef GAME_CLIENT_QMUI_SETTINGSROWINPUT_H
#define GAME_CLIENT_QMUI_SETTINGSROWINPUT_H

#include "SettingsRow.h"
#include "UiForms.h"

#include <game/client/components/menus.h>
#include <game/client/ui.h>

#include <utility>

// 设置输入行的高层 UI 组件：依赖 CMenus/UiForms，与纯布局的 SettingsRow.h 分离，
// 避免只链接布局逻辑的测试目标被 UI 符号污染。
namespace qm_settings_row
{
	struct SSettingsInputRowOptions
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

		ui_widget::SInputFieldOptions m_Input;
	};

	struct SSettingsInputRowResult
	{
		bool m_Visible = false;
		ui_widget::SInputFieldResult m_Field;
		ui_widget::SInputFieldLayout m_Layout;
		CUIRect m_Row{};
		CUIRect m_LabelRect{};
		CUIRect m_ControlRect{};

		explicit operator bool() const { return m_Visible; }
	};

	template<typename FOnResult>
	SSettingsInputRowResult SettingsInputRow(CMenus *pMenus, const IUiContext &Ctx, CSettingsContentLayoutFlow &Flow, const char *pId, CLineInput *pInput, const SSettingsContentMetrics &Metrics, const SSettingsInputRowOptions &Options, FOnResult &&OnResult)
	{
		SSettingsInputRowResult Result;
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
		if(pInput != nullptr && Ctx.m_pUi != nullptr)
		{
			ui_widget::SInputFieldOptions InputOptions = Options.m_Input;
			if(InputOptions.m_FontSize <= 0.0f)
				InputOptions.m_FontSize = Metrics.m_BodySize;
			Result.m_Field = ui_widget::InputField(Ctx, pInput, Result.m_ControlRect, InputOptions, &Result.m_Layout);
			OnResult(Result);
		}
		return Result;
	}

	inline SSettingsInputRowResult SettingsInputRow(CMenus *pMenus, const IUiContext &Ctx, CSettingsContentLayoutFlow &Flow, const char *pId, CLineInput *pInput, const SSettingsContentMetrics &Metrics, const SSettingsInputRowOptions &Options)
	{
		return SettingsInputRow(pMenus, Ctx, Flow, pId, pInput, Metrics, Options, [](const SSettingsInputRowResult &) {});
	}
} // namespace qm_settings_row

#endif
