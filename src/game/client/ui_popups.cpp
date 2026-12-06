/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "QmUi/QmAnimResolve.h"
#include "QmUi/QmDropdown.h"
#include "QmUi/QmPopupPointer.h"
#include "QmUi/QmPopupSource.h"
#include "QmUi/QmUiPerf.h"
#include "QmUi/SecondaryPanel.h"
#include "QmUi/UiButtons.h"
#include "QmUi/UiContainers.h"
#include "QmUi/UiForms.h"
#include "QmUi/UiSurface.h"
#include "QmUi/UiSurfaceText.h"
#include "QmUi/UiTag.h"
#include "QmUi/UiTheme.h"
#include "QmUi/UiTokens.h"
#include "components/qmclient/perf_logging.h"
#include "ui.h"
#include "ui_scrollregion.h"

#include <base/log.h>
#include <base/math.h>
#include <base/perf_timer.h>
#include <base/system.h>

#include <engine/client.h>
#include <engine/graphics.h>
#include <engine/input.h>
#include <engine/keys.h>
#include <engine/shared/config.h>

#include <game/client/qm_icon.h>
#include <game/localization.h>

#include <algorithm>
#include <cmath>
#include <new>
#include <stdexcept>
#include <type_traits>

namespace
{
	// 同一弹层的开合复用节点，透明度与几何分别继承各自的速度。
	constexpr uint64_t POPUP_ANIM_SCOPE = 0x9D1A7E5Bull;
	uint64_t PopupAnimKey(const SPopupMenuId *pId)
	{
		return BuildUiAnimNodeKey(POPUP_ANIM_SCOPE, reinterpret_cast<uint64_t>(pId));
	}

	bool TryResizePopupSelectionButtons(CUi::SSelectionPopupContext &Context)
	{
		try
		{
			Context.m_vButtonContainers.resize(Context.m_vEntries.size());
			return true;
		}
		catch(const std::bad_alloc &)
		{
		}
		catch(const std::length_error &)
		{
		}
		return false;
	}
}

SPopupMenuProperties CUi::SecondaryPanelProperties()
{
	return ui_widget::SecondaryPanelProperties();
}

const CUIRect *CUi::GetPopupMenuRect(const SPopupMenuId *pId) const
{
	const auto PopupMenuIt = std::find_if(m_vPopupMenus.begin(), m_vPopupMenus.end(), [pId](const SPopupMenu &PopupMenu) { return !PopupMenu.m_Closing && PopupMenu.m_pId == pId; });
	return PopupMenuIt == m_vPopupMenus.end() ? nullptr : &PopupMenuIt->m_Rect;
}

void CUi::ReservePopupCloseCallbacks(size_t PopupCount)
{
	const size_t Limit = m_vPopupCloseCallbacks.max_size();
	if(PopupCount > Limit - m_vPopupCloseCallbacks.size())
		throw std::length_error("popup close callbacks");
	const size_t Required = m_vPopupCloseCallbacks.size() + PopupCount;
	if(Required > m_vPopupCloseCallbacks.capacity())
	{
		const size_t Capacity = m_vPopupCloseCallbacks.capacity();
		m_vPopupCloseCallbacks.reserve(std::max(Required, Capacity > Limit / 2 ? Limit : Capacity * 2));
	}
}

size_t CUi::QueuePopupCloseCallbacks(size_t FirstPopup) noexcept
{
	const size_t FirstCallback = m_vPopupCloseCallbacks.size();
	dbg_assert(m_vPopupCloseCallbacks.capacity() - FirstCallback >= m_vPopupMenus.size() - FirstPopup, "popup close storage was not prepared");
	for(size_t Index = FirstPopup; Index < m_vPopupMenus.size(); ++Index)
	{
		auto &Popup = m_vPopupMenus[Index];
		if(!Popup.m_Closing && Popup.m_pOnClosed)
			m_vPopupCloseCallbacks.emplace_back(std::move(Popup.m_pOnClosed));
	}
	return FirstCallback;
}

void CUi::InvokePopupCloseCallbacks(size_t FirstCallback) noexcept
{
	const size_t End = m_vPopupCloseCallbacks.size();
	for(size_t Index = FirstCallback; Index < End; ++Index)
	{
		// 句柄固定目标寿命，回调重入打开/关闭导致队列扩容也不会使正在执行的函数失效。
		const auto pCallback = m_vPopupCloseCallbacks[Index];
		try
		{
			(*pCallback)();
		}
		catch(...)
		{
			// 已逻辑关闭的批次仍需通知其余owner，失败回调不重放。
		}
	}
	const auto pClosedCallback = m_pPopupMenuClosedCallback;
	try
	{
		if(pClosedCallback)
			(*pClosedCallback)();
	}
	catch(...)
	{
	}
	// 全批回调及全局通知结束后才释放捕获对象；先移出再释放，析构重入时队列仍有效。
	while(m_vPopupCloseCallbacks.size() > FirstCallback)
	{
		auto pCallback = std::move(m_vPopupCloseCallbacks.back());
		m_vPopupCloseCallbacks.pop_back();
		pCallback.reset();
	}
}

void CUi::ResizePopupMenuDown(const SPopupMenuId *pId, float Height)
{
	for(auto &Popup : m_vPopupMenus)
		if(Popup.m_pId == pId && !Popup.m_Closing)
			Popup.m_Rect.h = std::clamp(Height, 0.0f, std::max(0.0f, Screen()->y + Screen()->h - Popup.m_Rect.y));
}

void CUi::DoPopupMenu(const SPopupMenuId *pId, float X, float Y, float Width, float Height, void *pContext, FPopupMenuFunction pfnFunc, const SPopupMenuProperties &Props)
{
	if(RenderOnly())
		return;
	const auto CaptureFocus = [this]() {
		SPopupFocus Focus = m_KeyboardFocus;
		if(CLineInput *pInput = CLineInput::GetActiveInput())
		{
			Focus.m_pItem = pInput;
			Focus.m_pTextInput = pInput;
			Focus.m_pPopupId = m_pTrackedTextPopupId;
			Focus.m_Source = m_TextInputSource;
		}
		else if(Focus.m_pItem == nullptr)
		{
			Focus.m_pItem = m_pLastActiveItem;
			Focus.m_pPopupId = m_pRenderingPopupId;
			Focus.m_Source.Assign(m_pInteractionContext, m_pInteractionCardId, PopupSourceFrame());
		}
		return Focus;
	};
	const auto SuspendFocus = [this]() {
		if(CLineInput *pActiveInput = CLineInput::GetActiveInput())
			pActiveInput->Deactivate();
		ReleaseTrackedTextInput();
		m_KeyboardFocus = {};
		m_PendingPopupFocus = {};
		m_pLastActiveItem = nullptr;
		SetActiveItem(nullptr);
		m_ActiveButtonLogicButton = -1;
	};
	FPopupMenuClosedCallback PreviousCallback;
	bool SuspendPopupFocus = false;
	bool NewPopup = false;
	// 回调复制、存储和动画准备失败时，不发布半初始化弹层或修改旧焦点。
	try
	{
		SPopupMenuProperties ResolvedProps = Props;
		// 三组件规约之「popup（动作展开菜单）」：调用方未显式配色（仍是旧默认
		// 黑底灰边）时，解析为统一下拉列表主题色——编辑器与客户端的裸
		// DoPopupMenu 调用点一次性接入设计语言；显式配色（二级面板、好友主题、
		// 下拉框等）不受影响。
		if(ResolvedProps.m_BackgroundColor == SPopupMenuProperties{}.m_BackgroundColor && ResolvedProps.m_BorderColor == SPopupMenuProperties{}.m_BorderColor)
		{
			const SUiTheme Theme = ResolveConfiguredDropdownListTheme();
			ResolvedProps.m_BackgroundColor = Theme.m_Surface;
			ResolvedProps.m_BorderColor = Theme.m_Border;
		}
		// 转场连续性默认启用，但受两重资格门控：
		// 1. 动效等级 qm_ui_motion_level == 0 时全局硬切（分级动效规约，
		//    各封装弹窗的局部门控同义，统一收口到此裁决）；
		// 2. 无动画运行时的环境（部分 UI 单测）没有轨道时钟，静默退化为硬切
		//    （转场已由引擎 ALPHA 轨道驱动，依赖运行时而非 IClient 时钟）。
		if(g_Config.m_QmUiMotionLevel <= 0 || QmAnimationRuntime() == nullptr)
			ResolvedProps.m_Animate = false;
		if(ResolvedProps.m_CenterInViewport)
		{
			// 居中模态弹层阻断底层滚动，动画开关保留调用方配置。
			ResolvedProps.m_BlockUnderlyingScroll = true;
		}
		if(ResolvedProps.m_CenterInViewport)
		{
			// 二级界面弹窗：在当前视口内居中，忽略调用点传入的锚定坐标；
			// 之后的 AutoReposition 仍兜底弹窗超出视口的情形。
			X = Screen()->x + (Screen()->w - Width) / 2.0f;
			Y = Screen()->y + (Screen()->h - Height) / 2.0f;
		}
		if(ResolvedProps.m_AutoReposition)
		{
			constexpr float Margin = SPopupMenu::POPUP_BORDER + SPopupMenu::POPUP_MARGIN;
			if(X + Width > Screen()->w - Margin)
				X = maximum<float>(X - Width, Margin);
			if(Y + Height > Screen()->h - Margin)
				Y = maximum<float>(Y - Height, Margin);
		}

		auto ExistingPopupMenu = std::find_if(m_vPopupMenus.begin(), m_vPopupMenus.end(), [pId](const SPopupMenu &PopupMenu) { return PopupMenu.m_pId == pId; });
		const bool Existing = ExistingPopupMenu != m_vPopupMenus.end();
		ReservePopupCloseCallbacks(m_vPopupMenus.size() + (Existing ? 0 : 1));
		std::shared_ptr<FPopupMenuClosedCallback> pOnClosed;
		if(ResolvedProps.m_OnClosed)
		{
			pOnClosed = Existing ? ExistingPopupMenu->m_pOnClosed : nullptr;
			if(!pOnClosed)
				pOnClosed = std::allocate_shared<FPopupMenuClosedCallback>(CBorrowedAllocator<FPopupMenuClosedCallback>(m_vPopupCloseCallbacks.get_allocator().Resource()));
		}
		static_assert(std::is_nothrow_move_constructible_v<SPopupMenu> && std::is_nothrow_move_assignable_v<SPopupMenu>);
		static_assert(std::is_nothrow_move_assignable_v<SPopupMenuProperties>);
		// 旧目标的析构可能重入UI；留到本次发布及焦点更新结束后再释放。
		if(Existing)
		{
			if(ExistingPopupMenu->m_pOnClosed)
				PreviousCallback = std::move(*ExistingPopupMenu->m_pOnClosed);
			if(pOnClosed)
			{
				*pOnClosed = std::move(ResolvedProps.m_OnClosed);
				ResolvedProps.m_OnClosed = nullptr;
			}
			ExistingPopupMenu->m_pOnClosed = std::move(pOnClosed);
			ExistingPopupMenu->m_Props = std::move(ResolvedProps);
			ExistingPopupMenu->m_Source.Assign(m_pInteractionContext, m_pInteractionCardId, PopupSourceFrame());
			ExistingPopupMenu->m_Rect = {X, Y, Width, Height};
			ExistingPopupMenu->m_pContext = pContext;
			ExistingPopupMenu->m_pfnFunc = pfnFunc;
			if(ExistingPopupMenu->m_Closing)
			{
				SPopupFocus Focus = CaptureFocus();
				if(m_KeyboardFocus.m_pItem == nullptr && CLineInput::GetActiveInput() == nullptr)
					Focus = ExistingPopupMenu->m_ReturnFocus;
				ExistingPopupMenu->m_ReturnFocus = ExistingPopupMenu->m_Props.m_ReturnFocus ? Focus : SPopupFocus{};
				ExistingPopupMenu->m_OpenedFrame = PopupSourceFrame();
				ExistingPopupMenu->m_Closing = false;
				ExistingPopupMenu->m_vExitLabels.clear();
				SuspendPopupFocus = ExistingPopupMenu->m_Props.m_BlockUnderlyingPointerInput;
			}
		}
		else
		{
			SPopupMenu Candidate{};
			if(pOnClosed)
			{
				*pOnClosed = std::move(ResolvedProps.m_OnClosed);
				ResolvedProps.m_OnClosed = nullptr;
			}
			Candidate.m_pOnClosed = std::move(pOnClosed);
			Candidate.m_pId = pId;
			Candidate.m_Props = std::move(ResolvedProps);
			Candidate.m_Source.Assign(m_pInteractionContext, m_pInteractionCardId, PopupSourceFrame());
			Candidate.m_ReturnFocus = Candidate.m_Props.m_ReturnFocus ? CaptureFocus() : SPopupFocus{};
			Candidate.m_OpenedFrame = PopupSourceFrame();
			Candidate.m_Rect = {X, Y, Width, Height};
			Candidate.m_pContext = pContext;
			Candidate.m_pfnFunc = pfnFunc;
			const bool BlockPointer = Candidate.m_Props.m_BlockUnderlyingPointerInput;
			if(Candidate.m_Props.m_Animate && QmAnimationRuntime() != nullptr)
			{
				const uint64_t NodeKey = PopupAnimKey(pId);
				QmAnimationRuntime()->SetValue(NodeKey, EUiAnimProperty::ALPHA, 0.0f);
				QmAnimationRuntime()->SetValue(NodeKey, EUiAnimProperty::SCALE, 0.0f);
			}
			m_vPopupMenus.push_back(std::move(Candidate));
			SuspendPopupFocus = BlockPointer;
			NewPopup = true;
		}
	}
	catch(...)
	{
		return;
	}
	if(SuspendPopupFocus)
	{
		SuspendFocus();
		if(NewPopup)
			SetHotItem(pId);
	}
}

