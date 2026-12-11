/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "voting.h"

#include <base/system.h>
#include <base/time.h>

#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <generated/protocol.h>

#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiProgressRing.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/qmclient/modes.h>
#include <game/client/components/qmclient/vote_map_library.h>
#include <game/client/components/qmclient/voting_hud.h>
#include <game/client/components/scoreboard.h>
#include <game/client/components/sounds.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

namespace
{
	// 完整面板与旧版紧凑条共用同一份界面表面色，避免两档投票 HUD 漂成两套配色。
	ColorRGBA VoteHudSurface(float Alpha)
	{
		return ResolveConfiguredInterfaceSurface(Alpha, ui_token::panel::SURFACE_COLOR_SCALE);
	}
}

void CVoting::ConCallvote(IConsole::IResult *pResult, void *pUserData)
{
	CVoting *pSelf = (CVoting *)pUserData;
	pSelf->Callvote(pResult->GetString(0), pResult->GetString(1), pResult->NumArguments() > 2 ? pResult->GetString(2) : "");
}

void CVoting::ConVote(IConsole::IResult *pResult, void *pUserData)
{
	CVoting *pSelf = (CVoting *)pUserData;
	if(str_comp_nocase(pResult->GetString(0), "yes") == 0)
		pSelf->Vote(1);
	else if(str_comp_nocase(pResult->GetString(0), "no") == 0)
		pSelf->Vote(-1);
}

void CVoting::Callvote(const char *pType, const char *pValue, const char *pReason)
{
	if(Client()->IsSixup())
	{
		protocol7::CNetMsg_Cl_CallVote Msg;
		Msg.m_pType = pType;
		Msg.m_pValue = pValue;
		Msg.m_pReason = pReason;
		Msg.m_Force = false;
		Client()->SendPackMsgActive(&Msg, MSGFLAG_VITAL, true);
		return;
	}
	CNetMsg_Cl_CallVote Msg = {nullptr};
	Msg.m_pType = pType;
	Msg.m_pValue = pValue;
	Msg.m_pReason = pReason;
	Client()->SendPackMsgActive(&Msg, MSGFLAG_VITAL);
}

void CVoting::CallvoteSpectate(int ClientId, const char *pReason, bool ForceVote)
{
	if(ForceVote)
	{
		char aBuf[128];
		str_format(aBuf, sizeof(aBuf), "set_team %d -1", ClientId);
		Client()->Rcon(aBuf);
	}
	else
	{
		char aBuf[32];
		str_format(aBuf, sizeof(aBuf), "%d", ClientId);
		Callvote("spectate", aBuf, pReason);
	}
}

void CVoting::CallvoteKick(int ClientId, const char *pReason, bool ForceVote)
{
	if(ForceVote)
	{
		char aBuf[128];
		str_format(aBuf, sizeof(aBuf), "force_vote kick %d %s", ClientId, pReason);
		Client()->Rcon(aBuf);
	}
	else
	{
		char aBuf[32];
		str_format(aBuf, sizeof(aBuf), "%d", ClientId);
		Callvote("kick", aBuf, pReason);
	}
}

void CVoting::CallvoteOption(int OptionId, const char *pReason, bool ForceVote)
{
	CVoteOptionClient *pOption = m_pFirst;
	while(pOption && OptionId >= 0)
	{
		if(OptionId == 0)
		{
			if(ForceVote)
			{
				char aBuf[128] = "force_vote option \"";
				char *pDst = aBuf + str_length(aBuf);
				str_escape(&pDst, pOption->m_aDescription, aBuf + sizeof(aBuf));
				str_append(aBuf, "\" \"");
				pDst = aBuf + str_length(aBuf);
				str_escape(&pDst, pReason, aBuf + sizeof(aBuf));
				str_append(aBuf, "\"");
				Client()->Rcon(aBuf);
			}
			else
			{
				Callvote("option", pOption->m_aDescription, pReason);
			}
			break;
		}

		OptionId--;
		pOption = pOption->m_pNext;
	}
}

void CVoting::RemovevoteOption(int OptionId)
{
	CVoteOptionClient *pOption = m_pFirst;
	while(pOption && OptionId >= 0)
	{
		if(OptionId == 0)
		{
			char aBuf[128] = "remove_vote \"";
			char *pDst = aBuf + str_length(aBuf);
			str_escape(&pDst, pOption->m_aDescription, aBuf + sizeof(aBuf));
			str_append(aBuf, "\"");
			Client()->Rcon(aBuf);
			break;
		}

		OptionId--;
		pOption = pOption->m_pNext;
	}
}

