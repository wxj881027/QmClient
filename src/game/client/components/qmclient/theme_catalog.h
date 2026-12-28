#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_THEME_CATALOG_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_THEME_CATALOG_H

#include "preview_image_upload.h"
#include "theme_icon_load_job.h"

#include <base/time.h>

#include <engine/engine.h>
#include <engine/graphics.h>
#include <engine/storage.h>

#include <game/client/components/theme_scan.h>

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <memory>
#include <new>
#include <string>
#include <string_view>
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
	// 图标纹理首次绘制后的国旗式弹性缩放起点；由列表渲染按可见行推进。
	mutable int64_t m_IconAnimStart = 0;
	mutable int64_t m_IconLastRenderTimestamp = 0;
	std::string m_IconPath;
	bool m_IconLoadRequested = false;
	bool m_IconLoadFailed = false;
	// 地图主题没有随包封面 png 时，改用离屏渲染的缓存预览图作为图标。
	std::shared_ptr<const CQmThemeIconLoadJob::SPreview> m_pMapPreview;
	bool m_MapPreviewFailed = false;
	bool HasIconSource() const
	{
		return !m_IconPath.empty() || (m_FileType == EThemeFileType::MAP && (!m_AnyFile.empty() || !m_DayFile.empty() || !m_NightFile.empty()));
	}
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

// 名称和格式共同标识一行。索引只借用旧目录和扫描结果，候选的排序和扩容不会使键失效。
template<typename TAllocator, typename FEntries>
bool UpdateThemeEntries(std::vector<CTheme, TAllocator> &Themes, size_t PreservedCount, FEntries ReadEntries, bool Refresh, IGraphics *pGraphics)
{
	try
	{
		const auto &Entries = ReadEntries();
		const size_t Keep = std::min(PreservedCount, Themes.size());
		std::vector<CTheme, TAllocator> Candidate(Themes.get_allocator());
		Candidate.reserve((Refresh ? Keep : Themes.size()) + Entries.size());
		using TKey = std::pair<std::string_view, EThemeFileType>;
		std::map<TKey, size_t> Index;
		std::vector<bool> vRetained(Refresh ? Themes.size() : 0, false);
		for(size_t i = 0; i < Themes.size(); ++i)
		{
			const bool Fixed = i < Keep || !Refresh;
			Index.try_emplace(TKey{Themes[i].m_Name, Themes[i].m_FileType}, Fixed ? SIZE_MAX : i);
			if(Fixed)
				Candidate.push_back(Themes[i]);
		}
		for(const auto &Entry : Entries)
		{
			const auto [It, Added] = Index.try_emplace(TKey{Entry.m_Name, Entry.m_FileType}, SIZE_MAX);
			if(!Added && It->second == SIZE_MAX)
				continue;
			const size_t Old = std::exchange(It->second, SIZE_MAX);
			auto &Theme = Candidate.emplace_back(Entry.m_Name.c_str(), Entry.m_HasDay, Entry.m_HasNight);
			Theme.m_IconPath = Entry.m_IconPath;
			Theme.m_FileType = Entry.m_FileType;
			Theme.m_IsBundled = Entry.m_IsBundled;
			Theme.m_SelectionName = Entry.m_IsBundled && Entry.m_FileType != EThemeFileType::MP4 ? Entry.m_Name :
													       (!Entry.m_AnyFile.empty() ? Entry.m_AnyFile : Entry.m_Name + ThemeFileExtension(Entry.m_FileType));
			Theme.m_AnyFile = Entry.m_AnyFile;
			Theme.m_DayFile = Entry.m_DayFile;
			Theme.m_NightFile = Entry.m_NightFile;
			if(Old == SIZE_MAX)
				continue;
			const auto &Previous = Themes[Old];
			if(Theme.m_SelectionName != Previous.m_SelectionName || Theme.m_AnyFile != Previous.m_AnyFile ||
				Theme.m_DayFile != Previous.m_DayFile || Theme.m_NightFile != Previous.m_NightFile)
				continue;
			// 图标路径在任务重新绑定时复核。相同来源保留已就绪的纹理与尚未渲染的预览。
			Theme.m_IconLoadRequested = Previous.m_IconLoadRequested;
			if(Theme.m_IconPath != Previous.m_IconPath)
				continue;
			vRetained[Old] = true;
			Theme.m_IconTexture = Previous.m_IconTexture;
			Theme.m_IconAnimStart = Previous.m_IconAnimStart;
			Theme.m_IconLastRenderTimestamp = Previous.m_IconLastRenderTimestamp;
			Theme.m_pMapPreview = Previous.m_pMapPreview;
		}
		if(Candidate.size() > Keep)
			std::sort(Candidate.begin() + Keep, Candidate.end());
		// 候选的分配全部完成后再回收。部分释放失败时，仍由旧目录持有剩余句柄供下次重试。
		for(size_t i = Keep; i < vRetained.size(); ++i)
		{
			if(vRetained[i] || !Themes[i].m_IconTexture.IsValid())
				continue;
			if(!pGraphics)
				return false;
			pGraphics->UnloadTexture(&Themes[i].m_IconTexture);
		}
		Themes.swap(Candidate);
		return true;
	}
	catch(const std::bad_alloc &)
	{
		return false;
	}
	catch(const std::length_error &)
	{
		return false;
	}
}

