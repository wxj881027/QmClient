#include "input_tsf.h"

#include "input_tsf_sink.h"

#include <base/log.h>
#include <base/system.h>
#include <base/windows.h>

#include <engine/shared/qm_ime_policy.h>

#if defined(CONF_FAMILY_WINDOWS) && defined(_MSC_VER)
#include <algorithm>
#include <limits>
#include <memory>
#include <new>
#include <stdexcept>
#include <utility>

using Microsoft::WRL::ComPtr;

namespace
{
	const GUID s_ClsidTfThreadMgr = {0x529A9E6B, 0x6587, 0x4F23, {0xAB, 0x9E, 0x9C, 0x7D, 0x68, 0x3E, 0x3C, 0x50}};

	struct STsfCandidatePage
	{
		UINT m_Start;
		UINT m_Size;
		UINT m_Index;
		UINT m_Count;
	};

	std::optional<STsfCandidatePage> ReadTsfCandidatePage(ITfCandidateListUIElement *pElement, SQmTsfCandidateRead &Read, bool HasSelection)
	{
		constexpr UINT STACK_PAGE_CAPACITY = 64;
		// 无页表时每个窗口的上限与 FIXED_CANDIDATE_VIEWPORT_SIZE 对齐。
		constexpr UINT FIXED_PAGE_SIZE = 16;
		UINT aStackPages[STACK_PAGE_CAPACITY]{};
		std::unique_ptr<UINT[]> pHeapPages;
		UINT *pPages = aStackPages;

		// S_FALSE 也可能返回完整页表；以返回数量和边界判断数据是否完整。
		Read.m_PageHr = pElement->GetPageIndex(nullptr, 0, &Read.m_PageCount);
		if(Read.m_PageHr == E_POINTER || Read.m_PageHr == E_INVALIDARG)
		{
			Read.m_Degraded |= SQmTsfCandidateRead::BUFFERED_PAGE_PROBE;
			Read.m_PageCount = 0;
			Read.m_PageHr = pElement->GetPageIndex(aStackPages, STACK_PAGE_CAPACITY, &Read.m_PageCount);
			Read.m_ReturnedPages = Read.m_PageCount;
		}
		if(Read.m_PageCount > Read.m_Count + 1)
			return Read.Fail("invalid_page_count", E_INVALIDARG);
		if((SUCCEEDED(Read.m_PageHr) && Read.m_PageCount > 0 && Read.m_ReturnedPages == 0) ||
			Read.m_ReturnedPages > STACK_PAGE_CAPACITY)
		{
			if(Read.m_PageCount > STACK_PAGE_CAPACITY)
			{
				pHeapPages = std::make_unique<UINT[]>(Read.m_PageCount);
				pPages = pHeapPages.get();
			}
			Read.m_ReturnedPages = 0;
			Read.m_PageHr = pElement->GetPageIndex(pPages, Read.m_PageCount, &Read.m_ReturnedPages);
			if(Read.m_ReturnedPages > Read.m_PageCount)
				return Read.Fail("invalid_returned_pages", E_INVALIDARG);
		}
		if(FAILED(Read.m_PageHr) || Read.m_ReturnedPages == 0)
		{
			Read.m_Degraded |= SQmTsfCandidateRead::FIXED_PAGE;
			const UINT Page = HasSelection ? Read.m_Selection / FIXED_PAGE_SIZE : 0;
			const UINT Start = Page * FIXED_PAGE_SIZE;
			return STsfCandidatePage{Start, std::min(FIXED_PAGE_SIZE, Read.m_Count - Start), Page, 1 + (Read.m_Count - 1) / FIXED_PAGE_SIZE};
		}

		if(pPages[0] != 0)
			return Read.Fail("invalid_page_start", E_INVALIDARG);
		UINT PageCount = Read.m_ReturnedPages;
		for(UINT i = 1; i < PageCount; ++i)
		{
			if(pPages[i] > Read.m_Count || pPages[i] <= pPages[i - 1])
				return Read.Fail("invalid_page_start", E_INVALIDARG);
		}
		// 有些 TIP 在整页末尾附带 Count 哨兵，不把它当成实际候选页。
		if(pPages[PageCount - 1] == Read.m_Count)
			--PageCount;
		Read.m_CurrentPageHr = pElement->GetCurrentPage(&Read.m_CurrentPage);
		UINT CurrentPage = Read.m_CurrentPage;
		if(FAILED(Read.m_CurrentPageHr))
		{
			Read.m_Degraded |= SQmTsfCandidateRead::DERIVED_PAGE;
			CurrentPage = HasSelection ? (UINT)(std::upper_bound(pPages, pPages + PageCount, Read.m_Selection) - pPages - 1) : 0;
		}
		if(CurrentPage >= PageCount)
			return Read.Fail("invalid_current_page", E_INVALIDARG);
		const UINT Start = pPages[CurrentPage];
		const UINT End = CurrentPage + 1 < PageCount ? pPages[CurrentPage + 1] : Read.m_Count;
		return STsfCandidatePage{Start, End - Start, CurrentPage, PageCount};
	}

