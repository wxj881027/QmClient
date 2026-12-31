/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */

#include "spectator.h"

#include "camera.h"
#include "multiview.h"

#include <base/log.h>

#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <generated/protocol.h>

#include <game/client/QmUi/QmAnimResolve.h>
#include <game/client/QmUi/UiButtonStyle.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/animstate.h>
#include <game/client/components/qmclient/friend_heart_icon.h>
#include <game/client/components/qmclient/spectator_friend_priority.h>
#include <game/client/components/qmclient/spectator_selection.h>
#include <game/client/components/qmclient/spectator_selector_layout.h>
#include <game/client/components/qmclient/spectator_tele_search.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/localization.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace
{
	// 与设置卡片展开/折叠共用从属层淡出：正文和描边一起随父层透明度退场，
	// 避免只有正文变淡、描边留成黑色轮廓。
	template<typename FDraw>
	void FadeSpectatorText(CUi &Ui, ITextRender *pTextRender, const ColorRGBA &Color, float Fade, FDraw &&Draw)
	{
		pTextRender->TextColor(Color);
		const CUiScopedControlAlphaScale Alpha(&Ui, Fade);
		Draw();
	}

	void DrawSolidFriendHeart(const CUi *pUi, float X, float Y, float Size)
	{
		ITextRender *pTextRender = pUi->TextRender();
		const unsigned PreviousFlags = pTextRender->GetRenderFlags();
		const EFontPreset PreviousPreset = pTextRender->GetFontPreset();

		CUIRect Rect;
		Rect.x = X;
		Rect.y = Y;
		Rect.w = Size;
		Rect.h = Size;

		pTextRender->SetFontPreset(EFontPreset::DEFAULT_FONT);
		pTextRender->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH |
					    ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING |
					    ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING);
		pUi->DoLabel(&Rect, QM_FRIEND_HEART_ICON, Size, TEXTALIGN_MC);

		pTextRender->SetRenderFlags(PreviousFlags);
		pTextRender->SetFontPreset(PreviousPreset);
	}

	uint64_t SpectatorPresentationNodeKey(const char *pScope)
	{
		static const uint64_t s_BaseKey = static_cast<uint64_t>(str_quickhash("qm_extra_spectator_presentation"));
		return BuildUiAnimNodeKey(s_BaseKey, static_cast<uint64_t>(str_quickhash(pScope)));
	}

	SUiSpringConfig SpectatorPresentationSpring()
	{
		SUiSpringConfig Spring;
		Spring.m_Stiffness = 480.0f;
		Spring.m_Damping = 42.0f;
		Spring.m_RestEpsilon = 0.006f;
		Spring.m_RestVelocity = 0.08f;
		return Spring;
	}

	SUiSpringConfig SpectatorContentSpring(bool Opening)
	{
		SUiSpringConfig Spring = SpectatorPresentationSpring();
		if(!Opening)
		{
			constexpr float CloseTimeScale = 0.30f;
			Spring.m_Stiffness /= CloseTimeScale * CloseTimeScale;
			Spring.m_Damping /= CloseTimeScale;
			Spring.m_RestVelocity /= CloseTimeScale;
		}
		return Spring;
	}
} // namespace

bool CSpectator::CanChangeSpectatorId()
{
	if(GameClient()->ReplaySessionStatus().ViewMode())
		return true;
	// don't change SpectatorId when not spectating
	if(!GameClient()->m_Snap.m_SpecInfo.m_Active)
		return false;

	// stop follow mode from changing SpectatorId
	if(Client()->State() == IClient::STATE_DEMOPLAYBACK && GameClient()->m_DemoSpecId == SPEC_FOLLOW)
		return false;

	return true;
}

void CSpectator::SpectateNext(bool Reverse)
{
	if(GameClient()->ReplaySessionStatus().ViewMode())
	{
		const int Count = GameClient()->m_RankGhost.ViewMemberCount();
		if(Count > 0)
		{
			const int Current = GameClient()->m_RankGhost.ViewCameraMode() == CRankGhost::EViewCameraMode::MEMBER ? GameClient()->m_RankGhost.ViewSelectedMember() : Reverse ? 0 :
																							   -1;
			Spectate((Current + Count + (Reverse ? -1 : 1)) % Count);
		}
		return;
	}
	const auto &Snap = GameClient()->m_Snap;
	const int Current = Snap.m_SpecInfo.m_Active ? Snap.m_SpecInfo.m_SpectatorId : SPEC_FREEVIEW;
	const int Next = QmSpectatorSelection::NextPlayer(Snap.m_apInfoByDDTeamName, Current, Reverse);
	if(Next != SPEC_FREEVIEW)
		Spectate(Next);
}

void CSpectator::ConKeySpectator(IConsole::IResult *pResult, void *pUserData)
{
	CSpectator *pSelf = (CSpectator *)pUserData;

	if(pSelf->GameClient()->m_Scoreboard.IsActive())
	{
		if(pResult->GetInteger(0) == 0)
			pSelf->m_Active = false;
		return;
	}

	// QmClient：影子查看模式下同样允许打开选择器（成员面板统一入口）
	if(pSelf->GameClient()->m_Snap.m_SpecInfo.m_Active || pSelf->Client()->State() == IClient::STATE_DEMOPLAYBACK ||
		pSelf->GameClient()->ReplaySessionStatus().ViewMode())
		pSelf->m_Active = pResult->GetInteger(0) != 0;
	else
		pSelf->m_Active = false;
}

void CSpectator::ConSpectate(IConsole::IResult *pResult, void *pUserData)
{
	CSpectator *pSelf = (CSpectator *)pUserData;
	if(!pSelf->CanChangeSpectatorId())
		return;

	const int SpectatorId = pResult->GetInteger(0);
	if(SpectatorId != SPEC_FREEVIEW &&
		SpectatorId != SPEC_FOLLOW &&
		!in_range(SpectatorId, 0, (int)MAX_CLIENTS - 1))
	{
		log_error("spectator", "Invalid spectator ID: %d", SpectatorId);
		return;
	}
	pSelf->Spectate(SpectatorId);
}

void CSpectator::ConSpectateNext(IConsole::IResult *pResult, void *pUserData)
{
	CSpectator *pSelf = (CSpectator *)pUserData;
	if(!pSelf->CanChangeSpectatorId())
		return;

	pSelf->SpectateNext(false);
}

void CSpectator::ConSpectatePrevious(IConsole::IResult *pResult, void *pUserData)
{
	CSpectator *pSelf = (CSpectator *)pUserData;
	if(!pSelf->CanChangeSpectatorId())
		return;

	pSelf->SpectateNext(true);
}

void CSpectator::ConSpectateClosest(IConsole::IResult *pResult, void *pUserData)
{
	CSpectator *pSelf = (CSpectator *)pUserData;
	pSelf->SpectateClosest();
}

void CSpectator::ConMultiView(IConsole::IResult *pResult, void *pUserData)
{
	CSpectator *pSelf = (CSpectator *)pUserData;
	int Input = pResult->GetInteger(0);
	if(pSelf->GameClient()->ReplaySessionStatus().ViewMode())
	{
		if(Input >= 0)
			pSelf->GameClient()->m_RankGhost.ViewToggleMultiMember(Input);
		return;
	}

	if(Input == -1)
		pSelf->GameClient()->m_MultiView.ClearViews(); // remove everyone from multiview
	else if(Input < MAX_CLIENTS && Input >= 0)
		pSelf->GameClient()->m_MultiView.ToggleView(Input); // activate or deactivate one player from multiview
}

struct CSpectator::SSelectorCache
{
	qm_spectator_friends::CSelectorLabels m_Labels;
	std::array<qm_spectator_layout::CTeeRowFit, CGhost::MAX_ACTIVE_GHOSTS> m_aTeeFits;
};

CSpectator::~CSpectator() = default;

CSpectator::CSpectator()
{
	m_SelectorMouse = vec2(0.0f, 0.0f);
	CSpectator::OnReset();
}

void CSpectator::OnConsoleInit()
{
	Console()->Register("+spectate", "", CFGFLAG_CLIENT, ConKeySpectator, this, "Open spectator mode selector");
	Console()->Register("spectate", "i[spectator-id]", CFGFLAG_CLIENT, ConSpectate, this, "Switch spectator mode");
	Console()->Register("spectate_next", "", CFGFLAG_CLIENT, ConSpectateNext, this, "Spectate the next player");
	Console()->Register("spectate_previous", "", CFGFLAG_CLIENT, ConSpectatePrevious, this, "Spectate the previous player");
	Console()->Register("spectate_closest", "", CFGFLAG_CLIENT, ConSpectateClosest, this, "Spectate the closest player");
	Console()->Register("spectate_multiview", "i[id]", CFGFLAG_CLIENT, ConMultiView, this, "Add/remove Client-IDs to spectate them exclusively (-1 to reset)");
}

