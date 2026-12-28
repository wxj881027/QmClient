#ifndef GAME_CLIENT_PLAYER_DIRECTORY_H
#define GAME_CLIENT_PLAYER_DIRECTORY_H

#include "components/qmclient/player_points_state.h"
#include "components/qmclient/scoreboard_score_format.h"

#include <base/str.h>

#include <engine/friends.h>

#include <algorithm>
#include <array>
#include <cstdint>

// 只缓存决定关系和排序的值。快照即使来自同一 tick，也必须重新绑定所有网络对象指针。
class CPlayerDirectory
{
	struct SIdentity
	{
		char m_aName[MAX_NAME_LENGTH]{};
		char m_aClan[MAX_CLAN_LENGTH]{};
		bool m_Present = false;
		bool m_Friend = false;
		bool m_Foe = false;
	};

	struct SStanding
	{
		scoreboard_score::SValue m_Score{};
		int m_Points = 0;
		bool m_HasPoints = false;

		bool operator==(const SStanding &Other) const
		{
			return m_Score.m_Kind == Other.m_Score.m_Kind && m_Score.m_Value == Other.m_Score.m_Value &&
			       m_Points == Other.m_Points && m_HasPoints == Other.m_HasPoints;
		}
	};

	std::array<SIdentity, MAX_CLIENTS> m_aIdentity{};
	std::array<SStanding, MAX_CLIENTS> m_aStandings{};
	std::array<int, MAX_CLIENTS> m_aByName{};
	std::array<int, MAX_CLIENTS> m_aByScore{};
	std::array<int, MAX_CLIENTS> m_aNameRank{};
	int m_Count = 0;
	uint64_t m_FriendsRevision = 0;
	uint64_t m_FoesRevision = 0;
	uint64_t m_IdentityRevision = 0;
	uint64_t m_RelationRevision = 0;
	bool m_IgnoreClan = false;
	bool m_ScoreDirty = false;

public:
	uint64_t IdentityRevision() const { return m_IdentityRevision; }
	uint64_t RelationRevision() const { return m_RelationRevision; }
	void InvalidateRelations() { ++m_RelationRevision; }

	template<typename TSnap, typename TClients>
	void PublishIdentities(const TSnap &Snap, TClients &aClients, const IFriends &Friends, const IFriends &Foes, bool IgnoreClan)
	{
		const bool RefreshFriends = Friends.Revision() != m_FriendsRevision || IgnoreClan != m_IgnoreClan;
		const bool RefreshFoes = Foes.Revision() != m_FoesRevision || IgnoreClan != m_IgnoreClan;
		bool NamesChanged = false;
		bool ClansChanged = false;
		for(int Id = 0; Id < MAX_CLIENTS; ++Id)
		{
			auto &Client = aClients[Id];
			auto &Row = m_aIdentity[Id];
			if(!Snap.m_apPlayerInfos[Id])
			{
				NamesChanged |= Row.m_Present;
				Row.m_Present = false;
				Client.m_Friend = Client.m_Foe = false;
				continue;
			}

			const bool NameChanged = !Row.m_Present || str_comp(Row.m_aName, Client.m_aName) != 0;
			const bool ClanChanged = !Row.m_Present || str_comp(Row.m_aClan, Client.m_aClan) != 0;
			NamesChanged |= NameChanged;
			ClansChanged |= ClanChanged;
			if(NameChanged)
				str_copy(Row.m_aName, Client.m_aName);
			if(ClanChanged)
				str_copy(Row.m_aClan, Client.m_aClan);
			Row.m_Present = true;
			if(NameChanged || ClanChanged || RefreshFriends)
				Row.m_Friend = Friends.IsFriend(Client.m_aName, Client.m_aClan, true);
			if(NameChanged || ClanChanged || RefreshFoes)
				Row.m_Foe = Foes.IsFriend(Client.m_aName, Client.m_aClan, true);
			const bool Friend = Id != Snap.m_LocalClientId && Row.m_Friend;
			if(Client.m_Friend != Friend)
				InvalidateRelations();
			Client.m_Friend = Friend;
			Client.m_Foe = Id != Snap.m_LocalClientId && Row.m_Foe;
		}

		m_FriendsRevision = Friends.Revision();
		m_FoesRevision = Foes.Revision();
		m_IgnoreClan = IgnoreClan;
		if(NamesChanged || ClansChanged)
			++m_IdentityRevision;
		if(!NamesChanged)
			return;

		m_Count = 0;
		for(int Id = 0; Id < MAX_CLIENTS; ++Id)
			if(m_aIdentity[Id].m_Present)
				m_aByName[m_Count++] = Id;
		std::sort(m_aByName.begin(), m_aByName.begin() + m_Count, [&](int A, int B) {
			const int Result = str_comp_nocase(m_aIdentity[A].m_aName, m_aIdentity[B].m_aName);
			return Result != 0 ? Result < 0 : A < B;
		});
		for(int i = 0; i < m_Count; ++i)
			m_aNameRank[m_aByName[i]] = i;
		m_ScoreDirty = true;
	}

	template<typename TSnap>
	void BindNames(TSnap &Snap) const
	{
		for(int i = 0; i < m_Count; ++i)
			Snap.m_apInfoByName[i] = Snap.m_apPlayerInfos[m_aByName[i]];
	}

	template<typename TSnap, typename TGetPoints>
	void BindScores(TSnap &Snap, bool UsePoints, TGetPoints &&GetPoints)
	{
		for(int i = 0; i < m_Count; ++i)
		{
			const int Id = m_aByName[i];
			SStanding Value{Snap.m_aPlayerScores[Id]};
			if(UsePoints)
			{
				const auto Points = GetPoints(Id);
				Value.m_HasPoints = Points.m_Status == EPointsStatus::READY;
				if(Value.m_HasPoints)
					Value.m_Points = Points.m_Points;
			}
			if(!(m_aStandings[Id] == Value))
			{
				m_aStandings[Id] = Value;
				m_ScoreDirty = true;
			}
		}
		if(m_ScoreDirty)
		{
			std::copy_n(m_aByName.begin(), m_Count, m_aByScore.begin());
			std::sort(m_aByScore.begin(), m_aByScore.begin() + m_Count, [&](int A, int B) {
				const auto &Left = m_aStandings[A];
				const auto &Right = m_aStandings[B];
				if(Left.m_HasPoints != Right.m_HasPoints)
					return Left.m_HasPoints;
				if(Left.m_Points != Right.m_Points)
					return Left.m_Points > Right.m_Points;
				if(Left.m_Score.Precedes(Right.m_Score))
					return true;
				if(Right.m_Score.Precedes(Left.m_Score))
					return false;
				return m_aNameRank[A] < m_aNameRank[B];
			});
			m_ScoreDirty = false;
		}
		for(int i = 0; i < m_Count; ++i)
			Snap.m_apInfoByScore[i] = Snap.m_apPlayerInfos[m_aByScore[i]];
	}
};

#endif
