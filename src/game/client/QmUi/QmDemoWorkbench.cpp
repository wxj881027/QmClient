#include "QmDemoWorkbench.h"

#include "UiButtons.h"
#include "UiForms.h"
#include "UiTheme.h"

#include <base/time.h>

#include <engine/shared/video.h>
#include <engine/storage.h>

#include <game/client/components/menus.h>
#include <game/client/components/qmclient/demo_ui.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

#include <algorithm>
#include <cmath>
#include <utility>

using namespace FontIcons;

namespace
{
	using namespace ui_token;

	CUIRect TakeRow(CUIRect &View, float Height = settings::ROW_HEIGHT)
	{
		CUIRect Row;
		View.HSplitTop(Height, &Row, &View);
		View.HSplitTop(std::min(settings::ROW_GAP, std::max(0.0f, View.h)), nullptr, &View);
		return Row;
	}

	CUIRect TakeColumn(CUIRect &Row, int Remaining)
	{
		CUIRect Button;
		const float Gap = std::min(spacing::XS, Row.w / (2.0f * Remaining));
		Row.VSplitLeft((Row.w - Gap * (Remaining - 1)) / Remaining, &Button, &Row);
		if(Remaining > 1)
			Row.VSplitLeft(Gap, nullptr, &Row);
		return Button;
	}

	void Label(CUi &Ui, const CUIRect &Rect, const char *pText, float Size = font::BODY, int Align = TEXTALIGN_ML)
	{
		Ui.DoLabel(&Rect, pText, Size, Align, {.m_MaxWidth = Rect.w, .m_EllipsisAtEnd = true});
	}

	std::span<const int> Markers(const IDemoPlayer::CInfo &Info)
	{
		return {Info.m_aTimelineMarkers, static_cast<size_t>(std::clamp(Info.m_NumTimelineMarkers, 0, static_cast<int>(std::size(Info.m_aTimelineMarkers))))};
	}
}

void QmDemoClipName(const qm_demo_clips::SClip &Clip, char *pBuffer, size_t Size)
{
	if(Clip.m_Name.empty())
		str_format(pBuffer, Size, Localize("Clip %d"), Clip.m_Id);
	else
		str_copy(pBuffer, Clip.m_Name.c_str(), Size);
}

void QmDemoClipTime(int64_t Ticks, int TickSpeed, char *pBuffer, size_t Size)
{
	str_time(qm_demo_clips::ToCentiseconds(Ticks, TickSpeed), TIME_MINS_CENTISECS, pBuffer, Size);
}

void CMenus::SyncDemoClips()
{
	const bool Online = GameClient()->ReplaySessionStatus().ViewMode();
	if((!Online && Client()->State() != IClient::STATE_DEMOPLAYBACK) || Client()->PoseSessionActive())
		return;
	const IDemoPlayer *pPlayer = PlaybackPlayer();
	const auto &Info = *pPlayer->BaseInfo();
	if(!pPlayer->IsPlaying() || Info.m_LiveDemo || !pPlayer->Filename()[0] ||
		(m_DemoWorkbench.m_Online == Online && m_DemoWorkbench.m_Filename == pPlayer->Filename()))
		return;
	const auto Bounds = Online ? GameClient()->m_RankGhost.ViewDemoBounds() :
				     std::optional<SDemoSliceSegment>{{Info.m_FirstTick, Info.m_LastTick}};
	if(!Bounds || Bounds->m_EndTick <= Bounds->m_StartTick)
		return;

	ResetDemoWorkbench();
	auto &Work = m_DemoWorkbench;
	Work.m_Online = Online;
	Work.m_Filename = pPlayer->Filename();
	Work.m_Source = qm_demo_clips::ResolveSource(*Storage(), Work.m_Filename.c_str(), Online ? IStorage::TYPE_SAVE : Client()->DemoSourceStorageType());
	std::vector<qm_demo_clips::SClip> vClips;
	if(!Online && !Work.m_Source.empty())
		Work.m_LoadFailed = qm_demo_clips::LoadDraft(*Storage(), Work.m_Source, vClips) == qm_demo_clips::EDraftLoad::FAILED;
	Work.m_Clips.Reset(Bounds->m_StartTick, Bounds->m_EndTick, std::move(vClips));
	Work.m_Timeline.Reset(Bounds->m_StartTick, Bounds->m_EndTick);
}

void CMenus::SaveDemoClips()
{
	auto &Work = m_DemoWorkbench;
	if(Work.m_Online || Work.m_Source.empty() || Work.m_SavedRevision == Work.m_Clips.Revision())
		return;
	Work.m_SaveFailed = !qm_demo_clips::SaveDraft(*Storage(), Work.m_Source, Work.m_Clips.Clips());
	if(!Work.m_SaveFailed)
	{
		Work.m_SavedRevision = Work.m_Clips.Revision();
		Work.m_LoadFailed = false;
	}
	Work.m_SaveRetry = time_get() + time_freq();
}

void CMenus::ResetDemoWorkbench()
{
	if(!m_DemoWorkbench.m_Filename.empty())
		SaveDemoClips();
	SetDemoWorkbenchExpanded(false);
	auto &Work = m_DemoWorkbench;
	Work.m_Display = {};
	Work.m_Filename.clear();
	Work.m_Source.clear();
	Work.m_Online = false;
	Work.m_Clips.Reset(0, 0);
	Work.m_Preview.Reset();
	Work.m_SavedRevision = 0;
	Work.m_SaveRetry = 0;
	Work.m_LoadFailed = false;
	Work.m_SaveFailed = false;
	Work.m_Panel = SQmDemoWorkbench::EPanel::TIMELINE;
	Work.m_InspectorScroll.Reset();
	Work.m_Help = false;
	Work.m_ClipButtons.clear();
	Work.m_TimelineScroll.Reset();
	Work.m_ClipScroll.Reset();
}

void CMenus::SetDemoWorkbenchExpanded(bool Expanded)
{
	auto &Work = m_DemoWorkbench;
	if(Work.m_Expanded == Expanded)
		return;
	Work.m_Expanded = Expanded;
	if(!Expanded)
		ReleaseDemoFrame();
	m_DemoDisplayExpanded = false;
	GameClient()->m_DemoCamera.SetPanelOpen(Expanded && Work.CameraPanel());
	Work.m_RangeStart = -1;
	Ui()->ReleaseActiveTextInput(&Work.m_RenameInput);
	Work.m_RenameId = 0;
	Work.m_TrimId = 0;
	Work.m_RenameFocus = false;
	Work.m_Scrubbing = false;
	Ui()->ClosePopupMenu(&Work.m_ContextPopup);
	Ui()->SetActiveItem(nullptr);
	if(Expanded && !Work.m_Online)
		SetActive(true);
}

const qm_demo_display::SWorkbenchDisplay &CMenus::DemoDisplay() const
{
	static const qm_demo_display::SWorkbenchDisplay Default;
	return Client()->State() == IClient::STATE_DEMOPLAYBACK && !m_DemoWorkbench.m_Online && !Client()->PoseSessionActive() ?
		       m_DemoWorkbench.m_Display :
		       Default;
}

int CMenus::EntityOverlay() const
{
	return DemoDisplay().Overlay(g_Config.m_ClOverlayEntities);
}

void CMenus::SetDemoClipPoint(bool In, int Tick)
{
#if defined(CONF_VIDEORECORDER)
	if(IVideo::Current() || Client()->ClipVideoExportActive())
		return;
#endif
	SyncDemoClips();
	if(m_DemoWorkbench.m_Source.empty() || m_Popup != POPUP_NONE)
		return;
	m_DemoWorkbench.m_Preview.Reset();
	m_DemoWorkbench.m_Clips.SetPoint(In, Tick);
}

