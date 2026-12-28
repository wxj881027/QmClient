#include "ghost.h"

#include <base/bytes.h>
#include <base/log.h>
#include <base/system.h>

#include <engine/shared/config.h>
#include <engine/shared/protocol.h>
#include <engine/shared/qm_rank_ghost.h>
#include <engine/storage.h>

static const unsigned char gs_aHeaderMarker[8] = {'T', 'W', 'G', 'H', 'O', 'S', 'T', 0};
static const unsigned char gs_CurVersion = 6;

static const LOG_COLOR LOG_COLOR_GHOST{165, 153, 153};

static bool ResolveGhostPath(IStorage *pStorage, const char *pFilename, char *pBuffer, size_t BufferSize)
{
	if(pStorage == nullptr || pFilename == nullptr || pFilename[0] == '\0' || BufferSize == 0)
		return false;
	pStorage->GetCompletePath(IStorage::TYPE_SAVE_OR_ABSOLUTE, pFilename, pBuffer, static_cast<unsigned>(BufferSize));
	return pBuffer[0] != '\0';
}

static bool GhostPathFits(IStorage *pStorage, const char *pFilename)
{
	// 存储前缀也占固定缓冲；截断可能使临时路径与正式路径重合。
	char aRoot[IO_MAX_PATH_LENGTH];
	pStorage->GetCompletePath(IStorage::TYPE_SAVE, "", aRoot, sizeof(aRoot));
	const size_t Prefix = fs_is_relative_path(pFilename) ? static_cast<size_t>(str_length(aRoot)) : 0;
	return Prefix + static_cast<size_t>(str_length(pFilename)) < IO_MAX_PATH_LENGTH;
}

int CGhostHeader::GetTicks() const
{
	return bytes_be_to_uint(m_aNumTicks);
}

int CGhostHeader::GetTime() const
{
	return bytes_be_to_uint(m_aTime);
}

CGhostInfo CGhostHeader::ToGhostInfo() const
{
	CGhostInfo Result;
	str_copy(Result.m_aOwner, m_aOwner);
	str_copy(Result.m_aMap, m_aMap);
	Result.m_NumTicks = GetTicks();
	Result.m_Time = GetTime();
	return Result;
}

IOHANDLE CGhostRecorder::CFileOperations::Open(IStorage *pStorage, const char *pFilename) noexcept
{
	try
	{
		if(!GhostPathFits(pStorage, pFilename))
			return nullptr;
		return pStorage->OpenFile(pFilename, IOFLAG_WRITE | IOFLAG_EXCLUSIVE, IStorage::TYPE_SAVE_OR_ABSOLUTE);
	}
	catch(...)
	{
		return nullptr;
	}
}

bool CGhostRecorder::CFileOperations::Rename(IStorage *pStorage, const char *pSource, const char *pDestination) noexcept
{
	try
	{
		if(!GhostPathFits(pStorage, pSource) || !GhostPathFits(pStorage, pDestination))
			return false;
		const int Type = fs_is_relative_path(pSource) ? IStorage::TYPE_SAVE : IStorage::TYPE_ABSOLUTE;
		return pStorage->RenameFile(pSource, pDestination, Type, false);
	}
	catch(...)
	{
		return false;
	}
}

bool CGhostRecorder::CFileOperations::Remove(IStorage *pStorage, const char *pFilename) noexcept
{
	try
	{
		if(!GhostPathFits(pStorage, pFilename))
			return false;
		const int Type = fs_is_relative_path(pFilename) ? IStorage::TYPE_SAVE : IStorage::TYPE_ABSOLUTE;
		return pStorage->RemoveFile(pFilename, Type);
	}
	catch(...)
	{
		return false;
	}
}

CGhostRecorder::CGhostRecorder(CFileOperations *pOperations) :
	m_File(nullptr), m_pStorage(nullptr), m_pOperations(pOperations ? pOperations : &m_DefaultOperations)
{
	m_aFilename[0] = '\0';
	m_aTemporary[0] = '\0';
	ResetBuffer();
}

