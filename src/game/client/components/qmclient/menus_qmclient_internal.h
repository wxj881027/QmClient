#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_MENUS_QMCLIENT_INTERNAL_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_MENUS_QMCLIENT_INTERNAL_H

#include <game/client/QmUi/cards/QmCardCatalog.h>
#include <game/client/gameclient.h>

namespace qm_settings_menu
{
	// 原页和搜索页从卡片模块取得相同的编辑状态与布局版本。
	inline qm_card_catalog::SQmFunctionCardLayoutState ResolveFunctionCardLayoutState(const CGameClient &GameClient, bool IncludeSocial)
	{
		qm_card_catalog::SQmFunctionCardLayoutState State;
		if(IncludeSocial)
		{
			State.m_BlockWordsRevision = qm_card_catalog::BlockWordsLayoutRevision();
			State.m_CrossServerFollowActive = GameClient.m_CrossServerFollow.IsActive();
		}
		State.m_WeaponTrajectoryDisabled = GameClient.m_QmWeaponTrajectory.IsDisabled();
		qm_card_catalog::FillLyricsLayoutState(State, GameClient);
		return State;
	}

}

#endif
