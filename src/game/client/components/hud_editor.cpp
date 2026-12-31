/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "hud_editor.h"

#include "jump_hint_utils.h"

#include <base/math.h>
#include <base/system.h>

#include <engine/graphics.h>
#include <engine/keys.h>
#include <engine/shared/config.h>

#include <game/client/QmUi/UiSurface.h>
#include <game/client/components/controls.h>
#include <game/client/components/qmclient/mobile_touch_rules.h>
#include <game/client/components/qmclient/snap_guides.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

#include <algorithm>
#include <cmath>

namespace
{
	constexpr float EPSILON = QmHudEditor::EPSILON;
	constexpr float HUD_EDITOR_EDGE_COINCIDENCE_DISTANCE = QmHudEditor::EDGE_COINCIDENCE_DISTANCE;
	static_assert(sizeof(g_Config.m_QmJumpHintText) == QmHudEditor::JUMP_HINT_TEXT_SIZE);

	float Clamp01(float Value)
	{
		return std::clamp(Value, 0.0f, 1.0f);
	}

}

CHudEditor::CHudEditor()
{
	ResetRuntimeState();
}

void CHudEditor::ApplyPanel(const char *pName, CUIRect &Panel, float &PanelScale, vec2 Extent) const
{
	// 第一次拖动时尚未保存布局，面板也应当逐帧跟随指针。
	if(!NeedsCapture())
		return;
	const int Index = m_NamedElements.Find(pName);
	if(Index >= 0)
		m_aElementStates[Index].ApplyPanel(Panel, PanelScale, Extent);
}

CHudEditor::CCapture::CCapture(CHudEditor &Editor, const char *pName, ECaptureMode Mode) :
	m_Editor(Editor), m_pName(pName), m_Mode(Mode)
{
	if(!Editor.NeedsCapture())
	{
		m_pName = nullptr;
		return;
	}
	IGraphics *pGraphics = Editor.Graphics();
	m_pPrevious = pGraphics->HudCapture();
	m_Draw.m_Measure = Editor.m_Active && Editor.m_CaptureReady;
	const int Index = Editor.m_NamedElements.Find(pName);
	if(Index >= 0)
	{
		const auto &Saved = Editor.m_aElementStates[Index];
		m_Scale = Saved.Scale();
		if(Mode == ECaptureMode::OVERLAY && Saved.m_HasCustom)
		{
			m_Draw.m_Scale = m_Scale;
			m_Draw.m_Offset = vec2(Saved.m_PosXPermille, Saved.m_PosYPermille) / static_cast<float>(POSITION_SCALE);
		}
	}
	pGraphics->SetHudCapture(m_Draw.m_Measure || m_Draw.Transformed() ? &m_Draw : nullptr);
}

CHudEditor::CCapture::~CCapture()
{
	if(!m_pName)
		return;
	m_Editor.Graphics()->SetHudCapture(m_pPrevious);
	if(!m_Draw.Visible())
		return;
	const CUIRect *pScreen = m_Editor.Ui()->Screen();
	if(!pScreen || pScreen->w <= EPSILON || pScreen->h <= EPSILON)
		return;
	const int Index = m_Editor.m_NamedElements.Register(m_pName);
	if(Index < 0)
		return;
	const vec2 Extent(pScreen->w, pScreen->h);
	const vec2 Source = pScreen->TopLeft() + m_Draw.m_Min * Extent;
	const vec2 Target = pScreen->TopLeft() + (m_Draw.m_Min * m_Draw.m_Scale + m_Draw.m_Offset) * Extent;
	const vec2 Size = (m_Draw.m_Max - m_Draw.m_Min) * Extent;
	SVisibleElement Visible;
	Visible.m_Element = static_cast<EHudEditorElement>(Index);
	Visible.m_TransformRect = {Source.x, Source.y, Size.x, Size.y};
	Visible.m_BaseWidth = Size.x;
	Visible.m_BaseHeight = Size.y;
	Visible.m_Rect = {Target.x, Target.y, Size.x * m_Draw.m_Scale, Size.y * m_Draw.m_Scale};
	Visible.m_TargetUiRect = Visible.m_Rect;
	Visible.m_ScaleOnly = m_Mode == ECaptureMode::WORLD;
	if(m_Mode == ECaptureMode::PANEL)
	{
		// 面板已在排版时缩放。按屏幕原点保存位置，切换内容或分辨率后仍在可操作范围内。
		Visible.m_BaseWidth /= m_Scale;
		Visible.m_BaseHeight /= m_Scale;
		Visible.m_TransformRect = {pScreen->x, pScreen->y, Visible.m_BaseWidth, Visible.m_BaseHeight};
	}
	m_Editor.m_VisibleFrame.Register(Visible);
}

void CHudEditor::ResetRuntimeState()
{
	m_CaptureReady = false;
	CancelUndoCapture();
	m_DraggingElement = -1;
	m_DragGrabOffset = vec2(0.0f, 0.0f);
	m_VisibleFrame.BeginFrame();
	m_InteractionFrameSkipped = false;
	// 手机缩放状态一并复位：否则中途退出编辑器会带着上次的起始距离，
	// 下次进来第一帧就把元素缩放改成一个随机值并落盘。
	m_MobileSelectedElement = -1;
	m_MobileScaling = false;
	m_MobileScaleStartPercent = 100.0f;
	m_MobileScaleStartDistance = 1.0f;
	m_aVisibleBounds = {};
}

void CHudEditor::OnReset()
{
	SetActive(false);
	ResetRuntimeState();
	m_LayoutHistory.Clear();
}

void CHudEditor::OnRelease()
{
	ResetRuntimeState();
	m_LayoutHistory.Clear();
}

void CHudEditor::OnStateChange(int NewState, int OldState)
{
	if((OldState == IClient::STATE_ONLINE || OldState == IClient::STATE_DEMOPLAYBACK) &&
		NewState != IClient::STATE_ONLINE && NewState != IClient::STATE_DEMOPLAYBACK)
	{
		SetActive(false);
	}
}

void CHudEditor::BeginRenderFrame()
{
	// 菜单按钮可能在帧中途打开编辑器，等下一次从世界层开始的完整绘制再允许操作。
	SyncLayoutConfig();
	m_CaptureReady = m_Active;
	for(QmHudEditor::CVisibleBounds &Bounds : m_aVisibleBounds)
		Bounds.BeginRenderFrame();
	m_VisibleFrame.BeginFrame();
}

bool CHudEditor::OnCursorMove(float x, float y, IInput::ECursorType CursorType)
{
	if(!m_Active)
		return false;

	Ui()->ConvertMouseMove(&x, &y, CursorType);
	Ui()->OnCursorMove(x, y);
	return true;
}

bool CHudEditor::OnInput(const IInput::CEvent &Event)
{
	if(!m_Active)
		return false;

	if(m_JumpHintTextEditorActive)
	{
		if((Event.m_Flags & IInput::FLAG_PRESS) != 0 && Event.m_Key == KEY_ESCAPE)
		{
			CloseJumpHintTextEditor();
			return true;
		}
		if((Event.m_Flags & IInput::FLAG_PRESS) != 0 && (Event.m_Key == KEY_RETURN || Event.m_Key == KEY_KP_ENTER))
		{
			if(Input()->ModifierIsPressed())
			{
				SaveJumpHintTextEditor();
			}
			else if(m_JumpHintTextInput.IsActive())
			{
				m_JumpHintTextInput.SetRange("\n", m_JumpHintTextInput.GetSelectionStart(), m_JumpHintTextInput.GetSelectionEnd());
			}
			return true;
		}
		// 文本弹窗期间不联动布局历史，吞掉撤销/重做组合键避免落到其他组件。
		if((Event.m_Flags & IInput::FLAG_PRESS) != 0 && Input()->ModifierIsPressed() && !Input()->AltIsPressed() &&
			(Event.m_Key == KEY_Z || Event.m_Key == KEY_Y))
			return true;
	}

	if((Event.m_Flags & IInput::FLAG_PRESS) != 0 && Input()->ModifierIsPressed() && !Input()->AltIsPressed())
	{
		if(Event.m_Key == KEY_Z)
		{
			if(Input()->ShiftIsPressed())
				Redo();
			else
				Undo();
			return true;
		}
		if(Event.m_Key == KEY_Y)
		{
			Redo();
			return true;
		}
	}

	if((Event.m_Flags & IInput::FLAG_PRESS) != 0 && Event.m_Key == KEY_ESCAPE)
	{
		SetActive(false);
		return true;
	}

	Ui()->OnInput(Event);
	return true;
}

