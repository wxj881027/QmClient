#include "skin_source_job.h"

#include <base/log.h>
#include <base/system.h>

#include <engine/gfx/image_loader.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/storage.h>

#include <array>
#include <cstdlib>
#include <utility>

namespace
{
	// 身体的血色和主灰度只统计 alpha 大于 128 的像素。着色时仍需处理半透明边缘。
	ColorRGBA PrepareColorableSkin(CImageInfo &Image, size_t BodyWidth, size_t BodyHeight)
	{
		std::array<int64_t, 3> aColors{};
		std::array<size_t, 256> aFrequency{};
		for(size_t y = 0; y < BodyHeight; ++y)
		{
			uint8_t *pPixel = Image.m_pData + y * Image.m_Width * 4;
			for(size_t x = 0; x < BodyWidth; ++x, pPixel += 4)
			{
				const uint8_t Luma = RgbToGrayscale(pPixel);
				if(pPixel[3] > 128)
				{
					for(size_t c = 0; c < aColors.size(); ++c)
						aColors[c] += pPixel[c];
					++aFrequency[Luma];
				}
				pPixel[0] = Luma;
			}
		}

		// 出现次数相同时保留较小的非零灰度，没有有效像素时沿用 1。
		int Weight = 1;
		for(int i = 2; i < 256; ++i)
			if(aFrequency[i] > aFrequency[Weight])
				Weight = i;
		constexpr int Target = 192;
		std::array<uint8_t, 256> aRemap;
		for(int i = 0; i < 256; ++i)
		{
			if(i <= Weight)
				aRemap[i] = static_cast<uint8_t>((i / static_cast<float>(Weight)) * Target);
			else
				aRemap[i] = static_cast<uint8_t>(((i - Weight) / static_cast<float>(255 - Weight)) * (255 - Target) + Target);
		}
		for(size_t y = 0; y < BodyHeight; ++y)
		{
			uint8_t *pPixel = Image.m_pData + y * Image.m_Width * 4;
			for(size_t x = 0; x < BodyWidth; ++x, pPixel += 4)
			{
				const uint8_t Value = aRemap[pPixel[0]];
				pPixel[0] = pPixel[1] = pPixel[2] = Value;
			}
		}
		ConvertToGrayscaleRect(Image, BodyWidth, 0, Image.m_Width - BodyWidth, BodyHeight);
		ConvertToGrayscaleRect(Image, 0, BodyHeight, Image.m_Width, Image.m_Height - BodyHeight);
		const vec3 Blood = normalize(vec3(aColors[0], aColors[1], aColors[2]));
		return ColorRGBA(Blood.x, Blood.y, Blood.z);
	}
}

bool SQmSkinSourceData::PrepareSprites(const CDataSprite *pSprites, size_t BodyWidth, size_t BodyHeight)
{
	m_pPreparedTextures.reset();
	size_t Bytes = 0;
	if(pSprites == nullptr || m_Info.m_pData == nullptr || m_Info.m_Format != CImageInfo::FORMAT_RGBA ||
		!m_Info.DataSize(Bytes) || Bytes == 0 || BodyWidth > m_Info.m_Width || BodyHeight > m_Info.m_Height)
		return false;

	m_SourceWidth = m_Info.m_Width;
	m_SourceHeight = m_Info.m_Height;
	auto pTextures = std::make_unique<CQmPreparedSkinTextures>();
	m_PreparedVisuals = QmPrepareOriginalSkinVisuals(m_Info, pSprites);
	// 原色精灵和头像已持有独立像素。只有缺失精灵需要在主线程从原图回退。
	if(pTextures->ExtractVariant(0, m_Info, pSprites))
		m_InfoGrayscale = std::move(m_Info);
	else
		m_InfoGrayscale = m_Info.DeepCopy();
	if(!m_InfoGrayscale.m_pData)
		return false;

	m_BloodColor = PrepareColorableSkin(m_InfoGrayscale, BodyWidth, BodyHeight);
	m_PreparedVisuals.m_pColorableAvatar = QmPrepareSkinChatAvatar(m_InfoGrayscale, pSprites);
	if(pTextures->ExtractVariant(1, m_InfoGrayscale, pSprites))
		m_InfoGrayscale.Free();
	m_pPreparedTextures = std::move(pTextures);
	return true;
}

void SQmSkinSourceData::ReadLastModified(IStorage *pStorage, const char *pPath, int StorageType)
{
	time_t Created = 0, Modified = 0;
	m_LastModified.reset();
	if(StorageType == IStorage::TYPE_ALL)
	{
		for(int Type = 0; Type < pStorage->NumPaths(); ++Type)
		{
			if(pStorage->RetrieveTimes(pPath, Type, &Created, &Modified))
			{
				m_LastModified = Modified;
				return;
			}
		}
		return;
	}
	if(pStorage->RetrieveTimes(pPath, StorageType, &Created, &Modified))
		m_LastModified = Modified;
}

CQmSkinDownloadJob::CQmSkinDownloadJob(IStorage *pStorage, const char *pName, TPrepare Prepare, std::shared_ptr<IHttpRequest> pResponse) :
	CQmSkinSourceJob(pName),
	m_pStorage(pStorage),
	m_Prepare(Prepare),
	m_pResponse(std::move(pResponse))
{
	if(m_pResponse && m_pResponse->State() == EHttpState::DONE && m_pResponse->StatusCode() == 200)
	{
		unsigned char *pResult = nullptr;
		m_pResponse->Result(&pResult, &m_ResponseSize);
		m_pResponseData = pResult;
	}
}

void CQmSkinDownloadJob::Run()
{
	if(State() == STATE_ABORTED)
		return;

	// 完整预处理成功且未取消后才发布，失败与取消的临时像素由 RAII 回收。
	SQmSkinSourceData Data;
	bool Decoded = false;
	if(m_pResponse)
	{
		if(m_pResponseData == nullptr || m_ResponseSize == 0)
			return;
		Decoded = CImageLoader::LoadPng(m_pResponseData, m_ResponseSize, m_aName, Data.m_Info);
	}
	else
	{
		char aPath[IO_MAX_PATH_LENGTH];
		str_format(aPath, sizeof(aPath), "downloadedskins/%s.png", m_aName);
		Data.ReadLastModified(m_pStorage, aPath, IStorage::TYPE_SAVE);
		void *pPngData = nullptr;
		unsigned PngSize = 0;
		if(!m_pStorage->ReadFile(aPath, IStorage::TYPE_SAVE, &pPngData, &PngSize))
			return;
		if(State() != STATE_ABORTED)
			Decoded = CImageLoader::LoadPng(pPngData, PngSize, aPath, Data.m_Info);
		free(pPngData);
	}
	if(State() == STATE_ABORTED)
		return;
	if(!Decoded || !m_Prepare(m_aName, Data))
	{
		log_error("skins", "Failed to load skin '%s'", m_aName);
		return;
	}
	if(State() == STATE_ABORTED)
		return;
	m_Data = std::move(Data);
}
