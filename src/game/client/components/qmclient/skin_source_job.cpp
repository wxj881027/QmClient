#include "skin_source_job.h"

#include <base/hash.h>
#include <base/log.h>
#include <base/mem.h>
#include <base/system.h>

#include <engine/gfx/image_loader.h>
#include <engine/storage.h>

#include <game/client/components/skins.h>

#include <cstdlib>
#include <new>
#include <utility>

size_t CQmPreparedSkinTextures::FindSource(size_t Slot, const CImageInfo &Source, const CDataSprite &Sprite) const
{
	size_t X, Y, Width, Height, Size;
	if(!Source.m_pData || !Sprite.m_pSet || !Source.DataSize(Size) ||
		!ResolveSpritePixelRect(Source.m_Width, Source.m_Height, Sprite.m_pSet->m_Gridx, Sprite.m_pSet->m_Gridy,
			Sprite.m_X, Sprite.m_Y, Sprite.m_W, Sprite.m_H, X, Y, Width, Height))
		return Slot;

	const size_t PixelSize = Source.PixelSize();
	const size_t Pitch = Source.m_Width * PixelSize;
	const size_t RowBytes = Width * PixelSize;
	const uint8_t *pStart = Source.m_pData + Y * Pitch + X * PixelSize;
	for(size_t Candidate = 0; Candidate < Slot; ++Candidate)
	{
		const auto &Image = m_aImages[Candidate];
		if(!Image.m_pData || Image.m_Width != Width || Image.m_Height != Height || Image.m_Format != Source.m_Format)
			continue;
		// 先看中心像素排除常见的不同颜色，再比较所有字节，透明像素的 RGB 也参与判等。
		const size_t CenterX = Width / 2 * PixelSize;
		if(mem_comp(pStart + Height / 2 * Pitch + CenterX, Image.m_pData + Height / 2 * RowBytes + CenterX, PixelSize))
			continue;
		size_t Row = 0;
		while(Row < Height && mem_comp(pStart + Row * Pitch, Image.m_pData + Row * RowBytes, RowBytes) == 0)
			++Row;
		if(Row == Height)
			return Candidate;
	}
	return Slot;
}

bool CQmPreparedSkinTextures::PrepareVariant(size_t Variant, const CImageInfo &Source, const CDataSprite *pSprites, const IJob *pJob)
{
	if(Variant >= 2 || !pSprites)
		return false;
	const size_t First = Variant * CSkin::SPRITES_PER_VARIANT;
	bool Complete = true;
	for(size_t Index = 0; Index < CSkin::SPRITES_PER_VARIANT; ++Index)
	{
		if(pJob && pJob->State() == IJob::STATE_ABORTED)
			return false;
		const size_t Slot = First + Index;
		const auto &Sprite = pSprites[SpriteId(Index)];
		const size_t Owner = FindSource(Slot, Source, Sprite);
		if(Owner != Slot || ExtractSpriteImage(Source, &Sprite, m_aImages[Slot]))
			m_aSources[Slot] = static_cast<uint8_t>(Owner + 1);
		else
			Complete = false;
	}
	return Complete;
}

int CQmPreparedSkinTextures::UploadCount(size_t First) const
{
	int Count = 0;
	for(size_t Slot = First; Slot < CSkin::NUM_TEXTURE_SLOTS; ++Slot)
		Count += SourceSlot(Slot) == Slot;
	return Count;
}