void CMenus::PreviewDemoClips(bool All)
{
	auto &Work = m_DemoWorkbench;
	if(Work.m_Preview.Active())
	{
		Work.m_Preview.Reset();
		PlaybackPlayer()->Pause();
		return;
	}
	std::vector<SDemoSliceSegment> vRanges;
	if(All)
		vRanges = Work.m_Clips.Ranges();
	else if(const auto *pClip = Work.m_Clips.Find(Work.m_Clips.Selected()); pClip && pClip->Complete())
		vRanges.push_back({pClip->m_StartTick, pClip->m_EndTick});
	const int Tick = Work.m_Preview.Start(std::move(vRanges));
	if(Tick < 0)
		return;
	Work.m_PreviewRevision = Work.m_Clips.Revision();
	HandleDemoSeeking(-1.0f, 0.0f, Tick, true);
	if(PlaybackPlayer()->IsPlaying())
		PlaybackPlayer()->Unpause();
}

void CMenus::AdvanceDemoClipPreview()
{
	if(!m_DemoWorkbench.m_Preview.Active() || (m_DemoWorkbench.m_Online ? !GameClient()->ReplaySessionStatus().ViewMode() : Client()->State() != IClient::STATE_DEMOPLAYBACK) || !PlaybackPlayer()->IsPlaying())
		return;
	if(m_DemoWorkbench.m_PreviewRevision != m_DemoWorkbench.m_Clips.Revision())
	{
		m_DemoWorkbench.m_Preview.Reset();
		PlaybackPlayer()->Pause();
		return;
	}
	const int Current = PlaybackPlayer()->BaseInfo()->m_CurrentTick;
	const auto Step = m_DemoWorkbench.m_Preview.Advance(Current);
	if(Step.m_Tick < 0)
		return;
	if(Step.m_Tick != Current)
		HandleDemoSeeking(-1.0f, 0.0f, Step.m_Tick, true);
	if(Step.m_Stop)
		PlaybackPlayer()->Pause();
	else
		PlaybackPlayer()->Unpause();
}

void CMenus::DemoExportLabel(char *pBuffer, size_t Size) const
{
	const int Enabled = m_DemoWorkbench.m_Clips.Summary().m_Enabled;
	if(m_DemoWorkbench.m_Clips.Clips().empty())
		str_copy(pBuffer, Localize("Export full replay"), Size);
	else
		str_format(pBuffer, Size, Localize("Export (%d clips)"), Enabled);
}

void CMenus::RenderDemoPlayerActions(CUIRect View, bool Enabled)
{
	CUIRect Edit = TakeColumn(View, 2);
	static CButtonContainer s_Edit, s_Export;
	char aLabel[96];
	str_format(aLabel, sizeof(aLabel), Localize("Edit (%d clips)"), static_cast<int>(m_DemoWorkbench.m_Clips.Clips().size()));
	if(DoButton_Menu(&s_Edit, Localize("Work mode"), Enabled ? 0 : -1, &Edit, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL,
		   ui_token::radius::BASE, 0.0f, Ui()->QmControlTheme().m_Accent, nullptr, ui_token::font::SMALL) &&
		Enabled)
		SetDemoWorkbenchExpanded(true);
	GameClient()->m_Tooltips.DoToolTip(&s_Edit, &Edit, aLabel);
	DemoExportLabel(aLabel, sizeof(aLabel));
	const bool Export = Enabled && (m_DemoWorkbench.m_Clips.Clips().empty() || m_DemoWorkbench.m_Clips.Summary().m_Enabled > 0);
	if(DoButton_Menu(&s_Export, aLabel, Export ? 0 : -1, &View, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL,
		   ui_token::radius::BASE, 0.0f, Ui()->QmControlTheme().m_Accent, nullptr, ui_token::font::SMALL) &&
		Export)
		OpenPlayerDemoExport();
}

void CMenus::RenderDemoClipHighlights(CUIRect SeekBar, float Rounding)
{
	using namespace ui_token;
	const auto &Clips = m_DemoWorkbench.m_Clips;
	if(Clips.Last() <= Clips.First())
		return;
	const float TrackWidth = std::max(0.0f, SeekBar.w - 2.0f * Rounding);
	const auto X = [&](int Tick) {
		return SeekBar.x + Rounding + TrackWidth * (Tick - Clips.First()) / (Clips.Last() - Clips.First());
	};
	const auto Accent = Ui()->QmControlTheme().m_Accent;
	for(const auto &Clip : Clips.Clips())
	{
		if(Clip.Complete())
		{
			const float Start = X(Clip.m_StartTick);
			const CUIRect Bar{Start, SeekBar.y, X(Clip.m_EndTick) - Start, SeekBar.h};
			Bar.Draw(Accent.WithAlpha(Clip.m_Enabled ? replay::CLIP_FILL_ALPHA : replay::CLIP_SKIPPED_ALPHA), IGraphics::CORNER_ALL, radius::TIGHT);
		}
		else
		{
			const int Tick = std::max(Clip.m_StartTick, Clip.m_EndTick);
			if(Tick >= 0)
			{
				const CUIRect Point{X(Tick), SeekBar.y, replay::WORKBENCH_MARKER_WIDTH, SeekBar.h};
				Point.Draw(color::WARNING, IGraphics::CORNER_NONE, 0.0f);
			}
		}
	}
}

void CMenus::ReleaseDemoFrame()
{
	auto &Work = m_DemoWorkbench;
	if(Work.m_FrameVersion != Graphics()->GraphicsResourcesResetVersion())
		Work.m_Frame.Invalidate();
	else if(Work.m_Frame.IsValid())
		Graphics()->DestroyRenderTarget(&Work.m_Frame);
	Work.m_FrameVersion = Graphics()->GraphicsResourcesResetVersion();
	Work.m_FrameSize = ivec2(0, 0);
	if(Ui()->IsActiveItem(&Work.m_CanvasId))
		Ui()->SetActiveItem(nullptr);
}

bool CMenus::CaptureDemoFrame(const CUIRect &Image)
{
	auto &Work = m_DemoWorkbench;
	if(!Graphics()->IsBackbufferCaptureSupported() || !Graphics()->IsRenderTargetSupported() || Image.w <= 0.0f || Image.h <= 0.0f)
		return false;

	// 在菜单和快捷键提示绘制前直接从 GPU 取本帧，复用已有相机、多人同框和 HUD 的合成结果。
	const float Scale = Graphics()->ScreenHeight() / Ui()->Screen()->h;
	const ivec2 Size(std::max(1, round_to_int(Image.w * Scale)), std::max(1, round_to_int(Image.h * Scale)));
	if(Work.m_FrameVersion != Graphics()->GraphicsResourcesResetVersion() || Work.m_FrameSize != Size)
	{
		ReleaseDemoFrame();
		Work.m_FrameSize = Size;
		Work.m_Frame = Graphics()->CreateRenderTarget(Size.x, Size.y);
	}
	Ui()->FlushQuadBatch();
	return Work.m_Frame.IsValid() && Graphics()->CaptureBackbufferToRenderTarget(Work.m_Frame);
}

