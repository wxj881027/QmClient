#include "serverbrowser_ping_cache.h"

#include <base/log.h>
#include <base/system.h>

#include <engine/console.h>
#include <engine/shared/config.h>
#include <engine/sqlite.h>

#include <sqlite3.h>

#include <chrono>
#include <condition_variable>
#include <exception>
#include <limits>
#include <map>
#include <mutex>
#include <new>
#include <thread>
#include <unordered_map>

namespace
{
	constexpr char LOAD_PINGS[] = "SELECT ip_address, ping, strftime('%s', utc_timestamp) FROM server_pings";
	constexpr char STORE_PING[] =
		"INSERT INTO server_pings (ip_address, ping, utc_timestamp) VALUES (?, ?, datetime(?, 'unixepoch')) "
		"ON CONFLICT(ip_address) DO UPDATE SET ping=excluded.ping, utc_timestamp=excluded.utc_timestamp "
		"WHERE strftime('%s', server_pings.utc_timestamp) IS NULL OR CAST(strftime('%s', server_pings.utc_timestamp) AS INTEGER) <= ?3";

	class CStatementReset
	{
		sqlite3_stmt *m_pStatement;

	public:
		explicit CStatementReset(sqlite3_stmt *pStatement) :
			m_pStatement(pStatement)
		{
			// reset 的返回码属于上次执行，不能因此跳过本次重试。
			if(m_pStatement)
				sqlite3_reset(m_pStatement);
		}
		CStatementReset(const CStatementReset &) = delete;
		CStatementReset &operator=(const CStatementReset &) = delete;
		~CStatementReset()
		{
			if(m_pStatement)
			{
				sqlite3_reset(m_pStatement);
				sqlite3_clear_bindings(m_pStatement);
			}
		}
	};

	class CServerBrowserPingCache : public IServerBrowserPingCache
	{
	public:
		class CEntry
		{
		public:
			int m_Ping;
			// 缓存写入时间（UTC 秒），0 表示时间未知。用于丢弃过期的历史测量。
			int64_t m_UtcTimestamp;
			// 0 来自磁盘，最大值表示只保留在内存中。其余序号在所属批次提交后生效。
			uint64_t m_WriteRevision;
		};

		CServerBrowserPingCache(IConsole *pConsole, IStorage *pStorage);
		~CServerBrowserPingCache() override;

		void Load() override;

		int NumEntries() const override;
		void CachePing(const NETADDR &Addr, int Ping) override;
		int GetPing(const NETADDR *pAddrs, int NumAddrs) const override;

	private:
		IConsole *m_pConsole;

		CSqlite m_pDisk;
		CSqliteStmt m_pLoadStmt;
		using TEntries = std::unordered_map<NETADDR, CEntry>;
		TEntries m_Entries;
		std::mutex m_WriteLock;
		std::condition_variable m_WriteReady;
		// 失败批次需要和新测量合并。按键转移树节点，重试期间无需重新分配或持有生产者锁。
		using TWrites = std::map<NETADDR, CEntry>;
		TWrites m_PendingWrites;
		// 下面两份仅写线程使用，随对象一起构造，避免在后台循环中为容器本身分配。
		TWrites m_Batch;
		TWrites m_Retry;
		uint64_t m_WriteRevision = 0;
		uint64_t m_CommittedRevision = 0;
		bool m_StopWriter = false;
		std::thread m_Writer;

		void WriteLoop(IStorage *pStorage);
		static bool WriteBatch(sqlite3 *pSqlite, CSqliteStmt &pStore, const TWrites &Batch);
	};

