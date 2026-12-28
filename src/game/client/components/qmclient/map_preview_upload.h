#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_PREVIEW_UPLOAD_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_PREVIEW_UPLOAD_H

#include "browser_map_preview_loader.h"
#include "preview_image_upload.h"

#include <base/time.h>

#include <chrono>
#include <memory>
#include <utility>

// 每次只向线程池提交紧邻的一批。上传暂停时不阻塞工作线程，也不继续解码整张地图。
class CQmPreviewImageQueue
{
	class CBatch final : public IJob
	{
		std::shared_ptr<CQmBrowserMapPreviewLoadJob> m_pSource;
		int m_First;

		void Run() override { m_End = m_pSource->DecodeImages(*this, m_First); }

	public:
		int m_End = -1;
		CBatch(std::shared_ptr<CQmBrowserMapPreviewLoadJob> pSource, int First, EPriority Priority) :
			IJob(Priority), m_pSource(std::move(pSource)), m_First(First)
		{
			Abortable(true);
		}
	};

	std::shared_ptr<CBatch> m_pNext;
	int m_Ready = 0;
	int m_Index = 0;

public:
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
		m_Ready = m_Index = 0;
	}

	// 初始任务完成才可使用地图。后续工作独占地图读取器，直到全部交接完成。
	template<typename TSubmit, typename TUpload, typename TReuse>
	EResult Advance(const std::shared_ptr<CQmBrowserMapPreviewLoadJob> &pSource, IJob::EPriority Priority, TSubmit &&Submit, TUpload &&Upload, TReuse &&Reuse)
	{
		if(!pSource->Finished())
			return EResult::PENDING;
		if(pSource->State() != IJob::STATE_DONE)
			return EResult::UNAVAILABLE;
		if(!pSource->m_Success)
			return EResult::DECODE_FAILED;
		const int Count = static_cast<int>(pSource->m_vImages.size());
		if(m_Ready == 0)
			m_Ready = pSource->m_FirstBatchEnd;
		const auto Deadline = time_get_nanoseconds() + std::chrono::microseconds(500);
		size_t Uploaded = 0;
		while(m_Index < Count)
		{
			if(m_Index == m_Ready)
			{
				if(!m_pNext || !m_pNext->Finished())
					return EResult::PENDING;
				if(m_pNext->State() != IJob::STATE_DONE)
					return EResult::UNAVAILABLE;
				if(m_pNext->m_End <= m_Ready)
					return EResult::DECODE_FAILED;
				m_Ready = m_pNext->m_End;
				m_pNext.reset();
			}
			if(!m_pNext && m_Ready < Count)
			{
				auto pNext = std::make_shared<CBatch>(pSource, m_Ready, Priority);
				if(!Submit(pNext))
					return EResult::UNAVAILABLE;
				m_pNext = std::move(pNext);
			}

			// 顺序消费保证原槽已经提交成功。别名不占上传预算，重试原图时也不会提前发布。
			const int Source = pSource->m_aSource[m_Index];
			if(Source >= 0 && Source != m_Index)
			{
				if(!Reuse(m_Index, Source))
					return EResult::DISCARDED;
			}
			else if(auto &Image = pSource->m_vImages[m_Index]; Image.m_pData)
			{
				// 能合并的小图一次交接，超预算的大图允许单独前进，避免饥饿。
				size_t Bytes = 0;
				if(!Image.DataSize(Bytes))
					return EResult::DECODE_FAILED;
				constexpr size_t MaxBytes = 8 * 1024 * 1024;
				if(Uploaded && (Uploaded >= MaxBytes || Bytes > MaxBytes - Uploaded || time_get_nanoseconds() >= Deadline))
					return EResult::PENDING;
				const auto Result = Upload(m_Index, Image, pSource->m_Usage.m_aFlags[m_Index]);
				if(Result == EQmMapPreviewUpload::RETRY)
					return EResult::PENDING;
				if(Result == EQmMapPreviewUpload::DISCARDED)
					return EResult::DISCARDED;
				Uploaded += Bytes;
			}
			++m_Index;
		}
		return EResult::COMPLETE;
	}
};

#endif
