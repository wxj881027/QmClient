#include "background.h"

#include "qmclient/background_image_load_job.h"
#include "qmclient/background_map_load_job.h"
#include "qmclient/map_image_stream.h"

#include <base/bytes.h>
#include <base/log.h>
#include <base/math.h>
#include <base/system.h>
#include <base/thread.h>
#include <base/windows.h>

#include <engine/engine.h>
#include <engine/gfx/image_loader.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/graphics.h>
#include <engine/image.h>
#include <engine/map.h>
#include <engine/shared/config.h>
#include <engine/shared/jobs.h>
#include <engine/storage.h>

#include <game/client/components/mapimages.h>
#include <game/client/components/maplayers.h>
#include <game/client/gameclient.h>
#include <game/layers.h>
#include <game/localization.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <exception>
#include <limits>
#include <memory>
#include <string>
#include <type_traits>

#if defined(CONF_FAMILY_WINDOWS)
#if !defined(WINVER) || WINVER < 0x0601
#undef WINVER
#define WINVER 0x0601
#endif
#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0601
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#if !defined(NTDDI_VERSION) || NTDDI_VERSION < 0x06010000
#undef NTDDI_VERSION
#define NTDDI_VERSION 0x06010000
#endif
#pragma push_macro("NOGDI")
#undef NOGDI
#pragma push_macro("NOBITMAP")
#undef NOBITMAP
#define IStorage IWICStorage
#include <windows.h>

#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wincodec.h>
#undef IStorage
#pragma pop_macro("NOBITMAP")
#pragma pop_macro("NOGDI")
#if defined(ERROR)
#undef ERROR
#endif
#endif

#if defined(CONF_VIDEORECORDER)
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/error.h>
#include <libavutil/imgutils.h>
#include <libavutil/mem.h>
#include <libswscale/swscale.h>
}
#endif

namespace
{
#if defined(CONF_VIDEORECORDER)
	constexpr int MAX_BACKGROUND_VIDEO_DIMENSION = 4096;
	constexpr int64_t MAX_BACKGROUND_VIDEO_PIXELS = (int64_t)MAX_BACKGROUND_VIDEO_DIMENSION * (int64_t)MAX_BACKGROUND_VIDEO_DIMENSION;
	constexpr double MAX_BACKGROUND_VIDEO_FPS = 60.0;

	double EffectiveBackgroundVideoFrameInterval(double VideoFrameInterval)
	{
		const int BackgroundVideoFps = std::clamp(g_Config.m_ClBackgroundVideoFps, 1, static_cast<int>(MAX_BACKGROUND_VIDEO_FPS));
		return std::max(VideoFrameInterval, 1.0 / static_cast<double>(BackgroundVideoFps));
	}

	double VideoTime()
	{
		return static_cast<double>(time_get()) / static_cast<double>(time_freq());
	}
#endif

	bool IsPngFileData(const uint8_t *pData, unsigned FileSize)
	{
		static constexpr uint8_t s_aPngSignature[] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
		return FileSize >= std::size(s_aPngSignature) && mem_comp(pData, s_aPngSignature, std::size(s_aPngSignature)) == 0;
	}

	bool IsWebPFileData(const uint8_t *pData, unsigned FileSize)
	{
		static constexpr uint8_t s_aRiffSignature[] = {'R', 'I', 'F', 'F'};
		static constexpr uint8_t s_aWebPSignature[] = {'W', 'E', 'B', 'P'};
		return FileSize >= 12 &&
		       mem_comp(pData, s_aRiffSignature, std::size(s_aRiffSignature)) == 0 &&
		       mem_comp(pData + 8, s_aWebPSignature, std::size(s_aWebPSignature)) == 0;
	}

	bool IsJpegFileData(const uint8_t *pData, unsigned DataSize)
	{
		return DataSize >= 3 && pData[0] == 0xff && pData[1] == 0xd8 && pData[2] == 0xff;
	}

	bool IsBmpFileData(const uint8_t *pData, unsigned DataSize)
	{
		return DataSize >= 2 && pData[0] == 'B' && pData[1] == 'M';
	}

	bool IsTgaFileData(const uint8_t *pData, unsigned DataSize)
	{
		if(DataSize < 18)
			return false;

		const uint8_t ImageType = pData[2];
		const int Width = pData[12] | (pData[13] << 8);
		const int Height = pData[14] | (pData[15] << 8);
		const uint8_t PixelDepth = pData[16];
		const bool SupportedType = ImageType == 2 || ImageType == 3 || ImageType == 10 || ImageType == 11;
		const bool SupportedDepth = PixelDepth == 8 || PixelDepth == 15 || PixelDepth == 16 || PixelDepth == 24 || PixelDepth == 32;
		return SupportedType && Width > 0 && Height > 0 && SupportedDepth;
	}

	bool IsTiffFileData(const uint8_t *pData, unsigned DataSize)
	{
		static constexpr uint8_t s_aLittleEndianSignature[] = {'I', 'I', 42, 0};
		static constexpr uint8_t s_aBigEndianSignature[] = {'M', 'M', 0, 42};
		return DataSize >= 4 &&
		       (mem_comp(pData, s_aLittleEndianSignature, std::size(s_aLittleEndianSignature)) == 0 ||
			       mem_comp(pData, s_aBigEndianSignature, std::size(s_aBigEndianSignature)) == 0);
	}

	bool IsGifFileData(const uint8_t *pData, unsigned DataSize)
	{
		static constexpr uint8_t s_aGif87Signature[] = {'G', 'I', 'F', '8', '7', 'a'};
		static constexpr uint8_t s_aGif89Signature[] = {'G', 'I', 'F', '8', '9', 'a'};
		return DataSize >= 6 &&
		       (mem_comp(pData, s_aGif87Signature, std::size(s_aGif87Signature)) == 0 ||
			       mem_comp(pData, s_aGif89Signature, std::size(s_aGif89Signature)) == 0);
	}

#if defined(CONF_VIDEORECORDER)
	const char *FfmpegErrorText(int Error, char *pBuffer, int BufferSize)
	{
		if(BufferSize <= 0)
			return "";
		if(Error >= 0)
		{
			str_format(pBuffer, BufferSize, "ok(%d)", Error);
			return pBuffer;
		}
		av_strerror(Error, pBuffer, BufferSize);
		return pBuffer;
	}

	AVCodecID FfmpegImageCodecIdFromData(const uint8_t *pData, unsigned DataSize)
	{
		if(IsJpegFileData(pData, DataSize))
			return AV_CODEC_ID_MJPEG;
		if(IsBmpFileData(pData, DataSize))
			return AV_CODEC_ID_BMP;
		if(IsTgaFileData(pData, DataSize))
			return AV_CODEC_ID_TARGA;
		if(IsTiffFileData(pData, DataSize))
			return AV_CODEC_ID_TIFF;
		if(IsGifFileData(pData, DataSize))
			return AV_CODEC_ID_GIF;
		return AV_CODEC_ID_NONE;
	}

	const AVInputFormat *FfmpegInputFormatFromName(const char *pName)
	{
		if(pName == nullptr)
			return nullptr;
		if(str_endswith_nocase(pName, ".mp4") || str_endswith_nocase(pName, ".mov"))
			return av_find_input_format("mov");
		if(str_endswith_nocase(pName, ".webm") || str_endswith_nocase(pName, ".mkv"))
			return av_find_input_format("matroska");
		return nullptr;
	}

	AVCodecID FfmpegImageCodecIdFromName(const char *pName)
	{
		if(pName == nullptr)
			return AV_CODEC_ID_NONE;
		if(str_endswith_nocase(pName, ".jpg") || str_endswith_nocase(pName, ".jpeg") || str_endswith_nocase(pName, ".jfif"))
			return AV_CODEC_ID_MJPEG;
		if(str_endswith_nocase(pName, ".bmp"))
			return AV_CODEC_ID_BMP;
		if(str_endswith_nocase(pName, ".tga"))
			return AV_CODEC_ID_TARGA;
		if(str_endswith_nocase(pName, ".tif") || str_endswith_nocase(pName, ".tiff"))
			return AV_CODEC_ID_TIFF;
		if(str_endswith_nocase(pName, ".gif"))
			return AV_CODEC_ID_GIF;
		return AV_CODEC_ID_NONE;
	}
#endif

	bool TryMigrateLegacyEntityBgMapPath(IStorage *pStorage, const char *pManagedPath)
	{
		if(pStorage == nullptr || pManagedPath == nullptr || !str_endswith_nocase(pManagedPath, ".map"))
			return false;
		if(pStorage->FileExists(pManagedPath, IStorage::TYPE_ALL))
			return true;

		char aLegacyPath[IO_MAX_PATH_LENGTH];
		str_copy(aLegacyPath, pManagedPath, sizeof(aLegacyPath));
		aLegacyPath[str_length(aLegacyPath) - 4] = '\0';

		for(const char *pExtension : BACKGROUND_IMAGE_EXTENSIONS)
		{
			char aCandidatePath[IO_MAX_PATH_LENGTH];
			str_format(aCandidatePath, sizeof(aCandidatePath), "%s%s", aLegacyPath, pExtension);
			if(pStorage->FileExists(aCandidatePath, IStorage::TYPE_SAVE))
			{
				if(pStorage->RenameFile(aCandidatePath, pManagedPath, IStorage::TYPE_SAVE))
					return true;
			}
		}

		return pStorage->FileExists(pManagedPath, IStorage::TYPE_ALL);
	}

