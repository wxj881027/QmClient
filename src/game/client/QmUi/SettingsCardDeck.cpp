#include "SettingsCardDeck.h"

#include "QmAnimResolve.h"
#include "QmCardRegistry.h"
#include "SettingsCardCollapseState.h"
#include "SettingsCardContentBridge.h"
#include "SettingsCardInfo.h"
#include "SettingsCardMotion.h"
#include "SettingsCardWidth.h"
#include "SettingsCardWidthState.h"
#include "SettingsSearchReveal.h"
#include "UiContext.h"

#include <base/system.h>

#include <engine/shared/config.h>

#include <game/client/components/tooltips.h>
#include <game/client/qm_icon.h>
#include <game/client/ui_scrollregion.h>
#include <game/localization.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <new>
#include <stdexcept>
#include <type_traits>

namespace
{
	struct SPreLayoutInputScope
	{
		CUi *m_pUi;
		~SPreLayoutInputScope()
		{
			if(m_pUi != nullptr)
				m_pUi->EndPreLayoutInput();
		}
	};

	struct SPreLayoutCardClipScope
	{
		CUi *m_pUi;
		~SPreLayoutCardClipScope()
		{
			if(m_pUi != nullptr)
				m_pUi->ClipDisable();
		}
	};

	struct SScrollRegionScope
	{
		CScrollRegion *m_pScrollRegion;
		float m_PreviousScrollableHeight;

		~SScrollRegionScope() noexcept
		{
			if(m_pScrollRegion == nullptr)
				return;
			try
			{
				// Begin 已清空内容高度。中断的布局不能把已有的滚动范围当作空内容。
				m_pScrollRegion->SetContentHeightForNextFrame(m_PreviousScrollableHeight);
				m_pScrollRegion->End();
			}
			catch(...)
			{
				// End 先退出裁剪。滚动条绘制的二次失败不能覆盖原来的失败。
			}
		}
	};

	bool PointInRect(const CUIRect &Rect, float X, float Y)
	{
		return X >= Rect.x && X <= Rect.x + Rect.w && Y >= Rect.y && Y <= Rect.y + Rect.h;
	}

	void OffsetRectY(CUIRect &Rect, float OffsetY)
	{
		Rect.y += OffsetY;
	}
}

void CSettingsCardDeck::ResetDefinitionViewState() noexcept
{
	m_ObservedContentChanged = false;
	m_LastContentHeightFrameTimeSec = -1.0f;
	// 状态按当前模型索引保存，换页或换卡时不能继承旧索引的高度、动画和活动列。
	for(const int StateIndex : m_vBoundDefinitionStateIndices)
	{
		if(auto pGeometry = m_vContentLayoutCaches[StateIndex].ReusableGeometry())
			m_aReusableGeometry[m_vRuntimeStates[StateIndex].m_StableIdHash % m_aReusableGeometry.size()] = std::move(pGeometry);
	}
	m_vRuntimeStates.clear();
	m_vContentHeights.clear();
	m_vContentWidths.clear();
	m_vMeasureRevisions.clear();
	m_vContentLayouts.clear();
	m_vContentLayoutCaches.clear();
	m_vDefinitionsByState.clear();
	m_vBoundDefinitionStateIndices.clear();
	m_vActiveStateIndices.clear();
	m_vPreviousActiveStateIndices.clear();
	m_vLastRenderedActiveStateIndices.clear();
	m_vPreparedStableIds.clear();
	m_vPreparedCards.clear();
	m_vDragGeometry.clear();
	for(std::vector<int> &vColumn : m_aDragColumns)
		vColumn.clear();
	m_ProjectionCache.reset();
	m_Drag.Reset();
	m_HasScrollOffset = false;
	m_LastScrollOffsetY = 0.0f;
	m_WidthScrollFloor = 0.0f;
	m_WidthAnchorStateIndex = -1;
	m_LastEntryOffsetY = 0.0f;
	m_LastViewportHeight = -1.0f;
	m_PreparedDefinitionModelCount = -1;
	m_PreparedDefinitionStateIndexRevision = UINT64_MAX;
	m_pPreparedDefinitionData = nullptr;
	m_PreparedDefinitionCount = 0;
	m_PreparedDefinitionTab.clear();
	m_FrameRuntime.OnTabChanged();
	m_SuppressHoverFeedbackOnce = true;
}

ESettingsCardRenderPass CSettingsCardDeck::RenderPassMode(const IUiContext &Ctx)
{
	// 定义捕获只读状态；后台重建后回到前台必须重新绑定，避免卡片持续失活。
	if(Ctx.m_pUi == nullptr)
		return ESettingsCardRenderPass::INTERACTIVE;
	if(Ctx.m_pUi->MeasurementOnly())
		return ESettingsCardRenderPass::MEASUREMENT;
	return Ctx.m_pUi->BackgroundRender() ? ESettingsCardRenderPass::BACKGROUND : ESettingsCardRenderPass::INTERACTIVE;
}

bool CSettingsCardDeck::DefinitionViewChanged(const char *pTab, const std::vector<SSettingsCardDefinition> &vCards, const qm_card_order::CModel &Model) const
{
	if(m_LastRenderedTab != pTab || m_PreparedDefinitionModelCount != Model.Count() ||
		m_PreparedDefinitionStateIndexRevision != Model.StateIndexRevision() || m_vPreparedStableIds.size() != vCards.size())
		return true;
	for(size_t Index = 0; Index < vCards.size(); ++Index)
	{
		const char *pStableId = vCards[Index].m_Spec.m_pStableId;
		if(m_vPreparedStableIds[Index] != (pStableId != nullptr ? pStableId : ""))
			return true;
	}
	return false;
}

bool CSettingsCardDeck::ShouldDeferDefinitionView(const IUiContext &Ctx, const char *pTab, const std::vector<SSettingsCardDefinition> &vCards, const qm_card_order::CModel &Model) const
{
	// 可见后台不能撤回共享 UI 的旧按钮/弹层来源，回到交互趟再换代。
	// 独立测量 Deck 和尚无旧 runtime 的首次后台准备不受影响。
	return Ctx.m_pUi != nullptr && Ctx.m_pUi->BackgroundRender() && !Ctx.m_pUi->MeasurementOnly() &&
	       !m_vRuntimeStates.empty() && DefinitionViewChanged(pTab, vCards, Model);
}

CSettingsCardDeck::SDefinitionPreparation CSettingsCardDeck::PrepareDefinitions(const char *pTab, const std::vector<SSettingsCardDefinition> &vCards, const qm_card_order::CModel &Model) const
{
	SDefinitionPreparation Candidate;
	Candidate.m_Tab = pTab;
	Candidate.m_RenderedTab = pTab;
	Candidate.m_pData = vCards.data();
	Candidate.m_Count = vCards.size();
	Candidate.m_ModelCount = Model.Count();
	Candidate.m_StateIndexRevision = Model.StateIndexRevision();
	Candidate.m_vDefinitionsByState.assign(Model.Count(), nullptr);
	Candidate.m_vBoundStateIndices.reserve(vCards.size());
	Candidate.m_vStableIds.reserve(vCards.size());
	for(const SSettingsCardDefinition &Definition : vCards)
	{
		Candidate.m_vStableIds.emplace_back(Definition.m_Spec.m_pStableId != nullptr ? Definition.m_Spec.m_pStableId : "");
		if(Definition.m_Spec.m_pStableId == nullptr)
			continue;
		const int StateIndex = Model.StateIndexForStableId(Definition.m_Spec.m_pStableId);
		if(StateIndex >= 0)
		{
			Candidate.m_vDefinitionsByState[StateIndex] = &Definition;
			Candidate.m_vBoundStateIndices.push_back(StateIndex);
		}
	}
	if(DefinitionViewChanged(pTab, vCards, Model))
	{
		// 只有视图确实换代时准备新数组；普通定义刷新保留当前动画和测量状态。
		auto &View = Candidate.m_View.emplace();
		View.m_vRuntimeStates.resize(Model.Count());
		View.m_vContentHeights.assign(Model.Count(), -1.0f);
		View.m_vContentWidths.assign(Model.Count(), -1.0f);
		View.m_vMeasureRevisions.assign(Model.Count(), UINT64_MAX);
		View.m_vContentLayouts.resize(Model.Count());
		View.m_vContentLayoutCaches.resize(Model.Count());
		View.m_vActiveStateIndices.reserve(vCards.size());
	}
	return Candidate;
}

void CSettingsCardDeck::ClosePreparedInteractionSources(const IUiContext &Ctx)
{
	if(Ctx.m_pUi == nullptr || Ctx.m_pUi->RenderOnly())
		return;
	// 关闭可执行外部回调，须在提交前完成；关闭已生效时不承诺回滚。
	for(const std::string &StableId : m_vPreparedStableIds)
		Ctx.m_pUi->CloseInteractionSource(this, StableId.c_str());
	for(const auto &Runtime : m_vRuntimeStates)
	{
		if(Ctx.m_pUi->ActiveItem() == &Runtime.m_DefaultCollapseButtonId || Ctx.m_pUi->ActiveItem() == &Runtime.m_WidthButtonId)
			Ctx.m_pUi->SetActiveItem(nullptr);
		if(Ctx.m_pUi->NextHotItem() == &Runtime.m_DefaultCollapseButtonId || Ctx.m_pUi->NextHotItem() == &Runtime.m_WidthButtonId)
			Ctx.m_pUi->SetHotItem(nullptr);
	}
}