// QmClient：自由视角的鼠标平移不依赖选择器是否打开——查看模式下相机已脱离角色，
// 鼠标此时是镜头控制器（与原生自由旁观同语义）。
// 选择器在输入栈中排在菜单/HUD 编辑器/表情轮/饼菜单之前，这些 UI 打开时必须让出增量，
// 否则它们的光标会失灵；控制台与聊天排在前面，会先一步吞掉增量，无需在此判断
bool CSpectator::GhostFreeCameraCanPan() const
{
	if(!GameClient()->ReplaySessionStatus().ViewMode() ||
		GameClient()->m_RankGhost.ViewCameraMode() != CRankGhost::EViewCameraMode::FREE ||
		Client()->State() == IClient::STATE_DEMOPLAYBACK)
		return false;
	return !GameClient()->m_Menus.IsActive() && !GameClient()->m_GameConsole.IsActive() &&
	       !GameClient()->m_HudEditor.IsActive() && !GameClient()->m_Emoticon.IsActive() &&
	       !GameClient()->m_PieMenu.IsActive() && !Ui()->IsPopupOpen();
}

// QmClient：查看模式下鼠标归谁用。控制面板显示时归 UI 光标（面板可点）；隐藏时归
// 镜头或选择器。与 demo 播放一致：UI 只在面板出现时才占用鼠标，屏幕上也只有一个光标。
bool CSpectator::PlaybackControlsActive() const
{
	if(!GameClient()->ReplaySessionStatus().ViewMode() || Client()->State() == IClient::STATE_DEMOPLAYBACK)
		return false;
	if(GameClient()->m_Menus.IsActive() || GameClient()->m_GameConsole.IsActive() || GameClient()->m_HudEditor.IsActive())
		return false;
	// 原生选择器打开时归它（它的玩家列表、视角按钮与光标都只读 m_SelectorMouse）
	return !m_Active && !GameClient()->m_Chat.IsActive() && m_ReplayUi.PanelOpen();
}

bool CSpectator::OnCursorMove(float x, float y, IInput::ECursorType CursorType)
{
	const bool ViewMode = GameClient()->ReplaySessionStatus().ViewMode();
	const bool GhostFreeCamera = GhostFreeCameraCanPan();
	if(ViewMode && (GameClient()->m_Menus.IsActive() || GameClient()->m_GameConsole.IsActive() || GameClient()->m_Chat.IsActive()))
		return false;
	if(!m_Active && !GhostFreeCamera && !PlaybackControlsActive() && !(ViewMode && GameClient()->m_Menus.OnlineReplayPopupActive()))
		return false;

	// 镜头平移要用原始增量：ConvertMouseMove 换算的是菜单/UI 灵敏度（默认 200%），
	// 拿它推镜头会明显偏快；UI 光标与选择器光标才需要那套换算。
	const float RawX = x;
	const float RawY = y;
	Ui()->ConvertMouseMove(&x, &y, CursorType);

	if(ViewMode)
	{
		// 选择器打开：只驱动选择器，一个光标、一套命中判定
		if(m_Active)
		{
			m_SelectorMouse += vec2(x, y);
			return true;
		}

		// 控制面板显示：鼠标归面板，此时不平移镜头（否则点按钮的同时镜头也在动）
		if(PlaybackControlsActive() || GameClient()->m_Menus.OnlineReplayPopupActive())
		{
			Ui()->OnCursorMove(x, y);
			return true;
		}

		// 面板隐藏 + 自由视角：鼠标是镜头控制器（用原始增量，不套菜单灵敏度）
		if(GhostFreeCamera)
		{
			GameClient()->m_RankGhost.ViewFreeCameraPan(RawX, RawY);
			return true;
		}
		return false;
	}

	m_SelectorMouse += vec2(x, y);
	return true;
}

bool CSpectator::OnInput(const IInput::CEvent &Event)
{
	if(IsActive() && Event.m_Flags & IInput::FLAG_PRESS && Event.m_Key == KEY_ESCAPE)
	{
		m_SelectedSpectatorId = NO_SELECTION;
		m_Active = false;
		return true;
	}

	// 截图等组合键继续交给绑定系统。
	if((Event.m_Flags & (IInput::FLAG_PRESS | IInput::FLAG_RELEASE)) && CBinds::IsReservedShortcutChord(CBinds::GetModifierMask(Input())))
		return false;

	// 控制卡显示时，点击卡外只负责收起卡；下一次点击才恢复成员点选，
	// 避免“想关面板”顺手切走了镜头。
	if(PlaybackControlsActive() && (Event.m_Flags & IInput::FLAG_PRESS) &&
		Event.m_Key >= KEY_MOUSE_1 && Event.m_Key <= KEY_MOUSE_3 &&
		!Ui()->IsPopupOpen() && !GameClient()->m_Menus.OnlineReplayPopupActive() &&
		!GameClient()->m_Menus.OnlineReplayPanelContains(Ui()->MousePos()))
	{
		CloseReplayPanel();
		return true;
	}

	if(!GameClient()->ReplaySessionStatus().ViewMode() && g_Config.m_ClSpectatorMouseclicks)
	{
		if(GameClient()->m_Snap.m_SpecInfo.m_Active && !IsActive() && !GameClient()->m_MultiView.IsActivated() &&
			!Ui()->IsPopupOpen() && !GameClient()->m_GameConsole.IsActive() && !GameClient()->m_Menus.IsActive())
		{
			if(Event.m_Flags & IInput::FLAG_PRESS && Event.m_Key == KEY_MOUSE_1)
			{
				if(GameClient()->m_Snap.m_SpecInfo.m_SpectatorId != SPEC_FREEVIEW)
					Spectate(SPEC_FREEVIEW);
				else
					SpectateClosest();
				return true;
			}
		}
	}

	if(!GameClient()->ReplaySessionStatus().ViewMode() && GameClient()->m_Camera.SpectatingPlayer() && GameClient()->m_Camera.CanUseAutoSpecCamera())
	{
		if(Event.m_Flags & IInput::FLAG_PRESS && Event.m_Key == KEY_MOUSE_2)
		{
			GameClient()->m_Camera.ResetAutoSpecCamera();
			return true;
		}
	}

	// 自由视角的旁观绑定优先；共用播放 HUD 同帧跳过此键，避免同时跳转时间轴。
	if((Event.m_Flags & IInput::FLAG_PRESS) && GameClient()->m_Menus.ClaimOnlineReplaySpectatorBind(Event.m_Key))
		return false;

	if(GameClient()->ReplaySessionStatus().ViewMode() && (Event.m_Flags & IInput::FLAG_PRESS) &&
		!GameClient()->m_PieMenu.IsActive() && !GameClient()->m_Menus.OnlineReplayPopupActive() &&
		CBinds::GetModifierMask(Input()) == KeyModifier::NONE && GameClient()->m_Menus.PlaybackShortcutsActive(true) &&
		m_ReplayUi.HandlePanelKey(Event.m_Key, Event.m_Flags & IInput::FLAG_REPEAT))
		return true;

	// QmClient：查看模式下鼠标归 UI 光标时吞掉鼠标键，点击控制条不再误触发射击/钩爪。
	// 滚轮若绑定成回放缩放（zoom+/zoom-），交给绑定层；否则仍由 UI/播放 HUD 处理。
	if(PlaybackControlsActive() || (GameClient()->ReplaySessionStatus().ViewMode() && GameClient()->m_Menus.OnlineReplayPopupActive()))
	{
		const bool Wheel = Event.m_Key == KEY_MOUSE_WHEEL_UP || Event.m_Key == KEY_MOUSE_WHEEL_DOWN;
		if(Wheel)
		{
			const int KeyModifierMask = CBinds::GetModifierMaskOfKey(Event.m_Key);
			const int Mask = CBinds::GetModifierMask(Input()) & ~KeyModifierMask;
			const char *pBind = GameClient()->m_Binds.Get(Event.m_Key, Mask);
			if(pBind[0] == '\0' && CBinds::AllowsUnmodifiedFallback(Event.m_Key, Mask))
				pBind = GameClient()->m_Binds.Get(Event.m_Key, KeyModifier::NONE);
			bool ZoomBind = false;
			ForEachTopLevelBindCommand(pBind, [&](const char *pCommand) { ZoomBind |= IsReplayZoomCommand(pCommand); });
			if(ZoomBind)
				return false;
		}
		const bool Consumed = Ui()->OnInput(Event);
		if(Consumed || (Event.m_Key >= KEY_MOUSE_1 && Event.m_Key <= KEY_MOUSE_WHEEL_DOWN))
			return true;
	}

	// 查看模式：左键跟随离镜头中心最近的成员，对齐 demo/旁观的点选习惯。
	// 控制条、弹窗、选择器与菜单都优先处理鼠标，以上分支已提前返回。
	if(GameClient()->ReplaySessionStatus().ViewMode() && g_Config.m_ClSpectatorMouseclicks &&
		(Event.m_Flags & IInput::FLAG_PRESS) && Event.m_Key == KEY_MOUSE_1 &&
		!GameClient()->m_Menus.IsActive() && !GameClient()->m_GameConsole.IsActive() && !GameClient()->m_Chat.IsActive() &&
		// PieMenu 与 HudEditor 在组件顺序上排在 Spectator 之后：这里先返回 true
		// 会把落在它们面板上的点击吞掉，所以打开时同样不接管鼠标。
		!GameClient()->m_PieMenu.IsActive() && !GameClient()->m_HudEditor.IsActive() &&
		!Ui()->IsPopupOpen() && !GameClient()->m_Menus.OnlineReplayPopupActive() && !PlaybackControlsActive() && !m_Active)
	{
		// 与普通 demo/旁观一致：跟随视角下左键切回自由视角，自由视角下左键跟随最近成员。
		if(GameClient()->m_RankGhost.ViewCameraMode() == CRankGhost::EViewCameraMode::MEMBER)
		{
			GameClient()->m_RankGhost.ViewSetCameraMode(CRankGhost::EViewCameraMode::FREE);
			return true;
		}
		vec2 Center;
		if(GameClient()->m_RankGhost.ViewFreeCameraCenter(&Center) || GameClient()->m_RankGhost.ViewFocus(&Center))
		{
			int Closest = -1;
			float ClosestDistance = 0.0f;
			for(int Index = 0; Index < GameClient()->m_RankGhost.ViewMemberCount(); Index++)
			{
				vec2 Position;
				if(!GameClient()->m_RankGhost.ViewMemberPosition(Index, &Position))
					continue;
				const float MemberDistance = distance(Position, Center);
				if(Closest < 0 || MemberDistance < ClosestDistance)
				{
					Closest = Index;
					ClosestDistance = MemberDistance;
				}
			}
			if(Closest >= 0)
			{
				GameClient()->m_RankGhost.ViewSelectMember(Closest);
				GameClient()->m_RankGhost.ViewSetCameraMode(CRankGhost::EViewCameraMode::MEMBER);
				return true;
			}
		}
	}

	return false;
}