void CVoting::AddvoteOption(const char *pDescription, const char *pCommand)
{
	char aBuf[128] = "add_vote \"";
	char *pDst = aBuf + str_length(aBuf);
	str_escape(&pDst, pDescription, aBuf + sizeof(aBuf));
	str_append(aBuf, "\" \"");
	pDst = aBuf + str_length(aBuf);
	str_escape(&pDst, pCommand, aBuf + sizeof(aBuf));
	str_append(aBuf, "\"");
	Client()->Rcon(aBuf);
}

void CVoting::Vote(int v)
{
	CNetMsg_Cl_Vote Msg = {v};
	Client()->SendPackMsgActive(&Msg, MSGFLAG_VITAL);
}

int CVoting::SecondsLeft() const
{
	return (m_Closetime - time()) / time_freq();
}

CVoting::CVoting()
{
	ClearOptions();
	CVoting::OnReset();
	ClearUnfinishedMapVoteChain();
}

int CVoting::FindMapVoteOptionIndex(const char *pMapName) const
{
	return QmVoteMaps::FindOption(m_pFirst, pMapName);
}

int CVoting::FindTypeVoteOptionIndex(const char *pTypeKey, const char *pTypeLabel) const
{
	if(!pTypeKey || pTypeKey[0] == '\0')
		return -1;

	int i = 0;
	for(const CVoteOptionClient *pOption = m_pFirst; pOption; pOption = pOption->m_pNext, ++i)
	{
		// 地图选项不是分类切换项，先跳到下一项，避免把地图名里的分类词当成入口。
		QmVoteMaps::SMap Map;
		if(QmVoteMaps::ParseVoteMap(pOption->m_aDescription, Map))
			continue;
		if(QmVoteMaps::TypeVoteOptionMatches(pOption->m_aDescription, pTypeKey, pTypeLabel))
			return i;
	}
	return -1;
}

bool CVoting::MatchTypeVoteDescription(const char *pDescription) const
{
	if(!pDescription || m_aPendingTypeKey[0] == '\0')
		return false;
	QmVoteMaps::SMap Map;
	if(QmVoteMaps::ParseVoteMap(pDescription, Map))
		return false;
	return QmVoteMaps::TypeVoteOptionMatches(pDescription, m_aPendingTypeKey, m_aPendingTypeLabel);
}

bool CVoting::TryCallPendingMapVote()
{
	if(!m_PendingMapVoteReady || m_aPendingMap[0] == '\0')
		return false;
	if(!GameClient()->ClientStateOnline() || IsVoting() || IsReceivingOptions())
		return false;

	const int MapOptionIndex = FindMapVoteOptionIndex(m_aPendingMap);
	if(MapOptionIndex < 0)
		return false;

	CallvoteOption(MapOptionIndex, m_aPendingMapReason);
	ClearUnfinishedMapVoteChain();
	return true;
}

CVoting::EUnfinishedMapVoteAction CVoting::StartUnfinishedMapVoteChain(const char *pMapName, const char *pTypeKey, const char *pTypeLabel, const char *pReason)
{
	ClearUnfinishedMapVoteChain();
	if(!pMapName || pMapName[0] == '\0')
		return EUnfinishedMapVoteAction::NO_OPTION;

	const int MapOptionIndex = FindMapVoteOptionIndex(pMapName);
	if(MapOptionIndex >= 0)
	{
		CallvoteOption(MapOptionIndex, pReason);
		return EUnfinishedMapVoteAction::MAP_VOTE_SENT;
	}

	const int TypeOptionIndex = FindTypeVoteOptionIndex(pTypeKey, pTypeLabel);
	if(TypeOptionIndex >= 0)
	{
		str_copy(m_aPendingMap, pMapName, sizeof(m_aPendingMap));
		str_copy(m_aPendingTypeKey, pTypeKey ? pTypeKey : "", sizeof(m_aPendingTypeKey));
		str_copy(m_aPendingTypeLabel, pTypeLabel ? pTypeLabel : "", sizeof(m_aPendingTypeLabel));
		str_copy(m_aPendingMapReason, pReason);
		m_PendingTypeVoteActive = false;
		m_PendingMapVoteReady = false;
		CallvoteOption(TypeOptionIndex, pReason);
		return EUnfinishedMapVoteAction::TYPE_VOTE_SENT;
	}

	return EUnfinishedMapVoteAction::NO_OPTION;
}

