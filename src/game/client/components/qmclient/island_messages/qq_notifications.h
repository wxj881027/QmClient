#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_ISLAND_MESSAGES_QQ_NOTIFICATIONS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_ISLAND_MESSAGES_QQ_NOTIFICATIONS_H

#include "message_state.h"

#include <engine/shared/jobs.h>

#include <memory>
#include <new>
#include <optional>
#include <utility>

class IEngine;

namespace QmIslandMessages
{
	class CQqNotifications
	{
		struct SImpl;
		std::unique_ptr<SImpl> m_pImpl;
		bool m_Unavailable = false;

	public:
		enum class EAccess
		{
			OFF,
			PENDING,
			ALLOWED,
			DENIED,
			UNAVAILABLE,
		};

		CQqNotifications();
		~CQqNotifications();

		// 只有用户在设置界面手动开启才可以请求权限。
		void RequestAccess();
		void SkipOlderNotifications();
		EAccess Access() const;
		void Stop();
		bool Update(IEngine &Engine, bool InGame, bool Streamer, int64_t Now, SQqPreview &Out);
	};

	// 定时查询只带入无状态的系统入口，不持有主线程的监听器和通知正文。
	class CQqAccessPoll
	{
		using EAccess = CQqNotifications::EAccess;
		using FCheck = EAccess (*)();

		class CCheckJob final : public IJob
		{
			FCheck m_pCheck;
			void Run() override { m_Result = m_pCheck(); }

		public:
			EAccess m_Result = EAccess::UNAVAILABLE;
			explicit CCheckJob(FCheck pCheck) :
				m_pCheck(pCheck)
			{
				Abortable(true);
			}
		};

		std::shared_ptr<CCheckJob> m_pJob;
		int64_t m_NextCheck = 0;

	public:
		CQqAccessPoll() = default;
		CQqAccessPoll(const CQqAccessPoll &) = delete;
		CQqAccessPoll &operator=(const CQqAccessPoll &) = delete;
		~CQqAccessPoll() { Reset(); }

		void Reset()
		{
			if(m_pJob)
			{
				m_pJob->Abort();
				m_pJob.reset();
			}
			m_NextCheck = 0;
		}

		template<typename TSubmit>
		std::optional<EAccess> Update(int64_t Now, int64_t Frequency, FCheck pCheck, TSubmit &&Submit)
		{
			if(m_pJob)
			{
				// 队列堵塞或窗口挂起超过轮询周期时，不再沿用过期的允许结果。
				// 等待旧任务退出再重试，避免工作线程卡住时不断积压任务。
				if(Now >= m_NextCheck)
				{
					if(m_pJob->Finished())
						m_pJob.reset();
					return EAccess::UNAVAILABLE;
				}
				if(!m_pJob->Finished())
					return std::nullopt;
				const auto pJob = std::move(m_pJob);
				return pJob->State() == IJob::STATE_DONE ? pJob->m_Result : EAccess::UNAVAILABLE;
			}
			if(Now < m_NextCheck)
				return std::nullopt;

			// 入队失败也按原周期重试，避免每帧重新分配或回到主线程同步查询。
			m_NextCheck = Now + 3 * Frequency;
			try
			{
				auto pJob = std::make_shared<CCheckJob>(pCheck);
				if(Submit(pJob))
				{
					m_pJob = std::move(pJob);
					return std::nullopt;
				}
			}
			catch(const std::bad_alloc &)
			{
			}
			return EAccess::UNAVAILABLE;
		}
	};
}

#endif