void CHudEditor::SetActive(bool Active)
{
	if(m_Active == Active)
		return;

	if(Active)
	{
		// 撤销历史只属于本次编辑会话，避免重进编辑器后误撤回上次的布局。
		m_LayoutHistory.Clear();
		CancelUndoCapture();
	}

	m_Active = Active;
	GameClient()->m_QmHudNotifications.SetHudEditorPreview(Active);
	m_InteractionUiActive = false;
	Ui()->SetHotItem(nullptr);
	Ui()->SetActiveItem(nullptr);
	if(!m_Active)
	{
		// 中途退出时先记录进行中的拖动/缩放，再复位运行时状态。
		CommitUndoCapture();
		CloseJumpHintTextEditor();
		ResetRuntimeState();
		if(m_DirtyLayout)
			SaveLayoutConfig();
	}
}

void CHudEditor::UpdateVisibleRect(EHudEditorElement Element, const CUIRect &RenderedRect)
{
	const int VisibleIndex = FindVisibleElementIndex(Element);
	if(VisibleIndex < 0)
		return;
	if(RenderedRect.w <= 0.0f || RenderedRect.h <= 0.0f)
	{
		// 没有内容时撤销本帧的可交互区域，避免留下预估空框。
		m_VisibleFrame.RemoveAt(VisibleIndex);
		m_aVisibleBounds[static_cast<int>(Element)] = {};
		return;
	}

	float ScreenX0 = 0.0f;
	float ScreenY0 = 0.0f;
	float ScreenX1 = 0.0f;
	float ScreenY1 = 0.0f;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const float ScreenW = std::max(EPSILON, ScreenX1 - ScreenX0);
	const float ScreenH = std::max(EPSILON, ScreenY1 - ScreenY0);

	const CUIRect *pUiScreen = Ui()->Screen();
	if(pUiScreen == nullptr || pUiScreen->w <= 0.0f || pUiScreen->h <= 0.0f)
		return;

	SVisibleElement &Visible = m_VisibleFrame.Elements()[VisibleIndex];
	Visible.m_Rect = {
		pUiScreen->x + (RenderedRect.x - ScreenX0) * pUiScreen->w / ScreenW,
		pUiScreen->y + (RenderedRect.y - ScreenY0) * pUiScreen->h / ScreenH,
		RenderedRect.w * pUiScreen->w / ScreenW,
		RenderedRect.h * pUiScreen->h / ScreenH};

	const SElementState &State = this->State(Element);
	const float Scale = State.Scale(Visible.m_Scalable);
	if(Visible.m_HorizontalPlacement == QmHudEditor::EHorizontalPlacement::VisibleBounds)
	{
		Visible.m_BaseWidth = Visible.m_Rect.w / Scale;
		Visible.m_StateOffsetX = (Visible.m_Rect.x - Visible.m_TargetUiRect.x) / Scale;
	}
	Visible.m_BaseHeight = Visible.m_Rect.h / Scale;
	// 命中、拖动与下一帧恢复共同使用实际内容边界。
	Visible.m_StateOffsetY = (Visible.m_Rect.y - Visible.m_TargetUiRect.y) / Scale;
	m_aVisibleBounds[static_cast<int>(Element)].Observe(Visible.m_TransformRect, Visible.m_DeclaredVisibleRect, Visible.m_TargetUiRect, Visible.m_Rect);
}

const char *CHudEditor::ElementToken(EHudEditorElement Element) const
{
	if(QmHudEditor::CNamedElements::Named(Element))
		return m_NamedElements.Token(static_cast<int>(Element));
	return QmHudEditor::ElementToken(Element);
}

int CHudEditor::ElementFromToken(const char *pToken)
{
	if(pToken[0] == '@')
		return m_NamedElements.Register(pToken + 1);
	return QmHudEditor::ElementFromToken(pToken);
}

void CHudEditor::ParseLayoutConfig(const char *pConfig)
{
	m_HasNamedLayout = false;
	for(SElementState &State : m_aElementStates)
		State = SElementState{};

	// 未保存灵动岛布局时采用默认位置和缩放，后续解析仍允许用户覆盖。
	m_aElementStates[static_cast<int>(EHudEditorElement::MediaIsland)] = {true, 4879, 100, 115};

	if(pConfig == nullptr || pConfig[0] == '\0')
		return;

	char aBuffer[sizeof(g_Config.m_QmHudEditorLayout)];
	str_copy(aBuffer, pConfig, sizeof(aBuffer));

	char *pEntry = aBuffer;
	while(pEntry != nullptr && pEntry[0] != '\0')
	{
		char *pNextEntry = const_cast<char *>(str_find(pEntry, ";"));
		if(pNextEntry != nullptr)
		{
			*pNextEntry = '\0';
			++pNextEntry;
		}

		char *pColon = const_cast<char *>(str_find(pEntry, ":"));
		if(pColon != nullptr)
		{
			*pColon = '\0';
			const int ElementIndex = ElementFromToken(pEntry);
			if(ElementIndex >= 0)
			{
				int aValues[3] = {};
				int ValueCount = 0;
				char *pValue = pColon + 1;
				while(pValue != nullptr && pValue[0] != '\0' && ValueCount < 3)
				{
					char *pNextValue = const_cast<char *>(str_find(pValue, ","));
					if(pNextValue != nullptr)
					{
						*pNextValue = '\0';
						++pNextValue;
					}
					aValues[ValueCount++] = str_toint(pValue);
					pValue = pNextValue;
				}

				if(ValueCount == 3)
				{
					SElementState &State = m_aElementStates[ElementIndex];
					State.m_HasCustom = true;
					State.m_ScalePercent = std::clamp(aValues[2], MIN_SCALE_PERCENT, MAX_SCALE_PERCENT);
					const bool Named = QmHudEditor::CNamedElements::Named(static_cast<EHudEditorElement>(ElementIndex));
					m_HasNamedLayout |= Named;
					const int Minimum = Named ? -State.m_ScalePercent * POSITION_SCALE / 100 : -2 * POSITION_SCALE;
					State.m_PosXPermille = std::clamp(aValues[0], Minimum, POSITION_SCALE);
					State.m_PosYPermille = std::clamp(aValues[1], Minimum, POSITION_SCALE);
				}
			}
		}

		pEntry = pNextEntry;
	}
}

void CHudEditor::SyncLayoutConfig()
{
	if(m_LayoutLoaded && str_comp(m_aLayoutCache, g_Config.m_QmHudEditorLayout) == 0)
		return;

	// 外部替换布局会重排自动捕获的编号。先取消旧手势，否则松手时可能把拖动写给另一个元素。
	if(m_LayoutLoaded)
	{
		ResetRuntimeState();
		m_DirtyLayout = false;
		m_LayoutHistory.Clear();
	}

	// 会话内恢复默认仍需保留撤销所用的编号，只有外部替换才回收。
	m_NamedElements.Clear();
	ParseLayoutConfig(g_Config.m_QmHudEditorLayout);
	str_copy(m_aLayoutCache, g_Config.m_QmHudEditorLayout, sizeof(m_aLayoutCache));
	m_LayoutLoaded = true;
}

void CHudEditor::SaveLayoutConfig()
{
	char aSerialized[sizeof(g_Config.m_QmHudEditorLayout)] = {};
	m_HasNamedLayout = false;
	bool First = true;
	for(int i = 0; i < ELEMENT_COUNT; ++i)
	{
		const SElementState &State = m_aElementStates[i];
		if(!State.m_HasCustom)
			continue;

		m_HasNamedLayout |= QmHudEditor::CNamedElements::Named(static_cast<EHudEditorElement>(i));
		char aEntry[96];
		str_format(aEntry, sizeof(aEntry), "%s%s:%d,%d,%d",
			First ? "" : ";",
			ElementToken(static_cast<EHudEditorElement>(i)),
			State.m_PosXPermille,
			State.m_PosYPermille,
			State.m_ScalePercent);
		str_append(aSerialized, aEntry, sizeof(aSerialized));
		First = false;
	}

	str_copy(g_Config.m_QmHudEditorLayout, aSerialized, sizeof(g_Config.m_QmHudEditorLayout));
	str_copy(m_aLayoutCache, g_Config.m_QmHudEditorLayout, sizeof(m_aLayoutCache));
	ConfigManager()->Save();
	m_DirtyLayout = false;
}

