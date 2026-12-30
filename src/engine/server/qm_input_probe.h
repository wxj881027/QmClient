#ifndef ENGINE_SERVER_QM_INPUT_PROBE_H
#define ENGINE_SERVER_QM_INPUT_PROBE_H

#if defined(CONF_QMCLIENT_TEST_SERVER_INPUT)

#include <base/log.h>
#include <base/system.h>
#include <base/windows.h>

#include <engine/shared/protocol.h>

#include <generated/protocol.h>

#include <array>
#include <cinttypes>
#include <memory>
#include <new>

namespace qm_server_input
{
	// 仅限隔离服所在的线程。槽位只在内部使用，输出按回环玩家进服次序编号。
	class CProbe
	{
		struct SEvent
		{
			const char *m_pEvent;
			int m_Slot;
			int m_Tick;
			int m_Index;
			int m_Requested;
			int m_Scheduled;
			int m_Direction;
			int m_Hook;
			int m_Jump;
		};

		static constexpr unsigned CAPACITY = 65536;
		static inline thread_local CProbe *s_pActive = nullptr;
		std::unique_ptr<SEvent[]> m_pEvents;
		std::array<int, MAX_CLIENTS> m_aConnections{};
		int m_Connections = 0;
		unsigned m_Count = 0;
		uint64_t m_Dropped = 0;
		char m_aPath[IO_MAX_PATH_LENGTH];

		void Record(const char *pEvent, int ClientId, int Tick, int Index, int Requested, int Scheduled, const CNetObj_PlayerInput &Input)
		{
			const int Slot = m_aConnections[ClientId] - 1;
			if(Slot < 0)
				return;
			if(m_Count == CAPACITY)
			{
				++m_Dropped;
				return;
			}
			m_pEvents[m_Count++] = {pEvent, Slot, Tick, Index, Requested, Scheduled, Input.m_Direction, Input.m_Hook, Input.m_Jump};
		}

		bool Save() const
		{
			IOHANDLE File = io_open(m_aPath, IOFLAG_WRITE | IOFLAG_EXCLUSIVE);
			if(!File)
				return false;
			char aBuffer[16384] = "event,slot,tick,index,requested,scheduled,direction,hook,jump\n";
			unsigned Used = str_length(aBuffer);
			bool Ok = true;
			for(unsigned i = 0; i < m_Count; ++i)
			{
				const auto &E = m_pEvents[i];
				Used += str_format(aBuffer + Used, sizeof(aBuffer) - Used, "%s,%d,%d,%d,%d,%d,%d,%d,%d\n",
					E.m_pEvent, E.m_Slot, E.m_Tick, E.m_Index, E.m_Requested, E.m_Scheduled, E.m_Direction, E.m_Hook, E.m_Jump);
				if(Used + 160 >= sizeof(aBuffer))
				{
					Ok = io_write(File, aBuffer, Used) == Used;
					Used = 0;
					if(!Ok)
						break;
				}
			}
			// 只有完整退出的记录才有结束行。读端拒绝截断文件和溢出样本。
			Used += str_format(aBuffer + Used, sizeof(aBuffer) - Used, "end,%u,%" PRIu64 "\n", m_Count, m_Dropped);
			Ok = Ok && io_write(File, aBuffer, Used) == Used;
			return io_close(File) == 0 && Ok;
		}

	public:
		explicit CProbe(bool LoopbackOnly)
		{
			if(!LoopbackOnly || s_pActive)
				return;
			const auto Root = windows_getenv_utf8(L"QMCLIENT_TEST_SERVER_INPUT_ROOT");
			char aCwd[IO_MAX_PATH_LENGTH];
			constexpr char SUFFIX[] = "/qm_server_inputs.csv";
			if(!Root || Root->empty() || Root->size() + sizeof(SUFFIX) > sizeof(m_aPath) ||
				!fs_getcwd(aCwd, sizeof(aCwd)) || str_utf8_comp_nocase(aCwd, Root->c_str()) != 0)
				return;
			m_pEvents.reset(new(std::nothrow) SEvent[CAPACITY]);
			if(!m_pEvents)
				return;
			str_format(m_aPath, sizeof(m_aPath), "%s%s", aCwd, SUFFIX);
			s_pActive = this;
			log_info("qm/server-inputs", "enabled");
		}

		CProbe(const CProbe &) = delete;
		CProbe &operator=(const CProbe &) = delete;

		~CProbe()
		{
			if(s_pActive != this)
				return;
			s_pActive = nullptr;
			if(!Save())
				log_error("qm/server-inputs", "failed to write trace");
			if(m_Dropped)
				log_error("qm/server-inputs", "dropped %" PRIu64 " records", m_Dropped);
		}

		static CProbe *Active() { return s_pActive; }

		void Join(int ClientId, int Tick, const NETADDR &Address)
		{
			m_aConnections[ClientId] = 0;
			constexpr unsigned char LOOPBACK[] = {127, 0, 0, 1};
			if((Address.type & NETTYPE_ALL) != NETTYPE_IPV4 || mem_comp(Address.ip, LOOPBACK, sizeof(LOOPBACK)) != 0)
				return;
			m_aConnections[ClientId] = ++m_Connections;
			Record("join", ClientId, Tick, -1, -1, -1, {});
		}

		void Leave(int ClientId) { m_aConnections[ClientId] = 0; }

		void Queue(int ClientId, int Tick, int Index, int Requested, int Scheduled, const int *pData)
		{
			CNetObj_PlayerInput Input;
			static_assert(sizeof(Input) <= MIN_INPUT_SIZE * sizeof(int));
			mem_copy(&Input, pData, sizeof(Input));
			Record("queue", ClientId, Tick, Index, Requested, Scheduled, Input);
		}

		void Dispatch(int ClientId, int Tick, int Index, const int *pData)
		{
			CNetObj_PlayerInput Input{};
			if(pData)
				mem_copy(&Input, pData, sizeof(Input));
			Record("dispatch", ClientId, Tick, Index, -1, -1, Input);
		}

		void Character(int ClientId, int Tick, const CNetObj_PlayerInput &Input)
		{
			Record("character", ClientId, Tick, -1, -1, -1, Input);
		}
	};
}

#endif

#endif
