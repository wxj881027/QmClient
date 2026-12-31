#include <base/log.h>
#include <base/math.h>
#include <base/perf_timer.h>
#include <base/str.h>
#include <base/system.h>
#include <base/types.h>

#include <engine/engine.h>
#include <engine/graphics.h>
#include <engine/http.h>
#include <engine/image.h>
#include <engine/keys.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>
#include <engine/shared/config_tags.h>
#include <engine/shared/jobs.h>
#include <engine/shared/json.h>
#include <engine/shared/localization.h>
#include <engine/storage.h>
#include <engine/textrender.h>
#include <engine/warning.h>

#include <generated/protocol.h>

#include <game/client/QmUi/QmAnimResolve.h>
#include <game/client/QmUi/QmCardOrderModel.h>
#include <game/client/QmUi/QmCardRegistry.h>
#include <game/client/QmUi/QmDropdown.h>
#include <game/client/QmUi/SecondaryPanel.h>
#include <game/client/QmUi/SettingsCard.h>
#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsFontSelection.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/SettingsRowReveal.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiNavigation.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiSurfaceText.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/QmUi/cards/QmCardCatalog.h>
#include <game/client/QmUi/cards/QmCardCatalogInternal.h>
#include <game/client/QmUi/cards/QmCardCatalogTClientInternal.h>
#include <game/client/QmUi/cards/QmProfilesLayout.h>
#include <game/client/animstate.h>
#include <game/client/components/binds.h>
#include <game/client/components/chat.h>
#include <game/client/components/countryflags.h>
#include <game/client/components/menu_background.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/font_download_storage.h>
#include <game/client/components/qmclient/perf_logging.h>
#include <game/client/components/qmclient/wheel_presets.h>
#include <game/client/components/section_loader.h>
#include <game/client/components/skins.h>
#include <game/client/components/tclient/bindwheel.h>
#include <game/client/components/tclient/skinprofiles.h>
#include <game/client/components/tclient/trails.h>
#include <game/client/gameclient.h>
#include <game/client/lineinput.h>
#include <game/client/qm_icon.h>
#include <game/client/render.h>
#include <game/client/skin.h>
#include <game/client/ui.h>
#include <game/client/ui_listbox.h>
#include <game/client/ui_scrollregion.h>
#include <game/localization.h>

#include <SDL3/SDL_audio.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

using namespace FontIcons;
using namespace qm_tclient_cards;

namespace qm_tclient_cards
{
	float TClientDeclaredRegion(const char *pId, float Width, const std::function<void(CUIRect &)> &Render, CUIRect *pRect);
}

namespace
{
	enum class EProfilePicker : int
	{
		NONE = -1,
		CLAN = 0,
		SKIN = 1,
	};

	bool ProfileHasClanAtom(const CProfile &Profile)
	{
		return Profile.Has(PROFILE_FIELD_CLAN) || Profile.Has(PROFILE_FIELD_CLAN_CLEAR);
	}

	bool ProfileFieldCaptured(const CProfile &Profile, const int Atom)
	{
		switch(Atom)
		{
		case(int)EProfileAtom::NAME: return Profile.Has(PROFILE_FIELD_NAME);
		case(int)EProfileAtom::CLAN: return ProfileHasClanAtom(Profile);
		case(int)EProfileAtom::SKIN: return Profile.HasSkinAtom();
		case(int)EProfileAtom::FLAG: return Profile.Has(PROFILE_FIELD_FLAG);
		case(int)EProfileAtom::EMOTE: return Profile.Has(PROFILE_FIELD_EMOTE);
		default: return false;
		}
	}

	// 标题旁的英文别名只用于页签；卡片标题与计数需要紧邻，裁掉末尾的
	// “(Profiles) / （Profiles）” 一类别名，避免字体回退把测宽和绘制拆开。
	void TrimLocalizedTitleAlias(char *pText)
	{
		if(pText == nullptr)
			return;
		const char *pAscii = str_find(pText, "(");
		const char *pFullWidth = str_find(pText, "（");
		const char *pCut = nullptr;
		if(pAscii != nullptr && pFullWidth != nullptr)
			pCut = std::min(pAscii, pFullWidth);
		else
			pCut = pAscii != nullptr ? pAscii : pFullWidth;
		if(pCut != nullptr)
			pText[pCut - pText] = '\0';
		str_utf8_trim_right(pText);
	}

	struct SLabelInkMetrics
	{
		float m_TextWidth = 0.0f;
		float m_TextHeight = 0.0f;
		float m_BiggestCharHeight = 0.0f;
		float m_VisualTop = 0.0f;
		float m_VisualBottom = 0.0f;
		int m_LineCount = 0;
	};

	SLabelInkMetrics MeasureLabelInk(ITextRender *pTextRender, const char *pText, float FontSize, const SLabelProperties &Props, int Flags)
	{
		SLabelInkMetrics Metrics;
		if(pTextRender == nullptr || pText == nullptr || pText[0] == '\0')
			return Metrics;
		STextSizeProperties SizeProps{};
		SizeProps.m_pHeight = &Metrics.m_TextHeight;
		SizeProps.m_pMaxCharacterHeightInLine = &Metrics.m_BiggestCharHeight;
		SizeProps.m_pVisualTop = &Metrics.m_VisualTop;
		SizeProps.m_pVisualBottom = &Metrics.m_VisualBottom;
		SizeProps.m_pLineCount = &Metrics.m_LineCount;
		Metrics.m_TextWidth = pTextRender->TextWidth(FontSize, pText, -1, Props.m_MaxWidth, Flags, SizeProps);
		return Metrics;
	}

	// 混排不同字号与字形（汉字、数字、间隔号）时，DoLabel 的垂直居中按字体度量计算，
	// 各字形的上下留白不同，视觉上会明显错位（例如间隔号偏高）；按墨迹包围盒求出偏移，
	// 叠加到标签矩形上，保留 DoLabel 的截断与提示逻辑。
	float InkCenterLabelOffsetY(ITextRender *pTextRender, const CUIRect &Rect, const char *pText, float FontSize, int Align, const SLabelProperties &Props, int Flags)
	{
		const SLabelInkMetrics Ink = MeasureLabelInk(pTextRender, pText, FontSize, Props, Flags);
		if(Ink.m_LineCount != 1 || Rect.h <= 0.0f)
			return 0.0f;
		const vec2 CursorPos = CUi::CalcAlignedCursorPos(&Rect, vec2(Ink.m_TextWidth, Ink.m_TextHeight), Align, &Ink.m_BiggestCharHeight);
		const float InkCenterY = CursorPos.y + (Ink.m_VisualTop + Ink.m_VisualBottom) * ui_token::tclient::HALF;
		return Rect.y + Rect.h * ui_token::tclient::HALF - InkCenterY;
	}

	void MixProfileFields(uint64_t &Hash, const CProfile &Profile)
	{
		const auto Mix = [&Hash](const char *pText) {
			Hash ^= str_quickhash(pText != nullptr ? pText : "");
			Hash *= 1099511628211ULL;
		};
		Hash ^= Profile.m_Fields;
		Hash *= 1099511628211ULL;
		Hash ^= (uint64_t)(Profile.m_UseCustomColors ? 1 : 0);
		Hash *= 1099511628211ULL;
		Mix(Profile.m_Label);
		Mix(Profile.m_Name);
		Mix(Profile.m_Clan);
		Mix(Profile.m_SkinName);
		Hash ^= (uint64_t)(uint32_t)Profile.m_BodyColor;
		Hash *= 1099511628211ULL;
		Hash ^= (uint64_t)(uint32_t)Profile.m_FeetColor;
		Hash *= 1099511628211ULL;
		Hash ^= (uint64_t)(uint32_t)Profile.m_CountryFlag;
		Hash *= 1099511628211ULL;
		Hash ^= (uint64_t)(uint32_t)Profile.m_Emote;
		Hash *= 1099511628211ULL;
	}

	uint64_t HashProfileFields(const std::vector<CProfile> &vProfiles)
	{
		uint64_t Hash = 1469598103934665603ULL;
		Hash ^= vProfiles.size();
		Hash *= 1099511628211ULL;
		for(const CProfile &Profile : vProfiles)
			MixProfileFields(Hash, Profile);
		return Hash;
	}

	struct SAtomPickerState
	{
		CUi *m_pUi = nullptr;
		CGameClient *m_pGameClient = nullptr;
		CMenus *m_pMenus = nullptr;
		ColorHSLA (CMenus::*m_pfnColorSwatch)(const CUIRect *, unsigned *, bool, bool) = nullptr;
		CUi::SColorPickerPopupContext *m_pColorPicker = nullptr;
		ITextRender *m_pTextRender = nullptr;
		SSettingsContentMetrics m_Metrics;
		IUiContext m_Ctx;
		EProfilePicker m_Mode = EProfilePicker::NONE;
		int m_Target = -1;
		int m_Tee = 0;
		bool m_RequestPopup = false;
		bool m_PopupOpen = false;
		SPopupMenuId m_PopupId;
		CListBox m_List;
		std::vector<int> m_vItemIds;
		std::optional<uint64_t> m_SkinRowsRevision;
		std::string m_SkinRowsFilter;
		std::string m_CurrentSkin;
		std::string m_SelectedSkin;
		bool m_HasCurrentSkin = false;
		int m_SelectedSkinRow = -1;
		CLineInputBuffered<32> m_Search;
		CLineInputBuffered<MAX_CLAN_LENGTH> m_CustomClan;
		bool m_CustomClanMode = false;
		CButtonContainer m_Close;
		CButtonContainer m_CustomClanButton;
		CButtonContainer m_CurrentClan;
		CButtonContainer m_CustomConfirm;
		CButtonContainer m_CustomCancel;
		CButtonContainer m_CustomColors;
		CSettingsRowReveal m_ColorReveal;
		float m_BasePopupHeight = 0.0f;
		unsigned m_aPickerColors[2]{};
		int m_EditingColor = -1;
		int m_OriginalProfileColor = -1;
		unsigned m_OriginalPickerColor = 0;
		std::vector<CButtonContainer> m_vRowClearButtons;
		ui_widget::SSecondaryPanelLabel m_Title;
		ui_widget::SSecondaryPanelLabel m_Caption;
	};

	SAtomPickerState &AtomPicker()
	{
		static SAtomPickerState s_State;
		return s_State;
	}

	void FillProfileTeeInfo(CGameClient *pGameClient, const CProfile &Profile, const float TeeSize, CTeeRenderInfo &TeeRenderInfo)
	{
		// 身份卡可能引用当前 Tee 没穿的皮肤；这里显式请求加载，否则首帧只能拿到
		// default 皮肤，看起来像“身份没保存皮肤”。
		const CSkins::CSkinContainer *pContainer = pGameClient->m_Skins.FindContainerOrNullptrUnprefixed(Profile.m_SkinName);
		const CSkin *pSkin = pContainer != nullptr && pContainer->Skin() ? pContainer->Skin().get() : pGameClient->m_Skins.FindUnprefixed("default");
		TeeRenderInfo.Apply(pSkin);
		const bool CustomColors = Profile.Has(PROFILE_FIELD_COLORS) && Profile.m_UseCustomColors &&
					  Profile.m_BodyColor >= 0 && Profile.m_FeetColor >= 0;
		TeeRenderInfo.ApplyColors(CustomColors, Profile.m_BodyColor, Profile.m_FeetColor);
		TeeRenderInfo.m_Size = TeeSize;
	}

	void RenderProfileTee(CGameClient *pGameClient, const CUIRect &Rect, const CProfile &Profile, const float TeeRatio)
	{
		if(pGameClient == nullptr || Rect.w <= 0.0f || Rect.h <= 0.0f)
			return;
		CTeeRenderInfo TeeRenderInfo;
		const float TeeSize = std::min(Rect.w, Rect.h) * TeeRatio;
		FillProfileTeeInfo(pGameClient, Profile, TeeSize, TeeRenderInfo);
		const vec2 Position = Rect.Center() + vec2(0.0f, TeeSize * ui_token::tclient::profiles::TEE_OFFSET_RATIO);
		const vec2 Direction = vec2(1.0f, 0.0f);
		const int Emote = Profile.Has(PROFILE_FIELD_EMOTE) ? std::clamp(Profile.m_Emote, 0, NUM_EMOTES - 1) : 0;
		pGameClient->RenderTools()->RenderTee(CAnimState::GetIdle(), &TeeRenderInfo, Emote, Direction, Position);
	}