void CUi::RenderPopupMenus()
{
	PruneInteractionSources(false);
	// 公共入口自行接入模糊链，聊天和编辑器无需逐个补接线。
	CUiScopedGaussianBlur PopupBlurScope(this);
	// 禁用弹层模糊时，背景和分隔线的半透明绘制也不能触发自动背板模糊。
	CUiScopedGaussianBlurSuppression PopupBlurSuppression(this, g_Config.m_QmGaussianBlur == 0);
	// 弹层沿用本帧在文字之前冻结的背景层；不能再捕获页面文字作为背板。
	m_RenderingPopupMenus = true;
	for(size_t i = 0; i < m_vPopupMenus.size(); ++i)
	{
		const SPopupMenu &PopupMenu = m_vPopupMenus[i];
		const SPopupMenuId *pId = PopupMenu.m_pId;

		// 出场动画中：逻辑已关闭，不参与任何输入判定与回调，只画收缩渐隐，
		// 动画结束后由本循环移除（不触发关闭回调，逻辑关闭时已触发过）。
		if(PopupMenu.m_Closing)
		{
			const float SpatialScale = g_Config.m_QmUiMotionLevel == 1 ? 0.35f : 1.0f;
			float Alpha = 0.0f;
			float CloseProgress = 0.0f;
			if(CUiV2AnimationRuntime *pAnim = QmAnimationRuntime())
			{
				const uint64_t NodeKey = PopupAnimKey(pId);
				Alpha = std::clamp(ResolveUiAnimSpringValue(*pAnim, NodeKey, EUiAnimProperty::ALPHA, 0.0f, ui_token::motion::POPUP_CLOSE_SPRING, 2), 0.0f, 1.0f);
				CloseProgress = std::clamp(ResolveUiAnimSpringValue(*pAnim, NodeKey, EUiAnimProperty::SCALE, 0.0f, ui_token::motion::POPUP_CLOSE_SPRING, 2), 0.0f, 1.0f);
			}
			const float Remain = 1.0f - CloseProgress;
			CUIRect ShrinkRect = PopupMenu.m_Rect;
			const bool HasAlignedAnchorClosing = PopupMenu.m_Props.m_HasAnchorSurface &&
							     PopupMenu.m_Props.m_AnchorSurface.w > 0.0f && PopupMenu.m_Props.m_AnchorSurface.h > 0.0f &&
							     std::fabs(PopupMenu.m_Props.m_AnchorSurface.x - ShrinkRect.x) < 1.5f &&
							     std::fabs(PopupMenu.m_Props.m_AnchorSurface.w - ShrinkRect.w) < 1.5f;
			if(HasAlignedAnchorClosing)
			{
				const float ScaleY = std::clamp(Alpha, 0.0f, 1.0f);
				const bool Below = ShrinkRect.y >= PopupMenu.m_Props.m_AnchorSurface.y;
				if(!Below)
					ShrinkRect.y += ShrinkRect.h * (1.0f - ScaleY);
				ShrinkRect.h *= ScaleY;
			}
			else if(PopupMenu.m_Props.m_CenterInViewport)
			{
				// 居中模态面板与入场（上浮 8px）保持对称轨迹：退场向下微沉，不改變宽高。
				ShrinkRect.y += 8.0f * SpatialScale * Remain;
			}
			else
			{
				// 与入场（顶部锚定向下展开）互逆：顶部固定向上收起，不做中心缩放。
				const float ScaleY = 1.0f - 0.10f * SpatialScale * Remain;
				ShrinkRect.h *= ScaleY;
			}
			const bool ClipToViewport = PopupMenu.m_Props.m_ClipToViewport;
			if(ClipToViewport)
				ClipEnable(&PopupMenu.m_Props.m_Viewport);
			if(PopupMenu.m_Props.m_CenterInViewport && PopupMenu.m_Props.m_BlockUnderlyingPointerInput)
			{
				// 遮罩只叠色，避免模糊重画页面之前缓存的菜单背景。
				CUiScopedGaussianBlurSuppression OverlayBlurSuppression(this);
				CUIRect ScreenRect = *Screen();
				ScreenRect.Draw(ui_token::color::SURFACE_OVERLAY.WithAlpha(ui_token::color::SURFACE_OVERLAY.a * Alpha), IGraphics::CORNER_NONE, 0.0f);
			}
			const float CornerRadius = PopupMenu.m_Props.m_CenterInViewport ? ui_token::radius::CARD : ui_token::radius::BASE;
			ColorRGBA BgColor = PopupMenu.m_Props.m_BackgroundColor;
			ColorRGBA BorderColor = PopupMenu.m_Props.m_BorderColor;
			if(PopupMenu.m_Props.m_CenterInViewport)
			{
				const SUiTheme Theme = ResolveConfiguredSecondaryPanelTheme();
				BgColor = Theme.m_Surface;
				BorderColor = Theme.m_Border;
			}
			if(HasAlignedAnchorClosing)
			{
				const CUIRect &Anchor = PopupMenu.m_Props.m_AnchorSurface;
				const bool Below = ShrinkRect.y > Anchor.y;
				const int ListCorners = Below ? IGraphics::CORNER_B : IGraphics::CORNER_T;
				if(g_Config.m_QmGaussianBlur != 0 && GaussianBlurScopeActive())
				{
					RenderGaussianBlur(ShrinkRect, Alpha, ListCorners, ui_token::radius::BASE);
				}
				DrawRoundedSurface(this, ShrinkRect, BgColor.WithAlpha(BgColor.a * Alpha), BorderColor.WithAlpha(BorderColor.a * Alpha), ui_token::radius::BASE, SPopupMenu::POPUP_BORDER, ListCorners);
			}
			else
			{
				if(g_Config.m_QmGaussianBlur != 0 && GaussianBlurScopeActive())
				{
					RenderGaussianBlur(ShrinkRect, Alpha, PopupMenu.m_Props.m_Corners, CornerRadius);
				}
				DrawRoundedSurface(this, ShrinkRect,
					BgColor.WithAlpha(BgColor.a * Alpha),
					BorderColor.WithAlpha(BorderColor.a * Alpha),
					CornerRadius, SPopupMenu::POPUP_BORDER, PopupMenu.m_Props.m_Corners);
			}
			if(!PopupMenu.m_vExitLabels.empty() && ShrinkRect.h > 0.0f)
			{
				ClipEnable(&ShrinkRect);
				ClipEnable(&PopupMenu.m_ExitListViewport);
				CUiScopedSurfaceText SurfaceText(TextRender(), BgColor);
				CUiScopedControlAlphaScale ContentAlpha(this, Alpha);
				for(const auto &Label : PopupMenu.m_vExitLabels)
					DoButton_PopupMenu(nullptr, Label.m_Text.c_str(), &Label.m_Rect, Label.m_FontSize, TEXTALIGN_ML, Label.m_Padding, true, true, Label.m_Color, Label.m_MinimumFontSize);
				ClipDisable();
				ClipDisable();
			}
			if(ClipToViewport)
				ClipDisable();
			// 逻辑关闭后调用方可以立即重置或释放上下文；退场只绘制弹层外壳，不能再次调用内容回调。
			if(Alpha <= 0.005f)
			{
				m_vPopupMenus.erase(m_vPopupMenus.begin() + i);
				--i;
			}
			continue;
		}

		// 来源弹窗通常在同一渲染循环中刷新下拉层，但嵌套弹窗的父层回调
		// 可能在下一次 UI 更新才运行。允许一个 UI 帧差，避免下拉刚打开就
		// 被来源新鲜度检查收掉；CUi::Update 的兜底清扫仍会关闭真正失联的弹窗。
		if(PopupMenu.m_Props.m_RequireSourceRefresh && !QmDropdownSourceAlive(PopupSourceFrame(), PopupMenu.m_Props.m_SourceFrame, true))
		{
			ClosePopupMenu(pId, false, false);
			--i;
			continue;
		}
		const bool Inside = MouseInside(&PopupMenu.m_Rect) && (!PopupMenu.m_Props.m_ClipToViewport || MouseInside(&PopupMenu.m_Props.m_Viewport));
		// 活跃弹窗 = 栈顶未处于出场动画的弹窗（closing 弹窗不接管输入，
		// 下层的活跃弹窗/页面交互在短动画期间照常）。
		bool Active = true;
		for(size_t j = i + 1; j < m_vPopupMenus.size(); ++j)
		{
			if(!m_vPopupMenus[j].m_Closing)
			{
				Active = false;
				break;
			}
		}
		const bool ClipToViewport = PopupMenu.m_Props.m_ClipToViewport;
		// 任意活动弹层都能读取自己的鼠标；嵌套非模态子层不能被父层屏蔽。
		const bool AllowPopupPointerInput = Active;
		CQmPopupInputScope PopupInputScope(m_PopupInputDepth, AllowPopupPointerInput);

		// 非阻断弹窗沿用上游机制：栈顶弹窗每帧接管热项，既阻止弹窗打开期间
		// 底层 UI 被悬停/激活，也保证「弹窗外按下 → 成为活动项 → 弹窗外
		// 松开即关闭」的链路可用（编辑器菜单栏等非阻断弹窗依赖它）。
		if(Active && !PopupMenu.m_Props.m_BlockUnderlyingPointerInput)
			SetHotItem(pId);

		// 先保存关闭意图，绘制完成后释放输入深度，再运行关闭回调。
		// 作用域兜底保证提前退出也不会泄漏深度，防止底层页面抢占弹窗拖拽。
		const bool InsideGroup = std::any_of(m_vPopupMenus.begin(), m_vPopupMenus.end(), [this](const SPopupMenu &Menu) {
			return !Menu.m_Closing && MouseInside(&Menu.m_Rect) && (!Menu.m_Props.m_ClipToViewport || MouseInside(&Menu.m_Props.m_Viewport));
		});
		const bool OpeningFrame = PopupMenu.m_Props.m_IgnoreOpeningClick && PopupMenu.m_OpenedFrame == PopupSourceFrame();
		const SQmPopupPointerInput PointerInput{Active, PopupMenu.m_Props.m_BlockUnderlyingPointerInput, Inside, !OpeningFrame && MouseButtonClicked(0) != 0, !OpeningFrame && MouseButton(0) != 0, CheckActiveItem(pId), HotItem() == pId, InsideGroup, PopupMenu.m_Props.m_PressInsideGoesToContent};
		const EQmPopupPointerAction PointerAction = QmResolvePopupPointerAction(PointerInput);
		const bool CloseBeforeRender = PointerAction == EQmPopupPointerAction::CLOSE || PointerAction == EQmPopupPointerAction::CLOSE_GROUP;
		if(PointerAction == EQmPopupPointerAction::CAPTURE)
			SetActiveItem(pId);
		else if(PointerAction == EQmPopupPointerAction::RELEASE)
			SetActiveItem(nullptr);

		EPopupMenuFunctionResult Result = POPUP_KEEP_OPEN;
		if(!CloseBeforeRender)
		{
			if(Inside && PopupMenu.m_Props.m_BlockUnderlyingScroll)
			{
				// Prevent scroll regions directly behind popup menus from using the mouse scroll events.
				SetHotScrollRegion(nullptr);
			}
			if(ClipToViewport)
				ClipEnable(&PopupMenu.m_Props.m_Viewport);

			CUIRect PopupRect = PopupMenu.m_Rect;
			// 满幅矩形：抽屉展开期内容按它布局（见下方 RevealDrawer）。
			const CUIRect FullPopupRect = PopupRect;
			const SPopupMenuProperties &PopupProps = PopupMenu.m_Props;
			// 对齐判定留浮点余量：几何端 AlignToAnchor 已保证严格相等，
			// 余量只吸收布局趟/渲染趟的舍入误差。
			const bool HasAlignedAnchor = PopupProps.m_HasAnchorSurface &&
						      PopupProps.m_AnchorSurface.w > 0.0f && PopupProps.m_AnchorSurface.h > 0.0f &&
						      std::fabs(PopupProps.m_AnchorSurface.x - PopupRect.x) < 1.5f &&
						      std::fabs(PopupProps.m_AnchorSurface.w - PopupRect.w) < 1.5f;

			float AnimAlphaMul = 1.0f;
			if(PopupProps.m_Animate)
			{
				const float SpatialScale = g_Config.m_QmUiMotionLevel == 1 ? 0.35f : 1.0f;
				float OpenAlpha = 1.0f;
				float OpenProgress = 1.0f;
				if(CUiV2AnimationRuntime *pAnim = QmAnimationRuntime())
				{
					const uint64_t NodeKey = PopupAnimKey(pId);
					OpenAlpha = std::clamp(ResolveUiAnimSpringValue(*pAnim, NodeKey, EUiAnimProperty::ALPHA, 1.0f, ui_token::motion::POPUP_OPEN_SPRING, 2), 0.0f, 1.0f);
					OpenProgress = ResolveUiAnimSpringValue(*pAnim, NodeKey, EUiAnimProperty::SCALE, 1.0f, ui_token::motion::POPUP_OPEN_SPRING, 2);
				}
				const float Remain = 1.0f - OpenProgress;
				if(HasAlignedAnchor)
				{
					const float ScaleY = std::clamp(OpenAlpha, 0.0f, 1.0f);
					const bool Below = PopupRect.y >= PopupProps.m_AnchorSurface.y;
					if(!Below)
					{
						const float OrigH = PopupRect.h;
						PopupRect.h *= ScaleY;
						PopupRect.y += (OrigH - PopupRect.h);
					}
					else
					{
						PopupRect.h *= ScaleY;
					}
				}
				else if(PopupProps.m_CenterInViewport)
				{
					// 模态面板保持内容尺寸，避免动画重排触发临时滚动条与命中漂移。
					PopupRect.y += 8.0f * SpatialScale * Remain;
				}
				else
				{
					// 无锚点弹层（下拉列表/上下文菜单等）：统一为顶部锚定的
					// 向下展开，与对齐锚点弹层同一抽屉语言；不再中心缩放——
					// 内容随缩放重排读作「弹一下」（onetake：大 ground 稳定）。
					const float ScaleY = 1.0f - 0.10f * SpatialScale * Remain;
					PopupRect.h *= ScaleY;
				}
				AnimAlphaMul = OpenAlpha;
			}
			if(PopupProps.m_CenterInViewport && PopupProps.m_BlockUnderlyingPointerInput)
			{
				// 遮罩只叠色，避免模糊重画页面之前缓存的菜单背景。
				CUiScopedGaussianBlurSuppression OverlayBlurSuppression(this);
				CUIRect ScreenRect = *Screen();
				ScreenRect.Draw(ui_token::color::SURFACE_OVERLAY.WithAlpha(ui_token::color::SURFACE_OVERLAY.a * AnimAlphaMul), IGraphics::CORNER_NONE, 0.0f);
			}
			ColorRGBA ForegroundSurface = PopupProps.m_BackgroundColor;
			if(HasAlignedAnchor)
			{
				const CUIRect &Anchor = PopupProps.m_AnchorSurface;
				const bool Below = PopupRect.y > Anchor.y;
				ColorRGBA BorderColor = PopupProps.m_BorderColor;
				ColorRGBA BgColor = PopupProps.m_BackgroundColor;
				if(BorderColor.a <= 0.0f)
					BorderColor = ui_token::color::BORDER_SUBTLE;
				ForegroundSurface = BgColor;
				const int ListCorners = Below ? IGraphics::CORNER_B : IGraphics::CORNER_T;
				if(g_Config.m_QmGaussianBlur != 0 && GaussianBlurScopeActive())
				{
					RenderGaussianBlur(PopupRect, AnimAlphaMul, ListCorners, ui_token::radius::BASE);
				}
				DrawRoundedSurface(this, PopupRect, BgColor.WithAlpha(BgColor.a * AnimAlphaMul), BorderColor.WithAlpha(BorderColor.a * AnimAlphaMul), ui_token::radius::BASE, SPopupMenu::POPUP_BORDER, ListCorners);
			}
			else
			{
				const float CornerRadius = PopupProps.m_CenterInViewport ? ui_token::radius::CARD : ui_token::radius::BASE;
				ColorRGBA EffectiveBg = PopupProps.m_BackgroundColor;
				ColorRGBA EffectiveBorder = PopupProps.m_BorderColor;
				if(PopupProps.m_CenterInViewport)
				{
					const SUiTheme Theme = ResolveConfiguredSecondaryPanelTheme();
					EffectiveBg = Theme.m_Surface;
					EffectiveBorder = Theme.m_Border;
				}
				if(g_Config.m_QmGaussianBlur != 0 && GaussianBlurScopeActive())
				{
					RenderGaussianBlur(PopupRect, AnimAlphaMul, PopupProps.m_Corners, CornerRadius);
				}
				ForegroundSurface = EffectiveBg;
				DrawRoundedSurface(this, PopupRect,
					EffectiveBg.WithAlpha(EffectiveBg.a * AnimAlphaMul),
					EffectiveBorder.WithAlpha(EffectiveBorder.a * AnimAlphaMul),
					CornerRadius, SPopupMenu::POPUP_BORDER, PopupProps.m_Corners);
			}
			const float ContentInset = PopupProps.m_ContentInset >= 0.0f ? PopupProps.m_ContentInset : SPopupMenu::POPUP_BORDER + SPopupMenu::POPUP_MARGIN;
			const CUIRect AnimatedSurface = PopupRect;
			PopupRect.Margin(ContentInset, &PopupRect);

			// 抽屉展开期（尺寸在变的分支）内容按满幅矩形布局、用动画矩形做揭示
			// 裁剪：若让内容跟随临时高度布局，滚动区会把选中项滚进临时视口、
			// 抽屉长满后又移回（列表内容整体平移，读作弹跳——选中项在列表末尾
			// 的下拉必现，如模糊模式默认选中最后一项；选中首项的下拉从不触发，
			// 这就是「有的弹有的不弹」的根源）。满幅布局下滚动偏移从首帧就是
			// 终值，抽屉只做逐行揭示，展开方向始终从按钮边缘向外。居中模态
			// 只位移不改尺寸，无需揭示。
			const bool RevealDrawer = PopupProps.m_Animate && AnimAlphaMul < 0.999f &&
						  (HasAlignedAnchor || !PopupProps.m_CenterInViewport);
			CUIRect ContentRect = PopupRect;
			if(RevealDrawer)
			{
				ContentRect = FullPopupRect;
				ContentRect.Margin(ContentInset, &ContentRect);
				ClipEnable(HasAlignedAnchor ? &AnimatedSurface : &PopupRect);
			}

			// The popup render function can open/close popups, which may resize the vector and thus
			// invalidate the variable PopupMenu. We therefore store pId in a separate variable.
			CUiScopedSurfaceText SurfaceText(TextRender(), ForegroundSurface);
			// 公共控件跟随真实弹层入场透明度，不借用页面背景透明度。
			CUiScopedControlAlphaScale ContentAlpha(this, AnimAlphaMul);
			CUiScopedInteractionOwner InteractionOwner(this, PopupMenu.m_Source.Context(), PopupMenu.m_Source.CardId());
			m_pRenderingPopupId = pId;
			Result = PopupMenu.m_pfnFunc(PopupMenu.m_pContext, ContentRect, Active);
			m_pRenderingPopupId = nullptr;
			if(RevealDrawer)
				ClipDisable();
			if(ClipToViewport)
				ClipDisable();
		}
		PopupInputScope.Release();
		if(CloseBeforeRender)
		{
			// 点击父层只收起子层；点击整组外部则一起关闭，避免留下遮挡页面的父层。
			if(PointerAction == EQmPopupPointerAction::CLOSE_GROUP)
			{
				ClosePopupMenus(true, true);
				break;
			}
			ClosePopupMenu(pId);
			--i;
		}
		else if(Result != POPUP_KEEP_OPEN || (Active && ConsumeHotkey(HOTKEY_ESCAPE)))
		{
			ClosePopupMenu(pId, Result == POPUP_CLOSE_CURRENT_AND_DESCENDANTS);
		}
	}
	m_RenderingPopupMenus = false;
}

void CUi::ClosePopupMenu(const SPopupMenuId *pId, bool IncludeDescendants, bool RestoreFocus)
{
	auto PopupMenuToClose = std::find_if(m_vPopupMenus.begin(), m_vPopupMenus.end(), [pId](const SPopupMenu &PopupMenu) { return PopupMenu.m_pId == pId; });
	if(PopupMenuToClose != m_vPopupMenus.end())
	{
		// 出场动画已在播放：等待渲染循环自然移除，避免重置动画起点或重复回调。
		if(!IncludeDescendants && PopupMenuToClose->m_Closing)
			return;
		const SPopupFocus ReturnFocus = PopupMenuToClose->m_Closing ? SPopupFocus{} : PopupMenuToClose->m_ReturnFocus;
		for(auto It = PopupMenuToClose; It != m_vPopupMenus.end(); ++It)
		{
			if(m_KeyboardFocus.m_pPopupId == It->m_pId)
				m_KeyboardFocus = {};
		}
		if(m_pTrackedTextPopupId != nullptr && std::any_of(PopupMenuToClose, m_vPopupMenus.end(), [this](const SPopupMenu &Popup) {
			   return Popup.m_pId == m_pTrackedTextPopupId;
		   }))
			ReleaseTrackedTextInput();
		const size_t FirstCallback = QueuePopupCloseCallbacks(PopupMenuToClose - m_vPopupMenus.begin());
		// 带出场动画的弹窗（仅二级界面大弹窗启用）：后代立即移除，自身标记
		// closing 播放收缩渐隐后由渲染循环移除；逻辑关闭（输入解除、关闭回调）
		// 在标记瞬间完成，与立即关闭语义一致。
		if(!IncludeDescendants && PopupMenuToClose->m_Props.m_Animate)
		{
			m_vPopupMenus.erase(PopupMenuToClose + 1, m_vPopupMenus.end());
			// 出场由引擎 ALPHA 轨道接管：目标翻转为 0，MERGE_TARGET 从当前值
			// 带速度继续（中途关闭不再需要等效进度换算，旧数学已删）。
			PopupMenuToClose->m_Closing = true;
			SetActiveItem(nullptr);
			if(RestoreFocus)
				QueuePopupFocusRestore(ReturnFocus);
			InvokePopupCloseCallbacks(FirstCallback);
			return;
		}
		if(IncludeDescendants)
			m_vPopupMenus.erase(PopupMenuToClose, m_vPopupMenus.end());
		else
		{
			// 关闭弹窗时，栈存其上方的子弹窗必须一并结束：子弹窗的来源渲染
			// 多半就是被关弹窗，遗留成孤儿阻断弹窗会永久锁死底层指针输入。
			// 带出场动画的子弹窗转为收缩渐隐，由渲染循环自然移除。
			for(auto It = PopupMenuToClose + 1; It != m_vPopupMenus.end(); ++It)
			{
				if(It->m_Closing || !It->m_Props.m_Animate)
					continue;
				It->m_Closing = true;
			}
			m_vPopupMenus.erase(
				std::remove_if(PopupMenuToClose, m_vPopupMenus.end(), [](const SPopupMenu &PopupMenu) { return !PopupMenu.m_Closing; }),
				m_vPopupMenus.end());
		}
		SetActiveItem(nullptr);
		if(RestoreFocus)
			QueuePopupFocusRestore(ReturnFocus);
		InvokePopupCloseCallbacks(FirstCallback);
	}
}

void CUi::RefreshInteractionSource(const void *pContext, const char *pCardId)
{
	if(RenderOnly())
		return;
	const uint64_t Frame = PopupSourceFrame();
	for(SPopupMenu &Popup : m_vPopupMenus)
		Popup.m_Source.Refresh(pContext, pCardId, Frame);
	m_TextInputSource.Refresh(pContext, pCardId, Frame);
	for(const auto &Pending : m_vPendingSelections)
		if(const auto pCommit = Pending.lock())
			pCommit->m_Source.Refresh(pContext, pCardId, Frame);
}

bool CUi::RegisterSelectionCommit(std::shared_ptr<SQmUiSelectionCommit> &pCommit)
{
	return QmTryRegisterSelectionCommit(m_pInteractionContext, m_pInteractionCardId, PopupSourceFrame(), m_vPendingSelections, pCommit);
}

bool CUi::HasPendingInteractionSelection() const
{
	return std::any_of(m_vPendingSelections.begin(), m_vPendingSelections.end(), [this](const auto &Pending) {
		const auto pCommit = Pending.lock();
		return pCommit && !pCommit->m_Cancelled && pCommit->m_Source.Matches(m_pInteractionContext, m_pInteractionCardId);
	});
}

void CUi::CloseInteractionSource(const void *pContext, const char *pCardId)
{
	if(RenderOnly())
		return;
	for(const auto &Pending : m_vPendingSelections)
		if(const auto pCommit = Pending.lock(); pCommit && pCommit->m_Source.Matches(pContext, pCardId))
			pCommit->m_Cancelled = true;
	for(size_t Index = 0; Index < m_vPopupMenus.size();)
	{
		if(m_vPopupMenus[Index].m_Source.Matches(pContext, pCardId))
			ClosePopupMenu(m_vPopupMenus[Index].m_pId, true, false);
		else
			++Index;
	}
	if(m_TextInputSource.Matches(pContext, pCardId))
		ReleaseTrackedTextInput();
	if(m_KeyboardFocus.m_Source.Matches(pContext, pCardId))
		m_KeyboardFocus = {};
	if(m_PendingPopupFocus.m_Source.Matches(pContext, pCardId))
		m_PendingPopupFocus = {};
}

void CUi::PruneInteractionSources(bool AllowPreviousFrame)
{
	if(RenderOnly())
		return;
	const uint64_t Frame = PopupSourceFrame();
	m_vPendingSelections.erase(std::remove_if(m_vPendingSelections.begin(), m_vPendingSelections.end(), [Frame, AllowPreviousFrame](const auto &Pending) {
		const auto pCommit = Pending.lock();
		if(!pCommit)
			return true;
		if(pCommit->m_Source.Expired(Frame, AllowPreviousFrame))
			pCommit->m_Cancelled = true;
		return pCommit->m_Cancelled;
	}),
		m_vPendingSelections.end());
	for(size_t Index = 0; Index < m_vPopupMenus.size();)
	{
		if(m_vPopupMenus[Index].m_Source.Expired(Frame, AllowPreviousFrame))
			ClosePopupMenu(m_vPopupMenus[Index].m_pId, true, false);
		else
			++Index;
	}
	if(m_TextInputSource.Expired(Frame, AllowPreviousFrame))
		ReleaseTrackedTextInput();
}

void CUi::RefreshPopupMenuSource(const SPopupMenuId *pId, bool RequireRefresh, uint64_t Frame)
{
	if(!RenderOnly())
		QmRefreshPopupSource(m_vPopupMenus, pId, RequireRefresh, Frame);
}

bool CUi::CloseTopPopupMenu()
{
	if(RenderOnly())
		return false;
	const auto Top = std::find_if(m_vPopupMenus.rbegin(), m_vPopupMenus.rend(), [](const SPopupMenu &Popup) { return !Popup.m_Closing; });
	if(Top == m_vPopupMenus.rend())
		return false;
	const SPopupMenuId *pId = Top->m_pId;
	ClosePopupMenu(pId);
	return true;
}

void CUi::ClosePopupMenus(bool RestoreFocus, bool Animate)
{
	if(m_vPopupMenus.empty())
		return;

	if(m_pTrackedTextPopupId != nullptr)
		ReleaseTrackedTextInput();
	const SPopupFocus ReturnFocus = m_vPopupMenus.front().m_Closing ? SPopupFocus{} : m_vPopupMenus.front().m_ReturnFocus;
	const size_t FirstCallback = QueuePopupCloseCallbacks(0);
	if(Animate)
	{
		for(auto &Popup : m_vPopupMenus)
			Popup.m_Closing |= Popup.m_Props.m_Animate && Popup.m_Props.m_HasAnchorSurface;
		std::erase_if(m_vPopupMenus, [](const SPopupMenu &Popup) { return !Popup.m_Closing; });
	}
	else
		m_vPopupMenus.clear();
	m_KeyboardFocus = {};
	SetActiveItem(nullptr);
	if(RestoreFocus)
		QueuePopupFocusRestore(ReturnFocus);
	else
		m_PendingPopupFocus = {};
	InvokePopupCloseCallbacks(FirstCallback);
}

bool CUi::IsPopupOpen() const
{
	return std::any_of(m_vPopupMenus.begin(), m_vPopupMenus.end(), [](const SPopupMenu &PopupMenu) { return !PopupMenu.m_Closing; });
}

bool CUi::IsPopupOpen(const SPopupMenuId *pId) const
{
	return std::any_of(m_vPopupMenus.begin(), m_vPopupMenus.end(), [pId](const SPopupMenu &PopupMenu) { return !PopupMenu.m_Closing && PopupMenu.m_pId == pId; });
}

bool CUi::IsPopupVisible(const SPopupMenuId *pId) const
{
	return std::any_of(m_vPopupMenus.begin(), m_vPopupMenus.end(), [pId](const SPopupMenu &PopupMenu) { return PopupMenu.m_pId == pId; });
}

bool CUi::IsPopupHovered() const
{
	return std::any_of(m_vPopupMenus.begin(), m_vPopupMenus.end(), [this](const SPopupMenu PopupMenu) { return !PopupMenu.m_Closing && MouseHovered(&PopupMenu.m_Rect); });
}

void CUi::SetPopupMenuClosedCallback(FPopupMenuClosedCallback pfnCallback)
{
	m_pPopupMenuClosedCallback = pfnCallback ? std::allocate_shared<FPopupMenuClosedCallback>(CBorrowedAllocator<FPopupMenuClosedCallback>(m_vPopupCloseCallbacks.get_allocator().Resource()), std::move(pfnCallback)) : nullptr;
}

void CUi::SMessagePopupContext::DefaultColor(ITextRender *pTextRender)
{
	m_TextColor = pTextRender->DefaultTextColor();
}

void CUi::SMessagePopupContext::ErrorColor()
{
	m_TextColor = ColorRGBA(1.0f, 0.0f, 0.0f, 1.0f);
}

CUi::EPopupMenuFunctionResult CUi::PopupMessage(void *pContext, CUIRect View, bool Active)
{
	SMessagePopupContext *pMessagePopup = static_cast<SMessagePopupContext *>(pContext);
	CUi *pUI = pMessagePopup->m_pUI;

	pUI->TextRender()->TextColor(pMessagePopup->m_TextColor);
	pUI->TextRender()->Text(View.x, View.y, SMessagePopupContext::POPUP_FONT_SIZE, pMessagePopup->m_aMessage, View.w);
	pUI->TextRender()->TextColor(pUI->TextRender()->DefaultTextColor());

	return (Active && pUI->ConsumeHotkey(HOTKEY_ENTER)) ? CUi::POPUP_CLOSE_CURRENT : CUi::POPUP_KEEP_OPEN;
}

void CUi::ShowPopupMessage(float X, float Y, SMessagePopupContext *pContext)
{
	const float TextWidth = minimum(std::ceil(TextRender()->TextWidth(SMessagePopupContext::POPUP_FONT_SIZE, pContext->m_aMessage, -1, -1.0f) + 0.5f), SMessagePopupContext::POPUP_MAX_WIDTH);
	float TextHeight = 0.0f;
	STextSizeProperties TextSizeProps{};
	TextSizeProps.m_pHeight = &TextHeight;
	TextRender()->TextWidth(SMessagePopupContext::POPUP_FONT_SIZE, pContext->m_aMessage, -1, TextWidth, 0, TextSizeProps);
	pContext->m_pUI = this;
	SPopupMenuProperties Props;
	Props.m_CenterInViewport = true;
	Props.m_BlockUnderlyingPointerInput = true;
	Props.m_BlockUnderlyingScroll = true;
	Props.m_Animate = true;
	DoPopupMenu(pContext, X, Y, TextWidth + 10.0f, TextHeight + 10.0f, pContext, PopupMessage, Props);
}

CUi::SConfirmPopupContext::SConfirmPopupContext()
{
	Reset();
}

void CUi::SConfirmPopupContext::Reset()
{
	m_Result = SConfirmPopupContext::UNSET;
}

void CUi::SConfirmPopupContext::YesNoButtons()
{
	str_copy(m_aPositiveButtonLabel, Localize("Yes"));
	str_copy(m_aNegativeButtonLabel, Localize("No"));
}

void CUi::SConfirmPopupContext::DefaultButtons()
{
	str_copy(m_aPositiveButtonLabel, Localize("OK"));
	str_copy(m_aNegativeButtonLabel, Localize("Cancel"));
}

