#include "local_saves_component.h"

#include <base/log.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/client.h>
#include <engine/shared/config.h>
#include <engine/storage.h>

#include <generated/protocol.h>

#include <game/client/components/chat.h>
#include <game/client/components/menus.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

#include <algorithm>
#include <array>
#include <cinttypes>
#include <cstdlib>
#include <limits>
#include <memory>
#include <string_view>
#include <utility>

static constexpr int LOCAL_SAVE_JOIN_HINT_MAX_ITEMS = 12;

void CQmLocalSaves::OnConsoleInit()
{
	// 本地存档列表命令
	Console()->Register("savelist", "?s[map]", CFGFLAG_CLIENT, ConSaveList, this, "List local saves for current map (or specified map)");
	// 打开独立按键绑定工作区
	Console()->Register("qm_bind_editor", "", CFGFLAG_CLIENT, ConBindEditor, this, "Bind editor");
}

void CQmLocalSaves::OnUpdate()
{
	UpdateLocalSaveRestore();
}

void CQmLocalSaves::OnNewSnapshot()
{
	MaybeShowLocalSaveJoinHint();
}

void CQmLocalSaves::OnStateChange(int NewState, int OldState)
{
	if(NewState != IClient::STATE_ONLINE)
	{
		m_LocalSaveRestore.Reset();
		m_LocalSaveConfirmation.Reset();
		m_vLocalSaveCandidates.clear();
		m_LocalSavePromptActive = false;
		m_aLastLocalSaveHintMap[0] = '\0';
	}
}

bool CQmLocalSaves::LoadLocalSaveEntries(std::vector<SLocalSaveEntry> &vEntries, bool *pFileExists) const
{
	if(pFileExists)
		*pFileExists = false;
	vEntries.clear();
	IOHANDLE File = Storage()->OpenFile(SAVES_FILE, IOFLAG_READ, IStorage::TYPE_SAVE);
	if(!File)
		return false;
	if(pFileExists)
		*pFileExists = true;
	std::unique_ptr<char, decltype(&free)> pContent(io_read_all_str(File), free);
	io_close(File);
	if(!pContent)
		return false;
	vEntries = QmLocalSaves::ParseEntries(pContent.get());
	return true;
}

bool CQmLocalSaves::RemoveLocalSaveByCode(const char *pMap, const char *pCode)
{
	try
	{
		IOHANDLE File = Storage()->OpenFile(SAVES_FILE, IOFLAG_READ, IStorage::TYPE_SAVE);
		if(!File)
			return false;
		std::unique_ptr<char, decltype(&free)> pContent(io_read_all_str(File), free);
		io_close(File);
		if(!pContent)
			return false;
		const std::string_view Original(pContent.get());
		if(Original.size() > std::numeric_limits<unsigned>::max())
			return false;
		std::string Updated;
		if(!QmLocalSaves::RemoveEntries(Original, pMap, pCode, Updated))
			return false;

		// 先完整写入临时文件，再替换存档列表，避免写入中断损坏其他记录。
		char aTempFile[IO_MAX_PATH_LENGTH];
		str_format(aTempFile, sizeof(aTempFile), "%s.%d.%" PRId64 ".tmp", SAVES_FILE, pid(), time_get_impl());
		File = Storage()->OpenFile(aTempFile, IOFLAG_WRITE | IOFLAG_EXCLUSIVE, IStorage::TYPE_SAVE);
		if(!File)
			return false;
		const bool Written = io_write(File, Updated.data(), (unsigned)Updated.size()) == Updated.size() && io_flush(File) == 0 && io_error(File) == 0;
		const int CloseResult = io_close(File);
		if(!Written || CloseResult != 0)
		{
			Storage()->RemoveFile(aTempFile, IStorage::TYPE_SAVE);
			return false;
		}
		char aBackupFile[IO_MAX_PATH_LENGTH];
		if(IStorage::ReplaceFileSafely(Storage(), aTempFile, SAVES_FILE, aBackupFile, sizeof(aBackupFile)))
			return true;

		// 替换失败时保留临时文件与备份，便于恢复其他存档记录。
		log_error("saves", "Failed to replace saves file; remaining records are in %s, backup %s", aTempFile, aBackupFile);
		return false;
	}
	catch(...)
	{
		return false;
	}
}

