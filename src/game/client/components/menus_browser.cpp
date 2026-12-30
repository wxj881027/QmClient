/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "menus.h"

#include <base/dbg.h>
#include <base/log.h>
#include <base/perf_timer.h>

#include <engine/client/serverbrowser.h>
#include <engine/engine.h>
#include <engine/favorites.h>
#include <engine/friends.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/keys.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>
#include <engine/shared/localization.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <game/client/QmUi/BrowserTableLabel.h>
#include <game/client/QmUi/QmColorGradient.h>
#include <game/client/QmUi/QmDropdown.h>
#include <game/client/QmUi/QmIconSwap.h>
#include <game/client/QmUi/QmListEntryAnimation.h>
#include <game/client/QmUi/QmNeonRainbow.h>
#include <game/client/QmUi/SecondaryPanel.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiDiscreteSlider.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiMotion.h>
#include <game/client/QmUi/UiNavigation.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiSurfaceText.h>
#include <game/client/QmUi/UiTag.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/animstate.h>
#include <game/client/components/background.h>
#include <game/client/components/chat.h>
#include <game/client/components/countryflags.h>
#include <game/client/components/qmclient/browser_column_layout.h>
#include <game/client/components/qmclient/browser_filter.h>
#include <game/client/components/qmclient/browser_filter_presets.h>
#include <game/client/components/qmclient/browser_friend_actions.h>
#include <game/client/components/qmclient/browser_friend_ui_id.h>
#include <game/client/components/qmclient/browser_map_preview.h>
#include <game/client/components/qmclient/browser_map_preview_loader.h>
#include <game/client/components/qmclient/browser_row_reflow.h>
#include <game/client/components/qmclient/browser_score.h>
#include <game/client/components/qmclient/browser_selection.h>
#include <game/client/components/qmclient/browser_status_layout.h>
#include <game/client/components/qmclient/browser_workspace_route.h>
#include <game/client/components/qmclient/ddnet_player_search_data.h>
#include <game/client/components/qmclient/dummy_mini_view_layout.h>
#include <game/client/components/qmclient/favorite_map_note_input.h>
#include <game/client/components/qmclient/favorite_map_vote.h>
#include <game/client/components/qmclient/friends_category_drag.h>
#include <game/client/components/qmclient/local_save_display.h>
#include <game/client/components/qmclient/map_history_rows.h>
#include <game/client/components/qmclient/map_history_ui.h>
#include <game/client/components/qmclient/perf_logging.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/client/qm_icon_label.h>
#include <game/client/ui.h>
#include <game/client/ui_listbox.h>
#include <game/client/ui_scrollregion.h>
#include <game/layers.h>
#include <game/localization.h>
#include <game/voting.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <limits>
#include <map>
#include <set>
#include <unordered_map>

namespace
{
	// 收藏切换时登记一次地址，供服务器列表的星标播一次进场动画。行渲染消费后立即移除，
	// 因此表大小只与「正在进场的星标数」相关，不随浏览过的服务器数量增长。
	std::set<std::string> gs_FavoriteStarGrowPending;
}
#include <vector>

using namespace FontIcons;

namespace
{
	// 切换服务器的二次确认：Connect() 只负责弹一次，结果由服务器浏览器页每帧轮询。
	// 状态放在文件级，是因为弹窗来自 Connect()，轮询点在 RenderServerbrowser()。
	CUi::SConfirmPopupContext s_SwitchServerConfirm;
	bool s_SwitchServerPending = false;

	// 删除好友的二次确认：触发点只记一次，结果同样由浏览器页轮询。
	CUi::SConfirmPopupContext s_RemoveFriendConfirm;
	bool s_RemoveFriendPending = false;
} // namespace

static constexpr ColorRGBA gs_HighlightedTextColor = ColorRGBA(0.4f, 0.4f, 1.0f, 1.0f);
static constexpr ColorRGBA gs_QmClientCountColor = ColorRGBA(0.75f, 0.55f, 1.0f, 1.0f);
static constexpr float SERVER_LIST_TEXT_SIZE = 11.0f;
static constexpr float SERVER_LIST_SCROLLBAR_RAIL_ALPHA_SCALE = 0.28f;
// 筛选工具箱里的三张胶囊列表（社区 / 国家 / 类型）的行高与可见行数。
// 槽位高度、列表渲染和滚动步进都从这里取，卡片高度不会和实际行数差半行。
static constexpr float COUNTRY_FILTER_ROW_HEIGHT = 18.0f;
static constexpr float TYPE_FILTER_ROW_HEIGHT = 13.0f;
static constexpr int COUNTRY_FILTER_VISIBLE_ROWS = 4;

// 筛选胶囊列表的整数行占位：N 行行高 + 行间 (N-1) 档 + 上下两档容器内边距，
// 与列表里「内边距 → 行高 → 行距 → … → 行高 → 内边距」的步进严格相等，
// 即 N × (行高 + 行距) + 2 × ContainerPadding(行高)。
static inline float FilterGridExtent(int Rows, float RowHeight)
{
	return Rows * (RowHeight + ui_token::list::ROW_SPACING) + 2.0f * ui_token::list::ContainerPadding(RowHeight);
}

static SQmDropdownVisualStyle FriendsPopupVisualStyle()
{
	return QmSettingsDropdownVisualStyle(ResolveInputFallbackTheme(), color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmUiCardBorderColor, true)));
}

static SPopupMenuProperties FriendsPopupProperties()
{
	const SQmDropdownVisualStyle Style = FriendsPopupVisualStyle();
	SPopupMenuProperties Props;
	Props.m_BackgroundColor = Style.m_PopupBackgroundColor;
	Props.m_BorderColor = Style.m_PopupBorderColor;
	return Props;
}

static void StyleFriendsSelectionPopup(CUi::SSelectionPopupContext &Context)
{
	const SQmDropdownVisualStyle Style = FriendsPopupVisualStyle();
	Context.m_Props.m_BackgroundColor = Style.m_PopupBackgroundColor;
	Context.m_Props.m_BorderColor = Style.m_PopupBorderColor;
	Context.m_ActiveEntryColor = Style.m_ActiveEntryColor;
	Context.m_HoverEntryColor = Style.m_ActiveEntryColor;
	Context.m_TransparentButtons = Style.m_TransparentEntries;
	Context.m_EntryHeight = 18.0f;
	Context.m_EntryPadding = 3.0f;
	Context.m_EntrySpacing = 3.0f;
	Context.m_FontSize = ui_token::font::SMALL + 1.0f;
	Context.m_MinimumFontSize = ui_token::font::SMALL;
	Context.m_Width = 220.0f;
}

// 浏览器面板实际合成后的表面，供灰度覆盖与文字描边判断明暗。
static ColorRGBA BrowserPanelSurfaceColor()
{
	const ColorRGBA Base = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmUiColor));
	return Base.WithAlpha(std::clamp(g_Config.m_QmUiOpacity / 100.0f, 0.0f, 1.0f));
}

static bool BrowserPanelUsesLightInk()
{
	return UiSurfaceLuminance(CompositeUiSurface(BrowserPanelSurfaceColor())) > 0.179f;
}

// 浏览器内灰度描边/覆盖色的统一透明通道：灰度色按「界面表面」（qm_ui_color）
// 染色，alpha 跟随「界面背景」透明度（qm_ui_opacity）。浅色表面改用深墨色，
// 避免白色高亮/选中覆盖落在白底上不可见。
static ColorRGBA BrowserOpacityColor(ColorRGBA Color, float AlphaScale = 1.0f)
{
	if(Color.r == Color.g && Color.g == Color.b)
	{
		if(BrowserPanelUsesLightInk())
		{
			const ColorRGBA Ink = ui_token::color::ADAPTIVE_ON_LIGHT;
			Color.r = Ink.r;
			Color.g = Ink.g;
			Color.b = Ink.b;
		}
		else
		{
			const ColorRGBA Base = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmUiColor));
			Color.r = std::clamp(Base.r * (0.35f + Color.r * 0.65f), 0.0f, 1.0f);
			Color.g = std::clamp(Base.g * (0.35f + Color.g * 0.65f), 0.0f, 1.0f);
			Color.b = std::clamp(Base.b * (0.35f + Color.b * 0.65f), 0.0f, 1.0f);
		}
	}
	Color.a = std::clamp(Color.a * (g_Config.m_QmUiOpacity / 100.0f) * AlphaScale, 0.0f, 1.0f);
	return Color;
}

// 浏览器行与图标的默认前景：跟随主题文字模式，不再用写死的默认白字。
static ColorRGBA BrowserTextColor()
{
	return ResolveConfiguredTextColor();
}

static ColorRGBA BrowserTextOutlineColor()
{
	if(BrowserPanelUsesLightInk())
		return ui_token::color::NEUTRAL_BLACK.WithAlpha(0.0f);
	return ResolveUiTextOutlineColor(BrowserTextColor());
}

// 集合内容签名（FNV-1a）：重放列表整列淡入前先确认「内容真的变了」，
// 不为同一份列表每帧重复触发。
static uint64_t QmListContentSignatureSeed()
{
	return 1469598103934665603ULL;
}

static void QmListContentSignatureAdd(uint64_t &Hash, uint64_t Value)
{
	Hash ^= Value;
	Hash *= 1099511628211ULL;
}

static void QmListContentSignatureAddText(uint64_t &Hash, const char *pText)
{
	if(pText == nullptr || pText[0] == '\0')
	{
		QmListContentSignatureAdd(Hash, 0);
		return;
	}
	QmListContentSignatureAdd(Hash, (uint64_t)str_quickhash(pText));
}

class CUiBackgroundAlphaScaleScope
{
	CUi *m_pUi;
	float m_SavedAlphaScale;

public:
	CUiBackgroundAlphaScaleScope(CUi *pUi, float AlphaScale) :
		m_pUi(pUi),
		m_SavedAlphaScale(pUi->BackgroundAlphaScale())
	{
		m_pUi->SetBackgroundAlphaScale(AlphaScale);
	}

	~CUiBackgroundAlphaScaleScope()
	{
		m_pUi->SetBackgroundAlphaScale(m_SavedAlphaScale);
	}
};

static const char *FavoriteMapCategoryDisplayName(const char *pType)
{
	if(!pType || pType[0] == '\0')
		return Localize("Unknown");
	if(str_comp_nocase(pType, "DDmaX Easy") == 0)
		return Localize("DDmaX Easy");
	if(str_comp_nocase(pType, "DDmaX Next") == 0)
		return Localize("DDmaX Next");
	if(str_comp_nocase(pType, "DDmaX Pro") == 0)
		return Localize("DDmaX Pro");
	if(str_comp_nocase(pType, "DDmaX Nut") == 0)
		return Localize("DDmaX Nut");
	if(str_comp_nocase(pType, "DDmaX") == 0)
		return Localize("DDmaX");
	if(str_comp_nocase(pType, "Novice") == 0)
		return Localize("Novice");
	if(str_comp_nocase(pType, "Moderate") == 0)
		return Localize("Moderate");
	if(str_comp_nocase(pType, "Brutal") == 0)
		return Localize("Brutal");
	if(str_comp_nocase(pType, "Insane") == 0)
		return Localize("Insane");
	if(str_comp_nocase(pType, "Dummy") == 0)
		return Localize("Dummy");
	if(str_comp_nocase(pType, "Solo") == 0)
		return Localize("Solo");
	if(str_comp_nocase(pType, "Oldschool") == 0)
		return Localize("Oldschool");
	if(str_comp_nocase(pType, "Race") == 0)
		return Localize("Race");
	if(str_comp_nocase(pType, "Fun") == 0)
		return Localize("Fun");
	if(str_comp_nocase(pType, "Event") == 0)
		return Localize("Event");
	if(str_comp_nocase(pType, "Extreme") == 0)
		return Localize("Extreme", "Axiom map difficulty");
	if(str_comp_nocase(pType, "Train") == 0)
		return Localize("Train", "Axiom map difficulty");
	if(str_comp_nocase(pType, "Mod") == 0)
		return Localize("Mod", "Axiom map difficulty");
	return Localize("Unknown");
}

// 目录类别键 + 当前语言显示名。文本搜索部分匹配（如 "brut" / "Anf"）要能识别
// 本地化类别名，才能及时触发难度补查。
static const char *const *BrowserDifficultyCategoryNames(size_t &Count)
{
	static char s_aLanguage[128] = "";
	static const char *s_apNames[2 * QmMapVotes::MAP_BROWSER_CATEGORY_COUNT] = {};
	static bool s_Built = false;
	if(!s_Built || str_comp(s_aLanguage, g_Config.m_ClLanguagefile) != 0)
	{
		str_copy(s_aLanguage, g_Config.m_ClLanguagefile, sizeof(s_aLanguage));
		for(int Index = 0; Index < QmMapVotes::MAP_BROWSER_CATEGORY_COUNT; ++Index)
		{
			const char *pKey = QmMapVotes::s_apMapBrowserCategoryKeys[Index];
			s_apNames[Index] = pKey;
			s_apNames[QmMapVotes::MAP_BROWSER_CATEGORY_COUNT + Index] = FavoriteMapCategoryDisplayName(pKey);
		}
		s_Built = true;
	}
	Count = 2 * QmMapVotes::MAP_BROWSER_CATEGORY_COUNT;
	return s_apNames;
}

static bool BrowserTextMayMatchDifficulty(const char *pSearch, const char *pExclude)
{
	size_t NameCount = 0;
	const char *const *ppNames = BrowserDifficultyCategoryNames(NameCount);
	return QmServerFilter::TextMayMatchDifficulty(pSearch, pExclude, ppNames, NameCount);
}

// Axiom 英文类别单独本地化，中文公告保留原文，避免「普通」被归并成「简单」。
static const char *MapDifficultyCategoryText(const CServerInfo &Server, const CQmMapDifficultyCatalog::SEntry &Entry)
{
	if(str_comp_nocase(Server.m_aCommunityId, "axiom") == 0)
	{
		const char *pKey = Entry.AxiomCategoryKey();
		return pKey != nullptr ? Localize(pKey, "Axiom map difficulty") : Entry.m_Category.c_str();
	}
	const char *pKey = QmMapVotes::MapBrowserCategoryKey(Entry.m_Category.c_str());
	if(pKey != nullptr)
		return FavoriteMapCategoryDisplayName(pKey);
	return Entry.m_Category.c_str();
}

// 独立难度列显示「类别 + 星级」（如「简单 ★★☆☆☆」）；
// 无目录条目返回空串，由调用方显示占位符。
static void FormatMapDifficultyText(const CServerInfo &Server, const CQmMapDifficultyCatalog::SEntry *pDifficulty, char *pOut, size_t OutSize)
{
	if(pOut == nullptr || OutSize == 0)
		return;
	pOut[0] = '\0';
	if(pDifficulty == nullptr)
		return;
	pDifficulty->CellLabel(MapDifficultyCategoryText(Server, *pDifficulty), pOut, OutSize);
}

// 浏览器名称列的区段短名：解析器输出「类别 - 区段」（如「简单 - CHN5 上海」），
// 名称列剥掉「类别 - 」前缀只留区段；类别信息由难度列恒定承担。
// 好友菜单沿用完整解析短名（既有测试钉住），不受影响。
static const char *BrowserSegmentDisplayName(const char *pParsedShortName, char *pBuffer, size_t BufferSize)
{
	if(const char *pSep = str_find(pParsedShortName, " - "))
	{
		const char *pSegment = str_skip_whitespaces_const(pSep + 3);
		if(pSegment[0] != '\0')
		{
			str_copy(pBuffer, pSegment, BufferSize);
			return pBuffer;
		}
	}
	return pParsedShortName;
}

static const char *MapCategoryHintFromServer(const CServerInfo *pServer)
{
	if(pServer == nullptr)
		return nullptr;
	const char *pCategory = QmMapVotes::MapBrowserCategoryKey(pServer->m_aName);
	return pCategory != nullptr ? pCategory : QmMapVotes::MapBrowserCategoryKey(pServer->m_aCommunityType);
}

// 文本搜索/排除在客户端扩展匹配：游戏类型、社区类型、难度类别与星级。
static int BrowserQuickSearchMatch(const CQmMapDifficultyCatalog &Catalog, const CServerInfo *pInfo, const char *pToken, bool Exact)
{
	if(pInfo == nullptr || pToken == nullptr || pToken[0] == '\0')
		return 0;
	QmServerFilter::STextToken Token;
	Token.m_Text.assign(pToken);
	Token.m_Exact = Exact;
	const char *pHint = MapCategoryHintFromServer(pInfo);
	const CQmMapDifficultyCatalog::SEntry *pDifficulty = Catalog.FindForServer(*pInfo, pHint);
	const char *pCategory = pDifficulty != nullptr ? pDifficulty->m_Category.c_str() : pHint;
	const char *pCategoryDisplay = nullptr;
	if(pDifficulty != nullptr)
		pCategoryDisplay = MapDifficultyCategoryText(*pInfo, *pDifficulty);
	else if(pHint != nullptr)
		pCategoryDisplay = FavoriteMapCategoryDisplayName(pHint);
	const int Stars = pDifficulty != nullptr ? pDifficulty->m_Stars : -1;
	const int Extra = QmServerFilter::MatchExtraFields(Token, pInfo->m_aGameType, pInfo->m_aCommunityType, pCategory, pCategoryDisplay, Stars);
	int QuickHit = 0;
	if(Extra & QmServerFilter::EXTRA_GAMETYPE)
		QuickHit |= IServerBrowser::QUICK_GAMETYPE;
	if(Extra & (QmServerFilter::EXTRA_CATEGORY | QmServerFilter::EXTRA_STARS))
		QuickHit |= IServerBrowser::QUICK_DIFFICULTY;
	return QuickHit;
}

static bool IsClanMembersCategory(const char *pCategory)
{
	return pCategory != nullptr && str_comp_nocase(pCategory, IFriends::CLAN_MEMBERS_CATEGORY) == 0;
}

static bool IsOfflineFriendsCategory(const char *pCategory)
{
	return pCategory != nullptr && str_comp_nocase(pCategory, IFriends::OFFLINE_CATEGORY) == 0;
}

static bool IsProtectedFriendsCategory(const char *pCategory)
{
	return QmFriendsCategoryIsPreset(pCategory);
}

static const char *LocalizeFriendsCategory(const char *pCategory)
{
	if(pCategory == nullptr || pCategory[0] == '\0')
		return "";
	if(str_comp_nocase(pCategory, IFriends::DEFAULT_CATEGORY) == 0)
		return Localize("Followed players");
	if(IsClanMembersCategory(pCategory))
		return Localize("Followed clans");
	if(IsOfflineFriendsCategory(pCategory))
		return Localize("Offline players");
	return pCategory;
}

static void FormatOfflineLastSeenLabel(char *pBuf, int BufSize, const char *pValue)
{
	char aLastSeen[128];
	str_format(aLastSeen, sizeof(aLastSeen), Localize("Last seen (DDStats): %s"), pValue);
	str_format(pBuf, BufSize, "%s · %s", Localize("Offline"), aLastSeen);
}

static const char *BrowserFriendLastSeenValue(const SQmFriendLastSeenEntry *pProfile)
{
	if(pProfile != nullptr)
	{
		if(!pProfile->m_Date.empty())
			return pProfile->m_Date.c_str();
		if(pProfile->m_Status == EQmFriendLastSeenStatus::LOADING)
			return Localize("Querying...");
		if(pProfile->m_Status == EQmFriendLastSeenStatus::ERROR)
			return Localize("Unavailable");
	}
	return Localize("No record");
}

static void RenderBrowserFriendLabel(CUi *pUi, const CUIRect &Rect, const char *pText, float FontSize)
{
	if(Rect.w <= 0.0f || Rect.h <= 0.0f)
		return;
	const ColorRGBA PreviousText = pUi->TextRender()->GetTextColor();
	const ColorRGBA PreviousOutline = pUi->TextRender()->GetTextOutlineColor();
	// 好友标签直接读取主题文字色，避免上层搜索框或旧菜单把白字残留下来。
	pUi->TextRender()->TextColor(BrowserTextColor().WithAlpha(PreviousText.a));
	pUi->TextRender()->TextOutlineColor(BrowserTextOutlineColor());
	SLabelProperties Props;
	Props.m_MaxWidth = Rect.w;
	Props.m_DisallowNewline = true;
	Props.m_EllipsisAtEnd = true;
	pUi->DoLabel(&Rect, pText, FontSize, TEXTALIGN_ML, Props);
	pUi->TextRender()->TextColor(PreviousText);
	pUi->TextRender()->TextOutlineColor(PreviousOutline);
}

// 沿圆角卡片边缘取点；距离按实际周长回绕，圆弧段用半径参数化，避免折角处颜色跳变。
struct SFriendRingSample
{
	vec2 m_Pos;
	vec2 m_Normal;
};

static SFriendRingSample FriendRingSample(const CUIRect &Rect, float Radius, float Distance)
{
	const float Width = std::max(0.0f, Rect.w);
	const float Height = std::max(0.0f, Rect.h);
	Radius = std::min(Radius, std::min(Width, Height) * 0.5f);
	const float StraightWidth = std::max(0.0f, Width - 2.0f * Radius);
	const float StraightHeight = std::max(0.0f, Height - 2.0f * Radius);
	const float ArcLength = pi * Radius * 0.5f;
	const float aLengths[] = {StraightWidth, ArcLength, StraightHeight, ArcLength, StraightWidth, ArcLength, StraightHeight, ArcLength};
	const float Perimeter = 2.0f * StraightWidth + 2.0f * StraightHeight + 4.0f * ArcLength;
	if(Perimeter <= 0.001f)
		return {{Rect.x, Rect.y}, {0.0f, -1.0f}};
	Distance = std::fmod(Distance, Perimeter);
	if(Distance < 0.0f)
		Distance += Perimeter;

	const float Left = Rect.x;
	const float Top = Rect.y;
	const float Right = Rect.x + Width;
	const float Bottom = Rect.y + Height;
	float Remaining = Distance;
	for(int Segment = 0; Segment < 8; ++Segment)
	{
		const float Length = aLengths[Segment];
		if(Length <= 0.0f)
			continue;
		if(Remaining > Length)
		{
			Remaining -= Length;
			continue;
		}
		const float T = Length > 0.0f ? Remaining / Length : 0.0f;
		switch(Segment)
		{
		case 0:
			return {{Left + Radius + T * StraightWidth, Top}, {0.0f, -1.0f}};
		case 1:
		{
			const float Angle = -pi * 0.5f + T * pi * 0.5f;
			return {{Right - Radius + std::cos(Angle) * Radius, Top + Radius + std::sin(Angle) * Radius}, {std::cos(Angle), std::sin(Angle)}};
		}
		case 2:
			return {{Right, Top + Radius + T * StraightHeight}, {1.0f, 0.0f}};
		case 3:
		{
			const float Angle = T * pi * 0.5f;
			return {{Right - Radius + std::cos(Angle) * Radius, Bottom - Radius + std::sin(Angle) * Radius}, {std::cos(Angle), std::sin(Angle)}};
		}
		case 4:
			return {{Right - Radius - T * StraightWidth, Bottom}, {0.0f, 1.0f}};
		case 5:
		{
			const float Angle = pi * 0.5f + T * pi * 0.5f;
			return {{Left + Radius + std::cos(Angle) * Radius, Bottom - Radius + std::sin(Angle) * Radius}, {std::cos(Angle), std::sin(Angle)}};
		}
		case 6:
			return {{Left, Bottom - Radius - T * StraightHeight}, {-1.0f, 0.0f}};
		default:
		{
			const float Angle = pi + T * pi * 0.5f;
			return {{Left + Radius + std::cos(Angle) * Radius, Top + Radius + std::sin(Angle) * Radius}, {std::cos(Angle), std::sin(Angle)}};
		}
		}
	}
	return {{Left, Top}, {0.0f, -1.0f}};
}

static ColorRGBA FriendRainbowColor(float Hue, float Wave, float Alpha)
{
	// 与无限钩标记共用 QmNeonRainbowColor：同一界面里的两处彩虹必须是同一套公式，
	// 否则色相、饱和度和高光会各自漂移成两种不同的"彩虹"。
	return QmNeonRainbowColor(Hue, Wave, Alpha);
}

// 把彩虹色环铺成七段 ANGULAR 渐变：数量固定为 7（SDF 上限）。
// 末段与首段色相衔接，绕一圈闭合，避免接缝。
static SQmColorGradient FriendRingGradient(float Flow)
{
	SQmColorGradient Gradient;
	Gradient.m_Type = EQmGradientType::ANGULAR;
	Gradient.m_Center = vec2(0.5f, 0.5f);
	Gradient.m_Direction = vec2(1.0f, 0.0f);
	Gradient.m_Range = 1.0f;
	constexpr int NUM = (int)IGraphics::ROUNDED_RECT_SDF_GRADIENT_MAX_COLORS;
	Gradient.m_NumColors = NUM;
	for(int i = 0; i < NUM; ++i)
	{
		// 逆时针绕行；色相整体偏移产生流动感。
		const float Position = 1.0f - static_cast<float>(i) / (NUM - 1);
		Gradient.m_aColors[i] = FriendRainbowColor(0.60f + Position + Flow, 0.5f, 1.0f);
	}
	return Gradient;
}

// 跟随中的好友用一条沿卡片的彩虹流光描边表示持续连接：颜色绕卡片渐变并缓慢流动，
// 高光带和呼吸光晕独立循环；停止跟随后随标签一起淡出。
static void DrawFriendFollowRing(CUi *pUi, const CUIRect &Rect, float Alpha, bool Animated)
{
	if(pUi == nullptr || Alpha <= 0.01f)
		return;
	// 几何必须与卡片本体完全一致：卡片的圆角是 FRIENDS_CARD_RADIUS，
	// 光环若另取半径或额外内缩，加宽卡片后两者会明显对不上。
	const float Radius = std::min(ui_token::server_browser::FRIENDS_CARD_RADIUS, std::min(Rect.w, Rect.h) * 0.5f);
	const CUIRect Ring = Rect;
	const float Perimeter = 2.0f * std::max(0.0f, Ring.w + Ring.h - 4.0f * Radius) + 2.0f * pi * Radius;
	if(Perimeter <= 16.0f)
		return;

	const float Now = Animated ? (float)((double)time_get() / (double)time_freq()) : 0.0f;
	const float Flow = Animated ? std::fmod(Now * 0.11f, 1.0f) : 0.0f;
	const float Breath = Animated ? 0.5f - 0.5f * std::cos(Now * 2.0f * pi / 3.2f) : 0.5f;

	// 有 SDF 时整圈交给片元着色器：角度渐变逐像素求值，圆角是解析圆弧，
	// 不再受几何分段影响。必须开 m_BorderOnly，否则渐变会把卡片内部整片染色。
	if(pUi->Graphics()->HasRoundedRectSdf())
	{
		const SQmColorGradient Gradient = FriendRingGradient(Flow);
		// 单次绘制一条很宽的环带，靠带宽内的幂次衰减本身形成连续渐变。
		// 叠多个窄环带会看到彼此的分界（"一层层"），只有一条连续衰减的带才是晕。
		// 光晕用形状外扩（m_ShapeExpand）而不是「矩形放大 + 半径加宽」：连续曲率下
		// 圆角的等距外扩不是半径加宽的同一条曲线，手动放大矩形会让光环四角与卡片
		// 错位（换档位/强度时尤其明显）。外扩走距离场偏移，任何曲线档位都同心。
		const auto EmitSdfGlow = [&](float Spread, float Falloff, float RingAlpha) {
			SRoundedSurfaceParams Params;
			Params.m_Radius = Radius;
			Params.m_ShapeExpand = Spread;
			Params.m_BorderWidth = Spread;
			Params.m_BorderUsesGradient = true;
			Params.m_BorderOnly = true;
			Params.m_BorderFalloff = Falloff;
			// 边框色的 alpha 决定整体强弱，渐变只提供色相。
			const ColorRGBA RingColor(1.0f, 1.0f, 1.0f, RingAlpha);
			DrawRoundedGradientSurface(pUi->Graphics(), Ring, Gradient, 1.0f, RingColor, Params);
		};
		// 外层：宽而柔的氤氲；内层：窄而实的彩带。两者同一套几何中心，
		// 宽度连续衔接，因此叠起来看不到分层。
		const float OuterSpread = 10.0f + Breath * 2.4f;
		EmitSdfGlow(OuterSpread, 2.4f, 0.30f * (0.70f + Breath * 0.45f) * Alpha);
		EmitSdfGlow(2.6f + Breath * 0.5f, 0.9f, 0.55f * (0.80f + Breath * 0.25f) * Alpha);
		// 最内侧的清晰彩虹描边：宽度固定，不做衰减。
		SRoundedSurfaceParams CoreParams;
		CoreParams.m_Radius = Radius;
		CoreParams.m_BorderWidth = 1.4f;
		CoreParams.m_BorderUsesGradient = true;
		CoreParams.m_BorderOnly = true;
		CoreParams.m_BorderFalloff = 0.0f;
		DrawRoundedGradientSurface(pUi->Graphics(), Ring, Gradient, 1.0f, ColorRGBA(1.0f, 1.0f, 1.0f, (0.92f + Breath * 0.08f) * Alpha), CoreParams);
		return;
	}

	// 采样按段长自适应，而不是按周长均分：卡片很宽，直边占掉绝大部分周长后，
	// 四个 90° 圆角只分到两三段，法线跨 30° 以上，圆角会被画成折线。
	// 直边按 12 单位一段，圆弧按固定角步长（≤8°）细分，圆角才是平滑弧。
	const float StraightWidth = std::max(0.0f, Ring.w - 2.0f * Radius);
	const float StraightHeight = std::max(0.0f, Ring.h - 2.0f * Radius);
	constexpr float StraightStep = 12.0f;
	constexpr float ArcStepRadians = 8.0f * pi / 180.0f;
	const int StraightWidthSegments = std::max(1, (int)std::ceil(StraightWidth / StraightStep));
	const int StraightHeightSegments = std::max(1, (int)std::ceil(StraightHeight / StraightStep));
	const int CornerSegments = std::max(2, (int)std::ceil((pi * 0.5f) / ArcStepRadians));
	const int TotalSegments = 2 * StraightWidthSegments + 2 * StraightHeightSegments + 4 * CornerSegments;

	std::vector<SFriendRingSample> vSamples;
	std::vector<ColorRGBA> vColors;
	vSamples.reserve(TotalSegments + 1);
	vColors.reserve(TotalSegments + 1);
	// 从左上圆角结束处开始，顺时针走一圈；首尾点重合，保证颜色无缝闭合。
	for(int i = 0; i <= TotalSegments; ++i)
	{
		const float Position = static_cast<float>(i) / TotalSegments;
		const float Distance = Position * Perimeter;
		vSamples.push_back(FriendRingSample(Ring, Radius, Distance));
		const float Wave = Animated ? 0.5f + 0.5f * std::sin(2.0f * pi * (Position * 2.0f - Now * 0.45f)) : 0.5f;
		vColors.push_back(FriendRainbowColor(0.60f + Position + Flow, Wave, 1.0f));
	}
	const int Segments = TotalSegments;

	pUi->Graphics()->TextureClear();
	pUi->Graphics()->QuadsBegin();
	// 光晕向外扩散形成霓虹辉光；外侧超出卡片的部分由滚动区裁剪兜底，
	// 卡片本身已随列表加宽，正常宽度下裁切量很小。
	const auto EmitGlow = [&](float InnerHalfWidth, float OuterHalfWidth, float InnerAlpha, float OuterAlpha) {
		for(int i = 0; i < Segments; ++i)
		{
			const auto &From = vSamples[i];
			const auto &To = vSamples[i + 1];
			const IGraphics::CColorVertex aVertices[] = {
				{0, vColors[i].WithAlpha(Alpha * InnerAlpha)},
				{1, vColors[i + 1].WithAlpha(Alpha * InnerAlpha)},
				{2, vColors[i].WithAlpha(Alpha * OuterAlpha)},
				{3, vColors[i + 1].WithAlpha(Alpha * OuterAlpha)}};
			pUi->Graphics()->SetColorVertex(aVertices, std::size(aVertices));
			const IGraphics::CFreeformItem Quad(
				From.m_Pos + From.m_Normal * InnerHalfWidth,
				To.m_Pos + To.m_Normal * InnerHalfWidth,
				From.m_Pos + From.m_Normal * OuterHalfWidth,
				To.m_Pos + To.m_Normal * OuterHalfWidth);
			pUi->Graphics()->QuadsDrawFreeform(&Quad, 1);
		}
	};

	// 外侧三层羽化光晕逐层收窄并提亮，内侧主环保持清晰的彩带。
	EmitGlow(0.75f, 9.0f + Breath * 2.2f, 0.24f * (0.72f + Breath * 0.45f), 0.0f);
	EmitGlow(0.65f, 5.0f + Breath * 1.0f, 0.40f * (0.75f + Breath * 0.35f), 0.0f);
	EmitGlow(0.55f, 2.4f + Breath * 0.5f, 0.60f * (0.80f + Breath * 0.25f), 0.0f);
	for(int i = 0; i < Segments; ++i)
	{
		const auto &From = vSamples[i];
		const auto &To = vSamples[i + 1];
		const float CoreAlpha = 0.92f + Breath * 0.08f;
		const IGraphics::CColorVertex aVertices[] = {
			{0, vColors[i].WithAlpha(Alpha * CoreAlpha)},
			{1, vColors[i + 1].WithAlpha(Alpha * CoreAlpha)},
			{2, vColors[i].WithAlpha(Alpha * CoreAlpha)},
			{3, vColors[i + 1].WithAlpha(Alpha * CoreAlpha)}};
		pUi->Graphics()->SetColorVertex(aVertices, std::size(aVertices));
		const IGraphics::CFreeformItem Quad(
			From.m_Pos - From.m_Normal * 0.9f,
			To.m_Pos - To.m_Normal * 0.9f,
			From.m_Pos + From.m_Normal * 0.9f,
			To.m_Pos + To.m_Normal * 0.9f);
		pUi->Graphics()->QuadsDrawFreeform(&Quad, 1);
	}
	pUi->Graphics()->SetColor(ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f));
	pUi->Graphics()->QuadsEnd();
}

static ColorRGBA PlayerBackgroundColor(bool Friend, bool Clan, bool Afk, bool InSelectedServer, bool Inside)
{
	const ColorRGBA FriendsColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClFriendsListFriendColor));
	const ColorRGBA ClanColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClFriendsListClanColor));
	const ColorRGBA NeutralColor = ColorRGBA(0.75f, 0.75f, 0.75f);
	const ColorRGBA COLORS[] = {FriendsColor, ClanColor, NeutralColor};
	static const ColorRGBA COLORS_AFK[] = {ColorRGBA(1.0f, 1.0f, 0.5f), ColorRGBA(1.0f, 0.98f, 0.65f), ColorRGBA(0.6f, 0.6f, 0.6f)};
	int i;
	if(Friend)
		i = 0;
	else if(Clan)
		i = 1;
	else
		i = 2;
	return (Afk ? COLORS_AFK[i] : COLORS[i]).WithAlpha(0.3f + (Inside ? 0.15f : 0.0f) + (InSelectedServer ? 0.12f : 0.0f));
}

// QmClient: 延迟列着色。估计延迟（无实测值）按地区匹配而非估计数值：
// 服务器与本机同地区即视为低延迟显示绿色——按地区分、不看 VPN 实测
// （估计延迟受代理/路由影响，同区也可能被高估成橙色）。
static ColorRGBA GetServerListPingColor(const CServerInfo *pInfo, int OwnLocation)
{
	if(pInfo->m_LatencyIsEstimated && pInfo->m_Location >= 0 && pInfo->m_Location == OwnLocation)
		return CRenderTools::GetPingTextColor(0);
	return CRenderTools::GetPingTextColor(pInfo->m_Latency);
}

void CMenus::OpenMapPreviewPopup(const CServerInfo *pItem)
{
	const auto *pDifficulty = m_MapDifficultyCatalog.FindForServer(*pItem, MapCategoryHintFromServer(pItem));
	char aDifficulty[128];
	FormatMapDifficultyText(*pItem, pDifficulty, aDifficulty, sizeof(aDifficulty));
	char aCaption[192];
	if(aDifficulty[0] != '\0')
		str_format(aCaption, sizeof(aCaption), "%s · %s · %d/%d", aDifficulty, pItem->m_aGameType, pItem->m_NumFilteredPlayers, ServerBrowser()->Max(*pItem));
	else
		str_format(aCaption, sizeof(aCaption), "%s · %d/%d", pItem->m_aGameType, pItem->m_NumFilteredPlayers, ServerBrowser()->Max(*pItem));

	CQmMapPreviewPanel::STarget Target;
	str_copy(Target.m_aMapName, pItem->m_aMap, sizeof(Target.m_aMapName));
	str_copy(Target.m_aCaption, aCaption, sizeof(Target.m_aCaption));
	// Axiom 没有公开地图下载 API：未进服时只读本地缓存，进服后再由客户端缓存。
	Target.m_AllowDownload = str_comp_nocase(pItem->m_aCommunityId, "axiom") != 0;
	m_MapPreviewPanel.Init(GameClient());
	m_MapPreviewPanel.Open(ui_widget::ControlContext(Ui()), &m_MapPreviewPopupContext, Target);
}

// 可见行索引按排序位记录，列表与状态卡共用。
static std::vector<int> s_vVisibleServerIndices;

void CMenus::RenderServerbrowserServerList(CUIRect View, bool &WasListboxItemActivated)
{
	static CListBox s_ListBox;
	static CQmBrowserHeaderGesture s_HeaderGesture;
	static int s_ReorderColIndex = -1;
	static int s_ReorderInsertSlot = -1;
	static float s_ReorderPressX = 0.0f;
	static int64_t s_LastHeaderTime = 0;
	static int s_LastHeaderRestartSeq = -1;
	static int s_LastListRestartSeq = -1;
	static uint64_t s_LastFilterSignature = 0;
	static bool s_WidthsChanged = false;
	// 行换位：按 m_ServerIndex 记账，与排序后的可见位置解耦。
	static CQmBrowserRowReflow s_RowReflow;
	static uint64_t s_RowReflowFrame = UINT64_MAX;
	static float s_RowReflowLastSec = 0.0f;
	static float s_RowReflowLastScrollY = -1.0f;
	// 社区图标入场按服务器行自己的可见周期计时；共享纹理状态会被其它列表/页签
	// 对同一图标的持续渲染占住，新滚入视口的行会跳过入场动画。
	static std::vector<SCountryFlagCellEntryState> s_vCommunityIconEntryStates;
	static std::vector<uint64_t> s_vCommunityIconEntryKeys;
	const bool HeaderInteractive = Ui()->Enabled() && !Ui()->RenderOnly() && !Ui()->PointerInputBlocked();
	bool ResetColumnWidths = false;
	// 上次保存的服务器地址只用于高亮，启动后保持顶部；用户选择和键盘导航再显式定位。
	s_ListBox.SuppressInitialSelectionScroll();
	// 主 TAB 切换时显式重放列表淡入（序号制）：间隙启发在浏览器里不可靠
	// （相邻页持续渲染），与设置页主题/语言列表同款。
	// 筛选条件（文本/复选框）变化同样重放：可见行可能整批换掉；
	// 排序变化不走这条（行换位弹簧负责，不重复闪一次整列）。
	uint64_t FilterSignature = QmListContentSignatureSeed();
	QmListContentSignatureAdd(FilterSignature, (uint64_t)g_Config.m_BrFilterFull);
	QmListContentSignatureAdd(FilterSignature, (uint64_t)g_Config.m_BrFilterEmpty);
	QmListContentSignatureAdd(FilterSignature, (uint64_t)g_Config.m_BrFilterSpectators);
	QmListContentSignatureAdd(FilterSignature, (uint64_t)g_Config.m_BrFilterFriends);
	QmListContentSignatureAdd(FilterSignature, (uint64_t)g_Config.m_BrFilterCountry);
	QmListContentSignatureAdd(FilterSignature, (uint64_t)(int64_t)g_Config.m_BrFilterCountryIndex);
	QmListContentSignatureAdd(FilterSignature, (uint64_t)g_Config.m_BrFilterPw);
	QmListContentSignatureAdd(FilterSignature, (uint64_t)g_Config.m_BrFilterGametypeStrict);
	QmListContentSignatureAdd(FilterSignature, (uint64_t)g_Config.m_BrFilterConnectingPlayers);
	QmListContentSignatureAdd(FilterSignature, (uint64_t)g_Config.m_BrFilterLogin);
	QmListContentSignatureAdd(FilterSignature, (uint64_t)g_Config.m_BrFilterUnfinishedMap);
	QmListContentSignatureAdd(FilterSignature, (uint64_t)g_Config.m_QmMapBrowserEmptyOnly);
	QmListContentSignatureAdd(FilterSignature, (uint64_t)g_Config.m_QmMapBrowserFavoriteOnly);
	QmListContentSignatureAdd(FilterSignature, (uint64_t)g_Config.m_QmMapBrowserStarMask);
	QmListContentSignatureAdd(FilterSignature, (uint64_t)g_Config.m_QmMapBrowserCategoryMask);
	QmListContentSignatureAdd(FilterSignature, (uint64_t)g_Config.m_QmMapBrowserStarExcludeMask);
	QmListContentSignatureAdd(FilterSignature, (uint64_t)g_Config.m_QmMapBrowserCategoryExcludeMask);
	QmListContentSignatureAdd(FilterSignature, (uint64_t)g_Config.m_QmMapBrowserFilterExcludeMask);
	QmListContentSignatureAddText(FilterSignature, g_Config.m_BrFilterString);
	QmListContentSignatureAddText(FilterSignature, g_Config.m_BrExcludeString);
	QmListContentSignatureAddText(FilterSignature, g_Config.m_BrFilterGametype);
	QmListContentSignatureAddText(FilterSignature, g_Config.m_BrFilterServerAddress);
	const bool FilterChanged = s_LastFilterSignature != FilterSignature;
	s_LastFilterSignature = FilterSignature;
	const bool ListEntryRestarted = s_LastListRestartSeq != m_BrowserPageChangeSeq || FilterChanged;
	if(ListEntryRestarted)
	{
		s_ListBox.RestartEntryAnimation();
		s_LastListRestartSeq = m_BrowserPageChangeSeq;
	}

	// 难度排序依赖客户端注入的目录（引擎侧没有星级/分数数据）。首次渲染列表时
	// 注入一次，并补偿启动期已持久化的难度排序——注入前的 Sort 只能拿到 -1。
	static bool s_DifficultySortKeyHookInstalled = false;
	if(!s_DifficultySortKeyHookInstalled)
	{
		s_DifficultySortKeyHookInstalled = true;
		auto *pServerBrowserImpl = dynamic_cast<CServerBrowser *>(ServerBrowser());
		if(pServerBrowserImpl != nullptr)
		{
			pServerBrowserImpl->m_MapDifficultySortKeyFunction = [this](const CServerInfo *pInfo) {
				const CQmMapDifficultyCatalog::SEntry *pEntry = pInfo != nullptr ? m_MapDifficultyCatalog.FindForServer(*pInfo, MapCategoryHintFromServer(pInfo)) : nullptr;
				SQmMapDifficultySortKey Key;
				if(pEntry != nullptr)
				{
					Key.m_Stars = pEntry->m_Stars;
					Key.m_Points = pEntry->m_Points;
				}
				return Key;
			};
			// 搜索/排除扩展匹配依赖难度目录，回调由引擎 Filter 在主线程同步调用。
			pServerBrowserImpl->m_QuickSearchMatchFunction = [this](const CServerInfo *pInfo, const char *pToken, bool Exact) {
				return BrowserQuickSearchMatch(m_MapDifficultyCatalog, pInfo, pToken, Exact);
			};
			pServerBrowserImpl->m_QuickExcludeMatchFunction = [this](const CServerInfo *pInfo, const char *pToken, bool Exact) {
				return BrowserQuickSearchMatch(m_MapDifficultyCatalog, pInfo, pToken, Exact) != 0;
			};
			if(g_Config.m_BrFilterString[0] || g_Config.m_BrExcludeString[0] || g_Config.m_BrFilterGametype[0])
				pServerBrowserImpl->RequestResort();
			if(ServerBrowser()->GetSortColumn() == IServerBrowser::SORT_DIFFICULTY)
				pServerBrowserImpl->RequestResort();
		}
	}

	CUIRect Headers;
	View.HSplitTop(ms_ListheaderHeight, &Headers, &View);
	// 胶囊行先开：表头列宽要按行让位收，而 RowReserveWidth 由 token 直接算，
	// 不依赖上一帧解析出的滚动条宽度；表头与行胶囊右缘因此同一条公式。
	s_ListBox.SetCapsuleRows(SERVER_LIST_TEXT_SIZE);
	const float BrowserScrollbarReserve = s_ListBox.RowReserveWidth();
	Headers.VSplitRight(BrowserScrollbarReserve, &Headers, nullptr);
	// 胶囊行统一外观：表格行的行距并进行高（滚动步进与 SkipItems 都按行高走，
	// 组件再叠一档行距会把跳过行补不回来），左右内退与行内内边距同源。
	// 表头跟着同一条内退，列标题、列内容与行胶囊才会落在同一个坐标系里。
	const float BrowserRowInsetX = ui_token::list::RowInsetX(SERVER_LIST_TEXT_SIZE);
	const float BrowserRowStep = ms_ListheaderHeight + ui_token::list::ROW_SPACING;
	Headers.VSplitLeft(BrowserRowInsetX, nullptr, &Headers);
	Headers.VSplitRight(BrowserRowInsetX, &Headers, nullptr);

	{
		CUIRect ResetBtn;
		Headers.VSplitLeft(ms_ListheaderHeight, &ResetBtn, &Headers);
		// 表头已经在胶囊内容区里，按钮直接用满这一整格：旧实现的 4 + 1
		// 双重内缩把 15 高表头压成 9×9，图标比旁边的收藏星还小。
		static CButtonContainer s_ResetColsButton;
		if(Ui()->DoButton_QmIcon(&s_ResetColsButton, EQmIcon::ARROW_ROTATE_RIGHT, FONT_ICON_ARROW_ROTATE_RIGHT, 0, &ResetBtn, BUTTONFLAG_LEFT))
		{
			ResetColumnWidths = true;
			s_HeaderGesture.End();
			s_ReorderColIndex = -1;
			s_ReorderInsertSlot = -1;
			s_WidthsChanged = false;
			g_Config.m_BrColWidthName = 120;
			g_Config.m_BrColWidthGametype = 68;
			g_Config.m_BrColWidthMap = 120;
			g_Config.m_BrColWidthDifficulty = 80;
			g_Config.m_BrColWidthFriends = 14;
			g_Config.m_BrColWidthPlayers = 40;
			g_Config.m_BrColWidthQmClients = 24;
			g_Config.m_BrColWidthPing = 30;
			g_Config.m_BrColOrder[0] = '\0';
			ConfigManager()->Save();
		}
		if(Ui()->HotItem() == &s_ResetColsButton)
			GameClient()->m_Tooltips.DoToolTip(&s_ResetColsButton, &ResetBtn, Localize("Reset column widths"));
	}

	struct SColumn
	{
		int m_Id;
		int m_Sort;
		const char *m_pCaption;
		int m_TextAlign;
		float m_Width;
		CUIRect m_Rect;
	};

	constexpr int COL_FLAG_LOCK = qm_browser_column::FLAG_LOCK;
	constexpr int COL_FLAG_FAV = qm_browser_column::FLAG_FAV;
	constexpr int COL_COMMUNITY = qm_browser_column::COMMUNITY;
	constexpr int COL_NAME = qm_browser_column::NAME;
	constexpr int COL_DIFFICULTY = qm_browser_column::DIFFICULTY;
	constexpr int COL_GAMETYPE = qm_browser_column::GAMETYPE;
	constexpr int COL_MAP = qm_browser_column::MAP;
	constexpr int COL_FRIENDS = qm_browser_column::FRIENDS;
	constexpr int COL_PLAYERS = qm_browser_column::PLAYERS;
	constexpr int COL_QM_CLIENTS = qm_browser_column::QM_CLIENTS;
	constexpr int COL_PING = qm_browser_column::PING;

	enum
	{
		UI_ELEM_LOCK_ICON = 0,
		UI_ELEM_FAVORITE_ICON,
		UI_ELEM_NAME_1,
		UI_ELEM_NAME_2,
		UI_ELEM_NAME_3,
		UI_ELEM_DIFFICULTY,
		UI_ELEM_GAMETYPE,
		UI_ELEM_MAP_1,
		UI_ELEM_MAP_2,
		UI_ELEM_MAP_3,
		UI_ELEM_FINISH_ICON,
		UI_ELEM_MAP_PREVIEW_ICON,
		UI_ELEM_PLAYERS,
		UI_ELEM_FRIEND_ICON,
		UI_ELEM_QM_CLIENTS,
		UI_ELEM_PING,
		UI_ELEM_KEY_ICON,
		NUM_UI_ELEMS,
	};

	constexpr float ClickableIconSpace = 20.0f;

	// 钉住列（锁/收藏图标）+ 内容列。内容列的**数组序 = 默认视觉序**；
	// 实际每帧按 br_col_order 重排进 s_aCols（地址稳定，供 hot item 使用）。
	// 内容列共享窗口宽度预算；拖动一列时只在其右侧重新分配空间。
	static const SColumn s_aBaseCols[] = {
		{COL_FLAG_LOCK, -1, "", TEXTALIGN_ML, 14.0f, {0}},
		{COL_FLAG_FAV, IServerBrowser::SORT_FAVORITES, "", TEXTALIGN_ML, ClickableIconSpace, {0}},
		{COL_COMMUNITY, -1, "", TEXTALIGN_ML, 28.0f, {0}},
		{COL_NAME, IServerBrowser::SORT_NAME, Localizable("Name"), TEXTALIGN_ML, 50.0f, {0}},
		{COL_MAP, IServerBrowser::SORT_MAP, Localizable("Map"), TEXTALIGN_ML, 120.0f, {0}},
		{COL_DIFFICULTY, IServerBrowser::SORT_DIFFICULTY, Localizable("Difficulty"), TEXTALIGN_ML, 80.0f, {0}},
		{COL_GAMETYPE, IServerBrowser::SORT_GAMETYPE, Localizable("Type"), TEXTALIGN_ML, 68.0f, {0}},
		{COL_FRIENDS, IServerBrowser::SORT_NUMFRIENDS, "", TEXTALIGN_ML, ClickableIconSpace, {0}},
		{COL_PLAYERS, IServerBrowser::SORT_NUMPLAYERS, Localizable("Players"), TEXTALIGN_MC, 60.0f, {0}},
		{COL_QM_CLIENTS, IServerBrowser::SORT_QM_CLIENTS, "梦", TEXTALIGN_MC, 24.0f, {0}},
		{COL_PING, IServerBrowser::SORT_PING, Localizable("Ping"), TEXTALIGN_MC, 30.0f, {0}},
	};

	// 每帧按配置顺序重排（地址稳定的静态工作数组，热项/激活项指针不悬空）。
	static SColumn s_aCols[std::size(s_aBaseCols)];
	static bool s_ColsInitialized = false;
	if(!s_ColsInitialized)
	{
		s_ColsInitialized = true;
		for(size_t i = 0; i < std::size(s_aBaseCols); i++)
			s_aCols[i] = s_aBaseCols[i];
	}

	constexpr int NumPinnedCols = 2; // 锁 / 收藏
	constexpr int NumContentCols = (int)std::size(s_aBaseCols) - NumPinnedCols;
	// 键名与 s_aBaseCols 内容列一一对应（base[NumPinnedCols + k]）。
	static constexpr const char *s_apContentColKeys[NumContentCols] = {"community", "name", "map", "difficulty", "gametype", "friends", "players", "qm", "ping"};
	// 内容列顺序：存 base 内容位（0..NumContentCols-1），每帧从 br_col_order
	// 解析（9 项开销可忽略）——重置按钮清空配置后自然回默认序，无需脏标记。
	static int s_aContentOrder[NumContentCols];
	auto ParseContentOrder = [&]() {
		int aOrder[NumContentCols];
		int Used = 0;
		bool aSeen[NumContentCols] = {};
		const char *pCursor = g_Config.m_BrColOrder;
		while(pCursor != nullptr && pCursor[0] != '\0' && Used < NumContentCols)
		{
			const char *pEnd = str_find(pCursor, ",");
			const int Len = pEnd != nullptr ? (int)(pEnd - pCursor) : str_length(pCursor);
			if(Len > 0)
			{
				for(int k = 0; k < NumContentCols; k++)
				{
					if(!aSeen[k] && str_length(s_apContentColKeys[k]) == Len && str_comp_nocase_num(pCursor, s_apContentColKeys[k], Len) == 0)
					{
						aSeen[k] = true;
						aOrder[Used++] = k;
						break;
					}
				}
			}
			pCursor = pEnd != nullptr ? pEnd + 1 : nullptr;
		}
		// 缺失/非法键按默认序补齐（空串/旧档位 = 完整默认序）。
		for(int k = 0; k < NumContentCols && Used < NumContentCols; k++)
			if(!aSeen[k])
				aOrder[Used++] = k;
		for(int i = 0; i < NumContentCols; i++)
			s_aContentOrder[i] = aOrder[i];
	};
	ParseContentOrder();

	auto SerializeContentOrder = [&]() {
		char aOrder[128];
		aOrder[0] = '\0';
		for(int i = 0; i < NumContentCols; i++)
		{
			if(i != 0)
				str_append(aOrder, ",", sizeof(aOrder));
			str_append(aOrder, s_apContentColKeys[s_aContentOrder[i]], sizeof(aOrder));
		}
		str_copy(g_Config.m_BrColOrder, aOrder, sizeof(g_Config.m_BrColOrder));
		ConfigManager()->Save();
	};

	{
		SColumn aOrdered[std::size(s_aBaseCols)];
		for(int i = 0; i < NumPinnedCols; i++)
			aOrdered[i] = s_aBaseCols[i];
		for(int i = 0; i < NumContentCols; i++)
			aOrdered[NumPinnedCols + i] = s_aBaseCols[NumPinnedCols + s_aContentOrder[i]];
		for(size_t i = 0; i < std::size(s_aBaseCols); i++)
			s_aCols[i] = aOrdered[i];
	}

	constexpr int NumCols = std::size(s_aCols);
	static std::array<SQmBrowserColumnSizing, NumCols> s_aResizeStart;
	std::array<float, NumCols> aContentWidths{};
	static std::array<SQmBrowserColumnSizing, NumCols> s_aLayoutById;
	static std::array<int, NumCols> s_aLayoutConfigById{};
	static float s_LayoutViewportWidth = -1.0f;
	static float s_ResizePressX = 0.0f;
	static float s_ResizeViewportWidth = 0.0f;
	bool MeasureColumnContent = false;

	auto GetColWidthConfig = [](int ColId) -> int * {
		switch(ColId)
		{
		case COL_NAME: return &g_Config.m_BrColWidthName;
		case COL_GAMETYPE: return &g_Config.m_BrColWidthGametype;
		case COL_MAP: return &g_Config.m_BrColWidthMap;
		case COL_DIFFICULTY: return &g_Config.m_BrColWidthDifficulty;
		case COL_FRIENDS: return &g_Config.m_BrColWidthFriends;
		case COL_PLAYERS: return &g_Config.m_BrColWidthPlayers;
		case COL_QM_CLIENTS: return &g_Config.m_BrColWidthQmClients;
		case COL_PING: return &g_Config.m_BrColWidthPing;
		default: return nullptr;
		}
	};

	auto GetColMinWidth = [](int ColId) {
		return qm_browser_column::MinWidth((qm_browser_column::EId)ColId);
	};
	auto GetColMaxWidth = [](int ColId) {
		return qm_browser_column::MaxWidth((qm_browser_column::EId)ColId);
	};

	// 输入归属或页面失效后取消旧按压；只释放自己的控件，不清掉弹窗的 active item。
	const int ResizeColumn = s_HeaderGesture.ResizeColumn();
	const void *pResizeId = ResizeColumn >= 0 ? &s_aCols[ResizeColumn].m_Width : nullptr;
	const int64_t HeaderNow = time_get();
	// 渲染会被空闲节流和异步提交跳过，循环帧号差不能代表两次菜单渲染的间隔。
	// 只有真正长时间没有回到本页（例如菜单关闭或主线程卡死）才放弃旧按压。
	const bool HeaderStale = s_LastHeaderTime != 0 && HeaderNow - s_LastHeaderTime > 2 * time_freq();
	SQmBrowserHeaderGestureState HeaderState;
	HeaderState.m_Interactive = HeaderInteractive;
	HeaderState.m_RestartChanged = s_LastHeaderRestartSeq != m_BrowserPageChangeSeq;
	HeaderState.m_Stale = HeaderStale;
	HeaderState.m_ResizeActive = ResizeColumn >= 0;
	HeaderState.m_ActiveItemOwned = ResizeColumn >= 0 && Ui()->IsActiveItem(pResizeId);
	HeaderState.m_ViewportChanged = ResizeColumn >= 0 && s_ResizeViewportWidth != Headers.w;
	if(QmBrowserHeaderGestureShouldEnd(HeaderState))
	{
		if(pResizeId != nullptr && Ui()->IsActiveItem(pResizeId))
			Ui()->SetActiveItem(nullptr);
		s_HeaderGesture.End();
		s_ReorderColIndex = -1;
		s_ReorderInsertSlot = -1;
	}
	s_LastHeaderTime = HeaderNow;
	s_LastHeaderRestartSeq = m_BrowserPageChangeSeq;

	// 可用宽度包含所有列与间隙；窗口过窄时仅裁剪文字，字号保持不变。
	Headers.w = std::max(0.0f, Headers.w);
	const float ColGap = std::min(2.0f, Headers.w / (NumCols - 1));
	const float ColumnBudget = std::max(0.0f, Headers.w - ColGap * (NumCols - 1));
	std::array<SQmBrowserColumnSizing, NumCols> aSizing;
	bool ConfigChanged = false;
	for(int i = 0; i < NumCols; ++i)
	{
		const SColumn &Col = s_aCols[i];
		const int *pConfig = GetColWidthConfig(Col.m_Id);
		const float MinWidth = pConfig != nullptr ? GetColMinWidth(Col.m_Id) : Col.m_Width;
		const float MaxWidth = pConfig != nullptr ? GetColMaxWidth(Col.m_Id) : Col.m_Width;
		const float Width = pConfig != nullptr ? std::clamp((float)*pConfig, MinWidth, MaxWidth) : Col.m_Width;
		aSizing[i] = {Width, MinWidth, MaxWidth, Width};
		ConfigChanged |= pConfig != nullptr && s_aLayoutConfigById[Col.m_Id] != *pConfig;
	}
	// 配置命令覆盖用户旧拖动，不能再用按下快照把新值写回去。
	if(ConfigChanged && s_HeaderGesture.ResizeColumn() >= 0)
	{
		if(Ui()->IsActiveItem(pResizeId))
			Ui()->SetActiveItem(nullptr);
		s_HeaderGesture.End();
	}
	if(ResetColumnWidths || ConfigChanged || s_LayoutViewportWidth != Headers.w)
		aSizing = QmBrowserFitColumns(aSizing, ColumnBudget);
	else
		for(int i = 0; i < NumCols; ++i)
			aSizing[i] = s_aLayoutById[s_aCols[i].m_Id];
	// 松开帧只负责收尾，不再按当前鼠标位置补一次位移；否则菜单关闭后快速
	// 重开、按压已失效但 active item 尚未清理时，会把指针跳变写进列宽。
	if(HeaderInteractive && s_HeaderGesture.ResizeColumn() >= 0 && Ui()->CheckActiveItem(pResizeId) && Ui()->MouseButton(0))
	{
		aSizing = QmBrowserResizeColumns(s_aResizeStart, s_HeaderGesture.ResizeColumn(), Ui()->MouseX() - s_ResizePressX);
		// 所有受影响的列一起保存；取整只影响存档，当前拖动继续使用按下时的浮点快照。
		for(int i = 0; i < NumCols; ++i)
		{
			int *pConfig = GetColWidthConfig(s_aCols[i].m_Id);
			if(pConfig == nullptr)
				continue;
			const int Width = std::clamp((int)(aSizing[i].m_Width + 0.5f), (int)GetColMinWidth(s_aCols[i].m_Id), (int)GetColMaxWidth(s_aCols[i].m_Id));
			s_WidthsChanged |= *pConfig != Width;
			*pConfig = Width;
		}
	}
	// 保留精确显示宽度；松手后不因整数存档重新分配，内容测量也只影响本次按压。
	s_LayoutViewportWidth = Headers.w;
	float ColumnX = Headers.x;
	for(int i = 0; i < NumCols; ++i)
	{
		const int Id = s_aCols[i].m_Id;
		s_aLayoutById[Id] = aSizing[i];
		const int *pConfig = GetColWidthConfig(Id);
		s_aLayoutConfigById[Id] = pConfig != nullptr ? *pConfig : 0;
		s_aCols[i].m_Width = aSizing[i].m_Width;
		s_aCols[i].m_Rect = {ColumnX, Headers.y, aSizing[i].m_Width, Headers.h};
		ColumnX += aSizing[i].m_Width + ColGap;
	}
	const CUIRect ListView = View;

	struct SResizeHandle
	{
		CUIRect m_Rect;
		int m_ColIndex;
	};
	static std::vector<SResizeHandle> s_vResizeHandles;
	s_vResizeHandles.clear();

	Ui()->ClipEnable(&Headers);

	// 每个可调宽列的右缘提供同一条可见分隔线和命中区；图标列保持固定宽度。
	for(int i = NumPinnedCols; i + 1 < NumCols; i++)
	{
		const SColumn &Col = s_aCols[i];
		if(GetColWidthConfig(Col.m_Id) == nullptr)
			continue;
		bool CanResize = false;
		for(int Right = i + 1; Right < NumCols; ++Right)
			CanResize |= (aSizing[i].m_Width < aSizing[i].m_MaxWidth && aSizing[Right].m_Width > aSizing[Right].m_MinWidth) ||
				     (aSizing[i].m_Width > aSizing[i].m_MinWidth && aSizing[Right].m_Width < aSizing[Right].m_MaxWidth);
		if(!CanResize)
			continue;
		CUIRect Gap{Col.m_Rect.x + Col.m_Rect.w + ColGap * 0.5f - 4.0f, Col.m_Rect.y, 8.0f, Col.m_Rect.h};
		s_vResizeHandles.push_back({Gap, i});
	}

	int HoveredHandle = -1;
	float HoverDistance = std::numeric_limits<float>::max();
	for(int Index = 0; Index < (int)s_vResizeHandles.size(); ++Index)
	{
		const SResizeHandle &Handle = s_vResizeHandles[Index];
		const SColumn &Col = s_aCols[Handle.m_ColIndex];
		if(Col.m_Rect.w < 6.0f || !Ui()->MouseHovered(&Handle.m_Rect))
			continue;
		const float Distance = std::abs(Ui()->MouseX() - (Handle.m_Rect.x + Handle.m_Rect.w * 0.5f));
		if(Distance < HoverDistance)
		{
			HoverDistance = Distance;
			HoveredHandle = Index;
		}
	}

	if(HeaderInteractive && Ui()->MouseButtonClicked(0) && Ui()->ActiveItem() == nullptr)
	{
		int HeaderColumn = -1;
		for(int Index = NumPinnedCols; Index < NumCols; ++Index)
			if(Ui()->MouseHovered(&s_aCols[Index].m_Rect))
				HeaderColumn = Index;
		const int ResizeIndex = HoveredHandle >= 0 ? s_vResizeHandles[HoveredHandle].m_ColIndex : -1;
		s_HeaderGesture.Begin(HeaderColumn, ResizeIndex);
		if(ResizeIndex >= 0)
		{
			s_aResizeStart = aSizing;
			s_ResizePressX = Ui()->MouseX();
			s_ResizeViewportWidth = Headers.w;
			MeasureColumnContent = true;
			for(const auto &Col : s_aCols)
			{
				const char *pCaption = Col.m_Id == COL_QM_CLIENTS ? Col.m_pCaption : Localize(Col.m_pCaption);
				aContentWidths[Col.m_Id] = Col.m_Id == COL_FRIENDS ? 14.0f : TextRender()->TextWidth(Headers.h * CUi::ms_FontmodHeight, pCaption) + 10.0f;
			}
			Ui()->SetActiveItem(&s_aCols[ResizeIndex].m_Width);
		}
	}

	const int SortColumn = ServerBrowser()->GetSortColumn();
	const int SortOrder = ServerBrowser()->GetSortOrder();
	const bool PlayersOrPing = (SortColumn == IServerBrowser::SORT_NUMPLAYERS || SortColumn == IServerBrowser::SORT_PING);

	// 表头拖拽换列：按住内容列表头横移超过阈值进入换列（竖线指示落点），
	// 松开提交并持久化 br_col_order；未超过阈值的按压仍走普通的点击排序。
	constexpr float ReorderActivateDistance = 6.0f;

	auto ContentSlotFromMouseX = [&](float MouseXPos) {
		int Slot = 0;
		for(int i = NumPinnedCols; i < NumCols; i++)
		{
			if(i == s_ReorderColIndex)
				continue;
			if(MouseXPos > s_aCols[i].m_Rect.x + s_aCols[i].m_Rect.w * 0.5f)
				Slot++;
		}
		return Slot;
	};
	if(s_ReorderColIndex >= 0)
	{
		if(Ui()->MouseButton(0))
		{
			s_ReorderInsertSlot = ContentSlotFromMouseX(Ui()->MouseX());
			if(std::abs(Ui()->MouseX() - s_ReorderPressX) > ReorderActivateDistance)
				s_HeaderGesture.MarkReorderDrag();
		}
		else
		{
			if(s_HeaderGesture.ReorderDragged())
			{
				// 从当前顺序中摘除被拖列，插入落点槽位并持久化。
				const int Pos = s_ReorderColIndex - NumPinnedCols;
				int aNew[NumContentCols];
				int Out = 0;
				for(int i = 0; i < NumContentCols; i++)
					if(i != Pos)
						aNew[Out++] = s_aContentOrder[i];
				const int Slot = std::clamp(s_ReorderInsertSlot, 0, NumContentCols - 1);
				for(int i = NumContentCols - 1; i > Slot; i--)
					aNew[i] = aNew[i - 1];
				aNew[Slot] = s_aContentOrder[Pos];
				for(int i = 0; i < NumContentCols; i++)
					s_aContentOrder[i] = aNew[i];
				SerializeContentOrder();
			}
			s_ReorderColIndex = -1;
			s_ReorderInsertSlot = -1;
		}
	}

	// do headers
	int HeaderIndex = 0;
	for(const auto &Col : s_aCols)
	{
		// 拖拽换列的按压起点：内容列 + 无其他拖拽进行中。点击（未超阈值）
		// 不受影响，DoButton_GridHeader 正常返回；真正拖过的按压在下面抑制排序。
		if(s_ReorderColIndex < 0 && s_HeaderGesture.ReorderColumn() == HeaderIndex && Ui()->MouseButtonClicked(0))
		{
			s_ReorderColIndex = HeaderIndex;
			s_ReorderPressX = Ui()->MouseX();
			s_ReorderInsertSlot = ContentSlotFromMouseX(Ui()->MouseX());
		}

		Ui()->ClipEnable(&Col.m_Rect);
		int Checked = SortColumn == Col.m_Sort;
		if(PlayersOrPing && SortOrder == 2 && (Col.m_Sort == IServerBrowser::SORT_NUMPLAYERS || Col.m_Sort == IServerBrowser::SORT_PING))
			Checked = 2;

		const char *pCaption = Col.m_Id == COL_QM_CLIENTS ? Col.m_pCaption : Localize(Col.m_pCaption);
		const bool BlockHeaderButton = s_HeaderGesture.ResizeColumn() >= 0 || (HoveredHandle >= 0 && s_HeaderGesture.ReorderColumn() < 0);
		// 地图列头右侧留出收藏筛选按钮：表头点击排序的命中要避开它。
		CUIRect HeaderButtonRect = Col.m_Rect;
		CUIRect HeaderFavoriteRect{};
		const bool HasHeaderFavorite = Col.m_Id == COL_MAP && Col.m_Rect.w >= 44.0f && Col.m_Rect.h >= 14.0f;
		if(HasHeaderFavorite)
		{
			const float FavoriteSize = std::min(18.0f, Col.m_Rect.h);
			Col.m_Rect.VSplitRight(FavoriteSize + 2.0f, &HeaderButtonRect, &HeaderFavoriteRect);
			HeaderFavoriteRect.VMargin((HeaderFavoriteRect.h - FavoriteSize) * 0.5f, &HeaderFavoriteRect);
		}
		if(BlockHeaderButton)
			Ui()->BeginBackgroundRender(true);
		const bool HeaderClicked = DoButton_GridHeader(&Col.m_Id, pCaption, Checked, &HeaderButtonRect, SortOrder != 0, Col.m_TextAlign, QmBrowserTableLabelProperties(HeaderButtonRect.w));
		if(BlockHeaderButton)
			Ui()->EndBackgroundRender(true);
		if(HeaderClicked)
		{
			// 这次按压演变成了拖拽换列：吞掉点击，不触发排序。
			if(Col.m_Sort != -1 && s_HeaderGesture.AllowsSort())
			{
				const int NewOrder = SortColumn == Col.m_Sort ? (SortOrder + 1) % (PlayersOrPing ? 3 : 2) : 0;
				ServerBrowser()->SetSort(Col.m_Sort, NewOrder);
			}
		}
		HeaderIndex++;

		if(Col.m_Id == COL_FRIENDS)
		{
			GameClient()->m_Tooltips.DoToolTip(&Col.m_Id, &Col.m_Rect, Localize("Sort by number of friends"));
			TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
			TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT | ETextRenderFlags::TEXT_RENDER_FLAG_NO_OVERSIZE);
			Ui()->DoLabel_QmIcon(&Col.m_Rect, EQmIcon::HEART, FONT_ICON_HEART, 14.0f, TEXTALIGN_MC);
			TextRender()->SetRenderFlags(0);
			TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
		}
		else if(Col.m_Id == COL_FLAG_FAV)
		{
			GameClient()->m_Tooltips.DoToolTip(&Col.m_Id, &Col.m_Rect, Localize("Sort by favorites"));
			TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
			TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT | ETextRenderFlags::TEXT_RENDER_FLAG_NO_OVERSIZE);
			Ui()->DoLabel_QmIcon(&Col.m_Rect, EQmIcon::STAR, FONT_ICON_STAR, 14.0f, TEXTALIGN_MC);
			TextRender()->SetRenderFlags(0);
			TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
		}
		else if(Col.m_Id == COL_QM_CLIENTS)
		{
			GameClient()->m_Tooltips.DoToolTip(&Col.m_Id, &Col.m_Rect, Localize("Sort by number of QmClient players"));
		}
		// 调宽/换列手势只屏蔽表头排序，不应让悬浮热区把收藏按钮整颗隐藏。
		if(HasHeaderFavorite)
		{
			static CButtonContainer s_HeaderFavoriteButton;
			bool FavoriteOnly = g_Config.m_QmMapBrowserFavoriteOnly != 0;
			const bool FavoriteMorph = g_Config.m_QmUiFavoriteIconFilled != 0;
			const ColorRGBA PreviousFavoriteColor = TextRender()->GetTextColor();
			if(!FavoriteOnly)
				TextRender()->TextColor(PreviousFavoriteColor.WithMultipliedAlpha(0.62f));
			const CQmIconSemanticColorScope FavoriteIconColorScope(!FavoriteOnly);
			const CQmFavoriteStarFillScope FavoriteFillScope(FavoriteOnly);
			ui_widget::SIconSwapBinding FavoriteBinding;
			ui_widget::SIconButtonIconDraw FavoriteDraw;
			if(FavoriteMorph)
			{
				IUiContext FavoriteCtx = ui_widget::ControlContext(Ui());
				FavoriteBinding = ui_widget::ResolveIconSwapBinding(
					FavoriteCtx, EQmIconSwapPair::STAR_FAVORITE,
					EQmIcon::STAR, FontIcons::FONT_ICON_STAR,
					EQmIcon::STAR, FontIcons::FONT_ICON_STAR,
					FavoriteOnly ? 1.0f : 0.0f, str_quickhash("browser-map-header-favorite-star"), &s_HeaderFavoriteButton, 0.26f, true);
				FavoriteDraw = {&ui_widget::DrawIconSwapBinding, &FavoriteBinding};
			}
			const bool FavoriteClicked = Ui()->DoButton_QmIcon(&s_HeaderFavoriteButton,
							     FavoriteMorph ? EQmIcon::COUNT : EQmIcon::STAR,
							     FavoriteMorph ? nullptr : FONT_ICON_STAR,
							     FavoriteOnly ? 1 : 0, &HeaderFavoriteRect, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, true,
							     std::nullopt, true, FavoriteMorph ? &FavoriteDraw : nullptr) != 0;
			TextRender()->TextColor(PreviousFavoriteColor);
			GameClient()->m_Tooltips.DoToolTip(&s_HeaderFavoriteButton, &HeaderFavoriteRect, Localize("Only show favorite maps"));
			if(FavoriteClicked)
			{
				g_Config.m_QmMapBrowserFavoriteOnly = FavoriteOnly ? 0 : 1;
				Client()->ServerBrowserUpdate();
			}
		}
		Ui()->ClipDisable();
	}

	// 换列落点指示：亮色竖线标出松开后的插入边界；虚影标题跟随鼠标，
	// 明示正在拖的是哪一列。
	if(s_ReorderColIndex >= 0 && s_HeaderGesture.ReorderDragged())
	{
		float LineX = s_aCols[NumCols - 1].m_Rect.x + s_aCols[NumCols - 1].m_Rect.w + 1.0f;
		int Seen = 0;
		for(int i = NumPinnedCols; i < NumCols; i++)
		{
			if(i == s_ReorderColIndex)
				continue;
			if(Seen == s_ReorderInsertSlot)
			{
				LineX = s_aCols[i].m_Rect.x - 1.0f;
				break;
			}
			Seen++;
		}
		CUIRect Indicator{LineX - 1.0f, Headers.y, 3.0f, Headers.h};
		Indicator.Draw(BrowserOpacityColor(ColorRGBA(1.0f, 0.85f, 0.35f, 0.9f)), IGraphics::CORNER_NONE, 0.0f);

		Ui()->ClipDisable();
		const SColumn &DragCol = s_aCols[s_ReorderColIndex];
		const char *pDragCaption = DragCol.m_Id == COL_QM_CLIENTS ? DragCol.m_pCaption : Localize(DragCol.m_pCaption);
		const float GhostFontSize = Headers.h * CUi::ms_FontmodHeight;
		const float GhostTextWidth = TextRender()->TextWidth(GhostFontSize, pDragCaption, -1, -1.0f);
		const float ScreenW = Ui()->Screen()->w;
		const float GhostX = std::clamp(Ui()->MouseX() + 12.0f, 4.0f, std::max(4.0f, ScreenW - GhostTextWidth - 34.0f));
		CUIRect Ghost{GhostX, Ui()->MouseY() - Headers.h * 0.5f - 3.0f, GhostTextWidth + 22.0f, Headers.h + 6.0f};
		Ghost.Draw(BrowserOpacityColor(ColorRGBA(0.09f, 0.11f, 0.15f, 0.94f)), IGraphics::CORNER_ALL, 5.0f);
		Ghost.VMargin(11.0f, &Ghost);
		TextRender()->TextColor(BrowserOpacityColor(ColorRGBA(0.95f, 0.96f, 0.98f, 1.0f)));
		Ui()->DoLabel(&Ghost, pDragCaption, GhostFontSize, TEXTALIGN_ML);
		TextRender()->TextColor(BrowserTextColor());
		Ui()->ClipEnable(&Headers);
	}

	const bool Resizing = s_HeaderGesture.ResizeColumn() >= 0;
	const bool ResizeHover = HoveredHandle >= 0 && s_HeaderGesture.ReorderColumn() < 0 && Ui()->ActiveItem() == nullptr;
	m_BrowserColumnResizeCursor = HeaderInteractive && (Resizing || ResizeHover);
	if(ResizeHover)
		Ui()->SetHotItem(&s_aCols[s_vResizeHandles[HoveredHandle].m_ColIndex].m_Width);

	if(HeaderInteractive && !Ui()->MouseButton(0))
	{
		if(Resizing && Ui()->IsActiveItem(&s_aCols[s_HeaderGesture.ResizeColumn()].m_Width))
			Ui()->SetActiveItem(nullptr);
		// 所有表头消费完松开帧后再结束，调宽和换列都不会误触排序。
		s_HeaderGesture.End();
		if(s_WidthsChanged)
		{
			ConfigManager()->Save();
			s_WidthsChanged = false;
		}
	}

	for(const auto &Handle : s_vResizeHandles)
	{
		const int ColIdx = Handle.m_ColIndex;
		bool Hovered = ResizeHover && s_vResizeHandles[HoveredHandle].m_ColIndex == ColIdx;
		bool Dragging = s_HeaderGesture.ResizeColumn() == ColIdx;

		float LineX = Handle.m_Rect.x + Handle.m_Rect.w * 0.5f;

		float Alpha = 0.15f;
		float LineW = 1.0f;
		if(Hovered)
		{
			Alpha = 0.5f;
			LineW = 2.0f;
		}
		if(Dragging)
		{
			Alpha = 1.0f;
			LineW = 2.0f;
		}

		CUIRect Line;
		Line.x = LineX - LineW * 0.5f;
		Line.y = s_aCols[ColIdx].m_Rect.y;
		Line.w = LineW;
		Line.h = s_aCols[ColIdx].m_Rect.h;
		Line.Draw(BrowserOpacityColor(ColorRGBA(1.0f, 1.0f, 1.0f, Alpha)), IGraphics::CORNER_NONE, 0.0f);
	}

	Ui()->ClipDisable();

	const int64_t Now = time_get();
	const bool NeedDifficultyForList = g_Config.m_QmMapBrowserStarMask || g_Config.m_QmMapBrowserCategoryMask ||
					   g_Config.m_QmMapBrowserStarExcludeMask || g_Config.m_QmMapBrowserCategoryExcludeMask ||
					   BrowserTextMayMatchDifficulty(g_Config.m_BrFilterString, g_Config.m_BrExcludeString) ||
					   ServerBrowser()->GetSortColumn() == IServerBrowser::SORT_DIFFICULTY;
	bool CheckedRatings = Ui()->RenderOnly();
	auto CheckRatings = [&](const CServerInfo &Server) {
		if(!CheckedRatings && str_comp(Server.m_aCommunityId, IServerBrowser::COMMUNITY_DDNET) == 0)
		{
			m_MapDifficultyCatalog.RequestDdnetRatings(*Http(), Now);
			CheckedRatings = true;
		}
	};
	auto RequestDifficulty = [&](const CServerInfo &Server) {
		if(!Ui()->RenderOnly())
		{
			m_MapDifficultyCatalog.RequestDdnetDifficulty(Server, *Http(), Now);
			m_MapDifficultyCatalog.RequestAxiomDifficulty(Server, *Http(), GameClient()->m_QmAxiomScores.OpenApiBudget(), g_Config.m_QmAxiomApiKey, Now);
		}
	};
	static uint64_t s_VisibleSortedRevision = ~0ull;
	static uint64_t s_VisibleCatalogRevision = ~0ull;
	static std::set<std::string> s_VisibleFavoriteMaps;
	static int s_VisibleSortedCount = -1;
	static int s_VisibleStarMask = -1;
	static int s_VisibleCategoryMask = -1;
	static int s_VisibleFavoriteOnly = -1;
	static int s_VisibleEmptyOnly = -1;
	static uint64_t s_VisibleFilterState = ~0ull;
	static int64_t s_VisibleRequestScanTime = 0;

	const uint64_t VisibleRevision = ServerBrowser()->FriendListRevision();
	const uint64_t CatalogRevision = m_MapDifficultyCatalog.Revision();
	// 难度目录补查完成后，文本搜索里若含类别/星级 token，需要让引擎 Filter 重跑一次。
	static uint64_t s_SearchHookCatalogRevision = ~0ull;
	if(s_SearchHookCatalogRevision != CatalogRevision)
	{
		s_SearchHookCatalogRevision = CatalogRevision;
		if(BrowserTextMayMatchDifficulty(g_Config.m_BrFilterString, g_Config.m_BrExcludeString))
		{
			if(auto *pServerBrowserImpl = dynamic_cast<CServerBrowser *>(ServerBrowser()))
				pServerBrowserImpl->RequestResort();
		}
	}
	const bool FavoriteOnly = g_Config.m_QmMapBrowserFavoriteOnly != 0;
	const std::set<std::string> &FavoriteMaps = GameClient()->m_QmMapLibrary.GetFavoriteMaps();
	const int VisibleSortedCount = ServerBrowser()->NumSortedServers();
	const bool StaleRevision = s_VisibleSortedRevision != VisibleRevision;
	const bool StaleCatalog = s_VisibleCatalogRevision != CatalogRevision;
	// 收藏只在“只看收藏”打开时参与可见性；关闭时不比较集合，避免每帧遍历收藏表。
	const bool StaleFavorites = FavoriteOnly && s_VisibleFavoriteMaps != FavoriteMaps;
	const bool StaleCount = s_VisibleSortedCount != VisibleSortedCount;
	const bool StaleStarMask = s_VisibleStarMask != g_Config.m_QmMapBrowserStarMask;
	const bool StaleCategoryMask = s_VisibleCategoryMask != g_Config.m_QmMapBrowserCategoryMask;
	const bool StaleFavoriteOnly = s_VisibleFavoriteOnly != g_Config.m_QmMapBrowserFavoriteOnly;
	const bool StaleEmptyOnly = s_VisibleEmptyOnly != g_Config.m_QmMapBrowserEmptyOnly;
	// 排除掩码与布尔筛选包含态常驻在客户端二次过滤里；任一变化都要重建可见索引。
	uint64_t ClientFilterState = QmListContentSignatureSeed();
	QmListContentSignatureAdd(ClientFilterState, (uint64_t)g_Config.m_QmMapBrowserStarExcludeMask);
	QmListContentSignatureAdd(ClientFilterState, (uint64_t)g_Config.m_QmMapBrowserCategoryExcludeMask);
	QmListContentSignatureAdd(ClientFilterState, (uint64_t)g_Config.m_QmMapBrowserFilterExcludeMask);
	QmListContentSignatureAdd(ClientFilterState, (uint64_t)g_Config.m_BrFilterEmpty);
	QmListContentSignatureAdd(ClientFilterState, (uint64_t)g_Config.m_BrFilterFull);
	QmListContentSignatureAdd(ClientFilterState, (uint64_t)g_Config.m_BrFilterFriends);
	QmListContentSignatureAdd(ClientFilterState, (uint64_t)g_Config.m_BrFilterPw);
	QmListContentSignatureAdd(ClientFilterState, (uint64_t)g_Config.m_BrFilterLogin);
	QmListContentSignatureAdd(ClientFilterState, (uint64_t)g_Config.m_BrFilterUnfinishedMap);
	const bool StaleClientFilter = s_VisibleFilterState != ClientFilterState;
	const bool RebuildVisible = StaleRevision || StaleCatalog || StaleFavorites || StaleCount || StaleStarMask ||
				    StaleCategoryMask || StaleFavoriteOnly || StaleEmptyOnly || StaleClientFilter;
	// DDNet 和 Axiom 的失败请求需要再次触发补查；目录未变时仍按秒级
	// 节奏补查，但不再顺带重建可见索引。
	const bool RequestScan = RebuildVisible || (NeedDifficultyForList && Now - s_VisibleRequestScanTime >= time_freq());
	if(RequestScan)
	{
		// 引擎侧难度文本回调依赖目录；目录冷启动时搜索可能先把所有服务器过滤掉，
		// 此时 sorted list 为空，必须从完整列表发起补查，否则目录永远不更新。
		if(VisibleSortedCount == 0 && NeedDifficultyForList && !Ui()->RenderOnly())
		{
			for(int ServerIndex = 0; ServerIndex < ServerBrowser()->NumServers(); ++ServerIndex)
			{
				const CServerInfo *pServer = ServerBrowser()->Get(ServerIndex);
				if(pServer == nullptr)
					continue;
				CheckRatings(*pServer);
				if(m_MapDifficultyCatalog.FindForServer(*pServer, MapCategoryHintFromServer(pServer)) == nullptr)
					RequestDifficulty(*pServer);
			}
		}
		if(RebuildVisible)
		{
			s_vVisibleServerIndices.clear();
			s_vVisibleServerIndices.reserve(VisibleSortedCount);
		}
		for(int SortedIndex = 0; SortedIndex < VisibleSortedCount; ++SortedIndex)
		{
			const CServerInfo *pServer = ServerBrowser()->SortedGet(SortedIndex);
			if(pServer == nullptr)
				continue;
			// 已知旧星级也会被筛掉，必须在过滤前检查官方评分，不能只对未知地图补查。
			if(NeedDifficultyForList)
				CheckRatings(*pServer);
			const CQmMapDifficultyCatalog::SEntry *pDifficulty = m_MapDifficultyCatalog.FindForServer(*pServer, MapCategoryHintFromServer(pServer));
			const int Stars = pDifficulty != nullptr ? pDifficulty->m_Stars : -1;
			// 收藏只参与“只看收藏”分支；关闭时跳过集合查找，避免逐服务器构造字符串。
			const bool IsFavorite = FavoriteOnly && GameClient()->m_QmMapLibrary.IsFavoriteMap(pServer->m_aMap);
			// 星级筛选会隐藏未知地图，需在过滤前补查，否则这些图永远无法进入可见行。
			if(NeedDifficultyForList && !pDifficulty && (!g_Config.m_QmMapBrowserEmptyOnly || !pServer->m_NumFilteredPlayers) &&
				(!FavoriteOnly || IsFavorite))
				RequestDifficulty(*pServer);
			if(!RebuildVisible)
				continue;
			// 布尔三态（含右键排除）在客户端统一求值；排除态对应的引擎开关已被清空，不会提前丢服。
			QmServerFilter::SBoolFacts Facts;
			Facts.m_aValue[QmServerFilter::BOOL_HAS_PLAYERS] = pServer->m_NumFilteredPlayers > 0;
			Facts.m_aValue[QmServerFilter::BOOL_NOT_FULL] = ServerBrowser()->Players(*pServer) < ServerBrowser()->Max(*pServer);
			Facts.m_aValue[QmServerFilter::BOOL_HAS_FRIENDS] = pServer->m_FriendState != IFriends::FRIEND_NO;
			Facts.m_aValue[QmServerFilter::BOOL_NO_PASSWORD] = (pServer->m_Flags & SERVER_FLAG_PASSWORD) == 0;
			Facts.m_aValue[QmServerFilter::BOOL_NO_LOGIN] = !pServer->m_RequiresLogin;
			Facts.m_aValue[QmServerFilter::BOOL_EMPTY_ONLY] = pServer->m_NumFilteredPlayers == 0;
			Facts.m_aValue[QmServerFilter::BOOL_UNFINISHED] = pServer->m_HasRank != CServerInfo::RANK_RANKED;
			const bool aBoolIncluded[QmServerFilter::BOOL_COUNT] = {
				g_Config.m_BrFilterEmpty != 0,
				g_Config.m_BrFilterFull != 0,
				g_Config.m_BrFilterFriends != 0,
				g_Config.m_BrFilterPw != 0,
				g_Config.m_BrFilterLogin != 0,
				g_Config.m_QmMapBrowserEmptyOnly != 0,
				g_Config.m_BrFilterUnfinishedMap != 0,
			};
			int aBoolStates[QmServerFilter::BOOL_COUNT];
			for(int BoolIndex = 0; BoolIndex < QmServerFilter::BOOL_COUNT; ++BoolIndex)
				aBoolStates[BoolIndex] = QmServerFilter::ResolveTriState(aBoolIncluded[BoolIndex], g_Config.m_QmMapBrowserFilterExcludeMask, BoolIndex);
			if(!QmServerFilter::MatchesBoolFilters(aBoolStates, Facts))
				continue;
			// 目录条目给出权威类别；没有目录收录时退回服务器名/社区类型里解析出的类别。
			const char *pCategory = pDifficulty != nullptr ? pDifficulty->m_Category.c_str() : MapCategoryHintFromServer(pServer);
			if(QmMapVotes::MatchesFilter(Stars, pCategory, pServer->m_NumFilteredPlayers, g_Config.m_QmMapBrowserEmptyOnly != 0,
				   g_Config.m_QmMapBrowserStarMask, g_Config.m_QmMapBrowserCategoryMask, FavoriteOnly, IsFavorite,
				   g_Config.m_QmMapBrowserStarExcludeMask, g_Config.m_QmMapBrowserCategoryExcludeMask))
				s_vVisibleServerIndices.push_back(SortedIndex);
		}
		if(RebuildVisible)
		{
			// 补查期间目录可能同步推进，重新读取修订号，避免把过期结果标成最新。
			s_VisibleSortedRevision = ServerBrowser()->FriendListRevision();
			s_VisibleCatalogRevision = m_MapDifficultyCatalog.Revision();
			s_VisibleFavoriteMaps = FavoriteMaps;
			s_VisibleSortedCount = ServerBrowser()->NumSortedServers();
			s_VisibleStarMask = g_Config.m_QmMapBrowserStarMask;
			s_VisibleCategoryMask = g_Config.m_QmMapBrowserCategoryMask;
			s_VisibleFavoriteOnly = g_Config.m_QmMapBrowserFavoriteOnly;
			s_VisibleEmptyOnly = g_Config.m_QmMapBrowserEmptyOnly;
			s_VisibleFilterState = ClientFilterState;
			m_BrowserVisibleServerCount = (int)s_vVisibleServerIndices.size();
			m_BrowserVisiblePlayerCount = 0;
			for(int SortedIndex : s_vVisibleServerIndices)
			{
				const CServerInfo *pServer = ServerBrowser()->SortedGet(SortedIndex);
				if(pServer != nullptr)
					m_BrowserVisiblePlayerCount += pServer->m_NumFilteredPlayers;
			}
		}
		s_VisibleRequestScanTime = Now;
	}
	const std::vector<int> &vVisibleServerIndices = s_vVisibleServerIndices;
	const int NumServers = (int)vVisibleServerIndices.size();

	// display important messages in the middle of the screen so no
	// users misses it
	{
		// 局域网空态和筛选无结果空态共用同一种动作按钮形状，避免两处各自维护一套字号和高度。
		auto DoEmptyStateButton = [this](CButtonContainer *pButton, const char *pText, const CUIRect &Button) {
			return DoButton_Menu(pButton, pText, 0, &Button, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL,
				ui_token::radius::BASE, 0.0f, ColorRGBA(1.0f, 1.0f, 1.0f, 0.5f), nullptr,
				ui_token::server_browser::EMPTY_STATE_BUTTON_FONT_SIZE);
		};
		// 局域网标签不查询主服务器，后台 HTTP 刷新（如好友在线扫描）时不应显示主服务器加载提示
		const bool IsLanTab = ServerBrowser()->GetCurrentType() == IServerBrowser::TYPE_LAN;
		if(!ServerBrowser()->NumServers() && !IsLanTab && ServerBrowser()->IsGettingServerlist())
		{
			char aLoadingLabel[256];
			const int LoadingDotsCount = static_cast<int>(Client()->GlobalTime() * 3.0f) % 7;
			str_format(aLoadingLabel, sizeof(aLoadingLabel), "%s%.*s", Localize("Getting server list from master server"), LoadingDotsCount, "......");
			Ui()->DoLabel(&View, aLoadingLabel, 16.0f, TEXTALIGN_MC);
		}
		else if(!ServerBrowser()->NumServers())
		{
			const SQmServerBrowserEmptyStateLayout EmptyState = QmServerBrowserEmptyStateLayout(View);
			if(IsLanTab)
			{
				char aBuf[128];
				str_format(aBuf, sizeof(aBuf), Localize("No local servers found (ports %d-%d)"), IServerBrowser::LAN_PORT_BEGIN, IServerBrowser::LAN_PORT_END);
				Ui()->DoLabel(&EmptyState.m_Title, aBuf, 16.0f, TEXTALIGN_MC);
				static CButtonContainer s_StartLocalServerButton;
				if(DoEmptyStateButton(&s_StartLocalServerButton, Localize("Start and connect to local server"), EmptyState.m_Button))
				{
					if(GameClient()->m_LocalServer.IsServerRunning())
					{
						RefreshBrowserTab(true);
						GameClient()->m_LocalServer.Connect();
					}
					else
					{
						GameClient()->m_LocalServer.RunServer({}, true);
					}
				}
			}
			else if(ServerBrowser()->IsServerlistError())
			{
				Ui()->DoLabel(&View, Localize("Could not get server list from master server"), 16.0f, TEXTALIGN_MC);
			}
			else
			{
				Ui()->DoLabel(&View, Localize("No servers found"), 16.0f, TEXTALIGN_MC);
			}
		}
		else if(ServerBrowser()->NumServers() && !NumServers)
		{
			const SQmServerBrowserEmptyStateLayout EmptyState = QmServerBrowserEmptyStateLayout(View);
			Ui()->DoLabel(&EmptyState.m_Title, Localize("No servers match your filter criteria"), 16.0f, TEXTALIGN_MC);
			static CButtonContainer s_ResetButton;
			if(DoEmptyStateButton(&s_ResetButton, Localize("Reset filter"), EmptyState.m_Button))
			{
				ResetServerbrowserFilters();
			}
		}
	}

	s_ListBox.SetActive(!Ui()->IsPopupOpen());
	const bool PerfListFrameEnabled = QmPerfEnabled();
	const auto ListFrameStartTime = PerfListFrameEnabled ? time_get_nanoseconds() : std::chrono::nanoseconds::zero();
	int SelectedServerIndex = -1;
	for(int VisibleIndex = 0; VisibleIndex < NumServers; ++VisibleIndex)
	{
		const CServerInfo *pServer = ServerBrowser()->SortedGet(vVisibleServerIndices[VisibleIndex]);
		if(pServer != nullptr && str_comp(pServer->m_aAddress, g_Config.m_UiServerAddress) == 0)
		{
			SelectedServerIndex = VisibleIndex;
			break;
		}
	}
	// 列表行和滚动条保留原有淡化，不影响上方表头及空列表提示中的按钮。
	CUiBackgroundAlphaScaleScope ListOpacityScope(Ui(), SERVER_LIST_SCROLLBAR_RAIL_ALPHA_SCALE);
	// 胶囊行：整行圆角、主题选中/悬浮填充与行内左右内退。行距已经并入
	// BrowserRowStep，这里显式把组件行距压成 0——可见范围裁剪只用 SkipItems，
	// 它不补行距，滚过一屏后整张表会向上漂移。行间留白由行内选择内缩给出。
	// 行反馈（选中/悬浮胶囊）一律传主题选中色原色：列表反馈只看强调色，悬浮与
	// 选中是同一份 m_Selected（与下拉弹层同源），不要再掺白色 token 另起一档。
	// 上面那次整体淡化只服务滚动条轨道，反算已经下沉到 CListBox 内部（组件按
	// 1/BackgroundAlphaScale 还原一次）；这里再预除一遍会变成二次补偿。
	const ColorRGBA ThemeSelected = Ui()->QmControlTheme().m_Selected;
	s_ListBox.SetItemColors(ThemeSelected, ThemeSelected, ThemeSelected);
	s_ListBox.DoAutoSpacing(0.0f);
	s_ListBox.SetItemSelectionInset(ui_token::list::ROW_SPACING * 0.5f);
	// 可见行取整：按实际可用高度收敛到整数行，首/末行不会被裁掉半行。
	// 容器内边距（显式能力）：服务器列表也要首/末行与容器边缘留白。
	s_ListBox.SetContainerPadding(ui_token::list::ContainerPadding(BrowserRowStep));
	const int ServerVisibleRows = std::max(1, (int)std::floor(std::max(0.0f, View.h - 2.0f * ui_token::list::ContainerPadding(BrowserRowStep)) / BrowserRowStep));
	s_ListBox.SetVisibleRowRange(1, ServerVisibleRows);
	s_ListBox.DoStart(BrowserRowStep, NumServers, 1, 3, SelectedServerIndex, &View, false, IGraphics::CORNER_ALL);

	// 行换位的时间基准与滚动变化检测：滚动只动视口、行号没变，必须直接对齐；
	// 切页已经由整列淡入负责，也不叠弹簧。
	const bool RevealSelection = m_ServerBrowserShouldRevealSelection;
	{
		const uint64_t Frame = Ui()->PopupSourceFrame();
		if(s_RowReflowFrame != Frame)
		{
			const double ReflowNow = time_get();
			const float Dt = s_RowReflowLastSec > 0.0 ? (float)((ReflowNow - s_RowReflowLastSec) / time_freq()) : 0.0f;
			s_RowReflowLastSec = ReflowNow;
			const float ScrollY = s_ListBox.ScrollOffsetY();
			const bool ScrollChanged = s_RowReflowLastScrollY >= 0.0f && std::abs(ScrollY - s_RowReflowLastScrollY) > 0.5f;
			s_RowReflowLastScrollY = ScrollY;
			s_RowReflow.BeginFrame(Frame, Dt, BrowserRowStep, g_Config.m_QmUiMotionLevel > 0,
				ListEntryRestarted || ScrollChanged || RevealSelection);
			s_RowReflowFrame = Frame;
		}
	}

	if(m_ServerBrowserShouldRevealSelection)
	{
		s_ListBox.ScrollToSelected();
		m_ServerBrowserShouldRevealSelection = false;
	}
	m_SelectedIndex = SelectedServerIndex;

	// 列表框仍需为所有项目维护滚动几何，但只有可见行需要命中测试、文本布局和绘制命令。
	// 两侧各保留一行，避免滚轮/滚动动画结算时出现空行；显式要求显示选中项时保留全量遍历，
	// 让 DoNextItem 继续执行原有的选中项定位逻辑。
	int FirstVisibleItem = 0;
	int EndVisibleItem = NumServers;
	if(!RevealSelection && NumServers > 0)
	{
		const float ScrollY = std::max(0.0f, s_ListBox.ScrollOffsetY());
		const float ViewHeight = std::max(0.0f, s_ListBox.ViewHeight());
		const int ExtraRows = 1;
		const int FirstVisibleRow = std::max(0, (int)std::floor(ScrollY / BrowserRowStep) - ExtraRows);
		const int LastVisibleRowExclusive = std::min(
			NumServers,
			(int)std::ceil((ScrollY + ViewHeight) / BrowserRowStep) + ExtraRows);
		FirstVisibleItem = std::min(FirstVisibleRow, NumServers);
		EndVisibleItem = std::max(FirstVisibleItem, LastVisibleRowExclusive);
	}
	if(FirstVisibleItem > 0)
		s_ListBox.SkipItems(FirstVisibleItem);

	// 列绘制会显式重设文字颜色，高亮和图标也要使用当前行的透明度。
	const auto SetRowTextColor = [this](ColorRGBA Color) {
		TextRender()->TextColor(Ui()->ScaleControlAlpha(Color));
	};
	const auto &&RenderBrowserIcons = [this, &SetRowTextColor](CUIElement::SUIElementRect &UIRect, CUIRect *pRect, const ColorRGBA &TextColor, const ColorRGBA &TextOutlineColor, EQmIcon Icon, const char *pText, int TextAlign, float FontSize = 14.0f) {
		SetRowTextColor(TextColor);
		TextRender()->TextOutlineColor(Ui()->ScaleControlAlpha(TextOutlineColor));
		if(Icon != EQmIcon::COUNT)
		{
			// 图集优先；pText 为回退字形。
			Ui()->DoLabel_QmIcon(pRect, Icon, pText, FontSize, TextAlign);
		}
		else
		{
			TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
			TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT | ETextRenderFlags::TEXT_RENDER_FLAG_NO_OVERSIZE);
			Ui()->DoLabelStreamed(UIRect, pRect, pText, FontSize, TextAlign);
			TextRender()->SetRenderFlags(0);
			TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
		}
		TextRender()->TextOutlineColor(Ui()->ScaleControlAlpha(BrowserTextOutlineColor()));
		SetRowTextColor(BrowserTextColor());
	};

	std::vector<CUIElement *> &vpServerBrowserUiElements = m_avpServerBrowserUiElements[ServerBrowser()->GetCurrentType()];
	// 按服务器稳定索引保存文本容器，而不是按排序后位置保存。排序按延迟/玩家
	// 数变化时，位置会频繁交换；按位置缓存会让滚动每帧重建可见行的文字。
	const int ServerCacheSize = std::max(ServerBrowser()->NumServers(), NumServers);
	if(vpServerBrowserUiElements.size() < (size_t)ServerCacheSize)
		vpServerBrowserUiElements.resize(ServerCacheSize, nullptr);
	if(s_vCommunityIconEntryStates.size() < (size_t)ServerCacheSize)
	{
		s_vCommunityIconEntryStates.resize(ServerCacheSize);
		s_vCommunityIconEntryKeys.resize(ServerCacheSize);
	}
	const int64_t CommunityIconNow = time_get();
	const int64_t CommunityIconFrequency = std::max<int64_t>(1, time_freq());
	const bool CommunityIconMeasurementOnly = Ui()->MeasurementOnly();

	const auto MeasureColumn = [&](int ColumnId, const char *pText, float FontSize, float Padding = 0.0f) {
		if(MeasureColumnContent)
			aContentWidths[ColumnId] = std::max(aContentWidths[ColumnId], TextRender()->TextWidth(FontSize, pText) + Padding);
	};

	// 显式显示选中项时列表会全量遍历（可能上千行），这一帧不做行换位，
	// 避免为不可见行建立状态；滚动定位本身也不该带弹簧。
	const bool RowReflowInteractive = !Ui()->RenderOnly() && !RevealSelection;
	int RowsVisible = 0;
	int RowsRendered = 0;
	int RowsIterated = 0;
	for(int i = FirstVisibleItem; i < EndVisibleItem; i++)
	{
		const CServerInfo *pItem = ServerBrowser()->SortedGet(vVisibleServerIndices[i]);
		RowsIterated += PerfListFrameEnabled ? 1 : 0;

		// 换位偏移交给 DoNextItem：内容、行反馈、裁剪与命中矩形走同一条矩形。
		const vec2 RowReflowOffset = s_RowReflow.Offset(pItem->m_ServerIndex, i, RowReflowInteractive);
		const CListboxItem ListItem = s_ListBox.DoNextItem(pItem, str_comp(pItem->m_aAddress, g_Config.m_UiServerAddress) == 0, -1.0f, RowReflowOffset);
		if(ListItem.m_Selected)
			m_SelectedIndex = i;

		if(!ListItem.m_Visible)
		{
			// reset active item, if not visible
			if(Ui()->CheckActiveItem(pItem))
				Ui()->SetActiveItem(nullptr);

			// don't render invisible items
			continue;
		}

		// QmClient: 可见行补测延迟。没有可用实测值的行在浏览时排队发一次 GETINFO，
		// 几秒内把地区估算换成真实数值；结果写入 ping 缓存，之后打开直接显示。
		// 同一行重复调用由 RequestServerPing 的队列/失败/同 IP 窗口判断去重。
		ServerBrowser()->RequestServerPing(pItem->m_aAddresses[0]);
		if(!NeedDifficultyForList)
		{
			CheckRatings(*pItem);
			RequestDifficulty(*pItem);
		}

		// Resolve row-only data after visibility is known. The list can contain
		// hundreds of servers while only a few rows are on screen; doing these
		// lookups and allocating the streamed UI element for every hidden row
		// made the server browser pay an unnecessary per-frame cost.
		const CCommunity *pCommunity = ServerBrowser()->Community(pItem->m_aCommunityId);
		const int CacheIndex = pItem->m_ServerIndex >= 0 && pItem->m_ServerIndex < ServerCacheSize ? pItem->m_ServerIndex : vVisibleServerIndices[i];
		if(vpServerBrowserUiElements[CacheIndex] == nullptr)
			vpServerBrowserUiElements[CacheIndex] = Ui()->GetNewUIElement(NUM_UI_ELEMS);
		CUIElement *pUiElement = vpServerBrowserUiElements[CacheIndex];

		if(PerfListFrameEnabled)
		{
			RowsVisible++;
			RowsRendered++;
		}

		const float FontSize = SERVER_LIST_TEXT_SIZE;
		char aTemp[64];
		// 短名仅对国服生效（用户校准：默认开、只对国服）。国服判定与可见行
		// 补测共用 ServerBrowser()->IsChineseServer，避免两处口径分叉。
		const bool ShortNameAllowed = ServerBrowser()->IsChineseServer(*pItem);
		char aDisplayServerName[sizeof(pItem->m_aName)];
		char aParsedShortName[sizeof(pItem->m_aName)];
		const char *pDisplayServerName = pItem->m_aName;
		if(g_Config.m_QmShortServerNames && ShortNameAllowed)
		{
			CMenus::GetServerbrowserDisplayName(pItem, aParsedShortName, sizeof(aParsedShortName));
			// 名称列只显示区段（「简单 - CHN5 上海」→「CHN5 上海」）。
			pDisplayServerName = BrowserSegmentDisplayName(aParsedShortName, aDisplayServerName, sizeof(aDisplayServerName));
			// 解析结果剥前缀后为空白（名称全空白或仅含空白段）时回退原始名称，
			// 避免名称列渲染出空文本容器。
			bool SegmentBlank = true;
			for(const char *p = pDisplayServerName; *p != '\0'; ++p)
			{
				if(*p != ' ' && *p != '\t')
				{
					SegmentBlank = false;
					break;
				}
			}
			if(SegmentBlank)
				pDisplayServerName = pItem->m_aName;
		}
		// 行内容排在内退后的内容区上：左右内边距由 CListBox 的胶囊行给出，
		// 表格列只在这个内容区里按列宽切分，不再用整行矩形贴边摆文字。
		// 纵向再让出半档，让内容与行胶囊（不含格间缝隙）同高。
		CUIRect RowContent = ListItem.m_ContentRect;
		RowContent.HMargin(ui_token::list::ROW_SPACING * 0.5f, &RowContent);
		const CUIRect RowClip{Headers.x, RowContent.y, Headers.w, RowContent.h};
		Ui()->ClipEnable(&RowClip);
		for(const auto &Col : s_aCols)
		{
			if(Col.m_Rect.x + Col.m_Rect.w <= Headers.x || Col.m_Rect.x >= Headers.x + Headers.w)
				continue;
			CUIRect Button;
			Button.x = Col.m_Rect.x;
			Button.y = RowContent.y;
			Button.h = RowContent.h;
			Button.w = Col.m_Rect.w;
			if(Button.w <= 0.0f)
				continue;
			Ui()->ClipEnable(&Button);

			const int Id = Col.m_Id;
			if(Id == COL_FLAG_LOCK)
			{
				if(pItem->m_Flags & SERVER_FLAG_PASSWORD)
				{
					RenderBrowserIcons(*pUiElement->Rect(UI_ELEM_LOCK_ICON), &Button, ColorRGBA(0.75f, 0.75f, 0.75f, 1.0f), BrowserTextOutlineColor(), EQmIcon::LOCK, FONT_ICON_LOCK, TEXTALIGN_MC);
				}
				else if(pItem->m_RequiresLogin)
				{
					RenderBrowserIcons(*pUiElement->Rect(UI_ELEM_KEY_ICON), &Button, ColorRGBA(0.75f, 0.75f, 0.75f, 1.0f), BrowserTextOutlineColor(), EQmIcon::KEY, FONT_ICON_KEY, TEXTALIGN_MC);
				}
			}
			else if(Id == COL_FLAG_FAV)
			{
				// 进场表只在「刚点了收藏」时创建条目（由 gs_FavoriteStarGrowPending 登记），
				// 落位后立即删除；因此表里只有正在进场的星标，不再有墓碑与无界增长。
				static std::map<std::string, float, std::less<>> s_StarGrow;
				if(pItem->m_Favorite != TRISTATE::NONE)
				{
					auto PendingIt = gs_FavoriteStarGrowPending.find(pItem->m_aAddress);
					if(PendingIt != gs_FavoriteStarGrowPending.end())
					{
						s_StarGrow[pItem->m_aAddress] = 0.0f;
						gs_FavoriteStarGrowPending.erase(PendingIt);
					}
					auto StarIt = s_StarGrow.find(pItem->m_aAddress);
					if(StarIt == s_StarGrow.end())
					{
						// 没有进场请求（启动时就已收藏、或刚播完）：按完成态绘制。
						RenderBrowserIcons(*pUiElement->Rect(UI_ELEM_FAVORITE_ICON), &Button, ColorRGBA(1.0f, 0.85f, 0.3f, 1.0f), BrowserTextOutlineColor(), EQmIcon::STAR, FONT_ICON_STAR, TEXTALIGN_MC);
					}
					else
					{
						if(StarIt->second < 1.0f && !Ui()->MeasurementOnly())
						{
							// 按真实帧间隔推进（每帧只采样一次时钟）；测量通道不推进，
							// 否则同帧多次遍历会把 0.35s 的进场压缩掉。
							static int64_t s_StarDtTick = 0;
							static float s_StarDt = 1.0f / 60.0f;
							const int64_t StarNowTick = time_get();
							if(StarNowTick != s_StarDtTick)
							{
								s_StarDt = s_StarDtTick == 0 ? 1.0f / 60.0f : std::clamp((float)(StarNowTick - s_StarDtTick) / (float)std::max<int64_t>(1, time_freq()), 1.0f / 1000.0f, 0.1f);
								s_StarDtTick = StarNowTick;
							}
							StarIt->second = ui_widget::AdvanceIconPop(StarIt->second, s_StarDt, g_Config.m_QmUiMotionLevel > 0);
						}
						const float StarGrow = std::clamp(StarIt->second, 0.0f, 1.0f);
						if(StarGrow >= 1.0f)
						{
							// 落位后回到共享绘制路径，像素与静态状态完全一致，并清掉条目。
							RenderBrowserIcons(*pUiElement->Rect(UI_ELEM_FAVORITE_ICON), &Button, ColorRGBA(1.0f, 0.85f, 0.3f, 1.0f), BrowserTextOutlineColor(), EQmIcon::STAR, FONT_ICON_STAR, TEXTALIGN_MC);
							s_StarGrow.erase(StarIt);
						}
						else
						{
							// 生长曲线铺满整段时长：三次缓出 + 中段轻微鼓起，落位回到 1.0。
							const float StarScale = ui_widget::IconPopScale(StarGrow);
							const float StarAlpha = ui_widget::IconPopAlpha(StarGrow);
							// 字形等比缩放：QmIconLabelRect 的边长由 Size 决定，字体度量跟着盒子走。
							const float IconSize = std::clamp(14.0f * StarScale, 2.0f, 22.0f);
							// 只改这一帧的文本色，退出时恢复进入前颜色，避免污染后续列。
							const ColorRGBA PreviousTextColor = TextRender()->GetTextColor();
							SetRowTextColor(ColorRGBA(1.0f, 0.85f, 0.3f, StarAlpha));
							Ui()->DoLabel_QmIcon(&Button, EQmIcon::STAR, FONT_ICON_STAR, IconSize, TEXTALIGN_MC);
							TextRender()->TextColor(PreviousTextColor);
						}
					}
				}
				else
				{
					// 取消收藏：丢弃未完成的进场条目。
					auto StarIt = s_StarGrow.find(pItem->m_aAddress);
					if(StarIt != s_StarGrow.end())
						s_StarGrow.erase(StarIt);
				}
			}
			else if(Id == COL_COMMUNITY)
			{
				if(pCommunity != nullptr)
				{
					const CCommunityIcon *pIcon = m_CommunityIcons.Find(pCommunity->Id());
					if(pIcon != nullptr)
					{
						CUIRect CommunityIcon;
						Button.Margin(2.0f, &CommunityIcon);
						uint64_t IconKey = static_cast<uint64_t>(str_quickhash(pItem->m_aAddress));
						IconKey = IconKey * 1099511628211ULL + static_cast<uint64_t>(str_quickhash(pCommunity->Id()));
						if(s_vCommunityIconEntryKeys[CacheIndex] != IconKey)
						{
							s_vCommunityIconEntryKeys[CacheIndex] = IconKey;
							s_vCommunityIconEntryStates[CacheIndex] = SCountryFlagCellEntryState{};
						}
						const int64_t IconEntryStart = ResolveCountryFlagCellEntryStart(s_vCommunityIconEntryStates[CacheIndex], true, CommunityIconMeasurementOnly, CommunityIconNow, CommunityIconFrequency);
						m_CommunityIcons.Render(pIcon, CommunityIcon, true, Ui()->ControlAlphaScale(), IconEntryStart);
						Ui()->DoButtonLogic(&pItem->m_aCommunityId, 0, &CommunityIcon, BUTTONFLAG_NONE);
						GameClient()->m_Tooltips.DoToolTip(&pItem->m_aCommunityId, &CommunityIcon, pCommunity->Name());
					}
				}
			}
			else if(Id == COL_NAME)
			{
				MeasureColumn(Id, pDisplayServerName, FontSize);
				SLabelProperties Props;
				Props.m_MaxWidth = Button.w;
				Props.m_StopAtEnd = true;
				Props.m_EnableWidthCheck = false;
				// 名称列可能被搜索高亮拆成多段流式绘制；裁剪时统一用完整名称提示。
				Props.m_pTooltipId = pUiElement->Rect(UI_ELEM_NAME_1);
				Props.m_pTooltipText = pDisplayServerName;

				bool Printed = false;
				if(g_Config.m_BrFilterString[0] && (g_Config.m_QmShortServerNames || (pItem->m_QuickSearchHit & IServerBrowser::QUICK_SERVERNAME)))
					Printed = PrintHighlighted(pDisplayServerName, [&](const char *pFilteredStr, const int FilterLen) {
						Ui()->DoLabelStreamed(*pUiElement->Rect(UI_ELEM_NAME_1), &Button, pDisplayServerName, FontSize, TEXTALIGN_ML, Props, (int)(pFilteredStr - pDisplayServerName));
						SetRowTextColor(gs_HighlightedTextColor);
						Ui()->DoLabelStreamed(*pUiElement->Rect(UI_ELEM_NAME_2), &Button, pFilteredStr, FontSize, TEXTALIGN_ML, Props, FilterLen, &pUiElement->Rect(UI_ELEM_NAME_1)->m_Cursor);
						SetRowTextColor(BrowserTextColor());
						Ui()->DoLabelStreamed(*pUiElement->Rect(UI_ELEM_NAME_3), &Button, pFilteredStr + FilterLen, FontSize, TEXTALIGN_ML, Props, -1, &pUiElement->Rect(UI_ELEM_NAME_2)->m_Cursor);
					});
				if(!Printed)
					Ui()->DoLabelStreamed(*pUiElement->Rect(UI_ELEM_NAME_1), &Button, pDisplayServerName, FontSize, TEXTALIGN_ML, Props);
			}
			else if(Id == COL_DIFFICULTY)
			{
				// 独立难度列显示类别与星级；无目录条目显示占位。
				const char *pNameDifficulty = CMenus::GetDdnetSandboxKogDifficultyLabel(pItem);
				const CQmMapDifficultyCatalog::SEntry *pDifficulty = pNameDifficulty == nullptr ? m_MapDifficultyCatalog.FindForServer(*pItem, MapCategoryHintFromServer(pItem)) : nullptr;
				char aDifficulty[128];
				if(pNameDifficulty != nullptr)
					str_copy(aDifficulty, pNameDifficulty, sizeof(aDifficulty));
				else
					FormatMapDifficultyText(*pItem, pDifficulty, aDifficulty, sizeof(aDifficulty));
				MeasureColumn(Id, aDifficulty[0] != '\0' ? aDifficulty : "--", FontSize);
				if(aDifficulty[0] != '\0')
				{
					char aTooltip[192];
					str_copy(aTooltip, aDifficulty);
					if(pDifficulty != nullptr && pDifficulty->m_Points >= 0)
					{
						char aPoints[64];
						str_format(aPoints, sizeof(aPoints), "%s: %dpts", Localize("Points"), pDifficulty->m_Points);
						str_append(aTooltip, "\n", sizeof(aTooltip));
						str_append(aTooltip, aPoints, sizeof(aTooltip));
					}
					SLabelProperties Props;
					Props.m_MaxWidth = Button.w;
					Props.m_StopAtEnd = true;
					Props.m_EllipsisAtEnd = true;
					Props.m_EnableWidthCheck = false;
					Props.m_pTooltipId = pUiElement->Rect(UI_ELEM_DIFFICULTY);
					Props.m_pTooltipText = aTooltip;
					const bool DifficultySearchHit = g_Config.m_BrFilterString[0] && (pItem->m_QuickSearchHit & IServerBrowser::QUICK_DIFFICULTY);
					if(DifficultySearchHit)
						SetRowTextColor(gs_HighlightedTextColor);
					Ui()->DoLabelStreamed(*pUiElement->Rect(UI_ELEM_DIFFICULTY), &Button, aDifficulty, FontSize, TEXTALIGN_ML, Props);
					if(DifficultySearchHit)
						SetRowTextColor(BrowserTextColor());
					GameClient()->m_Tooltips.DoToolTipDelayed(pUiElement->Rect(UI_ELEM_DIFFICULTY), &Button, aTooltip);
				}
				else
				{
					// 未收录地图：灰色占位与有难度的行明确区分。
					TextRender()->TextOutlineColor(Ui()->ScaleControlAlpha(BrowserTextOutlineColor()));
					SetRowTextColor(BrowserTextColor().WithAlpha(0.45f));
					SLabelProperties Props;
					Props.m_MaxWidth = Button.w;
					Props.m_StopAtEnd = true;
					Props.m_EnableWidthCheck = false;
					Ui()->DoLabelStreamed(*pUiElement->Rect(UI_ELEM_DIFFICULTY), &Button, "--", FontSize, TEXTALIGN_ML, Props);
					SetRowTextColor(BrowserTextColor());
				}
			}
			else if(Id == COL_GAMETYPE)
			{
				MeasureColumn(Id, pItem->m_aGameType, FontSize);
				SLabelProperties Props;
				Props.m_MaxWidth = Button.w;
				Props.m_StopAtEnd = true;
				Props.m_EnableWidthCheck = false;
				Props.m_pTooltipId = pUiElement->Rect(UI_ELEM_GAMETYPE);
				if(g_Config.m_UiColorizeGametype)
				{
					SetRowTextColor(pItem->m_GametypeColor);
				}
				Ui()->DoLabelStreamed(*pUiElement->Rect(UI_ELEM_GAMETYPE), &Button, pItem->m_aGameType, FontSize, TEXTALIGN_ML, Props);
				SetRowTextColor(BrowserTextColor());
			}
			else if(Id == COL_MAP)
			{
				MeasureColumn(Id, pItem->m_aMap, FontSize, 8.0f + 2.0f * Button.h);
				{
					CUIRect Icon;
					Button.VMargin(std::min(4.0f, std::max(0.0f, Button.w) * 0.5f), &Button);
					// 地图预览入口：地图名前的可点击小图标（点击开 / 再点关，
					// 点击型面板无悬停触发）。按钮 id 取行内未占用字段地址。
					Button.VSplitLeft(std::min(std::max(0.0f, Button.w), std::max(0.0f, Button.h)), &Icon, &Button);
					if(Icon.w > 4.0f)
					{
						CUIRect PreviewIcon = Icon;
						PreviewIcon.Margin(2.0f, &PreviewIcon);
						// 同步放大绘制区域，避免图标被原有边距限制尺寸。
						PreviewIcon.Margin(-0.1f * std::min(PreviewIcon.w, PreviewIcon.h), &PreviewIcon);
						const bool SamePreviewTarget = Ui()->IsPopupOpen(&m_MapPreviewPopupContext) &&
									       str_comp(m_MapPreviewPopupContext.m_Target.m_aMapName, pItem->m_aMap) == 0;
						if(Ui()->DoButtonLogic(&pItem->m_RequiresLogin, 0, &PreviewIcon, BUTTONFLAG_LEFT))
						{
							if(!SamePreviewTarget)
								OpenMapPreviewPopup(pItem);
						}
						const bool IconHot = SamePreviewTarget || Ui()->HotItem() == &pItem->m_RequiresLogin;
						RenderBrowserIcons(*pUiElement->Rect(UI_ELEM_MAP_PREVIEW_ICON), &PreviewIcon,
							IconHot ? BrowserTextColor() : BrowserTextColor().WithAlpha(0.75f),
							BrowserTextOutlineColor(), EQmIcon::SEARCH, FONT_ICON_MAGNIFYING_GLASS, TEXTALIGN_MC, 14.0f * 1.2f);
						GameClient()->m_Tooltips.DoToolTip(&pItem->m_RequiresLogin, &PreviewIcon, Localize("Toggle map preview"));
					}
					// 完赛旗槽位紧随预览图标之后（条件显示，无旗时留白一行宽）。
					Button.VSplitLeft(std::min(std::max(0.0f, Button.w), std::max(0.0f, Button.h)), &Icon, &Button);
					if(Icon.w > 4.0f && g_Config.m_BrIndicateFinished && pItem->m_HasRank == CServerInfo::RANK_RANKED)
					{
						Icon.Margin(2.0f, &Icon);
						RenderBrowserIcons(*pUiElement->Rect(UI_ELEM_FINISH_ICON), &Icon, BrowserTextColor(), BrowserTextOutlineColor(), EQmIcon::FLAG_CHECKERED, FONT_ICON_FLAG_CHECKERED, TEXTALIGN_MC);
					}
				}

				if(Button.w > 0.0f)
				{
					// 检查是否是收藏地图
					const bool IsFavoriteMap = GameClient()->m_QmMapLibrary.IsFavoriteMap(pItem->m_aMap);
					if(IsFavoriteMap)
						SetRowTextColor(ui_token::color::FAVORITE);
					SLabelProperties Props;
					Props.m_MaxWidth = Button.w;
					Props.m_StopAtEnd = true;
					Props.m_EnableWidthCheck = false;
					Props.m_pTooltipId = pUiElement->Rect(UI_ELEM_MAP_1);
					Props.m_pTooltipText = pItem->m_aMap;
					bool Printed = false;
					if(g_Config.m_BrFilterString[0] && (pItem->m_QuickSearchHit & IServerBrowser::QUICK_MAPNAME))
						Printed = PrintHighlighted(pItem->m_aMap, [&](const char *pFilteredStr, const int FilterLen) {
							Ui()->DoLabelStreamed(*pUiElement->Rect(UI_ELEM_MAP_1), &Button, pItem->m_aMap, FontSize, TEXTALIGN_ML, Props, (int)(pFilteredStr - pItem->m_aMap));
							SetRowTextColor(gs_HighlightedTextColor);
							Ui()->DoLabelStreamed(*pUiElement->Rect(UI_ELEM_MAP_2), &Button, pFilteredStr, FontSize, TEXTALIGN_ML, Props, FilterLen, &pUiElement->Rect(UI_ELEM_MAP_1)->m_Cursor);
							SetRowTextColor(BrowserTextColor());
							Ui()->DoLabelStreamed(*pUiElement->Rect(UI_ELEM_MAP_3), &Button, pFilteredStr + FilterLen, FontSize, TEXTALIGN_ML, Props, -1, &pUiElement->Rect(UI_ELEM_MAP_2)->m_Cursor);
						});
					if(!Printed)
						Ui()->DoLabelStreamed(*pUiElement->Rect(UI_ELEM_MAP_1), &Button, pItem->m_aMap, FontSize, TEXTALIGN_ML, Props);

					const char *pMapNote = GameClient()->m_QmMapLibrary.GetMapNote(pItem->m_aMap);
					if(pMapNote && pMapNote[0] != '\0' && Ui()->MouseHovered(&Button))
					{
						static char s_aMapNoteTooltip[512];
						str_format(s_aMapNoteTooltip, sizeof(s_aMapNoteTooltip), "%s: %s", Localize("Note"), pMapNote);
						Ui()->DoButtonLogic(&pItem->m_aMap, 0, &Button, BUTTONFLAG_NONE);
						GameClient()->m_Tooltips.DoToolTip(&pItem->m_aMap, &Button, s_aMapNoteTooltip, 320.0f);
					}

					if(IsFavoriteMap)
						SetRowTextColor(BrowserTextColor());
				}
			}
			else if(Id == COL_FRIENDS)
			{
				if(pItem->m_FriendState != IFriends::FRIEND_NO)
				{
					RenderBrowserIcons(*pUiElement->Rect(UI_ELEM_FRIEND_ICON), &Button, ColorRGBA(0.94f, 0.4f, 0.4f, 1.0f), BrowserTextOutlineColor(), EQmIcon::HEART, FONT_ICON_HEART, TEXTALIGN_MC);

					if(pItem->m_FriendNum > 1)
					{
						str_format(aTemp, sizeof(aTemp), "%d", pItem->m_FriendNum);
						SetRowTextColor(ColorRGBA(0.94f, 0.8f, 0.8f, 1.0f));
						MeasureColumn(Id, aTemp, 9.0f);
						Ui()->DoLabel(&Button, aTemp, 9.0f, TEXTALIGN_MC, QmBrowserTableLabelProperties(Button.w));
						SetRowTextColor(BrowserTextColor());
					}
				}
			}
			else if(Id == COL_PLAYERS)
			{
				// 两侧为字形和描边留出相同的余量。
				Button.VMargin(2.0f, &Button);
				str_format(aTemp, sizeof(aTemp), "%i/%i", pItem->m_NumFilteredPlayers, ServerBrowser()->Max(*pItem));
				if(g_Config.m_BrFilterString[0] && (pItem->m_QuickSearchHit & IServerBrowser::QUICK_PLAYER))
				{
					SetRowTextColor(gs_HighlightedTextColor);
				}
				MeasureColumn(Id, aTemp, FontSize, 4.0f);
				Ui()->DoLabelStreamed(*pUiElement->Rect(UI_ELEM_PLAYERS), &Button, aTemp, FontSize, Col.m_TextAlign, QmBrowserTableLabelProperties(Button.w));
				SetRowTextColor(BrowserTextColor());
			}
			else if(Id == COL_QM_CLIENTS)
			{
				const int QmClients = pItem->m_QmClientCount;
				if(QmClients > 0)
				{
					Button.VMargin(2.0f, &Button);
					str_format(aTemp, sizeof(aTemp), "%d", QmClients);
					SetRowTextColor(gs_QmClientCountColor);
					MeasureColumn(Id, aTemp, FontSize, 4.0f);
					Ui()->DoLabelStreamed(*pUiElement->Rect(UI_ELEM_QM_CLIENTS), &Button, aTemp, FontSize, Col.m_TextAlign, QmBrowserTableLabelProperties(Button.w));
					SetRowTextColor(BrowserTextColor());
				}
			}
			else if(Id == COL_PING)
			{
				Button.VMargin(4.0f, &Button);
				CServerInfo::FormatLatency(aTemp, pItem->m_Latency);
				// 占位符 "--"（地区未知/测量超时）保持默认色，不按 999ms 涂红。
				if(g_Config.m_UiColorizePing && CServerInfo::IsUsableLatency(pItem->m_Latency))
				{
					SetRowTextColor(GetServerListPingColor(pItem, ServerBrowser()->GetCurrentClientLocation()));
				}
				MeasureColumn(Id, aTemp, FontSize, 8.0f);
				Ui()->DoLabelStreamed(*pUiElement->Rect(UI_ELEM_PING), &Button, aTemp, FontSize, Col.m_TextAlign, QmBrowserTableLabelProperties(Button.w));
				SetRowTextColor(BrowserTextColor());
			}
			Ui()->ClipDisable();
		}
		Ui()->ClipDisable();
	}
	// 一次按压只测量一次可见内容，拖动时复用同一组期望宽度，避免列表刷新使边界跳动。
	if(MeasureColumnContent)
		for(int i = 0; i < NumCols; ++i)
			s_aResizeStart[i].m_PreferredWidth = std::max(s_aResizeStart[i].m_MinWidth, aContentWidths[s_aCols[i].m_Id]);
	if(EndVisibleItem < NumServers)
		s_ListBox.SkipItems(NumServers - EndVisibleItem);

	const int NewSelected = s_ListBox.DoEnd();
	const bool ListScrollActive = QmMenuUiScrollPerfActive(s_ListBox.WheelConsumedThisFrame(), s_ListBox.ScrollbarActive(), s_ListBox.ScrollbarAnimating());
	const double ListFrameDurationMs = PerfListFrameEnabled ? std::chrono::duration<double, std::milli>(time_get_nanoseconds() - ListFrameStartTime).count() : -1.0;
	if(PerfListFrameEnabled)
	{
		if(QmPerfShouldLogDuration(ListFrameDurationMs, false))
		{
			char aPayload[256];
			const int ItemsTotal = ServerBrowser()->NumSortedServers();
			const int RowsSkipped = std::max(0, ItemsTotal - RowsRendered);
			str_format(aPayload, sizeof(aPayload),
				"event=list_frame page=server_browser items_total=%d rows_visible=%d rows_rendered=%d rows_iterated=%d rows_skipped=%d dur_ms=%.3f source=server_browser",
				ItemsTotal, RowsVisible, RowsRendered, RowsIterated, RowsSkipped, ListFrameDurationMs);
			QmPerfLogPayload("perf/interaction", aPayload, Client(), "server_browser");
		}
	}
	if(ListScrollActive)
	{
		StartSettingsPerfScrollWindow("server_browser_scroll", SettingsPerfContextName(), "server_browser", "none");
		SQmMenuUiFramePerf MenuUiPerf;
		MenuUiPerf.m_pPage = "server_browser";
		MenuUiPerf.m_pOperation = "server_browser_scroll";
		MenuUiPerf.m_ItemsTotal = NumServers;
		MenuUiPerf.m_ItemsVisible = RowsVisible;
		MenuUiPerf.m_ItemsProcessed = RowsIterated;
		MenuUiPerf.m_ItemsSkipped = std::max(0, NumServers - RowsRendered);
		MenuUiPerf.m_UiMs = (float)ListFrameDurationMs;
		QmLogMenuUiFramePerf(MenuUiPerf, Client());
	}
	if(NumServers * BrowserRowStep > ListView.h)
	{
		CUiScopedGaussianBlurSuppression GaussianBlurSuppression(Ui());
		CUIRect Fade = ListView;
		Fade.VSplitRight(BrowserScrollbarReserve, &Fade, nullptr);
		constexpr float FadeHeight = 44.0f;
		Fade.y += std::max(Fade.h - FadeHeight, 0.0f);
		Fade.h = std::min(Fade.h, FadeHeight);
		// 渐变的下沿必须跟容器圆角走：它是列表体最底下 44px 的压暗层，方形下沿会正好
		// 把卡片底部的两个圆角盖成直角（用户实机看到的就是这一条）。上沿接在内容中间，
		// 保持直边——那里加圆角会把跨过渐变起点的行切出缺口。
		const float FadeRadius = ui_token::list::ContainerRadius(ListView.w, ListView.h);
		Fade.Draw4(
			BrowserOpacityColor(ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f)),
			BrowserOpacityColor(ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f)),
			BrowserOpacityColor(ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f)),
			BrowserOpacityColor(ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f)),
			IGraphics::CORNER_BL | IGraphics::CORNER_BR, FadeRadius);
	}
	if(NewSelected != m_SelectedIndex)
	{
		m_SelectedIndex = NewSelected;
		if(m_SelectedIndex >= 0)
		{
			// select the new server
			const CServerInfo *pItem = NewSelected >= 0 && NewSelected < NumServers ? ServerBrowser()->SortedGet(vVisibleServerIndices[NewSelected]) : nullptr;
			if(pItem)
			{
				str_copy(g_Config.m_UiServerAddress, pItem->m_aAddress);
				m_ServerBrowserShouldRevealSelection = true;
			}
		}
	}

	m_SelectedServerIndex = QmBrowserSelectedSortedIndex(vVisibleServerIndices, NewSelected);
	WasListboxItemActivated = s_ListBox.WasItemActivated();
}

// 状态栏不再有提示行：用户明确说「服务器列表刷新失败，正在显示上次列表」这一行没必要，
// 所以这里连绘制带占位一起删掉。布局接口（QmBrowserStatusLayout / QmBrowserPanelLayout
// 的 ShowNotice）仍然保留，浏览器两处调用一律传 false：既不画字，也不为它预留高度，
// 不会留下一行空白。IsServerlistError() 的其它用途（空列表态文案、后台加载判定）不受影响。

// 浏览器面板里自绘的三处滚动区（好友列表 / 筛选面板 / 状态栏）现在分两条口径。
// 静态面板（筛选 / 状态栏）走**非覆盖式**：Begin() 会把 thickness 当作占位从 clip
// 里切走，内容矩形天然内缩，行右缘与轨道之间由 margin 留出缝隙，调用点不需要也不
// 允许再手写一次让位减法（双扣）。参数全部由列表 token 派生：可见轨宽 =
// thickness − 2×margin = (SCROLLBAR_WIDTH + 2×SCROLLBAR_MARGIN) − 2×SCROLLBAR_MARGIN
// = SCROLLBAR_WIDTH = 8，内容与轨道之间的缝 = SCROLLBAR_MARGIN = 4。
// 「轨道隐形」是 thickness/margin 取值把可见宽算成 0，与是否覆盖无关。
// 好友列表例外：它的内容高度在展开/折叠动画里逐帧变化、轨道随时可能进出，
// 占位必须恒定，见下面的 ApplyFriendsScrollbar。
static void ApplyBrowserScrollbar(CScrollRegionParams &Params, float TrackInset)
{
	Params.m_ScrollbarThickness = ui_token::list::SCROLLBAR_WIDTH + 2.0f * ui_token::list::SCROLLBAR_MARGIN;
	Params.m_ScrollbarMargin = ui_token::list::SCROLLBAR_MARGIN;
	Params.m_ScrollbarOverlay = false;
	// 非覆盖式不需要显示系数与横向滑出：轨道显隐直接走占位那一档。
	Params.m_ScrollbarRevealSec = 0.0f;
	Params.m_ScrollbarSlide = 0.0f;
	// 宿主按容器圆角给长度方向内缩：滑块端头不会压到（或探出）面板圆角。
	Params.m_ScrollbarTrackInset = std::max(0.0f, TrackInset);
	// 占位不跟着显隐动画：面板里的行宽只在轨道出现时收一档，不会逐帧抖。
	Params.m_AnimateScrollbarReserve = false;
	Params.m_ScrollbarAlwaysReserved = false;
	// FILTER_GRID 的 policy 默认把轨道设成 HIDDEN；这三处要的是可见、能拖的轨道。
	Params.m_HideScrollbar = false;
}

// 好友列表的轨道：与非覆盖式面板同一档（可见宽 8、外边距 4、缝 4），但**开启占位动画**。
// 没有滚动条时占位为 0，卡片与分类表头占满全宽；轨道出现/消失时占位宽度（0↔16）
// 走同一档缓动，内容连续让位而不是整段横跳。好友列表的内容高度是展开进度 ExpandT
// 的函数，逐帧都会跨过溢出阈值，只有占位动画能吸收这个跳变；恒定让位会让没有滚动条
// 时也永久空出一列（实机反馈：正常情况下应当占满全宽）。
static void ApplyFriendsScrollbar(CScrollRegionParams &Params, float TrackInset)
{
	Params.m_ScrollbarThickness = ui_token::list::SCROLLBAR_WIDTH + 2.0f * ui_token::list::SCROLLBAR_MARGIN;
	Params.m_ScrollbarMargin = ui_token::list::SCROLLBAR_MARGIN;
	Params.m_ScrollbarOverlay = false;
	// 非覆盖式不需要显示系数与横向滑出：轨道显隐直接走占位那一档动画。
	Params.m_ScrollbarRevealSec = 0.0f;
	Params.m_ScrollbarSlide = 0.0f;
	Params.m_ScrollbarTrackInset = std::max(0.0f, TrackInset);
	// 占位跟着显隐动画走：出现/消失都平滑，展开动画中途跨过阈值也不会闪一列。
	Params.m_AnimateScrollbarReserve = true;
	Params.m_ScrollbarAlwaysReserved = false;
	Params.m_HideScrollbar = false;
}

void CMenus::RenderServerbrowserStatusBox(CUIRect StatusBox, bool WasListboxItemActivated, bool TextInputWasActive)
{
	if(StatusBox.w <= 0.0f || StatusBox.h <= 0.0f)
		return;
	static CScrollRegion s_StatusScrollRegion;
	SQmScrollRequest ScrollRequest;
	ScrollRequest.m_Profile = EQmScrollProfile::SETTINGS_INNER;
	ScrollRequest.m_RowExtent = 24.0f;
	ScrollRequest.m_RowsPerStep = 2;
	CScrollRegionParams ScrollParams = QmScrollRegionParamsFromPolicy(QmResolveScrollPolicy(ScrollRequest));
	// 轨道口径与好友列表、筛选面板相同：非覆盖式，可见轨宽 8、内容与轨道之间留 4 的缝。
	ApplyBrowserScrollbar(ScrollParams, ui_token::radius::CARD);
	// 内容矩形只从 Begin() 回写的 clip 取（非覆盖式已把轨道占位切走），调用点不再减法。
	// 首帧测高按「滚动条已占位」的宽度算，与随后 Begin 回写的宽度同宽，避免开面板时先错一帧。
	CUIRect StatusContent = StatusBox;
	StatusContent.w = std::max(0.0f, StatusContent.w - ScrollParams.m_ScrollbarThickness);
	// 提示行已删除：布局按「无提示行」测高，下面也不再画那条文案（不留空行）。
	s_StatusScrollRegion.SetContentHeightForNextFrame(QmBrowserStatusLayout(StatusContent, false).m_ContentHeight);
	s_StatusScrollRegion.Begin(&StatusBox, &ScrollParams);
	const SQmBrowserStatusLayout Layout = QmBrowserStatusLayout(StatusBox, false);
	s_StatusScrollRegion.AddRect({StatusBox.x, StatusBox.y, StatusBox.w, Layout.m_ContentHeight});
	CUIRect RefreshBar = Layout.m_RefreshBar;
	const auto DoFieldLabel = [&](const CUIRect &Rect, const char *pText) {
		SLabelProperties Props;
		Props.m_MaxWidth = Rect.w;
		Props.m_EllipsisAtEnd = true;
		Ui()->DoLabel(&Rect, pText, 14.0f, TEXTALIGN_ML, Props);
	};
	static float s_LoadingProgressionFadeEnd = 0.0f;
	if(ServerBrowser()->IsRefreshing() && ServerBrowser()->LoadingProgression() < 100)
	{
		s_LoadingProgressionFadeEnd = Client()->GlobalTime() + 2.0f;
	}
	const float LoadingProgressionTimeDiff = s_LoadingProgressionFadeEnd - Client()->GlobalTime();
	if(LoadingProgressionTimeDiff > 0.0f)
	{
		const float RefreshBarAlpha = std::min(LoadingProgressionTimeDiff, 0.8f);
		RefreshBar.h = 2.0f;
		RefreshBar.w *= ServerBrowser()->LoadingProgression() / 100.0f;
		RefreshBar.Draw(BrowserOpacityColor(ColorRGBA(1.0f, 1.0f, 1.0f, RefreshBarAlpha)), IGraphics::CORNER_NONE, 0.0f);
	}

	const CUIRect QuickSearch = Layout.m_SearchInput;
	const CUIRect QuickExclude = Layout.m_ExcludeInput;
	QmOnboardingSetAnchor(qm_onboarding::TARGET_BROWSER_SEARCH, QuickSearch);

	// render quick search
	{
		char aBufSearch[64];
		str_format(aBufSearch, sizeof(aBufSearch), "%s:", Localize("Search"));
		DoFieldLabel(Layout.m_SearchLabel, aBufSearch);

		if(m_ServerBrowserSearchInput.GetString() == nullptr)
			m_ServerBrowserSearchInput.SetBuffer(g_Config.m_BrFilterString, sizeof(g_Config.m_BrFilterString));
		CLineInput &FilterInput = m_ServerBrowserSearchInput;
		static char s_aTooltipText[64];
		str_format(s_aTooltipText, sizeof(s_aTooltipText), "%s: \"solo; nameless tee; kobra 2\"", Localize("Example of usage"));
		GameClient()->m_Tooltips.DoToolTip(&FilterInput, &QuickSearch, s_aTooltipText);
		if(!Ui()->IsPopupOpen() && !m_QmOnboardingActive && Input()->KeyPress(KEY_F) && Input()->ModifierIsPressed())
		{
			Ui()->SetActiveItem(&FilterInput);
			FilterInput.SelectAll();
		}
		if(Ui()->ActiveItem() == &FilterInput)
			s_StatusScrollRegion.AddRect(QuickSearch, true);
		const IUiContext ServerBrowserSearchCtx = SettingsUiContext("server_browser_search");
		ui_widget::SInputFieldOptions SearchOptions;
		SearchOptions.m_Mode = ui_widget::EInputFieldMode::SEARCH;
		SearchOptions.m_Clearable = true;
		SearchOptions.m_FontSize = 12.0f;
		if(ui_widget::InputField(ServerBrowserSearchCtx, &FilterInput, QuickSearch, SearchOptions).m_Changed)
			Client()->ServerBrowserUpdate();
	}

	// render quick exclude
	{
		// 标签不再带图标（与「搜索:」同行对齐）：排除语义由图标的输入框自身表达，
		// 输入框内用 BAN 图标并把占位符写成「排除」。
		char aBufExclude[64];
		str_format(aBufExclude, sizeof(aBufExclude), "%s:", Localize("Exclude"));
		DoFieldLabel(Layout.m_ExcludeLabel, aBufExclude);

		if(m_ServerBrowserExcludeInput.GetString() == nullptr)
			m_ServerBrowserExcludeInput.SetBuffer(g_Config.m_BrExcludeString, sizeof(g_Config.m_BrExcludeString));
		CLineInput &ExcludeInput = m_ServerBrowserExcludeInput;
		static char s_aTooltipText[64];
		str_format(s_aTooltipText, sizeof(s_aTooltipText), "%s: \"CHN; [A]\"", Localize("Example of usage"));
		GameClient()->m_Tooltips.DoToolTip(&ExcludeInput, &QuickExclude, s_aTooltipText);
		if(!Ui()->IsPopupOpen() && !m_QmOnboardingActive && Input()->KeyPress(KEY_X) && Input()->ShiftIsPressed() && Input()->ModifierIsPressed())
		{
			Ui()->SetActiveItem(&ExcludeInput);
			ExcludeInput.SelectAll();
		}
		if(Ui()->ActiveItem() == &ExcludeInput)
			s_StatusScrollRegion.AddRect(QuickExclude, true);
		const IUiContext ServerBrowserExcludeCtx = SettingsUiContext("server_browser_exclude");
		ui_widget::SInputFieldOptions ExcludeOptions;
		ExcludeOptions.m_Mode = ui_widget::EInputFieldMode::SEARCH;
		ExcludeOptions.m_Clearable = true;
		ExcludeOptions.m_FontSize = 12.0f;
		ExcludeOptions.m_pPlaceholder = Localize("Exclude");
		ExcludeOptions.m_pLeadingIcon = FONT_ICON_BAN;
		ExcludeOptions.m_LeadingQmIcon = static_cast<int>(EQmIcon::BAN);
		if(ui_widget::InputField(ServerBrowserExcludeCtx, &ExcludeInput, QuickExclude, ExcludeOptions).m_Changed)
			Client()->ServerBrowserUpdate();
	}

	// render status
	{
		const CUIRect ServersOnline = Layout.m_Servers;
		const CUIRect PlayersOnline = Layout.m_Players;
		SLabelProperties Props;
		Props.m_MaxWidth = ServersOnline.w;
		Props.m_EllipsisAtEnd = true;

		char aBuf[128];
		if(m_BrowserVisibleServerCount != 1)
			str_format(aBuf, sizeof(aBuf), Localize("%d of %d servers"), m_BrowserVisibleServerCount, ServerBrowser()->NumServers());
		else
			str_format(aBuf, sizeof(aBuf), Localize("%d of %d server"), m_BrowserVisibleServerCount, ServerBrowser()->NumServers());
		Ui()->DoLabel(&ServersOnline, aBuf, 12.0f, TEXTALIGN_MR, Props);

		// 「梦」人数由分布推送更新，不触发可见索引重建，按当前可见索引实时求和。
		int VisibleQmClients = 0;
		for(const int SortedIndex : s_vVisibleServerIndices)
		{
			const CServerInfo *pServer = ServerBrowser()->SortedGet(SortedIndex);
			if(pServer != nullptr)
				VisibleQmClients += pServer->m_QmClientCount;
		}
		char aQmClientsLabel[48];
		const int QmClientsLabelBytes = str_format(aQmClientsLabel, sizeof(aQmClientsLabel), "%d 梦", VisibleQmClients);
		char aPlayersLabel[64];
		if(m_BrowserVisiblePlayerCount != 1)
			str_format(aPlayersLabel, sizeof(aPlayersLabel), Localize("%d players"), m_BrowserVisiblePlayerCount);
		else
			str_format(aPlayersLabel, sizeof(aPlayersLabel), Localize("%d player"), m_BrowserVisiblePlayerCount);
		str_format(aBuf, sizeof(aBuf), "%s · %s", aQmClientsLabel, aPlayersLabel);
		Props.m_vColorSplits.emplace_back(0, QmClientsLabelBytes, gs_QmClientCountColor);
		Ui()->DoLabel(&PlayersOnline, aBuf, 12.0f, TEXTALIGN_MR, Props);
	}

	// address info
	{
		const CUIRect ServerAddrEditBox = Layout.m_AddressInput;
		DoFieldLabel(Layout.m_AddressLabel, Localize("Server address:"));
		static CLineInput s_ServerAddressInput(g_Config.m_UiServerAddress, sizeof(g_Config.m_UiServerAddress));
		if(Ui()->ActiveItem() == &s_ServerAddressInput)
			s_StatusScrollRegion.AddRect(ServerAddrEditBox, true);
		const IUiContext ServerBrowserAddressCtx = SettingsUiContext("server_browser_address");
		ui_widget::SInputFieldOptions AddressOptions;
		AddressOptions.m_Clearable = true;
		AddressOptions.m_FontSize = 12.0f;
		if(ui_widget::InputField(ServerBrowserAddressCtx, &s_ServerAddressInput, ServerAddrEditBox, AddressOptions).m_Changed)
			m_ServerBrowserShouldRevealSelection = true;
	}

	// buttons
	{
		const CUIRect ButtonRefresh = Layout.m_RefreshButton;
		const CUIRect ButtonConnect = Layout.m_ConnectButton;

		// refresh button
		{
			char aLabelBuf[32] = {0};
			const auto &&RefreshLabelFunc = [this, aLabelBuf]() mutable {
				if(ServerBrowser()->IsRefreshing() || ServerBrowser()->IsGettingServerlist())
					str_format(aLabelBuf, sizeof(aLabelBuf), "%s%s", FONT_ICON_ARROW_ROTATE_RIGHT, FONT_ICON_ELLIPSIS);
				else
					str_copy(aLabelBuf, FONT_ICON_ARROW_ROTATE_RIGHT);
				return aLabelBuf;
			};

			SMenuButtonProperties Props;
			Props.m_HintRequiresStringCheck = true;
			Props.m_HintCanChangePositionOrSize = true;
			Props.m_UseIconFont = true;
			// 工具条按钮是长条控件：端头直接给胶囊档，绘制层按短边一半裁，
			// 与列表胶囊行/输入框外壳同一族圆角。
			Props.m_Rounding = ui_token::radius::PILL;

			static CButtonContainer s_RefreshButton;
			if(Ui()->DoButton_Menu(m_RefreshButton, &s_RefreshButton, RefreshLabelFunc, &ButtonRefresh, Props) || (!Ui()->IsPopupOpen() && (Input()->KeyPress(KEY_F5) || (Input()->KeyPress(KEY_R) && Input()->ModifierIsPressed()))))
			{
				RefreshBrowserTab(true);
			}
		}

		// connect button
		{
			const auto &&ConnectLabelFunc = []() { return FONT_ICON_RIGHT_TO_BRACKET; };

			SMenuButtonProperties Props;
			Props.m_UseIconFont = true;
			Props.m_HintCanChangePositionOrSize = true;
			// 与刷新按钮同一条工具条，圆角同档：长条按钮按胶囊绘制。
			Props.m_Rounding = ui_token::radius::PILL;
			// 连接动作保留绿色语义，颜色改由统一语义色板提供（原为裸字面量 0.5/1.0/0.5）。
			Props.m_Color = ui_token::color::SUCCESS.WithAlpha(0.5f);

			static CButtonContainer s_ConnectButton;
			if(Ui()->DoButton_Menu(m_ConnectButton, &s_ConnectButton, ConnectLabelFunc, &ButtonConnect, Props) || WasListboxItemActivated || (!m_QmOnboardingActive && ServerBrowserShouldConnectOnEnter(Ui()->IsPopupOpen(), TextInputWasActive) && Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER)))
			{
				Connect(g_Config.m_UiServerAddress);
			}
		}
	}
	s_StatusScrollRegion.End();
}

void CMenus::Connect(const char *pAddress)
{
	if(Client()->State() == IClient::STATE_ONLINE && GameClient()->CurrentRaceTime() / 60 >= g_Config.m_ClConfirmDisconnectTime && g_Config.m_ClConfirmDisconnectTime >= 0)
	{
		SetActive(true);
		str_copy(m_aNextServer, pAddress);
		// 连别的服务器会断开当前对局：Cancel/OK + 危险色；确认后由浏览器页轮询去连。
		s_SwitchServerConfirm.Reset();
		s_SwitchServerConfirm.DefaultButtons();
		s_SwitchServerConfirm.m_Tone = CUi::SConfirmPopupContext::ETone::DANGER;
		str_copy(s_SwitchServerConfirm.m_aMessage, Localize("Are you sure that you want to disconnect and switch to a different server?"), sizeof(s_SwitchServerConfirm.m_aMessage));
		Ui()->ShowPopupConfirm(Ui()->MouseX(), Ui()->MouseY(), &s_SwitchServerConfirm);
		s_SwitchServerPending = true;
	}
	else
	{
		Client()->Connect(pAddress);
	}
}

void CMenus::PopupConfirmSwitchServer()
{
	Client()->Connect(m_aNextServer);
}

void CMenus::RenderServerbrowserFilters(CUIRect View)
{
	const float RowHeight = 18.0f;
	View.Margin(5.0f, &View);

	// 预设栏纳入筛选滚动容器，位于顶部，随整体内容滚动。
	CUIRect Button;
	// 长译文或较矮窗口通过整体滚动保留全部筛选项。
	static CScrollRegion s_FilterScrollRegion;
	SQmScrollRequest ScrollRequest;
	ScrollRequest.m_Profile = EQmScrollProfile::SETTINGS_GRID;
	ScrollRequest.m_RowExtent = RowHeight;
	CScrollRegionParams ScrollParams = QmScrollRegionParamsFromPolicy(QmResolveScrollPolicy(ScrollRequest));
	// 工具箱三个页签共用同一档滚动条：非覆盖式，可见轨宽 8，
	// 内容与轨道之间由 margin 天然留出 4 的缝，与服务器列表、好友列表同一口径。
	ApplyBrowserScrollbar(ScrollParams, ui_token::radius::CARD);
	s_FilterScrollRegion.Begin(&View, &ScrollParams);
	const float ContentTop = View.y;
	RenderServerbrowserFilterPresets(View);
	// 表单宽度直接取 Begin() 回写的 clip：轨道占位已经切走一档，这里再减就是双扣。
	RenderServerbrowserFilterForm(View);

	// countries and types filters
	if(ServerBrowser()->CommunityCache().CountriesTypesFilterAvailable())
	{
		// 与国家/模式页签同属一组：补上与上方筛选项一致的分区标题与渐隐分割线。
		char aSectionTitle[64];
		str_format(aSectionTitle, sizeof(aSectionTitle), "%s/%s", Localize("Countries"), Localize("Game mode"));
		const float BodySize = ui_token::server_filter::BODY_FONT_SIZE * CUi::ms_FontmodHeight;
		const float TitleSize = BodySize * ui_token::server_filter::SECTION_TITLE_SCALE;
		View.HSplitTop(ui_token::spacing::MD, nullptr, &View);
		CUIRect SectionTitle;
		View.HSplitTop(std::max(TitleSize, TextRender()->TextBoundingBox(TitleSize, aSectionTitle).m_H), &SectionTitle, &View);
		SLabelProperties SectionProps;
		SectionProps.m_MaxWidth = SectionTitle.w;
		SectionProps.m_EnableWidthCheck = false;
		SectionProps.m_MinimumFontSize = std::min(TitleSize, BodySize);
		SectionProps.SetColor(ui_token::color::TEXT_PRIMARY);
		Ui()->DoLabel(&SectionTitle, aSectionTitle, TitleSize, TEXTALIGN_ML, SectionProps);
		View.HSplitTop(ui_token::spacing::XS, nullptr, &View);
		CUIRect SectionDivider;
		View.HSplitTop(ui_token::server_filter::DIVIDER_HEIGHT, &SectionDivider, &View);
		ui_widget::DrawFadeDivider(Ui(), SectionDivider);
		View.HSplitTop(ui_token::spacing::XS, nullptr, &View);

		const ColorRGBA ColorActive = BrowserOpacityColor(ColorRGBA(0.0f, 0.0f, 0.0f, 0.3f));
		const ColorRGBA ColorInactive = BrowserOpacityColor(ColorRGBA(0.0f, 0.0f, 0.0f, 0.15f));
		// 页签的**选中态**只表达「当前在哪一页」，用主题选中色（强调色派生），与列表行/格、
		// 下拉弹层条目同一份；内容区背板仍用上面那档暗色（它表达的是容器，不是选中）。
		const ColorRGBA TabSelectedColor = Ui()->QmControlTheme().m_Selected;

		CUIRect TabContents, CountriesTab, TypesTab;
		View.HSplitTop(6.0f, nullptr, &View);
		View.HSplitTop(19.0f, &Button, &View);
		// 页签内容区按国家/类型里更高的一档取整数行：末行完整可见，不被裁半行。
		View.HSplitTop(FilterGridExtent(COUNTRY_FILTER_VISIBLE_ROWS, COUNTRY_FILTER_ROW_HEIGHT), &TabContents, &View);
		Button.VSplitMid(&CountriesTab, &TypesTab);
		// 与社区卡片同属工具箱面板内的顶层卡片，圆角跟随面板的 radius::CARD，
		// 否则外缘大圆角里会套一圈更方的小圆角。
		TabContents.Draw(ColorActive, IGraphics::CORNER_B, ui_token::radius::CARD);

		enum EFilterTab
		{
			FILTERTAB_COUNTRIES = 0,
			FILTERTAB_TYPES,
		};
		static EFilterTab s_ActiveTab = FILTERTAB_COUNTRIES;
		const CUIRect aFilterTabSlots[] = {CountriesTab, TypesTab};
		const int Pressed = ui_widget::CapsuleTabBarPressedIndex(TabBarUiContext(), aFilterTabSlots, std::size(aFilterTabSlots), 0.0f);
		if(Pressed >= 0)
			s_ActiveTab = static_cast<EFilterTab>(Pressed);

		// 筛选子页签（国家/类型）切换横滑：页签条不动，只滑内容区。
		static EFilterTab s_PrevFilterTab = FILTERTAB_COUNTRIES;
		static float s_FilterTabDirection = 0.0f;
		if(s_ActiveTab != s_PrevFilterTab)
		{
			s_FilterTabDirection = ResolveUiSwitchDirection(GameClient()->UiRuntimeV2()->AnimRuntime(), UiAnimNodeKey("browser_filter_tab_switch"), s_FilterTabDirection, s_ActiveTab > s_PrevFilterTab ? 1.0f : -1.0f);
			TriggerUiSwitchAnimation(UiAnimNodeKey("browser_filter_tab_switch"), ui_token::motion::TAB_SWITCH.m_DurationSec);
			s_PrevFilterTab = s_ActiveTab;
		}
		const float TransitionStrength = ReadUiSwitchAnimation(UiAnimNodeKey("browser_filter_tab_switch"));
		const bool TransitionActive = TransitionStrength > 0.0f && s_FilterTabDirection != 0.0f;
		const float TransitionAlpha = UiSwitchAnimationAlpha(TransitionStrength);

		static CButtonContainer s_CountriesButton;
		DoButton_MenuTab(&s_CountriesButton, Localize("Countries"), s_ActiveTab == FILTERTAB_COUNTRIES, &CountriesTab, IGraphics::CORNER_TL, nullptr, &ColorInactive, &TabSelectedColor, nullptr, ui_token::radius::MENU);

		static CButtonContainer s_TypesButton;
		DoButton_MenuTab(&s_TypesButton, Localize("Types"), s_ActiveTab == FILTERTAB_TYPES, &TypesTab, IGraphics::CORNER_TR, nullptr, &ColorInactive, &TabSelectedColor, nullptr, ui_token::radius::MENU);

		CUIRect AnimatedTabContents = TabContents;
		CUiScopedPointerInputSuppression ContentInputSuppression(Ui(), TransitionActive);
		if(TransitionActive)
		{
			ApplyUiSwitchOffset(AnimatedTabContents, TransitionStrength, s_FilterTabDirection, false, 0.08f, 24.0f, 120.0f);
			Ui()->ClipEnable(&TabContents);
		}
		if(s_ActiveTab == FILTERTAB_COUNTRIES)
			RenderServerbrowserCountriesFilter(AnimatedTabContents);
		else
			RenderServerbrowserTypesFilter(AnimatedTabContents);
		if(TransitionActive)
		{
			Ui()->ClipDisable();
			if(TransitionAlpha > 0.0f)
				DrawUiSwitchTransitionOverlay(TabContents, BrowserOpacityColor(ColorRGBA(0.0f, 0.0f, 0.0f, TransitionAlpha)));
		}
	}

	s_FilterScrollRegion.AddRect({View.x, ContentTop, View.w, std::max(0.0f, View.y - ContentTop)});
	s_FilterScrollRegion.End();
}

void CMenus::SyncServerBrowserSearchInputs()
{
	if(m_ServerBrowserSearchInput.GetString() != nullptr)
		m_ServerBrowserSearchInput.Set(g_Config.m_BrFilterString);
	if(m_ServerBrowserExcludeInput.GetString() != nullptr)
		m_ServerBrowserExcludeInput.Set(g_Config.m_BrExcludeString);
	if(m_ServerBrowserAddressFilterInput.GetString() != nullptr)
		m_ServerBrowserAddressFilterInput.Set(g_Config.m_BrFilterServerAddress);
}

void CMenus::ResetServerbrowserFilters()
{
	// 重置到当前默认预设（默认可在预设栏中保存修改，初始为全空筛选）。
	QmServerFilter::SServerBrowserFilterPreset DefaultPreset;
	std::vector<QmServerFilter::SServerBrowserFilterPreset> vUserPresets;
	QmServerFilter::DeserializePresets(g_Config.m_QmServerFilterPresets, DefaultPreset, vUserPresets);
	const bool WasIndicatingFinished = g_Config.m_BrIndicateFinished != 0;
	QmServerFilter::ApplyToConfig(DefaultPreset, g_Config);
	m_ServerFilterSelectedPreset = 0;
	SyncServerBrowserSearchInputs();

	if(g_Config.m_UiPage != PAGE_LAN)
	{
		if(g_Config.m_UiPage == PAGE_INTERNET || g_Config.m_UiPage == PAGE_FAVORITES)
		{
			ServerBrowser()->CommunitiesFilter().Clear();
		}
		ServerBrowser()->CountriesFilter().Clear();
		ServerBrowser()->TypesFilter().Clear();
		UpdateCommunityCache(true);
	}

	if(WasIndicatingFinished != (g_Config.m_BrIndicateFinished != 0))
		ServerBrowser()->Refresh(ServerBrowser()->GetCurrentType());
	Client()->ServerBrowserUpdate();
}

void CMenus::RenderServerbrowserDDNetFilter(CUIRect View,
	IFilterList &Filter,
	float RowHeight, int MaxItems, int ItemsPerRow,
	CScrollRegion &ScrollRegion, std::vector<unsigned char> &vItemIds,
	bool UpdateCommunityCacheOnChange,
	const std::function<const char *(int ItemIndex)> &GetItemName,
	const std::function<void(int ItemIndex, CUIRect Item, const void *pItemId, bool Active)> &RenderItem)
{
	vItemIds.resize(MaxItems);

	// 胶囊格：行高/行距/圆角/左右内退全部走列表 token，与设置页胶囊行同一套。
	// 悬浮/选中是整格胶囊（含格间半档行距），文字与图标排在内退后的内容区上。
	const float RowSpacing = ui_token::list::ROW_SPACING;
	const float RowStep = RowHeight + RowSpacing;
	const float CellRadius = ui_token::list::RowRadius(RowHeight);
	// 行内左右内退：单列整行走 token 全量内退（文字不再贴胶囊左缘）；多列网格的格子
	// 只有几十像素宽，全量内退会把旗标/文字挤小，按更小的一档收敛，格子边界仍由胶囊给出。
	const float TokenRowInsetX = ui_token::list::RowInsetX(RowHeight * CUi::ms_FontmodHeight);
	const float ContentInsetX = ItemsPerRow > 1 ? std::min(TokenRowInsetX, ui_token::spacing::XS) : TokenRowInsetX;
	// 容器内边距：与 CListBox 同一条 token（按行高分档，网格不大所以落在 XS/SM）。
	// 四边都内缩——首/末列与首/末行的胶囊不再压在容器圆角上，格子与容器边缘之间
	// 有可见留白（实机反馈：上下左右边距都得做，但不必太大）。
	const float Padding = ui_token::list::ContainerPadding(RowHeight);
	// 只按整数行开口：滚动视口边界落在行与行的缝隙里，首/末行不会被裁成半个胶囊。
	const int VisibleGridRows = std::max(1, (int)std::floor((std::max(0.0f, View.h - 2.0f * Padding) - RowHeight - RowSpacing * 0.5f) / RowStep) + 1);
	// 容器总高 = 整数行内容 + 上下两档内边距（调用点测高用 FilterGridExtent 同一条公式）。
	View.h = std::min(View.h, VisibleGridRows * RowStep + 2.0f * Padding);
	// 行区排在内边距内侧：滚动区、格宽、左右内退都从这条线开始算。
	CUIRect Layout = View;
	Layout.x += Padding;
	Layout.w = std::max(0.0f, Layout.w - 2.0f * Padding);
	Layout.y += Padding;
	Layout.h = std::max(0.0f, Layout.h - 2.0f * Padding);

	SQmScrollRequest ScrollRequest;
	ScrollRequest.m_Profile = EQmScrollProfile::FILTER_GRID;
	ScrollRequest.m_RowExtent = RowStep;
	ScrollRequest.m_RowsPerStep = 2;
	const SQmResolvedScrollPolicy ScrollPolicy = QmResolveScrollPolicy(ScrollRequest);
	CScrollRegionParams ScrollParams = QmScrollRegionParamsFromPolicy(ScrollPolicy);
	// 这三张胶囊网格（社区 / 国家 / 模式）固定可见行数、内容本来就放得下：不画轨道
	// （回到 FILTER_GRID policy 的 HIDDEN 默认），也不为轨道让位。上一轮为了修
	// 「轨道隐形」把它们强制改成常显轨道，结果最右一列格子反被轨道压住。
	// 滚轮滚动能力保留；宽度直接取外层面板的内容宽（已扣面板轨道让位），
	// 所以格子右缘不会伸到面板轨道下面。
	ScrollParams.m_HideScrollbar = true;
	ScrollRegion.Begin(&Layout, &ScrollParams);

	CUIRect Row;
	int ColumnIndex = 0;
	for(int ItemIndex = 0; ItemIndex < MaxItems; ++ItemIndex)
	{
		CUIRect Cell;
		if(ColumnIndex == 0)
			Layout.HSplitTop(RowStep, &Row, &Layout);
		Cell = {Row.x + ColumnIndex * (Row.w / ItemsPerRow), Row.y + RowSpacing * 0.5f, Row.w / ItemsPerRow, RowHeight};
		ColumnIndex = (ColumnIndex + 1) % ItemsPerRow;
		if(!ScrollRegion.AddRect(Cell))
			continue;

		const void *pItemId = &vItemIds[ItemIndex];
		const char *pName = GetItemName(ItemIndex);
		const bool Active = !Filter.Filtered(pName);
		CUiScopedGaussianBlurSuppression GaussianBlurSuppression(Ui());

		const int Click = Ui()->DoButtonLogic(pItemId, 0, &Cell, BUTTONFLAG_ALL);
		if(Click == 1 || Click == 2)
		{
			// left/right click to toggle filter
			if(Filter.Empty())
			{
				if(Click == 1)
				{
					// Left click: when all are active, only activate one and none
					for(int j = 0; j < MaxItems; ++j)
					{
						if(const char *pItemName = GetItemName(j);
							j != ItemIndex &&
							!((&Filter == &ServerBrowser()->CountriesFilter() && str_comp(pItemName, IServerBrowser::COMMUNITY_COUNTRY_NONE) == 0) ||
								(&Filter == &ServerBrowser()->TypesFilter() && str_comp(pItemName, IServerBrowser::COMMUNITY_TYPE_NONE) == 0)))
							Filter.Add(pItemName);
					}
				}
				else if(Click == 2)
				{
					// Right click: when all are active, only deactivate one
					if(MaxItems >= 2)
					{
						Filter.Add(GetItemName(ItemIndex));
					}
				}
			}
			else
			{
				bool AllFilteredExceptUs = true;
				for(int j = 0; j < MaxItems; ++j)
				{
					if(const char *pItemName = GetItemName(j);
						j != ItemIndex && !Filter.Filtered(pItemName) &&
						!((&Filter == &ServerBrowser()->CountriesFilter() && str_comp(pItemName, IServerBrowser::COMMUNITY_COUNTRY_NONE) == 0) ||
							(&Filter == &ServerBrowser()->TypesFilter() && str_comp(pItemName, IServerBrowser::COMMUNITY_TYPE_NONE) == 0)))
					{
						AllFilteredExceptUs = false;
						break;
					}
				}
				// When last one is removed, re-enable all currently selectable items.
				// Don't use Clear, to avoid enabling also currently unselectable items.
				if(AllFilteredExceptUs && Active)
				{
					for(int j = 0; j < MaxItems; ++j)
					{
						Filter.Remove(GetItemName(j));
					}
				}
				else if(Active)
				{
					Filter.Add(pName);
				}
				else
				{
					Filter.Remove(pName);
				}
			}

			Client()->ServerBrowserUpdate();
			if(UpdateCommunityCacheOnChange)
				UpdateCommunityCache(true);
		}
		else if(Click == 3)
		{
			// middle click to reset (re-enable all currently selectable items)
			for(int j = 0; j < MaxItems; ++j)
			{
				Filter.Remove(GetItemName(j));
			}
			Client()->ServerBrowserUpdate();
			if(UpdateCommunityCacheOnChange)
				UpdateCommunityCache(true);
		}

		// 内容区左右内退由列表 token 派生：图标、旗标、文字都排在这里，
		// 不再靠各列表自己写 +2/-2 像素补偿；悬浮胶囊仍按整格绘制。
		CUIRect Content = Cell;
		Content.VMargin(std::min(ContentInsetX, std::max(0.0f, Cell.w * 0.5f)), &Content);
		if(Ui()->HotItem() == pItemId && !ScrollRegion.Animating())
		{
			// 悬浮是整格胶囊，只填充不描边：白色描边只属于卡片内的小控件，列表行/格不用。
			// 填充取主题选中色（与 CListBox 的选中/悬浮同一份 m_Selected，alpha 0.22），
			// 不掺白色 token、也不乘任何系数；更不能过 BrowserOpacityColor——那是背板
			// 与描边的表面染色，会把 alpha 再乘一档 qm_ui_opacity（默认 12%），
			// 悬浮因此几乎看不出来。
			const ColorRGBA HoverFill = Ui()->QmControlTheme().m_Selected;
			DrawRoundedSurface(Ui(), Cell, HoverFill.WithAlpha(HoverFill.a * Ui()->ControlAlphaScale()), ColorRGBA(), CellRadius);
		}
		RenderItem(ItemIndex, Content, pItemId, Active);
	}

	ScrollRegion.End();
}

void CMenus::RenderServerbrowserCommunitiesFilter(CUIRect View, const float ExpandT)
{
	CUIRect Tab;
	View.HSplitTop(ui_token::server_browser::COMMUNITY_FILTER_TITLE_HEIGHT, &Tab, &View);
	const bool CollapsedTarget = g_Config.m_QmBrowserCommunitiesCollapsed != 0;
	const bool BodyVisible = ExpandT > 0.001f;
	// 社区卡片是工具箱面板内部的顶层卡片，圆角必须与面板自身（radius::CARD）
	// 一致，否则外缘大圆角里会套一圈明显更方的小圆角。
	Tab.Draw(BrowserOpacityColor(ui_token::color::SURFACE_SUBHEADER.WithAlpha(0.3f)), BodyVisible ? IGraphics::CORNER_T : IGraphics::CORNER_ALL, ui_token::radius::CARD);
	Ui()->DoLabel(&Tab, Localize("Communities"), 12.0f, TEXTALIGN_MC);

	CUIRect CollapseButton = Tab;
	CollapseButton.VSplitRight(ui_token::server_browser::COMMUNITY_FILTER_TITLE_HEIGHT, nullptr, &CollapseButton);
	CollapseButton.Margin(2.0f, &CollapseButton);
	static CButtonContainer s_CommunityCollapseButton;
	IUiContext CollapseCtx = ui_widget::ControlContext(Ui());
	CollapseCtx.m_pTooltips = &GameClient()->m_Tooltips;
	RenderSettingsCardCollapseButton(CollapseCtx, CollapseButton, CollapsedTarget, 1.0f, &s_CommunityCollapseButton);
	if(Ui()->DoButtonLogic(&s_CommunityCollapseButton, 0, &CollapseButton, BUTTONFLAG_LEFT))
		g_Config.m_QmBrowserCommunitiesCollapsed = CollapsedTarget ? 0 : 1;

	if(!BodyVisible)
		return;

	View.Draw(BrowserOpacityColor(ui_token::color::SURFACE_SUBHEADER), IGraphics::CORNER_B, ui_token::radius::CARD);

	const int MaxEntries = ServerBrowser()->Communities().size();
	if(MaxEntries == 0)
	{
		CUIRect ErrorLabel;
		View.Margin(5.0f, &ErrorLabel);
		SLabelProperties ErrorLabelProps;
		ErrorLabelProps.m_MaxWidth = ErrorLabel.w;
		ErrorLabelProps.SetColor(ColorRGBA(1.0f, 0.0f, 0.0f, 1.0f));
		Ui()->DoLabel(&ErrorLabel, Localize("Error loading communities"), 10.0f, TEXTALIGN_MC, ErrorLabelProps);
		return;
	}

	// 高度动画按真实高度裁剪，不把四行内容重新压缩成更少行：展开时从上往下
	// 露出原有的四行卡片，收起时再反向裁掉，行几何在整个过渡里保持稳定。
	const CUIRect VisibleBody = View;
	CUIRect ContentView = View;
	ContentView.h = FilterGridExtent(ui_token::server_browser::COMMUNITY_FILTER_VISIBLE_ROWS, ui_token::server_browser::COMMUNITY_FILTER_ROW_HEIGHT);
	Ui()->ClipEnable(&VisibleBody);
	CUiScopedPointerInputSuppression InputSuppression(Ui(), ExpandT < 0.999f);

	const int EntriesPerRow = 1;

	static CScrollRegion s_ScrollRegion;
	static std::vector<unsigned char> s_vItemIds;
	static std::vector<unsigned char> s_vFavoriteButtonIds;
	// 每个社区格独立计时入场，避免与服务器行/页签里同一社区图标的持续渲染互相抢占。
	static std::vector<SCountryFlagCellEntryState> s_vCommunityIconEntryStates;
	static std::vector<uint64_t> s_vCommunityIconEntryKeys;
	s_vCommunityIconEntryStates.resize(MaxEntries);
	s_vCommunityIconEntryKeys.resize(MaxEntries);

	const float RowHeight = ui_token::server_browser::COMMUNITY_FILTER_ROW_HEIGHT;

	const auto &&GetItemName = [&](int ItemIndex) {
		return ServerBrowser()->Communities()[ItemIndex].Id();
	};
	const auto &&RenderItem = [&](int ItemIndex, CUIRect Item, const void *pItemId, bool Active) {
		const auto &Community = ServerBrowser()->Communities()[ItemIndex];
		const float Alpha = ((Active ? 0.9f : 0.2f) + (Ui()->HotItem() == pItemId ? 0.1f : 0.0f)) * Ui()->ControlAlphaScale();

		// 内容区已含胶囊行的左右内退，这里只排图标、名称、人数与收藏星：
		// 星标右缘、人数与图标都跟着内容区走，不再手写 +2/-1 像素补偿。
		CUIRect Icon, NameLabel, PlayerCountIcon, PlayerCountLabel, FavoriteButton;
		Item.VSplitRight(Item.h, &Item, &FavoriteButton);
		Item.VSplitLeft(Item.h * 2.0f, &Icon, &NameLabel);
		NameLabel.VSplitLeft(ui_token::control::IconTextGap(NameLabel.h), nullptr, &NameLabel);
		NameLabel.VSplitRight(8.0f, &NameLabel, &PlayerCountIcon);
		NameLabel.VSplitRight(25.0f, &NameLabel, &PlayerCountLabel);

		const char *pItemName = Community.Id();
		const CCommunityIcon *pIcon = m_CommunityIcons.Find(pItemName);
		if(pIcon != nullptr)
		{
			const uint64_t IconKey = static_cast<uint64_t>(str_quickhash(pItemName));
			if(s_vCommunityIconEntryKeys[ItemIndex] != IconKey)
			{
				s_vCommunityIconEntryKeys[ItemIndex] = IconKey;
				s_vCommunityIconEntryStates[ItemIndex] = SCountryFlagCellEntryState{};
			}
			// RenderItem 只在 AddRect 判定可见后调用，这里传入的可见性为真。
			const int64_t IconEntryStart = ResolveCountryFlagCellEntryStart(s_vCommunityIconEntryStates[ItemIndex], true, Ui()->MeasurementOnly(), time_get(), time_freq());
			m_CommunityIcons.Render(pIcon, Icon, Active, Ui()->ControlAlphaScale(), IconEntryStart);
		}

		TextRender()->TextColor(BrowserTextColor().WithAlpha(Alpha));
		Ui()->DoLabel(&NameLabel, Community.Name(), NameLabel.h * CUi::ms_FontmodHeight, TEXTALIGN_ML);
		char aNumPlayersLabel[8];
		str_format(aNumPlayersLabel, sizeof(aNumPlayersLabel), "%d", Community.NumPlayers());
		Ui()->DoLabel(&PlayerCountLabel, aNumPlayersLabel, 7.0f, TEXTALIGN_MR);
		TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
		Ui()->DoLabel_QmIcon(&PlayerCountIcon, EQmIcon::USER, FONT_ICON_USER, 7.0f, TEXTALIGN_MC);
		TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
		TextRender()->TextColor(BrowserTextColor());

		const bool Favorite = ServerBrowser()->FavoriteCommunitiesFilter().Filtered(pItemName);
		if(DoButton_Favorite(&s_vFavoriteButtonIds[ItemIndex], pItemId, Favorite, &FavoriteButton))
		{
			if(Favorite)
			{
				ServerBrowser()->FavoriteCommunitiesFilter().Remove(pItemName);
			}
			else
			{
				ServerBrowser()->FavoriteCommunitiesFilter().Add(pItemName);
			}
		}
		GameClient()->m_Tooltips.DoToolTip(&s_vFavoriteButtonIds[ItemIndex], &FavoriteButton,
			Favorite ? Localize("Click to remove this community from favorites") : Localize("Click to add this community to favorites"));
	};

	s_vFavoriteButtonIds.resize(MaxEntries);
	RenderServerbrowserDDNetFilter(ContentView, ServerBrowser()->CommunitiesFilter(), RowHeight, MaxEntries, EntriesPerRow, s_ScrollRegion, s_vItemIds, true, GetItemName, RenderItem);
	Ui()->ClipDisable();
}

void CMenus::RenderServerbrowserCountriesFilter(CUIRect View)
{
	const int MaxEntries = ServerBrowser()->CommunityCache().SelectableCountries().size();
	const int EntriesPerRow = MaxEntries > 8 ? 5 : 4;

	static CScrollRegion s_ScrollRegion;
	static std::vector<unsigned char> s_vItemIds;
	// 国家筛选卡也按格子维护国旗入场周期，避免依赖共享 CCountryFlag 的最近渲染时间。
	static std::vector<SCountryFlagCellEntryState> s_vFlagEntryStates;
	static std::vector<uint64_t> s_vFlagEntryKeys;
	s_vFlagEntryStates.resize(MaxEntries);
	s_vFlagEntryKeys.resize(MaxEntries);

	const float RowHeight = COUNTRY_FILTER_ROW_HEIGHT;

	const auto &&GetItemName = [&](int ItemIndex) {
		return ServerBrowser()->CommunityCache().SelectableCountries()[ItemIndex]->Name();
	};
	const auto &&RenderItem = [&](int ItemIndex, CUIRect Item, const void *pItemId, bool Active) {
		// 旗帜保持 2:1，在内容区里居中；内容区由胶囊行的左右内退派生，
		// 内退吃掉宽度时旗帜等比缩小而不是压扁。
		const float FlagWidth = std::min(Item.w, Item.h * 2.0f);
		const float FlagHeight = std::min(Item.h, FlagWidth * 0.5f);
		CUIRect FlagRect{Item.x + (Item.w - FlagWidth) * 0.5f, Item.y + (Item.h - FlagHeight) * 0.5f, FlagWidth, FlagHeight};
		const auto *pCountry = ServerBrowser()->CommunityCache().SelectableCountries()[ItemIndex];
		const uint64_t FlagKey = static_cast<uint64_t>(str_quickhash(pCountry->Name())) * 1099511628211ULL + static_cast<uint64_t>(pCountry->FlagId());
		if(s_vFlagEntryKeys[ItemIndex] != FlagKey)
		{
			s_vFlagEntryKeys[ItemIndex] = FlagKey;
			s_vFlagEntryStates[ItemIndex] = SCountryFlagCellEntryState{};
		}
		// RenderItem 只在 AddRect 判定可见后调用，这里传入的可见性为真。
		const int64_t FlagEntryStart = ResolveCountryFlagCellEntryStart(s_vFlagEntryStates[ItemIndex], true, Ui()->MeasurementOnly(), time_get(), time_freq());
		GameClient()->m_CountryFlags.Render(pCountry->FlagId(), ColorRGBA(1.0f, 1.0f, 1.0f, ((Active ? 0.9f : 0.2f) + (Ui()->HotItem() == pItemId ? 0.1f : 0.0f)) * Ui()->ControlAlphaScale()), FlagRect.x, FlagRect.y, FlagRect.w, FlagRect.h, FlagEntryStart);
	};

	RenderServerbrowserDDNetFilter(View, ServerBrowser()->CountriesFilter(), RowHeight, MaxEntries, EntriesPerRow, s_ScrollRegion, s_vItemIds, false, GetItemName, RenderItem);
}

void CMenus::RenderServerbrowserTypesFilter(CUIRect View)
{
	const int MaxEntries = ServerBrowser()->CommunityCache().SelectableTypes().size();
	const int EntriesPerRow = 3;

	static CScrollRegion s_ScrollRegion;
	static std::vector<unsigned char> s_vItemIds;

	const float RowHeight = TYPE_FILTER_ROW_HEIGHT;

	const auto &&GetItemName = [&](int ItemIndex) {
		return ServerBrowser()->CommunityCache().SelectableTypes()[ItemIndex]->Name();
	};
	const auto &&RenderItem = [&](int ItemIndex, CUIRect Item, const void *pItemId, bool Active) {
		const float Alpha = ((Active ? 0.9f : 0.2f) + (Ui()->HotItem() == pItemId ? 0.1f : 0.0f)) * Ui()->ControlAlphaScale();
		TextRender()->TextColor(BrowserTextColor().WithAlpha(Alpha));
		Ui()->DoLabel(&Item, GetItemName(ItemIndex), Item.h * CUi::ms_FontmodHeight, TEXTALIGN_MC);
		TextRender()->TextColor(BrowserTextColor());
	};

	RenderServerbrowserDDNetFilter(View, ServerBrowser()->TypesFilter(), RowHeight, MaxEntries, EntriesPerRow, s_ScrollRegion, s_vItemIds, false, GetItemName, RenderItem);
}

CUi::EPopupMenuFunctionResult CMenus::PopupCountrySelection(void *pContext, CUIRect View, bool Active)
{
	SPopupCountrySelectionContext *pPopupContext = static_cast<SPopupCountrySelectionContext *>(pContext);
	CMenus *pMenus = pPopupContext->m_pMenus;
	CUi *pUi = pMenus->Ui();

	static CListBox s_ListBox;
	static int64_t s_PopupOpenTime = 0;
	static std::string s_LastFilter;
	s_ListBox.SetActive(Active);
	s_ListBox.SetWheelOwnerPriority(EUiWheelOwnerPriority::POPUP);
	s_ListBox.SetScrollProfile(EQmScrollProfile::SETTINGS_GRID);
	// 选中填充（主题选中色）与悬停填充都由 CListBox 的胶囊格轨道统一绘制，
	// 与下拉弹层条目同源；这里不再覆盖颜色，也不补描边。
	// 多列网格也走胶囊格：行距、左右内退和单列胶囊行同一套；圆角由调用点显式
	// 传给 DoNextItem——组件对 ItemsPerRow > 1 默认仍取小圆角（多列网格的旧观感）。
	// 行距并进行高：组件的自动行距在 ItemsPerRow > 1 时按每个格子推进一格
	// （一格一行的 N 倍），网格行距会随列数放大；这里自己按行步进，网格才是
	// 严格 N 行 × 行步进，滚动条高度和实际行位一致。
	const float FlagCellHeight = 44.0f;
	const float FlagCellStep = FlagCellHeight + ui_token::list::ROW_SPACING;
	const float FlagCellRadius = ui_token::list::RowRadius(FlagCellHeight);
	s_ListBox.SetCapsuleRows(10.0f);
	// 容器内边距：格子与弹层容器四边留白，选中/悬浮胶囊不再压在圆角上（与列表同一能力）。
	s_ListBox.SetContainerPadding(ui_token::list::ContainerPadding(FlagCellHeight));
	s_ListBox.DoAutoSpacing(0.0f);
	s_ListBox.SetItemSelectionInset(ui_token::list::ROW_SPACING * 0.5f);

	if(pPopupContext->m_New)
	{
		pPopupContext->m_New = false;
		pPopupContext->m_FilterInput.Clear();
		s_ListBox.ScrollToSelected();
		s_PopupOpenTime = time_get();
		s_LastFilter.clear();
	}
	else if(s_LastFilter != pPopupContext->m_FilterInput.GetString())
	{
		s_LastFilter = pPopupContext->m_FilterInput.GetString();
		s_PopupOpenTime = time_get();
	}

	IUiContext HeaderCtx;
	HeaderCtx.m_pUi = pUi;
	static ui_widget::SSecondaryPanelLabel s_Title;
	static CButtonContainer s_CloseButton;
	ui_widget::CSecondaryPanel Panel(HeaderCtx, View, Active, ui_widget::ResolveSecondaryPanelMetrics(pUi->Screen()->w), {});
	if(Panel.Header(s_Title, s_CloseButton, Localize("Choose country flag")))
		return CUi::POPUP_CLOSE_CURRENT_AND_DESCENDANTS;
	CUIRect SearchRect, GridArea = Panel.ContentRect();
	const SSettingsContentMetrics Metrics = ResolveSettingsContentMetrics(pUi->Screen()->w);
	GridArea.HSplitTop(Metrics.m_LineHeight, &SearchRect, &GridArea);
	GridArea.HSplitTop(Metrics.m_LineSpacing, nullptr, &GridArea);

	IUiContext SearchCtx;
	SearchCtx.m_pUi = pUi;
	SearchCtx.m_pAnim = &pMenus->GameClient()->UiRuntimeV2()->AnimRuntime();
	SearchCtx.m_pTree = &pMenus->GameClient()->UiRuntimeV2()->Tree();
	SearchCtx.m_ScopeHash = MakeUiScopeHash("browser_country_flag_popup_search");
	SearchCtx.m_FrameDt = pMenus->GameClient()->UiRuntimeV2()->FrameDt();
	ui_widget::SInputFieldOptions SearchOptions;
	SearchOptions.m_Mode = ui_widget::EInputFieldMode::SEARCH;
	SearchOptions.m_pPlaceholder = Localize("Search country flag…");
	SearchOptions.m_Clearable = true;
	ui_widget::InputField(SearchCtx, &pPopupContext->m_FilterInput, SearchRect, SearchOptions);

	struct SFilteredFlag
	{
		const CCountryFlags::CCountryFlag *m_pEntry;
		std::optional<std::pair<int, int>> m_Match;
	};
	static std::vector<SFilteredFlag> s_vFiltered;
	s_vFiltered.clear();
	for(size_t i = 0; i < pMenus->GameClient()->m_CountryFlags.Num(); ++i)
	{
		const CCountryFlags::CCountryFlag &Entry = pMenus->GameClient()->m_CountryFlags.GetByIndex(i);
		if(!pPopupContext->m_FilterInput.IsEmpty())
		{
			const char *pMatchEnd = nullptr;
			const char *pMatchStart = str_utf8_find_nocase(Entry.m_aCountryCodeString, pPopupContext->m_FilterInput.GetString(), &pMatchEnd);
			if(pMatchStart != nullptr)
			{
				s_vFiltered.push_back({&Entry, std::make_pair((int)(pMatchStart - Entry.m_aCountryCodeString), (int)(pMatchEnd - pMatchStart))});
			}
		}
		else
		{
			s_vFiltered.push_back({&Entry, std::nullopt});
		}
	}

	const int Columns = std::clamp((int)(GridArea.w / 54.0f), 1, 14);
	int SelectedIndex = -1;
	for(size_t i = 0; i < s_vFiltered.size(); ++i)
	{
		if(s_vFiltered[i].m_pEntry->m_CountryCode == pPopupContext->m_Selection)
		{
			SelectedIndex = (int)i;
			break;
		}
	}

	// 整数行：可见行由可用高度收敛，最后一行完整可见；列表再高也不越出内容区。
	// 可见行按「可用高 − 上下两档内边距」取整：内边距不会挤掉一行。
	s_ListBox.SetVisibleRowRange(1, std::max(1, (int)std::floor(std::max(0.0f, GridArea.h - 2.0f * ui_token::list::ContainerPadding(FlagCellHeight)) / FlagCellStep)));
	s_ListBox.DoStart(FlagCellStep, s_vFiltered.size(), Columns, 1, SelectedIndex, &GridArea, false);

	for(size_t i = 0; i < s_vFiltered.size(); ++i)
	{
		const SFilteredFlag &Filtered = s_vFiltered[i];
		const CCountryFlags::CCountryFlag *pEntry = Filtered.m_pEntry;
		const bool IsSelected = pEntry->m_CountryCode == pPopupContext->m_Selection;
		const CListboxItem Item = s_ListBox.DoNextItem(pEntry, IsSelected, FlagCellRadius);
		if(!Item.m_Visible)
			continue;

		// 选中填充与白色细描边都由 CListBox 的胶囊格轨道绘制（行内内缩给出格间缝隙），
		// 这里不再补第二层描边；描边圆角随 FlagCellRadius 与胶囊格同档。
		// 内容区已含胶囊格的左右内退：旗标与国码都排在这里，纵向让 5 给上下呼吸。
		const CUIRect CellContent = Item.m_ContentRect;
		CUIRect FlagRect, Label;
		CellContent.HMargin(5.0f, &FlagRect);
		FlagRect.HSplitBottom(12.0f, &FlagRect, &Label);
		Label.HSplitTop(2.0f, nullptr, &Label);
		const float FlagWidth = std::min(CellContent.w, FlagRect.h * 2.0f);
		const float FlagHeight = FlagWidth * 0.5f;
		FlagRect = {CellContent.x + (CellContent.w - FlagWidth) * 0.5f, FlagRect.y + (FlagRect.h - FlagHeight) * 0.5f, FlagWidth, FlagHeight};
		int64_t FlagAnimStartTime = s_PopupOpenTime;
		if(s_PopupOpenTime > 0)
		{
			const int Col = (int)(i % Columns);
			const int Row = (int)(i / Columns) % 6;
			const float StaggerDelay = Col * 0.006f + Row * 0.015f;
			FlagAnimStartTime = s_PopupOpenTime + (int64_t)(StaggerDelay * time_freq());
		}
		pMenus->GameClient()->m_CountryFlags.Render(pEntry->m_CountryCode, ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f), FlagRect.x, FlagRect.y, FlagRect.w, FlagRect.h, FlagAnimStartTime);

		SLabelProperties Props;
		if(Filtered.m_Match.has_value())
		{
			const auto [MatchStart, MatchLen] = Filtered.m_Match.value();
			Props.m_vColorSplits.emplace_back(MatchStart, MatchLen, ui_token::color::ACCENT_PRIMARY);
		}
		pUi->DoLabel(&Label, pEntry->m_aCountryCodeString, 10.0f, TEXTALIGN_MC, Props);
	}

	const int NewSelected = s_ListBox.DoEnd();
	if(NewSelected >= 0 && (size_t)NewSelected < s_vFiltered.size())
	{
		pPopupContext->m_Selection = s_vFiltered[NewSelected].m_pEntry->m_CountryCode;
	}
	if(s_ListBox.WasItemSelected() || s_ListBox.WasItemActivated())
	{
		g_Config.m_BrFilterCountry = 1;
		g_Config.m_BrFilterCountryIndex = pPopupContext->m_Selection;
		pMenus->Client()->ServerBrowserUpdate();
		return CUi::POPUP_CLOSE_CURRENT;
	}

	return CUi::POPUP_KEEP_OPEN;
}

// 本地时间状态机：折叠/展开这类「按帧时间推进」的过渡只在这里有一份缓动
// （0.15s + smoothstep），好友分类表头与服务器信息页「暴露 IP」行共用同一套。
//
// 关键约束：只有交互趟能推进（Retarget），背景/出图趟（RenderOnly）与测量趟
// （MeasurementOnly，是 RenderOnly 的子集）只读 Current()。菜单一帧里会被渲染
// 不止一趟，上一版把记账放在所有趟里：非交互趟的闸门收起时直接把 m_From/m_To
// 推到目标，等交互趟再来时 Current() 已经是终点——动画被吃掉，只剩瞬变。
static constexpr float LOCAL_EASED_PROGRESS_SEC = 0.15f;

static constexpr float LocalEasedSmoothstep(float Progress)
{
	return Progress * Progress * (3.0f - 2.0f * Progress);
}

// (from, to, startTick, now, freq) → 当前进度。纯函数：不碰任何静态状态，
// 起止点、半程与越界钳制都在下面用 static_assert 自检（等价于单元测试，
// 不需要额外测试文件）。
static constexpr float ResolveLocalEasedProgress(float From, float To, int64_t StartTick, int64_t Now, int64_t Freq)
{
	if(From == To || Freq <= 0)
		return To;
	const float ElapsedSec = (float)(Now - StartTick) / (float)Freq;
	const float Progress = std::clamp(ElapsedSec / LOCAL_EASED_PROGRESS_SEC, 0.0f, 1.0f);
	return From + (To - From) * LocalEasedSmoothstep(Progress);
}

// 推进条件：只有交互趟、且目标真的变了，才允许重起一段过渡。
static constexpr bool LocalEasedProgressShouldRetarget(bool InteractivePass, float CurrentTo, float Target)
{
	return InteractivePass && CurrentTo != Target;
}

// 下面这几条 static_assert 就是这条状态机的「单元测试」：起止点、半程与越界钳制，
// 外加「非交互趟不推进」的闸门。消息保持 ASCII——本工程 MSVC 主目标没开 /utf-8，
// 中文只出现在注释里。
static_assert(!LocalEasedProgressShouldRetarget(false, 0.0f, 1.0f), "background/measurement pass must not advance the transition");
static_assert(!LocalEasedProgressShouldRetarget(false, 1.0f, 0.0f), "background/measurement pass must not advance the transition");
static_assert(LocalEasedProgressShouldRetarget(true, 0.0f, 1.0f), "interactive pass must restart the transition when the target changes");
static_assert(!LocalEasedProgressShouldRetarget(true, 1.0f, 1.0f), "unchanged target must not restart the transition");
static_assert(ResolveLocalEasedProgress(0.0f, 1.0f, 0, 0, 1000) == 0.0f, "progress must start at From");
static_assert(ResolveLocalEasedProgress(0.0f, 1.0f, 0, 150, 1000) == 1.0f, "progress must reach To after one duration");
static_assert(ResolveLocalEasedProgress(0.0f, 1.0f, 0, 500, 1000) == 1.0f, "progress must clamp to To past the duration");
static_assert(ResolveLocalEasedProgress(1.0f, 0.0f, 0, 75, 1000) > 0.45f && ResolveLocalEasedProgress(1.0f, 0.0f, 0, 75, 1000) < 0.55f, "progress must be about halfway at half duration");
static_assert(ResolveLocalEasedProgress(0.4f, 0.4f, 0, 0, 1000) == 0.4f, "equal From/To must return the resting value");

float CMenus::SLocalEasedProgress::Current(int64_t Now, int64_t Freq) const
{
	return ResolveLocalEasedProgress(m_From, m_To, m_StartTick, Now, Freq);
}

void CMenus::SLocalEasedProgress::Retarget(float Target, int64_t Now, int64_t Freq)
{
	m_From = Current(Now, Freq);
	m_To = Target;
	m_StartTick = Now;
}

void CMenus::RenderServerbrowserInfo(CUIRect View)
{
	const CServerInfo *pSelectedServer = ServerBrowser()->SortedGet(m_SelectedServerIndex);

	// 本页不再另造一套尺寸：信息行、开关行和复制按钮统一吃设置卡片那份内容度量
	// （行高、正文字号、行距、分区间距都从本面板的实际内容宽推导，窄面板自动落到
	// 紧凑档），和卡片同源。之前的写法按屏幕宽取度量、再把行高压成 15px 并反推
	// 字号 (15-4)×FontmodHeight：正文因此比卡片小一档，开关却仍按标准控件高度
	// 绘制，同一页里出现两种密度。
	const SSettingsContentMetrics Metrics = ResolveSettingsContentMetrics(View.w);
	// 行间距只按卡片语义声明：本页没有分区，只有行——行与行之间、以及进入复制
	// 按钮和记分板之前统一用 RowGap，不再借用分区的 SectionGap（那一档比行间距大，
	// 实机反馈「这几处都比行间距大」）。
	const float RowGap = ui_token::settings::RowGap(Metrics.m_LineSpacing);
	View.Margin(5.0f, &View);
	View.VSplitRight(std::min(5.0f, View.w), &View, nullptr);
	View.HSplitTop(ui_token::spacing::MD, nullptr, &View);
	if(!pSelectedServer)
	{
		View.h = std::min(View.h, 5.0f * Metrics.m_LineHeight);
		Ui()->DoLabel(&View, Localize("No server selected"), Metrics.m_BodySize, TEXTALIGN_MC);
		return;
	}

	// 收藏 / 暴露 IP 都以「本页意图」为准：点击那一帧立刻翻转，动画和行高跟着它走，
	// 不等服务器列表刷新把 m_Favorite / m_FavoriteAllowPing 回写（后台刷新至少滞后
	// 一帧以上，旧写法让目标每帧在旧值和新值之间来回，实机表现就是开关自己动来动去）。
	// 记账只在交互趟做：背景/出图/测量趟只读，不推进动画，也不回写配置。
	const bool InteractivePass = !Ui()->RenderOnly();
	// 引擎里 CFavorites::Add() 给新收藏项写死 m_AllowPing = false、Remove() 整条删除，
	// 所以「取消收藏 → 再收藏」必然回到不暴露；而 m_FavoriteAllowPing 只在当前是收藏时
	// 有意义（IsPingAllowed 对非收藏地址返回 ALL，对「收藏但不暴露」返回 NONE）。
	// 未收藏时改用持久化的 qm_browser_favorite_expose_ip 作为这次收藏的默认策略。
	const bool WasFavorite = pSelectedServer->m_Favorite != TRISTATE::NONE;
	const bool ObservedExposeIp = WasFavorite ? pSelectedServer->m_FavoriteAllowPing != TRISTATE::NONE : g_Config.m_QmBrowserFavoriteExposeIp != 0;
	static char s_aIntentServerAddress[NETADDR_MAXSTRSIZE] = "";
	static bool s_FavoriteIntent = false;
	static bool s_ExposeIpIntent = false;
	static bool s_LastObservedFavorite = false;
	static bool s_LastObservedExposeIp = false;
	static SLocalEasedProgress s_ExposeRowAnim;
	if(str_comp(s_aIntentServerAddress, pSelectedServer->m_aAddress) != 0)
	{
		// 换服务器（按地址认：列表刷新会重建条目，指针不可靠）：直接落在该服务器的
		// 真实状态上，不播过渡。
		str_copy(s_aIntentServerAddress, pSelectedServer->m_aAddress, sizeof(s_aIntentServerAddress));
		s_FavoriteIntent = s_LastObservedFavorite = WasFavorite;
		s_ExposeIpIntent = s_LastObservedExposeIp = ObservedExposeIp;
		s_ExposeRowAnim.SnapTo(s_FavoriteIntent ? 1.0f : 0.0f);
	}
	else if(InteractivePass && WasFavorite != s_LastObservedFavorite)
	{
		// 收藏状态变了：跟随它（外部改动来自服务器列表的星标 / 热键；本页点击的意图
		// 本来就等于回写值）。暴露 IP 的意图**不跟着清掉**——取消收藏再收藏时开关
		// 位置必须保持不变，由上面那条持久化配置把这个选择带过来。
		const bool NewlyFavorited = WasFavorite;
		s_LastObservedFavorite = WasFavorite;
		s_FavoriteIntent = WasFavorite;
		// 外部新建的收藏项（列表星标 / 热键）同样是引擎默认的「不暴露」，按记住的
		// 策略补一次，否则第四个问题（开关位置被引擎默认值悄悄改掉）只会换个入口复发。
		if(NewlyFavorited && !ObservedExposeIp && g_Config.m_QmBrowserFavoriteExposeIp != 0)
			Favorites()->AllowPing(pSelectedServer->m_aAddresses, pSelectedServer->m_NumAddresses, true);
		s_LastObservedExposeIp = ObservedExposeIp;
	}
	else if(InteractivePass && ObservedExposeIp != s_LastObservedExposeIp)
	{
		// 本页之外改了暴露策略（控制台的 add_favorite / allow_ping）：跟随它。
		s_LastObservedExposeIp = ObservedExposeIp;
		s_ExposeIpIntent = ObservedExposeIp;
	}

	// 暴露 IP 行的让位：与好友分类同一台状态机、同一条 smoothstep，只有交互趟推进。
	const int64_t ExposeNow = time_get();
	const int64_t ExposeFreq = std::max<int64_t>(1, time_freq());
	const float ExposeTarget = s_FavoriteIntent ? 1.0f : 0.0f;
	if(LocalEasedProgressShouldRetarget(!Ui()->RenderOnly(), s_ExposeRowAnim.m_To, ExposeTarget))
		s_ExposeRowAnim.Retarget(ExposeTarget, ExposeNow, ExposeFreq);
	// 动效关掉（或测量趟）时直接给目标值，状态机本身不因闸门被推着走。
	const float ExposeRowAnim = g_Config.m_QmUiMotionLevel > 0 && !Ui()->MeasurementOnly() ? s_ExposeRowAnim.Current(ExposeNow, ExposeFreq) : ExposeTarget;

	const char *apLabels[] = {Localize("Version"), Localize("Game type"), Localize("Ping")};
	float LabelWidth = 0.0f;
	for(const char *pLabel : apLabels)
		LabelWidth = std::max(LabelWidth, TextRender()->TextWidth(Metrics.m_BodySize, pLabel));
	LabelWidth = std::min(LabelWidth + RowGap, View.w * 0.45f);
	// 行前间距，与卡片 Flow.Control(..., SpacingBefore) 同一语义：首行不加，
	// 之后每行先让一档 RowGap，行与行之间只有这一档。
	const auto DrawInfoRow = [&](const char *pLabel, const char *pValue, float SpacingBefore, SLabelProperties ValueProps = {}) {
		if(SpacingBefore > 0.0f)
			View.HSplitTop(SpacingBefore, nullptr, &View);
		CUIRect Row, Label, Value;
		View.HSplitTop(Metrics.m_LineHeight, &Row, &View);
		Row.VSplitLeft(LabelWidth, &Label, &Value);
		// 标签与右对齐数值之间的最小间隔同样取 RowGap，不借用分区间距。
		Value.VSplitLeft(std::min(RowGap, Value.w), nullptr, &Value);
		SLabelProperties LabelProps;
		LabelProps.m_MaxWidth = Label.w;
		LabelProps.m_EllipsisAtEnd = true;
		Ui()->DoLabel(&Label, pLabel, Metrics.m_BodySize, TEXTALIGN_ML, LabelProps);
		ValueProps.m_MaxWidth = Value.w;
		ValueProps.m_EllipsisAtEnd = true;
		Ui()->DoLabel(&Value, pValue, Metrics.m_BodySize, TEXTALIGN_MR, ValueProps);
	};
	DrawInfoRow(apLabels[0], pSelectedServer->m_aVersion, 0.0f);
	SLabelProperties GameTypeLabelProps;
	if(g_Config.m_UiColorizeGametype)
		GameTypeLabelProps.SetColor(pSelectedServer->m_GametypeColor);
	DrawInfoRow(apLabels[1], pSelectedServer->m_aGameType, RowGap, GameTypeLabelProps);
	SLabelProperties PingLabelProps;
	if(g_Config.m_UiColorizePing && CServerInfo::IsUsableLatency(pSelectedServer->m_Latency))
		PingLabelProps.SetColor(GetServerListPingColor(pSelectedServer, ServerBrowser()->GetCurrentClientLocation()));
	char aPingLabel[8];
	CServerInfo::FormatLatency(aPingLabel, pSelectedServer->m_Latency);
	DrawInfoRow(apLabels[2], aPingLabel, RowGap, PingLabelProps);
	View.HSplitTop(RowGap, nullptr, &View);

	// 「收藏」与「暴露 IP」两行都走设置卡片的开关行同一入口（DoSettingsButton_Toggle
	// → ui_widget::DrawToggle）：左侧标签 + 右侧 Toggle，点击整行或开关都能切。
	// 行高直接取同一份度量的标准控件高度，不再为开关单独放大——开关轨道/滑块的
	// 尺寸本来就由「行高 + 正文字号」推出，行高统一即开关统一。
	const float ToggleRowHeight = Metrics.m_LineHeight;
	CUIRect Button;
	static int s_AddFavButton = 0;
	int Favorite = s_FavoriteIntent ? 1 : 0;
	View.HSplitTop(ToggleRowHeight, &Button, &View);
	// 标签带上作用对象：「收藏服务器」，和相邻的「暴露 IP」同为「动作 + 对象」口径，
	// 不再只有一个动作词。语义、配置项与提示文案都不变，只换显示文案。
	CMenus::SSettingsFlowToggleSpec FavoriteSpec;
	FavoriteSpec.m_Checked = Favorite != 0;
	FavoriteSpec.m_ProcessInput = !Ui()->RenderOnly();
	FavoriteSpec.m_FontSize = Metrics.m_BodySize;
	if(DoSettingsFlowToggleRect(Button, -1, -1, -1, &s_AddFavButton, "Favorite", Localize("Favorite server"), FavoriteSpec))
	{
		s_FavoriteIntent = !s_FavoriteIntent;
		if(s_FavoriteIntent)
		{
			Favorites()->Add(pSelectedServer->m_aAddresses, pSelectedServer->m_NumAddresses);
			// 列表星标据此播一次进场；表只活到那一行被渲染为止。
			if(gs_FavoriteStarGrowPending.size() >= 64)
				gs_FavoriteStarGrowPending.clear();
			gs_FavoriteStarGrowPending.insert(pSelectedServer->m_aAddress);
			// 引擎新建的收藏项一律 m_AllowPing = false：把本页维护的暴露意图写回去，
			// 否则「打开收藏 → 关闭收藏 → 再打开」会把开关位置悄悄改回关闭（用户点名）。
			// LAN 另有一档历史行为：添加时自动允许 ping，否则拿不到服务器信息。
			if(s_ExposeIpIntent || g_Config.m_UiPage == PAGE_LAN)
			{
				Favorites()->AllowPing(pSelectedServer->m_aAddresses, pSelectedServer->m_NumAddresses, true);
				s_ExposeIpIntent = true;
			}
		}
		else
		{
			Favorites()->Remove(pSelectedServer->m_aAddresses, pSelectedServer->m_NumAddresses);
		}
		Client()->ServerBrowserUpdate();
	}

	// 收藏后向下展开「暴露 IP」行：进度是上面对 s_ExposeRowAnim 求出的同一个值，
	// 复制按钮与玩家列表随实际行高让位（不再有第二套缓动）。
	if(ExposeRowAnim > 0.0f)
	{
		static int s_LeakIpButton = 0;
		int ExposeIp = s_ExposeIpIntent ? 1 : 0;
		// 与「收藏」同一套行几何与开关绘制（语义不变：仍然是 m_FavoriteAllowPing）。
		const float Height = ToggleRowHeight;
		View.HSplitTop(RowGap * ExposeRowAnim, nullptr, &View);
		View.HSplitTop(Height * ExposeRowAnim, &Button, &View);
		if(Button.h > 2.0f)
		{
			CUiScopedControlAlphaScale ExposeAlpha(Ui(), ExposeRowAnim);
			const CUIRect Clip = Button;
			Ui()->ClipEnable(&Clip);
			Button.h = Height;
			CMenus::SSettingsFlowToggleSpec LeakIpSpec;
			LeakIpSpec.m_Checked = ExposeIp != 0;
			LeakIpSpec.m_ProcessInput = !Ui()->RenderOnly();
			LeakIpSpec.m_FontSize = Metrics.m_BodySize;
			if(DoSettingsFlowToggleRect(Button, -1, -1, -1, &s_LeakIpButton, "Leak IP", Localize("Leak IP"), LeakIpSpec))
			{
				s_ExposeIpIntent = !s_ExposeIpIntent;
				Favorites()->AllowPing(pSelectedServer->m_aAddresses, pSelectedServer->m_NumAddresses, s_ExposeIpIntent);
				// 记住这次选择：它就是新建收藏项的默认暴露策略，也是「取消收藏再收藏」
				// 之后开关位置保持不变的那份持久化状态（引擎侧记录会随 Remove 丢掉）。
				// 先写收藏项再落盘，一次 Save 同时带上条目与这条配置。
				g_Config.m_QmBrowserFavoriteExposeIp = s_ExposeIpIntent ? 1 : 0;
				ConfigManager()->Save();
				Client()->ServerBrowserUpdate();
			}
			// 行说明保持不变（它不是 g_Config 项，DoSettingsButton_Toggle 内部的
			// 配置提示查不到它，这里显式挂一次）。
			GameClient()->m_Tooltips.DoToolTip(&s_LeakIpButton, &Button, Localize("Leaks your IP address to this server by pinging it, also acquiring the latency in the process"));
			Ui()->ClipDisable();
		}
	}

	View.HSplitTop(RowGap, nullptr, &View);
	View.HSplitTop(ui_token::server_browser::INFO_COPY_BUTTON_HEIGHT, &Button, &View);
	static CButtonContainer s_CopyButton;
	// 次级按钮与设置卡片里的同档按钮是同一入口（ui_widget::SecondaryButton）：
	// 字号按 Ctx.m_UiScale 取同一档正文字号，胶囊半径也与卡片一致；尾部复制图标
	// 与文字作为一组居中，不再靠调用点绝对定位。
	const ui_widget::SButtonTrailingIcon CopyIcon{
		EQmIcon::COPY,
		FONT_ICON_COPY,
		ui_token::server_browser::INFO_COPY_ICON_SIZE,
		ui_token::server_browser::INFO_COPY_ICON_GAP,
	};
	if(ui_widget::SecondaryButton(SettingsUiContext("server_browser_info_copy", Metrics.m_UiScale), &s_CopyButton, Localize("Copy info"), Button,
		   false, EUiButtonGeometry::CONTROL, false, &CopyIcon))
	{
		char aInfo[512];
		str_format(aInfo, sizeof(aInfo),
			"%s\n"
			"Address: ddnet://%s\n"
			"Map: %s\n",
			pSelectedServer->m_aName,
			pSelectedServer->m_aAddress,
			pSelectedServer->m_aMap);
		Input()->SetClipboardText(aInfo);
	}
	View.HSplitTop(RowGap, nullptr, &View);
	// 记分板与上面的「复制服务器信息」按钮共用同一个左缘、同一条内容宽，不再做
	// `View.x -= 5 / View.w += 15` 再由 Scoreboard 里 VSplitLeft(5) 抵消的往返——
	// 两组内边距对不齐时卡片会左右错开，而宽度也会跟着那 10 个单位走。
	// 横向让位只剩列表组件自己的滚动条那一列（RowReserveWidth），与可见行数无关：
	// 暴露 IP 行展开少一行时，卡片宽度保持不变，只有可见行数变。
	View.h = std::max(0.0f, View.h);
	RenderServerbrowserInfoScoreboard(View, pSelectedServer);
}

void CMenus::RenderServerbrowserInfoScoreboard(CUIRect View, const CServerInfo *pSelectedServer)
{
	const float FontSize = 10.0f;
	// 玩家行与服务器列表同一套胶囊行：行距并进行高（可见范围按整数行收敛），
	// 行内左右内边距由组件按字号派生，皮肤/旗标跟着内容区排。
	const float PlayerRowHeight = 25.0f;
	const float PlayerRowStep = PlayerRowHeight + ui_token::list::ROW_SPACING;

	static CListBox s_ListBox;
	s_ListBox.SetCapsuleRows(FontSize);
	// 按钮容器按槽位复用，保证鼠标按下/抬起跨帧时命中同一个控件。
	static CButtonContainer s_aHeartButtons[MAX_CLIENTS];
	// 玩家行是本页唯一能拿到真实内容高度的列表：没有滚动条时行胶囊占满整宽，
	// 滚动条出现的那一刻横向让出一列（带过渡），不再一直空着一条轨道。
	s_ListBox.SetReserveRightWhenOverflowing(true);
	s_ListBox.DoAutoSpacing(0.0f);
	s_ListBox.SetItemSelectionInset(ui_token::list::ROW_SPACING * 0.5f);
	s_ListBox.SetVisibleRowRange(1, std::max(1, (int)std::floor(std::max(0.0f, View.h) / PlayerRowStep)));
	// 玩家行走通用列表的整列淡入生命周期，位置直接使用最终布局。
	s_ListBox.DoStart(PlayerRowStep, (int)pSelectedServer->m_vClients.size(), 1, 3, -1, &View, false, IGraphics::CORNER_NONE);

	// 国旗入场按玩家行自己的可见周期计时。共享 CCountryFlag 的纹理生命周期会
	// 被同国旗帜（尤其是默认旗帜）在其它行的连续渲染占住，新滚进视口的行看不到动画。
	static std::vector<SCountryFlagCellEntryState> s_vFlagEntryStates;
	static std::vector<uint64_t> s_vFlagEntryKeys;
	static char s_aFlagEntryServerAddress[MAX_SERVER_ADDRESSES * NETADDR_MAXSTRSIZE] = "";
	if(str_comp(s_aFlagEntryServerAddress, pSelectedServer->m_aAddress) != 0)
	{
		str_copy(s_aFlagEntryServerAddress, pSelectedServer->m_aAddress, sizeof(s_aFlagEntryServerAddress));
		s_vFlagEntryStates.clear();
		s_vFlagEntryKeys.clear();
	}
	const size_t NumClients = pSelectedServer->m_vClients.size();
	if(s_vFlagEntryStates.size() != NumClients)
	{
		s_vFlagEntryStates.resize(NumClients);
		s_vFlagEntryKeys.resize(NumClients);
	}
	const int64_t FlagNow = time_get();
	const int64_t FlagFreq = std::max<int64_t>(1, time_freq());
	const bool FlagMeasurementOnly = Ui()->MeasurementOnly();

	for(size_t i = 0; i < NumClients; i++)
	{
		const CServerInfo::CClient &CurrentClient = pSelectedServer->m_vClients[i];
		// 最右侧是好友爱心：从整行选择命中区里让出去，避免按下爱心时先被行抢走、
		// 松开后没法稳定触发爱心按钮。
		const CListboxItem Item = s_ListBox.DoNextItem(&CurrentClient, false, -1.0f, vec2(0.0f, 0.0f), ui_token::server_browser::PLAYER_CARD_HEART_SLOT_WIDTH);
		uint64_t FlagKey = static_cast<uint64_t>(str_quickhash(CurrentClient.m_aName));
		FlagKey = FlagKey * 1099511628211ULL + static_cast<uint64_t>(str_quickhash(CurrentClient.m_aClan));
		FlagKey = FlagKey * 1099511628211ULL + static_cast<uint64_t>(static_cast<uint32_t>(CurrentClient.m_Country));
		if(s_vFlagEntryKeys[i] != FlagKey)
		{
			s_vFlagEntryKeys[i] = FlagKey;
			s_vFlagEntryStates[i] = SCountryFlagCellEntryState{};
		}
		const int64_t FlagEntryStart = ResolveCountryFlagCellEntryStart(s_vFlagEntryStates[i], Item.m_Visible, FlagMeasurementOnly, FlagNow, FlagFreq);
		if(!Item.m_Visible)
			continue;
		auto GaussianBlurSuppression = Item.SuppressGaussianBlur();

		CUIRect Skin, Name, Clan, Score, Flag, Heart;
		const ColorRGBA Color = PlayerBackgroundColor(CurrentClient.m_FriendState == IFriends::FRIEND_PLAYER, CurrentClient.m_FriendState == IFriends::FRIEND_CLAN, CurrentClient.m_Afk, false, false);
		// 好友/战队/离开色块与胶囊行同形同内缩，不再是一块方角底色。
		CUIRect RowRect = Item.m_Rect;
		RowRect.Margin(ui_token::list::ROW_SPACING * 0.5f, &RowRect);
		DrawRoundedSurface(Ui(), RowRect, Color, ColorRGBA(), ui_token::list::RowRadius(PlayerRowHeight));
		Name = Item.m_ContentRect;
		Name.HMargin(ui_token::list::ROW_SPACING * 0.5f, &Name);
		Name.VSplitLeft(34.0f, &Score, &Name);
		Name.VSplitLeft(18.0f, &Skin, &Name);
		Name.VSplitRight(26.0f, &Name, &Flag);
		Name.VSplitRight(ui_token::server_browser::PLAYER_CARD_HEART_SLOT_WIDTH, &Name, &Heart);
		Flag.HMargin(6.0f, &Flag);
		Heart.HMargin(ui_token::server_browser::PLAYER_CARD_HEART_MARGIN_Y, &Heart);
		Name.HSplitTop(12.0f, &Name, &Clan);

		// score
		char aTemp[16];
		QmFormatBrowserScore(aTemp, CurrentClient, pSelectedServer->m_ClientScoreKind);
		SLabelProperties ScoreProps;
		if(!CurrentClient.m_Player)
			ScoreProps.SetColor(ui_token::color::SPECTATOR);
		Ui()->DoLabel(&Score, aTemp, FontSize, TEXTALIGN_ML, ScoreProps);

		// render tee if available
		if(CurrentClient.m_aSkin[0] != '\0')
		{
			const CTeeRenderInfo TeeInfo = GetTeeRenderInfo(vec2(Skin.w, Skin.h), CurrentClient.m_aSkin, CurrentClient.m_CustomSkinColors, CurrentClient.m_CustomSkinColorBody, CurrentClient.m_CustomSkinColorFeet);
			RenderTools()->RenderIdleTeeAtCenter(&TeeInfo, vec2(Skin.x + TeeInfo.m_Size / 2.0f, Skin.y + Skin.h / 2.0f), CurrentClient.m_Afk ? EMOTE_BLINK : EMOTE_NORMAL);
			Ui()->DoButtonLogic(&CurrentClient.m_aSkin, 0, &Skin, BUTTONFLAG_NONE);
			GameClient()->m_Tooltips.DoToolTip(&CurrentClient.m_aSkin, &Skin, CurrentClient.m_aSkin);
		}
		else if(CurrentClient.m_aaSkin7[protocol7::SKINPART_BODY][0] != '\0')
		{
			const CTeeRenderInfo TeeInfo = GetTeeRenderInfo(vec2(Skin.w, Skin.h), "default", false, 0, 0);
			RenderTools()->RenderIdleTeeAtCenter(&TeeInfo, vec2(Skin.x + TeeInfo.m_Size / 2.0f, Skin.y + Skin.h / 2.0f), CurrentClient.m_Afk ? EMOTE_BLINK : EMOTE_NORMAL);
		}

		// name
		CTextCursor NameCursor;
		NameCursor.SetPosition(vec2(Name.x, Name.y + (Name.h - (FontSize - 1.0f)) / 2.0f));
		NameCursor.m_FontSize = FontSize - 1.0f;
		NameCursor.m_Flags |= TEXTFLAG_STOP_AT_END;
		NameCursor.m_LineWidth = Name.w;
		const char *pName = CurrentClient.m_aName;
		bool Printed = false;
		if(g_Config.m_BrFilterString[0])
			Printed = PrintHighlighted(pName, [&](const char *pFilteredStr, const int FilterLen) {
				TextRender()->TextEx(&NameCursor, pName, (int)(pFilteredStr - pName));
				TextRender()->TextColor(gs_HighlightedTextColor);
				TextRender()->TextEx(&NameCursor, pFilteredStr, FilterLen);
				TextRender()->TextColor(BrowserTextColor());
				TextRender()->TextEx(&NameCursor, pFilteredStr + FilterLen, -1);
			});
		if(!Printed)
			TextRender()->TextEx(&NameCursor, pName, -1);

		// clan
		CTextCursor ClanCursor;
		ClanCursor.SetPosition(vec2(Clan.x, Clan.y + (Clan.h - (FontSize - 2.0f)) / 2.0f));
		ClanCursor.m_FontSize = FontSize - 2.0f;
		ClanCursor.m_Flags |= TEXTFLAG_STOP_AT_END;
		ClanCursor.m_LineWidth = Clan.w;
		const char *pClan = CurrentClient.m_aClan;
		Printed = false;
		if(g_Config.m_BrFilterString[0])
			Printed = PrintHighlighted(pClan, [&](const char *pFilteredStr, const int FilterLen) {
				TextRender()->TextEx(&ClanCursor, pClan, (int)(pFilteredStr - pClan));
				TextRender()->TextColor(0.4f, 0.4f, 1.0f, 1.0f);
				TextRender()->TextEx(&ClanCursor, pFilteredStr, FilterLen);
				TextRender()->TextColor(BrowserTextColor());
				TextRender()->TextEx(&ClanCursor, pFilteredStr + FilterLen, -1);
			});
		if(!Printed)
			TextRender()->TextEx(&ClanCursor, pClan, -1);

		// flag
		const int CountryCode = g_Config.m_QmStreamerScoreboardDefaultFlags ? -1 : CurrentClient.m_Country;
		GameClient()->m_CountryFlags.Render(CountryCode, ColorRGBA(1.0f, 1.0f, 1.0f, 0.5f), Flag.x, Flag.y, Flag.w, Flag.h, FlagEntryStart);

		// 好友爱心：整行不再承担「点击加好友」，爱心是唯一入口；只在行悬浮时出现，
		// 与社区收藏星同一套淡入/悬浮放大动画。好友实心、非好友空心。
		const bool IsFriend = CurrentClient.m_FriendState == IFriends::FRIEND_PLAYER;
		CButtonContainer *pHeartButton = &s_aHeartButtons[std::clamp((int)i, 0, MAX_CLIENTS - 1)];
		CUIRect HeartHit = Heart;
		HeartHit.h = std::max(HeartHit.h, 20.0f);
		HeartHit.y -= (HeartHit.h - Heart.h) * 0.5f;
		const bool ShowHeart = Ui()->MouseHovered(&RowRect);
		const bool HeartClicked = DoButton_FriendHeart(pHeartButton, ShowHeart, IsFriend, &Heart, &HeartHit, ui_token::server_browser::FRIENDS_ACTION_ICON_SIZE) != 0;
		GameClient()->m_Tooltips.DoToolTip(pHeartButton, &HeartHit, IsFriend ? Localize("Unfollow player") : Localize("Follow player"));
		if(HeartClicked && IsFriend)
		{
			GameClient()->Friends()->RemoveFriend(CurrentClient.m_aName, CurrentClient.m_aClan);
			FriendlistOnUpdate();
			Client()->ServerBrowserUpdate();
		}
		else if(HeartClicked)
		{
			const int DefaultCategoryIndex = std::max(0, GameClient()->Friends()->FindCategory(GameClient()->Friends()->DefaultCategory()));
			GameClient()->Friends()->AddFriend(CurrentClient.m_aName, CurrentClient.m_aClan, GameClient()->Friends()->GetCategory(DefaultCategoryIndex));
			FriendlistOnUpdate();
			Client()->ServerBrowserUpdate();
		}
	}

	s_ListBox.DoEnd();
}

void CMenus::FocusBrowserClanSearch()
{
	m_BrowserPlayerFollowInput.Deactivate();
	GameClient()->m_QmDdnetPlayerSearch.Clear();
	m_BrowserClanSearchMode = true;
	m_BrowserClanInputFocusPending = true;
}

void CMenus::OpenBrowserPlayerFollowCategories(const char *pName, const char *pClan)
{
	const IFriends &Friends = *GameClient()->Friends();
	if(Friends.NumFriends() >= IFriends::MAX_FRIENDS || pName[0] == '\0')
		return;
	static CScrollRegion s_ScrollRegion;
	str_copy(m_aFriendAddCategoryName, pName);
	str_copy(m_aFriendAddCategoryClan, pClan);
	m_vFriendAddCategoryNames.clear();
	m_FriendsAddCategoryPopupContext.Reset();
	m_FriendsAddCategoryPopupContext.m_pScrollRegion = &s_ScrollRegion;
	m_FriendsAddCategoryPopupContext.m_Scrollable = true;
	str_copy(m_FriendsAddCategoryPopupContext.m_aMessage, Localize("Follow player"));
	StyleFriendsSelectionPopup(m_FriendsAddCategoryPopupContext);
	for(int Index = 0; Index < Friends.NumCategories(); ++Index)
	{
		const char *pCategory = Friends.GetCategory(Index);
		if(IsClanMembersCategory(pCategory) || IsOfflineFriendsCategory(pCategory))
			continue;
		m_vFriendAddCategoryNames.emplace_back(pCategory);
		m_FriendsAddCategoryPopupContext.m_vEntries.emplace_back(LocalizeFriendsCategory(pCategory));
	}
	m_FriendsAddCategoryPopupContext.m_vEntries.emplace_back(Localize("Add category"));
	m_HasFriendAddCategory = true;
	Ui()->ShowPopupSelection(Ui()->MouseX(), Ui()->MouseY(), &m_FriendsAddCategoryPopupContext);
}

void CMenus::ExpandBrowserFriendsCategory(int CategoryIndex)
{
	if(CategoryIndex >= 0 && CategoryIndex < (int)m_vFriendsCategoryExpanded.size() && !m_vFriendsCategoryExpanded[CategoryIndex])
	{
		m_vFriendsCategoryExpanded[CategoryIndex] = true;
		SaveFriendsCategoryExpandedState();
	}
}

void CMenus::LocateBrowserFollowedPlayer(const char *pName, const char *pClan)
{
	str_copy(m_aFriendLocateName, pName);
	str_copy(m_aFriendLocateClan, pClan);
	m_aFollowedClanLocateTag[0] = '\0';
}

void CMenus::LocateBrowserFollowedClan(const char *pTag)
{
	ExpandBrowserFriendsCategory(GameClient()->Friends()->FindCategory(IFriends::CLAN_MEMBERS_CATEGORY));
	m_FollowedClanUi[pTag].m_Expanded = true;
	str_copy(m_aFollowedClanLocateTag, pTag);
	m_aFriendLocateName[0] = '\0';
}

void CMenus::AddBrowserFollowedPlayer(const char *pName, const char *pClan, const char *pCategory)
{
	IFriends &Friends = *GameClient()->Friends();
	if(pName[0] == '\0')
		return;
	if(!Friends.IsFriend(pName, pClan, true))
	{
		if(Friends.NumFriends() >= IFriends::MAX_FRIENDS)
			return;
		Friends.AddFriend(pName, pClan, pCategory);
		m_FriendAddCategoryIndex = std::max(0, Friends.FindCategory(pCategory));
		FriendlistOnUpdate();
		Client()->ServerBrowserUpdate();
	}
	LocateBrowserFollowedPlayer(pName, pClan);
}

void CMenus::AddBrowserFollowedClan(const char *pTag)
{
	IFriends &Friends = *GameClient()->Friends();
	if(pTag[0] == '\0')
		return;
	if(Friends.GetFriendState("", pTag) != IFriends::FRIEND_CLAN)
	{
		if(Friends.NumFriends() >= IFriends::MAX_FRIENDS)
			return;
		Friends.AddFriend("", pTag);
		FriendlistOnUpdate();
		Client()->ServerBrowserUpdate();
	}
	LocateBrowserFollowedClan(pTag);
}

void CMenus::ShowBrowserUnfollowConfirmation(const char *pName, const char *pClan)
{
	const bool IsPlayer = pName[0] != '\0';
	str_copy(m_aRemoveFriendName, pName);
	str_copy(m_aRemoveFriendClan, pClan);
	m_RemoveFriendState = IsPlayer ? IFriends::FRIEND_PLAYER : IFriends::FRIEND_CLAN;
	m_HasRemoveFriend = true;

	s_RemoveFriendConfirm.Reset();
	s_RemoveFriendConfirm.DefaultButtons();
	s_RemoveFriendConfirm.m_Tone = CUi::SConfirmPopupContext::ETone::DANGER;
	str_copy(s_RemoveFriendConfirm.m_aPositiveButtonLabel, IsPlayer ? Localize("Unfollow player") : Localize("Unfollow clan"));
	str_format(s_RemoveFriendConfirm.m_aMessage, sizeof(s_RemoveFriendConfirm.m_aMessage),
		IsPlayer ? Localize("Unfollow player '%s'?") : Localize("Unfollow the entire clan [%s]? Individually followed players will stay on your list."),
		IsPlayer ? pName : pClan);
	Ui()->ShowPopupConfirm(Ui()->MouseX(), Ui()->MouseY(), &s_RemoveFriendConfirm);
	s_RemoveFriendPending = true;
}

void CMenus::RenderBrowserFriendServerLine(CUIRect Area, const CServerInfo &Server, const void *pTooltipId, float FontSize, int64_t CommunityIconEntryStart)
{
	using namespace ui_token::server_browser;
	const CCommunity *pCommunity = ServerBrowser()->Community(Server.m_aCommunityId);
	if(pCommunity != nullptr && Area.w > FRIENDS_CARD_COMMUNITY_WIDTH + FRIENDS_ACTION_GAP)
	{
		if(const CCommunityIcon *pIcon = m_CommunityIcons.Find(pCommunity->Id()))
		{
			CUIRect CommunityIcon;
			Area.VSplitLeft(FRIENDS_CARD_COMMUNITY_WIDTH, &CommunityIcon, &Area);
			Area.VSplitLeft(FRIENDS_ACTION_GAP, nullptr, &Area);
			m_CommunityIcons.Render(pIcon, CommunityIcon, true, 1.0f, CommunityIconEntryStart);
			Ui()->DoButtonLogic(pTooltipId, 0, &CommunityIcon, BUTTONFLAG_NONE);
			GameClient()->m_Tooltips.DoToolTip(pTooltipId, &CommunityIcon, pCommunity->Name());
		}
	}
	char aLatency[16];
	char aServer[256];
	CServerInfo::FormatLatency(aLatency, Server.m_Latency);
	str_format(aServer, sizeof(aServer), "%s | %s%s%s", Server.m_aMap, Server.m_aGameType, aLatency[0] != '\0' ? " | " : "", aLatency);
	RenderBrowserFriendLabel(Ui(), Area, aServer, FontSize);
}

void CMenus::RenderBrowserQuickFollowClan(CUIRect Area, const char *pTag, CButtonContainer &Button)
{
	using namespace ui_token::server_browser;
	CUIRect Plus;
	Area.VSplitRight(std::min(FRIENDS_SEARCH_QUICK_HEIGHT, Area.w), &Area, &Plus);
	char aLabel[256];
	str_format(aLabel, sizeof(aLabel), Localize("Follow your current clan [%s]"), pTag);
	RenderBrowserFriendLabel(Ui(), Area, aLabel, ui_token::font::TIP);
	GameClient()->m_Tooltips.DoToolTipFromSide(&Button, &Plus, aLabel, EQmTooltipPlacement::LEFT, FRIENDS_TOOLTIP_WIDTH);
	if(Ui()->DoButton_QmIcon(&Button, EQmIcon::PLUS, FONT_ICON_PLUS, 0, &Plus, BUTTONFLAG_LEFT | BUTTONFLAG_CURRENT_HIT))
		AddBrowserFollowedClan(pTag);
}

float CMenus::RenderServerbrowserFriendsSearch(CUIRect View)
{
	using namespace ui_token::server_browser;
	static CButtonContainer s_aModeButtons[2];
	static CButtonContainer s_PlayerSearchButton, s_ClanSubmitButton;
	static CButtonContainer s_PlayerResultButton, s_PlayerResultAction, s_ClanResultButton, s_ClanResultAction;
	static CButtonContainer s_QuickClanButton;
	static int s_SearchCommunityTooltip;
	const IUiContext SearchContext = SettingsUiContext("server_browser_add_friend_text_inputs");
	const SQmFriendsSearchLayout Controls = QmFriendsSearchLayout(View, 0.0f);
	const char *apModes[] = {Localize("Player"), Localize("Clan")};
	if(Controls.m_ModeTabs.w > 0.0f && Controls.m_ModeTabs.h > 0.0f)
	{
		const int Mode = DoSegmentedChoice(s_aModeButtons, apModes, std::size(apModes), m_BrowserClanSearchMode, Controls.m_ModeTabs, ui_token::radius::PILL);
		if(Mode == 1 && !m_BrowserClanSearchMode)
			FocusBrowserClanSearch();
		else if(Mode == 0 && m_BrowserClanSearchMode)
		{
			m_BrowserClanFollowInput.Deactivate();
			m_BrowserClanSearchMode = false;
			m_BrowserClanInputFocusPending = false;
			Ui()->FocusTextInput(&m_BrowserPlayerFollowInput);
		}
	}

	const bool ClanMode = m_BrowserClanSearchMode;
	CLineInput *pInput = ClanMode ? static_cast<CLineInput *>(&m_BrowserClanFollowInput) : &m_BrowserPlayerFollowInput;
	CQmDdnetPlayerSearch &PlayerSearch = GameClient()->m_QmDdnetPlayerSearch;
	ui_widget::SInputFieldResult InputResult;
	if(Controls.m_SearchBar.w > 0.0f && Controls.m_SearchBar.h > 0.0f)
	{
		if(ClanMode && m_BrowserClanInputFocusPending && Ui()->FocusTextInput(pInput))
			m_BrowserClanInputFocusPending = false;
		ui_widget::SInputFieldOptions Options;
		Options.m_FontSize = ui_token::font::BODY;
		Options.m_Clearable = true;
		Options.m_AllowClearWithTrailingAction = true;
		Options.m_pPlaceholder = ClanMode ? Localize("Enter clan tag") : Localize("Search player name");
		Options.m_pTrailingActionId = ClanMode ? &s_ClanSubmitButton : &s_PlayerSearchButton;
		Options.m_pTrailingActionIcon = ClanMode ? FONT_ICON_PLUS : FONT_ICON_MAGNIFYING_GLASS;
		Options.m_TrailingActionQmIcon = static_cast<int>(ClanMode ? EQmIcon::PLUS : EQmIcon::SEARCH);
		Options.m_TrailingWidth = FRIENDS_ADD_ROW_HEIGHT;
		InputResult = ui_widget::InputField(SearchContext, pInput, Controls.m_SearchBar, Options);
		if(InputResult.m_Submitted)
			Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER);
	}
	const bool Submit = InputResult.m_Submitted || InputResult.m_TrailingAction;
	if(!ClanMode)
	{
		if(Submit)
			PlayerSearch.Search(pInput->GetString());
		else if(InputResult.m_Changed && QmDdnetPlayerFollowCandidate(PlayerSearch.Result(), pInput->GetString()).m_pName == nullptr)
			PlayerSearch.Clear();
	}

	char aClanTag[MAX_CLAN_LENGTH] = {};
	if(ClanMode)
	{
		str_copy(aClanTag, str_utf8_skip_whitespaces(pInput->GetString()));
		str_utf8_trim_right(aClanTag);
		if(Submit)
			AddBrowserFollowedClan(aClanTag);
	}
	const SQmDdnetPlayerFollowCandidate Player = ClanMode ? SQmDdnetPlayerFollowCandidate{} : QmDdnetPlayerFollowCandidate(PlayerSearch.Result(), pInput->GetString());
	const char *pQuery = ClanMode ? aClanTag : Player.m_pName;
	m_BrowserFollowSearch.Update(*ServerBrowser(), pQuery != nullptr ? pQuery : "", ClanMode);
	const auto Online = m_BrowserFollowSearch.OnlinePlayer();
	const bool OnlineNow = Online.m_pClient != nullptr;
	const IFriends &Friends = *GameClient()->Friends();
	const bool CanFollow = Friends.NumFriends() < IFriends::MAX_FRIENDS;
	const bool QuickClan = ClanMode && aClanTag[0] == '\0' && g_Config.m_PlayerClan[0] != '\0' && CanFollow &&
			       Friends.GetFriendState("", g_Config.m_PlayerClan) != IFriends::FRIEND_CLAN;
	const bool ShowCard = pQuery != nullptr && pQuery[0] != '\0';
	const bool OfflinePlayer = ShowCard && !ClanMode && !OnlineNow;
	const float ResultHeight = ShowCard ? (OfflinePlayer ? FRIENDS_SEARCH_OFFLINE_CARD_HEIGHT : FRIENDS_SEARCH_RESULT_CARD_HEIGHT) :
					      (QuickClan ? FRIENDS_SEARCH_QUICK_HEIGHT : 0.0f);
	const SQmFriendsSearchLayout Layout = QmFriendsSearchLayout(View, ResultHeight);
	const CUIRect &Card = Layout.m_Results;
	if(Card.h < ResultHeight || Card.h <= 0.0f || Card.w <= 0.0f)
		return Layout.m_TotalHeight;
	if(QuickClan)
	{
		RenderBrowserQuickFollowClan(Card, g_Config.m_PlayerClan, s_QuickClanButton);
		return Layout.m_TotalHeight;
	}

	const CFriendInfo *pSavedPlayer = nullptr;
	if(!ClanMode)
	{
		for(int Index = 0; Index < Friends.NumFriends(); ++Index)
		{
			const CFriendInfo *pSaved = Friends.GetFriend(Index);
			if(str_comp(pSaved->m_aName, pQuery) == 0 && (!OnlineNow || g_Config.m_ClFriendsIgnoreClan || str_comp(pSaved->m_aClan, Online.m_pClient->m_aClan) == 0))
			{
				pSavedPlayer = pSaved;
				break;
			}
		}
	}
	const bool Followed = ClanMode ? Friends.GetFriendState("", aClanTag) == IFriends::FRIEND_CLAN : pSavedPlayer != nullptr;
	const char *pPlayerClan = OnlineNow ? Online.m_pClient->m_aClan : "";
	const ColorRGBA TagColor = color_cast<ColorRGBA>(ColorHSLA(ClanMode ? g_Config.m_ClFriendsListClanColor : g_Config.m_ClFriendsListFriendColor));
	DrawRoundedSurface(Ui(), Card, PlayerBackgroundColor(!ClanMode && (Followed || OnlineNow), ClanMode, OfflinePlayer, false, Ui()->MouseHovered(&Card)),
		ui_token::color::COLOR_TRANSPARENT, FRIENDS_CARD_RADIUS);

	CUIRect Body = Card;
	Body.Margin(std::min(FRIENDS_CARD_PADDING, Body.w * 0.5f), &Body);
	CUIRect Details;
	Body.HSplitTop(FRIENDS_CARD_BODY_HEIGHT, &Body, &Details);
	CUIRect Action, Status;
	Body.VSplitRight(std::min(FRIENDS_ACTION_ICON_SIZE, Body.w), &Body, &Action);
	Action.y += (Action.h - FRIENDS_ACTION_ICON_SIZE) * 0.5f;
	Action.h = FRIENDS_ACTION_ICON_SIZE;
	Body.VSplitRight(std::min(FRIENDS_ACTION_GAP, Body.w), &Body, nullptr);
	const char *pStatus = Followed ? Localize("Followed") : Localize("Not followed");
	const float StatusWidth = ui_tag::MeasureWidth(TextRender(), pStatus);
	Body.VSplitRight(std::min(StatusWidth, std::max(0.0f, Body.w - FRIENDS_CARD_BODY_HEIGHT - FRIENDS_CARD_NAME_MIN_WIDTH)), &Body, &Status);
	if(Status.w > 0.0f)
		ui_tag::DrawInRect(Ui(), ui_tag::FitRect(Status, StatusWidth), pStatus, ui_tag::EColorMode::DERIVED, TagColor);

	CUIRect Badge, Name, Secondary;
	Body.VSplitLeft(std::min(Body.h, Body.w), &Badge, &Body);
	Body.VSplitLeft(std::min(FRIENDS_ACTION_GAP, Body.w), nullptr, &Body);
	Body.HSplitTop(FRIENDS_CARD_NAME_HEIGHT, &Name, &Secondary);
	char aName[64];
	char aSecondary[192];
	char aDetails[256];
	if(ClanMode)
	{
		const auto &Preview = m_BrowserFollowSearch.ClanPreview();
		str_format(aName, sizeof(aName), "[%s]", aClanTag);
		str_format(aSecondary, sizeof(aSecondary), Localize("%d online across servers"), Preview.m_Online);
		if(Preview.m_Online == 0)
			str_copy(aDetails, Followed ? Localize("No members of this clan are online. Members will appear when they come online.") : Localize("No members online. Follow to see members when they come online."));
		else
		{
			aDetails[0] = '\0';
			for(const auto &Member : Preview.m_aNames)
			{
				if(Member.empty())
					continue;
				if(aDetails[0] != '\0')
					str_append(aDetails, ", ");
				str_append(aDetails, Member.c_str());
			}
			if(Preview.m_Online > (int)Preview.m_aNames.size())
				str_append(aDetails, " …");
		}
		Ui()->DoLabel_QmIcon(&Badge, EQmIcon::USERS, FONT_ICON_USERS, ui_token::font::BODY, TEXTALIGN_MC);
		RenderBrowserFriendLabel(Ui(), Details, aDetails, ui_token::font::TIP);
	}
	else
	{
		str_copy(aName, pQuery);
		const SQmFriendLastSeenEntry *pProfile = OfflinePlayer ? GameClient()->m_QmFriendLastSeen.GetProfile(pQuery) : nullptr;
		const char *pSkin = "default";
		bool CustomColors = false;
		int BodyColor = 0, FeetColor = 0;
		if(OnlineNow && Online.m_pClient->m_aSkin[0] != '\0')
		{
			pSkin = Online.m_pClient->m_aSkin;
			CustomColors = Online.m_pClient->m_CustomSkinColors;
			BodyColor = Online.m_pClient->m_CustomSkinColorBody;
			FeetColor = Online.m_pClient->m_CustomSkinColorFeet;
		}
		else if(pProfile != nullptr && !pProfile->m_SkinName.empty())
		{
			pSkin = pProfile->m_SkinName.c_str();
			CustomColors = pProfile->m_CustomSkinColors;
			BodyColor = pProfile->m_SkinColorBody;
			FeetColor = pProfile->m_SkinColorFeet;
		}
		const CTeeRenderInfo TeeInfo = GetTeeRenderInfo(vec2(Badge.w, Badge.h), pSkin, CustomColors, BodyColor, FeetColor);
		RenderTools()->RenderIdleTeeAtCenter(&TeeInfo, Badge.Center(), OnlineNow && Online.m_pClient->m_Afk ? EMOTE_BLINK : EMOTE_NORMAL);

		char aPoints[160];
		if(Player.m_Points.has_value())
			str_format(aPoints, sizeof(aPoints), Localize("%lld pts"), (long long)*Player.m_Points);
		else if(Player.m_Status == EQmDdnetPlayerSearchStatus::FETCHING)
			str_copy(aPoints, Localize("Querying..."));
		else if(Player.m_Status == EQmDdnetPlayerSearchStatus::NOT_FOUND)
			str_copy(aPoints, OnlineNow ? Localize("0 pts (not listed)") : Localize("No DDNet points record"));
		else
			str_copy(aPoints, OnlineNow ? Localize("Points lookup failed") : Localize("Points lookup failed · You can still follow"));
		if(pPlayerClan[0] != '\0')
			str_format(aSecondary, sizeof(aSecondary), "[%s] · %s", pPlayerClan, aPoints);
		else
			str_copy(aSecondary, aPoints);

		if(OnlineNow)
			RenderBrowserFriendServerLine(Details, *Online.m_pServer, &s_SearchCommunityTooltip, ui_token::font::TIP);
		else
		{
			CUIRect LastSeen, Offline;
			Details.HSplitTop(FRIENDS_CARD_DETAIL_HEIGHT, &LastSeen, &Offline);
			FormatOfflineLastSeenLabel(aDetails, sizeof(aDetails), BrowserFriendLastSeenValue(pProfile));
			RenderBrowserFriendLabel(Ui(), LastSeen, aDetails, ui_token::font::TIP);
			str_copy(aDetails, Localize("Offline · Follow by name to see the player when they come online"));
			RenderBrowserFriendLabel(Ui(), Offline, aDetails, ui_token::font::TIP);
		}
	}
	RenderBrowserFriendLabel(Ui(), Name, aName, ui_token::font::SMALL);
	RenderBrowserFriendLabel(Ui(), Secondary, aSecondary, ui_token::font::TIP);

	CButtonContainer &CardButton = ClanMode ? s_ClanResultButton : s_PlayerResultButton;
	CButtonContainer &ActionButton = ClanMode ? s_ClanResultAction : s_PlayerResultAction;
	const CUIRect Hit = SQmBrowserFriendActions::HitRect(Action);
	if(Followed && Ui()->DoButtonLogic(&CardButton, 0, &Card, Hit.Inside(Ui()->MousePos()) ? BUTTONFLAG_NONE : BUTTONFLAG_LEFT | BUTTONFLAG_CURRENT_HIT))
	{
		if(ClanMode)
			LocateBrowserFollowedClan(aClanTag);
		else
			LocateBrowserFollowedPlayer(pSavedPlayer->m_aName, pSavedPlayer->m_aClan);
	}
	if(ClanMode || OfflinePlayer)
		GameClient()->m_Tooltips.DoToolTipFromSide(&CardButton, &Card, aDetails, EQmTooltipPlacement::LEFT, FRIENDS_TOOLTIP_WIDTH);
	if(Action.w > 0.0f && (Followed || CanFollow))
	{
		const bool Activated = ui_widget::DoIconButton(SearchContext, &ActionButton, Followed ? EQmIcon::TRASH : EQmIcon::PLUS,
			Followed ? FONT_ICON_TRASH : FONT_ICON_PLUS, 0, Action, SQmBrowserFriendActions::ACTION_BUTTON_FLAGS, IGraphics::CORNER_ALL, true, std::nullopt, true, &Hit);
		const char *pAction = Followed ? (ClanMode ? Localize("Unfollow clan") : Localize("Unfollow player")) : (ClanMode ? Localize("Follow clan") : Localize("Follow player"));
		GameClient()->m_Tooltips.DoToolTipFromSide(&ActionButton, &Action, pAction, EQmTooltipPlacement::LEFT, FRIENDS_TOOLTIP_WIDTH);
		if(Activated)
		{
			if(Followed)
				ShowBrowserUnfollowConfirmation(ClanMode ? "" : pSavedPlayer->m_aName, ClanMode ? aClanTag : pSavedPlayer->m_aClan);
			else if(ClanMode)
				AddBrowserFollowedClan(aClanTag);
			else
				OpenBrowserPlayerFollowCategories(pQuery, pPlayerClan);
		}
	}
	return Layout.m_TotalHeight;
}

void CMenus::RenderServerbrowserFriends(CUIRect View)
{
	using namespace ui_token::server_browser;
	CUiScopedSurfaceText FriendsSurfaceText(TextRender(), BrowserPanelColor());
	const bool MenuUiPerfEnabled = QmPerfEnabled();
	const auto MenuUiStartTime = MenuUiPerfEnabled ? time_get_nanoseconds() : std::chrono::nanoseconds::zero();
	const int64_t ExpandNow = time_get();
	const int64_t ExpandFreq = std::max<int64_t>(1, time_freq());
	const float FontSize = 10.0f;
	const float SpacingH = FRIENDS_CATEGORY_ROW_GAP;
	// 标签按译文实测宽度收窄，不再常驻预留 32 单位；只在真正跟随时占位。
	// 高度、内边距、字号都交给 ui_tag（固定档），右缘让出 6 单位，避免胶囊边框
	// 和卡片彩虹描边贴在一起。
	constexpr float FollowTagRightInset = 6.0f;
	constexpr float FollowTagGap = 4.0f;
	const float FollowTagWidth = ui_tag::MeasureWidth(TextRender(), Localize("Follow"));
	const float FollowTagSlotWidth = FollowTagWidth + FollowTagRightInset;

	if(s_RemoveFriendPending && !Ui()->RenderOnly())
	{
		if(s_RemoveFriendConfirm.m_Result == CUi::SConfirmPopupContext::CONFIRMED)
		{
			s_RemoveFriendPending = false;
			PopupConfirmRemoveFriend();
		}
		else if(s_RemoveFriendConfirm.m_Result == CUi::SConfirmPopupContext::CANCELED || !Ui()->IsPopupOpen(&s_RemoveFriendConfirm))
		{
			s_RemoveFriendPending = false;
			PopupCancelRemoveFriend();
		}
	}

	FriendlistOnUpdate();
	CUIRect List = View;
	const float SearchHeight = RenderServerbrowserFriendsSearch(View);
	CUiScopedSurfaceText ListSurfaceText(TextRender(), BrowserPanelColor());
	List.h = std::max(0.0f, List.h - SearchHeight);
	List.HSplitTop(std::min(FRIENDS_LIST_TOP_INSET, List.h), nullptr, &List);

	const IFriends &Friends = *GameClient()->Friends();
	const int NumCategories = std::max(1, Friends.NumCategories());
	const bool IgnoreClan = g_Config.m_ClFriendsIgnoreClan != 0;
	if(!m_BrowserFriendList.Update(Friends, *ServerBrowser(), IgnoreClan))
		return;
	const auto &vvFriends = m_BrowserFriendList.Groups();
	const auto &vFollowedClans = m_BrowserFriendList.FollowedClans();
	if(m_FollowedClanUiRevision != Friends.Revision() && !Ui()->RenderOnly())
	{
		std::unordered_set<std::string_view> Tags;
		for(const auto &Clan : vFollowedClans)
			Tags.insert(Clan.m_Tag);
		std::erase_if(m_FollowedClanUi, [&](const auto &Entry) { return !Tags.contains(Entry.first); });
		m_FollowedClanUiRevision = Friends.Revision();
		if(m_aFollowedClanLocateTag[0] != '\0' && !Tags.contains(m_aFollowedClanLocateTag))
			m_aFollowedClanLocateTag[0] = '\0';
	}
	const bool CanAddFriends = Friends.NumFriends() < IFriends::MAX_FRIENDS;
	const CServerInfo *pSelectedServer = ServerBrowser()->SortedGet(m_SelectedServerIndex);
	int ClanOnlineCount = 0;
	for(const auto &Clan : vFollowedClans)
		ClanOnlineCount += (int)Clan.m_vMembers.size();
	int PlayerItems = 0;
	for(const auto &vFriends : vvFriends)
		PlayerItems += (int)vFriends.size();
	const int TotalFriendItems = PlayerItems + ClanOnlineCount;
	m_vFriendTooltipText.clear();
	m_vFriendTooltipText.resize(TotalFriendItems);
	int VisibleFriendItems = 0;

	static CScrollRegion s_FriendsMoveCategoryPopupScrollRegion;
	static CScrollRegion s_FriendsActionPopupScrollRegion;
	const auto IsLocatedPlayer = [&](const CQmBrowserFriendList::CItem &Item) {
		return m_aFriendLocateName[0] != '\0' && Item.FriendState() == IFriends::FRIEND_PLAYER &&
		       str_comp(Item.Name(), m_aFriendLocateName) == 0 && (IgnoreClan || str_comp(Item.Clan(), m_aFriendLocateClan) == 0);
	};
	if(!Ui()->RenderOnly() && m_aFriendLocateName[0] != '\0')
	{
		const auto Group = std::find_if(vvFriends.begin(), vvFriends.end(), [&](const auto &vGroup) {
			return std::any_of(vGroup.begin(), vGroup.end(), IsLocatedPlayer);
		});
		if(Group != vvFriends.end())
			ExpandBrowserFriendsCategory((int)(Group - vvFriends.begin()));
		else
			m_aFriendLocateName[0] = '\0';
	}

	// friends list
	static CScrollRegion s_ScrollRegion;
	SQmScrollRequest ScrollRequest;
	ScrollRequest.m_Profile = EQmScrollProfile::MENU_LIST;
	ScrollRequest.m_RowExtent = 24.0f;
	ScrollRequest.m_RowsPerStep = 3;
	const SQmResolvedScrollPolicy ScrollPolicy = QmResolveScrollPolicy(ScrollRequest);
	CScrollRegionParams ScrollParams = QmScrollRegionParamsFromPolicy(ScrollPolicy);
	// 好友列表与非覆盖式面板共用同一档轨道：**没有滚动条时内容占满全宽**，
	// 轨道出现时占位宽度动画过渡（m_AnimateScrollbarReserve），卡片与分类表头
	// 连续让位而不是整段横跳。展开/折叠动画期间内容高度逐帧变化，占位动画把
	// 「本帧是否溢出」的跳变吸收掉，所以既不需要恒定让位，也不会瞬移。
	ApplyFriendsScrollbar(ScrollParams, ui_token::radius::CARD);
	s_ScrollRegion.Begin(&List, &ScrollParams);

	// 视口宽度直接取滚动区裁剪区：占位（含动画中的占位）已经由 Begin 从裁剪区里扣掉，
	// 拖动悬停判定与插入提示线都按内容宽算，不会伸到轨道下面去。
	CUIRect ListViewport = *s_ScrollRegion.ClipRect();
	const float UiScale = 1.0f;
	const float CategoryDropPreviewThickness = std::clamp(3.0f * UiScale, 2.0f, 4.0f);
	const float CategoryDragOutlineThickness = std::clamp(2.0f * UiScale, 1.0f, 2.0f);
	const ColorRGBA CategoryDropPreviewColor(0.2f, 0.9f, 0.4f, 0.9f);
	const ColorRGBA CategoryDragOutlineColor(1.0f, 0.85f, 0.2f, 0.9f);
	const ColorRGBA CategoryDragGhostColor(0.08f, 0.09f, 0.12f, 0.55f);

	static SFriendsCategoryDragState s_CategoryDragState;
	static SFriendsPlayerDragState s_FriendDragState;

	struct SFriendsCategoryDropPreview
	{
		bool m_Active = false;
		bool m_Valid = false;
		int m_DraggedIndex = -1;
		int m_TargetIndex = -1;
		CUIRect m_LineRect = {};
	};
	static SFriendsCategoryDropPreview s_CategoryDropPreview;

	struct SFriendsCategoryHeaderInfo
	{
		int m_CategoryIndex = -1;
		CUIRect m_Rect = {};
	};

	auto ResetCategoryDragState = [&]() {
		s_CategoryDragState = SFriendsCategoryDragState();
		s_CategoryDropPreview = SFriendsCategoryDropPreview();
	};
	auto ResetFriendDragState = [&]() {
		if(Ui()->IsActiveItem(&s_FriendDragState) || (s_FriendDragState.m_pPressedItem != nullptr && Ui()->IsActiveItem(s_FriendDragState.m_pPressedItem)))
			Ui()->SetActiveItem(nullptr);
		s_FriendDragState = SFriendsPlayerDragState();
	};

	auto DrawCategoryDragOutline = [&](const CUIRect &Rect) {
		CUIRect Line = Rect;
		Line.HSplitTop(CategoryDragOutlineThickness, &Line, nullptr);
		Line.Draw(CategoryDragOutlineColor, IGraphics::CORNER_NONE, 0.0f);

		Line = Rect;
		Line.HSplitBottom(CategoryDragOutlineThickness, nullptr, &Line);
		Line.Draw(CategoryDragOutlineColor, IGraphics::CORNER_NONE, 0.0f);

		Line = Rect;
		Line.VSplitLeft(CategoryDragOutlineThickness, &Line, nullptr);
		Line.Draw(CategoryDragOutlineColor, IGraphics::CORNER_NONE, 0.0f);

		Line = Rect;
		Line.VSplitRight(CategoryDragOutlineThickness, nullptr, &Line);
		Line.Draw(CategoryDragOutlineColor, IGraphics::CORNER_NONE, 0.0f);
	};

	auto MoveCategoryExpandedState = [&](int FromIndex, int ToIndex) {
		if(FromIndex < 0 || ToIndex < 0 || FromIndex == ToIndex || FromIndex >= (int)m_vFriendsCategoryExpanded.size() || ToIndex >= (int)m_vFriendsCategoryExpanded.size())
			return;

		const unsigned char Expanded = m_vFriendsCategoryExpanded[FromIndex];
		if(FromIndex < ToIndex)
		{
			for(int Index = FromIndex; Index < ToIndex; ++Index)
				m_vFriendsCategoryExpanded[Index] = m_vFriendsCategoryExpanded[Index + 1];
		}
		else
		{
			for(int Index = FromIndex; Index > ToIndex; --Index)
				m_vFriendsCategoryExpanded[Index] = m_vFriendsCategoryExpanded[Index - 1];
		}
		m_vFriendsCategoryExpanded[ToIndex] = Expanded;
	};

	if(s_CategoryDragState.m_DraggingIndex >= NumCategories || s_CategoryDragState.m_PressedIndex >= NumCategories)
		ResetCategoryDragState();
	if(s_CategoryDragState.m_PressedIndex >= 0 &&
		(!Ui()->IsActiveItem(&m_vFriendsCategoryExpanded[s_CategoryDragState.m_PressedIndex]) || Ui()->IsPopupOpen()))
		ResetCategoryDragState();
	if(s_CategoryDragState.Update(vec2(Ui()->MouseX(), Ui()->MouseY()), Ui()->MouseButton(0)))
	{
		List.y = ListViewport.y;
		s_ScrollRegion.SetScrollOffsetY(0.0f);
	}
	const bool DraggingAnyHeader = s_CategoryDragState.m_DraggingIndex >= 0;
	if(s_FriendDragState.m_pPressedItem != nullptr)
	{
		const void *pDragActiveId = s_FriendDragState.m_Dragging || Ui()->IsActiveItem(&s_FriendDragState) ? &s_FriendDragState : s_FriendDragState.m_pPressedItem;
		if(Ui()->IsPopupOpen() || !Ui()->CheckActiveItem(pDragActiveId))
			ResetFriendDragState();
		else if(s_FriendDragState.Update(vec2(Ui()->MouseX(), Ui()->MouseY()), Ui()->MouseButton(0)))
		{
			// 列表行临时隐藏后使用独立 ID 持续拖动，避免松手被识别为加入服务器。
			Ui()->SetActiveItem(&s_FriendDragState);
			List.y = ListViewport.y;
			s_ScrollRegion.SetScrollOffsetY(0.0f);
		}
	}
	const bool DraggingFriend = s_FriendDragState.m_Dragging;
	int FriendDropCategoryIndex = -1;
	if(DraggingFriend)
		Ui()->SetHotItem(&s_FriendDragState);

	std::vector<SFriendsCategoryHeaderInfo> vCategoryHeaders;
	vCategoryHeaders.reserve(NumCategories);
	m_vFriendsCategoryManageButtons.resize(NumCategories);

	// 折叠/展开进度用文件级的本地时间状态机（同一份 0.15s + smoothstep）。菜单会被
	// 背景/出图趟与测量趟各渲染一次，动画运行时不一定逐帧喂值，所以不走 ResolveUiAnimValue；
	// 状态只在交互趟推进，其余趟只读。
	static std::vector<SLocalEasedProgress> s_vCategoryExpand;

	char aBuf[256];
	int FriendTooltipIndex = 0;
	const float IndividualTagWidth = vFollowedClans.empty() ? 0.0f : ui_tag::MeasureWidth(TextRender(), Localize("Followed separately"));
	const bool ExpandMotion = g_Config.m_QmUiMotionLevel > 0 && !Ui()->MeasurementOnly();
	const auto ExpandProgress = [&](SLocalEasedProgress &Progress, bool Expanded) {
		const float Target = Expanded ? 1.0f : 0.0f;
		if(LocalEasedProgressShouldRetarget(!Ui()->RenderOnly(), Progress.m_To, Target))
			Progress.Retarget(Target, ExpandNow, ExpandFreq);
		return ExpandMotion ? Progress.Current(ExpandNow, ExpandFreq) : Target;
	};
	const auto FriendRowHeight = [](const CQmBrowserFriendList::CItem &Item) {
		const bool ShowLastSeen = g_Config.m_QmFriendLastSeen && Item.FriendState() == IFriends::FRIEND_PLAYER && Item.ServerInfo() == nullptr;
		return FRIENDS_CARD_BASE_HEIGHT +
		       (Item.ServerInfo() != nullptr || ShowLastSeen ? FRIENDS_CARD_DETAIL_HEIGHT : 0.0f);
	};
	const auto FriendRowsHeight = [&](const std::vector<CQmBrowserFriendList::CItem> &vRows) {
		float Height = 0.0f;
		for(const auto &Item : vRows)
			Height += SpacingH + FriendRowHeight(Item);
		return Height;
	};
	// 好友卡片里的社区图标也按卡片自己的可见周期计时，避免同社区图标在服务器列表持续渲染时吞掉入场。
	static std::unordered_map<uint64_t, SCountryFlagCellEntryState> s_FriendCommunityIconEntryStates;
	const auto RenderFriendRows = [&](CUIRect GroupArea, const CUIRect &GroupClip, const std::vector<CQmBrowserFriendList::CItem> &vRows, bool CanLocate) {
		for(const auto &Friend : vRows)
		{
			GroupArea.HSplitTop(SpacingH, nullptr, &GroupArea);

			CUIRect Rect;
			const bool IsPlayerFriend = Friend.FriendState() == IFriends::FRIEND_PLAYER;
			const char *pNote = Friend.IsIndividuallyFollowed() ? Friends.GetFriendNote(Friend.Name(), Friend.Clan()) : "";
			const bool HasNote = pNote[0] != '\0';
			const bool ShowLastSeen = g_Config.m_QmFriendLastSeen && IsPlayerFriend && Friend.ServerInfo() == nullptr;
			const SQmFriendLastSeenEntry *pProfile = IsPlayerFriend && Friend.ServerInfo() == nullptr ? GameClient()->m_QmFriendLastSeen.GetProfile(Friend.Name()) : nullptr;
			const unsigned NameHash = str_quickhash(Friend.Name());
			const unsigned ClanHash = str_quickhash(Friend.Clan());
			const unsigned AddrHash = Friend.ServerInfo() != nullptr ? str_quickhash(Friend.ServerInfo()->m_aAddress) : 0;
			const uintptr_t FriendUiIdBase = QmBrowserFriendUiIdBase(NameHash, ClanHash, AddrHash, Friend.FriendState());
			const void *pListItemId = reinterpret_cast<const void *>(FriendUiIdBase | 0x1);
			const void *pRemoveButtonId = reinterpret_cast<const void *>(FriendUiIdBase | 0x3);
			const void *pCopyButtonId = reinterpret_cast<const void *>(FriendUiIdBase | 0x9);
			const void *pFollowButtonId = reinterpret_cast<const void *>(FriendUiIdBase | 0xb);
			const void *pPinButtonId = reinterpret_cast<const void *>(FriendUiIdBase | 0xd);
			const void *pFollowPlayerId = reinterpret_cast<const void *>(FriendUiIdBase | 0xf);
			const void *pCommunityTooltipId = reinterpret_cast<const void *>(FriendUiIdBase | 0x5);
			const void *pSkinTooltipId = reinterpret_cast<const void *>(FriendUiIdBase | 0x7);
			GroupArea.HSplitTop(FriendRowHeight(Friend), &Rect, &GroupArea);
			if(CanLocate && !Ui()->RenderOnly() && IsLocatedPlayer(Friend))
			{
				s_ScrollRegion.AddRect(Rect, true);
				m_aFriendLocateName[0] = '\0';
			}
			if(s_ScrollRegion.RectClipped(Rect) || Rect.y + Rect.h > GroupClip.y + GroupClip.h + 0.5f)
				continue;
			++VisibleFriendItems;

			const SQmFriendLastSeenEntry *pLastSeen = ShowLastSeen ? pProfile : nullptr;
			const CUIRect FriendRow = Rect;
			const bool Inside = Ui()->MouseHovered(&FriendRow);

			if(Friend.ServerInfo() || HasNote || IsPlayerFriend)
			{
				std::string &TooltipText = m_vFriendTooltipText[FriendTooltipIndex];
				TooltipText.clear();
				if(Friend.ServerInfo() && HasNote)
				{
					TooltipText = Localize("Click to select the server. Double-click to join the player.");
					TooltipText.append("\n");
					TooltipText.append(Localize("Note:"));
					TooltipText.append(" ");
					TooltipText.append(pNote);
				}
				else if(Friend.ServerInfo())
				{
					TooltipText = Localize("Click to select the server. Double-click to join the player.");
				}
				else if(HasNote)
				{
					TooltipText = Localize("Note:");
					TooltipText.append(" ");
					TooltipText.append(pNote);
				}
				if(IsPlayerFriend)
				{
					if(!TooltipText.empty())
						TooltipText.append("\n");
					TooltipText.append(Localize("Drag the Tee avatar to move the player to another category."));
				}
				if(ShowLastSeen)
				{
					if(!TooltipText.empty())
						TooltipText.append("\n");
					TooltipText.append(Localize("DDStats shows UTC dates, updates daily and matches players by name only."));
				}
				// 好友卡片在右栏，提示贴卡片左侧向左弹出，避免盖住卡片本身与右侧动作区。
				GameClient()->m_Tooltips.DoToolTipFromSide(pListItemId, &Rect, TooltipText.c_str(), EQmTooltipPlacement::LEFT, 320.0f);
			}
			++FriendTooltipIndex;
			const bool IsOffline = Friend.ServerInfo() == nullptr;
			const bool CanFollow = Friend.Name()[0] != '\0';
			const bool FollowingThisFriend = GameClient()->m_CrossServerFollow.IsFollowing(Friend.Name(), Friend.Clan());
			const bool InSelectedServer = pSelectedServer != nullptr && Friend.ServerInfo() && Friend.ServerInfo()->m_ServerIndex == pSelectedServer->m_ServerIndex;
			const ColorRGBA Color = PlayerBackgroundColor(Friend.FriendState() == IFriends::FRIEND_PLAYER, Friend.FriendState() == IFriends::FRIEND_CLAN, IsOffline ? true : Friend.IsAfk(), InSelectedServer, Inside);
			const bool FeedbackMotion = g_Config.m_QmUiMotionLevel > 0 && !Ui()->MeasurementOnly();
			CUiV2AnimationRuntime *pAnimRuntime = Ui()->QmAnimationRuntime();
			DrawRoundedSurface(Ui(), FriendRow, Color, ColorRGBA(), ui_token::server_browser::FRIENDS_CARD_RADIUS);
			Rect.Margin(FRIENDS_CARD_PADDING, &Rect);
			const uint64_t FollowTagKey = BuildUiAnimNodeKey(MakeUiScopeHash("browser_friend_follow_tag"), FriendUiIdBase);
			const float FollowTagTargetWidth = FollowingThisFriend ? FollowTagSlotWidth : 0.0f;
			const float FollowTagTargetAlpha = FollowingThisFriend ? 1.0f : 0.0f;
			float FollowTagCurrentWidth = FollowTagTargetWidth;
			float FollowTagAlpha = FollowTagTargetAlpha;
			if(FeedbackMotion && pAnimRuntime != nullptr)
			{
				FollowTagCurrentWidth = ResolveUiAnimValue(*pAnimRuntime, FollowTagKey, EUiAnimProperty::WIDTH, FollowTagTargetWidth, ui_token::motion::HOVER_FADE.m_DurationSec, ui_token::motion::HOVER_FADE.m_Easing);
				FollowTagAlpha = ResolveUiAnimValue(*pAnimRuntime, FollowTagKey, EUiAnimProperty::ALPHA, FollowTagTargetAlpha, ui_token::motion::HOVER_FADE.m_DurationSec, ui_token::motion::HOVER_FADE.m_Easing);
			}
			FollowTagCurrentWidth = std::clamp(FollowTagCurrentWidth, 0.0f, FollowTagSlotWidth);
			FollowTagAlpha = std::clamp(FollowTagAlpha, 0.0f, 1.0f);
			// 只有跟随时才让标签参与布局；退场期间保留逐渐收窄的槽位，避免瞬间回弹。
			CUIRect FollowSlot{};
			if(FollowTagCurrentWidth > 0.5f)
			{
				Rect.VSplitRight(FollowTagCurrentWidth, &Rect, &FollowSlot);
				Rect.VSplitRight(FollowTagGap, &Rect, nullptr);
			}
			if(FollowTagAlpha > 0.01f)
				DrawFriendFollowRing(Ui(), FriendRow, FollowTagAlpha, FeedbackMotion);
			if(FollowSlot.w > 0.5f && FollowTagAlpha > 0.01f)
			{
				// 胶囊统一由标签组件画：高度/内边距/字号固定，颜色取好友卡片
				// 主色（accent）派生的一档更深色——同一色系、更实，读作「这张卡
				// 上的状态」；右缘让 6 单位，避免边框压到卡片彩虹描边。
				CUIRect FollowTag = FollowSlot;
				FollowTag.w = std::max(0.0f, FollowTag.w - FollowTagRightInset);
				FollowTag = ui_tag::FitRect(FollowTag, std::min(FollowTagWidth, FollowTag.w));
				// 文字等槽位展开到接近满宽再画，避免中途把 "Follow" 压成 "F…"。
				if(FollowTagCurrentWidth >= FollowTagSlotWidth * 0.9f)
				{
					const ColorRGBA FollowColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmUiAccentColor));
					ui_tag::DrawInRect(Ui(), FollowTag, Localize("Follow"), ui_tag::EColorMode::DERIVED, FollowColor, nullptr, FollowTagAlpha);
				}
			}

			const auto Actions = QmBrowserFriendActions(Rect, Inside, IsPlayerFriend, CanFollow, Friend.IsPinned(),
				Friend.IsIndividuallyFollowed() ? IndividualTagWidth : 0.0f, CanAddFriends, g_Config.m_QmFriendAutoFollow != 0);
			const unsigned RowFlags = Actions.RowButtonFlags(Ui()->MousePos());
			int ButtonResult = Ui()->DoButtonLogic(pListItemId, 0, &FriendRow, RowFlags);
			CUIRect NameLabel, ClanLabel, InfoLabel;
			Rect.VSplitLeft(FRIENDS_CARD_PADDING, nullptr, &Rect);

			if(Friend.ServerInfo() || ShowLastSeen)
				Rect.HSplitBottom(FRIENDS_CARD_DETAIL_HEIGHT, &Rect, &InfoLabel);
			Rect.HSplitTop(FRIENDS_CARD_BODY_HEIGHT, &Rect, nullptr);

			// tee
			CUIRect Skin;
			Rect.VSplitLeft(Rect.h, &Skin, &Rect);
			Rect.VSplitLeft(FRIENDS_ACTION_GAP, nullptr, &Rect);
			const char *pFriendSkin = Friend.Skin();
			bool FriendCustomSkinColors = Friend.CustomSkinColors();
			int FriendSkinColorBody = Friend.CustomSkinColorBody();
			int FriendSkinColorFeet = Friend.CustomSkinColorFeet();
			if(pFriendSkin[0] == '\0' && pProfile != nullptr && !pProfile->m_SkinName.empty())
			{
				pFriendSkin = pProfile->m_SkinName.c_str();
				FriendCustomSkinColors = pProfile->m_CustomSkinColors;
				FriendSkinColorBody = pProfile->m_SkinColorBody;
				FriendSkinColorFeet = pProfile->m_SkinColorFeet;
			}
			else if(pFriendSkin[0] == '\0')
			{
				pFriendSkin = "default";
				FriendCustomSkinColors = false;
				FriendSkinColorBody = 0;
				FriendSkinColorFeet = 0;
			}
			if(pFriendSkin[0] != '\0')
			{
				const CTeeRenderInfo TeeInfo = GetTeeRenderInfo(vec2(Skin.w, Skin.h), pFriendSkin, FriendCustomSkinColors, FriendSkinColorBody, FriendSkinColorFeet);
				RenderTools()->RenderIdleTeeAtCenter(&TeeInfo, vec2(Skin.x + Skin.w / 2.0f, Skin.y + Skin.h * 0.55f), Friend.IsAfk() ? EMOTE_BLINK : EMOTE_NORMAL);
				Ui()->DoButtonLogic(pSkinTooltipId, 0, &Skin, BUTTONFLAG_NONE);
				GameClient()->m_Tooltips.DoToolTip(pSkinTooltipId, &Skin, pFriendSkin);
			}
			Rect.HSplitTop(FRIENDS_CARD_NAME_HEIGHT, &NameLabel, &ClanLabel);

			SLabelProperties FriendLabelProps;
			FriendLabelProps.m_MaxWidth = Actions.LabelMaxWidth(NameLabel.x);
			FriendLabelProps.m_DisallowNewline = true;
			FriendLabelProps.m_EllipsisAtEnd = true;
			if(FriendLabelProps.m_MaxWidth > 0.0f)
			{
				Ui()->DoLabel(&NameLabel, Friend.Name(), FontSize - 1.0f, TEXTALIGN_ML, FriendLabelProps);
				Ui()->DoLabel(&ClanLabel, Friend.Clan(), FontSize - 2.0f, TEXTALIGN_ML, FriendLabelProps);
			}

			if(Friend.ServerInfo())
			{
				SCountryFlagCellEntryState &IconState = s_FriendCommunityIconEntryStates[static_cast<uint64_t>(FriendUiIdBase)];
				const int64_t IconEntryStart = ResolveCountryFlagCellEntryStart(IconState, true, Ui()->MeasurementOnly(), ExpandNow, ExpandFreq);
				RenderBrowserFriendServerLine(InfoLabel, *Friend.ServerInfo(), pCommunityTooltipId, FontSize - 2.0f, IconEntryStart);
			}
			else if(ShowLastSeen)
			{
				FormatOfflineLastSeenLabel(aBuf, sizeof(aBuf), BrowserFriendLastSeenValue(pLastSeen));
				RenderBrowserFriendLabel(Ui(), InfoLabel, aBuf, FontSize - 2.0f);
			}

			const IUiContext Context = ui_widget::ControlContext(Ui());
			const auto DoAction = [&](const CUIRect &IconRect, const void *pId, EQmIcon Icon, const char *pGlyph, int Checked, const char *pTooltip, const ui_widget::SIconButtonIconDraw *pDraw = nullptr) {
				const CUIRect Hit = decltype(Actions)::HitRect(IconRect);
				const bool Pressed = ui_widget::DoIconButton(Context, pId, Icon, pGlyph, Checked, IconRect, decltype(Actions)::ACTION_BUTTON_FLAGS, IGraphics::CORNER_ALL, true, std::nullopt, true, &Hit, pDraw) != 0;
				GameClient()->m_Tooltips.DoToolTip(pId, &IconRect, pTooltip);
				if(Pressed)
					ButtonResult = 0;
				return Pressed;
			};

			if(Actions.m_Pin && DoAction(*Actions.m_Pin, pPinButtonId, EQmIcon::ARROW_LINE_UP, FONT_ICON_ARROW_LINE_UP, Friend.IsPinned(), Friend.IsPinned() ? Localize("Unpin player") : Localize("Pin player")))
				GameClient()->Friends()->SetFriendPinned(Friend.Name(), Friend.Clan(), !Friend.IsPinned());

			if(Actions.m_Follow)
			{
				ui_widget::SIconSwapBinding FollowBinding = ui_widget::ResolveIconSwapBinding(
					Context, EQmIconSwapPair::PLAY_STOP,
					EQmIcon::PLAY, FONT_ICON_PLAY,
					EQmIcon::STOP, FONT_ICON_STOP,
					FollowingThisFriend ? 1.0f : 0.0f, str_quickhash("friend-follow-icon"), pFollowButtonId, 0.24f, true);
				ui_widget::SIconButtonIconDraw FollowDraw{&ui_widget::DrawIconSwapBinding, &FollowBinding};
				if(DoAction(*Actions.m_Follow, pFollowButtonId, EQmIcon::COUNT, nullptr, FollowingThisFriend, FollowingThisFriend ? Localize("Stop following across servers") : Localize("Follow this player across servers"), &FollowDraw))
					GameClient()->m_CrossServerFollow.Toggle(Friend.Name(), Friend.Clan(), Friend.ServerInfo());
			}
			if(Actions.m_Copy && DoAction(*Actions.m_Copy, pCopyButtonId, EQmIcon::COPY, FONT_ICON_COPY, 0, Localize("Copy player name")))
				Input()->SetClipboardText(Friend.Name());
			if(Actions.m_Remove && DoAction(*Actions.m_Remove, pRemoveButtonId, EQmIcon::TRASH, FONT_ICON_TRASH, 0, Localize("Unfollow player")))
				ShowBrowserUnfollowConfirmation(Friend.Name(), Friend.Clan());
			if(Actions.m_FollowPlayer && DoAction(*Actions.m_FollowPlayer, pFollowPlayerId, EQmIcon::PLUS, FONT_ICON_PLUS, 0, Localize("Follow this player separately")))
				OpenBrowserPlayerFollowCategories(Friend.Name(), Friend.Clan());
			if(Actions.m_IndividuallyFollowed)
			{
				const ColorRGBA TagBase = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClFriendsListFriendColor));
				ui_tag::DrawInRect(Ui(), ui_tag::FitRect(*Actions.m_IndividuallyFollowed, IndividualTagWidth), Localize("Followed separately"), ui_tag::EColorMode::DERIVED, TagBase);
			}
			if(IsPlayerFriend && Ui()->MouseButtonClicked(0) && Inside && Ui()->MouseHovered(&Skin) && (RowFlags & BUTTONFLAG_LEFT) && !Ui()->IsPopupOpen() && (Ui()->IsActiveItem(pListItemId) || Ui()->ActiveItem() == nullptr))
			{
				s_FriendDragState.Begin(pListItemId, Friend.FriendState(), Friend.Name(), Friend.Clan(), GameClient()->Friends()->GetFriendCategory(Friend.Name(), Friend.Clan()), FriendRow, vec2(Ui()->MouseX(), Ui()->MouseY()));
				if(Ui()->ActiveItem() == nullptr)
					Ui()->SetActiveItem(&s_FriendDragState);
			}

			if(ButtonResult == 2)
			{
				m_FriendsActionPopupContext.Reset();
				m_FriendsActionPopupContext.m_pScrollRegion = &s_FriendsActionPopupScrollRegion;
				m_vFriendsActionEntries.clear();
				StyleFriendsSelectionPopup(m_FriendsActionPopupContext);

				const auto AddAction = [&](const char *pLabel, EFriendAction Action) {
					m_FriendsActionPopupContext.m_vEntries.emplace_back(pLabel);
					m_vFriendsActionEntries.push_back(Action);
				};
				if(IsPlayerFriend)
				{
					AddAction(Localize("Move to category"), FRIEND_ACTION_MOVE_CATEGORY);
					AddAction(Localize("Edit note"), FRIEND_ACTION_EDIT_NOTE);
					if(HasNote)
						AddAction(Localize("Clear note"), FRIEND_ACTION_CLEAR_NOTE);
				}
				else if(CanFollow && CanAddFriends && !Friend.IsIndividuallyFollowed())
					AddAction(Localize("Follow this player separately"), FRIEND_ACTION_FOLLOW_PLAYER);

				if(CanFollow)
				{
					if(g_Config.m_QmFriendAutoFollow != 0 || FollowingThisFriend)
						AddAction(FollowingThisFriend ? Localize("Stop following across servers") : Localize("Follow this player across servers"), FollowingThisFriend ? FRIEND_ACTION_STOP_FOLLOW : FRIEND_ACTION_FOLLOW);
					AddAction(Localize("Copy player name"), FRIEND_ACTION_COPY_NAME);
				}
				if(CanAddFriends && Friend.Clan()[0] != '\0' && Friends.GetFriendState("", Friend.Clan()) != IFriends::FRIEND_CLAN)
				{
					str_format(aBuf, sizeof(aBuf), Localize("Follow their clan [%s]"), Friend.Clan());
					AddAction(aBuf, FRIEND_ACTION_FOLLOW_CLAN);
				}
				if(IsPlayerFriend)
					AddAction(Localize("Unfollow player"), FRIEND_ACTION_REMOVE);

				if(!m_FriendsActionPopupContext.m_vEntries.empty())
				{
					str_copy(m_aFriendActionName, Friend.Name(), sizeof(m_aFriendActionName));
					str_copy(m_aFriendActionClan, Friend.Clan(), sizeof(m_aFriendActionClan));
					m_FriendActionServerAddress = Friend.ServerInfo() ? Friend.ServerInfo()->m_aAddress : "";
					m_HasFriendAction = true;
					Ui()->ShowPopupSelection(Ui()->MouseX(), Ui()->MouseY(), &m_FriendsActionPopupContext);
				}

				ButtonResult = 0;
			}

			// handle click and double click on item
			if(ButtonResult == 1 && Friend.ServerInfo())
			{
				str_copy(g_Config.m_UiServerAddress, Friend.ServerInfo()->m_aAddress);
				m_ServerBrowserShouldRevealSelection = true;
				if(Ui()->DoDoubleClickLogic(pListItemId))
				{
					Connect(g_Config.m_UiServerAddress);
				}
			}
		}
	};

	static CButtonContainer s_AddClanButton, s_EmptyClansQuickButton;
	if(s_vCategoryExpand.size() < (size_t)NumCategories)
		s_vCategoryExpand.resize(NumCategories);
	for(int CategoryIndex = 0; CategoryIndex < NumCategories; ++CategoryIndex)
	{
		// header
		CUIRect Header, HeaderAction, GroupIcon, GroupLabel, ManageButton, AddClanButton;
		List.HSplitTop(FRIENDS_CATEGORY_HEIGHT, &Header, &List);
		s_ScrollRegion.AddRect(Header);
		vCategoryHeaders.push_back({CategoryIndex, Header});
		const char *pCategoryName = Friends.GetCategory(CategoryIndex);
		const bool ClanCategory = IsClanMembersCategory(pCategoryName);
		const bool CanReorderCategory = QmFriendsCategoryCanReorder(pCategoryName);
		// 表头矩形是「胶囊 / 切换热区 / 齿轮 / 图标 + 标签」四段派生的唯一来源：两处
		// Split 都拿同一条未改写的 Header 当输入。此前先 Header.VSplitLeft(...) 改写
		// 自身，再把改窄后的矩形拿去切齿轮——齿轮位置只是两处宽度差刚好抵消才对得上；
		// 拖拽描边更糟：用的是改写后的 Header，左端整整少一个图标宽（15），
		// 和胶囊本身不同宽。
		SplitFriendsCategoryHeaderRects(Header, &HeaderAction, &ManageButton);
		if(ClanCategory)
		{
			HeaderAction.VSplitRight(std::min(HeaderAction.w, Header.h), &HeaderAction, &AddClanButton);
			AddClanButton.Margin(std::min(FRIENDS_CATEGORY_BUTTON_INSET, AddClanButton.w * 0.5f), &AddClanButton);
		}
		const bool HeaderInside = Ui()->MouseHovered(&HeaderAction);
		const bool FriendDropHovered = DraggingFriend && HeaderInside && Ui()->MouseHovered(&ListViewport);
		const bool FriendDropAllowed = s_FriendDragState.CanDropTo(pCategoryName);
		if(FriendDropHovered && FriendDropAllowed)
			FriendDropCategoryIndex = CategoryIndex;
		const bool DraggingThisHeader = s_CategoryDragState.m_DraggingIndex == CategoryIndex;
		const bool HeaderHovered = HeaderInside || DraggingThisHeader;
		const bool PopupOpen = Ui()->IsPopupOpen(&m_FriendsCategoryPopupContext) &&
				       str_comp_nocase(m_FriendsCategoryPopupContext.m_aCategoryName, pCategoryName) == 0;
		ColorRGBA HeaderColor = ui_token::color::NEUTRAL_WHITE;
		if(str_comp_nocase(pCategoryName, IFriends::DEFAULT_CATEGORY) == 0)
			HeaderColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClFriendsListFriendColor));
		else if(ClanCategory)
			HeaderColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClFriendsListClanColor));
		// 三行填充共用同一档 alpha（静止 0.25 / 悬停或弹层 0.4）：基色只承担「好友 /
		// 战队 / 中立」这一层语义，不再让某一行单独改 alpha。半透明胶囊两端融进背景
		// 的程度一变，同一张图里的三个表头就会被读成三个不同长度——这正是「宽度不
		// 一致」的观感来源；宽度本身由上面那次恒定让位保证（有无轨道、展开多少都一样）。
		HeaderColor.a = HeaderHovered || PopupOpen ? 0.4f : 0.25f;
		if(FriendDropHovered)
			HeaderColor = FriendDropAllowed ? ColorRGBA(0.2f, 0.9f, 0.4f, 0.5f) : ColorRGBA(0.9f, 0.25f, 0.2f, 0.4f);
		// 分类表头是横条，端头直接用半圆：和页面里其它胶囊背景同一种形状。
		DrawRoundedSurface(Ui(), Header, HeaderColor, ui_token::color::COLOR_TRANSPARENT, ui_token::radius::PILL);
		HeaderAction.VSplitLeft(std::min(HeaderAction.w, Header.h), &GroupIcon, &GroupLabel);
		GroupIcon.Margin(std::min(FRIENDS_CATEGORY_BUTTON_INSET, GroupIcon.w * 0.5f), &GroupIcon);
		// 拖拽期间收起内容，顶层分类与战队子项都只在交互趟推进展开进度。
		const bool WantsExpanded = m_vFriendsCategoryExpanded[CategoryIndex] && !DraggingAnyHeader && !DraggingFriend;
		const float ExpandT = ExpandProgress(s_vCategoryExpand[CategoryIndex], WantsExpanded);
		const IUiContext GroupIconCtx = ui_widget::ControlContext(Ui());
		RenderSettingsCardCollapseButton(GroupIconCtx, GroupIcon, !WantsExpanded, 1.0f, &m_vFriendsCategoryExpanded[CategoryIndex]);
		if(ClanCategory)
			str_format(aBuf, sizeof(aBuf), Localize("Followed clans (%d · %d online)"), (int)vFollowedClans.size(), ClanOnlineCount);
		else
			str_format(aBuf, sizeof(aBuf), "%s (%d)", LocalizeFriendsCategory(pCategoryName), (int)vvFriends[CategoryIndex].size());
		RenderBrowserFriendLabel(Ui(), GroupLabel, aBuf, FontSize);
		if(DraggingThisHeader)
			DrawCategoryDragOutline(Header);

		auto OpenCategoryManagePopup = [&]() {
			m_FriendsCategoryPopupContext.m_pMenus = this;
			str_copy(m_FriendsCategoryPopupContext.m_aCategoryName, pCategoryName);
			m_FriendsCategoryPopupContext.m_aAddFriendTarget[0] = '\0';
			m_FriendsCategoryPopupContext.m_aAddFriendTargetClan[0] = '\0';
			m_FriendsCategoryPopupContext.m_Mode = CFriendsCategoryPopupContext::MODE_ACTIONS;
			m_FriendsCategoryPopupContext.m_NameInput.Clear();
			const CUIRect Panel = CMenus::SecondaryPanelRect(Ui()->MouseX(), Ui()->MouseY(), FRIENDS_MANAGE_MENU_WIDTH, CMenus::FriendsCategoryActionsPopupHeight() + CUi::PopupMenuContentInset(), *Ui()->Screen());
			Ui()->DoPopupMenu(&m_FriendsCategoryPopupContext, Panel.x, Panel.y, Panel.w, Panel.h, &m_FriendsCategoryPopupContext, PopupFriendsCategory, FriendsPopupProperties());
		};
		if(ClanCategory)
		{
			if(Ui()->DoButton_QmIcon(&s_AddClanButton, EQmIcon::PLUS, FONT_ICON_PLUS, 0, &AddClanButton, BUTTONFLAG_LEFT | BUTTONFLAG_CURRENT_HIT) && !DraggingAnyHeader && !DraggingFriend)
				FocusBrowserClanSearch();
			GameClient()->m_Tooltips.DoToolTipFromSide(&s_AddClanButton, &AddClanButton, Localize("Follow a new clan"), EQmTooltipPlacement::LEFT, FRIENDS_TOOLTIP_WIDTH);
		}
		if(Ui()->DoButton_QmIcon(&m_vFriendsCategoryManageButtons[CategoryIndex], EQmIcon::GEAR, FONT_ICON_GEAR, 0, &ManageButton, BUTTONFLAG_LEFT) && !DraggingAnyHeader && !DraggingFriend)
		{
			OpenCategoryManagePopup();
		}
		GameClient()->m_Tooltips.DoToolTip(&m_vFriendsCategoryManageButtons[CategoryIndex], &ManageButton, ClanCategory ? Localize("Manage followed clans") : Localize("Manage categories"));
		GameClient()->m_Tooltips.DoToolTip(&m_vFriendsCategoryExpanded[CategoryIndex], &HeaderAction,
			CanReorderCategory ? Localize("Drag to reorder; right-click or use the gear to manage") : Localize("Click to expand or collapse; right-click or use the gear to manage"));

		const int HeaderResult = Ui()->DoButtonLogic(&m_vFriendsCategoryExpanded[CategoryIndex], 0, &HeaderAction, BUTTONFLAG_LEFT | BUTTONFLAG_RIGHT);
		if(CanReorderCategory && !DraggingAnyHeader && !DraggingFriend && Ui()->MouseButtonClicked(0) && HeaderInside && !Ui()->IsPopupOpen() && Ui()->IsActiveItem(&m_vFriendsCategoryExpanded[CategoryIndex]))
			s_CategoryDragState.Begin(CategoryIndex, Header, vec2(Ui()->MouseX(), Ui()->MouseY()));
		if(!DraggingAnyHeader && HeaderResult == 2 && !DraggingFriend)
		{
			OpenCategoryManagePopup();
		}
		else if(!DraggingAnyHeader && HeaderResult == 1 && !DraggingFriend)
		{
			m_vFriendsCategoryExpanded[CategoryIndex] = !m_vFriendsCategoryExpanded[CategoryIndex];
			SaveFriendsCategoryExpandedState();
		}

		if(ExpandT > 0.0f)
		{
			const auto &vRows = vvFriends[CategoryIndex];
			const char *pEmptyText = nullptr;
			if(ClanCategory && vFollowedClans.empty())
				pEmptyText = Localize("Follow clans by tag. Their members appear here when online.");
			else if(PlayerItems == 0 && str_comp(pCategoryName, IFriends::DEFAULT_CATEGORY) == 0)
				pEmptyText = Localize("Search by name below or use the heart in the server info tab to follow a player.");
			const bool QuickClan = ClanCategory && vFollowedClans.empty() && CanAddFriends && g_Config.m_PlayerClan[0] != '\0';
			const float EmptyHeight = pEmptyText != nullptr ?
							  TextRender()->TextBoundingBox(FontSize, pEmptyText, -1, std::max(0.0f, List.w - 2.0f * FRIENDS_CARD_PADDING)).m_H + 2.0f * FRIENDS_CARD_PADDING :
							  0.0f;
			float GroupHeight = EmptyHeight + (QuickClan ? FRIENDS_SEARCH_QUICK_HEIGHT : 0.0f);
			std::vector<float> vClanBodyHeights;
			if(ClanCategory)
			{
				vClanBodyHeights.reserve(vFollowedClans.size());
				for(const auto &Clan : vFollowedClans)
				{
					auto &State = m_FollowedClanUi[Clan.m_Tag];
					const float BodyHeight = Clan.m_vMembers.empty() ? FRIENDS_CLAN_EMPTY_ROW_HEIGHT :
											   Clan.m_vMembers.size() * (FRIENDS_CARD_ONLINE_HEIGHT + SpacingH);
					const float VisibleBody = BodyHeight * ExpandProgress(State.m_Progress, State.m_Expanded);
					vClanBodyHeights.push_back(VisibleBody);
					GroupHeight += SpacingH + FRIENDS_CATEGORY_HEIGHT + VisibleBody;
				}
			}
			else
				GroupHeight += FriendRowsHeight(vRows);

			CUIRect GroupArea = List;
			const CUIRect GroupClip{List.x, List.y, List.w, GroupHeight * ExpandT};
			List.y += GroupClip.h;
			List.h -= GroupClip.h;
			s_ScrollRegion.AddRect(GroupClip);
			if(GroupClip.h > 0.0f)
			{
				Ui()->ClipEnable(&GroupClip);
				if(pEmptyText != nullptr)
				{
					CUIRect Empty;
					GroupArea.HSplitTop(EmptyHeight, &Empty, &GroupArea);
					Empty.Margin(std::min(FRIENDS_CARD_PADDING, Empty.w * 0.5f), &Empty);
					SLabelProperties Props;
					Props.m_MaxWidth = Empty.w;
					Ui()->DoLabel(&Empty, pEmptyText, FontSize, TEXTALIGN_ML, Props);
				}
				if(QuickClan)
				{
					CUIRect Quick;
					GroupArea.HSplitTop(FRIENDS_SEARCH_QUICK_HEIGHT, &Quick, &GroupArea);
					RenderBrowserQuickFollowClan(Quick, g_Config.m_PlayerClan, s_EmptyClansQuickButton);
				}
				if(!ClanCategory)
					RenderFriendRows(GroupArea, GroupClip, vRows, ExpandT >= 1.0f);
				else
				{
					const float Indent = std::min(FRIENDS_CLAN_GROUP_INDENT, GroupArea.w);
					GroupArea.VSplitLeft(Indent, nullptr, &GroupArea);
					for(size_t Index = 0; Index < vFollowedClans.size() && GroupArea.y < GroupClip.y + GroupClip.h; ++Index)
					{
						const auto &Clan = vFollowedClans[Index];
						auto &State = m_FollowedClanUi[Clan.m_Tag];
						CUIRect ClanHeader, ClanBody;
						GroupArea.HSplitTop(SpacingH, nullptr, &GroupArea);
						GroupArea.HSplitTop(FRIENDS_CATEGORY_HEIGHT, &ClanHeader, &GroupArea);
						GroupArea.HSplitTop(vClanBodyHeights[Index], &ClanBody, &GroupArea);
						if(!Ui()->RenderOnly() && ExpandT >= 1.0f && Clan.m_Tag == m_aFollowedClanLocateTag)
						{
							s_ScrollRegion.AddRect(ClanHeader, true);
							m_aFollowedClanLocateTag[0] = '\0';
						}
						const bool HasOnline = !Clan.m_vMembers.empty();
						if(!s_ScrollRegion.RectClipped(ClanHeader))
						{
							const bool Hovered = Ui()->MouseHovered(&ClanHeader);
							const float Alpha = Hovered ? FRIENDS_CLAN_HEADER_HOVER_ALPHA : (HasOnline ? FRIENDS_CLAN_HEADER_ALPHA : FRIENDS_CLAN_HEADER_OFFLINE_ALPHA);
							DrawRoundedSurface(Ui(), ClanHeader, HeaderColor.WithAlpha(Alpha), ui_token::color::COLOR_TRANSPARENT, FRIENDS_CARD_RADIUS);
							CUIRect Toggle, Remove, Copy, Chevron, Label;
							ClanHeader.VSplitRight(std::min(ClanHeader.w, ClanHeader.h), &Toggle, &Remove);
							Toggle.VSplitRight(std::min(Toggle.w, ClanHeader.h), &Toggle, &Copy);
							Toggle.VSplitLeft(std::min(Toggle.w, ClanHeader.h), &Chevron, &Label);
							Remove.Margin(std::min(FRIENDS_CATEGORY_BUTTON_INSET, Remove.w * 0.5f), &Remove);
							Copy.Margin(std::min(FRIENDS_CATEGORY_BUTTON_INSET, Copy.w * 0.5f), &Copy);
							Chevron.Margin(std::min(FRIENDS_CLAN_CHEVRON_INSET, Chevron.w * 0.5f), &Chevron);
							str_format(aBuf, sizeof(aBuf), Localize("[%s] · %d online"), Clan.m_Tag.c_str(), (int)Clan.m_vMembers.size());
							RenderBrowserFriendLabel(Ui(), Label, aBuf, FontSize);
							RenderSettingsCardCollapseButton(GroupIconCtx, Chevron, !State.m_Expanded, 1.0f, &State.m_Expanded);
							if(Ui()->DoButtonLogic(&State.m_Expanded, 0, Hovered ? &Toggle : &ClanHeader, BUTTONFLAG_LEFT | BUTTONFLAG_CURRENT_HIT))
								State.m_Expanded = !State.m_Expanded;
							if(Hovered)
							{
								if(Ui()->DoButton_QmIcon(&State.m_CopyButton, EQmIcon::COPY, FONT_ICON_COPY, 0, &Copy, BUTTONFLAG_LEFT | BUTTONFLAG_CURRENT_HIT))
									Input()->SetClipboardText(Clan.m_Tag.c_str());
								if(Ui()->DoButton_QmIcon(&State.m_RemoveButton, EQmIcon::TRASH, FONT_ICON_TRASH, 0, &Remove, BUTTONFLAG_LEFT | BUTTONFLAG_CURRENT_HIT))
									ShowBrowserUnfollowConfirmation("", Clan.m_Tag.c_str());
								GameClient()->m_Tooltips.DoToolTipFromSide(&State.m_CopyButton, &Copy, Localize("Copy clan tag"), EQmTooltipPlacement::LEFT, FRIENDS_TOOLTIP_WIDTH);
								GameClient()->m_Tooltips.DoToolTipFromSide(&State.m_RemoveButton, &Remove, Localize("Unfollow clan"), EQmTooltipPlacement::LEFT, FRIENDS_TOOLTIP_WIDTH);
							}
						}
						ClanBody.VSplitLeft(std::min(FRIENDS_CLAN_MEMBER_INDENT, ClanBody.w), nullptr, &ClanBody);
						const CUIRect ClanClip = ClanBody.Intersection(GroupClip);
						if(ClanClip.h <= 0.0f || s_ScrollRegion.RectClipped(ClanClip))
							continue;
						Ui()->ClipEnable(&ClanClip);
						if(HasOnline)
							RenderFriendRows(ClanBody, ClanClip, Clan.m_vMembers, false);
						else
						{
							ClanBody.h = FRIENDS_CLAN_EMPTY_ROW_HEIGHT;
							const char *pHint = Localize("No members of this clan are online. Members will appear when they come online.");
							RenderBrowserFriendLabel(Ui(), ClanBody, pHint, ui_token::font::TIP);
							GameClient()->m_Tooltips.DoToolTipFromSide(&State.m_Progress, &ClanBody, pHint, EQmTooltipPlacement::LEFT, FRIENDS_TOOLTIP_WIDTH);
						}
						Ui()->ClipDisable();
					}
				}
				Ui()->ClipDisable();
			}
		}

		// space
		{
			CUIRect Space;
			List.HSplitTop(ui_token::server_browser::FRIENDS_CATEGORY_ROW_GAP, &Space, &List);
			s_ScrollRegion.AddRect(Space);
		}
	}

	auto UpdateCategoryDropPreview = [&]() {
		s_CategoryDropPreview = SFriendsCategoryDropPreview();

		if(s_CategoryDragState.m_DraggingIndex < 0 || NumCategories <= 1 ||
			!QmFriendsCategoryCanReorder(GameClient()->Friends()->GetCategory(s_CategoryDragState.m_DraggingIndex)))
			return;

		if(!Ui()->MouseHovered(&ListViewport))
			return;

		for(const auto &HeaderInfo : vCategoryHeaders)
		{
			if(HeaderInfo.m_CategoryIndex == s_CategoryDragState.m_DraggingIndex || !Ui()->MouseHovered(&HeaderInfo.m_Rect))
				continue;
			if(!QmFriendsCategoryCanReorder(GameClient()->Friends()->GetCategory(HeaderInfo.m_CategoryIndex)))
				return;
		}

		std::vector<const SFriendsCategoryHeaderInfo *> vFilteredHeaders;
		vFilteredHeaders.reserve(vCategoryHeaders.size());
		for(const auto &HeaderInfo : vCategoryHeaders)
		{
			if(HeaderInfo.m_CategoryIndex != s_CategoryDragState.m_DraggingIndex &&
				QmFriendsCategoryCanReorder(GameClient()->Friends()->GetCategory(HeaderInfo.m_CategoryIndex)))
				vFilteredHeaders.push_back(&HeaderInfo);
		}
		if(vFilteredHeaders.empty())
			return;

		int InsertIndex = 0;
		const float MouseY = Ui()->MouseY();
		for(const auto *pHeaderInfo : vFilteredHeaders)
		{
			const float MidY = pHeaderInfo->m_Rect.y + pHeaderInfo->m_Rect.h * 0.5f;
			if(MouseY > MidY)
				++InsertIndex;
		}

		float LineY = ListViewport.y + ui_token::server_browser::FRIENDS_CATEGORY_HEIGHT * 0.5f;
		if(!vFilteredHeaders.empty())
		{
			if(InsertIndex <= 0)
			{
				LineY = std::max(ListViewport.y, vFilteredHeaders.front()->m_Rect.y - SpacingH * 0.5f);
			}
			else if(InsertIndex >= (int)vFilteredHeaders.size())
			{
				const SFriendsCategoryHeaderInfo *pLast = vFilteredHeaders.back();
				LineY = pLast->m_Rect.y + pLast->m_Rect.h + SpacingH * 0.5f;
			}
			else
			{
				const SFriendsCategoryHeaderInfo *pPrev = vFilteredHeaders[InsertIndex - 1];
				const SFriendsCategoryHeaderInfo *pNext = vFilteredHeaders[InsertIndex];
				LineY = (pPrev->m_Rect.y + pPrev->m_Rect.h + pNext->m_Rect.y) * 0.5f;
			}
		}

		const int FromIndex = s_CategoryDragState.m_DraggingIndex;
		int TargetIndex = std::min(vFilteredHeaders.front()->m_CategoryIndex, FromIndex);
		if(InsertIndex >= (int)vFilteredHeaders.size())
			TargetIndex = std::max(vFilteredHeaders.back()->m_CategoryIndex, FromIndex);
		else if(InsertIndex > 0)
		{
			const int NextIndex = vFilteredHeaders[InsertIndex]->m_CategoryIndex;
			TargetIndex = NextIndex - (FromIndex < NextIndex ? 1 : 0);
		}

		const float LinePadding = std::clamp(6.0f * UiScale, 3.0f, 8.0f);
		CUIRect LineRect;
		LineRect.x = ListViewport.x + LinePadding;
		LineRect.w = std::max(0.0f, ListViewport.w - LinePadding * 2.0f);
		LineRect.y = LineY - CategoryDropPreviewThickness * 0.5f;
		LineRect.h = CategoryDropPreviewThickness;

		s_CategoryDropPreview.m_Active = true;
		s_CategoryDropPreview.m_Valid = true;
		s_CategoryDropPreview.m_DraggedIndex = s_CategoryDragState.m_DraggingIndex;
		s_CategoryDropPreview.m_TargetIndex = TargetIndex;
		s_CategoryDropPreview.m_LineRect = LineRect;
	};

	auto RenderCategoryDragGhost = [&]() {
		if(s_CategoryDragState.m_DraggingIndex < 0 || !s_CategoryDragState.m_HasDragRect)
			return;

		CUIRect Ghost;
		Ghost.x = Ui()->MouseX() - s_CategoryDragState.m_GrabOffset.x;
		Ghost.y = Ui()->MouseY() - s_CategoryDragState.m_GrabOffset.y;
		Ghost.w = s_CategoryDragState.m_DraggedWidth;
		Ghost.h = s_CategoryDragState.m_DraggedHeight;

		CUIRect Shadow = Ghost;
		Shadow.x += 1.5f;
		Shadow.y += 2.0f;
		Shadow.Draw(BrowserOpacityColor(ColorRGBA(0.0f, 0.0f, 0.0f, 0.45f)), IGraphics::CORNER_ALL, 5.0f);

		Ghost.Draw(CategoryDragGhostColor, IGraphics::CORNER_ALL, 5.0f);
		DrawCategoryDragOutline(Ghost);
	};

	auto CommitCategoryDropPreview = [&]() {
		if(!s_CategoryDropPreview.m_Active || !s_CategoryDropPreview.m_Valid || s_CategoryDropPreview.m_DraggedIndex < 0)
			return false;

		const int FromIndex = s_CategoryDropPreview.m_DraggedIndex;
		const int ToIndex = s_CategoryDropPreview.m_TargetIndex;
		if(FromIndex == ToIndex || ToIndex < 0 || ToIndex >= NumCategories ||
			!QmFriendsCategoryCanReorder(GameClient()->Friends()->GetCategory(FromIndex)) ||
			!QmFriendsCategoryCanReorder(GameClient()->Friends()->GetCategory(ToIndex)))
			return false;

		char aSelectedCategory[IFriends::MAX_FRIEND_CATEGORY_LENGTH] = {};
		const bool HasSelectedCategory = m_FriendAddCategoryIndex >= 0 && m_FriendAddCategoryIndex < NumCategories;
		if(HasSelectedCategory)
			str_copy(aSelectedCategory, GameClient()->Friends()->GetCategory(m_FriendAddCategoryIndex), sizeof(aSelectedCategory));

		if(!GameClient()->Friends()->MoveCategory(FromIndex, ToIndex))
			return false;

		MoveCategoryExpandedState(FromIndex, ToIndex);
		SaveFriendsCategoryExpandedState();
		FriendlistOnUpdate();

		if(HasSelectedCategory)
		{
			const int SelectedCategoryIndex = GameClient()->Friends()->FindCategory(aSelectedCategory);
			if(SelectedCategoryIndex >= 0)
				m_FriendAddCategoryIndex = SelectedCategoryIndex;
		}

		return true;
	};

	if(s_CategoryDragState.m_DraggingIndex >= 0)
	{
		s_ScrollRegion.DoEdgeScrolling();
		UpdateCategoryDropPreview();
		if(s_CategoryDropPreview.m_Active && s_CategoryDropPreview.m_Valid)
			s_CategoryDropPreview.m_LineRect.Draw(CategoryDropPreviewColor, IGraphics::CORNER_ALL, CategoryDropPreviewThickness);
		RenderCategoryDragGhost();
	}

	const bool MouseReleased = !Ui()->MouseButton(0) && Ui()->LastMouseButton(0);
	if(DraggingFriend)
	{
		s_ScrollRegion.DoEdgeScrolling();
		CUIRect Ghost{Ui()->MouseX() - s_FriendDragState.m_GrabOffset.x, Ui()->MouseY() - s_FriendDragState.m_GrabOffset.y, s_FriendDragState.m_DraggedWidth, s_FriendDragState.m_DraggedHeight};
		Ghost.Draw(CategoryDragGhostColor, IGraphics::CORNER_ALL, 5.0f);
		DrawCategoryDragOutline(Ghost);
		CUIRect NameLabel, TargetLabel;
		Ghost.Margin(3.0f, &Ghost);
		Ghost.HSplitTop(FontSize + 1.0f, &NameLabel, &TargetLabel);
		SLabelProperties GhostLabelProps;
		GhostLabelProps.m_MaxWidth = Ghost.w;
		Ui()->DoLabel(&NameLabel, s_FriendDragState.m_aName, FontSize, TEXTALIGN_ML, GhostLabelProps);
		Ui()->DoLabel(&TargetLabel, FriendDropCategoryIndex >= 0 ? LocalizeFriendsCategory(GameClient()->Friends()->GetCategory(FriendDropCategoryIndex)) : Localize("Move to category"), FontSize - 1.0f, TEXTALIGN_ML, GhostLabelProps);

		if(MouseReleased && FriendDropCategoryIndex >= 0)
		{
			const char *pCategory = GameClient()->Friends()->GetCategory(FriendDropCategoryIndex);
			if(GameClient()->Friends()->SetFriendCategory(s_FriendDragState.m_aName, s_FriendDragState.m_aClan, pCategory))
			{
				m_FriendAddCategoryIndex = FriendDropCategoryIndex;
				FriendlistOnUpdate();
				Client()->ServerBrowserUpdate();
			}
		}
	}
	if(!Ui()->MouseButton(0))
	{
		if(MouseReleased && s_CategoryDragState.m_DraggingIndex >= 0)
			CommitCategoryDropPreview();
		ResetCategoryDragState();
		ResetFriendDragState();
	}

	s_ScrollRegion.End();
	const bool FriendsScrollActive = QmMenuUiScrollPerfActive(s_ScrollRegion.WheelConsumedThisFrame(), s_ScrollRegion.Active(), s_ScrollRegion.Animating());
	if(FriendsScrollActive)
	{
		StartSettingsPerfScrollWindow("friends_scroll", SettingsPerfContextName(), "friends", "none");
		SQmMenuUiFramePerf MenuUiPerf;
		MenuUiPerf.m_pPage = "friends";
		MenuUiPerf.m_pOperation = "friends_scroll";
		MenuUiPerf.m_ItemsTotal = TotalFriendItems;
		MenuUiPerf.m_ItemsVisible = VisibleFriendItems;
		MenuUiPerf.m_ItemsProcessed = VisibleFriendItems;
		MenuUiPerf.m_ItemsSkipped = std::max(0, TotalFriendItems - VisibleFriendItems);
		MenuUiPerf.m_UiMs = MenuUiPerfEnabled ? (float)std::chrono::duration<double, std::milli>(time_get_nanoseconds() - MenuUiStartTime).count() : -1.0f;
		QmLogMenuUiFramePerf(MenuUiPerf, Client());
	}

	if(Ui()->RenderOnly())
		return;

	if(m_HasFriendAction && m_FriendsActionPopupContext.m_pSelection != nullptr)
	{
		const int SelectionIndex = m_FriendsActionPopupContext.m_SelectionIndex;
		if(SelectionIndex >= 0 && SelectionIndex < (int)m_vFriendsActionEntries.size())
		{
			const EFriendAction Action = m_vFriendsActionEntries[SelectionIndex];
			if(Action == FRIEND_ACTION_MOVE_CATEGORY)
			{
				m_FriendsMoveCategoryPopupContext.Reset();
				m_vFriendMoveCategoryNames.clear();
				m_FriendsMoveCategoryPopupContext.m_pScrollRegion = &s_FriendsMoveCategoryPopupScrollRegion;
				str_copy(m_FriendsMoveCategoryPopupContext.m_aMessage, Localize("Move to category"));
				StyleFriendsSelectionPopup(m_FriendsMoveCategoryPopupContext);
				for(int MoveCategoryIndex = 0; MoveCategoryIndex < NumCategories; ++MoveCategoryIndex)
				{
					const char *pMoveCategory = GameClient()->Friends()->GetCategory(MoveCategoryIndex);
					if(IsClanMembersCategory(pMoveCategory) || IsOfflineFriendsCategory(pMoveCategory))
						continue;
					m_vFriendMoveCategoryNames.emplace_back(pMoveCategory);
					m_FriendsMoveCategoryPopupContext.m_vEntries.emplace_back(LocalizeFriendsCategory(pMoveCategory));
				}

				if(!m_FriendsMoveCategoryPopupContext.m_vEntries.empty())
				{
					str_copy(m_aMoveCategoryFriendName, m_aFriendActionName, sizeof(m_aMoveCategoryFriendName));
					str_copy(m_aMoveCategoryFriendClan, m_aFriendActionClan, sizeof(m_aMoveCategoryFriendClan));
					m_HasMoveCategoryFriend = true;
					Ui()->ShowPopupSelection(Ui()->MouseX(), Ui()->MouseY(), &m_FriendsMoveCategoryPopupContext);
				}
			}
			else if(Action == FRIEND_ACTION_EDIT_NOTE)
			{
				m_FriendNotePopupContext.m_pMenus = this;
				str_copy(m_FriendNotePopupContext.m_aName, m_aFriendActionName, sizeof(m_FriendNotePopupContext.m_aName));
				str_copy(m_FriendNotePopupContext.m_aClan, m_aFriendActionClan, sizeof(m_FriendNotePopupContext.m_aClan));
				m_FriendNotePopupContext.m_NoteInput.Set(GameClient()->Friends()->GetFriendNote(m_aFriendActionName, m_aFriendActionClan));
				m_FriendNotePopupContext.m_NoteInput.SelectAll();
				Ui()->DoPopupMenu(&m_FriendNotePopupContext, Ui()->MouseX(), Ui()->MouseY(), 220.0f, 70.0f + CUi::PopupMenuContentInset(), &m_FriendNotePopupContext, PopupFriendNote, FriendsPopupProperties());
			}
			else if(Action == FRIEND_ACTION_CLEAR_NOTE)
			{
				GameClient()->Friends()->ClearFriendNote(m_aFriendActionName, m_aFriendActionClan);
			}
			else if(Action == FRIEND_ACTION_FOLLOW)
			{
				const CServerInfo *pHint = nullptr;
				if(!m_FriendActionServerAddress.empty())
				{
					for(int Index = 0; Index < ServerBrowser()->NumServers(); ++Index)
					{
						const CServerInfo *pServer = ServerBrowser()->Get(Index);
						if(pServer != nullptr && m_FriendActionServerAddress == pServer->m_aAddress)
						{
							pHint = pServer;
							break;
						}
					}
				}
				if(g_Config.m_QmFriendAutoFollow != 0)
					GameClient()->m_CrossServerFollow.Start(m_aFriendActionName, m_aFriendActionClan, pHint);
			}
			else if(Action == FRIEND_ACTION_STOP_FOLLOW)
			{
				if(GameClient()->m_CrossServerFollow.IsFollowing(m_aFriendActionName, m_aFriendActionClan))
					GameClient()->m_CrossServerFollow.Stop();
			}
			else if(Action == FRIEND_ACTION_REMOVE)
				ShowBrowserUnfollowConfirmation(m_aFriendActionName, m_aFriendActionClan);
			else if(Action == FRIEND_ACTION_FOLLOW_PLAYER)
				OpenBrowserPlayerFollowCategories(m_aFriendActionName, m_aFriendActionClan);
			else if(Action == FRIEND_ACTION_FOLLOW_CLAN)
				AddBrowserFollowedClan(m_aFriendActionClan);
			else if(Action == FRIEND_ACTION_COPY_NAME)
				Input()->SetClipboardText(m_aFriendActionName);
		}

		m_FriendsActionPopupContext.Reset();
		m_vFriendsActionEntries.clear();
		m_HasFriendAction = false;
		m_aFriendActionName[0] = '\0';
		m_aFriendActionClan[0] = '\0';
		m_FriendActionServerAddress.clear();
	}
	else if(m_HasFriendAction && !Ui()->IsPopupOpen(&m_FriendsActionPopupContext))
	{
		m_FriendsActionPopupContext.Reset();
		m_vFriendsActionEntries.clear();
		m_HasFriendAction = false;
		m_aFriendActionName[0] = '\0';
		m_aFriendActionClan[0] = '\0';
		m_FriendActionServerAddress.clear();
	}

	if(m_HasMoveCategoryFriend && m_FriendsMoveCategoryPopupContext.m_pSelection != nullptr)
	{
		const int Index = m_FriendsMoveCategoryPopupContext.m_SelectionIndex;
		if(Index >= 0 && Index < (int)m_vFriendMoveCategoryNames.size())
		{
			const char *pCategory = m_vFriendMoveCategoryNames[Index].c_str();
			if(GameClient()->Friends()->SetFriendCategory(m_aMoveCategoryFriendName, m_aMoveCategoryFriendClan, pCategory))
			{
				m_FriendAddCategoryIndex = std::max(0, GameClient()->Friends()->FindCategory(pCategory));
				FriendlistOnUpdate();
				Client()->ServerBrowserUpdate();
			}
		}

		m_FriendsMoveCategoryPopupContext.Reset();
		m_vFriendMoveCategoryNames.clear();
		m_HasMoveCategoryFriend = false;
		m_aMoveCategoryFriendName[0] = '\0';
		m_aMoveCategoryFriendClan[0] = '\0';
	}
	else if(m_HasMoveCategoryFriend && !Ui()->IsPopupOpen(&m_FriendsMoveCategoryPopupContext))
	{
		m_vFriendMoveCategoryNames.clear();
		m_HasMoveCategoryFriend = false;
		m_aMoveCategoryFriendName[0] = '\0';
		m_aMoveCategoryFriendClan[0] = '\0';
	}

	if(m_OpenFriendAddCategoryPopup)
	{
		m_OpenFriendAddCategoryPopup = false;
		m_FriendsCategoryPopupContext.m_pMenus = this;
		m_FriendsCategoryPopupContext.m_Mode = CFriendsCategoryPopupContext::MODE_ADD;
		m_FriendsCategoryPopupContext.m_aCategoryName[0] = '\0';
		m_FriendsCategoryPopupContext.m_NameInput.Clear();
		const CUIRect Panel = SecondaryPanelRect(Ui()->MouseX(), Ui()->MouseY(), 220.0f, FriendsCategoryAddPopupHeight() + CUi::PopupMenuContentInset(), *Ui()->Screen());
		Ui()->DoPopupMenu(&m_FriendsCategoryPopupContext, Panel.x, Panel.y, Panel.w, Panel.h, &m_FriendsCategoryPopupContext, PopupFriendsCategory, FriendsPopupProperties());
	}

	if(m_HasFriendAddCategory && m_FriendsAddCategoryPopupContext.m_pSelection != nullptr)
	{
		const int SelectionIndex = m_FriendsAddCategoryPopupContext.m_SelectionIndex;
		if(SelectionIndex >= 0 && SelectionIndex < (int)m_vFriendAddCategoryNames.size())
		{
			const char *pCategory = m_vFriendAddCategoryNames[SelectionIndex].c_str();
			AddBrowserFollowedPlayer(m_aFriendAddCategoryName, m_aFriendAddCategoryClan, pCategory);
		}
		else if(SelectionIndex == (int)m_vFriendAddCategoryNames.size())
		{
			str_copy(m_FriendsCategoryPopupContext.m_aAddFriendTarget, m_aFriendAddCategoryName, sizeof(m_FriendsCategoryPopupContext.m_aAddFriendTarget));
			str_copy(m_FriendsCategoryPopupContext.m_aAddFriendTargetClan, m_aFriendAddCategoryClan);
			m_FriendsCategoryPopupContext.m_pMenus = this;
			m_FriendsCategoryPopupContext.m_Mode = CFriendsCategoryPopupContext::MODE_ADD;
			m_FriendsCategoryPopupContext.m_aCategoryName[0] = '\0';
			m_FriendsCategoryPopupContext.m_NameInput.Clear();
			m_OpenFriendAddCategoryPopup = true;
		}
		m_FriendsAddCategoryPopupContext.Reset();
		m_HasFriendAddCategory = false;
		m_aFriendAddCategoryName[0] = '\0';
		m_aFriendAddCategoryClan[0] = '\0';
	}
	else if(m_HasFriendAddCategory && !Ui()->IsPopupOpen(&m_FriendsAddCategoryPopupContext))
	{
		m_FriendsAddCategoryPopupContext.Reset();
		m_HasFriendAddCategory = false;
		m_aFriendAddCategoryName[0] = '\0';
		m_aFriendAddCategoryClan[0] = '\0';
	}
}

CUi::EPopupMenuFunctionResult CMenus::PopupFriendsCategory(void *pContext, CUIRect View, bool Active)
{
	using namespace ui_token::server_browser;
	CFriendsCategoryPopupContext *pPopupContext = static_cast<CFriendsCategoryPopupContext *>(pContext);
	CMenus *pMenus = pPopupContext->m_pMenus;
	if(pMenus == nullptr)
		return CUi::POPUP_CLOSE_CURRENT;

	IFriends *pFriends = pMenus->GameClient()->Friends();
	const bool AddingCategory = pPopupContext->m_Mode == CFriendsCategoryPopupContext::MODE_ADD;
	const char *pCategory = pPopupContext->m_aCategoryName;
	if(!AddingCategory && pFriends->FindCategory(pCategory) < 0)
		return CUi::POPUP_CLOSE_CURRENT;

	const bool IsProtectedCategory = IsProtectedFriendsCategory(pCategory);
	const float FontSize = ui_token::font::SMALL + 1.0f;

	View.Margin(FRIENDS_MANAGE_MENU_PADDING, &View);

	if(pPopupContext->m_Mode == CFriendsCategoryPopupContext::MODE_ACTIONS)
	{
		const SQmDropdownVisualStyle Style = FriendsPopupVisualStyle();
		const auto ButtonColor = [&](const CButtonContainer *pButton, bool Enabled = true) {
			const bool Highlighted = Enabled && (pMenus->Ui()->HotItem() == pButton || pMenus->Ui()->CheckActiveItem(pButton));
			return Style.m_ActiveEntryColor.WithAlpha(Highlighted ? Style.m_ActiveEntryColor.a : 0.0f);
		};
		CUIRect Label, Button;
		View.HSplitTop(FRIENDS_MANAGE_MENU_TITLE_HEIGHT, &Label, &View);
		SLabelProperties LabelProps;
		LabelProps.m_MaxWidth = Label.w;
		LabelProps.m_EllipsisAtEnd = true;
		pMenus->Ui()->DoLabel(&Label, LocalizeFriendsCategory(pCategory), FontSize + 1.0f, TEXTALIGN_ML, LabelProps);

		if(IsClanMembersCategory(pCategory))
		{
			const auto ClanAction = [&](CButtonContainer &Action, const char *pLabel) {
				View.HSplitTop(FRIENDS_MANAGE_MENU_ROW_GAP, nullptr, &View);
				View.HSplitTop(FRIENDS_MANAGE_MENU_ROW_HEIGHT, &Button, &View);
				return pMenus->Ui()->DoButton_PopupMenu(&Action, pLabel, &Button, FontSize, TEXTALIGN_MC, 0.0f, false, true, ButtonColor(&Action), ui_token::font::SMALL);
			};
			if(ClanAction(pPopupContext->m_AddButton, Localize("Follow a new clan")))
			{
				pMenus->FocusBrowserClanSearch();
				return CUi::POPUP_CLOSE_CURRENT;
			}
			const bool Expand = ClanAction(pPopupContext->m_ExpandClansButton, Localize("Expand all clans"));
			const bool Collapse = ClanAction(pPopupContext->m_CollapseClansButton, Localize("Collapse all clans"));
			if(Expand || Collapse)
			{
				if(Expand)
					pMenus->ExpandBrowserFriendsCategory(pFriends->FindCategory(IFriends::CLAN_MEMBERS_CATEGORY));
				for(const auto &Clan : pMenus->m_BrowserFriendList.FollowedClans())
					pMenus->m_FollowedClanUi[Clan.m_Tag].m_Expanded = Expand;
				return CUi::POPUP_CLOSE_CURRENT;
			}
			return CUi::POPUP_KEEP_OPEN;
		}

		View.HSplitTop(FRIENDS_MANAGE_MENU_ROW_GAP, nullptr, &View);
		View.HSplitTop(FRIENDS_MANAGE_MENU_ROW_HEIGHT, &Button, &View);
		if(pMenus->Ui()->DoButton_PopupMenu(&pPopupContext->m_AddButton, Localize("Add category"), &Button, FontSize, TEXTALIGN_MC, 0.0f, false, true, ButtonColor(&pPopupContext->m_AddButton), ui_token::font::SMALL))
		{
			pPopupContext->m_Mode = CFriendsCategoryPopupContext::MODE_ADD;
			pPopupContext->m_aAddFriendTarget[0] = '\0';
			pPopupContext->m_aAddFriendTargetClan[0] = '\0';
			pPopupContext->m_NameInput.Clear();
			return CUi::POPUP_KEEP_OPEN;
		}

		View.HSplitTop(FRIENDS_MANAGE_MENU_ROW_GAP, nullptr, &View);
		View.HSplitTop(FRIENDS_MANAGE_MENU_ROW_HEIGHT, &Button, &View);
		const ColorRGBA PreviousTextColor = pMenus->TextRender()->GetTextColor();
		if(IsProtectedCategory)
			pMenus->TextRender()->TextColor(ui_token::color::TEXT_DISABLED);
		if(pMenus->Ui()->DoButton_PopupMenu(&pPopupContext->m_RenameButton, Localize("Rename"), &Button, FontSize, TEXTALIGN_MC, 0.0f, false, !IsProtectedCategory, ButtonColor(&pPopupContext->m_RenameButton, !IsProtectedCategory), ui_token::font::SMALL))
		{
			pPopupContext->m_Mode = CFriendsCategoryPopupContext::MODE_RENAME;
			pPopupContext->m_NameInput.Set(pCategory);
			pPopupContext->m_NameInput.SelectAll();
			return CUi::POPUP_KEEP_OPEN;
		}

		View.HSplitTop(FRIENDS_MANAGE_MENU_ROW_GAP, nullptr, &View);
		View.HSplitTop(FRIENDS_MANAGE_MENU_ROW_HEIGHT, &Button, &View);
		if(pMenus->Ui()->DoButton_PopupMenu(&pPopupContext->m_DeleteButton, Localize("Delete category"), &Button, FontSize, TEXTALIGN_MC, 0.0f, false, !IsProtectedCategory, ButtonColor(&pPopupContext->m_DeleteButton, !IsProtectedCategory), ui_token::font::SMALL))
		{
			if(pFriends->RemoveCategory(pCategory))
				pMenus->FriendlistOnUpdate();
			return CUi::POPUP_CLOSE_CURRENT;
		}

		pMenus->TextRender()->TextColor(PreviousTextColor);
		return CUi::POPUP_KEEP_OPEN;
	}

	CUIRect Label, Input, Buttons, Cancel, Confirm;
	View.HSplitTop(12.0f, &Label, &View);
	pMenus->Ui()->DoLabel(&Label, AddingCategory ? Localize("Category name") : Localize("New category name"), FontSize, TEXTALIGN_ML);

	View.HSplitTop(3.0f, nullptr, &View);
	View.HSplitTop(18.0f, &Input, &View);
	const IUiContext FriendsCategoryTextInputCtx = pMenus->SettingsUiContext("server_browser_friends_category_text_input");
	ui_widget::SInputFieldOptions CategoryInputOptions;
	CategoryInputOptions.m_FontSize = FontSize + 1.0f;
	CategoryInputOptions.m_Clearable = true;
	ui_widget::InputField(FriendsCategoryTextInputCtx, &pPopupContext->m_NameInput, Input, CategoryInputOptions);

	View.HSplitTop(6.0f, nullptr, &View);
	View.HSplitTop(20.0f, &Buttons, &View);
	Buttons.VSplitMid(&Cancel, &Confirm, 5.0f);

	const bool CancelPressed = ui_widget::SecondaryButton(FriendsCategoryTextInputCtx, &pPopupContext->m_CancelButton, Localize("Cancel"), Cancel) || (Active && pMenus->Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE));
	if(CancelPressed)
	{
		pPopupContext->m_aAddFriendTarget[0] = '\0';
		pPopupContext->m_aAddFriendTargetClan[0] = '\0';
		return CUi::POPUP_CLOSE_CURRENT;
	}

	const bool ConfirmPressed = ui_widget::PrimaryButton(FriendsCategoryTextInputCtx, &pPopupContext->m_ConfirmButton, AddingCategory ? Localize("Add") : Localize("Rename"), Confirm) || (Active && pMenus->Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER));
	if(ConfirmPressed)
	{
		char aCategory[IFriends::MAX_FRIEND_CATEGORY_LENGTH];
		str_copy(aCategory, str_utf8_skip_whitespaces(pPopupContext->m_NameInput.GetString()), sizeof(aCategory));
		str_utf8_trim_right(aCategory);

		if(aCategory[0] != '\0')
		{
			bool Changed = false;
			if(AddingCategory)
				Changed = pFriends->AddCategory(aCategory);
			else
				Changed = pFriends->RenameCategory(pCategory, aCategory);

			if(Changed)
			{
				pMenus->FriendlistOnUpdate();
				const int NewCategory = pFriends->FindCategory(aCategory);
				if(NewCategory >= 0)
				{
					pMenus->m_FriendAddCategoryIndex = NewCategory;
					if(AddingCategory && pPopupContext->m_aAddFriendTarget[0] != '\0')
						pMenus->AddBrowserFollowedPlayer(pPopupContext->m_aAddFriendTarget, pPopupContext->m_aAddFriendTargetClan, aCategory);
				}
			}
		}
		pPopupContext->m_aAddFriendTarget[0] = '\0';
		pPopupContext->m_aAddFriendTargetClan[0] = '\0';

		return CUi::POPUP_CLOSE_CURRENT;
	}

	return CUi::POPUP_KEEP_OPEN;
}

CUi::EPopupMenuFunctionResult CMenus::PopupFriendNote(void *pContext, CUIRect View, bool Active)
{
	CFriendNotePopupContext *pPopupContext = static_cast<CFriendNotePopupContext *>(pContext);
	CMenus *pMenus = pPopupContext->m_pMenus;
	if(pMenus == nullptr)
		return CUi::POPUP_CLOSE_CURRENT;

	const float FontSize = ui_token::font::SMALL + 1.0f;
	View.Margin(5.0f, &View);

	CUIRect Label, Input, Buttons, Cancel, Confirm;
	View.HSplitTop(12.0f, &Label, &View);
	pMenus->Ui()->DoLabel(&Label, Localize("Note"), FontSize, TEXTALIGN_ML);

	View.HSplitTop(3.0f, nullptr, &View);
	View.HSplitTop(18.0f, &Input, &View);
	const IUiContext FriendNoteTextInputCtx = pMenus->SettingsUiContext("server_browser_friend_note_text_input");
	ui_widget::SInputFieldOptions NoteInputOptions;
	NoteInputOptions.m_FontSize = FontSize + 1.0f;
	NoteInputOptions.m_Clearable = true;
	ui_widget::InputField(FriendNoteTextInputCtx, &pPopupContext->m_NoteInput, Input, NoteInputOptions);

	View.HSplitTop(4.0f, nullptr, &View);
	View.HSplitTop(18.0f, &Buttons, &View);
	Buttons.VSplitMid(&Cancel, &Confirm, 3.0f);

	const bool CancelPressed = ui_widget::SecondaryButton(FriendNoteTextInputCtx, &pPopupContext->m_CancelButton, Localize("Cancel"), Cancel) || (Active && pMenus->Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE));
	if(CancelPressed)
		return CUi::POPUP_CLOSE_CURRENT;

	const bool ConfirmPressed = ui_widget::PrimaryButton(FriendNoteTextInputCtx, &pPopupContext->m_ConfirmButton, Localize("Save"), Confirm) || (Active && pMenus->Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER));
	if(ConfirmPressed)
	{
		char aNote[IFriends::MAX_FRIEND_NOTE_LENGTH];
		str_copy(aNote, pPopupContext->m_NoteInput.GetString(), sizeof(aNote));
		str_utf8_trim_right(aNote);

		if(aNote[0] == '\0')
			pMenus->GameClient()->Friends()->ClearFriendNote(pPopupContext->m_aName, pPopupContext->m_aClan);
		else
			pMenus->GameClient()->Friends()->SetFriendNote(pPopupContext->m_aName, pPopupContext->m_aClan, aNote);
		return CUi::POPUP_CLOSE_CURRENT;
	}

	return CUi::POPUP_KEEP_OPEN;
}

void CMenus::RefreshFriendsCategoryNames()
{
	const int NumCategories = std::max(1, GameClient()->Friends()->NumCategories());
	m_vFriendsCategoryNames.clear();
	m_vFriendsCategoryNames.reserve(NumCategories);
	for(int CategoryIndex = 0; CategoryIndex < NumCategories; ++CategoryIndex)
		m_vFriendsCategoryNames.emplace_back(GameClient()->Friends()->GetCategory(CategoryIndex));
}

void CMenus::ApplyFriendsCategoryExpandedState()
{
	const int NumCategories = std::max(1, GameClient()->Friends()->NumCategories());
	m_vFriendsCategoryExpanded.assign(NumCategories, true);

	const char *pState = g_Config.m_ClFriendsCategoryExpanded;
	const int StateLen = str_length(pState);
	for(int CategoryIndex = 0; CategoryIndex < NumCategories && CategoryIndex < StateLen; ++CategoryIndex)
	{
		if(pState[CategoryIndex] == '0')
			m_vFriendsCategoryExpanded[CategoryIndex] = false;
		else if(pState[CategoryIndex] == '1')
			m_vFriendsCategoryExpanded[CategoryIndex] = true;
	}

	RefreshFriendsCategoryNames();
	m_FriendsCategoryExpandedStateCache = g_Config.m_ClFriendsCategoryExpanded;
	m_FriendsCategoryExpandedLoaded = true;
}

void CMenus::SaveFriendsCategoryExpandedState()
{
	const int NumCategories = std::max(1, GameClient()->Friends()->NumCategories());
	char aState[sizeof(g_Config.m_ClFriendsCategoryExpanded)];
	int Pos = 0;
	for(int CategoryIndex = 0; CategoryIndex < NumCategories && Pos + 1 < (int)sizeof(aState); ++CategoryIndex)
	{
		const bool Expanded = CategoryIndex < (int)m_vFriendsCategoryExpanded.size() && m_vFriendsCategoryExpanded[CategoryIndex] != 0;
		aState[Pos++] = Expanded ? '1' : '0';
	}
	aState[Pos] = '\0';

	while(Pos > 0 && aState[Pos - 1] == '1')
	{
		--Pos;
		aState[Pos] = '\0';
	}

	if(str_comp(aState, g_Config.m_ClFriendsCategoryExpanded) != 0)
		str_copy(g_Config.m_ClFriendsCategoryExpanded, aState, sizeof(g_Config.m_ClFriendsCategoryExpanded));

	m_FriendsCategoryExpandedStateCache = g_Config.m_ClFriendsCategoryExpanded;
	m_FriendsCategoryExpandedLoaded = true;
}

void CMenus::FriendlistOnUpdate()
{
	const int NumCategories = std::max(1, GameClient()->Friends()->NumCategories());
	const bool ConfigChanged = m_FriendsCategoryExpandedLoaded &&
				   str_comp(m_FriendsCategoryExpandedStateCache.c_str(), g_Config.m_ClFriendsCategoryExpanded) != 0;

	if(!m_FriendsCategoryExpandedLoaded || ConfigChanged)
	{
		ApplyFriendsCategoryExpandedState();
	}
	else
	{
		if((int)m_vFriendsCategoryNames.size() != NumCategories)
		{
			std::vector<unsigned char> vExpanded(NumCategories, true);
			for(int CategoryIndex = 0; CategoryIndex < NumCategories; ++CategoryIndex)
			{
				const char *pCategory = GameClient()->Friends()->GetCategory(CategoryIndex);
				for(size_t PrevIndex = 0; PrevIndex < m_vFriendsCategoryNames.size(); ++PrevIndex)
				{
					if(str_comp_nocase(m_vFriendsCategoryNames[PrevIndex].c_str(), pCategory) == 0)
					{
						if(PrevIndex < m_vFriendsCategoryExpanded.size())
							vExpanded[CategoryIndex] = m_vFriendsCategoryExpanded[PrevIndex];
						break;
					}
				}
			}
			m_vFriendsCategoryExpanded.swap(vExpanded);
			RefreshFriendsCategoryNames();
			SaveFriendsCategoryExpandedState();
		}
		else
		{
			bool NamesChanged = false;
			for(int CategoryIndex = 0; CategoryIndex < NumCategories; ++CategoryIndex)
			{
				const char *pCategory = GameClient()->Friends()->GetCategory(CategoryIndex);
				if(str_comp(m_vFriendsCategoryNames[CategoryIndex].c_str(), pCategory) != 0)
				{
					NamesChanged = true;
					break;
				}
			}

			if(NamesChanged)
			{
				RefreshFriendsCategoryNames();
				SaveFriendsCategoryExpandedState();
			}
			else if((int)m_vFriendsCategoryExpanded.size() < NumCategories)
			{
				m_vFriendsCategoryExpanded.resize(NumCategories, true);
			}
			else if((int)m_vFriendsCategoryExpanded.size() > NumCategories)
			{
				m_vFriendsCategoryExpanded.resize(NumCategories);
			}
		}
	}

	if(m_FriendAddCategoryIndex < 0 || m_FriendAddCategoryIndex >= NumCategories)
		m_FriendAddCategoryIndex = 0;

	if(IsClanMembersCategory(GameClient()->Friends()->GetCategory(m_FriendAddCategoryIndex)) ||
		IsOfflineFriendsCategory(GameClient()->Friends()->GetCategory(m_FriendAddCategoryIndex)))
	{
		const int DefaultCategoryIndex = GameClient()->Friends()->FindCategory(GameClient()->Friends()->DefaultCategory());
		m_FriendAddCategoryIndex = DefaultCategoryIndex >= 0 ? DefaultCategoryIndex : 0;
	}
}

void CMenus::PopupConfirmRemoveFriend()
{
	if(!m_HasRemoveFriend)
		return;

	GameClient()->Friends()->RemoveFriend(m_RemoveFriendState == IFriends::FRIEND_PLAYER ? m_aRemoveFriendName : "", m_aRemoveFriendClan);
	FriendlistOnUpdate();
	Client()->ServerBrowserUpdate();
	PopupCancelRemoveFriend();
}

void CMenus::PopupCancelRemoveFriend()
{
	m_HasRemoveFriend = false;
	m_aRemoveFriendName[0] = '\0';
	m_aRemoveFriendClan[0] = '\0';
	m_RemoveFriendState = IFriends::FRIEND_NO;
}

namespace
{
	// 收藏地图页与统计数据页共用同一条工作区页签；选中项放在文件级，
	// 从统计数据切回收藏地图时仍停在上次看的工作区。
	int s_FavoriteMapsWorkspaceTab = 0;
	// 工作区子页签或从其它页面进入收藏地图时递增；三个列表比对序号重放整列淡入。
	int s_FavoriteMapsWorkspaceEntrySeq = 0;
	CButtonContainer s_aFavoriteMapsWorkspaceTabButtons[4];
	CQmFavoriteMapNoteInput s_FavoriteMapNoteInput;
	bool s_FavoriteMapNotesRendered = false;

	void SaveFavoriteMapNote(CQmMapLibrary &MapLibrary, const std::optional<SQmFavoriteMapNoteChange> &Change)
	{
		if(Change)
			MapLibrary.SetMapNote(Change->m_Map.c_str(), Change->m_Note.c_str());
	}
}

void QmFinishFavoriteMapNoteFrame(CUi &Ui, CQmMapLibrary &MapLibrary)
{
	if(std::exchange(s_FavoriteMapNotesRendered, false))
		return;
	s_FavoriteMapNoteInput.ResetClicks();
	if(s_FavoriteMapNoteInput.IsEditing())
	{
		s_FavoriteMapNoteInput.PruneIfRemoved(Ui, MapLibrary.GetFavoriteMaps());
		SaveFavoriteMapNote(MapLibrary, s_FavoriteMapNoteInput.Commit(Ui));
	}
}

int CMenus::DoMapWorkspaceTabs(const CUIRect &Segments, float Rounding, int CurrentTab, float FontSize)
{
	// 本地存档列表的计数与收藏地图页共用同一份缓存，这里沿用同样的节流刷新。
	char aSavesPath[IO_MAX_PATH_LENGTH];
	Storage()->GetCompletePath(IStorage::TYPE_SAVE, SAVES_FILE, aSavesPath, sizeof(aSavesPath));
	m_LocalSaveDisplay.Refresh(aSavesPath, time_get(), time_freq() * 2,
		[this](std::shared_ptr<IJob> pJob) { return Engine()->TryAddJob(std::move(pJob)); });

	char aaTabLabels[QmBrowserWorkspace::TAB_COUNT][128];
	str_format(aaTabLabels[QmBrowserWorkspace::TAB_FAVORITES], sizeof(aaTabLabels[0]), "%s (%d)", Localize("Favorite map"), (int)GameClient()->m_QmMapLibrary.GetFavoriteMaps().size());
	str_format(aaTabLabels[QmBrowserWorkspace::TAB_HISTORY], sizeof(aaTabLabels[0]), "%s (%d)", Localize("Map play history"), (int)GameClient()->m_QmMapLibrary.GetMapHistory().Entries().size());
	str_format(aaTabLabels[QmBrowserWorkspace::TAB_SAVES], sizeof(aaTabLabels[0]), "%s (%d)", Localize("Local saves"), (int)m_LocalSaveDisplay.Entries().size());
	str_format(aaTabLabels[QmBrowserWorkspace::TAB_STATISTICS], sizeof(aaTabLabels[0]), "%s", Localize("Statistics"));
	const char *apTabLabels[QmBrowserWorkspace::TAB_COUNT] = {aaTabLabels[0], aaTabLabels[1], aaTabLabels[2], aaTabLabels[3]};
	// 胶囊滑块配色与设置页/主导航同源，统一使用完整界面表面透明度，
	// 不再用 0.68 档压暗，避免同屏工作区页签与其他胶囊控件出现色差。
	const ui_widget::SCapsuleTabBarStyle TabStyle = CapsuleTabBarStyleFor(BrowserPanelColor(1.0f));
	// 退场期间滑块先落到目标页签（点下去立刻有回应），正文仍是旧页签。
	const int DisplayTab = m_MapWorkspacePendingTab >= 0 && m_MapWorkspacePendingTab < QmBrowserWorkspace::TAB_COUNT ? m_MapWorkspacePendingTab : CurrentTab;
	const int NewTab = DoNavigationTabs(s_aFavoriteMapsWorkspaceTabButtons, apTabLabels, QmBrowserWorkspace::TAB_COUNT, DisplayTab, Segments, Rounding, &TabStyle, FontSize);
	const uint64_t ExitKey = UiAnimNodeKey("map_workspace_tab_exit");
	if(!Ui()->RenderOnly())
	{
		const CUiV2AnimationRuntime &AnimRuntime = GameClient()->UiRuntimeV2()->AnimRuntime();
		if(m_MapWorkspacePendingTab < 0)
		{
			if(NewTab != CurrentTab && NewTab >= 0 && NewTab < QmBrowserWorkspace::TAB_COUNT)
			{
				// 页签条不动：旧正文先沿页签方向加速退场，结束后再切换并播入场横滑。
				m_MapWorkspaceTabDirection = ResolveUiSwitchDirection(AnimRuntime, ExitKey, m_MapWorkspaceTabDirection, NewTab > CurrentTab ? 1.0f : -1.0f);
				if(g_Config.m_QmUiMotionLevel <= 0)
					CommitMapWorkspaceTab(NewTab);
				else
				{
					m_MapWorkspacePendingTab = NewTab;
					TriggerUiMotionOut(ExitKey, ui_token::motion::EXIT);
				}
			}
		}
		else if(NewTab != DisplayTab && NewTab >= 0 && NewTab < QmBrowserWorkspace::TAB_COUNT)
		{
			// 退场途中改选：方向仍以当前正文页签为基准，进度从当前值续接。
			m_MapWorkspaceTabDirection = ResolveUiSwitchDirection(AnimRuntime, ExitKey, m_MapWorkspaceTabDirection, NewTab > CurrentTab ? 1.0f : -1.0f);
			m_MapWorkspacePendingTab = NewTab;
			TriggerUiMotionOut(ExitKey, ui_token::motion::EXIT);
		}
		else if(!UiMotionOutActive(ExitKey) && ReadUiMotionOut(ExitKey) <= 0.001f)
		{
			CommitMapWorkspaceTab(m_MapWorkspacePendingTab);
		}
	}
	// 统计页属于另一菜单页：旧页签退场完成当帧就切页，调用方据 m_MenuPage 决定是否继续画正文。
	if(m_MapWorkspacePendingTab >= 0)
		return CurrentTab;
	if(CurrentTab == QmBrowserWorkspace::TAB_STATISTICS)
		return CurrentTab;
	return s_FavoriteMapsWorkspaceTab;
}

void CMenus::CommitMapWorkspaceTab(int TargetTab)
{
	m_MapWorkspacePendingTab = -1;
	if(TargetTab == QmBrowserWorkspace::TAB_STATISTICS)
		SetMenuPage(PAGE_STATS);
	else
	{
		s_FavoriteMapsWorkspaceTab = TargetTab;
		if(m_MenuPage == PAGE_STATS)
			SetMenuPage(PAGE_FAVORITE_MAPS);
	}
	// 新内容入场：横滑归位，活动列表叠整列淡入。
	++s_FavoriteMapsWorkspaceEntrySeq;
	TriggerUiSwitchAnimation(UiAnimNodeKey("map_workspace_tab_switch"), ui_token::motion::TAB_SWITCH.m_DurationSec);
}

int CMenus::MapWorkspaceTab()
{
	return s_FavoriteMapsWorkspaceTab;
}

void CMenus::RenderServerbrowserFavoriteMaps(CUIRect View)
{
	// 工作区不再自算外缩：View 已对齐全局安全区，与服务器列表面板同一条基线，
	// 页签条与下方正文面板因此贴着同一条左缘。
	const QmMapHistoryUi::SWorkspaceMetrics Layout = QmMapHistoryUi::WorkspaceMetrics(View.h);

	char aSavesPath[IO_MAX_PATH_LENGTH];
	Storage()->GetCompletePath(IStorage::TYPE_SAVE, SAVES_FILE, aSavesPath, sizeof(aSavesPath));
	CQmMapLibrary &TClient = GameClient()->m_QmMapLibrary;
	const std::set<std::string> &FavoriteMaps = TClient.GetFavoriteMaps();
	const std::vector<QmMapHistory::SMapHistoryRecord> &HistoryEntries = GameClient()->m_QmMapLibrary.GetMapHistory().Entries();

	// 页签字体与设置页胶囊页签同档：DoNavigationTabs 不传字号时按行高反推，
	// 反推值比设置页大一档，两页并排看得出差别。
	CUIRect WorkspaceTabs;
	View.HSplitTop(Layout.m_TabHeight, &WorkspaceTabs, &View);
	if(!Ui()->RenderOnly())
	{
		s_FavoriteMapNoteInput.PruneIfRemoved(*Ui(), FavoriteMaps);
		s_FavoriteMapNoteInput.CancelOnEscape(*Ui());
	}
	const int WorkspaceTab = DoMapWorkspaceTabs(WorkspaceTabs, Layout.m_TabHeight * 0.20f, s_FavoriteMapsWorkspaceTab, ui_token::settings::TAB_FONT_SIZE);
	// 旧页签退场完成当帧已切到统计页：本函数不再继续画正文。
	if(m_MenuPage != PAGE_FAVORITE_MAPS)
		return;
	if(WorkspaceTab == 0 && !Ui()->RenderOnly())
		s_FavoriteMapNotesRendered = true;
	// 从别的页面（Internet/LAN/社区）切进收藏地图时同样重放活动列表的整列淡入；
	// 页签横滑由 browser_page_switch 负责，这里只负责列表自己的存在感。
	{
		static int s_LastBrowserEntrySeq = -1;
		if(s_LastBrowserEntrySeq != m_BrowserPageChangeSeq)
		{
			s_LastBrowserEntrySeq = m_BrowserPageChangeSeq;
			++s_FavoriteMapsWorkspaceEntrySeq;
		}
	}
	const auto &vSaveEntries = m_LocalSaveDisplay.Entries();
	const bool SaveFileExists = m_LocalSaveDisplay.FileExists();
	View.HSplitTop(Layout.m_SectionGap, nullptr, &View);

	View.Draw(BrowserPanelColor(0.82f), IGraphics::CORNER_ALL, Layout.m_PanelMargin);
	CUiScopedSurfaceText SurfaceText(TextRender(), BrowserPanelColor(0.82f));
	View.Margin(Layout.m_PanelMargin, &View);
	// 工作区子页签切换：页签条与面板底保持不动。
	// 旧正文按 EXIT（ease-in）淡出并朝新页签反方向滑走，结束后再横滑入场归位。
	const float WorkspaceTransitionStrength = ReadUiSwitchAnimation(UiAnimNodeKey("map_workspace_tab_switch"));
	const bool WorkspaceExitActive = m_MapWorkspacePendingTab >= 0 && !Ui()->AnimationsBlocked() && m_MapWorkspaceTabDirection != 0.0f;
	const float WorkspaceExitRemain = WorkspaceExitActive ? ReadUiMotionOut(UiAnimNodeKey("map_workspace_tab_exit")) : 0.0f;
	const bool WorkspaceTransitionActive = WorkspaceTransitionStrength > 0.0f && m_MapWorkspaceTabDirection != 0.0f;
	CUiScopedPointerInputSuppression WorkspaceInputSuppression(Ui(), WorkspaceTransitionActive || WorkspaceExitActive);
	const float WorkspaceSlideDistance = std::clamp(View.w * 0.08f, 24.0f, 120.0f);
	float WorkspaceOffsetX = 0.0f;
	if(WorkspaceExitActive)
		WorkspaceOffsetX = -(1.0f - WorkspaceExitRemain) * WorkspaceSlideDistance * m_MapWorkspaceTabDirection;
	else if(WorkspaceTransitionActive)
		WorkspaceOffsetX = WorkspaceTransitionStrength * WorkspaceSlideDistance * m_MapWorkspaceTabDirection;
	// 退场同时把标题与正文文字压淡（卡片底色靠位移和裁剪带走）。
	std::optional<CUiScopedControlAlphaScale> WorkspaceExitAlpha;
	if(WorkspaceExitActive && WorkspaceExitRemain < 0.999f)
		WorkspaceExitAlpha.emplace(Ui(), WorkspaceExitRemain);
	const bool WorkspaceMotionActive = WorkspaceTransitionActive || WorkspaceExitActive;
	const char *apWorkspaceTitles[] = {
		Localize("Favorite map"),
		Localize("Map play history"),
		Localize("Local saves"),
	};
	const char *apWorkspaceSubTitles[] = {
		Localize("Your favorite maps appear here"),
		Localize("Unfinished maps are shown first"),
		aSavesPath,
	};
	CUIRect WorkspaceHeader, WorkspaceTitle, WorkspaceSubTitle;
	View.HSplitTop(Layout.m_HeaderHeight, &WorkspaceHeader, &View);
	const CUIRect WorkspaceHeaderClip = WorkspaceHeader;
	if(WorkspaceMotionActive)
	{
		WorkspaceHeader.x += WorkspaceOffsetX;
		Ui()->ClipEnable(&WorkspaceHeaderClip);
	}
	WorkspaceHeader.HSplitTop(Layout.m_HeaderHeight * 0.62f, &WorkspaceTitle, &WorkspaceSubTitle);
	const float HeaderTextInset = Layout.m_PanelMargin * 0.50f;
	WorkspaceTitle.VMargin(HeaderTextInset, &WorkspaceTitle);
	WorkspaceSubTitle.VMargin(HeaderTextInset, &WorkspaceSubTitle);
	// 工作区标题与设置页顶部标题同一档字号，并带前置图标（三个工作区都与地图有关）。
	{
		const char *pWorkspaceIcon = FontIcons::FONT_ICON_MAP;
		const float TitleFontSize = ui_token::font::TITLE;
		const float TitleIconSize = TitleFontSize;
		const float TitleGap = ui_token::page_title::ICON_GAP * 0.5f;
		CUIRect TitleIconRect{WorkspaceTitle.x, WorkspaceTitle.y + (WorkspaceTitle.h - TitleIconSize) * 0.5f, TitleIconSize, TitleIconSize};
		Ui()->DoLabel_QmIcon(&TitleIconRect, EQmIcon::MAP, pWorkspaceIcon, TitleIconSize, TEXTALIGN_ML);
		CUIRect TitleTextRect = WorkspaceTitle;
		TitleTextRect.VSplitLeft(TitleIconSize + TitleGap, nullptr, &TitleTextRect);
		SLabelProperties TitleProps;
		TitleProps.m_MaxWidth = TitleTextRect.w;
		TitleProps.m_EllipsisAtEnd = true;
		Ui()->DoLabel(&TitleTextRect, apWorkspaceTitles[s_FavoriteMapsWorkspaceTab], TitleFontSize, TEXTALIGN_ML, TitleProps);
	}
	Ui()->DoLabel(&WorkspaceSubTitle, apWorkspaceSubTitles[s_FavoriteMapsWorkspaceTab], std::clamp(WorkspaceSubTitle.h * 0.78f, 8.0f, 10.0f), TEXTALIGN_ML);
	if(WorkspaceMotionActive)
		Ui()->ClipDisable();
	View.HSplitTop(Layout.m_SectionGap, nullptr, &View);

	CUIRect FavoritePanel, HistoryPanel, SavesPanel;
	if(s_FavoriteMapsWorkspaceTab == 0)
		FavoritePanel = View;
	else if(s_FavoriteMapsWorkspaceTab == 1)
		HistoryPanel = View;
	else
		SavesPanel = View;
	// 列表容器与滚动条保持不动，只把行偏移交给 DoNextItem：
	// CListBox 的裁剪区仍是最终矩形，行不会沿横向溢出面板。
	const vec2 WorkspaceRowOffset(WorkspaceOffsetX, 0.0f);

	static std::unordered_map<std::string, std::string> s_MapCategories;
	static int s_MapCategoryScanIndex = 0;
	static int s_LastNumServers = -1;
	static float s_NextFullScan = 0.0f;
	IServerBrowser *pServerBrowser = ServerBrowser();
	const int NumServers = pServerBrowser ? pServerBrowser->NumSortedServers() : 0;
	if(NumServers != s_LastNumServers)
	{
		s_LastNumServers = NumServers;
		s_MapCategoryScanIndex = 0;
		s_NextFullScan = 0.0f;
	}
	const float LocalNow = Client()->LocalTime();
	if(s_FavoriteMapsWorkspaceTab == 0 && NumServers > 0 && (LocalNow >= s_NextFullScan || s_MapCategoryScanIndex > 0))
	{
		if(s_MapCategoryScanIndex == 0)
		{
			s_MapCategories.clear();
			s_MapCategories.reserve((size_t)NumServers);
		}
		constexpr int ServersPerFrame = 64;
		int ProcessedServers = 0;
		while(s_MapCategoryScanIndex < NumServers && ProcessedServers < ServersPerFrame)
		{
			const CServerInfo *pInfo = pServerBrowser->SortedGet(s_MapCategoryScanIndex);
			++s_MapCategoryScanIndex;
			++ProcessedServers;
			if(!pInfo || pInfo->m_aMap[0] == '\0')
				continue;
			const char *pCategoryKey = QmMapVotes::MapBrowserCategoryKey(pInfo->m_aCommunityType);
			if(!pCategoryKey)
				pCategoryKey = QmMapVotes::MapBrowserCategoryKey(pInfo->m_aName);
			if(!pCategoryKey)
				continue;
			auto It = s_MapCategories.find(pInfo->m_aMap);
			if(It == s_MapCategories.end() || It->second != pCategoryKey)
			{
				s_MapCategories[pInfo->m_aMap] = pCategoryKey;
				GameClient()->m_QmMapLibrary.UpdateMapCategoryCache(pInfo->m_aMap, pCategoryKey);
			}
		}
		if(s_MapCategoryScanIndex >= NumServers)
		{
			s_MapCategoryScanIndex = 0;
			s_NextFullScan = LocalNow + 2.0f;
		}
	}

	auto GetFavoriteMapCategory = [&](const char *pMapName) -> const char * {
		if(!pMapName || pMapName[0] == '\0')
			return Localize("Unknown");
		const auto It = s_MapCategories.find(pMapName);
		if(It != s_MapCategories.end() && !It->second.empty())
			return FavoriteMapCategoryDisplayName(It->second.c_str());
		const char *pCachedCategory = GameClient()->m_QmMapLibrary.GetCachedMapCategoryKey(pMapName);
		if(pCachedCategory)
			return FavoriteMapCategoryDisplayName(pCachedCategory);
		return Localize("Unknown");
	};

	auto GetFavoriteMapDifficulty = [&](const char *pMapName, char *pOut, int OutSize) {
		const CQmMapDifficultyCatalog::SEntry *pDifficulty = m_MapDifficultyCatalog.Find(pMapName);
		if(pDifficulty != nullptr)
			str_format(pOut, OutSize, "%d/5 ★", pDifficulty->m_Stars);
		else
			str_copy(pOut, Localize("Unknown"), OutSize);
	};

	auto HasLocalSaveForMap = [&](const char *pMapName) {
		if(!SaveFileExists || !pMapName || pMapName[0] == '\0')
			return false;
		for(const qm_local_saves::SLocalSaveDisplayEntry &Entry : vSaveEntries)
		{
			if(!Entry.m_Map.empty() && str_comp(Entry.m_Map.c_str(), pMapName) == 0)
				return true;
		}
		return false;
	};

	auto DoFavoriteMapColumnLabel = [this](CUIRect Rect, const char *pText, float FontSize, int Align = TEXTALIGN_ML) {
		Rect.VMargin(4.0f, &Rect);
		SLabelProperties Props;
		Props.m_MaxWidth = Rect.w;
		Props.m_StopAtEnd = true;
		Ui()->DoLabel(&Rect, pText, FontSize, Align, Props);
	};

	auto SplitFavoriteMapColumns = [](CUIRect Row, CUIRect *pMap, CUIRect *pCategory, CUIRect *pDifficulty, CUIRect *pNote, CUIRect *pSaved) {
		const float MapWidth = std::clamp(Row.w * 0.24f, 130.0f, 230.0f);
		const float CategoryWidth = std::clamp(Row.w * 0.15f, 86.0f, 130.0f);
		const float DifficultyWidth = std::clamp(Row.w * 0.13f, 78.0f, 120.0f);
		const float SavedWidth = std::clamp(Row.w * 0.10f, 62.0f, 86.0f);
		Row.VSplitLeft(MapWidth, pMap, &Row);
		Row.VSplitLeft(CategoryWidth, pCategory, &Row);
		Row.VSplitLeft(DifficultyWidth, pDifficulty, &Row);
		Row.VSplitRight(SavedWidth, pNote, pSaved);
	};

	if(s_FavoriteMapsWorkspaceTab == 0)
	{
		// 按地图名保留控件身份，删除一行不会把双击状态转移到下一张地图。
		struct SFavoriteMapRow
		{
			int m_RowId = 0;
			int m_NameId = 0;
			int m_NoteId = 0;
			CButtonContainer m_RemoveButton;
		};
		static std::map<std::string, SFavoriteMapRow> s_MapRows;
		static std::string s_LastClickedMap;
		std::erase_if(s_MapRows, [&](const auto &Entry) { return !FavoriteMaps.contains(Entry.first); });
		if(!FavoriteMaps.contains(s_LastClickedMap))
			s_LastClickedMap.clear();
		if(FavoriteMaps.empty())
		{
			Ui()->DoLabel(&FavoritePanel, Localize("No favorite maps yet"), 13.0f, TEXTALIGN_MC);
		}
		else
		{
			const int NumFavoriteMaps = (int)FavoriteMaps.size();
			CUIRect HeaderRow;
			FavoritePanel.HSplitTop(20.0f, &HeaderRow, &FavoritePanel);
			HeaderRow.VSplitRight(24.0f, &HeaderRow, nullptr);
			const CUIRect HeaderRowClip = HeaderRow;
			if(WorkspaceOffsetX != 0.0f)
			{
				HeaderRow.x += WorkspaceOffsetX;
				Ui()->ClipEnable(&HeaderRowClip);
			}
			CUIRect HeaderMap, HeaderCategory, HeaderDifficulty, HeaderNote, HeaderSaved;
			SplitFavoriteMapColumns(HeaderRow, &HeaderMap, &HeaderCategory, &HeaderDifficulty, &HeaderNote, &HeaderSaved);
			TextRender()->TextColor(0.75f, 0.75f, 0.75f, 1.0f);
			DoFavoriteMapColumnLabel(HeaderMap, Localize("Map"), 10.0f);
			DoFavoriteMapColumnLabel(HeaderCategory, Localize("Category"), 10.0f);
			DoFavoriteMapColumnLabel(HeaderDifficulty, Localize("Difficulty stars"), 10.0f);
			DoFavoriteMapColumnLabel(HeaderNote, Localize("Note"), 10.0f);
			DoFavoriteMapColumnLabel(HeaderSaved, Localize("Has save"), 10.0f, TEXTALIGN_MR);
			TextRender()->TextColor(BrowserTextColor());
			if(WorkspaceOffsetX != 0.0f)
				Ui()->ClipDisable();

			static CListBox s_FavoriteMapsListBox;
			static std::string s_CopiedMap;
			static float s_CopiedAt = 0.0f;
			std::string RemoveMapName;
			IUiContext NoteContext = TabBarUiContext();
			NoteContext.m_pTree = &GameClient()->UiRuntimeV2()->Tree();
			NoteContext.m_pTooltips = &GameClient()->m_Tooltips;
			NoteContext.m_pTextRender = TextRender();
			NoteContext.m_ScopeHash = MakeUiScopeHash("favorite_maps_note_edit");
			static int s_LastFavoriteEntrySeq = -1;
			static uint64_t s_LastFavoriteSignature = 0;
			// 增删收藏后重放整列淡入：列表成员变了，用户需要看到「这一列刚刷新」。
			uint64_t FavoriteSignature = QmListContentSignatureSeed();
			QmListContentSignatureAdd(FavoriteSignature, (uint64_t)FavoriteMaps.size());
			for(const std::string &MapName : FavoriteMaps)
				QmListContentSignatureAddText(FavoriteSignature, MapName.c_str());
			const bool FavoriteSetChanged = s_LastFavoriteSignature != FavoriteSignature;
			s_LastFavoriteSignature = FavoriteSignature;
			if(s_LastFavoriteEntrySeq != s_FavoriteMapsWorkspaceEntrySeq || FavoriteSetChanged)
			{
				s_FavoriteMapsListBox.RestartEntryAnimation();
				s_LastFavoriteEntrySeq = s_FavoriteMapsWorkspaceEntrySeq;
			}
			s_FavoriteMapsListBox.DoStart(34.0f, NumFavoriteMaps, 1, 3, -1, &FavoritePanel, false, IGraphics::CORNER_NONE);

			for(const std::string &MapName : FavoriteMaps)
			{
				SFavoriteMapRow &RowState = s_MapRows[MapName];
				const CListboxItem Item = s_FavoriteMapsListBox.DoNextItem(&RowState.m_RowId, false, -1.0f, WorkspaceRowOffset);
				if(Item.m_Visible)
				{
					auto GaussianBlurSuppression = Item.SuppressGaussianBlur();
					CUIRect Row = Item.m_Rect;
					Row.Margin(4.0f, &Row);
					Row.Draw(BrowserOpacityColor(ui_token::color::FAVORITE.WithAlpha(0.08f)), IGraphics::CORNER_ALL, ui_token::radius::SMALL_MENU);
					Row.Margin(6.0f, &Row);
					CUIRect RemoveButton;
					Row.VSplitRight(24.0f, &Row, &RemoveButton);
					RemoveButton.VMargin(2.0f, &RemoveButton);
					CUIRect MapColumn, CategoryColumn, DifficultyColumn, NoteColumn, SavedColumn;
					SplitFavoriteMapColumns(Row, &MapColumn, &CategoryColumn, &DifficultyColumn, &NoteColumn, &SavedColumn);

					char aDifficulty[32];
					GetFavoriteMapDifficulty(MapName.c_str(), aDifficulty, sizeof(aDifficulty));
					const char *pNote = TClient.GetMapNote(MapName.c_str());
					const char *pSaved = !m_LocalSaveDisplay.Ready() ? Localize("Loading") : (HasLocalSaveForMap(MapName.c_str()) ? Localize("Yes") : Localize("No"));

					if(Ui()->DoButtonLogic(&RowState.m_NameId, 0, &MapColumn, BUTTONFLAG_LEFT))
					{
						Input()->SetClipboardText(MapName.c_str());
						s_CopiedMap = MapName;
						s_CopiedAt = Client()->LocalTime();
						const bool DoubleClicked = Ui()->DoDoubleClickLogic(&RowState.m_NameId) && s_LastClickedMap == MapName;
						s_LastClickedMap = MapName;
						const std::string Command = QmFavoriteMapVoteCommand(MapName, Client()->State() == IClient::STATE_ONLINE, DoubleClicked);
						if(!Command.empty())
						{
							GameClient()->m_Voting.ClearUnfinishedMapVoteChain();
							GameClient()->m_Chat.SendChat(0, Command.c_str());
						}
					}
					const bool Copied = s_CopiedMap == MapName && Client()->LocalTime() - s_CopiedAt < 1.5f;
					GameClient()->m_Tooltips.DoToolTip(&RowState.m_NameId, &MapColumn, Copied ? Localize("Copied") : Localize("Click to copy the map name"));
					if(Ui()->DoButton_QmIcon(&RowState.m_RemoveButton, EQmIcon::CLOSE, FONT_ICON_XMARK, 0, &RemoveButton, BUTTONFLAG_LEFT))
					{
						RemoveMapName = MapName;
						s_LastClickedMap.clear();
						if(s_FavoriteMapNoteInput.IsEditing(MapName))
							s_FavoriteMapNoteInput.Cancel(*Ui());
					}
					GameClient()->m_Tooltips.DoToolTip(&RowState.m_RemoveButton, &RemoveButton, Localize("Remove from favorites"));

					TextRender()->TextColor(Copied ? ColorRGBA(0.0f, 1.0f, 0.0f, 1.0f) : ColorRGBA(1.0f, 0.85f, 0.0f, 1.0f));
					DoFavoriteMapColumnLabel(MapColumn, MapName.c_str(), 12.0f);
					TextRender()->TextColor(BrowserTextColor());
					DoFavoriteMapColumnLabel(CategoryColumn, GetFavoriteMapCategory(MapName.c_str()), 11.0f);
					DoFavoriteMapColumnLabel(DifficultyColumn, aDifficulty, 11.0f);
					constexpr float NoteFontSize = 11.0f;
					if(WorkspaceTab == 0 && NoteColumn.w > 8.0f && !s_FavoriteMapNoteInput.IsEditing(MapName))
						SaveFavoriteMapNote(TClient, s_FavoriteMapNoteInput.Click(*Ui(), &RowState.m_NoteId, NoteColumn, MapName, pNote));
					if(WorkspaceTab == 0 && NoteColumn.w > 8.0f && s_FavoriteMapNoteInput.IsEditing(MapName))
					{
						CUIRect EditRect;
						NoteColumn.VMargin(2.0f, &EditRect);
						EditRect.HMargin(std::max(0.0f, (EditRect.h - 22.0f) * 0.5f), &EditRect);
						if(s_FavoriteMapNoteInput.Render(NoteContext, EditRect, &RowState.m_RemoveButton, Localize("Map note")))
							SaveFavoriteMapNote(TClient, s_FavoriteMapNoteInput.Commit(*Ui()));
					}
					else
					{
						if(WorkspaceTab == 0 && NoteColumn.w > 8.0f && Ui()->MouseHovered(&NoteColumn))
						{
							NoteColumn.Draw(BrowserOpacityColor(ui_token::color::SURFACE_HIGHLIGHT), IGraphics::CORNER_ALL, ui_token::radius::TIGHT);
							const char *pHint = Localize("Double-click to edit note");
							if(pNote && TextRender()->TextWidth(NoteFontSize, pNote) > NoteColumn.w - 8.0f)
							{
								const std::string Tooltip = std::string(pNote) + "\n" + pHint;
								GameClient()->m_Tooltips.DoToolTipForRect(&RowState.m_NoteId, &NoteColumn, Tooltip.c_str(), 280.0f);
							}
							else
								GameClient()->m_Tooltips.DoToolTipForRect(&RowState.m_NoteId, &NoteColumn, pHint);
						}
						if(!pNote)
							TextRender()->TextColor(BrowserTextColor().WithMultipliedAlpha(ui_token::color::TEXT_SECONDARY.a));
						DoFavoriteMapColumnLabel(NoteColumn, pNote ? pNote : Localize("None"), NoteFontSize);
						TextRender()->TextColor(BrowserTextColor());
						if(WorkspaceTab == 0 && !Ui()->RenderOnly() && s_FavoriteMapNoteInput.IsEditing(MapName))
							SaveFavoriteMapNote(TClient, s_FavoriteMapNoteInput.Commit(*Ui()));
					}
					DoFavoriteMapColumnLabel(SavedColumn, pSaved, 11.0f, TEXTALIGN_MR);
				}
				else if(!Ui()->RenderOnly() && s_FavoriteMapNoteInput.IsEditing(MapName))
					SaveFavoriteMapNote(TClient, s_FavoriteMapNoteInput.Commit(*Ui()));
			}
			s_FavoriteMapsListBox.DoEnd();
			// 遍历完成后再删除，避免使收藏集合的迭代器失效。
			if(!RemoveMapName.empty())
				TClient.RemoveFavoriteMap(RemoveMapName.c_str());
		}
		return;
	}

	if(s_FavoriteMapsWorkspaceTab == 1)
	{
		static int s_MapHistoryFilter = 0;
		static CButtonContainer s_aMapHistoryFilterButtons[3];
		static CButtonContainer s_ClearFinishedHistoryButton;
		static CButtonContainer s_ClearAllHistoryButton;
		static int s_ClearHistoryConfirmMode = 0;
		static float s_ClearHistoryConfirmUntil = 0.0f;

		if(s_ClearHistoryConfirmMode != 0 && Client()->LocalTime() > s_ClearHistoryConfirmUntil)
			s_ClearHistoryConfirmMode = 0;

		CUIRect FilterArea, ClearArea;
		if(QmMapHistoryUi::StackControls(HistoryPanel.w, Layout.m_ControlHeight))
		{
			CUIRect ControlsArea;
			HistoryPanel.HSplitTop(Layout.m_ControlHeight * 2.0f + Layout.m_SectionGap, &ControlsArea, &HistoryPanel);
			ControlsArea.HSplitTop(Layout.m_ControlHeight, &FilterArea, &ControlsArea);
			ControlsArea.HSplitTop(Layout.m_SectionGap, nullptr, &ControlsArea);
			ControlsArea.HSplitTop(Layout.m_ControlHeight, &ClearArea, nullptr);
		}
		else
		{
			CUIRect ControlsRow;
			HistoryPanel.HSplitTop(Layout.m_ControlHeight, &ControlsRow, &HistoryPanel);
			const float ClearAreaWidth = ControlsRow.w * 0.40f;
			ControlsRow.VSplitRight(ClearAreaWidth, &FilterArea, &ClearArea);
			FilterArea.VSplitRight(Layout.m_SectionGap, &FilterArea, nullptr);
		}

		int UnfinishedCount = 0;
		int FinishedCount = 0;
		for(const QmMapHistory::SMapHistoryRecord &Record : HistoryEntries)
		{
			if(Record.m_Finished)
				++FinishedCount;
			else
				++UnfinishedCount;
		}
		char aaFilterLabels[3][64];
		str_format(aaFilterLabels[0], sizeof(aaFilterLabels[0]), "%s (%d)", Localize("Unfinished"), UnfinishedCount);
		str_format(aaFilterLabels[1], sizeof(aaFilterLabels[1]), "%s (%d)", Localize("Finished"), FinishedCount);
		str_format(aaFilterLabels[2], sizeof(aaFilterLabels[2]), "%s (%d)", Localize("Recent"), (int)HistoryEntries.size());
		// 胶囊滑块配色按浏览器面板表面自适应。
		const char *apFilterLabels[3] = {aaFilterLabels[0], aaFilterLabels[1], aaFilterLabels[2]};
		const ui_widget::SCapsuleTabBarStyle FilterStyle = CapsuleTabBarStyleFor(BrowserPanelColor(1.0f));
		const int NewMapHistoryFilter = DoSegmentedChoice(s_aMapHistoryFilterButtons, apFilterLabels, 3, s_MapHistoryFilter, FilterArea, 5.0f, &FilterStyle);
		if(NewMapHistoryFilter != s_MapHistoryFilter)
			s_MapHistoryFilter = NewMapHistoryFilter;

		CUIRect ClearFinishedButton, ClearAllButton;
		ClearArea.VSplitMid(&ClearFinishedButton, &ClearAllButton, 4.0f);
		ClearFinishedButton.Margin(2.0f, &ClearFinishedButton);
		ClearAllButton.Margin(2.0f, &ClearAllButton);

		const bool ConfirmFinished = s_ClearHistoryConfirmMode == 1;
		const bool ConfirmAll = s_ClearHistoryConfirmMode == 2;
		if(DoButton_Menu(&s_ClearFinishedHistoryButton, ConfirmFinished ? Localize("Confirm clear finished") : Localize("Clear finished"), 0, &ClearFinishedButton))
		{
			if(ConfirmFinished)
			{
				GameClient()->m_QmMapLibrary.ClearFinishedMapHistory();
				s_ClearHistoryConfirmMode = 0;
			}
			else
			{
				s_ClearHistoryConfirmMode = 1;
				s_ClearHistoryConfirmUntil = Client()->LocalTime() + 3.0f;
			}
		}
		if(DoButton_Menu(&s_ClearAllHistoryButton, ConfirmAll ? Localize("Confirm clear all") : Localize("Clear all history"), 0, &ClearAllButton))
		{
			if(ConfirmAll)
			{
				GameClient()->m_QmMapLibrary.ClearAllMapHistory();
				s_ClearHistoryConfirmMode = 0;
			}
			else
			{
				s_ClearHistoryConfirmMode = 2;
				s_ClearHistoryConfirmUntil = Client()->LocalTime() + 3.0f;
			}
		}

		HistoryPanel.HSplitTop(Layout.m_SectionGap, nullptr, &HistoryPanel);

		QmMapHistory::EMapHistoryFilter Filter = QmMapHistory::EMapHistoryFilter::UNFINISHED;
		if(s_MapHistoryFilter == 1)
			Filter = QmMapHistory::EMapHistoryFilter::FINISHED;
		else if(s_MapHistoryFilter == 2)
			Filter = QmMapHistory::EMapHistoryFilter::RECENT;
		static std::vector<size_t> s_vHistoryRecordIndices;
		static std::vector<int> s_vMapHistoryItemIds;
		static std::vector<CButtonContainer> s_vMapHistoryRemoveButtons;
		const bool RowsReady = QmMapHistoryUi::PrepareRows(GameClient()->m_QmMapLibrary.GetMapHistory(), Filter,
			s_vHistoryRecordIndices, s_vMapHistoryItemIds, s_vMapHistoryRemoveButtons);
		if(!RowsReady)
		{
			Ui()->DoLabel(&HistoryPanel, Localize("Loading"), 13.0f, TEXTALIGN_MC);
		}
		else if(s_vHistoryRecordIndices.empty())
		{
			Ui()->DoLabel(&HistoryPanel, HistoryEntries.empty() ? Localize("No map play history yet") : Localize("No results"), 13.0f, TEXTALIGN_MC);
		}
		else
		{
			static CListBox s_MapHistoryListBox;
			const float CardRowHeight = QmMapHistoryUi::CardRowHeight(HistoryPanel.h);
			const int HistoryGridColumns = QmMapHistoryUi::GridColumns(HistoryPanel.w - QmMapHistoryUi::LIST_SCROLLBAR_WIDTH, CardRowHeight);
			s_MapHistoryListBox.SetScrollbarAlwaysReserved(true);
			static int s_LastHistoryEntrySeq = -1;
			static uint64_t s_LastHistorySignature = 0;
			// 新增记录、删除或切换筛选后重放整列淡入（在入位前先算签名）。
			uint64_t HistorySignature = QmListContentSignatureSeed();
			QmListContentSignatureAdd(HistorySignature, (uint64_t)s_MapHistoryFilter);
			QmListContentSignatureAdd(HistorySignature, (uint64_t)s_vHistoryRecordIndices.size());
			for(const size_t RecordIndex : s_vHistoryRecordIndices)
				QmListContentSignatureAddText(HistorySignature, HistoryEntries[RecordIndex].m_MapId.c_str());
			const bool HistorySetChanged = s_LastHistorySignature != HistorySignature;
			s_LastHistorySignature = HistorySignature;
			if(s_LastHistoryEntrySeq != s_FavoriteMapsWorkspaceEntrySeq || HistorySetChanged)
			{
				s_MapHistoryListBox.RestartEntryAnimation();
				s_LastHistoryEntrySeq = s_FavoriteMapsWorkspaceEntrySeq;
			}
			s_MapHistoryListBox.DoStart(CardRowHeight, (int)s_vHistoryRecordIndices.size(), HistoryGridColumns, 1, -1, &HistoryPanel, false, IGraphics::CORNER_NONE);

			auto DoHistoryCardLabel = [this](CUIRect Rect, const char *pText, float FontSize, int Align) {
				SLabelProperties Props;
				Props.m_MaxWidth = Rect.w;
				Props.m_StopAtEnd = true;
				Props.m_EllipsisAtEnd = true;
				Ui()->DoLabel(&Rect, pText, FontSize, Align, Props);
			};

			// 仅借用到列表结束后的同步删除；删除入口已保证erase后不再读取目标ID。
			const std::string *pRemoveMapId = nullptr;
			for(size_t HistoryIndex = 0; HistoryIndex < s_vHistoryRecordIndices.size(); ++HistoryIndex)
			{
				const QmMapHistory::SMapHistoryRecord &Record = HistoryEntries[s_vHistoryRecordIndices[HistoryIndex]];
				const CListboxItem Item = s_MapHistoryListBox.DoNextItem(&s_vMapHistoryItemIds[HistoryIndex], false, -1.0f, WorkspaceRowOffset);
				if(!Item.m_Visible)
					continue;
				auto GaussianBlurSuppression = Item.SuppressGaussianBlur();

				char aDeaths[32];
				str_format(aDeaths, sizeof(aDeaths), "%d", Record.m_DeathCount);
				char aLastEntered[64];
				const bool LastEnteredFormatted = Record.m_LastEnteredAt > 0 && str_timestamp_ex_try(Record.m_LastEnteredAt, aLastEntered, sizeof(aLastEntered), FORMAT_SPACE);
				if(!LastEnteredFormatted)
				{
					if(!Record.m_LastPlayedDate.empty())
						str_copy(aLastEntered, Record.m_LastPlayedDate.c_str(), sizeof(aLastEntered));
					else
						str_copy(aLastEntered, Localize("Unknown"), sizeof(aLastEntered));
				}

				char aTime[64];
				const int64_t TimeMs = Record.m_Finished ? Record.m_FinishTimeMs : Record.m_PlayTimeMs;
				str_time(TimeMs / 10, TIME_HOURS_CENTISECS, aTime, sizeof(aTime));

				const ColorRGBA StatusColor = Record.m_Finished ? ColorRGBA(0.36f, 0.80f, 0.55f, 1.0f) : ColorRGBA(1.0f, 0.78f, 0.18f, 1.0f);
				const ColorRGBA CardColor = Record.m_Finished ? ColorRGBA(1.0f, 1.0f, 1.0f, 0.055f) : ColorRGBA(1.0f, 0.78f, 0.18f, 0.09f);
				const float CardGap = QmMapHistoryUi::CardGap(CardRowHeight);
				CUIRect Card = Item.m_Rect;
				Card.Margin(CardGap * 0.5f, &Card);
				Card.Draw(BrowserOpacityColor(CardColor), IGraphics::CORNER_ALL, CardGap * 0.80f);

				CUIRect Accent, CardContent;
				const float AccentWidth = std::clamp(CardRowHeight * 0.04f, 2.0f, 3.0f);
				Card.VSplitLeft(AccentWidth, &Accent, &CardContent);
				Accent.Draw(BrowserOpacityColor(StatusColor, 2.0f), IGraphics::CORNER_L, CardGap * 0.80f);
				CardContent.Margin(QmMapHistoryUi::CardPadding(CardRowHeight), &CardContent);
				CUIRect CardHeader, MetricsRow;
				CardContent.HSplitTop(CardContent.h * 0.43f, &CardHeader, &MetricsRow);
				MetricsRow.HSplitTop(CardGap * 0.20f, nullptr, &MetricsRow);

				CUIRect MapName, Status, RemoveButton;
				CardHeader.VSplitRight(CardHeader.h, &CardHeader, &RemoveButton);
				const float StatusWidth = std::clamp(CardHeader.w * 0.28f, 48.0f, 68.0f);
				CardHeader.VSplitRight(StatusWidth, &MapName, &Status);
				MapName.VSplitRight(CardGap * 0.40f, &MapName, nullptr);
				DoHistoryCardLabel(MapName, Record.m_MapName.c_str(), std::clamp(CardHeader.h * 0.62f, 10.5f, 12.0f), TEXTALIGN_ML);
				TextRender()->TextColor(StatusColor);
				DoHistoryCardLabel(Status, Record.m_Finished ? Localize("Finished") : Localize("Unfinished"), std::clamp(CardHeader.h * 0.48f, 8.0f, 9.5f), TEXTALIGN_MR);
				TextRender()->TextColor(BrowserTextColor());

				CUIRect PrimaryMetrics, TimeMetric, DeathMetric, LastEnteredMetric;
				MetricsRow.VSplitRight(MetricsRow.w * 0.48f, &PrimaryMetrics, &LastEnteredMetric);
				PrimaryMetrics.VSplitRight(PrimaryMetrics.w * 0.38f, &TimeMetric, &DeathMetric);
				TimeMetric.VSplitRight(CardGap * 0.20f, &TimeMetric, nullptr);
				DeathMetric.VMargin(CardGap * 0.10f, &DeathMetric);
				LastEnteredMetric.VSplitLeft(CardGap * 0.20f, nullptr, &LastEnteredMetric);
				auto RenderMetric = [&](CUIRect Metric, const char *pLabel, const char *pValue, int Align) {
					CUIRect Label, Value;
					Metric.HSplitTop(Metric.h * 0.42f, &Label, &Value);
					TextRender()->TextColor(0.68f, 0.68f, 0.68f, 1.0f);
					DoHistoryCardLabel(Label, pLabel, std::clamp(Label.h * 0.72f, 6.5f, 8.0f), Align);
					TextRender()->TextColor(BrowserTextColor());
					DoHistoryCardLabel(Value, pValue, std::clamp(Value.h * 0.72f, 8.0f, 9.5f), Align);
				};
				RenderMetric(TimeMetric, Localize("Time"), aTime, TEXTALIGN_ML);
				RenderMetric(DeathMetric, Localize("Deaths"), aDeaths, TEXTALIGN_MC);
				RenderMetric(LastEnteredMetric, Localize("Last entered"), aLastEntered, TEXTALIGN_MR);

				if(Ui()->DoButton_QmIcon(&s_vMapHistoryRemoveButtons[HistoryIndex], EQmIcon::CLOSE, FONT_ICON_XMARK, 0, &RemoveButton, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL))
					pRemoveMapId = &Record.m_MapId;
				if(Ui()->HotItem() == &s_vMapHistoryRemoveButtons[HistoryIndex])
					GameClient()->m_Tooltips.DoToolTip(&s_vMapHistoryRemoveButtons[HistoryIndex], &RemoveButton, Localize("Remove from history"));
			}
			s_MapHistoryListBox.DoEnd();
			if(pRemoveMapId && !pRemoveMapId->empty())
				GameClient()->m_QmMapLibrary.RemoveMapHistoryRecord(pRemoveMapId->c_str());
		}
		return;
	}

	if(!m_LocalSaveDisplay.Ready())
	{
		Ui()->DoLabel(&SavesPanel, Localize("Loading"), 13.0f, TEXTALIGN_MC);
		return;
	}
	if(!SaveFileExists)
	{
		Ui()->DoLabel(&SavesPanel, Localize("ddnet-saves.txt not found"), 13.0f, TEXTALIGN_MC);
		return;
	}
	if(vSaveEntries.empty())
	{
		Ui()->DoLabel(&SavesPanel, Localize("ddnet-saves.txt is empty"), 13.0f, TEXTALIGN_MC);
		return;
	}

	const int NumSaveEntries = (int)vSaveEntries.size();
	static CListBox s_SavesListBox;
	static std::vector<int> s_vSaveItemIds;
	s_vSaveItemIds.resize(NumSaveEntries);
	static int s_LastSavesEntrySeq = -1;
	static uint64_t s_LastSavesSignature = 0;
	// 存档条目重载后重放整列淡入。
	uint64_t SavesSignature = QmListContentSignatureSeed();
	QmListContentSignatureAdd(SavesSignature, (uint64_t)vSaveEntries.size());
	for(const qm_local_saves::SLocalSaveDisplayEntry &Entry : vSaveEntries)
	{
		QmListContentSignatureAddText(SavesSignature, Entry.m_Map.c_str());
		QmListContentSignatureAddText(SavesSignature, Entry.m_Time.c_str());
	}
	const bool SavesSetChanged = s_LastSavesSignature != SavesSignature;
	s_LastSavesSignature = SavesSignature;
	if(s_LastSavesEntrySeq != s_FavoriteMapsWorkspaceEntrySeq || SavesSetChanged)
	{
		s_SavesListBox.RestartEntryAnimation();
		s_LastSavesEntrySeq = s_FavoriteMapsWorkspaceEntrySeq;
	}
	s_SavesListBox.DoStart(42.0f, NumSaveEntries, 1, 3, -1, &SavesPanel, false, IGraphics::CORNER_NONE);

	for(size_t SaveIndex = 0; SaveIndex < vSaveEntries.size(); ++SaveIndex)
	{
		const qm_local_saves::SLocalSaveDisplayEntry &Entry = vSaveEntries[SaveIndex];
		const CListboxItem Item = s_SavesListBox.DoNextItem(&s_vSaveItemIds[SaveIndex], false, -1.0f, WorkspaceRowOffset);
		if(!Item.m_Visible)
			continue;
		auto GaussianBlurSuppression = Item.SuppressGaussianBlur();

		CUIRect Row, TopLine, BottomLine, TimeLabel;
		Item.m_Rect.Margin(4.0f, &Row);
		Row.Draw(BrowserOpacityColor(ColorRGBA(1.0f, 1.0f, 1.0f, 0.06f)), IGraphics::CORNER_ALL, 5.0f);
		Row.Margin(6.0f, &Row);
		Row.HSplitTop(17.0f, &TopLine, &BottomLine);
		BottomLine.VSplitRight(105.0f, &BottomLine, &TimeLabel);

		const char *pMap = Entry.m_Map.empty() ? Entry.m_RawLine.c_str() : Entry.m_Map.c_str();
		SLabelProperties Props;
		Props.m_MaxWidth = TopLine.w;
		Props.m_StopAtEnd = true;
		Ui()->DoLabel(&TopLine, pMap, 12.0f, TEXTALIGN_ML, Props);

		char aDetail[512];
		str_format(aDetail, sizeof(aDetail), "[%s] %s",
			Entry.m_Players.empty() ? "Unknown" : Entry.m_Players.c_str(),
			Entry.m_Code.empty() ? "no-code" : Entry.m_Code.c_str());
		Props.m_MaxWidth = BottomLine.w;
		Ui()->DoLabel(&BottomLine, aDetail, 10.0f, TEXTALIGN_ML, Props);
		Ui()->DoLabel(&TimeLabel, Entry.m_Time.empty() ? "-" : Entry.m_Time.c_str(), 9.0f, TEXTALIGN_MR);
	}
	s_SavesListBox.DoEnd();
}

enum
{
	UI_TOOLBOX_PAGE_FILTERS = 0,
	UI_TOOLBOX_PAGE_INFO,
	UI_TOOLBOX_PAGE_FRIENDS,
	NUM_UI_TOOLBOX_PAGES,
};

static void NormalizeServerbrowserToolboxPage()
{
	// 旧版本把栖梦页签保存为 3；加载旧配置时回到好友页，不进入无效分支。
	if(g_Config.m_UiToolboxPage >= NUM_UI_TOOLBOX_PAGES)
		g_Config.m_UiToolboxPage = UI_TOOLBOX_PAGE_FRIENDS;
}

void CMenus::RenderServerbrowserTabBar(CUIRect TabBar)
{
	NormalizeServerbrowserToolboxPage();
	CUIRect FilterTabButton, InfoTabButton, FriendsTabButton;
	TabBar.VSplitLeft(TabBar.w / 3.0f, &FilterTabButton, &TabBar);
	TabBar.VSplitLeft(TabBar.w / 2.0f, &InfoTabButton, &FriendsTabButton);
	FilterTabButton.VSplitRight(3.0f, &FilterTabButton, nullptr);
	InfoTabButton.VSplitLeft(3.0f, nullptr, &InfoTabButton);
	InfoTabButton.VSplitRight(3.0f, &InfoTabButton, nullptr);
	FriendsTabButton.VSplitLeft(3.0f, nullptr, &FriendsTabButton);
	FriendsTabButton.VSplitRight(3.0f, &FriendsTabButton, nullptr);

	if(!Ui()->IsPopupOpen() && !m_QmOnboardingActive && Ui()->ConsumeHotkey(CUi::HOTKEY_TAB))
	{
		const int Direction = Input()->ShiftIsPressed() ? -1 : 1;
		g_Config.m_UiToolboxPage = (g_Config.m_UiToolboxPage + NUM_UI_TOOLBOX_PAGES + Direction) % NUM_UI_TOOLBOX_PAGES;
	}

	// 胶囊 Tabbar：槽位先算完，再画容器与滑块，最后画页签图标/文字。
	const CUIRect aToolboxTabSlots[] = {FilterTabButton, InfoTabButton, FriendsTabButton};
	const int aToolboxTabPages[] = {UI_TOOLBOX_PAGE_FILTERS, UI_TOOLBOX_PAGE_INFO, UI_TOOLBOX_PAGE_FRIENDS};
	int ActiveToolboxTab = -1;
	for(size_t Tab = 0; Tab < std::size(aToolboxTabSlots); ++Tab)
	{
		if(g_Config.m_UiToolboxPage == aToolboxTabPages[Tab])
			ActiveToolboxTab = (int)Tab;
	}
	const IUiContext ToolboxTabBarCtx = TabBarUiContext();
	ActiveToolboxTab = ui_widget::CapsuleTabBar(ToolboxTabBarCtx, MakeUiScopeHash("browser_toolbox_tabs_capsule"), aToolboxTabSlots, std::size(aToolboxTabSlots), ActiveToolboxTab, CapsuleTabBarStyleFor(BrowserPanelColor(1.0f)));
	if(ActiveToolboxTab >= 0)
		g_Config.m_UiToolboxPage = aToolboxTabPages[ActiveToolboxTab];

	TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
	TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT | ETextRenderFlags::TEXT_RENDER_FLAG_NO_OVERSIZE);

	static CButtonContainer s_FilterTabButton;
	DoButton_MenuTab(&s_FilterTabButton, FONT_ICON_LIST_UL, g_Config.m_UiToolboxPage == UI_TOOLBOX_PAGE_FILTERS, &FilterTabButton, IGraphics::CORNER_ALL, &m_aAnimatorsSmallPage[SMALL_TAB_BROWSER_FILTER], nullptr, nullptr, nullptr, 10.0f, nullptr, nullptr, -1.0f, true);
	GameClient()->m_Tooltips.DoToolTip(&s_FilterTabButton, &FilterTabButton, Localize("Server filter"));

	static CButtonContainer s_InfoTabButton;
	DoButton_MenuTab(&s_InfoTabButton, FONT_ICON_INFO, g_Config.m_UiToolboxPage == UI_TOOLBOX_PAGE_INFO, &InfoTabButton, IGraphics::CORNER_ALL, &m_aAnimatorsSmallPage[SMALL_TAB_BROWSER_INFO], nullptr, nullptr, nullptr, 10.0f, nullptr, nullptr, -1.0f, true);
	GameClient()->m_Tooltips.DoToolTip(&s_InfoTabButton, &InfoTabButton, Localize("Server info"));

	static CButtonContainer s_FriendsTabButton;
	DoButton_MenuTab(&s_FriendsTabButton, FONT_ICON_USERS, g_Config.m_UiToolboxPage == UI_TOOLBOX_PAGE_FRIENDS, &FriendsTabButton, IGraphics::CORNER_ALL, &m_aAnimatorsSmallPage[SMALL_TAB_BROWSER_FRIENDS], nullptr, nullptr, nullptr, 10.0f, nullptr, nullptr, -1.0f, true);
	GameClient()->m_Tooltips.DoToolTip(&s_FriendsTabButton, &FriendsTabButton, Localize("Follow list"));

	TextRender()->SetRenderFlags(0);
	TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
}

void CMenus::RenderServerbrowserToolBox(CUIRect ToolBox)
{
	NormalizeServerbrowserToolboxPage();
	switch(g_Config.m_UiToolboxPage)
	{
	case UI_TOOLBOX_PAGE_INFO:
		RenderServerbrowserInfo(ToolBox);
		break;
	case UI_TOOLBOX_PAGE_FRIENDS:
		RenderServerbrowserFriends(ToolBox);
		break;
	case UI_TOOLBOX_PAGE_FILTERS:
	default:
		RenderServerbrowserFilters(ToolBox);
		break;
	}
}

void CMenus::RenderServerbrowser(CUIRect MainView, bool DrawBackground)
{
	m_SelectedServerIndex = -1;
	QmOnboardingResetAnchors();
	// 关注区先处理提交并消费 Enter。输入框失焦后仍用本帧开始时的焦点阻止连接。
	const bool TextInputWasActive = CLineInput::GetActiveInput() != nullptr;
	// 社区卡片与好友分类共用同一条 0.15s 本地缓动：只有交互趟推进状态，
	// 背景/测量趟只读，避免同一帧多趟渲染把展开动画提前推到终点。
	static SLocalEasedProgress s_CommunitiesFilterExpand;
	const int64_t CommunitiesNow = time_get();
	const int64_t CommunitiesFreq = std::max<int64_t>(1, time_freq());
	const float CommunitiesExpandTarget = g_Config.m_QmBrowserCommunitiesCollapsed != 0 ? 0.0f : 1.0f;
	if(LocalEasedProgressShouldRetarget(!Ui()->RenderOnly(), s_CommunitiesFilterExpand.m_To, CommunitiesExpandTarget))
		s_CommunitiesFilterExpand.Retarget(CommunitiesExpandTarget, CommunitiesNow, CommunitiesFreq);
	const bool CommunitiesExpandMotion = g_Config.m_QmUiMotionLevel > 0 && !Ui()->MeasurementOnly();
	const float CommunitiesExpandT = CommunitiesExpandMotion ? s_CommunitiesFilterExpand.Current(CommunitiesNow, CommunitiesFreq) : CommunitiesExpandTarget;
	// 切换服务器确认的结果：确认后按 Connect() 记下的地址连过去；
	// 取消、或被页面切换收掉时只清状态，不动当前连接。
	if(s_SwitchServerPending)
	{
		if(s_SwitchServerConfirm.m_Result == CUi::SConfirmPopupContext::CONFIRMED)
		{
			s_SwitchServerPending = false;
			Client()->Connect(m_aNextServer);
		}
		else if(s_SwitchServerConfirm.m_Result == CUi::SConfirmPopupContext::CANCELED || !Ui()->IsPopupOpen(&s_SwitchServerConfirm))
		{
			s_SwitchServerPending = false;
		}
	}

	// 面板颜色自行处理透明度，不再整体缩放独立配置的按钮和输入框。
	// 首次打开菜单时先复用现有 community 选择结果。缓存哈希、过滤器重建
	// 和列表刷新放到下一帧，避免 ESC 首帧同步执行后台元数据整理。
	if(m_MenuOpenFrame > 0)
		UpdateCommunityCache(false);

	switch(g_Config.m_UiPage)
	{
	case PAGE_INTERNET:
		GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_BROWSER_INTERNET);
		break;
	case PAGE_LAN:
		GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_BROWSER_LAN);
		if(m_ForceRefreshLanPage)
		{
			RefreshBrowserTab(true);
			m_ForceRefreshLanPage = false;
		}
		break;
	case PAGE_FAVORITES:
	case PAGE_FAVORITE_MAPS:
		GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_BROWSER_FAVORITES);
		break;
	case PAGE_FAVORITE_COMMUNITY_1:
	case PAGE_FAVORITE_COMMUNITY_2:
	case PAGE_FAVORITE_COMMUNITY_3:
	case PAGE_FAVORITE_COMMUNITY_4:
	case PAGE_FAVORITE_COMMUNITY_5:
		GameClient()->m_MenuBackground.ChangePosition(g_Config.m_UiPage - PAGE_FAVORITE_COMMUNITY_1 + CMenuBackground::POS_BROWSER_CUSTOM0);
		break;
	default:
		dbg_assert_failed("ui_page invalid for RenderServerbrowser: %d", g_Config.m_UiPage);
	}

	// clang-format off
	/*
		+---------------------------+ +---communities---+
		|                           | |                 |
		|                           | +------tabs-------+
		|       server list         | |                 |
		|                           | |      tool       |
		|                           | |      box        |
		+---------------------------+ |                 |
		        status box            +-----------------+
	*/
	// clang-format on

	(void)DrawBackground;
	// 主 TAB（Internet/LAN/收藏/社区页）切换横滑：在分支之前读一次，
	// 收藏地图页也走同一条过渡，不再提前 return 跳过动画。
	const float PageTransitionStrength = ReadUiSwitchAnimation(UiAnimNodeKey("browser_page_switch"));
	const bool PageTransitionActive = PageTransitionStrength > 0.0f && m_BrowserTabTransitionDirection != 0.0f;
	if(g_Config.m_UiPage == PAGE_FAVORITE_MAPS)
	{
		AddMenuHitRegion(MainView);
		// 新 UI：面板直接对齐全局安全区边缘（距窗口 8px 统一基准），
		// 垂直不额外内缩，面板顶边与其他页面的卡片同线。
		CUIRect Workspace = MainView;
		CUIRect WorkspaceClip = MainView;
		CUiScopedPointerInputSuppression ContentInputSuppression(Ui(), PageTransitionActive);
		if(PageTransitionActive)
		{
			ApplyUiSwitchOffset(Workspace, PageTransitionStrength, m_BrowserTabTransitionDirection, false, 0.08f, 24.0f, 120.0f);
			Ui()->ClipEnable(&WorkspaceClip);
		}
		RenderServerbrowserFavoriteMaps(Workspace);
		if(PageTransitionActive)
		{
			Ui()->ClipDisable();
			const float PageTransitionAlpha = UiSwitchAnimationAlpha(PageTransitionStrength);
			if(PageTransitionAlpha > 0.0f)
				DrawUiSwitchTransitionOverlay(MainView, BrowserOpacityColor(ColorRGBA(0.0f, 0.0f, 0.0f, PageTransitionAlpha)));
		}
		return;
	}

	const CUIRect View = MainView;
	AddMenuHitRegion(View);
	// 状态栏提示行已删除，列表/状态栏分割按「无提示行」算（见 RenderServerbrowserStatusBox 上方的说明）。
	const SQmBrowserPanelLayout PanelLayout = QmBrowserPanelLayout(View, false);
	PanelLayout.m_List.Draw(BrowserPanelColor(), IGraphics::CORNER_ALL, ui_token::radius::CARD);
	PanelLayout.m_Status.Draw(BrowserPanelElevatedColor(), IGraphics::CORNER_ALL, ui_token::radius::CARD);
	if(PanelLayout.m_Toolbox.w > 0.0f)
		PanelLayout.m_Toolbox.Draw(BrowserPanelColor(), IGraphics::CORNER_ALL, ui_token::radius::CARD);
	const CUIRect ServerListBase = PanelLayout.m_ListContent;
	const CUIRect StatusBox = PanelLayout.m_StatusViewport;
	const CUIRect ToolBoxBase = PanelLayout.m_ToolboxContent;
	QmOnboardingSetAnchor(qm_onboarding::TARGET_BROWSER_LIST, ServerListBase);
	QmOnboardingSetAnchor(qm_onboarding::TARGET_BROWSER_FILTERS, ToolBoxBase);
	// 内容按方向偏移归位，列表自身再叠整列淡入。
	const float TransitionStrength = PageTransitionStrength;
	const bool TransitionActive = PageTransitionActive;
	const float TransitionAlpha = UiSwitchAnimationAlpha(TransitionStrength);
	float TransitionOffset = 0.0f;
	if(TransitionActive)
		TransitionOffset = TransitionStrength * std::clamp(ServerListBase.w * 0.08f, 24.0f, 120.0f) * m_BrowserTabTransitionDirection;

	bool WasListboxItemActivated = false;
	if(ServerListBase.w > 0.0f && ServerListBase.h > ms_ListheaderHeight)
	{
		CUiScopedSurfaceText SurfaceText(TextRender(), BrowserPanelColor());
		CUIRect ServerList = ServerListBase;
		CUiScopedPointerInputSuppression ContentInputSuppression(Ui(), TransitionActive);
		if(TransitionActive)
		{
			ServerList.x += TransitionOffset;
			Ui()->ClipEnable(&ServerListBase);
		}
		RenderServerbrowserServerList(ServerList, WasListboxItemActivated);
		if(TransitionActive)
		{
			Ui()->ClipDisable();
			if(TransitionAlpha > 0.0f)
				DrawUiSwitchTransitionOverlay(ServerListBase, BrowserOpacityColor(ColorRGBA(0.0f, 0.0f, 0.0f, TransitionAlpha)));
		}
	}

	if(ToolBoxBase.w > 0.0f && ToolBoxBase.h > 0.0f)
	{
		CUiScopedSurfaceText SurfaceText(TextRender(), BrowserPanelColor());
		CUIRect ToolBox = ToolBoxBase;

		if(g_Config.m_UiPage == PAGE_INTERNET || g_Config.m_UiPage == PAGE_FAVORITES)
		{
			CUIRect CommunityFilter;
			// 社区卡片 = 标题 + 整数行（胶囊行行高 + 半档行距），末行完整可见；
			// 展开进度同时驱动卡片高度与内容裁剪，收起后只保留标题行。
			ToolBox.HSplitTop(ServerBrowserCommunitiesFilterHeight(CommunitiesExpandT), &CommunityFilter, &ToolBox);
			ToolBox.HSplitTop(8.0f, nullptr, &ToolBox);
			RenderServerbrowserCommunitiesFilter(CommunityFilter, CommunitiesExpandT);
		}

		CUIRect TabBar;
		ToolBox.HSplitTop(24.0f, &TabBar, &ToolBox);
		RenderServerbrowserTabBar(TabBar);

		// 右栏页签（筛选/信息/好友）切换横滑：只动内容区，页签条保持稳定。
		// 检测放在页签条渲染之后：点击与键盘 Tab 都在那一步改页。
		static int s_PrevToolboxPage = UI_TOOLBOX_PAGE_FILTERS;
		if(g_Config.m_UiToolboxPage != s_PrevToolboxPage)
		{
			m_BrowserToolboxTransitionDirection = ResolveUiSwitchDirection(GameClient()->UiRuntimeV2()->AnimRuntime(), UiAnimNodeKey("browser_toolbox_tab_switch"), m_BrowserToolboxTransitionDirection, g_Config.m_UiToolboxPage > s_PrevToolboxPage ? 1.0f : -1.0f);
			TriggerUiSwitchAnimation(UiAnimNodeKey("browser_toolbox_tab_switch"), ui_token::motion::TAB_SWITCH.m_DurationSec);
			s_PrevToolboxPage = g_Config.m_UiToolboxPage;
		}
		const float ToolboxTransitionStrength = ReadUiSwitchAnimation(UiAnimNodeKey("browser_toolbox_tab_switch"));
		const bool ToolboxTransitionActive = ToolboxTransitionStrength > 0.0f && m_BrowserToolboxTransitionDirection != 0.0f;
		const float ToolboxTransitionAlpha = UiSwitchAnimationAlpha(ToolboxTransitionStrength);
		CUIRect AnimatedToolBox = ToolBox;
		CUiScopedPointerInputSuppression ToolboxInputSuppression(Ui(), ToolboxTransitionActive);
		if(ToolboxTransitionActive)
		{
			ApplyUiSwitchOffset(AnimatedToolBox, ToolboxTransitionStrength, m_BrowserToolboxTransitionDirection, false, 0.08f, 24.0f, 120.0f);
			Ui()->ClipEnable(&ToolBox);
		}
		RenderServerbrowserToolBox(AnimatedToolBox);
		if(ToolboxTransitionActive)
		{
			Ui()->ClipDisable();
			if(ToolboxTransitionAlpha > 0.0f)
				DrawUiSwitchTransitionOverlay(ToolBox, BrowserOpacityColor(ColorRGBA(0.0f, 0.0f, 0.0f, ToolboxTransitionAlpha)));
		}
	}

	CUiScopedSurfaceText SurfaceText(TextRender(), BrowserPanelElevatedColor());
	RenderServerbrowserStatusBox(StatusBox, WasListboxItemActivated, TextInputWasActive || CLineInput::GetActiveInput() != nullptr);
}

template<typename F>
bool CMenus::PrintHighlighted(const char *pName, F &&PrintFn)
{
	const char *pStr = g_Config.m_BrFilterString;
	char aFilterStr[sizeof(g_Config.m_BrFilterString)];
	char aFilterStrTrimmed[sizeof(g_Config.m_BrFilterString)];
	while((pStr = str_next_token(pStr, IServerBrowser::SEARCH_EXCLUDE_TOKEN, aFilterStr, sizeof(aFilterStr))))
	{
		str_copy(aFilterStrTrimmed, str_utf8_skip_whitespaces(aFilterStr));
		str_utf8_trim_right(aFilterStrTrimmed);
		// highlight the parts that matches
		const char *pFilteredStr;
		int FilterLen = str_length(aFilterStrTrimmed);
		if(FilterLen == 0)
			continue;
		if(FilterLen >= 2 && aFilterStrTrimmed[0] == '"' && aFilterStrTrimmed[FilterLen - 1] == '"')
		{
			aFilterStrTrimmed[FilterLen - 1] = '\0';
			pFilteredStr = str_comp(pName, &aFilterStrTrimmed[1]) == 0 ? pName : nullptr;
			FilterLen -= 2;
		}
		else
		{
			const char *pFilteredStrEnd;
			pFilteredStr = str_utf8_find_nocase(pName, aFilterStrTrimmed, &pFilteredStrEnd);
			if(pFilteredStr != nullptr && pFilteredStrEnd != nullptr)
				FilterLen = pFilteredStrEnd - pFilteredStr;
		}
		if(pFilteredStr && FilterLen > 0)
		{
			PrintFn(pFilteredStr, FilterLen);
			return true;
		}
	}
	return false;
}

CTeeRenderInfo CMenus::GetTeeRenderInfo(vec2 Size, const char *pSkinName, bool CustomSkinColors, int CustomSkinColorBody, int CustomSkinColorFeet) const
{
	CTeeRenderInfo TeeInfo;
	TeeInfo.Apply(GameClient()->m_Skins.Find(pSkinName));
	TeeInfo.ApplyColors(CustomSkinColors, CustomSkinColorBody, CustomSkinColorFeet);
	TeeInfo.m_Size = std::min(Size.x, Size.y);
	return TeeInfo;
}

void CMenus::ConchainFriendlistUpdate(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	pfnCallback(pResult, pCallbackUserData);
	CMenus *pThis = ((CMenus *)pUserData);
	if(pResult->NumArguments() >= 1 && (pThis->Client()->State() == IClient::STATE_OFFLINE || pThis->Client()->State() == IClient::STATE_ONLINE))
	{
		pThis->FriendlistOnUpdate();
		pThis->Client()->ServerBrowserUpdate();
	}
}

void CMenus::ConchainFavoritesUpdate(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	pfnCallback(pResult, pCallbackUserData);
	if(pResult->NumArguments() >= 1 && g_Config.m_UiPage == PAGE_FAVORITES)
		((CMenus *)pUserData)->ServerBrowser()->Refresh(IServerBrowser::TYPE_FAVORITES);
}

void CMenus::ConchainCommunitiesUpdate(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	pfnCallback(pResult, pCallbackUserData);
	CMenus *pThis = static_cast<CMenus *>(pUserData);
	if(pResult->NumArguments() >= 1 && (g_Config.m_UiPage == PAGE_INTERNET || g_Config.m_UiPage == PAGE_FAVORITES || (g_Config.m_UiPage >= PAGE_FAVORITE_COMMUNITY_1 && g_Config.m_UiPage <= PAGE_FAVORITE_COMMUNITY_5)))
	{
		pThis->UpdateCommunityCache(true);
		pThis->Client()->ServerBrowserUpdate();
	}
}

void CMenus::ConchainUiPageUpdate(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	pfnCallback(pResult, pCallbackUserData);
	CMenus *pThis = static_cast<CMenus *>(pUserData);
	if(pResult->NumArguments() >= 1)
	{
		if(g_Config.m_UiPage >= PAGE_FAVORITE_COMMUNITY_1 && g_Config.m_UiPage <= PAGE_FAVORITE_COMMUNITY_5 &&
			(size_t)(g_Config.m_UiPage - PAGE_FAVORITE_COMMUNITY_1) >= pThis->ServerBrowser()->FavoriteCommunities().size())
		{
			// Reset page to internet when there is no favorite community for this page.
			g_Config.m_UiPage = PAGE_INTERNET;
		}

		pThis->SetMenuPage(g_Config.m_UiPage);
	}
}

void CMenus::UpdateCommunityCache(bool Force)
{
	if(g_Config.m_UiPage >= PAGE_FAVORITE_COMMUNITY_1 && g_Config.m_UiPage <= PAGE_FAVORITE_COMMUNITY_5 &&
		(size_t)(g_Config.m_UiPage - PAGE_FAVORITE_COMMUNITY_1) >= ServerBrowser()->FavoriteCommunities().size())
	{
		// Reset page to internet when there is no favorite community for this page,
		// i.e. when favorite community is removed via console while the page is open.
		// This also updates the community cache because the page is changed.
		SetMenuPage(PAGE_INTERNET);
	}
	else
	{
		ServerBrowser()->CommunityCache().Update(Force);
		// 社区数据刷新后，把国家筛选名单与新出现的可选国家对齐，避免"只看某几个国家"的结果漂移。
		auto *pServerBrowser = dynamic_cast<CServerBrowser *>(ServerBrowser());
		if(pServerBrowser != nullptr && pServerBrowser->CountriesFilter().AutoExcludeNewCountries())
		{
			Client()->ServerBrowserUpdate();
		}
	}
}