void CVoting::ClearUnfinishedMapVoteChain()
{
	m_aPendingMap[0] = '\0';
	m_aPendingTypeKey[0] = '\0';
	m_aPendingTypeLabel[0] = '\0';
	m_aPendingMapReason[0] = '\0';
	m_PendingTypeVoteActive = false;
	m_PendingMapVoteReady = false;
}

void CVoting::OnVoteResult(EVoteResult Result)
{
	if(m_aPendingMap[0] == '\0')
		return;

	if(!m_PendingTypeVoteActive)
	{
		ClearUnfinishedMapVoteChain();
		return;
	}

	m_PendingTypeVoteActive = false;
	if(Result == EVoteResult::PASS)
	{
		m_PendingMapVoteReady = true;
		TryCallPendingMapVote();
	}
	else
	{
		ClearUnfinishedMapVoteChain();
	}
}

void CVoting::AddOption(const char *pDescription)
{
	if(m_NumVoteOptions == MAX_VOTE_OPTIONS)
		return;

	CVoteOptionClient *pOption;
	if(m_pRecycleFirst)
	{
		pOption = m_pRecycleFirst;
		m_pRecycleFirst = m_pRecycleFirst->m_pNext;
		if(m_pRecycleFirst)
			m_pRecycleFirst->m_pPrev = nullptr;
		else
			m_pRecycleLast = nullptr;
	}
	else
	{
		try
		{
			pOption = m_Heap.Allocate<CVoteOptionClient>();
		}
		catch(...)
		{
			return;
		}
	}

	pOption->m_pNext = nullptr;
	pOption->m_pPrev = m_pLast;
	if(pOption->m_pPrev)
		pOption->m_pPrev->m_pNext = pOption;
	m_pLast = pOption;
	if(!m_pFirst)
		m_pFirst = pOption;

	str_copy(pOption->m_aDescription, pDescription);
	++m_NumVoteOptions;
	++m_OptionsRevision;
	m_OptionBatch.RecordProgress(time_get_nanoseconds());

	if(m_PendingMapVoteReady)
		TryCallPendingMapVote();
}

void CVoting::RemoveOption(const char *pDescription)
{
	for(CVoteOptionClient *pOption = m_pFirst; pOption; pOption = pOption->m_pNext)
	{
		if(str_comp(pOption->m_aDescription, pDescription) == 0)
		{
			// remove it from the list
			if(m_pFirst == pOption)
				m_pFirst = m_pFirst->m_pNext;
			if(m_pLast == pOption)
				m_pLast = m_pLast->m_pPrev;
			if(pOption->m_pPrev)
				pOption->m_pPrev->m_pNext = pOption->m_pNext;
			if(pOption->m_pNext)
				pOption->m_pNext->m_pPrev = pOption->m_pPrev;
			--m_NumVoteOptions;
			++m_OptionsRevision;

			// add it to recycle list
			pOption->m_pNext = nullptr;
			pOption->m_pPrev = m_pRecycleLast;
			if(pOption->m_pPrev)
				pOption->m_pPrev->m_pNext = pOption;
			m_pRecycleLast = pOption;
			if(!m_pRecycleFirst)
				m_pRecycleFirst = pOption;

			break;
		}
	}
}

void CVoting::ClearOptions()
{
	m_OptionBatch.Reset();
	++m_OptionsRevision;
	m_Heap.Reset();

	m_NumVoteOptions = 0;
	m_pFirst = nullptr;
	m_pLast = nullptr;

	m_pRecycleFirst = nullptr;
	m_pRecycleLast = nullptr;
}

CQmVoteOptionBatch::EStatus CVoting::OptionBatchStatus() const
{
	return m_OptionBatch.Status(time_get_nanoseconds());
}

