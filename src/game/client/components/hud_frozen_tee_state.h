// 请抬头享受阳光｜日子很好 我很我---------致咩子
#ifndef GAME_CLIENT_COMPONENTS_HUD_FROZEN_TEE_STATE_H
#define GAME_CLIENT_COMPONENTS_HUD_FROZEN_TEE_STATE_H

#include <base/str.h>

#include <engine/shared/protocol.h>

#include <game/client/ui_rect.h>
#include <game/client_id_set.h>
#include <game/teamscore.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>

// 冻结列表、落水榜和相对进度共用队伍成员，保留同队内的客户端编号顺序。
class CHudTeamRoster
{
	static_assert(MAX_CLIENTS <= 256);
	uint64_t m_Revision = 0;
	bool m_Ready = false;
	std::array<uint8_t, MAX_CLIENTS> m_aIds{};
	std::array<uint16_t, NUM_DDRACE_TEAMS + 1> m_aOffsets{};

public:
	template<typename TScene, typename TTeams>
	std::span<const uint8_t> Members(const TScene &Scene, const TTeams &Teams, int Team)
	{
		if(Team < TEAM_FLOCK || Team >= NUM_DDRACE_TEAMS)
			return {};
		if(!m_Ready || m_Revision != Scene.TeamRevision())
		{
			m_aOffsets.fill(0);
			const auto &Players = Scene.Players();
			std::array<int, MAX_CLIENTS> aTeamById;
			for(const int Id : Players)
			{
				const int PlayerTeam = Teams.Team(Id);
				aTeamById[Id] = PlayerTeam;
				if(PlayerTeam >= TEAM_FLOCK && PlayerTeam < NUM_DDRACE_TEAMS)
					++m_aOffsets[PlayerTeam];
			}
			for(int i = 1; i <= NUM_DDRACE_TEAMS; ++i)
				m_aOffsets[i] += m_aOffsets[i - 1];
			// 倒序填充，把每组的末端下标就地变为起始下标。
			auto It = Players.end();
			while(It != Players.begin())
			{
				const auto Id = *--It;
				const int PlayerTeam = aTeamById[Id];
				if(PlayerTeam >= TEAM_FLOCK && PlayerTeam < NUM_DDRACE_TEAMS)
					m_aIds[--m_aOffsets[PlayerTeam]] = static_cast<uint8_t>(Id);
			}
			m_Ready = true;
			m_Revision = Scene.TeamRevision();
		}
		return {m_aIds.data() + m_aOffsets[Team], static_cast<size_t>(m_aOffsets[Team + 1] - m_aOffsets[Team])};
	}
};

struct SHudFrozenTeamInfo
{
	bool m_Available = false;
	int m_NumInTeam = 0;
	int m_NumFrozen = 0;
	int m_LocalTeamId = 0;
	bool m_ShowList = false;
	CClientIdSet m_Members{};
	CClientIdSet m_Frozen{};

	template<typename TIsFrozen>
	void Prepare(std::span<const uint8_t> Members, bool ShowText, bool ShowList, TIsFrozen &&IsFrozen)
	{
		m_ShowList = ShowList;
		m_NumInTeam = static_cast<int>(Members.size());
		m_NumFrozen = 0;
		m_Members.clear();
		m_Frozen.clear();
		// 单独显示头像时，先用人数计算布局，得到可见行数后才读玩家状态。
		if(!ShowText)
			return;
		for(const int Id : Members)
		{
			const bool Frozen = IsFrozen(Id);
			m_NumFrozen += Frozen;
			if(ShowList)
			{
				m_Members.insert(Id);
				if(Frozen)
					m_Frozen.insert(Id);
			}
		}
	}

	template<typename TIsFrozen, typename TVisit>
	void ForEachVisible(std::span<const uint8_t> Members, int Capacity, TIsFrozen &&IsFrozen, TVisit &&Visit) const
	{
		if(!m_ShowList || Capacity <= 0 || m_NumInTeam <= 0)
			return;
		int Slot = 0;
		auto Pending = m_Frozen;
		if(m_Members.empty())
		{
			// 没有全队统计时，按编号读取到未冻结头像填满为止。冻结的队员只记录编号，不重复读状态。
			const bool Overflow = m_NumInTeam > Capacity;
			for(const int Id : Members)
			{
				const bool Frozen = IsFrozen(Id);
				if(Overflow && Frozen)
					Pending.insert(Id);
				else
				{
					Visit(Id, Frozen, Slot++);
					if(Slot >= Capacity)
						return;
				}
			}
		}
		else if(m_NumInTeam <= Capacity)
		{
			m_Members.VisitSnapshot([&](int Id) { Visit(Id, m_Frozen.contains(Id), Slot++); });
			return;
		}
		else
		{
			for(const int Id : m_Members.Without(m_Frozen))
			{
				Visit(Id, false, Slot++);
				if(Slot >= Capacity)
					return;
			}
		}
		for(const int Id : Pending)
		{
			Visit(Id, true, Slot++);
			if(Slot >= Capacity)
				return;
		}
	}
};