QmLocalSaves::CRestore::SWorld CQmLocalSaves::LocalSaveWorld() const
{
	QmLocalSaves::CRestore::SWorld World;
	World.m_Online = Client()->State() == IClient::STATE_ONLINE;
	World.m_Map = Client()->GetCurrentMap();
	World.m_DummyConnected = Client()->DummyConnected();
	World.m_DummyConnecting = Client()->DummyConnecting() || Client()->DummyConnectingDelayed();
	World.m_PlayersReady = World.m_DummyConnected;
	World.m_CharactersReady = true;
	for(int Conn = 0; Conn < 2; ++Conn)
	{
		const int Id = GameClient()->m_aLocalIds[Conn];
		if(Id < 0 || Id >= MAX_CLIENTS || !GameClient()->m_aClients[Id].m_Active)
		{
			World.m_PlayersReady = false;
			World.m_CharactersReady = false;
			continue;
		}
		World.m_aNames[Conn] = GameClient()->m_aClients[Id].m_aName;
		World.m_aTeams[Conn] = GameClient()->m_Teams.Team(Id);
		World.m_CharactersReady &= GameClient()->m_Snap.m_aCharacters[Id].m_Active;
	}
	for(int Id = 0; Id < MAX_CLIENTS; ++Id)
	{
		const int Team = GameClient()->m_Teams.Team(Id);
		if(GameClient()->m_aClients[Id].m_Active && Team >= 0 && Team < NUM_DDRACE_TEAMS)
			++World.m_aTeamSizes[Team];
	}
	const CNetObj_GameInfo *pInfo = GameClient()->m_Snap.m_pGameInfoObj;
	World.m_Racing = pInfo && !GameClient()->m_Snap.m_SpecInfo.m_Active && (pInfo->m_GameStateFlags & GAMESTATEFLAG_RACETIME);
	return World;
}

void CQmLocalSaves::TrackLocalSaveLoadCommand(int Conn, const char *pLine)
{
	QmLocalSaves::TrackAfterSend(m_LocalSaveConfirmation, m_LocalSaveRestore, [&] {
		const std::string Code = QmLocalSaves::LoadCode(pLine);
		if(Code.empty() || Client()->State() != IClient::STATE_ONLINE || Conn < 0 || Conn > 1)
			return;
		const int Id = GameClient()->m_aLocalIds[Conn];
		if(Id < 0 || Id >= MAX_CLIENTS || !GameClient()->m_aClients[Id].m_Active)
			return;
		const int64_t Now = time_get();
		if(m_LocalSaveConfirmation.Active() && Now > m_LocalSaveConfirmation.Request().m_Deadline)
			m_LocalSaveConfirmation.Reset();
		const char *pMap = Client()->GetCurrentMap();
		std::vector<SLocalSaveEntry> vEntries;
		LoadLocalSaveEntries(vEntries);
		const bool KnownCode = std::any_of(vEntries.begin(), vEntries.end(), [&](const SLocalSaveEntry &Entry) {
			return Entry.m_Code == Code && str_comp_nocase(Entry.m_Map.c_str(), pMap) == 0;
		});
		if(!KnownCode && !m_LocalSaveConfirmation.Active())
			return;
		const auto World = LocalSaveWorld();
		const int Team = GameClient()->m_Teams.Team(Id);
		const bool CanObserveClock = GameClient()->m_Snap.m_pGameInfoObj && GameClient()->m_Snap.m_pLocalCharacter &&
					     World.m_aTeams[g_Config.m_ClDummy] == Team && !GameClient()->m_Snap.m_SpecInfo.m_Active;
		m_LocalSaveConfirmation.Track({pMap, Code, Conn, Team, Client()->GameTick(Conn), World.m_Racing || !CanObserveClock, Now + 30 * time_freq()});
		if(m_LocalSaveRestore.Active() && m_LocalSaveRestore.Entry().m_Code != Code)
			m_LocalSaveRestore.Reset();
	});
}

