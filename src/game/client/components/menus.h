/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_MENUS_H
#define GAME_CLIENT_COMPONENTS_MENUS_H

#include <base/bytes.h>
#include <base/system.h>
#include <base/types.h>
#include <base/vmath.h>

#include <engine/client/gpu_upload_limiter.h>
#include <engine/console.h>
#include <engine/demo.h>
#include <engine/friends.h>
#include <engine/image.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>
#include <engine/shared/jobs.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <generated/client_data.h>

#include <game/client/QmUi/AssetsEditorInput.h>
#include <game/client/QmUi/AudioPackEditorInput.h>
#include <game/client/QmUi/MapTagsPanel.h>
#include <game/client/QmUi/QmAuthorName.h>
#include <game/client/QmUi/QmAuthorTee.h>
#include <game/client/QmUi/QmCardRegistry.h>
#include <game/client/QmUi/QmDemoExport.h>
#include <game/client/QmUi/QmIslandNotice.h>
#include <game/client/QmUi/QmListEntryAnimation.h>
#include <game/client/QmUi/QmLocalizedLabels.h>
#include <game/client/QmUi/QmPlayersMenu.h>
#include <game/client/QmUi/QmScreenshotEditor.h>
#include <game/client/QmUi/QmScroll.h>
#include <game/client/QmUi/QmSearchHeader.h>
#include <game/client/QmUi/QmSearchMascot.h>
#include <game/client/QmUi/QmSeasonalSidebar.h>
#include <game/client/QmUi/QmUiPerf.h>
#include <game/client/QmUi/QmVoteMenu.h>
#include <game/client/QmUi/SettingsCardDeck.h>
#include <game/client/QmUi/SettingsChoice.h>
#include <game/client/QmUi/SettingsColorPicker.h>
#include <game/client/QmUi/SettingsTextPlanUnits.h>
#include <game/client/QmUi/SettingsTextPrewarm.h>
#include <game/client/QmUi/SettingsToggleGrid.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiNavigation.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/component.h>
#include <game/client/components/assets_resource_registry.h>
#include <game/client/components/community_icons.h>
#include <game/client/components/mapimages.h>
#include <game/client/components/menus_close_reset_gate.h>
#include <game/client/components/menus_ingame_touch_controls.h>
#include <game/client/components/menus_settings_controls.h>
#include <game/client/components/menus_start.h>
#include <game/client/components/qmclient/audio_pack_candidates.h>
#include <game/client/components/qmclient/audio_pack_catalog.h>
#include <game/client/components/qmclient/browser_friend_list.h>
#include <game/client/components/qmclient/browser_map_preview.h>
#include <game/client/components/qmclient/demo_clips.h>
#include <game/client/components/qmclient/demo_list_job.h>
#include <game/client/components/qmclient/local_save_display.h>
#include <game/client/components/qmclient/map_difficulty_catalog.h>
#include <game/client/components/qmclient/map_preview_panel.h>
#include <game/client/components/qmclient/map_vote_difficulty.h>
#include <game/client/components/qmclient/media_paths.h>
#include <game/client/components/qmclient/menu_hit_regions.h>
#include <game/client/components/qmclient/onboarding_ui.h>
#include <game/client/components/qmclient/online_replay_player.h>
#include <game/client/components/qmclient/pose_map.h>
#include <game/client/components/qmclient/qm_map_upload.h>
#include <game/client/components/qmclient/screenshot_manager.h>
#include <game/client/components/qmclient/settings_asset_memory.h>
#include <game/client/components/qmclient/settings_perf_windows.h>
#include <game/client/components/qmclient/translate/translate_probe.h>
#include <game/client/components/section_loader.h>
#include <game/client/components/settings_resource_jobs.h>
#include <game/client/components/skins7.h>
#include <game/client/components/tclient/warlist.h>
#include <game/client/frame_scheduler.h>
#include <game/client/lineinput.h>
#include <game/client/qm_icon.h>
#include <game/client/ui.h>
#include <game/client/ui_listbox.h>
#include <game/voting.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <deque>
#include <functional>
#include <initializer_list>
#include <memory>
#include <new>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
struct CDataSprite;

class IHttpRequest;
class CChat;
struct SSettingsTextPlanProgressView;
struct SQmFriendCodeUiState;
struct SQmFriendGreetingUiState;
namespace qm_card_registry
{
	struct SCardNavigationTarget;
}
// 卡片目录的受控渲染入口：卡片模块是独立文件，不能触达 CMenus 私有内容函数，
// 故在此前向声明并授予友元，只开放 QmCardRenderHook 显式列出的那组助手。
namespace qm_card_catalog
{
	struct QmCardRenderHook;
	struct SQmCardBuildContext;
	struct STClientCardResult;
	enum class ETClientCardPass;
}

inline bool QmTextMatchesIncludeExcludeFilter(const char *pText, const char *pInclude, const char *pExclude)
{
	if(pText == nullptr)
		return false;
	const bool Includes = pInclude == nullptr || pInclude[0] == '\0' || str_utf8_find_nocase(pText, pInclude) != nullptr;
	const bool Excludes = pExclude != nullptr && pExclude[0] != '\0' && str_utf8_find_nocase(pText, pExclude) != nullptr;
	return Includes && !Excludes;
}

// IDs of the tabs in the Assets menu
enum
{
	ASSETS_TAB_ENTITIES = 0,
	ASSETS_TAB_GAME = 1,
	ASSETS_TAB_EMOTICONS = 2,
	ASSETS_TAB_PARTICLES = 3,
	ASSETS_TAB_HUD = 4,
	ASSETS_TAB_GUI_CURSOR = 5,
	ASSETS_TAB_ARROW = 6,
	ASSETS_TAB_STRONG_WEAK = 7,
	ASSETS_TAB_ENTITY_BG = 8,
	ASSETS_TAB_EXTRAS = 9,
	NUMBER_OF_ASSETS_TABS = 10,
};

// 导航胶囊行高与内容缩放：主菜单导航栏（离线/在线）与游戏内浏览页服务器导航栏
// 共用同一组尺寸，保证上下两排胶囊导航观感一致。
// 与页签胶囊同高同号：ui_token::settings::TAB_HEIGHT(26)，导航选中滑块与页签滑块上下对齐。
inline constexpr float MENU_MENUBAR_CAPSULE_ROW_HEIGHT_NEW = 26.0f;
inline constexpr float MENU_MENUBAR_CONTENT_SCALE_NEW = 1.10f;

class CUIRect;
enum class EQmIcon;
struct IUiContext;
struct SCardMotionSpec;
struct SSettingsCardDeckVisualOptions;
enum class EQmChatGradientRole;
struct SQmGradientGeometryBinding;
struct SQmGradientGeometryState;
struct SQmGradientPaletteStops;
struct SQmGradientPaletteRowLayout;

class CMenus;
class CSettingsContentLayoutFlow;
class CMenusSettingsControls;

class CMenus : public CComponent
{
	friend class CMenusSettingsControls;
	friend class CQmScreenshotEditor;
	static ColorRGBA ms_GuiColor;
	static ColorRGBA ms_ColorTabbarInactiveOutgame;
	static ColorRGBA ms_ColorTabbarActiveOutgame;
	static ColorRGBA ms_ColorTabbarHoverOutgame;
	static ColorRGBA ms_ColorTabbarInactiveIngame;
	static ColorRGBA ms_ColorTabbarActiveIngame;
	static ColorRGBA ms_ColorTabbarHoverIngame;
	static ColorRGBA ms_ColorTabbarInactive;
	static ColorRGBA ms_ColorTabbarActive;
	static ColorRGBA ms_ColorTabbarHover;

public:
	// QmUi 卡片辅助代码不是 CMenus 的友元；把基类的组件访问器提升为 public，
	// 避免目录选择器为了读取 Storage/Ui 而复制一份设置页上下文。
	using CComponentInterfaces::Client;
	using CComponentInterfaces::ConfigManager;
	using CComponentInterfaces::GameClient;
	using CComponentInterfaces::Storage;
	using CComponentInterfaces::TextRender;
	using CComponentInterfaces::Ui;
	IUiContext QmSettingsUiContext(const char *pScope, float UiScale = 1.0f) { return SettingsUiContext(pScope, UiScale); }
	SSettingsContentMetrics QmCurrentSettingsContentMetrics() const { return CurrentSettingsContentMetrics(); }

	int DoButton_Toggle(const void *pId, int Checked, const CUIRect *pRect, bool Active, unsigned Flags = BUTTONFLAG_LEFT) const;
	int DoButton_Menu(CButtonContainer *pButtonContainer, const char *pText, int Checked, const CUIRect *pRect, unsigned Flags = BUTTONFLAG_LEFT, const char *pImageName = nullptr, int Corners = IGraphics::CORNER_ALL, float Rounding = ui_token::radius::BASE, float FontFactor = 0.0f, ColorRGBA Color = ColorRGBA(1.0f, 1.0f, 1.0f, 0.5f), CUIElement *pTextUiElement = nullptr, float TextFontSize = -1.0f, const CUIRect *pUnscaledRect = nullptr, const ColorRGBA *pSurfaceColor = nullptr);
	// 主菜单插画的两张纹理：未悬浮（灰版）/ 悬浮（彩版）。找不到同名插画时返回无效句柄。
	// 给 QmUi 组件用——它们拿不到 CMenuImage，只认纹理句柄。
	void MenuImageTextures(const char *pName, IGraphics::CTextureHandle *pIdle, IGraphics::CTextureHandle *pHover);
	// 带图菜单按钮的文字字号（MenuButtonTextRect + 字体高度系数）。分段按钮要跟同一排的
	// 单按钮同字号时用它，不要各自抄公式。
	float MenuButtonLabelSize(const CUIRect &Rect, float FontFactor = 0.5f) const;
	int DoButton_Menu_QmIcon(CButtonContainer *pButtonContainer, EQmIcon Icon, const char *pFallbackIcon, int Checked, const CUIRect *pRect, unsigned Flags = BUTTONFLAG_LEFT, const char *pImageName = nullptr, int Corners = IGraphics::CORNER_ALL, float Rounding = ui_token::radius::BASE, float FontFactor = 0.0f, ColorRGBA Color = ColorRGBA(1.0f, 1.0f, 1.0f, 0.5f), CUIElement *pTextUiElement = nullptr, float TextFontSize = -1.0f, std::optional<bool> HoveredOverride = std::nullopt);
	int DoButton_MenuTab(CButtonContainer *pButtonContainer, const char *pText, int Checked, const CUIRect *pRect, int Corners, SUIAnimator *pAnimator = nullptr, const ColorRGBA *pDefaultColor = nullptr, const ColorRGBA *pActiveColor = nullptr, const ColorRGBA *pHoverColor = nullptr, float EdgeRounding = 10.0f, const CCommunityIcon *pCommunityIcon = nullptr, CUIElement *pTextUiElement = nullptr, float FontSize = -1.0f, bool CapsuleTab = false);
	int DoButton_MenuTab_QmIcon(CButtonContainer *pButtonContainer, EQmIcon Icon, const char *pFallbackIcon, int Checked, const CUIRect *pRect, int Corners, SUIAnimator *pAnimator = nullptr, const ColorRGBA *pDefaultColor = nullptr, const ColorRGBA *pActiveColor = nullptr, const ColorRGBA *pHoverColor = nullptr, float EdgeRounding = 10.0f, const CCommunityIcon *pCommunityIcon = nullptr, CUIElement *pTextUiElement = nullptr, float FontSize = -1.0f, bool CapsuleTab = false);
	int DoMenuTabV2(CButtonContainer *pButtonContainer, const char *pText, bool Active, const CUIRect *pRect, int Corners = IGraphics::CORNER_T, const ColorRGBA *pCustomDefault = nullptr, const ColorRGBA *pCustomActive = nullptr, const ColorRGBA *pCustomHover = nullptr, const CCommunityIcon *pCommunityIcon = nullptr, CUIElement *pTextUiElement = nullptr, float ContentScale = 1.0f, bool CapsuleTab = false);
	int DoMenuTabV2_QmIcon(CButtonContainer *pButtonContainer, EQmIcon Icon, const char *pFallbackIcon, bool Active, const CUIRect *pRect, int Corners = IGraphics::CORNER_T, const ColorRGBA *pCustomDefault = nullptr, const ColorRGBA *pCustomActive = nullptr, const ColorRGBA *pCustomHover = nullptr, const CCommunityIcon *pCommunityIcon = nullptr, CUIElement *pTextUiElement = nullptr, float ContentScale = 1.0f, bool CapsuleTab = false);
	// 胶囊 Tabbar 的公共零件：绘制上下文（只要 Ui 与动画运行时）与配色。
	// 页面调用点用 TabBarUiContext + ui_widget::CapsuleTabBarChrome 画容器与滑块。
	IUiContext TabBarUiContext() const;
	// 设置页内的胶囊配色：容器是卡片，胶囊只当滑块轨道（比卡片深一档），
	// 滑块与文字按卡片表面明暗自适应。
	ui_widget::SCapsuleTabBarStyle SettingsCapsuleTabBarStyle() const;
	// 主导航胶囊配色（主菜单导航栏与游戏内浏览页服务器导航栏共用）：
	// 容器是悬浮表面本体（与 BrowserPanelColor(1.0f) 同源，非压暗轨道），
	// 滑块与文字按该表面明暗自适应。
	ui_widget::SCapsuleTabBarStyle MenuCapsuleTabBarStyle() const;
	// 通用胶囊配色：轨道在给定容器表面上压一层暗色，滑块与文字按该表面明暗自适应。
	ui_widget::SCapsuleTabBarStyle CapsuleTabBarStyleFor(const ColorRGBA &SurfaceColor) const;
	// 多选一胶囊选择器：槽位在 Segments 内均分，先画容器与滑块，再画文字。
	// 返回点击后的新下标，无点击返回 Current；缺省配色使用 SettingsCapsuleTabBarStyle()。
	int DoSegmentedChoice(CButtonContainer *pButtons, const char *const *ppLabels, int Count, int Current, const CUIRect &Segments, float Rounding = 5.0f, const ui_widget::SCapsuleTabBarStyle *pCapsuleStyle = nullptr, float FontSize = -1.0f, const void *pConfigValue = nullptr, const void *pSecondConfigValue = nullptr, bool AllowDropdown = true);
	// 页面导航按下时先更新选择；复用多选一布局和窄窗口下拉退路。
	int DoNavigationTabs(CButtonContainer *pButtons, const char *const *ppLabels, int Count, int Current, const CUIRect &Segments, float Rounding = 5.0f, const ui_widget::SCapsuleTabBarStyle *pCapsuleStyle = nullptr, float FontSize = -1.0f);
	// 收藏地图页与统计数据页共用的工作区页签：收藏地图 / 地图游玩历史 / 本地存档 / 统计数据。
	// FontSize <= 0 时按行高反推；两个调用点显式传设置页页签字号，两页顶部一致。
	int DoMapWorkspaceTabs(const CUIRect &Segments, float Rounding, int CurrentTab, float FontSize = -1.0f);
	// 旧内容退场完成后落到目标页签（或统计页），并触发新内容入场。
	void CommitMapWorkspaceTab(int TargetTab);
	int MapWorkspaceTab();
	ColorRGBA MenuPanelColor(float AlphaScale = 1.0f) const;
	ColorRGBA MenuPanelElevatedColor(float AlphaScale = 1.0f) const;
	ColorRGBA BrowserPanelColor(float AlphaScale = 1.0f) const;
	ColorRGBA BrowserPanelElevatedColor(float AlphaScale = 1.0f) const;
	ColorRGBA SettingsTabbarColor(float AlphaScale = 1.0f) const;
	ColorRGBA QmMenuTabDefaultColor() const;
	ColorRGBA QmMenuTabActiveColor() const;
	ColorRGBA QmMenuMenubarHoverColor() const;
	// 菜单页签是悬浮胶囊，内容面板使用四角圆角。
	int MenuShellCorners() const;

	int DoButton_CheckBox_Common(const void *pId, const char *pText, const char *pBoxText, const CUIRect *pRect, unsigned Flags, bool ProcessInput = true);
	int DoButton_CheckBox(const void *pId, const char *pText, int Checked, const CUIRect *pRect, float BodySize = -1.0f);
	int DoButton_CheckBox_Number(const void *pId, const char *pText, int Checked, const CUIRect *pRect);

	bool DoSliderWithScaledValue(const void *pId, int *pOption, const CUIRect *pRect, const char *pStr, int Min, int Max, int Scale, const IScrollbarScale *pScale, unsigned Flags = 0u, const char *pSuffix = "");
	bool DoLine_KeyReader(const CUIRect &View, CButtonContainer &ReaderButton, CButtonContainer &ClearButton, const char *pName, const char *pCommand, const SSettingsContentMetrics &Metrics);

private:
	int DoButton_MenuInternal(CButtonContainer *pButtonContainer, const char *pText, EQmIcon Icon, const char *pFallbackIcon, int Checked, const CUIRect *pRect, unsigned Flags, const char *pImageName, int Corners, float Rounding, float FontFactor, ColorRGBA Color, CUIElement *pTextUiElement, float TextFontSize, const IGraphics::CTextureHandle *pIconTexture = nullptr, const CUIRect *pUnscaledRect = nullptr, const ColorRGBA *pSurfaceColor = nullptr, std::optional<bool> HoveredOverride = std::nullopt);
	int DoMenuTabV2Internal(CButtonContainer *pButtonContainer, const char *pText, EQmIcon Icon, const char *pFallbackIcon, bool Active, const CUIRect *pRect, int Corners, const ColorRGBA *pCustomDefault, const ColorRGBA *pCustomActive, const ColorRGBA *pCustomHover, const CCommunityIcon *pCommunityIcon, CUIElement *pTextUiElement, float ContentScale, bool CapsuleTab = false);

	int DoButton_MenuTabInternal(CButtonContainer *pButtonContainer, const char *pText, EQmIcon Icon, const char *pFallbackIcon, int Checked, const CUIRect *pRect, int Corners, SUIAnimator *pAnimator, const ColorRGBA *pDefaultColor, const ColorRGBA *pActiveColor, const ColorRGBA *pHoverColor, float EdgeRounding, const CCommunityIcon *pCommunityIcon, CUIElement *pTextUiElement, float FontSize, bool CapsuleTab = false);

	IUiContext SettingsUiContext(const char *pScope, float UiScale = 1.0f);
	int DoSettingsDropDown(CUIRect *pRect, int CurSelection, const char *const *ppStrs, int Num, CUi::SDropDownState &State, CUi::SDropDownProperties Properties = {}, const void *pConfigValue = nullptr, const void *pSecondConfigValue = nullptr, const CUIRect *pHelpRect = nullptr);
	SCardMotionSpec SettingsCardMotionSpec() const;
	SSettingsCardDeckVisualOptions SettingsCardDeckVisualOptions() const;
	qm_card_order::CModel &SettingsCardOrderModel();
	qm_card_order::CModel &SettingsCardOrderModelForRenderPass();
	CSettingsCardDeck &SettingsCardDeckForRenderPass();
	void LoadSettingsCardOrderModel();
	bool SaveSettingsCardOrderModel();
	uint64_t UiAnimNodeKey(const char *pScope, uint64_t Id = 0) const;
	void TriggerUiSwitchAnimation(uint64_t NodeKey, float DurationSec = 0.18f) const;
	float ReadUiSwitchAnimation(uint64_t NodeKey) const;
	// 离场轨道：与入场共用 POS_X 衰减模型，曲线取传入的过渡（如 ui_token::motion::EXIT）。
	void TriggerUiMotionOut(uint64_t NodeKey, const SUiAnimTransition &Transition) const;
	float ReadUiMotionOut(uint64_t NodeKey) const;
	bool UiMotionOutActive(uint64_t NodeKey) const;
	float UiSwitchAnimationAlpha(float Strength) const;
	void DrawUiSwitchTransitionOverlay(const CUIRect &Rect, ColorRGBA Color) const;
	float ApplyUiSwitchOffset(CUIRect &View, float Strength, float Direction, bool Vertical, float RelativeOffset, float MinOffset, float MaxOffset) const;
	float ResolveMenuTabAnimationValue(const void *pButtonId, bool Active, float DurationSec = 0.10f) const;
	void InitSettingsTabLabelCache();
	void UpdateSettingsTabLabels();
	void PrepareSettingsTabLabelCache(float MainViewWidth, float TabBarWidth = -1.0f);
	void PrepareLanguagePageCache(float MainViewWidth, bool ForceComplete, const struct SSettingsContentMetrics *pMetrics = nullptr);
	void SplitSettingsScrollbarRects(const CUIRect &Rect, unsigned Flags, CUIRect *pLabelRect, CUIRect *pValueRect, CUIRect *pScrollBarRect) const;
	int DoButton_CheckBox_Common_WithLabelElement(const void *pId, const char *pText, const char *pBoxText, const CUIRect *pRect, unsigned Flags, CUIElement *pLabelElement, bool ProcessInput = true, float LabelFontSize = -1.0f, bool MarkedControl = false, const void *pConfigValue = nullptr);
	const char *TemporaryOverrideTooltip(const int *pValue) const;

	CUi::SColorPickerPopupContext m_ColorPickerPopupContext;
	std::unordered_map<const unsigned int *, SSettingsAlphaColorPickerState> m_SettingsAlphaColorPickerStates;
	ColorHSLA DoLine_ColorPicker(CButtonContainer *pResetId, const SSettingsContentMetrics &Metrics, CUIRect *pMainRect, const char *pText, unsigned int *pColorValue, ColorRGBA DefaultColor, bool ToggleSpacing = true, int *pToggleValue = nullptr, bool Alpha = false, bool TrailingSpacing = true, bool AlphaPercent = false);
	bool DoLine_AlphaColorPicker(CButtonContainer *pResetId, const SSettingsContentMetrics &Metrics, CUIRect *pMainRect, const char *pText, unsigned int *pColorValue, int *pOpacity, unsigned int DefaultColor, int DefaultOpacity);
	ColorHSLA DoLine_ColorPicker(CButtonContainer *pResetId, float LineSize, float LabelSize, float BottomMargin, CUIRect *pMainRect, const char *pText, unsigned int *pColorValue, ColorRGBA DefaultColor, bool ToggleSpacing = true, int *pToggleValue = nullptr, bool Alpha = false, bool AlphaPercent = false);
	ColorHSLA DoButton_ColorPicker(const CUIRect *pRect, unsigned int *pHslaColor, bool Alpha, bool AlphaPercent = false);
	ColorHSLA DoButton_ColorPickerLogic(const CUIRect *pRect, unsigned int *pHslaColor, bool Alpha, bool AlphaPercent = false);
	bool DoColorGradientPaletteRow(const CUIRect &Row, const SQmGradientPaletteStops &Stops, CButtonContainer *pAddButton, CButtonContainer *pRemoveButton, const SSettingsContentMetrics &Metrics, bool HasAlpha, bool ReadOnly, CUIRect *pPreview = nullptr);
	bool DoColorGradientPaletteRowInLayout(const SQmGradientPaletteRowLayout &Layout, const SQmGradientPaletteStops &Stops, CButtonContainer *pAddButton, CButtonContainer *pRemoveButton, const SSettingsContentMetrics &Metrics, bool HasAlpha, bool ReadOnly);
	bool DoColorGradientPalette(CUIRect *pView, unsigned *pBaseColor, char *pGradient, int GradientSize, CButtonContainer *pAddButton, CButtonContainer *pRemoveButton, unsigned *pColorValues, const SSettingsContentMetrics &Metrics, bool ToggleSpacing = false, bool BaseHasAlpha = false, CUIRect *pPreview = nullptr);
	bool DoMessageGradientLine(CUIRect *pView, int Tab, const char *pLabelTextId, const char *pLabel, unsigned *pBaseColor, char *pGradient, int GradientSize, ColorRGBA DefaultColor, CButtonContainer *pResetButton, CButtonContainer *pAddButton, CButtonContainer *pRemoveButton, unsigned *pColorValues, EQmChatGradientRole Role, float LineHeight = ui_token::settings::ROW_HEIGHT, float LineSpacing = ui_token::settings::ROW_GAP, float BodySize = ui_token::font::BODY, float ButtonHeight = -1.0f);
	bool DoColorGradientGeometry(CUIRect &Content, const SQmGradientGeometryBinding &Binding, SQmGradientGeometryState &State, const SSettingsContentMetrics &Metrics, float LabelWidth);
	void RenderQmChatGradientSettings(CUIRect &Content, const SSettingsContentMetrics &Metrics);

	void DoLaserPreview(const CUIRect *pRect, ColorHSLA OutlineColor, ColorHSLA InnerColor, int LaserType);
	int DoButton_GridHeader(const void *pId, const char *pText, int Checked, const CUIRect *pRect, bool Descending = false, int Align = TEXTALIGN_ML, const SLabelProperties &Props = {}) const;
	int DoButton_Favorite(const void *pButtonId, const void *pParentId, bool Checked, const CUIRect *pRect, float IconFontSize = 0.0f) const;
	// 好友爱心开关：仅在父行悬浮时淡入；好友实心、非好友空心，动画与社区收藏星同源。
	int DoButton_FriendHeart(const void *pButtonId, bool ParentHovered, bool Checked, const CUIRect *pDrawRect, const CUIRect *pHitRect, float IconBoxSize = 13.0f) const;

	bool m_SkinListScrollToSelected = false;
	int64_t m_TeeEntranceStartTime = 0;
	int m_TeeSettingsSubTab = TEE_TAB_TEE;
	std::optional<std::chrono::nanoseconds> m_SkinList7LastRefreshTime;
	std::optional<std::chrono::nanoseconds> m_SkinPartsList7LastRefreshTime;
	std::unordered_map<const void *, std::unique_ptr<ui_widget::SNumericFieldState>> m_vpSettingsNumericFieldStates;
	SUiTheme m_SettingsUiTheme;

	int m_DirectionQuadContainerIndex;
	int m_QmCardBgQuadContainerIndex = -1; // 栖梦侧栏卡片背景合批容器（DrawCall 合批：每帧 Reset+AddQuaps+Upload+RenderQuadContainer）

	// menus_settings_assets.cpp
public:
	// Async asset loading states
	enum EAssetLoadState
	{
		ASSET_LOAD_STATE_UNLOADED = 0,
		ASSET_LOAD_STATE_LOADING,
		ASSET_LOAD_STATE_MERGING,
		ASSET_LOAD_STATE_LOADED,
	};

	struct SSettingsAssetMergeEntry
	{
		char m_aName[IO_MAX_PATH_LENGTH];
		bool m_IsDir = false;
		EEntityBgHierarchyEntrySource m_Source = EEntityBgHierarchyEntrySource::LOCAL;
	};

	struct SSettingsAssetPendingMerge
	{
		int m_Tab = -1;
		int m_Generation = 0;
		size_t m_Cursor = 0;
		bool m_ListReady = false;
		std::vector<SSettingsAssetMergeEntry> m_vEntries;
	};

private:
	EAssetLoadState m_aAssetLoadStates[NUMBER_OF_ASSETS_TABS] = {
		ASSET_LOAD_STATE_UNLOADED,
		ASSET_LOAD_STATE_UNLOADED,
		ASSET_LOAD_STATE_UNLOADED,
		ASSET_LOAD_STATE_UNLOADED,
		ASSET_LOAD_STATE_UNLOADED,
		ASSET_LOAD_STATE_UNLOADED,
		ASSET_LOAD_STATE_UNLOADED,
		ASSET_LOAD_STATE_UNLOADED,
		ASSET_LOAD_STATE_UNLOADED,
		ASSET_LOAD_STATE_UNLOADED,
	};
	std::shared_ptr<IJob> m_apAssetLoadJobs[NUMBER_OF_ASSETS_TABS];
	std::chrono::nanoseconds m_aAssetLoadRetryAt[NUMBER_OF_ASSETS_TABS]{};
	SSettingsAssetPendingMerge m_aAssetPendingMerges[NUMBER_OF_ASSETS_TABS];
	int m_aAssetLoadGenerations[NUMBER_OF_ASSETS_TABS] = {};
	bool PublishSettingsAssetMergeEntries(int Tab, const std::vector<SSettingsAssetMergeEntry> &vEntries);
	void InvalidateSettingsAssetResourcePlan();
	void CancelLocalAssetPreview(int Tab, const char *pName);
	bool TryStartSettingsAssetListJob(int Tab);
	bool RecoverFailedSettingsAssetListJob(int Tab);
	int CurrentSettingsAssetsTab() const;

public:
	struct SCustomItem
	{
		enum EPreviewState
		{
			PREVIEW_STATE_UNLOADED = 0,
			PREVIEW_STATE_LOADING,
			PREVIEW_STATE_READY,
			PREVIEW_STATE_LOADED,
			PREVIEW_STATE_FAILED,
		};

