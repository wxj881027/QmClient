/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef ENGINE_STORAGE_H
#define ENGINE_STORAGE_H

#include "kernel.h"

#include <base/fs.h>
#include <base/hash.h>
#include <base/types.h>

#include <functional>
#include <memory>
#include <set>
#include <string>

enum
{
	MAX_PATHS = 16
};

class IStorage : public IInterface
{
	MACRO_INTERFACE("storage")
public:
	enum
	{
		TYPE_SAVE = 0,
		TYPE_ALL = -1,
		TYPE_ABSOLUTE = -2,
		/**
		 * Translates to TYPE_SAVE if a path is relative
		 * and to TYPE_ABSOLUTE if a path is absolute.
		 * Only usable with OpenFile, ReadFile, ReadFileStr, ReadFileChecked,
		 * GetCompletePath, FileExists and FolderExists.
		 */
		TYPE_SAVE_OR_ABSOLUTE = -3,
		/**
		 * Translates to TYPE_ALL if a path is relative
		 * and to TYPE_ABSOLUTE if a path is absolute.
		 * Only usable with OpenFile, ReadFile, ReadFileStr, ReadFileChecked,
		 * GetCompletePath, FileExists and FolderExists.
		 */
		TYPE_ALL_OR_ABSOLUTE = -4,
	};

	enum class EReadFileResult
	{
		SUCCESS,
		NOT_FOUND,
		RESOURCE_ERROR,
		IO_FAILURE,
		UNSUPPORTED,
	};

	enum class EInitializationType
	{
		BASIC,
		SERVER,
		CLIENT,
		CLIENT_PORTABLE,
		CLIENT_TEST,
	};

	virtual int NumPaths() const = 0;
	// 只读随包资源路径，不经过用户目录的覆盖搜索；失败时清空输出。
	virtual bool GetDataPath(const char *pFilename, char *pBuffer, unsigned BufferSize) const = 0;
	// 相对于当前程序所在目录的只读路径，不使用工作目录或编译期二进制目录。
	virtual bool GetExecutablePath(const char *pFilename, char *pBuffer, unsigned BufferSize) const = 0;

	virtual void ListDirectory(int Type, const char *pPath, FS_LISTDIR_CALLBACK pfnCallback, void *pUser) = 0;
	// 旧后端不能默认为完整扫描成功，接入后显式返回枚举结果。
	virtual EFsListDirectoryResult ListDirectoryChecked(int, const char *, FS_LISTDIR_CALLBACK, void *) { return EFsListDirectoryResult::UNSUPPORTED; }
	virtual void ListDirectoryInfo(int Type, const char *pPath, FS_LISTDIR_CALLBACK_FILEINFO pfnCallback, void *pUser) = 0;
	virtual IOHANDLE OpenFile(const char *pFilename, int Flags, int Type, char *pBuffer = nullptr, int BufferSize = 0) = 0;
	virtual bool FileExists(const char *pFilename, int Type) = 0;
	virtual bool FolderExists(const char *pFilename, int Type) = 0;
	virtual bool ReadFile(const char *pFilename, int Type, void **ppResult, unsigned *pResultLen) = 0;
	// 成功返回malloc缓冲（包含额外终止零），其他结果清空输出；旧后端不冒充成功。
	virtual EReadFileResult ReadFileChecked(const char *, int, void **ppResult, unsigned *pResultLen)
	{
		*ppResult = nullptr;
		*pResultLen = 0;
		return EReadFileResult::UNSUPPORTED;
	}
	// 只读打开后确认的普通文件，分配前限长；读出长度不符时失败，不降级成无限读取。
	virtual EReadFileResult ReadFileCheckedBounded(const char *, int, void **ppResult, unsigned *pResultLen, unsigned)
	{
		if(ppResult)
			*ppResult = nullptr;
		if(pResultLen)
			*pResultLen = 0;
		return EReadFileResult::UNSUPPORTED;
	}
	virtual char *ReadFileStr(const char *pFilename, int Type) = 0;
	virtual bool RetrieveTimes(const char *pFilename, int Type, time_t *pCreated, time_t *pModified) = 0;
	virtual bool CalculateHashes(const char *pFilename, int Type, SHA256_DIGEST *pSha256, unsigned *pCrc = nullptr) = 0;
	// 同步搜索。取消会退出整个目录树并清空输出，不会改查下一个存储位置。
	virtual bool FindFile(const char *pFilename, const char *pPath, int Type, char *pBuffer, int BufferSize, const std::function<bool()> &Cancelled = {}) = 0;
	virtual size_t FindFiles(const char *pFilename, const char *pPath, int Type, std::set<std::string> *pEntries) = 0;
	virtual bool RemoveFile(const char *pFilename, int Type) = 0;
	virtual bool RemoveFolder(const char *pFilename, int Type) = 0;
	// 保存用户配置时禁用目标删除重试；失败后保留原目标文件。
	virtual bool RenameFile(const char *pOldFilename, const char *pNewFilename, int Type, bool AllowDestinationRemoval = true) = 0;
	virtual bool MoveFileNoReplace(const char *pOldFilename, const char *pNewFilename, int Type) { return false; }
	virtual bool CreateFolder(const char *pFoldername, int Type) = 0;
	virtual void GetCompletePath(int Type, const char *pDir, char *pBuffer, unsigned BufferSize) = 0;

	virtual bool RemoveBinaryFile(const char *pFilename) = 0;
	virtual bool RenameBinaryFile(const char *pOldFilename, const char *pNewFilename) = 0;
	virtual const char *GetBinaryPath(const char *pFilename, char *pBuffer, unsigned BufferSize) = 0;
	virtual const char *GetBinaryPathAbsolute(const char *pFilename, char *pBuffer, unsigned BufferSize) = 0;

	static void StripPathAndExtension(const char *pFilename, char *pBuffer, int BufferSize);
	static const char *FormatTmpPath(char *aBuf, unsigned BufSize, const char *pPath);

	// 同目录备份替换；异常按失败返回并尽力恢复缺失目标，恢复失败时保留备份路径。
	// 发布成功后的备份清理失败不改变成功；输出缓冲须与输入路径分离。
	static bool ReplaceFileSafely(IStorage *pStorage, const char *pTempFilename, const char *pRealFilename, char *pBackupFilename, unsigned BackupFilenameSize) noexcept;
};

extern IStorage *CreateStorage(IStorage::EInitializationType InitializationType, int NumArgs, const char **ppArguments);
extern std::unique_ptr<IStorage> CreateLocalStorage();
extern std::unique_ptr<IStorage> CreateTempStorage(const char *pDirectory, int NumArgs, const char **ppArguments);
extern bool StoragePathFromExecutable(const char *pExecutablePath, const char *pRelativePath, char *pBuffer, unsigned BufferSize);

#endif