void CUi::ShowPopupConfirm(float X, float Y, SConfirmPopupContext *pContext, bool CenterInViewport)
{
	const bool Titled = pContext->m_aTitle[0] != '\0';
	const float FontSize = Titled ? ui_token::font::BODY : SConfirmPopupContext::POPUP_FONT_SIZE;
	const float Inset = Titled ? ui_token::spacing::LG : ui_token::confirm_dialog::COMPACT_PADDING;
	const float LineSpacing = Titled ? 0.0f : ui_token::confirm_dialog::COMPACT_LINE_SPACING;
	const float MessageWidth = std::ceil(TextRender()->TextWidth(FontSize, pContext->m_aMessage, -1, -1.0f) + 0.5f);
	const float ButtonWidth = maximum(TextRender()->TextWidth(FontSize, pContext->m_aPositiveButtonLabel), TextRender()->TextWidth(FontSize, pContext->m_aNegativeButtonLabel)) + 2.0f * ui_token::spacing::SM;
	const float MaxPopupWidth = std::max(2.0f * Inset + 1.0f, std::min(ui_token::confirm_dialog::MAX_WIDTH, Screen()->w - 2.0f * ui_token::spacing::LG));
	// 无标题确认优先保持单行；超过 Token 上限或屏幕放不下时才换行。
	float PopupWidth = minimum(maximum(MessageWidth, 2.0f * ButtonWidth + ui_token::confirm_dialog::COMPACT_BUTTON_SPACING) + 2.0f * Inset, MaxPopupWidth);
	if(Titled)
	{
		const float TitleWidth = TextRender()->TextWidth(ui_token::font::HEADLINE_LG, pContext->m_aTitle);
		const float RequiredWidth = std::max({MessageWidth, TitleWidth, 2.0f * ButtonWidth + ui_token::spacing::SM}) + 2.0f * Inset;
		PopupWidth = std::clamp(RequiredWidth, std::min(ui_token::confirm_dialog::MIN_WIDTH, MaxPopupWidth), MaxPopupWidth);
	}
	const float TextHeight = TextRender()->TextBoundingBox(FontSize, pContext->m_aMessage, -1, PopupWidth - 2.0f * Inset, LineSpacing).m_H;
	const float PopupHeight = Titled ? TextHeight + ui_token::confirm_dialog::TITLE_HEIGHT + ui_token::spacing::MD + ui_token::spacing::XL + ui_token::confirm_dialog::BUTTON_HEIGHT + 2.0f * Inset :
					   TextHeight + ui_token::confirm_dialog::COMPACT_MESSAGE_GAP + ui_token::confirm_dialog::COMPACT_BUTTON_HEIGHT + 2.0f * Inset;
	pContext->m_pUI = this;
	pContext->m_Result = SConfirmPopupContext::UNSET;
	SPopupMenuProperties Props;
	// 资源下载确认可锚定点击位置，居中确认仍沿用原有遮罩。
	Props.m_CenterInViewport = CenterInViewport;
	Props.m_BlockUnderlyingPointerInput = true;
	Props.m_BlockUnderlyingScroll = true;
	Props.m_Animate = true;
	Props.m_ContentInset = Inset;
	DoPopupMenu(pContext, X, Y, PopupWidth, PopupHeight, pContext, PopupConfirm, Props);
}

CUi::EPopupMenuFunctionResult CUi::PopupConfirm(void *pContext, CUIRect View, bool Active)
{
	SConfirmPopupContext *pConfirmPopup = static_cast<SConfirmPopupContext *>(pContext);
	CUi *pUI = pConfirmPopup->m_pUI;

	const bool Titled = pConfirmPopup->m_aTitle[0] != '\0';
	const float FontSize = Titled ? ui_token::font::BODY : SConfirmPopupContext::POPUP_FONT_SIZE;
	const float ButtonHeight = Titled ? ui_token::confirm_dialog::BUTTON_HEIGHT : ui_token::confirm_dialog::COMPACT_BUTTON_HEIGHT;
	const float ButtonSpacing = Titled ? ui_token::spacing::SM : ui_token::confirm_dialog::COMPACT_BUTTON_SPACING;
	const float ButtonPadding = Titled ? ui_token::spacing::SM : 0.0f;
	const float MinimumFontSize = Titled ? ui_token::font::SMALL : -1.0f;
	const float LineSpacing = Titled ? 0.0f : ui_token::confirm_dialog::COMPACT_LINE_SPACING;
	if(Titled)
	{
		CUIRect Title;
		View.HSplitTop(ui_token::confirm_dialog::TITLE_HEIGHT, &Title, &View);
		SLabelProperties TitleProps;
		TitleProps.m_MaxWidth = Title.w;
		TitleProps.m_EllipsisAtEnd = true;
		pUI->DoLabel(&Title, pConfirmPopup->m_aTitle, ui_token::font::HEADLINE_LG, TEXTALIGN_ML, TitleProps);
		View.HSplitTop(ui_token::spacing::MD, nullptr, &View);
	}
	CUIRect Label, ButtonBar, CancelButton, ConfirmButton;
	View.HSplitBottom(ButtonHeight, &Label, &ButtonBar);
	ButtonBar.VSplitMid(&CancelButton, &ConfirmButton, ButtonSpacing);

	if(Titled)
	{
		pUI->TextRender()->Text(Label.x, Label.y, FontSize, pConfirmPopup->m_aMessage, Label.w);
	}
	else
	{
		CTextCursor Cursor;
		Cursor.SetPosition(vec2(Label.x, Label.y));
		Cursor.m_FontSize = FontSize;
		Cursor.m_LineWidth = Label.w;
		Cursor.m_LineSpacing = LineSpacing;
		pUI->TextRender()->TextEx(&Cursor, pConfirmPopup->m_aMessage);
	}

	if(pUI->DoButton_PopupMenu(&pConfirmPopup->m_CancelButton, pConfirmPopup->m_aNegativeButtonLabel, &CancelButton, FontSize, TEXTALIGN_MC, ButtonPadding, false, true, std::nullopt, MinimumFontSize))
	{
		pConfirmPopup->m_Result = SConfirmPopupContext::CANCELED;
		return CUi::POPUP_CLOSE_CURRENT;
	}

	const std::optional<ColorRGBA> ConfirmColor =
		pConfirmPopup->m_Tone == SConfirmPopupContext::ETone::DANGER ? std::optional<ColorRGBA>(ui_token::color::DANGER) : std::nullopt;
	if(pUI->DoButton_PopupMenu(&pConfirmPopup->m_ConfirmButton, pConfirmPopup->m_aPositiveButtonLabel, &ConfirmButton, FontSize, TEXTALIGN_MC, ButtonPadding, false, true, ConfirmColor, MinimumFontSize))
	{
		pConfirmPopup->m_Result = SConfirmPopupContext::CONFIRMED;
		return CUi::POPUP_CLOSE_CURRENT;
	}

	return CUi::POPUP_KEEP_OPEN;
}

CUi::SSelectionPopupContext::SSelectionPopupContext() :
	SSelectionPopupContext(nullptr)
{
}

CUi::SSelectionPopupContext::SSelectionPopupContext(IAllocationResource *pSourceMemory) :
	m_Search(pSourceMemory)
{
	Reset();
}

void CUi::SSelectionPopupContext::Reset()
{
	m_pCommit.reset();
	m_pUI = nullptr;
	m_pScrollRegion = nullptr;
	m_Props = SPopupMenuProperties();
	m_aMessage[0] = '\0';
	m_pSelection = nullptr;
	m_SelectionIndex = -1;
	m_ActiveIndex = -1;
	m_vEntries.clear();
	m_vButtonContainers.clear();
	m_EntryHeight = 12.0f;
	m_EntryPadding = 0.0f;
	m_EntrySpacing = 5.0f;
	m_FontSize = 10.0f;
	m_MinimumFontSize = -1.0f;
	m_Width = 300.0f + (SPopupMenu::POPUP_BORDER + SPopupMenu::POPUP_MARGIN) * 2;
	m_AlignmentHeight = -1.0f;
	// 活动条目的选中叠加色与列表行、下拉框弹层条目同源（QmDropdown.h 的
	// QmSettingsDropdownVisualStyle 也是取 Theme.m_Selected）。Reset() 里没有 CUi 实例，
	// 但 CUi::QmControlTheme() 内部调的就是这个函数，所以这里不需要第二份颜色推导，
	// 也不再回落硬编码的白 22%。
	m_ActiveEntryColor = ResolveInputFallbackTheme().m_Selected;
	// 悬浮与选中同一份底色：弹层条目的悬浮不再叠一层白（实机反馈「下拉框弹层的悬浮态
	// 也要用强调色，保持和选中态背景一致」）。列表行与弹层条目因此逐位同源。
	m_HoverEntryColor = m_ActiveEntryColor;
	m_TransparentButtons = false;
	m_AnchorVisible = true;
	m_PopupVisible = true;
	m_BlockUnderlyingScroll = false;
	m_Scrollable = false;
	m_ScrollToActiveItem = false;
	m_MenuUiFirstWheelLogged = false;
	m_Viewport = {};
	m_PopupPolicy = {};
	m_SpecialFontRenderMode = false;
	m_FontFaceAvailabilityCheck = false;
	m_FontFamilySelection = false;
	m_Searchable = false;
	m_FocusSearch = false;
	m_SearchInput.Clear();
	m_Search.Reset();
}

CUi::EPopupMenuFunctionResult CUi::PopupSelection(void *pContext, CUIRect View, bool Active)
{
	const bool MenuUiPerfEnabled = QmPerfEnabled();
	const auto MenuUiStartTime = MenuUiPerfEnabled ? time_get_nanoseconds() : std::chrono::nanoseconds::zero();
	SSelectionPopupContext *pSelectionPopup = static_cast<SSelectionPopupContext *>(pContext);
	CUi *pUI = pSelectionPopup->m_pUI;
	CScrollRegion *pScrollRegion = pSelectionPopup->m_pScrollRegion;
	if(pScrollRegion == nullptr)
	{
		log_error("ui", "Selection popup opened without a scroll region");
		return CUi::POPUP_CLOSE_CURRENT;
	}
	if(pSelectionPopup->m_Searchable)
	{
		CUIRect SearchRect;
		View.HSplitTop(pSelectionPopup->m_EntryHeight, &SearchRect, &View);
		View.HSplitTop(pSelectionPopup->m_EntrySpacing, nullptr, &View);
		ui_widget::SInputFieldOptions SearchOptions;
		SearchOptions.m_Mode = ui_widget::EInputFieldMode::SEARCH;
		SearchOptions.m_Clearable = true;
		SearchOptions.m_ProcessInput = Active;
		SearchOptions.m_SearchHotkeyEnabled = Active;
		SearchOptions.m_ReleaseFocusOnEnter = false;
		SearchOptions.m_FontSize = pSelectionPopup->m_FontSize;
		ui_widget::InputField(ui_widget::ControlContext(pUI), &pSelectionPopup->m_SearchInput, SearchRect, SearchOptions);
		if(Active && pSelectionPopup->m_FocusSearch)
		{
			pUI->SetActiveItem(&pSelectionPopup->m_SearchInput);
			pSelectionPopup->m_SearchInput.Activate(EInputPriority::UI);
			pUI->TrackActiveTextInput(&pSelectionPopup->m_SearchInput);
			pSelectionPopup->m_FocusSearch = false;
		}
	}
	const auto SearchResult = pSelectionPopup->m_Search.TryUpdate(pSelectionPopup->m_vEntries, pSelectionPopup->m_Searchable ? pSelectionPopup->m_SearchInput.GetString() : "");
	if(SearchResult == CQmDropdownSearch::EUpdateResult::FAILED)
		return CUi::POPUP_CLOSE_CURRENT;
	if(SearchResult == CQmDropdownSearch::EUpdateResult::UPDATED && pSelectionPopup->m_Searchable)
	{
		pSelectionPopup->m_ActiveIndex = pSelectionPopup->m_Search.Indices().empty() ? -1 : 0;
		pSelectionPopup->m_ScrollToActiveItem = true;
	}
	const auto &vVisible = pSelectionPopup->m_Search.Indices();

	// 键盘输入属于栈顶子层，父菜单失活时不能停止导航或让父层抢走按键。
	SQmDropdownInput KeyboardInput;
	KeyboardInput.m_KeepOpenWhenEmpty = pSelectionPopup->m_Searchable;
	if(Active)
	{
		// IME 组合期间，方向键和回车属于候选词窗口。
		if(pUI->Input() == nullptr || !pUI->Input()->HasComposition())
		{
			KeyboardInput.m_KeyUp = pUI->ConsumeHotkey(HOTKEY_UP);
			KeyboardInput.m_KeyDown = pUI->ConsumeHotkey(HOTKEY_DOWN);
			KeyboardInput.m_KeyEnter = pUI->ConsumeHotkey(HOTKEY_ENTER);
		}
		KeyboardInput.m_KeyEscape = pUI->ConsumeHotkey(HOTKEY_ESCAPE);
	}
	const int PreviousActiveIndex = pSelectionPopup->m_ActiveIndex;
	const SQmDropdownUpdateResult KeyboardResult = QmUpdateDropdownPopupSelection(KeyboardInput, vVisible.size(), Active, pSelectionPopup->m_ActiveIndex);
	if(KeyboardResult.m_Selected)
	{
		if(!pUI->RegisterSelectionCommit(pSelectionPopup->m_pCommit))
			return CUi::POPUP_KEEP_OPEN;
		pSelectionPopup->m_SelectionIndex = pSelectionPopup->m_Search.SourceIndex(KeyboardResult.m_SelectedIndex);
		pSelectionPopup->m_pSelection = &pSelectionPopup->m_vEntries[pSelectionPopup->m_SelectionIndex];
	}
	if(KeyboardResult.m_Closed)
		return CUi::POPUP_CLOSE_CURRENT;
	// 已打开的列表也可能换源。先准备按钮，再开启滚动区域的裁剪。
	if(!TryResizePopupSelectionButtons(*pSelectionPopup))
		return CUi::POPUP_CLOSE_CURRENT;
	if(QmDropdownShouldRequestActiveScroll(true, PreviousActiveIndex, pSelectionPopup->m_ActiveIndex))
		pSelectionPopup->m_ScrollToActiveItem = true;

	vec2 ScrollOffset(0.0f, 0.0f);
	SQmScrollRequest ScrollRequest;
	ScrollRequest.m_Profile = EQmScrollProfile::POPUP_LIST;
	ScrollRequest.m_RowExtent = pSelectionPopup->m_EntryHeight + pSelectionPopup->m_EntrySpacing;
	const SQmResolvedScrollPolicy ScrollPolicy = QmResolveScrollPolicy(ScrollRequest);
	CScrollRegionParams ScrollParams = QmScrollRegionParamsFromPolicy(ScrollPolicy);
	ScrollParams.m_HideScrollbar = !pSelectionPopup->m_Scrollable;
	ScrollParams.m_ScrollbarNoOuterMargin = true;
	ScrollParams.m_pWheelOwnerId = pSelectionPopup;
	ScrollParams.m_WheelOwnerPreRegistered = true;
	const float PopupOuterHeight = (SPopupMenu::POPUP_BORDER + SPopupMenu::POPUP_MARGIN) * 2.0f;
	const float MessageHeight = pUI->TextRender()->TextBoundingBox(pSelectionPopup->m_FontSize, pSelectionPopup->m_aMessage, -1, pSelectionPopup->m_Width).m_H;
	const auto ListPolicy = QmResolveDropdownPopupPolicy(vVisible.size(), pSelectionPopup->m_EntryHeight, pSelectionPopup->m_EntrySpacing, pSelectionPopup->m_aMessage[0] != '\0', MessageHeight, PopupOuterHeight);
	pScrollRegion->SetContentHeightForNextFrame(std::max(0.0f, ListPolicy.m_ContentHeight - PopupOuterHeight));
	const auto ExitPopup = std::find_if(pUI->m_vPopupMenus.begin(), pUI->m_vPopupMenus.end(), [pSelectionPopup](const SPopupMenu &Popup) {
		return Popup.m_pId == pSelectionPopup && Popup.m_Props.m_Animate && Popup.m_Props.m_HasAnchorSurface;
	});
	if(ExitPopup != pUI->m_vPopupMenus.end())
	{
		ExitPopup->m_vExitLabels.clear();
		ExitPopup->m_ExitListViewport = View;
	}
	pScrollRegion->Begin(&View, &ScrollOffset, &ScrollParams);
	View.y += ScrollOffset.y;

	CUIRect Slot;
	if(pSelectionPopup->m_aMessage[0] != '\0')
	{
		const STextBoundingBox TextBoundingBox = pUI->TextRender()->TextBoundingBox(pSelectionPopup->m_FontSize, pSelectionPopup->m_aMessage, -1, pSelectionPopup->m_Width);
		View.HSplitTop(TextBoundingBox.m_H, &Slot, &View);
		if(pScrollRegion->AddRect(Slot))
		{
			pUI->TextRender()->Text(Slot.x, Slot.y, pSelectionPopup->m_FontSize, pSelectionPopup->m_aMessage, Slot.w);
		}
	}

	size_t Index = 0;
	int VisibleEntries = 0;
	for(int SourceIndex : vVisible)
	{
		const auto &Entry = pSelectionPopup->m_vEntries[SourceIndex];
		if(pSelectionPopup->m_aMessage[0] != '\0' || Index != 0)
			View.HSplitTop(pSelectionPopup->m_EntrySpacing, nullptr, &View);
		View.HSplitTop(pSelectionPopup->m_EntryHeight, &Slot, &View);
		const bool ActiveEntry = pSelectionPopup->m_ActiveIndex == static_cast<int>(Index);
		if(pScrollRegion->AddRect(Slot, QmDropdownActiveItemShouldScrollIntoView(pSelectionPopup->m_ScrollToActiveItem, ActiveEntry)))
		{
			++VisibleEntries;
			// 字体预览只选择可见条目的临时面，不修改默认字体角色或清空共享图集。
			// QmClient: m_FontFaceAvailabilityCheck 供商店搜索弹层使用——条目是
			// 未安装的在线字体，只有预览面已加载的条目才切换，避免逐帧失败日志。
			if(pSelectionPopup->m_SpecialFontRenderMode)
			{
				std::string PreviewName = Entry;
				const bool FaceAvailable = pSelectionPopup->m_FontFamilySelection ? pUI->TextRender()->QmFontFamilyDefaultConfig(Entry.c_str(), PreviewName) : !pSelectionPopup->m_FontFaceAvailabilityCheck || pUI->TextRender()->QmHasCustomFace(Entry.c_str());
				pUI->TextRender()->SetFontPreviewFace(FaceAvailable ? PreviewName.c_str() : nullptr);
			}
			// 活动项与悬浮项使用同一种整行背景，避免左侧竖条与条目背景重叠。
			CButtonContainer *pButton = &pSelectionPopup->m_vButtonContainers[SourceIndex];
			const bool Hovered = pUI->HotItem() == pButton || pUI->CheckActiveItem(pButton);
			const std::optional<ColorRGBA> EntryColor = ActiveEntry ? std::optional<ColorRGBA>(pSelectionPopup->m_ActiveEntryColor) : Hovered ? pSelectionPopup->m_HoverEntryColor :
																			    std::nullopt;
			if(ExitPopup != pUI->m_vPopupMenus.end())
				ExitPopup->m_vExitLabels.push_back({Slot, Entry, pSelectionPopup->m_FontSize, pSelectionPopup->m_MinimumFontSize, pSelectionPopup->m_EntryPadding, EntryColor});
			if(pUI->DoButton_PopupMenu(pButton, Entry.c_str(), &Slot, pSelectionPopup->m_FontSize, TEXTALIGN_ML, pSelectionPopup->m_EntryPadding, pSelectionPopup->m_TransparentButtons, true, EntryColor, pSelectionPopup->m_MinimumFontSize, ui_token::dropdown::EntryInsetX(pSelectionPopup->m_FontSize, Slot.h)))
			{
				if(pUI->RegisterSelectionCommit(pSelectionPopup->m_pCommit))
				{
					pSelectionPopup->m_pSelection = &Entry;
					pSelectionPopup->m_SelectionIndex = SourceIndex;
				}
			}
		}
		++Index;
	}
	if(vVisible.empty())
		pUI->DoLabel(&View, Localize("No results"), pSelectionPopup->m_FontSize, TEXTALIGN_ML);
	// TClient
	if(pSelectionPopup->m_SpecialFontRenderMode)
		pUI->TextRender()->SetFontPreviewFace(nullptr);

	pScrollRegion->End();
	pSelectionPopup->m_ScrollToActiveItem = false;
	if(!pSelectionPopup->m_MenuUiFirstWheelLogged && pScrollRegion->WheelConsumedThisFrame())
	{
		pUI->m_MenuUiFirstWheelPerf = MenuUiPerfEnabled;
		SQmMenuUiFramePerf MenuUiPerf;
		MenuUiPerf.m_pPage = "dropdown";
		MenuUiPerf.m_pOperation = "dropdown_first_wheel";
		MenuUiPerf.m_ItemsTotal = (int)pSelectionPopup->m_vEntries.size();
		MenuUiPerf.m_ItemsVisible = VisibleEntries;
		MenuUiPerf.m_ItemsProcessed = VisibleEntries;
		MenuUiPerf.m_ItemsSkipped = maximum(0, MenuUiPerf.m_ItemsTotal - VisibleEntries);
		MenuUiPerf.m_UiMs = MenuUiPerfEnabled ? std::chrono::duration<double, std::milli>(time_get_nanoseconds() - MenuUiStartTime).count() : -1.0;
		QmLogMenuUiFramePerf(MenuUiPerf, pUI->Client());
		pSelectionPopup->m_MenuUiFirstWheelLogged = true;
	}

	return pSelectionPopup->m_pSelection == nullptr ? CUi::POPUP_KEEP_OPEN : CUi::POPUP_CLOSE_CURRENT;
}

