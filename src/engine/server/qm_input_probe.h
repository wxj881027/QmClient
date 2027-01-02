#ifndef ENGINE_SERVER_QM_INPUT_PROBE_H
#define ENGINE_SERVER_QM_INPUT_PROBE_H

#if defined(CONF_QMCLIENT_TEST_SERVER_INPUT)

#include <base/log.h>
#include <base/system.h>
#include <base/windows.h>

#include <engine/shared/protocol.h>

#include <generated/protocol.h>

#include <array>
#include <chrono>
#include <cinttypes>
#include <memory>
#include <new>

namespace qm_server_input
{
	// 仅限隔离服所在的线程。槽位只在内部使用，输出按回环玩家进服次序编号。
	class CProbe
	{
		static int64_t NowNs()
		{
			return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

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
			int64_t m_At;
		};

		// 只在本机双人场景显式申请时采集。保留物理量化后的端点，退出时一起写盘。
		struct SFlight
		{
			struct SFrame
			{
				int m_Tick;
				int m_Slot;
				int m_X;
				int m_Y;
				int m_VelX;
				int m_VelY;
				int m_HookState;
				int m_HookedSlot;
				bool m_Hit;
				bool m_Frozen;
				int64_t m_At;
			};

			static constexpr unsigned LIMIT = 8192;
			SFrame m_aFrames[LIMIT];
			unsigned m_Count = 0;
			bool m_aHit[2] = {};
			bool m_Dropped = false;
			char m_aPath[IO_MAX_PATH_LENGTH];

			bool Save() const
			{
				if(m_Dropped)
					return false;
				IOHANDLE File = io_open(m_aPath, IOFLAG_WRITE | IOFLAG_EXCLUSIVE);
				if(!File)
					return false;
				char aLine[256] = "tick,slot,x,y,vx,vy,hook_state,hooked_slot,hit,frozen,at_ns\n";
				const unsigned Header = str_length(aLine);
				bool Ok = io_write(File, aLine, Header) == Header;
				for(unsigned i = 0; Ok && i < m_Count; ++i)
				{
					const auto &F = m_aFrames[i];
					const unsigned Length = str_format(aLine, sizeof(aLine), "%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%" PRId64 "\n", F.m_Tick, F.m_Slot,
						F.m_X, F.m_Y, F.m_VelX, F.m_VelY, F.m_HookState, F.m_HookedSlot, (int)F.m_Hit, (int)F.m_Frozen, F.m_At);
					Ok = io_write(File, aLine, Length) == Length;
				}
				const unsigned End = str_format(aLine, sizeof(aLine), "end,%u\n", m_Count);
				Ok = Ok && io_write(File, aLine, End) == End;
				return io_close(File) == 0 && Ok;
			}
		};
		std::unique_ptr<SFlight> m_pFlight;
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
			m_pEvents[m_Count++] = {pEvent, Slot, Tick, Index, Requested, Scheduled, Input.m_Direction, Input.m_Hook, Input.m_Jump, NowNs()};
		}

		bool Save() const
		{
			IOHANDLE File = io_open(m_aPath, IOFLAG_WRITE | IOFLAG_EXCLUSIVE);
			if(!File)
				return false;
			char aBuffer[16384] = "event,slot,tick,index,requested,scheduled,direction,hook,jump,at_ns\n";
			unsigned Used = str_length(aBuffer);
			bool Ok = true;
			for(unsigned i = 0; i < m_Count; ++i)
			{
				const auto &E = m_pEvents[i];
				Used += str_format(aBuffer + Used, sizeof(aBuffer) - Used, "%s,%d,%d,%d,%d,%d,%d,%d,%d,%" PRId64 "\n",
					E.m_pEvent, E.m_Slot, E.m_Tick, E.m_Index, E.m_Requested, E.m_Scheduled, E.m_Direction, E.m_Hook, E.m_Jump, E.m_At);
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
			const auto Flight = windows_getenv_utf8(L"QMCLIENT_TEST_SERVER_FLIGHT");
			if(Flight && *Flight == "1")
			{
				m_pFlight.reset(new(std::nothrow) SFlight);
				if(!m_pFlight)
					return;
				str_format(m_pFlight->m_aPath, sizeof(m_pFlight->m_aPath), "%s/qm_flight.csv", aCwd);
			}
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
			if(m_pFlight && !m_pFlight->Save())
				log_error("qm/server-inputs", "failed to write complete flight trace");
			if(!Save())
				log_error("qm/server-inputs", "failed to write trace");
			if(m_Dropped)
				log_error("qm/server-inputs", "dropped %" PRIu64 " records", m_Dropped);
		}

		static CProbe *Active() { return s_pActive; }

		bool RecordingFlight() const { return m_pFlight != nullptr; }

		void HammerHit(int Owner, int Target)
		{
			const int Slot = m_aConnections[Owner] - 1;
			if(m_pFlight && (Slot == 0 || Slot == 1) && m_aConnections[Target] == 2 - Slot)
				m_pFlight->m_aHit[Slot] = true;
		}

		void FlightFrame(int ClientId, int Tick, const CNetObj_CharacterCore &Core, bool Frozen)
		{
			const int Slot = m_aConnections[ClientId] - 1;
			if(!m_pFlight || Slot < 0 || Slot > 1)
				return;
			if(m_pFlight->m_Count == SFlight::LIMIT)
			{
				m_pFlight->m_Dropped = true;
				return;
			}
			const int Target = Core.m_HookedPlayer;
			const int HookedSlot = Target >= 0 && Target < MAX_CLIENTS ? m_aConnections[Target] - 1 : -1;
			m_pFlight->m_aFrames[m_pFlight->m_Count++] = {Tick, Slot, Core.m_X, Core.m_Y, Core.m_VelX, Core.m_VelY,
				Core.m_HookState, HookedSlot, m_pFlight->m_aHit[Slot], Frozen, NowNs()};
			m_pFlight->m_aHit[Slot] = false;
		}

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