	void FormatTsfRead(char *pBuffer, int Size, const SQmTsfCandidateRead &Read)
	{
		str_format(pBuffer, Size,
			"reason=%s read_hr=0x%08lx count=%u page_count=%u returned_pages=%u current_page=%u selection=%u sel_hr=0x%08lx page_hr=0x%08lx cur_page_hr=0x%08lx failed_index=%u degraded=0x%x",
			Read.m_pReason, (unsigned long)Read.m_ReadHr, Read.m_Count, Read.m_PageCount, Read.m_ReturnedPages,
			Read.m_CurrentPage, Read.m_Selection, (unsigned long)Read.m_SelectionHr, (unsigned long)Read.m_PageHr,
			(unsigned long)Read.m_CurrentPageHr, Read.m_FailedIndex, Read.m_Degraded);
	}

	void LogTsfBeginFallback(DWORD ElementId, const SQmTsfCandidateRead &Read)
	{
		char aRead[320];
		FormatTsfRead(aRead, sizeof(aRead), Read);
		dbg_msg("input/ime", "event=tsf_begin_fallback element=%lu %s", (unsigned long)ElementId, aRead);
	}
}

std::nullopt_t SQmTsfCandidateRead::Fail(const char *pReason, HRESULT Result)
{
	m_pReason = pReason;
	m_ReadHr = Result;
	m_Candidates.reset();
	return std::nullopt;
}

SQmTsfCandidateRead::SQmTsfCandidateRead(ITfCandidateListUIElement *pElement)
{
	try
	{
		const HRESULT CountHr = pElement->GetCount(&m_Count);
		if(FAILED(CountHr) || m_Count > std::numeric_limits<int>::max())
		{
			Fail("get_count", FAILED(CountHr) ? CountHr : E_INVALIDARG);
			return;
		}
		if(m_Count == 0)
		{
			m_Candidates.emplace();
			return;
		}

		m_SelectionHr = pElement->GetSelection(&m_Selection);
		// S_FALSE 表示没有选中项，此时 Selection 的值没有意义。
		const bool HasSelection = m_SelectionHr == S_OK && m_Selection < m_Count;
		if(FAILED(m_SelectionHr) || (m_SelectionHr == S_OK && !HasSelection))
			m_Degraded |= NO_SELECTION;
		const auto Page = ReadTsfCandidatePage(pElement, *this, HasSelection);
		if(!Page)
			return;

		auto &List = m_Candidates.emplace();
		List.m_TotalCount = (int)m_Count;
		List.m_PageStart = (int)Page->m_Start;
		List.m_PageSize = (int)Page->m_Size;
		List.m_PageIndex = (int)Page->m_Index;
		List.m_PageCount = (int)Page->m_Count;
		const UINT End = Page->m_Start + Page->m_Size;
		if(HasSelection && m_Selection >= Page->m_Start && m_Selection < End)
			List.m_SelectedIndex = (int)(m_Selection - Page->m_Start);
		List.m_vCandidates.reserve(Page->m_Size);
		for(UINT i = Page->m_Start; i < End; ++i)
		{
			m_FailedIndex = i;
			BSTR pText = nullptr;
			const HRESULT Result = pElement->GetString(i, &pText);
			const std::unique_ptr<wchar_t, decltype(&SysFreeString)> Text(pText, SysFreeString);
			if(FAILED(Result) || pText == nullptr)
			{
				Fail("get_string", FAILED(Result) ? Result : E_POINTER);
				return;
			}
			// 原位创建字符串，避免 MSVC Debug 在 noexcept 移动时分配代理。
			auto &Candidate = List.m_vCandidates.emplace_back("", 0);
			if(!windows_wide_to_utf8_bounded(pText, pText + SysStringLen(pText) + 1, Candidate))
			{
				Fail("invalid_string", E_INVALIDARG);
				return;
			}
		}
		m_FailedIndex = std::numeric_limits<UINT>::max();
	}
	catch(const std::bad_alloc &)
	{
		Fail("out_of_memory", E_OUTOFMEMORY);
	}
	catch(const std::length_error &)
	{
		Fail("length_error", E_INVALIDARG);
	}
}

