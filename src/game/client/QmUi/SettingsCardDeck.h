#ifndef GAME_CLIENT_QMUI_SETTINGSCARDDECK_H
#define GAME_CLIENT_QMUI_SETTINGSCARDDECK_H

#include "QmCardRegistry.h"
#include "SettingsCard.h"
#include "SettingsCardDeckLogic.h"
#include "SettingsCardWidth.h"
#include "SettingsContentLayout.h"
#include "SettingsPageLayout.h"

#include <array>
#include <cstdint>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

class CScrollRegion;
struct CScrollRegionParams;
struct IUiContext;

struct SSettingsCardDefinition
{
	SSettingsCardSpec m_Spec;
	FSettingsCardMeasure m_Measure;
	FSettingsCardRender m_Render;
	FSettingsCardRenderMeasured m_RenderMeasured;
	// 已迁移内容声明：每帧比较真实尺寸属性，稳定布局复用；输入和绘制共用结果。
	std::function<std::shared_ptr<const CSettingsContentLayout>(CSettingsContentLayoutCache &, float)> m_ResolveContentLayout;
	std::function<void(const CSettingsContentLayout &, CUIRect)> m_ContentLayoutInput;
	std::function<void(const CSettingsContentLayout &, CUIRect)> m_ContentLayoutDraw;
	FSettingsCardPreLayoutInput m_PreLayoutInput;
	FSettingsCardHasPendingPreLayoutInput m_HasPendingPreLayoutInput;
	FSettingsCardPreLayoutHeaderInput m_PreLayoutHeaderInput;
	FSettingsCardHeaderAction m_HeaderAction;
	std::function<bool()> m_IsCollapsed;
	std::function<bool()> m_IsVisible;
	// 控制其他卡片可见性的输入在最终布局前处理。
	bool m_VisibilityController = false;
	// 内容高度依赖配置或运行时状态时，每帧重新测量。
	bool m_MeasureEachFrame = false;
	// 非零版本变化时重新测量，用于避免空闲帧重复执行昂贵布局。
	uint64_t m_MeasureRevision = 0;
	bool m_RenderWhenClipped = false;
	FSettingsCardHeaderAction m_LeadingHeaderAction;
	float m_LeadingHeaderActionWidth = 0.0f;
	// 前置操作有自己的输入回调，可以与默认折叠按钮同时使用。
	FSettingsCardPreLayoutHeaderInput m_LeadingHeaderInput;
};

struct SSettingsCardDeckInput
{
	float m_MouseX = 0.0f;
	float m_MouseY = 0.0f;
	bool m_MousePressed = false;
	bool m_MouseDown = false;
	bool m_MouseReleased = false;
	bool m_CtrlPressed = false;
	bool m_AllowHeaderDrag = true;
	float m_FrameDt = 1.0f / 60.0f;
	const CScrollRegionParams *m_pScrollParams = nullptr;
	SSettingsCardDeckFrameDiagnostics *m_pDiagnostics = nullptr;
};

// 输入快照可能采集于本帧弹层打开之前，Deck 在预布局前后都需重新隔离。
inline SSettingsCardDeckInput ResolveSettingsCardDeckPointerInput(SSettingsCardDeckInput Input, bool Blocked)
{
	if(Blocked)
	{
		Input.m_MousePressed = false;
		Input.m_MouseDown = false;
		Input.m_MouseReleased = false;
		Input.m_CtrlPressed = false;
		Input.m_AllowHeaderDrag = false;
	}
	return Input;
}

struct SSettingsCardDeckResult
{
	const char *m_pRevealedStableId = nullptr;
	float m_AutoScrollDelta = 0.0f;
	bool m_DropFeedbackConsumed = false;
	bool m_ReflowCompleteFeedbackConsumed = false;
	bool m_OrderChanged = false;
};

// 定义与查询键一起发布；失败不能清掉旧回调或把半份定义标为新版本。
class CSettingsCardDefinitionsCache
{
	std::vector<SSettingsCardDefinition> m_vDefinitions;
	std::string m_Tab;
	uint64_t m_Revision = 0;
	ESettingsCardRenderPass m_RenderPass = ESettingsCardRenderPass::INTERACTIVE;
	bool m_Initialized = false;

public:
	enum class EPrepareResult
	{
		UNCHANGED,
		PREPARED,
		DEFERRED,
	};

