#include "music_world_lyrics.h"

#include <game/client/QmUi/UiTextRenderState.h>
#include <game/client/render.h>
#include <game/client/ui_rect.h>

#include <new>
#include <stdexcept>

namespace QmMusicLyrics
{
	namespace
	{
		enum class ETextPaintPass
		{
			GLOW,
			SHADOW,
			FILL,
		};

		struct SLyricPaint
		{
			const SWorldLyric &m_Line;
			const SWorldLyricPalette &m_Palette;
			EWorldLyricStyle m_Style;
			ETextPaintPass m_Pass;
		};

		ColorRGBA SampleLyric(vec2 Position, const void *pContext)
		{
			const auto &Paint = *static_cast<const SLyricPaint *>(pContext);
			const float Progress = Paint.m_Line.m_Timing.m_Characters;
			const float Count = static_cast<float>(Paint.m_Line.m_aCharacterCounts[0]);
			float Sung = 0.0f;
			if(Paint.m_Style == EWorldLyricStyle::CLASSIC || Progress >= Count)
				Sung = 1.0f;
			else if(Progress > 0.0f)
			{
				// 靠近整句两端逐渐收窄羽化带，首尾能连续到达全隐和全亮。
				const float Feather = std::min({world_lyrics::FEATHER_CHARACTERS, Progress, Count - Progress});
				Sung = WorldLyricSmooth(0.5f + (Progress - Position.x) / Feather);
			}
			const float Preview = Paint.m_Style == EWorldLyricStyle::KARAOKE ? world_lyrics::PREVIEW_ALPHA : 0.0f;
			const float Opacity = mix(Preview, 1.0f, Sung);
			if(Paint.m_Pass == ETextPaintPass::SHADOW)
			{
				// 描边纹理包含字芯，半透明预告和羽化带下减弱透过填充的暗色。
				return ui_token::color::NEUTRAL_WHITE.WithAlpha(Opacity * Opacity);
			}
			const ColorRGBA Highlight = WorldLyricPaletteColor(Paint.m_Palette, Position.y);
			if(Paint.m_Pass == ETextPaintPass::GLOW)
			{
				const ColorRGBA Glow = Paint.m_Palette.m_Top == Paint.m_Palette.m_Bottom ? Paint.m_Palette.m_Glow :
													   WorldLyricMixColor(Paint.m_Palette.m_Glow, Highlight, world_lyrics::GLOW_GRADIENT_MIX);
				return Glow.WithAlpha(Opacity);
			}
			return WorldLyricMixColor(world_lyrics::TEXT, Highlight, Sung).WithAlpha(Opacity);
		}

		float LiftLyric(int Character, const void *pContext)
		{
			const auto &Paint = *static_cast<const SLyricPaint *>(pContext);
			const auto &Timing = Paint.m_Line.m_Timing;
			if(Paint.m_Style != EWorldLyricStyle::KARAOKE || Character < Timing.m_WordStart || Character >= Timing.m_WordEnd)
				return 0.0f;
			return world_lyrics::WORD_LIFT * std::sin(pi * Timing.m_WordProgress);
		}

		void DrawLyricRule(IGraphics &Graphics, vec2 Center, float Width, float Progress, const ColorRGBA &Color)
		{
			const float Left = Center.x - Width * 0.5f;
			const float Front = Left + Width * Progress;
			const float Right = Left + Width;
			Graphics.TextureClear();
			Graphics.QuadsBegin();
			const auto Segment = [&](float X0, float X1, float Alpha0, float Alpha1) {
				if(X1 <= X0)
					return;
				const IGraphics::CColorVertex aColors[] = {
					{0, Color.WithMultipliedAlpha(Alpha0)}, {1, Color.WithMultipliedAlpha(Alpha1)},
					{2, Color.WithMultipliedAlpha(Alpha1)}, {3, Color.WithMultipliedAlpha(Alpha0)}};
				Graphics.SetColorVertex(aColors, std::size(aColors));
				const IGraphics::CQuadItem Quad(X0, Center.y, X1 - X0, world_lyrics::RULE_THICKNESS);
				Graphics.QuadsDrawTL(&Quad, 1);
			};
			const float Preview = world_lyrics::RULE_PREVIEW_ALPHA;
			Segment(Left, Left + (Front - Left) * 0.5f, 0.0f, 1.0f);
			Segment(Left + (Front - Left) * 0.5f, Front, 1.0f, Progress == 1.0f ? 0.0f : Preview);
			Segment(Front, Right, Progress == 0.0f ? 0.0f : Preview, 0.0f);
			if(Progress == 0.0f)
			{
				Segment(Left, Center.x, 0.0f, Preview);
				Segment(Center.x, Right, Preview, 0.0f);
			}
			Graphics.QuadsEnd();
			Graphics.SetColor(ui_token::color::NEUTRAL_WHITE);
		}

