/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_SPECTATOR_H
#define GAME_CLIENT_COMPONENTS_SPECTATOR_H
#include <base/vmath.h>

#include <engine/console.h>

#include <game/client/component.h>
#include <game/client/components/qmclient/online_replay_player.h>
#include <game/client/components/qmclient/spectator_friend_priority.h>
#include <game/client/components/qmclient/spectator_tele_search.h>
#include <game/client/ui.h>

#include <memory>
#include <optional>

namespace qm_spectator_layout
{
	struct SSelectorLayout;
}

namespace QmSpectatorSelection
{
	template<typename TIsSnapshotPlayerActive>
	bool ShouldDimDemoPlayer(bool DemoPlayback, bool RankViewActive, TIsSnapshotPlayerActive IsSnapshotPlayerActive)
	{
		// Rank 列表使用影子成员编号，只有普通 demo 行可以查询玩家快照。
		return DemoPlayback && !RankViewActive && !IsSnapshotPlayerActive();
	}
}

class CSpectator : public CComponent
{
	enum
	{
		MULTI_VIEW = -4,
		NO_SELECTION = -3,
	};

	bool m_Active;
	bool m_WasActive;
	bool m_PresentationInitialized;

	int m_SelectedSpectatorId;
	vec2 m_SelectorMouse;

	CUi::CTouchState m_TouchState;

	float m_MultiViewActivateDelay;

	qm_spectator_friends::CServerRows m_ServerRows;
	std::unique_ptr<qm_spectator_friends::CSelectorLabels> m_pSelectorLabels;
	std::optional<qm_spectator_tele::CNumberGrid> m_TeleGrid;
	// 自由视角切换需要一帧才生效，位置留到生效后再设置，避免被跟随镜头覆盖。
	bool m_TeleSearchPending = false;
	vec2 m_TeleSearchPosition = vec2(0.0f, 0.0f);

	bool CanChangeSpectatorId();
	void FindTele(int Slot);
	void RenderTeleSearch(vec2 Mouse, const qm_spectator_layout::SSelectorLayout &Layout, float Alpha, bool MousePressed);
	// 在线回放使用正常旁观选择器与共用 demo 播放 HUD。
	bool GhostFreeCameraCanPan() const;
	COnlineReplayUiState m_ReplayUi;

	static void ConKeySpectator(IConsole::IResult *pResult, void *pUserData);
	static void ConSpectate(IConsole::IResult *pResult, void *pUserData);
	static void ConSpectateNext(IConsole::IResult *pResult, void *pUserData);
	static void ConSpectatePrevious(IConsole::IResult *pResult, void *pUserData);
	static void ConSpectateClosest(IConsole::IResult *pResult, void *pUserData);
	static void ConMultiView(IConsole::IResult *pResult, void *pUserData);

public:
	CSpectator();
	int Sizeof() const override { return sizeof(*this); }

	void OnConsoleInit() override;
	bool OnCursorMove(float x, float y, IInput::ECursorType CursorType) override;
	bool OnInput(const IInput::CEvent &Event) override;
	void OnRender() override;
	void OnRelease() override;
	void OnReset() override;

	void Spectate(int SpectatorId);
	// 触控旁观与控制台共用玩家顺序，调用方决定是否允许离开录制者视角。
	void SpectateNext(bool Reverse);
	void SpectateClosest();
	bool PlaybackControlsActive() const;
	// 开关查看模式控制卡，播放会话保持不变。
	void OpenReplayPanel() { m_ReplayUi.OpenPanel(); }
	void CloseReplayPanel() { m_ReplayUi.ClosePanel(); }
	bool IsActive() const { return m_Active; }
};

#endif