	void RenderProfileFlag(CGameClient *pGameClient, const CUIRect &Slot, const int CountryFlag, const float LineHeight, std::optional<bool> Highlighted = std::nullopt, int64_t CustomStartTime = 0)
	{
		if(pGameClient == nullptr || CountryFlag == -2 || Slot.w <= 0.0f || Slot.h <= 0.0f)
			return;
		const float Width = std::min(Slot.w, LineHeight * ui_token::tclient::profiles::FLAG_WIDTH_RATIO);
		const float Height = Width / ui_token::tclient::profiles::FLAG_ASPECT_RATIO;
		const CUIRect Flag{Slot.Center().x - Width * ui_token::tclient::HALF, Slot.Center().y - Height * ui_token::tclient::HALF, Width, Height};
		const int CountryCode = g_Config.m_QmStreamerScoreboardDefaultFlags ? -1 : CountryFlag;
		pGameClient->m_CountryFlags.Render(CountryCode, ui_token::color::NEUTRAL_WHITE, Flag.x, Flag.y, Flag.w, Flag.h, CustomStartTime, Highlighted);
	}

	void RenderPickerRowText(CUi *pUi, const CUIRect &Rect, const char *pText, const float FontSize, const ColorRGBA &Color)
	{
		if(pUi == nullptr || pText == nullptr || pText[0] == '\0' || Rect.w <= 0.0f)
			return;
		CUIRect Label = Rect;
		SLabelProperties Props;
		Props.m_MaxWidth = Label.w;
		Props.m_EllipsisAtEnd = true;
		const ColorRGBA Previous = pUi->TextRender()->GetTextColor();
		pUi->TextRender()->TextColor(Color);
		pUi->DoLabel(&Label, pText, FontSize, TEXTALIGN_ML, Props);
		pUi->TextRender()->TextColor(Previous);
	}

	CUi::EPopupMenuFunctionResult PopupAtomPicker(void *pContext, CUIRect View, bool Active);
} // namespace

void qm_profiles_layout::RenderProfileCard(CUi *pUi, CGameClient *pGameClient, CUIRect Content, const CProfile &Profile,
	const SSettingsContentMetrics &Metrics, CUIRect *pDots, int64_t CustomStartTime)
{
	const float AvatarSide = std::min(Content.h, Content.w * ui_token::tclient::profiles::GALLERY_AVATAR_MAX_WIDTH_RATIO);
	CUIRect Avatar, Text;
	Content.VSplitLeft(AvatarSide, &Avatar, &Text);
	Avatar.h = AvatarSide;
	Avatar.y = Content.Center().y - AvatarSide * ui_token::tclient::HALF;
	Text.VSplitLeft(std::min(Text.w, Metrics.m_LineSpacing), nullptr, &Text);
	DrawRoundedSurface(pUi, Avatar, ui_token::tclient::profiles::AVATAR_FILL, ui_token::tclient::profiles::PANEL_BORDER, ui_token::radius::MENU);
	if(!pUi->DrawingSuppressed())
		RenderProfileTee(pGameClient, Avatar, Profile, ui_token::tclient::profiles::GALLERY_TEE_RATIO);

	const float LineHeight = std::min(Metrics.m_LineHeight, Text.h / ui_token::tclient::profiles::GALLERY_ROW_LINES);
	Text.y += (Text.h - LineHeight * ui_token::tclient::profiles::GALLERY_ROW_LINES) * ui_token::tclient::HALF;
	CUIRect Name, Detail, Flag;
	Text.HSplitTop(LineHeight, &Name, &Text);
	Text.HSplitTop(LineHeight, &Detail, &Flag);
	Flag.h = LineHeight;
	if(pDots)
	{
		*pDots = Flag;
		pDots->w = 0.0f;
	}
	if(Profile.Has(PROFILE_FIELD_FLAG))
		Flag.VSplitLeft(std::min(Flag.w, LineHeight * ui_token::tclient::profiles::FLAG_WIDTH_RATIO), &Flag, pDots);
	else if(pDots)
		*pDots = Flag;
	const char *pTitle = ProfileDisplayTitle(Profile, Localize("Identity"));
	RenderPickerRowText(pUi, Name, pTitle, Metrics.m_BodySize, ui_token::color::TEXT_PRIMARY);
	const char *pPlayerName = Profile.Has(PROFILE_FIELD_NAME) && str_comp(Profile.m_Name, pTitle) != 0 ? Profile.m_Name : "";
	const char *pClan = Profile.AppliedClan();
	const char *pSkin = Profile.AppliedSkin();
	char aDetail[256];
	if(pPlayerName[0] && pClan && pClan[0])
		str_format(aDetail, sizeof(aDetail), "%s  ·  %s%s%s", pPlayerName, pClan, pSkin ? "  ·  " : "", pSkin ? pSkin : "");
	else if(pPlayerName[0] && pSkin)
		str_format(aDetail, sizeof(aDetail), "%s  ·  %s", pPlayerName, pSkin);
	else if(pPlayerName[0])
		str_copy(aDetail, pPlayerName);
	else if(pClan && pClan[0] && pSkin)
		str_format(aDetail, sizeof(aDetail), "%s  ·  %s", pClan, pSkin);
	else if(pClan && pClan[0])
		str_copy(aDetail, pClan);
	else if(pSkin)
		str_copy(aDetail, pSkin);
	else
		str_copy(aDetail, Profile.Has(PROFILE_FIELD_NAME) && Profile.m_Name[0] ? "" : Localize("No fields selected"));
	RenderPickerRowText(pUi, Detail, aDetail, Metrics.m_SmallSize, ui_token::color::TEXT_SECONDARY);
	if(Profile.Has(PROFILE_FIELD_FLAG))
		RenderProfileFlag(pGameClient, Flag, Profile.m_CountryFlag, LineHeight, std::nullopt, CustomStartTime);
}

