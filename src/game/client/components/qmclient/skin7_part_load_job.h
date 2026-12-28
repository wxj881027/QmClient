#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN7_PART_LOAD_JOB_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN7_PART_LOAD_JOB_H

#include <base/color.h>
#include <base/log.h>
#include <base/system.h>
#include <base/time.h>

#include <engine/engine.h>
#include <engine/gfx/image_loader.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/shared/jobs.h>
#include <engine/storage.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <deque>
#include <memory>
#include <span>
#include <string>
#include <utility>

class CQmSkinOutline;
namespace QmChatAvatar
{
	struct SSource;
}

class CQmSkin7PartLoadJob : public IJob
{
public:
	struct SResult
	{
		CImageInfo m_OriginalImage;
		CImageInfo m_GrayscaleImage;
		ColorRGBA m_BloodColor = ColorRGBA(0, 0, 0);
		std::shared_ptr<CQmSkinOutline> m_QmSkinOutline;
		std::shared_ptr<const QmChatAvatar::SSource> m_pChatAvatarOriginal;
		std::shared_ptr<const QmChatAvatar::SSource> m_pChatAvatarColorable;
		int m_PartType = 0;
		int m_Flags = 0;
		char m_aName[24] = "";
		bool m_Success = false;
		bool m_SharedTexture = false;

		SResult() = default;
		SResult(SResult &&) noexcept = default;
		SResult &operator=(SResult &&) noexcept = default;
		~SResult()
		{
			m_OriginalImage.Free();
			m_GrayscaleImage.Free();
		}

		void ClearPayload()
		{
			m_OriginalImage.Free();
			m_GrayscaleImage.Free();
			m_QmSkinOutline.reset();
			m_pChatAvatarOriginal.reset();
			m_pChatAvatarColorable.reset();
			m_Success = false;
			m_SharedTexture = false;
		}
	};

	// 素材生成仍由皮肤组件提供；只在后台准备CPU数据，不访问图形接口。
	using TPrepareVisuals = void (*)(SResult &);

private:
	const std::string m_Path;
	const std::string m_PartName;
	IStorage *const m_pStorage;
	const int m_StorageType;
	const int m_PartType;
	const int m_Flags;
	const TPrepareVisuals m_pfnPrepareVisuals;
	SResult m_Result;
	std::atomic_flag m_ResultClaimed = ATOMIC_FLAG_INIT;

protected:
	void Run() override
	{
		if(State() == STATE_ABORTED)
			return;

		SResult Result;
		str_copy(Result.m_aName, m_PartName.c_str(), sizeof(Result.m_aName));
		Result.m_PartType = m_PartType;
		Result.m_Flags = m_Flags;
		try
		{
			struct SFileData
			{
				void *m_pData = nullptr;
				~SFileData() { free(m_pData); }
			} FileData;
			unsigned FileSize = 0;
			if(!m_pStorage->ReadFile(m_Path.c_str(), m_StorageType, &FileData.m_pData, &FileSize))
				log_error("skins7", "Failed to read skin part file '%s'", m_Path.c_str());
			else if(State() == STATE_ABORTED)
				return;
			else if(!CImageLoader::LoadPng(FileData.m_pData, FileSize, m_Path.c_str(), Result.m_OriginalImage))
				log_error("skins7", "Failed to decode skin part PNG '%s'", m_Path.c_str());
			else
			{
				free(FileData.m_pData);
				FileData.m_pData = nullptr;
				if(State() == STATE_ABORTED)
					return;
				if(Result.m_OriginalImage.m_Format != CImageInfo::FORMAT_RGBA)
					log_error("skins7", "Skin part '%s' must be RGBA format", m_Path.c_str());
				else
				{
					Result.m_GrayscaleImage = Result.m_OriginalImage.DeepCopy();
					if(Result.m_GrayscaleImage.m_pData == nullptr)
						log_error("skins7", "Failed to copy skin part '%s'", m_Path.c_str());
					else
					{
						ConvertToGrayscale(Result.m_GrayscaleImage);
						if(State() == STATE_ABORTED)
							return;
						// 灰度转换包含浮点舍入，RGB 三通道相等并不保证转换后的每个字节都相同。
						Result.m_SharedTexture = Result.m_OriginalImage.DataEquals(Result.m_GrayscaleImage);
						m_pfnPrepareVisuals(Result);
						if(Result.m_SharedTexture)
							Result.m_GrayscaleImage.Free();
						Result.m_Success = true;
					}
				}
			}
		}
		catch(...)
		{
			// 作业池结束状态不能代替部件完成标记；记录失败也不能再次打断发布。
			try
			{
				log_error("skins7", "Failed to prepare skin part '%s'", m_Path.c_str());
			}
			catch(...)
			{
			}
		}
		if(!Result.m_Success || State() == STATE_ABORTED)
			Result.ClearPayload();
		m_Result = std::move(Result);
	}

public:
	// 由主线程的发布队列记录，后台解码不访问。
	unsigned m_FailedUploadAttempts = 0;