void CHudEditor::ResetLayoutConfig()
{
	ParseLayoutConfig("");

	g_Config.m_QmHudEditorLayout[0] = '\0';
	m_aLayoutCache[0] = '\0';
	m_LayoutLoaded = true;
	m_DirtyLayout = false;
	m_DraggingElement = -1;
	m_DragGrabOffset = vec2(0.0f, 0.0f);
	ConfigManager()->Save();
}

CHudEditor::SLayoutSnapshot CHudEditor::CaptureLayoutSnapshot()
{
	SyncLayoutConfig();

	SLayoutSnapshot Snapshot;
	Snapshot.m_aElementStates = m_aElementStates;
	str_copy(Snapshot.m_aJumpHintText, g_Config.m_QmJumpHintText, sizeof(Snapshot.m_aJumpHintText));
	return Snapshot;
}

void CHudEditor::ApplyLayoutSnapshot(const SLayoutSnapshot &Snapshot)
{
	m_aElementStates = Snapshot.m_aElementStates;
	str_copy(g_Config.m_QmJumpHintText, Snapshot.m_aJumpHintText, sizeof(g_Config.m_QmJumpHintText));
	m_DirtyLayout = true;
	// 先写回配置再统一保存，布局与跳跃提示文本作为同一个历史步骤落盘。
	SaveLayoutConfig();

	m_DraggingElement = -1;
	m_DragGrabOffset = vec2(0.0f, 0.0f);
	m_MobileScaling = false;
	m_UndoCaptureActive = false;
}

void CHudEditor::BeginUndoCapture()
{
	if(m_UndoCaptureActive)
		return;
	m_UndoCapture = CaptureLayoutSnapshot();
	m_UndoCaptureActive = true;
}

void CHudEditor::CommitUndoCapture()
{
	if(!m_UndoCaptureActive)
		return;

	const SLayoutSnapshot Before = m_UndoCapture;
	m_UndoCaptureActive = false;
	m_LayoutHistory.Record(Before, CaptureLayoutSnapshot());
}

void CHudEditor::CancelUndoCapture()
{
	m_UndoCaptureActive = false;
}

void CHudEditor::Undo()
{
	// 拖动中按撤销：先结束当前手势，再撤回它。
	CommitUndoCapture();

	SLayoutSnapshot Restored;
	if(!m_LayoutHistory.Undo(CaptureLayoutSnapshot(), Restored))
		return;
	ApplyLayoutSnapshot(Restored);
}

void CHudEditor::Redo()
{
	CommitUndoCapture();

	SLayoutSnapshot Restored;
	if(!m_LayoutHistory.Redo(CaptureLayoutSnapshot(), Restored))
		return;
	ApplyLayoutSnapshot(Restored);
}

CHudEditor::SElementState &CHudEditor::EnsureState(EHudEditorElement Element)
{
	SyncLayoutConfig();
	return m_aElementStates[static_cast<int>(Element)];
}

const CHudEditor::SElementState &CHudEditor::State(EHudEditorElement Element) const
{
	return m_aElementStates[static_cast<int>(Element)];
}

void CHudEditor::ClampStateToScreen(SElementState &State, float BaseWidth, float BaseHeight, float StateOffsetX, float StateOffsetY) const
{
	const CUIRect *pScreen = Ui()->Screen();
	if(pScreen == nullptr || pScreen->w <= 0.0f || pScreen->h <= 0.0f)
		return;

	const float Scale = QmHudEditor::ResolveScale(State.m_ScalePercent);
	const float Width = BaseWidth * Scale;
	const float Height = BaseHeight * Scale;
	const bool AnchorRight = State.m_PosXPermille >= POSITION_SCALE;
	const bool AnchorBottom = State.m_PosYPermille >= POSITION_SCALE;
	const float XNorm = QmHudEditor::ClampStoredAxisPosition(State.m_PosXPermille / (float)POSITION_SCALE);
	const float YNorm = QmHudEditor::ClampStoredAxisPosition(State.m_PosYPermille / (float)POSITION_SCALE);
	const float OffsetX = StateOffsetX * Scale;
	const float OffsetY = StateOffsetY * Scale;
	const float X = QmHudEditor::RestoreAxisAnchor(XNorm, Width, pScreen->x, pScreen->w, OffsetX);
	const float Y = QmHudEditor::RestoreAxisAnchor(YNorm, Height, pScreen->y, pScreen->h, OffsetY);

	State.m_PosXPermille = AnchorRight ? POSITION_SCALE : round_to_int(QmHudEditor::StoreAxisAnchor(X, Width, pScreen->x, pScreen->w, OffsetX) * POSITION_SCALE);
	State.m_PosYPermille = AnchorBottom ? POSITION_SCALE : round_to_int(QmHudEditor::StoreAxisAnchor(Y, Height, pScreen->y, pScreen->h, OffsetY) * POSITION_SCALE);
}

CHudEditor::STransformScope CHudEditor::BeginTransform(EHudEditorElement Element, const CUIRect &DefaultRect, bool Scalable, bool ApplyMapScreen)
{
	return BeginTransform(Element, DefaultRect, DefaultRect, QmHudEditor::SEdgeMargin{}, Scalable, ApplyMapScreen);
}

CHudEditor::STransformScope CHudEditor::BeginTransform(EHudEditorElement Element, const CUIRect &TransformRect, const CUIRect &VisibleRect, bool Scalable, bool ApplyMapScreen)
{
	return BeginTransform(Element, TransformRect, VisibleRect, QmHudEditor::SEdgeMargin{}, Scalable, ApplyMapScreen);
}