	void ResolveBackgroundEntitiesStoragePath(IStorage *pStorage, const char *pBackgroundEntities, const char *pDefaultExtension, char *pOut, int OutSize)
	{
		if(OutSize <= 0)
			return;
		pOut[0] = '\0';
		if(pBackgroundEntities == nullptr || pBackgroundEntities[0] == '\0')
			return;

		const char *pExtension = FindBackgroundFileExtension(pBackgroundEntities);
		if(pExtension == nullptr)
			pExtension = pDefaultExtension;
		if(str_startswith_nocase(pBackgroundEntities, "entity_bg/"))
		{
			char aManagedPath[IO_MAX_PATH_LENGTH];
			char aMapPath[IO_MAX_PATH_LENGTH];
			str_format(aManagedPath, sizeof(aManagedPath), "assets/%s%s", pBackgroundEntities, str_endswith_nocase(pBackgroundEntities, pExtension) ? "" : pExtension);
			str_format(aMapPath, sizeof(aMapPath), "maps/%s%s", pBackgroundEntities, str_endswith_nocase(pBackgroundEntities, pExtension) ? "" : pExtension);

			const bool IsMapFile = str_comp_nocase(pExtension, ".map") == 0;
			const bool ManagedExists = pStorage != nullptr && (IsMapFile ? TryMigrateLegacyEntityBgMapPath(pStorage, aManagedPath) : pStorage->FileExists(aManagedPath, IStorage::TYPE_ALL));
			const bool MapExists = pStorage != nullptr && pStorage->FileExists(aMapPath, IStorage::TYPE_ALL);
			if(ManagedExists || !MapExists)
				str_copy(pOut, aManagedPath, OutSize);
			else
				str_copy(pOut, aMapPath, OutSize);
		}
		else
		{
			str_format(pOut, OutSize, "maps/%s%s", pBackgroundEntities, str_endswith_nocase(pBackgroundEntities, pExtension) ? "" : pExtension);
		}
	}

#if defined(CONF_VIDEORECORDER)
	int ReadVideoFilePacket(void *pOpaque, uint8_t *pBuffer, int BufferSize)
	{
		if(pOpaque == nullptr || pBuffer == nullptr || BufferSize <= 0)
			return AVERROR(EINVAL);

		const unsigned ReadSize = io_read(static_cast<IOHANDLE>(pOpaque), pBuffer, BufferSize);
		return ReadSize > 0 ? (int)ReadSize : AVERROR_EOF;
	}

	int64_t SeekVideoFile(void *pOpaque, int64_t Offset, int Whence)
	{
		if(pOpaque == nullptr)
			return AVERROR(EINVAL);

		if(Whence == AVSEEK_SIZE)
		{
			IOHANDLE File = static_cast<IOHANDLE>(pOpaque);
			const int64_t CurrentPosition = io_tell(File);
			if(CurrentPosition < 0 || io_seek(File, 0, IOSEEK_END) != 0)
				return AVERROR(EIO);
			const int64_t Length = io_tell(File);
			if(io_seek(File, CurrentPosition, IOSEEK_START) != 0)
				return AVERROR(EIO);
			return Length >= 0 ? Length : AVERROR(EIO);
		}

		Whence &= ~AVSEEK_FORCE;
		ESeekOrigin Origin;
		switch(Whence)
		{
		case SEEK_SET:
			Origin = IOSEEK_START;
			break;
		case SEEK_CUR:
			Origin = IOSEEK_CUR;
			break;
		case SEEK_END:
			Origin = IOSEEK_END;
			break;
		default:
			return AVERROR(EINVAL);
		}
		if(io_seek(static_cast<IOHANDLE>(pOpaque), Offset, Origin) != 0)
			return AVERROR(EIO);
		return io_tell(static_cast<IOHANDLE>(pOpaque));
	}
#endif

#if defined(CONF_FAMILY_WINDOWS)
	void ReleaseWicObject(IUnknown *pObject)
	{
		if(pObject != nullptr)
			pObject->Release();
	}

	bool LoadBackgroundWicImageData(const void *pData, unsigned DataSize, const char *pContextName, CImageInfo &Image, const IJob *pJob, bool *pDefer)
	{
		if(pData == nullptr || DataSize == 0)
			return false;

		IWICImagingFactory *pFactory = nullptr;
		IWICStream *pStream = nullptr;
		IWICBitmapDecoder *pDecoder = nullptr;
		IWICBitmapFrameDecode *pFrame = nullptr;
		IWICFormatConverter *pConverter = nullptr;
		uint8_t *pImageData = nullptr;
		UINT Width = 0;
		UINT Height = 0;
		HRESULT Result = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pFactory));
		if(SUCCEEDED(Result))
			Result = pFactory->CreateStream(&pStream);
		if(SUCCEEDED(Result))
			Result = pStream->InitializeFromMemory(static_cast<BYTE *>(const_cast<void *>(pData)), DataSize);
		if(SUCCEEDED(Result))
			Result = pFactory->CreateDecoderFromStream(pStream, nullptr, WICDecodeMetadataCacheOnLoad, &pDecoder);
		if(SUCCEEDED(Result))
			Result = pDecoder->GetFrame(0, &pFrame);
		if(SUCCEEDED(Result))
			Result = pFrame->GetSize(&Width, &Height);
		if(SUCCEEDED(Result) && (Width == 0 || Height == 0 || Width > std::numeric_limits<int>::max() / 4 || Height > std::numeric_limits<int>::max()))
			Result = E_INVALIDARG;
		if(SUCCEEDED(Result) && pDefer && BackgroundImageShouldLoadAsync(DataSize, Width, Height))
		{
			// 压缩率高的 TIFF 和 JPEG 从文件长度看不出解码成本，此时还没有分配像素。
			*pDefer = true;
			Result = E_ABORT;
		}
		if(SUCCEEDED(Result))
			Result = pFactory->CreateFormatConverter(&pConverter);
		if(SUCCEEDED(Result))
			Result = pConverter->Initialize(pFrame, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
		const auto Cancelled = [pJob] { return pJob && pJob->State() == IJob::STATE_ABORTED; };
		if(SUCCEEDED(Result) && pJob)
		{
			CImageInfo Source;
			Source.m_Width = Width;
			Source.m_Height = Height;
			int NewWidth, NewHeight;
			if(MapImageStream::ResizeDimensions(Source, MAX_BACKGROUND_IMAGE_DIMENSION, NewWidth, NewHeight))
			{
				pImageData = ResizeBackgroundRgbaRows(static_cast<int>(Width), static_cast<int>(Height), NewWidth, NewHeight,
					[&](int Y, int Rows, int Stride, uint8_t *pRows) {
						if(Cancelled())
							return false;
						const WICRect Rect = {0, Y, static_cast<int>(Width), Rows};
						Result = pConverter->CopyPixels(&Rect, Stride, Rows * Stride, pRows);
						return SUCCEEDED(Result) && !Cancelled();
					});
				if(pImageData)
				{
					Width = NewWidth;
					Height = NewHeight;
				}
				else if(FAILED(Result) && !Cancelled())
				{
					// 个别解码器不支持分区读，保留原来的整图回退。
					Result = S_OK;
				}
				else
					Result = E_OUTOFMEMORY;
			}
		}
		if(SUCCEEDED(Result) && !pImageData && !Cancelled())
		{
			const uint64_t ImageSize = static_cast<uint64_t>(Width) * Height * 4;
			if(ImageSize > std::numeric_limits<UINT>::max())
				Result = E_INVALIDARG;
			else
			{
				pImageData = static_cast<uint8_t *>(malloc(static_cast<size_t>(ImageSize)));
				Result = pImageData ? pConverter->CopyPixels(nullptr, Width * 4, static_cast<UINT>(ImageSize), pImageData) : E_OUTOFMEMORY;
			}
		}

		ReleaseWicObject(pConverter);
		ReleaseWicObject(pFrame);
		ReleaseWicObject(pDecoder);
		ReleaseWicObject(pStream);
		ReleaseWicObject(pFactory);

		if(Cancelled() || (pDefer && *pDefer))
		{
			free(pImageData);
			return false;
		}
		if(FAILED(Result))
		{
			log_warn("background/image", "Could not decode image with WIC '%s': error=0x%08x text='%s' data_size=%u width=%u height=%u",
				pContextName,
				(unsigned)Result,
				windows_format_system_message(Result).c_str(),
				DataSize,
				Width,
				Height);
			free(pImageData);
			return false;
		}

		Image.m_Width = Width;
		Image.m_Height = Height;
		Image.m_Format = CImageInfo::FORMAT_RGBA;
		Image.m_pData = pImageData;
		return true;
	}

#if defined(CONF_VIDEORECORDER)
	bool CopyMediaFoundationRgb32ToRgba(const uint8_t *pSourceData, ptrdiff_t SourceStride, int Width, int Height, std::vector<uint8_t> &vDest, const CBackgroundVideoPlayback &Playback)
	{
		if(pSourceData == nullptr || Width <= 0 || Height <= 0 || SourceStride == 0)
			return false;
		if((size_t)Width > std::numeric_limits<size_t>::max() / (size_t)Height / 4)
			return false;
		const size_t RequiredSize = (size_t)Width * (size_t)Height * 4;
		if(vDest.size() < RequiredSize)
			return false;
		if(SourceStride > 0 && (size_t)SourceStride < (size_t)Width * 4)
			return false;
		if(SourceStride < 0 && (size_t)-SourceStride < (size_t)Width * 4)
			return false;

		for(int y = 0; y < Height; ++y)
		{
			if((y % 32) == 0 && Playback.Stopped())
				return false;
			const uint8_t *pSrc = pSourceData + (ptrdiff_t)y * SourceStride;
			uint32_t *pDst = reinterpret_cast<uint32_t *>(vDest.data() + (size_t)y * (size_t)Width * 4);
			for(int x = 0; x < Width; ++x)
			{
				const uint32_t Blue = pSrc[x * 4 + 0];
				const uint32_t Green = pSrc[x * 4 + 1];
				const uint32_t Red = pSrc[x * 4 + 2];
				pDst[x] = Red | (Green << 8) | (Blue << 16) | 0xff000000u;
			}
		}
		return true;
	}
#endif
#endif

