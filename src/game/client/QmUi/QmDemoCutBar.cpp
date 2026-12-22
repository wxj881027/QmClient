#include "QmIconSwap.h"
#include "UiButtons.h"
#include "UiTheme.h"

#include <base/time.h>

#include <engine/shared/video.h>
#include <engine/storage.h>

#include <game/client/components/menus.h>
#include <game/client/components/qmclient/demo_ui.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/localization.h>

#include <algorithm>
#include <optional>

using namespace FontIcons;

void CMenus::SyncDemoCuts()
{
	const bool Online = GameClient()->ReplaySessionStatus().ViewMode();
	if((!Online && Client()->State() != IClient::STATE_DEMOPLAYBACK) || Client()->PoseSessionActive() || m_DemoExport.m_Running)
		return;
	const IDemoPlayer *pPlayer = PlaybackPlayer();
	const auto &Info = *pPlayer->BaseInfo();
	if((!Online && !pPlayer->IsPlaying()) || Info.m_LiveDemo || !pPlayer->Filename()[0] ||
		(m_DemoCuts.m_Online == Online && m_DemoCuts.m_Filename == pPlayer->Filename()))
		return;

	m_DemoCuts = {};
	const auto Bounds = Online ? GameClient()->m_RankGhost.ViewDemoBounds() :
				     std::optional<SDemoSliceSegment>{{Info.m_FirstTick, Info.m_LastTick}};
	if(!Bounds || Bounds->m_EndTick <= Bounds->m_StartTick)
		return;
	m_DemoCuts.m_Online = Online;
	m_DemoCuts.m_Filename = pPlayer->Filename();
	m_DemoCuts.m_Source = qm_demo_clips::ResolveSource(*Storage(), pPlayer->Filename(), Online ? IStorage::TYPE_SAVE : Client()->DemoSourceStorageType());
	m_DemoCuts.m_Selection.Reset(Bounds->m_StartTick, Bounds->m_EndTick);
}

void CMenus::SetDemoClipPoint(bool In, int Tick)
{
#if defined(CONF_VIDEORECORDER)
	if(IVideo::Current() || Client()->ClipVideoExportActive())
		return;
#endif
	if(m_Popup != POPUP_NONE || Client()->PoseSessionActive())
		return;
	SyncDemoCuts();
	if(m_DemoCuts.m_Source.empty())
		return;
	m_DemoCuts.m_Preview.Reset();
	m_DemoCuts.m_Selection.SetPoint(In, Tick);
}

void CMenus::PreviewDemoCut()
{
	auto &Preview = m_DemoCuts.m_Preview;
	if(Preview.Active())
	{
		Preview.Reset();
		PlaybackPlayer()->Pause();
		return;
	}
	const auto Range = m_DemoCuts.m_Selection.Pending();
	if(!Range)
		return;
	const int Tick = Preview.Start({*Range});
	if(Tick < 0)
		return;
	HandleDemoSeeking(-1.0f, 0.0f, Tick, true);
	if(m_DemoCuts.m_Online || PlaybackPlayer()->IsPlaying())
		PlaybackPlayer()->Unpause();
}

void CMenus::AdvanceDemoClipPreview()
{
	if(!m_DemoCuts.m_Preview.Active())
		return;
	const bool SamePlayer = m_DemoCuts.m_Online ?
					GameClient()->ReplaySessionStatus().ViewMode() && m_OnlineReplayControlsGeneration == GameClient()->m_RankGhost.ViewGeneration() :
					Client()->State() == IClient::STATE_DEMOPLAYBACK;
	if(!SamePlayer || (!m_DemoCuts.m_Online && !PlaybackPlayer()->IsPlaying()))
		return;
	const int Current = PlaybackPlayer()->BaseInfo()->m_CurrentTick;
	const auto Step = m_DemoCuts.m_Preview.Advance(Current);
	if(Step.m_Tick < 0)
		return;
	if(Step.m_Tick != Current)
		HandleDemoSeeking(-1.0f, 0.0f, Step.m_Tick, true);
	if(Step.m_Stop)
		PlaybackPlayer()->Pause();
	else
		PlaybackPlayer()->Unpause();
}

