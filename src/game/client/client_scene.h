#ifndef GAME_CLIENT_CLIENT_SCENE_H
#define GAME_CLIENT_CLIENT_SCENE_H

#include "ordered_spatial_index.h"

#include <engine/shared/protocol.h>

#include <game/teamscore.h>

#include <array>
#include <bitset>
#include <cstdint>

// 按客户端 ID 升序发布。只存编号，不把快照指针、皮肤或预测对象带到下一次发布。
class CClientScene
{
public:
	class CIds
	{
		static_assert(MAX_CLIENTS <= 256);
		std::array<uint8_t, MAX_CLIENTS> m_aIds{};
		std::bitset<MAX_CLIENTS> m_Members;
		int m_Count = 0;

	public:
		const uint8_t *begin() const { return m_aIds.data(); }
		const uint8_t *end() const { return begin() + m_Count; }
		bool Empty() const { return m_Count == 0; }
		const auto &Members() const { return m_Members; }
		int Size() const { return m_Count; }
		bool Contains(int Id) const { return Id >= 0 && Id < MAX_CLIENTS && m_Members[Id]; }

		void Clear()
		{
			m_Count = 0;
			m_Members.reset();
		}

		void Add(int Id)
		{
			m_aIds[m_Count++] = static_cast<uint8_t>(Id);
			m_Members.set(Id);
		}
	};

	// 服务器快照、回放跳转和分身换视角都重新发布，不能只比较游戏 tick。
	void Invalidate()
	{
		++m_Revision;
		++m_TeamRevision;
		m_HasRelations = false;
		m_Players.Clear();
		m_Active.Clear();
		m_Characters.Clear();
		m_Frozen.Clear();
		m_Spectators.Clear();
		m_Interpolated.Clear();
		BeginFrame();
	}

	template<typename TSnap, typename TClients>
	void Publish(const TSnap &Snap, const TClients &aClients, const CTeamsCore &Teams)
	{
		if(m_HasRelations)
			Invalidate();
		++m_TeamRevision;
		const int Reference = TeamReference(Snap);
		for(int Id = 0; Id < MAX_CLIENTS; ++Id)
		{
			m_OtherTeams[Id] = OtherTeam(Reference, Id, Teams, [&](int Player) { return aClients[Player].m_Solo; });
			if(aClients[Id].m_Active)
				m_Active.Add(Id);
			if(Snap.m_apPlayerInfos[Id])
				m_Players.Add(Id);
			if(aClients[Id].m_SpecCharPresent)
				m_Spectators.Add(Id);
			if(Snap.m_aCharacters[Id].m_Active)
			{
				m_Characters.Add(Id);
				const auto &Character = Snap.m_aCharacters[Id];
				if((Character.m_HasExtendedData || Character.m_HasExtendedDisplayInfo) && Character.m_ExtendedData.m_FreezeEnd != 0)
					m_Frozen.Add(Id);
				if(Snap.m_apPlayerInfos[Id] && Snap.m_apPrevPlayerInfos[Id])
					m_Interpolated.Add(Id);
			}
		}
		m_HasRelations = true;
	}

	template<typename TSnap>
	static int TeamReference(const TSnap &Snap)
	{
		if(Snap.m_LocalClientId < 0)
			return -1;
		return Snap.m_SpecInfo.m_Active ? Snap.m_SpecInfo.m_SpectatorId : Snap.m_LocalClientId;
	}

	template<typename FSolo>
	static bool OtherTeam(int Reference, int Id, const CTeamsCore &Teams, FSolo &&Solo)
	{
		if(Reference < 0 || Reference >= MAX_CLIENTS || Id < 0 || Id >= MAX_CLIENTS || Id == Reference)
			return false;
		// 跟随视角采用目标的 solo 状态，solo 优先于超级队伍。
		return Solo(Reference) || Solo(Id) || !Teams.SameTeam(Reference, Id);
	}