		void DrawLyricParticles(IGraphics &Graphics, const CWorldLyricParticles &Particles, const ColorRGBA &Color, float Opacity, double Now)
		{
			bool Drawing = false;
			for(const auto &Particle : Particles.Particles())
			{
				const double Age = Now - Particle.m_BornAt;
				if(Particle.m_BornAt < 0.0 || Age < 0.0 || Age >= world_lyrics::PARTICLE_LIFE)
					continue;
				if(!Drawing)
				{
					Graphics.TextureClear();
					Graphics.QuadsBegin();
					Drawing = true;
				}
				const float T = WorldLyricFraction(Age, world_lyrics::PARTICLE_LIFE);
				const float Alpha = Opacity * world_lyrics::PARTICLE_ALPHA * std::sin(pi * T);
				const vec2 Pos = Particle.m_Origin + Particle.m_Velocity * static_cast<float>(Age) + vec2(world_lyrics::PARTICLE_WIND * T * T, 0.0f);
				const float Radius = world_lyrics::PARTICLE_SIZE * (1.0f - T * 0.5f);
				const std::array<vec2, 4> aPoints{{{Pos.x - Radius, Pos.y}, {Pos.x, Pos.y - Radius}, {Pos.x + Radius, Pos.y}, {Pos.x, Pos.y + Radius}}};
				const auto Edge = Color.WithAlpha(0.0f);
				const IGraphics::CColorVertex aColors[] = {{0, Color.WithAlpha(Alpha)}, {1, Edge}, {2, Edge}, {3, Edge}};
				Graphics.SetColorVertex(aColors, std::size(aColors));
				for(size_t Side = 0; Side < aPoints.size(); ++Side)
				{
					const vec2 From = aPoints[Side];
					const vec2 To = aPoints[(Side + 1) % aPoints.size()];
					const IGraphics::CFreeformItem Quad(Pos.x, Pos.y, From.x, From.y, To.x, To.y, To.x, To.y);
					Graphics.QuadsDrawFreeform(&Quad, 1);
				}
			}
			if(Drawing)
			{
				Graphics.QuadsEnd();
				Graphics.SetColor(ui_token::color::NEUTRAL_WHITE);
			}
		}
	}

	void CWorldLyricsRenderer::ClearRow(ITextRender &TextRender, SCachedRow &Row)
	{
		Row.m_Initialized = false;
		Row.m_CreationFailed = false;
		TextRender.DeleteTextContainer(Row.m_Container);
		Row.m_Text.clear();
	}

	bool CWorldLyricsRenderer::HasRows() const
	{
		const auto HasContainer = [](const SCachedRow &Row) { return Row.m_Container.m_Index >= 0; };
		return std::any_of(m_aHeading.begin(), m_aHeading.end(), HasContainer) ||
		       std::any_of(m_aaRows.begin(), m_aaRows.end(), [&](const auto &aRows) {
			       return std::any_of(aRows.begin(), aRows.end(), HasContainer);
		       });
	}

	void CWorldLyricsRenderer::Reset(ITextRender &TextRender)
	{
		const auto Release = [&](SCachedRow &Row) {
			try
			{
				ClearRow(TextRender, Row);
			}
			catch(const std::bad_alloc &)
			{
				// 持久句柄留给下一次重置或绘制清理。
			}
			catch(const std::length_error &)
			{
			}
		};
		for(auto &aRows : m_aaRows)
			for(auto &Row : aRows)
				Release(Row);
		for(auto &Row : m_aHeading)
			Release(Row);
		m_Stack = {};
		m_Particles = {};
		m_EmissionLine = 0;
		m_EmissionCharacter = 0.0f;
		m_BakeZoom = 0.0f;
		m_HasHeadingPosition = false;
	}