void CMenus::RenderDemoCutHighlights(CUIRect SeekBar, float Rounding)
{
	using namespace ui_token;
	const auto &Info = *PlaybackPlayer()->BaseInfo();
	const auto &Cuts = m_DemoCuts.m_Selection;
	const ColorRGBA Accent = Ui()->QmControlTheme().m_Accent;
	const float Scale = std::max(0.0f, SeekBar.w - 2.0f * Rounding) / std::max(1, Info.m_LastTick - Info.m_FirstTick);
	const auto X = [&](int Tick) { return SeekBar.x + Rounding + (Tick - Info.m_FirstTick) * Scale; };
	const auto Highlight = [&](int Start, int End, float Alpha) {
		if(Start >= 0 && Start < End)
		{
			const CUIRect Range{X(Start), SeekBar.y, (End - Start) * Scale, SeekBar.h};
			Range.Draw(Accent.WithAlpha(Alpha), IGraphics::CORNER_NONE, 0.0f);
		}
	};
	for(const auto &Clip : Cuts.Added())
		Highlight(Clip.m_StartTick, Clip.m_EndTick, replay::CLIP_FILL_ALPHA);
	Highlight(Cuts.Begin(), Cuts.End(), replay::CLIP_SELECTED_ALPHA);
	for(const int Tick : {Cuts.Begin(), Cuts.End()})
	{
		if(Tick < 0)
			continue;
		const CUIRect Marker{X(Tick) - replay::CUT_MARKER_WIDTH * 0.5f, SeekBar.y, replay::CUT_MARKER_WIDTH, SeekBar.h};
		Marker.Draw(color::WARNING, IGraphics::CORNER_NONE, 0.0f);
	}
}

