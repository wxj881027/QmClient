#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_THEME_CATALOG_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_THEME_CATALOG_H

#include "theme_icon_load_job.h"

#include <engine/engine.h>
#include <engine/graphics.h>
#include <engine/storage.h>

#include <game/client/components/theme_scan.h>

#include <algorithm>
#include <initializer_list>
#include <memory>
#include <new>
#include <string>
#include <utility>
#include <vector>

class CTheme
{
public:
	CTheme(const char *pName, bool HasDay, bool HasNight) :
		m_Name(pName), m_HasDay(HasDay), m_HasNight(HasNight) {}
	std::string m_Name;
	// 配置里保存的选择键：自带主题用基名，用户主题用带后缀的基名，
	// 同名地图、图片和视频各自保留独立的选择键。
	std::string m_SelectionName;
	bool m_HasDay;
	bool m_HasNight;
	EThemeFileType m_FileType = EThemeFileType::MAP;
	bool m_IsBundled = false;
	std::string m_AnyFile;
	std::string m_DayFile;
	std::string m_NightFile;
	IGraphics::CTextureHandle m_IconTexture;
	std::string m_IconPath;
	bool m_IconLoadRequested = false;
	bool m_IconLoadFailed = false;
	// 同名地图、图片和视频分别成条：按名字排序，再按种类固定先后，避免顺序随实现漂移。
	bool operator<(const CTheme &Other) const
	{
		if(m_Name != Other.m_Name)
			return m_Name < Other.m_Name;
		if(m_FileType != Other.m_FileType)
			return m_FileType < Other.m_FileType;
		if(m_IsBundled != Other.m_IsBundled)
			return m_IsBundled < Other.m_IsBundled;
		return m_SelectionName < Other.m_SelectionName;
	}
};

// 清理成功前保留目录所有权；已释放句柄被图形接口作废，重试不会重复卸载。
inline bool ClearThemeCatalog(std::vector<CTheme> &Themes, IGraphics *pGraphics)
{
	bool Complete = true;
	for(auto &Theme : Themes)
	{
		if(!Theme.m_IconTexture.IsValid())
			continue;
		if(pGraphics == nullptr)
		{
			Complete = false;
			continue;
		}
		try
		{
			pGraphics->UnloadTexture(&Theme.m_IconTexture);
		}
		catch(const std::bad_alloc &)
		{
			Complete = false;
		}
	}
	if(Complete)
		Themes.clear();
	return Complete;
}

// 内置项：None、Seasons、Seasons Day、Random。Seasons 使用当前季节主题的
// 白天版本；Seasons Day 按本地时间在白天/夜晚版本间自动切换。
constexpr const char *BUNDLED_THEME_NAMES[] = {"", "auto", "auto_day", "rand"};
constexpr size_t BUNDLED_THEME_COUNT = 4;

// 分配器沿用调用方；完整默认列表准备成功后交换，失败不留下半成品。
template<typename TAllocator>
bool EnsureDefaultThemeEntries(std::vector<CTheme, TAllocator> &Themes)
{
	if(!Themes.empty())
		return true;
	try
	{
		std::vector<CTheme, TAllocator> Candidate(Themes.get_allocator());
		Candidate.reserve(BUNDLED_THEME_COUNT);
		for(const char *pName : BUNDLED_THEME_NAMES)
		{
			Candidate.emplace_back(pName, true, true);
			Candidate.back().m_IconPath = ThemeIconPathFromName(pName);
			Candidate.back().m_IsBundled = true;
			Candidate.back().m_SelectionName = pName;
		}
		Themes.swap(Candidate);
		return true;
	}
	catch(const std::bad_alloc &)
	{
		return false;
	}
}

// 快照读取与目录扩展都在提交前完成；句柄仍由目录显式释放，候选只复制元数据。
template<typename TAllocator, typename FEntries>
bool PublishThemeEntries(std::vector<CTheme, TAllocator> &Themes, size_t PreservedCount, FEntries ReadEntries)
{
	try
	{
		const auto Entries = ReadEntries();
		std::vector<CTheme, TAllocator> Candidate(Themes, Themes.get_allocator());
		for(const auto &Entry : Entries)
		{
			const auto It = std::find_if(Candidate.begin(), Candidate.end(), [&](const CTheme &Theme) {
				return Theme.m_FileType == Entry.m_FileType && str_comp(Theme.m_Name.c_str(), Entry.m_Name.c_str()) == 0;
			});
			if(It != Candidate.end())
				continue;
			auto &Theme = Candidate.emplace_back(Entry.m_Name.c_str(), Entry.m_HasDay, Entry.m_HasNight);
			Theme.m_IconPath = Entry.m_IconPath;
			Theme.m_FileType = Entry.m_FileType;
			Theme.m_IsBundled = Entry.m_IsBundled;
			Theme.m_SelectionName = Entry.m_IsBundled && Entry.m_FileType != EThemeFileType::MP4 ? Entry.m_Name :
								    (!Entry.m_AnyFile.empty() ? Entry.m_AnyFile : Entry.m_Name + ThemeFileExtension(Entry.m_FileType));
			Theme.m_AnyFile = Entry.m_AnyFile;
			Theme.m_DayFile = Entry.m_DayFile;
			Theme.m_NightFile = Entry.m_NightFile;
		}
		if(Candidate.size() > PreservedCount)
			std::sort(Candidate.begin() + PreservedCount, Candidate.end());
		Themes.swap(Candidate);
		return true;
	}
	catch(const std::bad_alloc &)
	{
		return false;
	}
}

// 暂存跟踪记录以准备容量；接收失败撤回，确认接收后才发布请求标记。
template<typename TAllocator>
bool TryQueueThemeIcon(CTheme &Theme, std::vector<std::shared_ptr<CQmThemeIconLoadJob>, TAllocator> &Jobs,
	IStorage &Storage, IEngine &Engine, CQmThemeIconLoadJob::FDecode pDecode)
{
	if(Theme.m_IconLoadRequested || Theme.m_IconLoadFailed || Theme.m_IconPath.empty())
		return false;
	bool Tracked = false;
	try
	{
		if(!Storage.FileExists(Theme.m_IconPath.c_str(), IStorage::TYPE_ALL))
		{
			Theme.m_IconLoadFailed = true;
			return false;
		}
		auto pJob = std::make_shared<CQmThemeIconLoadJob>(Theme.m_SelectionName.c_str(), Theme.m_IconPath.c_str(), &Storage, pDecode);
		Jobs.push_back(pJob);
		Tracked = true;
		if(!Engine.TryAddJob(pJob))
		{
			Jobs.pop_back();
			return false;
		}
		Theme.m_IconLoadRequested = true;
		return true;
	}
	catch(const std::bad_alloc &)
	{
		if(Tracked)
			Jobs.pop_back();
		return false;
	}
}

#endif
