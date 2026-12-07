#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_MEDIA_PATHS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_MEDIA_PATHS_H

#include <base/fs.h>
#include <base/log.h>
#include <base/system.h>

#include <engine/shared/config.h>
#include <engine/storage.h>

#include <algorithm>
#include <array>
#include <string>

namespace qmclient::media_paths
{
	// 完整准备排除项后才进入平台入口，不能遗漏仍在录制的文件。
	template<size_t Recorders, typename TRoot, typename TRecording, typename TPath, typename TOpen>
	bool TryOpenMedia(std::string &Root, TRoot &&MakeRoot, TRecording &&Recording, TPath &&Path, TOpen &&Open) noexcept
	{
		try
		{
			Root = MakeRoot();
			if(Root.empty())
				return false;
			std::array<std::string, Recorders> aExcluded;
			std::array<const char *, Recorders> apExcluded;
			size_t Count = 0;
			for(size_t i = 0; i < Recorders; ++i)
			{
				if(!Recording(i))
					continue;
				aExcluded[Count] = Path(i);
				if(aExcluded[Count].empty())
					return false;
				apExcluded[Count] = aExcluded[Count].c_str();
				++Count;
			}
			return Open(Root.c_str(), apExcluded.data(), Count);
		}
		catch(...)
		{
			return false;
		}
	}

	enum class EKind
	{
		DEMOS,
		VIDEOS,
		SCREENSHOTS,
		GHOSTS,
	};

	inline int StorageType(const char *pPath)
	{
		return fs_is_relative_path(pPath) ? IStorage::TYPE_SAVE : IStorage::TYPE_ABSOLUTE;
	}

	inline const char *DirectorySetting(const CConfig &Config, EKind Kind)
	{
		switch(Kind)
		{
		case EKind::DEMOS: return Config.m_QmDemoDirectory;
		case EKind::VIDEOS: return Config.m_QmVideoDirectory;
		case EKind::SCREENSHOTS: return Config.m_QmScreenshotDirectory;
		case EKind::GHOSTS: return Config.m_QmGhostDirectory;
		}
		dbg_assert_failed("Invalid media kind");
	}

	inline const char *DefaultDirectory(EKind Kind)
	{
		switch(Kind)
		{
		case EKind::DEMOS: return "demos";
		case EKind::VIDEOS: return "videos";
		case EKind::SCREENSHOTS: return "screenshots";
		case EKind::GHOSTS: return "ghosts";
		}
		dbg_assert_failed("Invalid media kind");
	}

	// 拼接失败时返回空串，不能用截断的路径写入另一个文件。
	inline std::string Join(const std::string &Directory, const std::string &Name)
	{
		if(Directory.empty())
			return {};
		std::string Path = Directory;
		if(!Name.empty())
		{
			if(Path.back() != '/')
				Path += '/';
			Path += Name;
		}
		return Path.size() < IO_MAX_PATH_LENGTH ? Path : std::string();
	}

	inline bool HasParentSegment(const std::string &Path)
	{
		return Path == ".." || str_startswith(Path.c_str(), "../") ||
		       str_find(Path.c_str(), "/../") != nullptr || str_endswith(Path.c_str(), "/..") != nullptr;
	}

	inline std::string CompletePath(IStorage *pStorage, std::string Path)
	{
		if(Path.empty() || Path.size() >= IO_MAX_PATH_LENGTH)
			return {};
		if(fs_is_relative_path(Path.c_str()))
		{
			char aSaveRoot[IO_MAX_PATH_LENGTH];
			pStorage->GetCompletePath(IStorage::TYPE_SAVE, "", aSaveRoot, sizeof(aSaveRoot));
			if(aSaveRoot[0] != '\0')
				Path = Join(aSaveRoot, Path);
		}
		if(Path.empty())
			return {};
		if(fs_is_relative_path(Path.c_str()))
		{
			char aWorkingDirectory[IO_MAX_PATH_LENGTH];
			if(!fs_getcwd(aWorkingDirectory, sizeof(aWorkingDirectory)))
				return {};
			Path = Join(aWorkingDirectory, Path);
		}
		std::replace(Path.begin(), Path.end(), '\\', '/');
		return Path;
	}