void CVoting::OnReset()
{
	m_Opentime = m_Closetime = 0;
	m_aDescription[0] = '\0';
	m_aReason[0] = '\0';
	m_Yes = m_No = m_Pass = m_Total = 0;
	m_Voted = 0;
	if(!GameClient() || !GameClient()->ClientStateOnline())
		m_OptionBatch.Reset();
	ResetScoreboardVoteInteraction();

	// 同服切分类可能重载地图；断开或连接到新服时才丢弃后续投票。
	if(GameClient() && (!Client() || Client()->State() < IClient::STATE_LOADING || Client()->State() == IClient::STATE_DEMOPLAYBACK))
		ClearUnfinishedMapVoteChain();
}

void CVoting::OnStateChange(int NewState, int)
{
	if(NewState == IClient::STATE_ONLINE)
		TryCallPendingMapVote();
	else if(NewState < IClient::STATE_LOADING || NewState == IClient::STATE_DEMOPLAYBACK)
		ClearUnfinishedMapVoteChain();
}

void CVoting::OnConsoleInit()
{
	Console()->Register("callvote", "s['kick'|'spectate'|'option'] s[id|option text] ?r[reason]", CFGFLAG_CLIENT, ConCallvote, this, "Call vote");
	Console()->Register("vote", "r['yes'|'no']", CFGFLAG_CLIENT, ConVote, this, "Vote yes/no");
}

void CVoting::OnMessage(int MsgType, void *pRawMsg)
{
	if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
		return;

	if(MsgType == NETMSGTYPE_SV_VOTESET)
	{
		CNetMsg_Sv_VoteSet *pMsg = (CNetMsg_Sv_VoteSet *)pRawMsg;
		OnReset();
		if(pMsg->m_Timeout)
		{
			str_copy(m_aDescription, pMsg->m_pDescription);
			str_copy(m_aReason, pMsg->m_pReason);
			m_Opentime = time();
			m_Closetime = time() + time_freq() * pMsg->m_Timeout;
			if(MatchTypeVoteDescription(pMsg->m_pDescription))
				m_PendingTypeVoteActive = true;

			if(Client()->RconAuthed())
			{
				char aDescription[VOTE_DESC_LENGTH];
				char aReason[VOTE_REASON_LENGTH];
				GameClient()->FormatStreamerVoteText(m_aDescription, aDescription, sizeof(aDescription));
				GameClient()->FormatStreamerVoteText(m_aReason, aReason, sizeof(aReason));
				char aBuf[512];
				str_format(aBuf, sizeof(aBuf), "%s (%s)", aDescription, aReason);
				Client()->Notify("DDNet Vote", aBuf);
				GameClient()->m_Sounds.Play(CSounds::CHN_GUI, SOUND_CHAT_HIGHLIGHT, 1.0f);
			}
		}
		else
			TryCallPendingMapVote();
	}
	else if(MsgType == NETMSGTYPE_SV_CHAT && !Client()->IsSixup() && m_aPendingMap[0] != '\0')
	{
		const auto *pMsg = static_cast<const CNetMsg_Sv_Chat *>(pRawMsg);
		switch(QmVoteMaps::ServerVoteResult(pMsg->m_ClientId, pMsg->m_Team, pMsg->m_pMessage))
		{
		case QmVoteMaps::EVoteResult::PASS: OnVoteResult(EVoteResult::PASS); break;
		case QmVoteMaps::EVoteResult::FAIL: OnVoteResult(EVoteResult::FAIL); break;
		case QmVoteMaps::EVoteResult::ABORT: OnVoteResult(EVoteResult::ABORT); break;
		case QmVoteMaps::EVoteResult::NONE: break;
		}
	}
	else if(MsgType == NETMSGTYPE_SV_VOTESTATUS)
	{
		CNetMsg_Sv_VoteStatus *pMsg = (CNetMsg_Sv_VoteStatus *)pRawMsg;
		m_Yes = pMsg->m_Yes;
		m_No = pMsg->m_No;
		m_Pass = pMsg->m_Pass;
		m_Total = pMsg->m_Total;
	}
	else if(MsgType == NETMSGTYPE_SV_VOTECLEAROPTIONS)
	{
		ClearOptions();
	}
	else if(MsgType == NETMSGTYPE_SV_VOTEOPTIONLISTADD)
	{
		CNetMsg_Sv_VoteOptionListAdd *pMsg = (CNetMsg_Sv_VoteOptionListAdd *)pRawMsg;
		int NumOptions = pMsg->m_NumOptions;
		for(int i = 0; i < NumOptions; ++i)
		{
			switch(i)
			{
			case 0: AddOption(pMsg->m_pDescription0); break;
			case 1: AddOption(pMsg->m_pDescription1); break;
			case 2: AddOption(pMsg->m_pDescription2); break;
			case 3: AddOption(pMsg->m_pDescription3); break;
			case 4: AddOption(pMsg->m_pDescription4); break;
			case 5: AddOption(pMsg->m_pDescription5); break;
			case 6: AddOption(pMsg->m_pDescription6); break;
			case 7: AddOption(pMsg->m_pDescription7); break;
			case 8: AddOption(pMsg->m_pDescription8); break;
			case 9: AddOption(pMsg->m_pDescription9); break;
			case 10: AddOption(pMsg->m_pDescription10); break;
			case 11: AddOption(pMsg->m_pDescription11); break;
			case 12: AddOption(pMsg->m_pDescription12); break;
			case 13: AddOption(pMsg->m_pDescription13); break;
			case 14: AddOption(pMsg->m_pDescription14);
			}
		}
	}
	else if(MsgType == NETMSGTYPE_SV_VOTEOPTIONADD)
	{
		CNetMsg_Sv_VoteOptionAdd *pMsg = (CNetMsg_Sv_VoteOptionAdd *)pRawMsg;
		AddOption(pMsg->m_pDescription);
	}
	else if(MsgType == NETMSGTYPE_SV_VOTEOPTIONREMOVE)
	{
		CNetMsg_Sv_VoteOptionRemove *pMsg = (CNetMsg_Sv_VoteOptionRemove *)pRawMsg;
		RemoveOption(pMsg->m_pDescription);
	}
	else if(MsgType == NETMSGTYPE_SV_YOURVOTE)
	{
		CNetMsg_Sv_YourVote *pMsg = (CNetMsg_Sv_YourVote *)pRawMsg;
		m_Voted = pMsg->m_Voted;
	}
	else if(MsgType == NETMSGTYPE_SV_VOTEOPTIONGROUPSTART)
	{
		m_OptionBatch.Begin(time_get_nanoseconds());
	}
	else if(MsgType == NETMSGTYPE_SV_VOTEOPTIONGROUPEND)
	{
		m_OptionBatch.Reset();
		TryCallPendingMapVote();
	}
}

