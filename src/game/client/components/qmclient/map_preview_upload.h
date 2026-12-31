#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_PREVIEW_UPLOAD_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_PREVIEW_UPLOAD_H

#include "browser_map_preview_loader.h"
#include "preview_image_upload.h"

#include <engine/client/gpu_upload_limiter.h>

#include <atomic>
#include <memory>
#include <utility>

// 同一份预览只提交一次后续解码作业。一次最多预读紧邻的一批，等上传时交还工作线程。
class CQmPreviewImageQueue
{
	class CBatch final : public IJob
	{
		std::shared_ptr<CQmBrowserMapPreviewLoadJob> m_pSource;
		int m_First;
		std::atomic<int> m_Published{0};

		void Run() override
		{
			m_Oversized = false;
			m_End = m_pSource->DecodeImages(*this, m_First, m_Oversized);
			if(m_End <= m_First || m_End >= static_cast<int>(m_pSource->m_vImages.size()) || State() == STATE_ABORTED)
				return;
			m_First = m_End;
			// 登记等待后才允许主线程发出下一次请求。发布之后不再触碰本批数据。
			WaitForInput();
			m_Published.store(m_End, std::memory_order_release);
		}

	public:
		int m_End = -1;
		bool m_Oversized = false;
		CBatch(std::shared_ptr<CQmBrowserMapPreviewLoadJob> pSource, int First, EPriority Priority) :
			IJob(Priority), m_pSource(std::move(pSource)), m_First(First)
		{
			Abortable(true);
		}

		bool HasNewBatch(int Ready) const { return m_Published.load(std::memory_order_acquire) > Ready; }
		void RequestNext() { SignalInput(); }
	};

	using TSource = std::shared_ptr<CQmBrowserMapPreviewLoadJob>;
	std::weak_ptr<CQmBrowserMapPreviewLoadJob> m_pSource;
	std::shared_ptr<CBatch> m_pNext;
	bool m_Resume = false;
	bool m_Advancing = false;
	int m_Ready = 0;
	int m_Index = 0;
	bool m_Oversized = false;

	bool SameOwner(const TSource &pSource) const
	{
		return !m_pSource.owner_before(pSource) && !pSource.owner_before(m_pSource);
	}

public:
	CQmPreviewImageQueue() = default;
	CQmPreviewImageQueue(CQmPreviewImageQueue &&Other) noexcept { *this = std::move(Other); }
	CQmPreviewImageQueue &operator=(CQmPreviewImageQueue &&Other) noexcept
	{
		if(this != &Other)
		{
			Cancel();
			m_pSource = std::move(Other.m_pSource);
			m_pNext = std::move(Other.m_pNext);
			m_Resume = std::exchange(Other.m_Resume, false);
			m_Ready = std::exchange(Other.m_Ready, 0);
			m_Index = std::exchange(Other.m_Index, 0);
			m_Oversized = std::exchange(Other.m_Oversized, false);
		}
		return *this;
	}
	~CQmPreviewImageQueue() { Cancel(); }

	enum class EResult
	{
		PENDING,
		COMPLETE,
		DECODE_FAILED,
		UNAVAILABLE,
		DISCARDED,
	};

	void Cancel() noexcept
	{
		if(m_pNext && !m_pNext->Finished())
			m_pNext->Abort();
		m_pNext.reset();
		m_pSource.reset();
		m_Resume = false;
		m_Ready = m_Index = 0;
		m_Oversized = false;
	}

