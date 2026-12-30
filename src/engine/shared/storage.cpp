/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include <base/hash_ctxt.h>
#include <base/log.h>
#include <base/math.h>
#include <base/system.h>
#include <base/windows.h>

#include <engine/client/updater.h>
#include <engine/shared/linereader.h>
#include <engine/shared/qm_storage_layout.h>
#include <engine/storage.h>

#include <zlib.h>

#include <cstdlib>
#include <cstring>
#include <optional>
#include <unordered_set>

bool StoragePathFromExecutable(const char *pExecutablePath, const char *pRelativePath, char *pBuffer, unsigned BufferSize)
{
	if(pExecutablePath == nullptr || pRelativePath == nullptr || pBuffer == nullptr || BufferSize == 0)
		return false;

	const char *pLastSeparator = nullptr;
	for(const char *pIter = pExecutablePath; *pIter != '\0'; ++pIter)
	{
		if(*pIter == '/' || *pIter == '\\')
			pLastSeparator = pIter;
	}
	if(pLastSeparator == nullptr)
	{
		pBuffer[0] = '\0';
		return false;
	}

	const int DirectoryLength = (int)(pLastSeparator - pExecutablePath);
	if(static_cast<size_t>(DirectoryLength) + 1 + str_length(pRelativePath) >= BufferSize)
	{
		pBuffer[0] = '\0';
		return false;
	}
	if(DirectoryLength == 0)
		str_format(pBuffer, BufferSize, "/%s", pRelativePath);
	else
		str_format(pBuffer, BufferSize, "%.*s/%s", DirectoryLength, pExecutablePath, pRelativePath);
	return true;
}

namespace
{

	class CStorage : public IStorage
	{
		char m_aaStoragePaths[MAX_PATHS][IO_MAX_PATH_LENGTH];
		int m_NumPaths = 0;
		char m_aUserdir[IO_MAX_PATH_LENGTH] = "";
		char m_aLegacyUserdir[IO_MAX_PATH_LENGTH] = "";
		char m_aDatadir[IO_MAX_PATH_LENGTH] = "";
		char m_aCurrentdir[IO_MAX_PATH_LENGTH] = "";
		char m_aBinarydir[IO_MAX_PATH_LENGTH] = "";
		char m_aExecutablePath[IO_MAX_PATH_LENGTH] = "";

	public:
		explicit CStorage(const char *pExecutablePath = nullptr)
		{
			if(pExecutablePath != nullptr)
				str_copy(m_aExecutablePath, pExecutablePath);
		}

		bool Init(EInitializationType InitializationType, int NumArgs, const char **ppArguments)
		{
			dbg_assert(NumArgs > 0, "Expected at least one argument");
			const char *pExecutablePath = ppArguments[0];
			// 便携存储锚定实际程序位置，不能被快捷方式的工作目录影响。
			if(fs_executable_path(m_aExecutablePath, sizeof(m_aExecutablePath)) == 0)
				pExecutablePath = m_aExecutablePath;
			else
				str_copy(m_aExecutablePath, pExecutablePath);

			const bool IsClient = InitializationType == EInitializationType::CLIENT ||
					      InitializationType == EInitializationType::CLIENT_PORTABLE || InitializationType == EInitializationType::CLIENT_TEST;
			// 客户端只在 AddPath 实际选择 $USERDIR 时才解析用户目录。
			if(!IsClient)
				FindUserDirectory();
			FindDataDirectory(pExecutablePath, InitializationType == EInitializationType::CLIENT_PORTABLE);
			FindCurrentDirectory();
			FindBinaryDirectory(pExecutablePath);

#if defined(CONF_FAMILY_WINDOWS)
			if(IsClient)
			{
				const auto TestRoot = windows_getenv_utf8(L"QMCLIENT_TEST_STORAGE_ROOT");
				if(!TestRoot)
				{
					log_error("storage", "Failed to read QMCLIENT_TEST_STORAGE_ROOT as UTF-8");
					return false;
				}
				if(InitializationType == EInitializationType::CLIENT_TEST)
				{
					if(TestRoot->empty())
					{
						log_error("storage", "This isolated test client requires QMCLIENT_TEST_STORAGE_ROOT. Start it from the test runner or use a normal or portable client to play.");
						return false;
					}
					// 隔离根是现存目录，不解释 storage.cfg 的占位符或相对路径。
					if(!windows_is_absolute_path(*TestRoot) || !AddPath(TestRoot->c_str()))
					{
						log_error("storage", "QMCLIENT_TEST_STORAGE_ROOT must be an existing absolute directory");
						return false;
					}
					AddPath("$DATADIR");
				}
				else
				{
					// 防止回归 runner 误用生产构建而污染真实用户存档。
					if(!TestRoot->empty())
					{
						log_error("storage", "isolated process tests require a QMCLIENT_TEST_STORAGE build (got %s)",
							InitializationType == EInitializationType::CLIENT_PORTABLE ? "portable" : "normal");
						return false;
					}
					if(!LoadPathsFromFile(pExecutablePath))
						return false;
					if(!m_NumPaths)
					{
						if(!AddPath(InitializationType == EInitializationType::CLIENT_PORTABLE ? "$EXEDIR/profile" : "$USERDIR"))
							return false;
						AddPath("$DATADIR");
					}
				}
			}
			else
#endif
			{
				if(!LoadPathsFromFile(pExecutablePath))
					return false;
				if(!m_NumPaths && !AddDefaultPaths())
					return false;
			}

			if(InitializationType == EInitializationType::BASIC)
			{
				return true;
			}

			if(m_aaStoragePaths[TYPE_SAVE][0] != '\0')
			{
				if(fs_makedir_rec_for(m_aaStoragePaths[TYPE_SAVE]) != 0 ||
					fs_makedir(m_aaStoragePaths[TYPE_SAVE]) != 0)
				{
					log_error("storage", "failed to create the user directory");
					return false;
				}
			}

			// 早期版本在 DDNet 目录不存在时回退使用 Teeworlds 目录；DDNet 目录出现后
			// 把其中的 QmClient 数据迁移过来，否则用户会突然变成全新配置。
			if(IsClient && m_aLegacyUserdir[0] != '\0' &&
				m_aaStoragePaths[TYPE_SAVE][0] != '\0' &&
				str_comp(m_aaStoragePaths[TYPE_SAVE], m_aUserdir) == 0)
			{
				if(!qm_storage::MigrateLegacyUserDirectory(this, m_aLegacyUserdir))
					log_warn("storage", "legacy Teeworlds user directory migration is incomplete; will retry on next start");
			}

			bool Success = true;
			if(IsClient)
			{
				static constexpr const char *CLIENT_DIRS[] = {
					"assets",
					"assets/emoticons",
					"assets/entities",
					"assets/entity_bg",
					"assets/extras",
					"assets/game",
					"assets/hud",
					"assets/particles",
					"audio",
					"communityicons",
					"downloadedmaps",
					"downloadedskins",
					"mapres",
					"maps",
					"maps/auto",
					"screenshots",
					"screenshots/auto",
					"screenshots/auto/stats",
					"skins",
					"skins7",
					"themes",
#if defined(CONF_VIDEORECORDER)
					"videos"
#endif
				};

				for(const char *pDir : CLIENT_DIRS)
					Success &= CreateFolder(pDir, TYPE_SAVE);
			}

			static constexpr const char *COMMON_DIRS[] = {
				"dumps",
				"dumps/QmClient_Crash",
				"demos",
				"demos/auto",
				"demos/auto/race",
				"demos/auto/server",
				"demos/highlight",
				"demos/replays",
				"editor",
				"editor/automap",
				"ghosts",
				"teehistorian"};

			for(const char *pDir : COMMON_DIRS)
				Success &= CreateFolder(pDir, TYPE_SAVE);

			if(!Success)
			{
				log_error("storage", "failed to create default folders in the user directory");
			}

			return Success;
		}

