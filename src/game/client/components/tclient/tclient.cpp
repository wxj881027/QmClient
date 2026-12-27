#include "tclient.h"

#include "swap_countdown_message.h"

#include <base/hash.h>
#include <base/log.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/client.h>
#include <engine/client/enums.h>
#include <engine/engine.h>
#include <engine/external/regex.h>
#include <engine/external/tinyexpr.h>
#include <engine/friends.h>
#include <engine/graphics.h>
#include <engine/keys.h>
#include <engine/map.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>
#include <engine/shared/jobs.h>
#include <engine/shared/json.h>
#include <engine/storage.h>

#include <generated/client_data.h>

#include <game/client/animstate.h>
#include <game/client/components/chat.h>
#include <game/client/components/hud_editor.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/auto_vote.h>
#include <game/client/components/qmclient/chat_message_filter.h>
#include <game/client/components/qmclient/data_version.h>
#include <game/client/components/qmclient/freeze_wakeup_component.h>
#include <game/client/components/qmclient/gores_drown_observation.h>
#include <game/client/components/qmclient/map_history_storage.h>
#include <game/client/components/qmclient/modes.h>
#include <game/client/components/qmclient/perf_logging.h>
#include <game/client/components/qmclient/weapon_animation.h>
#include <game/client/gameclient.h>
#include <game/client/prediction/entities/character.h>
#include <game/client/render.h>
#include <game/client/ui.h>
#include <game/gamecore.h>
#include <game/layers.h>
#include <game/localization.h>
#include <game/map/map_render_items.h>
#include <game/mapitems.h>
#include <game/version.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cinttypes>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <queue>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(CONF_FAMILY_WINDOWS)
#include <windows.h>
#endif

static constexpr int GORES_DISTANCE_FIELD_TILE_SCAN_BUDGET = 4096;
static constexpr int GORES_DISTANCE_FIELD_VISUAL_TILE_BUDGET = 4096;
static constexpr int TERRAIN_SCAN_BUDGET = 16384;
static constexpr int GORES_DISTANCE_FIELD_QUEUE_INIT_BUDGET = 4096;
static constexpr int GORES_DISTANCE_FIELD_DIJKSTRA_BUDGET = 2048;
static constexpr int GORES_DISTANCE_FIELD_REACHABLE_SCAN_BUDGET = 4096;

static bool HasGoresTeeClearance(const CCollision *pCollision, const CTile *pGame, const CTile *pFront, int Index)
{
	if(!pCollision || !pGame || Index < 0)
		return false;

	const vec2 Pos = pCollision->GetPos(Index);
	const float HalfSize = CCharacterCore::PhysicalSize() / 2.0f;
	const vec2 aSamples[] = {
		vec2(-HalfSize, -HalfSize),
		vec2(HalfSize, -HalfSize),
		vec2(-HalfSize, HalfSize),
		vec2(HalfSize, HalfSize),
	};
	for(const vec2 SampleOffset : aSamples)
	{
		const int SampleIndex = pCollision->GetPureMapIndex(Pos + SampleOffset);
		if(QmMapProgress::IsSolidGround(pGame[SampleIndex].m_Index, pFront ? pFront[SampleIndex].m_Index : (unsigned char)TILE_AIR))
			return false;
	}
	return true;
}

// NOLINTNEXTLINE(misc-use-internal-linkage)
enum EGoresRouteTileFlags
{
	GORES_ROUTE_BLOCKED = 1 << 0,
	GORES_ROUTE_WATER = 1 << 1,
	GORES_ROUTE_NEAR_DEATH = 1 << 2,
	GORES_ROUTE_SUPPORTED = 1 << 3,
	GORES_ROUTE_DEATH = 1 << 4,
	GORES_ROUTE_WALL = 1 << 5,
	GORES_ROUTE_SETTLED = 1 << 6,
};

static bool IsPlayerTeleportInputTileForGoresDistanceField(int TeleType)
{
	return TeleType == TILE_TELEIN || TeleType == TILE_TELEINEVIL ||
	       TeleType == TILE_TELECHECKIN || TeleType == TILE_TELECHECKINEVIL;
}

static bool IsDirectTeleportInputTileForGoresDistanceField(int TeleType)
{
	return TeleType == TILE_TELEIN || TeleType == TILE_TELEINEVIL;
}

static bool IsGoresWaterImage(const char *pImageName)
{
	// Gores 地图中的黑水和普通水图集都含有 water。
	return pImageName && !str_find_nocase(pImageName, "sun") && str_find_nocase(pImageName, "water");
}

CTClient::CTClient()
{
	OnReset();
}

void CTClient::ConRandomTee(IConsole::IResult *pResult, void *pUserData) {}

void CTClient::ConchainRandomColor(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CTClient *pThis = static_cast<CTClient *>(pUserData);
	// Resolve type to randomize
	// Check length of type (0 = all, 1 = body, 2 = feet, 3 = skin, 4 = flag)
	bool RandomizeBody = false;
	bool RandomizeFeet = false;
	bool RandomizeSkin = false;
	bool RandomizeFlag = false;

	if(pResult->NumArguments() == 0)
	{
		RandomizeBody = true;
		RandomizeFeet = true;
		RandomizeSkin = true;
		RandomizeFlag = true;
	}
	else if(pResult->NumArguments() == 1)
	{
		const char *Type = pResult->GetString(0);
		int Length = Type ? str_length(Type) : 0;
		if(Length == 1 && Type[0] == '0')
		{ // Randomize all
			RandomizeBody = true;
			RandomizeFeet = true;
			RandomizeSkin = true;
			RandomizeFlag = true;
		}
		else if(Length == 1)
		{
			// Randomize body
			RandomizeBody = Type[0] == '1';
		}
		else if(Length == 2)
		{
			// Check for body and feet
			RandomizeBody = Type[0] == '1';
			RandomizeFeet = Type[1] == '1';
		}
		else if(Length == 3)
		{
			// Check for body, feet and skin
			RandomizeBody = Type[0] == '1';
			RandomizeFeet = Type[1] == '1';
			RandomizeSkin = Type[2] == '1';
		}
		else if(Length == 4)
		{
			// Check for body, feet, skin and flag
			RandomizeBody = Type[0] == '1';
			RandomizeFeet = Type[1] == '1';
			RandomizeSkin = Type[2] == '1';
			RandomizeFlag = Type[3] == '1';
		}
	}

	if(RandomizeBody)
		RandomBodyColor();
	if(RandomizeFeet)
		RandomFeetColor();
	if(RandomizeSkin)
		RandomSkin(pUserData);
	if(RandomizeFlag)
		RandomFlag(pUserData);
	pThis->GameClient()->SendInfo(false);
}

void CTClient::OnInit()
{
	// 字体配置已在 LoadFonts 中应用，不能等本组件初始化时才切换加载页字体。
	m_pGraphics = Kernel()->RequestInterface<IEngineGraphics>();

	// 先在 qmclient/ 目录找，找不到再返回上一级目录找
	const bool MissingQmClientFolder = !Storage()->FolderExists("qmclient", IStorage::TYPE_ALL);
	const bool MissingGuiLogo =
		!Storage()->FileExists("qmclient/gui_logo.png", IStorage::TYPE_ALL) &&
		!Storage()->FileExists("gui_logo.png", IStorage::TYPE_ALL);

	char aError[512] = "";
	if(MissingQmClientFolder || MissingGuiLogo)
	{
		str_format(aError, sizeof(aError), Localize("%s not found", DATA_VERSION_PATH), "data/qmclient/gui_logo.png");
		SWarning Warning(aError, Localize("You may have replaced only DDNet.exe and skipped QmClient.zip.\nPlease install the full QmClient package.", "data_version.h"));
		Client()->AddWarning(Warning);
	}
	else
	{
		CheckDataVersion(aError, sizeof(aError), Storage()->OpenFile(DATA_VERSION_PATH, IOFLAG_READ, IStorage::TYPE_ALL));
		if(aError[0] != '\0')
		{
			SWarning Warning(aError, Localize("You may have installed only DDNet.exe. Please use the full QmClient folder.", "data_version.h"));
			Client()->AddWarning(Warning);
		}
	}
}

void CTClient::OnShutdown()
{
	InvalidateGoresDistanceField();
	ResetGoresConfigOverrides();
}

bool CTClient::SendNonDuplicateMessage(int Team, const char *pLine)
{
	if(str_comp(pLine, m_PreviousOwnMessage) == 0 || !GameClient()->m_Chat.SendChat(Team, pLine))
		return false;
	str_copy(m_PreviousOwnMessage, pLine);
	return true;
}

bool CTClient::SendAutomaticWhisper(int Connection, const char *pName, const char *pMessage)
try
{
	auto &Chat = GameClient()->m_Chat;
	if(!Chat.ServerSupportsWhisperCommand())
		return false;
	const bool LongCommand = Chat.m_ServerSupportsCommandInfo && !Chat.FindServerCommand("w");
	const std::string Text = qm_auto_reply::Whisper(pName, pMessage, LongCommand);
	return !Text.empty() && Chat.SendAutomaticChat(Connection, Text.c_str());
}
catch(const std::bad_alloc &)
{
	return false;
}

bool CTClient::TryHandleRedPacketAutoClaim(const CNetMsg_Sv_Chat *pMsg)
{
	if(pMsg == nullptr || pMsg->m_ClientId != -1 || pMsg->m_pMessage == nullptr)
		return false;

	const int MainClientId = GameClient()->m_aLocalIds[0];
	if(MainClientId < 0 || MainClientId >= MAX_CLIENTS || !GameClient()->m_aClients[MainClientId].m_Active)
		return false;

	const NETADDR *pServerAddress = Client()->ServerAddress();
	if(pServerAddress == nullptr)
		return false;
	char aServerAddress[NETADDR_MAXSTRSIZE];
	net_addr_str(pServerAddress, aServerAddress, sizeof(aServerAddress), true);

	std::string Password;
	if(!m_RedPacketAutoClaim.TryPrepare(aServerAddress, GameClient()->m_aClients[MainClientId].m_aName, pMsg->m_pMessage, Password))
		return false;

	GameClient()->m_Chat.SendChatOnConn(IClient::CONN_MAIN, 0, Password.c_str(), true, false);
	return true;
}

void CTClient::OnChatMessage(const CNetMsg_Sv_Chat *pMsg, int Connection)
try
{
	GameClient()->m_QmSoloSplit.OnChatMessage(pMsg, Connection);

	if(Client()->State() != IClient::STATE_ONLINE || pMsg == nullptr || pMsg->m_pMessage == nullptr ||
		pMsg->m_ClientId < 0 || pMsg->m_ClientId >= MAX_CLIENTS)
		return;
	const int Sender = pMsg->m_ClientId;
	const bool OwnMessage = GameClient()->IsLocalClientId(Sender);
	if(!qm_auto_reply::ShouldHandle(Connection, g_Config.m_ClDummy, pMsg->m_Team, OwnMessage))
		return;
	const auto &Player = GameClient()->m_aClients[Sender];
	if(!Player.m_Active)
		return;
	const bool MutedEnabled = g_Config.m_QmAutoReplyMuted != 0;
	const bool Away = g_Config.m_QmAutoReplyMinimized && m_pGraphics && !m_pGraphics->WindowActive();
	m_AutoReplySendState.UpdateStatus(MutedEnabled, Away);
	const bool QiaFen = g_Config.m_QmQiaFenEnabled && qm_auto_reply::IsQiaFenInvitation(pMsg->m_Team, pMsg->m_pMessage);
	if(!MutedEnabled && !Away && !QiaFen)
		return;
	const int64_t Now = time_get();
	const int64_t Cooldown = (int64_t)std::max(0, g_Config.m_QmAutoReplyCooldown) * time_freq();
	if(QiaFen)
	{
		const bool UseDummy = g_Config.m_QmQiaFenUseDummy && Client()->DummyConnected();
		const int Target = UseDummy ? IClient::CONN_DUMMY : IClient::CONN_MAIN;
		if(m_AutoReplySendState.TryQiaFen(Now, Cooldown, [&] {
			   return SendAutomaticWhisper(Target, Player.m_aName, g_Config.m_QmQiaFenMessage);
		   }))
		{
			if(UseDummy && qm_auto_reply::AppendQia(g_Config.m_ClDummyName))
				GameClient()->SendDummyInfo(false);
			else if(!UseDummy && qm_auto_reply::AppendQia(g_Config.m_PlayerName))
				GameClient()->SendInfo(false);
		}
		return;
	}
	if(!m_AutoReplySendState.Ready(Now, Cooldown))
		return;

	bool Ping = pMsg->m_Team == TEAM_WHISPER_RECV;
	for(int LocalConnection = 0; LocalConnection < NUM_DUMMIES; ++LocalConnection)
	{
		const int LocalId = GameClient()->m_aLocalIds[LocalConnection];
		if(LocalId >= 0 && LocalId < MAX_CLIENTS && (LocalConnection == 0 || Client()->DummyConnected()))
			Ping |= QmChatMessageFilter::MentionsName(pMsg->m_pMessage, GameClient()->m_aClients[LocalId].m_aName);
	}
	if(!Ping)
		return;
	const bool Muted = MutedEnabled && (Player.m_Foe || Player.m_ChatIgnore);
	const char *pReply = Muted ? g_Config.m_QmAutoReplyMutedMessage : g_Config.m_QmAutoReplyMinimizedMessage;
	if((!Muted && !Away) || *str_utf8_skip_whitespaces(pReply) == '\0')
		return;
	const std::string Text = pMsg->m_Team == TEAM_WHISPER_RECV || ServerCommandExists("w") ?
					 qm_auto_reply::Whisper(Player.m_aName, pReply) :
					 std::string(Player.m_aName) + ": " + pReply;
	const std::string Identity = std::string(Player.m_aName) + "\t" + Player.m_aClan;
	m_AutoReplySendState.TrySend(Connection, Sender, Identity, Muted ? qm_auto_reply::EKind::MUTED : qm_auto_reply::EKind::AWAY, Text, Now, Cooldown, [&] {
		return GameClient()->m_Chat.SendAutomaticChat(Connection, Text.c_str());
	});
}
catch(const std::bad_alloc &)
{
	// 状态回复构造失败时放弃本条消息，不消耗冷却。
}

