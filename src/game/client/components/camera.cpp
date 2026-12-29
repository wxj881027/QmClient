/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */

#include "camera.h"

#include "controls.h"

#include <base/log.h>
#include <base/math.h>
#include <base/system.h>
#include <base/vmath.h>

#include <engine/demo.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <game/client/gameclient.h>
#include <game/collision.h>
#include <game/localization.h>
#include <game/mapitems.h>

#include <limits>
#include <vector>

static bool IsSpectatorTeleportFromTile(int TeleType)
{
	return TeleType == TILE_TELEIN || TeleType == TILE_TELEINEVIL;
}

static bool IsSpectatorTeleportCheckFromTile(int TeleType)
{
	return TeleType == TILE_TELECHECKIN || TeleType == TILE_TELECHECKINEVIL;
}

static void CollectSpectatorTeleportFroms(const CCollision *pCollision, int TeleNumber, std::vector<vec2> &vTeleTargets)
{
	const CTeleTile *pTele = pCollision->TeleLayer();
	if(pTele == nullptr || TeleNumber <= 0)
		return;

	const int MapCellCount = pCollision->GetWidth() * pCollision->GetHeight();
	for(int TileIndex = 0; TileIndex < MapCellCount; ++TileIndex)
	{
		if(pTele[TileIndex].m_Number == TeleNumber && IsSpectatorTeleportFromTile(pTele[TileIndex].m_Type))
			vTeleTargets.push_back(pCollision->GetPos(TileIndex));
	}
}

static void CollectSpectatorTeleportCheckFroms(const CCollision *pCollision, std::vector<vec2> &vTeleTargets)
{
	const CTeleTile *pTele = pCollision->TeleLayer();
	if(pTele == nullptr)
		return;

	const int MapCellCount = pCollision->GetWidth() * pCollision->GetHeight();
	for(int TileIndex = 0; TileIndex < MapCellCount; ++TileIndex)
	{
		if(IsSpectatorTeleportCheckFromTile(pTele[TileIndex].m_Type))
			vTeleTargets.push_back(pCollision->GetPos(TileIndex));
	}
}

static void CollectSpectatorTeleportCheckOuts(const CCollision *pCollision, std::vector<vec2> &vTeleTargets)
{
	const CTeleTile *pTele = pCollision->TeleLayer();
	if(pTele == nullptr)
		return;

	const int MapCellCount = pCollision->GetWidth() * pCollision->GetHeight();
	for(int TileIndex = 0; TileIndex < MapCellCount; ++TileIndex)
	{
		if(pTele[TileIndex].m_Type == TILE_TELECHECKOUT)
			vTeleTargets.push_back(pCollision->GetPos(TileIndex));
	}
}

CCamera::CCamera()
{
	m_CamType = CAMTYPE_UNDEFINED;
	m_ZoomSet = false;
	m_Zoom = 1.0f;
	m_Zooming = false;
	m_ZoomSmoothingIsReset = false;
	m_ForceFreeview = false;
	m_GotoSwitchOffset = 0;
	m_GotoSwitchLastPos = ivec2(-1, -1);

	std::fill(std::begin(m_aLastPos), std::end(m_aLastPos), vec2(0.0f, 0.0f));
	m_PrevCenter = vec2(0, 0);
	m_Center = vec2(0, 0);

	m_PrevSpecId = -1;
	m_WasSpectating = false;

	m_CameraSmoothing = false;

	m_LastTargetPos = vec2(0, 0);
	m_DyncamTargetCameraOffset = vec2(0, 0);
	std::fill(std::begin(m_aDyncamCurrentCameraOffset), std::end(m_aDyncamCurrentCameraOffset), vec2(0.0f, 0.0f));
	m_DyncamSmoothingSpeedBias = 0.5f;
	m_DriftTargetOffset = vec2(0.0f, 0.0f);
	m_DriftCurrentOffset = vec2(0.0f, 0.0f);
	m_DynamicFovTarget = 1.0f;
	m_DynamicFovCurrent = 1.0f;
	m_DynamicFovZoom.Reset();
	m_FreeviewCameraSmoothing.Reset();

	m_AutoSpecCamera = true;
	m_AutoSpecCameraZooming = false;
	m_CanUseCameraInfo = false;
	m_UsingAutoSpecCamera = false;

	m_aAutoSpecCameraTooltip[0] = '\0';
}

float CCamera::CameraSmoothingProgress(float CurrentTime) const
{
	if(!(m_CameraSmoothingEnd > m_CameraSmoothingStart))
		return 1.0f;
	float Progress = QmCameraEffects::TransitionProgress(CurrentTime, m_CameraSmoothingStart, m_CameraSmoothingEnd);
	return 1.0 - std::pow(2.0, -10.0 * Progress);
}

float CCamera::ZoomProgress(float CurrentTime) const
{
	return QmCameraEffects::TransitionProgress(CurrentTime, m_ZoomSmoothingStart, m_ZoomSmoothingEnd);
}

void CCamera::ScaleZoom(float Factor)
{
	RemoveDynamicFovZoom();
	float CurrentTarget = QmCameraEffects::ZoomTargetBaseOnRetarget(m_Zoom, m_ZoomSmoothingTarget, Factor, m_Zooming, g_Config.m_QmZoomInstantReverse != 0, m_ZoomSmoothingIsReset);
	// 滚轮/按键一次就是整档；以当前档位取整后再加减，避免相对倍乘的浮点漂移
	// 或从非整数档（捏合/旁观缩放）出发时永远回不到整数静息缩放。
	float Target = CurrentTarget * Factor;
	const float StepAmount = std::log(Factor) / std::log(ZOOM_STEP);
	if(std::fabs(StepAmount - std::round(StepAmount)) < 1e-3f && std::fabs(StepAmount) >= 0.5f)
	{
		const float CurrentStep = std::log(CurrentTarget) / std::log(ZOOM_STEP);
		const float TargetStep = std::round(CurrentStep) + std::round(StepAmount);
		Target = ZoomStepsToValue(TargetStep);
	}
	ChangeZoom(Target, GameClient()->m_Snap.m_SpecInfo.m_Active && GameClient()->m_MultiView.IsActivated() ? g_Config.m_ClMultiViewZoomSmoothness : g_Config.m_ClSmoothZoomTime, true);

	m_AutoSpecCamera = false;
}