void CQmLocalSaves::CompleteLocalSaveLoad(bool Success)
{
	if(!m_LocalSaveConfirmation.Active())
		return;
	const auto Request = m_LocalSaveConfirmation.TakeRequest();
	const bool Automatic = m_LocalSaveRestore.Active();
	m_LocalSaveRestore.Reset();
	GameClient()->m_IslandMessages.Post(Success ? QmIslandMessages::EKind::RESTORED : QmIslandMessages::EKind::RESTORE_FAILED);
	if(Success)
	{
		const bool Removed = RemoveLocalSaveByCode(Request.m_Map.c_str(), Request.m_Code.c_str());
		GameClient()->Echo(Removed ? Localize("Save loaded; local record removed.") : Localize("Save loaded; the local record could not be removed."));
		m_LocalSavePromptActive = false;
		m_vLocalSaveCandidates.clear();
	}
	else if(Automatic)
		GameClient()->Echo(Localize("Save restore stopped without confirming success. The local record was kept."));
}

void CQmLocalSaves::HandleLocalSaveMessage(const CNetMsg_Sv_Chat *pMsg, int Conn)
{
	if(Client()->State() != IClient::STATE_ONLINE || Conn < 0 || Conn > 1)
		return;
	const int Id = GameClient()->m_aLocalIds[Conn];
	if(Id < 0 || Id >= MAX_CLIENTS)
		return;
	const auto Result = m_LocalSaveConfirmation.Message(Conn, pMsg->m_ClientId, pMsg->m_pMessage, Client()->GetCurrentMap(), GameClient()->m_Teams.Team(Id), time_get());
	if(Result != QmLocalSaves::EResult::NONE)
		CompleteLocalSaveLoad(Result == QmLocalSaves::EResult::SUCCESS);
}

bool CQmLocalSaves::TryHandleLocalSaveReply(const char *pLine)
{
	const auto Reply = QmLocalSaves::ParseReply(pLine);
	if(Reply.m_Kind == QmLocalSaves::EReply::NONE)
		return false;
	if(Reply.m_Kind == QmLocalSaves::EReply::INVALID)
	{
		GameClient()->Echo(Localize("Use /qm Yes [number] to restore a save, or /qm No to dismiss."));
		return true;
	}
	if(Reply.m_Kind == QmLocalSaves::EReply::NO)
	{
		if(m_LocalSavePromptActive || m_LocalSaveRestore.Active())
			GameClient()->m_IslandMessages.Post(QmIslandMessages::EKind::DISMISSED);
		m_LocalSavePromptActive = false;
		m_LocalSaveRestore.Reset();
		GameClient()->Echo(Localize("Save restore dismissed."));
		return true;
	}
	if(m_LocalSaveRestore.Active() || m_LocalSaveConfirmation.Active())
	{
		GameClient()->Echo(Localize("A save is already being restored. Please wait."));
		return true;
	}
	if(!m_LocalSavePromptActive || Client()->State() != IClient::STATE_ONLINE || str_comp(m_aLastLocalSaveHintMap, Client()->GetCurrentMap()) != 0)
	{
		GameClient()->Echo(Localize("There is no pending save restore prompt."));
		return true;
	}
	if(Reply.m_Index < 1 || (size_t)Reply.m_Index > m_vLocalSaveCandidates.size())
	{
		GameClient()->Echo(Localize("Invalid save number. Use a number from the save list."));
		return true;
	}
	const SLocalSaveEntry &Entry = m_vLocalSaveCandidates[Reply.m_Index - 1];
	std::vector<SLocalSaveEntry> vEntries;
	LoadLocalSaveEntries(vEntries);
	if(std::none_of(vEntries.begin(), vEntries.end(), [&](const SLocalSaveEntry &Current) {
		   return Current.m_Map == Entry.m_Map && Current.m_Code == Entry.m_Code && Current.m_Players == Entry.m_Players;
	   }))
	{
		GameClient()->Echo(Localize("This save is no longer in the local save file."));
		return true;
	}
	auto World = LocalSaveWorld();
	if(World.m_aNames[1].empty())
		World.m_aNames[1] = Client()->DummyName();
	std::array<std::string, 2> Names;
	if(!QmLocalSaves::ParseNames(Entry.m_Players, Names))
		return true;
	Names = QmLocalSaves::AssignNames(Names, World.m_aNames);
	if(Client()->IsSixup() && (World.m_aNames[0] != Names[0] || (World.m_DummyConnected && World.m_aNames[1] != Names[1])))
	{
		GameClient()->Echo(Localize("This connection cannot change names while connected. Reconnect with the saved names first."));
		return true;
	}
	if(World.m_Racing)
	{
		GameClient()->Echo(Localize("Finish or reset the current race before restoring a save."));
		return true;
	}
	m_LocalSaveRestore.Begin(Entry, Names, time_get(), time_freq());
	GameClient()->m_IslandMessages.Post(QmIslandMessages::EKind::RESTORING, Reply.m_Index);
	char aMessage[512];
	if(CQmIslandMessages::PrivateMode())
		str_format(aMessage, sizeof(aMessage), Localize("Restoring save %d…"), Reply.m_Index);
	else
		str_format(aMessage, sizeof(aMessage), Localize("Restoring save %d: main '%s', dummy '%s'."), Reply.m_Index, Names[0].c_str(), Names[1].c_str());
	GameClient()->Echo(aMessage);
	return true;
}

