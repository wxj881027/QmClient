#ifndef GAME_CLIENT_QMUI_CARDS_QMPROFILESLAYOUT_H
#define GAME_CLIENT_QMUI_CARDS_QMPROFILESLAYOUT_H

#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/ui_listbox.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

class CGameClient;
class CProfile;
class CUi;

namespace qm_profiles_layout
{
	void RenderProfileCard(CUi *pUi, CGameClient *pGameClient, CUIRect Content, const CProfile &Profile,
		const SSettingsContentMetrics &Metrics, CUIRect *pDots = nullptr, int64_t CustomStartTime = 0);

	struct SProfileItemIds
	{
		CButtonContainer m_Row;
		CButtonContainer m_RightDoubleClick;
		CButtonContainer m_Delete;

		bool RightDoubleClicked(CUi &Ui, const CListboxItem &Item, float TrailingSize) const
		{
			if(!Item.m_Visible || !Ui.MouseButtonClicked(1) || Ui.IsPopupOpen() || Ui.PointerInputSuppressed() ||
				Ui.ActiveItem() != nullptr || Ui.HotItem() != &m_Row)
				return false;
			// 左键由列表处理。右键独立计次，两者都排除行尾的删除区域。
			const CUIRect Hit = Item.SelectionHitRect(TrailingSize);
			return Ui.MouseHovered(&Hit) && Ui.DoDoubleClickLogic(&m_RightDoubleClick);
		}
	};

	struct SProfileGalleryAction
	{
		int m_Selected;
		int m_ApplyTo = -1;
	};

	inline SProfileGalleryAction FinishProfileGallery(CListBox &List, int RightDoubleClick, bool ActiveDummy, bool DirectTouch)
	{
		const int Selected = List.DoEnd();
		if(RightDoubleClick >= 0)
			return {RightDoubleClick, 1};
		if(!List.WasItemActivated())
			return {Selected};
		// 只有鼠标左键双击固定应用到本体，回车和触摸双击仍跟随当前操控的角色。
		const bool LeftDoubleClick = List.WasItemSelected() && !DirectTouch;
		return {Selected, !LeftDoubleClick && ActiveDummy ? 1 : 0};
	}

	struct SProfilesPageLayout
	{
		bool m_HeroInline = false;
		bool m_WorkspaceSplit = false;
		float m_Gap = 0.0f;
		float m_GalleryWidth = 0.0f;
		float m_InspectorWidth = 0.0f;
		float m_ProfileRowHeight = 0.0f;
		float m_GalleryBaseHeight = 0.0f;
		float m_InspectorBaseHeight = 0.0f;
		int m_GalleryColumns = 1;
		int m_VisibleProfileRows = 0;
	};

