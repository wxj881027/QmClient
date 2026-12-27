// 请抬头享受阳光｜日子很好 我很我---------致咩子
#ifndef GAME_CLIENT_COMPONENTS_HUD_FROZEN_TEE_STATE_H
#define GAME_CLIENT_COMPONENTS_HUD_FROZEN_TEE_STATE_H

#include <engine/shared/protocol.h>

#include <game/client/ui_rect.h>

#include <algorithm>
#include <array>
#include <cstdint>

struct SHudFrozenTeamInfo
{
	bool m_Available = false;
	int m_NumInTeam = 0;
	int m_NumFrozen = 0;
	int m_LocalTeamId = 0;

	// 统计时按客户端编号记录本帧成员。布局确定后只遍历这份名单。
	void AddMember(int ClientId, bool Frozen)
	{
		if(ClientId < 0 || ClientId >= MAX_CLIENTS || m_NumInTeam >= MAX_CLIENTS)
			return;
		m_aMembers[m_NumInTeam++] = {static_cast<uint8_t>(ClientId), Frozen};
		if(Frozen)
			++m_NumFrozen;
	}

	template<typename TRender>
	void ForEachVisible(int Capacity, TRender &&Render) const
	{
		// 位置够用时保持原顺序，溢出时先显示未冻结的队员。
		const bool Overflow = m_NumInTeam > Capacity;
		int Slot = 0;
		for(int Pass = 0; Pass < (Overflow ? 2 : 1); ++Pass)
		{
			for(int i = 0; i < m_NumInTeam && Slot < Capacity; ++i)
			{
				const auto &Member = m_aMembers[i];
				if(!Overflow || Member.m_Frozen == (Pass == 1))
					Render(Member.m_ClientId, Member.m_Frozen, Slot++);
			}
		}
	}

private:
	static_assert(MAX_CLIENTS - 1 <= UINT8_MAX);
	struct SMember
	{
		uint8_t m_ClientId;
		bool m_Frozen;
	};
	std::array<SMember, MAX_CLIENTS> m_aMembers{};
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