#if defined(CONF_VIDEORECORDER)
	bool LoadBackgroundFfmpegImageData(const uint8_t *pData, unsigned DataSize, const char *pContextName, AVCodecID CodecId, CImageInfo &Image)
	{
		if(pData == nullptr || DataSize == 0 || DataSize > (unsigned)std::numeric_limits<int>::max() || CodecId == AV_CODEC_ID_NONE)
		{
			log_warn("background/image", "Invalid FFmpeg image input for '%s': data=%p size=%u codec=%d", pContextName, pData, DataSize, (int)CodecId);
			return false;
		}

		const AVCodec *pCodec = avcodec_find_decoder(CodecId);
		if(pCodec == nullptr)
		{
			log_warn("background/image", "No FFmpeg decoder for image '%s': codec=%d", pContextName, (int)CodecId);
			return false;
		}

		AVCodecContext *pCodecContext = avcodec_alloc_context3(pCodec);
		AVPacket *pPacket = av_packet_alloc();
		AVFrame *pFrame = av_frame_alloc();
		AVFrame *pRgbaFrame = av_frame_alloc();
		SwsContext *pSwsContext = nullptr;
		uint8_t *pImageData = nullptr;
		int CodecOpenResult = AVERROR(ENOMEM);
		int PacketAllocResult = AVERROR(ENOMEM);
		int SendPacketResult = AVERROR(EINVAL);
		int FirstReceiveResult = AVERROR(EINVAL);
		int FlushResult = 0;
		int FlushReceiveResult = AVERROR(EINVAL);
		int FillArrayResult = AVERROR(EINVAL);
		int ScaleResult = 0;
		bool Success = false;
		bool ReceivedFrame = false;

		if(pCodecContext != nullptr && pPacket != nullptr && pFrame != nullptr && pRgbaFrame != nullptr)
		{
			CodecOpenResult = avcodec_open2(pCodecContext, pCodec, nullptr);
			if(CodecOpenResult >= 0)
			{
				PacketAllocResult = av_new_packet(pPacket, (int)DataSize);
				if(PacketAllocResult >= 0)
				{
					mem_copy(pPacket->data, pData, DataSize);
					SendPacketResult = avcodec_send_packet(pCodecContext, pPacket);
					if(SendPacketResult >= 0)
					{
						FirstReceiveResult = avcodec_receive_frame(pCodecContext, pFrame);
						if(FirstReceiveResult == AVERROR(EAGAIN))
						{
							FlushResult = avcodec_send_packet(pCodecContext, nullptr);
							FlushReceiveResult = avcodec_receive_frame(pCodecContext, pFrame);
						}
						ReceivedFrame = FirstReceiveResult >= 0 || FlushReceiveResult >= 0;
					}
					av_packet_unref(pPacket);
				}
			}
			if(ReceivedFrame)
			{
				const int ImageWidth = pFrame->width;
				const int ImageHeight = pFrame->height;
				const AVPixelFormat SourceFormat = pFrame->format == AV_PIX_FMT_NONE ? pCodecContext->pix_fmt : (AVPixelFormat)pFrame->format;
				if(ImageWidth > 0 && ImageHeight > 0 && SourceFormat != AV_PIX_FMT_NONE)
				{
					const size_t PixelSize = CImageInfo::PixelSize(CImageInfo::FORMAT_RGBA);
					if((size_t)ImageWidth <= std::numeric_limits<size_t>::max() / (size_t)ImageHeight / PixelSize)
					{
						const size_t ImageSize = (size_t)ImageWidth * (size_t)ImageHeight * PixelSize;
						pImageData = static_cast<uint8_t *>(malloc(ImageSize));
						if(pImageData != nullptr &&
							(FillArrayResult = av_image_fill_arrays(pRgbaFrame->data, pRgbaFrame->linesize, pImageData, AV_PIX_FMT_RGBA, ImageWidth, ImageHeight, 1)) >= 0)
						{
							pSwsContext = sws_getContext(ImageWidth, ImageHeight, SourceFormat, ImageWidth, ImageHeight, AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr, nullptr);
							if(pSwsContext != nullptr && (ScaleResult = sws_scale(pSwsContext, pFrame->data, pFrame->linesize, 0, ImageHeight, pRgbaFrame->data, pRgbaFrame->linesize)) > 0)
							{
								Image.m_Width = (size_t)ImageWidth;
								Image.m_Height = (size_t)ImageHeight;
								Image.m_Format = CImageInfo::FORMAT_RGBA;
								Image.m_pData = pImageData;
								pImageData = nullptr;
								Success = true;
							}
						}
					}
				}
			}
		}

		if(!Success)
		{
			char aCodecOpenError[AV_ERROR_MAX_STRING_SIZE];
			char aPacketAllocError[AV_ERROR_MAX_STRING_SIZE];
			char aSendPacketError[AV_ERROR_MAX_STRING_SIZE];
			char aFirstReceiveError[AV_ERROR_MAX_STRING_SIZE];
			char aFlushError[AV_ERROR_MAX_STRING_SIZE];
			char aFlushReceiveError[AV_ERROR_MAX_STRING_SIZE];
			char aFillArrayError[AV_ERROR_MAX_STRING_SIZE];
			log_warn("background/image", "Could not decode image '%s': codec=%d codec_name=%s data_size=%u alloc_ctx=%d alloc_packet=%d alloc_frame=%d alloc_rgba=%d open=%s packet=%s send=%s receive=%s flush=%s flush_receive=%s received=%d frame=%dx%d frame_format=%d fill=%s sws=%d scale=%d",
				pContextName,
				(int)CodecId,
				pCodec != nullptr && pCodec->name != nullptr ? pCodec->name : "(none)",
				DataSize,
				pCodecContext != nullptr,
				pPacket != nullptr,
				pFrame != nullptr,
				pRgbaFrame != nullptr,
				FfmpegErrorText(CodecOpenResult, aCodecOpenError, sizeof(aCodecOpenError)),
				FfmpegErrorText(PacketAllocResult, aPacketAllocError, sizeof(aPacketAllocError)),
				FfmpegErrorText(SendPacketResult, aSendPacketError, sizeof(aSendPacketError)),
				FfmpegErrorText(FirstReceiveResult, aFirstReceiveError, sizeof(aFirstReceiveError)),
				FfmpegErrorText(FlushResult, aFlushError, sizeof(aFlushError)),
				FfmpegErrorText(FlushReceiveResult, aFlushReceiveError, sizeof(aFlushReceiveError)),
				ReceivedFrame,
				pFrame != nullptr ? pFrame->width : 0,
				pFrame != nullptr ? pFrame->height : 0,
				pFrame != nullptr ? pFrame->format : AV_PIX_FMT_NONE,
				FfmpegErrorText(FillArrayResult, aFillArrayError, sizeof(aFillArrayError)),
				pSwsContext != nullptr,
				ScaleResult);
			free(pImageData);
		}
		if(pSwsContext != nullptr)
			sws_freeContext(pSwsContext);
		if(pRgbaFrame != nullptr)
			av_frame_free(&pRgbaFrame);
		if(pFrame != nullptr)
			av_frame_free(&pFrame);
		if(pPacket != nullptr)
			av_packet_free(&pPacket);
		if(pCodecContext != nullptr)
			avcodec_free_context(&pCodecContext);
		return Success;
	}
#endif
}

static bool DecodeBackgroundImage(const void *pData, unsigned DataSize, const char *pContextName, CImageInfo &Image, [[maybe_unused]] const IJob *pJob, [[maybe_unused]] bool *pDefer)
{
	if(pData == nullptr || DataSize == 0)
		return false;

	const uint8_t *pImageData = static_cast<const uint8_t *>(pData);
	if(IsPngFileData(pImageData, DataSize))
		return CImageLoader::LoadPng(pData, DataSize, pContextName, Image);
	if(IsWebPFileData(pImageData, DataSize))
		return CImageLoader::LoadWebP(pData, DataSize, pContextName, Image);
#if defined(CONF_FAMILY_WINDOWS)
	if(IsJpegFileData(pImageData, DataSize) || IsBmpFileData(pImageData, DataSize) || IsTiffFileData(pImageData, DataSize) || IsGifFileData(pImageData, DataSize))
		return LoadBackgroundWicImageData(pData, DataSize, pContextName, Image, pJob, pDefer);
#endif
#if defined(CONF_VIDEORECORDER)
	AVCodecID CodecId = FfmpegImageCodecIdFromData(pImageData, DataSize);
	if(CodecId == AV_CODEC_ID_NONE)
		CodecId = FfmpegImageCodecIdFromName(pContextName);
	if(CodecId != AV_CODEC_ID_NONE)
		return LoadBackgroundFfmpegImageData(pImageData, DataSize, pContextName, CodecId, Image);
#endif
	if(CImageLoader::LoadPng(pData, DataSize, pContextName, Image) ||
		CImageLoader::LoadWebP(pData, DataSize, pContextName, Image))
		return true;
	return false;
}

bool LoadBackgroundImageData(const void *pData, unsigned DataSize, const char *pContextName, CImageInfo &Image)
{
	// 主题图标有独立的缩放目标，必须保留原始尺寸供其直接采样。
	return DecodeBackgroundImage(pData, DataSize, pContextName, Image, nullptr, nullptr);
}

bool LoadBackgroundImageFile(IStorage *pStorage, const char *pPath, CImageInfo &Image, const IJob *pJob, bool *pDefer)
{
	if(pDefer)
		*pDefer = false;
	if(!pStorage || !pPath || !pPath[0])
		return false;

	const auto Cancelled = [pJob] { return pJob && pJob->State() == IJob::STATE_ABORTED; };
	{
		const std::unique_ptr<std::remove_pointer_t<IOHANDLE>, decltype(&io_close)> pFile(pStorage->OpenFile(pPath, IOFLAG_READ, IStorage::TYPE_ALL), io_close);
		if(!pFile)
			return false;
		const int64_t Size = io_length(pFile.get());
		if(Size <= 0 || Size > std::numeric_limits<unsigned>::max() || Cancelled())
			return false;
		const unsigned FileSize = static_cast<unsigned>(Size);
		const std::unique_ptr<uint8_t, decltype(&free)> pBytes(static_cast<uint8_t *>(malloc(FileSize)), free);
		if(!pBytes)
			return false;
		for(unsigned Offset = 0; Offset < FileSize;)
		{
			const unsigned Count = std::min(FileSize - Offset, 1024u * 1024u);
			if(Cancelled() || io_read(pFile.get(), pBytes.get() + Offset, Count) != Count)
				return false;
			Offset += Count;
		}
		if(Cancelled() || !DecodeBackgroundImage(pBytes.get(), FileSize, pPath, Image, pJob, pDefer))
			return false;
	}

	// 先释放压缩文件。已经在解码过程中完成缩放的图像无需再次采样。
	if(Cancelled() || !Image.m_pData || !Image.m_Width || !Image.m_Height ||
		Image.m_Width > std::numeric_limits<int>::max() || Image.m_Height > std::numeric_limits<int>::max())
		return false;
	int Width, Height;
	if(MapImageStream::ResizeDimensions(Image, MAX_BACKGROUND_IMAGE_DIMENSION, Width, Height))
	{
		if(pJob)
			MapImageStream::Resize(*pJob, Image, Width, Height);
		else
			ResizeImage(Image, Width, Height);
		if(Image.m_Width != static_cast<size_t>(Width) || Image.m_Height != static_cast<size_t>(Height))
			return false;
	}
	return !Cancelled() && Image.m_pData;
}

