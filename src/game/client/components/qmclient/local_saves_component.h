#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_LOCAL_SAVES_COMPONENT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_LOCAL_SAVES_COMPONENT_H

#include <engine/shared/console.h>

#include <game/client/client_scene.h>
#include <game/client/component.h>
#include <game/client/components/qmclient/local_saves.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

struct CNetMsg_Sv_Chat;

// 双人存档只在选择、加入或检查目标队伍时需要人数。队伍消息可在同一 tick 更新，
// 使用场景的队伍版本，不缓存主副号选择、角色状态或玩家名称。
class CTClientRestoreTeams
{
	std::array<int, NUM_DDRACE_TEAMS> m_aSizes{};
	uint64_t m_Revision = 0;

public:
	template<typename TClients, typename TTeams>
	const auto &Sizes(const CClientScene &Scene, const TClients &aClients, const TTeams &Teams)
	{
		if(Scene.HasRelations() && m_Revision == Scene.TeamRevision())
			return m_aSizes;

		m_aSizes.fill(0);
		for(const int Id : Scene.HasRelations() ? Scene.Active() : CClientScene::CIds::All())
		{
			if(!aClients[Id].m_Active)
				continue;
			const int Team = Teams.Team(Id);
			if(Team >= 0 && Team < NUM_DDRACE_TEAMS)
				++m_aSizes[Team];
		}
		m_Revision = Scene.HasRelations() ? Scene.TeamRevision() : 0;
		return m_aSizes;
	}
};

// 本地存档（ddnet-saves.txt）提示、/qm 回复解析与自动恢复流程。
class CQmLocalSaves : public CComponent
{
public:
	int Sizeof() const override { return sizeof(*this); }
	void OnConsoleInit() override;
	void OnUpdate() override;
	void OnNewSnapshot() override;
	void OnStateChange(int NewState, int OldState) override;

	void TrackLocalSaveLoadCommand(int Conn, const char *pLine);
	bool TryHandleLocalSaveReply(const char *pLine);
	void HandleLocalSaveMessage(const CNetMsg_Sv_Chat *pMsg, int Conn);

private:
	using SLocalSaveEntry = QmLocalSaves::SEntry;
	char m_aLastLocalSaveHintMap[128] = "";
	std::vector<SLocalSaveEntry> m_vLocalSaveCandidates;
	bool m_LocalSavePromptActive = false;
	QmLocalSaves::CConfirmation m_LocalSaveConfirmation;
	QmLocalSaves::CRestore m_LocalSaveRestore;
	bool LoadLocalSaveEntries(std::vector<SLocalSaveEntry> &vEntries, bool *pFileExists = nullptr) const;
	bool RemoveLocalSaveByCode(const char *pMap, const char *pCode);
	void MaybeShowLocalSaveJoinHint();
	CTClientRestoreTeams m_RestoreTeams;
	QmLocalSaves::CRestore::SWorld LocalSaveWorld() const;
	void UpdateLocalSaveRestore();
	void CompleteLocalSaveLoad(bool Success);
	static void ConSaveList(IConsole::IResult *pResult, void *pUserData);
	static void ConBindEditor(IConsole::IResult *pResult, void *pUserData);
};

#endif