bool CQmPreparedSkinTextures::UploadNext(IGraphics &Graphics, CSkin &Skin, size_t &Slot, const CImageInfo &Original, const CImageInfo &Colorable, const CDataSprite *pSprites, size_t *pPreparedBytes)
{
	if(Slot >= CSkin::NUM_TEXTURE_SLOTS || SourceSlot(Slot) != Slot || !pSprites || Skin.TextureSlot(Slot).IsValid())
		return false;
	const auto &Sprite = pSprites[SpriteId(Slot % CSkin::SPRITES_PER_VARIANT)];
	const CImageInfo &Source = Slot < CSkin::SPRITES_PER_VARIANT ? Original : Colorable;
	const bool Prepared = m_aSources[Slot] != 0;
	const size_t Bytes = pPreparedBytes && Prepared ? m_aImages[Slot].DataSize() : 0;
	IGraphics::CTextureHandle Texture;
	try
	{
		if(Prepared)
			Texture = Graphics.LoadTextureRawMove(m_aImages[Slot], 0, Sprite.m_pName);
		else
			Texture = Graphics.LoadSpriteTexture(Source, std::nullopt, &Sprite);
	}
	catch(const std::bad_alloc &)
	{
		return false;
	}
	if(!Texture.IsValid() || Texture.IsNullTexture())
		return false;
	Skin.TextureSlot(Slot) = Texture;
	++Slot;
	if(pPreparedBytes)
		*pPreparedBytes = Bytes;
	while(Slot < CSkin::NUM_TEXTURE_SLOTS && SourceSlot(Slot) != Slot)
	{
		const auto Owner = Skin.TextureSlot(SourceSlot(Slot));
		if(!Owner.IsValid() || Owner.IsNullTexture() || Skin.TextureSlot(Slot).IsValid())
			return false;
		Skin.TextureSlot(Slot) = Owner;
		Skin.m_TextureAliases |= 1u << Slot;
		++Slot;
	}
	return true;
}