CBackground::CBackground(ERenderType MapType, bool OnlineOnly) :
	CMapLayers(MapType, OnlineOnly)
{
	m_pLayers = new CLayers;
	m_pBackgroundLayers = m_pLayers;
	m_pImages = new CMapImages;
	m_pBackgroundImages = m_pImages;
	m_Loaded = false;
	m_ImageBackground = false;
	m_aMapName[0] = '\0';
	m_BackgroundTexture.Invalidate();
}

CBackground::~CBackground()
{
	CancelImageBackgroundLoad();
	CancelMapBackgroundLoad();
	ClearImageBackground(false);
	ClearVideoBackground(false);
	delete m_pBackgroundLayers;
	delete m_pBackgroundImages;
}

CBackgroundEngineMap *CBackground::CreateBGMap()
{
	return new CBackgroundEngineMap;
}

void CBackground::ClearImageBackground(bool UnloadTexture)
{
	if(UnloadTexture && m_BackgroundTexture.IsValid())
		Graphics()->UnloadTexture(&m_BackgroundTexture);
	m_BackgroundTexture.Invalidate();
	m_ImageBackground = false;
	CancelImageBackgroundLoad();
}

bool CBackground::BackgroundImageShouldLoadAsync(IStorage *pStorage, const char *pPath) const
{
	if(pStorage == nullptr || pPath == nullptr)
		return false;
	IOHANDLE File = pStorage->OpenFile(pPath, IOFLAG_READ, IStorage::TYPE_ALL);
	if(!File)
		return false;
	const int64_t Size = io_length(File);
	uint8_t aHeader[24];
	const unsigned Read = ::BackgroundImageShouldLoadAsync(Size) ? 0 : io_read(File, aHeader, sizeof(aHeader));
	io_close(File);
	if(Read == sizeof(aHeader) && IsPngFileData(aHeader, Read))
		return ::BackgroundImageShouldLoadAsync(Size, bytes_be_to_uint(aHeader + 16), bytes_be_to_uint(aHeader + 20));
	return ::BackgroundImageShouldLoadAsync(Size);
}

bool CBackground::LoadImageBackground(const char *pPath)
{
	if(BackgroundImageShouldLoadAsync(Storage(), pPath))
		return BeginImageBackgroundLoad(pPath);
	ClearVideoBackground();
	ClearImageBackground();
	CImageInfo Image;
	bool Defer;
	if(!LoadBackgroundImageFile(Storage(), pPath, Image, nullptr, &Defer))
	{
		Image.Free();
		return Defer && BeginImageBackgroundLoad(pPath);
	}

	m_BackgroundTexture = Graphics()->LoadTextureRawMove(Image, IGraphics::TEXLOAD_NO_MIPMAPS, pPath);
	if(!m_BackgroundTexture.IsValid() || m_BackgroundTexture.IsNullTexture())
	{
		m_BackgroundTexture.Invalidate();
		return false;
	}
	str_copy(m_aImagePath, pPath);
	m_ImageBackground = true;
	m_Loaded = true;
	return true;
}

bool CBackground::BeginImageBackgroundLoad(const char *pPath)
{
	// 大图走 worker 解码，主线程不冻结；实际纹理在 AdvanceImageBackgroundLoad 中上传。
	try
	{
		auto pJob = std::make_shared<CBackgroundImageLoadJob>(Storage(), pPath);
		if(!Engine()->TryAddJob(pJob))
			return false;
		ClearVideoBackground();
		ClearImageBackground();
		m_Loaded = false;
		m_pBackgroundImageLoadJob = std::move(pJob);
		m_ImageUploadRetries = 0;
		return true;
	}
	catch(const std::bad_alloc &)
	{
		return false;
	}
	catch(const std::length_error &)
	{
		return false;
	}
}

void CBackground::CancelImageBackgroundLoad()
{
	if(m_pBackgroundImageLoadJob)
	{
		m_pBackgroundImageLoadJob->Abort();
		m_pBackgroundImageLoadJob.reset();
	}
}

bool CBackground::AdvanceImageBackgroundLoad()
{
	if(!m_pBackgroundImageLoadJob)
		return true;
	const IJob::EJobState State = m_pBackgroundImageLoadJob->State();
	if(State == IJob::STATE_QUEUED || State == IJob::STATE_RUNNING)
		return false;
	auto pJob = std::move(m_pBackgroundImageLoadJob);
	if(State != IJob::STATE_DONE || !pJob->Succeeded())
	{
		log_error("background/image", "Could not load image background '%s'.", pJob->Path().c_str());
		return true;
	}

	SGraphicsUploadRelease Release{};
	if(!Graphics()->TryLoadTextureRawMoveOwned(pJob->Image(), IGraphics::TEXLOAD_NO_MIPMAPS, pJob->Path().c_str(), Release, m_BackgroundTexture))
	{
		// 命令未接管时保留原图，持续拒绝或旧后端不支持时再走原有上传入口。
		if(++m_ImageUploadRetries <= 2)
		{
			m_pBackgroundImageLoadJob = std::move(pJob);
			return false;
		}
		m_BackgroundTexture = Graphics()->LoadTextureRawMove(pJob->Image(), IGraphics::TEXLOAD_NO_MIPMAPS, pJob->Path().c_str());
	}
	if(!m_BackgroundTexture.IsValid() || m_BackgroundTexture.IsNullTexture())
	{
		m_BackgroundTexture.Invalidate();
		log_error("background/image", "Could not upload image background '%s'.", pJob->Path().c_str());
		return true;
	}
	str_copy(m_aImagePath, pJob->Path().c_str());
	m_ImageBackground = true;
	m_Loaded = true;
	return true;
}

void CBackground::ClearVideoBackground(bool UnloadTexture)
{
#if defined(CONF_VIDEORECORDER)
	// 先请求中断取包并唤醒等待空槽或暂停的线程，退出后才能释放解码器和像素。
	m_VideoPlayback.Stop();
	if(m_pVideoThread)
	{
		thread_wait(m_pVideoThread);
		m_pVideoThread = nullptr;
	}
	m_VideoPlayback.ReleaseAfterJoin();
	if(m_pVideoPacket != nullptr)
		av_packet_free(&m_pVideoPacket);
	if(m_pVideoFrame != nullptr)
		av_frame_free(&m_pVideoFrame);
	if(m_pVideoSwsContext != nullptr)
	{
		sws_freeContext(m_pVideoSwsContext);
		m_pVideoSwsContext = nullptr;
	}
	if(m_pVideoCodecContext != nullptr)
		avcodec_free_context(&m_pVideoCodecContext);
	if(m_pVideoFormatContext != nullptr)
		avformat_close_input(&m_pVideoFormatContext);
	if(m_pVideoIoContext != nullptr)
	{
		// 自定义 AVIO 的缓冲可能被 FFmpeg 替换，关闭输入后释放当前指针。
		av_freep(&m_pVideoIoContext->buffer);
		avio_context_free(&m_pVideoIoContext);
	}
	if(m_VideoFile != nullptr)
		io_close(m_VideoFile);

	m_VideoStreamIndex = -1;
	m_VideoFile = nullptr;
	m_VideoDraining = false;
	m_VideoTimeline = {};
	m_VideoDuration = 0.0;
	m_VideoFrameInterval = 1.0 / 30.0;
	m_VideoWidth = 0;
	m_VideoHeight = 0;
	m_VideoFrameBuffer = {};
#endif
#if defined(CONF_FAMILY_WINDOWS) && defined(CONF_VIDEORECORDER)
	if(m_pMfSourceReader != nullptr)
		m_pMfSourceReader->Release();
	m_pMfSourceReader = nullptr;
	m_MfVideoBackground = false;
	if(m_MfStarted)
	{
		MFShutdown();
		m_MfStarted = false;
	}
#endif

	if(UnloadTexture && m_BackgroundTexture.IsValid())
		Graphics()->UnloadTexture(&m_BackgroundTexture);
	m_BackgroundTexture.Invalidate();
	m_VideoBackground = false;
}