void CTClient::OnMessage(int MsgType, void *pRawMsg)
{
	if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
		return;

	if(MsgType == NETMSGTYPE_SV_CHAT)
	{
		CNetMsg_Sv_Chat *pMsg = (CNetMsg_Sv_Chat *)pRawMsg;
		int ClientId = pMsg->m_ClientId;
		TryHandleRedPacketAutoClaim(pMsg);

		if(ClientId < 0)
		{
			GameClient()->m_QmFriendNotify.HandleFriendEnterMessage(ClientId, pMsg->m_Team, pMsg->m_pMessage);
			return;
		}

		if(ClientId >= MAX_CLIENTS)
			return;
		int LocalId = GameClient()->m_Snap.m_LocalClientId;
		const auto IsOwnClientId = [&](int Id) {
			if(Id < 0)
				return false;
			if(Id == GameClient()->m_aLocalIds[0])
				return true;
			return Client()->DummyConnected() && Id == GameClient()->m_aLocalIds[1];
		};
		const bool IsOwnMessage = IsOwnClientId(ClientId);
		if(ClientId == LocalId && pMsg->m_pMessage != nullptr)
			str_copy(m_PreviousOwnMessage, pMsg->m_pMessage);

		// === 复读功能: 保存最新的公屏或队伍消息 ===
		const bool IsRepeatChatChannel = pMsg->m_Team == 0 || pMsg->m_Team == 1;
		if(ClientId >= 0 && ClientId < MAX_CLIENTS && IsRepeatChatChannel && pMsg->m_pMessage != nullptr)
		{
			const char *pMessage = pMsg->m_pMessage;
			const bool IsValidCandidate = pMessage[0] != '\0' && pMessage[0] != '/';
			const bool SenderIsActiveClient = GameClient()->m_aClients[ClientId].m_Active;
			const bool IsRepeatCandidate = !IsOwnMessage && SenderIsActiveClient && IsValidCandidate;
			// 保存最新的公屏或队伍消息（不是自己发的）
			if(IsRepeatCandidate)
			{
				str_copy(m_aLastChatMessage, pMessage, sizeof(m_aLastChatMessage));
				m_LastChatTeam = pMsg->m_Team;
			}
		}
	}

	if(MsgType == NETMSGTYPE_SV_VOTESET)
	{
		const int LocalId = GameClient()->m_aLocalIds[g_Config.m_ClDummy]; // Do not care about spec behaviour
		const bool Afk = LocalId >= 0 && GameClient()->m_aClients[LocalId].m_Afk; // TODO Depends on server afk time
		CNetMsg_Sv_VoteSet *pMsg = (CNetMsg_Sv_VoteSet *)pRawMsg;
		if(pMsg->m_Timeout && !Afk)
		{
			char aDescription[VOTE_DESC_LENGTH];
			char aReason[VOTE_REASON_LENGTH];
			str_copy(aDescription, pMsg->m_pDescription);
			str_copy(aReason, pMsg->m_pReason);
			bool KickVote = str_startswith(aDescription, "Kick ") != 0 ? true : false;
			bool SpecVote = str_startswith(aDescription, "Pause ") != 0 ? true : false;
			bool SettingVote = !KickVote && !SpecVote;
			bool RandomMapVote = SettingVote && str_find_nocase(aDescription, "random");
			bool MapCoolDown = SettingVote && (str_find_nocase(aDescription, "change map") || str_find_nocase(aDescription, "no not change map"));
			bool CategoryVote = SettingVote && (str_find_nocase(aDescription, "☐") || str_find_nocase(aDescription, "☒"));
			bool FunVote = SettingVote && str_find_nocase(aDescription, "funvote");
			bool MapVote = SettingVote && !RandomMapVote && !MapCoolDown && !CategoryVote && !FunVote && (str_find_nocase(aDescription, "Map:") || str_find_nocase(aDescription, "★") || str_find_nocase(aDescription, "✰"));

			const int AutoMapVote = std::clamp(g_Config.m_QmAutoVoteWhenFar, 0, 2);
			if(AutoMapVote != 0 && (MapVote || RandomMapVote))
			{
				int64_t RaceTime = 0;
				if(GameClient()->m_Snap.m_pGameInfoObj && GameClient()->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_RACETIME)
					RaceTime = ((int64_t)Client()->GameTick(g_Config.m_ClDummy) + GameClient()->m_Snap.m_pGameInfoObj->m_WarmupTimer) / Client()->GameTickSpeed();

				if(RaceTime / 60 >= g_Config.m_QmAutoVoteWhenFarTime)
				{
					// 0.6 投票描述不含可靠发起人；0.7 使用翻译消息携带的 ID。
					const int CallerId = Client()->IsSixup() && m_VoteCallerId >= 0 && m_VoteCallerId < MAX_CLIENTS && GameClient()->m_aClients[m_VoteCallerId].m_Active ? m_VoteCallerId : -1;
					const int LocalTeam = LocalId >= 0 ? GameClient()->m_Teams.Team(LocalId) : 0;
					const int CallerTeam = CallerId >= 0 ? GameClient()->m_Teams.Team(CallerId) : 0;
					const bool Friend = CallerId >= 0 && GameClient()->m_aClients[CallerId].m_Friend;
					const int Choice = QmAutoVoteChoice(AutoMapVote, CallerId, LocalId, Friend, LocalTeam, CallerTeam);
					if(Choice != 0)
					{
						GameClient()->m_Voting.Vote(Choice);
						if(g_Config.m_QmAutoVoteWhenFarMessage[0] != '\0')
							SendNonDuplicateMessage(0, g_Config.m_QmAutoVoteWhenFarMessage);
					}
				}
			}
		}
	}

	auto &vServerCommands = GameClient()->m_Chat.m_vServerCommands;
	auto AddSpecId = [&](bool Enable) {
		static const CChat::CCommand SpecId("specid", "v[id]", "Spectate a player");
		vServerCommands.erase(std::remove_if(vServerCommands.begin(), vServerCommands.end(), [](const CChat::CCommand &Command) { return Command == SpecId; }), vServerCommands.end());
		if(Enable)
			vServerCommands.push_back(SpecId);
	};
	if(MsgType == NETMSGTYPE_SV_COMMANDINFO)
	{
		CNetMsg_Sv_CommandInfo *pMsg = (CNetMsg_Sv_CommandInfo *)pRawMsg;
		if(str_comp_nocase(pMsg->m_pName, "spec") == 0)
			AddSpecId(!ServerCommandExists("specid"));
		else if(str_comp_nocase(pMsg->m_pName, "specid") == 0)
			AddSpecId(false);
		return;
	}
	if(MsgType == NETMSGTYPE_SV_COMMANDINFOREMOVE)
	{
		CNetMsg_Sv_CommandInfoRemove *pMsg = (CNetMsg_Sv_CommandInfoRemove *)pRawMsg;
		if(str_comp_nocase(pMsg->m_pName, "spec") == 0)
			AddSpecId(false);
		else if(str_comp_nocase(pMsg->m_pName, "specid") == 0)
			AddSpecId(ServerCommandExists("spec"));
		return;
	}
}

void CTClient::ConSpecId(IConsole::IResult *pResult, void *pUserData)
{
	((CTClient *)pUserData)->SpecId(pResult->GetInteger(0));
}

bool CTClient::ChatDoSpecId(const char *pInput)
{
	const char *pNumber = str_startswith_nocase(pInput, "/specid ");
	if(!pNumber)
		return false;

	QmAppendChatHistory(GameClient()->m_Chat.m_History, 0, pInput);

	int ClientId = 0;
	if(!str_toint(pNumber, &ClientId))
		return true;

	SpecId(ClientId);
	return true;
}

void CTClient::SpecId(int ClientId)
{
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;

	if(Client()->State() == IClient::STATE_DEMOPLAYBACK || GameClient()->m_Snap.m_SpecInfo.m_Active)
	{
		GameClient()->m_Spectator.Spectate(ClientId);
		return;
	}

	if(ClientId < 0 || ClientId >= (int)std::size(GameClient()->m_aClients))
		return;
	const auto &Player = GameClient()->m_aClients[ClientId];
	if(!Player.m_Active)
		return;
	char aBuf[256];
	str_copy(aBuf, "/spec \"");
	char *pDst = aBuf + strlen(aBuf);
	str_escape(&pDst, Player.m_aName, aBuf + sizeof(aBuf));
	str_append(aBuf, "\"");
	GameClient()->m_Chat.SendChat(0, aBuf);
}

void CTClient::ConEmoteCycle(IConsole::IResult *pResult, void *pUserData)
{
	CTClient &This = *(CTClient *)pUserData;
	This.m_EmoteCycle += 1;
	if(This.m_EmoteCycle > 15)
		This.m_EmoteCycle = 0;
	This.GameClient()->m_Emoticon.Emote(This.m_EmoteCycle);
}

void CTClient::AirRescue()
{
	if(Client()->State() != IClient::STATE_ONLINE)
		return;
	const int ClientId = GameClient()->m_Snap.m_LocalClientId;
	if(ClientId < 0 || !GameClient()->m_Snap.m_aCharacters[ClientId].m_Active)
		return;
	if(GameClient()->m_Snap.m_aCharacters[ClientId].m_HasExtendedDisplayInfo && (GameClient()->m_Snap.m_aCharacters[ClientId].m_ExtendedData.m_Flags & CHARACTERFLAG_PRACTICE_MODE) == 0)
	{
		GameClient()->Echo(Localize("You are not in practice"));
		return;
	}

	auto IsIndexAirLike = [&](int Index) {
		const auto Tile = Collision()->GetTileIndex(Index);
		return Tile == TILE_AIR || Tile == TILE_UNFREEZE || Tile == TILE_DUNFREEZE;
	};
	auto IsPosAirLike = [&](vec2 Pos) {
		const int Index = Collision()->GetPureMapIndex(Pos);
		return IsIndexAirLike(Index);
	};
	auto IsRadiusAirLike = [&](vec2 Pos, int Radius) {
		for(int y = -Radius; y <= Radius; ++y)
			for(int x = -Radius; x <= Radius; ++x)
				if(!IsPosAirLike(Pos + vec2(x, y) * 32.0f))
					return false;
		return true;
	};

	auto &AirRescuePositions = m_aAirRescuePositions[g_Config.m_ClDummy];
	while(!AirRescuePositions.empty())
	{
		// Get latest pos from positions
		const vec2 NewPos = AirRescuePositions.front();
		AirRescuePositions.pop_front();
		// Check for safety
		if(!IsRadiusAirLike(NewPos, 2))
			continue;
		// Do it
		char aBuf[256];
		str_format(aBuf, sizeof(aBuf), "/tpxy %f %f", NewPos.x / 32.0f, NewPos.y / 32.0f);
		GameClient()->m_Chat.SendChat(0, aBuf);
		return;
	}

	GameClient()->Echo(Localize("No safe position found"));
}

void CTClient::ConAirRescue(IConsole::IResult *pResult, void *pUserData)
{
	((CTClient *)pUserData)->AirRescue();
}

void CTClient::ConCalc(IConsole::IResult *pResult, void *pUserData)
{
	int Error = 0;
	double Out = te_interp(pResult->GetString(0), &Error);
	if(Out == NAN || Error != 0)
		log_info("qmclient", "Calc error: %d", Error);
	else
		log_info("qmclient", "Calc result: %lf", Out);
}

void CTClient::OnConsoleInit()
{
	Console()->Register("calc", "r[expression]", CFGFLAG_CLIENT, ConCalc, this, "Evaluate an expression");
	Console()->Register("airrescue", "", CFGFLAG_CLIENT, ConAirRescue, this, "Rescue to a nearby air tile");

	Console()->Register("tc_random_player", "s[type]", CFGFLAG_CLIENT, ConRandomTee, this, "Randomize player color (0 = all, 1 = body, 2 = feet, 3 = skin, 4 = flag) example: 0011 = randomize skin and flag [number is position]");
	Console()->Chain("tc_random_player", ConchainRandomColor, this);

	Console()->Register("spec_id", "v[id]", CFGFLAG_CLIENT, ConSpecId, this, "Spectate a player by Id");

	Console()->Register("emote_cycle", "", CFGFLAG_CLIENT, ConEmoteCycle, this, "Cycle through emotes");

	// 复读功能命令
	Console()->Register("+qm_repeat", "", CFGFLAG_CLIENT, ConRepeat, this, "Repeat the latest chat message");

	Console()->Chain(
		"qm_allow_any_res", [](IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData) {
			pfnCallback(pResult, pCallbackUserData);
			((CTClient *)pUserData)->QueueAspectApply();
		},
		this);

	auto AspectConchain = [](IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData) {
		pfnCallback(pResult, pCallbackUserData);
		((CTClient *)pUserData)->QueueAspectApply();
	};
	Console()->Chain("qm_aspect_preset", AspectConchain, this);
	Console()->Chain("qm_aspect_ratio", AspectConchain, this);

	Console()->Chain(
		"qm_gores", [](IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData) {
			pfnCallback(pResult, pCallbackUserData);
			((CTClient *)pUserData)->ApplyGoresFastInputLink();
		},
		this);

	// 启动时按已保存的配置重建一次；控制台链只在运行期赋值，
	// 缺了这一步重启后过滤规则会静默失效。
	ApplyRegexChatIgnore(g_Config.m_QmRegexChatIgnore);
	Console()->Chain(
		"qm_regex_chat_ignore", [](IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData) {
			if(pResult->NumArguments() == 1)
				((CTClient *)pUserData)->ApplyRegexChatIgnore(pResult->GetString(0));
			pfnCallback(pResult, pCallbackUserData);
		},
		this);
}

void CTClient::ApplyRegexChatIgnore(const char *pPattern)
{
	// 空字符串表示「不过滤」：Regex("") 会匹配任意消息，必须显式清空。
	if(pPattern == nullptr || pPattern[0] == '\0')
	{
		m_RegexChatIgnore = Regex();
		return;
	}
	auto Re = Regex(pPattern);
	if(!Re.error().empty())
	{
		log_error("qmclient", "Invalid regex in qm_regex_chat_ignore: %s", Re.error().c_str());
		return;
	}
	m_RegexChatIgnore = std::move(Re);
}

void CTClient::RandomBodyColor()
{
	g_Config.m_ClPlayerColorBody = ColorHSLA((std::rand() % 100) / 100.0f, (std::rand() % 100) / 100.0f, (std::rand() % 100) / 100.0f, 1.0f).Pack(false);
}

void CTClient::RandomFeetColor()
{
	g_Config.m_ClPlayerColorFeet = ColorHSLA((std::rand() % 100) / 100.0f, (std::rand() % 100) / 100.0f, (std::rand() % 100) / 100.0f, 1.0f).Pack(false);
}

void CTClient::RandomSkin(void *pUserData)
{
	CTClient *pThis = static_cast<CTClient *>(pUserData);
	pThis->GameClient()->m_Skins.RandomizeSkin(0);
}

void CTClient::RandomFlag(void *pUserData)
{
	auto &CountryFlags = static_cast<CTClient *>(pUserData)->GameClient()->m_CountryFlags;
	// 启动配置先于国旗索引加载，索引为空时保留当前选择。
	QmApplyRandomFlag(g_Config.m_PlayerCountry, CountryFlags.Num(), [&](size_t FlagCount) {
		return CountryFlags.GetByIndex(std::rand() % FlagCount).m_CountryCode;
	});
}

bool CTClient::ServerCommandExists(const char *pCommand)
{
	for(const auto &Command : GameClient()->m_Chat.m_vServerCommands)
		if(str_comp_nocase(pCommand, Command.m_aName) == 0)
			return true;
	return false;
}

void CTClient::OnUpdate()
{
	// 仅在性能日志开启时细分各阶段，用于定位慢更新到底落在哪一块（常态零开销）。
	const bool PerfEnabled = QmPerfEnabled();
	const int64_t PerfStartNs = PerfEnabled ? time_get_nanoseconds().count() : 0;
	int64_t PerfLastNs = PerfStartNs;
	double StageHousekeepingMs = 0.0;
	double StageAutoReplyMs = 0.0;
	double StageAspectMs = 0.0;
	double StageGameplayMs = 0.0;
	double StageFocusModeMs = 0.0;
	double StageGoresLinkMs = 0.0;
	const auto StageDone = [&](double &OutMs) {
		if(!PerfEnabled)
			return;
		const int64_t NowNs = time_get_nanoseconds().count();
		OutMs = static_cast<double>(NowNs - PerfLastNs) / 1000000.0;
		PerfLastNs = NowNs;
	};

	m_AutoReplySendState.UpdateStatus(g_Config.m_QmAutoReplyMuted != 0, g_Config.m_QmAutoReplyMinimized && m_pGraphics && !m_pGraphics->WindowActive());
	StageDone(StageAutoReplyMs);

	if(m_QmAspectApplyPending)
	{
		m_QmAspectApplyPending = false;
		SetForcedAspect();
	}
	StageDone(StageAspectMs);
	StageHousekeepingMs = StageAutoReplyMs + StageAspectMs;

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
	{
		CheckWaterFall();
		UpdateGoresDrownCounts();
		UpdateGoresWeaponCycle(); // Gores 锤枪自动切换
		UpdateGoresMapProgress(); // 更新 Gores 地图路径进度
	}
	StageDone(StageGameplayMs);

	ApplyFocusModeEffects();
	StageDone(StageFocusModeMs);
	ApplyGoresFastInputLink();
	StageDone(StageGoresLinkMs);

	if(PerfEnabled)
	{
		const double TotalMs = static_cast<double>(time_get_nanoseconds().count() - PerfStartNs) / 1000000.0;
		if(TotalMs >= 4.0)
		{
			char aPayload[1024];
			str_format(aPayload, sizeof(aPayload),
				"event=tclient_update_phase total_ms=%.3f housekeeping_ms=%.3f autoreply_ms=%.3f aspect_ms=%.3f gameplay_ms=%.3f focus_mode_ms=%.3f gores_link_ms=%.3f state=%d",
				TotalMs, StageHousekeepingMs, StageAutoReplyMs, StageAspectMs,
				StageGameplayMs,
				StageFocusModeMs, StageGoresLinkMs, Client()->State());
			QmPerfLogPayload("perf/gameclient", aPayload, Client());
		}
	}
}