void CSpectator::OnRender()
{
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
	{
		m_TeleSearchPending = false;
		return;
	}

	const bool ViewModeActive = GameClient()->ReplaySessionStatus().ViewMode();
	if(!GameClient()->m_Snap.m_SpecInfo.m_Active && Client()->State() != IClient::STATE_DEMOPLAYBACK && !ViewModeActive)
	{
		OnRelease();
		return;
	}

	if(ViewModeActive && (GameClient()->m_Menus.IsActive() || GameClient()->m_GameConsole.IsActive() || GameClient()->m_Chat.IsActive() || GameClient()->m_Menus.OnlineReplayPopupActive()))
	{
		m_Active = false;
		m_SelectedSpectatorId = NO_SELECTION;
	}
	const auto SelectedId = [&]() {
		if(ViewModeActive)
		{
			using EMode = CRankGhost::EViewCameraMode;
			const EMode Mode = GameClient()->m_RankGhost.ViewCameraMode();
			return Mode == EMode::FREE ? (int)SPEC_FREEVIEW : Mode == EMode::ALL_MEMBERS ? (int)MULTI_VIEW :
												       GameClient()->m_RankGhost.ViewSelectedMember();
		}
		return Client()->State() == IClient::STATE_DEMOPLAYBACK ? GameClient()->m_DemoSpecId : GameClient()->m_Snap.m_SpecInfo.m_SpectatorId;
	};
	const auto MultiViewActive = [&]() { return ViewModeActive ? SelectedId() == MULTI_VIEW : GameClient()->m_MultiView.IsActivated(); };

	// QmClient：等自由视角状态真正生效后再设置位置，避免被跟随镜头覆盖查找目标。
	if(!ViewModeActive && m_TeleSearchPending)
	{
		const auto &SpecInfo = GameClient()->m_Snap.m_SpecInfo;
		if(!SpecInfo.m_Active || GameClient()->m_MultiView.IsActivated())
			m_TeleSearchPending = false;
		else if(SpecInfo.m_SpectatorId == SPEC_FREEVIEW && !SpecInfo.m_UsePosition)
		{
			GameClient()->m_Camera.SetViewWorld(m_TeleSearchPosition);
			m_TeleSearchPending = false;
		}
	}

	if(!ViewModeActive && !GameClient()->m_MultiView.IsActivated() && m_MultiViewActivateDelay != 0.0f)
	{
		if(m_MultiViewActivateDelay <= Client()->LocalTime())
		{
			m_MultiViewActivateDelay = 0.0f;
			GameClient()->m_MultiView.SetActivated(true);
		}
	}

	const bool ExtraAnimations = g_Config.m_QmUiMotionLevel > 0 && GameClient()->UiRuntimeV2()->Enabled();

	if(!m_Active)
	{
		// closing the spectator menu
		if(m_WasActive)
		{
			if(ViewModeActive && m_SelectedSpectatorId != NO_SELECTION)
			{
				if(!MultiViewActive() || m_SelectedSpectatorId < 0)
					Spectate(m_SelectedSpectatorId);
			}
			else if(m_SelectedSpectatorId != NO_SELECTION)
			{
				if(m_SelectedSpectatorId == MULTI_VIEW)
					GameClient()->m_MultiView.SetActivated(true);
				else if(m_SelectedSpectatorId == SPEC_FREEVIEW || m_SelectedSpectatorId == SPEC_FOLLOW)
					GameClient()->m_MultiView.SetActivated(false);

				if(!GameClient()->m_MultiView.IsActivated())
					Spectate(m_SelectedSpectatorId);

				if(GameClient()->m_MultiView.IsActivated() && in_range(m_SelectedSpectatorId, 0, MAX_CLIENTS - 1) &&
					GameClient()->m_Teams.Team(m_SelectedSpectatorId) != GameClient()->m_MultiView.Team())
				{
					GameClient()->m_MultiView.Reset();
					Spectate(m_SelectedSpectatorId);
					m_MultiViewActivateDelay = Client()->LocalTime() + 0.3f;
				}
			}
			m_WasActive = false;
		}
		if(!ExtraAnimations || !m_PresentationInitialized)
		{
			// 选择器收起；播放 HUD 由菜单组件统一绘制。
			return;
		}
	}

	const bool WantActive = m_Active;
	float PanelAlpha = WantActive ? 1.0f : 0.0f;
	float ContentAlpha = PanelAlpha;
	float PanelOffsetY = WantActive ? 0.0f : -10.0f;
	CUiV2AnimationRuntime *pAnimRuntime = ExtraAnimations ? &GameClient()->UiRuntimeV2()->AnimRuntime() : nullptr;
	static const uint64_t s_PanelNode = SpectatorPresentationNodeKey("panel");
	if(pAnimRuntime != nullptr)
	{
		if(!m_PresentationInitialized)
		{
			SetUiPresentationStateValue(*pAnimRuntime, s_PanelNode, EUiAnimProperty::ALPHA, 0.0f);
			SetUiPresentationStateValue(*pAnimRuntime, s_PanelNode, EUiAnimProperty::COLOR_A, 0.0f);
			SetUiPresentationStateValue(*pAnimRuntime, s_PanelNode, EUiAnimProperty::POS_Y, -10.0f);
			m_PresentationInitialized = true;
		}
		const SUiSpringConfig Spring = SpectatorPresentationSpring();
		PanelAlpha = std::clamp(ResolveUiPresentationStateValue(*pAnimRuntime, s_PanelNode, EUiAnimProperty::ALPHA, WantActive ? 1.0f : 0.0f, Spring, 3, 0.004f), 0.0f, 1.0f);
		ContentAlpha = std::clamp(ResolveUiPresentationStateValue(*pAnimRuntime, s_PanelNode, EUiAnimProperty::COLOR_A, WantActive ? 1.0f : 0.0f, SpectatorContentSpring(WantActive), 3, 0.004f), 0.0f, 1.0f);
		PanelOffsetY = ResolveUiPresentationStateValue(*pAnimRuntime, s_PanelNode, EUiAnimProperty::POS_Y, WantActive ? 0.0f : -10.0f, Spring, 3, 0.01f);
		if(!WantActive && PanelAlpha <= 0.01f && !pAnimRuntime->HasActiveAnimation(s_PanelNode, EUiAnimProperty::ALPHA))
		{
			// 完全收起后无需每帧续期三个目标。位移或内容仍在收尾时保留中途反向打开的状态。
			if(PanelAlpha == 0.0f && ContentAlpha == 0.0f && PanelOffsetY == -10.0f &&
				!pAnimRuntime->HasActiveAnimation(s_PanelNode, EUiAnimProperty::COLOR_A) &&
				!pAnimRuntime->HasActiveAnimation(s_PanelNode, EUiAnimProperty::POS_Y))
				m_PresentationInitialized = false;
			return;
		}
	}

	if(WantActive)
	{
		m_WasActive = true;
		m_SelectedSpectatorId = NO_SELECTION;
	}

	using qm_spectator_friends::SDisplayPlayer;
	const auto LabelScope = scoreboard_score::SLabelScope::Current(*GameClient(), g_Config.m_QmStreamerFilterWords != 0);
	m_ServerRows.Update(GameClient()->Scene(), LabelScope.m_VisibilityRevision, g_Config.m_ClDummy, g_Config.m_QmSpectatorFriendsFirst != 0,
		GameClient()->m_Snap.m_apInfoByDDTeamName, GameClient()->m_Teams, GameClient()->m_aClients);
	const int GhostStartOrder = m_ServerRows.Count();
	const int FriendCount = m_ServerRows.FriendCount();
	const int GhostCount = std::min(GameClient()->m_RankGhost.LoadedGhostCount(), (int)CGhost::MAX_ACTIVE_GHOSTS - GhostStartOrder);
	const int DisplayCount = GhostStartOrder + GhostCount;
	if(DisplayCount > 0 && !m_pSelectorCache)
		m_pSelectorCache = std::make_unique<SSelectorCache>();
	const uint64_t LanguageRevision = g_Localization.Revision();
	const auto TeamLabel = [&](int Id) {
		return m_pSelectorCache->m_Labels.Team(Id, LanguageRevision, [Id](char (&aTeam)[32]) {
			str_format(aTeam, sizeof(aTeam), Localize("Team %d"), Id);
		});
	};
	const auto FriendColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMessageFriendColor));
	const auto FriendHeartColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMessageFriendHeartColor));
	const auto ClanColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClSameClanColor));
	SDisplayPlayer aGhostRows[CGhost::MAX_ACTIVE_GHOSTS];
	for(int i = 0; i < GhostCount; ++i)
	{
		int Team = TEAM_FLOCK;
		const bool HasTeam = GameClient()->m_RankGhost.ViewMemberTeam(i, &Team);
		aGhostRows[i] = {i, Team, false, HasTeam, true};
	}
	const auto RowAt = [&](int Index) -> const SDisplayPlayer & {
		return Index < GhostStartOrder ? m_ServerRows[Index] : aGhostRows[Index - GhostStartOrder];
	};

	// draw background
	constexpr float Height = qm_spectator_layout::SELECTOR_SCREEN_HEIGHT;
	const float Width = Height * Graphics()->ScreenAspect();
	const auto Density = qm_spectator_layout::Density(DisplayCount);
	float ObjWidth = Density.m_HalfWidth;
	float FontSize = Density.m_FontSize;
	float BigFontSize = 20.0f;
	float LineHeight = Density.m_RowHeight;
	float TeeSizeMod = Density.m_TeeSizeMod;
	float RoundRadius = Density.m_Radius;
	bool MultiViewSelected = false;
	const int PerLine = Density.m_RowsPerColumn;
	float BoxMove = Density.m_BoxMove;
	float BoxOffset = Density.m_BoxOffset;

	// 手机：这套选择器按桌面鼠标密度调过，手机上字小、Tee 小、行也点不准。
	// 整块等比放大（行距、字号、Tee、列宽、行点击框、面板高度一起放大），
	// 列数与每列行数保持桌面同一套规则，只改变大小，不改变排布。
	const float LayoutScale = QmUiMobilePlatform() ? 1.35f : 1.0f;
	const float StartY = qm_spectator_layout::PlayerListStart(LayoutScale);
	if(LayoutScale != 1.0f)
	{
		LineHeight *= LayoutScale;
		FontSize *= LayoutScale;
		BigFontSize *= LayoutScale;
		TeeSizeMod *= LayoutScale;
		RoundRadius *= LayoutScale;
		BoxMove *= LayoutScale;
		BoxOffset *= LayoutScale;
		ObjWidth *= LayoutScale;
	}
	const float ColumnStep = 290.0f * LayoutScale;
	const float RowWidth = 270.0f * LayoutScale;
	const float RowHitInset = 10.0f * LayoutScale;
	const float TeeOffsetX = 20.0f * LayoutScale;
	const float NameOffsetX = 50.0f * LayoutScale;

	const vec2 ScreenSize = vec2(Width, Height);
	const float CenterX = Width / 2.0f;
	const vec2 ScreenCenter = vec2(CenterX, Height / 2.0f + PanelOffsetY);
	// 分组标题高度也随行高走：上限跟着 LayoutScale 放大，否则手机上标题永远卡在 15。
	const float TitleHeight = std::clamp(LineHeight * 0.5f, 12.0f * LayoutScale, 15.0f * LayoutScale);
	const float TitleFontSize = TitleHeight * 0.8f;
	const float TitleBlockHeight = qm_spectator_layout::GroupTitle(vec2(0.0f, 0.0f), RowWidth - BoxOffset, TitleHeight, LayoutScale).m_Height;
	const int NormalPlayerCount = GhostStartOrder;
	const float NormalColumnHeight = qm_spectator_friends::MaxColumnHeight(NormalPlayerCount, FriendCount, PerLine, LineHeight, TitleBlockHeight);
	const float GhostColumnHeight = GhostCount > 0 ? TitleBlockHeight + std::min(GhostCount, PerLine) * LineHeight : 0.0f;
	const float PlayersBottom = StartY + BoxMove + std::max(NormalColumnHeight, GhostColumnHeight);
	if(!ViewModeActive && !m_TeleGrid)
		m_TeleGrid.emplace().Load(Collision()->TeleLayer(), Collision()->GetWidth(), Collision()->GetHeight());
	const int TeleCount = ViewModeActive ? 0 : m_TeleGrid->Count();
	// 影子成员独占新列，可能需要把面板横向撑宽到 3 列甚至更多；只按人数算 Density
	// 会让新增的列超出背景与鼠标可移动区域。
	const int NormalColumns = NormalPlayerCount > 0 ? (NormalPlayerCount + PerLine - 1) / PerLine : 0;
	const int GhostColumns = GhostCount > 0 ? (GhostCount + PerLine - 1) / PerLine : 0;
	const int ColumnCount = std::max(1, NormalColumns + GhostColumns);
	// 额外留 10 单位（双侧共 20）让最后一列右边缘落在面板 20 的鼠标内边距内，
	// 否则影子列表最右 20px 看得到却点不到。
	const float RequiredHalfWidth = 0.5f * (RowWidth + 25.0f * LayoutScale + (ColumnCount - 1) * ColumnStep) + 10.0f * LayoutScale;
	ObjWidth = std::max(ObjWidth, RequiredHalfWidth);
	const auto SelectorLayout = qm_spectator_layout::Build(ScreenCenter, ObjWidth, TeleCount, PlayersBottom, LayoutScale);
	const CUIRect &SpectatorRect = SelectorLayout.m_Panel;
	const CUIRect &SpectatorMouseRect = SelectorLayout.m_Mouse;
	const float ContentY = SelectorLayout.m_ContentCenter.y;

	const bool WasTouchPressed = m_TouchState.m_AnyPressed;
	if(WantActive)
		Ui()->UpdateTouchState(m_TouchState);
	if(WantActive && (m_TouchState.m_AnyPressed || m_TouchState.m_TapReleased))
	{
		const vec2 TouchPos = qm_spectator_layout::TouchPosition(m_TouchState.m_PrimaryPosition, ScreenSize, ScreenCenter);
		if(m_TouchState.m_TapReleased && !SpectatorRect.Inside(ScreenCenter + TouchPos))
		{
			OnRelease();
			return;
		}
		if(SpectatorMouseRect.Inside(ScreenCenter + TouchPos))
		{
			m_SelectorMouse = TouchPos;
		}
	}
	else if(WantActive && WasTouchPressed)
	{
		const vec2 TouchPos = qm_spectator_layout::TouchPosition(m_TouchState.m_PrimaryPosition, ScreenSize, ScreenCenter);
		if(!SpectatorRect.Inside(ScreenCenter + TouchPos))
		{
			OnRelease();
			return;
		}
	}

	Graphics()->MapScreen(0, 0, Width, Height);

	// 圆角跟面板一起放大：手机上面板本身就放大了一圈，20 单位看着几乎是直角。
	const float PanelRadius = QmUiMobilePlatform() ? ui_token::radius::CARD * 2.0f : 20.0f;
	Ui()->RenderGaussianBlur(SpectatorRect, PanelAlpha, IGraphics::CORNER_ALL, PanelRadius);
	SpectatorRect.Draw(ColorRGBA(0.0f, 0.0f, 0.0f, 0.3f * PanelAlpha), IGraphics::CORNER_ALL, PanelRadius);

	// clamp mouse position to selector area
	m_SelectorMouse = qm_spectator_layout::ClampMouse(SelectorLayout, ScreenCenter, m_SelectorMouse);
	const vec2 Mouse = ScreenCenter + m_SelectorMouse;

	const bool TouchTap = WantActive && Ui()->DirectTouchInput() && m_TouchState.m_TapReleased;
	const bool TouchInside = SpectatorMouseRect.Inside(m_TouchState.m_PrimaryPosition * ScreenSize);
	const bool MousePressed = WantActive && (Input()->KeyPress(KEY_MOUSE_1) ||
							(Ui()->DirectTouchInput() ? TouchTap && TouchInside : m_TouchState.m_PrimaryPressed));
	bool CloseTouchSelection = false;

	const CUIRect FreeViewRect = qm_spectator_layout::ViewTab(SelectorLayout, 0, LayoutScale);
	const CUIRect MultiViewRect = qm_spectator_layout::ViewTab(SelectorLayout, 1, LayoutScale);
	const CUIRect FollowRect = qm_spectator_layout::ViewTab(SelectorLayout, 2, LayoutScale);

	// draw selections
	if(SelectedId() == SPEC_FREEVIEW)
	{
		{
			SRoundedSurfaceParams SpectatorTabSurface;
			SpectatorTabSurface.m_Radius = 20.0f;
			SpectatorTabSurface.m_Corners = IGraphics::CORNER_ALL;
			DrawRoundedSurface(Ui(), FreeViewRect, ColorRGBA(1.0f, 1.0f, 1.0f, 0.25f * ContentAlpha), ColorRGBA(), SpectatorTabSurface);
		}
	}

	if(MultiViewActive())
	{
		{
			SRoundedSurfaceParams SpectatorTabSurface;
			SpectatorTabSurface.m_Radius = 20.0f;
			SpectatorTabSurface.m_Corners = IGraphics::CORNER_ALL;
			DrawRoundedSurface(Ui(), MultiViewRect, ColorRGBA(1.0f, 1.0f, 1.0f, 0.25f * ContentAlpha), ColorRGBA(), SpectatorTabSurface);
		}
	}

	if((ViewModeActive || (Client()->State() == IClient::STATE_DEMOPLAYBACK && GameClient()->m_Snap.m_LocalClientId >= 0)) && (ViewModeActive ? SelectedId() == 0 : GameClient()->m_DemoSpecId == SPEC_FOLLOW))
	{
		{
			SRoundedSurfaceParams SpectatorTabSurface;
			SpectatorTabSurface.m_Radius = 20.0f;
			SpectatorTabSurface.m_Corners = IGraphics::CORNER_ALL;
			DrawRoundedSurface(Ui(), FollowRect, ColorRGBA(1.0f, 1.0f, 1.0f, 0.25f * ContentAlpha), ColorRGBA(), SpectatorTabSurface);
		}
	}

	bool FreeViewSelected = false;
	if(WantActive && FreeViewRect.Inside(Mouse))
	{
		m_SelectedSpectatorId = SPEC_FREEVIEW;
		FreeViewSelected = true;
		if(MousePressed)
		{
			if(!ViewModeActive)
				GameClient()->m_MultiView.SetActivated(false);
			Spectate(m_SelectedSpectatorId);
			CloseTouchSelection = TouchTap;
		}
	}
	const auto DrawText = [&](const ColorRGBA &Color, auto &&Draw) {
		FadeSpectatorText(*Ui(), TextRender(), Color, ContentAlpha, Draw);
	};

	DrawText(ColorRGBA(1.0f, 1.0f, 1.0f, FreeViewSelected ? 1.0f : 0.5f), [&] {
		Ui()->DoLabel(&FreeViewRect, Localize("Free-View"), BigFontSize, TEXTALIGN_MC);
	});

	if(WantActive && MultiViewRect.Inside(Mouse))
	{
		m_SelectedSpectatorId = MULTI_VIEW;
		MultiViewSelected = true;
		if(MousePressed)
		{
			if(ViewModeActive)
				Spectate(MULTI_VIEW);
			else
				GameClient()->m_MultiView.SetActivated(true);
		}
	}
	DrawText(ColorRGBA(1.0f, 1.0f, 1.0f, MultiViewSelected ? 1.0f : 0.5f), [&] {
		Ui()->DoLabel(&MultiViewRect, Localize("Multi-View"), BigFontSize, TEXTALIGN_MC);
	});

	if((ViewModeActive || (Client()->State() == IClient::STATE_DEMOPLAYBACK && GameClient()->m_Snap.m_LocalClientId >= 0)))
	{
		bool FollowSelected = false;
		if(WantActive && FollowRect.Inside(Mouse))
		{
			m_SelectedSpectatorId = SPEC_FOLLOW;
			FollowSelected = true;
			if(MousePressed)
			{
				if(!ViewModeActive)
					GameClient()->m_MultiView.SetActivated(false);
				Spectate(m_SelectedSpectatorId);
				CloseTouchSelection = TouchTap;
			}
		}
		DrawText(ColorRGBA(1.0f, 1.0f, 1.0f, FollowSelected ? 1.0f : 0.5f), [&] {
			Ui()->DoLabel(&FollowRect, Localize("Follow"), BigFontSize, TEXTALIGN_MC);
		});
	}

	float x = -(ObjWidth - 35.0f * LayoutScale), y = StartY;

	const auto DrawGroupTitle = [&](const char *pTitle, const ColorRGBA &TitleColor) {
		const auto TitleLayout = qm_spectator_layout::GroupTitle(vec2(CenterX + x - RowHitInset + BoxOffset, ContentY + y + BoxMove), RowWidth - BoxOffset, TitleHeight, LayoutScale);
		DrawText(TitleColor, [&] {
			Ui()->DoLabel(&TitleLayout.m_Label, pTitle, TitleFontSize, TEXTALIGN_ML);
		});
		Graphics()->DrawRect(TitleLayout.m_Divider.x, TitleLayout.m_Divider.y, TitleLayout.m_Divider.w, TitleLayout.m_Divider.h,
			ColorRGBA(1.0f, 1.0f, 1.0f, 0.25f * ContentAlpha), IGraphics::CORNER_NONE, 0.0f);
		TextRender()->TextColor(1.0f, 1.0f, 1.0f, 1.0f);
		y += TitleLayout.m_Height;
	};

	int TeamBandEnd = 0;
	CUIRect TeamBand{};
	const float BandRadius = std::min(RoundRadius, LineHeight * 0.5f);
	const auto TeamAt = [&](int Row) { return RowAt(Row).m_DDTeam; };
	int ColumnRow = 0;
	std::optional<CTeeRenderInfo> MissingSkin;
	for(int i = 0; i < DisplayCount; ++i)
	{
		// 影子成员从独立列开始，不与任何服务器玩家的队伍色带连在一起。
		if(GhostCount > 0 && i == GhostStartOrder && i > 0)
		{
			x += ColumnStep;
			y = StartY;
			ColumnRow = 0;
		}
		else if(ColumnRow >= PerLine)
		{
			x += ColumnStep;
			y = StartY;
			ColumnRow = 0;
		}

		if(FriendCount > 0 && i == 0)
			DrawGroupTitle(Localize("Friends"), FriendColor);
		else if(FriendCount > 0 && FriendCount < GhostStartOrder && i == FriendCount)
			DrawGroupTitle(Localize("Others"), ColorRGBA(1.0f, 1.0f, 1.0f, 0.85f));
		if(GhostCount > 0 && i == GhostStartOrder)
			DrawGroupTitle(Localize("Ghost"), ColorRGBA(0.85f, 0.9f, 1.0f, 0.75f));

		const SDisplayPlayer *pInfo = &RowAt(i);
		const int DDTeam = pInfo->m_DDTeam;
		const bool IsGhost = pInfo->m_IsGhost;
		const CUIRect RowRect{CenterX + x - RowHitInset + BoxOffset, ContentY + y + BoxMove, RowWidth - BoxOffset, LineHeight};

		const bool StartsTeamBand = DDTeam != TEAM_FLOCK && i >= TeamBandEnd;
		if(StartsTeamBand)
		{
			int GroupEnd = std::min(DisplayCount, i + PerLine - ColumnRow);
			if(i < FriendCount)
				GroupEnd = std::min(GroupEnd, FriendCount);
			if(i < GhostStartOrder)
				GroupEnd = std::min(GroupEnd, GhostStartOrder);
			TeamBandEnd = qm_spectator_layout::TeamBandEnd(i, GroupEnd, TeamAt);

			// 整段共用一个表面，队内行之间不再叠加两道抗锯齿边缘。
			const ColorRGBA Color = GameClient()->GetDDTeamColor(DDTeam).WithAlpha(0.5f * ContentAlpha);
			TeamBand = RowRect;
			TeamBand.h *= TeamBandEnd - i;
			DrawRoundedSurface(Ui(), TeamBand, Color, ColorRGBA(), BandRadius);
		}

		const bool CanSelectRow = IsGhost ? ViewModeActive : !ViewModeActive;
		const bool RowHovered = WantActive && RowRect.Inside(Mouse);
		if(CanSelectRow && (SelectedId() == pInfo->m_Id || RowHovered))
		{
			const ColorRGBA Highlight(1.0f, 1.0f, 1.0f, 0.25f * ContentAlpha);
			if(DDTeam == TEAM_FLOCK)
				DrawRoundedSurface(Ui(), RowRect, Highlight, ColorRGBA(), BandRadius);
			else
			{
				// 裁出队伍色带的当前行，两层共用外轮廓和像素对齐。
				const float ClipScale = Ui()->Screen()->h / Height;
				const CUIRect Clip{RowRect.x * ClipScale, RowRect.y * ClipScale, RowRect.w * ClipScale, RowRect.h * ClipScale};
				Ui()->ClipEnable(&Clip);
				DrawRoundedSurface(Ui(), TeamBand, Highlight, ColorRGBA(), BandRadius);
				Ui()->ClipDisable();
			}
		}

		bool PlayerSelected = false;
		if(RowHovered)
		{
			if(CanSelectRow)
			{
				m_SelectedSpectatorId = pInfo->m_Id;
				PlayerSelected = true;
			}
			if(MousePressed && CanSelectRow)
			{
				if(ViewModeActive)
				{
					if(MultiViewActive())
						GameClient()->m_RankGhost.ViewToggleMultiMember(m_SelectedSpectatorId);
					else
					{
						Spectate(m_SelectedSpectatorId);
						CloseTouchSelection = TouchTap;
					}
				}
				else if(GameClient()->m_MultiView.IsActivated())
				{
					if(GameClient()->m_MultiView.Team() == DDTeam)
					{
						GameClient()->m_MultiView.ToggleView(m_SelectedSpectatorId);
						if(!GameClient()->m_MultiView.IsViewed(GameClient()->m_Snap.m_SpecInfo.m_SpectatorId))
						{
							int NewClientId = GameClient()->m_MultiView.FindFirstViewed();
							if(NewClientId < MAX_CLIENTS && NewClientId >= 0)
							{
								GameClient()->m_MultiView.ClearView(NewClientId);
								GameClient()->m_MultiView.ViewPlayer(NewClientId);
								Spectate(NewClientId);
							}
						}
					}
					else
					{
						GameClient()->m_MultiView.Reset();
						Spectate(m_SelectedSpectatorId);
						m_MultiViewActivateDelay = Client()->LocalTime() + 0.3f;
					}
				}
				else
				{
					Spectate(m_SelectedSpectatorId);
					CloseTouchSelection = TouchTap;
				}
			}
		}
		float TeeAlpha;
		float NameAlpha;
		if(!IsGhost && QmSpectatorSelection::ShouldDimDemoPlayer(Client()->State() == IClient::STATE_DEMOPLAYBACK, ViewModeActive, [&] {
			   return GameClient()->m_Snap.m_aCharacters[pInfo->m_Id].m_Active;
		   }))
		{
			NameAlpha = 0.25f;
			TeeAlpha = 0.5f;
		}
		else
		{
			NameAlpha = PlayerSelected ? 1.0f : 0.5f;
			TeeAlpha = 1.0f;
		}
		TeeAlpha *= ContentAlpha;
		CTextCursor NameCursor;
		NameCursor.SetPosition(vec2(CenterX + x + NameOffsetX, RowRect.y + (LineHeight - FontSize) / 2.f));
		NameCursor.m_FontSize = FontSize;
		NameCursor.m_Flags |= TEXTFLAG_ELLIPSIS_AT_END;
		NameCursor.m_LineWidth = 180.0f * LayoutScale;
		if(StartsTeamBand && !IsGhost)
		{
			const char *pTeam = TeamLabel(DDTeam);
			const float LabelSize = FontSize * 0.7f;
			const float LabelWidth = TextRender()->TextWidth(LabelSize, pTeam);
			const float Right = CenterX + x + NameOffsetX + NameCursor.m_LineWidth;
			NameCursor.m_LineWidth = std::max(1.0f, NameCursor.m_LineWidth - LabelWidth - ui_token::spacing::XS * LayoutScale);
			DrawText(ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f), [&] {
				TextRender()->Text(Right - LabelWidth, RowRect.y + (LineHeight - LabelSize) * 0.5f, LabelSize, pTeam);
			});
		}
		const int ClientId = pInfo->m_Id;
		const bool IsFriend = pInfo->m_Friend;
		char aGhostName[MAX_NAME_LENGTH];
		const char *pName;
		const char *pClientId = nullptr;
		bool IsSameClan = false;
		if(IsGhost)
		{
			aGhostName[0] = '\0';
			GameClient()->m_RankGhost.ViewMemberName(ClientId, aGhostName, sizeof(aGhostName));
			pName = aGhostName;
		}
		else
		{
			auto &Player = m_pSelectorCache->m_Labels.Player(*GameClient(), ClientId, LabelScope);
			pName = Player.m_Label.m_aName;
			if(g_Config.m_ClShowIds && !ViewModeActive && !Player.m_Label.m_Hidden)
			{
				pClientId = Player.Id(GameClient()->m_Snap.m_HighestClientId, [&](char (&aId)[16]) {
					GameClient()->FormatClientId(ClientId, aId, EClientIdFormat::INDENT_AUTO);
				});
			}
			const int LocalClientId = GameClient()->m_aLocalIds[g_Config.m_ClDummy];
			IsSameClan = Player.m_Label.m_aClan[0] != '\0' && LocalClientId >= 0 &&
				     str_comp(Player.m_Label.m_aClan, GameClient()->m_aClients[LocalClientId].m_aClan) == 0;
		}

		ColorRGBA NameColor;
		if(!ViewModeActive && !IsGhost && GameClient()->IsLocalClientId(ClientId))
		{
			const float Time = Client()->GlobalTime();
			const float Hue = std::fmod(Time * 0.15f, 1.0f);
			NameColor = color_cast<ColorRGBA>(ColorHSLA(Hue, 0.7f, 0.65f, 1.0f));
		}
		else if(IsFriend)
		{
			NameColor = FriendColor;
		}
		else if(IsSameClan)
		{
			NameColor = ClanColor;
		}
		else
		{
			NameColor = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
		}
		NameColor.a *= NameAlpha;
		DrawText(NameColor, [&] {
			if(pClientId)
				TextRender()->TextEx(&NameCursor, pClientId);
			TextRender()->TextEx(&NameCursor, pName);
		});
		if(IsGhost && pInfo->m_HasTeam)
		{
			const float TeamFontSize = std::max(7.0f, FontSize * 0.55f);
			// 压缩布局里两行会互相压住；这种尺寸只保留队伍底色，不硬塞小字。
			if(LineHeight >= FontSize + TeamFontSize + 2.0f * LayoutScale)
			{
				ColorRGBA TeamColor = DDTeam == TEAM_FLOCK ? ColorRGBA(0.85f, 0.85f, 0.85f, 1.0f) : GameClient()->GetDDTeamColor(DDTeam, 0.8f);
				TeamColor.a *= NameAlpha;
				DrawText(TeamColor, [&] {
					TextRender()->Text(CenterX + x + NameOffsetX, RowRect.y + LineHeight - TeamFontSize - 2.0f * LayoutScale, TeamFontSize, TeamLabel(DDTeam), -1.0f);
				});
			}
		}
		if(IsGhost && ViewModeActive)
		{
			if(GameClient()->m_RankGhost.ViewMultiMemberSelected(pInfo->m_Id))
			{
				DrawText(ColorRGBA(0.1f, 1.0f, 0.1f, PlayerSelected ? 1.0f : 0.5f), [&] {
					TextRender()->Text(CenterX + x + NameOffsetX + 180.0f * LayoutScale, RowRect.y + (LineHeight - FontSize) / 2.f, FontSize - 3, "⬤", 220.0f);
				});
			}
			else
			{
				DrawText(ColorRGBA(1.0f, 0.1f, 0.1f, PlayerSelected ? 1.0f : 0.5f), [&] {
					TextRender()->Text(CenterX + x + NameOffsetX + 180.0f * LayoutScale, RowRect.y + (LineHeight - FontSize) / 2.f, FontSize - 3, "◯", 220.0f);
				});
			}
		}
		else if(!IsGhost && !ViewModeActive && MultiViewActive())
		{
			if(GameClient()->m_MultiView.IsViewed(pInfo->m_Id))
			{
				DrawText(ColorRGBA(0.1f, 1.0f, 0.1f, PlayerSelected ? 1.0f : 0.5f), [&] {
					TextRender()->Text(CenterX + x + NameOffsetX + 180.0f * LayoutScale, RowRect.y + (LineHeight - FontSize) / 2.f, FontSize - 3, "⬤", 220.0f);
				});
			}
			else if(GameClient()->m_MultiView.Team() == DDTeam)
			{
				DrawText(ColorRGBA(1.0f, 0.1f, 0.1f, PlayerSelected ? 1.0f : 0.5f), [&] {
					TextRender()->Text(CenterX + x + NameOffsetX + 180.0f * LayoutScale, RowRect.y + (LineHeight - FontSize) / 2.f, FontSize - 3, "◯", 220.0f);
				});
			}
		}

		// flag
		if(!IsGhost && !ViewModeActive && GameClient()->m_Snap.m_pGameInfoObj && (GameClient()->m_Snap.m_pGameInfoObj->m_GameFlags & GAMEFLAG_FLAGS) &&
			GameClient()->m_Snap.m_pGameDataObj && (GameClient()->m_Snap.m_pGameDataObj->m_FlagCarrierRed == pInfo->m_Id || GameClient()->m_Snap.m_pGameDataObj->m_FlagCarrierBlue == pInfo->m_Id))
		{
			if(GameClient()->m_Snap.m_pGameDataObj->m_FlagCarrierBlue == pInfo->m_Id)
				Graphics()->TextureSet(GameClient()->m_GameSkin.m_SpriteFlagBlue);
			else
				Graphics()->TextureSet(GameClient()->m_GameSkin.m_SpriteFlagRed);

			Graphics()->QuadsBegin();
			Graphics()->QuadsSetSubset(1, 0, 0, 1);

			float Size = LineHeight;
			Graphics()->SetColor(1.0f, 1.0f, 1.0f, ContentAlpha);
			IGraphics::CQuadItem QuadItem(CenterX + x - LineHeight / 5.0f, ContentY + y - LineHeight / 3.0f, Size / 2.0f, Size);
			Graphics()->QuadsDrawTL(&QuadItem, 1);
			Graphics()->QuadsEnd();
			Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
		}

		const auto *pSkin = IsGhost ? GameClient()->m_RankGhost.ViewMemberRenderInfo(ClientId) :
					      &GameClient()->m_aClients[ClientId].m_RenderInfo;
		if(!pSkin && !MissingSkin)
			MissingSkin.emplace();
		STeeDrawInfo TeeInfo(pSkin ? *pSkin : *MissingSkin, !IsGhost && ClientId == GameClient()->m_Snap.m_LocalClientId);
		TeeInfo.m_Size *= TeeSizeMod;
		const float OffsetY = m_pSelectorCache->m_aTeeFits[i].Apply(TeeInfo, LineHeight);
		const vec2 Center(CenterX + x + TeeOffsetX, RowRect.y + LineHeight / 2.0f);
		RenderTools()->RenderTee(CAnimState::GetIdle(), TeeInfo, EMOTE_NORMAL, vec2(1.0f, 0.0f), Center + vec2(0.0f, OffsetY), TeeAlpha);

		float IconX = CenterX + x - TeeInfo.m_Size / 2.0f;
		const float IconY = RowRect.y + (LineHeight - FontSize) / 2.0f;
		const float IconSize = FontSize >= 10.0f ? FontSize - 2.0f : FontSize;
		if(IsFriend)
		{
			ColorRGBA FriendIconColor = FriendHeartColor;
			FriendIconColor.a *= NameAlpha;
			DrawText(FriendIconColor, [&] {
				DrawSolidFriendHeart(Ui(), IconX, IconY, IconSize);
			});
			IconX += IconSize - 2.0f;
		}

		if(IsSameClan)
		{
			ColorRGBA TeamIconColor = ClanColor;
			TeamIconColor.a *= NameAlpha * ContentAlpha;
			Ui()->DrawQmIconAt(IconX, IconY, IconSize, EQmIcon::USERS, FontIcons::FONT_ICON_USERS, TeamIconColor);
		}
		TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
		TextRender()->TextColor(1.0f, 1.0f, 1.0f, 1.0f);

		y += LineHeight;
		++ColumnRow;
	}
	TextRender()->TextColor(1.0f, 1.0f, 1.0f, 1.0f);

	if(TeleCount > 0)
		RenderTeleSearch(Mouse, SelectorLayout, ContentAlpha, MousePressed);
	// 手机是手指直接点，不画鼠标箭头；桌面上高亮框仍跟着光标走。
	if(!QmUiMobilePlatform())
		RenderTools()->RenderCursor(Mouse, 48.0f, ContentAlpha);
	if(CloseTouchSelection)
		OnRelease();
}

