#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_PREVIEW_PANEL_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_PREVIEW_PANEL_H

#include <engine/client/map_download_resolver.h>
#include <engine/http.h>
#include <engine/map.h>
#include <engine/storage.h>

#include <game/client/QmUi/SecondaryPanel.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiContext.h>
#include <game/client/components/qmclient/browser_map_preview.h>
#include <game/client/components/qmclient/map_download_index.h>
#include <game/client/ui.h>
#include <game/localization.h>
#include <game/map/map_load_task.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class CGameClient;

// 只管理本面板的逐层准备失败；map、layers 和已上传图片继续由原缓存项持有。
class CQmMapPreviewLayerPreparation
{
	bool m_Failed = false;
	float m_RetryAfterTime = 0.0f;

	template<typename TRenderer>
	static bool ReleaseRenderer(std::unique_ptr<TRenderer> &pRenderer)
	{
		if(pRenderer == nullptr)
			return true;
		try
		{
			// Clear 先销毁失败协程；GPU 删除失败时，图层和 BO 身份仍留在原 owner。
			pRenderer->UnloadMap();
		}
		catch(const std::bad_alloc &)
		{
			return false;
		}
		catch(const std::length_error &)
		{
			return false;
		}
		pRenderer.reset();
		return true;
	}

public:
	static constexpr float RETRY_DELAY = 2.0f;
	bool HasFailed() const { return m_Failed; }

	template<typename TRenderer>
	bool Advance(std::unique_ptr<TRenderer> &pRenderer, float Now, std::chrono::milliseconds Budget = std::chrono::milliseconds(2))
	{
		if(m_Failed || pRenderer == nullptr)
			return false;
		try
		{
			// 地图预览与游戏内共享同一套分帧准备；不能在界面线程整层 Finish，
			// 否则大地图的首个图层会把打开面板的那一帧直接卡住。
			return pRenderer->AdvanceMapLoad(1, CMapLoadTask::TClock::now() + Budget);
		}
		catch(const std::bad_alloc &)
		{
		}
		catch(const std::length_error &)
		{
		}
		m_Failed = true;
		m_RetryAfterTime = Now + RETRY_DELAY;
		ReleaseRenderer(pRenderer);
		return false;
	}

	template<typename TRenderer, typename TCreateRenderer>
	void Retry(std::unique_ptr<TRenderer> &pRenderer, float Now, TCreateRenderer &&CreateRenderer)
	{
		if(!m_Failed || Now < m_RetryAfterTime)
			return;
		m_RetryAfterTime = Now + RETRY_DELAY;
		if(!ReleaseRenderer(pRenderer))
			return;
		try
		{
			// 候选只初始化加载状态，不上传图层；完整缓存项与图片来源不参与替换。
			auto pCandidate = CreateRenderer();
			if(pCandidate == nullptr)
				return;
			pRenderer = std::move(pCandidate);
			m_Failed = false;
		}
		catch(const std::bad_alloc &)
		{
		}
		catch(const std::length_error &)
		{
		}
	}
};