void CTClient::OnRender()
{
	RenderGoresDebugRoute();
}

void CTClient::CheckWaterFall()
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

		const auto &Char = GameClient()->m_Snap.m_aCharacters[ClientId];
		if(!Char.m_Active)
			continue;

		// Check if player is in death tile
		vec2 Pos = vec2(Char.m_Cur.m_X, Char.m_Cur.m_Y);
		int Index = Collision()->GetPureMapIndex(Pos);
		int TileIndex = Collision()->GetTileIndex(Index);
		bool IsInDeath = TileIndex == TILE_DEATH;

		// Detect entering death (transition from not in death to in death)
		if(IsInDeath && !m_aWasInDeath[Dummy])
		{
			int64_t Now = time_get();
			int64_t FreqMs = time_freq() / 1000;

			// Send emoticon (with 3 second cooldown)
			if(Now - m_aLastWaterHeartTime[Dummy] > 3000 * FreqMs)
			{
				GameClient()->m_Emoticon.Emote(g_Config.m_QmFreezeChatEmoticonId);
				m_aLastWaterHeartTime[Dummy] = Now;
			}
		}

		m_aWasInDeath[Dummy] = IsInDeath;
	}
}

void CTClient::QueueAspectApply()
{
	m_QmAspectApplyPending = true;
}

void CTClient::SetForcedAspect()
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

void CTClient::OnStateChange(int NewState, int OldState)
{
	SetForcedAspect();
	ResetGoresDrownCounts();
	if(NewState != IClient::STATE_ONLINE)
	{
		ResetGoresConfigOverrides();
	}
	for(auto &AirRescuePositions : m_aAirRescuePositions)
		AirRescuePositions = {};

	if(NewState != IClient::STATE_ONLINE)
	{
		m_GoresModeStateKnown = false;
		m_PrevGoresModeActive = false;
		m_aLastChatMessage[0] = '\0';
		m_LastChatTeam = 0;
		m_LastRepeatTime = 0;
		m_LastRepeatKeyPressTime = 0;
		m_RepeatKeyDown = false;
		m_AutoReplySendState.ResetSession();
		m_GoresRescue.ResetSession();
		m_ServerDuoRescue.Reset();
		m_PreviousOwnMessage[0] = '\0';
		m_RedPacketAutoClaim.Reset();
		for(int i = 0; i < NUM_DUMMIES; ++i)
		{
			m_aWasInDeath[i] = false;
			m_aLastWaterHeartTime[i] = 0;
			m_aWasInFreezeForSwitch[i] = false;
			m_aWasInFreezeForGoresHammer[i] = false;
			m_aGoresHammerWakeupFirePendingRelease[i] = false;
			m_aWasInFreezeForChatClose[i] = false;
		}
		InvalidateGoresDistanceField();
	}
	m_aLastGameplayLogicTick[0] = -1;
	m_aLastGameplayLogicTick[1] = -1;

	if(NewState == IClient::STATE_ONLINE)
	{
		m_GoresModeStateKnown = false;
		m_PrevGoresModeActive = IsGoresModuleEnabled();
	}
}

void CTClient::CheckDuoPracticeRescue()
{
	if(Client()->State() != IClient::STATE_ONLINE ||
		GameClient()->m_FastPractice.Enabled() || !Client()->DummyConnected())
	{
		m_ServerDuoRescue.Reset();
		return;
	}

	const auto &Snap = GameClient()->m_Snap;
	const int MainId = GameClient()->m_aLocalIds[IClient::CONN_MAIN];
	const int DummyId = GameClient()->m_aLocalIds[IClient::CONN_DUMMY];
	const auto CanObserve = [&](int Id) {
		if(Id < 0 || Id >= MAX_CLIENTS)
			return false;
		const auto &Player = GameClient()->m_aClients[Id];
		const auto &Character = Snap.m_aCharacters[Id];
		return !Player.m_Paused && !Player.m_Spec && Character.m_Active && Character.m_HasExtendedData;
	};
	if(Snap.m_SpecInfo.m_Active || !Snap.m_pGameInfoObj ||
		(Snap.m_pGameInfoObj->m_GameStateFlags & (GAMESTATEFLAG_PAUSED | GAMESTATEFLAG_GAMEOVER)) ||
		!CanObserve(MainId) || !CanObserve(DummyId))
	{
		m_ServerDuoRescue.Suspend();
		return;
	}
	const bool BothFrozen = QmIsFrozenPracticeTee(Snap.m_aCharacters[MainId].m_ExtendedData) &&
				QmIsFrozenPracticeTee(Snap.m_aCharacters[DummyId].m_ExtendedData);
	if(BothFrozen && !QmIsDuoPracticeTeam(GameClient()->m_Teams, Snap.m_apPlayerInfos, MainId, DummyId))
	{
		m_ServerDuoRescue.Suspend();
		return;
	}
	// 关闭自动救援时仍观察冻结状态：暂停计时并保留已触发标记，真正解冻后才允许下次触发。
	if(!m_ServerDuoRescue.Observe(Client()->GameTick(g_Config.m_ClDummy), BothFrozen, g_Config.m_QmDuoPracticeAutoRescue != 0))
		return;

	// /r 只救援发起连接。分别发送，不依赖当前操控角色或分身复制设置。
	for(int Conn : {IClient::CONN_MAIN, IClient::CONN_DUMMY})
		GameClient()->m_Chat.SendChatOnConn(Conn, 0, "/r");
}

void CTClient::CheckGoresRescue()
{
	const auto &Snap = GameClient()->m_Snap;
	if(!g_Config.m_QmGoresRescueEnabled || Client()->State() != IClient::STATE_ONLINE || !IsGoresGameMode() ||
		Snap.m_SpecInfo.m_Active || !Snap.m_pGameInfoObj ||
		(Snap.m_pGameInfoObj->m_GameStateFlags & (GAMESTATEFLAG_PAUSED | GAMESTATEFLAG_GAMEOVER)))
	{
		m_GoresRescue.Suspend();
		return;
	}

	const auto PlayerAt = [&](int Id) -> qm_gores_rescue::SPlayer {
		if(Id < 0 || Id >= MAX_CLIENTS)
			return {};
		const auto &Player = GameClient()->m_aClients[Id];
		const auto &Character = Snap.m_aCharacters[Id];
		if(!Player.m_Active || !Snap.m_apPlayerInfos[Id] || Player.m_Team == TEAM_SPECTATORS || Player.m_Paused ||
			Player.m_Spec || !Player.m_aName[0] || !Character.m_Active || !Character.m_HasExtendedData)
			return {};
		const bool Local = GameClient()->IsLocalClientId(Id);
		const int Flags = Character.m_ExtendedData.m_Flags;
		// 自己必须真的被冻结，候选队友还要排除身在水中但暂时免冻的角色。
		const bool Frozen = Character.m_ExtendedData.m_FreezeEnd != 0 || (Flags & CHARACTERFLAG_MOVEMENTS_DISABLED) ||
				    (!Local && (Flags & CHARACTERFLAG_IN_FREEZE));
		return {GameClient()->m_Teams.Team(Id), vec2((float)Character.m_Cur.m_X, (float)Character.m_Cur.m_Y),
			true, Local, Frozen};
	};

	const int64_t Now = time_get();
	for(int Conn : {IClient::CONN_MAIN, IClient::CONN_DUMMY})
	{
		const int Id = Conn == IClient::CONN_DUMMY && !Client()->DummyConnected() ? -1 : GameClient()->m_aLocalIds[Conn];
		const auto Local = PlayerAt(Id);
		m_GoresRescue.Observe(Conn, Id, Local.m_Playing && Local.m_Frozen, Conn == g_Config.m_ClDummy, Now, [&] {
			const int Rescuer = qm_gores_rescue::NearestTeammate(Local, PlayerAt);
			return Rescuer >= 0 && SendAutomaticWhisper(Conn, GameClient()->m_aClients[Rescuer].m_aName, g_Config.m_QmGoresRescueMessage);
		});
	}
}

void CTClient::OnNewSnapshot()
{
	CheckGoresRescue();
	CheckDuoPracticeRescue();
	// snapshot 处理期间不能同步触发全局 resize，延迟到下一次常规更新处理。
	QueueAspectApply();
	ApplyGoresFastInputLink();
	// Update volleyball
	bool IsVolleyBall = false;
	if(g_Config.m_QmVolleyBallBetterBall > 0 && g_Config.m_QmVolleyBallBetterBallSkin[0] != '\0')
	{
		if(g_Config.m_QmVolleyBallBetterBall > 1)
			IsVolleyBall = true;
		else
			IsVolleyBall = str_startswith_nocase(Client()->GetCurrentMap(), "volleyball");
	};
	for(auto &Client : GameClient()->m_aClients)
	{
		Client.m_IsVolleyBall = IsVolleyBall && Client.m_DeepFrozen;
	}
	// Update air rescue
	if(Client()->State() != IClient::STATE_DEMOPLAYBACK)
	{
		for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
		{
			const int ClientId = GameClient()->m_aLocalIds[Dummy];
			if(ClientId == -1)
				continue;
			const auto &Char = GameClient()->m_Snap.m_aCharacters[ClientId];
			if(!Char.m_Active)
				continue;
			if(Client()->GameTick(Dummy) % 10 != 0) // Works for both 25tps and 50tps
				continue;
			const auto &Client = GameClient()->m_aClients[ClientId];
			if(Client.m_FreezeEnd == -1) // You aren't safe when frozen
				continue;
			const vec2 NewPos = vec2(Char.m_Cur.m_X, Char.m_Cur.m_Y);
			// If new pos is under 2 tiles from old pos, don't record a new position
			if(!m_aAirRescuePositions[Dummy].empty())
			{
				const vec2 OldPos = m_aAirRescuePositions[Dummy].front();
				if(distance(NewPos, OldPos) < 64.0f)
					continue;
			}
			if(m_aAirRescuePositions[Dummy].size() >= 256)
				m_aAirRescuePositions[Dummy].pop_back();
			m_aAirRescuePositions[Dummy].push_front(NewPos);
		}
	}
}

void CTClient::RenderCenterLines()
{
	if(g_Config.m_QmShowCenter <= 0)
		return;

	if(GameClient()->m_Scoreboard.IsActive())
		return;

	Graphics()->TextureClear();

	float X0, Y0, X1, Y1;
	Graphics()->GetScreen(&X0, &Y0, &X1, &Y1);
	const float XMid = (X0 + X1) / 2.0f;
	const float YMid = (Y0 + Y1) / 2.0f;

	if(g_Config.m_QmShowCenterWidth == 0)
	{
		Graphics()->LinesBegin();
		IGraphics::CLineItem aLines[2] = {
			{XMid, Y0, XMid, Y1},
			{X0, YMid, X1, YMid}};
		Graphics()->SetColor(color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmShowCenterColor, true)));
		Graphics()->LinesDraw(aLines, std::size(aLines));
		Graphics()->LinesEnd();
	}
	else
	{
		const float W = g_Config.m_QmShowCenterWidth;
		Graphics()->QuadsBegin();
		IGraphics::CQuadItem aQuads[3] = {
			{XMid, mix(Y0, Y1, 0.25f) - W / 4.0f, W, (Y1 - Y0 - W) / 2.0f},
			{XMid, mix(Y0, Y1, 0.75f) + W / 4.0f, W, (Y1 - Y0 - W) / 2.0f},
			{XMid, YMid, X1 - X0, W}};
		Graphics()->SetColor(color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmShowCenterColor, true)));
		Graphics()->QuadsDraw(aQuads, std::size(aQuads));
		Graphics()->QuadsEnd();
	}
}

void CTClient::RenderCtfFlag(vec2 Pos, float Alpha, float Scale)
{
	// from CItems::RenderFlag
	const float Size = 42.0f * Scale;
	int QuadOffset;
	if(g_Config.m_QmFakeCtfFlags == 1)
	{
		Graphics()->TextureSet(GameClient()->m_GameSkin.m_SpriteFlagRed);
		QuadOffset = GameClient()->m_Items.m_RedFlagOffset;
	}
	else
	{
		Graphics()->TextureSet(GameClient()->m_GameSkin.m_SpriteFlagBlue);
		QuadOffset = GameClient()->m_Items.m_BlueFlagOffset;
	}
	Graphics()->QuadsSetRotation(0.0f);
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, Alpha);
	Graphics()->RenderQuadContainerAsSprite(GameClient()->m_Items.m_ItemsQuadContainerIndex, QuadOffset, Pos.x, Pos.y - Size * 0.75f, Scale, Scale);
}

void CTClient::ResetGoresDrownCounts()
{
	m_GoresDrownTracker.Reset();
	m_GoresDrownModeActive = false;
	m_aGoresDrownMap[0] = '\0';
}

void CTClient::UpdateGoresDrownCounts()
{
	if(Client()->State() != IClient::STATE_ONLINE)
		return;

	const char *pMap = Client()->GetCurrentMap();
	if(pMap != nullptr && str_comp(m_aGoresDrownMap, pMap) != 0)
	{
		ResetGoresDrownCounts();
		str_copy(m_aGoresDrownMap, pMap);
	}

	const bool IsGores = IsGoresDrownBoardMode();
	if(IsGores != m_GoresDrownModeActive)
	{
		ResetGoresDrownCounts();
		m_GoresDrownModeActive = IsGores;
		if(pMap != nullptr)
			str_copy(m_aGoresDrownMap, pMap);
	}
	if(!IsGores)
		return;

	const CCollision *pCollision = Collision();
	for(int ClientId = 0; ClientId < MAX_CLIENTS; ++ClientId)
	{
		const auto &Player = GameClient()->m_aClients[ClientId];
		const auto &Character = GameClient()->m_Snap.m_aCharacters[ClientId];
		const bool Active = Player.m_Active && GameClient()->m_Snap.m_apPlayerInfos[ClientId] != nullptr;
		const bool Hooking = Character.m_Active && (Character.m_Cur.m_HookState == HOOK_FLYING || Character.m_Cur.m_HookState == HOOK_GRABBED);
		QmObserveGoresDrownPlayer(m_GoresDrownTracker, *pCollision, ClientId, Active, Player.m_aName, Player.m_aClan, GameClient()->m_Teams.Team(ClientId),
			Character.m_Active, Player.m_FreezeEnd != 0, Hooking, vec2(static_cast<float>(Character.m_Cur.m_X), static_cast<float>(Character.m_Cur.m_Y)),
			g_Config.m_QmGoresDrownBoardIncludeTeam0 != 0);
	}
}

bool CTClient::IsGoresDrownBoardMode() const
{
	// 落水榜仅采用服务器模式判定，不让手动 Gores 工具开关扩大支持范围。
	return IsGoresGameMode();
}

bool CTClient::IsGoresGameMode() const
{
	const char *pGameType = GameClient()->m_GameInfo.m_aGameType;
	return pGameType != nullptr && pGameType[0] != '\0' && str_find_nocase(pGameType, "gores") != nullptr;
}