		bool LoadPathsFromFile(const char *pArgv0)
		{
			static constexpr char CONFIG_FILENAME[] = "storage.cfg";
			char aExecutableStoragePath[IO_MAX_PATH_LENGTH + sizeof(CONFIG_FILENAME) - 1];
			const bool HasExecutableConfigPath = StoragePathFromExecutable(pArgv0, CONFIG_FILENAME, aExecutableStoragePath, sizeof(aExecutableStoragePath));
			if(!HasExecutableConfigPath && (std::strchr(pArgv0, '/') || std::strchr(pArgv0, '\\')))
			{
				log_error("storage", "executable storage configuration path is too long");
				return false;
			}
			const char *pConfigPath = HasExecutableConfigPath ? aExecutableStoragePath : CONFIG_FILENAME;
			bool NotFound = false;
			IOHANDLE File = io_open_read_regular_checked(pConfigPath, &NotFound);
			// 只有配置文件缺失时才换位置，避免读取失败后改用其他存档目录。
			if(!File && NotFound && HasExecutableConfigPath)
			{
				pConfigPath = CONFIG_FILENAME;
				File = io_open_read_regular_checked(pConfigPath, &NotFound);
			}
			if(!File && NotFound)
				return true;

			CLineReader LineReader;
			if(!LineReader.OpenFile(File))
			{
				log_error("storage", "couldn't read storage configuration '%s'", pConfigPath);
				return false;
			}
			while(const char *pLine = LineReader.Get())
			{
				const char *pLineWithoutPrefix = str_startswith(pLine, "add_path ");
				if(pLineWithoutPrefix)
				{
					if(!AddPath(pLineWithoutPrefix) && !m_NumPaths)
					{
						log_error("storage", "failed to add path for the user directory");
						return false;
					}
				}
			}

			if(!m_NumPaths)
			{
				log_info("storage", "no paths configured in storage.cfg, using defaults");
			}
			return true;
		}

		bool AddDefaultPaths()
		{
			log_info("storage", "using standard paths");
			if(!AddPath("$USERDIR"))
			{
				log_error("storage", "failed to add default path for the user directory");
				return false;
			}
			AddPath("$DATADIR");
			AddPath("$CURRENTDIR");
			return true;
		}

		bool AddPath(const char *pPath)
		{
			if(!pPath[0])
			{
				log_error("storage", "cannot add empty path");
				return false;
			}
			if(m_NumPaths >= MAX_PATHS)
			{
				log_error("storage", "cannot add path '%s', the maximum number of paths is %d", pPath, MAX_PATHS);
				return false;
			}

			if(!str_comp(pPath, "$USERDIR"))
			{
				// 便携版默认不查找用户目录，但允许 storage.cfg 显式选择它。
				if(!m_aUserdir[0])
					FindUserDirectory();
				if(m_aUserdir[0])
				{
					str_copy(m_aaStoragePaths[m_NumPaths++], m_aUserdir);
					log_info("storage", "added path '$USERDIR' ('%s')", m_aUserdir);
					return true;
				}
				else
				{
					log_error("storage", "cannot add path '$USERDIR' because it could not be determined");
					return false;
				}
			}
			else if(!str_comp(pPath, "$DATADIR"))
			{
				if(m_aDatadir[0])
				{
					str_copy(m_aaStoragePaths[m_NumPaths++], m_aDatadir);
					log_info("storage", "added path '$DATADIR' ('%s')", m_aDatadir);
					return true;
				}
				else
				{
					log_error("storage", "cannot add path '$DATADIR' because it could not be determined");
					return false;
				}
			}
			else if(!str_comp(pPath, "$EXEDIR/profile"))
			{
				char aProfile[IO_MAX_PATH_LENGTH];
				if(!StoragePathFromExecutable(m_aExecutablePath, "profile", aProfile, sizeof(aProfile)))
					return false;
				// 首次启动自动创建便携存档；失败终止初始化，不悄悄回落用户目录。
				if(m_NumPaths == 0 && (fs_makedir_rec_for(aProfile) != 0 || fs_makedir(aProfile) != 0))
				{
					log_error("storage", "cannot create portable profile directory '%s'", aProfile);
					return false;
				}
				if(!fs_is_dir(aProfile))
				{
					log_error("storage", "portable profile path is not a directory '%s'", aProfile);
					return false;
				}
				str_copy(m_aaStoragePaths[m_NumPaths++], aProfile);
				log_info("storage", "added executable profile path '%s'", aProfile);
				return true;
			}
			else if(!str_comp(pPath, "$CURRENTDIR"))
			{
				m_aaStoragePaths[m_NumPaths++][0] = '\0';
				log_info("storage", "added path '$CURRENTDIR' ('%s')", m_aCurrentdir);
				return true;
			}
			else if(str_utf8_check(pPath))
			{
				if(std::strlen(pPath) >= sizeof(m_aaStoragePaths[0]))
				{
					log_error("storage", "cannot add path '%s', which exceeds the storage path limit", pPath);
					return false;
				}
				if(fs_is_dir(pPath))
				{
					str_copy(m_aaStoragePaths[m_NumPaths++], pPath);
					log_info("storage", "added path '%s'", pPath);
					return true;
				}
				else
				{
					log_error("storage", "cannot add path '%s', which is not a directory", pPath);
					return false;
				}
			}
			else
			{
				log_error("storage", "cannot add path containing invalid UTF-8");
				return false;
			}
		}

