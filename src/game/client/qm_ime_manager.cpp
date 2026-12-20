// 请抬头享受阳光｜日子很好 我很我---------致咩子
/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "qm_ime_manager.h"

#include "QmUi/QmImeRenderState.h"
#include "QmUi/QmUiPerf.h"
#include "gameclient.h"
#include "lineinput.h"
#include "ui.h"

#include <engine/input.h>
#include <engine/shared/config.h>
#include <engine/shared/qm_ime_policy.h>

#include <utility>

bool CQmImeBlocker::HasTextFocus(CGameClient *pGameClient) const
{
	if(pGameClient == nullptr || CLineInput::GetActiveInput() == nullptr)
		return false;
	return QmImeHasLiveInputOwner(CLineInput::GetActiveInputPriority(),
		pGameClient->m_Menus.IsActive(), pGameClient->m_Chat.IsActive(), pGameClient->m_GameConsole.IsActive(),
		pGameClient->m_HudEditor.IsActive(), pGameClient->Ui()->IsPopupOpen());
}

bool CQmImeBlocker::IsGameplayOverlayActive(const CGameClient *pGameClient) const
{
	if(pGameClient == nullptr)
		return true;

	return pGameClient->m_KeyBinder.IsActive() ||
	       pGameClient->m_Spectator.IsActive() ||
	       pGameClient->m_BindWheel.IsActive() ||
	       pGameClient->m_Emoticon.IsActive() ||
	       pGameClient->m_PieMenu.IsActive();
}

bool CQmImeBlocker::WantsTextInput(CGameClient *pGameClient) const
{
	if(!HasTextFocus(pGameClient))
		return false;
	if(IsGameplayOverlayActive(pGameClient))
		return false;
	return true;
}

void CQmImeManager::Init(CGameClient *pGameClient)
{
	m_pGameClient = pGameClient;
	CLineInput::SetTextInputAutoManaged(true);
	Reset();
}

void CQmImeManager::Reset()
{
	if(m_TextInputSession.ClientOwnsInput() && m_pGameClient != nullptr && m_pGameClient->Input() != nullptr)
		m_pGameClient->Input()->StopTextInput();
	m_TextInputSession.ResetFocus();
	m_CandidatePopup.Reset();
}

void CQmImeManager::SetClientOwnership(bool OwnsInput)
{
	if(!m_TextInputSession.SetClientOwnership(OwnsInput))
		return;

	// 旧界面的输入框不能带着焦点和组合串进入新界面。
	if(CLineInput *pActiveInput = CLineInput::GetActiveInput())
		pActiveInput->Deactivate();
	if(m_pGameClient != nullptr && m_pGameClient->Input() != nullptr)
		m_pGameClient->Input()->StopTextInput();
	CLineInput::SetTextInputAutoManaged(OwnsInput);
	m_CandidatePopup.Reset();
}

void CQmImeManager::OnFrame()
{
	if(!m_TextInputSession.ClientOwnsInput())
		return;
	if(m_pGameClient == nullptr)
	{
		m_TextInputSession.ResetFocus();
		return;
	}

	IInput *pInput = m_pGameClient->Input();
	if(pInput == nullptr)
		return;

	// 先验证本帧输入框，再交接会话，最后绘制候选，防止旧候选跟到新输入框。
	CLineInput::ValidateActiveInputRenderedThisFrame();
	const bool Wanted = g_Config.m_QmImeAutoManage != 0 ? m_Blocker.WantsTextInput(m_pGameClient) : CLineInput::GetActiveInput() != nullptr;
	const CQmImeTextInputSession::EAction Action = m_TextInputSession.UpdateFocus(*pInput, Wanted ? CLineInput::GetActiveInput() : nullptr);
	if(Action != CQmImeTextInputSession::EAction::NONE)
		m_CandidatePopup.Reset();
	else if(!Wanted && (pInput->HasComposition() || pInput->GetCandidateCount() > 0))
	{
		pInput->StopTextInput();
	}
	RenderCandidatePopup();
}

