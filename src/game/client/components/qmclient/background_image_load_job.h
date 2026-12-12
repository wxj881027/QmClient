#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BACKGROUND_IMAGE_LOAD_JOB_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BACKGROUND_IMAGE_LOAD_JOB_H

#include <engine/gfx/image_manipulation.h>
#include <engine/image.h>
#include <engine/shared/jobs.h>
#include <engine/storage.h>

#include <game/client/components/background.h>

#include <memory>
#include <string>

// 界面图片背景在 worker 上读取并解码，完成后由主线程上传纹理。
// 巨图（如 40000x12788 的 LZW TIFF）全尺寸解码需约 9 秒、缩放约 0.8 秒，
// 同步留在主线程会整段冻结菜单；这里只把最终像素交给主线程上传。
// 缩放上限与同步路径共用同一常量（MAX_BACKGROUND_IMAGE_DIMENSION）。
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
	CImageInfo TakeImage() { return std::move(m_Image); }
};

#endif