void CSettingsCardDeck::CommitDefinitions(SDefinitionPreparation &Preparation) noexcept
{
	if(Preparation.m_View)
	{
		auto &View = *Preparation.m_View;
		m_vRuntimeStates.swap(View.m_vRuntimeStates);
		m_vContentHeights.swap(View.m_vContentHeights);
		m_vContentWidths.swap(View.m_vContentWidths);
		m_vMeasureRevisions.swap(View.m_vMeasureRevisions);
		m_vContentLayouts.swap(View.m_vContentLayouts);
		m_vContentLayoutCaches.swap(View.m_vContentLayoutCaches);
		m_vActiveStateIndices.swap(View.m_vActiveStateIndices);
		// 页签与稳定 ID 在当前视图内固定，动画每帧推进，节点身份只计算一次。
		const uint64_t TabKey = str_quickhash(Preparation.m_Tab.c_str());
		const uint64_t ReflowKey = BuildUiAnimNodeKey(str_quickhash("settings-card-reflow"), TabKey);
		const uint64_t HeightKey = BuildUiAnimNodeKey(str_quickhash("settings-card-height"), TabKey);
		const uint64_t WidthKey = BuildUiAnimNodeKey(str_quickhash("settings-card-width"), TabKey);
		for(const int StateIndex : Preparation.m_vBoundStateIndices)
		{
			auto &Runtime = m_vRuntimeStates[StateIndex];
			Runtime.m_StableIdHash = str_quickhash(Preparation.m_vDefinitionsByState[StateIndex]->m_Spec.m_pStableId);
			Runtime.m_ReflowNodeKey = BuildUiAnimNodeKey(ReflowKey, Runtime.m_StableIdHash);
			Runtime.m_HeightNodeKey = BuildUiAnimNodeKey(HeightKey, Runtime.m_StableIdHash);
			Runtime.m_WidthNodeKey = BuildUiAnimNodeKey(WidthKey, Runtime.m_StableIdHash);
			m_vContentLayoutCaches[StateIndex].SeedGeometry(m_aReusableGeometry[Runtime.m_StableIdHash % m_aReusableGeometry.size()]);
		}
		static_assert(std::is_nothrow_move_constructible_v<settings_card_deck_logic::CProjectionCache>);
		m_ProjectionCache.emplace(std::move(View.m_ProjectionCache));
	}
	m_vDefinitionsByState.swap(Preparation.m_vDefinitionsByState);
	m_vBoundDefinitionStateIndices.swap(Preparation.m_vBoundStateIndices);
	m_vPreparedStableIds.swap(Preparation.m_vStableIds);
	m_PreparedDefinitionTab.swap(Preparation.m_Tab);
	m_PreparedDefinitionModelCount = Preparation.m_ModelCount;
	m_PreparedDefinitionStateIndexRevision = Preparation.m_StateIndexRevision;
	m_pPreparedDefinitionData = Preparation.m_pData;
	m_PreparedDefinitionCount = Preparation.m_Count;
}

void CSettingsCardDeck::RequestReveal(const char *pStableId)
{
	m_PendingRevealStableId = pStableId != nullptr ? pStableId : "";
}

void CSettingsCardDeck::RequestReveal(std::string StableId) noexcept
{
	m_PendingRevealStableId.swap(StableId);
}

void CSettingsCardDeck::BeginDisplayCycle(uint64_t DisplayCycle, bool AnimateEntry)
{
	if(m_FrameRuntime.BeginDisplayCycle(DisplayCycle, AnimateEntry))
	{
		m_Drag.Reset();
		m_SuppressHoverFeedbackOnce = true;
		m_HasScrollOffset = false;
		m_WidthScrollFloor = 0.0f;
		m_WidthAnchorStateIndex = -1;
		m_LastEntryOffsetY = 0.0f;
		m_vLastRenderedActiveStateIndices.clear();
		m_FrameRuntime.SetEntryActive(false);
		for(SRuntimeState &Runtime : m_vRuntimeStates)
		{
			Runtime.m_ReflowInitialized = false;
			Runtime.m_ReflowWasActive = false;
			Runtime.m_ContentHeightInitialized = false;
			Runtime.m_ContentHeightWasActive = false;
			Runtime.m_ContentHeightAnimFrom = 0.0f;
			Runtime.m_ContentHeightAnimTo = 0.0f;
			Runtime.m_ContentHeightAnimElapsed = 0.0f;
			Runtime.m_WidthMotion.Invalidate();
			Runtime.m_CollapsedInitialized = false;
			Runtime.m_HasLayoutReference = false;
			Runtime.m_PointerInsideLastFrame = false;
			Runtime.m_LastDrawOffsetX = 0.0f;
			Runtime.m_LastDrawOffsetY = 0.0f;
		}
	}
}

SSettingsCardDeckResult CSettingsCardDeck::Render(const IUiContext &Ctx, const SSettingsPageLayoutFrame &Layout, const char *pTab, const std::vector<SSettingsCardDefinition> &vCards, qm_card_order::CModel &Model, CScrollRegion *pScrollRegion, const SSettingsCardDeckInput &Input, const SCardMotionSpec &Motion, const SSettingsCardDeckVisualOptions &VisualOptions)
{
	return RenderInternal(Ctx, Layout, pTab, vCards, Model, pScrollRegion, Input, Motion, VisualOptions, true);
}