void CSpectator::FindTele(int Slot)
{
	if(!m_Active || (!GameClient()->m_Snap.m_SpecInfo.m_Active && Client()->State() != IClient::STATE_DEMOPLAYBACK))
		return;

	const int Width = Collision()->GetWidth();
	const int Index = m_TeleGrid->Select(Slot, Collision()->TeleLayer(), Width, Collision()->GetHeight());
	if(Index < 0)
		return;

	GameClient()->m_MultiView.SetActivated(false);
	m_MultiViewActivateDelay = 0.0f;
	Spectate(SPEC_FREEVIEW);
	m_SelectedSpectatorId = NO_SELECTION;
	m_TeleSearchPosition = vec2((Index % Width) * 32.0f + 16.0f, (Index / Width) * 32.0f + 16.0f);
	m_TeleSearchPending = true;
}

void CSpectator::RenderTeleSearch(vec2 Mouse, const qm_spectator_layout::SSelectorLayout &Layout, float Alpha, bool MousePressed)
{
	auto &Grid = *m_TeleGrid;
	const bool Paged = Grid.PageCount() > 1;
	if(MousePressed)
	{
		const int HoveredSlot = Layout.TeleSlotAt(Mouse);
		if(Paged && Layout.m_PreviousPage.Inside(Mouse))
			Grid.ChangePage(-1);
		else if(Paged && Layout.m_NextPage.Inside(Mouse))
			Grid.ChangePage(1);
		else if(Grid.NumberAt(HoveredSlot) != 0)
			FindTele(HoveredSlot);
	}

	const float FontSize = Layout.m_SearchRow.h;
	const float SmallSize = FontSize * ui_token::control::SUFFIX_RATIO;
	CUIRect Header = Layout.m_SearchRow;
	if(Paged)
	{
		CUIRect Page;
		Header.VSplitRight(TextRender()->TextWidth(SmallSize, Grid.PageLabel()) + ui_token::control::LabelControlGap(FontSize), &Header, &Page);
		TextRender()->TextColor(ui_token::color::TEXT_SECONDARY.WithMultipliedAlpha(Alpha));
		Ui()->DoLabel(&Page, Grid.PageLabel(), SmallSize, TEXTALIGN_MR);
	}
	const char *pTitle = Localize("Find CP");
	const float TitleWidth = std::min(Header.w * 0.5f, TextRender()->TextWidth(FontSize, pTitle) + ui_token::control::LabelControlGap(FontSize));
	CUIRect Title;
	Header.VSplitLeft(TitleWidth, &Title, &Header);
	SLabelProperties Props;
	Props.m_DisallowNewline = true;
	Props.m_MaxWidth = Title.w;
	TextRender()->TextColor(ui_token::color::TEXT_PRIMARY.WithMultipliedAlpha(Alpha));
	Ui()->DoLabel(&Title, pTitle, FontSize, TEXTALIGN_ML, Props);
	if(Grid.ShowCycleHint())
	{
		Props.m_MaxWidth = Header.w;
		TextRender()->TextColor(ui_token::color::TEXT_SECONDARY.WithMultipliedAlpha(Alpha));
		Ui()->DoLabel(&Header, Localize("Click again to find the next location."), SmallSize, TEXTALIGN_ML, Props);
	}

	// 观战选择器使用独立光标和坐标系，按钮沿用通用主题及悬停、选中反馈。
	const auto Theme = ResolveInputFallbackTheme();
	const ColorRGBA Surface = ResolveConfiguredControlSurface();
	struct SButtonColors
	{
		ColorRGBA m_Fill;
		ColorRGBA m_Border;
		ColorRGBA m_Text;
	};
	std::optional<SButtonColors> aColors[4];
	const auto Button = [&](const CUIRect &Rect, bool Selected) {
		const bool Hovered = m_Active && Rect.Inside(Mouse);
		auto &Colors = aColors[(Selected ? 2 : 0) + (Hovered ? 1 : 0)];
		if(!Colors)
		{
			const SUiButtonState State{true, Hovered, Hovered && MousePressed, Selected};
			const auto Style = ResolveUiButtonStyle(EUiButtonRole::SECONDARY, Surface, ui_token::color::SURFACE_BACKDROP, Theme, State);
			Colors = SButtonColors{Style.m_Fill.WithMultipliedAlpha(Alpha), Style.m_Border.WithMultipliedAlpha(Alpha), ResolveUiSurfaceForeground(Style.m_Fill).WithMultipliedAlpha(Alpha)};
		}
		DrawRoundedSurface(Ui(), Rect, Colors->m_Fill, Colors->m_Border, ResolveUiSurfaceRadius(Rect), 1.0f);
		return Colors->m_Text;
	};
	if(Paged)
	{
		const auto Arrow = [&](const CUIRect &Rect, EQmIcon Icon, const char *pFallback) {
			const float Size = ui_token::control::IconBox(FontSize);
			const vec2 Pos = Rect.Center() - vec2(Size, Size) * 0.5f;
			Ui()->DrawQmIconAt(Pos.x, Pos.y, Size, Icon, pFallback, Button(Rect, false));
		};
		Arrow(Layout.m_PreviousPage, EQmIcon::CHEVRON_LEFT, FontIcons::FONT_ICON_CHEVRON_LEFT);
		Arrow(Layout.m_NextPage, EQmIcon::CHEVRON_RIGHT, FontIcons::FONT_ICON_CHEVRON_RIGHT);
	}
	for(int Slot = 0; Slot < qm_spectator_tele::NUMBERS_PER_PAGE; ++Slot)
	{
		const int Number = Grid.NumberAt(Slot);
		if(Number == 0)
			break;
		const CUIRect &Cell = Layout.m_aTeleCells[Slot];
		TextRender()->TextColor(Button(Cell, Number == Grid.SelectedNumber()));
		Ui()->DoLabel(&Cell, Grid.LabelAt(Slot), FontSize, TEXTALIGN_MC);
	}
	TextRender()->TextColor(ui_token::color::TEXT_PRIMARY);
}

