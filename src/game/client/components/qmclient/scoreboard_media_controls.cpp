#include "scoreboard_media_controls.h"

#include <base/system.h>
#include <base/time.h>

#include <game/client/QmUi/QmIconSwap.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiMotion.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiSurfaceText.h>
#include <game/client/components/qmclient/music_lyrics/qm_lxmusic_integration.h>
#include <game/client/components/system_media_controls.h>
#include <game/client/components/tooltips.h>
#include <game/client/qm_icon.h>
#include <game/client/qm_icon_label.h>
#include <game/localization.h>

#include <algorithm>
#include <cmath>

namespace
{
	void FormatMediaTime(int64_t PositionMs, char *pBuffer, size_t BufferSize)
	{
		PositionMs = std::max<int64_t>(0, PositionMs);
		const int64_t TotalSeconds = PositionMs / 1000;
		const int Seconds = (int)(TotalSeconds % 60);
		const int64_t Minutes = TotalSeconds / 60;
		if(Minutes >= 60)
			str_format(pBuffer, BufferSize, "%lld:%02d:%02d", (long long)(Minutes / 60), (int)(Minutes % 60), Seconds);
		else
			str_format(pBuffer, BufferSize, "%lld:%02d", (long long)Minutes, Seconds);
	}

	void DrawPill(const IUiContext &Ctx, const CUIRect &Rect, ColorRGBA Color)
	{
		if(Rect.w <= 0.0f || Rect.h <= 0.0f || Color.a <= 0.0f)
			return;
		DrawRoundedSurface(Ctx, Rect, Color, ui_token::color::COLOR_TRANSPARENT, ui_token::radius::PILL, 0.0f, IGraphics::CORNER_ALL, false);
	}

	struct SMediaLineMetrics
	{
		float m_Width = 0.0f;
		float m_VisualTop = 0.0f;
		float m_VisualBottom = 0.0f;
	};

	// 按实际字形墨迹上下沿居中，避免只按字号居中时数字/中文相对滑轨与旋钮视觉偏低。
	// 宽度按自然排版测量，不带上限，调用方据此判断是否需要省略号。
	SMediaLineMetrics MeasureMediaLine(ITextRender &TextRender, float FontSize, const char *pText)
	{
		SMediaLineMetrics Metrics;
		if(pText == nullptr || pText[0] == '\0')
			return Metrics;
		STextSizeProperties Props{};
		Props.m_pVisualTop = &Metrics.m_VisualTop;
		Props.m_pVisualBottom = &Metrics.m_VisualBottom;
		Metrics.m_Width = TextRender.TextWidth(FontSize, pText, -1, -1.0f, TEXTFLAG_DISALLOW_NEWLINE, Props);
		return Metrics;
	}

	float MediaLineVisibleWidth(const SMediaLineMetrics &Metrics, float MaxWidth)
	{
		if(MaxWidth <= 0.0f)
			return 0.0f;
		return Metrics.m_Width > 0.0f ? std::min(Metrics.m_Width, MaxWidth) : MaxWidth;
	}

	void RenderMediaLine(ITextRender &TextRender, const SMediaLineMetrics &Metrics, float X, float CenterY, float FontSize,
		const char *pText, float MaxWidth, ColorRGBA Color, ColorRGBA OutlineColor)
	{
		if(pText == nullptr || pText[0] == '\0' || MaxWidth <= 0.0f)
			return;
		// 容器宽度恰好等于自然宽度时不能再带省略号排版，否则浮点误差会把完整文本截成“...”；
		// 留 0.5px 余量，超出时仍按上限正常省略。
		const bool Fits = Metrics.m_Width <= 0.0f || Metrics.m_Width <= MaxWidth + 0.5f;
		CTextCursor Cursor;
		Cursor.m_FontSize = FontSize;
		Cursor.m_Flags = TEXTFLAG_RENDER | TEXTFLAG_DISALLOW_NEWLINE | (Fits ? 0 : TEXTFLAG_ELLIPSIS_AT_END);
		Cursor.m_LineWidth = Fits ? -1.0f : MaxWidth;
		Cursor.SetPosition(vec2(X, CenterY - (Metrics.m_VisualTop + Metrics.m_VisualBottom) * 0.5f));
		TextRender.TextColor(Color);
		TextRender.TextOutlineColor(OutlineColor);
		TextRender.TextEx(&Cursor, pText);
	}
} // namespace

