#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_COMMUNITY_ICON_SCAN_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_COMMUNITY_ICON_SCAN_H

#include "community_icon_limits.h"

#include <base/borrowed_allocator.h>
#include <base/hash.h>
#include <base/system.h>

#include <engine/serverbrowser.h>

#include <algorithm>
#include <cstddef>
#include <deque>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace qm_community_icons
{
	struct SRequest
	{
		char m_aId[CServerInfo::MAX_COMMUNITY_ID_LENGTH] = {};
		char m_aUrl[128] = {};
		SHA256_DIGEST m_Sha256 = {};

		bool Matches(const char *pId, const char *pUrl, const SHA256_DIGEST &Sha256) const
		{
			return str_comp(m_aId, pId) == 0 && str_comp(m_aUrl, pUrl) == 0 && m_Sha256 == Sha256;
		}

	private:
		friend class CScan;
		std::size_t m_Next = 0;
	};

	enum class EActive
	{
		NONE,
		SAME,
		OTHER,
	};

	inline bool AcceptsResult(bool MetadataAvailable, const CCommunity *pCommunity, const SHA256_DIGEST &Sha256)
	{
		return !MetadataAvailable || (pCommunity != nullptr && (!pCommunity->IconSha256().has_value() || pCommunity->IconSha256().value() == Sha256));
	}

	// 外部开始前先登记owner；提交返回false或抛异常须表示尚未接管。
	template<typename TQueue, typename TCreate, typename TSubmit>
	bool ObserveAndSubmit(TQueue &Queue, TCreate &&Create, TSubmit &&Submit) noexcept
	{
		try
		{
			auto pJob = Create();
			if(!pJob)
				return false;
			Queue.push_back(pJob);
			bool Accepted = false;
			try
			{
				Accepted = Submit(pJob);
			}
			catch(...)
			{
			}
			if(!Accepted)
				Queue.pop_back();
			return Accepted;
		}
		catch(...)
		{
			return false;
		}
	}

	// 主线程登记后按预算提交；已完成结果仍占槽，直到主线程消费。
	template<typename TJob>
	class CLoadQueue
	{
		std::deque<std::shared_ptr<TJob>> m_Entries;
		std::size_t m_Submitted = 0;

	public:
		CLoadQueue() = default;
		CLoadQueue(const CLoadQueue &) = delete;
		CLoadQueue &operator=(const CLoadQueue &) = delete;

		template<typename TCreate>
		bool Enqueue(TCreate &&Create) noexcept
		{
			try
			{
				auto pJob = Create();
				if(!pJob)
					return false;
				m_Entries.push_back(std::move(pJob));
				return true;
			}
			catch(...)
			{
				return false;
			}
		}

		// Submit返回false/抛异常表示尚未接管；回调不得重入本队列。
		template<typename TSubmit>
		void SubmitPending(std::size_t Limit, TSubmit &&Submit) noexcept
		{
			// 只有按序提交和队首消费，已提交的条目始终构成前缀。
			while(m_Submitted < Limit && m_Submitted < m_Entries.size())
			{
				try
				{
					if(!Submit(m_Entries[m_Submitted]))
						break;
				}
				catch(...)
				{
					break;
				}
				++m_Submitted;
			}
		}

		template<typename TSubmit>
		void SubmitDecodes(TSubmit &&Submit) noexcept
		{
			SubmitPending(MAX_PREPARED_LOADS, [&](auto &pJob) {
				// 停止中的任务池可能拒收并终结对象，重试时只沿用请求数据。
				if(pJob->Finished())
					pJob = pJob->Retry();
				return Submit(pJob);
			});
		}

		bool Empty() const { return m_Entries.empty(); }
		std::size_t Size() const { return m_Entries.size(); }
		std::size_t Submitted() const { return m_Submitted; }
		std::shared_ptr<TJob> Front() const { return m_Entries.front(); }
		std::shared_ptr<TJob> SubmittedFront() const { return m_Submitted ? Front() : nullptr; }
		void PopFront() noexcept
		{
			if(m_Submitted)
				--m_Submitted;
			m_Entries.pop_front();
		}

		template<typename TCancel>
		void CancelSubmitted(TCancel &&Cancel)
		{
			for(std::size_t Index = 0; Index < m_Submitted; ++Index)
				Cancel(m_Entries[Index]);
			Clear();
		}

		void Clear() noexcept
		{
			m_Entries.clear();
			m_Submitted = 0;
		}
	};

	class CScan
	{
		std::optional<SHA256_DIGEST> m_InfoSha256;
		using TRequests = std::vector<SRequest, CBorrowedAllocator<SRequest>>;
		TRequests m_vRequests;
		std::size_t m_First = 0;
		std::size_t m_Pending = 0;

		void DiscardRequests() noexcept
		{
			m_First = 0;
			m_Pending = 0;
			if(!m_vRequests.capacity())
				return;
			try
			{
				TRequests Empty(m_vRequests.get_allocator());
				m_vRequests.swap(Empty);
			}
			catch(...)
			{
				// 部分调试版标准库构造空容器也可能分配失败。
				m_vRequests.clear();
			}
		}

	public:
		// 内存源借用到计划存储释放；只在主线程使用，回调不得重入或重建本计划。
		explicit CScan(IAllocationResource *pMemory = nullptr) :
			m_vRequests(pMemory) {}
		bool Matches(const SHA256_DIGEST &InfoSha256) const { return m_InfoSha256 == InfoSha256; }
		std::size_t Pending() const { return m_Pending; }
		void Reset() noexcept
		{
			m_InfoSha256.reset();
			DiscardRequests();
		}

		bool Prepare(const SHA256_DIGEST &InfoSha256, std::span<const CCommunity> Communities) noexcept
		{
			if(Matches(InfoSha256))
				return true;
			try
			{
				TRequests vRequests(m_vRequests.get_allocator());
				const auto Count = std::count_if(Communities.begin(), Communities.end(), [](const CCommunity &Community) { return Community.IconSha256().has_value(); });
				vRequests.reserve(static_cast<std::size_t>(Count));
				for(const auto &Community : Communities)
				{
					if(!Community.IconSha256().has_value())
						continue;
					SRequest Request;
					str_copy(Request.m_aId, Community.Id());
					str_copy(Request.m_aUrl, Community.IconUrl());
					Request.m_Sha256 = Community.IconSha256().value();
					Request.m_Next = vRequests.size() + 1;
					vRequests.push_back(Request);
				}
				m_vRequests.swap(vRequests);
				m_InfoSha256 = InfoSha256;
				m_First = 0;
				m_Pending = m_vRequests.size();
				return true;
			}
			catch(...)
			{
				return false;
			}
		}

		// 一份信息中每个目标只安排一次；旧版本同ID请求未结束时保留当前待办。
		template<typename THasCurrent, typename TActive, typename TStart>
		void Pump(std::size_t Active, std::size_t Limit, THasCurrent &&HasCurrent, TActive &&FindActive, TStart &&Start) noexcept
		{
			if(m_Pending == 0)
				return;
			try
			{
				// 只遍历未处理项。旧版本仍在下载的目标留在原位，不阻塞后续社区。
				auto *pNext = &m_First;
				while(*pNext < m_vRequests.size())
				{
					auto &Request = m_vRequests[*pNext];
					bool Handled = HasCurrent(Request);
					if(!Handled)
					{
						const EActive Existing = FindActive(Request);
						if(Existing == EActive::OTHER)
						{
							pNext = &Request.m_Next;
							continue;
						}
						Handled = Existing == EActive::SAME;
						if(!Handled)
						{
							if(Active >= Limit || !Start(Request))
								return;
							++Active;
						}
					}
					*pNext = Request.m_Next;
					--m_Pending;
				}
				if(!m_Pending)
					DiscardRequests();
			}
			catch(...)
			{
				// 准备或外部提交失败时不消耗当前目标，下一帧可继续。
			}
		}
	};
}

#endif