void CUi::ShowPopupSelection(float X, float Y, SSelectionPopupContext *pContext)
{
	// 新弹层的按钮准备失败时，保留当前弹层和它的输入焦点。
	if(!RenderOnly() && pContext->m_vButtonContainers.size() < pContext->m_vEntries.size() &&
		!IsPopupOpen(pContext) && !TryResizePopupSelectionButtons(*pContext))
		return;
	const bool HasMessage = pContext->m_aMessage[0] != '\0';
	const STextBoundingBox TextBoundingBox = TextRender()->TextBoundingBox(pContext->m_FontSize, pContext->m_aMessage, -1, pContext->m_Width);
	const float OuterHeight = (SPopupMenu::POPUP_BORDER + SPopupMenu::POPUP_MARGIN) * 2;
	const float SearchHeight = pContext->m_Searchable ? pContext->m_EntryHeight + pContext->m_EntrySpacing : 0.0f;
	const size_t ItemCount = pContext->m_Searchable ? std::max<size_t>(1, pContext->m_Search.Indices().size()) : pContext->m_vEntries.size();
	pContext->m_PopupPolicy = QmResolveDropdownPopupPolicy(ItemCount, pContext->m_EntryHeight, pContext->m_EntrySpacing, HasMessage, TextBoundingBox.m_H, OuterHeight + SearchHeight);
	const float PopupHeight = pContext->m_PopupPolicy.m_PreferredHeight;
	if(pContext->m_Viewport.w <= 0.0f || pContext->m_Viewport.h <= 0.0f)
		pContext->m_Viewport = *Screen();
	const CUIRect &Viewport = pContext->m_Viewport;
	pContext->m_pUI = this;
	pContext->m_pSelection = nullptr;
	pContext->m_SelectionIndex = -1;
	pContext->m_Props.m_Corners = IGraphics::CORNER_ALL;
	// 对齐模式下记录锚点（触发按钮），让弹窗外框把按钮与列表包成一个整体。
	pContext->m_Props.m_HasAnchorSurface = pContext->m_AlignmentHeight >= 0.0f;
	pContext->m_Props.m_AnchorSurface = CUIRect{X, Y, pContext->m_Width, pContext->m_Props.m_HasAnchorSurface ? pContext->m_AlignmentHeight : 0.0f};
	// 阻断底层指针输入：点击弹窗（含触发按钮）以外区域时立即关闭弹窗。
	// 几何判定不可见的路径会在下方直接 ClosePopupMenu，阻断标志无副作用。
	pContext->m_Props.m_BlockUnderlyingPointerInput = true;
	// 动画资格（动效等级 / IClient 可用性）由 DoPopupMenu 入口统一裁决。
	pContext->m_Props.m_Animate = true;
	float PopupWidth = pContext->m_Width;
	float PopupHeightResolved = PopupHeight;
	if(pContext->m_AlignmentHeight >= 0.0f)
	{
		constexpr float Margin = SPopupMenu::POPUP_BORDER + SPopupMenu::POPUP_MARGIN;
		CUIRect AnchorRect;
		AnchorRect.x = X;
		AnchorRect.y = Y;
		AnchorRect.w = pContext->m_Width;
		AnchorRect.h = pContext->m_AlignmentHeight;
		SQmDropdownGeometryConfig GeometryConfig;
		GeometryConfig.m_Width = pContext->m_Width;
		GeometryConfig.m_Height = PopupHeight;
		GeometryConfig.m_Margin = Margin;
		GeometryConfig.m_RowHeight = pContext->m_EntryHeight;
		GeometryConfig.m_RowSpacing = pContext->m_EntrySpacing;
		GeometryConfig.m_FixedHeight = QmDropdownFixedHeight(HasMessage, TextBoundingBox.m_H, OuterHeight + SearchHeight);
		GeometryConfig.m_LeadingRowSpacing = HasMessage ? pContext->m_EntrySpacing : 0.0f;
		// 外框包裹模式：弹层与锚点按钮严格对齐（宽度/左缘），渲染端的
		// HasAlignedAnchor 判定才能稳定成立，边框连成一个整体。
		GeometryConfig.m_AlignToAnchor = true;
		const SQmDropdownGeometryResult Geometry = QmComputeDropdownPopupGeometry(AnchorRect, Viewport, GeometryConfig);
		pContext->m_AnchorVisible = Geometry.m_AnchorVisible;
		pContext->m_PopupVisible = Geometry.m_PopupVisible;
		if(!pContext->m_AnchorVisible || !pContext->m_PopupVisible)
		{
			ClosePopupMenu(pContext);
			return;
		}
		X = Geometry.m_Rect.x;
		Y = Geometry.m_Rect.y;
		PopupWidth = Geometry.m_Rect.w;
		PopupHeightResolved = Geometry.m_Rect.h;
		pContext->m_Props.m_AutoReposition = false;
		pContext->m_Props.m_Corners = Geometry.m_PlacedBelow ? IGraphics::CORNER_B : IGraphics::CORNER_T;
	}
	const CUIRect PopupRect{X, Y, PopupWidth, PopupHeightResolved};
	const bool Scrollable = pContext->m_PopupVisible && QmDropdownPopupScrollable(pContext->m_PopupPolicy, PopupHeightResolved);
	const bool BlockUnderlying = QmDropdownPopupBlocksUnderlying(pContext->m_PopupVisible);
	const bool CanRegisterWheel = BlockUnderlying && !WheelInputBlocked(pContext);
	pContext->m_Scrollable = Scrollable;
	pContext->m_BlockUnderlyingScroll = BlockUnderlying;
	pContext->m_Props.m_ClipToViewport = true;
	pContext->m_Props.m_BlockUnderlyingScroll = BlockUnderlying;
	pContext->m_Props.m_Viewport = Viewport;
	DoPopupMenu(pContext, X, Y, PopupWidth, PopupHeightResolved, pContext, PopupSelection, pContext->m_Props);
	if(CanRegisterWheel && IsPopupOpen(pContext))
		RegisterWheelOwner(pContext, EUiWheelOwnerPriority::POPUP, PopupRect, true);
}

int CUi::DoDropDown(CUIRect *pRect, int CurSelection, const char *const *pStrs, int Num, SDropDownState &State, const SDropDownProperties &DropDownProps)
{
	DoConfigTooltip(&State.m_ButtonContainer, pRect, DropDownProps.m_pConfigValue, DropDownProps.m_pSecondConfigValue);
	// 防御：选中索引必须落在 [-1, Num) 才能安全用作 pStrs 下标。索引来源包括
	// g_Config 与跨帧 UI 状态，一旦被越界写破坏（2026-09-30 崩溃报告：按钮文字
	// lambda 捕获块在两次调用之间被栈上野写覆盖成 0x2D6D6C67），直接下标访问
	// 会野读崩溃。这里收敛到合法区间：越界正值按最后一项处理，非法负值按未选中处理。
	if(Num <= 0)
	{
		CurSelection = -1;
	}
	else if(CurSelection >= Num)
	{
		CurSelection = Num - 1;
	}
	else if(CurSelection < -1)
	{
		CurSelection = -1;
	}
	const float ResolvedFontSize = DropDownProps.m_FontSize > 0.0f ? DropDownProps.m_FontSize : m_DropDownFontSize > 0.0f ? m_DropDownFontSize :
																pRect->h * ms_FontmodHeight * 0.8f;
	const auto TriggerCornerRadiusScale = [&]() {
		const auto Popup = std::find_if(m_vPopupMenus.begin(), m_vPopupMenus.end(), [&](const SPopupMenu &Entry) {
			return Entry.m_pId == &State.m_SelectionPopupContext && Entry.m_Props.m_HasAnchorSurface && Entry.m_Props.m_Corners != IGraphics::CORNER_ALL;
		});
		const vec4 FullRadius(1.0f, 1.0f, 1.0f, 1.0f);
		if(Popup == m_vPopupMenus.end())
			return FullRadius;
		float Progress = Popup->m_Closing ? 0.0f : 1.0f;
		if(const CUiV2AnimationRuntime *pAnim = QmAnimationRuntime(); pAnim && Popup->m_Props.m_Animate && g_Config.m_QmUiMotionLevel != 0)
			Progress = pAnim->GetValue(PopupAnimKey(Popup->m_pId), EUiAnimProperty::ALPHA, Progress);
		return FullRadius - ResolveRoundedSurfaceCornerRadii(std::clamp(Progress, 0.0f, 1.0f), Popup->m_Props.m_Corners);
	};
	if(RenderOnly())
	{
		if(BackgroundRender() && !DrawingSuppressed() && pRect != nullptr && pStrs != nullptr)
		{
			if(!State.m_Init)
			{
				if(!State.m_UiElement.TryInit(this, -1))
					return CurSelection;
				State.m_Init = true;
			}
			SMenuButtonProperties Props;
			Props.m_Enabled = DropDownProps.m_Enabled;
			Props.m_Checked = IsPopupOpen(&State.m_SelectionPopupContext) ? 1 : 0;
			Props.m_CornerRadiusScale = TriggerCornerRadiusScale();
			Props.m_ShowDropDownIcon = true;
			// 触发器与弹层条目同一条胶囊派生：展开前后圆角不跳档。
			Props.m_Rounding = QmDropdownEntryRadius(pRect->h);
			Props.m_HintRequiresStringCheck = true;
			Props.m_HintCanChangePositionOrSize = true;
			Props.m_FontSize = ResolvedFontSize;
			Props.m_Color = DropDownProps.m_VisualStyle.m_TriggerColor;
			DoButton_Menu(State.m_UiElement, &State.m_ButtonContainer, [CurSelection, pStrs, Num] { return CurSelection >= 0 && CurSelection < Num ? pStrs[CurSelection] : ""; }, pRect, Props);
		}
		return CurSelection;
	}
	if(State.m_SelectionPopupContext.m_pCommit && State.m_SelectionPopupContext.m_pCommit->m_Cancelled)
	{
		State.m_DropDownState.Reset();
		State.m_SelectionPopupContext.Reset();
	}

	if(!State.m_Init || !State.m_pOwnedScrollRegion)
	{
		if(!State.m_Init)
		{
			if(!State.m_UiElement.TryInit(this, -1))
				return CurSelection;
			// 滚动区分配失败后，下一帧只补建滚动区。
			State.m_Init = true;
		}
		try
		{
			State.m_pOwnedScrollRegion = std::make_shared<CScrollRegion>();
		}
		catch(const std::bad_alloc &)
		{
			return CurSelection;
		}
		State.m_pScrollRegion = State.m_SelectionPopupContext.m_pScrollRegion != nullptr ? State.m_SelectionPopupContext.m_pScrollRegion : State.m_pOwnedScrollRegion.get();
		State.m_SelectionPopupContext.m_pScrollRegion = State.m_pScrollRegion;
	}
	else if(State.m_SelectionPopupContext.m_pScrollRegion != nullptr && State.m_SelectionPopupContext.m_pScrollRegion != State.m_pScrollRegion)
		State.m_pScrollRegion = State.m_SelectionPopupContext.m_pScrollRegion;

	bool PopupOpen = IsPopupOpen(&State.m_SelectionPopupContext);
	if((PopupOpen || State.m_SelectionPopupContext.m_SelectionIndex >= 0) &&
		!QmDropdownEntriesMatch(State.m_SelectionPopupContext.m_vEntries, pStrs, Num))
	{
		ClosePopupMenu(&State.m_SelectionPopupContext);
		State.m_DropDownState.Reset();
		State.m_SelectionPopupContext.m_pCommit.reset();
		State.m_SelectionPopupContext.m_pSelection = nullptr;
		State.m_SelectionPopupContext.m_SelectionIndex = -1;
		State.m_SelectionPopupContext.m_ActiveIndex = -1;
		PopupOpen = false;
	}
	// 弹窗使用设置页最外层裁剪区，不能越过 Tab 或页面容器；卡片内容裁剪区
	// 只判断锚点是否仍完整可见，锚点滚出卡片后应关闭弹窗。
	const CUIRect Viewport = DropDownProps.m_pPopupViewport != nullptr ? *DropDownProps.m_pPopupViewport : IsClipped() ? *OutermostClipArea() :
															     *Screen();
	const CUIRect AnchorViewport = DropDownProps.m_pAnchorViewport != nullptr ? *DropDownProps.m_pAnchorViewport : IsClipped() ? *ClipArea() :
																     Viewport;
	const uint64_t SourceFrame = PopupSourceFrame();
	if(PopupOpen && !QmDropdownAnchorFullyVisible(*pRect, AnchorViewport))
	{
		ClosePopupMenu(&State.m_SelectionPopupContext);
		State.m_DropDownState.Reset();
		State.m_SelectionPopupContext.Reset();
		PopupOpen = false;
	}
	if(State.m_DropDownState.IsOpen() && !PopupOpen)
		State.m_DropDownState.Reset();

	const SQmDropdownVisualStyle &VisualStyle = DropDownProps.m_VisualStyle;
	const ColorRGBA TriggerColor = VisualStyle.m_TriggerColor;
	const auto LabelFunc = [CurSelection, pStrs]() {
		return CurSelection > -1 ? pStrs[CurSelection] : "";
	};
	if(!DropDownProps.m_Enabled)
	{
		if(DropDownProps.m_ClosePopupWhenDisabled)
		{
			if(State.m_DropDownState.Disable(PopupOpen))
				ClosePopupMenu(&State.m_SelectionPopupContext);
			State.m_SelectionPopupContext.m_SelectionIndex = -1;
			State.m_SelectionPopupContext.m_ActiveIndex = -1;
		}
		else if(QmDropdownShouldKeepPopupAliveWhenDisabled(PopupOpen, false))
		{
			State.m_SelectionPopupContext.m_Props.m_RequireSourceRefresh = DropDownProps.m_RequireSourceRefresh;
			State.m_SelectionPopupContext.m_Props.m_SourceFrame = SourceFrame;
			RefreshPopupMenuSource(&State.m_SelectionPopupContext, DropDownProps.m_RequireSourceRefresh, SourceFrame);
			// 父触发器失活后不再经过 ShowPopupSelection，但活动子列表仍需逐帧注册滚轮归属。
			// 使用栈内实际矩形，不重开弹层或重置选择、滚动与动画状态。
			if(const CUIRect *pPopupRect = GetPopupMenuRect(&State.m_SelectionPopupContext))
				RegisterWheelOwner(&State.m_SelectionPopupContext, EUiWheelOwnerPriority::POPUP, *pPopupRect, State.m_SelectionPopupContext.m_BlockUnderlyingScroll);
		}
		SMenuButtonProperties ButtonProps;
		ButtonProps.m_Enabled = false;
		ButtonProps.m_HintRequiresStringCheck = true;
		ButtonProps.m_HintCanChangePositionOrSize = true;
		ButtonProps.m_ShowDropDownIcon = true;
		// 禁用态沿用同一档胶囊，禁用只衰减不换形。
		ButtonProps.m_Rounding = QmDropdownEntryRadius(pRect->h);
		ButtonProps.m_CornerRadiusScale = TriggerCornerRadiusScale();
		ButtonProps.m_FontSize = ResolvedFontSize;
		ButtonProps.m_Color = TriggerColor;
		DoButton_Menu(State.m_UiElement, &State.m_ButtonContainer, LabelFunc, pRect, ButtonProps);
		return CurSelection;
	}

	SMenuButtonProperties Props;
	Props.m_HintRequiresStringCheck = true;
	Props.m_HintCanChangePositionOrSize = true;
	Props.m_ShowDropDownIcon = true;
	// 触发器按行高取胶囊：与弹层条目（DoButton_PopupMenu 的 RowRadius）逐位同源。
	Props.m_Rounding = QmDropdownEntryRadius(pRect->h);
	Props.m_Checked = PopupOpen ? 1 : 0;
	Props.m_CornerRadiusScale = TriggerCornerRadiusScale();
	Props.m_Flags |= BUTTONFLAG_CURRENT_HIT;
	Props.m_FontSize = ResolvedFontSize;
	Props.m_Color = TriggerColor;
	if(PopupOpen)
	{
		State.m_SelectionPopupContext.m_Props.m_RequireSourceRefresh = DropDownProps.m_RequireSourceRefresh;
		State.m_SelectionPopupContext.m_Props.m_SourceFrame = SourceFrame;
	}
	const bool TogglePressed = DoButton_Menu(State.m_UiElement, &State.m_ButtonContainer, LabelFunc, pRect, Props);

	SQmDropdownInput DropDownInput;
	DropDownInput.m_TogglePressed = TogglePressed;
	DropDownInput.m_InitialIndex = CurSelection;
	// 子弹层在自身回调中更新选择，父层只同步活动条目并处理触发按钮。
	if(PopupOpen)
		DropDownInput.m_HoveredIndex = State.m_SelectionPopupContext.m_ActiveIndex;
	const int PreviousActiveIndex = State.m_DropDownState.ActiveIndex();
	const SQmDropdownUpdateResult DropDownResult = State.m_DropDownState.Update(DropDownInput, Num);
	if(!DropDownResult.m_Opened || PopupOpen)
		State.m_SelectionPopupContext.m_ActiveIndex = State.m_DropDownState.ActiveIndex();
	if(QmDropdownShouldRequestActiveScroll(PopupOpen, PreviousActiveIndex, State.m_DropDownState.ActiveIndex()))
		State.m_SelectionPopupContext.m_ScrollToActiveItem = true;
	if(PopupOpen)
	{
		State.m_SelectionPopupContext.m_FontSize = ResolvedFontSize;
		State.m_SelectionPopupContext.m_EntryHeight = pRect->h;
		State.m_SelectionPopupContext.m_EntryPadding = pRect->h >= 20.0f ? 2.0f : 1.0f;
		State.m_SelectionPopupContext.m_Width = pRect->w;
		State.m_SelectionPopupContext.m_AlignmentHeight = pRect->h;
		State.m_SelectionPopupContext.m_Viewport = Viewport;
		State.m_SelectionPopupContext.m_Props.m_BorderColor = VisualStyle.m_PopupBorderColor;
		State.m_SelectionPopupContext.m_Props.m_BackgroundColor = VisualStyle.m_PopupBackgroundColor;
		State.m_SelectionPopupContext.m_ActiveEntryColor = DropDownProps.m_VisualStyle.m_ActiveEntryColor;
		State.m_SelectionPopupContext.m_HoverEntryColor = DropDownProps.m_VisualStyle.m_ActiveEntryColor;
		State.m_SelectionPopupContext.m_TransparentButtons = DropDownProps.m_VisualStyle.m_TransparentEntries;
		ShowPopupSelection(pRect->x, pRect->y, &State.m_SelectionPopupContext);
		PopupOpen = IsPopupOpen(&State.m_SelectionPopupContext);
		if(State.m_DropDownState.IsOpen() && !PopupOpen)
			State.m_DropDownState.Reset();
	}
	if(DropDownResult.m_Opened && !PopupOpen)
	{
		std::vector<std::string> vEntries;
		try
		{
			vEntries.reserve(Num);
			for(int i = 0; i < Num; ++i)
				vEntries.emplace_back(pStrs[i]);
		}
		catch(...)
		{
			State.m_DropDownState.Reset();
			return CurSelection;
		}

		auto &Context = State.m_SelectionPopupContext;
		const bool SpecialFontRenderMode = Context.m_SpecialFontRenderMode;
		const bool FontFaceAvailabilityCheck = Context.m_FontFaceAvailabilityCheck;
		const bool FontFamilySelection = Context.m_FontFamilySelection;
		Context.Reset();
		Context.m_Props.m_ReturnFocus = true;
		Context.m_pScrollRegion = State.m_pScrollRegion;
		Context.m_SpecialFontRenderMode = SpecialFontRenderMode;
		Context.m_FontFaceAvailabilityCheck = FontFaceAvailabilityCheck;
		Context.m_FontFamilySelection = FontFamilySelection;
		Context.m_Searchable = DropDownProps.m_Searchable;
		Context.m_FocusSearch = DropDownProps.m_Searchable;
		Context.m_Props.m_BorderColor = VisualStyle.m_PopupBorderColor;
		Context.m_Props.m_BackgroundColor = VisualStyle.m_PopupBackgroundColor;
		Context.m_ActiveEntryColor = VisualStyle.m_ActiveEntryColor;
		Context.m_HoverEntryColor = VisualStyle.m_ActiveEntryColor;
		Context.m_vEntries.swap(vEntries);
		Context.m_EntryHeight = pRect->h;
		Context.m_EntryPadding = pRect->h >= 20.0f ? 2.0f : 1.0f;
		Context.m_FontSize = ResolvedFontSize;
		Context.m_Width = pRect->w;
		Context.m_AlignmentHeight = pRect->h;
		Context.m_TransparentButtons = VisualStyle.m_TransparentEntries;
		Context.m_ActiveIndex = State.m_DropDownState.ActiveIndex();
		Context.m_Props.m_RequireSourceRefresh = DropDownProps.m_RequireSourceRefresh;
		Context.m_Props.m_SourceFrame = SourceFrame;
		Context.m_ScrollToActiveItem = true;
		Context.m_Viewport = Viewport;
		if(Context.m_Search.TryUpdate(Context.m_vEntries, Context.m_SearchInput.GetString()) != CQmDropdownSearch::EUpdateResult::FAILED)
			ShowPopupSelection(pRect->x, pRect->y, &Context);
		if(!IsPopupOpen(&Context))
		{
			State.m_DropDownState.Reset();
			Context.m_vEntries.clear();
			Context.m_vButtonContainers.clear();
			Context.m_Search.Reset();
		}
	}
	if(DropDownResult.m_Selected)
	{
		const int NewSelection = QmResolveDropdownSelection(CurSelection, DropDownResult.m_SelectedIndex, State.m_SelectionPopupContext.m_vEntries, pStrs, Num);
		ClosePopupMenu(&State.m_SelectionPopupContext);
		State.m_SelectionPopupContext.Reset();
		return NewSelection;
	}
	else if(DropDownResult.m_Closed)
	{
		ClosePopupMenu(&State.m_SelectionPopupContext);
		State.m_SelectionPopupContext.Reset();
	}
	else if(State.m_SelectionPopupContext.m_SelectionIndex >= 0)
	{
		const int NewSelection = QmResolveDropdownSelection(CurSelection, State.m_SelectionPopupContext.m_SelectionIndex, State.m_SelectionPopupContext.m_vEntries, pStrs, Num);
		State.m_DropDownState.Reset();
		State.m_SelectionPopupContext.Reset();
		return NewSelection;
	}

	return CurSelection;
}

int CUi::DoDropDown(CUIRect *pRect, int CurSelection, const char *const *pStrs, int Num, SDropDownState &State, bool Enabled)
{
	SDropDownProperties DropDownProps;
	DropDownProps.m_Enabled = Enabled;
	DropDownProps.m_ClosePopupWhenDisabled = false;
	return DoDropDown(pRect, CurSelection, pStrs, Num, State, DropDownProps);
}

namespace
{
	// 取色器二级弹窗页面布局常量（逻辑像素，外层套 ui 缩放）。
	// 弹窗宽度给到 320：底部调色板要放 4 列“色块 + 名字”，280 下名字会被截断。
	constexpr float PICKER_POPUP_WIDTH = 320.0f;
	constexpr float PICKER_TITLE_HEIGHT = 15.0f;
	constexpr float PICKER_TAB_HEIGHT = 15.0f;
	constexpr float PICKER_TAB_WIDTH = 42.0f;
	constexpr float PICKER_TAB_GAP = 2.0f;
	constexpr float PICKER_SHAPE_TOGGLE_WIDTH = 46.0f;
	constexpr float PICKER_SV_SQUARE_HEIGHT = 96.0f;
	constexpr float PICKER_WHEEL_SIZE = 112.0f;
	constexpr float PICKER_WHEEL_RING_WIDTH = 10.0f;
	constexpr float PICKER_HUE_BAR_WIDTH = 10.0f;
	constexpr float PICKER_ROW_HEIGHT = 13.0f;
	constexpr float PICKER_ROW_GAP = 2.5f;
	constexpr float PICKER_SLIDER_LABEL_WIDTH = 9.0f;
	constexpr float PICKER_SLIDER_TRACK_HEIGHT = 7.0f;
	constexpr float PICKER_VALUE_BOX_WIDTH = 30.0f;
	// Hex 行标签用“颜色代码”文案，需要容纳 4 个全角字（字号 7 时约 28u）。
	constexpr float PICKER_HEX_LABEL_WIDTH = 34.0f;