	template<typename FBuildDefinitions>
	EPrepareResult TryPrepare(const char *pTab, uint64_t Revision, ESettingsCardRenderPass RenderPass, FBuildDefinitions &&BuildDefinitions)
	{
		return TryPrepare(pTab, Revision, RenderPass, std::forward<FBuildDefinitions>(BuildDefinitions), [](const auto &) { return true; });
	}
	template<typename FBuildDefinitions, typename FBeforePublish>
	EPrepareResult TryPrepare(const char *pTab, uint64_t Revision, ESettingsCardRenderPass RenderPass, FBuildDefinitions &&BuildDefinitions, FBeforePublish &&BeforePublish)
	{
		if(!SettingsCardDeckDefinitionsCacheKeyChanged(m_Initialized, m_Revision, Revision, m_Tab.c_str(), pTab, m_RenderPass, RenderPass))
			return EPrepareResult::UNCHANGED;
		try
		{
			std::string Tab(pTab != nullptr ? pTab : "");
			std::vector<SSettingsCardDefinition> vCandidate;
			BuildDefinitions(vCandidate);
			// 消费者尚不能撤回旧视图来源时，显式延迟整份发布。
			if(!BeforePublish(vCandidate))
				return EPrepareResult::DEFERRED;
			m_vDefinitions.swap(vCandidate);
			m_Tab.swap(Tab);
			m_Revision = Revision;
			m_RenderPass = RenderPass;
			m_Initialized = true;
			return EPrepareResult::PREPARED;
		}
		catch(const std::bad_alloc &)
		{
			return EPrepareResult::DEFERRED;
		}
		catch(const std::length_error &)
		{
			return EPrepareResult::DEFERRED;
		}
	}
	const std::vector<SSettingsCardDefinition> &Definitions() const { return m_vDefinitions; }
};

// 设置卡片的 client-only 协调器：唯一负责声明式 definition 的排序、拖拽、滚动与 canonical shell 接线。
class CSettingsCardDeck
{
public:
	SSettingsCardDeckResult Render(const IUiContext &Ctx, const SSettingsPageLayoutFrame &Layout, const char *pTab, const std::vector<SSettingsCardDefinition> &vCards, qm_card_order::CModel &Model, CScrollRegion *pScrollRegion, const SSettingsCardDeckInput &Input, const SCardMotionSpec &Motion, const SSettingsCardDeckVisualOptions &VisualOptions);
	template<typename FBuildDefinitions>
	SSettingsCardDeckResult RenderCached(const IUiContext &Ctx, const SSettingsPageLayoutFrame &Layout, const char *pTab, uint64_t DefinitionsRevision, FBuildDefinitions &&BuildDefinitions, qm_card_order::CModel &Model, CScrollRegion *pScrollRegion, const SSettingsCardDeckInput &Input, const SCardMotionSpec &Motion, const SSettingsCardDeckVisualOptions &VisualOptions, uint64_t MeasurementEnvironmentRevision = UINT64_MAX)
	{
		const ESettingsCardRenderPass RenderPass = RenderPassMode(Ctx);
		std::optional<SDefinitionPreparation> Preparation;
		const auto Prepared = m_DefinitionsCache.TryPrepare(pTab, DefinitionsRevision, RenderPass, std::forward<FBuildDefinitions>(BuildDefinitions), [&](const auto &vCandidate) {
			if(pTab != nullptr)
			{
				if(ShouldDeferDefinitionView(Ctx, pTab, vCandidate, Model))
					return false;
				Preparation.emplace(PrepareDefinitions(pTab, vCandidate, Model));
				if(Preparation->m_View)
				{
					// 回调关闭已生效就不回滚；旧定义仍在，旧 runtime 地址也尚未退休。
					ClosePreparedInteractionSources(Ctx);
					Preparation->m_InteractionsClosed = true;
					if(Preparation->m_ModelCount != Model.Count() || Preparation->m_StateIndexRevision != Model.StateIndexRevision())
					{
						Preparation.emplace(PrepareDefinitions(pTab, vCandidate, Model));
						Preparation->m_InteractionsClosed = true;
					}
				}
			}
			return true;
		});
		if(Prepared == CSettingsCardDefinitionsCache::EPrepareResult::DEFERRED)
		{
			// 发布延迟时也结束已经松手的拖拽，避免下一次点击误提交。
			if(RenderPass != ESettingsCardRenderPass::INTERACTIVE || !Input.m_MouseDown)
				m_Drag.Reset();
			return {};
		}
		if(Prepared == CSettingsCardDefinitionsCache::EPrepareResult::PREPARED)
		{
			m_CachedDefinitionsDirty = true;
			// 定义刷新不等于所有内容变化。显式环境版本允许按单卡版本保留邻卡缓存；
			// 尚未迁移的调用方继续保留旧的全组失效合同。
			m_InvalidateMeasurementsOnDefinitionsPrepare = MeasurementEnvironmentRevision == UINT64_MAX || m_MeasurementEnvironmentRevision != MeasurementEnvironmentRevision;
			m_MeasurementEnvironmentRevision = MeasurementEnvironmentRevision;
		}
		return RenderInternal(Ctx, Layout, pTab, m_DefinitionsCache.Definitions(), Model, pScrollRegion, Input, Motion, VisualOptions, true, Preparation ? &*Preparation : nullptr);
	}
	void RequestReveal(const char *pStableId);
	void RequestReveal(std::string StableId) noexcept;
	void BeginDisplayCycle(uint64_t DisplayCycle, bool AnimateEntry);

private:
	struct SPreparedCard
	{
		const SSettingsCardDefinition *m_pDefinition = nullptr;
		int m_StateIndex = -1;
		int m_Column = 0;
		// 几何排布使用实际半宽列，拖拽与持久化仍使用上面的排序列。
		int m_LayoutColumn = 0;
		bool m_FullWidth = false;
		SSettingsCardFrame m_Frame;
		float m_TargetContentHeight = 0.0f;
		bool m_FirstLayout = false;
		bool m_ContentHeightAnimationActive = false;
		std::shared_ptr<const CSettingsContentLayout> m_pContentLayout;
	};