	void CWorldLyricsRenderer::PrepareRow(ITextRender &TextRender, SCachedRow &Row, std::string_view Text, float FontSize, bool TrackGlyphs, bool SingleLine, float LineWidth)
	{
		if(Text.empty())
		{
			if(Row.m_Initialized || Row.m_CreationFailed || Row.m_Container.m_Index >= 0)
				ClearRow(TextRender, Row);
			return;
		}
		const uint64_t AtlasRevision = TextRender.GlyphAtlasRevision();
		const auto Layout = TextRender.GetTextContainerLayout();
		const bool Matches = Row.m_Text == Text && Row.m_FontSize == FontSize && Row.m_LineWidth == LineWidth &&
				     Row.m_AtlasRevision == AtlasRevision && Row.m_Layout == Layout;
		if(Matches && (Row.m_CreationFailed || (Row.m_Initialized && Row.m_Container.Valid())))
			return;
		std::string PreparedText(Text);
		ClearRow(TextRender, Row);
		CTextCursor Cursor;
		Cursor.m_FontSize = FontSize;
		Cursor.m_LineWidth = LineWidth;
		Cursor.m_TrackGlyphPositions = TrackGlyphs;
		if(SingleLine)
			Cursor.m_Flags |= TEXTFLAG_DISALLOW_NEWLINE | TEXTFLAG_ELLIPSIS_AT_END;
		const bool Created = TextRender.CreateTextContainer(Row.m_Container, &Cursor, PreparedText.c_str()) && Row.m_Container.Valid();
		Row.m_Text.swap(PreparedText);
		Row.m_FontSize = FontSize;
		Row.m_LineWidth = LineWidth;
		Row.m_AtlasRevision = AtlasRevision;
		Row.m_Layout = Layout;
		Row.m_Size = Created ? TextRender.GetBoundingBoxTextContainer(Row.m_Container).Size() : vec2(0.0f, 0.0f);
		Row.m_Initialized = Created;
		// 暂时无法取得文字池槽位时，保留下一帧的重试入口。
		Row.m_CreationFailed = !Created && Cursor.m_CharCount > 0;
	}

