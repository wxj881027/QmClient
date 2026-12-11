#include "QmEntryListEditor.h"

#include "UiButtons.h"
#include "UiTokens.h"

#include <engine/graphics.h>
#include <engine/textrender.h>

#include <game/client/components/tooltips.h>
#include <game/client/qm_icon.h>
#include <game/localization.h>

#include <algorithm>
#include <optional>

namespace qm_entry_list_editor
{
	namespace
	{
		float HeaderActionSize(const SMetrics &Metrics)
		{
			return std::max(0.0f, Metrics.m_HeaderHeight);
		}

		float HeaderActionGap(const SMetrics &Metrics)
		{
			return ui_token::spacing::SM * Metrics.m_UiScale;
		}

		bool DoHeaderAction(const IUiContext &Ctx, CButtonContainer *pButton, EQmIcon Icon, const char *pFallbackIcon,
			const CUIRect &Rect, const bool Enabled, const char *pTooltip)
		{
			if(Ctx.m_pUi == nullptr)
				return false;
			// 与绑定菜单右上角的添加/迁移动作保持同一套外观：不接管语义色，
			// 由按钮表面按自身底色计算前景；启用态必须是正常图标色，不能发灰。
			const ColorRGBA PreviousTextColor = Ctx.m_pUi->TextRender()->GetTextColor();
			Ctx.m_pUi->TextRender()->TextColor(ui_token::color::TEXT_PRIMARY);
			const bool Clicked = ui_widget::DoIconButton(Ctx, pButton, Icon, pFallbackIcon, 0, Rect, BUTTONFLAG_LEFT,
						     IGraphics::CORNER_ALL, Enabled, std::nullopt, true, nullptr, nullptr, Rect.h * 0.5f) != 0;
			Ctx.m_pUi->TextRender()->TextColor(PreviousTextColor);
			if(Ctx.m_pTooltips != nullptr && pTooltip != nullptr)
				Ctx.m_pTooltips->DoToolTipForRectDelayed(pButton, &Rect, pTooltip);
			return Enabled && Clicked;
		}
	} // namespace