		void FindUserDirectory()
		{
			m_aLegacyUserdir[0] = '\0';
#if defined(CONF_PLATFORM_ANDROID)
			// See InitAndroid in android_main.cpp for details about Android storage handling.
			// The current working directory is set to the app specific external storage location
			// on Android. The user data is stored within a folder "user" in the external storage.
			str_copy(m_aUserdir, "user");
#else
			char aPrimaryUserdir[IO_MAX_PATH_LENGTH] = "";
			char aFallbackUserdir[IO_MAX_PATH_LENGTH] = "";
			if(fs_storage_path("DDNet", aPrimaryUserdir, sizeof(aPrimaryUserdir)))
			{
				log_error("storage", "could not determine user directory");
				aPrimaryUserdir[0] = '\0';
			}
			if(fs_storage_path("Teeworlds", aFallbackUserdir, sizeof(aFallbackUserdir)))
			{
				log_error("storage", "could not determine fallback user directory");
				aFallbackUserdir[0] = '\0';
			}

			const bool PrimaryExists = aPrimaryUserdir[0] != '\0' && fs_is_dir(aPrimaryUserdir);
			const bool FallbackExists = aFallbackUserdir[0] != '\0' && fs_is_dir(aFallbackUserdir);
			if(!PrimaryExists && FallbackExists)
			{
				str_copy(m_aUserdir, aFallbackUserdir, sizeof(m_aUserdir));
			}
			else
			{
				str_copy(m_aUserdir, aPrimaryUserdir, sizeof(m_aUserdir));
				if(PrimaryExists && FallbackExists && str_comp(aPrimaryUserdir, aFallbackUserdir) != 0)
					str_copy(m_aLegacyUserdir, aFallbackUserdir, sizeof(m_aLegacyUserdir));
			}
#endif
		}

		void FindDataDirectory(const char *pArgv0, bool ExecutableOnly = false)
		{
			// 1) prefer data next to the executable so shortcut working directories cannot shadow it
			const char *pExecutablePath = pArgv0;
#ifdef CONF_PLATFORM_HAIKU
			char *pResolvedExecutablePath = realpath(pArgv0, nullptr);
			if(pResolvedExecutablePath != nullptr)
				pExecutablePath = pResolvedExecutablePath;
#endif
			char aExecutableMapresPath[IO_MAX_PATH_LENGTH];
			char aExecutableDataPath[IO_MAX_PATH_LENGTH];
			const bool HasExecutableDataPaths =
				StoragePathFromExecutable(pExecutablePath, "data/mapres", aExecutableMapresPath, sizeof(aExecutableMapresPath)) &&
				StoragePathFromExecutable(pExecutablePath, "data", aExecutableDataPath, sizeof(aExecutableDataPath));
#ifdef CONF_PLATFORM_HAIKU
			free(pResolvedExecutablePath);
#endif
			if(HasExecutableDataPaths && fs_is_dir(aExecutableMapresPath))
			{
				str_copy(m_aDatadir, aExecutableDataPath);
				return;
			}

			// 便携发布只读取随程序分发的资源，工作目录不能接管资源搜索。
			if(ExecutableOnly)
				return;

#if defined(DATA_DIR)
			// 2) use compiled-in data-dir if present
			if(fs_is_dir(DATA_DIR "/mapres"))
			{
				str_copy(m_aDatadir, DATA_DIR);
				return;
			}
#endif

			// 3) retain the current-directory fallback for development and portable layouts
			if(fs_is_dir("data/mapres"))
			{
				str_copy(m_aDatadir, "data");
				return;
			}

#if defined(CONF_FAMILY_UNIX)
			// 4) check for all default locations
			{
				const char *apDirs[] = {
					"/usr/share/ddnet",
					"/usr/share/games/ddnet",
					"/usr/local/share/ddnet",
					"/usr/local/share/games/ddnet",
					"/usr/pkg/share/ddnet",
					"/usr/pkg/share/games/ddnet",
					"/opt/ddnet"};

				for(const char *pDir : apDirs)
				{
					char aBuf[IO_MAX_PATH_LENGTH];
					str_format(aBuf, sizeof(aBuf), "%s/data/mapres", pDir);
					if(fs_is_dir(aBuf))
					{
						str_format(m_aDatadir, sizeof(m_aDatadir), "%s/data", pDir);
						return;
					}
				}
			}
#endif

			log_warn("storage", "no data directory found");
		}

		bool FindCurrentDirectory()
		{
			if(!fs_getcwd(m_aCurrentdir, sizeof(m_aCurrentdir)))
			{
				log_error("storage", "could not determine current directory");
				return false;
			}
			return true;
		}

		void FindBinaryDirectory(const char *pArgv0)
		{
#if defined(BINARY_DIR)
			str_copy(m_aBinarydir, BINARY_DIR);
			return;
#endif

			if(fs_executable_path(m_aBinarydir, sizeof(m_aBinarydir)) == 0)
			{
				fs_parent_dir(m_aBinarydir);
				return;
			}

			// check for usable path in argv[0]
			{
				unsigned int Pos = ~0U;
				for(unsigned i = 0; pArgv0[i]; i++)
					if(pArgv0[i] == '/' || pArgv0[i] == '\\')
						Pos = i;

				if(Pos < IO_MAX_PATH_LENGTH)
				{
					char aBuf[IO_MAX_PATH_LENGTH];
					str_copy(m_aBinarydir, pArgv0, Pos + 1);
					str_format(aBuf, sizeof(aBuf), "%s/" PLAT_SERVER_EXEC, m_aBinarydir);
					if(fs_is_file(aBuf))
					{
						return;
					}
					// Also look for client binary. (see https://github.com/ddnet/ddnet/issues/11418)
					str_format(aBuf, sizeof(aBuf), "%s/" PLAT_CLIENT_EXEC, m_aBinarydir);
					if(fs_is_file(aBuf))
					{
						return;
					}
#if defined(CONF_PLATFORM_MACOS)
					str_append(m_aBinarydir, "/../../../DDNet-Server.app/Contents/MacOS");
					str_format(aBuf, sizeof(aBuf), "%s/" PLAT_SERVER_EXEC, m_aBinarydir);
					if(fs_is_file(aBuf))
					{
						return;
					}
#endif
				}
			}

			// no binary directory found, use $PATH on Posix, $PWD on Windows
			m_aBinarydir[0] = '\0';
		}

