#include "island_messages.h"

#include <base/time.h>

#include <engine/client.h>
#include <engine/shared/config.h>

#include <game/client/components/hud_frozen_tee_state.h>
#include <game/client/gameclient.h>
#include <game/localization.h>
#include <game/teamscore.h>

bool CQmIslandMessages::PrivateMode()
{
	return g_Config.m_ClStreamerMode || g_Config.m_QmStreamerHideNames;
}

bool CQmIslandMessages::IsSaveCodeLine(const char *pText, bool ServerMessage)
{
	// 旧服和新服的存档提示可能已经本地化，不能只识别英文开头。
	if(ServerMessage)
		return str_find(pText, "/load ") != nullptr;
	return str_startswith(pText, Localize("- Save codes in order:")) || str_startswith(pText, Localize("- Save owners in order:"));
}

QmIslandMessages::SOptions CQmIslandMessages::Options() const
{
	if(g_Config.m_QmHudIslandUseOriginalStyle || Client()->State() != IClient::STATE_ONLINE ||
		GameClient()->ReplaySessionStatus().ViewMode())
		return {};
	return {
		g_Config.m_QmHudIslandSaveMessages != 0,
		g_Config.m_QmHudIslandHighlights != 0,
		g_Config.m_QmNotifyWhenLast != 0,
		g_Config.m_QmHudIslandQq && g_Config.m_ClShowhud && m_Qq.Access() == QmIslandMessages::CQqNotifications::EAccess::ALLOWED,
		PrivateMode(),
	};
}

void CQmIslandMessages::Post(QmIslandMessages::EKind Kind, int Number, const char *pDetail)
{
	if(m_Slot.Post(Options(), Kind, time_get(), Number, pDetail))
		m_Qq.SkipOlderNotifications();
}

const QmIslandMessages::SMessage &CQmIslandMessages::Current()
{
	return m_Slot.Current(Options(), time_get(), time_freq());
}

void CQmIslandMessages::OnReset()
{
	m_Slot = {};
	m_Qq.Stop();
}

void CQmIslandMessages::OnShutdown()
{
	OnReset();
}

void CQmIslandMessages::OnUpdate()
{
	const auto Settings = Options();
	const int64_t Now = time_get();
	m_Slot.Current(Settings, Now, time_freq());
	if(!g_Config.m_QmHudIslandQq || g_Config.m_QmHudIslandUseOriginalStyle)
	{
		m_Qq.Stop();
		return;
	}

	QmIslandMessages::SQqPreview Message;
	if(m_Qq.Update(*Engine(), Settings.m_Qq, Settings.m_Streamer, Now, Message))
		m_Slot.Post(Settings, QmIslandMessages::EKind::QQ, Now, 0, Message.m_aText);
}

void CQmIslandMessages::OnNewSnapshot()
{
	const auto Settings = Options();
	const auto &Snap = GameClient()->m_Snap;
	const int Local = Snap.m_LocalClientId;
	const bool Playing = Settings.m_Last && GameClient()->m_GameInfo.m_EntitiesDDRace &&
			     Local >= 0 && Local < MAX_CLIENTS && Snap.m_pLocalCharacter && Snap.m_pGameInfoObj &&
			     !(Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_GAMEOVER) && !Snap.m_SpecInfo.m_Active &&
			     Snap.m_apPlayerInfos[Local] && Snap.m_apPlayerInfos[Local]->m_Team != TEAM_SPECTATORS;

	int TeamSize = 0;
	int Frozen = 0;
	bool LocalFrozen = false;
	if(Playing)
	{
		const int Team = GameClient()->m_Teams.Team(Local);
		for(int i = 0; i < MAX_CLIENTS; ++i)
		{
			if(!Snap.m_apPlayerInfos[i] || Snap.m_apPlayerInfos[i]->m_Team == TEAM_SPECTATORS ||
				GameClient()->m_Teams.Team(i) != Team)
				continue;
			++TeamSize;
			const auto &Player = GameClient()->m_aClients[i];
			if(QmHudTeeIsFrozen(Player.m_HudFrozenTeeState, Player.m_FreezeEnd, Player.m_DeepFrozen))
			{
				++Frozen;
				LocalFrozen |= i == Local;
			}
		}
	}
	// 只在状态边沿提示。计时结束、被其他消息覆盖都不能让同一轮再次弹出。
	if(m_Slot.ObserveLast(Settings, QmIslandMessages::IsLastPlayer(Playing, LocalFrozen, TeamSize, Frozen), time_get()))
		m_Qq.SkipOlderNotifications();
}
