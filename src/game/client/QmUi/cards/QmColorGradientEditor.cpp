#include "QmColorGradientEditor.h"

#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/components/menus.h>
#include <game/client/components/message_gradient.h>
#include <game/client/qm_icon.h>
#include <game/client/ui.h>
#include <game/localization.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>

using namespace FontIcons;

bool CMenus::DoColorGradientPaletteRow(const CUIRect &Row, const SQmGradientPaletteStops &Stops,
	CButtonContainer *pAddButton, CButtonContainer *pRemoveButton, const SSettingsContentMetrics &Metrics,
	bool HasAlpha, bool ReadOnly, CUIRect *pPreview)
{
	const auto Layout = ResolveQmGradientPaletteRow(Row, Metrics.m_ButtonHeight, Metrics.m_LineSpacing, Stops.Count());
	if(pPreview != nullptr)
		*pPreview = Layout.m_Preview;
	return DoColorGradientPaletteRowInLayout(Layout, Stops, pAddButton, pRemoveButton, Metrics, HasAlpha, ReadOnly);
}

bool CMenus::DoColorGradientPaletteRowInLayout(const SQmGradientPaletteRowLayout &Layout, const SQmGradientPaletteStops &Stops,
	CButtonContainer *pAddButton, CButtonContainer *pRemoveButton, const SSettingsContentMetrics &Metrics,
	bool HasAlpha, bool ReadOnly)
{
	const int NumColors = Stops.Count();
	if(Layout.m_SwatchSide <= 0.0f)
		return false;

	const bool CanEdit = !ReadOnly && !Ui()->RenderOnly();
	CUiScopedPointerInputSuppression SuppressPointer(Ui(), !CanEdit);
	bool Changed = false;
	for(int Index = 0; Index < NumColors; ++Index)
	{
		const CUIRect ColorButton = Layout.Swatch(Index);
		unsigned *pColor = Stops.m_Colors[Index];
		const unsigned Packed = DoButton_ColorPicker(&ColorButton, pColor, HasAlpha).Pack(HasAlpha);
		if(CanEdit && Packed != *pColor)
		{
			*pColor = Packed;
			Changed = true;
		}
	}

	const bool CanRemove = Stops.CanRemove();
	const bool CanAdd = Stops.CanAdd();
	if(DoButton_Menu_QmIcon(pRemoveButton, EQmIcon::MINUS, FONT_ICON_MINUS, CanRemove ? 0 : -1, &Layout.m_Remove, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, ui_token::radius::PILL, 0.0f, ColorRGBA(1.0f, 1.0f, 1.0f, 0.5f), nullptr, Metrics.m_BodySize) && CanRemove && CanEdit)
	{
		if(m_ColorPickerPopupContext.m_pHslaColor == Stops.m_Colors[NumColors - 1])
			Ui()->ClosePopupMenu(&m_ColorPickerPopupContext);
		Changed |= Stops.Remove();
	}
	if(DoButton_Menu_QmIcon(pAddButton, EQmIcon::PLUS, FONT_ICON_PLUS, CanAdd ? 0 : -1, &Layout.m_Add, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, ui_token::radius::PILL, 0.0f, ColorRGBA(1.0f, 1.0f, 1.0f, 0.5f), nullptr, Metrics.m_BodySize) && CanAdd && CanEdit)
		Changed |= Stops.Add();
	return Changed;
}

bool CMenus::DoColorGradientPalette(CUIRect *pView, unsigned *pBaseColor, char *pGradient, int GradientSize,
	CButtonContainer *pAddButton, CButtonContainer *pRemoveButton, unsigned *pColorValues,
	const SSettingsContentMetrics &Metrics, bool ToggleSpacing, bool BaseHasAlpha, CUIRect *pPreview)
{
	CSettingsContentLayoutFlow Flow(*pView);
	const float ColorLineHeight = std::max(Metrics.m_LineHeight, Metrics.m_ButtonHeight);
	const std::string Id = "gradient-palette-" + std::to_string(reinterpret_cast<std::uintptr_t>(pGradient));
	CUIRect ColorLine;
	// 调色板行自带行距：声明阶段记到上一行末尾，行后不再补 Space。
	if(!Flow.Control(Id.c_str(), ColorLineHeight, ColorLine))
		return false;
	if(ToggleSpacing)
		ColorLine.VSplitLeft(std::clamp(ColorLine.h + 5.0f, 0.0f, ColorLine.w), nullptr, &ColorLine);

	const SQmGradientPaletteBinding Binding{pBaseColor, pGradient, GradientSize, BaseHasAlpha};
	int NumColors = Binding.Load(pColorValues);
	std::array<unsigned *, CMessageGradient::MAX_COLORS> apColors;
	for(size_t Index = 0; Index < apColors.size(); ++Index)
		apColors[Index] = &pColorValues[Index];
	if(!DoColorGradientPaletteRow(ColorLine, {apColors, NumColors}, pAddButton, pRemoveButton, Metrics, true, !Flow.Input(), pPreview))
		return false;
	Binding.Store(pColorValues, NumColors);
	return true;
}

