#ifndef GAME_MAP_MAP_RENDER_ITEMS_H
#define GAME_MAP_MAP_RENDER_ITEMS_H

#include <base/mem.h>

#include <engine/map.h>

#include <game/mapitems.h>

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <limits>
#include <optional>
#include <span>
#include <type_traits>

namespace MapRenderItems
{
	enum class EDataCountPolicy
	{
		REQUIRE_ALL,
		ALLOW_PARTIAL,
	};

	// 读取值快照；旧版只含 v1 字段，不能借用成完整 v2 对象读取扩展。
	inline std::optional<CMapItemImage_v2> ReadImage(IMap &Map, int ItemIndex)
	{
		if(ItemIndex < 0 || ItemIndex >= Map.NumItems())
			return std::nullopt;
		const int ItemSize = Map.GetItemSize(ItemIndex);
		if(ItemSize < static_cast<int>(sizeof(CMapItemImage_v1)))
			return std::nullopt;
		int Type;
		const auto *pBase = static_cast<const CMapItemImage_v1 *>(Map.GetItem(ItemIndex, &Type));
		if(pBase == nullptr || Type != MAPITEMTYPE_IMAGE)
			return std::nullopt;
		if(pBase->m_Version > 1 && ItemSize < static_cast<int>(sizeof(CMapItemImage_v2)))
			return std::nullopt;
		CMapItemImage_v2 Image{};
		static_cast<CMapItemImage_v1 &>(Image) = *pBase;
		Image.m_MustBe1 = pBase->m_Version > 1 ? static_cast<const CMapItemImage_v2 *>(pBase)->m_MustBe1 : 1;
		return Image;
	}

	// 只读取实际消费的前缀，废弃的 SoundDataSize 不参与解码长度判断。
	inline std::optional<CMapItemSound> ReadSound(IMap &Map, int ItemIndex)
	{
		if(ItemIndex < 0 || ItemIndex >= Map.NumItems() ||
			Map.GetItemSize(ItemIndex) < static_cast<int>(offsetof(CMapItemSound, m_SoundDataSize)))
			return std::nullopt;
		int Type;
		const auto *pItem = static_cast<const CMapItemSound *>(Map.GetItem(ItemIndex, &Type));
		if(pItem == nullptr || Type != MAPITEMTYPE_SOUND)
			return std::nullopt;
		CMapItemSound Sound{};
		Sound.m_Version = pItem->m_Version;
		Sound.m_External = pItem->m_External;
		Sound.m_SoundName = pItem->m_SoundName;
		Sound.m_SoundData = pItem->m_SoundData;
		return Sound;
	}

	// 未支持的版本只读取版本前缀，保留消费者原有的跳过行为。
	// 名称仅在完整尾部存在时复制；需要名称的调用者仍须检查完整尺寸。
	inline std::optional<CMapItemLayerSounds> ReadSoundLayer(IMap &Map, int ItemIndex)
	{
		if(ItemIndex < 0 || ItemIndex >= Map.NumItems())
			return std::nullopt;
		const int ItemSize = Map.GetItemSize(ItemIndex);
		if(ItemSize < static_cast<int>(offsetof(CMapItemLayerSounds, m_NumSources)))
			return std::nullopt;
		int Type;
		const auto *pItem = static_cast<const CMapItemLayerSounds *>(Map.GetItem(ItemIndex, &Type));
		if(pItem == nullptr || Type != MAPITEMTYPE_LAYER ||
			(pItem->m_Layer.m_Type != LAYERTYPE_SOUNDS && pItem->m_Layer.m_Type != LAYERTYPE_SOUNDS_DEPRECATED))
			return std::nullopt;
		CMapItemLayerSounds Layer{};
		Layer.m_Layer = pItem->m_Layer;
		Layer.m_Version = pItem->m_Version;
		if(Layer.m_Version < 1 || Layer.m_Version > 2)
			return Layer;
		if(ItemSize < static_cast<int>(offsetof(CMapItemLayerSounds, m_aName)))
			return std::nullopt;
		Layer.m_NumSources = pItem->m_NumSources;
		Layer.m_Data = pItem->m_Data;
		Layer.m_Sound = pItem->m_Sound;
		if(ItemSize >= static_cast<int>(sizeof(CMapItemLayerSounds)))
		{
			for(size_t i = 0; i < std::size(Layer.m_aName); ++i)
				Layer.m_aName[i] = pItem->m_aName[i];
		}
		return Layer;
	}