	struct SRuntimeState
	{
		uint64_t m_StableIdHash = 0;
		uint64_t m_ReflowNodeKey = 0;
		uint64_t m_HeightNodeKey = 0;
		uint64_t m_WidthNodeKey = 0;
		float m_DropFeedbackRemaining = 0.0f;
		float m_LastReflowTargetY = 0.0f;
		float m_AnimatedContentHeight = 0.0f;
		float m_LastContentHeightTarget = 0.0f;
		// 内容高度补间由 Deck 自己推进：记录这一段过渡的起点、目标和已累计时长。
		float m_ContentHeightAnimFrom = 0.0f;
		float m_ContentHeightAnimTo = 0.0f;
		float m_ContentHeightAnimElapsed = 0.0f;
		float m_LastDrawOffsetX = 0.0f;
		float m_LastDrawOffsetY = 0.0f;
		bool m_ReflowInitialized = false;
		bool m_ReflowWasActive = false;
		bool m_ContentHeightInitialized = false;
		bool m_ContentHeightWasActive = false;
		CSettingsCardWidthMotion m_WidthMotion;
		bool m_CollapsedInitialized = false;
		bool m_LastCollapsed = false;
		// 折叠当帧已经关过该卡的交互来源，避免折叠卡每帧关闭（会把 ⓘ 的面板当帧收掉）。
		bool m_CollapsedInteractionClosed = false;
		bool m_DefaultCollapsed = false;
		bool m_HasLayoutReference = false;
		CUIRect m_LayoutReference{};
		char m_DefaultCollapseButtonId = 0;
		char m_WidthButtonId = 0;
		bool m_PointerInsideLastFrame = false;
	};

	struct SDragState
	{
		int m_StateIndex = -1;
		int m_SourceColumn = 1;
		int m_SourceLayoutColumn = 1;
		int m_TargetColumn = 1;
		int m_TargetOrder = 0;
		float m_GrabOffsetX = 0.0f;
		float m_GrabOffsetY = 0.0f;

		bool Active() const { return m_StateIndex >= 0; }
		void Reset() { *this = {}; }
	};

	struct SDefinitionViewState
	{
		std::vector<SRuntimeState> m_vRuntimeStates;
		std::vector<float> m_vContentHeights;
		std::vector<float> m_vContentWidths;
		std::vector<uint64_t> m_vMeasureRevisions;
		std::vector<std::shared_ptr<const CSettingsContentLayout>> m_vContentLayouts;
		std::vector<CSettingsContentLayoutCache> m_vContentLayoutCaches;
		std::vector<int> m_vActiveStateIndices;
		settings_card_deck_logic::CProjectionCache m_ProjectionCache;
	};

	struct SDefinitionPreparation
	{
		std::vector<const SSettingsCardDefinition *> m_vDefinitionsByState;
		std::vector<int> m_vBoundStateIndices;
		std::vector<std::string> m_vStableIds;
		std::string m_Tab;
		std::string m_RenderedTab;
		const SSettingsCardDefinition *m_pData = nullptr;
		size_t m_Count = 0;
		int m_ModelCount = 0;
		uint64_t m_StateIndexRevision = 0;
		std::optional<SDefinitionViewState> m_View;
		bool m_InteractionsClosed = false;
	};

