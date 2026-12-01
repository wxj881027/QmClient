#ifndef GAME_EDITOR_MAPITEMS_IMAGE_DECODE_JOB_H
#define GAME_EDITOR_MAPITEMS_IMAGE_DECODE_JOB_H

#include <engine/image.h>
#include <engine/shared/jobs.h>

#include <string>
#include <vector>

class IStorage;

// 编辑器大图解码：压缩数据在 worker 内解压并按屏幕渲染上限缩放，
// 主线程只接收完整像素和已缩小的纹理像素，不再承担 1.5GB 级解压。
class CEditorImageDecodeJob final : public IJob
{
public:
	CEditorImageDecodeJob(std::vector<unsigned char> &&vCompressed, size_t Width, size_t Height, int MaxDimension);
	CEditorImageDecodeJob(IStorage *pStorage, const char *pPath, int StorageType, int DataIndex, size_t Width, size_t Height, int MaxDimension);
	~CEditorImageDecodeJob() override;
	void Run() override;

	CImageInfo m_FullImage;
	CImageInfo m_TextureImage;
	bool m_Failed = false;
	bool m_TextureFailed = false;
	int m_MaxDimension;

private:
	bool ReadCompressedMapData();
	bool InflateCompressedData(uint8_t *pOut, size_t OutSize);

	IStorage *m_pStorage = nullptr;
	std::string m_Path;
	int m_StorageType = 0;
	int m_DataIndex = -1;
	std::vector<unsigned char> m_vCompressed;
};

#endif
