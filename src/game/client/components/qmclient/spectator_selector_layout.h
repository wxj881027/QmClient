#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SPECTATOR_SELECTOR_LAYOUT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SPECTATOR_SELECTOR_LAYOUT_H

#include "spectator_tele_search.h"

#include <engine/shared/config.h>

#include <game/client/QmUi/UiTokens.h>
#include <game/client/animstate.h>
#include <game/client/render.h>
#include <game/client/ui_rect.h>

#include <algorithm>
#include <array>

namespace qm_spectator_layout
{
	struct SDensity
	{
		float m_HalfWidth = 300.0f;
		float m_FontSize = 20.0f;
		float m_RowHeight = 60.0f;
		float m_TeeSizeMod = 1.0f;
		float m_Radius = 30.0f;
		int m_RowsPerColumn = 8;
		float m_BoxMove = -10.0f;
		float m_BoxOffset = 0.0f;
	};

	inline SDensity Density(int PlayerCount)
	{
		SDensity Result;
		if(PlayerCount > 128)
		{
			Result.m_RowsPerColumn = (PlayerCount + 3) / 4;
			Result.m_RowHeight = 576.0f / Result.m_RowsPerColumn;
			Result.m_FontSize = std::max(6.0f, Result.m_RowHeight - ui_token::spacing::XS);
			Result.m_TeeSizeMod = Result.m_RowHeight / 60.0f;
			Result.m_Radius = 3.0f;
			Result.m_BoxMove = 0.0f;
		}
		else if(PlayerCount > 32)
		{
			// 各密度档保留原列容量，增加行高；面板和 CP 底栏由内容高度扩展。
			Result.m_RowsPerColumn = PlayerCount > 96 ? 32 : (PlayerCount > 64 ? 24 : 16);
			Result.m_RowHeight = 576.0f / Result.m_RowsPerColumn;
			Result.m_FontSize = PlayerCount > 96 ? 15.0f : (PlayerCount > 64 ? 16.0f : 18.0f);
			Result.m_TeeSizeMod = PlayerCount > 96 ? 0.3f : (PlayerCount > 64 ? 0.45f : 0.7f);
			Result.m_Radius = PlayerCount > 96 ? 5.0f : (PlayerCount > 64 ? 6.0f : 10.0f);
			Result.m_BoxMove = 3.0f;
			Result.m_BoxOffset = 6.0f;
		}
		if(PlayerCount > 16)
			Result.m_HalfWidth = 600.0f;
		return Result;
	}

	inline void FitTeeToRow(CTeeRenderInfo &Info, float RowHeight)
	{
		const CAnimState *pIdle = CAnimState::GetIdle();
		float RenderedHeight;
		if(Info.m_aSixup[g_Config.m_ClDummy].PartTexture(protocol7::SKINPART_BODY).IsValid())
			RenderedHeight = Info.m_Size * 1.24f;
		else
		{
			vec2 Offset, BodyOffset;
			float BodyWidth, BodyHeight;
			CRenderTools::GetRenderTeeOffsetToRenderedTee(pIdle, &Info, Offset);
			CRenderTools::GetRenderTeeBodySize(pIdle, &Info, BodyOffset, BodyWidth, BodyHeight);
			float AnimScale, BaseSize, BodyScale;
			CRenderTools::GetRenderTeeAnimScaleAndBaseSize(&Info, AnimScale, BaseSize);
			CRenderTools::GetRenderTeeBodyScale(BaseSize, BodyScale);
			const float BodyTop = pIdle->GetBody()->m_Y * AnimScale - 32.0f * BodyScale + BodyOffset.y;
			RenderedHeight = -2.0f * (BodyTop + Offset.y);
		}
		// 按皮肤实际墨迹缩放，包含胖皮肤和脚部；上下各留出一成行高。
		const float AvailableHeight = RowHeight * 0.8f;
		if(RenderedHeight > AvailableHeight)
			Info.m_Size *= AvailableHeight / RenderedHeight;
	}

	struct SSelectorLayout
	{
		vec2 m_ContentCenter;
		CUIRect m_Panel;
		CUIRect m_Mouse;
		CUIRect m_SearchRow;
		CUIRect m_TeleGrid;
		CUIRect m_PreviousPage;
		CUIRect m_NextPage;
		std::array<CUIRect, qm_spectator_tele::NUMBERS_PER_PAGE> m_aTeleCells{};

		int TeleSlotAt(vec2 Mouse) const
		{
			for(int Slot = 0; Slot < qm_spectator_tele::NUMBERS_PER_PAGE; ++Slot)
				if(m_aTeleCells[Slot].Inside(Mouse))
					return Slot;
			return -1;
		}
	};

	struct SGroupTitleLayout
	{
		CUIRect m_Label;
		CUIRect m_Divider;
		float m_Height;
	};

	inline SGroupTitleLayout GroupTitle(vec2 Position, float Width, float TitleHeight, float Scale)
	{
		const float Padding = ui_token::spacing::SM * Scale;
		const float DividerGap = ui_token::spacing::XS * Scale;
		SGroupTitleLayout Layout{};
		Layout.m_Label = {Position.x, Position.y + Padding, Width, TitleHeight};
		Layout.m_Divider = {Position.x, Layout.m_Label.y + TitleHeight + DividerGap, Width, Scale};
		// 测量与绘制共用包含上下留白的高度，底栏跟随最后一行下移。
		Layout.m_Height = Padding + TitleHeight + DividerGap + Layout.m_Divider.h + Padding;
		return Layout;
	}