		IGraphics::CTextureHandle m_RenderTexture;

		char m_aName[IO_MAX_PATH_LENGTH];
		char m_aDisplayName[IO_MAX_PATH_LENGTH] = "";
		char m_aAuthor[128] = "";
		std::shared_ptr<IJob> m_pDecodeJob;
		EPreviewState m_PreviewState = PREVIEW_STATE_UNLOADED;
		CImageInfo m_PreviewImage;
		CSettingsAssetMemoryLease m_MemoryLease;
		unsigned m_PreviewEpoch = 0;
		size_t m_PreviewListIndex = 0;
		size_t m_PreviewBytes = 0;
		int m_PreviewRequestedTextureSize = 0;
		size_t m_PreviewResidentBytes = 0;
		bool m_PreviewResized = false;
		bool m_PreviewHighPriority = false;

		SCustomItem() = default;

		SCustomItem(const SCustomItem &Other) :
			m_RenderTexture(Other.m_RenderTexture),
			m_pDecodeJob(Other.m_pDecodeJob),
			m_PreviewState(Other.m_PreviewState),
			m_PreviewEpoch(Other.m_PreviewEpoch),
			m_PreviewListIndex(Other.m_PreviewListIndex),
			m_PreviewBytes(Other.m_PreviewBytes),
			m_PreviewRequestedTextureSize(Other.m_PreviewRequestedTextureSize),
			m_PreviewResidentBytes(Other.m_PreviewResidentBytes),
			m_PreviewResized(Other.m_PreviewResized),
			m_PreviewHighPriority(Other.m_PreviewHighPriority)
		{
			str_copy(m_aName, Other.m_aName);
			str_copy(m_aDisplayName, Other.m_aDisplayName);
			str_copy(m_aAuthor, Other.m_aAuthor);
			if(Other.m_PreviewImage.m_pData != nullptr)
			{
				// 副本须先独立取得峰值额度，不能与原图共用一次像素记账。
				if(!(Other.m_MemoryLease.HasReservation() ? Other.m_MemoryLease.TryClone(m_MemoryLease) :
									    SettingsAssetMemoryTryAcquireImage(Other.m_PreviewImage, m_MemoryLease)))
					throw std::bad_alloc();
				m_PreviewImage = Other.m_PreviewImage.DeepCopy();
				if(m_PreviewImage.m_pData == nullptr)
					throw std::bad_alloc();
			}
		}

		SCustomItem &operator=(const SCustomItem &Other)
		{
			if(this == &Other)
				return *this;

			SCustomItem Candidate(Other);
			*this = std::move(Candidate);
			return *this;
		}

		SCustomItem(SCustomItem &&Other) noexcept = default;
		SCustomItem &operator=(SCustomItem &&Other) noexcept = default;

		~SCustomItem()
		{
			FreePreviewCpuImage();
		}

		void FreePreviewCpuImage() noexcept
		{
			m_PreviewImage.Free();
			m_MemoryLease.Reset();
		}

		// 压力回收只撤回 CPU 输入；已显示的纹理和驻留字节不参与退役。
		void DiscardPreviewCpuInput() noexcept
		{
			FreePreviewCpuImage();
			m_pDecodeJob.reset();
			m_PreviewState = m_RenderTexture.IsValid() ? PREVIEW_STATE_LOADED : PREVIEW_STATE_UNLOADED;
			m_PreviewEpoch = 0;
			m_PreviewListIndex = 0;
			m_PreviewBytes = 0;
			m_PreviewResized = false;
			m_PreviewHighPriority = false;
		}

		bool operator<(const SCustomItem &Other) const { return str_comp(m_aName, Other.m_aName) < 0; }
	};

	struct SCustomEntities : public SCustomItem
	{
		struct SEntitiesImage
		{
			IGraphics::CTextureHandle m_Texture;
		};
		SEntitiesImage m_aImages[MAP_IMAGE_MOD_TYPE_COUNT];

		void UnloadTextures(IGraphics *pGraphics)
		{
			auto SameTexture = [](const auto &Left, const auto &Right) {
				return Left.IsValid() && Right.IsValid() && Left.Id() == Right.Id() && Left.Generation() == Right.Generation();
			};
			for(auto &Image : m_aImages)
			{
				if(!Image.m_Texture.IsValid())
					continue;
				if(SameTexture(m_RenderTexture, Image.m_Texture))
					m_RenderTexture.Invalidate();
				for(auto &Other : m_aImages)
				{
					if(&Other != &Image && SameTexture(Other.m_Texture, Image.m_Texture))
						Other.m_Texture.Invalidate();
				}
				pGraphics->UnloadTexture(&Image.m_Texture);
				Image.m_Texture.Invalidate();
			}
			// 异步缩略图可能独立于旧实体图数组，不能在清表时丢掉其 owner。
			if(m_RenderTexture.IsValid())
				pGraphics->UnloadTexture(&m_RenderTexture);
			m_RenderTexture.Invalidate();
		}
	};

	struct SCustomGame : public SCustomItem
	{
	};

	struct SCustomEmoticon : public SCustomItem
	{
	};

	struct SCustomParticle : public SCustomItem
	{
	};

	struct SCustomHud : public SCustomItem
	{
	};

	struct SCustomExtras : public SCustomItem
	{
	};

	struct SCustomGuiCursor : public SCustomItem
	{
	};

	struct SCustomArrow : public SCustomItem
	{
	};

	struct SCustomStrongWeak : public SCustomItem
	{
	};

	struct SCustomEntityBg : public SCustomItem
	{
		bool m_IsDirectory = false;
	};

	enum
	{
		ASSETS_EDITOR_TYPE_GAME = 0,
		ASSETS_EDITOR_TYPE_EMOTICONS,
		ASSETS_EDITOR_TYPE_ENTITIES,
		ASSETS_EDITOR_TYPE_SKIN,
		ASSETS_EDITOR_TYPE_HUD,
		ASSETS_EDITOR_TYPE_PARTICLES,
		ASSETS_EDITOR_TYPE_GUI_CURSOR,
		ASSETS_EDITOR_TYPE_ARROW,
		ASSETS_EDITOR_TYPE_STRONG_WEAK,
		ASSETS_EDITOR_TYPE_EXTRAS,
		ASSETS_EDITOR_TYPE_COUNT,
	};

	struct SAssetsEditorAssetEntry
	{
		IGraphics::CTextureHandle m_PreviewTexture;
		int m_PreviewWidth = 0;
		int m_PreviewHeight = 0;
		char m_aName[64] = {0};
		char m_aPath[IO_MAX_PATH_LENGTH] = {0};
		bool m_IsDefault = false;
		bool m_PreviewLoaded = false;
	};

	enum
	{
		ASSETS_EDITOR_COLOR_BLEND_MULTIPLY = 0,
		ASSETS_EDITOR_COLOR_BLEND_NORMAL,
		ASSETS_EDITOR_COLOR_BLEND_SCREEN,
		ASSETS_EDITOR_COLOR_BLEND_OVERLAY,
		ASSETS_EDITOR_COLOR_BLEND_DARKEN,
		ASSETS_EDITOR_COLOR_BLEND_COLOR_BURN,
		ASSETS_EDITOR_COLOR_BLEND_LIGHTEN,
		ASSETS_EDITOR_COLOR_BLEND_COLOR_DODGE,
		ASSETS_EDITOR_COLOR_BLEND_SOFT_LIGHT,
		ASSETS_EDITOR_COLOR_BLEND_HARD_LIGHT,
		ASSETS_EDITOR_COLOR_BLEND_DIFFERENCE,
		ASSETS_EDITOR_COLOR_BLEND_EXCLUSION,
		ASSETS_EDITOR_COLOR_BLEND_HUE,
		ASSETS_EDITOR_COLOR_BLEND_SATURATION,
		ASSETS_EDITOR_COLOR_BLEND_COLOR,
		ASSETS_EDITOR_COLOR_BLEND_LUMINOSITY,
		ASSETS_EDITOR_COLOR_BLEND_COUNT,
	};

	struct SAssetsEditorPartSlot
	{
		int m_SpriteId = -1;
		int m_SourceSpriteId = -1;
		int m_Group = 0;
		int m_DstX = 0;
		int m_DstY = 0;
		int m_DstW = 0;
		int m_DstH = 0;
		int m_SrcX = 0;
		int m_SrcY = 0;
		int m_SrcW = 0;
		int m_SrcH = 0;
		unsigned int m_Color = color_cast<ColorHSLA>(ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f)).Pack(true);
		int m_ColorBlendMode = ASSETS_EDITOR_COLOR_BLEND_MULTIPLY;
		int m_BlendStrength = 100;
		char m_aFamilyKey[64] = {0};
		char m_aSourceAsset[64] = {0};

		bool UsesAssetRect(const char *pName) const
		{
			return str_comp(m_aSourceAsset, pName) == 0 && m_SrcX == m_DstX && m_SrcY == m_DstY && m_SrcW == m_DstW && m_SrcH == m_DstH;
		}

		bool IsResetTo(const char *pName) const
		{
			const SAssetsEditorPartSlot Defaults;
			return UsesAssetRect(pName) && m_SourceSpriteId == m_SpriteId && m_Color == Defaults.m_Color &&
			       m_ColorBlendMode == Defaults.m_ColorBlendMode && m_BlendStrength == Defaults.m_BlendStrength;
		}

