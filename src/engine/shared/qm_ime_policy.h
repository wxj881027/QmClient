// 请抬头享受阳光｜日子很好 我很我---------致咩子
#ifndef ENGINE_SHARED_QM_IME_POLICY_H
#define ENGINE_SHARED_QM_IME_POLICY_H

#include <base/detect.h>

#include <engine/keys.h>

#include <cstddef>
#include <cstdint>
#include <list>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

inline bool QmImeShouldUseSystemCandidateUi(bool NativeUi = false)
{
#if defined(CONF_FAMILY_WINDOWS)
	return NativeUi;
#else
	(void)NativeUi;
	return true;
#endif
}

inline bool QmImeShouldRenderCustomCandidateUi(bool NativeUi = false)
{
	if(QmImeShouldUseSystemCandidateUi(NativeUi))
		return false;
	return true;
}

inline bool QmImeNotifyFlagsIncludeCandidateList(unsigned CandidateListFlags, unsigned CandidateListIndex)
{
	if(CandidateListIndex >= 32)
		return false;
	if(CandidateListFlags == 0)
		return CandidateListIndex == 0;
	return (CandidateListFlags & (1u << CandidateListIndex)) != 0;
}

inline unsigned QmImeCandidatePageSizeOrCount(unsigned PageSize, unsigned CandidateCount)
{
	return PageSize > 0 ? PageSize : CandidateCount;
}

inline size_t QmImeCandidateOffsetCapacity(size_t BufferSize, size_t OffsetTableStart)
{
	if(BufferSize < OffsetTableStart)
		return 0;
	return (BufferSize - OffsetTableStart) / sizeof(uint32_t);
}

inline std::optional<size_t> QmImeBoundedUtf16Length(const unsigned char *pBuffer, size_t BufferSize, size_t Offset)
{
	constexpr size_t CodeUnitSize = sizeof(uint16_t);
	if(pBuffer == nullptr || Offset % CodeUnitSize != 0 || Offset > BufferSize || BufferSize - Offset < CodeUnitSize)
		return {};

	for(size_t Position = Offset; BufferSize - Position >= CodeUnitSize; Position += CodeUnitSize)
	{
		if(pBuffer[Position] == 0 && pBuffer[Position + 1] == 0)
			return (Position - Offset) / CodeUnitSize;
	}
	return {};
}

// 弹窗可见性以候选列表为准：组合串可能被 IME 短暂清空，不能单独作为隐藏条件
inline bool QmImePopupShouldBeVisible(int CandidateCount)
{
	return CandidateCount > 0;
}

// 部分 IME 在翻页或选词时短暂清空组合串，仍有效的候选也属于组合输入。
inline bool QmImeCompositionIsActive(bool HasCompositionText, int CandidateCount)
{
	return HasCompositionText || CandidateCount > 0;
}

// 组合输入期间键盘由 IME 处理，鼠标仍须能切换输入框、清除组合或操作页面。
inline bool QmImeShouldSuppressPress(int Key, bool CompositionActive)
{
	return CompositionActive && !(Key >= KEY_MOUSE_1 && Key <= KEY_MOUSE_WHEEL_RIGHT);
}

enum class EQmImeCandidateReloadAction
{
	KEEP_PREVIOUS = 0,
	REPLACE,
	CLEAR,
};

// CHANGECANDIDATE 读列表失败时保留上一帧，避免弹窗隐现闪烁。
// SuppressStaleReload：TEXTINPUT 提交后忽略未伴随 OPENCANDIDATE 的过期刷新。
inline EQmImeCandidateReloadAction QmImeResolveCandidateReloadAction(bool LoadSucceeded, bool IsOpenNotify, bool SuppressStaleReload = false)
{
	if(IsOpenNotify)
		return LoadSucceeded ? EQmImeCandidateReloadAction::REPLACE : EQmImeCandidateReloadAction::CLEAR;
	if(SuppressStaleReload)
		return EQmImeCandidateReloadAction::KEEP_PREVIOUS;
	return LoadSucceeded ? EQmImeCandidateReloadAction::REPLACE : EQmImeCandidateReloadAction::KEEP_PREVIOUS;
}

