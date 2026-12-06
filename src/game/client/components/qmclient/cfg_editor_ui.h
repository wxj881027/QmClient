#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_CFG_EDITOR_UI_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_CFG_EDITOR_UI_H

#include <engine/input.h>

class CGameClient;

namespace qm_cfg_editor_ui
{
	bool HandleInput(CGameClient &GameClient, const IInput::CEvent &Event);
}

#endif
