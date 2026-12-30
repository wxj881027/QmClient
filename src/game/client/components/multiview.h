#ifndef GAME_CLIENT_COMPONENTS_MULTIVIEW_H
#define GAME_CLIENT_COMPONENTS_MULTIVIEW_H

#include <base/vmath.h>

#include <engine/shared/protocol.h>

#include <generated/protocol.h>

#include <game/client/component.h>
#include <game/client/components/qmclient/spectator_selection.h>

#include <optional>

namespace QmSpectatorSelection
{
	// 查找最近玩家的原点始终取当前目标的快照位置。自由视角和失效目标使用相机中心。
	template<typename TSnap>
	vec2 SpectatorOrigin(const TSnap &Snap, vec2 Center)
	{
		const int Id = Snap.m_SpecInfo.m_SpectatorId;
		if(Id < 0 || Id >= MAX_CLIENTS || !Snap.m_aCharacters[Id].m_Active)
			return Center;
		const auto &Cur = Snap.m_aCharacters[Id].m_Cur;
		return vec2(Cur.m_X, Cur.m_Y);
	}

	struct SInitialView
	{
		int m_Team;
		int m_Target = SPEC_FREEVIEW;
		bool m_OnlyOnePlayer = false;
	};

	// 选择集合与主跟随目标共用一次按 ID 升序的遍历。显式队伍保留尚未出现的成员，
	// 自动选队还需检查没有玩家信息和旁观实体标记的 m_Spec，不能只遍历活动角色。
	template<typename TSnap, typename TClients>
	SInitialView SelectInitialView(CMultiViewTargets &Targets, const CClientScene &Scene, const TSnap &Snap,
		const TClients &aClients, const CTeamsCore &Teams, int Team, vec2 Center, vec2 HalfExtent)
	{
		Targets.Reset();
		const vec2 Origin = SpectatorOrigin(Snap, Center);
		const vec2 Min = Center - HalfExtent;
		const vec2 Max = Center + HalfExtent;
		SInitialView View{Team > 0 ? Team : -1};
		float ClosestDistance = 0.0f;
		int Count = 0;
		for(int Id = 0; Id < MAX_CLIENTS; ++Id)
		{
			const auto &Character = Snap.m_aCharacters[Id];
			if(Team <= 0)
			{
				if(!Character.m_Active && !aClients[Id].m_Spec)
					continue;
				const vec2 Pos = Character.m_Active ? vec2(Character.m_Cur.m_X, Character.m_Cur.m_Y) : Scene.SpectatorPosition(Id);
				if(Pos.x <= Min.x || Pos.x >= Max.x || Pos.y <= Min.y || Pos.y >= Max.y)
					continue;
			}

			const int PlayerTeam = Teams.Team(Id);
			if(Team > 0 && PlayerTeam != Team)
				continue;
			if(Team <= 0)
			{
				if(View.m_Team == -1)
					View.m_Team = PlayerTeam;
				else if(View.m_Team != 0 && PlayerTeam != View.m_Team)
				{
					// 中途发现不同队伍时，先前收集的主目标也随手选集合一起撤销。
					Targets.ClearViews();
					View.m_Target = SPEC_FREEVIEW;
					View.m_Team = 0;
				}
				++Count;
			}

			Targets.Set(Id, true);
			const auto *pInfo = Snap.m_apPlayerInfos[Id];
			if(PlayerTeam != View.m_Team || !pInfo || pInfo->m_Team == TEAM_SPECTATORS ||
				(Scene.HasRelations() && !Scene.Players().Contains(Id)) || (!Character.m_Active && !aClients[Id].m_Spec))
				continue;

			// 入画判定沿用快照，距离比较沿用场景位置和原浮点精度。等距时保留较小的 ID。
			const vec2 Position = Character.m_Active ? Scene.Position(Id) : Scene.SpectatorPosition(Id);
			const float Distance = distance(Origin, Position);
			if(View.m_Target == SPEC_FREEVIEW || Distance < ClosestDistance)
			{
				View.m_Target = Id;
				ClosestDistance = Distance;
			}
		}
		if(View.m_Team == -1)
			View.m_Team = 0;
		View.m_OnlyOnePlayer = Count == 1;
		return View;
	}
} // namespace QmSpectatorSelection

class CMultiView : public CComponent
{
public:
	CMultiView();
	int Sizeof() const override { return sizeof(*this); }

	void OnReset() override;
	void OnMessage(int MsgType, void *pRawMsg) override;

	void UpdateActivation();
	void UpdateView();
	void CheckReset();

	bool IsActivated() const { return m_Activated; }
	void SetActivated(bool Activated) { m_Activated = Activated; }
	bool ShowHud() const { return m_ShowHud; }
	int Team() const { return m_Team; }

	bool IsViewed(int ClientId) const { return m_Targets.Contains(ClientId); }
	void ViewPlayer(int ClientId) { m_Targets.Set(ClientId, true); }
	void ToggleView(int ClientId) { m_Targets.Set(ClientId, !IsViewed(ClientId)); }
	void ClearViews() { m_Targets.ClearViews(); }

	float PersonalZoom() const { return m_PersonalZoom; }
	void AddPersonalZoom(float Amount) { m_PersonalZoom += Amount; }
	void SetPersonalZoom(float Zoom) { m_PersonalZoom = Zoom; }

	// Full reset, restoring the camera zoom as well.
	void Reset();
	// may return SPEC_FREEVIEW
	int FindFirstViewed() const { return m_Targets.First(); }
	void ClearView(int ClientId) { m_Targets.Reset(ClientId); }

private:
	void OnKillMessage(const CNetMsg_Sv_KillMsg *pKillMessage);
	bool Init(int Team);
	float DefaultZoom();
	float CalculateMultiplier(vec2 TargetPos);
	float CalculateZoom(vec2 MinPos, vec2 MaxPos, float Vel);

	int m_Team;
	float m_PersonalZoom;
	std::optional<int> m_DefaultZoomStep;
	float m_DefaultZoom = 0.0f;
	bool m_ShowHud;
	bool m_Activated;

	QmSpectatorSelection::CMultiViewTargets m_Targets;

	// runtime state while multi-view is active
	bool m_OnlyOnePlayer;
	bool m_IsInit;
	bool m_Teleported;
	vec2 m_OldPos;
	float m_OldPersonalZoom;
	double m_SecondChance;
	float m_OldCameraDistance;
};

#endif