float CCamera::MaxZoomLevel()
{
	// 无上限缩放会把世界坐标与绘制批次推到溢出范围，保留 2000 的硬上限。
	return (g_Config.m_ClLimitMaxZoomLevel) ? ((Graphics()->IsTileBufferingEnabled() ? 240 : 30)) : 2000;
}

float CCamera::MinZoomLevel()
{
	return 0.01f;
}

bool CCamera::GhostMultiViewZoomActive() const
{
	return GameClient()->ReplaySessionStatus().ViewMode() &&
	       GameClient()->m_RankGhost.ViewCameraMode() == CRankGhost::EViewCameraMode::ALL_MEMBERS;
}

std::optional<float> CCamera::ChangeZoom(float Target, int Smoothness, bool IsUser, bool IsReset)
{
	if(!QmCameraEffects::IsValidZoom(Target, MinZoomLevel(), MaxZoomLevel()))
		return std::nullopt;
	RemoveDynamicFovZoom();

	float Now = Client()->LocalTime();
	float Current = m_Zoom;
	float Derivative = 0.0f;
	if(m_Zooming)
	{
		float Progress = ZoomProgress(Now);
		Current = m_ZoomSmoothing.Evaluate(Progress);
		// 丢速度只作用于玩家按键路径：多分屏与自动旁观每帧重设目标，丢速度会让平滑反复从静止起步
		Derivative = QmCameraEffects::ZoomDerivativeOnRetarget(Current, m_ZoomSmoothing.Derivative(Progress), Target, IsUser && g_Config.m_QmZoomInstantReverse != 0);
	}

	m_ZoomSmoothingTarget = Target;
	m_ZoomSmoothing = QmCameraEffects::CZoomSmoothingCurve::With(Current, Derivative, m_ZoomSmoothingTarget);
	m_ZoomSmoothingStart = Now;
	m_ZoomSmoothingEnd = Now + (float)Smoothness / 1000;
	m_ZoomSmoothingIsReset = IsReset;

	if(IsUser)
		m_UserZoomTarget = Target;

	m_Zooming = m_ZoomSmoothingEnd > m_ZoomSmoothingStart;
	if(!m_Zooming)
	{
		m_Zoom = Target;
		m_AutoSpecCameraZooming = false;
	}
	return Target;
}

void CCamera::RemoveDynamicFovZoom()
{
	m_Zoom = m_DynamicFovZoom.Remove(m_Zoom);
}

void CCamera::ResetAutoSpecCamera()
{
	m_AutoSpecCamera = true;
}

