/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */

#include "localization.h"

#include <base/io.h>
#include <base/log.h>
#include <base/os.h>
#include <base/str.h>

#include <engine/console.h>
#include <engine/shared/linereader.h>
#include <engine/shared/protocol.h>
#include <engine/storage.h>

#include <algorithm>

const char *Localize(const char *pStr, const char *pContext)
{
	const bool AllowDefaultContextFallback = !std::string_view(pContext).starts_with("Editor");
	const char *pNewStr = LocalizationDatabase().FindString(str_quickhash(pStr), str_quickhash(pContext), AllowDefaultContextFallback);
	return pNewStr ? pNewStr : pStr;
}

void CLocalizationDatabase::LoadIndexfile(IStorage *pStorage, IConsole *pConsole)
try
{
	std::vector<CLanguage> vLanguages;

	const std::vector<std::string> vEnglishLanguageCodes = {"en"};
	vLanguages.emplace_back("English", "", 826, vEnglishLanguageCodes);

	const char *pFilename = "languages/index.txt";
	CLineReader LineReader;
	if(!LineReader.OpenFile(pStorage->OpenFile(pFilename, IOFLAG_READ, IStorage::TYPE_ALL)))
	{
		log_error("localization", "Couldn't open index file '%s'", pFilename);
		if(m_vLanguages.empty())
			m_vLanguages.swap(vLanguages);
		return;
	}

	while(const char *pLine = LineReader.Get())
	{
		if(!str_length(pLine) || pLine[0] == '#') // skip empty lines and comments
			continue;

		char aEnglishName[128];
		str_copy(aEnglishName, pLine);

		pLine = LineReader.Get();
		if(!pLine)
		{
			log_error("localization", "Unexpected end of index file after language '%s'", aEnglishName);
			break;
		}
		if(!str_startswith(pLine, "== "))
		{
			log_error("localization", "Missing native name for language '%s'", aEnglishName);
			(void)LineReader.Get();
			(void)LineReader.Get();
			continue;
		}
		char aNativeName[128];
		str_copy(aNativeName, pLine + 3);

		pLine = LineReader.Get();
		if(!pLine)
		{
			log_error("localization", "Unexpected end of index file after language '%s'", aEnglishName);
			break;
		}
		if(!str_startswith(pLine, "== "))
		{
			log_error("localization", "Missing country code for language '%s'", aEnglishName);
			(void)LineReader.Get();
			continue;
		}
		int ParsedCountryCode;
		if(!str_toint(pLine + 3, &ParsedCountryCode) || ParsedCountryCode < CountryCode::MINIMUM || ParsedCountryCode > CountryCode::MAXIMUM)
		{
			log_error("localization", "Invalid country code '%s' for language '%s'", pLine + 3, aEnglishName);
			(void)LineReader.Get();
			continue;
		}

		pLine = LineReader.Get();
		if(!pLine)
		{
			log_error("localization", "Unexpected end of index file after language '%s'", aEnglishName);
			break;
		}
		if(!str_startswith(pLine, "== "))
		{
			log_error("localization", "Missing language codes for language '%s'", aEnglishName);
			continue;
		}
		const char *pLanguageCodes = pLine + 3;
		char aLanguageCode[256];
		std::vector<std::string> vLanguageCodes;
		while((pLanguageCodes = str_next_token(pLanguageCodes, ";", aLanguageCode, sizeof(aLanguageCode))))
		{
			if(aLanguageCode[0])
			{
				vLanguageCodes.emplace_back(aLanguageCode);
			}
		}
		if(vLanguageCodes.empty())
		{
			log_error("localization", "At least one language code required for language '%s'", aEnglishName);
			continue;
		}

		char aFilename[IO_MAX_PATH_LENGTH];
		str_format(aFilename, sizeof(aFilename), "languages/%s.txt", aEnglishName);
		vLanguages.emplace_back(aNativeName, aFilename, ParsedCountryCode, vLanguageCodes);
	}

	std::sort(vLanguages.begin(), vLanguages.end());
	m_vLanguages.swap(vLanguages);
}
catch(...)
{
	// 候选目录未完成时保留已有目录；首次失败允许沿现有空目录回退。
}