bool CHudEditor::ComputeTransformPlacement(EHudEditorElement Element, const CUIRect &TransformRect, const CUIRect &VisibleRect, bool Scalable, STransformScope &Scope, SVisibleElement *pVisible, const QmHudEditor::SEdgeMargin &EdgeMargin, QmHudEditor::EHorizontalPlacement HorizontalPlacement, float MinimumAnchorY)
{
	const CUIRect EffectiveVisibleRect = m_aVisibleBounds[static_cast<int>(Element)].Resolve(TransformRect, VisibleRect);
	if(TransformRect.w <= 0.0f || TransformRect.h <= 0.0f || EffectiveVisibleRect.w <= 0.0f || EffectiveVisibleRect.h <= 0.0f)
		return false;

	if(!m_LayoutLoaded)
		SyncLayoutConfig();

	float ScreenX0 = 0.0f;
	float ScreenY0 = 0.0f;
	float ScreenX1 = 0.0f;
	float ScreenY1 = 0.0f;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const float ScreenW = std::max(EPSILON, ScreenX1 - ScreenX0);
	const float ScreenH = std::max(EPSILON, ScreenY1 - ScreenY0);

	const CUIRect *pUiScreen = Ui()->Screen();
	if(pUiScreen == nullptr || pUiScreen->w <= 0.0f || pUiScreen->h <= 0.0f)
		return false;

	const float SafeLeft = std::max(0.0f, EdgeMargin.m_Left);
	const float SafeRight = std::max(0.0f, EdgeMargin.m_Right);
	const float SafeTop = std::max(0.0f, EdgeMargin.m_Top);
	const float SafeBottom = std::max(0.0f, EdgeMargin.m_Bottom);
	const float EffScreenY0 = ScreenY0 + SafeTop;
	const float EffScreenH = std::max(EPSILON, ScreenH - SafeTop - SafeBottom);

	const float DefaultNormY = Clamp01((TransformRect.y - ScreenY0) / ScreenH);
	const float BaseUiHeight = EffectiveVisibleRect.h * pUiScreen->h / ScreenH;
	const float TransformToVisibleOffsetX = EffectiveVisibleRect.x - TransformRect.x;
	const float TransformToVisibleOffsetY = EffectiveVisibleRect.y - TransformRect.y;

	const SElementState &SavedState = State(Element);
	const float Scale = SavedState.Scale(Scalable);
	const float NormY = SavedState.m_HasCustom ? QmHudEditor::ClampStoredAxisPosition(SavedState.m_PosYPermille / (float)POSITION_SCALE) : DefaultNormY;

	const float TransformWidth = TransformRect.w * Scale;
	const float TransformHeight = TransformRect.h * Scale;
	const float VisibleWidth = EffectiveVisibleRect.w * Scale;
	const float VisibleHeight = EffectiveVisibleRect.h * Scale;
	const float VisibleOffsetX = TransformToVisibleOffsetX * Scale;
	const float VisibleOffsetY = TransformToVisibleOffsetY * Scale;
	// 默认布局保留设计留白；手动布局按真实可见屏幕边恢复，避免每次重进又被内推。
	const auto Horizontal = QmHudEditor::ResolveHorizontalPlacement(HorizontalPlacement, SavedState.m_HasCustom,
		SavedState.m_PosXPermille / (float)POSITION_SCALE, TransformRect.x, VisibleWidth, VisibleOffsetX, ScreenX0, ScreenW, SafeLeft, SafeRight);
	const float AnchorX = Horizontal.m_Position;
	float AnchorY = SavedState.m_HasCustom ?
				QmHudEditor::RestoreAxisAnchor(NormY, VisibleHeight, ScreenY0, ScreenH, VisibleOffsetY) :
				QmHudEditor::SnapAxisToScreenEdgesEx(ScreenY0 + NormY * ScreenH, VisibleHeight, EffScreenY0, EffScreenH, VisibleOffsetY);

	// 跟随宿主的附岛（如分离歌词岛）以宿主当前底边为纵向下限：
	// 旧布局保存的屏幕绝对位置在宿主变高后会落进宿主内部，必须抬回下限。
	AnchorY = QmHudEditor::ClampAnchorYBelowMinimum(AnchorY, MinimumAnchorY, VisibleHeight, ScreenY0, ScreenH, VisibleOffsetY);

	Scope.m_TargetRect = {AnchorX, AnchorY, TransformWidth, TransformHeight};
	Scope.m_VisibleRect = {AnchorX + VisibleOffsetX, AnchorY + VisibleOffsetY, VisibleWidth, VisibleHeight};
	Scope.m_ScreenX0 = ScreenX0;
	Scope.m_ScreenY0 = ScreenY0;
	Scope.m_ScreenX1 = ScreenX1;
	Scope.m_ScreenY1 = ScreenY1;
	// 贴边判定只认重合：HUD 可见边与窗口边真正重合时才算贴边。
	// 邻近但未重合的元素保持普通圆角、不输出贴边锚定，也不施加贴边边距。
	Scope.m_AnchoredLeft = std::fabs(Scope.m_VisibleRect.x - ScreenX0) <= HUD_EDITOR_EDGE_COINCIDENCE_DISTANCE;
	Scope.m_AnchoredRight = std::fabs(Scope.m_VisibleRect.x + Scope.m_VisibleRect.w - ScreenX1) <= HUD_EDITOR_EDGE_COINCIDENCE_DISTANCE;
	Scope.m_AnchoredTop = std::fabs(Scope.m_VisibleRect.y - ScreenY0) <= HUD_EDITOR_EDGE_COINCIDENCE_DISTANCE;
	Scope.m_AnchoredBottom = std::fabs(Scope.m_VisibleRect.y + Scope.m_VisibleRect.h - ScreenY1) <= HUD_EDITOR_EDGE_COINCIDENCE_DISTANCE;
	// 可见边已经贴到窗口边时，该方向不再额外缩进边距：仍按原配置缩进会把元素推出屏幕。
	// m_Anchored* 已按同一套重合判定得出，调用方的 ApplyEdgeMargin 因此自动退化为恒等变换。
	Scope.m_EdgeMargin = {
		Scope.m_AnchoredLeft ? 0.0f : SafeLeft,
		Scope.m_AnchoredRight ? 0.0f : SafeRight,
		Scope.m_AnchoredTop ? 0.0f : SafeTop,
		Scope.m_AnchoredBottom ? 0.0f : SafeBottom};
	if(Scope.m_AnchoredLeft)
		Scope.m_Corners &= ~IGraphics::CORNER_L;
	if(Scope.m_AnchoredRight)
		Scope.m_Corners &= ~IGraphics::CORNER_R;
	if(Scope.m_AnchoredTop)
		Scope.m_Corners &= ~IGraphics::CORNER_T;
	if(Scope.m_AnchoredBottom)
		Scope.m_Corners &= ~IGraphics::CORNER_B;

	if(pVisible != nullptr)
	{
		pVisible->m_Element = Element;
		pVisible->m_TransformRect = TransformRect;
		pVisible->m_DeclaredVisibleRect = VisibleRect;
		pVisible->m_TargetUiRect = {
			pUiScreen->x + (AnchorX - ScreenX0) * pUiScreen->w / ScreenW,
			pUiScreen->y + (AnchorY - ScreenY0) * pUiScreen->h / ScreenH,
			TransformWidth * pUiScreen->w / ScreenW,
			TransformHeight * pUiScreen->h / ScreenH};
		pVisible->m_Rect = {
			pUiScreen->x + (AnchorX + VisibleOffsetX - ScreenX0) * pUiScreen->w / ScreenW,
			pUiScreen->y + (AnchorY + VisibleOffsetY - ScreenY0) * pUiScreen->h / ScreenH,
			VisibleWidth * pUiScreen->w / ScreenW,
			BaseUiHeight * Scale};
		pVisible->m_BaseWidth = Horizontal.m_Width / Scale * pUiScreen->w / ScreenW;
		pVisible->m_BaseHeight = BaseUiHeight;
		pVisible->m_StateOffsetX = Horizontal.m_Offset / Scale * pUiScreen->w / ScreenW;
		pVisible->m_StateOffsetY = TransformToVisibleOffsetY * pUiScreen->h / ScreenH;
		pVisible->m_Scalable = Scalable;
		pVisible->m_HorizontalPlacement = HorizontalPlacement;
	}
	return true;
}

CHudEditor::STransformScope CHudEditor::PreviewTransform(EHudEditorElement Element, const CUIRect &DefaultRect, bool Scalable)
{
	return PreviewTransform(Element, DefaultRect, DefaultRect, QmHudEditor::SEdgeMargin{}, Scalable);
}

CHudEditor::STransformScope CHudEditor::PreviewTransform(EHudEditorElement Element, const CUIRect &TransformRect, const CUIRect &VisibleRect, bool Scalable)
{
	return PreviewTransform(Element, TransformRect, VisibleRect, QmHudEditor::SEdgeMargin{}, Scalable);
}

CHudEditor::STransformScope CHudEditor::PreviewTransform(EHudEditorElement Element, const CUIRect &TransformRect, const CUIRect &VisibleRect, const QmHudEditor::SEdgeMargin &EdgeMargin, bool Scalable)
{
	STransformScope Scope;
	ComputeTransformPlacement(Element, TransformRect, VisibleRect, Scalable, Scope, nullptr, EdgeMargin);
	return Scope;
}

CHudEditor::STransformScope CHudEditor::BeginTransform(EHudEditorElement Element, const CUIRect &TransformRect, const CUIRect &VisibleRect, QmHudEditor::EHorizontalPlacement HorizontalPlacement, bool Scalable, bool ApplyMapScreen, float MinimumAnchorY)
{
	return BeginTransform(Element, TransformRect, VisibleRect, QmHudEditor::SEdgeMargin{}, Scalable, ApplyMapScreen, HorizontalPlacement, MinimumAnchorY);
}

CHudEditor::STransformScope CHudEditor::BeginTransform(EHudEditorElement Element, const CUIRect &TransformRect, const CUIRect &VisibleRect, const QmHudEditor::SEdgeMargin &EdgeMargin, bool Scalable, bool ApplyMapScreen, QmHudEditor::EHorizontalPlacement HorizontalPlacement, float MinimumAnchorY)
{
	STransformScope Scope;
	SVisibleElement Visible;
	if(!ComputeTransformPlacement(Element, TransformRect, VisibleRect, Scalable, Scope, &Visible, EdgeMargin, HorizontalPlacement, MinimumAnchorY))
		return Scope;
	m_VisibleFrame.Register(Visible);
	Scope.m_pParentCapture = Graphics()->HudCapture();
	if(Scope.m_pParentCapture)
		Graphics()->SetHudCapture(nullptr);

	const float Scale = TransformRect.w > EPSILON ? Scope.m_TargetRect.w / TransformRect.w : 1.0f;
	const bool Transformed =
		std::fabs(Scope.m_TargetRect.x - TransformRect.x) > EPSILON ||
		std::fabs(Scope.m_TargetRect.y - TransformRect.y) > EPSILON ||
		std::fabs(Scale - 1.0f) > EPSILON;
	if(!Transformed || !ApplyMapScreen)
		return Scope;

	Scope.m_Applied = true;
	const float ScreenW = std::max(EPSILON, Scope.m_ScreenX1 - Scope.m_ScreenX0);
	const float ScreenH = std::max(EPSILON, Scope.m_ScreenY1 - Scope.m_ScreenY0);

	const float NewScreenX0 = TransformRect.x - (Scope.m_TargetRect.x - Scope.m_ScreenX0) / Scale;
	const float NewScreenY0 = TransformRect.y - (Scope.m_TargetRect.y - Scope.m_ScreenY0) / Scale;
	Graphics()->MapScreen(NewScreenX0, NewScreenY0, NewScreenX0 + ScreenW / Scale, NewScreenY0 + ScreenH / Scale);
	return Scope;
}