void CCamera::UpdateCamera()
{
	// 合影预览：取景由合影会话持有（预览 HUD 的缩放/平移直接改它）。
	// 必须在常规跟随/动态视野之前覆写并返回，否则合成快照没有「玩家」可跟，
	// 镜头每帧都会被拉向鼠标位置，取景在预览里慢慢漂走。
	{
		vec2 PoseCenter;
		float PoseZoom;
		if(Client()->PoseSessionActive() && Client()->PoseCameraView(&PoseCenter, &PoseZoom))
		{
			// 抓帧那一帧不再改镜头：快门按下的画面就是成片画面。
			if(Client()->PoseCaptureActive())
				return;
			// 自由旁观（与游戏内/demo 同一条语义：SpectatorId == SPEC_FREEVIEW 表示
			// 相机脱离角色）。只有玩家在旁观 HUD 里选了自由视角，镜头才跟随光标；
			// 其余情况保持会话取景，鼠标不会偷偷把镜头推走。
			const bool FreeView = GameClient()->m_Snap.m_SpecInfo.m_Active && GameClient()->m_Snap.m_SpecInfo.m_SpectatorId == SPEC_FREEVIEW;
			if(FreeView)
				PoseCenter = GameClient()->m_Controls.m_aMousePos[g_Config.m_ClDummy];
			SetDemoView(PoseCenter, PoseZoom);
			return;
		}
	}
	if(const auto View = GameClient()->m_DemoCamera.PlaybackView())
	{
		SetDemoView(View->m_Center, View->m_Zoom);
		return;
	}
	RemoveDynamicFovZoom();

	const bool LocalPracticeSpec = GameClient()->m_FastPractice.IsLocalPracticeSpectating();
	const bool Spectating = GameClient()->m_Snap.m_SpecInfo.m_Active || LocalPracticeSpec;

	// use hardcoded smooth camera for spectating unless player explicitly turn it off
	bool CanUseCameraInfo = !GameClient()->m_MultiView.IsActivated();
	if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
	{
		// only follow mode have the correct camera info
		CanUseCameraInfo = CanUseCameraInfo && GameClient()->m_DemoSpecId == SPEC_FOLLOW;
	}
	else
	{
		CanUseCameraInfo = CanUseCameraInfo && !LocalPracticeSpec && GameClient()->m_Snap.m_SpecInfo.m_Active &&
				   GameClient()->m_Snap.m_SpecInfo.m_SpectatorId >= 0 &&
				   GameClient()->m_Snap.m_SpecInfo.m_SpectatorId != GameClient()->m_aLocalIds[0] &&
				   (!GameClient()->Client()->DummyConnected() || GameClient()->m_Snap.m_SpecInfo.m_SpectatorId != GameClient()->m_aLocalIds[1]);
	}

	bool UsingAutoSpecCamera = m_AutoSpecCamera && CanUseAutoSpecCamera();
	float CurrentZoom = m_Zooming ? m_ZoomSmoothingTarget : m_Zoom;
	std::optional<float> AcceptedZoomTarget;
	if(CanUseCameraInfo && UsingAutoSpecCamera && CurrentZoom != GameClient()->m_Snap.m_SpecInfo.m_Zoom)
	{
		// start spectating player / turn on auto spec camera
		const bool ChangeTarget = m_PrevSpecId != GameClient()->m_Snap.m_SpecInfo.m_SpectatorId;
		const int SmoothTime = ChangeTarget ? g_Config.m_ClSmoothSpectatingTime : 250;
		AcceptedZoomTarget = ChangeZoom(GameClient()->m_Snap.m_SpecInfo.m_Zoom, SmoothTime, false);

		// it is auto spec camera zooming if only the zoom is changed during activation, not at the start of the activation
		if(AcceptedZoomTarget)
			m_AutoSpecCameraZooming = !ChangeTarget && m_UsingAutoSpecCamera;
	}
	else if((CanUseCameraInfo && !UsingAutoSpecCamera) && CurrentZoom != m_UserZoomTarget)
	{
		// turning off auto spec camera
		AcceptedZoomTarget = ChangeZoom(m_UserZoomTarget, g_Config.m_ClSmoothZoomTime, false);
		m_AutoSpecCameraZooming = false;
	}
	else if(!CanUseCameraInfo && CurrentZoom != m_UserZoomTarget)
	{
		// stop spectating player
		if(!GameClient()->m_MultiView.IsActivated())
			AcceptedZoomTarget = ChangeZoom(m_UserZoomTarget, g_Config.m_ClSmoothZoomTime, false);
		m_AutoSpecCameraZooming = false;
	}

	QmCameraEffects::SnapSpectatingZoom(m_WasSpectating != Spectating, AcceptedZoomTarget, m_Zoom, m_Zooming);

	if(m_Zooming)
	{
		float Time = Client()->LocalTime();
		if(Time >= m_ZoomSmoothingEnd)
		{
			m_Zoom = m_ZoomSmoothingTarget;
			m_Zooming = false;
			m_AutoSpecCameraZooming = false;
		}
		else
		{
			const float OldLevel = m_Zoom;
			m_Zoom = m_ZoomSmoothing.Evaluate(ZoomProgress(Time));
			if((OldLevel < m_ZoomSmoothingTarget && m_Zoom > m_ZoomSmoothingTarget) || (OldLevel > m_ZoomSmoothingTarget && m_Zoom < m_ZoomSmoothingTarget))
			{
				m_Zoom = m_ZoomSmoothingTarget;
				m_Zooming = false;
				m_AutoSpecCameraZooming = false;
			}
		}
		m_Zoom = std::clamp(m_Zoom, MinZoomLevel(), MaxZoomLevel());
	}

	if(!ZoomAllowed())
	{
		m_ZoomSet = false;
		m_Zoom = 1.0f;
		m_Zooming = false;
		m_AutoSpecCameraZooming = false;
	}
	else if(!m_ZoomSet && g_Config.m_ClDefaultZoom != 10)
	{
		m_ZoomSet = true;
		OnReset();
	}

	if((GameClient()->m_Snap.m_SpecInfo.m_Active && !GameClient()->m_Snap.m_SpecInfo.m_UsePosition) || LocalPracticeSpec)
	{
		m_aDyncamCurrentCameraOffset[g_Config.m_ClDummy] = vec2(0, 0);
		m_CanUseCameraInfo = CanUseCameraInfo;
		m_UsingAutoSpecCamera = UsingAutoSpecCamera;
		return;
	}

	vec2 TargetPos = CanUseCameraInfo ? GameClient()->m_CursorInfo.Target() : GameClient()->m_Controls.m_aMousePos[g_Config.m_ClDummy];
	int Smoothness = CanUseCameraInfo ? 50 : g_Config.m_ClDyncamSmoothness;
	int Stabilizing = CanUseCameraInfo ? 50 : g_Config.m_ClDyncamStabilizing;
	bool IsDyncam = CanUseCameraInfo ? true : g_Config.m_ClDyncam;

	float DeltaTime = Client()->RenderFrameTime();

	if(Smoothness > 0)
	{
		float CameraSpeed = (1.0f - (Smoothness / 100.0f)) * 9.5f + 0.5f;
		float CameraStabilizingFactor = 1 + Stabilizing / 100.0f;

		m_DyncamSmoothingSpeedBias += CameraSpeed * DeltaTime;
		if(IsDyncam)
		{
			m_DyncamSmoothingSpeedBias -= length(TargetPos - m_LastTargetPos) * std::log10(CameraStabilizingFactor) * 0.02f;
			m_DyncamSmoothingSpeedBias = std::clamp(m_DyncamSmoothingSpeedBias, 0.5f, CameraSpeed);
		}
		else
		{
			m_DyncamSmoothingSpeedBias = std::max(5.0f, CameraSpeed); // make sure toggle back is fast
		}
	}

	m_DyncamTargetCameraOffset = vec2(0, 0);
	float l = length(TargetPos);
	if(l > 0.0001f) // make sure that this isn't 0
	{
		float CurrentDeadzone = Deadzone();
		float CurrentFollowFactor = FollowFactor();

		// use provided camera setting from server
		if(CanUseCameraInfo)
		{
			CurrentDeadzone = GameClient()->m_Snap.m_SpecInfo.m_Deadzone;
			CurrentFollowFactor = GameClient()->m_Snap.m_SpecInfo.m_FollowFactor;

			if(!UsingAutoSpecCamera)
			{
				// turn off dyncam if user zooms when spectating
				CurrentDeadzone = 0;
				CurrentFollowFactor = 0;
			}
		}

		float OffsetAmount = std::max(l - CurrentDeadzone, 0.0f) * (CurrentFollowFactor / 100.0f);

		if(CanUseCameraInfo)
		{
			OffsetAmount = std::min(OffsetAmount, 350.0f * m_Zoom);
		}

		m_DyncamTargetCameraOffset = normalize_pre_length(TargetPos, l) * OffsetAmount;
	}

	m_LastTargetPos = TargetPos;
	vec2 CurrentCameraOffset = m_aDyncamCurrentCameraOffset[g_Config.m_ClDummy];
	float SpeedBias = m_CameraSmoothing ? 50.0f : m_DyncamSmoothingSpeedBias;
	if(Smoothness > 0)
		CurrentCameraOffset += (m_DyncamTargetCameraOffset - CurrentCameraOffset) * std::min(DeltaTime * SpeedBias, 1.0f);
	else
		CurrentCameraOffset = m_DyncamTargetCameraOffset;

	// directly put the camera in place when switching in and out of freeview or spectate mode
	if(m_CanUseCameraInfo != CanUseCameraInfo)
	{
		CurrentCameraOffset = m_DyncamTargetCameraOffset;
	}

	m_aDyncamCurrentCameraOffset[g_Config.m_ClDummy] = CurrentCameraOffset;
	m_CanUseCameraInfo = CanUseCameraInfo;
	m_UsingAutoSpecCamera = UsingAutoSpecCamera;

	const int LocalClientId = GameClient()->m_aLocalIds[g_Config.m_ClDummy];
	const bool HasLocalPrediction = LocalClientId >= 0 && LocalClientId < MAX_CLIENTS;
	const vec2 PlayerVel = HasLocalPrediction ? GameClient()->m_aClients[LocalClientId].m_Predicted.m_Vel : vec2(0.0f, 0.0f);
	const bool CanApplyLocalCameraEffects = !GameClient()->m_Snap.m_SpecInfo.m_Active && HasLocalPrediction;

	m_DriftTargetOffset = vec2(0.0f, 0.0f);
	if(CanApplyLocalCameraEffects && g_Config.m_QmCameraDrift)
	{
		vec2 DriftVelocity = vec2(PlayerVel.x, 0.0f);
		const float VelocityFactor = length(DriftVelocity);
		if(VelocityFactor > 0.0001f)
		{
			vec2 DriftDirection = normalize(DriftVelocity);
			if(g_Config.m_QmCameraDriftReverse)
				DriftDirection *= -1.0f;

			const float DriftMultiplier = 1.0f + (VelocityFactor / 10.0f);
			const float DriftAmount = VelocityFactor * (g_Config.m_QmCameraDriftAmount / 50.0f) * DriftMultiplier;
			m_DriftTargetOffset = DriftDirection * DriftAmount;
		}
	}

	if(g_Config.m_QmCameraDriftSmoothness > 0)
	{
		const float SmoothFactor = std::max(0.1f, (1.0f - (g_Config.m_QmCameraDriftSmoothness / 100.0f)) * 10.0f);
		m_DriftCurrentOffset += (m_DriftTargetOffset - m_DriftCurrentOffset) * std::min(DeltaTime * SmoothFactor, 1.0f);
	}
	else
	{
		m_DriftCurrentOffset = m_DriftTargetOffset;
	}

	const bool Fng = GameClient()->IsFngServer();
	m_DynamicFovTarget = 1.0f;
	if(!Fng && CanApplyLocalCameraEffects && g_Config.m_QmDynamicFov)
	{
		const float VelocityFactor = length(PlayerVel);
		const float DynamicFovMultiplier = 1.0f + (VelocityFactor / 10.0f);
		const float DynamicFovAmount = VelocityFactor * (g_Config.m_QmDynamicFovAmount / 50.0f) * DynamicFovMultiplier;
		m_DynamicFovTarget = std::clamp(1.0f + DynamicFovAmount / 500.0f, 1.0f, 5.0f);
	}

	m_DynamicFovCurrent = QmCameraEffects::UpdateDynamicFovFactor(m_DynamicFovCurrent, m_DynamicFovTarget, DeltaTime, g_Config.m_QmDynamicFovSmoothness, Fng);
	m_Zoom = m_DynamicFovZoom.Apply(m_Zoom, m_DynamicFovCurrent);
}