EVoteHudSurface CVoting::GetVoteHudSurface() const
{
	const bool ScoreboardActive = GameClient()->m_Scoreboard.IsActive() && !GetQmFocusModeDecisions().m_HideScoreboard;
	return QmVoteHudSurface(g_Config.m_QmHudIslandUseOriginalStyle != 0, QmUiMobilePlatform(), Client()->State() == IClient::STATE_ONLINE, GameClient()->m_HudEditor.IsActive(), ScoreboardActive);
}

void CVoting::Render()
{
	const bool HudEditorPreview = GameClient()->m_HudEditor.IsActive();
	const EVoteHudSurface Surface = GetVoteHudSurface();
	const bool ScoreboardActive = Surface == EVoteHudSurface::SCOREBOARD;
	if(!ScoreboardActive)
		ResetScoreboardVoteInteraction();
	// 手机端投票由顶部横幅承担（CQmMobileSpectator::RenderMobileVoteBar），
	// 不再画左下角那个带按键提示的小 HUD，避免同一份票况出现两处。
	if(QmUiMobilePlatform() && Client()->State() == IClient::STATE_ONLINE && !HudEditorPreview)
		return;
	if(Surface == EVoteHudSurface::ISLAND)
	{
		if(IsVoting() && SecondsLeft() < 0)
			OnReset();
		return;
	}
	const EVoteHudMode Mode = QmVoteHudMode(IsVoting(), TakenChoice(), ScoreboardActive,
		g_Config.m_ClShowVotesAfterVoting != 0, HudEditorPreview, g_Config.m_QmMiniVoteHud > 0);
	if(Mode == EVoteHudMode::NONE)
		return;
	int Seconds = SecondsLeft();
	if(Seconds < 0)
	{
		if(HudEditorPreview)
		{
			Seconds = 24;
		}
		else
		{
			OnReset();
			return;
		}
	}

	const bool PreviewVote = HudEditorPreview && !IsVoting();
	if(PreviewVote)
		Seconds = 24;

	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const CUIRect *pUiScreen = Ui()->Screen();
	const float CoordScale = QmVoteHudCoordScale(ScreenX1 - ScreenX0, pUiScreen != nullptr ? pUiScreen->w : 0.0f);
	const CUIRect View = QmVoteHudDefaultRect(Mode, CoordScale);
	const auto HudEditorScope = GameClient()->m_HudEditor.BeginTransform(EHudEditorElement::Voting, View);
	{
		// 游戏内组件不在菜单的模糊作用域里；用统一作用域让半透明表面自己带上背景模糊。
		CUiScopedGaussianBlur BlurScope(Ui(), 1.0f);
		if(Mode == EVoteHudMode::MINI)
			RenderMiniVoteHudPanel(QmMiniVoteHudLayoutFromRect(View), 1.0f, PreviewVote, HudEditorScope.m_Corners);
		else
			RenderVoteHudPanel(QmVoteHudLayoutFromRect(View, CoordScale), false, 1.0f, PreviewVote, HudEditorScope.m_Corners);
	}
	GameClient()->m_HudEditor.UpdateVisibleRect(EHudEditorElement::Voting, View);
	GameClient()->m_HudEditor.EndTransform(HudEditorScope);
}