bool CTClient::IsGoresMapProgressMap() const
{
	if(IsGoresGameMode() || IsDDraceMapProgressMap())
		return true;

	const char *pMap = Client()->GetCurrentMap();
	return pMap != nullptr && str_comp_nocase(pMap, "NUT_race9") == 0;
}

bool CTClient::IsDDraceMapProgressMap() const
{
	const char *pMap = Client()->GetCurrentMap();
	return !IsGoresGameMode() && GameClient()->m_GameInfo.m_Race && GameClient()->m_GameInfo.m_PredictDDRace &&
	       (!pMap || str_comp_nocase(pMap, "NUT_race9") != 0);
}

bool CTClient::IsGoresModuleEnabled() const
{
	return g_Config.m_QmGores != 0;
}

bool CTClient::IsFastInputActive() const
{
	return g_Config.m_QmFastInput != 0;
}

bool CTClient::IsFastInputOthersActive() const
{
	return g_Config.m_QmFastInputOthers != 0;
}

bool CTClient::ShouldHideGoresGuides(bool ManualGuideVisible) const
{
	return ShouldHideGoresGuide(IsGoresModuleEnabled(), g_Config.m_QmGoresHideGuides != 0, ManualGuideVisible);
}

bool CTClient::HasExtraGoresWeapon() const
{
	if(Client()->State() != IClient::STATE_ONLINE || !GameClient()->m_Snap.m_pLocalCharacter)
		return false;
	const CCharacterCore &Core = GameClient()->m_PredictedPrevChar;
	return Core.m_aWeapons[WEAPON_SHOTGUN].m_Got ||
	       Core.m_aWeapons[WEAPON_GRENADE].m_Got ||
	       Core.m_aWeapons[WEAPON_LASER].m_Got ||
	       Core.m_aWeapons[WEAPON_NINJA].m_Got;
}

EQmGoresWeaponCycle CTClient::GoresWeaponCycle() const
{
	if(Client()->State() != IClient::STATE_ONLINE ||
		GameClient()->m_Snap.m_SpecInfo.m_Active ||
		GameClient()->m_Snap.m_pLocalCharacter == nullptr ||
		!IsGoresModuleEnabled() ||
		g_Config.m_QmGoresAutoWeaponSwitch == 0)
		return EQmGoresWeaponCycle::OFF;
	return QmResolveGoresWeaponCycle(GameClient()->IsFngServer(), HasExtraGoresWeapon(), g_Config.m_QmGoresDisableIfWeapons != 0);
}

bool CTClient::ShouldAppendGoresPrevWeapon() const
{
	return GoresWeaponCycle() == EQmGoresWeaponCycle::RETURN_TO_GUN;
}

bool CTClient::IsGoresWeaponCycleActive() const
{
	return GoresWeaponCycle() != EQmGoresWeaponCycle::OFF;
}

bool CTClient::ShouldSkipGoresHammerSwitchAnimation(int ClientId, int PreviousWeapon, int CurrentWeapon) const
{
	// 只作用于自己的武器循环：动画范围设成"所有玩家"时不应连带压掉别人的切换动画。
	return ClientId >= 0 &&
	       ClientId == GameClient()->m_aLocalIds[g_Config.m_ClDummy] &&
	       QmShouldSkipGoresHammerSwitchAnimation(g_Config.m_QmGoresSuppressSwitchAnim != 0, IsGoresWeaponCycleActive(), PreviousWeapon, CurrentWeapon);
}

void CTClient::UpdateGoresWeaponCycle()
{
	const int Dummy = g_Config.m_ClDummy;
	CNetObj_PlayerInput &Input = GameClient()->m_Controls.m_aInputData[Dummy];
	const bool FireHeld = (Input.m_Fire & 1) != 0;
	const bool FireJustPressed = FireHeld && !m_aPrevFireForGores[Dummy];
	m_aPrevFireForGores[Dummy] = FireHeld;
	if(ShouldReleaseQmGoresHammerWakeupFire(m_aGoresHammerWakeupFirePendingRelease[Dummy], Input.m_Fire))
		Input.m_Fire = QmGoresHammerWakeupReleaseFireState(Input.m_Fire);
	m_aGoresHammerWakeupFirePendingRelease[Dummy] = false;

	const auto Cycle = GoresWeaponCycle();
	const bool GoresCycleActive = Cycle == EQmGoresWeaponCycle::RETURN_TO_GUN;
	const bool MultiWeaponPulseActive = Cycle == EQmGoresWeaponCycle::HAMMER_PULSE;
	if(!GoresCycleActive && !MultiWeaponPulseActive)
	{
		for(bool &WasInFreeze : m_aWasInFreezeForGoresHammer)
			WasInFreeze = false;
		m_aGoresHasPreHammerWeapon[Dummy] = false;
		return;
	}

	const int ClientId = GameClient()->m_aLocalIds[Dummy];
	bool InFreeze = false;
	bool ExternalHammerWakeup = false;
	if(ClientId >= 0 && ClientId < MAX_CLIENTS && GameClient()->m_aClients[ClientId].m_Active)
	{
		InFreeze = GameClient()->m_aClients[ClientId].m_FreezeEnd != 0;
		const bool JustUnfrozen = m_aWasInFreezeForGoresHammer[Dummy] && !InFreeze;
		ExternalHammerWakeup = JustUnfrozen && DetectFreezeWakeupType(GameClient(), ClientId, Client()->GameTick(Dummy)) == EFreezeWakeupType::EXTERNAL_HAMMER;
	}

	const bool CurrentWeaponIsHammer = GameClient()->m_Snap.m_pLocalCharacter->m_Weapon == WEAPON_HAMMER;
	if(ShouldPulseGoresHammerOnFire(MultiWeaponPulseActive, FireJustPressed, CurrentWeaponIsHammer, ExternalHammerWakeup))
	{
		m_aGoresPreHammerWeapon[Dummy] = GameClient()->m_Snap.m_pLocalCharacter->m_Weapon;
		m_aGoresHasPreHammerWeapon[Dummy] = true;
		Input.m_WantedWeapon = WEAPON_HAMMER + 1;
		Input.m_Fire = QmGoresHammerWakeupFireState(Input.m_Fire);
		m_aGoresHammerWakeupFirePendingRelease[Dummy] = !FireHeld;
		m_aWasInFreezeForGoresHammer[Dummy] = InFreeze;
		return;
	}

	if(ShouldRestoreGoresWeaponAfterHammer(CurrentWeaponIsHammer, m_aGoresHasPreHammerWeapon[Dummy]))
	{
		const int RestoreWeapon = GoresRestoreWeaponAfterHammer(m_aGoresPreHammerWeapon[Dummy], true);
		GameClient()->m_Controls.m_aInputData[Dummy].m_WantedWeapon = RestoreWeapon + 1;
		m_aGoresHasPreHammerWeapon[Dummy] = false;
		m_aWasInFreezeForGoresHammer[Dummy] = InFreeze;
		return;
	}

	if(!GoresCycleActive)
	{
		m_aWasInFreezeForGoresHammer[Dummy] = InFreeze;
		return;
	}

	const bool HammerRequested = Input.m_WantedWeapon == WEAPON_HAMMER + 1;
	if(ShouldTriggerQmGoresHammerWakeup(GoresCycleActive, HammerRequested, ExternalHammerWakeup))
	{
		Input.m_WantedWeapon = WEAPON_HAMMER + 1;
		Input.m_Fire = QmGoresHammerWakeupFireState(Input.m_Fire);
		m_aGoresHammerWakeupFirePendingRelease[Dummy] = !FireHeld;
		m_aWasInFreezeForGoresHammer[Dummy] = InFreeze;
		return;
	}

	if(ShouldKeepQmGoresHammerInFreeze(GoresCycleActive, InFreeze, HammerRequested))
	{
		m_aWasInFreezeForGoresHammer[Dummy] = InFreeze;
		return;
	}

	if(GameClient()->m_Snap.m_pLocalCharacter->m_Weapon == WEAPON_HAMMER)
	{
		const int RestoreWeapon = GoresRestoreWeaponAfterHammer(m_aGoresPreHammerWeapon[Dummy], m_aGoresHasPreHammerWeapon[Dummy]);
		GameClient()->m_Controls.m_aInputData[Dummy].m_WantedWeapon = RestoreWeapon + 1;
		m_aGoresHasPreHammerWeapon[Dummy] = false;
	}

	m_aWasInFreezeForGoresHammer[Dummy] = InFreeze;
}

bool CTClient::IsGoresMapProgressEnabled() const
{
	return g_Config.m_QmPlayerStatsMapProgress && IsGoresMapProgressMap();
}

bool CTClient::IsGoresRelativeProgressEnabled() const
{
	return g_Config.m_QmGoresRelativeProgress != 0 && IsGoresDrownBoardMode();
}

bool CTClient::HasGoresDistanceField() const
{
	const CCollision *pCollision = Collision();
	if(!pCollision || !m_GoresDistanceFieldValid || IsDDraceMapProgressMap() || !IsGoresDistanceFieldBuildContextCurrent())
		return false;
	const int Width = pCollision->GetWidth();
	const int Height = pCollision->GetHeight();
	const int64_t MapCellCount64 = (int64_t)Width * Height;
	if(MapCellCount64 <= 0 || MapCellCount64 > std::numeric_limits<int>::max())
		return false;
	return m_GoresDistanceFieldWidth == Width &&
	       m_GoresDistanceFieldHeight == Height &&
	       m_vGoresDistanceToFinish.size() == (size_t)MapCellCount64;
}

int CTClient::QueryGoresDistanceToFinish(vec2 Pos) const
{
	if(!HasGoresDistanceField())
		return -1;
	const CCollision *pCollision = Collision();
	const int Index = pCollision->GetPureMapIndex(Pos);
	if(Index < 0 || Index >= (int)m_vGoresDistanceToFinish.size())
		return -1;
	const int Length = m_vGoresDistanceToFinish[(size_t)Index];
	return Length == QmMapProgress::INF ? -1 : Length;
}

int CTClient::GoresMapProgressClientId(int Slot) const
{
	if(Slot < NUM_DUMMIES)
		return GameClient()->m_aLocalIds[Slot];
	const auto &Spec = GameClient()->m_Snap.m_SpecInfo;
	return QmMapProgress::ResolveClientId(-1, Spec.m_Active, Spec.m_SpectatorId);
}

int CTClient::GoresMapProgressSlot(int Dummy) const
{
	const int Idx = std::clamp(Dummy, 0, NUM_DUMMIES - 1);
	return Idx == g_Config.m_ClDummy && GoresMapProgressClientId(NUM_DUMMIES) >= 0 ? NUM_DUMMIES : Idx;
}

std::optional<vec2> CTClient::GoresMapProgressPosition(int ClientId) const
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return std::nullopt;
	std::optional<vec2> CharacterPosition;
	std::optional<vec2> SpecCharacterPosition;
	std::optional<vec2> SpectatorPosition;
	const auto &Character = GameClient()->m_Snap.m_aCharacters[ClientId];
	if(Character.m_Active)
		CharacterPosition = vec2((float)Character.m_Cur.m_X, (float)Character.m_Cur.m_Y);
	if(ClientId == GoresMapProgressClientId(NUM_DUMMIES))
	{
		const auto &Client = GameClient()->m_aClients[ClientId];
		if(Client.m_SpecCharPresent)
			SpecCharacterPosition = Client.m_SpecChar;
		const auto *pSpectator = GameClient()->m_Snap.m_pSpectatorInfo;
		// 跟随坐标必须属于当前目标，切换目标时不能沿用上一人的位置。
		if(pSpectator && pSpectator->m_SpectatorId == ClientId)
			SpectatorPosition = vec2((float)pSpectator->m_X, (float)pSpectator->m_Y);
	}
	return QmMapProgress::ResolvePosition(CharacterPosition, SpecCharacterPosition, SpectatorPosition);
}

bool CTClient::HasGoresMapProgress(int Dummy) const
{
	const int Slot = GoresMapProgressSlot(Dummy);
	const int ClientId = GoresMapProgressClientId(Slot);
	return GoresMapProgressPosition(ClientId).has_value() &&
	       m_aMapProgressClientId[Slot] == ClientId && m_aGoresMapProgressValid[Slot];
}

bool CTClient::IsGoresMapProgressDebugRouteEnabled() const
{
	return IsGoresMapProgressMap() && g_Config.m_QmPlayerStatsMapProgressDbgRoute != 0;
}

void CTClient::InvalidateGoresDistanceField()
{
	ResetDDraceMapProgress();
	m_GoresDistanceFieldValid = false;
	m_GoresDistanceFieldAttempted = false;
	m_GoresDistanceFieldNextBuildTryTick = 0;
	ResetGoresDistanceFieldBuild();
	for(int i = 0; i < NUM_DUMMIES; ++i)
	{
		m_aGoresWasOnStartLastTick[i] = false;
		m_aGoresRunStarted[i] = false;
		m_aGoresRunStartDistanceToFinish[i] = 0;
		m_aGoresMapProgressValid[i] = false;
		m_aGoresMapProgress[i] = 0.0f;
	}
	m_aGoresMapProgressValid[NUM_DUMMIES] = false;
	m_aGoresMapProgress[NUM_DUMMIES] = 0.0f;
}

void CTClient::EnsureGoresDistanceField()
{
	if(Client()->State() != IClient::STATE_ONLINE || !IsGoresMapProgressMap() || IsDDraceMapProgressMap())
		return;

	const char *pCurrentMap = Client()->GetCurrentMap();
	const char *pMap = pCurrentMap ? pCurrentMap : "";
	if(str_comp(m_aGoresDistanceFieldMap, pMap) != 0 || m_QmDDraceProgressMap.Size() > 0 ||
		(m_GoresDistanceFieldValid && !IsGoresDistanceFieldBuildContextCurrent()))
	{
		InvalidateGoresDistanceField();
		str_copy(m_aGoresDistanceFieldMap, pMap, sizeof(m_aGoresDistanceFieldMap));
	}

	if(m_GoresDistanceFieldValid)
		return;

	const int64_t Now = time_get();
	if(m_GoresDistanceFieldBuildStage == EGoresDistanceFieldBuildStage::IDLE && m_GoresDistanceFieldAttempted && Now < m_GoresDistanceFieldNextBuildTryTick)
		return;

	try
	{
		if(m_GoresDistanceFieldBuildStage == EGoresDistanceFieldBuildStage::IDLE)
		{
			m_GoresDistanceFieldAttempted = true;
			StartGoresDistanceFieldBuild();
		}
		ContinueGoresDistanceFieldBuild();
	}
	catch(const std::bad_alloc &)
	{
		FailGoresDistanceFieldBuild();
	}
	catch(const std::length_error &)
	{
		FailGoresDistanceFieldBuild();
	}
	if(m_GoresDistanceFieldValid || m_GoresDistanceFieldBuildStage != EGoresDistanceFieldBuildStage::IDLE)
		m_GoresDistanceFieldNextBuildTryTick = 0;
	else
		m_GoresDistanceFieldNextBuildTryTick = Now + time_freq();
}

