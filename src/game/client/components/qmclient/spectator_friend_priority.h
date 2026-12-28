#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SPECTATOR_FRIEND_PRIORITY_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SPECTATOR_FRIEND_PRIORITY_H

#include "scoreboard_score_format.h"

#include <game/client/client_scene.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>

namespace qm_spectator_friends
{
	// 好友优先的显示顺序：好友保持原有相对顺序排在最前，其余玩家保持原有相对顺序紧随其后。
	// 这是一个稳定分区，不排序、不改动任何组内相对顺序；pOrder 写出的是原数组下标。
	// 返回好友数量，也就是好友分组在显示序列里的长度（好友分组必然是显示序列的前缀）。
	// 只做两次线性扫描，下标全部由调用方提供，无分配、无加锁，可在渲染路径上逐帧调用。
	inline int BuildFriendFirstOrder(const bool *pIsFriend, int Count, int *pOrder, bool Enabled = true)
	{
		if(Count <= 0)
			return 0;
		if(!Enabled)
		{
			for(int Index = 0; Index < Count; ++Index)
				pOrder[Index] = Index;
			return 0;
		}

		int Friends = 0;
		for(int Index = 0; Index < Count; ++Index)
		{
			if(pIsFriend[Index])
				pOrder[Friends++] = Index;
		}

		int Write = Friends;
		for(int Index = 0; Index < Count; ++Index)
		{
			if(!pIsFriend[Index])
				pOrder[Write++] = Index;
		}

		return Friends;
	}

	struct SDisplayPlayer
	{
		int m_Id;
		int m_DDTeam;
		bool m_Friend;
		bool m_HasTeam;
		bool m_IsGhost;
	};

	// 以服务器 ID 而非排序后的行号索引。好友重排不会换错标签，影子成员不借用此表。
	class CSelectorLabels
	{
	public:
		struct SPlayer
		{
			scoreboard_score::CPlayerLabel<true> m_Label;
			int m_HighestId = -1;
			char m_aId[16]{};

			const char *Id(int HighestId, const auto &Format)
			{
				if(!m_aId[0] || m_HighestId != HighestId)
				{
					Format(m_aId);
					m_HighestId = HighestId;
				}
				return m_aId;
			}
		};

		SPlayer &Player(const auto &Game, int Id, scoreboard_score::SLabelScope Scope)
		{
			SPlayer &Row = m_aPlayers[Id];
			Row.m_Label.Prepare(Game, Id, Scope);
			return Row;
		}

		const char *Team(int Id, uint64_t LanguageRevision, const auto &Format)
		{
			const bool Valid = Id >= 0 && Id < NUM_DDRACE_TEAMS;
			auto &Label = m_aTeams[Valid ? Id : NUM_DDRACE_TEAMS];
			if(!Valid || !Label.m_aText[0] || Label.m_LanguageRevision != LanguageRevision)
			{
				Format(Label.m_aText);
				Label.m_LanguageRevision = LanguageRevision;
			}
			return Label.m_aText;
		}

	private:
		struct STeam
		{
			uint64_t m_LanguageRevision = 0;
			char m_aText[32]{};
		};
		std::array<SPlayer, MAX_CLIENTS> m_aPlayers;
		std::array<STeam, NUM_DDRACE_TEAMS + 1> m_aTeams;
	};

	// 只保存按服务器队伍与名称排序后的值。分身、好友或队伍消息都能在两次快照之间改变列表。
	// 影子成员没有相同的生命周期，仍在绘制时读取，不参加服务器好友分组。
	class CServerRows
	{
		struct SScope
		{
			uint64_t m_TeamRevision;
			uint64_t m_VisibilityRevision;
			int m_Dummy;
			bool m_FriendsFirst;
			bool operator==(const SScope &) const = default;
		};

		std::optional<SScope> m_Scope;
		std::array<SDisplayPlayer, MAX_CLIENTS> m_aRows{};
		int m_Count = 0;
		int m_FriendCount = 0;

	public:
		void Reset()
		{
			m_Scope.reset();
			m_Count = m_FriendCount = 0;
		}
		int Count() const { return m_Count; }
		int FriendCount() const { return m_FriendCount; }
		const SDisplayPlayer &operator[](int Index) const { return m_aRows[Index]; }

		template<typename TClients>
		void Update(const CClientScene &Scene, uint64_t VisibilityRevision, int Dummy, bool FriendsFirst,
			const CNetObj_PlayerInfo *const (&apByTeamName)[MAX_CLIENTS], const CTeamsCore &Teams, const TClients &aClients)
		{
			const SScope Scope{Scene.TeamRevision(), VisibilityRevision, Dummy, FriendsFirst};
			if(Scene.HasRelations() && m_Scope == Scope)
				return;
			Reset();
			int aIds[MAX_CLIENTS];
			bool aIsFriend[MAX_CLIENTS];
			int aOrder[MAX_CLIENTS];
			for(const auto *pInfo : apByTeamName)
			{
				if(!pInfo || pInfo->m_Team == TEAM_SPECTATORS)
					continue;
				const int Id = pInfo->m_ClientId;
				aIds[m_Count] = Id;
				aIsFriend[m_Count++] = aClients[Id].m_Friend;
			}
			m_FriendCount = BuildFriendFirstOrder(aIsFriend, m_Count, aOrder, FriendsFirst);
			for(int Row = 0; Row < m_Count; ++Row)
			{
				const int Source = aOrder[Row];
				const int Id = aIds[Source];
				m_aRows[Row] = {Id, Teams.Team(Id), aIsFriend[Source], true, false};
			}
			if(Scene.HasRelations())
				m_Scope = Scope;
		}
	};

	// 分组标题占用所在列的高度，面板和底栏按最高的一列排布。
	inline float MaxColumnHeight(int PlayerCount, int FriendCount, int PlayersPerColumn, float RowHeight, float TitleHeight)
	{
		if(PlayerCount <= 0 || PlayersPerColumn <= 0)
			return 0.0f;

		float Height = 0.0f;
		for(int First = 0; First < PlayerCount; First += PlayersPerColumn)
		{
			const int Count = std::min(PlayersPerColumn, PlayerCount - First);
			int Titles = FriendCount > 0 && First == 0 ? 1 : 0;
			if(FriendCount > 0 && FriendCount < PlayerCount && FriendCount >= First && FriendCount < First + Count)
				++Titles;
			Height = std::max(Height, Count * RowHeight + Titles * TitleHeight);
		}
		return Height;
	}
}

#endif
