#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_NAME_INDEX_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_NAME_INDEX_H

#include <base/str.h>

#include <array>
#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

inline bool SkinNameHasUpperCase(const char *pName)
{
	if(pName == nullptr)
		return false;
	for(const char *pCursor = pName; *pCursor != '\0'; ++pCursor)
		if(*pCursor >= 'A' && *pCursor <= 'Z')
			return true;
	return false;
}

/**
 * 皮肤名身份索引。
 *
 * 皮肤名在协议和磁盘文件名中保留原始大小写；查找和下载使用不区分大小写的身份键。
 * 索引保存身份键对应的 canonical 名称，下载 URL、缓存路径和显示名优先使用该名称。
 */
class CSkinNameIndex
{
public:
	// 已折叠的键可直接按字节哈希，不再分配临时字符串或再次遍历 UTF-8。
	struct SKeyHash
	{
		using is_transparent = void;
		size_t operator()(std::string_view Key) const noexcept { return std::hash<std::string_view>{}(Key); }
	};

	static std::string_view WriteKey(const char *pName, char (&aLower)[256])
	{
		if(pName == nullptr)
			return {};
		// 常见的 ASCII 名称直接折叠。多字节和超长名称仍走原有 UTF-8 截断规则。
		for(size_t i = 0; i < sizeof(aLower); ++i)
		{
			const unsigned char Chr = static_cast<unsigned char>(pName[i]);
			if(Chr >= 0x80)
				break;
			if(Chr == 0)
				return {aLower, i};
			aLower[i] = static_cast<char>(Chr >= 'A' && Chr <= 'Z' ? Chr + ('a' - 'A') : Chr);
		}
		str_utf8_tolower(pName, aLower, sizeof(aLower));
		return aLower;
	}

	static std::string Key(const char *pName)
	{
		char aLower[256];
		return std::string(WriteKey(pName, aLower));
	}

	static size_t Hash(const char *pName)
	{
		char aLower[256];
		return std::hash<std::string_view>{}(WriteKey(pName, aLower));
	}

	void Clear() { m_Entries.clear(); }
	void Reserve(size_t Count) { m_Entries.reserve(Count); }

	static const char *WithoutPrefix(const char *pName, const char *pPrefix)
	{
		const char *pEnd = nullptr;
		if(pPrefix[0] != '\0' && str_utf8_find_nocase(pName, pPrefix, &pEnd) == pName && pEnd[0] == '_' && pEnd[1] != '\0')
			return pEnd + 1;
		return nullptr;
	}

	void Remove(const char *pName)
	{
		if(pName == nullptr)
			return;
		m_Entries.erase(Key(pName));
	}

	bool Add(const char *pName, int Priority = 0)
	{
		return AddByKey(Key(pName), pName, Priority);
	}

	bool AddByKey(const std::string &NameKey, const char *pName, int Priority)
	{
		if(pName == nullptr || pName[0] == '\0')
			return false;
		const auto Existing = m_Entries.find(NameKey);
		if(Existing != m_Entries.end())
		{
			if(Existing->second.m_Priority > Priority)
				return false;
			if(Existing->second.m_Priority == Priority &&
				!PreferSpelling(Existing->second.m_Name.c_str(), pName))
				return false;
			Existing->second = SEntry{pName, Priority};
		}
		else
			m_Entries.emplace(NameKey, SEntry{pName, Priority});
		return true;
	}

	const char *Find(const char *pName) const
	{
		if(pName == nullptr)
			return nullptr;
		char aLower[256];
		return FindByKey(WriteKey(pName, aLower));
	}

	// 本地文件优先；已下载文件与在线目录同级，同级沿用首个带大写字母的拼写。
	static bool PreferSpelling(const char *pCurrent, const char *pCandidate)
	{
		return pCandidate && (!pCurrent || (!SkinNameHasUpperCase(pCurrent) && SkinNameHasUpperCase(pCandidate)));
	}

	const char *FindByKey(std::string_view NameKey, const char *pCatalogName = nullptr) const
	{
		const auto Entry = m_Entries.find(NameKey);
		if(Entry == m_Entries.end())
			return pCatalogName;
		const char *pName = Entry->second.m_Name.c_str();
		return Entry->second.m_Priority <= 0 && PreferSpelling(pName, pCatalogName) ? pCatalogName : pName;
	}

	bool Contains(const char *pName) const
	{
		return Find(pName) != nullptr;
	}

private:
	struct SEntry
	{
		std::string m_Name;
		int m_Priority = 0;
	};

	std::unordered_map<std::string, SEntry, SKeyHash, std::equal_to<>> m_Entries;
};

// 受管理的外观会周期性请求相同皮肤。只缓存名称派生结果，不持有目录或容器指针。
class CManagedSkinNames
{
public:
	struct SEntry
	{
		std::string m_Name;
		std::string m_Prefix;
		std::string m_PrefixedName;
		std::string m_Key;
	};

	const SEntry &Prepare(const char *pName, const char *pPrefix)
	{
		auto &Entry = m_aEntries[str_quickhash(pName) % m_aEntries.size()];
		if(Entry.m_Name != pName || Entry.m_Prefix != pPrefix)
		{
			SEntry Next{pName, pPrefix, {}, CSkinNameIndex::Key(pName)};
			if(pPrefix[0] != '\0')
				Next.m_PrefixedName = Next.m_Prefix + "_" + Next.m_Name;
			Entry = std::move(Next);
		}
		return Entry;
	}

private:
	std::array<SEntry, 256> m_aEntries;
};

// 查找时借用原名和本次已折叠的键。哈希复用键，冲突时仍按原名比较完整 UTF-8。
struct SSkinNameLookup
{
	const char *m_pName;
	std::string_view m_Key;
};

struct SSkinNameHash
{
	using is_transparent = void;
	std::size_t operator()(SSkinNameLookup Name) const { return CSkinNameIndex::SKeyHash{}(Name.m_Key); }
	std::size_t operator()(const char *pName) const { return CSkinNameIndex::Hash(pName); }
	std::size_t operator()(const std::string &Name) const
	{
		return CSkinNameIndex::Hash(Name.c_str());
	}
};

struct SSkinNameEqual
{
	using is_transparent = void;
	bool operator()(SSkinNameLookup Left, const std::string &Right) const { return (*this)(Left.m_pName, Right); }
	bool operator()(const std::string &Left, SSkinNameLookup Right) const { return (*this)(Right.m_pName, Left); }
	bool operator()(const char *pLeft, const std::string &Right) const
	{
		return Right == pLeft || str_utf8_comp_nocase(pLeft, Right.c_str()) == 0;
	}
	bool operator()(const std::string &Left, const char *pRight) const { return (*this)(pRight, Left); }
	bool operator()(const char *pLeft, const char *pRight) const { return str_utf8_comp_nocase(pLeft, pRight) == 0; }
	bool operator()(const std::string &Left, const std::string &Right) const
	{
		return Left == Right || str_utf8_comp_nocase(Left.c_str(), Right.c_str()) == 0;
	}
};

#endif