void CQmScoreboardMediaControls::Cancel(CUi &Ui)
{
	if(Ui.ActiveItem() == &m_SeekId || Ui.ActiveItem() == &m_VolumeId)
		Ui.SetActiveItem(nullptr);
	for(auto &Button : m_aButtons)
		if(Ui.ActiveItem() == &Button)
			Ui.SetActiveItem(nullptr);
	m_VolumeGeneration = 0;
	m_LastVolumeRequest = 0;
	m_SeekPreview = false;
	m_SeekHoldUntil = 0;
}

bool CQmScoreboardMediaControls::FetchModel(CSystemMediaControls &Media, CLxMusicIntegration &LxMusic, bool SmtcEnabled, SQmScoreboardMediaCardModel &Model) const
{
	Model = {};
	CSystemMediaControls::SState MediaState;
	const bool HasMedia = SmtcEnabled && Media.GetStateSnapshot(MediaState) &&
			      (MediaState.m_aTitle[0] != '\0' || MediaState.m_aArtist[0] != '\0');
	QmLxMusic::SStatus LxStatus;
	const bool HasLx = LxMusic.GetPlaybackSnapshot(LxStatus) && (!LxStatus.m_Title.empty() || !LxStatus.m_Artist.empty());
	const bool LxMatched = HasLx && HasMedia && LxMusic.MatchesMedia(MediaState.m_aTitle, MediaState.m_aArtist);

	if(HasMedia)
	{
		Model.m_Valid = true;
		Model.m_UseLx = LxMatched;
		Model.m_Playing = MediaState.m_Playing;
		str_copy(Model.m_aTitle, MediaState.m_aTitle, sizeof(Model.m_aTitle));
		str_copy(Model.m_aArtist, MediaState.m_aArtist, sizeof(Model.m_aArtist));
		Model.m_PositionMs = MediaState.m_PositionMs;
		Model.m_PositionUpdatedTick = MediaState.m_PositionUpdatedTick;
		Model.m_DurationMs = MediaState.m_DurationMs;
		Model.m_PlaybackRate = MediaState.m_PlaybackRate;
		Model.m_CanPrev = MediaState.m_CanPrev;
		Model.m_CanPlay = MediaState.m_CanPlay;
		Model.m_CanPause = MediaState.m_CanPause;
		Model.m_CanNext = MediaState.m_CanNext;
		Model.m_CanSetVolume = MediaState.m_CanSetVolume;
		Model.m_Volume = MediaState.m_Volume;
		Model.m_VolumeGeneration = MediaState.m_VolumeGeneration;
		Model.m_Cover = MediaState.m_AlbumArtCircular;
		if(LxMatched)
		{
			Model.m_CanPrev = true;
			Model.m_CanPlay = true;
			Model.m_CanPause = true;
			Model.m_CanNext = true;
			Model.m_CanSetVolume = true;
			Model.m_Volume = std::clamp(LxStatus.m_VolumePercent, 0, 100) * 0.01f;
			Model.m_VolumeGeneration = MediaState.m_VolumeGeneration ^ 0xC0FFEEULL;
			if(LxStatus.m_DurationMs > 0)
				Model.m_DurationMs = LxStatus.m_DurationMs;
			if(MediaState.m_DurationMs <= 0 && LxStatus.m_DurationMs > 0)
			{
				Model.m_PositionMs = LxStatus.m_PositionMs;
				Model.m_PositionUpdatedTick = 0;
			}
			Model.m_Playing = LxStatus.IsPlaying();
			// CLxMusicIntegration::Seek 依赖 LX 自己的时长；SMTC 有时长但 LX 无时长时不能假装可拖。
			Model.m_CanSeek = LxStatus.m_DurationMs > 0;
		}
		return true;
	}

	if(HasLx)
	{
		Model.m_Valid = true;
		Model.m_UseLx = true;
		Model.m_Playing = LxStatus.IsPlaying();
		str_copy(Model.m_aTitle, LxStatus.m_Title.c_str(), sizeof(Model.m_aTitle));
		str_copy(Model.m_aArtist, LxStatus.m_Artist.c_str(), sizeof(Model.m_aArtist));
		Model.m_PositionMs = LxStatus.m_PositionMs;
		Model.m_DurationMs = LxStatus.m_DurationMs;
		Model.m_PlaybackRate = LxStatus.m_PlaybackRate;
		Model.m_CanPrev = true;
		Model.m_CanPlay = true;
		Model.m_CanPause = true;
		Model.m_CanNext = true;
		Model.m_CanSetVolume = true;
		Model.m_CanSeek = Model.m_DurationMs > 0;
		Model.m_Volume = std::clamp(LxStatus.m_VolumePercent, 0, 100) * 0.01f;
		Model.m_VolumeGeneration = 0xC0FFEEULL;
		return true;
	}
	return false;
}

