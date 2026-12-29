#include <base/str.h>

#include <engine/serverbrowser.h>
#include <engine/shared/config.h>

#include <game/client/components/envelope_state.h>
#include <game/client/components/qmclient/modes.h>
#include <game/client/gameclient.h>
#include <game/client/prediction/entities/character.h>

namespace
{
	bool IsMovingWaterServer(CGameClient &Game)
	{
		const CServerInfo &Info = Game.Client()->ServerInfo();
		const char *pType = Info.m_aGameType;
		const char *pCommunityId = Info.m_aCommunityId;
		IServerBrowser *pBrowser = Game.ServerBrowser();
		const auto NeedCommunity = [&] { return !pCommunityId[0] || str_comp(pCommunityId, IServerBrowser::COMMUNITY_NONE) == 0; };
		const auto FillMissing = [&](const CServerInfo &Fallback) {
			if(!pType[0])
				pType = Fallback.m_aGameType;
			if(NeedCommunity() && Fallback.m_aCommunityId[0])
				pCommunityId = Fallback.m_aCommunityId;
		};
		if(!pType[0] || NeedCommunity())
		{
			const NETADDR *pAddress = Game.Client()->ServerAddress();
			if(const auto *pEntry = pBrowser && pAddress ? pBrowser->Find(*pAddress) : nullptr)
				FillMissing(pEntry->m_Info);
			if(Game.m_ConnectServerInfo)
				FillMissing(*Game.m_ConnectServerInfo);
		}
		const CCommunity *pCommunity = pBrowser && !NeedCommunity() ? pBrowser->Community(pCommunityId) : nullptr;
		return Game.m_QmServerModes.MovingWaterTiles(Game.m_GameInfo.m_aGameType, pType, NeedCommunity() ? nullptr : pCommunityId, pCommunity ? pCommunity->Name() : nullptr);
	}
}

double CGameClient::QmMovingQuadTime(const CNetObj_GameInfo *pInfo)
{
	if(!pInfo)
		return 0;
	const int Conn = g_Config.m_ClDummy;
	const int RoundStart = pInfo->m_RoundStartTick;
	const bool Online = Client()->State() == IClient::STATE_ONLINE;
	const bool Spectating = m_Snap.m_SpecInfo.m_Active;
	if(Online && m_FastPractice.PracticeWorldClockActive())
		return EnvelopeStateTime::MovingQuadSeconds(RoundStart, m_FastPractice.PracticeTick(), 0, m_FastPractice.PracticeIntraTick(), true, Spectating ? 0 : SInputPreview::Configured(false).m_FastMillis);

	const bool Predicted = Online && g_Config.m_ClPredict && !Spectating && m_PredictedTick >= 0 && m_Snap.m_pLocalCharacter &&
			       !(pInfo->m_GameStateFlags & (GAMESTATEFLAG_GAMEOVER | GAMESTATEFLAG_PAUSED));
	if(Predicted)
	{
		const int Tick = Client()->PredGameTick(Conn);
		const float Intra = Client()->PredIntraGameTick(Conn);
		const auto *pLocal = m_PredictedWorld.GetCharacterById(m_Snap.m_LocalClientId);
		// 移动水面与角色使用同一个连续时刻。提前量不能先四舍五入到整毫秒，
		// 也不能在冻结回退、切换视角或预览尚未就绪时单独让水面走到下一拍。
		const float Lead = UseQpiFrame(Tick, pLocal && pLocal->m_FreezeTime > 0) ? m_QpiClock.Lead(Intra) : 0.0f;
		return EnvelopeStateTime::MovingQuadSeconds(RoundStart, Tick, 0, static_cast<double>(Intra) + Lead, true, m_InputPreview.m_FastMillis);
	}
	return EnvelopeStateTime::MovingQuadSeconds(RoundStart, Client()->GameTick(Conn), Client()->PrevGameTick(Conn), Client()->IntraGameTick(Conn), false, 0);
}

void CGameClient::UpdateQmAxiomPrediction()
{
	const bool Enabled = Client()->State() == IClient::STATE_ONLINE && g_Config.m_QmAxiomQuadPrediction && IsMovingWaterServer(*this);
	m_Collision.SetQmAxiomQuadCollision(Enabled);
	if(!m_Collision.QmAxiomQuadCollisionEnabled())
		return;

	// 新快照处理开始时 m_Snap 仍属于上一帧，回合起点必须取当前快照。
	const auto *pInfo = static_cast<const CNetObj_GameInfo *>(Client()->SnapFindItem(IClient::SNAP_CURRENT, NETOBJTYPE_GAMEINFO, 0));
	m_Collision.SetQmAxiomQuadRoundStartTick(pInfo ? pInfo->m_RoundStartTick : 0);
	m_Collision.SetQmAxiomQuadTime(QmMovingQuadTime(pInfo));
}