void CQmLocalSaves::UpdateLocalSaveRestore()
{
	if(!m_LocalSaveRestore.Active() && !m_LocalSaveConfirmation.Active())
		return;
	const int64_t Now = time_get();
	const auto World = LocalSaveWorld();
	if(m_LocalSaveConfirmation.Active())
	{
		const auto &Request = m_LocalSaveConfirmation.Request();
		const int Id = GameClient()->m_aLocalIds[Request.m_Conn];
		if(!World.m_Online || str_comp_nocase(World.m_Map.c_str(), Request.m_Map.c_str()) != 0 || Now > Request.m_Deadline ||
			Id < 0 || Id >= MAX_CLIENTS || GameClient()->m_Teams.Team(Id) != Request.m_Team)
			CompleteLocalSaveLoad(false);
		else
		{
			const CNetObj_GameInfo *pInfo = GameClient()->m_Snap.m_pGameInfoObj;
			if(pInfo && World.m_Racing && GameClient()->m_Snap.m_pLocalCharacter &&
				m_LocalSaveConfirmation.RestoredRaceFromWarmupTimer(World.m_Map.c_str(), World.m_aTeams[g_Config.m_ClDummy], Client()->GameTick(g_Config.m_ClDummy), pInfo->m_WarmupTimer, Client()->GameTickSpeed(), Now))
				CompleteLocalSaveLoad(true);
		}
	}

	const auto Action = m_LocalSaveRestore.Update(World, Now, time_freq());
	const auto &Names = m_LocalSaveRestore.Names();
	switch(Action)
	{
	case QmLocalSaves::EAction::CONNECT:
		str_copy(g_Config.m_ClDummyName, Names[1].c_str());
		Client()->DummyConnect();
		break;
	case QmLocalSaves::EAction::RENAME:
		if(Client()->IsSixup())
		{
			m_LocalSaveRestore.Reset();
			GameClient()->m_IslandMessages.Post(QmIslandMessages::EKind::RESTORE_FAILED);
			GameClient()->Echo(Localize("This connection cannot change names while connected. Reconnect with the saved names first."));
			break;
		}
		if(World.m_aNames[0] != Names[0])
		{
			str_copy(g_Config.m_PlayerName, Names[0].c_str());
			GameClient()->SendInfo(false);
		}
		if(World.m_aNames[1] != Names[1])
		{
			str_copy(g_Config.m_ClDummyName, Names[1].c_str());
			GameClient()->SendDummyInfo(false);
		}
		break;
	case QmLocalSaves::EAction::JOIN_MAIN:
	case QmLocalSaves::EAction::JOIN_DUMMY:
	{
		char aCommand[32];
		str_format(aCommand, sizeof(aCommand), "/team %d", m_LocalSaveRestore.Team());
		GameClient()->m_Chat.SendChatOnConn(Action == QmLocalSaves::EAction::JOIN_MAIN ? IClient::CONN_MAIN : IClient::CONN_DUMMY, 0, aCommand);
		break;
	}
	case QmLocalSaves::EAction::INVITE:
	{
		// 邀请分身可兼容用户已有的自动锁队设置。
		const std::string Command = "/invite " + QmLocalSaves::QuotedArgument(Names[1]);
		GameClient()->m_Chat.SendChatOnConn(IClient::CONN_MAIN, 0, Command.c_str());
		break;
	}
	case QmLocalSaves::EAction::LOAD:
	{
		const std::string Command = QmLocalSaves::LoadCommand(m_LocalSaveRestore.Entry().m_Code);
		GameClient()->m_Chat.SendChatOnConn(IClient::CONN_MAIN, 0, Command.c_str());
		break;
	}
	case QmLocalSaves::EAction::FAILED:
		m_LocalSaveRestore.Reset();
		GameClient()->m_IslandMessages.Post(QmIslandMessages::EKind::RESTORE_FAILED);
		GameClient()->Echo(Localize("Save restore stopped: connection, names or team were not ready. The local record was kept."));
		break;
	case QmLocalSaves::EAction::WAIT:
		break;
	}
}