SQmTsfCandidateRead QmReadTsfCandidates(ITfCandidateListUIElement *pElement)
{
	return SQmTsfCandidateRead(pElement);
}

CQmTsfUiElementSink::CQmTsfUiElementSink(ITfUIElementMgr *pManager, const int *pLogLevel) noexcept :
	m_pManager(pManager),
	m_pLogLevel(pLogLevel)
{
}

void CQmTsfUiElementSink::LogBegin(DWORD ElementId, bool IsCandidateList, BOOL Show, const char *pStatus, unsigned Degraded, ITfUIElement *pUnknownElement) const
{
	if(!DebugLoggingEnabled())
		return;
	GUID Guid{};
	constexpr int GUID_LENGTH = 39;
	wchar_t aGuid[GUID_LENGTH];
	const HRESULT GuidHr = pUnknownElement != nullptr ? pUnknownElement->GetGUID(&Guid) : S_FALSE;
	const bool HasGuid = GuidHr == S_OK && StringFromGUID2(Guid, aGuid, GUID_LENGTH) != 0;
	log_debug("input/ime", "event=tsf_begin_element element=%lu is_candidate_list=%d guid=%ls guid_hr=0x%08lx show=%d initial_status=%s degraded=0x%x",
		(unsigned long)ElementId, IsCandidateList, HasGuid ? aGuid : L"-", (unsigned long)GuidHr, Show != FALSE, pStatus, Degraded);
}

CQmTsfUiElementSink::SElement *CQmTsfUiElementSink::FindElement(DWORD ElementId)
{
	if(!m_pElements)
		return nullptr;
	const auto It = m_pElements->find(ElementId);
	return It == m_pElements->end() ? nullptr : &It->second;
}

void CQmTsfUiElementSink::CancelBegin(DWORD ElementId)
{
	if(!m_pElements)
		return;
	// 先移除登记，再释放 COM 引用，以免释放时重入并复用同一个 ID。
	const auto Element = m_pElements->extract(ElementId);
	if(!Element.empty())
		m_pCandidates->CancelTsfCandidates(ElementId);
	if(m_pElements->empty())
		m_pElements.reset();
}

void CQmTsfUiElementSink::Enable(CQmImeCandidateState &Candidates)
{
	if(m_pManager == nullptr || m_pCandidates == &Candidates)
		return;
	Disable();
	m_pCandidates = &Candidates;
}

void CQmTsfUiElementSink::Disable()
{
	// Show 可能同步重入回调，先让旧会话的所有读取失效。
	++m_Session;
	if(auto *pCandidates = std::exchange(m_pCandidates, nullptr))
		pCandidates->ResetTsfCandidates();
	// 移走所有权不分配 map 哨兵，Show 重入时新会话有自己的元素表。
	auto pElements = std::move(m_pElements);
	if(!pElements)
		return;
	for(auto &Entry : *pElements)
	{
		if(Entry.second.m_DisplayMode == EDisplayMode::CUSTOM)
		{
			const HRESULT Result = Entry.second.m_pCandidates->Show(TRUE);
			if(FAILED(Result))
				dbg_msg("input/ime", "event=tsf_candidate_restore_failed element=%lu hr=0x%08lx", (unsigned long)Entry.first, (unsigned long)Result);
		}
	}
}

void CQmTsfUiElementSink::Shutdown()
{
	// 注销失败时 TSF 仍可能持有 sink，断开反向引用以免形成 COM 引用环。
	const auto pManager = std::move(m_pManager);
	Disable();
}