// 目录正文先完整解析为候选；资源失败不追加半份条目，也不覆盖已发布列表。
class CQmMapPreviewDownloadIndex
{
	std::vector<std::string> m_vHrefs;

public:
	const std::vector<std::string> &Hrefs() const { return m_vHrefs; }
	bool Prepare(std::string_view Html) noexcept
	{
		try
		{
			std::vector<std::string> vCandidate;
			size_t Pos = 0;
			while((Pos = Html.find("href=\"", Pos)) != std::string_view::npos)
			{
				Pos += 6;
				const size_t End = Html.find('"', Pos);
				if(End == std::string_view::npos)
					break;
				const auto Href = Html.substr(Pos, End - Pos);
				if(Href.size() > 4 && Href.compare(Href.size() - 4, 4, ".map") == 0 && Href.find('/') == std::string_view::npos)
					vCandidate.emplace_back(Href);
				Pos = End + 1;
			}
			m_vHrefs.swap(vCandidate);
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
};

// 面板只保留一份地图文件请求。Abort 只提出取消，Done 才表示旧临时文件 owner 已结束。
class CQmMapPreviewDownloadState
{
	CQmMapPreviewDownloadIndex m_Index;
	std::shared_ptr<IHttpRequest> m_pIndexTask;
	bool m_IndexLoaded = false;
	bool m_IndexFailed = false;
	std::shared_ptr<IHttpRequest> m_pDownloadTask;
	char m_aDownloadName[MAX_MAP_LENGTH] = {};
	char m_aFailedName[MAX_MAP_LENGTH] = {};
	char m_aUnconditionalRetryName[MAX_MAP_LENGTH] = {};
	bool m_StoppingDownload = false;
	bool m_RecheckRequested = false;
	bool m_LocalReadFailed = false;

	bool Matches(const char *pMapName) const
	{
		return m_pDownloadTask != nullptr && str_comp(m_aDownloadName, pMapName) == 0;
	}
	void ResetDownload() noexcept
	{
		m_pDownloadTask.reset();
		m_aDownloadName[0] = '\0';
		m_StoppingDownload = false;
		m_RecheckRequested = false;
		m_LocalReadFailed = false;
	}
	void CancelIndex() noexcept
	{
		if(m_pIndexTask != nullptr && !m_pIndexTask->Done())
			m_pIndexTask->Abort();
		m_pIndexTask.reset();
	}

	template<typename TCreateRequest>
	bool EnsureIndex(IHttp &Http, const char *pBaseUrl, TCreateRequest &CreateRequest)
	{
		if(m_IndexLoaded)
			return true;
		if(m_pIndexTask != nullptr)
		{
			if(!m_pIndexTask->Done())
				return false;
			if(m_pIndexTask->State() == EHttpState::DONE)
			{
				unsigned char *pData = nullptr;
				size_t Length = 0;
				m_pIndexTask->Result(&pData, &Length);
				const std::string_view Html = pData != nullptr ? std::string_view(reinterpret_cast<const char *>(pData), Length) : std::string_view{};
				m_IndexLoaded = m_Index.Prepare(Html);
			}
			m_IndexFailed = !m_IndexLoaded;
			m_pIndexTask.reset();
			return m_IndexLoaded;
		}
		if(m_IndexFailed)
			return false;
		char aIndexUrl[512];
		str_format(aIndexUrl, sizeof(aIndexUrl), "%s/", pBaseUrl);
		auto pTask = CreateRequest(aIndexUrl);
		if(pTask == nullptr)
		{
			m_IndexFailed = true;
			return false;
		}
		pTask->WriteToMemory();
		pTask->MaxResponseSize(8 * 1024 * 1024);
		pTask->Timeout(CTimeout{10000, 60000, 1024, 10});
		pTask->LogProgress(HTTPLOG::FAILURE);
		std::shared_ptr<IHttpRequest> pCandidate(std::move(pTask));
		Http.Run(pCandidate);
		m_pIndexTask = std::move(pCandidate);
		return false;
	}

public:
	~CQmMapPreviewDownloadState() { Stop(); }
	CQmMapPreviewDownloadState() = default;
	CQmMapPreviewDownloadState(const CQmMapPreviewDownloadState &) = delete;
	CQmMapPreviewDownloadState &operator=(const CQmMapPreviewDownloadState &) = delete;

	bool HasFailed(const char *pMapName) const
	{
		if(m_IndexFailed || (m_aFailedName[0] != '\0' && str_comp(m_aFailedName, pMapName) == 0))
			return true;
		if(!Matches(pMapName) || m_StoppingDownload)
			return false;
		const auto State = m_pDownloadTask->State();
		return m_LocalReadFailed || State == EHttpState::ERROR || State == EHttpState::ABORTED;
	}
	int Progress(const char *pMapName) const
	{
		if(m_pIndexTask != nullptr)
			return m_pIndexTask->Progress();
		return Matches(pMapName) && !m_StoppingDownload ? m_pDownloadTask->Progress() : -1;
	}

	template<typename TCreateRequest>
	bool Ensure(const char *pMapName, const char *pBaseUrl, IHttp &Http, IStorage *pStorage, TCreateRequest &&CreateRequest) noexcept
	{
		if(pMapName == nullptr || pMapName[0] == '\0')
			return false;
		if(str_comp(m_aFailedName, pMapName) != 0)
			m_aFailedName[0] = '\0';
		if(HasFailed(pMapName))
			return false;
		if(m_pDownloadTask != nullptr)
		{
			if(!m_StoppingDownload && Matches(pMapName))
				return true;
			if(!m_pDownloadTask->Done())
			{
				m_StoppingDownload = true;
				m_pDownloadTask->Abort();
				return true;
			}
			ResetDownload();
		}
		try
		{
			if(!EnsureIndex(Http, pBaseUrl, CreateRequest))
				return m_pIndexTask != nullptr;
			char aEscaped[MAX_MAP_LENGTH * 3];
			EscapeUrl(aEscaped, sizeof(aEscaped), pMapName);
			const std::string Prefix = std::string(aEscaped) + "_";
			const std::string Href = QmSelectMapDownloadHref(m_Index.Hrefs(), Prefix);
			SQmMapDownloadPlan Plan;
			if(Href.empty() || !QmBuildIndexedMapDownloadPlan(pMapName, Href, pBaseUrl, &Plan))
			{
				str_copy(m_aFailedName, pMapName);
				return false;
			}
			auto pTask = CreateRequest(Plan.m_Url.c_str());
			if(pTask == nullptr)
			{
				str_copy(m_aFailedName, pMapName);
				return false;
			}
			pTask->WriteToFile(pStorage, Plan.m_FileName.c_str(), IStorage::TYPE_SAVE);
			pTask->Timeout(CTimeout{4000, 0, 500, 5});
			// 已知同名本地地图不可读时获取完整正文，避免 304 继续保留坏文件。
			if(str_comp(m_aUnconditionalRetryName, pMapName) == 0)
				pTask->SkipByFileTime(false);
			std::shared_ptr<IHttpRequest> pCandidate(std::move(pTask));
			// Run 接管前的资源异常留在局部；返回后只做无分配的所有权发布。
			Http.Run(pCandidate);
			m_pDownloadTask = std::move(pCandidate);
			str_copy(m_aDownloadName, pMapName);
			return true;
		}
		catch(const std::bad_alloc &)
		{
		}
		catch(const std::length_error &)
		{
		}
		// 失败记录只写固定数组；不能在分配失败的恢复分支再申请字符串。
		str_copy(m_aFailedName, pMapName);
		if(!m_IndexLoaded)
		{
			m_IndexFailed = true;
			CancelIndex();
		}
		return false;
	}
	bool Ensure(const char *pMapName, const char *pBaseUrl, IHttp &Http, IStorage *pStorage) noexcept
	{
		return Ensure(pMapName, pBaseUrl, Http, pStorage, &HttpGet);
	}

	void Retry() noexcept
	{
		m_aFailedName[0] = '\0';
		m_IndexFailed = false;
		CancelIndex();
		if(m_pDownloadTask == nullptr || m_pDownloadTask->Done())
			ResetDownload();
		else
		{
			m_StoppingDownload = true;
			m_pDownloadTask->Abort();
		}
	}
	bool Stop() noexcept
	{
		CancelIndex();
		if(m_pDownloadTask == nullptr || m_pDownloadTask->Done())
			return true;
		m_StoppingDownload = true;
		m_pDownloadTask->Abort();
		return false;
	}
	bool TakeCompletedDownload(const char *pMapName) noexcept
	{
		if(!Matches(pMapName) || m_StoppingDownload || m_RecheckRequested || m_pDownloadTask->State() != EHttpState::DONE)
			return false;
		m_RecheckRequested = true;
		return true;
	}
	std::weak_ptr<IHttpRequest> ValidationRequest(const char *pMapName) const noexcept
	{
		if(Matches(pMapName) && !m_StoppingDownload && m_pDownloadTask->State() == EHttpState::DONE)
			return m_pDownloadTask;
		return {};
	}
	void LocalLoadResult(const std::weak_ptr<IHttpRequest> &Request, bool Success) noexcept
	{
		const auto pRequest = Request.lock();
		if(pRequest != nullptr && pRequest == m_pDownloadTask && !m_StoppingDownload && pRequest->State() == EHttpState::DONE)
		{
			m_LocalReadFailed = !Success;
			if(!Success)
				str_copy(m_aUnconditionalRetryName, m_aDownloadName);
			else if(str_comp(m_aUnconditionalRetryName, m_aDownloadName) == 0)
				m_aUnconditionalRetryName[0] = '\0';
		}
	}
};

// 缓存项进入回收后不再绘制；删除命令失败时，所有来源与 GPU 身份仍由原项持有。
// 模板只隔离资源接口，生产缓存和真实 renderer 的回归共用这条清理、腾位入口。
template<typename TEntry>
class CQmMapPreviewCacheEntries
{
	IGraphics *m_pGraphics;
	std::vector<std::unique_ptr<TEntry>> m_vEntries;

public:
	static constexpr size_t CAPACITY = 3;
	static constexpr float MIN_AGE = 0.4f;

	explicit CQmMapPreviewCacheEntries(IGraphics *pGraphics) :
		m_pGraphics(pGraphics)
	{
		m_vEntries.reserve(CAPACITY);
	}
	~CQmMapPreviewCacheEntries()
	{
		// 显式 Clear 负责图形清理；终态析构只取消任务并释放 CPU owner。
		for(auto &pEntry : m_vEntries)
			pEntry->CancelLoad();
	}

	size_t Size() const { return m_vEntries.size(); }
	TEntry *Find(const char *pMapName) const
	{
		for(const auto &pEntry : m_vEntries)
			if(str_comp(pEntry->m_aMapName, pMapName) == 0)
				return pEntry.get();
		return nullptr;
	}
	static bool IsInitializing(const TEntry *pEntry) { return pEntry == nullptr || pEntry->m_Retiring; }

	bool Release(TEntry &Entry)
	{
		Entry.m_Retiring = true;
		Entry.CancelLoad();
		try
		{
			if(m_pGraphics != nullptr && Entry.m_GraphicsResetVersion == m_pGraphics->GraphicsResourcesResetVersion())
			{
				// renderer 借用地图和图片；先收回图层，再删除图片和离屏目标。
				if(Entry.m_pRenderer != nullptr)
					Entry.m_pRenderer->UnloadMap();
				if(Entry.m_pImages != nullptr)
					Entry.m_pImages->UnloadPreview();
				if(Entry.m_RenderTarget.IsValid())
					m_pGraphics->DestroyRenderTarget(&Entry.m_RenderTarget);
			}
			else
			{
				// 旧代 GPU 已整体失效；先销毁协程借用，再关闭地图，不向新代发送删除。
				Entry.m_pRenderer.reset();
				Entry.m_RenderTarget.Invalidate();
			}
			if(Entry.m_pMap != nullptr)
				Entry.m_pMap->Unload();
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

	bool Clear()
	{
		for(auto It = m_vEntries.begin(); It != m_vEntries.end();)
		{
			if(Release(**It))
				It = m_vEntries.erase(It);
			else
				++It;
		}
		return m_vEntries.empty();
	}

	// 快速重选时未出过画面的地图不占用最近预览的保护期。删除失败的条目留在原位重试。
	void RetireSuperseded(const char *pSelected)
	{
		for(auto It = m_vEntries.begin(); It != m_vEntries.end();)
		{
			auto &Entry = **It;
			if(str_comp(Entry.m_aMapName, pSelected) != 0 && (Entry.m_Retiring || (!Entry.m_RenderSerial && !Entry.m_LoadFailed)) && Release(Entry))
				It = m_vEntries.erase(It);
			else
				++It;
		}
	}

	bool MakeRoom(float Now)
	{
		if(m_vEntries.size() < CAPACITY)
			return true;
		// Touch 和 Insert 维持最近使用顺序；失败项留在原位，继续尝试其他可淘汰项。
		for(size_t Index = m_vEntries.size(); Index > 0; --Index)
		{
			auto &pEntry = m_vEntries[Index - 1];
			if(Now - pEntry->m_LastUseTime < MIN_AGE || !Release(*pEntry))
				continue;
			m_vEntries.erase(m_vEntries.begin() + Index - 1);
			return true;
		}
		return false;
	}

	void Touch(TEntry &Entry, float Now)
	{
		Entry.m_LastUseTime = Now;
		const auto It = std::find_if(m_vEntries.begin(), m_vEntries.end(), [&](const auto &pEntry) { return pEntry.get() == &Entry; });
		dbg_assert(It != m_vEntries.end(), "Preview cache entry must be owned before use");
		std::rotate(m_vEntries.begin(), It, It + 1);
	}
	TEntry *Insert(std::unique_ptr<TEntry> pEntry)
	{
		dbg_assert(m_vEntries.size() < CAPACITY, "Preview cache must make room before insertion");
		auto *pResult = pEntry.get();
		m_vEntries.insert(m_vEntries.begin(), std::move(pEntry));
		return pResult;
	}
	template<typename TInitialize>
	TEntry *Create(TInitialize &&Initialize)
	{
		try
		{
			// 初始化只排队本地加载，不创建 GPU 对象；失败仍走原初始化占位。
			auto pEntry = std::make_unique<TEntry>();
			Initialize(*pEntry);
			return Insert(std::move(pEntry));
		}
		catch(const std::bad_alloc &)
		{
			return nullptr;
		}
		catch(const std::length_error &)
		{
			return nullptr;
		}
	}
	void RetryMissing(const char *pMapName)
	{
		auto *pEntry = Find(pMapName);
		if(pEntry != nullptr && pEntry->m_LoadFailed && !pEntry->m_Retiring)
			pEntry->m_RetryAfterTime = 0.0f;
	}
};

// 窗口暂停时可能丢掉一次已录制的离屏绘制。像素失效要立即补画，
// 相机移动时的隔帧复用和提示模糊的临时复用都只能使用同一代已画好的内容。
class CQmMapPreviewPixels
{
	uint64_t m_Revision = 0;
	bool m_RenderPhase = false;

public:
	void Invalidate() { m_Revision = 0; }
	void Publish(uint64_t Revision) { m_Revision = Revision; }
	uint64_t Revision() const { return m_Revision; }
	bool Current(uint64_t Revision) const { return Revision != 0 && Revision == m_Revision; }

	bool NeedsRender(uint64_t Revision, bool ViewChanged, bool DeferForHighFps)
	{
		if(!Revision)
			return false;
		const bool Defer = DeferForHighFps && m_RenderPhase;
		m_RenderPhase = DeferForHighFps && !m_RenderPhase;
		return !Current(Revision) || (ViewChanged && !Defer);
	}
};

// 预览绘制临时借用投影与裁剪；离屏目标只在 Begin 成功后由本作用域结束。
class CQmMapPreviewDrawScope
{
	IGraphics &m_Graphics;
	std::array<float, 4> m_aScreen;
	CUiScopedClipSuspend m_Clips;
	bool m_RenderTargetActive = false;

public:
	explicit CQmMapPreviewDrawScope(CUi &Ui) :
		m_Graphics(*Ui.Graphics()), m_Clips(&Ui)
	{
		m_Graphics.GetScreen(&m_aScreen[0], &m_aScreen[1], &m_aScreen[2], &m_aScreen[3]);
	}
	~CQmMapPreviewDrawScope()
	{
		EndRenderTarget();
		m_Graphics.MapScreen(m_aScreen[0], m_aScreen[1], m_aScreen[2], m_aScreen[3]);
	}
	CQmMapPreviewDrawScope(const CQmMapPreviewDrawScope &) = delete;
	CQmMapPreviewDrawScope &operator=(const CQmMapPreviewDrawScope &) = delete;

	bool BeginRenderTarget(IGraphics::CRenderTargetHandle Target, ColorRGBA ClearColor)
	{
		dbg_assert(!m_RenderTargetActive, "Preview render target already active");
		m_RenderTargetActive = m_Graphics.BeginRenderTarget(Target, ClearColor);
		return m_RenderTargetActive;
	}
	void EndRenderTarget()
	{
		if(m_RenderTargetActive)
		{
			m_Graphics.EndRenderTarget();
			m_RenderTargetActive = false;
		}
	}
};

// 服务器列表与投票页共用的地图预览面板：同一份离屏地图缓存、同一套相机
// 拖拽/滚轮缩放和实体层开关。调用点只决定目标地图、标题右侧说明，以及
// 本地缺图时是否允许自动下载。
//
// 外壳（图标入口、二级面板、标题、关闭、工具行、提示）留在本头文件，
// 便于 qm-ui-popup-tests 直接驱动开关闭环；离屏渲染与缓存由生产侧
// Init() 注入，测试不需要链接整个客户端。
class CQmMapPreviewPanel
{
public:
	struct STarget
	{
		char m_aMapName[MAX_MAP_LENGTH] = {};
		char m_aCaption[192] = {};
		// 缺图时按调用方策略自动下载；Axiom 无公开下载 API，只读本地缓存。
		bool m_AllowDownload = false;
	};

	// 每个入口一份：标题、目标地图与相机状态互不串用；缓存仍由面板共享。
	struct SContext : public SPopupMenuId
	{
		CUi *m_pUi = nullptr;
		CQmMapPreviewPanel *m_pPanel = nullptr;
		STarget m_Target;
		CQmBrowserMapPreviewView m_View;
		bool m_InitialViewSet = false;
		bool m_BeginSelection = false;
		int m_RetryButton = 0;
		float m_LastInputTime = 0.0f;
	};

	using FDrawCanvas = void (*)(void *pRenderState, CGameClient *pGameClient, SContext *pContext, CUIRect Preview, CUi *pUi, bool Active);

	CQmMapPreviewPanel() = default;
	~CQmMapPreviewPanel()
	{
		if(m_pfnDestroyRenderState != nullptr)
			m_pfnDestroyRenderState(m_pRenderState);
	}
	CQmMapPreviewPanel(const CQmMapPreviewPanel &) = delete;
	CQmMapPreviewPanel &operator=(const CQmMapPreviewPanel &) = delete;

	// 生产侧注入离屏渲染与缓存；图形接口存活期间由 CMenus::OnShutdown 释放。
	void Init(CGameClient *pGameClient);
	void Shutdown();

	bool DoIconButton(const IUiContext &Ctx, CButtonContainer *pButton, SContext *pContext, const CUIRect &Rect, const STarget &Target, bool Enabled)
	{
		if(Ctx.m_pUi == nullptr || pButton == nullptr || pContext == nullptr)
			return false;
		if(!ui_widget::IconButton(Ctx, pButton, EQmIcon::EYE, FontIcons::FONT_ICON_EYE, Rect, !Enabled))
			return false;
		if(!Enabled)
			return false;
		Open(Ctx, pContext, Target);
		return true;
	}

	void Open(const IUiContext &Ctx, SContext *pContext, const STarget &Target)
	{
		if(Ctx.m_pUi == nullptr || pContext == nullptr || Target.m_aMapName[0] == '\0')
			return;
		if(Ctx.m_pUi->IsPopupOpen(pContext))
			return;
		if(str_comp(pContext->m_Target.m_aMapName, Target.m_aMapName) != 0)
		{
			pContext->m_View = CQmBrowserMapPreviewView{};
			pContext->m_InitialViewSet = false;
		}
		pContext->m_pUi = Ctx.m_pUi;
		pContext->m_pPanel = this;
		pContext->m_Target = Target;
		pContext->m_BeginSelection = true;
		pContext->m_LastInputTime = 0.0f;

		const SPopupMenuProperties Props = ui_widget::SecondaryPanelProperties();
		const CUIRect PanelRect = ResolveSettingsSecondaryPanelRect(*Ctx.m_pUi->Screen());
		Ctx.m_pUi->DoPopupMenu(pContext, PanelRect.x, PanelRect.y, PanelRect.w, PanelRect.h, pContext, &CQmMapPreviewPanel::PopupThunk, Props);
	}

	CUi::EPopupMenuFunctionResult Popup(void *pContext, CUIRect View, bool Active)
	{
		auto *pCtx = static_cast<SContext *>(pContext);
		if(pCtx == nullptr || pCtx->m_pUi == nullptr || pCtx->m_Target.m_aMapName[0] == '\0')
			return CUi::POPUP_CLOSE_CURRENT;
		CUi *pUi = pCtx->m_pUi;

		IUiContext PanelCtx;
		PanelCtx.m_pUi = pUi;
		PanelCtx.m_pTooltips = pUi->QmTooltips();
		static ui_widget::SSecondaryPanelLabel s_Title;
		static ui_widget::SSecondaryPanelLabel s_Caption;
		static CButtonContainer s_CloseButton;
		static CButtonContainer s_EntityOnlyButton;
		ui_widget::CSecondaryPanel Panel(PanelCtx, View, Active, ui_widget::ResolveSecondaryPanelMetrics(pUi->Screen()->w), {});
		if(Panel.Header(s_Title, s_CloseButton, pCtx->m_Target.m_aMapName, &s_Caption, pCtx->m_Target.m_aCaption))
			return CUi::POPUP_CLOSE_CURRENT;
		CUIRect Preview = Panel.ContentRect();
		const auto Metrics = ui_widget::ResolveSecondaryPanelMetrics(pUi->Screen()->w);
		Preview.HSplitTop(Metrics.m_Spacing, nullptr, &Preview);
		if(Preview.w <= 2.0f || Preview.h <= 2.0f)
			return CUi::POPUP_KEEP_OPEN;
		// Init 的生产回调只在资源准备失败时存在；外壳测试无需链接客户端实现。
		if(m_pfnRetryInit != nullptr)
			m_pfnRetryInit(this);
		if(m_pInitRetryGameClient != nullptr || m_pfnDrawCanvas == nullptr || m_pGameClient == nullptr)
			pUi->DoLabel(&Preview, Localize("Map preview unavailable"), Metrics.m_FontSize, TEXTALIGN_MC);
		else
			m_pfnDrawCanvas(m_pRenderState, m_pGameClient, pCtx, Preview, pUi, Active);

		// 实体层开关不再占一行：悬浮在预览框右上角，静止态无底色无描边。
		const bool EntityOnly = g_Config.m_QmMapPreviewEntityOnly != 0;
		const float Margin = ui_token::map_preview::TOOL_BUTTON_MARGIN;
		const float Side = std::min({ui_token::map_preview::TOOL_BUTTON_SIZE, Preview.w - 2.0f * Margin, Preview.h - 2.0f * Margin});
		if(Side <= 0.0f)
			return CUi::POPUP_KEEP_OPEN;
		const CUIRect EntityButton{Preview.x + Preview.w - Margin - Side, Preview.y + Margin, Side, Side};
		if(DoEntityOnlyButton(pUi, &s_EntityOnlyButton, EntityButton, EntityOnly, Active))
			g_Config.m_QmMapPreviewEntityOnly = EntityOnly ? 0 : 1;
		if(Active && PanelCtx.m_pTooltips != nullptr)
			PanelCtx.m_pTooltips->DoToolTipForRect(&s_EntityOnlyButton, &EntityButton, Localize("Show entities only (hide textures)"));
		return CUi::POPUP_KEEP_OPEN;
	}

private:
	// 预览框内的工具按钮自成一体：不占布局、静止态无底色无描边，
	// 只在悬浮时给一层轻反馈；避免绑定到其它任务正在重构的按钮签名。
	static bool DoEntityOnlyButton(CUi *pUi, CButtonContainer *pButton, const CUIRect &Rect, bool Checked, bool Active)
	{
		if(pUi == nullptr || pButton == nullptr)
			return false;
		const bool Clicked = Active && !pUi->RenderOnly() && pUi->DoButtonLogic(pButton, 0, &Rect, BUTTONFLAG_LEFT) != 0;
		if(pUi->PreLayoutInput() || pUi->DrawingSuppressed())
			return Clicked;
		if(Active && pUi->MouseInside(&Rect))
			DrawRoundedSurface(pUi, Rect, ui_token::color::TINT_CONTROL_HOVER, ColorRGBA(), ui_token::radius::TIGHT);
		const ColorRGBA Tint = Checked ? pUi->QmControlTheme().m_Accent : pUi->QmControlTheme().m_TextTitle;
		const float Side = std::min(ui_token::map_preview::TOOL_BUTTON_ICON_SIZE, std::min(Rect.w, Rect.h));
		const CUIRect IconRect{Rect.x + (Rect.w - Side) * 0.5f, Rect.y + (Rect.h - Side) * 0.5f, Side, Side};
		const CQmIconSemanticColorScope SemanticScope;
		pUi->DrawQmIcon(IconRect, EQmIcon::EYE, FontIcons::FONT_ICON_EYE, Tint);
		return Clicked;
	}

	static CUi::EPopupMenuFunctionResult PopupThunk(void *pUser, CUIRect View, bool Active)
	{
		auto *pCtx = static_cast<SContext *>(pUser);
		return pCtx->m_pPanel->Popup(pUser, View, Active);
	}

	CGameClient *m_pGameClient = nullptr;
	CGameClient *m_pInitRetryGameClient = nullptr;
	void (*m_pfnRetryInit)(CQmMapPreviewPanel *) = nullptr;
	void *m_pRenderState = nullptr;
	void (*m_pfnDestroyRenderState)(void *) noexcept = nullptr;
	FDrawCanvas m_pfnDrawCanvas = nullptr;
};

#endif