	// 用户调色板与预设统一 8 列：每行最多 8 个圆形色块，多出的自动换行。
	// 两者的色块都是圆形、同尺寸，整个调色板共用一套格子逻辑。
	constexpr int PICKER_PALETTE_COLS = 8;
	constexpr float PICKER_PALETTE_GAP = 4.0f;
	// 调色板色块统一为圆形：静止态不带描边，悬浮/选中时才出现白色反馈环。
	constexpr float PICKER_SWATCH_DIAMETER = 22.0f;
	constexpr float PICKER_SWATCH_NAME_HEIGHT = 11.0f;
	constexpr float PICKER_SWATCH_ROW_HEIGHT = PICKER_SWATCH_DIAMETER + PICKER_SWATCH_NAME_HEIGHT;
	constexpr float PICKER_SWATCH_ROW_GAP = 4.0f;
	constexpr int PICKER_PRESET_COLS = 8;
	constexpr float PICKER_PRESET_GAP = 4.0f;
	constexpr float PICKER_PRESET_ROW_HEIGHT = PICKER_SWATCH_DIAMETER + PICKER_SWATCH_NAME_HEIGHT;
	constexpr float PICKER_PRESET_ROW_GAP = 6.0f;
	constexpr float PICKER_SECTION_HEADER_HEIGHT = 14.0f;
	constexpr float PICKER_SECTION_GAP = 5.0f;
	constexpr float PICKER_PALETTE_HEADER_HEIGHT = 16.0f;
	constexpr float PICKER_PALETTE_VIEWPORT_HEIGHT = 128.0f;
	constexpr float PICKER_PALETTE_AREA_HEIGHT = PICKER_PALETTE_HEADER_HEIGHT + 2.0f + PICKER_PALETTE_VIEWPORT_HEIGHT;
	constexpr float PICKER_PALETTE_BUTTON_SIZE = 14.0f;

	// 勾选图标的字体回退字形（U+E182，与 qm_icon_registry.inc 的 CHECK 一致）。
	constexpr const char *PICKER_ICON_CHECK = "\xEE\x86\x82";

	// SV 平面渐变：底层白→纯色相，上层透明→黑。方图与色环共用。
	void PickerDrawSvGradient(CUi *pUI, const CUIRect &Area, float Hue)
	{
		ColorRGBA TL, TR, BL, BR;
		TL = BL = color_cast<ColorRGBA>(ResolveUiColorPickerSelection(Hue, 0.0f, 0.0f, 1.0f));
		TR = BR = color_cast<ColorRGBA>(ResolveUiColorPickerSelection(Hue, 1.0f, 0.0f, 1.0f));
		Area.Draw4(TL, TR, BL, BR, IGraphics::CORNER_NONE, 0.0f);

		TL = TR = ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f);
		BL = BR = ColorRGBA(0.0f, 0.0f, 0.0f, 1.0f);
		Area.Draw4(TL, TR, BL, BR, IGraphics::CORNER_NONE, 0.0f);
	}

	// 统一绘制通道轨道。轨道颜色由 qm_picker_color::ResolveChannelTrack 计算，
	// 这里只负责把离散色标连成可读的条纹；水平/垂直方向共用同一套端点。
	void PickerDrawTrack(const CUIRect &Area, const qm_picker_color::SChannelTrack &Track, bool Vertical, float Radius)
	{
		if(Track.m_NumStops < 2)
			return;

		const int Segments = Track.m_NumStops - 1;
		for(int Index = 0; Index < Segments; Index++)
		{
			ColorRGBA Start, End;
			if(Vertical)
			{
				// 竖向色相条顶部的 H=1、底部 H=0，绘制时按反向色标铺。
				Start = Track.m_aStops[Track.m_NumStops - 1 - Index];
				End = Track.m_aStops[Track.m_NumStops - 2 - Index];
			}
			else
			{
				Start = Track.m_aStops[Index];
				End = Track.m_aStops[Index + 1];
			}

			CUIRect SegmentArea = Area;
			if(Vertical)
			{
				SegmentArea.y = Area.y + Area.h * Index / (float)Segments;
				SegmentArea.h = Area.h / (float)Segments + (Index + 1 < Segments ? 0.5f : 0.0f);
			}
			else
			{
				SegmentArea.x = Area.x + Area.w * Index / (float)Segments;
				SegmentArea.w = Area.w / (float)Segments + (Index + 1 < Segments ? 0.5f : 0.0f);
			}

			int Corners = IGraphics::CORNER_NONE;
			if(Index == 0)
				Corners |= Vertical ? IGraphics::CORNER_T : IGraphics::CORNER_L;
			if(Index == Segments - 1)
				Corners |= Vertical ? IGraphics::CORNER_B : IGraphics::CORNER_R;

			if(Vertical)
				SegmentArea.Draw4(Start, Start, End, End, Corners, Radius);
			else
				SegmentArea.Draw4(Start, End, Start, End, Corners, Radius);
		}
	}

	// OKLCH 的 L/C 平面不是黑→白或白→黑的两端渐变：中间每个 L/C 组合都要
	// 经过 Oklab 逆变换，因此在 CPU 上采样 32×32 网格，再一次性提交为四边形。
	// 只复核当前色相，交互时不会产生额外纹理上传或逐帧重排。
	void PickerDrawOklchLchGradient(CUi *pUI, const CUIRect &Area, float Hue)
	{
		constexpr int Steps = 32;
		ColorRGBA aColors[Steps + 1][Steps + 1];
		for(int Y = 0; Y <= Steps; Y++)
		{
			const float Lightness = 1.0f - Y / (float)Steps;
			for(int X = 0; X <= Steps; X++)
			{
				const float Chroma = qm_picker_color::OKLCH_MAX_CHROMA * X / (float)Steps;
				aColors[Y][X] = qm_picker_color::ToRgba({Lightness, Chroma, Hue, 1.0f});
			}
		}

		IGraphics *pGraphics = pUI->Graphics();
		pGraphics->TextureClear();
		pGraphics->QuadsBegin();
		for(int Y = 0; Y < Steps; Y++)
		{
			for(int X = 0; X < Steps; X++)
			{
				const IGraphics::CQuadItem Cell(
					Area.x + Area.w * X / (float)Steps,
					Area.y + Area.h * Y / (float)Steps,
					Area.w / (float)Steps + 0.25f,
					Area.h / (float)Steps + 0.25f);
				pGraphics->SetColor4(aColors[Y][X], aColors[Y][X + 1], aColors[Y + 1][X], aColors[Y + 1][X + 1]);
				pGraphics->QuadsDrawTL(&Cell, 1);
			}
		}
		pGraphics->QuadsEnd();
	}

	// 色环：180 段纯色微段消除弦线锯齿与马赫带，红在正上方，顺时针色相递增；
	// 内外缘各一圈深色细描边收敛边缘。
	// 色环纹理：CPU 逐像素生成一次并缓存。freeform 分段扇形依赖渲染后端对
	// 四边形的三角化/剔除路径，在 Vulkan 后端下会产生鳞片状伪影且弦段渐变
	// 失真；逐像素纹理在任意后端下都平滑，边缘抗锯齿与描边直接烘焙。
	// 红在正上方，顺时针随色相递增（与 DoPickerLogic 命中映射一致）。
	IGraphics::CTextureHandle PickerWheelTexture(CUi *pUI, bool Oklch)
	{
		static IGraphics::CTextureHandle s_WheelTexture;
		static IGraphics::CTextureHandle s_OklchWheelTexture;
		IGraphics::CTextureHandle &WheelTexture = Oklch ? s_OklchWheelTexture : s_WheelTexture;
		if(WheelTexture.IsValid())
			return WheelTexture;

		constexpr int Size = 256;
		CImageInfo Info;
		Info.m_Width = Size;
		Info.m_Height = Size;
		Info.m_Format = CImageInfo::FORMAT_RGBA;
		Info.m_pData = static_cast<uint8_t *>(malloc((size_t)Size * Size * 4));
		if(Info.m_pData == nullptr)
			return WheelTexture;

		const float Center = (Size - 1) * 0.5f;
		const float Outer = Size * 0.5f - 1.0f;
		// 环宽比例按半径归一，与命中检测的 WheelInner（PICKER_WHEEL_SIZE/2 - RING_WIDTH）一致。
		const float Inner = Outer * (1.0f - PICKER_WHEEL_RING_WIDTH / (PICKER_WHEEL_SIZE * 0.5f));
		constexpr float AaWidth = 1.5f;
		constexpr float OutlineDarkness = 0.55f;
		for(int y = 0; y < Size; y++)
		{
			for(int x = 0; x < Size; x++)
			{
				const float Dx = x - Center;
				const float Dy = y - Center;
				const float Dist = std::sqrt(Dx * Dx + Dy * Dy);
				// 屏幕坐标 y 向下：色相 0 在正上方、顺时针递增。
				float Angle = std::atan2(Dy, Dx) + (float)pi * 0.5f;
				if(Angle < 0.0f)
					Angle += 2.0f * (float)pi;
				const float Hue = Angle / (2.0f * (float)pi);
				ColorRGBA Color = Oklch ?
							  qm_picker_color::ToRgba({qm_picker_color::OKLCH_HUE_REFERENCE_LIGHTNESS, qm_picker_color::OKLCH_HUE_REFERENCE_CHROMA, Hue, 1.0f}) :
							  color_cast<ColorRGBA>(ColorHSVA(Hue, 1.0f, 1.0f, 1.0f));
				// 内外缘抗锯齿。
				const float AlphaOuter = std::clamp((Outer - Dist) / AaWidth + 0.5f, 0.0f, 1.0f);
				const float AlphaInner = std::clamp((Dist - Inner) / AaWidth + 0.5f, 0.0f, 1.0f);
				const float Alpha = minimum(AlphaOuter, AlphaInner);
				// 内外缘 1px 深色描边烘焙。
				const float EdgeDist = minimum(Outer - Dist, Dist - Inner);
				const float Outline = 1.0f - std::clamp(1.0f - EdgeDist, 0.0f, 1.0f) * OutlineDarkness;
				Color = ColorRGBA(Color.r * Outline, Color.g * Outline, Color.b * Outline, Color.a * Alpha);
				uint8_t *pPixel = &Info.m_pData[(y * Size + x) * 4];
				pPixel[0] = (uint8_t)round_truncate(Color.r * 255.0f);
				pPixel[1] = (uint8_t)round_truncate(Color.g * 255.0f);
				pPixel[2] = (uint8_t)round_truncate(Color.b * 255.0f);
				pPixel[3] = (uint8_t)round_truncate(Color.a * 255.0f);
			}
		}

		WheelTexture = pUI->Graphics()->LoadTextureRawMove(Info, 0, Oklch ? "qm-picker-oklch-wheel" : "qm-picker-wheel");
		return WheelTexture;
	}

	// 色环：单张 CPU 纹理一次 quad 绘制，后端无关。
	void PickerDrawColorWheel(CUi *pUI, const CUIRect &Area, bool Oklch)
	{
		IGraphics *pGraphics = pUI->Graphics();
		const IGraphics::CTextureHandle Texture = PickerWheelTexture(pUI, Oklch);
		if(!Texture.IsValid())
			return;
		pGraphics->TextureSet(Texture);
		pGraphics->WrapClamp();
		pGraphics->QuadsBegin();
		pGraphics->SetColor(ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f));
		const IGraphics::CQuadItem Item(Area.x, Area.y, Area.w, Area.h);
		pGraphics->QuadsDrawTL(&Item, 1);
		pGraphics->QuadsEnd();
		pGraphics->WrapNormal();
	}

	struct SNamedSwatch
	{
		const char *m_pName;
		unsigned m_PackedColor; // 0xRRGGBB
	};

	struct SPresetColorGroup
	{
		const char *m_pName;
		const SNamedSwatch *m_pSwatches;
		int m_NumSwatches;
	};

	// 预设色系：固定三组，每组 8 色。名字直接画在色块下方，不再依赖悬浮提示。
	// 颜色用 sRGB 常量保存（0xRRGGBB），绘制前再转 ColorRGBA。
	const SNamedSwatch s_aPresetBasic[] = {
		{"黑", 0x000000},
		{"白", 0xffffff},
		{"红", 0xff3b30},
		{"橙", 0xff9500},
		{"黄", 0xffcc00},
		{"绿", 0x34c759},
		{"青", 0x32ade6},
		{"蓝", 0x0a84ff},
	};
	const SNamedSwatch s_aPresetMorandi[] = {
		{"雾灰", 0xb9b4ae},
		{"藕粉", 0xd8b4b0},
		{"豆沙", 0xb98a8a},
		{"苔绿", 0x8e9b87},
		{"湖蓝", 0x8fa6b2},
		{"奶咖", 0xb49b84},
		{"淡紫", 0xa79bb0},
		{"砖红", 0xa9746e},
	};
	const SNamedSwatch s_aPresetNeon[] = {
		{"电光蓝", 0x00e5ff},
		{"荧光绿", 0x39ff14},
		{"品红", 0xff00a8},
		{"亮紫", 0xb026ff},
		{"琥珀", 0xffb300},
		{"青柠", 0xc6ff00},
		{"冰蓝", 0x7df9ff},
		{"玫红", 0xff2d95},
	};
	const SPresetColorGroup s_aPresetGroups[] = {
		{"基础", s_aPresetBasic, (int)std::size(s_aPresetBasic)},
		{"莫兰迪", s_aPresetMorandi, (int)std::size(s_aPresetMorandi)},
		{"霓虹", s_aPresetNeon, (int)std::size(s_aPresetNeon)},
	};

	// 预设表与按钮容器数组必须一一对应（按“组号 * PRESET_MAX_PER_GROUP + 组内序号”取 id）。
	static_assert(std::size(s_aPresetGroups) == 3, "preset button ids sized for three groups");
	static_assert(std::size(s_aPresetBasic) <= CUi::SColorPickerPopupContext::PRESET_MAX_PER_GROUP, "preset group exceeds button slots");
	static_assert(std::size(s_aPresetMorandi) <= CUi::SColorPickerPopupContext::PRESET_MAX_PER_GROUP, "preset group exceeds button slots");
	static_assert(std::size(s_aPresetNeon) <= CUi::SColorPickerPopupContext::PRESET_MAX_PER_GROUP, "preset group exceeds button slots");

	// 「莫奈」预设组直接引用标签色板（`ui_token::tag::MONET_PALETTE`）：标签与取色器共用同一张
	// 色表，改了色板两边一起变，不会各自漂移。组内顺序就是数组顺序——按色相分组、
	// 每个色相四档（浅灰 / 浅艳 / 深灰 / 深艳），8 列布局下一行正好两个色相。
	static_assert(ui_token::tag::MONET_PALETTE_SIZE == qm_picker_palette::MONET_SWATCHES, "monet swatch button slots out of sync");
	static_assert(ui_token::tag::MONET_VARIANTS_PER_HUE == 4, "monet preset names assume four variants per hue");
	static_assert(ui_token::tag::MONET_HUE_COUNT == 12, "monet preset names table sized for twelve hues");
	const char *const s_apMonetHueNames[ui_token::tag::MONET_HUE_COUNT] = {
		"罂粟红",
		"赭橙",
		"麦黄",
		"橄榄",
		"苔绿",
		"灰绿",
		"雾青",
		"湖蓝",
		"群青",
		"紫罗兰",
		"丁香紫",
		"玫瑰粉",
	};

	ColorRGBA PickerUnpackColor(unsigned Packed)
	{
		return ColorRGBA(
			((Packed >> 16) & 0xff) / 255.0f,
			((Packed >> 8) & 0xff) / 255.0f,
			(Packed & 0xff) / 255.0f,
			1.0f);
	}

	// 调色板工作副本 → 配置串（增删改名即刻写回内存，随客户端关闭统一落盘）。
	// 与 DDNet 既有约定一致：运行期只改 g_Config，不在交互路径里做磁盘写入。
	void PickerSavePalette(CUi::SColorPickerPopupContext *pPicker)
	{
		qm_picker_palette::Serialize(g_Config.m_QmColorPickerPalette, (int)sizeof(g_Config.m_QmColorPickerPalette), pPicker->m_vPalette);
	}

	// 关闭前补提交输入框里尚未解析的文本：外部点击、ClosePopupMenu、分组收起
	// 都不会跑内容回调，这一帧刚敲进去的值只能在这里落到工作色上。
	void PickerCommitActiveTextInputs(CUi::SColorPickerPopupContext *pPicker)
	{
		const unsigned AlphaMax = pPicker->m_AlphaPercent ? 100u : 255u;
		ColorHSVA Hsv = pPicker->m_HsvaColor;
		ColorRGBA Rgb = pPicker->m_RgbaColor;
		ColorHSLA Hsl = pPicker->m_HslaColor;
		qm_picker_color::SColorOKLCH Oklch = pPicker->m_OklchColor;
		bool Changed = false;
		bool FromHex = false;
		for(int Channel = 0; Channel < 4; Channel++)
		{
			CLineInput &Input = pPicker->m_aChannelInputs[Channel];
			if(!Input.IsActive() && &Input != pPicker->m_pLastActiveInput)
				continue;
			const char *pText = Input.GetString();
			char *pEnd = nullptr;
			const long Parsed = strtol(pText, &pEnd, 10);
			if(pEnd == pText || *str_skip_whitespaces(pEnd) != '\0')
				continue;
			unsigned Max = Channel == 3 ? AlphaMax : 255u;
			if(pPicker->m_ColorMode == CUi::SColorPickerPopupContext::MODE_OKLCH)
			{
				if(Channel == 0 || Channel == 1)
					Max = 100u;
				else if(Channel == 2)
					Max = 360u;
			}
			const float Value = std::clamp<long>(Parsed, 0, (long)Max) / (float)Max;
			if(pPicker->m_ColorMode == CUi::SColorPickerPopupContext::MODE_HSVA)
			{
				if(Channel == 0)
					Hsv.h = Value;
				else if(Channel == 1)
					Hsv.s = Value;
				else if(Channel == 2)
					Hsv.v = Value;
				else
					Hsv.a = Value;
			}
			else if(pPicker->m_ColorMode == CUi::SColorPickerPopupContext::MODE_RGBA)
			{
				if(Channel == 0)
					Rgb.r = Value;
				else if(Channel == 1)
					Rgb.g = Value;
				else if(Channel == 2)
					Rgb.b = Value;
				else
					Rgb.a = Value;
			}
			else if(pPicker->m_ColorMode == CUi::SColorPickerPopupContext::MODE_HSLA)
			{
				if(Channel == 0)
					Hsl.h = Value;
				else if(Channel == 1)
					Hsl.s = Value;
				else if(Channel == 2)
					Hsl.l = Value;
				else
					Hsl.a = Value;
			}
			else if(pPicker->m_ColorMode == CUi::SColorPickerPopupContext::MODE_OKLCH)
			{
				if(Channel == 0)
					Oklch.m_L = Value;
				else if(Channel == 1)
					Oklch.m_C = Value * qm_picker_color::OKLCH_MAX_CHROMA;
				else if(Channel == 2)
					Oklch.m_H = Value;
				else
					Oklch.m_A = Value;
			}
			Changed = true;
		}
		CLineInput &Hex = pPicker->m_HexInput;
		if(Hex.IsActive() || &Hex == pPicker->m_pLastActiveInput)
		{
			ColorRGBA Parsed;
			if(qm_picker_palette::ParseHexColor(Hex.GetString(), Parsed))
			{
				if(!pPicker->m_Alpha)
					Parsed.a = Rgb.a;
				Rgb = Parsed;
				Changed = true;
				FromHex = true;
			}
		}
		if(!Changed)
			return;
		if(FromHex)
		{
			Hsl = color_cast<ColorHSLA>(Rgb);
			Hsv = color_cast<ColorHSVA>(Hsl);
			Oklch = qm_picker_color::FromRgba(Rgb);
		}
		else if(pPicker->m_ColorMode == CUi::SColorPickerPopupContext::MODE_OKLCH)
		{
			Rgb = qm_picker_color::ToRgba(Oklch);
			Hsl = color_cast<ColorHSLA>(Rgb);
			Hsv = color_cast<ColorHSVA>(Hsl);
		}
		else if(pPicker->m_ColorMode == CUi::SColorPickerPopupContext::MODE_HSVA)
		{
			Hsl = color_cast<ColorHSLA>(Hsv);
			Rgb = color_cast<ColorRGBA>(Hsl);
			Oklch = qm_picker_color::FromRgba(Rgb);
		}
		else
		{
			Hsl = color_cast<ColorHSLA>(Rgb);
			Hsv = color_cast<ColorHSVA>(Hsl);
			Oklch = qm_picker_color::FromRgba(Rgb);
		}
		pPicker->m_HsvaColor = Hsv;
		pPicker->m_RgbaColor = Rgb;
		pPicker->m_HslaColor = Hsl;
		pPicker->m_OklchColor = Oklch;
		if(pPicker->m_pHslaColor != nullptr)
			*pPicker->m_pHslaColor = Hsl.Pack(pPicker->m_Alpha);
	}

	// 绘制单个圆形色块：透明色先垫深色底，静止态不带描边；
	// Selected 是“调色板里被选中、可删除/改名”的状态，CurrentMatch 表示色值等于当前颜色。
	// 两种状态与悬浮共用同一圈白色反馈环，不再有常驻描边让深色圆看起来像方块。
	void PickerDrawSwatch(CUi *pUI, const CUIRect &Cell, const ColorRGBA &Color, bool Selected, bool CurrentMatch, bool Hovered, bool Pressed)
	{
		CUIRect DrawCell = Cell;
		if(Pressed)
			DrawCell.Margin(0.5f, &DrawCell);
		const float Radius = DrawCell.h * 0.5f;

		// 半透明颜色时绘制深色衬底
		if(Color.a < 0.99f)
			DrawRoundedSurface(pUI, DrawCell, ColorRGBA(0.15f, 0.15f, 0.15f, 1.0f), ColorRGBA(), Radius);

		ColorRGBA Ring(0.0f, 0.0f, 0.0f, 0.0f);
		float RingWidth = 0.0f;
		if(Selected || CurrentMatch)
		{
			Ring = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
			RingWidth = 2.0f;
		}
		else if(Hovered || Pressed)
		{
			Ring = ColorRGBA(1.0f, 1.0f, 1.0f, 0.9f);
			RingWidth = 1.5f;
		}

		DrawRoundedSurface(pUI, DrawCell, Color, Ring, Radius, RingWidth);
	}

	// 取色标记：色环把手、方图/饱和度把手与通道滑条把手共用同一套绘制——
	// 当前颜色填充、深色外环、白色内环，暗底亮底都能看清。
	void PickerDrawColorMarker(CUi *pUI, const CUIRect &Rect, const ColorRGBA &Color)
	{
		const float Size = std::min(Rect.w, Rect.h);
		const float Radius = Size * 0.5f;
		DrawRoundedSurface(pUI, Rect, Color, ColorRGBA(0.0f, 0.0f, 0.0f, 0.75f), Radius, 1.8f);
		CUIRect Inner = Rect;
		Inner.Margin(std::min(1.0f, Size * 0.2f), &Inner);
		DrawRoundedSurface(pUI, Inner, ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f), ColorRGBA(1.0f, 1.0f, 1.0f, 0.95f), std::min(Inner.w, Inner.h) * 0.5f, 1.0f);
	}
} // namespace