void CMenus::HandleDemoCanvas(const CUIRect &Image)
{
	auto &Work = m_DemoWorkbench;
	if(Work.m_Online || !Work.CameraPanel() || Ui()->RenderOnly() || Ui()->IsPopupOpen() || m_Popup != POPUP_NONE)
		return;
	const vec2 Pointer = Ui()->MousePos();
	const bool Hover = Ui()->MouseHovered(&Image);
	const bool Dragging = Ui()->CheckActiveItem(&Work.m_CanvasId);
	if(Dragging && !Ui()->MouseButton(0))
	{
		Ui()->SetActiveItem(nullptr);
		return;
	}
	if(!Dragging && (!Hover || Ui()->ActiveItem()))
		return;

	float Wheel = 0.0f;
	Ui()->RegisterWheelOwner(&Work.m_CanvasId, EUiWheelOwnerPriority::COMPOSITE_CONTROL, Image, !Dragging);
	if(!Dragging && Ui()->MouseButtonClicked(0))
	{
		Work.m_LastPointer = Pointer;
		Ui()->SetActiveItem(&Work.m_CanvasId);
		return;
	}
	if(Dragging && Pointer == Work.m_LastPointer)
		return;
	if(!Dragging && (!Ui()->TryConsumeWheel(&Work.m_CanvasId, &Wheel) || Wheel == 0.0f))
		return;

	auto &Path = GameClient()->m_DemoCamera;
	auto &Camera = GameClient()->m_Camera;
	if(!Path.Editing() || GameClient()->m_DemoSpecId != SPEC_FREEVIEW || GameClient()->m_MultiView.IsActivated())
	{
		// 接管当前构图，避免多人同框退出时的默认缩放覆盖第一次拖动。
		if(GameClient()->m_MultiView.IsActivated())
			GameClient()->m_MultiView.OnReset();
		Path.BeginEditing();
		if(!Path.Editing())
			return;
	}
	PlaybackPlayer()->Pause();
	Work.m_Preview.Reset();
	vec2 World;
	const float Zoom = Camera.m_Zoom;
	Graphics()->CalcScreenParams(Graphics()->GameScreenAspect(), Zoom, &World.x, &World.y);
	const vec2 Center = Camera.m_Center;
	if(!Dragging)
		Camera.SetDemoView(Center, Zoom * CCamera::ZoomStepsToValue(Wheel > 0.0f ? 1.0f : -1.0f));
	const vec2 Target = qm_demo_ui::PreviewCenter(Center, World, Image, Dragging ? Work.m_LastPointer : Pointer, Pointer, Camera.m_Zoom / Zoom);
	Camera.SetDemoView(Target, Camera.m_Zoom);
	Camera.SetViewWorld(Target);
	Work.m_LastPointer = Pointer;
}

void CMenus::SetDemoPanel(SQmDemoWorkbench::EPanel Panel)
{
	auto &Work = m_DemoWorkbench;
	if(Work.m_Panel == Panel)
		return;
	const bool WasCamera = Work.CameraPanel();
	Work.m_Panel = Panel;
	if(WasCamera != Work.CameraPanel())
		GameClient()->m_DemoCamera.SetPanelOpen(Work.CameraPanel());
	Work.m_InspectorScroll.Reset();
	Work.m_RenameId = 0;
	Work.m_RenameFocus = false;
	Ui()->ReleaseActiveTextInput(&Work.m_RenameInput);
}

void CMenus::RenderDemoInspector(CUIRect View, bool Columns)
{
	using namespace ui_token;
	using EPanel = SQmDemoWorkbench::EPanel;
	auto &Work = m_DemoWorkbench;
	const int First = Columns ? 1 : 0;
	const int Count = (Work.m_Online ? 3 : 4) - First;
	const int Current = std::max(0, static_cast<int>(Work.m_Panel) - First);
	const char *apTabs[] = {Localize("Timeline"), Localize("Clip list"), Localize("Demo display"), Localize("Camera path")};
	static CButtonContainer s_aTabs[4];
	const CUIRect Tabs = TakeRow(View, std::min(settings::ROW_HEIGHT, View.h));
	const int Selected = DoSegmentedChoice(s_aTabs + First, apTabs + First, Count, Current, Tabs, radius::BASE, nullptr, font::SMALL);
	if(Selected != Current)
		SetDemoPanel(static_cast<EPanel>(Selected + First));
	if(View.h <= 0.0f)
		return;
	if(!Columns && Work.m_Panel == EPanel::TIMELINE)
		RenderDemoTimeline(View);
	else if(Work.m_Panel == EPanel::CLIPS || Work.m_Panel == EPanel::TIMELINE)
		RenderDemoClipList(View);
	else
	{
		CScrollRegionParams Params = QmScrollRegionParamsForSize(EQmScrollSize::MEDIUM, ResolveSettingsContentMetrics(View.w).m_UiScale);
		Work.m_InspectorScroll.Begin(&View, &Params);
		const bool Enabled = !Ui()->IsPopupOpen();
		if(Work.CameraPanel())
		{
			View.h = qm_demo_ui::CAMERA_HEIGHT;
			Work.m_InspectorScroll.AddRect(View);
			RenderDemoCameraPanel(View, Enabled);
			if(Work.m_Frame.IsValid() && Graphics()->IsBackbufferCaptureSupported())
			{
				const CUIRect Hint{View.x, View.y + View.h + settings::ROW_GAP, View.w, settings::ROW_HEIGHT};
				Work.m_InspectorScroll.AddRect(Hint);
				Label(*Ui(), Hint, Localize("Drag to pan, scroll to zoom. Add a keyframe to keep this view."), font::CAPTION);
			}
		}
		else
		{
			if(!Work.m_Online)
			{
				auto &Display = Work.m_Display;
				const auto Choice = [&](const char *pText, int &Value, CButtonContainer *pButtons, const char *const *ppLabels) {
					CUIRect Row = TakeRow(View), Title;
					Row.VSplitLeft(Row.w * 0.3f, &Title, &Row);
					Label(*Ui(), Title, pText, font::SMALL);
					Value = DoSegmentedChoice(pButtons, ppLabels, 3, Value, Row, radius::BASE, nullptr, font::SMALL);
				};
				static CButtonContainer s_aEntity[3], s_aNames[3], s_Clean;
				const char *apEntities[] = {Localize("Default"), Localize("Map"), Localize("Entities")};
				const char *apNames[] = {Localize("Default"), Localize("Off"), Localize("All")};
				Choice(Localize("Entity layer"), Display.m_Entities, s_aEntity, apEntities);
				Choice(Localize("Nameplates"), Display.m_Names, s_aNames, apNames);
				const CUIRect Clean = TakeRow(View);
				if(DoButton_CheckBox(&s_Clean, Localize("Render demo only"), Display.m_Clean, &Clean, font::SMALL))
					Display.m_Clean = !Display.m_Clean;
			}
			View.h = qm_demo_ui::DISPLAY_HEIGHT;
			Work.m_InspectorScroll.AddRect(View);
			RenderDemoDisplaySettings(View, Enabled && !Work.m_Display.m_Clean);
		}
		Work.m_InspectorScroll.End();
	}
}