	// 队伍消息可以在两次快照之间到达，不能等下一帧快照才改变透明度。
	template<typename TSnap, typename TClients>
	void RefreshTeams(const TSnap &Snap, const TClients &aClients, const CTeamsCore &Teams)
	{
		if(!m_HasRelations)
			return;
		++m_TeamRevision;
		const int Reference = TeamReference(Snap);
		for(int Id = 0; Id < MAX_CLIENTS; ++Id)
			m_OtherTeams[Id] = OtherTeam(Reference, Id, Teams, [&](int Player) { return aClients[Player].m_Solo; });
	}

	bool HasRelations() const { return m_HasRelations; }
	bool OtherTeam(int Id) const { return Id >= 0 && Id < MAX_CLIENTS && m_OtherTeams[Id]; }

	// 渲染视角可以比服务器多出练习角色。预测死亡状态也可能在两个快照之间变化。
	void BeginFrame()
	{
		++m_Frame;
		m_IndexReady = false;
		m_Live.Clear();
		m_Bodies.Clear();
		m_Hooks.Clear();
	}

	void PublishPosition(int Id, bool PredictedDead, bool Practice, bool HookActive)
	{
		const bool Live = m_Interpolated.Contains(Id) && !PredictedDead;
		if(Live)
			m_Live.Add(Id);
		if(Live || Practice)
		{
			m_Bodies.Add(Id);
			if(HookActive)
				m_Hooks.Add(Id);
		}
	}

	// 只在有空间查询的视角按需建表。背景粒子推力和武器轨迹共享同一次构建。
	template<typename TClients, typename F>
	void VisitNearby(const TClients &aClients, vec2 From, vec2 To, float Radius, F &&Accept) const
	{
		if(m_Active.Size() >= 16)
		{
			if(!m_IndexReady)
			{
				m_Index.Reset();
				for(const int Id : m_Active)
					m_Index.Insert(Id, aClients[Id].m_RenderPos);
				m_IndexReady = true;
			}
			if(m_Index.Visit(From, To, Radius, 0, Accept))
				return;
		}
		for(const int Id : m_Active)
			Accept(Id);
	}

	// 一帧可以有多个镜头。只有角色位置重新发布才会使本帧的共享数据失效。
	uint64_t Frame() const { return m_Frame; }
	const CIds &Hooks() const { return m_Hooks; }
	uint64_t Revision() const { return m_Revision; }
	uint64_t TeamRevision() const { return m_TeamRevision; }
	const CIds &Active() const { return m_Active; }
	const CIds &Players() const { return m_Players; }
	// 练习分支独立冻结，服务器即使没有该角色也要保留查询。
	const CIds &FreezeCandidates(bool Practice) const { return Practice ? PositionCandidates(true) : m_Frozen; }
	const CIds &Characters() const { return m_Characters; }
	const CIds &SpectatorCharacters() const { return m_Spectators; }
	const CIds &LivePlayers() const { return m_Live; }
	const CIds &Bodies() const { return m_Bodies; }

	// 练习世界可能持有已离开服务器视野的角色，沿用完整且有序的槽位作为输入。
	const CIds &PositionCandidates(bool Practice) const
	{
		if(!Practice)
			return m_Characters;
		static const CIds s_All = [] {
			CIds Result;
			for(int Id = 0; Id < MAX_CLIENTS; ++Id)
				Result.Add(Id);
			return Result;
		}();
		return s_All;
	}

private:
	bool m_HasRelations = false;
	std::bitset<MAX_CLIENTS> m_OtherTeams;
	uint64_t m_Frame = 0;
	uint64_t m_Revision = 0;
	uint64_t m_TeamRevision = 0;
	mutable COrderedSpatialIndex<MAX_CLIENTS, 256> m_Index;
	mutable bool m_IndexReady = false;
	CIds m_Active;
	CIds m_Players;
	CIds m_Characters;
	CIds m_Frozen;
	CIds m_Spectators;
	CIds m_Interpolated;
	CIds m_Live;
	CIds m_Bodies;
	CIds m_Hooks;
};

#endif
