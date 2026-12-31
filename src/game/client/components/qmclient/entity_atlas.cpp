#include "entity_atlas.h"

#include "map_image_decode_job.h"

#include <base/math.h>
#include <base/mem.h>

#include <engine/engine.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/shared/jobs.h>

#include <game/map/qm_entity_overlay_tint.h>
#include <game/map/qm_moving_tiles.h>
#include <game/mapitems.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <new>
#include <span>
#include <utility>

static void ApplyEntityOverlayTintToTile(CImageInfo &Image, size_t OffsetX, size_t OffsetY, size_t Width, size_t Height, const ColorRGBA &Tint)
{
	if(Tint.r >= 0.999f && Tint.g >= 0.999f && Tint.b >= 0.999f && Tint.a >= 0.999f)
		return;

	for(size_t y = 0; y < Height; ++y)
	{
		for(size_t x = 0; x < Width; ++x)
		{
			const size_t PixelX = OffsetX + x;
			const size_t PixelY = OffsetY + y;
			const ColorRGBA Source = Image.PixelColor(PixelX, PixelY);
			if(Source.a <= 0.0f)
				continue;
			Image.SetPixelColor(PixelX, PixelY, QmTintEntityOverlayPixel(Source, Tint));
		}
	}
}

bool CEntityAtlasQueue::ValidTile(int LayerType, bool EntitiesAreMasked, EMapImageModType EntitiesModType, int TileIndex)
{
	if(LayerType < 0 || LayerType >= MAP_IMAGE_ENTITY_LAYER_TYPE_COUNT || TileIndex < 0 || TileIndex >= 256 || TileIndex == TILE_AIR)
		return false;
	if(!EntitiesAreMasked)
		return true;

	if(EntitiesModType == MAP_IMAGE_MOD_TYPE_DDNET || EntitiesModType == MAP_IMAGE_MOD_TYPE_DDRACE)
	{
		if(EntitiesModType == MAP_IMAGE_MOD_TYPE_DDNET || TileIndex != TILE_SPEED_BOOST_OLD)
		{
			if(LayerType == MAP_IMAGE_ENTITY_LAYER_TYPE_ALL_EXCEPT_SWITCH &&
				!IsValidGameTile(TileIndex) &&
				!IsValidFrontTile(TileIndex) &&
				!IsValidSpeedupTile(TileIndex) &&
				!IsValidTeleTile(TileIndex) &&
				!IsValidTuneTile(TileIndex))
			{
				return false;
			}
			else if(LayerType == MAP_IMAGE_ENTITY_LAYER_TYPE_SWITCH &&
				!IsValidSwitchTile(TileIndex))
			{
				return false;
			}
		}
	}
	else if(EntitiesModType == MAP_IMAGE_MOD_TYPE_RACE && IsCreditsTile(TileIndex))
	{
		return false;
	}
	else if(EntitiesModType == MAP_IMAGE_MOD_TYPE_FNG && IsCreditsTile(TileIndex))
	{
		return false;
	}
	else if(EntitiesModType == MAP_IMAGE_MOD_TYPE_VANILLA && IsCreditsTile(TileIndex))
	{
		return false;
	}
	return true;
}

// 每个图集只有一个所有者，完成后直接交给图形队列。未选中的砖和网格边缘保持透明。
static bool AllocateEntityAtlas(const CImageInfo &Source, CImageInfo &Atlas)
{
	size_t Size = 0;
	if(!Source.DataSize(Size) || !Size)
		return false;
	Atlas.m_Width = Source.m_Width;
	Atlas.m_Height = Source.m_Height;
	Atlas.m_Format = Source.m_Format;
	Atlas.m_pData = static_cast<uint8_t *>(calloc(1, Size));
	return Atlas.m_pData != nullptr;
}

