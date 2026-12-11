/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */

#include "menus.h"

#include "background.h"

#include <base/color.h>
#include <base/log.h>
#include <base/math.h>
#include <base/perf_timer.h>
#include <base/system.h>
#include <base/vmath.h>

#include <engine/client.h>
#include <engine/client/serverbrowser.h>
#include <engine/client/updater.h>
#include <engine/config.h>
#include <engine/editor.h>
#include <engine/friends.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/graphics.h>
#include <engine/http.h>
#include <engine/keys.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>
#include <engine/shared/qm_storage_layout.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <generated/client_data.h>
#include <generated/protocol.h>

#include <game/client/QmUi/QmAnimCurves.h>
#include <game/client/QmUi/QmAnimResolve.h>
#include <game/client/QmUi/QmCardLabelHints.h>
#include <game/client/QmUi/QmCardOrderModel.h>
#include <game/client/QmUi/QmCardRegistry.h>
#include <game/client/QmUi/QmDropdown.h>
#include <game/client/QmUi/QmModuleLayoutAdapter.h>
#include <game/client/QmUi/QmToast.h>
#include <game/client/QmUi/QmTree.h>
#include <game/client/QmUi/QmUndo.h>
#include <game/client/QmUi/QmUiPerf.h>
#include <game/client/QmUi/SettingsBindCache.h>
#include <game/client/QmUi/SettingsCard.h>
#include <game/client/QmUi/SettingsCardCollapseState.h>
#include <game/client/QmUi/SettingsGlyphPrewarm.h>
#include <game/client/QmUi/SettingsLabelMetadata.h>
#include <game/client/QmUi/SettingsMenuPrewarmScope.h>
#include <game/client/QmUi/SettingsSearchHighlight.h>
#include <game/client/QmUi/SettingsSearchReveal.h>
#include <game/client/QmUi/SettingsTextPlanCommit.h>
#include <game/client/QmUi/ThemeSelectionLayout.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiCacheQuantization.h>
#include <game/client/QmUi/UiContainers.h>
#include <game/client/QmUi/UiContext.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiMotion.h>
#include <game/client/QmUi/UiNavigation.h>
#include <game/client/QmUi/UiProgressRing.h>
#include <game/client/QmUi/UiScaledLabel.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiSurfaceText.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/animstate.h>
#include <game/client/components/binds.h>
#include <game/client/components/console.h>
#include <game/client/components/key_binder.h>
#include <game/client/components/menu_background.h>
#include <game/client/components/qmclient/bind_index.h>
#include <game/client/components/qmclient/browser_workspace_route.h>
#include <game/client/components/qmclient/cfg_editor_ui.h>
#include <game/client/components/qmclient/demo_display.h>
#include <game/client/components/qmclient/demo_ui.h>
#include <game/client/components/qmclient/favorite_map_note_input.h>
#include <game/client/components/qmclient/map_history_ui.h>
#include <game/client/components/qmclient/media_paths.h>
#include <game/client/components/tclient/menus_tclient_internal.h>
#if defined(CONF_VIDEORECORDER)
#include <engine/client/video_encoder.h>
#endif
#include <game/client/components/qmclient/modes.h>
#include <game/client/components/qmclient/perf_logging.h>
#include <game/client/components/qmclient/settings_text_gap_sampler.h>
#include <game/client/components/qmclient/statistics_ring_geometry.h>
#include <game/client/components/sounds.h>
#include <game/client/components/theme_scan.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/client/qm_icon_label.h>
#include <game/client/ui_listbox.h>
#include <game/localization.h>
#include <game/version.h>

#include <algorithm>
#include <chrono>
#include <cinttypes>
#include <cmath>
#include <cstdint>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

extern bool gs_SettingsAssetsEntityGamePreview;

namespace
{
	// 覆盖视频文件的二次确认：渲染弹窗在点「Ok」时已经把 m_Popup 置空，
	// 这里先把弹窗恢复成渲染页，再弹居中确认，取消后用户还能改名字。
	CUi::SConfirmPopupContext gs_ReplaceVideoConfirm;
	bool gs_ReplaceVideoPending = false;

	// 胶囊行高与内容缩放常量已提升到 menus.h（menus_ingame.cpp 的服务器导航栏也用）。
	constexpr float MENU_MENUBAR_GAP_NEW = 8.0f; // 导航→内容间隙（统一边距基准）
	constexpr float MENU_MENUBAR_HEIGHT_NEW = MENU_MENUBAR_CAPSULE_ROW_HEIGHT_NEW + MENU_MENUBAR_GAP_NEW;

	// 手机端菜单页的左右安全区：取整屏宽度的 4%（2640 宽下约 106px），
	// 设置页壳层也落在同一个矩形里，因此导航栏和所有页面共用这条竖线。
	// 只缩页面布局矩形，不动 CUi::Screen()，触摸输入仍按整屏坐标换算。
	void QmApplyMenuPageSideInset(CUIRect *pRect, float FullWidth)
	{
		if(!QmUiMobilePlatform())
			return;
		const float Left = std::clamp(FullWidth * 0.04f, 0.0f, FullWidth * 0.5f);
		const float Right = std::max(Left, FullWidth - Left);
		const float OldRight = pRect->x + pRect->w;
		pRect->x = std::max(pRect->x, Left);
		pRect->w = std::max(0.0f, std::min(OldRight, Right) - pRect->x);
	}

	void FormatStatsPlaytime(int64_t Seconds, bool TotalHours, char *pBuf, size_t BufSize)
	{
		Seconds = std::max<int64_t>(0, Seconds);
		const int64_t Hours = Seconds / (60 * 60);
		const int64_t Minutes = (Seconds / 60) % 60;
		const int64_t RemainingSeconds = Seconds % 60;
		if(TotalHours)
		{
			str_format(pBuf, BufSize, "%" PRId64 "h %" PRId64 "m %" PRId64 "s", Hours, Minutes, RemainingSeconds);
			return;
		}

		const int64_t Days = Hours / 24;
		str_format(pBuf, BufSize, "%" PRId64 "d %" PRId64 "h %" PRId64 "m %" PRId64 "s", Days, Hours % 24, Minutes, RemainingSeconds);
	}

	template<typename T>
	T SaturatingAdd(T Left, T Right)
	{
		if(Right > 0 && Left > std::numeric_limits<T>::max() - Right)
			return std::numeric_limits<T>::max();
		if(Right < 0 && Left < std::numeric_limits<T>::min() - Right)
			return std::numeric_limits<T>::min();
		return Left + Right;
	}

	bool IsStatsDDraceMode(const std::string &Mode)
	{
		// 官方 DDNet 聚合数据只属于主模式，不能套用到 Test/Space 等同名变体。
		return str_comp_nocase(Mode.c_str(), "DDraceNetwork") == 0 ||
		       str_comp_nocase(Mode.c_str(), "DDNet") == 0;
	}

	bool IsStatsGoresMode(const std::string &Mode)
	{
		return str_find_nocase(Mode.c_str(), "gores") != nullptr;
	}

	const char *AxiomStatsStatusText(EQmAxiomScoreStatus Status)
	{
		switch(Status)
		{
		case EQmAxiomScoreStatus::NOT_REQUESTED: return Localize("Not requested");
		case EQmAxiomScoreStatus::FETCHING: return Localize("Loading Axiom scores...");
		case EQmAxiomScoreStatus::READY: return "";
		case EQmAxiomScoreStatus::NOT_FOUND: return Localize("Player not found on Axiom");
		case EQmAxiomScoreStatus::AMBIGUOUS: return Localize("Multiple exact Axiom players found");
		case EQmAxiomScoreStatus::HTTP_ERROR: return Localize("Axiom score request failed");
		case EQmAxiomScoreStatus::API_ERROR: return Localize("Axiom API returned an error");
		case EQmAxiomScoreStatus::INVALID_RESPONSE: return Localize("Invalid Axiom API response");
		}
		return Localize("Axiom score request failed");
	}

	class CUiRenderOnlyScope
	{
	public:
		explicit CUiRenderOnlyScope(CUi *pUi) :
			m_pUi(pUi)
		{
			m_pUi->BeginRenderOnly();
		}

		~CUiRenderOnlyScope()
		{
			m_pUi->EndRenderOnly();
		}

	private:
		CUi *m_pUi;
	};

	bool SettingsMenuTextPlanItemBuildable(const CMenus::SMenuTextPlanItem &Item)
	{
		return !Item.m_TextId.empty() && !Item.m_Text.empty() && Item.m_FontSize > 0.0f && Item.m_Rect.w > 0.0f && Item.m_Rect.h > 0.0f;
	}

	// General 页的“语言”卡直接复用 Language 页的文本容器；它属于当前可见页，
	// 不能因为卡片内部沿用了 SETTINGS_LANGUAGE 就被可见上下文过滤掉。
	bool MenuTextPlanPageMatchesVisible(int ItemPage, int VisiblePage)
	{
		return ItemPage == VisiblePage ||
		       (VisiblePage == CMenus::SETTINGS_GENERAL && ItemPage == CMenus::SETTINGS_LANGUAGE);
	}

	bool MenuTextPlanItemMatchesVisible(int ItemPage, int ItemTab, int VisiblePage, int VisibleTab)
	{
		return MenuTextPlanPageMatchesVisible(ItemPage, VisiblePage) &&
		       (VisibleTab < 0 ? ItemTab < 0 : ItemTab == VisibleTab);
	}


}

using namespace FontIcons;
using namespace std::chrono_literals;

namespace
{
	constexpr float MENU_SWITCH_DURATION = ui_token::motion::PAGE_SLIDE.m_DurationSec;
	constexpr float MENU_SWITCH_ALPHA_MAX = 0.12f;
	// ---- ESC 菜单滑入/滑出 ----
	// 整块壳层（顶部导航 + 内容区）从屏幕上方滑下来，关闭时原路收回上方。
	// 位置只由一条 POS_Y 弹簧轨道承担：ζ<1 才有落位回弹，「曲线速率」来自弹簧
	// 解析解，不是分段手写缓动。弹性档由 qm_menu_slide_feel 配置（设置-图像-视觉效果）。
	// 弹簧只按「响应周期 + 阻尼比」这两个直觉量调，不按刚度/阻尼试错
	// （与 SUiSpringConfig::FromResponse 的 Apple Fluid Interfaces 范式同一套）。
	SUiSpringConfig MenuSlideSpring(bool Opening)
	{
		// 位移量 = 整屏高度，所以「过冲百分比」在这里会被放大成整百像素：
		// ζ=0.70 的 4.6% 过冲就是 57px 的下压回弹，观感是面板掉下去又弹回来。
		// 因此三档一律取高阻尼，弹性档只保留「落位时轻轻一顿」的量级。
		float Response = 0.26f;
		float DampingRatio = 0.88f;
		switch(std::clamp(g_Config.m_QmMenuSlideFeel, 0, 2))
		{
		case 0: // 柔和：临界阻尼，零过冲
			Response = 0.30f;
			DampingRatio = 1.00f;
			break;
		case 2: // 弹性：约 1.9% 过冲（整屏高度下 ≈23px），落位一顿就走
			Response = 0.24f;
			DampingRatio = 0.78f;
			break;
		default: // 标准：约 0.35% 过冲，肉眼几乎不回弹
			break;
		}
		// 收回比展开利落：关闭时缩短响应周期，别让面板在玩家眼前飘走。
		// 收起必须单调——越过目标会从屏幕外再往回落一下，读作「收一半又冒头」。
		if(!Opening)
		{
			Response *= 0.72f;
			DampingRatio = std::max(DampingRatio, 1.0f);
		}

		SUiSpringConfig Spring = SUiSpringConfig::FromResponse(Response, DampingRatio);
		// 位移单位是像素：0.5px 或 2px/s 以内即视为停，避免弹簧尾巴无限收敛。
		Spring.m_RestEpsilon = 0.5f;
		Spring.m_RestVelocity = 2.0f;
		return Spring;
	}

	// 滑动节点键：固定一条，不按控件 id 派生（壳层每帧同一个节点）。
	uint64_t MenuSlideNodeKey()
	{
		static const uint64_t s_NodeKey = BuildUiAnimNodeKey(static_cast<uint64_t>(str_quickhash("qm_menu_slide")), 0);
		return s_NodeKey;
	}

	// 滑动距离取整屏高度：设置页、服务器信息页的内容铺满整屏，只有整页滑出
	// 才是「从顶部滑离」；取一小段会变成「整页被抬起、底部露游戏画面」。
	// 游戏页内容少（顶部约 110px），靠弹簧前段的加速度把它尽快送进来，
	// 而不是缩短距离——距离一旦按页面改，同一手势在不同页面的位移就不一致。
	float MenuSlideDistance(CUi *pUi)
	{
		if(pUi != nullptr && pUi->Screen() != nullptr && pUi->Screen()->h > 1.0f)
			return pUi->Screen()->h;
		return 600.0f;
	}

	// 起点只在「真正打开」那一刻写一次，之后绘制趟只读轨道值——不在绘制趟推进本地时钟
	// （出图趟会把动画跑完、交互趟瞬变，这是 UI 全局术语规范 2.6 明令禁止的写法）。
	// 目标与起点分开传：关闭途中按 ESC 折返时，目标回到 0 但不能钉起点，
	// 否则面板会先瞬移到屏幕外再弹回来（狂按 ESC 时最刺眼的那种跳）。
	void StartMenuSlide(CGameClient *pGameClient, CUi *pUi, float Target, bool SnapToStart)
	{
		if(pGameClient == nullptr || !pGameClient->UiRuntimeV2()->Enabled() || g_Config.m_QmUiMotionLevel <= 0)
			return;

		CUiV2AnimationRuntime &AnimRuntime = pGameClient->UiRuntimeV2()->AnimRuntime();
		const uint64_t NodeKey = MenuSlideNodeKey();
		const float Distance = MenuSlideDistance(pUi);
		if(SnapToStart)
			AnimRuntime.SetValue(NodeKey, EUiAnimProperty::POS_Y, -Distance);

		SUiAnimRequest Request;
		Request.m_NodeKey = NodeKey;
		Request.m_Property = EUiAnimProperty::POS_Y;
		Request.m_Target = Target;
		Request.m_Transition.m_Driver = EUiAnimDriver::SPRING;
		Request.m_Transition.m_Spring = MenuSlideSpring(Target >= 0.0f);
		Request.m_Transition.m_Priority = 2;
		// 同一条轨道反复改目标：REPLACE 让新目标立刻接管，从当前位置续接，不排队。
		// 没有这条，「狂按 ESC」会变成一串排队动画，按几次就要等几次，完全不跟手。
		Request.m_Transition.m_Interrupt = EUiAnimInterruptPolicy::REPLACE;
		AnimRuntime.RequestAnimation(Request);
	}

	// 绘制趟只读。Instant 用于测量/背景趟与动效关闭：那里必须是终态，
	// 否则测量与绘制不同源（偏移后的矩形会让命中区与绘制错位）。
	float MenuSlideOffset(const CUiV2AnimationRuntime &AnimRuntime, bool Instant)
	{
		if(Instant)
			return 0.0f;
		return AnimRuntime.GetValue(MenuSlideNodeKey(), EUiAnimProperty::POS_Y, 0.0f);
	}

	// 出场的完成判据：轨道自然收敛（弹簧到 RestEpsilon 会自行结束），
	// 不用「距离小于阈值」自己判 —— 那会把回弹阶段的过冲当成还没到位。
	bool MenuSlideSettled(const CUiV2AnimationRuntime &AnimRuntime)
	{
		return !AnimRuntime.HasActiveAnimation(MenuSlideNodeKey(), EUiAnimProperty::POS_Y);
	}

	constexpr float MENU_TAB_HOVER_DURATION = ui_token::motion::HOVER_FADE.m_DurationSec;
	constexpr float MENU_TAB_DEFAULT_X_OFFSET = 0.0f;
	constexpr float MENU_TAB_DEFAULT_Y_OFFSET = 0.0f;
	constexpr float MENU_TAB_DEFAULT_W_OFFSET = 0.0f;
	constexpr float MENU_TAB_DEFAULT_H_OFFSET = 0.0f;
	constexpr float MENU_TAB_ANIM_EPSILON = 0.0001f;
	constexpr int MENU_IDLE_REFRESH_RATE = 60;
	constexpr auto MENU_IDLE_INTERACTION_GRACE_TIME = 450ms;
	int s_LastPlanCollectionScreenBucket = -1;
	CUIRect MenuButtonTextRect(const CUIRect *pRect, float FontFactor, float HoverLift)
	{
		CUIRect Text = *pRect;
		Text.HMargin(pRect->h >= 20.0f ? 2.0f : 1.0f, &Text);
		Text.HMargin((Text.h * FontFactor) / 2.0f, &Text);
		Text.y += HoverLift;
		return Text;
	}

	// 图标+文字组合布局：整组（图标格 + 间距 + 文字）在按钮文本区内水平居中，图标紧贴文字左侧。
	// 文字计划收集与实际绘制必须调用同一函数保证矩形一致；HoverLift 只影响 y，不影响 x/w 对齐。
	void MenuButtonIconTextLayout(ITextRender *pTextRender, const CUIRect *pRect, const char *pText, float FontFactor, float HoverLift, float TextFontSize, CUIRect *pIconRect, CUIRect *pTextRect)
	{
		CUIRect Text = MenuButtonTextRect(pRect, FontFactor, HoverLift);
		const float ResolvedTextFontSize = TextFontSize > 0.0f ? std::min(TextFontSize, Text.h * CUi::ms_FontmodHeight) : Text.h * CUi::ms_FontmodHeight;
		// 图标盒子由字形字号按 0.8 约定反推：直接用 Text.h 会比约定大 6%，
		// 同一个按钮里图标比文字小半档，和下拉 chevron 也不同源。
		const float IconSide = std::min(Text.h, ui_token::control::IconBox(ResolvedTextFontSize));
		const float Gap = ui_token::control::IconTextGap(ResolvedTextFontSize);
		const float TextWidth = pTextRender->TextWidth(ResolvedTextFontSize, pText);
		const auto Layout = ui_token::control::ResolveIconTextRow(Text, TextWidth, IconSide, Gap);
		// 图标盒与文字标签共用文本行；盒比行矮时按中间对齐，不能把盒顶贴到行顶，
		// 否则站点纹理与字体图标都会整体偏上。x 已由整组居中算好，这里只收敛 y。
		*pIconRect = QmIconLabelRect(Layout.m_Icon, Layout.m_Icon.w, TEXTALIGN_ML);
		*pTextRect = Layout.m_Text;
	}

	// 图标+文字按钮的标签属性：最大宽度按自然宽度留 1px 余量，并锁成单行。
	// 计划收集与实际绘制都从这里取，避免两边宽度/标志不一致导致文本容器反复重建。
	SLabelProperties MenuButtonLabelProps(const CUIRect &Text)
	{
		SLabelProperties Props;
		Props.m_MaxWidth = ui_token::control::ResolveTextMaxWidth(Text.w);
		Props.m_EllipsisAtEnd = true;
		return Props;
	}

	bool PerfDebugEnabled()
	{
		return QmPerfEnabled();
	}

	ColorRGBA MenuUiColorSurface(float AlphaScale, float ColorScale)
	{
		const ColorHSLA UiHsla(g_Config.m_QmUiColor);
		const ColorRGBA UiColor = color_cast<ColorRGBA>(UiHsla);
		const float BaseAlpha = maximum(UiColor.a, 0.70f);
		const float UiAlpha = g_Config.m_QmUiOpacity / 100.0f;
		return ColorRGBA(
			std::clamp(UiColor.r * ColorScale, 0.0f, 1.0f),
			std::clamp(UiColor.g * ColorScale, 0.0f, 1.0f),
			std::clamp(UiColor.b * ColorScale, 0.0f, 1.0f),
			std::clamp(BaseAlpha * UiAlpha * AlphaScale, 0.0f, 1.0f));
	}

	ColorRGBA MenuTabDefaultColor()
	{
		const ColorRGBA Base = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmUiColor));
		return Base.WithAlpha(std::clamp(g_Config.m_QmUiOpacity / 100.0f, 0.0f, 1.0f));
	}

	ColorRGBA MenuIconButtonDefaultColor()
	{
		return MenuTabDefaultColor();
	}

	ColorRGBA MenuTabActiveColor()
	{
		const ColorRGBA Base = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmUiColor));
		return Base.WithAlpha(std::clamp(g_Config.m_QmUiOpacity / 100.0f, 0.0f, 1.0f));
	}

	ColorRGBA MenuTabHoverColor()
	{
		const ColorRGBA Base = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmUiColor));
		return Base.WithAlpha(std::clamp(g_Config.m_QmUiOpacity / 100.0f, 0.0f, 1.0f));
	}

	ColorRGBA MenuMenubarHoverColor()
	{
		return MenuUiColorSurface(0.78f, 0.42f);
	}

	ColorRGBA MenuDangerTabDefaultColor()
	{
		const ColorRGBA Base = MenuTabDefaultColor();
		return ColorRGBA(maximum(Base.r, 0.20f), Base.g * 0.35f, Base.b * 0.35f, maximum(Base.a, 0.32f));
	}

	ColorRGBA MenuDangerTabHoverColor()
	{
		return ColorRGBA(1.0f, 0.15f, 0.15f, 0.52f);
	}

	// 胶囊 Tabbar：整排共用一个容器胶囊，激活位置由一枚滑块胶囊标记。
	// 容器与服务器列表面板同源（qm_ui_color / qm_ui_opacity「界面表面」，
	// 与 CMenus::BrowserPanelColor(1.0f) 一致），保证导航栏和下方列表底色一致，
	// 并统一跟随设置页「界面背景」配置；
	// 滑块与文字按容器明暗自适应 —— 默认暗色界面是「深容器 + 亮滑块 + 深字」，
	// 浅色界面自动反向，避免白底白滑块看不见。自适应规则本体在 ui_widget::CapsuleTabBar*。
	ColorRGBA MenuCapsuleSurfaceColor()
	{
		const ColorRGBA Base = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmUiColor));
		return Base.WithAlpha(std::clamp(g_Config.m_QmUiOpacity / 100.0f, 0.0f, 1.0f));
	}

	ColorRGBA MenuCapsuleTabIndicatorColor()
	{
		return ui_widget::CapsuleTabBarIndicatorColor(MenuCapsuleSurfaceColor());
	}

	ColorRGBA MenuCapsuleTabActiveLabelColor()
	{
		return ui_widget::CapsuleTabBarActiveLabelColor(MenuCapsuleSurfaceColor());
	}

	ColorRGBA MenuCapsuleTabInactiveLabelColor()
	{
		return ui_widget::CapsuleTabBarInactiveLabelColor(MenuCapsuleSurfaceColor());
	}

	ColorRGBA MenuCapsuleTabHoverColor()
	{
		return ui_widget::CapsuleTabBarHoverColor(MenuCapsuleSurfaceColor());
	}

	// MenuCapsuleTabBarStyle 已提升为 CMenus 成员（游戏内浏览页服务器导航栏共用），见 CMenus::MenuCapsuleTabBarStyle。
	void LogPerfStage(IClient *pClient, const char *pStage, const double DurationMs, const bool Force = false, const char *pExtra = nullptr)
	{
		QmPerfLogStage("perf/menu", pStage, DurationMs, Force, pClient, nullptr, nullptr, pExtra);
	}

	void LogSettingsInvalidatePerf(ESettingsInvalidationReason Reason, bool ClearsText, bool ClearsSection, bool ClearsPage, bool ClearsResource)
	{
		if(!PerfDebugEnabled())
			return;
		char aPayload[128];
		str_format(aPayload, sizeof(aPayload), "reason=%s text=%d section=%d page=%d resource=%d",
			SettingsInvalidationReasonName(Reason), ClearsText ? 1 : 0, ClearsSection ? 1 : 0, ClearsPage ? 1 : 0, ClearsResource ? 1 : 0);
		QmPerfLogPayload("perf/settings-invalidate", aPayload);
	}

	const char *MenuTextScopeName(CMenus::EMenuTextScope Scope)
	{
		switch(Scope)
		{
		case CMenus::MENU_TEXT_SCOPE_SETTINGS: return "settings";
		case CMenus::MENU_TEXT_SCOPE_INGAME: return "ingame";
		default: return "unknown";
		}
	}

	int MenuTextBucket(float Value)
	{
		return UiCacheRoundedBucket(Value, 10.0f);
	}

	constexpr size_t MENU_TEXT_CACHE_KEY_SIZE = 512;

	// 热路径直接格式化到调用方的栈缓冲，配合文本池的透明查找避免每个标签构造一次 std::string。
	void FormatMenuTextCacheKey(char *pKey, size_t KeySize, CMenus::EMenuTextScope Scope, int Page, int Tab, int Subtab, const char *pTextId, const CMenus::SMenuTextStyleKey &StyleKey)
	{
		str_format(pKey, KeySize, "%s:%d:%d:%d:%s:fs%d:al%d:mw%d:us%d:hd%d:cm%d",
			MenuTextScopeName(Scope), Page, Tab, Subtab, pTextId != nullptr ? pTextId : "",
			MenuTextBucket(StyleKey.m_FontSize), StyleKey.m_Align, StyleKey.m_MaxWidthBucket,
			StyleKey.m_UiScaleBucket, StyleKey.m_HiDpiScaleBucket, StyleKey.m_CompactMode);
	}

	// 计划收集等冷路径需要持有键本身，这里才真正分配字符串。
	std::string MenuTextCacheKey(CMenus::EMenuTextScope Scope, int Page, int Tab, int Subtab, const char *pTextId, const CMenus::SMenuTextStyleKey &StyleKey)
	{
		char aKey[MENU_TEXT_CACHE_KEY_SIZE];
		FormatMenuTextCacheKey(aKey, sizeof(aKey), Scope, Page, Tab, Subtab, pTextId, StyleKey);
		return aKey;
	}

	std::string MenuTextDescriptorKey(CMenus::EMenuTextScope Scope, int Page, int Tab, int Subtab, const char *pTextId)
	{
		char aKey[256];
		str_format(aKey, sizeof(aKey), "%s:%d:%d:%d:%s",
			MenuTextScopeName(Scope), Page, Tab, Subtab, pTextId != nullptr ? pTextId : "");
		return aKey;
	}

	float QmPerfEwma(float Previous, float Sample, float Alpha)
	{
		if(Sample <= 0.0f)
			return Previous * (1.0f - Alpha);
		if(Previous <= 0.0f)
			return Sample;
		return Previous * (1.0f - Alpha) + Sample * Alpha;
	}
}

IUiContext CMenus::TabBarUiContext() const
{
	IUiContext Context;
	Context.m_pUi = Ui();
	Context.m_pAnim = &GameClient()->UiRuntimeV2()->AnimRuntime();
	return Context;
}

ui_widget::SCapsuleTabBarStyle CMenus::SettingsCapsuleTabBarStyle() const
{
	return CapsuleTabBarStyleFor(SettingsTabbarColor());
}

ui_widget::SCapsuleTabBarStyle CMenus::CapsuleTabBarStyleFor(const ColorRGBA &SurfaceColor) const
{
	ui_widget::SCapsuleTabBarStyle Style;
	// 胶囊只当滑块轨道：在容器表面上再压一层暗色，深浅主题下都比容器深一档。
	Style.m_CapsuleColor = ColorRGBA(0.0f, 0.0f, 0.0f, 0.16f);
	Style.m_IndicatorColor = ui_widget::CapsuleTabBarIndicatorColor(SurfaceColor);
	Style.m_ActiveLabelColor = ui_widget::CapsuleTabBarActiveLabelColor(SurfaceColor);
	Style.m_InactiveLabelColor = ui_widget::CapsuleTabBarInactiveLabelColor(SurfaceColor);
	return Style;
}

ui_widget::SCapsuleTabBarStyle CMenus::MenuCapsuleTabBarStyle() const
{
	// 主导航胶囊：容器是悬浮表面本体（MenuCapsuleSurfaceColor 与 BrowserPanelColor(1.0f)
	// 同源，非压暗轨道），滑块与文字按该表面明暗自适应。
	ui_widget::SCapsuleTabBarStyle Style;
	Style.m_CapsuleColor = MenuCapsuleSurfaceColor();
	Style.m_IndicatorColor = ui_widget::CapsuleTabBarIndicatorColor(Style.m_CapsuleColor);
	Style.m_ActiveLabelColor = ui_widget::CapsuleTabBarActiveLabelColor(Style.m_CapsuleColor);
	Style.m_InactiveLabelColor = ui_widget::CapsuleTabBarInactiveLabelColor(Style.m_CapsuleColor);
	return Style;
}

int CMenus::DoSegmentedChoice(CButtonContainer *pButtons, const char *const *ppLabels, const int Count, const int Current, const CUIRect &Segments, const float Rounding, const ui_widget::SCapsuleTabBarStyle *pCapsuleStyle, float FontSize, const void *pConfigValue, const void *pSecondConfigValue)
{
	return DoSegmentedChoiceInternal(pButtons, ppLabels, Count, Current, Segments, Rounding, pCapsuleStyle, FontSize, pConfigValue, pSecondConfigValue, false);
}

int CMenus::DoNavigationTabs(CButtonContainer *pButtons, const char *const *ppLabels, const int Count, const int Current, const CUIRect &Segments, const float Rounding, const ui_widget::SCapsuleTabBarStyle *pCapsuleStyle, const float FontSize)
{
	return DoSegmentedChoiceInternal(pButtons, ppLabels, Count, Current, Segments, Rounding, pCapsuleStyle, FontSize, nullptr, nullptr, true);
}

int CMenus::DoSegmentedChoiceInternal(CButtonContainer *pButtons, const char *const *ppLabels, const int Count, const int Current, const CUIRect &Segments, const float Rounding, const ui_widget::SCapsuleTabBarStyle *pCapsuleStyle, float FontSize, const void *pConfigValue, const void *pSecondConfigValue, const bool Navigation)
{
	int NewValue = Current;
	if(pButtons == nullptr)
		return NewValue;
	if(FontSize <= 0.0f)
		FontSize = std::max(0.0f, Segments.h - 4.0f) * CUi::ms_FontmodHeight;
	SSettingsRadioState &State = m_SettingsRadioStates[pButtons];
	const auto Layout = PrepareSettingsChoice(*Ui(), State, Segments, ppLabels, Count, FontSize);
	if(Count <= 0 || ppLabels == nullptr)
		return NewValue;
	if(Layout.m_UseDropdown)
	{
		CUIRect Trigger = Segments;
		CUi::SDropDownProperties Props;
		Props.m_FontSize = FontSize;
		return DoSettingsDropDown(&Trigger, Current >= 0 && Current < Count ? Current : -1, ppLabels, Count, State.m_DropDown, Props, pConfigValue, pSecondConfigValue);
	}
	const ui_widget::SCapsuleTabBarStyle FallbackStyle = SettingsCapsuleTabBarStyle();
	const ui_widget::SCapsuleTabBarStyle &Style = pCapsuleStyle != nullptr ? *pCapsuleStyle : FallbackStyle;
	const uint64_t SegmentGroup = BuildUiAnimNodeKey(MakeUiScopeHash("segmented_choice_capsule"), reinterpret_cast<uint64_t>(pButtons));
	if(Navigation)
		NewValue = ui_widget::CapsuleTabBar(TabBarUiContext(), SegmentGroup, Layout.m_aSlots.data(), Layout.m_SegmentCount, Current, Style);
	else
		ui_widget::CapsuleTabBarChrome(TabBarUiContext(), SegmentGroup, Layout.m_aSlots.data(), Layout.m_SegmentCount, Current >= 0 && Current < Count ? Current : -1, Style);
	for(int i = 0; i < Layout.m_SegmentCount; ++i)
	{
		Ui()->DoConfigTooltip(&pButtons[i], &Layout.m_aSlots[i], pConfigValue, pSecondConfigValue);
		char aTextId[64];
		CUIElement *pTextElement = nullptr;
		const std::array<int, 3> Context = SettingsTextPlanVisibleContext(false);
		const bool SettingsText = m_MenuPage == PAGE_SETTINGS && ppLabels[i] != nullptr && ppLabels[i][0] != '\0';
		if(SettingsText)
		{
			uint32_t TextHash = 2166136261u;
			for(const unsigned char *pByte = reinterpret_cast<const unsigned char *>(ppLabels[i]); *pByte != '\0'; ++pByte)
				TextHash = (TextHash ^ *pByte) * 16777619u;
			str_format(aTextId, sizeof(aTextId), "settings-segment-%llx-%d-%08x", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(pButtons)), i, TextHash);
		}
		if(m_MenuTextPlanCollecting && ppLabels[i] != nullptr && ppLabels[i][0] != '\0')
		{
			if(SettingsText)
			{
				CUIRect Label;
				Layout.m_aSlots[i].HMargin(2.0f, &Label);
				SLabelProperties Props;
				Props.m_MaxWidth = Label.w;
				Props.m_MinimumFontSize = FontSize;
				Props.m_EllipsisAtEnd = true;
				CollectMenuTextPlanItem(
					MENU_TEXT_SCOPE_SETTINGS, Context[1], Context[2], -1, aTextId, ppLabels[i], &Label, FontSize,
					TEXTALIGN_MC, Props, BuildMenuTextStyleKey(&Label, FontSize, TEXTALIGN_MC, Props), "segmented-choice");
			}
		}
		else if(SettingsText)
		{
			CUIRect Label;
			Layout.m_aSlots[i].HMargin(2.0f, &Label);
			SLabelProperties Props;
			Props.m_MaxWidth = Label.w;
			Props.m_MinimumFontSize = FontSize;
			Props.m_EllipsisAtEnd = true;
			pTextElement = &MenuTextElement(MENU_TEXT_SCOPE_SETTINGS, Context[1], Context[2], -1, aTextId, BuildMenuTextStyleKey(&Label, FontSize, TEXTALIGN_MC, Props));
		}
		const bool Clicked = DoButton_MenuTab(&pButtons[i], ppLabels[i], (Navigation ? NewValue : Current) == i, &Layout.m_aSlots[i], IGraphics::CORNER_ALL, nullptr, nullptr, nullptr, nullptr, Rounding, nullptr, pTextElement, FontSize, true) != 0;
		if(!Navigation && Clicked)
			NewValue = i;
	}
	return NewValue;
}

CMenus::SMenuTextStyleKey CMenus::BuildMenuTextStyleKey(const CUIRect *pRect, float FontSize, int Align, const SLabelProperties &LabelProps) const
{
	SMenuTextStyleKey StyleKey;
	StyleKey.m_FontSize = FontSize;
	StyleKey.m_Align = Align;
	const float MaxWidth = LabelProps.m_MaxWidth >= 0.0f ? LabelProps.m_MaxWidth : (pRect != nullptr ? pRect->w : -1.0f);
	StyleKey.m_MaxWidthBucket = UiTextWidthBucket(MaxWidth);
	StyleKey.m_UiScaleBucket = std::clamp(g_Config.m_QmUiScale, 50, 200);
	const float HiDpiScale = Graphics() != nullptr ? Graphics()->ScreenHiDPIScale() : 1.0f;
	StyleKey.m_HiDpiScaleBucket = UiTextHiDpiBucket(HiDpiScale);
	StyleKey.m_CompactMode = 1;
	return StyleKey;
}

CMenus::SMenuTextStyleKey CMenus::SettingsMenuTextPlanStyleKey(const SMenuTextPlanItem &Item) const
{
	switch(Item.m_StyleMode)
	{
	case MENU_TEXT_STYLE_DEFAULT:
		return Item.m_StyleKey;
	case MENU_TEXT_STYLE_EXACT:
		return Item.m_StyleKey;
	case MENU_TEXT_STYLE_ALLOWLIST_DYNAMIC:
		return Item.m_StyleKey;
	case MENU_TEXT_STYLE_RECT:
	default:
		break;
	}
	return BuildMenuTextStyleKey(&Item.m_Rect, Item.m_FontSize, Item.m_Align, Item.m_LabelProps);
}

namespace
{
	CUIRect MenuTextSettingsContentView(CUIRect OuterScreen)
	{
		CUIRect TabBar, MainView;
		OuterScreen.HSplitTop(MENU_MENUBAR_HEIGHT_NEW, &TabBar, &MainView);
		QmApplyMenuPageSideInset(&MainView, OuterScreen.w + 16.0f);
		return MainView;
	}

	// 设置页与 ESC 计划共用同一套“设置”键：loading/idle/tab-switch 只是采样上下文，
	// 不应因为操作名变化就丢弃已经收集好的全量文本计划并从头再来。
	const char *MenuTextPlanOperation(const char *pOperation)
	{
		(void)pOperation;
		return "settings";
	}

	float MenuTextTargetFrameMs(IGraphics *pGraphics)
	{
		int RefreshRate = pGraphics != nullptr ? pGraphics->ScreenRefreshRate() : 0;
		if(RefreshRate <= 0)
			RefreshRate = g_Config.m_GfxScreenRefreshRate;
		return QmMenuTargetFrameMs(RefreshRate);
	}

	// 后台文本预热只能用主线程 CPU 忙时算余量。墙钟帧间隔包含 vsync 休眠，
	// 高刷下会显示 7ms 就把 6.25ms 周期判成“没有余量”，预热永远跑不起来。
	float MenuTextCpuMsAverage(const IClient *pClient, const SQmPerformanceMetrics &Performance)
	{
		const float MainThreadMs = pClient != nullptr ? pClient->MainThreadFrameTime() * 1000.0f : 0.0f;
		if(MainThreadMs > 0.0f)
			return MainThreadMs;
		if(Performance.m_MainThreadTimeMs > 0.0f)
			return Performance.m_MainThreadTimeMs;
		return Performance.m_FrameTimeMs;
	}

	float MenuTextCpuMsP95(const IClient *pClient, const SQmPerformanceMetrics &Performance)
	{
		if(Performance.m_MainThreadTimeP95Ms > 0.0f)
			return Performance.m_MainThreadTimeP95Ms;
		return MenuTextCpuMsAverage(pClient, Performance);
	}

	struct SQmSettingsTextPlanCollectionTrace
	{
		int64_t m_WorkNs = 0;
		int m_Units = 0;
		uint64_t m_MissingDescriptors = 0;
	};
	SQmSettingsTextPlanCollectionTrace s_QmSettingsTextPlanCollectionTrace;
	int s_QmStableMissingDescriptorsThisFrame = 0;

	// 计划收集只关心“卡片完整时会生成哪些 descriptor”。用户折叠过的卡片
	// 会让 Deck 跳过内容渲染，导致 expansion 后的首屏出现 missing_descriptor。
	// 每个收集单元短暂使用空折叠状态，结束后恢复原配置；不写盘、不改变可见页。
	class CScopedExpandedSettingsCards
	{
		char m_aCollapsed[sizeof(g_Config.m_QmSettingsCardCollapsed)] = {};
		int m_Migrated = 0;
		bool m_Active = false;

	public:
		explicit CScopedExpandedSettingsCards(bool Active) :
			m_Active(Active)
		{
			if(!m_Active)
				return;
			str_copy(m_aCollapsed, g_Config.m_QmSettingsCardCollapsed, sizeof(m_aCollapsed));
			m_Migrated = g_Config.m_QmSettingsCardCollapseMigrated;
			g_Config.m_QmSettingsCardCollapsed[0] = '\0';
			g_Config.m_QmSettingsCardCollapseMigrated = 1;
			qm_card_collapse::SyncFromConfig();
		}
		~CScopedExpandedSettingsCards()
		{
			if(!m_Active)
				return;
			str_copy(g_Config.m_QmSettingsCardCollapsed, m_aCollapsed, sizeof(g_Config.m_QmSettingsCardCollapsed));
			g_Config.m_QmSettingsCardCollapseMigrated = m_Migrated;
			qm_card_collapse::SyncFromConfig();
		}
		CScopedExpandedSettingsCards(const CScopedExpandedSettingsCards &) = delete;
		CScopedExpandedSettingsCards &operator=(const CScopedExpandedSettingsCards &) = delete;
	};

	const char *MenuTextInvalidationReasonName(ESettingsInvalidationReason Reason)
	{
		[[maybe_unused]] static constexpr const char *s_apMenuTextInvalidationReasonTaxonomy[] = {"language", "font", "window", "dpi", "layout_width", "compact_mode", "ui_scale", "theme", "config", "backend", "style"};
		switch(Reason)
		{
		case ESettingsInvalidationReason::LANGUAGE_CHANGED: return "language";
		case ESettingsInvalidationReason::FONT_CHANGED: return "font";
		case ESettingsInvalidationReason::BACKEND_CHANGED: return "backend";
		case ESettingsInvalidationReason::WINDOW_OR_SCALE_CHANGED: return "window";
		case ESettingsInvalidationReason::DPI_CHANGED: return "dpi";
		case ESettingsInvalidationReason::UI_SCALE_CHANGED: return "ui_scale";
		case ESettingsInvalidationReason::CONFIG_HASH_CHANGED: return "config";
		case ESettingsInvalidationReason::SECTION_SIZE_CHANGED: return "layout_width";
		case ESettingsInvalidationReason::RESOURCE_DIRECTORY_CHANGED: return "config";
		default: return "style";
		}
	}

	void LogSettingsTextPoolCoverageGap(IClient *pClient, const char *pEvent, CMenus::EMenuTextScope Scope, const char *pScopeName, int Page, int Tab, int Subtab, const char *pKey, const char *pReason, const char *pPlanStatus, const char *pOperation, uint64_t Frame)
	{
		if(!PerfDebugEnabled())
			return;
		static CQmSettingsTextGapSampler s_Sampler;
		const char *pSafeReason = pReason != nullptr ? pReason : "unknown";
		const char *pSafePlanStatus = pPlanStatus != nullptr ? pPlanStatus : "unknown";
		if(!s_Sampler.Allow(QmPerfSessionId(), Frame, Scope, Page, Tab, Subtab, pSafeReason, pSafePlanStatus))
			return;
		char aPayload[768];
		char aPage[32];
		if(Scope == CMenus::MENU_TEXT_SCOPE_SETTINGS)
			str_copy(aPage, SettingsPageCacheKey(Page, -1).c_str(), sizeof(aPage));
		else
			str_format(aPage, sizeof(aPage), "%d", Page);
		str_format(aPayload, sizeof(aPayload), "event=%s scope=%s page=%s tab=%d subtab=%d key=%s reason=%s plan_status=%s operation=%s coverage_frame=%" PRIu64 " log_sample=1 log_sample_limit=1",
			pEvent != nullptr ? pEvent : "settings_text_miss", pScopeName != nullptr ? pScopeName : MenuTextScopeName(Scope), aPage, Tab, Subtab,
			pKey != nullptr ? pKey : "", pSafeReason, pSafePlanStatus, pOperation != nullptr ? pOperation : "unknown", Frame);
		QmPerfLogPayload("perf/settings-text", aPayload, pClient, aPage);
	}

	void LogSettingsTextPoolUsage(IClient *pClient, CMenus::EMenuTextScope Scope, const char *pScopeName, int Page, int Tab, int Subtab, const char *pOperation, uint64_t Frame, int Candidates, int Hits, int Reused, int Misses, int Stales, int TextNew, int TextNewKey, int TextRebuild, int TextReused, int Planned, int Unplanned, int PoolHits, int RenderReadyHits, int BuildQueued, int FallbackImmediate)
	{
		if(!PerfDebugEnabled() || Candidates <= 0)
			return;
		char aPayload[768];
		char aPage[32];
		if(Scope == CMenus::MENU_TEXT_SCOPE_SETTINGS)
			str_copy(aPage, SettingsPageCacheKey(Page, -1).c_str(), sizeof(aPage));
		else
			str_format(aPage, sizeof(aPage), "%d", Page);
		str_format(aPayload, sizeof(aPayload), "event=settings_text_usage scope=%s page=%s tab=%d subtab=%d operation=%s coverage_frame=%" PRIu64 " text_class=static_stable scheduler_coverage=%s candidates=%d hits=%d reused=%d miss=%d stale=%d text_new=%d text_new_key=%d text_rebuild=%d text_reused=%d planned=%d unplanned=%d missing_descriptors=%d pool_hit=%d render_ready_hit=%d build_queued=%d fallback_immediate=%d",
			pScopeName != nullptr ? pScopeName : MenuTextScopeName(Scope), aPage, Tab, Subtab, pOperation != nullptr ? pOperation : "unknown", Frame,
			FallbackImmediate > 0 ? "uncovered" : "budgeted",
			Candidates, Hits, Reused, Misses, Stales, TextNew, TextNewKey, TextRebuild, TextReused, Planned, Unplanned, s_QmStableMissingDescriptorsThisFrame, PoolHits, RenderReadyHits, BuildQueued, FallbackImmediate);
		QmPerfLogPayload("perf/settings-text", aPayload, pClient, aPage);
	}

	[[maybe_unused]] const char *StableTextMiss()
	{
		return "event=settings_text_miss";
	}

	[[maybe_unused]] const char *StableTextStale()
	{
		return "event=settings_text_stale";
	}

	const char *MenuPageName(const int Page)
	{
		switch(Page)
		{
		case CMenus::PAGE_NEWS: return "news";
		case CMenus::PAGE_INTERNET: return "internet";
		case CMenus::PAGE_LAN: return "lan";
		case CMenus::PAGE_FAVORITES: return "favorites";
		case CMenus::PAGE_FAVORITE_COMMUNITY_1: return "favorite_community_1";
		case CMenus::PAGE_FAVORITE_COMMUNITY_2: return "favorite_community_2";
		case CMenus::PAGE_FAVORITE_COMMUNITY_3: return "favorite_community_3";
		case CMenus::PAGE_FAVORITE_COMMUNITY_4: return "favorite_community_4";
		case CMenus::PAGE_FAVORITE_COMMUNITY_5: return "favorite_community_5";
		case CMenus::PAGE_FAVORITE_MAPS: return "favorite_maps";
		case CMenus::PAGE_DEMOS: return "demos";
		case CMenus::PAGE_SETTINGS: return "settings";
		case CMenus::PAGE_STATS: return "stats";
		default: return "unknown";
		}
	}

	const char *GamePageName(const int Page)
	{
		switch(Page)
		{
		case CMenus::PAGE_GAME: return "game";
		case CMenus::PAGE_PLAYERS: return "players";
		case CMenus::PAGE_SERVER_INFO: return "server_info";
		case CMenus::PAGE_NETWORK: return "browser";
		case CMenus::PAGE_GHOST: return "ghost";
		case CMenus::PAGE_RANK_DEMO: return "rank_demo";
		case CMenus::PAGE_CALLVOTE: return "call_vote";
		case CMenus::PAGE_SETTINGS: return "settings";
		case CMenus::PAGE_DEMOS: return "demos";
		case CMenus::PAGE_UNFINISHED_MAPS: return "unfinished_maps";
		default: return "unknown";
		}
	}

	const char *ClientStateName(const IClient::EClientState State)
	{
		switch(State)
		{
		case IClient::STATE_OFFLINE: return "offline";
		case IClient::STATE_CONNECTING: return "connecting";
		case IClient::STATE_LOADING: return "loading";
		case IClient::STATE_ONLINE: return "online";
		case IClient::STATE_DEMOPLAYBACK: return "demoplayback";
		case IClient::STATE_QUITTING: return "quitting";
		case IClient::STATE_RESTARTING: return "restarting";
		default: return "unknown";
		}
	}
}

float CMenus::QmUiTargetFrameMs()
{
	return MenuTextTargetFrameMs(Graphics());
}

float CMenus::QmUiCpuMsAverage() const
{
	const SQmPerformanceMetrics &Performance = GameClient()->m_QmMonitoring.Snapshot().m_Performance;
	return MenuTextCpuMsAverage(Client(), Performance);
}

float CMenus::QmUiCpuMsP95() const
{
	const SQmPerformanceMetrics &Performance = GameClient()->m_QmMonitoring.Snapshot().m_Performance;
	return MenuTextCpuMsP95(Client(), Performance);
}

ColorRGBA CMenus::ms_GuiColor;
ColorRGBA CMenus::ms_ColorTabbarInactiveOutgame;
ColorRGBA CMenus::ms_ColorTabbarActiveOutgame;
ColorRGBA CMenus::ms_ColorTabbarHoverOutgame;
ColorRGBA CMenus::ms_ColorTabbarInactive;
ColorRGBA CMenus::ms_ColorTabbarActive = ColorRGBA(0, 0, 0, 0.5f);
ColorRGBA CMenus::ms_ColorTabbarHover;
ColorRGBA CMenus::ms_ColorTabbarInactiveIngame;
ColorRGBA CMenus::ms_ColorTabbarActiveIngame;
ColorRGBA CMenus::ms_ColorTabbarHoverIngame;

float CMenus::ms_ButtonHeight = 25.0f;
float CMenus::ms_ListheaderHeight = 15.0f;

CMenus::CMenus()
{
	m_Popup = POPUP_NONE;
	m_MenuPage = 0;
	m_GamePage = PAGE_GAME;

	m_NeedRestartGraphics = false;
	m_NeedRestartSound = false;
	m_NeedSendinfo = false;
	m_NeedSendDummyinfo = false;
	m_MenuActive = true;
	m_ShowStart = true;

	m_DemoBrowserSource = DEMO_BROWSER_SOURCE_DEMOS;
	str_copy(m_aCurrentDemoFolder, DemoBrowserBaseFolder());
	m_DemolistStorageType = IStorage::TYPE_ALL;

	m_DemoPlayerState = DEMOPLAYER_NONE;
	m_Dummy = false;

	for(SUIAnimator &Animator : m_aAnimatorsSettingsTab)
	{
		Animator.m_Active = false;
		Animator.m_ScaleLabel = false;
		Animator.m_YOffset = -2.5f;
		Animator.m_HOffset = 5.0f;
		Animator.m_WOffset = 5.0f;
		Animator.m_RepositionLabel = true;
		Animator.m_XOffset = 0.0f;
		Animator.m_Value = 0.0f;
		Animator.m_Time = std::chrono::nanoseconds::zero();
	}

	for(SUIAnimator &Animator : m_aAnimatorsBigPage)
	{
		Animator.m_Active = false;
		Animator.m_ScaleLabel = false;
		Animator.m_RepositionLabel = false;
		Animator.m_XOffset = 0.0f;
		Animator.m_YOffset = 0.0f;
		Animator.m_HOffset = 0.0f;
		Animator.m_WOffset = 0.0f;
		Animator.m_Value = 0.0f;
		Animator.m_Time = std::chrono::nanoseconds::zero();
	}

	for(SUIAnimator &Animator : m_aAnimatorsSmallPage)
	{
		Animator.m_Active = false;
		Animator.m_ScaleLabel = false;
		Animator.m_RepositionLabel = false;
		Animator.m_XOffset = 0.0f;
		Animator.m_YOffset = 0.0f;
		Animator.m_HOffset = 0.0f;
		Animator.m_WOffset = 0.0f;
		Animator.m_Value = 0.0f;
		Animator.m_Time = std::chrono::nanoseconds::zero();
	}

	m_PasswordInput.SetBuffer(g_Config.m_Password, sizeof(g_Config.m_Password));
	m_PasswordInput.SetHidden(true);
}

IUiContext CMenus::SettingsUiContext(const char *pScope, const float UiScale)
{
	m_SettingsUiTheme = ResolveUiTheme(ColorHSLA(g_Config.m_QmUiColor), g_Config.m_QmUiOpacity / 100.0f, ColorHSLA(g_Config.m_QmUiAccentColor).WithAlpha(g_Config.m_QmUiAccentOpacity / 100.0f));
	IUiContext Context;
	Context.m_pUi = Ui();
	Context.m_pAnim = &GameClient()->UiRuntimeV2()->AnimRuntime();
	Context.m_pTree = &GameClient()->UiRuntimeV2()->Tree();
	Context.m_pMenus = this;
	Context.m_pTooltips = &GameClient()->m_Tooltips;
	Context.m_pTextRender = TextRender();
	Context.m_pStorage = Storage();
	Context.m_pTheme = &m_SettingsUiTheme;
	Context.m_ScopeHash = MakeUiScopeHash(pScope);
	Context.m_FrameDt = GameClient()->UiRuntimeV2()->FrameDt();
	Context.m_UiScale = UiScale;
	if(Ui()->RenderOnly())
	{
		Context.m_pAnim = nullptr;
		Context.m_pTree = nullptr;
	}
	return Context;
}

int CMenus::DoSettingsDropDown(CUIRect *pRect, const int CurSelection, const char *const *ppStrs, const int Num, CUi::SDropDownState &State, CUi::SDropDownProperties Properties, const void *pConfigValue, const void *pSecondConfigValue, const CUIRect *pHelpRect)
{
	if(pConfigValue != nullptr)
		Properties.m_pConfigValue = pConfigValue;
	if(pSecondConfigValue != nullptr)
		Properties.m_pSecondConfigValue = pSecondConfigValue;
	if(pConfigValue != nullptr && !m_MenuTextPlanCollecting)
	{
		const CUIRect &HoverRect = pHelpRect != nullptr ? *pHelpRect : *pRect;
		CUIRect Anchor = HoverRect;
		if(Anchor.x < pRect->x)
			Anchor.w = pRect->x - Anchor.x;
		GameClient()->m_Tooltips.DoSettingsToolTipForConfig(&State.m_ButtonContainer, &HoverRect, pConfigValue, &Anchor, pSecondConfigValue);
	}
	// 所有设置页下拉框统一使用当前设置主题，调用点不得回退到旧的默认配色；
	// 弹层边框与设置卡片边框同源，避免强调色高亮蓝框。
	Properties.m_VisualStyle = QmSettingsDropdownVisualStyle(m_SettingsUiTheme, SettingsCardDeckVisualOptions().m_BorderColor);
	// 卡片内部裁剪区会在弹层打开后失效，锚点判断必须使用设置页最外层 viewport。
	if(Properties.m_pAnchorViewport == nullptr)
		Properties.m_pAnchorViewport = Ui()->IsClipped() ? Ui()->OutermostClipArea() : Ui()->Screen();
	// 弹窗渲染上下文没有激活裁剪区（裁剪栈为空），此时回退到整屏 viewport；
	// 与 ui_popups.cpp DoDropDown 的既有回退模式保持一致，避免断言崩溃。
	if(Properties.m_pPopupViewport == nullptr)
		Properties.m_pPopupViewport = Ui()->IsClipped() ? Ui()->OutermostClipArea() : Ui()->Screen();
	return Ui()->DoDropDown(pRect, CurSelection, ppStrs, Num, State, Properties);
}

SCardMotionSpec CMenus::SettingsCardMotionSpec() const
{
	// 四类卡片动画不再单独配置：动效强度是唯一开关，四档全部跟随它。
	// 拆成多个开关后，同一个界面会出现「卡片高度动画开着、入场动画关着」的半套效果。
	const bool AnimateCards = g_Config.m_QmUiMotionLevel > 0;
	return ResolveCardMotionSpec(g_Config.m_QmUiMotionLevel, AnimateCards, AnimateCards, AnimateCards, AnimateCards);
}

SSettingsCardDeckVisualOptions CMenus::SettingsCardDeckVisualOptions() const
{
	SSettingsCardDeckVisualOptions Options;
	Options.m_RainbowTitles = g_Config.m_QmUiCardRainbowTitles != 0;
	Options.m_AlwaysShowBorders = g_Config.m_QmUiCardBorders != 0;
	Options.m_BorderColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmUiCardBorderColor, true));
	const ColorRGBA CardColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmUiCardColor));
	Options.m_SurfaceColor = CardColor.WithAlpha(std::clamp(g_Config.m_QmUiCardOpacity / 100.0f, 0.0f, 1.0f));
	Options.m_UseSurfaceColor = true;
	return Options;
}

qm_card_order::CModel &CMenus::SettingsCardOrderModel()
{
	if(!m_SettingsCardOrderLoaded)
		LoadSettingsCardOrderModel();
	return m_SettingsCardOrderModel;
}

qm_card_order::CModel &CMenus::SettingsCardOrderModelForRenderPass()
{
	if(!Ui()->MeasurementOnly())
		return SettingsCardOrderModel();
	if(!m_SettingsCardRenderOnlyOrderInitialized || m_SettingsCardRenderOnlyOrderSource != g_Config.m_QmGlobalCardOrder)
	{
		m_SettingsCardRenderOnlyOrderModel.LoadMerged(g_Config.m_QmGlobalCardOrder, qm_card_registry::BuildDefaultEntries());
		qm_card_registry::RepairRemovedModernTabs(m_SettingsCardRenderOnlyOrderModel);
		qm_card_registry::RepairLegacyBindTab(m_SettingsCardRenderOnlyOrderModel);
		qm_card_registry::RepairLegacyKeyBindsTab(m_SettingsCardRenderOnlyOrderModel);
		qm_card_registry::RepairLegacyCreditsTabs(m_SettingsCardRenderOnlyOrderModel);
		qm_card_registry::RepairLegacyTeeLayout(m_SettingsCardRenderOnlyOrderModel);
		qm_card_registry::RepairLegacyChatBubbleTab(m_SettingsCardRenderOnlyOrderModel);
		qm_card_registry::RepairLegacyBindStatusHudTab(m_SettingsCardRenderOnlyOrderModel);
		qm_card_registry::RepairLegacyPredictionCardTabs(m_SettingsCardRenderOnlyOrderModel);
		qm_card_registry::RepairLegacyEntityOverlayTab(m_SettingsCardRenderOnlyOrderModel);
		qm_card_registry::RepairMisplacedCardTabs(m_SettingsCardRenderOnlyOrderModel);
		m_SettingsCardRenderOnlyOrderSource = g_Config.m_QmGlobalCardOrder;
		m_SettingsCardRenderOnlyOrderInitialized = true;
	}
	return m_SettingsCardRenderOnlyOrderModel;
}

CSettingsCardDeck &CMenus::SettingsCardDeckForRenderPass()
{
	return Ui()->MeasurementOnly() ? m_SettingsCardRenderOnlyDeck : m_SettingsCardDeck;
}

void CMenus::LoadSettingsCardOrderModel()
{
	if(m_SettingsCardOrderLoaded)
		return;

	const std::vector<qm_card_order::SEntry> Defaults = qm_card_registry::BuildDefaultEntries();
	m_SettingsCardOrderModel.LoadMerged(g_Config.m_QmGlobalCardOrder, Defaults);
	const auto CopyModelEntries = [](const qm_card_order::CModel &Source) {
		std::vector<qm_card_order::SEntry> vEntries;
		vEntries.reserve(Source.Count());
		for(int EntryIndex = 0; EntryIndex < Source.Count(); ++EntryIndex)
			vEntries.push_back(Source.Entry(EntryIndex));
		return vEntries;
	};
	const auto MakeCandidate = [&](qm_card_order::CModel &Candidate) {
		Candidate.SetEntries(CopyModelEntries(m_SettingsCardOrderModel));
		if(!m_SettingsCardOrderModel.IsDirty())
			Candidate.ClearDirty();
	};
	const auto PersistCandidate = [&](const qm_card_order::CModel &Candidate, const bool CandidateChanged, const bool ForcePersist = false) {
		if(!ForcePersist && !CandidateChanged && !m_SettingsCardOrderModel.IsDirty())
			return true;
		char aSerialized[sizeof(g_Config.m_QmGlobalCardOrder)];
		if(!Candidate.Serialize(aSerialized, sizeof(aSerialized)))
			return false;
		str_copy(g_Config.m_QmGlobalCardOrder, aSerialized, sizeof(g_Config.m_QmGlobalCardOrder));
		if(CandidateChanged)
			m_SettingsCardOrderModel.SetEntries(CopyModelEntries(Candidate));
		m_SettingsCardOrderModel.ClearDirty();
		return true;
	};
	const auto PersistCurrentLayout = [&]() {
		char aSerialized[sizeof(g_Config.m_QmGlobalCardOrder)];
		if(!m_SettingsCardOrderModel.Serialize(aSerialized, sizeof(aSerialized)))
			return false;
		str_copy(g_Config.m_QmGlobalCardOrder, aSerialized, sizeof(g_Config.m_QmGlobalCardOrder));
		m_SettingsCardOrderModel.ClearDirty();
		return true;
	};
	const auto PersistAndAdvanceLayoutVersion = [&](const int Version, const bool ForcePersist = false) {
		if((ForcePersist || m_SettingsCardOrderModel.IsDirty()) && !PersistCurrentLayout())
			return false;
		g_Config.m_QmCardLayoutVersion = Version;
		return true;
	};
	// 归属修复不依赖布局版本，也不能被较早的可选布局迁移阻断。
	// 写回失败时仍保留可显示的内存布局，下次加载会再次尝试修复。
	const bool ModernTabsChanged = qm_card_registry::RepairRemovedModernTabs(m_SettingsCardOrderModel);
	const bool LegacyBindTabChanged = qm_card_registry::RepairLegacyBindTab(m_SettingsCardOrderModel);
	const bool KeyBindsTabChanged = qm_card_registry::RepairLegacyKeyBindsTab(m_SettingsCardOrderModel);
	const bool CreditsLayoutChanged = qm_card_registry::RepairLegacyCreditsTabs(m_SettingsCardOrderModel);
	const bool TeeLayoutChanged = qm_card_registry::RepairLegacyTeeLayout(m_SettingsCardOrderModel);
	const bool ChatBubbleTabChanged = qm_card_registry::RepairLegacyChatBubbleTab(m_SettingsCardOrderModel);
	const bool BindStatusHudTabChanged = qm_card_registry::RepairLegacyBindStatusHudTab(m_SettingsCardOrderModel);
	const bool PredictionCardTabsChanged = qm_card_registry::RepairLegacyPredictionCardTabs(m_SettingsCardOrderModel);
	const bool EntityOverlayTabChanged = qm_card_registry::RepairLegacyEntityOverlayTab(m_SettingsCardOrderModel);
	const bool MisplacedCardTabsChanged = qm_card_registry::RepairMisplacedCardTabs(m_SettingsCardOrderModel);
	if((ModernTabsChanged || LegacyBindTabChanged || KeyBindsTabChanged || CreditsLayoutChanged || TeeLayoutChanged || ChatBubbleTabChanged || BindStatusHudTabChanged || PredictionCardTabsChanged || EntityOverlayTabChanged || MisplacedCardTabsChanged) && !PersistCurrentLayout())
	{
		m_SettingsCardOrderLoaded = true;
		return;
	}
	if(g_Config.m_QmGlobalCardOrder[0] == '\0' && g_Config.m_QmCardOrderMigrated == 0)
	{
		qm_card_order::CModel Candidate;
		MakeCandidate(Candidate);
		const bool QmLayoutChanged = qm_module::LoadLegacyQmLayoutIntoModel(Candidate, g_Config.m_QmSidebarCardOrder);
		const bool TClientLayoutChanged = qm_module::LoadLegacyTClientLayoutIntoModel(Candidate, g_Config.m_QmSettingsCardOrder);
		const bool LegacyKeyBindsMoved = qm_card_registry::RepairLegacyKeyBindsTab(Candidate);
		const bool CardTabsRepaired = qm_card_registry::RepairMisplacedCardTabs(Candidate);
		const bool CandidateChanged = QmLayoutChanged || TClientLayoutChanged || LegacyKeyBindsMoved || CardTabsRepaired;
		if(!PersistCandidate(Candidate, CandidateChanged, true))
		{
			m_SettingsCardOrderLoaded = true;
			return;
		}
		g_Config.m_QmCardOrderMigrated = 1;
	}
	if(g_Config.m_QmCardLayoutVersion < 1)
	{
		qm_card_order::CModel Candidate;
		MakeCandidate(Candidate);
		const auto IsAtOldDefault = [&](const char *pStableId, const char *pTab, int OldColumn, int OldOrder) {
			const int Index = Candidate.FindByStableId(pStableId);
			if(Index < 0)
				return false;
			const qm_card_order::SEntry &Entry = Candidate.Entry(Index);
			return str_comp(Entry.m_pDefaultTab, pTab) == 0 && Entry.m_Column == OldColumn && Entry.m_OrderInColumn == OldOrder;
		};
		bool CandidateChanged = false;
		const std::vector<const char *> vContributorIds = {
			"deck:qmclient-contributors-community",
			"deck:qmclient-contributors-sponsors",
		};
		const bool ContributorsStillOldDefault =
			IsAtOldDefault("deck:qmclient-contributors-community", "qmclient-contributors", 0, 0) &&
			IsAtOldDefault("deck:qmclient-contributors-sponsors", "qmclient-contributors", 0, 1) &&
			qm_card_order::TabContainsOnlyStableIds(Candidate, "qmclient-contributors", vContributorIds);
		if(ContributorsStillOldDefault)
		{
			Candidate.MoveToTab("deck:qmclient-contributors-sponsors", "qmclient-contributors", 2, 0);
			Candidate.MoveToTab("deck:qmclient-contributors-community", "qmclient-contributors", 1, 0);
			CandidateChanged = true;
		}
		const std::vector<const char *> vBindWheelIds = {
			"deck:tclient-bind-wheel-editor",
			"deck:tclient-bind-wheel-preview",
		};
		const bool BindWheelStillOldDefault =
			IsAtOldDefault("deck:tclient-bind-wheel-editor", "tclient-bind-wheel", 1, 0) &&
			IsAtOldDefault("deck:tclient-bind-wheel-preview", "tclient-bind-wheel", 1, 1) &&
			qm_card_order::TabContainsOnlyStableIds(Candidate, "tclient-bind-wheel", vBindWheelIds);
		if(BindWheelStillOldDefault)
		{
			Candidate.MoveToTab("deck:tclient-bind-wheel-preview", "tclient-bind-wheel", 2, 0);
			CandidateChanged = true;
		}
		if(!PersistCandidate(Candidate, CandidateChanged))
		{
			m_SettingsCardOrderLoaded = true;
			return;
		}
		g_Config.m_QmCardLayoutVersion = 1;
	}
	if(g_Config.m_QmCardLayoutVersion < 3)
	{
		qm_card_order::CModel Candidate;
		MakeCandidate(Candidate);
		const std::vector<qm_card_order::SEntry> vLegacyStatusBarDefaults = {
			{"deck:tclient-status-bar-settings", "tclient-status-bar", 1, 0},
			{"deck:tclient-status-bar-items", "tclient-status-bar", 1, 1},
			{"deck:tclient-status-bar-preview", "tclient-status-bar", 1, 2},
		};
		const std::vector<const char *> vStatusBarIds = {
			"deck:tclient-status-bar-settings",
			"deck:tclient-status-bar-items",
			"deck:tclient-status-bar-preview",
		};
		const std::vector<qm_card_order::SEntry> vTargetStatusBarLayout = {
			{"deck:tclient-status-bar-settings", "tclient-status-bar", 1, 0},
			{"deck:tclient-status-bar-items", "tclient-status-bar", 2, 0},
			{"deck:tclient-status-bar-preview", "tclient-status-bar", 1, 1},
		};
		const qm_card_order::EExplicitLayoutStatus ExplicitStatus = qm_card_order::ClassifyExplicitLayout(g_Config.m_QmGlobalCardOrder, vLegacyStatusBarDefaults, vStatusBarIds);
		if(ExplicitStatus == qm_card_order::EExplicitLayoutStatus::INVALID)
		{
			m_SettingsCardOrderLoaded = true;
			return;
		}
		const bool ShouldMigrate = ExplicitStatus == qm_card_order::EExplicitLayoutStatus::MATCH;
		const bool CandidateChanged = ShouldMigrate && qm_card_order::MigrateExactLayout(Candidate, "tclient-status-bar", vLegacyStatusBarDefaults, vTargetStatusBarLayout, vStatusBarIds);
		if(ShouldMigrate && !CandidateChanged)
		{
			m_SettingsCardOrderLoaded = true;
			return;
		}
		if(!PersistCandidate(Candidate, CandidateChanged))
		{
			m_SettingsCardOrderLoaded = true;
			return;
		}
		g_Config.m_QmCardLayoutVersion = 3;
	}
	if(g_Config.m_QmCardLayoutVersion < 4)
	{
		qm_card_order::CModel Candidate;
		MakeCandidate(Candidate);
		const std::vector<qm_card_order::SEntry> vLegacyTeeDefaults = {
			{"deck:tee-identity", "tee", 0, 0},
			{"deck:tee-skin-options", "tee", 1, 0},
			{"deck:tee-skin-list", "tee", 2, 0},
		};
		const std::vector<const char *> vTeeIds = {
			"deck:tee-identity",
			"deck:tee-skin-options",
			"deck:tee-skin-list",
		};
		const std::vector<qm_card_order::SEntry> vTargetTeeLayout = {
			{"deck:tee-identity", "tee", 1, 0},
			{"deck:tee-skin-options", "tee", 2, 0},
			{"deck:tee-skin-list", "tee", 0, 0},
		};
		const qm_card_order::EExplicitLayoutStatus ExplicitStatus = qm_card_order::ClassifyExplicitLayout(g_Config.m_QmGlobalCardOrder, vLegacyTeeDefaults, vTeeIds);
		if(ExplicitStatus == qm_card_order::EExplicitLayoutStatus::INVALID)
		{
			m_SettingsCardOrderLoaded = true;
			return;
		}
		const bool ShouldMigrate = ExplicitStatus == qm_card_order::EExplicitLayoutStatus::MATCH;
		const bool CandidateChanged = ShouldMigrate && qm_card_order::MigrateExactLayout(Candidate, "tee", vLegacyTeeDefaults, vTargetTeeLayout, vTeeIds);
		if(ShouldMigrate && !CandidateChanged)
		{
			m_SettingsCardOrderLoaded = true;
			return;
		}
		if(!PersistCandidate(Candidate, CandidateChanged))
		{
			m_SettingsCardOrderLoaded = true;
			return;
		}
		g_Config.m_QmCardLayoutVersion = 4;
	}
	if(g_Config.m_QmCardLayoutVersion < 5)
	{
		// 敌对列表从五张独立卡收敛为一个完整编辑器；LoadMerged 已按新 registry
		// 清理旧 stable ID，这里把规范化后的结果写回，避免每次启动重复迁移。
		if(!PersistAndAdvanceLayoutVersion(5, true))
		{
			m_SettingsCardOrderLoaded = true;
			return;
		}
	}
	if(g_Config.m_QmCardLayoutVersion < 6 && !qmclient::settings_card_order::TryMigrateTClientMainCardsLayout(m_SettingsCardOrderModel, g_Config.m_QmGlobalCardOrder, g_Config.m_QmCardLayoutVersion))
	{
		m_SettingsCardOrderLoaded = true;
		return;
	}
	if(g_Config.m_QmCardLayoutVersion < 7)
	{
		// 状态栏代码已并入预览卡。LoadMerged 会按当前 registry 移除旧 stable ID，
		// 强制写回使旧布局不会在后续启动时反复参与合并。
		if(!PersistAndAdvanceLayoutVersion(7, true))
		{
			m_SettingsCardOrderLoaded = true;
			return;
		}
	}
	if(g_Config.m_QmCardLayoutVersion < 9)
	{
		// 只迁移仍使用旧默认排列的 Tee 页，保留手动排序。
		qm_card_order::CModel Candidate;
		MakeCandidate(Candidate);
		const bool Changed = qm_card_registry::RepairLegacyTeeLayout(Candidate);
		if(!PersistCandidate(Candidate, Changed))
		{
			m_SettingsCardOrderLoaded = true;
			return;
		}
		g_Config.m_QmCardLayoutVersion = 9;
	}
	if(g_Config.m_QmCardLayoutVersion < 10)
	{
		// TClient 信息 tab 与栖梦贡献者 tab 的卡片统一并入顶层「贡献者」页（deck=qmclient-contributors），
		// 「隐藏设置选项卡」卡随之删除。旧 deck（tclient-info / qmclient-contributors-ddnet）不复存在，
		// 旧 deck 里的卡无条件搬走，否则会因 tab 失配而从页面上消失。
		// 栖梦侧三张卡的 deck 未变，仅默认列位让位给新卡：先记录是否仍在旧默认位，
		// 再统一搬移，避免移动过程中列位变化污染判断，同时保留用户自定义布局。
		qm_card_order::CModel Candidate;
		MakeCandidate(Candidate);
		const auto IsAtOldDefault = [&Candidate](const char *pStableId, int OldColumn, int OldOrder) {
			const int Index = Candidate.FindByStableId(pStableId);
			if(Index < 0)
				return false;
			const qm_card_order::SEntry &Entry = Candidate.Entry(Index);
			return str_comp(Entry.m_pDefaultTab, "qmclient-contributors") == 0 && Entry.m_Column == OldColumn && Entry.m_OrderInColumn == OldOrder;
		};
		const bool CommunityAtOldDefault = IsAtOldDefault("deck:qmclient-contributors-community", 1, 0);
		const bool TitleAtOldDefault = IsAtOldDefault("deck:qmclient-contributors-title", 1, 1);
		Candidate.MoveToTab("deck:qmclient-contributors-ddnet", "qmclient-contributors", 1, 0);
		Candidate.MoveToTab("deck:tclient-info-links", "qmclient-contributors", 1, 1);
		Candidate.MoveToTab("deck:tclient-info-files", "qmclient-contributors", 1, 2);
		Candidate.MoveToTab("deck:tclient-info-developers", "qmclient-contributors", 2, 0);
		if(CommunityAtOldDefault)
			Candidate.MoveToTab("deck:qmclient-contributors-community", "qmclient-contributors", 2, 2);
		if(TitleAtOldDefault)
			Candidate.MoveToTab("deck:qmclient-contributors-title", "qmclient-contributors", 1, 3);
		if(!PersistCandidate(Candidate, true))
		{
			m_SettingsCardOrderLoaded = true;
			return;
		}
		g_Config.m_QmCardLayoutVersion = 10;
	}
	if(g_Config.m_QmCardLayoutVersion < 11)
	{
		// 贡献者页拆出三个子页签 deck（credits-qmclient / credits-links / credits-other），
		// 配置文件卡并入常规页；「TClient 链接」卡并入开发人员卡后从注册表移除，
		// LoadMerged 会丢弃该 stable id，强制写回避免每次启动重复参与合并。
		qm_card_order::CModel Candidate;
		MakeCandidate(Candidate);
		Candidate.MoveToTab("deck:qmclient-contributors-community", "credits-qmclient", 1, 0);
		Candidate.MoveToTab("deck:qmclient-contributors-title", "credits-qmclient", 1, 1);
		Candidate.MoveToTab("deck:qmclient-contributors-sponsors", "credits-qmclient", 2, 0);
		Candidate.MoveToTab("deck:qmclient-contributors-ddnet", "credits-other", 1, 0);
		Candidate.MoveToTab("deck:tclient-info-developers", "credits-other", 2, 0);
		Candidate.MoveToTab("deck:tclient-info-files", "general", 2, 2);
		if(!PersistCandidate(Candidate, true))
		{
			m_SettingsCardOrderLoaded = true;
			return;
		}
		g_Config.m_QmCardLayoutVersion = 11;
	}
	if(g_Config.m_QmCardLayoutVersion < 12)
	{
		// 贡献者页砍掉「其他」子页签：DDNet/TClient 署名卡并入友链，友链卡改半宽
		// （列编码 0=Full 1=Left 2=Right，与 QmModuleColumnToInt 一致）。
		qm_card_order::CModel Candidate;
		MakeCandidate(Candidate);
		Candidate.MoveToTab("deck:credits-friend-links", "credits-links", 1, 0);
		Candidate.MoveToTab("deck:qmclient-contributors-ddnet", "credits-links", 2, 0);
		Candidate.MoveToTab("deck:tclient-info-developers", "credits-links", 1, 1);
		if(!PersistCandidate(Candidate, true))
		{
			m_SettingsCardOrderLoaded = true;
			return;
		}
		g_Config.m_QmCardLayoutVersion = 12;
	}
	if(g_Config.m_QmCardLayoutVersion < 14)
	{
		// 图像页分组调整：图标与界面动效两张卡从「显示选项」搬到「视觉效果」。
		// 已保存的卡片顺序里这两张仍记着旧 tab，顺序模型按 tab 投影，不搬过去
		// 它们会从两页同时消失（新页的 id 列表里没有它们旧的 tab）。
		qm_card_order::CModel Candidate;
		MakeCandidate(Candidate);
		const bool CandidateChanged = qm_card_registry::RepairLegacyGraphicsVisualCards(Candidate);
		if(!PersistCandidate(Candidate, CandidateChanged, true))
		{
			m_SettingsCardOrderLoaded = true;
			return;
		}
		g_Config.m_QmCardLayoutVersion = 14;
	}
	m_SettingsCardOrderLoaded = true;
}

bool CMenus::SaveSettingsCardOrderModel()
{
	if(!m_SettingsCardOrderLoaded || !m_SettingsCardOrderModel.IsDirty())
		return false;
	char aSerialized[sizeof(g_Config.m_QmGlobalCardOrder)];
	if(!m_SettingsCardOrderModel.Serialize(aSerialized, sizeof(aSerialized)))
		return false;
	str_copy(g_Config.m_QmGlobalCardOrder, aSerialized, sizeof(g_Config.m_QmGlobalCardOrder));
	m_SettingsCardOrderModel.ClearDirty();
	return true;
}

uint64_t CMenus::UiAnimNodeKey(const char *pScope, const uint64_t Id) const
{
	const uint64_t ScopeHash = static_cast<uint64_t>(str_quickhash(pScope));
	return BuildUiAnimNodeKey(ScopeHash, Id);
}

void CMenus::TriggerUiSwitchAnimation(const uint64_t NodeKey, const float DurationSec) const
{
	if(Ui()->RenderOnly())
		return;

	CUiV2AnimationRuntime &AnimRuntime = GameClient()->UiRuntimeV2()->AnimRuntime();
	BeginUiSwitchAnimation(AnimRuntime, NodeKey, DurationSec);
}

float CMenus::ReadUiSwitchAnimation(const uint64_t NodeKey) const
{
	// 只冻结测量趟与纯背景趟。声明式卡片的 DRAW 回放是最终出图趟（两 depth 相等），
	// 必须和输入趟读到同一过渡值；否则画面瞬切、而输入趟仍按过渡挂起指针。
	if(Ui()->AnimationsBlocked())
		return 0.0f;

	const CUiV2AnimationRuntime &AnimRuntime = GameClient()->UiRuntimeV2()->AnimRuntime();
	return std::clamp(AnimRuntime.GetValue(NodeKey, EUiAnimProperty::POS_X, 0.0f), 0.0f, 1.0f);
}

float CMenus::UiSwitchAnimationAlpha(const float Strength) const
{
	return Strength * MENU_SWITCH_ALPHA_MAX;
}

void CMenus::DrawUiSwitchTransitionOverlay(const CUIRect &Rect, const ColorRGBA Color) const
{
	CUiScopedGaussianBlurSuppression GaussianBlurSuppression(Ui());
	Rect.Draw(Color, IGraphics::CORNER_NONE, 0.0f);
}

float CMenus::ApplyUiSwitchOffset(CUIRect &View, const float Strength, const float Direction, const bool Vertical, const float RelativeOffset, const float MinOffset, const float MaxOffset) const
{
	if(Strength <= 0.0f || Direction == 0.0f)
		return 0.0f;

	const float AxisSize = Vertical ? View.h : View.w;
	const float Offset = Strength * std::clamp(AxisSize * RelativeOffset, MinOffset, MaxOffset) * Direction;
	if(Vertical)
		View.y += Offset;
	else
		View.x += Offset;
	return Offset;
}

float CMenus::ResolveMenuTabAnimationValue(const void *pButtonId, const bool Active, const float DurationSec) const
{
	const float Target = Active ? 1.0f : 0.0f;
	if(Ui()->AnimationsBlocked())
		return Target;

	static const uint64_t s_ScopeHash = static_cast<uint64_t>(str_quickhash("menu_tab_hover"));
	const uint64_t NodeKey = BuildUiAnimNodeKey(s_ScopeHash, reinterpret_cast<uint64_t>(pButtonId));
	CUiV2AnimationRuntime &AnimRuntime = GameClient()->UiRuntimeV2()->AnimRuntime();
	return std::clamp(ResolveUiAnimValue(AnimRuntime, NodeKey, EUiAnimProperty::SCALE, Target, DurationSec, EEasing::EASE_OUT), 0.0f, 1.0f);
}

ColorRGBA CMenus::MenuPanelColor(float AlphaScale) const
{
	const ColorRGBA Base = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmUiColor));
	return Base.WithAlpha(std::clamp((g_Config.m_QmUiOpacity / 100.0f) * AlphaScale, 0.0f, 1.0f));
}

ColorRGBA CMenus::MenuPanelElevatedColor(float AlphaScale) const
{
	const ColorRGBA Base = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmUiColor));
	return Base.WithAlpha(std::clamp((g_Config.m_QmUiOpacity / 100.0f) * AlphaScale, 0.0f, 1.0f));
}

int CMenus::MenuShellCorners() const
{
	return IGraphics::CORNER_ALL;
}

// 服务器列表面板底色：跟随设置页「界面表面」（qm_ui_color / qm_ui_opacity），
// 与主导航胶囊容器（MenuCapsuleSurfaceColor）同源。
ColorRGBA CMenus::QmMenuTabDefaultColor() const { return MenuTabDefaultColor(); }
ColorRGBA CMenus::QmMenuTabActiveColor() const { return MenuTabActiveColor(); }
ColorRGBA CMenus::QmMenuMenubarHoverColor() const { return MenuMenubarHoverColor(); }

ColorRGBA CMenus::BrowserPanelColor(float AlphaScale) const
{
	const ColorRGBA Base = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmUiColor));
	return Base.WithAlpha(std::clamp((g_Config.m_QmUiOpacity / 100.0f) * AlphaScale, 0.0f, 1.0f));
}

ColorRGBA CMenus::BrowserPanelElevatedColor(float AlphaScale) const
{
	const ColorRGBA Base = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmUiColor));
	return Base.WithAlpha(std::clamp((g_Config.m_QmUiOpacity / 100.0f) * AlphaScale, 0.0f, 1.0f));
}

ColorRGBA CMenus::SettingsTabbarColor(float AlphaScale) const
{
	const ColorRGBA Base = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmUiColor));
	return Base.WithAlpha(std::clamp((g_Config.m_QmUiOpacity / 100.0f) * AlphaScale, 0.0f, 1.0f));
}

int CMenus::DoButton_Toggle(const void *pId, int Checked, const CUIRect *pRect, bool Active, const unsigned Flags) const
{
	const int Clicked = Active ? Ui()->DoButtonLogic(pId, Checked, pRect, Flags) : 0;
	Ui()->DoConfigTooltip(pId, pRect, pId);
	ui_widget::DrawToggle(ui_widget::ControlContext(Ui()), pId, Checked != 0, *pRect, Active);
	return Clicked;
}

int CMenus::DoButton_Menu(CButtonContainer *pButtonContainer, const char *pText, int Checked, const CUIRect *pRect, const unsigned Flags, const char *pImageName, int Corners, float Rounding, float FontFactor, ColorRGBA Color, CUIElement *pTextUiElement, float TextFontSize, const CUIRect *pUnscaledRect, const ColorRGBA *pSurfaceColor)
{
	return DoButton_MenuInternal(pButtonContainer, pText, EQmIcon::COUNT, nullptr, Checked, pRect, Flags, pImageName, Corners, Rounding, FontFactor, Color, pTextUiElement, TextFontSize, nullptr, pUnscaledRect, pSurfaceColor);
}

int CMenus::DoButton_Menu_QmIcon(CButtonContainer *pButtonContainer, EQmIcon Icon, const char *pFallbackIcon, int Checked, const CUIRect *pRect, const unsigned Flags, const char *pImageName, int Corners, float Rounding, float FontFactor, ColorRGBA Color, CUIElement *pTextUiElement, float TextFontSize, std::optional<bool> HoveredOverride)
{
	const CUIRect ButtonRect = QmUiSquareIconButtonRect(*pRect);
	return DoButton_MenuInternal(pButtonContainer, nullptr, Icon, pFallbackIcon, Checked, &ButtonRect, Flags, pImageName, Corners, Rounding, FontFactor, Color, pTextUiElement, TextFontSize, nullptr, nullptr, nullptr, HoveredOverride);
}

int CMenus::DoButton_MenuInternal(CButtonContainer *pButtonContainer, const char *pText, EQmIcon Icon, const char *pFallbackIcon, int Checked, const CUIRect *pRect, const unsigned Flags, const char *pImageName, int Corners, float Rounding, float FontFactor, ColorRGBA Color, CUIElement *pTextUiElement, float TextFontSize, const IGraphics::CTextureHandle *pIconTexture, const CUIRect *pUnscaledRect, const ColorRGBA *pSurfaceColor, std::optional<bool> HoveredOverride)
{
	// 主菜单长帧定位：单个按钮耗时超过阈值时记录标签，区分字体/图集首次构建与常规绘制。
	CPerfTimer ButtonTimer(QmPerfEnabled());
	if(Icon != EQmIcon::COUNT && (pText == nullptr || pText[0] == '\0') && pImageName == nullptr && pIconTexture == nullptr)
		return ui_widget::DoIconButton(ui_widget::ControlContext(Ui()), pButtonContainer, Icon, pFallbackIcon, Checked, *pRect, Flags, Corners, true, std::nullopt, false, nullptr, nullptr, -1.0f, HoveredOverride);
	CUiScopedGaussianBlurSuppression GaussianBlurSuppression(Ui());
	CUIRect Text = *pRect;
	ui_widget::SButtonSurfaceOptions Options;
	Options.m_Role = Icon != EQmIcon::COUNT && pText == nullptr ? EUiButtonRole::ICON : EUiButtonRole::SECONDARY;
	Options.m_Enabled = Checked >= 0;
	Options.m_Selected = Checked > 0;
	Options.m_Corners = Corners;
	// 显示层统一「长条即胶囊」：宽明显大于高的按钮按半高取端头，与主菜单其它胶囊按钮同一曲线；
	// 贴图本身不动，只把落点往内收一点避开圆头。
	const bool CapsuleDisplay = pRect->w >= pRect->h * 1.8f;
	// Corners 保持调用点原值：这里是「四角全圆」的引擎路径，清成 NONE 会直接画成方块；
	// 端头形状靠半径表达，半径取半高即为胶囊。
	Options.m_Corners = Corners;
	Options.m_Radius = CapsuleDisplay ? pRect->h * 0.5f : Rounding;
	Options.m_AlignToPixel = pUnscaledRect == nullptr;
	// 个别调用点要换底色语义时显式覆盖；其余按钮继续吃 ResolveConfiguredControlSurface()。
	// 只在显式传入时生效，避免把整条共享按钮路径刷成同一个颜色。
	if(pSurfaceColor != nullptr)
		Options.m_Color = *pSurfaceColor;
	Color = ui_widget::DrawButtonSurface(ui_widget::ControlContext(Ui()), pButtonContainer, *pRect, Options);
	CUiScopedSurfaceText SurfaceText(TextRender(), Color);

	if(pImageName)
	{
		CUIRect Image;
		pRect->VSplitRight(pRect->h * 4.0f, &Text, &Image); // always correct ratio for image

		// render image
		// 胶囊端头是圆弧：贴图内收一档，避免直角压在圆角外侧。
		if(CapsuleDisplay)
		{
			const float ImageInset = Image.h * 0.12f;
			Image.x -= ImageInset * 1.5f;
			Image.y += ImageInset;
			Image.h -= ImageInset * 2.0f;
			Image.w -= ImageInset;
		}
		const CMenuImage *pImage = FindMenuImage(pImageName);
		if(pImage)
		{
			Graphics()->TextureSet(Ui()->HotItem() == pButtonContainer ? pImage->m_OrgTexture : pImage->m_GreyTexture);
			Graphics()->WrapClamp();
			Graphics()->QuadsBegin();
			Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
			IGraphics::CQuadItem QuadItem(Image.x, Image.y, Image.w, Image.h);
			Graphics()->QuadsDrawTL(&QuadItem, 1);
			Graphics()->QuadsEnd();
			Graphics()->WrapNormal();
		}
	}

	Text = MenuButtonTextRect(&Text, FontFactor, 0.0f);
	if(Icon != EQmIcon::COUNT || (pIconTexture != nullptr && pIconTexture->IsValid()))
	{
		const float ResolvedTextFontSize = TextFontSize > 0.0f ? std::min(TextFontSize, Text.h * CUi::ms_FontmodHeight) : Text.h * CUi::ms_FontmodHeight;
		if(pText != nullptr && pText[0] != '\0')
		{
			// 图标+文字组合：整组（图标+间距+文字）居中，图标紧贴文字左侧（与计划收集共用布局函数）。
			CUIRect IconRect;
			MenuButtonIconTextLayout(TextRender(), pRect, pText, FontFactor, 0.0f, TextFontSize, &IconRect, &Text);
			if(pIconTexture != nullptr && pIconTexture->IsValid())
			{
				// 站点图标纹理：等比铺满图标格，留少量内边距避免顶格。
				const float Inset = IconRect.h * 0.08f;
				IGraphics::CQuadItem QuadItem(IconRect.x + Inset, IconRect.y + Inset, IconRect.w - Inset * 2, IconRect.h - Inset * 2);
				Graphics()->TextureSet(*pIconTexture);
				Graphics()->WrapClamp();
				Graphics()->QuadsBegin();
				Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
				Graphics()->QuadsDrawTL(&QuadItem, 1);
				Graphics()->QuadsEnd();
				Graphics()->WrapNormal();
			}
			else
			{
				Ui()->DoLabel_QmIcon(&IconRect, Icon, pFallbackIcon, ResolvedTextFontSize, TEXTALIGN_MC);
			}
			if(pTextUiElement != nullptr)
			{
				DoSettingsLabelStreamed(*pTextUiElement, &Text, pText, ResolvedTextFontSize, TEXTALIGN_MC, MenuButtonLabelProps(Text));
			}
			else
				Ui()->DoLabel(&Text, pText, ResolvedTextFontSize, TEXTALIGN_MC, MenuButtonLabelProps(Text));
		}
		else
		{
			Ui()->DoLabel_QmIcon(&Text, Icon, pFallbackIcon, ResolvedTextFontSize, TEXTALIGN_MC);
		}
	}
	else if(pText != nullptr && pText[0] != '\0')
	{
		const float ResolvedTextFontSize = TextFontSize > 0.0f ? std::min(TextFontSize, Text.h * CUi::ms_FontmodHeight) : Text.h * CUi::ms_FontmodHeight;
		if(pUnscaledRect != nullptr && pTextUiElement != nullptr)
		{
			CUIRect BaseText = *pUnscaledRect;
			if(pImageName != nullptr)
				BaseText.VSplitRight(BaseText.h * 4.0f, &BaseText, nullptr);
			BaseText = MenuButtonTextRect(&BaseText, FontFactor, 0.0f);
			const float BaseFontSize = TextFontSize > 0.0f ? std::min(TextFontSize, BaseText.h * CUi::ms_FontmodHeight) : BaseText.h * CUi::ms_FontmodHeight;
			DrawUiScaledLabel(*Ui(), *pTextUiElement->Rect(0), BaseText, Text, pText, BaseFontSize, pRect->h / pUnscaledRect->h);
		}
		else if(pTextUiElement != nullptr)
		{
			DoSettingsLabelStreamed(*pTextUiElement, &Text, pText, ResolvedTextFontSize, TEXTALIGN_MC, MenuButtonLabelProps(Text));
		}
		else
			Ui()->DoLabel(&Text, pText, ResolvedTextFontSize, TEXTALIGN_MC, MenuButtonLabelProps(Text));
	}

	const int Result = Ui()->DoButtonLogic(pButtonContainer, Checked, pRect, Flags);
	const double ButtonMs = ButtonTimer.ElapsedMs();
	if(ButtonMs >= 4.0)
	{
		char aPayload[320];
		str_format(aPayload, sizeof(aPayload), "event=slow_menu_button duration_ms=%.3f label=%s image=%s",
			ButtonMs, pText != nullptr ? pText : "", pImageName != nullptr ? pImageName : "");
		QmPerfLogPayload("perf/menu", aPayload, Client());
	}
	return Result;
}

int CMenus::DoButton_MenuTab(CButtonContainer *pButtonContainer, const char *pText, int Checked, const CUIRect *pRect, int Corners, SUIAnimator *pAnimator, const ColorRGBA *pDefaultColor, const ColorRGBA *pActiveColor, const ColorRGBA *pHoverColor, float EdgeRounding, const CCommunityIcon *pCommunityIcon, CUIElement *pTextUiElement, float FontSize, bool CapsuleTab)
{
	return DoButton_MenuTabInternal(pButtonContainer, pText, EQmIcon::COUNT, nullptr, Checked, pRect, Corners, pAnimator, pDefaultColor, pActiveColor, pHoverColor, EdgeRounding, pCommunityIcon, pTextUiElement, FontSize, CapsuleTab);
}

int CMenus::DoButton_MenuTab_QmIcon(CButtonContainer *pButtonContainer, EQmIcon Icon, const char *pFallbackIcon, int Checked, const CUIRect *pRect, int Corners, SUIAnimator *pAnimator, const ColorRGBA *pDefaultColor, const ColorRGBA *pActiveColor, const ColorRGBA *pHoverColor, float EdgeRounding, const CCommunityIcon *pCommunityIcon, CUIElement *pTextUiElement, float FontSize, bool CapsuleTab)
{
	return DoButton_MenuTabInternal(pButtonContainer, nullptr, Icon, pFallbackIcon, Checked, pRect, Corners, pAnimator, pDefaultColor, pActiveColor, pHoverColor, EdgeRounding, pCommunityIcon, pTextUiElement, FontSize, CapsuleTab);
}

int CMenus::DoButton_MenuTabInternal(CButtonContainer *pButtonContainer, const char *pText, EQmIcon Icon, const char *pFallbackIcon, int Checked, const CUIRect *pRect, int Corners, SUIAnimator *pAnimator, const ColorRGBA *pDefaultColor, const ColorRGBA *pActiveColor, const ColorRGBA *pHoverColor, float EdgeRounding, const CCommunityIcon *pCommunityIcon, CUIElement *pTextUiElement, float FontSize, bool CapsuleTab)
{
	CUiScopedGaussianBlurSuppression GaussianBlurSuppression(Ui());
	const bool MouseInside = Ui()->HotItem() == pButtonContainer;
	CUIRect AnimatedLabelRect = *pRect;
	const bool TabActive = MouseInside;
	const float AnimValue = ResolveMenuTabAnimationValue(pButtonContainer, TabActive, MENU_TAB_HOVER_DURATION);

	float XOffset = MENU_TAB_DEFAULT_X_OFFSET;
	float YOffset = MENU_TAB_DEFAULT_Y_OFFSET;
	float WOffset = MENU_TAB_DEFAULT_W_OFFSET;
	float HOffset = MENU_TAB_DEFAULT_H_OFFSET;
	bool RepositionLabel = false;
	bool ScaleLabel = false;
	if(pAnimator != nullptr)
	{
		XOffset = pAnimator->m_XOffset;
		YOffset = pAnimator->m_YOffset;
		WOffset = pAnimator->m_WOffset;
		HOffset = pAnimator->m_HOffset;
		RepositionLabel = pAnimator->m_RepositionLabel;
		ScaleLabel = pAnimator->m_ScaleLabel;
	}
	AnimatedLabelRect.w += AnimValue * WOffset;
	AnimatedLabelRect.h += AnimValue * HOffset;
	AnimatedLabelRect.x += AnimValue * XOffset;
	AnimatedLabelRect.y += AnimValue * YOffset;

	if(CapsuleTab)
	{
		// 胶囊 Tab 的激活外观由滑块胶囊承担，Tab 自己不再画分块底色，只保留 hover 反馈。
		// hover 胶囊与激活滑块同几何（同一内缩），不能比滑块大出一圈。
		if(AnimValue > MENU_TAB_ANIM_EPSILON)
		{
			ColorRGBA HoverColor = MenuCapsuleTabHoverColor();
			HoverColor.a *= AnimValue;
			CUIRect HoverRect;
			pRect->Margin(ui_widget::CAPSULE_TAB_INDICATOR_INSET, &HoverRect);
			DrawRoundedSurface(Ui(), HoverRect, Ui()->ScaleControlAlpha(HoverColor), ColorRGBA(), ui_token::radius::PILL, 0.0f, Corners);
		}
	}
	else if(Checked)
	{
		ColorRGBA ColorMenuTab = ms_ColorTabbarActive;
		if(pActiveColor)
			ColorMenuTab = *pActiveColor;
		else
			ColorMenuTab = ResolveConfiguredAccentColor().WithAlpha(0.42f);

		DrawRoundedSurface(Ui(), *pRect, ColorMenuTab, ColorRGBA(), EdgeRounding, 0.0f, Corners);
	}
	else
	{
		if(AnimValue > MENU_TAB_ANIM_EPSILON)
		{
			ColorRGBA HoverColorMenuTab = ms_ColorTabbarHover;
			if(pHoverColor)
				HoverColorMenuTab = *pHoverColor;
			else
				HoverColorMenuTab = ResolveConfiguredAccentColor().WithAlpha(0.20f);

			const ColorRGBA IdleColor = pDefaultColor != nullptr ? *pDefaultColor : ms_ColorTabbarInactive;
			const ColorRGBA AnimatedColor(
				mix(IdleColor.r, HoverColorMenuTab.r, AnimValue),
				mix(IdleColor.g, HoverColorMenuTab.g, AnimValue),
				mix(IdleColor.b, HoverColorMenuTab.b, AnimValue),
				mix(IdleColor.a, HoverColorMenuTab.a, AnimValue));
			DrawRoundedSurface(Ui(), *pRect, AnimatedColor, ColorRGBA(), EdgeRounding, 0.0f, Corners);
		}
		else
		{
			ColorRGBA ColorMenuTab = ms_ColorTabbarInactive;
			if(pDefaultColor)
				ColorMenuTab = *pDefaultColor;

			DrawRoundedSurface(Ui(), *pRect, ColorMenuTab, ColorRGBA(), EdgeRounding, 0.0f, Corners);
		}
	}

	// 按压反馈复用普通按钮的公共表面策略，覆盖已选中的胶囊滑块。
	if(Ui()->Enabled() && !Ui()->RenderOnly() && Ui()->MouseHovered(pRect) && Ui()->CheckActiveItem(pButtonContainer) && Ui()->MouseButton(0))
	{
		CUIRect FeedbackRect = *pRect;
		if(CapsuleTab)
			pRect->Margin(ui_widget::CAPSULE_TAB_INDICATOR_INSET, &FeedbackRect);
		const ColorRGBA Surface = CapsuleTab && Checked ? MenuTabActiveColor() : MenuTabDefaultColor();
		DrawRoundedSurface(Ui(), FeedbackRect, ResolveUiIconButtonFeedback(CompositeUiSurface(Surface), true, true, true), ColorRGBA(), CapsuleTab ? ui_token::radius::PILL : EdgeRounding, 0.0f, Corners);
	}

	if(pAnimator != nullptr)
	{
		if(RepositionLabel)
		{
			AnimatedLabelRect.x += AnimatedLabelRect.w - pRect->w + AnimatedLabelRect.x - pRect->x;
			AnimatedLabelRect.y += AnimatedLabelRect.h - pRect->h + AnimatedLabelRect.y - pRect->y;
		}

		if(!ScaleLabel)
		{
			AnimatedLabelRect.w = pRect->w;
			AnimatedLabelRect.h = pRect->h;
		}
	}

	// Keep tab contents clipped horizontally to the original button rect.
	// Extend clipping vertically to include the animated rect so "float up"
	// animations don't cut off icon/text.
	CUIRect ContentClip = *pRect;
	const float ClipTop = minimum(pRect->y, AnimatedLabelRect.y);
	const float ClipBottom = maximum(pRect->y + pRect->h, AnimatedLabelRect.y + AnimatedLabelRect.h);
	ContentClip.y = ClipTop;
	ContentClip.h = ClipBottom - ClipTop;
	Ui()->ClipEnable(&ContentClip);

	const ColorRGBA PreviousLabelColor = TextRender()->GetTextColor();
	if(CapsuleTab)
		TextRender()->TextColor(Ui()->ScaleControlAlpha(Checked ? MenuCapsuleTabActiveLabelColor() : MenuCapsuleTabInactiveLabelColor()));

	if(pCommunityIcon)
	{
		CUIRect CommunityIcon;
		CUIRect StaticIconRect = *pRect;
		StaticIconRect.Margin(2.0f, &CommunityIcon);
		m_CommunityIcons.Render(pCommunityIcon, CommunityIcon, true);
	}
	else
	{
		CUIRect Label;
		AnimatedLabelRect.HMargin(2.0f, &Label);
		const bool FixedFontSize = FontSize > 0.0f;
		FontSize = FixedFontSize ? FontSize : Label.h * CUi::ms_FontmodHeight;
		SLabelProperties Props;
		if(FixedFontSize)
		{
			Props.m_MaxWidth = Label.w;
			Props.m_MinimumFontSize = FontSize;
			Props.m_EllipsisAtEnd = true;
		}
		if(Icon != EQmIcon::COUNT)
			Ui()->DoLabel_QmIcon(&Label, Icon, pFallbackIcon, FontSize, TEXTALIGN_MC, Props);
		else if(pText != nullptr && pTextUiElement != nullptr && pTextUiElement->AreRectsInit())
			Ui()->DoLabelStreamed(*pTextUiElement->Rect(0), &Label, pText, FontSize, TEXTALIGN_MC, Props);
		else if(pText != nullptr)
			Ui()->DoLabel(&Label, pText, FontSize, TEXTALIGN_MC, Props);
	}

	if(CapsuleTab)
		TextRender()->TextColor(PreviousLabelColor);
	Ui()->ClipDisable();

	return Ui()->DoButtonLogic(pButtonContainer, Checked, pRect, BUTTONFLAG_LEFT);
}

void CMenus::InitSettingsTabLabelCache()
{
	if(m_SettingsTabLabelElementsInit)
		return;

	for(CUIElement &LabelElement : m_aSettingsTabLabelElements)
		LabelElement.Init(Ui(), 1);
	m_SettingsTabLabelElementsInit = true;
}

void CMenus::UpdateSettingsTabLabels()
{
	const bool Sixup = Client()->IsSixup();
	const bool SixupChanged = !m_SettingsTabLabelsInit || m_SettingsTabSixup != Sixup;
	m_SettingsTabSixup = Sixup;
	m_SettingsTabLabelsInit = true;

	// 页签文字缓存自有副本，语言文件重载不会留下指向旧堆的指针；
	// 六人模式会改变 Tee 页签的取词 key，因此变化时需要强制刷新。
	const bool Refreshed = m_SettingsTabLabels.Refresh(g_Config.m_ClLanguagefile,
		{
			Localizable("Language"),
			Localizable("General"),
			Localizable("Player"),
			Sixup ? Localizable("Tee 0.7") : Localizable("Tee"),
			Localizable("Appearance"),
			Localizable("Controls"),
			Localizable("Graphics"),
			Localizable("Sound"),
			Localizable("DDNet"),
			Localizable("Assets"),
			Localizable("TClient"),
			Localizable("QmClient"),
			Localizable("Search"),
			Localizable("Profiles"),
			Localizable("Configs"),
			Localizable("Contributors"),
		},
		SixupChanged);
	if(!Refreshed)
		return;

	if(m_SettingsTabLabelElementsInit)
	{
		for(CUIElement &LabelElement : m_aSettingsTabLabelElements)
			Ui()->ResetUIElement(LabelElement);
	}
}

void CMenus::PrepareSettingsTabLabelCache(float MainViewWidth, float TabBarWidthOverride)
{
	InitSettingsTabLabelCache();
	UpdateSettingsTabLabels();

	const float TabBarWidth = TabBarWidthOverride > 0.0f ? TabBarWidthOverride : std::clamp(MainViewWidth * 0.14f, 108.0f, 120.0f);
	CUIRect Button;
	Button.x = 0.0f;
	Button.y = 0.0f;
	Button.w = TabBarWidth;
	Button.h = ui_token::settings::TAB_HEIGHT;

	CUIRect Label;
	Button.HMargin(2.0f, &Label);
	const float FontSize = ui_token::settings::TAB_FONT_SIZE;

	for(int i = 0; i < SETTINGS_LENGTH; i++)
	{
		if(!SettingsPageVisibleInRightTabBar(i))
			continue;

		CUIElement::SUIElementRect &RectEl = *m_aSettingsTabLabelElements[i].Rect(0);
		const char *pText = m_SettingsTabLabels.Get(i);
		const bool ColorChanged = RectEl.m_TextColor != TextRender()->GetTextColor() || RectEl.m_TextOutlineColor != TextRender()->GetTextOutlineColor();
		const bool TextChanged = str_comp(RectEl.m_Text.c_str(), pText) != 0;
		const bool SizeChanged = RectEl.m_Width != Label.w || RectEl.m_Height != Label.h;
		if(RectEl.m_UITextContainer.Valid() && !ColorChanged && !TextChanged && !SizeChanged)
			continue;

		if(!SettingsWarmupConsumeBudget(m_SettingsFrameBudget, ESettingsWarmupCost::TEXT_CONTAINER))
			return;
		TextRender()->DeleteTextContainer(RectEl.m_UITextContainer);
		RectEl.m_X = Label.x;
		RectEl.m_Y = Label.y;
		RectEl.m_Width = Label.w;
		RectEl.m_Height = Label.h;
		RectEl.m_Text = pText;
		RectEl.m_ReadCursorGlyphCount = -1;

		CUIRect TmpRect;
		TmpRect.x = 0.0f;
		TmpRect.y = 0.0f;
		TmpRect.w = Label.w;
		TmpRect.h = Label.h;
		Ui()->DoLabel(RectEl, &TmpRect, pText, FontSize, TEXTALIGN_TL);
	}
}

int CMenus::DoButton_GridHeader(const void *pId, const char *pText, int Checked, const CUIRect *pRect, bool Descending, int Align, const SLabelProperties &Props) const
{
	CUiScopedGaussianBlurSuppression GaussianBlurSuppression(Ui());
	const float SortedAlpha = std::clamp(0.34f + g_Config.m_QmUiOpacity / 100.0f * 0.6f, 0.0f, 0.55f);
	const float Radius = ui_token::radius::SMALL_MENU;
	if(Checked == 2)
		DrawRoundedSurface(Ui(), *pRect, ColorRGBA(1, 0.98f, 0.5f, SortedAlpha), ColorRGBA(), Radius, 0.0f, IGraphics::CORNER_T);
	else if(Checked)
		DrawRoundedSurface(Ui(), *pRect, ColorRGBA(1, 1, 1, SortedAlpha), ColorRGBA(), Radius, 0.0f, IGraphics::CORNER_T);

	CUIRect Temp;
	pRect->VMargin(5.0f, &Temp);
	SLabelProperties HeaderProps = Props;
	if(HeaderProps.m_MaxWidth >= 0.0f)
		HeaderProps.m_MaxWidth = std::min(HeaderProps.m_MaxWidth, std::max(0.0f, Temp.w));
	CUIRect Arrow;
	if(Checked && Temp.w > Temp.h)
	{
		Temp.VSplitRight(Temp.h, &Temp, &Arrow);
		// 箭头方向跟随真实排序方向。Checked 只表示该列正在排序（2 是组合排序的
		// 黄色高亮），不能再把 Checked == 2 当成降序。
		Ui()->DoLabel_QmIcon(&Arrow, Descending ? EQmIcon::CHEVRON_DOWN : EQmIcon::CHEVRON_UP,
			Descending ? FONT_ICON_CHEVRON_DOWN : FONT_ICON_CHEVRON_UP, Temp.h * 0.62f, TEXTALIGN_MC, HeaderProps);
		// 文字区被箭头切掉后重新收敛最大宽度，避免标签画到箭头上。
		if(HeaderProps.m_MaxWidth >= 0.0f)
			HeaderProps.m_MaxWidth = std::min(HeaderProps.m_MaxWidth, std::max(0.0f, Temp.w));
	}
	// 文字引擎把零行宽视作不限制宽度，空的表头文字区直接跳过绘制。
	if(HeaderProps.m_MaxWidth != 0.0f)
		Ui()->DoLabel(&Temp, pText, ui_token::font::SMALL, Align, HeaderProps);
	return Ui()->DoButtonLogic(pId, Checked, pRect, BUTTONFLAG_LEFT);
}

int CMenus::DoButton_Favorite(const void *pButtonId, const void *pParentId, bool Checked, const CUIRect *pRect, float IconFontSize) const
{
	CUiScopedGaussianBlurSuppression GaussianBlurSuppression(Ui());
	const bool ShouldShow = Checked || (pParentId != nullptr && Ui()->HotItem() == pParentId) || Ui()->HotItem() == pButtonId;
	static const uint64_t s_VisibilityScopeHash = static_cast<uint64_t>(str_quickhash("menu_favorite_visibility"));
	static const uint64_t s_HoverScopeHash = static_cast<uint64_t>(str_quickhash("menu_favorite_hover"));
	const uint64_t VisibilityNodeKey = BuildUiAnimNodeKey(s_VisibilityScopeHash, reinterpret_cast<uint64_t>(pButtonId));
	CUiV2AnimationRuntime &AnimRuntime = GameClient()->UiRuntimeV2()->AnimRuntime();
	CUiV2Tree &Tree = GameClient()->UiRuntimeV2()->Tree();
	SUiAnimTransition VisibilityTransition;
	VisibilityTransition.m_DurationSec = 0.12f;
	VisibilityTransition.m_Easing = EEasing::EASE_OUT;
	const SUiPresenceResult Visibility = Tree.ResolvePresence(AnimRuntime, VisibilityNodeKey, ShouldShow, VisibilityTransition);
	const float ShowAlpha = std::clamp(Visibility.m_Alpha, 0.0f, 1.0f);
	if(Visibility.m_Render && ShowAlpha > MENU_TAB_ANIM_EPSILON)
	{
		const uint64_t HoverNodeKey = BuildUiAnimNodeKey(s_HoverScopeHash, reinterpret_cast<uint64_t>(pButtonId));
		const float HoverStrength = std::clamp(ResolveUiAnimValue(AnimRuntime, HoverNodeKey, EUiAnimProperty::SCALE, Ui()->HotItem() == pButtonId ? 1.0f : 0.0f, 0.10f, EEasing::EASE_OUT), 0.0f, 1.0f);
		TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
		TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT | ETextRenderFlags::TEXT_RENDER_FLAG_NO_OVERSIZE);
		const float BaseAlpha = std::clamp((Checked ? 0.8f : 0.65f) + 0.2f * HoverStrength, 0.0f, 1.0f);
		TextRender()->TextColor(Checked ? ColorRGBA(1.0f, 0.85f, 0.3f, BaseAlpha * ShowAlpha) : ColorRGBA(0.5f, 0.5f, 0.5f, BaseAlpha * ShowAlpha));
		SLabelProperties Props;
		Props.m_MaxWidth = pRect->w;
		// 收藏开关靠字形本身区分状态：未收藏空心中性星标，已收藏实心收藏色星标。
		// 全局「实心收藏图标」只决定收藏徽标外观，沿用到开关上会让悬停预览与已收藏同形。
		const CQmIconSemanticColorScope FavoriteIconColorScope(!Checked);
		const CQmFavoriteStarFillScope FavoriteStarFillScope(Checked);
		// IconFontSize 是 em 字号（与并排动作图标同一口径），盒边长按 ICON_INK_RATIO 反推；
		// 不传时沿用历史盒径 12，服务器列表等既有调用点的观感不变。
		const float StarBox = IconFontSize > 0.0f ? ui_token::control::IconBox(IconFontSize) : 12.0f;
		Ui()->DoLabel_QmIcon(pRect, EQmIcon::STAR, FONT_ICON_STAR, StarBox + HoverStrength, TEXTALIGN_MC, Props);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
		TextRender()->SetRenderFlags(0);
		TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
	}
	return Ui()->DoButtonLogic(pButtonId, 0, pRect, BUTTONFLAG_LEFT);
}

int CMenus::DoButton_FriendHeart(const void *pButtonId, const bool ParentHovered, const bool Checked, const CUIRect *pDrawRect, const CUIRect *pHitRect, const float IconBoxSize) const
{
	CUiScopedGaussianBlurSuppression GaussianBlurSuppression(Ui());
	// 和社区收藏星同一套显隐：默认隐藏，父行悬浮或按钮被按住时淡入；好友不常驻。
	const bool ShouldShow = ParentHovered || Ui()->HotItem() == pButtonId || Ui()->CheckActiveItem(pButtonId);
	static const uint64_t s_VisibilityScopeHash = static_cast<uint64_t>(str_quickhash("menu_friend_heart_visibility"));
	static const uint64_t s_HoverScopeHash = static_cast<uint64_t>(str_quickhash("menu_friend_heart_hover"));
	const uint64_t VisibilityNodeKey = BuildUiAnimNodeKey(s_VisibilityScopeHash, reinterpret_cast<uint64_t>(pButtonId));
	CUiV2AnimationRuntime &AnimRuntime = GameClient()->UiRuntimeV2()->AnimRuntime();
	CUiV2Tree &Tree = GameClient()->UiRuntimeV2()->Tree();
	SUiAnimTransition VisibilityTransition;
	VisibilityTransition.m_DurationSec = 0.12f;
	VisibilityTransition.m_Easing = EEasing::EASE_OUT;
	const SUiPresenceResult Visibility = Tree.ResolvePresence(AnimRuntime, VisibilityNodeKey, ShouldShow, VisibilityTransition);
	const float ShowAlpha = std::clamp(Visibility.m_Alpha, 0.0f, 1.0f);
	if(Visibility.m_Render && ShowAlpha > MENU_TAB_ANIM_EPSILON)
	{
		const uint64_t HoverNodeKey = BuildUiAnimNodeKey(s_HoverScopeHash, reinterpret_cast<uint64_t>(pButtonId));
		const float HoverStrength = std::clamp(ResolveUiAnimValue(AnimRuntime, HoverNodeKey, EUiAnimProperty::SCALE, Ui()->HotItem() == pButtonId ? 1.0f : 0.0f, 0.10f, EEasing::EASE_OUT), 0.0f, 1.0f);
		const float BaseAlpha = std::clamp((Checked ? 0.9f : 0.62f) + 0.2f * HoverStrength, 0.0f, 1.0f);
		const ColorRGBA FriendColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmUiFriendIconColor));
		const ColorRGBA Color = Checked ? FriendColor.WithAlpha(BaseAlpha * ShowAlpha) : ColorRGBA(0.55f, 0.55f, 0.55f, BaseAlpha * ShowAlpha);
		TextRender()->TextColor(Color);
		// 好友实心、非好友空心；该开关的状态由当前关系决定，不沿用全局徽标实心偏好。
		const CQmFriendHeartFillScope FavoriteFillScope(Checked);
		Ui()->DoLabel_QmIcon(pDrawRect, EQmIcon::HEART, FONT_ICON_HEART, IconBoxSize + HoverStrength, TEXTALIGN_MC);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
	}
	return Ui()->DoButtonLogic(pButtonId, 0, pHitRect != nullptr ? pHitRect : pDrawRect, BUTTONFLAG_LEFT);
}

int CMenus::DoButton_CheckBox_Common(const void *pId, const char *pText, const char *pBoxText, const CUIRect *pRect, const unsigned Flags, const bool ProcessInput)
{
	return DoButton_CheckBox_Common_WithLabelElement(pId, pText, pBoxText, pRect, Flags, nullptr, ProcessInput);
}

void CMenus::SplitSettingsScrollbarRects(const CUIRect &Rect, unsigned Flags, CUIRect *pLabelRect, CUIRect *pValueRect, CUIRect *pScrollBarRect) const
{
	const bool MultiLine = Flags & CUi::SCROLLBAR_OPTION_MULTILINE;
	CUIRect Label, ValueText, ScrollBar;
	if(MultiLine)
	{
		Rect.HSplitMid(&Label, &ScrollBar);
		ValueText = Label;
		if(pValueRect != nullptr || pLabelRect != nullptr)
			Label.VSplitLeft(Label.w * 0.68f, &Label, &ValueText);
	}
	else
	{
		const float ValueWidth = std::clamp(Rect.w * 0.12f, 42.0f, 68.0f);
		const float LabelWidth = std::clamp(Rect.w * 0.25f, 108.0f, 180.0f);
		CUIRect Controls;
		Rect.VSplitLeft(LabelWidth, &Label, &Controls);
		Controls.VSplitRight(ValueWidth, &ScrollBar, &ValueText);
		ScrollBar.VMargin(minimum(10.0f, Rect.w * 0.025f), &ScrollBar);
	}

	if(pLabelRect != nullptr)
		*pLabelRect = Label;
	if(pValueRect != nullptr)
		*pValueRect = ValueText;
	if(pScrollBarRect != nullptr)
		*pScrollBarRect = ScrollBar;
}

int CMenus::DoButton_CheckBox_Common_WithLabelElement(const void *pId, const char *pText, const char *pBoxText, const CUIRect *pRect, const unsigned Flags, CUIElement *pLabelElement, const bool ProcessInput, const float LabelFontSize, const bool MarkedControl, const void *pConfigValue)
{
	pConfigValue = pConfigValue != nullptr ? pConfigValue : pId;
	if(!IsSettingsPageActive())
		Ui()->DoConfigTooltip(pId, pRect, pConfigValue);
	const bool HasLabel = pText != nullptr && pText[0] != '\0';
	const bool HasCustomGlyph = MarkedControl || (pBoxText[0] != '\0' && pBoxText[0] != 'X');
	const int Clicked = ProcessInput ? Ui()->DoButtonLogic(pId, 0, pRect, Flags) : 0;
	const IUiContext Context = ui_widget::ControlContext(Ui());
	// 标签字号就是这一行控件的正文字号：开关轨道宽与标签间距都按它取，
	// 与文字实际绘制用同一个值，窄窗口下不会出现开关比文字缩得慢。
	const float FontSize = LabelFontSize > 0.0f ? LabelFontSize : std::min(ui_token::font::BODY, pRect->h * CUi::ms_FontmodHeight);
	CUIRect Label, Control;
	if(HasCustomGlyph)
	{
		pRect->VSplitLeft(std::min(pRect->h, pRect->w), &Control, &Label);
		Control.Margin(std::min(2.0f, std::min(Control.w, Control.h) * 0.25f), &Control);
		Label.VSplitLeft(std::min(5.0f, Label.w), nullptr, &Label);
		ui_widget::DrawMarkedControl(Context, pId, pBoxText, Control, pRect);
	}
	else
	{
		const auto Layout = ui_widget::ResolveBooleanControlLayout(*pRect, HasLabel, FontSize);
		Label = Layout.m_LabelRect;
		Control = Layout.m_ControlRect;
		ui_widget::DrawToggle(Context, pId, pBoxText[0] == 'X', Control, true, ProcessInput, pRect);
	}
	if(!m_MenuTextPlanCollecting)
		GameClient()->m_Tooltips.DoSettingsToolTipForConfig(pId, pRect, pConfigValue, &Label, nullptr, HasCustomGlyph ? nullptr : pText);
	if(HasLabel)
	{
		SLabelProperties Props;
		Props.m_MaxWidth = Label.w;
		Props.m_MinimumFontSize = FontSize;
		Props.m_EllipsisAtEnd = true;
		if(pLabelElement != nullptr)
			DoSettingsLabelStreamed(*pLabelElement, &Label, pText, FontSize, TEXTALIGN_ML, Props);
		else
			Ui()->DoLabel(&Label, pText, FontSize, TEXTALIGN_ML, Props);
	}
	return Clicked;
}

int CMenus::DoSettingsButton_CheckBox(int Page, int Tab, const void *pId, const char *pTextId, const char *pText, int Checked, const CUIRect *pRect)
{
	return DoSettingsButton_CheckBox(Page, Tab, -1, pId, pTextId, pText, Checked, pRect);
}

int CMenus::DoSettingsButton_CheckBox(int Page, int Tab, int Subtab, const void *pId, const char *pTextId, const char *pText, int Checked, const CUIRect *pRect)
{
	SLabelProperties Props;
	return DoSettingsButton_CheckBox(Page, Tab, Subtab, pId, pTextId, pText, Checked, pRect, Props);
}

int CMenus::DoSettingsButton_CheckBox(int Page, int Tab, int Subtab, const void *pId, const char *pTextId, const char *pText, int Checked, const CUIRect *pRect, const SLabelProperties &LabelProps)
{
	return DoSettingsButton_CheckBox(Page, Tab, Subtab, pId, pTextId, pText, Checked, pRect, LabelProps, true);
}

int CMenus::DoSettingsButton_CheckBox(int Page, int Tab, int Subtab, const void *pId, const char *pTextId, const char *pText, int Checked, const CUIRect *pRect, const SLabelProperties &LabelProps, const bool ProcessInput, const float RequestedFontSize, const bool AllowHintSplit, const void *pConfigValue)
{
	pConfigValue = pConfigValue != nullptr ? pConfigValue : pId;
	const float BodySize = RequestedFontSize > 0.0f ? RequestedFontSize : CurrentSettingsContentMetrics().m_BodySize;
	if(pTextId == nullptr)
	{
		const qm_settings_highlight::CScopedLabelColor LabelColor(TextRender(), !m_MenuTextPlanCollecting && qm_settings_reveal::OnRow(nullptr, pText, *pRect));
		return DoButton_CheckBox_Common_WithLabelElement(pId, pText, Checked ? "X" : "", pRect, BUTTONFLAG_LEFT, nullptr, ProcessInput, BodySize, false, pConfigValue);
	}
	const auto Layout = ui_widget::ResolveBooleanControlLayout(*pRect, pText != nullptr && pText[0] != '\0', BodySize);
	const CUIRect &Label = Layout.m_LabelRect;
	const CUIRect &ToggleRect = Layout.m_ControlRect;
	SLabelProperties Props = LabelProps;
	Props.m_MaxWidth = Label.w;
	// 这里的 true 是「允许命中高亮」：合并后高亮由 CScopedLabelColor 染色承担，
	// 不再有底色块可关；传 false 会让搜索命中的复选框行整行都不高亮。
	const char *pLabel = DoSettingsMenuLabel(Page, Tab, Subtab, pTextId, &Label, pText, BodySize, TEXTALIGN_ML, Props, -1, true, AllowHintSplit && ProcessInput, ProcessInput);
	if(!m_MenuTextPlanCollecting)
	{
		if(IsSettingsPageActive())
			GameClient()->m_Tooltips.DoSettingsToolTipForConfig(pId, pRect, pConfigValue, &Label, nullptr, pLabel);
		else
			Ui()->DoConfigTooltip(pId, pRect, pConfigValue);
	}
	if(m_MenuTextPlanCollecting)
		return 0;

	IUiContext Context = SettingsUiContext("settings-switch", CurrentSettingsContentMetrics().m_UiScale);
	bool ToggleValue = Checked != 0;
	const bool Changed = ui_widget::ToggleInput(Context, pId, &ToggleValue, ToggleRect, *pRect, ProcessInput).m_Changed;
	ui_widget::DrawToggle(Context, pId, ToggleValue, ToggleRect, true, ProcessInput, pRect);
	return Changed ? 1 : 0;
}

int CMenus::DoSettingsButton_CheckBoxAutoVMarginAndSet(int Page, int Tab, const void *pId, const char *pTextId, const char *pText, int *pValue, CUIRect *pRect, float RowHeight, float RowSpacing, float BodySize)
{
	CUIRect CheckBoxRect;
	pRect->HSplitTop(RowHeight, &CheckBoxRect, pRect);
	if(RowSpacing > 0.0f)
		pRect->HSplitTop(RowSpacing, nullptr, pRect);

	SLabelProperties LabelProps;
	LabelProps.m_DisallowNewline = true;
	LabelProps.m_StopAtEnd = true;
	LabelProps.m_MinimumFontSize = 6.0f;
	// 被禅模式/Gores 临时接管的配置项：灰化、拒绝点击并提示接管来源。
	const char *pOverrideTooltip = TemporaryOverrideTooltip(pValue);
	if(pOverrideTooltip != nullptr)
	{
		LabelProps.SetColor(ui_token::color::TEXT_DISABLED);
		// 灰化行用 ProcessInput=false 绘制，自己不会占 hover，而 CTooltips 只在
		// Ui()->HotItem() 等于登记 id 时才激活提示；这里补一次只读的按钮逻辑占住 hover
		// （返回值丢弃，不写任何值），提示才会跟着鼠标出现。
		if(!m_MenuTextPlanCollecting)
		{
			Ui()->DoButtonLogic(pId, 0, &CheckBoxRect, BUTTONFLAG_NONE);
			GameClient()->m_Tooltips.DoToolTip(pId, &CheckBoxRect, pOverrideTooltip);
		}
	}
	const int Logic = DoSettingsButton_CheckBox(Page, Tab, -1, pId, pTextId, pText, *pValue, &CheckBoxRect, LabelProps, pOverrideTooltip == nullptr, BodySize, true, pValue);
	if(Logic)
		*pValue ^= 1;
	return Logic;
}

void CMenus::DoSettingsLabel(int Page, int Tab, const char *pTextId, const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &LabelProps, bool Render, const bool DrawSearchBackground, const bool ShowMetadataTip)
{
	const auto Presentation = ResolveSettingsLabelPresentation(pTextId, pText, [](const char *pKey) { return Localize(pKey); }, ShowMetadataTip);
	pText = Presentation.m_pText;
	if(Presentation.m_pTip != nullptr && Render && !m_MenuTextPlanCollecting && !Ui()->RenderOnly() && !Ui()->DrawingSuppressed())
		GameClient()->m_Tooltips.DoSmallToolTip(Presentation.m_pTipId, pRect, Presentation.m_pTip, CurrentSettingsContentMetrics().m_SmallSize);
	pText = Ui()->PrepareCardLabel(pRect, pText, Render && !m_MenuTextPlanCollecting);
	SLabelProperties EffectiveProps = LabelProps;
	const qm_settings_highlight::CScopedLabelColor LabelColor(TextRender(), DrawSearchBackground && Render && !m_MenuTextPlanCollecting && qm_settings_reveal::OnRow(pTextId, pText, *pRect));
	if(Page == SETTINGS_TCLIENT && Size > 0.0f)
	{
		EffectiveProps.m_MaxWidth = EffectiveProps.m_MaxWidth >= 0.0f ? EffectiveProps.m_MaxWidth : pRect->w;
		EffectiveProps.m_MinimumFontSize = Size;
		EffectiveProps.m_EllipsisAtEnd = true;
	}
	if(pTextId == nullptr)
	{
		if(Render)
			Ui()->DoLabel(pRect, pText, Size, Align, EffectiveProps);
		return;
	}
	const SMenuTextStyleKey StyleKey = BuildMenuTextStyleKey(pRect, Size, Align, EffectiveProps);
	if(m_MenuTextPlanCollecting)
	{
		CollectMenuTextPlanItem(MENU_TEXT_SCOPE_SETTINGS, Page, Tab, -1, pTextId, pText, pRect, Size, Align, EffectiveProps, StyleKey);
		return;
	}
	CUIElement &Element = MenuTextElement(MENU_TEXT_SCOPE_SETTINGS, Page, Tab, -1, pTextId, StyleKey);
	DoSettingsLabelStreamed(Element, pRect, pText, Size, Align, EffectiveProps, -1, nullptr, Render);
}

const char *CMenus::DoSettingsMenuLabel(int Page, int Tab, int Subtab, const char *pTextId, const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &Props, int MaxWidth, const bool DrawSearchBackground, const bool AllowHintSplit, const bool ShowMetadataTip)
{
	const char *pFullText = pText;
	const auto Presentation = ResolveSettingsLabelPresentation(pTextId, pText, [](const char *pKey) { return Localize(pKey); }, ShowMetadataTip);
	pText = Presentation.m_pText;
	if(Presentation.m_pTip != nullptr && !m_MenuTextPlanCollecting && !Ui()->RenderOnly() && !Ui()->DrawingSuppressed())
		GameClient()->m_Tooltips.DoSmallToolTip(Presentation.m_pTipId, pRect, Presentation.m_pTip, CurrentSettingsContentMetrics().m_SmallSize);
	pText = Ui()->PrepareCardLabel(pRect, pText, !m_MenuTextPlanCollecting, AllowHintSplit);
	SLabelProperties EffectiveProps = Props;
	const bool Highlight = DrawSearchBackground && !m_MenuTextPlanCollecting && (qm_settings_reveal::OnRow(pTextId, pText, *pRect) || (pFullText != pText && qm_settings_reveal::OnRow(nullptr, pFullText, *pRect)));
	const qm_settings_highlight::CScopedLabelColor LabelColor(TextRender(), Highlight);
	if(Page == SETTINGS_TCLIENT && Size > 0.0f)
	{
		EffectiveProps.m_MaxWidth = EffectiveProps.m_MaxWidth >= 0.0f ? EffectiveProps.m_MaxWidth : (MaxWidth >= 0 ? (float)MaxWidth : pRect->w);
		EffectiveProps.m_MinimumFontSize = Size;
		EffectiveProps.m_EllipsisAtEnd = true;
	}
	if(pTextId == nullptr)
	{
		Ui()->DoLabel(pRect, pText, Size, Align, EffectiveProps);
		return pText;
	}
	SLabelProperties LabelProps = EffectiveProps;
	if(MaxWidth >= 0)
		LabelProps.m_MaxWidth = (float)MaxWidth;
	const SMenuTextStyleKey StyleKey = BuildMenuTextStyleKey(pRect, Size, Align, LabelProps);
	if(m_MenuTextPlanCollecting)
	{
		CollectMenuTextPlanItem(MENU_TEXT_SCOPE_SETTINGS, Page, Tab, Subtab, pTextId, pText, pRect, Size, Align, LabelProps, StyleKey);
		return pText;
	}
	CUIElement &Element = MenuTextElement(MENU_TEXT_SCOPE_SETTINGS, Page, Tab, Subtab, pTextId, StyleKey);
	DoSettingsLabelStreamed(Element, pRect, pText, Size, Align, LabelProps, -1, nullptr, true);
	return pText;
}

int CMenus::DoSettingsButton_Menu(int Page, int Tab, int Subtab, CButtonContainer *pBC, const char *pTextId, const char *pText, int Checked, const CUIRect *pRect, int Flags, int Corners, float Rounding, const ColorRGBA &Color, float FontFactor, float BodySize, EQmIcon Icon, const char *pFallbackIcon, const IGraphics::CTextureHandle *pIconTexture)
{
	dbg_assert(pBC != nullptr, "settings menu button requires a stable button container");
	const float ResolvedBodySize = BodySize > 0.0f ? BodySize : CurrentSettingsContentMetrics().m_BodySize;
	if(pTextId == nullptr)
	{
		return DoButton_Menu(pBC, pText, Checked, pRect, Flags, nullptr, Corners, Rounding, FontFactor, Color, nullptr, ResolvedBodySize);
	}
	const bool HasIcon = Icon != EQmIcon::COUNT || (pIconTexture != nullptr && pIconTexture->IsValid());
	CUIRect Text = MenuButtonTextRect(pRect, 0.0f, 0.0f);
	SLabelProperties Props;
	Props.m_MaxWidth = ui_token::control::ResolveTextMaxWidth(Text.w);
	Props.m_EllipsisAtEnd = true;
	if(HasIcon && pText != nullptr && pText[0] != '\0')
	{
		// 图标+文字组合：整组（图标+间距+文字）居中、图标紧贴文字左侧，
		// 与 DoButton_MenuInternal 的组合分支共用同一布局函数，计划收集与实际绘制矩形一致。
		CUIRect IconRect;
		MenuButtonIconTextLayout(TextRender(), pRect, pText, 0.0f, 0.0f, ResolvedBodySize, &IconRect, &Text);
		Props = MenuButtonLabelProps(Text);
	}
	const SMenuTextStyleKey StyleKey = BuildMenuTextStyleKey(&Text, ResolvedBodySize, TEXTALIGN_MC, Props);
	if(m_MenuTextPlanCollecting)
	{
		CollectMenuTextPlanItem(MENU_TEXT_SCOPE_SETTINGS, Page, Tab, Subtab, pTextId, pText, &Text, ResolvedBodySize, TEXTALIGN_MC, Props, StyleKey);
		return 0;
	}
	CUIElement &TextElement = MenuTextElement(MENU_TEXT_SCOPE_SETTINGS, Page, Tab, Subtab, pTextId, StyleKey);
	return DoButton_MenuInternal(pBC, pText, Icon, pFallbackIcon ? pFallbackIcon : "", Checked, pRect, Flags, nullptr, Corners, Rounding, FontFactor, Color, &TextElement, ResolvedBodySize, pIconTexture);
}

int CMenus::DoSettingsButton_Menu(int Page, int Tab, int Subtab, CButtonContainer *pBC, const char *pTextId, const char *pText, int Checked, const CUIRect *pRect, const SSettingsContentMetrics &Metrics, int Flags, int Corners, float Rounding, const ColorRGBA &Color, float FontFactor, EQmIcon Icon, const char *pFallbackIcon, const IGraphics::CTextureHandle *pIconTexture)
{
	return DoSettingsButton_Menu(Page, Tab, Subtab, pBC, pTextId, pText, Checked, pRect, Flags, Corners, Rounding, Color, FontFactor, Metrics.m_BodySize, Icon, pFallbackIcon, pIconTexture);
}

int CMenus::DoSettingsButton_CapsuleSegment(int Page, int Tab, int Subtab, CButtonContainer *pBC, const char *pTextId, const char *pText, int Checked, const CUIRect *pRect, float BodySize, const ColorRGBA *pLabelColor, const ColorRGBA *pHoverColor)
{
	dbg_assert(pBC != nullptr, "capsule segment requires a stable button container");
	const float ResolvedBodySize = BodySize > 0.0f ? BodySize : CurrentSettingsContentMetrics().m_BodySize;
	// 胶囊分段不画自己的分块底色（容器与滑块由 NestedSegmentChrome 统一绘制），
	// 只保留 hover 反馈与文字，所以边框圆角按胶囊给满。
	const float Rounding = ui_token::radius::PILL;
	// 压在主滑块上的次级分段：字色不能吃容器级自适应（容器上正常的字色压到主滑块上会看不见），
	// 由调用方给出实色，并关掉 CapsuleTab 的强制字色。
	const bool ExplicitLabelColor = pLabelColor != nullptr;
	const bool CapsuleTab = !ExplicitLabelColor;
	CUIRect Text = MenuButtonTextRect(pRect, 0.0f, 0.0f);
	SLabelProperties Props;
	Props.m_MaxWidth = Text.w;
	const char *pResolvedTextId = pTextId != nullptr ? pTextId : "";
	const SMenuTextStyleKey StyleKey = BuildMenuTextStyleKey(&Text, ResolvedBodySize, TEXTALIGN_MC, Props);
	if(m_MenuTextPlanCollecting)
	{
		CollectMenuTextPlanItem(MENU_TEXT_SCOPE_SETTINGS, Page, Tab, Subtab, pResolvedTextId, pText, &Text, ResolvedBodySize, TEXTALIGN_MC, Props, StyleKey);
		return 0;
	}
	CUIElement *pTextElement = pTextId != nullptr ? &MenuTextElement(MENU_TEXT_SCOPE_SETTINGS, Page, Tab, Subtab, pResolvedTextId, StyleKey) : nullptr;
	const ColorRGBA Transparent = ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f);
	const ColorRGBA PreviousLabelColor = TextRender()->GetTextColor();
	if(ExplicitLabelColor)
		TextRender()->TextColor(*pLabelColor);
	const int Result = DoButton_MenuTab(pBC, pText, Checked, pRect, IGraphics::CORNER_ALL, nullptr, &Transparent, &Transparent, pHoverColor, Rounding, nullptr, pTextElement, ResolvedBodySize, CapsuleTab);
	if(ExplicitLabelColor)
		TextRender()->TextColor(PreviousLabelColor);
	return Result;
}

bool CMenus::DoSettingsScrollbarOption(int Page, int Tab, const char *pTextId, const void *pId, int *pOption, const CUIRect *pRect, const char *pStr, int Min, int Max, const IScrollbarScale *pScale, unsigned Flags, const char *pSuffix, const char *pMaxText)
{
	return DoSettingsScrollbarOption(Page, Tab, -1, pTextId, pId, pOption, pRect, pStr, Min, Max, pScale, Flags, pSuffix, pMaxText);
}

bool CMenus::PrepareSettingsNumericFieldLabel(int Page, int Tab, int Subtab, const char *pTextId, const CUIRect &Rect, const char *pLabel, unsigned Flags, ui_widget::SNumericFieldOptions &Options)
{
	if(pTextId == nullptr || pTextId[0] == '\0')
		return false;

	const CUIRect Label = ui_widget::SliderInputFieldLabelRect(Rect, pLabel != nullptr && pLabel[0] != '\0', Flags);
	SLabelProperties Props;
	Props.m_MaxWidth = Label.w;
	Props.m_DisallowNewline = true;
	Props.m_StopAtEnd = true;
	Props.m_MinimumFontSize = 6.0f;
	if(m_MenuTextPlanCollecting)
	{
		const float FontSize = Options.m_FontSize;
		const SMenuTextStyleKey StyleKey = BuildMenuTextStyleKey(&Label, FontSize, TEXTALIGN_ML, Props);
		CollectMenuTextPlanItem(MENU_TEXT_SCOPE_SETTINGS, Page, Tab, Subtab, pTextId, pLabel, &Label, FontSize, TEXTALIGN_ML, Props, StyleKey);
		return true;
	}

	const SMenuTextStyleKey StyleKey = BuildMenuTextStyleKey(&Label, Options.m_FontSize, Options.m_LabelAlign, Props);
	Options.m_pLabelElement = &MenuTextElement(MENU_TEXT_SCOPE_SETTINGS, Page, Tab, Subtab, pTextId, StyleKey);
	return false;
}

bool CMenus::DoSettingsScrollbarOption(int Page, int Tab, int Subtab, const char *pTextId, const void *pId, int *pOption, const CUIRect *pRect, const char *pStr, int Min, int Max, const IScrollbarScale *pScale, unsigned Flags, const char *pSuffix, const char *pMaxText)
{
	ui_widget::SNumericFieldOptions Options;
	Options.m_pLabel = pStr;
	Options.m_pSuffix = pSuffix;
	Options.m_pScale = pScale;
	Options.m_Flags = Flags;
	Options.m_pMaxText = pMaxText;
	Options.m_FontSize = CurrentSettingsContentMetrics().m_BodySize;
	Options.m_LabelAlign = TEXTALIGN_ML;
	Options.m_CommitPolicy = (Flags & CUi::SCROLLBAR_OPTION_DELAYUPDATE) != 0 ? ui_widget::EInputCommitPolicy::ON_RELEASE_OR_SUBMIT : ui_widget::EInputCommitPolicy::LIVE;
	if(PrepareSettingsNumericFieldLabel(Page, Tab, Subtab, pTextId, *pRect, pStr, Flags, Options))
		return false;

	ui_widget::SNumericFieldState *pState = GetSettingsNumericFieldState(pId);
	IUiContext InputCtx = SettingsUiContext("settings_slider_input", Options.m_FontSize / ui_token::font::BODY);
	return ui_widget::NumericField(InputCtx, pState, pId, pOption, Min, Max, *pRect, Options);
}

ui_widget::SNumericFieldState *CMenus::GetSettingsNumericFieldState(const void *pId)
{
	auto &pState = m_vpSettingsNumericFieldStates[pId];
	if(!pState)
		pState = std::make_unique<ui_widget::SNumericFieldState>();
	return pState.get();
}

void CMenus::DoLaserPreview(const CUIRect *pRect, const ColorHSLA LaserOutlineColor, const ColorHSLA LaserInnerColor, const int LaserType)
{
	CUIRect Section = *pRect;
	vec2 From = vec2(Section.x + 30.0f, Section.y + Section.h / 2.0f);
	vec2 Pos = vec2(Section.x + Section.w - 20.0f, Section.y + Section.h / 2.0f);

	const ColorRGBA OuterColor = color_cast<ColorRGBA>(ColorHSLA(LaserOutlineColor));
	const ColorRGBA InnerColor = color_cast<ColorRGBA>(ColorHSLA(LaserInnerColor));
	const float TicksHead = Client()->GlobalTime() * Client()->GameTickSpeed();

	// TicksBody = 4.0 for less laser width for weapon alignment
	if(LaserType == LASERTYPE_RIFLE || LaserType == LASERTYPE_SHOTGUN)
	{
		// 先画激光，再画武器，让枪身遮住重叠的光束。
		GameClient()->m_Items.RenderLaser(From, Pos, OuterColor, InnerColor, 4.0f, TicksHead, LaserType, g_Config.m_QmLaserGlowIntensity);
		switch(LaserType)
		{
		case LASERTYPE_RIFLE:
			Graphics()->TextureSet(GameClient()->m_GameSkin.m_SpriteWeaponLaser);
			Graphics()->SelectSprite(SPRITE_WEAPON_LASER_BODY);
			Graphics()->QuadsBegin();
			Graphics()->QuadsSetSubset(0, 0, 1, 1);
			Graphics()->DrawSprite(Section.x + 30.0f, Section.y + Section.h / 2.0f, 60.0f);
			Graphics()->QuadsEnd();
			break;
		case LASERTYPE_SHOTGUN:
			Graphics()->TextureSet(GameClient()->m_GameSkin.m_SpriteWeaponShotgun);
			Graphics()->SelectSprite(SPRITE_WEAPON_SHOTGUN_BODY);
			Graphics()->QuadsBegin();
			Graphics()->QuadsSetSubset(0, 0, 1, 1);
			Graphics()->DrawSprite(Section.x + 30.0f, Section.y + Section.h / 2.0f, 60.0f);
			Graphics()->QuadsEnd();
			break;
		}
	}
	else
	{
		const vec2 EntityLaserEnd = LaserType == LASERTYPE_DOOR ? Pos - vec2(34.0f, 0.0f) : Pos - vec2(42.0f, 0.0f);
		GameClient()->m_Items.RenderLaser(From, EntityLaserEnd, OuterColor, InnerColor, 4.0f, TicksHead, LaserType, g_Config.m_QmLaserGlowIntensity);
		switch(LaserType)
		{
		case LASERTYPE_DRAGGER:
		{
			CTeeRenderInfo TeeRenderInfo;
			TeeRenderInfo.Apply(GameClient()->m_Skins.Find(g_Config.m_ClPlayerSkin));
			TeeRenderInfo.ApplyColors(g_Config.m_ClPlayerUseCustomColor, g_Config.m_ClPlayerColorBody, g_Config.m_ClPlayerColorFeet);
			TeeRenderInfo.m_Size = 64.0f;
			RenderTools()->RenderTee(CAnimState::GetIdle(), &TeeRenderInfo, EMOTE_NORMAL, vec2(-1, 0), Pos - vec2(20.0f, 0.0f));
			break;
		}
		case LASERTYPE_FREEZE:
		{
			CTeeRenderInfo TeeRenderInfo;
			if(g_Config.m_ClShowNinja)
				TeeRenderInfo.Apply(GameClient()->m_Skins.Find("x_ninja"));
			else
				TeeRenderInfo.Apply(GameClient()->m_Skins.Find(g_Config.m_ClPlayerSkin));
			TeeRenderInfo.m_TeeRenderFlags = TEE_EFFECT_FROZEN;
			TeeRenderInfo.m_Size = 64.0f;
			TeeRenderInfo.m_ColorBody = ColorRGBA(1, 1, 1);
			TeeRenderInfo.m_ColorFeet = ColorRGBA(1, 1, 1);
			RenderTools()->RenderTee(CAnimState::GetIdle(), &TeeRenderInfo, EMOTE_PAIN, vec2(1, 0), From);
			GameClient()->m_Effects.FreezingFlakes(From, vec2(32, 32), 1.0f);
			break;
		}
		default:
			break;
		}
	}
}

bool CMenus::DoSettingsLine_RadioMenu(int Page, int Tab, int Subtab, CUIRect &View, const char *pLabelTextId, const char *pLabel, std::vector<CButtonContainer> &vButtonContainers, const std::vector<const char *> &vButtonTextIds, const std::vector<const char *> &vLabels, const std::vector<int> &vValues, int &Value, const SSettingsContentMetrics &Metrics, const int *pOverrideSource, const void *pConfigValue, const void *pSecondConfigValue)
{
	const void *pBinding = pConfigValue != nullptr ? pConfigValue : pOverrideSource != nullptr ? pOverrideSource :
												     &Value;
	dbg_assert(vButtonContainers.size() == vValues.size(), "vButtonContainers and vValues must have the same size");
	dbg_assert(vButtonContainers.size() == vLabels.size(), "vButtonContainers and vLabels must have the same size");
	dbg_assert(vButtonContainers.size() == vButtonTextIds.size(), "vButtonContainers and vButtonTextIds must have the same size");
	const int N = vButtonContainers.size();
	if(N == 0)
		return false;
	const float FontSize = ResolveSettingsRadioFontSize(Metrics);
	const void *pRowId = vButtonContainers.data();
	SSettingsRadioState &RowState = m_SettingsRadioStates[pRowId];
	const float OptionWidth = RowState.m_Widths.Resolve(vLabels, FontSize, TextRender()->GlyphAtlasRevision(), [this](const char *pText, float Size) { return TextRender()->TextWidth(Size, pText); }) + 2.0f * ui_token::spacing::MD;
	const SSettingsRadioRowLayout Layout = ResolveSettingsRadioRowLayout(View, N, Metrics, OptionWidth);
	CUIRect Label = Layout.m_LabelRect;
	CUIRect Buttons = Layout.m_ButtonsRect;
	View.HSplitTop(Layout.m_Height, nullptr, &View);
	// 被禅模式/Gores 临时接管的配置项：整行灰化、拒绝点击并提示接管来源。
	// 调用方按返回值决定是否写回配置，所以这里返回 false 就足以阻止用户改写被接管的值。
	const char *pOverrideTooltip = pOverrideSource != nullptr ? TemporaryOverrideTooltip(pOverrideSource) : nullptr;
	const bool Locked = pOverrideTooltip != nullptr;
	SLabelProperties LabelProps;
	LabelProps.m_DisallowNewline = true;
	LabelProps.m_StopAtEnd = true;
	LabelProps.m_MinimumFontSize = 6.0f;
	ColorRGBA ButtonColor(1.0f, 1.0f, 1.0f, 0.5f);
	if(Locked)
	{
		LabelProps.SetColor(ui_token::color::TEXT_DISABLED);
		ButtonColor = ColorRGBA(1.0f, 1.0f, 1.0f, 0.25f);
	}
	DoSettingsLabel(Page, Tab, pLabelTextId, &Label, pLabel, Metrics.m_BodySize, TEXTALIGN_ML, LabelProps);
	if(Locked && !m_MenuTextPlanCollecting)
	{
		// 标签本身不是控件，先用只读的按钮逻辑占住 hover，提示才会在悬停标签时出现。
		Ui()->DoButtonLogic(pOverrideSource, 0, &Layout.m_LabelRect, BUTTONFLAG_NONE);
		GameClient()->m_Tooltips.DoToolTip(pOverrideSource, &Layout.m_LabelRect, pOverrideTooltip);
	}
	if(!Locked)
	{
		const int CurrentIndex = std::find(vValues.begin(), vValues.end(), Value) - vValues.begin();
		const int NewIndex = DoSegmentedChoice(vButtonContainers.data(), vLabels.data(), N, CurrentIndex < N ? CurrentIndex : -1, Buttons, ui_token::radius::BASE, nullptr, FontSize, pBinding, pSecondConfigValue);
		if(NewIndex >= 0 && NewIndex < N && NewIndex != CurrentIndex)
		{
			Value = vValues[NewIndex];
			return true;
		}
		return false;
	}
	if(Layout.m_UseDropdown)
	{
		CUi::SDropDownState &State = RowState.m_DropDown;
		CUi::SDropDownProperties Props;
		Props.m_FontSize = FontSize;
		Props.m_Enabled = !Locked;
		const int CurrentIndex = std::find(vValues.begin(), vValues.end(), Value) - vValues.begin();
		const int NewIndex = DoSettingsDropDown(&Buttons, CurrentIndex < N ? CurrentIndex : -1, vLabels.data(), N, State, Props, pBinding, pSecondConfigValue, &Layout.m_LabelRect);
		if(Locked && !m_MenuTextPlanCollecting)
			GameClient()->m_Tooltips.DoToolTip(&State.m_ButtonContainer, &Buttons, pOverrideTooltip);
		if(!Locked && NewIndex >= 0 && NewIndex < N && NewIndex != CurrentIndex)
		{
			Value = vValues[NewIndex];
			return true;
		}
		return false;
	}
	// 从下拉恢复胶囊时关闭旧子层，避免隐藏锚点继续接收输入。
	if(!Ui()->RenderOnly() && !m_MenuTextPlanCollecting)
		Ui()->ClosePopupMenu(&RowState.m_DropDown.m_SelectionPopupContext, true);
	bool Pressed = false;
	const float W = Buttons.w / N;
	for(int i = 0; i < N; ++i)
	{
		CUIRect Button;
		Buttons.VSplitLeft(W, &Button, &Buttons);
		int Corner = IGraphics::CORNER_NONE;
		if(i == 0)
			Corner = IGraphics::CORNER_L;
		if(i == N - 1)
			Corner = IGraphics::CORNER_R;
		if(DoSettingsButton_Menu(Page, Tab, Subtab, &vButtonContainers[i], vButtonTextIds[i], vLabels[i], vValues[i] == Value, &Button, BUTTONFLAG_LEFT, Corner, ui_token::radius::BASE, ButtonColor, 0.0f, FontSize))
		{
			Pressed = true;
			if(!Locked)
				Value = vValues[i];
		}
		Ui()->DoConfigTooltip(&vButtonContainers[i], &Button, pBinding, pSecondConfigValue);
		// 提示必须登记在真正被 hover 的按钮 id 上，否则 CTooltips 不会激活。
		if(Locked && !m_MenuTextPlanCollecting)
			GameClient()->m_Tooltips.DoToolTip(&vButtonContainers[i], &Button, pOverrideTooltip);
	}
	return Locked ? false : Pressed;
}

ColorHSLA CMenus::DoLine_ColorPicker(CButtonContainer *pResetId, const SSettingsContentMetrics &Metrics, CUIRect *pMainRect, const char *pText, unsigned int *pColorValue, const ColorRGBA DefaultColor, bool CheckBoxSpacing, int *pCheckBoxValue, bool Alpha, bool TrailingSpacing, bool AlphaPercent)
{
	CUIRect HintRect = *pMainRect;
	const SSettingsColorRowLayout Layout = ResolveSettingsColorRowLayout(*pMainRect, Metrics, CheckBoxSpacing && pCheckBoxValue == nullptr, TrailingSpacing);
	HintRect.h = Layout.m_ConsumedHeight;
	pMainRect->y += Layout.m_ConsumedHeight;
	pMainRect->h = std::max(0.0f, pMainRect->h - Layout.m_ConsumedHeight);
	CUIRect Label = Layout.m_LabelRect;

	if(pCheckBoxValue != nullptr)
	{
		if(DoButton_CheckBox(pCheckBoxValue, pText, *pCheckBoxValue, &Label, Metrics.m_BodySize))
			*pCheckBoxValue ^= 1;
	}
	if(pCheckBoxValue == nullptr)
	{
		SLabelProperties Props;
		Props.m_MaxWidth = Label.w;
		Props.m_DisallowNewline = true;
		Props.m_StopAtEnd = true;
		Props.m_MinimumFontSize = 6.0f;
		Ui()->DoLabel(&Label, pText, Metrics.m_BodySize, TEXTALIGN_ML, Props);
	}

	if(!m_MenuTextPlanCollecting)
	{
		CUIRect HoverRect = Label;
		HoverRect.w = Layout.m_ColorButtonRect.x + Layout.m_ColorButtonRect.w - Label.x;
		GameClient()->m_Tooltips.DoSettingsToolTipForConfig(pColorValue, &HoverRect, pColorValue, &Label);
	}
	const ColorHSLA PickedColor = DoButton_ColorPicker(&Layout.m_ColorButtonRect, pColorValue, Alpha, AlphaPercent);

	// 重置只放回转箭头图标，说明走悬浮提示：颜色行里塞「重置」两个字太占地方，
	// 而且和旁边那几个图标按钮不是一套语言。
	if(Ui()->DoButton_QmIcon(pResetId, EQmIcon::ARROW_ROTATE_RIGHT, FONT_ICON_ARROW_ROTATE_RIGHT, 0, &Layout.m_ResetButtonRect, IGraphics::CORNER_ALL))
	{
		*pColorValue = color_cast<ColorHSLA>(DefaultColor).Pack(Alpha);
	}
	GameClient()->m_Tooltips.DoToolTip(pResetId, &Layout.m_ResetButtonRect, Localize("Reset"));

	Ui()->DoConfigTooltip(pColorValue, &HintRect, pColorValue);
	return PickedColor;
}

bool CMenus::DoLine_AlphaColorPicker(CButtonContainer *pResetId, const SSettingsContentMetrics &Metrics, CUIRect *pMainRect, const char *pText, unsigned int *pColorValue, int *pOpacity, const unsigned int DefaultColor, const int DefaultOpacity)
{
	CUIRect HintRect = *pMainRect;
	SSettingsAlphaColorPickerState &State = m_SettingsAlphaColorPickerStates[pColorValue];
	const bool Editing = Ui()->IsPopupOpen(&m_ColorPickerPopupContext) && m_ColorPickerPopupContext.m_pHslaColor == &State.m_PackedColor;
	State.RefreshFromConfig(*pColorValue, *pOpacity, Editing);

	// 这一行的透明度由百分比配置承载，取色器的 A 通道也必须按百分比工作，
	// 否则 100 这类值写回时会被舍成 99（见 SColorPickerPopupContext::m_AlphaPercent）。
	DoLine_ColorPicker(pResetId, Metrics, pMainRect, pText, &State.m_PackedColor, color_cast<ColorRGBA>(ColorHSLA(DefaultColor).WithAlpha(DefaultOpacity / 100.0f)), false, nullptr, true, true, true);
	HintRect.h = pMainRect->y - HintRect.y;
	Ui()->DoConfigTooltip(&State.m_PackedColor, &HintRect, pColorValue, pOpacity);
	return State.ApplyToConfig(*pColorValue, *pOpacity);
}

ColorHSLA CMenus::DoLine_ColorPicker(CButtonContainer *pResetId, const float LineSize, const float LabelSize, const float BottomMargin, CUIRect *pMainRect, const char *pText, unsigned int *pColorValue, const ColorRGBA DefaultColor, bool CheckBoxSpacing, int *pCheckBoxValue, bool Alpha, bool AlphaPercent)
{
	SSettingsContentMetrics Metrics;
	Metrics.m_UiScale = std::clamp(LineSize / ui_token::settings::ROW_HEIGHT, 0.5f, 1.5f);
	Metrics.m_LineHeight = std::max(0.0f, LineSize);
	Metrics.m_ButtonHeight = std::max(0.0f, LineSize);
	Metrics.m_BodySize = std::max(0.0f, LabelSize);
	Metrics.m_LineSpacing = std::max(0.0f, BottomMargin);
	return DoLine_ColorPicker(pResetId, Metrics, pMainRect, pText, pColorValue, DefaultColor, CheckBoxSpacing, pCheckBoxValue, Alpha, true, AlphaPercent);
}

ColorHSLA CMenus::DoButton_ColorPicker(const CUIRect *pRect, unsigned int *pHslaColor, bool Alpha, bool AlphaPercent)
{
	Ui()->DoConfigTooltip(pHslaColor, pRect, pHslaColor);
	CUiScopedGaussianBlurSuppression GaussianBlurSuppression(Ui());
	ColorHSLA HslaColor = ColorHSLA(*pHslaColor, Alpha);

	ColorRGBA Outline = ColorRGBA(1.0f, 1.0f, 1.0f, 0.25f);
	Outline.a *= Ui()->ButtonColorMul(pHslaColor);

	DrawRoundedSurface(Ui(), *pRect, color_cast<ColorRGBA>(HslaColor), Outline, 4.0f, 3.0f);

	return DoButton_ColorPickerLogic(pRect, pHslaColor, Alpha, AlphaPercent);
}

ColorHSLA CMenus::DoButton_ColorPickerLogic(const CUIRect *pRect, unsigned int *pHslaColor, bool Alpha, bool AlphaPercent)
{
	ColorHSLA HslaColor = ColorHSLA(*pHslaColor, Alpha);
	if(Ui()->DoButtonLogic(pHslaColor, 0, pRect, BUTTONFLAG_LEFT))
	{
		m_ColorPickerPopupContext.m_pHslaColor = pHslaColor;
		m_ColorPickerPopupContext.m_HslaColor = HslaColor;
		m_ColorPickerPopupContext.m_HsvaColor = color_cast<ColorHSVA>(HslaColor);
		m_ColorPickerPopupContext.m_RgbaColor = color_cast<ColorRGBA>(m_ColorPickerPopupContext.m_HsvaColor);
		m_ColorPickerPopupContext.m_Alpha = Alpha;
		m_ColorPickerPopupContext.m_AlphaPercent = AlphaPercent;
		Ui()->ShowPopupColorPicker(Ui()->MouseX(), Ui()->MouseY(), &m_ColorPickerPopupContext);
	}
	else if(Ui()->IsPopupOpen(&m_ColorPickerPopupContext) && m_ColorPickerPopupContext.m_pHslaColor == pHslaColor)
	{
		HslaColor = color_cast<ColorHSLA>(m_ColorPickerPopupContext.m_HsvaColor);
	}

	return HslaColor;
}

int CMenus::DoButton_CheckBoxAutoVMarginAndSet(const void *pId, const char *pText, int *pValue, CUIRect *pRect, float VMargin)
{
	CUIRect CheckBoxRect;
	pRect->HSplitTop(VMargin, &CheckBoxRect, pRect);

	int Logic;
	Logic = DoButton_CheckBox_Common(pId, pText, *pValue ? "X" : "", &CheckBoxRect, BUTTONFLAG_LEFT);

	if(Logic)
		*pValue ^= 1;

	return Logic;
}

int CMenus::DoButton_CheckBox(const void *pId, const char *pText, int Checked, const CUIRect *pRect, const float BodySize)
{
	return DoButton_CheckBox_Common_WithLabelElement(pId, pText, Checked ? "X" : "", pRect, BUTTONFLAG_LEFT, nullptr, true, BodySize);
}

int CMenus::DoButton_CheckBox_Number(const void *pId, const char *pText, int Checked, const CUIRect *pRect)
{
	char aBuf[16];
	str_format(aBuf, sizeof(aBuf), "%d", Checked);
	return DoButton_CheckBox_Common(pId, pText, aBuf, pRect, BUTTONFLAG_LEFT | BUTTONFLAG_RIGHT);
}

int CMenus::DoMenuTabV2(CButtonContainer *pButtonContainer, const char *pText, bool Active, const CUIRect *pRect, int Corners, const ColorRGBA *pCustomDefault, const ColorRGBA *pCustomActive, const ColorRGBA *pCustomHover, const CCommunityIcon *pCommunityIcon, CUIElement *pTextUiElement, float ContentScale, bool CapsuleTab)
{
	return DoMenuTabV2Internal(pButtonContainer, pText, EQmIcon::COUNT, nullptr, Active, pRect, Corners, pCustomDefault, pCustomActive, pCustomHover, pCommunityIcon, pTextUiElement, ContentScale, CapsuleTab);
}

int CMenus::DoMenuTabV2_QmIcon(CButtonContainer *pButtonContainer, EQmIcon Icon, const char *pFallbackIcon, bool Active, const CUIRect *pRect, int Corners, const ColorRGBA *pCustomDefault, const ColorRGBA *pCustomActive, const ColorRGBA *pCustomHover, const CCommunityIcon *pCommunityIcon, CUIElement *pTextUiElement, float ContentScale, bool CapsuleTab)
{
	return DoMenuTabV2Internal(pButtonContainer, nullptr, Icon, pFallbackIcon, Active, pRect, Corners, pCustomDefault, pCustomActive, pCustomHover, pCommunityIcon, pTextUiElement, ContentScale, CapsuleTab);
}

int CMenus::DoMenuTabV2Internal(CButtonContainer *pButtonContainer, const char *pText, EQmIcon Icon, const char *pFallbackIcon, bool Active, const CUIRect *pRect, int Corners, const ColorRGBA *pCustomDefault, const ColorRGBA *pCustomActive, const ColorRGBA *pCustomHover, const CCommunityIcon *pCommunityIcon, CUIElement *pTextUiElement, float ContentScale, bool CapsuleTab)
{
	CUiScopedGaussianBlurSuppression GaussianBlurSuppression(Ui());
	// Compose target background color from active / hover / idle states. Custom
	// overrides are honored when supplied (Quit red, Home news green, favorite
	// community appear-fade etc.); otherwise we fall back to feat-003 tokens.
	const bool Hover = Ui()->HotItem() == static_cast<const void *>(pButtonContainer);
	// 胶囊 Tab 的激活外观由 ui_widget::CapsuleTabBarChrome 的滑块承担，Tab 自己不再
	// 画分块底色，只保留 hover 反馈并把激活文字转成滑块上的深色。
	const ColorRGBA DefaultColor = MenuTabDefaultColor();
	const ColorRGBA ActiveColor = MenuTabActiveColor();
	const ColorRGBA HoverColor = MenuTabHoverColor();
	ColorRGBA Target;
	if(Hover)
		Target = pCustomHover != nullptr ? *pCustomHover : HoverColor;
	else if(Active)
		Target = pCustomActive != nullptr ? *pCustomActive : ActiveColor;
	else
		Target = pCustomDefault != nullptr ? *pCustomDefault : DefaultColor;

	ColorRGBA Resolved = Target;
	if(!Ui()->RenderOnly())
	{
		const uint64_t NodeKey = BuildUiAnimNodeKey(MakeUiScopeHash("menubar_v2_tab"), reinterpret_cast<uint64_t>(pButtonContainer));
		CUiV2AnimationRuntime &AnimRt = GameClient()->UiRuntimeV2()->AnimRuntime();
		Resolved = ResolveUiAnimValueColor(AnimRt, NodeKey, Target, ui_token::motion::BTN_HOVER.m_DurationSec, ui_token::motion::BTN_HOVER.m_Easing);
	}
	if(CapsuleTab)
	{
		if(Hover)
		{
			// hover 胶囊与激活滑块同几何（同一内缩），不能比滑块大出一圈。
			// 自定义 hover 色（如退出按钮的亮红）时改画 Resolved，保留 BTN_HOVER 颜色过渡，
			// 与旧版独立退出按钮「红底、悬停变亮红」的观感一致。
			CUIRect HoverRect;
			pRect->Margin(ui_widget::CAPSULE_TAB_INDICATOR_INSET, &HoverRect);
			DrawRoundedSurface(Ui(), HoverRect, Ui()->ScaleControlAlpha(pCustomHover != nullptr ? Resolved : MenuCapsuleTabHoverColor()), ColorRGBA(), ui_token::radius::PILL, 0.0f, Corners);
		}
	}
	else
		DrawRoundedSurface(Ui(), *pRect, Resolved, ColorRGBA(), 7.0f * ContentScale, 0.0f, Corners);

	if(Ui()->Enabled() && !Ui()->RenderOnly() && Ui()->MouseHovered(pRect) && Ui()->CheckActiveItem(pButtonContainer) && Ui()->MouseButton(0))
	{
		CUIRect FeedbackRect = *pRect;
		if(CapsuleTab)
			pRect->Margin(ui_widget::CAPSULE_TAB_INDICATOR_INSET, &FeedbackRect);
		DrawRoundedSurface(Ui(), FeedbackRect, ResolveUiIconButtonFeedback(CompositeUiSurface(Active ? ActiveColor : Resolved), true, true, true), ColorRGBA(), CapsuleTab ? ui_token::radius::PILL : 7.0f * ContentScale, 0.0f, Corners);
	}

	const ColorRGBA PreviousLabelColor = TextRender()->GetTextColor();
	if(CapsuleTab)
		TextRender()->TextColor(Ui()->ScaleControlAlpha(Active ? MenuCapsuleTabActiveLabelColor() : MenuCapsuleTabInactiveLabelColor()));

	if(pCommunityIcon != nullptr)
	{
		CUIRect IconRect;
		pRect->Margin(2.0f * ContentScale, &IconRect);
		m_CommunityIcons.Render(pCommunityIcon, IconRect, true);
	}
	else
	{
		CUIRect Label;
		pRect->HMargin(2.0f * ContentScale, &Label);
		// 页签字号只有一档：ESC 顶部主导航（游戏/玩家/服务器信息/浏览/影子/Rank）与下方页面页签同档，
		// 高度仍由调用点的行高 token 决定。以前这里乘了内容缩放（1.10）得 16.5，
		// 和下方 TAB_FONT_SIZE(15) 并排就能看出大小差；缩放只留给外边距与自查圆角。
		const float LabelFontSize = ui_token::settings::MENU_NAV_FONT_SIZE;
		if(Icon != EQmIcon::COUNT)
		{
			Ui()->DoLabel_QmIcon(&Label, Icon, pFallbackIcon, LabelFontSize, TEXTALIGN_MC);
		}
		else if(pText != nullptr)
		{
			const unsigned OldFlags = TextRender()->GetRenderFlags();
			const EFontPreset OldPreset = TextRender()->GetFontPreset();
			TextRender()->SetRenderFlags(0);
			TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);

			Ui()->DoLabel(&Label, pText, LabelFontSize, TEXTALIGN_MC);

			TextRender()->SetRenderFlags(OldFlags);
			TextRender()->SetFontPreset(OldPreset);
		}
	}

	if(CapsuleTab)
		TextRender()->TextColor(PreviousLabelColor);

	return Ui()->DoButtonLogic(pButtonContainer, Active ? 1 : 0, pRect, BUTTONFLAG_LEFT);
}

bool CMenus::RenderMenubar(CUIRect Box, IClient::EClientState ClientState)
{
	TextRender()->SetRenderFlags(0);
	TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);

	CUIRect Button;

	int NewPage = -1;
	int ActivePage = -1;
	if(ClientState == IClient::STATE_OFFLINE)
	{
		ActivePage = m_MenuPage;
	}
	else if(ClientState == IClient::STATE_ONLINE)
	{
		ActivePage = m_GamePage;
	}
	else
	{
		dbg_assert_failed("Client state %d is invalid for RenderMenubar", ClientState);
	}

	// 先保留右侧五个槽位，再计算左侧原有布局。
	TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
	TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT | ETextRenderFlags::TEXT_RENDER_FLAG_NO_OVERSIZE);

	const bool MobileSpectator = qm_mobile_spectator::Enabled();
	bool ShowStart = false;
	// 统一边距基准：全局安全区（8px）已提供到窗口上/左/右的距离，
	// 导航胶囊行直接对齐安全区边缘、不再额外内缩；导航栏高度余下的
	// MENU_MENUBAR_GAP_NEW（8px）就是导航→内容的间隙。
	// 导航栏不自绘整条背景，直接透出下方的菜单背景；观感由左侧页签胶囊
	// 与右侧图标簇胶囊自身承担，避免硬编码一条与背景脱节的底色。
	Box.HSplitTop(MENU_MENUBAR_CAPSULE_ROW_HEIGHT_NEW, &Box, nullptr);

	const float MenubarIconButtonSize = Box.h;
	const float MenubarIconGap = 6.0f;
	const float MenubarItemGap = 4.0f;
	const ColorRGBA QuitButtonDefault = MenuDangerTabDefaultColor();
	const ColorRGBA QuitButtonHover = MenuDangerTabHoverColor();
	// 新 UI 右侧图标簇（截图/回放/[Bind 编辑器]/编辑器/设置/退出）为滑块式胶囊导航，
	// 离线与在线（游戏内 ESC）共用：槽位先收集、再画胶囊与滑块、最后画图标。
	const int NavSlotCount = MobileSpectator ? 5 : 6;
	const int SlotBindEditor = MobileSpectator ? -1 : 2;
	const int SlotEditor = MobileSpectator ? 2 : 3;
	const int SlotSettings = NavSlotCount - 2;
	const int SlotQuit = NavSlotCount - 1;
	CUIRect aRightNavSlots[6];
	Box.VSplitRight(MenubarIconButtonSize, &Box, &Button);
	static CButtonContainer s_QuitButton;
	// 退出按钮并入右侧滑块导航（最右槽位），统一绘制在槽位收集完成后。
	aRightNavSlots[SlotQuit] = Button;
	GameClient()->m_Tooltips.DoToolTip(&s_QuitButton, &Button, Localize("Quit"));

	Box.VSplitRight(MenubarIconGap, &Box, nullptr);
	Box.VSplitRight(MenubarIconButtonSize, &Box, &Button);
	static CButtonContainer s_SettingsButton;
	// 设置按钮并入右侧滑块导航，统一绘制在槽位收集完成后。
	aRightNavSlots[SlotSettings] = Button;
	GameClient()->m_Tooltips.DoToolTip(&s_SettingsButton, &Button, Localize("Settings"));

	Box.VSplitRight(MenubarIconGap, &Box, nullptr);
	Box.VSplitRight(MenubarIconButtonSize, &Box, &Button);
	static CButtonContainer s_EditorButton;
	// 编辑器按钮并入右侧滑块导航，统一绘制在槽位收集完成后。
	aRightNavSlots[SlotEditor] = Button;
	GameClient()->m_Tooltips.DoToolTip(&s_EditorButton, &Button, MobileSpectator ? Localize("Videos directory") : Localize("Editor"));

	static CButtonContainer s_BindEditorButton;
	if(SlotBindEditor >= 0)
	{
		Box.VSplitRight(MenubarIconGap, &Box, nullptr);
		Box.VSplitRight(MenubarIconButtonSize, &Box, &Button);
		// 独立 3D Bind 编辑器紧邻地图编辑器左侧。
		aRightNavSlots[SlotBindEditor] = Button;
		GameClient()->m_Tooltips.DoToolTip(&s_BindEditorButton, &Button, Localize("Bind editor"));
	}

	// 截图/回放并入滑块导航槽位（离线与在线同构）。
	Box.VSplitRight(MenubarIconGap, &Box, nullptr);
	Box.VSplitRight(MenubarIconButtonSize, &Box, &Button);
	aRightNavSlots[1] = Button;

	Box.VSplitRight(MenubarIconGap, &Box, nullptr);
	Box.VSplitRight(MenubarIconButtonSize, &Box, &Button);
	aRightNavSlots[0] = Button;

	const IUiContext NavigationCtx = TabBarUiContext();
	const int PressedRight = ui_widget::CapsuleTabBarPressedIndex(NavigationCtx, aRightNavSlots, NavSlotCount);
	if(PressedRight == 0 || PressedRight == 1)
		NewPage = PAGE_DEMOS;
	else if(PressedRight == SlotSettings)
		NewPage = PAGE_SETTINGS;

	if(ClientState == IClient::STATE_OFFLINE)
	{
		Box.VSplitRight(8.0f, &Box, nullptr);

		const float BrowserButtonWidth = 58.0f * MENU_MENUBAR_CONTENT_SCALE_NEW;

		// 胶囊 Tabbar：页签槽位（含收藏社区页签的展开宽度）先全部算完，再画容器与滑块，
		// 最后画图标 —— 滑块必须压在图标之下，布局与绘制不能混在同一遍里做。
		static CButtonContainer s_aStartTabButtons[10];
		struct SStartTab
		{
			int m_Page;
			EQmIcon m_Icon;
			const char *m_pIcon;
			const CCommunityIcon *m_pCommunityIcon;
			const char *m_pTooltip;
			float m_AppearStrength;
		};
		SStartTab aStartTabs[std::size(s_aStartTabButtons)];
		CUIRect aStartTabSlots[std::size(s_aStartTabButtons)];
		int NumStartTabs = 0;
		int ActiveStartTab = -1;
		// 统计数据是收藏地图工作区里的第 4 个页签，顶部滑块和图标高亮仍停在「收藏地图」那一格，
		// 否则进统计页时顶部会变成没有任何选中项、滑块凭空消失。
		const int NavigationPage = ActivePage == PAGE_STATS ? PAGE_FAVORITE_MAPS : ActivePage;
		auto AddStartTab = [&](const int Page, const EQmIcon Icon, const char *pIcon, const CCommunityIcon *pCommunityIcon, const char *pTooltip, const float AppearStrength, const CUIRect &Slot) {
			aStartTabs[NumStartTabs] = {Page, Icon, pIcon, pCommunityIcon, pTooltip, AppearStrength};
			aStartTabSlots[NumStartTabs] = Slot;
			if(NavigationPage == Page)
				ActiveStartTab = NumStartTabs;
			++NumStartTabs;
		};
		{
			const int aFixedPages[] = {PAGE_INTERNET, PAGE_LAN, PAGE_FAVORITES, PAGE_FAVORITE_MAPS};
			const EQmIcon aFixedIcons[] = {EQmIcon::EARTH_AMERICAS, EQmIcon::NETWORK_WIRED, EQmIcon::STAR, EQmIcon::BOOKMARK};
			const char *const apFixedIcons[] = {FONT_ICON_EARTH_AMERICAS, FONT_ICON_NETWORK_WIRED, FONT_ICON_STAR, FONT_ICON_BOOKMARK};
			const char *const apFixedTooltips[] = {Localize("Internet"), Localize("LAN"), Localize("Favorites"), Localize("Favorite map")};
			CUIRect TabsRemainder = Box;
			// 主菜单入口并入左侧滑块导航：作为第一个槽位，点击回到主菜单。
			CUIRect HomeTabSlot;
			TabsRemainder.VSplitLeft(BrowserButtonWidth, &HomeTabSlot, &TabsRemainder);
			AddStartTab(-1, EQmIcon::HOUSE, FONT_ICON_HOUSE, nullptr, Localize("Main menu"), 1.0f, HomeTabSlot);
			for(size_t Fixed = 0; Fixed < std::size(aFixedPages); ++Fixed)
			{
				if(NumStartTabs > 0)
					TabsRemainder.VSplitLeft(MenubarItemGap, nullptr, &TabsRemainder);
				CUIRect Slot;
				TabsRemainder.VSplitLeft(BrowserButtonWidth, &Slot, &TabsRemainder);
				AddStartTab(aFixedPages[Fixed], aFixedIcons[Fixed], apFixedIcons[Fixed], nullptr, apFixedTooltips[Fixed], 1.0f, Slot);
			}

			static const uint64_t s_FavoriteCommunityAppearScopeHash = static_cast<uint64_t>(str_quickhash("menu_favorite_community_tab_appear"));
			CUiV2AnimationRuntime &AnimRuntime = GameClient()->UiRuntimeV2()->AnimRuntime();
			CUiV2Tree &Tree = GameClient()->UiRuntimeV2()->Tree();
			SUiAnimTransition AppearTransition;
			AppearTransition.m_DurationSec = 0.18f;
			AppearTransition.m_Easing = EEasing::EASE_OUT;
			static_assert(std::size(s_aStartTabButtons) == 1 + 4 + (size_t)PAGE_FAVORITE_COMMUNITY_5 - PAGE_FAVORITE_COMMUNITY_1 + 1);
			static_assert(std::size(s_aStartTabButtons) - 5 == (size_t)BIT_TAB_FAVORITE_COMMUNITY_5 - BIT_TAB_FAVORITE_COMMUNITY_1 + 1);
			static_assert(std::size(s_aStartTabButtons) - 5 == (size_t)IServerBrowser::TYPE_FAVORITE_COMMUNITY_5 - IServerBrowser::TYPE_FAVORITE_COMMUNITY_1 + 1);
			// FavoriteCommunities() 按值返回，渲染路径里只取一次，避免重复分配。
			const std::vector<const CCommunity *> vpFavoriteCommunities = ServerBrowser()->FavoriteCommunities();
			for(const CCommunity *pCommunity : vpFavoriteCommunities)
			{
				if((size_t)NumStartTabs >= std::size(s_aStartTabButtons))
					break;
				// 宽度不够时后面的社区页签不参与，避免挤掉右侧图标簇。
				if(TabsRemainder.w < BrowserButtonWidth + MenubarItemGap)
					break;
				TabsRemainder.VSplitLeft(MenubarItemGap, nullptr, &TabsRemainder);
				CUIRect Slot;
				TabsRemainder.VSplitLeft(BrowserButtonWidth, &Slot, &TabsRemainder);

				const uint64_t NodeKey = BuildUiAnimNodeKey(s_FavoriteCommunityAppearScopeHash, static_cast<uint64_t>(str_quickhash(pCommunity->Id())));
				const SUiPresenceResult Presence = Tree.ResolvePresence(AnimRuntime, NodeKey, true, AppearTransition);
				const float AppearStrength = std::clamp(Presence.m_Alpha, 0.0f, 1.0f);
				const float RevealWidth = maximum(2.0f, Slot.w * AppearStrength);
				Slot.x += (Slot.w - RevealWidth) * 0.5f;
				Slot.w = RevealWidth;

				const int Page = PAGE_FAVORITE_COMMUNITY_1 + (NumStartTabs - 5);
				AddStartTab(Page, EQmIcon::ELLIPSIS, FONT_ICON_ELLIPSIS, m_CommunityIcons.Find(pCommunity->Id()), pCommunity->Name(), AppearStrength, Slot);
			}
			// 右侧图标簇紧接着页签右边排，中间不留额外空白。
			Box = TabsRemainder;
		}

		const int PressedLeft = PressedRight < 0 ? ui_widget::CapsuleTabBarPressedIndex(NavigationCtx, aStartTabSlots, NumStartTabs) : -1;
		if(PressedLeft >= 0)
		{
			if(aStartTabs[PressedLeft].m_Page < 0)
				ShowStart = true;
			else
				NewPage = aStartTabs[PressedLeft].m_Page;
		}
		if(!Ui()->RenderOnly() && !Ui()->IsPopupOpen() && CLineInput::GetActiveInput() == nullptr)
		{
			int Current = -1;
			for(int Index = 1; Index < NumStartTabs; ++Index)
				if(aStartTabs[Index].m_Page == NavigationPage)
					Current = Index;
			if(Current >= 1)
			{
				if(Input()->KeyPress(KEY_RIGHT))
					NewPage = aStartTabs[Current + 1 < NumStartTabs ? Current + 1 : 1].m_Page;
				else if(Input()->KeyPress(KEY_LEFT))
					NewPage = aStartTabs[Current > 1 ? Current - 1 : NumStartTabs - 1].m_Page;
			}
		}
		ActiveStartTab = -1;
		for(int Index = 0; Index < NumStartTabs; ++Index)
			if(aStartTabs[Index].m_Page == (NewPage >= 0 ? NewPage : NavigationPage))
				ActiveStartTab = Index;

		// 胶囊 Tab 槽位自定义底色：未读新闻/更新时主菜单入口（第一个槽位）用绿色
		// 高亮提醒，底色画在容器之上、滑块之下，几何与滑块一致。
		bool GotNewsOrUpdate = false;
#if defined(CONF_AUTOUPDATE)
		const int UpdaterState = Updater()->GetCurrentState();
		if(UpdaterState == IUpdater::CLEAN && str_comp(Client()->LatestVersion(), "0"))
		{
			GotNewsOrUpdate = true;
		}
#endif
		GotNewsOrUpdate |= (bool)g_Config.m_UiUnreadNews;

		ColorRGBA aStartTabTints[std::size(s_aStartTabButtons)] = {};
		if(GotNewsOrUpdate)
		{
			aStartTabTints[0] = ColorRGBA(0.0f, 1.0f, 0.0f, 0.25f);
		}

		const IUiContext TabBarCtx = TabBarUiContext();
		ui_widget::CapsuleTabBarChrome(TabBarCtx, MakeUiScopeHash("menubar_capsule_start_tabs"), aStartTabSlots, NumStartTabs, ActiveStartTab, MenuCapsuleTabBarStyle(), aStartTabTints);

		TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
		TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT | ETextRenderFlags::TEXT_RENDER_FLAG_NO_OVERSIZE);
		for(int TabIndex = 0; TabIndex < NumStartTabs; ++TabIndex)
		{
			const SStartTab &Tab = aStartTabs[TabIndex];
			const bool TabActive = (NewPage >= 0 ? NewPage : NavigationPage) == Tab.m_Page;
			ColorRGBA InactiveColor = MenuTabDefaultColor();
			ColorRGBA ActiveColor = MenuTabActiveColor();
			ColorRGBA HoverColor = MenuMenubarHoverColor();
			InactiveColor.a *= Tab.m_AppearStrength;
			ActiveColor.a *= Tab.m_AppearStrength;
			HoverColor.a *= Tab.m_AppearStrength;
			if(Tab.m_Page < 0)
			{
				// 主菜单入口页签：不切页，点击回到主菜单。
				// hover 用激活滑块同色的弱化版提亮（自动适配明暗主题）；
				// MenuMenubarHoverColor 是 RGB 压暗的表面色，叠在胶囊容器上只会变暗。
				ColorRGBA HomeHover = MenuCapsuleTabIndicatorColor().WithAlpha(0.18f);
				HomeHover.a *= Tab.m_AppearStrength;
				DoMenuTabV2_QmIcon(&s_aStartTabButtons[TabIndex], Tab.m_Icon, Tab.m_pIcon, false, &aStartTabSlots[TabIndex], IGraphics::CORNER_ALL, &InactiveColor, &ActiveColor, &HomeHover, Tab.m_pCommunityIcon, nullptr, MENU_MENUBAR_CONTENT_SCALE_NEW, true);
			}
			else
				DoMenuTabV2_QmIcon(&s_aStartTabButtons[TabIndex], Tab.m_Icon, Tab.m_pIcon, TabActive, &aStartTabSlots[TabIndex], IGraphics::CORNER_ALL, &InactiveColor, &ActiveColor, &HoverColor, Tab.m_pCommunityIcon, nullptr, MENU_MENUBAR_CONTENT_SCALE_NEW, true);
			GameClient()->m_Tooltips.DoToolTip(&s_aStartTabButtons[TabIndex], &aStartTabSlots[TabIndex], Tab.m_pTooltip);
		}

		TextRender()->SetRenderFlags(0);
		TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
	}
	else
	{
		TextRender()->SetRenderFlags(0);
		TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);

		const bool CompactOnlineMenuTabs = Graphics()->ScreenAspect() <= 1.45f || Box.w < 690.0f;
		const float GameButtonWidth = (CompactOnlineMenuTabs ? 56.0f : 64.0f) * MENU_MENUBAR_CONTENT_SCALE_NEW;
		const float PlayersButtonWidth = (CompactOnlineMenuTabs ? 56.0f : 64.0f) * MENU_MENUBAR_CONTENT_SCALE_NEW;
		const float ServerInfoButtonWidth = (CompactOnlineMenuTabs ? 94.0f : 104.0f) * MENU_MENUBAR_CONTENT_SCALE_NEW;
		const float BrowserButtonWidth = (CompactOnlineMenuTabs ? 56.0f : 64.0f) * MENU_MENUBAR_CONTENT_SCALE_NEW;
		const float GhostButtonWidth = (CompactOnlineMenuTabs ? 56.0f : 64.0f) * MENU_MENUBAR_CONTENT_SCALE_NEW;
		const float RankDemoButtonWidth = (CompactOnlineMenuTabs ? 56.0f : 64.0f) * MENU_MENUBAR_CONTENT_SCALE_NEW;
		const float CallVoteButtonWidth = (CompactOnlineMenuTabs ? 80.0f : 88.0f) * MENU_MENUBAR_CONTENT_SCALE_NEW;
		const float OnlineTabGap = 4.0f;

		// 胶囊 Tabbar：先把所有页签槽位算完，再画容器与滑块，最后画页签文字。
		// 滑块必须压在文字之下，所以布局与绘制不能混在同一遍里做。
		static CButtonContainer s_aOnlineTabButtons[7];
		struct SOnlineTab
		{
			int m_Page;
			const char *m_pTextId;
			const char *m_pText;
			float m_Width;
			bool m_Visible;
		};
		const bool ShowGhostTab = GameClient()->m_GameInfo.m_Race;
		const SOnlineTab aOnlineTabs[] = {
			{PAGE_GAME, "ingame-tab-game", Localize("Game"), GameButtonWidth, true},
			{PAGE_PLAYERS, "ingame-tab-players", Localize("Players"), PlayersButtonWidth, true},
			{PAGE_SERVER_INFO, "ingame-tab-server-info", Localize("Server info"), ServerInfoButtonWidth, true},
			{PAGE_NETWORK, "ingame-tab-browser", Localize("Browser"), BrowserButtonWidth, true},
			{PAGE_GHOST, "ingame-tab-ghost", Localize("Ghost"), GhostButtonWidth, ShowGhostTab},
			{PAGE_RANK_DEMO, "ingame-tab-rank-demo", IngameRankTabLabel(), RankDemoButtonWidth, ShowGhostTab},
			{PAGE_CALLVOTE, "ingame-tab-call-vote", Localize("Call vote"), CallVoteButtonWidth, true},
		};
		static_assert(std::size(aOnlineTabs) == std::size(s_aOnlineTabButtons));
		CUIRect aOnlineTabSlots[std::size(aOnlineTabs)];
		int aOnlineTabPages[std::size(aOnlineTabs)];
		int NumOnlineTabs = 0;
		int ActiveOnlineTab = -1;
		{
			CUIRect TabsRemainder = Box;
			for(const SOnlineTab &Tab : aOnlineTabs)
			{
				if(!Tab.m_Visible)
					continue; // Ghost / Rank 1 页签只在竞速图出现，跳过的槽位不留空
				if(NumOnlineTabs > 0)
					TabsRemainder.VSplitLeft(OnlineTabGap, nullptr, &TabsRemainder);
				TabsRemainder.VSplitLeft(Tab.m_Width, &aOnlineTabSlots[NumOnlineTabs], &TabsRemainder);
				aOnlineTabPages[NumOnlineTabs] = Tab.m_Page;
				if(ActivePage == Tab.m_Page)
					ActiveOnlineTab = NumOnlineTabs;
				++NumOnlineTabs;
			}
			// 右侧图标簇紧接着页签右边排，中间不留额外空白。
			Box = TabsRemainder;
		}

		const int PressedLeft = PressedRight < 0 ? ui_widget::CapsuleTabBarPressedIndex(NavigationCtx, aOnlineTabSlots, NumOnlineTabs) : -1;
		if(PressedLeft >= 0)
			NewPage = aOnlineTabPages[PressedLeft];
		ActiveOnlineTab = -1;
		for(int Index = 0; Index < NumOnlineTabs; ++Index)
			if(aOnlineTabPages[Index] == (NewPage >= 0 ? NewPage : ActivePage))
				ActiveOnlineTab = Index;

		const IUiContext TabBarCtx = TabBarUiContext();
		ui_widget::CapsuleTabBarChrome(TabBarCtx, MakeUiScopeHash("menubar_capsule_ingame_tabs"), ui_widget::CapsuleTabBarRowRect(aOnlineTabSlots, NumOnlineTabs), ActiveOnlineTab >= 0 ? &aOnlineTabSlots[ActiveOnlineTab] : nullptr, MenuCapsuleTabBarStyle());

		int DrawnOnlineTabs = 0;
		for(const SOnlineTab &Tab : aOnlineTabs)
		{
			if(!Tab.m_Visible)
				continue;
			const CUIRect &TabRect = aOnlineTabSlots[DrawnOnlineTabs];
			DoIngameMenuTab(&s_aOnlineTabButtons[DrawnOnlineTabs], Tab.m_Page, Tab.m_pTextId, Tab.m_pText, (NewPage >= 0 ? NewPage : ActivePage) == Tab.m_Page, &TabRect, IGraphics::CORNER_ALL);
			++DrawnOnlineTabs;
		}
	}

	// 全部导航目标确定后绘制右侧反馈，最后才提交业务，避免社区刷新使借用标签失效。
	const int FeedbackPage = NewPage >= 0 ? NewPage : ActivePage;
	const bool BrowsingScreenshots = PressedRight == 0 || (PressedRight != 1 && DemoBrowserBrowsingScreenshots());
	const bool DemoBrowserScreenshotsActive = FeedbackPage == PAGE_DEMOS && BrowsingScreenshots;
	const bool DemoBrowserReplaysActive = FeedbackPage == PAGE_DEMOS && !BrowsingScreenshots;
	int ActiveRightNavTab = -1;
	if(FeedbackPage == PAGE_SETTINGS)
		ActiveRightNavTab = SlotSettings;
	else if(FeedbackPage == PAGE_DEMOS)
		ActiveRightNavTab = DemoBrowserScreenshotsActive ? 0 : 1;
	ColorRGBA aRightNavTintColors[std::size(aRightNavSlots)] = {};
	aRightNavTintColors[SlotQuit] = QuitButtonDefault;
	ui_widget::CapsuleTabBarChrome(NavigationCtx, MakeUiScopeHash("menubar_capsule_right_nav"), aRightNavSlots, NavSlotCount, ActiveRightNavTab, MenuCapsuleTabBarStyle(), aRightNavTintColors);

	TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
	TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT | ETextRenderFlags::TEXT_RENDER_FLAG_NO_OVERSIZE);
	static CButtonContainer s_ScreenshotButton;
	DoMenuTabV2_QmIcon(&s_ScreenshotButton, EQmIcon::IMAGE, FONT_ICON_IMAGE, DemoBrowserScreenshotsActive, &aRightNavSlots[0], IGraphics::CORNER_ALL, nullptr, nullptr, nullptr, nullptr, nullptr, MENU_MENUBAR_CONTENT_SCALE_NEW, true);
	GameClient()->m_Tooltips.DoToolTip(&s_ScreenshotButton, &aRightNavSlots[0], Localize("Screenshots"));
	static CButtonContainer s_DemoButton;
	DoMenuTabV2_QmIcon(&s_DemoButton, EQmIcon::CLAPPERBOARD, FONT_ICON_CLAPPERBOARD, DemoBrowserReplaysActive, &aRightNavSlots[1], IGraphics::CORNER_ALL, nullptr, nullptr, nullptr, nullptr, nullptr, MENU_MENUBAR_CONTENT_SCALE_NEW, true);
	GameClient()->m_Tooltips.DoToolTip(&s_DemoButton, &aRightNavSlots[1], Localize("Demos"));
	if(SlotBindEditor >= 0)
	{
		DoMenuTabV2_QmIcon(&s_BindEditorButton, EQmIcon::KEYBOARD, FONT_ICON_KEYBOARD, m_BindEditorWorkspaceActive, &aRightNavSlots[SlotBindEditor], IGraphics::CORNER_ALL, nullptr, nullptr, nullptr, nullptr, nullptr, MENU_MENUBAR_CONTENT_SCALE_NEW, true);
		GameClient()->m_Tooltips.DoToolTip(&s_BindEditorButton, &aRightNavSlots[SlotBindEditor], Localize("Bind editor"));
	}
	DoMenuTabV2_QmIcon(&s_EditorButton, MobileSpectator ? EQmIcon::VIDEO : EQmIcon::PEN_TO_SQUARE, MobileSpectator ? FONT_ICON_VIDEO : FONT_ICON_PEN_TO_SQUARE, false, &aRightNavSlots[SlotEditor], IGraphics::CORNER_ALL, nullptr, nullptr, nullptr, nullptr, nullptr, MENU_MENUBAR_CONTENT_SCALE_NEW, true);
	GameClient()->m_Tooltips.DoToolTip(&s_EditorButton, &aRightNavSlots[SlotEditor], MobileSpectator ? Localize("Videos directory") : Localize("Editor"));
	DoMenuTabV2_QmIcon(&s_SettingsButton, EQmIcon::GEAR, FONT_ICON_GEAR, FeedbackPage == PAGE_SETTINGS, &aRightNavSlots[SlotSettings], IGraphics::CORNER_ALL, nullptr, nullptr, nullptr, nullptr, nullptr, MENU_MENUBAR_CONTENT_SCALE_NEW, true);
	GameClient()->m_Tooltips.DoToolTip(&s_SettingsButton, &aRightNavSlots[SlotSettings], Localize("Settings"));
	DoMenuTabV2_QmIcon(&s_QuitButton, EQmIcon::POWER_OFF, FONT_ICON_POWER_OFF, false, &aRightNavSlots[SlotQuit], IGraphics::CORNER_ALL, &QuitButtonDefault, nullptr, &QuitButtonHover, nullptr, nullptr, MENU_MENUBAR_CONTENT_SCALE_NEW, true);
	GameClient()->m_Tooltips.DoToolTip(&s_QuitButton, &aRightNavSlots[SlotQuit], Localize("Quit"));
	TextRender()->SetRenderFlags(0);
	TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);

	if(ShowStart)
		m_ShowStart = true;
	if(NewPage == PAGE_CALLVOTE)
		m_ControlPageOpening = true;
	if(PressedRight == 0 || PressedRight == 1)
		SetDemoBrowserSource(PressedRight == 0 ? DEMO_BROWSER_SOURCE_SCREENSHOTS : DEMO_BROWSER_SOURCE_DEMOS);
	else if(SlotBindEditor >= 0 && PressedRight == SlotBindEditor)
		OpenBindEditorWorkspace();
	else if(PressedRight == SlotEditor)
	{
		if(MobileSpectator)
			GameClient()->m_QmMobileSpectator.ShowMediaFiles(true);
		else
			g_Config.m_ClEditor = 1;
	}
	else if(PressedRight == SlotQuit)
	{
		if(GameClient()->Editor()->HasUnsavedData() || (GameClient()->CurrentRaceTime() / 60 >= g_Config.m_ClConfirmQuitTime && g_Config.m_ClConfirmQuitTime >= 0) || m_MenusIngameTouchControls.UnsavedChanges() || GameClient()->m_TouchControls.HasEditingChanges())
			ShowQuitPopup();
		else
			Client()->Quit();
	}

	if(NewPage != -1)
	{
		if(ClientState == IClient::STATE_OFFLINE)
			SetMenuPage(NewPage);
		else
			SetGamePage(NewPage);
	}
	return PressedRight == SlotEditor || (SlotBindEditor >= 0 && PressedRight == SlotBindEditor);
}

void CMenus::StartLoading(int Total)
{
	m_LoadingState.m_Current = 0;
	m_LoadingState.m_Total = Total;
}

void CMenus::RenderLoadingDirect(const char *pCaption, const char *pContent, std::optional<float> Progress)
{
	// 启动期的加载画面在主循环之前也可能被调用；这里记录真正呈现的帧耗时，
	// 用来判断同步字形光栅化是否落在玩家看得见的一帧里。
	struct SScopedLoadingRenderTimer
	{
		int64_t m_Start = time_get_nanoseconds().count();
		int64_t m_BackgroundDone = 0;
		int64_t m_UiDone = 0;
		int64_t m_PresentDone = 0;
		~SScopedLoadingRenderTimer()
		{
			const int64_t End = time_get_nanoseconds().count();
			const double DurationMs = (double)(End - m_Start) / 1000000.0;
			if(!QmPerfEnabled() || DurationMs < 4.0)
				return;
			const auto SpanMs = [](int64_t From, int64_t To) {
				return From > 0 && To > From ? (double)(To - From) / 1000000.0 : 0.0;
			};
			char aPayload[256];
			str_format(aPayload, sizeof(aPayload),
				"event=loading_render duration_ms=%.3f background_ms=%.3f ui_ms=%.3f present_ms=%.3f tail_ms=%.3f partial=%d",
				DurationMs, SpanMs(m_Start, m_BackgroundDone), SpanMs(m_BackgroundDone, m_UiDone),
				SpanMs(m_UiDone, m_PresentDone), SpanMs(m_PresentDone, End), m_BackgroundDone == 0 ? 1 : 0);
			QmPerfLogPayload("perf/menu", aPayload);
		}
	};
	SScopedLoadingRenderTimer LoadingRenderTimer;
	CUiScopedGaussianBlur GaussianBlurScope(Ui());
	// TODO: not supported right now due to separate render thread

	// 每次加载步骤不必都呈现，但呈现时按显示器刷新率节流：动态背景不能
	// 因为加载工作或进度条低频更新而掉到 60 Hz。
	const std::chrono::nanoseconds Now = time_get_nanoseconds();
	// 加载背景是动态的，最低按显示器刷新率呈现；进度条本身可以低频更新，
	// 但不能让静态加载步骤反过来把主题背景压到 60 Hz。
	int RefreshRate = Graphics() != nullptr ? Graphics()->ScreenRefreshRate() : 0;
	if(!in_range(RefreshRate, 1, 1000))
		RefreshRate = in_range(g_Config.m_GfxScreenRefreshRate, 1, 1000) ? g_Config.m_GfxScreenRefreshRate : 60;
	if(RefreshRate > 0 && Now - m_LoadingState.m_LastRender < std::chrono::nanoseconds(1s) / RefreshRate)
		return;

	// need up date this here to get correct
	ms_GuiColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_UiColor, true));

	// 设置卡片加载背景时会重入加载界面，返回后还需继续关闭外层裁剪。
	CUiScopedClipSuspend ClipScope(Ui());
	Ui()->MapScreen();

	if(GameClient()->m_MenuBackground.IsLoading())
	{
		// 背景未就绪时本帧不呈现：呈现就会把程序化背景（(none) 棋盘格）画出来，
		// 就是启动时看到的灰屏 / None 背景。上游在此直接 return，这里多一步推进——
		// 本地菜单背景图层是分帧初始化的，只跳过不推进会让加载永远走不完。
		GameClient()->m_MenuBackground.AdvanceLoading();
		// 运行时切主题时旧背景仍可绘制，菜单继续响应；只有启动阶段没有旧背景
		// 才跳过本帧，避免把程序化棋盘格当成主题画出来。
		if(!GameClient()->m_MenuBackground.CanRenderPrevious())
		{
			if(g_Config.m_QmGraphicsTrace >= 3)
				dbg_msg("ui/loading", "frame skip: menu background still loading");
			return;
		}
	}

	const CUIRect Screen = *Ui()->Screen();
	if(!GameClient()->m_MenuBackground.Render())
	{
		if(g_Config.m_QmGraphicsTrace >= 3)
			dbg_msg("ui/loading", "frame fallback: menu background unavailable, drawing procedural background");
		RenderBackground();
	}
	Ui()->BeginBackgroundFrame();
	LoadingRenderTimer.m_BackgroundDone = time_get_nanoseconds().count();

	m_LoadingState.m_LastRender = Now;

	CUIRect Box;
	Screen.Margin(QmUiCenteredMargin(Screen, 160.0f, 320.0f, 180.0f), &Box);

	Graphics()->TextureClear();
	Box.Draw(ColorRGBA(0.0f, 0.0f, 0.0f, 0.5f), IGraphics::CORNER_ALL, ui_token::radius::CARD);
	Box.Margin(20.0f, &Box);

	CUIRect Label;
	Box.HSplitTop(24.0f, &Label, &Box);
	Ui()->DoLabel(&Label, pCaption, 24.0f, TEXTALIGN_MC);

	Box.HSplitTop(20.0f, nullptr, &Box);
	Box.HSplitTop(24.0f, &Label, &Box);
	Ui()->DoLabel(&Label, pContent, 20.0f, TEXTALIGN_MC);

	if(Progress.has_value())
	{
		CUIRect ProgressBar;
		Box.HSplitBottom(30.0f, &Box, nullptr);
		Box.HSplitBottom(25.0f, &Box, &ProgressBar);
		ProgressBar.VMargin(20.0f, &ProgressBar);
		// 加载条保持原版绘制：不带跑图进度条的圆形光晕与 Tee。
		Ui()->RenderProgressBar(ProgressBar, std::clamp(Progress.value(), 0.0f, 1.0f));
	}

	Graphics()->SetColor(1.0, 1.0, 1.0, 1.0);
	LoadingRenderTimer.m_UiDone = time_get_nanoseconds().count();

	if(g_Config.m_QmGraphicsTrace >= 3)
		dbg_msg("ui/loading", "loading frame presented: progress=%.2f", Progress.has_value() ? Progress.value() : -1.0f);

	GameClient()->UpdateAndSwapClient();
	LoadingRenderTimer.m_PresentDone = time_get_nanoseconds().count();
}

void CMenus::RenderLoading(const char *pCaption, const char *pContent, int IncreaseCounter)
{
	const int CurLoadRenderCount = m_LoadingState.m_Current;
	m_LoadingState.m_Current += IncreaseCounter;
	dbg_assert(m_LoadingState.m_Current <= m_LoadingState.m_Total, "Invalid progress for RenderLoading");
	RenderLoadingDirect(pCaption, pContent, m_LoadingState.m_Total > 0 ? std::make_optional(CurLoadRenderCount / (float)m_LoadingState.m_Total) : std::nullopt);
}

void CMenus::FinishLoading()
{
	m_LoadingState.m_Current = 0;
	m_LoadingState.m_Total = 0;
}

void CMenus::RenderNews(CUIRect MainView) const
{
	GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_NEWS);

	g_Config.m_UiUnreadNews = false;

	MainView.Draw(ms_ColorTabbarActive, IGraphics::CORNER_B, ui_token::radius::CARD);

	MainView.HSplitTop(10.0f, nullptr, &MainView);
	MainView.VSplitLeft(10.0f, nullptr, &MainView);

	CUIRect Label;

	const char *pStr = Client()->News();
	char aLine[256];
	while((pStr = str_next_token(pStr, "\n", aLine, sizeof(aLine))))
	{
		const int Len = str_length(aLine);
		if(Len > 0 && aLine[0] == '|' && aLine[Len - 1] == '|')
		{
			MainView.HSplitTop(30.0f, &Label, &MainView);
			aLine[Len - 1] = '\0';
			Ui()->DoLabel(&Label, aLine + 1, 20.0f, TEXTALIGN_ML);
		}
		else
		{
			MainView.HSplitTop(20.0f, &Label, &MainView);
			Ui()->DoLabel(&Label, aLine, 15.f, TEXTALIGN_ML);
		}
	}
}

void CMenus::RenderStatistics(CUIRect MainView)
{
	// 统计数据和收藏地图是同一个工作区：背景停在收藏地图那一站，切页签时运镜不跳。
	GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_BROWSER_FAVORITES);

	// 外间距和页签条直接取收藏地图页那套工作区度量：页签宽度、离顶部导航的距离、
	// 与下方内容的间距都和其它页签页一致，卡片也铺到同一条内容线上。
	// 外缩并入 MainView 的全局安全区（与服务器列表面板同一条基线），不再各页自缩一圈。
	const QmMapHistoryUi::SWorkspaceMetrics StatisticsWorkspace = QmMapHistoryUi::WorkspaceMetrics(MainView.h);
	CUIRect Window = MainView;

	// 与收藏地图页共用的工作区页签：贴在内容顶端、离顶部导航和其它页面同一条基线，
	// 且不随统计内容滚动；统计数据是第 4 个页签，点其它页签直接跳回收藏地图。
	{
		CUIRect WorkspaceTabs = Window;
		WorkspaceTabs.h = StatisticsWorkspace.m_TabHeight;
		const int PickedWorkspaceTab = DoMapWorkspaceTabs(WorkspaceTabs, StatisticsWorkspace.m_TabHeight * 0.20f, QmBrowserWorkspace::TAB_STATISTICS, ui_token::settings::TAB_FONT_SIZE);
		if(PickedWorkspaceTab >= 0 && PickedWorkspaceTab < QmBrowserWorkspace::TAB_STATISTICS)
			SetMenuPage(PAGE_FAVORITE_MAPS);
		Window.HSplitTop(StatisticsWorkspace.m_TabHeight + StatisticsWorkspace.m_SectionGap, nullptr, &Window);
	}

	static CScrollRegion s_StatisticsScrollRegion;
	CScrollRegionParams StatisticsScrollParams = QmScrollRegionParamsForSize(EQmScrollSize::MEDIUM);
	StatisticsScrollParams.m_HideScrollbar = true;
	vec2 StatisticsScrollOffset;
	s_StatisticsScrollRegion.Begin(&Window, &StatisticsScrollOffset, &StatisticsScrollParams);
	Window.y += StatisticsScrollOffset.y;

	// 页面标题由顶部导航页签承担，这里不再重复大标题，内容直接从卡片行开始。
	CUIRect Content = Window;
	const auto &vLocalModeStats = GameClient()->m_QmClient.QmClientLocalModeStats();
	std::vector<SQmClientLocalModeStats> vModeStats;
	std::vector<int64_t> vDominantPlaytimes;
	std::vector<int> vDominantMaps;
	for(const SQmClientLocalModeStats &Stats : vLocalModeStats)
	{
		auto It = std::find_if(vModeStats.begin(), vModeStats.end(), [&Stats](const SQmClientLocalModeStats &Existing) {
			return str_comp_nocase(Existing.m_GameMode.c_str(), Stats.m_GameMode.c_str()) == 0 &&
			       Existing.m_CommunityId == Stats.m_CommunityId && Existing.m_IsAxiom == Stats.m_IsAxiom;
		});
		if(It == vModeStats.end())
		{
			vModeStats.push_back(Stats);
			vDominantPlaytimes.push_back(std::max<int64_t>(0, Stats.m_PlaytimeSeconds));
			vDominantMaps.push_back(std::max(0, Stats.m_Maps));
			continue;
		}
		const size_t Index = static_cast<size_t>(It - vModeStats.begin());
		It->m_Maps = SaturatingAdd(It->m_Maps, Stats.m_Maps);
		It->m_Score = SaturatingAdd(It->m_Score, Stats.m_Score);
		It->m_PlaytimeSeconds = SaturatingAdd(It->m_PlaytimeSeconds, Stats.m_PlaytimeSeconds);
		const int64_t CandidatePlaytime = std::max<int64_t>(0, Stats.m_PlaytimeSeconds);
		const int CandidateMaps = std::max(0, Stats.m_Maps);
		if(CandidatePlaytime > vDominantPlaytimes[Index] || (CandidatePlaytime == vDominantPlaytimes[Index] && CandidateMaps > vDominantMaps[Index]))
		{
			It->m_CommunityId = Stats.m_CommunityId;
			It->m_IsAxiom = Stats.m_IsAxiom;
			vDominantPlaytimes[Index] = CandidatePlaytime;
			vDominantMaps[Index] = CandidateMaps;
		}
	}

	const int FinishedMaps = GameClient()->m_QmClient.QmDdnetTotalFinishes();
	const char *pPlayerName = GameClient()->m_QmClient.QmDdnetPlayerName();
	if(!pPlayerName || pPlayerName[0] == '\0')
		pPlayerName = g_Config.m_PlayerName;
	const bool AxiomCommunity = GameClient()->m_QmAxiomAutoLogin.IsAxiomCommunity();
	bool HasLocalAxiomGores = false;
	for(const SQmClientLocalModeStats &Stats : vModeStats)
	{
		if(IsStatsGoresMode(Stats.m_GameMode) && (Stats.m_IsAxiom || str_find_nocase(Stats.m_CommunityId.c_str(), "axiom") != nullptr))
		{
			HasLocalAxiomGores = true;
			break;
		}
	}
	const SQmAxiomPlayerResult *pAxiomResult = pPlayerName && pPlayerName[0] != '\0' ? GameClient()->m_QmAxiomScores.GetResult(pPlayerName) : nullptr;
	const bool ShowAxiomGores = QmStatisticsShouldShowAxiomGores(HasLocalAxiomGores, AxiomCommunity, pAxiomResult != nullptr);
	if(ShowAxiomGores && pPlayerName && pPlayerName[0] != '\0')
	{
		GameClient()->m_QmAxiomScores.EnsureQueried(pPlayerName);
		pAxiomResult = GameClient()->m_QmAxiomScores.GetResult(pPlayerName);
	}
	const std::vector<SQmDdStatsGameType> *pDdStatsGameTypes = pPlayerName && pPlayerName[0] != '\0' ? GameClient()->m_QmAxiomScores.GetDdStatsGameTypes(pPlayerName) : nullptr;
	if(pDdStatsGameTypes)
	{
		for(const SQmDdStatsGameType &GameType : *pDdStatsGameTypes)
		{
			auto It = std::find_if(vModeStats.begin(), vModeStats.end(), [&GameType](const SQmClientLocalModeStats &Stats) {
				return str_comp_nocase(Stats.m_GameMode.c_str(), GameType.m_Name.c_str()) == 0 && Stats.m_CommunityId == "ddstats";
			});
			if(It == vModeStats.end())
			{
				SQmClientLocalModeStats Stats;
				Stats.m_GameMode = GameType.m_Name;
				Stats.m_CommunityId = "ddstats";
				Stats.m_PlaytimeSeconds = GameType.m_PlayTimeSeconds;
				vModeStats.push_back(std::move(Stats));
			}
			else
			{
				// DDStats 是远程模式时长的权威来源；不能用 max 保留
				// 可能已经异常膨胀的本地累计值。
				It->m_PlaytimeSeconds = GameType.m_PlayTimeSeconds;
				It->m_CommunityId = "ddstats";
				It->m_IsAxiom = false;
			}
		}
	}
	const SQmAxiomModeResult *pAxiomGoresResult = pAxiomResult ? &pAxiomResult->Mode(EQmAxiomMode::GORES) : nullptr;
	// READY 只是状态，不能单独证明聚合分数已经写入。只用完整数据替换本地 Gores 统计，
	// 避免缓存/失败路径留下 READY 时把地图数、时长和表现分误显示成 0。
	const bool HasAxiomGoresStats = pAxiomGoresResult && pAxiomGoresResult->m_HasData && pAxiomGoresResult->m_Status == EQmAxiomScoreStatus::READY;
	if(ShowAxiomGores)
	{
		auto It = std::find_if(vModeStats.begin(), vModeStats.end(), [](const SQmClientLocalModeStats &Stats) {
			return IsStatsGoresMode(Stats.m_GameMode) && Stats.m_IsAxiom;
		});
		if(It == vModeStats.end())
		{
			SQmClientLocalModeStats Stats;
			Stats.m_GameMode = "Gores";
			Stats.m_CommunityId = "axiom";
			Stats.m_IsAxiom = true;
			vModeStats.push_back(std::move(Stats));
		}
		else
		{
			It->m_CommunityId = "axiom";
			It->m_IsAxiom = true;
		}
	}
	const int64_t RemoteDdnetPlaytimeHours = GameClient()->m_QmClient.QmDdnetPlaytimeHours();
	if(FinishedMaps >= 0 || RemoteDdnetPlaytimeHours >= 0)
	{
		auto It = std::find_if(vModeStats.begin(), vModeStats.end(), [](const SQmClientLocalModeStats &Stats) {
			return IsStatsDDraceMode(Stats.m_GameMode);
		});
		if(It == vModeStats.end())
		{
			SQmClientLocalModeStats Stats;
			Stats.m_GameMode = "DDraceNetwork";
			Stats.m_CommunityId = "ddnet";
			vModeStats.push_back(std::move(Stats));
		}
	}
	// 本地 DDrace 条目按服务器社区分条，DDStats 游戏类型又会追加同名条目；
	// 而 DDrace 行的展示数据只有官方 DDNet 聚合一份。先把所有 DDrace 变体
	// 折叠成单条，避免图例、饼图和顶部总时长出现多条相同的「DDraceNetwork · DDNet」。
	// 折叠必须区分权威来源：DDStats 追加的条目是远程模式时长，本地分社区累计
	// 只是本机记录，两者混在一起累加会让权威值虚高（实测叠加本地 3 万秒）。
	QmCollapseModeEntriesWithAuthority(vModeStats, [](const SQmClientLocalModeStats &Stats) { return IsStatsDDraceMode(Stats.m_GameMode); }, [](const SQmClientLocalModeStats &Stats) { return Stats.m_CommunityId == "ddstats"; });
	// Gores 同理：本地按社区分条、DDStats 追加与 Axiom 占位可以并存，
	// 超量截断时甚至可能选入两条 Gores。折叠成单条；任一来源带 Axiom
	// 身份时保留该身份，保证官方 Axiom 数据仍能覆盖这一行。
	bool HasAxiomGoresEntry = false;
	for(const SQmClientLocalModeStats &Stats : vModeStats)
	{
		if(IsStatsGoresMode(Stats.m_GameMode) && Stats.m_IsAxiom)
			HasAxiomGoresEntry = true;
	}
	if(QmCollapseModeEntriesWithAuthority(vModeStats, [](const SQmClientLocalModeStats &Stats) { return IsStatsGoresMode(Stats.m_GameMode); }, [](const SQmClientLocalModeStats &Stats) {
		   // 只认 DDStats：上面的 ShowAxiomGores 块会把本地 Gores 条目的
		   // community_id 改写成 "axiom"，与远程权威同标识，不能用来判定权威。
		   // Gores 的最终数值由后面的 ResolveQmStatisticsModeDisplay 用
		   // Axiom 完整数据覆盖，这里只需保证 DDStats 值不被本地累加污染。
		   return Stats.m_CommunityId == "ddstats"; }) && HasAxiomGoresEntry)
	{
		auto It = std::find_if(vModeStats.begin(), vModeStats.end(), [](const SQmClientLocalModeStats &Stats) {
			return IsStatsGoresMode(Stats.m_GameMode);
		});
		if(It != vModeStats.end())
		{
			It->m_CommunityId = "axiom";
			It->m_IsAxiom = true;
		}
	}
	for(SQmClientLocalModeStats &Stats : vModeStats)
	{
		const bool IsGores = IsStatsGoresMode(Stats.m_GameMode);
		const bool IsDdnet = IsStatsDDraceMode(Stats.m_GameMode);
		const SQmStatisticsModeDisplay Display = ResolveQmStatisticsModeDisplay(
			Stats.m_Maps,
			Stats.m_PlaytimeSeconds,
			IsGores && Stats.m_IsAxiom && ShowAxiomGores,
			HasAxiomGoresStats,
			HasAxiomGoresStats ? pAxiomGoresResult->m_Score.m_TotalMapsCompleted : 0,
			HasAxiomGoresStats ? pAxiomGoresResult->m_Score.m_TotalPlayTime : 0,
			IsDdnet,
			FinishedMaps,
			IsDdnet ? GameClient()->m_QmClient.QmDdnetPlaytimeHours() : -1);
		Stats.m_Maps = Display.m_Maps;
		Stats.m_PlaytimeSeconds = Display.m_PlaytimeSeconds;
	}
	// 顶部 Play time 使用完整远程模式集合计算，不能依赖下面为 UI
	// 截断到最多 5 项的 vDisplayModeStats。
	int64_t RemotePlaytimeSeconds = 0;
	bool HasRemotePlaytime = false;
	for(const SQmClientLocalModeStats &Stats : vModeStats)
	{
		const bool IsRemoteDDrace = IsStatsDDraceMode(Stats.m_GameMode) && RemoteDdnetPlaytimeHours >= 0;
		const bool IsRemoteGores = IsStatsGoresMode(Stats.m_GameMode) && Stats.m_IsAxiom && HasAxiomGoresStats;
		const bool IsRemoteDdStatsMode = Stats.m_CommunityId == "ddstats";
		if(IsRemoteDDrace || IsRemoteGores || IsRemoteDdStatsMode)
		{
			RemotePlaytimeSeconds = SaturatingAdd(RemotePlaytimeSeconds, std::max<int64_t>(0, Stats.m_PlaytimeSeconds));
			HasRemotePlaytime = true;
		}
	}
	std::vector<SQmClientLocalModeStats> vSortedModeStats = std::move(vModeStats);
	std::stable_sort(vSortedModeStats.begin(), vSortedModeStats.end(), [](const SQmClientLocalModeStats &Left, const SQmClientLocalModeStats &Right) {
		if(Left.m_Maps != Right.m_Maps)
			return Left.m_Maps > Right.m_Maps;
		return Left.m_PlaytimeSeconds > Right.m_PlaytimeSeconds;
	});
	std::vector<SQmClientLocalModeStats> vDisplayModeStats;
	if(vSortedModeStats.size() <= 5)
		vDisplayModeStats = std::move(vSortedModeStats);
	else
	{
		std::vector<bool> Selected(vSortedModeStats.size(), false);
		for(size_t Index = 0; Index < 4; ++Index)
			Selected[Index] = true;
		for(size_t Index = 4; Index < vSortedModeStats.size(); ++Index)
		{
			if(!IsStatsGoresMode(vSortedModeStats[Index].m_GameMode))
				continue;
			Selected[3] = false;
			Selected[Index] = true;
			break;
		}
		for(size_t Index = 0; Index < vSortedModeStats.size(); ++Index)
			if(Selected[Index])
				vDisplayModeStats.push_back(vSortedModeStats[Index]);
		SQmClientLocalModeStats Other;
		Other.m_GameMode = "__other__";
		for(size_t Index = 0; Index < vSortedModeStats.size(); ++Index)
		{
			if(Selected[Index])
				continue;
			Other.m_Maps = SaturatingAdd(Other.m_Maps, maximum(0, vSortedModeStats[Index].m_Maps));
			Other.m_PlaytimeSeconds = SaturatingAdd(Other.m_PlaytimeSeconds, maximum<int64_t>(0, vSortedModeStats[Index].m_PlaytimeSeconds));
		}
		vDisplayModeStats.push_back(std::move(Other));
	}

	// 首次查询时缓存条目可能刚建立，不能再用 pAxiomResult 非空来判定「同步中」，
	// 否则搜索请求在飞时按钮仍显示「同步远程统计」，用户以为没在同步。
	const bool AxiomStatsFetching = ShowAxiomGores && pPlayerName && pPlayerName[0] != '\0' && GameClient()->m_QmAxiomScores.IsFetchingPlayer(pPlayerName);
	const bool AxiomStatsFailed = ShowAxiomGores && pPlayerName && pPlayerName[0] != '\0' && GameClient()->m_QmAxiomScores.IsPlayerFailed(pPlayerName);
	const bool AxiomGoresMode = ShowAxiomGores;

	// 客户端打开时长只代表本次客户端进程的实际运行时间，不使用远程
	// QmClient open_seconds 或服务器时间校正。
	const int64_t ClientOpenSeconds = static_cast<int64_t>(std::max(0.0f, Client()->LocalTime()));

	// 顶部「游玩时间」只汇总主要 ID 的远程统计；本地其它模式时长
	// 仅用于模式分布，不混入远程账号总时长。
	const int64_t ServerPlaytimeSeconds = RemotePlaytimeSeconds;

	char aClientOpenTime[64];
	char aServerPlaytime[64];
	FormatStatsPlaytime(ClientOpenSeconds, false, aClientOpenTime, sizeof(aClientOpenTime));

	const bool DdnetStatsFetching = GameClient()->m_QmClient.QmDdnetStatsIsFetching();
	const bool DdnetStatsFailed = GameClient()->m_QmClient.QmDdnetStatsLastRequestFailed();
	const bool StatisticsFetching = GameClient()->m_QmClient.QmStatisticsIsFetching() || AxiomStatsFetching;
	const bool StatisticsFailed = GameClient()->m_QmClient.QmStatisticsLastRequestFailed() || AxiomStatsFailed;
	// 远程统计失败时数值位只留一个破折号：占位词放在数值位上比空着更碍眼，
	// 失败原因统一到右下角「统计说明」里交代，那里有「不可用（失败）」和上次成功时间。
	const char *pDdnetStatsUnavailableText = DdnetStatsFailed ? "—" : Localize("Loading");
	// 时长口径在整页保持一致：顶部总时长和模式圆环/图例共用「按小时显示」开关。
	static bool s_ShowTotalHours = true;
	if(HasRemotePlaytime)
		FormatStatsPlaytime(ServerPlaytimeSeconds, s_ShowTotalHours, aServerPlaytime, sizeof(aServerPlaytime));
	else
		str_copy(aServerPlaytime, pDdnetStatsUnavailableText, sizeof(aServerPlaytime));

	char aFinishedMapsText[32];
	if(FinishedMaps >= 0)
		str_format(aFinishedMapsText, sizeof(aFinishedMapsText), "%d", FinishedMaps);
	else
		str_copy(aFinishedMapsText, pDdnetStatsUnavailableText, sizeof(aFinishedMapsText));

	const char *pFavoritePartner = GameClient()->m_QmClient.QmDdnetFavoritePartner();
	char aFavoriteFriendText[160];
	if(pFavoritePartner && pFavoritePartner[0] != '\0')
		str_copy(aFavoriteFriendText, pFavoritePartner, sizeof(aFavoriteFriendText));
	else
		str_copy(aFavoriteFriendText, pDdnetStatsUnavailableText, sizeof(aFavoriteFriendText));

	std::unordered_map<std::string, int> aOnlineFriendCounts;
	for(int ServerIndex = 0; ServerIndex < ServerBrowser()->NumSortedServers(); ++ServerIndex)
	{
		const CServerInfo *pServerInfo = ServerBrowser()->SortedGet(ServerIndex);
		if(pServerInfo == nullptr)
			continue;

		for(const CServerInfo::CClient &ClientInfo : pServerInfo->m_vClients)
		{
			if(ClientInfo.m_FriendState != IFriends::FRIEND_PLAYER)
				continue;

			std::string Key(ClientInfo.m_aName);
			Key.push_back('\x1f');
			Key.append(ClientInfo.m_aClan);
			++aOnlineFriendCounts[Key];
		}
	}

	const int TotalFriends = GameClient()->Friends()->NumFriends();
	const int OnlineFriends = static_cast<int>(aOnlineFriendCounts.size());

	char aPointsText[32];
	if(GameClient()->m_QmClient.QmDdnetPoints() >= 0)
		str_format(aPointsText, sizeof(aPointsText), "%" PRId64, GameClient()->m_QmClient.QmDdnetPoints());
	else
		str_copy(aPointsText, pDdnetStatsUnavailableText, sizeof(aPointsText));

	char aFriendsText[32];
	str_format(aFriendsText, sizeof(aFriendsText), "%d", TotalFriends);

	char aOnlineFriendsText[32];
	str_format(aOnlineFriendsText, sizeof(aOnlineFriendsText), "%d", OnlineFriends);

	char aFinishSourceText[32];
	str_copy(aFinishSourceText, Localize("Official"), sizeof(aFinishSourceText));

	auto RenderStatCard = [this](const CUIRect &Rect, const char *pTitle, const char *pValue, const char *pHint) {
		Rect.Draw(ColorRGBA(0.0f, 0.0f, 0.0f, 0.30f), IGraphics::CORNER_ALL, ui_token::radius::BASE);
		CUIRect Inner = Rect;
		Inner.Margin(10.0f, &Inner);

		CUIRect Title, Value, Hint;
		Inner.HSplitTop(16.0f, &Title, &Inner);
		Ui()->DoLabel(&Title, pTitle, 12.0f, TEXTALIGN_ML);

		Inner.HSplitTop(4.0f, nullptr, &Inner);
		Inner.HSplitTop(30.0f, &Value, &Inner);
		SLabelProperties ValueProps;
		ValueProps.m_MaxWidth = static_cast<int>(Value.w);
		Ui()->DoLabel(&Value, pValue, 18.0f, TEXTALIGN_ML, ValueProps);

		if(pHint != nullptr && pHint[0] != '\0')
		{
			Inner.HSplitTop(2.0f, nullptr, &Inner);
			Inner.HSplitTop(14.0f, &Hint, &Inner);
			SLabelProperties HintProps;
			HintProps.m_MaxWidth = static_cast<int>(Hint.w);
			Ui()->DoLabel(&Hint, pHint, 11.0f, TEXTALIGN_ML, HintProps);
		}
	};

	CUIRect TopCards;
	const int TopCardColumns = Content.w >= 700.0f ? 4 : 2;
	const int TopCardRows = (4 + TopCardColumns - 1) / TopCardColumns;
	const float TopCardsHeight = TopCardRows == 1 ? 74.0f : 158.0f;
	Content.HSplitTop(TopCardsHeight, &TopCards, &Content);
	const float CardGap = 8.0f;
	const float CardWidth = (TopCards.w - CardGap * (TopCardColumns - 1)) / TopCardColumns;
	for(int CardIndex = 0; CardIndex < 4; ++CardIndex)
	{
		const int Column = CardIndex % TopCardColumns;
		const int Row = CardIndex / TopCardColumns;
		CUIRect Card = TopCards;
		Card.x += Column * (CardWidth + CardGap);
		Card.y += Row * (TopCards.h + CardGap) / TopCardRows;
		Card.w = CardWidth;
		Card.h = (TopCards.h - CardGap * (TopCardRows - 1)) / TopCardRows;
		// 远程统计失败且没有缓存值时，卡片数值位留破折号，下面用一句「失败」说明来源，不让占位词顶在数值位。
		const char *pDdnetCardHint = DdnetStatsFailed ? Localize("Failed") : nullptr;
		if(CardIndex == 0)
			RenderStatCard(Card, Localize("Client uptime"), aClientOpenTime, nullptr);
		else if(CardIndex == 1)
			RenderStatCard(Card, Localize("Play time"), aServerPlaytime, DdnetStatsFailed && !HasRemotePlaytime ? pDdnetCardHint : nullptr);
		else if(CardIndex == 2)
			RenderStatCard(Card, Localize("Finished maps"), aFinishedMapsText, FinishedMaps < 0 ? pDdnetCardHint : nullptr);
		else
			RenderStatCard(Card, Localize("Favorite friend"), aFavoriteFriendText, aFavoriteFriendText[0] == 0 || str_comp(aFavoriteFriendText, "—") == 0 ? pDdnetCardHint : nullptr);
	}

	Content.HSplitTop(6.0f, nullptr, &Content);

	CUIRect ModePanel, ModeRest;
	// 统计卡按参考图改成「圆环 + 分组用量表 + 右侧纵向操作列」三段式：
	// 表头和行高固定，面板高度只随模式数量伸缩，圆环、表格和三枚按钮始终共用一条中线。
	const float StatsTableHeaderHeight = 22.0f;
	const float StatsTableRowHeight = 30.0f;
	const float StatsPanelPadding = 14.0f;
	const float StatsPanelHeaderHeight = 28.0f;
	const float StatsTableHeight = StatsTableHeaderHeight + StatsTableRowHeight * static_cast<float>(vDisplayModeStats.size());
	// 下限按表头 + 5 行 + 内边距的实际需要给，页签行占用的高度从这里让出来，避免底部卡片被推出可视区。
	const float ModePanelHeight = std::clamp(StatsTableHeight + StatsPanelPadding * 2.0f + StatsPanelHeaderHeight + 16.0f, 246.0f, 470.0f);
	Content.HSplitTop(ModePanelHeight, &ModePanel, &ModeRest);
	// 先铺 1px 描边再画内层填充：深色页面里纯半透明卡片会和背景糊成一片，加一圈细边才分得开。
	ModePanel.Draw(ui_token::color::BORDER_SUBTLE, IGraphics::CORNER_ALL, ui_token::radius::CARD);
	CUIRect ModePanelFill = ModePanel;
	ModePanelFill.Margin(1.0f, &ModePanelFill);
	ModePanelFill.Draw(ColorRGBA(0.0f, 0.0f, 0.0f, 0.23f), IGraphics::CORNER_ALL, ui_token::radius::CARD);
	ModePanel.Margin(StatsPanelPadding, &ModePanel);
	CUIRect ModeTitle, ModeBody;
	ModePanel.HSplitTop(StatsPanelHeaderHeight, &ModeTitle, &ModeBody);
	ModeBody.HSplitTop(10.0f, nullptr, &ModeBody);
	Ui()->DoLabel(&ModeTitle, Localize("Local game mode statistics"), ui_token::font::TITLE, TEXTALIGN_ML);

	// 操作按钮放卡片右侧：纵向首尾贴边、中间居中，间距按 space-between 均分，
	// 不再和图例抢标题行的宽度。
	const float ActionColumnWidth = std::clamp(ModeBody.w * 0.2f, 128.0f, 168.0f);
	CUIRect BodyMain, ActionColumn;
	ModeBody.VSplitRight(ActionColumnWidth, &BodyMain, &ActionColumn);
	BodyMain.VSplitRight(16.0f, &BodyMain, nullptr);
	const float ActionButtonHeight = std::clamp(ActionColumn.h / 6.0f, 26.0f, 34.0f);
	CUIRect ActionTop = ActionColumn;
	CUIRect ActionMiddle = ActionColumn;
	CUIRect ActionBottom = ActionColumn;
	ActionTop.h = ActionMiddle.h = ActionBottom.h = ActionButtonHeight;
	ActionMiddle.y = ActionColumn.y + (ActionColumn.h - ActionButtonHeight) * 0.5f;
	ActionBottom.y = ActionColumn.y + ActionColumn.h - ActionButtonHeight;
	// 三枚操作按钮直接走菜单通用按钮面（DoButton_Menu + 胶囊端头），
	// 和页面底部链接按钮同一套底色/描边/选中态，不再自绘。
	// 统计页整页的可点元素（操作按钮、概览行、表格悬浮行）统一为胶囊：这一页
	// 行高固定且都远宽于高，圆角矩形会和胶囊圆环/胶囊链接按钮混在一条竖线上。
	const char *pRefreshStatsLabel = StatisticsFetching ? Localize("Syncing remote stats") : (StatisticsFailed ? Localize("Retry remote stats") : Localize("Sync remote stats"));
	static CButtonContainer s_StatisticsRefreshButton;
	const bool RefreshStats = DoButton_Menu(&s_StatisticsRefreshButton, pRefreshStatsLabel, 0, &ActionTop, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, ui_token::radius::PILL, 0.0f, ColorRGBA(1.0f, 1.0f, 1.0f, 0.5f), nullptr, 12.0f) != 0;
	static CButtonContainer s_StatisticsUseCurrentNameButton;
	const bool UseCurrentName = DoButton_Menu(&s_StatisticsUseCurrentNameButton, Localize("Use current name"), 0, &ActionMiddle, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, ui_token::radius::PILL, 0.0f, ColorRGBA(1.0f, 1.0f, 1.0f, 0.5f), nullptr, 12.0f) != 0;
	static CButtonContainer s_TotalHoursButton;
	if(DoButton_Menu(&s_TotalHoursButton, Localize("Total hours"), s_ShowTotalHours ? 1 : 0, &ActionBottom, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, ui_token::radius::PILL, 0.0f, ColorRGBA(1.0f, 1.0f, 1.0f, 0.5f), nullptr, 12.0f))
		s_ShowTotalHours = !s_ShowTotalHours;

	const float ChartRadius = std::clamp(minimum(BodyMain.h * 0.40f, BodyMain.w * 0.24f), 44.0f, 92.0f);
	// 环厚对齐参考图：内径约为外径的 0.62，环本身才是画面主体，而不是一条细描边。
	const float ChartInnerRadius = ChartRadius * 0.62f;
	const vec2 ChartCenter(BodyMain.x + ChartRadius + 4.0f, BodyMain.y + BodyMain.h * 0.5f);
	// 分类色板对齐参考图的高饱和紫 / 蓝 / 青绿 / 红 / 靛 / 天蓝，顺序固定，图例与圆环同源。
	const ColorRGBA aModeColors[] = {
		ColorRGBA(0.545f, 0.486f, 0.965f, 1.0f), // 紫
		ColorRGBA(0.357f, 0.616f, 0.976f, 1.0f), // 蓝
		ColorRGBA(0.184f, 0.749f, 0.623f, 1.0f), // 青绿
		ColorRGBA(0.941f, 0.416f, 0.416f, 1.0f), // 红
		ColorRGBA(0.424f, 0.424f, 0.941f, 1.0f), // 靛
		ColorRGBA(0.290f, 0.749f, 0.929f, 1.0f), // 天蓝
	};
	int64_t TotalMaps = 0;
	int64_t TotalModePlaytime = 0;
	for(const auto &Stats : vDisplayModeStats)
	{
		TotalMaps += maximum(0, Stats.m_Maps);
		TotalModePlaytime = SaturatingAdd(TotalModePlaytime, maximum<int64_t>(0, Stats.m_PlaytimeSeconds));
	}
	// DDStats 的原图按各模式累计游玩时间分配比例；只有没有任何时长时才退回地图数。
	const bool ChartUsesMaps = TotalModePlaytime <= 0 && TotalMaps > 0;
	const int64_t TotalChartWeight = ChartUsesMaps ? TotalMaps : TotalModePlaytime;
	auto ModeSourceText = [&](const SQmClientLocalModeStats &Stats) {
		if(IsStatsGoresMode(Stats.m_GameMode) && AxiomGoresMode)
			return "Axiom";
		if(IsStatsDDraceMode(Stats.m_GameMode))
			return "DDNet";
		if(Stats.m_CommunityId == "ddstats")
			return "DDStats";
		return "";
	};
	auto FormatModeScore = [&](const SQmClientLocalModeStats &Stats, char *pBuf, size_t BufSize, bool Compact = false) {
		if(IsStatsGoresMode(Stats.m_GameMode))
		{
			if(!AxiomGoresMode)
			{
				pBuf[0] = '\0';
				return;
			}
			if(pAxiomGoresResult && pAxiomGoresResult->m_HasData && pAxiomGoresResult->m_Status == EQmAxiomScoreStatus::READY)
			{
				// Axiom 的 points 是总积分；performance_points 是单独的表现分。
				// 表格列只放两个数字，完整标签留给悬浮提示，避免长文本挤占列宽。
				if(Compact)
					str_format(pBuf, BufSize, "%" PRId64 " · %" PRId64, pAxiomGoresResult->m_Score.m_Points, pAxiomGoresResult->m_Score.m_PerformancePoints);
				else
					str_format(pBuf, BufSize, "%s: %" PRId64 " · %s: %" PRId64, Localize("Points"), pAxiomGoresResult->m_Score.m_Points, Localize("Performance points"), pAxiomGoresResult->m_Score.m_PerformancePoints);
			}
			else
			{
				EQmAxiomScoreStatus Status = EQmAxiomScoreStatus::NOT_REQUESTED;
				if(pAxiomResult && pAxiomResult->m_SearchStatus != EQmAxiomScoreStatus::READY)
					Status = pAxiomResult->m_SearchStatus;
				else if(pAxiomGoresResult)
					Status = pAxiomGoresResult->m_Status;
				// 失败时带出具体原因（超时 / 非 200 / 解析错误），避免只显示笼统的失败态。
				const char *pDetail = nullptr;
				if(pAxiomResult && Status == pAxiomResult->m_SearchStatus && !pAxiomResult->m_SearchErrorDetail.empty())
					pDetail = pAxiomResult->m_SearchErrorDetail.c_str();
				else if(pAxiomGoresResult && !pAxiomGoresResult->m_ErrorDetail.empty())
					pDetail = pAxiomGoresResult->m_ErrorDetail.c_str();
				if(pDetail)
					str_format(pBuf, BufSize, "%s (%s)", AxiomStatsStatusText(Status), pDetail);
				else
					str_copy(pBuf, AxiomStatsStatusText(Status), BufSize);
			}
			return;
		}
		if(IsStatsDDraceMode(Stats.m_GameMode))
		{
			const int64_t Points = GameClient()->m_QmClient.QmDdnetPoints();
			const int64_t PointsTotal = GameClient()->m_QmClient.QmDdnetPointsTotal();
			if(Points >= 0 && PointsTotal >= 0)
				str_format(pBuf, BufSize, "%" PRId64 "/%" PRId64, Points, PointsTotal);
			// 行内区分「查询中 / 查询失败 / 已成功但查无此人」，
			// 不能在名字不存在时永远显示加载中；查询在飞时优先显示加载中，
			// 避免此前查过别的名字成功就误标成暂无数据。
			else if(GameClient()->m_QmClient.QmDdnetStatsIsFetching())
				str_copy(pBuf, Localize("Loading"), BufSize);
			else if(GameClient()->m_QmClient.QmDdnetStatsLastRequestFailed())
				str_copy(pBuf, Localize("Failed"), BufSize);
			else if(GameClient()->m_QmClient.QmDdnetStatsSucceededOnce())
				str_copy(pBuf, Localize("Unavailable"), BufSize);
			else
				str_copy(pBuf, Localize("Loading"), BufSize);
			return;
		}
		pBuf[0] = '\0';
	};
	auto FormatModeTooltip = [&](const SQmClientLocalModeStats &Stats, const char *pModeName, const char *pModeSource, const char *pDuration, char *pBuf, size_t BufSize) {
		char aScoreText[128];
		FormatModeScore(Stats, aScoreText, sizeof(aScoreText));
		if(aScoreText[0] && pModeSource[0])
			str_format(pBuf, BufSize, "%s: %s\n%s: %s\n%s: %d\n%s: %s\n%s: %s", Localize("Game mode"), pModeName, Localize("Server"), pModeSource, Localize("Maps finished"), Stats.m_Maps, Localize("Score earned"), aScoreText, Localize("Total play time"), pDuration);
		else if(aScoreText[0])
			str_format(pBuf, BufSize, "%s: %s\n%s: %d\n%s: %s\n%s: %s", Localize("Game mode"), pModeName, Localize("Maps finished"), Stats.m_Maps, Localize("Score earned"), aScoreText, Localize("Total play time"), pDuration);
		else if(pModeSource[0])
			str_format(pBuf, BufSize, "%s: %s\n%s: %s\n%s: %d\n%s: %s", Localize("Game mode"), pModeName, Localize("Server"), pModeSource, Localize("Maps finished"), Stats.m_Maps, Localize("Total play time"), pDuration);
		else
			str_format(pBuf, BufSize, "%s: %s\n%s: %d\n%s: %s", Localize("Game mode"), pModeName, Localize("Maps finished"), Stats.m_Maps, Localize("Total play time"), pDuration);
	};
	static char s_aModeTooltipText[5][512] = {};
	// 图例行悬浮要在画圆环之前算出来：命中某行时，对应圆弧也要抬起并描边。
	CUIRect Legend;
	BodyMain.VSplitLeft(ChartRadius * 2.0f + 28.0f, nullptr, &Legend);
	int HoveredLegendRow = -1;
	for(size_t Index = 0; Index < vDisplayModeStats.size(); ++Index)
	{
		CUIRect Row = Legend;
		Row.y += StatsTableHeaderHeight + Index * StatsTableRowHeight;
		Row.h = StatsTableRowHeight;
		if(Ui()->MouseInside(&Row))
			HoveredLegendRow = (int)Index;
	}
	int HoveredMode = -1;
	if(TotalChartWeight > 0)
	{
		float StartAngle = -pi / 2.0f;
		const vec2 MousePos(Ui()->MouseX(), Ui()->MouseY());
		const vec2 MouseDelta = MousePos - ChartCenter;
		const float MouseDistance = length(MouseDelta);
		float MouseAngle = std::atan2(MouseDelta.y, MouseDelta.x);
		if(MouseAngle < -pi / 2.0f)
			MouseAngle += 2.0f * pi;
		const bool UseProceduralRing = Graphics()->HasProceduralRing();
		const float RingThickness = ChartRadius - ChartInnerRadius;
		const float MidRadius = (ChartRadius + ChartInnerRadius) * 0.5f;
		const float CapRadius = RingThickness * 0.5f;
		// 段间细缝按环宽换算成角度：参考图的圆环是一整圈分色，段与段之间只有一道窄槽。
		// 占比极小的段最多让出 35% 的弧长，避免小分段被缝隙吃光。
		const float MaxGapAngle = std::clamp(RingThickness * 0.08f, 1.5f, 3.0f) / maximum(MidRadius, 1.0f);
		// 圆角端帽：端帽圆心比分段边界再向内收一个 CapAngle，圆弧补到边界正好对齐。
		const float CapAngle = std::asin(std::clamp(CapRadius / maximum(MidRadius, 1.0f), 0.0f, 1.0f));
		struct SStatsArc
		{
			int m_ModeIndex;
			float m_Start;
			float m_End;
			float m_NominalStart;
			float m_NominalEnd;
			bool m_Rounded;
			ColorRGBA m_Color;
		};
		SStatsArc aArcs[8];
		int ArcCount = 0;
		for(size_t Index = 0; Index < vDisplayModeStats.size() && ArcCount < (int)std::size(aArcs); ++Index)
		{
			const auto &Stats = vDisplayModeStats[Index];
			const int64_t ChartWeight = QmStatisticsChartWeight(Stats.m_Maps, Stats.m_PlaytimeSeconds, ChartUsesMaps);
			const float Sweep = 2.0f * pi * ChartWeight / (float)TotalChartWeight;
			if(Sweep <= 0.0f)
				continue;
			const float GapAngle = vDisplayModeStats.size() > 1 ? minimum(Sweep * 0.35f, MaxGapAngle) : 0.0f;
			const float ArcStart = StartAngle + GapAngle * 0.5f;
			const float ArcEnd = StartAngle + Sweep - GapAngle * 0.5f;
			// 太短的段放不下两枚端帽，保持平头，避免端帽盖到相邻分段。
			const bool Rounded = ArcEnd - ArcStart > CapAngle * 2.2f;
			aArcs[ArcCount].m_ModeIndex = static_cast<int>(Index);
			aArcs[ArcCount].m_Start = Rounded ? ArcStart + CapAngle : ArcStart;
			aArcs[ArcCount].m_End = Rounded ? ArcEnd - CapAngle : ArcEnd;
			aArcs[ArcCount].m_NominalStart = ArcStart;
			aArcs[ArcCount].m_NominalEnd = ArcEnd;
			aArcs[ArcCount].m_Rounded = Rounded;
			aArcs[ArcCount].m_Color = aModeColors[Index % std::size(aModeColors)];
			ArcCount++;
			if(MouseDistance >= ChartInnerRadius && MouseDistance <= ChartRadius && MouseAngle >= StartAngle && MouseAngle <= StartAngle + Sweep)
				HoveredMode = (int)Index;
			StartAngle += Sweep;
		}
		// 极坐标转直角坐标，端帽和悬停装饰环共用。
		auto StatsPolar = [&](float Radius, float Angle) {
			return vec2(ChartCenter.x + std::cos(Angle) * Radius, ChartCenter.y + std::sin(Angle) * Radius);
		};
		auto DrawStatsArcEnd = [&](float Radius, float Angle, const ColorRGBA &Color) {
			const vec2 Center = StatsPolar(MidRadius, Angle);
			if(UseProceduralRing)
			{
				IGraphics::SProceduralRingParams Params;
				Params.m_Rect = vec4(Center.x - Radius, Center.y - Radius, Radius * 2.0f, Radius * 2.0f);
				Params.m_Color = Color;
				Params.m_RingInnerRadius = 0.0f;
				Params.m_RingOuterRadius = 0.5f;
				Params.m_RingStartAngle = 0.0f;
				Params.m_RingEndAngle = 2.0f * pi;
				Params.m_Rotation = 0.0f;
				Graphics()->RenderProceduralRing(Params);
			}
			else
			{
				Graphics()->TextureClear();
				Graphics()->QuadsBegin();
				Graphics()->SetColor(Color);
				IGraphics::CFreeformItem aSectors[48];
				const int Segments = (int)std::size(aSectors);
				for(int Segment = 0; Segment < Segments; ++Segment)
					aSectors[Segment] = QmStatisticsRingSegment(Center, Radius, 0.0f, 2.0f * pi * Segment / Segments, 2.0f * pi * (Segment + 1) / Segments);
				Graphics()->QuadsDrawFreeform(aSectors, Segments);
				Graphics()->QuadsEnd();
			}
		};
		// 任意内外半径、任意角度的圆弧，悬停描边靠它把分段整体放大一圈。
		auto DrawStatsArcBand = [&](float InnerRadius, float OuterRadius, float StartAngleValue, float EndAngleValue, const ColorRGBA &Color) {
			if(UseProceduralRing)
			{
				IGraphics::SProceduralRingParams Params;
				Params.m_Rect = vec4(ChartCenter.x - OuterRadius, ChartCenter.y - OuterRadius, OuterRadius * 2.0f, OuterRadius * 2.0f);
				Params.m_Color = Color;
				Params.m_RingInnerRadius = maximum(0.0f, InnerRadius) / (OuterRadius * 2.0f);
				Params.m_RingOuterRadius = 0.5f;
				Params.m_RingStartAngle = StartAngleValue;
				Params.m_RingEndAngle = EndAngleValue;
				Params.m_Rotation = 0.0f;
				Graphics()->RenderProceduralRing(Params);
			}
			else
			{
				Graphics()->TextureClear();
				Graphics()->QuadsBegin();
				Graphics()->SetColor(Color);
				IGraphics::CFreeformItem aSectors[128];
				const float ArcSweep = EndAngleValue - StartAngleValue;
				const int Segments = std::clamp((int)std::ceil(ArcSweep * 20.0f), 1, (int)std::size(aSectors));
				const float Overlap = ArcSweep / Segments * 0.5f;
				for(int Segment = 0; Segment < Segments; ++Segment)
				{
					const float A0 = StartAngleValue + ArcSweep * Segment / Segments - (Segment > 0 ? Overlap : 0.0f);
					const float A1 = StartAngleValue + ArcSweep * (Segment + 1) / Segments + (Segment + 1 < Segments ? Overlap : 0.0f);
					aSectors[Segment] = QmStatisticsRingSegment(ChartCenter, OuterRadius, maximum(0.0f, InnerRadius), A0, A1);
				}
				Graphics()->QuadsDrawFreeform(aSectors, Segments);
				Graphics()->QuadsEnd();
			}
		};
		// 悬浮联动：圆环命中或对应图例行命中时，把这一段整体放大 2px 并描一圈白边，
		// 视觉上从环里抬起来；先画放大版，正常尺寸的分段随后压在上面留出外沿。
		const int HighlightedMode = HoveredMode >= 0 ? HoveredMode : HoveredLegendRow;
		const SStatsArc *pHighlightedArc = std::find_if(aArcs, aArcs + ArcCount, [HighlightedMode](const SStatsArc &Arc) { return Arc.m_ModeIndex == HighlightedMode; });
		if(pHighlightedArc != aArcs + ArcCount)
		{
			const SStatsArc &Arc = *pHighlightedArc;
			// 圆头分段按收口后的角度画，端帽半径同步放大：整段等比放大而不是换个方头。
			// 只放大、不描边，避免在圆环上多出一圈不属于数据的白线。没有圆头的细分段仍按真实角度画。
			const float BandStart = Arc.m_Rounded ? Arc.m_Start : Arc.m_NominalStart;
			const float BandEnd = Arc.m_Rounded ? Arc.m_End : Arc.m_NominalEnd;
			DrawStatsArcBand(ChartInnerRadius - 2.5f, ChartRadius + 2.5f, BandStart, BandEnd, Arc.m_Color);
			if(Arc.m_Rounded)
			{
				DrawStatsArcEnd(CapRadius + 2.0f, Arc.m_Start, Arc.m_Color);
				DrawStatsArcEnd(CapRadius + 2.0f, Arc.m_End, Arc.m_Color);
			}
		}
		if(!UseProceduralRing)
		{
			Graphics()->TextureClear();
			Graphics()->QuadsBegin();
			for(int ArcIndex = 0; ArcIndex < ArcCount; ++ArcIndex)
			{
				Graphics()->SetColor(aArcs[ArcIndex].m_Color);
				IGraphics::CFreeformItem aSectors[128];
				const float ArcSweep = aArcs[ArcIndex].m_End - aArcs[ArcIndex].m_Start;
				const int Segments = std::clamp((int)std::ceil(ArcSweep * 20.0f), 1, (int)std::size(aSectors));
				// 每片向两侧各多盖半片：相邻三角形共享的水平边会按填充规则漏出 1px 缝，
				// 圆环在正左/正右的水平轴上正好踩到这个缝，看起来就像被横着切了一刀。
				const float Overlap = ArcSweep / Segments * 0.5f;
				for(int Segment = 0; Segment < Segments; ++Segment)
				{
					const float A0 = aArcs[ArcIndex].m_Start + ArcSweep * Segment / Segments - (Segment > 0 ? Overlap : 0.0f);
					const float A1 = aArcs[ArcIndex].m_Start + ArcSweep * (Segment + 1) / Segments + (Segment + 1 < Segments ? Overlap : 0.0f);
					aSectors[Segment] = QmStatisticsRingSegment(ChartCenter, ChartRadius, ChartInnerRadius, A0, A1);
				}
				Graphics()->QuadsDrawFreeform(aSectors, Segments);
			}
			Graphics()->QuadsEnd();
		}
		else
		{
			for(int ArcIndex = 0; ArcIndex < ArcCount; ++ArcIndex)
			{
				IGraphics::SProceduralRingParams Params;
				Params.m_Rect = vec4(ChartCenter.x - ChartRadius, ChartCenter.y - ChartRadius, ChartRadius * 2.0f, ChartRadius * 2.0f);
				Params.m_Color = aArcs[ArcIndex].m_Color;
				Params.m_RingInnerRadius = ChartInnerRadius / (ChartRadius * 2.0f);
				Params.m_RingOuterRadius = 0.5f;
				Params.m_RingStartAngle = aArcs[ArcIndex].m_Start;
				Params.m_RingEndAngle = aArcs[ArcIndex].m_End;
				Params.m_Rotation = 0.0f;
				Graphics()->RenderProceduralRing(Params);
			}
		}
		for(int ArcIndex = 0; ArcIndex < ArcCount; ++ArcIndex)
		{
			if(!aArcs[ArcIndex].m_Rounded)
				continue;
			DrawStatsArcEnd(CapRadius, aArcs[ArcIndex].m_Start, aArcs[ArcIndex].m_Color);
			DrawStatsArcEnd(CapRadius, aArcs[ArcIndex].m_End, aArcs[ArcIndex].m_Color);
		}
	}
	// 环心显示总量，与图例口径一致：仅地图口径时显示完成地图数，否则显示总游玩时长。
	if(TotalChartWeight > 0)
	{
		char aTotalText[64];
		const char *pTotalLabel;
		if(ChartUsesMaps)
		{
			str_format(aTotalText, sizeof(aTotalText), "%" PRId64, TotalMaps);
			pTotalLabel = Localize("Maps finished");
		}
		else
		{
			FormatStatsPlaytime(TotalModePlaytime, s_ShowTotalHours, aTotalText, sizeof(aTotalText));
			pTotalLabel = Localize("Total play time");
		}
		// 中心主数字按内径收缩，小时制文本比天数制长，保持整行落在内圈里。
		float CenterTextSize = std::clamp(ChartInnerRadius * 0.52f, 13.0f, 28.0f);
		while(CenterTextSize > 11.0f && TextRender()->TextWidth(CenterTextSize, aTotalText) > ChartInnerRadius * 1.75f)
			CenterTextSize -= 1.0f;
		const ColorRGBA StatsForeground = TextRender()->GetTextColor();
		CUIRect CenterLabel{ChartCenter.x - ChartInnerRadius, ChartCenter.y + CenterTextSize * 0.30f, ChartInnerRadius * 2.0f, CenterTextSize * 0.8f};
		CUIRect CenterValue{ChartCenter.x - ChartInnerRadius, ChartCenter.y - CenterTextSize * 1.0f, ChartInnerRadius * 2.0f, CenterTextSize * 1.25f};
		Ui()->DoLabel(&CenterValue, aTotalText, CenterTextSize, TEXTALIGN_MC);
		TextRender()->TextColor(StatsForeground.WithMultipliedAlpha(0.6f));
		Ui()->DoLabel(&CenterLabel, pTotalLabel, std::clamp(CenterTextSize * 0.46f, 8.0f, 12.0f), TEXTALIGN_MC);
		TextRender()->TextColor(StatsForeground);
	}
	if(HoveredMode >= 0)
	{
		const auto &Stats = vDisplayModeStats[HoveredMode];
		const char *pModeName = Stats.m_GameMode == "__other__" ? Localize("Other modes") : Stats.m_GameMode.c_str();
		const char *pModeSource = ModeSourceText(Stats);
		char aDuration[64];
		FormatStatsPlaytime(Stats.m_PlaytimeSeconds, s_ShowTotalHours, aDuration, sizeof(aDuration));
		FormatModeTooltip(Stats, pModeName, pModeSource, aDuration, s_aModeTooltipText[HoveredMode], sizeof(s_aModeTooltipText[HoveredMode]));
		static int s_ModeTooltipIds[5] = {};
		GameClient()->m_Tooltips.DoToolTip(&s_ModeTooltipIds[HoveredMode], &ModeBody, s_aModeTooltipText[HoveredMode]);
	}
	// 图例照参考图的分组用量表：一行表头 + 分隔线区分的单列行（色点、名称、右对齐数值列），
	// 悬浮显示完整统计。名称列按最宽条目定宽，数值组紧随其后，不留下大片空白。
	char aScoreTexts[8][128] = {};
	bool HasScoreText = false;
	for(size_t Index = 0; Index < vDisplayModeStats.size() && Index < std::size(aScoreTexts); ++Index)
	{
		FormatModeScore(vDisplayModeStats[Index], aScoreTexts[Index], sizeof(aScoreTexts[Index]), true);
		HasScoreText = HasScoreText || aScoreTexts[Index][0] != '\0';
	}
	const bool ShowScoreColumn = HasScoreText && Legend.w >= 380.0f;
	char aLegendNames[8][256];
	size_t LegendNameCount = minimum<size_t>(vDisplayModeStats.size(), std::size(aLegendNames));
	float LegendNameWidth = 0.0f;
	for(size_t Index = 0; Index < LegendNameCount; ++Index)
	{
		const auto &Stats = vDisplayModeStats[Index];
		const char *pModeName = Stats.m_GameMode == "__other__" ? Localize("Other modes") : Stats.m_GameMode.c_str();
		const char *pModeSource = ModeSourceText(Stats);
		if(pModeSource[0])
			str_format(aLegendNames[Index], sizeof(aLegendNames[Index]), "%s · %s", pModeName, pModeSource);
		else
			str_copy(aLegendNames[Index], pModeName);
		LegendNameWidth = maximum(LegendNameWidth, TextRender()->TextWidth(ui_token::font::BODY, aLegendNames[Index]));
	}
	LegendNameWidth = std::clamp(LegendNameWidth, 80.0f, maximum(80.0f, Legend.w * 0.55f));
	// 数值列按实测文字宽度定宽：表头与所有数值取最大者再加左右留白，
	// 列宽贴着内容，居中之后的表头正好压在数字上，也不会在窄列里把表头挤到数字左边。
	char aMapsTexts[8][32] = {};
	char aDurationTexts[8][96] = {};
	float MapsTextWidth = TextRender()->TextWidth(ui_token::font::SMALL, Localize("Maps"));
	float DurationTextWidth = TextRender()->TextWidth(ui_token::font::SMALL, Localize("Play time"));
	float ScoreTextWidth = TextRender()->TextWidth(ui_token::font::SMALL, Localize("Points"));
	for(size_t Index = 0; Index < vDisplayModeStats.size() && Index < std::size(aMapsTexts); ++Index)
	{
		const SQmClientLocalModeStats &Stats = vDisplayModeStats[Index];
		str_format(aMapsTexts[Index], sizeof(aMapsTexts[Index]), "%d", Stats.m_Maps);
		char aDuration[64];
		FormatStatsPlaytime(Stats.m_PlaytimeSeconds, s_ShowTotalHours, aDuration, sizeof(aDuration));
		const int64_t ChartWeight = QmStatisticsChartWeight(Stats.m_Maps, Stats.m_PlaytimeSeconds, ChartUsesMaps);
		const double ChartPercent = TotalChartWeight > 0 ? 100.0 * ChartWeight / TotalChartWeight : 0.0;
		str_format(aDurationTexts[Index], sizeof(aDurationTexts[Index]), "%.1f%% · %s", ChartPercent, aDuration);
		MapsTextWidth = maximum(MapsTextWidth, TextRender()->TextWidth(ui_token::font::BODY, aMapsTexts[Index]));
		DurationTextWidth = maximum(DurationTextWidth, TextRender()->TextWidth(ui_token::font::BODY, aDurationTexts[Index]));
		if(aScoreTexts[Index][0])
			ScoreTextWidth = maximum(ScoreTextWidth, TextRender()->TextWidth(ui_token::font::BODY, aScoreTexts[Index]));
	}
	const float ColumnPadding = 12.0f;
	float MapsWidth = MapsTextWidth + ColumnPadding * 2.0f;
	float DurationWidth = DurationTextWidth + ColumnPadding * 2.0f;
	float ScoreWidth = ScoreTextWidth + ColumnPadding * 2.0f;
	// 列间距吃掉剩余宽度（上限 3 倍基准），窄面板时先按比例压数值列，保住名称列可读。
	const float LegendCellGapBase = 14.0f;
	const float LegendCellGapMax = 42.0f;
	const float GapCount = ShowScoreColumn ? 3.0f : 2.0f;
	float ColumnScale = 1.0f;
	const float ValueGroupWidth = MapsWidth + DurationWidth + (ShowScoreColumn ? ScoreWidth : 0.0f);
	const float AvailableForValues = Legend.w - 20.0f - LegendNameWidth - LegendCellGapBase * GapCount;
	if(ValueGroupWidth > AvailableForValues && ValueGroupWidth > 0.0f)
		ColumnScale = std::clamp(AvailableForValues / ValueGroupWidth, 0.55f, 1.0f);
	MapsWidth *= ColumnScale;
	DurationWidth *= ColumnScale;
	ScoreWidth *= ColumnScale;
	const float UsedWidth = 20.0f + LegendNameWidth + MapsWidth + DurationWidth + (ShowScoreColumn ? ScoreWidth : 0.0f);
	const float LegendCellGap = ColumnScale < 1.0f ? LegendCellGapBase : std::clamp(LegendCellGapBase + (Legend.w - UsedWidth - LegendCellGapBase * GapCount) / GapCount, LegendCellGapBase, LegendCellGapMax);
	const ColorRGBA LegendForeground = TextRender()->GetTextColor();
	// 表头与行共用同一列布局，保证列对齐：色点、名称、地图、时长、积分依次紧随。
	auto LayoutLegendColumns = [&](const CUIRect &Row, CUIRect *pDot, CUIRect *pName, CUIRect *pMaps, CUIRect *pDuration, CUIRect *pScore) {
		CUIRect Cursor = Row;
		Cursor.VSplitLeft(20.0f, pDot, &Cursor);
		Cursor.VSplitLeft(LegendNameWidth, pName, &Cursor);
		Cursor.VSplitLeft(LegendCellGap, nullptr, &Cursor);
		Cursor.VSplitLeft(MapsWidth, pMaps, &Cursor);
		Cursor.VSplitLeft(LegendCellGap, nullptr, &Cursor);
		Cursor.VSplitLeft(DurationWidth, pDuration, &Cursor);
		if(ShowScoreColumn)
		{
			Cursor.VSplitLeft(LegendCellGap, nullptr, &Cursor);
			Cursor.VSplitLeft(ScoreWidth, pScore, &Cursor);
		}
	};
	CUIRect HeaderRow = Legend;
	HeaderRow.h = StatsTableHeaderHeight;
	CUIRect HeaderDot, HeaderName, HeaderMaps, HeaderDuration, HeaderScore = CUIRect();
	LayoutLegendColumns(HeaderRow, &HeaderDot, &HeaderName, &HeaderMaps, &HeaderDuration, &HeaderScore);
	// 表头文字按列居中，和右侧右对齐的数值区分开层次。
	TextRender()->TextColor(LegendForeground.WithMultipliedAlpha(0.55f));
	Ui()->DoLabel(&HeaderName, Localize("Game mode"), ui_token::font::SMALL, TEXTALIGN_MC);
	Ui()->DoLabel(&HeaderMaps, Localize("Maps"), ui_token::font::SMALL, TEXTALIGN_MC);
	Ui()->DoLabel(&HeaderDuration, Localize("Play time"), ui_token::font::SMALL, TEXTALIGN_MC);
	if(ShowScoreColumn)
		Ui()->DoLabel(&HeaderScore, Localize("Points"), ui_token::font::SMALL, TEXTALIGN_MC);
	TextRender()->TextColor(LegendForeground);
	// 分隔线只画到最后一个数据列，右边没有内容的地方不再拖一条空线。
	const float TableContentRight = ShowScoreColumn ? HeaderScore.x + HeaderScore.w : HeaderDuration.x + HeaderDuration.w;
	// 表头下的第一条分隔线把标题行和第一条数据分开，数据行之间再各画一条。
	CUIRect HeaderLine = HeaderRow;
	HeaderLine.y += HeaderRow.h - 1.0f;
	HeaderLine.h = 1.0f;
	HeaderLine.w = maximum(0.0f, TableContentRight - HeaderLine.x);
	HeaderLine.Draw(ui_token::color::BORDER_SUBTLE, IGraphics::CORNER_NONE, 0.0f);
	Legend.HSplitTop(StatsTableHeaderHeight, nullptr, &Legend);
	for(size_t Index = 0; Index < vDisplayModeStats.size(); ++Index)
	{
		const auto &Stats = vDisplayModeStats[Index];
		const char *pModeName = Stats.m_GameMode == "__other__" ? Localize("Other modes") : Stats.m_GameMode.c_str();
		const char *pModeSource = ModeSourceText(Stats);
		CUIRect Row = Legend;
		Row.y += Index * StatsTableRowHeight;
		Row.h = StatsTableRowHeight;
		const bool RowHovered = Ui()->MouseInside(&Row);
		// 圆环悬浮时联动高亮对应行；底色只铺到表格内容宽度，左右各留 8 的边距，
		// 色点、文字和右侧数值都不贴边。
		if(RowHovered || (int)Index == HoveredMode)
		{
			CUIRect Highlight = Row;
			Highlight.x -= 8.0f;
			Highlight.w = maximum(0.0f, TableContentRight + 8.0f - Highlight.x);
			// 上下各让出一档行距：胶囊高度小于行高，文字到胶囊边才有余量。
			Highlight.y += ui_token::list::ROW_HIGHLIGHT_INSET_Y;
			Highlight.h = maximum(0.0f, Highlight.h - ui_token::list::ROW_HIGHLIGHT_INSET_Y * 2.0f);
			Highlight.Draw(Ui()->QmControlTheme().m_Selected, IGraphics::CORNER_ALL, ui_token::radius::PILL);
		}
		const ColorRGBA Color = aModeColors[Index % std::size(aModeColors)];
		CUIRect Dot, Name, Maps, Duration, Score = CUIRect();
		LayoutLegendColumns(Row, &Dot, &Name, &Maps, &Duration, &Score);
		Dot.VSplitLeft(8.0f, &Dot, nullptr);
		Dot.h = 8.0f;
		Dot.y = Row.y + (Row.h - Dot.h) * 0.5f;
		Dot.Draw(Color, IGraphics::CORNER_ALL, ui_token::radius::PILL);
		char aDuration[64];
		FormatStatsPlaytime(Stats.m_PlaytimeSeconds, s_ShowTotalHours, aDuration, sizeof(aDuration));
		const char *pNameText = Index < LegendNameCount ? aLegendNames[Index] : pModeName;
		SLabelProperties NameProps;
		NameProps.m_MaxWidth = static_cast<int>(Name.w);
		NameProps.m_EllipsisAtEnd = true;
		Ui()->DoLabel(&Name, pNameText, ui_token::font::BODY, TEXTALIGN_ML, NameProps);
		// 数值与表头在同一列内同轴居中：表头居中而数值右对齐时，短列会出现表头挂在数字左侧的错位感。
		Ui()->DoLabel(&Maps, aMapsTexts[Index], ui_token::font::BODY, TEXTALIGN_MC);
		Ui()->DoLabel(&Duration, aDurationTexts[Index], ui_token::font::BODY, TEXTALIGN_MC);
		if(ShowScoreColumn && Index < std::size(aScoreTexts) && aScoreTexts[Index][0])
			Ui()->DoLabel(&Score, aScoreTexts[Index], ui_token::font::BODY, TEXTALIGN_MC);
		// 行间分隔线：参考图每行底部一条 1px 细线，最后一行不画，避免和卡片底边叠成双线。
		if(Index + 1 < vDisplayModeStats.size())
		{
			CUIRect RowLine = Row;
			RowLine.y += Row.h - 1.0f;
			RowLine.h = 1.0f;
			RowLine.w = maximum(0.0f, TableContentRight - RowLine.x);
			RowLine.Draw(ui_token::color::BORDER_SUBTLE, IGraphics::CORNER_NONE, 0.0f);
		}
		if(RowHovered && Index < std::size(s_aModeTooltipText))
		{
			FormatModeTooltip(Stats, pModeName, pModeSource, aDuration, s_aModeTooltipText[Index], sizeof(s_aModeTooltipText[Index]));
			static int s_ModeTooltipIds[5] = {};
			GameClient()->m_Tooltips.DoToolTip(&s_ModeTooltipIds[Index], &Row, s_aModeTooltipText[Index]);
		}
	}

	Content = ModeRest;
	Content.HSplitTop(6.0f, nullptr, &Content);

	CUIRect BottomSection, ContentRest;
	const float BottomSectionHeight = Content.w >= 620.0f ? 156.0f : 324.0f;
	Content.HSplitTop(BottomSectionHeight, &BottomSection, &ContentRest);
	CUIRect BottomLeft, BottomRight;
	if(BottomSection.w >= 620.0f)
	{
		BottomSection.VSplitMid(&BottomLeft, &BottomRight, 6.0f);
	}
	else
	{
		BottomSection.HSplitTop(156.0f, &BottomLeft, &BottomRight);
		BottomRight.HSplitTop(8.0f, nullptr, &BottomRight);
	}
	BottomLeft.Draw(ColorRGBA(0.0f, 0.0f, 0.0f, 0.23f), IGraphics::CORNER_ALL, ui_token::radius::CARD);
	BottomRight.Draw(ColorRGBA(0.0f, 0.0f, 0.0f, 0.23f), IGraphics::CORNER_ALL, ui_token::radius::CARD);

	auto RenderInfoRow = [this](CUIRect &View, const char *pLabel, const char *pValue) {
		CUIRect Row;
		View.HSplitTop(24.0f, &Row, &View);
		Row.Draw(ColorRGBA(1.0f, 1.0f, 1.0f, 0.04f), IGraphics::CORNER_ALL, ui_token::radius::PILL);
		Row.VMargin(8.0f, &Row);

		CUIRect Label, Value;
		Row.VSplitLeft(Row.w * 0.58f, &Label, &Value);
		Ui()->DoLabel(&Label, pLabel, 12.0f, TEXTALIGN_ML);
		Ui()->DoLabel(&Value, pValue, 12.0f, TEXTALIGN_MR);

		View.HSplitTop(4.0f, nullptr, &View);
	};

	CUIRect LeftContent = BottomLeft;
	LeftContent.Margin(10.0f, &LeftContent);
	CUIRect LeftTitle;
	LeftContent.HSplitTop(20.0f, &LeftTitle, &LeftContent);
	Ui()->DoLabel(&LeftTitle, Localize("Overview"), 14.0f, TEXTALIGN_ML);
	LeftContent.HSplitTop(6.0f, nullptr, &LeftContent);
	RenderInfoRow(LeftContent, Localize("DDNet points"), aPointsText);
	RenderInfoRow(LeftContent, Localize("Total friends"), aFriendsText);
	RenderInfoRow(LeftContent, Localize("Online friends"), aOnlineFriendsText);
	RenderInfoRow(LeftContent, Localize("Finish data source"), aFinishSourceText);

	CUIRect RightContent = BottomRight;
	RightContent.Margin(10.0f, &RightContent);
	CUIRect RightTitle, RightBody;
	RightContent.HSplitTop(20.0f, &RightTitle, &RightBody);
	Ui()->DoLabel(&RightTitle, Localize("Stats notes"), 14.0f, TEXTALIGN_ML);
	RightBody.HSplitTop(6.0f, nullptr, &RightBody);
	CUIRect NotesBody, LinksBody;
	RightBody.HSplitBottom(32.0f, &NotesBody, &LinksBody);
	LinksBody.HSplitTop(8.0f, nullptr, &LinksBody);

	char aInfoText[768];
	// 分别播报两个来源的同步状态，避免任一来源失败或超时时被另一来源的成功掩盖。
	char aDdnetSourceText[256];
	{
		// 官方同时提供生涯累计（activity[] 求和）与最近一年两个口径，两者都展示。
		const int64_t Hours = GameClient()->m_QmClient.QmDdnetPlaytimeHours();
		const int64_t HoursPastYear = GameClient()->m_QmClient.QmDdnetPlaytimeHoursPastYear();
		char aPlaytime[128];
		if(Hours >= 0 || HoursPastYear >= 0)
		{
			char aTotal[64];
			if(Hours >= 0)
				str_format(aTotal, sizeof(aTotal), "%s %" PRId64 " h", Localize("Total play time"), Hours);
			else
				str_copy(aTotal, Localize("Unavailable"), sizeof(aTotal));
			char aPastYear[64];
			if(HoursPastYear >= 0)
				str_format(aPastYear, sizeof(aPastYear), "%s %" PRId64 " h", Localize("Past year"), HoursPastYear);
			else
				str_copy(aPastYear, Localize("Unavailable"), sizeof(aPastYear));
			str_format(aPlaytime, sizeof(aPlaytime), "%s / %s", aTotal, aPastYear);
		}
		else
		{
			str_copy(aPlaytime, Localize("Unavailable"), sizeof(aPlaytime));
		}
		char aStatus[64];
		if(DdnetStatsFetching)
			str_copy(aStatus, Localize("Syncing"), sizeof(aStatus));
		else if(DdnetStatsFailed)
			str_copy(aStatus, Localize("Failed"), sizeof(aStatus));
		else
			str_copy(aStatus, Localize("Ready"), sizeof(aStatus));
		str_format(aDdnetSourceText, sizeof(aDdnetSourceText), "%s (%s)", aPlaytime, aStatus);
	}
	char aAxiomSourceText[192];
	{
		char aStatus[64];
		if(AxiomStatsFetching)
			str_copy(aStatus, Localize("Syncing"), sizeof(aStatus));
		else if(!ShowAxiomGores)
			str_copy(aStatus, Localize("Not requested"), sizeof(aStatus));
		else if(pAxiomGoresResult && pAxiomGoresResult->m_HasData && pAxiomGoresResult->m_Status == EQmAxiomScoreStatus::READY)
			str_copy(aStatus, Localize("Ready"), sizeof(aStatus));
		else if(AxiomStatsFailed)
			str_copy(aStatus, Localize("Failed"), sizeof(aStatus));
		else
			str_copy(aStatus, Localize("Loading"), sizeof(aStatus));
		// 状态必须以 Gores 模式的真实数据为准，不能仅因缓存条目存在就显示 Ready。
		const char *pDetail = nullptr;
		if(pAxiomResult && !pAxiomResult->m_SearchErrorDetail.empty())
			pDetail = pAxiomResult->m_SearchErrorDetail.c_str();
		else if(pAxiomGoresResult && !pAxiomGoresResult->m_ErrorDetail.empty())
			pDetail = pAxiomGoresResult->m_ErrorDetail.c_str();
		if(pDetail)
			str_format(aAxiomSourceText, sizeof(aAxiomSourceText), "%s (%s: %s)", Localize("Gores · Axiom"), aStatus, pDetail);
		else
			str_format(aAxiomSourceText, sizeof(aAxiomSourceText), "%s (%s)", Localize("Gores · Axiom"), aStatus);
	}
	char aLastSyncText[128];
	const int64_t LastSuccessfulSyncTimestamp = GameClient()->m_QmClient.QmStatisticsLastSuccessfulSyncTimestamp();
	if(LastSuccessfulSyncTimestamp > 0)
	{
		char aLastSyncTime[64];
		str_timestamp_ex((time_t)LastSuccessfulSyncTimestamp, aLastSyncTime, sizeof(aLastSyncTime), FORMAT_SPACE);
		str_format(aLastSyncText, sizeof(aLastSyncText), Localize("Last successful sync: %s"), aLastSyncTime);
	}
	else
	{
		str_format(aLastSyncText, sizeof(aLastSyncText), Localize("Last successful sync: %s"), Localize("Not requested"));
	}
	str_format(aInfoText, sizeof(aInfoText),
		"%s\n%s：%s\n%s：%s\n%s\n%s",
		aLastSyncText,
		Localize("Data source"), Localize("DDRaceNetwork · DDNet"),
		Localize("Data source"), Localize("Gores · Axiom"),
		aDdnetSourceText,
		aAxiomSourceText);
	// 统计文件损坏时保存被永久拒绝，必须在页面上告知，
	// 否则用户只会观察到「统计永远不变」而没有任何解释。
	if(GameClient()->m_QmClient.QmStatisticsFileInvalid())
	{
		char aInfoTextWithWarning[sizeof(aInfoText)];
		str_format(aInfoTextWithWarning, sizeof(aInfoTextWithWarning), "%s\n%s", aInfoText, Localize("Local statistics file is invalid, saving paused"));
		str_copy(aInfoText, aInfoTextWithWarning, sizeof(aInfoText));
	}

	SLabelProperties InfoProps;
	InfoProps.m_MaxWidth = static_cast<int>(NotesBody.w);
	Ui()->DoLabel(&NotesBody, aInfoText, 12.0f, TEXTALIGN_TL, InfoProps);

	static CButtonContainer s_DdstatsLinkButton;
	static CButtonContainer s_DdnetLinkButton;
	CUIRect LinkRow, DdstatsButton, DdnetButton;
	LinksBody.HSplitTop(24.0f, &LinkRow, nullptr);
	LinkRow.VSplitMid(&DdstatsButton, &DdnetButton, 4.0f);
	char aEncodedPlayerName[256];
	EscapeUrl(aEncodedPlayerName, sizeof(aEncodedPlayerName), pPlayerName);
	char aDdstatsUrl[512];
	char aDdnetUrl[512];
	char aDdstatsButtonText[64];
	char aDdnetButtonText[64];
	str_format(aDdstatsUrl, sizeof(aDdstatsUrl), "https://ddstats.tw/player/%s", aEncodedPlayerName);
	str_format(aDdnetUrl, sizeof(aDdnetUrl), "https://ddnet.org/players/%s/", aEncodedPlayerName);
	str_copy(aDdstatsButtonText, Localize("ddstats.tw ID stats"), sizeof(aDdstatsButtonText));
	str_copy(aDdnetButtonText, Localize("DDNet.org map stats"), sizeof(aDdnetButtonText));
	const bool HasPlayerName = pPlayerName && pPlayerName[0] != '\0';
	if(DoButton_Menu(&s_DdstatsLinkButton, aDdstatsButtonText, 0, &DdstatsButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, ui_token::radius::PILL, 0.0f, ColorRGBA(1.0f, 1.0f, 1.0f, HasPlayerName ? 0.5f : 0.2f), nullptr, 12.0f) && HasPlayerName)
	{
		Client()->ViewLink(aDdstatsUrl);
	}
	if(DoButton_Menu(&s_DdnetLinkButton, aDdnetButtonText, 0, &DdnetButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, ui_token::radius::PILL, 0.0f, ColorRGBA(1.0f, 1.0f, 1.0f, HasPlayerName ? 0.5f : 0.2f), nullptr, 12.0f) && HasPlayerName)
	{
		Client()->ViewLink(aDdnetUrl);
	}

	CUIRect StatisticsEndRect = Window;
	StatisticsEndRect.y = maximum(BottomLeft.y + BottomLeft.h, BottomRight.y + BottomRight.h);
	StatisticsEndRect.h = 1.0f;
	s_StatisticsScrollRegion.AddRect(StatisticsEndRect);
	s_StatisticsScrollRegion.End();

	// 刷新可能替换成绩缓存条目，本帧绘制用完借用的数据后再提交。
	if(UseCurrentName)
		GameClient()->m_QmClient.UseCurrentQmDdnetPlayerName();
	else if(RefreshStats)
		GameClient()->m_QmClient.RefreshQmClientStatistics();
}

void CMenus::OnInterfacesInit(CGameClient *pClient)
{
	CComponentInterfaces::OnInterfacesInit(pClient);
	m_MenusIngameTouchControls.OnInterfacesInit(pClient);
	m_MenusSettingsControls.OnInterfacesInit(pClient);
	m_MenusStart.OnInterfacesInit(pClient);
	m_CommunityIcons.OnInterfacesInit(pClient);
}

void CMenus::OnInit()
{
	// 构造阶段还没有组件接口；配置目录必须等存储接口就绪后解析。
	ResetDemoBrowserFolder();
	GameClient()->FrameScheduler()->Reset();
	m_MapDifficultyCatalog.Load(Storage(), Console());
	// ESC 菜单滑入手感由 qm_menu_slide_feel 承担（配置宏自动注册同名控制台命令），
	// 设置页与控制台改的是同一个值，不再另设临时全局。

	if(g_Config.m_ClShowWelcome)
	{
		m_Popup = POPUP_LANGUAGE;
		m_CreateDefaultFavoriteCommunities = true;
	}

	if(g_Config.m_UiPage >= PAGE_FAVORITE_COMMUNITY_1 && g_Config.m_UiPage <= PAGE_FAVORITE_COMMUNITY_5 &&
		(size_t)(g_Config.m_UiPage - PAGE_FAVORITE_COMMUNITY_1) >= ServerBrowser()->FavoriteCommunities().size())
	{
		// Reset page to internet when there is no favorite community for this page.
		g_Config.m_UiPage = PAGE_INTERNET;
	}

	if(g_Config.m_ClSkipStartMenu)
	{
		m_ShowStart = false;
	}
	m_MenuPage = g_Config.m_UiPage;
	if((m_MenuPage >= PAGE_INTERNET && m_MenuPage <= PAGE_FAVORITE_COMMUNITY_5) || m_MenuPage == PAGE_FAVORITE_MAPS)
	{
		m_BrowserRefreshPending = true;
		m_BrowserRefreshPendingForce = true;
	}

	m_RefreshButton.Init(Ui(), -1);
	m_ConnectButton.Init(Ui(), -1);

	Console()->Chain("add_favorite", ConchainFavoritesUpdate, this);
	Console()->Chain("remove_favorite", ConchainFavoritesUpdate, this);
	Console()->Chain("add_friend", ConchainFriendlistUpdate, this);
	Console()->Chain("remove_friend", ConchainFriendlistUpdate, this);
	Console()->Chain("friend_category_add", ConchainFriendlistUpdate, this);
	Console()->Chain("friend_category_rename", ConchainFriendlistUpdate, this);
	Console()->Chain("friend_category_remove", ConchainFriendlistUpdate, this);
	Console()->Chain("set_friend_category", ConchainFriendlistUpdate, this);

	Console()->Chain("add_excluded_community", ConchainCommunitiesUpdate, this);
	Console()->Chain("remove_excluded_community", ConchainCommunitiesUpdate, this);
	Console()->Chain("add_excluded_country", ConchainCommunitiesUpdate, this);
	Console()->Chain("remove_excluded_country", ConchainCommunitiesUpdate, this);
	Console()->Chain("add_excluded_type", ConchainCommunitiesUpdate, this);
	Console()->Chain("remove_excluded_type", ConchainCommunitiesUpdate, this);

	Console()->Chain("ui_page", ConchainUiPageUpdate, this);

	Console()->Chain("snd_enable", ConchainUpdateMusicState, this);
	Console()->Chain("snd_game", ConchainUpdateMusicState, this);
	Console()->Chain("snd_enable_music", ConchainUpdateMusicState, this);
	Console()->Chain("cl_background_entities", ConchainBackgroundEntities, this);

	Console()->Chain("cl_assets_entities", ConchainAssetsEntities, this);
	Console()->Chain("cl_asset_game", ConchainAssetGame, this);
	Console()->Chain("cl_asset_emoticons", ConchainAssetEmoticons, this);
	Console()->Chain("cl_asset_particles", ConchainAssetParticles, this);
	Console()->Chain("cl_asset_hud", ConchainAssetHud, this);
	Console()->Chain("cl_asset_extras", ConchainAssetExtras, this);
	Console()->Chain("cl_asset_arrow", ConchainAssetArrow, this);
	Console()->Chain("cl_asset_gui_cursor", ConchainAssetGuiCursor, this);
	Console()->Chain("cl_asset_strong_weak", ConchainAssetStrongWeak, this);

	Console()->Chain("demo_play", ConchainDemoPlay, this);
	Console()->Chain("demo_speed", ConchainDemoSpeed, this);

	m_TextureBlob = Graphics()->LoadTexture("blob.png", IStorage::TYPE_ALL);

	m_IsInit = true;
	LoadSettingsRuntimeCacheMetadata();

	// QmClient: 载入上次会话记录的字形缺失集合；进服后在菜单关闭的空闲帧逐步预热，
	// 这样打开菜单时容器仍是同步构建、首帧即完整显示，但不会触发大量字形光栅化。
	TextRender()->QmLoadRecentGlyphs(Storage(), qm_storage::GLYPH_PREWARM_FILE);

	// load menu images
	m_vMenuImages.clear();
	Storage()->ListDirectory(IStorage::TYPE_ALL, "menuimages", MenuImageScan, this);

	m_CommunityIcons.Load();

	// Quad for the direction arrows above the player
	m_DirectionQuadContainerIndex = Graphics()->CreateQuadContainer(false);
	Graphics()->QuadContainerAddSprite(m_DirectionQuadContainerIndex, 0.f, 0.f, 22.f);
	Graphics()->QuadContainerUpload(m_DirectionQuadContainerIndex);

	// Prewarm settings pages caches
	PrewarmSettingsPages();
	// 文本计划收集会整页渲染测量，单个页面可达 13 ms；必须在第一个 loading
	// 帧出现前完成，不能把这些不可切分的单元留给动态背景动画。
	PrewarmSettingsTextPlanBeforeFirstFrame();
}

void CMenus::EnsureSettingsBindCache() const
{
	// 绑定索引自带版本校验：设置页提前建好索引，之后每次查询只在 Revision
	// 变化时重建，cfg 载入与控制台 bind 都能被下一次绘制看到。
	QmRefreshCommandBindIndex(GameClient()->m_Binds);
}

void CMenus::PrewarmSettingsPages()
{
	if(g_Config.m_QmSettingsPrewarm == 0)
		return;

	EnsureSettingsBindCache();
}

void CMenus::PrewarmSettingsTextPlanBeforeFirstFrame()
{
	if(g_Config.m_QmSettingsPrewarm == 0 || Ui()->Screen() == nullptr)
		return;

	const int64_t StartNs = time_get_nanoseconds().count();
	const int64_t DeadlineNs = StartNs + 500 * 1000 * 1000LL;
	int Units = 0;
	int64_t CursorBefore = -1;
	while(time_get_nanoseconds().count() < DeadlineNs)
	{
		CursorBefore = m_SettingsMenuTextPlanCollectionCursor;
		if(AdvanceSettingsMenuTextPlanCollection(1, "settings_startup", DeadlineNs))
			break;
		if(m_SettingsMenuTextPlanCollectionCursor == CursorBefore)
			break;
		++Units;
	}
	// 首帧前把整份静态设置字形需求一次性交给 burst worker；24 批约 1.5k
	// 次请求，后台按 64 一批消化，不再让首帧只拿到前 8 批。
	const SSettingsTextGlyphPrewarmStats GlyphStats = PrewarmSettingsTextGlyphs(32, 4096);
	// 设置页作为进程首屏时没有 loading 循环可用；只排字形会让首个菜单帧
	// 现场建 30+ 个容器。这里在首帧前用有界的小步预建把可见页补齐，
	// 每步仍是 1 ms + 8 token，超时后剩余部分交给正常空闲预热。
	const int64_t PrebuildStartNs = time_get_nanoseconds().count();
	const int64_t PrebuildDeadlineNs = PrebuildStartNs + 160 * 1000 * 1000LL;
	int PrebuildBuilt = 0;
	int PrebuildIdleSteps = 0;
	// 字形 worker 的提交/发布在帧末泵里完成；启动阶段没有渲染帧，这里手动
	// 泵一次并短暂让出 CPU，让光栅化留在后台线程，主线程只等结果。
	struct SStartupGlyphBurstScope
	{
		ITextRender *m_pTextRender = nullptr;
		explicit SStartupGlyphBurstScope(ITextRender *pTextRender) :
			m_pTextRender(pTextRender)
		{
			if(m_pTextRender != nullptr)
				m_pTextRender->QmSetGlyphPrewarmBurst(true);
		}
		~SStartupGlyphBurstScope()
		{
			if(m_pTextRender != nullptr)
				m_pTextRender->QmSetGlyphPrewarmBurst(false);
		}
		SStartupGlyphBurstScope(const SStartupGlyphBurstScope &) = delete;
		SStartupGlyphBurstScope &operator=(const SStartupGlyphBurstScope &) = delete;
	};
	const bool GlyphWorker = TextRender()->QmGlyphWorkerEnabled();
	const SStartupGlyphBurstScope StartupGlyphBurst(GlyphWorker ? TextRender() : nullptr);
	while(time_get_nanoseconds().count() < PrebuildDeadlineNs && !SettingsMenuTextPrebuildReady("settings_startup"))
	{
		const int Built = PrebuildSettingsTextPoolDuringStartup(8);
		PrebuildBuilt += Built;
		if(Built > 0)
		{
			PrebuildIdleSteps = 0;
			continue;
		}
		const bool WaitedForGlyph = GlyphWorker && m_SettingsMenuTextLastPrebuildStats.m_pSkipReason != nullptr &&
					    str_comp(m_SettingsMenuTextLastPrebuildStats.m_pSkipReason, "glyph_wait") == 0;
		if(WaitedForGlyph)
		{
			TextRender()->QmTextFrameEnd();
			const int InFlight = TextRender()->QmGlyphWorkerPendingCount() + TextRender()->QmGlyphWorkerActiveCount();
			if(InFlight > 0)
			{
				// 还有字形在 worker 里：让出时间片，不把它算成预建失败。
				std::this_thread::sleep_for(std::chrono::microseconds(200));
				continue;
			}
			// 队列为空但仍未就绪（例如引擎 job pool 尚未接受任务）：不再空转，
			// 留给加载循环里的持续泵。
			PrebuildIdleSteps = 8;
			break;
		}
		++PrebuildIdleSteps;
		if(PrebuildIdleSteps >= 32)
			break;
	}
	const double PrebuildMs = (double)(time_get_nanoseconds().count() - PrebuildStartNs) / 1000000.0;
	if(PerfDebugEnabled())
	{
		const double ElapsedMs = (double)(time_get_nanoseconds().count() - StartNs) / 1000000.0;
		const double UnitsPerSecond = ElapsedMs > 0.0 ? (double)Units * 1000.0 / ElapsedMs : 0.0;
		char aPayload[512];
		str_format(aPayload, sizeof(aPayload),
			"event=settings_text_plan_startup elapsed_ms=%.3f units=%d units_per_sec=%.3f complete=%d remaining=%d glyph_queued=%d glyph_batches=%d glyph_remaining_batches=%d glyph_complete=%d prebuild_ms=%.3f prebuild_built=%d visible_missing=%d glyph_revision=%" PRIu64 " graphics_reset=%u",
			ElapsedMs, Units, UnitsPerSecond, m_SettingsMenuTextPlanCollectionComplete ? 1 : 0,
			maximum(0, (int)m_vSettingsMenuTextPlanCollectionUnits.size() - (int)m_SettingsMenuTextPlanCollectionCursor),
			GlyphStats.m_NewlyQueued, GlyphStats.m_Batches, GlyphStats.m_RemainingBatches, GlyphStats.m_Complete ? 1 : 0,
			PrebuildMs, PrebuildBuilt, CountMissingVisibleSettingsMenuTextPoolItems(),
			TextRender()->GlyphAtlasRevision(), Graphics()->GraphicsResourcesResetVersion());
		QmPerfLogPayload("perf/settings-text", aPayload, Client(), "settings");
	}
}

void CMenus::ConchainBackgroundEntities(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	pfnCallback(pResult, pCallbackUserData);
	if(pResult->NumArguments())
	{
		CMenus *pSelf = (CMenus *)pUserData;
		char aNormalized[IO_MAX_PATH_LENGTH];
		NormalizeBackgroundEntitiesValue(g_Config.m_ClBackgroundEntities, aNormalized, sizeof(aNormalized));
		if(str_comp(aNormalized, pSelf->GameClient()->m_Background.MapName()) != 0)
			pSelf->GameClient()->m_Background.LoadBackground();
	}
}

void CMenus::ConchainUpdateMusicState(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	pfnCallback(pResult, pCallbackUserData);
	auto *pSelf = (CMenus *)pUserData;
	if(pResult->NumArguments())
		pSelf->UpdateMusicState();
}

void CMenus::UpdateMusicState() const
{
	const bool ShouldPlay = Client()->State() == IClient::STATE_OFFLINE && g_Config.m_SndEnable && g_Config.m_SndMusic;
	if(ShouldPlay && !GameClient()->m_Sounds.IsPlaying(SOUND_MENU))
		GameClient()->m_Sounds.Enqueue(CSounds::CHN_MUSIC, SOUND_MENU);
	else if(!ShouldPlay && GameClient()->m_Sounds.IsPlaying(SOUND_MENU))
		GameClient()->m_Sounds.Stop(SOUND_MENU);
	if(!g_Config.m_SndEnable || !g_Config.m_SndGame)
		GameClient()->m_MapSounds.StopAll();
}

void CMenus::PopupWarning(const char *pTopic, const char *pBody, const char *pButton, std::chrono::nanoseconds Duration)
{
	// no multiline support for console
	std::string BodyStr = pBody;
	std::replace(BodyStr.begin(), BodyStr.end(), '\n', ' ');
	log_warn("client", "%s: %s", pTopic, BodyStr.c_str());

	Ui()->SetActiveItem(nullptr);

	str_copy(m_aMessageTopic, pTopic);
	str_copy(m_aMessageBody, pBody);
	str_copy(m_aMessageButton, pButton);
	m_Popup = POPUP_WARNING;
	SetActive(true);

	m_PopupWarningDuration = Duration;
	m_PopupWarningLastTime = time_get_nanoseconds();
}

bool CMenus::CanDisplayWarning() const
{
	return m_Popup == POPUP_NONE;
}

void CMenus::Render()
{
	const ITextRender::CScopedDrawCache MenuText(*TextRender(), IsSettingsPageActive());
	const int MenuOpenFrame = m_MenuOpenFrame++;
	// ESC 菜单滑入/滑出：只挂在游戏内壳层（在线/回放）。主菜单常驻，没有「打开」时刻，
	// 让它走同一套轨道会干扰启动画面与加载流程。
	const IClient::EClientState IntroClientState = Client()->State();
	const bool SlideApplies = (IntroClientState == IClient::STATE_ONLINE || IntroClientState == IClient::STATE_DEMOPLAYBACK) &&
				  GameClient()->UiRuntimeV2()->Enabled() && !Ui()->AnimationsBlocked();
	const float MenuSlideY = SlideApplies ? MenuSlideOffset(GameClient()->UiRuntimeV2()->AnimRuntime(), false) : 0.0f;
	// 菜单首帧先显示界面，避免首次创建模糊 render target、捕获 backbuffer
	// 和执行 blur pass 阻塞 ESC 打开路径；下一帧再恢复完整的半透明模糊效果。
	// 独立 Bind 编辑器的 3D 视口不经过背景层，但它自己会把视口离屏目标交给
	// CUi::PrepareGaussianBlurFromTarget 当模糊源（见 RenderBindEditorWorkspace），
	// 所以这里不必再按模式把 alpha 压成 0 —— 压成 0 等于玻璃岛永远不模糊。
	CUiScopedGaussianBlur GaussianBlurScope(Ui(), MenuOpenFrame == 0 ? 0.0f : 1.0f);
	CPerfTimer RenderTimer;
	m_MenuUiPerfScrollActive = false;
	Ui()->MapScreen();
	Ui()->SetMouseSlow(false);
	// 正常主循环已在 HUD 之前完成背景层；直接调用 Render 的测试/加载路径在此回退。
	if(!Ui()->BackgroundFrameBegun())
	{
		RenderBackgroundLayer();
		// 背景层只容纳菜单背景；菜单 UI（导航栏、卡片、文字）必须画到交换链上，
		// 否则整帧 UI 会被背景层合成覆盖，表现为导航栏等元素消失。
		if(Ui()->BackgroundLayerActive())
			Ui()->EndBackgroundLayer();
		Ui()->BeginBackgroundFrame();
	}

	if(MenuOpenFrame == 0)
	{
		// 首个菜单帧优先提交可见界面；服务器列表刷新可能触发排序和缓存
		// 更新，延后一帧避免按 ESC 打开菜单时首帧被同步工作阻塞。
	}
	else if(MenuOpenFrame >= 2)
	{
		const bool BrowserPageVisible =
			Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK &&
			((m_MenuPage >= PAGE_INTERNET && m_MenuPage <= PAGE_FAVORITE_COMMUNITY_5) || m_MenuPage == PAGE_FAVORITE_MAPS);
		if(m_BrowserRefreshPending && BrowserPageVisible)
		{
			RefreshBrowserTab(m_BrowserRefreshPendingForce);
			m_BrowserRefreshPending = false;
			m_BrowserRefreshPendingForce = false;
		}
		if(MenuOpenFrame == 2)
			UpdateMusicState();
	}

	// 图标下载/加载 job 需要在菜单保持激活期间每帧推进；首帧仍只跳过
	// 浏览器缓存整理，不能把异步图标队列限制为一次更新。
	m_CommunityIcons.Update();

	// Initially add DDNet as favorite community and select its tab.
	// This must be delayed until the DDNet info is available.
	if(MenuOpenFrame > 0 && m_CreateDefaultFavoriteCommunities &&
		ServerBrowser()->DDNetInfoAvailable())
	{
		m_CreateDefaultFavoriteCommunities = false;
		if(ServerBrowser()->Community(IServerBrowser::COMMUNITY_DDNET) != nullptr)
		{
			ServerBrowser()->FavoriteCommunitiesFilter().Clear();
			ServerBrowser()->FavoriteCommunitiesFilter().Add(IServerBrowser::COMMUNITY_DDNET);
			SetMenuPage(PAGE_FAVORITE_COMMUNITY_1);
			ServerBrowser()->Refresh(IServerBrowser::TYPE_FAVORITE_COMMUNITY_1);
		}
	}
	if(m_JoinTutorial.m_Queued && m_Popup == POPUP_NONE)
	{
		const char *pAddr = ServerBrowser()->GetTutorialServer();
		if(pAddr)
		{
			Client()->Connect(pAddr);
		}
		else
		{
			m_Popup = POPUP_JOIN_TUTORIAL;
		}
		m_JoinTutorial.m_Queued = false;
	}

	// Determine the client state once before rendering because it can change
	// while rendering which causes frames with broken user interface.
	const IClient::EClientState ClientState = Client()->State();
	if(ClientState == IClient::STATE_ONLINE || ClientState == IClient::STATE_DEMOPLAYBACK)
	{
		ms_ColorTabbarInactive = ms_ColorTabbarInactiveIngame;
		ms_ColorTabbarActive = ms_ColorTabbarActiveIngame;
		ms_ColorTabbarHover = ms_ColorTabbarHoverIngame;
	}
	else
	{
		ms_ColorTabbarInactive = ms_ColorTabbarInactiveOutgame;
		ms_ColorTabbarActive = ms_ColorTabbarActiveOutgame;
		ms_ColorTabbarHover = ms_ColorTabbarHoverOutgame;
	}
	const int VisibleMenuPage = ClientState == IClient::STATE_ONLINE || ClientState == IClient::STATE_DEMOPLAYBACK ? m_GamePage : m_MenuPage;
	if(VisibleMenuPage != PAGE_SETTINGS)
		m_SettingsCardDeckDisplayState.LeaveSettings();

	CUIRect Screen = *Ui()->Screen();
	if((Client()->State() != IClient::STATE_DEMOPLAYBACK && !(GameClient()->ReplaySessionStatus().ViewMode() && !IsActive())) || m_Popup != POPUP_NONE)
	{
		// 全局安全区 = 统一边距基准：菜单内所有页面到窗口四边的基础距离，
		// 内部元素（导航胶囊/内容面板）直接对齐安全区边缘，不再叠加额外内缩。
		// 页面自己算底部外距时必须扣掉这一层（见 QmResolveBrowserBottomInset），
		// 否则回放/截图浏览器底部会变成 8+8。
		// 手机端的额外左右留白由各页面布局矩形处理（见 QmApplyMenuPageSideInset），
		// 不要改 Screen()/这里：触摸映射按整屏换算，内缩 Screen 会让点击错位。
		Screen.Margin(ui_token::panel::MARGIN, &Screen);
	}

	if(ClientState == IClient::STATE_OFFLINE && QmNewsShouldAnnounce(true, m_ShowStart, m_Popup != POPUP_NONE,
							    str_comp(g_Config.m_QmNewsReadRelease, CLIENT_RELEASE_VERSION) != 0, GameClient()->m_QmClient.HasUnreadQmNews()))
		ShowQmNewFeaturesPopup();
	// 业务只请求面板，输入、父子关闭、动画与焦点由公共弹层栈管理。
	static SPopupMenuId s_QmNewsPanel, s_QmUpdatePanel;
	const bool PanelState = ClientState == IClient::STATE_OFFLINE || ClientState == IClient::STATE_ONLINE || ClientState == IClient::STATE_DEMOPLAYBACK;
	if(!Ui()->RenderOnly())
	{
		if(Ui()->IsPopupOpen(&s_QmNewsPanel) && (m_Popup != POPUP_QM_NEW_FEATURES || !PanelState))
			Ui()->ClosePopupMenu(&s_QmNewsPanel, true, false);
		if(Ui()->IsPopupOpen(&s_QmUpdatePanel) && (m_Popup != POPUP_QM_UPDATE || !PanelState))
			Ui()->ClosePopupMenu(&s_QmUpdatePanel, true, false);
		if(PanelState && (m_Popup == POPUP_QM_NEW_FEATURES || m_Popup == POPUP_QM_UPDATE))
		{
			const int RequestedPopup = m_Popup;
			const SPopupMenuId *pId = RequestedPopup == POPUP_QM_NEW_FEATURES ? &s_QmNewsPanel : &s_QmUpdatePanel;
			if(!Ui()->IsPopupVisible(pId))
			{
				// 新业务面板是独立根层，结束旧页面的弹层，避免来源失效时连带新层。
				Ui()->ClosePopupMenus(false);
			}
			{
				SPopupMenuProperties Props = CUi::SecondaryPanelProperties();
				Props.m_ContentInset = 0.0f;
				Props.m_RequireSourceRefresh = true;
				Props.m_SourceFrame = Ui()->PopupSourceFrame();
				Props.m_OnClosed = [this, RequestedPopup]() {
					if(m_Popup == RequestedPopup)
						m_Popup = POPUP_NONE;
					if(RequestedPopup == POPUP_QM_UPDATE)
						GameClient()->m_TClient.m_UpdatePopupRequested = false;
				};
				const float Scale = std::clamp(QmUiScaleFactor(g_Config.m_QmUiScale), 0.5f, 2.0f);
				const auto Kind = RequestedPopup == POPUP_QM_NEW_FEATURES ? ESettingsSecondaryPanelKind::NEWS : ESettingsSecondaryPanelKind::UPDATE;
				const CUIRect Panel = ResolveSettingsSecondaryPanelRect(Screen, Kind, Scale);
				Ui()->DoPopupMenu(pId, Panel.x, Panel.y, Panel.w, Panel.h, this, RequestedPopup == POPUP_QM_NEW_FEATURES ? +[](void *pContext, CUIRect View, bool Active) {
							auto *pMenus = static_cast<CMenus *>(pContext);
							std::optional<CUiScopedBackgroundRender> Background;
							if(!Active)
								Background.emplace(pMenus->Ui());
							pMenus->RenderQmNewFeaturesPopup(View);
							return pMenus->m_Popup == POPUP_QM_NEW_FEATURES ? CUi::POPUP_KEEP_OPEN : CUi::POPUP_CLOSE_CURRENT; } : +[](void *pContext, CUIRect View, bool Active) {
							auto *pMenus = static_cast<CMenus *>(pContext);
							std::optional<CUiScopedBackgroundRender> Background;
							if(!Active)
								Background.emplace(pMenus->Ui());
							pMenus->RenderQmUpdatePopup(View);
							return pMenus->m_Popup == POPUP_QM_UPDATE ? CUi::POPUP_KEEP_OPEN : CUi::POPUP_CLOSE_CURRENT; }, Props);
			}
			Ui()->RefreshPopupMenuSource(pId, true, Ui()->PopupSourceFrame());
		}
	}
	const bool SecondaryOverlay = (m_Popup == POPUP_QM_NEW_FEATURES || m_Popup == POPUP_QM_UPDATE) &&
				      (ClientState == IClient::STATE_OFFLINE || ClientState == IClient::STATE_ONLINE || ClientState == IClient::STATE_DEMOPLAYBACK);
	std::optional<CUiScopedBackgroundRender> BackgroundRender;
	if(SecondaryOverlay)
		BackgroundRender.emplace(Ui());

	const bool RenderStandaloneBindWorkspace = m_BindEditorWorkspaceActive &&
						   (ClientState == IClient::STATE_OFFLINE || ClientState == IClient::STATE_ONLINE || ClientState == IClient::STATE_DEMOPLAYBACK);
	if(RenderStandaloneBindWorkspace)
	{
		if(m_Popup != POPUP_NONE && !SecondaryOverlay)
		{
			CPerfTimer StageTimer;
			RenderPopupFullscreen(Screen);
			LogPerfStage(Client(), "popup_fullscreen", StageTimer.ElapsedMs());
		}
		else
		{
			CPerfTimer StageTimer;
			RenderBindEditorWorkspace(*Ui()->Screen());
			LogPerfStage(Client(), "bind_editor_workspace", StageTimer.ElapsedMs());
		}
	}
	else
	{
		switch(ClientState)
		{
		case IClient::STATE_QUITTING:
		case IClient::STATE_RESTARTING:
			// Render nothing except menu background. This should not happen for more than one frame.
			{
				const double TotalDurationMs = RenderTimer.ElapsedMs();
				LogPerfStage(Client(), "menus_render_total", TotalDurationMs, true, "state=shutdown");
				RecordSettingsPerfWindowFrame(TotalDurationMs);
			}
			return;

		case IClient::STATE_CONNECTING:
		{
			CPerfTimer StageTimer;
			RenderPopupConnecting(Screen);
			LogPerfStage(Client(), "popup_connecting", StageTimer.ElapsedMs());
		}
		break;

		case IClient::STATE_LOADING:
		{
			CPerfTimer StageTimer;
			RenderPopupLoading(Screen);
			LogPerfStage(Client(), "popup_loading", StageTimer.ElapsedMs());
		}
		break;

		case IClient::STATE_OFFLINE:
			if(m_Popup != POPUP_NONE && !SecondaryOverlay)
			{
				CPerfTimer StageTimer;
				RenderPopupFullscreen(Screen);
				LogPerfStage(Client(), "popup_fullscreen", StageTimer.ElapsedMs());
			}
			else if(m_ShowStart)
			{
				CPerfTimer StageTimer;
				m_MenusStart.RenderStartMenu(Screen);
				LogPerfStage(Client(), "start_menu", StageTimer.ElapsedMs());
			}
			else
			{
				CPerfTimer ShellTimer;
				const int64_t QmShellStart = time_get();
				CUIRect TabBar, MainView;
				Screen.HSplitTop(MENU_MENUBAR_HEIGHT_NEW, &TabBar, &MainView);
				// 手机端所有菜单页统一对齐设置页壳层：导航栏与内容区一起内缩，
				// 只动布局矩形，触摸映射仍按整屏换算。
				QmApplyMenuPageSideInset(&TabBar, Screen.w + 16.0f);
				QmApplyMenuPageSideInset(&MainView, Screen.w + 16.0f);
				bool NavigationHandedOff;
				{
					CPerfTimer StageTimer;
					NavigationHandedOff = RenderMenubar(TabBar, ClientState);
					char aMenubarExtra[128];
					str_format(aMenubarExtra, sizeof(aMenubarExtra), "page=%s state=%s", MenuPageName(m_MenuPage), ClientStateName(ClientState));
					LogPerfStage(Client(), "menu_menubar", StageTimer.ElapsedMs(), false, aMenubarExtra);
				}
				if(Client()->State() != ClientState)
				{
					const double TotalDurationMs = RenderTimer.ElapsedMs();
					LogPerfStage(Client(), "menus_render_total", TotalDurationMs, true, "state=changed_during_offline_navigation");
					RecordSettingsPerfWindowFrame(TotalDurationMs);
					return;
				}
				if(NavigationHandedOff)
					break;
				if(m_Popup != POPUP_NONE && !SecondaryOverlay)
				{
					RenderPopupFullscreen(Screen);
					break;
				}
				if(m_ShowStart)
				{
					m_MenusStart.RenderStartMenu(Screen);
					break;
				}
				const CUIRect MainViewClip = MainView;
				const float TransitionStrength = ReadUiSwitchAnimation(UiAnimNodeKey("menu_page_switch"));
				if(PerfDebugEnabled() && TransitionStrength > 0.0f)
				{
					char aPayload[160];
					str_format(aPayload, sizeof(aPayload), "event=menu_switch_strength value=%.5f node=menu_page_switch", TransitionStrength);
					QmPerfLogPayload("perf/menu-switch", aPayload, Client(), "menu");
				}
				const bool TransitionActive = TransitionStrength > 0.0f && m_MenuPageTransitionDirection != 0.0f;
				const bool ContentTransitionActive = TransitionActive && m_MenuPage != PAGE_SETTINGS;
				const char *pPageName = MenuPageName(m_MenuPage);
				if(m_MenuPage != PAGE_SETTINGS)
					PrepareSettingsTabLabelCache(MainView.w);
				// 过渡期间内容按动画中的偏移绘制，命中必须在目标矩形上结算；
				// 内容趟内挂起指针输入，导航栏（已渲染）不受影响。
				CUiScopedPointerInputSuppression ContentInputSuppression(Ui(), ContentTransitionActive);
				if(ContentTransitionActive)
				{
					const float RelOffset = 0.015f;
					const float MinOffset = 6.0f;
					const float MaxOffset = 16.0f;
					ApplyUiSwitchOffset(MainView, TransitionStrength, m_MenuPageTransitionDirection, false, RelOffset, MinOffset, MaxOffset);
					Ui()->ClipEnable(&MainViewClip);
				}

				std::optional<CScopedMenuTextVisibleGuard> TextVisibleGuard;
				if(m_MenuPage == PAGE_SETTINGS)
				{
					// 窗口首帧的 resize 会触发 CUi::OnElementsReset 把已预建的容器全部
					// 重置，而 OnUpdate 的补建早于这次重置。绘制入口前再补一次有界预算，
					// 保证真正进入可见 Render 时容器已经是热的。
					if(m_MenuOpenFrame <= 2 || m_SettingsTextVisibleLatencyActive)
						PrebuildVisibleSettingsMenuTextPool(64);
					TextVisibleGuard.emplace(this);
				}

				CPerfTimer ContentTimer;
				const bool ScrollInputActive =
					Input()->KeyPress(KEY_MOUSE_WHEEL_UP) ||
					Input()->KeyPress(KEY_MOUSE_WHEEL_DOWN) ||
					Input()->KeyPress(KEY_MOUSE_WHEEL_LEFT) ||
					Input()->KeyPress(KEY_MOUSE_WHEEL_RIGHT);
				const bool CanPrewarmSettings = SettingsRuntimeWarmupShouldRun(
					g_Config.m_QmSettingsPrewarm != 0,
					m_MenuPage == PAGE_SETTINGS,
					Ui()->ActiveItem() != nullptr,
					ScrollInputActive,
					m_SettingsPageSwitchActive || TransitionActive,
					m_SettingsScrollActive);
				double QmPrewarmMs = 0.0;
				if(CanPrewarmSettings && MenuOpenFrame > 0)
				{
					const int64_t QmPrewarmStart = time_get();
					PrewarmVisibleSettingsResources(MainView);
					QmPrewarmMs = (time_get() - QmPrewarmStart) * 1000.0 / time_freq();
				}
				if(m_MenuPage == PAGE_NEWS)
				{
					RenderNews(MainView);
				}
				else if(m_MenuPage == PAGE_STATS)
				{
					RenderStatistics(MainView);
				}
				else if((m_MenuPage >= PAGE_INTERNET && m_MenuPage <= PAGE_FAVORITE_COMMUNITY_5) || m_MenuPage == PAGE_FAVORITE_MAPS)
				{
					RenderServerbrowser(MainView, true);
				}
				else if(m_MenuPage == PAGE_DEMOS)
				{
					RenderDemoBrowser(MainView);
				}
				else if(m_MenuPage == PAGE_SETTINGS)
				{
					RenderSettings(MainView);
				}
				else
				{
					dbg_assert_failed("Invalid m_MenuPage: %d", m_MenuPage);
				}
				char aContentExtra[128];
				str_format(aContentExtra, sizeof(aContentExtra), "page=%s transition=%d", pPageName, TransitionActive ? 1 : 0);
				LogPerfStage(Client(), "offline_page_content", ContentTimer.ElapsedMs(), TransitionActive, aContentExtra);
				{
					const double QmTotalMs = (time_get() - QmShellStart) * 1000.0 / time_freq();
					if(QmTotalMs > 20.0)
						dbg_msg("perf/gap", "shell_total=%.1fms prewarm=%.1fms content=%.1fms page=%s", QmTotalMs, QmPrewarmMs, ContentTimer.ElapsedMs(), pPageName);
				}
				if(Client()->State() != ClientState)
				{
					if(ContentTransitionActive)
						Ui()->ClipDisable();
					const double TotalDurationMs = RenderTimer.ElapsedMs();
					LogPerfStage(Client(), "menus_render_total", TotalDurationMs, true, "state=changed_during_offline_content");
					RecordSettingsPerfWindowFrame(TotalDurationMs);
					return;
				}

				if(ContentTransitionActive)
				{
					Ui()->ClipDisable();
				}
			}
			break;

		case IClient::STATE_ONLINE:
			if(GameClient()->ReplaySessionStatus().ViewMode() && !IsActive())
			{
				RenderDemoPlayer(Screen);
				break;
			}
			if(m_Popup != POPUP_NONE && !SecondaryOverlay)
			{
				CPerfTimer StageTimer;
				RenderPopupFullscreen(Screen);
				LogPerfStage(Client(), "popup_fullscreen", StageTimer.ElapsedMs());
			}
			else
			{
				CPerfTimer ShellTimer;
				CUIRect TabBar, MainView;
				Screen.HSplitTop(MENU_MENUBAR_HEIGHT_NEW, &TabBar, &MainView);
				// 手机端所有菜单页统一对齐设置页壳层：导航栏与内容区一起内缩，
				// 只动布局矩形，触摸映射仍按整屏换算。
				QmApplyMenuPageSideInset(&TabBar, Screen.w + 16.0f);
				QmApplyMenuPageSideInset(&MainView, Screen.w + 16.0f);
				// ESC 菜单滑入/滑出：导航栏与内容区共用一个纵向偏移，读作「一整块面板」
				// 从屏幕上方落下；只动布局矩形，绘制与命中检测同步偏移（所见即所点）。
				TabBar.y += MenuSlideY;
				MainView.y += MenuSlideY;
				// 记录导航栏命中矩形（含偏移）：点它内部属于点菜单自身，不算「点外部」。
				AddMenuHitRegion(TabBar);
				bool NavigationHandedOff;
				{
					CPerfTimer StageTimer;
					NavigationHandedOff = RenderMenubar(TabBar, ClientState);
					char aMenubarExtra[128];
					str_format(aMenubarExtra, sizeof(aMenubarExtra), "page=%s state=%s", GamePageName(m_GamePage), ClientStateName(ClientState));
					LogPerfStage(Client(), "menu_menubar", StageTimer.ElapsedMs(), false, aMenubarExtra);
				}
				if(Client()->State() != ClientState)
				{
					const double TotalDurationMs = RenderTimer.ElapsedMs();
					LogPerfStage(Client(), "menus_render_total", TotalDurationMs, true, "state=changed_during_ingame_navigation");
					RecordSettingsPerfWindowFrame(TotalDurationMs);
					return;
				}
				if(NavigationHandedOff)
					break;
				if(m_Popup != POPUP_NONE && !SecondaryOverlay)
				{
					RenderPopupFullscreen(Screen);
					break;
				}
				const CUIRect MainViewClip = MainView;
				const float TransitionStrength = ReadUiSwitchAnimation(UiAnimNodeKey("game_page_switch"));
				const bool TransitionActive = TransitionStrength > 0.0f && m_GamePageTransitionDirection != 0.0f;
				const bool ContentTransitionActive = TransitionActive && m_GamePage != PAGE_SETTINGS;
				const char *pPageName = GamePageName(m_GamePage);
				const char *pOperationName = SettingsPerfActiveOperation();
				if(pOperationName == nullptr || pOperationName[0] == '\0' || str_comp(pOperationName, "none") == 0)
					pOperationName = "ingame_esc_open";
				char aEscPerfExtra[160];
				str_format(aEscPerfExtra, sizeof(aEscPerfExtra), "operation=%s context=online page=%s tab=none frame=%" PRIu64, pOperationName, pPageName, Client()->PerfFrame());
				if(m_GamePage != PAGE_SETTINGS)
					PrepareSettingsTabLabelCache(MainView.w);
				// 同离线页：过渡趟只允许绘制，指针命中回到目标位置。
				CUiScopedPointerInputSuppression ContentInputSuppression(Ui(), ContentTransitionActive);
				if(ContentTransitionActive)
				{
					const float RelOffset = 0.015f;
					const float MinOffset = 6.0f;
					const float MaxOffset = 16.0f;
					ApplyUiSwitchOffset(MainView, TransitionStrength, m_GamePageTransitionDirection, false, RelOffset, MinOffset, MaxOffset);
					Ui()->ClipEnable(&MainViewClip);
				}

				std::optional<CScopedMenuTextVisibleGuard> TextVisibleGuard;
				if(m_GamePage == PAGE_SETTINGS)
					TextVisibleGuard.emplace(this);
				LogPerfStage(Client(), "ingame_esc_menu_shell", ShellTimer.ElapsedMs(), false, aEscPerfExtra);

				CPerfTimer ContentTimer;
				const bool ScrollInputActive =
					Input()->KeyPress(KEY_MOUSE_WHEEL_UP) ||
					Input()->KeyPress(KEY_MOUSE_WHEEL_DOWN) ||
					Input()->KeyPress(KEY_MOUSE_WHEEL_LEFT) ||
					Input()->KeyPress(KEY_MOUSE_WHEEL_RIGHT);
				const bool CanPrewarmSettings = SettingsRuntimeWarmupShouldRun(
					g_Config.m_QmSettingsPrewarm != 0,
					m_GamePage == PAGE_SETTINGS,
					Ui()->ActiveItem() != nullptr,
					ScrollInputActive,
					m_SettingsPageSwitchActive || TransitionActive,
					m_SettingsScrollActive);
				if(CanPrewarmSettings && MenuOpenFrame > 0)
					PrewarmVisibleSettingsResources(MainView);
				if(m_GamePage != PAGE_CALLVOTE)
					m_QmVoteMenu.m_Loader.Suspend();
				if(m_GamePage == PAGE_GAME)
				{
					CPerfTimer StageTimer;
					RenderGame(MainView);
					LogPerfStage(Client(), "ingame_esc_tab_content", StageTimer.ElapsedMs(), TransitionActive, aEscPerfExtra);
				}
				else if(m_GamePage == PAGE_PLAYERS)
				{
					CPerfTimer StageTimer;
					RenderPlayers(MainView);
					LogPerfStage(Client(), "ingame_esc_tab_content", StageTimer.ElapsedMs(), TransitionActive, aEscPerfExtra);
				}
				else if(m_GamePage == PAGE_SERVER_INFO)
				{
					CPerfTimer StageTimer;
					RenderServerInfo(MainView);
					const double StageDurationMs = StageTimer.ElapsedMs();
					LogPerfStage(Client(), "ingame_server_info_layout", StageDurationMs, TransitionActive, aEscPerfExtra);
					LogPerfStage(Client(), "ingame_esc_tab_content", StageDurationMs, TransitionActive, aEscPerfExtra);
				}
				else if(m_GamePage == PAGE_NETWORK)
				{
					CPerfTimer StageTimer;
					RenderInGameNetwork(MainView);
					LogPerfStage(Client(), "ingame_esc_tab_content", StageTimer.ElapsedMs(), TransitionActive, aEscPerfExtra);
				}
				else if(m_GamePage == PAGE_GHOST)
				{
					CPerfTimer StageTimer;
					RenderGhost(MainView);
					LogPerfStage(Client(), "ingame_esc_tab_content", StageTimer.ElapsedMs(), TransitionActive, aEscPerfExtra);
				}
				else if(m_GamePage == PAGE_RANK_DEMO)
				{
					CPerfTimer StageTimer;
					RenderRankDemo(MainView);
					LogPerfStage(Client(), "ingame_esc_tab_content", StageTimer.ElapsedMs(), TransitionActive, aEscPerfExtra);
				}
				else if(m_GamePage == PAGE_UNFINISHED_MAPS)
				{
					CPerfTimer StageTimer;
					RenderUnfinishedMaps(MainView);
					LogPerfStage(Client(), "ingame_esc_tab_content", StageTimer.ElapsedMs(), TransitionActive, aEscPerfExtra);
				}
				else if(m_GamePage == PAGE_CALLVOTE)
				{
					CPerfTimer StageTimer;
					RenderServerControl(MainView);
					LogPerfStage(Client(), "ingame_esc_tab_content", StageTimer.ElapsedMs(), TransitionActive, aEscPerfExtra);
				}
				else if(m_GamePage == PAGE_DEMOS)
				{
					CPerfTimer StageTimer;
					RenderDemoBrowser(MainView);
					LogPerfStage(Client(), "ingame_esc_tab_content", StageTimer.ElapsedMs(), TransitionActive, aEscPerfExtra);
				}
				else if(m_GamePage == PAGE_SETTINGS)
				{
					CPerfTimer StageTimer;
					if(m_MenuOpenFrame <= 2 || m_SettingsTextVisibleLatencyActive)
						PrebuildVisibleSettingsMenuTextPool(64);
					RenderSettings(MainView);
					LogPerfStage(Client(), "ingame_esc_tab_content", StageTimer.ElapsedMs(), TransitionActive, aEscPerfExtra);
				}
				else
				{
					dbg_assert_failed("Invalid m_GamePage: %d", m_GamePage);
				}
				char aContentExtra[128];
				str_format(aContentExtra, sizeof(aContentExtra), "page=%s transition=%d", pPageName, TransitionActive ? 1 : 0);
				LogPerfStage(Client(), "ingame_page_content", ContentTimer.ElapsedMs(), TransitionActive, aContentExtra);
				if(Client()->State() != ClientState)
				{
					if(ContentTransitionActive)
						Ui()->ClipDisable();
					const double TotalDurationMs = RenderTimer.ElapsedMs();
					LogPerfStage(Client(), "menus_render_total", TotalDurationMs, true, "state=changed_during_ingame_content");
					RecordSettingsPerfWindowFrame(TotalDurationMs);
					return;
				}

				if(ContentTransitionActive)
				{
					Ui()->ClipDisable();
				}
			}
			break;

		case IClient::STATE_DEMOPLAYBACK:
			if(m_Popup != POPUP_NONE && !SecondaryOverlay)
			{
				CPerfTimer StageTimer;
				RenderPopupFullscreen(Screen);
				LogPerfStage(Client(), "popup_fullscreen", StageTimer.ElapsedMs());
			}
			else
			{
				CPerfTimer StageTimer;
				RenderDemoPlayer(Screen);
				// 合影预览自带的 HUD：只在会话里出现，菜单页不铺，因此和回放 HUD 同层。
				RenderQmPoseHud(Screen);
				LogPerfStage(Client(), "demo_player", StageTimer.ElapsedMs());
			}
			break;
		}
	}

	BackgroundRender.reset();

	// 启动赞助提醒浮层：只在主菜单静止时出现，避免盖住交互中的菜单内容。
	if(!RenderStandaloneBindWorkspace && ClientState == IClient::STATE_OFFLINE && m_Popup == POPUP_NONE && !m_ShowStart)
	{
		CPerfTimer StageTimer;
		RenderSponsorNudge(Screen);
		LogPerfStage(Client(), "sponsor_nudge", StageTimer.ElapsedMs());
	}

	{
		CPerfTimer StageTimer;
		if(!GameClient()->m_GameConsole.IsActive())
		{
			const ITextRender::CScopedDrawCache PopupText(*TextRender(), IsSettingsPageActive());
			Ui()->RenderPopupMenus();
		}
		LogPerfStage(Client(), "popup_menus", StageTimer.ElapsedMs());
	}

	// 轻提示位于所有弹层之上，只是画面，不参与命中测试，也不抢焦点。
	qm_ui::RenderToasts(Ui());

	// Prevent UI elements from being hovered while a key reader is active
	if(GameClient()->m_KeyBinder.IsActive())
	{
		Ui()->SetHotItem(nullptr);
	}

	// Handle this escape hotkey after popup menus
	if(!m_ShowStart && ClientState == IClient::STATE_OFFLINE && Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE))
	{
		m_ShowStart = true;
	}

	char aTotalExtra[96];
	str_format(aTotalExtra, sizeof(aTotalExtra), "state=%s active=%d", ClientStateName(ClientState), IsActive() ? 1 : 0);
	const double TotalDurationMs = RenderTimer.ElapsedMs();
	LogPerfStage(Client(), "menus_render_total", TotalDurationMs, false, aTotalExtra);
	RecordSettingsPerfWindowFrame(TotalDurationMs);
}

static CUi::SConfirmPopupContext::EConfirmationResult ReadFullscreenConfirmation(CUi &Ui, bool CancelClicked, bool ConfirmClicked)
{
	const bool Escape = Ui.ConsumeHotkey(CUi::HOTKEY_ESCAPE);
	const bool Enter = Ui.ConsumeHotkey(CUi::HOTKEY_ENTER);
	if(CancelClicked || Escape)
		return CUi::SConfirmPopupContext::CANCELED;
	if(ConfirmClicked || Enter)
		return CUi::SConfirmPopupContext::CONFIRMED;
	return CUi::SConfirmPopupContext::UNSET;
}

void CMenus::RenderPopupFullscreen(CUIRect Screen)
{
	const bool DemoRenderPopup = m_Popup == POPUP_RENDER_DEMO;
	// 合影地图选择复用渲染回放弹窗的紧凑外壳：同样的 12 内边距、16px 左对齐标题，
	// 不再走另外那套 24px 居中标题 + 大片留白的通用弹窗。
	const bool PoseMapPopup = m_Popup == POPUP_QM_POSE_MAP;
	const bool CompactPopup = DemoRenderPopup || PoseMapPopup;
#if defined(CONF_VIDEORECORDER)
	const float DemoRenderContentHeight = qm_demo_ui::RenderContentHeight(Client()->State() == IClient::STATE_ONLINE);
#endif
	if(m_Popup == POPUP_QM_UPDATE)
	{
		return;
	}
	// 公告内容使用公共二级面板外壳，业务滚动区由公告模块维护。
	if(m_Popup == POPUP_QM_NEW_FEATURES)
	{
		return;
	}

	char aBuf[1536];
	const char *pTitle = "";
	const char *pExtraText = "";
	const char *pButtonText = "";
	bool TopAlign = false;

	ColorRGBA BgColor = ColorRGBA(0.0f, 0.0f, 0.0f, 0.5f);
	if(m_Popup == POPUP_DISCONNECTED)
	{
		pTitle = Client()->LastDisconnectWasSilent() && Client()->ReconnectTime() == 0 ? Localize("Silent disconnect") : Localize("Disconnected");
		pExtraText = Client()->ErrorString();
		pButtonText = Localize("Ok");
		if(Client()->ReconnectTime() > 0)
		{
			str_format(aBuf, sizeof(aBuf), Localize("Reconnect in %d sec"), (int)((Client()->ReconnectTime() - time_get()) / time_freq()) + 1);
			pTitle = Client()->ErrorString();
			pExtraText = aBuf;
			pButtonText = Localize("Abort");
		}
	}
	else if(m_Popup == POPUP_RENAME_DEMO)
	{
		dbg_assert(m_DemolistSelectedIndex >= 0, "m_DemolistSelectedIndex invalid for POPUP_RENAME_DEMO");
		pTitle = m_vpFilteredDemos[m_DemolistSelectedIndex]->m_IsDir ? Localize("Rename folder") : (DemoBrowserBrowsingScreenshots() ? Localize("Rename screenshot") : Localize("Rename demo"));
	}
#if defined(CONF_VIDEORECORDER)
	else if(m_Popup == POPUP_RENDER_DEMO)
	{
		pTitle = Localize("Render demo");
	}
	else if(m_Popup == POPUP_RENDER_DONE)
	{
		pTitle = Localize("Render complete");
	}
#endif
	else if(m_Popup == POPUP_PASSWORD)
	{
		pTitle = Localize("Password incorrect");
		pButtonText = Localize("Try again");
	}
	else if(m_Popup == POPUP_RESTART)
	{
		pTitle = Localize("Restart");
		pExtraText = Localize("Are you sure that you want to restart?");
	}
	else if(m_Popup == POPUP_QUIT)
	{
		pTitle = Localize("Quit");
		// 更新已就绪时，退出会顺手安装：先把这件事讲清楚，别让用户以为是普通退出。
		// 显式「退出并安装」同样走这里，所以文案对两种情况都成立。
		const bool InstallsUpdate = m_QuitInstallsUpdate ||
					    (GameClient()->m_TClient.QmClientUpdateStatus() == EQmClientUpdateStatus::READY && g_Config.m_QmUpdateInstallOnExit);
		if(InstallsUpdate)
			pExtraText = Localize("An update is ready. Quitting now installs it; the client will restart when the installer finishes.");
		else
			pExtraText = Localize("Are you sure that you want to quit?");
	}
	else if(m_Popup == POPUP_FIRST_LAUNCH)
	{
		pTitle = Localize("Welcome to DDNet");
		str_format(aBuf, sizeof(aBuf), "%s\n\n%s\n\n%s\n\n%s",
			Localize("DDraceNetwork is a cooperative online game where the goal is for you and your group of tees to reach the finish line of the map. As a newcomer you should start on Novice servers, which host the easiest maps. Consider the ping to choose a server close to you."),
			Localize("Use k key to kill (restart), q to pause and watch other players. See settings for other key binds."),
			Localize("It's recommended that you check the settings to adjust them to your liking before joining a server."),
			Localize("Please enter your nickname below."));
		pExtraText = aBuf;
		pButtonText = Localize("Ok");
		TopAlign = true;
	}
	else if(m_Popup == POPUP_JOIN_TUTORIAL)
	{
		pTitle = Localize("Joining Tutorial server");
	}
	else if(m_Popup == POPUP_QM_POSE_MAP)
	{
		pTitle = Localize("Select map for the pose file");
	}
	else if(m_Popup == POPUP_POINTS)
	{
		pTitle = Localize("Existing Player");
		if(Client()->InfoState() == IClient::EInfoState::SUCCESS && Client()->Points() > 50)
		{
			str_format(aBuf, sizeof(aBuf), Localize("Your nickname '%s' is already used (%d points). Do you still want to use it?"), Client()->PlayerName(), Client()->Points());
			pExtraText = aBuf;
			TopAlign = true;
		}
		else
		{
			pExtraText = Localize("Checking for existing player with your name");
		}
	}
	else if(m_Popup == POPUP_WARNING)
	{
		BgColor = ColorRGBA(0.5f, 0.0f, 0.0f, 0.7f);
		pTitle = m_aMessageTopic;
		pExtraText = m_aMessageBody;
		pButtonText = m_aMessageButton;
		TopAlign = true;
	}
	else if(m_Popup == POPUP_SAVE_SKIN)
	{
		pTitle = Localize("Save skin");
		pExtraText = Localize("Are you sure you want to save your skin? If a skin with this name already exists, it will be replaced.");
	}

	CUIRect Box, Part;
	Box = Screen;
	if(m_Popup != POPUP_FIRST_LAUNCH)
	{
		Box.Margin(QmUiCenteredMargin(Box, 150.0f, 300.0f, 300.0f), &Box);
	}
#if defined(CONF_VIDEORECORDER)
	if(DemoRenderPopup)
		Box = qm_demo_ui::PopupRect(Screen, DemoRenderContentHeight + 86.0f);
#endif
	// 合影地图选择：高度跟着可见行数走，不预留空白；渲染时多两行（输出格式 + 分辨率倍数）。
	if(PoseMapPopup)
	{
		const int RenderRows = m_QmPoseMap.m_RenderMode ? qm_demo_ui::POSE_MAP_RENDER_ROWS : 0;
		Box = qm_demo_ui::PopupRect(Screen, qm_demo_ui::PoseMapContentHeight(QmPoseMapRowCount(), RenderRows) + qm_demo_ui::POPUP_CHROME_HEIGHT);
	}

	// Background
	CUIRect PopupBounds = Box;
	Box.Draw(BgColor, IGraphics::CORNER_ALL, ui_token::radius::CARD);
	// 弹层自己的标题、正文等空白点击也属于弹层，不能落成「菜单外」。
	AddMenuHitRegion(PopupBounds);
	if(CompactPopup)
		Box.Margin(12.0f, &Box);

	// Title
	{
		CUIRect Title;
		Box.HSplitTop(CompactPopup ? 0.0f : 20.0f, nullptr, &Box);
		Box.HSplitTop(CompactPopup ? 22.0f : 24.0f, &Title, &Box);
		Box.HSplitTop(CompactPopup ? 6.0f : 20.0f, nullptr, &Box);
		Title.VMargin(CompactPopup ? 0.0f : 20.0f, &Title);

		const float TitleFontSize = CompactPopup ? 16.0f : 24.0f;
		if(TextRender()->TextWidth(TitleFontSize, pTitle) > Title.w)
			Ui()->DoLabel(&Title, pTitle, TitleFontSize, TEXTALIGN_ML, {.m_MaxWidth = Title.w});
		else
			Ui()->DoLabel(&Title, pTitle, TitleFontSize, CompactPopup ? TEXTALIGN_ML : TEXTALIGN_MC);
	}

	const bool SilentReconnectPopup = m_Popup == POPUP_DISCONNECTED && Client()->CanReconnectLastServer() && Client()->ReconnectTime() == 0;
	constexpr float ButtonRowHeight = 24.0f;
	constexpr float ButtonGap = 8.0f;
	const bool TwoButtonRows = Box.w < 340.0f;
	if(SilentReconnectPopup)
	{
		Box.HSplitBottom(20.0f, &Box, nullptr);
		Box.HSplitBottom(TwoButtonRows ? 2.0f * ButtonRowHeight + ButtonGap : ButtonRowHeight, &Box, &Part);
		Box.HSplitBottom(ButtonGap, &Box, nullptr);
	}

	// Extra text (optional)
	if(m_Popup != POPUP_JOIN_TUTORIAL && !CompactPopup)
	{
		CUIRect ExtraText = Box;
		if(!SilentReconnectPopup)
			Box.HSplitTop(24.0f, &ExtraText, &Box);
		ExtraText.VMargin(20.0f, &ExtraText);
		if(pExtraText[0] != '\0')
		{
			const float ExtraTextFontSize = m_Popup == POPUP_FIRST_LAUNCH ? 16.0f : 20.0f;

			if(TopAlign)
				Ui()->DoLabel(&ExtraText, pExtraText, ExtraTextFontSize, TEXTALIGN_TL, {.m_MaxWidth = ExtraText.w});
			else if(TextRender()->TextWidth(ExtraTextFontSize, pExtraText) > ExtraText.w)
				Ui()->DoLabel(&ExtraText, pExtraText, ExtraTextFontSize, TEXTALIGN_ML, {.m_MaxWidth = ExtraText.w});
			else
				Ui()->DoLabel(&ExtraText, pExtraText, ExtraTextFontSize, TEXTALIGN_MC);
		}
	}

	if(m_Popup == POPUP_QUIT || m_Popup == POPUP_RESTART)
	{
		CUIRect Yes, No;
		Box.HSplitBottom(20.f, &Box, &Part);
		Box.HSplitBottom(24.f, &Box, &Part);

		// additional info
		const char *pUnsavedInfo = nullptr;
		if(GameClient()->Editor()->HasUnsavedData())
			pUnsavedInfo = Localize("There's an unsaved map in the editor, you might want to save it.");
		else if(GameClient()->m_TouchControls.HasEditingChanges() || m_MenusIngameTouchControls.UnsavedChanges())
			pUnsavedInfo = Localize("There's an unsaved change in the touch controls editor, you might want to save it.");
		if(pUnsavedInfo != nullptr)
		{
			// 与标题、问句保持同一水平居中。多行标签的对齐只作用于整个文本块，
			// 逐行绘制才能让第二行也居中，否则它会贴在文本块的左边。
			Box.VMargin(20.f, &Box);
			constexpr float InfoFontSize = 20.0f;
			constexpr float InfoLineHeight = 24.0f;
			// 原来用 "\n\n" 空一行，逐行绘制时用同一行距保持节奏不变。
			constexpr float InfoLineGap = 16.0f;
			constexpr float InfoBlockHeight = InfoLineHeight * 2.0f + InfoLineGap;
			CUIRect Info = Box;
			Info.HSplitTop(maximum(0.0f, (Info.h - InfoBlockHeight) * 0.5f), nullptr, &Info);
			CUIRect InfoLine;
			Info.HSplitTop(InfoLineHeight, &InfoLine, &Info);
			Ui()->DoLabel(&InfoLine, pUnsavedInfo, InfoFontSize, TEXTALIGN_MC, {.m_MaxWidth = InfoLine.w});
			Info.HSplitTop(InfoLineGap, nullptr, &Info);
			Info.HSplitTop(InfoLineHeight, &InfoLine, &Info);
			Ui()->DoLabel(&InfoLine, Localize("Continue anyway?"), InfoFontSize, TEXTALIGN_MC);
		}

		// buttons
		Part.VMargin(80.0f, &Part);
		Part.VSplitMid(&No, &Yes);
		Yes.VMargin(20.0f, &Yes);
		No.VMargin(20.0f, &No);

		static CButtonContainer s_ButtonAbort;
		if(DoButton_Menu(&s_ButtonAbort, Localize("No"), 0, &No) || Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE))
		{
			m_QuitInstallsUpdate = false;
			m_Popup = POPUP_NONE;
		}

		static CButtonContainer s_ButtonTryAgain;
		if(DoButton_Menu(&s_ButtonTryAgain, Localize("Yes"), 0, &Yes) || Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER))
		{
			if(m_Popup == POPUP_RESTART)
			{
				m_Popup = POPUP_NONE;
				Client()->Restart();
			}
			else
			{
				// 安装意图必须在退出前落到 TClient：退出流程只看得到那个标志，
				// 否则关掉 qm_update_install_on_exit 时点「退出并安装」只会退出。
				const bool InstallUpdate = m_Popup == POPUP_QUIT && m_QuitInstallsUpdate;
				m_QuitInstallsUpdate = false;
				m_Popup = POPUP_NONE;
				if(InstallUpdate)
					GameClient()->m_TClient.RequestQmClientUpdateInstallOnExit();
				Client()->Quit();
			}
		}
	}
	else if(m_Popup == POPUP_PASSWORD)
	{
		Box.HSplitBottom(20.0f, &Box, nullptr);
		Box.HSplitBottom(24.0f, &Box, &Part);
		Part.VMargin(100.0f, &Part);

		CUIRect TryAgain, Abort;
		Part.VSplitMid(&Abort, &TryAgain, 40.0f);

		static CButtonContainer s_ButtonAbort;
		const bool CancelClicked = DoButton_Menu(&s_ButtonAbort, Localize("Abort"), 0, &Abort);
		static CButtonContainer s_ButtonTryAgain;
		const bool ConfirmClicked = DoButton_Menu(&s_ButtonTryAgain, Localize("Try again"), 0, &TryAgain);
		const auto Confirmation = ReadFullscreenConfirmation(*Ui(), CancelClicked, ConfirmClicked);
		if(Confirmation == CUi::SConfirmPopupContext::CANCELED)
			m_Popup = POPUP_NONE;

		const NETADDR *pServerAddr = Client()->ServerAddress();
		char aAddr[NETADDR_MAXSTRSIZE] = "";
		if(pServerAddr)
			net_addr_str(pServerAddr, aAddr, sizeof(aAddr), true);

		Box.VMargin(60.0f, &Box);
		Box.HSplitBottom(32.0f, &Box, nullptr);
		Box.HSplitBottom(24.0f, &Box, &Part);

		CUIRect Label, TextBox;
		Part.VSplitLeft(100.0f, &Label, &TextBox);
		TextBox.VSplitLeft(20.0f, nullptr, &TextBox);
		Ui()->DoLabel(&Label, Localize("Password"), 18.0f, TEXTALIGN_ML);
		IUiContext PasswordPopupTextInputCtx;
		PasswordPopupTextInputCtx.m_pUi = Ui();
		PasswordPopupTextInputCtx.m_ScopeHash = MakeUiScopeHash("password_popup_text_input");
		ui_widget::SInputFieldOptions PasswordInputOptions;
		PasswordInputOptions.m_Clearable = true;
		PasswordInputOptions.m_FontSize = 12.0f;
		ui_widget::InputField(PasswordPopupTextInputCtx, &m_PasswordInput, TextBox, PasswordInputOptions);

		Box.HSplitBottom(32.0f, &Box, nullptr);
		Box.HSplitBottom(24.0f, &Box, &Part);

		CUIRect Address;
		Part.VSplitLeft(100.0f, &Label, &Address);
		Address.VSplitLeft(20.0f, nullptr, &Address);
		Ui()->DoLabel(&Label, Localize("Address"), 18.0f, TEXTALIGN_ML);
		Ui()->DoLabel(&Address, aAddr, 18.0f, TEXTALIGN_ML);

		const CServerBrowser::CServerEntry *pEntry = pServerAddr ? ServerBrowser()->Find(*pServerAddr) : nullptr;
		if(pEntry != nullptr && pEntry->m_GotInfo)
		{
			const CCommunity *pCommunity = ServerBrowser()->Community(pEntry->m_Info.m_aCommunityId);
			const CCommunityIcon *pIcon = pCommunity == nullptr ? nullptr : m_CommunityIcons.Find(pCommunity->Id());

			Box.HSplitBottom(32.0f, &Box, nullptr);
			Box.HSplitBottom(24.0f, &Box, &Part);

			CUIRect Name;
			Part.VSplitLeft(100.0f, &Label, &Name);
			Name.VSplitLeft(20.0f, nullptr, &Name);
			if(pIcon != nullptr)
			{
				CUIRect Icon;
				static char s_CommunityTooltipButtonId;
				Name.VSplitLeft(2.5f * Name.h, &Icon, &Name);
				m_CommunityIcons.Render(pIcon, Icon, true);
				Ui()->DoButtonLogic(&s_CommunityTooltipButtonId, 0, &Icon, BUTTONFLAG_NONE);
				GameClient()->m_Tooltips.DoToolTip(&s_CommunityTooltipButtonId, &Icon, pCommunity->Name());
			}

			Ui()->DoLabel(&Label, Localize("Name"), 18.0f, TEXTALIGN_ML);
			Ui()->DoLabel(&Name, pEntry->m_Info.m_aName, 18.0f, TEXTALIGN_ML);
		}
		if(Confirmation == CUi::SConfirmPopupContext::CONFIRMED)
			Client()->Connect(aAddr, g_Config.m_Password);
	}
	else if(m_Popup == POPUP_QM_POSE_MAP)
	{
		RenderQmPoseMapPopup(Box);
	}
	else if(m_Popup == POPUP_LANGUAGE)
	{
		CUIRect Button;
		Screen.Margin(QmUiCenteredMargin(Screen, 150.0f, 300.0f, 300.0f), &Box);
		Box.HSplitTop(20.0f, nullptr, &Box);
		Box.HSplitBottom(20.0f, &Box, nullptr);
		Box.HSplitBottom(24.0f, &Box, &Button);
		Box.HSplitBottom(20.0f, &Box, nullptr);
		Box.VMargin(20.0f, &Box);
		const bool Activated = RenderLanguageSelection(Box);
		Button.VMargin(120.0f, &Button);

		static CButtonContainer s_Button;
		if(DoButton_Menu(&s_Button, Localize("Ok"), 0, &Button) || Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE) || Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER) || Activated)
			m_Popup = POPUP_FIRST_LAUNCH;
	}
	else if(m_Popup == POPUP_RENAME_DEMO)
	{
		CUIRect Label, TextBox, Ok, Abort;
		IUiContext DemoRenameTextInputCtx;
		DemoRenameTextInputCtx.m_pUi = Ui();
		DemoRenameTextInputCtx.m_pAnim = &GameClient()->UiRuntimeV2()->AnimRuntime();
		DemoRenameTextInputCtx.m_pTree = &GameClient()->UiRuntimeV2()->Tree();
		DemoRenameTextInputCtx.m_ScopeHash = MakeUiScopeHash("demo_rename_text_input");
		DemoRenameTextInputCtx.m_FrameDt = GameClient()->UiRuntimeV2()->FrameDt();

		Box.HSplitBottom(20.f, &Box, &Part);
		Box.HSplitBottom(24.f, &Box, &Part);
		Part.VMargin(80.0f, &Part);

		Part.VSplitMid(&Abort, &Ok);

		Ok.VMargin(20.0f, &Ok);
		Abort.VMargin(20.0f, &Abort);

		static CButtonContainer s_ButtonAbort;
		if(DoButton_Menu(&s_ButtonAbort, Localize("Abort"), 0, &Abort) || Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE))
			m_Popup = POPUP_NONE;

		static CButtonContainer s_ButtonOk;
		if(DoButton_Menu(&s_ButtonOk, Localize("Ok"), 0, &Ok) || Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER))
		{
			m_Popup = POPUP_NONE;
			// rename demo
			CDemoItem *pSelectedDemoItem = m_vpFilteredDemos[m_DemolistSelectedIndex];
			const bool BrowsingScreenshots = DemoBrowserBrowsingScreenshots();
			char aBufOld[IO_MAX_PATH_LENGTH];
			str_format(aBufOld, sizeof(aBufOld), "%s/%s", m_aCurrentDemoFolder, pSelectedDemoItem->m_aFilename);
			// 目录按输入名改；文件由 RenameTargetName 保证带扩展名（旧实现会漏掉 ".demo"，
			// 文件随后被浏览器的扩展名过滤挡掉，看起来就像重命名后消失了）。
			const std::string TargetName = pSelectedDemoItem->m_IsDir ? std::string(m_DemoRenameInput.GetString()) : qmclient::media_paths::RenameTargetName(m_DemoRenameInput.GetString(), pSelectedDemoItem->m_aFilename, BrowsingScreenshots);
			char aBufNew[IO_MAX_PATH_LENGTH];
			str_format(aBufNew, sizeof(aBufNew), "%s/%s", m_aCurrentDemoFolder, TargetName.c_str());

			if(str_comp(aBufOld, aBufNew) == 0)
			{
				// Nothing to rename, also same capitalization
			}
			else if(!str_valid_filename(m_DemoRenameInput.GetString()))
			{
				qm_ui::Toast(EQmToastKind::FAILED, Localize("This name cannot be used for files and folders"));
			}
			else if(str_utf8_comp_nocase(aBufOld, aBufNew) != 0 && // Allow renaming if it only changes capitalization to support case-insensitive filesystems
				Storage()->FileExists(aBufNew, pSelectedDemoItem->m_StorageType))
			{
				qm_ui::Toast(EQmToastKind::FAILED, BrowsingScreenshots ? Localize("A screenshot with this name already exists") : Localize("A demo with this name already exists"));
			}
			else if(Storage()->FolderExists(aBufNew, pSelectedDemoItem->m_StorageType))
			{
				qm_ui::Toast(EQmToastKind::FAILED, Localize("A folder with this name already exists"));
			}
			else if(Storage()->RenameFile(aBufOld, aBufNew, pSelectedDemoItem->m_StorageType))
			{
				// 用最终文件名（含扩展名）回填选择名，否则 DemolistOnUpdate 按 m_aName 找不到它，
				// 列表会失去选中项。目录的 m_aName 带结尾斜杠。
				str_copy(m_aCurrentDemoSelectionName, fs_filename(aBufNew));
				if(pSelectedDemoItem->m_IsDir)
					str_append(m_aCurrentDemoSelectionName, "/", sizeof(m_aCurrentDemoSelectionName));
				DemolistPopulate();
				DemolistOnUpdate(false);
			}
			else
			{
				qm_ui::Toast(EQmToastKind::FAILED, pSelectedDemoItem->m_IsDir ? Localize("Unable to rename the folder") : (BrowsingScreenshots ? Localize("Unable to rename the screenshot") : Localize("Unable to rename the demo")));
			}
		}

		Box.HSplitBottom(60.f, &Box, &Part);
		Box.HSplitBottom(24.f, &Box, &Part);

		Part.VSplitLeft(60.0f, nullptr, &Label);
		Label.VSplitLeft(120.0f, nullptr, &TextBox);
		TextBox.VSplitLeft(20.0f, nullptr, &TextBox);
		TextBox.VSplitRight(60.0f, &TextBox, nullptr);
		Ui()->DoLabel(&Label, Localize("New name:"), 18.0f, TEXTALIGN_ML);
		ui_widget::SInputFieldOptions RenameInputOptions;
		RenameInputOptions.m_pPlaceholder = Localize("New name");
		RenameInputOptions.m_FontSize = 12.0f;
		RenameInputOptions.m_Clearable = true;
		ui_widget::InputField(DemoRenameTextInputCtx, &m_DemoRenameInput, TextBox, RenameInputOptions);
	}
#if defined(CONF_VIDEORECORDER)
	else if(m_Popup == POPUP_RENDER_DEMO)
	{
		// 覆盖确认的结果：确认才启动渲染，取消/被切页收掉时留在渲染页。
		if(gs_ReplaceVideoPending)
		{
			const CUi::SConfirmPopupContext::EConfirmationResult Result = gs_ReplaceVideoConfirm.m_Result;
			if(Result != CUi::SConfirmPopupContext::UNSET || !Ui()->IsPopupOpen(&gs_ReplaceVideoConfirm))
			{
				gs_ReplaceVideoPending = false;
				if(Result == CUi::SConfirmPopupContext::CONFIRMED)
				{
					m_Popup = POPUP_NONE;
					PopupConfirmDemoReplaceVideo();
				}
			}
		}

		CUIRect Row, Ok, Abort;

		Box.HSplitBottom(26.0f, &Box, &Row);
		Box.HSplitBottom(8.0f, &Box, nullptr);
		Row.VMargin(40.0f, &Row);
		Row.VSplitMid(&Abort, &Ok, 40.0f);

		static CButtonContainer s_ButtonAbort;
		if(DoButton_Menu(&s_ButtonAbort, Localize("Abort"), 0, &Abort) || Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE))
		{
			m_DemoRenderInput.Clear();
			m_DemoRenderRangeStart.Clear();
			m_DemoRenderRangeEnd.Clear();
			m_DemoRenderEncoder.Clear();
			m_DemoRenderQuality.Clear();
			m_DemoRenderContainer.Clear();
			m_DemoRenderOutputWidth.Clear();
			m_DemoRenderOutputHeight.Clear();
			m_DemoRenderGop.Clear();
			m_DemoRenderPresetSel = -1;
			m_DemoRenderPixelFormat = -1;
			m_DemoRenderFsaa = -2;
			m_DemoRenderResolutionPreset = -1;
			m_HasPendingDemoRenderSource = false;
			m_Popup = POPUP_NONE;
		}

		static CButtonContainer s_ButtonOk;
		if(DoButton_Menu(&s_ButtonOk, Localize("Ok"), 0, &Ok) || Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER))
		{
			m_Popup = POPUP_NONE;
			// render video
			char aVideoPath[IO_MAX_PATH_LENGTH];
			const char *pContainer = m_DemoRenderContainer.GetString()[0] != '\0' ? m_DemoRenderContainer.GetString() : "mp4";
			const std::string VideoPath = qmclient::media_paths::Resolve(Storage(), g_Config, (std::string("videos/") + m_DemoRenderInput.GetString() + "." + pContainer).c_str());
			str_copy(aVideoPath, VideoPath.c_str());

			if(!str_valid_filename(m_DemoRenderInput.GetString()))
			{
				// 点 Ok 时已经关掉了渲染页，这里把它恢复回来，方便直接改名字。
				m_Popup = POPUP_RENDER_DEMO;
				qm_ui::Toast(EQmToastKind::FAILED, Localize("This name cannot be used for files and folders"));
			}
			else if(!qmclient::media_paths::PrepareWrite(Storage(), VideoPath))
			{
				m_Popup = POPUP_RENDER_DEMO;
				qm_ui::Toast(EQmToastKind::FAILED, Localize("Failed to save video"));
			}
			else if(Storage()->FolderExists(aVideoPath, IStorage::TYPE_SAVE_OR_ABSOLUTE))
			{
				m_Popup = POPUP_RENDER_DEMO;
				qm_ui::Toast(EQmToastKind::FAILED, Localize("A folder with this name already exists"));
			}
			else if(Storage()->FileExists(aVideoPath, IStorage::TYPE_SAVE_OR_ABSOLUTE))
			{
				char aMessage[128 + IO_MAX_PATH_LENGTH];
				str_format(aMessage, sizeof(aMessage), Localize("File '%s' already exists, do you want to overwrite it?"), m_DemoRenderInput.GetString());
				gs_ReplaceVideoConfirm.Reset();
				gs_ReplaceVideoConfirm.DefaultButtons();
				gs_ReplaceVideoConfirm.m_Tone = CUi::SConfirmPopupContext::ETone::DANGER;
				str_copy(gs_ReplaceVideoConfirm.m_aMessage, aMessage, sizeof(gs_ReplaceVideoConfirm.m_aMessage));
				m_Popup = POPUP_RENDER_DEMO;
				Ui()->ShowPopupConfirm(Ui()->MouseX(), Ui()->MouseY(), &gs_ReplaceVideoConfirm);
				gs_ReplaceVideoPending = true;
			}
			else
			{
				PopupConfirmDemoReplaceVideo();
			}
		}

		static CScrollRegion s_DemoRenderScroll;
		vec2 ScrollOffset;
		s_DemoRenderScroll.Begin(&Box, &ScrollOffset);
		Box.y += ScrollOffset.y;
		Box.h = DemoRenderContentHeight;
		s_DemoRenderScroll.AddRect(Box);

		CUIRect Content = Box;
		Content.HSplitTop(qm_demo_ui::RENDER_TOP_GAP, nullptr, &Content);
		CUIRect Group;

		// 回放显示直接平铺（无折叠按钮）：显示按键/强弱钩/钩索强度三组段选。
		Content.HSplitTop(qm_demo_ui::DISPLAY_GROUP_HEIGHT, &Group, &Content);
		RenderDemoDisplaySettings(Group, !Ui()->IsPopupOpen(), false);
		Content.HSplitTop(qm_demo_ui::RENDER_SECTION_GAP, nullptr, &Content);

		// 视频导出：分辨率/编码器/容器/画质/导出预设/GOP/名称/范围。
		Content.HSplitTop(qm_demo_ui::EXPORT_GROUP_HEIGHT, &Group, &Content);
		RenderDemoExportSettings(Group);
		Content.HSplitTop(qm_demo_ui::RENDER_SECTION_GAP, nullptr, &Content);

		// 播放选项：HUD/聊天/声音与导出速度。
		Content.HSplitTop(qm_demo_ui::PLAYBACK_GROUP_HEIGHT, &Group, &Content);
		RenderDemoPlaybackSettings(Group);
		Content.HSplitTop(qm_demo_ui::RENDER_SECTION_GAP, nullptr, &Content);

		// 视频编码：CRF/渲染预设/录制帧率，改动即时写 g_Config。
		Content.HSplitTop(qm_demo_ui::ENCODE_HEIGHT, &Group, &Content);
		RenderDemoEncodeSettings(Group);

		// Warn about disconnect if online
		if(Client()->State() == IClient::STATE_ONLINE)
		{
			Content.HSplitTop(10.0f, nullptr, &Content);
			Content.HSplitTop(20.0f, &Row, &Content);
			SLabelProperties LabelProperties;
			LabelProperties.SetColor(ColorRGBA(1.0f, 0.0f, 0.0f));
			Ui()->DoLabel(&Row, Localize("You will be disconnected from the server."), 12.8f, TEXTALIGN_MC, LabelProperties);
		}
		s_DemoRenderScroll.End();
	}
	else if(m_Popup == POPUP_RENDER_DONE)
	{
		CUIRect Ok, OpenFolder;

		char aFilePath[IO_MAX_PATH_LENGTH];
		char aSaveFolder[IO_MAX_PATH_LENGTH];
		str_copy(aFilePath, m_aDemoRenderedVideoPath);
		str_copy(aSaveFolder, aFilePath);
		fs_parent_dir(aSaveFolder);

		Box.HSplitBottom(20.f, &Box, &Part);
		Box.HSplitBottom(24.f, &Box, &Part);
		Part.VMargin(80.0f, &Part);

		Part.VSplitMid(&OpenFolder, &Ok);

		Ok.VMargin(20.0f, &Ok);
		OpenFolder.VMargin(20.0f, &OpenFolder);

		static CButtonContainer s_ButtonOpenFolder;
		if(DoButton_Menu(&s_ButtonOpenFolder, Localize("Videos directory"), 0, &OpenFolder))
		{
			Client()->ViewFile(aSaveFolder);
		}

		static CButtonContainer s_ButtonOk;
		if(DoButton_Menu(&s_ButtonOk, Localize("Ok"), 0, &Ok) || Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER))
		{
			m_Popup = POPUP_NONE;
			m_DemoRenderInput.Clear();
			m_DemoRenderRangeStart.Clear();
			m_DemoRenderRangeEnd.Clear();
			m_DemoRenderEncoder.Clear();
			m_DemoRenderQuality.Clear();
			m_DemoRenderContainer.Clear();
			m_DemoRenderOutputWidth.Clear();
			m_DemoRenderOutputHeight.Clear();
			m_DemoRenderGop.Clear();
			m_DemoRenderPresetSel = -1;
			m_DemoRenderPixelFormat = -1;
			m_DemoRenderFsaa = -2;
			m_DemoRenderResolutionPreset = -1;
		}

		Box.HSplitBottom(160.f, &Box, &Part);
		Part.VMargin(20.0f, &Part);

		str_format(aBuf, sizeof(aBuf), Localize("Video was saved to '%s'"), aFilePath);

		SLabelProperties MessageProps;
		MessageProps.m_MaxWidth = (int)Part.w;
		Ui()->DoLabel(&Part, aBuf, 18.0f, TEXTALIGN_TL, MessageProps);
	}
#endif
	else if(m_Popup == POPUP_FIRST_LAUNCH)
	{
		CUIRect Label, TextBox, Skip, Join;
		IUiContext FirstLaunchTextInputCtx;
		FirstLaunchTextInputCtx.m_pUi = Ui();
		FirstLaunchTextInputCtx.m_pAnim = &GameClient()->UiRuntimeV2()->AnimRuntime();
		FirstLaunchTextInputCtx.m_pTree = &GameClient()->UiRuntimeV2()->Tree();
		FirstLaunchTextInputCtx.m_ScopeHash = MakeUiScopeHash("first_launch_text_input");
		FirstLaunchTextInputCtx.m_FrameDt = GameClient()->UiRuntimeV2()->FrameDt();

		Box.HSplitBottom(20.f, &Box, &Part);
		Box.HSplitBottom(24.f, &Box, &Part);
		Part.VMargin(80.0f, &Part);
		Part.VSplitMid(&Skip, &Join);
		Skip.VMargin(20.0f, &Skip);
		Join.VMargin(20.0f, &Join);

		static CButtonContainer s_JoinTutorialButton;
		const bool ConfirmClicked = DoButton_Menu(&s_JoinTutorialButton, Localize("Join Tutorial Server"), 0, &Join);
		static CButtonContainer s_SkipTutorialButton;
		const bool CancelClicked = DoButton_Menu(&s_SkipTutorialButton, Localize("Skip Tutorial"), 0, &Skip);
		const auto Confirmation = ReadFullscreenConfirmation(*Ui(), CancelClicked, ConfirmClicked);
		if(Confirmation != CUi::SConfirmPopupContext::UNSET)
		{
			Client()->RequestDDNetInfo();
			m_Popup = g_Config.m_BrIndicateFinished ? POPUP_POINTS : POPUP_NONE;
			if(Confirmation == CUi::SConfirmPopupContext::CONFIRMED)
				JoinTutorial();
			else
				m_JoinTutorial.m_Queued = false;
		}

		Box.HSplitBottom(20.f, &Box, &Part);
		Box.HSplitBottom(24.f, &Box, &Part);

		Part.VSplitLeft(30.0f, nullptr, &Part);
		str_format(aBuf, sizeof(aBuf), "%s\n(%s)",
			Localize("Show DDNet map finishes in server browser"),
			Localize("transmits your player name to info.ddnet.org"));

		if(DoButton_CheckBox(&g_Config.m_BrIndicateFinished, aBuf, g_Config.m_BrIndicateFinished, &Part))
			g_Config.m_BrIndicateFinished ^= 1;

		Box.HSplitBottom(20.f, &Box, &Part);
		Box.HSplitBottom(24.f, &Box, &Part);

		Part.VSplitLeft(60.0f, nullptr, &Label);
		Label.VSplitLeft(100.0f, nullptr, &TextBox);
		TextBox.VSplitLeft(20.0f, nullptr, &TextBox);
		TextBox.VSplitRight(60.0f, &TextBox, nullptr);
		Ui()->DoLabel(&Label, Localize("Nickname"), 16.0f, TEXTALIGN_ML);
		static CLineInput s_PlayerNameInput(g_Config.m_PlayerName, sizeof(g_Config.m_PlayerName));
		s_PlayerNameInput.SetEmptyText(Client()->PlayerName());
		ui_widget::SInputFieldOptions PlayerNameInputOptions;
		PlayerNameInputOptions.m_pPlaceholder = Client()->PlayerName();
		PlayerNameInputOptions.m_FontSize = 12.0f;
		PlayerNameInputOptions.m_Clearable = true;
		ui_widget::InputField(FirstLaunchTextInputCtx, &s_PlayerNameInput, TextBox, PlayerNameInputOptions);
	}
	else if(m_Popup == POPUP_JOIN_TUTORIAL)
	{
		CUIRect ButtonBar, StatusLabel, ProgressLabel, ProgressIndicator;
		Box.HSplitBottom(20.0f, &Box, nullptr);
		Box.HSplitBottom(24.0f, &Box, &ButtonBar);
		ButtonBar.VMargin(120.0f, &ButtonBar);
		Box.HSplitBottom(20.0f, &StatusLabel, nullptr);
		StatusLabel.VMargin(20.0f, &StatusLabel);
		StatusLabel.HSplitMid(&StatusLabel, &ProgressLabel);
		ProgressLabel.VSplitLeft(50.0f, &ProgressIndicator, &ProgressLabel);

		static CButtonContainer s_Button;
		if(DoButton_Menu(&s_Button, Localize("Cancel"), 0, &ButtonBar) ||
			Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE) ||
			Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER))
		{
			if(GameClient()->m_LocalServer.IsServerStarting())
				GameClient()->m_LocalServer.KillServer();
			m_Popup = POPUP_NONE;
			Ui()->SetActiveItem(nullptr);
			return;
		}

		if(m_JoinTutorial.m_Status == CJoinTutorial::EStatus::REFRESHING)
		{
			if(ServerBrowser()->IsGettingServerlist() ||
				Client()->InfoState() == IClient::EInfoState::LOADING)
			{
				// Still refreshing
			}
			else if(ServerBrowser()->IsServerlistError() ||
				Client()->InfoState() == IClient::EInfoState::ERROR)
			{
				m_JoinTutorial.m_Status = CJoinTutorial::EStatus::SERVER_LIST_ERROR;
			}
			else
			{
				const char *pAddr = ServerBrowser()->GetTutorialServer();
				if(pAddr)
				{
					Client()->Connect(pAddr);
				}
				else
				{
					m_JoinTutorial.m_Status = CJoinTutorial::EStatus::NO_TUTORIAL_AVAILABLE;
				}
			}
		}

		const char *pStatusLabel = nullptr;
		switch(m_JoinTutorial.m_Status)
		{
		case CJoinTutorial::EStatus::REFRESHING:
			pStatusLabel = Localize("Getting server list from master server");
			break;
		case CJoinTutorial::EStatus::SERVER_LIST_ERROR:
			pStatusLabel = Localize("Could not get server list from master server");
			break;
		case CJoinTutorial::EStatus::NO_TUTORIAL_AVAILABLE:
			pStatusLabel = Localize("There are no Tutorial servers available");
			break;
		}
		if(pStatusLabel != nullptr)
		{
			Ui()->DoLabel(&StatusLabel, pStatusLabel, 20.0f, TEXTALIGN_ML);
		}

		const char *pProgressLabel = nullptr;
		bool ProgressDeterminate = true;
		const float LastStateChangeSeconds = std::chrono::duration_cast<std::chrono::duration<float>>(time_get_nanoseconds() - m_JoinTutorial.m_StateChange).count();
		constexpr float RefreshDelay = 5.0f;

		if(m_JoinTutorial.m_Status == CJoinTutorial::EStatus::REFRESHING)
		{
			pProgressLabel = Localize("Please wait…");
			ProgressDeterminate = false;
		}
		else if(!m_JoinTutorial.m_TryRefresh)
		{
			if(!m_JoinTutorial.m_TriedRefresh)
			{
				m_JoinTutorial.m_TryRefresh = true;
				m_JoinTutorial.m_StateChange = time_get_nanoseconds();
			}
			else if(m_JoinTutorial.m_LocalServerState == CJoinTutorial::ELocalServerState::NOT_TRIED)
			{
				m_JoinTutorial.m_LocalServerState = CJoinTutorial::ELocalServerState::TRY;
				m_JoinTutorial.m_StateChange = time_get_nanoseconds();
			}
		}

		if(m_JoinTutorial.m_TryRefresh)
		{
			if(LastStateChangeSeconds >= RefreshDelay)
			{
				// Activate internet tab before joining tutorial to make sure the server info
				// for the tutorial servers is available.
				GameClient()->m_Menus.SetMenuPage(CMenus::PAGE_INTERNET);
				GameClient()->m_Menus.RefreshBrowserTab(true);
				m_JoinTutorial.m_Status = CJoinTutorial::EStatus::REFRESHING;
				m_JoinTutorial.m_TryRefresh = false;
				m_JoinTutorial.m_TriedRefresh = true;
				m_JoinTutorial.m_StateChange = time_get_nanoseconds();
			}
			else
			{
				pProgressLabel = Localize("Retrying…");
			}
		}

		const auto &&ShowFinalErrorMessage = [&]() {
			// 找不到教程服务器：短句 + 下一步建议，非阻断提示即可，不需要模态。
			qm_ui::Toast(EQmToastKind::FAILED, Localize("Could not find a Tutorial server. Check your internet connection."));
		};
		const auto &&RunServer = [&]() {
			char aMotd[256];
			str_copy(aMotd, "sv_motd \"");
			char *pDst = aMotd + str_length(aMotd);
			str_escape(&pDst, Localize("You're playing on a local server because no online Tutorial server could be found.\n\nYour record will only be saved locally."), aMotd + sizeof(aMotd) - 1);
			str_append(aMotd, "\"");
			if(GameClient()->m_LocalServer.RunServer({"sv_register 0", "sv_map Tutorial", aMotd}))
			{
				m_JoinTutorial.m_LocalServerState = CJoinTutorial::ELocalServerState::WAITING_START;
				m_JoinTutorial.m_StateChange = time_get_nanoseconds();
			}
			else
			{
				ShowFinalErrorMessage();
			}
		};
		if(m_JoinTutorial.m_LocalServerState == CJoinTutorial::ELocalServerState::TRY)
		{
			if(LastStateChangeSeconds >= RefreshDelay)
			{
				if(GameClient()->m_LocalServer.IsServerRunning())
				{
					GameClient()->m_LocalServer.KillServer();
					m_JoinTutorial.m_LocalServerState = CJoinTutorial::ELocalServerState::WAITING_STOP;
					m_JoinTutorial.m_StateChange = time_get_nanoseconds();
				}
				else
				{
					RunServer();
				}
			}
			else
			{
				pProgressLabel = Localize("Could not find online Tutorial server.\nStarting and connecting to local server…");
			}
		}
		else if(m_JoinTutorial.m_LocalServerState == CJoinTutorial::ELocalServerState::WAITING_STOP)
		{
			if(LastStateChangeSeconds >= 5.0f)
			{
				ShowFinalErrorMessage();
			}
			else
			{
				if(!GameClient()->m_LocalServer.IsServerRunning())
				{
					RunServer();
				}

				pProgressLabel = Localize("Waiting for local server to stop…");
				ProgressDeterminate = false;
			}
		}
		else if(m_JoinTutorial.m_LocalServerState == CJoinTutorial::ELocalServerState::WAITING_START)
		{
			if(GameClient()->m_LocalServer.IsServerStarting())
				m_JoinTutorial.m_StateChange = time_get_nanoseconds();
			if(LastStateChangeSeconds >= 5.0f && !GameClient()->m_LocalServer.IsServerStarting())
			{
				ShowFinalErrorMessage();
			}
			else
			{
				if(LastStateChangeSeconds >= 2.0f &&
					GameClient()->m_LocalServer.IsServerRunning())
				{
					GameClient()->m_LocalServer.Connect();
				}

				pProgressLabel = Localize("Waiting for local server to start…");
				ProgressDeterminate = false;
			}
		}

		if(pProgressLabel != nullptr)
		{
			ui_widget::DrawProgressRing(Ui(), ProgressIndicator.Center(), ProgressIndicator.h * 0.5f, {.m_Progress = ProgressDeterminate ? (LastStateChangeSeconds / RefreshDelay) : -1.0f});
			Ui()->DoLabel(&ProgressLabel, pProgressLabel, 20.0f, TEXTALIGN_ML);
		}
	}
	else if(m_Popup == POPUP_POINTS)
	{
		Box.HSplitBottom(20.0f, &Box, nullptr);
		Box.HSplitBottom(24.0f, &Box, &Part);
		Part.VMargin(120.0f, &Part);

		if(Client()->InfoState() == IClient::EInfoState::SUCCESS && Client()->Points() > 50)
		{
			CUIRect Yes, No;
			Part.VSplitMid(&No, &Yes, 40.0f);
			static CButtonContainer s_ButtonNo;
			const bool CancelClicked = DoButton_Menu(&s_ButtonNo, Localize("No"), 0, &No);
			static CButtonContainer s_ButtonYes;
			const bool ConfirmClicked = DoButton_Menu(&s_ButtonYes, Localize("Yes"), 0, &Yes);
			const auto Confirmation = ReadFullscreenConfirmation(*Ui(), CancelClicked, ConfirmClicked);
			if(Confirmation == CUi::SConfirmPopupContext::CANCELED)
				m_Popup = POPUP_FIRST_LAUNCH;
			else if(Confirmation == CUi::SConfirmPopupContext::CONFIRMED)
				m_Popup = POPUP_NONE;
		}
		else
		{
			static CButtonContainer s_Button;
			if(DoButton_Menu(&s_Button, Localize("Cancel"), 0, &Part) ||
				Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE) ||
				Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER) ||
				Client()->InfoState() == IClient::EInfoState::SUCCESS)
			{
				m_Popup = POPUP_NONE;
			}
			if(Client()->InfoState() == IClient::EInfoState::ERROR)
			{
				qm_ui::Toast(EQmToastKind::FAILED, Localize("Could not check for existing player with your name. Check your internet connection."));
			}
		}
	}
	else if(m_Popup == POPUP_WARNING)
	{
		Box.HSplitBottom(20.f, &Box, &Part);
		Box.HSplitBottom(24.f, &Box, &Part);
		Part.VMargin(120.0f, &Part);

		static CButtonContainer s_Button;
		if(DoButton_Menu(&s_Button, pButtonText, 0, &Part) || Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE) || Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER) || (m_PopupWarningDuration > 0s && time_get_nanoseconds() - m_PopupWarningLastTime >= m_PopupWarningDuration))
		{
			m_Popup = POPUP_NONE;
			SetActive(false);
		}
	}
	else if(m_Popup == POPUP_SAVE_SKIN)
	{
		CUIRect Label, TextBox, Yes, No;

		Box.HSplitBottom(20.f, &Box, &Part);
		Box.HSplitBottom(24.f, &Box, &Part);
		Part.VMargin(80.0f, &Part);

		Part.VSplitMid(&No, &Yes);

		Yes.VMargin(20.0f, &Yes);
		No.VMargin(20.0f, &No);

		static CButtonContainer s_ButtonNo;
		if(DoButton_Menu(&s_ButtonNo, Localize("No"), 0, &No) || Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE))
			m_Popup = POPUP_NONE;

		static CButtonContainer s_ButtonYes;
		if(DoButton_Menu(&s_ButtonYes, Localize("Yes"), m_SkinNameInput.IsEmpty() ? 1 : 0, &Yes) || Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER))
		{
			if(!str_valid_filename(m_SkinNameInput.GetString()))
			{
				qm_ui::Toast(EQmToastKind::FAILED, Localize("This name cannot be used for files and folders"));
			}
			else if(CSkins7::IsSpecialSkin(m_SkinNameInput.GetString()))
			{
				qm_ui::Toast(EQmToastKind::FAILED, Localize("Unable to save the skin with a reserved name"));
			}
			else if(!GameClient()->m_Skins7.SaveSkinfile(m_SkinNameInput.GetString(), m_Dummy))
			{
				qm_ui::Toast(EQmToastKind::FAILED, Localize("Unable to save the skin"));
			}
			else
			{
				m_Popup = POPUP_NONE;
				m_SkinList7LastRefreshTime = std::nullopt;
			}
		}

		Box.HSplitBottom(60.f, &Box, &Part);
		Box.HSplitBottom(24.f, &Box, &Part);

		Part.VMargin(60.0f, &Label);
		Label.VSplitLeft(100.0f, &Label, &TextBox);
		TextBox.VSplitLeft(20.0f, nullptr, &TextBox);
		Ui()->DoLabel(&Label, Localize("Name"), 18.0f, TEXTALIGN_ML);
		IUiContext SaveSkinTextInputCtx;
		SaveSkinTextInputCtx.m_pUi = Ui();
		SaveSkinTextInputCtx.m_ScopeHash = MakeUiScopeHash("save_skin_text_input");
		ui_widget::SInputFieldOptions SaveSkinInputOptions;
		SaveSkinInputOptions.m_Clearable = true;
		SaveSkinInputOptions.m_FontSize = 12.0f;
		ui_widget::InputField(SaveSkinTextInputCtx, &m_SkinNameInput, TextBox, SaveSkinInputOptions);
	}
	else if(SilentReconnectPopup)
	{
		CUIRect Reconnect, ServerList, Detached;
		Part.VMargin(16.0f, &Part);
		if(TwoButtonRows)
		{
			CUIRect Top;
			Part.HSplitTop(ButtonRowHeight, &Top, &ServerList);
			ServerList.HSplitTop(ButtonGap, nullptr, &ServerList);
			Top.VSplitMid(&Reconnect, &Detached, ButtonGap);
			ServerList.VMargin((ServerList.w - Reconnect.w) * 0.5f, &ServerList);
		}
		else
		{
			const float ButtonWidth = (Part.w - 2.0f * ButtonGap) / 3.0f;
			Part.VSplitLeft(ButtonWidth, &Reconnect, &Part);
			Part.VSplitRight(ButtonWidth, &Part, &Detached);
			Part.VMargin(ButtonGap, &ServerList);
		}

		static CButtonContainer s_ButtonReconnect, s_ButtonServerList, s_ButtonDetached;
		const bool ReconnectClicked = DoButton_Menu(&s_ButtonReconnect, Localize("Return to server"), 0, &Reconnect);
		const bool ServerListClicked = DoButton_Menu(&s_ButtonServerList, Localize("Back to server list"), 0, &ServerList);
		const bool DetachedClicked = DoButton_Menu(&s_ButtonDetached, Localize("Reconnect as new player"), 0, &Detached);
		if(Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE) || ServerListClicked)
		{
			m_Popup = POPUP_NONE;
			m_ShowStart = false;
			if(!((m_MenuPage >= PAGE_INTERNET && m_MenuPage <= PAGE_FAVORITE_COMMUNITY_5) || m_MenuPage == PAGE_FAVORITE_MAPS))
				SetMenuPage(PAGE_INTERNET);
		}
		else if(ReconnectClicked)
		{
			m_Popup = POPUP_NONE;
			Client()->ReconnectLastServer();
		}
		else if(DetachedClicked)
		{
			m_Popup = POPUP_NONE;
			Client()->ReconnectLastServerDetached();
		}
	}
	else
	{
		Box.HSplitBottom(20.f, &Box, &Part);
		Box.HSplitBottom(24.f, &Box, &Part);
		Part.VMargin(120.0f, &Part);

		static CButtonContainer s_Button;
		if(DoButton_Menu(&s_Button, pButtonText, 0, &Part) || Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE) || Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER))
		{
			if(m_Popup == POPUP_DISCONNECTED && Client()->ReconnectTime() > 0)
				Client()->SetReconnectTime(0);
			m_Popup = POPUP_NONE;
		}
	}

	if(m_Popup == POPUP_NONE)
		Ui()->SetActiveItem(nullptr);
}

#if defined(CONF_VIDEORECORDER)
void CMenus::InitDemoRenderInputs()
{
	// 只在弹窗打开时调用一次：把当前配置回填为输入初值。此后输入框完全由用户
	// 控制（清空 = Ok 时沿用默认），不每帧回填，否则清空会被旧配置值弹回。
	if(m_DemoRenderEncoder.IsEmpty())
		m_DemoRenderEncoder.Set(g_Config.m_QmVideoEncoder);
	if(m_DemoRenderContainer.IsEmpty())
		m_DemoRenderContainer.Set("mp4");
	if(m_DemoRenderQuality.IsEmpty() && g_Config.m_QmVideoQuality >= 0)
	{
		char aQuality[8];
		str_format(aQuality, sizeof(aQuality), "%d", g_Config.m_QmVideoQuality);
		m_DemoRenderQuality.Set(aQuality);
	}
	if(m_DemoRenderOutputWidth.IsEmpty() && g_Config.m_QmVideoWidth > 0)
	{
		char aRes[8];
		str_format(aRes, sizeof(aRes), "%d", g_Config.m_QmVideoWidth);
		m_DemoRenderOutputWidth.Set(aRes);
	}
	if(m_DemoRenderOutputHeight.IsEmpty() && g_Config.m_QmVideoHeight > 0)
	{
		char aRes[8];
		str_format(aRes, sizeof(aRes), "%d", g_Config.m_QmVideoHeight);
		m_DemoRenderOutputHeight.Set(aRes);
	}
	if(m_DemoRenderResolutionPreset < 0)
		m_DemoRenderResolutionPreset = qm_demo_ui::MatchResolutionPreset(str_toint(m_DemoRenderOutputWidth.GetString()), str_toint(m_DemoRenderOutputHeight.GetString()));
	if(m_DemoRenderGop.IsEmpty())
	{
		char aGop[8];
		str_format(aGop, sizeof(aGop), "%d", g_Config.m_QmVideoGop > 0 ? g_Config.m_QmVideoGop : 60);
		m_DemoRenderGop.Set(aGop);
	}
	if(m_DemoRenderPixelFormat < 0)
		m_DemoRenderPixelFormat = std::clamp(g_Config.m_QmVideoPixelFormat, 0, 3);
}
#endif

void CMenus::RenderPopupConnecting(CUIRect Screen)
{
	if(!m_ConnectionPopupText.IsRegistered())
		m_ConnectionPopupText.Init(Ui(), 3);
	const float FontSize = 20.0f;

	CUIRect Box, Label;
	Screen.Margin(QmUiCenteredMargin(Screen, 150.0f, 300.0f, 300.0f), &Box);
	Box.Draw(ColorRGBA(0.0f, 0.0f, 0.0f, 0.5f), IGraphics::CORNER_ALL, ui_token::radius::CARD);
	Box.Margin(20.0f, &Box);

	Box.HSplitTop(24.0f, &Label, &Box);
	Ui()->DoLabelStreamed(*m_ConnectionPopupText.Rect(0), &Label, Localize("Connecting to"), 24.0f, TEXTALIGN_MC);

	Box.HSplitTop(20.0f, nullptr, &Box);
	Box.HSplitTop(24.0f, &Label, &Box);
	SLabelProperties Props;
	Props.m_MaxWidth = Label.w;
	Props.m_EllipsisAtEnd = true;
	Ui()->DoLabelStreamed(*m_ConnectionPopupText.Rect(1), &Label, Client()->ConnectAddressString(), FontSize, TEXTALIGN_MC, Props);

	if(time_get() - Client()->StateStartTime() > time_freq())
	{
		const char *pConnectivityLabel = "";
		switch(Client()->UdpConnectivity(Client()->ConnectNetTypes()))
		{
		case IClient::EConnectivity::UNKNOWN:
			break;
		case IClient::EConnectivity::CHECKING:
			pConnectivityLabel = Localize("Trying to determine UDP connectivity…");
			break;
		case IClient::EConnectivity::UNREACHABLE:
			pConnectivityLabel = Localize("UDP seems to be filtered.");
			break;
		case IClient::EConnectivity::DIFFERING_UDP_TCP_IP_ADDRESSES:
			pConnectivityLabel = Localize("UDP and TCP IP addresses seem to be different. Try disabling VPN, proxy or network accelerators.");
			break;
		case IClient::EConnectivity::REACHABLE:
			pConnectivityLabel = Localize("No answer from server yet.");
			break;
		}
		if(pConnectivityLabel[0] != '\0')
		{
			Box.HSplitTop(20.0f, nullptr, &Box);
			Box.HSplitTop(24.0f, &Label, &Box);
			SLabelProperties ConnectivityLabelProps;
			ConnectivityLabelProps.m_MaxWidth = Label.w;
			if(TextRender()->TextWidth(FontSize, pConnectivityLabel) > Label.w)
				Ui()->DoLabelStreamed(*m_ConnectionPopupText.Rect(2), &Label, pConnectivityLabel, FontSize, TEXTALIGN_ML, ConnectivityLabelProps);
			else
				Ui()->DoLabelStreamed(*m_ConnectionPopupText.Rect(2), &Label, pConnectivityLabel, FontSize, TEXTALIGN_MC);
		}
	}

	CUIRect Button;
	Box.HSplitBottom(24.0f, &Box, &Button);
	Button.VMargin(100.0f, &Button);

	static CButtonContainer s_Button;
	if(DoButton_Menu(&s_Button, Localize("Abort"), 0, &Button) || Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE))
	{
		Client()->Disconnect();
		Ui()->SetActiveItem(nullptr);
		RefreshBrowserTab(true);
	}
}

void CMenus::RenderPopupLoading(CUIRect Screen)
{
	if(!m_LoadingPopupText.IsRegistered())
		m_LoadingPopupText.Init(Ui(), 3);
	char aTitle[256];
	char aLabel1[128];
	char aLabel2[128];
	if(Client()->MapDownloadTotalsize() > 0)
	{
		const int64_t Now = time_get();
		if(Now - m_DownloadLastCheckTime >= time_freq())
		{
			if(m_DownloadLastCheckSize > Client()->MapDownloadAmount())
			{
				// map downloaded restarted
				m_DownloadLastCheckSize = 0;
			}

			// update download speed
			const float Diff = (Client()->MapDownloadAmount() - m_DownloadLastCheckSize) / ((int)((Now - m_DownloadLastCheckTime) / time_freq()));
			const float StartDiff = m_DownloadLastCheckSize - 0.0f;
			if(StartDiff + Diff > 0.0f)
				m_DownloadSpeed = (Diff / (StartDiff + Diff)) * (Diff / 1.0f) + (StartDiff / (Diff + StartDiff)) * m_DownloadSpeed;
			else
				m_DownloadSpeed = 0.0f;
			m_DownloadLastCheckTime = Now;
			m_DownloadLastCheckSize = Client()->MapDownloadAmount();
		}

		str_format(aTitle, sizeof(aTitle), "%s: %s", Localize("Downloading map"), Client()->MapDownloadName());

		str_format(aLabel1, sizeof(aLabel1), Localize("%d/%d KiB (%.1f KiB/s)"), Client()->MapDownloadAmount() / 1024, Client()->MapDownloadTotalsize() / 1024, m_DownloadSpeed / 1024.0f);

		const int SecondsLeft = maximum(1, m_DownloadSpeed > 0.0f ? static_cast<int>((Client()->MapDownloadTotalsize() - Client()->MapDownloadAmount()) / m_DownloadSpeed) : 1);
		const int MinutesLeft = SecondsLeft / 60;
		if(MinutesLeft > 0)
		{
			str_format(aLabel2, sizeof(aLabel2), MinutesLeft == 1 ? Localize("%i minute left") : Localize("%i minutes left"), MinutesLeft);
		}
		else
		{
			str_format(aLabel2, sizeof(aLabel2), SecondsLeft == 1 ? Localize("%i second left") : Localize("%i seconds left"), SecondsLeft);
		}
	}
	else
	{
		str_copy(aTitle, Localize("Connected"));
		switch(Client()->LoadingStateDetail())
		{
		case IClient::ELoadingStateDetail::INITIAL:
			str_copy(aLabel1, Localize("Getting game info"));
			break;
		case IClient::ELoadingStateDetail::LOADING_MAP:
			str_copy(aLabel1, Localize("Loading map file from storage"));
			break;
		case IClient::ELoadingStateDetail::LOADING_DEMO:
			str_copy(aLabel1, Localize("Loading demo file from storage"));
			break;
		case IClient::ELoadingStateDetail::SENDING_READY:
			str_copy(aLabel1, Localize("Requesting to join the game"));
			break;
		case IClient::ELoadingStateDetail::GETTING_READY:
			str_copy(aLabel1, Localize("Sending initial client info"));
			break;
		default:
			dbg_assert_failed("Invalid loading state %d for RenderPopupLoading", static_cast<int>(Client()->LoadingStateDetail()));
		}
		aLabel2[0] = '\0';
	}

	const float FontSize = 20.0f;

	CUIRect Box, Label;
	Screen.Margin(QmUiCenteredMargin(Screen, 150.0f, 300.0f, 300.0f), &Box);
	Box.Draw(ColorRGBA(0.0f, 0.0f, 0.0f, 0.5f), IGraphics::CORNER_ALL, ui_token::radius::CARD);
	Box.Margin(20.0f, &Box);

	Box.HSplitTop(24.0f, &Label, &Box);
	Ui()->DoLabelStreamed(*m_LoadingPopupText.Rect(0), &Label, aTitle, 24.0f, TEXTALIGN_MC);

	Box.HSplitTop(20.0f, nullptr, &Box);
	Box.HSplitTop(24.0f, &Label, &Box);
	Ui()->DoLabelStreamed(*m_LoadingPopupText.Rect(1), &Label, aLabel1, FontSize, TEXTALIGN_MC);

	if(aLabel2[0] != '\0')
	{
		Box.HSplitTop(20.0f, nullptr, &Box);
		Box.HSplitTop(24.0f, &Label, &Box);
		SLabelProperties ExtraTextProps;
		ExtraTextProps.m_MaxWidth = Label.w;
		if(TextRender()->TextWidth(FontSize, aLabel2) > Label.w)
			Ui()->DoLabelStreamed(*m_LoadingPopupText.Rect(2), &Label, aLabel2, FontSize, TEXTALIGN_ML, ExtraTextProps);
		else
			Ui()->DoLabelStreamed(*m_LoadingPopupText.Rect(2), &Label, aLabel2, FontSize, TEXTALIGN_MC);
	}

	if(Client()->MapDownloadTotalsize() > 0)
	{
		CUIRect ProgressBar;
		Box.HSplitTop(20.0f, nullptr, &Box);
		Box.HSplitTop(24.0f, &ProgressBar, &Box);
		ProgressBar.VMargin(20.0f, &ProgressBar);
		Ui()->RenderProgressBar(ProgressBar, Client()->MapDownloadAmount() / (float)Client()->MapDownloadTotalsize());
	}

	CUIRect Button;
	Box.HSplitBottom(24.0f, &Box, &Button);
	Button.VMargin(100.0f, &Button);

	static CButtonContainer s_Button;
	if(DoButton_Menu(&s_Button, Localize("Abort"), 0, &Button) || Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE))
	{
		Client()->Disconnect();
		Ui()->SetActiveItem(nullptr);
		RefreshBrowserTab(true);
	}
}

#if defined(CONF_VIDEORECORDER)
void CMenus::PopupConfirmDemoReplaceVideo()
{
	if(Client()->State() == IClient::STATE_DEMOPLAYBACK && GameClient()->m_DemoCamera.Dirty() && !GameClient()->m_DemoCamera.Save())
	{
		qm_ui::Toast(EQmToastKind::FAILED, Localize("Failed to save camera path"));
		return;
	}
	char aBuf[IO_MAX_PATH_LENGTH];
	char aDemoFilename[IO_MAX_PATH_LENGTH];
	const char *pDemoFolder = m_HasPendingDemoRenderSource ? m_aPendingDemoRenderFolder : m_aCurrentDemoFolder;
	const char *pDemoSelectionName = m_HasPendingDemoRenderSource ? m_aPendingDemoRenderSelectionName : m_aCurrentDemoSelectionName;
	const int DemoStorageType = m_HasPendingDemoRenderSource ? m_PendingDemoRenderStorageType : m_DemolistStorageType;
	str_copy(aDemoFilename, pDemoSelectionName);
	if(str_endswith_nocase(aDemoFilename, ".demo") == nullptr)
		str_append(aDemoFilename, ".demo", sizeof(aDemoFilename));
	str_format(aBuf, sizeof(aBuf), "%s/%s", pDemoFolder, aDemoFilename);
	char aVideoName[IO_MAX_PATH_LENGTH];
	str_copy(aVideoName, m_DemoRenderInput.GetString());

	// 编码器与质量值（M4/M6）：弹窗选择写入配置，渲染管线按配置选择编码器并映射质量参数。
	str_copy(g_Config.m_QmVideoEncoder, m_DemoRenderEncoder.GetString());
	if(m_DemoRenderQuality.GetString()[0] != '\0')
		g_Config.m_QmVideoQuality = std::clamp(str_toint(m_DemoRenderQuality.GetString()), 0, 51);
	else
		g_Config.m_QmVideoQuality = -1;
	str_copy(g_Config.m_QmVideoContainer, m_DemoRenderContainer.GetString());
	// 输出分辨率（M7 超采样）：空 = 0（跟随窗口渲染分辨率）；非空 clamp 到支持的边界。
	// CVideo 构造时会把大于渲染分辨率的值回退到渲染分辨率，此处只做数值合法性。
	g_Config.m_QmVideoWidth = m_DemoRenderOutputWidth.GetString()[0] != '\0' ? std::clamp(str_toint(m_DemoRenderOutputWidth.GetString()), 16, 7680) : 0;
	g_Config.m_QmVideoHeight = m_DemoRenderOutputHeight.GetString()[0] != '\0' ? std::clamp(str_toint(m_DemoRenderOutputHeight.GetString()), 16, 4320) : 0;
	// 关键帧间隔（M9 UI）：非空 clamp 到 0-600（0 = 编码器默认）；空 = 沿用现有配置
	if(m_DemoRenderGop.GetString()[0] != '\0')
		g_Config.m_QmVideoGop = std::clamp(str_toint(m_DemoRenderGop.GetString()), 0, 600);
	// 提交本会话预设选择（仅确认时落盘；手动改过编码器/容器时已自动回到 Custom）
	if(m_DemoRenderPresetSel >= 0)
		g_Config.m_QmVideoPreset = m_DemoRenderPresetSel;
	// 色彩采样同样是会话态：只在确认导出时落盘，取消或只是打开弹窗不会改全局配置。
	if(m_DemoRenderPixelFormat >= 0)
		g_Config.m_QmVideoPixelFormat = std::clamp(m_DemoRenderPixelFormat, 0, 3);
	// 导出抗锯齿同上：-2 = 弹窗里没动过，保持原配置不动。
	if(m_DemoRenderFsaa != -2)
		g_Config.m_QmVideoFsaa = std::clamp(m_DemoRenderFsaa, -1, 8);
	// 预设展开兜底：按预设配置覆盖编码器/容器，保证与选择一致。
	// GOP、采样格式与质量在弹窗切换预设时已写回（剪辑/最高画质=1 + 4:4:4，其余=60 + 自动），
	// 这里只在输入为空时补剪辑预设的兜底，不覆盖用户手填值。
	switch(g_Config.m_QmVideoPreset)
	{
	case 1:
		str_copy(g_Config.m_QmVideoEncoder, "");
		str_copy(g_Config.m_QmVideoContainer, "mp4");
		break;
	case 2:
		str_copy(g_Config.m_QmVideoEncoder, "hevc");
		str_copy(g_Config.m_QmVideoContainer, "mp4");
		break;
	case qm_demo_ui::EXPORT_PRESET_EDITING:
		// 剪辑预设：全帧内 H.264。与 ProRes 同样可以任意点切，体积约为其 1/17。
		str_copy(g_Config.m_QmVideoEncoder, "");
		str_copy(g_Config.m_QmVideoContainer, "mp4");
		// GOP 以弹窗输入框为准（选预设时已写回 1，用户可再改）；只有输入框为空时才兜底，
		// 避免覆盖用户手填的值。
		if(m_DemoRenderGop.IsEmpty())
			g_Config.m_QmVideoGop = qm_demo_ui::PRESET_GOP_ALL_INTRA;
		break;
	case 4:
		str_copy(g_Config.m_QmVideoEncoder, "prores_ks");
		str_copy(g_Config.m_QmVideoContainer, "mov");
		break;
	case qm_demo_ui::EXPORT_PRESET_BEST_QUALITY:
		// 最高画质：剪辑组合（全帧内 + 4:4:4 + 软件 H.264）之上把质量压到 14（肉眼无损档）。
		str_copy(g_Config.m_QmVideoEncoder, "");
		str_copy(g_Config.m_QmVideoContainer, "mp4");
		if(m_DemoRenderGop.IsEmpty())
			g_Config.m_QmVideoGop = qm_demo_ui::PRESET_GOP_ALL_INTRA;
		break;
	case qm_demo_ui::EXPORT_PRESET_FASTEST:
		// 最快速度：h264 家族别名（NVENC → QSV → AMF → VideoToolbox → 软件回落），
		// 质量写回 23 换编码速度；没有硬件的机器仍能出片，只是回落到软件速度。
		str_copy(g_Config.m_QmVideoEncoder, "h264");
		str_copy(g_Config.m_QmVideoContainer, "mp4");
		break;
	default: break;
	}

	const std::string VideoPath = qmclient::media_paths::Resolve(Storage(), g_Config, (std::string("videos/") + aVideoName + "." + g_Config.m_QmVideoContainer).c_str());
	const std::string WholePath = qmclient::media_paths::CompletePath(Storage(), VideoPath);
	str_copy(m_aDemoRenderedVideoPath, WholePath.c_str());
	GameClient()->m_DemoCamera.PrepareSource(aBuf, DemoStorageType);
	float RangeStartSec = -1.0f;
	float RangeEndSec = -1.0f;
	if(m_DemoRenderRangeStart.GetString()[0] != '\0')
		RangeStartSec = str_tofloat(m_DemoRenderRangeStart.GetString());
	if(m_DemoRenderRangeEnd.GetString()[0] != '\0')
		RangeEndSec = str_tofloat(m_DemoRenderRangeEnd.GetString());
	const char *pError = Client()->DemoPlayer_Render(aBuf, DemoStorageType, aVideoName, m_Speed, m_StartPaused, RangeStartSec, RangeEndSec);
	m_HasPendingDemoRenderSource = false;
	m_vDemoCutSegments.clear();
	m_DemoCutPreview.Reset();
	g_Config.m_ClDemoSliceBegin = -1;
	g_Config.m_ClDemoSliceEnd = -1;
	m_Speed = DEMO_SPEED_INDEX_DEFAULT;
	m_StartPaused = false;
	m_LastPauseChange = -1.0f;
	m_LastSpeedChange = -1.0f;
	if(pError)
	{
		m_DemoRenderInput.Clear();
		// demo 载入失败要读具体原因：居中 Alert，不用结果 Toast。
		static CUi::SMessagePopupContext s_DemoLoadError;
		str_copy(s_DemoLoadError.m_aMessage, pError, sizeof(s_DemoLoadError.m_aMessage));
		s_DemoLoadError.ErrorColor();
		Ui()->ShowPopupMessage(0.0f, 0.0f, &s_DemoLoadError);
	}
}
#endif

static const char *ThemeTooltipText(const CTheme &Theme)
{
	if(!Theme.m_IsBundled)
		return nullptr;
	if(Theme.m_Name.empty())
		return Localize("No menu background image");
	if(str_comp(Theme.m_Name.c_str(), "auto") == 0)
		return Localize("Applies the current season's theme in its daytime version");
	if(str_comp(Theme.m_Name.c_str(), "auto_day") == 0)
		return Localize("Switches between the daytime and nighttime versions of the seasonal theme");
	if(str_comp(Theme.m_Name.c_str(), "rand") == 0)
		return Localize("Picks a random theme");
	if(str_comp_nocase(Theme.m_Name.c_str(), "autumn") == 0)
		return Localize("Autumn theme");
	if(str_comp_nocase(Theme.m_Name.c_str(), "heavens") == 0)
		return Localize("Heavens theme");
	if(str_comp_nocase(Theme.m_Name.c_str(), "jungle") == 0)
		return Localize("Jungle theme");
	if(str_comp_nocase(Theme.m_Name.c_str(), "newyear") == 0)
		return Localize("Newyear theme");
	if(str_comp_nocase(Theme.m_Name.c_str(), "winter") == 0)
		return Localize("Winter theme");
	return Localize("Bundled theme");
}

void CMenus::RenderThemeSelection(CUIRect MainView, const SSettingsContentMetrics *pMetrics)
{
	CPerfTimer RenderTimer;
	static CListBox s_ListBox;
	// 设置分类切换时显式重放入场动画（序号制，与服务器/语言列表同款）；
	// 渲染间隙启发在设置页不可靠（后台趟持续渲染导致间隙永不打开）。
	static int s_EntryRestartSeq = -1;
	if(s_EntryRestartSeq != m_SettingsListEntryRestartSeq)
	{
		s_ListBox.RestartEntryAnimation();
		s_EntryRestartSeq = m_SettingsListEntryRestartSeq;
	}
	auto &MenuBackground = GameClient()->m_MenuBackground;
	const SSettingsContentMetrics Metrics = pMetrics != nullptr ? *pMetrics : ResolveSettingsContentMetrics(MainView.w);
	s_ListBox.SetScrollProfile(EQmScrollProfile::SETTINGS_INNER);
	s_ListBox.SetWheelOwnerPriority(EUiWheelOwnerPriority::COMPOSITE_CONTROL);
	// 选中态与悬浮态统一取主题强调色（QmSettingsDropdownVisualStyle().m_ActiveEntryColor
	// 就是 Theme.m_Selected）：强调色低透明度填充、无描边，两种反馈同一份颜色。
	// 白色 token（LIST_ITEM_HOVER/LIST_ITEM_SELECTED）不再参与行反馈——实机反馈「悬浮
	// 颜色要跟强调色走，不是白的一档」。
	const ColorRGBA SelectedItemColor = Ui()->QmControlTheme().m_Selected;
	s_ListBox.SetItemColors(SelectedItemColor, SelectedItemColor, SelectedItemColor);
	// 统一行外观：胶囊整行 + token 行距 + 按字号派生的行内内边距，与图形页列表同一套。
	// 可见行数取整数行（最少 3 行沿用原 RowsPerScroll 的设计意图，最多 8 行），
	// 卡片测高（ResolveSettingsGeneralThemeListGeometry）用同一组行数，超出的行交给滚动条；
	// 这样列表体高度正好停在整行边界，最上/最下一行的胶囊不会被裁掉或探出容器背景。
	s_ListBox.SetCapsuleRows(Metrics.m_BodySize);
	// 容器内边距显式声明（卡片测高 ResolveSettingsGeneralThemeListGeometry 已按
	// PaddedRowsHeight 计入两档）：首/末行的胶囊不再压在容器圆角上。
	s_ListBox.SetContainerPadding(ui_token::list::ContainerPadding(Metrics.m_ListRowHeight));
	// 只有真的溢出、滚动条出现时才给右侧让位；不足一屏时胶囊保持左右对称。
	s_ListBox.SetReserveRightWhenOverflowing(true);
	s_ListBox.SetVisibleRowRange(ui_token::list::THEME_MIN_VISIBLE_ROWS, ui_token::list::MAX_VISIBLE_ROWS);

	const float HeaderHeight = Metrics.m_LineHeight;
	const float HeaderSpacing = Metrics.m_LineSpacing;
	CUIRect HeaderView = MainView;
	CUIRect Header, HeaderRow;
	HeaderView.HSplitTop(HeaderHeight + HeaderSpacing * 2.0f, &Header, nullptr);
	Header.HSplitTop(HeaderHeight, &HeaderRow, nullptr);

	s_ListBox.DoHeader(&MainView, Localize("Theme"), HeaderHeight, HeaderSpacing * 2.0f);

	static CButtonContainer s_RefreshButton;
	static CButtonContainer s_ThemesDirectoryButton;
	CUIRect ThemesDirectoryButton;
	CUIRect RefreshButton;
	// 刷新按钮与标题行同高：不再用 Margin 把它整体缩一号；右侧单独留一档
	// 行距，圆形按钮不贴容器（也就是卡片）右缘。
	const float RefreshSide = std::min(HeaderHeight, 80.0f * Metrics.m_UiScale);
	const float RefreshInset = std::max(ui_token::spacing::SM, ui_token::list::ContainerPadding(Metrics.m_ListRowHeight));
	// 两个按钮共用同一套切分：目录按钮在左、刷新按钮在右，窄卡片时按剩余宽度收缩。
	const SThemeHeaderActionLayout HeaderActions = ResolveThemeHeaderActionLayout(HeaderRow, RefreshSide, RefreshInset, ui_token::spacing::XS);
	ThemesDirectoryButton = HeaderActions.m_ThemesDirectory;
	RefreshButton = HeaderActions.m_Refresh;
	RefreshButton.h = std::min(RefreshSide, RefreshButton.w);
	RefreshButton.y += (HeaderRow.h - RefreshButton.h) * 0.5f;
	ThemesDirectoryButton.h = std::min(RefreshSide, ThemesDirectoryButton.w);
	ThemesDirectoryButton.y += (HeaderRow.h - ThemesDirectoryButton.h) * 0.5f;
	if(Ui()->DoButton_QmIcon(&s_ThemesDirectoryButton, EQmIcon::FOLDER_OPEN, FontIcons::FONT_ICON_FOLDER_OPEN, 0, &ThemesDirectoryButton, IGraphics::CORNER_ALL))
	{
		Storage()->CreateFolder("themes", IStorage::TYPE_SAVE);
		char aPath[IO_MAX_PATH_LENGTH];
		Storage()->GetCompletePath(IStorage::TYPE_SAVE, "themes", aPath, sizeof(aPath));
		Client()->ViewFile(aPath);
	}
	GameClient()->m_Tooltips.DoToolTip(&s_ThemesDirectoryButton, &ThemesDirectoryButton, Localize("Open the directory to add custom themes"));
	if(Ui()->DoButton_QmIcon(&s_RefreshButton, EQmIcon::ARROW_ROTATE_RIGHT, FONT_ICON_ARROW_ROTATE_RIGHT, 0, &RefreshButton, IGraphics::CORNER_ALL))
	{
		MenuBackground.RefreshThemes();
		s_ListBox.ResetScroll();
	}
	GameClient()->m_Tooltips.DoToolTip(&s_RefreshButton, &RefreshButton, Localize("Refresh"));

	const std::vector<CTheme> &vThemes = MenuBackground.GetThemes();

	int SelectedTheme = -1;
	EThemeSelectionMatch BestMatch = EThemeSelectionMatch::NONE;
	const int HourOfTheDay = time_houroftheday();
	const bool IsDaytime = HourOfTheDay >= 6 && HourOfTheDay < 18;
	for(int i = 0; i < (int)vThemes.size(); i++)
	{
		// 条目可能保存的是旧版完整文件名（autumn_day.map），或新版基名（autumn）。
		const bool Matched = ThemeEntryMatchesSelection(vThemes[i].m_Name.c_str(), vThemes[i].m_AnyFile.c_str(), vThemes[i].m_DayFile.c_str(), vThemes[i].m_NightFile.c_str(), g_Config.m_ClMenuMap, vThemes[i].m_SelectionName.c_str());
		const EThemeSelectionMatch Match = Matched ? EThemeSelectionMatch::EXACT : ResolveThemeSelectionMatch(vThemes[i].m_Name.c_str(), g_Config.m_ClMenuMap, IsDaytime);
		if(Match > BestMatch)
		{
			BestMatch = Match;
			SelectedTheme = i;
			if(Match == EThemeSelectionMatch::EXACT)
				break;
		}
	}
	const int OldSelected = SelectedTheme;

	s_ListBox.DoStart(Metrics.m_ListRowHeight, vThemes.size(), 1, 3, SelectedTheme);

	for(int i = 0; i < (int)vThemes.size(); i++)
	{
		const CTheme &Theme = vThemes[i];
		const CListboxItem Item = s_ListBox.DoNextItem(&Theme.m_Name, i == SelectedTheme);

		if(!Item.m_Visible)
			continue;
		// 自带主题说明各自的功能；玩家目录里的 png/map 不挂气泡，
		// 避免所有行都回落到同一条“菜单中的背景图”配置说明。
		if(const char *pTooltip = ThemeTooltipText(Theme))
			GameClient()->m_Tooltips.DoToolTip(&Theme.m_Name, &Item.m_Rect, pTooltip);

		const std::string Name = ThemeDisplayName(Theme.m_Name.c_str(), Theme.m_IsBundled, Theme.m_IsImage);
		// 行内容一律排在 m_ContentRect：胶囊行会按字号让出左右内边距，并给覆盖式滚动条
		// 那一列再让一条缝，用 m_Rect 摆图标/名称会压到滚动条下面。
		const auto RowLayout = ResolveThemeSelectionRowLayout(Item.m_ContentRect, TextRender()->TextWidth(Metrics.m_BodySize, Name.c_str()), Metrics.m_LineSpacing);
		CUIRect Icon = RowLayout.m_Icon;
		const CUIRect Label = RowLayout.m_Label;

		// draw icon if it exists
		if(Theme.m_IconTexture.IsValid() && Icon.w > 12.0f && Icon.h > 6.0f)
		{
			Icon.VMargin(6.0f, &Icon);
			Icon.HMargin(3.0f, &Icon);
			Graphics()->TextureSet(Theme.m_IconTexture);
			Graphics()->QuadsBegin();
			// 裸 quad 不经过 CUi 显隐系数；手动并入列表入场淡入，与文本同步。
			Graphics()->SetColor(1.0f, 1.0f, 1.0f, Ui()->ControlAlphaScale());
			IGraphics::CQuadItem QuadItem(Icon.x, Icon.y, Icon.w, Icon.h);
			Graphics()->QuadsDrawTL(&QuadItem, 1);
			Graphics()->QuadsEnd();
		}

		DrawThemeSelectionLabel(Ui(), Label, Name.c_str(), Metrics.m_BodySize);
	}

	SelectedTheme = s_ListBox.DoEnd();

	if(!Ui()->RenderOnly() && OldSelected != SelectedTheme && SelectedTheme >= 0 && SelectedTheme < (int)vThemes.size())
	{
		const CTheme &Theme = vThemes[SelectedTheme];
		str_copy(g_Config.m_ClMenuMap, Theme.m_SelectionName.c_str());
		GameClient()->m_MenuBackground.LoadMenuBackground(Theme.m_HasDay, Theme.m_HasNight);
	}
	char aExtra[96];
	str_format(aExtra, sizeof(aExtra), "themes=%d selected=%d", (int)vThemes.size(), SelectedTheme);
	LogPerfStage(Client(), "theme_selection_total", RenderTimer.ElapsedMs(), false, aExtra);
}

void CMenus::SetActive(bool Active)
{
	if(!Active)
	{
		m_QmVoteMenu.m_Loader.Suspend();
		qm_ui_undo::Clear();
	}
	if(Active != m_MenuActive)
	{
		if(!Active)
			QmFinishFavoriteMapNoteFrame(*Ui(), GameClient()->m_TClient);
		Ui()->CancelTouchInput();
		if(Active)
		{
			m_MenuOpenFrame = 0;
			// 入场动效的唯一起点：轨道值钉到屏幕外，插值交给运行时。
			// demo 回放的 HUD 铺满整屏、没有可滑动的菜单外壳，等轨道入场只会白等一帧。
			if(Client()->State() != IClient::STATE_DEMOPLAYBACK)
				StartMenuSlide(GameClient(), Ui(), 0.0f, true);
			if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK &&
				((m_MenuPage >= PAGE_INTERNET && m_MenuPage <= PAGE_FAVORITE_COMMUNITY_5) || m_MenuPage == PAGE_FAVORITE_MAPS))
			{
				m_BrowserRefreshPending = true;
				// 打开在线菜单时复用已有列表；只有列表类型变化时
				// RefreshBrowserTab(false) 才会同步切换，避免每次按 ESC
				// 都触发清理、HTTP 状态刷新和排序。
				m_BrowserRefreshPendingForce = false;
			}
		}
		Ui()->SetHotItem(nullptr);
		Ui()->SetActiveItem(nullptr);
		MarkMenuInteraction();
	}
	if(!Active && m_ScreenshotEditor.IsOpen())
		m_ScreenshotEditor.Close(this);
	m_MenuActive = Active;
	// 真正关闭时清收尾状态：下一次打开必须能重新接收输入与点击判定。
	if(!Active)
	{
		m_MenuClosing = false;
		m_MenuOutsideClickPending = false;
		m_MenuOutsideClickHadPopup = false;
	}
	if(!m_MenuActive)
	{
		CommitSettingsTeeSkinEdits();
		if(g_Config.m_UiSettingsPage == SETTINGS_TEE)
			FinalizeTeeListDrainPerfSession();
		ReleaseQmClientSettingsSearchInput();

		if(m_NeedSendinfo)
		{
			GameClient()->SendInfo(false);
			m_NeedSendinfo = false;
		}

		if(m_NeedSendDummyinfo)
		{
			GameClient()->SendDummyInfo(false);
			m_NeedSendDummyinfo = false;
		}

		m_MenuCloseResetGate.Finish(Client()->State() == IClient::STATE_ONLINE, [&] { GameClient()->OnRelease(); });
	}
	else if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
	{
		GameClient()->OnRelease();
	}
}

void CMenus::BeginMenuClose()
{
	if(!m_MenuActive || m_MenuClosing)
		return;

	const bool Online = Client()->State() == IClient::STATE_ONLINE;
	// demo 回放没有菜单壳层，滑出偏移根本不参与 HUD 绘制；若仍等轨道收敛，
	// HUD 会原地停留到下一条看不见的动画结束才消失，手感就是按了 ESC 却延迟关闭。
	const bool Immediate = Client()->State() == IClient::STATE_DEMOPLAYBACK;
	const bool Animated = !Immediate && g_Config.m_QmUiMotionLevel > 0 && GameClient()->UiRuntimeV2()->Enabled();
	m_MenuClosing = true;
	// 收起期间输入已经交回游戏；旧绑定必须现在就释放，
	// 不能等滑出结束再清，否则会连带清掉期间新按住的计分板。
	m_MenuCloseResetGate.Begin(Online, Animated, [&] { GameClient()->OnRelease(); });

	// 动效关闭或轨道不可用：立即关闭，不留一帧空转。
	if(!Animated)
	{
		SetActive(false);
		return;
	}

	m_MenuCloseDeadline = time_get() + time_freq() * 3 / 2; // 兜底 1.5s
	m_MenuOutsideClickPending = false;
	m_MenuOutsideClickHadPopup = false;
	// 收尾期间不再接受菜单交互：悬停与按下都交回游戏，避免动画区里的点击落到旧控件上。
	Ui()->SetHotItem(nullptr);
	Ui()->SetActiveItem(nullptr);
	StartMenuSlide(GameClient(), Ui(), -MenuSlideDistance(Ui()), false);
}

void CMenus::AddMenuHitRegion(const CUIRect &Rect)
{
	if(Ui()->RenderOnly())
		return;
	m_MenuHitRegions.Add(Rect);
}

void CMenus::MarkMenuInteraction()
{
	m_LastMenuInteractionTime = time_get_nanoseconds();
}

bool CMenus::IsSettingsPageActive() const
{
	if(!IsActive())
		return false;
	if(Client()->State() == IClient::STATE_ONLINE)
		return m_GamePage == PAGE_SETTINGS;
	return m_MenuPage == PAGE_SETTINGS;
}

const char *CMenus::CurrentQmUiPerfPage() const
{
	if(!IsSettingsPageActive())
		return nullptr;

	switch(SettingsCanonicalPage(g_Config.m_UiSettingsPage))
	{
	case SETTINGS_GENERAL: return "settings:general";
	case SETTINGS_TEE: return "settings:tee";
	case SETTINGS_APPEARANCE: return "settings:appearance";
	case SETTINGS_CONTROLS: return "settings:controls";
	case SETTINGS_GRAPHICS: return "settings:graphics";
	case SETTINGS_SOUND: return "settings:sound";
	case SETTINGS_DDNET: return "settings:ddnet";
	case SETTINGS_ASSETS: return "settings:assets";
	case SETTINGS_TCLIENT: return "settings:tclient";
	case SETTINGS_QMCLIENT: return "settings:qmclient";
	case SETTINGS_SEARCH: return "settings:search";
	case SETTINGS_CONTRIBUTORS: return "settings:contributors";
	default: return "settings:unknown";
	}
}

const char *CMenus::CurrentQmUiPerfOperation() const
{
	if(!IsSettingsPageActive())
		return nullptr;

	switch(SettingsCanonicalPage(g_Config.m_UiSettingsPage))
	{
	case SETTINGS_GENERAL: return "settings_general";
	case SETTINGS_TEE: return "settings_tee";
	case SETTINGS_APPEARANCE: return "settings_appearance";
	case SETTINGS_CONTROLS: return "settings_controls";
	case SETTINGS_GRAPHICS: return "settings_graphics";
	case SETTINGS_SOUND: return "settings_sound";
	case SETTINGS_DDNET: return "settings_ddnet";
	case SETTINGS_ASSETS: return "settings_assets";
	case SETTINGS_TCLIENT: return "settings_tclient";
	case SETTINGS_QMCLIENT: return "settings_qmclient";
	case SETTINGS_SEARCH: return "settings_search";
	case SETTINGS_CONTRIBUTORS: return "settings_contributors";
	default: return "settings_unknown";
	}
}

int CMenus::IdleRenderFrameRate() const
{
	if(!IsActive() || !InterfacesInitialized())
		return 0;

	const IClient::EClientState ClientState = Client()->State();
	if(ClientState == IClient::STATE_CONNECTING || ClientState == IClient::STATE_LOADING || ClientState == IClient::STATE_QUITTING || ClientState == IClient::STATE_RESTARTING)
		return 0;

	if(Ui()->ActiveItem() != nullptr || CLineInput::GetActiveInput() != nullptr || GameClient()->m_KeyBinder.IsActive() || Ui()->IsPopupOpen())
		return 0;
	// 性能采样期间解除空闲节流，普通设置页空闲时仍限制功耗。
	if(IsSettingsPageActive() && (g_Config.m_QmPerfEnabled || m_SettingsPerfWindowTracker.HasActiveWindow()))
		return 0;

	if(GameClient()->m_MenuBackground.IsLoading())
		return 0;

	const SUiV2PerfStats &UiRuntimeStats = GameClient()->UiRuntimeV2()->LastStats();
	if(UiRuntimeStats.m_ActiveAnimCount > 0 || UiRuntimeStats.m_QueuedAnimCount > 0)
		return 0;

	if(time_get_nanoseconds() - m_LastMenuInteractionTime < MENU_IDLE_INTERACTION_GRACE_TIME)
		return 0;

	return maximum(MENU_IDLE_REFRESH_RATE, Graphics()->ScreenRefreshRate());
}

CMenus::SSettingsScrollRegionFrame CMenus::BeginSettingsScrollRegion(CScrollRegion &ScrollRegion, CUIRect *pView, const CScrollRegionParams &Params, float PreviousOffsetY)
{
	SSettingsScrollRegionFrame Frame;
	Frame.m_PreviousOffsetY = PreviousOffsetY;
	ScrollRegion.Begin(pView, &Frame.m_BeginOffset, &Params);
	Frame.m_FinalOffsetY = Frame.m_BeginOffset.y;
	return Frame;
}

void CMenus::FinishSettingsScrollRegion(CScrollRegion &ScrollRegion, SSettingsScrollRegionFrame &Frame, const CUIRect *pEndRect, int Page, bool TrackScrollActive)
{
	if(pEndRect != nullptr)
		ScrollRegion.AddRect(*pEndRect);
	ScrollRegion.End();
	Frame.m_FinalOffsetY = ScrollRegion.ScrollbarShown() ? ScrollRegion.ContentScrollOffsetY() : 0.0f;

	if(TrackScrollActive)
		m_SettingsScrollActive = m_SettingsScrollActive || absolute(Frame.m_FinalOffsetY - Frame.m_PreviousOffsetY) > 0.01f;

	if(Page >= 0)
	{
		m_SettingsRuntimeMetadata.m_LastScrollPage = Page;
		m_SettingsRuntimeMetadata.m_LastScrollY = Frame.m_FinalOffsetY;
		m_SettingsRuntimeMetadata.m_Valid = true;
	}
}

CMenus::SQmSettingsCardStyle CMenus::QmSettingsCardStyle(float UiScale) const
{
	SQmSettingsCardStyle Style;
	const SUiTheme Theme = ResolveUiTheme(ColorHSLA(g_Config.m_QmUiColor), g_Config.m_QmUiOpacity / 100.0f, ColorHSLA(g_Config.m_QmUiAccentColor).WithAlpha(g_Config.m_QmUiAccentOpacity / 100.0f));
	const ui_widget::SCardProps CardProps = ui_widget::QmClientCardProps(UiScale, &Theme);
	const SQmScrollContainerStyle ScrollStyle = QmScrollContainerStyleForSize(EQmScrollSize::MEDIUM, 1.0f);
	Style.m_Padding = CardProps.m_Padding;
	Style.m_Spacing = std::clamp(16.0f * UiScale, 10.0f, 16.0f);
	Style.m_CornerRadius = CardProps.m_Radius;
	Style.m_ScrollbarWidth = ScrollStyle.m_ScrollbarWidth;
	Style.m_ScrollbarMargin = ScrollStyle.m_ScrollbarMargin;
	Style.m_GlassColor = CardProps.m_FillColor;
	Style.m_HighlightColor = CardProps.m_HighlightColor;
	Style.m_HairlineColor = CardProps.m_BorderColor;
	return Style;
}

CScrollRegionParams CMenus::QmSettingsScrollRegionParams(float UiScale) const
{
	SQmScrollRequest Request;
	Request.m_Profile = EQmScrollProfile::SETTINGS_OUTER;
	return QmScrollRegionParamsFromPolicy(QmResolveScrollPolicy(Request, UiScale, 0.0f));
}

float CMenus::SettingsPageUiScale(float ContentWidth) const
{
	return m_SettingsShellLayoutValid ? m_SettingsShellLayout.m_UiScale : ResolveSettingsUiScale(ContentWidth);
}

SSettingsContentMetrics CMenus::CurrentSettingsContentMetrics() const
{
	return m_SettingsContentMetrics;
}

SSettingsPageLayoutFrame CMenus::SettingsPageLayout(const CUIRect &ContentView, float UiScale) const
{
	SSettingsPageLayoutFrame Page = ResolveSettingsPageLayout(ContentView, false, m_SettingsShellLayoutValid ? m_SettingsShellLayout.m_UiScale : UiScale);
	if(!m_SettingsShellLayoutValid)
		return Page;

	const float OffsetX = ContentView.x - m_SettingsShellLayout.m_ContentRect.x;
	const float OffsetY = ContentView.y - m_SettingsShellLayout.m_ContentRect.y;
	auto OffsetRect = [OffsetX, OffsetY](CUIRect Rect) {
		Rect.x += OffsetX;
		Rect.y += OffsetY;
		return Rect;
	};
	Page.m_CardGap = m_SettingsShellLayout.m_CardGap;
	const CUIRect ShellScrollViewport = OffsetRect(m_SettingsShellLayout.m_ScrollViewport);
	Page.m_ScrollViewport.x = ShellScrollViewport.x;
	Page.m_ScrollViewport.w = ShellScrollViewport.w;
	return ResolveSettingsPageLayoutForScrollViewport(Page, Page.m_ScrollViewport, m_SettingsShellLayout.m_UiScale);
}

uint64_t CMenus::CurrentSettingsCardDisplayViewKey() const
{
	return ResolveSettingsCardDisplayViewKey(g_Config.m_UiSettingsPage, m_Dummy ? 1 : 0, m_AppearanceSettingsTab, m_TClientSettingsTab, m_QmClientSettingsTab, m_CreditsSettingsTab, g_Config.m_QmDdnetTab,
		static_cast<int>(m_MenusSettingsControls.m_Tab));
}

bool CMenus::SetSettingsPageFromCardTab(const char *pTab)
{
	if(pTab == nullptr || pTab[0] == '\0')
		return false;
	const int PreviousPage = g_Config.m_UiSettingsPage;
	if(str_comp(pTab, "general") == 0)
		g_Config.m_UiSettingsPage = SETTINGS_GENERAL;
	else if(str_comp(pTab, "player") == 0 || str_comp(pTab, "tee") == 0 || str_comp(pTab, "tee7") == 0)
	{
		g_Config.m_UiSettingsPage = SETTINGS_TEE;
		m_TeeSettingsSubTab = TEE_TAB_TEE;
	}
	else if(str_comp(pTab, "tee-effects") == 0)
	{
		g_Config.m_UiSettingsPage = SETTINGS_TEE;
		m_TeeSettingsSubTab = TEE_TAB_EFFECTS;
	}
	else if(const auto *pQmTab = std::find_if(std::begin(ms_apQmClientSettingsTabKeys), std::end(ms_apQmClientSettingsTabKeys),
			[pTab](const char *pKey) { return str_comp(pTab, pKey) == 0; });
		pQmTab != std::end(ms_apQmClientSettingsTabKeys))
	{
		g_Config.m_UiSettingsPage = SETTINGS_QMCLIENT;
		m_QmClientSettingsTab = static_cast<int>(pQmTab - std::begin(ms_apQmClientSettingsTabKeys));
	}
	else if(str_comp(pTab, "function") == 0 || str_comp(pTab, "qmclient-overview") == 0)
	{
		g_Config.m_UiSettingsPage = SETTINGS_QMCLIENT;
		m_QmClientSettingsTab = str_comp(pTab, "function") == 0 ? QMCLIENT_SETTINGS_TAB_GAMEPLAY : QMCLIENT_SETTINGS_TAB_VISUAL;
	}
	else if(str_comp(pTab, "qmclient-contributors") == 0 || str_comp(pTab, "credits-qmclient") == 0)
	{
		g_Config.m_UiSettingsPage = SETTINGS_CONTRIBUTORS;
		m_CreditsSettingsTab = CREDITS_SETTINGS_TAB_QMCLIENT;
	}
	else if(str_comp(pTab, "credits-links") == 0)
	{
		g_Config.m_UiSettingsPage = SETTINGS_CONTRIBUTORS;
		m_CreditsSettingsTab = CREDITS_SETTINGS_TAB_LINKS;
	}
	else if(str_comp(pTab, "qmclient-contributors-ddnet") == 0 || str_comp(pTab, "tclient-info") == 0 || str_comp(pTab, "credits-other") == 0)
	{
		// 「其他」子页签已并入友链；DDNet/TClient 署名卡与旧深链接（含已删除的信息 tab）都落到友链。
		g_Config.m_UiSettingsPage = SETTINGS_CONTRIBUTORS;
		m_CreditsSettingsTab = CREDITS_SETTINGS_TAB_LINKS;
	}
	else if(str_comp(pTab, "tclient") == 0)
	{
		g_Config.m_UiSettingsPage = SETTINGS_TCLIENT;
		m_TClientSettingsTab = qm_tclient_cards::TCLIENT_TAB_BINDWHEEL;
	}
	else if(str_comp(pTab, "bind") == 0 || str_comp(pTab, "qmclient-bind") == 0 || str_comp(pTab, "bind-official") == 0)
	{
		// Bind 已升级为独立全屏 3D 编辑工作区，不再留在 设置-控制 页内；旧深链接直接打开独立工作区。
		OpenBindEditorWorkspace();
	}
	else if(str_comp(pTab, "bind-workshop") == 0)
	{
		g_Config.m_UiSettingsPage = SETTINGS_CONTROLS;
		m_MenusSettingsControls.SetTab(CMenusSettingsControls::ETab::WORKSHOP);
	}
	else if(str_comp(pTab, "bind-cfg") == 0)
	{
		g_Config.m_UiSettingsPage = SETTINGS_CONTROLS;
		m_MenusSettingsControls.SetTab(CMenusSettingsControls::ETab::CFG_EDITOR);
	}
	else if(str_comp(pTab, "tclient-bind-wheel") == 0 || str_comp(pTab, "tclient-chat-binds") == 0)
	{
		g_Config.m_UiSettingsPage = SETTINGS_TCLIENT;
		m_TClientSettingsTab = qm_tclient_cards::TCLIENT_TAB_BINDWHEEL;
	}
	else if(str_comp(pTab, "tclient-warlist") == 0)
	{
		g_Config.m_UiSettingsPage = SETTINGS_TCLIENT;
		m_TClientSettingsTab = qm_tclient_cards::TCLIENT_TAB_WARLIST;
	}
	else if(str_comp(pTab, "tclient-status-bar") == 0)
	{
		g_Config.m_UiSettingsPage = SETTINGS_TCLIENT;
		m_TClientSettingsTab = qm_tclient_cards::TCLIENT_TAB_STATUSBAR;
	}
	else if(str_comp(pTab, "tclient-info") == 0)
	{
		// 信息 tab 已删除，卡片并入贡献者页；旧深链接继续可用，落到贡献者页。
		g_Config.m_UiSettingsPage = SETTINGS_CONTRIBUTORS;
	}
	else if(str_comp(pTab, "tclient-profiles") == 0 || str_comp(pTab, "tee-profiles") == 0)
	{
		g_Config.m_UiSettingsPage = SETTINGS_TEE;
		m_TeeSettingsSubTab = TEE_TAB_PROFILES;
	}
	else if(str_comp(pTab, "controls-configs") == 0 || str_comp(pTab, "tclient-configs") == 0)
	{
		g_Config.m_UiSettingsPage = SETTINGS_CONTROLS;
		m_MenusSettingsControls.SetTab(CMenusSettingsControls::ETab::CONFIGS);
	}
	else if(str_comp(pTab, "graphics") == 0)
	{
		g_Config.m_UiSettingsPage = SETTINGS_GRAPHICS;
		g_Config.m_QmGraphicsTab = GRAPHICS_TAB_DISPLAY;
	}
	else if(str_comp(pTab, "graphics-visual") == 0)
	{
		// 图像页「视觉效果」子页签：拆出来的两张卡在全局搜索里仍要能直达。
		g_Config.m_UiSettingsPage = SETTINGS_GRAPHICS;
		g_Config.m_QmGraphicsTab = GRAPHICS_TAB_VISUAL;
	}
	else if(str_comp(pTab, "sound") == 0)
		g_Config.m_UiSettingsPage = SETTINGS_SOUND;
	else if(str_comp(pTab, "ddnet") == 0)
	{
		g_Config.m_UiSettingsPage = SETTINGS_DDNET;
		g_Config.m_QmDdnetTab = DDNET_TAB_GENERAL;
	}
	else if(str_comp(pTab, "ddnet-prediction") == 0)
	{
		// DDNet 页内「网络补偿」子页签：迁过来的预测卡在全局搜索里仍要能直达。
		g_Config.m_UiSettingsPage = SETTINGS_DDNET;
		g_Config.m_QmDdnetTab = DDNET_TAB_PREDICTION;
	}
	else if(str_comp(pTab, "controls") == 0)
	{
		g_Config.m_UiSettingsPage = SETTINGS_CONTROLS;
		m_MenusSettingsControls.SetTab(CMenusSettingsControls::ETab::CONTROLS);
	}
	else if(str_comp(pTab, "appearance-hud") == 0)
	{
		g_Config.m_UiSettingsPage = SETTINGS_APPEARANCE;
		m_AppearanceSettingsTab = APPEARANCE_TAB_HUD;
	}
	else if(str_comp(pTab, "appearance-chat") == 0)
	{
		g_Config.m_UiSettingsPage = SETTINGS_APPEARANCE;
		m_AppearanceSettingsTab = APPEARANCE_TAB_CHAT;
	}
	else if(str_comp(pTab, "appearance-name-plate") == 0)
	{
		g_Config.m_UiSettingsPage = SETTINGS_APPEARANCE;
		m_AppearanceSettingsTab = APPEARANCE_TAB_NAME_PLATE;
	}
	else if(str_comp(pTab, "appearance-hook-collision") == 0)
	{
		g_Config.m_UiSettingsPage = SETTINGS_APPEARANCE;
		m_AppearanceSettingsTab = APPEARANCE_TAB_HOOK_COLLISION;
	}
	else if(str_comp(pTab, "appearance-info-messages") == 0)
	{
		// 旧「消息」子页签已并入 HUD 页，保留旧深链接直达 HUD。
		g_Config.m_UiSettingsPage = SETTINGS_APPEARANCE;
		m_AppearanceSettingsTab = APPEARANCE_TAB_HUD;
	}
	else if(str_comp(pTab, "appearance-entity") == 0)
	{
		g_Config.m_UiSettingsPage = SETTINGS_APPEARANCE;
		m_AppearanceSettingsTab = APPEARANCE_TAB_ENTITY;
	}
	else if(str_comp(pTab, "appearance-laser") == 0)
	{
		g_Config.m_UiSettingsPage = SETTINGS_APPEARANCE;
		m_AppearanceSettingsTab = APPEARANCE_TAB_LASER;
	}
	else
		return false;
	if(g_Config.m_UiSettingsPage != PreviousPage)
		BeginSettingsTextVisibleLatencyProbe("card_navigation");
	return true;
}

bool CMenus::NavigateToSettingsCard(const qm_card_registry::SCardNavigationTarget &Target, const char *pHighlightStableId, const std::vector<std::string> &vHighlightKeys)
{
	if(Target.m_pStableId == nullptr || Target.m_pStableId[0] == '\0')
		return false;
	try
	{
		// 定位与高亮先完整准备；切页只改标量和页签，之后无分配提交。
		const auto *pDefault = qm_card_registry::FindByStableId(Target.m_pStableId);
		const auto Destination = pDefault != nullptr && pDefault->m_pNavigationStableId != nullptr ?
								  qm_card_registry::ResolveCardNavigationTarget(*pDefault, SettingsCardOrderModel(), Client()->IsSixup()) :
								  Target;
		std::string RevealStableId(Destination.m_pStableId);
		std::string HighlightStableId(Destination.m_pStableId);
		std::vector<std::string> vHighlightKeysCandidate;
		if(!vHighlightKeys.empty())
		{
			if(pHighlightStableId == nullptr || pHighlightStableId[0] == '\0')
				return false;
			vHighlightKeysCandidate = vHighlightKeys;
		}
		if(!SetSettingsPageFromCardTab(Destination.m_pTab))
			return false;
		if(RevealStableId == "deck:tee-identity" || RevealStableId == "deck:tee7-editor")
		{
			const auto MatchesConfig = [&](const char *pName, const char *pClan, const char *pCountry) {
				return qm_settings_reveal::KeyMatches(vHighlightKeys, pName, nullptr) ||
				       qm_settings_reveal::KeyMatches(vHighlightKeys, pClan, nullptr) ||
				       qm_settings_reveal::KeyMatches(vHighlightKeys, pCountry, nullptr);
			};
			if(MatchesConfig("dummy_name", "dummy_clan", "dummy_country"))
				m_Dummy = true;
			else if(MatchesConfig("player_name", "player_clan", "player_country"))
				m_Dummy = false;
		}
		m_SettingsCardDeck.RequestReveal(std::move(RevealStableId));
		qm_settings_reveal::PublishRequest(std::move(HighlightStableId), std::move(vHighlightKeysCandidate));
		return true;
	}
	catch(const std::bad_alloc &)
	{
		return false;
	}
	catch(const std::length_error &)
	{
		return false;
	}
}

void CMenus::RequestSettingsCardFocus(const char *pStableId)
{
	if(pStableId == nullptr || pStableId[0] == '\0')
		return;
	m_SettingsCardFocusStableId = pStableId;
}

void CMenus::StartSettingsPerfFixedWindow(const char *pOperation, const char *pContext, const char *pPage, const char *pTab, int MaxFrames)
{
	if(!PerfDebugEnabled())
		return;
	const SQmSettingsPerfWindowFrameResult Interrupted = m_SettingsPerfWindowTracker.StartFixedFrameWindow(
		pOperation,
		pContext,
		pPage,
		pTab,
		MaxFrames,
		g_Config.m_GfxVsync != 0 || g_Config.m_GfxRefreshRate > 0,
		Client()->PerfFrame());
	if(Interrupted.m_ShouldFlush)
		LogSettingsPerfWindowSummary(Interrupted.m_Summary);
}

void CMenus::StartSettingsPerfScrollWindow(const char *pOperation, const char *pContext, const char *pPage, const char *pTab)
{
	if(!PerfDebugEnabled())
		return;
	m_MenuUiPerfScrollActive = true;
	const SQmSettingsPerfWindowFrameResult Interrupted = m_SettingsPerfWindowTracker.EnsureScrollWindow(
		pOperation,
		pContext,
		pPage,
		pTab,
		0.250f,
		g_Config.m_GfxVsync != 0 || g_Config.m_GfxRefreshRate > 0,
		Client()->PerfFrame());
	if(Interrupted.m_ShouldFlush)
		LogSettingsPerfWindowSummary(Interrupted.m_Summary);
}

void CMenus::RecordSettingsPerfWindowFrame(double MenuDurationMs)
{
	if(!PerfDebugEnabled())
		return;
	if(Ui()->ConsumeMenuUiFirstWheelPerf())
		StartSettingsPerfScrollWindow("dropdown_first_wheel", SettingsPerfContextName(), "dropdown", "none");
	const SQmSettingsPerfWindowFrameResult Result = m_SettingsPerfWindowTracker.RecordFrame(Client()->RenderFrameTime(), MenuDurationMs, m_MenuUiPerfScrollActive, Client()->PerfFrame());
	if(Result.m_ShouldFlush)
		LogSettingsPerfWindowSummary(Result.m_Summary);
}

void CMenus::LogSettingsPerfWindowSummary(const SQmSettingsPerfWindowSummary &Summary) const
{
	if(!PerfDebugEnabled() || Summary.m_SampleFrames <= 0)
		return;

	char aPayload[1024];
	str_format(aPayload, sizeof(aPayload),
		"event=fps_summary operation=%s context=%s page=%s tab=%s sample_frames=%d sample_seconds=%.3f fps_avg=%.3f fps_min=%.3f fps_1pct_low=%.3f fps_1pct_source=real_sampled fps_max=%.3f frame_ms_avg=%.3f frame_ms_p95=%.3f frame_ms_p99=%.3f frame_ms_max=%.3f menu_ms_max=%.3f window_start_frame=%" PRIu64 " window_end_frame=%" PRIu64 " cap_limited=%d",
		Summary.m_aOperation,
		Summary.m_aContext,
		Summary.m_aPage,
		Summary.m_aTab,
		Summary.m_SampleFrames,
		Summary.m_SampleSeconds,
		Summary.m_FpsAvg,
		Summary.m_FpsMin,
		Summary.m_FpsOnePctLow,
		Summary.m_FpsMax,
		Summary.m_FrameMsAvg,
		Summary.m_FrameMsP95,
		Summary.m_FrameMsP99,
		Summary.m_FrameMsMax,
		Summary.m_MenuMsMax,
		Summary.m_WindowStartFrame,
		Summary.m_WindowEndFrame,
		Summary.m_CapLimited ? 1 : 0);
	QmPerfLogPayload("perf/fps", aPayload, Client());
}

const char *CMenus::SettingsPerfContextName() const
{
	return Client()->State() == IClient::STATE_ONLINE ? "online" : "offline";
}

const char *CMenus::SettingsPerfActiveOperation() const
{
	return m_SettingsPerfWindowTracker.ActiveOperation();
}

const char *CMenus::SettingsPerfStableTextScope(int Page) const
{
	(void)Page;
	if(str_comp(SettingsPerfActiveOperation(), "ingame_esc_open") == 0)
		return "target_settings";

	const char *pActivePage = m_SettingsPerfWindowTracker.ActivePage();
	if(pActivePage == nullptr || pActivePage[0] == '\0')
		return "settings";

	char aPage[32];
	str_copy(aPage, SettingsPageCacheKey(Page, -1).c_str(), sizeof(aPage));
	return str_comp(pActivePage, aPage) == 0 ? "target_settings" : "settings";
}

void CMenus::BeginSettingsTextVisibleLatencyProbe(const char *pSource, int64_t StartNs)
{
	const std::array<int, 3> Context = SettingsTextPlanVisibleContext(false);
	m_SettingsTextVisibleLatencyActive = true;
	m_SettingsTextVisibleLatencyStartNs = StartNs > 0 ? StartNs : time_get_nanoseconds().count();
	m_SettingsTextVisibleLatencyStartFrame = Client()->PerfFrame();
	m_SettingsTextVisibleLatencyPage = Context[1];
	m_SettingsTextVisibleLatencyTab = Context[2];
	m_SettingsTextVisibleLatencyFrames = 0;
	m_SettingsTextVisibleLatencyFirstVisibleNs = 0;
	m_SettingsTextVisibleLatencyVisibleFrames = 0;
	m_SettingsTextVisibleLatencyFirstFrameNew = -1;
	m_SettingsTextVisibleLatencySource = pSource != nullptr && pSource[0] != '\0' ? pSource : "page_switch";
}

void CMenus::DeactivateSettingsTextVisibleLatencyProbe()
{
	m_SettingsTextVisibleLatencyActive = false;
}

void CMenus::LogSettingsTextVisibleLatency()
{
	if(!m_SettingsTextVisibleLatencyActive)
		return;
	// 页面/页签已经变化或菜单已离开设置页时，旧的探针不再代表当前首屏。
	const std::array<int, 3> Context = SettingsTextPlanVisibleContext(false);
	if(!IsSettingsPageActive() ||
		Context[1] != m_SettingsTextVisibleLatencyPage ||
		Context[2] != m_SettingsTextVisibleLatencyTab)
	{
		m_SettingsTextVisibleLatencyActive = false;
		return;
	}
	if(m_MenuTextStableCandidatesThisFrame <= 0)
		return;

	++m_SettingsTextVisibleLatencyFrames;
	if(m_SettingsTextVisibleLatencyFirstFrameNew < 0)
		m_SettingsTextVisibleLatencyFirstFrameNew = m_MenuTextStableTextNewThisFrame;
	const int64_t NowNs = time_get_nanoseconds().count();
	// 探针跨度过长通常意味着设置页被关闭/被其它层挡住；直接丢弃，避免把
	// 非首屏时间混进延迟数据。下一次进入由 guard 的帧号间隙重新开始。
	if(NowNs - m_SettingsTextVisibleLatencyStartNs > 5000000000LL)
	{
		m_SettingsTextVisibleLatencyActive = false;
		return;
	}
	const bool TextComplete = QmSettingsTextVisibleFrameReady(m_MenuTextStableCandidatesThisFrame, m_MenuTextStablePoolHitsThisFrame, m_MenuTextStableMissesThisFrame, m_MenuTextStableStalesThisFrame);
	// 文字“出现”= 本帧所有候选都已从池中拿到完整文字（允许随后仍有一次样式重建）；
	// 之后还要等零重建才算“就绪”。两个时刻分开记录，才能区分“玩家看到字”
	// 与“文本成本已消掉”。
	if(TextComplete && m_SettingsTextVisibleLatencyFirstVisibleNs == 0)
	{
		m_SettingsTextVisibleLatencyFirstVisibleNs = NowNs;
		m_SettingsTextVisibleLatencyVisibleFrames = m_SettingsTextVisibleLatencyFrames;
	}
	if(!TextComplete)
		return;
	// 首屏就绪还要求本帧没有新建/重建容器：命中池但仍在重建说明预建内容
	// 与可见布局不一致，此时文字虽可见，但成本还没有真正消掉。
	if(m_MenuTextStableTextNewThisFrame != 0)
		return;

	char aPayload[448];
	str_format(aPayload, sizeof(aPayload),
		"event=settings_text_visible_latency source=%s page=%d tab=%d visible_ms=%.3f visible_frames=%d dur_ms=%.3f frames=%d first_frame_new=%d candidates=%d pool_hit=%d render_ready_hit=%d misses=%d stale=%d text_new=%d text_new_key=%d text_rebuild=%d glyph_revision=%" PRIu64 " graphics_reset=%u start_frame=%" PRIu64 " ready_frame=%" PRIu64,
		m_SettingsTextVisibleLatencySource,
		m_SettingsTextVisibleLatencyPage,
		m_SettingsTextVisibleLatencyTab,
		(double)(m_SettingsTextVisibleLatencyFirstVisibleNs - m_SettingsTextVisibleLatencyStartNs) / 1000000.0,
		m_SettingsTextVisibleLatencyVisibleFrames,
		(double)(NowNs - m_SettingsTextVisibleLatencyStartNs) / 1000000.0,
		m_SettingsTextVisibleLatencyFrames,
		m_SettingsTextVisibleLatencyFirstFrameNew,
		m_MenuTextStableCandidatesThisFrame,
		m_MenuTextStablePoolHitsThisFrame,
		m_MenuTextStableRenderReadyHitsThisFrame,
		m_MenuTextStableMissesThisFrame,
		m_MenuTextStableStalesThisFrame,
		m_MenuTextStableTextNewThisFrame,
		m_MenuTextStableTextNewKeyThisFrame,
		m_MenuTextStableTextRebuildThisFrame,
		TextRender()->GlyphAtlasRevision(),
		Graphics()->GraphicsResourcesResetVersion(),
		m_SettingsTextVisibleLatencyStartFrame,
		Client()->PerfFrame());
	QmPerfLogPayload("perf/settings-text", aPayload, Client(), "settings");
	m_SettingsTextVisibleLatencyActive = false;
}

void CMenus::OnReset()
{
	m_DemoPlayerState = DEMOPLAYER_NONE;
	DemolistCancelJob();
	ClearDemoCutOverwriteConfirmation();
	m_ScreenshotEditor.Close(this);
	m_TranslateProbe.Cancel();
	ResetDemoScreenshotPreview();
	ReleaseQmClientSettingsSearchInput();
	InvalidateSettingsRuntimeCaches(ESettingsInvalidationReason::CONFIG_HASH_CHANGED);
}

void CMenus::OnShutdown()
{
	DemolistCancelJob();
	ClearDemoCutOverwriteConfirmation();
	m_MapDifficultyCatalog.CancelDdnetRequests();
	m_MapDifficultyCatalog.CancelAxiomRequests();
	if(m_MapDifficultyCatalog.DdnetCacheDirty() && !m_MapDifficultyCatalog.SaveDdnetCache(Storage()))
		log_warn("map_difficulty", "could not save DDNet map difficulty cache");
	if(m_MapDifficultyCatalog.AxiomCacheDirty() && !m_MapDifficultyCatalog.SaveAxiomCache(Storage()))
		log_warn("map_difficulty", "could not save Axiom map difficulty cache");
	m_QmVoteMenu.m_Loader.Suspend();
	m_ScreenshotEditor.Close(this);
	m_TranslateProbe.Cancel();
	m_LocalSaveDisplay.Reset();
	m_QmMapUpload.Cancel();
	if(m_pRankDemoManifestRequest)
		m_pRankDemoManifestRequest->Abort();
	if(m_pRankDemoRequest)
		m_pRankDemoRequest->Abort();
	if(m_aRankDemoManifestPath[0] != '\0')
		Storage()->RemoveFile(m_aRankDemoManifestPath, qmclient::media_paths::StorageType(m_aRankDemoManifestPath));
	if(m_aRankDemoTempPath[0] != '\0')
		Storage()->RemoveFile(m_aRankDemoTempPath, qmclient::media_paths::StorageType(m_aRankDemoTempPath));
	m_pRankDemoManifestRequest = nullptr;
	m_pRankDemoRequest = nullptr;
	m_RankDemoDownloadStage = ERankDemoDownloadStage::IDLE;
	if(m_SettingsPerfWindowTracker.HasActiveWindow())
	{
		const SQmSettingsPerfWindowSummary Summary = m_SettingsPerfWindowTracker.FinishActiveWindow();
		LogSettingsPerfWindowSummary(Summary);
	}
	SaveSettingsRuntimeCacheMetadata();
	m_QmAuthorName.Reset(Graphics());
	ClearQmTitlePreviewContainers();
	InvalidateSettingsTextPool();
	ClearSettingsAssetsCardMetadataCache();
	ClearSettingsAssetPreviewResources();
	ClearSettingsTeePreviewCache();
	ClearSettingsLanguageRowCache();
	ReleaseBindKeyboard3DPreview();
	ResetDemoScreenshotPreview();
	m_ScreenshotManager.ClearThumbnails(Graphics());
	m_CommunityIcons.Shutdown();

	// 服务器列表扩展的释放：图形接口此刻仍存活（CKernel 尚未销毁），
	// 预览缓存的 GPU 资源必须在此窗口期释放，不能等到组件析构。
	if(auto *pServerBrowserImpl = dynamic_cast<CServerBrowser *>(ServerBrowser()))
		pServerBrowserImpl->m_MapDifficultySortKeyFunction = nullptr;
	m_MapPreviewPanel.Shutdown();

	// QmClient: 保存“最近缺失字形”集合，供下次启动后立即预热（详见 text.cpp）。
	Storage()->CreateFolder("qmclient", IStorage::TYPE_SAVE);
	TextRender()->QmSaveRecentGlyphs(Storage(), qm_storage::GLYPH_PREWARM_FILE);
}

CUIElement &CMenus::SettingsTextElement(int Page, int Tab, const char *pTextId)
{
	SMenuTextStyleKey StyleKey;
	return MenuTextElement(MENU_TEXT_SCOPE_SETTINGS, Page, Tab, -1, pTextId, StyleKey);
}

CUIElement &CMenus::SettingsTextElement(int Page, int Tab, const char *pTextId, const SMenuTextStyleKey &StyleKey)
{
	return MenuTextElement(MENU_TEXT_SCOPE_SETTINGS, Page, Tab, -1, pTextId, StyleKey);
}

void CMenus::ResolveSettingsCardTextContext(EMenuTextScope Scope, int &Page, int &Tab, int &Subtab) const
{
	// TClient 和栖梦卡片沿用原控件样式，文本计划的索引跟随本次渲染的宿主页签。
	if(Scope != MENU_TEXT_SCOPE_SETTINGS || (Page != SETTINGS_TCLIENT && Page != SETTINGS_QMCLIENT) || m_SettingsTextContextPage < 0)
		return;
	Page = m_SettingsTextContextPage;
	Tab = m_SettingsTextContextTab;
	if(Subtab >= 0)
		Subtab = m_SettingsTextContextSubtab;
}

void CMenus::CollectMenuTextPlanItem(EMenuTextScope Scope, int Page, int Tab, int Subtab, const char *pTextId, const char *pText, const CUIRect *pRect, float FontSize, int Align, const SLabelProperties &LabelProps, const SMenuTextStyleKey &StyleKey, const char *pSourceTag)
{
	if(!m_MenuTextPlanCollecting || m_pMenuTextPlanCollection == nullptr || pTextId == nullptr || pTextId[0] == '\0' || pText == nullptr || pText[0] == '\0' || pRect == nullptr || FontSize <= 0.0f || pRect->w <= 0.0f || pRect->h <= 0.0f)
		return;

	ResolveSettingsCardTextContext(Scope, Page, Tab, Subtab);
	SMenuTextPlanItem Item;
	Item.m_Scope = Scope;
	Item.m_Page = Page;
	Item.m_Tab = Tab;
	Item.m_Subtab = Subtab;
	Item.m_TextId = pTextId;
	Item.m_Text = pText;
	Item.m_Rect = *pRect;
	Item.m_FontSize = FontSize;
	Item.m_Align = Align;
	Item.m_LabelProps = LabelProps;
	Item.m_StyleKey = StyleKey;
	Item.m_StyleMode = MENU_TEXT_STYLE_EXACT;
	Item.m_SourceTag = pSourceTag != nullptr ? pSourceTag : "visible-wrapper";
	m_pMenuTextPlanCollection->push_back(Item);
}

CMenus::SMenuTextPlanItem CMenus::AddStableTextLabel(int Page, int Tab, int Subtab, const char *pTextId, const char *pText, const CUIRect &Rect, float FontSize, int Align, const SLabelProperties &LabelProps, const char *pSourceTag) const
{
	SMenuTextPlanItem Item;
	Item.m_Page = Page;
	Item.m_Tab = Tab;
	Item.m_Subtab = Subtab;
	Item.m_TextId = pTextId != nullptr ? pTextId : "";
	Item.m_Text = pText != nullptr ? pText : "";
	Item.m_Rect = Rect;
	Item.m_FontSize = FontSize;
	Item.m_Align = Align;
	Item.m_LabelProps = LabelProps;
	Item.m_StyleMode = MENU_TEXT_STYLE_RECT;
	Item.m_SourceTag = pSourceTag != nullptr ? pSourceTag : "label";
	return Item;
}

CMenus::SMenuTextPlanItem CMenus::AddStableTextDefault(int Page, int Tab, int Subtab, const char *pTextId, const char *pText, float Width, float Height, float FontSize, int Align, const char *pSourceTag) const
{
	SMenuTextPlanItem Item = AddStableTextLabel(Page, Tab, Subtab, pTextId, pText, CUIRect{0.0f, 0.0f, Width, Height}, FontSize, Align, {}, pSourceTag != nullptr ? pSourceTag : "default-style");
	Item.m_StyleMode = MENU_TEXT_STYLE_DEFAULT;
	Item.m_StyleKey = {};
	return Item;
}

CMenus::SMenuTextPlanItem CMenus::AddStableTextCheckbox(int Page, int Tab, int Subtab, const char *pTextId, const char *pText, const CUIRect &Rect, const char *pSourceTag) const
{
	CUIRect Box, Label;
	Rect.VSplitLeft(Rect.h, &Box, &Label);
	Label.VSplitLeft(5.0f, nullptr, &Label);
	Box.Margin(2.0f, &Box);
	SLabelProperties Props;
	Props.m_MaxWidth = Label.w;
	Props.m_MinimumFontSize = Box.h * CUi::ms_FontmodHeight * 0.7f;
	return AddStableTextLabel(Page, Tab, Subtab, pTextId, pText, Label, Box.h * CUi::ms_FontmodHeight, TEXTALIGN_ML, Props, pSourceTag != nullptr ? pSourceTag : "checkbox");
}

CMenus::SMenuTextPlanItem CMenus::AddStableTextScrollbar(int Page, int Tab, int Subtab, const char *pTextId, const char *pText, const CUIRect &Rect, unsigned Flags, const char *pSourceTag) const
{
	const CUIRect Label = ui_widget::SliderInputFieldLabelRect(Rect, pText != nullptr && pText[0] != '\0', Flags);
	SLabelProperties Props;
	Props.m_MaxWidth = Label.w;
	const float FontSize = Label.h * CUi::ms_FontmodHeight * 0.8f;
	const SMenuTextStyleKey StyleKey = BuildMenuTextStyleKey(&Label, FontSize, TEXTALIGN_ML, Props);
	SMenuTextPlanItem Item = AddStableTextLabel(Page, Tab, Subtab, pTextId, pText, Label, FontSize, TEXTALIGN_ML, Props, pSourceTag != nullptr ? pSourceTag : "scrollbar");
	Item.m_StyleMode = MENU_TEXT_STYLE_EXACT;
	Item.m_StyleKey = StyleKey;
	return Item;
}

CMenus::SMenuTextPlanItem CMenus::AddStableTextButton(int Page, int Tab, int Subtab, const char *pTextId, const char *pText, const CUIRect &Rect, const char *pSourceTag) const
{
	CUIRect Text = Rect;
	Text.HMargin(Rect.h >= 20.0f ? 2.0f : 1.0f, &Text);
	SLabelProperties Props;
	Props.m_MaxWidth = Text.w;
	return AddStableTextLabel(Page, Tab, Subtab, pTextId, pText, Text, Text.h * CUi::ms_FontmodHeight, TEXTALIGN_MC, Props, pSourceTag != nullptr ? pSourceTag : "button");
}

int CMenus::DoIngameMenuTab(CButtonContainer *pButtonContainer, int Page, const char *pTextId, const char *pText, int Checked, const CUIRect *pRect, int Corners)
{
	if(pTextId == nullptr)
		return DoButton_MenuTab(pButtonContainer, pText, Checked, pRect, Corners);
	CUIRect Text = *pRect;
	const float ContentScale = MENU_MENUBAR_CONTENT_SCALE_NEW;
	Text.HMargin(2.0f * ContentScale, &Text);
	SLabelProperties Props;
	Props.m_MaxWidth = Text.w;
	// 字号与 DoMenuTabV2Internal 同一条解析：ESC 顶部主导航取页签唯一字号档，
	// 不再乘内容缩放，避免文字测量与真实绘制两个字号。
	const float FontSize = ui_token::settings::MENU_NAV_FONT_SIZE;
	const SMenuTextStyleKey StyleKey = BuildMenuTextStyleKey(&Text, FontSize, TEXTALIGN_MC, Props);
	if(m_MenuTextPlanCollecting)
	{
		CollectMenuTextPlanItem(MENU_TEXT_SCOPE_INGAME, Page, -1, -1, pTextId, pText, &Text, FontSize, TEXTALIGN_MC, Props, StyleKey);
		return 0;
	}
	CUIElement &TextElement = MenuTextElement(MENU_TEXT_SCOPE_INGAME, Page, -1, -1, pTextId, StyleKey);
	return DoMenuTabV2(pButtonContainer, pText, Checked != 0, pRect, Corners, nullptr, nullptr, nullptr, nullptr, &TextElement, ContentScale, true);
}

int CMenus::DoIngameMenuButton(int Page, const char *pTextId, CButtonContainer *pButtonContainer, const char *pText, int Checked, const CUIRect *pRect, int Flags, int Corners, float Rounding, bool Disabled)
{
	if(pTextId == nullptr)
		return DoButton_Menu(pButtonContainer, pText, Checked, pRect, Flags, nullptr, Corners, Rounding);

	CUIRect Text = MenuButtonTextRect(pRect, 0.0f, 0.0f);
	SLabelProperties Props;
	Props.m_MaxWidth = Text.w;
	const SMenuTextStyleKey StyleKey = BuildMenuTextStyleKey(&Text, Text.h * CUi::ms_FontmodHeight, TEXTALIGN_MC, Props);
	if(m_MenuTextPlanCollecting)
	{
		CollectMenuTextPlanItem(MENU_TEXT_SCOPE_INGAME, Page, -1, -1, pTextId, pText, &Text, Text.h * CUi::ms_FontmodHeight, TEXTALIGN_MC, Props, StyleKey);
		return 0;
	}
	CUIElement &TextElement = MenuTextElement(MENU_TEXT_SCOPE_INGAME, Page, -1, -1, pTextId, StyleKey);
	Text = MenuButtonTextRect(pRect, 0.0f, 0.0f);
	// QmClient: 禁用态——背景压暗且不响应点击，位置/文案保持稳定（避免按钮忽隐忽现）。
	// 禁用时去掉点击/悬停旗标但仍绘制按钮背景，否则按钮只剩文字没有底色
	const ColorRGBA ButtonColor = Disabled ? ColorRGBA(0.45f, 0.45f, 0.5f, 0.35f) : ColorRGBA(1.0f, 1.0f, 1.0f, 0.5f);
	const int Result = DoButton_Menu(pButtonContainer, "", Checked, pRect, Disabled ? 0 : Flags, nullptr, Corners, Rounding, 0.0f, ButtonColor);
	CUIElement::SUIElementRect *pElementRect = TextElement.Rect(0);
	const bool HadReadyContainer = pElementRect->m_UITextContainer.Valid();
	DoMenuLabelStreamed(MENU_TEXT_SCOPE_INGAME, TextElement, &Text, pText, Text.h * CUi::ms_FontmodHeight, TEXTALIGN_MC, Props);
	if(&TextElement != &m_MenuTextFallbackElement && !HadReadyContainer && !pElementRect->m_UITextContainer.Valid())
	{
		if(!m_IngameServerInfoRenderActive)
		{
			CountMenuTextImmediateFallback();
			Ui()->DoLabel(&Text, pText, Text.h * CUi::ms_FontmodHeight, TEXTALIGN_MC, Props);
		}
	}
	return Result;
}

int CMenus::DoIngameMenuCheckBox(int Page, const char *pTextId, const void *pId, const char *pText, int Checked, const CUIRect *pRect)
{
	if(pTextId == nullptr)
		return DoButton_CheckBox(pId, pText, Checked, pRect);

	CUIRect Box, Label;
	pRect->VSplitLeft(pRect->h, &Box, &Label);
	Label.VSplitLeft(5.0f, nullptr, &Label);
	Box.Margin(2.0f, &Box);
	SLabelProperties Props;
	Props.m_MaxWidth = Label.w;
	Props.m_MinimumFontSize = Box.h * CUi::ms_FontmodHeight * 0.7f;
	if(m_MenuTextPlanCollecting)
	{
		DoIngameMenuLabel(Page, pTextId, &Label, pText, Box.h * CUi::ms_FontmodHeight, TEXTALIGN_ML, Props);
		return 0;
	}

	const int Result = DoButton_CheckBox_Common_WithLabelElement(pId, "", Checked ? "X" : "", pRect, BUTTONFLAG_LEFT, nullptr);
	DoIngameMenuLabel(Page, pTextId, &Label, pText, Box.h * CUi::ms_FontmodHeight, TEXTALIGN_ML, Props);
	return Result;
}

void CMenus::DoIngameMenuLabel(int Page, const char *pTextId, const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &LabelProps)
{
	if(pTextId == nullptr)
	{
		Ui()->DoLabel(pRect, pText, Size, Align, LabelProps);
		return;
	}
	const SMenuTextStyleKey StyleKey = BuildMenuTextStyleKey(pRect, Size, Align, LabelProps);
	if(m_MenuTextPlanCollecting)
	{
		CollectMenuTextPlanItem(MENU_TEXT_SCOPE_INGAME, Page, -1, -1, pTextId, pText, pRect, Size, Align, LabelProps, StyleKey);
		return;
	}
	CUIElement &Element = MenuTextElement(MENU_TEXT_SCOPE_INGAME, Page, -1, -1, pTextId, StyleKey);
	CUIElement::SUIElementRect *pElementRect = Element.Rect(0);
	const bool HadReadyContainer = pElementRect->m_UITextContainer.Valid();
	DoMenuLabelStreamed(MENU_TEXT_SCOPE_INGAME, Element, pRect, pText, Size, Align, LabelProps);
	if(&Element != &m_MenuTextFallbackElement && !HadReadyContainer && !pElementRect->m_UITextContainer.Valid() && pRect != nullptr)
	{
		if(!m_IngameServerInfoRenderActive)
		{
			CountMenuTextImmediateFallback();
			Ui()->DoLabel(pRect, pText, Size, Align, LabelProps);
		}
	}
}

void CMenus::DoIngameMenuTitleLabel(int Page, const char *pTextId, const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &LabelProps)
{
	if(pTextId == nullptr)
	{
		Ui()->DoLabel(pRect, pText, Size, Align, LabelProps);
		return;
	}
	const SMenuTextStyleKey StyleKey = BuildMenuTextStyleKey(pRect, Size, Align, LabelProps);
	if(m_MenuTextPlanCollecting)
	{
		CollectMenuTextPlanItem(MENU_TEXT_SCOPE_INGAME, Page, -1, -1, pTextId, pText, pRect, Size, Align, LabelProps, StyleKey);
		return;
	}
	CUIElement &Element = MenuTextElement(MENU_TEXT_SCOPE_INGAME, Page, -1, -1, pTextId, StyleKey);
	CUIElement::SUIElementRect *pElementRect = Element.Rect(0);
	const bool HadReadyContainer = pElementRect->m_UITextContainer.Valid();
	DoMenuLabelStreamed(MENU_TEXT_SCOPE_INGAME, Element, pRect, pText, Size, Align, LabelProps);
	if(&Element != &m_MenuTextFallbackElement && !HadReadyContainer && !pElementRect->m_UITextContainer.Valid() && pRect != nullptr)
	{
		if(!m_IngameServerInfoRenderActive)
		{
			CountMenuTextImmediateFallback();
			Ui()->DoLabel(pRect, pText, Size, Align, LabelProps);
		}
	}
}

void CMenus::SyncMenuTextPoolIdentity(uint64_t CurrentFrame)
{
	// 语言/字体哈希只随配置变化，但 MenuTextElement 每个标签都会调用；
	// 按帧缓存，避免同一帧内对同一批字体路径重复做 str_quickhash。
	if(m_MenuTextHashFrame != CurrentFrame)
	{
		m_MenuTextCachedLanguageHash = str_quickhash(g_Config.m_ClLanguagefile);
		// 分类字体（中文/图标符号）与各分类可变字重改变文本外观，一并计入菜单文本池字体键。
		m_MenuTextCachedFontHash = str_quickhash(g_Config.m_QmCustomFont) * 31 +
					   str_quickhash(g_Config.m_QmCustomFontCjk) * 131 +
					   str_quickhash(g_Config.m_QmCustomFontIcons) * 1013 +
					   (uint64_t)g_Config.m_QmCustomFontWeight * 10007 +
					   (uint64_t)g_Config.m_QmCustomFontWeightCjk * 100003;
		m_MenuTextHashFrame = CurrentFrame;
	}
	const uint64_t LanguageHash = m_MenuTextCachedLanguageHash;
	const uint64_t FontHash = m_MenuTextCachedFontHash;
	const uint64_t GlyphAtlasRevision = TextRender()->GlyphAtlasRevision();
	if(m_MenuTextPoolLanguageHash != 0 && m_MenuTextPoolLanguageHash != LanguageHash)
		InvalidateMenuTextPool("language");
	else if(m_MenuTextPoolFontHash != 0 && m_MenuTextPoolFontHash != FontHash)
		InvalidateMenuTextPool("font");
	else if(m_MenuTextPoolGlyphAtlasRevision != 0 && m_MenuTextPoolGlyphAtlasRevision != GlyphAtlasRevision)
		InvalidateMenuTextPool("glyph_atlas");
	m_MenuTextPoolLanguageHash = LanguageHash;
	m_MenuTextPoolFontHash = FontHash;
	m_MenuTextPoolGlyphAtlasRevision = GlyphAtlasRevision;
}

CUIElement &CMenus::MenuTextElement(EMenuTextScope Scope, int Page, int Tab, int Subtab, const char *pTextId, const SMenuTextStyleKey &StyleKey)
{
	ResolveSettingsCardTextContext(Scope, Page, Tab, Subtab);
	if(m_MenuTextPlanCollecting)
	{
		m_MenuTextPlanPendingItem = {};
		m_MenuTextPlanPendingItem.m_Scope = Scope;
		m_MenuTextPlanPendingItem.m_Page = Page;
		m_MenuTextPlanPendingItem.m_Tab = Tab;
		m_MenuTextPlanPendingItem.m_Subtab = Subtab;
		m_MenuTextPlanPendingItem.m_TextId = pTextId != nullptr ? pTextId : "";
		m_MenuTextPlanPendingItem.m_StyleKey = StyleKey;
		m_MenuTextPlanPendingItem.m_StyleMode = MENU_TEXT_STYLE_EXACT;
		m_MenuTextPlanPendingItem.m_SourceTag = "visible-wrapper";
		m_MenuTextPlanPendingActive = true;
		if(!m_MenuTextFallbackElement.IsRegistered())
			m_MenuTextFallbackElement.Init(Ui(), 1);
		return m_MenuTextFallbackElement;
	}

	// 身份缓存仍按 UI 帧更新；寿命和外层 LRU 用单调时钟，不能随帧率变化。
	SyncMenuTextPoolIdentity(Ui()->PopupSourceFrame());

	// 命中路径只在栈上格式化一次键，不分配字符串；未命中插入时才复制一次。
	char aKey[MENU_TEXT_CACHE_KEY_SIZE];
	FormatMenuTextCacheKey(aKey, sizeof(aKey), Scope, Page, Tab, Subtab, pTextId, StyleKey);
	const std::string_view Key(aKey);

	// 纯测量与背景模糊趟既不是玩家看到的文字，也不能和可见趟共用/扩张文本池。
	// 已存在的同代际条目原样返回，语言页预建校验仍能读到真实容器状态；缺失时
	// 返回临时元素，由 DoMenuLabelStreamed 直接即时绘制，不写入池。
	const bool MeasurementWithoutPoolMutation = Ui()->MeasurementOnly() && !m_MenuTextPoolPrebuildActive;
	if(MeasurementWithoutPoolMutation || Ui()->BackgroundRender())
	{
		auto PassiveIt = m_MenuTextPool.find(Key);
		if(PassiveIt != m_MenuTextPool.end() && PassiveIt->second.m_Generation == m_MenuTextPoolGeneration)
			return PassiveIt->second.m_Element;
		if(!m_MenuTextFallbackElement.IsRegistered())
			m_MenuTextFallbackElement.Init(Ui(), 1);
		return m_MenuTextFallbackElement;
	}

	const bool CountCoverage = MenuTextCoverageActive();
	auto It = m_MenuTextPool.find(Key);
	// descriptor/planned 只用于 visible guard 的诊断输出；正常帧不构造第二个 key，
	// 也不做这两次与缓存命中无关的查找。
	bool HasDescriptor = false;
	bool KeyPlanned = false;
	if(CountCoverage)
	{
		HasDescriptor = m_SettingsMenuTextPlannedDescriptors.find(MenuTextDescriptorKey(Scope, Page, Tab, Subtab, pTextId)) != m_SettingsMenuTextPlannedDescriptors.end();
		KeyPlanned = m_SettingsMenuTextPlannedKeys.find(Key) != m_SettingsMenuTextPlannedKeys.end();
		if(HasDescriptor && !KeyPlanned)
		{
			static uint64_t s_LastMismatchFrame = 0;
			static int s_MismatchLogs = 0;
			if(s_LastMismatchFrame != m_MenuTextCoverageFrame)
			{
				s_LastMismatchFrame = m_MenuTextCoverageFrame;
				s_MismatchLogs = 0;
			}
			if(s_MismatchLogs < 6 && PerfDebugEnabled())
			{
				char aPayload[256];
				str_format(aPayload, sizeof(aPayload), "event=settings_text_key_mismatch key=%.200s", aKey);
				QmPerfLogPayload("perf/settings-text", aPayload, Client(), "settings");
				++s_MismatchLogs;
			}
		}
	}
	if(CountCoverage)
	{
		if(m_MenuTextStableCandidatesThisFrame == 0)
		{
			m_MenuTextStableScopeThisFrame = Scope;
			m_MenuTextStablePageThisFrame = Page;
			m_MenuTextStableTabThisFrame = Tab;
			m_MenuTextStableSubtabThisFrame = Subtab;
		}
		++m_MenuTextStableCandidatesThisFrame;
		if(HasDescriptor)
			++m_MenuTextStablePlannedThisFrame;
		else
		{
			++m_MenuTextStableUnplannedThisFrame;
			++s_QmStableMissingDescriptorsThisFrame;
			++s_QmSettingsTextPlanCollectionTrace.m_MissingDescriptors;
		}
		if(It != m_MenuTextPool.end() && It->second.m_Generation == m_MenuTextPoolGeneration)
		{
			++m_MenuTextStablePoolHitsThisFrame;
			if(It->second.m_Element.Rect(0)->m_UITextContainer.Valid())
				++m_MenuTextStableHitsThisFrame;
		}
	}
	// 首帧出现「池里有这个 key、容器却从未构建」时，把同文本的计划项 key/矩形
	// 一并打出来，直接区分 key 不一致、矩形不一致和计划缺失三种原因。
	if(CountCoverage && m_MenuTextCoverageFrame == 1 && PerfDebugEnabled() &&
		It != m_MenuTextPool.end() && It->second.m_Generation == m_MenuTextPoolGeneration &&
		!It->second.m_Element.Rect(0)->m_UITextContainer.Valid())
	{
		static int s_InvalidContainerLogs = 0;
		if(s_InvalidContainerLogs < 4)
		{
			++s_InvalidContainerLogs;
			const CUIElement::SUIElementRect *pCached = It->second.m_Element.Rect(0);
			char aPayload[768];
			const CUIRect *pScreenNow = Ui()->Screen();
			str_format(aPayload, sizeof(aPayload), "event=settings_text_invalid_hit key=%.200s text_id=%.64s elem=%p pool=%d container=%d cached_w=%.1f cached_h=%.1f cached_text=%.32s screen_h=%.1f",
				aKey, pTextId != nullptr ? pTextId : "", (void *)&It->second.m_Element, (int)m_MenuTextPool.size(),
				pCached->m_UITextContainer.m_Index, pCached->m_Width, pCached->m_Height, pCached->m_Text.c_str(),
				pScreenNow != nullptr ? pScreenNow->h : -1.0f);
			int Appended = 0;
			for(const SMenuTextPlanItem &PlanItem : m_vSettingsMenuTextPrebuildPlan)
			{
				if(Appended >= 2 || pTextId == nullptr || PlanItem.m_TextId != pTextId)
					continue;
				const SMenuTextStyleKey PlanStyleKey = SettingsMenuTextPlanStyleKey(PlanItem);
				char aPlanKey[MENU_TEXT_CACHE_KEY_SIZE];
				FormatMenuTextCacheKey(aPlanKey, sizeof(aPlanKey), PlanItem.m_Scope, PlanItem.m_Page, PlanItem.m_Tab, PlanItem.m_Subtab, PlanItem.m_TextId.c_str(), PlanStyleKey);
				const size_t Used = str_length(aPayload);
				str_format(aPayload + Used, sizeof(aPayload) - Used, " plan_same_key=%d plan_key=%.150s plan_rect=%.1f:%.1f:%.1f:%.1f",
					str_comp(aPlanKey, aKey) == 0 ? 1 : 0, aPlanKey, PlanItem.m_Rect.x, PlanItem.m_Rect.y, PlanItem.m_Rect.w, PlanItem.m_Rect.h);
				++Appended;
			}
			QmPerfLogPayload("perf/settings-text", aPayload, Client(), "settings");
		}
	}
	if(It == m_MenuTextPool.end())
	{
		if(CountCoverage)
		{
			++m_MenuTextStableMissesThisFrame;
			LogSettingsTextPoolCoverageGap(Client(), "settings_text_miss", Scope, SettingsPerfStableTextScope(Page), Page, Tab, Subtab, aKey, "missing", HasDescriptor ? (KeyPlanned ? "not_built" : "key_mismatch") : "missing_descriptor", SettingsPerfActiveOperation(), m_MenuTextCoverageFrame);
		}
		TrimMenuTextPoolForInsert(time_get());
		It = m_MenuTextPool.try_emplace(std::string(Key)).first;
		It->second.m_Element.Init(Ui(), 1);
		It->second.m_StyleKey = StyleKey;
		It->second.m_Generation = m_MenuTextPoolGeneration;
		if(CountCoverage)
			m_MenuTextInsertedElementsThisFrame.insert(&It->second.m_Element);
	}
	else if(It->second.m_Generation != m_MenuTextPoolGeneration)
	{
		if(CountCoverage)
		{
			++m_MenuTextStableStalesThisFrame;
			LogSettingsTextPoolCoverageGap(Client(), "settings_text_stale", Scope, SettingsPerfStableTextScope(Page), Page, Tab, Subtab, aKey, m_MenuTextPoolLastStaleReason.empty() ? "style" : m_MenuTextPoolLastStaleReason.c_str(), KeyPlanned ? "stale_generation" : (HasDescriptor ? "key_mismatch" : "missing_descriptor"), SettingsPerfActiveOperation(), m_MenuTextCoverageFrame);
		}
		Ui()->ResetUIElement(It->second.m_Element);
		It->second.m_StyleKey = StyleKey;
		It->second.m_Generation = m_MenuTextPoolGeneration;
	}
	It->second.m_LastUsedTime = time_get();
	return It->second.m_Element;
}

int CMenus::TrimMenuTextPoolForInsert(int64_t Now)
{
	int Evictions = 0;
	if(QmMenuTextCacheTrimDue(Now, m_MenuTextLastTrimTime))
	{
		m_MenuTextLastTrimTime = Now;
		for(auto It = m_MenuTextPool.begin(); It != m_MenuTextPool.end();)
		{
			const bool Expired = QmMenuTextCacheEntryExpired(Now, It->second.m_LastUsedTime);
			if(!Expired)
			{
				++It;
				continue;
			}
			RemoveMenuTextContainerBuildRequest(It->second.m_Element);
			Ui()->ResetUIElement(It->second.m_Element);
			It = m_MenuTextPool.erase(It);
			++Evictions;
		}
	}
	while(m_MenuTextPool.size() >= QM_MENU_TEXT_CACHE_CAPACITY)
	{
		const auto Oldest = std::min_element(m_MenuTextPool.begin(), m_MenuTextPool.end(), [](const auto &A, const auto &B) {
			return A.second.m_LastUsedTime < B.second.m_LastUsedTime;
		});
		if(Oldest == m_MenuTextPool.end())
			break;
		RemoveMenuTextContainerBuildRequest(Oldest->second.m_Element);
		Ui()->ResetUIElement(Oldest->second.m_Element);
		m_MenuTextPool.erase(Oldest);
		++Evictions;
	}
	// 池里任何条目被墙钟或容量淘汰后，计划游标不能再假装“全部已构建”；
	// 回卷消费游标让后台预热重建缺失项，已在池内的条目仍会直接跳过。
	if(Evictions > 0)
	{
		m_SettingsMenuTextPlanCollectionDirty = true;
		m_SettingsMenuTextPoolMissingSample = -1;
		m_SettingsMenuTextPoolMissingSampleTime = 0;
		SettingsTextPlanProgress().RestartConsumption();
	}
	return Evictions;
}

void CMenus::DoSettingsLabelStreamed(CUIElement &Element, const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &LabelProps, int StrLen, const CTextCursor *pReadCursor, bool Render)
{
	DoMenuLabelStreamed(MENU_TEXT_SCOPE_SETTINGS, Element, pRect, pText, Size, Align, LabelProps, StrLen, pReadCursor, Render);
}

bool CMenus::MenuTextContainerNeedsBuild(CUIElement &Element, const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &LabelProps, int StrLen, const CTextCursor *pReadCursor) const
{
	if(pRect == nullptr || pText == nullptr)
		return false;
	return Ui()->LabelStreamedNeedsBuild(*Element.Rect(0), *pRect, pText, Size, Align, LabelProps, StrLen, pReadCursor);
}

void CMenus::QueueMenuTextContainerBuild(EMenuTextScope Scope, CUIElement &Element, const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &LabelProps, int StrLen, const CTextCursor *pReadCursor)
{
	if(pRect == nullptr || pText == nullptr)
		return;
	for(SMenuTextContainerBuildRequest &Request : m_vMenuTextContainerBuildRequests)
	{
		if(Request.m_pElement == &Element && Request.m_ElementLifetime.IsAlive())
		{
			Request.m_IngameScope = Scope == MENU_TEXT_SCOPE_INGAME && m_IngameServerInfoRenderActive;
			Request.m_Text = pText;
			Request.m_Rect = *pRect;
			Request.m_Size = Size;
			Request.m_Align = Align;
			Request.m_LabelProps = LabelProps;
			Request.m_StrLen = StrLen;
			Request.m_ReadCursorGlyphCount = pReadCursor == nullptr ? -1 : pReadCursor->m_GlyphCount;
			return;
		}
	}
	SMenuTextContainerBuildRequest Request;
	Request.m_IngameScope = Scope == MENU_TEXT_SCOPE_INGAME && m_IngameServerInfoRenderActive;
	Request.m_pElement = &Element;
	Request.m_ElementLifetime = Element.WeakRef();
	Request.m_Text = pText;
	Request.m_Rect = *pRect;
	Request.m_Size = Size;
	Request.m_Align = Align;
	Request.m_LabelProps = LabelProps;
	Request.m_StrLen = StrLen;
	Request.m_ReadCursorGlyphCount = pReadCursor == nullptr ? -1 : pReadCursor->m_GlyphCount;
	m_vMenuTextContainerBuildRequests.push_back(std::move(Request));
}

void CMenus::DrainMenuTextContainerBuildRequests()
{
	if(m_vMenuTextContainerBuildRequests.empty())
		return;
	const CSettingsTextScreenScope Screen(*Ui());
	while(!m_vMenuTextContainerBuildRequests.empty())
	{
		auto ReadyRequest = std::find_if(m_vMenuTextContainerBuildRequests.begin(), m_vMenuTextContainerBuildRequests.end(), [this](const SMenuTextContainerBuildRequest &Candidate) {
			const SSettingsAdaptiveBudgetOutput &Budget = Candidate.m_IngameScope ? m_IngameTextFrameBudget : m_CurrentSettingsUiFrameBudget;
			return Budget.m_TextContainerTokens > 0;
		});
		if(ReadyRequest == m_vMenuTextContainerBuildRequests.end())
			break;
		SMenuTextContainerBuildRequest Request = std::move(*ReadyRequest);
		m_vMenuTextContainerBuildRequests.erase(ReadyRequest);
		// 资源卡片缓存可能在请求消费前淘汰元素；先检查借用寿命，再访问元素。
		if(Request.m_pElement == nullptr || !Request.m_ElementLifetime.IsAlive())
			continue;
		bool TextContainerRecreated = false;
		SSettingsAdaptiveBudgetOutput &FrameBudget = Request.m_IngameScope ? m_IngameTextFrameBudget : m_CurrentSettingsUiFrameBudget;
		if(FrameBudget.m_TextContainerTokens <= 0)
			continue;
		--FrameBudget.m_TextContainerTokens;
		DrainMenuTextContainerBuild(*Request.m_pElement, &Request.m_Rect, Request.m_Text.c_str(), Request.m_Size, Request.m_Align, Request.m_LabelProps, Request.m_StrLen, nullptr, false, &TextContainerRecreated);
		(void)TextContainerRecreated;
	}
}

void CMenus::RemoveMenuTextContainerBuildRequest(const CUIElement &Element)
{
	m_vMenuTextContainerBuildRequests.erase(
		std::remove_if(m_vMenuTextContainerBuildRequests.begin(), m_vMenuTextContainerBuildRequests.end(), [&Element](const SMenuTextContainerBuildRequest &Request) {
			return Request.m_pElement == &Element;
		}),
		m_vMenuTextContainerBuildRequests.end());
}

void CMenus::DrainMenuTextContainerBuild(CUIElement &Element, const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &LabelProps, int StrLen, const CTextCursor *pReadCursor, bool Render, bool *pTextContainerRecreated) const
{
	Ui()->DoLabelStreamed(*Element.Rect(0), pRect, pText, Size, Align, LabelProps, StrLen, pReadCursor, Render, pTextContainerRecreated);
}

void CMenus::CountMenuTextImmediateFallback()
{
	if(MenuTextCoverageActive())
		++m_MenuTextStableFallbackImmediateThisFrame;
}

void CMenus::DoMenuLabelStreamed(EMenuTextScope Scope, CUIElement &Element, const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &LabelProps, int StrLen, const CTextCursor *pReadCursor, bool Render)
{
	if(pText == nullptr)
		return;
	// 缓存预算与最终绘制必须使用同一份短标签，避免逐帧排队重建。
	if(Scope == MENU_TEXT_SCOPE_SETTINGS && StrLen < 0 && pReadCursor == nullptr)
		pText = Ui()->PrepareCardLabel(pRect, pText, Render);
	if(m_MenuTextPlanCollecting)
	{
		if(m_MenuTextPlanPendingActive)
		{
			SMenuTextPlanItem Item = m_MenuTextPlanPendingItem;
			Item.m_Text = pText;
			Item.m_Rect = pRect != nullptr ? *pRect : CUIRect{};
			Item.m_FontSize = Size;
			Item.m_Align = Align;
			Item.m_LabelProps = LabelProps;
			if(m_pMenuTextPlanCollection != nullptr && SettingsMenuTextPlanItemBuildable(Item))
				m_pMenuTextPlanCollection->push_back(Item);
			m_MenuTextPlanPendingActive = false;
		}
		return;
	}

	// 纯测量趟只服务布局高度，不参与缓存命中、不使用可见页兜底，
	// 更不能因为测量时的标签上下文不同而改写文本容器。
	if(Ui()->MeasurementOnly())
		return;

	// 背景趟是模糊后的静态副本，不能和可见趟共用文本池：同一 key 在
	// 两趟里可能使用不同的括号拆分布局，逐帧互相覆盖会持续重建容器。
	if(Ui()->BackgroundRender())
	{
		if(Render && pRect != nullptr)
			Ui()->DoLabel(pRect, pText, Size, Align, LabelProps);
		return;
	}

	if(&Element == &m_MenuTextFallbackElement)
	{
		if(Render && MenuTextCoverageActive() && Scope != MENU_TEXT_SCOPE_SETTINGS)
			++m_MenuTextStableFallbackImmediateThisFrame;
		if(Render && !(Scope == MENU_TEXT_SCOPE_INGAME && m_IngameServerInfoRenderActive))
			Ui()->DoLabel(pRect, pText, Size, Align, LabelProps);
		return;
	}

	CUIElement::SUIElementRect *pElementRect = Element.Rect(0);
	if(pElementRect->m_TextColor != TextRender()->GetTextColor() || pElementRect->m_TextOutlineColor != TextRender()->GetTextOutlineColor())
	{
		pElementRect->m_TextColor = TextRender()->GetTextColor();
		pElementRect->m_TextOutlineColor = TextRender()->GetTextOutlineColor();
	}

	const bool NeedsBuild = MenuTextContainerNeedsBuild(Element, pRect, pText, Size, Align, LabelProps, StrLen, pReadCursor);
	if(NeedsBuild && MenuTextCoverageActive() && Render && !Ui()->MeasurementOnly() && !Ui()->BackgroundRender())
	{
		// 可见页绝不把文字留到后续帧：miss 先插入文本池，再在这里同帧建容器并绘制。
		// 后台预热的职责是让这里大概率不触发，而不是用空白/旧内容掩盖冷切页。
		const bool HadValidContainer = pElementRect->m_UITextContainer.Valid();
		const float OldWidth = pElementRect->m_Width;
		const float OldHeight = pElementRect->m_Height;
		if(HadValidContainer && m_MenuTextCoverageFrame == 1 && PerfDebugEnabled())
		{
			// 首帧“容器已存在、尺寸也没变却仍重建”只可能来自样式/文本判定；
			// 把每个分量摊平，避免再靠猜。
			static int s_StyleRebuildLogs = 0;
			if(s_StyleRebuildLogs < 6)
			{
				++s_StyleRebuildLogs;
				const int Flags = Ui()->GetLabelFlagsForProperties(LabelProps, pReadCursor);
				char aPayload[512];
				str_format(aPayload, sizeof(aPayload),
					"event=settings_text_style_rebuild text_changed=%d size_changed=%d baked_color=%d font=%.4f/%.4f align=%d/%d maxw=%.4f/%.4f flags=%d/%d cursor=%d/%d text=%.40s",
					str_comp(pElementRect->m_Text.c_str(), pText) != 0 ? 1 : 0,
					(pElementRect->m_Width != pRect->w || pElementRect->m_Height != pRect->h) ? 1 : 0,
					pElementRect->BakedColorMatches(LabelProps.m_vColorSplits, TextRender()->GetTextColor()) ? 0 : 1,
					pElementRect->m_FontSize, Size,
					(int)pElementRect->m_TextAlign, Align,
					pElementRect->m_LabelMaxWidth, LabelProps.m_MaxWidth,
					pElementRect->m_LabelFlags, Flags,
					pElementRect->m_ReadCursorGlyphCount, pReadCursor == nullptr ? -1 : pReadCursor->m_GlyphCount,
					pText);
				QmPerfLogPayload("perf/settings-text", aPayload, Client(), "settings");
			}
		}
		bool TextContainerRecreated = false;
		DrainMenuTextContainerBuild(Element, pRect, pText, Size, Align, LabelProps, StrLen, pReadCursor, false, &TextContainerRecreated);
		if(TextContainerRecreated && m_MenuTextCoverageFrame == 1 && m_MenuTextStableTextNewThisFrame <= 4 && PerfDebugEnabled())
		{
			char aPayload[256];
			str_format(aPayload, sizeof(aPayload), "event=settings_text_first_rebuild had_valid=%d old_w=%.1f old_h=%.1f new_w=%.1f new_h=%.1f text=%.48s",
				HadValidContainer ? 1 : 0, OldWidth, OldHeight, pRect != nullptr ? pRect->w : -1.0f, pRect != nullptr ? pRect->h : -1.0f, pText);
			QmPerfLogPayload("perf/settings-text", aPayload, Client(), "settings");
		}
		if(pElementRect->m_UITextContainer.Valid())
		{
			++m_MenuTextStableRenderReadyHitsThisFrame;
			Ui()->RenderLabelTextContainerAligned(*pElementRect, pRect, Align);
			if(TextContainerRecreated)
			{
				++m_MenuTextStableTextNewThisFrame;
				if(m_MenuTextInsertedElementsThisFrame.erase(&Element) > 0)
					++m_MenuTextStableTextNewKeyThisFrame;
				else
					++m_MenuTextStableTextRebuildThisFrame;
			}
			else
			{
				++m_MenuTextStableTextReusedThisFrame;
				++m_MenuTextStableReusedThisFrame;
			}
		}
		else if(Scope != MENU_TEXT_SCOPE_SETTINGS)
		{
			Ui()->DoLabel(pRect, pText, Size, Align, LabelProps);
		}
		if(m_pActiveSettingsTextPerfStats != nullptr)
		{
			if(TextContainerRecreated)
				++m_pActiveSettingsTextPerfStats->m_New;
			else
				++m_pActiveSettingsTextPerfStats->m_Reused;
		}
		return;
	}

	if(NeedsBuild)
	{
		if(MenuTextCoverageActive())
			++m_MenuTextStableBuildQueuedThisFrame;
		QueueMenuTextContainerBuild(Scope, Element, pRect, pText, Size, Align, LabelProps, StrLen, pReadCursor);
		if(Render && pRect != nullptr)
		{
			if(pElementRect->m_UITextContainer.Valid())
			{
				Ui()->RenderLabelTextContainerAligned(*pElementRect, pRect, Align);
			}
			else if((Scope == MENU_TEXT_SCOPE_INGAME ? m_IngameTextFrameBudget.m_TextContainerTokens : m_CurrentSettingsUiFrameBudget.m_TextContainerTokens) <= 0)
			{
				// 可见的服务器信息文本是可延迟内容：没有旧容器时保持空白，
				// 不为占位文本额外触发一次光栅化。
				if(!(Scope == MENU_TEXT_SCOPE_INGAME && m_IngameServerInfoRenderActive))
					Ui()->DoLabel(pRect, pText, Size, Align, LabelProps);
			}
		}
		return;
	}

	bool TextContainerRecreated = false;
	if(Render && pElementRect->m_UITextContainer.Valid() && pRect != nullptr)
	{
		if(MenuTextCoverageActive())
			++m_MenuTextStableRenderReadyHitsThisFrame;
		Ui()->RenderLabelTextContainerAligned(*pElementRect, pRect, Align);
	}
	if(m_pActiveSettingsTextPerfStats != nullptr)
	{
		if(TextContainerRecreated)
			++m_pActiveSettingsTextPerfStats->m_New;
		else
			++m_pActiveSettingsTextPerfStats->m_Reused;
	}
	if(MenuTextCoverageActive())
	{
		if(TextContainerRecreated)
			++m_MenuTextStableTextNewThisFrame;
		else
		{
			++m_MenuTextStableTextReusedThisFrame;
			++m_MenuTextStableReusedThisFrame;
		}
	}
}

int CMenus::SettingsTextContainerCount()
{
	int Count = 0;
	for(auto &[Key, Entry] : m_MenuTextPool)
	{
		(void)Key;
		const CUIElement::SUIElementRect *pRect = Entry.m_Element.Rect(0);
		if(pRect != nullptr && pRect->m_UITextContainer.Valid())
			++Count;
	}
	return Count;
}

int CMenus::MenuTextPoolSizeForTesting() const
{
	return (int)m_MenuTextPool.size();
}

CMenus::CScopedMenuTextVisibleGuard::CScopedMenuTextVisibleGuard(CMenus *pMenus) :
	m_pMenus(pMenus),
	m_Previous(pMenus->m_MenuTextPoolVisibleGuard)
{
	m_pMenus->m_MenuTextPoolVisibleGuard = true;
	if(!m_Previous)
	{
		// Stack bottom: clear per-frame counters (defense against cross-frame accumulation).
		// Nested guards inherit the parent's accumulated counters and add their own on top,
		// so only the outermost guard flushes the log on destruct (see v2 roadmap §4.2.2
		// double-bookkeeping fix). Without this gate, inner guard wipes outer's accumulation
		// and both destructors log — producing 2x duplicate settings_text_usage payloads.
		++m_pMenus->m_MenuTextCoverageFrame;
		m_pMenus->m_MenuTextStableCandidatesThisFrame = 0;
		m_pMenus->m_MenuTextStableHitsThisFrame = 0;
		m_pMenus->m_MenuTextStablePoolHitsThisFrame = 0;
		m_pMenus->m_MenuTextStableRenderReadyHitsThisFrame = 0;
		m_pMenus->m_MenuTextStableBuildQueuedThisFrame = 0;
		m_pMenus->m_MenuTextStableFallbackImmediateThisFrame = 0;
		m_pMenus->m_MenuTextStableReusedThisFrame = 0;
		m_pMenus->m_MenuTextStableTextNewThisFrame = 0;
		m_pMenus->m_MenuTextStableTextNewKeyThisFrame = 0;
		m_pMenus->m_MenuTextStableTextRebuildThisFrame = 0;
		m_pMenus->m_MenuTextStableTextReusedThisFrame = 0;
		m_pMenus->m_MenuTextInsertedElementsThisFrame.clear();
		m_pMenus->m_MenuTextStableScopeThisFrame = CMenus::MENU_TEXT_SCOPE_SETTINGS;
		m_pMenus->m_MenuTextStablePageThisFrame = -1;
		m_pMenus->m_MenuTextStableTabThisFrame = -1;
		m_pMenus->m_MenuTextStableSubtabThisFrame = -1;
		m_pMenus->m_MenuTextStableMissesThisFrame = 0;
		m_pMenus->m_MenuTextStableStalesThisFrame = 0;
		m_pMenus->m_MenuTextStablePlannedThisFrame = 0;
		m_pMenus->m_MenuTextStableUnplannedThisFrame = 0;
		s_QmStableMissingDescriptorsThisFrame = 0;

		// 首帧由这里兜底（设置页可能是进程启动后的第一个菜单页）；之后的重开
		// 由 SetMenuPage/SetGamePage 显式开始，避免把中间没有渲染设置页的帧
		// 误判成新的首屏。
		if(m_pMenus->m_MenuTextCoverageFrame == 1)
			m_pMenus->BeginSettingsTextVisibleLatencyProbe("menu_open");
	}
}

CMenus::CScopedMenuTextVisibleGuard::~CScopedMenuTextVisibleGuard()
{
	if(!m_Previous && m_pMenus->m_MenuTextStableCandidatesThisFrame > 0)
	{
		const int Page = m_pMenus->m_MenuTextStablePageThisFrame;
		const CMenus::EMenuTextScope Scope = m_pMenus->m_MenuTextStableScopeThisFrame;
		LogSettingsTextPoolUsage(m_pMenus->Client(), Scope, m_pMenus->SettingsPerfStableTextScope(Page), Page, m_pMenus->m_MenuTextStableTabThisFrame, m_pMenus->m_MenuTextStableSubtabThisFrame, m_pMenus->SettingsPerfActiveOperation(), m_pMenus->m_MenuTextCoverageFrame,
			m_pMenus->m_MenuTextStableCandidatesThisFrame, m_pMenus->m_MenuTextStableHitsThisFrame, m_pMenus->m_MenuTextStableReusedThisFrame,
			m_pMenus->m_MenuTextStableMissesThisFrame, m_pMenus->m_MenuTextStableStalesThisFrame, m_pMenus->m_MenuTextStableTextNewThisFrame,
			m_pMenus->m_MenuTextStableTextNewKeyThisFrame, m_pMenus->m_MenuTextStableTextRebuildThisFrame, m_pMenus->m_MenuTextStableTextReusedThisFrame,
			m_pMenus->m_MenuTextStablePlannedThisFrame, m_pMenus->m_MenuTextStableUnplannedThisFrame, m_pMenus->m_MenuTextStablePoolHitsThisFrame, m_pMenus->m_MenuTextStableRenderReadyHitsThisFrame,
			m_pMenus->m_MenuTextStableBuildQueuedThisFrame, m_pMenus->m_MenuTextStableFallbackImmediateThisFrame);
	}
	m_pMenus->LogSettingsTextVisibleLatency();
	m_pMenus->m_MenuTextPoolVisibleGuard = m_Previous;
}

CMenus::CScopedMenuTextCoverageSuppression::CScopedMenuTextCoverageSuppression(CMenus *pMenus) :
	m_pMenus(pMenus),
	m_Previous(pMenus->m_MenuTextCoverageSuppressed)
{
	m_pMenus->m_MenuTextCoverageSuppressed = true;
}

CMenus::CScopedMenuTextCoverageSuppression::~CScopedMenuTextCoverageSuppression()
{
	m_pMenus->m_MenuTextCoverageSuppressed = m_Previous;
}

CMenus::CScopedMenuTextPoolPrebuild::CScopedMenuTextPoolPrebuild(CMenus *pMenus) :
	m_pMenus(pMenus),
	m_Previous(pMenus->m_MenuTextPoolPrebuildActive)
{
	m_pMenus->m_MenuTextPoolPrebuildActive = true;
}

CMenus::CScopedMenuTextPoolPrebuild::~CScopedMenuTextPoolPrebuild()
{
	m_pMenus->m_MenuTextPoolPrebuildActive = m_Previous;
}

bool CMenus::PrebuildSettingsTextPlanItem(const SMenuTextPlanItem &Item, int &RemainingBudget)
{
	if(RemainingBudget <= 0 || !SettingsMenuTextPlanItemBuildable(Item))
		return false;
	// 计划项里的 m_Text 已经是收集时按真实调用上下文跑过 PrepareCardLabel 的最终文本
	// （卡片正文会拆括号提示，普通按钮/行标签不会）。预建必须原样使用它：再次按
	// 「强制开启提示拆分」重算会把按钮标签拆开，首帧再按未拆文本重建一次。
	const char *pBuildText = Item.m_Text.c_str();
	const int BuildStrLen = (int)Item.m_Text.size();
	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	if(!SettingsGlyphPixelSize(Item.m_FontSize, ScreenY1 - ScreenY0, Graphics()->ScreenHeight()))
		return false;

	const SMenuTextStyleKey StyleKey = SettingsMenuTextPlanStyleKey(Item);
	CUIElement &Element = MenuTextElement(Item.m_Scope, Item.m_Page, Item.m_Tab, Item.m_Subtab, Item.m_TextId.c_str(), StyleKey);
	CUIElement::SUIElementRect *pRect = Element.Rect(0);
	const bool NeedsBuild = MenuTextContainerNeedsBuild(Element, &Item.m_Rect, pBuildText, Item.m_FontSize, Item.m_Align, Item.m_LabelProps, BuildStrLen, nullptr);
	if(NeedsBuild)
	{
		SSettingsWarmupFrameBudget Budget{};
		Budget.m_MaxTextContainers = RemainingBudget;
		if(!SettingsWarmupConsumeBudget(Budget, ESettingsWarmupCost::TEXT_CONTAINER))
			return false;
		RemainingBudget = Budget.m_MaxTextContainers;
	}

	bool TextContainerRecreated = false;
	DrainMenuTextContainerBuild(Element, &Item.m_Rect, pBuildText, Item.m_FontSize, Item.m_Align, Item.m_LabelProps, BuildStrLen, nullptr, false, &TextContainerRecreated);
	(void)TextContainerRecreated;
	// 字形尚未就绪时 CreateTextContainer 会失败，池条目存在但容器无效。
	// 不能把这种条目算作已预建，否则游标会跳过真正缺的首屏文本。
	if(!pRect->m_UITextContainer.Valid())
	{
		if(PerfDebugEnabled())
		{
			static uint64_t s_LastFailFrame = 0;
			static int s_FailLogs = 0;
			const uint64_t FailFrame = Client()->PerfFrame();
			if(s_LastFailFrame != FailFrame)
			{
				s_LastFailFrame = FailFrame;
				s_FailLogs = 0;
			}
			if(s_FailLogs < 6)
			{
				char aPayload[320];
				str_format(aPayload, sizeof(aPayload),
					"event=settings_text_prebuild_fail id=%s text_len=%d prepared_len=%d raw_w=%.1f raw_h=%.1f rect_w=%.1f rect_h=%.1f font=%.1f",
					Item.m_TextId.c_str(), str_length(Item.m_Text.c_str()), str_length(pBuildText),
					Item.m_Rect.w, Item.m_Rect.h, pRect->m_Width, pRect->m_Height, Item.m_FontSize);
				QmPerfLogPayload("perf/settings-text", aPayload, Client(), "settings");
				++s_FailLogs;
			}
		}
		return false;
	}
	return true;
}

CMenus::SSettingsTextGlyphPrewarmStats CMenus::PrewarmSettingsTextGlyphs(int MaxBatches, int MaxNewGlyphs)
{
	SSettingsTextGlyphPrewarmStats Stats;
	if(g_Config.m_QmSettingsPrewarm == 0 || !TextRender()->QmGlyphWorkerEnabled())
	{
		Stats.m_Complete = true;
		return Stats;
	}
	if(MaxBatches <= 0 || MaxNewGlyphs <= 0)
		return Stats;
	if(m_SettingsMenuTextPlanCollectionDirty || !m_SettingsMenuTextPlanCollectionComplete)
	{
		Stats.m_Complete = true;
		return Stats;
	}
	if(!m_SettingsMenuTextGlyphDemandPrepared ||
		m_SettingsMenuTextGlyphDemandGeneration != m_SettingsMenuTextPlanCollectionGeneration ||
		m_SettingsMenuTextGlyphDemandVisibleContext != m_SettingsMenuTextVisiblePlanContext)
		BuildSettingsMenuTextGlyphDemand();
	if(!m_SettingsMenuTextGlyphDemandPrepared)
	{
		Stats.m_Complete = true;
		return Stats;
	}
	const auto &Batches = m_SettingsMenuTextGlyphDemand.PrewarmBatches();
	Stats.m_RemainingBatches = maximum(0, (int)Batches.size() - (int)m_SettingsMenuTextGlyphBatchCursor);
	while(m_SettingsMenuTextGlyphBatchCursor < Batches.size() && Stats.m_Batches < MaxBatches &&
		Stats.m_NewlyQueued < MaxNewGlyphs)
	{
		const SSettingsGlyphPrewarmBatch &Batch = Batches[m_SettingsMenuTextGlyphBatchCursor];
		int NewlyQueued = 0;
		bool AllScheduled = false;
		TextRender()->QmQueueTextGlyphsForPrewarm(Batch.m_Text.c_str(), Batch.m_PixelSize, (int)Batch.m_GlyphCount, &NewlyQueued, &AllScheduled);
		Stats.m_NewlyQueued += NewlyQueued;
		if(!AllScheduled)
			break;
		++m_SettingsMenuTextGlyphBatchCursor;
		++Stats.m_Batches;
	}
	Stats.m_RemainingBatches = maximum(0, (int)Batches.size() - (int)m_SettingsMenuTextGlyphBatchCursor);
	Stats.m_Complete = m_SettingsMenuTextGlyphBatchCursor >= Batches.size();
	return Stats;
}

void CMenus::BuildIngameMenuTextPlan(std::vector<SMenuTextPlanItem> &vItems, CUIRect MainView)
{
	static constexpr const char *s_apRequiredIngameTabTextIds[] = {
		"ingame-tab-game",
		"ingame-tab-players",
		"ingame-tab-server-info",
		"ingame-tab-browser",
		"ingame-tab-ghost",
		"ingame-tab-call-vote",
	};
	(void)s_apRequiredIngameTabTextIds;
	const CSettingsTextPlanValueRestore GamePageRestore(m_GamePage);
	const CSettingsTextPlanValueRestore ControlPageOpeningRestore(m_ControlPageOpening);
	const CSettingsTextPlanCollectionScope CollectionScope(m_MenuTextPlanCollecting, m_pMenuTextPlanCollection, m_MenuTextPlanPendingActive, m_MenuTextPlanPendingItem, vItems);

	CUIRect TabBar, ContentView;
	MainView.HSplitTop(MENU_MENUBAR_HEIGHT_NEW, &TabBar, &ContentView);
	QmApplyMenuPageSideInset(&TabBar, MainView.w + 16.0f);
	QmApplyMenuPageSideInset(&ContentView, MainView.w + 16.0f);

	RunSettingsTextPlanMeasurement(Ui(), [&] {
		m_GamePage = PAGE_SERVER_INFO;
		RenderMenubar(TabBar, IClient::STATE_ONLINE);
		RenderServerInfo(ContentView);
	});
}

CUIRect CMenus::MenuTextOuterScreen() const
{
	if(Ui()->Screen() == nullptr)
		return CUIRect{0.0f, 0.0f, 0.0f, 0.0f};
	CUIRect Screen = *Ui()->Screen();
	// 与 CMenus::Render 的菜单安全区保持同一条路径；计划按未内缩的 Screen 采样时，
	// 卡片宽度、字号和 MaxWidth 都会比可见页大一圈，容器键因此永远对不上。
	if((Client()->State() != IClient::STATE_DEMOPLAYBACK && !(GameClient()->ReplaySessionStatus().ViewMode() && !IsActive())) || m_Popup != POPUP_NONE)
		Screen.Margin(ui_token::panel::MARGIN, &Screen);
	return Screen;
}

SSettingsTextPlanProgressView CMenus::SettingsTextPlanProgress()
{
	return {m_SettingsMenuTextPlanCursor, m_SettingsMenuTextPlanCollectionCursor, m_MenuTextGlyphPrewarm,
		m_SettingsMenuTextPlanCollectionDirty, m_SettingsMenuTextPlanCollectionComplete, m_SettingsMenuTextVisiblePlanReady, m_SettingsMenuTextVisiblePlanContext};
}

int CMenus::SettingsTextPlanCursorRemaining() const
{
	return CountMissingSettingsMenuTextPlanItems();
}

std::array<int, 3> CMenus::SettingsTextPlanVisibleContext(bool Ingame)
{
	if(Ingame)
		return {1, -1, -1};
	const int Page = SettingsCanonicalPage(g_Config.m_UiSettingsPage);
	int Tab = -1;
	switch(Page)
	{
	case SETTINGS_TCLIENT: Tab = m_TClientSettingsTab; break;
	case SETTINGS_QMCLIENT: Tab = m_QmClientSettingsTab; break;
	case SETTINGS_CONTRIBUTORS: Tab = m_CreditsSettingsTab; break;
	case SETTINGS_GRAPHICS: Tab = g_Config.m_QmGraphicsTab; break;
	case SETTINGS_APPEARANCE: Tab = m_AppearanceSettingsTab; break;
	case SETTINGS_DDNET: Tab = g_Config.m_QmDdnetTab; break;
	case SETTINGS_CONTROLS:
		Tab = static_cast<int>(g_Config.m_UiSettingsPage == SETTINGS_CONFIGS ? CMenusSettingsControls::ETab::CONFIGS : m_MenusSettingsControls.m_Tab);
		break;
	case SETTINGS_TEE:
		Tab = (g_Config.m_UiSettingsPage == SETTINGS_PROFILES ? TEE_TAB_PROFILES : m_TeeSettingsSubTab) * 2 + (m_Dummy ? 1 : 0);
		break;
	default: break;
	}
	return {0, Page, Tab};
}

bool CMenus::PrepareSettingsMenuTextPlanCollectionUnits(const char *pOperationOverride)
{
	try
	{
		const char *pOperation = pOperationOverride != nullptr ? pOperationOverride : SettingsPerfActiveOperation();
		const bool IngameEscOperation = pOperation != nullptr && str_comp(pOperation, "ingame_esc_open") == 0;
		const uint64_t LayoutSignature = SettingsMenuTextPlanLayoutSignature();
		if(m_SettingsMenuTextPlanLayoutSignature != 0 && LayoutSignature != 0 &&
			m_SettingsMenuTextPlanLayoutSignature != LayoutSignature)
			m_SettingsMenuTextPlanCollectionDirty = true;
		if(LayoutSignature != 0)
			m_SettingsMenuTextPlanLayoutSignature = LayoutSignature;
		std::string Operation = MenuTextPlanOperation(pOperation);
		const auto VisibleContext = SettingsTextPlanVisibleContext(false);
		const int CurrentPage = VisibleContext[1];
		const int CurrentTab = VisibleContext[2];
		// 当前可见页必须在队首：全量计划未完成时切换页面，先把新页面的首屏预建排到最前，
		// 不能沿用上一页的可见单元顺序。计划已完成时 SettingsMenuTextPrebuildReady 会在
		// 更外层提前返回，不会因为单纯切页反复重建。
		const bool VisibleUnitMatches = !m_vSettingsMenuTextPlanCollectionUnits.empty() &&
						m_vSettingsMenuTextPlanCollectionUnits.front().m_Kind == (IngameEscOperation ? MENU_TEXT_PLAN_UNIT_INGAME_ESC : MENU_TEXT_PLAN_UNIT_VISIBLE_SETTINGS) &&
						(IngameEscOperation || (m_vSettingsMenuTextPlanCollectionUnits.front().m_Page == CurrentPage && m_vSettingsMenuTextPlanCollectionUnits.front().m_Tab == CurrentTab));
		const bool ReusablePlan = !m_SettingsMenuTextPlanCollectionDirty &&
					  m_SettingsMenuTextPlanCollectionGeneration == m_MenuTextPoolGeneration &&
					  m_SettingsMenuTextPlanCollectionOperation == Operation;
		if(ReusablePlan && VisibleUnitMatches)
			return true;
		if(ReusablePlan && m_SettingsMenuTextPlanCollectionComplete && !m_vSettingsMenuTextPlanCollectionUnits.empty())
		{
			// 计划收集完成后切页只改变“先建哪一页”，不能清空计划重收。
			// 清空会把已经建好的容器重新算进 backlog，实测一次切页就能从 66 打回 737，
			// 后台预热看起来一直在原地踏步；这里只把新可见页的条目排到预建队首。
			m_vSettingsMenuTextPlanCollectionUnits.front() = SSettingsMenuTextPlanCollectionUnit{
				IngameEscOperation ? MENU_TEXT_PLAN_UNIT_INGAME_ESC : MENU_TEXT_PLAN_UNIT_VISIBLE_SETTINGS,
				CurrentPage,
				CurrentTab,
			};
			const auto IsVisibleItem = [IngameEscOperation, CurrentPage, CurrentTab](const SMenuTextPlanItem &Item) {
				if(IngameEscOperation)
					return Item.m_Scope == MENU_TEXT_SCOPE_INGAME;
				if(Item.m_Scope != MENU_TEXT_SCOPE_SETTINGS)
					return false;
				return MenuTextPlanItemMatchesVisible(Item.m_Page, Item.m_Tab, CurrentPage, CurrentTab);
			};
			const size_t VisibleCount = (size_t)std::count_if(m_vSettingsMenuTextPrebuildPlan.begin(), m_vSettingsMenuTextPrebuildPlan.end(), IsVisibleItem);
			const bool AnyVisibleMissing = std::any_of(m_vSettingsMenuTextPrebuildPlan.begin(), m_vSettingsMenuTextPrebuildPlan.end(), [&](const SMenuTextPlanItem &Item) {
				if(!IsVisibleItem(Item))
					return false;
				if(!SettingsMenuTextPlanItemBuildable(Item))
					return false;
				const SMenuTextStyleKey StyleKey = SettingsMenuTextPlanStyleKey(Item);
				const std::string Key = MenuTextCacheKey(Item.m_Scope, Item.m_Page, Item.m_Tab, Item.m_Subtab, Item.m_TextId.c_str(), StyleKey);
				const auto It = m_MenuTextPool.find(Key);
				return It == m_MenuTextPool.end() || It->second.m_Generation != m_MenuTextPoolGeneration || !It->second.m_Element.Rect(0)->m_UITextContainer.Valid();
			});
			if(AnyVisibleMissing)
			{
				const auto VisibleEnd = std::partition(m_vSettingsMenuTextPrebuildPlan.begin(), m_vSettingsMenuTextPrebuildPlan.end(), IsVisibleItem);
				m_SettingsMenuTextVisiblePlanItemCount = VisibleCount;
				size_t FirstMissing = 0;
				while(FirstMissing < VisibleCount)
				{
					const SMenuTextPlanItem &Item = m_vSettingsMenuTextPrebuildPlan[FirstMissing];
					if(!SettingsMenuTextPlanItemBuildable(Item))
					{
						++FirstMissing;
						continue;
					}
					const SMenuTextStyleKey StyleKey = SettingsMenuTextPlanStyleKey(Item);
					const std::string Key = MenuTextCacheKey(Item.m_Scope, Item.m_Page, Item.m_Tab, Item.m_Subtab, Item.m_TextId.c_str(), StyleKey);
					const auto It = m_MenuTextPool.find(Key);
					if(It != m_MenuTextPool.end() && It->second.m_Generation == m_MenuTextPoolGeneration && It->second.m_Element.Rect(0)->m_UITextContainer.Valid())
					{
						++FirstMissing;
						continue;
					}
					break;
				}
				m_SettingsMenuTextPlanCursor = FirstMissing;
			}
			else
			{
				// 没有缺失项时不重排已完成计划：已走到末尾的游标不能被
				// 分区后的可见前缀重新拉回，否则一次切页会重复消费条目。
				m_SettingsMenuTextVisiblePlanItemCount = 0;
			}
			m_SettingsMenuTextVisiblePlanContext = SettingsTextPlanVisibleContext(IngameEscOperation);
			m_SettingsMenuTextVisiblePlanReady = true;
			if(m_SettingsMenuTextGlyphDemandVisibleContext != m_SettingsMenuTextVisiblePlanContext)
				BuildSettingsMenuTextGlyphDemand();
			return true;
		}

		const bool PreferQmClient = SettingsCanonicalPage(m_SettingsRuntimeMetadata.m_LastPage) == SETTINGS_QMCLIENT;
		const int LastTClientTab = qm_tclient_menu::ResolveTClientSettingsTab(m_SettingsRuntimeMetadata.m_LastTClientTab);
		const int LastQmClientTab = std::clamp(m_SettingsRuntimeMetadata.m_LastQmTab, 0, NUMBER_OF_QMCLIENT_SETTINGS_TABS - 1);
		static constexpr int s_aBaseSettingsPages[] = {
			SETTINGS_GENERAL,
			SETTINGS_TEE,
			SETTINGS_APPEARANCE,
			SETTINGS_CONTROLS,
			SETTINGS_GRAPHICS,
			SETTINGS_SOUND,
			SETTINGS_ASSETS,
			SETTINGS_DDNET,
			SETTINGS_SEARCH,
			SETTINGS_CONTRIBUTORS,
		};
		const std::array<SSettingsMenuTextPlanSubtabGroup, 4> aSubtabGroups = {{
			{SETTINGS_GRAPHICS, NUMBER_OF_GRAPHICS_TABS},
			{SETTINGS_APPEARANCE, NUMBER_OF_APPEARANCE_TABS},
			{SETTINGS_DDNET, NUMBER_OF_DDNET_TABS},
			{SETTINGS_CONTROLS, static_cast<int>(CMenusSettingsControls::ETab::NUM)},
		}};
		auto vUnits = QmSettingsTextPlanUnits(false, CurrentPage, CurrentTab,
			PreferQmClient, SETTINGS_TCLIENT, SETTINGS_QMCLIENT, LastTClientTab, LastQmClientTab,
			qm_tclient_cards::NUMBER_OF_TCLIENT_TABS, NUMBER_OF_QMCLIENT_SETTINGS_TABS, -1,
			SETTINGS_CONTRIBUTORS, CREDITS_SETTINGS_TAB_NUM, s_aBaseSettingsPages, aSubtabGroups,
			SETTINGS_TEE, NUMBER_OF_TEE_TABS, 2);

		m_vSettingsMenuTextPrebuildPlan.clear();
		m_SettingsMenuTextPlannedDescriptors.clear();
		m_SettingsMenuTextPlannedKeys.clear();
		m_SettingsMenuTextPlanGeneration = m_MenuTextPoolGeneration;
		m_SettingsMenuTextPlanCollectionGeneration = m_MenuTextPoolGeneration;
		m_SettingsMenuTextPlanCollectionOperation.swap(Operation);
		m_vSettingsMenuTextPlanCollectionUnits.swap(vUnits);
		m_SettingsMenuTextPlanMetadataDirty = false;
		m_SettingsMenuTextPoolMissingSample = -1;
		m_SettingsMenuTextPoolMissingSampleTime = 0;
		SettingsTextPlanProgress().RestartCollection(false);
		s_QmSettingsTextPlanCollectionTrace = {};
		s_QmStableMissingDescriptorsThisFrame = 0;
		m_SettingsMenuTextVisiblePlanItemCount = 0;
		m_SettingsMenuTextGlyphDemand.Clear();
		m_SettingsMenuTextGlyphDemandPrepared = false;
		m_SettingsMenuTextGlyphDemandGeneration = 0;
		m_SettingsMenuTextGlyphDemandVisibleContext.fill(-1);
		m_SettingsMenuTextGlyphBatchCursor = 0;
		m_SettingsMenuTextGlyphStaticPrewarm.Reset();

		return true;
	}
	catch(...)
	{
		m_SettingsMenuTextPlanCollectionDirty = true;
		m_SettingsMenuTextPlanCollectionComplete = false;
		return false;
	}
}

void CMenus::CollectSettingsMenuTextPlanUnit(const SSettingsMenuTextPlanCollectionUnit &Unit, CUIRect OuterScreen, CUIRect SettingsMainView, std::vector<SMenuTextPlanItem> &vItems)
{
	switch(Unit.m_Kind)
	{
	case MENU_TEXT_PLAN_UNIT_VISIBLE_SETTINGS:
		BuildVisibleSettingsMenuTextPlan(vItems, SettingsMainView);
		break;
	case MENU_TEXT_PLAN_UNIT_TCLIENT_TAB:
		BuildTClientSettingsMenuTextPlan(vItems, SettingsMainView, Unit.m_Tab);
		break;
	case MENU_TEXT_PLAN_UNIT_QMCLIENT_TAB:
		BuildQmClientSettingsMenuTextPlan(vItems, SettingsMainView, Unit.m_Tab);
		break;
	case MENU_TEXT_PLAN_UNIT_CONTRIBUTORS_TAB:
		BuildContributorsSettingsMenuTextPlan(vItems, SettingsMainView, Unit.m_Tab);
		break;
	case MENU_TEXT_PLAN_UNIT_BASE_PAGE:
	{
		const CSettingsTextPlanValueRestore SettingsPageRestore(g_Config.m_UiSettingsPage);
		const CSettingsTextPlanCollectionScope CollectionScope(m_MenuTextPlanCollecting, m_pMenuTextPlanCollection, m_MenuTextPlanPendingActive, m_MenuTextPlanPendingItem, vItems);
		g_Config.m_UiSettingsPage = Unit.m_Page;
		RunSettingsTextPlanMeasurement(Ui(), [&] { RenderSettings(SettingsMainView); });
		break;
	}
	case MENU_TEXT_PLAN_UNIT_BASE_PAGE_TAB:
	{
		const CSettingsTextPlanValueRestore SettingsPageRestore(g_Config.m_UiSettingsPage);
		const CSettingsTextPlanValueRestore GraphicsTabRestore(g_Config.m_QmGraphicsTab);
		const CSettingsTextPlanValueRestore DdnetTabRestore(g_Config.m_QmDdnetTab);
		const CSettingsTextPlanValueRestore AppearanceTabRestore(m_AppearanceSettingsTab);
		const CSettingsTextPlanValueRestore ControlsTabRestore(m_MenusSettingsControls.m_Tab);
		const CSettingsTextPlanCollectionScope CollectionScope(m_MenuTextPlanCollecting, m_pMenuTextPlanCollection, m_MenuTextPlanPendingActive, m_MenuTextPlanPendingItem, vItems);
		g_Config.m_UiSettingsPage = Unit.m_Page;
		if(Unit.m_Page == SETTINGS_GRAPHICS)
			g_Config.m_QmGraphicsTab = Unit.m_Tab;
		else if(Unit.m_Page == SETTINGS_APPEARANCE)
			m_AppearanceSettingsTab = Unit.m_Tab;
		else if(Unit.m_Page == SETTINGS_DDNET)
			g_Config.m_QmDdnetTab = Unit.m_Tab;
		else if(Unit.m_Page == SETTINGS_CONTROLS)
			m_MenusSettingsControls.m_Tab = static_cast<CMenusSettingsControls::ETab>(Unit.m_Tab);
		RunSettingsTextPlanMeasurement(Ui(), [&] { RenderSettings(SettingsMainView); });
		break;
	}
	case MENU_TEXT_PLAN_UNIT_TEE_COMBINATION:
	{
		const CSettingsTextPlanValueRestore SettingsPageRestore(g_Config.m_UiSettingsPage);
		const CSettingsTextPlanValueRestore TeeSubTabRestore(m_TeeSettingsSubTab);
		const CSettingsTextPlanValueRestore DummyRestore(m_Dummy);
		const CSettingsTextPlanCollectionScope CollectionScope(m_MenuTextPlanCollecting, m_pMenuTextPlanCollection, m_MenuTextPlanPendingActive, m_MenuTextPlanPendingItem, vItems);
		g_Config.m_UiSettingsPage = Unit.m_Page;
		m_TeeSettingsSubTab = std::clamp(Unit.m_Tab, 0, NUMBER_OF_TEE_TABS - 1);
		m_Dummy = Unit.m_Subtab != 0;
		RunSettingsTextPlanMeasurement(Ui(), [&] { RenderSettings(SettingsMainView); });
		break;
	}
	case MENU_TEXT_PLAN_UNIT_INGAME_ESC:
		BuildIngameMenuTextPlan(vItems, OuterScreen);
		break;
	}
}

bool CMenus::AdvanceSettingsMenuTextPlanCollection(int Budget, const char *pOperationOverride, int64_t Deadline)
{
	m_SettingsMenuTextLastCollectionStats = {};
	m_SettingsMenuTextLastCollectionStats.m_Budget = maximum(Budget, 0);
	if(Budget > 0 && Ui()->Screen() != nullptr)
	{
		const int CurrentScreenBucket = round_to_int(Ui()->Screen()->w);
		if(s_LastPlanCollectionScreenBucket >= 0 && s_LastPlanCollectionScreenBucket != CurrentScreenBucket)
			m_SettingsMenuTextPlanCollectionDirty = true;
		s_LastPlanCollectionScreenBucket = CurrentScreenBucket;
	}
	const bool Prepared = PrepareSettingsMenuTextPlanCollectionUnits(pOperationOverride);
	m_SettingsMenuTextLastCollectionStats.m_UnitsTotal = (int)m_vSettingsMenuTextPlanCollectionUnits.size();
	if(!Prepared || Budget <= 0 || Ui()->Screen() == nullptr)
	{
		m_SettingsMenuTextLastCollectionStats.m_UnitsDone = (int)m_SettingsMenuTextPlanCollectionCursor;
		m_SettingsMenuTextLastCollectionStats.m_Remaining = maximum(0, (int)m_vSettingsMenuTextPlanCollectionUnits.size() - (int)m_SettingsMenuTextPlanCollectionCursor);
		m_SettingsMenuTextLastCollectionStats.m_Complete = Prepared && m_SettingsMenuTextPlanCollectionComplete;
		m_SettingsMenuTextLastCollectionStats.m_Dirty = !Prepared || m_SettingsMenuTextPlanCollectionDirty;
		if(!Prepared)
			m_SettingsMenuTextLastCollectionStats.m_Remaining = maximum(1, m_SettingsMenuTextLastCollectionStats.m_Remaining);
		return Prepared && m_SettingsMenuTextPlanCollectionComplete;
	}

	const CUIRect OuterScreen = MenuTextOuterScreen();
	CUIRect SettingsMainView = MenuTextSettingsContentView(OuterScreen);
	int RemainingBudget = Budget;
	bool CollectionFailed = false;
	while(RemainingBudget > 0 && m_SettingsMenuTextPlanCollectionCursor < m_vSettingsMenuTextPlanCollectionUnits.size() && time_get_nanoseconds().count() < Deadline)
	{
		const SSettingsMenuTextPlanCollectionUnit Unit = m_vSettingsMenuTextPlanCollectionUnits[m_SettingsMenuTextPlanCollectionCursor];
		const int64_t UnitStart = time_get_nanoseconds().count();
		double CollectMs = 0.0;
		const bool Committed = TryCollectSettingsTextPlan(m_vSettingsMenuTextPrebuildPlan, m_SettingsMenuTextPlannedDescriptors, m_SettingsMenuTextPlannedKeys, [&](std::vector<SMenuTextPlanItem> &vItems) {
			const int64_t CollectStart = time_get_nanoseconds().count();
			const CScopedExpandedSettingsCards ExpandedCards(Unit.m_Kind != MENU_TEXT_PLAN_UNIT_INGAME_ESC);
			CollectSettingsMenuTextPlanUnit(Unit, OuterScreen, SettingsMainView, vItems);
			if(Unit.m_Kind == MENU_TEXT_PLAN_UNIT_CONTRIBUTORS_TAB)
			{
				for(SMenuTextPlanItem &Item : vItems)
					if(Item.m_Scope == MENU_TEXT_SCOPE_SETTINGS && Item.m_Page == Unit.m_Page && Item.m_Tab < 0)
						Item.m_Tab = Unit.m_Tab;
			}
			CollectMs = (double)(time_get_nanoseconds().count() - CollectStart) / 1000000.0; }, [&](const SMenuTextPlanItem &Item) -> std::optional<std::pair<std::string, std::string>> {
				if(!SettingsMenuTextPlanItemBuildable(Item))
					return std::nullopt;
				const SMenuTextStyleKey StyleKey = SettingsMenuTextPlanStyleKey(Item);
				return std::make_pair(MenuTextDescriptorKey(Item.m_Scope, Item.m_Page, Item.m_Tab, Item.m_Subtab, Item.m_TextId.c_str()), MenuTextCacheKey(Item.m_Scope, Item.m_Page, Item.m_Tab, Item.m_Subtab, Item.m_TextId.c_str(), StyleKey)); });
		const int64_t UnitEnd = time_get_nanoseconds().count();
		const double UnitMs = (double)(UnitEnd - UnitStart) / 1000000.0;
		s_QmSettingsTextPlanCollectionTrace.m_WorkNs += std::max<int64_t>(0, UnitEnd - UnitStart);
		++s_QmSettingsTextPlanCollectionTrace.m_Units;
		const double UnitsPerSecond = s_QmSettingsTextPlanCollectionTrace.m_WorkNs > 0 ?
						      (double)s_QmSettingsTextPlanCollectionTrace.m_Units * 1000000000.0 / (double)s_QmSettingsTextPlanCollectionTrace.m_WorkNs :
						      0.0;
		if(PerfDebugEnabled())
		{
			float UnitX0 = 0, UnitY0 = 0, UnitX1 = 0, UnitY1 = 0;
			Graphics()->GetScreen(&UnitX0, &UnitY0, &UnitX1, &UnitY1);
			char aPayload[448];
			str_format(aPayload, sizeof(aPayload),
				"event=settings_text_plan_unit kind=%d page=%d tab=%d subtab=%d duration_ms=%.3f collect_ms=%.3f commit_ms=%.3f committed=%d budget=%d units_per_sec=%.3f screen=%.0fx%.0f graphics=%dx%d",
				(int)Unit.m_Kind, Unit.m_Page, Unit.m_Tab, Unit.m_Subtab, UnitMs, CollectMs, maximum(0.0, UnitMs - CollectMs), Committed ? 1 : 0, Budget, UnitsPerSecond,
				UnitX1 - UnitX0, UnitY1 - UnitY0, Graphics()->ScreenWidth(), Graphics()->ScreenHeight());
			QmPerfLogPayload("perf/settings-text", aPayload, Client(), "settings");
		}
		if(!Committed)
		{
			CollectionFailed = true;
			break;
		}
		const auto Kind = Unit.m_Kind;
		const ESettingsMenuTextPlanCollectionUnitKind FirstKind = m_vSettingsMenuTextPlanCollectionUnits.empty() ?
										  MENU_TEXT_PLAN_UNIT_VISIBLE_SETTINGS :
										  m_vSettingsMenuTextPlanCollectionUnits.front().m_Kind;
		if(QmSettingsTextPlanUnitProvidesVisibleContext(Kind, FirstKind))
		{
			m_SettingsMenuTextVisiblePlanContext = SettingsTextPlanVisibleContext(Kind == MENU_TEXT_PLAN_UNIT_INGAME_ESC);
			m_SettingsMenuTextVisiblePlanReady = true;
			m_SettingsMenuTextVisiblePlanItemCount = m_vSettingsMenuTextPrebuildPlan.size();
		}
		++m_SettingsMenuTextPlanCollectionCursor;
		--RemainingBudget;
	}
	m_SettingsMenuTextPlanCollectionComplete = m_SettingsMenuTextPlanCollectionCursor >= m_vSettingsMenuTextPlanCollectionUnits.size();
	m_SettingsMenuTextLastCollectionStats.m_UnitsDone = (int)m_SettingsMenuTextPlanCollectionCursor;
	m_SettingsMenuTextLastCollectionStats.m_Remaining = maximum(0, (int)m_vSettingsMenuTextPlanCollectionUnits.size() - (int)m_SettingsMenuTextPlanCollectionCursor);
	m_SettingsMenuTextLastCollectionStats.m_Complete = m_SettingsMenuTextPlanCollectionComplete;
	m_SettingsMenuTextLastCollectionStats.m_Dirty = CollectionFailed || m_SettingsMenuTextPlanCollectionDirty;
	if(m_SettingsMenuTextPlanCollectionComplete && !m_SettingsMenuTextPlanCollectionDirty &&
		(!m_SettingsMenuTextGlyphDemandPrepared ||
			m_SettingsMenuTextGlyphDemandGeneration != m_SettingsMenuTextPlanCollectionGeneration ||
			m_SettingsMenuTextGlyphDemandVisibleContext != m_SettingsMenuTextVisiblePlanContext))
		BuildSettingsMenuTextGlyphDemand();
	return m_SettingsMenuTextPlanCollectionComplete;
}

void CMenus::BuildSettingsMenuTextGlyphDemand()
{
	if(Ui()->Screen() == nullptr || Graphics() == nullptr)
		return;
	const float MenuHeight = Ui()->Screen()->h;
	const int GraphicsHeight = Graphics()->ScreenHeight();
	const bool Ingame = m_SettingsMenuTextVisiblePlanContext[0] == 1;
	CUIRect VisibleViewport{};
	bool HasViewport = false;
	if(Ui()->Screen() != nullptr)
	{
		const CUIRect OuterScreen = MenuTextOuterScreen();
		VisibleViewport = Ingame ? OuterScreen : MenuTextSettingsContentView(OuterScreen);
		HasViewport = VisibleViewport.w > 0.0f && VisibleViewport.h > 0.0f;
	}
	const size_t VisiblePlanItems = std::min(m_SettingsMenuTextVisiblePlanItemCount, m_vSettingsMenuTextPrebuildPlan.size());
	std::vector<SSettingsTextPlanGlyphDemandInput> vInputs;
	try
	{
		vInputs.reserve(m_vSettingsMenuTextPrebuildPlan.size() + qm_search_header::NUM_SPLASHES + qm_search_header::NUM_SEARCH_PLACEHOLDERS);
		for(size_t Index = 0; Index < m_vSettingsMenuTextPrebuildPlan.size(); ++Index)
		{
			const SMenuTextPlanItem &Item = m_vSettingsMenuTextPrebuildPlan[Index];
			if(!SettingsMenuTextPlanItemBuildable(Item))
				continue;
			const auto PixelSize = SettingsGlyphPixelSize(Item.m_FontSize, MenuHeight, (float)GraphicsHeight);
			if(!PixelSize)
				continue;
			bool Visible = Index < VisiblePlanItems && Item.m_Scope == (EMenuTextScope)m_SettingsMenuTextVisiblePlanContext[0];
			if(!Visible)
			{
				if(Ingame)
					Visible = Item.m_Scope == MENU_TEXT_SCOPE_INGAME;
				else
					Visible = Item.m_Scope == MENU_TEXT_SCOPE_SETTINGS &&
						  MenuTextPlanItemMatchesVisible(Item.m_Page, Item.m_Tab, m_SettingsMenuTextVisiblePlanContext[1], m_SettingsMenuTextVisiblePlanContext[2]);
			}
			uint8_t Priority = 2;
			if(Visible)
			{
				const bool FirstScreen = HasViewport &&
							 Item.m_Rect.y < VisibleViewport.y + VisibleViewport.h &&
							 Item.m_Rect.y + Item.m_Rect.h > VisibleViewport.y;
				Priority = FirstScreen ? 0 : 1;
			}
			vInputs.push_back({Item.m_Text.c_str(), *PixelSize, Priority});
		}
		if(!Ingame && VisibleViewport.w > 0.0f && m_SettingsMenuTextVisiblePlanContext[1] == SETTINGS_SEARCH)
		{
			const SSettingsContentMetrics Metrics = ResolveSettingsContentMetrics(VisibleViewport.w);
			const uint8_t Priority = 0;
			const auto SplashPixelSize = SettingsGlyphPixelSize(14.0f * Metrics.m_UiScale, MenuHeight, (float)GraphicsHeight);
			const auto PlaceholderPixelSize = SettingsGlyphPixelSize(Metrics.m_BodySize * 1.2f, MenuHeight, (float)GraphicsHeight);
			qm_search_header::ForEachGlyphPrewarmText(
				[&vInputs](const char *pText, int PixelSize, uint8_t TextPriority) {
					vInputs.push_back({pText, PixelSize, TextPriority});
				},
				SplashPixelSize.value_or(0), PlaceholderPixelSize.value_or(0), Priority);
		}
	}
	catch(...)
	{
		m_SettingsMenuTextGlyphDemandPrepared = false;
		return;
	}

	const std::span<const SSettingsTextPlanGlyphDemandInput> Inputs(vInputs.data(), vInputs.size());
	if(!m_SettingsMenuTextGlyphDemand.Build(Inputs, QM_SETTINGS_GLYPH_DEMAND_BATCH_GLYPHS))
	{
		m_SettingsMenuTextGlyphDemandPrepared = false;
		return;
	}
	m_SettingsMenuTextGlyphDemandPrepared = true;
	m_SettingsMenuTextGlyphDemandGeneration = m_SettingsMenuTextPlanCollectionGeneration;
	m_SettingsMenuTextGlyphDemandVisibleContext = m_SettingsMenuTextVisiblePlanContext;
	m_SettingsMenuTextGlyphBatchCursor = 0;
	m_SettingsMenuTextGlyphStaticPrewarm.Reset();
	if(PerfDebugEnabled())
	{
		std::unordered_map<int, int> InputsBySize;
		for(const auto &Input : vInputs)
			++InputsBySize[Input.m_PixelSize];
		std::vector<std::pair<int, int>> vSizes(InputsBySize.begin(), InputsBySize.end());
		std::sort(vSizes.begin(), vSizes.end(), [](const auto &Left, const auto &Right) { return Left.second > Right.second; });
		char aSizes[160] = "";
		for(size_t i = 0; i < vSizes.size() && i < 8; ++i)
		{
			char aEntry[24];
			str_format(aEntry, sizeof(aEntry), "%s%d:%d", i == 0 ? "" : ",", vSizes[i].first, vSizes[i].second);
			str_append(aSizes, aEntry, sizeof(aSizes));
		}
		char aPayload[768];
		str_format(aPayload, sizeof(aPayload),
			"event=settings_text_glyph_demand inputs=%zu demands=%" PRIu64 " distinct=%zu batches=%zu visible_items=%zu page=%d tab=%d input_sizes=%s",
			vInputs.size(), m_SettingsMenuTextGlyphDemand.TotalGlyphDemands(), m_SettingsMenuTextGlyphDemand.DistinctGlyphs(),
			m_SettingsMenuTextGlyphDemand.PrewarmBatches().size(), VisiblePlanItems,
			m_SettingsMenuTextVisiblePlanContext[1], m_SettingsMenuTextVisiblePlanContext[2], aSizes);
		QmPerfLogPayload("perf/settings-text", aPayload, Client(), "settings");
	}
}

void CMenus::BuildVisibleSettingsMenuTextPlan(std::vector<SMenuTextPlanItem> &vItems, CUIRect MainView)
{
	const int Page = SettingsCanonicalPage(g_Config.m_UiSettingsPage);
	if(Page == SETTINGS_TCLIENT)
	{
		BuildTClientSettingsMenuTextPlan(vItems, MainView, m_TClientSettingsTab);
		return;
	}
	if(Page == SETTINGS_QMCLIENT)
	{
		BuildQmClientSettingsMenuTextPlan(vItems, MainView, m_QmClientSettingsTab);
		return;
	}

	const CSettingsTextPlanValueRestore SettingsPageRestore(g_Config.m_UiSettingsPage);
	const CSettingsTextPlanValueRestore ControlsTabRestore(m_MenusSettingsControls.m_Tab);
	const CSettingsTextPlanValueRestore TeeSubTabRestore(m_TeeSettingsSubTab);
	const CSettingsTextPlanCollectionScope CollectionScope(m_MenuTextPlanCollecting, m_pMenuTextPlanCollection, m_MenuTextPlanPendingActive, m_MenuTextPlanPendingItem, vItems);
	RunSettingsTextPlanMeasurement(Ui(), [&] { RenderSettings(MainView); });
}

int CMenus::CountMissingSettingsMenuTextPlanItems() const
{
	if(m_SettingsMenuTextPlanCollectionDirty || !m_SettingsMenuTextPlanCollectionComplete)
		return SettingsTextPlanPendingUnitCount(m_vSettingsMenuTextPlanCollectionUnits.size(), m_SettingsMenuTextPlanCollectionCursor, m_SettingsMenuTextPlanCollectionDirty);
	return maximum(0, (int)m_vSettingsMenuTextPrebuildPlan.size() - (int)m_SettingsMenuTextPlanCursor);
}

int CMenus::CountMissingSettingsMenuTextPoolItems()
{
	if(m_SettingsMenuTextPlanCollectionDirty || !m_SettingsMenuTextPlanCollectionComplete)
		return -1;
	int Missing = 0;
	for(const SMenuTextPlanItem &Item : m_vSettingsMenuTextPrebuildPlan)
	{
		if(!SettingsMenuTextPlanItemBuildable(Item))
			continue;
		const SMenuTextStyleKey StyleKey = SettingsMenuTextPlanStyleKey(Item);
		char aKey[MENU_TEXT_CACHE_KEY_SIZE];
		FormatMenuTextCacheKey(aKey, sizeof(aKey), Item.m_Scope, Item.m_Page, Item.m_Tab, Item.m_Subtab, Item.m_TextId.c_str(), StyleKey);
		const auto It = m_MenuTextPool.find(std::string_view(aKey));
		if(It == m_MenuTextPool.end() || It->second.m_Generation != m_MenuTextPoolGeneration ||
			!It->second.m_Element.Rect(0)->m_UITextContainer.Valid())
			++Missing;
	}
	return Missing;
}

int CMenus::CountMissingVisibleSettingsMenuTextPoolItems()
{
	if(m_SettingsMenuTextPlanCollectionDirty || !m_SettingsMenuTextPlanCollectionComplete ||
		!m_SettingsMenuTextVisiblePlanReady)
		return -1;
	const bool Ingame = m_SettingsMenuTextVisiblePlanContext[0] == 1;
	int Missing = 0;
	std::unordered_set<std::string> SeenKeys;
	for(const SMenuTextPlanItem &Item : m_vSettingsMenuTextPrebuildPlan)
	{
		if(!SettingsMenuTextPlanItemBuildable(Item))
			continue;
		if(Ingame)
		{
			if(Item.m_Scope != MENU_TEXT_SCOPE_INGAME)
				continue;
		}
		else
		{
			if(Item.m_Scope != MENU_TEXT_SCOPE_SETTINGS ||
				!MenuTextPlanItemMatchesVisible(Item.m_Page, Item.m_Tab, m_SettingsMenuTextVisiblePlanContext[1], m_SettingsMenuTextVisiblePlanContext[2]))
				continue;
		}
		const SMenuTextStyleKey StyleKey = SettingsMenuTextPlanStyleKey(Item);
		const std::string Key = MenuTextCacheKey(Item.m_Scope, Item.m_Page, Item.m_Tab, Item.m_Subtab, Item.m_TextId.c_str(), StyleKey);
		if(!SeenKeys.insert(Key).second)
			continue;
		const auto It = m_MenuTextPool.find(std::string_view(Key));
		if(It == m_MenuTextPool.end() || It->second.m_Generation != m_MenuTextPoolGeneration ||
			!It->second.m_Element.Rect(0)->m_UITextContainer.Valid())
			++Missing;
	}
	return Missing;
}

void CMenus::LogSettingsStartupVisibleGaps()
{
	if(!PerfDebugEnabled() || !m_SettingsMenuTextVisiblePlanReady)
		return;
	const bool Ingame = m_SettingsMenuTextVisiblePlanContext[0] == 1;
	int Logged = 0;
	for(const SMenuTextPlanItem &Item : m_vSettingsMenuTextPrebuildPlan)
	{
		if(Logged >= 8 || !SettingsMenuTextPlanItemBuildable(Item))
			continue;
		if(Ingame)
		{
			if(Item.m_Scope != MENU_TEXT_SCOPE_INGAME)
				continue;
		}
		else if(Item.m_Scope != MENU_TEXT_SCOPE_SETTINGS ||
			!MenuTextPlanItemMatchesVisible(Item.m_Page, Item.m_Tab, m_SettingsMenuTextVisiblePlanContext[1], m_SettingsMenuTextVisiblePlanContext[2]))
			continue;
		const SMenuTextStyleKey StyleKey = SettingsMenuTextPlanStyleKey(Item);
		char aKey[MENU_TEXT_CACHE_KEY_SIZE];
		FormatMenuTextCacheKey(aKey, sizeof(aKey), Item.m_Scope, Item.m_Page, Item.m_Tab, Item.m_Subtab, Item.m_TextId.c_str(), StyleKey);
		const auto It = m_MenuTextPool.find(std::string_view(aKey));
		if(It != m_MenuTextPool.end() && It->second.m_Generation == m_MenuTextPoolGeneration &&
			It->second.m_Element.Rect(0)->m_UITextContainer.Valid())
			continue;
		char aPayload[1024];
		str_format(aPayload, sizeof(aPayload),
			"event=settings_text_startup_gap page=%d tab=%d subtab=%d text_id=%s text=%s key=%s rect=%.1f:%.1f:%.1f:%.1f pool=%d",
			Item.m_Page, Item.m_Tab, Item.m_Subtab, Item.m_TextId.c_str(), Item.m_Text.c_str(), aKey,
			Item.m_Rect.x, Item.m_Rect.y, Item.m_Rect.w, Item.m_Rect.h, It != m_MenuTextPool.end() ? 1 : 0);
		QmPerfLogPayload("perf/settings-text", aPayload, Client(), "settings");
		++Logged;
	}
}

int CMenus::SampleMissingSettingsMenuTextPoolItems(bool Force)
{
	const int64_t Now = time_get_nanoseconds().count();
	constexpr int64_t SAMPLE_INTERVAL_NS = 1000 * 1000 * 1000LL;
	if(!Force && m_SettingsMenuTextPoolMissingSampleTime != 0 &&
		Now >= m_SettingsMenuTextPoolMissingSampleTime &&
		Now - m_SettingsMenuTextPoolMissingSampleTime < SAMPLE_INTERVAL_NS)
		return m_SettingsMenuTextPoolMissingSample;
	m_SettingsMenuTextPoolMissingSample = CountMissingSettingsMenuTextPoolItems();
	m_SettingsMenuTextPoolMissingSampleTime = Now;
	return m_SettingsMenuTextPoolMissingSample;
}

uint64_t CMenus::SettingsMenuTextPlanLayoutSignature() const
{
	if(Ui()->Screen() == nullptr)
		return 0;
	const int HiDpiScaleMilli = Graphics() != nullptr ? round_to_int(Graphics()->ScreenHiDPIScale() * 1000.0f) : 1000;
	return QmSettingsTextPlanLayoutSignature(
		round_to_int(Ui()->Screen()->w),
		round_to_int(Ui()->Screen()->h),
		g_Config.m_QmUiScale,
		HiDpiScaleMilli);
}

bool CMenus::SettingsMenuTextPrebuildReady(const char *pOperationOverride)
{
	const char *pOperation = MenuTextPlanOperation(pOperationOverride != nullptr ? pOperationOverride : SettingsPerfActiveOperation());
	// 游标走到末尾不代表容器都在池里：预建失败、图集失效或池淘汰都会留下
	// 真实缺口。ready 必须同时确认池缺失为 0，否则空闲预热会永久停住。
	const int PoolMissing = SampleMissingSettingsMenuTextPoolItems(false);
	return Ui()->Screen() != nullptr &&
	       s_LastPlanCollectionScreenBucket == round_to_int(Ui()->Screen()->w) &&
	       m_SettingsMenuTextPlanLayoutSignature == SettingsMenuTextPlanLayoutSignature() &&
	       !m_SettingsMenuTextPlanCollectionDirty && !m_SettingsMenuTextPlanMetadataDirty &&
	       m_SettingsMenuTextPlanCollectionGeneration == m_MenuTextPoolGeneration &&
	       m_SettingsMenuTextPlanGeneration == m_MenuTextPoolGeneration &&
	       m_SettingsMenuTextPlanCollectionOperation == pOperation &&
	       m_SettingsMenuTextPlanCollectionComplete &&
	       m_SettingsMenuTextPlanCursor >= m_vSettingsMenuTextPrebuildPlan.size() &&
	       m_SettingsMenuTextGlyphDemandPrepared &&
	       (m_SettingsMenuTextGlyphDemand.PrewarmBatches().empty() || m_SettingsMenuTextGlyphBatchCursor >= m_SettingsMenuTextGlyphDemand.PrewarmBatches().size()) &&
	       m_MenuTextPoolGlyphAtlasRevision == TextRender()->GlyphAtlasRevision() &&
	       PoolMissing == 0;
}

void CMenus::PrebuildSettingsMenuTextPool(int Budget, const char *pScopeOverride, const char *pOperationOverride)
{
	// 完成后停止空调度和明细格式化；语言、缩放、页面和代际失效仍会重新预建。
	if(SettingsMenuTextPrebuildReady(pOperationOverride))
		return;
	PrebuildSettingsTextPoolForLoading(Budget, pOperationOverride);
	SampleMissingSettingsMenuTextPoolItems(false);
	const int Built = m_SettingsMenuTextLastPrebuildStats.m_Built;
	const int Reused = m_SettingsMenuTextLastPrebuildStats.m_Reused;
	const int RemainingMissing = m_SettingsMenuTextLastPrebuildStats.m_Remaining;
	const int PoolMissing = m_SettingsMenuTextLastPrebuildStats.m_PoolMissing;
	const int CursorRemaining = m_SettingsMenuTextLastPrebuildStats.m_CursorRemaining;
	const int CollectionRemaining = m_SettingsMenuTextLastPrebuildStats.m_CollectionRemaining;
	const int GrantedTokens = m_SettingsMenuTextLastPrebuildStats.m_GrantedTokens;
	const char *pSkipReason = m_SettingsMenuTextLastPrebuildStats.m_pSkipReason != nullptr ? m_SettingsMenuTextLastPrebuildStats.m_pSkipReason : "unknown";
	const size_t Cursor = m_SettingsMenuTextPlanCursor;
	(void)Cursor;
	const char *pActiveOperation = SettingsPerfActiveOperation();
	const char *pOperation = pOperationOverride != nullptr ? pOperationOverride : pActiveOperation;
	const char *pPhase = "before_target";
	const char *pTargetScope = "target_settings";
	const char *pScope = pScopeOverride != nullptr ? pScopeOverride : (pActiveOperation[0] != '\0' && str_comp(pActiveOperation, "none") != 0 ? pTargetScope : "settings");
	// 预建在 loading/空闲帧可能每帧调用；明细日志每秒最多一条，持续成本看
	// text_prewarm_window 的 1 秒汇总。
	static int64_t s_QmLastSettingsTextLog = 0;
	const int64_t Now = time_get();
	if(PerfDebugEnabled() && (s_QmLastSettingsTextLog == 0 || Now - s_QmLastSettingsTextLog >= time_freq()))
	{
		s_QmLastSettingsTextLog = Now;
		float ScreenX0 = 0, ScreenY0 = 0, ScreenX1 = 0, ScreenY1 = 0;
		Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
		int LanguagePlanItems = 0;
		for(const SMenuTextPlanItem &Item : m_vSettingsMenuTextPrebuildPlan)
			if(Item.m_Page == SETTINGS_LANGUAGE)
				++LanguagePlanItems;
		char aPayload[1152];
		// Keep the emitted contract searchable: phase=before_target scope=target_settings.
		str_format(aPayload, sizeof(aPayload), "event=settings_text_prebuild built=%d reused=%d remaining=%d pool_missing=%d plan_cursor_remaining=%d collection_remaining=%d budget=%d granted_tokens=%d skip_reason=%s glyph_demand=%" PRIu64 " glyph_distinct=%zu glyph_batches=%zu glyph_batch_cursor=%zu phase=%s scope=%s operation=%s screen=%.0fx%.0f graphics=%dx%d language_plan_items=%d languages=%zu",
			Built, Reused, RemainingMissing, PoolMissing, CursorRemaining, CollectionRemaining, Budget, GrantedTokens, pSkipReason,
			m_SettingsMenuTextGlyphDemand.TotalGlyphDemands(), m_SettingsMenuTextGlyphDemand.DistinctGlyphs(),
			m_SettingsMenuTextGlyphDemand.PrewarmBatches().size(), m_SettingsMenuTextGlyphBatchCursor, pPhase, pScope, pOperation,
			ScreenX1 - ScreenX0, ScreenY1 - ScreenY0, Graphics()->ScreenWidth(), Graphics()->ScreenHeight(),
			LanguagePlanItems, g_Localization.Languages().size());
		QmPerfLogPayload("perf/settings-text", aPayload, Client(), CurrentQmUiPerfPage() != nullptr ? CurrentQmUiPerfPage() : "settings");
		const double UnitsPerSecond = s_QmSettingsTextPlanCollectionTrace.m_WorkNs > 0 ?
						      (double)s_QmSettingsTextPlanCollectionTrace.m_Units * 1000000000.0 / (double)s_QmSettingsTextPlanCollectionTrace.m_WorkNs :
						      0.0;
		str_format(aPayload, sizeof(aPayload), "event=settings_text_plan_collection units_done=%d units_total=%d remaining=%d budget=%d complete=%d dirty=%d units_per_sec=%.3f work_ms=%.3f collected_items=%zu descriptors=%zu missing_descriptors_total=%" PRIu64 " phase=%s scope=%s operation=%s",
			m_SettingsMenuTextLastCollectionStats.m_UnitsDone, m_SettingsMenuTextLastCollectionStats.m_UnitsTotal, m_SettingsMenuTextLastCollectionStats.m_Remaining, m_SettingsMenuTextLastCollectionStats.m_Budget,
			m_SettingsMenuTextLastCollectionStats.m_Complete ? 1 : 0, m_SettingsMenuTextLastCollectionStats.m_Dirty ? 1 : 0,
			UnitsPerSecond, (double)s_QmSettingsTextPlanCollectionTrace.m_WorkNs / 1000000.0,
			m_vSettingsMenuTextPrebuildPlan.size(), m_SettingsMenuTextPlannedDescriptors.size(),
			s_QmSettingsTextPlanCollectionTrace.m_MissingDescriptors, pPhase, pScope, pOperation);
		QmPerfLogPayload("perf/settings-text", aPayload, Client(), CurrentQmUiPerfPage() != nullptr ? CurrentQmUiPerfPage() : "settings");
	}
}

int CMenus::PrebuildSettingsTextPoolDuringStartup(int Budget)
{
	struct SScopedStartupPrewarm
	{
		bool &m_Startup;
		bool &m_Blocking;
		const bool m_Previous;
		const bool m_PreviousBlocking;
		SScopedStartupPrewarm(bool &Startup, bool &Blocking) :
			m_Startup(Startup), m_Blocking(Blocking), m_Previous(Startup), m_PreviousBlocking(Blocking)
		{
			m_Startup = true;
			m_Blocking = true;
		}
		~SScopedStartupPrewarm()
		{
			m_Startup = m_Previous;
			m_Blocking = m_PreviousBlocking;
		}
	};
	const SScopedStartupPrewarm StartupPrewarm(m_MenuTextStartupPrewarm, m_MenuTextBlockingPrewarm);
	PrebuildSettingsMenuTextPool(Budget, "target_settings", "startup_text_prewarm");
	return m_SettingsMenuTextLastPrebuildStats.m_Built;
}

void CMenus::PrebuildVisibleSettingsMenuTextPool(int Budget)
{
	if(Budget <= 0 || !m_SettingsMenuTextVisiblePlanReady || !IsSettingsPageActive() ||
		Ui()->RenderOnly() || Ui()->BackgroundRender() ||
		Ui()->Screen() == nullptr || m_SettingsMenuTextPlanCollectionDirty ||
		!m_SettingsMenuTextPlanCollectionComplete ||
		m_SettingsMenuTextPlanGeneration != m_MenuTextPoolGeneration)
		return;
	if(m_SettingsMenuTextVisiblePlanContext[0] == 1)
		return;

	// 预建不是玩家看到的可见趟：即使调用点已经打开了可见守卫（绘制入口前
	// 补建首屏容器），也不能把这里的命中/候选算进覆盖率与首屏就绪指标。
	const CScopedMenuTextCoverageSuppression CoverageSuppression(this);
	SyncMenuTextPoolIdentity(Ui()->PopupSourceFrame());
	const int MissingBefore = CountMissingVisibleSettingsMenuTextPoolItems();
	const int VisiblePage = m_SettingsMenuTextVisiblePlanContext[1];
	const int VisibleTab = m_SettingsMenuTextVisiblePlanContext[2];
	const CScopedMenuTextPoolPrebuild PoolPrebuildScope(this);
	std::vector<const SMenuTextPlanItem *> vMissing;
	vMissing.reserve(m_vSettingsMenuTextPrebuildPlan.size());
	const CUIRect *pScreen = Ui()->Screen();
	int OffscreenItems = 0;
	int SamePageItems = 0;
	int OtherPageItems = 0;
	std::unordered_set<std::string> SeenKeys;
	SeenKeys.reserve(m_vSettingsMenuTextPrebuildPlan.size());
	for(const SMenuTextPlanItem &Item : m_vSettingsMenuTextPrebuildPlan)
	{
		if(Item.m_Scope != MENU_TEXT_SCOPE_SETTINGS ||
			!MenuTextPlanItemMatchesVisible(Item.m_Page, Item.m_Tab, VisiblePage, VisibleTab) ||
			!SettingsMenuTextPlanItemBuildable(Item))
			continue;
		// 只补真正落在视口内的行；滚动区外/负坐标条目不应抢首屏预算。
		if(pScreen != nullptr &&
			(Item.m_Rect.y + Item.m_Rect.h <= 0.0f || Item.m_Rect.y >= pScreen->h))
		{
			++OffscreenItems;
			continue;
		}
		const SMenuTextStyleKey StyleKey = SettingsMenuTextPlanStyleKey(Item);
		const std::string Key = MenuTextCacheKey(Item.m_Scope, Item.m_Page, Item.m_Tab, Item.m_Subtab, Item.m_TextId.c_str(), StyleKey);
		const auto It = m_MenuTextPool.find(Key);
		if(It != m_MenuTextPool.end() && It->second.m_Generation == m_MenuTextPoolGeneration &&
			It->second.m_Element.Rect(0)->m_UITextContainer.Valid())
			continue;
		// 同一 key 在计划里会重复出现（同一个标题在多处布局复用）。重复项
		// 建一次就够；按条目计数会把预算花在同一容器上，真正的首屏条目反而
		// 被挤到预算之外。
		if(!SeenKeys.insert(Key).second)
			continue;
		if(Item.m_Page == VisiblePage)
			++SamePageItems;
		else
			++OtherPageItems;
		vMissing.push_back(&Item);
	}
	// 当前页优先，其次才是共享同一文本缓存的异页条目（例如常规页语言卡片里
	// 复用语言页 key 的行）。异页条目的矩形来自各自的页面布局，按屏幕 y 排序
	// 会和当前页行交错，预算不够时把真正首屏的行挤到后面。
	std::stable_sort(vMissing.begin(), vMissing.end(), [VisiblePage](const SMenuTextPlanItem *pLeft, const SMenuTextPlanItem *pRight) {
		const bool LeftSamePage = pLeft->m_Page == VisiblePage;
		const bool RightSamePage = pRight->m_Page == VisiblePage;
		if(LeftSamePage != RightSamePage)
			return LeftSamePage;
		if(pLeft->m_Rect.y != pRight->m_Rect.y)
			return pLeft->m_Rect.y < pRight->m_Rect.y;
		return pLeft->m_Rect.x < pRight->m_Rect.x;
	});
	int Remaining = Budget;
	int Built = 0;
	int Failed = 0;
	std::string FirstFailedKeys;
	std::string FirstBuiltKeys;
	for(const SMenuTextPlanItem *pItem : vMissing)
	{
		if(Remaining <= 0)
			break;
		if(PrebuildSettingsTextPlanItem(*pItem, Remaining))
		{
			++Built;
			if(PerfDebugEnabled() && Built <= 6)
			{
				if(!FirstBuiltKeys.empty())
					FirstBuiltKeys += ",";
				FirstBuiltKeys += pItem->m_TextId;
			}
		}
		else
		{
			++Failed;
			if(PerfDebugEnabled() && Failed <= 4)
			{
				if(!FirstFailedKeys.empty())
					FirstFailedKeys += ",";
				FirstFailedKeys += pItem->m_TextId;
			}
		}
	}
	if(PerfDebugEnabled())
	{
		char aPayload[768];
		str_format(aPayload, sizeof(aPayload), "event=settings_text_visible_prebuild missing_before=%d built=%d failed=%d budget=%d remaining=%d same_page=%d other_page=%d offscreen=%d page=%d tab=%d built_ids=%.220s failed_ids=%.200s",
			MissingBefore, Built, Failed, Budget, Remaining, SamePageItems, OtherPageItems, OffscreenItems, VisiblePage, VisibleTab, FirstBuiltKeys.c_str(), FirstFailedKeys.c_str());
		QmPerfLogPayload("perf/settings-text", aPayload, Client(), "settings");
	}
}

void CMenus::PrebuildIngameEscTextPoolBeforeOpen(int Budget)
{
	if(Budget <= 0)
		return;
	SSettingsAdaptiveBudgetInput Input;
	Input.m_FrameId = GameClient()->PerfFrameOrOne();
	str_copy(Input.m_aOperation, SettingsPerfActiveOperation(), sizeof(Input.m_aOperation));
	str_copy(Input.m_aPage, "settings", sizeof(Input.m_aPage));
	str_copy(Input.m_aTab, "ingame_esc", sizeof(Input.m_aTab));
	str_copy(Input.m_aContext, SettingsPerfContextName(), sizeof(Input.m_aContext));
	const SQmPerformanceMetrics &Performance = GameClient()->m_QmMonitoring.Snapshot().m_Performance;
	Input.m_FrameMsAverage = MenuTextCpuMsAverage(Client(), Performance);
	Input.m_FrameMsP95 = MenuTextCpuMsP95(Client(), Performance);
	Input.m_TargetFrameMs = MenuTextTargetFrameMs(Graphics());
	Input.m_BackgroundBacklog = maximum(Budget, 0) + CountMissingSettingsMenuTextPlanItems();
	Input.m_WindowActive = true;
	const SSettingsAdaptiveBudgetOutput AdaptiveBudget = BeginSettingsUiFrameScheduler(EFrameSchedulerConsumer::SettingsText, "stable_text_ingame_esc", Input);
	PrebuildSettingsMenuTextPool(minimum(Budget, maximum(1, AdaptiveBudget.m_TextPrebuildTokens)), "target_settings", "ingame_esc_open");
}

int CMenus::PrebuildSettingsTextPoolForLoading(int Budget, const char *pOperationOverride)
{
	m_SettingsMenuTextLastPrebuildStats = {};
	m_SettingsMenuTextLastPrebuildStats.m_Budget = maximum(Budget, 0);
	m_SettingsMenuTextLastPrebuildStats.m_CursorRemaining = CountMissingSettingsMenuTextPlanItems();
	m_SettingsMenuTextLastPrebuildStats.m_CollectionRemaining = SettingsTextPlanCollectionRemaining();
	m_SettingsMenuTextLastPrebuildStats.m_Remaining = m_SettingsMenuTextLastPrebuildStats.m_CursorRemaining;
	if(Budget <= 0)
	{
		m_SettingsMenuTextLastPrebuildStats.m_pSkipReason = "budget_zero";
		return 0;
	}
	if(Ui()->Screen() == nullptr)
	{
		m_SettingsMenuTextLastPrebuildStats.m_pSkipReason = "no_screen";
		return Budget;
	}
	const uint64_t LayoutSignature = SettingsMenuTextPlanLayoutSignature();
	if(m_SettingsMenuTextPlanLayoutSignature != 0 && LayoutSignature != 0 &&
		m_SettingsMenuTextPlanLayoutSignature != LayoutSignature)
		m_SettingsMenuTextPlanCollectionDirty = true;
	if(SettingsMenuTextPrebuildReady(pOperationOverride))
	{
		m_SettingsMenuTextLastPrebuildStats.m_pSkipReason = "ready";
		return Budget;
	}
	// 游标可能已经被失败项推到末尾，但池里仍有真实缺口；回卷消费游标，
	// 让空闲预热重新扫描，已在池内的条目只会命中 reused。
	if(m_SettingsMenuTextPlanCursor >= m_vSettingsMenuTextPrebuildPlan.size() &&
		SampleMissingSettingsMenuTextPoolItems(false) > 0)
	{
		m_SettingsMenuTextPlanCursor = 0;
		m_MenuTextGlyphPrewarm.Reset();
		m_SettingsMenuTextGlyphStaticPrewarm.Reset();
	}

	const CSettingsTextScreenScope Screen(*Ui());
	// 预建与正常菜单绘制共用同一套 UI 帧时钟，避免两条路径互相覆盖
	// 身份哈希缓存后，在每个预建条目上重复做字体路径哈希。
	const uint64_t CurrentFrame = Ui()->PopupSourceFrame();
	SyncMenuTextPoolIdentity(CurrentFrame);

	const uint64_t CurrentFrameId = GameClient()->PerfFrameOrOne();
	SSettingsAdaptiveBudgetInput Input;
	Input.m_FrameId = CurrentFrameId;
	str_copy(Input.m_aOperation, pOperationOverride != nullptr ? pOperationOverride : SettingsPerfActiveOperation(), sizeof(Input.m_aOperation));
	str_copy(Input.m_aPage, "settings", sizeof(Input.m_aPage));
	str_copy(Input.m_aTab, "stable_text", sizeof(Input.m_aTab));
	str_copy(Input.m_aContext, GameClient()->ClientStateOnline() ? "online" : "offline", sizeof(Input.m_aContext));
	const SQmPerformanceMetrics &Performance = GameClient()->m_QmMonitoring.Snapshot().m_Performance;
	Input.m_FrameMsAverage = MenuTextCpuMsAverage(Client(), Performance);
	Input.m_FrameMsP95 = MenuTextCpuMsP95(Client(), Performance);
	Input.m_TargetFrameMs = MenuTextTargetFrameMs(Graphics());
	Input.m_ScrollActive = m_SettingsScrollActive;
	Input.m_PostScrollRecoveryFrames = m_SettingsPostScrollRecoveryFrames;
	Input.m_BackgroundBacklog = maximum(Budget, 0) + CountMissingSettingsMenuTextPlanItems() + SettingsTextPlanCollectionRemaining();
	Input.m_WindowActive = true;

	// 同一主循环帧内 OnUpdate、菜单渲染和 idle prewarm 可能各调一次；
	// 共享一份剩余时间，不能每处都各拿 1 ms 叠加成多倍后台开销。
	const int64_t NowNs = time_get_nanoseconds().count();
	int64_t PrewarmDeadline;
	if(m_MenuTextStartupPrewarm)
	{
		PrewarmDeadline = NowNs + (int64_t)(QM_MENU_TEXT_STARTUP_PREWARM_STEP_MS * 1000.0f * 1000.0f);
	}
	else if(m_MenuTextBlockingPrewarm)
	{
		const float BudgetMs = QmMenuTextWarmupBudgetMs(true, Input.m_TargetFrameMs, Input.m_FrameMsAverage, Input.m_FrameMsP95);
		PrewarmDeadline = NowNs + (int64_t)(BudgetMs * 1000.0f * 1000.0f);
	}
	else
	{
		if(m_MenuTextBackgroundBudgetFrame != CurrentFrameId)
		{
			m_MenuTextBackgroundBudgetFrame = CurrentFrameId;
			const float BudgetMs = QmMenuTextWarmupBudgetMs(false, Input.m_TargetFrameMs, Input.m_FrameMsAverage, Input.m_FrameMsP95);
			m_MenuTextBackgroundBudgetDeadline = BudgetMs > 0.0f ? NowNs + (int64_t)(BudgetMs * 1000.0f * 1000.0f) : 0;
		}
		PrewarmDeadline = m_MenuTextBackgroundBudgetDeadline;
	}
	const float WarmupBudgetMs = PrewarmDeadline > NowNs ? (float)(PrewarmDeadline - NowNs) / (1000.0f * 1000.0f) : 0.0f;
	if(WarmupBudgetMs <= 0.0f)
	{
		m_SettingsMenuTextLastPrebuildStats.m_pSkipReason = "no_headroom";
		return Budget;
	}
	const int64_t PrewarmWorkStart = time_get_nanoseconds().count();

	const SSettingsAdaptiveBudgetOutput AdaptiveBudget = BeginSettingsUiFrameScheduler(EFrameSchedulerConsumer::SettingsText, "stable_text_prebuild", Input);

	// 使用不缓存的时钟；计划收集、字形预热和容器构建共用预算，单个工作项结束后再让出。
	SSettingsTextPrewarmBudget PrewarmBudget{24, PrewarmDeadline};
	const CUiRenderOnlyScope RenderOnly(Ui());
	const CScopedMenuTextPoolPrebuild PoolPrebuildScope(this);
	// 阻塞加载阶段用调用方的请求预算；运行时才交给自适应窗口按帧压力收紧。
	// 之前 loading 也套用自适应 1 token，96 步只建 96 条，剩余约 604 条拖到菜单空闲预热。
	// 自适应窗口给出 0 时，本帧必须完全不推进；不能再被 maximum(1) 拉回一条。
	const int TextTokenLimit = m_MenuTextStartupPrewarm ? maximum(0, Budget) :
							      maximum(0, SettingsTextPrewarmTokenBudget(m_MenuTextBlockingPrewarm, Budget, AdaptiveBudget.m_TextPrebuildTokens));
	m_SettingsMenuTextLastPrebuildStats.m_GrantedTokens = TextTokenLimit;
	const int PlanCollectionBudget = QmMenuTextPlanCollectionUnitsForStep(minimum(Budget, TextTokenLimit));
	if(m_MenuTextBlockingPrewarm)
	{
		AdvanceSettingsMenuTextPlanCollection(PlanCollectionBudget, pOperationOverride, PrewarmBudget.m_Deadline);
		if(m_SettingsMenuTextLastCollectionStats.m_Dirty)
		{
			m_SettingsMenuTextLastPrebuildStats.m_CursorRemaining = maximum(1, m_SettingsMenuTextLastCollectionStats.m_Remaining);
			m_SettingsMenuTextLastPrebuildStats.m_CollectionRemaining = m_SettingsMenuTextLastCollectionStats.m_Remaining;
			m_SettingsMenuTextLastPrebuildStats.m_pSkipReason = "collection_dirty";
			RecordQmTextPrewarmSample(PrewarmWorkStart, WarmupBudgetMs, m_SettingsMenuTextLastPrebuildStats.m_Built);
			return Budget;
		}
	}
	else if(!m_SettingsMenuTextPlanCollectionComplete || m_SettingsMenuTextPlanCollectionDirty)
	{
		// 计划收集是整页渲染测量，单个页面可达 13 ms，不能在可见帧里跑。
		// 启动前已预收集；窗口/DPI 变化导致计划失效时，等下一次 loading
		// 的 blocking 阶段再重建，期间可见页仍走同步容器构建。
		m_SettingsMenuTextLastPrebuildStats.m_pSkipReason = m_SettingsMenuTextPlanCollectionDirty ? "layout_changed" : "plan_pending";
		return Budget;
	}
	int RemainingBudget = minimum(Budget, TextTokenLimit);
	if(m_SettingsMenuTextPlanGeneration != m_MenuTextPoolGeneration)
	{
		m_SettingsMenuTextPlanGeneration = m_MenuTextPoolGeneration;
		SettingsTextPlanProgress().RestartConsumption();
	}
	if(m_SettingsMenuTextPlanCollectionComplete && !m_SettingsMenuTextPlanCollectionDirty &&
		(!m_SettingsMenuTextGlyphDemandPrepared ||
			m_SettingsMenuTextGlyphDemandGeneration != m_SettingsMenuTextPlanCollectionGeneration ||
			m_SettingsMenuTextGlyphDemandVisibleContext != m_SettingsMenuTextVisiblePlanContext))
		BuildSettingsMenuTextGlyphDemand();

	const auto PixelSizeForFont = [this](float FontSize) {
		float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
		Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
		return SettingsGlyphPixelSize(FontSize, ScreenY1 - ScreenY0, Graphics()->ScreenHeight());
	};
	constexpr int SETTINGS_TEXT_GLYPH_QUEUE_BUDGET = 256;
	// 后台 worker 只按当前文本排队时，主线程会在“等这一条字形齐”时空转。
	// 这里额外预取后面几条文本的字形，填满 worker 队列；容器仍只在字形
	// 就绪后构建，可见页始终走同步路径。
	constexpr size_t SETTINGS_TEXT_GLYPH_LOOKAHEAD_ITEMS = 4;
	const auto QueueLookaheadGlyphs = [&]() {
		int QueueBudget = SETTINGS_TEXT_GLYPH_QUEUE_BUDGET;
		const size_t End = std::min<size_t>(m_vSettingsMenuTextPrebuildPlan.size(), m_SettingsMenuTextPlanCursor + SETTINGS_TEXT_GLYPH_LOOKAHEAD_ITEMS);
		for(size_t Index = m_SettingsMenuTextPlanCursor + 1; Index < End && QueueBudget > 0; ++Index)
		{
			const SMenuTextPlanItem &Item = m_vSettingsMenuTextPrebuildPlan[Index];
			const auto PixelSize = PixelSizeForFont(Item.m_FontSize);
			if(!SettingsMenuTextPlanItemBuildable(Item) || !PixelSize)
				continue;
			const int Request = minimum(64, QueueBudget);
			(void)TextRender()->QmQueueTextGlyphsForPrewarm(Item.m_Text.c_str(), *PixelSize, Request);
			QueueBudget -= Request;
			if(!PrewarmBudget.HasTime(time_get_nanoseconds().count()))
				break;
		}
	};
	bool WaitedForGlyph = false;
	while(m_SettingsMenuTextPlanCursor < m_vSettingsMenuTextPrebuildPlan.size() && PrewarmBudget.HasTime(time_get_nanoseconds().count()))
	{
		const SMenuTextPlanItem &Item = m_vSettingsMenuTextPrebuildPlan[m_SettingsMenuTextPlanCursor];
		const auto PixelSize = PixelSizeForFont(Item.m_FontSize);
		if(!SettingsMenuTextPlanItemBuildable(Item) || !PixelSize)
		{
			++m_SettingsMenuTextPlanCursor;
			continue;
		}
		const SMenuTextStyleKey StyleKey = SettingsMenuTextPlanStyleKey(Item);
		const std::string Key = MenuTextCacheKey(Item.m_Scope, Item.m_Page, Item.m_Tab, Item.m_Subtab, Item.m_TextId.c_str(), StyleKey);
		const auto It = m_MenuTextPool.find(Key);
		const bool AlreadyReady = It != m_MenuTextPool.end() && It->second.m_Generation == m_MenuTextPoolGeneration && It->second.m_Element.Rect(0)->m_UITextContainer.Valid();
		if(AlreadyReady)
		{
			++m_SettingsMenuTextLastPrebuildStats.m_Reused;
			++m_SettingsMenuTextPlanCursor;
			continue;
		}
		if(RemainingBudget <= 0)
			break;

		// 每条待构建文本都先预热，后续条目不能绕过共享的字形预算。
		// 只要字形 worker 可用就走后台排空：启动/阻塞预建也不再把光栅化
		// 拉回主线程，字形未齐时先跳过，由调用方泵 worker 后重试。
		if(TextRender()->QmGlyphWorkerEnabled())
		{
			// 后台预建不为当前页面等字形：字形未齐时保留旧容器并下一帧重试。
			// 可见页仍走同步路径，绝不把空白或延迟字形显示给玩家。
			if(!TextRender()->QmQueueTextGlyphsForPrewarm(Item.m_Text.c_str(), *PixelSize, SETTINGS_TEXT_GLYPH_QUEUE_BUDGET))
			{
				QueueLookaheadGlyphs();
				WaitedForGlyph = true;
				break;
			}
		}
		else
		{
			if(!m_MenuTextGlyphPrewarm.Prepare(Item.m_Text, *PixelSize))
				break;
			if(!m_MenuTextGlyphPrewarm.Advance(PrewarmBudget, [] { return time_get_nanoseconds().count(); }, [&](int Chr, int FontSize) { TextRender()->QmPrewarmGlyph(Chr, FontSize); }))
				break;
		}

		// 字体缓存失效会清空计划。此时留待下一次收集，不继续读取 Item。
		SyncMenuTextPoolIdentity(CurrentFrame);
		if(m_SettingsMenuTextPlanGeneration != m_MenuTextPoolGeneration)
			break;

		const bool Built = PrebuildSettingsTextPlanItem(Item, RemainingBudget);
		if(!Built)
			break;
		++m_SettingsMenuTextLastPrebuildStats.m_Built;
		++m_SettingsMenuTextPlanCursor;
	}
	const auto &StaticBatches = m_SettingsMenuTextGlyphDemand.PrewarmBatches();
	bool StaticGlyphPrewarmComplete = m_SettingsMenuTextGlyphDemandPrepared &&
					  (StaticBatches.empty() || m_SettingsMenuTextGlyphBatchCursor >= StaticBatches.size());
	if(!StaticGlyphPrewarmComplete && m_SettingsMenuTextGlyphDemandPrepared && PrewarmBudget.HasTime(time_get_nanoseconds().count()))
	{
		const SSettingsGlyphPrewarmBatch &Batch = StaticBatches[m_SettingsMenuTextGlyphBatchCursor];
		if(TextRender()->QmGlyphWorkerEnabled())
		{
			// 静态批次先按可见页/频次排队；worker 队列未清空前不推进批次游标。
			bool AllScheduled = false;
			TextRender()->QmQueueTextGlyphsForPrewarm(Batch.m_Text.c_str(), Batch.m_PixelSize, (int)Batch.m_GlyphCount, nullptr, &AllScheduled);
			if(AllScheduled)
				++m_SettingsMenuTextGlyphBatchCursor;
		}
		else if(m_SettingsMenuTextGlyphStaticPrewarm.Prepare(Batch.m_Text, Batch.m_PixelSize))
		{
			// 阻塞/无 worker 路径按共享时间预算同步预热；单批可跨调用继续。
			if(m_SettingsMenuTextGlyphStaticPrewarm.Advance(PrewarmBudget, [] { return time_get_nanoseconds().count(); }, [&](int Chr, int FontSize) { TextRender()->QmPrewarmGlyph(Chr, FontSize); }))
				++m_SettingsMenuTextGlyphBatchCursor;
		}
		StaticGlyphPrewarmComplete = m_SettingsMenuTextGlyphBatchCursor >= StaticBatches.size();
	}
	if(StaticGlyphPrewarmComplete && !m_MenuTextBlockingPrewarm && PrewarmBudget.HasTime(time_get_nanoseconds().count()) && !TextRender()->QmRecentGlyphPrewarmComplete())
	{
		// 最近 miss 缓存只作为静态需求表之后的次级来源，并限制每步数量；
		// 不使用个人使用热力直接覆盖全局静态排序。
		const int DynamicBudget = minimum(QM_MENU_TEXT_DYNAMIC_GLYPH_PREWARM_PER_STEP, PrewarmBudget.m_RemainingGlyphs);
		if(DynamicBudget > 0)
		{
			const int Done = TextRender()->QmPrewarmRecentGlyphs(DynamicBudget);
			PrewarmBudget.m_RemainingGlyphs = maximum(0, PrewarmBudget.m_RemainingGlyphs - Done);
		}
	}
	m_SettingsMenuTextLastPrebuildStats.m_CursorRemaining = CountMissingSettingsMenuTextPlanItems();
	m_SettingsMenuTextLastPrebuildStats.m_CollectionRemaining = SettingsTextPlanCollectionRemaining();
	m_SettingsMenuTextLastPrebuildStats.m_PoolMissing = SampleMissingSettingsMenuTextPoolItems(false);
	m_SettingsMenuTextLastPrebuildStats.m_Remaining = m_SettingsMenuTextLastPrebuildStats.m_PoolMissing >= 0 ?
								  m_SettingsMenuTextLastPrebuildStats.m_PoolMissing :
								  m_SettingsMenuTextLastPrebuildStats.m_CursorRemaining;
	if(WaitedForGlyph)
		m_SettingsMenuTextLastPrebuildStats.m_pSkipReason = "glyph_wait";
	else if(m_SettingsMenuTextPlanCursor < m_vSettingsMenuTextPrebuildPlan.size())
		m_SettingsMenuTextLastPrebuildStats.m_pSkipReason = "token_budget";
	RecordQmTextPrewarmSample(PrewarmWorkStart, WarmupBudgetMs, m_SettingsMenuTextLastPrebuildStats.m_Built);
	return RemainingBudget;
}

void CMenus::LogSettingsAdaptiveBudget(const char *pSource, const SSettingsAdaptiveBudgetInput &Input, const SSettingsAdaptiveBudgetOutput &Output) const
{
	if(!PerfDebugEnabled())
		return;
	char aPayload[768];
	str_format(aPayload, sizeof(aPayload),
		"event=settings_adaptive_budget source=%s frame=%" PRIu64 " operation=%s page=%s tab=%s subtab=%d context=%s mode=%s reason=%s frame_ms_avg=%.3f frame_ms_p95=%.3f target_ms=%.3f visible_tokens=%d prefetch_tokens=%d background_tokens=%d gpu_upload_tokens=%d resource_upload_tokens=%d text_tokens=%d text_container_tokens=%d glyph_rasterize_tokens=%d glyph_upload_tokens=%d paragraph_layout_tokens=%d metadata_layout_tokens=%d preview_artifact_tokens=%d texture_upload_tokens=%d card_draw_tokens=%d demo_tokens=%d backlog=%d scroll=%d jump_scroll=%d tab_switch_first_frame=%d frame_pressure=%d text_create_ewma_ms=%.3f text_upload_ewma_ms=%.3f glyph_raster_ewma_ms=%.3f glyph_upload_ewma_ms=%.3f text_scroll_cap=%d text_idle_cap=%d",
		pSource != nullptr ? pSource : "unknown",
		Input.m_FrameId,
		Input.m_aOperation,
		Input.m_aPage,
		Input.m_aTab,
		Input.m_Subtab,
		Input.m_aContext,
		SettingsAdaptiveBudgetModeName(Output.m_Mode),
		SettingsAdaptiveBudgetReasonName(Output.m_Reason),
		Input.m_FrameMsAverage,
		Input.m_FrameMsP95,
		Input.m_TargetFrameMs,
		Output.m_VisibleTokens,
		Output.m_PrefetchTokens,
		Output.m_BackgroundTokens,
		Output.m_GpuUploadTokens,
		Output.m_ResourceUploadTokens,
		Output.m_TextPrebuildTokens,
		Output.m_TextContainerTokens,
		Output.m_GlyphRasterizeTokens,
		Output.m_GlyphUploadTokens,
		Output.m_ParagraphLayoutTokens,
		Output.m_MetadataLayoutTokens,
		Output.m_PreviewArtifactTokens,
		Output.m_TextureUploadTokens,
		Output.m_CardDrawTokens,
		Output.m_DemoMetadataTokens,
		Input.m_BackgroundBacklog + Input.m_VisibleWaiting,
		Input.m_ScrollActive ? 1 : 0,
		Input.m_JumpScrollActive ? 1 : 0,
		Input.m_TabSwitchFirstFrame ? 1 : 0,
		Input.m_FramePressure ? 1 : 0,
		Input.m_TextContainerCreateMsEwma,
		Input.m_TextContainerUploadMsEwma,
		Input.m_GlyphRasterizeMsEwma,
		Input.m_GlyphUploadMsEwma,
		Input.m_TextScrollHardCap,
		Input.m_TextIdleHardCap);
	QmPerfLogPayload("perf/settings-resource", aPayload, Client(), CurrentQmUiPerfPage() != nullptr ? CurrentQmUiPerfPage() : "settings");
}

void CMenus::RecordQmTextPrewarmSample(int64_t StartNs, double BudgetMs, int Built)
{
	if(!PerfDebugEnabled())
		return;
	const int64_t NowNs = time_get_nanoseconds().count();
	if(m_QmTextPrewarmWindowStartNs == 0)
		m_QmTextPrewarmWindowStartNs = NowNs;
	++m_QmTextPrewarmWindowFrames;
	m_QmTextPrewarmWindowBudgetMs += maximum(0.0, BudgetMs);
	m_QmTextPrewarmWindowUsedMs += (double)(NowNs - StartNs) / 1000000.0;
	m_QmTextPrewarmWindowBuilt += maximum(0, Built);
	const int64_t WindowNs = NowNs - m_QmTextPrewarmWindowStartNs;
	if(WindowNs < 1000 * 1000 * 1000LL)
		return;
	const double WindowMs = (double)WindowNs / 1000000.0;
	const double Frames = maximum(1, m_QmTextPrewarmWindowFrames);
	const double BudgetPerFrame = m_QmTextPrewarmWindowBudgetMs / Frames;
	const double UsedPerFrame = m_QmTextPrewarmWindowUsedMs / Frames;
	const double UsedPercent = BudgetPerFrame > 0.0 ? UsedPerFrame * 100.0 / BudgetPerFrame : 0.0;
	const int PoolMissing = SampleMissingSettingsMenuTextPoolItems(true);
	const int CursorRemaining = CountMissingSettingsMenuTextPlanItems();
	const int ReportedMissing = PoolMissing >= 0 ? PoolMissing : CursorRemaining;
	char aPayload[896];
	str_format(aPayload, sizeof(aPayload),
		"event=text_prewarm_window window_ms=%.1f attempts=%d skipped_not_idle=%d skipped_no_headroom=%d frames=%d budget_ms_per_frame=%.3f used_ms_per_frame=%.3f used_percent=%.1f built=%d remaining=%d pool_missing=%d plan_cursor_remaining=%d collection_remaining=%d glyph_batches_remaining=%d worker_enabled=%d worker_pending=%d worker_active=%d atlas_dim=%zu atlas_growths=%d",
		WindowMs, m_QmTextPrewarmWindowAttempts, m_QmTextPrewarmWindowSkippedNotIdle, m_QmTextPrewarmWindowSkippedNoHeadroom,
		m_QmTextPrewarmWindowFrames, BudgetPerFrame, UsedPerFrame, UsedPercent,
		m_QmTextPrewarmWindowBuilt, ReportedMissing, PoolMissing,
		CursorRemaining, m_SettingsMenuTextLastCollectionStats.m_Remaining,
		maximum(0, (int)m_SettingsMenuTextGlyphDemand.PrewarmBatches().size() - (int)m_SettingsMenuTextGlyphBatchCursor),
		TextRender()->QmGlyphWorkerEnabled() ? 1 : 0,
		TextRender()->QmGlyphWorkerPendingCount(), TextRender()->QmGlyphWorkerActiveCount(),
		TextRender()->QmGlyphAtlasDimension(), TextRender()->QmGlyphAtlasGrowthCount());
	// 1 秒聚合是判断后台预热是否吃满预算、是否压到显示器帧率的主证据，
	// 不能被同秒的其他明细日志限流掉。
	QmPerfLogPayloadForce("perf/settings-text", aPayload, Client(), CurrentQmUiPerfPage() != nullptr ? CurrentQmUiPerfPage() : "settings");
	m_QmTextPrewarmWindowStartNs = NowNs;
	m_QmTextPrewarmWindowFrames = 0;
	m_QmTextPrewarmWindowAttempts = 0;
	m_QmTextPrewarmWindowSkippedNotIdle = 0;
	m_QmTextPrewarmWindowSkippedNoHeadroom = 0;
	m_QmTextPrewarmWindowBudgetMs = 0.0;
	m_QmTextPrewarmWindowUsedMs = 0.0;
	m_QmTextPrewarmWindowBuilt = 0;
}

void CMenus::PrepareSettingsAdaptiveBudgetInput(SSettingsAdaptiveBudgetInput &Input)
{
	if(Input.m_FrameId == 0)
		Input.m_FrameId = Client()->PerfFrame();
	if(Input.m_aOperation[0] == '\0')
		str_copy(Input.m_aOperation, SettingsPerfActiveOperation(), sizeof(Input.m_aOperation));
	if(Input.m_aPage[0] == '\0')
		str_copy(Input.m_aPage, CurrentQmUiPerfPage() != nullptr ? CurrentQmUiPerfPage() : "settings", sizeof(Input.m_aPage));
	if(Input.m_aContext[0] == '\0')
		str_copy(Input.m_aContext, SettingsPerfContextName(), sizeof(Input.m_aContext));
	const SQmTextRuntimeBudgetSnapshot TextSnapshot = TextRender()->QmTextRuntimeBudgetSnapshot();
	m_TextContainerCreateMsEwma = QmPerfEwma(m_TextContainerCreateMsEwma, (float)TextSnapshot.m_TextContainerCreateMs, 0.20f);
	m_TextContainerUploadMsEwma = QmPerfEwma(m_TextContainerUploadMsEwma, (float)TextSnapshot.m_TextContainerUploadMs, 0.20f);
	m_GlyphRasterizeMsEwma = QmPerfEwma(m_GlyphRasterizeMsEwma, (float)TextSnapshot.m_GlyphRasterizeMs, 0.20f);
	m_GlyphUploadMsEwma = QmPerfEwma(m_GlyphUploadMsEwma, (float)TextSnapshot.m_GlyphUploadMs, 0.20f);
	Input.m_TextContainerCreateMsEwma = m_TextContainerCreateMsEwma;
	Input.m_TextContainerUploadMsEwma = m_TextContainerUploadMsEwma;
	Input.m_GlyphRasterizeMsEwma = m_GlyphRasterizeMsEwma;
	Input.m_GlyphUploadMsEwma = m_GlyphUploadMsEwma;
	Input.m_TextScrollHardCap = 2;
	Input.m_TextPressureHardCap = 2;
	Input.m_TextIdleHardCap = 64;
	Input.m_GlyphScrollHardCap = 1;
	Input.m_GlyphPressureHardCap = 1;
	Input.m_GlyphIdleHardCap = 8;
}

SSettingsAdaptiveBudgetOutput CMenus::BeginSettingsUiFrameScheduler(EFrameSchedulerConsumer Consumer, const char *pSource, SSettingsAdaptiveBudgetInput Input)
{
	PrepareSettingsAdaptiveBudgetInput(Input);
	m_CurrentSettingsUiFrameBudget = GameClient()->FrameScheduler()->ComputeBudget(Consumer, Input);
	LogSettingsAdaptiveBudget(pSource, Input, m_CurrentSettingsUiFrameBudget);
	return m_CurrentSettingsUiFrameBudget;
}

void CMenus::LogSettingsUiBudget(const char *pPage, const SSettingsUiBudgetFrame &Frame) const
{
	if(!PerfDebugEnabled())
		return;
	char aPayload[384];
	// Telemetry contract: event=settings_ui_budget.
	str_format(aPayload, sizeof(aPayload),
		"event=settings_ui_budget page=%s operation=%s frame=%" PRIu64 " tab=%d subtab=%d layout_ms=%.3f text_ms=%.3f text_new=%d text_reused=%d draw_calls=%d vertices=%d indices=%d heap_allocs=%d visible_widgets=%d",
		pPage != nullptr ? pPage : "settings",
		SettingsPerfActiveOperation(),
		(uint64_t)Client()->PerfFrame(),
		Frame.m_Tab,
		Frame.m_Subtab,
		Frame.m_LayoutMs,
		Frame.m_TextMs,
		Frame.m_TextNew,
		Frame.m_TextReused,
		Frame.m_DrawCalls,
		Frame.m_Vertices,
		Frame.m_Indices,
		Frame.m_HeapAllocs,
		Frame.m_VisibleWidgets);
	QmPerfLogPayload("perf/ui_budget", aPayload, Client(), pPage != nullptr ? pPage : "settings");
}

void CMenus::InvalidateSettingsTextPool()
{
	InvalidateMenuTextPool("style");
}

void CMenus::InvalidateMenuTextPool(const char *pReason)
{
	m_MenuTextGlyphPrewarm.Reset();
	m_SettingsMenuTextGlyphStaticPrewarm.Reset();
	m_SettingsMenuTextGlyphDemand.Clear();
	m_SettingsMenuTextGlyphDemandPrepared = false;
	m_SettingsMenuTextGlyphDemandGeneration = 0;
	m_SettingsMenuTextGlyphDemandVisibleContext.fill(-1);
	m_SettingsMenuTextGlyphBatchCursor = 0;
	m_SettingsMenuTextVisiblePlanItemCount = 0;
	s_QmSettingsTextPlanCollectionTrace = {};
	s_QmStableMissingDescriptorsThisFrame = 0;
	m_MenuTextPoolLastStaleReason = pReason != nullptr ? pReason : "style";
	for(auto &[Key, Entry] : m_MenuTextPool)
	{
		(void)Key;
		Entry.m_Generation = 0;
	}
	m_MenuTextPoolLanguageHash = 0;
	m_MenuTextPoolFontHash = 0;
	m_MenuTextPoolGlyphAtlasRevision = 0;
	m_MenuTextPoolLayoutHash = 0;
	m_MenuTextPoolThemeHash = 0;
	m_SettingsMenuTextPoolMissingSample = -1;
	m_SettingsMenuTextPoolMissingSampleTime = 0;
	m_SettingsMenuTextPlanLayoutSignature = 0;
	m_SettingsMenuTextPlanMetadataDirty = true;
	if(!m_MenuTextPoolVisibleGuard)
	{
		m_vMenuTextContainerBuildRequests.clear();
		for(auto &[Key, Entry] : m_MenuTextPool)
		{
			(void)Key;
			Ui()->ResetUIElement(Entry.m_Element);
		}
		m_MenuTextPool.clear();
		m_MenuTextLastTrimTime = 0;
		m_vSettingsMenuTextPrebuildPlan.clear();
		m_vSettingsMenuTextPlanCollectionUnits.clear();
		m_SettingsMenuTextPlannedDescriptors.clear();
		m_SettingsMenuTextPlannedKeys.clear();
	}
	SettingsTextPlanProgress().RestartCollection(true);
	m_SettingsMenuTextPlanGeneration = 0;
	m_SettingsMenuTextPlanCollectionGeneration = 0;
	m_SettingsMenuTextPlanCollectionOperation.clear();
	m_SettingsMenuTextLastPrebuildStats = {};
	m_SettingsMenuTextLastCollectionStats = {};
	m_SettingsMenuTextLastCollectionStats.m_Dirty = true;
	++m_MenuTextPoolGeneration;
	if(PerfDebugEnabled())
	{
		char aPayload[160];
		str_format(aPayload, sizeof(aPayload), "event=settings_text_stale reason=%s", pReason != nullptr ? pReason : "style");
		QmPerfLogPayload("perf/settings-text", aPayload, Client(), "settings");
	}
}

void CMenus::InvalidateSettingsRuntimeCaches(ESettingsInvalidationReason Reason)
{
	const bool ClearsText = SettingsInvalidationClearsTextPool(Reason);
	const bool ClearsResource = SettingsInvalidationClearsResourcePlan(Reason);
	const bool ClearsSection =
		Reason == ESettingsInvalidationReason::LANGUAGE_CHANGED ||
		Reason == ESettingsInvalidationReason::FONT_CHANGED ||
		Reason == ESettingsInvalidationReason::BACKEND_CHANGED ||
		Reason == ESettingsInvalidationReason::WINDOW_OR_SCALE_CHANGED ||
		Reason == ESettingsInvalidationReason::DPI_CHANGED ||
		Reason == ESettingsInvalidationReason::UI_SCALE_CHANGED ||
		Reason == ESettingsInvalidationReason::CONFIG_HASH_CHANGED ||
		Reason == ESettingsInvalidationReason::SECTION_SIZE_CHANGED;
	LogSettingsInvalidatePerf(Reason, ClearsText, ClearsSection, false, ClearsResource);

	if(ClearsText)
		InvalidateMenuTextPool(MenuTextInvalidationReasonName(Reason));

	if(ClearsSection)
	{
		InvalidateTClientSettingsRuntimeCacheSections(ESettingsCacheDirtyReason::CONFIG);
	}

	if(ClearsResource)
	{
		InvalidateSettingsAssetResourcePlan();
		ClearSettingsAssetsCardMetadataCache();
	}

	if(Reason == ESettingsInvalidationReason::LANGUAGE_CHANGED ||
		Reason == ESettingsInvalidationReason::FONT_CHANGED ||
		Reason == ESettingsInvalidationReason::BACKEND_CHANGED)
		ClearSettingsLanguageRowCache();
}

bool CMenus::PrewarmSettingsPageResources(int Page, int Tab, const CUIRect &ContentView)
{
	Page = SettingsCanonicalPage(Page);
	if(Page == SETTINGS_GENERAL)
	{
		// 空闲预热每帧都会走到这里，复用成员缓冲，避免已就绪后仍反复分配。
		std::vector<int> &vCountryCodes = m_SettingsPrewarmCountryCodes;
		vCountryCodes.clear();
		const int NumLanguages = (int)g_Localization.Languages().size();
		vCountryCodes.reserve(NumLanguages);
		// 当前语言排在最前，让每轮 16 个加载启动名额先服务正在显示的国旗。
		int SelectedIndex = -1;
		for(int i = 0; i < NumLanguages; ++i)
		{
			const auto &Language = g_Localization.Languages()[i];
			if(str_comp(Language.m_Filename.c_str(), g_Config.m_ClLanguagefile) == 0)
			{
				SelectedIndex = i;
				vCountryCodes.push_back(Language.m_CountryCode);
				break;
			}
		}
		for(int i = 0; i < NumLanguages; ++i)
		{
			if(i != SelectedIndex)
				vCountryCodes.push_back(g_Localization.Languages()[i].m_CountryCode);
		}
		return GameClient()->m_CountryFlags.PrewarmByCountryCodesReady(BuildSettingsCountryFlagWarmupPlan(vCountryCodes));
	}
	else if(Page == SETTINGS_TEE)
	{
		const int TeeWarmupEntries = SettingsTeeSkinListFirstPageWarmupEntries(ContentView.h);
		std::vector<int> &vIndices = m_SettingsPrewarmFlagIndices;
		vIndices.clear();
		const int NumFlags = (int)GameClient()->m_CountryFlags.Num();
		vIndices.reserve(NumFlags);
		for(int i = 0; i < NumFlags; ++i)
			vIndices.push_back(i);
		const bool FlagsReady = GameClient()->m_CountryFlags.PrewarmByIndicesReady(vIndices);
		const bool TeeReady = GameClient()->m_Skins.PrewarmPlayerPreviewReady(m_Dummy ? 1 : 0, TeeWarmupEntries, true);
		return FlagsReady && TeeReady;
	}
	else if(Page == SETTINGS_ASSETS)
	{
		return PrewarmSettingsAssetResources();
	}
	return true;
}

void CMenus::PrewarmVisibleSettingsResources(CUIRect MainView)
{
	CUIRect ContentView;
	const bool NeedRestart = m_NeedRestartGraphics || m_NeedRestartSound || m_NeedRestartUpdate;
	const SSettingsShellLayoutFrame Shell = ResolveSettingsShellLayout(MainView, NeedRestart ? 30.0f : 0.0f);
	ContentView = Shell.m_ContentRect;

	const int Page = SettingsCanonicalPage(g_Config.m_UiSettingsPage);
	int Tab = -1;
	if(Page == SETTINGS_TCLIENT)
		Tab = m_TClientSettingsTab;
	else if(Page == SETTINGS_QMCLIENT)
		Tab = m_QmClientSettingsTab;
	else if(Page == SETTINGS_ASSETS)
		Tab = CurrentSettingsAssetsTab();

	(void)PrewarmSettingsPageResources(Page, Tab, ContentView);
	// Immediate-mode settings pages must not be rendered from the idle prewarm
	// pass, otherwise they paint a second copy before the real settings shell.
	// 文本容器预建只在 OnUpdate 的空闲分支推进；render 路径不再抢帧内预算。
}

bool CMenus::OnCursorMove(float x, float y, IInput::ECursorType CursorType)
{
	// 合影地图选择弹窗可能开在回放播放态（菜单本身不活跃）：此时仍必须跟踪鼠标，
	// 否则列表点不到、光标也不会跟着动。预览 HUD 同理。
	if(!m_MenuActive && !GameClient()->m_Spectator.PlaybackControlsActive() && !QmPoseMapPopupOpen() && !QmPoseHudActive() && !Client()->PoseSessionActive())
		return false;
	// 滑出收尾期间鼠标交回游戏：玩家关掉菜单就能立刻转身瞄准。
	if(m_MenuClosing)
		return false;

	MarkMenuInteraction();
	Ui()->ConvertMouseMove(&x, &y, CursorType);
	Ui()->OnCursorMove(x, y);

	if(Client()->PoseSessionActive() && !QmPoseMapPopupOpen())
	{
		// 预览 HUD 打开时，光标归面板（按钮、拖拽、滚轮），镜头必须钉住不动——
		// 一边点按钮一边晃画面没法用。这里返回 true 吃掉增量。
		if(QmPoseHudActive())
			return true;
		// HUD 关掉才是取景状态：增量交给 CControls，和游戏内/demo 自由旁观同一套累加。
		// 返回 true 会让输入栈停在这一层，CControls 永远收不到增量。
		return false;
	}

	return true;
}

bool CMenus::OnInput(const IInput::CEvent &Event)
{
	qm_ui_undo::SetPageKey(qm_ui_undo::HashPageContext(TooltipContext()));
	if(!IsActive() && GameClient()->m_HudEditor.IsActive())
		return false;

	// 滑出收尾期间让出输入：按键与鼠标都交回游戏，菜单只剩绘制。
	// 只有 ESC 例外——它必须能立刻折返重开，否则狂按时按下去没反应，手感就断了。
	if(m_MenuClosing)
	{
		if((Event.m_Flags & IInput::FLAG_PRESS) && Event.m_Key == KEY_ESCAPE)
		{
			Ui()->OnInput(Event);
			return true;
		}
		return false;
	}

	// 合影预览：Esc 开/关预览 HUD，沿用回放 HUD 的心智——先叫出控制条，再决定
	// 看哪里、拍哪一张。这里不再「Esc 即回菜单」，也不会顺手把会话收掉。
	if(Client()->PoseSessionActive() && !IsActive() && !QmPoseMapPopupOpen() && Event.m_Key == KEY_ESCAPE)
	{
		if(Event.m_Flags & IInput::FLAG_PRESS)
		{
			m_QmPoseHud.m_Open = !m_QmPoseHud.m_Open;
			m_QmPoseHud.m_DragOperation = 0;
			if(m_QmPoseHud.m_Open)
			{
				MarkMenuInteraction();
				Ui()->SetActiveItem(nullptr);
			}
		}
		return true;
	}
	// HUD 打开时滚轮直接缩放取景：和按钮同一套语义，滚一下就近一点。
	// 滚轮缩放不再要求先按 Esc 叫出 HUD：预览时直接滚就能拉近/推远，
	// 和 demo 自由视角一致。
	if(Client()->PoseSessionActive() && (Event.m_Flags & IInput::FLAG_PRESS) &&
		(Event.m_Key == KEY_MOUSE_WHEEL_UP || Event.m_Key == KEY_MOUSE_WHEEL_DOWN))
	{
		Client()->PoseCameraZoomBy(Event.m_Key == KEY_MOUSE_WHEEL_UP ? 1.15f : 1.0f / 1.15f);
		return true;
	}

	// 点菜单外面关闭：这里只登记，判定放到本帧绘制之后（见 OnRender 末尾）——
	// 「移动 + 点击」落在同一帧时 HotItem 还是上一帧的值，当场判定会把点按钮误判成点外部。
	// 只在游戏内壳层启用：离线主菜单没有「打开」动作，点空白把它关掉会闪一下。
	if(m_MenuActive && !m_BindEditorWorkspaceActive && (Client()->State() == IClient::STATE_ONLINE || Client()->State() == IClient::STATE_DEMOPLAYBACK) &&
		Event.m_Key == KEY_MOUSE_1 && (Event.m_Flags & IInput::FLAG_PRESS))
	{
		m_MenuOutsideClickPending = true;
		m_MenuOutsideClickHadPopup = m_Popup != POPUP_NONE || Ui()->IsPopupOpen();
	}

	if(IsActive() && qm_cfg_editor_ui::HandleInput(*GameClient(), Event))
	{
		MarkMenuInteraction();
		return true;
	}

	if(m_BindEditorWorkspaceActive && IsActive() && HandleBindEditorWorkspaceInput(Event))
	{
		MarkMenuInteraction();
		return true;
	}

	// Escape key is always handled to activate/deactivate menu
	if((Event.m_Flags & IInput::FLAG_PRESS && Event.m_Key == KEY_ESCAPE) || IsActive() || QmPoseMapPopupOpen() || QmPoseHudActive())
	{
		MarkMenuInteraction();
		const bool UiConsumed = Ui()->OnInput(Event);
		if(!UiConsumed && IsActive() && !Ui()->IsPopupOpen() &&
			(Event.m_Flags & IInput::FLAG_PRESS) && Input()->ModifierIsPressed() && !Input()->AltIsPressed() &&
			(Event.m_Key == KEY_Z || Event.m_Key == KEY_Y))
		{
			const bool RedoRequested = Event.m_Key == KEY_Y || Input()->ShiftIsPressed();
			std::string Label;
			const bool Done = RedoRequested ? qm_ui_undo::Redo(&Label) : qm_ui_undo::Undo(&Label);
			if(Done)
			{
				char aStatus[192];
				str_format(aStatus, sizeof(aStatus), "%s: %s", Localize(RedoRequested ? "Redo" : "Undo"), Label.c_str());
				qm_ui::Toast(EQmToastKind::INFO, aStatus);
			}
			return true;
		}
		return true;
	}
	return false;
}

void CMenus::OnStateChange(int NewState, int OldState)
{
	CloseBindEditorWorkspace();
	Ui()->CancelTouchInput();
	if(m_DemoPlayerState == DEMOPLAYER_SLICE_SAVE)
	{
		m_DemoPlayerState = DEMOPLAYER_NONE;
		ClearDemoCutOverwriteConfirmation();
	}
	m_DemoTouchSeeking = false;
	m_QmVoteMenu.m_Loader.Suspend();
	m_QmVoteMenu.m_SelectedName.clear();
	m_QmVoteMenu.m_Dirty = true;
	m_QmVoteMenu.m_ServerList.Select(-1);
	m_QmVoteMenu.m_ServerSearch.Clear();
	if(NewState < IClient::STATE_LOADING || NewState == IClient::STATE_DEMOPLAYBACK)
	{
		m_QmVoteMenu.m_Mode.Reset();
		m_QmVoteMenu.m_Page = EQmVoteMenuPage::OPTIONS;
	}
	if(NewState == IClient::STATE_DEMOPLAYBACK)
	{
		m_DemoDisplayExpanded = false;
		m_DemoExportDisplayExpanded = false;
	}

	// reset active item
	Ui()->SetActiveItem(nullptr);

	if(OldState == IClient::STATE_ONLINE || OldState == IClient::STATE_OFFLINE)
	{
		TextRender()->DeleteTextContainer(m_MotdTextContainerIndex);
		TextRender()->DeleteTextContainer(m_IngameMotdParagraphCache.m_BuildTextContainerIndex);
		m_IngameMotdParagraphCache.m_Valid = false;
		m_IngameMotdParagraphCache.m_Pending = false;
		for(auto &[Key, Entry] : m_SnapshotTextCache)
		{
			(void)Key;
			if(Entry.m_Element.IsRegistered())
				TextRender()->DeleteTextContainer(Entry.m_Element.Rect(0)->m_UITextContainer);
		}
		m_SnapshotTextCache.clear();
		m_SnapshotTextLastReadyByScope.clear();
		m_SnapshotTextPending.clear();
	}

	if(NewState == IClient::STATE_OFFLINE)
	{
		if(OldState >= IClient::STATE_ONLINE && NewState < IClient::STATE_QUITTING)
			UpdateMusicState();
		m_Popup = POPUP_NONE;
		if(Client()->ErrorString() && Client()->ErrorString()[0] != 0)
		{
			if(str_find(Client()->ErrorString(), "password"))
			{
				m_Popup = POPUP_PASSWORD;
				m_PasswordInput.SelectAll();
				Ui()->SetActiveItem(&m_PasswordInput);
			}
			else
			{
				m_Popup = POPUP_DISCONNECTED;
			}
		}
	}
	else if(NewState == IClient::STATE_LOADING)
	{
		m_DownloadLastCheckTime = time_get();
		m_DownloadLastCheckSize = 0;
		m_DownloadSpeed = 0.0f;
	}
	else if(NewState == IClient::STATE_ONLINE || NewState == IClient::STATE_DEMOPLAYBACK)
	{
		if(m_Popup != POPUP_WARNING)
		{
			m_Popup = POPUP_NONE;
			SetActive(false);
		}
	}
}

void CMenus::OnWindowResize()
{
	ClearQmTitlePreviewContainers();
	TextRender()->DeleteTextContainer(m_MotdTextContainerIndex);
	TextRender()->DeleteTextContainer(m_IngameMotdParagraphCache.m_BuildTextContainerIndex);
	m_IngameMotdParagraphCache.m_Valid = false;
	m_IngameMotdParagraphCache.m_Pending = false;
	for(auto &[Key, Entry] : m_SnapshotTextCache)
	{
		(void)Key;
		if(Entry.m_Element.IsRegistered())
			TextRender()->DeleteTextContainer(Entry.m_Element.Rect(0)->m_UITextContainer);
	}
	m_SnapshotTextCache.clear();
	m_SnapshotTextLastReadyByScope.clear();
	m_SnapshotTextPending.clear();
	InvalidateSettingsRuntimeCaches(ESettingsInvalidationReason::WINDOW_OR_SCALE_CHANGED);
}

const char *CMenus::IngameRankTabLabel()
{
	return Localize("Rank 1");
}

const char *CMenus::IngamePracticeLabel(bool Enabled)
{
	return Enabled ? Localize("Stop practice") : Localize("Fast practice");
}

float CMenus::IngameGameButtonMeasureFontSize() const
{
	CUIRect Button{};
	Button.h = INGAME_GAME_BUTTON_HEIGHT;
	return MenuButtonLabelSize(Button, 0.1f);
}

void CMenus::PrewarmIngameMenuGlyphs()
{
	if(!g_Config.m_QmSettingsPrewarm || !TextRender()->QmGlyphWorkerEnabled())
		return;

	const uint64_t Revision = TextRender()->GlyphAtlasRevision();
	const unsigned Language = str_quickhash(g_Config.m_ClLanguagefile);
	const int ScreenHeight = Graphics()->ScreenHeight();
	const int UiScale = g_Config.m_QmUiScale;
	if(m_IngameGlyphPrewarmRevision != Revision || m_IngameGlyphPrewarmLanguage != Language ||
		m_IngameGlyphPrewarmScreenHeight != ScreenHeight || m_IngameGlyphPrewarmUiScale != UiScale)
	{
		m_IngameGlyphPrewarmRevision = Revision;
		m_IngameGlyphPrewarmLanguage = Language;
		m_IngameGlyphPrewarmScreenHeight = ScreenHeight;
		m_IngameGlyphPrewarmUiScale = UiScale;
		m_IngameGlyphPrewarmScheduled = 0;
		m_IngameGlyphPrewarmRetryAt = 0;
	}

	constexpr unsigned ALL_SCHEDULED = (1u << 5) - 1;
	if(m_IngameGlyphPrewarmScheduled == ALL_SCHEDULED)
		return;
	const int64_t Now = time_get();
	if(Now < m_IngameGlyphPrewarmRetryAt)
		return;
	m_IngameGlyphPrewarmRetryAt = Now + time_freq() / 100;

	CUIRect Button{};
	Button.h = INGAME_GAME_BUTTON_HEIGHT;
	const float ButtonMeasureSize = IngameGameButtonMeasureFontSize();
	const float ButtonDrawSize = MenuButtonLabelSize(Button, 0.0f);
	const char *pPractice = IngamePracticeLabel(false);
	const char *pStopPractice = IngamePracticeLabel(true);
	const std::pair<const char *, float> aLabels[] = {
		{IngameRankTabLabel(), ui_token::settings::MENU_NAV_FONT_SIZE},
		{pPractice, ButtonMeasureSize},
		{pPractice, ButtonDrawSize},
		{pStopPractice, ButtonMeasureSize},
		{pStopPractice, ButtonDrawSize},
	};
	static_assert(ALL_SCHEDULED == (1u << std::size(aLabels)) - 1);
	const float MenuHeight = Ui()->Screen()->h;
	for(unsigned Index = 0; Index < std::size(aLabels); ++Index)
	{
		const unsigned Bit = 1u << Index;
		if(m_IngameGlyphPrewarmScheduled & Bit)
			continue;
		const auto &[pLabel, FontSize] = aLabels[Index];
		const auto PixelSize = SettingsGlyphPixelSize(FontSize, MenuHeight, ScreenHeight);
		if(!PixelSize)
			continue;
		bool AllScheduled = false;
		TextRender()->QmQueueTextGlyphsForPrewarm(pLabel, *PixelSize, 16, nullptr, &AllScheduled);
		if(AllScheduled)
			m_IngameGlyphPrewarmScheduled |= Bit;
	}
}

void CMenus::OnUpdate()
{
	const int64_t Now = time_get();
	const int UiScale = std::clamp(g_Config.m_QmUiScale, 50, 200);
	const int HiDpiMilli = Graphics() != nullptr ? round_to_int(Graphics()->ScreenHiDPIScale() * 1000.0f) : 1000;
	if(m_LastSettingsUiScale >= 0 && m_LastSettingsUiScale != UiScale)
		InvalidateSettingsRuntimeCaches(ESettingsInvalidationReason::UI_SCALE_CHANGED);
	else if(m_LastSettingsHiDpiMilli >= 0 && m_LastSettingsHiDpiMilli != HiDpiMilli)
		InvalidateSettingsRuntimeCaches(ESettingsInvalidationReason::DPI_CHANGED);
	m_LastSettingsUiScale = UiScale;
	m_LastSettingsHiDpiMilli = HiDpiMilli;
	const IClient::EClientState ClientState = Client()->State();
	if(ClientState == IClient::STATE_LOADING || ClientState == IClient::STATE_ONLINE)
		PrewarmIngameMenuGlyphs();
	bool DifficultyChanged = m_MapDifficultyCatalog.PollDdnetRequests(Now);
	DifficultyChanged |= m_MapDifficultyCatalog.PollAxiomRequests(GameClient()->m_QmAxiomScores.OpenApiBudget(), Now);
	if(DifficultyChanged && ServerBrowser()->GetSortColumn() == IServerBrowser::SORT_DIFFICULTY)
	{
		if(auto *pBrowser = dynamic_cast<CServerBrowser *>(ServerBrowser()))
			pBrowser->RequestResort();
	}
	if((m_MapDifficultyCatalog.DdnetCacheDirty() || m_MapDifficultyCatalog.AxiomCacheDirty()) && Now >= m_NextDifficultySave)
	{
		// 多个房间连续返回时合并落盘，写入失败则保留内存数据等待重试。
		m_NextDifficultySave = Now + 10 * time_freq();
		if(m_MapDifficultyCatalog.DdnetCacheDirty() && !m_MapDifficultyCatalog.SaveDdnetCache(Storage()))
			log_warn("map_difficulty", "could not save DDNet map difficulty cache");
		if(m_MapDifficultyCatalog.AxiomCacheDirty() && !m_MapDifficultyCatalog.SaveAxiomCache(Storage()))
			log_warn("map_difficulty", "could not save Axiom map difficulty cache");
	}

	// QmClient: 游戏中菜单关闭时的空闲帧，提前完成 ESC 文本 plan 收集与预建
	// （operation 固定为 ingame_esc_open 以命中打开时的缓存），避免打开时同步
	// 收集造成 20ms 尖峰。放在 OnUpdate 而非 OnRender，遵守“预建与可见渲染分离”
	// 契约（qmclient_monitoring_text_runtime_contract_test）。
	if(!IsActive() && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		PrebuildSettingsMenuTextPool(2, "target_settings", "ingame_esc_open");

	// 加载阶段只给固定步数，不保证全量设置文本都建完。菜单打开且空闲时继续用
	// 当前帧刷新率余量补齐，避免用户稍后首次进入设置或切页时在可见帧集中构建。
	// 首屏/切页的可见页容器在 OnUpdate 补齐，Render 只负责绘制。否则容器被
	// 引擎侧失效后，第一帧会在可见路径里同步重建整页文字。
	if((ClientState == IClient::STATE_OFFLINE || ClientState == IClient::STATE_ONLINE) &&
		IsSettingsPageActive() && !Ui()->RenderOnly() &&
		(m_MenuOpenFrame <= 2 || m_SettingsTextVisibleLatencyActive))
		PrebuildVisibleSettingsMenuTextPool(64);
	const bool ScrollInputActive =
		Input()->KeyPress(KEY_MOUSE_WHEEL_UP) ||
		Input()->KeyPress(KEY_MOUSE_WHEEL_DOWN) ||
		Input()->KeyPress(KEY_MOUSE_WHEEL_LEFT) ||
		Input()->KeyPress(KEY_MOUSE_WHEEL_RIGHT);
	const SQmPerformanceMetrics &Performance = GameClient()->m_QmMonitoring.Snapshot().m_Performance;
	const float TextPrewarmBudgetMs = QmMenuTextBackgroundBudgetMs(MenuTextTargetFrameMs(Graphics()), MenuTextCpuMsAverage(Client(), Performance), MenuTextCpuMsP95(Client(), Performance));
	const bool IdlePrewarmAllowed = (ClientState == IClient::STATE_OFFLINE || ClientState == IClient::STATE_ONLINE) &&
					QmMenuTextIdlePrewarmAllowed(IsActive(), m_Popup != POPUP_NONE, Ui()->ActiveItem() != nullptr,
						CLineInput::GetActiveInput() != nullptr, GameClient()->m_KeyBinder.IsActive(), Ui()->IsPopupOpen(), ScrollInputActive);
	if(PerfDebugEnabled() && (ClientState == IClient::STATE_OFFLINE || ClientState == IClient::STATE_ONLINE))
	{
		++m_QmTextPrewarmWindowAttempts;
		if(!IdlePrewarmAllowed)
			++m_QmTextPrewarmWindowSkippedNotIdle;
		else if(TextPrewarmBudgetMs <= 0.0f)
			++m_QmTextPrewarmWindowSkippedNoHeadroom;
	}
	if(IdlePrewarmAllowed)
	{
		// 字形光栅化走 worker；即使当前没有主线程余量，也可以只做一次很小的
		// 队列推进，让后续容器预建有东西可消费，而不是等空闲预算重新变正。
		if(TextRender()->QmGlyphWorkerPendingCount() == 0)
			PrewarmSettingsTextGlyphs(1, 64);
		if(TextPrewarmBudgetMs > 0.0f)
			PrebuildSettingsMenuTextPool(8, "target_settings", "settings_open");
	}
}

void CMenus::OnRender()
{
	qm_ui_undo::SetPageKey(qm_ui_undo::HashPageContext(TooltipContext()));
	if(!Ui()->RenderOnly())
		m_MenuHitRegions.Reset();
	m_BrowserColumnResizeCursor = false;
	PumpDemoScreenshotWatermark();
	// 引擎侧（Windows 双击 .poses、poses_open 命令）缺少地图时留下的请求：
	// 转成地图选择弹窗，玩家选好地图后再走同一条 poses_open。
	{
		const char *pPendingPoseMap = Client()->PendingPoseMapPath();
		if(pPendingPoseMap[0] != '\0')
		{
			char aPosesPath[IO_MAX_PATH_LENGTH];
			str_copy(aPosesPath, pPendingPoseMap, sizeof(aPosesPath));
			Client()->ClearPendingPoseMapPath();
			// 已经在选地图时不要重开，否则会把玩家刚输入的内容清掉。
			if(!m_QmPoseMap.m_Selection.Active())
				QmRequestPoseMap(aPosesPath, qm_pose_map::EAction::OPEN);
		}
	}
	m_TranslateProbe.AdvanceFrame();
	if(GameClient()->m_TClient.m_UpdatePopupRequested && m_MenuActive && m_Popup == POPUP_NONE)
	{
		GameClient()->m_TClient.m_UpdatePopupRequested = false;
		ShowQmUpdatePopup();
	}
	CPerfTimer FrameTimer;
	// 文本运行汇总必须每帧结算；菜单关闭时 OnRender 会在下方的空闲预热分支
	// 提前返回，放在函数末尾会让在线游戏期间完全失去 text_runtime_summary。
	{
		CPerfTimer StageTimer;
		TextRender()->FlushQmTextRuntimeBudgetLog();
		LogPerfStage(Client(), "telemetry_flush", StageTimer.ElapsedMs());
	}
	m_QmMapUpload.Poll();

	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		SetActive(true);

	if(Client()->State() == IClient::STATE_ONLINE && GameClient()->m_ServerMode == CGameClient::SERVERMODE_PUREMOD)
	{
		Client()->Disconnect();
		SetActive(true);
		// 被动断开要说明原因，但不该再挡一层模态：用警告提示。
		qm_ui::Toast(EQmToastKind::WARNING, Localize("The server is running a non-standard tuning on a pure game type."));
	}

	// 滑出收尾：轨道自然收敛后才真正关闭。动画期间 IsActive() 仍为 true，
	// 菜单继续逐帧绘制（位置由轨道带着往屏幕外走），输入已在 OnInput/OnCursorMove 里让出。
	if(m_MenuClosing && (MenuSlideSettled(GameClient()->UiRuntimeV2()->AnimRuntime()) || time_get() > m_MenuCloseDeadline))
		SetActive(false);

	if(!IsActive())
	{
		m_SettingsCardDeckDisplayState.LeaveSettings();
		if(!GameClient()->m_GameConsole.IsActive() && Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE))
		{
			if(Client()->State() == IClient::STATE_ONLINE)
			{
				StartSettingsPerfFixedWindow("ingame_esc_open", "online", GamePageName(m_GamePage), "none", 30);
				m_IngameEscOpenFrame = Client()->PerfFrame();
				m_IngameServerInfoBackgroundPrepareRequested = true;
			}
			SetActive(true);
		}
		else if(Client()->State() != IClient::STATE_DEMOPLAYBACK && !GameClient()->ReplaySessionStatus().ViewMode())
		{
			if(!GameClient()->m_GameConsole.IsActive())
				Ui()->ClearHotkeys();
			// QmClient: 菜单关闭时的空闲帧预热“最近缺失字形”（每帧少量，约 2ms），
			// 把下次打开菜单时的字形光栅化成本提前摊掉，不影响渲染完整性。
			constexpr int GLYPH_IDLE_PREWARM_PER_FRAME = 8;
			const auto &StaticBatches = m_SettingsMenuTextGlyphDemand.PrewarmBatches();
			const bool StaticGlyphPrewarmReady = m_SettingsMenuTextGlyphDemandPrepared &&
							     (StaticBatches.empty() || m_SettingsMenuTextGlyphBatchCursor >= StaticBatches.size());
			// 静态 UI 需求表未完成时，最近 miss 缓存不得抢在全局字形需求之前
			// 占用光栅化预算；这能避免个人聊天/皮肤偏好污染设置页首屏覆盖。
			if(StaticGlyphPrewarmReady)
				TextRender()->QmPrewarmRecentGlyphs(GLYPH_IDLE_PREWARM_PER_FRAME);
			return;
		}
	}

	// 在线控制层让出输入时结束拖动，恢复拖动前的播放状态。
	if(!GameClient()->m_GameConsole.IsActive() && GameClient()->ReplaySessionStatus().ViewMode() && !GameClient()->m_Spectator.PlaybackControlsActive() && Ui()->CheckActiveItem(&m_DemoSeekBarId))
	{
		if(!m_PausedBeforeSeeking)
			GameClient()->m_RankGhost.ViewPlayer()->Unpause();
		Ui()->SetActiveItem(nullptr);
	}
	const bool ConsoleOwnsUi = GameClient()->m_GameConsole.IsActive();
	if(ConsoleOwnsUi)
		Ui()->BeginBackgroundRender();
	else
		Ui()->StartCheck();
	UpdateColors();

	{
		CPerfTimer StageTimer;
		if(!ConsoleOwnsUi)
			Ui()->Update();
		LogPerfStage(Client(), "ui_update", StageTimer.ElapsedMs());
	}
	if(m_DemoTouchSeeking && (!Ui()->IsActiveItem(&m_DemoSeekBarId) || !Ui()->MouseButton(0) || ConsoleOwnsUi || !Ui()->Enabled()))
	{
		// 中断会先清除 UI active；独立结束拖动会话，恢复拖动前的播放状态。
		m_DemoTouchSeeking = false;
		if((Client()->State() == IClient::STATE_DEMOPLAYBACK || GameClient()->ReplaySessionStatus().ViewMode()) && !m_PausedBeforeSeeking)
			PlaybackPlayer()->Unpause();
		if(Ui()->IsActiveItem(&m_DemoSeekBarId))
			Ui()->SetActiveItem(nullptr);
	}

	if(IsActive())
		Ui()->DoBackButton();

	{
		CPerfTimer StageTimer;
		Render();
		QmFinishFavoriteMapNoteFrame(*Ui(), GameClient()->m_TClient);
		LogPerfStage(Client(), "render_body", StageTimer.ElapsedMs());
	}

	{
		CPerfTimer StageTimer;
		DrainMenuTextContainerBuildRequests();
		LogPerfStage(Client(), "menu_text_runtime_drain", StageTimer.ElapsedMs());
	}

	{
		CPerfTimer StageTimer;
		if(IsActive() && Client()->State() == IClient::STATE_ONLINE)
		{
			if(m_GamePage == PAGE_SERVER_INFO)
				DrainIngameUiTextRuntime(true);
			else if(m_IngameServerInfoBackgroundPrepareRequested && Client()->PerfFrame() > m_IngameEscOpenFrame)
			{
				// QmClient: 细分计时，定位 ESC 打开时 drain 20ms+ 尖峰的来源（非字形光栅化）
				{
					CPerfTimer PrepareTimer;
					PrepareIngameServerInfoTextRuntime();
					LogPerfStage(Client(), "ingame_server_info_prepare", PrepareTimer.ElapsedMs());
				}
				if(!m_SnapshotTextPending.empty())
				{
					CPerfTimer SnapshotTimer;
					DrainIngameUiSnapshotTextRuntime();
					LogPerfStage(Client(), "ingame_snapshot_text_drain", SnapshotTimer.ElapsedMs());
				}
				else
				{
					CPerfTimer UiTextTimer;
					DrainIngameUiTextRuntime(false);
					LogPerfStage(Client(), "ingame_ui_text_drain", UiTextTimer.ElapsedMs());
				}
				m_IngameServerInfoBackgroundPrepareRequested = !m_SnapshotTextPending.empty() || m_IngameMotdParagraphCache.m_Pending;
			}
			else
				DrainIngameUiSnapshotTextRuntime();
		}
		else
		{
			DrainIngameUiSnapshotTextRuntime();
		}
		LogPerfStage(Client(), "ingame_text_runtime_drain", StageTimer.ElapsedMs());
	}

	if(IsActive() || GameClient()->m_Spectator.PlaybackControlsActive() || QmPoseMapPopupOpen() || QmPoseHudActive() ||
		(GameClient()->ReplaySessionStatus().ViewMode() && OnlineReplayPopupActive()))
	{
		CPerfTimer StageTimer;
		if(IsActive())
			Ui()->RenderBackButton();
		if(!QmUiMobilePlatform() && !GameClient()->m_GameConsole.IsActive() && (IsActive() || GameClient()->m_Spectator.PlaybackControlsActive() || QmPoseMapPopupOpen() || QmPoseHudActive()))
		{
			if(m_BrowserColumnResizeCursor && !Ui()->IsPopupOpen())
				RenderTools()->RenderResizeCursor(Ui()->MousePos(), 18.0f);
			else
				RenderTools()->RenderCursor(Ui()->MousePos(), 24.0f);
		}
		LogPerfStage(Client(), "cursor_render", StageTimer.ElapsedMs());
	}

	// render debug information
	if(g_Config.m_Debug)
		Ui()->DebugRender(2.0f, Ui()->Screen()->h - 12.0f);

	if(ConsoleOwnsUi)
		Ui()->EndBackgroundRender();
	else
	{
		// ESC 在任何时刻都立刻生效、并且可以中途折返：
		// 打开中按下 → 立刻转成收起；收起中按下 → 立刻从当前位置弹回打开态。
		// 两者都只改轨道目标（REPLACE 从当前值续接），不重置起点，所以狂按也不会跳帧。
		if(!m_BindEditorWorkspaceActive && Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE))
		{
			if(m_MenuClosing)
			{
				m_MenuClosing = false;
				m_MenuCloseResetGate.Cancel();
				StartMenuSlide(GameClient(), Ui(), 0.0f, false);
			}
			else
			{
				BeginMenuClose();
			}
		}
		// 点击面板外空白：本帧 HotItem 已由绘制算出，此刻判定才是「点到了什么」的真相。
		if(m_MenuOutsideClickPending)
		{
			m_MenuOutsideClickPending = false;
			const vec2 ClickPos = Ui()->MousePos();
			const bool HadPopup = m_MenuOutsideClickHadPopup;
			m_MenuOutsideClickHadPopup = false;
			if(m_MenuActive && !m_MenuClosing && QmMenuOutsideClickShouldClose(ClickPos, Ui()->HotItem() != nullptr, m_MenuHitRegions, HadPopup))
				BeginMenuClose();
		}
		Ui()->FinishCheck();
		Ui()->ClearHotkeys();
	}

	char aExtra[96];
	str_format(aExtra, sizeof(aExtra), "state=%s active=%d", ClientStateName(Client()->State()), IsActive() ? 1 : 0);
	LogPerfStage(Client(), "menus_onrender_total", FrameTimer.ElapsedMs(), false, aExtra);
}

void CMenus::UpdateColors()
{
	ms_GuiColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_UiColor, true));

	ms_ColorTabbarInactiveOutgame = MenuUiColorSurface(0.45f, 0.16f);
	ms_ColorTabbarActiveOutgame = MenuUiColorSurface(0.70f, 0.16f);
	ms_ColorTabbarHoverOutgame = MenuUiColorSurface(0.62f, 0.20f);

	ms_ColorTabbarInactiveIngame = MenuUiColorSurface(0.45f, 0.16f);
	ms_ColorTabbarActiveIngame = MenuUiColorSurface(0.70f, 0.16f);
	ms_ColorTabbarHoverIngame = MenuUiColorSurface(0.62f, 0.20f);
}

void CMenus::RenderBackgroundLayer()
{
	if(Ui()->BackgroundFrameBegun())
		return;
	// 菜单背景原先在 Ui()->MapScreen() 之后绘制。现在提前到组件循环边界，
	// 必须显式恢复 UI 屏幕映射，否则会沿用世界/HUD 留下的投影，背景图会偏移。
	Ui()->MapScreen();
	// 上一帧 UI 可能留下未关闭的窄裁剪区；不清除会把菜单背景裁成左侧一条。
	Ui()->ResetClipState();
	const IClient::EClientState ClientState = Client()->State();
	UpdateColors();
	if(ClientState == IClient::STATE_ONLINE || ClientState == IClient::STATE_DEMOPLAYBACK)
	{
		ms_ColorTabbarInactive = ms_ColorTabbarInactiveIngame;
		ms_ColorTabbarActive = ms_ColorTabbarActiveIngame;
		ms_ColorTabbarHover = ms_ColorTabbarHoverIngame;
		return;
	}

	ms_ColorTabbarInactive = ms_ColorTabbarInactiveOutgame;
	ms_ColorTabbarActive = ms_ColorTabbarActiveOutgame;
	ms_ColorTabbarHover = ms_ColorTabbarHoverOutgame;
	if(m_BindEditorWorkspaceActive && !BindEditorWorkspaceUsesMenuBackground())
		return;
	if(!GameClient()->m_MenuBackground.Render())
		RenderBackground();
}

void CMenus::RenderBackground()
{
	const float ScreenHeight = 300.0f;
	const float ScreenWidth = ScreenHeight * Graphics()->ScreenAspect();
	Graphics()->MapScreen(0.0f, 0.0f, ScreenWidth, ScreenHeight);

	// render background color
	Graphics()->TextureClear();
	Graphics()->QuadsBegin();
	Graphics()->SetColor(ms_GuiColor.WithAlpha(1.0f));
	const IGraphics::CQuadItem BackgroundQuadItem = IGraphics::CQuadItem(0, 0, ScreenWidth, ScreenHeight);
	Graphics()->QuadsDrawTL(&BackgroundQuadItem, 1);
	Graphics()->QuadsEnd();

	// 空菜单地图即显式的 "(none)" 主题。DDNet 默认棋盘格为黑色，
	// 在黑色 UI 颜色上不可见；保留同一程序化图案但改用对比色。
	const bool NoMenuTheme = g_Config.m_ClMenuMap[0] == '\0';
	const float GuiLuminance = (ms_GuiColor.r + ms_GuiColor.g + ms_GuiColor.b) / 3.0f;
	const ColorRGBA CheckerColor = NoMenuTheme ? (GuiLuminance < 0.5f ? ColorRGBA(1.0f, 1.0f, 1.0f, 0.10f) : ColorRGBA(0.0f, 0.0f, 0.0f, 0.10f)) : ColorRGBA(0.0f, 0.0f, 0.0f, 0.045f);

	// render the tiles
	Graphics()->TextureClear();
	Graphics()->QuadsBegin();
	Graphics()->SetColor(CheckerColor);
	const float Size = 15.0f;
	const float OffsetTime = std::fmod(GameClient()->GlobalTimeOrZero() * 0.15f, 2.0f);
	IGraphics::CQuadItem aCheckerItems[64];
	size_t NumCheckerItems = 0;
	const int NumItemsWidth = std::ceil(ScreenWidth / Size);
	const int NumItemsHeight = std::ceil(ScreenHeight / Size);
	for(int y = -2; y < NumItemsHeight; y++)
	{
		for(int x = 0; x < NumItemsWidth + 4; x += 2)
		{
			aCheckerItems[NumCheckerItems] = IGraphics::CQuadItem((x - 2 * OffsetTime + (y & 1)) * Size, (y + OffsetTime) * Size, Size, Size);
			NumCheckerItems++;
			if(NumCheckerItems == std::size(aCheckerItems))
			{
				Graphics()->QuadsDrawTL(aCheckerItems, NumCheckerItems);
				NumCheckerItems = 0;
			}
		}
	}
	if(NumCheckerItems != 0)
		Graphics()->QuadsDrawTL(aCheckerItems, NumCheckerItems);
	Graphics()->QuadsEnd();

	// render border fade
	Graphics()->TextureSet(m_TextureBlob);
	Graphics()->QuadsBegin();
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
	const IGraphics::CQuadItem BlobQuadItem = IGraphics::CQuadItem(-100, -100, ScreenWidth + 200, ScreenHeight + 200);
	Graphics()->QuadsDrawTL(&BlobQuadItem, 1);
	Graphics()->QuadsEnd();

	// restore screen
	Ui()->MapScreen();
}

int CMenus::DoButton_CheckBox_Tristate(const void *pId, const char *pText, TRISTATE Checked, const CUIRect *pRect)
{
	switch(Checked)
	{
	case TRISTATE::NONE:
		return DoButton_CheckBox_Common_WithLabelElement(pId, pText, "", pRect, BUTTONFLAG_LEFT, nullptr, true, -1.0f, true);
	case TRISTATE::SOME:
		return DoButton_CheckBox_Common_WithLabelElement(pId, pText, "O", pRect, BUTTONFLAG_LEFT, nullptr, true, -1.0f, true);
	case TRISTATE::ALL:
		return DoButton_CheckBox_Common_WithLabelElement(pId, pText, "X", pRect, BUTTONFLAG_LEFT, nullptr, true, -1.0f, true);
	default:
		dbg_assert_failed("Invalid tristate. Checked: %d", static_cast<int>(Checked));
	}
}

int CMenus::MenuImageScan(const char *pName, int IsDir, int DirType, void *pUser)
{
	const char *pExtension = ".png";
	CMenuImage MenuImage;
	CMenus *pSelf = static_cast<CMenus *>(pUser);
	if(IsDir || !str_endswith(pName, pExtension) || str_length(pName) - str_length(pExtension) >= (int)sizeof(MenuImage.m_aName))
		return 0;

	char aPath[IO_MAX_PATH_LENGTH];
	str_format(aPath, sizeof(aPath), "menuimages/%s", pName);

	CImageInfo Info;
	if(!pSelf->Graphics()->LoadPng(Info, aPath, DirType))
	{
		char aError[IO_MAX_PATH_LENGTH + 64];
		str_format(aError, sizeof(aError), "Failed to load menu image from '%s'", aPath);
		log_error("menus", "%s", aError);
		return 0;
	}
	if(Info.m_Format != CImageInfo::FORMAT_RGBA)
	{
		Info.Free();
		char aError[IO_MAX_PATH_LENGTH + 64];
		str_format(aError, sizeof(aError), "Failed to load menu image from '%s': must be an RGBA image", aPath);
		log_error("menus", "%s", aError);
		return 0;
	}

	MenuImage.m_OrgTexture = pSelf->Graphics()->LoadTextureRaw(Info, 0, aPath);

	ConvertToGrayscale(Info);
	MenuImage.m_GreyTexture = pSelf->Graphics()->LoadTextureRawMove(Info, 0, aPath);

	str_truncate(MenuImage.m_aName, sizeof(MenuImage.m_aName), pName, str_length(pName) - str_length(pExtension));
	pSelf->m_vMenuImages.push_back(MenuImage);

	pSelf->RenderLoading(Localize("Loading DDNet Client"), Localize("Loading menu images"), 0);

	return 0;
}

const CMenus::CMenuImage *CMenus::FindMenuImage(const char *pName)
{
	for(auto &Image : m_vMenuImages)
		if(str_comp(Image.m_aName, pName) == 0)
			return &Image;
	return nullptr;
}

void CMenus::MenuImageTextures(const char *pName, IGraphics::CTextureHandle *pIdle, IGraphics::CTextureHandle *pHover)
{
	const CMenuImage *pImage = pName == nullptr ? nullptr : FindMenuImage(pName);
	if(pIdle != nullptr)
		*pIdle = pImage != nullptr ? pImage->m_GreyTexture : IGraphics::CTextureHandle();
	if(pHover != nullptr)
		*pHover = pImage != nullptr ? pImage->m_OrgTexture : IGraphics::CTextureHandle();
}

float CMenus::MenuButtonLabelSize(const CUIRect &Rect, float FontFactor) const
{
	const CUIRect Text = MenuButtonTextRect(&Rect, FontFactor, 0.0f);
	return Text.h * CUi::ms_FontmodHeight;
}

void CMenus::SetMenuPage(int NewPage)
{
	if(NewPage != PAGE_DEMOS && m_ScreenshotEditor.IsOpen())
		m_ScreenshotEditor.Close(this);
	const int OldPage = m_MenuPage;
	if(OldPage != NewPage)
	{
		Ui()->CancelTouchInput();
		MarkMenuInteraction();
	}
	if(OldPage == PAGE_SETTINGS && NewPage != PAGE_SETTINGS)
	{
		ReleaseQmClientSettingsSearchInput();
	}
	if(PerfDebugEnabled() && OldPage != NewPage)
	{
		char aPayload[160];
		str_format(aPayload, sizeof(aPayload), "event=page_switch from=%s to=%s dur_ms=%.3f source=menu_page_switch", MenuPageName(OldPage), MenuPageName(NewPage), 0.0);
		QmPerfLogPayload("perf/interaction", aPayload, Client());
	}
	m_MenuPage = NewPage;
	auto IsBrowserPage = [](int Page) {
		return (Page >= PAGE_INTERNET && Page <= PAGE_FAVORITE_COMMUNITY_5) || Page == PAGE_FAVORITE_MAPS;
	};
	// 统计数据是收藏地图工作区里的第 4 个页签，两者共用同一条页签条和同一块面板。
	// 在这两页之间切换时页面内容原位替换，不做整页位移，也不重放背景运镜。
	auto IsMapWorkspacePage = [](int Page) {
		return Page == PAGE_FAVORITE_MAPS || Page == PAGE_STATS;
	};
	const bool SameMapWorkspace = IsMapWorkspacePage(OldPage) && IsMapWorkspacePage(NewPage) && OldPage != NewPage;
	const bool OldIsBrowser = IsBrowserPage(OldPage);
	const bool NewIsBrowser = IsBrowserPage(NewPage);
	// 服务器列表的入场由浏览器内容区统一处理，保持外层菜单的布局坐标。
	const bool NewHasServerList = NewIsBrowser && NewPage != PAGE_FAVORITE_MAPS;
	if(OldPage != NewPage && !NewHasServerList && !(OldIsBrowser && NewIsBrowser) && !SameMapWorkspace)
	{
		m_MenuPageTransitionDirection = ResolveUiSwitchDirection(GameClient()->UiRuntimeV2()->AnimRuntime(), UiAnimNodeKey("menu_page_switch"), m_MenuPageTransitionDirection, NewPage > OldPage ? 1.0f : -1.0f);
		TriggerUiSwitchAnimation(UiAnimNodeKey("menu_page_switch"), MENU_SWITCH_DURATION);
	}
	else
	{
		m_MenuPageTransitionDirection = 0.0f;
	}
	if(OldPage != NewPage && NewIsBrowser)
	{
		m_BrowserPageChangeSeq++;
	}
	if(NewIsBrowser)
	{
		g_Config.m_UiPage = NewPage;
		bool ForceRefresh = false;
		if(m_ForceRefreshLanPage && NewPage == PAGE_LAN)
		{
			ForceRefresh = true;
			m_ForceRefreshLanPage = false;
		}
		if(OldPage != NewPage || ForceRefresh)
		{
			if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK && m_MenuOpenFrame < 2)
			{
				m_BrowserRefreshPending = true;
				m_BrowserRefreshPendingForce = m_BrowserRefreshPendingForce || ForceRefresh;
			}
			else
				RefreshBrowserTab(ForceRefresh);
		}
	}
	if(OldPage != NewPage && NewPage == PAGE_SETTINGS)
	{
		m_SettingsPerfLastPage = -1;
		m_SettingsPerfLastTClientTab = -1;
		m_SettingsPerfLastQmClientTab = -1;
		const std::string PageName = SettingsPageCacheKey(g_Config.m_UiSettingsPage, -1);
		StartSettingsPerfFixedWindow("settings_open", "offline", PageName.c_str(), "none", 30);
		BeginSettingsTextVisibleLatencyProbe("menu_open");
	}
	else if(OldPage == PAGE_SETTINGS && NewPage != PAGE_SETTINGS)
	{
		m_SettingsPerfLastPage = -1;
		m_SettingsPerfLastTClientTab = -1;
		m_SettingsPerfLastQmClientTab = -1;
		DeactivateSettingsTextVisibleLatencyProbe();
	}
}

void CMenus::SetGamePage(int NewPage)
{
	// "Unfinished maps" is no longer exposed in navigation.
	if(NewPage == PAGE_UNFINISHED_MAPS)
		NewPage = PAGE_GAME;

	const int OldPage = m_GamePage;
	if(OldPage != NewPage)
		MarkMenuInteraction();
	// 统计数据只是「浏览」页里的临时子页，离开该页时收起，避免下次进入浏览页
	// 仍停在统计页而看不到服务器列表。
	if(OldPage == PAGE_NETWORK && NewPage != PAGE_NETWORK && m_MenuPage == PAGE_STATS)
		SetMenuPage(g_Config.m_UiPage);
	if(PerfDebugEnabled() && OldPage != NewPage)
	{
		char aPayload[160];
		str_format(aPayload, sizeof(aPayload), "event=page_switch from=%s to=%s dur_ms=%.3f source=game_page_switch", GamePageName(OldPage), GamePageName(NewPage), 0.0);
		QmPerfLogPayload("perf/interaction", aPayload, Client());
	}
	m_GamePage = NewPage;
	if(OldPage != NewPage)
	{
		m_GamePageTransitionDirection = ResolveUiSwitchDirection(GameClient()->UiRuntimeV2()->AnimRuntime(), UiAnimNodeKey("game_page_switch"), m_GamePageTransitionDirection, NewPage > OldPage ? 1.0f : -1.0f);
		TriggerUiSwitchAnimation(UiAnimNodeKey("game_page_switch"), MENU_SWITCH_DURATION);
	}
	else
	{
		m_GamePageTransitionDirection = 0.0f;
	}
	if(OldPage != NewPage && NewPage == PAGE_SETTINGS)
	{
		m_SettingsPerfLastPage = -1;
		m_SettingsPerfLastTClientTab = -1;
		m_SettingsPerfLastQmClientTab = -1;
		const std::string PageName = SettingsPageCacheKey(g_Config.m_UiSettingsPage, -1);
		StartSettingsPerfFixedWindow("settings_open", "online", PageName.c_str(), "none", 30);
		BeginSettingsTextVisibleLatencyProbe("menu_open");
	}
	else if(OldPage != NewPage && NewPage == PAGE_SERVER_INFO)
	{
		m_IngameServerInfoBackgroundPrepareRequested = false;
		StartSettingsPerfFixedWindow("ingame_server_info", "online", "game", "server_info", 30);
	}
	else if(OldPage == PAGE_SETTINGS && NewPage != PAGE_SETTINGS)
	{
		m_SettingsPerfLastPage = -1;
		m_SettingsPerfLastTClientTab = -1;
		m_SettingsPerfLastQmClientTab = -1;
		DeactivateSettingsTextVisibleLatencyProbe();
	}
}

void CMenus::RefreshBrowserTab(bool Force)
{
	// A direct refresh consumes any deferred refresh request. Without clearing
	// this state, a page switch during the first two menu frames can refresh
	// immediately and then refresh again on the deferred frame.
	m_BrowserRefreshPending = false;
	m_BrowserRefreshPendingForce = false;
	CPerfTimer Timer;
	if(g_Config.m_UiPage == PAGE_INTERNET)
	{
		if(Force || ServerBrowser()->GetCurrentType() != IServerBrowser::TYPE_INTERNET)
		{
			if(Force || ServerBrowser()->GetCurrentType() == IServerBrowser::TYPE_LAN)
			{
				Client()->RequestDDNetInfo();
			}
			ServerBrowser()->Refresh(IServerBrowser::TYPE_INTERNET);
			UpdateCommunityCache(true);
		}
	}
	else if(g_Config.m_UiPage == PAGE_LAN)
	{
		if(Force || ServerBrowser()->GetCurrentType() != IServerBrowser::TYPE_LAN)
		{
			ServerBrowser()->Refresh(IServerBrowser::TYPE_LAN);
			UpdateCommunityCache(true);
		}
	}
	else if(g_Config.m_UiPage == PAGE_FAVORITES)
	{
		if(Force || ServerBrowser()->GetCurrentType() != IServerBrowser::TYPE_FAVORITES)
		{
			if(Force || ServerBrowser()->GetCurrentType() == IServerBrowser::TYPE_LAN)
			{
				Client()->RequestDDNetInfo();
			}
			ServerBrowser()->Refresh(IServerBrowser::TYPE_FAVORITES);
			UpdateCommunityCache(true);
		}
	}
	else if(g_Config.m_UiPage >= PAGE_FAVORITE_COMMUNITY_1 && g_Config.m_UiPage <= PAGE_FAVORITE_COMMUNITY_5)
	{
		const int BrowserType = g_Config.m_UiPage - PAGE_FAVORITE_COMMUNITY_1 + IServerBrowser::TYPE_FAVORITE_COMMUNITY_1;
		if(Force || ServerBrowser()->GetCurrentType() != BrowserType)
		{
			if(Force || ServerBrowser()->GetCurrentType() == IServerBrowser::TYPE_LAN)
			{
				Client()->RequestDDNetInfo();
			}
			ServerBrowser()->Refresh(BrowserType);
			UpdateCommunityCache(true);
		}
	}

	char aExtra[128];
	str_format(aExtra, sizeof(aExtra), "page=%s force=%d current_type=%d", MenuPageName(g_Config.m_UiPage), Force ? 1 : 0, ServerBrowser()->GetCurrentType());
	LogPerfStage(Client(), "refresh_browser_tab", Timer.ElapsedMs(), Force, aExtra);
}

void CMenus::ForceRefreshLanPage()
{
	m_ForceRefreshLanPage = true;
}

void CMenus::SetShowStart(bool ShowStart)
{
	if(m_ShowStart != ShowStart)
		MarkMenuInteraction();
	m_ShowStart = ShowStart;
}

void CMenus::ShowQuitPopup(bool InstallUpdate)
{
	// 显式「退出并安装」和普通退出共用同一个确认框（未保存地图、触控编辑都要照常拦），
	// 但确认后要绕过 qm_update_install_on_exit 直接安装，所以意图跟着弹窗走。
	m_QuitInstallsUpdate = InstallUpdate && GameClient()->m_TClient.QmClientUpdateStatus() == EQmClientUpdateStatus::READY;
	m_Popup = POPUP_QUIT;
}

void CMenus::ShowQmUpdatePopup()
{
	MarkMenuInteraction();
	m_QmUpdateScrollReset = true;
	m_QmUpdatePopupState = -1;
	auto &Update = GameClient()->m_TClient;
	if(ShouldStartQmClientUpdateCheckOnOpen(Update.m_QmClientUpdateCheckAttempted, Update.IsUpdateChecking() || Update.IsUpdateDownloading(), Update.m_UpdateReady, Update.m_UpdateInstallerStarted))
		Update.RequestQmClientUpdateCheck();
	m_Popup = POPUP_QM_UPDATE;
}

void CMenus::ShowQmNewFeaturesPopup()
{
	MarkMenuInteraction();
	m_QmNewFeaturesScrollReset = true;
	m_Popup = POPUP_QM_NEW_FEATURES;
}

void CMenus::JoinTutorial()
{
	m_JoinTutorial.m_Queued = true;
	m_JoinTutorial.m_Status = CJoinTutorial::EStatus::REFRESHING;
	m_JoinTutorial.m_TryRefresh = false;
	m_JoinTutorial.m_TriedRefresh = false;
	m_JoinTutorial.m_LocalServerState = CJoinTutorial::ELocalServerState::NOT_TRIED;
	m_JoinTutorial.m_StateChange = time_get_nanoseconds();
}