		bool GetDataPath(const char *pFilename, char *pBuffer, unsigned BufferSize) const override
		{
			if(BufferSize == 0)
				return false;
			pBuffer[0] = '\0';
			if(!m_aDatadir[0] || pFilename == nullptr || !pFilename[0] || pFilename[0] == '/' || pFilename[0] == '\\' || str_find(pFilename, ":") != nullptr || !fs_is_relative_path(pFilename) ||
				str_find(pFilename, "../") != nullptr || str_find(pFilename, "..\\") != nullptr || str_comp(pFilename, "..") == 0 || str_endswith(pFilename, "/..") || str_endswith(pFilename, "\\.."))
				return false;
			char aPath[IO_MAX_PATH_LENGTH];
			const size_t Length = static_cast<size_t>(str_length(m_aDatadir)) + 1 + str_length(pFilename);
			if(Length >= sizeof(aPath) || Length >= BufferSize)
				return false;
			str_format(aPath, sizeof(aPath), "%s/%s", m_aDatadir, pFilename);
			str_copy(pBuffer, aPath, BufferSize);
			return true;
		}

		bool GetExecutablePath(const char *pFilename, char *pBuffer, unsigned BufferSize) const override
		{
			if(BufferSize == 0)
				return false;
			pBuffer[0] = '\0';
			if(pFilename == nullptr || !pFilename[0] || pFilename[0] == '/' || pFilename[0] == '\\' || str_find(pFilename, ":") != nullptr || !fs_is_relative_path(pFilename) ||
				str_find(pFilename, "../") != nullptr || str_find(pFilename, "..\\") != nullptr || str_comp(pFilename, "..") == 0 || str_endswith(pFilename, "/..") || str_endswith(pFilename, "\\.."))
				return false;
			return StoragePathFromExecutable(m_aExecutablePath, pFilename, pBuffer, BufferSize);
		}

		int NumPaths() const override
		{
			return m_NumPaths;
		}

		struct SListDirectoryInfoUniqueCallbackData
		{
			FS_LISTDIR_CALLBACK_FILEINFO m_pfnDelegate;
			void *m_pDelegateUser;
			std::unordered_set<std::string> m_Seen;
		};

		static int ListDirectoryInfoUniqueCallback(const CFsFileInfo *pInfo, int IsDir, int Type, void *pUser)
		{
			SListDirectoryInfoUniqueCallbackData *pData = static_cast<SListDirectoryInfoUniqueCallbackData *>(pUser);
			auto [_, InsertionTookPlace] = pData->m_Seen.emplace(pInfo->m_pName);
			if(InsertionTookPlace)
				return pData->m_pfnDelegate(pInfo, IsDir, Type, pData->m_pDelegateUser);
			return 0;
		}

		void ListDirectoryInfo(int Type, const char *pPath, FS_LISTDIR_CALLBACK_FILEINFO pfnCallback, void *pUser) override
		{
			char aBuffer[IO_MAX_PATH_LENGTH];
			if(Type == TYPE_ALL)
			{
				SListDirectoryInfoUniqueCallbackData Data;
				Data.m_pfnDelegate = pfnCallback;
				Data.m_pDelegateUser = pUser;
				// list all available directories
				for(int i = TYPE_SAVE; i < m_NumPaths; ++i)
					fs_listdir_fileinfo(GetPath(i, pPath, aBuffer, sizeof(aBuffer)), ListDirectoryInfoUniqueCallback, i, &Data);
			}
			else if(Type == TYPE_ABSOLUTE || (Type >= TYPE_SAVE && Type < m_NumPaths))
			{
				// list wanted directory
				fs_listdir_fileinfo(GetPath(Type, pPath, aBuffer, sizeof(aBuffer)), pfnCallback, Type, pUser);
			}
			else
			{
				dbg_assert_failed("Type invalid");
			}
		}

		struct SListDirectoryUniqueCallbackData
		{
			FS_LISTDIR_CALLBACK m_pfnDelegate;
			void *m_pDelegateUser;
			std::unordered_set<std::string> m_Seen;
		};

		static int ListDirectoryUniqueCallback(const char *pName, int IsDir, int Type, void *pUser)
		{
			SListDirectoryUniqueCallbackData *pData = static_cast<SListDirectoryUniqueCallbackData *>(pUser);
			auto [_, InsertionTookPlace] = pData->m_Seen.emplace(pName);
			if(InsertionTookPlace)
				return pData->m_pfnDelegate(pName, IsDir, Type, pData->m_pDelegateUser);
			return 0;
		}

		void ListDirectory(int Type, const char *pPath, FS_LISTDIR_CALLBACK pfnCallback, void *pUser) override
		{
			char aBuffer[IO_MAX_PATH_LENGTH];
			if(Type == TYPE_ALL)
			{
				SListDirectoryUniqueCallbackData Data;
				Data.m_pfnDelegate = pfnCallback;
				Data.m_pDelegateUser = pUser;
				// list all available directories
				for(int i = TYPE_SAVE; i < m_NumPaths; ++i)
					fs_listdir(GetPath(i, pPath, aBuffer, sizeof(aBuffer)), ListDirectoryUniqueCallback, i, &Data);
			}
			else if(Type == TYPE_ABSOLUTE || (Type >= TYPE_SAVE && Type < m_NumPaths))
			{
				// list wanted directory
				fs_listdir(GetPath(Type, pPath, aBuffer, sizeof(aBuffer)), pfnCallback, Type, pUser);
			}
			else
			{
				dbg_assert_failed("Type invalid");
			}
		}

		EFsListDirectoryResult ListDirectoryChecked(int Type, const char *pPath, FS_LISTDIR_CALLBACK pfnCallback, void *pUser) override
		{
			const auto ScanAt = [&](int Index, FS_LISTDIR_CALLBACK Callback, void *pCallbackUser) {
				char aBuffer[IO_MAX_PATH_LENGTH];
				if(!GetPathChecked(Index, pPath, aBuffer, sizeof(aBuffer)))
					return EFsListDirectoryResult::IO_FAILURE;
				return fs_listdir_checked(aBuffer, Callback, Index, pCallbackUser);
			};
			if(Type == TYPE_ALL)
			{
				SListDirectoryUniqueCallbackData Data;
				Data.m_pfnDelegate = pfnCallback;
				Data.m_pDelegateUser = pUser;
				auto Result = EFsListDirectoryResult::NOT_FOUND;
				for(int i = TYPE_SAVE; i < m_NumPaths; ++i)
				{
					const auto Current = ScanAt(i, ListDirectoryUniqueCallback, &Data);
					if(Current != EFsListDirectoryResult::SUCCESS && Current != EFsListDirectoryResult::NOT_FOUND)
						return Current;
					if(Current == EFsListDirectoryResult::SUCCESS)
						Result = Current;
				}
				return Result;
			}
			if(Type == TYPE_ABSOLUTE || (Type >= TYPE_SAVE && Type < m_NumPaths))
				return ScanAt(Type, pfnCallback, pUser);
			dbg_assert_failed("Type invalid");
			return EFsListDirectoryResult::IO_FAILURE;
		}

