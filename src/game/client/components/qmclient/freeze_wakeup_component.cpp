#include "freeze_wakeup_component.h"

#include <base/math.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/client.h>
#include <engine/shared/config.h>

#include <generated/protocol.h>

#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/chat.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>

static constexpr const char *QMCLIENT_FREEZE_WAKEUP_TEXT = "快醒醒!";
static constexpr float QMCLIENT_FREEZE_WAKEUP_POPUP_DURATION = 2.0f;
static constexpr float QMCLIENT_TEXT_POPUP_FONT_SIZE = 30.0f;
static constexpr vec2 QMCLIENT_FREEZE_WAKEUP_POPUP_OFFSET = vec2(34.0f, -78.0f);
static constexpr vec2 QMCLIENT_FREEZE_WAKEUP_POPUP_DRIFT = vec2(18.0f, -16.0f);
static constexpr ColorRGBA QMCLIENT_POPUP_ROLL_COLOR_FROM = ColorRGBA(0.0f, 1.0f, 1.0f, 1.0f);
static constexpr ColorRGBA QMCLIENT_POPUP_ROLL_COLOR_TO = ColorRGBA(1.0f, 0.0f, 1.0f, 1.0f);

namespace
{
	enum class ETextPopupType
	{
		FREEZE_WAKEUP = 0,
		NUM_TYPES,
	};

	struct STextPopupDefinition
	{
		const char *m_pText;
	};

	static constexpr std::array<STextPopupDefinition, (int)ETextPopupType::NUM_TYPES> s_aTextPopupDefinitions = {{
		{QMCLIENT_FREEZE_WAKEUP_TEXT},
	}};

	float TextPopupDuration(int TextType)
	{
		(void)TextType;
		return QMCLIENT_FREEZE_WAKEUP_POPUP_DURATION;
	}
}

EFreezeWakeupType DetectFreezeWakeupType(CGameClient *pGameClient, int ClientId, int SnapshotTick)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return EFreezeWakeupType::NONE;
	SQmHammerHitRecord aHits[MAX_CLIENTS];
	const int NumHits = pGameClient->HammerHitTracker().FindTargetHitsAtTick(
		ClientId,
		SnapshotTick,
		aHits,
		std::size(aHits),
		pGameClient->HammerHitConnectionFilter());
	bool LocalHammer = false;
	for(int HitIndex = 0; HitIndex < NumHits; ++HitIndex)
	{
		const SQmHammerHitRecord &Hit = aHits[HitIndex];
		if(!Hit.m_TargetWoke)
			continue;
		const EQmHammerHitRelation Relation = QmClassifyHammerHitRelation(&Hit, ClientId, pGameClient->m_aLocalIds[0], pGameClient->m_aLocalIds[1]);
		if(Relation == EQmHammerHitRelation::EXTERNAL)
			return EFreezeWakeupType::EXTERNAL_HAMMER;
		if(Relation == EQmHammerHitRelation::SELF || Relation == EQmHammerHitRelation::COUNTERPART)
			LocalHammer = true;
	}
	return LocalHammer ? EFreezeWakeupType::LOCAL_HAMMER : EFreezeWakeupType::NONE;
}

void CQmFreezeWakeup::OnUpdate()
{
	bool RunGameplayTickChecks = false;
	if(Client()->State() == IClient::STATE_ONLINE)
	{
		for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
		{
			if(Dummy == 1 && !Client()->DummyConnected())
				continue;
			const int Tick = Client()->GameTick(Dummy);
			if(m_aLastGameplayLogicTick[Dummy] != Tick)
			{
				m_aLastGameplayLogicTick[Dummy] = Tick;
				RunGameplayTickChecks = true;
			}
		}
	}
	else
	{
		m_aLastGameplayLogicTick[0] = -1;
		m_aLastGameplayLogicTick[1] = -1;
	}

	if(RunGameplayTickChecks)
		CheckFreeze();
}

void CQmFreezeWakeup::OnNewSnapshot()
{
	CheckHammerWakeupActions();
}

void CQmFreezeWakeup::OnStateChange(int NewState, int OldState)
{
	ClearFreezeWakeupPopups();
	m_HammerWakeupActionTracker.Reset();
	if(NewState != IClient::STATE_ONLINE)
	{
		for(int i = 0; i < NUM_DUMMIES; ++i)
		{
			m_aWasInFreeze[i] = false;
			m_aLastFreezeEmoteTime[i] = 0;
		}
	}
	m_aLastGameplayLogicTick[0] = -1;
	m_aLastGameplayLogicTick[1] = -1;
}

void CQmFreezeWakeup::OnWindowResize()
{
	UnloadTextPopupCaches();
}