void CMenus::RenderDemoWorkbench(CUIRect Screen)
{
	using namespace ui_token;
	auto &Work = m_DemoWorkbench;
	auto Layout = qm_demo_ui::WorkbenchLayout(Screen, Graphics()->ScreenAspect(), true, Work.CameraPanel());
	if(Layout.m_Header.h <= 0.0f || Layout.m_Header.w <= 0.0f)
		return;
	AddMenuHitRegion(Screen);
	if(Work.m_Online)
		m_OnlineReplayPanelRect = Screen;
	CUiScopedGaussianBlurSuppression NoBlur(Ui());
	const bool Captured = CaptureDemoFrame(Layout.m_Image);
	if(Captured)
	{
		Screen.Draw(ResolveConfiguredInterfaceSurface().WithAlpha(1.0f), IGraphics::CORNER_NONE, 0.0f);
		Layout.m_Canvas.Draw(color::PREVIEW_BACKDROP, IGraphics::CORNER_ALL, radius::BASE);
		Ui()->FlushQuadBatch();
		IGraphics::SRenderTargetDrawParams Params;
		Params.m_X = Layout.m_Image.x;
		Params.m_Y = Layout.m_Image.y;
		Params.m_W = Layout.m_Image.w;
		Params.m_H = Layout.m_Image.h;
		Params.m_Opaque = true;
		Graphics()->DrawRenderTarget(Work.m_Frame, Params);
		HandleDemoCanvas(Layout.m_Image);
	}
	else
	{
		// 不支持抓取的后端保留原始世界画面，所有面板共用底部小区域。
		Layout = qm_demo_ui::WorkbenchLayout(Screen, Graphics()->ScreenAspect(), false, Work.CameraPanel());
		RenderDemoCard(Layout.m_Header);
		RenderDemoCard(Layout.m_Transport);
	}

	CUIRect Header = Layout.m_Header;
	const float Gap = std::min(spacing::XS, Header.w * 0.015f);
	const float Size = std::min(Header.h, Header.w * 0.09f);
	const auto Right = [&](float Width) {
		CUIRect Item;
		Header.VSplitRight(Width, &Header, &Item);
		Header.VSplitRight(Gap, &Header, nullptr);
		return Item;
	};
	const auto Icon = [&](CButtonContainer &Id, EQmIcon Symbol, const char *pFallback, const char *pText, bool Enabled = true) {
		const CUIRect Button = Right(Size);
		GameClient()->m_Tooltips.DoToolTip(&Id, &Button, pText);
		return Ui()->DoButton_QmIcon(&Id, Symbol, pFallback, 0, &Button, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, Enabled, std::nullopt, true) && Enabled;
	};
	static CButtonContainer s_Close, s_Collapse, s_Export, s_Undo, s_Redo, s_Help;
	if(Icon(s_Close, EQmIcon::CLOSE, FONT_ICON_XMARK, Localize("Close")))
	{
		if(Work.m_Online)
		{
			ResetDemoWorkbench();
			GameClient()->m_RankGhost.ViewStop();
		}
		else
		{
			Client()->Disconnect();
			SetMenuPage(PAGE_DEMOS);
			DemolistOnUpdate(false);
		}
		return;
	}
	if(Icon(s_Collapse, EQmIcon::CHEVRON_DOWN, FONT_ICON_CHEVRON_DOWN, Localize("Collapse")))
	{
		SetDemoWorkbenchExpanded(false);
		return;
	}
	char aExport[96];
	DemoExportLabel(aExport, sizeof(aExport));
	const CUIRect Export = Right(std::min(Layout.m_Header.w * 0.3f, TextRender()->TextWidth(font::SMALL, aExport) + 2.0f * spacing::MD));
	const bool ExportEnabled = Work.m_Clips.Clips().empty() || Work.m_Clips.Summary().m_Enabled > 0;
	GameClient()->m_Tooltips.DoToolTip(&s_Export, &Export, aExport);
	if(DoButton_Menu(&s_Export, aExport, ExportEnabled ? 0 : -1, &Export, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL,
		   radius::BASE, 0.0f, Ui()->QmControlTheme().m_Accent, nullptr, font::SMALL) && ExportEnabled)
	{
		OpenPlayerDemoExport();
		return;
	}
	if(Icon(s_Help, EQmIcon::QUESTION, FONT_ICON_QUESTION, Localize("Help")))
		Work.m_Help = !Work.m_Help;
	if(Icon(s_Redo, EQmIcon::ARROW_ROTATE_RIGHT, FONT_ICON_ARROW_ROTATE_RIGHT, Localize("Redo", "Demo workbench"), Work.m_Clips.CanRedo()) && Work.m_Clips.Redo())
		Work.m_Preview.Reset();
	if(Icon(s_Undo, EQmIcon::ARROW_ROTATE_LEFT, FONT_ICON_ARROW_ROTATE_LEFT, Localize("Undo", "Demo workbench"), Work.m_Clips.CanUndo()) && Work.m_Clips.Undo())
		Work.m_Preview.Reset();

	const char *pSave = Work.m_SaveFailed                               ? Localize("Draft save failed") :
			    Work.m_LoadFailed                               ? Localize("Draft load failed") :
			    Work.m_SavedRevision != Work.m_Clips.Revision() ? Localize("Saving draft") :
									      Localize("Draft autosaved");
	if(Work.m_Help)
		Label(*Ui(), Header, Localize("I / O: in / out    N: new    S: split    P / Shift+P: preview    Alt: disable snap    Shift: fine seek"), font::CAPTION);
	else
	{
		if(!Work.m_Online && (Layout.m_Columns || Work.m_SaveFailed || Work.m_LoadFailed))
		{
			const CUIRect Save = Right(std::min(Header.w * 0.5f, TextRender()->TextWidth(font::CAPTION, pSave) + spacing::SM));
			Label(*Ui(), Save, pSave, font::CAPTION, TEXTALIGN_MC);
		}
		char aName[IO_MAX_PATH_LENGTH], aDisplayName[IO_MAX_PATH_LENGTH + 16];
		PlaybackPlayer()->GetDemoName(aName, sizeof(aName));
		qm_demo_ui::DemoDisplayFilename(aName, aDisplayName, sizeof(aDisplayName));
		Label(*Ui(), Header, aDisplayName, font::HEADLINE);
	}

	RenderDemoTransport(Layout.m_Transport);
	const auto Panel = [&](CUIRect Rect) {
		if(Captured)
			Rect.Draw(color::SURFACE_HIGHLIGHT, IGraphics::CORNER_ALL, radius::BASE);
		else
			RenderDemoCard(Rect);
		Rect.Margin(std::min({panel::PADDING, Rect.w * 0.2f, Rect.h * 0.2f}), &Rect);
		return Rect;
	};
	if(Layout.m_Columns)
	{
		RenderDemoInspector(Panel(Layout.m_Inspector), true);
		RenderDemoTimeline(Panel(Layout.m_Dock));
	}
	else
		RenderDemoInspector(Panel(Layout.m_Dock), false);
}

void CMenus::RenderDemoTransport(CUIRect Tools)
{
	using namespace ui_token;
	const auto &Info = *PlaybackPlayer()->BaseInfo();
	char aPosition[32], aDuration[32], aTime[96];
	QmDemoClipTime(Info.m_CurrentTick - Info.m_FirstTick, Client()->GameTickSpeed(), aPosition, sizeof(aPosition));
	QmDemoClipTime(Info.m_LastTick - Info.m_FirstTick, Client()->GameTickSpeed(), aDuration, sizeof(aDuration));
	str_format(aTime, sizeof(aTime), "%s / %s  ×%g", aPosition, aDuration, Info.m_Speed);
	const float TimeWidth = std::min(Tools.w * 0.45f, TextRender()->TextWidth(font::SMALL, aTime) + 2.0f * spacing::SM);
	const CUIRect Time{Tools.x + Tools.w - TimeWidth, Tools.y, TimeWidth, Tools.h};
	Label(*Ui(), Time, aTime, font::SMALL, TEXTALIGN_MR);
	const float TransportGap = std::min(spacing::XS, Tools.w * 0.02f);
	const CUIRect TransportArea{Tools.x, Tools.y, std::max(0.0f, Time.x - Tools.x - TransportGap), Tools.h};
	const float TransportSize = std::min(Tools.h, std::max(0.0f, (TransportArea.w - 6.0f * TransportGap) / 7.0f));
	const float TransportGroupWidth = 7.0f * TransportSize + 6.0f * TransportGap;
	const float TransportX = TransportArea.x + std::max(0.0f, (TransportArea.w - TransportGroupWidth) * 0.5f);
	static CButtonContainer s_aTransport[7];
	int TransportIndex = 0;
	const auto Transport = [&](EQmIcon Icon, const char *pIcon, const char *pTip) {
		const int Index = TransportIndex++;
		auto &Id = s_aTransport[Index];
		CUIRect Button = {TransportX + Index * (TransportSize + TransportGap), Tools.y + (Tools.h - TransportSize) * 0.5f, TransportSize, TransportSize};
		GameClient()->m_Tooltips.DoToolTip(&Id, &Button, pTip);
		return Ui()->DoButton_QmIcon(&Id, Icon, pIcon, 0, &Button, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, true, std::nullopt, true);
	};
	if(Transport(EQmIcon::BACKWARD_FAST, FONT_ICON_BACKWARD_FAST, Localize("Go back one marker")))
	{
		int Previous = Info.m_FirstTick;
		for(int Tick : Markers(Info))
			if(Tick < Info.m_CurrentTick)
				Previous = std::max(Previous, Tick);
		DemoSeekToTick(Previous);
	}
	if(Transport(EQmIcon::BACKWARD_STEP, FONT_ICON_BACKWARD_STEP, Localize("Go back one tick")))
		DemoSeekTick(IDemoPlayer::TICK_PREVIOUS);
	if(Transport(Info.m_Paused ? EQmIcon::PLAY : EQmIcon::PAUSE, Info.m_Paused ? FONT_ICON_PLAY : FONT_ICON_PAUSE,
		   Info.m_Paused ? Localize("Play the current demo") : Localize("Pause the current demo")))
	{
		if(Info.m_Paused)
			PlaybackPlayer()->Unpause();
		else
			PlaybackPlayer()->Pause();
	}
	if(Transport(EQmIcon::FORWARD_STEP, FONT_ICON_FORWARD_STEP, Localize("Go forward one tick")))
		DemoSeekTick(IDemoPlayer::TICK_NEXT);
	if(Transport(EQmIcon::FORWARD_FAST, FONT_ICON_FORWARD_FAST, Localize("Go forward one marker")))
	{
		int Next = Info.m_LastTick;
		for(int Tick : Markers(Info))
			if(Tick > Info.m_CurrentTick)
				Next = std::min(Next, Tick);
		DemoSeekToTick(Next);
	}
	if(Transport(EQmIcon::CHEVRON_DOWN, FONT_ICON_CHEVRON_DOWN, Localize("Slow down the demo")))
		PlaybackPlayer()->AdjustSpeedIndex(-1);
	if(Transport(EQmIcon::CHEVRON_UP, FONT_ICON_CHEVRON_UP, Localize("Speed up the demo")))
		PlaybackPlayer()->AdjustSpeedIndex(1);
}