void CMenus::RenderDemoCutBar(CUIRect Bar, float ButtonSize, bool Enabled)
{
	using namespace ui_token;
	auto &Cuts = m_DemoCuts.m_Selection;
	auto &Preview = m_DemoCuts.m_Preview;
	const auto Controls = qm_demo_ui::CutControls(Bar, ButtonSize);
	const auto &Info = *PlaybackPlayer()->BaseInfo();
	const auto Marker = [&](CButtonContainer *pId, bool In, const CUIRect &Rect) {
		const int Result = DoButton_Menu(pId, nullptr, Enabled ? 0 : -1, &Rect, BUTTONFLAG_LEFT | BUTTONFLAG_RIGHT, nullptr,
			IGraphics::CORNER_ALL, radius::BASE, 0.0f, ResolveConfiguredControlSurface());
		if(Enabled && Result != 0)
			SetDemoClipPoint(In, Result == 1 ? Info.m_CurrentTick : -1);
		const int Tick = In ? Cuts.Begin() : Cuts.End();
		char aTime[32];
		if(Tick >= 0)
			str_time(qm_demo_clips::ToCentiseconds(Tick - Info.m_FirstTick, Client()->GameTickSpeed()), TIME_HOURS_CENTISECS, aTime, sizeof(aTime));
		else
			str_copy(aTime, "--:--.--");

		CUIRect Icon, Label;
		Rect.Margin(std::min(qm_demo_ui::NAME_ACTION_GAP, Rect.w * 0.1f), &Label);
		Label.VSplitLeft(std::min(Label.h, Label.w * 0.25f), &Icon, &Label);
		Label.VSplitLeft(std::min(spacing::XS, Label.w * 0.1f), nullptr, &Label);
		const auto Color = TextRender()->GetTextColor();
		TextRender()->TextColor(Color.WithMultipliedAlpha(Enabled ? 1.0f : 0.5f));
		Ui()->DoLabel_QmIcon(&Icon, In ? EQmIcon::RIGHT_FROM_BRACKET : EQmIcon::RIGHT_TO_BRACKET,
			In ? FONT_ICON_RIGHT_FROM_BRACKET : FONT_ICON_RIGHT_TO_BRACKET, font::BODY, TEXTALIGN_MC);
		Ui()->DoLabel(&Label, aTime, font::SMALL, TEXTALIGN_MC, {.m_MaxWidth = Label.w, .m_EllipsisAtEnd = true});
		TextRender()->TextColor(Color);
		GameClient()->m_Tooltips.DoToolTip(pId, &Rect, In ? Localize("Mark the beginning of a cut (right click to reset)") : Localize("Mark the end of a cut (right click to reset)"));
	};
	static CButtonContainer s_Begin, s_End, s_Add, s_Clear, s_Preview, s_Export;
	Marker(&s_Begin, true, Controls.m_Start);
	Marker(&s_End, false, Controls.m_End);

	static CUi::SMessagePopupContext s_Message;
	const auto Error = [&](const CUIRect &Button, const char *pText) {
		s_Message.ErrorColor();
		str_copy(s_Message.m_aMessage, pText);
		Ui()->ShowPopupMessage(Button.x, Button.y + Button.h + spacing::XS, &s_Message);
	};
	if(Ui()->DoButton_QmIcon(&s_Add, EQmIcon::PLUS, FONT_ICON_PLUS, 0, &Controls.m_Add, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, Enabled) && Enabled)
	{
		if(Cuts.Add())
			Preview.Reset();
		else
			Error(Controls.m_Add, Localize("Current cut is invalid or already added"));
	}
	GameClient()->m_Tooltips.DoToolTip(&s_Add, &Controls.m_Add, Localize("Add current cut to the export list"));

	const int Clear = Ui()->DoButton_QmIcon(&s_Clear, EQmIcon::TRASH, FONT_ICON_TRASH, 0, &Controls.m_Clear, BUTTONFLAG_LEFT | BUTTONFLAG_RIGHT, IGraphics::CORNER_ALL, Enabled);
	if(Enabled && Clear != 0)
	{
		Preview.Reset();
		Cuts.Clear(Clear == 2);
	}
	GameClient()->m_Tooltips.DoToolTip(&s_Clear, &Controls.m_Clear, Localize("Clear current cut (right click to clear all cuts)"));

	const bool CanPreview = Enabled && (Cuts.Pending().has_value() || Preview.Active());
	const auto PreviewIcon = ui_widget::ResolveIconSwapBinding(ui_widget::ControlContext(Ui()), EQmIconSwapPair::PLAY_STOP,
		EQmIcon::PLAY, FONT_ICON_PLAY, EQmIcon::STOP, FONT_ICON_STOP, Preview.Active() ? 1.0f : 0.0f, str_quickhash("demo-cut-preview"), &s_Preview, 0.24f, true);
	ui_widget::SIconButtonIconDraw PreviewDraw{&ui_widget::DrawIconSwapBinding, &PreviewIcon};
	if(Ui()->DoButton_QmIcon(&s_Preview, EQmIcon::COUNT, nullptr, 0, &Controls.m_Preview, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, CanPreview, std::nullopt, false, &PreviewDraw) && CanPreview)
		PreviewDemoCut();
	GameClient()->m_Tooltips.DoToolTip(&s_Preview, &Controls.m_Preview, Preview.Active() ? Localize("Stop preview (P)") : Localize("Preview cut (P)"));

	const bool WholeView = m_DemoCuts.m_Online && Cuts.Added().empty() && !Cuts.HasMarker();
	if(Ui()->DoButton_QmIcon(&s_Export, EQmIcon::ARROW_UP_RIGHT_FROM_SQUARE, FONT_ICON_ARROW_UP_RIGHT_FROM_SQUARE, 0, &Controls.m_Export,
		   BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, Enabled, Ui()->QmControlTheme().m_Accent) && Enabled)
	{
		if(WholeView || !Cuts.Added().empty() || Cuts.Pending())
			OpenPlayerDemoExport();
		else
			Error(Controls.m_Export, Localize("Please add a valid cut first"));
	}
	GameClient()->m_Tooltips.DoToolTip(&s_Export, &Controls.m_Export, WholeView ? Localize("Export full replay") : Localize("Export cut as a separate demo"));
}