void CQmFreezeWakeup::OnShutdown()
{
	UnloadTextPopupCaches();
	ClearFreezeWakeupPopups();
}

void CQmFreezeWakeup::CheckFreeze()
{
	if(Client()->State() != IClient::STATE_ONLINE)
		return;
	if(!g_Config.m_QmFreezeChatEnabled || !g_Config.m_QmFreezeChatEmoticon)
		return;

	for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
	{
		// Only check for active dummy
		if(Dummy == 1 && !Client()->DummyConnected())
			continue;

		const int ClientId = GameClient()->m_aLocalIds[Dummy];
		if(ClientId < 0)
			continue;

		const auto &Client = GameClient()->m_aClients[ClientId];
		if(!Client.m_Active)
			continue;

		bool IsInFreeze = Client.m_FreezeEnd != 0;

		// Detect entering freeze (transition from not frozen to frozen)
		if(IsInFreeze && !m_aWasInFreeze[Dummy])
		{
			int64_t Now = time_get();
			int64_t FreqMs = time_freq() / 1000;

			// Send emoticon (with 3 second cooldown)
			if(Now - m_aLastFreezeEmoteTime[Dummy] > 3000 * FreqMs)
			{
				GameClient()->m_Emoticon.Emote(g_Config.m_QmFreezeChatEmoticonId);
				m_aLastFreezeEmoteTime[Dummy] = Now;
			}
		}

		m_aWasInFreeze[Dummy] = IsInFreeze;
	}
}

bool CQmFreezeWakeup::EnsureTextPopupCache(int TextType)
{
	if(TextType < 0 || TextType >= (int)std::size(s_aTextPopupDefinitions))
		return false;

	const bool FontChanged = str_comp(m_aTextPopupFont, g_Config.m_QmCustomFont) != 0;
	if(FontChanged)
		UnloadTextPopupCaches();

	auto &PopupCache = m_aTextPopupCaches[TextType];
	if(PopupCache.m_TextContainerIndex.Valid())
		return true;

	TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
	TextRender()->SetCustomFace(g_Config.m_QmCustomFont);

	const auto &Definition = s_aTextPopupDefinitions[TextType];
	const char *pPopupText = Localize(Definition.m_pText);
	CTextCursor Cursor;
	Cursor.SetPosition(vec2(0.0f, 0.0f));
	Cursor.m_FontSize = QMCLIENT_TEXT_POPUP_FONT_SIZE;
	if(!TextRender()->CreateTextContainer(PopupCache.m_TextContainerIndex, &Cursor, pPopupText))
		return false;

	if(PopupCache.m_TextContainerIndex.Valid())
	{
		const STextBoundingBox BoundingBox = TextRender()->GetBoundingBoxTextContainer(PopupCache.m_TextContainerIndex);
		PopupCache.m_TextSize = vec2(BoundingBox.m_W, BoundingBox.m_H);
		str_copy(m_aTextPopupFont, g_Config.m_QmCustomFont, sizeof(m_aTextPopupFont));
	}
	return PopupCache.m_TextContainerIndex.Valid();
}

void CQmFreezeWakeup::UnloadTextPopupCaches()
{
	for(auto &PopupCache : m_aTextPopupCaches)
	{
		TextRender()->DeleteTextContainer(PopupCache.m_TextContainerIndex);
		PopupCache.m_TextSize = vec2(0.0f, 0.0f);
	}
	m_aTextPopupFont[0] = '\0';
}

void CQmFreezeWakeup::ClearFreezeWakeupPopups()
{
	for(auto &Popup : m_aFreezeWakeupPopups)
		Popup = {};
}

bool CQmFreezeWakeup::AddTextPopup(int AnchorClientId, int TextType, bool UseRollingColor, ColorRGBA Color)
{
	if(AnchorClientId < 0 || AnchorClientId >= MAX_CLIENTS)
		return false;

	if(!GameClient()->m_aClients[AnchorClientId].m_Active || !GameClient()->m_Snap.m_aCharacters[AnchorClientId].m_Active)
		return false;

	if(!EnsureTextPopupCache(TextType))
		return false;

	const float Now = LocalTime();
	int PopupIndex = -1;
	float OldestStartTime = Now;
	for(int i = 0; i < FREEZE_WAKEUP_POPUP_MAX; ++i)
	{
		const auto &Popup = m_aFreezeWakeupPopups[i];
		if(!Popup.m_Active || Now - Popup.m_StartTime >= TextPopupDuration(Popup.m_TextType))
		{
			PopupIndex = i;
			break;
		}

		if(PopupIndex < 0 || Popup.m_StartTime < OldestStartTime)
		{
			PopupIndex = i;
			OldestStartTime = Popup.m_StartTime;
		}
	}

	if(PopupIndex < 0)
		return false;

	auto &Popup = m_aFreezeWakeupPopups[PopupIndex];
	Popup = {};
	Popup.m_Active = true;
	Popup.m_AnchorClientId = AnchorClientId;
	Popup.m_TextType = TextType;
	Popup.m_StartTime = Now;
	Popup.m_HorizontalSign = std::rand() % 2 == 0 ? -1.0f : 1.0f;
	Popup.m_ColorPhase = ((float)std::rand() / (float)RAND_MAX) * 2.0f * pi;
	Popup.m_UseRollingColor = UseRollingColor;
	Popup.m_Color = Color;
	return true;
}