void CCamera::OnRender()
{
	// 合影预览是单帧画面：世界不推进，镜头只由 UpdateCamera 的会话取景/自由视角决定。
	// 这里绝不能再用 demo 镜头轨迹或自由视角平滑插值覆写——那两套都在渲染前重新
	// 计算 m_Center，预览就会一直停在同一个取景上，玩家看到的就是"画面根本不动"。
	if(Client()->PoseSessionActive())
		return;
	if(const auto View = GameClient()->m_DemoCamera.PlaybackView())
	{
		SetDemoView(View->m_Center, View->m_Zoom);
		return;
	}
	const bool LocalPracticeSpec = GameClient()->m_FastPractice.IsLocalPracticeSpectating();
	const bool Spectating = GameClient()->m_Snap.m_SpecInfo.m_Active || LocalPracticeSpec;
	if(m_CameraSmoothing)
	{
		if(!Spectating)
		{
			m_Center = m_CameraSmoothingTarget;
			m_CameraSmoothing = false;
		}
		else
		{
			float Time = Client()->LocalTime();
			if(Time >= m_CameraSmoothingEnd)
			{
				m_Center = m_CameraSmoothingTarget;
				m_CameraSmoothing = false;
			}
			else
			{
				m_CameraSmoothingCenter = vec2(m_CameraSmoothingBezierX.Evaluate(CameraSmoothingProgress(Time)), m_CameraSmoothingBezierY.Evaluate(CameraSmoothingProgress(Time)));
				if(distance(m_CameraSmoothingCenter, m_CameraSmoothingTarget) <= 0.1f)
				{
					m_Center = m_CameraSmoothingTarget;
					m_CameraSmoothing = false;
				}
			}
		}
	}

	// update camera center
	if((GameClient()->m_Snap.m_SpecInfo.m_Active && !GameClient()->m_Snap.m_SpecInfo.m_UsePosition) || LocalPracticeSpec)
	{
		if(m_CamType != CAMTYPE_SPEC)
		{
			m_aLastPos[g_Config.m_ClDummy] = GameClient()->m_Controls.m_aMousePos[g_Config.m_ClDummy];
			GameClient()->m_Controls.m_aMousePos[g_Config.m_ClDummy] = m_PrevCenter;
			GameClient()->m_Controls.m_aMouseInputType[g_Config.m_ClDummy] = CControls::EMouseInputType::AUTOMATED;
			GameClient()->m_Controls.ClampMousePos();
			m_CamType = CAMTYPE_SPEC;
		}
		const vec2 TargetCenter = GameClient()->m_Controls.m_aMousePos[g_Config.m_ClDummy];
		QmCameraEffects::SFreeviewCameraInput Input;
		Input.m_ClientState = Client()->State();
		Input.m_Spectating = Spectating;
		Input.m_UsePosition = !LocalPracticeSpec && GameClient()->m_Snap.m_SpecInfo.m_UsePosition;
		Input.m_SpectatorId = LocalPracticeSpec ? SPEC_FREEVIEW : GameClient()->m_Snap.m_SpecInfo.m_SpectatorId;
		Input.m_Connection = g_Config.m_ClDummy;
		Input.m_Enabled = g_Config.m_QmCinematicCamera != 0;
		Input.m_Smoothness = g_Config.m_QmCinematicCameraSmoothness;
		if(Input.m_ClientState == IClient::STATE_DEMOPLAYBACK)
		{
			const IDemoPlayer::CInfo *pInfo = DemoPlayer()->BaseInfo();
			Input.m_DemoPaused = pInfo->m_Paused;
			Input.m_DemoSpeed = pInfo->m_Speed;
			Input.m_DemoTick = pInfo->m_CurrentTick;
			Input.m_TickSpeed = Client()->GameTickSpeed();
		}
		if(QmCameraEffects::UseFreeviewCameraSettings(Input))
			m_CameraSmoothing = false;
		m_Center = m_FreeviewCameraSmoothing.Update(Input, m_Center, TargetCenter, Client()->RenderFrameTime());
	}
	else
	{
		m_FreeviewCameraSmoothing.Reset();
		if(m_CamType != CAMTYPE_PLAYER)
		{
			GameClient()->m_Controls.m_aMousePos[g_Config.m_ClDummy] = m_aLastPos[g_Config.m_ClDummy];
			GameClient()->m_Controls.m_aMouseInputType[g_Config.m_ClDummy] = CControls::EMouseInputType::AUTOMATED;
			GameClient()->m_Controls.ClampMousePos();
			m_CamType = CAMTYPE_PLAYER;
		}

		if(GameClient()->m_Snap.m_SpecInfo.m_Active)
		{
			// 快速练习的跟随旁观必须落在分支世界坐标上，快照位置属于服务器世界线。
			vec2 SpecPosition = GameClient()->m_Snap.m_SpecInfo.m_Position;
			GameClient()->m_FastPractice.ResolvePracticeSpectatorPosition(SpecPosition);
			m_Center = SpecPosition + m_aDyncamCurrentCameraOffset[g_Config.m_ClDummy];
		}
		else
			m_Center = GameClient()->m_LocalCharacterPos + m_aDyncamCurrentCameraOffset[g_Config.m_ClDummy] + m_DriftCurrentOffset;
	}

	if(m_ForceFreeview && m_CamType == CAMTYPE_SPEC)
	{
		GameClient()->m_Controls.m_aMouseInputType[g_Config.m_ClDummy] = CControls::EMouseInputType::AUTOMATED;
		m_Center = GameClient()->m_Controls.m_aMousePos[g_Config.m_ClDummy] = m_ForceFreeviewPos;
		m_FreeviewCameraSmoothing.Reset();
		m_ForceFreeview = false;
	}
	else
	{
		m_ForceFreeviewPos = m_Center;
	}

	const int SpecId = GameClient()->m_Snap.m_SpecInfo.m_SpectatorId;

	// start smoothing from the current position when the target changes
	if(m_CameraSmoothing && SpecId != m_PrevSpecId)
		m_CameraSmoothing = false;

	if(GameClient()->m_Snap.m_SpecInfo.m_Active &&
		(SpecId != m_PrevSpecId ||
			(m_CameraSmoothing && m_CameraSmoothingTarget != m_Center)) && // the target is moving during camera smoothing
		!(!m_WasSpectating && m_Center != m_PrevCenter) && // dont smooth when starting to spectate
		m_CamType != CAMTYPE_SPEC &&
		!GameClient()->m_MultiView.IsActivated())
	{
		float Now = Client()->LocalTime();
		if(!m_CameraSmoothing)
			m_CenterBeforeSmoothing = m_PrevCenter;

		vec2 Derivative = {0.f, 0.f};
		if(m_CameraSmoothing)
		{
			float Progress = CameraSmoothingProgress(Now);
			Derivative.x = m_CameraSmoothingBezierX.Derivative(Progress);
			Derivative.y = m_CameraSmoothingBezierY.Derivative(Progress);
		}

		m_CameraSmoothingTarget = m_Center;
		m_CameraSmoothingBezierX = CCubicBezier::With(m_CenterBeforeSmoothing.x, Derivative.x, 0, m_CameraSmoothingTarget.x);
		m_CameraSmoothingBezierY = CCubicBezier::With(m_CenterBeforeSmoothing.y, Derivative.y, 0, m_CameraSmoothingTarget.y);

		if(!m_CameraSmoothing)
		{
			m_CameraSmoothingStart = Now;
			m_CameraSmoothingEnd = Now + (float)g_Config.m_ClSmoothSpectatingTime / 1000.0f;
		}

		if(!m_CameraSmoothing)
			m_CameraSmoothingCenter = m_PrevCenter;

		m_CameraSmoothing = true;
	}

	if(m_CameraSmoothing)
		m_Center = m_CameraSmoothingCenter;

	// QmClient: 影子查看模式——跟随选中成员 / 多人同框（按成员包围盒自动缩放）/ 自由视角不接管
	vec2 GhostFocus;
	if(GameClient()->m_RankGhost.ViewCameraMode() == CRankGhost::EViewCameraMode::ALL_MEMBERS)
	{
		vec2 GhostCenter, GhostSize;
		if(GameClient()->m_RankGhost.ViewFocusAllMembers(&GhostCenter, &GhostSize))
		{
			m_Center = GhostCenter;
			vec2 DefaultWorldSize;
			Graphics()->CalcScreenParams(Graphics()->GameScreenAspect(), 1.0f, &DefaultWorldSize.x, &DefaultWorldSize.y);
			const float NeedWidth = GhostSize.x + 400.0f;
			const float NeedHeight = GhostSize.y + 400.0f;
			const float FitZoom = std::max(NeedWidth / std::max(1.0f, DefaultWorldSize.x), NeedHeight / std::max(1.0f, DefaultWorldSize.y));
			// 自动取景之上叠加用户倍率（zoom+/- 调整）：取景保证框住全部成员，倍率让玩家自己拉近拉远。
			// 目标通过原生 ChangeZoom 重定向，保留阻尼、重定目标和速度连续性。
			const float UserZoom = ZoomStepsToValue(GameClient()->m_RankGhost.ViewZoomPersonal());
			const float TargetZoom = std::clamp(FitZoom * UserZoom, MinZoomLevel(), MaxZoomLevel());
			const float CurrentTarget = m_Zooming ? m_ZoomSmoothingTarget : m_Zoom;
			if(CurrentTarget != TargetZoom)
				ChangeZoom(TargetZoom, g_Config.m_ClMultiViewZoomSmoothness, false);
			m_AutoSpecCameraZooming = false;
		}
	}
	else if(GameClient()->m_RankGhost.ViewFreeCameraCenter(&GhostFocus))
		m_Center = GhostFocus;
	else if(GameClient()->m_RankGhost.ViewFocus(&GhostFocus))
		m_Center = GhostFocus;

	m_PrevCenter = m_Center;
	m_PrevSpecId = SpecId;

	// demo always count as spectating
	m_WasSpectating = GameClient()->m_Snap.m_SpecInfo.m_Active || LocalPracticeSpec;
}

