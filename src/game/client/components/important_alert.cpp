/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "important_alert.h"

#include <base/log.h>
#include <base/str.h>
#include <base/time.h>

#include <engine/client.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <generated/protocol.h>

#include <game/client/components/menus.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

#include <algorithm>

inline constexpr LOG_COLOR IMPORTANT_ALERT_COLOR{255, 0, 0};
inline constexpr float MINIMUM_ACTIVE_SECONDS = 5.0f;

void CImportantAlert::OnReset()
{
	m_Active = false;
	SetRenderActive(false);
	m_DismissTouchRect.reset();
	DeleteTextContainers();
}

void CImportantAlert::OnWindowResize()
{
	m_DismissTouchRect.reset();
	DeleteTextContainers();
}

void CImportantAlert::OnRender()
{
	if(!m_Active)
	{
		return;
	}
	if(m_FadeOutSince >= 0.0f && Client()->GlobalTime() - m_FadeOutSince >= 1.0f)
	{
		OnReset();
		return;
	}
	if(!IsActive())
	{
		m_DismissTouchRect.reset();
		return;
	}
	RenderImportantAlert();
}

void CImportantAlert::DeleteTextContainers()
{
	TextRender()->DeleteTextContainer(m_TitleTextContainerIndex);
	TextRender()->DeleteTextContainer(m_MessageTextContainerIndex);
	TextRender()->DeleteTextContainer(m_CloseHintTextContainerIndex);
}

void CImportantAlert::RenderImportantAlert()
{
	const float Seconds = SecondsActive();

	const float Height = 300.0f;
	const float Width = Height * Graphics()->ScreenAspect();
	Graphics()->MapScreen(0.0f, 0.0f, Width, Height);

	const float TitleFontSize = 20.0f;
	const float MessageFontSize = 16.0f;
	const float CloseHintFontSize = 6.0f;
	const float Alpha = m_FadeOutSince >= 0.0f ? 1.0f - (Client()->GlobalTime() - m_FadeOutSince) : 1.0f;

	if(!m_TitleTextContainerIndex.Valid())
	{
		CTextCursor Cursor;
		Cursor.m_FontSize = TitleFontSize;
		Cursor.m_LineWidth = Width;
		TextRender()->CreateTextContainer(m_TitleTextContainerIndex, &Cursor, m_aTitleText);
	}
	if(m_TitleTextContainerIndex.Valid())
	{
		TextRender()->RenderTextContainer(m_TitleTextContainerIndex,
			ColorRGBA(1.0f, 0.0f, 0.0f, Alpha),
			TextRender()->DefaultTextOutlineColor().WithMultipliedAlpha(Alpha),
			Width / 2.0f - TextRender()->GetBoundingBoxTextContainer(m_TitleTextContainerIndex).m_W / 2.0f,
			40.0f);
	}

	if(!m_MessageTextContainerIndex.Valid())
	{
		CTextCursor Cursor;
		Cursor.m_FontSize = MessageFontSize;
		Cursor.m_LineWidth = Width;
		TextRender()->CreateTextContainer(m_MessageTextContainerIndex, &Cursor, m_aMessageText);
	}
	if(m_MessageTextContainerIndex.Valid())
	{
		TextRender()->RenderTextContainer(m_MessageTextContainerIndex,
			TextRender()->DefaultTextColor().WithMultipliedAlpha(Alpha),
			TextRender()->DefaultTextOutlineColor().WithMultipliedAlpha(Alpha),
			Width / 2.0f - TextRender()->GetBoundingBoxTextContainer(m_MessageTextContainerIndex).m_W / 2.0f, 40.0f + TitleFontSize + 10.0f);
	}

	if(Seconds > MINIMUM_ACTIVE_SECONDS)
	{
		const bool TouchActive = g_Config.m_ClTouchControls != 0;
		if(m_CloseHintTextContainerIndex.Valid() && m_CloseHintShownForTouch != TouchActive)
			TextRender()->DeleteTextContainer(m_CloseHintTextContainerIndex);
		if(!m_CloseHintTextContainerIndex.Valid())
		{
			CTextCursor Cursor;
			Cursor.m_FontSize = CloseHintFontSize;
			Cursor.m_LineWidth = Width;
			TextRender()->CreateTextContainer(m_CloseHintTextContainerIndex, &Cursor,
				TouchActive ? Localize("Tap to dismiss…", "Important alert message") : Localize("Press Esc or Tab to dismiss…", "Important alert message"));
			m_CloseHintShownForTouch = TouchActive;
		}
		if(m_CloseHintTextContainerIndex.Valid())
		{
			const float CloseHintAlpha = Seconds < (MINIMUM_ACTIVE_SECONDS + 1.0f) ? (Seconds - MINIMUM_ACTIVE_SECONDS) : 1.0f;
			TextRender()->RenderTextContainer(m_CloseHintTextContainerIndex,
				TextRender()->DefaultTextColor().WithMultipliedAlpha(Alpha * CloseHintAlpha),
				TextRender()->DefaultTextOutlineColor().WithMultipliedAlpha(Alpha * CloseHintAlpha),
				Width / 2.0f - TextRender()->GetBoundingBoxTextContainer(m_CloseHintTextContainerIndex).m_W / 2.0f, 40.0f - CloseHintFontSize - 2.0f);
		}
		if(TouchActive)
		{
			const float TouchPadding = 10.0f;
			float TextWidth = 0.0f;
			float TextBottom = 40.0f;
			if(m_TitleTextContainerIndex.Valid())
			{
				const STextBoundingBox BoundingBox = TextRender()->GetBoundingBoxTextContainer(m_TitleTextContainerIndex);
				TextWidth = BoundingBox.m_W;
				TextBottom = 40.0f + BoundingBox.m_H;
			}
			if(m_MessageTextContainerIndex.Valid())
			{
				const STextBoundingBox BoundingBox = TextRender()->GetBoundingBoxTextContainer(m_MessageTextContainerIndex);
				TextWidth = std::max(TextWidth, BoundingBox.m_W);
				TextBottom = 40.0f + TitleFontSize + 10.0f + BoundingBox.m_H;
			}
			m_DismissTouchRect = CUIRect{
				(Width / 2.0f - TextWidth / 2.0f - TouchPadding) / Width,
				(40.0f - CloseHintFontSize - 2.0f - TouchPadding) / Height,
				(TextWidth + 2.0f * TouchPadding) / Width,
				(TextBottom - (40.0f - CloseHintFontSize - 2.0f) + 2.0f * TouchPadding) / Height};
		}
	}
}

