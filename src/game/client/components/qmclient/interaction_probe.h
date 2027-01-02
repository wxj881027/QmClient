#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_INTERACTION_PROBE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_INTERACTION_PROBE_H

class CGameClient;
struct CNetMsg_Sv_PreInput;

// 仅隔离存储构建注册。按键计划在主线程进入正常采样通路，不直接写入输入历史或物理世界。
namespace qm_interaction
{
	void Register(CGameClient &Game);
	void Update(CGameClient &Game, bool AfterSend);
	void PreInput(CGameClient &Game, const CNetMsg_Sv_PreInput &Msg);
	void Reset();
	void Flush();
}

#endif
