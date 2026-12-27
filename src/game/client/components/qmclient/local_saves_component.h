#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_LOCAL_SAVES_COMPONENT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_LOCAL_SAVES_COMPONENT_H

#include <engine/shared/console.h>

#include <game/client/component.h>
#include <game/client/components/qmclient/local_saves.h>

#include <string>
#include <vector>

struct CNetMsg_Sv_Chat;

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
	QmLocalSaves::CRestore::SWorld LocalSaveWorld() const;
	void UpdateLocalSaveRestore();
	void CompleteLocalSaveLoad(bool Success);
	static void ConSaveList(IConsole::IResult *pResult, void *pUserData);
	static void ConBindEditor(IConsole::IResult *pResult, void *pUserData);
};

#endif
