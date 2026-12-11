#ifndef ENGINE_CLIENT_INPUT_TSF_SINK_H
#define ENGINE_CLIENT_INPUT_TSF_SINK_H

#include <base/detect.h>

#if defined(CONF_FAMILY_WINDOWS) && defined(_MSC_VER)
#include <engine/shared/qm_ime_policy.h>

#include <windows.h>
// Windows 接口声明必须先于 TSF 和 WRL 头文件。
#include <msctf.h>
#include <wrl/client.h>

#include <cstdint>
#include <limits>
#include <map>
#include <memory>

struct SQmTsfCandidateRead
{
	enum EDegradation : unsigned
	{
		NO_SELECTION = 1 << 0,
		BUFFERED_PAGE_PROBE = 1 << 1,
		FIXED_PAGE = 1 << 2,
		DERIVED_PAGE = 1 << 3,
	};

	std::optional<SQmImeCandidateList> m_Candidates;
	const char *m_pReason = "none";
	HRESULT m_ReadHr = S_OK;
	HRESULT m_SelectionHr = S_FALSE;
	HRESULT m_PageHr = S_FALSE;
	HRESULT m_CurrentPageHr = S_FALSE;
	UINT m_Count = 0;
	UINT m_PageCount = 0;
	UINT m_ReturnedPages = 0;
	UINT m_CurrentPage = 0;
	UINT m_Selection = std::numeric_limits<UINT>::max();
	UINT m_FailedIndex = std::numeric_limits<UINT>::max();
	unsigned m_Degraded = 0;

	SQmTsfCandidateRead() = default;
	explicit SQmTsfCandidateRead(ITfCandidateListUIElement *pElement);
	std::nullopt_t Fail(const char *pReason, HRESULT Result);
};

SQmTsfCandidateRead QmReadTsfCandidates(ITfCandidateListUIElement *pElement);

class CQmTsfUiElementSink final : public ITfUIElementSink
{
	friend class CQmTsfUiLess;

	enum class EDisplayMode
	{
		PENDING,
		CUSTOM,
		RESTORING_SYSTEM,
		SYSTEM,
	};
	struct SElement
	{
		Microsoft::WRL::ComPtr<ITfCandidateListUIElement> m_pCandidates;
		uint64_t m_BeginRevision;
		uint64_t m_Revision;
		EDisplayMode m_DisplayMode = EDisplayMode::PENDING;
	};
	LONG m_RefCount = 1;
	Microsoft::WRL::ComPtr<ITfUIElementMgr> m_pManager;
	CQmImeCandidateState *m_pCandidates = nullptr;
	const int *m_pLogLevel;
	using TElements = std::map<DWORD, SElement>;
	std::unique_ptr<TElements> m_pElements;
	uint64_t m_Session = 0;
	uint64_t m_NextRevision = 0;

	SElement *FindElement(DWORD ElementId);
	void CancelBegin(DWORD ElementId);
	bool DebugLoggingEnabled() const { return m_pLogLevel != nullptr && *m_pLogLevel >= 1; }
	void LogBegin(DWORD ElementId, bool IsCandidateList, BOOL Show, const char *pStatus, unsigned Degraded = 0, ITfUIElement *pUnknownElement = nullptr) const;

public:
	explicit CQmTsfUiElementSink(ITfUIElementMgr *pManager, const int *pLogLevel = nullptr) noexcept;
	void Enable(CQmImeCandidateState &Candidates);
	void Disable();
	void Shutdown();

	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID Riid, void **ppObject) override;
	ULONG STDMETHODCALLTYPE AddRef() override;
	ULONG STDMETHODCALLTYPE Release() override;
	HRESULT STDMETHODCALLTYPE BeginUIElement(DWORD ElementId, BOOL *pShow) override;
	HRESULT STDMETHODCALLTYPE UpdateUIElement(DWORD ElementId) override;
	HRESULT STDMETHODCALLTYPE EndUIElement(DWORD ElementId) override;
};
#endif

#endif