// 提交后是否抑制过期 CHANGECANDIDATE（新的组合串或打开通知解除）。
inline bool QmImeShouldSuppressStaleCandidateReload(bool SuppressFlag, bool IsOpenNotify)
{
	if(IsOpenNotify)
		return false;
	return SuppressFlag;
}

// IMM 快照保留分页；SDL 快照在原生通知缺失或列表尚未就绪时补齐当前页。
struct SQmImeCandidateList
{
	// MSVC Debug 会分配迭代器代理，使用可报告分配失败的带长度构造函数。
	std::vector<std::string> m_vCandidates = std::vector<std::string>(0);
	int m_SelectedIndex = -1;
	int m_PageStart = 0;
	int m_PageSize = 0;
	int m_TotalCount = 0;
	// TSF 可提供不等长分页；默认值表示从 IMM 页起点和页大小推导。
	int m_PageIndex = -1;
	int m_PageCount = 0;

	void Clear() noexcept
	{
		m_vCandidates.clear();
		m_SelectedIndex = -1;
		m_PageStart = 0;
		m_PageSize = 0;
		m_TotalCount = 0;
		m_PageIndex = -1;
		m_PageCount = 0;
	}
};

class CQmImeCandidateState
{
public:
	const SQmImeCandidateList &Candidates() const { return HasTsfCandidates() ? m_TsfElements.back().m_Candidates : m_Candidates; }
	bool HasTsfCandidates() const { return !m_TsfElements.empty(); }
	uint64_t TsfRevision() const { return m_TsfRevision; }
	size_t TsfElementCount() const { return m_TsfElements.size(); }
	bool AcceptsSdlCandidates() const { return !HasTsfCandidates() && !m_SuppressStaleReload; }
	void ResumeComposition() { m_SuppressStaleReload = false; }

	void BeginTsfCandidates(uint32_t ElementId)
	{
		for(const auto &Element : m_TsfElements)
		{
			if(Element.m_Id == ElementId)
				return;
		}
		// Begin 时内容可能尚未就绪，空快照也必须阻止旧 IMM 候选重新出现。
		m_TsfElements.emplace_back(ElementId);
		++m_TsfRevision;
	}

	void UpdateTsfCandidates(uint32_t ElementId, std::optional<SQmImeCandidateList> &&Candidates)
	{
		for(auto &Element : m_TsfElements)
		{
			if(Element.m_Id != ElementId)
				continue;
			// 回退系统窗口后保留元素所有权，直到 End，避免再次显示自绘候选。
			if(Candidates.has_value())
				Element.m_Candidates = std::move(*Candidates);
			else
				Element.m_Candidates.Clear();
			++m_TsfRevision;
			return;
		}
	}

	bool CancelTsfCandidates(uint32_t ElementId)
	{
		for(auto It = m_TsfElements.begin(); It != m_TsfElements.end(); ++It)
		{
			if(It->m_Id != ElementId)
				continue;
			m_TsfElements.erase(It);
			++m_TsfRevision;
			return true;
		}
		return false;
	}

	void EndTsfCandidates(uint32_t ElementId)
	{
		if(CancelTsfCandidates(ElementId) && !HasTsfCandidates())
			EndComposition();
	}

	void ResetTsfCandidates()
	{
		m_TsfElements.clear();
		EndComposition();
	}

	void Clear()
	{
		// SDL 队列中的旧提交/关闭通知不能清掉已同步到达的新 TSF 快照。
		m_Candidates.Clear();
	}

	void EndComposition(std::optional<uint64_t> BackspaceRevision = std::nullopt)
	{
		// TSF 回调同步更新，退格消息排队处理。只隐藏按键当时的旧快照，保留元素接管权。
		if(BackspaceRevision == m_TsfRevision && HasTsfCandidates())
			m_TsfElements.back().m_Candidates.Clear();
		Clear();
		m_SuppressStaleReload = true;
	}