		bool ResetTo(const char *pName)
		{
			if(IsResetTo(pName))
				return false;
			str_copy(m_aSourceAsset, pName);
			m_SourceSpriteId = m_SpriteId;
			m_SrcX = m_DstX;
			m_SrcY = m_DstY;
			m_SrcW = m_DstW;
			m_SrcH = m_DstH;
			const SAssetsEditorPartSlot Defaults;
			m_Color = Defaults.m_Color;
			m_ColorBlendMode = Defaults.m_ColorBlendMode;
			m_BlendStrength = Defaults.m_BlendStrength;
			return true;
		}
	};

	using SAudioPackSlot = qm_audio_pack::SSlot;

	using SAudioPackCandidateEntry = qm_audio_pack::SCandidateEntry;

	static void GetStrongWeakEditorGridSize(int &OutGridX, int &OutGridY)
	{
		OutGridX = 3;
		OutGridY = 1;
	}

	static std::vector<SAssetsEditorPartSlot> BuildStrongWeakEditorSlots(const char *pMainAssetName)
	{
		static const char *s_apFamilyKeys[] = {
			"strong_weak:top",
			"strong_weak:middle",
			"strong_weak:bottom",
		};

		std::vector<SAssetsEditorPartSlot> vSlots;
		int GridX = 0;
		int GridY = 0;
		GetStrongWeakEditorGridSize(GridX, GridY);
		vSlots.reserve(GridX);

		const char *pResolvedMainAssetName = pMainAssetName != nullptr ? pMainAssetName : "";
		for(int Index = 0; Index < GridX; ++Index)
		{
			SAssetsEditorPartSlot Slot;
			Slot.m_SpriteId = -1;
			Slot.m_SourceSpriteId = -1;
			Slot.m_Group = 0;
			Slot.m_DstX = Index;
			Slot.m_DstY = 0;
			Slot.m_DstW = 1;
			Slot.m_DstH = GridY;
			Slot.m_SrcX = Index;
			Slot.m_SrcY = 0;
			Slot.m_SrcW = 1;
			Slot.m_SrcH = GridY;
			str_copy(Slot.m_aFamilyKey, s_apFamilyKeys[Index], sizeof(Slot.m_aFamilyKey));
			str_copy(Slot.m_aSourceAsset, pResolvedMainAssetName, sizeof(Slot.m_aSourceAsset));
			vSlots.push_back(Slot);
		}

		return vSlots;
	}

	static std::vector<SAssetsEditorPartSlot> BuildSkinEditorSlots(const char *pMainAssetName)
	{
		struct SSkinSlotDef
		{
			const char *m_pFamilyKey;
			int m_X;
			int m_Y;
			int m_W;
			int m_H;
		};

		static const SSkinSlotDef s_aSlotDefs[] = {
			{"skin:body", 0, 0, 96, 96},
			{"skin:feet", 96, 0, 96, 96},
			{"skin:right_strip_0", 192, 0, 32, 32},
			{"skin:right_strip_1", 224, 0, 32, 32},
			{"skin:right_strip_2", 192, 32, 64, 32},
			{"skin:right_strip_3", 192, 64, 64, 32},
			{"skin:bottom_strip_0", 0, 96, 32, 32},
			{"skin:bottom_strip_1", 32, 96, 32, 32},
			{"skin:bottom_strip_2", 64, 96, 32, 32},
			{"skin:bottom_strip_3", 96, 96, 32, 32},
			{"skin:bottom_strip_4", 128, 96, 32, 32},
			{"skin:bottom_strip_5", 160, 96, 32, 32},
			{"skin:bottom_strip_6", 192, 96, 32, 32},
			{"skin:bottom_strip_7", 224, 96, 32, 32},
		};

		std::vector<SAssetsEditorPartSlot> vSlots;
		vSlots.reserve(sizeof(s_aSlotDefs) / sizeof(s_aSlotDefs[0]));

		const char *pResolvedMainAssetName = pMainAssetName != nullptr ? pMainAssetName : "";
		for(const auto &SlotDef : s_aSlotDefs)
		{
			SAssetsEditorPartSlot Slot;
			Slot.m_SpriteId = -1;
			Slot.m_SourceSpriteId = -1;
			Slot.m_Group = 0;
			Slot.m_DstX = SlotDef.m_X;
			Slot.m_DstY = SlotDef.m_Y;
			Slot.m_DstW = SlotDef.m_W;
			Slot.m_DstH = SlotDef.m_H;
			Slot.m_SrcX = SlotDef.m_X;
			Slot.m_SrcY = SlotDef.m_Y;
			Slot.m_SrcW = SlotDef.m_W;
			Slot.m_SrcH = SlotDef.m_H;
			str_copy(Slot.m_aFamilyKey, SlotDef.m_pFamilyKey, sizeof(Slot.m_aFamilyKey));
			str_copy(Slot.m_aSourceAsset, pResolvedMainAssetName, sizeof(Slot.m_aSourceAsset));
			vSlots.push_back(Slot);
		}

		return vSlots;
	}

	static std::vector<SAudioPackSlot> BuildAudioPackSlots()
	{
		std::vector<SAudioPackSlot> vSlots;
		vSlots.reserve(g_pData->m_NumSounds);

		for(int SetIndex = 0; SetIndex < g_pData->m_NumSounds; ++SetIndex)
		{
			const CDataSoundset &Set = g_pData->m_aSounds[SetIndex];
			for(int SoundIndex = 0; SoundIndex < Set.m_NumSounds; ++SoundIndex)
			{
				const char *pFilename = Set.m_aSounds[SoundIndex].m_pFilename;
				const char *pRelativePath = pFilename;
				if(str_startswith(pRelativePath, "audio/"))
					pRelativePath += str_length("audio/");

				vSlots.push_back({
					pRelativePath,
					Set.m_pName,
					pRelativePath,
					SetIndex,
					SoundIndex,
					Set.m_NumSounds,
				});
			}
		}

		return vSlots;
	}

	static std::string BuildAudioPackExportPath(const char *pPackName, const char *pRelativePath)
	{
		const char *pResolvedPackName = pPackName != nullptr && pPackName[0] != '\0' ? pPackName : "default";
		const char *pResolvedRelativePath = pRelativePath != nullptr ? pRelativePath : "";
		return std::string("audio/") + pResolvedPackName + "/" + pResolvedRelativePath;
	}

	static std::string BuildAudioPackBuiltinCandidatePath(const char *pRelativePath)
	{
		const char *pResolvedRelativePath = pRelativePath != nullptr ? pRelativePath : "";
		if(str_startswith(pResolvedRelativePath, "audio/"))
			pResolvedRelativePath += str_length("audio/");
		return std::string("audio/") + pResolvedRelativePath;
	}

	using SAudioPackCandidateScanRoot = qm_audio_pack::SScanRoot;

	static constexpr std::array<SAudioPackCandidateScanRoot, 2> BuildAudioPackCandidateScanRoots()
	{
		return qm_audio_pack::CandidateScanRoots();
	}

	static bool TryBuildAudioPackCandidatePathFromScan(const char *pOutputPrefix, const char *pRelativePath, std::string &OutPath)
	{
		return qm_audio_pack::TryBuildCandidatePath(pOutputPrefix, pRelativePath, OutPath);
	}

	static std::vector<SAudioPackCandidateEntry> BuildAudioPackCandidateEntries(const std::vector<std::string> &vPaths, const char *pPackName, const char *pCurrentPath)
	{
		return qm_audio_pack::BuildCandidateEntries(vPaths, pPackName, pCurrentPath);
	}

	static int FindAudioPackCandidateEntryIndex(const std::vector<SAudioPackCandidateEntry> &vEntries, const char *pPath)
	{
		return qm_audio_pack::FindCandidateEntryIndex(vEntries, pPath);
	}

	static std::string ResolveAudioPackExportSourcePath(const char *pSelectedCandidatePath, const char *pManualSourcePath)
	{
		if(pManualSourcePath != nullptr && pManualSourcePath[0] != '\0')
			return pManualSourcePath;
		if(pSelectedCandidatePath != nullptr && pSelectedCandidatePath[0] != '\0')
			return pSelectedCandidatePath;
		return {};
	}

	static int ClampAssetsEditorColorBlendMode(int BlendMode)
	{
		if(BlendMode < 0 || BlendMode >= ASSETS_EDITOR_COLOR_BLEND_COUNT)
			return ASSETS_EDITOR_COLOR_BLEND_MULTIPLY;
		return BlendMode;
	}

	static const char *AssetsEditorColorBlendModeName(int BlendMode)
	{
		switch(ClampAssetsEditorColorBlendMode(BlendMode))
		{
		case ASSETS_EDITOR_COLOR_BLEND_NORMAL: return "Normal";
		case ASSETS_EDITOR_COLOR_BLEND_SCREEN: return "Screen";
		case ASSETS_EDITOR_COLOR_BLEND_OVERLAY: return "Overlay";
		case ASSETS_EDITOR_COLOR_BLEND_DARKEN: return "Darken";
		case ASSETS_EDITOR_COLOR_BLEND_COLOR_BURN: return "Color Burn";
		case ASSETS_EDITOR_COLOR_BLEND_LIGHTEN: return "Lighten";
		case ASSETS_EDITOR_COLOR_BLEND_COLOR_DODGE: return "Color Dodge";
		case ASSETS_EDITOR_COLOR_BLEND_SOFT_LIGHT: return "Soft Light";
		case ASSETS_EDITOR_COLOR_BLEND_HARD_LIGHT: return "Hard Light";
		case ASSETS_EDITOR_COLOR_BLEND_DIFFERENCE: return "Difference";
		case ASSETS_EDITOR_COLOR_BLEND_EXCLUSION: return "Exclusion";
		case ASSETS_EDITOR_COLOR_BLEND_HUE: return "Hue";
		case ASSETS_EDITOR_COLOR_BLEND_SATURATION: return "Saturation";
		case ASSETS_EDITOR_COLOR_BLEND_COLOR: return "Color";
		case ASSETS_EDITOR_COLOR_BLEND_LUMINOSITY: return "Luminosity";
		default: return "Multiply";
		}
	}

	static ColorRGBA AssetsEditorSlotColorToRgba(unsigned int PackedColor)
	{
		return color_cast<ColorRGBA>(ColorHSLA(PackedColor, true));
	}

	static ColorRGBA AssetsEditorSlotTint(const SAssetsEditorPartSlot &Slot)
	{
		ColorRGBA Tint = AssetsEditorSlotColorToRgba(Slot.m_Color);
		// 混合强度独立保存，不改变部件像素的透明度。
		Tint.a = std::clamp(Slot.m_BlendStrength, 0, 100) / 100.0f;
		return Tint;
	}

	static float AssetsEditorClampColorChannel(float Value)
	{
		return std::min(std::max(Value, 0.0f), 1.0f);
	}

	static float AssetsEditorColorLuma(const ColorRGBA &Color)
	{
		return Color.r * 0.30f + Color.g * 0.59f + Color.b * 0.11f;
	}

	static float AssetsEditorColorSaturation(const ColorRGBA &Color)
	{
		return std::max(Color.r, std::max(Color.g, Color.b)) - std::min(Color.r, std::min(Color.g, Color.b));
	}

	static ColorRGBA AssetsEditorSetColorLuma(ColorRGBA Color, float Luma)
	{
		// W3C SetLum / ClipColor：超出色域时缩放色差，保持目标明度。
		const float Delta = Luma - AssetsEditorColorLuma(Color);
		Color.r += Delta;
		Color.g += Delta;
		Color.b += Delta;
		const float Min = std::min(Color.r, std::min(Color.g, Color.b));
		const float Max = std::max(Color.r, std::max(Color.g, Color.b));
		if(Min < 0.0f)
		{
			Color.r = Luma + (Color.r - Luma) * Luma / (Luma - Min);
			Color.g = Luma + (Color.g - Luma) * Luma / (Luma - Min);
			Color.b = Luma + (Color.b - Luma) * Luma / (Luma - Min);
		}
		if(Max > 1.0f)
		{
			Color.r = Luma + (Color.r - Luma) * (1.0f - Luma) / (Max - Luma);
			Color.g = Luma + (Color.g - Luma) * (1.0f - Luma) / (Max - Luma);
			Color.b = Luma + (Color.b - Luma) * (1.0f - Luma) / (Max - Luma);
		}
		return Color;
	}

	static ColorRGBA AssetsEditorSetColorSaturation(ColorRGBA Color, float Saturation)
	{
		float *apChannels[] = {&Color.r, &Color.g, &Color.b};
		std::sort(std::begin(apChannels), std::end(apChannels), [](const float *pLeft, const float *pRight) { return *pLeft < *pRight; });
		float &Min = *apChannels[0];
		float &Mid = *apChannels[1];
		float &Max = *apChannels[2];
		if(Max > Min)
		{
			Mid = (Mid - Min) * Saturation / (Max - Min);
			Max = Saturation;
		}
		else
			Mid = Max = 0.0f;
		Min = 0.0f;
		return Color;
	}

	static float AssetsEditorBlendChannel(float Base, float Tint, int BlendMode)
	{
		switch(BlendMode)
		{
		case ASSETS_EDITOR_COLOR_BLEND_NORMAL: return Tint;
		case ASSETS_EDITOR_COLOR_BLEND_SCREEN: return 1.0f - (1.0f - Base) * (1.0f - Tint);
		case ASSETS_EDITOR_COLOR_BLEND_OVERLAY: return Base <= 0.5f ? 2.0f * Base * Tint : 1.0f - 2.0f * (1.0f - Base) * (1.0f - Tint);
		case ASSETS_EDITOR_COLOR_BLEND_DARKEN: return std::min(Base, Tint);
		case ASSETS_EDITOR_COLOR_BLEND_LIGHTEN: return std::max(Base, Tint);
		case ASSETS_EDITOR_COLOR_BLEND_COLOR_DODGE:
			if(Base == 0.0f)
				return 0.0f;
			return Tint == 1.0f ? 1.0f : std::min(1.0f, Base / (1.0f - Tint));
		case ASSETS_EDITOR_COLOR_BLEND_COLOR_BURN:
			if(Base == 1.0f)
				return 1.0f;
			return Tint == 0.0f ? 0.0f : 1.0f - std::min(1.0f, (1.0f - Base) / Tint);
		case ASSETS_EDITOR_COLOR_BLEND_HARD_LIGHT: return Tint <= 0.5f ? 2.0f * Base * Tint : 1.0f - 2.0f * (1.0f - Base) * (1.0f - Tint);
		case ASSETS_EDITOR_COLOR_BLEND_SOFT_LIGHT:
		{
			if(Tint <= 0.5f)
				return Base - (1.0f - 2.0f * Tint) * Base * (1.0f - Base);
			const float Curve = Base <= 0.25f ? ((16.0f * Base - 12.0f) * Base + 4.0f) * Base : sqrtf(Base);
			return Base + (2.0f * Tint - 1.0f) * (Curve - Base);
		}
		case ASSETS_EDITOR_COLOR_BLEND_DIFFERENCE: return absolute(Base - Tint);
		case ASSETS_EDITOR_COLOR_BLEND_EXCLUSION: return Base + Tint - 2.0f * Base * Tint;
		default: return Base * Tint;
		}
	}

	static ColorRGBA AssetsEditorMultiplyColor(const ColorRGBA &Base, const ColorRGBA &Tint)
	{
		return ColorRGBA(Base.r * Tint.r, Base.g * Tint.g, Base.b * Tint.b, Base.a * Tint.a);
	}

	static ColorRGBA AssetsEditorBlendColor(const ColorRGBA &Base, const ColorRGBA &Tint, int BlendMode)
	{
		const int ClampedBlendMode = ClampAssetsEditorColorBlendMode(BlendMode);
		const float BlendStrength = AssetsEditorClampColorChannel(Tint.a);
		if(BlendStrength == 0.0f || Base.a == 0.0f)
			return Base;
		ColorRGBA Blended;
		// 混合公式参考 W3C Compositing and Blending Level 1 第 10 节。
		switch(ClampedBlendMode)
		{
		case ASSETS_EDITOR_COLOR_BLEND_HUE:
			Blended = AssetsEditorSetColorLuma(AssetsEditorSetColorSaturation(Tint, AssetsEditorColorSaturation(Base)), AssetsEditorColorLuma(Base));
			break;
		case ASSETS_EDITOR_COLOR_BLEND_SATURATION:
			Blended = AssetsEditorSetColorLuma(AssetsEditorSetColorSaturation(Base, AssetsEditorColorSaturation(Tint)), AssetsEditorColorLuma(Base));
			break;
		case ASSETS_EDITOR_COLOR_BLEND_COLOR:
			Blended = AssetsEditorSetColorLuma(Tint, AssetsEditorColorLuma(Base));
			break;
		case ASSETS_EDITOR_COLOR_BLEND_LUMINOSITY:
			Blended = AssetsEditorSetColorLuma(Base, AssetsEditorColorLuma(Tint));
			break;
		default:
			Blended = ColorRGBA(
				AssetsEditorBlendChannel(Base.r, Tint.r, ClampedBlendMode),
				AssetsEditorBlendChannel(Base.g, Tint.g, ClampedBlendMode),
				AssetsEditorBlendChannel(Base.b, Tint.b, ClampedBlendMode));
			break;
		}

		return ColorRGBA(
			AssetsEditorClampColorChannel(Base.r + (Blended.r - Base.r) * BlendStrength),
			AssetsEditorClampColorChannel(Base.g + (Blended.g - Base.g) * BlendStrength),
			AssetsEditorClampColorChannel(Base.b + (Blended.b - Base.b) * BlendStrength),
			Base.a);
	}

	static bool AssetsEditorHasColorOverride(const ColorRGBA &Tint, int BlendMode = ASSETS_EDITOR_COLOR_BLEND_MULTIPLY)
	{
		if(Tint.a <= 0.0f)
			return false;
		// 白色只在默认的正片叠底中代表无变化，其他模式必须正常计算。
		if(ClampAssetsEditorColorBlendMode(BlendMode) != ASSETS_EDITOR_COLOR_BLEND_MULTIPLY)
			return true;
		constexpr float Epsilon = 0.001f;
		return absolute(Tint.r - 1.0f) > Epsilon ||
		       absolute(Tint.g - 1.0f) > Epsilon ||
		       absolute(Tint.b - 1.0f) > Epsilon;
	}

	static bool AssetsEditorSlotNeedsProcessing(const SAssetsEditorPartSlot &Slot, const char *pMainAssetName)
	{
		const char *pResolvedMainAssetName = pMainAssetName != nullptr ? pMainAssetName : "";
		return !Slot.UsesAssetRect(pResolvedMainAssetName) || AssetsEditorHasColorOverride(AssetsEditorSlotTint(Slot), Slot.m_ColorBlendMode);
	}

	static void AssetsEditorApplyColorOverrideToImageRect(CImageInfo &Image, int X, int Y, int W, int H, const ColorRGBA &Tint, int BlendMode)
	{
		if(Image.m_pData == nullptr || Image.m_Format != CImageInfo::FORMAT_RGBA || X < 0 || Y < 0 || W <= 0 || H <= 0)
			return;
		if(!AssetsEditorHasColorOverride(Tint, BlendMode))
			return;

		const size_t Left = X;
		const size_t Top = Y;
		const size_t Right = Left + W;
		const size_t Bottom = Top + H;
		if(Right > Image.m_Width || Bottom > Image.m_Height)
			return;

		uint8_t *pData = Image.m_pData;
		for(size_t PosY = Top; PosY < Bottom; ++PosY)
		{
			for(size_t PosX = Left; PosX < Right; ++PosX)
			{
				const size_t Offset = (PosY * Image.m_Width + PosX) * 4;
				if(pData[Offset + 3] == 0)
					continue;

				const ColorRGBA Base(
					pData[Offset + 0] / 255.0f,
					pData[Offset + 1] / 255.0f,
					pData[Offset + 2] / 255.0f,
					pData[Offset + 3] / 255.0f);
				const ColorRGBA Result = AssetsEditorBlendColor(Base, Tint, BlendMode);
				pData[Offset + 0] = round_truncate(Result.r * 255.0f);
				pData[Offset + 1] = round_truncate(Result.g * 255.0f);
				pData[Offset + 2] = round_truncate(Result.b * 255.0f);
				pData[Offset + 3] = round_truncate(Result.a * 255.0f);
			}
		}
	}

	static void SplitFriendsCategoryHeaderRects(const CUIRect &Header, CUIRect *pHeaderAction, CUIRect *pManageButton)
	{
		CUIRect HeaderAction = Header;
		CUIRect ManageButton = Header;
		const float ButtonInset = ui_token::server_browser::FRIENDS_CATEGORY_BUTTON_INSET;
		HeaderAction.w = std::max(HeaderAction.w - HeaderAction.h, 0.0f);
		ManageButton.x = HeaderAction.x + HeaderAction.w;
		ManageButton.w = Header.w - HeaderAction.w;
		ManageButton.x += ButtonInset;
		ManageButton.y += ButtonInset;
		ManageButton.w = std::max(ManageButton.w - ButtonInset * 2.0f, 0.0f);
		ManageButton.h = std::max(ManageButton.h - ButtonInset * 2.0f, 0.0f);
		if(pHeaderAction != nullptr)
			*pHeaderAction = HeaderAction;
		if(pManageButton != nullptr)
			*pManageButton = ManageButton;
	}
	static bool ServerBrowserShouldConnectOnEnter(bool PopupOpen, bool TextInputActive)
	{
		// 菜单级回车连接只在不处于弹层、且没有文本输入正在路由按键时生效；
		// 搜索框聚焦时回车必须先回到输入框的 Submitted 路径。
		return !PopupOpen && !TextInputActive;
	}
	static float ServerBrowserCommunitiesFilterHeight(const float ExpandT)
	{
		const float RowHeight = ui_token::server_browser::COMMUNITY_FILTER_ROW_HEIGHT;
		const float BodyHeight = ui_token::server_browser::COMMUNITY_FILTER_VISIBLE_ROWS *
						 (RowHeight + ui_token::list::ROW_SPACING) +
					 2.0f * ui_token::list::ContainerPadding(RowHeight);
		return ui_token::server_browser::COMMUNITY_FILTER_TITLE_HEIGHT +
		       BodyHeight * std::clamp(ExpandT, 0.0f, 1.0f);
	}
	static float FriendsCategoryActionsPopupHeight()
	{
		using namespace ui_token::server_browser;
		return 2.0f * FRIENDS_MANAGE_MENU_PADDING + FRIENDS_MANAGE_MENU_TITLE_HEIGHT +
		       3.0f * (FRIENDS_MANAGE_MENU_ROW_GAP + FRIENDS_MANAGE_MENU_ROW_HEIGHT);
	}
	static float FriendsCategoryAddPopupHeight()
	{
		return 5.0f * 2.0f + 12.0f + 3.0f + 18.0f + 6.0f + 20.0f;
	}
	static CUIRect SecondaryPanelRect(float AnchorX, float AnchorY, float PreferredWidth, float PreferredHeight, const CUIRect &Screen, float MinWidth = 220.0f, float MinHeight = 48.0f, float MaxWidth = 420.0f, float MaxHeight = 260.0f)
	{
		SSecondaryPanelSpec Spec;
		Spec.m_AnchorX = AnchorX;
		Spec.m_AnchorY = AnchorY;
		Spec.m_PreferredWidth = PreferredWidth;
		Spec.m_PreferredHeight = PreferredHeight;
		Spec.m_MinWidth = MinWidth;
		Spec.m_MinHeight = MinHeight;
		Spec.m_MaxWidth = MaxWidth;
		Spec.m_MaxHeight = MaxHeight;
		Spec.m_ScreenWidth = Screen.w;
		Spec.m_ScreenHeight = Screen.h;
		Spec.m_Margin = 8.0f;
		return SettingsSecondaryPanelRect(Spec);
	}
	static const char *ServerbrowserShortTypeDisplayName(const char *pType)
	{
		if(pType == nullptr || pType[0] == '\0')
			return nullptr;
		// 官方简中里 DDmaX 系列是「古典」、Oldschool 是「传统」，两者不能混用。
		// 难度/类型显示名统一带「图」后缀，避免浏览器列表里有的带、有的不带。
		if(str_comp_nocase(pType, "DDmaX Easy") == 0 || str_comp_nocase(pType, "DDmaX.Easy") == 0)
			return "古典图 Easy";
		if(str_comp_nocase(pType, "DDmaX Next") == 0 || str_comp_nocase(pType, "DDmaX.Next") == 0)
			return "古典图 Next";
		if(str_comp_nocase(pType, "DDmaX Pro") == 0 || str_comp_nocase(pType, "DDmaX.Pro") == 0)
			return "古典图 Pro";
		if(str_comp_nocase(pType, "DDmaX Nut") == 0 || str_comp_nocase(pType, "DDmaX.Nut") == 0)
			return "古典图 Nut";
		if(str_comp_nocase(pType, "DDmaX") == 0)
			return "古典图";
		if(str_comp_nocase(pType, "Oldschool") == 0)
			return "传统图";
		if(str_comp_nocase(pType, "Novice") == 0)
			return "简单图";
		if(str_comp_nocase(pType, "Moderate") == 0)
			return "中阶图";
		if(str_comp_nocase(pType, "Brutal") == 0)
			return "高阶图";
		if(str_comp_nocase(pType, "Insane") == 0)
			return "疯狂图";
		if(str_comp_nocase(pType, "Dummy") == 0)
			return "分身图";
		if(str_comp_nocase(pType, "Solo") == 0)
			return "单人图";
		if(str_comp_nocase(pType, "活动") == 0)
			return "活动图";
		return pType;
	}
	static const char *AxiomShortTypeDisplayName(const char *pType)
	{
		if(pType == nullptr || pType[0] == '\0')
			return nullptr;
		if(str_comp_nocase(pType, "Novice") == 0)
			return "简单";
		if(str_comp_nocase(pType, "Moderate") == 0)
			return "普通";
		if(str_comp_nocase(pType, "Brutal") == 0)
			return "困难";
		if(str_comp_nocase(pType, "Insane") == 0)
			return "疯狂";
		if(str_comp_nocase(pType, "Solo") == 0)
			return "单人";
		if(str_comp_nocase(pType, "Dummy") == 0)
			return "分身";
		if(str_comp_nocase(pType, "活动") == 0)
			return "活动";
		if(str_comp_nocase(pType, "极限") == 0)
			return "极限";
		if(str_comp_nocase(pType, "训练") == 0)
			return "训练";
		if(str_comp_nocase(pType, "娱乐") == 0)
			return "娱乐";
		return pType;
	}
	static const char *AxiomAxraceShortTypeDisplayName(const char *pType)
	{
		if(pType == nullptr || pType[0] == '\0')
			return nullptr;
		// AXRace follows the DDRace difficulty tokens, but its compact name has no
		// map suffix.
		if(str_comp_nocase(pType, "DDmaX Easy") == 0 || str_comp_nocase(pType, "DDmaX.Easy") == 0)
			return "古典 Easy";
		if(str_comp_nocase(pType, "DDmaX Next") == 0 || str_comp_nocase(pType, "DDmaX.Next") == 0)
			return "古典 Next";
		if(str_comp_nocase(pType, "DDmaX Pro") == 0 || str_comp_nocase(pType, "DDmaX.Pro") == 0)
			return "古典 Pro";
		if(str_comp_nocase(pType, "DDmaX Nut") == 0 || str_comp_nocase(pType, "DDmaX.Nut") == 0)
			return "古典 Nut";
		if(str_comp_nocase(pType, "DDmaX") == 0)
			return "古典";
		if(str_comp_nocase(pType, "Oldschool") == 0)
			return "传统";
		return AxiomShortTypeDisplayName(pType);
	}
	static bool IsDdnetSandboxKogServer(const CServerInfo *pInfo)
	{
		if(pInfo == nullptr || str_find_nocase(pInfo->m_aGameType, "gores") == nullptr)
			return false;
		return str_startswith_nocase(pInfo->m_aName, "DDNetSandbox") != nullptr ||
		       str_startswith_nocase(pInfo->m_aName, "DDNet Sandbox") != nullptr;
	}
	static const char *GetDdnetSandboxKogDifficultyLabel(const CServerInfo *pInfo)
	{
		if(!IsDdnetSandboxKogServer(pInfo) || str_find_nocase(pInfo->m_aName, "kog") == nullptr)
			return nullptr;

		const int NameLength = str_length(pInfo->m_aName);
		for(const auto &Difficulty : {
			    std::pair{"简单", "简单"},
			    std::pair{"普通", "普通"},
			    std::pair{"困难", "困难"},
			    std::pair{"疯狂", "疯狂"},
			    std::pair{"极限", "极限"},
			    std::pair{"简", "简单"},
			    std::pair{"普", "普通"},
			    std::pair{"困", "困难"},
			    std::pair{"疯", "疯狂"},
			    std::pair{"极", "极限"},
		    })
		{
			const int SuffixLength = str_length(Difficulty.first);
			if(NameLength >= SuffixLength &&
				str_comp_nocase_num(pInfo->m_aName + NameLength - SuffixLength, Difficulty.first, SuffixLength) == 0)
				return Difficulty.second;
		}
		return nullptr;
	}
	static const char *GetServerbrowserDisplayName(const CServerInfo *pInfo, char *pBuffer, size_t BufferSize)
	{
		if(pInfo == nullptr || pBuffer == nullptr || BufferSize == 0)
			return "";

		pBuffer[0] = '\0';
		const char *pName = pInfo->m_aName;
		if(pName[0] == '\0')
			return pName;

		const auto IsAsciiWordChar = [](char c) {
			return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
		};
		const auto IsKogSeparator = [](char c) {
			return c == ' ' || c == '|' || c == '*' || c == '-' || c == ':' || c == '[' || c == ']';
		};
		const auto DifficultyKeyFromText = [](const char *pText) -> const char * {
			if(!pText || pText[0] == '\0')
				return nullptr;
			if(str_find_nocase(pText, "DDmaX"))
			{
				if(str_find_nocase(pText, "Easy"))
					return "DDmaX Easy";
				if(str_find_nocase(pText, "Next"))
					return "DDmaX Next";
				if(str_find_nocase(pText, "Pro"))
					return "DDmaX Pro";
				if(str_find_nocase(pText, "Nut"))
					return "DDmaX Nut";
				return "DDmaX";
			}
			if(str_find_nocase(pText, "DDmaX") || str_find(pText, "古典"))
			{
				if(str_find_nocase(pText, "Easy"))
					return "DDmaX Easy";
				if(str_find_nocase(pText, "Next"))
					return "DDmaX Next";
				if(str_find_nocase(pText, "Pro"))
					return "DDmaX Pro";
				if(str_find_nocase(pText, "Nut"))
					return "DDmaX Nut";
				return "DDmaX";
			}
			if(str_find_nocase(pText, "Oldschool") || str_find(pText, "传统"))
				return "Oldschool";
			if(str_find_nocase(pText, "Novice") || str_find(pText, "普通") || str_find(pText, "简单"))
				return "Novice";
			if(str_find_nocase(pText, "Moderate") || str_find(pText, "中阶"))
				return "Moderate";
			if(str_find_nocase(pText, "Brutal") || str_find(pText, "高阶") || str_find(pText, "困难"))
				return "Brutal";
			if(str_find_nocase(pText, "Insane") || str_find(pText, "疯狂"))
				return "Insane";
			if(str_find_nocase(pText, "Dummy") || str_find(pText, "分身"))
				return "Dummy";
			if(str_find_nocase(pText, "Solo") || str_find(pText, "单人"))
				return "Solo";
			// 官方简中 Event 译作「活动」，英文与中文写法都要认。
			if(str_find_nocase(pText, "Event") || str_find(pText, "活动"))
				return "活动";
			if(str_find(pText, "极限"))
				return "极限";
			if(str_find(pText, "训练"))
				return "训练";
			if(str_find(pText, "娱乐"))
				return "娱乐";
			return nullptr;
		};

		if(str_find_nocase(pInfo->m_aGameType, "gores") && str_find_nocase(pName, "kog"))
		{
			const bool IsDdnetSandbox = IsDdnetSandboxKogServer(pInfo);
			const char *pShortName = pName;
			const char *pScan = pName;
			const char *pKogEnd = nullptr;
			while(const char *pMatch = str_find_nocase(pScan, "kog"))
			{
				const char Prev = pMatch > pName ? pMatch[-1] : '\0';
				const char Next = pMatch[3];
				if(!IsAsciiWordChar(Prev) && !IsAsciiWordChar(Next))
				{
					pKogEnd = pMatch + 3;
					pShortName = pMatch + 3;
					while(*pShortName != '\0' && IsKogSeparator(*pShortName))
						++pShortName;
					break;
				}
				pScan = pMatch + 1;
			}

			if(IsDdnetSandbox && pKogEnd != nullptr)
			{
				str_copy(pBuffer, pName, std::min((int)(pKogEnd - pName) + 1, (int)BufferSize));
				return pBuffer;
			}

			str_copy(pBuffer, str_skip_whitespaces_const(pShortName), BufferSize);
			if(const char *pSuffix = str_endswith_nocase(pBuffer, "[kog.tw]"))
			{
				char *pSuffixStart = const_cast<char *>(pSuffix);
				while(pSuffixStart > pBuffer && pSuffixStart[-1] == ' ')
					--pSuffixStart;
				*pSuffixStart = '\0';
			}

			char *pHashToken = const_cast<char *>(str_find(pBuffer, " #"));
			if(pHashToken != nullptr)
			{
				char *pDigits = pHashToken + 2;
				if('0' <= *pDigits && *pDigits <= '9')
				{
					while('0' <= *pDigits && *pDigits <= '9')
						++pDigits;
					if(str_startswith(pDigits, " - "))
					{
						const char *pMapName = str_skip_whitespaces_const(pDigits + 3);
						char *pRegionEnd = pHashToken;
						while(pRegionEnd > pBuffer && pRegionEnd[-1] == ' ')
							--pRegionEnd;
						*pRegionEnd = '\0';
						if(pBuffer[0] != '\0' && pMapName[0] != '\0')
						{
							char aRegion[64];
							char aMapName[64];
							str_copy(aRegion, pBuffer, sizeof(aRegion));
							str_copy(aMapName, pMapName, sizeof(aMapName));
							str_format(pBuffer, BufferSize, "%s - %s", aRegion, aMapName);
						}
						else if(pMapName[0] != '\0')
							str_copy(pBuffer, pMapName, BufferSize);
					}
				}
			}
			return pBuffer[0] != '\0' ? pBuffer : pName;
		}

		const char *pDifficulty = DifficultyKeyFromText(pName);
		if(pDifficulty == nullptr)
			return pName;

		if(str_find_nocase(pName, "Axiom"))
		{
			const char *pAxiomDifficulty = pDifficulty;
			const bool IsAxiomAxrace = str_find_nocase(pInfo->m_aGameType, "axrace") != nullptr;
			// Axiom 的「普通」对应 DDRace 的 Moderate；旧的通用解析为
			// 兼容历史数据仍把它归为 Novice，因此在 Axiom 分支单独修正。
			if(str_find(pName, "普通") && !str_find_nocase(pName, "Novice") && !str_find(pName, "简单"))
				pAxiomDifficulty = "Moderate";
			// 尾部只保留区段标记(如 CHN7)：钩累死/AXRace 是 Axiom 的玩法模式，不进短名。
			// 地区优先取「⌬ 上海 ✦」里的城市，没有 ✦ 的写法取 Axiom 后直接跟的城市。
			const auto IsCjkStart = [](const char *p) {
				const unsigned char Lead = (unsigned char)*p;
				return Lead >= 0xE4 && Lead <= 0xE9;
			};
			const auto ExtractAxiomLocation = [&](char *pOut, int OutSize) -> bool {
				pOut[0] = '\0';
				if(const char *pStar = str_find(pName, "✦"))
				{
					const char *pEnd = pStar;
					while(pEnd > pName && pEnd[-1] == ' ')
						--pEnd;
					const char *pStart = pEnd;
					while(pStart > pName && pStart[-1] != ' ')
						--pStart;
					if(!IsCjkStart(pStart))
						return false;
					str_copy(pOut, pStart, std::min((int)(pEnd - pStart) + 1, OutSize));
					return pOut[0] != '\0';
				}
				const char *pAfterBrand = str_find_nocase(pName, "Axiom");
				const char *pCandidate = pAfterBrand != nullptr ? str_skip_whitespaces_const(pAfterBrand + 5) : nullptr;
				if(pCandidate == nullptr || !IsCjkStart(pCandidate))
					return false;
				const char *pEnd = str_find(pCandidate, " ");
				str_copy(pOut, pCandidate, pEnd != nullptr ? std::min((int)(pEnd - pCandidate) + 1, OutSize) : OutSize);
				return pOut[0] != '\0';
			};

			const char *pDash = str_find(pName, " - ");
			const char *pTail = pDash != nullptr ? str_skip_whitespaces_const(pDash + 3) : nullptr;
			if(pTail != nullptr && pTail[0] != '\0')
			{
				char aTail[64];
				const char *pTailEnd = str_find(pTail, " ");
				str_copy(aTail, pTail, pTailEnd != nullptr ? std::min((int)(pTailEnd - pTail) + 1, (int)sizeof(aTail)) : (int)sizeof(aTail));

				char aLocation[32];
				const char *pShortDifficulty = IsAxiomAxrace ? AxiomAxraceShortTypeDisplayName(pAxiomDifficulty) : AxiomShortTypeDisplayName(pAxiomDifficulty);
				if(ExtractAxiomLocation(aLocation, (int)sizeof(aLocation)))
					str_format(pBuffer, BufferSize, "%s - %s %s", pShortDifficulty, aTail, aLocation);
				else
					str_format(pBuffer, BufferSize, "%s - %s", pShortDifficulty, aTail);
				return pBuffer;
			}
		}

		if(str_find_nocase(pName, "DDNet CHN") || str_find_nocase(pName, "CHN DDR") || str_find_nocase(pName, "DDNet Taiwan") || str_find_nocase(pName, "CHN"))
		{
			char aRegion[64];
			str_copy(aRegion, pName, sizeof(aRegion));
			const char *pRegion = aRegion;
			if(const char *pAfterPrefix = str_startswith_nocase(pRegion, "DDNet "))
				pRegion = str_skip_whitespaces_const(pAfterPrefix);
			else if(const char *pAfterChnPrefix = str_startswith_nocase(pRegion, "CHN DDR "))
				pRegion = str_skip_whitespaces_const(pAfterChnPrefix);
			const char *pDashText = str_find(aRegion, " - ");
			if(char *pDash = const_cast<char *>(pDashText))
				*pDash = '\0';
			if(char *pDifficultyStart = const_cast<char *>(str_find_nocase(pRegion, pDifficulty)))
			{
				while(pDifficultyStart > pRegion && pDifficultyStart[-1] == ' ')
					--pDifficultyStart;
				*pDifficultyStart = '\0';
			}
			if(pDifficulty != nullptr && str_startswith_nocase(pDifficulty, "DDmaX") && pDashText != nullptr)
			{
				const char *pSuffix = str_skip_whitespaces_const(pDashText + 3);
				if(pSuffix[0] != '\0')
				{
					char aSuffix[64];
					str_copy(aSuffix, pSuffix, sizeof(aSuffix));
					if(char *pOldType = const_cast<char *>(str_find(aSuffix, "古典")))
					{
						while(pOldType > aSuffix && pOldType[-1] == ' ')
							--pOldType;
						*pOldType = '\0';
					}
					str_format(pBuffer, BufferSize, "%s - %s", ServerbrowserShortTypeDisplayName(aSuffix[0] != '\0' ? aSuffix : pDifficulty), pRegion);
					return pBuffer;
				}
			}
			if(pRegion[0] != '\0')
			{
				str_format(pBuffer, BufferSize, "%s - %s", ServerbrowserShortTypeDisplayName(pDifficulty), pRegion);
				return pBuffer;
			}
			if(pDashText != nullptr)
			{
				const char *pSuffix = str_skip_whitespaces_const(pDashText + 3);
				if(pSuffix[0] != '\0')
				{
					str_format(pBuffer, BufferSize, "%s - %s", ServerbrowserShortTypeDisplayName(pDifficulty), pSuffix);
					return pBuffer;
				}
			}
		}

		return pName;
	}

