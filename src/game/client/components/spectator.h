/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_SPECTATOR_H
#define GAME_CLIENT_COMPONENTS_SPECTATOR_H
#include <base/vmath.h>

#include <engine/console.h>

#include <game/client/component.h>
#include <game/client/components/qmclient/online_replay_player.h>
#include <game/client/components/qmclient/spectator_friend_priority.h>
#include <game/client/components/qmclient/spectator_selector_layout.h>
#include <game/client/components/qmclient/spectator_tele_search.h>
#include <game/client/ui.h>

#include <memory>
#include <optional>

namespace qm_spectator_layout
{
	// 仅复用静止姿势在当前行高下的尺寸和垂直居中量。每帧仍取当前皮肤、颜色与纹理。
	class CTeeRowFit
	{
		struct SKey
		{
			float m_Size;
			float m_RowHeight;
			bool m_Sixup;
			bool m_Fat;
			int m_BodyOffsetY, m_BodyHeight, m_BodyMaxHeight;
			int m_FeetOffsetY, m_FeetHeight, m_FeetMaxHeight;
			bool operator==(const SKey &) const = default;
		};
		std::optional<SKey> m_Key;
		float m_Size = 0.0f;
		float m_OffsetY = 0.0f;

	public:
		float Apply(STeeDrawInfo &Info, float RowHeight)
		{
			const auto &Body = Info.m_Skin.m_SkinMetrics.m_Body;
			const auto &Feet = Info.m_Skin.m_SkinMetrics.m_Feet;
			const bool Sixup = Info.m_Skin.m_aSixup[g_Config.m_ClDummy].PartTexture(protocol7::SKINPART_BODY).IsValid();
			const SKey Key{Info.m_Size, RowHeight, Sixup, g_Config.m_ClFatSkins != 0,
				Body.m_OffsetY.m_Value, Body.m_Height.m_Value, Body.m_MaxHeight.m_Value,
				Feet.m_OffsetY.m_Value, Feet.m_Height.m_Value, Feet.m_MaxHeight.m_Value};
			if(m_Key != Key)
			{
				FitTeeToRow(Info, RowHeight);
				vec2 Offset;
				CRenderTools::GetRenderTeeOffsetToRenderedTee(CAnimState::GetIdle(), Info, Offset);
				m_Size = Info.m_Size;
				m_OffsetY = Offset.y;
				m_Key = Key;
			}
			Info.m_Size = m_Size;
			return m_OffsetY;
		}
	};
} // namespace qm_spectator_layout

namespace QmSpectatorSelection
{
	// 上下键按服务器的队伍和名称顺序移动，独立于选择器里的好友优先排序。
	// 顺序表的空位通常集中在尾部，反向切换也从表头找，遇到当前项就能返回上一名玩家。
	inline int NextPlayer(const CNetObj_PlayerInfo *const (&apPlayers)[MAX_CLIENTS], int Current, bool Reverse)
	{
		int Fallback = SPEC_FREEVIEW;
		bool AfterCurrent = Current < 0 || Current >= MAX_CLIENTS;
		for(const auto *pPlayer : apPlayers)
		{
			if(!pPlayer)
				continue;
			const bool CurrentRow = pPlayer->m_ClientId == Current;
			if(Reverse && CurrentRow && Fallback != SPEC_FREEVIEW)
				return Fallback;
			if(pPlayer->m_Team != TEAM_SPECTATORS)
			{
				if(!Reverse && AfterCurrent)
					return pPlayer->m_ClientId;
				// 回绕或当前玩家离开时，正向取首人，反向取末人。
				if(Reverse || Fallback == SPEC_FREEVIEW)
					Fallback = pPlayer->m_ClientId;
			}
			// 旁观者也能作为当前项定位，但不成为新的目标。
			if(CurrentRow)
				AfterCurrent = true;
		}
		return Fallback;
	}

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

	double m_MultiViewActivateDelay;

	qm_spectator_friends::CServerRows m_ServerRows;
	struct SSelectorCache;
	std::unique_ptr<SSelectorCache> m_pSelectorCache;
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
	~CSpectator() override;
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
