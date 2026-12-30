#include "scoreboard_media_controls.h"

#include <base/time.h>

#include <game/client/QmUi/QmIconSwap.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiMotion.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiSurfaceText.h>
#include <game/client/components/system_media_controls.h>
#include <game/client/components/tooltips.h>
#include <game/client/qm_icon_label.h>
#include <game/localization.h>

static void DrawVolumeScale(const IUiContext &Ctx, const SQmScoreboardVolumeScale &Scale, ColorRGBA Foreground)
{
	const auto DrawTick = [&](const CUIRect &Rect, float Alpha) {
		DrawRoundedSurface(Ctx, Rect, Foreground.WithMultipliedAlpha(Alpha), ui_token::color::COLOR_TRANSPARENT,
			ui_token::radius::PILL, 0.0f, IGraphics::CORNER_ALL, false);
	};
	for(const auto &Tick : Scale.m_aTicks)
	{
		if(Tick.m_Alpha > 0.0f)
			DrawTick(Tick.m_Rect, Tick.m_Alpha);
	}
	if(Scale.m_Marker.w > 0.0f)
	{
		SRoundedGlowParams Glow;
		Glow.m_Radius = ui_token::radius::PILL;
		Glow.m_Spread = ui_token::scoreboard_volume::MARKER_HEIGHT;
		Glow.m_Falloff = ui_token::glow::INPUT_FOCUS_INNER_FALLOFF;
		DrawRoundedSurfaceGlow(Ctx, Scale.m_Marker, Foreground.WithMultipliedAlpha(ui_token::glow::INPUT_FOCUS_INNER_ALPHA), Glow);
		DrawTick(Scale.m_Marker, 1.0f);
	}
}

void CQmScoreboardMediaControls::Cancel(CUi &Ui)
{
	if(Ui.ActiveItem() == &m_VolumeId)
		Ui.SetActiveItem(nullptr);
	for(auto &Button : m_aButtons)
		if(Ui.ActiveItem() == &Button)
			Ui.SetActiveItem(nullptr);
	m_Generation = 0;
	m_LastRequest = 0;
}