static bool BuildEntityLayer(const CImageInfo &Source, CImageInfo &Atlas, int Layer, bool Masked, EMapImageModType Mod,
	const ColorRGBA &FreezeTint, const IJob *pJob)
{
	if(!AllocateEntityAtlas(Source, Atlas))
		return false;
	const size_t Width = Source.m_Width / 16;
	const size_t Height = Source.m_Height / 16;
	bool aCopy[256]{};
	bool aTint[256]{};
	for(int Tile = 0; Tile < 256; ++Tile)
	{
		if(!CEntityAtlasQueue::ValidTile(Layer, Masked, Mod, Tile))
			continue;
		const int Index = Layer == MAP_IMAGE_ENTITY_LAYER_TYPE_SWITCH && Tile == TILE_SWITCHTIMEDOPEN ? 8 : Tile;
		aCopy[Index] = true;
		aTint[Index] = QmIsFreezeEntityOverlayTile(Tile);
	}

	// 同一行中连续可见的砖只遍历一次像素行，避免每一砖单独发起逐行复制。
	for(int Row = 0; Row < 256; Row += 16)
	{
		if(pJob && pJob->State() == IJob::STATE_ABORTED)
			return false;
		const size_t Y = (Row / 16) * Height;
		int Index = Row;
		while(Index < Row + 16)
		{
			if(!aCopy[Index])
			{
				++Index;
				continue;
			}
			const int First = Index;
			while(Index < Row + 16 && aCopy[Index])
				++Index;
			const size_t X = (First - Row) * Width;
			Atlas.CopyRectFrom(Source, X, Y, (Index - First) * Width, Height, X, Y);
			for(int Tile = First; Tile < Index; ++Tile)
				if(aTint[Tile])
					ApplyEntityOverlayTintToTile(Atlas, (Tile - Row) * Width, Y, Width, Height, FreezeTint);
		}
	}
	return true;
}

// 调用方已把 TILE_TUNE 转为灰度。同一个分区内只有灰度值影响 RGB，透明度原样保留。
// 只对图中实际出现的灰度调用原着色函数，调色板和索引只在本次构建期间有效。
static bool BuildTuneColors(const CImageInfo &Source, CImageInfo &Atlas, const IJob *pJob)
{
	if(!AllocateEntityAtlas(Source, Atlas))
		return false;
	const size_t Width = Source.m_Width / 16;
	const size_t Height = Source.m_Height / 16;
	if(Width == 0 || Height == 0)
		return true;
	const size_t Step = Source.PixelSize();
	const size_t SrcX = (TILE_TUNE % 16) * Width;
	const size_t SrcY = (TILE_TUNE / 16) * Height;
	const size_t Stride = Source.m_Width * Step;
	const uint8_t *pTune = Source.m_pData + SrcY * Stride + SrcX * Step;

	uint8_t aGray[256 * 3];
	uint8_t aRgb[256 * 3];
	size_t aOffset[256]{};
	CImageInfo Palette;
	Palette.m_Format = CImageInfo::FORMAT_RGB;
	Palette.m_Height = 1;
	Palette.m_pData = aRgb;
	if(Step >= 3)
	{
		bool aUsed[256]{};
		for(size_t Y = 0; Y < Height; ++Y)
		{
			if(pJob && pJob->State() == IJob::STATE_ABORTED)
				return false;
			const uint8_t *pRow = pTune + Y * Stride;
			for(size_t X = 0; X < Width; ++X)
				aUsed[pRow[X * Step]] = true;
		}
		for(int Value = 0; Value < 256; ++Value)
		{
			if(!aUsed[Value])
				continue;
			const size_t Offset = Palette.m_Width++ * 3;
			aOffset[Value] = Offset;
			aGray[Offset] = aGray[Offset + 1] = aGray[Offset + 2] = static_cast<uint8_t>(Value);
		}
	}

	for(int Tile = 1; Tile < 256; ++Tile)
	{
		if(pJob && pJob->State() == IJob::STATE_ABORTED)
			return false;
		const size_t StartX = Width * (Tile % 16);
		const size_t StartY = Height * (Tile / 16);
		if(Step < 3)
		{
			Atlas.CopyRectFrom(Source, SrcX, SrcY, Width, Height, StartX, StartY);
			continue;
		}
		mem_copy(aRgb, aGray, Palette.m_Width * 3);
		const float Hue = std::fmod((Tile - 1) * normalized_golden_angle, 1.0f);
		ColorizeWithHueRect(Palette, Hue, 0.75f, 0, 0, Palette.m_Width, 1);
		for(size_t Y = 0; Y < Height; ++Y)
		{
			const uint8_t *pSrc = pTune + Y * Stride;
			uint8_t *pDst = Atlas.m_pData + (StartY + Y) * Stride + StartX * Step;
			for(size_t X = 0; X < Width; ++X, pSrc += Step, pDst += Step)
			{
				std::memcpy(pDst, aRgb + aOffset[pSrc[0]], 3);
				if(Step == 4)
					pDst[3] = pSrc[3];
			}
		}
	}
	return true;
}

