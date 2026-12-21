#ifndef ENGINE_CLIENT_INPUT_IME_H
#define ENGINE_CLIENT_INPUT_IME_H

#include <engine/shared/qm_ime_policy.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>

class CImeComposition
{
	std::string m_Text;
	std::string m_PendingDraft;
	std::optional<uint64_t> m_BackspaceRevision;

public:
	const std::string &Text() const { return m_Text; }
	const std::string &PendingDraft() const { return m_PendingDraft; }
	void ClearDraft() { m_PendingDraft.clear(); }

	void OnBackspace(uint64_t TsfRevision) { m_BackspaceRevision = TsfRevision; }
	void CancelBackspace() { m_BackspaceRevision.reset(); }

	void Reset()
	{
		m_Text.clear();
		ClearDraft();
		CancelBackspace();
	}

	void Edit(const char *pText, CQmImeCandidateState &Candidates)
	{
		if(*pText != '\0')
		{
			m_Text = pText;
			CancelBackspace();
			Candidates.ResumeComposition();
			return;
		}

		// 退格删空时，候选关闭可能早于或晚于空编辑事件。两种顺序都不能写回旧拼音。
		if(m_BackspaceRevision)
		{
			End(Candidates);
			return;
		}

		// 搜狗翻页或高亮候选时可能短暂发送空串，保留仍有效的候选。
		if(!m_Text.empty() && Candidates.Candidates().m_vCandidates.empty())
		{
			// 切换中英文时先暂存草稿，后续收到正式上屏事件再丢弃。
			m_PendingDraft = std::move(m_Text);
			Candidates.EndComposition();
		}
		m_Text.clear();
	}

	void End(CQmImeCandidateState &Candidates)
	{
		Candidates.EndComposition(m_BackspaceRevision);
		Reset();
	}
};

// 原生消息与 SDL 通知成对入队；失败时不留下没有通知的消息。
template<typename TQueue, typename TNotify>
bool QueueNativeImeMessage(TQueue &Queue, const typename TQueue::value_type &Message, TNotify Notify) noexcept
{
	try
	{
		Queue.push_back(Message);
	}
	catch(...)
	{
		return false;
	}
	try
	{
		if(Notify())
			return true;
	}
	catch(...)
	{
	}
	Queue.pop_back();
	return false;
}

// 先接管上下文再读取；读取回调处理空上下文，释放回调不得抛出异常。
template<typename TContext, typename TRelease, typename TRead>
std::optional<SQmImeCandidateList> ReadNativeImeCandidates(TContext *pContext, TRelease Release, TRead Read) noexcept
{
	std::unique_ptr<TContext, TRelease> pOwnedContext(pContext, Release);
	try
	{
		return Read(pOwnedContext.get());
	}
	catch(...)
	{
		return std::nullopt;
	}
}

#endif // ENGINE_CLIENT_INPUT_IME_H
