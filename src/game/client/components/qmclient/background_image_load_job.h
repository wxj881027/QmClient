#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BACKGROUND_IMAGE_LOAD_JOB_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BACKGROUND_IMAGE_LOAD_JOB_H

#include <engine/gfx/image_manipulation.h>
#include <engine/image.h>
#include <engine/shared/jobs.h>
#include <engine/storage.h>

#include <game/client/components/background.h>

#include <algorithm>
#include <limits>
#include <memory>
#include <new>
#include <string>

// WIC 可按行读取超大图片。沿用引擎的双三次采样，只在一条扫描带内暂存源像素。
// 读取回调返回 false（切换、解码失败）时缩放器会释放尚未完成的输出。
template<typename FRead>
uint8_t *ResizeBackgroundRgbaRows(int Width, int Height, int NewWidth, int NewHeight, FRead &&Read)
{
	if(Width <= 0 || Height <= 0 || Width > std::numeric_limits<int>::max() / 4)
		return nullptr;
	const int Stride = Width * 4;
	const int Rows = std::min(Height, std::max(1, 4 * 1024 * 1024 / Stride));
	const std::unique_ptr<uint8_t[]> pRows(new(std::nothrow) uint8_t[static_cast<size_t>(Rows) * Stride]);
	if(!pRows)
		return nullptr;
	try
	{
		return ResizeImageStream(Width, Height, NewWidth, NewHeight, 4, [&](const FImagePixelSink &Sink) {
			for(int Y = 0; Y < Height;)
			{
				const int Count = std::min(Rows, Height - Y);
				if(!Read(Y, Count, Stride, pRows.get()) || !Sink(pRows.get(), static_cast<size_t>(Count) * Width))
					return false;
				Y += Count;
			}
			return true;
		});
	}
	catch(const std::bad_alloc &)
	{
		return nullptr;
	}
}

// 工作线程负责读取、解码、缩放与格式转换。只有主线程能发布纹理。
class CBackgroundImageLoadJob final : public IJob
{
	IStorage *m_pStorage;
	std::string m_Path;
	CImageInfo m_Image;
	bool m_Success = false;

public:
	void Run() override;

	CBackgroundImageLoadJob(IStorage *pStorage, const char *pPath) :
		m_pStorage(pStorage),
		m_Path(pPath != nullptr ? pPath : "")
	{
		Abortable(true);
	}

	~CBackgroundImageLoadJob() override { m_Image.Free(); }

	bool Succeeded() const { return m_Success; }
	const std::string &Path() const { return m_Path; }
	CImageInfo &Image() { return m_Image; }
};

#endif
