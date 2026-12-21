/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_LOCALIZATION_H
#define GAME_LOCALIZATION_H

#include <engine/shared/memheap.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

inline bool LocalizationIsContextLine(const char *pLine)
{
	if(pLine == nullptr)
		return false;
	const std::string_view Line(pLine);
	return Line.size() >= 2 && Line.front() == '[' && Line.back() == ']';
}

class CLanguage
{
public:
	CLanguage() = default;
	CLanguage(const char *pName, const char *pFilename, int Code, const std::vector<std::string> &vLanguageCodes) :
		m_Name(pName), m_Filename(pFilename), m_CountryCode(Code), m_vLanguageCodes(vLanguageCodes) {}

	std::string m_Name;
	std::string m_Filename;
	int m_CountryCode;
	std::vector<std::string> m_vLanguageCodes;

	bool operator<(const CLanguage &Other) const { return m_Name < Other.m_Name; }
};

class CLocalizationDatabase
{
	class CString
	{
	public:
		unsigned m_Hash;
		unsigned m_ContextHash;
		const char *m_pReplacement;

		CString() = default;
		CString(unsigned Hash, unsigned ContextHash, const char *pReplacement) :
			m_Hash(Hash), m_ContextHash(ContextHash), m_pReplacement(pReplacement)
		{
		}

		bool operator<(const CString &Other) const { return m_Hash < Other.m_Hash || (m_Hash == Other.m_Hash && m_ContextHash < Other.m_ContextHash); }
		bool operator<=(const CString &Other) const { return m_Hash < Other.m_Hash || (m_Hash == Other.m_Hash && m_ContextHash <= Other.m_ContextHash); }
		bool operator==(const CString &Other) const { return m_Hash == Other.m_Hash && m_ContextHash == Other.m_ContextHash; }
	};

	std::vector<CLanguage> m_vLanguages;
	std::vector<CString> m_vStrings;
	CHeap m_StringsHeap;
	CHeap::FAllocate m_pfnStringsAllocate;
	uint64_t m_Revision = 0;

public:
	explicit CLocalizationDatabase(CHeap::FAllocate Allocate = std::malloc) :
		m_StringsHeap(Allocate), m_pfnStringsAllocate(Allocate) {}
	void LoadIndexfile(class IStorage *pStorage, class IConsole *pConsole);
	const std::vector<CLanguage> &Languages() const { return m_vLanguages; }
	// 语言选择列表固定在最前面显示「跟随系统语言」一行，其后才是索引里的语言。
	int LanguageSelectionRowCount() const { return (int)m_vLanguages.size() + 1; }
	// 按系统 locale 选择匹配的语言文件；未匹配时写入空文件名（英文原文）。
	void SelectDefaultLanguage(class IConsole *pConsole, char *pFilename, size_t Length) const;
	// 按给定 locale 选择匹配的语言文件；未匹配时写入空文件名（英文原文）。
	bool SelectLanguageForLocale(const char *pLocale, char *pFilename, size_t Length) const;

	bool Load(const char *pFilename, class IStorage *pStorage, class IConsole *pConsole, bool Clear = true);

	uint64_t Revision() const { return m_Revision; }
	void AddString(const char *pOrgStr, const char *pNewStr, const char *pContext);
	const char *FindString(unsigned Hash, unsigned ContextHash, bool AllowDefaultContextFallback = true) const;
};

CLocalizationDatabase &LocalizationDatabase();
#define g_Localization LocalizationDatabase()

[[gnu::format_arg(1)]] extern const char *Localize(const char *pStr, const char *pContext = "");

#endif