	inline std::string Directory(IStorage *pStorage, const CConfig &Config, EKind Kind)
	{
		const char *pSetting = DirectorySetting(Config, Kind);
		if(pSetting[0] == '\0')
			return DefaultDirectory(Kind);
		std::string Path = pSetting;
		std::replace(Path.begin(), Path.end(), '\\', '/');
		while(Path.size() > 1 && Path.back() == '/' && !(Path.size() == 3 && Path[1] == ':'))
			Path.pop_back();
		if(Path.size() >= 2 && Path[1] == ':' && (Path.size() < 3 || Path[2] != '/'))
			return {};
		if(fs_is_relative_path(Path.c_str()))
		{
			// 相对目录锚定配置目录，禁止越过该目录；不依赖启动工作目录。
			if(HasParentSegment(Path) || Path == "." || (Path.size() >= 2 && Path[1] == ':'))
				return {};
		}
		return CompletePath(pStorage, Path);
	}

	// 只映射这四类文件的逻辑根目录，保留其下全部子目录。
	inline std::string Resolve(IStorage *pStorage, const CConfig &Config, const char *pLogicalPath)
	{
		std::string Path = pLogicalPath;
		std::replace(Path.begin(), Path.end(), '\\', '/');
		for(const EKind Kind : {EKind::DEMOS, EKind::VIDEOS, EKind::SCREENSHOTS, EKind::GHOSTS})
		{
			const std::string Root = DefaultDirectory(Kind);
			if(Path == Root || str_startswith(Path.c_str(), (Root + '/').c_str()))
			{
				const std::string Suffix = Path.size() == Root.size() ? "" : Path.substr(Root.size() + 1);
				if(HasParentSegment(Suffix) || (!Suffix.empty() && Suffix.front() == '/'))
					return {};
				return Join(Directory(pStorage, Config, Kind), Suffix);
			}
		}
		return Path.size() < IO_MAX_PATH_LENGTH ? Path : std::string();
	}

	// 重命名目标名：保证结果带受支持的扩展名。
	// fs_split_file_extension 返回的是不带点的扩展名（"demo" 而不是 ".demo"），
	// 曾经直接把 "demo" 拼到名字后面、又拿 "demo" 去比后缀，于是
	// 「q出场demo」被判成「已经有扩展名」而漏拼，文件变成无扩展名后被浏览器过滤掉，
	// 表现就是重命名之后从列表里消失。这里统一按 ".扩展名" 比较和补齐；
	// 旧文件本身没有扩展名时，按来源补 ".demo" / ".png"。
	inline std::string RenameTargetName(const char *pNewName, const char *pOldFilename, bool BrowsingScreenshots)
	{
		if(pNewName == nullptr || pNewName[0] == '\0')
			return {};
		char aOldName[IO_MAX_PATH_LENGTH];
		char aExtension[IO_MAX_PATH_LENGTH];
		fs_split_file_extension(pOldFilename, aOldName, sizeof(aOldName), aExtension, sizeof(aExtension));
		char aSuffix[IO_MAX_PATH_LENGTH];
		if(aExtension[0] != '\0')
			str_format(aSuffix, sizeof(aSuffix), ".%s", aExtension);
		else
			str_copy(aSuffix, BrowsingScreenshots ? ".png" : ".demo", sizeof(aSuffix));
		std::string Target = pNewName;
		if(str_endswith_nocase(Target.c_str(), aSuffix) == nullptr)
			Target += aSuffix;
		return Target;
	}

	inline bool PrepareWrite(IStorage *pStorage, const std::string &Path)
	{
		std::string WholePath = CompletePath(pStorage, Path);
		size_t ParentLength = WholePath.rfind('/');
		if(ParentLength != std::string::npos && fs_makedir_rec_for(WholePath.c_str()) == 0)
		{
			while(ParentLength > 0 && WholePath[ParentLength - 1] == '/')
				--ParentLength;
			if(ParentLength == 0 || (ParentLength == 2 && WholePath[1] == ':'))
				++ParentLength;
			WholePath.resize(ParentLength);
			// 已存在的普通文件也可能让建目录返回成功。
			if(fs_is_dir(WholePath.c_str()))
				return true;
		}
		log_error("media_paths", "Could not create the output directory for '%s'", Path.c_str());
		return false;
	}

} // namespace qmclient::media_paths

#endif
