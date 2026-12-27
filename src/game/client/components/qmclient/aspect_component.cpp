#include "aspect_component.h"

#include <engine/client.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <game/client/gameclient.h>

#include <algorithm>

void CQmAspect::OnConsoleInit()
{
	Console()->Chain(
		"qm_allow_any_res", [](IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData) {
			pfnCallback(pResult, pCallbackUserData);
			((CQmAspect *)pUserData)->QueueAspectApply();
		},
		this);

	auto AspectConchain = [](IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData) {
		pfnCallback(pResult, pCallbackUserData);
		((CQmAspect *)pUserData)->QueueAspectApply();
	};
	Console()->Chain("qm_aspect_preset", AspectConchain, this);
	Console()->Chain("qm_aspect_ratio", AspectConchain, this);
}

void CQmAspect::OnStateChange(int NewState, int OldState)
{
	SetForcedAspect();
}

void CQmAspect::QueueAspectApply()
{
	m_QmAspectApplyPending = true;
}

void CQmAspect::SetForcedAspect()
{
	m_QmAspectApplyPending = false;

	// TODO: Fix flashing on windows
	int State = Client()->State();
	bool Force = true;
	float GameScreenAspectOverride = 0.0f;
	if(g_Config.m_QmAllowAnyRes == 0)
		;
	else if(State == CClient::EClientState::STATE_DEMOPLAYBACK)
		Force = false;
	else if(State == CClient::EClientState::STATE_ONLINE && GameClient()->m_GameInfo.m_AllowZoom && !GameClient()->m_Menus.IsActive())
		Force = false;

	if(g_Config.m_QmAspectPreset != 0)
	{
		int AspectRatio = 0;
		switch(g_Config.m_QmAspectPreset)
		{
		case 1: AspectRatio = 125; break;
		case 2: AspectRatio = 133; break;
		case 3: AspectRatio = 150; break;
		case 4: AspectRatio = 178; break;
		case 5: AspectRatio = 233; break;
		case 6: AspectRatio = std::clamp(g_Config.m_QmAspectRatio, 100, 300); break;
		default: AspectRatio = 0; break;
		}

		if(AspectRatio > 0)
			GameScreenAspectOverride = AspectRatio / 100.0f;
	}

	if(const float ReplayAspect = GameClient()->m_DemoCamera.AspectOverride(); ReplayAspect > 0.0f)
		GameScreenAspectOverride = ReplayAspect;
	Graphics()->SetGameScreenAspectOverride(GameScreenAspectOverride);
	Graphics()->SetForcedAspect(Force);
}

void CQmAspect::ApplyPendingAspect()
{
	if(m_QmAspectApplyPending)
	{
		m_QmAspectApplyPending = false;
		SetForcedAspect();
	}
}