void CQmScoreboardMediaControls::RenderCard(CUi &Ui, ITextRender &TextRender, CTooltips &Tooltips, CSystemMediaControls &Media, CLxMusicIntegration &LxMusic,
	const SQmScoreboardMediaCardModel &Model, const CUIRect &Card, bool Interactive, float Alpha, ColorRGBA Background, float CoverSpin)
{
	if(!Model.m_Valid || Card.w <= 0.0f || Card.h <= 0.0f)
		return;
	Interactive = Interactive && !Ui.IsPopupOpen();
	const SQmScoreboardMediaCardLayout Layout = QmScoreboardMediaCardLayout(Card);
	const IUiContext Ctx = ui_widget::ControlContext(&Ui);
	const ColorRGBA Foreground = ResolveUiSurfaceForeground(Background);
	const ColorRGBA PreviousColor = TextRender.GetTextColor();
	const ColorRGBA PreviousOutline = TextRender.GetTextOutlineColor();
	const auto PreviousFont = TextRender.GetFontPreset();
	const auto PreviousFlags = TextRender.GetRenderFlags();
	TextRender.SetFontPreset(EFontPreset::DEFAULT_FONT);
	TextRender.SetRenderFlags(0);

	// 圆形封面与底栏媒体条、HUD 灵动岛共用同一张预烘贴图。
	if(Model.m_Cover.IsValid() && !Model.m_Cover.IsNullTexture())
	{
		IGraphics *pGraphics = Ui.Graphics();
		pGraphics->TextureSet(Model.m_Cover);
		pGraphics->QuadsBegin();
		pGraphics->QuadsSetRotation(CoverSpin);
		pGraphics->SetColor(1.0f, 1.0f, 1.0f, Alpha);
		const IGraphics::CQuadItem CoverQuad(Layout.m_Cover.x, Layout.m_Cover.y, Layout.m_Cover.w, Layout.m_Cover.h);
		pGraphics->QuadsDrawTL(&CoverQuad, 1);
		pGraphics->QuadsEnd();
		pGraphics->QuadsSetRotation(0.0f);
		pGraphics->TextureClear();
	}
	else
	{
		DrawPill(Ctx, Layout.m_Cover, Foreground.WithMultipliedAlpha(0.14f * Alpha));
		CUIRect Icon = Layout.m_Cover;
		Icon.Margin(Layout.m_Cover.w * 0.26f, &Icon);
		Ui.DrawQmIcon(Icon, EQmIcon::MUSIC, FontIcons::FONT_ICON_MUSIC, Foreground.WithMultipliedAlpha(0.55f * Alpha));
	}

	char aLabel[256];
	if(Model.m_aTitle[0] != '\0' && Model.m_aArtist[0] != '\0')
		str_format(aLabel, sizeof(aLabel), "%s - %s", Model.m_aTitle, Model.m_aArtist);
	else
		str_copy(aLabel, Model.m_aTitle[0] != '\0' ? Model.m_aTitle : Model.m_aArtist, sizeof(aLabel));
	// 与计分板其余文本一致：使用全局默认的弱描边（半透明黑，视觉上呈灰色），
	// 不用 QmUi 深色主题那种全不透明的纯黑描边。
	const ColorRGBA OutlineColor = TextRender.DefaultTextOutlineColor();
	TextRender.TextColor(Foreground.WithMultipliedAlpha(Alpha));
	TextRender.TextOutlineColor(OutlineColor.WithMultipliedAlpha(Alpha));
	const bool HasLyric = Model.m_HasLyric && Model.m_aLyric[0] != '\0';
	constexpr float TitleFontSize = 11.5f;
	CUIRect TitleRect = Layout.m_Title;
	if(HasLyric && Layout.m_Title.w > 0.0f)
	{
		const float TitleNatural = TextRender.TextWidth(TitleFontSize, aLabel, -1, -1.0f, TEXTFLAG_DISALLOW_NEWLINE);
		TitleRect.w = QmScoreboardMediaTitleWidth(TitleNatural, Layout.m_Title.w, true);
	}
	const float TitleCenterY = TitleRect.y + TitleRect.h * 0.5f;
	const SMediaLineMetrics TitleLine = MeasureMediaLine(TextRender, TitleFontSize, aLabel);
	RenderMediaLine(TextRender, TitleLine, TitleRect.x, TitleCenterY, TitleFontSize, aLabel, TitleRect.w,
		Foreground.WithMultipliedAlpha(Alpha), OutlineColor.WithMultipliedAlpha(Alpha));
	if(HasLyric && Layout.m_Title.w > 0.0f)
	{
		const float LyricX = TitleRect.x + TitleRect.w + QmScoreboardMediaLyricGap;
		const float LyricW = Layout.m_Title.x + Layout.m_Title.w - LyricX;
		constexpr float LyricFontSize = 10.0f;
		if(LyricW >= 24.0f)
		{
			const SMediaLineMetrics LyricLine = MeasureMediaLine(TextRender, LyricFontSize, Model.m_aLyric);
			const float LyricCenterY = Layout.m_Title.y + Layout.m_Title.h * 0.5f;
			RenderMediaLine(TextRender, LyricLine, LyricX, LyricCenterY, LyricFontSize, Model.m_aLyric, LyricW,
				Foreground.WithMultipliedAlpha(Alpha * 0.42f), OutlineColor.WithMultipliedAlpha(Alpha * 0.42f));
			const float Progress = std::clamp(Model.m_LyricProgress, 0.0f, 1.0f);
			const float LyricVisibleWidth = MediaLineVisibleWidth(LyricLine, LyricW);
			if(Progress > 0.0f && LyricVisibleWidth > 0.0f)
			{
				CUIRect Clip{LyricX, Layout.m_Title.y, LyricVisibleWidth * Progress, Layout.m_Title.h};
				if(Clip.w > 0.0f)
				{
					// 卡拉 OK 进度：按当前行进度裁剪高亮层，左侧已唱部分逐渐变亮。
					Ui.ClipEnable(&Clip);
					RenderMediaLine(TextRender, LyricLine, LyricX, LyricCenterY, LyricFontSize, Model.m_aLyric, LyricW,
						Foreground.WithMultipliedAlpha(Alpha), OutlineColor.WithMultipliedAlpha(Alpha));
					Ui.ClipDisable();
				}
			}
			TextRender.TextColor(Foreground.WithMultipliedAlpha(Alpha));
			TextRender.TextOutlineColor(OutlineColor.WithMultipliedAlpha(Alpha));
		}
	}

	const int64_t NowTick = time_get();
	const int64_t TickFreq = time_freq();
	const int64_t DurationMs = std::max<int64_t>(0, Model.m_DurationMs);
	const bool HoldingSeek = m_SeekPreview || NowTick < m_SeekHoldUntil;
	int64_t PositionMs = HoldingSeek ? m_LocalSeekMs :
					   QmScoreboardMediaInterpolatedPositionMs(Model.m_PositionMs, Model.m_PositionUpdatedTick,
						   Model.m_PlaybackRate, Model.m_Playing, NowTick, TickFreq, DurationMs);
	PositionMs = std::clamp<int64_t>(PositionMs, 0, DurationMs);

	const bool CanSeek = Model.m_CanSeek && DurationMs > 0 && Layout.m_ProgressTrack.w > 0.0f;
	if(!CanSeek && Ui.IsActiveItem(&m_SeekId))
	{
		Ui.SetActiveItem(nullptr);
		m_SeekPreview = false;
	}
	const bool SeekHovered = Interactive && CanSeek && Ui.MouseHovered(&Layout.m_ProgressHit);
	if(SeekHovered)
	{
		Ui.SetHotItem(&m_SeekId);
		if(Ui.MouseButtonClicked(0) && Ui.ActiveItem() == nullptr)
			Ui.SetActiveItem(&m_SeekId);
	}
	const bool Seeking = Interactive && CanSeek && Ui.CheckActiveItem(&m_SeekId);
	if(!Seeking && m_SeekPreview)
	{
		m_SeekPreview = false;
		if(Ui.IsActiveItem(&m_SeekId))
			Ui.SetActiveItem(nullptr);
	}
	int64_t DrawPositionMs = PositionMs;
	if(Seeking)
	{
		DrawPositionMs = QmScoreboardMediaSeekMsAt(Ui.MouseX(), Layout.m_ProgressTrack, DurationMs);
		if(Ui.MouseButton(0))
		{
			m_LocalSeekMs = DrawPositionMs;
			m_SeekPreview = true;
		}
		else
		{
			if(Model.m_UseLx)
				LxMusic.Seek(DrawPositionMs);
			m_LocalSeekMs = DrawPositionMs;
			m_SeekHoldUntil = NowTick + TickFreq;
			m_SeekPreview = false;
			Ui.SetActiveItem(nullptr);
		}
	}
	const float ProgressRatio = DurationMs > 0 ? std::clamp((float)((double)DrawPositionMs / (double)DurationMs), 0.0f, 1.0f) : 0.0f;

	DrawPill(Ctx, Layout.m_ProgressTrack, Foreground.WithMultipliedAlpha(0.22f * Alpha));
	if(ProgressRatio > 0.0f)
	{
		CUIRect Fill = Layout.m_ProgressTrack;
		Fill.w = std::max(1.0f, Layout.m_ProgressTrack.w * ProgressRatio);
		DrawPill(Ctx, Fill, Foreground.WithMultipliedAlpha(0.92f * Alpha));
	}
	if(CanSeek)
	{
		const float Knob = Seeking || SeekHovered ? 10.0f : 8.0f;
		const float CenterX = Layout.m_ProgressTrack.x + Layout.m_ProgressTrack.w * ProgressRatio;
		const float CenterY = Layout.m_ProgressTrack.y + Layout.m_ProgressTrack.h * 0.5f;
		const CUIRect KnobRect{CenterX - Knob * 0.5f, CenterY - Knob * 0.5f, Knob, Knob};
		DrawPill(Ctx, KnobRect, Foreground.WithMultipliedAlpha(Alpha));
	}
	if(Layout.m_ShowTime)
	{
		char aCurrent[32];
		char aTotal[32];
		char aRest[48];
		FormatMediaTime(DrawPositionMs, aCurrent, sizeof(aCurrent));
		FormatMediaTime(DurationMs, aTotal, sizeof(aTotal));
		str_format(aRest, sizeof(aRest), " / %s", aTotal);
		constexpr float TimeFontSize = 9.0f;
		const SMediaLineMetrics CurrentLine = MeasureMediaLine(TextRender, TimeFontSize, aCurrent);
		const SMediaLineMetrics RestLine = MeasureMediaLine(TextRender, TimeFontSize, aRest);
		const SQmScoreboardMediaTimeRects TimeRects = QmScoreboardMediaTimeRects(Layout.m_TimeLabel, CurrentLine.m_Width, RestLine.m_Width);
		const float TimeCenterY = Layout.m_TimeLabel.y + Layout.m_TimeLabel.h * 0.5f;
		const ColorRGBA TimeColor = Foreground.WithMultipliedAlpha(0.80f * Alpha);
		const ColorRGBA TimeOutline = OutlineColor.WithMultipliedAlpha(0.80f * Alpha);
		const float CurrentVisibleWidth = MediaLineVisibleWidth(CurrentLine, TimeRects.m_Current.w);
		RenderMediaLine(TextRender, CurrentLine, TimeRects.m_Current.x + TimeRects.m_Current.w - CurrentVisibleWidth,
			TimeCenterY, TimeFontSize, aCurrent, TimeRects.m_Current.w, TimeColor, TimeOutline);
		RenderMediaLine(TextRender, RestLine, TimeRects.m_Rest.x, TimeCenterY, TimeFontSize, aRest, TimeRects.m_Rest.w,
			TimeColor, TimeOutline);
	}

	constexpr float IconFontSize = 12.5f;
	const char *apLabels[] = {Localize("Previous track"), Localize("Play/Pause"), Localize("Next track")};
	const bool aEnabled[] = {Model.m_CanPrev, Model.m_Playing ? Model.m_CanPause : Model.m_CanPlay, Model.m_CanNext};
	for(int Index = 0; Index < 3; ++Index)
	{
		const CUIRect &Button = Layout.m_aTransport[Index];
		if(Button.w <= 0.0f || Button.h <= 0.0f)
			continue;
		ui_widget::SButtonSurfaceOptions Options;
		Options.m_Role = EUiButtonRole::ICON;
		Options.m_BorderWidth = 0.0f;
		Options.m_Enabled = Interactive && aEnabled[Index];
		Options.m_Color = ResolveConfiguredControlSurface().WithMultipliedAlpha(Alpha);
		const ColorRGBA Fill = ui_widget::DrawButtonSurface(Ctx, &m_aButtons[Index], Button, Options);
		CUiScopedSurfaceText SurfaceText(&TextRender, Fill);
		TextRender.SetFontPreset(EFontPreset::ICON_FONT);
		TextRender.SetRenderFlags(TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | TEXT_RENDER_FLAG_NO_X_BEARING | TEXT_RENDER_FLAG_NO_Y_BEARING);
		const ColorRGBA ButtonForeground = ResolveUiSurfaceForeground(SurfaceText.Surface());
		TextRender.TextColor(ButtonForeground.WithAlpha(Alpha * (Options.m_Enabled ? 1.0f : 0.65f)));
		TextRender.TextOutlineColor(ResolveUiTextOutlineColor(ButtonForeground, Alpha));
		if(Index == 1)
		{
			const ui_widget::SIconSwapBinding PlayPauseIcon = ui_widget::ResolvePlayPauseIconSwapBinding(
				Ctx, Model.m_Playing, str_quickhash("scoreboard-media-playpause"), &m_aButtons[Index]);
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
				{
					if(Model.m_UseLx)
						LxMusic.Previous();
					else
						Media.Previous();
				}
				else if(Index == 1)
				{
					if(Model.m_UseLx)
						LxMusic.PlayPause();
					else
						Media.PlayPause();
				}
				else
				{
					if(Model.m_UseLx)
						LxMusic.Next();
					else
						Media.Next();
				}
			}
		}
	}

	if(Layout.m_ShowVolume)
	{
		if(Model.m_VolumeGeneration != m_VolumeGeneration)
		{
			if(Ui.ActiveItem() == &m_VolumeId)
				Ui.SetActiveItem(nullptr);
			m_VolumeGeneration = Model.m_VolumeGeneration;
			m_LastVolumeRequest = 0;
		}
		if(!Model.m_CanSetVolume)
		{
			if(Ui.IsActiveItem(&m_VolumeId))
				Ui.SetActiveItem(nullptr);
			m_LastVolumeRequest = 0;
		}
		if(!Ui.IsActiveItem(&m_VolumeId) && (m_LastVolumeRequest == 0 || time_get() - m_LastVolumeRequest > time_freq() / 2))
			m_LocalVolume = Model.m_Volume;
		const bool Hovered = Interactive && Model.m_CanSetVolume && Ui.MouseHovered(&Layout.m_VolumeHit);
		if(Hovered)
		{
			Ui.SetHotItem(&m_VolumeId);
			if(Ui.MouseButtonClicked(0) && Ui.ActiveItem() == nullptr)
				Ui.SetActiveItem(&m_VolumeId);
		}
		const bool Dragging = Interactive && Model.m_CanSetVolume && Ui.CheckActiveItem(&m_VolumeId);
		float NextVolume = m_LocalVolume;
		if(Dragging)
		{
			NextVolume = QmScoreboardMediaVolumeAt(Ui.MouseX(), Layout.m_VolumeTrack);
			if(!Ui.MouseButton(0))
				Ui.SetActiveItem(nullptr);
		}
		else if(Hovered && Ui.ActiveItem() == nullptr && !Ui.UnderlyingScrollBlocked())
		{
			Ui.RegisterWheelOwner(&m_VolumeId, EUiWheelOwnerPriority::COMPOSITE_CONTROL, Layout.m_VolumeHit, true);
			float WheelDelta = 0.0f;
			if(Ui.TryConsumeWheel(&m_VolumeId, &WheelDelta))
				NextVolume = QmScoreboardMediaWheelVolume(m_LocalVolume, WheelDelta);
		}
		const bool VolumeChanged = NextVolume != m_LocalVolume;
		if(VolumeChanged || Dragging)
			m_LocalVolume = NextVolume;
		if(VolumeChanged)
		{
			if(Model.m_UseLx)
				LxMusic.SetVolume(m_LocalVolume);
			else
				Media.SetVolume(m_VolumeGeneration, m_LocalVolume);
			m_LastVolumeRequest = time_get();
		}
		else if(Dragging)
		{
			// 保持释放后的短暂本地态，避免模型旧值在松手瞬间回弹；静止拖动不重复发请求。
			m_LastVolumeRequest = time_get();
		}
		const float VolumeAlpha = Alpha * (Model.m_CanSetVolume ? 1.0f : 0.35f);
		const ColorRGBA VolumeColor = Foreground.WithMultipliedAlpha(VolumeAlpha);
		DrawPill(Ctx, Layout.m_VolumeTrack, VolumeColor.WithMultipliedAlpha(0.22f));
		const float VolumeRatio = std::clamp(m_LocalVolume, 0.0f, 1.0f);
		if(VolumeRatio > 0.0f)
		{
			CUIRect Fill = Layout.m_VolumeTrack;
			Fill.w = std::max(1.0f, Layout.m_VolumeTrack.w * VolumeRatio);
			DrawPill(Ctx, Fill, VolumeColor.WithMultipliedAlpha(0.92f));
		}
		if(Model.m_CanSetVolume)
		{
			const float Knob = Dragging || Hovered ? 10.0f : 8.0f;
			const float CenterX = Layout.m_VolumeTrack.x + Layout.m_VolumeTrack.w * VolumeRatio;
			const float CenterY = Layout.m_VolumeTrack.y + Layout.m_VolumeTrack.h * 0.5f;
			const CUIRect KnobRect{CenterX - Knob * 0.5f, CenterY - Knob * 0.5f, Knob, Knob};
			DrawPill(Ctx, KnobRect, VolumeColor);
		}
		char aVolume[48];
		if(Model.m_CanSetVolume)
			str_format(aVolume, sizeof(aVolume), "%s: %d%%", Localize("Volume"), round_to_int(m_LocalVolume * 100.0f));
		else
			str_format(aVolume, sizeof(aVolume), "%s: --", Localize("Volume"));
		constexpr float VolumeFontSize = 9.0f;
		const SMediaLineMetrics VolumeLine = MeasureMediaLine(TextRender, VolumeFontSize, aVolume);
		// 音量文字右对齐到音量条左侧，保持与时间/进度条相同的 4px 间隔。
		const float VolumeVisibleWidth = MediaLineVisibleWidth(VolumeLine, Layout.m_VolumeLabel.w);
		RenderMediaLine(TextRender, VolumeLine, Layout.m_VolumeLabel.x + Layout.m_VolumeLabel.w - VolumeVisibleWidth,
			Layout.m_VolumeLabel.y + Layout.m_VolumeLabel.h * 0.5f, VolumeFontSize, aVolume, Layout.m_VolumeLabel.w,
			VolumeColor, OutlineColor.WithMultipliedAlpha(VolumeAlpha));
		if(Interactive)
			Tooltips.DoSmallToolTip(&m_VolumeId, &Layout.m_VolumeHit, Model.m_CanSetVolume ? Localize("Music player volume") : Localize("Volume unavailable for this player"), 10.0f);
	}

	TextRender.SetFontPreset(PreviousFont);
	TextRender.SetRenderFlags(PreviousFlags);
	TextRender.TextColor(PreviousColor);
	TextRender.TextOutlineColor(PreviousOutline);
}