bool CSkins::PrepareSkinData(const char *pName, SQmSkinSourceData &Data, const IJob *pJob)
{
	const auto Cancelled = [pJob] { return pJob && pJob->State() == IJob::STATE_ABORTED; };
	if(Cancelled())
		return false;
	Data.m_pPreparedTextures.reset();
	const auto SpriteSpec = [](int Id) {
		const auto &Sprite = g_pData->m_aSprites[Id];
		return SSkinSpriteSpec{Sprite.m_pSet->m_Gridx, Sprite.m_pSet->m_Gridy, Sprite.m_X, Sprite.m_Y, Sprite.m_W, Sprite.m_H};
	};
	const auto Body = SpriteSpec(SPRITE_TEE_BODY);
	const auto BodyOutline = SpriteSpec(SPRITE_TEE_BODY_OUTLINE);
	const auto Feet = SpriteSpec(SPRITE_TEE_FOOT);
	const auto FeetOutline = SpriteSpec(SPRITE_TEE_FOOT_OUTLINE);
	SSkinDataPlan Plan;
	if(!BuildSkinDataPlan(Data.m_Info, Body, BodyOutline, Feet, FeetOutline, Plan))
	{
		log_error("skins", "Skin data is invalid (w=%" PRIzu ", h=%" PRIzu ", format=%s): %s", Data.m_Info.m_Width, Data.m_Info.m_Height, Data.m_Info.FormatName(), pName);
		Data.m_Info.Free();
		return false;
	}

	if(Cancelled())
		return false;
	const size_t BodyWidth = Body.m_W * (Data.m_Info.m_Width / Body.m_GridX);
	const size_t BodyHeight = Body.m_H * (Data.m_Info.m_Height / Body.m_GridY);

	const size_t PixelStep = Data.m_Info.PixelSize();
	const size_t Pitch = Data.m_Info.m_Width * PixelStep;

	// 只统计身体区域中透明度超过阈值的像素。
	{
		int64_t aColors[3] = {0};
		for(size_t y = 0; y < BodyHeight; y++)
		{
			for(size_t x = 0; x < BodyWidth; x++)
			{
				const size_t Offset = y * Pitch + x * PixelStep;
				if(Data.m_Info.m_pData[Offset + 3] > 128)
				{
					for(size_t c = 0; c < 3; c++)
					{
						aColors[c] += Data.m_Info.m_pData[Offset + c];
					}
				}
			}
		}
		const vec3 NormalizedColor = normalize(vec3(aColors[0], aColors[1], aColors[2]));
		Data.m_BloodColor = ColorRGBA(NormalizedColor.x, NormalizedColor.y, NormalizedColor.z);
	}

	if(Cancelled())
		return false;
	Data.m_Metrics.Reset();
	Data.m_Metrics.m_Body.m_Width = Plan.m_Body.m_Width;
	Data.m_Metrics.m_Body.m_Height = Plan.m_Body.m_Height;
	Data.m_Metrics.m_Body.m_OffsetX = Plan.m_Body.m_OffsetX;
	Data.m_Metrics.m_Body.m_OffsetY = Plan.m_Body.m_OffsetY;
	Data.m_Metrics.m_Body.m_MaxWidth = Plan.m_Body.m_MaxWidth;
	Data.m_Metrics.m_Body.m_MaxHeight = Plan.m_Body.m_MaxHeight;
	Data.m_Metrics.m_Feet.m_Width = Plan.m_Feet.m_Width;
	Data.m_Metrics.m_Feet.m_Height = Plan.m_Feet.m_Height;
	Data.m_Metrics.m_Feet.m_OffsetX = Plan.m_Feet.m_OffsetX;
	Data.m_Metrics.m_Feet.m_OffsetY = Plan.m_Feet.m_OffsetY;
	Data.m_Metrics.m_Feet.m_MaxWidth = Plan.m_Feet.m_MaxWidth;
	Data.m_Metrics.m_Feet.m_MaxHeight = Plan.m_Feet.m_MaxHeight;

	// 先产出与原图独立的轮廓、头像和原色精灵。只有提取失败、上传仍需原图兜底时
	// 才复制一整份 RGBA，否则把刚解码的存储直接交给可着色版本复用。
	Data.m_SourceWidth = Data.m_Info.m_Width;
	Data.m_SourceHeight = Data.m_Info.m_Height;
	Data.m_PreparedVisuals = QmPrepareOriginalSkinVisuals(Data.m_Info, g_pData->m_aSprites);
	if(Cancelled())
		return false;
	auto pPrepared = std::make_unique<CQmPreparedSkinTextures>();
	const bool CompleteOriginal = pPrepared->PrepareVariant(0, Data.m_Info, g_pData->m_aSprites, pJob);
	if(Cancelled())
		return false;
	if(CompleteOriginal)
		Data.m_InfoGrayscale = std::move(Data.m_Info);
	else
		Data.m_InfoGrayscale = Data.m_Info.DeepCopy();
	if(Data.m_InfoGrayscale.m_pData == nullptr)
	{
		log_error("skins", "Failed to allocate grayscale skin: %s", pName);
		return false;
	}
	ConvertToGrayscale(Data.m_InfoGrayscale);
	if(Cancelled())
		return false;

	size_t aFreq[256] = {0};
	uint8_t OrgWeight = 1;
	constexpr uint8_t NewWeight = 192;

	// 保持原有亮度直方图的阈值和并列处理规则。
	for(size_t y = 0; y < BodyHeight; y++)
	{
		for(size_t x = 0; x < BodyWidth; x++)
		{
			const size_t Offset = y * Pitch + x * PixelStep;
			if(Data.m_InfoGrayscale.m_pData[Offset + 3] > 128)
			{
				aFreq[Data.m_InfoGrayscale.m_pData[Offset]]++;
			}
		}
	}

	if(Cancelled())
		return false;
	for(int i = 1; i < 256; i++)
	{
		if(aFreq[OrgWeight] < aFreq[i])
		{
			OrgWeight = i;
		}
	}

	// 保留原浮点运算顺序和截断规则。每个亮度只做一次映射，包含透明像素的 RGB。
	uint8_t aRemap[256];
	for(int Value = 0; Value < 256; ++Value)
	{
		if(Value <= OrgWeight)
			aRemap[Value] = static_cast<uint8_t>((Value / static_cast<float>(OrgWeight)) * NewWeight);
		else
			aRemap[Value] = static_cast<uint8_t>(((Value - OrgWeight) / static_cast<float>(255 - OrgWeight)) * (255 - NewWeight) + NewWeight);
	}
	for(size_t y = 0; y < BodyHeight; y++)
	{
		for(size_t x = 0; x < BodyWidth; x++)
		{
			const size_t Offset = y * Pitch + x * PixelStep;
			const uint8_t v = aRemap[Data.m_InfoGrayscale.m_pData[Offset]];
			Data.m_InfoGrayscale.m_pData[Offset] = v;
			Data.m_InfoGrayscale.m_pData[Offset + 1] = v;
			Data.m_InfoGrayscale.m_pData[Offset + 2] = v;
		}
	}

	if(Cancelled())
		return false;
	const bool CompleteColorable = pPrepared->PrepareVariant(1, Data.m_InfoGrayscale, g_pData->m_aSprites, pJob);
	if(Cancelled())
		return false;
	// 聊天头像只读取身体、脚及其轮廓和普通眼睛。五个部件同源时共用不可变的离线副本。
	bool SameAvatar = true;
	for(const size_t Index : QM_SKIN_AVATAR_SPRITES)
	{
		if(!pPrepared->VariantsShare(Index))
		{
			SameAvatar = false;
			break;
		}
	}
	if(SameAvatar)
		Data.m_PreparedVisuals.m_pColorableAvatar = Data.m_PreparedVisuals.m_pOriginalAvatar;
	else
		Data.m_PreparedVisuals.m_pColorableAvatar = QmPrepareSkinChatAvatar(Data.m_InfoGrayscale, g_pData->m_aSprites);
	if(CompleteColorable)
		Data.m_InfoGrayscale.Free();
	if(Cancelled())
		return false;
	Data.m_Metrics.m_Hand = MeasureHand(pPrepared->Image(0, 4), pPrepared->Image(0, 5));
	Data.m_pPreparedTextures = std::move(pPrepared);

	return true;
}

