#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_MEDIA_MIGRATION_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_MEDIA_MIGRATION_H

#include <base/fs.h>
#include <base/log.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/storage.h>

#include <atomic>
#include <cctype>
#include <string>
#include <vector>

// 输出目录迁移只移动用户媒体目录内部的内容。调用方负责把配置里的相对路径
// 解析成绝对路径；这里所有文件操作都使用 TYPE_ABSOLUTE，避免再次叠加保存根。
namespace qmclient::media_migration
{
	struct SProgress
	{
		std::atomic<int> m_MovedFiles{0};
		std::atomic<int> m_RemovedDuplicates{0};
		std::atomic<int> m_Conflicts{0};
		std::atomic<int> m_Failed{0};
	};

	struct SResult
	{
		bool m_Success = true;
		bool m_Cancelled = false;
		int m_MovedFiles = 0;
		int m_RemovedDuplicates = 0;
		int m_Conflicts = 0;
		int m_Failed = 0;
		std::string m_Error;
	};

	inline bool IsWindows()
	{
#if defined(CONF_FAMILY_WINDOWS)
		return true;
#else
		return false;
#endif
	}

	inline bool EqualPath(const std::string &Left, const std::string &Right)
	{
		if(IsWindows())
			return str_comp_nocase(Left.c_str(), Right.c_str()) == 0;
		return Left == Right;
	}

	inline bool IsDriveRoot(const std::string &Path)
	{
#if defined(CONF_FAMILY_WINDOWS)
		return (Path.size() == 2 || (Path.size() == 3 && Path[2] == '/')) &&
		       Path[1] == ':' && std::isalpha(static_cast<unsigned char>(Path[0]));
#else
		(void)Path;
		return false;
#endif
	}

	inline bool IsUncShareRoot(const std::string &Path)
	{
		if(Path.size() < 3 || Path[0] != '/' || Path[1] != '/')
			return false;
		size_t Separators = 0;
		for(size_t Index = 2; Index < Path.size(); ++Index)
		{
			if(Path[Index] == '/')
				++Separators;
		}
		return Separators <= 1;
	}

	// 词法归一化绝对路径：统一斜杠、去掉 . / .. 和尾部斜杠。
	// 归一化失败（越过根）返回空串，调用方必须按无效路径处理。
	inline std::string NormalizeAbsolutePath(std::string Path)
	{
		for(char &Char : Path)
		{
			if(Char == '\\')
				Char = '/';
		}
		if(Path.empty())
			return {};

		std::string Prefix;
		size_t Pos = 0;
		if(Path.size() >= 2 && Path[0] == '/' && Path[1] == '/')
		{
			Prefix = "//";
			Pos = 2;
			for(int Part = 0; Part < 2; ++Part)
			{
				const size_t Start = Pos;
				while(Pos < Path.size() && Path[Pos] != '/')
					++Pos;
				if(Pos == Start)
					return {};
				if(Part == 0)
					Prefix.append(Path, Start, Pos - Start);
				else
					Prefix.append("/").append(Path, Start, Pos - Start);
				while(Pos < Path.size() && Path[Pos] == '/')
					++Pos;
			}
		}
#if defined(CONF_FAMILY_WINDOWS)
		else if(Path.size() >= 2 && std::isalpha(static_cast<unsigned char>(Path[0])) && Path[1] == ':')
		{
			if(Path.size() > 2 && Path[2] != '/')
				return {};
			Prefix = Path.substr(0, 2);
			Pos = 2;
		}
#endif
		else if(Path[0] == '/')
		{
			Pos = 0;
		}
		else
		{
			return {};
		}

		std::vector<std::string> vParts;
		while(Pos < Path.size())
		{
			while(Pos < Path.size() && Path[Pos] == '/')
				++Pos;
			if(Pos >= Path.size())
				break;
			const size_t Start = Pos;
			while(Pos < Path.size() && Path[Pos] != '/')
				++Pos;
			std::string Part = Path.substr(Start, Pos - Start);
			if(Part.empty() || Part == ".")
				continue;
			if(Part == "..")
			{
				if(vParts.empty())
					return {};
				vParts.pop_back();
				continue;
			}
			vParts.push_back(std::move(Part));
		}

		std::string Result = Prefix;
		for(const std::string &Part : vParts)
		{
			if(Result.empty() || Result.back() != '/')
				Result += '/';
			Result += Part;
		}
		if(Result.empty())
			Result = "/";
		return Result;
	}