	CQmSkin7PartLoadJob(const char *pPath, const char *pPartName, IStorage *pStorage, int StorageType, int PartType, int Flags, TPrepareVisuals pfnPrepareVisuals) :
		m_Path(pPath),
		m_PartName(pPartName),
		m_pStorage(pStorage),
		m_StorageType(StorageType),
		m_PartType(PartType),
		m_Flags(Flags),
		m_pfnPrepareVisuals(pfnPrepareVisuals)
	{
		Abortable(true);
	}

	bool IsCompleted() const
	{
		// STATE_DONE 发布 Run 的写入。取消可能先于 worker 退出，必须等 Finished。
		return State() == STATE_DONE || Finished();
	}

	// 由消费者独占一次尝试，GPU 调用期间不持锁。失败保留同一份像素供下次重试。
	template<typename TPublish>
	bool PublishResult(TPublish &&Publish)
	{
		if(!IsCompleted() || m_ResultClaimed.test_and_set(std::memory_order_acquire))
			return false;
		try
		{
			if(State() == STATE_DONE && m_Result.m_Success && !std::forward<TPublish>(Publish)(static_cast<const SResult &>(m_Result)))
			{
				m_ResultClaimed.clear(std::memory_order_release);
				return false;
			}
		}
		catch(...)
		{
			m_ResultClaimed.clear(std::memory_order_release);
			return false;
		}
		m_Result = SResult();
		return true;
	}

	SResult GetResult()
	{
		if(!IsCompleted() || m_ResultClaimed.test_and_set(std::memory_order_acquire))
			return SResult();
		if(State() != STATE_DONE)
		{
			m_Result = SResult();
			return SResult();
		}
		SResult Result = std::move(m_Result);
		m_Result = SResult();
		return Result;
	}
};

// 先登记跟踪节点，再一次提交短批次。空候选直接跳过，分配失败或队列拒绝时，
// 游标停在第一个未接收的描述，已提交的前缀不能重试。
template<typename TParts, typename TAllocator, typename TFactory>
bool QmTryQueueNextSkin7Part(const TParts &Parts, size_t &NextPart,
	std::deque<std::shared_ptr<CQmSkin7PartLoadJob>, TAllocator> &Pending, IEngine &Engine, TFactory &&Factory,
	size_t MaxParts = 1, std::chrono::nanoseconds Deadline = std::chrono::nanoseconds::max())
{
	std::array<std::shared_ptr<IJob>, 16> apJobs;
	std::array<size_t, 16> aIndices;
	size_t Count = 0;
	size_t Cursor = NextPart;
	while(Cursor < Parts.size() && Cursor - NextPart < MaxParts && Count < apJobs.size())
	{
		if(Cursor != NextPart && time_get_nanoseconds() >= Deadline)
			break;
		try
		{
			auto pJob = Factory(Parts[Cursor]);
			if(pJob)
			{
				Pending.push_back(pJob);
				aIndices[Count] = Cursor;
				apJobs[Count++] = std::move(pJob);
			}
			++Cursor;
		}
		catch(...)
		{
			break;
		}
	}
	if(Count)
	{
		const size_t Accepted = Engine.TryAddJobs(std::span(apJobs).first(Count));
		if(Accepted < Count)
		{
			Cursor = aIndices[Accepted];
			for(size_t i = Accepted; i < Count; ++i)
				Pending.pop_back();
		}
	}
	const bool Advanced = Cursor != NextPart;
	NextPart = Cursor;
	return Advanced;
}

#endif