void CCamera::OnConsoleInit()
{
	Console()->Register("zoom+", "?f[amount]", CFGFLAG_CLIENT, ConZoomPlus, this, "Zoom increase");
	Console()->Register("zoom-", "?f[amount]", CFGFLAG_CLIENT, ConZoomMinus, this, "Zoom decrease");
	Console()->Register("zoom", "?f", CFGFLAG_CLIENT, ConZoom, this, "Change zoom");
	Console()->Register("set_view", "i[x]i[y]", CFGFLAG_CLIENT, ConSetView, this, "Set camera position to x and y in the map");
	Console()->Register("set_view_relative", "i[x]i[y]", CFGFLAG_CLIENT, ConSetViewRelative, this, "Set camera position relative to current view in the map");
	Console()->Register("goto_switch", "i[number]?i[offset]", CFGFLAG_CLIENT, ConGotoSwitch, this, "View switch found (at offset) with given number");
	Console()->Register("goto_tele", "i[number]?i[offset]", CFGFLAG_CLIENT, ConGotoTele, this, "View tele found (at offset) with given number");
	Console()->Register("qm_spec_teleport", "", CFGFLAG_CLIENT, ConSpectatorTeleportToHoveredTele, this, "Teleport free spectator camera between hovered tele-in/out or checkpoint tele and a matching counterpart");
}

