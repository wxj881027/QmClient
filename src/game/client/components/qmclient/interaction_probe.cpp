#include "interaction_probe.h"

#include <base/log.h>
#include <base/system.h>

#include <engine/console.h>
#include <engine/shared/config.h>

#include <game/client/gameclient.h>

#include <chrono>
#include <fstream>
#include <locale>
#include <vector>

namespace qm_interaction
{
	namespace
	{
		struct SAction
		{
			int m_Tick;
			int m_X;
			int m_Y;
			int m_Direction;
			int m_Hook;
			int m_Jump;
			int m_Fire;
			bool m_AfterSend = false;
		};

		struct SSample
		{
			int64_t m_At;
			int64_t m_Local;
			int m_Snapshot;
			int m_Predicted;
			int m_Owner;
			bool m_Remote;
			bool m_PreInput;
			SAction m_Action;
		};

		// 探针与游戏输入同属主线程。切图时丢弃尚未执行的按键，已经发生的事件留到进程退出再写盘。
		std::vector<SAction> s_vPlan;
		std::vector<SSample> s_vSamples;
		size_t s_Next = 0;
		bool s_Active = false;
		bool s_Dropped = false;

		bool Available(CGameClient &Game)
		{
			const NETADDR *pPeer = Game.Client()->ServerAddress();
			return pPeer && pPeer->type == NETTYPE_IPV4 && pPeer->ip[0] == 127 && !pPeer->ip[1] && !pPeer->ip[2] && pPeer->ip[3] == 1 &&
			       Game.Client()->State() == IClient::STATE_ONLINE && !g_Config.m_ClDummy && Game.m_Snap.m_LocalClientId >= 0;
		}

		void Record(CGameClient &Game, int Owner, bool Remote, const SAction &Action)
		{
			if(s_vSamples.size() >= 8192)
			{
				s_Dropped = true;
				return;
			}
			// time_get_impl 的零点属于各自进程。保留同机单调钟和本进程相对时间，便于对齐发包、收包和绘制。
			const auto At = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
			s_vSamples.push_back({At, time_get_impl(), Game.Client()->GameTick(0), Game.Client()->PredGameTick(0), Owner, Remote, g_Config.m_ClAntiPingPreInput != 0, Action});
		}

		void Apply(CGameClient &Game, const SAction &Action)
		{
			Record(Game, Game.m_Snap.m_LocalClientId, false, Action);
			Game.m_Controls.m_aMousePos[0] = vec2(Action.m_X, Action.m_Y);
			Game.m_Controls.ClampMousePos();
			const auto Stroke = [&](const char *pCommand, bool Pressed) {
				Game.Console()->ExecuteLineStroked(Pressed, pCommand, IConsole::CLIENT_ID_UNSPECIFIED);
			};
			Stroke("+left", Action.m_Direction < 0);
			Stroke("+right", Action.m_Direction > 0);
			Stroke("+hook", Action.m_Hook != 0);
			Stroke("+jump", Action.m_Jump != 0);
			Stroke("+fire", Action.m_Fire != 0);
		}

		void Command(IConsole::IResult *pResult, void *pUser)
		{
			auto &Game = *static_cast<CGameClient *>(pUser);
			if(!Available(Game))
				return;
			if(!s_Active)
			{
				s_vSamples.reserve(1024);
				s_Active = true;
			}
			const int Tick = Game.Client()->PredGameTick(0);
			const SAction Action{pResult->NumArguments() > 6 ? pResult->GetInteger(6) : -1,
				pResult->GetInteger(0), pResult->GetInteger(1), pResult->GetInteger(2), pResult->GetInteger(3), pResult->GetInteger(4), pResult->GetInteger(5),
				pResult->NumArguments() > 7 && pResult->GetInteger(7) != 0};
			if(pResult->NumArguments() == 6)
			{
				Apply(Game, Action);
				log_info("qm/test", "tee_input local=%d tick=%d", Game.m_Snap.m_LocalClientId, Tick);
			}
			else if(Action.m_Tick > Tick && s_vPlan.size() < 512 && (s_vPlan.empty() || Action.m_Tick > s_vPlan.back().m_Tick))
				s_vPlan.push_back(Action);
			else
				log_error("qm/test", "rejected input tick=%d predicted=%d", Action.m_Tick, Tick);
		}
	}

	void Register(CGameClient &Game)
	{
		Game.Console()->Register("qm_test_tee_input", "i[x] i[y] i[direction] i[hook] i[jump] i[fire] ?i[tick] i[after_send]", CFGFLAG_CLIENT, Command, &Game, "");
	}

	void Update(CGameClient &Game, bool AfterSend)
	{
		if(s_Next == s_vPlan.size())
			return;
		if(!Available(Game))
		{
			Reset();
			return;
		}
		// 前一拍发包以后才可安全提交下一拍。分别测下一次常规输入和发包后立刻进入预演，
		// 两条路径都只执行按键，实际发包和落拍由服务器独立核对。
		const int Tick = Game.Client()->PredGameTick(0);
		while(s_Next < s_vPlan.size() && s_vPlan[s_Next].m_AfterSend == AfterSend && s_vPlan[s_Next].m_Tick - 1 <= Tick)
			Apply(Game, s_vPlan[s_Next++]);
		if(s_Next == s_vPlan.size())
			log_info("qm/test", "input_plan done=%d", s_vPlan.back().m_Tick);
	}

	void PreInput(CGameClient &Game, const CNetMsg_Sv_PreInput &Msg)
	{
		if(s_Active && Available(Game))
			Record(Game, Msg.m_Owner, true, {Msg.m_IntendedTick, Msg.m_TargetX, Msg.m_TargetY, Msg.m_Direction, Msg.m_Hook, Msg.m_Jump, Msg.m_Fire});
	}

	void Reset()
	{
		s_Next = 0;
		s_vPlan.clear();
		s_Active = false;
	}

	void Flush()
	{
		if(s_vSamples.empty() || fs_makedir("tmp") < 0)
			return;
		std::ofstream File("tmp/qm_interactions.csv");
		File.imbue(std::locale::classic());
		File << "at_ns,local_ns,snapshot,predicted,owner,remote,tick,x,y,direction,hook,jump,fire,preinput,after_send\n";
		for(const auto &S : s_vSamples)
		{
			const auto &A = S.m_Action;
			File << S.m_At << ',' << S.m_Local << ',' << S.m_Snapshot << ',' << S.m_Predicted << ',' << S.m_Owner << ',' << S.m_Remote << ','
			     << A.m_Tick << ',' << A.m_X << ',' << A.m_Y << ',' << A.m_Direction << ',' << A.m_Hook << ',' << A.m_Jump << ',' << A.m_Fire << ',' << S.m_PreInput << ',' << A.m_AfterSend << '\n';
		}
		if(!s_Dropped)
			File << "end," << s_vSamples.size() << '\n';
		File.close();
		if(!File || s_Dropped)
			log_error("qm/test", "incomplete input trace");
		s_vSamples.clear();
		s_Dropped = false;
	}
}