#if defined(CONF_FAMILY_WINDOWS) && defined(CONF_VIDEORECORDER)
bool CBackground::LoadMediaFoundationVideoBackground(const char *pPath)
{
	char aFullPath[IO_MAX_PATH_LENGTH];
	IOHANDLE File = Storage()->OpenFile(pPath, IOFLAG_READ, IStorage::TYPE_ALL, aFullPath, sizeof(aFullPath));
	if(File == nullptr)
		return false;
	const int64_t VideoFileSize = io_length(File);
	io_close(File);

	HRESULT Result = MFStartup(MF_VERSION, MFSTARTUP_LITE);
	if(FAILED(Result))
	{
		log_warn("background/video-mf", "MFStartup failed for '%s': error=0x%08x text='%s'", pPath, (unsigned)Result, windows_format_system_message(Result).c_str());
		return false;
	}
	m_MfStarted = true;

	const std::wstring WidePath = windows_utf8_to_wide(aFullPath);
	IMFAttributes *pAttributes = nullptr;
	Result = MFCreateAttributes(&pAttributes, 1);
	if(SUCCEEDED(Result))
		Result = pAttributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
	if(FAILED(Result))
	{
		ReleaseWicObject(pAttributes);
		log_warn("background/video-mf", "Could not create source reader attributes for '%s': error=0x%08x text='%s' full_path='%s'",
			pPath,
			(unsigned)Result,
			windows_format_system_message(Result).c_str(),
			aFullPath);
		return false;
	}
	Result = MFCreateSourceReaderFromURL(WidePath.c_str(), pAttributes, &m_pMfSourceReader);
	ReleaseWicObject(pAttributes);
	if(FAILED(Result))
	{
		log_warn("background/video-mf", "Could not create source reader for '%s': error=0x%08x text='%s' full_path='%s' file_size=%lld",
			pPath,
			(unsigned)Result,
			windows_format_system_message(Result).c_str(),
			aFullPath,
			(long long)VideoFileSize);
		return false;
	}

	// 这里仅消费第一路视频。取消选择其余流，避免读取器为未消费的样本持续缓存。
	Result = m_pMfSourceReader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE);
	if(SUCCEEDED(Result))
		Result = m_pMfSourceReader->SetStreamSelection(MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE);
	if(FAILED(Result))
	{
		log_warn("background/video-mf", "Could not select the video stream for '%s': error=0x%08x", pPath, (unsigned)Result);
		return false;
	}

	IMFMediaType *pMediaType = nullptr;
	Result = MFCreateMediaType(&pMediaType);
	if(SUCCEEDED(Result))
		Result = pMediaType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
	if(SUCCEEDED(Result))
		Result = pMediaType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
	if(SUCCEEDED(Result))
		Result = m_pMfSourceReader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, pMediaType);
	ReleaseWicObject(pMediaType);
	if(FAILED(Result))
	{
		log_warn("background/video-mf", "Could not set RGB32 output type for '%s': error=0x%08x text='%s' full_path='%s'",
			pPath,
			(unsigned)Result,
			windows_format_system_message(Result).c_str(),
			aFullPath);
		return false;
	}

	IMFMediaType *pCurrentType = nullptr;
	Result = m_pMfSourceReader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &pCurrentType);
	UINT32 Width = 0;
	UINT32 Height = 0;
	UINT32 FrameRateNum = 0;
	UINT32 FrameRateDen = 0;
	if(SUCCEEDED(Result))
		Result = MFGetAttributeSize(pCurrentType, MF_MT_FRAME_SIZE, &Width, &Height);
	if(SUCCEEDED(Result))
		MFGetAttributeRatio(pCurrentType, MF_MT_FRAME_RATE, &FrameRateNum, &FrameRateDen);
	ReleaseWicObject(pCurrentType);
	if(FAILED(Result) || Width == 0 || Height == 0)
	{
		log_warn("background/video-mf", "Could not read video type for '%s': error=0x%08x text='%s' width=%u height=%u full_path='%s'",
			pPath,
			(unsigned)Result,
			windows_format_system_message(Result).c_str(),
			Width,
			Height,
			aFullPath);
		return false;
	}

	m_VideoWidth = (int)Width;
	m_VideoHeight = (int)Height;
	if(m_VideoWidth <= 0 || m_VideoHeight <= 0 || m_VideoWidth > MAX_BACKGROUND_VIDEO_DIMENSION || m_VideoHeight > MAX_BACKGROUND_VIDEO_DIMENSION || (int64_t)m_VideoWidth * (int64_t)m_VideoHeight > MAX_BACKGROUND_VIDEO_PIXELS)
	{
		log_warn("background/video-mf", "Unsupported video background size %dx%d for '%s'", m_VideoWidth, m_VideoHeight, pPath);
		return false;
	}

	if(FrameRateNum > 0 && FrameRateDen > 0)
		m_VideoFrameInterval = (double)FrameRateDen / (double)FrameRateNum;
	m_VideoFrameInterval = std::clamp(m_VideoFrameInterval, 1.0 / 240.0, 1.0);

	PROPVARIANT Duration;
	PropVariantInit(&Duration);
	if(SUCCEEDED(m_pMfSourceReader->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &Duration)) && Duration.vt == VT_UI8)
		m_VideoDuration = (double)Duration.uhVal.QuadPart / 10000000.0;
	PropVariantClear(&Duration);

	auto &vFirstFrame = m_VideoFrameBuffer.ForDecode();
	vFirstFrame.resize((size_t)m_VideoWidth * (size_t)m_VideoHeight * 4);
	m_VideoPlayback.Start(m_VideoFrameInterval);
	const bool DecodedFirstFrame = DecodeNextMediaFoundationVideoFrame(m_VideoFrameInterval, vFirstFrame);
	const bool UploadedFirstFrame = DecodedFirstFrame && UploadVideoFrame(m_VideoFrameBuffer);
	if(!DecodedFirstFrame || !UploadedFirstFrame)
	{
		log_warn("background/video-mf", "Could not decode first frame of '%s': decoded=%d uploaded=%d width=%d height=%d duration=%.3f frame_interval=%.6f full_path='%s'",
			pPath,
			DecodedFirstFrame,
			UploadedFirstFrame,
			m_VideoWidth,
			m_VideoHeight,
			m_VideoDuration,
			m_VideoFrameInterval,
			aFullPath);
		return false;
	}

	m_MfVideoBackground = true;
	StartVideoThread();
	log_info("background/video-mf", "Loaded video background '%s': full_path='%s' size=%dx%d duration=%.3f frame_interval=%.6f file_size=%lld",
		pPath,
		aFullPath,
		m_VideoWidth,
		m_VideoHeight,
		m_VideoDuration,
		m_VideoFrameInterval,
		(long long)VideoFileSize);
	return true;
}
#endif

