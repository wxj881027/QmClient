// 请抬头享受阳光｜日子很好 我很我---------致咩子
#ifndef GAME_CLIENT_COMPONENTS_THEME_SCAN_H
#define GAME_CLIENT_COMPONENTS_THEME_SCAN_H

#include <base/system.h>

#include <game/client/components/background.h>

#include <string>
#include <vector>

// 完整文件名判定：加载器仍支持图片与视频，用于识别旧配置里保存的具体文件名。
inline bool IsThemeFileCandidate(const char *pName)
{
	const char *pExtension = FindBackgroundFileExtension(pName);
	return pExtension != nullptr && str_length(pName) > str_length(pExtension);
}

enum class EThemeFileType
{
	MAP,
	PNG,
	MP4,
};

inline const char *ThemeFileExtension(EThemeFileType Type)
{
	switch(Type)
	{
	case EThemeFileType::MAP: return ".map";
	case EThemeFileType::PNG: return ".png";
	case EThemeFileType::MP4: return ".mp4";
	}
	return "";
}

// 主题列表限定这三种格式，旧配置里的其他格式仍由背景加载器识别。
inline bool IsThemeScanCandidate(const char *pName)
{
	if(pName == nullptr)
		return false;
	const bool HasExtension = str_endswith_nocase(pName, ".png") != nullptr || str_endswith_nocase(pName, ".map") != nullptr ||
				  str_endswith_nocase(pName, ".mp4") != nullptr;
	return HasExtension && str_length(pName) > 4;
}

struct SThemeFileEntry
{
	std::string m_Name; // 显示与配置使用的基名（去掉扩展名与 _day/_night）
	EThemeFileType m_FileType = EThemeFileType::MAP;
	bool m_HasDay = false;
	bool m_HasNight = false;
	std::string m_AnyFile; // 不分昼夜的文件
	std::string m_DayFile;
	std::string m_NightFile;
	std::string m_IconPath;
	// 随客户端 data/themes 下发的主题（含内置功能项）不显示扩展名；
	// 玩家自己放进 themes 目录的文件显示真实后缀。
	bool m_IsBundled = false;
};

// 主题文件基名：去掉扩展名，再去掉 _day/_night 时段后缀。
inline std::string ThemeBaseName(const char *pName)
{
	std::string Name = pName != nullptr ? pName : "";
	if(const char *pExtension = FindBackgroundFileExtension(Name.c_str()))
		Name.resize(Name.size() - str_length(pExtension));
	if(const char *pDaySuffix = str_endswith_nocase(Name.c_str(), "_day"))
		Name.resize(pDaySuffix - Name.c_str());
	else if(const char *pNightSuffix = str_endswith_nocase(Name.c_str(), "_night"))
		Name.resize(pNightSuffix - Name.c_str());
	return Name;
}

enum class EThemeSelectionMatch
{
	NONE,
	OTHER_TIME,
	ANY_TIME,
	PREFERRED_TIME,
	EXACT,
};

// 完整文件名优先；旧配置的不带后缀名称仍按当前时段、通用地图、另一时段匹配。
inline EThemeSelectionMatch ResolveThemeSelectionMatch(const char *pName, const char *pSelectedName, bool IsDaytime)
{
	if(str_comp(pName, pSelectedName) == 0)
		return EThemeSelectionMatch::EXACT;
	if(pSelectedName[0] == '\0' || IsThemeFileCandidate(pSelectedName))
		return EThemeSelectionMatch::NONE;
	const char *pSuffix = str_startswith(pName, pSelectedName);
	if(pSuffix == nullptr)
		return EThemeSelectionMatch::NONE;
	if(str_comp_nocase(pSuffix, IsDaytime ? "_day.map" : "_night.map") == 0)
		return EThemeSelectionMatch::PREFERRED_TIME;
	if(str_comp_nocase(pSuffix, ".map") == 0)
		return EThemeSelectionMatch::ANY_TIME;
	if(str_comp_nocase(pSuffix, IsDaytime ? "_night.map" : "_day.map") == 0)
		return EThemeSelectionMatch::OTHER_TIME;
	return EThemeSelectionMatch::NONE;
}

