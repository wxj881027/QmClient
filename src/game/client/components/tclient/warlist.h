#ifndef GAME_CLIENT_COMPONENTS_TCLIENT_WARLIST_H
#define GAME_CLIENT_COMPONENTS_TCLIENT_WARLIST_H

#include <base/str.h>

#include <engine/console.h>
#include <engine/shared/protocol.h>

#include <game/client/client_scene.h>
#include <game/client/component.h>
#include <game/client/components/qmclient/warlist_model.h>

#include <vector>

// 目录版本能跳过整份未变的名单。有人进出时只对变动槽位重新匹配，
// 这里只保存匹配所需的昵称、战队和版本，不借用快照或可被编辑的名单条目。
class CWarPlayerData : public CWarDataCache
{
	char m_aMatchedName[MAX_NAME_LENGTH] = "";
	char m_aMatchedClan[MAX_CLAN_LENGTH] = "";
	uint64_t m_ListRevision = 0;
	bool m_Ready = false;
	bool m_Enemy = false;

public:
	bool Enemy() const { return m_Enemy; }

	bool Current(uint64_t Revision, const char *pName, const char *pClan) const
	{
		return m_Ready && m_ListRevision == Revision && str_comp(m_aMatchedName, pName) == 0 && str_comp(m_aMatchedClan, pClan) == 0;
	}

	void Departed()
	{
		m_Ready = false;
		m_Enemy = false;
		Reset(3);
	}

	bool Refresh(CQmWarListModel &Model, const char *pName, const char *pClan)
	{
		if(Current(Model.Revision(), pName, pClan))
			return true;
		m_Ready = false;
		m_Enemy = false;
		if(Model.m_WarTypeIndicesDirty)
			Model.RefreshWarTypeIndices();
		if(!Reset(Model.m_WarTypes.size()))
			return false;

		Model.VisitMatches(pName, pClan, [&](const CWarEntry &Entry, bool ByName) {
			ApplyMatch(Entry, ByName);
			m_Enemy |= Model.IsEnemyType(Entry.m_pWarType);
			return true;
		});
		str_copy(m_aMatchedName, pName);
		str_copy(m_aMatchedClan, pClan);
		m_ListRevision = Model.Revision();
		m_Ready = true;
		return true;
	}
};

class CWarList : public CComponent, public CQmWarListModel
{
	uint64_t m_LastIdentityRevision = 0;
	uint64_t m_LastListRevision = 0;
	bool m_PlayersReady = false;
	CClientScene::CIds m_LastActive;
	bool PlayersCurrent() const;

	// The war list will have these commands
	//
	// Preset Commands
	// .war [name] [reason]
	// .clanwar [name] [reason]
	// .team [name] [reason]
	// .clanteam [name] [reason]
	// .delwar [name]
	// .delteam [name]
	// .delclanwar [name]
	// .delclanteam [team]
	//
	// Generic Commands
	// .name [type] [name] [reason]
	// .clan [type] [clan] [reason]
	// .delname [type] [name]
	// .delclan [type] [clan]
	//
	// Backend commands
	// update_war_group [index] [type] [color]
	// add_war_entry [type] [name] [clan] [reason]

	// Preset war Commands
	static void ConNameIndex(IConsole::IResult *pResult, void *pUserData);
	static void ConClanIndex(IConsole::IResult *pResult, void *pUserData);
	static void ConRemoveNameIndex(IConsole::IResult *pResult, void *pUserData);
	static void ConRemoveClanIndex(IConsole::IResult *pResult, void *pUserData);

	static void ConNameTeam(IConsole::IResult *pResult, void *pUserData);
	static void ConClanTeam(IConsole::IResult *pResult, void *pUserData);
	static void ConRemoveNameWar(IConsole::IResult *pResult, void *pUserData);
	static void ConRemoveNameTeam(IConsole::IResult *pResult, void *pUserData);
	static void ConRemoveClanWar(IConsole::IResult *pResult, void *pUserData);
	static void ConRemoveClanTeam(IConsole::IResult *pResult, void *pUserData);

	// Generic Commands
	static void ConName(IConsole::IResult *pResult, void *pUserData);
	static void ConClan(IConsole::IResult *pResult, void *pUserData);
	static void ConRemoveName(IConsole::IResult *pResult, void *pUserData);
	static void ConRemoveClan(IConsole::IResult *pResult, void *pUserData);

	// Backend Commands for config file
	static void ConAddWarEntry(IConsole::IResult *pResult, void *pUserData);
	static void ConUpsertWarType(IConsole::IResult *pResult, void *pUserData);

	static void ConfigSaveCallback(IConfigManager *pConfigManager, void *pUserData);

public:
	CWarPlayerData m_WarPlayers[MAX_CLIENTS];

	int Sizeof() const override { return sizeof(*this); }
	void OnNewSnapshot() override;
	void OnConsoleInit() override;

	void UpdateWarPlayers();

	void AddWarEntryInGame(int WarType, const char *pName, const char *pReason, bool IsClan);
	void RemoveWarEntryInGame(int WarType, const char *pName, bool IsClan);

	ColorRGBA GetPriorityColor(int ClientId);
	ColorRGBA GetNameplateColor(int ClientId);
	ColorRGBA GetClanColor(int ClientId);
	bool GetAnyWar(int ClientId);
	bool GetNameWar(int ClientId);
	bool GetClanWar(int ClientId);
	bool IsEnemy(int ClientId) const;

	void GetReason(char *pReason, int ClientId);
	CWarDataCache &GetWarData(int ClientId);

	void SortWarEntries();
};

#endif
