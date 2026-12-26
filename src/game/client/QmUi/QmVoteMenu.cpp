#include "QmVoteMenu.h"

#include "QmTree.h"
#include "UiButtons.h"
#include "UiForms.h"
#include "UiSurface.h"

#include <base/math.h>
#include <base/secure.h>

#include <engine/client.h>
#include <engine/keys.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>
#include <engine/shared/localization.h>
#include <engine/textrender.h>

#include <game/client/QmUi/QmIconSwap.h>
#include <game/client/animstate.h>
#include <game/client/components/menus.h>
#include <game/client/components/voting.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/client/ui_listbox.h>
#include <game/localization.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace
{
	const char *const s_apCategories[] = {Localizable("Novice"), Localizable("Moderate"), Localizable("Brutal"), Localizable("Insane"), Localizable("Dummy"), "DDmaX", "DDmaX Easy", "DDmaX Next", "DDmaX Pro", "DDmaX Nut", Localizable("Oldschool"), Localizable("Solo"), Localizable("Race"), Localizable("Fun"), Localizable("Event")};

	CUi::SDropDownState s_AxiomCategory;

	void ClearVoteMapItems(CUi *pUi, const std::vector<QmVoteMaps::SMap> &vMaps)
	{
		// 仅清理即将失效的行 ID，后台刷新不能打断搜索框输入。
		for(const auto &Map : vMaps)
		{
			if(pUi->HotItem() == &Map || pUi->HotItem() == &Map.m_Points)
				pUi->SetHotItem(nullptr);
			if(pUi->ActiveItem() == &Map || pUi->ActiveItem() == &Map.m_Points)
				pUi->SetActiveItem(nullptr);
		}
	}

	const char *CategoryLabel(const char *pKey)
	{
		// 目录数据可能写 DDmaX.Next，界面文案统一按空格写法匹配。
		pKey = QmVoteMaps::CategoryKey(pKey);
		// DDmaX 系列走自己的键，中文按官方习惯显示「古典 / 古典 Easy」等，不再借用 Classic* 键。
		return Localize(pKey);
	}

	QmVoteMaps::ECompletion CompletionFor(const CCommunity *pCommunity, const char *pName)
	{
		if(!g_Config.m_BrIndicateFinished || pCommunity == nullptr || !pCommunity->HasRanks())
			return QmVoteMaps::ECompletion::UNKNOWN;
		const auto Rank = pCommunity->HasRank(pName);
		if(Rank == CServerInfo::RANK_RANKED)
			return QmVoteMaps::ECompletion::FINISHED;
		if(Rank == CServerInfo::RANK_UNRANKED)
			return QmVoteMaps::ECompletion::UNFINISHED;
		return QmVoteMaps::ECompletion::UNKNOWN;
	}

	// 投票页的封面图（含压暗与参差拖尾）已经烘进纹理：这里只负责贴在目标矩形上。
	// 列表行、详情条与预览面板共用这一份提交，避免三处各写一遍纹理切换。
	void DrawVoteMapCoverPatch(CQmMapCovers &Covers, CUi *pUi, const CUIRect &Rect, const std::string &Thumbnail, const CQmMapCovers::ERole Role)
	{
		if(pUi == nullptr || Thumbnail.empty() || Rect.w <= 0.0f || Rect.h <= 0.0f)
			return;
		CQmMapCovers::SImage Image;
		if(!Covers.Get(Thumbnail.c_str(), Role, &Image))
			return;
		const float Alpha = pUi->ControlAlphaScale();
		if(Alpha <= 0.001f)
			return;
		IGraphics *pGraphics = pUi->Graphics();
		if(pGraphics == nullptr)
			return;
		// 限制边缘采样，避免右侧透明拖尾混入纹理左端的不透明像素。
		pGraphics->WrapClamp();
		pGraphics->TextureSet(Image.m_Texture);
		pGraphics->QuadsBegin();
		pGraphics->SetColor(1.0f, 1.0f, 1.0f, Alpha);
		pGraphics->QuadsSetSubset(0.0f, 0.0f, 1.0f, 1.0f);
		const IGraphics::CQuadItem Quad(Rect.x, Rect.y, Rect.w, Rect.h);
		pGraphics->QuadsDrawTL(&Quad, 1);
		pGraphics->QuadsEnd();
		pGraphics->WrapNormal();
		pGraphics->TextureClear();
		pGraphics->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
	}

}

void CMenus::RenderServerControl(CUIRect MainView)
{
	auto &State = m_QmVoteMenu;
	const NETADDR *pServerAddress = Client()->ServerAddress();
	const auto *pServerEntry = pServerAddress != nullptr ? ServerBrowser()->Find(*pServerAddress) : nullptr;
	// 社区名单晚于连接信息到达时，浏览器条目会先更新归属。
	const char *pCommunityId = pServerEntry != nullptr ? pServerEntry->m_Info.m_aCommunityId : Client()->ServerInfo().m_aCommunityId;
	auto &Voting = GameClient()->m_Voting;
	bool ModeChanged = State.m_Mode.UpdateCommunity(pCommunityId, GameClient()->m_QmAxiomAutoLogin.IsAxiomCommunity());
	const bool Axiom = State.m_Mode.IsAxiom();
	if(ModeChanged)
	{
		State.m_SelectedName.clear();
		State.m_OptionsRevision = std::numeric_limits<uint64_t>::max();
		State.m_AxiomRevision = std::numeric_limits<uint64_t>::max();
		State.m_Dirty = true;
		ClearVoteMapItems(Ui(), State.m_vMaps);
		ClearVoteMapItems(Ui(), State.m_AxiomMenu.m_vMaps);
		State.m_AxiomMenu = {};
		State.m_vpAxiomCategoryLabels.clear();
	}
	if(Axiom && State.m_AxiomRevision != Voting.OptionsRevision() && !Voting.IsReceivingOptions())
	{
		if(Ui()->IsPopupOpen(&s_AxiomCategory.m_SelectionPopupContext))
			Ui()->ClosePopupMenu(&s_AxiomCategory.m_SelectionPopupContext);
		s_AxiomCategory.m_SelectionPopupContext.m_SelectionIndex = -1;
		const bool HadMapMenu = !State.m_AxiomMenu.m_vMaps.empty() || !State.m_AxiomMenu.m_vCategories.empty();
		ClearVoteMapItems(Ui(), State.m_AxiomMenu.m_vMaps);
		State.m_AxiomMenu = QmVoteMaps::ParseAxiomMenu(Voting.FirstOption());
		ModeChanged |= HadMapMenu != (!State.m_AxiomMenu.m_vMaps.empty() || !State.m_AxiomMenu.m_vCategories.empty());
		State.m_AxiomRevision = Voting.OptionsRevision();
		State.m_vpAxiomCategoryLabels.clear();
		for(const auto &Category : State.m_AxiomMenu.m_vCategories)
			State.m_vpAxiomCategoryLabels.push_back(Category.m_Label.c_str());
		State.m_SelectedName.clear();
		State.m_Dirty = true;
	}
	const bool HasLibrary = State.m_Mode.IsOfficialDdnet() || (Axiom && (!State.m_AxiomMenu.m_vMaps.empty() || !State.m_AxiomMenu.m_vCategories.empty()));
	const auto PreviousPage = State.m_Page;
	CUIRect Navigation;
	// 页签条高度与字号取设置页胶囊页签同一档：投票页顶部不再用更大的一档文字。
	MainView.HSplitTop(ui_token::settings::TAB_HEIGHT, &Navigation, &MainView);
	MainView.HSplitTop(ui_token::panel::GAP, nullptr, &MainView);
	AddMenuHitRegion(Navigation);
	AddMenuHitRegion(MainView);
	// 预览地图放在页签行最右端：见方的图标按钮，三张子页共用同一个入口，
	// 地图库看选中的图，服务端投票 / 踢人 / 观战看当前地图。
	CUIRect PreviewButton;
	Navigation.VSplitRight(Navigation.h, &Navigation, &PreviewButton);
	Navigation.VSplitRight(ui_token::spacing::SM, &Navigation, nullptr);
	if(HasLibrary)
	{
		CUIRect SwitchView;
		Navigation.VSplitRight(std::min(140.0f, Navigation.w * 0.25f), &Navigation, &SwitchView);
		Navigation.VSplitRight(8.0f, &Navigation, nullptr);
		static CButtonContainer s_SwitchView;
		if(ui_widget::SecondaryButton(ui_widget::ControlContext(Ui()), &s_SwitchView, State.m_Mode.UseMapLibrary() ? Localize("Restore legacy votes") : Localize("Map"), SwitchView))
		{
			ModeChanged = State.m_Mode.ToggleServerOptions();
			State.m_Page = EQmVoteMenuPage::OPTIONS;
		}
	}
	Navigation.w = std::min(540.0f, Navigation.w);
	// 预览目标：地图库取选中项，其余子页（服务端投票 / 踢人 / 观战）一律取当前地图；
	// 传空串给 TargetName 让它回落到当前地图，避免在别的子页预览到上次选中的图。
	const bool PreviewSelection = State.m_Page == EQmVoteMenuPage::OPTIONS && State.m_Mode.UseMapLibrary();
	const char *pPreviewName = qm_vote_map_preview::TargetName(PreviewSelection ? State.m_SelectedName.c_str() : "", Client()->GetCurrentMap());
	// 每帧从当前目录读取元数据，异步更新后不保留旧条目的地址。
	qm_vote_map_preview::SInfo Info;
	const auto &vPreviewMaps = Axiom ? State.m_AxiomMenu.m_vMaps : State.m_vMaps;
	if(const auto *pMap = QmVoteMaps::FindPreviewMap(vPreviewMaps, pPreviewName, Axiom))
	{
		Info.m_Mapper = pMap->m_Mapper;
		Info.m_Stars = pMap->m_Stars;
		Info.m_Points = pMap->m_Points;
	}
	char aCaption[192];
	qm_vote_map_preview::FormatCaption(Info, aCaption, sizeof(aCaption));
	CQmMapPreviewPanel::STarget Target;
	str_copy(Target.m_aMapName, pPreviewName, sizeof(Target.m_aMapName));
	str_copy(Target.m_aCaption, aCaption, sizeof(Target.m_aCaption));
	// Axiom 地图没有公开下载 API：只预览本地缓存，玩家进服后再由客户端缓存。
	Target.m_AllowDownload = !Axiom;
	m_MapPreviewPanel.Init(GameClient());
	m_MapPreviewPanel.DoIconButton(ui_widget::ControlContext(Ui()), &State.m_MapPreviewButton, &State.m_MapPreview, PreviewButton, Target, pPreviewName[0] != '\0');
	GameClient()->m_Tooltips.DoToolTip(&State.m_MapPreviewButton, &PreviewButton, Localize("Map preview"));
	static CButtonContainer s_aPages[3];
	const bool ShowLibrary = HasLibrary && State.m_Mode.UseMapLibrary();
	const char *apPages[] = {ShowLibrary ? Localize("Map") : Localize("Server votes"), Localize("Kick player"), Localize("Move player to spectators")};
	const auto Style = CapsuleTabBarStyleFor(MenuPanelColor());
	State.m_Page = static_cast<EQmVoteMenuPage>(DoNavigationTabs(s_aPages, apPages, std::size(apPages), static_cast<int>(State.m_Page), Navigation, ui_token::radius::PILL, &Style, ui_token::settings::TAB_FONT_SIZE));
	if(ModeChanged || State.m_Page != PreviousPage)
	{
		Ui()->ClosePopupMenus();
		if(CLineInput *pActiveInput = CLineInput::GetActiveInput())
			Ui()->ReleaseActiveTextInput(pActiveInput);
		m_ControlPageOpening = true;
	}
	if(ModeChanged && !ShowLibrary)
		GameClient()->m_Voting.ClearUnfinishedMapVoteChain();
	if(State.m_Page == EQmVoteMenuPage::OPTIONS && ShowLibrary)
		RenderVoteMapLibrary(MainView);
	else
	{
		State.m_Loader.Suspend();
		if(State.m_Page == EQmVoteMenuPage::OPTIONS)
			RenderServerVoteList(MainView);
		else
			RenderVotePlayerList(MainView, State.m_Page == EQmVoteMenuPage::SPECTATE);
	}
}