		const char *GetPath(int Type, const char *pDir, char *pBuffer, unsigned BufferSize) const
		{
			if(Type == TYPE_ABSOLUTE)
			{
				str_copy(pBuffer, pDir, BufferSize);
			}
			else
			{
				str_format(pBuffer, BufferSize, "%s%s%s", m_aaStoragePaths[Type], !m_aaStoragePaths[Type][0] ? "" : "/", pDir);
			}
			return pBuffer;
		}

		bool PathFits(int Type, size_t NameLength, size_t BufferSize) const
		{
			const size_t PrefixLength = Type == TYPE_ABSOLUTE ? 0 : std::strlen(m_aaStoragePaths[Type]);
			const size_t Separator = PrefixLength != 0 ? 1 : 0;
			return NameLength < BufferSize && PrefixLength + Separator < BufferSize - NameLength;
		}

		bool GetPathChecked(int Type, const char *pDir, char *pBuffer, unsigned BufferSize) const
		{
			if(!PathFits(Type, std::strlen(pDir), BufferSize))
				return false;
			GetPath(Type, pDir, pBuffer, BufferSize);
			return true;
		}

		void TranslateType(int &Type, const char *pPath) const
		{
			if(Type == TYPE_SAVE_OR_ABSOLUTE)
				Type = fs_is_relative_path(pPath) ? TYPE_SAVE : TYPE_ABSOLUTE;
			else if(Type == TYPE_ALL_OR_ABSOLUTE)
				Type = fs_is_relative_path(pPath) ? TYPE_ALL : TYPE_ABSOLUTE;
		}

		IOHANDLE OpenFile(const char *pFilename, int Flags, int Type, char *pBuffer = nullptr, int BufferSize = 0) override
		{
			TranslateType(Type, pFilename);

			dbg_assert((Flags & IOFLAG_WRITE) == 0 || Type == TYPE_SAVE || Type == TYPE_ABSOLUTE, "IOFLAG_WRITE only usable with TYPE_SAVE and TYPE_ABSOLUTE");

			char aBuffer[IO_MAX_PATH_LENGTH];
			if(!pBuffer)
			{
				pBuffer = aBuffer;
				BufferSize = sizeof(aBuffer);
			}
			if(BufferSize <= 0)
				return nullptr;
			pBuffer[0] = '\0';

			if(Type == TYPE_ABSOLUTE)
			{
				return GetPathChecked(Type, pFilename, pBuffer, BufferSize) ? io_open(pBuffer, Flags) : nullptr;
			}

			if(str_startswith(pFilename, "mapres/../skins/"))
			{
				pFilename = pFilename + str_length("mapres/../");
			}
			if(pFilename[0] == '/' || pFilename[0] == '\\' || str_find(pFilename, "../") != nullptr || str_find(pFilename, "..\\") != nullptr
#ifdef CONF_FAMILY_WINDOWS
				|| (pFilename[0] && pFilename[1] == ':')
#endif
			)
			{
				// don't escape base directory
				return nullptr;
			}
			else if(Type == TYPE_ALL)
			{
				// check all available directories
				for(int i = TYPE_SAVE; i < m_NumPaths; ++i)
				{
					if(!GetPathChecked(i, pFilename, pBuffer, BufferSize))
						continue;
					IOHANDLE Handle = io_open(pBuffer, Flags);
					if(Handle)
					{
						return Handle;
					}
				}
				return nullptr;
			}
			else if(Type >= TYPE_SAVE && Type < m_NumPaths)
			{
				// check wanted directory
				return GetPathChecked(Type, pFilename, pBuffer, BufferSize) ? io_open(pBuffer, Flags) : nullptr;
			}
			else
			{
				dbg_assert_failed("Type invalid");
			}
		}

		template<typename F>
		bool GenericExists(const char *pFilename, int Type, F &&CheckFunction) const
		{
			TranslateType(Type, pFilename);

			char aBuffer[IO_MAX_PATH_LENGTH];
			if(Type == TYPE_ALL)
			{
				// check all available directories
				for(int i = TYPE_SAVE; i < m_NumPaths; ++i)
				{
					if(GetPathChecked(i, pFilename, aBuffer, sizeof(aBuffer)) && CheckFunction(aBuffer))
						return true;
				}
				return false;
			}
			else if(Type == TYPE_ABSOLUTE || (Type >= TYPE_SAVE && Type < m_NumPaths))
			{
				// check wanted directory
				return GetPathChecked(Type, pFilename, aBuffer, sizeof(aBuffer)) && CheckFunction(aBuffer);
			}
			else
			{
				dbg_assert_failed("Type invalid");
			}
		}

		bool FileExists(const char *pFilename, int Type) override
		{
			return GenericExists(pFilename, Type, fs_is_file);
		}

		bool FolderExists(const char *pFilename, int Type) override
		{
			return GenericExists(pFilename, Type, fs_is_dir);
		}

		bool ReadFile(const char *pFilename, int Type, void **ppResult, unsigned *pResultLen) override
		{
			IOHANDLE File = OpenFile(pFilename, IOFLAG_READ, Type);
			if(!File)
			{
				*ppResult = nullptr;
				*pResultLen = 0;
				return false;
			}
			const bool ReadSuccess = io_read_all(File, ppResult, pResultLen);
			io_close(File);
			if(!ReadSuccess)
			{
				*ppResult = nullptr;
				*pResultLen = 0;
				return false;
			}
			return true;
		}

		EReadFileResult ReadFileChecked(const char *pFilename, int Type, void **ppResult, unsigned *pResultLen) override
		{
			return ReadFileCheckedInternal(pFilename, Type, ppResult, pResultLen, std::nullopt);
		}

		EReadFileResult ReadFileCheckedBounded(const char *pFilename, int Type, void **ppResult, unsigned *pResultLen, unsigned MaxBytes) override
		{
			return ReadFileCheckedInternal(pFilename, Type, ppResult, pResultLen, MaxBytes);
		}