void CQmFreezeWakeup::AddFreezeWakeupPopup(int WokenDummy)
{
	const int AnchorDummy = WokenDummy ^ 1;
	const int AnchorClientId = GameClient()->m_aLocalIds[AnchorDummy];
	AddTextPopup(AnchorClientId, (int)ETextPopupType::FREEZE_WAKEUP, true, ui_token::color::NEUTRAL_WHITE);
}

void CQmFreezeWakeup::CheckHammerWakeupActions()
{
	if(Client()->State() != IClient::STATE_ONLINE)
		return;

	if(!g_Config.m_QmFreezeWakeupPopup)
	{
		for(auto &Popup : m_aFreezeWakeupPopups)
		{
			if(Popup.m_Active && Popup.m_TextType == (int)ETextPopupType::FREEZE_WAKEUP)
				Popup.m_Active = false;
		}
	}

	SQmHammerWakeupDecisionInput Input;
	Input.m_ActiveConnection = g_Config.m_ClDummy;
	Input.m_ChatActive = GameClient()->m_Chat.IsActive();
	Input.m_ShowPopup = g_Config.m_QmFreezeWakeupPopup != 0;
	Input.m_AutoUnspec = g_Config.m_QmAutoUnspecOnUnfreeze != 0;
	Input.m_AutoUnspecBoth = g_Config.m_QmAutoUnspecBothOnUnfreeze != 0;
	Input.m_AutoSwitch = g_Config.m_QmAutoSwitchOnUnfreeze != 0 && Client()->DummyConnected();
	Input.m_AutoCloseChat = g_Config.m_QmAutoCloseChatOnUnfreeze != 0;
	const int SnapshotTick = Client()->GameTick(Input.m_ActiveConnection);

	for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
	{
		if(Dummy == 1 && !Client()->DummyConnected())
			continue;

		const int ClientId = GameClient()->m_aLocalIds[Dummy];
		if(ClientId < 0 || ClientId >= MAX_CLIENTS)
			continue;
		const auto &ClientData = GameClient()->m_aClients[ClientId];
		Input.m_aSpectating[Dummy] = ClientData.m_Paused || ClientData.m_Spec ||
					     (Dummy == Input.m_ActiveConnection && GameClient()->m_Snap.m_SpecInfo.m_Active);
		const auto &Character = GameClient()->m_Snap.m_aCharacters[ClientId];
		if(!Character.m_HasExtendedData || Character.m_pPrevExtendedData == nullptr)
			continue;
		Input.m_aWasInFreeze[Dummy] = Character.m_pPrevExtendedData->m_FreezeEnd != 0;
		Input.m_aInFreeze[Dummy] = Character.m_ExtendedData.m_FreezeEnd != 0;
		Input.m_aExternalHammerWakeup[Dummy] = Input.m_aWasInFreeze[Dummy] && !Input.m_aInFreeze[Dummy] &&
						       DetectFreezeWakeupType(GameClient(), ClientId, SnapshotTick) == EFreezeWakeupType::EXTERNAL_HAMMER;
	}

	const SQmHammerWakeupDecision Decision = m_HammerWakeupActionTracker.Decide(Input, SnapshotTick);
	for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
	{
		if(Decision.m_aShowPopup[Dummy])
			AddFreezeWakeupPopup(Dummy);
	}

	for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
	{
		if(!Decision.m_aUnspec[Dummy])
			continue;
		if(Client()->IsSixup())
		{
			protocol7::CNetMsg_Cl_Say Msg;
			Msg.m_Mode = protocol7::CHAT_ALL;
			Msg.m_Target = -1;
			Msg.m_pMessage = "/spec";
			Client()->SendPackMsg(Dummy, &Msg, MSGFLAG_VITAL, true);
		}
		else
		{
			CNetMsg_Cl_Say Msg;
			Msg.m_Team = 0;
			Msg.m_pMessage = "/spec";
			Client()->SendPackMsg(Dummy, &Msg, MSGFLAG_VITAL);
		}
	}

	if(Decision.m_CloseChat)
	{
		GameClient()->m_Chat.SaveDraft();
		GameClient()->m_Chat.DisableMode();
	}

	if(Decision.m_SwitchToConnection >= 0)
	{
		char aCommand[16];
		str_format(aCommand, sizeof(aCommand), "cl_dummy %d", Decision.m_SwitchToConnection);
		Console()->ExecuteLine(aCommand);
	}
}