bool CBackground::LoadVideoBackground(const char *pPath)
try
{
	ClearImageBackground();
	ClearVideoBackground();

#if defined(CONF_FAMILY_WINDOWS) && defined(CONF_VIDEORECORDER)
	if(LoadMediaFoundationVideoBackground(pPath))
		return true;
	ClearVideoBackground();
#endif

#if defined(CONF_VIDEORECORDER)
	char aFullPath[IO_MAX_PATH_LENGTH];
	m_VideoFile = Storage()->OpenFile(pPath, IOFLAG_READ, IStorage::TYPE_ALL, aFullPath, sizeof(aFullPath));
	if(m_VideoFile == nullptr)
	{
		log_warn("background/video", "Could not open storage file for video background '%s'", pPath);
		return false;
	}
	const int64_t VideoFileSize = io_length(m_VideoFile);

	static constexpr int VIDEO_IO_BUFFER_SIZE = 32 * 1024;
	unsigned char *pIoBuffer = static_cast<unsigned char *>(av_malloc(VIDEO_IO_BUFFER_SIZE));
	if(pIoBuffer == nullptr)
	{
		log_warn("background/video", "Could not allocate video IO buffer for '%s'", pPath);
		ClearVideoBackground();
		return false;
	}
	m_pVideoIoContext = avio_alloc_context(pIoBuffer, VIDEO_IO_BUFFER_SIZE, 0, m_VideoFile, ReadVideoFilePacket, nullptr, SeekVideoFile);
	if(m_pVideoIoContext == nullptr)
	{
		av_free(pIoBuffer);
		log_warn("background/video", "Could not allocate video IO context for '%s'", pPath);
		ClearVideoBackground();
		return false;
	}
	m_pVideoIoContext->seekable = AVIO_SEEKABLE_NORMAL;

	m_pVideoFormatContext = avformat_alloc_context();
	if(m_pVideoFormatContext == nullptr)
	{
		log_warn("background/video", "Could not allocate video format context for '%s'", pPath);
		ClearVideoBackground();
		return false;
	}
	m_pVideoFormatContext->pb = m_pVideoIoContext;
	m_pVideoFormatContext->flags |= AVFMT_FLAG_CUSTOM_IO;
	m_VideoPlayback.Start(m_VideoFrameInterval);
	m_pVideoFormatContext->interrupt_callback.callback = [](void *pOpaque) -> int {
		return static_cast<CBackgroundVideoPlayback *>(pOpaque)->Stopped() ? 1 : 0;
	};
	m_pVideoFormatContext->interrupt_callback.opaque = &m_VideoPlayback;

	const AVInputFormat *pInputFormat = FfmpegInputFormatFromName(pPath);
	const int OpenResult = avformat_open_input(&m_pVideoFormatContext, nullptr, const_cast<AVInputFormat *>(pInputFormat), nullptr);
	if(OpenResult < 0)
	{
		char aError[AV_ERROR_MAX_STRING_SIZE];
		log_warn("background/video", "Could not open video background '%s': error=%d text='%s' full_path='%s' file_size=%lld input_format=%s io_seekable=%d io_error=%d",
			pPath,
			OpenResult,
			FfmpegErrorText(OpenResult, aError, sizeof(aError)),
			aFullPath,
			(long long)VideoFileSize,
			pInputFormat != nullptr && pInputFormat->name != nullptr ? pInputFormat->name : "(auto)",
			m_pVideoIoContext != nullptr ? m_pVideoIoContext->seekable : 0,
			m_pVideoIoContext != nullptr ? m_pVideoIoContext->error : 0);
		ClearVideoBackground();
		return false;
	}
	const int StreamInfoResult = avformat_find_stream_info(m_pVideoFormatContext, nullptr);
	if(StreamInfoResult < 0)
	{
		char aError[AV_ERROR_MAX_STRING_SIZE];
		log_warn("background/video", "Could not read video stream info for '%s': error=%d text='%s' full_path='%s' file_size=%lld input_format=%s streams=%u io_error=%d",
			pPath,
			StreamInfoResult,
			FfmpegErrorText(StreamInfoResult, aError, sizeof(aError)),
			aFullPath,
			(long long)VideoFileSize,
			m_pVideoFormatContext != nullptr && m_pVideoFormatContext->iformat != nullptr && m_pVideoFormatContext->iformat->name != nullptr ? m_pVideoFormatContext->iformat->name : "(none)",
			m_pVideoFormatContext != nullptr ? m_pVideoFormatContext->nb_streams : 0,
			m_pVideoIoContext != nullptr ? m_pVideoIoContext->error : 0);
		ClearVideoBackground();
		return false;
	}

	for(unsigned StreamIndex = 0; StreamIndex < m_pVideoFormatContext->nb_streams; ++StreamIndex)
	{
		const AVStream *pStream = m_pVideoFormatContext->streams[StreamIndex];
		if(pStream != nullptr && pStream->codecpar != nullptr && pStream->codecpar->codec_type == AVMEDIA_TYPE_VIDEO)
		{
			m_VideoStreamIndex = (int)StreamIndex;
			break;
		}
	}
	if(m_VideoStreamIndex < 0)
	{
		log_warn("background/video", "No video stream found in '%s': full_path='%s' file_size=%lld streams=%u input_format=%s duration=%lld",
			pPath,
			aFullPath,
			(long long)VideoFileSize,
			m_pVideoFormatContext != nullptr ? m_pVideoFormatContext->nb_streams : 0,
			m_pVideoFormatContext != nullptr && m_pVideoFormatContext->iformat != nullptr && m_pVideoFormatContext->iformat->name != nullptr ? m_pVideoFormatContext->iformat->name : "(none)",
			m_pVideoFormatContext != nullptr ? (long long)m_pVideoFormatContext->duration : 0LL);
		ClearVideoBackground();
		return false;
	}

	for(unsigned i = 0; i < m_pVideoFormatContext->nb_streams; ++i)
	{
		if(static_cast<int>(i) != m_VideoStreamIndex && m_pVideoFormatContext->streams[i])
			m_pVideoFormatContext->streams[i]->discard = AVDISCARD_ALL;
	}
	AVStream *pVideoStream = m_pVideoFormatContext->streams[m_VideoStreamIndex];
	const AVCodec *pCodec = avcodec_find_decoder(pVideoStream->codecpar->codec_id);
	if(pCodec == nullptr)
	{
		log_warn("background/video", "No decoder found for '%s': stream=%d codec=%d width=%d height=%d",
			pPath,
			m_VideoStreamIndex,
			pVideoStream->codecpar != nullptr ? (int)pVideoStream->codecpar->codec_id : -1,
			pVideoStream->codecpar != nullptr ? pVideoStream->codecpar->width : 0,
			pVideoStream->codecpar != nullptr ? pVideoStream->codecpar->height : 0);
		ClearVideoBackground();
		return false;
	}

	m_pVideoCodecContext = avcodec_alloc_context3(pCodec);
	const int ParamsResult = m_pVideoCodecContext != nullptr ? avcodec_parameters_to_context(m_pVideoCodecContext, pVideoStream->codecpar) : AVERROR(ENOMEM);
	if(ParamsResult >= 0)
		m_pVideoCodecContext->pkt_timebase = pVideoStream->time_base;
	const int CodecOpenResult = ParamsResult >= 0 ? avcodec_open2(m_pVideoCodecContext, pCodec, nullptr) : AVERROR(EINVAL);
	if(m_pVideoCodecContext == nullptr || ParamsResult < 0 || CodecOpenResult < 0)
	{
		char aParamsError[AV_ERROR_MAX_STRING_SIZE];
		char aCodecOpenError[AV_ERROR_MAX_STRING_SIZE];
		log_warn("background/video", "Could not open decoder for '%s': stream=%d codec=%d codec_name=%s params=%s open=%s",
			pPath,
			m_VideoStreamIndex,
			pVideoStream->codecpar != nullptr ? (int)pVideoStream->codecpar->codec_id : -1,
			pCodec->name != nullptr ? pCodec->name : "(none)",
			FfmpegErrorText(ParamsResult, aParamsError, sizeof(aParamsError)),
			FfmpegErrorText(CodecOpenResult, aCodecOpenError, sizeof(aCodecOpenError)));
		ClearVideoBackground();
		return false;
	}

	m_VideoWidth = m_pVideoCodecContext->width;
	m_VideoHeight = m_pVideoCodecContext->height;
	if(m_VideoWidth <= 0 || m_VideoHeight <= 0 || m_VideoWidth > MAX_BACKGROUND_VIDEO_DIMENSION || m_VideoHeight > MAX_BACKGROUND_VIDEO_DIMENSION || (int64_t)m_VideoWidth * (int64_t)m_VideoHeight > MAX_BACKGROUND_VIDEO_PIXELS)
	{
		log_warn("background/video", "Unsupported video background size %dx%d for '%s'", m_VideoWidth, m_VideoHeight, pPath);
		ClearVideoBackground();
		return false;
	}

	m_pVideoFrame = av_frame_alloc();
	m_pVideoPacket = av_packet_alloc();
	if(m_pVideoFrame == nullptr || m_pVideoPacket == nullptr)
	{
		log_warn("background/video", "Could not allocate video frame buffers for '%s'", pPath);
		ClearVideoBackground();
		return false;
	}

	auto &vFirstFrame = m_VideoFrameBuffer.ForDecode();
	vFirstFrame.resize((size_t)m_VideoWidth * (size_t)m_VideoHeight * 4);

	AVRational FrameRate = av_guess_frame_rate(m_pVideoFormatContext, pVideoStream, nullptr);
	if(FrameRate.num > 0 && FrameRate.den > 0)
		m_VideoFrameInterval = (double)FrameRate.den / (double)FrameRate.num;
	else if(pVideoStream->avg_frame_rate.num > 0 && pVideoStream->avg_frame_rate.den > 0)
		m_VideoFrameInterval = (double)pVideoStream->avg_frame_rate.den / (double)pVideoStream->avg_frame_rate.num;
	m_VideoFrameInterval = std::clamp(m_VideoFrameInterval, 1.0 / 240.0, 1.0);

	if(m_pVideoFormatContext->duration > 0)
		m_VideoDuration = (double)m_pVideoFormatContext->duration / (double)AV_TIME_BASE;

	const bool DecodedFirstFrame = DecodeNextVideoFrame(m_VideoFrameInterval, vFirstFrame);
	const bool UploadedFirstFrame = DecodedFirstFrame && UploadVideoFrame(m_VideoFrameBuffer);
	if(!DecodedFirstFrame || !UploadedFirstFrame)
	{
		log_warn("background/video", "Could not decode first frame of '%s': decoded=%d uploaded=%d stream=%d codec=%d codec_name=%s width=%d height=%d pix_fmt=%d duration=%.3f frame_interval=%.6f",
			pPath,
			DecodedFirstFrame,
			UploadedFirstFrame,
			m_VideoStreamIndex,
			pVideoStream->codecpar != nullptr ? (int)pVideoStream->codecpar->codec_id : -1,
			pCodec->name != nullptr ? pCodec->name : "(none)",
			m_VideoWidth,
			m_VideoHeight,
			m_pVideoCodecContext != nullptr ? m_pVideoCodecContext->pix_fmt : AV_PIX_FMT_NONE,
			m_VideoDuration,
			m_VideoFrameInterval);
		ClearVideoBackground();
		return false;
	}

	StartVideoThread();
	return true;
#else
	(void)pPath;
	return false;
#endif
}
catch(const std::bad_alloc &)
{
	ClearVideoBackground();
	log_warn("background/video", "Could not allocate video background '%s'.", pPath);
	return false;
}

#if defined(CONF_FAMILY_WINDOWS) && defined(CONF_VIDEORECORDER)
bool CBackground::DecodeNextMediaFoundationVideoFrame(double FrameInterval, std::vector<uint8_t> &vFrameBuffer)
{
	if(m_pMfSourceReader == nullptr || m_VideoWidth <= 0 || m_VideoHeight <= 0 || vFrameBuffer.empty())
	{
		log_warn("background/video-mf", "Cannot decode video frame: reader=%d width=%d height=%d buffer=%zu",
			m_pMfSourceReader != nullptr,
			m_VideoWidth,
			m_VideoHeight,
			vFrameBuffer.size());
		return false;
	}

	for(int Attempts = 0; Attempts < 16 && !m_VideoPlayback.Stopped(); ++Attempts)
	{
		DWORD StreamIndex = 0;
		DWORD StreamFlags = 0;
		LONGLONG Timestamp = 0;
		IMFSample *pSample = nullptr;
		HRESULT Result = m_pMfSourceReader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &StreamIndex, &StreamFlags, &Timestamp, &pSample);
		if(FAILED(Result))
		{
			log_warn("background/video-mf", "Could not read video sample: error=0x%08x text='%s' attempts=%d flags=0x%08lx stream=%lu",
				(unsigned)Result,
				windows_format_system_message(Result).c_str(),
				Attempts + 1,
				StreamFlags,
				(unsigned long)StreamIndex);
			ReleaseWicObject(pSample);
			return false;
		}
		if((StreamFlags & MF_SOURCE_READERF_ENDOFSTREAM) != 0)
		{
			ReleaseWicObject(pSample);
			return false;
		}
		if(pSample == nullptr)
			continue;

		if(m_VideoPlayback.Stopped())
		{
			ReleaseWicObject(pSample);
			return false;
		}
		if(!m_VideoTimeline.Select(static_cast<double>(Timestamp) / 10000000.0, m_VideoFrameInterval, FrameInterval))
		{
			// 有效样本不消耗空读重试次数，低显示帧率下也按时间戳选帧。
			Attempts = -1;
			ReleaseWicObject(pSample);
			continue;
		}

		IMFMediaBuffer *pBuffer = nullptr;
		Result = pSample->GetBufferByIndex(0, &pBuffer);
		if(FAILED(Result))
			Result = pSample->ConvertToContiguousBuffer(&pBuffer);
		if(FAILED(Result))
		{
			log_warn("background/video-mf", "Could not get sample buffer: error=0x%08x text='%s' attempts=%d flags=0x%08lx timestamp=%lld",
				(unsigned)Result,
				windows_format_system_message(Result).c_str(),
				Attempts + 1,
				StreamFlags,
				(long long)Timestamp);
			ReleaseWicObject(pSample);
			return false;
		}

		DWORD MaxLength = 0;
		DWORD CurrentLength = 0;
		IMF2DBuffer *pBuffer2D = nullptr;
		Result = pBuffer->QueryInterface(IID_PPV_ARGS(&pBuffer2D));
		if(SUCCEEDED(Result))
		{
			BYTE *pSourceData = nullptr;
			LONG SourceStride = 0;
			Result = pBuffer2D->Lock2D(&pSourceData, &SourceStride);
			if(SUCCEEDED(Result))
			{
				if(!CopyMediaFoundationRgb32ToRgba(pSourceData, SourceStride, m_VideoWidth, m_VideoHeight, vFrameBuffer, m_VideoPlayback))
					Result = MF_E_BUFFERTOOSMALL;
				pBuffer2D->Unlock2D();
			}
		}
		else
		{
			BYTE *pSourceData = nullptr;
			Result = pBuffer->Lock(&pSourceData, &MaxLength, &CurrentLength);
			if(SUCCEEDED(Result))
			{
				const size_t RequiredSize = (size_t)m_VideoWidth * (size_t)m_VideoHeight * 4;
				if(CurrentLength >= RequiredSize)
				{
					if(!CopyMediaFoundationRgb32ToRgba(pSourceData, (ptrdiff_t)m_VideoWidth * 4, m_VideoWidth, m_VideoHeight, vFrameBuffer, m_VideoPlayback))
						Result = MF_E_BUFFERTOOSMALL;
				}
				else
				{
					Result = MF_E_BUFFERTOOSMALL;
				}
				pBuffer->Unlock();
			}
		}

		ReleaseWicObject(pBuffer2D);
		ReleaseWicObject(pBuffer);
		ReleaseWicObject(pSample);
		if(m_VideoPlayback.Stopped())
			return false;
		if(FAILED(Result))
		{
			log_warn("background/video-mf", "Could not copy video sample: error=0x%08x text='%s' current_length=%lu max_length=%lu required=%zu size=%dx%d",
				(unsigned)Result,
				windows_format_system_message(Result).c_str(),
				(unsigned long)CurrentLength,
				(unsigned long)MaxLength,
				(size_t)m_VideoWidth * (size_t)m_VideoHeight * 4,
				m_VideoWidth,
				m_VideoHeight);
			return false;
		}
		return true;
	}

	if(!m_VideoPlayback.Stopped())
		log_warn("background/video-mf", "Could not read a video sample after retrying: width=%d height=%d", m_VideoWidth, m_VideoHeight);
	return false;
}