void CMenus::RenderVoteMapLibrary(CUIRect MainView)
{
	auto &State = m_QmVoteMenu;
	auto &Voting = GameClient()->m_Voting;
	const bool Axiom = State.m_Mode.IsAxiom();
	const auto &Server = Client()->ServerInfo();
	const auto *pEntry = Client()->ServerAddress() ? ServerBrowser()->Find(*Client()->ServerAddress()) : nullptr;
	const char *pType = pEntry && pEntry->m_Info.m_aCommunityType[0] ? pEntry->m_Info.m_aCommunityType : Server.m_aCommunityType;
	State.m_Loader.SetAxiomMode(Axiom ? QmResolveAxiomModeFromServerContext({pType, Server.m_aName}) : EQmAxiomMode::NONE);
	const CCommunity *pCommunity = Axiom ? nullptr : ServerBrowser()->Community(IServerBrowser::COMMUNITY_DDNET);
	if(!Axiom && !Ui()->RenderOnly())
		m_MapDifficultyCatalog.RequestDdnetRatings(*Http(), time_get());
	State.m_Loader.Update(Http(), Engine(), Client()->LocalTime(), &GameClient()->m_QmAxiomScores.OpenApiBudget(), g_Config.m_QmAxiomApiKey);
	if(!Axiom && ((State.m_OptionsRevision != Voting.OptionsRevision() && !Voting.IsReceivingOptions()) || State.m_CatalogRevision != State.m_Loader.Revision() || State.m_RatingsRevision != m_MapDifficultyCatalog.RatingsRevision()))
	{
		std::vector<QmVoteMaps::SMap> vCandidate;
		if(!QmTryPrepareDdnetVoteMaps(State.m_Loader.Maps(), Voting.FirstOption(), vCandidate, &m_MapDifficultyCatalog))
			return;
		ClearVoteMapItems(Ui(), State.m_vMaps);
		State.m_vMaps.swap(vCandidate);
		State.m_OptionsRevision = Voting.OptionsRevision();
		State.m_CatalogRevision = State.m_Loader.Revision();
		State.m_RatingsRevision = m_MapDifficultyCatalog.RatingsRevision();
		State.m_Dirty = true;
	}
	const auto &vMaps = Axiom ? State.m_AxiomMenu.m_vMaps : State.m_vMaps;
	const auto &TClient = GameClient()->m_TClient;
	if(State.m_FavoritesRevision != TClient.FavoriteMapsRevision())
	{
		State.m_FavoritesRevision = TClient.FavoriteMapsRevision();
		State.m_Dirty |= State.m_Filter.m_FavoritesOnly;
	}
	const int FinishedCount = pCommunity != nullptr && g_Config.m_BrIndicateFinished && pCommunity->HasRanks() ? pCommunity->NumFinishedMaps() : -1;
	if(State.m_FinishedCount != FinishedCount || State.m_RankPlayer != Client()->PlayerName())
	{
		State.m_FinishedCount = FinishedCount;
		State.m_RankPlayer = Client()->PlayerName();
		State.m_Dirty = true;
	}
	if(FinishedCount < 0 && State.m_Filter.m_Completion != QmVoteMaps::ECompletion::UNKNOWN)
	{
		State.m_Filter.m_Completion = QmVoteMaps::ECompletion::UNKNOWN;
		State.m_Dirty = true;
	}

	const ColorRGBA PanelColor = MenuPanelColor();
	MainView.Draw(PanelColor, IGraphics::CORNER_ALL, 10.0f);
	CUiScopedSurfaceText SurfaceText(TextRender(), PanelColor);
	const ColorRGBA Ink = ResolveUiSurfaceForeground(SurfaceText.Surface());
	MainView.Margin(12.0f, &MainView);
	const bool CompactFilters = MainView.w < 600.0f;
	CUIRect Header, FilterRow, Bottom, Details, Sidebar, List;
	MainView.HSplitTop(28.0f, &Header, &MainView);
	MainView.HSplitTop(4.0f, nullptr, &MainView);
	MainView.HSplitTop(CompactFilters ? 52.0f : 24.0f, &FilterRow, &MainView);
	MainView.HSplitTop(8.0f, nullptr, &MainView);
	MainView.HSplitBottom(28.0f, &MainView, &Bottom);
	MainView.HSplitBottom(8.0f, &MainView, nullptr);
	const bool ShowDetails = !State.m_SelectedName.empty() && MainView.h >= 160.0f;
	if(ShowDetails)
	{
		MainView.HSplitBottom(CompactFilters ? 76.0f : 56.0f, &MainView, &Details);
		MainView.HSplitBottom(8.0f, &MainView, nullptr);
	}

	auto Label = [&](CUIRect Rect, const char *pText, float FontSize = 12.0f, int Align = TEXTALIGN_ML, bool Muted = false) {
		SLabelProperties Props;
		Props.m_DisallowNewline = true;
		Props.m_MaxWidth = Rect.w;
		Props.m_StopAtEnd = true;
		Props.m_EllipsisAtEnd = true;
		const ColorRGBA Previous = TextRender()->GetTextColor();
		if(Muted)
			TextRender()->TextColor(Previous.WithMultipliedAlpha(0.7f));
		Ui()->DoLabel(&Rect, pText, FontSize, Align, Props);
		TextRender()->TextColor(Previous);
	};
	auto CompactButton = [&](CButtonContainer &Button, const char *pText, int Checked, const CUIRect &Rect) {
		const bool Clicked = ui_widget::SecondaryButton(ui_widget::ControlContext(Ui()), &Button, pText, Rect, Checked < 0, EUiButtonGeometry::CONTROL, Checked > 0);
		GameClient()->m_Tooltips.DoToolTip(&Button, &Rect, pText);
		return Clicked;
	};
	// 列表行比旧版高一点：条目左侧要放得下正常比例的地图缩略图，否则只能看到
	// 缩略图里的一条横线，玩家认不出是哪张图。封面图尺寸固定，与窗口宽度无关。
	constexpr float RowHeight = 32.0f;
	// 这个列表靠 SkipItems 做可见范围裁剪，而 SkipItems 不会推进行距（CListBox 自动行距
	// 在裁剪路径上不成立），所以把行距并进行高：行本身仍是 RowHeight，行距留在行矩形
	// 下方，滚动/裁剪/命中都与同一个 pitch 走，视觉上仍是胶囊行 + 半档行距。
	const float RowPitch = RowHeight + ui_token::list::ROW_SPACING;
	const float RowCoverHeight = RowHeight - 2.0f;
	const float RowCoverWidth = Axiom ? 0.0f : RowCoverHeight * (float)CQmMapCovers::ROW_WIDTH / (float)CQmMapCovers::ROW_HEIGHT;
	const float RowNameInset = 20.0f + 16.0f + 4.0f + RowCoverWidth + 6.0f;
	// 封面图（含压暗和参差拖尾）已经烘进纹理，这里只负责贴在目标矩形上；
	// 地图库列表行与详情条共用 DrawVoteMapCoverPatch，两处不会各自漂移。
	auto DrawMapPatch = [&](const CUIRect &Rect, const std::string &Thumbnail, CQmMapCovers::ERole Role) {
		DrawVoteMapCoverPatch(GameClient()->m_MapCovers, Ui(), Rect, Thumbnail, Role);
	};
	// 提前生成视口外一小段行的封面，滚动时纹理已就绪，不会一出现就从头加载。
	auto PrefetchRowCover = [&](int Row) {
		if(Row < 0 || Row >= (int)State.m_vVisible.size())
			return;
		const auto &Map = vMaps[State.m_vVisible[Row]];
		CQmMapCovers::SImage Image;
		if(!Map.m_Thumbnail.empty())
			GameClient()->m_MapCovers.Get(Map.m_Thumbnail.c_str(), CQmMapCovers::ERole::ROW, &Image);
	};
	CUIRect Refresh, Search, Exclude;
	Header.VSplitRight(ui_token::control::IconBox(ui_token::font::TITLE), &Header, &Refresh);
	Header.VSplitRight(8.0f, &Header, nullptr);
	static CButtonContainer s_Refresh;
	if(ui_widget::IconButton(ui_widget::ControlContext(Ui()), &s_Refresh, EQmIcon::ARROW_ROTATE_RIGHT, FontIcons::FONT_ICON_ARROW_ROTATE_RIGHT, Refresh, State.m_Loader.Loading()))
	{
		State.m_Loader.Refresh(Http());
		if(!Axiom)
			m_MapDifficultyCatalog.RequestDdnetRatings(*Http(), time_get(), true);
	}
	GameClient()->m_Tooltips.DoToolTip(&s_Refresh, &Refresh, State.m_Loader.Loading() ? Localize("Loading…") : Localize("Refresh"));
	Header.VSplitRight(Header.w * 0.34f, &Search, &Exclude);
	Search.VSplitRight(8.0f, &Search, nullptr);
	IUiContext Ctx;
	Ctx.m_pUi = Ui();
	Ctx.m_pAnim = &GameClient()->UiRuntimeV2()->AnimRuntime();
	Ctx.m_pTree = &GameClient()->UiRuntimeV2()->Tree();
	Ctx.m_ScopeHash = MakeUiScopeHash("qm_vote_map_library_search");
	Ctx.m_FrameDt = GameClient()->UiRuntimeV2()->FrameDt();
	ui_widget::SInputFieldOptions InputOptions;
	InputOptions.m_Mode = ui_widget::EInputFieldMode::SEARCH;
	InputOptions.m_Clearable = true;
	InputOptions.m_FontSize = 13.0f;
	InputOptions.m_pPlaceholder = Localize("Search maps or mappers");
	InputOptions.m_SearchHotkeyEnabled = !Ui()->IsPopupOpen() && !GameClient()->m_GameConsole.IsActive();
	if(m_ControlPageOpening)
	{
		m_ControlPageOpening = false;
		Ui()->SetActiveItem(&m_FilterInput);
		m_FilterInput.SelectAll();
	}
	State.m_Dirty |= ui_widget::InputField(Ctx, &m_FilterInput, Search, InputOptions).m_Changed;
	Ctx.m_ScopeHash = MakeUiScopeHash("qm_vote_map_library_exclude");
	InputOptions.m_pPlaceholder = Localize("Exclude");
	InputOptions.m_SearchHotkeyEnabled = false;
	State.m_Dirty |= ui_widget::InputField(Ctx, &m_ExcludeInput, Exclude, InputOptions).m_Changed;
	// 地图库独立保留搜索条件，不影响服务器投票页。
	if(State.m_Filter.m_Search != m_FilterInput.GetString() || State.m_Filter.m_Exclude != m_ExcludeInput.GetString())
		State.m_Dirty = true;
	State.m_Filter.m_Search = m_FilterInput.GetString();
	State.m_Filter.m_Exclude = m_ExcludeInput.GetString();

	CUIRect SortButton, CompletionButton, FavoriteButton, Stars = FilterRow, Controls = FilterRow;
	if(CompactFilters)
	{
		FilterRow.HSplitTop(24.0f, &Stars, &Controls);
		Controls.HSplitTop(4.0f, nullptr, &Controls);
	}
	const float FilterButtonWidth = std::min(112.0f, FilterRow.w * 0.32f);
	Controls.VSplitRight(FilterButtonWidth, &Controls, &SortButton);
	Controls.VSplitRight(4.0f, &Controls, nullptr);
	Controls.VSplitRight(FilterButtonWidth, &Controls, &CompletionButton);
	Controls.VSplitRight(4.0f, &Controls, nullptr);
	Controls.VSplitRight(std::min(92.0f, FilterButtonWidth), &Controls, &FavoriteButton);
	Controls.VSplitRight(8.0f, &Controls, nullptr);
	if(!CompactFilters)
		Stars = Controls;
	CUIRect DifficultyIcon;
	Stars.VSplitLeft(20.0f, &DifficultyIcon, &Stars);
	Ui()->DoLabel_QmIcon(&DifficultyIcon, EQmIcon::STAR, FontIcons::FONT_ICON_STAR, 12.0f, TEXTALIGN_MC);
	static CButtonContainer s_aStars[7], s_Favorites;
	const float AllWidth = std::clamp(TextRender()->TextWidth(12.0f, Localize("All")) + 16.0f, 36.0f, 60.0f);
	const int MaxStars = Axiom && State.m_AxiomMenu.m_MaxStars > 0 ? State.m_AxiomMenu.m_MaxStars : 5;
	const int AvailableStars = (1 << (MaxStars + 1)) - 1;
	const float StarWidth = std::min(28.0f, std::max(0.0f, Stars.w - AllWidth - 4.0f * (MaxStars + 1)) / (MaxStars + 1));
	for(int Star = -1; Star <= MaxStars; ++Star)
	{
		CUIRect Chip;
		Stars.VSplitLeft(Star < 0 ? AllWidth : StarWidth, &Chip, &Stars);
		Stars.VSplitLeft(4.0f, nullptr, &Stars);
		char aStar[16];
		str_format(aStar, sizeof(aStar), "%d", Star);
		const int Mask = Star < 0 ? 0 : 1 << Star;
		const bool Active = Star < 0 ? (State.m_Filter.m_StarMask & AvailableStars) == 0 : (State.m_Filter.m_StarMask & Mask) != 0;
		if(CompactButton(s_aStars[Star + 1], Star < 0 ? Localize("All") : aStar, Active, Chip))
		{
			State.m_Filter.m_StarMask = Star < 0 ? 0 : State.m_Filter.m_StarMask ^ Mask;
			State.m_Dirty = true;
		}
		GameClient()->m_Tooltips.DoToolTip(&s_aStars[Star + 1], &Chip, Localize("Difficulty"));
	}
	if(CompactButton(s_Favorites, Localize("Favorites"), State.m_Filter.m_FavoritesOnly, FavoriteButton))
	{
		State.m_Filter.m_FavoritesOnly = !State.m_Filter.m_FavoritesOnly;
		State.m_Dirty = true;
	}
	const char *apCompletion[] = {Localize("All"), Localize("Unfinished"), Localize("Finished")};
	static CUi::SDropDownState s_Completion, s_Sort;
	CUi::SDropDownProperties DropDownProps;
	DropDownProps.m_FontSize = 12.0f;
	DropDownProps.m_Enabled = FinishedCount >= 0;
	const int Completion = Ui()->DoDropDown(&CompletionButton, (int)State.m_Filter.m_Completion, apCompletion, std::size(apCompletion), s_Completion, DropDownProps);
	if(Completion != (int)State.m_Filter.m_Completion)
	{
		State.m_Filter.m_Completion = (QmVoteMaps::ECompletion)Completion;
		State.m_Dirty = true;
	}
	if(FinishedCount < 0)
		GameClient()->m_Tooltips.DoToolTip(&s_Completion.m_ButtonContainer, &CompletionButton, Localize("Enable the finished indicator and wait for player data"));
	const char *apSort[] = {Localize("Name"), Localize("Difficulty"), Localize("Newest first")};
	DropDownProps.m_Enabled = true;
	const int Sort = Ui()->DoDropDown(&SortButton, (int)State.m_Sort, apSort, std::size(apSort), s_Sort, DropDownProps);
	if(Sort != (int)State.m_Sort)
	{
		State.m_Sort = (QmVoteMaps::ESort)Sort;
		State.m_Dirty = true;
	}

	// 目录未到时列表只有服务器当前批次的选项，不把它的数量冒充完整地图库。
	const bool CatalogPending = State.m_Loader.Loading() && State.m_Loader.Maps().empty();
	const bool ShowSidebar = MainView.w >= 500.0f;
	List = MainView;
	if(Axiom)
	{
		if(!State.m_vpAxiomCategoryLabels.empty())
		{
			CUIRect CategoryRow;
			List.HSplitTop(24.0f, &CategoryRow, &List);
			List.HSplitTop(4.0f, nullptr, &List);
			const int Current = State.m_AxiomMenu.m_SelectedCategory;
			DropDownProps.m_Enabled = !Voting.IsReceivingOptions() && State.m_AxiomRevision == Voting.OptionsRevision() && !Voting.IsVoting();
			const int Selected = Ui()->DoDropDown(&CategoryRow, Current, State.m_vpAxiomCategoryLabels.data(), (int)State.m_vpAxiomCategoryLabels.size(), s_AxiomCategory, DropDownProps);
			if(DropDownProps.m_Enabled && Selected != Current && Selected >= 0 && Selected < (int)State.m_AxiomMenu.m_vCategories.size())
			{
				Voting.ClearUnfinishedMapVoteChain();
				Voting.CallvoteOption(State.m_AxiomMenu.m_vCategories[Selected].m_VoteOption, "");
			}
		}
	}
	else if(ShowSidebar)
	{
		MainView.VSplitLeft(112.0f, &Sidebar, &List);
		List.VSplitLeft(8.0f, nullptr, &List);
		DrawRoundedSurface(Ui(), Sidebar, Ink.WithAlpha(0.025f), Ink.WithAlpha(0.10f), 8.0f, 1.0f);
		Sidebar.Margin(4.0f, &Sidebar);
		static CListBox s_Categories;
		// 选中/悬浮走 CListBox 的统一默认（主题选中色 / 列表 token），行距半档，
		// 圆角按行高推导成胶囊；不再用本页 Ink 另调一套。
		s_Categories.DoAutoSpacing(ui_token::list::ROW_SPACING);
		int SelectedCategory = 0;
		for(size_t i = 0; i < std::size(s_apCategories); ++i)
			if(State.m_Filter.m_Category == s_apCategories[i])
				SelectedCategory = (int)i + 1;
		s_Categories.SetActive(!CatalogPending && !Ui()->IsPopupOpen() && Ui()->MouseInside(&Sidebar) && !m_FilterInput.IsActive() && !m_ExcludeInput.IsActive());
		s_Categories.DoStart(22.0f, (int)std::size(s_apCategories) + 1, 1, 3, SelectedCategory, &Sidebar, false);
		static int s_AllCategory;
		for(size_t i = 0; i <= std::size(s_apCategories); ++i)
		{
			const CListboxItem Item = s_Categories.DoNextItem(i == 0 ? (const void *)&s_AllCategory : (const void *)&s_apCategories[i - 1], false, ui_token::list::RowRadius(s_Categories.RowHeight()));
			if(Item.m_Visible)
			{
				// 行文字排在组件让出左右内退后的内容区；DDmaX 子分类额外缩进一级。
				CUIRect Text = Item.m_ContentRect;
				if(i > 0 && str_startswith(s_apCategories[i - 1], "DDmaX "))
					Text.VSplitLeft(8.0f, nullptr, &Text);
				Label(Text, i == 0 ? Localize("All maps") : CategoryLabel(s_apCategories[i - 1]), 12.0f);
			}
		}
		const int NewCategory = s_Categories.DoEnd();
		if(!CatalogPending && NewCategory >= 0 && NewCategory != SelectedCategory)
		{
			State.m_Filter.m_Category = NewCategory == 0 ? "" : s_apCategories[NewCategory - 1];
			State.m_Dirty = true;
		}
	}
	else
	{
		// 窄视口直接选择分类，避免反复点击循环遍历。
		CUIRect CategoryRow;
		List.HSplitTop(24.0f, &CategoryRow, &List);
		List.HSplitTop(4.0f, nullptr, &List);
		std::array<const char *, std::size(s_apCategories) + 1> apCategories{};
		apCategories[0] = Localize("All maps");
		int Category = 0;
		for(size_t i = 0; i < std::size(s_apCategories); ++i)
		{
			apCategories[i + 1] = CategoryLabel(s_apCategories[i]);
			if(State.m_Filter.m_Category == s_apCategories[i])
				Category = (int)i + 1;
		}
		static CUi::SDropDownState s_Category;
		// 目录未到时分类筛选没有可匹配的数据，禁用直到目录到达。
		DropDownProps.m_Enabled = !CatalogPending;
		const int NewCategory = Ui()->DoDropDown(&CategoryRow, Category, apCategories.data(), apCategories.size(), s_Category, DropDownProps);
		DropDownProps.m_Enabled = true;
		if(NewCategory != Category)
		{
			State.m_Filter.m_Category = NewCategory == 0 ? "" : s_apCategories[NewCategory - 1];
			State.m_Dirty = true;
		}
	}
	if(State.m_Dirty)
	{
		const bool Prepared = QmTryRebuildVoteMapRows(vMaps, State.m_Filter, State.m_Sort, Axiom, AvailableStars, State.m_vVisible,
			[&](const QmVoteMaps::SMap &Map, const QmVoteMaps::SFilter &Filter) {
				const bool Favorite = Filter.m_FavoritesOnly && TClient.GetFavoriteMaps().contains(Map.m_Name);
				const auto Completion = Filter.m_Completion == QmVoteMaps::ECompletion::UNKNOWN ? QmVoteMaps::ECompletion::UNKNOWN : CompletionFor(pCommunity, Map.m_Name.c_str());
				return QmVoteMaps::Matches(Map, Filter, Favorite, Completion);
			});
		if(!Prepared)
			return;
		State.m_SelectedRow = QmVoteMaps::FindSelectedRow(vMaps, State.m_vVisible, State.m_SelectedName);
		State.m_Dirty = false;
	}
	CUIRect Count, Random;
	List.HSplitTop(24.0f, &Count, &List);
	Count.VSplitRight(112.0f, &Count, &Random);
	char aCount[128];
	if(CatalogPending)
		str_format(aCount, sizeof(aCount), "%d / %s", (int)State.m_vVisible.size(), Localize("Loading…"));
	else
		str_format(aCount, sizeof(aCount), Localize("%d / %d maps"), (int)State.m_vVisible.size(), (int)vMaps.size());
	Label(Count, State.m_Loader.Error() ? Localize("Map data unavailable; server votes remain available") : aCount, 12.0f, TEXTALIGN_ML, true);
	static int s_CountTooltip;
	if(State.m_Loader.Error())
		GameClient()->m_Tooltips.DoToolTipForRect(&s_CountTooltip, &Count, Localize("Map data unavailable; server votes remain available"));
	// 目录未到时分数/日期列是“还没拿到”，不是“没有这项数据”。
	const char *pUnknownValue = CatalogPending ? "…" : "—";
	static CButtonContainer s_Random;
	bool ScrollToSelection = false;
	if(CompactButton(s_Random, Localize("Random pick"), State.m_vVisible.empty() ? -1 : 0, Random))
	{
		const int Index = QmVoteMaps::Pick(State.m_vVisible, secure_rand_below((int)State.m_vVisible.size()));
		if(Index >= 0)
		{
			State.m_SelectedName = vMaps[Index].m_Name;
			State.m_SelectedRow = QmVoteMaps::FindSelectedRow(vMaps, State.m_vVisible, State.m_SelectedName);
		}
		ScrollToSelection = true;
	}
	List.HSplitTop(4.0f, nullptr, &List);
	const bool Wide = List.w >= 540.0f;
	const bool HasMapper = List.w >= 340.0f;
	// 列排版只做水平切分：行传 CListBox 让出左右内退后的内容矩形；表头不在行里，
	// 由调用点先用同一 token 内退，两类矩形同宽同起点，列才对得齐。
	auto Columns = [&](CUIRect Row) {
		std::array<CUIRect, 5> aRects{};
		if(Wide)
		{
			Row.VSplitRight(86.0f, &Row, &aRects[4]);
			Row.VSplitRight(46.0f, &Row, &aRects[3]);
		}
		Row.VSplitRight(62.0f, &Row, &aRects[2]);
		if(HasMapper)
			Row.VSplitRight(Row.w * 0.38f, &Row, &aRects[1]);
		aRects[0] = Row;
		return aRects;
	};
	static CListBox s_Maps;
	CUIRect TableHeader;
	List.HSplitTop(20.0f, &TableHeader, &List);
	TableHeader.Draw(Ink.WithAlpha(0.06f), IGraphics::CORNER_ALL, 4.0f);
	// 表头必须画在列表滚动区之外：DoStart 会把 UI 裁剪压到列表可视区，
	// 之后再画表头文字会被整行裁掉。滚动条宽度沿用上一帧 DoStart 记录的
	// 策略宽度（与服务器列表表头同一做法），列宽仍按滚动条占用扣除。
	CUIRect HeaderColumns = TableHeader;
	const bool HeaderScrolls = (float)State.m_vVisible.size() * RowPitch > List.h;
	HeaderColumns.VSplitRight(HeaderScrolls ? s_Maps.ScrollbarWidthMax() : 0.0f, &HeaderColumns, nullptr);
	// 表头不在列表行里、拿不到 m_ContentRect：用与行内容区同一 token 源内退。
	HeaderColumns.VMargin(ui_token::list::RowInsetX(ui_token::font::BODY), &HeaderColumns);
	const auto aHead = Columns(HeaderColumns);
	CUIRect MapHeading = aHead[0];
	// 表头“地图”与行内名称对齐：前面是收藏星标、完成标记和缩略图。
	MapHeading.VSplitLeft(RowNameInset, nullptr, &MapHeading);
	Label(MapHeading, Localize("Map"), 12.0f, TEXTALIGN_ML, true);
	if(HasMapper)
		Label(aHead[1], Localize("Mapper"), 12.0f, TEXTALIGN_ML, true);
	Label(aHead[2], Localize("Difficulty"), 12.0f, TEXTALIGN_ML, true);
	if(Wide)
	{
		Label(aHead[3], Localize("Points"), 12.0f, TEXTALIGN_ML, true);
		Label(aHead[4], Localize("Release date"), 12.0f, TEXTALIGN_ML, true);
	}
	int Selected = State.m_SelectedRow;
	// 行的选中/悬停底色改由下面自己画：封面背景必须压在底色之上、文字之下。
	s_Maps.SetItemColors(ui_token::color::COLOR_TRANSPARENT, ui_token::color::COLOR_TRANSPARENT, ui_token::color::COLOR_TRANSPARENT);
	s_Maps.SetActive(!Ui()->IsPopupOpen() && !m_FilterInput.IsActive() && !m_ExcludeInput.IsActive());
	if(ScrollToSelection)
		s_Maps.ScrollToSelected();
	s_Maps.DoStart(RowPitch, (int)State.m_vVisible.size(), 1, 3, Selected, &List, false);
	const int ItemCount = (int)State.m_vVisible.size();
	const float ScrollY = std::max(0.0f, s_Maps.ScrollOffsetY());
	const int FirstVisible = ScrollToSelection ? 0 : std::clamp((int)std::floor(ScrollY / RowPitch) - 1, 0, ItemCount);
	const int EndVisible = ScrollToSelection ? ItemCount : std::clamp((int)std::ceil((ScrollY + s_Maps.ViewHeight()) / RowPitch) + 1, FirstVisible, ItemCount);
	// 全目录仍参与滚动几何，只给可见行做命中测试和文字布局。
	s_Maps.SkipItems(FirstVisible);
	for(int Row = FirstVisible; Row < EndVisible; ++Row)
	{
		const int Index = State.m_vVisible[Row];
		const auto &Map = vMaps[Index];
		const CListboxItem Item = s_Maps.DoNextItem(&Map, false, ui_token::list::RowRadius(RowHeight));
		if(!Item.m_Visible)
			continue;
		auto Blur = Item.SuppressGaussianBlur();
		// 行矩形含行距，胶囊只画行高那一截；选中/悬浮统一用主题选中色（强调色派生），
		// 不再有左侧竖条，也不再写死圆角，更不用白色 token 当第二档。
		CUIRect RowRect = Item.m_Rect;
		RowRect.h = RowHeight;
		const ColorRGBA RowFeedback = Ui()->QmControlTheme().m_Selected;
		const float SelectionAlpha = s_Maps.SelectionFeedbackAlpha(Row);
		if(SelectionAlpha > 0.001f)
			DrawRoundedSurface(Ui(), RowRect, RowFeedback.WithMultipliedAlpha(SelectionAlpha), ColorRGBA(), ui_token::list::RowRadius(RowHeight));
		if(Ui()->HotItem() == &Map)
			DrawRoundedSurface(Ui(), RowRect, RowFeedback, ColorRGBA(), ui_token::list::RowRadius(RowHeight));
		// 行内容排在组件让出左右内退后的内容区（高度仍按行本身，行距不参与排版）。
		CUIRect RowContent = Item.m_ContentRect;
		RowContent.h = RowHeight;
		const auto aRow = Columns(RowContent);
		CUIRect MapLabel = aRow[0];
		CUIRect Marker;
		MapLabel.VSplitLeft(20.0f, &Marker, &MapLabel);
		const bool Favorite = TClient.GetFavoriteMaps().contains(Map.m_Name);
		const auto MapCompletion = CompletionFor(pCommunity, Map.m_Name.c_str());
		const ColorRGBA PreviousText = TextRender()->GetTextColor();
		const CQmIconSemanticColorScope SemanticColor;
		TextRender()->TextColor(Favorite ? ResolveUiSurfaceIconColor(SurfaceText.Surface(), ui_token::color::FAVORITE) : PreviousText.WithMultipliedAlpha(0.3f));
		const bool FavoriteClicked = ui_widget::DoIconButton(ui_widget::ControlContext(Ui()), &Map.m_Points, EQmIcon::STAR, FontIcons::FONT_ICON_STAR, 0, Marker, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, true, std::nullopt, true, &Marker) != 0;
		TextRender()->TextColor(PreviousText);
		if(FavoriteClicked)
		{
			if(Favorite)
				GameClient()->m_TClient.RemoveFavoriteMap(Map.m_Name.c_str());
			else
				GameClient()->m_TClient.AddFavoriteMap(Map.m_Name.c_str());
			State.m_Dirty |= State.m_Filter.m_FavoritesOnly;
		}
		GameClient()->m_Tooltips.DoToolTip(&Map.m_Points, &Marker, Localize("Favorite map"));
		// 无论是否完成都保留状态列，地图名沿同一条基线排列。
		MapLabel.VSplitLeft(16.0f, &Marker, &MapLabel);
		if(MapCompletion == QmVoteMaps::ECompletion::FINISHED)
		{
			TextRender()->TextColor(ResolveUiSurfaceIconColor(SurfaceText.Surface(), ColorRGBA(0.28f, 0.78f, 0.52f, 1.0f)));
			Ui()->DoLabel_QmIcon(&Marker, EQmIcon::CHECK, "\xEE\x86\x82", 11.0f, TEXTALIGN_MC);
			TextRender()->TextColor(PreviousText);
		}
		// 该地图自己的封面缩略图：正常比例，右侧接参差拖尾渐隐。
		MapLabel.VSplitLeft(4.0f, nullptr, &MapLabel);
		CUIRect Cover;
		MapLabel.VSplitLeft(RowCoverWidth, &Cover, &MapLabel);
		Cover.y = RowContent.y + 1.0f;
		Cover.h = RowCoverHeight;
		DrawMapPatch(Cover, Map.m_Thumbnail, CQmMapCovers::ERole::ROW);
		MapLabel.VSplitLeft(6.0f, nullptr, &MapLabel);
		Label(MapLabel, Map.m_Name.c_str(), 13.0f);
		if(HasMapper)
			Label(aRow[1], Map.m_Mapper.empty() ? "—" : Map.m_Mapper.c_str(), 12.0f, TEXTALIGN_ML, true);
		char aValue[32];
		str_format(aValue, sizeof(aValue), "%d / %d", Map.m_Stars, Map.m_MaxStars);
		Label(aRow[2], Map.m_Stars < 0 ? "—" : aValue);
		if(Wide)
		{
			str_format(aValue, sizeof(aValue), "%d", Map.m_Points);
			Label(aRow[3], Map.m_Points < 0 ? pUnknownValue : aValue, 12.0f, TEXTALIGN_ML, true);
			Label(aRow[4], Map.m_Release.empty() ? pUnknownValue : Map.m_Release.substr(0, 10).c_str(), 12.0f, TEXTALIGN_ML, true);
		}
	}
	// 视口上下各预取一小段：滚动时行一出现就直接有封面，不再等到可见才开始生成。
	for(int Row = EndVisible; Row < std::min(ItemCount, EndVisible + 12); ++Row)
		PrefetchRowCover(Row);
	for(int Row = FirstVisible - 1; Row >= std::max(0, FirstVisible - 8); --Row)
		PrefetchRowCover(Row);
	s_Maps.SkipItems(ItemCount - EndVisible);
	Selected = s_Maps.DoEnd();
	const bool Activated = s_Maps.WasItemActivated();
	const QmVoteMaps::SMap *pSelected = Selected >= 0 && Selected < (int)State.m_vVisible.size() ? &vMaps[State.m_vVisible[Selected]] : nullptr;
	const char *pNewSelectedName = pSelected != nullptr ? pSelected->m_Name.c_str() : "";
	if(State.m_SelectedName != pNewSelectedName)
	{
		State.m_SelectedName = pNewSelectedName;
		State.m_SelectedRow = QmVoteMaps::FindSelectedRow(vMaps, State.m_vVisible, State.m_SelectedName);
	}
	State.m_Loader.Select(pSelected, Client()->LocalTime());
	if(State.m_vVisible.empty())
		Label(List, State.m_Loader.Loading() ? Localize("Loading…") : Localize("No maps match these filters"), 14.0f, TEXTALIGN_MC);
	if(ShowDetails)
	{
		DrawRoundedSurface(Ui(), Details, Ink.WithAlpha(0.025f), Ink.WithAlpha(0.10f), 8.0f, 1.0f);
		// 左侧是选中地图的封面缩略图（含参差拖尾），右侧排名称、作者与分数。
		const float CoverHeight = std::max(16.0f, Details.h - 8.0f);
		const float CoverWidth = CoverHeight * (float)CQmMapCovers::DETAILS_WIDTH / (float)CQmMapCovers::DETAILS_HEIGHT;
		const CUIRect Cover{Details.x + 4.0f, Details.y + 4.0f, CoverWidth, CoverHeight};
		if(pSelected != nullptr)
			DrawMapPatch(Cover, pSelected->m_Thumbnail, CQmMapCovers::ERole::DETAILS);
		CUIRect Content = Details;
		Content.Margin(8.0f, &Content);
		if(!Axiom)
			Content.x = Cover.x + Cover.w + 8.0f;
		Content.w = std::max(24.0f, Details.x + Details.w - 8.0f - Content.x);
		CUIRect Name, Metadata, Statistics, Favorite;
		Content.HSplitTop(20.0f, &Name, &Content);
		Name.VSplitRight(24.0f, &Name, &Favorite);
		Name.VSplitRight(8.0f, &Name, nullptr);
		if(CompactFilters)
		{
			Content.HSplitTop(4.0f, nullptr, &Content);
			Content.HSplitTop(16.0f, &Metadata, &Content);
		}
		else
		{
			Name.VSplitRight(Name.w * 0.62f, &Name, &Metadata);
			Name.VSplitRight(8.0f, &Name, nullptr);
		}
		Label(Name, pSelected != nullptr ? pSelected->m_Name.c_str() : Localize("Select a map"), 15.0f);
		static CButtonContainer s_Favorite;
		const bool IsFavorite = pSelected != nullptr && GameClient()->m_TClient.IsFavoriteMap(pSelected->m_Name.c_str());
		// 收藏开关靠字形区分状态：未收藏空心中性星标，已收藏实心收藏色星标。
		// 这一层的字形由下方 CQmFavoriteStarFillScope 决定，全局「实心收藏图标」只影响
		// 徽标外观，不能让开关两态画成同形。
		// 形变只在实心样式开启时播放：此时两态字形本就不同，帧条切换才有意义；
		// 关着时两端同形，直接走原绘制。
		const bool FavoriteMorph = g_Config.m_QmUiFavoriteIconFilled != 0;
		const ColorRGBA PreviousFavoriteColor = TextRender()->GetTextColor();
		if(!IsFavorite)
			TextRender()->TextColor(Ink.WithMultipliedAlpha(0.55f));
		// 未收藏时保留中性前景，避免收藏语义色把空心星标染成「已收藏」。
		const CQmIconSemanticColorScope FavoriteIconColorScope(!IsFavorite);
		const CQmFavoriteStarFillScope FavoriteFillScope(IsFavorite);
		ui_widget::SIconSwapBinding FavoriteBinding;
		ui_widget::SIconButtonIconDraw FavoriteDraw;
		if(FavoriteMorph)
		{
			IUiContext FavoriteCtx = ui_widget::ControlContext(Ui());
			FavoriteBinding = ui_widget::ResolveIconSwapBinding(
				FavoriteCtx, EQmIconSwapPair::STAR_FAVORITE,
				EQmIcon::STAR, FontIcons::FONT_ICON_STAR,
				EQmIcon::STAR, FontIcons::FONT_ICON_STAR,
				IsFavorite ? 1.0f : 0.0f, str_quickhash("vote-favorite-star"), &s_Favorite, 0.26f, true);
			FavoriteDraw = {&ui_widget::DrawIconSwapBinding, &FavoriteBinding};
		}
		const bool FavoriteClicked = Ui()->DoButton_QmIcon(&s_Favorite, FavoriteMorph ? EQmIcon::COUNT : EQmIcon::STAR, FavoriteMorph ? nullptr : FontIcons::FONT_ICON_STAR, IsFavorite, &Favorite, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, pSelected != nullptr, std::nullopt, false, FavoriteMorph ? &FavoriteDraw : nullptr) != 0;
		TextRender()->TextColor(PreviousFavoriteColor);
		if(FavoriteClicked)
		{
			if(IsFavorite)
				GameClient()->m_TClient.RemoveFavoriteMap(pSelected->m_Name.c_str());
			else
				GameClient()->m_TClient.AddFavoriteMap(pSelected->m_Name.c_str());
			State.m_Dirty = true;
		}
		GameClient()->m_Tooltips.DoToolTip(&s_Favorite, &Favorite, Localize("Favorite map"));
		Content.HSplitTop(4.0f, nullptr, &Statistics);
		if(pSelected != nullptr)
		{
			static int s_NameTooltip, s_MetadataTooltip, s_StatisticsTooltip;
			GameClient()->m_Tooltips.DoToolTipForRect(&s_NameTooltip, &Name, pSelected->m_Name.c_str());
			char aInfo[768];
			str_format(aInfo, sizeof(aInfo), "%s · %s · %s", pSelected->m_Category.empty() ? Localize("Unknown") : CategoryLabel(pSelected->m_Category.c_str()), pSelected->m_Mapper.c_str(), pSelected->m_Release.c_str());
			Label(Metadata, aInfo, 12.0f, TEXTALIGN_ML, true);
			GameClient()->m_Tooltips.DoToolTipForRect(&s_MetadataTooltip, &Metadata, aInfo);
			str_format(aInfo, sizeof(aInfo), "%s: %s", Localize("Points"), pSelected->m_Points < 0 ? "—" : std::to_string(pSelected->m_Points).c_str());
			if(const auto *pData = State.m_Loader.Details())
			{
				char aStats[160];
				if(Axiom)
				{
					str_format(aStats, sizeof(aStats), Localize(" · %d finishers"), pData->m_Finishers);
					str_append(aInfo, aStats, sizeof(aInfo));
					if(pData->m_MedianSeconds >= 0)
					{
						const int Seconds = (int)pData->m_MedianSeconds;
						str_format(aStats, sizeof(aStats), Localize(" · median %d:%02d:%02d"), Seconds / 3600, Seconds / 60 % 60, Seconds % 60);
						str_append(aInfo, aStats, sizeof(aInfo));
					}
				}
				else if(pData->m_Finishers >= 0 && pData->m_AverageSeconds >= 0)
				{
					const int Seconds = (int)pData->m_AverageSeconds;
					str_format(aStats, sizeof(aStats), Localize(" · %d finishers · average %d:%02d:%02d"), pData->m_Finishers, Seconds / 3600, Seconds / 60 % 60, Seconds % 60);
					str_append(aInfo, aStats, sizeof(aInfo));
				}
			}
			if(State.m_Loader.DetailsError())
			{
				// 重新拉取详情是刷新/重试类动作：圆形图标按钮（ARROW_ROTATE_RIGHT，与全仓刷新图标同一档），
				// 与地图库右上角的刷新按钮同一套字号、图标与悬停反馈。
				CUIRect Retry;
				Statistics.VSplitRight(Statistics.h, &Statistics, &Retry);
				Statistics.VSplitRight(ui_token::spacing::SM, &Statistics, nullptr);
				static CButtonContainer s_Retry;
				if(ui_widget::IconButton(ui_widget::ControlContext(Ui()), &s_Retry, EQmIcon::ARROW_ROTATE_RIGHT, FontIcons::FONT_ICON_ARROW_ROTATE_RIGHT, Retry))
					State.m_Loader.RetryDetails();
				GameClient()->m_Tooltips.DoToolTip(&s_Retry, &Retry, Localize("Retry details"));
			}
			Label(Statistics, aInfo, 12.0f, TEXTALIGN_ML, true);
			GameClient()->m_Tooltips.DoToolTipForRect(&s_StatisticsTooltip, &Statistics, aInfo);
		}
	}

	CUIRect CallButton;
	Bottom.VSplitRight(std::min(112.0f, Bottom.w * 0.3f), &Bottom, &CallButton);
	Bottom.VSplitRight(8.0f, &Bottom, nullptr);
	if(Axiom)
	{
		CUIRect Reason;
		Bottom.VSplitRight(std::min(240.0f, Bottom.w * 0.6f), &Bottom, &Reason);
		Bottom.VSplitRight(8.0f, &Bottom, nullptr);
		InputOptions = {};
		InputOptions.m_pPlaceholder = Localize("Reason (optional)");
		InputOptions.m_Clearable = true;
		Ctx.m_ScopeHash = MakeUiScopeHash("qm_axiom_vote_reason");
		ui_widget::InputField(Ctx, &m_CallvoteReasonInput, Reason, InputOptions);
	}
	const bool CanCall = pSelected != nullptr && !Voting.IsVoting() &&
			     (!Axiom || (!Voting.IsReceivingOptions() && State.m_AxiomRevision == Voting.OptionsRevision() && pSelected->m_VoteOption >= 0));
	Label(Bottom, pSelected != nullptr ? pSelected->m_Name.c_str() : Localize("Select a map"), 12.0f, TEXTALIGN_ML, true);
	static CButtonContainer s_Call;
	if((ui_widget::PrimaryButton(ui_widget::ControlContext(Ui()), &s_Call, Localize("Call vote"), CallButton, !CanCall) || Activated) && CanCall)
	{
		if(Axiom)
		{
			Voting.ClearUnfinishedMapVoteChain();
			Voting.CallvoteOption(pSelected->m_VoteOption, m_CallvoteReasonInput.GetString());
			m_CallvoteReasonInput.Clear();
			if(g_Config.m_UiCloseWindowAfterChangingSetting)
				SetActive(false);
			return;
		}
		// 具体地图直接交给服务器的 /map 命令，不依赖当前分类的投票选项。
		const std::string Command = QmVoteMaps::MapVoteCommand(pSelected->m_Name);
		if(!Command.empty())
		{
			Voting.ClearUnfinishedMapVoteChain();
			if(GameClient()->m_Chat.SendChat(0, Command.c_str()) && g_Config.m_UiCloseWindowAfterChangingSetting)
				SetActive(false);
		}
	}
}