void CSpectator::OnReset()
{
	OnRelease();
	m_ServerRows.Reset();
	m_pSelectorCache.reset();
	m_TeleGrid.reset();
	m_ReplayUi.ClosePanel();
}

// 关闭菜单会释放输入，保留玩家选择的回放控制栏状态。
void CSpectator::OnRelease()
{
	m_WasActive = false;
	m_Active = false;
	m_PresentationInitialized = false;
	m_SelectedSpectatorId = NO_SELECTION;
	m_MultiViewActivateDelay = 0.0f;
	m_TouchState = {};
	m_TeleSearchPending = false;
	m_TeleSearchPosition = vec2(0.0f, 0.0f);
}

void CSpectator::Spectate(int SpectatorId)
{
	if(GameClient()->ReplaySessionStatus().ViewMode())
	{
		using EMode = CRankGhost::EViewCameraMode;
		if(SpectatorId == SPEC_FREEVIEW)
			GameClient()->m_RankGhost.ViewSetCameraMode(EMode::FREE);
		else if(SpectatorId == MULTI_VIEW)
			GameClient()->m_RankGhost.ViewSetCameraMode(EMode::ALL_MEMBERS);
		else if(SpectatorId == SPEC_FOLLOW)
			GameClient()->m_RankGhost.ViewSelectMember(0);
		else if(SpectatorId >= 0 && SpectatorId < GameClient()->m_RankGhost.ViewMemberCount())
			GameClient()->m_RankGhost.ViewSelectMember(SpectatorId);
		return;
	}
	if(SpectatorId != SPEC_FREEVIEW)
		m_TeleSearchPending = false;
	if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
	{
		// 合影预览没有真实的 demo 流，相机脱离角色的唯一入口就是「自由视角」。
		// 这里如果照旧夹到 SPEC_FOLLOW，玩家点了自由视角也只会跟随某个 Tee，
		// 鼠标永远推不动镜头。
		const int MinSpecId = Client()->PoseSessionActive() ? (int)SPEC_FREEVIEW : (int)SPEC_FOLLOW;
		GameClient()->m_DemoSpecId = std::clamp(SpectatorId, MinSpecId, MAX_CLIENTS - 1);
		// The tick must be rendered for the spectator mode to be updated, so we do it manually when demo playback is paused
		// TODO: https://github.com/ddnet/ddnet/issues/11681
		if(DemoPlayer()->BaseInfo()->m_Paused)
			GameClient()->m_Menus.DemoSeekTick(IDemoPlayer::TICK_CURRENT);
		return;
	}

	if(GameClient()->m_Snap.m_SpecInfo.m_SpectatorId == SpectatorId)
		return;

	if(Client()->IsSixup())
	{
		protocol7::CNetMsg_Cl_SetSpectatorMode Msg;
		if(SpectatorId == SPEC_FREEVIEW)
		{
			Msg.m_SpecMode = protocol7::SPEC_FREEVIEW;
			Msg.m_SpectatorId = -1;
		}
		else
		{
			Msg.m_SpecMode = protocol7::SPEC_PLAYER;
			Msg.m_SpectatorId = SpectatorId;
		}
		Client()->SendPackMsgActive(&Msg, MSGFLAG_VITAL, true);
		return;
	}
	CNetMsg_Cl_SetSpectatorMode Msg;
	Msg.m_SpectatorId = SpectatorId;
	Client()->SendPackMsgActive(&Msg, MSGFLAG_VITAL);
}