	inline bool IsAncestorOrSame(const std::string &Ancestor, const std::string &Path)
	{
		if(EqualPath(Ancestor, Path))
			return true;
		if(Ancestor == "/")
			return !Path.empty() && Path[0] == '/';
		if(Ancestor.empty() || Path.size() <= Ancestor.size())
			return false;
		if(!EqualPath(Ancestor, Path.substr(0, Ancestor.size())))
			return false;
		return Path[Ancestor.size()] == '/';
	}

	inline std::string Join(const std::string &Directory, const std::string &Name)
	{
		if(Directory.empty() || Name.empty())
			return {};
		if(Directory.size() + Name.size() + 2 > IO_MAX_PATH_LENGTH)
			return {};
		std::string Result = Directory;
		if(Result.back() != '/')
			Result += '/';
		Result += Name;
		return Result;
	}

	inline std::string StorageRoot(IStorage *pStorage, int Type)
	{
		if(pStorage == nullptr)
			return {};
		char aRoot[IO_MAX_PATH_LENGTH];
		pStorage->GetCompletePath(Type, "", aRoot, sizeof(aRoot));
		return NormalizeAbsolutePath(aRoot);
	}

	// 保存根内部只有这些名字归客户端自己管理；把媒体目录指向它们会把配置、
	// 皮肤、地图等一起迁移走，直接拒绝。
	inline bool IsReservedSaveSubdirectory(const std::string &Path, const std::string &SaveRoot)
	{
		if(SaveRoot.empty() || EqualPath(SaveRoot, Path) || !IsAncestorOrSame(SaveRoot, Path))
			return false;
		std::string Relative = Path.substr(SaveRoot.size());
		size_t Start = 0;
		while(Start < Relative.size() && Relative[Start] == '/')
			++Start;
		const size_t End = Relative.find('/', Start);
		const std::string First = Relative.substr(Start, End == std::string::npos ? std::string::npos : End - Start);
		for(const char *pReserved : {"qmclient", "themes", "skins", "maps", "downloadedmaps"})
		{
			if(EqualPath(First, pReserved))
				return true;
		}
		return false;
	}

	inline bool IsSafeMediaRoot(IStorage *pStorage, const std::string &RawPath)
	{
		const std::string Path = NormalizeAbsolutePath(RawPath);
		if(Path.empty() || Path == "/" || IsDriveRoot(Path) || IsUncShareRoot(Path))
			return false;

		// 保存根内部允许放自定义输出目录；其他存储根（随包资源、程序目录）
		// 既不能整体被迁移，也不能在内部写媒体文件。
		if(pStorage != nullptr)
		{
			for(int Type = IStorage::TYPE_SAVE; Type < pStorage->NumPaths(); ++Type)
			{
				const std::string Root = StorageRoot(pStorage, Type);
				if(Root.empty())
					continue;
				const bool Overlaps = Type == IStorage::TYPE_SAVE ?
							      IsAncestorOrSame(Path, Root) :
							      (IsAncestorOrSame(Path, Root) || IsAncestorOrSame(Root, Path));
				if(Overlaps)
					return false;
			}
			if(IsReservedSaveSubdirectory(Path, StorageRoot(pStorage, IStorage::TYPE_SAVE)))
				return false;
		}

		char aExecutable[IO_MAX_PATH_LENGTH];
		if(fs_executable_path(aExecutable, sizeof(aExecutable)) == 0)
		{
			const size_t Length = str_length(aExecutable);
			size_t Slash = Length;
			while(Slash > 0 && aExecutable[Slash - 1] != '/' && aExecutable[Slash - 1] != '\\')
				--Slash;
			if(Slash > 0)
			{
				aExecutable[Slash - 1] = '\0';
				const std::string ExecutableDir = NormalizeAbsolutePath(aExecutable);
				// 便携版的保存根就在程序目录下，不能拒绝程序目录的所有子目录；
				// 只拒绝把程序目录本身或它的父目录当成媒体根。
				if(!ExecutableDir.empty() && IsAncestorOrSame(Path, ExecutableDir))
					return false;
			}
		}
		return true;
	}

