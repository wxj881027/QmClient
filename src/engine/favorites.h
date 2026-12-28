#ifndef ENGINE_FAVORITES_H
#define ENGINE_FAVORITES_H

#include "kernel.h"

#include <base/types.h>

#include <engine/shared/protocol.h>

#include <cstdint>
#include <memory>

class IConfigManager;

class IFavorites : public IInterface
{
	MACRO_INTERFACE("favorites")

protected:
	virtual void OnConfigSave(IConfigManager *pConfigManager) = 0;

public:
	class CEntry
	{
	public:
		int m_NumAddrs;
		NETADDR m_aAddrs[MAX_SERVER_ADDRESSES];
		bool m_AllowPing;
	};

	struct SStatus
	{
		TRISTATE m_Favorite;
		TRISTATE m_AllowPing;
	};

	// 修订号为 0 的实现不承诺缓存有效，浏览器会在每次排序时重新查询。
	virtual uint64_t Revision() const { return 0; }
	virtual SStatus GetStatus(const NETADDR *pAddrs, int NumAddrs) const
	{
		return {IsFavorite(pAddrs, NumAddrs), IsPingAllowed(pAddrs, NumAddrs)};
	}
	virtual TRISTATE IsFavorite(const NETADDR *pAddrs, int NumAddrs) const = 0;
	// Only considers the addresses that are actually favorites.
	virtual TRISTATE IsPingAllowed(const NETADDR *pAddrs, int NumAddrs) const = 0;
	virtual void Add(const NETADDR *pAddrs, int NumAddrs) = 0;
	// Only considers the addresses that are actually favorites.
	virtual void AllowPing(const NETADDR *pAddrs, int NumAddrs, bool AllowPing) = 0;
	virtual void Remove(const NETADDR *pAddrs, int NumAddrs) = 0;
	virtual void AllEntries(const CEntry **ppEntries, int *pNumEntries) = 0;

	// Pass the `IFavorites` instance as callback.
	static void ConfigSaveCallback(IConfigManager *pConfigManager, void *pUserData);
};

std::unique_ptr<IFavorites> CreateFavorites();
#endif // ENGINE_FAVORITES_H
