#include "water_hammer_indicator.h"

#include <engine/shared/config.h>

#include <game/client/gameclient.h>

void CQmWaterHammerIndicator::OnReset()
{
	m_Inputs.Reset();
}

void CQmWaterHammerIndicator::OnNewSnapshot()
{
	m_Inputs.OnSnapshot(*GameClient(), Client()->State() == IClient::STATE_ONLINE);
}

void CQmWaterHammerIndicator::OnPreInput(const CNetMsg_Sv_PreInput &Message)
{
	m_Inputs.Update(Message);
}

bool CQmWaterHammerIndicator::IsInPenaltyArea(const vec2 Position) const
{
	return QmIsWaterHammerPenaltyArea(*Collision(), Position);
}

SQmWaterNameplateInputs CQmWaterHammerIndicator::NameplateInputs(int ClientId, bool ShowDirection, bool PlayerLocal) const
{
	const auto Display = SQmWaterInputDisplay::Resolve(g_Config);
	return m_Inputs.Read(*GameClient(), *Client(), g_Config, ClientId, Display.m_Icons, ShowDirection, PlayerLocal);
}

std::optional<ColorRGBA> CQmWaterHammerIndicator::HighlightColor(const int ClientId) const
{
	if(!SQmWaterInputDisplay::Resolve(g_Config).m_ColorSkin)
		return std::nullopt;
	const auto Inputs = m_Inputs.Read(*GameClient(), *Client(), g_Config, ClientId, {true, true}, false, false);
	return Inputs.m_Icons.HighlightColor(g_Config.m_QmWaterHammerColor, g_Config.m_QmWaterHookColor);
}