void CCamera::OnStateChange(int NewState, int OldState)
{
	if(NewState != OldState)
		m_FreeviewCameraSmoothing.Reset();
}

void CCamera::OnMapLoad()
{
	m_GotoTeleCycle.Reset();
}

void CCamera::OnReset()
{
	m_CameraSmoothing = false;
	m_FreeviewCameraSmoothing.Reset();
	m_DriftTargetOffset = vec2(0.0f, 0.0f);
	m_DriftCurrentOffset = vec2(0.0f, 0.0f);
	m_DynamicFovTarget = 1.0f;
	m_DynamicFovCurrent = 1.0f;
	m_DynamicFovZoom.Reset();

	m_Zoom = CCamera::ZoomStepsToValue(g_Config.m_ClDefaultZoom - 10);
	m_Zooming = false;
	m_ZoomSmoothingIsReset = false;
	m_AutoSpecCameraZooming = false;
	m_UserZoomTarget = CCamera::ZoomStepsToValue(g_Config.m_ClDefaultZoom - 10);
}

void CCamera::ConZoomPlus(IConsole::IResult *pResult, void *pUserData)
{
	CCamera *pSelf = (CCamera *)pUserData;

	float ZoomAmount = pResult->NumArguments() ? pResult->GetFloat(0) : 1.0f;
	if(!std::isfinite(ZoomAmount))
		return;

	// 影子多人同框：m_Zoom 每帧由包围盒自动取景覆写（且取景本身不受服务器 zoom 策略约束），
	// 所以倍率走独立状态并放在 ZoomAllowed 之前——服务器禁止缩放时自动取景仍在，倍率却收不到
	if(pSelf->GhostMultiViewZoomActive())
	{
		pSelf->GameClient()->m_RankGhost.ViewAdjustZoomPersonal(ZoomAmount);
		return;
	}

	if(!pSelf->ZoomAllowed())
		return;
	if(pSelf->GameClient()->m_MultiView.IsActivated() && !std::isfinite(pSelf->GameClient()->m_MultiView.PersonalZoom() + ZoomAmount))
		return;

	pSelf->ScaleZoom(CCamera::ZoomStepsToValue(ZoomAmount));

	if(pSelf->GameClient()->m_MultiView.IsActivated())
		pSelf->GameClient()->m_MultiView.AddPersonalZoom(ZoomAmount);
}
void CCamera::ConZoomMinus(IConsole::IResult *pResult, void *pUserData)
{
	CCamera *pSelf = (CCamera *)pUserData;

	float ZoomAmount = pResult->NumArguments() ? pResult->GetFloat(0) : 1.0f;
	ZoomAmount *= -1.0f;
	if(!std::isfinite(ZoomAmount))
		return;

	// 影子多人同框：与 ConZoomPlus 同理，倍率不受服务器 zoom 策略约束
	if(pSelf->GhostMultiViewZoomActive())
	{
		pSelf->GameClient()->m_RankGhost.ViewAdjustZoomPersonal(ZoomAmount);
		return;
	}

	if(!pSelf->ZoomAllowed())
		return;
	if(pSelf->GameClient()->m_MultiView.IsActivated() && !std::isfinite(pSelf->GameClient()->m_MultiView.PersonalZoom() + ZoomAmount))
		return;

	pSelf->ScaleZoom(CCamera::ZoomStepsToValue(ZoomAmount));

	if(pSelf->GameClient()->m_MultiView.IsActivated())
		pSelf->GameClient()->m_MultiView.AddPersonalZoom(ZoomAmount);
}
void CCamera::ConZoom(IConsole::IResult *pResult, void *pUserData)
{
	CCamera *pSelf = (CCamera *)pUserData;

	bool IsReset = !pResult->NumArguments();

	float TargetLevel = !IsReset ? pResult->GetFloat(0) : g_Config.m_ClDefaultZoom;
	if(!std::isfinite(TargetLevel))
		return;

	// 影子多人同框：绝对档位换算成用户倍率，默认档 = 回到纯自动取景
	if(pSelf->GhostMultiViewZoomActive())
	{
		pSelf->GameClient()->m_RankGhost.ViewSetZoomPersonal(TargetLevel - 10.0f);
		return;
	}

	if(!pSelf->ZoomAllowed())
		return;
	const float Target = CCamera::ZoomStepsToValue(TargetLevel - 10.0f);
	if(!QmCameraEffects::IsValidZoom(Target, pSelf->MinZoomLevel(), pSelf->MaxZoomLevel()))
		return;

	if(!pSelf->CanUseAutoSpecCamera() || !pSelf->m_CanUseCameraInfo)
		pSelf->ChangeZoom(Target, pSelf->GameClient()->m_Snap.m_SpecInfo.m_Active && pSelf->GameClient()->m_MultiView.IsActivated() ? g_Config.m_ClMultiViewZoomSmoothness : g_Config.m_ClSmoothZoomTime, true, IsReset);
	else
		pSelf->m_UserZoomTarget = Target;

	pSelf->m_AutoSpecCamera = IsReset;

	if(pSelf->GameClient()->m_MultiView.IsActivated() && pSelf->GameClient()->m_Snap.m_SpecInfo.m_Active)
		pSelf->GameClient()->m_MultiView.SetPersonalZoom(TargetLevel - 10.0f);
}
void CCamera::ConSetView(IConsole::IResult *pResult, void *pUserData)
{
	CCamera *pSelf = (CCamera *)pUserData;
	// wait until free view camera type to update the position
	pSelf->SetView(ivec2(pResult->GetInteger(0), pResult->GetInteger(1)));
}
void CCamera::ConSetViewRelative(IConsole::IResult *pResult, void *pUserData)
{
	CCamera *pSelf = (CCamera *)pUserData;
	// wait until free view camera type to update the position
	pSelf->SetView(ivec2(pResult->GetInteger(0), pResult->GetInteger(1)), true);
}
void CCamera::ConGotoSwitch(IConsole::IResult *pResult, void *pUserData)
{
	CCamera *pSelf = (CCamera *)pUserData;
	pSelf->GotoSwitch(pResult->GetInteger(0), pResult->NumArguments() > 1 ? pResult->GetInteger(1) : -1);
}
void CCamera::ConGotoTele(IConsole::IResult *pResult, void *pUserData)
{
	CCamera *pSelf = (CCamera *)pUserData;
	pSelf->GotoTele(pResult->GetInteger(0), pResult->NumArguments() > 1 ? pResult->GetInteger(1) : -1);
}
void CCamera::ConSpectatorTeleportToHoveredTele(IConsole::IResult *pResult, void *pUserData)
{
	CCamera *pSelf = (CCamera *)pUserData;
	pSelf->SpectatorTeleportToHoveredTele();
}