	inline SProfilesPageLayout ResolveProfilesPageLayout(const float ContentWidth, const SSettingsContentMetrics &Metrics, const int ProfileCount)
	{
		SProfilesPageLayout Layout;
		const float Width = std::isfinite(ContentWidth) ? std::max(0.0f, ContentWidth) : 0.0f;
		const float Scale = std::max(0.0f, Metrics.m_UiScale);
		const float Padding = std::max(0.0f, Metrics.m_LineSpacing);
		const float LineHeight = std::max(0.0f, Metrics.m_LineHeight);
		Layout.m_Gap = std::max(0.0f, Metrics.m_SectionGap);

		Layout.m_HeroInline = Width >= ui_token::tclient::profiles::HERO_INLINE_MIN_WIDTH * Scale;

		Layout.m_WorkspaceSplit = Width >= ui_token::tclient::profiles::WORKSPACE_SPLIT_MIN_WIDTH * Scale;
		const float Gap = Layout.m_Gap;
		const float Available = std::max(0.0f, Width - Gap);
		if(Layout.m_WorkspaceSplit)
		{
			const float GalleryMin = std::min(Available, ui_token::tclient::profiles::GALLERY_COLUMN_MIN_WIDTH * Scale);
			const float InspectorMin = std::min(Available, ui_token::tclient::profiles::INSPECTOR_COLUMN_MIN_WIDTH * Scale);
			const float GalleryWidth = std::clamp(Available * ui_token::tclient::profiles::GALLERY_COLUMN_RATIO, GalleryMin, std::max(GalleryMin, Available - InspectorMin));
			Layout.m_GalleryWidth = std::min(GalleryWidth, Available);
			Layout.m_InspectorWidth = std::max(0.0f, Available - Layout.m_GalleryWidth);
		}
		else
		{
			Layout.m_GalleryWidth = Width;
			Layout.m_InspectorWidth = Width;
		}

		Layout.m_GalleryColumns = Layout.m_GalleryWidth >= ui_token::tclient::profiles::GALLERY_TWO_COLUMN_MIN_WIDTH * Scale ?
						  ui_token::tclient::profiles::GALLERY_COLUMNS :
						  1;
		Layout.m_GalleryBaseHeight = ui_token::tclient::DOUBLE * ui_token::tclient::profiles::PROFILE_PANEL_PADDING * Padding +
					     ui_token::tclient::profiles::PROFILE_HEADER_LINES * LineHeight +
					     std::max(0.0f, Metrics.m_LineSpacing);
		Layout.m_ProfileRowHeight = std::max(Metrics.m_ButtonHeight * ui_token::tclient::profiles::GALLERY_TEE_SCALE,
			ui_token::tclient::profiles::GALLERY_ROW_LINES * LineHeight +
				(ui_token::tclient::profiles::GALLERY_ROW_LINES - 1.0f) * Padding);
		const int CountRows = ProfileCount > 0 ? (ProfileCount + Layout.m_GalleryColumns - 1) / Layout.m_GalleryColumns : 0;
		const int VisibleRows = CountRows > 0 ? std::clamp(CountRows, 1, ui_token::tclient::profiles::GALLERY_VISIBLE_ROWS) : 0;
		Layout.m_VisibleProfileRows = VisibleRows;
		const float ListHeight = VisibleRows > 0 ?
						 ui_token::list::PaddedRowsHeight(VisibleRows, Layout.m_ProfileRowHeight, ui_token::list::ROW_SPACING, ui_token::list::ContainerPadding(Layout.m_ProfileRowHeight)) :
						 ui_token::tclient::profiles::GALLERY_EMPTY_ROWS * LineHeight;
		Layout.m_GalleryBaseHeight += ListHeight;

		const float PreviewHeight = std::max(Metrics.m_ButtonHeight * ui_token::tclient::profiles::INSPECTOR_TEE_SCALE,
			ui_token::tclient::profiles::INSPECTOR_PREVIEW_LINES * LineHeight +
				(ui_token::tclient::profiles::INSPECTOR_PREVIEW_LINES - 1.0f) * Padding);
		const float LabelRowHeight = ui_token::tclient::profiles::INSPECTOR_LABEL_ROWS * Metrics.m_ButtonHeight;
		const float EmoteSliderHeight = ResolveSettingsTeeEmoteSliderLayout({}, Metrics).m_Height;
		const float AtomRowsHeight = ((float)ui_token::tclient::profiles::ATOM_COUNT - 1.0f) * Metrics.m_ButtonHeight +
					     EmoteSliderHeight +
					     ((float)ui_token::tclient::profiles::ATOM_COUNT - 1.0f) * Padding;
		const float ActionHeight = ui_token::tclient::profiles::INSPECTOR_ACTION_ROWS * LineHeight +
					   (ui_token::tclient::profiles::INSPECTOR_ACTION_ROWS - 1.0f) * Padding;
		const float StatusHeight = ui_token::tclient::profiles::INSPECTOR_STATUS_ROWS * LineHeight;
		Layout.m_InspectorBaseHeight = ui_token::tclient::DOUBLE * ui_token::tclient::profiles::PROFILE_PANEL_PADDING * Padding +
					       ui_token::tclient::profiles::PROFILE_HEADER_LINES * LineHeight +
					       std::max(0.0f, Metrics.m_LineSpacing) +
					       LabelRowHeight +
					       std::max(0.0f, Metrics.m_LineSpacing) +
					       PreviewHeight +
					       std::max(0.0f, Metrics.m_LineSpacing) +
					       AtomRowsHeight +
					       std::max(0.0f, Metrics.m_LineSpacing) +
					       ActionHeight +
					       std::max(0.0f, Metrics.m_LineSpacing) +
					       StatusHeight;
		return Layout;
	}
} // namespace qm_profiles_layout

#endif // GAME_CLIENT_QMUI_CARDS_QMPROFILESLAYOUT_H