CGhostRecorder::~CGhostRecorder()
{
	// 常规退出由Stop收尾；析构只关闭句柄，不依赖存储接口仍然存活。
	if(m_File)
		m_pOperations->Close(m_File);
}

void CGhostRecorder::Init()
{
	m_pStorage = Kernel()->RequestInterface<IStorage>();
}

void CGhostRecorder::Log(const char *pMessage, const char *pFilename) const noexcept
{
	try
	{
		log_info_color(LOG_COLOR_GHOST, "ghost_recorder", "%s '%s'", pMessage, pFilename ? pFilename : m_aFilename);
	}
	catch(...)
	{
	}
}

void CGhostRecorder::Fail(const char *pMessage) noexcept
{
	m_WriteError = true;
	ResetBuffer();
	Log(pMessage);
}

bool CGhostRecorder::Write(const void *pData, unsigned Size)
{
	if(!m_File || m_WriteError)
		return false;
	if(m_pOperations->Write(m_File, pData, Size) != Size || m_pOperations->Error(m_File) != 0)
	{
		Fail("Failed to write recording to");
		return false;
	}
	return true;
}

int CGhostRecorder::Start(const char *pFilename, const char *pMap, const SHA256_DIGEST &MapSha256, const char *pName)
{
	if(m_File || !m_pStorage || !pFilename || !pFilename[0] || str_length(pFilename) >= static_cast<int>(sizeof(m_aTemporary)) - 4)
		return -1;
	m_WriteError = false;
	ResetBuffer();
	str_copy(m_aFilename, pFilename);
	str_format(m_aTemporary, sizeof(m_aTemporary), "%s.tmp", pFilename);
	m_File = m_pOperations->Open(m_pStorage, m_aTemporary);
	// 其他实例或上次退出可能留下同名暂存文件，只接管本次独占创建的路径。
	for(int Attempt = 1; !m_File && Attempt < 64; ++Attempt)
	{
		try
		{
			if(!m_pStorage->FileExists(m_aTemporary, IStorage::TYPE_SAVE_OR_ABSOLUTE))
				break;
		}
		catch(...)
		{
			break;
		}
		char aSuffix[16];
		str_format(aSuffix, sizeof(aSuffix), ".%d.tmp", Attempt);
		if(str_length(m_aFilename) + str_length(aSuffix) >= static_cast<int>(sizeof(m_aTemporary)))
			break;
		str_format(m_aTemporary, sizeof(m_aTemporary), "%s%s", m_aFilename, aSuffix);
		m_File = m_pOperations->Open(m_pStorage, m_aTemporary);
	}
	if(!m_File)
	{
		m_WriteError = true;
		Log("Unable to open recording for");
		m_aTemporary[0] = '\0';
		return -1;
	}

	CGhostHeader Header{};
	mem_copy(Header.m_aMarker, gs_aHeaderMarker, sizeof(Header.m_aMarker));
	Header.m_Version = gs_CurVersion;
	str_copy(Header.m_aOwner, pName);
	str_copy(Header.m_aMap, pMap);
	Header.m_MapSha256 = MapSha256;
	if(!Write(&Header, sizeof(Header)))
	{
		Stop(0, -1);
		return -1;
	}
	Log("Recording to");
	return 0;
}

void CGhostRecorder::ResetBuffer()
{
	m_BufferUsed = 0;
	m_BufferNumItems = 0;
	m_BufferType = -1;
	m_BufferItemSize = 0;
}

bool CGhostRecorder::WriteData(int Type, const void *pData, size_t Size)
{
	if(!m_File || m_WriteError || pData == nullptr)
		return false;
	if(Type < 0 || Type > (int)std::numeric_limits<unsigned char>::max() || Size == 0 || Size > MAX_ITEM_SIZE || Size % sizeof(uint32_t) != 0)
		return false;
	if(m_BufferNumItems != 0 && (m_BufferType != Type || m_BufferItemSize != Size))
	{
		if(!FlushChunk())
			return false;
	}
	if(m_BufferUsed + Size > sizeof(m_aBuffer) || m_BufferNumItems >= NUM_ITEMS_PER_CHUNK)
	{
		if(!FlushChunk())
			return false;
	}
	mem_copy(m_aBuffer + m_BufferUsed, pData, Size);
	m_BufferUsed += Size;
	m_BufferType = Type;
	m_BufferItemSize = Size;
	++m_BufferNumItems;
	return m_BufferNumItems < NUM_ITEMS_PER_CHUNK || FlushChunk();
}