bool CQmFreezeWakeup::HasFreezeWakeupPopups() const
{
	const float Now = LocalTime();
	for(const auto &Popup : m_aFreezeWakeupPopups)
	{
		if(Popup.m_Active && Now - Popup.m_StartTime < TextPopupDuration(Popup.m_TextType))
			return true;
	}
	return false;
}

void CQmFreezeWakeup::RenderFreezeWakeupPopups()
{
	if(!HasFreezeWakeupPopups())
		return;

	const float Now = LocalTime();
	for(auto &Popup : m_aFreezeWakeupPopups)
	{
		if(!Popup.m_Active)
			continue;

		const float Elapsed = Now - Popup.m_StartTime;
		const float PopupDuration = TextPopupDuration(Popup.m_TextType);
		if(Elapsed >= PopupDuration)
		{
			Popup.m_Active = false;
			continue;
		}

		if(Popup.m_AnchorClientId < 0 || Popup.m_AnchorClientId >= MAX_CLIENTS ||
			!GameClient()->m_aClients[Popup.m_AnchorClientId].m_Active ||
			!GameClient()->m_Snap.m_aCharacters[Popup.m_AnchorClientId].m_Active)
		{
			Popup.m_Active = false;
			continue;
		}

		if(!EnsureTextPopupCache(Popup.m_TextType))
		{
			Popup.m_Active = false;
			continue;
		}

		const auto &PopupCache = m_aTextPopupCaches[Popup.m_TextType];
		const float Progress = std::clamp(Elapsed / PopupDuration, 0.0f, 1.0f);
		const float PopIn = std::clamp(Elapsed / 0.12f, 0.0f, 1.0f);
		const float FadeOut = (1.0f - std::clamp((Progress - 0.7f) / 0.3f, 0.0f, 1.0f)) * GameClient()->OtherTeamAlpha(Popup.m_AnchorClientId);
		const float Rise = (1.0f - PopIn) * 6.0f;
		const vec2 AnchorPos = GameClient()->m_aClients[Popup.m_AnchorClientId].m_RenderPos +
				       vec2(QMCLIENT_FREEZE_WAKEUP_POPUP_OFFSET.x * Popup.m_HorizontalSign, QMCLIENT_FREEZE_WAKEUP_POPUP_OFFSET.y) +
				       vec2(QMCLIENT_FREEZE_WAKEUP_POPUP_DRIFT.x * Popup.m_HorizontalSign, QMCLIENT_FREEZE_WAKEUP_POPUP_DRIFT.y) * Progress;
		const vec2 Pos =
			Popup.m_HorizontalSign < 0.0f ?
				vec2(AnchorPos.x - PopupCache.m_TextSize.x, AnchorPos.y - Rise) :
				vec2(AnchorPos.x, AnchorPos.y - Rise);

		ColorRGBA PopupColor = Popup.m_Color;
		if(Popup.m_UseRollingColor)
		{
			const float RollAmount = 0.5f + 0.5f * std::sin(Elapsed * 6.0f + Popup.m_ColorPhase);
			PopupColor = ColorRGBA(
				QMCLIENT_POPUP_ROLL_COLOR_FROM.r + (QMCLIENT_POPUP_ROLL_COLOR_TO.r - QMCLIENT_POPUP_ROLL_COLOR_FROM.r) * RollAmount,
				QMCLIENT_POPUP_ROLL_COLOR_FROM.g + (QMCLIENT_POPUP_ROLL_COLOR_TO.g - QMCLIENT_POPUP_ROLL_COLOR_FROM.g) * RollAmount,
				QMCLIENT_POPUP_ROLL_COLOR_FROM.b + (QMCLIENT_POPUP_ROLL_COLOR_TO.b - QMCLIENT_POPUP_ROLL_COLOR_FROM.b) * RollAmount,
				1.0f);
		}

		ColorRGBA OutlineColor = TextRender()->DefaultTextOutlineColor();
		OutlineColor.a *= FadeOut;
		TextRender()->RenderTextContainer(PopupCache.m_TextContainerIndex, ui_token::color::NEUTRAL_BLACK.WithMultipliedAlpha(0.32f * FadeOut), ui_token::color::COLOR_TRANSPARENT, Pos.x + 2.0f, Pos.y + 2.0f);
		TextRender()->RenderTextContainer(PopupCache.m_TextContainerIndex, PopupColor.WithAlpha(FadeOut), OutlineColor, Pos.x, Pos.y);
	}
}