void CTClient::ResetGoresDistanceFieldBuild()
{
	ReleaseGoresDistanceFieldVisualLayerData();
	m_GoresDistanceFieldBuildStage = EGoresDistanceFieldBuildStage::IDLE;
	m_GoresDistanceFieldBuildMapSize = 0;
	m_GoresDistanceFieldBuildCursor = 0;
	m_GoresDistanceFieldBuildGroup = 0;
	m_GoresDistanceFieldBuildLayer = 0;
	m_GoresDistanceFieldBuildLoadedVisualLayerData = -1;
	m_GoresDistanceFieldBuildHadStart = false;
	if(!m_GoresDistanceFieldValid)
	{
		m_GoresDistanceFieldWidth = 0;
		m_GoresDistanceFieldHeight = 0;
		m_GoresStartDistanceToFinish = -1;
		std::vector<unsigned char>().swap(m_vGoresCMap);
		std::vector<int>().swap(m_vGoresDistanceToFinish);
		std::vector<int>().swap(m_vGoresRouteNext);
		m_GoresRouteStartIndex.Reset();
		m_pGoresDistanceFieldBuildMap = nullptr;
		m_pGoresDistanceFieldBuildGameLayer = nullptr;
		m_pGoresDistanceFieldBuildFrontLayer = nullptr;
		m_pGoresDistanceFieldBuildTeleLayer = nullptr;
	}
	m_GoresTerrainBuilder = {};
	std::vector<int>().swap(m_vGoresTerrainPenalty);
	std::vector<TGoresDistanceNode>().swap(m_vGoresFrontier);
	m_GoresDistanceFieldBuildPendingTeleNumber = 0;
	m_GoresDistanceFieldBuildPendingTeleCursor = 0;
	m_GoresDistanceFieldBuildPendingTeleOut = -1;
	m_GoresDistanceFieldBuildPendingTeleCost = {};
	m_aGoresDistanceFieldBuildHasTeleOut.fill(false);
	std::vector<unsigned char>().swap(m_vGoresDistanceFieldBuildRestrictions);
	m_GoresDebugRouteVisited.Reset();
	m_vGoresDistanceFieldBuildWaterImages.clear();
	m_vGoresDistanceFieldBuildFinishIndices.clear();
	m_vvGoresDistanceFieldBuildDirectTeleInputs.clear();
	m_GoresDistanceFieldBuildQueue = {};
}

void CTClient::ReleaseGoresDistanceFieldVisualLayerData()
{
	if(m_GoresDistanceFieldBuildLoadedVisualLayerData < 0)
		return;
	if(const CLayers *pLayers = Layers())
	{
		if(IMap *pMap = pLayers->Map())
		{
			if(pMap == m_pGoresDistanceFieldBuildMap)
				pMap->UnloadData(m_GoresDistanceFieldBuildLoadedVisualLayerData);
		}
	}
	m_GoresDistanceFieldBuildLoadedVisualLayerData = -1;
}

void CTClient::StartGoresDistanceFieldBuild()
{
	m_GoresDistanceFieldValid = false;
	ResetGoresDistanceFieldBuild();

	const CCollision *pCollision = Collision();
	if(!pCollision)
		return;

	const CTile *pGame = pCollision->GameLayer();
	if(!pGame)
		return;
	const CTile *pFront = pCollision->FrontLayer();
	const CTeleTile *pTele = pCollision->TeleLayer();

	const int Width = pCollision->GetWidth();
	const int Height = pCollision->GetHeight();
	if(Width <= 0 || Height <= 0)
		return;

	const int64_t MapSize64 = (int64_t)Width * Height;
	if(MapSize64 <= 0 || MapSize64 > std::numeric_limits<int>::max())
		return;
	const int MapSize = (int)MapSize64;

	m_pGoresDistanceFieldBuildMap = Layers() ? Layers()->Map() : nullptr;
	m_pGoresDistanceFieldBuildGameLayer = pGame;
	m_pGoresDistanceFieldBuildFrontLayer = pFront;
	m_pGoresDistanceFieldBuildTeleLayer = pTele;
	m_vGoresCMap.reserve((size_t)MapSize);
	m_vGoresDistanceFieldBuildRestrictions.reserve((size_t)MapSize);
	m_vGoresDistanceFieldBuildFinishIndices.reserve(16);
	m_GoresDistanceFieldBuildMapSize = MapSize;
	m_GoresDistanceFieldWidth = Width;
	m_GoresDistanceFieldHeight = Height;
	m_GoresDistanceFieldBuildStage = EGoresDistanceFieldBuildStage::SCAN_TILES;
}

void CTClient::ContinueGoresDistanceFieldBuild()
{
	if(!IsGoresDistanceFieldBuildContextCurrent())
	{
		FailGoresDistanceFieldBuild();
		return;
	}

	switch(m_GoresDistanceFieldBuildStage)
	{
	case EGoresDistanceFieldBuildStage::IDLE:
		return;
	case EGoresDistanceFieldBuildStage::SCAN_TILES:
		StepGoresDistanceFieldTileScan(GORES_DISTANCE_FIELD_TILE_SCAN_BUDGET);
		break;
	case EGoresDistanceFieldBuildStage::SCAN_VISUAL_LAYERS:
		StepGoresDistanceFieldVisualLayers(GORES_DISTANCE_FIELD_VISUAL_TILE_BUDGET);
		break;
	case EGoresDistanceFieldBuildStage::BUILD_TERRAIN:
		StepGoresDistanceFieldTerrain(TERRAIN_SCAN_BUDGET);
		break;
	case EGoresDistanceFieldBuildStage::INIT_QUEUE:
		StepGoresDistanceFieldQueueInit(GORES_DISTANCE_FIELD_QUEUE_INIT_BUDGET);
		break;
	case EGoresDistanceFieldBuildStage::DIJKSTRA:
		StepGoresDistanceFieldDijkstra(GORES_DISTANCE_FIELD_DIJKSTRA_BUDGET);
		break;
	case EGoresDistanceFieldBuildStage::CHECK_REACHABLE_START:
		StepGoresDistanceFieldReachableStartCheck(GORES_DISTANCE_FIELD_REACHABLE_SCAN_BUDGET);
		break;
	}
}

bool CTClient::IsGoresDistanceFieldBuildContextCurrent() const
{
	if(!m_GoresDistanceFieldValid && m_GoresDistanceFieldBuildStage == EGoresDistanceFieldBuildStage::IDLE)
		return true;
	const CCollision *pCollision = Collision();
	if(!pCollision)
		return false;
	if(pCollision->GetWidth() != m_GoresDistanceFieldWidth ||
		pCollision->GetHeight() != m_GoresDistanceFieldHeight)
		return false;
	if(pCollision->GameLayer() != m_pGoresDistanceFieldBuildGameLayer ||
		pCollision->FrontLayer() != m_pGoresDistanceFieldBuildFrontLayer ||
		pCollision->TeleLayer() != m_pGoresDistanceFieldBuildTeleLayer)
		return false;
	const CLayers *pLayers = Layers();
	return (pLayers ? pLayers->Map() : nullptr) == m_pGoresDistanceFieldBuildMap;
}

void CTClient::FailGoresDistanceFieldBuild()
{
	m_GoresDistanceFieldValid = false;
	ResetGoresDistanceFieldBuild();
}

void CTClient::CompleteGoresDistanceFieldBuild()
{
	++m_GoresDebugRouteRevision;
	m_GoresDistanceFieldValid = true;
	ResetGoresDistanceFieldBuild();
}

void CTClient::StepGoresDistanceFieldTileScan(int Budget)
{
	const CCollision *pCollision = Collision();
	if(!pCollision || m_GoresDistanceFieldBuildMapSize <= 0)
	{
		FailGoresDistanceFieldBuild();
		return;
	}

	const CTile *pGame = pCollision->GameLayer();
	if(!pGame)
	{
		FailGoresDistanceFieldBuild();
		return;
	}
	const CTile *pFront = pCollision->FrontLayer();
	const CTeleTile *pTele = pCollision->TeleLayer();
	const int MapSize = m_GoresDistanceFieldBuildMapSize;
	const int Width = m_GoresDistanceFieldWidth;
	const auto FrontAt = [&](int Index) { return pFront ? pFront[Index].m_Index : (unsigned char)TILE_AIR; };
	const auto IsDeath = [&](int Index) { return pGame[Index].m_Index == TILE_DEATH || FrontAt(Index) == TILE_DEATH; };
	const int Start = m_GoresDistanceFieldBuildCursor;
	ConsumeQmBudgetedWork(m_GoresDistanceFieldBuildCursor, MapSize, std::min(Budget, MapSize - Start));
	m_vGoresCMap.resize((size_t)m_GoresDistanceFieldBuildCursor);
	m_vGoresDistanceFieldBuildRestrictions.resize((size_t)m_GoresDistanceFieldBuildCursor);
	for(int Index = Start; Index < m_GoresDistanceFieldBuildCursor; ++Index)
	{
		const int Tile = pGame[Index].m_Index;
		const int FrontTile = FrontAt(Index);
		// 顺带记录潜在起点（游戏层/前景层同格只记一次），供路线显示按需查询，避免每帧全图扫描。
		const bool IsStart = m_GoresRouteStartIndex.AddTile(Index, Tile, FrontTile);
		const bool IsFinish = Tile == TILE_FINISH || FrontTile == TILE_FINISH;
		unsigned char &Flags = m_vGoresCMap[(size_t)Index];
		if(IsDeath(Index))
			Flags |= GORES_ROUTE_DEATH;
		if(QmMapProgress::IsSolidGround(Tile, FrontTile))
			Flags |= GORES_ROUTE_WALL;
		if(QmMapProgress::IsWaterTile(Tile) || QmMapProgress::IsWaterTile(FrontTile))
			Flags |= GORES_ROUTE_WATER;
		if((Flags & (GORES_ROUTE_DEATH | GORES_ROUTE_WALL)) || !HasGoresTeeClearance(pCollision, pGame, pFront, Index))
			Flags |= GORES_ROUTE_BLOCKED;
		else
		{
			if(QmMapProgress::NearDeathTile(Index, Width, MapSize, IsDeath))
				Flags |= GORES_ROUTE_NEAR_DEATH;
			const int Restrictions = pCollision->GetMoveRestrictions(nullptr, nullptr, pCollision->GetPos(Index), 18.0f, Index);
			m_vGoresDistanceFieldBuildRestrictions[(size_t)Index] = (unsigned char)Restrictions;
			const bool SolidBelow = Index < MapSize - Width && QmMapProgress::IsSolidGround(pGame[Index + Width].m_Index, FrontAt(Index + Width));
			if(QmMapProgress::IsSupportedGround((Flags & GORES_ROUTE_WATER) != 0, SolidBelow, Restrictions))
				Flags |= GORES_ROUTE_SUPPORTED;
			if(IsStart)
				m_GoresDistanceFieldBuildHadStart = true;
			if(IsFinish)
				m_vGoresDistanceFieldBuildFinishIndices.push_back(Index);
		}

		if(pTele)
		{
			const int TeleType = pTele[Index].m_Type;
			const int TeleNumber = pTele[Index].m_Number;
			if(IsDirectTeleportInputTileForGoresDistanceField(TeleType) && TeleNumber > 0)
			{
				if((int)m_vvGoresDistanceFieldBuildDirectTeleInputs.size() < TeleNumber)
					m_vvGoresDistanceFieldBuildDirectTeleInputs.resize(TeleNumber);
				m_vvGoresDistanceFieldBuildDirectTeleInputs[(size_t)TeleNumber - 1].push_back(Index);
			}
			else if(TeleType == TILE_TELEOUT && TeleNumber > 0)
				m_aGoresDistanceFieldBuildHasTeleOut[(size_t)TeleNumber] = true;
		}
	}

	if(m_GoresDistanceFieldBuildCursor < MapSize)
		return;

	if(!m_GoresDistanceFieldBuildHadStart || m_vGoresDistanceFieldBuildFinishIndices.empty())
	{
		FailGoresDistanceFieldBuild();
		return;
	}

	m_GoresDistanceFieldBuildCursor = 0;
	m_GoresDistanceFieldBuildGroup = 0;
	m_GoresDistanceFieldBuildLayer = 0;
	m_GoresDistanceFieldBuildStage = EGoresDistanceFieldBuildStage::SCAN_VISUAL_LAYERS;
}

void CTClient::StepGoresDistanceFieldVisualLayers(int Budget)
{
	if(m_GoresDistanceFieldBuildMapSize <= 0)
	{
		FailGoresDistanceFieldBuild();
		return;
	}

	if(const CLayers *pLayers = Layers())
	{
		if(IMap *pMap = pLayers->Map())
		{
			if(m_vGoresDistanceFieldBuildWaterImages.empty())
			{
				int ImageStart = 0;
				int ImageCount = 0;
				pMap->GetType(MAPITEMTYPE_IMAGE, &ImageStart, &ImageCount);
				m_vGoresDistanceFieldBuildWaterImages.assign((size_t)std::max(ImageCount, 0), 0);
				const auto DataIndex = [](const CMapItemLayerTilemap *pLayer, auto pIndex) {
					return pLayer ? pLayer->*pIndex : -1;
				};
				const std::array aCollisionDataIndices{
					DataIndex(pLayers->GameLayer(), &CMapItemLayerTilemap::m_Data),
					DataIndex(pLayers->FrontLayer(), &CMapItemLayerTilemap::m_Front),
					DataIndex(pLayers->TeleLayer(), &CMapItemLayerTilemap::m_Tele),
					DataIndex(pLayers->SpeedupLayer(), &CMapItemLayerTilemap::m_Speedup),
					DataIndex(pLayers->SwitchLayer(), &CMapItemLayerTilemap::m_Switch),
					DataIndex(pLayers->TuneLayer(), &CMapItemLayerTilemap::m_Tune),
				};
				for(int ImageIndex = 0; ImageIndex < ImageCount; ++ImageIndex)
				{
					const auto ImageItem = MapRenderItems::ReadImage(*pMap, ImageStart + ImageIndex);
					// 碰撞层在整张地图的使用期间借用这些数据。
					if(!ImageItem || std::find(aCollisionDataIndices.begin(), aCollisionDataIndices.end(), ImageItem->m_ImageName) != aCollisionDataIndices.end())
						continue;

					const char *pImageName = pMap->GetDataString(ImageItem->m_ImageName);
					m_vGoresDistanceFieldBuildWaterImages[(size_t)ImageIndex] = IsGoresWaterImage(pImageName);
					pMap->UnloadData(ImageItem->m_ImageName);
				}
			}

			int WorkLeft = std::max(0, Budget);
			for(; m_GoresDistanceFieldBuildGroup < pLayers->NumGroups(); ++m_GoresDistanceFieldBuildGroup)
			{
				const CMapItemGroup *pGroup = pLayers->GetGroup(m_GoresDistanceFieldBuildGroup);
				if(!pGroup)
					continue;

				for(; m_GoresDistanceFieldBuildLayer < pGroup->m_NumLayers; ++m_GoresDistanceFieldBuildLayer)
				{
					const CMapItemLayer *pLayer = pLayers->GetLayer(pGroup->m_StartLayer + m_GoresDistanceFieldBuildLayer);
					if(!pLayer || pLayer->m_Type != LAYERTYPE_TILES)
						continue;

					const auto *pTilemap = reinterpret_cast<const CMapItemLayerTilemap *>(pLayer);
					if(pTilemap->m_Flags != 0 ||
						pTilemap->m_Width != m_GoresDistanceFieldWidth ||
						pTilemap->m_Height != m_GoresDistanceFieldHeight ||
						pTilemap->m_Image < 0 ||
						pTilemap->m_Image >= (int)m_vGoresDistanceFieldBuildWaterImages.size())
						continue;

					if(!m_vGoresDistanceFieldBuildWaterImages[(size_t)pTilemap->m_Image])
						continue;

					if(pMap->GetDataSize(pTilemap->m_Data) / (int)sizeof(CTile) < m_GoresDistanceFieldBuildMapSize)
						continue;

					if(m_GoresDistanceFieldBuildLoadedVisualLayerData != pTilemap->m_Data)
					{
						ReleaseGoresDistanceFieldVisualLayerData();
						m_GoresDistanceFieldBuildLoadedVisualLayerData = pTilemap->m_Data;
					}
					const CTile *pLayerTiles = static_cast<const CTile *>(pMap->GetData(pTilemap->m_Data));
					if(!pLayerTiles)
					{
						ReleaseGoresDistanceFieldVisualLayerData();
						continue;
					}

					const int End = m_GoresDistanceFieldBuildCursor + std::min(m_GoresDistanceFieldBuildMapSize - m_GoresDistanceFieldBuildCursor, WorkLeft);
					for(int Index = m_GoresDistanceFieldBuildCursor; Index < End; ++Index)
					{
						if(pLayerTiles[Index].m_Index == TILE_AIR)
							continue;

						m_vGoresCMap[(size_t)Index] |= GORES_ROUTE_WATER;
					}

					WorkLeft -= End - m_GoresDistanceFieldBuildCursor;
					m_GoresDistanceFieldBuildCursor = End;
					if(m_GoresDistanceFieldBuildCursor < m_GoresDistanceFieldBuildMapSize)
						return;
					ReleaseGoresDistanceFieldVisualLayerData();
					m_GoresDistanceFieldBuildCursor = 0;
					if(WorkLeft <= 0)
					{
						++m_GoresDistanceFieldBuildLayer;
						return;
					}
				}
				m_GoresDistanceFieldBuildLayer = 0;
			}
		}
	}

	m_vGoresTerrainPenalty.reserve((size_t)m_GoresDistanceFieldBuildMapSize);
	m_vGoresDistanceToFinish.reserve((size_t)m_GoresDistanceFieldBuildMapSize);
	m_vGoresRouteNext.reserve((size_t)m_GoresDistanceFieldBuildMapSize);
	m_GoresDistanceFieldBuildStage = EGoresDistanceFieldBuildStage::BUILD_TERRAIN;
}