	// 包络渲染只消费固定前缀；编辑器读取名称/同步字段前另查相应尾部。
	inline std::optional<CMapItemEnvelope> ReadEnvelope(IMap &Map, int ItemIndex)
	{
		if(ItemIndex < 0 || ItemIndex >= Map.NumItems())
			return std::nullopt;
		const int ItemSize = Map.GetItemSize(ItemIndex);
		if(ItemSize < static_cast<int>(offsetof(CMapItemEnvelope_v1, m_aName)))
			return std::nullopt;
		int Type;
		const auto *pItem = static_cast<const CMapItemEnvelope_v1 *>(Map.GetItem(ItemIndex, &Type));
		if(pItem == nullptr || Type != MAPITEMTYPE_ENVELOPE)
			return std::nullopt;
		CMapItemEnvelope Envelope{};
		Envelope.m_Version = pItem->m_Version;
		Envelope.m_Channels = pItem->m_Channels;
		Envelope.m_StartPoint = pItem->m_StartPoint;
		Envelope.m_NumPoints = pItem->m_NumPoints;
		if(ItemSize >= static_cast<int>(sizeof(CMapItemEnvelope_v1)))
		{
			for(size_t i = 0; i < std::size(Envelope.m_aName); ++i)
				Envelope.m_aName[i] = pItem->m_aName[i];
		}
		if(Envelope.m_Version >= 2 && ItemSize >= static_cast<int>(sizeof(CMapItemEnvelope)))
			Envelope.m_Synchronized = static_cast<const CMapItemEnvelope *>(pItem)->m_Synchronized;
		return Envelope;
	}

	// 返回地图拥有的固定头；名称是可选尾部，使用名称的调用方还须检查完整尺寸。
	inline CMapItemLayerQuads *QuadLayer(IMap &Map, int ItemIndex)
	{
		if(ItemIndex < 0 || ItemIndex >= Map.NumItems() ||
			Map.GetItemSize(ItemIndex) < static_cast<int>(offsetof(CMapItemLayerQuads, m_aName)))
			return nullptr;
		int Type;
		auto *pLayer = static_cast<CMapItemLayerQuads *>(Map.GetItem(ItemIndex, &Type));
		if(pLayer == nullptr || Type != MAPITEMTYPE_LAYER || pLayer->m_Layer.m_Type != LAYERTYPE_QUADS)
			return nullptr;
		return pLayer;
	}

	// 返回的借用在 UnloadData/地图销毁前有效；部分数量仅用于既有前缀回退。
	template<typename T>
	inline std::span<T> ReadDataItems(IMap &Map, int DataIndex, int NumItems,
		EDataCountPolicy Policy = EDataCountPolicy::REQUIRE_ALL, bool Swap = true)
	{
		if(NumItems <= 0 || DataIndex < 0 || DataIndex >= Map.NumData())
			return {};
		auto *pData = static_cast<T *>(Swap ? Map.GetDataSwapped(DataIndex) : Map.GetData(DataIndex));
		if(pData == nullptr)
			return {};
		const int Size = Map.GetDataSize(DataIndex);
		if(Size < 0)
			return {};
		const size_t Available = static_cast<size_t>(Size) / sizeof(T);
		const size_t Count = static_cast<size_t>(NumItems);
		const size_t ResultCount = Policy == EDataCountPolicy::ALLOW_PARTIAL ? std::min(Count, Available) : Count;
		if(ResultCount > Available)
			return {};
		return {pData, ResultCount};
	}