bool CBackground::RestartMediaFoundationVideoBackground()
{
	if(m_pMfSourceReader == nullptr)
		return false;

	PROPVARIANT Position;
	PropVariantInit(&Position);
	Position.vt = VT_I8;
	Position.hVal.QuadPart = 0;
	const HRESULT Result = m_pMfSourceReader->SetCurrentPosition(GUID_NULL, Position);
	PropVariantClear(&Position);
	if(FAILED(Result))
	{
		log_warn("background/video-mf", "Could not restart video background: error=0x%08x text='%s'", (unsigned)Result, windows_format_system_message(Result).c_str());
		return false;
	}
	return true;
}
#endif

#if defined(CONF_VIDEORECORDER)
void CBackground::StartVideoThread()
{
	m_VideoPlayback.Start(EffectiveBackgroundVideoFrameInterval(m_VideoFrameInterval), VideoTime());
	m_VideoBackground = true;
	m_Loaded = true;
	m_pVideoThread = thread_try_init([](void *pUser) { static_cast<CBackground *>(pUser)->VideoThreadFunc(); }, this, "background-video");
	if(!m_pVideoThread)
		log_warn("background/video", "Using synchronous background decoder.");
}

void CBackground::VideoThreadFunc()
{
	double FrameInterval;
	while(m_VideoPlayback.WaitForDecode(FrameInterval))
	{
		if(!PrepareVideoFrame(FrameInterval))
			break;
	}
}

bool CBackground::PrepareVideoFrame(double FrameInterval)
{
	try
	{
		return m_VideoPlayback.Prepare([&](std::vector<uint8_t> &vFrame, double &Delay) {
			vFrame.resize(static_cast<size_t>(m_VideoWidth) * m_VideoHeight * 4);
			auto Decode = [&] {
#if defined(CONF_FAMILY_WINDOWS)
				if(m_MfVideoBackground)
					return DecodeNextMediaFoundationVideoFrame(FrameInterval, vFrame);
#endif
				return DecodeNextVideoFrame(FrameInterval, vFrame);
			};
			if(!Decode())
			{
				if(m_VideoPlayback.Stopped() || !RestartVideoBackground())
					return false;
				m_VideoTimeline.Restart(m_VideoDuration, m_VideoFrameInterval);
				if(!Decode())
					return false;
			}
			Delay = m_VideoTimeline.Delay();
			return true;
		});
	}
	catch(const std::exception &Error)
	{
		log_warn("background/video", "Could not prepare background video frame: %s", Error.what());
		return false;
	}
}

bool CBackground::DecodeNextVideoFrame(double FrameInterval, std::vector<uint8_t> &vFrameBuffer)
{
	while(!m_VideoPlayback.Stopped())
	{
		// 先收完上个包的输出，再喂下个包。文件结束只发送一次空包，收完延迟帧才循环。
		const int Receive = avcodec_receive_frame(m_pVideoCodecContext, m_pVideoFrame);
		if(Receive == AVERROR_EOF)
			return false;
		if(Receive == AVERROR(EAGAIN))
		{
			if(m_VideoDraining)
				return false;
			const int Read = av_read_frame(m_pVideoFormatContext, m_pVideoPacket);
			if(Read < 0)
			{
				if(Read != AVERROR_EOF || m_VideoPlayback.Stopped())
					return false;
				m_VideoDraining = true;
			}
			else if(m_pVideoPacket->stream_index != m_VideoStreamIndex)
			{
				av_packet_unref(m_pVideoPacket);
				continue;
			}
			const int Send = avcodec_send_packet(m_pVideoCodecContext, m_VideoDraining ? nullptr : m_pVideoPacket);
			av_packet_unref(m_pVideoPacket);
			if(Send < 0)
			{
				char aError[AV_ERROR_MAX_STRING_SIZE];
				log_warn("background/video", "Could not send video packet: %s", FfmpegErrorText(Send, aError, sizeof(aError)));
				return false;
			}
			continue;
		}
		if(Receive < 0)
		{
			char aError[AV_ERROR_MAX_STRING_SIZE];
			log_warn("background/video", "Could not receive video frame: %s", FfmpegErrorText(Receive, aError, sizeof(aError)));
			return false;
		}

		const int64_t Pts = m_pVideoFrame->best_effort_timestamp;
		const double Timestamp = Pts == AV_NOPTS_VALUE ? -1.0 : static_cast<double>(Pts) * av_q2d(m_pVideoFormatContext->streams[m_VideoStreamIndex]->time_base);
		if(!m_VideoTimeline.Select(Timestamp, m_VideoFrameInterval, FrameInterval))
		{
			av_frame_unref(m_pVideoFrame);
			continue;
		}

		const int Width = m_pVideoFrame->width;
		const int Height = m_pVideoFrame->height;
		if(Width <= 0 || Height <= 0 || Width > MAX_BACKGROUND_VIDEO_DIMENSION || Height > MAX_BACKGROUND_VIDEO_DIMENSION ||
			m_pVideoFrame->format == AV_PIX_FMT_NONE || m_VideoPlayback.Stopped())
		{
			av_frame_unref(m_pVideoFrame);
			return false;
		}
		// 首帧才知道实际像素格式，后续格式变化时仍按原纹理尺寸输出。
		m_pVideoSwsContext = sws_getCachedContext(m_pVideoSwsContext, Width, Height, static_cast<AVPixelFormat>(m_pVideoFrame->format),
			m_VideoWidth, m_VideoHeight, AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr, nullptr);
		uint8_t *apPixels[4] = {vFrameBuffer.data()};
		const int aStrides[4] = {m_VideoWidth * 4};
		const int Rows = m_pVideoSwsContext ? sws_scale(m_pVideoSwsContext, m_pVideoFrame->data, m_pVideoFrame->linesize, 0, Height, apPixels, aStrides) : 0;
		av_frame_unref(m_pVideoFrame);
		if(Rows != m_VideoHeight)
			log_warn("background/video", "Could not scale video frame: %d rows, expected %d", Rows, m_VideoHeight);
		return Rows == m_VideoHeight;
	}
	return false;
}

bool CBackground::RestartVideoBackground()
{
#if defined(CONF_FAMILY_WINDOWS)
	if(m_MfVideoBackground)
		return RestartMediaFoundationVideoBackground();
#endif
	if(av_seek_frame(m_pVideoFormatContext, m_VideoStreamIndex, 0, AVSEEK_FLAG_BACKWARD) < 0)
		return false;
	avcodec_flush_buffers(m_pVideoCodecContext);
	m_VideoDraining = false;
	return true;
}

bool CBackground::UploadVideoFrame(CBackgroundVideoFrame &Frame)
{
	if(m_VideoWidth <= 0 || m_VideoHeight <= 0 || Frame.Pixels().empty())
		return false;

	const size_t Width = static_cast<size_t>(m_VideoWidth);
	const size_t Height = static_cast<size_t>(m_VideoHeight);
	if(Width > Frame.Pixels().size() / 4 / Height)
		return false;
	return Frame.Upload([&](std::span<uint8_t> Pixels, SGraphicsUploadRelease &Release) {
		if(m_BackgroundTexture.IsValid() && Graphics()->IsTextureHandleAllocated(m_BackgroundTexture))
		{
			if(Graphics()->TryUpdateTextureBorrowed(m_BackgroundTexture, 0, 0, Width, Height, Pixels, Release))
				return true;
			return Graphics()->UpdateTexture(m_BackgroundTexture, 0, 0, Width, Height, Pixels.data(), false);
		}

		// 首次创建或设备恢复时保留当前帧，暂停期间也能重建纹理。
		CImageInfo Image;
		Image.m_Width = Width;
		Image.m_Height = Height;
		Image.m_Format = CImageInfo::FORMAT_RGBA;
		Image.m_pData = Pixels.data();
		m_BackgroundTexture = Graphics()->LoadTextureRaw(Image, IGraphics::TEXLOAD_NO_MIPMAPS, "background-video");
		if(!m_BackgroundTexture.IsValid() || m_BackgroundTexture.IsNullTexture())
		{
			m_BackgroundTexture.Invalidate();
			return false;
		}
		return true;
	});
}
#endif

bool CBackground::UpdateVideoBackground()
{
#if defined(CONF_VIDEORECORDER)
	const double Interval = EffectiveBackgroundVideoFrameInterval(m_VideoFrameInterval);
	m_VideoPlayback.SetFrameInterval(Interval);
	if(!m_pVideoThread && m_VideoPlayback.CanDecode() && !PrepareVideoFrame(Interval))
		m_VideoPlayback.Stop();

	if(m_VideoPlayback.Present(VideoTime(), m_VideoFrameBuffer, [this](auto &Frame) { return UploadVideoFrame(Frame); }))
		return true;
	// 设备重建时可用上一帧重建纹理，不要求视频处于播放状态。
	if(!m_BackgroundTexture.IsValid() || !Graphics()->IsTextureHandleAllocated(m_BackgroundTexture))
		return UploadVideoFrame(m_VideoFrameBuffer);
	return true;
#else
	return false;
#endif
}