	CServerBrowserPingCache::CServerBrowserPingCache(IConsole *pConsole, IStorage *pStorage) :
		m_pConsole(pConsole)
	{
		m_pDisk = SqliteOpen(pStorage, "ddnet-cache.sqlite3");
		if(!m_pDisk)
		{
			pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "serverbrowse_ping_cache", "failed to open ddnet-cache.sqlite3");
			return;
		}
		sqlite3 *pSqlite = m_pDisk.get();
		static const char TABLE[] = "CREATE TABLE IF NOT EXISTS server_pings (ip_address TEXT PRIMARY KEY NOT NULL, ping INTEGER NOT NULL, utc_timestamp TEXT NOT NULL)";
		if(SQLITE_HANDLE_ERROR(sqlite3_exec(pSqlite, TABLE, nullptr, nullptr, nullptr)))
		{
			m_pDisk = nullptr;
			pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "serverbrowse_ping_cache", "failed to create server_pings table");
			return;
		}
		m_pLoadStmt = SqlitePrepare(pSqlite, LOAD_PINGS);
		try
		{
			m_Writer = std::thread(&CServerBrowserPingCache::WriteLoop, this, pStorage);
		}
		catch(const std::exception &)
		{
			log_error("serverbrowse_ping_cache", "could not start background ping cache writer");
		}
	}

	CServerBrowserPingCache::~CServerBrowserPingCache()
	{
		{
			const std::lock_guard Lock(m_WriteLock);
			m_StopWriter = true;
		}
		m_WriteReady.notify_one();
		if(m_Writer.joinable())
			m_Writer.join();
	}

	bool CServerBrowserPingCache::WriteBatch(sqlite3 *pSqlite, CSqliteStmt &pStore, const TWrites &Batch)
	{
		if(!pStore)
			pStore = SqlitePrepare(pSqlite, STORE_PING);
		if(!pStore || SQLITE_HANDLE_ERROR(sqlite3_exec(pSqlite, "BEGIN IMMEDIATE", nullptr, nullptr, nullptr)) != SQLITE_OK)
			return false;

		bool Success = true;
		for(const auto &[Address, Entry] : Batch)
		{
			const CStatementReset Reset(pStore.get());
			char aAddr[NETADDR_MAXSTRSIZE];
			net_addr_str(&Address, aAddr, sizeof(aAddr), false);
			if(SQLITE_HANDLE_ERROR(sqlite3_bind_text(pStore.get(), 1, aAddr, -1, SQLITE_TRANSIENT)) != SQLITE_OK ||
				SQLITE_HANDLE_ERROR(sqlite3_bind_int(pStore.get(), 2, Entry.m_Ping)) != SQLITE_OK ||
				SQLITE_HANDLE_ERROR(sqlite3_bind_int64(pStore.get(), 3, Entry.m_UtcTimestamp)) != SQLITE_OK ||
				SQLITE_HANDLE_ERROR(sqlite3_step(pStore.get())) != SQLITE_DONE)
			{
				Success = false;
				break;
			}
		}
		if(Success && SQLITE_HANDLE_ERROR(sqlite3_exec(pSqlite, "COMMIT", nullptr, nullptr, nullptr)) == SQLITE_OK)
			return true;
		SQLITE_HANDLE_ERROR(sqlite3_exec(pSqlite, "ROLLBACK", nullptr, nullptr, nullptr));
		return false;
	}

	void CServerBrowserPingCache::WriteLoop(IStorage *pStorage)
	{
		CSqlite pDisk;
		CSqliteStmt pStore;
		while(true)
		{
			m_Batch.clear();
			uint64_t Revision;
			bool Stopping;
			{
				std::unique_lock Lock(m_WriteLock);
				m_WriteReady.wait(Lock, [&] { return m_StopWriter || !m_PendingWrites.empty(); });
				if(m_StopWriter && m_PendingWrites.empty() && m_Retry.empty())
					return;
				// 从首条待写记录起攒 200 ms。退出时立即处理最后一批。
				m_WriteReady.wait_for(Lock, std::chrono::milliseconds(200), [&] { return m_StopWriter; });
				m_Batch.swap(m_PendingWrites);
				Revision = m_WriteRevision;
				Stopping = m_StopWriter;
			}

			// 相同 IP 只保留较新的值。旧批次的重复项和全部节点都在锁外回收。
			m_Batch.merge(m_Retry);
			m_Retry.clear();
			if(!pDisk)
			{
				pDisk = SqliteOpen(pStorage, "ddnet-cache.sqlite3");
				if(pDisk)
					sqlite3_busy_timeout(pDisk.get(), 200);
			}
			const bool Saved = pDisk && WriteBatch(pDisk.get(), pStore, m_Batch);
			if(Stopping)
				return;
			if(Saved)
			{
				// 同一写线程按顺序提交整批，覆盖旧值也视作该序号已处理。
				const std::lock_guard Lock(m_WriteLock);
				m_CommittedRevision = Revision;
			}
			else
				m_Retry.swap(m_Batch);
		}
	}

	void CServerBrowserPingCache::Load()
	try
	{
		if(m_pDisk)
		{
			uint64_t CommittedRevision;
			{
				const std::lock_guard Lock(m_WriteLock);
				CommittedRevision = m_CommittedRevision;
			}

			sqlite3 *pSqlite = m_pDisk.get();
			IConsole *pConsole = m_pConsole;
			if(!m_pLoadStmt)
			{
				m_pLoadStmt = SqlitePrepare(pSqlite, LOAD_PINGS);
				if(!m_pLoadStmt)
					return;
			}

			TEntries Entries;
			Entries.reserve(m_Entries.size());

			CStatementReset Reset(m_pLoadStmt.get());
			bool Error = false;
			bool WarnedForInvalidRow = false;
			while(!Error)
			{
				const int StepResult = sqlite3_step(m_pLoadStmt.get());
				if(StepResult == SQLITE_DONE)
				{
					break;
				}
				else if(StepResult == SQLITE_ROW)
				{
					const char *pIpAddress = (const char *)sqlite3_column_text(m_pLoadStmt.get(), 0);
					const int AddressLength = pIpAddress ? sqlite3_column_bytes(m_pLoadStmt.get(), 0) : 0;
					// 列转换分配失败时 SQLite 同样返回空指针，整次读取失败并保留旧缓存。
					if(AddressLength == 0 && sqlite3_errcode(pSqlite) == SQLITE_NOMEM)
					{
						SqliteHandleError(SQLITE_NOMEM, pSqlite, "reading server_pings.ip_address");
						Error = true;
						break;
					}
					NETADDR Addr;
					if(AddressLength == 0 || AddressLength >= NETADDR_MAXSTRSIZE || str_length(pIpAddress) != AddressLength ||
						net_addr_from_str(&Addr, pIpAddress) || Addr.port != 0)
					{
						if(!WarnedForInvalidRow)
						{
							char aBuf[64];
							str_format(aBuf, sizeof(aBuf), "invalid address: %.*s", NETADDR_MAXSTRSIZE - 1, pIpAddress ? pIpAddress : "NULL");
							pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "serverbrowse_ping_cache", aBuf);
							WarnedForInvalidRow = true;
						}
						continue;
					}
					const int64_t Ping = sqlite3_column_type(m_pLoadStmt.get(), 1) == SQLITE_INTEGER ? sqlite3_column_int64(m_pLoadStmt.get(), 1) : -1;
					if(Ping < 0 || Ping > std::numeric_limits<int>::max())
					{
						if(!WarnedForInvalidRow)
						{
							pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "serverbrowse_ping_cache", "invalid ping in server_pings");
							WarnedForInvalidRow = true;
						}
						continue;
					}
					// strftime 在时间戳格式异常时返回 NULL，这种记录按"时间未知"处理。
					const bool HasUtcTimestamp = sqlite3_column_type(m_pLoadStmt.get(), 2) != SQLITE_NULL;
					const int64_t UtcTimestamp = HasUtcTimestamp ? sqlite3_column_int64(m_pLoadStmt.get(), 2) : 0;
					const CEntry Entry{static_cast<int>(Ping), UtcTimestamp, 0};
					const auto [It, Inserted] = Entries.try_emplace(Addr, Entry);
					if(!Inserted && UtcTimestamp >= It->second.m_UtcTimestamp)
						It->second = Entry;
				}
				else
				{
					SqliteHandleError(StepResult, pSqlite, "sqlite3_step(m_pLoadStmt.get())");
					Error = true;
				}
			}
			if(Error)
			{
				pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "serverbrowse_ping_cache", "failed to load ping cache");
				return;
			}
			for(const auto &[Address, Entry] : m_Entries)
			{
				const auto [It, Inserted] = Entries.try_emplace(Address, Entry);
				// 秒级时间相同时，未写入磁盘的本次测量仍比磁盘记录更新。
				if(!Inserted && (Entry.m_UtcTimestamp > It->second.m_UtcTimestamp ||
							(Entry.m_UtcTimestamp == It->second.m_UtcTimestamp && Entry.m_WriteRevision > CommittedRevision)))
					It->second = Entry;
			}
			m_Entries.swap(Entries);
		}
	}
	catch(const std::bad_alloc &)
	{
		log_error("serverbrowse_ping_cache", "failed to allocate ping cache; retaining previous measurements");
	}

	int CServerBrowserPingCache::NumEntries() const
	{
		return m_Entries.size();
	}

	void CServerBrowserPingCache::CachePing(const NETADDR &Addr, int Ping)
	try
	{
		NETADDR StoredAddr = Addr;
		StoredAddr.type &= ~NETTYPE_TW7;
		StoredAddr.port = 0;
		const CEntry Entry{Ping, time_timestamp(), std::numeric_limits<uint64_t>::max()};
		auto &Stored = m_Entries.insert_or_assign(StoredAddr, Entry).first->second;
		if(!m_Writer.joinable())
			return;

		bool Wake;
		{
			const std::lock_guard Lock(m_WriteLock);
			Wake = m_PendingWrites.empty();
			m_PendingWrites.insert_or_assign(StoredAddr, Entry);
			Stored.m_WriteRevision = ++m_WriteRevision;
		}
		// 只有空队列首次变为非空时需要唤醒。批次中的后续测量不打断等待。
		if(Wake)
			m_WriteReady.notify_one();
	}
	catch(const std::bad_alloc &)
	{
		log_error("serverbrowse_ping_cache", "failed to allocate ping cache entry");
	}

	int CServerBrowserPingCache::GetPing(const NETADDR *pAddrs, int NumAddrs) const
	{
		// 超过 qm_ping_cache_max_age_hours 的记录按"未知"处理：延迟列回落到地区估算，
		// 不再把很久以前的测量（或时间未知的旧记录）当成当前延迟显示。
		const int64_t MaxAge = static_cast<int64_t>(g_Config.m_QmPingCacheMaxAgeHours) * 60 * 60;
		const int64_t Now = MaxAge > 0 ? time_timestamp() : 0;
		int Ping = -1;
		for(int i = 0; i < NumAddrs; i++)
		{
			NETADDR LookupAddr = pAddrs[i];
			LookupAddr.type &= ~NETTYPE_TW7;
			LookupAddr.port = 0;
			auto Entry = m_Entries.find(LookupAddr);
			if(Entry == m_Entries.end())
			{
				continue;
			}
			if(MaxAge > 0 && (Entry->second.m_UtcTimestamp <= 0 || Now - Entry->second.m_UtcTimestamp > MaxAge))
				continue;
			if(Ping == -1 || Entry->second.m_Ping < Ping)
			{
				Ping = Entry->second.m_Ping;
			}
		}
		return Ping;
	}

} // namespace

IServerBrowserPingCache *CreateServerBrowserPingCache(IConsole *pConsole, IStorage *pStorage)
{
	return new CServerBrowserPingCache(pConsole, pStorage);
}