void CTClient::StepGoresDistanceFieldTerrain(int Budget)
{
	const auto Read = [&](int Index) {
		const unsigned char Flags = m_vGoresCMap[(size_t)Index];
		return QmMapProgress::STerrainSource{(Flags & GORES_ROUTE_DEATH) != 0, (Flags & GORES_ROUTE_WATER) != 0, (Flags & GORES_ROUTE_WALL) != 0};
	};
	const auto Write = [&](int, int Penalty) {
		m_vGoresTerrainPenalty.push_back(Penalty);
		m_vGoresDistanceToFinish.push_back(QmMapProgress::INF);
		m_vGoresRouteNext.push_back(-1);
	};
	if(!m_GoresTerrainBuilder.Step(m_GoresDistanceFieldWidth, m_GoresDistanceFieldBuildMapSize, Budget, Read, Write))
		return;
	m_GoresDistanceFieldBuildCursor = 0;
	m_GoresDistanceFieldBuildStage = EGoresDistanceFieldBuildStage::INIT_QUEUE;
}

void CTClient::RelaxGoresDistance(int Index, int Next, const QmMapProgress::SRouteCost &Cost)
{
	if((m_vGoresCMap[(size_t)Index] & (GORES_ROUTE_BLOCKED | GORES_ROUTE_SETTLED)) || Cost.m_Length == QmMapProgress::INF)
		return;

	// 只为已入队但尚未结算的格子保存完整代价。结算前长度槽暂存其在候选表中的位置。
	int &Slot = m_vGoresDistanceToFinish[(size_t)Index];
	if(Slot == QmMapProgress::INF)
	{
		Slot = (int)m_vGoresFrontier.size();
		m_vGoresFrontier.emplace_back(Cost, Index);
	}
	else
	{
		auto &Best = m_vGoresFrontier[(size_t)Slot].first;
		if(!(Cost < Best))
			return;
		Best = Cost;
	}
	m_vGoresRouteNext[(size_t)Index] = Next;
	m_GoresDistanceFieldBuildQueue.emplace(Cost, Index);
}

void CTClient::StepGoresDistanceFieldQueueInit(int Budget)
{
	constexpr auto Zero = QmMapProgress::SRouteCost::Zero();
	const int Total = (int)m_vGoresDistanceFieldBuildFinishIndices.size();
	const int End = m_GoresDistanceFieldBuildCursor + std::clamp(Budget, 0, Total - m_GoresDistanceFieldBuildCursor);
	for(int Cursor = m_GoresDistanceFieldBuildCursor; Cursor < End; ++Cursor)
	{
		const int FinishIndex = m_vGoresDistanceFieldBuildFinishIndices[(size_t)Cursor];
		RelaxGoresDistance(FinishIndex, -1, Zero);
	}
	m_GoresDistanceFieldBuildCursor = End;
	if(m_GoresDistanceFieldBuildCursor < Total)
		return;

	if(m_GoresDistanceFieldBuildQueue.empty())
	{
		FailGoresDistanceFieldBuild();
		return;
	}
	m_GoresDistanceFieldBuildStage = EGoresDistanceFieldBuildStage::DIJKSTRA;
}

void CTClient::StepGoresDistanceFieldDijkstra(int Budget)
{
	const CCollision *pCollision = Collision();
	if(!pCollision || !pCollision->GameLayer() || m_GoresDistanceFieldWidth <= 0)
	{
		FailGoresDistanceFieldBuild();
		return;
	}
	const CTeleTile *pTele = pCollision->TeleLayer();
	const int Width = m_GoresDistanceFieldWidth;
	const int Height = m_GoresDistanceFieldHeight;

	int WorkLeft = std::max(0, Budget);
	while(WorkLeft > 0)
	{
		if(m_GoresDistanceFieldBuildPendingTeleNumber > 0)
		{
			const int TeleIndex = m_GoresDistanceFieldBuildPendingTeleNumber - 1;
			if(TeleIndex < 0 || TeleIndex >= (int)m_vvGoresDistanceFieldBuildDirectTeleInputs.size())
			{
				m_GoresDistanceFieldBuildPendingTeleNumber = 0;
				m_GoresDistanceFieldBuildPendingTeleCursor = 0;
				continue;
			}
			const auto &vInputs = m_vvGoresDistanceFieldBuildDirectTeleInputs[(size_t)TeleIndex];
			while(WorkLeft > 0 && m_GoresDistanceFieldBuildPendingTeleCursor < (int)vInputs.size())
			{
				--WorkLeft;
				RelaxGoresDistance(vInputs[(size_t)m_GoresDistanceFieldBuildPendingTeleCursor], m_GoresDistanceFieldBuildPendingTeleOut, m_GoresDistanceFieldBuildPendingTeleCost);
				++m_GoresDistanceFieldBuildPendingTeleCursor;
			}
			if(m_GoresDistanceFieldBuildPendingTeleCursor < (int)vInputs.size())
				return;
			m_GoresDistanceFieldBuildPendingTeleNumber = 0;
			m_GoresDistanceFieldBuildPendingTeleCursor = 0;
			continue;
		}

		if(m_GoresDistanceFieldBuildQueue.empty())
			break;

		{
			--WorkLeft;
			const auto CurDistance = m_GoresDistanceFieldBuildQueue.top().first;
			const int Cur = m_GoresDistanceFieldBuildQueue.top().second;
			m_GoresDistanceFieldBuildQueue.pop();
			// 所有边的各项增量都非负，首次出队即为最优。旧队列项由结算位过滤。
			if(m_vGoresCMap[(size_t)Cur] & GORES_ROUTE_SETTLED)
				continue;
			m_vGoresCMap[(size_t)Cur] |= GORES_ROUTE_SETTLED;
			const int Slot = m_vGoresDistanceToFinish[(size_t)Cur];
			const auto &Last = m_vGoresFrontier.back();
			m_vGoresFrontier[(size_t)Slot] = Last;
			m_vGoresDistanceToFinish[(size_t)Last.second] = Slot;
			m_vGoresFrontier.pop_back();
			m_vGoresDistanceToFinish[(size_t)Cur] = CurDistance.m_Length;

			const int X = Cur % Width;
			const int Y = Cur / Width;
			const unsigned char Flags = m_vGoresCMap[(size_t)Cur];
			const bool Water = (Flags & GORES_ROUTE_WATER) != 0;
			const bool NearDeath = (Flags & GORES_ROUTE_NEAR_DEATH) != 0;
			const bool Standable = !Water && (Flags & GORES_ROUTE_SUPPORTED) != 0;
			const int Penalty = m_vGoresTerrainPenalty[(size_t)Cur];
			const auto WalkCost = CurDistance.AddTile(Water, NearDeath, Penalty, Standable);
			const int aDx[4] = {1, -1, 0, 0};
			const int aDy[4] = {0, 0, 1, -1};
			const int aBlockedDirection[4] = {CANTMOVE_LEFT, CANTMOVE_RIGHT, CANTMOVE_UP, CANTMOVE_DOWN};

			for(int Dir = 0; Dir < 4; ++Dir)
			{
				const int PredX = X + aDx[Dir];
				const int PredY = Y + aDy[Dir];
				if(PredX < 0 || PredY < 0 || PredX >= Width || PredY >= Height)
					continue;

				const int PredIndex = PredY * Width + PredX;
				if(m_vGoresDistanceFieldBuildRestrictions[(size_t)PredIndex] & aBlockedDirection[Dir])
					continue;

				const int PredTeleType = pTele ? pTele[PredIndex].m_Type : 0;
				if(PredTeleType == TILE_TELECHECKIN || PredTeleType == TILE_TELECHECKINEVIL ||
					(IsDirectTeleportInputTileForGoresDistanceField(PredTeleType) && m_aGoresDistanceFieldBuildHasTeleOut[pTele[PredIndex].m_Number]))
					continue;
				RelaxGoresDistance(PredIndex, Cur, WalkCost);
			}

			if(pTele && pTele[Cur].m_Type == TILE_TELEOUT)
			{
				const int TeleNumber = pTele[Cur].m_Number;
				if(TeleNumber > 0 && (int)m_vvGoresDistanceFieldBuildDirectTeleInputs.size() >= TeleNumber)
				{
					m_GoresDistanceFieldBuildPendingTeleNumber = TeleNumber;
					m_GoresDistanceFieldBuildPendingTeleCursor = 0;
					m_GoresDistanceFieldBuildPendingTeleOut = Cur;
					m_GoresDistanceFieldBuildPendingTeleCost = CurDistance.AddTile(Water, NearDeath, Penalty, Standable, true);
				}
			}
		}
	}

	if(!m_GoresDistanceFieldBuildQueue.empty() || m_GoresDistanceFieldBuildPendingTeleNumber > 0)
		return;
	m_GoresDistanceFieldBuildCursor = 0;
	m_GoresDistanceFieldBuildStage = EGoresDistanceFieldBuildStage::CHECK_REACHABLE_START;
}

void CTClient::StepGoresDistanceFieldReachableStartCheck(int Budget)
{
	const CCollision *pCollision = Collision();
	if(!pCollision || !pCollision->GameLayer())
	{
		FailGoresDistanceFieldBuild();
		return;
	}
	const CTile *pGame = pCollision->GameLayer();
	const CTile *pFront = pCollision->FrontLayer();
	static constexpr int DISTANCE_INF = std::numeric_limits<int>::max();
	const int End = m_GoresDistanceFieldBuildCursor + std::clamp(Budget, 0, m_GoresDistanceFieldBuildMapSize - m_GoresDistanceFieldBuildCursor);
	for(int Index = m_GoresDistanceFieldBuildCursor; Index < End; ++Index)
	{
		const int Tile = pGame[Index].m_Index;
		const int FrontTile = pFront ? pFront[Index].m_Index : (unsigned char)TILE_AIR;
		const bool IsStart = Tile == TILE_START || FrontTile == TILE_START;
		if(IsStart && m_vGoresDistanceToFinish[(size_t)Index] != DISTANCE_INF)
		{
			m_GoresStartDistanceToFinish = m_vGoresDistanceToFinish[(size_t)Index];
			CompleteGoresDistanceFieldBuild();
			return;
		}
	}

	m_GoresDistanceFieldBuildCursor = End;
	if(m_GoresDistanceFieldBuildCursor < m_GoresDistanceFieldBuildMapSize)
		return;

	FailGoresDistanceFieldBuild();
}

void CTClient::ApplyFocusModeEffects()
{
	const SQmFocusModeDecisions Focus = GetQmFocusModeDecisions();
	const bool FocusActive = Focus.m_FocusActive;
	// 被禅模式临时改写的配置项集中在这张表里：配置名、运行值、隐藏值与覆盖状态一一对应，
	// 新增目标只需加一行。改写值只属于运行时状态，因此同时登记写盘覆盖，让 Save() 仍写出
	// 用户自己的设置；否则隐藏值会落盘，下次启动无法还原（名字板/HUD 关不掉）。
	struct SFocusOverrideTarget
	{
		const char *m_pScriptName;
		int *m_pValue;
		int m_HiddenValue;
		bool m_HideActive;
		SQmFocusConfigOverrideState *m_pState;
	};
	const SFocusOverrideTarget aTargets[] = {
		{"cl_showhud", &g_Config.m_ClShowhud, 0, Focus.m_HideHud, &m_FocusHudOverrideState},
		{"qm_statusbar", &g_Config.m_QmStatusBar, 0, Focus.m_HideHud, &m_FocusStatusBarOverrideState},
		// 名字文本行：禅模式"隐藏名字"与"隐藏名字板"都会隐藏它；坐标行只跟随"隐藏名字板"。
		// 昵称显示范围是六档枚举，隐藏时压到 0（无）；旧的两开关保留在同表内，避免残留接管状态。
		{"qm_nameplate_show_scope", &g_Config.m_QmNameplateShowScope, 0, Focus.m_HideNames || Focus.m_HideNameplates, &m_FocusNameplateShowScopeOverrideState},
		{"cl_nameplates", &g_Config.m_ClNamePlates, 0, Focus.m_HideNames || Focus.m_HideNameplates, &m_FocusNamePlatesOverrideState},
		{"cl_nameplates_own", &g_Config.m_ClNamePlatesOwn, 0, Focus.m_HideNames || Focus.m_HideNameplates, &m_FocusNamePlatesOwnOverrideState},
		{"qm_nameplate_coords", &g_Config.m_QmNameplateCoords, 0, Focus.m_HideNameplates, &m_FocusNameplateCoordsOverrideState},
		{"qm_nameplate_coords_own", &g_Config.m_QmNameplateCoordsOwn, 0, Focus.m_HideNameplates, &m_FocusNameplateCoordsOwnOverrideState},
		{"qm_nameplate_coord_x", &g_Config.m_QmNameplateCoordX, 0, Focus.m_HideNameplates, &m_FocusNameplateCoordXOverrideState},
		{"qm_nameplate_coord_y", &g_Config.m_QmNameplateCoordY, 0, Focus.m_HideNameplates, &m_FocusNameplateCoordYOverrideState},
		{"cl_show_direction", &g_Config.m_ClShowDirection, 0, Focus.m_HideDirectionIndicators, &m_FocusDirectionOverrideState},
		// 禅模式只接管实时观感，不接管录像配置（cl_video_showhud / cl_video_show_direction）：
		// 那两个是录像输出的独立偏好，进出禅模式时改动它们会让录制中途画面突变。
	};
	const bool StateWasKnown = m_FocusModeStateKnown;
	if(!m_FocusModeStateKnown)
	{
		m_FocusModeStateKnown = true;
		if(!FocusActive)
		{
			m_PrevFocusModeActive = false;
			return;
		}
		m_PrevFocusModeActive = false;
	}

	if(StateWasKnown && FocusActive != m_PrevFocusModeActive)
	{
		char aFocusMsg[128];
		str_format(aFocusMsg, sizeof(aFocusMsg), "%s%s: %s",
			FocusActive ? "[[$FF7F7F]]" : "[[$A5FFA5]]",
			Localize("Zen Mode"),
			Localize(FocusActive ? "On" : "Off"));
		GameClient()->Echo(aFocusMsg);
	}

	for(const SFocusOverrideTarget &Target : aTargets)
	{
		bool Changed = false;
		const bool OwnedBefore = Target.m_pState->m_AutoChangedValue;
		const int NextValue = ApplyQmFocusConfigOverride(*Target.m_pState, Target.m_HideActive, *Target.m_pValue, Target.m_HiddenValue, Changed);
		if(Changed)
			*Target.m_pValue = NextValue;
		if(Target.m_pState->m_AutoChangedValue != OwnedBefore)
			ConfigManager()->SetSaveValueOverride(Target.m_pScriptName, Target.m_pState->m_AutoChangedValue, Target.m_pState->m_SavedValue, "qm_zen_mode");
	}
	m_PrevFocusModeActive = FocusActive;
}