void CMenus::RenderVotePlayerList(CUIRect MainView, bool MoveToSpectators)
{
	const int PageIndex = MoveToSpectators ? 1 : 0;
	const auto Page = MoveToSpectators ? EQmVoteMenuPage::SPECTATE : EQmVoteMenuPage::KICK;
	auto &Selection = m_QmVoteMenu.m_PlayerSelections[PageIndex];
	auto &SearchInput = m_QmVoteMenu.m_PlayerSearch[PageIndex];
	auto &ExcludeInput = m_QmVoteMenu.m_PlayerExclude[PageIndex];
	auto Identity = [&](int Id) { return QmPlayersUi::SIdentity{Id, GameClient()->m_aClients[Id].m_aName, GameClient()->m_aClients[Id].m_aClan}; };
	auto Eligible = [&](int Id) {
		const bool Present = Id >= 0 && Id < MAX_CLIENTS && GameClient()->m_Snap.m_apPlayerInfos[Id] != nullptr;
		return QmVotePlayerEligible(Page, Id, GameClient()->m_Snap.m_LocalClientId, Present, Present && GameClient()->m_Snap.m_apPlayerInfos[Id]->m_Team == TEAM_SPECTATORS);
	};
	if(Eligible(Selection.Id()))
	{
		const auto Current = Identity(Selection.Id());
		Selection.Validate(&Current);
	}
	else
		Selection.Validate(nullptr);

	const ColorRGBA PanelColor = MenuPanelColor();
	MainView.Draw(PanelColor, IGraphics::CORNER_ALL, 10.0f);
	CUiScopedSurfaceText SurfaceText(TextRender(), PanelColor);
	const ColorRGBA Ink = ResolveUiSurfaceForeground(SurfaceText.Surface());
	MainView.Margin(12.0f, &MainView);
	CUIRect Header, Bottom, Search, Exclude;
	MainView.HSplitTop(28.0f, &Header, &MainView);
	MainView.HSplitTop(8.0f, nullptr, &MainView);
	MainView.HSplitBottom(28.0f, &MainView, &Bottom);
	MainView.HSplitBottom(8.0f, &MainView, nullptr);
	Header.VSplitRight(Header.w * 0.34f, &Search, &Exclude);
	Search.VSplitRight(8.0f, &Search, nullptr);
	IUiContext Ctx = ui_widget::ControlContext(Ui());
	Ctx.m_pTree = &GameClient()->UiRuntimeV2()->Tree();
	Ctx.m_FrameDt = GameClient()->UiRuntimeV2()->FrameDt();
	Ctx.m_ScopeHash = MakeUiScopeHash(MoveToSpectators ? "qm_vote_spectate_search" : "qm_vote_kick_search");
	ui_widget::SInputFieldOptions InputOptions;
	InputOptions.m_Mode = ui_widget::EInputFieldMode::SEARCH;
	InputOptions.m_Clearable = true;
	InputOptions.m_FontSize = 13.0f;
	InputOptions.m_pPlaceholder = Localize("Search");
	InputOptions.m_SearchHotkeyEnabled = !Ui()->IsPopupOpen() && !GameClient()->m_GameConsole.IsActive();
	if(m_ControlPageOpening)
	{
		m_ControlPageOpening = false;
		Ui()->SetActiveItem(&SearchInput);
		SearchInput.SelectAll();
	}
	bool Searching = ui_widget::InputField(Ctx, &SearchInput, Search, InputOptions).m_Changed;
	Ctx.m_ScopeHash = MakeUiScopeHash(MoveToSpectators ? "qm_vote_spectate_exclude" : "qm_vote_kick_exclude");
	InputOptions.m_pPlaceholder = Localize("Exclude");
	InputOptions.m_SearchHotkeyEnabled = false;
	Searching = ui_widget::InputField(Ctx, &ExcludeInput, Exclude, InputOptions).m_Changed || Searching;

	auto Label = [&](CUIRect Rect, const char *pText, bool Muted = false) {
		SLabelProperties Props;
		Props.m_DisallowNewline = true;
		Props.m_MaxWidth = Rect.w;
		Props.m_StopAtEnd = true;
		Props.m_EllipsisAtEnd = true;
		const auto Previous = TextRender()->GetTextColor();
		if(Muted)
			TextRender()->TextColor(Previous.WithMultipliedAlpha(0.7f));
		Ui()->DoLabel(&Rect, pText, 12.0f, TEXTALIGN_ML, Props);
		TextRender()->TextColor(Previous);
	};
	const bool ShowClan = MainView.w >= 340.0f;
	// 列排版只做水平切分：行传 CListBox 让出左右内退后的内容矩形，表头不在行里，
	// 先用同一 token 内退，两类矩形同宽同起点，列才对得齐。
	auto Columns = [&](CUIRect Row) {
		std::array<CUIRect, 2> aRects{};
		if(ShowClan)
			Row.VSplitRight(Row.w * 0.35f, &Row, &aRects[1]);
		aRects[0] = Row;
		return aRects;
	};
	CUIRect TableHeader;
	MainView.HSplitTop(20.0f, &TableHeader, &MainView);
	TableHeader.Draw(Ink.WithAlpha(0.06f), IGraphics::CORNER_ALL, 4.0f);
	CUIRect HeadContent = TableHeader;
	HeadContent.VMargin(ui_token::list::RowInsetX(ui_token::font::BODY), &HeadContent);
	const auto aHead = Columns(HeadContent);
	Label(aHead[0], Localize("Player"), true);
	if(ShowClan)
		Label(aHead[1], Localize("Clan"), true);
	std::array<int, MAX_CLIENTS> aPlayerIds{};
	int NumPlayers = 0;
	int Selected = -1;
	for(const auto *pInfo : GameClient()->m_Snap.m_apInfoByName)
	{
		if(pInfo == nullptr || !Eligible(pInfo->m_ClientId))
			continue;
		const int Id = pInfo->m_ClientId;
		if(!QmTextMatchesIncludeExcludeFilter(GameClient()->m_aClients[Id].m_aName, SearchInput.GetString(), ExcludeInput.GetString()))
			continue;
		if(Selection.Id() == Id)
			Selected = NumPlayers;
		aPlayerIds[NumPlayers++] = Id;
	}
	static CListBox s_aPlayerLists[2];
	auto &ListBox = s_aPlayerLists[PageIndex];
	// 选中/悬浮走 CListBox 的统一默认（主题选中色 / 列表 token），行距半档，
	// 圆角按行高推导成胶囊；不再用本页 Ink 另调一套。
	ListBox.DoAutoSpacing(ui_token::list::ROW_SPACING);
	ListBox.SetActive(!Ui()->IsPopupOpen() && !SearchInput.IsActive() && !ExcludeInput.IsActive() && !m_CallvoteReasonInput.IsActive());
	ListBox.DoStart(24.0f, NumPlayers, 1, 3, Selected, &MainView, false);
	for(int i = 0; i < NumPlayers; ++i)
	{
		const int Id = aPlayerIds[i];
		const CListboxItem Item = ListBox.DoNextItem(&GameClient()->m_aClients[Id], false, ui_token::list::RowRadius(ListBox.RowHeight()));
		if(!Item.m_Visible)
			continue;
		// 行内容跟着内容区左右内退，不再手写 VMargin 补偿。
		auto aColumns = Columns(Item.m_ContentRect);
		CUIRect Tee;
		aColumns[0].VSplitLeft(24.0f, &Tee, &aColumns[0]);
		aColumns[0].VSplitLeft(4.0f, nullptr, &aColumns[0]);
		CTeeRenderInfo TeeInfo = GameClient()->m_aClients[Id].m_RenderInfo;
		TeeInfo.m_Size = 24.0f;
		const CAnimState *pIdle = CAnimState::GetIdle();
		vec2 Offset;
		CRenderTools::GetRenderTeeOffsetToRenderedTee(pIdle, &TeeInfo, Offset);
		RenderTools()->RenderTee(pIdle, &TeeInfo, EMOTE_NORMAL, vec2(1, 0), Tee.Center() + Offset);
		char aName[MAX_NAME_LENGTH];
		GameClient()->FormatStreamerName(Id, aName, sizeof(aName));
		Label(aColumns[0], aName);
		if(ShowClan && !GameClient()->ShouldHideStreamerIdentity(Id))
			Label(aColumns[1], GameClient()->m_aClients[Id].m_aClan);
	}
	Selected = ListBox.DoEnd();
	if(Searching)
		ListBox.ScrollToSelected();
	if(Selected >= 0 && Selected < NumPlayers)
	{
		if(Selection.Id() != aPlayerIds[Selected])
			Selection.Choose(Identity(aPlayerIds[Selected]));
	}
	else
		Selection.Validate(nullptr);
	if(NumPlayers == 0)
		Label(MainView, Localize("No players match these filters"), true);

	CUIRect CallButton, ForceButton, Reason;
	Bottom.VSplitRight(std::min(112.0f, Bottom.w * 0.3f), &Bottom, &CallButton);
	Bottom.VSplitRight(8.0f, &Bottom, nullptr);
	const bool CanForce = Client()->RconAuthed();
	if(CanForce)
	{
		Bottom.VSplitRight(std::min(112.0f, Bottom.w * 0.4f), &Bottom, &ForceButton);
		Bottom.VSplitRight(8.0f, &Bottom, nullptr);
	}
	Bottom.VSplitRight(std::min(240.0f, Bottom.w * 0.6f), &Bottom, &Reason);
	Bottom.VSplitRight(8.0f, &Bottom, nullptr);
	InputOptions = {};
	InputOptions.m_pPlaceholder = Localize("Reason (optional)");
	InputOptions.m_FontSize = 12.0f;
	InputOptions.m_Clearable = true;
	Ctx.m_ScopeHash = MakeUiScopeHash("qm_vote_player_reason");
	if(Input()->KeyPress(KEY_R) && Input()->ModifierIsPressed())
	{
		Ui()->SetActiveItem(&m_CallvoteReasonInput);
		m_CallvoteReasonInput.SelectAll();
	}
	ui_widget::InputField(Ctx, &m_CallvoteReasonInput, Reason, InputOptions);
	const int Target = Selection.Id();
	const bool HasTarget = Eligible(Target);
	const bool CanCall = HasTarget && !GameClient()->m_Voting.IsVoting();
	static CButtonContainer s_aCall[2], s_aForce[2];
	const bool Force = CanForce && ui_widget::SecondaryButton(Ctx, &s_aForce[PageIndex], Localize("Force vote"), ForceButton, !HasTarget);
	const bool Call = ui_widget::PrimaryButton(Ctx, &s_aCall[PageIndex], Localize("Call vote"), CallButton, !CanCall);
	if((CanCall && (Call || ListBox.WasItemActivated())) || (Force && HasTarget))
	{
		if(MoveToSpectators)
			GameClient()->m_Voting.CallvoteSpectate(Target, m_CallvoteReasonInput.GetString(), Force);
		else
			GameClient()->m_Voting.CallvoteKick(Target, m_CallvoteReasonInput.GetString(), Force);
		m_CallvoteReasonInput.Clear();
		SetActive(false);
	}
}