HRESULT STDMETHODCALLTYPE CQmTsfUiElementSink::QueryInterface(REFIID Riid, void **ppObject)
{
	if(ppObject == nullptr)
		return E_POINTER;
	*ppObject = nullptr;
	if(!IsEqualIID(Riid, __uuidof(IUnknown)) && !IsEqualIID(Riid, __uuidof(ITfUIElementSink)))
		return E_NOINTERFACE;
	*ppObject = static_cast<ITfUIElementSink *>(this);
	AddRef();
	return S_OK;
}

ULONG STDMETHODCALLTYPE CQmTsfUiElementSink::AddRef()
{
	return InterlockedIncrement(&m_RefCount);
}

ULONG STDMETHODCALLTYPE CQmTsfUiElementSink::Release()
{
	const ULONG RefCount = InterlockedDecrement(&m_RefCount);
	if(RefCount == 0)
		delete this;
	return RefCount;
}

HRESULT STDMETHODCALLTYPE CQmTsfUiElementSink::BeginUIElement(DWORD ElementId, BOOL *pShow)
{
	if(pShow == nullptr)
		return E_POINTER;
	*pShow = TRUE;
	if(m_pCandidates == nullptr)
	{
		LogBegin(ElementId, false, *pShow, "inactive");
		return S_OK;
	}
	const auto ReportExisting = [&] {
		const auto *pEntry = FindElement(ElementId);
		if(pEntry == nullptr)
			return false;
		*pShow = pEntry->m_DisplayMode == EDisplayMode::CUSTOM ? FALSE : TRUE;
		LogBegin(ElementId, true, *pShow, "duplicate");
		return true;
	};
	if(ReportExisting())
		return S_OK;

	const uint64_t Session = m_Session;
	const auto pManager = m_pManager;
	ComPtr<ITfUIElement> pElement;
	ComPtr<ITfCandidateListUIElement> pCandidates;
	const HRESULT LookupHr = pManager->GetUIElement(ElementId, &pElement);
	const bool ElementAvailable = SUCCEEDED(LookupHr) && pElement != nullptr;
	const bool IsCandidateList = ElementAvailable && m_Session == Session && SUCCEEDED(pElement.As(&pCandidates)) && pCandidates != nullptr;
	if(m_Session != Session || m_pCandidates == nullptr)
	{
		LogBegin(ElementId, IsCandidateList, *pShow, "interrupted");
		return S_OK;
	}
	if(ReportExisting())
		return S_OK;
	if(!IsCandidateList)
	{
		LogBegin(ElementId, false, *pShow, ElementAvailable ? "non_candidate" : "element_unavailable", 0, ElementAvailable ? pElement.Get() : nullptr);
		return S_OK;
	}

	const uint64_t Revision = ++m_NextRevision;
	try
	{
		if(!m_pElements)
			m_pElements = std::make_unique<TElements>();
		m_pElements->try_emplace(ElementId, SElement{pCandidates, Revision, Revision});
		m_pCandidates->BeginTsfCandidates(ElementId);
	}
	catch(...)
	{
		CancelBegin(ElementId);
		SQmTsfCandidateRead Read;
		Read.Fail("register_element", E_OUTOFMEMORY);
		LogTsfBeginFallback(ElementId, Read);
		LogBegin(ElementId, true, *pShow, "fallback");
		return S_OK;
	}

	auto Read = QmReadTsfCandidates(pCandidates.Get());
	auto *pEntry = FindElement(ElementId);
	if(m_Session != Session || m_pCandidates == nullptr || pEntry == nullptr || pEntry->m_BeginRevision != Revision)
	{
		LogBegin(ElementId, true, *pShow, "interrupted", Read.m_Degraded);
		return S_OK;
	}
	const char *pStatus = "superseded";
	if(pEntry->m_Revision == Revision)
	{
		if(!Read.m_Candidates)
		{
			CancelBegin(ElementId);
			LogTsfBeginFallback(ElementId, Read);
			LogBegin(ElementId, true, *pShow, "fallback", Read.m_Degraded);
			return S_OK;
		}
		pStatus = Read.m_Count == 0 ? "empty" : "ok";
		if(Read.m_Count > 0)
			m_pCandidates->UpdateTsfCandidates(ElementId, std::move(Read.m_Candidates));
	}
	// 同步 Update 可能已发布更新的快照，或在失败时取消登记。
	pEntry->m_DisplayMode = EDisplayMode::CUSTOM;
	*pShow = FALSE;
	LogBegin(ElementId, true, *pShow, pStatus, Read.m_Degraded);
	return S_OK;
}

