#include "QmLyricsHud.h"

#include "UiTheme.h"
#include "UiTokens.h"

#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/components/hud_editor.h>
#include <game/client/components/hud_media_island_logic.h>
#include <game/client/ui.h>

#include <cmath>

namespace
{
	bool EnableMappedClip(IGraphics &Graphics, const CUIRect &Rect)
	{
		float X0, Y0, X1, Y1;
		Graphics.GetScreen(&X0, &Y0, &X1, &Y1);
		const float ScaleX = Graphics.ScreenWidth() / std::max(0.001f, X1 - X0);
		const float ScaleY = Graphics.ScreenHeight() / std::max(0.001f, Y1 - Y0);
		const int Left = std::clamp(static_cast<int>(std::floor((Rect.x - X0) * ScaleX)), 0, Graphics.ScreenWidth());
		const int Top = std::clamp(static_cast<int>(std::floor((Rect.y - Y0) * ScaleY)), 0, Graphics.ScreenHeight());
		const int Right = std::clamp(static_cast<int>(std::ceil((Rect.x + Rect.w - X0) * ScaleX)), 0, Graphics.ScreenWidth());
		const int Bottom = std::clamp(static_cast<int>(std::ceil((Rect.y + Rect.h - Y0) * ScaleY)), 0, Graphics.ScreenHeight());
		if(Right <= Left || Bottom <= Top)
			return false;
		Graphics.ClipEnable(Left, Top, Right - Left, Bottom - Top);
		return true;
	}
}

void QmRenderLyricsRows(IGraphics &Graphics, ITextRender &TextRender, const CUIRect &Rect,
	const char *const *ppRows, int RowCount, float FontSize, ColorRGBA Color, float Progress)
{
	RowCount = std::clamp(RowCount, 0, 2);
	if(RowCount == 0 || Rect.w <= 0.0f || Rect.h <= 0.0f)
		return;
	const ColorRGBA PreviousColor = TextRender.GetTextColor();
	const float LineHeight = Rect.h / RowCount;
	for(int Index = 0; Index < RowCount; ++Index)
	{
		const char *pText = ppRows[Index];
		if(pText == nullptr || pText[0] == '\0')
			continue;
		const CUIRect Row{Rect.x, Rect.y + Index * LineHeight, Rect.w, LineHeight};
		const float Size = std::min(LineHeight, FontSize * (Index == 0 ? 1.0f : 0.9f));
		float Top = 0.0f;
		float Bottom = 0.0f;
		STextSizeProperties Props{};
		Props.m_pVisualTop = &Top;
		Props.m_pVisualBottom = &Bottom;
		const float Width = TextRender.TextWidth(Size, pText, -1, -1.0f, TEXTFLAG_DISALLOW_NEWLINE, Props);
		const float Offset = QmLyricsScrollOffset(Width, Row.w, Progress);
		const float X = Width <= Row.w ? Row.x + (Row.w - Width) * 0.5f : Row.x - Offset;
		const float Y = Row.y + Row.h * 0.5f - (Top + Bottom) * 0.5f;
		TextRender.TextColor(Color.WithMultipliedAlpha(Index == 0 ? 1.0f : 0.8f));
		if(EnableMappedClip(Graphics, Row))
		{
			CTextCursor Cursor;
			Cursor.m_FontSize = Size;
			Cursor.m_Flags = TEXTFLAG_RENDER | TEXTFLAG_DISALLOW_NEWLINE;
			Cursor.SetPosition(vec2(X, Y));
			TextRender.TextEx(&Cursor, pText);
			Graphics.ClipDisable();
		}
	}
	TextRender.TextColor(PreviousColor);
}