void CTClient::ApplyGoresFastInputLink()
{
	if(Client()->State() != IClient::STATE_ONLINE)
	{
		ResetGoresConfigOverrides();
		m_GoresModeStateKnown = false;
		m_PrevGoresModeActive = false;
		m_GoresGameModeStateKnown = false;
		m_PrevGoresGameMode = false;
		return;
	}

	const bool StateWasKnown = m_GoresModeStateKnown;
	const bool GoresGameMode = IsGoresGameMode();
	// 状态未知时也必须以"当前确实处于 Gores 模式"为准，否则进入任意服务器
	// 都会被当成进入 Gores 模式，从而误触发 qm_gores 自动开启。
	const bool GoresGameModeEntered = GoresGameMode && (!m_GoresGameModeStateKnown || !m_PrevGoresGameMode);
	const bool GoresGameModeLeft = m_GoresGameModeStateKnown && m_PrevGoresGameMode && !GoresGameMode;
	// 与禅模式同理：临时接管生效期间必须登记写盘覆盖，否则在 Gores 状态下退出会把这几个
	// 接管值写进配置，下次启动就分不清是自动接管还是用户自己开的。
	// pOwnerId 为空 = 只保护落盘、不锁定设置页开关：用于"进入时启用一次"的一次性接管，
	// 用户随后仍可手动开关（用户改值时纯函数会自行释放接管）；持续强制的项才传来源并灰化。
	const auto ApplyGoresSaveOverride = [this](const char *pScriptName, const SQmFocusConfigOverrideState &State, bool OwnedBefore, const char *pOwnerId) {
		if(State.m_AutoChangedValue != OwnedBefore)
			ConfigManager()->SetSaveValueOverride(pScriptName, State.m_AutoChangedValue, State.m_SavedValue, pOwnerId);
	};
	const bool GoresAutoEnableOwnedBefore = m_GoresAutoEnableOverride.m_AutoChangedValue;
	bool GoresAutoEnableChanged = false;
	const int GoresEnabled = ApplyQmGoresAutoEnableConfig(m_GoresAutoEnableOverride, GoresGameModeEntered, GoresGameModeLeft, g_Config.m_QmGoresAutoEnable != 0, g_Config.m_QmGores, GoresAutoEnableChanged);
	if(GoresAutoEnableChanged)
		g_Config.m_QmGores = GoresEnabled;
	// 总开关是一次性启用：进入 Gores 服务器时打开一次即撒手，之后用户可随手关，
	// 只保留"退出不把自动值写进配置"的落盘保护。
	ApplyGoresSaveOverride("qm_gores", m_GoresAutoEnableOverride, GoresAutoEnableOwnedBefore, nullptr);
	m_GoresGameModeStateKnown = true;
	m_PrevGoresGameMode = GoresGameMode;
	if(!m_GoresModeStateKnown)
		m_GoresModeStateKnown = true;

	bool TcFastInputChanged = false;
	bool TcFastInputOthersChanged = false;
	const bool GoresActive = g_Config.m_QmGores != 0;
	const bool TcFastInputOwnedBefore = m_GoresFastInputOverride.m_AutoChangedValue;
	const bool TcFastInputOthersOwnedBefore = m_GoresFastInputOthersOverride.m_AutoChangedValue;
	const int QmFastInput = ApplyQmGoresLinkedConfig(m_GoresFastInputOverride, GoresActive, g_Config.m_QmGoresFastInput != 0, g_Config.m_QmFastInput, TcFastInputChanged);
	const int QmFastInputOthers = ApplyQmGoresLinkedConfig(m_GoresFastInputOthersOverride, GoresActive, g_Config.m_QmGoresFastInputOthers != 0, g_Config.m_QmFastInputOthers, TcFastInputOthersChanged);
	if(TcFastInputChanged)
		g_Config.m_QmFastInput = QmFastInput;
	if(TcFastInputOthersChanged)
		g_Config.m_QmFastInputOthers = QmFastInputOthers;
	// 快速输入联动随 Gores 模式持续强制，保持灰化与来源提示。
	ApplyGoresSaveOverride("qm_fast_input", m_GoresFastInputOverride, TcFastInputOwnedBefore, "qm_gores_mode");
	ApplyGoresSaveOverride("qm_fast_input_others", m_GoresFastInputOthersOverride, TcFastInputOthersOwnedBefore, "qm_gores_mode");
	// 分身锤只在"进入 Gores 模式"那一帧关一次，之后不再持续接管 cl_dummy_hammer：
	// 持续覆盖会让用户重新打开的分身锤被反复压回 0，看起来像开关被锁住。
	// 激活/去激活边界：qm_gores 0→1 视为进入（含自动启用在连服首帧打开的情况），1→0 视为退出。
	const bool GoresModeActivated = GoresActive && !m_PrevGoresModeActive;
	const bool GoresModeDeactivated = StateWasKnown && m_PrevGoresModeActive && !GoresActive;
	const bool DummyHammerOwnedBefore = m_GoresDummyHammerOverride.m_AutoChangedValue;
	bool DummyHammerChanged = false;
	const int DummyHammer = ApplyQmGoresDummyHammerConfig(m_GoresDummyHammerOverride, GoresModeActivated, GoresModeDeactivated, g_Config.m_QmGoresDisableDummyHammer != 0, g_Config.m_ClDummyHammer, DummyHammerChanged);
	if(DummyHammerChanged)
		g_Config.m_ClDummyHammer = DummyHammer;
	ApplyGoresSaveOverride("cl_dummy_hammer", m_GoresDummyHammerOverride, DummyHammerOwnedBefore, nullptr);
	if(!StateWasKnown)
		m_PrevGoresModeActive = GoresActive;
	if(StateWasKnown && GoresActive != m_PrevGoresModeActive)
	{
		char aGoresMsg[128];
		str_format(aGoresMsg, sizeof(aGoresMsg), "%s%s: %s",
			GoresActive ? "[[$FF7F7F]]" : "[[$A5FFA5]]",
			Localize("Gores Mode"),
			Localize(GoresActive ? "On" : "Off"));
		GameClient()->Echo(aGoresMsg);
	}

	const bool FastInputConfigChanged = TcFastInputChanged || TcFastInputOthersChanged || DummyHammerChanged;

	m_PrevGoresModeActive = GoresActive;

	if(FastInputConfigChanged)
	{
		GameClient()->RequestPredictionRefresh();
	}
}

void CTClient::ResetGoresConfigOverrides()
{
	bool Changed = false;
	g_Config.m_QmGores = ResetQmConfigOverride(m_GoresAutoEnableOverride, g_Config.m_QmGores, 1, Changed);
	g_Config.m_QmFastInput = ResetQmConfigOverride(m_GoresFastInputOverride, g_Config.m_QmFastInput, 1, Changed);
	g_Config.m_QmFastInputOthers = ResetQmConfigOverride(m_GoresFastInputOthersOverride, g_Config.m_QmFastInputOthers, 1, Changed);
	g_Config.m_ClDummyHammer = ResetQmConfigOverride(m_GoresDummyHammerOverride, g_Config.m_ClDummyHammer, 0, Changed);
	// 恢复之后必须解除写盘覆盖，否则这些配置项会一直按接管前的旧值保存。
	ConfigManager()->SetSaveValueOverride("qm_gores", false);
	ConfigManager()->SetSaveValueOverride("qm_fast_input", false);
	ConfigManager()->SetSaveValueOverride("qm_fast_input_others", false);
	ConfigManager()->SetSaveValueOverride("cl_dummy_hammer", false);
	m_GoresGameModeStateKnown = false;
	m_PrevGoresGameMode = false;
}

int CTClient::FindGoresDebugRouteStart(int Dummy) const
{
	const CCollision *pCollision = Collision();
	if(!pCollision || !m_GoresDistanceFieldValid)
		return -1;

	const int Width = pCollision->GetWidth();
	const int Height = pCollision->GetHeight();
	const int64_t MapCellCount64 = (int64_t)Width * Height;
	if(MapCellCount64 <= 0 || MapCellCount64 > std::numeric_limits<int>::max())
		return -1;
	const int MapCellCount = (int)MapCellCount64;
	static constexpr int DISTANCE_INF = std::numeric_limits<int>::max();
	if(MapCellCount <= 0 ||
		m_GoresDistanceFieldWidth != Width ||
		m_GoresDistanceFieldHeight != Height ||
		m_vGoresCMap.size() != (size_t)MapCellCount ||
		m_vGoresDistanceToFinish.size() != (size_t)MapCellCount)
		return -1;

	const int Slot = GoresMapProgressSlot(Dummy);
	if(Slot == 1 && !Client()->DummyConnected())
		return -1;

	const auto Position = GoresMapProgressPosition(GoresMapProgressClientId(Slot));
	if(!Position)
		return -1;

	const CTile *pGame = pCollision->GameLayer();
	if(!pGame)
		return -1;
	const CTile *pFront = pCollision->FrontLayer();

	const vec2 RefPos = *Position;
	const auto IsReachableIndex = [&](int Index) {
		return Index >= 0 && Index < MapCellCount &&
		       m_vGoresDistanceToFinish[(size_t)Index] != DISTANCE_INF;
	};

	int StartIndex = pCollision->GetPureMapIndex(RefPos);
	// 起点候选已在距离场构建期随递增扫描登记，此处不再全图扫描。
	// 保留原有的「玩家所在格不可达时才改选起点格」守卫：远程在同一重构里去掉了该守卫，
	// 但那会让「可达但非起点格」的情形改从最近的起点格出发——属可观察行为变化，
	// 且与本次性能优化的意图（消除全图扫描）无关，故此处只吸收缓存收益、不改判定。
	if(!IsReachableIndex(StartIndex))
	{
		StartIndex = m_GoresRouteStartIndex.FindClosest(
			RefPos, StartIndex,
			[&](int Index) { return IsReachableIndex(Index) && (pGame[Index].m_Index == TILE_START || (pFront && pFront[Index].m_Index == TILE_START)); },
			[&](int Index) { return pCollision->GetPos(Index); });
	}

	if(!IsReachableIndex(StartIndex))
		return -1;

	return StartIndex;
}

bool CTClient::BuildGoresDebugRoute(std::vector<vec2> &vRoutePoints, int Dummy, int StartIndex)
{
	vRoutePoints.clear();

	const CCollision *pCollision = Collision();
	if(IsDDraceMapProgressMap())
	{
		if(!pCollision)
			return false;
		if(!m_aQmDDraceProgress[GoresMapProgressSlot(Dummy)].BuildRoute(m_vDDraceDebugRouteIndices))
			return false;
		for(const int Index : m_vDDraceDebugRouteIndices)
			vRoutePoints.push_back(pCollision->GetPos(Index));
		return !vRoutePoints.empty();
	}
	if(!pCollision || !m_GoresDistanceFieldValid)
		return false;

	const int Width = pCollision->GetWidth();
	const int Height = pCollision->GetHeight();
	const int64_t MapCellCount64 = (int64_t)Width * Height;
	if(MapCellCount64 <= 0 || MapCellCount64 > std::numeric_limits<int>::max())
		return false;
	const int MapCellCount = (int)MapCellCount64;
	if(m_GoresDistanceFieldWidth != Width || m_GoresDistanceFieldHeight != Height ||
		m_vGoresRouteNext.size() != (size_t)MapCellCount || m_vGoresDistanceToFinish.size() != (size_t)MapCellCount ||
		StartIndex < 0 || StartIndex >= MapCellCount || m_vGoresDistanceToFinish[(size_t)StartIndex] == QmMapProgress::INF)
		return false;

	// 按距离场保存的后继还原路线，传送入口只连向选中的出口。
	m_GoresDebugRouteVisited.Begin((size_t)MapCellCount);
	for(int Index = StartIndex; Index >= 0; Index = m_vGoresRouteNext[(size_t)Index])
	{
		if(Index >= MapCellCount || !m_GoresDebugRouteVisited.Visit((size_t)Index))
			return false;
		vRoutePoints.push_back(pCollision->GetPos(Index));
	}
	return true;
}

void CTClient::RenderGoresDebugRoute()
{
	if(!ShouldRenderGoresDebugRoute(Client()->State() == IClient::STATE_ONLINE, g_Config.m_QmPlayerStatsMapProgressDbgRoute != 0, IsGoresMapProgressEnabled()))
	{
		m_GoresDebugRouteCache.Invalidate();
		return;
	}

	EnsureGoresDistanceField();
	CQmRouteRenderCache::SKey Key;
	Key.m_Dummy = std::clamp(g_Config.m_ClDummy, 0, NUM_DUMMIES - 1);
	const int Slot = GoresMapProgressSlot(Key.m_Dummy);
	Key.m_ClientId = GoresMapProgressClientId(Slot);
	Key.m_DDrace = IsDDraceMapProgressMap();
	if(Key.m_DDrace)
	{
		const auto &Progress = m_aQmDDraceProgress[Slot];
		Key.m_StartIndex = Progress.RouteIndex();
		Key.m_Revision = Progress.RouteRevision();
		Key.m_Segment = Progress.UsesSegmentRoute();
	}
	else
	{
		Key.m_StartIndex = FindGoresDebugRouteStart(Key.m_Dummy);
		Key.m_Revision = m_GoresDebugRouteRevision;
	}
	if(!m_GoresDebugRouteCache.Update(Key, [&](std::vector<vec2> &vPoints) {
		   return BuildGoresDebugRoute(vPoints, Key.m_Dummy, Key.m_StartIndex);
	   }))
		return;

	float ScreenX0 = 0.0f;
	float ScreenY0 = 0.0f;
	float ScreenX1 = 0.0f;
	float ScreenY1 = 0.0f;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);

	constexpr float DotSize = 6.0f;
	constexpr float StartDotSize = 8.0f;
	const float Margin = 48.0f;
	auto &vRouteDots = m_vGoresDebugRouteDots;
	vRouteDots.clear();
	try
	{
		vRouteDots.reserve(512);
	}
	catch(const std::bad_alloc &)
	{
		return;
	}

	Graphics()->TextureClear();
	Graphics()->QuadsBegin();
	Graphics()->SetColor(0.15f, 1.0f, 0.45f, 0.95f);
	bool HasStartDot = false;
	IGraphics::CQuadItem StartDot(0.0f, 0.0f, StartDotSize, StartDotSize);

	const auto &vVisible = m_GoresDebugRouteCache.QueryVisible({ScreenX0 - Margin, ScreenY0 - Margin, ScreenX1 + Margin, ScreenY1 + Margin});
	for(const size_t i : vVisible)
	{
		const vec2 &Pos = m_GoresDebugRouteCache.Point(i);

		if(i == 0)
		{
			StartDot = IGraphics::CQuadItem(Pos.x, Pos.y, StartDotSize, StartDotSize);
			HasStartDot = true;
			continue;
		}

		vRouteDots.emplace_back(Pos.x, Pos.y, DotSize, DotSize);
		if(vRouteDots.size() >= 512)
		{
			if(HasStartDot)
			{
				Graphics()->SetColor(0.15f, 1.0f, 0.45f, 0.95f);
				Graphics()->QuadsDraw(&StartDot, 1);
				HasStartDot = false;
			}
			Graphics()->SetColor(0.15f, 1.0f, 0.45f, 0.72f);
			Graphics()->QuadsDraw(vRouteDots.data(), (int)vRouteDots.size());
			vRouteDots.clear();
		}
	}

	if(HasStartDot)
	{
		Graphics()->SetColor(0.15f, 1.0f, 0.45f, 0.95f);
		Graphics()->QuadsDraw(&StartDot, 1);
	}
	if(!vRouteDots.empty())
	{
		Graphics()->SetColor(0.15f, 1.0f, 0.45f, 0.72f);
		Graphics()->QuadsDraw(vRouteDots.data(), (int)vRouteDots.size());
	}
	Graphics()->QuadsEnd();
}

