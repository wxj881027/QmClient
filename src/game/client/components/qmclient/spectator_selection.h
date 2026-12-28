#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SPECTATOR_SELECTION_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SPECTATOR_SELECTION_H

#include <base/vmath.h>

#include <game/client/client_scene.h>

#include <algorithm>
#include <array>
#include <bitset>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

namespace QmSpectatorSelection
{
	inline bool NeedsRetarget(std::span<const bool> Selected, int CurrentId)
	{
		return CurrentId < 0 || static_cast<std::size_t>(CurrentId) >= Selected.size() || !Selected[CurrentId];
	}

	// 手选集合与参与镜头计算的集合不同。掉出视野的玩家仍能被选中，隐藏中的玩家即使
	// 取消选择也必须继续解冻计时。两类状态都按 ID 升序处理，切换目标时保留原先次序。
	class CMultiViewTargets
	{
		enum class ESource : uint8_t
		{
			TIMER,
			CHARACTER,
			SPECTATOR,
		};

		struct SCandidate
		{
			uint8_t m_Id;
			ESource m_Source;
			float m_Speed;
		};

		std::bitset<MAX_CLIENTS> m_Viewed;
		std::bitset<MAX_CLIENTS> m_Vanished;
		std::array<float, MAX_CLIENTS> m_aLastFreeze{};
		std::array<SCandidate, MAX_CLIENTS> m_aCandidates{};
		int m_Count = 0;
		uint64_t m_TeamRevision = 0;
		int m_Team = -1;
		int m_Dummy = -1;
		bool m_Ready = false;

		static float Speed(const CNetObj_Character &Cur)
		{
			return length(vec2(Cur.m_VelX / 256.0f, Cur.m_VelY / 256.0f)) * 50.0f / 32.0f;
		}

		template<typename TSnap, typename TClients>
		void Prepare(const CClientScene &Scene, const TSnap &Snap, const TClients &aClients, const CTeamsCore &Teams, int Team, int Dummy)
		{
			if(m_Ready && m_TeamRevision == Scene.TeamRevision() && m_Team == Team && m_Dummy == Dummy)
				return;
			m_Ready = Scene.HasRelations();
			m_TeamRevision = Scene.TeamRevision();
			m_Team = Team;
			m_Dummy = Dummy;
			m_Count = 0;
			const bool Selected = Any();
			for(int Id = 0; Id < MAX_CLIENTS; ++Id)
			{
				ESource Source = ESource::TIMER;
				if((!Selected || m_Viewed[Id]) && Teams.Team(Id) == Team)
				{
					// m_Spec 与本次快照是否携带 m_SpecChar 是独立条件，不能只遍历活动角色。
					if(m_Ready ? Scene.Characters().Contains(Id) : Snap.m_aCharacters[Id].m_Active)
						Source = ESource::CHARACTER;
					else if(aClients[Id].m_Spec)
						Source = ESource::SPECTATOR;
				}
				if(Source == ESource::TIMER && !m_Vanished[Id])
					continue;
				const float Velocity = Source == ESource::TIMER ? 0.0f : Speed(Snap.m_aCharacters[Id].m_Cur);
				m_aCandidates[m_Count++] = {static_cast<uint8_t>(Id), Source, Velocity};
			}
		}

	public:
		struct SFrame
		{
			vec2 m_Min{};
			vec2 m_Max{};
			float m_SumVel = 0.0f;
			int m_Count = 0;
		};

		bool Contains(int Id) const { return Id >= 0 && Id < MAX_CLIENTS && m_Viewed[Id]; }
		bool Any() const { return m_Viewed.any(); }
		bool Single() const { return m_Viewed.count() == 1; }
		int First() const
		{
			for(int Id = 0; Id < MAX_CLIENTS; ++Id)
				if(m_Viewed[Id] && !m_Vanished[Id])
					return Id;
			return SPEC_FREEVIEW;
		}

		void Set(int Id, bool Viewed)
		{
			if(Id >= 0 && Id < MAX_CLIENTS && m_Viewed[Id] != Viewed)
			{
				m_Viewed.set(Id, Viewed);
				m_Ready = false;
			}
		}

