#ifndef ENGINE_CLIENT_MAP_DOWNLOAD_FILE_H
#define ENGINE_CLIENT_MAP_DOWNLOAD_FILE_H

#include <base/system.h>

#include <engine/storage.h>

#include <cinttypes>
#include <utility>

namespace map_download
{
	enum class ESaveError
	{
		NONE,
		JOB,
		DIRECTORY,
		OPEN,
		WRITE,
		CLOSE,
		PUBLISH,
	};
}

class CMapDownloadFileOperations
{
public:
	virtual ~CMapDownloadFileOperations() = default;
	virtual IOHANDLE Open(IStorage &Storage, const char *pFilename, int Flags) { return Storage.OpenFile(pFilename, Flags, IStorage::TYPE_SAVE); }
	virtual unsigned Write(IOHANDLE File, const void *pData, unsigned Size) { return io_write(File, pData, Size); }
	virtual int Error(IOHANDLE File) { return io_error(File); }
	// 即使返回失败，关闭操作也已消费句柄；注入的操作须遵循相同合同。
	virtual int Close(IOHANDLE File) noexcept { return io_close(File); }
};

class CMapDownloadFile
{
	CMapDownloadFileOperations m_DefaultOperations;
	CMapDownloadFileOperations *const m_pOperations;
	IOHANDLE m_File = nullptr;
	map_download::ESaveError m_Error = map_download::ESaveError::NONE;

public:
	// 注入的文件操作只借用，必须比本对象存活更久。
	explicit CMapDownloadFile(CMapDownloadFileOperations *pOperations = nullptr) :
		m_pOperations(pOperations ? pOperations : &m_DefaultOperations) {}
	CMapDownloadFile(const CMapDownloadFile &) = delete;
	CMapDownloadFile &operator=(const CMapDownloadFile &) = delete;
	~CMapDownloadFile() { Close(); }
	explicit operator bool() const { return m_File != nullptr; }
	map_download::ESaveError Error() const { return m_Error; }

	bool Open(IStorage &Storage, const char *pFilename, int Flags = IOFLAG_WRITE)
	{
		if(m_File)
			return false;
		m_Error = map_download::ESaveError::OPEN;
		try
		{
			m_File = m_pOperations->Open(Storage, pFilename, Flags);
			if(m_File)
				m_Error = map_download::ESaveError::NONE;
			return m_File != nullptr;
		}
		catch(...)
		{
			return false;
		}
	}

	bool OpenTemporary(IStorage &Storage, uint64_t Serial, char (&aPath)[IO_MAX_PATH_LENGTH])
	{
		if(m_File)
			return false;
		aPath[0] = '\0';
		constexpr int MAX_CANDIDATES = 8;
		bool RetriedOpen = false;
		for(int Attempt = 0; Attempt < MAX_CANDIDATES; ++Attempt)
		{
			// 下载期间缓存目录可能被清理。只重建保存目录，保留同名普通文件。
			if(!Storage.FolderExists("downloadedmaps", IStorage::TYPE_SAVE) && !Storage.CreateFolder("downloadedmaps", IStorage::TYPE_SAVE))
			{
				m_Error = map_download::ESaveError::DIRECTORY;
				return false;
			}

			// 临时名不拼接地图名和哈希。进程号复用时跳过旧文件，绝不截断它。
			str_format(aPath, sizeof(aPath), "downloadedmaps/udp-%d-%" PRIu64 "-%d.tmp", pid(), Serial, Attempt);
			if(Open(Storage, aPath, IOFLAG_WRITE | IOFLAG_EXCLUSIVE))
				return true;
			if(Storage.FileExists(aPath, IStorage::TYPE_SAVE) || Storage.FolderExists(aPath, IStorage::TYPE_SAVE))
				continue;

			// 没有同名文件时也允许一次瞬时创建失败，换名重试后仍失败就报告。
			if(RetriedOpen)
				break;
			RetriedOpen = true;
		}
		return false;
	}

	bool Write(const void *pData, unsigned Size)
	{
		if(!m_File || m_Error != map_download::ESaveError::NONE)
			return false;
		if(!pData || Size == 0)
		{
			m_Error = map_download::ESaveError::WRITE;
			return false;
		}
		try
		{
			if(m_pOperations->Write(m_File, pData, Size) != Size || m_pOperations->Error(m_File) != 0)
				m_Error = map_download::ESaveError::WRITE;
			return m_Error == map_download::ESaveError::NONE;
		}
		catch(...)
		{
			m_Error = map_download::ESaveError::WRITE;
			return false;
		}
	}

	bool Close() noexcept
	{
		IOHANDLE File = std::exchange(m_File, nullptr);
		if(!File)
			return true;
		try
		{
			if(m_pOperations->Error(File) != 0)
				m_Error = map_download::ESaveError::WRITE;
		}
		catch(...)
		{
			m_Error = map_download::ESaveError::WRITE;
		}
		if(m_pOperations->Close(File) != 0 && m_Error == map_download::ESaveError::NONE)
			m_Error = map_download::ESaveError::CLOSE;
		return m_Error == map_download::ESaveError::NONE;
	}
};

namespace map_download
{
	inline int ProgressTotalSize(bool HttpDownloadActive, bool ServerDownloadActive, int StoredTotalSize, int HttpTotalSize)
	{
		if(HttpDownloadActive)
			return HttpTotalSize;
		return ServerDownloadActive ? StoredTotalSize : -1;
	}

	inline bool CanAppend(int Amount, int Size, int Total)
	{
		return Amount >= 0 && Total >= Amount && Size > 0 && Size <= Total - Amount;
	}

	inline bool Publish(IStorage &Storage, const char *pCandidate, const char *pTarget)
	{
		try
		{
			return Storage.RenameFile(pCandidate, pTarget, IStorage::TYPE_SAVE, false);
		}
		catch(...)
		{
			return false;
		}
	}
}

#endif