		EReadFileResult ReadFileCheckedInternal(const char *pFilename, int Type, void **ppResult, unsigned *pResultLen, std::optional<unsigned> MaxBytes)
		{
			if(ppResult)
				*ppResult = nullptr;
			if(pResultLen)
				*pResultLen = 0;
			if(!ppResult || !pResultLen || !pFilename || pFilename[0] == '\0')
				return EReadFileResult::IO_FAILURE;
			// 拼路径时的字符串截断会修掉尾部残缺序列，非法名字会悄悄落到另一个文件名上；
			// 这里先按打开接口的同一判据拒绝，保持各平台一致的「无效路径」语义。
			if(!str_utf8_check(pFilename))
				return EReadFileResult::IO_FAILURE;
			TranslateType(Type, pFilename);
			if(Type != TYPE_ABSOLUTE)
			{
				if(str_startswith(pFilename, "mapres/../skins/"))
					pFilename += str_length("mapres/../");
				if(pFilename[0] == '/' || pFilename[0] == '\\' || str_find(pFilename, "../") || str_find(pFilename, "..\\")
#ifdef CONF_FAMILY_WINDOWS
					|| (pFilename[0] && pFilename[1] == ':')
#endif
				)
					return EReadFileResult::IO_FAILURE;
			}
			const auto ReadAt = [&](int Index) {
				char aPath[IO_MAX_PATH_LENGTH];
				if(!GetPathChecked(Index, pFilename, aPath, sizeof(aPath)))
					return EReadFileResult::IO_FAILURE;
				bool NotFound = false;
				errno = 0;
				std::unique_ptr<void, decltype(&io_close)> File(MaxBytes ? io_open_read_regular_checked(aPath, &NotFound) : io_open_read_checked(aPath, &NotFound), io_close);
				if(!File)
				{
					if(!NotFound && errno == ENOMEM)
						return EReadFileResult::RESOURCE_ERROR;
					return NotFound ? EReadFileResult::NOT_FOUND : EReadFileResult::IO_FAILURE;
				}
				std::unique_ptr<void, decltype(&free)> Data(nullptr, free);
				unsigned Size = 0;
				bool Read = false;
				if(MaxBytes)
				{
					const int64_t Expected = io_length(File.get());
					// 额外一字节用于探测增长；保持通用读取原有的1GiB上限。
					const unsigned Limit = std::min(*MaxBytes, 1024u * 1024 * 1024);
					if(Expected < 0 || Expected > Limit)
						return EReadFileResult::IO_FAILURE;
					Data.reset(malloc(static_cast<size_t>(Expected) + 1));
					if(!Data)
						return EReadFileResult::RESOURCE_ERROR;
					Size = static_cast<unsigned>(Expected);
					Read = io_read(File.get(), Data.get(), Size + 1) == Size && io_error(File.get()) == 0;
					static_cast<char *>(Data.get())[Size] = '\0';
				}
				else
				{
					void *pData = nullptr;
					Read = io_read_all(File.get(), &pData, &Size);
					Data.reset(pData);
				}
				const bool Closed = io_close(File.release()) == 0;
				if(!Read || !Closed)
					return EReadFileResult::IO_FAILURE;
				*ppResult = Data.release();
				*pResultLen = Size;
				return EReadFileResult::SUCCESS;
			};
			if(Type == TYPE_ALL)
			{
				// 只有缺失才继续搜索后根，实际失败不得被后根成功掩盖。
				for(int Index = TYPE_SAVE; Index < m_NumPaths; ++Index)
				{
					const auto Result = ReadAt(Index);
					if(Result != EReadFileResult::NOT_FOUND)
						return Result;
				}
				return EReadFileResult::NOT_FOUND;
			}
			if(Type == TYPE_ABSOLUTE || (Type >= TYPE_SAVE && Type < m_NumPaths))
				return ReadAt(Type);
			dbg_assert_failed("Type invalid");
			return EReadFileResult::IO_FAILURE;
		}

		char *ReadFileStr(const char *pFilename, int Type) override
		{
			IOHANDLE File = OpenFile(pFilename, IOFLAG_READ, Type);
			if(!File)
				return nullptr;
			char *pResult = io_read_all_str(File);
			io_close(File);
			return pResult;
		}

		bool RetrieveTimes(const char *pFilename, int Type, time_t *pCreated, time_t *pModified) override
		{
			dbg_assert(Type == TYPE_ABSOLUTE || (Type >= TYPE_SAVE && Type < m_NumPaths), "Type invalid");

			char aBuffer[IO_MAX_PATH_LENGTH];
			return GetPathChecked(Type, pFilename, aBuffer, sizeof(aBuffer)) && fs_file_time(aBuffer, pCreated, pModified) == 0;
		}

		bool CalculateHashes(const char *pFilename, int Type, SHA256_DIGEST *pSha256, unsigned *pCrc) override
		{
			dbg_assert(pSha256 != nullptr || pCrc != nullptr, "At least one output argument required");

			IOHANDLE File = OpenFile(pFilename, IOFLAG_READ, Type);
			if(!File)
				return false;

			SHA256_CTX Sha256Ctxt;
			if(pSha256 != nullptr)
				sha256_init(&Sha256Ctxt);
			unsigned Crc = 0;
			unsigned char aBuffer[64 * 1024];
			while(true)
			{
				unsigned Bytes = io_read(File, aBuffer, sizeof(aBuffer));
				if(Bytes == 0)
					break;
				if(pSha256 != nullptr)
					sha256_update(&Sha256Ctxt, aBuffer, Bytes);
				if(pCrc != nullptr)
					Crc = crc32(Crc, aBuffer, Bytes);
			}
			const bool Read = io_error(File) == 0;
			const bool Closed = io_close(File) == 0;
			if(!Read || !Closed)
				return false;

			if(pSha256 != nullptr)
				*pSha256 = sha256_finish(&Sha256Ctxt);
			if(pCrc != nullptr)
				*pCrc = Crc;
			return true;
		}

		struct SFindFileCallbackData
		{
			const CStorage *m_pStorage;
			const char *m_pFilename;
			const char *m_pPath;
			char *m_pBuffer;
			int m_BufferSize;
			std::set<std::string> *m_pEntries;
			const std::function<bool()> *m_pCancelled = nullptr;
			bool m_Stopped = false;

			bool Stop()
			{
				if(!m_Stopped && m_pCancelled)
					m_Stopped = (*m_pCancelled)();
				return m_Stopped;
			}
		};