void CHudEditor::EndTransform(const STransformScope &Scope)
{
	if(Scope.m_pParentCapture)
		Graphics()->SetHudCapture(Scope.m_pParentCapture);
	if(!Scope.m_Applied)
		return;

	Graphics()->MapScreen(Scope.m_ScreenX0, Scope.m_ScreenY0, Scope.m_ScreenX1, Scope.m_ScreenY1);
}

int CHudEditor::FindVisibleElementIndex(EHudEditorElement Element) const
{
	for(size_t i = 0; i < m_VisibleFrame.Elements().size(); ++i)
	{
		if(m_VisibleFrame.Elements()[i].m_Element == Element)
			return static_cast<int>(i);
	}
	return -1;
}

int CHudEditor::FindHoveredVisibleElement() const
{
	return m_VisibleFrame.HitTest(vec2(Ui()->MouseX(), Ui()->MouseY()));
}

CHudEditor::SAlignmentReferences CHudEditor::BuildAlignmentReferences(EHudEditorElement DraggingElement) const
{
	SAlignmentReferences References;
	for(const SVisibleElement &Visible : m_VisibleFrame.Elements())
	{
		if(Visible.m_Element == DraggingElement || Visible.m_Rect.w <= 0.0f || Visible.m_Rect.h <= 0.0f)
			continue;
		// 主岛不能吸附到随自身移动的歌词岛，否则拖动会产生反馈偏移。
		if(Visible.m_Element == EHudEditorElement::Lyrics && Visible.m_HorizontalPlacement == QmHudEditor::EHorizontalPlacement::DefaultPosition &&
			(DraggingElement == EHudEditorElement::MediaIsland || DraggingElement == EHudEditorElement::LegacyMediaInfo))
			continue;
		dbg_assert(References.m_XCount < (int)References.m_aXReferences.size(), "too many HUD editor x alignment references");
		dbg_assert(References.m_YCount < (int)References.m_aYReferences.size(), "too many HUD editor y alignment references");
		if(References.m_XCount < (int)References.m_aXReferences.size())
			References.m_aXReferences[References.m_XCount++] = {Visible.m_Rect.x, Visible.m_Rect.w};
		if(References.m_YCount < (int)References.m_aYReferences.size())
			References.m_aYReferences[References.m_YCount++] = {Visible.m_Rect.y, Visible.m_Rect.h};
	}
	return References;
}

void CHudEditor::UpdateInteractionUi()
{
	if(m_InteractionUiActive)
		return;

	Ui()->StartCheck();
	Ui()->Update();
	m_InteractionUiActive = true;
}

void CHudEditor::OpenJumpHintTextEditor()
{
	char aDecoded[sizeof(g_Config.m_QmJumpHintText)];
	DecodeEscapedNewlines(g_Config.m_QmJumpHintText[0] != '\0' ? g_Config.m_QmJumpHintText : JUMP_HINT_DEFAULT_TEXT, aDecoded, sizeof(aDecoded));
	m_JumpHintTextInput.Set(aDecoded);
	m_JumpHintTextInput.SetEmptyText(Localize("Jump hint text"));
	m_JumpHintTextEditorActive = true;
	m_JumpHintTextEditorNeedsFocus = true;
	m_DraggingElement = -1;
	m_DragGrabOffset = vec2(0.0f, 0.0f);
}

void CHudEditor::SaveJumpHintTextEditor()
{
	BeginUndoCapture();
	char aEncoded[sizeof(g_Config.m_QmJumpHintText)];
	EncodeEscapedNewlines(m_JumpHintTextInput.GetString(), aEncoded, sizeof(aEncoded));
	if(aEncoded[0] == '\0')
		str_copy(aEncoded, JUMP_HINT_DEFAULT_TEXT, sizeof(aEncoded));
	str_copy(g_Config.m_QmJumpHintText, aEncoded, sizeof(g_Config.m_QmJumpHintText));
	ConfigManager()->Save();
	CommitUndoCapture();
	CloseJumpHintTextEditor();
}

void CHudEditor::CloseJumpHintTextEditor()
{
	if(!m_JumpHintTextEditorActive)
		return;

	m_JumpHintTextEditorActive = false;
	m_JumpHintTextEditorNeedsFocus = false;
	Ui()->ReleaseActiveTextInput(&m_JumpHintTextInput);
}

bool CHudEditor::HandleElementDoubleClick(EHudEditorElement Element)
{
	if(!Ui()->DoDoubleClickLogic(&m_aElementStates[static_cast<int>(Element)]))
		return false;

	if(Element != EHudEditorElement::JumpHint)
		return false;

	OpenJumpHintTextEditor();
	return true;
}

bool CHudEditor::DoJumpHintTextArea(CLineInput *pLineInput, const CUIRect *pRect, float FontSize)
{
	const bool Inside = Ui()->MouseHovered(pRect);
	bool Active = Ui()->ActiveItem() == pLineInput || pLineInput->IsActive();
	const bool Changed = pLineInput->WasChanged();
	const bool CursorChanged = pLineInput->WasCursorChanged();
	const bool ClickedOutside = (Ui()->MouseButtonClicked(0) || Ui()->MouseButtonClicked(1)) && !Inside;

	CUIRect Textbox;
	pRect->VMargin(3.0f, &Textbox);
	Textbox.HMargin(3.0f, &Textbox);

	bool JustGotActive = false;
	if(Ui()->CheckActiveItem(pLineInput))
	{
		if(Ui()->MouseButton(0))
		{
			if(pLineInput->IsActive() && (Input()->HasComposition() || Input()->GetCandidateCount()))
			{
				Input()->StopTextInput();
				Input()->StartTextInput();
			}
		}
		else
		{
			Ui()->SetActiveItem(nullptr);
		}
	}
	else if(Ui()->HotItem() == pLineInput)
	{
		if(Ui()->MouseButton(0))
		{
			if(!Active)
				JustGotActive = true;
			Ui()->SetActiveItem(pLineInput);
		}
	}

	if(Inside && !Ui()->MouseButton(0))
		Ui()->SetHotItem(pLineInput);

	if(Active && ClickedOutside)
	{
		Ui()->ReleaseActiveTextInput(pLineInput);
		Active = false;
	}
	if(Ui()->Enabled() && Active && !JustGotActive)
		pLineInput->Activate(EInputPriority::UI);
	else
		pLineInput->Deactivate();

	CLineInput::SMouseSelection *pMouseSelection = pLineInput->GetMouseSelection();
	if(Inside && !pMouseSelection->m_Selecting && Ui()->MouseButtonClicked(0))
	{
		pMouseSelection->m_Selecting = true;
		pMouseSelection->m_PressMouse = Ui()->MousePos();
		pMouseSelection->m_Offset = vec2(0.0f, 0.0f);
	}
	if(pMouseSelection->m_Selecting)
	{
		pMouseSelection->m_ReleaseMouse = Ui()->MousePos();
		if(!Ui()->MouseButton(0))
		{
			pMouseSelection->m_Selecting = false;
			if(Active)
				Input()->EnsureScreenKeyboardShown();
		}
	}

	pRect->Draw(CUi::ms_LightButtonColorFunction.GetColor(Active, Ui()->HotItem() == pLineInput), IGraphics::CORNER_ALL, 4.0f);
	Ui()->ClipEnable(pRect);
	pLineInput->Render(&Textbox, FontSize, TEXTALIGN_TL, Changed || CursorChanged, Textbox.w, 2.0f);
	Ui()->ClipDisable();
	pLineInput->SetScrollOffset(0.0f);
	pLineInput->SetScrollOffsetChange(0.0f);

	return Changed;
}