bool CEntityAtlasQueue::BuildTile(const CImageInfo &Source, COwnedImage &TileImage, int Layer, int Tile, const SStyle &Style)
{
	if(!Source.m_pData || !ValidTile(Layer, Style.m_Masked, Style.m_Mod, Tile))
		return false;
	const size_t Width = Source.m_Width / 16;
	const size_t Height = Source.m_Height / 16;
	if(!Width || !Height || !TileImage.Allocate(Width, Height, Source.m_Format))
		return false;
	const int Index = Layer == MAP_IMAGE_ENTITY_LAYER_TYPE_SWITCH && Tile == TILE_SWITCHTIMEDOPEN ? 8 : Tile;
	auto &Image = TileImage.Image();
	Image.CopyRectFrom(Source, (Index % 16) * Width, (Index / 16) * Height, Width, Height, 0, 0);
	if(QmIsFreezeEntityOverlayTile(Tile))
		ApplyEntityOverlayTintToTile(Image, 0, 0, Width, Height, Style.m_FreezeTint);
	return true;
}

void CEntityAtlasQueue::SMovingTiles::Prepare(const CImageInfo &Source, const IJob *pJob)
{
	for(int Type = 0; Type < static_cast<int>(EQmMovingTileType::NUM); ++Type)
	{
		if(pJob && pJob->State() == IJob::STATE_ABORTED)
			return;
		const int Tile = QmMovingTileEntityTile(static_cast<EQmMovingTileType>(Type));
		if(Tile >= 0 && Tile < 256 && !m_aTiles[Tile].Image().m_pData)
			BuildTile(Source, m_aTiles[Tile], MAP_IMAGE_ENTITY_LAYER_TYPE_ALL_EXCEPT_SWITCH, Tile, m_Style);
	}
}

std::shared_ptr<CMapImageDecodeJob> CEntityAtlasQueue::CreateDecodeJob(IStorage *pStorage, const char *pPath, bool Blank, std::shared_ptr<SMovingTiles> pMoving)
{
	class CDecodeJob final : public CMapImageDecodeJob
	{
		const bool m_Blank;
		std::shared_ptr<SMovingTiles> m_pMoving;

		void Run() override
		{
			CMapImageDecodeJob::Run();
			if(!m_Image.m_pData || State() == STATE_ABORTED)
				return;
			if(m_Blank)
				ClearImageToTransparent(m_Image);
			if(m_pMoving)
				m_pMoving->Prepare(m_Image, this);
			if(!m_Blank && State() != STATE_ABORTED)
				CEntityAtlasQueue::PrepareSource(m_Image);
		}

	public:
		CDecodeJob(IStorage *pJobStorage, const char *pJobPath, bool IsBlank, std::shared_ptr<SMovingTiles> pTiles) :
			CMapImageDecodeJob(pJobStorage, pJobPath, false, EPriority::BACKGROUND), m_Blank(IsBlank), m_pMoving(std::move(pTiles)) {}
	};

	return std::make_shared<CDecodeJob>(pStorage, pPath, Blank, std::move(pMoving));
}

void CEntityAtlasQueue::PrepareSource(CImageInfo &Source)
{
	const size_t Width = Source.m_Width / 16;
	const size_t Height = Source.m_Height / 16;
	ConvertToGrayscaleRect(Source, (TILE_TUNE % 16) * Width, (TILE_TUNE / 16) * Height, Width, Height);
}

bool CEntityAtlasQueue::Build(const CImageInfo &Source, CImageInfo &Atlas, int Step, const SStyle &Style, const IJob *pJob)
{
	if(!Source.m_pData || Atlas.m_pData || Step < 0 || Step > TUNE_COLORS || (pJob && pJob->State() == IJob::STATE_ABORTED))
		return false;
	const bool Ok = Step == TUNE_COLORS ?
				BuildTuneColors(Source, Atlas, pJob) :
				BuildEntityLayer(Source, Atlas, Step, Style.m_Masked, Style.m_Mod, Style.m_FreezeTint, pJob);
	if(!Ok)
		Atlas.Free();
	return Ok;
}