bool CGhostRecorder::FlushChunk()
{
	if(!m_File)
		return false;
	if(m_WriteError)
		return false;
	if(m_BufferNumItems == 0)
		return true;
	uint8_t *pData = nullptr;
	size_t DataSize = 0;
	char aError[256];
	if(!qm_rank_ghost_encode_chunk(m_BufferType, m_aBuffer, m_BufferNumItems, m_BufferItemSize, &pData, &DataSize, aError, sizeof(aError)) || pData == nullptr)
	{
		Fail("Failed to encode recording for");
		return false;
	}
	// 保持原来的两次写入语义（4 字节块头 + 压缩 payload），
	// 便于文件操作故障用例和部分写入检测。
	const bool HeaderWritten = DataSize >= 4 && Write(pData, 4);
	const bool PayloadWritten = HeaderWritten && Write(pData + 4, static_cast<unsigned>(DataSize - 4));
	qm_rank_ghost_free_bytes(pData, DataSize);
	if(!PayloadWritten)
		return false;
	ResetBuffer();
	return true;
}

bool CGhostRecorder::Stop(int Ticks, int Time, const char *pFilename)
{
	if(!m_File)
		return false;
	const char *pDestination = pFilename ? pFilename : m_aFilename;
	const bool Keep = Ticks > 0 && Time > 0;
	if(Keep && !m_WriteError)
	{
		if(!pDestination[0] || str_length(pDestination) >= IO_MAX_PATH_LENGTH)
			Fail("Invalid recording destination for");
		else if(FlushChunk())
		{
			if(m_pOperations->Seek(m_File, offsetof(CGhostHeader, m_aNumTicks), IOSEEK_START) != 0)
				Fail("Failed to seek recording header for");
			else
			{
				unsigned char aNumTicks[sizeof(int32_t)], aTime[sizeof(int32_t)];
				uint_to_bytes_be(aNumTicks, Ticks);
				uint_to_bytes_be(aTime, Time);
				if(Write(aNumTicks, sizeof(aNumTicks)))
					Write(aTime, sizeof(aTime));
			}
		}
	}
	if(m_pOperations->Error(m_File) != 0)
		m_WriteError = true;
	IOHANDLE File = m_File;
	m_File = nullptr;
	if(m_pOperations->Close(File) != 0)
		Fail("Failed to close recording for");
	bool Saved = Keep && !m_WriteError;
	if(Saved && !m_pOperations->Rename(m_pStorage, m_aTemporary, pDestination))
	{
		Fail("Failed to publish recording for");
		Saved = false;
	}
	if(!Saved)
		m_pOperations->Remove(m_pStorage, m_aTemporary);
	Log(Saved ? "Saved recording to" : "Recording was not saved to", pDestination);
	m_aFilename[0] = '\0';
	m_aTemporary[0] = '\0';
	ResetBuffer();
	return Saved;
}

CGhostLoader::CGhostLoader()
{
	m_aFilename[0] = '\0';
	m_pStorage = nullptr;
	memset(&m_Info, 0, sizeof(m_Info));
}

CGhostLoader::~CGhostLoader()
{
	Close();
}

void CGhostLoader::Init(IStorage *pStorage)
{
	m_pStorage = pStorage ? pStorage : Kernel()->RequestInterface<IStorage>();
}