	// 初始任务完成才可使用地图。后续工作独占地图读取器，直到全部交接完成。
	template<typename TSubmit, typename TUpload, typename TReuse>
	EResult Advance(const TSource &pRequested, IJob::EPriority Priority, TSubmit &&Submit, TUpload &&Upload, TReuse &&Reuse,
		CGpuUploadLimiter *pBudget = nullptr)
	{
		if(m_Advancing)
			return EResult::PENDING;
		if(!SameOwner(pRequested))
			Cancel();
		if(!pRequested)
			return EResult::UNAVAILABLE;
		if(!pRequested->Finished())
			return EResult::PENDING;
		if(pRequested->State() != IJob::STATE_DONE)
		{
			Cancel();
			return EResult::UNAVAILABLE;
		}
		if(!pRequested->m_Success)
			return EResult::DECODE_FAILED;

		if(!SameOwner(pRequested))
		{
			if(pRequested->m_ImageQueueClaimed)
				return EResult::UNAVAILABLE;
			pRequested->m_ImageQueueClaimed = true;
			m_pSource = pRequested;
			m_Ready = pRequested->m_FirstBatchEnd;
			m_Oversized = pRequested->m_FirstOversized;
		}
		const int Count = static_cast<int>(pRequested->m_vImages.size());
		if(m_Index == Count)
			return EResult::COMPLETE;

		// 上传和提交可能同步触发取消或切换来源。保留本次像素的所有权，回调返回后不推进新队列。
		struct CAdvanceScope
		{
			bool &m_Active;
			TSource m_pSource;
			~CAdvanceScope()
			{
				m_pSource.reset();
				m_Active = false;
			}
		};
		m_Advancing = true;
		const CAdvanceScope Scope{m_Advancing, pRequested};
		const auto &pSource = Scope.m_pSource;
		const auto Interrupted = [&] {
			if(!SameOwner(pSource))
				return true;
			if(pRequested == pSource && pSource->State() == IJob::STATE_DONE)
				return false;
			Cancel();
			return true;
		};
		CGpuUploadLimiter LocalBudget;
		auto &Budget = pBudget ? *pBudget : LocalBudget;
		while(m_Index < Count)
		{
			// 超预算的大图在成功移交前独占解码窗口，避免两张大图和重试上传同时占用内存。
			if(m_Ready < Count && (!m_Oversized || m_Index == m_Ready))
			{
				if(!m_pNext)
				{
					const auto pBatch = std::make_shared<CBatch>(pSource, m_Ready, Priority);
					m_pNext = pBatch;
					bool Accepted;
					try
					{
						Accepted = Submit(pBatch);
					}
					catch(...)
					{
						Cancel();
						throw;
					}
					if(Interrupted())
						return EResult::PENDING;
					if(!Accepted)
					{
						m_pNext.reset();
						return EResult::UNAVAILABLE;
					}
				}
				else if(m_Resume)
				{
					m_Resume = false;
					m_pNext->RequestNext();
				}
			}
			if(m_Index == m_Ready)
			{
				const bool Finished = m_pNext->Finished();
				if(!Finished && !m_pNext->HasNewBatch(m_Ready))
					return EResult::PENDING;
				// 只有最后一批必须等 Finished，确保地图和读取器可以移交给渲染器。
				if((Finished && m_pNext->State() != IJob::STATE_DONE) || m_pNext->State() == IJob::STATE_ABORTED)
					return EResult::UNAVAILABLE;
				if(m_pNext->m_End <= m_Ready || (Finished && m_pNext->m_End != Count))
					return EResult::DECODE_FAILED;
				m_Ready = m_pNext->m_End;
				m_Oversized = m_pNext->m_Oversized;
				if(Finished)
					m_pNext.reset();
				else
					m_Resume = true;
				continue;
			}

			// 顺序消费保证原槽已经提交成功。别名不占上传预算，重试原图时也不会提前发布。
			const int Source = pSource->m_aSource[m_Index];
			if(Source >= 0 && Source != m_Index)
			{
				const bool Reused = Reuse(m_Index, Source);
				if(Interrupted())
					return EResult::PENDING;
				if(!Reused)
					return EResult::DISCARDED;
			}
			else if(auto &Image = pSource->m_vImages[m_Index]; Image.m_pData)
			{
				// 能合并的小图一次交接，超预算的大图允许单独前进，避免饥饿。
				size_t Bytes = 0;
				if(!Image.DataSize(Bytes))
					return EResult::DECODE_FAILED;
				if(!Budget.TryPreview(Bytes))
					return EResult::PENDING;
				const auto Result = Upload(m_Index, Image, pSource->m_Usage.m_aFlags[m_Index]);
				if(Interrupted())
					return EResult::PENDING;
				if(Result == EQmMapPreviewUpload::RETRY)
					return EResult::PENDING;
				if(Result == EQmMapPreviewUpload::DISCARDED)
					return EResult::DISCARDED;
			}
			++m_Index;
		}
		return EResult::COMPLETE;
	}
};

#endif