bool SQmSkinSourceData::UploadNext(IGraphics &Graphics, CSkin &Skin, size_t *pPreparedBytes)
{
	return m_pPreparedTextures && m_pPreparedTextures->UploadNext(Graphics, Skin, m_UploadSlot, m_Info, m_InfoGrayscale, g_pData->m_aSprites, pPreparedBytes);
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

CQmSkinDownloadJob::CQmSkinDownloadJob(IStorage *pStorage, const char *pName, TPrepare Prepare, std::shared_ptr<IHttpRequest> pResponse, EPriority Priority, bool CompareRemote) :
	CQmSkinSourceJob(pName, Priority),
	m_pStorage(pStorage),
	m_Prepare(Prepare),
	m_pResponse(std::move(pResponse)),
	m_CompareRemote(CompareRemote)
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
	std::optional<SHA256_DIGEST> CacheDigest;
	bool Decoded = false;
	// 解码结束便归还响应引用。之后的预处理和分帧上传只消费独立像素。
	if(auto pResponse = std::move(m_pResponse))
	{
		const auto *pBytes = std::exchange(m_pResponseData, nullptr);
		if(!pBytes || m_ResponseSize == 0)
			return;
		Decoded = CImageLoader::LoadPng(pBytes, m_ResponseSize, m_aName, Data.m_Info);
	}
	else
	{
		char aPath[IO_MAX_PATH_LENGTH];
		str_format(aPath, sizeof(aPath), "downloadedskins/%s.png", m_aName);
		Data.ReadLastModified(m_pStorage, aPath, IStorage::TYPE_SAVE);
		void *pPngData = nullptr;
		unsigned PngSize = 0;
		const bool Read = State() != STATE_ABORTED && m_pStorage->ReadFile(aPath, IStorage::TYPE_SAVE, &pPngData, &PngSize);
		const std::unique_ptr<void, decltype(&free)> pFile(pPngData, free);
		if(!Read)
			return;
		if(State() != STATE_ABORTED)
			Decoded = CImageLoader::LoadPng(pFile.get(), PngSize, aPath, Data.m_Info);
		if(Decoded && m_CompareRemote && PngSize <= CQmSkinDownloadSession::MAX_RESPONSE_SIZE && State() != STATE_ABORTED)
			CacheDigest = sha256(pFile.get(), PngSize);
	}
	if(State() == STATE_ABORTED)
		return;
	if(!Decoded || !m_Prepare(m_aName, Data, this))
	{
		if(State() != STATE_ABORTED)
			log_error("skins", "Failed to load skin '%s'", m_aName);
		return;
	}
	if(State() == STATE_ABORTED)
		return;
	m_Data = std::move(Data);
	m_CacheDigest = CacheDigest;
}