protected:
	std::vector<SCustomEntities> m_vEntitiesList;
	std::vector<SCustomGame> m_vGameList;
	std::vector<SCustomEmoticon> m_vEmoticonList;
	std::vector<SCustomParticle> m_vParticlesList;
	std::vector<SCustomHud> m_vHudList;
	std::vector<SCustomGuiCursor> m_vGuiCursorList;
	std::vector<SCustomArrow> m_vArrowList;
	std::vector<SCustomStrongWeak> m_vStrongWeakList;
	std::vector<SCustomEntityBg> m_vEntityBgList;
	std::vector<std::string> m_vEntityBgSourceNames;
	std::unordered_map<std::string, EEntityBgHierarchyEntrySource> m_vEntityBgSourceKinds;
	char m_aEntityBgCurrentFolder[IO_MAX_PATH_LENGTH] = "";
	bool m_EntityBgHierarchyRefreshPending = false;
	std::chrono::nanoseconds m_EntityBgHierarchyRefreshRetryAt{};
	bool m_ShowWorkshopAssets = false;
	std::vector<SCustomExtras> m_vExtrasList;
	std::deque<SSettingsAssetPreviewHandle> m_aaCustomPreviewDecodeQueue[NUMBER_OF_ASSETS_TABS];
	std::deque<SSettingsAssetPreviewHandle> m_aaCustomPreviewReadyQueue[NUMBER_OF_ASSETS_TABS];
	std::unordered_set<std::string> m_aaCustomPreviewReadyQueued[NUMBER_OF_ASSETS_TABS];
	unsigned m_aCustomPreviewEpoch[NUMBER_OF_ASSETS_TABS] = {0};

	// 后台结果与资源维护访问持有条目的列表，不依赖筛选后的借用视图。
	template<typename FVisit>
	void VisitOwnedSettingsAssetList(int Tab, FVisit &&Visit)
	{
		switch(Tab)
		{
		case ASSETS_TAB_ENTITIES: Visit(m_vEntitiesList); break;
		case ASSETS_TAB_GAME: Visit(m_vGameList); break;
		case ASSETS_TAB_EMOTICONS: Visit(m_vEmoticonList); break;
		case ASSETS_TAB_PARTICLES: Visit(m_vParticlesList); break;
		case ASSETS_TAB_HUD: Visit(m_vHudList); break;
		case ASSETS_TAB_GUI_CURSOR: Visit(m_vGuiCursorList); break;
		case ASSETS_TAB_ARROW: Visit(m_vArrowList); break;
		case ASSETS_TAB_STRONG_WEAK: Visit(m_vStrongWeakList); break;
		case ASSETS_TAB_ENTITY_BG: Visit(m_vEntityBgList); break;
		case ASSETS_TAB_EXTRAS: Visit(m_vExtrasList); break;
		default: break;
		}
	}
	void RefreshPublishedLocalAssetAuthorsForTab(int Tab);
	void RestartOrphanedCustomPreviewDecodes(int Tab);
	void RecoverSettingsAssetCpuPressure(int CurrentTab, bool Deferred = false);
	uint64_t m_LastAssetCpuRecoveryFrame = ~uint64_t{0};
	uint64_t m_LastAssetCpuDeferredSequence = 0;
	bool m_AssetCpuPressurePending = false;

	bool m_IsInit = false;

	static void LoadEntities(struct SCustomEntities *pEntitiesItem, void *pUser);
	static int EntitiesScan(const char *pName, int IsDir, int DirType, void *pUser);

	static int GameScan(const char *pName, int IsDir, int DirType, void *pUser);
	static int EmoticonsScan(const char *pName, int IsDir, int DirType, void *pUser);
	static int ParticlesScan(const char *pName, int IsDir, int DirType, void *pUser);
	static int HudScan(const char *pName, int IsDir, int DirType, void *pUser);
	static int ExtrasScan(const char *pName, int IsDir, int DirType, void *pUser);

	static void ConchainAssetsEntities(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	static void ConchainAssetGame(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	static void ConchainAssetParticles(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	static void ConchainAssetEmoticons(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	static void ConchainAssetHud(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	static void ConchainAssetExtras(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	static void ConchainAssetArrow(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	static void ConchainAssetGuiCursor(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	static void ConchainAssetStrongWeak(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);

	void ClearCustomItems(int CurTab);
	bool RefreshEntityBgHierarchyView();
	void SyncEntityBgInstalledWorkshopSources(std::vector<std::string> &vNames, std::unordered_map<std::string, EEntityBgHierarchyEntrySource> &Kinds) const;
	void AssetsEditorOpen(int Type);

private:
	struct SAudioPackEditorState : public qm_audio_pack::SEditorCandidates
	{
		bool m_Open = false;
		bool m_Initialized = false;
		int m_SelectedSlotIndex = 0;
		int m_Category = 0;
		qm_audio_pack::CEditorListFocus m_ListFocus;
		CLineInputBuffered<64> m_FilterInput;
		CLineInputBuffered<64> m_CandidateFilterInput;
		CLineInputBuffered<64> m_PackNameInput;
		CLineInputBuffered<IO_MAX_PATH_LENGTH> m_SourcePathInput;
		char m_aStatusMessage[256] = {0};
		bool m_StatusIsError = false;
		int m_PreviewSampleId = -1;
	};

	enum class EAssetsEditorAction
	{
		CLOSE,
		SWITCH_TYPE,
		SWITCH_MAIN_ASSET
	};
	struct SAssetsEditorAction
	{
		EAssetsEditorAction m_Kind;
		int m_Type = -1;
		std::string m_MainAssetName{};
	};

	struct SAssetsEditorState
	{
		bool m_Open = false;
		bool m_Initialized = false;
		int m_Type = ASSETS_EDITOR_TYPE_GAME;
		bool m_aAssetsLoaded[ASSETS_EDITOR_TYPE_COUNT] = {false};
		int m_aMainAssetIndex[ASSETS_EDITOR_TYPE_COUNT] = {0};
		int m_aDonorAssetIndex[ASSETS_EDITOR_TYPE_COUNT] = {0};
		bool m_ShowGrid = true;
		bool m_ApplySameSize = false;
		int m_SelectedTargetSlotIndex = -1;
		qmclient::assets_editor::CCanvasGesture m_Gesture;
		int m_DragSourceIndex = -1;
		char m_aDraggedSourceAsset[64] = {};
		int m_ColorPickerSlotIndex = -1;
		unsigned int m_ColorPickerValue = 0;
		bool m_DirtyPreview = true;
		char m_aExportName[64] = {0};
		char m_aaExportNameByType[ASSETS_EDITOR_TYPE_COUNT][64] = {};
		char m_aStatusMessage[256] = {0};
		bool m_StatusIsError = false;
		bool m_HasUnsavedChanges = false;
		std::optional<SAssetsEditorAction> m_PendingAction;
		bool m_FullscreenOpen = false;
		int m_HoverCycleSlotIndex = -1;
		int m_HoverCyclePositionX = -1;
		int m_HoverCyclePositionY = -1;
		int m_HoverCycleCandidateCursor = 0;
		std::vector<int> m_vHoverCycleCandidates;
		IGraphics::CTextureHandle m_ComposedPreviewTexture;
		int m_ComposedPreviewWidth = 0;
		int m_ComposedPreviewHeight = 0;
		std::vector<SAssetsEditorAssetEntry> m_avAssets[ASSETS_EDITOR_TYPE_COUNT];
		std::vector<SAssetsEditorPartSlot> m_vPartSlots;
	};

	SAudioPackEditorState m_AudioPackEditorState;
	SAssetsEditorState m_AssetsEditorState;
	void RefreshAudioPackList() const;
	void AudioPackEditorOpen(const char *pPackName);
	void AudioPackEditorClose();
	void AudioPackEditorSetStatus(const char *pMessage, bool IsError);
	void AudioPackEditorRefreshCandidates();
	void AudioPackEditorUpdateCandidates(bool Rescan);
	void AudioPackEditorRebuildCandidates();
	void AudioPackEditorStopPreview();
	bool AudioPackEditorPlayPreview(const char *pFilename, int StorageType);
	bool AudioPackEditorValidateSource(const char *pPath, bool Manual);
	void AudioPackEditorPreviewSource(const char *pPath, bool Manual);
	void AudioPackEditorReplaceVariant(const SAudioPackSlot &Slot, const char *pCandidate);
	int RenderAudioPackCatalog(CUIRect View, const IUiContext &Ctx, const SSettingsContentMetrics &Metrics, bool Initialize);
	bool RenderAudioPackCandidates(CUIRect View, const IUiContext &Ctx, const SSettingsContentMetrics &Metrics, bool ResetScroll, bool Initialize);
	void RenderAudioPackEditorScreen(CUIRect MainView);
	void RenderAudioPackEditorContent(CUIRect MainView, const IUiContext &Ctx, const SSettingsContentMetrics &Metrics, bool Initialize);
	void RenderAssetsEditorScreen(CUIRect MainView);
	static const char *AssetsEditorTypeName(int Type);
	void AssetsEditorRenderToolbar(CUIRect Tools, CUIRect Export, const IUiContext &Ctx, const SSettingsContentMetrics &Metrics);
	void AssetsEditorRenderSelector(CUIRect Search, CUIRect Selector, bool Target, const IUiContext &Ctx, const SSettingsContentMetrics &Metrics);
	void AssetsEditorRenderInspector(CUIRect Rect, bool Wrap, const IUiContext &Ctx, const SSettingsContentMetrics &Metrics);
	void AssetsEditorRenderCanvases(CUIRect Left, CUIRect Right, CUIRect Viewport, bool Blocked, const SSettingsContentMetrics &Metrics);
	void AssetsEditorOpenColorPicker(int Index);
	void AssetsEditorResetSlot(int Index);
	bool AssetsEditorHasSlotChanges() const;
	void AssetsEditorClearAssets();
	void AssetsEditorEnsureAssetsLoadedForType(int Type);
	void AssetsEditorEnsurePreviewLoaded(SAssetsEditorAssetEntry &Asset);
	void AssetsEditorReloadAssetType(int Type);
	void AssetsEditorReloadAssets();
	void AssetsEditorReloadAssetsImagesOnly();
	void AssetsEditorResetPartSlots();
	void AssetsEditorEnsureDefaultExportNames();
	void AssetsEditorSyncExportNameFromType();
	void AssetsEditorCommitExportNameForType();
	void AssetsEditorValidateRequiredSlotsForType(int Type);
	std::optional<int> AssetsEditorComposeImage(CImageInfo &OutputImage);
	bool AssetsEditorExport();
	void AssetsEditorRenderCanvas(const CUIRect &Rect, IGraphics::CTextureHandle Texture, int W, int H, int Type, bool ShowGrid, int HighlightSlot, bool ShowTintFeedback, int PersistentHighlightSlot, const SSettingsContentMetrics &Metrics);
	void AssetsEditorCollectHoveredCandidates(const CUIRect &Rect, int Type, const std::vector<SAssetsEditorPartSlot> &vSlots, vec2 Mouse, std::vector<int> &vOutCandidates) const;
	int AssetsEditorResolveHoveredSlotWithCycle(const CUIRect &Rect, int Type, const std::vector<SAssetsEditorPartSlot> &vSlots, vec2 Mouse, bool ClickedLmb, int PreferredSlotIndex);
	void AssetsEditorCancelDrag();
	void AssetsEditorApplyDrop(int TargetSlotIndex, const char *pDonorName, int SourceSlotIndex, bool ApplyAllSameSize);
	void AssetsEditorUpdatePreviewIfDirty();
	void AssetsEditorRequestAction(SAssetsEditorAction Action);
	void AssetsEditorExecutePendingAction();
	void AssetsEditorCloseNow();
	void AssetsEditorRenderExitConfirm(const CUIRect &Rect);
	void AssetsEditorBuildFamilyKey(int Type, const CDataSprite *pSprite, char *pOut, int OutSize);
	bool AssetsEditorCopyRectScaledNearest(CImageInfo &Dst, const CImageInfo &Src, int DstX, int DstY, int DstW, int DstH, int SrcX, int SrcY, int SrcW, int SrcH);

protected:
	int m_MenuPage;
	int m_GamePage;
	int m_Popup;
	// 本次退出确认是否由「退出并安装」触发：确认后要真的安装，不能只看配置开关。
	bool m_QuitInstallsUpdate = false;
	bool m_ShowStart;
	bool m_MenuActive;
	int m_MenuOpenFrame = 0;
	// 滑出动画进行中：IsActive() 仍为 true（菜单要继续绘制），但输入全部让出，
	// 动画自然收敛后才真正 SetActive(false)。
	bool m_MenuClosing = false;
	// 收尾兜底截止时刻（time_get）：轨道因配置/后端变化不收敛时强制关闭，
	// 避免菜单停在半路既关不掉也不再接受输入。
	int64_t m_MenuCloseDeadline = 0;
	// 收起期间输入已交回游戏，只在输入交回前或立即关闭时重置一次。
	CMenuCloseResetGate m_MenuCloseResetGate;
	// 点击菜单面板外空白：按下时只登记，等本帧绘制算出 HotItem 再判定，
	// 避免「快速甩鼠标点击」在同一帧里因 HotItem 还是上一帧的值而误关。
	bool m_MenuOutsideClickPending = false;
	// 按下瞬间是否已有弹层：弹层可能在同帧绘制时先关闭，不能再用关闭后的状态判断。
	bool m_MenuOutsideClickHadPopup = false;
	// 本帧实际绘制出的菜单面板（已含滑动/切页偏移）：落在里面不算点外部。
	SQmMenuHitRegions m_MenuHitRegions;
	bool m_BrowserRefreshPending = false;
	bool m_BrowserRefreshPendingForce = false;
	// 浏览器换页时结束旧表头的拖拽或列宽调整。
	int m_BrowserPageChangeSeq = 0;
	// 客户端二次筛选后的可见服务器/玩家数量（状态栏计数使用，避免把被类别/排除筛掉的服算进去）。
	int m_BrowserVisibleServerCount = 0;
	int m_BrowserVisiblePlayerCount = 0;
	// 服务器筛选预设：0 为唯一内置、可保存修改的默认预设，1..N 对应 m_vUserFilterPresets。
	int m_ServerFilterSelectedPreset = 0;
	CLineInput m_ServerBrowserSearchInput;
	CLineInput m_ServerBrowserExcludeInput;
	CLineInput m_ServerBrowserAddressFilterInput;
	bool m_BrowserColumnResizeCursor = false;
	// 设置分类切换时递增；主题列表/语言列表比对序号重启入场动画，
	// 机制与浏览器列表同款（间隙启发在设置页同样不可靠）。
	int m_SettingsListEntryRestartSeq = 0;

	bool m_DummyNamePlatePreview = false;

	class CJoinTutorial
	{
	public:
		bool m_Queued = false;
		enum class EStatus
		{
			REFRESHING,
			SERVER_LIST_ERROR,
			NO_TUTORIAL_AVAILABLE,
		};
		EStatus m_Status = EStatus::REFRESHING;
		bool m_TryRefresh = false;
		bool m_TriedRefresh = false;
		enum class ELocalServerState
		{
			NOT_TRIED,
			TRY,
			WAITING_STOP,
			WAITING_START,
		};
		ELocalServerState m_LocalServerState = ELocalServerState::NOT_TRIED;
		std::chrono::nanoseconds m_StateChange = std::chrono::nanoseconds(0);
	};
	CJoinTutorial m_JoinTutorial;

	bool m_CreateDefaultFavoriteCommunities = false;
	bool m_ForceRefreshLanPage = false;
	float m_MenuPageTransitionDirection = 0.0f;
	float m_GamePageTransitionDirection = 0.0f;
	float m_BrowserTabTransitionDirection = 0.0f;
	float m_BrowserToolboxTransitionDirection = 0.0f;
	// 收藏地图工作区子页签（收藏/历史/存档/统计）的切换方向。
	float m_MapWorkspaceTabDirection = 0.0f;
	// 正在退场的可选工作区页签（-1 = 无）：旧内容先加速淡出，结束后再切换并播入场。
	int m_MapWorkspacePendingTab = -1;
	std::chrono::nanoseconds m_LastMenuInteractionTime{0};
	void MarkMenuInteraction();

	char m_aNextServer[256];

	// images
	struct CMenuImage
	{
		char m_aName[64];
		IGraphics::CTextureHandle m_OrgTexture;
		IGraphics::CTextureHandle m_GreyTexture;
	};
	std::vector<CMenuImage> m_vMenuImages;
	static int MenuImageScan(const char *pName, int IsDir, int DirType, void *pUser);
	const CMenuImage *FindMenuImage(const char *pName);

	// loading
	class CLoadingState
	{
	public:
		std::chrono::nanoseconds m_LastRender{0};
		int m_Current;
		int m_Total;
	};
	CLoadingState m_LoadingState;

	//
	char m_aMessageTopic[512];
	char m_aMessageBody[512];
	char m_aMessageButton[512];

	CUIElement m_RefreshButton;
	CUIElement m_ConnectButton;

	// some settings
	static float ms_ButtonHeight;
	static float ms_ListheaderHeight;
	static float ms_ListitemAdditionalHeight;

	// for settings
	bool m_NeedRestartGraphics;
	bool m_NeedRestartSound;
	bool m_NeedRestartUpdate;
	bool m_SettingsTabLabelElementsInit = false;
	bool m_SettingsTabLabelsInit = false;
	bool m_SettingsTabSixup = false;
	bool m_NeedSendinfo;
	bool m_NeedSendDummyinfo;

	// 0.7 skins
	bool m_CustomSkinMenu = false;
	int m_TeePartSelected = protocol7::SKINPART_BODY;
	std::string m_SelectedSkin7Name;
	int m_SelectedSkinIndex7 = -1;
	int m_DeletedSkinIndex7 = -1;
	CLineInputBuffered<protocol7::MAX_SKIN_ARRAY_SIZE, protocol7::MAX_SKIN_LENGTH> m_SkinNameInput;
	bool m_SkinPartListNeedsUpdate = false;
	void PopupConfirmDeleteSkin7();

	// for map download popup
	int64_t m_DownloadLastCheckTime;
	int m_DownloadLastCheckSize;
	float m_DownloadSpeed;

	// for password popup
	CLineInput m_PasswordInput;

	// for call vote
	// 稳定行标识持有下拉状态，窗口缩放不改变当前选择或弹层 owner。
	using SSettingsRadioState = SSettingsChoiceState;
	std::unordered_map<const void *, SSettingsRadioState> m_SettingsRadioStates;
	SQmVoteMenuState m_QmVoteMenu;
	SQmPlayersMenuState m_QmPlayersMenu;
	CLineInputBuffered<VOTE_REASON_LENGTH> m_CallvoteReasonInput;
	CLineInputBuffered<64> m_FilterInput;
	CLineInputBuffered<64> m_ExcludeInput;
	bool m_ControlPageOpening;

	// demo
	enum
	{
		SORT_DEMONAME = 0,
		SORT_MARKERS,
		SORT_LENGTH,
		SORT_DATE,
	};

	enum EDemoBrowserSource
	{
		DEMO_BROWSER_SOURCE_DEMOS = 0,
		DEMO_BROWSER_SOURCE_SCREENSHOTS,
		NUM_DEMO_BROWSER_SOURCES,
	};

	class CDemoItem
	{
	public:
		char m_aFilename[IO_MAX_PATH_LENGTH];
		char m_aName[IO_MAX_PATH_LENGTH];
		bool m_IsDir;
		bool m_IsLink;
		int m_StorageType;
		time_t m_Date;
		bool m_DateLoaded;
		bool m_DateValid;
		int64_t m_Size;
		bool m_SizeLoaded;

		bool m_InfosLoaded;
		bool m_Valid;
		CDemoHeader m_Info{};
		CTimelineMarkers m_TimelineMarkers{};
		CMapInfo m_MapInfo{};

		bool IsDemoFile() const
		{
			return !m_IsDir && str_endswith_nocase(m_aFilename, ".demo") != nullptr;
		}

		bool IsPoseFile() const
		{
			return !m_IsDir && str_endswith_nocase(m_aFilename, ".poses") != nullptr;
		}

		bool IsReplayFile() const
		{
			return IsDemoFile() || IsPoseFile();
		}

		int NumMarkers() const
		{
			return std::clamp<int>(bytes_be_to_uint(m_TimelineMarkers.m_aNumTimelineMarkers), 0, MAX_TIMELINE_MARKERS);
		}

		int Length() const
		{
			return bytes_be_to_uint(m_Info.m_aLength);
		}

		unsigned MapSize() const
		{
			return bytes_be_to_uint(m_Info.m_aMapSize);
		}

		bool operator<(const CDemoItem &Other) const
		{
			return SortLess(Other, g_Config.m_BrDemoSort, g_Config.m_BrDemoSortOrder != 0);
		}

		bool SortLess(const CDemoItem &Other, int SortColumn, bool Descending) const
		{
			if(!str_comp(Other.m_aFilename, ".."))
				return false;
			if(!str_comp(m_aFilename, ".."))
				return true;
			if(m_IsDir && !Other.m_IsDir)
				return true;
			if(!m_IsDir && Other.m_IsDir)
				return false;

			const CDemoItem &Left = Descending ? Other : *this;
			const CDemoItem &Right = Descending ? *this : Other;

			if(SortColumn == SORT_DATE)
				return Left.m_Date < Right.m_Date;
			if(SortColumn != SORT_MARKERS && SortColumn != SORT_LENGTH)
				return str_comp_filenames(Left.m_aFilename, Right.m_aFilename) < 0;

			// 有可排序数据的回放固定放前面，其余条目按文件名排列。
			const bool HasMetadata = m_InfosLoaded && m_Valid && IsDemoFile();
			const bool OtherHasMetadata = Other.m_InfosLoaded && Other.m_Valid && Other.IsDemoFile();
			if(HasMetadata != OtherHasMetadata)
				return HasMetadata;
			if(!HasMetadata)
				return str_comp_filenames(Left.m_aFilename, Right.m_aFilename) < 0;

			if(SortColumn == SORT_MARKERS)
				return Left.NumMarkers() < Right.NumMarkers();
			return Left.Length() < Right.Length();
		}
	};

	struct SDemoSelectionEntry
	{
		char m_aFilename[IO_MAX_PATH_LENGTH];
		int m_StorageType;

		bool operator==(const SDemoSelectionEntry &Other) const
		{
			return m_StorageType == Other.m_StorageType && str_comp(m_aFilename, Other.m_aFilename) == 0;
		}
	};

	struct SDemoDeleteTarget
	{
		SDemoSelectionEntry m_Selection;
		bool m_IsDir;
	};

	char m_aCurrentDemoFolder[IO_MAX_PATH_LENGTH];
	char m_aDemoBrowserBaseFolder[IO_MAX_PATH_LENGTH] = "demos";
	char m_aDemoBrowserDirectorySetting[IO_MAX_PATH_LENGTH] = "";
	char m_aCurrentDemoSelectionName[IO_MAX_PATH_LENGTH];
	CLineInputBuffered<IO_MAX_PATH_LENGTH> m_DemoRenameInput;
	struct SDemoCuts
	{
		qm_demo_clips::CCutSelection m_Selection;
		qm_demo_clips::CPreview m_Preview;
		std::string m_Filename;
		std::string m_Source;
		bool m_Online = false;
	};
	SDemoCuts m_DemoCuts;
	SQmDemoExport m_DemoExport;
	// 回放期间手动追加的时间线标记（不写回 demo 文件；换 demo 即失效）
	std::vector<int> m_vDemoRuntimeMarkers;
	std::vector<int> m_vDemoTimelineMarkers;
	int m_aDemoMarkerFileSnapshot[MAX_TIMELINE_MARKERS] = {};
	int m_DemoMarkerFileCount = 0;
	char m_aDemoRuntimeMarkerSource[IO_MAX_PATH_LENGTH] = "";
	int m_DemoTransportCacheTotalTicks = -1;
	int m_DemoTransportCacheTickSpeed = 0;
	int m_DemoTransportCacheUiScale = 0;
	float m_DemoCachedTimeLabelWidth = 0.0f;
	float m_DemoCachedCurrentTimeWidth = 0.0f;
	float m_DemoCachedTimeSeparatorWidth = 0.0f;
	float m_DemoCachedTotalTimeWidth = 0.0f;
	int m_DemoSpeedWidthCacheKey = -1;
	int m_DemoSpeedWidthCacheUiScale = 0;
	float m_DemoCachedSpeedDropDownWidth = 0.0f;
	int m_DemoSpeedNamesExtraKey = -2;
	std::vector<std::string> m_vDemoSpeedNames;
	std::vector<const char *> m_vpDemoSpeedNames;
	bool m_DemoDisplayExpanded = false;
	CButtonContainer m_DemoDisplayButton;
	CButtonContainer m_DemoCameraButton;
	COnlineReplayShortcutClaims m_OnlineReplayShortcutClaims;
	CLineInputBuffered<IO_MAX_PATH_LENGTH> m_DemoSearchInput;
#if defined(CONF_VIDEORECORDER)
	// 编码器（M4）：留空 = 默认软件编码器；质量值留空 = 沿用 cl_video_crf
	CLineInputBuffered<64> m_DemoRenderEncoder;
	CLineInputBuffered<8> m_DemoRenderQuality;
	// 容器（M6）：mp4/mov/mkv，自定义预设使用
	CLineInputBuffered<8> m_DemoRenderContainer;
	// 输出分辨率（M7 超采样）：空 = 跟随窗口渲染分辨率；小于窗口 = 高倍渲染缩小
	CLineInputBuffered<8> m_DemoRenderOutputWidth;
	CLineInputBuffered<8> m_DemoRenderOutputHeight;
	// 分辨率下拉的会话选择：0 = 跟随窗口，1-4 = 固定档位，5 = 自定义。
	// 自定义期间输入宽高也不会自动跳回固定档位，避免输入到标准值时输入框突然收起。
	int m_DemoRenderResolutionPreset = -1;
	// 关键帧间隔（M9 UI）：空 = 沿用 qm_video_gop；剪辑切点只能落在关键帧上
	CLineInputBuffered<8> m_DemoRenderGop;
	// 预设选择（M6）：本会话（弹窗开→关）内的下拉状态，-1 = 未动过（跟随 qm_video_preset）。
	// 仅确认导出时落盘；手动改编码器/容器自动回到 0（Custom），避免 Ok 时被预设兜底覆盖用户选择。
	int m_DemoRenderPresetSel = -1;
	// 色彩采样会话态：-1 = 未动过（跟随 qm_video_pixfmt）。切换预设会写入这里而不是
	// 直接改配置，Abort 或只是打开弹窗看一眼不会永久改掉全局配置。
	int m_DemoRenderPixelFormat = -1;
	// 导出抗锯齿会话态：-2 = 未动过（跟随 qm_video_fsaa）。取值即配置语义
	// （-1 跟随全局 / 0 关 / 2/4/8 离屏多采样），只在确认导出时落盘。
	int m_DemoRenderFsaa = -2;
	// 弹窗打开时对编码器/质量/容器/分辨率/GOP 做一次性初始化（从当前配置回填）；
	// 之后不再每帧回填——否则用户清空输入想恢复默认时，下一帧就被旧配置值弹回。
	void InitDemoRenderInputs();
#endif
	int m_DemolistSelectedIndex;
	bool m_DemolistSelectedReveal = false;
	int m_DemolistStorageType;
	bool m_DemolistMultipleStorages = false;
	EDemoBrowserSource m_DemoBrowserSource;
	std::vector<SDemoSelectionEntry> m_vDemoSelection;
	std::vector<SDemoDeleteTarget> m_vDemoDeleteTargets;
	int m_DemoSelectionAnchorIndex = -1;
	CQmScreenshotEditor m_ScreenshotEditor;
	// 右侧预览复用网格缩略图缓存，只保留一次性的性能日志身份状态，不再持有第二个纹理。
	bool m_DemoScreenshotPreviewLogged = false;
	char m_aDemoScreenshotPreviewFolder[IO_MAX_PATH_LENGTH] = "";
	SDemoSelectionEntry m_DemoScreenshotPreviewSelection{};
	std::chrono::nanoseconds m_DemoScreenshotPreviewRequest{};
	size_t m_DemoHeaderFetchCursor = 0;

	// 合影地图选择：.poses 不带地图字段，打开与渲染共用同一份选择。
	// 已加载地图时直接沿用；没有地图时弹窗让玩家输入或从列表挑选。
	// 选择状态只属于当前这次请求，确认或取消后清空，不会带给下一次打开。
	struct SQmPoseMapState
	{
		qm_pose_map::CSelection m_Selection;
		CLineInputBuffered<IO_MAX_PATH_LENGTH> m_Input;
		// 复用地图上传卡片已有的索引：逐帧扫一遍 maps/ 与 downloadedmaps/。
		QmMapUpload::CSearchIndex m_Index;
		std::vector<QmMapUpload::SMapFile> m_vMatches;
		std::vector<std::string> m_vKnownPaths;
		CListBox m_ListBox;
		// 目录浏览：根列表是 maps/ 与 downloadedmaps/，点文件夹继续下钻。
		char m_aFolder[IO_MAX_PATH_LENGTH] = "";
		int m_StorageType = IStorage::TYPE_ALL;
		std::vector<QmMapUpload::SMapFile> m_vEntries;
		// 输入框里有玩家自己敲的内容时切到跨目录搜索；点文件夹回到浏览。
		bool m_SearchMode = false;
		// 我们写进输入框的值：用来区分「程序回填」和「玩家输入」。
		char m_aProgrammaticInput[IO_MAX_PATH_LENGTH] = "";
		// 选中项按路径记住：列表会随扫描和过滤重排，索引号不稳定。
		char m_aSelectedPath[IO_MAX_PATH_LENGTH] = "";
		char m_aCachedQuery[IO_MAX_PATH_LENGTH] = "";
		bool m_IndexStarted = false;
		// 只有点过确认之后才显示错误，刚打开时不该先报错。
		bool m_Attempted = false;
		bool m_FocusInput = false;
		// 渲染时多两行输出选项（png / webp、分辨率倍数）。
		bool m_RenderMode = false;
		// 0=png 1=webp
		int m_RenderOutput = 0;
		// 超采样倍数：1 / 2 / 4。输出尺寸 = 窗口渲染尺寸 × 倍数。
		int m_RenderScale = 1;
		// 实体层：用实体铺满背景，盖掉地图方块。默认打开。
		bool m_RenderEntityLayer = true;
		// 成片锐化强度 0-100。0 = 不处理；过高会在渐变背景上产生等值线。
		int m_RenderSharpen = 0;
	} m_QmPoseMap;
	// 合影预览 HUD：照回放播放 HUD 的样子做一张浮动卡片，但只放合影用得上的东西。
	// 预览没有时间轴，需要的是取景（缩放/适配）、实体层、拍一张、渲染和退出。
	struct SQmPoseHudState
	{
		bool m_Open = false;
		// 卡片拖动：一次拖动跨多帧，操作码与起始鼠标位置必须留在成员里。
		int m_DragOperation = 0;
		vec2 m_DragInitialMouse = vec2(0.0f, 0.0f);
		vec2 m_PositionOffset = vec2(0.0f, 0.0f);
		// 上一帧的卡片矩形：输入处理早于渲染，判断「鼠标在卡片外」只能用上一帧的位置。
		CUIRect m_CardRect = {0.0f, 0.0f, 0.0f, 0.0f};
	} m_QmPoseHud;
	// 弹窗自己吃鼠标和键盘：在回放播放态下也必须有光标，否则玩家点不到列表。
	bool QmPoseMapPopupOpen() const { return m_Popup == POPUP_QM_POSE_MAP; }
	// 预览 HUD 开着且会话还在：鼠标、输入和光标按「菜单活跃」对待，但不铺菜单页。
	bool QmPoseHudActive();
	// 由界面或引擎（Windows 双击 .poses）发起：没有地图时切到回放列表并弹出选择框。
	void QmRequestPoseMap(const char *pPosesPath, qm_pose_map::EAction Action, const char *pOutputName = nullptr);
	// 打开/渲染按钮的统一入口：有地图就立刻执行，没有就先让玩家选。
	void QmStartPoseAction(const char *pPosesPath, qm_pose_map::EAction Action, const char *pOutputName);
	// 预览与渲染是同一个弹窗里的两个按钮：动作由按钮传入，不再共用一条会变名的确认键。
	void QmConfirmPoseMap(qm_pose_map::EAction Action);
	void QmCancelPoseMap();
	void PopulateQmPoseMapBrowser();
	static int QmPoseMapScan(const CFsFileInfo *pInfo, int IsDir, int StorageType, void *pUser);
	// 列表行数：只有输入框里真的有字才算搜索结果，空输入始终回到目录浏览。
	int QmPoseMapRowCount();
	void RenderQmPoseMapPopup(CUIRect View);
	// 预览 HUD：回放 HUD 的卡片样式 + 合影自己的控件。
	void RenderQmPoseHud(CUIRect MainView);
	size_t m_DemoDateFetchCursor = 0;
	bool m_DemoHeaderFetchComplete = true;
	bool m_DemoDateFetchComplete = true;
	bool m_DemoBrowserMetadataBackgroundAllowed = true;
	std::shared_ptr<qm_demo_list::CListJob> m_pDemoListJob;
	std::shared_ptr<qm_demo_list::CMetadataJob> m_pDemoMetadataJob;
	bool m_DemoListLoading = false;
	bool m_DemoListPendingReset = false;
	bool m_DemoListLoaded = false;
	char m_aDemoListLoadedFolder[IO_MAX_PATH_LENGTH] = "";
	int m_DemoListLoadedStorageType = IStorage::TYPE_ALL;
	bool m_DemoListLoadedScreenshots = false;
	int m_DemoRenderSpeed = DEMO_SPEED_INDEX_DEFAULT;

	std::chrono::nanoseconds m_DemoPopulateStartTime{0};

	enum class ERankDemoDownloadStage
	{
		IDLE,
		FETCH_MANIFEST,
		FETCH_DEMO,
	};
	ERankDemoDownloadStage m_RankDemoDownloadStage = ERankDemoDownloadStage::IDLE;
	std::shared_ptr<IHttpRequest> m_pRankDemoManifestRequest;
	std::shared_ptr<IHttpRequest> m_pRankDemoRequest;
	std::string m_RankDemoMap;
	char m_aRankDemoManifestPath[IO_MAX_PATH_LENGTH] = "";
	char m_aRankDemoTempPath[IO_MAX_PATH_LENGTH] = "";
	char m_aRankDemoDestinationPath[IO_MAX_PATH_LENGTH] = "";
	// Rank 1 页面：待播放的官方回放缓存路径（断线确认后播放）
	char m_aPendingRankDemoPlayPath[IO_MAX_PATH_LENGTH] = "";
	// 地图回放页面：地图搜索框
	CLineInputBuffered<64> m_MapReplaySearchInput;
	// 影子页面：按玩家名过滤当前影子列表（只影响展示，不改动底层条目）
	CLineInputBuffered<64> m_GhostSearchInput;

	SDemoSelectionEntry DemoSelectionEntryFromItem(const CDemoItem &Item) const;
	bool IsDemoItemSelected(const CDemoItem &Item) const;
	bool IsDemoItemDeletable(const CDemoItem &Item) const;
	bool IsValidDemoIndex(int Index) const { return Index >= 0 && Index < (int)m_vpFilteredDemos.size(); }
	CDemoItem *GetSelectedDemo() const { return IsValidDemoIndex(m_DemolistSelectedIndex) ? m_vpFilteredDemos[m_DemolistSelectedIndex] : nullptr; }
	void SetDemoSelectionSingle(int Index);
	void ToggleDemoSelection(int Index);
	void SelectDemoRange(int StartIndex, int EndIndex, bool Additive);
	void SelectAllDemos();
	void SyncDemoSelection();
	int NumSelectedDemos() const;
	int NumSelectedDeletableDemos() const;
	void PrepareDemoDeleteTargetsFromSelection();
	void ResetDemoScreenshotPreview();
	bool IsDemoScreenshotPreviewItem(const CDemoItem &Item) const;
	void OpenDemoScreenshotViewer(const CDemoItem &Item);
	void SyncDemoScreenshotPreview();
	const CQmScreenshotManager::SThumbnail *LoadDemoScreenshotPreviewTexture(const CDemoItem &Item);
	void RenderDemoScreenshotDetails(CUIRect Contents, const CDemoItem &Item);
	void RenderDemoScreenshotWatermarkPreview(CUIRect PreviewRect, const CDemoItem &Item);
	bool DoDemoScreenshotWatermarkButton(const CUIRect &Rect);
	bool ApplyDemoScreenshotWatermark(const CDemoItem &Item);
	void PumpDemoScreenshotWatermark();
	void DemolistOnUpdate(bool Reset);
	void DemolistSelectNeighbor();
	void DemolistPopulate(bool UpdateSelection = false);
	void DemolistPopulateSync();
	void DemolistApplyEntries(std::vector<qm_demo_list::SEntry> &&vEntries, bool UpdateSelection);
	void DemolistFinish(bool UpdateSelection);
	void DemolistPoll();
	void DemolistCancelJob();
	bool EnsureDemoDate(CDemoItem &Item);
	bool EnsureDemoSize(CDemoItem &Item);
	void EnsureAllDemoDates();
	void ResetDemoBrowserMetadataProgress();
	void AdvanceDemoBrowserMetadata(int HeaderBudget, int DateBudget, const char *pTrigger, int VisibleFirst = -1, int VisibleEnd = -1);
	const char *DemoBrowserBaseFolder() const;
	bool DemoBrowserBrowsingScreenshots() const;
	bool DemoBrowserSupportedFile(const char *pName) const;
	void SetDemoBrowserSource(EDemoBrowserSource Source);
	void ResetDemoBrowserFolder();
	void SyncDemoBrowserDirectory();

	// friends
	class CFriendItem
	{
		char m_aName[MAX_NAME_LENGTH];
		char m_aClan[MAX_CLAN_LENGTH];
		char m_aCategory[IFriends::MAX_FRIEND_CATEGORY_LENGTH];
		const CServerInfo *m_pServerInfo;
		int m_FriendState;
		bool m_IsPlayer;
		bool m_IsAfk;
		// skin info 0.6
		char m_aSkin[MAX_SKIN_LENGTH];
		bool m_CustomSkinColors;
		int m_CustomSkinColorBody;
		int m_CustomSkinColorFeet;
		// skin info 0.7
		char m_aaSkin7[protocol7::NUM_SKINPARTS][protocol7::MAX_SKIN_LENGTH];
		bool m_aUseCustomSkinColor7[protocol7::NUM_SKINPARTS];
		int m_aCustomSkinColor7[protocol7::NUM_SKINPARTS];

	public:
		CFriendItem(const CFriendInfo *pFriendInfo) :
			m_pServerInfo(nullptr),
			m_IsPlayer(false),
			m_IsAfk(false),
			m_CustomSkinColors(false),
			m_CustomSkinColorBody(0),
			m_CustomSkinColorFeet(0)
		{
			str_copy(m_aName, pFriendInfo->m_aName);
			str_copy(m_aClan, pFriendInfo->m_aClan);
			str_copy(m_aCategory, pFriendInfo->m_aCategory[0] != '\0' ? pFriendInfo->m_aCategory : IFriends::DEFAULT_CATEGORY);
			m_FriendState = m_aName[0] == '\0' ? IFriends::FRIEND_CLAN : IFriends::FRIEND_PLAYER;
			m_aSkin[0] = '\0';
			for(int Part = 0; Part < protocol7::NUM_SKINPARTS; Part++)
			{
				m_aaSkin7[Part][0] = '\0';
				m_aUseCustomSkinColor7[Part] = false;
				m_aCustomSkinColor7[Part] = 0;
			}
		}
		CFriendItem(const CServerInfo::CClient &CurrentClient, const CServerInfo *pServerInfo, const char *pCategory) :
			m_pServerInfo(pServerInfo),
			m_FriendState(CurrentClient.m_FriendState),
			m_IsPlayer(CurrentClient.m_Player),
			m_IsAfk(CurrentClient.m_Afk),
			m_CustomSkinColors(CurrentClient.m_CustomSkinColors),
			m_CustomSkinColorBody(CurrentClient.m_CustomSkinColorBody),
			m_CustomSkinColorFeet(CurrentClient.m_CustomSkinColorFeet)
		{
			str_copy(m_aName, CurrentClient.m_aName);
			str_copy(m_aClan, CurrentClient.m_aClan);
			str_copy(m_aCategory, pCategory != nullptr && pCategory[0] != '\0' ? pCategory : IFriends::DEFAULT_CATEGORY);
			str_copy(m_aSkin, CurrentClient.m_aSkin);
			for(int Part = 0; Part < protocol7::NUM_SKINPARTS; Part++)
			{
				str_copy(m_aaSkin7[Part], CurrentClient.m_aaSkin7[Part]);
				m_aUseCustomSkinColor7[Part] = CurrentClient.m_aUseCustomSkinColor7[Part];
				m_aCustomSkinColor7[Part] = CurrentClient.m_aCustomSkinColor7[Part];
			}
		}

		const char *Name() const { return m_aName; }
		const char *Clan() const { return m_aClan; }
		const char *Category() const { return m_aCategory; }
		const CServerInfo *ServerInfo() const { return m_pServerInfo; }
		int FriendState() const { return m_FriendState; }
		bool IsPlayer() const { return m_IsPlayer; }
		bool IsAfk() const { return m_IsAfk; }
		// 0.6 skin
		const char *Skin() const { return m_aSkin; }
		bool CustomSkinColors() const { return m_CustomSkinColors; }
		int CustomSkinColorBody() const { return m_CustomSkinColorBody; }
		int CustomSkinColorFeet() const { return m_CustomSkinColorFeet; }
		// 0.7 skin
		const char *Skin7(int Part) const { return m_aaSkin7[Part]; }
		bool UseCustomSkinColor7(int Part) const { return m_aUseCustomSkinColor7[Part]; }
		int CustomSkinColor7(int Part) const { return m_aCustomSkinColor7[Part]; }

		const void *ListItemId() const { return &m_aName; }
		const void *RemoveButtonId() const { return &m_FriendState; }
		const void *CommunityTooltipId() const { return &m_IsPlayer; }
		const void *SkinTooltipId() const { return &m_aSkin; }

		bool operator<(const CFriendItem &Other) const
		{
			const int Result = str_comp_nocase(m_aName, Other.m_aName);
			return Result < 0 || (Result == 0 && str_comp_nocase(m_aClan, Other.m_aClan) < 0);
		}
	};
	CQmBrowserFriendList m_BrowserFriendList;
	CQmBrowserFollowSearch m_BrowserFollowSearch;
	CLineInputBuffered<MAX_NAME_LENGTH> m_BrowserPlayerFollowInput;
	CLineInputBuffered<MAX_CLAN_LENGTH> m_BrowserClanFollowInput;
	bool m_BrowserClanSearchMode = false;
	bool m_BrowserClanInputFocusPending = false;
	struct SLocalEasedProgress
	{
		float m_From = 1.0f;
		float m_To = 1.0f;
		int64_t m_StartTick = 0;
		float Current(int64_t Now, int64_t Freq) const;
		void Retarget(float Target, int64_t Now, int64_t Freq);
		void SnapTo(float Value)
		{
			m_From = Value;
			m_To = Value;
			m_StartTick = 0;
		}
	};
	struct SFollowedClanUi
	{
		bool m_Expanded = true;
		SLocalEasedProgress m_Progress;
		CButtonContainer m_CopyButton;
		CButtonContainer m_RemoveButton;
	};
	std::unordered_map<std::string, SFollowedClanUi> m_FollowedClanUi;
	uint64_t m_FollowedClanUiRevision = 0;
	char m_aFollowedClanLocateTag[MAX_CLAN_LENGTH] = {};

	std::vector<unsigned char> m_vFriendsCategoryExpanded;
	std::vector<std::string> m_vFriendsCategoryNames;
	std::vector<CButtonContainer> m_vFriendsCategoryManageButtons;
	std::string m_FriendsCategoryExpandedStateCache;
	bool m_FriendsCategoryExpandedLoaded = false;
	std::vector<std::string> m_vFriendTooltipText;
	int m_FriendAddCategoryIndex = 0;
	CUi::SSelectionPopupContext m_FriendsAddCategoryPopupContext;
	std::vector<std::string> m_vFriendAddCategoryNames;
	bool m_HasFriendAddCategory = false;
	bool m_OpenFriendAddCategoryPopup = false;
	char m_aFriendAddCategoryName[MAX_NAME_LENGTH] = {0};
	char m_aFriendAddCategoryClan[MAX_CLAN_LENGTH] = {};
	char m_aFriendLocateName[MAX_NAME_LENGTH] = {};
	char m_aFriendLocateClan[MAX_CLAN_LENGTH] = {};
	class CFriendsCategoryPopupContext : public SPopupMenuId
	{
	public:
		enum EMode
		{
			MODE_ACTIONS,
			MODE_ADD,
			MODE_RENAME,
		};

		CMenus *m_pMenus = nullptr;
		char m_aCategoryName[IFriends::MAX_FRIEND_CATEGORY_LENGTH] = {};
		char m_aAddFriendTarget[MAX_NAME_LENGTH] = {};
		char m_aAddFriendTargetClan[MAX_CLAN_LENGTH] = {};
		EMode m_Mode = MODE_ACTIONS;
		CLineInputBuffered<IFriends::MAX_FRIEND_CATEGORY_LENGTH> m_NameInput;
		CButtonContainer m_AddButton;
		CButtonContainer m_RenameButton;
		CButtonContainer m_DeleteButton;
		CButtonContainer m_ExpandClansButton;
		CButtonContainer m_CollapseClansButton;
		CButtonContainer m_ConfirmButton;
		CButtonContainer m_CancelButton;
	} m_FriendsCategoryPopupContext;
	CUi::SSelectionPopupContext m_FriendsMoveCategoryPopupContext;
	std::vector<std::string> m_vFriendMoveCategoryNames;
	bool m_HasMoveCategoryFriend = false;
	char m_aMoveCategoryFriendName[MAX_NAME_LENGTH] = {0};
	char m_aMoveCategoryFriendClan[MAX_CLAN_LENGTH] = {0};
	enum EFriendAction
	{
		FRIEND_ACTION_MOVE_CATEGORY = 0,
		FRIEND_ACTION_EDIT_NOTE,
		FRIEND_ACTION_CLEAR_NOTE,
		FRIEND_ACTION_FOLLOW,
		FRIEND_ACTION_STOP_FOLLOW,
		FRIEND_ACTION_FOLLOW_PLAYER,
		FRIEND_ACTION_FOLLOW_CLAN,
		FRIEND_ACTION_COPY_NAME,
		FRIEND_ACTION_REMOVE,
	};
	CUi::SSelectionPopupContext m_FriendsActionPopupContext;
	std::vector<EFriendAction> m_vFriendsActionEntries;
	bool m_HasFriendAction = false;
	char m_aFriendActionName[MAX_NAME_LENGTH] = {0};
	char m_aFriendActionClan[MAX_CLAN_LENGTH] = {0};
	std::string m_FriendActionServerAddress;
	class CFriendNotePopupContext : public SPopupMenuId
	{
	public:
		CMenus *m_pMenus = nullptr;
		char m_aName[MAX_NAME_LENGTH] = {0};
		char m_aClan[MAX_CLAN_LENGTH] = {0};
		CLineInputBuffered<IFriends::MAX_FRIEND_NOTE_LENGTH> m_NoteInput;
		CButtonContainer m_ConfirmButton;
		CButtonContainer m_CancelButton;
	} m_FriendNotePopupContext;
	// 服务器列表与投票页共用的地图预览弹窗与缓存。
	CQmMapPreviewPanel m_MapPreviewPanel;
	CQmMapPreviewPanel::SContext m_MapPreviewPopupContext;
	bool m_HasRemoveFriend = false;
	char m_aRemoveFriendName[MAX_NAME_LENGTH] = {0};
	char m_aRemoveFriendClan[MAX_CLAN_LENGTH] = {0};
	int m_RemoveFriendState = IFriends::FRIEND_NO;

	// found in menus.cpp
	void Render();
	void RenderPopupFullscreen(CUIRect Screen);
	CUIElement m_ConnectionPopupText;
	CUIElement m_LoadingPopupText;
	void RenderPopupConnecting(CUIRect Screen);
	void RenderPopupLoading(CUIRect Screen);
	void PopupConfirmRestoreConfigPackage() const;
	// 切往编辑器或外部媒体目录时返回 true，本帧跳过菜单正文。
	bool RenderMenubar(CUIRect Box, IClient::EClientState ClientState);
	int DoSegmentedChoiceInternal(CButtonContainer *pButtons, const char *const *ppLabels, int Count, int Current, const CUIRect &Segments, float Rounding, const ui_widget::SCapsuleTabBarStyle *pCapsuleStyle, float FontSize, const void *pConfigValue, const void *pSecondConfigValue, bool Navigation, bool AllowDropdown = true);
	void RenderNews(CUIRect MainView) const;
	void RenderStatistics(CUIRect MainView);
	// 启动赞助提醒浮层（实现见 components/qmclient/menus_qmclient.cpp）。
	void RenderSponsorNudge(CUIRect Screen);
	static void ConchainBackgroundEntities(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	static void ConchainUpdateMusicState(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	void UpdateMusicState() const;

	// found in menus_demo.cpp
	char m_DemoSeekBarId = 0;
	int m_DemoControlsDragOperation = 0;
	vec2 m_DemoControlsDragInitialMouse = vec2(0.0f, 0.0f);
	vec2 m_DemoControlsPositionOffset = vec2(0.0f, 0.0f);
	bool m_PausedBeforeSeeking;
	bool m_DemoTouchSeeking = false;
	float m_PrevSeekAmount;
	float m_LastPauseChange = -1.0f;
	float m_LastSpeedChange = -1.0f;
	static constexpr int DEFAULT_SKIP_DURATION_INDEX = 3;
	int m_SkipDurationIndex = DEFAULT_SKIP_DURATION_INDEX;
	bool FetchHeader(CDemoItem &Item);
	void FetchAllHeaders();
	void StartDemoMetadataJob();
	void ApplyDemoMetadataResults(std::vector<qm_demo_list::SMetadataResult> &&vResults);
	IDemoPlayer *PlaybackPlayer() const;
	uint64_t m_OnlineReplayControlsGeneration = 0;
	bool m_DemoControlsWereOnline = false;
	// 查看模式控制卡最近一帧的实际矩形（含拖动偏移），供“点外部关闭”判定。
	CUIRect m_OnlineReplayPanelRect = {};
	void HandleDemoSeeking(float PositionToSeek, float TimeToSeek, int TickToSeek = -1, bool PreserveClipPreview = false);
	void RenderDemoCard(const CUIRect &Rect, bool Popup = false);
	void RenderDemoPlayer(CUIRect MainView);
	void SyncDemoCuts();
	void PreviewDemoCut();
	void RenderDemoCutBar(CUIRect Bar, float ButtonSize, bool Enabled);
	void RenderDemoCutHighlights(CUIRect SeekBar, float Rounding);
	void OpenPlayerDemoExport();
	void OpenBrowserDemoExport();
	int NumSelectedExportableDemos() const;
	void OpenDemoExport(std::vector<qm_demo_export::SSource> vSources, bool FromPlayer);
	void CloseDemoExport(bool RestorePlayback = true);
	void RebuildDemoExportPlan();
	void StartDemoExportQueue();
	void UpdateDemoExport();
	void FinishDemoExport();
	void PromptCancelDemoExport();
	void RenderDemoExportPopup(CUIRect Screen);
	void RenderDemoExportCuts(CUIRect &View, int &PreviewIndex, int &DeleteIndex);
	void RenderDemoExportOptions(CUIRect &View);
	void RenderDemoExportSummary(CUIRect &View);
#if defined(CONF_VIDEORECORDER)
	void ApplyDemoVideoOptions();
#endif
	// 回放/导出共用的显示选项面板与其折叠开关；WithToggles=false 时只渲染标题与三组段选
	//（渲染弹窗平铺用，HUD/聊天开关由弹窗主区提供）。
	void RenderDemoDisplaySettings(CUIRect View, bool Enabled = true, bool WithToggles = true, CConfig *pExportOptions = nullptr);
	// 渲染回放确认弹窗中的视频导出分组（分辨率/编码器/容器/画质/导出预设/GOP/名称/范围）。
	void RenderDemoExportSettings(CUIRect View, bool Advanced);
	// 渲染回放确认弹窗中的播放选项分组（HUD/聊天/声音开关与导出速度）。
	void RenderDemoPlaybackSettings(CUIRect View);
	// 渲染回放确认弹窗中的视频编码分组（cl_video_crf / cl_video_preset / cl_video_recorder_fps），
	// 改动即时写 g_Config。
	void RenderDemoEncodeSettings(CUIRect View);
	void RenderDemoCameraPanel(CUIRect View, bool Enabled);
	bool m_DemoBrowserListInitialized = false;
	void RenderDemoBrowser(CUIRect MainView);
	void RenderDemoBrowserList(CUIRect ListView, bool &WasListboxItemActivated);
	void RenderDemoScreenshotGallery(CUIRect ListBox, bool &WasListboxItemActivated);
	void RenderDemoBrowserDetails(CUIRect DetailsView);
	void RenderDemoBrowserButtons(CUIRect ButtonsView, bool WasListboxItemActivated);
	void StartRankDemoDownload(const char *pMapName);
	void UpdateRankDemoDownload();
	void FinishRankDemoDownload(bool Success, const char *pMessage);
	void PopupConfirmPlayDemo();
	void PopupConfirmDeleteDemo();
	void PopupConfirmDeleteFolder();
	void PopupConfirmDeleteSelectedDemos();
	static void ConchainDemoPlay(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	static void ConchainDemoSpeed(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);

	// found in menus_ingame.cpp
	STextContainerIndex m_MotdTextContainerIndex;
	struct SIngameServerInfoTextSnapshot
	{
		unsigned m_ServerNameHash = 0;
		unsigned m_AddressHash = 0;
		unsigned m_PingHash = 0;
		unsigned m_VersionHash = 0;
		unsigned m_PasswordHash = 0;
		unsigned m_GameTypeHash = 0;
		unsigned m_MapHash = 0;
		unsigned m_ScoreLimitHash = 0;
		unsigned m_TimeLimitHash = 0;
		unsigned m_RoundHash = 0;
		unsigned m_TeamsHash = 0;
		unsigned m_PlayersHash = 0;
	};
	struct SIngameMotdParagraphCache
	{
		static constexpr int INGAME_MOTD_PARAGRAPH_CHUNK_BYTES = 24;
		unsigned m_TextHash = 0;
		float m_Width = 0.0f;
		float m_FontSize = 0.0f;
		int64_t m_UpdateTime = -1;
		bool m_Valid = false;
		unsigned m_PendingTextHash = 0;
		CUIRect m_PendingRect;
		float m_PendingWidth = 0.0f;
		float m_PendingFontSize = 0.0f;
		int64_t m_PendingUpdateTime = -1;
		uint64_t m_PendingFrame = 0;
		bool m_Pending = false;
		STextContainerIndex m_BuildTextContainerIndex;
	};
	struct SMenuSnapshotTextKey
	{
		std::string m_Scope;
		unsigned m_TextHash = 0;
		int m_Width = 0;
		int m_FontSize = 0;
		int m_Align = 0;
		uint64_t m_LocaleHash = 0;
		uint64_t m_UiScaleHash = 0;
		bool operator==(const SMenuSnapshotTextKey &Other) const
		{
			return m_Scope == Other.m_Scope &&
			       m_TextHash == Other.m_TextHash &&
			       m_Width == Other.m_Width &&
			       m_FontSize == Other.m_FontSize &&
			       m_Align == Other.m_Align &&
			       m_LocaleHash == Other.m_LocaleHash &&
			       m_UiScaleHash == Other.m_UiScaleHash;
		}
	};
	struct SMenuSnapshotTextKeyHash
	{
		size_t operator()(const SMenuSnapshotTextKey &Key) const
		{
			size_t Hash = std::hash<std::string>{}(Key.m_Scope);
			Hash ^= (size_t)Key.m_TextHash + 0x9e3779b9 + (Hash << 6) + (Hash >> 2);
			Hash ^= (size_t)Key.m_Width + 0x9e3779b9 + (Hash << 6) + (Hash >> 2);
			Hash ^= (size_t)Key.m_FontSize + 0x9e3779b9 + (Hash << 6) + (Hash >> 2);
			Hash ^= (size_t)Key.m_Align + 0x9e3779b9 + (Hash << 6) + (Hash >> 2);
			Hash ^= (size_t)Key.m_LocaleHash + 0x9e3779b9 + (Hash << 6) + (Hash >> 2);
			Hash ^= (size_t)Key.m_UiScaleHash + 0x9e3779b9 + (Hash << 6) + (Hash >> 2);
			return Hash;
		}
	};
	struct SMenuSnapshotTextEntry
	{
		CUIElement m_Element;
		std::string m_Text;
		CUIRect m_Rect;
		float m_Size = 0.0f;
		int m_Align = 0;
		SLabelProperties m_LabelProps;
		bool m_Ready = false;
		CUIElement *m_pLastReadyElement = nullptr;
	};
	std::unordered_map<SMenuSnapshotTextKey, SMenuSnapshotTextEntry, SMenuSnapshotTextKeyHash> m_SnapshotTextCache;
	std::unordered_map<std::string, CUIElement *> m_SnapshotTextLastReadyByScope;
	std::vector<SMenuSnapshotTextKey> m_SnapshotTextPending;
	struct SMenuTextContainerBuildRequest
	{
		bool m_IngameScope = false;
		CUIElement *m_pElement = nullptr;
		CQmUiLifetime::CWeakRef m_ElementLifetime;
		std::string m_Text;
		CUIRect m_Rect;
		float m_Size = 0.0f;
		int m_Align = 0;
		SLabelProperties m_LabelProps;
		int m_StrLen = -1;
		int m_ReadCursorGlyphCount = -1;
	};
	std::vector<SMenuTextContainerBuildRequest> m_vMenuTextContainerBuildRequests;
	SIngameServerInfoTextSnapshot m_IngameServerInfoTextSnapshot;
	SIngameMotdParagraphCache m_IngameMotdParagraphCache;
	QmMapUpload::CUpload m_QmMapUpload;
	// 地图上传选择器（卡片目录的 qm:map_upload 卡使用）：带搜索的文件列表弹窗。
	// 本地差异：远程命名空间为小写 qm_map_upload，本地既有为 QmMapUpload（全树 23 处引用），
	// 此处按本地命名空间书写；m_QmMapUpload 本地已存在，不重复声明。
	using SQmMapUploadFile = QmMapUpload::SMapFile;
	class CQmMapUploadPicker : public SPopupMenuId
	{
	public:
		CMenus *m_pMenus = nullptr;
		char m_aFolder[IO_MAX_PATH_LENGTH] = "";
		int m_StorageType = IStorage::TYPE_ALL;
		int m_Selected = -1;
		std::vector<SQmMapUploadFile> m_vFiles;
		CLineInputBuffered<IO_MAX_PATH_LENGTH> m_SearchInput;
		QmMapUpload::CSearchIndex m_SearchIndex;
		CListBox m_ListBox;
		CButtonContainer m_CancelButton;
	} m_QmMapUploadPicker;
	char m_aQmMapUploadPath[IO_MAX_PATH_LENGTH] = "";
	char m_aQmMapUploadPlayer[MAX_NAME_LENGTH] = "";
	int m_QmMapUploadStorageType = IStorage::TYPE_ALL;
	void PopulateQmMapUploadPicker();
	static int QmMapUploadScan(const CFsFileInfo *pInfo, int IsDir, int StorageType, void *pUser);
	static CUi::EPopupMenuFunctionResult PopupQmMapUploadPicker(void *pContext, CUIRect View, bool Active);
	const char *QmMapUploadPlayerName() const;
	void RenderGame(CUIRect MainView);
	void PopupConfirmDisconnect();
	void PopupConfirmDisconnectDummy();
	void PopupConfirmDiscardTouchControlsChanges();
	void PopupConfirmResetTouchControls();
	void PopupConfirmImportTouchControlsClipboard();
	void PopupConfirmDeleteButton();
	void PopupCancelDeselectButton();
	void PopupConfirmSelectedNotVisible();
	void PopupConfirmChangeSelectedButton();
	void PopupCancelChangeSelectedButton();
	void PopupConfirmTurnOffEditor();
	void PopupConfirmOpenWiki() const;
	void RenderPlayers(CUIRect MainView);
	void RenderServerInfo(CUIRect MainView);
	void RenderServerInfoMotd(CUIRect Motd);
	CQmMapTagsPanel m_MapTagsPanel;
	void PrepareIngameServerInfoTextRuntime(const CUIRect *pMainView = nullptr);
	void RenderIngameServerInfoValueCached(const char *pTextId, unsigned &TextHash, const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &LabelProps = {});
	void RenderSnapshotTextContainer(CUIElement &Element, const CUIRect *pRect) const;
	bool RequestSnapshotTextContainer(const char *pScope, const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &LabelProps, CUIElement **ppReadyElement = nullptr);
	void DrainSnapshotTextContainers();
	bool RequestIngameMotdParagraphCache(CUIRect Motd, float FontSize);
	bool IngameMotdParagraphCacheMatches(CUIRect Motd, float FontSize) const;
	void DrainIngameMotdParagraphCache(CUIRect Motd, float FontSize, bool Visible);
	bool RenderIngameMotdParagraph(CUIRect Motd);
	void DrainIngameUiSnapshotTextRuntime();
	void DrainIngameUiTextRuntime(bool MotdVisible);
	void RenderServerControl(CUIRect MainView);

public:
private:
	void RenderServerVoteList(CUIRect MainView);
	void RenderVoteMapLibrary(CUIRect MainView);
	void RenderUnfinishedMaps(CUIRect MainView);
	void RenderVotePlayerList(CUIRect MainView, bool MoveToSpectators);

	// found in menus_browser.cpp
	int m_SelectedIndex;
	int m_SelectedServerIndex = -1;
	bool m_ServerBrowserShouldRevealSelection;
	std::vector<CUIElement *> m_avpServerBrowserUiElements[IServerBrowser::NUM_TYPES];
	void RenderServerbrowserServerList(CUIRect View, bool &WasListboxItemActivated);
	void RenderServerbrowserStatusBox(CUIRect StatusBox, bool WasListboxItemActivated, bool TextInputWasActive);
	// 地图预览弹窗：行内触发（悬停 200ms / 右键）与弹层内容。
	void OpenMapPreviewPopup(const CServerInfo *pItem);
	void Connect(const char *pAddress);
	void PopupConfirmSwitchServer();
	void RenderServerbrowserFilters(CUIRect View);
	void RenderServerbrowserFilterPresets(CUIRect &View);
	void RenderServerbrowserFilterForm(CUIRect &View);
	void ResetServerbrowserFilters();
	void SyncServerBrowserSearchInputs();
	void RenderServerbrowserDDNetFilter(CUIRect View,
		IFilterList &Filter,
		float ItemHeight, int MaxItems, int ItemsPerRow,
		CScrollRegion &ScrollRegion, std::vector<unsigned char> &vItemIds,
		bool UpdateCommunityCacheOnChange,
		const std::function<const char *(int ItemIndex)> &GetItemName,
		const std::function<void(int ItemIndex, CUIRect Item, const void *pItemId, bool Active)> &RenderItem);
	void RenderServerbrowserCommunitiesFilter(CUIRect View, float ExpandT);
	void RenderServerbrowserCountriesFilter(CUIRect View);
	void RenderServerbrowserTypesFilter(CUIRect View);
	struct SPopupCountrySelectionContext
	{
		CMenus *m_pMenus = nullptr;
		int m_Selection = -1;
		bool m_New = false;
		CLineInputBuffered<64> m_FilterInput;
	};
	static CUi::EPopupMenuFunctionResult PopupCountrySelection(void *pContext, CUIRect View, bool Active);
	// QmClient: 字体商店弹层（可搜索的在线字体卡片网格）。
	static CUi::EPopupMenuFunctionResult PopupFontStore(void *pContext, CUIRect View, bool Active);
	struct SPopupSettingsCountrySelectionContext
	{
		CMenus *m_pMenus = nullptr;
		int *m_pCountry = nullptr;
		int m_Selection = -1;
		bool m_New = false;
		CLineInputBuffered<64> m_FilterInput;
	};
	static CUi::EPopupMenuFunctionResult PopupSettingsCountrySelection(void *pContext, CUIRect View, bool Active);
	void RenderServerbrowserInfo(CUIRect View);
	void RenderServerbrowserInfoScoreboard(CUIRect View, const CServerInfo *pSelectedServer);
	void RenderServerbrowserFriends(CUIRect View);
	float RenderServerbrowserFriendsSearch(CUIRect View);
	void RenderBrowserFriendServerLine(CUIRect Area, const CServerInfo &Server, const void *pTooltipId, float FontSize, int64_t CommunityIconEntryStart = 0);
	void RenderBrowserQuickFollowClan(CUIRect Area, const char *pTag, CButtonContainer &Button);
	void FocusBrowserClanSearch();
	void OpenBrowserPlayerFollowCategories(const char *pName, const char *pClan);
	void AddBrowserFollowedPlayer(const char *pName, const char *pClan, const char *pCategory);
	void AddBrowserFollowedClan(const char *pTag);
	void ExpandBrowserFriendsCategory(int CategoryIndex);
	void LocateBrowserFollowedPlayer(const char *pName, const char *pClan);
	void LocateBrowserFollowedClan(const char *pTag);
	void ShowBrowserUnfollowConfirmation(const char *pName, const char *pClan);
	CQmMapDifficultyCatalog m_MapDifficultyCatalog;
	// 难度缓存合批落盘：多次请求结果在同一窗口内只写一次磁盘。
	int64_t m_NextDifficultySave = 0;
	CQmScreenshotManager m_ScreenshotManager;
	CQmLocalSaveDisplayCache m_LocalSaveDisplay;
	void RenderServerbrowserFavoriteMaps(CUIRect View);
	static CUi::EPopupMenuFunctionResult PopupFriendsCategory(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupFriendNote(void *pContext, CUIRect View, bool Active);
	void FriendlistOnUpdate();
	void ApplyFriendsCategoryExpandedState();
	void SaveFriendsCategoryExpandedState();
	void RefreshFriendsCategoryNames();
	void PopupConfirmRemoveFriend();
	void PopupCancelRemoveFriend();
	void RenderServerbrowserTabBar(CUIRect TabBar);
	void RenderServerbrowserToolBox(CUIRect ToolBox);
	void RenderServerbrowser(CUIRect MainView, bool DrawBackground);
	template<typename F>
	bool PrintHighlighted(const char *pName, F &&PrintFn);
	CTeeRenderInfo GetTeeRenderInfo(vec2 Size, const char *pSkinName, bool CustomSkinColors, int CustomSkinColorBody, int CustomSkinColorFeet) const;
	static void ConchainFriendlistUpdate(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	static void ConchainFavoritesUpdate(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	static void ConchainCommunitiesUpdate(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	static void ConchainUiPageUpdate(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	void UpdateCommunityCache(bool Force);

	// found in menus_settings.cpp
	void RenderLanguageSettings(CUIRect MainView);
	bool RenderLanguageSelection(CUIRect MainView, const SSettingsContentMetrics *pMetrics = nullptr);
	void RenderThemeSelection(CUIRect MainView, const SSettingsContentMetrics *pMetrics = nullptr);
	void RenderSettingsGeneral(CUIRect MainView);
	void RenderSettingsPlayer(CUIRect MainView);
	void RenderSettingsTeeIdentity(CUIRect MainView, CUIRect *pFlagButton, float BodySize = ui_token::font::BODY, bool StackFields = false);
	void RenderSettingsTee(CUIRect MainView);
	bool ProcessSettingsTeeEditorInput(CUIRect Content, const SSettingsContentMetrics &Metrics);
	void CommitSettingsTeeSkinEdits() const;
	void RenderSettingsTeeEditor(CUIRect Content, const SSettingsContentMetrics &Metrics);
	void RenderSettingsTeePreviewMode(const CUIRect &Row, const SSettingsContentMetrics &Metrics);
	void SetSettingsTeeDrownPreviewFrozen(bool Frozen);
	void RenderSettingsTeeDrownPreview(const CUIRect &Rect, const SSettingsContentMetrics &Metrics, bool InputPass);
	IGraphics::CRenderTargetHandle m_TeeDrownTarget;
	int m_TeeDrownTargetWidth = 0;
	int m_TeeDrownTargetHeight = 0;
	CUIRect m_aTeeDrownHitBoxes[3]{};
	int m_TeeDrownClickedSample = -1;
	void RenderSettingsTeeOptions(CUIRect Content, const SSettingsContentMetrics &Metrics);
	void RenderSettingsTeeSkinList(CUIRect Content, const SSettingsContentMetrics &Metrics);
	void AdvanceSettingsTeeSkinListOffscreen();
	void RenderSettingsTeeSkinQueue(CUIRect Content, const SSettingsContentMetrics &Metrics);
	void RenderSettingsTeeGlow(CUIRect Content, const SSettingsContentMetrics &Metrics);
	void RenderSettingsGlint(CUIRect &Content, const SSettingsContentMetrics &Metrics, bool ReadOnly);
	void RefreshSettingsTeeSkins(int VisibleRows = 0, const char *pFirstVisibleSkin = "");
	void RenderSettingsTee7(CUIRect MainView);
	void RenderSettingsTee7Content(CUIRect MainView, const SSettingsContentMetrics &Metrics);
	void RenderSettingsTeeCustom7(CUIRect MainView, const SSettingsContentMetrics &Metrics);
	void RenderSkinSelection7(CUIRect MainView, float BodySize);
	void RenderSkinPartSelection7(CUIRect MainView, float BodySize);
	void RenderSettingsGraphics(CUIRect MainView);
	void RenderSettingsSound(CUIRect MainView);
	void RenderSettings(CUIRect MainView);
	void RenderSettingsCustom(CUIRect MainView);

	std::vector<CButtonContainer> m_vButtonContainersNamePlateShow = {{}, {}, {}, {}, {}, {}};
	std::vector<CButtonContainer> m_vButtonContainersNamePlateHookStrongWeakScope = {{}, {}, {}, {}, {}};
	std::vector<CButtonContainer> m_vButtonContainersNamePlateKeyPresses = {{}, {}, {}, {}};
	std::vector<CButtonContainer> m_vButtonContainersAntiPingPlayers = {{}, {}, {}};
	class CMapListItem
	{
	public:
		char m_aFilename[IO_MAX_PATH_LENGTH];
		char m_aValuePrefix[IO_MAX_PATH_LENGTH] = "";
		bool m_IsDirectory;
	};
	class CPopupMapPickerContext
	{
	public:
		std::vector<CMapListItem> m_vMaps;
		char m_aCurrentMapFolder[IO_MAX_PATH_LENGTH] = "";
		char m_aRootPath[IO_MAX_PATH_LENGTH] = "maps";
		char m_aFallbackRootPath[IO_MAX_PATH_LENGTH] = "";
		char m_aValuePrefix[IO_MAX_PATH_LENGTH] = "";
		char m_aFallbackValuePrefix[IO_MAX_PATH_LENGTH] = "";
		char m_aListingValuePrefix[IO_MAX_PATH_LENGTH] = "";
		char *m_pTargetConfig = nullptr;
		int m_TargetConfigSize = 0;
		static int MapListFetchCallback(const CFsFileInfo *pInfo, int IsDir, int StorageType, void *pUser);
		void MapListPopulate();
		CMenus *m_pMenus;
		int m_Selection;
	};

	static bool CompareFilenameAscending(const CMapListItem Lhs, const CMapListItem Rhs)
	{
		if(str_comp(Rhs.m_aFilename, "..") == 0)
			return false;
		if(str_comp(Lhs.m_aFilename, "..") == 0)
			return true;
		if(Lhs.m_IsDirectory != Rhs.m_IsDirectory)
			return Lhs.m_IsDirectory;
		return str_comp_filenames(Lhs.m_aFilename, Rhs.m_aFilename) < 0;
	}

	static CUi::EPopupMenuFunctionResult PopupMapPicker(void *pContext, CUIRect View, bool Active);

	void SetNeedSendInfo();
	void SetNeedSendInfo(bool Dummy);
	void UpdateColors();

	IGraphics::CTextureHandle m_TextureBlob;

public:
	void RenderBackground();
	CQmMapDifficultyCatalog &MapDifficultyCatalog() { return m_MapDifficultyCatalog; }
	// 在 HUD/文字之前绘制世界之外的菜单背景，并冻结背景绘制阶段。
	// 由 CGameClient::OnRender 在背景层目标内调用；直接调用 Render 的测试也可作为回退入口。
	void RenderBackgroundLayer();

	CMenus();
	// 析构保持隐式：持有 GPU 资源的成员统一在 OnShutdown（图形接口存活期）释放，
	// 关闭路径上组件析构晚于图形接口销毁，析构函数里不得触达图形/内核接口。
	int Sizeof() const override { return sizeof(*this); }

	void StartLoading(int Total);
	void RenderLoadingDirect(const char *pCaption, const char *pContent, std::optional<float> Progress);
	void RenderLoading(const char *pCaption, const char *pContent, int IncreaseCounter);
	void FinishLoading();
	void PrewarmSettingsPages();
	void EnsureSettingsBindCache() const;

	bool IsInit() const { return m_IsInit; }

	bool OnlineReplayPopupActive() const { return m_Popup == POPUP_DEMO_EXPORT; }
	void SetDemoClipPoint(bool In, int Tick);
	void AdvanceDemoClipPreview();
	bool OnlineReplayPanelContains(vec2 Pos) const { return m_OnlineReplayPanelRect.Inside(Pos); }
	bool PlaybackShortcutsActive(bool IgnoreKeyboardShortcutSetting = false) const;
	bool PlaybackDirectionShortcutsActive() const;
	bool ClaimOnlineReplaySpectatorBind(int Key);
	bool IsActive() const { return m_MenuActive; }
	bool HasUnsavedTouchControlChanges() const { return m_MenusIngameTouchControls.UnsavedChanges(); }
	// 收起动画期间仍绘制菜单，但输入已经交回游戏；绑定释放不能被当成菜单占用输入。
	bool IsClosing() const { return m_MenuClosing; }
	bool IsSettingsPageActive() const;
	// 预建游标还剩多少条（0 表示计划内所有条目都已消费过）。
	int SettingsTextPlanCursorRemaining() const;
	std::array<int, 9> TooltipContext() const
	{
		return {m_MenuActive, m_MenuPage, m_GamePage, m_Popup, g_Config.m_UiSettingsPage,
			m_QmClientSettingsTab, m_TClientSettingsTab, m_AppearanceSettingsTab, m_CreditsSettingsTab};
	}
	const char *CurrentQmUiPerfPage() const;
	const char *CurrentQmUiPerfOperation() const;
	int IdleRenderFrameRate() const;
	SSettingsResourceFrameContext SettingsResourceFrameContext() const { return {m_SettingsScrollActive, false, m_SettingsPostScrollRecoveryFrames, m_SettingsHighPrioritySettled}; }
	const SSettingsAdaptiveBudgetOutput &CurrentSettingsUiFrameBudget() const { return m_CurrentSettingsUiFrameBudget; }
	void SetActive(bool Active);
	// 收菜单：先播滑出，动画收敛后再 SetActive(false)。ESC 与点击外部共用。
	void BeginMenuClose();
	// 页面在绘制前登记本帧真实使用的内容矩形；外部点击判定只认这些矩形。
	void AddMenuHitRegion(const CUIRect &Rect);

	void OnInterfacesInit(CGameClient *pClient) override;
	void OnInit() override;

	void OnStateChange(int NewState, int OldState) override;
	void OnWindowResize() override;
	void OnReset() override;
	void OnUpdate() override;
	void OnRender() override;
	bool OnInput(const IInput::CEvent &Event) override;
	bool OnCursorMove(float x, float y, IInput::ECursorType CursorType) override;
	void OnShutdown() override;

	enum
	{
		PAGE_NEWS = 1,
		PAGE_GAME,
		PAGE_PLAYERS,
		PAGE_SERVER_INFO,
		PAGE_CALLVOTE,
		PAGE_INTERNET,
		PAGE_LAN,
		PAGE_FAVORITES,
		PAGE_FAVORITE_COMMUNITY_1,
		PAGE_FAVORITE_COMMUNITY_2,
		PAGE_FAVORITE_COMMUNITY_3,
		PAGE_FAVORITE_COMMUNITY_4,
		PAGE_FAVORITE_COMMUNITY_5,
		PAGE_FAVORITE_MAPS,
		PAGE_DEMOS,
		PAGE_SETTINGS,
		PAGE_NETWORK,
		PAGE_GHOST,
		PAGE_MAP_REPLAYS,
		PAGE_UNFINISHED_MAPS,
		PAGE_STATS,

		PAGE_LENGTH,
	};

	enum
	{
		SETTINGS_LANGUAGE = 0,
		SETTINGS_GENERAL,
		SETTINGS_PLAYER,
		SETTINGS_TEE,
		SETTINGS_APPEARANCE,
		SETTINGS_CONTROLS,
		SETTINGS_GRAPHICS,
		SETTINGS_SOUND,
		SETTINGS_DDNET,
		SETTINGS_ASSETS,
		SETTINGS_TCLIENT,
		SETTINGS_QMCLIENT,
		SETTINGS_SEARCH,
		SETTINGS_PROFILES,
		SETTINGS_CONFIGS,
		SETTINGS_CONTRIBUTORS,
		SETTINGS_DOGFOOD, // 仅 DEV=ON 开发构建可见

		SETTINGS_LENGTH,
	};
	enum
	{
		QMCLIENT_SETTINGS_TAB_VISUAL = 0,
		QMCLIENT_SETTINGS_TAB_HUD,
		QMCLIENT_SETTINGS_TAB_GAMEPLAY,
		QMCLIENT_SETTINGS_TAB_SOCIAL,
		QMCLIENT_SETTINGS_TAB_TOOLS,
		NUMBER_OF_QMCLIENT_SETTINGS_TABS,
	};
	static constexpr const char *ms_apQmClientSettingsTabKeys[] = {"visual", "hud", "qm-gameplay", "qm-social", "qm-tools"};
	static_assert(std::size(ms_apQmClientSettingsTabKeys) == NUMBER_OF_QMCLIENT_SETTINGS_TABS);

	enum
	{
		TEE_TAB_TEE = 0,
		TEE_TAB_EFFECTS,
		TEE_TAB_PROFILES,
		NUMBER_OF_TEE_TABS,
	};

	// 顶层「贡献者」页的子页签（其他子页签已并入友链）。
	enum
	{
		CREDITS_SETTINGS_TAB_QMCLIENT = 0,
		CREDITS_SETTINGS_TAB_LINKS,
		CREDITS_SETTINGS_TAB_NUM,
	};

	enum
	{
		BIG_TAB_NEWS = 0,
		BIG_TAB_INTERNET,
		BIG_TAB_LAN,
		BIG_TAB_FAVORITES,
		BIG_TAB_FAVORITE_MAPS,
		BIT_TAB_FAVORITE_COMMUNITY_1,
		BIT_TAB_FAVORITE_COMMUNITY_2,
		BIT_TAB_FAVORITE_COMMUNITY_3,
		BIT_TAB_FAVORITE_COMMUNITY_4,
		BIT_TAB_FAVORITE_COMMUNITY_5,
		BIG_TAB_DEMOS,

		BIG_TAB_LENGTH,
	};

	enum
	{
		SMALL_TAB_HOME = 0,
		SMALL_TAB_QUIT,
		SMALL_TAB_SETTINGS,
		SMALL_TAB_EDITOR,
		SMALL_TAB_DEMOBUTTON,
		SMALL_TAB_SCREENSHOTBUTTON,
		SMALL_TAB_SERVER,
		SMALL_TAB_BROWSER_FILTER,
		SMALL_TAB_BROWSER_INFO,
		SMALL_TAB_BROWSER_FRIENDS,

		SMALL_TAB_LENGTH,
	};

	enum
	{
		APPEARANCE_TAB_HUD = 0,
		APPEARANCE_TAB_CHAT = 1,
		APPEARANCE_TAB_NAME_PLATE = 2,
		APPEARANCE_TAB_HOOK_COLLISION = 3,
		APPEARANCE_TAB_ENTITY = 4,
		APPEARANCE_TAB_LASER = 5,
		NUMBER_OF_APPEARANCE_TABS = 6,
	};

	// DDNet 页内子页签（不是一级页签）：常规放原有的四张卡，
	// 网络补偿放「客户端预测」与从 TClient 页迁来的预测相关卡。
	enum
	{
		DDNET_TAB_GENERAL = 0,
		DDNET_TAB_PREDICTION = 1,
		NUMBER_OF_DDNET_TABS = 2,
	};

	// 图像页内子页签：显示类卡片留在第一页，「卡片效果 / 界面主题」收进视觉效果。
	enum
	{
		GRAPHICS_TAB_DISPLAY = 0,
		GRAPHICS_TAB_VISUAL = 1,
		NUMBER_OF_GRAPHICS_TABS = 2,
	};

	SUIAnimator m_aAnimatorsBigPage[BIG_TAB_LENGTH];
	SUIAnimator m_aAnimatorsSmallPage[SMALL_TAB_LENGTH];
	SUIAnimator m_aAnimatorsSettingsTab[SETTINGS_LENGTH];
	std::array<CButtonContainer, SETTINGS_LENGTH> m_aSettingsTabButtons;
	std::array<CUIElement, SETTINGS_LENGTH> m_aSettingsTabLabelElements;
	CQmLocalizedLabelCache m_SettingsTabLabels;
	int m_QmClientSettingsTab = QMCLIENT_SETTINGS_TAB_VISUAL;
	int m_CreditsSettingsTab = CREDITS_SETTINGS_TAB_QMCLIENT;
	// 启动赞助提醒（灵动岛）的两段式状态（掉落/展开进度 + 停留倒计时）。
	qm_island::SNoticeState m_QmSponsorNudgeNotice;
	bool m_QmNewFeaturesScrollReset = true;
	qm_onboarding::SAnchors m_QmOnboardingAnchors;
	bool m_QmOnboardingActive = false;
	int m_QmOnboardingTour = 0;
	int m_QmOnboardingStep = 0;
	qm_onboarding::SAnimState m_QmOnboardingAnim;
	void QmOnboardingResetAnchors() { m_QmOnboardingAnchors.Reset(); }
	void QmOnboardingSetAnchor(int Target, const CUIRect &Rect) { m_QmOnboardingAnchors.Set(Target, Rect); }
	bool m_QmUpdateScrollReset = true;
	int m_QmUpdatePopupState = -1;
	int m_TClientSettingsTab = 0;
	int m_AppearanceSettingsTab = APPEARANCE_TAB_HUD;
	CLineInputBuffered<128> m_GlobalCardSearchInput;
	qm_search_header::CSession m_GlobalSearchHeaderSession;
	qm_search_mascot::SState m_GlobalSearchMascot;
	int m_GlobalSearchTipIndex = 0;
	// 进入「搜索」页时自动聚焦输入框的一次性请求，由搜索页渲染侧消费。
	bool m_FocusSettingsSearchOnEntry = false;
	void ReleaseQmClientSettingsSearchInput();

	// DDRace
	int DoButton_CheckBox_Tristate(const void *pId, const char *pText, TRISTATE Checked, const CUIRect *pRect);
	std::vector<CDemoItem> m_vDemos;
	std::vector<CDemoItem *> m_vpFilteredDemos;
	void RefreshFilteredDemos();
	void DemoSeekTick(IDemoPlayer::ETickOffset TickOffset);
	bool DemoSeekToTick(int Tick);
	bool m_Dummy;

	const char *GetCurrentDemoFolder() const { return m_aCurrentDemoFolder; }

	// Ghost
	struct CGhostItem
	{
		char m_aFilename[IO_MAX_PATH_LENGTH];
		char m_aPlayer[MAX_NAME_LENGTH];

		bool m_Failed = false;
		int m_Time;
		int m_Slot;
		bool m_Own;
		bool m_RankGhost;
		// 快速练习线路组：m_aFilename 指向组目录（内含多轨 .gho + events.qmevt），
		// 只能走 View 进入 demo 式回放，不能当单文件 Activate。
		bool m_PracticeGroup = false;
		bool m_InMemoryBest = false;
		time_t m_Date;

		CGhostItem() :
			m_Slot(-1), m_Own(false), m_RankGhost(false), m_PracticeGroup(false) { m_aFilename[0] = 0; }

		bool operator<(const CGhostItem &Other) const { return m_Time < Other.m_Time; }

		bool Active() const { return m_Slot != -1; }
		bool HasFile() const { return m_aFilename[0]; }
	};

	enum
	{
		GHOST_SORT_NONE = -1,
		GHOST_SORT_NAME,
		GHOST_SORT_TIME,
		GHOST_SORT_DATE,
	};

	std::vector<CGhostItem> m_vGhosts;

	class CGhostListLoadJob;
	std::shared_ptr<CGhostListLoadJob> m_pGhostListLoadJob;

	void GhostlistPopulate();
	void PollGhostlist();
	void CancelGhostlistLoad();
	CGhostItem *GetOwnGhost();
	bool UpdateOwnGhost(CGhostItem Item);
	void DeleteGhostItem(int Index);
	void SortGhostlist();

	bool CanDisplayWarning() const;

	void PopupWarning(const char *pTopic, const char *pBody, const char *pButton, std::chrono::nanoseconds Duration);

	std::chrono::nanoseconds m_PopupWarningLastTime;
	std::chrono::nanoseconds m_PopupWarningDuration;

	enum
	{
		POPUP_NONE = 0,
		POPUP_FIRST_LAUNCH,
		POPUP_JOIN_TUTORIAL,
		POPUP_POINTS,
		POPUP_DISCONNECTED,
		POPUP_LANGUAGE,
		POPUP_RENAME_DEMO,
		POPUP_DEMO_EXPORT,
		POPUP_DEMO_EXPORT_DONE,
		POPUP_QM_POSE_MAP, // .poses 没有地图：让玩家选择用于打开/渲染的地图
		POPUP_PASSWORD,
		POPUP_QUIT,
		POPUP_RESTART,
		POPUP_WARNING,
		POPUP_SAVE_SKIN,
		POPUP_QM_NEW_FEATURES,
		POPUP_QM_UPDATE,
	};

	void SetMenuPage(int NewPage);
	void SetGamePage(int NewPage);
	void RefreshBrowserTab(bool Force);
	void ForceRefreshLanPage();
	void SetShowStart(bool ShowStart);
	void ShowQuitPopup(bool InstallUpdate = false);
	void ShowQmNewFeaturesPopup();
	void RenderQmNewFeaturesPopup(CUIRect Screen);
	void RenderQmUpdatePopup(CUIRect Screen);
	void RenderQmFirstLaunchPopup(CUIRect Screen);
	void StartQmOnboarding(int Tour = qm_onboarding::TOUR_MAIN);
	void UpdateQmOnboarding(int ClientState);
	void SubmitQmOnboardingOverlay();
	void RenderQmOnboardingOverlay(CUIRect View, bool Active);
	void ShowQmUpdatePopup();
	void LoadSettingsRuntimeCacheMetadata();
	void SaveSettingsRuntimeCacheMetadata();
	void PrewarmVisibleSettingsResources(CUIRect MainView);
	enum EMenuTextScope
	{
		MENU_TEXT_SCOPE_SETTINGS = 0,
		MENU_TEXT_SCOPE_INGAME,
	};
	enum EMenuTextStyleMode
	{
		MENU_TEXT_STYLE_DEFAULT = 0,
		MENU_TEXT_STYLE_RECT,
		MENU_TEXT_STYLE_EXACT,
		MENU_TEXT_STYLE_ALLOWLIST_DYNAMIC,
	};
	struct SMenuTextStyleKey
	{
		float m_FontSize = 0.0f;
		int m_Align = TEXTALIGN_ML;
		int m_MaxWidthBucket = -1;
		int m_UiScaleBucket = 0;
		int m_HiDpiScaleBucket = 0;
		int m_CompactMode = 0;
	};
	struct SMenuTextPlanItem
	{
		EMenuTextScope m_Scope = MENU_TEXT_SCOPE_SETTINGS;
		int m_Page = -1;
		int m_Tab = -1;
		int m_Subtab = -1;
		std::string m_TextId;
		std::string m_Text;
		SMenuTextStyleKey m_StyleKey{};
		EMenuTextStyleMode m_StyleMode = MENU_TEXT_STYLE_RECT;
		std::string m_AllowlistReason;
		std::string m_SourceTag;
		CUIRect m_Rect{};
		SLabelProperties m_LabelProps{};
		float m_FontSize = 0.0f;
		int m_Align = TEXTALIGN_ML;
		float m_MaxWidth = -1.0f;
	};
	CUIElement &MenuTextElement(EMenuTextScope Scope, int Page, int Tab, int Subtab, const char *pTextId, const SMenuTextStyleKey &StyleKey);
	void CollectMenuTextPlanItem(EMenuTextScope Scope, int Page, int Tab, int Subtab, const char *pTextId, const char *pText, const CUIRect *pRect, float FontSize, int Align, const SLabelProperties &LabelProps, const SMenuTextStyleKey &StyleKey, const char *pSourceTag = nullptr);
	SMenuTextStyleKey BuildMenuTextStyleKey(const CUIRect *pRect, float FontSize, int Align, const SLabelProperties &LabelProps) const;
	SMenuTextStyleKey SettingsMenuTextPlanStyleKey(const SMenuTextPlanItem &Item) const;
	SMenuTextPlanItem AddStableTextDefault(int Page, int Tab, int Subtab, const char *pTextId, const char *pText, float Width, float Height, float FontSize, int Align = TEXTALIGN_ML, const char *pSourceTag = nullptr) const;
	SMenuTextPlanItem AddStableTextLabel(int Page, int Tab, int Subtab, const char *pTextId, const char *pText, const CUIRect &Rect, float FontSize, int Align = TEXTALIGN_ML, const SLabelProperties &LabelProps = {}, const char *pSourceTag = nullptr) const;
	SMenuTextPlanItem AddStableTextCheckbox(int Page, int Tab, int Subtab, const char *pTextId, const char *pText, const CUIRect &Rect, const char *pSourceTag = nullptr) const;
	SMenuTextPlanItem AddStableTextScrollbar(int Page, int Tab, int Subtab, const char *pTextId, const char *pText, const CUIRect &Rect, unsigned Flags = 0u, const char *pSourceTag = nullptr) const;
	SMenuTextPlanItem AddStableTextButton(int Page, int Tab, int Subtab, const char *pTextId, const char *pText, const CUIRect &Rect, const char *pSourceTag = nullptr) const;
	void DoMenuLabelStreamed(EMenuTextScope Scope, CUIElement &Element, const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &LabelProps = {}, int StrLen = -1, const CTextCursor *pReadCursor = nullptr, bool Render = true);
	int DoIngameMenuTab(CButtonContainer *pButtonContainer, int Page, const char *pTextId, const char *pText, int Checked, const CUIRect *pRect, int Corners);
	int DoIngameMenuButton(int Page, const char *pTextId, CButtonContainer *pButtonContainer, const char *pText, int Checked, const CUIRect *pRect, int Flags = BUTTONFLAG_LEFT, int Corners = IGraphics::CORNER_ALL, float Rounding = ui_token::radius::BASE, bool Disabled = false);
	// 游戏内菜单底部动作栏：按文案宽度 + token 内边距从行内切出按钮矩形，
	// 窄窗口下收敛到剩余宽度。FromRight = false 时从左侧切。
	CUIRect NextIngameActionButton(CUIRect &Row, const char *pText, bool FromRight = true) const;
	int DoIngameMenuCheckBox(int Page, const char *pTextId, const void *pId, const char *pText, int Checked, const CUIRect *pRect);
	void DoIngameMenuLabel(int Page, const char *pTextId, const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &LabelProps = {});
	void DoIngameMenuTitleLabel(int Page, const char *pTextId, const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &LabelProps = {});
	CUIElement &SettingsTextElement(int Page, int Tab, const char *pTextId);
	CUIElement &SettingsTextElement(int Page, int Tab, const char *pTextId, const SMenuTextStyleKey &StyleKey);
	void DoSettingsLabelStreamed(CUIElement &Element, const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &LabelProps = {}, int StrLen = -1, const CTextCursor *pReadCursor = nullptr, bool Render = true);
	void DoSettingsLabel(int Page, int Tab, const char *pTextId, const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &LabelProps = {}, bool Render = true, bool DrawSearchBackground = true, bool ShowMetadataTip = true);
	// 同组短开关共用测量与渲染；LAYOUT/INPUT 供卡片预布局复用相同的内容尺寸与命中区域。
	bool DoSettingsToggleGroup(int Page, int Tab, int Subtab, CUIRect &Content, std::initializer_list<SSettingsToggleEntry> Entries, const SSettingsContentMetrics &Metrics, bool ProcessInput = true, ESettingsToggleGroupPass Pass = ESettingsToggleGroupPass::RENDER);
	// 短筛选按钮组：一排小按钮，每项左侧带圆形勾选指示；逐行开关仍走 DoSettingsToggleGroup。
	bool DoSettingsToggleButtonGroup(int Page, int Tab, int Subtab, CUIRect &Content, std::initializer_list<SSettingsToggleEntry> Entries, const SSettingsContentMetrics &Metrics, bool ProcessInput = true, ESettingsToggleGroupPass Pass = ESettingsToggleGroupPass::RENDER);
	bool DoSettingsToggleButton(int Page, int Tab, int Subtab, const CUIRect &Button, const SSettingsToggleEntry &Entry, const SSettingsContentMetrics &Metrics, bool ProcessInput = true, ESettingsToggleGroupPass Pass = ESettingsToggleGroupPass::RENDER, bool HoverEmphasis = false);
	const char *DoSettingsMenuLabel(int Page, int Tab, int Subtab, const char *pTextId, const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &Props = {}, int MaxWidth = -1, bool DrawSearchBackground = true, bool AllowHintSplit = true, bool ShowMetadataTip = true);
	int DoSettingsButton_Menu(int Page, int Tab, int Subtab, CButtonContainer *pBC, const char *pTextId, const char *pText, int Checked, const CUIRect *pRect, int Flags = BUTTONFLAG_LEFT, int Corners = IGraphics::CORNER_ALL, float Rounding = ui_token::radius::BASE, const ColorRGBA &Color = ColorRGBA(1.0f, 1.0f, 1.0f, 0.5f), float FontFactor = 0.0f, float BodySize = -1.0f, EQmIcon Icon = EQmIcon::COUNT, const char *pFallbackIcon = nullptr, const IGraphics::CTextureHandle *pIconTexture = nullptr);
	int DoSettingsButton_Menu(int Page, int Tab, int Subtab, CButtonContainer *pBC, const char *pTextId, const char *pText, int Checked, const CUIRect *pRect, const SSettingsContentMetrics &Metrics, int Flags = BUTTONFLAG_LEFT, int Corners = IGraphics::CORNER_ALL, float Rounding = ui_token::radius::BASE, const ColorRGBA &Color = ColorRGBA(1.0f, 1.0f, 1.0f, 0.5f), float FontFactor = 0.0f, EQmIcon Icon = EQmIcon::COUNT, const char *pFallbackIcon = nullptr, const IGraphics::CTextureHandle *pIconTexture = nullptr);
	int DoSettingsButton_CapsuleSegment(int Page, int Tab, int Subtab, CButtonContainer *pBC, const char *pTextId, const char *pText, int Checked, const CUIRect *pRect, float BodySize, const ColorRGBA *pLabelColor = nullptr, const ColorRGBA *pHoverColor = nullptr);
	int DoSettingsButton_Toggle(int Page, int Tab, int Subtab, const void *pId, const char *pTextId, const char *pText, int Checked, const CUIRect *pRect, const SLabelProperties &LabelProps, bool ProcessInput, float RequestedFontSize = -1.0f, bool AllowHintSplit = true, const void *pConfigValue = nullptr, bool LabelHints = false);
	using FSettingsFlowToggleCallback = void (*)(void *pUser);
	// 统一开关行状态：Checked 是当前显示态（可来自三态/计算值），
	// m_pFlipValue 非空时组件先执行 ^=1，再调用 m_pfnToggle 承载非 0/1 写回与副作用；
	// m_pOverrideValue 非空时参与临时接管灰化/禁点，m_pConfigValue 绑定配置说明。
	struct SSettingsFlowToggleSpec
	{
		bool m_Checked = false;
		int *m_pFlipValue = nullptr;
		FSettingsFlowToggleCallback m_pfnToggle = nullptr;
		void *m_pUser = nullptr;
		const void *m_pConfigValue = nullptr;
		const int *m_pOverrideValue = nullptr;
		const char *m_pRowId = nullptr;
		const char *m_pTooltip = nullptr;
		SLabelProperties m_LabelProps{};
		bool m_ProcessInput = true;
		bool m_Disabled = false;
		bool m_AllowHintSplit = true;
		bool m_LabelHints = true;
		bool m_ImmediateTooltip = false;
		float m_FontSize = -1.0f;
		float m_SpacingBefore = CSettingsContentLayoutFlow::AUTO_SPACING;
	};
	// 设置页开关行：自动声明行距、绘制开关并在输入趟写回 *pValue，调用点不再手写 Control/Space。
	bool DoSettingsFlowToggleRow(CSettingsContentLayoutFlow &Flow, int Page, int Tab, int Subtab, const void *pId, const char *pTextId, const char *pText, int *pValue, float Height, const SLabelProperties &LabelProps = {}, bool ProcessInput = true, float RequestedFontSize = -1.0f, const char *pTooltip = nullptr, float SpacingBefore = CSettingsContentLayoutFlow::AUTO_SPACING);
	bool DoSettingsFlowToggleRow(CSettingsContentLayoutFlow &Flow, int Page, int Tab, int Subtab, const void *pId, const char *pTextId, const char *pText, float Height, const SSettingsFlowToggleSpec &Spec);
	bool DoSettingsFlowToggleRect(const CUIRect &Row, int Page, int Tab, int Subtab, const void *pId, const char *pTextId, const char *pText, const SSettingsFlowToggleSpec &Spec);
	// 行组件的颜色行入口：把私有取色器包装成可供卡片公共行组件调用的接口。
	bool DoSettingsColorRow(CButtonContainer *pResetId, const CUIRect &Row, const SSettingsContentMetrics &Metrics, const char *pLabel, unsigned *pColorValue, const ColorRGBA &DefaultColor, bool ToggleSpacing, int *pToggleValue, bool Alpha, bool TrailingSpacing, bool AlphaPercent);
	bool DoSettingsScrollbarOption(int Page, int Tab, const char *pTextId, const void *pId, int *pOption, const CUIRect *pRect, const char *pStr, int Min, int Max, const IScrollbarScale *pScale = &CUi::ms_LinearScrollbarScale, unsigned Flags = 0u, const char *pSuffix = "", const char *pMaxText = nullptr);
	bool DoSettingsScrollbarOption(int Page, int Tab, int Subtab, const char *pTextId, const void *pId, int *pOption, const CUIRect *pRect, const char *pStr, int Min, int Max, const IScrollbarScale *pScale = &CUi::ms_LinearScrollbarScale, unsigned Flags = 0u, const char *pSuffix = "", const char *pMaxText = nullptr);

	bool PrepareSettingsNumericFieldLabel(int Page, int Tab, int Subtab, const char *pTextId, const CUIRect &Rect, const char *pLabel, unsigned Flags, ui_widget::SNumericFieldOptions &Options);
	ui_widget::SNumericFieldState *GetSettingsNumericFieldState(const void *pId);
	bool DoSettingsLine_RadioMenu(int Page, int Tab, int Subtab, CUIRect &View, const char *pLabelTextId, const char *pLabel, std::vector<CButtonContainer> &vButtonContainers, const std::vector<const char *> &vButtonTextIds, const std::vector<const char *> &vLabels, const std::vector<int> &vValues, int &Value, const SSettingsContentMetrics &Metrics, const int *pOverrideSource = nullptr, const void *pConfigValue = nullptr, const void *pSecondConfigValue = nullptr);
	void BuildIngameMenuTextPlan(std::vector<SMenuTextPlanItem> &vItems, CUIRect MainView);
	static constexpr float INGAME_GAME_BUTTON_HEIGHT = 25.0f;
	float IngameGameButtonMeasureFontSize() const;
	static const char *IngamePracticeLabel(bool Enabled);
	void PrewarmIngameMenuGlyphs();
	uint64_t m_IngameGlyphPrewarmRevision = 0;
	unsigned m_IngameGlyphPrewarmLanguage = 0;
	int m_IngameGlyphPrewarmScreenHeight = 0;
	int m_IngameGlyphPrewarmUiScale = 0;
	unsigned m_IngameGlyphPrewarmScheduled = 0;
	int64_t m_IngameGlyphPrewarmRetryAt = 0;
	void BuildVisibleSettingsMenuTextPlan(std::vector<SMenuTextPlanItem> &vItems, CUIRect MainView);
	bool PrepareSettingsMenuTextPlanCollectionUnits(const char *pOperationOverride);
	void CollectSettingsMenuTextPlanUnit(const SSettingsMenuTextPlanCollectionUnit &Unit, CUIRect OuterScreen, CUIRect SettingsMainView, std::vector<SMenuTextPlanItem> &vItems);
	bool AdvanceSettingsMenuTextPlanCollection(int Budget, const char *pOperationOverride, int64_t Deadline);
	bool PrebuildSettingsTextPlanItem(const SMenuTextPlanItem &Item, int &RemainingBudget);
	void BuildSettingsMenuTextGlyphDemand();
	void SyncMenuTextPoolIdentity(uint64_t CurrentFrame);
	int CountMissingSettingsMenuTextPlanItems() const;
	int CountMissingSettingsMenuTextPoolItems();
	int CountMissingVisibleSettingsMenuTextPoolItems();
	void LogSettingsStartupVisibleGaps();
	int SampleMissingSettingsMenuTextPoolItems(bool Force);
	uint64_t SettingsMenuTextPlanLayoutSignature() const;
	struct SSettingsTextGlyphPrewarmStats
	{
		int m_Batches = 0;
		int m_NewlyQueued = 0;
		int m_RemainingBatches = 0;
		bool m_Complete = false;
	};
	SSettingsTextGlyphPrewarmStats PrewarmSettingsTextGlyphs(int MaxBatches, int MaxNewGlyphs);
	bool SettingsMenuTextPrebuildReady(const char *pOperationOverride);
	void PrebuildSettingsMenuTextPool(int Budget, const char *pScopeOverride = nullptr, const char *pOperationOverride = nullptr);
	// 可见页优先：OnUpdate 内只补当前 page/tab 缺失的容器，保证随后 Render
	// 不再现场创建文字容器。最多消费 Budget 个容器。
	void PrebuildVisibleSettingsMenuTextPool(int Budget);
	int PrebuildSettingsTextPoolForLoading(int Budget, const char *pOperationOverride = nullptr);
	int PrebuildSettingsTextPoolDuringStartup(int Budget);
	void PrebuildIngameEscTextPoolBeforeOpen(int Budget);
	void PrewarmSettingsTextPlanBeforeFirstFrame();
	void LogSettingsAdaptiveBudget(const char *pSource, const SSettingsAdaptiveBudgetInput &Input, const SSettingsAdaptiveBudgetOutput &Output) const;
	void RecordQmTextPrewarmSample(int64_t StartNs, double BudgetMs, int Built);
	// 页面/页签切换后，记录从切换到所有可见标签都命中当前代际文本池的耗时。
	// 背景趟、纯测量趟和预建趟不参与，避免把不可见工作算进首屏文字延迟。
	void BeginSettingsTextVisibleLatencyProbe(const char *pSource, int64_t StartNs = 0);
	void DeactivateSettingsTextVisibleLatencyProbe();
	void LogSettingsTextVisibleLatency();
	bool MenuTextCoverageActive() const { return m_MenuTextPoolVisibleGuard && !m_MenuTextCoverageSuppressed; }
	void PrewarmSettingsTextPoolForLoading(int Budget)
	{
		// 加载画面允许阻塞；不能套用游戏内“只吃显示器刷新周期剩余时间”的后台预算，
		// 否则加载阶段会把首屏文本留给之后的可见帧现场构建。
		struct SScopedBlockingPrewarm
		{
			bool &m_Blocking;
			const bool m_Previous;
			SScopedBlockingPrewarm(bool &Blocking, bool Value) :
				m_Blocking(Blocking), m_Previous(Blocking) { m_Blocking = Value; }
			~SScopedBlockingPrewarm() { m_Blocking = m_Previous; }
		};
		const SScopedBlockingPrewarm BlockingPrewarm(m_MenuTextBlockingPrewarm, true);
		PrebuildSettingsMenuTextPool(Budget, "target_settings", "settings_open");
	}
	int SettingsTextPrebuildRemaining() const { return m_SettingsMenuTextLastPrebuildStats.m_Remaining; }
	int SettingsTextPlanCollectionRemaining() const { return m_SettingsMenuTextLastCollectionStats.m_Remaining; }
	void InvalidateSettingsTextPool();
	void InvalidateMenuTextPool(const char *pReason);
	void InvalidateSettingsRuntimeCaches(ESettingsInvalidationReason Reason);
	void FinalizeTeeListDrainPerfSession();
	void StartSettingsPerfFixedWindow(const char *pOperation, const char *pContext, const char *pPage, const char *pTab, int MaxFrames);
	void StartSettingsPerfScrollWindow(const char *pOperation, const char *pContext, const char *pPage, const char *pTab);
	void RecordSettingsPerfWindowFrame(double MenuDurationMs);
	void LogSettingsPerfWindowSummary(const SQmSettingsPerfWindowSummary &Summary) const;
	const char *SettingsPerfContextName() const;
	const char *SettingsPerfActiveOperation() const;
	const char *SettingsPerfStableTextScope(int Page) const;
	int SettingsGpuUploadLimitForFrame(bool TeeSettingsActive, bool AssetsSettingsActive, int TeeSkinGpuUploadLimiterUnits) const
	{
		if(TeeSettingsActive)
			return TeeSkinGpuUploadLimiterUnits;
		if(AssetsSettingsActive)
			return 8;
		return CGpuUploadLimiter::DefaultMaxUploadsPerFrame();
	}
	void ResetSettingsFrameBudgetForFrame(bool TeeSettingsActive, bool AssetsSettingsActive, int TeeSkinGpuUploadsPerFrame = -1)
	{
		const SSettingsResourceFrameContext FrameContext = SettingsResourceFrameContext();
		m_SettingsFrameBudget = SSettingsWarmupFrameBudget{};
		m_CurrentSettingsUiFrameBudget = SSettingsAdaptiveBudgetOutput{};
		SettingsApplyActiveTeeSkinFrameBudget(m_SettingsFrameBudget, TeeSettingsActive);
		if(TeeSettingsActive)
			m_SettingsFrameBudget.m_MaxGpuUploads = TeeSkinGpuUploadsPerFrame >= 0 ? TeeSkinGpuUploadsPerFrame : SettingsSkinGpuUploadFrameUnits(FrameContext, TeeSettingsActive);
		else if(AssetsSettingsActive)
			m_SettingsFrameBudget.m_MaxGpuUploads = 8;
	}
	SSettingsWarmupFrameBudget *SettingsFrameBudget() { return &m_SettingsFrameBudget; }
	int SettingsTextContainerCount();
	int MenuTextPoolSizeForTesting() const;
	void JoinTutorial();

private:
	// 菜单文本池的键是临时的格式化串。透明哈希/比较让热路径直接用栈上的 string_view 查找，
	// 命中时不再为每个标签构造 std::string；只有真正插入时才分配一次。
	struct SMenuTextKeyHash
	{
		using is_transparent = void;
		size_t operator()(const std::string &Value) const noexcept { return std::hash<std::string_view>{}(Value); }
		size_t operator()(std::string_view Value) const noexcept { return std::hash<std::string_view>{}(Value); }
	};

	struct SMenuTextKeyEqual
	{
		using is_transparent = void;
		bool operator()(const std::string &Left, const std::string &Right) const { return Left == Right; }
		bool operator()(std::string_view Left, const std::string &Right) const { return Left == std::string_view(Right); }
		bool operator()(const std::string &Left, std::string_view Right) const { return std::string_view(Left) == Right; }
	};

	struct SMenuTextPoolEntry
	{
		CUIElement m_Element;
		SMenuTextStyleKey m_StyleKey{};
		uint64_t m_Generation = 0;
		int64_t m_LastUsedTime = 0;
	};

	struct SSettingsTextPerfStats
	{
		int m_New = 0;
		int m_Reused = 0;
	};

	struct SSettingsMenuTextPrebuildStats
	{
		int m_Built = 0;
		int m_Reused = 0;
		// m_Remaining 是最近一次采样到的真实池缺失，不是计划消费游标。
		int m_Remaining = 0;
		int m_PoolMissing = -1;
		int m_CursorRemaining = 0;
		int m_CollectionRemaining = 0;
		int m_GrantedTokens = 0;
		const char *m_pSkipReason = "none";
		int m_Budget = 0;
	};
	struct SSettingsMenuTextPlanCollectionStats
	{
		int m_UnitsDone = 0;
		int m_UnitsTotal = 0;
		int m_Remaining = 0;
		int m_Budget = 0;
		bool m_Complete = false;
		bool m_Dirty = true;
	};

	CQmSettingsPerfWindowTracker m_SettingsPerfWindowTracker;
	int m_SettingsPerfLastPage = -1;
	int m_SettingsPerfLastTClientTab = -1;
	int m_SettingsPerfLastQmClientTab = -1;
	uint64_t m_IngameEscOpenFrame = 0;
	bool m_IngameServerInfoBackgroundPrepareRequested = false;
	bool m_IngameServerInfoRenderActive = false;
	bool m_BindEditorWorkspaceActive = false;
	bool m_BindEditorReturnToStart = false;

	class CScopedSettingsTextPerfStats
	{
		CMenus *m_pMenus = nullptr;
		SSettingsTextPerfStats *m_pPrevious = nullptr;
		SSettingsTextPerfStats m_Stats;

	public:
		explicit CScopedSettingsTextPerfStats(CMenus *pMenus) :
			m_pMenus(pMenus),
			m_pPrevious(pMenus->m_pActiveSettingsTextPerfStats)
		{
			m_pMenus->m_pActiveSettingsTextPerfStats = &m_Stats;
		}

		~CScopedSettingsTextPerfStats()
		{
			m_pMenus->m_pActiveSettingsTextPerfStats = m_pPrevious;
		}

		const SSettingsTextPerfStats &Stats() const { return m_Stats; }
	};

	class CScopedMenuTextVisibleGuard
	{
		CMenus *m_pMenus = nullptr;
		bool m_Previous = false;

	public:
		explicit CScopedMenuTextVisibleGuard(CMenus *pMenus);
		~CScopedMenuTextVisibleGuard();
	};

	class CScopedMenuTextCoverageSuppression
	{
		CMenus *m_pMenus = nullptr;
		bool m_Previous = false;

	public:
		explicit CScopedMenuTextCoverageSuppression(CMenus *pMenus);
		~CScopedMenuTextCoverageSuppression();
	};

	// 预建趟借用 RenderOnly 抑制绘制，但它必须写入真实文本池并构建容器。
	// 该作用域让 MenuTextElement 区分“布局测量”和“文本池预建”。
	class CScopedMenuTextPoolPrebuild
	{
		CMenus *m_pMenus = nullptr;
		bool m_Previous = false;

	public:
		explicit CScopedMenuTextPoolPrebuild(CMenus *pMenus);
		~CScopedMenuTextPoolPrebuild();
	};

	struct SSettingsRuntimeMetadata
	{
		int m_LastPage = -1;
		int m_LastTClientTab = -1;
		int m_LastQmTab = -1;
		int m_LastScrollPage = -1;
		float m_LastScrollY = 0.0f;
		SSettingsRuntimeCacheKey m_RuntimeKey;
		bool m_Valid = false;
	};

	struct SSettingsScrollRegionFrame
	{
		vec2 m_BeginOffset = vec2(0.0f, 0.0f);
		float m_PreviousOffsetY = 0.0f;
		float m_FinalOffsetY = 0.0f;
	};

	struct SQmSettingsCardStyle
	{
		float m_Padding = 14.0f;
		float m_Spacing = 16.0f;
		float m_CornerRadius = 10.0f; // 12 → 10（macOS 更克制）
		float m_ScrollbarWidth = 20.0f;
		float m_ScrollbarMargin = 5.0f;
		ColorRGBA m_GlassColor = ColorRGBA(0.17f, 0.18f, 0.22f, 0.72f); // 现代移动端深色 surface：更亮清透
		ColorRGBA m_HighlightColor = ColorRGBA(1.0f, 1.0f, 1.0f, 0.06f); // 0.05 → 0.06（hairline 旁维持可读）
		ColorRGBA m_HairlineColor = ColorRGBA(1.0f, 1.0f, 1.0f, 0.10f); // 新增：hairline 边框色
		ColorRGBA m_ShadowColor = ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f); // 保留字段，置透明（不再绘制，为以后内嵌阴影留口子）
	};

	struct SSettingsUiBudgetFrame
	{
		double m_LayoutMs = 0.0;
		double m_TextMs = 0.0;
		int m_TextNew = 0;
		int m_TextReused = 0;
		int m_DrawCalls = 0;
		int m_Vertices = 0;
		int m_Indices = 0;
		int m_HeapAllocs = 0;
		int m_VisibleWidgets = 0;
		int m_Tab = -1;
		int m_Subtab = -1;
	};

	SSettingsScrollRegionFrame BeginSettingsScrollRegion(CScrollRegion &ScrollRegion, CUIRect *pView, const CScrollRegionParams &Params, float PreviousOffsetY);
	void FinishSettingsScrollRegion(CScrollRegion &ScrollRegion, SSettingsScrollRegionFrame &Frame, const CUIRect *pEndRect = nullptr, int Page = -1, bool TrackScrollActive = true);
	SQmSettingsCardStyle QmSettingsCardStyle(float UiScale) const;
	CScrollRegionParams QmSettingsScrollRegionParams(float UiScale) const;
	float SettingsPageUiScale(float ContentWidth) const;
	SSettingsContentMetrics CurrentSettingsContentMetrics() const;
	SSettingsPageLayoutFrame SettingsPageLayout(const CUIRect &ContentView, float UiScale) const;
	uint64_t CurrentSettingsCardDisplayViewKey() const;
	bool SetSettingsPageFromCardTab(const char *pTab);
	bool NavigateToSettingsCard(const qm_card_registry::SCardNavigationTarget &Target, const char *pHighlightStableId = nullptr, const std::vector<std::string> &vHighlightKeys = {});
	void RequestSettingsCardFocus(const char *pStableId);
	void ResolveSettingsCardTextContext(EMenuTextScope Scope, int &Page, int &Tab, int &Subtab) const;
	void PrepareSettingsAdaptiveBudgetInput(SSettingsAdaptiveBudgetInput &Input);
	CUIRect MenuTextOuterScreen() const;
	// 所有 UI 自适应预算共用同一口径：目标帧取当前显示器刷新率，
	// 已用时间取主线程 CPU 忙时，不能把 vsync 休眠算成预算消耗。
	float QmUiTargetFrameMs();
	float QmUiCpuMsAverage() const;
	float QmUiCpuMsP95() const;
	SSettingsAdaptiveBudgetOutput BeginSettingsUiFrameScheduler(EFrameSchedulerConsumer Consumer, const char *pSource, SSettingsAdaptiveBudgetInput Input);
	bool MenuTextContainerNeedsBuild(CUIElement &Element, const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &LabelProps, int StrLen, const CTextCursor *pReadCursor) const;
	void QueueMenuTextContainerBuild(EMenuTextScope Scope, CUIElement &Element, const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &LabelProps, int StrLen, const CTextCursor *pReadCursor);
	void DrainMenuTextContainerBuildRequests();
	void RemoveMenuTextContainerBuildRequest(const CUIElement &Element);
	int TrimMenuTextPoolForInsert(int64_t Now);
	void DrainMenuTextContainerBuild(CUIElement &Element, const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &LabelProps, int StrLen, const CTextCursor *pReadCursor, bool Render, bool *pTextContainerRecreated) const;
	void CountMenuTextImmediateFallback();
	void ClearSettingsAssetsCardMetadataCache();
	void ClearSettingsAssetPreviewResources();
	void ClearSettingsTeePreviewCache();
	void ClearSettingsLanguageRowCache();
	void LogSettingsUiBudget(const char *pPage, const SSettingsUiBudgetFrame &Frame) const;

	SSettingsRuntimeMetadata m_SettingsRuntimeMetadata;
	SSettingsWarmupFrameBudget m_SettingsFrameBudget;
	SSettingsAdaptiveBudgetOutput m_CurrentSettingsUiFrameBudget;
	SSettingsAdaptiveBudgetOutput m_IngameTextFrameBudget;
	float m_TextContainerCreateMsEwma = 0.0f;
	float m_TextContainerUploadMsEwma = 0.0f;
	float m_GlyphRasterizeMsEwma = 0.0f;
	float m_GlyphUploadMsEwma = 0.0f;
	bool m_SettingsPageSwitchActive = false;
	bool m_SettingsScrollActive = false;
	bool m_MenuUiPerfScrollActive = false;
	int m_SettingsPostScrollRecoveryFrames = 0;
	bool m_SettingsHighPrioritySettled = false;
	int m_SettingsTextContextPage = -1;
	int m_SettingsTextContextTab = -1;
	int m_SettingsTextContextSubtab = -1;
	std::unordered_map<std::string, SMenuTextPoolEntry, SMenuTextKeyHash, SMenuTextKeyEqual> m_MenuTextPool;
	int64_t m_MenuTextLastTrimTime = 0;
	bool m_MenuTextBlockingPrewarm = false;
	bool m_MenuTextStartupPrewarm = false;
	uint64_t m_MenuTextBackgroundBudgetFrame = 0;
	int64_t m_MenuTextBackgroundBudgetDeadline = 0;
	int64_t m_QmTextPrewarmWindowStartNs = 0;
	int m_QmTextPrewarmWindowFrames = 0;
	int m_QmTextPrewarmWindowAttempts = 0;
	int m_QmTextPrewarmWindowSkippedNotIdle = 0;
	int m_QmTextPrewarmWindowSkippedNoHeadroom = 0;
	double m_QmTextPrewarmWindowBudgetMs = 0.0;
	double m_QmTextPrewarmWindowUsedMs = 0.0;
	int m_QmTextPrewarmWindowBuilt = 0;
	CUIElement m_MenuTextFallbackElement;
	uint64_t m_MenuTextPoolGeneration = 1;
	uint64_t m_MenuTextPoolLanguageHash = 0;
	uint64_t m_MenuTextPoolFontHash = 0;
	// 语言/字体哈希按帧缓存：MenuTextElement 每个标签都会调用，不能每标签重算。
	uint64_t m_MenuTextHashFrame = ~uint64_t{0};
	uint64_t m_MenuTextCachedLanguageHash = 0;
	uint64_t m_MenuTextCachedFontHash = 0;
	uint64_t m_MenuTextPoolGlyphAtlasRevision = 0;
	uint64_t m_MenuTextPoolLayoutHash = 0;
	uint64_t m_MenuTextPoolThemeHash = 0;
	std::string m_MenuTextPoolLastStaleReason;
	bool m_MenuTextPlanCollecting = false;
	std::vector<SMenuTextPlanItem> *m_pMenuTextPlanCollection = nullptr;
	bool m_MenuTextPlanPendingActive = false;
	SMenuTextPlanItem m_MenuTextPlanPendingItem;
	uint64_t m_MenuTextCoverageFrame = 0;
	bool m_MenuTextPoolVisibleGuard = false;
	// 预热/校验趟读取真实池元素，但不能把自己算成可见候选或刷新 LRU。
	bool m_MenuTextCoverageSuppressed = false;
	bool m_MenuTextPoolPrebuildActive = false;
	int m_MenuTextStableCandidatesThisFrame = 0;
	int m_MenuTextStableHitsThisFrame = 0;
	int m_MenuTextStablePoolHitsThisFrame = 0;
	int m_MenuTextStableRenderReadyHitsThisFrame = 0;
	int m_MenuTextStableBuildQueuedThisFrame = 0;
	int m_MenuTextStableFallbackImmediateThisFrame = 0;
	int m_MenuTextStableReusedThisFrame = 0;
	int m_MenuTextStableTextNewThisFrame = 0;
	int m_MenuTextStableTextNewKeyThisFrame = 0;
	int m_MenuTextStableTextRebuildThisFrame = 0;
	int m_MenuTextStableTextReusedThisFrame = 0;
	std::unordered_set<CUIElement *> m_MenuTextInsertedElementsThisFrame;
	EMenuTextScope m_MenuTextStableScopeThisFrame = MENU_TEXT_SCOPE_SETTINGS;
	int m_MenuTextStablePageThisFrame = -1;
	int m_MenuTextStableTabThisFrame = -1;
	int m_MenuTextStableSubtabThisFrame = -1;
	int m_MenuTextStableMissesThisFrame = 0;
	int m_MenuTextStableStalesThisFrame = 0;
	int m_MenuTextStablePlannedThisFrame = 0;
	int m_MenuTextStableUnplannedThisFrame = 0;
	bool m_SettingsTextVisibleLatencyActive = false;
	int64_t m_SettingsTextVisibleLatencyStartNs = 0;
	uint64_t m_SettingsTextVisibleLatencyStartFrame = 0;
	int m_SettingsTextVisibleLatencyPage = -1;
	int m_SettingsTextVisibleLatencyTab = -1;
	int m_SettingsTextVisibleLatencyFrames = 0;
	int64_t m_SettingsTextVisibleLatencyFirstVisibleNs = 0;
	int m_SettingsTextVisibleLatencyVisibleFrames = 0;
	int m_SettingsTextVisibleLatencyFirstFrameNew = -1;
	const char *m_SettingsTextVisibleLatencySource = "page_switch";
	int m_LastSettingsUiScale = -1;
	int m_LastSettingsHiDpiMilli = -1;
	SSettingsTextPerfStats *m_pActiveSettingsTextPerfStats = nullptr;
	std::vector<SMenuTextPlanItem> m_vSettingsMenuTextPrebuildPlan;
	SSettingsTextPlanProgressView SettingsTextPlanProgress();
	std::array<int, 3> SettingsTextPlanVisibleContext(bool Ingame);
	std::vector<SSettingsMenuTextPlanCollectionUnit> m_vSettingsMenuTextPlanCollectionUnits;
	std::unordered_set<std::string> m_SettingsMenuTextPlannedDescriptors;
	std::unordered_set<std::string, SMenuTextKeyHash, SMenuTextKeyEqual> m_SettingsMenuTextPlannedKeys;
	std::vector<SMenuTextPoolEntry *> m_vpSettingsMenuTextEntries;
	size_t m_SettingsMenuTextPlanCursor = 0;
	size_t m_SettingsMenuTextPlanCollectionCursor = 0;
	size_t m_SettingsMenuTextVisiblePlanItemCount = 0;
	// 字形预热：每轮共用数量和时间预算，构建容器前完成当前条目的预热。
	CSettingsTextPrewarm m_MenuTextGlyphPrewarm;
	// 全部设置计划文本的静态字形需求表；后台只按可见页/频次批次推进。
	CSettingsGlyphDemandTable m_SettingsMenuTextGlyphDemand;
	CSettingsTextPrewarm m_SettingsMenuTextGlyphStaticPrewarm;
	size_t m_SettingsMenuTextGlyphBatchCursor = 0;
	bool m_SettingsMenuTextGlyphDemandPrepared = false;
	uint64_t m_SettingsMenuTextGlyphDemandGeneration = 0;
	std::array<int, 3> m_SettingsMenuTextGlyphDemandVisibleContext{{-1, -1, -1}};
	// 设置页空闲预热复用缓冲：已就绪后仍会每帧检查，不能每帧重新分配向量。
	std::vector<int> m_SettingsPrewarmCountryCodes;
	std::vector<int> m_SettingsPrewarmFlagIndices;
	uint64_t m_SettingsMenuTextPlanGeneration = 0;
	uint64_t m_SettingsMenuTextPlanCollectionGeneration = 0;
	std::string m_SettingsMenuTextPlanCollectionOperation;
	bool m_SettingsMenuTextPlanMetadataDirty = true;
	bool m_SettingsMenuTextPlanCollectionDirty = true;
	bool m_SettingsMenuTextPlanCollectionComplete = false;
	bool m_SettingsMenuTextVisiblePlanReady = false;
	std::array<int, 3> m_SettingsMenuTextVisiblePlanContext{{-1, -1, -1}};
	SSettingsMenuTextPrebuildStats m_SettingsMenuTextLastPrebuildStats;
	SSettingsMenuTextPlanCollectionStats m_SettingsMenuTextLastCollectionStats;
	int m_SettingsMenuTextPoolMissingSample = -1;
	int64_t m_SettingsMenuTextPoolMissingSampleTime = 0;
	uint64_t m_SettingsMenuTextPlanLayoutSignature = 0;
	std::string m_SettingsCardFocusStableId;
	qm_card_order::CModel m_SettingsCardOrderModel;
	bool m_SettingsCardOrderLoaded = false;
	CQmAuthorName m_QmAuthorName;
	CQmSeasonalSidebar m_QmSeasonalSidebar;
	CSettingsCardDeck m_SettingsCardDeck;
	qm_card_order::CModel m_SettingsCardRenderOnlyOrderModel;
	std::string m_SettingsCardRenderOnlyOrderSource;
	bool m_SettingsCardRenderOnlyOrderInitialized = false;
	CSettingsCardDeck m_SettingsCardRenderOnlyDeck;
	uint64_t m_SettingsCardDeckDisplayCycle = 0;
	SSettingsCardDeckDisplayCycleState m_SettingsCardDeckDisplayState;
	SSettingsShellLayoutFrame m_SettingsShellLayout;
	SSettingsContentMetrics m_SettingsContentMetrics;
	// 卡片定义按 100px 宽度桶缓存，不能把构建时的页面 viewport 存进下拉框；
	// 每帧渲染前更新这块实时矩形，卡片内的弹层统一引用它。
	CUIRect m_SettingsPopupViewport{};
	std::vector<SSettingsToggleSize> m_vSettingsToggleGroupSizes;
	SSettingsDynamicToggleGrid m_SettingsToggleGroupGrid;
	bool m_SettingsShellLayoutValid = false;

	CCommunityIcons m_CommunityIcons;
	CMenusIngameTouchControls m_MenusIngameTouchControls;
	friend CMenusIngameTouchControls;
	CMenusSettingsControls m_MenusSettingsControls;
	friend CMenusSettingsControls;
	// 卡片目录分类模块经该桥接取用下面的私有内容渲染/输入助手（见 QmCardCatalog.h）。
	friend struct qm_card_catalog::QmCardRenderHook;
	friend class SettingsDependentRows;
	CMenusStart m_MenusStart;

	// found in menus_ingame.cpp
	void RenderInGameNetwork(CUIRect MainView);
	void RenderGhost(CUIRect MainView);
	void RenderMapReplays(CUIRect MainView);
	void PopupConfirmRankDemoPlay();
	void PopupConfirmDeleteRankDemoCache();

	// found in menus_settings.cpp
	void RenderSettingsDDNet(CUIRect MainView);
	FSettingsCardPreLayoutInput BuildTClientCardPreLayoutInput(const char *pStableId);
	float LayoutTClientVisualEffectsCard(const qm_card_catalog::SQmCardBuildContext &Ctx, CUIRect &Content, bool Render);
	float LayoutTClientInputCard(const qm_card_catalog::SQmCardBuildContext &Ctx, CUIRect &Content, bool Render);
	float LayoutTClientAntiLatencyToolsCard(const qm_card_catalog::SQmCardBuildContext &Ctx, CUIRect &Content, bool Render);
	float LayoutTClientAntiPingSmoothingCard(const qm_card_catalog::SQmCardBuildContext &Ctx, CUIRect &Content, bool Render);
	void RenderDDNetJoinCommands(CSettingsContentLayoutFlow &Flow, const SSettingsContentMetrics &Metrics);
	float LayoutTClientVotingCard(const qm_card_catalog::SQmCardBuildContext &Ctx, CUIRect &Content, bool Render);
	float LayoutTClientPlayerIndicatorCard(const qm_card_catalog::SQmCardBuildContext &Ctx, CUIRect &Content, bool Render);
	float LayoutTClientTeeStatusBarCard(const qm_card_catalog::SQmCardBuildContext &Ctx, CUIRect &Content, bool Render);
	float LayoutTClientTileOutlinesCard(const qm_card_catalog::SQmCardBuildContext &Ctx, CUIRect &Content, bool Render);
	float LayoutTClientGhostToolsCard(const qm_card_catalog::SQmCardBuildContext &Ctx, CUIRect &Content, bool Render);
	float LayoutTClientRainbowCard(const qm_card_catalog::SQmCardBuildContext &Ctx, CUIRect &Content, bool Render);
	float LayoutTClientTeeTrailsCard(const qm_card_catalog::SQmCardBuildContext &Ctx, CUIRect &Content, bool Render);
	float LayoutTClientBackgroundDrawCard(const qm_card_catalog::SQmCardBuildContext &Ctx, CUIRect &Content, bool Render);
	float LayoutTClientFinishNameCard(const qm_card_catalog::SQmCardBuildContext &Ctx, CUIRect &Content, bool Render);

	qm_card_catalog::STClientCardResult RunTClientBindWheelCard(const qm_card_catalog::SQmCardBuildContext &Ctx, const char *pStableId, CUIRect &Content, qm_card_catalog::ETClientCardPass Pass);
	qm_card_catalog::STClientCardResult RunTClientWarListCard(const qm_card_catalog::SQmCardBuildContext &Ctx, const char *pStableId, CUIRect &Content, qm_card_catalog::ETClientCardPass Pass);
	qm_card_catalog::STClientCardResult RunTClientStatusBarCard(const qm_card_catalog::SQmCardBuildContext &Ctx, const char *pStableId, CUIRect &Content, qm_card_catalog::ETClientCardPass Pass);
	qm_card_catalog::STClientCardResult RunTClientProfilesCard(const qm_card_catalog::SQmCardBuildContext &Ctx, const char *pStableId, CUIRect &Content, qm_card_catalog::ETClientCardPass Pass);
	std::shared_ptr<SQmFriendCodeUiState> m_pFriendCodeUiState;
	std::shared_ptr<SQmFriendGreetingUiState> m_pFriendGreetingUiState;
	qm_card_catalog::STClientCardResult RunTClientConfigsCard(const qm_card_catalog::SQmCardBuildContext &Ctx, const char *pStableId, CUIRect &CardContent, qm_card_catalog::ETClientCardPass Pass);
	qm_card_catalog::STClientCardResult RunTClientMainCard(const qm_card_catalog::SQmCardBuildContext &Ctx, const char *pStableId, CUIRect &Content, qm_card_catalog::ETClientCardPass Pass);
	void RenderSettingsCatalogPage(CUIRect MainView, const char *pTab, bool PrewarmOnly = false);
	uint64_t BuildTee7SettingsCards(const qm_card_catalog::SQmCardBuildContext &Ctx, std::vector<SSettingsCardDefinition> *pCards);
	uint64_t BuildPlayerSettingsCards(const qm_card_catalog::SQmCardBuildContext &Ctx, std::vector<SSettingsCardDefinition> *pCards);
	uint64_t BuildGraphicsSettingsCards(const qm_card_catalog::SQmCardBuildContext &Ctx, std::vector<SSettingsCardDefinition> *pCards);
	uint64_t BuildSoundSettingsCards(const qm_card_catalog::SQmCardBuildContext &Ctx, std::vector<SSettingsCardDefinition> *pCards);
	uint64_t BuildAppearanceSettingsCards(const qm_card_catalog::SQmCardBuildContext &Ctx, std::vector<SSettingsCardDefinition> *pCards, int AppearanceTab);
	uint64_t BuildDDNetSettingsCards(const qm_card_catalog::SQmCardBuildContext &Ctx, std::vector<SSettingsCardDefinition> *pCards);

	void RenderSettingsAppearance(CUIRect MainView);

	// found in menus_qmclient.cpp
	void RenderSettingsTClient(CUIRect MainView, bool PrewarmOnly = false);
	SSettingsSection BuildTClientThemeCacheSection();
	SSettingsSection BuildTClientPetCacheSection();
	SSettingsSection BuildTClientHudCacheSection();
	std::vector<SSettingsSection> BuildTClientRightCacheSections();
	void ConfigureSettingsCardSection(SSettingsSection &Section, const char *pTitle, const char *pStableCardId, std::function<float(CUIRect &, bool)> LayoutSection, float TopMargin);
	float RenderTClientCacheSectionFallback(CUIRect &CurrentColumn, float TopMargin, float (CMenus::*pLayoutSection)(CUIRect &, bool));
	void ConfigureSplitCachedStaticLayer(SSettingsSection &Section, const char *pTitle, std::function<float(CUIRect &)> MeasureSection, std::function<float(CUIRect &)> RenderInteractiveSection, float TopMargin);
	void BuildTClientSettingsMenuTextPlan(std::vector<SMenuTextPlanItem> &vItems, CUIRect MainView, int Tab);
	void BuildQmClientSettingsMenuTextPlan(std::vector<SMenuTextPlanItem> &vItems, CUIRect MainView, int Tab);
	void BuildContributorsSettingsMenuTextPlan(std::vector<SMenuTextPlanItem> &vItems, CUIRect MainView, int Tab);
	float LayoutTClientThemeCacheSection(CUIRect &CurrentColumn, bool Render);
	float LayoutTClientPetCacheSection(CUIRect &CurrentColumn, bool Render);
	float LayoutTClientHudCacheSection(CUIRect &CurrentColumn, bool Render);
	float RenderTClientHudInteractiveLayer(CUIRect &CurrentColumn);
	int DoTClientSettingsButton_Toggle(const void *pId, const char *pTextId, const char *pText, int Checked, const CUIRect *pRect, float BodySize = -1.0f);
	int DoTClientSettingsButton_ToggleAutoVMarginAndSet(const void *pId, const char *pTextId, const char *pText, int *pValue, CUIRect *pRect, float VMargin, float BodySize = -1.0f);
	int DoTClientSettingsButton_Menu(CButtonContainer *pButtonContainer, const char *pTextId, const char *pText, int Checked, const CUIRect *pRect, float BodySize = -1.0f, int Flags = BUTTONFLAG_LEFT, int Corners = IGraphics::CORNER_ALL, float Rounding = ui_token::radius::BASE);
	void InvalidateTClientSettingsRuntimeCacheSections(ESettingsCacheDirtyReason Reason = ESettingsCacheDirtyReason::CONFIG);
	bool PrewarmSettingsPageResources(int Page, int Tab, const CUIRect &ContentView);
	bool PrewarmSettingsAssetResources();
	void RenderSettingsTClientBindWheel(CUIRect MainView, bool PrewarmOnly = false);
	void RenderSettingsTClientWarList(CUIRect MainView, bool PrewarmOnly);
	void AppendTClientDeveloperCard(std::vector<SSettingsCardDefinition> &vCards, const SSettingsContentMetrics &Metrics, bool ReadOnly);
	void AppendDdnetContributorCard(std::vector<SSettingsCardDefinition> &vCards, const SSettingsContentMetrics &Metrics, bool ReadOnly);
	void AppendFriendLinkCards(std::vector<SSettingsCardDefinition> &vCards, const SSettingsContentMetrics &Metrics, bool ReadOnly);
	void RenderSettingsTClientStatusBar(CUIRect MainView, bool PrewarmOnly);
	void RenderSettingsTClientProfiles(CUIRect MainView, bool PrewarmOnly = false);
	void RenderSettingsTClientSidebar(CUIRect MainView);
	void RenderSettingsQmClient(CUIRect MainView, bool PrewarmOnly = false);
	void RenderSettingsGlobalSearch(CUIRect MainView, bool PrewarmOnly = false);
	void RenderSettingsGlobalSearchContent(CUIRect MainView, bool PrewarmOnly = false);
	void RenderSettingsContributors(CUIRect MainView, bool PrewarmOnly = false);
	void RenderSettingsDogfood(CUIRect MainView, bool PrewarmOnly = false);
	void RenderSettingsQmClientContent(CUIRect MainView, bool PrewarmOnly);
	void AppendQmClientContributorCards(std::vector<SSettingsCardDefinition> &vCards, const SSettingsContentMetrics &Metrics, bool ReadOnly, int SponsorsRevision, bool HasSponsorDeveloper);
	void RenderSettingsQmClientBindDeck(CUIRect MainView, bool PrewarmOnly);
	void RenderSettingsBindWorkshop(CUIRect MainView, bool PrewarmOnly = false);
	// CFG 文本编辑器：编辑 qm_bind/ 下的 cfg 脚本并落盘（cfg 之间可 exec 嵌套）。
	// BlurBackdrop 为 true 时先对背后做高斯模糊（工作室里压在主题地图上），
	// 设置页里背后是卡片，不能二次模糊。
	void RenderSettingsBindCfgEditor(CUIRect MainView, const CBindSlot &BindTarget = EMPTY_BIND_SLOT,
		const std::function<void(const CBindSlot &, const char *)> *pApplyBind = nullptr, bool ReadOnly = false, bool BlurBackdrop = false);
	bool HandleCfgEditorInput(const IInput::CEvent &Event);
	// 「绑定到该键」的二级面板：选按键 + 编辑 bind 代码，确认后写回绑定表。
	static CUi::EPopupMenuFunctionResult PopupBindCfgToKey(void *pContext, CUIRect View, bool Active);

public:
	// 右上角导航栏和深链接共用独立的按键绑定编辑器。
	void OpenBindEditorWorkspace(int FocusKey = 0, int ModifierMask = 0);
	void CloseBindEditorWorkspace();
	bool BindEditorWorkspaceActive() const { return m_BindEditorWorkspaceActive; }

private:
	void RenderBindEditorWorkspace(CUIRect Screen);
	void RenderBindKeyboard2DWorkspace(CUIRect Screen, const SSettingsContentMetrics &Metrics);
	bool HandleBindEditorWorkspaceInput(const IInput::CEvent &Event);
	// 在绑定一览中选择一行时，聚焦对应的键和修饰键。
	void FocusBindKey(int Key, int Modifier);
	void RenderSettingsQmClientBindCard(CUIRect &Content, bool ReadOnly);
	void RenderQmBindKeyInspectorColumn(CUIRect &Right, const SSettingsContentMetrics &Metrics, bool ReadOnly, bool Studio = false);
	void ReleaseBindKeyboardPreview();
	void RenderQmBindOverviewContent(CUIRect &Content, bool ReadOnly, const SSettingsContentMetrics *pStudioMetrics = nullptr);
	void RenderQmBindCommandEditor(CUIRect &Content, CBindSlot Slot, bool ReadOnly, const SSettingsContentMetrics &Metrics, bool Studio);
	static CUi::EPopupMenuFunctionResult PopupQmBindCommands(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupQmMigrateLegacyWheels(void *pContext, CUIRect View, bool Active);
	void RenderQmSettingsSliderWithValueInput(const void *pId, const CUIRect &ControlColumn, int *pValue, int MinValue, int MaxValue, const char *pSuffix, bool PrewarmOnly, unsigned Flags = 0u);
	void RenderFngDisabledRow(CSettingsContentLayoutFlow &Flow, const char *pId, const char *pLabel, float Height, float Spacing);
	void RenderQmVisualLabel(const char *pTextId, CUIRect *pRect, const char *pText, float LabelSize, int TextAlign = TEXTALIGN_ML, const SLabelProperties &LabelProps = {});
	void RenderQmVisualStreamerContent(CUIRect &Content, float LineHeight, float LineSpacing);
	void RenderQmWordFilterFileContent(CUIRect &Content, bool Streamer, float LineHeight, float BodySize);
	void RenderQmVisualEntityOverlayContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly);
	void RenderQmVisualEntityRenderContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly);
	void RenderQmVisualEntityPreviewContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, bool PrewarmOnly);
	void RenderQmVisualCollisionHitboxContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly);
	void RenderQmVisualWeaponAnimationContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, float ContentGap, bool PrewarmOnly);
	void RenderQmVisualChatBubbleContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly);
	void RenderQmVisualSkinAppearanceContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly);
	void RenderQmVisualSkinTransitionContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly);
	void RenderQmVisualFocusModeContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float ColumnGap, float LabelWidth);
	void RenderQmVisualSpectatorModeContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly);
	void RenderQmVisualCameraViewContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly);
	bool RenderQmHudToggle(CUIRect &Content, float LineHeight, float LineSpacing, const void *pId, const char *pTextId, const char *pText, int *pValue);
	void RenderQmHudLabel(const char *pTextId, CUIRect *pRect, const char *pText, float LabelSize, int TextAlign = TEXTALIGN_ML, const SLabelProperties &LabelProps = {});
	void RenderQmHudKeyBindRow(CUIRect &Content, CButtonContainer &ReaderButton, CButtonContainer &ClearButton, const char *pLabel, const char *pCommand, float LineHeight, float BodySize, float LineSpacing, float LabelWidth) const;
	void RenderQmFunctionGoresActorContent(CUIRect &Content, float LineHeight, float LineSpacing, bool PrewarmOnly);
	void RenderQmFunctionGoresContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly);
	void RenderQmFunctionAxiomGoresContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly);
	void RenderQmFunctionSoloSplitContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly);
	// 地图上传卡的内容渲染：实现在 QmUi/cards/QmMapUpload.cpp（卡片目录模块负责自己的渲染）。
	void RenderQmFunctionMapUploadContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, bool PrewarmOnly);
	// 表情卡的内容渲染（R3：自 MiniFeatures 列表迁出，独立成 qm:emoticons 卡）。
	void RenderQmFunctionEmoticonsContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth);
	// 自杀保护卡的内容渲染：自 MiniFeatures 杂烩卡迁出，独立成 qm:self_kill_protection 卡。
	void RenderQmSelfKillProtectionContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly);
	// 灵动岛倒计时位置开关（卡片目录的桥接入口按本地签名调用）。
	bool ToggleQmHudCountdownLocation(CUIRect &Content, float LineHeight, float LineSpacing, const void *pId, int *pValue);
	// 歌词卡按当前播放器显示对应的设置。
	void RenderQmHudLyricsContent(CUIRect &Content, float LineHeight, float LineSpacing, bool PrewarmOnly);
	void RenderQmFunctionJumpHintContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly);
	void RenderQmFunctionWeaponTrajectoryContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly);
	void RenderQmFunctionFriendNotifyContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly);
	void RenderQmFunctionMiniFeaturesContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly);
	void RenderQmSteamSettings(CSettingsContentLayoutFlow &Flow, const SSettingsContentMetrics &Metrics);
	void RenderQmAppearancePresetContent(CUIRect &Content, const SSettingsContentMetrics &Metrics, bool PrewarmOnly);
	void RenderQmConsoleContent(CUIRect &View, const SSettingsContentMetrics &Metrics, bool PrewarmOnly);
	void RenderQmFunctionImeContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly);
	void RenderQmFunctionBetterScoreboardContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly);
	void RenderQmFunctionBlockWordsContent(CUIRect &Content, float UiScale, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly);
	void RenderQmFunctionAutoReplyContent(CUIRect &Content, bool PrewarmOnly);
	CTranslateProbe m_TranslateProbe;
	void RenderQmFunctionTranslateContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly);
	void RenderQmFunctionPieMenuContent(CUIRect &Content, float UiScale, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, float ButtonHeight, float CardPadding, float CornerRadius, bool PrewarmOnly);
	void RenderQmFunctionHJAssistContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly);
	void RenderQmHudInputOverlayContent(CUIRect &Content, const SSettingsContentMetrics &Metrics, float LabelWidth, bool PrewarmOnly);
	void RenderQmHudDummyMiniViewContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool Expanded, bool PrewarmOnly);
	void RenderQmHudDynamicIslandContent(CUIRect &Content, float LineHeight, float LineSpacing);
	void RenderQmHudTimersContent(CUIRect &Content);
	void RenderQmHudNotificationsContent(CUIRect &Content, const SSettingsContentMetrics &Metrics, float LabelWidth, bool PrewarmOnly);
	void RenderQmHudPlayerStatsContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly);
	void RenderQmHudCoordsContent(CUIRect &Content, const SSettingsContentMetrics &Metrics, float LabelWidth, bool PrewarmOnly);
	void RenderQmHudVoiceContent(CUIRect &Content, const SSettingsContentMetrics &Metrics, float LabelWidth, bool PrewarmOnly);
	void RenderQmHudBackground3DContent(CUIRect &Content, const SSettingsContentMetrics &Metrics, float LabelWidth, bool PrewarmOnly);
	void RenderQmHudGoresDrownBoardContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly);
	void ClearQmTitlePreviewContainers() const;
	void RenderTeeCute(const CAnimState *pAnim, const CTeeRenderInfo *pInfo, int Emote, vec2 Dir, vec2 Pos, bool CuteEyes, float Alpha = 1.0f);

	void RenderDevSkin(vec2 RenderPos, float Size, const char *pSkinName, const char *pBackupSkin, bool CustomColors, int FeetColor, int BodyColor, int Emote, bool Rainbow, bool Cute,
		ColorRGBA ColorFeet = ColorRGBA(0, 0, 0, 0), ColorRGBA ColorBody = ColorRGBA(0, 0, 0, 0), const QmSponsorAuthors::STeePresentation *pGlitch = nullptr);
	void RenderFontIcon(CUIRect Rect, const char *pText, float Size, int Align) const;
	// 图集优先、字形回退（pFallbackIcon 为 FontIcons::FONT_ICON_* 字形）。
	void RenderFontIcon_QmIcon(CUIRect Rect, EQmIcon Icon, const char *pFallbackIcon, float Size, int Align) const;
	int DoButtonNoRect_FontIcon(CButtonContainer *pButtonContainer, const char *pText, int Checked, const CUIRect *pRect, int Corners = IGraphics::CORNER_ALL) const;
	int DoButtonNoRect_QmIcon(CButtonContainer *pButtonContainer, EQmIcon Icon, const char *pFallbackIcon, int Checked, const CUIRect *pRect, int Corners = IGraphics::CORNER_ALL) const;

	ColorHSLA RenderHSLColorPicker(const CUIRect *pRect, unsigned int *pColor, bool Alpha);
	bool RenderHslaScrollbars(CUIRect *pRect, unsigned int *pColor, bool Alpha, float DarkestLight, const SSettingsContentMetrics &Metrics);
	int DoButtonLineSize_Menu(CButtonContainer *pButtonContainer, const char *pText, int Checked, const CUIRect *pRect, float ButtonLineSize, bool Fake = false, const char *pImageName = nullptr, int Corners = IGraphics::CORNER_ALL, float Rounding = ui_token::radius::BASE, float FontFactor = 0.0f, ColorRGBA Color = ColorRGBA(1.0f, 1.0f, 1.0f, 0.5f), float RequestedFontSize = -1.0f);
};