	inline bool PathsOverlap(const std::string &Left, const std::string &Right)
	{
		const std::string NormalizedLeft = NormalizeAbsolutePath(Left);
		const std::string NormalizedRight = NormalizeAbsolutePath(Right);
		if(NormalizedLeft.empty() || NormalizedRight.empty())
			return true;
		return IsAncestorOrSame(NormalizedLeft, NormalizedRight) || IsAncestorOrSame(NormalizedRight, NormalizedLeft);
	}

	// Windows 实现放在 media_migration.cpp，避免 windows.h 的 MAP 等宏污染
	// 整棵 QmUi 头文件。
	bool PathIsLink(const std::string &Path);

	inline bool EnsureFolder(IStorage *pStorage, const std::string &Path)
	{
		if(pStorage == nullptr || Path.empty())
			return false;
		if(pStorage->FolderExists(Path.c_str(), IStorage::TYPE_ABSOLUTE))
			return true;
		if(pStorage->FileExists(Path.c_str(), IStorage::TYPE_ABSOLUTE))
			return false;
		std::string Probe = Path;
		if(Probe.back() != '/')
			Probe += '/';
		Probe += ".qm_media_migration_probe";
		if(fs_makedir_rec_for(Probe.c_str()) != 0)
			return false;
		return pStorage->FolderExists(Path.c_str(), IStorage::TYPE_ABSOLUTE);
	}

	inline bool FilesEqual(IStorage *pStorage, const std::string &Left, const std::string &Right)
	{
		SHA256_DIGEST LeftDigest;
		SHA256_DIGEST RightDigest;
		return pStorage->CalculateHashes(Left.c_str(), IStorage::TYPE_ABSOLUTE, &LeftDigest) &&
		       pStorage->CalculateHashes(Right.c_str(), IStorage::TYPE_ABSOLUTE, &RightDigest) &&
		       LeftDigest == RightDigest;
	}

	inline std::string UniqueTarget(IStorage *pStorage, const std::string &Target, bool Directory)
	{
		const char *pName = fs_filename(Target.c_str());
		if(pName == nullptr || pName[0] == '\0')
			return {};
		std::string Base;
		std::string Extension;
		if(!Directory)
		{
			char aName[IO_MAX_PATH_LENGTH];
			char aExtension[IO_MAX_PATH_LENGTH];
			fs_split_file_extension(pName, aName, sizeof(aName), aExtension, sizeof(aExtension));
			Base = aName;
			if(aExtension[0] != '\0')
				Extension = std::string(".") + aExtension;
		}
		else
		{
			Base = pName;
		}
		if(Base.empty())
			return {};

		std::string Parent = Target.substr(0, Target.size() - str_length(pName));
		if(!Parent.empty() && Parent.back() == '/')
			Parent.pop_back();
		for(int Index = 1; Index < 10000; ++Index)
		{
			std::string Candidate = Base;
			Candidate += " (";
			Candidate += std::to_string(Index);
			Candidate += ')';
			Candidate += Extension;
			Candidate = Join(Parent, Candidate);
			if(Candidate.empty())
				return {};
			if(!pStorage->FileExists(Candidate.c_str(), IStorage::TYPE_ABSOLUTE) &&
				!pStorage->FolderExists(Candidate.c_str(), IStorage::TYPE_ABSOLUTE))
				return Candidate;
		}
		return {};
	}

