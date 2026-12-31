#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_PREVIEW_IMAGE_FILE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_PREVIEW_IMAGE_FILE_H

#include <base/io.h>
#include <base/mem.h>
#include <base/system.h>
#include <base/time.h>

#include <engine/gfx/image_loader.h>
#include <engine/image.h>
#include <engine/storage.h>

// 地图下载失败时（例如 HTTP 404 页面被写进 maps/）文件仍然存在，但
// CMap::Load 一定失败。预览调度先用文件头快速排除这些伪地图，避免每轮
// 可见预算都被坏条目吃掉，也避免把坏文件写进缓存身份。
inline bool QmPreviewMapFileHasDataHeader(IStorage *pStorage, const char *pPath, int64_t MaxBytes = -1)
{
	if(pStorage == nullptr || pPath == nullptr || pPath[0] == '\0')
		return false;
	IOHANDLE File = pStorage->OpenFile(pPath, IOFLAG_READ, IStorage::TYPE_ALL_OR_ABSOLUTE);
	if(File == nullptr)
		return false;
	const int64_t Length = io_length(File);
	char aMagic[4] = {};
	const int Read = io_read(File, aMagic, sizeof(aMagic));
	io_close(File);
	// CDataFileReader 同时接受小端和大端字节序的 magic。
	return (MaxBytes < 0 || (Length > 0 && Length <= MaxBytes)) &&
	       Read == (int)sizeof(aMagic) &&
	       (mem_comp(aMagic, "DATA", sizeof(aMagic)) == 0 || mem_comp(aMagic, "ATAD", sizeof(aMagic)) == 0);
}

// 预览图落盘：先写同目录临时文件再安全替换，避免中断留下半张图。
// 目标目录由调用方保证存在。
inline bool QmWritePreviewImageFile(IStorage *pStorage, const char *pPath, const CImageInfo &Image, bool PreferWebP)
{
	if(pStorage == nullptr || pPath == nullptr || pPath[0] == '\0' || Image.m_pData == nullptr)
		return false;

	CByteBufferWriter Writer;
#if defined(CONF_WEBP)
	const bool Encoded = PreferWebP ? CImageLoader::SaveWebP(Writer, Image) : CImageLoader::SavePng(Writer, Image);
#else
	(void)PreferWebP;
	const bool Encoded = CImageLoader::SavePng(Writer, Image);
#endif
	if(!Encoded || Writer.Size() == 0)
		return false;

	char aTemp[IO_MAX_PATH_LENGTH];
	str_format(aTemp, sizeof(aTemp), "%s.%d.%lld.tmp", pPath, pid(), (long long)time_get_nanoseconds().count());
	IOHANDLE File = pStorage->OpenFile(aTemp, IOFLAG_WRITE | IOFLAG_EXCLUSIVE, IStorage::TYPE_SAVE);
	if(File == nullptr)
		return false;
	const bool Written = io_write(File, Writer.Data(), Writer.Size()) == Writer.Size();
	const bool Closed = io_close(File) == 0;
	if(!Written || !Closed)
	{
		pStorage->RemoveFile(aTemp, IStorage::TYPE_SAVE);
		return false;
	}

	char aBackup[IO_MAX_PATH_LENGTH];
	const bool Replaced = IStorage::ReplaceFileSafely(pStorage, aTemp, pPath, aBackup, sizeof(aBackup));
	if(!Replaced)
		pStorage->RemoveFile(aTemp, IStorage::TYPE_SAVE);
	return Replaced;
}

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_PREVIEW_IMAGE_FILE_H