void CCamera::SetView(ivec2 Pos, bool Relative)
{
	m_ForceFreeview = true;
	m_ForceFreeviewPos = QmCameraEffects::ViewTarget(Pos, m_ForceFreeviewPos, Relative, Collision()->GetWidth(), Collision()->GetHeight());
}

// 镜头轨迹已经给出最终取景，不再叠加自动镜头、动态视野或鼠标阻尼。
void CCamera::SetDemoView(vec2 Center, float Zoom)
{
	m_Center = m_PrevCenter = Center;
	m_Zoom = m_ZoomSmoothingTarget = m_UserZoomTarget = std::clamp(Zoom, MinZoomLevel(), MaxZoomLevel());
	m_ZoomSet = true;
	m_Zooming = false;
	m_ZoomSmoothingIsReset = false;
	m_AutoSpecCameraZooming = false;
	m_DynamicFovZoom.Reset();
	m_DynamicFovCurrent = m_DynamicFovTarget = 1.0f;
	m_DriftCurrentOffset = m_DriftTargetOffset = vec2(0.0f, 0.0f);
	m_CameraSmoothing = false;
	m_FreeviewCameraSmoothing.Reset();
	m_ForceFreeview = false;
	m_PrevSpecId = GameClient()->m_Snap.m_SpecInfo.m_SpectatorId;
	m_WasSpectating = GameClient()->m_Snap.m_SpecInfo.m_Active;
	if(GameClient()->m_Snap.m_SpecInfo.m_Active && !GameClient()->m_Snap.m_SpecInfo.m_UsePosition)
		GameClient()->m_Controls.m_aMousePos[g_Config.m_ClDummy] = Center;
}

void CCamera::SetViewWorld(vec2 Pos)
{
	m_ForceFreeview = true;

	m_ForceFreeviewPos = vec2(
		std::clamp(Pos.x, -201.0f * 32.0f, (Collision()->GetWidth() + 201.0f) * 32.0f),
		std::clamp(Pos.y, -201.0f * 32.0f, (Collision()->GetHeight() + 201.0f) * 32.0f));
}

void CCamera::GotoSwitch(int Number, int Offset)
{
	if(Collision()->SwitchLayer() == nullptr)
		return;

	int Match = -1;
	ivec2 MatchPos = ivec2(-1, -1);

	auto FindTile = [this, &Match, &MatchPos, &Number, &Offset]() {
		for(int x = 0; x < Collision()->GetWidth(); x++)
		{
			for(int y = 0; y < Collision()->GetHeight(); y++)
			{
				int i = y * Collision()->GetWidth() + x;
				if(Number == Collision()->GetSwitchNumber(i))
				{
					Match++;
					if(Offset != -1)
					{
						if(Match == Offset)
						{
							MatchPos = ivec2(x, y);
							m_GotoSwitchOffset = Match;
							return;
						}
						continue;
					}
					MatchPos = ivec2(x, y);
					if(Match == m_GotoSwitchOffset)
						return;
				}
			}
		}
	};
	FindTile();

	if(MatchPos == ivec2(-1, -1))
		return;
	if(Match < m_GotoSwitchOffset)
		m_GotoSwitchOffset = -1;
	SetView(MatchPos);
	m_GotoSwitchOffset++;
}

void CCamera::GotoTele(int Number, int Offset)
{
	if(Collision()->TeleLayer() == nullptr)
		return;
	Number--;

	const auto MatchPos = m_GotoTeleCycle.Select(Number, Offset, Collision()->TeleAllSize(Number), [&](size_t Index) {
		const vec2 Tele = Collision()->TeleAllGet(Number, Index);
		return ivec2(Tele.x / 32, Tele.y / 32);
	});
	if(!MatchPos)
	{
		log_error("camera", "No teleporter with number %d found.", Number + 1);
		return;
	}
	SetView(*MatchPos);
}