		bool FindFileAt(int Type, SFindFileCallbackData &Data) const
		{
			if(Data.Stop())
				return true;
			char aPath[IO_MAX_PATH_LENGTH];
			// Windows 枚举会追加 /*，必须在进入原生枚举前预留空间。
			if(!GetPathChecked(Type, Data.m_pPath, aPath, sizeof(aPath) - 2))
				return false;
			fs_listdir(aPath, FindFileCallback, Type, &Data);
			return Data.m_Stopped || (Data.m_pBuffer != nullptr && Data.m_pBuffer[0] != '\0');
		}

		static int FindFileCallback(const char *pName, int IsDir, int Type, void *pUser)
		{
			auto &Data = *static_cast<SFindFileCallbackData *>(pUser);
			if(Data.Stop())
				return 1;
			if(IsDir ? pName[0] == '.' : str_comp(pName, Data.m_pFilename) != 0)
				return 0;

			char aPath[IO_MAX_PATH_LENGTH];
			const size_t Length = std::strlen(Data.m_pPath) + 1 + std::strlen(pName);
			if(!Data.m_pStorage->PathFits(Type, Length, sizeof(aPath)))
				return 0;
			str_format(aPath, sizeof(aPath), "%s/%s", Data.m_pPath, pName);
			if(IsDir)
			{
				// 递归期间共用取消状态。退回父目录后继续按原枚举顺序搜索。
				const char *pParent = Data.m_pPath;
				Data.m_pPath = aPath;
				const bool Stop = Data.m_pStorage->FindFileAt(Type, Data);
				Data.m_pPath = pParent;
				return Stop;
			}

			if(Data.m_pEntries != nullptr)
			{
				Data.m_pEntries->emplace(aPath);
				return 0;
			}
			if(Length >= static_cast<size_t>(Data.m_BufferSize))
				return 0;
			str_copy(Data.m_pBuffer, aPath, Data.m_BufferSize);
			return 1;
		}

		void FindFilesInternal(int Type, SFindFileCallbackData &Data) const
		{
			if(Type == TYPE_ALL)
			{
				for(int Index = TYPE_SAVE; Index < m_NumPaths; ++Index)
					if(FindFileAt(Index, Data))
						break;
			}
			else if(Type >= TYPE_SAVE && Type < m_NumPaths)
			{
				FindFileAt(Type, Data);
			}
			else
			{
				dbg_assert_failed("Type invalid");
			}
		}

		bool FindFile(const char *pFilename, const char *pPath, int Type, char *pBuffer, int BufferSize, const std::function<bool()> &Cancelled) override
		{
			dbg_assert(BufferSize >= 1, "BufferSize invalid");
			pBuffer[0] = '\0';
			SFindFileCallbackData Data{this, pFilename, pPath, pBuffer, BufferSize, nullptr, Cancelled ? &Cancelled : nullptr};
			FindFilesInternal(Type, Data);
			return pBuffer[0] != '\0';
		}

		size_t FindFiles(const char *pFilename, const char *pPath, int Type, std::set<std::string> *pEntries) override
		{
			SFindFileCallbackData Data{this, pFilename, pPath, nullptr, 0, pEntries};
			FindFilesInternal(Type, Data);
			return pEntries->size();
		}

		bool RemoveFile(const char *pFilename, int Type) override
		{
			dbg_assert(Type == TYPE_ABSOLUTE || (Type >= TYPE_SAVE && Type < m_NumPaths), "Type invalid");

			char aBuffer[IO_MAX_PATH_LENGTH];
			return GetPathChecked(Type, pFilename, aBuffer, sizeof(aBuffer)) && fs_remove(aBuffer) == 0;
		}

		bool RemoveFolder(const char *pFilename, int Type) override
		{
			dbg_assert(Type == TYPE_ABSOLUTE || (Type >= TYPE_SAVE && Type < m_NumPaths), "Type invalid");

			char aBuffer[IO_MAX_PATH_LENGTH];
			return GetPathChecked(Type, pFilename, aBuffer, sizeof(aBuffer)) && fs_removedir(aBuffer) == 0;
		}

		bool RemoveBinaryFile(const char *pFilename) override
		{
			char aBuffer[IO_MAX_PATH_LENGTH];
			GetBinaryPath(pFilename, aBuffer, sizeof(aBuffer));

			return fs_remove(aBuffer) == 0;
		}

		bool RenameFile(const char *pOldFilename, const char *pNewFilename, int Type, bool AllowDestinationRemoval = true) override
		{
			dbg_assert(Type == TYPE_ABSOLUTE || (Type >= TYPE_SAVE && Type < m_NumPaths), "Type invalid");

			char aOldBuffer[IO_MAX_PATH_LENGTH];
			char aNewBuffer[IO_MAX_PATH_LENGTH];
			if(!GetPathChecked(Type, pOldFilename, aOldBuffer, sizeof(aOldBuffer)) ||
				!GetPathChecked(Type, pNewFilename, aNewBuffer, sizeof(aNewBuffer)))
				return false;

			return fs_rename(aOldBuffer, aNewBuffer, AllowDestinationRemoval) == 0;
		}

		bool MoveFileNoReplace(const char *pOldFilename, const char *pNewFilename, int Type) override
		{
			dbg_assert(Type == TYPE_ABSOLUTE || (Type >= TYPE_SAVE && Type < m_NumPaths), "Type invalid");
			char aOldPath[IO_MAX_PATH_LENGTH];
			char aNewPath[IO_MAX_PATH_LENGTH];
			return GetPathChecked(Type, pOldFilename, aOldPath, sizeof(aOldPath)) &&
			       GetPathChecked(Type, pNewFilename, aNewPath, sizeof(aNewPath)) &&
			       fs_move_file_no_replace(aOldPath, aNewPath) == 0;
		}

		bool RenameBinaryFile(const char *pOldFilename, const char *pNewFilename) override
		{
			char aOldBuffer[IO_MAX_PATH_LENGTH];
			char aNewBuffer[IO_MAX_PATH_LENGTH];
			GetBinaryPath(pOldFilename, aOldBuffer, sizeof(aOldBuffer));
			GetBinaryPath(pNewFilename, aNewBuffer, sizeof(aNewBuffer));

			if(fs_makedir_rec_for(aNewBuffer) < 0)
			{
				log_error("storage", "failed to create folders for: %s", aNewBuffer);
				return false;
			}

			return fs_rename(aOldBuffer, aNewBuffer) == 0;
		}

		bool CreateFolder(const char *pFoldername, int Type) override
		{
			dbg_assert(Type == TYPE_ABSOLUTE || (Type >= TYPE_SAVE && Type < m_NumPaths), "Type invalid");

			char aBuffer[IO_MAX_PATH_LENGTH];
			return GetPathChecked(Type, pFoldername, aBuffer, sizeof(aBuffer)) && fs_makedir(aBuffer) == 0;
		}