bool CMenus::DoColorGradientGeometry(CUIRect &Content, const SQmGradientGeometryBinding &Binding,
	SQmGradientGeometryState &State, const SSettingsContentMetrics &Metrics, float LabelWidth)
{
	CSettingsContentLayoutFlow Flow(Content);
	const bool ReadOnly = Ui()->RenderOnly();
	const auto Before = Binding.Values();
	const float RowHeight = std::max(Metrics.m_LineHeight, Metrics.m_ButtonHeight);
	const std::string Prefix = "gradient-geometry-" + std::to_string(reinterpret_cast<std::uintptr_t>(Binding.m_pType)) + "-";
	CUIRect Row, Label, Control;
	const auto NextRow = [&](const char *pId, const char *pText) {
		const std::string Id = Prefix + pId;
		// 行距同样由行自己声明，行后不再补 Space。
		const bool HasRow = Flow.Control(Id.c_str(), RowHeight, Row);
		if(!HasRow)
			return false;
		SplitSettingsControlRow(Row, Metrics, &Label, &Control);
		SLabelProperties Props;
		Props.m_MaxWidth = Label.w;
		Props.m_EllipsisAtEnd = true;
		Ui()->DoLabel(&Label, pText, Metrics.m_BodySize, TEXTALIGN_ML, Props);
		return true;
	};
	if(NextRow("type", Localize("Gradient type")))
	{
		const char *apTypes[] = {Localize("Linear gradient"), Localize("Radial gradient"), Localize("Angular gradient"), Localize("Reflected gradient"), Localize("Diamond gradient")};
		State.m_TypeDropdown.m_SelectionPopupContext.m_pScrollRegion = &State.m_TypeScroll;
		const int Type = DoSettingsDropDown(&Control, std::clamp(*Binding.m_pType, 0, 4), apTypes, std::size(apTypes), State.m_TypeDropdown);
		if(Flow.Input() && !ReadOnly)
			*Binding.m_pType = Type;
	}
	const auto Slider = [&](const char *pId, const char *pText, int *pValue, int Min, int Max, const char *pUnit) {
		if(NextRow(pId, pText))
			RenderQmSettingsSliderWithValueInput(pValue, Control, pValue, Min, Max, pUnit, ReadOnly);
	};
	if(*Binding.m_pType == 1)
	{
		if(NextRow("radial-help", ""))
		{
			SLabelProperties Props;
			Props.m_MaxWidth = Row.w;
			Props.m_EllipsisAtEnd = true;
			Ui()->DoLabel(&Row, Localize("Radial gradients spread from the center"), Metrics.m_BodySize, TEXTALIGN_ML, Props);
		}
	}
	else
		Slider("direction", Localize("Gradient direction"), Binding.m_pAngle, 0, 360, "°");
	Slider("center-x", Localize("Gradient horizontal position"), Binding.m_pCenterX, 0, 100, "%");
	Slider("center-y", Localize("Gradient vertical position"), Binding.m_pCenterY, 0, 100, "%");
	Slider("range", Localize("Gradient range"), Binding.m_pRange, 10, 200, "%");
	const std::string ReverseId = Prefix + "reverse";
	if(Flow.Control(ReverseId.c_str(), RowHeight, Row))
	{
		SSettingsFlowToggleSpec ReverseSpec;
		ReverseSpec.m_Checked = *Binding.m_pReverse != 0;
		ReverseSpec.m_pFlipValue = Binding.m_pReverse;
		ReverseSpec.m_pConfigValue = Binding.m_pReverse;
		ReverseSpec.m_pOverrideValue = Binding.m_pReverse;
		ReverseSpec.m_ProcessInput = Flow.Input() && !ReadOnly;
		ReverseSpec.m_FontSize = Metrics.m_BodySize;
		DoSettingsFlowToggleRect(Row, SETTINGS_QMCLIENT, -1, -1, Binding.m_pReverse, "gradient-geometry-reverse", Localize("Reverse gradient colors"), ReverseSpec);
	}
	return Before != Binding.Values();
}