void QmRenderLyricsIsland(IGraphics &Graphics, ITextRender &TextRender, CHudEditor &Editor,
	const CUIRect &Anchor, float ScreenWidth, float ScreenHeight, const char *const *ppRows, int RowCount,
	float Progress, const CUi *pBlurSource, float Presence)
{
	const bool FollowWidth = g_Config.m_QmLyricsIslandFollowWidth != 0;
	CUIRect Panel = QmLyricsIslandLayout(Anchor, ScreenWidth, ScreenHeight, RowCount, FollowWidth);
	if(Panel.w <= 0.0f || Panel.h <= 0.0f)
		return;
	// 跟随时横向边界完全取自主岛，旧横向位置和缩放只在关闭跟随后恢复。
	// 纵向同样跟随主岛底边：主岛因地图进度等底部行变高时，旧布局保存的屏幕绝对
	// 纵坐标会落进主岛内部并遮挡其内容，因此以附岛默认落点（主岛底边下方留白）
	// 作为纵向下限，保留向下拖动但不再允许盖住主岛。
	const auto Placement = FollowWidth ? QmHudEditor::EHorizontalPlacement::DefaultPosition : QmHudEditor::EHorizontalPlacement::VisibleBounds;
	const float MinimumAnchorY = FollowWidth ? Panel.y : QmHudEditor::NO_MINIMUM_ANCHOR_Y;
	const auto Scope = Editor.BeginTransform(EHudEditorElement::Lyrics, Panel, Panel, Placement, !FollowWidth, true, MinimumAnchorY);
	const float Alpha = std::clamp(Presence, 0.0f, 1.0f);
	const float Scale = mix(ui_token::lyrics_island::HIDDEN_SCALE, 1.0f, Presence);
	Panel.x += Panel.w * (1.0f - Scale) * 0.5f;
	Panel.y -= (1.0f - Presence) * (3.5f + Panel.h * ui_token::lyrics_island::SLIDE_HEIGHT_RATIO);
	Panel.w *= Scale;
	Panel.h *= Scale;
	const auto PreviousPreset = TextRender.GetFontPreset();
	const auto PreviousFlags = TextRender.GetRenderFlags();
	const auto PreviousOutline = TextRender.GetTextOutlineColor();
	TextRender.SetFontPreset(EFontPreset::DEFAULT_FONT);
	TextRender.SetRenderFlags(QmLyricsIslandTextIsAnimating(Presence) ? TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT : 0);
	TextRender.TextOutlineColor(0.0f, 0.0f, 0.0f, 0.42f * Alpha);
	const float Radius = std::min(Panel.h * 0.5f, 4.9f);
	ColorRGBA Background = ResolveConfiguredHudIslandBackground(Alpha);
	float X0, Y0, X1, Y1;
	Graphics.GetScreen(&X0, &Y0, &X1, &Y1);
	SHudMediaIslandSdfRenderState State;
	State.m_MainRect = Panel;
	State.m_MainRadius = Radius;
	State.m_MainCorners = Scope.m_Corners;
	State.m_BackgroundColor = Background;
	State.m_ScreenPixelSize = std::max((X1 - X0) / std::max(1, Graphics.ScreenWidth()), (Y1 - Y0) / std::max(1, Graphics.ScreenHeight()));
	State.m_OuterShadowSize = 0.0f;
	State.m_OuterShadowOpacity = 0.0f;
	State.m_Rect = QmHudMediaIslandSdfOuterRect(State);
	const CUIRect Screen{X0, Y0, X1 - X0, Y1 - Y0};
	// 淡入淡出时实际采样的是面板，稳定后则是包含边缘过渡的 SDF 外框。
	const vec4 Uv = pBlurSource ? QmHudMediaIslandBackdropUv(Alpha < 1.0f ? Panel : State.m_Rect, Screen) : vec4();
	auto Backdrop = pBlurSource ? pBlurSource->GaussianBlurTarget(&Uv) : IGraphics::CRenderTargetHandle();
	if(Backdrop.IsValid() && Alpha < 1.0f)
	{
		// 合并 SDF 的模糊底图总是不透明。过渡期间分两层合成，让模糊与染色一起淡出。
		IGraphics::SRenderTargetDrawParams Blur;
		Blur.m_X = Panel.x;
		Blur.m_Y = Panel.y;
		Blur.m_W = Panel.w;
		Blur.m_H = Panel.h;
		Blur.m_Corners = Scope.m_Corners;
		Blur.m_Rounding = Radius;
		Blur.m_Alpha = Background.a < 0.999f ? std::clamp((Alpha - Background.a) / (1.0f - Background.a), 0.0f, 1.0f) : 0.0f;
		Blur.SetTextureCoordinates(Uv.x, Uv.y, Uv.x + Uv.z, Uv.y + Uv.w);
		Graphics.DrawRenderTarget(Backdrop, Blur);
		Backdrop = {};
	}
	if(Backdrop.IsValid())
		State.m_BackdropUv = Uv;
	IGraphics::SMediaIslandSdfParams Params;
	if(Graphics.HasMediaIslandSdf() && QmHudMediaIslandBuildGpuSdfParams(State, Params))
		Graphics.RenderMediaIslandSdf(Params, Backdrop);
	else
		Graphics.DrawRect(Panel.x, Panel.y, Panel.w, Panel.h, Background, Scope.m_Corners, Radius);
	const CUIRect TextRect{Panel.x + 4.9f * Scale, Panel.y + 1.75f * Scale, std::max(0.0f, Panel.w - 9.8f * Scale), std::max(0.0f, Panel.h - 3.5f * Scale)};
	QmRenderLyricsRows(Graphics, TextRender, TextRect, ppRows, RowCount, 4.368f * Scale,
		ui_token::color::ADAPTIVE_ON_DARK.WithAlpha(0.90f * Alpha), Progress);
	TextRender.SetFontPreset(PreviousPreset);
	TextRender.SetRenderFlags(PreviousFlags);
	TextRender.TextOutlineColor(PreviousOutline);
	Editor.EndTransform(Scope);
}