bool CGhostLoader::Load(const char *pFilename, const char *pMap, const SHA256_DIGEST &MapSha256, unsigned MapCrc)
{
	Close();
	char aAbsolutePath[IO_MAX_PATH_LENGTH];
	if(!ResolveGhostPath(m_pStorage, pFilename, aAbsolutePath, sizeof(aAbsolutePath)))
		return false;
	char aError[256];
	QmRankGhostFileInfo Info{};
	m_pRustFile = qm_rank_ghost_file_open(aAbsolutePath, pMap, MapSha256.data, MapCrc, g_Config.m_ClRaceGhostStrictMap != 0, &Info, aError, sizeof(aError));
	if(m_pRustFile == nullptr)
	{
		log_error_color(LOG_COLOR_GHOST, "ghost_loader", "Failed to read ghost file '%s': %s", pFilename, aError);
		return false;
	}
	m_RustItemIndex = 0;
	m_RustPending = false;
	str_copy(m_aFilename, pFilename);
	str_copy(m_Info.m_aOwner, Info.m_aOwner);
	str_copy(m_Info.m_aMap, Info.m_aMap);
	m_Info.m_NumTicks = Info.m_NumTicks;
	m_Info.m_Time = Info.m_Time;
	return true;
}

bool CGhostLoader::ReadNextType(int *pType)
{
	if(pType == nullptr || m_pRustFile == nullptr)
		return false;
	if(m_RustPending)
	{
		// 上一个类型没有被 ReadData 消费（例如未知类型）：跳过该项继续。
		m_RustPending = false;
		++m_RustItemIndex;
	}
	uint32_t Type = 0;
	if(!qm_rank_ghost_file_item_type(m_pRustFile, m_RustItemIndex, &Type))
		return false;
	*pType = static_cast<int>(Type);
	m_RustPending = true;
	return true;
}

bool CGhostLoader::ReadData(int Type, void *pData, size_t Size)
{
	if(m_pRustFile == nullptr || pData == nullptr || Type < 0 || Type > 0xff || Size == 0 || Size > MAX_ITEM_SIZE || Size % sizeof(uint32_t) != 0)
		return false;
	if(!m_RustPending)
		return false;
	const uint8_t *pItemData = nullptr;
	size_t ItemSize = 0;
	uint32_t ItemType = 0;
	if(!qm_rank_ghost_file_item(m_pRustFile, m_RustItemIndex, &pItemData, &ItemSize, &ItemType))
		return false;
	if(static_cast<int>(ItemType) != Type || ItemSize != Size)
	{
		log_error_color(LOG_COLOR_GHOST, "ghost_loader", "Failed to read ghost file '%s': item type/size mismatch (type='%d', got='%" PRIzu "', wanted='%" PRIzu "')", m_aFilename, Type, ItemSize, Size);
		return false;
	}
	mem_copy(pData, pItemData, Size);
	m_RustPending = false;
	++m_RustItemIndex;
	return true;
}

void CGhostLoader::Close()
{
	if(m_pRustFile != nullptr)
	{
		qm_rank_ghost_file_free(m_pRustFile);
		m_pRustFile = nullptr;
	}
	m_RustItemIndex = 0;
	m_RustPending = false;
	m_aFilename[0] = '\0';
}

bool CGhostLoader::GetGhostInfo(const char *pFilename, CGhostInfo *pGhostInfo, const char *pMap, const SHA256_DIGEST &MapSha256, unsigned MapCrc)
{
	if(pGhostInfo == nullptr)
		return false;
	char aAbsolutePath[IO_MAX_PATH_LENGTH];
	if(!ResolveGhostPath(m_pStorage, pFilename, aAbsolutePath, sizeof(aAbsolutePath)))
		return false;
	QmRankGhostFileInfo Info{};
	char aError[256];
	if(!qm_rank_ghost_read_info(aAbsolutePath, pMap, MapSha256.data, MapCrc, g_Config.m_ClRaceGhostStrictMap != 0, &Info, aError, sizeof(aError)))
		return false;
	str_copy(pGhostInfo->m_aOwner, Info.m_aOwner);
	str_copy(pGhostInfo->m_aMap, Info.m_aMap);
	pGhostInfo->m_NumTicks = Info.m_NumTicks;
	pGhostInfo->m_Time = Info.m_Time;
	return true;
}