void CVoting::RenderVoteHudPanel(const SQmVoteHudLayout &Layout, bool Interactive, float Alpha, bool PreviewVote, int Corners)
{
	if(Layout.m_Panel.w <= 0.0f || Layout.m_Panel.h <= 0.0f || Layout.m_Scale <= 0.0f)
		return;
	namespace Token = ui_token::vote_hud;

	Alpha = std::clamp(Alpha, 0.0f, 1.0f);
	if(Alpha <= 0.0f)
		return;

	const ColorRGBA PreviousTextColor = TextRender()->GetTextColor();
	const ColorRGBA PreviousOutlineColor = TextRender()->GetTextOutlineColor();
	const ColorRGBA TextColor = TextRender()->DefaultTextColor().WithMultipliedAlpha(Alpha);
	TextRender()->TextColor(TextColor);
	TextRender()->TextOutlineColor(TextRender()->DefaultTextOutlineColor().WithMultipliedAlpha(Alpha));

	// 与计分板主面板共用 ResolveConfiguredInterfaceSurface() 的底色与透明度；
	// 投票面板不再持有自己的玻璃色，三种位置因此不会出现三种底色。
	Layout.m_Panel.Draw(VoteHudSurface(Alpha), Corners, Token::RADIUS * Layout.m_Scale);

	int Seconds = PreviewVote ? 24 : SecondsLeft();
	if(Seconds < 0)
		Seconds = 0;
	char aBuf[256];
	str_format(aBuf, sizeof(aBuf), Localize("%ds left"), Seconds);
	const float FontSize = Token::TITLE_FONT_SIZE * Layout.m_Scale;
	Ui()->DoLabel(&Layout.m_Time, aBuf, FontSize, TEXTALIGN_MR);

	char aDescription[VOTE_DESC_LENGTH];
	char aReason[VOTE_REASON_LENGTH];
	if(PreviewVote)
	{
		str_copy(aDescription, "funvote", sizeof(aDescription));
		str_copy(aReason, "No reason given", sizeof(aReason));
	}
	else
	{
		GameClient()->FormatStreamerVoteText(VoteDescription(), aDescription, sizeof(aDescription));
		GameClient()->FormatStreamerVoteText(VoteReason(), aReason, sizeof(aReason));
	}

	SLabelProperties Props;
	Props.m_DisallowNewline = true;
	Props.m_EllipsisAtEnd = true;
	Props.m_MaxWidth = Layout.m_Description.w;
	Ui()->DoLabel(&Layout.m_Description, aDescription, FontSize, TEXTALIGN_ML, Props);

	str_format(aBuf, sizeof(aBuf), "%s %s", Localize("Reason:"), aReason);
	Props.m_MaxWidth = Layout.m_Reason.w;
	Ui()->DoLabel(&Layout.m_Reason, aBuf, Token::REASON_FONT_SIZE * Layout.m_Scale, TEXTALIGN_ML, Props);
	RenderBars(Layout.m_Bars, Alpha);

	for(int Index = 0; Index < 2; ++Index)
	{
		const int Choice = Index == 0 ? 1 : -1;
		const CUIRect &Button = Index == 0 ? Layout.m_Yes : Layout.m_No;
		const void *pButtonId = &m_aScoreboardVoteButtonIds[Index];
		const bool Selected = TakenChoice() == Choice;
		const bool Enabled = QmScoreboardVoteCanSubmit(IsVoting(), Interactive && !PreviewVote, TakenChoice(), Choice);
		const ColorRGBA ChoiceColor = Choice == 1 ? ui_token::color::SUCCESS : ui_token::color::DANGER;
		ui_widget::SButtonSurfaceOptions Options;
		Options.m_Enabled = Enabled;
		Options.m_Radius = ui_token::radius::BASE * Layout.m_Scale;
		Options.m_Color = (Selected ? ChoiceColor.WithAlpha(0.25f) : ResolveConfiguredControlSurface()).WithMultipliedAlpha(Alpha);
		ui_widget::DrawButtonSurface(ui_widget::ControlContext(Ui()), pButtonId, Button, Options);

		char aKey[64];
		GameClient()->m_Binds.GetKey(Choice == 1 ? "vote yes" : "vote no", aKey, sizeof(aKey));
		const char *pLabel = Choice == 1 ? Localize("Vote yes") : Localize("Vote no");
		if(aKey[0] != '\0')
			str_format(aBuf, sizeof(aBuf), "%s - %s", aKey, pLabel);
		else
			str_copy(aBuf, pLabel, sizeof(aBuf));
		TextRender()->TextColor(Selected ? ChoiceColor.WithMultipliedAlpha(Alpha) : TextColor);
		CUIRect Label;
		Button.Margin(Token::BUTTON_TEXT_INSET * Layout.m_Scale, &Label);
		Props.m_MaxWidth = Label.w;
		Ui()->DoLabel(&Label, aBuf, FontSize, TEXTALIGN_MC, Props);
		if(Enabled && Ui()->DoButtonLogic(pButtonId, 0, &Button, BUTTONFLAG_LEFT))
			Vote(Choice);
	}

	TextRender()->TextColor(PreviousTextColor);
	TextRender()->TextOutlineColor(PreviousOutlineColor);
}