void CHudEditor::RenderJumpHintTextEditor(const CUIRect &Screen)
{
	constexpr float PopupWidth = 260.0f;
	constexpr float PopupHeight = 150.0f;
	constexpr float Padding = 10.0f;
	constexpr float ButtonHeight = 20.0f;
	constexpr float ButtonWidth = 58.0f;
	constexpr float FontSize = 8.0f;

	Graphics()->DrawRect(Screen.x, Screen.y, Screen.w, Screen.h, ColorRGBA(0.0f, 0.0f, 0.0f, 0.42f), IGraphics::CORNER_NONE, 0.0f);

	CUIRect Popup{
		Screen.x + (Screen.w - PopupWidth) * 0.5f,
		Screen.y + (Screen.h - PopupHeight) * 0.5f,
		PopupWidth,
		PopupHeight};
	Popup.Draw(ColorRGBA(0.03f, 0.04f, 0.06f, 0.92f), IGraphics::CORNER_ALL, 7.0f);

	CUIRect Content;
	Popup.Margin(Padding, &Content);

	CUIRect Title;
	Content.HSplitTop(18.0f, &Title, &Content);
	Ui()->DoLabel(&Title, Localize("Position jump tip"), 10.0f, TEXTALIGN_ML);
	Content.HSplitTop(5.0f, nullptr, &Content);

	CUIRect EditBox;
	Content.HSplitBottom(ButtonHeight + 8.0f, &EditBox, &Content);
	DoJumpHintTextArea(&m_JumpHintTextInput, &EditBox, FontSize);

	if(m_JumpHintTextEditorNeedsFocus)
	{
		Ui()->SetActiveItem(&m_JumpHintTextInput);
		m_JumpHintTextEditorNeedsFocus = false;
	}

	CUIRect Buttons = Content;
	CUIRect CancelButton, SaveButton, ResetButton;
	Buttons.VSplitRight(ButtonWidth, &Buttons, &SaveButton);
	Buttons.VSplitRight(7.0f, &Buttons, nullptr);
	Buttons.VSplitRight(ButtonWidth, &Buttons, &CancelButton);
	Buttons.VSplitLeft(ButtonWidth, &ResetButton, nullptr);

	static CButtonContainer s_ResetButton;
	static CButtonContainer s_CancelButton;
	static CButtonContainer s_SaveButton;

	{
		CUiScopedGaussianBlurSuppression GaussianBlurSuppression(Ui());
		ResetButton.Draw(ColorRGBA(1.0f, 1.0f, 1.0f, 0.08f * Ui()->ButtonColorMul(&s_ResetButton)), IGraphics::CORNER_ALL, 4.0f);
		CancelButton.Draw(ColorRGBA(1.0f, 1.0f, 1.0f, 0.08f * Ui()->ButtonColorMul(&s_CancelButton)), IGraphics::CORNER_ALL, 4.0f);
		SaveButton.Draw(ColorRGBA(0.25f, 0.62f, 1.0f, 0.22f * Ui()->ButtonColorMul(&s_SaveButton)), IGraphics::CORNER_ALL, 4.0f);
		Ui()->DoLabel(&ResetButton, Localize("Reset"), FontSize, TEXTALIGN_MC);
		Ui()->DoLabel(&CancelButton, Localize("Cancel"), FontSize, TEXTALIGN_MC);
		Ui()->DoLabel(&SaveButton, Localize("Save"), FontSize, TEXTALIGN_MC);

		if(Ui()->DoButtonLogic(&s_ResetButton, 0, &ResetButton, BUTTONFLAG_LEFT) != 0)
		{
			char aDecoded[sizeof(g_Config.m_QmJumpHintText)];
			DecodeEscapedNewlines(JUMP_HINT_DEFAULT_TEXT, aDecoded, sizeof(aDecoded));
			m_JumpHintTextInput.Set(aDecoded);
			Ui()->SetActiveItem(&m_JumpHintTextInput);
		}
		if(Ui()->DoButtonLogic(&s_CancelButton, 0, &CancelButton, BUTTONFLAG_LEFT) != 0)
			CloseJumpHintTextEditor();
		if(Ui()->DoButtonLogic(&s_SaveButton, 0, &SaveButton, BUTTONFLAG_LEFT) != 0)
			SaveJumpHintTextEditor();
	}
}