SSettingsCardDeckResult CSettingsCardDeck::RenderInternal(const IUiContext &InputCtx, const SSettingsPageLayoutFrame &Layout, const char *pTab, const std::vector<SSettingsCardDefinition> &vCards, qm_card_order::CModel &Model, CScrollRegion *pScrollRegion, const SSettingsCardDeckInput &RawInput, const SCardMotionSpec &Motion, const SSettingsCardDeckVisualOptions &VisualOptions, bool PersistentDefinitions, SDefinitionPreparation *pPreparation)
{
	IUiContext Ctx = InputCtx;
	// 后台仍是可见页面：Deck 的几何动画继续消费原轨道，输入仍由 RenderOnly 隔离。
	// 不依赖旧卡片是否清空上下文中的动画指针；真正的测量不会碰可见动画。
	if(Ctx.m_pUi != nullptr && Ctx.m_pUi->BackgroundRender() && !Ctx.m_pUi->MeasurementOnly() && Ctx.m_pAnim == nullptr)
		Ctx.m_pAnim = Ctx.m_pUi->QmAnimationRuntime();
	SSettingsCardDeckInput Input = ResolveSettingsCardDeckPointerInput(RawInput, Ctx.m_pUi != nullptr && (Ctx.m_pUi->RenderOnly() || Ctx.m_pUi->PointerInputBlocked()));
	SSettingsCardDeckResult Result;
	if(Ctx.m_pUi != nullptr && Ctx.m_pUi->RenderOnly())
		m_Drag.Reset();
	m_FrameRuntime.BeginFrame(Input.m_pDiagnostics);
	if(pTab == nullptr)
	{
		return Result;
	}
	if(ShouldDeferDefinitionView(Ctx, pTab, vCards, Model))
		return Result;
	const bool TabChanged = m_LastRenderedTab != pTab;
	const bool ViewChanged = DefinitionViewChanged(pTab, vCards, Model);
	if(!PersistentDefinitions || m_CachedDefinitionsDirty || ViewChanged || m_pPreparedDefinitionData != vCards.data() || m_PreparedDefinitionCount != vCards.size() || m_PreparedDefinitionTab != pTab)
	{
		std::optional<SDefinitionPreparation> LocalPreparation;
		try
		{
			// 来源关闭回调可能改变模型；提交前按此刻的模型和定义重新核对候选。
			if(pPreparation == nullptr || pPreparation->m_pData != vCards.data() || pPreparation->m_Count != vCards.size() ||
				pPreparation->m_ModelCount != Model.Count() || pPreparation->m_StateIndexRevision != Model.StateIndexRevision() ||
				static_cast<bool>(pPreparation->m_View) != ViewChanged)
			{
				LocalPreparation.emplace(PrepareDefinitions(pTab, vCards, Model));
				pPreparation = &*LocalPreparation;
			}
			if(pPreparation->m_View && !pPreparation->m_InteractionsClosed)
			{
				ClosePreparedInteractionSources(Ctx);
				pPreparation->m_InteractionsClosed = true;
			}
			if(pPreparation->m_ModelCount != Model.Count() || pPreparation->m_StateIndexRevision != Model.StateIndexRevision())
			{
				LocalPreparation.emplace(PrepareDefinitions(pTab, vCards, Model));
				pPreparation = &*LocalPreparation;
				pPreparation->m_InteractionsClosed = true;
			}
		}
		catch(const std::bad_alloc &)
		{
			return Result;
		}
		catch(const std::length_error &)
		{
			return Result;
		}
		if(TabChanged)
		{
			m_LastRenderedTab.swap(pPreparation->m_RenderedTab);
			m_FrameRuntime.OnTabChanged(Motion.m_ContinuousEntry);
			m_SuppressHoverFeedbackOnce = true;
		}
		if(pPreparation->m_View)
			ResetDefinitionViewState();
		if(Input.m_pDiagnostics != nullptr)
			m_FrameRuntime.CountDefinitionsPrepare();
		CommitDefinitions(*pPreparation);
		if(m_InvalidateMeasurementsOnDefinitionsPrepare)
		{
			// Definitions revision 表示测量闭包或其依赖状态已经改变。同 stable ID
			// 不能继续复用旧高度，否则动态行会被旧卡片矩形裁掉。
			// 声明式内容按真实行属性失效，保留旧高度用于发现几何变化。
			// 旧测量闭包仍遵守定义/环境版本的失效合同。
			for(const int StateIndex : m_vBoundDefinitionStateIndices)
			{
				if(!m_vDefinitionsByState[StateIndex]->m_ResolveContentLayout)
				{
					m_vContentHeights[StateIndex] = -1.0f;
					m_vMeasureRevisions[StateIndex] = UINT64_MAX;
				}
			}
			m_InvalidateMeasurementsOnDefinitionsPrepare = false;
		}
		m_CachedDefinitionsDirty = false;
	}
	// 定义缓存可跨页保留；每帧从同一状态源读取，让搜索页和原页面立即同步。
	const qm_card_collapse::CState &CollapseState = qm_card_collapse::CurrentState();
	for(const int StateIndex : m_vBoundDefinitionStateIndices)
	{
		const SSettingsCardDefinition *pDefinition = m_vDefinitionsByState[StateIndex];
		if(pDefinition == nullptr || pDefinition->m_IsCollapsed)
			continue;
		const bool Collapsed = CollapseState.IsCollapsed(pDefinition->m_Spec.m_pStableId, false);
		SRuntimeState &Runtime = m_vRuntimeStates[StateIndex];
		if(Runtime.m_DefaultCollapsed != Collapsed)
			m_vContentHeights[StateIndex] = -1.0f;
		Runtime.m_DefaultCollapsed = Collapsed;
	}
	auto RebuildActiveStateIndices = [&]() {
		m_vActiveStateIndices.clear();
		m_vActiveStateIndices.reserve(vCards.size());
		for(const int StateIndex : m_vBoundDefinitionStateIndices)
		{
			const SSettingsCardDefinition *pDefinition = m_vDefinitionsByState[StateIndex];
			if(pDefinition != nullptr && (!pDefinition->m_IsVisible || pDefinition->m_IsVisible()))
				m_vActiveStateIndices.push_back(StateIndex);
		}
	};

	// 有真实滚动容器时由 Begin 扣除固定槽位；预热阶段没有容器，直接使用壳层提供的有效 viewport。
	CUIRect ScrollViewport = pScrollRegion != nullptr ? Layout.m_UnreservedScrollViewport : Layout.m_ScrollViewport;
	vec2 ScrollOffset(0.0f, 0.0f);
	const float PreviousMaxScroll = pScrollRegion != nullptr ? pScrollRegion->MaxScroll() : 0.0f;
	const float PreviousScrollableHeight = PreviousMaxScroll > 0.0f ? pScrollRegion->ContentAreaSize() + PreviousMaxScroll : 0.0f;
	if(pScrollRegion != nullptr)
	{
		pScrollRegion->Begin(&ScrollViewport, Input.m_pScrollParams);
		ScrollOffset.y = pScrollRegion->ContentScrollOffsetY();
		ScrollViewport = *pScrollRegion->ClipRect();
	}
	else
		ScrollOffset.y = ResolveSettingsCardDeckPassiveScrollOffset(Ctx.m_pUi != nullptr && Ctx.m_pUi->BackgroundRender(), m_HasScrollOffset, m_LastScrollOffsetY);
	SScrollRegionScope ScrollRegionScope{pScrollRegion, PreviousScrollableHeight};
	if(std::abs(m_LastViewportHeight - ScrollViewport.h) > 0.01f)
	{
		m_LastViewportHeight = ScrollViewport.h;
		std::fill(m_vContentHeights.begin(), m_vContentHeights.end(), -1.0f);
	}
	if(std::abs(m_LastWidthViewport - ScrollViewport.w) > 0.01f || m_WidthLayoutRevision != Model.LayoutRevision())
	{
		m_LastWidthViewport = ScrollViewport.w;
		m_WidthLayoutRevision = Model.LayoutRevision();
		m_WidthAnchorStateIndex = -1;
		for(auto &Runtime : m_vRuntimeStates)
		{
			Runtime.m_HasLayoutReference = false;
			Runtime.m_WidthMotion.Invalidate();
		}
	}
	bool ScrollMovedThisFrame = false;
	if(pScrollRegion != nullptr)
	{
		ScrollMovedThisFrame = SettingsCardDeckScrollMoved(m_HasScrollOffset, m_LastScrollOffsetY, ScrollOffset.y);
		m_LastScrollOffsetY = ScrollOffset.y;
		m_HasScrollOffset = true;
	}

	SSettingsPageLayoutFrame DrawLayout = ResolveSettingsPageLayoutForScrollViewport(Layout, ScrollViewport, Ctx.m_UiScale);
	OffsetRectY(DrawLayout.m_ContentViewport, ScrollOffset.y);
	OffsetRectY(DrawLayout.m_aColumns[0], ScrollOffset.y);
	OffsetRectY(DrawLayout.m_aColumns[1], ScrollOffset.y);

	const qm_card_width::CState &WidthState = qm_card_width::CurrentState();
	bool MeasuredGeometryChanged = m_ObservedContentChanged;
	m_ObservedContentChanged = false;
	bool ContentHeightTargetChanged = false;
	bool ContentHeightAnimationActive = false;
	bool WidthAnimationActive = false;
	// 内容高度补间由 Deck 自己按帧推进。动效运行时的帧时钟每帧只 Advance 一次，
	// 用它识别帧边界，避免同一帧跑两趟（预布局输入前后各一次）时推进两次。
	float ContentHeightFrameDt = 0.0f;
	if(Ctx.m_pAnim != nullptr)
	{
		const float AnimFrameTimeSec = Ctx.m_pAnim->TimeSec();
		if(m_LastContentHeightFrameTimeSec >= 0.0f && AnimFrameTimeSec > m_LastContentHeightFrameTimeSec)
			ContentHeightFrameDt = AnimFrameTimeSec - m_LastContentHeightFrameTimeSec;
		m_LastContentHeightFrameTimeSec = AnimFrameTimeSec;
	}
	auto BuildPreparedCards = [&](const std::array<std::vector<int>, 3> &aDisplayColumns) {
		m_vPreparedCards.clear();
		m_vPreparedCards.reserve(m_vActiveStateIndices.size());
		m_PackingPlan.Reset(DrawLayout.m_ContentViewport.y, DrawLayout.m_CardGap);
		CSettingsCardColumnFramePlan SingleColumnPlan(DrawLayout.m_ContentViewport.y, DrawLayout.m_CardGap);
		auto AppendCard = [&](int StateIndex, int Column, CUIRect ColumnRect, bool LeadingFullWidth = false) {
			if(StateIndex < 0 || StateIndex >= (int)m_vDefinitionsByState.size())
				return;
			const SSettingsCardDefinition *pDefinition = m_vDefinitionsByState[StateIndex];
			if(pDefinition == nullptr)
				return;
			const bool FullWidth = WidthState.IsFullWidth(pDefinition->m_Spec.m_pStableId, Column == 0);
			int LayoutColumn = Column;
			if(Column == 0 && !FullWidth)
			{
				// 窄屏把全宽槽位收窄回左右列时按默认 placement 决定落在哪一侧。
				const qm_card_order::SEntry *pDefaultPlacement = qm_card_registry::FindDefaultPlacement(pDefinition->m_Spec.m_pStableId);
				LayoutColumn = ResolveSettingsCardLayoutColumn(Column, FullWidth, pDefaultPlacement != nullptr && pDefaultPlacement->m_Column == 2);
			}
			if(DrawLayout.m_TwoColumns)
			{
				if(FullWidth)
					ColumnRect = DrawLayout.m_ContentViewport;
				else if(Column == 0)
				{
					ColumnRect = DrawLayout.m_aColumns[LayoutColumn - 1];
				}
			}
			SRuntimeState &Runtime = m_vRuntimeStates[StateIndex];
			CUIRect Slot{ColumnRect.x, ColumnRect.y, ColumnRect.w, 0.0f};
			const CUIRect TargetSlot = Slot;
			Slot = Runtime.m_WidthMotion.Update(Ctx.m_pAnim, Runtime.m_WidthNodeKey, TargetSlot, Motion.m_ReflowDuration, m_Drag.Active());
			const bool CardWidthAnimationActive = Runtime.m_WidthMotion.IsActive();
			WidthAnimationActive = WidthAnimationActive || CardWidthAnimationActive;
			float &CachedContentHeight = m_vContentHeights[StateIndex];
			float &CachedContentWidth = m_vContentWidths[StateIndex];
			uint64_t &CachedMeasureRevision = m_vMeasureRevisions[StateIndex];
			const float PreviousContentHeight = CachedContentHeight;
			const bool HasCustomCollapsedState = static_cast<bool>(pDefinition->m_IsCollapsed);
			const bool Collapsed = SettingsCardDeckResolveCollapsed(HasCustomCollapsedState, HasCustomCollapsedState && pDefinition->m_IsCollapsed(), Runtime.m_DefaultCollapsed);
			const float ContentWidth = std::max(0.0f, Slot.w - 2.0f * ui_token::settings::CARD_PADDING * (Ctx.m_UiScale > 0.0f ? Ctx.m_UiScale : 1.0f));
			if(std::abs(CachedContentWidth - ContentWidth) > 0.01f)
			{
				MeasuredGeometryChanged = MeasuredGeometryChanged || PreviousContentHeight >= 0.0f;
				CachedContentWidth = ContentWidth;
				CachedContentHeight = -1.0f;
			}
			if(CachedMeasureRevision != pDefinition->m_MeasureRevision)
			{
				CachedMeasureRevision = pDefinition->m_MeasureRevision;
				CachedContentHeight = -1.0f;
			}
			if(pDefinition->m_ResolveContentLayout && !Collapsed)
			{
				const auto pLayout = pDefinition->m_ResolveContentLayout(m_vContentLayoutCaches[StateIndex], ContentWidth);
				if(pLayout != m_vContentLayouts[StateIndex] && Input.m_pDiagnostics != nullptr)
					m_FrameRuntime.CountMeasure();
				m_vContentLayouts[StateIndex] = pLayout;
				CachedContentHeight = pLayout ? pLayout->Height() : 0.0f;
				MeasuredGeometryChanged = MeasuredGeometryChanged || SettingsCardDeckContentHeightChanged(PreviousContentHeight, CachedContentHeight);
			}
			else if(SettingsCardDeckNeedsContentMeasure(Collapsed, pDefinition->m_MeasureEachFrame, CachedContentHeight))
			{
				m_vContentLayouts[StateIndex].reset();
				if(Input.m_pDiagnostics != nullptr)
					m_FrameRuntime.CountMeasure();
				// m_Measure 是卡片定义的布局合同。模块卡片在构建时把它绑定到
				// 内容探针；TClient 等旧卡片则继续使用自己的稳定高度测量，
				// 因为部分预览内容只绘制到矩形，并不会消费 CUIRect。
				CachedContentHeight = pDefinition->m_Measure ? std::max(0.0f, pDefinition->m_Measure(ContentWidth)) : 0.0f;
				MeasuredGeometryChanged = MeasuredGeometryChanged || SettingsCardDeckContentHeightChanged(PreviousContentHeight, CachedContentHeight);
			}
			const float TargetContentHeight = Collapsed ? 0.0f : std::max(0.0f, CachedContentHeight);
			const bool HeightInitializedThisFrame = !Runtime.m_ContentHeightInitialized;
			const bool HeightTargetChanged = Runtime.m_ContentHeightInitialized && std::abs(Runtime.m_LastContentHeightTarget - TargetContentHeight) > 0.01f;
			// 宽度过渡期间内容会在每一帧重新换行；高度直接采用当前宽度下的测量值，
			// 不再叠加另一条追赶轨道，卡片外壳才能贴住正在变化的内容。
			const SSettingsCardHeightAnimationWork HeightWork = ResolveSettingsCardHeightAnimationWork(HeightInitializedThisFrame, HeightTargetChanged, Runtime.m_ContentHeightWasActive, Motion.m_ContentHeightDuration, m_Drag.Active() || Ctx.m_pAnim == nullptr || CardWidthAnimationActive);
			if(HeightInitializedThisFrame)
			{
				if(Input.m_pDiagnostics != nullptr)
					m_FrameRuntime.MarkFirstLayout();
				Runtime.m_ContentHeightInitialized = true;
				Runtime.m_AnimatedContentHeight = TargetContentHeight;
				Runtime.m_ContentHeightAnimFrom = TargetContentHeight;
				Runtime.m_ContentHeightAnimTo = TargetContentHeight;
				Runtime.m_ContentHeightAnimElapsed = 0.0f;
				if(Ctx.m_pAnim != nullptr)
					Ctx.m_pAnim->SetValue(Runtime.m_HeightNodeKey, EUiAnimProperty::HEIGHT, TargetContentHeight);
			}
			else if(HeightWork.m_ResolveHeight)
			{
				if(Input.m_pDiagnostics != nullptr)
					m_FrameRuntime.CountHeightAnimationResolve();
				// 目标变化时从当前显示高度重新起一段过渡；之后每帧只推进有限步长，
				// 卡顿帧不能一次吃掉整段过渡（否则高度会瞬移到位、动画等于没播）。
				if(HeightTargetChanged)
				{
					Runtime.m_ContentHeightAnimFrom = Runtime.m_AnimatedContentHeight;
					Runtime.m_ContentHeightAnimTo = TargetContentHeight;
					Runtime.m_ContentHeightAnimElapsed = 0.0f;
				}
				Runtime.m_ContentHeightAnimElapsed += SettingsCardContentHeightStepSeconds(ContentHeightFrameDt, Motion.m_ContentHeightDuration);
				const float ContentHeightProgress = SettingsCardContentHeightProgress(Runtime.m_ContentHeightAnimElapsed, Motion.m_ContentHeightDuration);
				Runtime.m_AnimatedContentHeight = ContentHeightProgress >= 1.0f ? Runtime.m_ContentHeightAnimTo : Runtime.m_ContentHeightAnimFrom + (Runtime.m_ContentHeightAnimTo - Runtime.m_ContentHeightAnimFrom) * ContentHeightProgress;
				Runtime.m_ContentHeightWasActive = ContentHeightProgress < 1.0f;
				Ctx.m_pAnim->SetValue(Runtime.m_HeightNodeKey, EUiAnimProperty::HEIGHT, Runtime.m_AnimatedContentHeight);
			}
			else if(HeightWork.m_SetHeightTarget)
			{
				Runtime.m_AnimatedContentHeight = TargetContentHeight;
				Runtime.m_ContentHeightAnimFrom = TargetContentHeight;
				Runtime.m_ContentHeightAnimTo = TargetContentHeight;
				Runtime.m_ContentHeightAnimElapsed = 0.0f;
				if(Ctx.m_pAnim != nullptr)
					Ctx.m_pAnim->SetValue(Runtime.m_HeightNodeKey, EUiAnimProperty::HEIGHT, TargetContentHeight);
				Runtime.m_ContentHeightWasActive = false;
			}
			Runtime.m_LastContentHeightTarget = TargetContentHeight;
			ContentHeightTargetChanged = ContentHeightTargetChanged || HeightTargetChanged;
			ContentHeightAnimationActive = ContentHeightAnimationActive || Runtime.m_ContentHeightWasActive;
			const float ContentHeight = std::max(0.0f, Runtime.m_AnimatedContentHeight);
			SSettingsCardFrame Frame = ResolveSettingsCardHeaderActions(
				BuildSettingsCardFrame(Slot, pDefinition->m_Spec, ContentHeight, Ctx.m_UiScale),
				pDefinition->m_LeadingHeaderActionWidth, HasSettingsCardInfo(pDefinition->m_Spec));
			const SSettingsCardColumnFrame Placement = DrawLayout.m_TwoColumns ? m_PackingPlan.Append(LayoutColumn, Frame.m_Rect.h, LeadingFullWidth) : SingleColumnPlan.Append(Frame.m_Rect.h);
			Frame = ResolveSettingsCardDrawFrame(Frame, 0.0f, Placement.m_Y - Frame.m_Rect.y);
			if(StateIndex == m_WidthAnchorStateIndex)
				Frame = ResolveSettingsCardDrawFrame(Frame, 0.0f, m_WidthAnchorY + ScrollOffset.y - Frame.m_Rect.y);
			m_vPreparedCards.push_back({pDefinition, StateIndex, Column, LayoutColumn, FullWidth, Frame, TargetContentHeight, HeightInitializedThisFrame, Runtime.m_ContentHeightWasActive, m_vContentLayouts[StateIndex]});
		};
		auto AppendColumn = [&](const std::vector<int> &vStateIndices, int Column, CUIRect ColumnRect) {
			for(const int StateIndex : vStateIndices)
				AppendCard(StateIndex, Column, ColumnRect);
		};

		if(DrawLayout.m_TwoColumns && !aDisplayColumns[0].empty())
		{
			int FullWidthIndex = 0;
			ForEachSettingsCardDeckVisualOrder(aDisplayColumns, [&](int StateIndex, int Column) {
				if(Column == 1)
					AppendCard(StateIndex, Column, DrawLayout.m_aColumns[0]);
				else if(Column == 2)
					AppendCard(StateIndex, Column, DrawLayout.m_aColumns[1]);
				else
				{
					AppendCard(StateIndex, 0, DrawLayout.m_ContentViewport, FullWidthIndex < VisualOptions.m_LeadingFullWidthCards);
					++FullWidthIndex;
				} }, VisualOptions.m_LeadingFullWidthCards);
		}
		else if(DrawLayout.m_TwoColumns)
		{
			AppendColumn(aDisplayColumns[1], 1, DrawLayout.m_aColumns[0]);
			AppendColumn(aDisplayColumns[2], 2, DrawLayout.m_aColumns[1]);
		}
		else
		{
			ForEachSettingsCardDeckVisualOrder(aDisplayColumns, [&](int StateIndex, int Column) { AppendCard(StateIndex, Column, DrawLayout.m_ContentViewport); }, VisualOptions.m_LeadingFullWidthCards);
		}
		if(DrawLayout.m_TwoColumns && (m_WidthAnchorStateIndex >= 0 || std::any_of(m_vPreparedCards.begin(), m_vPreparedCards.end(), [](const SPreparedCard &Card) { return Card.m_FullWidth && Card.m_Column != 0; })))
		{
			m_vWidthPlacements.clear();
			m_vWidthPlacements.reserve(m_vPreparedCards.size());
			for(const auto &Card : m_vPreparedCards)
			{
				const auto &Runtime = m_vRuntimeStates[Card.m_StateIndex];
				CUIRect Reference = Runtime.m_LayoutReference;
				Reference.y += ScrollOffset.y;
				m_vWidthPlacements.push_back({Card.m_LayoutColumn, Card.m_FullWidth, Card.m_Frame.m_Rect, Reference, Runtime.m_HasLayoutReference && !m_Drag.Active()});
			}
			m_WidthLayout.Arrange(m_vWidthPlacements, DrawLayout.m_CardGap);
			for(size_t i = 0; i < m_vPreparedCards.size(); ++i)
			{
				auto &Frame = m_vPreparedCards[i].m_Frame;
				Frame = ResolveSettingsCardDrawFrame(Frame, 0.0f, m_vWidthPlacements[i].m_Rect.y - Frame.m_Rect.y);
			}
		}
	};

	const auto PrepareProjectedCards = [&]() -> const std::array<std::vector<int>, 3> * {
		try
		{
			const auto &aColumns = m_ProjectionCache->Resolve(Model, pTab, m_vActiveStateIndices);
			BuildPreparedCards(aColumns);
			return &aColumns;
		}
		catch(const std::bad_alloc &)
		{
			if(pScrollRegion == nullptr)
				throw;
		}
		catch(const std::length_error &)
		{
			if(pScrollRegion == nullptr)
				throw;
		}
		m_ObservedContentChanged = true;
		return nullptr;
	};

	RebuildActiveStateIndices();
	bool GeometryStateChanged = m_vActiveStateIndices != m_vLastRenderedActiveStateIndices;
	const auto *pColumns = PrepareProjectedCards();
	if(pColumns == nullptr)
		return Result;
	GeometryStateChanged = GeometryStateChanged || MeasuredGeometryChanged;

	// 先用当前 active snapshot 的几何处理控制器输入，再为最终 active snapshot 重新计算布局。
	m_vPreviousActiveStateIndices = m_vActiveStateIndices;
	bool PreLayoutGeometryChanged = false;
	const bool HasPointerInput = Input.m_MousePressed || Input.m_MouseDown || Input.m_MouseReleased;
	// Header buttons必须每帧运行以先建立 HotItem；否则鼠标首次按下时
	// DoButtonLogic 无法进入 active，释放时也就不会提交点击。
	{
		if(Ctx.m_pUi != nullptr)
			Ctx.m_pUi->BeginPreLayoutInput();
		const SPreLayoutInputScope PreLayoutInputScope{Ctx.m_pUi};
		const auto RunCardInput = [&](SPreparedCard &Card) {
			SRuntimeState &Runtime = m_vRuntimeStates[Card.m_StateIndex];
			CUiScopedInteractionOwner InteractionOwner(Ctx.m_pUi, this, Card.m_pDefinition->m_Spec.m_pStableId);
			// 鼠标按下与释放跨帧完成。预布局必须沿用上一帧实际绘制位置，
			// 否则动画中的目标矩形会先清除 active item，正式绘制阶段便无法提交点击。
			const SSettingsCardFrame PreLayoutFrame = ResolveSettingsCardDrawFrame(Card.m_Frame, Runtime.m_LastDrawOffsetX, Runtime.m_LastDrawOffsetY);
			const bool ControllerVisible = pScrollRegion == nullptr || !pScrollRegion->RectClipped(PreLayoutFrame.m_Rect) || Card.m_pDefinition->m_RenderWhenClipped;
			bool CardGeometryChanged = false;
			const CUIRect WidthButton = SettingsCardWidthButtonRect(PreLayoutFrame);
			if(ControllerVisible && WidthButton.w > 0.0f && WidthButton.h > 0.0f && Ctx.m_pUi != nullptr && !Ctx.m_pUi->RenderOnly() && !m_Drag.Active() &&
				Ctx.m_pUi->DoButtonLogic(&Runtime.m_WidthButtonId, Card.m_FullWidth, &WidthButton, BUTTONFLAG_LEFT))
			{
				CardGeometryChanged = qm_card_width::SetFullWidth(Card.m_pDefinition->m_Spec.m_pStableId, !Card.m_FullWidth);
				if(CardGeometryChanged)
				{
					m_WidthAnchorStateIndex = Card.m_StateIndex;
					// 接续点击处的重排位置；整页入场偏移仍由共享动画推进。
					m_WidthAnchorY = PreLayoutFrame.m_Rect.y - ScrollOffset.y - m_LastEntryOffsetY;
					m_WidthScrollFloor = std::max(m_WidthScrollFloor, -ScrollOffset.y);
				}
				Ctx.m_pUi->CloseInteractionSource(this, Card.m_pDefinition->m_Spec.m_pStableId);
			}
			const bool HasCustomCollapsedState = static_cast<bool>(Card.m_pDefinition->m_IsCollapsed);
			const bool CollapsedBeforeHeader = SettingsCardDeckResolveCollapsed(HasCustomCollapsedState, HasCustomCollapsedState && Card.m_pDefinition->m_IsCollapsed(), Runtime.m_DefaultCollapsed);
			bool HeaderGeometryChanged = false;
			// ActiveItem 可能在前一张卡片的释放阶段被清除。逐卡读取，避免
			// 已经完成的点击继续驱动后续被裁剪卡片的预布局回调。
			const bool HasActiveHeaderContinuation = SettingsCardDeckHasActiveItemContinuation(HasPointerInput, Ctx.m_pUi != nullptr && Ctx.m_pUi->ActiveItem() != nullptr);
			if(!m_Drag.Active() && (ControllerVisible || HasActiveHeaderContinuation) && Card.m_pDefinition->m_LeadingHeaderInput)
			{
				m_FrameRuntime.CountPreLayoutInput();
				const bool Changed = Card.m_pDefinition->m_LeadingHeaderInput(PreLayoutFrame, CollapsedBeforeHeader);
				CardGeometryChanged = CardGeometryChanged || Changed;
			}
			if((ControllerVisible || HasActiveHeaderContinuation) && Card.m_pDefinition->m_PreLayoutHeaderInput)
			{
				m_FrameRuntime.CountPreLayoutInput();
				HeaderGeometryChanged = Card.m_pDefinition->m_PreLayoutHeaderInput(PreLayoutFrame, CollapsedBeforeHeader);
				CardGeometryChanged = CardGeometryChanged || HeaderGeometryChanged;
			}
			else if((ControllerVisible || HasActiveHeaderContinuation) && Ctx.m_pUi != nullptr && !Ctx.m_pUi->RenderOnly() && SettingsCardDeckUsesDefaultCollapseControl(HasCustomCollapsedState, static_cast<bool>(Card.m_pDefinition->m_PreLayoutHeaderInput)) &&
				Ctx.m_pUi->DoButtonLogic(&Runtime.m_DefaultCollapseButtonId, CollapsedBeforeHeader, &PreLayoutFrame.m_HandleRect, BUTTONFLAG_LEFT))
			{
				const bool Collapsed = SettingsCardDeckApplyDefaultCollapseToggle(HasCustomCollapsedState, Runtime.m_DefaultCollapsed, true, false);
				if(qm_card_collapse::SetCollapsed(Card.m_pDefinition->m_Spec.m_pStableId, Collapsed))
				{
					Runtime.m_DefaultCollapsed = Collapsed;
					CardGeometryChanged = true;
					HeaderGeometryChanged = true;
				}
			}
			if(HeaderGeometryChanged && Ctx.m_pUi != nullptr)
				Ctx.m_pUi->CloseInteractionSource(this, Card.m_pDefinition->m_Spec.m_pStableId);

			const bool Collapsed = SettingsCardDeckResolveCollapsed(HasCustomCollapsedState, HasCustomCollapsedState && Card.m_pDefinition->m_IsCollapsed(), Runtime.m_DefaultCollapsed);
			const bool HasPendingPreLayoutInput = (Card.m_pDefinition->m_HasPendingPreLayoutInput && Card.m_pDefinition->m_HasPendingPreLayoutInput()) || (Ctx.m_pUi && Ctx.m_pUi->HasPendingInteractionSelection());
			const bool HasActiveContentContinuation = SettingsCardDeckHasActiveItemContinuation(HasPointerInput, Ctx.m_pUi != nullptr && Ctx.m_pUi->ActiveItem() != nullptr);
			if(!Collapsed && Card.m_pContentLayout && Card.m_pDefinition->m_ContentLayoutInput && (ControllerVisible || HasActiveContentContinuation || HasPendingPreLayoutInput) && (Ctx.m_pUi == nullptr || !Ctx.m_pUi->RenderOnly()))
			{
				// 已迁移控件每帧建立 HotItem，并消费键盘/弹层提交；新分支只在最终布局后可绘制。
				m_FrameRuntime.CountPreLayoutInput();
				if(Ctx.m_pUi != nullptr)
				{
					const CUIRect Clip = ResolveSettingsCardContentClipRect(PreLayoutFrame.m_ContentRect, PreLayoutFrame.m_Rect, Ctx.m_UiScale);
					Ctx.m_pUi->ClipEnable(&Clip);
				}
				const SPreLayoutCardClipScope ClipScope{Ctx.m_pUi};
				CardGeometryChanged = qm_settings_content::ExecuteInput(*Card.m_pDefinition, Card.m_pContentLayout, m_vContentLayoutCaches[Card.m_StateIndex], PreLayoutFrame.m_ContentRect,
							      ControllerVisible, HasActiveContentContinuation, Collapsed, Ctx.m_pUi) ||
						      CardGeometryChanged;
			}
			if(SettingsCardDeckShouldRunPreLayoutInput(HasPointerInput, HasPendingPreLayoutInput, HasActiveContentContinuation, ControllerVisible, Collapsed, PreLayoutFrame.m_ContentRect.h) && Card.m_pDefinition->m_PreLayoutInput)
			{
				m_FrameRuntime.CountPreLayoutInput();
				CardGeometryChanged = Card.m_pDefinition->m_PreLayoutInput(PreLayoutFrame.m_ContentRect) || CardGeometryChanged;
			}
			return CardGeometryChanged;
		};
		for(SPreparedCard &Card : m_vPreparedCards)
		{
			bool CardGeometryChanged;
			try
			{
				CardGeometryChanged = RunCardInput(Card);
			}
			catch(const std::bad_alloc &)
			{
				CardGeometryChanged = true;
			}
			catch(const std::length_error &)
			{
				CardGeometryChanged = true;
			}
			if(CardGeometryChanged)
			{
				// 输入可能已提交一部分状态。仅失效本卡测量，在最终布局中重新读取。
				m_vContentHeights[Card.m_StateIndex] = -1.0f;
				PreLayoutGeometryChanged = true;
			}
		}
	}
	// 预布局回调可能刚打开颜色选择器，原始按键快照不得驱动同帧拖动。
	Input = ResolveSettingsCardDeckPointerInput(Input, Ctx.m_pUi != nullptr && (Ctx.m_pUi->RenderOnly() || Ctx.m_pUi->PointerInputBlocked()));
	RebuildActiveStateIndices();
	if(m_vActiveStateIndices != m_vPreviousActiveStateIndices || PreLayoutGeometryChanged)
	{
		GeometryStateChanged = true;
		pColumns = PrepareProjectedCards();
		if(pColumns == nullptr)
			return Result;
	}
	GeometryStateChanged = GeometryStateChanged || MeasuredGeometryChanged;
	for(const SPreparedCard &Card : m_vPreparedCards)
	{
		SRuntimeState &Runtime = m_vRuntimeStates[Card.m_StateIndex];
		const bool HasCustomCollapsedState = static_cast<bool>(Card.m_pDefinition->m_IsCollapsed);
		const bool Collapsed = SettingsCardDeckResolveCollapsed(HasCustomCollapsedState, HasCustomCollapsedState && Card.m_pDefinition->m_IsCollapsed(), Runtime.m_DefaultCollapsed);
		if(Runtime.m_CollapsedInitialized && Runtime.m_LastCollapsed != Collapsed)
			GeometryStateChanged = true;
		Runtime.m_CollapsedInitialized = true;
		Runtime.m_LastCollapsed = Collapsed;
	}
	if(m_Drag.Active() && std::find(m_vActiveStateIndices.begin(), m_vActiveStateIndices.end(), m_Drag.m_StateIndex) == m_vActiveStateIndices.end())
		m_Drag.Reset();
	if(m_Drag.Active() && !Input.m_MouseDown && !Input.m_MouseReleased)
		m_Drag.Reset();
	bool EntryPending = m_FrameRuntime.AnimateEntry() && m_FrameRuntime.EntryCyclePending();
	bool EntryPositionActive = false;
	float DeckEntryOffsetY = 0.0f;
	float DeckEntryAlpha = 1.0f;
	bool ReflowTargetChanged = false;
	bool ReflowPositionActive = false;
	// 入场由整个 Deck 共享一个偏移；高度变化按当前动画底边顺排后续卡片，始终保持无重叠几何。
	bool SnapReflow = SettingsCardDeckShouldSnapReflow(GeometryStateChanged, m_Drag.Active()) || ContentHeightTargetChanged || ContentHeightAnimationActive;
	if(Ctx.m_pAnim != nullptr)
	{
		DeckEntryOffsetY = m_FrameRuntime.ResolveEntryOffset(*Ctx.m_pAnim, reinterpret_cast<uintptr_t>(this), pTab, Motion);
		DeckEntryAlpha = m_FrameRuntime.EntryAlpha();
		EntryPositionActive = m_FrameRuntime.EntryWasActive();
		EntryPending = false;
		for(const SPreparedCard &Card : m_vPreparedCards)
		{
			const SRuntimeState &Runtime = m_vRuntimeStates[Card.m_StateIndex];
			if(!ContentHeightTargetChanged && !ContentHeightAnimationActive && Motion.m_ReflowDuration > 0.0f && Runtime.m_ReflowInitialized)
			{
				const float ReflowTargetY = Card.m_Frame.m_Rect.y - ScrollOffset.y;
				ReflowTargetChanged = ReflowTargetChanged || std::abs(Runtime.m_LastReflowTargetY - ReflowTargetY) > 0.001f;
				if(Runtime.m_ReflowWasActive)
				{
					const uint64_t ReflowKey = Runtime.m_ReflowNodeKey;
					ReflowPositionActive = ReflowPositionActive || Ctx.m_pAnim->HasActiveAnimation(ReflowKey, EUiAnimProperty::POS_Y);
				}
			}
		}
	}
	m_LastEntryOffsetY = DeckEntryOffsetY;
	if(!m_Drag.Active() && Input.m_MousePressed && (Input.m_CtrlPressed || Input.m_AllowHeaderDrag) &&
		ScrollViewport.Inside({Input.m_MouseX, Input.m_MouseY}) && (Ctx.m_pUi == nullptr || Ctx.m_pUi->MouseInsideClip()) &&
		SettingsCardDeckAllowsDragStart(EntryPending, EntryPositionActive, ReflowTargetChanged, ReflowPositionActive || ContentHeightAnimationActive || WidthAnimationActive))
	{
		for(const SPreparedCard &Card : m_vPreparedCards)
		{
			const bool InHeader = PointInRect(Card.m_Frame.m_HeaderRect, Input.m_MouseX, Input.m_MouseY);
			const bool InHeaderAction = PointInRect(Card.m_Frame.m_HandleRect, Input.m_MouseX, Input.m_MouseY) || PointInRect(SettingsCardWidthButtonRect(Card.m_Frame), Input.m_MouseX, Input.m_MouseY) ||
						    (Card.m_Frame.m_LeadingHeaderActionRect.w > 0.0f && PointInRect(Card.m_Frame.m_LeadingHeaderActionRect, Input.m_MouseX, Input.m_MouseY)) ||
						    (HasSettingsCardInfo(Card.m_pDefinition->m_Spec) && PointInRect(ResolveSettingsCardInfoRect(Card.m_Frame), Input.m_MouseX, Input.m_MouseY));
			if(InHeader && !InHeaderAction)
			{
				m_WidthAnchorStateIndex = -1;
				m_Drag.m_StateIndex = Card.m_StateIndex;
				m_Drag.m_SourceColumn = Card.m_Column;
				m_Drag.m_SourceLayoutColumn = Card.m_LayoutColumn;
				m_Drag.m_TargetColumn = Card.m_Column;
				m_Drag.m_GrabOffsetX = Input.m_MouseX - Card.m_Frame.m_Rect.x;
				m_Drag.m_GrabOffsetY = Input.m_MouseY - Card.m_Frame.m_Rect.y;
				break;
			}
		}
	}

	if(m_Drag.Active())
	{
		const bool MouseInScrollViewport = PointInRect(ScrollViewport, Input.m_MouseX, Input.m_MouseY);
		if(DrawLayout.m_TwoColumns && MouseInScrollViewport)
			m_Drag.m_TargetColumn = ResolveSettingsCardDeckDropColumn(m_Drag.m_TargetColumn, m_Drag.m_SourceLayoutColumn, Input.m_MouseX, DrawLayout.m_aColumns[0], DrawLayout.m_aColumns[1]);
		m_vDragGeometry.clear();
		m_vDragGeometry.reserve(m_vPreparedCards.size());
		for(const SPreparedCard &Card : m_vPreparedCards)
		{
			const int GeometryColumn = !DrawLayout.m_TwoColumns && m_Drag.m_SourceColumn != 0 && Card.m_Column != 0 ? 1 : Card.m_Column;
			m_vDragGeometry.push_back({Card.m_StateIndex, GeometryColumn, Card.m_Frame.m_Rect});
		}
		const int GeometryTargetColumn = !DrawLayout.m_TwoColumns && m_Drag.m_SourceColumn != 0 ? 1 : m_Drag.m_TargetColumn;
		m_Drag.m_TargetOrder = ResolveSettingsCardDeckDropOrder(Input.m_MouseY, GeometryTargetColumn, m_vDragGeometry, m_Drag.m_StateIndex);
		m_aDragColumns = *pColumns;
		if(DrawLayout.m_TwoColumns)
			ApplySettingsCardDeckDragPlacement(m_aDragColumns, m_Drag.m_StateIndex, m_Drag.m_TargetColumn, m_Drag.m_TargetOrder);
		else
			ApplySettingsCardDeckSingleColumnDragPlacement(m_aDragColumns, m_Drag.m_StateIndex, m_Drag.m_TargetOrder);
		BuildPreparedCards(m_aDragColumns);

		if(pScrollRegion != nullptr && MouseInScrollViewport)
		{
			Result.m_AutoScrollDelta = SettingsCardDeckAutoScrollDelta(Input.m_MouseY, ScrollViewport, Ctx.m_UiScale);
			if(Result.m_AutoScrollDelta != 0.0f)
				// 拖拽边缘滚动是当前输入，恢复前台时不补做后台期间的交互位移。
				pScrollRegion->ScrollRelativeDirect(Result.m_AutoScrollDelta * std::clamp(Input.m_FrameDt, 0.0f, 1.0f / 15.0f));
		}

		if(Input.m_MouseReleased)
		{
			const char *pStableId = m_Drag.m_StateIndex >= 0 && m_Drag.m_StateIndex < Model.Count() ? Model.Entry(m_Drag.m_StateIndex).m_pStableId : nullptr;
			Result.m_OrderChanged = DrawLayout.m_TwoColumns ? CommitSettingsCardDeckDrop(Model, pTab, pStableId, m_Drag.m_TargetColumn, m_Drag.m_TargetOrder, &m_vActiveStateIndices) : CommitSettingsCardDeckSingleColumnDrop(Model, pTab, pStableId, m_Drag.m_TargetOrder, m_vActiveStateIndices);
			if(Result.m_OrderChanged && m_Drag.m_StateIndex >= 0 && m_Drag.m_StateIndex < (int)m_vRuntimeStates.size())
			{
				SRuntimeState &Runtime = m_vRuntimeStates[m_Drag.m_StateIndex];
				Runtime.m_DropFeedbackRemaining = Motion.m_KeepDropFeedback ? Motion.m_DropFeedbackDuration : 0.0f;
				Result.m_DropFeedbackConsumed = Runtime.m_DropFeedbackRemaining > 0.0f;
			}
			m_Drag.Reset();
		}
	}
	if(Input.m_pDiagnostics != nullptr)
	{
		for(const SPreparedCard &Card : m_vPreparedCards)
		{
			m_FrameRuntime.RecordGeometry({
				Card.m_pDefinition->m_Spec.m_pStableId,
				Card.m_Column,
				Card.m_Frame.m_Rect,
				Card.m_TargetContentHeight,
				std::max(0.0f, Card.m_Frame.m_ContentRect.h),
				Card.m_FirstLayout,
				Card.m_ContentHeightAnimationActive,
			});
		}
	}
	const FSettingsCardRender NoRender;
	const FSettingsCardRenderMeasured NoMeasuredRender;
	for(const SPreparedCard &Card : m_vPreparedCards)
	{
		SRuntimeState &Runtime = m_vRuntimeStates[Card.m_StateIndex];
		const char *pStableId = Card.m_pDefinition->m_Spec.m_pStableId;
		CUiScopedInteractionOwner InteractionOwner(Ctx.m_pUi, this, pStableId);
		const bool HasCustomCollapsedState = static_cast<bool>(Card.m_pDefinition->m_IsCollapsed);
		const bool Collapsed = SettingsCardDeckResolveCollapsed(HasCustomCollapsedState, HasCustomCollapsedState && Card.m_pDefinition->m_IsCollapsed(), Runtime.m_DefaultCollapsed);
		if(Ctx.m_pUi != nullptr)
		{
			// 折叠只在「刚折叠」那一帧关掉该卡的旧交互（内容里的下拉框等）；之后每帧仍要续期来源，
			// 否则 ⓘ 打开的说明面板也挂在同一来源上，会在下一帧被孤儿清扫收掉（折叠卡点了没反应）。
			if(Collapsed && !Runtime.m_CollapsedInteractionClosed)
			{
				Ctx.m_pUi->CloseInteractionSource(this, pStableId);
				Runtime.m_CollapsedInteractionClosed = true;
			}
			else
			{
				if(!Collapsed)
					Runtime.m_CollapsedInteractionClosed = false;
				Ctx.m_pUi->RefreshInteractionSource(this, pStableId);
			}
		}
		Runtime.m_LayoutReference = Card.m_Frame.m_Rect;
		Runtime.m_LayoutReference.y -= ScrollOffset.y;
		Runtime.m_HasLayoutReference = true;
		SSettingsCardVisualState State;
		State.m_DrawOffsetY = DeckEntryOffsetY;
		State.m_DrawAlpha = DeckEntryAlpha;
		State.m_ClipContent = Card.m_Frame.m_ContentRect.w > 0.0f && (static_cast<bool>(Card.m_pDefinition->m_RenderMeasured) || SettingsCardDeckShouldClipContent(Card.m_Frame.m_ContentRect.h > 0.0f, Card.m_ContentHeightAnimationActive));
		if(Ctx.m_pAnim != nullptr)
		{
			const bool ReflowInitializedThisFrame = !Runtime.m_ReflowInitialized;
			const float ReflowTargetY = Card.m_Frame.m_Rect.y - ScrollOffset.y;
			const bool TargetChanged = Runtime.m_ReflowInitialized && std::abs(Runtime.m_LastReflowTargetY - ReflowTargetY) > 0.001f;
			const SSettingsCardAnimationWork AnimationWork = ResolveSettingsCardAnimationWork(0.0f, false, ReflowInitializedThisFrame, SnapReflow, Motion.m_ReflowDuration, TargetChanged, Runtime.m_ReflowWasActive);
			if(ContentHeightAnimationActive || ContentHeightTargetChanged)
			{
				// 当前帧的位置已经由动画高度的底边推导，独立 POS_Y 动画会重新制造重叠。
				Runtime.m_ReflowInitialized = false;
				Runtime.m_ReflowWasActive = false;
			}
			else if(ReflowInitializedThisFrame)
			{
				Runtime.m_ReflowInitialized = true;
				Ctx.m_pAnim->SetValue(Runtime.m_ReflowNodeKey, EUiAnimProperty::POS_Y, ReflowTargetY);
			}
			if(ContentHeightAnimationActive || ContentHeightTargetChanged)
			{
				// 下一稳定帧再用最终位置初始化 reflow target。
			}
			else if(SnapReflow)
			{
				if(AnimationWork.m_SetReflowTarget)
					Ctx.m_pAnim->SetValue(Runtime.m_ReflowNodeKey, EUiAnimProperty::POS_Y, ReflowTargetY);
				Runtime.m_ReflowWasActive = false;
			}
			else if(AnimationWork.m_ResolveReflow)
			{
				if(Input.m_pDiagnostics != nullptr)
					m_FrameRuntime.CountReflowAnimationResolve();
				const uint64_t ResolvedReflowKey = Runtime.m_ReflowNodeKey;
				const float ReflowY = ResolveUiAnimSpringValue(*Ctx.m_pAnim, ResolvedReflowKey, EUiAnimProperty::POS_Y, ReflowTargetY, ui_token::motion::CARD_LAYOUT_SPRING, 2);
				State.m_DrawOffsetY += ReflowY - ReflowTargetY;
				const bool ReflowActive = Ctx.m_pAnim->HasActiveAnimation(ResolvedReflowKey, EUiAnimProperty::POS_Y);
				Runtime.m_ReflowWasActive = ReflowActive;
			}
			else
			{
				if(AnimationWork.m_SetReflowTarget)
					Ctx.m_pAnim->SetValue(Runtime.m_ReflowNodeKey, EUiAnimProperty::POS_Y, ReflowTargetY);
				Runtime.m_ReflowWasActive = false;
			}
			Runtime.m_LastReflowTargetY = ReflowTargetY;
		}
		State.m_Dragged = m_Drag.Active() && Card.m_StateIndex == m_Drag.m_StateIndex;
		if(State.m_Dragged)
		{
			State.m_DrawOffsetX = Input.m_MouseX - m_Drag.m_GrabOffsetX - Card.m_Frame.m_Rect.x;
			State.m_DrawOffsetY = Input.m_MouseY - m_Drag.m_GrabOffsetY - Card.m_Frame.m_Rect.y;
		}
		State.m_DropFeedback = Runtime.m_DropFeedbackRemaining > 0.0f;
		State.m_ReflowCompleteFeedback = false;
		Result.m_DropFeedbackConsumed = Result.m_DropFeedbackConsumed || State.m_DropFeedback;
		const bool Reveal = !m_PendingRevealStableId.empty() && str_comp(pStableId, m_PendingRevealStableId.c_str()) == 0;
		const bool Visible = pScrollRegion == nullptr || pScrollRegion->AddRect(Card.m_Frame.m_Rect, Reveal);
		if(Reveal)
		{
			Result.m_pRevealedStableId = Model.Entry(Card.m_StateIndex).m_pStableId;
			m_PendingRevealStableId.clear();
		}
		if(Visible || Card.m_pDefinition->m_RenderWhenClipped)
		{
			if(Input.m_pDiagnostics != nullptr)
				m_FrameRuntime.CountRenderedCard(SettingsCardShouldDrawChrome(Ctx.m_pUi != nullptr && Ctx.m_pUi->MeasurementOnly()));
			State.m_Collapsed = Collapsed;
			State.m_ShowDefaultCollapseButton = SettingsCardDeckUsesDefaultCollapseControl(HasCustomCollapsedState, static_cast<bool>(Card.m_pDefinition->m_PreLayoutHeaderInput));
			State.m_HoverFeedbackEnabled = !m_SuppressHoverFeedbackOnce && !ScrollMovedThisFrame && !EntryPositionActive &&
						       !ContentHeightAnimationActive && !ReflowTargetChanged && !ReflowPositionActive && !WidthAnimationActive;
			bool PointerInsideDrawFrame = false;
			SSettingsCardFrame Frame = Card.m_Frame;
			const auto HeaderAction = [&](const SSettingsCardFrame &DrawFrame, bool IsCollapsed) {
				if(Card.m_pDefinition->m_HeaderAction)
					Card.m_pDefinition->m_HeaderAction(DrawFrame, IsCollapsed);
				if(Card.m_pDefinition->m_LeadingHeaderAction)
					Card.m_pDefinition->m_LeadingHeaderAction(DrawFrame, IsCollapsed);
				const CUIRect Button = SettingsCardWidthButtonRect(DrawFrame);
				if(Ctx.m_pTextRender != nullptr && Ctx.m_pUi != nullptr)
				{
					RenderSettingsCardHeaderIcon(InputCtx, Button, Card.m_FullWidth ? EQmIcon::BORDER_ALL : EQmIcon::ARROWS_LEFT_RIGHT, Card.m_FullWidth ? FontIcons::FONT_ICON_BORDER_ALL : FontIcons::FONT_ICON_ARROWS_LEFT_RIGHT, State.m_DrawAlpha, &Runtime.m_WidthButtonId);
					if(Ctx.m_pTooltips != nullptr)
						Ctx.m_pTooltips->DoSmallToolTip(&Runtime.m_WidthButtonId, &Button, Card.m_FullWidth ? Localize("Default width") : Localize("Full width"), 10.0f * Ctx.m_UiScale);
				}
			};
			float ObservedHeight = -1.0f;
			// 卡片壳只在本次调用内执行回调。借用定义与布局，避免每帧复制绘制闭包及其捕获的文案。
			const bool RenderContent = SettingsCardDeckRendersContent(Collapsed);
			const bool RevealInteractive = Ctx.m_pUi != nullptr && !Ctx.m_pUi->RenderOnly() && !Ctx.m_pUi->MeasurementOnly();
			const auto DrawLayoutContent = [&](CUIRect &Content) {
				const qm_settings_reveal::CCardScope RevealScope(pStableId, pScrollRegion, RevealInteractive);
				qm_settings_content::RenderLayoutContent(*Card.m_pContentLayout, Content, Ctx.m_pUi, Card.m_pDefinition->m_ContentLayoutDraw);
			};
			FSettingsCardRenderMeasured LayoutRender;
			if(RenderContent && Card.m_pContentLayout && Card.m_pDefinition->m_ContentLayoutDraw)
				LayoutRender = std::cref(DrawLayoutContent);
			const auto &ContentRender = LayoutRender ? LayoutRender : Card.m_pDefinition->m_RenderMeasured;
			SettingsCard(InputCtx, Frame, Card.m_pDefinition->m_Spec, State, VisualOptions,
				RenderContent ? Card.m_pDefinition->m_Render : NoRender, std::cref(HeaderAction),
				RenderContent ? ContentRender : NoMeasuredRender, &PointerInsideDrawFrame, &ObservedHeight);
			// 内容输入或异步结果改变布局时，下一帧自动失效并重排。
			// 只在高度变化时再测量，空闲帧继续复用缓存。
			if(!Card.m_pContentLayout && !Collapsed && ObservedHeight >= 0.0f && std::abs(ObservedHeight - Card.m_TargetContentHeight) > 0.5f && (Ctx.m_pUi == nullptr || !Ctx.m_pUi->RenderOnly()))
			{
				m_vContentHeights[Card.m_StateIndex] = -1.0f;
				m_ObservedContentChanged = true;
			}
			Runtime.m_PointerInsideLastFrame = PointerInsideDrawFrame;
			if(Ctx.m_pUi != nullptr && !Ctx.m_pUi->RenderOnly())
			{
				Runtime.m_LastDrawOffsetX = State.m_DrawOffsetX;
				Runtime.m_LastDrawOffsetY = State.m_DrawOffsetY;
			}
		}
		else
			Runtime.m_PointerInsideLastFrame = false;
	}

	if(pScrollRegion != nullptr)
	{
		// 变窄可能缩短整页；保留当前视口需要的尾部空间，避免滚动边界把卡头挪走。
		// 玩家向上滚动时同步回收这段空白，不扩大可滚动范围。
		m_WidthScrollFloor = std::min(m_WidthScrollFloor, std::max(0.0f, -ScrollOffset.y));
		if(m_WidthScrollFloor > 0.0f)
			pScrollRegion->AddRect({ScrollViewport.x, ScrollViewport.y + ScrollOffset.y, 0.0f, ScrollViewport.h + m_WidthScrollFloor});
		ScrollRegionScope.m_pScrollRegion = nullptr;
		pScrollRegion->End();
	}
	for(SRuntimeState &Runtime : m_vRuntimeStates)
	{
		Runtime.m_DropFeedbackRemaining = std::max(0.0f, Runtime.m_DropFeedbackRemaining - std::max(0.0f, Input.m_FrameDt));
	}
	// 入场或重排期间鼠标可能仍停在卡片最终位置；只有布局稳定后再次移动鼠标才恢复 hover 亮度，
	// 避免动画结束的首帧从普通背景突然跳到高亮背景。
	const bool LayoutStable = !EntryPending && !EntryPositionActive && !ContentHeightAnimationActive && !ReflowTargetChanged && !ReflowPositionActive && !WidthAnimationActive;
	// 把「卡片还在动」发布给外部：语音冷启动这类一次性重活要等动画播完，
	// 否则展开动画和音频子系统初始化会压在同一帧。
	qm_settings_motion::PublishCardAnimationActive(!LayoutStable);
	if(m_SuppressHoverFeedbackOnce && LayoutStable && m_HasPointerPosition &&
		(std::abs(Input.m_MouseX - m_LastPointerX) > 0.001f || std::abs(Input.m_MouseY - m_LastPointerY) > 0.001f))
		m_SuppressHoverFeedbackOnce = false;
	m_LastPointerX = Input.m_MouseX;
	m_LastPointerY = Input.m_MouseY;
	m_HasPointerPosition = true;
	m_vLastRenderedActiveStateIndices = m_vActiveStateIndices;
	return Result;
}