class CHudFrozenSummary
{
	int m_Count = -1;
	int m_Total = -1;
	char m_aText[32]{};

public:
	const char *Get(const SHudFrozenTeamInfo &Info, int Mode)
	{
		if(!Info.m_Available || (Mode != 1 && Mode != 2))
			return "";
		const int Count = Mode == 1 ? Info.m_NumInTeam - Info.m_NumFrozen : Info.m_NumFrozen;
		if(m_Count != Count || m_Total != Info.m_NumInTeam)
		{
			m_Count = Count;
			m_Total = Info.m_NumInTeam;
			str_format(m_aText, sizeof(m_aText), "%d/%d", m_Count, m_Total);
		}
		return m_aText;
	}
};

struct SHudFrozenTeeState
{
	bool m_DeathOverride = false;
	int m_DeathBarrierTick = -1;
};

inline void QmHudMarkTeeDead(SHudFrozenTeeState &State, int GameTick, int PredictedGameTick)
{
	State.m_DeathOverride = true;
	State.m_DeathBarrierTick = std::max(GameTick, PredictedGameTick);
}

inline void QmHudObserveTeeCharacterSnapshot(SHudFrozenTeeState &State, bool HasCharacter, int SnapshotTick)
{
	if(State.m_DeathOverride && HasCharacter && SnapshotTick > State.m_DeathBarrierTick)
		State = {};
}

inline bool QmHudTeeIsFrozen(const SHudFrozenTeeState &State, int FreezeEnd, bool DeepFrozen)
{
	return !State.m_DeathOverride && (FreezeEnd > 0 || DeepFrozen);
}

struct SHudFrozenTeeLayout
{
	CUIRect m_Rect{};
	float m_TeeSize = 0.0f;
	int m_Columns = 0;
	int m_Rows = 0;

	int Capacity() const { return m_Columns * m_Rows; }

	void LimitHeight(float Height)
	{
		while(m_Rows > 1 && m_Rect.h > Height)
		{
			--m_Rows;
			m_Rect.h -= m_TeeSize;
		}
	}

	vec2 TeePosition(int Index) const
	{
		return vec2(m_Rect.x + (Index % m_Columns + 0.5f) * m_TeeSize,
			m_Rect.y + (Index / m_Columns + 0.7f) * m_TeeSize);
	}
};

// 返回编辑器变换前的布局。只用缩放值限制可容纳的行列数，实际缩放由编辑器统一应用。
inline SHudFrozenTeeLayout QmHudFrozenTeeLayout(float HudWidth, float HudHeight, int NumTees, float TeeSize, int MaxRows, bool ShowStats, float IslandRight, float Scale = 1.0f)
{
	if(NumTees <= 0 || MaxRows <= 0 || TeeSize <= 0.0f || HudHeight <= 0.0f || HudWidth <= 0.0f || Scale <= 0.0f)
		return {};

	constexpr float BottomPadding = 3.0f;
	const float Aspect = HudWidth / HudHeight;
	const float DefaultLeft = HudWidth * 0.5f + 38.0f * Aspect / 1.78f - TeeSize * 0.5f;
	const float Left = std::clamp(std::max(DefaultLeft, IslandRight + 4.0f), 0.0f, std::max(0.0f, HudWidth - TeeSize));
	const float RowWidth = (ShowStats ? 8.3f : 9.5f) * Aspect * 13.0f;
	const float AvailableWidth = std::min({RowWidth, HudWidth - Left, HudWidth / Scale});
	const int Columns = std::min(NumTees, std::max(1, (int)(AvailableWidth / TeeSize)));
	const int Rows = std::min(MaxRows, 1 + (NumTees - 1) / Columns);
	SHudFrozenTeeLayout Layout{{Left, 0.0f, Columns * TeeSize, Rows * TeeSize + BottomPadding}, TeeSize, Columns, Rows};
	Layout.LimitHeight(HudHeight / Scale);
	return Layout;
}

#endif