HRESULT STDMETHODCALLTYPE CQmTsfUiElementSink::UpdateUIElement(DWORD ElementId)
{
	auto *pEntry = FindElement(ElementId);
	if(m_pCandidates == nullptr || pEntry == nullptr || pEntry->m_DisplayMode == EDisplayMode::RESTORING_SYSTEM || pEntry->m_DisplayMode == EDisplayMode::SYSTEM)
	{
		if(DebugLoggingEnabled())
			log_debug("input/ime", "event=tsf_update_ignored element=%lu reason=%s", (unsigned long)ElementId,
				m_pCandidates == nullptr ? "inactive" : (pEntry == nullptr ? "untracked" : "system_ui"));
		return S_OK;
	}
	const uint64_t Session = m_Session;
	const uint64_t Revision = ++m_NextRevision;
	pEntry->m_Revision = Revision;
	const auto pElement = pEntry->m_pCandidates;
	auto Read = QmReadTsfCandidates(pElement.Get());
	// COM 可关闭并重开输入框、复用元素 ID，或嵌套发布更新的快照。
	pEntry = FindElement(ElementId);
	if(m_pCandidates == nullptr || m_Session != Session || pEntry == nullptr || pEntry->m_Revision != Revision)
	{
		if(DebugLoggingEnabled())
			log_debug("input/ime", "event=tsf_update_ignored element=%lu reason=interrupted", (unsigned long)ElementId);
		return S_OK;
	}
	if(Read.m_Candidates)
	{
		const auto &Snapshot = *Read.m_Candidates;
		const size_t ResultCount = Snapshot.m_vCandidates.size();
		const int PageIndex = Snapshot.m_PageIndex;
		const int SelectedIndex = Snapshot.m_SelectedIndex;
		m_pCandidates->UpdateTsfCandidates(ElementId, std::move(Read.m_Candidates));
		if(DebugLoggingEnabled())
		{
			char aRead[320];
			FormatTsfRead(aRead, sizeof(aRead), Read);
			log_debug("input/ime", "event=tsf_candidate_update element=%lu result_count=%zu page_index=%d selected_index=%d %s",
				(unsigned long)ElementId, ResultCount, PageIndex, SelectedIndex, aRead);
		}
		return S_OK;
	}
	if(pEntry->m_DisplayMode == EDisplayMode::PENDING)
	{
		CancelBegin(ElementId);
		LogTsfBeginFallback(ElementId, Read);
		return S_OK;
	}
	// 恢复窗口时避免重入更新再次显示自绘候选，失败后允许下一次更新重试。
	pEntry->m_DisplayMode = EDisplayMode::RESTORING_SYSTEM;
	m_pCandidates->UpdateTsfCandidates(ElementId, std::nullopt);
	const HRESULT ShowHr = pElement->Show(TRUE);
	BOOL IsShownAfter = FALSE;
	const HRESULT IsShownHr = pElement->IsShown(&IsShownAfter);
	pEntry = FindElement(ElementId);
	if(m_pCandidates != nullptr && m_Session == Session && pEntry != nullptr && pEntry->m_Revision == Revision)
		pEntry->m_DisplayMode = SUCCEEDED(ShowHr) ? EDisplayMode::SYSTEM : EDisplayMode::CUSTOM;
	char aRead[320];
	FormatTsfRead(aRead, sizeof(aRead), Read);
	dbg_msg("input/ime", "event=tsf_candidate_fallback element=%lu show_hr=0x%08lx is_shown_hr=0x%08lx is_shown=%d %s",
		(unsigned long)ElementId, (unsigned long)ShowHr, (unsigned long)IsShownHr, SUCCEEDED(IsShownHr) ? (int)(IsShownAfter != FALSE) : -1, aRead);
	return S_OK;
}

HRESULT STDMETHODCALLTYPE CQmTsfUiElementSink::EndUIElement(DWORD ElementId)
{
	// 延后释放 COM 引用，避免析构重入时把同 ID 的新候选一并清除。
	const auto Element = m_pElements ? m_pElements->extract(ElementId) : TElements::node_type{};
	if(m_pCandidates != nullptr && !Element.empty())
		m_pCandidates->EndTsfCandidates(ElementId);
	if(DebugLoggingEnabled())
		log_debug("input/ime", "event=tsf_end_element element=%lu tracked=%d remaining=%zu",
			(unsigned long)ElementId, !Element.empty(), m_pCandidates != nullptr ? m_pCandidates->TsfElementCount() : 0);
	return S_OK;
}