	void CWorldLyricsRenderer::Render(ITextRender &TextRender, IGraphics &Graphics, const CWorldLyricsState &State, vec2 Camera, float Zoom, bool Zooming, double Now,
		EWorldLyricStyle Style, bool Effects, const SWorldLyricRenderPass &Pass)
	try
	{
		const float Opacity = std::clamp(Pass.m_Opacity, 0.0f, 1.0f);
		const CUIRect *pPreview = Pass.m_pPreview;
		// 预览框的歌曲名常显在左上角；世界内题头仍受氛围开关与计时控制。
		const bool PreviewHeading = pPreview != nullptr && !State.Title().empty();
		const bool WorldHeading = pPreview == nullptr && Effects && !State.Title().empty();
		const float HeadingAlpha = PreviewHeading ? Opacity : WorldHeading ? State.TitleAlpha(Now) * Opacity :
										     0.0f;
		if(!Pass.m_Available || Pass.m_Selected != Pass.m_Layer || !(Opacity > 0.0f) || (!State.HasLines() && HeadingAlpha <= 0.0f))
			return;
		const float Scale = Pass.m_pPreview || !(Pass.m_Scale > 0.0f) ? 1.0f : Pass.m_Scale;
		if(m_LastScale != Scale)
		{
			// 粒子和题头记录的是缩放前的世界坐标，改变字号时不复用旧空间的发射点。
			m_Particles = {};
			m_HeadingPosition *= m_LastScale / Scale;
			m_LastScale = Scale;
		}
		if(m_Epoch != State.Epoch())
		{
			m_Epoch = State.Epoch();
			m_BakeZoom = 0.0f;
			m_Stack = {};
			m_Particles = {};
			m_EmissionLine = 0;
			m_HasHeadingPosition = false;
		}
		CUiScopedTextRenderState TextState(TextRender);
		float X0, Y0, X1, Y1;
		Graphics.GetScreen(&X0, &Y0, &X1, &Y1);
		struct SRestoreScreen
		{
			IGraphics &m_Graphics;
			CScreenRect m_Screen;
			~SRestoreScreen() { m_Graphics.MapScreen(m_Screen); }
		};
		const SRestoreScreen RestoreScreen{Graphics, CScreenRect(vec2(X0, Y0), vec2(X1, Y1))};
		TextRender.SetRenderFlags(TEXT_RENDER_FLAG_NO_FIRST_CHARACTER_X_BEARING | TEXT_RENDER_FLAG_NO_LAST_CHARACTER_ADVANCE |
					  TEXT_RENDER_FLAG_QM_NAMEPLATE | TEXT_RENDER_FLAG_QM_SUBPIXEL_OFFSET | TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT);
		TextRender.TextColor(ui_token::color::NEUTRAL_WHITE);
		TextRender.TextOutlineColor(ui_token::color::NEUTRAL_WHITE);
		TextRender.SetFontPreset(EFontPreset::DEFAULT_FONT);
		// 调整中复用原字形；结束后只按最终放大倍数重建一次，缩小时保留原有精度。
		if(!Zooming || m_BakeZoom <= 0.0f)
			m_BakeZoom = Zoom / std::max(Scale, 1.0f);
		float PreviewScale = 1.0f;
		if(pPreview)
		{
			// 预览沿用世界文字的字号、逐字遮罩和粒子。把卡片中心映射到原点，留出浮动空间。
			constexpr float Width = world_lyrics::LINE_WIDTH + 2.0f * world_lyrics::CULL_PADDING;
			constexpr float Height = world_lyrics::MAIN_SIZE + world_lyrics::TRANSLATION_SIZE + world_lyrics::ROW_GAP + 2.0f * world_lyrics::ENTER_LIFT;
			PreviewScale = std::min(pPreview->w / Width, pPreview->h / Height);
			if(PreviewScale <= 0.0f)
				return;
			const vec2 Center = pPreview->Center();
			Graphics.MapScreen((X0 - Center.x) / PreviewScale, (Y0 - Center.y) / PreviewScale, (X1 - Center.x) / PreviewScale, (Y1 - Center.y) / PreviewScale);
		}
		else
			Graphics.MapScreenToGameInterface(0.0f, 0.0f, m_BakeZoom);

		CWorldLyricStack::TBounds aBounds;
		std::array<float, CWorldLyricsState::SLOT_COUNT> aAlphas{};
		std::array<float, CWorldLyricsState::SLOT_COUNT> aBodyHeights{};
		const bool NeedsHeading = PreviewHeading || WorldHeading;
		if(!NeedsHeading)
			m_HasHeadingPosition = false;
		const float HeadingSize = pPreview != nullptr ? world_lyrics::PREVIEW_TITLE_SIZE : world_lyrics::TITLE_SIZE;
		const float HeadingLineWidth = pPreview != nullptr ?
						       std::max(1.0f, pPreview->w / PreviewScale - 2.0f * world_lyrics::PREVIEW_TITLE_PADDING / PreviewScale) :
						       world_lyrics::LINE_WIDTH;
		PrepareRow(TextRender, m_aHeading[0], NeedsHeading ? State.Title() : std::string_view(), HeadingSize, false, true, HeadingLineWidth);
		TextRender.SetFontPreset(EFontPreset::ICON_FONT);
		PrepareRow(TextRender, m_aHeading[1], NeedsHeading ? FontIcons::FONT_ICON_MUSIC : "", HeadingSize, false, true, HeadingLineWidth);
		TextRender.SetFontPreset(EFontPreset::DEFAULT_FONT);
		if(!Effects)
			m_Particles = {};
		const bool LayoutHeading = WorldHeading && HeadingAlpha > 0.0f && m_aHeading[0].m_Initialized;
		const float HeadingHeight = LayoutHeading ? m_aHeading[0].m_Size.y + world_lyrics::TITLE_GAP : 0.0f;
		for(size_t Age = 0; Age < aBounds.size(); ++Age)
		{
			const size_t Slot = State.SlotByAge(Age);
			const auto &Line = State.Lines()[Slot];
			auto &aRows = m_aaRows[Slot];
			const auto Visual = WorldLyricVisual(Line, Now);
			float Height = 0.0f;
			float Width = 0.0f;
			int Rows = 0;
			for(size_t Index = 0; Index < aRows.size(); ++Index)
			{
				auto &Row = aRows[Index];
				const auto Text = Line.m_Active && (!pPreview || Age == 0) ? std::string_view(Line.m_aRows[Index]) : std::string_view();
				PrepareRow(TextRender, Row, Text, Index == 0 ? world_lyrics::MAIN_SIZE : world_lyrics::TRANSLATION_SIZE, Index == 0, pPreview != nullptr);
				if(Row.m_Initialized)
				{
					Height += Row.m_Size.y;
					Width = std::max(Width, Row.m_Size.x);
					++Rows;
				}
			}
			if(Rows == 0)
				continue;
			if(Rows > 1 || Effects)
				Height += world_lyrics::ROW_GAP;
			aBodyHeights[Age] = Height;
			aAlphas[Age] = Visual.m_Alpha * Opacity;
			const float Extra = Age == 0 ? HeadingHeight : 0.0f;
			if(Extra > 0.0f)
				Width = std::max(Width, m_aHeading[0].m_Size.x + (m_aHeading[1].m_Initialized ? m_aHeading[1].m_Size.x + world_lyrics::TITLE_GAP : 0.0f));
			const vec2 Center = pPreview ? Visual.m_Position - Line.m_Anchor - vec2(Line.m_Stagger, 0.0f) : Visual.m_Position / Scale - vec2(0.0f, Extra * 0.5f);
			aBounds[Age] = {Center, vec2(Width, Height + Extra), Line.m_Serial};
		}
		// 人物与文字落在同一个未缩放的坐标系，设置卡片预览不受游戏内人物影响。
		const SWorldLyricPlayer Player = pPreview ? SWorldLyricPlayer{} : SWorldLyricPlayer{Pass.m_Player.m_Center / Scale, Pass.m_Player.m_Radius / Scale};
		m_Stack.Update(aBounds, Now, Player);
		if(PreviewHeading && m_aHeading[0].m_Initialized)
		{
			const vec2 Padding(world_lyrics::PREVIEW_TITLE_PADDING / PreviewScale, world_lyrics::PREVIEW_TITLE_PADDING / PreviewScale);
			m_HeadingPosition = vec2((pPreview->x - pPreview->Center().x) / PreviewScale + Padding.x, (pPreview->y - pPreview->Center().y) / PreviewScale + Padding.y);
			m_HasHeadingPosition = true;
		}
		else if(HeadingHeight > 0.0f && aBounds[0].m_Serial != 0)
		{
			const auto &Bounds = aBounds[0];
			m_HeadingPosition = Bounds.m_Center - vec2(0.0f, Bounds.m_Size.y * 0.5f);
			m_HasHeadingPosition = true;
		}

		if(!pPreview)
			Graphics.MapScreenToGameInterface(Camera.x, Camera.y, Zoom);
		float Left, Top, Right, Bottom;
		Graphics.GetScreen(&Left, &Top, &Right, &Bottom);
		if(Scale != 1.0f)
		{
			// 每句的地图锚点与视口同除一个比例。行宽、避让和逐字特效仍使用缓存的字形尺寸。
			Left /= Scale;
			Top /= Scale;
			Right /= Scale;
			Bottom /= Scale;
			Graphics.MapScreen(Left, Top, Right, Bottom);
		}
		const auto Palette = State.Palette(Now);
		const ColorRGBA Ambient = WorldLyricPaletteColor(Palette, 0.5f);
		const bool UsesGradient = Palette.m_Top != Palette.m_Bottom;
		for(size_t Age = aBounds.size(); Age-- > 0;)
		{
			const auto &Bounds = aBounds[Age];
			const float Alpha = aAlphas[Age];
			if(Bounds.m_Serial == 0 || Alpha <= 0.0f)
				continue;
			const vec2 HalfSize = Bounds.m_Size * 0.5f + vec2(world_lyrics::CULL_PADDING, world_lyrics::CULL_PADDING);
			if(Bounds.m_Center.x + HalfSize.x < Left || Bounds.m_Center.x - HalfSize.x > Right ||
				Bounds.m_Center.y + HalfSize.y < Top || Bounds.m_Center.y - HalfSize.y > Bottom)
				continue;
			const size_t Slot = State.SlotByAge(Age);
			const auto &Line = State.Lines()[Slot];
			const auto &aRows = m_aaRows[Slot];
			const float TextTop = Bounds.m_Center.y + Bounds.m_Size.y * 0.5f - aBodyHeights[Age];
			const float Center = Bounds.m_Center.x;

			float Y = TextTop;
			for(size_t Index = 0; Index < aRows.size(); ++Index)
			{
				const auto &Row = aRows[Index];
				if(!Row.m_Initialized)
					continue;
				const float X = Center - Row.m_Size.x * 0.5f;
				if(Index == 0 && (Style != EWorldLyricStyle::CLASSIC || UsesGradient))
				{
					SLyricPaint Paint{Line, Palette, Style, ETextPaintPass::GLOW};
					const STextGlyphFill Outline{LiftLyric, true};
					const STextGlyphFill Fill{LiftLyric, false};
					TextRender.RenderTextContainerFill(Row.m_Container, SampleLyric, &Paint, 2, 1, ui_token::color::NEUTRAL_WHITE.WithAlpha(Palette.m_Glow.a * Alpha), X, Y + world_lyrics::GLOW_OFFSET, &Outline);
					Paint.m_Pass = ETextPaintPass::SHADOW;
					TextRender.RenderTextContainerFill(Row.m_Container, SampleLyric, &Paint, 2, 1, world_lyrics::SHADOW.WithMultipliedAlpha(Alpha), X, Y, &Outline);
					Paint.m_Pass = ETextPaintPass::FILL;
					TextRender.RenderTextContainerFill(Row.m_Container, SampleLyric, &Paint, 2, 1, ui_token::color::NEUTRAL_WHITE.WithAlpha(Alpha), X, Y, &Fill);
					if(Style != EWorldLyricStyle::CLASSIC && Line.m_Timing.m_Characters > 0.0f && Line.m_Timing.m_Characters < Line.m_aCharacterCounts[0])
					{
						STextSweepParams Sweep;
						Sweep.m_CharacterProgress = Line.m_Timing.m_Characters;
						Sweep.m_HalfWidth = world_lyrics::SWEEP_WIDTH;
						Sweep.m_Slant = world_lyrics::SWEEP_SLANT;
						Sweep.m_Color = Ambient.WithAlpha(Alpha * WorldLyricSmooth(Line.m_Timing.m_Characters / world_lyrics::FEATHER_CHARACTERS) *
										  (Style == EWorldLyricStyle::KARAOKE ? world_lyrics::SWEEP_ALPHA : world_lyrics::REVEAL_SWEEP_ALPHA));
						TextRender.RenderTextContainerSweep(Row.m_Container, Sweep, X, Y);
					}
				}
				else
				{
					const ColorRGBA Text = (Index == 0 ? world_lyrics::TEXT : world_lyrics::TRANSLATION).WithMultipliedAlpha(Alpha);
					const float GlowAlpha = Index == 0 ? Alpha : Text.a * world_lyrics::TRANSLATION_GLOW;
					TextRender.RenderTextContainer(Row.m_Container, ui_token::color::NEUTRAL_WHITE.WithAlpha(0.0f), Palette.m_Glow.WithMultipliedAlpha(GlowAlpha), X, Y + world_lyrics::GLOW_OFFSET);
					TextRender.RenderTextContainer(Row.m_Container, Text, world_lyrics::SHADOW.WithMultipliedAlpha(Text.a), X, Y);
				}
				if(Effects && Index == 0)
				{
					DrawLyricRule(Graphics, vec2(Center, Y + Row.m_Size.y + world_lyrics::ROW_GAP * 0.5f), Row.m_Size.x * world_lyrics::RULE_WIDTH,
						Line.m_LineProgress, Ambient.WithAlpha(Alpha * world_lyrics::RULE_ALPHA));
					if(Age == 0 && Line.m_FadeAt < 0.0)
					{
						const float Character = Line.m_Timing.m_Characters;
						if(Line.m_Serial != m_EmissionLine || Character > m_EmissionCharacter)
						{
							vec2 Position;
							if(TextRender.GetTextContainerCharacterPosition(Row.m_Container, Character, Position))
								m_Particles.Emit(vec2(X, Y) + Position, Now);
						}
						m_EmissionLine = Line.m_Serial;
						m_EmissionCharacter = Character;
					}
				}
				Y += Row.m_Size.y + world_lyrics::ROW_GAP;
			}
		}
		if((PreviewHeading || HeadingHeight > 0.0f) && m_HasHeadingPosition)
		{
			const auto &Icon = m_aHeading[1];
			const auto &Title = m_aHeading[0];
			const float IconWidth = Icon.m_Initialized ? Icon.m_Size.x + world_lyrics::TITLE_GAP : 0.0f;
			const float X = PreviewHeading ? m_HeadingPosition.x : m_HeadingPosition.x - (Title.m_Size.x + IconWidth) * 0.5f;
			const auto Color = Ambient.WithAlpha(HeadingAlpha);
			const auto Shadow = world_lyrics::SHADOW.WithMultipliedAlpha(Color.a);
			if(Icon.m_Initialized)
				TextRender.RenderTextContainer(Icon.m_Container, Color, Shadow, X, m_HeadingPosition.y);
			TextRender.RenderTextContainer(Title.m_Container, Color, Shadow, X + IconWidth, m_HeadingPosition.y);
		}
		if(Effects)
			DrawLyricParticles(Graphics, m_Particles, Palette.m_Glow, Opacity, Now);
	}
	catch(const std::bad_alloc &)
	{
		// 当前帧可跳过。所有资源仍由行缓存或文字渲染器持有。
	}
	catch(const std::length_error &)
	{
	}
}