bool CBackground::RenderBackgroundTexture()
{
	if(!InterfacesInitialized())
		return false;
	if(!m_ImageBackground && !m_VideoBackground)
		return false;
	if(m_VideoBackground)
		UpdateVideoBackground();
	else if(!m_BackgroundTexture.IsValid() || !Graphics()->IsTextureHandleAllocated(m_BackgroundTexture))
	{
		// 设备重建时重新读取当前已解析的路径。任务未接纳时保留身份，下次绘制重试。
		BeginImageBackgroundLoad(m_aImagePath);
		return false;
	}
	if(!m_BackgroundTexture.IsValid())
		return false;
	DrawBackgroundTexture(m_BackgroundTexture);
	return true;
}

void CBackground::DrawBackgroundTexture(IGraphics::CTextureHandle Texture)
{
	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const float ScreenHeight = 300.0f;
	const float ScreenWidth = ScreenHeight * Graphics()->ScreenAspect();
	Graphics()->MapScreen(0.0f, 0.0f, ScreenWidth, ScreenHeight);
	Graphics()->TextureSet(Texture);
	Graphics()->QuadsBegin();
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
	const IGraphics::CQuadItem QuadItem(0.0f, 0.0f, ScreenWidth, ScreenHeight);
	Graphics()->QuadsDrawTL(&QuadItem, 1);
	Graphics()->QuadsEnd();
	Graphics()->MapScreen(ScreenX0, ScreenY0, ScreenX1, ScreenY1);
}

void CBackground::RenderBackgroundColor()
{
	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const ColorRGBA BackgroundColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClBackgroundEntitiesColor));
	Graphics()->DrawRect(ScreenX0, ScreenY0, ScreenX1 - ScreenX0, ScreenY1 - ScreenY0, BackgroundColor, IGraphics::CORNER_NONE, 0.0f);
}

void CBackground::OnInit()
{
	m_pBackgroundMap = CreateBGMap();
	m_pMap = m_pBackgroundMap;

	m_pImages->OnInterfacesInit(GameClient());
	Kernel()->RegisterInterface(m_pBackgroundMap);
	if(!IsDefaultBackgroundEntitiesValue(g_Config.m_ClBackgroundEntities) && !IsCurrentMapBackgroundEntitiesValue(g_Config.m_ClBackgroundEntities))
		LoadBackground();
}

void CBackground::OnShutdown()
{
	CancelImageBackgroundLoad();
	CancelMapBackgroundLoad();
	if(m_OnlineOnly && m_pBackgroundMap)
		ResetMapBackground();
	ClearImageBackground();
	ClearVideoBackground();
}

bool CBackground::ResetMapBackground()
{
	CancelImageBackgroundLoad();
	CancelMapBackgroundLoad();
	m_Loaded = false;
	if(!EntityBackgroundMap::ReleaseResources(static_cast<CMapLayers &>(*this), *m_pBackgroundImages, *m_pBackgroundLayers, *m_pBackgroundMap))
	{
		log_error("background", "Could not release entity background map resources.");
		return false;
	}

	m_pMap = m_pBackgroundMap;
	m_pLayers = m_pBackgroundLayers;
	m_pImages = m_pBackgroundImages;
	return true;
}

bool CBackground::HandleMapBackgroundLoadResult(EntityBackgroundMap::ELoadResult Result)
{
	if(Result == EntityBackgroundMap::ELoadResult::FAILED)
	{
		log_error("background", "Could not prepare entity background map resources.");
		ResetMapBackground();
	}
	return Result == EntityBackgroundMap::ELoadResult::READY;
}

void CBackground::CancelMapBackgroundLoad()
{
	if(m_pBackgroundMapLoadJob)
	{
		m_pBackgroundMapLoadJob->Abort();
		m_pBackgroundMapLoadJob.reset();
	}
	m_BackgroundImagesLoading = false;
}

bool CBackground::TryAdvanceMapBackground()
{
	return HandleMapBackgroundLoadResult(EntityBackgroundMap::TryLoadStep([this] {
		if(m_pBackgroundMapLoadJob)
		{
			const IJob::EJobState State = m_pBackgroundMapLoadJob->State();
			if(State == IJob::STATE_QUEUED || State == IJob::STATE_RUNNING)
				return false;

			const auto pJob = std::move(m_pBackgroundMapLoadJob);
			if(State != IJob::STATE_DONE || !pJob->Succeeded())
			{
				log_error("background", "Could not load entity background map '%s'.", m_aMapName);
				return false;
			}

			m_pBackgroundMap->Adopt(std::move(*pJob->Map()));
			m_pLayers->Init(m_pMap, true, false);
			m_pBackgroundImages->m_ImageLoad = m_pBackgroundImages->LoadMapImages(m_pLayers, m_pMap, CMapImages::EImageLoadMode::ASYNC, pJob->Path(), pJob->ImageUsage());
			m_BackgroundImagesLoading = true;
		}

		if(m_BackgroundImagesLoading)
		{
			if(!m_pBackgroundImages->ImagesReady())
				m_pBackgroundImages->AdvanceImageLoad();
			if(!m_pBackgroundImages->ImagesReady())
				return false;

			m_BackgroundImagesLoading = false;
			CMapLayers::OnMapLoad();
			m_Loaded = true;
		}

		return AdvanceMapLoad();
	}));
}

void CBackground::LoadBackground()
{
	if(!m_pBackgroundMap || !ResetMapBackground())
		return;

	ClearImageBackground();
	ClearVideoBackground();

	char aBackgroundEntities[IO_MAX_PATH_LENGTH];
	NormalizeBackgroundEntitiesValue(g_Config.m_ClBackgroundEntities, aBackgroundEntities, sizeof(aBackgroundEntities));
	if(str_comp(g_Config.m_ClBackgroundEntities, aBackgroundEntities) != 0)
		str_copy(g_Config.m_ClBackgroundEntities, aBackgroundEntities, sizeof(g_Config.m_ClBackgroundEntities));

	str_copy(m_aMapName, aBackgroundEntities);
	if(aBackgroundEntities[0] == '\0')
		return;

	char aBuf[IO_MAX_PATH_LENGTH];
	if(IsBackgroundImageExtension(aBackgroundEntities))
	{
		ResolveBackgroundEntitiesStoragePath(Storage(), aBackgroundEntities, ".png", aBuf, sizeof(aBuf));
		LoadImageBackground(aBuf);
		return;
	}
	if(IsBackgroundVideoExtension(aBackgroundEntities))
	{
		ResolveBackgroundEntitiesStoragePath(Storage(), aBackgroundEntities, ".mp4", aBuf, sizeof(aBuf));
		LoadVideoBackground(aBuf);
		return;
	}

	m_Loaded = HandleMapBackgroundLoadResult(EntityBackgroundMap::TryLoadStep([&] {
		if(str_comp(aBackgroundEntities, CURRENT_MAP) == 0)
		{
			m_pMap = Kernel()->RequestInterface<IEngineMap>();
			if(!m_pMap || !m_pMap->IsLoaded())
				return false;
			m_pLayers = GameClient()->Layers();
			m_pImages = &GameClient()->m_MapImages;
		}
		else
		{
			ResolveBackgroundEntitiesStoragePath(Storage(), aBackgroundEntities, ".map", aBuf, sizeof(aBuf));
			const bool BackgroundOnly = m_Type == ERenderType::RENDERTYPE_BACKGROUND || m_Type == ERenderType::RENDERTYPE_BACKGROUND_FORCE;
			auto pJob = std::make_shared<CBackgroundMapLoadJob>(Storage(), aBuf, BackgroundOnly);
			if(!Engine()->TryAddJob(pJob))
			{
				log_error("background", "Could not schedule entity background map '%s'.", aBuf);
				return false;
			}
			m_pBackgroundMapLoadJob = std::move(pJob);
			return false;
		}

		CMapLayers::OnMapLoad();
		return true;
	}));
}

void CBackground::OnMapLoad()
{
	char aNormalized[IO_MAX_PATH_LENGTH];
	NormalizeBackgroundEntitiesValue(g_Config.m_ClBackgroundEntities, aNormalized, sizeof(aNormalized));
	if(str_comp(aNormalized, CURRENT_MAP) == 0 || str_comp(aNormalized, m_aMapName))
	{
		LoadBackground();
	}
}

void CBackground::OnRender()
{
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;

	if(g_Config.m_ClOverlayEntities != 100)
		return;

	// 实体层纯色背景必须在此阶段显式绘制，不能依赖帧首清屏状态。
	RenderBackgroundColor();
	if(!AdvanceImageBackgroundLoad())
		return;
	if(!m_Loaded)
	{
		TryAdvanceMapBackground();
		return;
	}

	if(m_ImageBackground || m_VideoBackground)
	{
		RenderBackgroundTexture();
		return;
	}

	if(TryAdvanceMapBackground())
		CMapLayers::OnRender();
}

bool CBackground::RenderCustom(const vec2 &Center, float Zoom)
{
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return false;

	if(g_Config.m_ClOverlayEntities != 100)
		return false;

	RenderBackgroundColor();
	if(!AdvanceImageBackgroundLoad())
		return true;
	if(!m_Loaded)
	{
		TryAdvanceMapBackground();
		return true;
	}

	if(m_ImageBackground || m_VideoBackground)
	{
		RenderBackgroundTexture();
		return true;
	}

	CMapLayers::RenderCustom(Center, Zoom);
	return true;
}

void CBackground::RenderPreview(const vec2 &Center, float Zoom, CMapLayers &PreviewLayers)
{
	RenderBackgroundColor();
	if(IsCurrentMapBackgroundEntitiesValue(g_Config.m_ClBackgroundEntities))
	{
		// “当前地图”在此指被预览的地图，不能误用玩家当前连接的地图。
		PreviewLayers.RenderCustomWithCamera(Center, Zoom, ERenderType::RENDERTYPE_BACKGROUND_FORCE);
		return;
	}
	if(IsDefaultBackgroundEntitiesValue(g_Config.m_ClBackgroundEntities) || !AdvanceImageBackgroundLoad())
		return;
	if(!m_Loaded)
	{
		TryAdvanceMapBackground();
		return;
	}
	if(m_ImageBackground || m_VideoBackground)
	{
		RenderBackgroundTexture();
		return;
	}
	if(TryAdvanceMapBackground())
		RenderWithCamera(Center, Zoom);
}