template<typename TAllocator, typename FEntries>
bool PublishThemeEntries(std::vector<CTheme, TAllocator> &Themes, size_t PreservedCount, FEntries ReadEntries)
{
	return UpdateThemeEntries(Themes, PreservedCount, std::move(ReadEntries), false, nullptr);
}

template<typename TAllocator, typename FEntries>
bool SyncThemeEntries(std::vector<CTheme, TAllocator> &Themes, size_t PreservedCount, FEntries ReadEntries, IGraphics *pGraphics = nullptr)
{
	return UpdateThemeEntries(Themes, PreservedCount, std::move(ReadEntries), true, pGraphics);
}

// 暂存跟踪记录以准备容量；接收失败撤回，确认接收后才发布请求标记。
template<typename TAllocator>
bool TryQueueThemeIcon(CTheme &Theme, std::vector<std::shared_ptr<CQmThemeIconLoadJob>, TAllocator> &Jobs,
	IStorage &Storage, IEngine &Engine, CQmThemeIconLoadJob::FDecode pDecode, const char *pIconPath = nullptr, size_t Index = 0)
{
	if(Theme.m_IconLoadRequested || Theme.m_IconLoadFailed)
		return false;
	const char *pPath = pIconPath != nullptr ? pIconPath : Theme.m_IconPath.c_str();
	if(pIconPath ? !pIconPath[0] : !Theme.HasIconSource())
		return false;
	bool Tracked = false;
	try
	{
		std::string MapSource;
		if(!pIconPath && Theme.m_FileType == EThemeFileType::MAP)
		{
			if(!Theme.m_AnyFile.empty())
				MapSource = Theme.m_AnyFile;
			else if(!Theme.m_DayFile.empty() || !Theme.m_NightFile.empty())
			{
				const int Hour = time_houroftheday();
				MapSource = ResolveThemeEntryFile(Theme.m_AnyFile, Theme.m_DayFile, Theme.m_NightFile, Hour >= 6 && Hour < 18);
			}
			if(!MapSource.empty() && !str_startswith(MapSource.c_str(), "themes/") && !str_startswith(MapSource.c_str(), "themes\\"))
				MapSource.insert(0, "themes/");
		}
		auto pJob = std::make_shared<CQmThemeIconLoadJob>(Theme.m_SelectionName.c_str(), pPath, &Storage, pDecode, std::move(MapSource));
		pJob->m_Index = Index;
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

// 解码与离屏渲染分别推进。图标请求数有上限，已探测过的待渲染地图只保留路径。
class CQmThemeIconQueue
{
	std::vector<std::shared_ptr<CQmThemeIconLoadJob>> m_vJobs;
	size_t m_Next = 0;
	size_t m_NextPreview = SIZE_MAX;
	size_t m_EndPreview = 0;

	void MarkPreview(size_t Index)
	{
		m_NextPreview = std::min(m_NextPreview, Index);
		m_EndPreview = std::max(m_EndPreview, Index + 1);
	}

public:
	static constexpr size_t MAX_JOBS = 4;

	bool Idle(const std::vector<CTheme> &Themes) const
	{
		return m_Next >= Themes.size() && m_vJobs.empty() && m_NextPreview == SIZE_MAX;
	}

	void Reset()
	{
		for(auto &pJob : m_vJobs)
			if(!pJob->Finished())
				pJob->Abort();
		m_vJobs.clear();
		m_Next = m_EndPreview = 0;
		m_NextPreview = SIZE_MAX;
	}

	// 只有目录发布才需要重新定位。任务最多四个，行号永不传给工作线程。
	void Rebind(std::vector<CTheme> &Themes)
	{
		m_Next = m_EndPreview = 0;
		m_NextPreview = SIZE_MAX;
		for(auto &pJob : m_vJobs)
			pJob->m_Index = SIZE_MAX;
		for(size_t i = 0; i < Themes.size(); ++i)
		{
			auto &Theme = Themes[i];
			if(Theme.m_pMapPreview)
				MarkPreview(i);
			if(!Theme.m_IconLoadRequested)
				continue;
			auto It = std::find_if(m_vJobs.begin(), m_vJobs.end(), [&](const auto &pJob) {
				return pJob->m_Index == SIZE_MAX && pJob->Name() == Theme.m_SelectionName && pJob->IconPath() == Theme.m_IconPath;
			});
			if(It == m_vJobs.end())
				Theme.m_IconLoadRequested = false;
			else
				(*It)->m_Index = i;
		}
		std::erase_if(m_vJobs, [](const auto &pJob) {
			if(pJob->m_Index != SIZE_MAX)
				return false;
			if(!pJob->Finished())
				pJob->Abort();
			return true;
		});
	}

	void QueueNext(std::vector<CTheme> &Themes, IStorage &Storage, IEngine &Engine, CQmThemeIconLoadJob::FDecode pDecode)
	{
		if(m_vJobs.size() >= MAX_JOBS)
			return;
		while(m_Next < Themes.size())
		{
			auto &Theme = Themes[m_Next];
			if(Theme.m_IconTexture.IsValid() || Theme.m_IconLoadRequested || Theme.m_IconLoadFailed ||
				Theme.m_pMapPreview || Theme.m_MapPreviewFailed || !Theme.HasIconSource())
			{
				++m_Next;
				continue;
			}
			if(TryQueueThemeIcon(Theme, m_vJobs, Storage, Engine, pDecode, nullptr, m_Next))
				++m_Next;
			return;
		}
	}

	void Poll(std::vector<CTheme> &Themes, IGraphics &Graphics)
	{
		const auto It = std::find_if(m_vJobs.begin(), m_vJobs.end(), [](const auto &pJob) { return pJob->IsCompleted(); });
		if(It == m_vJobs.end())
			return;
		const size_t Index = (*It)->m_Index;
		auto &Theme = Themes[Index];
		if(auto *pImage = (*It)->ReadyImage())
		{
			// 提交暂时失败时保留本槽的像素，下一次优先处理其他已完成任务。
			if(QmUploadMapPreviewImage(Graphics, *pImage, 2, Theme.m_SelectionName.c_str(), Theme.m_IconTexture) == EQmMapPreviewUpload::RETRY)
			{
				std::rotate(It, It + 1, m_vJobs.end());
				return;
			}
		}
		auto Result = (*It)->TakeResult();
		m_vJobs.erase(It);
		Theme.m_IconLoadRequested = false;
		if(Result.m_pPreview)
		{
			Theme.m_pMapPreview = std::move(Result.m_pPreview);
			MarkPreview(Index);
		}
		else if(Result.m_Success)
		{
			Theme.m_IconAnimStart = 0;
			Theme.m_IconLastRenderTimestamp = 0;
			if(!Theme.m_IconTexture.IsValid())
				m_Next = std::min(m_Next, Index);
		}
		else
			Theme.m_IconLoadFailed = true;
	}

	size_t NextPreview(const std::vector<CTheme> &Themes)
	{
		while(m_NextPreview < m_EndPreview)
		{
			if(Themes[m_NextPreview].m_pMapPreview)
				return m_NextPreview;
			++m_NextPreview;
		}
		m_NextPreview = SIZE_MAX;
		m_EndPreview = 0;
		return SIZE_MAX;
	}
};

#endif