	inline bool CopyFileVerified(IStorage *pStorage, const std::string &Source, const std::string &Target)
	{
		std::string Temporary = Target + ".qm_media_migration_" + std::to_string(pid());
		if(Temporary.size() >= IO_MAX_PATH_LENGTH)
			return false;
		pStorage->RemoveFile(Temporary.c_str(), IStorage::TYPE_ABSOLUTE);

		IOHANDLE Reader = pStorage->OpenFile(Source.c_str(), IOFLAG_READ, IStorage::TYPE_ABSOLUTE);
		if(Reader == nullptr)
			return false;
		IOHANDLE Writer = pStorage->OpenFile(Temporary.c_str(), IOFLAG_WRITE | IOFLAG_EXCLUSIVE, IStorage::TYPE_ABSOLUTE);
		if(Writer == nullptr)
		{
			io_close(Reader);
			return false;
		}

		bool Success = true;
		unsigned char aBuffer[64 * 1024];
		while(true)
		{
			const int Read = io_read(Reader, aBuffer, sizeof(aBuffer));
			if(Read < 0 || (Read > 0 && io_write(Writer, aBuffer, Read) != static_cast<unsigned>(Read)))
			{
				Success = false;
				break;
			}
			if(Read == 0)
				break;
		}
		Success &= io_close(Reader) == 0;
		Success &= io_close(Writer) == 0;
		Success &= FilesEqual(pStorage, Source, Temporary);
		if(!Success || !pStorage->MoveFileNoReplace(Temporary.c_str(), Target.c_str(), IStorage::TYPE_ABSOLUTE))
		{
			pStorage->RemoveFile(Temporary.c_str(), IStorage::TYPE_ABSOLUTE);
			return false;
		}
		return true;
	}

	inline bool MoveFile(IStorage *pStorage, const std::string &Source, const std::string &InitialTarget, SProgress &Progress, SResult &Result)
	{
		std::string Target = InitialTarget;
		if(pStorage->FolderExists(Target.c_str(), IStorage::TYPE_ABSOLUTE))
		{
			Target = UniqueTarget(pStorage, Target, false);
			if(Target.empty())
			{
				Result.m_Error = "could not allocate a conflict-free target name";
				++Progress.m_Failed;
				return false;
			}
			++Progress.m_Conflicts;
		}
		else if(pStorage->FileExists(Target.c_str(), IStorage::TYPE_ABSOLUTE))
		{
			if(FilesEqual(pStorage, Source, Target))
			{
				if(pStorage->RemoveFile(Source.c_str(), IStorage::TYPE_ABSOLUTE))
				{
					++Progress.m_RemovedDuplicates;
					return true;
				}
				Result.m_Error = "could not remove duplicate source file";
				++Progress.m_Failed;
				return false;
			}
			Target = UniqueTarget(pStorage, Target, false);
			if(Target.empty())
			{
				Result.m_Error = "could not allocate a conflict-free target name";
				++Progress.m_Failed;
				return false;
			}
			++Progress.m_Conflicts;
		}

		const bool Moved = pStorage->MoveFileNoReplace(Source.c_str(), Target.c_str(), IStorage::TYPE_ABSOLUTE) ||
				   (CopyFileVerified(pStorage, Source, Target) &&
					   pStorage->RemoveFile(Source.c_str(), IStorage::TYPE_ABSOLUTE));
		if(!Moved)
		{
			log_error("media_migration", "Failed to move '%s' to '%s'", Source.c_str(), Target.c_str());
			Result.m_Error = "could not move a file";
			++Progress.m_Failed;
			return false;
		}
		++Progress.m_MovedFiles;
		return true;
	}

	struct STreeEntry
	{
		std::string m_Name;
		bool m_IsDirectory = false;
	};

	inline int CollectTreeEntry(const CFsFileInfo *pInfo, int IsDir, int, void *pUser)
	{
		auto *pEntries = static_cast<std::vector<STreeEntry> *>(pUser);
		if(pInfo == nullptr || pInfo->m_pName == nullptr)
			return 0;
		if(str_comp(pInfo->m_pName, ".") == 0 || str_comp(pInfo->m_pName, "..") == 0)
			return 0;
		pEntries->push_back({pInfo->m_pName, IsDir != 0});
		return 0;
	}