	SResult Do(const IUiContext &Ctx, SState &State, const CUIRect &Rect, const SMetrics &Metrics, const char *pTitle,
		const std::vector<SItem> &vItems, const int SelectedIndex, const bool Enabled, const SOptions &Options)
	{
		SResult Result;
		Result.m_Selected = SelectedIndex;
		CUi *pUi = Ctx.m_pUi;
		if(pUi == nullptr)
			return Result;

		const SLayout Layout = ResolveLayout(Rect, Metrics, (int)vItems.size(), Options);
		const float ActionSize = HeaderActionSize(Metrics);
		const float ActionGap = HeaderActionGap(Metrics);

		if(Options.m_ShowHeader)
		{
			// 标题行：标题吃剩余宽度，次要动作在左、添加按钮固定在右端。
			CUIRect Header = Layout.m_Header;
			CUIRect AddRect = {};
			Header.VSplitRight(ActionSize, &Header, &AddRect);
			Header.VSplitRight(ActionGap, &Header, nullptr);
			CUIRect SecondaryRect = {};
			if(Options.m_HasSecondaryAction)
			{
				Header.VSplitRight(ActionSize, &Header, &SecondaryRect);
				Header.VSplitRight(ActionGap, &Header, nullptr);
			}
			Header.w = std::max(0.0f, Header.w);

			SLabelProperties TitleProps;
			TitleProps.m_MaxWidth = std::max(1.0f, Header.w);
			TitleProps.m_EllipsisAtEnd = true;
			pUi->DoLabel(&Header, pTitle != nullptr ? pTitle : "", Metrics.m_BodySize, TEXTALIGN_ML, TitleProps);

			Result.m_AddClicked = DoHeaderAction(Ctx, &State.m_AddButton, EQmIcon::PLUS, FontIcons::FONT_ICON_PLUS, AddRect,
				Enabled && Options.m_AllowAdd,
				Options.m_pAddTooltip);
			if(Options.m_HasSecondaryAction)
				Result.m_SecondaryActionClicked = DoHeaderAction(Ctx, &State.m_SecondaryActionButton,
					Options.m_SecondaryActionIcon, Options.m_pSecondaryActionFallbackIcon, SecondaryRect, Enabled,
					Options.m_pSecondaryActionTooltip);
		}

		State.EnsureCount(vItems.size());
		const float RowHeight = std::max(1.0f, Metrics.m_RowHeight);
		const float RemoveGap = ui_token::spacing::XS * Metrics.m_UiScale;

		State.m_List.SetActive(Enabled);
		State.m_List.SetScrollProfile(EQmScrollProfile::SETTINGS_INNER);
		State.m_List.SetCapsuleRows(Metrics.m_BodySize);
		State.m_List.SetContainerPadding(Layout.m_ContainerPadding);
		State.m_List.SetContainerPaddingX(Layout.m_ContainerPadding);
		State.m_List.SetDeferredItemFeedback(true);
		State.m_List.SetVisibleRowRange(Layout.m_VisibleRows, Layout.m_VisibleRows);
		State.m_List.DoAutoSpacing(ui_token::list::ROW_SPACING);
		State.m_List.DoStart(RowHeight, (int)vItems.size(), 1, std::max(1, Layout.m_VisibleRows),
			std::clamp(SelectedIndex, -1, (int)vItems.size() - 1), &Layout.m_List);

		for(int Index = 0; Index < (int)vItems.size(); ++Index)
		{
			const SItem &Entry = vItems[Index];
			const bool CanDelete = Options.m_AllowDelete && Entry.m_CanDelete;
			const float RemoveSize = CanDelete ? ui_token::list::TrailingActionSize(Metrics.m_BodySize) : 0.0f;
			const CListboxItem Item = State.m_List.DoNextItem(&State.m_vRowIds[Index], Index == SelectedIndex, -1.0f,
				vec2(0.0f, 0.0f), RemoveSize);
			if(!Item.m_Visible)
				continue;

			State.m_List.DrawItemFeedback(Index, Item,
				ui_token::list::ContainerRadius(Item.m_Rect.w, Item.m_Rect.h));

			CUIRect Content = Item.m_ContentRect;
			Content.w = std::max(0.0f, Content.w);
			Content.h = std::max(0.0f, Content.h);
			if(CanDelete)
			{
				Content.VSplitRight(RemoveSize, &Content, nullptr);
				Content.VSplitRight(RemoveGap, &Content, nullptr);
			}

			if(Options.m_RowRenderer)
				Options.m_RowRenderer(Ctx, Content, Entry, Index, Item.m_Selected);
			else
			{
				const float TitleHeight = std::min(Content.h, Metrics.m_BodySize * 1.35f);
				const float SubtitleHeight = std::min(std::max(0.0f, Content.h - TitleHeight), Metrics.m_SmallSize * 1.35f);
				const float TextHeight = TitleHeight + SubtitleHeight;
				const float TextTop = Content.y + std::max(0.0f, (Content.h - TextHeight) * 0.5f);
				CUIRect TitleRect{Content.x, TextTop, Content.w, TitleHeight};
				CUIRect SubtitleRect{Content.x, TextTop + TitleHeight, Content.w, SubtitleHeight};

				SLabelProperties TitlePropsRow;
				TitlePropsRow.m_MaxWidth = std::max(1.0f, TitleRect.w);
				TitlePropsRow.m_EllipsisAtEnd = true;
				pUi->DoLabel(&TitleRect, Entry.m_pTitle != nullptr ? Entry.m_pTitle : "", Metrics.m_BodySize, TEXTALIGN_ML, TitlePropsRow);
				if(Entry.m_pSubtitle != nullptr && Entry.m_pSubtitle[0] != '\0')
				{
					SLabelProperties SubtitleProps;
					SubtitleProps.m_MaxWidth = std::max(1.0f, SubtitleRect.w);
					SubtitleProps.m_EllipsisAtEnd = true;
					pUi->TextRender()->TextColor(ui_token::color::TEXT_TIP);
					pUi->DoLabel(&SubtitleRect, Entry.m_pSubtitle, Metrics.m_SmallSize, TEXTALIGN_ML, SubtitleProps);
					pUi->TextRender()->TextColor(pUi->TextRender()->DefaultTextColor());
				}
			}

			if(CanDelete)
			{
				const CUIRect RemoveRect = Item.TrailingAction(RemoveSize);
				const ColorRGBA *pSurfaceColor = Item.m_Selected ? &pUi->QmControlTheme().m_Selected : nullptr;
				char aDeleteMessage[256];
				if(Options.m_pDeleteConfirmMessage != nullptr)
					str_copy(aDeleteMessage, Options.m_pDeleteConfirmMessage, sizeof(aDeleteMessage));
				else
					str_format(aDeleteMessage, sizeof(aDeleteMessage), Localize("Delete \"%s\"?"),
						Entry.m_pTitle != nullptr && Entry.m_pTitle[0] != '\0' ? Entry.m_pTitle : Localize("Keyword"));
				if(ui_widget::DoListRowDelete(ui_widget::ControlContext(pUi), &State.m_vDeleteButtons[Index],
					   Item.m_Rect, RemoveRect, Metrics.m_BodySize, Item.m_Selected, Enabled, pSurfaceColor,
					   aDeleteMessage, Options.m_AlwaysShowDelete, &State.m_List.ClipRect()))
					Result.m_Delete = Index;
				if(Ctx.m_pTooltips != nullptr && Options.m_pDeleteTooltip != nullptr &&
					(Item.m_Selected || pUi->VisualMouseHovered(&Item.m_Rect)))
					Ctx.m_pTooltips->DoToolTipForRectDelayed(&State.m_vDeleteButtons[Index], &RemoveRect, Options.m_pDeleteTooltip);
			}
		}

		const int NewSelected = State.m_List.DoEnd();
		Result.m_ItemClicked = State.m_List.WasItemSelected();
		if(Enabled && NewSelected != SelectedIndex)
			Result.m_Selected = NewSelected;

		if(vItems.empty() && Options.m_pEmptyText != nullptr)
		{
			SLabelProperties EmptyProps;
			EmptyProps.m_MaxWidth = std::max(1.0f, Layout.m_List.w);
			EmptyProps.m_EllipsisAtEnd = true;
			pUi->DoLabel(&Layout.m_List, Options.m_pEmptyText, Metrics.m_BodySize, TEXTALIGN_MC, EmptyProps);
		}
		return Result;
	}
} // namespace qm_entry_list_editor