void CQmScoreboardMediaControls::Render(CUi &Ui, ITextRender &TextRender, CTooltips &Tooltips, CSystemMediaControls &Media, const CUIRect &Panel, bool Interactive, float Alpha, ColorRGBA Background)
{
	CSystemMediaControls::SState State;
	Interactive = Interactive && !Ui.IsPopupOpen();
	if(!Media.GetStateSnapshot(State))
	{
		Cancel(Ui);
		return;
	}
	if(!Interactive || State.m_VolumeGeneration != m_Generation)
		Cancel(Ui);
	m_Generation = State.m_VolumeGeneration;
	const CUIRect Rail = QmScoreboardMediaRail(Panel, *Ui.Screen());
	const ColorRGBA PreviousColor = TextRender.GetTextColor();
	const ColorRGBA PreviousOutline = TextRender.GetTextOutlineColor();
	const auto PreviousFont = TextRender.GetFontPreset();
	const auto PreviousFlags = TextRender.GetRenderFlags();
	const IUiContext Ctx = ui_widget::ControlContext(&Ui);
	constexpr float IconFontSize = 16.0f;
	const char *apLabels[] = {Localize("Previous track"), Localize("Play/Pause"), Localize("Next track")};
	const bool aEnabled[] = {State.m_CanPrev, State.m_Playing ? State.m_CanPause : State.m_CanPlay, State.m_CanNext};
	for(int Index = 0; Index < 3; ++Index)
	{
		CUIRect Button{Rail.x, Rail.y + Index * QmScoreboardMediaButtonStep, Rail.w, Rail.w};
		ui_widget::SButtonSurfaceOptions Options;
		Options.m_Role = EUiButtonRole::ICON;
		Options.m_BorderWidth = 0.0f;
		Options.m_Enabled = Interactive && aEnabled[Index];
		Options.m_Color = ResolveConfiguredControlSurface().WithMultipliedAlpha(Alpha);
		const ColorRGBA Fill = ui_widget::DrawButtonSurface(Ctx, &m_aButtons[Index], Button, Options);
		CUiScopedSurfaceText SurfaceText(&TextRender, Fill);
		TextRender.SetFontPreset(EFontPreset::ICON_FONT);
		TextRender.SetRenderFlags(TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | TEXT_RENDER_FLAG_NO_X_BEARING | TEXT_RENDER_FLAG_NO_Y_BEARING);
		const ColorRGBA Foreground = ResolveUiSurfaceForeground(SurfaceText.Surface());
		TextRender.TextColor(Foreground.WithAlpha(Alpha * (Options.m_Enabled ? 1.0f : 0.65f)));
		TextRender.TextOutlineColor(ResolveUiSurfaceForeground(Foreground).WithAlpha(Alpha));
		TextRender.TextOutlineColor(ResolveUiTextOutlineColor(ButtonForeground, Alpha));
		if(Index == 1)
		{
			const ui_widget::SIconSwapBinding PlayPauseIcon = ui_widget::ResolvePlayPauseIconSwapBinding(
				Ctx, State.m_Playing, str_quickhash("scoreboard-media-playpause"), &m_aButtons[Index]);
			const CUIRect IconRect = QmIconLabelRect(Button, ui_token::control::IconBox(IconFontSize), TEXTALIGN_MC);
			ui_widget::DrawIconSwapBinding(Ctx, IconRect, TextRender.GetTextColor(), &PlayPauseIcon);
		}
		else
			Ui.DoLabel(&Button, Index == 0 ? FontIcons::FONT_ICON_BACKWARD_STEP : FontIcons::FONT_ICON_FORWARD_STEP, IconFontSize, TEXTALIGN_MC);
		TextRender.SetFontPreset(PreviousFont);
		TextRender.SetRenderFlags(PreviousFlags);
		if(Interactive)
		{
			Tooltips.DoSmallToolTip(&m_aButtons[Index], &Button, apLabels[Index], 10.0f);
			if(aEnabled[Index] && Ui.DoButtonLogic(&m_aButtons[Index], 0, &Button, BUTTONFLAG_LEFT))
			{
				if(Index == 0)
					Media.Previous();
				else if(Index == 1)
					Media.PlayPause();
				else
					Media.Next();
			}
		}
	}

	const auto Layout = QmScoreboardVolumeLayout(Rail);
	const ColorRGBA Surface = Ui.ScaleBackgroundAlpha(Background.WithMultipliedAlpha(0.8f));
	Layout.m_Area.Draw(Surface, IGraphics::CORNER_ALL, ui_token::radius::BASE);
	if(!State.m_CanSetVolume)
	{
		if(Ui.IsActiveItem(&m_VolumeId))
			Ui.SetActiveItem(nullptr);
		m_LastRequest = 0;
	}
	if(!Ui.IsActiveItem(&m_VolumeId) && (m_LastRequest == 0 || time_get() - m_LastRequest > time_freq() / 2))
		m_LocalVolume = State.m_Volume;
	const bool Hovered = Interactive && State.m_CanSetVolume && Ui.MouseHovered(&Layout.m_Hit);
	if(Hovered)
	{
		Ui.SetHotItem(&m_VolumeId);
		if(Ui.MouseButtonClicked(0) && Ui.ActiveItem() == nullptr)
			Ui.SetActiveItem(&m_VolumeId);
	}
	const bool Dragging = Interactive && State.m_CanSetVolume && Ui.CheckActiveItem(&m_VolumeId);
	float NextVolume = m_LocalVolume;
	if(Dragging)
	{
		NextVolume = QmScoreboardMediaVolumeAt(Ui.MouseY(), Layout.m_Track);
		if(!Ui.MouseButton(0))
			Ui.SetActiveItem(nullptr);
	}
	else if(Hovered && Ui.ActiveItem() == nullptr && !Ui.UnderlyingScrollBlocked())
	{
		Ui.RegisterWheelOwner(&m_VolumeId, EUiWheelOwnerPriority::COMPOSITE_CONTROL, Layout.m_Hit, true);
		float WheelDelta = 0.0f;
		if(Ui.TryConsumeWheel(&m_VolumeId, &WheelDelta))
			NextVolume = QmScoreboardMediaWheelVolume(m_LocalVolume, WheelDelta);
	}
	if(Dragging || NextVolume != m_LocalVolume)
	{
		m_LocalVolume = NextVolume;
		Media.SetVolume(m_Generation, m_LocalVolume);
		m_LastRequest = time_get();
	}

	const float TargetLift = Ui.IsActiveItem(&m_VolumeId) ? 1.0f : (Hovered ? ui_token::scoreboard_volume::HOVER_LIFT : 0.0f);
	const float Lift = ui_widget::AnimateStateValue(Ctx, &m_VolumeId, EUiAnimProperty::WIDTH, TargetLift, ui_token::motion::HOVER_FADE);
	const float VolumeAlpha = Alpha * (State.m_CanSetVolume ? 1.0f : 0.3f);
	const ColorRGBA Foreground = ResolveUiSurfaceForeground(Surface).WithMultipliedAlpha(VolumeAlpha);
	DrawVolumeScale(Ctx, QmScoreboardVolumeScale(Layout.m_Track, m_LocalVolume, Lift, State.m_CanSetVolume), Foreground);
	char aVolume[16];
	if(State.m_CanSetVolume)
		str_format(aVolume, sizeof(aVolume), "%d%%", round_to_int(m_LocalVolume * 100.0f));
	else
		str_copy(aVolume, "--");
	TextRender.TextColor(Foreground);
	TextRender.TextOutlineColor(ResolveUiTextOutlineColor(Foreground, VolumeAlpha));
	Ui.DoLabel(&Layout.m_Label, aVolume, ui_token::scoreboard_volume::LABEL_SIZE, TEXTALIGN_MC);
	if(Interactive)
		Tooltips.DoSmallToolTip(&m_VolumeId, &Layout.m_Area, State.m_CanSetVolume ? Localize("Music player volume") : Localize("Volume unavailable for this player"), 10.0f);
	TextRender.SetFontPreset(PreviousFont);
	TextRender.SetRenderFlags(PreviousFlags);
	TextRender.TextColor(PreviousColor);
	TextRender.TextOutlineColor(PreviousOutline);
}