	template<typename F>
	int TeamBandEnd(int FirstRow, int GroupEnd, F &&TeamAt)
	{
		const int Team = TeamAt(FirstRow);
		int End = FirstRow + 1;
		while(End < GroupEnd && TeamAt(End) == Team)
			++End;
		return End;
	}

	constexpr float SELECTOR_SCREEN_HEIGHT = 1200.0f;

	inline SSelectorLayout Build(vec2 Center, float HalfWidth, int TeleCount, float PlayersBottom = 0.0f, float Scale = 1.0f)
	{
		constexpr float Padding = 20.0f;
		const float HalfHeight = 300.0f * Scale;
		const float PanelWidth = HalfWidth * 2.0f;
		const float SearchTop = std::max(310.0f * Scale, PlayersBottom + Padding);
		const float HeaderHeight = Padding * Scale;
		const float Gap = ui_token::spacing::SM * Scale;
		const int Rows = TeleCount > qm_spectator_tele::GRID_COLUMNS ? 2 : 1;
		// 末页也保留整页高度，翻页时玩家列表和按钮不会在光标下移动。
		// 高密度手机布局为面板进出动画留出上下余量。
		const float Available = SELECTOR_SCREEN_HEIGHT - 2.0f * Padding - HalfHeight - SearchTop - HeaderHeight - Rows * Gap;
		const float CellHeight = std::clamp(Available / Rows, HeaderHeight, HeaderHeight * 2.0f);
		const float PanelBottom = TeleCount > 0 ? SearchTop + HeaderHeight + Rows * (CellHeight + Gap) + Padding : std::max(HalfHeight, PlayersBottom + Padding);
		const float PanelHeight = HalfHeight + PanelBottom;
		SSelectorLayout Layout{};
		Layout.m_Panel = {Center.x - HalfWidth, Center.y - PanelHeight * 0.5f, PanelWidth, PanelHeight};
		Layout.m_ContentCenter = {Center.x, Layout.m_Panel.y + HalfHeight};
		Layout.m_Panel.Margin(Padding, &Layout.m_Mouse);
		if(TeleCount <= 0)
			return Layout;

		const float SearchWidth = std::max(0.0f, std::min(560.0f * Scale, PanelWidth - Padding * 2.0f));
		Layout.m_SearchRow = {Center.x - SearchWidth * 0.5f, Layout.m_ContentCenter.y + SearchTop, SearchWidth, HeaderHeight};
		Layout.m_TeleGrid = {Layout.m_SearchRow.x, Layout.m_SearchRow.y + HeaderHeight + Gap, SearchWidth, Rows * (CellHeight + Gap) - Gap};
		CUIRect Cells = Layout.m_TeleGrid;
		if(TeleCount > qm_spectator_tele::NUMBERS_PER_PAGE)
		{
			const float ArrowWidth = HeaderHeight * 2.0f;
			Cells.VSplitLeft(ArrowWidth, &Layout.m_PreviousPage, &Cells);
			Cells.VSplitRight(ArrowWidth, &Cells, &Layout.m_NextPage);
			Cells.VMargin(Gap, &Cells);
		}
		constexpr int Columns = qm_spectator_tele::GRID_COLUMNS;
		const float CellWidth = (Cells.w - (Columns - 1) * Gap) / Columns;
		for(int Slot = 0; Slot < std::min(TeleCount, qm_spectator_tele::NUMBERS_PER_PAGE); ++Slot)
		{
			Layout.m_aTeleCells[Slot] = {Cells.x + (Slot % Columns) * (CellWidth + Gap),
				Cells.y + (Slot / Columns) * (CellHeight + Gap), CellWidth, CellHeight};
		}
		return Layout;
	}

	inline CUIRect ViewTab(const SSelectorLayout &Layout, int Index, float Scale)
	{
		const float Step = Layout.m_Panel.w / 3.0f;
		return {Layout.m_Panel.x + 20.0f * Scale + Step * Index, Layout.m_Panel.y + 20.0f * Scale, Step - 40.0f * Scale, 60.0f * Scale};
	}

	inline float PlayerListStart(float Scale)
	{
		return -190.0f * Scale;
	}

	inline vec2 ClampMouse(const SSelectorLayout &Layout, vec2 Center, vec2 Mouse)
	{
		return vec2(std::clamp(Mouse.x, Layout.m_Mouse.x - Center.x, Layout.m_Mouse.x + Layout.m_Mouse.w - Center.x),
			std::clamp(Mouse.y, Layout.m_Mouse.y - Center.y, Layout.m_Mouse.y + Layout.m_Mouse.h - Center.y));
	}

	inline vec2 TouchPosition(vec2 Position, vec2 ScreenSize, vec2 Center)
	{
		// 面板动画会改变中心；触点仍对应原始屏幕位置。
		return Position * ScreenSize - Center;
	}
}

#endif
