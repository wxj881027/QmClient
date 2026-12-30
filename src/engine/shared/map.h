/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef ENGINE_SHARED_MAP_H
#define ENGINE_SHARED_MAP_H

#include "datafile.h"

#include <base/borrowed_allocator.h>
#include <base/types.h>

#include <engine/map.h>

#include <functional>
#include <vector>

class CLineReader;
class CMapItemLayerTilemap;
class CMapItemLayerTilemap_v2;

class CMap : public IEngineMap
{
	CDataFileReader m_DataFile;
	std::vector<bool> m_vLayerData;
	bool m_LayerDataPinned = false;
	IStorage *m_pStorage;

public:
	explicit CMap(IStorage *pStorage = nullptr);

	CDataFileReader *GetReader() { return &m_DataFile; }

	enum class ESettingsImport
	{
		UNCHANGED,
		PREPARED,
		FAILED,
	};
	[[nodiscard]] ESettingsImport PrepareSettingsImport(CLineReader &LineReader, CDataFileWriter &Writer);

	int GetDataSize(int Index) const override;
	void *GetData(int Index) override;
	void *PrepareData(int Index, const std::function<bool()> &Cancelled) override;
	bool CanReadCompressedData(int Index) const override
	{
		return !IsLayerDataPinned(Index) && m_DataFile.CanReadCompressedData(Index);
	}
	bool ReadCompressedData(int Index, std::vector<unsigned char> &vData) override { return m_DataFile.ReadCompressedData(Index, vData); }
	void *GetDataSwapped(int Index) override;
	const char *GetDataString(int Index) override;
	[[nodiscard]] void *TakeData(int Index) override;
	void UnloadData(int Index) override;
	void PinLayerData() override { m_LayerDataPinned = true; }
	int NumData() const override;

	int GetItemSize(int Index) override;
	void *GetItem(int Index, int *pType = nullptr, int *pId = nullptr) override;
	void GetType(int Type, int *pStart, int *pNum) override;
	int FindItemIndex(int Type, int Id) override;
	void *FindItem(int Type, int Id) override;
	int NumItems() const override;

	[[nodiscard]] bool Load(const char *pMapName, int StorageType) override;
	struct SLoadOptions
	{
		// 只有文件操作会随已发布的 reader 继续使用。分配器和回调只在 Load 期间借用。
		IAllocationResource *m_pPreparationMemory = nullptr;
		CDataFileReader::IOperations *m_pOperations = nullptr;
		std::function<bool()> m_Cancelled{};
		// 连接指定了地图标识时，在展开瓦片和准备碰撞前排除同名的其他版本。
		std::function<bool(const SHA256_DIGEST &, unsigned)> m_AcceptIdentity{};
	};
	[[nodiscard]] bool Load(const char *pMapName, int StorageType, const SLoadOptions &Options);
	void Adopt(CMap &&Other);
	// 后台已绑定地图的图层索引指向被接管的文件内存，移交时只更新地图接口。
	void Adopt(CMap &&Other, class CLayers &PreparedLayers);
	void Unload() override;
	bool IsLoaded() const override;
	bool IsDataFailed(int Index) const override;
	IOHANDLE File() const override;

	SHA256_DIGEST Sha256() const override;
	unsigned Crc() const override;
	int Size() const override;

	// map_generator 等本地工具需要直接解包 tileskip 数据
	static bool ExtractTiles(class CTile *pDest, size_t DestSize, const class CTile *pSrc, size_t SrcSize);
	// 完整校验压缩流后才分配；分配器返回可交由 free 回收的缓冲，成功时由调用方接管。
	static class CTile *DecodeTileskip(size_t DestSize, const class CTile *pSrc, size_t SrcSize, const std::function<void *(size_t)> &Allocate = {});
	// 接收方可在校验与分配前限制展开字节数，避免分配其长度接口无法表示的缓冲。
	static class CTile *DecodeTileskip(size_t DestSize, const class CTile *pSrc, size_t SrcSize, const std::function<void *(size_t)> &Allocate, size_t MaxBytes, const std::function<bool()> &Cancelled = {});

private:
	bool IsLayerDataPinned(int Index) const
	{
		return m_LayerDataPinned && Index >= 0 && static_cast<size_t>(Index) < m_vLayerData.size() && m_vLayerData[Index];
	}
	static bool ValidateTileskip(size_t DestSize, const class CTile *pSrc, size_t SrcSize, const std::function<bool()> &Cancelled = {});
	static bool ExtractValidatedTiles(class CTile *pDest, size_t DestSize, const class CTile *pSrc, size_t SrcSize, const std::function<bool()> &Cancelled = {});
	static bool ValidateMapVersion(CDataFileReader &NewDataFile);
	bool UpgradeAndValidateTilesLayerItem(CDataFileReader &NewDataFile, int GroupIndex, int LayerIndex,
		CMapItemLayerTilemap_v2 *pLayerTilemapBase, int LayerItemIndex, size_t LayerItemSize);
	bool ValidateAndUnpackTilesLayerData(CDataFileReader &NewDataFile, int GroupIndex, int LayerIndex, const CMapItemLayerTilemap *pLayerTilemap,
		const CMapItemLayerTilemap &GameLayer, std::vector<bool> &vTileData, int64_t &MapDataBytes);
};

#endif
