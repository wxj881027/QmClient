/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "SecondaryPanel.h"
#include "ServerBrowserFilterLayout.h"
#include "SettingsPageLayout.h"
#include "UiForms.h"

#include <engine/client.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/components/countryflags.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/browser_status_layout.h>
#include <game/client/components/qmclient/map_vote_difficulty.h>
#include <game/client/gameclient.h>
#include <game/client/ui.h>
#include <game/localization.h>

#include <algorithm>
#include <utility>

void CMenus::RenderServerbrowserFilterForm(CUIRect &View)
{
	SSettingsContentMetrics Metrics = ResolveSettingsContentMetrics(Ui()->Screen()->w);
	// 字号、行高、组间距与胶囊度量统一来自 ui_token::server_filter，
	// 面板里不再出现 18 / 14 / 3 / 6 / 24 / 26 这类字面量。
	Metrics.m_LineHeight = ui_token::server_filter::LINE_HEIGHT;
	Metrics.m_BodySize = ui_token::server_filter::BODY_FONT_SIZE * CUi::ms_FontmodHeight;
	Metrics.m_LineSpacing = ui_token::server_filter::LINE_SPACING;
	Metrics.m_InputHeight = ui_token::server_filter::CONTROL_HEIGHT;
	Metrics.m_SectionGap = ui_token::server_filter::SECTION_GAP;
	const auto LabelHeight = [&](const char *pText, float Size) {
		return std::max(Size, TextRender()->TextBoundingBox(Size, pText, -1, std::max(1.0f, View.w)).m_H);
	};
	// 标签只负责分组，不再和内容抢注意力：标题用主文本色 + 略大字号，小节标题降一档用次文本色。
	const auto DrawLabel = [&](const char *pText, float Size, const ColorRGBA &Color) {
		CUIRect Label;
		View.HSplitTop(LabelHeight(pText, Size), &Label, &View);
		SLabelProperties Props;
		Props.m_MaxWidth = Label.w;
		Props.m_EnableWidthCheck = false;
		Props.m_MinimumFontSize = std::min(Size, Metrics.m_BodySize);
		Props.SetColor(Color);
		Ui()->DoLabel(&Label, pText, Size, TEXTALIGN_ML, Props);
	};
	// 组间距必须明显大于组内间距（内容行 4px），否则整页读起来是同一层信息。
	// 分割线两端渐隐、不拉满宽：贴在标题下面就成下划线，所以线本身要离开标题一行。
	const auto DrawFadeDivider = [&]() {
		CUIRect Line;
		View.HSplitTop(ui_token::server_filter::DIVIDER_HEIGHT, &Line, &View);
		const float Inset = std::min(Line.w * ui_token::server_filter::DIVIDER_INSET_RATIO, ui_token::server_filter::DIVIDER_INSET_MAX);
		CUIRect Bar{Line.x + Inset, Line.y + 0.5f, std::max(0.0f, Line.w - 2.0f * Inset), ui_token::server_filter::DIVIDER_THICKNESS};
		const ColorRGBA Peak = ui_token::color::TEXT_SECONDARY.WithAlpha(0.18f);
		const ColorRGBA Edge = Peak.WithAlpha(0.0f);
		const float Half = Bar.w * 0.5f;
		Graphics()->DrawRect4(Bar.x, Bar.y, Half, Bar.h, Edge, Peak, Edge, Peak, IGraphics::CORNER_NONE, 0.0f);
		Graphics()->DrawRect4(Bar.x + Half, Bar.y, Bar.w - Half, Bar.h, Peak, Edge, Peak, Edge, IGraphics::CORNER_NONE, 0.0f);
	};
	const auto DrawSection = [&](const char *pText) {
		View.HSplitTop(ui_token::spacing::MD, nullptr, &View);
		DrawLabel(pText, Metrics.m_BodySize * ui_token::server_filter::SECTION_TITLE_SCALE, ui_token::color::TEXT_PRIMARY);
		View.HSplitTop(ui_token::spacing::XS, nullptr, &View);
		DrawFadeDivider();
		View.HSplitTop(ui_token::spacing::XS, nullptr, &View);
	};
	// 小节标题用于模式里的 DDmaX （比组间距小、比行间距大），让「子类」读起来属于上一组。
	const auto DrawSubsection = [&](const char *pText) {
		View.HSplitTop(ui_token::spacing::SM, nullptr, &View);
		DrawLabel(pText, Metrics.m_BodySize, ui_token::color::TEXT_SECONDARY);
		View.HSplitTop(ui_token::spacing::XS, nullptr, &View);
	};
	// 快捷开关与下方难度/模式共用同一套筛选胶囊：纯文本居中，选中只换常亮底 + 描边，
	// 不再额外画圆形指示与对勾。
	const auto DrawChipToggleGroup = [&](std::initializer_list<std::pair<int *, const char *>> Entries) {
		const int Count = (int)Entries.size();
		if(Count <= 0)
			return;
		const IUiContext ChipContext = SettingsUiContext("server_browser_filter_quick_toggle");
		const SQmBrowserChipGrid Chips = QmBrowserChipGrid(View, Count, ui_token::server_filter::CHIP_LABEL_MIN_WIDTH,
			ui_token::server_filter::CONTROL_HEIGHT, ui_token::server_filter::CHIP_GAP);
		int Index = 0;
		for(const auto &[pValue, pLabel] : Entries)
		{
			if(ui_widget::FilterChip(ChipContext, pValue, Chips.m_aRects[Index], Localize(pLabel), *pValue != 0, true, Metrics.m_BodySize))
				*pValue ^= 1;
			++Index;
		}
		View.HSplitTop(Chips.m_ContentHeight, nullptr, &View);
	};

	DrawSection(Localize("Common filters"));
	DrawChipToggleGroup({
		{&g_Config.m_BrFilterEmpty, Localizable("Has people playing")},
		{&g_Config.m_BrFilterFull, Localizable("Server not full")},
		{&g_Config.m_BrFilterFriends, Localizable("Show friends only")},
		{&g_Config.m_BrFilterPw, Localizable("No password")},
		{&g_Config.m_BrFilterLogin, Localizable("No login required")},
	});

	// 按地址筛选列表。注意与底部「服务器地址」输入框区分：那个是要连接的地址，这个只过滤列表，
	// 不复用 m_UiServerAddress；它是引擎里 m_BrFilterServerAddress 的唯一入口。
	{
		View.HSplitTop(ui_token::spacing::XS, nullptr, &View);
		CUIRect Input;
		View.HSplitTop(Metrics.m_InputHeight, &Input, &View);
		static CLineInput s_ServerAddressFilterInput(g_Config.m_BrFilterServerAddress, sizeof(g_Config.m_BrFilterServerAddress));
		ui_widget::SInputFieldOptions AddressFilterOptions;
		AddressFilterOptions.m_FontSize = Metrics.m_BodySize;
		AddressFilterOptions.m_Clearable = true;
		AddressFilterOptions.m_pPlaceholder = Localize("Server address filter");
		if(ui_widget::InputField(SettingsUiContext("server_browser_filter_address"), &s_ServerAddressFilterInput, Input, AddressFilterOptions).m_Changed)
			Client()->ServerBrowserUpdate();
		GameClient()->m_Tooltips.DoToolTip(&s_ServerAddressFilterInput, &Input,
			Localize("Filter by address; partial match supported. e.g. 127.0.0.1:8303"));
	}

	DrawSection(Localize("Player count"));
	{
		// 「0 玩家」与底部快捷筛选共用同一份配置：右侧面板也要能设置只看空服。
		char aEmptyOnlyLabel[32];
		str_format(aEmptyOnlyLabel, sizeof(aEmptyOnlyLabel), "0 %s", Localize("Players"));
		static int s_aPlayerCountChipIds[3];
		const IUiContext ChipContext = SettingsUiContext("server_browser_filter_player_count");
		const SQmBrowserChipGrid Chips = QmBrowserChipGrid(View, 3, ui_token::server_filter::CHIP_LABEL_MIN_WIDTH,
			ui_token::server_filter::CONTROL_HEIGHT, ui_token::server_filter::CHIP_GAP);
		int *pValues[] = {&g_Config.m_BrFilterSpectators, &g_Config.m_BrFilterConnectingPlayers, &g_Config.m_QmMapBrowserEmptyOnly};
		const char *pLabels[] = {Localize("Count players only"), Localize("Filter connecting players"), aEmptyOnlyLabel};
		bool EmptyOnlyChanged = false;
		for(int Index = 0; Index < Chips.m_Count; ++Index)
		{
			if(ui_widget::FilterChip(ChipContext, &s_aPlayerCountChipIds[Index], Chips.m_aRects[Index], pLabels[Index], *pValues[Index] != 0, true, Metrics.m_BodySize))
			{
				*pValues[Index] ^= 1;
				// 空服开关直接参与引擎过滤，改动后立即刷新；另外两项由下一帧的 Filter 接管。
				if(Index == 2)
					EmptyOnlyChanged = true;
			}
		}
		if(EmptyOnlyChanged)
			Client()->ServerBrowserUpdate();
		View.HSplitTop(Chips.m_ContentHeight, nullptr, &View);
	}

	if(ServerBrowser()->CommunityCache().AnyRanksAvailable())
	{
		DrawSection(Localize("Map progress"));
		const bool WasIndicatingFinished = g_Config.m_BrIndicateFinished != 0;
		if(WasIndicatingFinished)
			DrawChipToggleGroup({
				{&g_Config.m_BrIndicateFinished, Localizable("Indicate map finish")},
				{&g_Config.m_BrFilterUnfinishedMap, Localizable("Unfinished map")},
			});
		else
			DrawChipToggleGroup({{&g_Config.m_BrIndicateFinished, Localizable("Indicate map finish")}});
		if(!g_Config.m_BrIndicateFinished)
			g_Config.m_BrFilterUnfinishedMap = 0;
		else if(!WasIndicatingFinished)
			ServerBrowser()->Refresh(ServerBrowser()->GetCurrentType());
	}

	// 星级与类别写入同一份浏览器筛选，与底部快捷条共用状态：任一入口改动另一处立即同步。
	DrawSection(Localize("Difficulty"));
	{
		static int s_aStarChipIds[6];
		const IUiContext ChipContext = SettingsUiContext("server_browser_filter_stars");
		const SQmBrowserChipGrid Chips = QmBrowserChipGrid(View, 6, ui_token::server_filter::CHIP_STAR_MIN_WIDTH, ui_token::server_filter::CONTROL_HEIGHT, ui_token::server_filter::CHIP_GAP);
		int StarMask = g_Config.m_QmMapBrowserStarMask;
		bool StarMaskChanged = false;
		if(ui_widget::FilterChip(ChipContext, &s_aStarChipIds[0], Chips.m_aRects[0], Localize("All"), StarMask == 0, true, Metrics.m_BodySize))
		{
			StarMask = 0;
			StarMaskChanged = true;
		}
		for(int Star = 1; Star <= 5; ++Star)
		{
			char aLabel[16];
			str_format(aLabel, sizeof(aLabel), "%d★", Star);
			if(ui_widget::FilterChip(ChipContext, &s_aStarChipIds[Star], Chips.m_aRects[Star], aLabel, QmMapVotes::MapBrowserStarSelected(StarMask, Star), true, Metrics.m_BodySize))
			{
				StarMask = QmMapVotes::ToggleMapBrowserStar(StarMask, Star);
				StarMaskChanged = true;
			}
		}
		if(StarMaskChanged)
		{
			g_Config.m_QmMapBrowserStarMask = StarMask;
			Client()->ServerBrowserUpdate();
		}
		View.HSplitTop(Chips.m_ContentHeight, nullptr, &View);
	}

	DrawSection(Localize("Types"));
	{
		// 常用类别为普通模式，标签走翻译；DDmaX 族单独成小节，见下方。
		static const char *const s_apCategoryKeys[] = {"Novice", "Moderate", "Brutal", "Insane", "Dummy", "Solo", "Oldschool", "Event", "Fun", "Race"};
		// DDmaX 的四个子系列名是专有名，不参与翻译：「Next」这类键会命中别的界面文案（下一个）。
		static const char *const s_apDdmxKeys[] = {"DDmaX Easy", "DDmaX Next", "DDmaX Pro", "DDmaX Nut"};
		static const char *const s_apDdmxLabels[] = {"Easy", "Next", "Pro", "Nut"};
		// Axiom Gores 自有难度档位（极限/训练/模组），单独成小节。
		static const char *const s_apGoresKeys[] = {"Extreme", "Train", "Mod"};
		constexpr int NumCategories = (int)(sizeof(s_apCategoryKeys) / sizeof(s_apCategoryKeys[0]));
		constexpr int NumDdmx = (int)(sizeof(s_apDdmxKeys) / sizeof(s_apDdmxKeys[0]));
		constexpr int NumGores = (int)(sizeof(s_apGoresKeys) / sizeof(s_apGoresKeys[0]));
		static int s_aCategoryChipIds[NumCategories + NumDdmx + NumGores];
		const IUiContext ChipContext = SettingsUiContext("server_browser_filter_categories");
		int CategoryMask = g_Config.m_QmMapBrowserCategoryMask;
		bool CategoryMaskChanged = false;
		const auto DrawChipGroup = [&](const char *const *ppKeys, const char *const *ppLabels, int Count, int IdOffset, bool Translate, const char *pContext = "") {
			// 分类两两成对（Novice/Moderate、Brutal/Insane…）时四格一行正好排出两对，
			// 五格一行会把族内配对拆开，反而更难扫。
			const SQmBrowserChipGrid Chips = QmBrowserChipGrid(View, Count, ui_token::server_filter::CHIP_LABEL_MIN_WIDTH, ui_token::server_filter::CONTROL_HEIGHT, ui_token::server_filter::CHIP_GAP, ui_token::server_filter::CHIP_LABEL_PER_ROW);
			for(int Index = 0; Index < Chips.m_Count; ++Index)
			{
				const int Bit = QmMapVotes::MapBrowserCategoryBit(ppKeys[Index]);
				if(ui_widget::FilterChip(ChipContext, &s_aCategoryChipIds[IdOffset + Index], Chips.m_aRects[Index], Translate ? Localize(ppLabels[Index], pContext) : ppLabels[Index], QmMapVotes::MapBrowserCategorySelected(CategoryMask, Bit), true, Metrics.m_BodySize))
				{
					CategoryMask = QmMapVotes::ToggleMapBrowserCategory(CategoryMask, Bit);
					CategoryMaskChanged = true;
				}
			}
			View.HSplitTop(Chips.m_ContentHeight, nullptr, &View);
		};
		DrawChipGroup(s_apCategoryKeys, s_apCategoryKeys, NumCategories, 0, true);
		// DDmaX 子系列：中文族名「古典」后面保留规范英文族名，既不再误用「经典」，
		// 也避免只剩「古典」时和工坊的 Classic 变体混淆。非中文语言族名本身
		// 就是 DDmaX，不再重复成「DDmaX · DDmaX」。
		const char *pDdmxFamily = Localize("DDmaX");
		char aDdmxTitle[64];
		if(str_comp(pDdmxFamily, "DDmaX") == 0)
		{
			DrawSubsection(pDdmxFamily);
		}
		else
		{
			str_format(aDdmxTitle, sizeof(aDdmxTitle), "%s · DDmaX", pDdmxFamily);
			DrawSubsection(aDdmxTitle);
		}
		DrawChipGroup(s_apDdmxKeys, s_apDdmxLabels, NumDdmx, NumCategories, false);
		// Gores 小节：标题沿用产品里已有的「Gores」译名，胶囊走 Axiom 难度上下文翻译。
		DrawSubsection(Localize("Gores"));
		DrawChipGroup(s_apGoresKeys, s_apGoresKeys, NumGores, NumCategories + NumDdmx, true, "Axiom map difficulty");
		if(CategoryMaskChanged)
		{
			g_Config.m_QmMapBrowserCategoryMask = CategoryMask;
			Client()->ServerBrowserUpdate();
		}
	}
}