inline std::string ThemeDisplayName(const char *pName)
{
	if(pName == nullptr || pName[0] == '\0')
		return "None";
	if(str_comp(pName, "auto") == 0)
		return "Seasons";
	if(str_comp(pName, "auto_day") == 0)
		return "Seasons Day";
	if(str_comp(pName, "rand") == 0)
		return "Random";
	// 条目名已是基名：首字母大写，其余保留原文件名大小写。
	std::string Name = pName;
	if(!Name.empty() && Name[0] >= 'a' && Name[0] <= 'z')
		Name[0] = static_cast<char>(Name[0] - 'a' + 'A');
	return Name;
}

// 自带地图主题沿用基名。用户主题和 MP4 显示扩展名，便于区分同名文件。
inline std::string ThemeDisplayName(const char *pName, bool IsBundled, EThemeFileType Type)
{
	std::string Name = ThemeDisplayName(pName);
	if((!IsBundled || Type == EThemeFileType::MP4) && pName != nullptr && pName[0] != '\0')
		Name += ThemeFileExtension(Type);
	return Name;
}

// 菜单主题选择白天文件还是夜晚文件：Seasons 固定白天；
// Seasons Day 与普通主题按本地时间（6:00-18:00 为白天）。
inline bool ThemeUsesDaytimeFile(const char *pMenuMap, int HourOfTheDay)
{
	if(pMenuMap != nullptr && str_comp(pMenuMap, "auto") == 0)
		return true;
	return HourOfTheDay >= 6 && HourOfTheDay < 18;
}

inline std::string BuildThemeCandidatePath(const char *pBasePath, const char *pExtension)
{
	return std::string(pBasePath) + pExtension;
}

inline std::string ThemeIconPathFromName(const char *pName)
{
	const char *pThemeName = pName != nullptr && pName[0] != '\0' ? pName : "none";
	if(IsBackgroundImageExtension(pThemeName))
		return std::string("themes/") + pThemeName;

	char aBaseName[IO_MAX_PATH_LENGTH];
	str_copy(aBaseName, pThemeName, sizeof(aBaseName));
	if(const char *pExt = str_endswith_nocase(aBaseName, ".map"))
	{
		char aTmp[IO_MAX_PATH_LENGTH];
		str_truncate(aTmp, sizeof(aTmp), aBaseName, pExt - aBaseName);
		str_copy(aBaseName, aTmp, sizeof(aBaseName));
	}
	else if(const char *pBackgroundExt = FindBackgroundFileExtension(aBaseName))
	{
		char aTmp[IO_MAX_PATH_LENGTH];
		str_truncate(aTmp, sizeof(aTmp), aBaseName, str_length(aBaseName) - str_length(pBackgroundExt));
		str_copy(aBaseName, aTmp, sizeof(aBaseName));
	}

	if(const char *pDaySuffix = str_endswith_nocase(aBaseName, "_day"))
	{
		char aTmp[IO_MAX_PATH_LENGTH];
		str_truncate(aTmp, sizeof(aTmp), aBaseName, pDaySuffix - aBaseName);
		str_copy(aBaseName, aTmp, sizeof(aBaseName));
	}
	else if(const char *pNightSuffix = str_endswith_nocase(aBaseName, "_night"))
	{
		char aTmp[IO_MAX_PATH_LENGTH];
		str_truncate(aTmp, sizeof(aTmp), aBaseName, pNightSuffix - aBaseName);
		str_copy(aBaseName, aTmp, sizeof(aBaseName));
	}

	return std::string("themes/") + aBaseName + ".png";
}

// 内置主题的 png 只是同名 .map 的封面，不是可选背景；
// 玩家目录（TYPE_SAVE）里的 png 仍可作为独立背景。
inline bool IsSelectableThemeFile(const char *pName, bool IsDirectory, bool IsBundled)
{
	if(IsDirectory || !IsThemeScanCandidate(pName))
		return false;
#if !defined(CONF_VIDEORECORDER)
	// 与 CBackground::LoadVideoBackground 使用相同的编译条件，避免随机主题抽到无法播放的视频。
	if(IsBackgroundVideoExtension(pName))
		return false;
#endif
	return !IsBundled || !IsBackgroundImageExtension(pName);
}

// 从内置功能项之后的实际主题里均匀抽取；没有可选项时返回 SIZE_MAX。
inline size_t SelectRandomThemeIndex(size_t ThemeCount, size_t FirstSelectable, unsigned int RandomValue)
{
	if(FirstSelectable >= ThemeCount)
		return SIZE_MAX;
	return FirstSelectable + RandomValue % (ThemeCount - FirstSelectable);
}