namespace qmclient::settings_card_order
{
	template<size_t Size>
	bool TryMigrateTClientMainCardsLayout(qm_card_order::CModel &Model, char (&aStoredOrder)[Size], int &Version)
	{
		char aSerialized[Size];
		const auto Result = qm_card_registry::MigrateTClientMainCardsToAlternatingColumns(Model, aSerialized, sizeof(aSerialized));
		const auto CommitPlan = qm_card_registry::TClientMainCardsMigrationCommitPlan(Result);
		if(!CommitPlan.m_AdvanceVersion)
			return false;
		if(CommitPlan.m_PersistSerialized)
		{
			str_copy(aStoredOrder, aSerialized);
			Model.ClearDirty();
		}
		Version = 6;
		return true;
	}
}

namespace qmclient::demo_browser
{
	inline std::string DemoCutOutputDirectory(IStorage &Storage, const CConfig &Config, const char *pBrowserFolder, bool BrowsingScreenshots)
	{
		if(!BrowsingScreenshots && pBrowserFolder[0] != '\0')
			return pBrowserFolder;
		return media_paths::Directory(&Storage, Config, media_paths::EKind::DEMOS);
	}

	inline std::string BuildScreenshotViewerPath(IStorage &Storage, int StorageType, const char *pFolder, const char *pFilename)
	{
		const std::string Path = media_paths::Join(pFolder, pFilename);
		if(Path.empty() || StorageType == IStorage::TYPE_ABSOLUTE)
			return Path;

		char aPrefix[IO_MAX_PATH_LENGTH + 1];
		Storage.GetCompletePath(StorageType, "", aPrefix, sizeof(aPrefix));
		if(str_length(aPrefix) + Path.size() >= IO_MAX_PATH_LENGTH)
			return {};
		return aPrefix + Path;
	}
}

namespace qmclient::assets_editor
{
	inline bool KeepCompleteExportImage(CImageInfo &Image, int SkippedSlots)
	{
		if(SkippedSlots == 0)
			return true;
		Image.Free();
		return false;
	}

	inline int FilteredMainAssetSelection(const std::vector<int> &vMatches, int MainAssetIndex, bool HasUnsavedChanges)
	{
		const auto Current = std::find(vMatches.begin(), vMatches.end(), MainAssetIndex);
		if(Current != vMatches.end())
			return static_cast<int>(Current - vMatches.begin());
		return HasUnsavedChanges || vMatches.empty() ? -1 : 0;
	}
}

#endif
