/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_INFOMESSAGES_H
#define GAME_CLIENT_COMPONENTS_INFOMESSAGES_H
#include <engine/textrender.h>

#include <game/client/component.h>
#include <game/client/render.h>
#include <game/client/ui_rect.h>

#include <cmath>
#include <cstdint>

inline bool InfoMessageExpired(int CurrentTick, int MessageTick, int TickSpeed) noexcept
{
	return static_cast<int64_t>(CurrentTick) - MessageTick > static_cast<int64_t>(TickSpeed) * 10;
}

namespace QmInfoMessages
{
	// 播报的逻辑高度是普通 HUD 的六倍。列表边界已经包含 HUD 编辑器的位移和缩放。
	inline constexpr float HUD_SCALE = 6.0f;
	inline constexpr float HEIGHT = 300.0f * HUD_SCALE;
	inline constexpr int MAX_ROWS = 5;
	inline constexpr float ROW_HEIGHT = 46.0f;
	// 旗帜和图标可以超出文字行，在行框外留出间距。
	inline constexpr float GAP = 4.0f * HUD_SCALE;

	// 列表放大到接近全屏时，保留一列完整播报的空间。按容量计算，避免每次死亡都改变可见队员数。
	inline float MaxFrozenHudHeight(float AnchorY, float StartY)
	{
		constexpr float FeedHeight = MAX_ROWS * ROW_HEIGHT;
		const float Above = std::ceil((StartY + FeedHeight + GAP) / HUD_SCALE);
		if(AnchorY >= Above)
			return HEIGHT / HUD_SCALE - Above;
		return std::floor((HEIGHT - FeedHeight - 2.0f * GAP) / HUD_SCALE) - AnchorY;
	}

	inline vec2 AvoidFrozenTees(const CUIRect &Feed, const CUIRect &FrozenHud)
	{
		if(FrozenHud.w <= 0.0f || FrozenHud.h <= 0.0f || Feed.w <= 0.0f || Feed.h <= 0.0f)
			return vec2(0.0f, 0.0f);

		const float Left = FrozenHud.x * HUD_SCALE;
		const float Right = (FrozenHud.x + FrozenHud.w) * HUD_SCALE;
		const float Top = FrozenHud.y * HUD_SCALE;
		const float Below = (FrozenHud.y + FrozenHud.h) * HUD_SCALE + GAP;
		if(Feed.x >= Right || Feed.x + Feed.w <= Left || Feed.y >= Below || Feed.y + Feed.h + GAP <= Top)
			return vec2(0.0f, 0.0f);

		if(Below + Feed.h + GAP <= HEIGHT)
			return vec2(0.0f, Below - Feed.y);
		if(Left >= Feed.w + GAP)
			return vec2(Left - GAP - Feed.w - Feed.x, 0.0f);
		return vec2(0.0f, 0.0f);
	}
}

class CInfoMessages : public CComponent
{
	int m_SpriteQuadContainerIndex = -1;
	int m_QuadOffsetRaceFlag = -1;

	enum
	{
		MAX_INFOMSGS = QmInfoMessages::MAX_ROWS,
		MAX_KILLMSG_TEAM_MEMBERS = 4,
	};

	enum EType
	{
		TYPE_KILL,
		TYPE_FINISH,
	};

	struct CInfoMsg
	{
		EType m_Type;
		int m_Tick;

		int m_aVictimIds[MAX_KILLMSG_TEAM_MEMBERS];
		int m_VictimDDTeam;
		char m_aVictimName[64];
		STextContainerIndex m_VictimTextContainerIndex;
		std::shared_ptr<CManagedTeeRenderInfo> m_apVictimManagedTeeRenderInfos[MAX_KILLMSG_TEAM_MEMBERS];
		int m_KillerId;
		char m_aKillerName[64];
		STextContainerIndex m_KillerTextContainerIndex;
		std::shared_ptr<CManagedTeeRenderInfo> m_pKillerManagedTeeRenderInfo;

		// kill msg
		int m_Weapon;
		int m_ModeSpecial; // for CTF, if the guy is carrying a flag for example
		int m_FlagCarrierBlue;
		int m_TeamSize;

		// finish msg
		int m_TimeMs;
		int m_Diff;
		char m_aTimeText[32];
		char m_aDiffText[32];
		STextContainerIndex m_TimeTextContainerIndex;
		STextContainerIndex m_DiffTextContainerIndex;
		bool m_RecordPersonal;
	};

	CInfoMsg m_aInfoMsgs[MAX_INFOMSGS];
	int m_InfoMsgCurrent;

	CInfoMsg CreateInfoMsg(EType Type);
	void AddInfoMsg(const CInfoMsg &InfoMsg);
	float MessageWidth(const CInfoMsg &InfoMsg) const;
	void RenderKillMsg(const CInfoMsg &InfoMsg, float x, float y);
	void RenderFinishMsg(const CInfoMsg &InfoMsg, float x, float y);

	void OnTeamKillMessage(const struct CNetMsg_Sv_KillMsgTeam *pMsg);
	void OnKillMessage(const struct CNetMsg_Sv_KillMsg *pMsg);
	void OnRaceFinishMessage(const struct CNetMsg_Sv_RaceFinish *pMsg);

	void CreateTextContainersIfNotCreated(CInfoMsg &InfoMsg);
	void DeleteTextContainers(CInfoMsg &InfoMsg);
	void ResetMessage(CInfoMsg &InfoMsg);

public:
	int Sizeof() const override { return sizeof(*this); }
	float StartY() const;
	void OnWindowResize() override;
	void OnReset() override;
	void OnRender() override;
	void OnMessage(int MsgType, void *pRawMsg) override;
	void OnInit() override;
};

#endif