// 同名的地图、图片和视频各占一行。
// 同一种类的 _day/_night 变体归并到一条，选中后按当前时段挑文件。
inline void AppendThemeFileEntry(std::vector<SThemeFileEntry> &vEntries, const char *pName, bool IsDirectory, bool IsBundled = false)
{
	if(!IsSelectableThemeFile(pName, IsDirectory, IsBundled))
		return;
	const std::string Name = ThemeBaseName(pName);
	if(Name.empty())
		return;
	// 内置项占用这些名字，同名文件会被内置项吞掉，直接跳过。
	if(str_comp_nocase(Name.c_str(), "none") == 0 || str_comp_nocase(Name.c_str(), "auto") == 0 ||
		str_comp_nocase(Name.c_str(), "auto_day") == 0 || str_comp_nocase(Name.c_str(), "rand") == 0)
		return;
	const EThemeFileType Type = IsBackgroundVideoExtension(pName) ? EThemeFileType::MP4 :
				    IsBackgroundImageExtension(pName) ? EThemeFileType::PNG : EThemeFileType::MAP;
	const std::string Stem(pName, str_length(pName) - str_length(FindBackgroundFileExtension(pName)));
	const bool DayOnly = str_endswith_nocase(Stem.c_str(), "_day") != nullptr;
	const bool NightOnly = str_endswith_nocase(Stem.c_str(), "_night") != nullptr;
	for(auto &Entry : vEntries)
	{
		if(Entry.m_Name != Name || Entry.m_FileType != Type)
			continue;
		if(DayOnly)
		{
			Entry.m_HasDay = true;
			if(Entry.m_DayFile.empty())
				Entry.m_DayFile = pName;
		}
		else if(NightOnly)
		{
			Entry.m_HasNight = true;
			if(Entry.m_NightFile.empty())
				Entry.m_NightFile = pName;
		}
		else
		{
			Entry.m_HasDay = true;
			Entry.m_HasNight = true;
			if(Entry.m_AnyFile.empty())
				Entry.m_AnyFile = pName;
		}
		return;
	}
	SThemeFileEntry Entry;
	Entry.m_Name = Name;
	Entry.m_FileType = Type;
	Entry.m_IsBundled = IsBundled;
	if(DayOnly)
	{
		Entry.m_HasDay = true;
		Entry.m_DayFile = pName;
	}
	else if(NightOnly)
	{
		Entry.m_HasNight = true;
		Entry.m_NightFile = pName;
	}
	else
	{
		Entry.m_HasDay = true;
		Entry.m_HasNight = true;
		Entry.m_AnyFile = pName;
	}
	Entry.m_IconPath = ThemeIconPathFromName(pName);
	vEntries.push_back(std::move(Entry));
}

// 选中条目后挑实际文件：不分昼夜优先，其次当前时段，最后回退另一时段。
// 返回副本：调用方可能传入临时拼接出来的文件名，引用返回会悬垂。
inline std::string ResolveThemeEntryFile(const std::string &AnyFile, const std::string &DayFile, const std::string &NightFile, bool IsDaytime)
{
	if(!AnyFile.empty())
		return AnyFile;
	const std::string &Preferred = IsDaytime ? DayFile : NightFile;
	if(!Preferred.empty())
		return Preferred;
	return IsDaytime ? NightFile : DayFile;
}

inline std::string ResolveThemeEntryFile(const SThemeFileEntry &Entry, bool IsDaytime)
{
	return ResolveThemeEntryFile(Entry.m_AnyFile, Entry.m_DayFile, Entry.m_NightFile, IsDaytime);
}

// 列表选中判定：基名命中，或旧配置仍保存某个具体文件名时命中该条目。
inline bool ThemeEntryMatchesSelection(const char *pName, const char *pAnyFile, const char *pDayFile, const char *pNightFile, const char *pSelectedName, const char *pSelectionName = nullptr)
{
	if(pSelectedName == nullptr)
		return false;
	return (pSelectionName != nullptr && pSelectionName[0] != '\0' && str_comp(pSelectionName, pSelectedName) == 0) ||
	       (pName != nullptr && str_comp(pName, pSelectedName) == 0) ||
	       (pAnyFile != nullptr && pAnyFile[0] != '\0' && str_comp(pAnyFile, pSelectedName) == 0) ||
	       (pDayFile != nullptr && pDayFile[0] != '\0' && str_comp(pDayFile, pSelectedName) == 0) ||
	       (pNightFile != nullptr && pNightFile[0] != '\0' && str_comp(pNightFile, pSelectedName) == 0);
}

#endif