std::optional<SQmImePopupState> CQmImeManager::BuildPopupState() const noexcept
{
	const IInput *pInput = m_pGameClient != nullptr ? m_pGameClient->Input() : nullptr;
	const bool Wanted = pInput != nullptr && (g_Config.m_QmImeAutoManage != 0 ? m_Blocker.WantsTextInput(m_pGameClient) : CLineInput::GetActiveInput() != nullptr);
	return QmImeBuildPopupState(pInput, Wanted, CLineInput::GetCompositionWindowPosition(), CLineInput::GetCompositionLineHeight());
}

void CQmImeManager::RenderCandidatePopup()
{
	if(!m_TextInputSession.ClientOwnsInput())
		return;
	const ITextRender::CScopedDrawCache SettingsText(*m_pGameClient->TextRender(), m_pGameClient->m_Menus.IsSettingsPageActive());
	CUiScopedGaussianBlur GaussianBlurScope(m_pGameClient->Ui());
	const EQmImeCandidateRenderAction RenderAction = QmImeComputeCandidateRenderAction(QmImeShouldRenderCustomCandidateUi(m_pGameClient->Input()->UsesNativeImeUi()), g_Config.m_QmNewIme);

	if(RenderAction == EQmImeCandidateRenderAction::VALIDATE_ONLY)
	{
		m_CandidatePopup.Reset();
		return;
	}

	if(RenderAction == EQmImeCandidateRenderAction::LEGACY)
	{
		m_CandidatePopup.Reset();
		CLineInput::RenderLegacyCandidates();
		return;
	}

	CUiRuntimeV2 &Runtime = *m_pGameClient->UiRuntimeV2();
	m_CandidatePopup.Render(*m_pGameClient->Ui(), Runtime.AnimRuntime(), Runtime.Tree(), BuildPopupState());
}

void CQmEditorIme::Reset()
{
	m_pOwner = nullptr;
	m_Popup.Reset();
	m_AnimRuntime.Reset();
	m_Tree.Reset();
}

void CQmEditorIme::OnFrame(CUi &Ui)
{
	const IInput &Input = *Ui.Input();
	auto Frame = QmImePrepareEditorFrame(Input, QmImeShouldRenderCustomCandidateUi(Input.UsesNativeImeUi()), g_Config.m_QmNewIme);
	if(m_pOwner != nullptr && m_pOwner != Frame.m_pOwner)
		Reset();

	if(Frame.m_Action == EQmImeCandidateRenderAction::LEGACY)
	{
		if(Input.GetCandidateCount() <= 0)
			return;
		const CQmImeScreenState ScreenState(*Ui.Graphics(), *Ui.TextRender());
		const CQmImeTextColorState ColorState(*Ui.TextRender());
		CLineInput::RenderLegacyCandidates();
		return;
	}
	if(!Frame.m_State || (m_pOwner == nullptr && !QmImeHasPopupContent(*Frame.m_State)))
		return;

	// 编辑器不运行游戏菜单的帧循环，单独推进候选栏，避免动画停在透明的首帧。
	m_pOwner = Frame.m_pOwner;
	m_AnimRuntime.Advance(QmUiRenderDeltaSeconds(Ui.Client()->RenderFrameTime()));
	SUiAnimCompleteEvent Completed;
	while(m_AnimRuntime.PollCompletedEvent(Completed))
	{
		// 候选栏只使用动画当前值，不保留已完成的轨道通知。
	}
	m_Tree.EndFrame(m_AnimRuntime);
	m_Tree.BeginFrame();
	const CUiScopedGaussianBlur GaussianBlurScope(&Ui);
	m_Popup.Render(Ui, m_AnimRuntime, m_Tree, std::move(Frame.m_State));
	if(!m_Popup.IsVisible())
		Reset();
}