void CVoting::RenderMiniVoteHudPanel(const SQmMiniVoteHudLayout &Layout, float Alpha, bool PreviewVote, int Corners)
{
	if(Layout.m_Panel.w <= 0.0f || Layout.m_Panel.h <= 0.0f || Alpha <= 0.0f)
		return;
	namespace Token = ui_token::vote_hud;

	const ColorRGBA PreviousTextColor = TextRender()->GetTextColor();
	const ColorRGBA PreviousOutlineColor = TextRender()->GetTextOutlineColor();
	const ColorRGBA TextColor = TextRender()->DefaultTextColor().WithMultipliedAlpha(Alpha);
	TextRender()->TextColor(TextColor);
	TextRender()->TextOutlineColor(TextRender()->DefaultTextOutlineColor().WithMultipliedAlpha(Alpha));

	Layout.m_Panel.Draw(VoteHudSurface(Alpha), Corners, Token::MINI_RADIUS);

	int Seconds = PreviewVote ? 24 : SecondsLeft();
	if(Seconds < 0)
		Seconds = 0;

	char aDescription[VOTE_DESC_LENGTH];
	char aReason[VOTE_REASON_LENGTH];
	if(PreviewVote)
	{
		str_copy(aDescription, "funvote", sizeof(aDescription));
		str_copy(aReason, "No reason given", sizeof(aReason));
	}
	else
	{
		GameClient()->FormatStreamerVoteText(VoteDescription(), aDescription, sizeof(aDescription));
		GameClient()->FormatStreamerVoteText(VoteReason(), aReason, sizeof(aReason));
	}

	SLabelProperties Props;
	Props.m_DisallowNewline = true;
	Props.m_EllipsisAtEnd = true;
	Props.m_MaxWidth = Layout.m_Description.w;
	Ui()->DoLabel(&Layout.m_Description, aDescription, Token::MINI_DESCRIPTION_FONT_SIZE, TEXTALIGN_ML, Props);

	Props.m_MaxWidth = Layout.m_Reason.w;
	Ui()->DoLabel(&Layout.m_Reason, aReason, Token::MINI_REASON_FONT_SIZE, TEXTALIGN_ML, Props);

	char aBuf[256];
	str_format(aBuf, sizeof(aBuf), Localize("%ds left"), Seconds);
	Ui()->DoLabel(&Layout.m_Time, aBuf, Token::MINI_TIME_FONT_SIZE, TEXTALIGN_ML);

	float Progress = 0.5f;
	if(!PreviewVote && m_Closetime > m_Opentime)
		Progress = std::clamp((time() - m_Opentime) / (float)(m_Closetime - m_Opentime), 0.0f, 1.0f);
	ui_widget::DrawProgressRing(Ui(), Layout.m_Spinner.Center(), Layout.m_Spinner.h * 0.5f, {.m_Progress = Progress, .m_Color = ui_token::color::NEUTRAL_WHITE.WithMultipliedAlpha(Alpha)});

	RenderBars(Layout.m_Bars, Alpha);

	char aKey[64];
	GameClient()->m_Binds.GetKey("vote yes", aKey, sizeof(aKey));
	TextRender()->TextColor(TakenChoice() == 1 ? ui_token::color::SUCCESS.WithMultipliedAlpha(Alpha) : TextColor);
	Ui()->DoLabel(&Layout.m_Yes, aKey[0] == '\0' ? Localize("Agree") : aKey, Token::MINI_ACTION_FONT_SIZE, TEXTALIGN_ML);

	GameClient()->m_Binds.GetKey("vote no", aKey, sizeof(aKey));
	TextRender()->TextColor(TakenChoice() == -1 ? ui_token::color::DANGER.WithMultipliedAlpha(Alpha) : TextColor);
	Ui()->DoLabel(&Layout.m_No, aKey[0] == '\0' ? Localize("Disagree") : aKey, Token::MINI_ACTION_FONT_SIZE, TEXTALIGN_MR);

	TextRender()->TextColor(PreviousTextColor);
	TextRender()->TextOutlineColor(PreviousOutlineColor);
}

