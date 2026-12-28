#ifndef GAME_CLIENT_COMPONENTS_MULTIVIEW_H
#define GAME_CLIENT_COMPONENTS_MULTIVIEW_H

#include <base/vmath.h>

#include <engine/shared/protocol.h>

#include <generated/protocol.h>

#include <game/client/component.h>
#include <game/client/components/qmclient/spectator_selection.h>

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
	float CalculateMultiplier(vec2 TargetPos);
	float CalculateZoom(vec2 MinPos, vec2 MaxPos, float Vel);

	int m_Team;
	float m_PersonalZoom;
	bool m_ShowHud;
	bool m_Activated;

	QmSpectatorSelection::CMultiViewTargets m_Targets;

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