	inline bool MoveDirectoryContents(IStorage *pStorage, const std::string &Source, const std::string &Target,
		std::atomic<bool> *pCancel, SProgress &Progress, SResult &Result)
	{
		if(!EnsureFolder(pStorage, Target))
		{
			log_error("media_migration", "Could not create migration target '%s'", Target.c_str());
			Result.m_Error = "could not create the target directory";
			++Progress.m_Failed;
			return false;
		}

		std::vector<STreeEntry> vEntries;
		pStorage->ListDirectoryInfo(IStorage::TYPE_ABSOLUTE, Source.c_str(), CollectTreeEntry, &vEntries);
		bool Success = true;
		for(const STreeEntry &Entry : vEntries)
		{
			if(pCancel != nullptr && pCancel->load())
			{
				Result.m_Cancelled = true;
				Success = false;
				break;
			}
			const std::string SourcePath = Join(Source, Entry.m_Name);
			std::string TargetPath = Join(Target, Entry.m_Name);
			if(SourcePath.empty() || TargetPath.empty())
			{
				Result.m_Error = "path too long";
				++Progress.m_Failed;
				Success = false;
				continue;
			}
			if(Entry.m_IsDirectory)
			{
				if(PathIsLink(SourcePath))
				{
					log_warn("media_migration", "Skipping linked directory '%s'", SourcePath.c_str());
					Result.m_Error = "linked directories are not migrated";
					++Progress.m_Failed;
					Success = false;
					continue;
				}
				if(pStorage->FileExists(TargetPath.c_str(), IStorage::TYPE_ABSOLUTE))
				{
					TargetPath = UniqueTarget(pStorage, TargetPath, true);
					if(TargetPath.empty())
					{
						Result.m_Error = "could not allocate a conflict-free directory name";
						++Progress.m_Failed;
						Success = false;
						continue;
					}
					++Progress.m_Conflicts;
				}
				if(!MoveDirectoryContents(pStorage, SourcePath, TargetPath, pCancel, Progress, Result))
					Success = false;
			}
			else
			{
				if(!MoveFile(pStorage, SourcePath, TargetPath, Progress, Result))
					Success = false;
			}
		}
		return Success;
	}

	inline SResult Migrate(IStorage *pStorage, const std::string &RawFrom, const std::string &RawTo,
		std::atomic<bool> *pCancel, SProgress *pProgress = nullptr)
	{
		SResult Result;
		SProgress LocalProgress;
		SProgress &Progress = pProgress != nullptr ? *pProgress : LocalProgress;
		if(pStorage == nullptr)
		{
			Result.m_Success = false;
			Result.m_Error = "storage unavailable";
			return Result;
		}

		const std::string From = NormalizeAbsolutePath(RawFrom);
		const std::string To = NormalizeAbsolutePath(RawTo);
		if(From.empty() || To.empty())
		{
			Result.m_Success = false;
			Result.m_Error = "invalid path";
			return Result;
		}
		if(!IsSafeMediaRoot(pStorage, From) || !IsSafeMediaRoot(pStorage, To))
		{
			Result.m_Success = false;
			Result.m_Error = "unsafe media root";
			return Result;
		}
		if(PathsOverlap(From, To))
		{
			Result.m_Success = false;
			Result.m_Error = "source and target directories overlap";
			return Result;
		}
		if(!pStorage->FolderExists(From.c_str(), IStorage::TYPE_ABSOLUTE))
		{
			Result.m_Success = EnsureFolder(pStorage, To);
			if(!Result.m_Success)
				Result.m_Error = "could not create the target directory";
			return Result;
		}
		if(!EnsureFolder(pStorage, To))
		{
			Result.m_Success = false;
			Result.m_Error = "could not create the target directory";
			return Result;
		}

		const bool Moved = MoveDirectoryContents(pStorage, From, To, pCancel, Progress, Result);
		Result.m_MovedFiles = Progress.m_MovedFiles.load();
		Result.m_RemovedDuplicates = Progress.m_RemovedDuplicates.load();
		Result.m_Conflicts = Progress.m_Conflicts.load();
		Result.m_Failed = Progress.m_Failed.load();
		Result.m_Cancelled = pCancel != nullptr && pCancel->load();
		Result.m_Success = Moved && !Result.m_Cancelled && Result.m_Failed == 0;
		return Result;
	}
} // namespace qmclient::media_migration

#endif