bool CLocalizationDatabase::SelectLanguageForLocale(const char *pLocale, char *pFilename, size_t Length) const
{
	if(pFilename == nullptr || Length == 0)
		return false;
	pFilename[0] = '\0';
	if(Languages().empty())
		return false;
	if(Languages().size() == 1)
	{
		str_copy(pFilename, Languages()[0].m_Filename.c_str(), Length);
		return true;
	}
	if(pLocale == nullptr || pLocale[0] == '\0')
		return false;

	char aLocaleStr[128];
	str_copy(aLocaleStr, pLocale, sizeof(aLocaleStr));

	while(true)
	{
		const CLanguage *pPrefixMatch = nullptr;
		for(const auto &Language : Languages())
		{
			for(const auto &LanguageCode : Language.m_vLanguageCodes)
			{
				if(LanguageCode == aLocaleStr)
				{
					// Exact match found, use it immediately
					str_copy(pFilename, Language.m_Filename.c_str(), Length);
					return true;
				}
				else if(LanguageCode.starts_with(aLocaleStr))
				{
					// Locale is prefix of language code, e.g. locale is "en" and current language is "en-US"
					pPrefixMatch = &Language;
				}
			}
		}
		// Use prefix match if no exact match was found
		if(pPrefixMatch)
		{
			str_copy(pFilename, pPrefixMatch->m_Filename.c_str(), Length);
			return true;
		}

		// Remove last segment of locale string and try again with more generic locale, e.g. "en-US" -> "en"
		int i = str_length(aLocaleStr) - 1;
		for(; i >= 0; --i)
		{
			if(aLocaleStr[i] == '-')
			{
				aLocaleStr[i] = '\0';
				break;
			}
		}

		// Stop if no more locale segments are left
		if(i <= 0)
			break;
	}
	return false;
}

void CLocalizationDatabase::SelectDefaultLanguage(IConsole *pConsole, char *pFilename, size_t Length) const
{
	(void)pConsole;
	char aLocaleStr[128];
	os_locale_str(aLocaleStr, sizeof(aLocaleStr));

	log_info("localization", "Choosing default language based on user locale '%s'", aLocaleStr);
	SelectLanguageForLocale(aLocaleStr, pFilename, Length);
}