	static ESettingsCardRenderPass RenderPassMode(const IUiContext &Ctx);
	bool DefinitionViewChanged(const char *pTab, const std::vector<SSettingsCardDefinition> &vCards, const qm_card_order::CModel &Model) const;
	bool ShouldDeferDefinitionView(const IUiContext &Ctx, const char *pTab, const std::vector<SSettingsCardDefinition> &vCards, const qm_card_order::CModel &Model) const;
	SDefinitionPreparation PrepareDefinitions(const char *pTab, const std::vector<SSettingsCardDefinition> &vCards, const qm_card_order::CModel &Model) const;
	void CommitDefinitions(SDefinitionPreparation &Preparation) noexcept;
	void ClosePreparedInteractionSources(const IUiContext &Ctx);
	void ResetDefinitionViewState() noexcept;
	SSettingsCardDeckResult RenderInternal(const IUiContext &Ctx, const SSettingsPageLayoutFrame &Layout, const char *pTab, const std::vector<SSettingsCardDefinition> &vCards, qm_card_order::CModel &Model, CScrollRegion *pScrollRegion, const SSettingsCardDeckInput &Input, const SCardMotionSpec &Motion, const SSettingsCardDeckVisualOptions &VisualOptions, bool PersistentDefinitions, SDefinitionPreparation *pPreparation = nullptr);

	CSettingsCardDeckFrameRuntime m_FrameRuntime;
	bool m_SuppressHoverFeedbackOnce = false;
	bool m_ObservedContentChanged = false;
	bool m_HasPointerPosition = false;
	bool m_HasScrollOffset = false;
	float m_LastPointerX = 0.0f;
	float m_LastPointerY = 0.0f;
	float m_LastScrollOffsetY = 0.0f;
	float m_WidthScrollFloor = 0.0f;
	int m_WidthAnchorStateIndex = -1;
	float m_WidthAnchorY = 0.0f;
	float m_LastEntryOffsetY = 0.0f;
	float m_LastWidthViewport = -1.0f;
	uint64_t m_WidthLayoutRevision = UINT64_MAX;
	float m_LastViewportHeight = -1.0f;
	// 动效运行时的帧时钟读数，用于识别渲染帧边界：同一帧里 Deck 可能跑两趟。
	float m_LastContentHeightFrameTimeSec = -1.0f;
	std::string m_LastRenderedTab;
	std::string m_PendingRevealStableId;
	SDragState m_Drag;
	std::vector<SRuntimeState> m_vRuntimeStates;
	std::vector<float> m_vContentHeights;
	std::vector<float> m_vContentWidths;
	std::vector<uint64_t> m_vMeasureRevisions;
	std::vector<std::shared_ptr<const CSettingsContentLayout>> m_vContentLayouts;
	std::vector<CSettingsContentLayoutCache> m_vContentLayoutCaches;
	// 仅存退场卡片的不可变几何，哈希只选候选槽，命中仍须核对每一行。
	std::array<CSettingsContentLayoutCache::TGeometry, 64> m_aReusableGeometry;
	CSettingsCardDefinitionsCache m_DefinitionsCache;
	uint64_t m_MeasurementEnvironmentRevision = UINT64_MAX;
	bool m_CachedDefinitionsDirty = false;
	bool m_InvalidateMeasurementsOnDefinitionsPrepare = false;
	int m_PreparedDefinitionModelCount = -1;
	uint64_t m_PreparedDefinitionStateIndexRevision = UINT64_MAX;
	const SSettingsCardDefinition *m_pPreparedDefinitionData = nullptr;
	size_t m_PreparedDefinitionCount = 0;
	std::string m_PreparedDefinitionTab;
	std::vector<std::string> m_vPreparedStableIds;
	std::vector<const SSettingsCardDefinition *> m_vDefinitionsByState;
	std::vector<int> m_vBoundDefinitionStateIndices;
	std::vector<int> m_vActiveStateIndices;
	std::vector<int> m_vPreviousActiveStateIndices;
	std::vector<int> m_vLastRenderedActiveStateIndices;
	std::vector<SPreparedCard> m_vPreparedCards;
	std::vector<SSettingsCardWidthPlacement> m_vWidthPlacements;
	CSettingsCardWidthLayout m_WidthLayout;
	std::vector<SSettingsCardDeckItemGeometry> m_vDragGeometry;
	std::array<std::vector<int>, 3> m_aDragColumns;
	std::optional<settings_card_deck_logic::CProjectionCache> m_ProjectionCache;
	CSettingsCardDeckPackingPlan m_PackingPlan;
};

#endif // GAME_CLIENT_QMUI_SETTINGSCARDDECK_H