CQmTsfUiLess::~CQmTsfUiLess()
{
	Deactivate();
}

bool CQmTsfUiLess::Activate(CQmImeCandidateState &Candidates, const int *pLogLevel)
{
	if(IsActive())
		return true;
	// 激活后只做 COM 接口查询和所有权转移；本地内存不足时直接沿用备用输入。
	ComPtr<CQmTsfUiElementSink> pSink;
	pSink.Attach(new(std::nothrow) CQmTsfUiElementSink(nullptr, pLogLevel));
	if(!pSink)
		return false;
	ComPtr<ITfThreadMgrEx> pThreadMgr;
	HRESULT Result = CoCreateInstance(s_ClsidTfThreadMgr, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pThreadMgr));
	if(FAILED(Result))
	{
		dbg_msg("input/ime", "event=tsf_uiless_failed step=create hr=0x%08lx", (unsigned long)Result);
		return false;
	}
	TfClientId ClientId = TF_CLIENTID_NULL;
	Result = pThreadMgr->ActivateEx(&ClientId, TF_TMAE_UIELEMENTENABLEDONLY);
	if(FAILED(Result))
	{
		dbg_msg("input/ime", "event=tsf_uiless_failed step=activate hr=0x%08lx", (unsigned long)Result);
		return false;
	}
	Result = pThreadMgr.As(&pSink->m_pManager);
	if(FAILED(Result))
	{
		pThreadMgr->Deactivate();
		dbg_msg("input/ime", "event=tsf_uiless_failed step=ui_manager hr=0x%08lx", (unsigned long)Result);
		return false;
	}
	m_pSink = pSink.Detach();
	m_pThreadMgr = pThreadMgr.Detach();
	m_pCandidates = &Candidates;
	dbg_msg("input/ime", "event=tsf_uiless_enabled");
	return true;
}

void CQmTsfUiLess::SetTextInputActive(bool Active)
{
	if(!IsActive())
		return;
	if(!Active)
		m_pSink->Disable();
	else
		m_pSink->Enable(*m_pCandidates);
	if(Active == (m_SinkCookie != TF_INVALID_COOKIE))
		return;
	ComPtr<ITfSource> pSource;
	HRESULT Result = m_pThreadMgr->QueryInterface(IID_PPV_ARGS(&pSource));
	if(SUCCEEDED(Result))
	{
		if(Active)
			Result = pSource->AdviseSink(__uuidof(ITfUIElementSink), m_pSink, &m_SinkCookie);
		else
		{
			Result = pSource->UnadviseSink(m_SinkCookie);
			if(SUCCEEDED(Result))
				m_SinkCookie = TF_INVALID_COOKIE;
		}
	}
	if(FAILED(Result))
	{
		m_pSink->Disable();
		dbg_msg("input/ime", "event=tsf_uiless_failed step=%s hr=0x%08lx", Active ? "advise" : "unadvise", (unsigned long)Result);
	}
	if(m_pSink != nullptr && m_pSink->DebugLoggingEnabled())
		log_debug("input/ime", "event=tsf_sink_state text_input=%d advised=%d hr=0x%08lx", Active, m_SinkCookie != TF_INVALID_COOKIE, (unsigned long)Result);
}

void CQmTsfUiLess::Deactivate()
{
	if(!IsActive())
		return;
	SetTextInputActive(false);
	m_pSink->Shutdown();
	m_pThreadMgr->Deactivate();
	m_pSink->Release();
	m_pThreadMgr->Release();
	m_pThreadMgr = nullptr;
	m_pSink = nullptr;
	m_pCandidates = nullptr;
	m_SinkCookie = TF_INVALID_COOKIE;
}

#elif defined(CONF_FAMILY_WINDOWS)

CQmTsfUiLess::~CQmTsfUiLess() = default;
bool CQmTsfUiLess::Activate(CQmImeCandidateState &, const int *) { return false; }
void CQmTsfUiLess::SetTextInputActive(bool) {}
void CQmTsfUiLess::Deactivate() {}

#endif