CUi::EPopupMenuFunctionResult CUi::PopupColorPicker(void *pContext, CUIRect View, bool Active)
{
	SColorPickerPopupContext *pColorPicker = static_cast<SColorPickerPopupContext *>(pContext);
	CUi *pUI = pColorPicker->m_pUI;
	pColorPicker->m_State = EEditState::NONE;
	pColorPicker->m_bCloseConsumedByCallback = false;
	pColorPicker->m_pLastActiveInput = nullptr;

	// 弹窗背板（含高斯模糊）已在 RenderPopupMenus 中绘制完成，弹窗内容一律画在
	// 背板之上。若不抑制模糊，饱和度/明度渐变里透明→黑色的明度叠加层会因顶角
	// alpha < 1 触发 CUIRect::Draw4 的 DrawRectBackdrop，把已画好的色相底色覆盖
	// 成模糊背板，选择方块因此显示为灰度渐变、不随所选色相变化。
	CUiScopedGaussianBlurSuppression PickerBlurSuppression(pUI);

	// 弹窗背板沿用 RenderPopupMenus 的主题玻璃样式（与其他二级菜单一致），
	// 此处不再叠加自绘底色。

	// 与设置页按钮、滚动条共用控件主题，让弹窗跟随用户配色。
	const SUiTheme &Theme = pUI->QmControlTheme();
	// 弹窗内的输入框、滚动区、按钮全部走 QmUi 公共组件，上下文与设置页同源。
	const IUiContext PickerCtx = ui_widget::ControlContext(pUI);

	ColorHSVA PickerColorHSV = pColorPicker->m_HsvaColor;
	ColorRGBA PickerColorRGB = pColorPicker->m_RgbaColor;
	ColorHSLA PickerColorHSL = pColorPicker->m_HslaColor;
	qm_picker_color::SColorOKLCH PickerColorOKLCH = pColorPicker->m_OklchColor;
	const auto SyncFromHsv = [&]() {
		PickerColorHSL = color_cast<ColorHSLA>(PickerColorHSV);
		PickerColorRGB = color_cast<ColorRGBA>(PickerColorHSL);
		PickerColorOKLCH = qm_picker_color::FromRgba(PickerColorRGB);
	};
	const auto SyncFromRgb = [&]() {
		PickerColorHSL = color_cast<ColorHSLA>(PickerColorRGB);
		PickerColorHSV = color_cast<ColorHSVA>(PickerColorHSL);
		PickerColorOKLCH = qm_picker_color::FromRgba(PickerColorRGB);
	};
	const auto SyncFromHsl = [&]() {
		PickerColorHSV = color_cast<ColorHSVA>(PickerColorHSL);
		PickerColorRGB = color_cast<ColorRGBA>(PickerColorHSL);
		PickerColorOKLCH = qm_picker_color::FromRgba(PickerColorRGB);
	};
	const auto SyncFromOklch = [&]() {
		PickerColorRGB = qm_picker_color::ToRgba(PickerColorOKLCH);
		PickerColorHSL = color_cast<ColorHSLA>(PickerColorRGB);
		PickerColorHSV = color_cast<ColorHSVA>(PickerColorHSL);
	};
	// 帧首颜色用于区分“用户主动改色”和“点已有色块应用颜色”：
	// 前者生成/更新自定义草稿，后者只切换当前工作色。
	const ColorRGBA FrameStartColor = PickerColorRGB;
	bool AppliedFromPalette = false;

	// ===== 标题栏：吸管图标 + 标题 + 确认/关闭 =====
	CUIRect TitleRow, Body;
	View.HSplitTop(PICKER_TITLE_HEIGHT, &TitleRow, &Body);
	CUIRect CloseButtonRect, AcceptButtonRect;
	TitleRow.VSplitRight(PICKER_TITLE_HEIGHT, &TitleRow, &CloseButtonRect);
	TitleRow.VSplitRight(PICKER_TITLE_HEIGHT + 2.0f, &TitleRow, &AcceptButtonRect);
	const bool CloseClicked = pUI->DoButton_QmIcon(&pColorPicker->m_CloseButton, EQmIcon::CLOSE, FontIcons::FONT_ICON_XMARK, 0, &CloseButtonRect, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL);
	const bool AcceptClicked = pUI->DoButton_QmIcon(&pColorPicker->m_AcceptButton, EQmIcon::CHECK, PICKER_ICON_CHECK, 0, &AcceptButtonRect, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL);

	// 标题图标用 Phosphor 吸管，取代原先容易被读成“暂停”的双色竖条徽标。
	CUIRect TitleIconRect, TitleRect;
	TitleRow.VSplitLeft(TitleRow.h, &TitleIconRect, &TitleRect);
	TitleRect.VSplitLeft(ui_token::spacing::XS, nullptr, &TitleRect);
	pUI->DrawQmIcon(TitleIconRect, EQmIcon::EYE_DROPPER, FontIcons::FONT_ICON_EYE_DROPPER, pUI->TextRender()->GetTextColor());
	pUI->DoLabel(&TitleRect, "取色器", 8.0f, TEXTALIGN_ML);

	pUI->DoSmallTooltip(&pColorPicker->m_AcceptButton, &AcceptButtonRect, "确认并保留修改");
	pUI->DoSmallTooltip(&pColorPicker->m_CloseButton, &CloseButtonRect, "取消并还原初始颜色 (ESC)");

	// 关闭不能在这里提前返回：点 ✓ 的同一帧里，数值输入框还会因为失焦提交一次，
	// 那一帧的解析与回写必须先跑完，否则“输入 100 再点 ✓”会丢掉最后这次修改。
	// 这里只记下意图，真正的回写与关闭放到函数末尾。
	const bool RestoreRequested = CloseClicked || (Active && pColorPicker->m_RenamingPaletteIndex < 0 && pUI->ConsumeHotkey(HOTKEY_ESCAPE));

	// ===== 分割线 =====
	CUIRect Divider;
	Body.HSplitTop(2.0f, nullptr, &Body);
	Body.HSplitTop(1.0f, &Divider, &Body);
	Divider.Draw(ui_token::color::BORDER_SUBTLE, IGraphics::CORNER_NONE, 0.0f);
	Body.HSplitTop(3.0f, nullptr, &Body);

	// ===== 页签行：推荐/HSVA/RGBA/HSLA + 方图/色环切换 =====
	CUIRect TabRow, MainArea;
	Body.HSplitTop(PICKER_TAB_HEIGHT, &TabRow, &MainArea);
	MainArea.HSplitTop(3.0f, nullptr, &MainArea);

	static constexpr SColorPickerPopupContext::EColorPickerMode PICKER_MODES[] = {
		SColorPickerPopupContext::MODE_HSVA,
		SColorPickerPopupContext::MODE_RGBA,
		SColorPickerPopupContext::MODE_HSLA,
		SColorPickerPopupContext::MODE_OKLCH,
	};
	static constexpr const char *PICKER_MODE_LABELS[] = {"HSVA", "RGBA", "HSLA", "OKLCH"};
	static constexpr const char *PICKER_MODE_TOOLTIPS[] = {
		"色相 / 饱和度 / 明度取色模式",
		"红 / 绿 / 蓝通道取色模式",
		"色相 / 饱和度 / 亮度取色模式",
		"OKLCH 感知均匀取色模式（L 亮度 / C 彩度 / H 色相）",
	};
	static_assert(std::size(PICKER_MODES) == std::size(PICKER_MODE_LABELS));
	static_assert(std::size(PICKER_MODES) == std::size(PICKER_MODE_TOOLTIPS));

	CUIRect ShapeToggleRect;
	TabRow.VSplitRight(PICKER_SHAPE_TOGGLE_WIDTH, &TabRow, &ShapeToggleRect);
	TabRow.VSplitRight(PICKER_TAB_GAP, &TabRow, nullptr);
	for(SColorPickerPopupContext::EColorPickerMode Mode : PICKER_MODES)
	{
		CUIRect TabButton;
		TabRow.VSplitLeft(PICKER_TAB_WIDTH, &TabButton, &TabRow);
		TabRow.VSplitLeft(PICKER_TAB_GAP, nullptr, &TabRow);
		const bool Selected = pColorPicker->m_ColorMode == Mode;
		if(pUI->DoButton_PopupMenu(&pColorPicker->m_aModeButtons[(int)Mode], PICKER_MODE_LABELS[Mode], &TabButton, 8.0f, TEXTALIGN_MC, 0.0f, true, !Selected))
		{
			pColorPicker->m_ColorMode = Mode;
		}
		pUI->DoSmallTooltip(&pColorPicker->m_aModeButtons[(int)Mode], &TabButton, PICKER_MODE_TOOLTIPS[Mode]);
		if(Selected)
		{
			// 选中页签底部强调色下划线，明确当前页。
			CUIRect TabIndicator;
			TabButton.HSplitBottom(2.0f, nullptr, &TabIndicator);
			TabIndicator.VMargin(6.0f, &TabIndicator);
			TabIndicator.Draw(Theme.m_Accent, IGraphics::CORNER_ALL, 1.0f);
		}
	}

	if(pUI->DoButton_PopupMenu(&pColorPicker->m_ShapeButton, pColorPicker->m_Shape == SColorPickerPopupContext::SHAPE_WHEEL ? "色环" : "方图", &ShapeToggleRect, 8.0f, TEXTALIGN_MC, 0.0f, false))
	{
		pColorPicker->m_Shape = pColorPicker->m_Shape == SColorPickerPopupContext::SHAPE_WHEEL ? SColorPickerPopupContext::SHAPE_SQUARE : SColorPickerPopupContext::SHAPE_WHEEL;
		g_Config.m_QmColorPickerShape = (int)pColorPicker->m_Shape;
	}
	pUI->DoSmallTooltip(&pColorPicker->m_ShapeButton, &ShapeToggleRect, "切换取色区样式（方图 / 色环）");

	// ===== 主区：取色区 + 通道行 + Hex，底部固定调色板 =====
	CUIRect PaletteArea;
	MainArea.HSplitBottom(PICKER_PALETTE_AREA_HEIGHT, &MainArea, &PaletteArea);
	MainArea.HSplitBottom(ui_token::spacing::SM, &MainArea, nullptr);
	CUIRect LeftCol = MainArea;

	// 调色板交互辅助。
	const auto StartRename = [&](int Index) {
		pColorPicker->m_RenamingPaletteIndex = Index;
		str_copy(pColorPicker->m_aRenameBuffer, pColorPicker->m_vPalette[Index].m_aName);
		pColorPicker->m_RenameInput.SetBuffer(pColorPicker->m_aRenameBuffer, sizeof(pColorPicker->m_aRenameBuffer));
		pColorPicker->m_RenameInput.Set(pColorPicker->m_aRenameBuffer);
		pColorPicker->m_RenameInput.SetCursorOffset(str_length(pColorPicker->m_aRenameBuffer));
		pUI->SetActiveItem(&pColorPicker->m_RenameInput);
	};
	const auto AddCurrentColorToPalette = [&]() {
		if((int)pColorPicker->m_vPalette.size() >= qm_picker_palette::MAX_SWATCHES)
			return;
		qm_picker_palette::SSwatch Swatch;
		// 按“第一个未占用编号”取名：按条目数 +1 会在删掉中间项后和已有名字撞车。
		qm_picker_palette::NextUniqueName(Swatch.m_aName, (int)sizeof(Swatch.m_aName), "颜色", pColorPicker->m_vPalette,
			pColorPicker->m_UndoIndex >= 0 ? &pColorPicker->m_UndoSwatch : nullptr, -1);
		Swatch.m_Color = PickerColorRGB;
		pColorPicker->m_vPalette.push_back(Swatch);
		// 新增后直接选中，改名交给标题行的 ✎ 按钮，不再强制弹输入框。
		pColorPicker->m_SelectedPaletteIndex = (int)pColorPicker->m_vPalette.size() - 1;
		pColorPicker->m_UndoIndex = -1;
		pColorPicker->m_UndoWasDraft = false;
		PickerSavePalette(pColorPicker);
	};
	// 删除/撤回都改工作副本并立刻落盘；撤回只保留最近一次删除。
	const auto DeleteSelectedColor = [&]() {
		const int Index = pColorPicker->m_SelectedPaletteIndex;
		if(Index < 0 || Index >= (int)pColorPicker->m_vPalette.size())
			return;
		pColorPicker->m_UndoSwatch = pColorPicker->m_vPalette[Index];
		pColorPicker->m_UndoIndex = Index;
		// 记下删掉的是草稿：撤回时要把草稿追踪一并恢复，否则 ✕ 取消找不到它。
		pColorPicker->m_UndoWasDraft = pColorPicker->m_DraftPaletteIndex == Index;
		pColorPicker->m_vPalette.erase(pColorPicker->m_vPalette.begin() + Index);
		pColorPicker->m_SelectedPaletteIndex = -1;
		// 删掉的正是草稿时，草稿追踪随之失效；删到它前面则整体前移。
		if(pColorPicker->m_DraftPaletteIndex == Index)
			pColorPicker->m_DraftPaletteIndex = -1;
		else if(pColorPicker->m_DraftPaletteIndex > Index)
			pColorPicker->m_DraftPaletteIndex--;
		PickerSavePalette(pColorPicker);
	};
	const auto UndoDeleteColor = [&]() {
		const int Index = pColorPicker->m_UndoIndex;
		if(Index < 0 || (int)pColorPicker->m_vPalette.size() >= qm_picker_palette::MAX_SWATCHES)
			return;
		const int Insert = std::clamp(Index, 0, (int)pColorPicker->m_vPalette.size());
		pColorPicker->m_vPalette.insert(pColorPicker->m_vPalette.begin() + Insert, pColorPicker->m_UndoSwatch);
		pColorPicker->m_SelectedPaletteIndex = Insert;
		pColorPicker->m_UndoIndex = -1;
		// 撤回的是刚删掉的草稿、且当前没有别的草稿时，恢复草稿追踪：✕ 取消仍能移除它。
		if(pColorPicker->m_UndoWasDraft && pColorPicker->m_DraftPaletteIndex < 0)
			pColorPicker->m_DraftPaletteIndex = Insert;
		else if(pColorPicker->m_DraftPaletteIndex >= Insert)
			pColorPicker->m_DraftPaletteIndex++;
		pColorPicker->m_UndoWasDraft = false;
		PickerSavePalette(pColorPicker);
	};

	{
		// ===== 取色页：主取色区（方图 / 色环）+ 通道数值行 + Hex =====
		// 弹窗高度在打开时固定，弹窗内切换形状不会再重算：取色区必须夹在可用高度内，
		// 否则切到更高的色环会把通道行与 Hex 行压进调色板标题。
		CUIRect PickerZone, RowsZone;
		const int ChannelRowCount = pColorPicker->m_Alpha ? 4 : 3;
		const float RowsHeight = (ChannelRowCount + 1) * (PICKER_ROW_HEIGHT + PICKER_ROW_GAP);
		const float PreferredZoneHeight = pColorPicker->m_Shape == SColorPickerPopupContext::SHAPE_WHEEL ? PICKER_WHEEL_SIZE : PICKER_SV_SQUARE_HEIGHT;
		const float ZoneHeight = std::min(PreferredZoneHeight, std::max(0.0f, LeftCol.h - PICKER_ROW_GAP - RowsHeight));
		LeftCol.HSplitTop(ZoneHeight, &PickerZone, &RowsZone);
		RowsZone.HSplitTop(PICKER_ROW_GAP, nullptr, &RowsZone);

		const ColorRGBA BorderColor = ColorRGBA(0.0f, 0.0f, 0.0f, 0.5f);
		CUIRect SvArea, HueArea;
		CUIRect SvHitArea, HueHitArea, WheelHitArea;
		vec2 WheelCenter(0.0f, 0.0f);
		float WheelOuter = 0.0f, WheelInner = 0.0f;
		const bool WheelShape = pColorPicker->m_Shape == SColorPickerPopupContext::SHAPE_WHEEL;
		const bool OklchMode = pColorPicker->m_ColorMode == SColorPickerPopupContext::MODE_OKLCH;
		const auto TrackSpace = [&]() {
			switch(pColorPicker->m_ColorMode)
			{
			case SColorPickerPopupContext::MODE_HSVA: return qm_picker_color::ETrackSpace::HSVA;
			case SColorPickerPopupContext::MODE_RGBA: return qm_picker_color::ETrackSpace::RGBA;
			case SColorPickerPopupContext::MODE_HSLA: return qm_picker_color::ETrackSpace::HSLA;
			case SColorPickerPopupContext::MODE_OKLCH: return qm_picker_color::ETrackSpace::OKLCH;
			default: return qm_picker_color::ETrackSpace::HSVA;
			}
		};

		if(WheelShape)
		{
			// 色环：水平居中；HSV/HSL/RGB 页环内放 SV 方图，OKLCH 页放 L/C 平面。
			const float WheelX = PickerZone.x + (PickerZone.w - PICKER_WHEEL_SIZE) * 0.5f;
			const CUIRect WheelArea{WheelX, PickerZone.y, PICKER_WHEEL_SIZE, PICKER_WHEEL_SIZE};
			WheelHitArea = WheelArea;
			WheelCenter = WheelArea.Center();
			WheelOuter = PICKER_WHEEL_SIZE * 0.5f;
			WheelInner = WheelOuter - PICKER_WHEEL_RING_WIDTH;
			const float SvSide = WheelInner * 2.0f * 0.7071f * 0.88f;
			SvArea = CUIRect{WheelCenter.x - SvSide * 0.5f, WheelCenter.y - SvSide * 0.5f, SvSide, SvSide};
			SvHitArea = SvArea;
			PickerDrawColorWheel(pUI, WheelArea, OklchMode);

			// SV 方图背景卡片与微边框
			SRoundedSurfaceParams SvBorderParams;
			SvBorderParams.m_Radius = 2.5f;
			SvBorderParams.m_BorderWidth = 1.0f;
			SvBorderParams.m_ShapeExpand = 1.0f;
			DrawRoundedSurface(pUI, SvArea, ColorRGBA(0.0f, 0.0f, 0.0f, 0.45f), ColorRGBA(1.0f, 1.0f, 1.0f, 0.18f), SvBorderParams);
			SvArea.Draw(ColorRGBA(0.0f, 0.0f, 0.0f, 0.55f), IGraphics::CORNER_NONE, 0.0f);
			if(OklchMode)
				PickerDrawOklchLchGradient(pUI, SvArea, PickerColorOKLCH.m_H);
			else
				PickerDrawSvGradient(pUI, SvArea, PickerColorHSV.x);
		}
		else
		{
			// 方图：HSV/HSL/RGB 页为 SV 平面，OKLCH 页为 L/C 平面；右侧仍是竖向色相条。
			PickerZone.VSplitRight(PICKER_HUE_BAR_WIDTH + PICKER_ROW_GAP, &SvArea, &HueHitArea);
			HueHitArea.VSplitLeft(PICKER_ROW_GAP, nullptr, &HueHitArea);
			HueArea = HueHitArea;
			SvHitArea = SvArea;
			SvArea.Draw(BorderColor, IGraphics::CORNER_NONE, 0.0f);
			SvArea.Margin(1.0f, &SvArea);
			HueArea.Draw(BorderColor, IGraphics::CORNER_NONE, 0.0f);
			HueArea.Margin(1.0f, &HueArea);
			if(OklchMode)
				PickerDrawOklchLchGradient(pUI, SvArea, PickerColorOKLCH.m_H);
			else
				PickerDrawSvGradient(pUI, SvArea, PickerColorHSV.x);

			const qm_picker_color::SChannelTrack HueTrack = qm_picker_color::ResolveChannelTrack(
				TrackSpace(), OklchMode ? 2 : 0, PickerColorHSV, PickerColorRGB, PickerColorHSL, PickerColorOKLCH);
			PickerDrawTrack(HueArea, HueTrack, true, 3.5f);
		}

		// 主取色区交互。
		float PickerX, PickerY;
		if(!WheelShape)
		{
			const EEditState ColorPickerRes = pUI->DoPickerLogic(&pColorPicker->m_ColorPickerId, &SvHitArea, &PickerX, &PickerY);
			if(ColorPickerRes != EEditState::NONE)
			{
				const float ColorX = std::clamp(PickerX - (SvArea.x - SvHitArea.x), 0.0f, SvArea.w);
				const float ColorY = std::clamp(PickerY - (SvArea.y - SvHitArea.y), 0.0f, SvArea.h);
				if(OklchMode)
				{
					PickerColorOKLCH.m_C = qm_picker_color::OKLCH_MAX_CHROMA * ColorX / std::max(SvArea.w, 1.0f);
					PickerColorOKLCH.m_L = 1.0f - ColorY / std::max(SvArea.h, 1.0f);
					SyncFromOklch();
				}
				else
				{
					PickerColorHSV = ResolveUiColorPickerSelection(PickerColorHSV.x, ColorX / std::max(SvArea.w, 1.0f), ColorY / std::max(SvArea.h, 1.0f), PickerColorHSV.a);
					SyncFromHsv();
				}
				pColorPicker->m_State = ColorPickerRes;
			}

			const EEditState HuePickerRes = pUI->DoPickerLogic(&pColorPicker->m_HuePickerId, &HueHitArea, &PickerX, &PickerY);
			if(HuePickerRes != EEditState::NONE)
			{
				const float HueY = std::clamp(PickerY - (HueArea.y - HueHitArea.y), 0.0f, HueArea.h);
				if(OklchMode)
				{
					PickerColorOKLCH.m_H = 1.0f - HueY / std::max(HueArea.h, 1.0f);
					SyncFromOklch();
				}
				else
				{
					PickerColorHSV.x = 1.0f - HueY / HueArea.h;
					SyncFromHsv();
				}
				pColorPicker->m_State = HuePickerRes;
			}
		}
		else
		{
			// 1. 中间 SV 方图交互：独立使用 m_ColorPickerId 与 SvArea，支持自由拖拽并全向自动 clamp。
			const EEditState ColorPickerRes = pUI->DoPickerLogic(&pColorPicker->m_ColorPickerId, &SvArea, &PickerX, &PickerY);
			if(ColorPickerRes != EEditState::NONE)
			{
				if(OklchMode)
				{
					PickerColorOKLCH.m_C = qm_picker_color::OKLCH_MAX_CHROMA * PickerX / std::max(SvArea.w, 1.0f);
					PickerColorOKLCH.m_L = 1.0f - PickerY / std::max(SvArea.h, 1.0f);
					SyncFromOklch();
				}
				else
				{
					PickerColorHSV = ResolveUiColorPickerSelection(
						PickerColorHSV.x,
						PickerX / std::max(SvArea.w, 1.0f),
						PickerY / std::max(SvArea.h, 1.0f),
						PickerColorHSV.a);
					SyncFromHsv();
				}
				pColorPicker->m_State = ColorPickerRes;
			}

			// 2. 色环外环交互：独立使用 m_WheelPickerId，点击外环激活，拖拽时按环心极角丝滑调相。
			const void *pWheelId = &pColorPicker->m_WheelPickerId;
			const float MouseDx = pUI->MouseX() - WheelCenter.x;
			const float MouseDy = pUI->MouseY() - WheelCenter.y;
			const float MouseDist = std::sqrt(MouseDx * MouseDx + MouseDy * MouseDy);
			const bool OverRing = (MouseDist >= WheelInner - 2.0f && MouseDist <= WheelOuter + 3.0f);
			const bool InsideSv = pUI->MouseHovered(&SvArea);

			if(pUI->CheckActiveItem(pWheelId))
			{
				if(!pUI->MouseButton(0))
				{
					pUI->SetActiveItem(nullptr);
					pColorPicker->m_State = EEditState::END;
				}
				else
				{
					float Angle = std::atan2(MouseDy, MouseDx) + (float)pi * 0.5f;
					if(Angle < 0.0f)
						Angle += 2.0f * (float)pi;
					const float Hue = std::clamp(Angle / (2.0f * (float)pi), 0.0f, 0.9999f);
					if(OklchMode)
					{
						PickerColorOKLCH.m_H = Hue;
						SyncFromOklch();
					}
					else
					{
						PickerColorHSV.x = Hue;
						SyncFromHsv();
					}
					pColorPicker->m_State = EEditState::EDITING;
				}
			}
			else if(OverRing && !InsideSv)
			{
				pUI->SetHotItem(pWheelId);
				if(pUI->MouseButtonClicked(0))
				{
					pUI->SetActiveItem(pWheelId);
					float Angle = std::atan2(MouseDy, MouseDx) + (float)pi * 0.5f;
					if(Angle < 0.0f)
						Angle += 2.0f * (float)pi;
					const float Hue = std::clamp(Angle / (2.0f * (float)pi), 0.0f, 0.9999f);
					if(OklchMode)
					{
						PickerColorOKLCH.m_H = Hue;
						SyncFromOklch();
					}
					else
					{
						PickerColorHSV.x = Hue;
						SyncFromHsv();
					}
					pColorPicker->m_State = EEditState::START;
				}
			}
		}

		// ===== 通道滑条行：语义渐变轨道 + 圆形滑块 + 数值小输入框（拖动与输入双向）=====
		// A 通道的量程随存储方式变化：直接存 alpha 字节时是 0..255；配置里是
		// 「颜色 + 不透明度百分比」时，百分比才是权威值，用 0..255 会让 100 这类
		// 中间值在百分比往返中被舍成 99（100/255 → 39% → 99）。
		const unsigned AlphaMax = pColorPicker->m_AlphaPercent ? 100u : 255u;
		const unsigned OldA = round_to_int(PickerColorHSV.a * AlphaMax);
		const auto DoChannelSliderRow = [&](int ChannelIndex, const char *pLabel, unsigned CurValue, unsigned MaxValue = 255u) -> SEditResult<int64_t> {
			CUIRect RowRect;
			RowsZone.HSplitTop(PICKER_ROW_HEIGHT, &RowRect, &RowsZone);
			RowsZone.HSplitTop(PICKER_ROW_GAP, nullptr, &RowsZone);

			CUIRect LabelRect, SliderRect, ValueRect;
			RowRect.VSplitLeft(PICKER_SLIDER_LABEL_WIDTH, &LabelRect, &SliderRect);
			SliderRect.VSplitRight(PICKER_VALUE_BOX_WIDTH, &SliderRect, &ValueRect);
			SliderRect.VSplitRight(ui_token::spacing::XS, &SliderRect, nullptr);

			pUI->DoLabel(&LabelRect, pLabel, 7.5f, TEXTALIGN_ML);

			// 复用滚动条的输入与几何：滑块行程、点击跳转、拖拽与热项语义都与
			// 设置页滑条同源，这里只把轨道换成通道语义渐变。
			const float TrackT = std::clamp(CurValue / (float)MaxValue, 0.0f, 1.0f);
			const float NewTrackT = pUI->DoScrollbarHLogic(&pColorPicker->m_aValueSelectorIds[ChannelIndex], &SliderRect, TrackT);
			const ui_widget::SHorizontalSliderLayout SliderLayout = ui_widget::ResolveHorizontalSliderLayout(SliderRect, NewTrackT);
			int64_t NewValue = round_to_int(NewTrackT * MaxValue);
			EEditState ResultState = EEditState::NONE;
			if(NewValue != (int64_t)CurValue)
				ResultState = pUI->CheckActiveItem(&pColorPicker->m_aValueSelectorIds[ChannelIndex]) ? EEditState::EDITING : EEditState::ONE_GO;

			// 渐变轨道按滑块的圆心行程内缩，滑块在 0 / 255 时也完整落在轨道内。
			CUIRect TrackBar{SliderLayout.m_Track.x, SliderRect.y + (SliderRect.h - PICKER_SLIDER_TRACK_HEIGHT) * 0.5f, SliderLayout.m_Track.w, PICKER_SLIDER_TRACK_HEIGHT};
			const qm_picker_color::SChannelTrack Track = qm_picker_color::ResolveChannelTrack(
				TrackSpace(), ChannelIndex, PickerColorHSV, PickerColorRGB, PickerColorHSL, PickerColorOKLCH);
			const auto DrawTrack = [&](const CUIRect &Rect, float Radius) {
				PickerDrawTrack(Rect, Track, false, Radius);
			};
			// 边框跟随轨道自身的渐变：先画大 1px 的同款渐变，再叠轨道本体，
			// 露出的 1px 就是渐变描边，不再出现和彩色轨道打架的黑色硬边。
			CUIRect BorderBar = TrackBar;
			BorderBar.Margin(-1.0f, &BorderBar);
			// 再外一层固定浅描边：纯黑轨道（如 OKLCH 的 C/H 在极端值）也必须
			// 有可见边界，不能只靠渐变描边自证存在。
			CUIRect OutlineBar = BorderBar;
			OutlineBar.Margin(-1.0f, &OutlineBar);
			OutlineBar.Draw(ui_token::color::CONTAINER_BORDER, IGraphics::CORNER_ALL, 5.5f);
			DrawTrack(BorderBar, 4.5f);
			DrawTrack(TrackBar, 3.5f);

			// 数值输入框走公共 InputField：外壳、圆角、聚焦强调环都由 UiForms 统一定义，
			// 不再自绘底板。非编辑态回显当前值，编辑态实时提交合法数字。
			CLineInput &Input = pColorPicker->m_aChannelInputs[ChannelIndex];
			if(!Input.IsActive())
			{
				str_format(pColorPicker->m_aacChannelBuffers[ChannelIndex], sizeof(pColorPicker->m_aacChannelBuffers[ChannelIndex]), "%u", CurValue);
				Input.Set(pColorPicker->m_aacChannelBuffers[ChannelIndex]);
			}
			else
			{
				pColorPicker->m_pLastActiveInput = &Input;
			}
			ui_widget::SInputFieldOptions ValueField;
			ValueField.m_FontSize = 6.5f;
			ValueField.m_TextAlign = TEXTALIGN_MC;
			if(ui_widget::InputField(PickerCtx, &Input, ValueRect, ValueField).m_Changed)
			{
				const char *pText = pColorPicker->m_aacChannelBuffers[ChannelIndex];
				char *pEnd = nullptr;
				const long Parsed = strtol(pText, &pEnd, 10);
				if(pEnd != pText && *str_skip_whitespaces(pEnd) == '\0')
				{
					NewValue = std::clamp<long>(Parsed, 0, MaxValue);
					ResultState = EEditState::ONE_GO;
				}
			}

			// 通道把手与色环、方图共用取色标记样式：当前色填充 + 深/白双环，
			// 悬停或拖动时向外扩 1~2px，几何反馈与滚动条一致。
			const auto HandleLayout = ui_widget::ResolveHorizontalSliderLayout(SliderRect, std::clamp(NewValue / (float)MaxValue, 0.0f, 1.0f));
			CUIRect HandleRect = HandleLayout.m_Handle;
			const bool HandlePressed = pUI->CheckActiveItem(&pColorPicker->m_aValueSelectorIds[ChannelIndex]);
			const bool HandleHot = HandlePressed || pUI->VisualHotItem(&pColorPicker->m_aValueSelectorIds[ChannelIndex]);
			if(HandleHot)
				HandleRect.Margin(HandlePressed ? -2.0f : -1.0f, &HandleRect);
			PickerDrawColorMarker(pUI, HandleRect, PickerColorRGB);

			return SEditResult<int64_t>{ResultState, NewValue};
		};

		if(pColorPicker->m_ColorMode == SColorPickerPopupContext::MODE_HSVA)
		{
			const unsigned OldH = round_to_int(PickerColorHSV.h * 255.0f);
			const unsigned OldS = round_to_int(PickerColorHSV.s * 255.0f);
			const unsigned OldV = round_to_int(PickerColorHSV.v * 255.0f);

			const auto [StateH, H] = DoChannelSliderRow(0, "H", OldH);
			const auto [StateS, S] = DoChannelSliderRow(1, "S", OldS);
			const auto [StateV, V] = DoChannelSliderRow(2, "V", OldV);
			int64_t A = OldA;
			EEditState StateA = EEditState::NONE;
			if(pColorPicker->m_Alpha)
			{
				const auto [StateTmp, ValueTmp] = DoChannelSliderRow(3, "A", OldA, AlphaMax);
				StateA = StateTmp;
				A = ValueTmp;
			}

			if(OldH != (unsigned)H || OldS != (unsigned)S || OldV != (unsigned)V || OldA != (unsigned)A)
			{
				PickerColorHSV = ColorHSVA(H / 255.0f, S / 255.0f, V / 255.0f, A / (float)AlphaMax);
				SyncFromHsv();
			}
			for(auto State : {StateH, StateS, StateV, StateA})
			{
				if(State != EEditState::NONE)
				{
					pColorPicker->m_State = State;
					break;
				}
			}
		}
		else if(pColorPicker->m_ColorMode == SColorPickerPopupContext::MODE_RGBA)
		{
			const unsigned OldR = round_to_int(PickerColorRGB.r * 255.0f);
			const unsigned OldG = round_to_int(PickerColorRGB.g * 255.0f);
			const unsigned OldB = round_to_int(PickerColorRGB.b * 255.0f);

			const auto [StateR, R] = DoChannelSliderRow(0, "R", OldR);
			const auto [StateG, G] = DoChannelSliderRow(1, "G", OldG);
			const auto [StateB, B] = DoChannelSliderRow(2, "B", OldB);
			int64_t A = OldA;
			EEditState StateA = EEditState::NONE;
			if(pColorPicker->m_Alpha)
			{
				const auto [StateTmp, ValueTmp] = DoChannelSliderRow(3, "A", OldA, AlphaMax);
				StateA = StateTmp;
				A = ValueTmp;
			}

			if(OldR != (unsigned)R || OldG != (unsigned)G || OldB != (unsigned)B || OldA != (unsigned)A)
			{
				PickerColorRGB = ColorRGBA(R / 255.0f, G / 255.0f, B / 255.0f, A / (float)AlphaMax);
				SyncFromRgb();
			}
			for(auto State : {StateR, StateG, StateB, StateA})
			{
				if(State != EEditState::NONE)
				{
					pColorPicker->m_State = State;
					break;
				}
			}
		}
		else if(pColorPicker->m_ColorMode == SColorPickerPopupContext::MODE_HSLA)
		{
			const unsigned OldH = round_to_int(PickerColorHSL.h * 255.0f);
			const unsigned OldS = round_to_int(PickerColorHSL.s * 255.0f);
			const unsigned OldL = round_to_int(PickerColorHSL.l * 255.0f);

			const auto [StateH, H] = DoChannelSliderRow(0, "H", OldH);
			const auto [StateS, S] = DoChannelSliderRow(1, "S", OldS);
			const auto [StateL, L] = DoChannelSliderRow(2, "L", OldL);
			int64_t A = OldA;
			EEditState StateA = EEditState::NONE;
			if(pColorPicker->m_Alpha)
			{
				const auto [StateTmp, ValueTmp] = DoChannelSliderRow(3, "A", OldA, AlphaMax);
				StateA = StateTmp;
				A = ValueTmp;
			}

			if(OldH != (unsigned)H || OldS != (unsigned)S || OldL != (unsigned)L || OldA != (unsigned)A)
			{
				PickerColorHSL = ColorHSLA(H / 255.0f, S / 255.0f, L / 255.0f, A / (float)AlphaMax);
				SyncFromHsl();
			}
			for(auto State : {StateH, StateS, StateL, StateA})
			{
				if(State != EEditState::NONE)
				{
					pColorPicker->m_State = State;
					break;
				}
			}
		}
		else if(pColorPicker->m_ColorMode == SColorPickerPopupContext::MODE_OKLCH)
		{
			const unsigned OldL = round_to_int(PickerColorOKLCH.m_L * 100.0f);
			const unsigned OldC = round_to_int(PickerColorOKLCH.m_C / qm_picker_color::OKLCH_MAX_CHROMA * 100.0f);
			const unsigned OldH = round_to_int(PickerColorOKLCH.m_H * 360.0f);

			const auto [StateL, L] = DoChannelSliderRow(0, "L", OldL, 100u);
			const auto [StateC, C] = DoChannelSliderRow(1, "C", OldC, 100u);
			const auto [StateH, H] = DoChannelSliderRow(2, "H", OldH, 360u);
			int64_t A = OldA;
			EEditState StateA = EEditState::NONE;
			if(pColorPicker->m_Alpha)
			{
				const auto [StateTmp, ValueTmp] = DoChannelSliderRow(3, "A", OldA, AlphaMax);
				StateA = StateTmp;
				A = ValueTmp;
			}

			if(OldL != (unsigned)L || OldC != (unsigned)C || OldH != (unsigned)H || OldA != (unsigned)A)
			{
				PickerColorOKLCH.m_L = L / 100.0f;
				PickerColorOKLCH.m_C = C / 100.0f * qm_picker_color::OKLCH_MAX_CHROMA;
				PickerColorOKLCH.m_H = H / 360.0f;
				PickerColorOKLCH.m_A = A / (float)AlphaMax;
				SyncFromOklch();
			}
			for(auto State : {StateL, StateC, StateH, StateA})
			{
				if(State != EEditState::NONE)
				{
					pColorPicker->m_State = State;
					break;
				}
			}
		}
		else
		{
			dbg_assert_failed("Color picker mode invalid: %d", (int)pColorPicker->m_ColorMode);
		}

		// Hex 行：常驻输入框，#RRGGBB[AA] 实时解析（所有取色模式共享）。
		// 标签用“颜色代码”文案（不加图标），输入框沿用同款深色底板。
		{
			CUIRect RowRect;
			RowsZone.HSplitTop(PICKER_ROW_HEIGHT, &RowRect, &RowsZone);
			RowsZone.HSplitTop(PICKER_ROW_GAP, nullptr, &RowsZone);
			CUIRect LabelRect, HexBox;
			RowRect.VSplitLeft(PICKER_HEX_LABEL_WIDTH, &LabelRect, &HexBox);
			pUI->DoLabel(&LabelRect, "颜色代码", 7.0f, TEXTALIGN_ML);

			const unsigned OldHex = PickerColorRGB.PackAlphaLast(pColorPicker->m_Alpha);
			if(!pColorPicker->m_HexInput.IsActive())
			{
				str_format(pColorPicker->m_aHexBuffer, sizeof(pColorPicker->m_aHexBuffer), pColorPicker->m_Alpha ? "#%08x" : "#%06x", OldHex);
				pColorPicker->m_HexInput.Set(pColorPicker->m_aHexBuffer);
			}
			else
			{
				pColorPicker->m_pLastActiveInput = &pColorPicker->m_HexInput;
			}
			ui_widget::SInputFieldOptions HexField;
			HexField.m_FontSize = 7.0f;
			HexField.m_TextAlign = TEXTALIGN_ML;
			const bool HexChanged = ui_widget::InputField(PickerCtx, &pColorPicker->m_HexInput, HexBox, HexField).m_Changed;
			pUI->DoSmallTooltip(&pColorPicker->m_HexInput, &HexBox, "支持 3/4/6/8 位十六进制颜色（例如 #F00、#FF0000）");
			if(HexChanged)
			{
				ColorRGBA ParsedColor;
				if(qm_picker_palette::ParseHexColor(pColorPicker->m_aHexBuffer, ParsedColor))
				{
					const float OldAlphaFloat = PickerColorRGB.a;
					PickerColorRGB = ParsedColor;
					if(!pColorPicker->m_Alpha)
						PickerColorRGB.a = OldAlphaFloat;
					SyncFromRgb();
					pColorPicker->m_State = EEditState::ONE_GO;
				}
			}
		}

		// 标记点：与色环、通道滑条共用同一套取色标记（当前色 + 深/白双环）。
		const float PlaneX = OklchMode ? PickerColorOKLCH.m_C / qm_picker_color::OKLCH_MAX_CHROMA : PickerColorHSV.y;
		const float PlaneY = OklchMode ? PickerColorOKLCH.m_L : PickerColorHSV.z;
		const float MarkerX = SvArea.x + SvArea.w * PlaneX;
		const float MarkerY = SvArea.y + SvArea.h * (1.0f - PlaneY);
		const CUIRect ColorMarker{MarkerX - 4.5f, MarkerY - 4.5f, 9.0f, 9.0f};
		PickerDrawColorMarker(pUI, ColorMarker, PickerColorRGB);

		if(!WheelShape)
		{
			const float Hue = OklchMode ? PickerColorOKLCH.m_H : PickerColorHSV.x;
			CUIRect HueMarker;
			HueArea.Margin(-2.5f, &HueMarker);
			HueMarker.h = 6.5f;
			HueMarker.y = (HueArea.y + HueArea.h * (1.0f - Hue)) - HueMarker.h / 2.0f;

			const ColorRGBA HueMarkerColor = OklchMode ? PickerColorRGB : color_cast<ColorRGBA>(ColorHSVA(Hue, 1.0f, 1.0f, 1.0f));
			const float HueMarkerOutlineColor = Hue > 0.75f ? 1.0f : 0.0f;
			const ColorRGBA HueMarkerOutline = ColorRGBA(HueMarkerOutlineColor, HueMarkerOutlineColor, HueMarkerOutlineColor, 1.0f);
			DrawRoundedSurface(pUI, HueMarker, HueMarkerColor, HueMarkerOutline, 1.2f, 1.2f);
		}
		else
		{
			const float Hue = OklchMode ? PickerColorOKLCH.m_H : PickerColorHSV.x;
			const float MarkerAngle = Hue * 2.0f * (float)pi - (float)pi * 0.5f;
			const float MarkerRadius = (WheelOuter + WheelInner) * 0.5f;
			const vec2 WheelMarkerPos = WheelCenter + direction(MarkerAngle) * MarkerRadius;
			const float HandleR = (WheelOuter - WheelInner) * 0.5f;
			const CUIRect WheelMarkerShadow{WheelMarkerPos.x - HandleR, WheelMarkerPos.y - HandleR + 0.6f, HandleR * 2.0f, HandleR * 2.0f};
			DrawRoundedSurface(pUI, WheelMarkerShadow, ColorRGBA(0.0f, 0.0f, 0.0f, 0.4f), ColorRGBA(), HandleR, 0.0f);
			const CUIRect WheelMarker{WheelMarkerPos.x - HandleR, WheelMarkerPos.y - HandleR, HandleR * 2.0f, HandleR * 2.0f};
			PickerDrawColorMarker(pUI, WheelMarker, PickerColorRGB);
		}
	}

	// ===== 自定义草稿：用户主动改色时在调色板末尾维护一条「自定义 N」=====
	// 点已有色块只是应用颜色，不算改色；拖动滑块、输入通道值或 hex 才算。
	// 草稿实时跟随当前工作色：✓ 保留成正式色块，✕ 在关闭时移除。
	if(!RestoreRequested && !AppliedFromPalette && PickerColorRGB.PackAlphaLast() != FrameStartColor.PackAlphaLast())
	{
		if(pColorPicker->m_DraftPaletteIndex < 0)
		{
			if((int)pColorPicker->m_vPalette.size() < qm_picker_palette::MAX_SWATCHES)
			{
				qm_picker_palette::SSwatch Draft{};
				Draft.m_Color = PickerColorRGB;
				// 待撤回的色块此刻不在列表里，撤回后却会插回：取名时一并当作已占用。
				qm_picker_palette::NextUniqueName(Draft.m_aName, (int)sizeof(Draft.m_aName), "自定义", pColorPicker->m_vPalette,
					pColorPicker->m_UndoIndex >= 0 ? &pColorPicker->m_UndoSwatch : nullptr, -1);
				pColorPicker->m_vPalette.push_back(Draft);
				pColorPicker->m_DraftPaletteIndex = (int)pColorPicker->m_vPalette.size() - 1;
				PickerSavePalette(pColorPicker);
			}
		}
		else if(pColorPicker->m_DraftPaletteIndex < (int)pColorPicker->m_vPalette.size())
		{
			pColorPicker->m_vPalette[pColorPicker->m_DraftPaletteIndex].m_Color = PickerColorRGB;
			PickerSavePalette(pColorPicker);
		}
	}

	// ===== 底部：调色板（标题行 + 可滚动网格；名字直接显示在色块下方）=====
	{
		CUIRect HeaderRow, Viewport;
		PaletteArea.HSplitTop(PICKER_PALETTE_HEADER_HEIGHT, &HeaderRow, &Viewport);
		Viewport.HSplitTop(2.0f, nullptr, &Viewport);

		// 操作按钮右对齐，＋ 固定在最右；其余按钮常驻显示，不可用时置灰，
		// 避免“按钮位置预留但不渲染”导致 ＋ 看着没有贴右。
		CUIRect AddRect, RenameRect, DeleteRect, UndoRect, ButtonsRow = HeaderRow;
		ButtonsRow.VSplitRight(PICKER_PALETTE_BUTTON_SIZE, &ButtonsRow, &AddRect);
		ButtonsRow.VSplitRight(ui_token::spacing::XS, &ButtonsRow, nullptr);
		ButtonsRow.VSplitRight(PICKER_PALETTE_BUTTON_SIZE, &ButtonsRow, &RenameRect);
		ButtonsRow.VSplitRight(ui_token::spacing::XS, &ButtonsRow, nullptr);
		ButtonsRow.VSplitRight(PICKER_PALETTE_BUTTON_SIZE, &ButtonsRow, &DeleteRect);
		ButtonsRow.VSplitRight(ui_token::spacing::XS, &ButtonsRow, nullptr);
		ButtonsRow.VSplitRight(PICKER_PALETTE_BUTTON_SIZE, &ButtonsRow, &UndoRect);
		ButtonsRow.VSplitRight(ui_token::spacing::SM, &ButtonsRow, nullptr);

		const int NumSwatches = (int)pColorPicker->m_vPalette.size();
		const bool CanAdd = NumSwatches < qm_picker_palette::MAX_SWATCHES;
		const int SelectedIndex = pColorPicker->m_SelectedPaletteIndex;
		const bool HasSelection = SelectedIndex >= 0 && SelectedIndex < NumSwatches;

		if(pColorPicker->m_RenamingPaletteIndex >= 0 && pColorPicker->m_RenamingPaletteIndex < NumSwatches)
		{
			// 改名占用标题行左侧区域，网格保持可见；Enter/失焦提交，Esc 取消。
			const int Index = pColorPicker->m_RenamingPaletteIndex;
			CUIRect ChipRect, InputRect;
			ButtonsRow.VSplitLeft(PICKER_SWATCH_DIAMETER, &ChipRect, &InputRect);
			InputRect.VSplitLeft(ui_token::spacing::XS, nullptr, &InputRect);
			DrawRoundedSurface(pUI, ChipRect, pColorPicker->m_vPalette[Index].m_Color, ColorRGBA(1.0f, 1.0f, 1.0f, 0.5f), 2.5f, 1.0f);

			const bool WasActive = pColorPicker->m_RenameInput.IsActive();
			ui_widget::SInputFieldOptions RenameField;
			RenameField.m_FontSize = 6.5f;
			RenameField.m_TextAlign = TEXTALIGN_ML;
			ui_widget::InputField(PickerCtx, &pColorPicker->m_RenameInput, InputRect, RenameField);

			const bool SaveConfirmed = pUI->ConsumeHotkey(HOTKEY_ENTER) || (WasActive && !pColorPicker->m_RenameInput.IsActive());
			const bool Canceled = pUI->ConsumeHotkey(HOTKEY_ESCAPE);
			if(SaveConfirmed)
			{
				char aName[qm_picker_palette::MAX_NAME_BYTES];
				str_copy(aName, pColorPicker->m_aRenameBuffer, (int)sizeof(aName));
				qm_picker_palette::SanitizeName(aName, (int)sizeof(aName));
				if(aName[0] == '\0')
					qm_picker_palette::NextUniqueName(aName, (int)sizeof(aName), "颜色", pColorPicker->m_vPalette, nullptr, Index);
				str_copy(pColorPicker->m_vPalette[Index].m_aName, aName);
				// 用户显式命名后它就是正式色块：脱离草稿追踪，后续改色不再改它，✕ 也不再删它。
				if(pColorPicker->m_DraftPaletteIndex == Index)
					pColorPicker->m_DraftPaletteIndex = -1;
				pColorPicker->m_RenamingPaletteIndex = -1;
				PickerSavePalette(pColorPicker);
			}
			else if(Canceled)
			{
				pColorPicker->m_RenamingPaletteIndex = -1;
			}
		}
		else
		{
			pColorPicker->m_RenamingPaletteIndex = -1;
			// 标题右侧的暗淡提示：默认说明改名入口，悬浮某个按钮时切换成该按钮的动作。
			// 弹窗内气泡也已在组件层修好，这里保留行内提示作为不移动视线就能看到的说明。
			const char *pHint = "点名字改名";
			if(pUI->MouseHovered(&AddRect))
				pHint = CanAdd ? "保存当前颜色" : "调色板已满";
			else if(pUI->MouseHovered(&RenameRect))
				pHint = "重命名选中颜色";
			else if(pUI->MouseHovered(&DeleteRect))
				pHint = "删除选中颜色";
			else if(pUI->MouseHovered(&UndoRect))
				pHint = "撤回上一次删除";

			CUIRect PaletteTitleRect = ButtonsRow, HintRect;
			PaletteTitleRect.VSplitLeft(22.0f, &PaletteTitleRect, &HintRect);
			HintRect.VSplitLeft(ui_token::spacing::XS, nullptr, &HintRect);
			pUI->DoLabel(&PaletteTitleRect, "调色板", 7.0f, TEXTALIGN_ML);
			pUI->TextRender()->TextColor(ui_token::color::TEXT_SECONDARY);
			pUI->DoLabel(&HintRect, pHint, 6.0f, TEXTALIGN_ML);
			pUI->TextRender()->TextColor(pUI->TextRender()->DefaultTextColor());
		}

		if(pUI->DoButton_QmIcon(&pColorPicker->m_AddPaletteButton, EQmIcon::PLUS, FontIcons::FONT_ICON_PLUS, 0, &AddRect, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, CanAdd) && CanAdd)
			AddCurrentColorToPalette();

		if(pUI->DoButton_QmIcon(&pColorPicker->m_RenamePaletteButton, EQmIcon::PENCIL, FontIcons::FONT_ICON_PENCIL, 0, &RenameRect, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, HasSelection) && HasSelection)
			StartRename(SelectedIndex);

		if(pUI->DoButton_QmIcon(&pColorPicker->m_DeletePaletteButton, EQmIcon::TRASH, FontIcons::FONT_ICON_TRASH, 0, &DeleteRect, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, HasSelection) && HasSelection)
			DeleteSelectedColor();

		// 撤回要在容量允许时才可点：调色板被草稿/＋ 填满后，撤回会静默失效。
		const bool CanUndo = pColorPicker->m_UndoIndex >= 0 && (int)pColorPicker->m_vPalette.size() < qm_picker_palette::MAX_SWATCHES;
		if(pUI->DoButton_QmIcon(&pColorPicker->m_UndoPaletteButton, EQmIcon::UNDO, FontIcons::FONT_ICON_UNDO, 0, &UndoRect, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, CanUndo) && CanUndo)
			UndoDeleteColor();

		// 滚动区与设置页/弹窗列表同源：CScrollRegion 负责裁剪、滚轮、滚动条拖动与缓动；
		// 滑块颜色显式取主题强调色，和设置页滚动条走同一条渲染路径。
		static CScrollRegion s_aPaletteScrollRegions[2];
		const int RenderContext = pUI->RenderingPopupMenus() ? 1 : 0;
		CScrollRegion &PaletteScroll = s_aPaletteScrollRegions[RenderContext];
		CScrollRegionParams ScrollParams = QmScrollRegionParamsForSize(EQmScrollSize::SMALL);
		ScrollParams.m_Interactive = Active;
		ScrollParams.m_WheelOwnerPriority = EUiWheelOwnerPriority::POPUP;
		ScrollParams.m_pWheelOwnerId = pColorPicker;
		ScrollParams.m_ScrollbarAlwaysReserved = true;
		static ColorRGBA s_PaletteSliderAccent;
		s_PaletteSliderAccent = Theme.m_Accent.WithAlpha(1.0f);
		ScrollParams.m_pSliderThemeColor = &s_PaletteSliderAccent;
		ScrollParams.m_SliderColor = s_PaletteSliderAccent;
		ScrollParams.m_SliderColorHover = s_PaletteSliderAccent;
		ScrollParams.m_SliderColorGrabbed = s_PaletteSliderAccent;

		vec2 ScrollOffset(0.0f, 0.0f);
		CUIRect ViewportRect = Viewport;
		PaletteScroll.Begin(&ViewportRect, &ScrollOffset, &ScrollParams);
		CUIRect Content = ViewportRect;
		Content.y += ScrollOffset.y;
		// 4 列等分；色块固定高度，名字行贴在下面。
		const float CellWidth = (Content.w - (PICKER_PALETTE_COLS - 1) * PICKER_PALETTE_GAP) / PICKER_PALETTE_COLS;
		const auto ColorMatchesCurrent = [&](const ColorRGBA &Color) {
			return std::fabs(Color.r - PickerColorRGB.r) < 0.002f && std::fabs(Color.g - PickerColorRGB.g) < 0.002f &&
			       std::fabs(Color.b - PickerColorRGB.b) < 0.002f && std::fabs(Color.a - PickerColorRGB.a) < 0.002f;
		};
		// 用户色块与预设共用一套格子逻辑，只有列数与间距不同；色块本身都是圆形。
		struct SPickerCellGeometry
		{
			float m_CellWidth;
			float m_Gap;
			float m_SwatchWidth;
			float m_SwatchHeight;
		};
		const SPickerCellGeometry UserCell{CellWidth, PICKER_PALETTE_GAP, std::min(CellWidth, PICKER_SWATCH_DIAMETER), PICKER_SWATCH_DIAMETER};
		const float PresetCellWidth = (Content.w - (PICKER_PRESET_COLS - 1) * PICKER_PRESET_GAP) / PICKER_PRESET_COLS;
		const SPickerCellGeometry PresetCell{PresetCellWidth, PICKER_PRESET_GAP, std::min(PresetCellWidth, PICKER_SWATCH_DIAMETER), PICKER_SWATCH_DIAMETER};

		// 返回 1 = 点了色块，2 = 点了名字（只有用户色块给了名字命中区）。
		const auto DrawCell = [&](const CUIRect &RowRect, int Col, const ColorRGBA &Color, bool IsSelected, const char *pName, const void *pSwatchId, const void *pNameId, const SPickerCellGeometry &Geometry) -> int {
			const float CellX = RowRect.x + Col * (Geometry.m_CellWidth + Geometry.m_Gap);
			// 色块不拉满列宽：定宽居中，名字仍按整列居中显示。
			const CUIRect SwatchRect{CellX + (Geometry.m_CellWidth - Geometry.m_SwatchWidth) * 0.5f, RowRect.y, Geometry.m_SwatchWidth, Geometry.m_SwatchHeight};
			const CUIRect NameRect{CellX, RowRect.y + Geometry.m_SwatchHeight, Geometry.m_CellWidth, PICKER_SWATCH_NAME_HEIGHT};
			// 只读预设没有名字命中区：点名字和点色块一样应用颜色。
			const CUIRect HitRect = pNameId == nullptr ? CUIRect{CellX, RowRect.y, Geometry.m_CellWidth, Geometry.m_SwatchHeight + PICKER_SWATCH_NAME_HEIGHT} : SwatchRect;
			const bool Hovered = pUI->MouseHovered(&SwatchRect) || pUI->MouseHovered(&NameRect);
			const bool Pressed = pUI->CheckActiveItem(pSwatchId) || (pNameId != nullptr && pUI->CheckActiveItem(pNameId));
			PickerDrawSwatch(pUI, SwatchRect, Color, IsSelected, ColorMatchesCurrent(Color), Hovered, Pressed);
			SLabelProperties Props;
			Props.m_MaxWidth = NameRect.w;
			Props.m_EllipsisAtEnd = true;
			pUI->DoLabel(&NameRect, pName, 6.0f, TEXTALIGN_MC, Props);
			if(pUI->DoButtonLogic(pSwatchId, 0, &HitRect, BUTTONFLAG_LEFT) == 1)
				return 1;
			if(pNameId != nullptr && pUI->DoButtonLogic(pNameId, 0, &NameRect, BUTTONFLAG_LEFT) == 1)
				return 2;
			return 0;
		};

		CUIRect Cursor = Content;
		// 首位固定是“当前颜色”：实时跟随取色结果，只作指示；等于某个预设时那格也会高亮。
		// 必须现取 size()：上面的删除按钮会在同一回调里 erase，沿用帧首快照会越界读到已删条目。
		const int CellCount = (int)pColorPicker->m_vPalette.size() + 1;
		for(int Row = 0; Row * PICKER_PALETTE_COLS < CellCount; Row++)
		{
			CUIRect RowRect;
			Cursor.HSplitTop(PICKER_SWATCH_ROW_HEIGHT, &RowRect, &Cursor);
			Cursor.HSplitTop(PICKER_SWATCH_ROW_GAP, nullptr, &Cursor);
			if(!PaletteScroll.AddRect(RowRect))
				continue;
			for(int Col = 0; Col < PICKER_PALETTE_COLS; Col++)
			{
				const int Slot = Row * PICKER_PALETTE_COLS + Col;
				if(Slot >= CellCount)
					break;
				if(Slot == 0)
				{
					// 首位固定为“当前颜色”：打开取色器前设置里已有的颜色。改动期间它保持不变，
					// 点一下即可回到原来的颜色——这是它和“实时取色结果”的区别。
					if(DrawCell(RowRect, Col, pColorPicker->m_InitialRgbaColor, false, "当前颜色", &pColorPicker->m_CurrentColorButton, nullptr, UserCell) == 1)
					{
						AppliedFromPalette = true;
						PickerColorRGB = pColorPicker->m_InitialRgbaColor;
						SyncFromRgb();
						pColorPicker->m_State = EEditState::ONE_GO;
					}
					continue;
				}
				const int Index = Slot - 1;
				const qm_picker_palette::SSwatch &Entry = pColorPicker->m_vPalette[Index];
				const int Click = DrawCell(RowRect, Col, Entry.m_Color, pColorPicker->m_SelectedPaletteIndex == Index, Entry.m_aName,
					&pColorPicker->m_aPaletteSwatchButtons[Index], &pColorPicker->m_aPaletteNameButtons[Index], UserCell);
				if(Click == 1)
				{
					// 点色块：选中并应用；删除/改名以选中项为目标。
					AppliedFromPalette = true;
					pColorPicker->m_SelectedPaletteIndex = Index;
					PickerColorRGB = Entry.m_Color;
					SyncFromRgb();
					pColorPicker->m_State = EEditState::ONE_GO;
				}
				else if(Click == 2)
				{
					// 点名字：只进改名，不顺手把颜色改掉。
					pColorPicker->m_SelectedPaletteIndex = Index;
					StartRename(Index);
				}
			}
		}
		// —— 预设色系：只读，点击直接应用 ——
		for(int GroupIndex = 0; GroupIndex < (int)std::size(s_aPresetGroups); GroupIndex++)
		{
			const SPresetColorGroup &Group = s_aPresetGroups[GroupIndex];
			CUIRect GroupHeader;
			Cursor.HSplitTop(PICKER_SECTION_HEADER_HEIGHT, &GroupHeader, &Cursor);
			char aGroupTitle[64];
			str_format(aGroupTitle, sizeof(aGroupTitle), "预设 · %s", Group.m_pName);
			pUI->DoLabel(&GroupHeader, aGroupTitle, 6.5f, TEXTALIGN_ML);

			for(int Row = 0; Row * PICKER_PRESET_COLS < Group.m_NumSwatches; Row++)
			{
				CUIRect RowRect;
				Cursor.HSplitTop(PICKER_PRESET_ROW_HEIGHT, &RowRect, &Cursor);
				Cursor.HSplitTop(PICKER_PRESET_ROW_GAP, nullptr, &Cursor);
				if(!PaletteScroll.AddRect(RowRect))
					continue;
				for(int Col = 0; Col < PICKER_PRESET_COLS; Col++)
				{
					const int Index = Row * PICKER_PRESET_COLS + Col;
					if(Index >= Group.m_NumSwatches)
						break;
					const SNamedSwatch &Preset = Group.m_pSwatches[Index];
					const ColorRGBA PresetColor = PickerUnpackColor(Preset.m_PackedColor);
					CButtonContainer *pButton = &pColorPicker->m_aPresetButtons[GroupIndex * SColorPickerPopupContext::PRESET_MAX_PER_GROUP + Index];
					if(DrawCell(RowRect, Col, PresetColor, false, Preset.m_pName, pButton, nullptr, PresetCell) == 1)
					{
						// 预设不可改名/删除：应用后清掉用户色块的选择，画面上只保留当前颜色的高亮。
						AppliedFromPalette = true;
						pColorPicker->m_SelectedPaletteIndex = -1;
						PickerColorRGB = PresetColor;
						SyncFromRgb();
						pColorPicker->m_State = EEditState::ONE_GO;
					}
				}
			}
			Cursor.HSplitTop(PICKER_SECTION_GAP, nullptr, &Cursor);
		}

		// —— 预设 · 莫奈：与标签同一张色表，只读、点击直接应用 ——
		{
			CUIRect GroupHeader;
			Cursor.HSplitTop(PICKER_SECTION_HEADER_HEIGHT, &GroupHeader, &Cursor);
			pUI->DoLabel(&GroupHeader, "预设 · 莫奈", 6.5f, TEXTALIGN_ML);
			for(int Row = 0; Row * PICKER_PRESET_COLS < ui_token::tag::MONET_PALETTE_SIZE; Row++)
			{
				CUIRect RowRect;
				Cursor.HSplitTop(PICKER_PRESET_ROW_HEIGHT, &RowRect, &Cursor);
				Cursor.HSplitTop(PICKER_PRESET_ROW_GAP, nullptr, &Cursor);
				if(!PaletteScroll.AddRect(RowRect))
					continue;
				for(int Col = 0; Col < PICKER_PRESET_COLS; Col++)
				{
					const int Index = Row * PICKER_PRESET_COLS + Col;
					if(Index >= ui_token::tag::MONET_PALETTE_SIZE)
						break;
					const ColorRGBA PresetColor = ui_token::tag::MONET_PALETTE[Index];
					// 名字按色相重复四次：连续四格是同一色相的四档，读起来是「一组深浅」，
					// 而不是四个互不相干的名字（格宽只够放 3~4 个汉字，后缀会被省略号吃掉）。
					const char *pName = s_apMonetHueNames[Index / ui_token::tag::MONET_VARIANTS_PER_HUE];
					CButtonContainer *pButton = &pColorPicker->m_aMonetSwatchButtons[Index];
					if(DrawCell(RowRect, Col, PresetColor, false, pName, pButton, nullptr, PresetCell) == 1)
					{
						AppliedFromPalette = true;
						pColorPicker->m_SelectedPaletteIndex = -1;
						PickerColorRGB = PresetColor;
						SyncFromRgb();
						pColorPicker->m_State = EEditState::ONE_GO;
					}
				}
			}
			Cursor.HSplitTop(PICKER_SECTION_GAP, nullptr, &Cursor);
		}
		PaletteScroll.AddRect(CUIRect{ViewportRect.x, Cursor.y, ViewportRect.w, 0.0f});
		PaletteScroll.End();
	}

	// ===== 回写 =====
	if(RestoreRequested)
	{
		// 取消：还原打开时的快照颜色，再按同一路径回写。
		PickerColorHSV = pColorPicker->m_InitialHsvaColor;
		PickerColorRGB = pColorPicker->m_InitialRgbaColor;
		PickerColorHSL = pColorPicker->m_InitialHslaColor;
		PickerColorOKLCH = pColorPicker->m_InitialOklchColor;
		// 取消也要撤销本次改动产生的草稿：它只服务于这次编辑，不应留在调色板里。
		const int DraftIndex = pColorPicker->m_DraftPaletteIndex;
		if(DraftIndex >= 0 && DraftIndex < (int)pColorPicker->m_vPalette.size())
		{
			pColorPicker->m_vPalette.erase(pColorPicker->m_vPalette.begin() + DraftIndex);
			if(pColorPicker->m_SelectedPaletteIndex == DraftIndex)
				pColorPicker->m_SelectedPaletteIndex = -1;
			else if(pColorPicker->m_SelectedPaletteIndex > DraftIndex)
				pColorPicker->m_SelectedPaletteIndex--;
			PickerSavePalette(pColorPicker);
		}
		pColorPicker->m_DraftPaletteIndex = -1;
	}
	pColorPicker->m_HsvaColor = PickerColorHSV;
	pColorPicker->m_RgbaColor = PickerColorRGB;
	pColorPicker->m_HslaColor = PickerColorHSL;
	pColorPicker->m_OklchColor = PickerColorOKLCH;
	if(pColorPicker->m_pHslaColor != nullptr)
		*pColorPicker->m_pHslaColor = PickerColorHSL.Pack(pColorPicker->m_Alpha);

	if(AcceptClicked || RestoreRequested)
	{
		pColorPicker->m_bCloseConsumedByCallback = true;
		// ✓ 把本次编辑的草稿转为正式色块：清掉草稿身份，OnClosed 不再清理它。
		if(AcceptClicked && !RestoreRequested)
			pColorPicker->m_DraftPaletteIndex = -1;
		return CUi::POPUP_CLOSE_CURRENT;
	}

	return CUi::POPUP_KEEP_OPEN;
}