void CMenus::RenderDemoTimeline(CUIRect View)
{
	using namespace ui_token;
	auto &Work = m_DemoWorkbench;
	auto &Clips = Work.m_Clips;
	auto &Timeline = Work.m_Timeline;
	const auto &Info = *PlaybackPlayer()->BaseInfo();
	const auto Accent = Ui()->QmControlTheme().m_Accent;

	CScrollRegionParams TimelineScrollParams = QmScrollRegionParamsForSize(EQmScrollSize::MEDIUM, ResolveSettingsContentMetrics(View.w).m_UiScale);
	TimelineScrollParams.m_ScrollbarAlwaysReserved = true;
	Work.m_TimelineScroll.Begin(&View, &TimelineScrollParams);
	// 矮屏由滚动区裁剪，轨道高度不随视口压缩。
	View.h = replay::WORKBENCH_HEIGHT;
	CUIRect Buttons = TakeRow(View);
	const bool Wrapped = View.w < replay::WORKBENCH_WRAP_WIDTH;
	CUIRect ExtraButtons;
	if(Wrapped)
		ExtraButtons = TakeRow(View);
	const CUIRect Ruler = TakeRow(View);
	const CUIRect MarkerRow = TakeRow(View, spacing::MD);
	const CUIRect ClipRow = TakeRow(View, replay::WORKBENCH_CLIP_ROW);
	const CUIRect Navigation = TakeRow(View, spacing::LG);
	CUIRect CameraRow{};
	if(Work.CameraPanel())
		CameraRow = TakeRow(View);
	Work.m_TimelineScroll.AddRect(Work.CameraPanel() ? CameraRow : Navigation);

	const char *apActionLabels[8] = {
		Localize("New clip"),
		Localize("Full-length clip"),
		Localize("Clips from markers"),
		Localize("Set in point"),
		Localize("Set out point"),
		Localize("Split at playhead"),
		Localize("Fit full replay"),
		Localize("Focus clip"),
	};
	static CButtonContainer s_aActions[8];
	CUIRect aActionRects[8];
	const auto ActionMetrics = ResolveSettingsContentMetrics(std::max(0.0f, Buttons.w));
	static ui_widget::SSettingsActionGroupState s_ActionStates[2];
	if(Wrapped)
	{
		const auto Layout1 = ui_widget::PrepareSettingsActionGroup(*Ui(), s_ActionStates[0], Buttons, apActionLabels, 4, ActionMetrics, ESettingsActionGroupWidth::CONTENT);
		const auto Layout2 = ui_widget::PrepareSettingsActionGroup(*Ui(), s_ActionStates[1], ExtraButtons, apActionLabels + 4, 4, ActionMetrics, ESettingsActionGroupWidth::CONTENT);
		for(int i = 0; i < 4; ++i)
		{
			aActionRects[i] = Layout1.m_aButtons[i];
			aActionRects[i + 4] = Layout2.m_aButtons[i];
		}
	}
	else
	{
		const auto Layout = ui_widget::PrepareSettingsActionGroup(*Ui(), s_ActionStates[0], Buttons, apActionLabels, 8, ActionMetrics, ESettingsActionGroupWidth::CONTENT);
		for(int i = 0; i < 8; ++i)
			aActionRects[i] = Layout.m_aButtons[i];
	}
	int ActionIndex = 0;
	const auto Action = [&](const char *pText, bool Enabled = true) {
		const int Index = ActionIndex++;
		const CUIRect &Button = aActionRects[Index];
		auto &Id = s_aActions[Index];
		GameClient()->m_Tooltips.DoToolTip(&Id, &Button, pText);
		return DoButton_Menu(&Id, pText, Enabled ? 0 : -1, &Button, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL,
			       radius::BASE, 0.0f, color::NEUTRAL_WHITE, nullptr, font::SMALL) &&
		       Enabled;
	};
	if(Action(apActionLabels[0]))
		Clips.NewClip(Info.m_CurrentTick);
	if(Action(apActionLabels[1]))
		Clips.NewClip(Info.m_CurrentTick, true);
	if(Action(apActionLabels[2], !Markers(Info).empty()))
		Clips.GenerateFromMarkers(Markers(Info));
	if(Action(apActionLabels[3]))
		SetDemoClipPoint(true, Info.m_CurrentTick);
	if(Action(apActionLabels[4]))
		SetDemoClipPoint(false, Info.m_CurrentTick);
	if(Action(apActionLabels[5], Clips.Selected() != 0))
		Clips.Split(Clips.Selected(), Info.m_CurrentTick);
	if(Action(apActionLabels[6]))
		Timeline.Fit();
	const auto *pSelected = Clips.Find(Clips.Selected());
	if(Action(apActionLabels[7], pSelected && pSelected->Complete()))
		Timeline.Focus(pSelected->m_StartTick, pSelected->m_EndTick);

	if(Ruler.w > 0.0f)
		RenderDemoTracks(Ruler, MarkerRow, ClipRow);

	CUIRect ZoomOut, Pan, ZoomIn;
	const float ZoomWidth = std::min(Navigation.h, Navigation.w * 0.20f);
	Navigation.VSplitLeft(ZoomWidth, &ZoomOut, &Pan);
	Pan.VSplitRight(ZoomWidth, &Pan, &ZoomIn);
	static CButtonContainer s_ZoomOut, s_ZoomIn;
	const double Anchor = std::clamp(Timeline.Fraction(Info.m_CurrentTick), 0.0, 1.0);
	if(DoButton_Menu(&s_ZoomOut, "−", 0, &ZoomOut))
		Timeline.Zoom(Anchor, false);
	if(DoButton_Menu(&s_ZoomIn, "+", 0, &ZoomIn))
		Timeline.Zoom(Anchor, true);
	GameClient()->m_Tooltips.DoToolTip(&s_ZoomOut, &ZoomOut, Localize("Zoom out"));
	GameClient()->m_Tooltips.DoToolTip(&s_ZoomIn, &ZoomIn, Localize("Zoom in"));
	if(Timeline.Length() < Info.m_LastTick - Info.m_FirstTick)
		Timeline.Pan(Ui()->DoScrollbarH(&Work.m_PanId, &Pan, Timeline.PanFraction()));
	else
		Pan.Draw(ResolveConfiguredControlSurface(), IGraphics::CORNER_ALL, radius::PILL);

	if(Work.CameraPanel())
	{
		auto &Camera = GameClient()->m_DemoCamera;
		CameraRow.Draw(ResolveConfiguredControlSurface(), IGraphics::CORNER_ALL, radius::BASE);
		const auto &vFrames = Camera.Track().Frames();
		for(size_t i = 0; i < vFrames.size(); ++i)
		{
			const double Fraction = Timeline.Fraction(vFrames[i].m_Tick);
			if(Fraction < 0.0 || Fraction > 1.0)
				continue;
			const float Size = replay::WORKBENCH_KEYFRAME_SIZE;
			const float X = CameraRow.x + static_cast<float>(Fraction) * CameraRow.w;
			const float Y = CameraRow.y + CameraRow.h * 0.5f;
			const CUIRect Target{X - Size, Y - Size, Size * 2.0f, Size * 2.0f};
			Graphics()->TextureClear();
			Graphics()->QuadsBegin();
			Graphics()->SetColor(static_cast<int>(i) == Camera.Selected() ? Accent : color::TEXT_SECONDARY);
			const IGraphics::CFreeformItem Diamond(vec2(X, Y - Size), vec2(X + Size, Y), vec2(X - Size, Y), vec2(X, Y + Size));
			Graphics()->QuadsDrawFreeform(&Diamond, 1);
			Graphics()->QuadsEnd();
			if(!Ui()->RenderOnly() && !Ui()->ActiveItem() && Ui()->MouseHovered(&CameraRow) && Ui()->MouseHovered(&Target) && Ui()->MouseButtonClicked(0))
			{
				Camera.Select(static_cast<int>(i));
				Camera.GoToKeyframe();
				break;
			}
		}
	}
	Work.m_TimelineScroll.End();
}