void CImportantAlert::DoImportantAlert(const char *pTitle, const char *pLogGroup, const char *pMessage)
{
	str_copy(m_aTitleText, pTitle);
	str_copy(m_aMessageText, pMessage);
	m_Active = true;
	SetRenderActive(true);
	m_ActiveSince = Client()->GlobalTime();
	m_ActiveSinceNanos = time_get_nanoseconds();
	m_FadeOutSince = -1.0f;
	m_DismissTouchRect.reset();
	DeleteTextContainers();

	char aLine[sizeof(m_aMessageText)];
	while((pMessage = str_next_token(pMessage, "\n", aLine, sizeof(aLine))))
	{
		const int ChunkLength = str_length(aLine);
		const int CompleteLength = str_utf8_fix_truncation(aLine);
		if(CompleteLength > 0)
		{
			// 下一段从被截断的字符开始，保留完整的 UTF-8 字符。
			pMessage -= ChunkLength - CompleteLength;
			log_info_color(IMPORTANT_ALERT_COLOR, pLogGroup, "%s", aLine);
		}
	}

	if(Client()->State() != IClient::STATE_DEMOPLAYBACK)
	{
		Client()->Notify(m_aTitleText, m_aMessageText);
	}
}

float CImportantAlert::SecondsActive() const
{
	return Client()->GlobalTime() - m_ActiveSince;
}

void CImportantAlert::OnMessage(int MsgType, void *pRawMsg)
{
	if(MsgType == NETMSGTYPE_SV_SERVERALERT)
	{
		const CNetMsg_Sv_ServerAlert *pMsg = static_cast<const CNetMsg_Sv_ServerAlert *>(pRawMsg);
		DoImportantAlert(Localize("Server alert"), "server_alert", pMsg->m_pMessage);
	}
	else if(MsgType == NETMSGTYPE_SV_MODERATORALERT)
	{
		const CNetMsg_Sv_ModeratorAlert *pMsg = static_cast<const CNetMsg_Sv_ModeratorAlert *>(pRawMsg);
		DoImportantAlert(Localize("Moderator alert"), "moderator_alert", pMsg->m_pMessage);
	}
}

bool CImportantAlert::OnInput(const IInput::CEvent &Event)
{
	if(IsActive() &&
		!GameClient()->m_Menus.IsActive() &&
		SecondsActive() >= MINIMUM_ACTIVE_SECONDS &&
		m_FadeOutSince < 0.0f &&
		(Event.m_Flags & IInput::FLAG_PRESS) != 0 &&
		(Event.m_Flags & IInput::FLAG_REPEAT) == 0 &&
		(Event.m_Key == KEY_ESCAPE || Event.m_Key == KEY_TAB))
	{
		m_FadeOutSince = Client()->GlobalTime();
		return true;
	}
	return false;
}

bool CImportantAlert::OnTouchState(std::vector<IInput::CTouchFingerState> &vTouchFingerStates)
{
	if(m_DismissTouchFinger.has_value())
	{
		const auto DismissFingerState = std::find_if(vTouchFingerStates.begin(), vTouchFingerStates.end(), [&](const IInput::CTouchFingerState &State) {
			return State.m_Finger == *m_DismissTouchFinger;
		});
		if(DismissFingerState == vTouchFingerStates.end())
			m_DismissTouchFinger.reset();
		else
			vTouchFingerStates.erase(DismissFingerState);
	}

	if(!g_Config.m_ClTouchControls ||
		!IsActive() ||
		SecondsActive() < MINIMUM_ACTIVE_SECONDS ||
		m_FadeOutSince >= 0.0f ||
		GameClient()->m_Chat.IsActive() ||
		GameClient()->m_GameConsole.IsActive() ||
		GameClient()->m_Menus.IsActive() ||
		GameClient()->m_Emoticon.IsActive() ||
		GameClient()->m_Spectator.IsActive() ||
		!m_DismissTouchRect.has_value())
	{
		return false;
	}

	const auto DismissFinger = std::find_if(vTouchFingerStates.begin(), vTouchFingerStates.end(), [&](const IInput::CTouchFingerState &State) {
		return State.m_PressTime > m_ActiveSinceNanos && m_DismissTouchRect->Inside(State.m_Position);
	});
	if(DismissFinger == vTouchFingerStates.end())
		return false;

	m_FadeOutSince = Client()->GlobalTime();
	m_DismissTouchFinger = DismissFinger->m_Finger;
	vTouchFingerStates.erase(DismissFinger);
	return false;
}

bool CImportantAlert::IsActive() const
{
	if(!m_Active || (Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK))
	{
		return false;
	}
#if defined(CONF_VIDEORECORDER)
	if(IVideo::Current() && !g_Config.m_ClVideoShowImportantAlerts)
	{
		return false;
	}
#endif
	return true;
}