		void ClearViews()
		{
			m_Viewed.reset();
			m_Ready = false;
		}

		void Reset(int Id)
		{
			if(Id < 0 || Id >= MAX_CLIENTS)
				return;
			Set(Id, false);
			m_Vanished.reset(Id);
			m_aLastFreeze[Id] = 0.0f;
		}

		void Reset()
		{
			ClearViews();
			m_Vanished.reset();
			m_aLastFreeze.fill(0.0f);
		}

		template<typename TSnap, typename TClients, typename FRetarget>
		SFrame Update(const CClientScene &Scene, const TSnap &Snap, const TClients &aClients, const CTeamsCore &Teams, int Team, int Dummy, vec2 Previous, float Now, FRetarget &&Retarget)
		{
			Prepare(Scene, Snap, aClients, Teams, Team, Dummy);
			SFrame Frame;
			for(int i = 0; i < m_Count; ++i)
			{
				const auto &Candidate = m_aCandidates[i];
				const int Id = Candidate.m_Id;
				float &Last = m_aLastFreeze[Id];
				if(m_Vanished[Id])
				{
					if(!(Last + 6.0f <= Now && aClients[Id].m_FreezeEnd == 0))
						continue;
					m_Vanished.reset(Id);
					Last = 0.0f;
				}
				if(Candidate.m_Source == ESource::TIMER)
					continue;

				const vec2 Position = Candidate.m_Source == ESource::CHARACTER ? Scene.Position(Id) : aClients[Id].m_SpecChar;
				float Velocity = Candidate.m_Speed;
				if(aClients[Id].m_FreezeEnd != 0 && distance(Previous, Position) > 1100.0f)
				{
					if(Last == 0.0f)
						Last = Now;
					else if(Last + 3.0f <= Now)
					{
						m_Vanished.set(Id);
						if(Id == Snap.m_SpecInfo.m_SpectatorId)
						{
							const uint64_t Before = Scene.TeamRevision();
							Retarget(First());
							// 暂停的回放会在切换目标时同步跳转。当前位置已取出，速度和后续 ID 要读新快照。
							if(!m_Ready || Before != Scene.TeamRevision())
							{
								Velocity = Speed(Snap.m_aCharacters[Id].m_Cur);
								Prepare(Scene, Snap, aClients, Teams, Team, Dummy);
								i = -1;
								while(i + 1 < m_Count && m_aCandidates[i + 1].m_Id <= Id)
									++i;
							}
						}
					}
				}
				else if(Last != 0.0f)
					Last = 0.0f;

				// 本帧刚隐藏的玩家仍贡献一次位置和速度，从下一帧起才排除。
				if(Frame.m_Count == 0)
					Frame.m_Min = Frame.m_Max = Position;
				else
				{
					Frame.m_Min.x = std::min(Frame.m_Min.x, Position.x);
					Frame.m_Min.y = std::min(Frame.m_Min.y, Position.y);
					Frame.m_Max.x = std::max(Frame.m_Max.x, Position.x);
					Frame.m_Max.y = std::max(Frame.m_Max.y, Position.y);
				}
				Frame.m_SumVel += Velocity;
				++Frame.m_Count;
			}
			return Frame;
		}
	};

	class CClosest
	{
		vec2 m_Origin;
		double m_DistanceSquared = 0.0;
		int m_SelectedId = -1;

	public:
		explicit CClosest(vec2 Origin) :
			m_Origin(Origin) {}
		int SelectedId() const { return m_SelectedId; }

		void Consider(int ClientId, vec2 Position)
		{
			// 坐标先拓宽再相减；比较距离平方，避免float距离转int及大坐标平方溢出。
			const double X = static_cast<double>(Position.x) - m_Origin.x;
			const double Y = static_cast<double>(Position.y) - m_Origin.y;
			const double DistanceSquared = X * X + Y * Y;
			if(ClientId < 0 || !std::isfinite(DistanceSquared))
				return;
			if(m_SelectedId < 0 || DistanceSquared < m_DistanceSquared)
			{
				m_SelectedId = ClientId;
				m_DistanceSquared = DistanceSquared;
			}
		}
	};
}

#endif