void CMenus::RenderDemoTracks(const CUIRect &Ruler, const CUIRect &MarkerRow, const CUIRect &ClipRow)
{
	using namespace ui_token;
	auto &Work = m_DemoWorkbench;
	auto &Clips = Work.m_Clips;
	auto &Timeline = Work.m_Timeline;
	const auto &Info = *PlaybackPlayer()->BaseInfo();
	const auto Accent = Ui()->QmControlTheme().m_Accent;

	const CUIRect Tracks{Ruler.x, Ruler.y, Ruler.w, ClipRow.y + ClipRow.h - Ruler.y};
	const auto Fraction = [&] { return (Ui()->MouseX() - Ruler.x) / Ruler.w; };
	float Wheel = 0.0f;
	const bool CanZoom = !Ui()->RenderOnly() && !Ui()->IsPopupOpen() && !Ui()->ActiveItem() && Ui()->MouseHovered(&Tracks);
	Ui()->RegisterWheelOwner(&Work.m_ScrubId, EUiWheelOwnerPriority::COMPOSITE_CONTROL, Tracks, CanZoom);
	if(CanZoom && Ui()->TryConsumeWheel(&Work.m_ScrubId, &Wheel) && Wheel != 0.0f)
		Timeline.Zoom(Fraction(), Wheel > 0.0f);
	const auto TickUnderMouse = [&](int ExcludedId = 0) {
		if(Input()->ShiftIsPressed())
			Ui()->SetMouseSlow(true);
		const int Raw = Timeline.TickAt(Fraction());
		return Input()->AltIsPressed() ? Raw : Timeline.Snap(Raw, replay::WORKBENCH_SNAP_DISTANCE * Timeline.Length() / Ruler.w, Markers(Info), Clips.Clips(), ExcludedId);
	};
	const auto X = [&](double Tick) { return Ruler.x + static_cast<float>(std::clamp(Timeline.Fraction(Tick), 0.0, 1.0)) * Ruler.w; };
	const auto Visible = [&](double Tick) { return Tick >= Timeline.Left() && Tick <= Timeline.Right(); };
	const auto DrawPoint = [&](const CUIRect &Row, double Tick, ColorRGBA Color) {
		if(Visible(Tick))
		{
			const float Left = std::clamp(X(Tick) - replay::WORKBENCH_MARKER_WIDTH * 0.5f, Row.x, Row.x + Row.w);
			const CUIRect Point{Left, Row.y, std::min(replay::WORKBENCH_MARKER_WIDTH, Row.x + Row.w - Left), Row.h};
			Point.Draw(Color, IGraphics::CORNER_NONE, 0.0f);
		}
	};

	Ruler.Draw(ResolveConfiguredControlSurface(), IGraphics::CORNER_ALL, radius::BASE);
	MarkerRow.Draw(ResolveConfiguredControlSurface(), IGraphics::CORNER_ALL, radius::BASE);
	ClipRow.Draw(ResolveConfiguredControlSurface(), IGraphics::CORNER_ALL, radius::BASE);
	const int Step = Timeline.RulerStep(static_cast<int>(Ruler.w / replay::WORKBENCH_RULER_LABEL));
	const int64_t FirstLabel = Info.m_FirstTick + static_cast<int64_t>(std::ceil((Timeline.Left() - Info.m_FirstTick) / Step)) * Step;
	for(int64_t Tick = FirstLabel; Tick <= Timeline.Right(); Tick += Step)
	{
		char aTime[32];
		QmDemoClipTime(Tick - Info.m_FirstTick, Client()->GameTickSpeed(), aTime, sizeof(aTime));
		const float Left = X(Tick) + spacing::XS;
		const CUIRect Text{Left, Ruler.y, std::max(0.0f, std::min(replay::WORKBENCH_RULER_LABEL, Ruler.x + Ruler.w - Left)), Ruler.h};
		Label(*Ui(), Text, aTime, font::CAPTION);
	}
	for(int Marker : Markers(Info))
		DrawPoint(MarkerRow, Marker, color::WARNING);

	const auto ClipRect = [&](const qm_demo_clips::SClip &Clip) {
		if(!Clip.Complete())
		{
			const int Tick = std::max(Clip.m_StartTick, Clip.m_EndTick);
			if(Tick < 0 || !Visible(Tick))
				return CUIRect{};
			const float Left = std::min(X(Tick), ClipRow.x + ClipRow.w - std::min(ClipRow.w, replay::WORKBENCH_CLIP_HANDLE));
			return CUIRect{Left, ClipRow.y, std::min(replay::WORKBENCH_CLIP_HANDLE, ClipRow.w), ClipRow.h};
		}
		const float Left = X(Work.m_TrimId == Clip.m_Id && Work.m_TrimIn ? Work.m_TrimTick : Clip.m_StartTick);
		const float Right = X(Work.m_TrimId == Clip.m_Id && !Work.m_TrimIn ? Work.m_TrimTick : Clip.m_EndTick);
		return CUIRect{Left, ClipRow.y, Right - Left, ClipRow.h};
	};

	const auto DrawClip = [&](const qm_demo_clips::SClip &Clip, int Index) {
		CUIRect Rect = ClipRect(Clip);
		if(Rect.w <= 0.0f)
			return;
		const bool Selected = Clip.m_Id == Clips.Selected();
		const float Alpha = !Clip.m_Enabled ? replay::CLIP_SKIPPED_ALPHA : Selected ? replay::CLIP_SELECTED_ALPHA :
											      replay::CLIP_FILL_ALPHA;
		Rect.Draw(Clip.Complete() ? Accent.WithAlpha(Alpha) : color::WARNING.WithAlpha(Alpha), IGraphics::CORNER_ALL, radius::TIGHT);
		if(!Clip.Complete())
			return;
		const float HandleWidth = std::min(replay::WORKBENCH_CLIP_HANDLE, Rect.w * 0.25f);
		CUIRect Left, Right;
		Rect.VSplitLeft(HandleWidth, &Left, &Rect);
		Rect.VSplitRight(HandleWidth, &Rect, &Right);
		if(Selected && Visible(Clip.m_StartTick))
			Left.Draw(Accent, IGraphics::CORNER_L, radius::TIGHT);
		if(Selected && Visible(Clip.m_EndTick))
			Right.Draw(Accent, IGraphics::CORNER_R, radius::TIGHT);
		char aName[qm_demo_clips::MAX_NAME_BYTES], aDuration[32], aLabel[160];
		QmDemoClipName(Clip, aName, sizeof(aName));
		QmDemoClipTime(Clip.m_EndTick - Clip.m_StartTick, Client()->GameTickSpeed(), aDuration, sizeof(aDuration));
		str_format(aLabel, sizeof(aLabel), "#%d %s · %s", Index + 1, aName, aDuration);
		Label(*Ui(), Rect, aLabel, font::SMALL, TEXTALIGN_MC);
	};

	int SelectedIndex = -1;
	for(int i = 0; i < static_cast<int>(Clips.Clips().size()); ++i)
	{
		const auto &Clip = Clips.Clips()[i];
		if(Clip.m_Id == Clips.Selected())
			SelectedIndex = i;
		else
			DrawClip(Clip, i);
	}
	if(SelectedIndex >= 0)
		DrawClip(Clips.Clips()[SelectedIndex], SelectedIndex);
	if(Work.m_RangeStart >= 0)
	{
		const float Start = X(std::min(Work.m_RangeStart, Work.m_RangeEnd));
		const float End = X(std::max(Work.m_RangeStart, Work.m_RangeEnd));
		const CUIRect Range{Start, ClipRow.y, End - Start, ClipRow.h};
		if(Range.w > 0.0f)
			Range.Draw(Accent.WithAlpha(replay::CLIP_SELECTED_ALPHA), IGraphics::CORNER_ALL, radius::TIGHT);
		DrawPoint(ClipRow, Work.m_RangeStart, Accent);
		DrawPoint(ClipRow, Work.m_RangeEnd, Accent);
	}
	else if(Clips.Clips().empty())
		Label(*Ui(), ClipRow, Localize("Drag to create a clip"), font::SMALL, TEXTALIGN_MC);
	DrawPoint(Tracks, Info.m_CurrentTick, color::NEUTRAL_WHITE);

	if(Ui()->RenderOnly() || Ui()->IsPopupOpen())
		return;
	const auto Scrub = [&] {
		const int Tick = TickUnderMouse();
		if(Tick != Work.m_LastScrub)
		{
			DemoSeekToTick(Tick);
			Work.m_LastScrub = Tick;
		}
	};
	if(Work.m_RangeStart >= 0)
	{
		if(!Ui()->CheckActiveItem(&Work.m_RangeId))
		{
			Work.m_RangeStart = -1;
			return;
		}
		const bool Moved = std::abs(Ui()->MouseX() - Work.m_LastPointer.x) >= spacing::XS;
		const int End = Moved ? TickUnderMouse() : Work.m_RangeStart;
		if(End != Work.m_RangeEnd)
		{
			Work.m_RangeEnd = End;
			DemoSeekToTick(End);
		}
		if(!Ui()->MouseButton(0))
		{
			Clips.AddRange(Work.m_RangeStart, End);
			Work.m_RangeStart = -1;
			Ui()->SetActiveItem(nullptr);
		}
		return;
	}
	if(Work.m_TrimId)
	{
		const auto *pClip = Clips.Find(Work.m_TrimId);
		if(!pClip || !pClip->Complete() || !Ui()->CheckActiveItem(&Work.m_TrimHandle))
			Work.m_TrimId = 0;
		else if(Ui()->MouseButton(0))
		{
			const int Raw = TickUnderMouse(Work.m_TrimId);
			const int Tick = Work.m_TrimIn ? std::clamp(Raw, Clips.First(), pClip->m_EndTick - 1) :
							 std::clamp(Raw, pClip->m_StartTick + 1, Clips.Last());
			if(Tick != Work.m_TrimTick)
			{
				Work.m_TrimTick = Tick;
				DemoSeekToTick(Tick);
			}
		}
		else
		{
			Clips.Trim(Work.m_TrimId, Work.m_TrimIn, Work.m_TrimTick);
			Work.m_TrimId = 0;
			Ui()->SetActiveItem(nullptr);
		}
		return;
	}
	if(Work.m_Scrubbing)
	{
		if(Ui()->CheckActiveItem(&Work.m_ScrubId) && Ui()->MouseButton(0))
			Scrub();
		else
		{
			Work.m_Scrubbing = false;
			if(Ui()->IsActiveItem(&Work.m_ScrubId))
				Ui()->SetActiveItem(nullptr);
		}
		return;
	}
	if(Ui()->ActiveItem() || (!Ui()->MouseButtonClicked(0) && !Ui()->MouseButtonClicked(1)))
		return;

	const auto Hovered = [&](const qm_demo_clips::SClip &Clip) {
		const CUIRect Rect = ClipRect(Clip);
		return Rect.w > 0.0f && Ui()->MouseHovered(&Rect);
	};
	const auto *pHit = SelectedIndex >= 0 && Hovered(Clips.Clips()[SelectedIndex]) ? &Clips.Clips()[SelectedIndex] : nullptr;
	for(auto It = Clips.Clips().rbegin(); !pHit && It != Clips.Clips().rend(); ++It)
		if(Hovered(*It))
			pHit = &*It;
	if(pHit)
	{
		Clips.Select(pHit->m_Id);
		if(Ui()->MouseButtonClicked(1))
			ShowDemoClipContext(pHit->m_Id);
		else if(pHit->Complete())
		{
			const CUIRect Rect = ClipRect(*pHit);
			const float Edge = std::min(replay::WORKBENCH_CLIP_HANDLE, Rect.w * 0.5f);
			const bool Left = Visible(pHit->m_StartTick) && Ui()->MouseX() - Rect.x <= Edge;
			const bool Right = Visible(pHit->m_EndTick) && Rect.x + Rect.w - Ui()->MouseX() <= Edge;
			if(Left || Right)
			{
				PlaybackPlayer()->Pause();
				Work.m_TrimId = pHit->m_Id;
				Work.m_TrimIn = Left;
				Work.m_TrimTick = Left ? pHit->m_StartTick : pHit->m_EndTick;
				Ui()->SetActiveItem(&Work.m_TrimHandle);
				DemoSeekToTick(Work.m_TrimTick);
			}
		}
	}
	else if(Ui()->MouseButtonClicked(0) && Ui()->MouseHovered(&ClipRow) && Clips.Clips().size() < qm_demo_clips::MAX_CLIPS)
	{
		PlaybackPlayer()->Pause();
		Work.m_LastPointer = Ui()->MousePos();
		Work.m_RangeStart = Work.m_RangeEnd = TickUnderMouse();
		Ui()->SetActiveItem(&Work.m_RangeId);
		DemoSeekToTick(Work.m_RangeStart);
	}
	else if(Ui()->MouseButtonClicked(0) && Ui()->MouseHovered(&Tracks))
	{
		Work.m_Scrubbing = true;
		Work.m_LastScrub = -1;
		PlaybackPlayer()->Pause();
		Ui()->SetActiveItem(&Work.m_ScrubId);
		Scrub();
	}
}