class CEntityAtlasQueue::CBuildJob final : public IJob
{
	const std::shared_ptr<const CImageInfo> m_pSource;
	const SStyle m_Style;
	const int m_Step;
	void Run() override { Build(*m_pSource, m_Output, m_Step, m_Style, this); }

public:
	using IJob::FinishPreparation;
	CImageInfo m_Output;
	CBuildJob(std::shared_ptr<const CImageInfo> pSource, const SStyle &Style, int Step) :
		IJob(EPriority::BACKGROUND), m_pSource(std::move(pSource)), m_Style(Style), m_Step(Step)
	{
		Abortable(true);
	}
	~CBuildJob() override { m_Output.Free(); }
};

CEntityAtlasQueue::~CEntityAtlasQueue()
{
	Reset();
}

bool CEntityAtlasQueue::Begin(std::shared_ptr<const CImageInfo> pSource, const SStyle &Style)
{
	Reset();
	size_t Bytes = 0;
	if(!pSource || !pSource->m_pData || pSource->m_Width < 16 || pSource->m_Height < 16 ||
		(pSource->m_Format != CImageInfo::FORMAT_RGB && pSource->m_Format != CImageInfo::FORMAT_RGBA) ||
		!pSource->DataSize(Bytes) || !Bytes)
		return false;
	m_pSource = std::move(pSource);
	m_Style = Style;
	// 小图允许两层并行。4096² 等大图仍只保留一份未提交结果。
	m_Window = Bytes <= 8 * 1024 * 1024 ? 2 : 1;
	return true;
}

void CEntityAtlasQueue::Reset()
{
	for(auto &pJob : m_apJobs)
	{
		if(pJob && !pJob->Finished())
			pJob->Abort();
		pJob.reset();
	}
	m_pSource.reset();
	m_Next = 0;
}

bool CEntityAtlasQueue::Prefetch(IEngine &Engine, bool NeedTune)
{
	if(!m_pSource)
		return false;
	const int End = std::min(m_Next + m_Window, TUNE_COLORS + static_cast<int>(NeedTune));
	int First = m_Next;
	while(First < End && m_apJobs[First])
		++First;
	if(First >= End)
		return true;

	// 一次提交相邻的图层。只接纳前缀时，后续图层等下一次上传完成后补交。
	std::array<std::shared_ptr<IJob>, 2> apBatch;
	int Count = 0;
	try
	{
		for(int Step = First; Step < End; ++Step)
		{
			m_apJobs[Step] = std::make_shared<CBuildJob>(m_pSource, m_Style, Step);
			apBatch[Count++] = m_apJobs[Step];
		}
	}
	catch(const std::bad_alloc &)
	{
		// 已准备的部分仍可提交。
	}
	size_t Accepted = 0;
	try
	{
		if(Count)
			Accepted = Engine.TryAddJobs(std::span(apBatch).first(static_cast<size_t>(Count)));
	}
	catch(...)
	{
		for(int Step = First; Step < First + Count; ++Step)
			m_apJobs[Step]->Abort();
	}
	for(int Step = First + static_cast<int>(Accepted); Step < First + Count; ++Step)
		m_apJobs[Step].reset();
	return m_apJobs[m_Next] != nullptr;
}

CEntityAtlasQueue::EResult CEntityAtlasQueue::Take(CImageInfo &Output, bool Required)
{
	if(!m_pSource || m_Next > TUNE_COLORS || Output.m_pData)
		return EResult::FAILED;
	auto &pJob = m_apJobs[m_Next];
	if(!Required && pJob && !pJob->Finished())
		return EResult::PENDING;
	if(pJob && (Required ? pJob->FinishPreparation() : pJob->State() == IJob::STATE_DONE) && pJob->m_Output.m_pData)
		Output = std::move(pJob->m_Output);
	else
	{
		if(!Required)
			return EResult::FAILED;
		pJob.reset();
		if(!Build(*m_pSource, Output, m_Next, m_Style))
			return EResult::FAILED;
	}
	pJob.reset();
	++m_Next;
	return EResult::READY;
}