namespace
{
	CUi::EPopupMenuFunctionResult PopupAtomPicker(void *pContext, CUIRect View, const bool Active)
	{
		auto *pState = static_cast<SAtomPickerState *>(pContext);
		if(pState == nullptr || pState->m_pUi == nullptr || pState->m_pGameClient == nullptr ||
			pState->m_pTextRender == nullptr || pState->m_Mode == EProfilePicker::NONE)
			return CUi::POPUP_CLOSE_CURRENT;
		auto &vProfiles = pState->m_pGameClient->m_SkinProfiles.m_Profiles;
		if(pState->m_Target < 0 || pState->m_Target >= (int)vProfiles.size())
			return CUi::POPUP_CLOSE_CURRENT;
		CProfile &Profile = vProfiles[pState->m_Target];

		CUi *pUi = pState->m_pUi;
		const SSettingsContentMetrics Metrics = pState->m_Metrics;
		const SUiTheme Theme = ResolveConfiguredSecondaryPanelTheme();
		IUiContext Ctx = pState->m_Ctx;
		Ctx.m_FrameDt = pState->m_pGameClient->UiRuntimeV2()->FrameDt();
		Ctx.m_pTheme = &Theme;
		CUiScopedSurfaceText SurfaceText(pState->m_pTextRender, Theme.m_Surface);

		const ui_widget::SSecondaryPanelMetrics PanelMetrics =
			ui_widget::ResolveSecondaryPanelMetrics(pUi->Screen()->w, ESettingsSecondaryPanelKind::LIBRARY, Metrics.m_UiScale);
		ui_widget::CSecondaryPanel Panel(Ctx, View, Active, PanelMetrics, {});

		const char *pTitle = Localize("Choose value");
		if(pState->m_Mode == EProfilePicker::CLAN)
			pTitle = Localize("Choose clan");
		else if(pState->m_Mode == EProfilePicker::SKIN)
			pTitle = Localize("Choose skin");
		// 战队弹层标题右侧留给新增按钮。
		const char *pCaption = pState->m_Mode == EProfilePicker::SKIN ? ProfileDisplayTitle(Profile, Localize("Identity")) : nullptr;
		if(Panel.Header(pState->m_Title, pState->m_Close, pTitle, pCaption != nullptr ? &pState->m_Caption : nullptr, pCaption))
			return CUi::POPUP_CLOSE_CURRENT;
		View = Panel.ContentRect();

		const float BodySize = Metrics.m_BodySize;
		const float RowHeight = Metrics.m_ListRowHeight;
		const float Spacing = Metrics.m_LineSpacing;
		const int VisibleRows = 7;

		if(pState->m_Mode == EProfilePicker::CLAN)
		{
			// 新增按钮与关闭按钮共用面板标题栏的度量。
			const CUIRect HeaderRow{View.x - PanelMetrics.m_Margin,
				View.y - (PanelMetrics.m_TitleHeight + PanelMetrics.m_Spacing + PanelMetrics.m_DividerHeight + PanelMetrics.m_Spacing),
				View.w + PanelMetrics.m_Margin + PanelMetrics.m_Margin, PanelMetrics.m_TitleHeight};
			CUIRect ActionArea = ui_widget::ResolveSecondaryPanelHeaderLayout(HeaderRow, PanelMetrics.m_Spacing).m_Title;
			const float ActionSide = std::min(ActionArea.h, ActionArea.w);
			CUIRect CustomRect;
			ActionArea.VSplitRight(ActionSide, nullptr, &CustomRect);
			const bool HeaderInteractive = Active && !pUi->RenderOnly();
			if(ActionSide > 0.0f)
			{
				if(ui_widget::DoIconButton(Ctx, &pState->m_CustomClanButton, EQmIcon::PLUS, FontIcons::FONT_ICON_PLUS, 0, CustomRect,
					   BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, HeaderInteractive, std::nullopt, true) &&
					HeaderInteractive)
				{
					if(!pState->m_CustomClanMode)
						pState->m_CustomClan.Clear();
					pState->m_CustomClanMode = true;
					pUi->SetActiveItem(&pState->m_CustomClan);
				}
				if(Ctx.m_pTooltips != nullptr)
					Ctx.m_pTooltips->DoToolTipForRect(&pState->m_CustomClanButton, &CustomRect, Localize("Add clan name"));
			}
		}

		CUIRect ClanDraft;
		if(pState->m_Mode == EProfilePicker::SKIN)
		{
			CUIRect SearchRow;
			View.HSplitTop(Metrics.m_ButtonHeight, &SearchRow, &View);
			View.HSplitTop(Spacing, nullptr, &View);
			ui_widget::SInputFieldOptions SearchOptions;
			SearchOptions.m_Mode = ui_widget::EInputFieldMode::SEARCH;
			SearchOptions.m_Clearable = true;
			SearchOptions.m_FontSize = BodySize;
			SearchOptions.m_pPlaceholder = Localize("Search skins");
			ui_widget::InputField(Ctx, &pState->m_Search, SearchRow, SearchOptions);
		}

		if(pState->m_Mode == EProfilePicker::CLAN)
		{
			pState->m_vItemIds.clear();
			auto &Profiles = pState->m_pGameClient->m_SkinProfiles;
			const auto &vClans = Profiles.ProfileClans();
			const char *pCurrent = pState->m_Tee ? g_Config.m_ClDummyClan : g_Config.m_PlayerClan;
			std::vector<int> vClanIndices;
			for(int i = 0; i < (int)vClans.size(); ++i)
				if(str_comp(vClans[i].c_str(), pCurrent) != 0)
					vClanIndices.push_back(i);
			const int Count = 1 + (int)vClanIndices.size();
			if(pState->m_CustomClanMode)
			{
				const float Height = std::min(std::max(0.0f, View.h - RowHeight),
					ui_token::list::PaddedRowsHeight(std::min(VisibleRows, Count), RowHeight, ui_token::list::ROW_SPACING, ui_token::list::ContainerPadding(RowHeight)));
				View.HSplitTop(Height, &View, &ClanDraft);
				ClanDraft.h = std::min(ClanDraft.h, RowHeight);
				if(Active && pUi->MouseButtonClicked(0) && !pUi->MouseInside(&ClanDraft))
				{
					pState->m_CustomClan.Deactivate();
					pState->m_CustomClanMode = false;
				}
			}
			const float RemoveSize = ui_token::list::TrailingActionSize(BodySize);
			pState->m_vItemIds.resize(Count);
			pState->m_vRowClearButtons.resize(Count);
			for(int i = 0; i < Count; ++i)
				pState->m_vItemIds[i] = i;
			int Selected = -1;
			if(!Profile.Has(PROFILE_FIELD_CLAN_CLEAR) && Profile.Has(PROFILE_FIELD_CLAN))
			{
				if(str_comp(pCurrent, Profile.m_Clan) == 0)
					Selected = 0;
				for(size_t i = 0; i < vClanIndices.size(); ++i)
				{
					if(str_comp(vClans[vClanIndices[i]].c_str(), Profile.m_Clan) == 0)
					{
						Selected = 1 + (int)i;
						break;
					}
				}
			}
			pState->m_List.SetActive(Active);
			pState->m_List.SetWheelOwnerPriority(EUiWheelOwnerPriority::POPUP);
			pState->m_List.SetScrollProfile(EQmScrollProfile::POPUP_LIST);
			pState->m_List.SetCapsuleRows(BodySize);
			pState->m_List.SetContainerPadding(ui_token::list::ContainerPadding(RowHeight));
			pState->m_List.SetContainerPaddingX(ui_token::list::ContainerPadding(RowHeight));
			pState->m_List.SetDeferredItemFeedback(true);
			pState->m_List.DoAutoSpacing(ui_token::list::ROW_SPACING);
			pState->m_List.SetVisibleRowRange(1, VisibleRows);
			pState->m_List.DoStart(RowHeight, Count, 1, VisibleRows, Selected, &View, false);
			int RemoveClanIndex = -1;
			for(int i = 0; i < Count; ++i)
			{
				const CListboxItem Item = pState->m_List.DoNextItem(i == 0 ? static_cast<const void *>(&pState->m_CurrentClan) : &pState->m_vItemIds[i], i == Selected, ui_token::list::RowRadius(RowHeight),
					vec2(0.0f, 0.0f), i == 0 ? 0.0f : RemoveSize);
				if(!Item.m_Visible)
					continue;
				pState->m_List.DrawItemFeedback(i, Item, ui_token::list::RowRadius(RowHeight));
				CUIRect Row = Item.m_ContentRect;
				Row.VMargin(Metrics.m_LineSpacing, &Row);
				if(i == 0)
				{
					char aCurrent[128];
					str_format(aCurrent, sizeof(aCurrent), Localize("Current clan: %s"), pCurrent);
					RenderPickerRowText(pUi, Row, aCurrent, BodySize, ui_token::color::TEXT_PRIMARY);
					continue;
				}
				CUIRect Text = Row;
				Text.VSplitRight(RemoveSize + Spacing * ui_token::tclient::HALF, &Text, nullptr);
				RenderPickerRowText(pUi, Text, vClans[vClanIndices[i - 1]].c_str(), BodySize,
					i == Selected ? ui_token::color::TEXT_PRIMARY : ui_token::color::TEXT_SECONDARY);
				const CUIRect ClearRect = Item.TrailingAction(RemoveSize);
				if(ui_widget::DoListRowDelete(Ctx, &pState->m_vRowClearButtons[i], Item.m_Rect, ClearRect, BodySize, i == Selected, Active))
					RemoveClanIndex = vClanIndices[i - 1];
				if(Ctx.m_pTooltips != nullptr)
					Ctx.m_pTooltips->DoToolTipForRect(&pState->m_vRowClearButtons[i], &ClearRect, Localize("Remove clan name from list"));
			}
			const int NewSelected = pState->m_List.DoEnd();
			if(pState->m_CustomClanMode)
			{
				CUIRect InputRow, Confirm, Cancel, Actions;
				ClanDraft.VSplitRight(std::min(ClanDraft.w, RowHeight + Spacing + RowHeight), &InputRow, &Actions);
				Actions.VSplitMid(&Confirm, &Cancel, Spacing);
				InputRow.VSplitRight(std::min(InputRow.w, Spacing), &InputRow, nullptr);
				ui_widget::SInputFieldOptions Options;
				Options.m_Clearable = true;
				Options.m_ProcessInput = Active;
				Options.m_FontSize = BodySize;
				Options.m_pPlaceholder = Localize("Clan name");
				ui_widget::InputField(Ctx, &pState->m_CustomClan, InputRow, Options);
				const bool CanConfirm = Active && !pState->m_CustomClan.IsEmpty();
				const bool ConfirmClicked = ui_widget::DoIconButton(Ctx, &pState->m_CustomConfirm, EQmIcon::CHECK, FontIcons::FONT_ICON_CHECK,
					0, Confirm, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, CanConfirm);
				const bool Confirmed = CanConfirm && (ConfirmClicked || (pState->m_CustomClan.IsActive() && pUi->ConsumeHotkey(CUi::HOTKEY_ENTER)));
				const bool Cancelled = ui_widget::DoIconButton(Ctx, &pState->m_CustomCancel, EQmIcon::CLOSE, FontIcons::FONT_ICON_XMARK,
					0, Cancel, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, Active);
				if(Confirmed || Cancelled)
				{
					if(Confirmed)
						Profiles.AddProfileClan(pState->m_CustomClan.GetString());
					pState->m_CustomClan.Deactivate();
					pState->m_CustomClanMode = false;
				}
			}
			if(RemoveClanIndex >= 0)
			{
				Profiles.RemoveProfileClan(RemoveClanIndex);
				pState->m_List.Reset();
				return CUi::POPUP_KEEP_OPEN;
			}
			if(Active && (pState->m_List.WasItemSelected() || pState->m_List.WasItemActivated()) && NewSelected >= 0 && NewSelected < Count)
			{
				str_copy(Profile.m_Clan, NewSelected == 0 ? pCurrent : vClans[vClanIndices[NewSelected - 1]].c_str());
				Profile.Set(PROFILE_FIELD_CLAN, true);
				Profile.SetClanClear(Profile.m_Clan[0] == '\0');
				return CUi::POPUP_CLOSE_CURRENT;
			}
			return CUi::POPUP_KEEP_OPEN;
		}

		if(pState->m_Mode == EProfilePicker::SKIN)
		{
			int *apColors[] = {&Profile.m_BodyColor, &Profile.m_FeetColor};
			if(pState->m_EditingColor >= 0)
			{
				const int Part = pState->m_EditingColor;
				const unsigned Color = pState->m_aPickerColors[Part];
				*apColors[Part] = Color == pState->m_OriginalPickerColor ?
							  pState->m_OriginalProfileColor :
							  (int)ColorHSLA(Color).Pack(ColorHSLA::DARKEST_LGT);
				if(!pUi->IsPopupOpen(pState->m_pColorPicker))
					pState->m_EditingColor = -1;
			}
			const bool Dummy = pState->m_Tee != 0;
			const char *pCurrentSkin = Dummy ? g_Config.m_ClDummySkin : g_Config.m_ClPlayerSkin;
			const int CurrentBody = Dummy ? g_Config.m_ClDummyColorBody : g_Config.m_ClPlayerColorBody;
			const int CurrentFeet = Dummy ? g_Config.m_ClDummyColorFeet : g_Config.m_ClPlayerColorFeet;
			const bool CurrentCustom = (Dummy ? g_Config.m_ClDummyUseCustomColor : g_Config.m_ClPlayerUseCustomColor) != 0;
			auto &Skins = pState->m_pGameClient->m_Skins;
			const auto &SkinList = Skins.SkinList();
			const char *pSearch = pState->m_Search.GetString();
			// 只缓存发布计划里的行号。目录可以大于已加载的集合，跳过空容器会漏掉整页皮肤。
			auto &vRows = pState->m_vItemIds;
			const bool RowsChanged = pState->m_SkinRowsRevision != SkinList.Revision() ||
						 pState->m_SkinRowsFilter != pSearch || pState->m_CurrentSkin != pCurrentSkin;
			if(RowsChanged)
			{
				vRows.clear();
				int Current = -1;
				for(int Index = 0; Index < SkinList.ItemCount(); ++Index)
				{
					const auto *pEntry = SkinList.PlannedEntry(Index);
					if(!pEntry || (pSearch[0] && !str_utf8_find_nocase(pEntry->m_Name.c_str(), pSearch)))
						continue;
					if(Current < 0 && pEntry->m_Name == pCurrentSkin)
						Current = static_cast<int>(vRows.size());
					vRows.push_back(Index);
				}
				if(Current > 0)
					std::rotate(vRows.begin(), vRows.begin() + Current, vRows.begin() + Current + 1);
				pState->m_HasCurrentSkin = Current >= 0;
				pState->m_SkinRowsRevision = SkinList.Revision();
				pState->m_SkinRowsFilter = pSearch;
				pState->m_CurrentSkin = pCurrentSkin;
			}
			const bool HasCurrent = pState->m_HasCurrentSkin;
			if(RowsChanged || pState->m_SelectedSkin != Profile.m_SkinName)
			{
				pState->m_SelectedSkinRow = -1;
				for(size_t i = 0; i < vRows.size(); ++i)
				{
					if(SkinList.PlannedEntry(vRows[i])->m_Name == Profile.m_SkinName)
					{
						pState->m_SelectedSkinRow = static_cast<int>(i);
						break;
					}
				}
				pState->m_SelectedSkin = Profile.m_SkinName;
			}
			const int Selected = pState->m_SelectedSkinRow;

			bool CustomColors = Profile.Has(PROFILE_FIELD_COLORS) && Profile.m_UseCustomColors;
			const int MotionLevel = g_Config.m_QmUiMotionLevel;
			if(!pUi->RenderOnly())
				pState->m_ColorReveal.Update(CustomColors, Ctx.m_FrameDt, MotionLevel);
			const float Reveal = pState->m_ColorReveal.Fade(MotionLevel);
			const float ColorHeight = (Spacing + Metrics.m_ButtonHeight) * Reveal;
			const CUIRect *pPopupRect = pUi->GetPopupMenuRect(&pState->m_PopupId);
			const float ActualExtension = pPopupRect ? std::max(0.0f, pPopupRect->h - pState->m_BasePopupHeight) : ColorHeight;
			const float FooterHeight = Spacing + Metrics.m_ButtonHeight + ActualExtension;
			if(!pUi->RenderOnly())
				pUi->ResizePopupMenuDown(&pState->m_PopupId, pState->m_BasePopupHeight + ColorHeight);
			const float Padding = ui_token::list::ContainerPadding(RowHeight);
			const float ListHeight = std::min(std::max(0.0f, View.h - FooterHeight),
				ui_token::list::PaddedRowsHeight((int)vRows.size(), RowHeight, ui_token::list::ROW_SPACING, Padding));
			CUIRect Footer;
			View.HSplitTop(ListHeight, &View, &Footer);
			pState->m_List.SetActive(Active);
			pState->m_List.SetWheelOwnerPriority(EUiWheelOwnerPriority::POPUP);
			pState->m_List.SetScrollProfile(EQmScrollProfile::POPUP_LIST);
			pState->m_List.SetCapsuleRows(BodySize);
			pState->m_List.SetContainerPadding(ui_token::list::ContainerPadding(RowHeight));
			pState->m_List.SetContainerPaddingX(ui_token::list::ContainerPadding(RowHeight));
			pState->m_List.SetDeferredItemFeedback(true);
			pState->m_List.DoAutoSpacing(ui_token::list::ROW_SPACING);
			const int SkinVisibleRows = std::max(1, (int)((View.h + ui_token::list::ROW_SPACING) / (RowHeight + ui_token::list::ROW_SPACING)));
			pState->m_List.SetVisibleRowRange(1, SkinVisibleRows);
			pState->m_List.DoStart(RowHeight, (int)vRows.size(), 1, SkinVisibleRows, Selected, &View, false);
			const auto VisibleRange = SettingsSkinListVisibleRangeForScroll(pState->m_List.ScrollOffsetY(), pState->m_List.ViewHeight(),
				pState->m_List.RowHeight() + ui_token::list::ROW_SPACING, 1, static_cast<int>(vRows.size()), 2);
			pState->m_List.SkipItems(VisibleRange.m_FirstItem);
			for(int i = VisibleRange.m_FirstItem; i < VisibleRange.m_EndItem; ++i)
			{
				const CListboxItem Item = pState->m_List.DoNextItem(&vRows[i], i == Selected, ui_token::list::RowRadius(RowHeight));
				if(!Item.m_Visible)
					continue;
				Skins.RequestSkinListLoad(vRows[i], ESettingsResourcePriority::VISIBLE);
				const auto &SkinEntry = *SkinList.PlannedEntry(vRows[i]);
				pState->m_List.DrawItemFeedback((int)i, Item, ui_token::list::RowRadius(RowHeight));
				CUIRect Row = Item.m_ContentRect;
				Row.VMargin(Metrics.m_LineSpacing, &Row);
				CUIRect Preview, Name;
				Row.VSplitLeft(Row.h, &Preview, &Name);
				Name.VSplitLeft(Spacing, nullptr, &Name);
				CProfile RowProfile = Profile;
				str_copy(RowProfile.m_SkinName, SkinEntry.m_Name.c_str());
				const auto &ColorKey = SkinEntry.m_ColorKey;
				if(i == 0 && HasCurrent && Selected != 0)
				{
					RowProfile.m_UseCustomColors = CurrentCustom;
					RowProfile.m_BodyColor = CurrentBody;
					RowProfile.m_FeetColor = CurrentFeet;
					RowProfile.Set(PROFILE_FIELD_COLORS, true);
				}
				else if((int)i == Selected)
					RowProfile.Set(PROFILE_FIELD_COLORS, Profile.Has(PROFILE_FIELD_COLORS));
				else if(ColorKey.has_value())
				{
					RowProfile.m_UseCustomColors = ColorKey->m_UseCustomColor;
					RowProfile.m_BodyColor = ColorKey->m_ColorBody;
					RowProfile.m_FeetColor = ColorKey->m_ColorFeet;
					RowProfile.Set(PROFILE_FIELD_COLORS, true);
				}
				else
					RowProfile.Set(PROFILE_FIELD_COLORS, false);
				RenderProfileTee(pState->m_pGameClient, Preview, RowProfile, ui_token::tclient::profiles::PICKER_TEE_RATIO);
				RenderPickerRowText(pUi, Name, SkinEntry.m_Name.c_str(), BodySize,
					(int)i == Selected ? ui_token::color::TEXT_PRIMARY : ui_token::color::TEXT_SECONDARY);
			}
			pState->m_List.SkipItems(static_cast<int>(vRows.size()) - VisibleRange.m_EndItem);
			const int NewSelected = pState->m_List.DoEnd();

			CUIRect ColorsRow;
			Footer.HSplitTop(Spacing, nullptr, &Footer);
			Footer.HSplitTop(std::min(Footer.h, Metrics.m_ButtonHeight), &ColorsRow, &Footer);
			const CUIRect ToggleRect = ui_widget::ResolveBooleanControlLayout(ColorsRow, true, BodySize).m_ControlRect;
			CUIRect ColorsLabel = ColorsRow;
			ColorsLabel.w = std::max(0.0f, ColorsRow.w - ToggleRect.w - ui_token::control::LabelControlGap(BodySize));
			RenderPickerRowText(pUi, ColorsLabel, Localize("Use custom colors"), BodySize, ui_token::color::TEXT_SECONDARY);
			if(ui_widget::Toggle(Ctx, &pState->m_CustomColors, &CustomColors, ToggleRect, Active) && Active)
			{
				Profile.Set(PROFILE_FIELD_COLORS, true);
				Profile.m_UseCustomColors = CustomColors;
				if(CustomColors)
				{
					if(Profile.m_BodyColor < 0)
						Profile.m_BodyColor = CurrentBody;
					if(Profile.m_FeetColor < 0)
						Profile.m_FeetColor = CurrentFeet;
				}
			}
			if(Reveal > 0.0f && Footer.h > 0.0f)
			{
				Footer.HSplitTop(std::min(Footer.h, Spacing * Reveal), nullptr, &Footer);
				CUIRect ColorRow = Footer;
				ColorRow.h = Metrics.m_ButtonHeight;
				pUi->ClipEnable(&Footer);
				CUIRect aParts[2];
				ColorRow.VSplitMid(&aParts[0], &aParts[1], Spacing);
				const char *apLabels[] = {Localize("Body"), Localize("Feet")};
				for(int Part = 0; Part < 2; ++Part)
				{
					CUIRect Label, Swatch;
					aParts[Part].VSplitRight(std::min(aParts[Part].w, Metrics.m_ButtonHeight), &Label, &Swatch);
					RenderPickerRowText(pUi, Label, apLabels[Part], BodySize, ui_token::color::TEXT_SECONDARY.WithMultipliedAlpha(Reveal));
					const unsigned Color = ColorHSLA((unsigned)std::max(0, *apColors[Part])).UnclampLighting(ColorHSLA::DARKEST_LGT).Pack(false);
					auto &PickerColor = pState->m_aPickerColors[Part];
					if(pState->m_EditingColor != Part)
						PickerColor = Color;
					if(Active && CustomColors && Footer.h + pUi->PixelSize() * ui_token::tclient::HALF >= Metrics.m_ButtonHeight)
					{
						(pState->m_pMenus->*pState->m_pfnColorSwatch)(&Swatch, &PickerColor, false, false);
						if(pUi->IsPopupOpen(pState->m_pColorPicker) && pState->m_pColorPicker->m_pHslaColor == &PickerColor)
						{
							pState->m_EditingColor = Part;
							pState->m_OriginalProfileColor = *apColors[Part];
							pState->m_OriginalPickerColor = Color;
						}
					}
					else
					{
						const CUiRenderOnlyGuard Guard(pUi);
						(pState->m_pMenus->*pState->m_pfnColorSwatch)(&Swatch, &PickerColor, false, false);
					}
				}
				pUi->ClipDisable();
			}
			if(Active && (pState->m_List.WasItemSelected() || pState->m_List.WasItemActivated()) && NewSelected >= 0 && NewSelected < (int)vRows.size())
			{
				const auto &SkinEntry = *SkinList.PlannedEntry(vRows[NewSelected]);
				str_copy(Profile.m_SkinName, SkinEntry.m_Name.c_str());
				Profile.Set(PROFILE_FIELD_SKIN, true);
				const auto &ColorKey = SkinEntry.m_ColorKey;
				if(NewSelected == 0 && HasCurrent)
				{
					Profile.m_BodyColor = CurrentBody;
					Profile.m_FeetColor = CurrentFeet;
					Profile.m_UseCustomColors = CurrentCustom;
				}
				else if(ColorKey.has_value())
				{
					Profile.m_BodyColor = ColorKey->m_ColorBody;
					Profile.m_FeetColor = ColorKey->m_ColorFeet;
					Profile.m_UseCustomColors = ColorKey->m_UseCustomColor;
				}
				Profile.Set(PROFILE_FIELD_COLORS, true);
			}
			return CUi::POPUP_KEEP_OPEN;
		}

		return CUi::POPUP_KEEP_OPEN;
	}
} // namespace

