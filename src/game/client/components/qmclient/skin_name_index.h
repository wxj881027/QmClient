#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_NAME_INDEX_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_NAME_INDEX_H

#include <base/str.h>

#include <array>
#include <cstddef>
#include <string>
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
	static std::string Key(const char *pName)
	{
		if(pName == nullptr)
			return {};
		char aLower[256];
		// 常见的 ASCII 名称直接折叠。多字节和超长名称仍走原有 UTF-8 截断规则。
		for(size_t i = 0; i < sizeof(aLower); ++i)
		{
			const unsigned char Chr = static_cast<unsigned char>(pName[i]);
			if(Chr >= 0x80)
				break;
			if(Chr == 0)
				return std::string(aLower, i);
			aLower[i] = static_cast<char>(Chr >= 'A' && Chr <= 'Z' ? Chr + ('a' - 'A') : Chr);
		}
		str_utf8_tolower(pName, aLower, sizeof(aLower));
		return aLower;
	}

	void Clear() { m_Entries.clear(); }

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
		if(pName == nullptr || pName[0] == '\0')
			return false;
		const std::string NameKey = Key(pName);
		const auto Existing = m_Entries.find(NameKey);
		if(Existing != m_Entries.end())
		{
			if(Existing->second.m_Priority > Priority)
				return false;
			if(Existing->second.m_Priority == Priority &&
				(SkinNameHasUpperCase(Existing->second.m_Name.c_str()) || !SkinNameHasUpperCase(pName)))
				return false;
		}
		m_Entries[NameKey] = SEntry{pName, Priority};
		return true;
	}

	const char *Find(const char *pName) const
	{
		if(pName == nullptr)
			return nullptr;
		return FindByKey(Key(pName));
	}

	const char *FindByKey(const std::string &NameKey) const
	{
		const auto Entry = m_Entries.find(NameKey);
		return Entry == m_Entries.end() ? nullptr : Entry->second.m_Name.c_str();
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

	std::unordered_map<std::string, SEntry> m_Entries;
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

struct SSkinNameHash
{
	std::size_t operator()(const std::string &Name) const
	{
		return std::hash<std::string>{}(CSkinNameIndex::Key(Name.c_str()));
	}
};

struct SSkinNameEqual
{
	bool operator()(const std::string &Left, const std::string &Right) const
	{
		return Left == Right || str_utf8_comp_nocase(Left.c_str(), Right.c_str()) == 0;
	}
};

#endif