void CSpectator::SpectateClosest()
{
	if(GameClient()->ReplaySessionStatus().ViewMode())
	{
		QmSpectatorSelection::CClosest Closest(GameClient()->m_Camera.m_Center);
		for(int Index = 0; Index < GameClient()->m_RankGhost.ViewMemberCount(); ++Index)
		{
			vec2 Position;
			if((GameClient()->m_RankGhost.ViewCameraMode() == CRankGhost::EViewCameraMode::MEMBER && Index == GameClient()->m_RankGhost.ViewSelectedMember()) || !GameClient()->m_RankGhost.ViewMemberPosition(Index, &Position))
				continue;
			Closest.Consider(Index, Position);
		}
		if(Closest.SelectedId() >= 0)
			Spectate(Closest.SelectedId());
		return;
	}
	if(!CanChangeSpectatorId())
		return;

	const CGameClient::CSnapState &Snap = GameClient()->m_Snap;
	const int SpectatorId = Snap.m_SpecInfo.m_SpectatorId;
	const bool Demo = Client()->State() == IClient::STATE_DEMOPLAYBACK;
	QmSpectatorSelection::CClosest Closest(QmSpectatorSelection::SpectatorOrigin(Snap, GameClient()->m_Camera.m_Center));
	const auto &Scene = GameClient()->Scene();
	const auto &Characters = Scene.HasRelations() ? Scene.Characters() : CClientScene::CIds::All();
	for(const int ClientId : Characters)
	{
		if(ClientId == SpectatorId || !Snap.m_aCharacters[ClientId].m_Active || !Snap.m_apPlayerInfos[ClientId] || Snap.m_apPlayerInfos[ClientId]->m_Team == TEAM_SPECTATORS)
			continue;

		if(!Demo && ClientId == Snap.m_LocalClientId)
			continue;

		const CNetObj_Character &MaybeClosestCharacter = Snap.m_aCharacters[ClientId].m_Cur;
		Closest.Consider(ClientId, vec2(MaybeClosestCharacter.m_X, MaybeClosestCharacter.m_Y));
	}
	if(Closest.SelectedId() >= 0)
		Spectate(Closest.SelectedId());
}