void CHudEditor::OnRender()
{
	if(!m_Active || !m_CaptureReady)
		return;
	if(!m_VisibleFrame.Complete() && !m_JumpHintTextEditorActive)
	{
		m_InteractionFrameSkipped = true;
		return;
	}

	const CUIRect *pUiScreen = Ui()->Screen();
	if(pUiScreen == nullptr)
		return;

	UpdateInteractionUi();
	const bool InteractionFrameSkipped = m_InteractionFrameSkipped;
	m_InteractionFrameSkipped = false;

	if(m_JumpHintTextEditorActive)
	{
		float PrevX0 = 0.0f;
		float PrevY0 = 0.0f;
		float PrevX1 = 0.0f;
		float PrevY1 = 0.0f;
		Graphics()->GetScreen(&PrevX0, &PrevY0, &PrevX1, &PrevY1);
		Graphics()->MapScreen(pUiScreen->x, pUiScreen->y, pUiScreen->x + pUiScreen->w, pUiScreen->y + pUiScreen->h);
		RenderJumpHintTextEditor(*pUiScreen);
		// 屏幕映射必须无条件归位：漏掉这一句会把坐标系留在 UI 空间，污染后续帧。
		Graphics()->MapScreen(PrevX0, PrevY0, PrevX1, PrevY1);
		Ui()->FinishCheck();
		m_InteractionUiActive = false;
		return;
	}

	constexpr float ResetButtonWidth = 68.0f;
	constexpr float ResetButtonHeight = 18.0f;
	constexpr float ResetButtonMargin = 10.0f;
	const float ToolbarWidth = QmUiMobilePlatform() ? 2 * ResetButtonWidth + ResetButtonMargin : ResetButtonWidth;
	const CUIRect Toolbar = QmHudEditor::ToolbarRect(*pUiScreen, ToolbarWidth, ResetButtonHeight, ResetButtonMargin, m_VisibleFrame.Elements());
	CUIRect ResetButton{Toolbar.x + Toolbar.w - ResetButtonWidth, Toolbar.y, ResetButtonWidth, ResetButtonHeight};
	static CButtonContainer s_ResetDefaultButton;
	const bool ResetButtonHovered = Ui()->MouseHovered(&ResetButton);
	const bool ResetDefaultClicked = Ui()->DoButtonLogic(&s_ResetDefaultButton, 0, &ResetButton, BUTTONFLAG_LEFT) != 0;
	if(ResetDefaultClicked)
	{
		BeginUndoCapture();
		ResetLayoutConfig();
		CommitUndoCapture();
	}

	// 手机上必须有一个看得见的出口：HUD 编辑器原来只能靠 ESC（手机即返回手势）退出。
	if(QmUiMobilePlatform())
	{
		CUIRect DoneButton{ResetButton.x - ResetButtonWidth - ResetButtonMargin, ResetButton.y, ResetButtonWidth, ResetButtonHeight};
		static CButtonContainer s_DoneButton;
		DoneButton.Draw(ColorRGBA(0.25f, 0.62f, 1.0f, 0.85f), IGraphics::CORNER_ALL, 4.0f);
		Ui()->DoLabel(&DoneButton, Localize("Done"), ResetButtonHeight * 0.6f, TEXTALIGN_MC);
		if(Ui()->DoButtonLogic(&s_DoneButton, 0, &DoneButton, BUTTONFLAG_LEFT) != 0)
			SetActive(false);
	}

	const int HoveredIndex = ResetButtonHovered ? -1 : FindHoveredVisibleElement();

	// 手机：没有滚轮，元素缩放改为「点一下选中 + 拖右下角把手」。
	// 选中后右下角画一个把手指示；拖它按中心距比例改 m_ScalePercent。
	int MobileSelectedIndex = -1;
	CUIRect MobileScaleHandle{};
	bool MobileHandleHovered = false;
	if(QmUiMobilePlatform())
	{
		if(m_MobileSelectedElement >= 0)
			MobileSelectedIndex = FindVisibleElementIndex(static_cast<EHudEditorElement>(m_MobileSelectedElement));
		if(MobileSelectedIndex >= 0)
		{
			const SVisibleElement &Selected = m_VisibleFrame.Elements()[MobileSelectedIndex];
			const float HandleSize = 22.0f;
			MobileScaleHandle = {Selected.m_Rect.x + Selected.m_Rect.w - HandleSize * 0.5f, Selected.m_Rect.y + Selected.m_Rect.h - HandleSize * 0.5f, HandleSize, HandleSize};
			MobileHandleHovered = MobileScaleHandle.Inside(vec2(Ui()->MouseX(), Ui()->MouseY()));
		}
	}

	bool ShowDragGuideX = false;
	bool ShowDragGuideY = false;
	float DragGuideX = 0.0f;
	float DragGuideY = 0.0f;
	if(m_DraggingElement >= 0)
	{
		const bool MouseReleased = !Ui()->MouseButton(0) && Ui()->LastMouseButton(0);
		if(MouseReleased || InteractionFrameSkipped || FindVisibleElementIndex(static_cast<EHudEditorElement>(m_DraggingElement)) < 0)
		{
			m_DraggingElement = -1;
			m_DragGrabOffset = vec2(0.0f, 0.0f);
			CommitUndoCapture();
			if(m_DirtyLayout)
				SaveLayoutConfig();
		}
	}

	// 手机：先处理缩放把手，再处理拖动/选中。拖把手时不允许同时拖动元素。
	if(QmUiMobilePlatform())
	{
		if(m_MobileScaling && InteractionFrameSkipped)
		{
			// 可见元数据缺失期间不能沿用旧缩放起点；与旧拖动一样结束本次手势。
			m_MobileScaling = false;
			CommitUndoCapture();
			if(m_DirtyLayout)
				SaveLayoutConfig();
		}
		if(m_MobileScaling && MobileSelectedIndex < 0)
		{
			// 选中的元素中途消失（切 Spectate/换层）：必须退出缩放，否则永远挡住拖动。
			m_MobileScaling = false;
			CommitUndoCapture();
		}
		else if(m_MobileScaling && MobileSelectedIndex >= 0)
		{
			const SVisibleElement &Selected = m_VisibleFrame.Elements()[MobileSelectedIndex];
			SElementState &State = EnsureState(Selected.m_Element);
			const vec2 Center = {Selected.m_Rect.x + Selected.m_Rect.w * 0.5f, Selected.m_Rect.y + Selected.m_Rect.h * 0.5f};
			const float Distance = std::max(1.0f, length(vec2(Ui()->MouseX(), Ui()->MouseY()) - Center));
			State.BeginCustomPosition(Selected, *pUiScreen);
			State.m_ScalePercent = qm_mobile_touch::ScaledPercentByDistance(round_to_int(m_MobileScaleStartPercent), m_MobileScaleStartDistance, Distance, MIN_SCALE_PERCENT, MAX_SCALE_PERCENT);
			if(QmHudEditor::CNamedElements::Named(Selected.m_Element))
				State.PlaceCaptured(Selected, *pUiScreen, Selected.m_Rect.TopLeft());
			else
				ClampStateToScreen(State, Selected.m_BaseWidth, Selected.m_BaseHeight, Selected.m_StateOffsetX, Selected.m_StateOffsetY);
			m_DirtyLayout = true;
			if(!Ui()->MouseButton(0))
			{
				m_MobileScaling = false;
				CommitUndoCapture();
				if(m_DirtyLayout)
					SaveLayoutConfig();
			}
		}
		else if(MobileHandleHovered && Ui()->MouseButtonClicked(0))
		{
			const SVisibleElement &Selected = m_VisibleFrame.Elements()[MobileSelectedIndex];
			SElementState &State = EnsureState(Selected.m_Element);
			const vec2 Center = {Selected.m_Rect.x + Selected.m_Rect.w * 0.5f, Selected.m_Rect.y + Selected.m_Rect.h * 0.5f};
			m_MobileScaling = true;
			BeginUndoCapture();
			m_MobileScaleStartPercent = static_cast<float>(State.m_HasCustom ? State.m_ScalePercent : 100);
			m_MobileScaleStartDistance = std::max(1.0f, length(vec2(Ui()->MouseX(), Ui()->MouseY()) - Center));
			m_DraggingElement = -1;
		}
		else if(HoveredIndex >= 0 && Ui()->MouseButtonClicked(0) && Ui()->ActiveItem() == nullptr)
		{
			m_MobileSelectedElement = static_cast<int>(m_VisibleFrame.Elements()[HoveredIndex].m_Element);
		}
	}

	if(HoveredIndex >= 0 && m_DraggingElement < 0 && !m_MobileScaling && Ui()->MouseButtonClicked(0) && Ui()->ActiveItem() == nullptr)
	{
		const EHudEditorElement Element = m_VisibleFrame.Elements()[HoveredIndex].m_Element;
		if(!m_VisibleFrame.Elements()[HoveredIndex].m_ScaleOnly && !HandleElementDoubleClick(Element))
		{
			m_DraggingElement = static_cast<int>(Element);
			const SVisibleElement &Visible = m_VisibleFrame.Elements()[HoveredIndex];
			const float GrabX = Visible.m_HorizontalPlacement == QmHudEditor::EHorizontalPlacement::TransformOrigin ? Visible.m_TargetUiRect.x : Visible.m_Rect.x;
			m_DragGrabOffset = vec2(Ui()->MouseX() - GrabX, Ui()->MouseY() - Visible.m_Rect.y);
			BeginUndoCapture();
		}
	}

	if(m_DraggingElement >= 0 && Ui()->MouseButton(0))
	{
		const int VisibleIndex = FindVisibleElementIndex(static_cast<EHudEditorElement>(m_DraggingElement));
		if(VisibleIndex >= 0)
		{
			const SVisibleElement &Visible = m_VisibleFrame.Elements()[VisibleIndex];
			SElementState &State = EnsureState(Visible.m_Element);
			State.BeginCustomPosition(Visible, *pUiScreen);
			const float Scale = State.Scale(Visible.m_Scalable);
			const float Width = Visible.m_BaseWidth * Scale;
			const float Height = Visible.m_BaseHeight * Scale;
			const float VisibleOffsetX = Visible.m_StateOffsetX * Scale;
			const float VisibleOffsetY = Visible.m_StateOffsetY * Scale;
			const SAlignmentReferences References = BuildAlignmentReferences(Visible.m_Element);
			// 点锚定以固定的变换原点拖动，内容增减不会改变鼠标抓取的基准。
			float X = Visible.m_Rect.x;
			if(Visible.m_HorizontalPlacement != QmHudEditor::EHorizontalPlacement::DefaultPosition)
			{
				const QmHudEditor::SSnapAxisResult SnapX = QmHudEditor::ResolveAxisSnapEx(Ui()->MouseX() - m_DragGrabOffset.x - VisibleOffsetX, Width, pUiScreen->x, pUiScreen->w, References.m_aXReferences.data(), References.m_XCount, VisibleOffsetX);
				ShowDragGuideX = SnapX.m_HasGuide;
				DragGuideX = SnapX.m_GuidePosition;
				X = SnapX.m_Position;
				State.m_PosXPermille = round_to_int(QmHudEditor::StoreAxisAnchor(X, Width, pUiScreen->x, pUiScreen->w, VisibleOffsetX) * POSITION_SCALE);
			}
			const QmHudEditor::SSnapAxisResult SnapY = QmHudEditor::ResolveAxisSnapEx(Ui()->MouseY() - m_DragGrabOffset.y - VisibleOffsetY, Height, pUiScreen->y, pUiScreen->h, References.m_aYReferences.data(), References.m_YCount, VisibleOffsetY);
			const float Y = SnapY.m_Position;
			ShowDragGuideY = SnapY.m_HasGuide;
			DragGuideY = SnapY.m_GuidePosition;
			if(QmHudEditor::CNamedElements::Named(Visible.m_Element))
				State.PlaceCaptured(Visible, *pUiScreen, vec2(X, Y));
			else
				State.m_PosYPermille = round_to_int(QmHudEditor::StoreAxisAnchor(Y, Height, pUiScreen->y, pUiScreen->h, VisibleOffsetY) * POSITION_SCALE);
			m_DirtyLayout = true;
		}
	}

	if(HoveredIndex >= 0)
	{
		const SVisibleElement &Visible = m_VisibleFrame.Elements()[HoveredIndex];
		SElementState &State = EnsureState(Visible.m_Element);
		int DeltaScale = 0;
		if(Visible.m_Scalable && Input()->KeyPress(KEY_MOUSE_WHEEL_UP))
			DeltaScale += 5;
		if(Visible.m_Scalable && Input()->KeyPress(KEY_MOUSE_WHEEL_DOWN))
			DeltaScale -= 5;
		if(DeltaScale != 0)
		{
			BeginUndoCapture();
			State.BeginCustomPosition(Visible, *pUiScreen);
			State.m_ScalePercent = std::clamp(State.m_ScalePercent + DeltaScale, MIN_SCALE_PERCENT, MAX_SCALE_PERCENT);
			if(QmHudEditor::CNamedElements::Named(Visible.m_Element))
				State.PlaceCaptured(Visible, *pUiScreen, Visible.m_Rect.TopLeft());
			else
				ClampStateToScreen(State, Visible.m_BaseWidth, Visible.m_BaseHeight, Visible.m_StateOffsetX, Visible.m_StateOffsetY);
			m_DirtyLayout = true;
			CommitUndoCapture();
			SaveLayoutConfig();
		}
	}

	float PrevX0 = 0.0f;
	float PrevY0 = 0.0f;
	float PrevX1 = 0.0f;
	float PrevY1 = 0.0f;
	Graphics()->GetScreen(&PrevX0, &PrevY0, &PrevX1, &PrevY1);
	Graphics()->MapScreen(pUiScreen->x, pUiScreen->y, pUiScreen->x + pUiScreen->w, pUiScreen->y + pUiScreen->h);

	if(m_DraggingElement >= 0 && (ShowDragGuideX || ShowDragGuideY))
	{
		// 虚线淡色辅助线走公共绘制，和设置页名牌预览保持同一套线型与颜色。
		const ColorRGBA GuideColor = QmDragGuideColor();
		if(ShowDragGuideX)
			QmDrawDragGuideLine(Graphics(), DragGuideX, pUiScreen->y, DragGuideX, pUiScreen->y + pUiScreen->h, GuideColor);
		if(ShowDragGuideY)
			QmDrawDragGuideLine(Graphics(), pUiScreen->x, DragGuideY, pUiScreen->x + pUiScreen->w, DragGuideY, GuideColor);
	}

	for(size_t i = 0; i < m_VisibleFrame.Elements().size(); ++i)
	{
		const bool Hovered = static_cast<int>(i) == HoveredIndex;
		const bool Dragging = m_DraggingElement >= 0 && static_cast<int>(m_VisibleFrame.Elements()[i].m_Element) == m_DraggingElement;
		if(!Hovered && !Dragging)
			continue;

		const ColorRGBA FillColor = Dragging ? ColorRGBA(1.0f, 0.75f, 0.15f, 0.10f) : (Hovered ? ColorRGBA(0.35f, 0.75f, 1.0f, 0.10f) : ColorRGBA(1.0f, 1.0f, 1.0f, 0.04f));
		const ColorRGBA BorderColor = Dragging ? ColorRGBA(1.0f, 0.82f, 0.20f, 0.95f) : (Hovered ? ColorRGBA(0.35f, 0.80f, 1.0f, 0.90f) : ColorRGBA(1.0f, 1.0f, 1.0f, 0.55f));
		const float BorderSize = Dragging ? 2.5f : 1.5f;
		m_VisibleFrame.Elements()[i].m_Rect.Draw(FillColor, IGraphics::CORNER_ALL, 6.0f);

		CUIRect Line = m_VisibleFrame.Elements()[i].m_Rect;
		Line.HSplitTop(BorderSize, &Line, nullptr);
		Line.Draw(BorderColor, IGraphics::CORNER_NONE, 0.0f);
		Line = m_VisibleFrame.Elements()[i].m_Rect;
		Line.HSplitBottom(BorderSize, nullptr, &Line);
		Line.Draw(BorderColor, IGraphics::CORNER_NONE, 0.0f);
		Line = m_VisibleFrame.Elements()[i].m_Rect;
		Line.VSplitLeft(BorderSize, &Line, nullptr);
		Line.Draw(BorderColor, IGraphics::CORNER_NONE, 0.0f);
		Line = m_VisibleFrame.Elements()[i].m_Rect;
		Line.VSplitRight(BorderSize, nullptr, &Line);
		Line.Draw(BorderColor, IGraphics::CORNER_NONE, 0.0f);
	}

	constexpr float HelpFontSize = 6.0f;
	constexpr float HelpPaddingX = 8.0f;
	constexpr float HelpPaddingY = 5.0f;
	constexpr float HelpLineHeight = 8.0f;
	const char *apHelpLines[] = {
		Localize("Drag HUD modules with the left mouse button"),
		Localize("Modules snap to screen edges, center lines and other HUD modules while dragging"),
		Localize("Use the mouse wheel on a hovered module to scale it by 5%"),
		Localize("Press Ctrl+Z to undo and Ctrl+Y to redo"),
		Localize("Press Esc to exit the HUD editor"),
	};
	float HelpWidth = 0.0f;
	for(const char *pLine : apHelpLines)
		HelpWidth = std::max(HelpWidth, TextRender()->TextWidth(HelpFontSize, pLine, -1, -1.0f));
	const float HelpHeight = HelpPaddingY * 2.0f + HelpLineHeight * (float)std::size(apHelpLines);
	const float HelpX = pUiScreen->x + (pUiScreen->w - (HelpWidth + HelpPaddingX * 2.0f)) * 0.5f;
	const float HelpY = pUiScreen->y + pUiScreen->h - HelpHeight - 10.0f;
	const CUIRect HelpRect{HelpX, HelpY, HelpWidth + HelpPaddingX * 2.0f, HelpHeight};
	DrawRoundedSurface(Ui(), HelpRect, ColorRGBA(0.03f, 0.04f, 0.06f, 0.78f), ColorRGBA(), 6.0f);
	for(size_t i = 0; i < std::size(apHelpLines); ++i)
	{
		TextRender()->Text(HelpX + HelpPaddingX, HelpY + HelpPaddingY + HelpLineHeight * i, HelpFontSize, apHelpLines[i], -1.0f);
	}

	{
		CUiScopedGaussianBlurSuppression GaussianBlurSuppression(Ui());
		ResetButton.Draw(ColorRGBA(0.03f, 0.04f, 0.06f, 0.78f), IGraphics::CORNER_ALL, 6.0f);
		Ui()->DoLabel(&ResetButton, Localize("Reset default"), 8.0f, TEXTALIGN_MC);
	}

	// 手机：选中的元素右下角画缩放把手，指示这里可以拖。
	if(QmUiMobilePlatform() && MobileSelectedIndex >= 0)
	{
		const SVisibleElement &Selected = m_VisibleFrame.Elements()[MobileSelectedIndex];
		const CUIRect Outline = {Selected.m_Rect.x - 1.0f, Selected.m_Rect.y - 1.0f, Selected.m_Rect.w + 2.0f, Selected.m_Rect.h + 2.0f};
		Outline.Draw(ColorRGBA(0.25f, 0.62f, 1.0f, 0.18f), IGraphics::CORNER_ALL, 4.0f);
		MobileScaleHandle.Draw(ColorRGBA(0.25f, 0.62f, 1.0f, 0.9f), IGraphics::CORNER_ALL, 6.0f);
		// 右下角三根斜线：各平台通用的「拖这里缩放」角标，不依赖某个图标语义。
		{
			Graphics()->LinesBegin();
			Graphics()->SetColor(1.0f, 1.0f, 1.0f, 0.95f);
			const vec2 Corner = {MobileScaleHandle.x + MobileScaleHandle.w - 5.0f, MobileScaleHandle.y + MobileScaleHandle.h - 5.0f};
			for(int i = 0; i < 3; i++)
			{
				const float Offset = 4.5f * i;
				const IGraphics::CLineItem Grip(Corner.x - 6.0f - Offset, Corner.y, Corner.x, Corner.y - 6.0f - Offset);
				Graphics()->LinesDraw(&Grip, 1);
			}
			Graphics()->LinesEnd();
		}
	}

	// 手机上是手指直接点，不画鼠标箭头。
	if(!QmUiMobilePlatform())
		RenderTools()->RenderCursor(Ui()->MousePos(), 24.0f);

	Graphics()->MapScreen(PrevX0, PrevY0, PrevX1, PrevY1);
	Ui()->FinishCheck();
	m_InteractionUiActive = false;
}