void CUi::ShowPopupColorPicker(float X, float Y, SColorPickerPopupContext *pContext)
{
	pContext->m_pUI = this;
	if(pContext->m_ColorMode == SColorPickerPopupContext::MODE_UNSET)
		pContext->m_ColorMode = SColorPickerPopupContext::MODE_HSVA;
	pContext->m_InitialHsvaColor = pContext->m_HsvaColor;
	pContext->m_InitialRgbaColor = pContext->m_RgbaColor;
	pContext->m_InitialHslaColor = pContext->m_HslaColor;
	pContext->m_OklchColor = qm_picker_color::FromRgba(pContext->m_RgbaColor);
	pContext->m_InitialOklchColor = pContext->m_OklchColor;
	pContext->m_vPalette = qm_picker_palette::Parse(g_Config.m_QmColorPickerPalette);
	pContext->m_RenamingPaletteIndex = -1;
	pContext->m_SelectedPaletteIndex = -1;
	pContext->m_UndoIndex = -1;
	pContext->m_UndoWasDraft = false;
	pContext->m_DraftPaletteIndex = -1;
	pContext->m_bCloseConsumedByCallback = false;
	pContext->m_Shape = (SColorPickerPopupContext::EColorPickerShape)std::clamp(g_Config.m_QmColorPickerShape, 0, 1);
	for(int i = 0; i < 4; i++)
	{
		pContext->m_aacChannelBuffers[i][0] = '\0';
		pContext->m_aChannelInputs[i].SetBuffer(pContext->m_aacChannelBuffers[i], (int)sizeof(pContext->m_aacChannelBuffers[i]));
	}
	pContext->m_aHexBuffer[0] = '\0';
	pContext->m_HexInput.SetBuffer(pContext->m_aHexBuffer, (int)sizeof(pContext->m_aHexBuffer));

	// 二级菜单弹窗页面：视口内居中，阻断下层滚动与指针交互。
	SPopupMenuProperties PopupProps = ui_widget::SecondaryPanelProperties();
	// 收尾只处理没跑内容回调的关闭路径（外部点击、ClosePopupMenu、分组收起）：
	// 补提交未解析的输入文本，并丢弃未确认的草稿。✓ 已在回调里脱钩，✕/Esc 已自行清理。
	PopupProps.m_OnClosed = [pContext]() {
		if(!pContext->m_bCloseConsumedByCallback)
		{
			PickerCommitActiveTextInputs(pContext);
			if(pContext->m_DraftPaletteIndex >= 0 && pContext->m_DraftPaletteIndex < (int)pContext->m_vPalette.size())
			{
				pContext->m_vPalette.erase(pContext->m_vPalette.begin() + pContext->m_DraftPaletteIndex);
				PickerSavePalette(pContext);
			}
		}
		pContext->m_bCloseConsumedByCallback = false;
		pContext->m_pLastActiveInput = nullptr;
		pContext->m_DraftPaletteIndex = -1;
	};
	// 高度逐项累加：标题/分割线/页签 + 取色区 + 通道行（含可选 A）+ Hex 行
	// + 调色板前的 token 间距 + 调色板区 + 弹窗内边距。固写高度会在方图/色环、
	// 有无 alpha 的组合之间留出大小不一的空白。
	constexpr float HeaderHeight = PICKER_TITLE_HEIGHT + 2.0f + 1.0f + 3.0f + PICKER_TAB_HEIGHT + 3.0f;
	const int ChannelRows = pContext->m_Alpha ? 4 : 3;
	const float PickerZoneHeight = pContext->m_Shape == CUi::SColorPickerPopupContext::SHAPE_WHEEL ? PICKER_WHEEL_SIZE : PICKER_SV_SQUARE_HEIGHT;
	const float PopupHeight = HeaderHeight + PickerZoneHeight + PICKER_ROW_GAP +
				  (ChannelRows + 1) * (PICKER_ROW_HEIGHT + PICKER_ROW_GAP) +
				  ui_token::spacing::SM + PICKER_PALETTE_AREA_HEIGHT +
				  PopupMenuContentInset();
	DoPopupMenu(pContext, X, Y, PICKER_POPUP_WIDTH, PopupHeight, pContext, PopupColorPicker, PopupProps);
}