void CQmLocalSaves::MaybeShowLocalSaveJoinHint()
{
	if(Client()->State() != IClient::STATE_ONLINE || GameClient()->m_aLocalIds[0] < 0)
		return;

	const char *pCurrentMap = Client()->GetCurrentMap();
	if(!pCurrentMap || pCurrentMap[0] == '\0')
		return;
	if(str_comp(m_aLastLocalSaveHintMap, pCurrentMap) == 0)
		return;

	std::vector<SLocalSaveEntry> vEntries;
	bool FileExists = false;
	if(!LoadLocalSaveEntries(vEntries, &FileExists))
	{
		str_copy(m_aLastLocalSaveHintMap, pCurrentMap, sizeof(m_aLastLocalSaveHintMap));
		return;
	}

	std::vector<const SLocalSaveEntry *> vMatchedEntries;
	for(const SLocalSaveEntry &Entry : vEntries)
	{
		if(!Entry.m_Map.empty() && str_comp_nocase(Entry.m_Map.c_str(), pCurrentMap) == 0)
			vMatchedEntries.push_back(&Entry);
	}

	if(vMatchedEntries.empty())
	{
		str_copy(m_aLastLocalSaveHintMap, pCurrentMap, sizeof(m_aLastLocalSaveHintMap));
		return;
	}

	char aMessage[1024];
	str_format(aMessage, sizeof(aMessage), Localize("- You have %d saves on this map!"), (int)vMatchedEntries.size());
	GameClient()->Echo(aMessage);

	const bool Private = CQmIslandMessages::PrivateMode();
	if(!Private)
	{
		std::string PlayersLine = Localize("- Save owners in order:");
		std::string CodesLine = Localize("- Save codes in order:");
		const int DisplayCount = std::min((int)vMatchedEntries.size(), LOCAL_SAVE_JOIN_HINT_MAX_ITEMS);
		for(int EntryIndex = 0; EntryIndex < DisplayCount; ++EntryIndex)
		{
			const SLocalSaveEntry *pEntry = vMatchedEntries[EntryIndex];
			if(EntryIndex > 0)
			{
				PlayersLine += ",";
				CodesLine += ",";
			}
			PlayersLine += pEntry->m_Players.empty() ? Localize("Unknown") : pEntry->m_Players;
			CodesLine += pEntry->m_Code.empty() ? Localize("No code") : pEntry->m_Code;
		}
		if(DisplayCount < (int)vMatchedEntries.size())
		{
			PlayersLine += ",...";
			CodesLine += ",...";
		}
		GameClient()->Echo(PlayersLine.c_str());
		GameClient()->Echo(CodesLine.c_str());
	}

	m_vLocalSaveCandidates = QmLocalSaves::Candidates(vEntries, pCurrentMap);
	m_LocalSavePromptActive = !m_vLocalSaveCandidates.empty();
	GameClient()->m_IslandMessages.Post(m_LocalSavePromptActive ? QmIslandMessages::EKind::RESTORABLE : QmIslandMessages::EKind::MAP_SAVES, (int)vMatchedEntries.size());
	if(m_LocalSavePromptActive)
	{
		auto World = LocalSaveWorld();
		if(World.m_aNames[1].empty())
			World.m_aNames[1] = Client()->DummyName();
		GameClient()->Echo(Localize("Restore a two-player save? /qm Yes uses the newest; /qm Yes number selects another. /qm No dismisses."));
		for(size_t Index = 0; Index < m_vLocalSaveCandidates.size(); ++Index)
		{
			const auto &Entry = m_vLocalSaveCandidates[Index];
			if(Private)
			{
				str_format(aMessage, sizeof(aMessage), "%d. %s", (int)Index + 1, Entry.m_Time.c_str());
				GameClient()->Echo(aMessage);
				continue;
			}
			std::array<std::string, 2> Names;
			QmLocalSaves::ParseNames(Entry.m_Players, Names);
			Names = QmLocalSaves::AssignNames(Names, World.m_aNames);
			str_format(aMessage, sizeof(aMessage), Localize("%d. %s | main: %s | dummy: %s"), (int)Index + 1, Entry.m_Time.c_str(), Names[0].c_str(), Names[1].c_str());
			GameClient()->Echo(aMessage);
		}
	}

	str_copy(m_aLastLocalSaveHintMap, pCurrentMap, sizeof(m_aLastLocalSaveHintMap));
}

