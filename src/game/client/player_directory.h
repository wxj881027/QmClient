#ifndef GAME_CLIENT_PLAYER_DIRECTORY_H
#define GAME_CLIENT_PLAYER_DIRECTORY_H

#include "components/qmclient/player_points_state.h"
#include "components/qmclient/scoreboard_client_marker.h"
#include "components/qmclient/scoreboard_score_format.h"

#include <base/str.h>

#include <engine/friends.h>

#include <generated/protocol.h>

#include <game/client_id_set.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <type_traits>

// 缓存资料、关系和排序所需的值。快照即使来自同一 tick，也必须重新绑定所有网络对象指针。
class CPlayerDirectory
{
public:
	struct SProfileContext
	{
		int m_SixupConnection; // 0.6 没有部件数据，使用 -1。
		bool m_AllowSpecial;
		bool m_ReadMarkers;
		bool operator==(const SProfileContext &) const = default;
	};

	struct SProfileFlags
	{
		scoreboard_client_marker::EMarker m_Marker = scoreboard_client_marker::EMarker::NONE;
		bool m_NameValid = false;
		bool m_PublicSignal = false;
		bool m_AnnouncesQm = false;
	};

private:
	struct SProfile
	{
		CNetObj_ClientInfo m_Source{};
		SProfileContext m_Context{};
		SProfileFlags m_Flags;
		bool m_Decoded = false;
		bool m_IdentityApplied = false;
	};

	struct SIdentity
	{
		char m_aName[MAX_NAME_LENGTH]{};
		char m_aClan[MAX_CLAN_LENGTH]{};
		bool m_Playing = false;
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

	CClientIdSet m_Present;
	std::array<SProfile, MAX_CLIENTS> m_aProfiles{};
	std::array<SIdentity, MAX_CLIENTS> m_aIdentity{};
	std::array<SStanding, MAX_CLIENTS> m_aStandings{};
	std::array<int, MAX_CLIENTS> m_aByName{};
	std::array<int, MAX_CLIENTS> m_aByScore{};
	std::array<int, MAX_CLIENTS> m_aNameRank{};
	int m_Count = 0;
	uint64_t m_FriendsRevision = 0;
	uint64_t m_FoesRevision = 0;
	uint64_t m_IdentityRevision = 0;
	uint64_t m_AppearanceRevision = 0;
	uint64_t m_RelationRevision = 0;
	bool m_IgnoreClan = false;
	bool m_ScoreDirty = false;

public:
	uint64_t AppearanceRevision() const { return m_AppearanceRevision; }

	// 0.7 换装消息可以在两个快照间抵达。清空槽位时也必须撤销对客户端资料的复用。
	void InvalidateProfile(int Id)
	{
		m_aProfiles[Id].m_Decoded = false;
		++m_AppearanceRevision;
	}

	template<typename FDecode>
	const SProfileFlags &PublishProfile(int Id, const CNetObj_ClientInfo &Source, SProfileContext Context, FDecode &&Decode)
	{
		// 由生成协议提供的定长整数记录，不保留快照指针，也不依赖可能碰撞的哈希。
		static_assert(std::has_unique_object_representations_v<CNetObj_ClientInfo>);
		auto &Row = m_aProfiles[Id];
		if(Row.m_Decoded && Row.m_Context == Context && std::memcmp(&Row.m_Source, &Source, sizeof(Source)) == 0)
			return Row.m_Flags;

		Row.m_Decoded = false;
		Row.m_IdentityApplied = false;
		Row.m_Flags = Decode();
		Row.m_Source = Source;
		Row.m_Context = Context;
		Row.m_Decoded = true;
		++m_AppearanceRevision;
		return Row.m_Flags;
	}

	uint64_t IdentityRevision() const { return m_IdentityRevision; }
	uint64_t RelationRevision() const { return m_RelationRevision; }
	void InvalidateRelations() { ++m_RelationRevision; }

	template<typename TSnap, typename TClients>
	CClientIdSet PublishIdentities(const TSnap &Snap, const CClientIdSet &Present, TClients &aClients, const IFriends &Friends, const IFriends &Foes, bool IgnoreClan)
	{
		const bool RefreshFriends = Friends.Revision() != m_FriendsRevision || IgnoreClan != m_IgnoreClan;
		const bool RefreshFoes = Foes.Revision() != m_FoesRevision || IgnoreClan != m_IgnoreClan;
		// 成员在读取有效 PLAYERINFO 时登记。分身切换或快照指针失效时仍保留上次成功发布的名单。
		const auto Departed = m_Present.Without(Present);
		Departed.VisitSnapshot([&](int Id) {
			auto &Row = m_aIdentity[Id];
			if(Row.m_Playing)
				++m_AppearanceRevision;
			Row.m_Playing = false;
			aClients[Id].m_Friend = aClients[Id].m_Foe = false;
		});
		bool NamesChanged = m_Present != Present;
		bool ClansChanged = false;
		Present.VisitSnapshot([&](int Id) {
			auto &Client = aClients[Id];
			auto &Row = m_aIdentity[Id];
			const bool Playing = Client.m_Active && Snap.m_apPlayerInfos[Id]->m_Team != TEAM_SPECTATORS;
			if(Playing != Row.m_Playing)
			{
				Row.m_Playing = Playing;
				++m_AppearanceRevision;
			}
			// 只有解码成功且发布过的资料才可省掉字符串比较。缺少 CLIENTINFO 时仍读当前槽。
			auto &Profile = m_aProfiles[Id];
			const bool New = !m_Present.contains(Id);
			const bool Check = !Profile.m_Decoded || !Profile.m_IdentityApplied;
			const bool NameChanged = New || (Check && str_comp(Row.m_aName, Client.m_aName) != 0);
			const bool ClanChanged = New || (Check && str_comp(Row.m_aClan, Client.m_aClan) != 0);
			Profile.m_IdentityApplied = Profile.m_Decoded;
			NamesChanged |= NameChanged;
			ClansChanged |= ClanChanged;
			if(NameChanged)
				str_copy(Row.m_aName, Client.m_aName);
			if(ClanChanged)
				str_copy(Row.m_aClan, Client.m_aClan);
			if(NameChanged || ClanChanged || RefreshFriends)
				Row.m_Friend = Friends.IsFriend(Client.m_aName, Client.m_aClan, true);
			if(NameChanged || ClanChanged || RefreshFoes)
				Row.m_Foe = Foes.IsFriend(Client.m_aName, Client.m_aClan, true);
			const bool Friend = Id != Snap.m_LocalClientId && Row.m_Friend;
			if(Client.m_Friend != Friend)
				InvalidateRelations();
			Client.m_Friend = Friend;
			Client.m_Foe = Id != Snap.m_LocalClientId && Row.m_Foe;
		});
		m_Present = Present;

		m_FriendsRevision = Friends.Revision();
		m_FoesRevision = Foes.Revision();
		m_IgnoreClan = IgnoreClan;
		if(NamesChanged || ClansChanged)
			++m_IdentityRevision;
		if(!NamesChanged)
			return Departed;

		m_Count = 0;
		Present.VisitSnapshot([&](int Id) { m_aByName[m_Count++] = Id; });
		std::sort(m_aByName.begin(), m_aByName.begin() + m_Count, [&](int A, int B) {
			const int Result = str_comp_nocase(m_aIdentity[A].m_aName, m_aIdentity[B].m_aName);
			return Result != 0 ? Result < 0 : A < B;
		});
		for(int i = 0; i < m_Count; ++i)
			m_aNameRank[m_aByName[i]] = i;
		m_ScoreDirty = true;
		return Departed;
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