void CCamera::SpectatorTeleportToHoveredTele()
{
	if(!GameClient()->m_Snap.m_SpecInfo.m_Active || GameClient()->m_Snap.m_SpecInfo.m_SpectatorId != SPEC_FREEVIEW)
		return;
	const CTeleTile *pTele = Collision()->TeleLayer();
	if(pTele == nullptr)
		return;

	const vec2 HoveredWorldPos = GameClient()->m_Controls.m_aMousePos[g_Config.m_ClDummy];
	const int TileIndex = Collision()->GetPureMapIndex(HoveredWorldPos);
	if(TileIndex < 0)
		return;

	const int TileType = pTele[TileIndex].m_Type;
	const int TeleNumber = pTele[TileIndex].m_Number;
	if(TeleNumber <= 0)
	{
		if(!IsSpectatorTeleportCheckFromTile(TileType))
			return;
	}

	std::vector<vec2> vTeleFromTargets;
	std::vector<vec2> vTeleCheckOutTargets;
	const std::vector<vec2> *pTeleTargets = nullptr;
	if(IsSpectatorTeleportFromTile(TileType))
	{
		pTeleTargets = &Collision()->TeleOuts(TeleNumber - 1);
	}
	else if(TileType == TILE_TELEOUT)
	{
		CollectSpectatorTeleportFroms(Collision(), TeleNumber, vTeleFromTargets);
		pTeleTargets = &vTeleFromTargets;
	}
	else if(IsSpectatorTeleportCheckFromTile(TileType))
	{
		if(TeleNumber > 0)
			pTeleTargets = &Collision()->TeleCheckOuts(TeleNumber - 1);
		if(pTeleTargets == nullptr || pTeleTargets->empty())
		{
			CollectSpectatorTeleportCheckOuts(Collision(), vTeleCheckOutTargets);
			pTeleTargets = &vTeleCheckOutTargets;
		}
	}
	else if(TileType == TILE_TELECHECKOUT)
	{
		CollectSpectatorTeleportCheckFroms(Collision(), vTeleFromTargets);
		pTeleTargets = &vTeleFromTargets;
	}
	else
	{
		return;
	}

	if(pTeleTargets->empty())
		return;

	const size_t TargetIndex = (size_t)secure_rand_below((int)pTeleTargets->size());
	SetViewWorld((*pTeleTargets)[TargetIndex]);
}

void CCamera::SetZoom(float Target, int Smoothness, bool IsUser)
{
	ChangeZoom(Target, Smoothness, IsUser);
}

bool CCamera::ZoomAllowed() const
{
	return GhostMultiViewZoomActive() ||
	       // 查看模式 / 手动影子回放都在线进行（服务器会话未断开），
	       // 自由视角与成员视角必须和普通旁观一样允许缩放。
	       GameClient()->ReplaySessionStatus().m_Active ||
	       GameClient()->m_Snap.m_SpecInfo.m_Active ||
	       GameClient()->m_GameInfo.m_AllowZoom ||
	       Client()->State() == IClient::STATE_DEMOPLAYBACK;
}

int CCamera::Deadzone() const
{
	return g_Config.m_ClDyncam ? g_Config.m_ClDyncamDeadzone : g_Config.m_ClMouseDeadzone;
}

int CCamera::FollowFactor() const
{
	return g_Config.m_ClDyncam ? g_Config.m_ClDyncamFollowFactor : g_Config.m_ClMouseFollowfactor;
}

bool CCamera::CanUseAutoSpecCamera() const
{
	if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
	{
		// only follow mode has the correct camera info
		return GameClient()->m_Snap.m_SpecInfo.m_HasCameraInfo && GameClient()->m_DemoSpecId == SPEC_FOLLOW;
	}

	return g_Config.m_ClSpecAutoSync && GameClient()->m_Snap.m_SpecInfo.m_HasCameraInfo &&
	       GameClient()->m_Snap.m_SpecInfo.m_SpectatorId != GameClient()->m_aLocalIds[0] &&
	       (!GameClient()->Client()->DummyConnected() || GameClient()->m_Snap.m_SpecInfo.m_SpectatorId != GameClient()->m_aLocalIds[1]);
}

void CCamera::ToggleAutoSpecCamera()
{
	if(!g_Config.m_ClSpecAutoSync)
	{
		g_Config.m_ClSpecAutoSync = 1;
		GameClient()->m_Camera.m_AutoSpecCamera = true;
	}
	else if(GameClient()->m_Camera.m_AutoSpecCamera && GameClient()->m_Camera.SpectatingPlayer() && GameClient()->m_Camera.CanUseAutoSpecCamera())
	{
		GameClient()->m_Camera.m_AutoSpecCamera = false;
	}
	else
	{
		g_Config.m_ClSpecAutoSync = 0;
	}
}

void CCamera::UpdateAutoSpecCameraTooltip()
{
	const char *pFeatureText = Localize("Auto-sync player camera");

	if(!g_Config.m_ClSpecAutoSync)
		str_format(m_aAutoSpecCameraTooltip, sizeof(m_aAutoSpecCameraTooltip), "%s: %s", pFeatureText, Localize("Disabled", "Auto camera"));
	else if(!SpectatingPlayer())
		str_format(m_aAutoSpecCameraTooltip, sizeof(m_aAutoSpecCameraTooltip), "%s: %s", pFeatureText, Localize("Enabled", "Auto camera"));
	else if(!CanUseAutoSpecCamera())
		str_format(m_aAutoSpecCameraTooltip, sizeof(m_aAutoSpecCameraTooltip), "%s: %s", pFeatureText, Localize("Unavailable for this player", "Auto camera"));
	else if(!m_AutoSpecCamera)
		str_format(m_aAutoSpecCameraTooltip, sizeof(m_aAutoSpecCameraTooltip), "%s: %s", pFeatureText, Localize("Inactive", "Auto camera"));
	else
		str_format(m_aAutoSpecCameraTooltip, sizeof(m_aAutoSpecCameraTooltip), "%s: %s", pFeatureText, Localize("Active", "Auto camera"));
}