void CQmLocalSaves::ConBindEditor(IConsole::IResult *pResult, void *pUserData)
{
	(void)pResult;
	CQmLocalSaves *pThis = static_cast<CQmLocalSaves *>(pUserData);
	pThis->GameClient()->m_Menus.OpenBindEditorWorkspace();
}

void CQmLocalSaves::ConSaveList(IConsole::IResult *pResult, void *pUserData)
{
	CQmLocalSaves *pThis = static_cast<CQmLocalSaves *>(pUserData);
	// 如果用户指定了地图名，使用指定的；否则使用当前地图
	const char *pFilterMap = pResult->NumArguments() > 0 ? pResult->GetString(0) : pThis->Client()->GetCurrentMap();

	std::vector<SLocalSaveEntry> vEntries;
	bool FileExists = false;
	if(!pThis->LoadLocalSaveEntries(vEntries, &FileExists))
	{
		pThis->GameClient()->Echo(FileExists ? Localize("Failed to read saves file") : Localize("No local saves file found (ddnet-saves.txt)"));
		return;
	}

	int Count = 0;

	// 显示标题
	char aTitle[256];
	if(pFilterMap && pFilterMap[0] != '\0')
		str_format(aTitle, sizeof(aTitle), Localize("=== Saves for '%s' ==="), pFilterMap);
	else
		str_copy(aTitle, Localize("=== All Local Saves ==="));
	pThis->GameClient()->Echo(aTitle);

	const bool Private = CQmIslandMessages::PrivateMode();
	for(const SLocalSaveEntry &Entry : vEntries)
	{
		// 过滤地图
		if(pFilterMap && pFilterMap[0] != '\0')
		{
			// 精确匹配地图名（不区分大小写）
			if(str_comp_nocase(Entry.m_Map.c_str(), pFilterMap) != 0)
				continue;
		}

		// 输出格式: [玩家名] 密码 (地图: xxx, 保存时间: xxx)
		char aOutput[512];
		const char *pPlayers = Entry.m_Players.empty() ? Localize("Unknown") : Entry.m_Players.c_str();
		const char *pCode = Entry.m_Code.empty() ? Localize("No code") : Entry.m_Code.c_str();
		str_format(aOutput, sizeof(aOutput), Localize("[%s] %s (Map: %s, Time: %s)"),
			Private ? "***" : pPlayers,
			Private ? "***" : pCode,
			Entry.m_Map.empty() ? Localize("Unknown") : Entry.m_Map.c_str(),
			Entry.m_Time.empty() ? Localize("Unknown") : Entry.m_Time.c_str());
		pThis->GameClient()->Echo(aOutput);
		Count++;
	}

	char aCountMsg[128];
	str_format(aCountMsg, sizeof(aCountMsg), Localize("Total: %d save(s)"), Count);
	pThis->GameClient()->Echo(aCountMsg);
}
