/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef ENGINE_MAP_H
#define ENGINE_MAP_H

#include "kernel.h"

#include <base/hash.h>
#include <base/types.h>

#include <functional>
#include <vector>

enum
{
	MAX_MAP_LENGTH = 128
};

class IStorage;

class IMap : public IInterface
{
	MACRO_INTERFACE("map")
public:
	virtual int GetDataSize(int Index) const = 0;
	virtual void *GetData(int Index) = 0;
	// 和 GetData 一样由地图持有数据，取消时允许后续加载重新读取。
	virtual void *PrepareData(int Index, const std::function<bool()> &Cancelled)
	{
		return Cancelled && Cancelled() ? nullptr : GetData(Index);
	}
	// 独立持有的 v4 压缩块可交给后台解码；缓存和需经过地图处理器的块走 GetData。
	virtual bool CanReadCompressedData(int) const { return false; }
	virtual bool ReadCompressedData(int, std::vector<unsigned char> &) { return false; }
	virtual void *GetDataSwapped(int Index) = 0;
	virtual const char *GetDataString(int Index) = 0;
	// 已解码且可卸载的块可整体转交，调用者用 free 释放。空指针表示仍按借用接口使用。
	[[nodiscard]] virtual void *TakeData(int) { return nullptr; }
	virtual void UnloadData(int Index) = 0;
	// 游戏层持有数据指针，按需卸载数据的地图实现需保留这些块。
	virtual void PinLayerData() {}
	virtual int NumData() const = 0;

	virtual int GetItemSize(int Index) = 0;
	virtual void *GetItem(int Index, int *pType = nullptr, int *pId = nullptr) = 0;
	virtual void GetType(int Type, int *pStart, int *pNum) = 0;
	virtual int FindItemIndex(int Type, int Id) = 0;
	virtual void *FindItem(int Type, int Id) = 0;
	virtual int NumItems() const = 0;
};

class IEngineMap : public IMap
{
	MACRO_INTERFACE("enginemap")
public:
	[[nodiscard]] virtual bool Load(const char *pMapName, int StorageType) = 0;
	virtual void Unload() = 0;
	virtual bool IsLoaded() const = 0;
	virtual bool IsDataFailed(int Index) const { return false; }
	virtual IOHANDLE File() const = 0;

	virtual SHA256_DIGEST Sha256() const = 0;
	virtual unsigned Crc() const = 0;
	virtual int Size() const = 0;
};

extern IEngineMap *CreateEngineMap(IStorage *pStorage = nullptr);

#endif