void CMenus::RenderDemoClipList(CUIRect View)
{
	using namespace ui_token;
	auto &Work = m_DemoWorkbench;
	auto &Clips = Work.m_Clips;
	const auto Summary = Clips.Summary();
	CUIRect Bottom;
	View.HSplitBottom(std::min(View.h * 0.5f, 2.0f * settings::ROW_HEIGHT), &View, &Bottom);
	CUIRect Preview;
	Bottom.HSplitBottom(std::min(Bottom.h, settings::ROW_HEIGHT), &Bottom, &Preview);
	char aDuration[32], aSummary[128];
	QmDemoClipTime(Summary.m_Ticks, Client()->GameTickSpeed(), aDuration, sizeof(aDuration));
	str_format(aSummary, sizeof(aSummary), Localize("%d/%d clips enabled · %s"), Summary.m_Enabled, static_cast<int>(Clips.Clips().size()), aDuration);
	Label(*Ui(), Bottom, aSummary, font::SMALL);

	static CButtonContainer s_Preview;
	const bool CanPreview = Summary.m_Enabled > Summary.m_Incomplete || Work.m_Preview.Active();
	if(DoButton_Menu(&s_Preview, Work.m_Preview.Active() ? Localize("Stop preview") : Localize("Preview enabled clips (Shift+P)"),
		   CanPreview ? 0 : -1, &Preview) &&
		CanPreview)
		PreviewDemoClips(true);

	// 片段列表也固定预留滚动条宽度，展开/折叠期间行宽不随视口高度跨阈值而跳动。
	CScrollRegionParams ClipScrollParams = QmScrollRegionParamsForSize(EQmScrollSize::MEDIUM, ResolveSettingsContentMetrics(View.w).m_UiScale);
	ClipScrollParams.m_ScrollbarAlwaysReserved = true;
	Work.m_ClipScroll.Begin(&View, &ClipScrollParams);
	View.h = (Clips.Clips().size() + 2) * (settings::ROW_HEIGHT + settings::ROW_GAP);
	if(Clips.Clips().empty())
	{
		const CUIRect Empty = TakeRow(View);
		Label(*Ui(), Empty, Localize("Use I and O to mark a clip, or add the full replay."), font::SMALL);
		Work.m_ClipScroll.AddRect(Empty);
	}
	for(int i = 0; i < static_cast<int>(Clips.Clips().size()); ++i)
	{
		const auto &Clip = Clips.Clips()[i];
		CUIRect Row = TakeRow(View);
		const int Id = Clip.m_Id;
		const bool Selected = Id == Clips.Selected();
		const bool Visible = Work.m_ClipScroll.AddRect(Row, Work.m_RenameFocus && Work.m_RenameId == Id, Selected);
		if(!Visible && !Selected)
			continue;
		if(Work.m_RenameId == Id && Visible)
		{
			if(Work.m_RenameFocus)
			{
				Ui()->SetActiveItem(&Work.m_RenameInput);
				Work.m_RenameFocus = false;
			}
			ui_widget::InputField(ui_widget::ControlContext(Ui()), &Work.m_RenameInput, Row, ui_widget::SInputFieldOptions{});
			if(Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER))
			{
				Clips.Rename(Id, Work.m_RenameInput.GetString());
				Work.m_RenameId = 0;
				Ui()->SetActiveItem(nullptr);
			}
			continue;
		}
		char aName[qm_demo_clips::MAX_NAME_BYTES], aTime[32], aLabel[160];
		QmDemoClipName(Clip, aName, sizeof(aName));
		if(Clip.Complete())
			QmDemoClipTime(Clip.m_EndTick - Clip.m_StartTick, Client()->GameTickSpeed(), aTime, sizeof(aTime));
		else
			str_copy(aTime, Localize("Draft"));
		str_format(aLabel, sizeof(aLabel), "#%d  %s · %s", i + 1, aName, aTime);
		if(Visible)
		{
			auto &Buttons = Work.m_ClipButtons[Id];
			CUIRect Check;
			// 启用开关带文字标签：此前只有一个无标签的胶囊开关悬在片段行左侧，
			// 看起来像操作按钮行末尾多出来的控件。标签直接说明它控制本片段是否参与导出。
			const char *pEnabledLabel = Localize("Enabled");
			const float CheckWidth = std::min(Row.w * 0.5f,
				Row.h + TextRender()->TextWidth(font::SMALL, pEnabledLabel) + 3.0f * spacing::XS);
			Row.VSplitLeft(CheckWidth, &Check, &Row);
			if(DoButton_CheckBox(&Buttons.m_Enable, pEnabledLabel, Clip.m_Enabled, &Check, font::SMALL))
				Clips.Toggle(Id);
			const int Action = DoButton_Menu(&Buttons.m_Row, aLabel, Selected, &Row, BUTTONFLAG_LEFT | BUTTONFLAG_RIGHT, nullptr, IGraphics::CORNER_ALL,
				radius::BASE, 0.0f, Clip.m_Enabled ? color::NEUTRAL_WHITE : ResolveConfiguredControlSurface(), nullptr, font::SMALL);
			if(Action != 0)
			{
				Clips.Select(Id);
				if(Action == 2)
					ShowDemoClipContext(Id);
			}
		}
		if(!Selected)
			continue;
		CUIRect Actions = TakeRow(View);
		if(!Work.m_ClipScroll.AddRect(Actions))
			continue;
		static CButtonContainer s_aListActions[5];
		int Count = 5;
		const auto ListAction = [&](const char *pText, bool Enabled = true) {
			const CUIRect Rect = TakeColumn(Actions, Count);
			return DoButton_Menu(&s_aListActions[--Count], pText, Enabled ? 0 : -1, &Rect, BUTTONFLAG_LEFT, nullptr,
				       IGraphics::CORNER_ALL, radius::BASE, 0.0f, color::NEUTRAL_WHITE, nullptr, font::CAPTION) &&
			       Enabled;
		};
		if(ListAction(Localize("Move up"), i > 0))
		{
			Clips.Move(Id, -1);
			break;
		}
		if(ListAction(Localize("Move down"), i + 1 < static_cast<int>(Clips.Clips().size())))
		{
			Clips.Move(Id, 1);
			break;
		}
		if(ListAction(Localize("Preview"), Clip.Complete()))
			PreviewDemoClips(false);
		if(ListAction(Localize("Rename")))
		{
			Work.m_RenameId = Id;
			Work.m_RenameFocus = true;
			Work.m_RenameInput.Set(aName);
		}
		if(ListAction(Localize("Delete")))
		{
			Clips.Remove(Id);
			break;
		}
	}
	Work.m_ClipScroll.End();
}