		void GetCompletePath(int Type, const char *pDir, char *pBuffer, unsigned BufferSize) override
		{
			TranslateType(Type, pDir);
			dbg_assert(Type == TYPE_ABSOLUTE || (Type >= TYPE_SAVE && Type < m_NumPaths), "Type invalid");
			GetPath(Type, pDir, pBuffer, BufferSize);
		}

		const char *GetBinaryPath(const char *pFilename, char *pBuffer, unsigned BufferSize) override
		{
			str_format(pBuffer, BufferSize, "%s%s%s", m_aBinarydir, !m_aBinarydir[0] ? "" : "/", pFilename);
			return pBuffer;
		}

		const char *GetBinaryPathAbsolute(const char *pFilename, char *pBuffer, unsigned BufferSize) override
		{
			char aBinaryPath[IO_MAX_PATH_LENGTH];
			GetBinaryPath(pFilename, aBinaryPath, sizeof(aBinaryPath));
			if(fs_is_relative_path(aBinaryPath))
			{
				if(fs_getcwd(pBuffer, BufferSize))
				{
					str_append(pBuffer, "/", BufferSize);
					str_append(pBuffer, aBinaryPath, BufferSize);
				}
			}
			else
			{
				str_copy(pBuffer, aBinaryPath, BufferSize);
			}
			return pBuffer;
		}

		static IStorage *Create(EInitializationType InitializationType, int NumArgs, const char **ppArguments)
		{
			CStorage *pStorage = new CStorage();
			if(!pStorage->Init(InitializationType, NumArgs, ppArguments))
			{
				delete pStorage;
				return nullptr;
			}
			return pStorage;
		}
	};

} // namespace

void IStorage::StripPathAndExtension(const char *pFilename, char *pBuffer, int BufferSize)
{
	const char *pFilenameEnd = pFilename + str_length(pFilename);
	const char *pExtractedName = pFilename;
	const char *pEnd = pFilenameEnd;
	for(const char *pIter = pFilename; *pIter; pIter++)
	{
		if(*pIter == '/' || *pIter == '\\')
		{
			pExtractedName = pIter + 1;
			pEnd = pFilenameEnd;
		}
		else if(*pIter == '.')
		{
			pEnd = pIter;
		}
	}

	int Length = std::min(BufferSize, (int)(pEnd - pExtractedName + 1));
	str_copy(pBuffer, pExtractedName, Length);
}

const char *IStorage::FormatTmpPath(char *aBuf, unsigned BufSize, const char *pPath)
{
	str_format(aBuf, BufSize, "%s.%d.tmp", pPath, pid());
	return aBuf;
}

bool IStorage::ReplaceFileSafely(IStorage *pStorage, const char *pTempFilename, const char *pRealFilename, char *pBackupFilename, unsigned BackupFilenameSize) noexcept
{
	if(pBackupFilename != nullptr && BackupFilenameSize != 0)
		pBackupFilename[0] = '\0';
	if(pStorage == nullptr || pTempFilename == nullptr || pTempFilename[0] == '\0' || pRealFilename == nullptr || pRealFilename[0] == '\0' || pBackupFilename == nullptr || BackupFilenameSize == 0 || str_comp(pTempFilename, pRealFilename) == 0)
		return false;

	bool MayHaveBackup = false;
	const auto Restore = [&]() noexcept {
		if(!MayHaveBackup)
			return;
		try
		{
			if(!pStorage->FileExists(pRealFilename, IStorage::TYPE_SAVE) && pStorage->FileExists(pBackupFilename, IStorage::TYPE_SAVE))
				(void)pStorage->MoveFileNoReplace(pBackupFilename, pRealFilename, IStorage::TYPE_SAVE);
		}
		catch(...)
		{
			// 回滚也可能因资源/权限失败，保留备份以供恢复。
		}
	};

	try
	{
		const bool HadPreviousFile = pStorage->FileExists(pRealFilename, IStorage::TYPE_SAVE);
		if(HadPreviousFile)
		{
			constexpr char SUFFIX[] = ".backup";
			if(BackupFilenameSize < sizeof(SUFFIX) || std::strlen(pTempFilename) > BackupFilenameSize - sizeof(SUFFIX))
				return false;
			str_format(pBackupFilename, BackupFilenameSize, "%s%s", pTempFilename, SUFFIX);
			if(pStorage->FileExists(pBackupFilename, IStorage::TYPE_SAVE))
				return false;
			MayHaveBackup = true;
			if(!pStorage->MoveFileNoReplace(pRealFilename, pBackupFilename, IStorage::TYPE_SAVE))
				return false;
		}
		if(!pStorage->MoveFileNoReplace(pTempFilename, pRealFilename, IStorage::TYPE_SAVE))
		{
			Restore();
			return false;
		}
		// 提交已完成；后续清理或诊断异常不能触发回滚或改报失败。
		if(HadPreviousFile)
		{
			try
			{
				if(!pStorage->RemoveFile(pBackupFilename, IStorage::TYPE_SAVE))
					log_error("storage", "failed to delete replaced-file backup: %s", pBackupFilename);
			}
			catch(...)
			{
			}
		}
		return true;
	}
	catch(...)
	{
		Restore();
		return false;
	}
}
IStorage *CreateStorage(IStorage::EInitializationType InitializationType, int NumArgs, const char **ppArguments)
{
	return CStorage::Create(InitializationType, NumArgs, ppArguments);
}

std::unique_ptr<IStorage> CreateLocalStorage()
{
	std::unique_ptr<CStorage> pStorage = std::make_unique<CStorage>();
	if(!pStorage->FindCurrentDirectory() ||
		!pStorage->AddPath("$CURRENTDIR"))
	{
		return std::unique_ptr<IStorage>(nullptr);
	}
	return pStorage;
}

std::unique_ptr<IStorage> CreateTempStorage(const char *pDirectory, int NumArgs, const char **ppArguments)
{
	dbg_assert(NumArgs > 0, "Expected at least one argument");
	// 隔离存储采用调用者显式提供的程序位置，资源和脚本共享同一锚点。
	std::unique_ptr<CStorage> pStorage = std::make_unique<CStorage>(ppArguments[0]);
	pStorage->FindDataDirectory(ppArguments[0]);
	if(!pStorage->FindCurrentDirectory() ||
		!pStorage->AddPath(pDirectory) ||
		!pStorage->AddPath("$DATADIR") ||
		!pStorage->AddPath("$CURRENTDIR"))
	{
		return std::unique_ptr<IStorage>(nullptr);
	}
	return pStorage;
}