void CVoting::ResetScoreboardVoteInteraction()
{
	if(!GameClient())
		return;
	for(const int &ButtonId : m_aScoreboardVoteButtonIds)
	{
		if(Ui()->IsActiveItem(&ButtonId))
			Ui()->SetActiveItem(nullptr);
	}
}

void CVoting::RenderScoreboard(const CUIRect &Scoreboard, bool Interactive, float Alpha)
{
	if(!IsVoting() || Client()->State() != IClient::STATE_ONLINE || Alpha <= 0.0f || GetVoteHudSurface() != EVoteHudSurface::SCOREBOARD)
	{
		ResetScoreboardVoteInteraction();
		return;
	}
	const int Seconds = SecondsLeft();
	if(Seconds < 0)
	{
		OnReset();
		return;
	}

	const SQmVoteHudLayout Layout = QmScoreboardVoteLayout(*Ui()->Screen(), Scoreboard);
	if(Layout.m_Scale <= 0.0f)
	{
		ResetScoreboardVoteInteraction();
		return;
	}

	const bool CanInteract = Interactive && !Ui()->IsPopupOpen();
	if(!CanInteract)
		ResetScoreboardVoteInteraction();
	RenderVoteHudPanel(Layout, CanInteract, Alpha, false, IGraphics::CORNER_ALL);
}

void CVoting::RenderBars(CUIRect Bars, float Alpha) const
{
	Bars.Draw(ui_token::color::TINT_HUD_BAR.WithMultipliedAlpha(Alpha), IGraphics::CORNER_ALL, Bars.h / 2.0f);

	CUIRect Splitter;
	Bars.VMargin((Bars.w - 2.0f) / 2.0f, &Splitter);
	Splitter.Draw(ui_token::color::BORDER_SUBTLE.WithMultipliedAlpha(2.0f * Alpha), IGraphics::CORNER_NONE, 0.0f);

	if(m_Total)
	{
		if(m_Yes)
		{
			CUIRect YesArea;
			Bars.VSplitLeft(Bars.w * m_Yes / m_Total, &YesArea, nullptr);
			YesArea.Draw(ui_token::color::SUCCESS.WithMultipliedAlpha(0.85f * Alpha), IGraphics::CORNER_ALL, YesArea.h / 2.0f);
		}

		if(m_No)
		{
			CUIRect NoArea;
			Bars.VSplitRight(Bars.w * m_No / m_Total, nullptr, &NoArea);
			NoArea.Draw(ui_token::color::DANGER.WithMultipliedAlpha(0.85f * Alpha), IGraphics::CORNER_ALL, NoArea.h / 2.0f);
		}
	}
}