void CMenus::ShowDemoClipContext(int Id)
{
	using namespace ui_token;
	auto &Work = m_DemoWorkbench;
	Work.m_ContextId = Id;
	Ui()->DoPopupMenu(&Work.m_ContextPopup, Ui()->MouseX(), Ui()->MouseY(), replay::WORKBENCH_CONTEXT_WIDTH, 6 * (settings::ROW_HEIGHT + settings::ROW_GAP), this, [](void *pContext, CUIRect View, bool Active) {
			auto &Menus = *static_cast<CMenus *>(pContext);
			auto &PopupWork = Menus.m_DemoWorkbench;
			auto &Clips = PopupWork.m_Clips;
			const int ClipId = PopupWork.m_ContextId;
			const auto *pClip = Clips.Find(ClipId);
			if(!pClip || !PopupWork.m_Expanded)
				return CUi::POPUP_CLOSE_CURRENT;

			static CButtonContainer s_aContextButtons[6];
			int Index = 0;
			const auto Action = [&](const char *pText, bool Available = true) {
				const CUIRect Row = TakeRow(View);
				auto &Button = s_aContextButtons[Index++];
				return Menus.DoButton_Menu(&Button, pText, Active && Available ? 0 : -1, &Row) && Active && Available;
			};
			if(Action(Localize("Preview clip"), pClip->Complete()))
				Menus.PreviewDemoClips(false);
			else if(Action(Localize("Split at playhead"), pClip->Complete()))
				Clips.Split(ClipId, Menus.PlaybackPlayer()->BaseInfo()->m_CurrentTick);
			else if(Action(Localize("Rename")))
			{
				char aName[qm_demo_clips::MAX_NAME_BYTES];
				QmDemoClipName(*pClip, aName, sizeof(aName));
				Menus.SetDemoPanel(SQmDemoWorkbench::EPanel::CLIPS);
				PopupWork.m_RenameId = ClipId;
				PopupWork.m_RenameFocus = true;
				PopupWork.m_RenameInput.Set(aName);
			}
			else if(Action(Localize("Duplicate clip")))
				Clips.Duplicate(ClipId);
			else if(Action(pClip->m_Enabled ? Localize("Skip clip") : Localize("Enable clip")))
				Clips.Toggle(ClipId);
			else if(Action(Localize("Delete")))
				Clips.Remove(ClipId);
			else
				return CUi::POPUP_KEEP_OPEN;
			return CUi::POPUP_CLOSE_CURRENT; }, CUi::SecondaryPanelProperties());
}