qm_card_catalog::STClientCardResult CMenus::RunTClientProfilesCard(const qm_card_catalog::SQmCardBuildContext &Ctx, const char *pStableId, CUIRect &Content, qm_card_catalog::ETClientCardPass Pass)
{
	const CTClientCardMetricsScope CardMetrics(Ctx.m_Metrics);
	CPerfTimer RenderTimer;
	const bool ReadOnly = Ctx.m_ReadOnly || Pass != qm_card_catalog::ETClientCardPass::RENDER;
	// 卡片内容比页面视口更窄（外层卡片左右内边距），所有分区宽度必须按
	// 实际绘制宽度 Content.w 计算，否则右侧栏会溢出并被视口裁掉。
	const float UiScale = SettingsPageUiScale(Content.w);
	const SSettingsContentMetrics ProfileMetrics = ResolveSettingsContentMetrics(Content.w);
	std::unique_ptr<CUiRenderOnlyGuard> pRenderOnlyGuard;
	if(ReadOnly && !Ui()->RenderOnly())
		pRenderOnlyGuard = std::make_unique<CUiRenderOnlyGuard>(Ui());
	IUiContext ProfilesCtx = SettingsUiContext("settings_tclient_profiles", UiScale);
	if(ReadOnly)
	{
		ProfilesCtx.m_pAnim = nullptr;
		ProfilesCtx.m_pTree = nullptr;
	}
	// 「当前 Tee」指玩家正在操控的那一个；捕获与预览都以它为准。
	const bool ActiveDummy = g_Config.m_ClDummy != 0;
	int *pCurrentUseCustomColor = ActiveDummy ? &g_Config.m_ClDummyUseCustomColor : &g_Config.m_ClPlayerUseCustomColor;
	const unsigned *pCurrentColorBody = ActiveDummy ? &g_Config.m_ClDummyColorBody : &g_Config.m_ClPlayerColorBody;
	const unsigned *pCurrentColorFeet = ActiveDummy ? &g_Config.m_ClDummyColorFeet : &g_Config.m_ClPlayerColorFeet;

	const char *pCurrentSkinName = ActiveDummy ? g_Config.m_ClDummySkin : g_Config.m_ClPlayerSkin;
	const int CurrentFlag = ActiveDummy ? g_Config.m_ClDummyCountry : g_Config.m_PlayerCountry;
	const int Emote = ActiveDummy ? g_Config.m_ClDummyDefaultEyes : g_Config.m_ClPlayerDefaultEyes;
	const char *pCurrentName = ActiveDummy ? g_Config.m_ClDummyName : g_Config.m_PlayerName;
	const char *pCurrentClan = ActiveDummy ? g_Config.m_ClDummyClan : g_Config.m_PlayerClan;

	auto BuildTeeProfile = [](const bool Dummy) {
		const int BodyColor = (Dummy ? g_Config.m_ClDummyUseCustomColor : g_Config.m_ClPlayerUseCustomColor) == 1 ?
					      (int)(Dummy ? g_Config.m_ClDummyColorBody : g_Config.m_ClPlayerColorBody) :
					      -1;
		const int FeetColor = (Dummy ? g_Config.m_ClDummyUseCustomColor : g_Config.m_ClPlayerUseCustomColor) == 1 ?
					      (int)(Dummy ? g_Config.m_ClDummyColorFeet : g_Config.m_ClPlayerColorFeet) :
					      -1;
		return CProfile(
			BodyColor,
			FeetColor,
			Dummy ? g_Config.m_ClDummyCountry : g_Config.m_PlayerCountry,
			Dummy ? g_Config.m_ClDummyDefaultEyes : g_Config.m_ClPlayerDefaultEyes,
			Dummy ? g_Config.m_ClDummySkin : g_Config.m_ClPlayerSkin,
			Dummy ? g_Config.m_ClDummyName : g_Config.m_PlayerName,
			Dummy ? g_Config.m_ClDummyClan : g_Config.m_PlayerClan);
	};

	const CProfile MainProfile = BuildTeeProfile(false);
	const CProfile DummyProfile = BuildTeeProfile(true);

	static int s_SelectedProfile = -1;
	static CUi::SConfirmPopupContext s_DeleteConfirm;
	static int s_PendingDeleteIndex = -1;
	static int s_PendingDeleteCount = 0;
	static std::string s_Status;
	static bool s_StatusIsError = false;
	static CLineInput s_ProfileNameInput;
	static CLineInput s_ProfileLabelInput;
	static CLineInput s_ClanInput;
	static CLineInput s_SkinInput;
	static CButtonContainer s_CaptureButton;
	static CButtonContainer s_NewProfileButton;
	static CButtonContainer s_aAtomToggleButtons[ui_token::tclient::profiles::ATOM_COUNT];
	static CButtonContainer s_aAtomPickerButtons[ui_token::tclient::profiles::ATOM_COUNT];
	static CButtonContainer s_aEmoteButtons[NUM_EMOTES];
	static char s_EmoteSliderId = 0;
	static CButtonContainer s_aApplyButtons[2];
	static CButtonContainer s_aBindButtons[2];
	static CButtonContainer s_ProfilesFileButton;
	static SPopupMenuId s_ProfileFlagPopupId;
	static SPopupSettingsCountrySelectionContext s_ProfileFlagPopupContext;
	auto &vProfiles = GameClient()->m_SkinProfiles.m_Profiles;

	if(!ReadOnly && !Ui()->RenderOnly())
	{
		if(s_DeleteConfirm.m_Result == CUi::SConfirmPopupContext::CONFIRMED)
		{
			if(s_PendingDeleteIndex >= 0 && s_PendingDeleteCount == (int)vProfiles.size() && s_PendingDeleteIndex < (int)vProfiles.size())
			{
				vProfiles.erase(vProfiles.begin() + s_PendingDeleteIndex);
				if(vProfiles.empty())
					s_SelectedProfile = -1;
				else
					s_SelectedProfile = std::min(s_PendingDeleteIndex, (int)vProfiles.size() - 1);
			}
			s_PendingDeleteIndex = -1;
			s_PendingDeleteCount = 0;
			s_DeleteConfirm.Reset();
		}
		else if(s_DeleteConfirm.m_Result == CUi::SConfirmPopupContext::CANCELED || !Ui()->IsPopupOpen(&s_DeleteConfirm))
		{
			s_PendingDeleteIndex = -1;
			s_PendingDeleteCount = 0;
			s_DeleteConfirm.Reset();
		}
	}

	int PreviewSelectedProfile = s_SelectedProfile;
	int &SelectedProfile = ReadOnly || Ui()->RenderOnly() ? PreviewSelectedProfile : s_SelectedProfile;
	if(vProfiles.empty())
		SelectedProfile = -1;
	else if(SelectedProfile < 0 || SelectedProfile >= (int)vProfiles.size())
		SelectedProfile = 0;

	const qm_profiles_layout::SProfilesPageLayout Layout = qm_profiles_layout::ResolveProfilesPageLayout(Content.w, ProfileMetrics, (int)vProfiles.size());
	const float PanelPadding = ui_token::tclient::profiles::PROFILE_PANEL_PADDING * ProfileMetrics.m_LineSpacing;
	const float HeroAvatarSide = ProfileMetrics.m_ButtonHeight * ui_token::tclient::profiles::HERO_TEE_SCALE;
	const float HeroInfoHeight = ui_token::tclient::profiles::HERO_INFO_LINES * ProfileMetrics.m_LineHeight +
				     (ui_token::tclient::profiles::HERO_INFO_LINES - 1.0f) * ProfileMetrics.m_LineSpacing;
	const float HeroBlockHeight = std::max(HeroAvatarSide, HeroInfoHeight);
	const float HeroHeight = Layout.m_HeroInline ?
					 ui_token::tclient::DOUBLE * PanelPadding + HeroBlockHeight :
					 ui_token::tclient::DOUBLE * PanelPadding + ui_token::tclient::DOUBLE * HeroBlockHeight + ProfileMetrics.m_LineSpacing;
	const float WorkspaceHeight = std::max(Layout.m_GalleryBaseHeight, Layout.m_InspectorBaseHeight);
	const float GalleryPanelHeight = Layout.m_WorkspaceSplit ? WorkspaceHeight : Layout.m_GalleryBaseHeight;
	const float InspectorPanelHeight = Layout.m_WorkspaceSplit ? WorkspaceHeight : Layout.m_InspectorBaseHeight;
	const float PreviewHeight = std::max(ProfileMetrics.m_ButtonHeight * ui_token::tclient::profiles::INSPECTOR_TEE_SCALE,
		ui_token::tclient::profiles::INSPECTOR_PREVIEW_LINES * ProfileMetrics.m_LineHeight +
			(ui_token::tclient::profiles::INSPECTOR_PREVIEW_LINES - 1.0f) * ProfileMetrics.m_LineSpacing);
	const float AtomRowHeight = ProfileMetrics.m_ButtonHeight;
	const float EmoteSliderHeight = ResolveSettingsTeeEmoteSliderLayout({}, ProfileMetrics).m_Height;
	const float SectionGap = ProfileMetrics.m_LineSpacing;

	auto IsSelectedProfileValid = [&]() {
		return SelectedProfile >= 0 && SelectedProfile < (int)vProfiles.size();
	};

	auto pSelectedProfile = [&]() -> CProfile * {
		return IsSelectedProfileValid() ? &vProfiles[SelectedProfile] : nullptr;
	};

	auto pConstSelectedProfile = [&]() -> const CProfile * {
		return IsSelectedProfileValid() ? &vProfiles[SelectedProfile] : nullptr;
	};

	auto CaptureSkinFromCurrent = [&](CProfile &Profile) {
		str_copy(Profile.m_SkinName, pCurrentSkinName);
		Profile.m_BodyColor = (int)*pCurrentColorBody;
		Profile.m_FeetColor = (int)*pCurrentColorFeet;
		Profile.m_UseCustomColors = *pCurrentUseCustomColor != 0;
		Profile.Set(PROFILE_FIELD_SKIN, true);
		Profile.Set(PROFILE_FIELD_COLORS, true);
	};

	auto BuildProfileFromCurrent = [&]() {
		CProfile Profile;
		str_copy(Profile.m_Label, pCurrentName[0] != '\0' ? pCurrentName : Localize("New identity"));
		if(pCurrentName[0] != '\0')
		{
			Profile.Set(PROFILE_FIELD_NAME, true);
			str_copy(Profile.m_Name, pCurrentName);
		}
		if(pCurrentClan[0] != '\0')
		{
			Profile.Set(PROFILE_FIELD_CLAN, true);
			str_copy(Profile.m_Clan, pCurrentClan);
		}
		CaptureSkinFromCurrent(Profile);
		Profile.m_CountryFlag = CurrentFlag;
		Profile.Set(PROFILE_FIELD_FLAG, true);
		Profile.m_Emote = Emote;
		Profile.Set(PROFILE_FIELD_EMOTE, true);
		return Profile;
	};

	auto AddEmptyProfile = [&]() {
		CProfile Profile;
		str_copy(Profile.m_Label, Localize("New identity"));
		GameClient()->m_SkinProfiles.AddProfile(Profile);
		SelectedProfile = (int)vProfiles.size() - 1;
		s_Status.clear();
	};

	auto BuildPreviewProfile = [&]() {
		// 预览只显示身份启用的原子，关闭后保留的旧值仍留在原身份中。
		CProfile PreviewProfile;
		const CProfile *pProfile = pConstSelectedProfile();
		if(!pProfile)
			return PreviewProfile;
		PreviewProfile.m_Fields = pProfile->m_Fields;
		str_copy(PreviewProfile.m_Label, pProfile->m_Label);
		if(pProfile->Has(PROFILE_FIELD_NAME))
			str_copy(PreviewProfile.m_Name, pProfile->m_Name);
		if(const char *pClan = pProfile->AppliedClan())
			str_copy(PreviewProfile.m_Clan, pClan);
		if(const char *pSkin = pProfile->AppliedSkin())
			str_copy(PreviewProfile.m_SkinName, pSkin);
		if(pProfile->Has(PROFILE_FIELD_COLORS))
		{
			PreviewProfile.m_UseCustomColors = pProfile->m_UseCustomColors;
			PreviewProfile.m_BodyColor = pProfile->m_BodyColor;
			PreviewProfile.m_FeetColor = pProfile->m_FeetColor;
		}
		if(pProfile->Has(PROFILE_FIELD_FLAG))
			PreviewProfile.m_CountryFlag = pProfile->m_CountryFlag;
		if(pProfile->Has(PROFILE_FIELD_EMOTE))
			PreviewProfile.m_Emote = pProfile->m_Emote;
		return PreviewProfile;
	};

	auto ApplyProfileToTee = [&](const int Tee, const CProfile &Profile) {
		GameClient()->m_SkinProfiles.ApplyProfile(Tee, Profile);
		if(Profile.HasSkinAtom())
			GameClient()->m_Skins.RecordRecentSkin(Tee);
	};

	auto BindProfileToTee = [&](const int Tee) {
		const CProfile *pProfile = pConstSelectedProfile();
		if(!pProfile)
			return;
		qm_wheel_presets::SPreset Preset;
		qm_wheel_presets::ApplyProfileToIdentity(*pProfile, Tee, Preset);
		std::string Command;
		if(!qm_wheel_presets::BuildCommand(Preset, Command))
		{
			s_Status = Localize("This identity has no atoms to bind.");
			s_StatusIsError = true;
			return;
		}
		char aLabel[BINDWHEEL_MAX_NAME];
		str_copy(aLabel, ProfileDisplayTitle(*pProfile, Localize("Identity")));
		const char *pWheelId = "identity";
		if(!GameClient()->m_BindWheel.SetBindForWheel(pWheelId, -1, aLabel, Command.c_str()))
		{
			s_Status = Localize("The identity menu is full.");
			s_StatusIsError = true;
			return;
		}
		s_Status = Tee == 0 ? Localize("Added to the main tee identity menu.") : Localize("Added to the dummy tee identity menu.");
		s_StatusIsError = false;
	};

	auto RequestDeleteProfile = [&](int Index) {
		if(ReadOnly || Ui()->RenderOnly())
			return;
		s_PendingDeleteIndex = Index;
		s_PendingDeleteCount = (int)vProfiles.size();
		str_copy(s_DeleteConfirm.m_aTitle, Localize("Delete"));
		str_format(s_DeleteConfirm.m_aMessage, sizeof(s_DeleteConfirm.m_aMessage), "%s: %s", Localize("Delete"), ProfileDisplayTitle(vProfiles[Index], Localize("Identity")));
		str_copy(s_DeleteConfirm.m_aPositiveButtonLabel, Localize("Delete"));
		str_copy(s_DeleteConfirm.m_aNegativeButtonLabel, Localize("Cancel"));
		s_DeleteConfirm.m_Tone = CUi::SConfirmPopupContext::ETone::DANGER;
		Ui()->ShowPopupConfirm(Ui()->MouseX(), Ui()->MouseY(), &s_DeleteConfirm);
	};

	auto RenderLabel = [&](const CUIRect &Rect, const char *pText, const float LabelFontSize, const int Align, const ColorRGBA &Color, const bool CenterByInk = false) {
		if(pText == nullptr || pText[0] == '\0' || Rect.w <= 0.0f || Rect.h <= 0.0f)
			return;
		CUIRect LabelRect = Rect;
		SLabelProperties Props = TClientFixedLabelProperties(LabelFontSize, LabelRect.w);
		if(CenterByInk)
			LabelRect.y += InkCenterLabelOffsetY(TextRender(), LabelRect, pText, LabelFontSize, Align, Props, Ui()->GetLabelFlagsForProperties(Props, nullptr));
		const ColorRGBA PreviousColor = TextRender()->GetTextColor();
		TextRender()->TextColor(Color);
		Ui()->DoLabel(&LabelRect, pText, LabelFontSize, Align, Props);
		TextRender()->TextColor(PreviousColor);
	};

	auto RenderAvatar = [&](const CUIRect &Rect, const CProfile &Profile, const float TeeRatio, const bool Cute) {
		if(Rect.w <= 0.0f || Rect.h <= 0.0f)
			return;
		DrawRoundedSurface(Ui(), Rect, ui_token::tclient::profiles::AVATAR_FILL, ui_token::tclient::profiles::PANEL_BORDER, ui_token::radius::MENU);
		if(!Ui()->DrawingSuppressed())
		{
			if(Cute)
			{
				const float TeeSize = std::min(Rect.w, Rect.h) * TeeRatio;
				CTeeRenderInfo TeeRenderInfo;
				FillProfileTeeInfo(GameClient(), Profile, TeeSize, TeeRenderInfo);
				const int ProfileEmote = Profile.Has(PROFILE_FIELD_EMOTE) ? std::clamp(Profile.m_Emote, 0, NUM_EMOTES - 1) : 0;
				RenderTeeCute(CAnimState::GetIdle(), &TeeRenderInfo, ProfileEmote, vec2(1.0f, 0.0f),
					Rect.Center() + vec2(0.0f, TeeSize * ui_token::tclient::profiles::TEE_OFFSET_RATIO), false);
			}
			else
				RenderProfileTee(GameClient(), Rect, Profile, TeeRatio);
		}
	};

	auto RenderCountryFlag = [&](CUIRect Slot, const int CountryFlag) {
		if(CountryFlag == -2 || Slot.w <= 0.0f || Slot.h <= 0.0f)
			return;
		RenderProfileFlag(GameClient(), Slot, CountryFlag, ProfileMetrics.m_LineHeight);
	};

	auto RenderFieldDots = [&](CUIRect Rect, const CProfile &Profile) {
		if(Rect.w <= 0.0f || Rect.h <= 0.0f)
			return;
		const float Diameter = std::min(Rect.h, ProfileMetrics.m_SmallSize * ui_token::tclient::profiles::FIELD_DOT_DIAMETER_RATIO);
		const float Gap = Diameter * ui_token::tclient::profiles::FIELD_DOT_GAP_RATIO;
		const float TotalWidth = Diameter * (float)ui_token::tclient::profiles::FIELD_DOT_COUNT + Gap * (float)(ui_token::tclient::profiles::FIELD_DOT_COUNT - 1);
		if(TotalWidth > Rect.w)
			return;
		float X = Rect.x;
		const float Y = Rect.Center().y - Diameter * ui_token::tclient::HALF;
		for(int Atom = 0; Atom < ui_token::tclient::profiles::FIELD_DOT_COUNT; ++Atom)
		{
			const CUIRect Dot{X, Y, Diameter, Diameter};
			const ColorRGBA Color = ProfileFieldCaptured(Profile, Atom) ? ResolveConfiguredAccentColor() : ui_token::color::TEXT_DISABLED;
			DrawRoundedSurface(Ui(), Dot, Color, ui_token::color::COLOR_TRANSPARENT, ui_token::radius::PILL);
			X += Diameter + Gap;
		}
	};

	auto OpenAtomPicker = [&](const EProfilePicker Mode) {
		if(ReadOnly || Ui()->RenderOnly() || !pConstSelectedProfile())
			return;
		auto &Picker = AtomPicker();
		Picker.m_Mode = Mode;
		Picker.m_Target = SelectedProfile;
		Picker.m_Tee = ActiveDummy ? 1 : 0;
		Picker.m_EditingColor = -1;
		Picker.m_ColorReveal = {};
		if(const CProfile *pProfile = pConstSelectedProfile(); pProfile->Has(PROFILE_FIELD_COLORS) && pProfile->m_UseCustomColors)
			Picker.m_ColorReveal.Update(true, 0.0f, 0);
		Picker.m_RequestPopup = true;
		Picker.m_PopupOpen = true;
		Picker.m_CustomClanMode = false;
		Picker.m_Search.Clear();
		Picker.m_List.Reset();
		Picker.m_vItemIds.clear();
		Picker.m_SkinRowsRevision.reset();
		if(Mode == EProfilePicker::CLAN)
			GameClient()->m_SkinProfiles.ProfileClans();
	};

	auto RenderHero = [&](CUIRect &View) {
		CSettingsContentLayoutFlow Flow(View);
		CUIRect Body;
		if(!Flow.Control("profile-hero-body", HeroHeight, Body))
			return;
		DrawRoundedSurface(Ui(), Body, ui_token::tclient::profiles::PANEL_FILL, ui_token::tclient::profiles::PANEL_BORDER, ui_token::radius::MENU);
		Body.Margin(PanelPadding, &Body);

		const float LineHeight = ProfileMetrics.m_LineHeight;
		// 主卡同时呈现本体与分身：不再用分段开关切换视角，国旗在各自区块内垂直居中。
		auto RenderHeroBlock = [&](CUIRect Block, const CProfile &Profile, const char *pRoleLabel) {
			if(Block.w <= 0.0f || Block.h <= 0.0f)
				return;
			const float FlagWidth = std::min(Block.w * ui_token::tclient::HALF, LineHeight * ui_token::tclient::profiles::FLAG_WIDTH_RATIO);
			CUIRect BlockContent, FlagSlot;
			Block.VSplitRight(FlagWidth, &BlockContent, &FlagSlot);
			BlockContent.VSplitRight(ProfileMetrics.m_LineSpacing, &BlockContent, nullptr);
			const float AvatarSide = std::min(BlockContent.h, std::min(BlockContent.w * ui_token::tclient::profiles::HERO_AVATAR_MAX_WIDTH_RATIO, HeroAvatarSide));
			CUIRect Avatar, Info;
			BlockContent.VSplitLeft(AvatarSide, &Avatar, &Info);
			Info.VSplitLeft(ProfileMetrics.m_LineSpacing, nullptr, &Info);
			RenderAvatar(Avatar, Profile, ui_token::tclient::profiles::HERO_TEE_RATIO, true);
			RenderCountryFlag(FlagSlot, Profile.m_CountryFlag);

			CUIRect LabelLine, NameLine, DetailLine;
			Info.HSplitTop(LineHeight, &LabelLine, &Info);
			Info.HSplitTop(LineHeight, &NameLine, &Info);
			Info.HSplitTop(LineHeight, &DetailLine, nullptr);
			RenderLabel(LabelLine, pRoleLabel, ProfileMetrics.m_SmallSize, TEXTALIGN_ML, ui_token::color::TEXT_TIP);
			RenderLabel(NameLine, ProfileDisplayTitle(Profile, Localize("Identity")), ProfileMetrics.m_HeadlineSize, TEXTALIGN_ML, ui_token::color::TEXT_PRIMARY);
			char aDetail[256];
			if(Profile.m_Clan[0])
				str_format(aDetail, sizeof(aDetail), "%s  ·  %s", Profile.m_Clan, Profile.m_SkinName[0] ? Profile.m_SkinName : Localize("No preview"));
			else
				str_copy(aDetail, Profile.m_SkinName[0] ? Profile.m_SkinName : Localize("No preview"));
			RenderLabel(DetailLine, aDetail, ProfileMetrics.m_SmallSize, TEXTALIGN_ML, ui_token::color::TEXT_SECONDARY);
		};

		if(Layout.m_HeroInline)
		{
			CUIRect Left, Right;
			Body.VSplitMid(&Left, &Right, ProfileMetrics.m_LineSpacing);
			RenderHeroBlock(Left, MainProfile, Localize("Current main tee"));
			RenderHeroBlock(Right, DummyProfile, Localize("Current dummy tee"));
		}
		else
		{
			CUIRect Top, Bottom;
			Body.HSplitTop(HeroBlockHeight, &Top, &Body);
			Body.HSplitTop(ProfileMetrics.m_LineSpacing, nullptr, &Body);
			Body.HSplitTop(HeroBlockHeight, &Bottom, nullptr);
			RenderHeroBlock(Top, MainProfile, Localize("Current main tee"));
			RenderHeroBlock(Bottom, DummyProfile, Localize("Current dummy tee"));
		}
	};

	auto RenderGallery = [&](CUIRect &View) {
		CSettingsContentLayoutFlow Flow(View);
		CUIRect Panel;
		if(!Flow.Control("profile-gallery-body", GalleryPanelHeight, Panel))
			return;
		DrawRoundedSurface(Ui(), Panel, ui_token::tclient::profiles::PANEL_FILL, ui_token::tclient::profiles::PANEL_BORDER, ui_token::radius::MENU);
		// 面板内的图标按钮按真实卡片表面判定前景色；缺少这层上下文时
		// 透明按钮会退回默认背板，深色主题上会得到黑色图标。
		CUiScopedSurfaceText SurfaceText(TextRender(), ui_token::tclient::profiles::PANEL_FILL);
		CUIRect Inner;
		Panel.Margin(PanelPadding, &Inner);
		CUIRect Header;
		Inner.HSplitTop(ProfileMetrics.m_LineHeight, &Header, &Inner);
		Inner.HSplitTop(ProfileMetrics.m_LineSpacing, nullptr, &Inner);

		// 语言文件可能带有用于对齐的尾随空格；先裁掉再测宽，避免计数被推到很远的列。
		char aTitle[128];
		str_copy(aTitle, Localize("Personal identities"), sizeof(aTitle));
		TrimLocalizedTitleAlias(aTitle);
		const char *pTitle = aTitle;
		// 标题上下留白由行高与字形墨迹高度差决定；左右采用相同留白，
		// 标题左边距和右侧按钮右边距才与视觉上的上边距一致。
		const SLabelProperties TitleInkProps = TClientFixedLabelProperties(ProfileMetrics.m_HeadlineSize, Header.w);
		const SLabelInkMetrics TitleInk = MeasureLabelInk(TextRender(), pTitle, ProfileMetrics.m_HeadlineSize, TitleInkProps, Ui()->GetLabelFlagsForProperties(TitleInkProps, nullptr));
		const float TitleInkHeight = TitleInk.m_LineCount > 0 ? std::max(0.0f, TitleInk.m_VisualBottom - TitleInk.m_VisualTop) : ProfileMetrics.m_HeadlineSize;
		const float HeaderInset = std::max(0.0f, (Header.h - TitleInkHeight) * ui_token::tclient::HALF);
		Header.x += HeaderInset;
		Header.w = std::max(0.0f, Header.w - ui_token::tclient::DOUBLE * HeaderInset);

		char aCount[16];
		str_format(aCount, sizeof(aCount), "%d", (int)vProfiles.size());
		const float CountWidth = TextRender()->TextWidth(ProfileMetrics.m_BodySize, aCount);
		const char *pFileLabel = Localize("Profiles file");
		const float FileWidth = std::min(Header.w * ui_token::tclient::profiles::GALLERY_FILE_BUTTON_MAX_RATIO, TextRender()->TextWidth(ProfileMetrics.m_BodySize, pFileLabel) + ui_token::tclient::DOUBLE * ui_token::control::PadX(ProfileMetrics.m_BodySize));
		const float IconSide = ProfileMetrics.m_ButtonHeight;
		const float HeaderGap = ProfileMetrics.m_LineSpacing * ui_token::tclient::HALF;
		CUIRect TitleArea = Header;
		CUIRect FileButton, CaptureButton, NewButton;
		TitleArea.VSplitRight(FileWidth, &TitleArea, &FileButton);
		TitleArea.VSplitRight(HeaderGap, &TitleArea, nullptr);
		TitleArea.VSplitRight(IconSide, &TitleArea, &NewButton);
		TitleArea.VSplitRight(HeaderGap, &TitleArea, nullptr);
		TitleArea.VSplitRight(IconSide, &TitleArea, &CaptureButton);
		TitleArea.VSplitRight(HeaderGap, &TitleArea, nullptr);

		const float SeparatorWidth = TextRender()->TextWidth(ProfileMetrics.m_BodySize, "·");
		const float TitleMaxWidth = std::max(0.0f, TitleArea.w - (CountWidth + SeparatorWidth + ui_token::tclient::DOUBLE * HeaderGap));
		const float TitleWidth = std::min(TextRender()->TextWidth(ProfileMetrics.m_HeadlineSize, pTitle), TitleMaxWidth);
		CUIRect Title{TitleArea.x, TitleArea.y, TitleWidth, TitleArea.h};
		CUIRect Separator{Title.x + TitleWidth + HeaderGap, TitleArea.y, SeparatorWidth, TitleArea.h};
		CUIRect Count{Separator.x + SeparatorWidth + HeaderGap, TitleArea.y, CountWidth, TitleArea.h};
		RenderLabel(Title, pTitle, ProfileMetrics.m_HeadlineSize, TEXTALIGN_ML, ui_token::settings::SECTION_HEADING_COLOR, true);
		RenderLabel(Separator, "·", ProfileMetrics.m_BodySize, TEXTALIGN_MC, ui_token::color::TEXT_TIP, true);
		RenderLabel(Count, aCount, ProfileMetrics.m_BodySize, TEXTALIGN_ML, ui_token::color::TEXT_SECONDARY, true);

		const bool GalleryInteractive = !ReadOnly && Flow.Input() && !Ui()->RenderOnly();
		if(ui_widget::DoIconButton(ProfilesCtx, &s_CaptureButton, EQmIcon::CAMERA, FontIcons::FONT_ICON_CAMERA, 0, CaptureButton,
			   BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, !ReadOnly) != 0 &&
			GalleryInteractive)
		{
			GameClient()->m_SkinProfiles.AddProfile(BuildProfileFromCurrent());
			SelectedProfile = (int)vProfiles.size() - 1;
			s_Status.clear();
		}
		GameClient()->m_Tooltips.DoToolTip(&s_CaptureButton, &CaptureButton, Localize("Capture current as identity"));
		if(ui_widget::DoIconButton(ProfilesCtx, &s_NewProfileButton, EQmIcon::PLUS, FontIcons::FONT_ICON_PLUS, 0, NewButton,
			   BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, !ReadOnly) != 0 &&
			GalleryInteractive)
			AddEmptyProfile();
		GameClient()->m_Tooltips.DoToolTip(&s_NewProfileButton, &NewButton, Localize("New identity"));
		if(ui_widget::SecondaryButton(ProfilesCtx, &s_ProfilesFileButton, pFileLabel, FileButton, ReadOnly) && GalleryInteractive)
		{
			char aBuf[IO_MAX_PATH_LENGTH];
			Storage()->GetCompletePath(IStorage::TYPE_SAVE, s_aConfigDomains[ConfigDomain::TCLIENTPROFILES].m_aConfigPath, aBuf, sizeof(aBuf));
			Client()->ViewFile(aBuf);
		}

		if(vProfiles.empty())
		{
			RenderLabel(Inner, Localize("No saved profiles available yet. Capture the current tee first."), ProfileMetrics.m_BodySize, TEXTALIGN_MC, ui_token::color::TEXT_TIP);
			return;
		}

		static CListBox s_ProfilesListBox;
		static CListBox s_ProfilesReadOnlyListBox;
		CListBox &ProfilesListBox = ReadOnly ? s_ProfilesReadOnlyListBox : s_ProfilesListBox;
		ProfilesListBox.SetActive(!ReadOnly);
		ProfilesListBox.SetScrollProfile(EQmScrollProfile::SETTINGS_INNER);
		ProfilesListBox.SetWheelOwnerPriority(EUiWheelOwnerPriority::COMPOSITE_CONTROL);
		ProfilesListBox.SetCapsuleRows(ProfileMetrics.m_BodySize);
		ProfilesListBox.SetFillViewportHeight(true);
		ProfilesListBox.SetContainerPadding(ui_token::list::ContainerPadding(Layout.m_ProfileRowHeight));
		ProfilesListBox.SetContainerPaddingX(ui_token::list::RowInsetX(ProfileMetrics.m_BodySize));
		ProfilesListBox.DoAutoSpacing(0.0f);
		ProfilesListBox.SetDeferredItemFeedback(true);
		ProfilesListBox.SetItemColors(ui_token::color::LIST_ITEM_SELECTED,
			ui_token::color::LIST_ITEM_SELECTED,
			ui_token::color::LIST_ITEM_HOVER);
		const float RowPitch = Layout.m_ProfileRowHeight + ui_token::list::ROW_SPACING;
		const int VisibleRows = std::max(1, (int)std::lround((std::max(0.0f, Inner.h) + ui_token::list::ROW_SPACING) / RowPitch));
		ProfilesListBox.SetVisibleRowRange(1, VisibleRows);
		CPerfTimer ListTimer;
		ProfilesListBox.DoStart(RowPitch, (int)vProfiles.size(), Layout.m_GalleryColumns, 2, SelectedProfile, &Inner, false);

		static std::vector<qm_profiles_layout::SProfileItemIds> s_vProfileItemIds;
		if(s_vProfileItemIds.size() != vProfiles.size())
			s_vProfileItemIds.resize(vProfiles.size());
		// 档案卡片可能共用同一面国旗；滚动进视口时按卡片自己的可见周期重播入场。
		static std::vector<SCountryFlagCellEntryState> s_vFlagEntryStates;
		static std::vector<uint64_t> s_vFlagEntryKeys;
		s_vFlagEntryStates.resize(vProfiles.size());
		s_vFlagEntryKeys.resize(vProfiles.size());
		const int64_t FlagNow = time_get();
		const int64_t FlagFrequency = std::max<int64_t>(1, time_freq());

		const float CardGutter = ProfileMetrics.m_LineSpacing * ui_token::tclient::HALF;
		const float CardInset = ProfileMetrics.m_LineSpacing * ui_token::tclient::HALF;
		const float DeleteSize = ui_token::list::TrailingActionSize(ProfileMetrics.m_BodySize);
		const float TrailingSize = DeleteSize + CardInset + CardGutter;
		int RightDoubleClick = -1;
		for(size_t i = 0; i < vProfiles.size(); ++i)
		{
			auto &Ids = s_vProfileItemIds[i];
			CListboxItem Item = ProfilesListBox.DoNextItem(&Ids.m_Row, SelectedProfile >= 0 && (size_t)SelectedProfile == i,
				ui_token::list::RowRadius(Layout.m_ProfileRowHeight), vec2(0.0f, 0.0f), TrailingSize);
			if(!Item.m_Visible)
				continue;
			// 右键单击不改变列表选中项，双击时要记住实际命中的身份。
			if(GalleryInteractive && Ids.RightDoubleClicked(*Ui(), Item, TrailingSize))
				RightDoubleClick = (int)i;

			CUIRect Card = Item.m_Rect;
			Card.Margin(CardGutter, &Card);
			DrawRoundedSurface(Ui(), Card, ui_token::color::SURFACE_HIGHLIGHT, ui_token::color::BORDER_SUBTLE, ui_token::radius::MENU);
			ProfilesListBox.DrawItemFeedback((int)i, Card, ui_token::radius::MENU);

			CUIRect CardInner = Card;
			CardInner.Margin(CardInset, &CardInner);
			CUIRect DeleteRect = Item.TrailingAction(TrailingSize);
			DeleteRect.w = std::min(DeleteSize, DeleteRect.w);
			DeleteRect.h = DeleteRect.w;
			DeleteRect.y = CardInner.Center().y - DeleteRect.h * ui_token::tclient::HALF;
			if(ui_widget::DoListRowDelete(ProfilesCtx, &Ids.m_Delete, Card, DeleteRect, ProfileMetrics.m_BodySize, (int)i == SelectedProfile, !ReadOnly) &&
				GalleryInteractive)
				RequestDeleteProfile((int)i);
			CardInner.w = std::clamp(DeleteRect.x - CardInner.x, 0.0f, CardInner.w);
			CUIRect Dots;
			uint64_t FlagKey = 1469598103934665603ULL;
			MixProfileFields(FlagKey, vProfiles[i]);
			if(s_vFlagEntryKeys[i] != FlagKey)
			{
				s_vFlagEntryKeys[i] = FlagKey;
				s_vFlagEntryStates[i] = SCountryFlagCellEntryState{};
			}
			const int64_t FlagEntryStart = ResolveCountryFlagCellEntryStart(s_vFlagEntryStates[i], true, Ui()->MeasurementOnly(), FlagNow, FlagFrequency);
			qm_profiles_layout::RenderProfileCard(Ui(), GameClient(), CardInner, vProfiles[i], ProfileMetrics, &Dots, FlagEntryStart);
			RenderFieldDots(Dots, vProfiles[i]);
		}

		const auto Action = qm_profiles_layout::FinishProfileGallery(ProfilesListBox, RightDoubleClick, ActiveDummy, Ui()->DirectTouchInput());
		if(GalleryInteractive && Action.m_Selected != SelectedProfile)
		{
			SelectedProfile = Action.m_Selected;
			s_Status.clear();
		}
		if(GalleryInteractive && Action.m_ApplyTo >= 0)
		{
			if(const CProfile *pProfile = pConstSelectedProfile())
				ApplyProfileToTee(Action.m_ApplyTo, *pProfile);
		}
		char aExtra[96];
		str_format(aExtra, sizeof(aExtra), "profiles=%d", (int)vProfiles.size());
		LogTClientPerfStageEx("tclient_profiles", "gallery", ETClientSettingsPerfStage::STATIC_LAYER, ListTimer.ElapsedMs(), false, aExtra);
	};

	auto RenderInspector = [&](CUIRect &View) {
		CSettingsContentLayoutFlow Flow(View);
		CUIRect Panel;
		if(!Flow.Control("profile-inspector-body", InspectorPanelHeight, Panel))
			return;
		DrawRoundedSurface(Ui(), Panel, ui_token::tclient::profiles::PANEL_FILL, ui_token::tclient::profiles::PANEL_BORDER, ui_token::radius::MENU);
		CUIRect Inner;
		Panel.Margin(PanelPadding, &Inner);
		CUIRect Header;
		Inner.HSplitTop(ProfileMetrics.m_LineHeight, &Header, &Inner);
		Inner.HSplitTop(SectionGap, nullptr, &Inner);
		RenderLabel(Header, Localize("Identity composer"), ProfileMetrics.m_BodySize, TEXTALIGN_ML, ui_token::color::TEXT_TIP);

		const CProfile *pProfile = pConstSelectedProfile();
		if(!pProfile)
		{
			RenderLabel(Inner, Localize("Capture the current tee or choose a saved identity."), ProfileMetrics.m_BodySize, TEXTALIGN_MC, ui_token::color::TEXT_TIP);
			return;
		}
		CProfile &Profile = *pSelectedProfile();

		CUIRect LabelRow;
		Inner.HSplitTop(ProfileMetrics.m_ButtonHeight, &LabelRow, &Inner);
		Inner.HSplitTop(SectionGap, nullptr, &Inner);
		CUIRect LabelLabel, LabelInput;
		SplitSettingsControlRow(LabelRow, ProfileMetrics, &LabelLabel, &LabelInput);
		RenderLabel(LabelLabel, Localize("Identity name"), ProfileMetrics.m_BodySize, TEXTALIGN_ML, ui_token::color::TEXT_SECONDARY);
		s_ProfileLabelInput.SetBuffer(Profile.m_Label, sizeof(Profile.m_Label));
		ui_widget::SInputFieldOptions TextOptions;
		TextOptions.m_Clearable = true;
		TextOptions.m_ProcessInput = !ReadOnly && Flow.Input();
		TextOptions.m_FontSize = ProfileMetrics.m_BodySize;
		TextOptions.m_pPlaceholder = Localize("Name shown in this list");
		ui_widget::InputField(ProfilesCtx, &s_ProfileLabelInput, LabelInput, TextOptions);

		CUIRect Preview;
		Inner.HSplitTop(PreviewHeight, &Preview, &Inner);
		Inner.HSplitTop(SectionGap, nullptr, &Inner);
		const CProfile PreviewProfile = BuildPreviewProfile();
		const float AvatarSide = std::min(Preview.h, std::min(Preview.w, ProfileMetrics.m_ButtonHeight * ui_token::tclient::profiles::INSPECTOR_TEE_SCALE));
		CUIRect Avatar, Details;
		Preview.VSplitLeft(AvatarSide, &Avatar, &Details);
		Details.VSplitLeft(ProfileMetrics.m_LineSpacing, nullptr, &Details);
		RenderAvatar(Avatar, PreviewProfile, ui_token::tclient::profiles::INSPECTOR_TEE_RATIO, true);
		CUIRect NameRect, ClanRect, SkinRect, FlagSlot;
		Details.HSplitTop(ProfileMetrics.m_LineHeight, &NameRect, &Details);
		Details.HSplitTop(ProfileMetrics.m_LineHeight, &ClanRect, &Details);
		Details.HSplitTop(ProfileMetrics.m_LineHeight, &SkinRect, nullptr);
		NameRect.VSplitRight(ProfileMetrics.m_LineHeight * ui_token::tclient::profiles::FLAG_WIDTH_RATIO, &NameRect, &FlagSlot);
		RenderLabel(NameRect, ProfileDisplayTitle(PreviewProfile, Localize("Identity")), ProfileMetrics.m_HeadlineSize, TEXTALIGN_ML, ui_token::color::TEXT_PRIMARY);
		RenderCountryFlag(FlagSlot, PreviewProfile.m_CountryFlag);
		char aBuf[256];
		if(PreviewProfile.m_Clan[0])
			str_format(aBuf, sizeof(aBuf), Localize("Clan: %s"), PreviewProfile.m_Clan);
		else
			str_copy(aBuf, Localize("Clan: unchanged"));
		RenderLabel(ClanRect, aBuf, ProfileMetrics.m_SmallSize, TEXTALIGN_ML, ui_token::color::TEXT_SECONDARY);
		str_format(aBuf, sizeof(aBuf), Localize("Skin: %s"), PreviewProfile.m_SkinName[0] ? PreviewProfile.m_SkinName : Localize("No preview"));
		RenderLabel(SkinRect, aBuf, ProfileMetrics.m_SmallSize, TEXTALIGN_ML, ui_token::color::TEXT_SECONDARY);

		const char *apAtomLabels[] = {
			Localize("Name"),
			Localize("Clan"),
			Localize("Skin"),
			Localize("Flag"),
			Localize("Emote"),
		};
		for(int Atom = 0; Atom < ui_token::tclient::profiles::ATOM_COUNT; ++Atom)
		{
			CUIRect Row;
			const float RowHeight = Atom == (int)EProfileAtom::EMOTE ? EmoteSliderHeight : AtomRowHeight;
			Inner.HSplitTop(RowHeight, &Row, &Inner);
			if(Atom + 1 < ui_token::tclient::profiles::ATOM_COUNT)
				Inner.HSplitTop(SectionGap, nullptr, &Inner);
			CUIRect BoolRow{Row.x, Row.y + (Row.h - ProfileMetrics.m_ButtonHeight) * ui_token::tclient::HALF, Row.w, ProfileMetrics.m_ButtonHeight};
			const auto BoolLayout = ui_widget::ResolveBooleanControlLayout(BoolRow, true, ProfileMetrics.m_BodySize);
			CUIRect AtomLabel, Control, ToggleRect;
			const float AtomLabelWidth = std::min(BoolLayout.m_LabelRect.w, ProfileMetrics.m_BodySize * ui_token::tclient::profiles::ATOM_LABEL_WIDTH_EM);
			AtomLabel = {Row.x, Row.y, AtomLabelWidth, Row.h};
			const float ControlX = BoolLayout.m_LabelRect.x + AtomLabelWidth;
			Control = {ControlX, Row.y, std::max(0.0f, BoolLayout.m_ControlRect.x - SectionGap - ControlX), Row.h};
			ToggleRect = BoolLayout.m_ControlRect;
			const bool Enabled = ProfileFieldCaptured(Profile, Atom);
			RenderLabel(AtomLabel, apAtomLabels[Atom], ProfileMetrics.m_BodySize, TEXTALIGN_ML,
				Enabled ? ui_token::color::TEXT_PRIMARY : ui_token::color::TEXT_TIP);
			bool ToggleValue = Enabled;
			const bool Toggled = ui_widget::Toggle(ProfilesCtx, &s_aAtomToggleButtons[Atom], &ToggleValue, ToggleRect, !ReadOnly && Flow.Input());
			if(Toggled && !ReadOnly && Flow.Input() && ToggleValue != Enabled)
				SetProfileAtomEnabled(Profile, (EProfileAtom)Atom, ToggleValue);

			if(!Enabled)
			{
				RenderLabel(Control, Localize("Not applied"), ProfileMetrics.m_SmallSize, TEXTALIGN_ML, ui_token::color::TEXT_DISABLED);
				continue;
			}

			switch((EProfileAtom)Atom)
			{
			case EProfileAtom::NAME:
			{
				s_ProfileNameInput.SetBuffer(Profile.m_Name, sizeof(Profile.m_Name));
				TextOptions.m_pPlaceholder = Localize("Leave empty to keep the current name");
				ui_widget::InputField(ProfilesCtx, &s_ProfileNameInput, Control, TextOptions);
				break;
			}
			case EProfileAtom::CLAN:
			{
				s_ClanInput.SetBuffer(Profile.m_Clan, sizeof(Profile.m_Clan));
				ui_widget::SInputFieldOptions Options;
				Options.m_Clearable = true;
				Options.m_AllowClearWithTrailingAction = true;
				Options.m_pPlaceholder = Localize("Choose clan");
				Options.m_FontSize = ProfileMetrics.m_BodySize;
				Options.m_ProcessInput = !ReadOnly && Flow.Input();
				Options.m_pTrailingActionId = &s_aAtomPickerButtons[Atom];
				Options.m_pTrailingActionIcon = AtomPicker().m_PopupOpen && AtomPicker().m_Mode == EProfilePicker::CLAN ?
									FontIcons::FONT_ICON_CHEVRON_UP :
									FontIcons::FONT_ICON_CHEVRON_DOWN;
				Options.m_TrailingActionQmIcon = (int)(AtomPicker().m_PopupOpen && AtomPicker().m_Mode == EProfilePicker::CLAN ? EQmIcon::CHEVRON_UP : EQmIcon::CHEVRON_DOWN);
				const ui_widget::SInputFieldResult InputResult = ui_widget::InputField(ProfilesCtx, &s_ClanInput, Control, Options);
				if(InputResult.m_TrailingAction && !ReadOnly && Flow.Input())
					OpenAtomPicker(EProfilePicker::CLAN);
				if(InputResult.m_Changed && !ReadOnly && Flow.Input())
				{
					Profile.SetClanClear(false);
					Profile.Set(PROFILE_FIELD_CLAN, true);
				}
				break;
			}
			case EProfileAtom::SKIN:
			{
				s_SkinInput.SetBuffer(Profile.m_SkinName, sizeof(Profile.m_SkinName));
				ui_widget::SInputFieldOptions Options;
				Options.m_Clearable = true;
				Options.m_AllowClearWithTrailingAction = true;
				Options.m_pPlaceholder = "default";
				Options.m_FontSize = ProfileMetrics.m_BodySize;
				Options.m_ProcessInput = !ReadOnly && Flow.Input();
				Options.m_pTrailingActionId = &s_aAtomPickerButtons[Atom];
				Options.m_pTrailingActionIcon = AtomPicker().m_PopupOpen && AtomPicker().m_Mode == EProfilePicker::SKIN ?
									FontIcons::FONT_ICON_CHEVRON_UP :
									FontIcons::FONT_ICON_CHEVRON_DOWN;
				Options.m_TrailingActionQmIcon = (int)(AtomPicker().m_PopupOpen && AtomPicker().m_Mode == EProfilePicker::SKIN ? EQmIcon::CHEVRON_UP : EQmIcon::CHEVRON_DOWN);
				const ui_widget::SInputFieldResult InputResult = ui_widget::InputField(ProfilesCtx, &s_SkinInput, Control, Options);
				if(InputResult.m_TrailingAction && !ReadOnly && Flow.Input())
					OpenAtomPicker(EProfilePicker::SKIN);
				if(InputResult.m_Changed && !ReadOnly && Flow.Input())
					Profile.Set(PROFILE_FIELD_SKIN, true);
				break;
			}
			case EProfileAtom::FLAG:
			{
				CUIRect FlagRect;
				Control.VSplitLeft(std::min(Control.w, ProfileMetrics.m_LineHeight * ui_token::tclient::profiles::FLAG_WIDTH_RATIO), &FlagRect, nullptr);
				const std::optional<bool> Highlighted = ReadOnly ? std::nullopt : std::optional{Ui()->VisualMouseHovered(&FlagRect)};
				RenderProfileFlag(GameClient(), FlagRect, Profile.m_CountryFlag == -2 ? -1 : Profile.m_CountryFlag, ProfileMetrics.m_LineHeight, Highlighted);
				GameClient()->m_Tooltips.DoToolTip(&s_aAtomPickerButtons[Atom], &FlagRect, Localize("Choose country flag"));
				if(!ReadOnly && Flow.Input() && Ui()->DoButtonLogic(&s_aAtomPickerButtons[Atom], 0, &FlagRect, BUTTONFLAG_LEFT))
				{
					// 复用 Tee 设置页的国家旗帜选择弹层，不再维护第二套国旗列表。
					s_ProfileFlagPopupContext.m_pMenus = this;
					s_ProfileFlagPopupContext.m_pCountry = &Profile.m_CountryFlag;
					s_ProfileFlagPopupContext.m_Selection = Profile.m_CountryFlag;
					s_ProfileFlagPopupContext.m_New = true;
					const CUIRect PanelRect = ResolveSettingsSecondaryPanelRect(*Ui()->Screen());
					Ui()->DoPopupMenu(&s_ProfileFlagPopupId, FlagRect.x, FlagRect.y + FlagRect.h, PanelRect.w, PanelRect.h,
						&s_ProfileFlagPopupContext, PopupSettingsCountrySelection, ui_widget::SecondaryPanelProperties());
				}
				break;
			}
			case EProfileAtom::EMOTE:
			{
				CTeeRenderInfo EmoteInfo;
				FillProfileTeeInfo(GameClient(), PreviewProfile, EmoteSliderHeight, EmoteInfo);
				const uint64_t ThumbNodeKey = BuildUiAnimNodeKey(MakeUiScopeHash("settings_tclient_profiles_emote_slider_thumb"), 0);
				const auto EmoteResult = qm_tee_emote_slider::Do(ProfilesCtx, GameClient(), Control, ProfileMetrics, EmoteInfo,
					Profile.m_Emote, !ReadOnly && Flow.Input(), s_aEmoteButtons, &s_EmoteSliderId, ThumbNodeKey);
				if(EmoteResult.m_Changed && !ReadOnly && Flow.Input())
				{
					Profile.Set(PROFILE_FIELD_EMOTE, true);
					Profile.m_Emote = EmoteResult.m_Emote;
				}
				break;
			}
			}
		}

		Inner.HSplitTop(SectionGap, nullptr, &Inner);
		CUIRect ApplyRow, BindRow;
		Inner.HSplitTop(ProfileMetrics.m_LineHeight, &ApplyRow, &Inner);
		Inner.HSplitTop(SectionGap, nullptr, &Inner);
		Inner.HSplitTop(ProfileMetrics.m_LineHeight, &BindRow, &Inner);
		Inner.HSplitTop(SectionGap, nullptr, &Inner);
		CUIRect StatusRow;
		Inner.HSplitTop(ProfileMetrics.m_LineHeight, &StatusRow, nullptr);

		CUIRect ApplyMain, ApplyDummy;
		ApplyRow.VSplitMid(&ApplyMain, &ApplyDummy, SectionGap);
		if(ui_widget::PrimaryButton(ProfilesCtx, &s_aApplyButtons[0], Localize("Apply to main tee"), ApplyMain, ReadOnly) && !ReadOnly && Flow.Input())
			ApplyProfileToTee(0, Profile);
		if(ui_widget::SecondaryButton(ProfilesCtx, &s_aApplyButtons[1], Localize("Apply to dummy tee"), ApplyDummy, ReadOnly) && !ReadOnly && Flow.Input())
			ApplyProfileToTee(1, Profile);

		CUIRect BindMain, BindDummy;
		BindRow.VSplitMid(&BindMain, &BindDummy, SectionGap);
		if(ui_widget::SecondaryButton(ProfilesCtx, &s_aBindButtons[0], Localize("Bind to main tee"), BindMain, ReadOnly) && !ReadOnly && Flow.Input())
			BindProfileToTee(0);
		if(ui_widget::SecondaryButton(ProfilesCtx, &s_aBindButtons[1], Localize("Bind to dummy tee"), BindDummy, ReadOnly) && !ReadOnly && Flow.Input())
			BindProfileToTee(1);

		if(!s_Status.empty())
			RenderLabel(StatusRow, s_Status.c_str(), ProfileMetrics.m_SmallSize, TEXTALIGN_ML,
				s_StatusIsError ? ui_token::color::DANGER : ui_token::color::TEXT_SECONDARY);
	};

	const bool HasSelectedProfile = pConstSelectedProfile() != nullptr;
	const uint64_t ProfileFlags =
		((uint64_t)(ActiveDummy ? 1 : 0) << 7);
	uint64_t CurrentTeeHash = 1469598103934665603ULL;
	MixProfileFields(CurrentTeeHash, MainProfile);
	MixProfileFields(CurrentTeeHash, DummyProfile);
	// 皮肤是异步加载的：列表推进后必须让卡片重绘，否则首帧请求到皮肤后仍停在
	// default 外观，看起来像身份没保存皮肤。
	const uint64_t SkinRevision = GameClient()->m_Skins.SkinList().Revision();
	const uint64_t CardRevision = HashProfileFields(vProfiles) ^ CurrentTeeHash ^ SkinRevision ^ ProfileFlags ^ ((uint64_t)(SelectedProfile + 1) << 32) ^ ((uint64_t)HasSelectedProfile << 40) ^ ((uint64_t)(uint32_t)str_quickhash(s_Status.c_str()) << 24);
	if(Pass == qm_card_catalog::ETClientCardPass::REVISION)
		return {0.0f, CardRevision};
	const float HeroSectionHeight = TClientDeclaredRegion("profile-hero", Content.w, RenderHero, nullptr);
	const float GallerySectionHeight = TClientDeclaredRegion("profile-gallery", Layout.m_GalleryWidth, RenderGallery, nullptr);
	const float InspectorSectionHeight = TClientDeclaredRegion("profile-inspector", Layout.m_InspectorWidth, RenderInspector, nullptr);
	if(str_comp(pStableId, "deck:tclient-profiles") != 0)
		return {0.0f, CardRevision};

	const float SavedY = Content.y;
	CSettingsContentLayoutFlow Flow(Content);
	CUIRect HeroRect;
	if(Flow.Control("profile-hero-section", HeroSectionHeight, HeroRect))
		TClientDeclaredRegion("profile-hero", HeroRect.w, RenderHero, &HeroRect);
	Flow.Space(Layout.m_Gap);
	if(Layout.m_WorkspaceSplit)
	{
		CUIRect WorkspaceRect;
		if(Flow.Control("profile-workspace-section", std::max(GallerySectionHeight, InspectorSectionHeight), WorkspaceRect))
		{
			CUIRect GalleryRect = WorkspaceRect;
			GalleryRect.w = Layout.m_GalleryWidth;
			CUIRect InspectorRect = WorkspaceRect;
			InspectorRect.x = GalleryRect.x + GalleryRect.w + Layout.m_Gap;
			InspectorRect.w = std::max(0.0f, WorkspaceRect.x + WorkspaceRect.w - InspectorRect.x);
			TClientDeclaredRegion("profile-gallery", GalleryRect.w, RenderGallery, &GalleryRect);
			TClientDeclaredRegion("profile-inspector", InspectorRect.w, RenderInspector, &InspectorRect);
		}
	}
	else
	{
		CUIRect GalleryRect;
		if(Flow.Control("profile-gallery-section", GallerySectionHeight, GalleryRect))
			TClientDeclaredRegion("profile-gallery", GalleryRect.w, RenderGallery, &GalleryRect);
		Flow.Space(Layout.m_Gap);
		CUIRect InspectorRect;
		if(Flow.Control("profile-inspector-section", InspectorSectionHeight, InspectorRect))
			TClientDeclaredRegion("profile-inspector", InspectorRect.w, RenderInspector, &InspectorRect);
	}

	if(!ReadOnly && !Ui()->RenderOnly())
	{
		auto &Picker = AtomPicker();
		if(Picker.m_PopupOpen && !Picker.m_RequestPopup && !Ui()->IsPopupOpen(&Picker.m_PopupId))
		{
			Picker.m_PopupOpen = false;
			Picker.m_Mode = EProfilePicker::NONE;
			Picker.m_CustomClanMode = false;
		}
		if(Picker.m_PopupOpen && Picker.m_Mode != EProfilePicker::NONE && Picker.m_Target != SelectedProfile)
		{
			Ui()->ClosePopupMenu(&Picker.m_PopupId, true);
			Picker.m_PopupOpen = false;
			Picker.m_Mode = EProfilePicker::NONE;
		}
		if(Picker.m_RequestPopup && Picker.m_PopupOpen && Picker.m_Mode != EProfilePicker::NONE)
		{
			Picker.m_pUi = Ui();
			Picker.m_pGameClient = GameClient();
			Picker.m_pMenus = this;
			Picker.m_pfnColorSwatch = &CMenus::DoButton_ColorPicker;
			Picker.m_pColorPicker = &m_ColorPickerPopupContext;
			Picker.m_pTextRender = TextRender();
			Picker.m_Metrics = ProfileMetrics;
			Picker.m_Ctx = SettingsUiContext("tclient-profile-atom-picker", UiScale);
			const CUIRect Screen = *Ui()->Screen();
			const float PopupMargin = ui_token::spacing::LG * UiScale;
			const float Width = std::min(std::clamp(Screen.w * ui_token::tclient::profiles::PICKER_POPUP_WIDTH_RATIO,
							     ui_token::tclient::profiles::PICKER_POPUP_MIN_WIDTH * UiScale,
							     ui_token::tclient::profiles::PICKER_POPUP_MAX_WIDTH * UiScale),
				Screen.w - ui_token::tclient::profiles::PICKER_POPUP_MARGIN_FACTOR * PopupMargin);
			const float Height = std::min(std::clamp(Screen.h * ui_token::tclient::profiles::PICKER_POPUP_HEIGHT_RATIO,
							      ui_token::tclient::profiles::PICKER_POPUP_MIN_HEIGHT * UiScale,
							      ui_token::tclient::profiles::PICKER_POPUP_MAX_HEIGHT * UiScale),
				Screen.h - ui_token::tclient::profiles::PICKER_POPUP_MARGIN_FACTOR * PopupMargin);
			Picker.m_BasePopupHeight = Height;
			SPopupMenuProperties Props = ui_widget::SecondaryPanelProperties();
			Props.m_RequireSourceRefresh = true;
			Props.m_OnClosed = [&Picker] {
				Picker.m_CustomClan.Deactivate();
				Picker.m_CustomClanMode = false;
			};
			Ui()->DoPopupMenu(&Picker.m_PopupId,
				Screen.x + (Screen.w - Width) * ui_token::tclient::profiles::PICKER_POPUP_HALF,
				Screen.y + (Screen.h - Height) * ui_token::tclient::profiles::PICKER_POPUP_HALF,
				Width, Height, &Picker, PopupAtomPicker, Props);
			Picker.m_RequestPopup = false;
		}
		if(Picker.m_PopupOpen)
			Ui()->RefreshPopupMenuSource(&Picker.m_PopupId, true, Ui()->PopupSourceFrame());
	}

	LogTClientPerfStageEx("tclient_profiles", "page", ETClientSettingsPerfStage::STATIC_LAYER, RenderTimer.ElapsedMs(), false, nullptr);
	return {Content.y - SavedY, CardRevision};
}
