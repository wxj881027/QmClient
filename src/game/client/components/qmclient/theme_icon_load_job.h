#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_THEME_ICON_LOAD_JOB_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_THEME_ICON_LOAD_JOB_H

#include "theme_map_preview.h"

#include <base/math.h>

#include <engine/gfx/image_manipulation.h>
#include <engine/image.h>
#include <engine/shared/jobs.h>
#include <engine/storage.h>

#include <cmath>
#include <cstdlib>
#include <exception>
#include <memory>
#include <string>
#include <utility>

// 解码边界由生产背景格式分发器提供；文件、像素与完成状态由任务持有。
class CQmThemeIconLoadJob : public IJob
{
public:
	using FDecode = bool (*)(const void *, unsigned, const char *, CImageInfo &);
	struct SPreview
	{
		std::string m_Source;
		std::string m_CachePath;
	};
	struct SResult
	{
		std::string m_ThemeName;
		CImageInfo m_Image;
		std::shared_ptr<const SPreview> m_pPreview;
		bool m_Success = false;
		SResult() = default;
		SResult(SResult &&) = default;
		SResult &operator=(SResult &&) = default;
		~SResult() { m_Image.Free(); }
	};

private:
	IStorage *m_pStorage;
	std::string m_ThemeName;
	std::string m_IconPath;
	std::string m_MapSource;
	FDecode m_pDecode;
	SResult m_Result;

	static bool ResizeIcon(CImageInfo &Image)
	{
		constexpr int MaxDimension = 512;
		if(Image.m_Width <= MaxDimension && Image.m_Height <= MaxDimension)
			return true;
		const double Scale = std::min((double)MaxDimension / (double)Image.m_Width, (double)MaxDimension / (double)Image.m_Height);
		const int Width = std::max(1, (int)std::floor((double)Image.m_Width * Scale));
		const int Height = std::max(1, (int)std::floor((double)Image.m_Height * Scale));
		ResizeImage(Image, Width, Height);
		// ResizeImage 分配失败会保留原图，不能把超限像素作为成功图标交给上传。
		return Image.m_Width == (size_t)Width && Image.m_Height == (size_t)Height;
	}

	bool Decode(const char *pPath, int StorageType, CImageInfo &Image)
	{
		void *pData = nullptr;
		unsigned Size = 0;
		const bool Read = m_pStorage->ReadFile(pPath, StorageType, &pData, &Size);
		const std::unique_ptr<void, decltype(&free)> pFile(pData, free);
		if(!Read || State() == STATE_ABORTED || !m_pDecode(pFile.get(), Size, pPath, Image))
			return false;
		return State() != STATE_ABORTED && Image.m_pData && Image.m_Width && Image.m_Height &&
		       (ConvertToRgba(Image) || (Image.m_pData && Image.m_Format == CImageInfo::FORMAT_RGBA)) &&
		       State() != STATE_ABORTED && ResizeIcon(Image);
	}

	void Run() override
	{
		SResult Result;
		try
		{
			// 直接读封面，只有地图缺少封面才探测地图及其缓存。已有但损坏的用户封面不删除。
			if(!m_IconPath.empty())
				Result.m_Success = Decode(m_IconPath.c_str(), IStorage::TYPE_ALL, Result.m_Image);
			if(!Result.m_Success && State() != STATE_ABORTED && !m_MapSource.empty() &&
				(m_IconPath.empty() || !m_pStorage->FileExists(m_IconPath.c_str(), IStorage::TYPE_ALL)))
			{
				Result.m_Image.Free();
				char aCachePath[IO_MAX_PATH_LENGTH];
				if(QmPreviewMapFileHasDataHeader(m_pStorage, m_MapSource.c_str()) &&
					QmBuildThemeMapPreviewCachePath(m_pStorage, m_MapSource.c_str(), aCachePath, sizeof(aCachePath)) && State() != STATE_ABORTED)
				{
					Result.m_Success = Decode(aCachePath, IStorage::TYPE_SAVE, Result.m_Image);
					// 缓存缺失或损坏均直接排入离屏渲染队列。成功写回时原子替换，避免先删除另一个任务刚写好的文件。
					if(!Result.m_Success && State() != STATE_ABORTED)
						Result.m_pPreview = std::make_shared<SPreview>(SPreview{m_MapSource, aCachePath});
				}
			}
		}
		catch(const std::exception &)
		{
			return;
		}
		if(!Result.m_Success)
			Result.m_Image.Free();
		if(State() != STATE_ABORTED)
			m_Result = std::move(Result);
	}

public:
	// 仅主线程维护，重扫后重新绑定到同一条目。
	size_t m_Index = 0;

	CQmThemeIconLoadJob(const char *pThemeName, const char *pIconPath, IStorage *pStorage, FDecode pDecode, std::string MapSource = {}) :
		IJob(EPriority::BACKGROUND),
		m_pStorage(pStorage),
		m_ThemeName(pThemeName),
		m_IconPath(pIconPath),
		m_MapSource(std::move(MapSource)),
		m_pDecode(pDecode)
	{
		Abortable(true);
	}
	const std::string &Name() const { return m_ThemeName; }
	const std::string &IconPath() const { return m_IconPath; }
	bool IsCompleted() const { return State() == STATE_DONE || Finished(); }
	CImageInfo *ReadyImage() { return State() == STATE_DONE && m_Result.m_Success ? &m_Result.m_Image : nullptr; }
	SResult TakeResult()
	{
		if(!IsCompleted())
			return {};
		SResult Result;
		if(State() == STATE_DONE)
			Result = std::exchange(m_Result, SResult{});
		Result.m_ThemeName = std::move(m_ThemeName);
		return Result;
	}
};

#endif