	// 瓦片保持原始字节序；读失败或容量不足时不修改目标数组。
	template<typename T>
	inline bool CopyTileData(IMap &Map, int DataIndex, std::span<T> Destination)
	{
		static_assert(std::is_trivially_copyable_v<T>);
		if(Destination.empty() || Destination.size() > static_cast<size_t>(std::numeric_limits<int>::max()))
			return false;
		const auto Data = ReadDataItems<T>(Map, DataIndex, static_cast<int>(Destination.size()), EDataCountPolicy::REQUIRE_ALL, false);
		if(Data.empty())
			return false;
		mem_copy(Destination.data(), Data.data(), Data.size_bytes());
		return true;
	}

	// Layer 的固定字段须完整；保留四边形既有的解码前尺寸检查。
	inline std::span<CQuad> QuadData(IMap &Map, const CMapItemLayerQuads &Layer, bool Swap = true)
	{
		if(Layer.m_NumQuads <= 0 || Layer.m_Data < 0 || Layer.m_Data >= Map.NumData())
			return {};
		const size_t Count = static_cast<size_t>(Layer.m_NumQuads);
		const auto Fits = [Count](int Size) { return Size >= 0 && Count <= static_cast<size_t>(Size) / sizeof(CQuad); };
		if(!Fits(Map.GetDataSize(Layer.m_Data)))
			return {};
		return ReadDataItems<CQuad>(Map, Layer.m_Data, Layer.m_NumQuads, EDataCountPolicy::REQUIRE_ALL, Swap);
	}

	// 文件工作线程预读在渲染阶段会借用的装饰数据。物理层由碰撞初始化独立处理。
	template<typename TCanceled>
	void PrefetchDesignResources(IMap &Map, TCanceled &&Canceled, bool PrefetchSoundSources = false)
	{
		// 仅游戏地图需要声源。预读只解压位置和形状，音频数据由独立解码任务按需读取。
		int SoundStart = 0, SoundCount = 0;
		if(PrefetchSoundSources)
		{
			Map.GetType(MAPITEMTYPE_SOUND, &SoundStart, &SoundCount);
			SoundCount = std::min<int>(SoundCount, MAX_MAPSOUNDS);
		}
		int Start, Count;
		Map.GetType(MAPITEMTYPE_LAYER, &Start, &Count);
		for(int Index = Start; Index < Start + Count && !Canceled(); ++Index)
		{
			const int ItemSize = Map.GetItemSize(Index);
			if(ItemSize < static_cast<int>(sizeof(CMapItemLayer)))
				continue;
			const auto *pLayer = static_cast<const CMapItemLayer *>(Map.GetItem(Index));
			if(!pLayer)
				continue;
			if(pLayer->m_Type == LAYERTYPE_TILES && ItemSize >= static_cast<int>(sizeof(CMapItemLayerTilemap_v2)))
			{
				const auto *pTile = reinterpret_cast<const CMapItemLayerTilemap_v2 *>(pLayer);
				if(pTile->m_Flags == 0)
					Map.GetData(pTile->m_Data);
			}
			else if(pLayer->m_Type == LAYERTYPE_QUADS)
			{
				if(const auto *pQuads = QuadLayer(Map, Index))
					QuadData(Map, *pQuads);
			}
			else if(SoundCount > 0 && pLayer->m_Type == LAYERTYPE_SOUNDS)
			{
				const auto Layer = ReadSoundLayer(Map, Index);
				if(!Layer || Layer->m_Version < 1 || Layer->m_Version > 2 || Layer->m_Sound < 0 || Layer->m_Sound >= SoundCount)
					continue;
				if(ReadSound(Map, SoundStart + Layer->m_Sound))
					ReadDataItems<CSoundSource>(Map, Layer->m_Data, Layer->m_NumSources, EDataCountPolicy::ALLOW_PARTIAL);
			}
		}
		Map.GetType(MAPITEMTYPE_IMAGE, &Start, &Count);
		for(int Index = Start; Index < Start + Count && !Canceled(); ++Index)
			if(const auto Image = ReadImage(Map, Index))
				Map.GetDataString(Image->m_ImageName);
	}
}

#endif