	void UpdateFromNative(std::optional<SQmImeCandidateList> List, bool IsOpenNotify, bool HasActiveComposition = false)
	{
		if(HasTsfCandidates())
			return;
		// 提交后可能漏收下一轮打开/编辑通知；仅由当前 IMM 组合串确认恢复。
		if(HasActiveComposition)
			ResumeComposition();
		const bool Suppress = QmImeShouldSuppressStaleCandidateReload(m_SuppressStaleReload, IsOpenNotify);
		if(IsOpenNotify)
			ResumeComposition();
		switch(QmImeResolveCandidateReloadAction(List.has_value(), IsOpenNotify, Suppress))
		{
		case EQmImeCandidateReloadAction::REPLACE:
			// REPLACE 只会在 List 有值时返回；这里再守一次，避免静态分析把它当成未检查访问。
			if(List.has_value())
				m_Candidates = std::move(*List);
			else
				Clear();
			break;
		case EQmImeCandidateReloadAction::CLEAR:
			Clear();
			break;
		case EQmImeCandidateReloadAction::KEEP_PREVIOUS:
			break;
		}
	}

	void UpdateFromSdl(const char *const *ppCandidates, int Count, int SelectedIndex, bool WindowsNumberedCandidates, std::optional<SQmImeCandidateList> NativeCandidates = std::nullopt, bool HasActiveComposition = false) noexcept
	{
		UpdateFromSdl(ppCandidates, Count, SelectedIndex, WindowsNumberedCandidates, std::move(NativeCandidates), [](const char *pText) { return std::string(pText); }, HasActiveComposition);
	}

	template<typename TCopy>
		requires std::is_invocable_v<TCopy &, const char *>
	void UpdateFromSdl(const char *const *ppCandidates, int Count, int SelectedIndex, bool WindowsNumberedCandidates, std::optional<SQmImeCandidateList> NativeCandidates, TCopy &&Copy, bool HasActiveComposition = false) noexcept
	{
		if(HasTsfCandidates())
			return;
		if(Count <= 0 || ppCandidates == nullptr)
		{
			Clear();
			return;
		}
		if(HasActiveComposition)
			ResumeComposition();
		if(!AcceptsSdlCandidates())
			return;

		if(NativeCandidates.has_value() && !NativeCandidates->m_vCandidates.empty())
		{
			m_Candidates = std::move(*NativeCandidates);
			return;
		}

		try
		{
			SQmImeCandidateList LoadedCandidates;
			LoadedCandidates.m_vCandidates.reserve(Count);
			for(int i = 0; i < Count; ++i)
			{
				const char *pCandidate = ppCandidates[i] != nullptr ? ppCandidates[i] : "";
				// SDL 的 Windows 后端已加上一位数字和空格，候选窗会自行绘制序号。
				if(WindowsNumberedCandidates && pCandidate[0] >= '0' && pCandidate[0] <= '9' && pCandidate[1] == ' ')
					pCandidate += 2;
				LoadedCandidates.m_vCandidates.push_back(Copy(pCandidate));
			}
			LoadedCandidates.m_SelectedIndex = SelectedIndex >= 0 && SelectedIndex < Count ? SelectedIndex : -1;
			LoadedCandidates.m_PageSize = LoadedCandidates.m_TotalCount = Count;
			m_Candidates = std::move(LoadedCandidates);
		}
		catch(...)
		{
			// 保留上一份完整快照，后续候选事件仍可重试。
		}
	}

private:
	struct STsfCandidateElement
	{
		uint32_t m_Id;
		SQmImeCandidateList m_Candidates;

		explicit STsfCandidateElement(uint32_t Id) :
			m_Id(Id)
		{
		}
	};
	// 原位构造快照，避免登记元素时触发 MSVC Debug 容器的 noexcept 移动构造。
	std::list<STsfCandidateElement> m_TsfElements;
	uint64_t m_TsfRevision = 0;
	SQmImeCandidateList m_Candidates;
	bool m_SuppressStaleReload = false;
};

// 正在输入法组合输入期间，回车、退格、删除与方向键由 IME 内部消费，避免误篡改外部输入框内容。
inline bool QmImeKeyConsumedByComposition(int Key)
{
	return Key == KEY_BACKSPACE || Key == KEY_DELETE ||
	       Key == KEY_LEFT || Key == KEY_RIGHT ||
	       Key == KEY_HOME || Key == KEY_END ||
	       Key == KEY_RETURN || Key == KEY_KP_ENTER;
}

// 空文本输入事件仅代表 IME 状态重置或刷新，不得用于替换已有文本或清空选区。
inline bool QmImeTextEventShouldMutateBuffer(const char *pText)
{
	return pText != nullptr && pText[0] != '\0';
}

#endif