void CTClient::ResetDDraceMapProgress(bool KeepMap)
{
	m_GoresDebugRouteCache.Invalidate();
	m_vDDraceDebugRouteIndices.clear();
	m_vGoresDebugRouteDots.clear();
	for(int Dummy = 0; Dummy <= NUM_DUMMIES; ++Dummy)
	{
		m_aQmDDraceProgress[Dummy].Reset();
		m_aMapProgressClientId[Dummy] = -1;
		m_aQmDDraceTeleCheckpoint[Dummy] = 0;
		m_aQmDDraceProgressHasPreviousPos[Dummy] = false;
	}
	if(KeepMap)
		return;
	m_QmDDraceProgressMap = {};
	m_pQmDDraceProgressGame = nullptr;
	m_pQmDDraceProgressFront = nullptr;
	m_pQmDDraceProgressTele = nullptr;
	m_QmDDraceProgressWidth = 0;
	m_QmDDraceProgressScanCursor = 0;
}

void CTClient::UpdateDDraceMapProgress()
{
	for(bool &Valid : m_aGoresMapProgressValid)
		Valid = false;
	const CCollision *pCollision = Collision();
	if(!pCollision || !pCollision->GameLayer())
	{
		if(m_QmDDraceProgressMap.Size() > 0)
			ResetDDraceMapProgress();
		return;
	}
	const int Width = pCollision->GetWidth();
	const int Height = pCollision->GetHeight();
	const int64_t Size = (int64_t)Width * Height;
	if(Width <= 0 || Height <= 0 || Size > std::numeric_limits<int>::max())
		return;
	const CTile *pGame = pCollision->GameLayer();
	const CTile *pFront = pCollision->FrontLayer();
	const CTeleTile *pTele = pCollision->TeleLayer();
	const char *pCurrentMap = Client()->GetCurrentMap();
	const char *pMapName = pCurrentMap ? pCurrentMap : "";
	const bool MapChanged = str_comp(m_aGoresDistanceFieldMap, pMapName) != 0;
	if(MapChanged ||
		m_pQmDDraceProgressGame != pGame || m_pQmDDraceProgressFront != pFront || m_pQmDDraceProgressTele != pTele ||
		m_QmDDraceProgressWidth != Width || m_QmDDraceProgressMap.Size() != Size)
	{
		const int64_t Now = time_get();
		if(!MapChanged && Now < m_GoresDistanceFieldNextBuildTryTick)
			return;
		InvalidateGoresDistanceField();
		str_copy(m_aGoresDistanceFieldMap, pMapName);
		try
		{
			m_QmDDraceProgressMap = QmMapProgress::CMap(Width, Height);
		}
		catch(const std::bad_alloc &)
		{
			m_GoresDistanceFieldNextBuildTryTick = Now + time_freq();
			return;
		}
		catch(const std::length_error &)
		{
			m_GoresDistanceFieldNextBuildTryTick = Now + time_freq();
			return;
		}
		m_pQmDDraceProgressGame = pGame;
		m_pQmDDraceProgressFront = pFront;
		m_pQmDDraceProgressTele = pTele;
		m_QmDDraceProgressWidth = Width;
	}
	const auto ReadTile = [&](int Index) {
		return QmMapProgress::MakeTile(pGame[Index].m_Index, pFront ? pFront[Index].m_Index : (unsigned char)TILE_AIR,
			pTele ? pTele[Index].m_Type : 0, pTele ? pTele[Index].m_Number : 0);
	};
	if(m_QmDDraceProgressScanCursor < Size)
	{
		const int End = (int)std::min<int64_t>(Size, (int64_t)m_QmDDraceProgressScanCursor + GORES_DISTANCE_FIELD_TILE_SCAN_BUDGET);
		for(; m_QmDDraceProgressScanCursor < End; ++m_QmDDraceProgressScanCursor)
		{
			const int Index = m_QmDDraceProgressScanCursor;
			auto Tile = ReadTile(Index);
			Tile.m_Restrictions = (uint8_t)pCollision->GetMoveRestrictions(nullptr, nullptr, pCollision->GetPos(Index), 18.0f, Index);
			m_QmDDraceProgressMap.SetTile(Index, Tile);
		}
	}
	else if(!m_QmDDraceProgressMap.Finalized())
	{
		try
		{
			const bool Indexing = m_QmDDraceProgressMap.TileIndexing();
			m_QmDDraceProgressMap.FinalizeStep(Indexing ? GORES_DISTANCE_FIELD_TILE_SCAN_BUDGET : TERRAIN_SCAN_BUDGET);
		}
		catch(const std::bad_alloc &)
		{
			ResetDDraceMapProgress();
			m_GoresDistanceFieldNextBuildTryTick = time_get() + time_freq();
			return;
		}
	}

	for(int Dummy = 0; Dummy <= NUM_DUMMIES; ++Dummy)
	{
		auto &Progress = m_aQmDDraceProgress[Dummy];
		const int ClientId = GoresMapProgressClientId(Dummy);
		const auto Position = GoresMapProgressPosition(ClientId);
		if((Dummy == 1 && !Client()->DummyConnected()) || !Position)
		{
			if(m_aMapProgressClientId[Dummy] >= 0)
			{
				Progress.Reset();
				m_GoresDebugRouteCache.Invalidate();
			}
			m_aMapProgressClientId[Dummy] = -1;
			m_aQmDDraceProgressHasPreviousPos[Dummy] = false;
			m_aQmDDraceTeleCheckpoint[Dummy] = 0;
			continue;
		}
		if(m_aMapProgressClientId[Dummy] != ClientId)
		{
			Progress.Reset();
			m_GoresDebugRouteCache.Invalidate();
			m_aQmDDraceProgressHasPreviousPos[Dummy] = false;
			m_aQmDDraceTeleCheckpoint[Dummy] = 0;
			m_aMapProgressClientId[Dummy] = ClientId;
		}
		const auto &Character = GameClient()->m_Snap.m_aCharacters[ClientId];
		const vec2 Pos = *Position;
		const int Index = pCollision->GetPureMapIndex(Pos);
		if(Index < 0 || Index >= Size)
			continue;
		const auto Observe = [&](int TileIndex) {
			Progress.Observe(ReadTile(TileIndex), TileIndex);
			if((!Character.m_Active || !Character.m_HasExtendedData) && pTele && pTele[TileIndex].m_Type == TILE_TELECHECK)
				m_aQmDDraceTeleCheckpoint[Dummy] = pTele[TileIndex].m_Number;
		};
		if(m_aQmDDraceProgressHasPreviousPos[Dummy])
		{
			const vec2 Previous = m_aQmDDraceProgressPreviousPos[Dummy];
			const int PreviousIndex = pCollision->GetPureMapIndex(Previous);
			const bool TeleportEndpoints = pTele &&
						       (IsPlayerTeleportInputTileForGoresDistanceField(pTele[PreviousIndex].m_Type) ||
							       pTele[Index].m_Type == TILE_TELEOUT || pTele[Index].m_Type == TILE_TELECHECKOUT);
			// 补读正常移动跨过的薄 CP；大跨度移动和传送不沿两点之间虚构触碰。
			if(!TeleportEndpoints && length_squared(Pos - Previous) <= 128.0f * 128.0f && Pos != Previous)
			{
				for(const int CrossedIndex : pCollision->GetMapIndices(Previous, Pos, 8))
					Observe(CrossedIndex);
			}
		}
		Observe(Index);
		if(Character.m_Active && Character.m_HasExtendedData)
			m_aQmDDraceTeleCheckpoint[Dummy] = Character.m_ExtendedData.m_TeleCheckpoint;
		m_aQmDDraceProgressPreviousPos[Dummy] = Pos;
		m_aQmDDraceProgressHasPreviousPos[Dummy] = true;
		// 观战只按当前位置到终点估算，不把已观察到的计时 CP 当作进度依据。
		Progress.Update(m_QmDDraceProgressMap, Index, m_aQmDDraceTeleCheckpoint[Dummy], GORES_DISTANCE_FIELD_DIJKSTRA_BUDGET, Dummy < NUM_DUMMIES);
		m_aGoresMapProgressValid[Dummy] = Progress.Estimate().m_Valid;
		m_aGoresMapProgress[Dummy] = Progress.Estimate().m_Progress;
	}
}

void CTClient::UpdateGoresMapProgress()
{
	const auto ResetAllProgressState = [this]() {
		for(int i = 0; i < NUM_DUMMIES; ++i)
		{
			m_aGoresWasOnStartLastTick[i] = false;
			m_aGoresRunStarted[i] = false;
			m_aGoresRunStartDistanceToFinish[i] = 0;
			m_aGoresMapProgressValid[i] = false;
			m_aGoresMapProgress[i] = 0.0f;
		}
		m_aMapProgressClientId[NUM_DUMMIES] = -1;
		m_aGoresMapProgressValid[NUM_DUMMIES] = false;
		m_aGoresMapProgress[NUM_DUMMIES] = 0.0f;
	};

	if(Client()->State() != IClient::STATE_ONLINE)
	{
		ResetAllProgressState();
		if(m_QmDDraceProgressMap.Size() > 0)
			ResetDDraceMapProgress();
		return;
	}
	if(!IsGoresMapProgressEnabled())
	{
		// 关闭时只丢弃各槽位的动态状态，保留已扫描的静态地形供再次开启。
		if(m_QmDDraceProgressMap.Size() > 0 && std::any_of(std::begin(m_aMapProgressClientId), std::end(m_aMapProgressClientId), [](int Id) { return Id >= 0; }))
			ResetDDraceMapProgress(true);
		ResetAllProgressState();
		// 前后玩家统计面板复用 Gores 全图距离场，未开进度条时也需继续构建。
		if(IsGoresRelativeProgressEnabled())
			EnsureGoresDistanceField();
		return;
	}
	if(IsDDraceMapProgressMap())
	{
		UpdateDDraceMapProgress();
		return;
	}

	const CCollision *pCollision = Collision();
	if(!pCollision)
	{
		ResetAllProgressState();
		return;
	}

	EnsureGoresDistanceField();
	const int64_t MapCellCount = (int64_t)pCollision->GetWidth() * pCollision->GetHeight();
	static constexpr int DISTANCE_INF = std::numeric_limits<int>::max();
	if(!m_GoresDistanceFieldValid || MapCellCount <= 0 ||
		m_GoresDistanceFieldWidth != pCollision->GetWidth() ||
		m_GoresDistanceFieldHeight != pCollision->GetHeight() ||
		m_vGoresCMap.size() != (size_t)MapCellCount ||
		m_vGoresDistanceToFinish.size() != (size_t)MapCellCount)
	{
		ResetAllProgressState();
		return;
	}

	const int SpectatorId = GoresMapProgressClientId(NUM_DUMMIES);
	m_aMapProgressClientId[NUM_DUMMIES] = SpectatorId;
	m_aGoresMapProgressValid[NUM_DUMMIES] = false;
	m_aGoresMapProgress[NUM_DUMMIES] = 0.0f;
	if(const auto Position = GoresMapProgressPosition(SpectatorId))
	{
		const int Index = pCollision->GetPureMapIndex(*Position);
		if(Index >= 0 && Index < MapCellCount)
		{
			const auto Estimate = QmMapProgress::EstimateDistance(m_vGoresDistanceToFinish[(size_t)Index], m_GoresStartDistanceToFinish);
			m_aGoresMapProgressValid[NUM_DUMMIES] = Estimate.m_Valid;
			m_aGoresMapProgress[NUM_DUMMIES] = Estimate.m_Progress;
		}
	}

	for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
	{
		m_aGoresMapProgressValid[Dummy] = false;
		m_aMapProgressClientId[Dummy] = GoresMapProgressClientId(Dummy);

		if(Dummy == 1 && !Client()->DummyConnected())
			continue;

		const int ClientId = GameClient()->m_aLocalIds[Dummy];
		if(ClientId < 0 || ClientId >= MAX_CLIENTS)
			continue;

		const auto &Char = GameClient()->m_Snap.m_aCharacters[ClientId];
		if(!Char.m_Active)
			continue;

		const vec2 Pos = vec2((float)Char.m_Cur.m_X, (float)Char.m_Cur.m_Y);
		const int PosIndex = pCollision->GetPureMapIndex(Pos);
		if(PosIndex < 0 || PosIndex >= MapCellCount)
			continue;

		const int CurrentDistanceToFinish = m_vGoresDistanceToFinish[(size_t)PosIndex];
		if(CurrentDistanceToFinish == DISTANCE_INF)
			continue;
		const int Tile = pCollision->GetTileIndex(PosIndex);
		const int FrontTile = pCollision->GetFrontTileIndex(PosIndex);
		const bool IsOnStart = Tile == TILE_START || FrontTile == TILE_START;
		if(IsOnStart)
		{
			m_aGoresWasOnStartLastTick[Dummy] = true;
			m_aGoresRunStarted[Dummy] = false;
			m_aGoresRunStartDistanceToFinish[Dummy] = CurrentDistanceToFinish;
			m_aGoresMapProgress[Dummy] = 0.0f;
			m_aGoresMapProgressValid[Dummy] = true;
			continue;
		}

		if(!m_aGoresRunStarted[Dummy])
		{
			if(!m_aGoresWasOnStartLastTick[Dummy])
			{
				m_aGoresMapProgressValid[Dummy] = false;
				continue;
			}
			m_aGoresRunStarted[Dummy] = true;
		}
		m_aGoresWasOnStartLastTick[Dummy] = false;

		const int StartDistanceToFinish = std::max(0, m_aGoresRunStartDistanceToFinish[Dummy]);
		if(StartDistanceToFinish <= 0)
			m_aGoresMapProgress[Dummy] = 1.0f;
		else
			m_aGoresMapProgress[Dummy] = std::clamp((StartDistanceToFinish - CurrentDistanceToFinish) / (float)StartDistanceToFinish, 0.0f, 1.0f);
		m_aGoresMapProgressValid[Dummy] = true;
	}
}

// ========== 复读功能 ==========

void CTClient::ConRepeat(IConsole::IResult *pResult, void *pUserData)
{
	CTClient *pThis = static_cast<CTClient *>(pUserData);
	if(!pThis->GameClient())
		return;

	// 仅在按下沿判定，避免按住时键盘重复触发。
	const bool Pressed = pResult->GetInteger(0) != 0;
	if(!Pressed)
	{
		pThis->m_RepeatKeyDown = false;
		return;
	}
	if(pThis->m_RepeatKeyDown)
		return;
	pThis->m_RepeatKeyDown = true;

	if(!g_Config.m_QmRepeatEnabled)
		return;

	const int64_t Now = time_get();
	const int64_t DoublePressWindow = time_freq(); // 1秒内连按两次触发
	if(Now - pThis->m_LastRepeatKeyPressTime > DoublePressWindow)
	{
		pThis->m_LastRepeatKeyPressTime = Now;
		return;
	}

	pThis->m_LastRepeatKeyPressTime = 0;
	pThis->RepeatLastMessage();
}

bool CTClient::OnInput(const IInput::CEvent &Event)
{
	// 不再需要在这里处理复读功能，已通过 +qm_repeat 命令绑定
	return false;
}

void CTClient::RepeatLastMessage()
{
	// 检查是否有消息可以复读
	if(m_aLastChatMessage[0] == '\0')
	{
		GameClient()->m_Chat.AddLine(-2, 0, Localize("No chat message available to repeat"));
		return;
	}

	// 检查冷却时间（1秒）
	int64_t Now = time_get();
	if(Now - m_LastRepeatTime < time_freq())
	{
		return;
	}
	m_LastRepeatTime = Now;

	// 发送复读消息
	GameClient()->m_Chat.SendChat(m_LastChatTeam, m_aLastChatMessage);
}
