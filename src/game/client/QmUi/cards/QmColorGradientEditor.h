#ifndef GAME_CLIENT_QMUI_CARDS_QMCOLORGRADIENTEDITOR_H
#define GAME_CLIENT_QMUI_CARDS_QMCOLORGRADIENTEDITOR_H

#include <game/client/QmUi/QmGradientGeometry.h>
#include <game/client/components/message_gradient.h>
#include <game/client/ui.h>
#include <game/client/ui_scrollregion.h>

#include <algorithm>
#include <span>

// 调色板只编辑已绑定的色标。持久化由各卡片原有的配置负责。
struct SQmGradientPaletteStops
{
	std::span<unsigned *const> m_Colors;
	int &m_Count;

	int Count() const { return std::clamp(m_Count, 1, (int)m_Colors.size()); }
	bool CanAdd() const { return Count() < (int)m_Colors.size(); }
	bool CanRemove() const { return Count() > 1; }

	bool Add() const
	{
		if(!CanAdd())
			return false;
		const int Index = Count();
		*m_Colors[Index] = *m_Colors[Index - 1];
		m_Count = Index + 1;
		return true;
	}

	bool Remove() const
	{
		if(!CanRemove())
			return false;
		m_Count = Count() - 1;
		return true;
	}
};

struct SQmGradientPaletteRowLayout
{
	CUIRect m_Swatches;
	CUIRect m_Preview;
	CUIRect m_Remove;
	CUIRect m_Add;
	CUIRect m_Reset;
	float m_SwatchSide;
	float m_Gap;

	CUIRect Swatch(int Index) const
	{
		return {m_Swatches.x + Index * (m_SwatchSide + m_Gap),
			m_Swatches.y + (m_Swatches.h - m_SwatchSide) * 0.5f, m_SwatchSide, m_SwatchSide};
	}
};

inline SQmGradientPaletteRowLayout ResolveQmGradientPaletteRow(const CUIRect &Row, float ButtonHeight, float Spacing, int Count, bool WithReset = false)
{
	const float Width = std::max(0.0f, Row.w);
	const float GapSlots = static_cast<float>(Count + 1 + (WithReset ? 2 : 0));
	const float Gap = std::clamp(Spacing, 0.0f, Width / (2.0f * GapSlots));
	CUIRect PaletteRow = Row;
	SQmGradientPaletteRowLayout Layout{};
	if(WithReset)
	{
		const float ResetSide = std::min(std::max(0.0f, std::min(ButtonHeight, Row.h)), Width);
		CUIRect ResetSlot;
		PaletteRow.VSplitRight(ResetSide, &PaletteRow, &ResetSlot);
		ResetSlot.HMargin((ResetSlot.h - ResetSide) * 0.5f, &ResetSlot);
		ResetSlot.VMargin((ResetSlot.w - ResetSide) * 0.5f, &ResetSlot);
		PaletteRow.VSplitRight(Gap, &PaletteRow, nullptr);
		PaletteRow.h = Row.h;
		PaletteRow.y = Row.y;
		// 右侧动作按钮与滑块共用行高，重置按钮单独留出一格。
		Layout.m_Reset = ResetSlot;
	}
	const float Available = std::max(0.0f, PaletteRow.w - Gap * (Count + 1));
	const float PreferredSide = std::max(0.0f, std::min(ButtonHeight, Row.h));
	const float ActionSide = std::min(PreferredSide, Available / (2.0f + Count * 0.5f));

	CUIRect Actions;
	PaletteRow.VSplitRight(ActionSide * 2.0f + Gap * 2.0f, &Layout.m_Swatches, &Actions);
	Actions.VSplitRight(ActionSide, &Actions, &Layout.m_Add);
	Actions.VSplitRight(Gap, &Actions, nullptr);
	Actions.VSplitRight(ActionSide, nullptr, &Layout.m_Remove);
	Layout.m_Add.HMargin((Layout.m_Add.h - ActionSide) * 0.5f, &Layout.m_Add);
	Layout.m_Remove.HMargin((Layout.m_Remove.h - ActionSide) * 0.5f, &Layout.m_Remove);
	Layout.m_SwatchSide = std::min(PreferredSide, (Available - ActionSide * 2.0f) / Count);
	Layout.m_Gap = Gap;
	const CUIRect LastSwatch = Layout.Swatch(Count - 1);
	const float PreviewRight = Layout.m_Swatches.x + Layout.m_Swatches.w;
	// 给较短的色块组统一预览起点，色块较多时再向右让位。
	const float PreviewLeft = std::min(PreviewRight, std::max(Layout.m_Swatches.x + Layout.m_Swatches.w / 3.0f, LastSwatch.x + LastSwatch.w + Gap));
	Layout.m_Preview = {PreviewLeft, LastSwatch.y, PreviewRight - PreviewLeft, LastSwatch.h};
	return Layout;
}

// 只绑定配置；色标透明度与单色配置中的整体不透明度分别保存。
struct SQmGradientPaletteBinding
{
	unsigned *m_pBaseColor;
	char *m_pGradient;
	int m_GradientSize;
	bool m_BaseHasAlpha;

	int Load(unsigned *pColors) const
	{
		const int Count = CMessageGradient::Unpack(m_pGradient, pColors, CMessageGradient::MAX_COLORS);
		if(Count > 0)
			return Count;
		pColors[0] = ColorHSLA(*m_pBaseColor, m_BaseHasAlpha).WithAlpha(1.0f).Pack(true);
		return 1;
	}

	void Store(const unsigned *pColors, int Count) const
	{
		const float OverallAlpha = ColorHSLA(*m_pBaseColor, m_BaseHasAlpha).a;
		*m_pBaseColor = ColorHSLA(pColors[0], true).WithAlpha(OverallAlpha).Pack(m_BaseHasAlpha);
		if(Count == 1 && (pColors[0] >> 24) == 0xffu)
			CMessageGradient::Reset(m_pGradient, m_GradientSize);
		else
			CMessageGradient::Pack(pColors, Count, m_pGradient, m_GradientSize);
	}

	int Opacity() const
	{
		return round_to_int(ColorHSLA(*m_pBaseColor, m_BaseHasAlpha).a * 100.0f);
	}

	void SetOpacity(int Opacity) const
	{
		*m_pBaseColor = ColorHSLA(*m_pBaseColor, m_BaseHasAlpha).WithAlpha(std::clamp(Opacity, 0, 100) / 100.0f).Pack(m_BaseHasAlpha);
	}
};

struct SQmGradientGeometryState
{
	CUi::SDropDownState m_TypeDropdown;
	CScrollRegion m_TypeScroll;
};

#endif