bool CLocalizationDatabase::Load(const char *pFilename, IStorage *pStorage, IConsole *pConsole, bool Clear)
try
{
	// empty string means unload
	if(pFilename[0] == 0)
	{
		m_vStrings.clear();
		m_StringsHeap.Reset();
		++m_Revision;
		return true;
	}

	CLineReader LineReader;
	if(!LineReader.OpenFile(pStorage->OpenFile(pFilename, IOFLAG_READ, IStorage::TYPE_ALL)))
	{
		log_error("localization", "Couldn't open language file '%s'", pFilename);
		return false;
	}

	CLocalizationDatabase Candidate(m_pfnStringsAllocate);
	if(!Clear)
		Candidate.m_vStrings = m_vStrings;
	bool HasReplacements = false;
	std::string Context;
	std::string Origin;
	std::string Replacement;
	int Line = 0;
	while(const char *pLine = LineReader.Get())
	{
		Line++;
		if(!str_length(pLine))
			continue;

		if(pLine[0] == '#') // skip comments
			continue;

		if(LocalizationIsContextLine(pLine)) // context
		{
			const size_t Length = str_length(pLine);
			Context.assign(pLine + 1, Length - 2);
			pLine = LineReader.Get();
			if(!pLine)
			{
				log_error("localization", "unexpected end of file after context line '%s' on line %d", Context.c_str(), Line);
				break;
			}
			Line++;
		}
		else
		{
			Context.clear();
		}

		Origin.assign(pLine);
		// 语言文件里的 \n 是转义写法，入库前还原成真实换行，否则含换行的文案不可翻译。
		str_unescape_newlines(Origin.data());
		const char *pReplacement = LineReader.Get();
		if(!pReplacement)
		{
			log_error("localization", "unexpected end of file after original '%s' on line %d", Origin.c_str(), Line);
			break;
		}
		Line++;

		if(pReplacement[0] != '=' || pReplacement[1] != '=' || pReplacement[2] != ' ')
		{
			log_error("localization", "malformed replacement '%s' for original '%s' on line %d", pReplacement, Origin.c_str(), Line);
			continue;
		}

		if(pReplacement[3] == '\0')
			continue;

		Replacement.assign(pReplacement + 3);
		str_unescape_newlines(Replacement.data());
		const char *pStored = Candidate.m_StringsHeap.StoreString(Replacement.c_str());
		Candidate.m_vStrings.emplace_back(str_quickhash(Origin.c_str()), str_quickhash(Context.c_str()), pStored);
		HasReplacements = true;
	}
	// 逆序后稳定排序，让同一键排在最前的是最后读到的译文，包括覆盖追加前的条目。
	auto &vStrings = Candidate.m_vStrings;
	std::reverse(vStrings.begin(), vStrings.end());
	std::stable_sort(vStrings.begin(), vStrings.end());
	vStrings.erase(std::unique(vStrings.begin(), vStrings.end()), vStrings.end());
	log_info("localization", "loaded '%s'", pFilename);
	if(Clear)
		m_StringsHeap.SwapStorage(Candidate.m_StringsHeap);
	else if(HasReplacements)
		m_StringsHeap.Absorb(Candidate.m_StringsHeap);
	m_vStrings.swap(Candidate.m_vStrings);
	++m_Revision;
	return true;
}
catch(...)
{
	// 新译文准备失败不使旧指针失效；追加加载提交时接管新块并保留旧块。
	return false;
}

void CLocalizationDatabase::AddString(const char *pOrgStr, const char *pNewStr, const char *pContext)
{
	const unsigned Hash = str_quickhash(pOrgStr);
	const unsigned ContextHash = str_quickhash(pContext);
	const auto It = std::find_if(m_vStrings.begin(), m_vStrings.end(), [Hash, ContextHash](const CString &String) {
		return String.m_Hash == Hash && String.m_ContextHash == ContextHash;
	});
	if(It == m_vStrings.end())
		m_vStrings.emplace_back(Hash, ContextHash, m_StringsHeap.StoreString(*pNewStr ? pNewStr : pOrgStr));
	else
		It->m_pReplacement = m_StringsHeap.StoreString(*pNewStr ? pNewStr : pOrgStr);
	++m_Revision;
}

const char *CLocalizationDatabase::FindString(unsigned Hash, unsigned ContextHash, bool AllowDefaultContextFallback) const
{
	CString String;
	String.m_Hash = Hash;
	String.m_ContextHash = ContextHash;
	String.m_pReplacement = nullptr;
	auto Range1 = std::equal_range(m_vStrings.begin(), m_vStrings.end(), String);
	if(std::distance(Range1.first, Range1.second) == 1)
		return Range1.first->m_pReplacement;

	const unsigned DefaultHash = str_quickhash("");
	if(AllowDefaultContextFallback && ContextHash != DefaultHash)
	{
		// Do another lookup with the default context hash
		String.m_ContextHash = DefaultHash;
		auto Range2 = std::equal_range(m_vStrings.begin(), m_vStrings.end(), String);
		if(std::distance(Range2.first, Range2.second) == 1)
			return Range2.first->m_pReplacement;
	}

	return nullptr;
}

CLocalizationDatabase &LocalizationDatabase()
{
	static CLocalizationDatabase s_Localization;
	return s_Localization;
}
