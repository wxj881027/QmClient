#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_PREVIEW_UPLOAD_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_PREVIEW_UPLOAD_H

#include "browser_map_preview_loader.h"

#include <base/time.h>

#include <engine/graphics.h>

#include <chrono>
#include <memory>
#include <utility>

enum class EQmMapPreviewUpload
{
	COMPLETE,
	RETRY,
	DISCARDED,
};

// 浏览器和实体背景共用同一份像素所有权约定。已提交的纹理由预览缓存负责卸载，
// 尚未接管的像素归加载任务所有，可以在下一帧重试。
inline EQmMapPreviewUpload QmUploadMapPreviewImage(IGraphics &Graphics, CImageInfo &Image, int Usage, const char *pName, IGraphics::CTextureHandle &Output)
{
	if(!Image.m_pData || !Image.m_Width || !Image.m_Height)
	{
		Image.Free();
		return EQmMapPreviewUpload::COMPLETE;
	}
	const int Flags = ((Usage & 1) ? Graphics.TextureLoadFlags() : 0) |
			  ((Usage & 2) ? 0 : (Graphics.HasTextureArraysSupport() ? IGraphics::TEXLOAD_NO_2D_TEXTURE : 0));
	SGraphicsUploadRelease Release{};
	IGraphics::CTextureHandle Texture;
	if(Graphics.TryLoadTextureRawMoveOwned(Image, Flags, pName, Release, Texture))
	{
		if(!Texture.IsValid())
			return EQmMapPreviewUpload::DISCARDED;
	}
	else
	{
		// 无法接管时仍可走原有复制上传。复制也失败时保留源图。
		Texture = Graphics.LoadTextureRaw(Image, Flags, pName);
		if(!Texture.IsValid())
			return EQmMapPreviewUpload::RETRY;
		Image.Free();
	}
	Output = Texture;
	return EQmMapPreviewUpload::COMPLETE;
}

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
	template<typename TSubmit, typename TUpload>
	EResult Advance(const std::shared_ptr<CQmBrowserMapPreviewLoadJob> &pSource, IJob::EPriority Priority, TSubmit &&Submit, TUpload &&Upload)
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

			auto &Image = pSource->m_vImages[m_Index];
			if(Image.m_pData)
			{
				// 能合并的小图一次交接，超预算的大图允许单独前进，避免饥饿。
				size_t Bytes = 0;
				if(!Image.DataSize(Bytes))
					return EResult::DECODE_FAILED;
				constexpr size_t MaxBytes = 8 * 1024 * 1024;
				if(Uploaded && (Uploaded >= MaxBytes || Bytes > MaxBytes - Uploaded || time_get_nanoseconds() >= Deadline))
					return EResult::PENDING;
				const auto Result = Upload(m_Index, Image, pSource->m_vUsage[m_Index]);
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
