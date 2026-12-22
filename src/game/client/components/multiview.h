#ifndef GAME_CLIENT_COMPONENTS_MULTIVIEW_H
#define GAME_CLIENT_COMPONENTS_MULTIVIEW_H

#include <base/vmath.h>

#include <engine/shared/protocol.h>

#include <generated/protocol.h>

#include <game/client/component.h>

#include <bitset>

class CMultiView : public CComponent
{
public:
	CMultiView();
	int Sizeof() const override { return sizeof(*this); }

	void OnReset() override;
	void OnMessage(int MsgType, void *pRawMsg) override;

	// 回放重载时只保留选中的成员和构图，不带入旧帧的冻结计时与平滑状态。
	struct SDemoSelection
	{
		std::bitset<MAX_CLIENTS> m_Members;
		int m_Team = 0;
		float m_Zoom = 0.0f;
		bool m_Active = false;
	};
	SDemoSelection DemoSelection() const;
	void RestoreDemoSelection(const SDemoSelection &Selection, vec2 Center);

	void UpdateActivation();
	void UpdateView();
	void CheckReset();

	bool IsActivated() const { return m_Activated; }
	void SetActivated(bool Activated) { m_Activated = Activated; }
	bool ShowHud() const { return m_ShowHud; }
	int Team() const { return m_Team; }

	bool IsViewed(int ClientId) const { return ClientId >= 0 && ClientId < MAX_CLIENTS && m_aViewedClients[ClientId].m_IsViewed; }
	void ViewPlayer(int ClientId);
	void ToggleView(int ClientId);
	void ClearViews();

	float PersonalZoom() const { return m_PersonalZoom; }
	void AddPersonalZoom(float Amount) { m_PersonalZoom += Amount; }
	void SetPersonalZoom(float Zoom) { m_PersonalZoom = Zoom; }

	// Full reset, restoring the camera zoom as well.
	void Reset();
	// may return SPEC_FREEVIEW
	int FindFirstViewed() const;
	void ClearView(int ClientId);

private:
	void OnKillMessage(const CNetMsg_Sv_KillMsg *pKillMessage);
	bool IsAnyViewed() const;
	bool Init(int Team);
	void ClearAll();
	float CalculateMultiplier(vec2 TargetPos);
	float CalculateZoom(vec2 MinPos, vec2 MaxPos, float Vel);

	int m_Team;
	float m_PersonalZoom;
	bool m_ShowHud;
	bool m_Activated;

	class CViewedClient
	{
	public:
		CViewedClient() = default;
		void Reset();
		bool m_IsViewed = false;
		bool m_Vanish = false;
		float m_LastFreeze = 0.0f;
	};
	CViewedClient m_aViewedClients[MAX_CLIENTS];

	// runtime state while multi-view is active
	bool m_OnlyOnePlayer;
	bool m_IsInit;
	bool m_Teleported;
	vec2 m_OldPos;
	float m_OldPersonalZoom;
	float m_SecondChance;
	float m_OldCameraDistance;
};

#endif
