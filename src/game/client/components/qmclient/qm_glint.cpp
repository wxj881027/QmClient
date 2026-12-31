#include "qm_glint.h"

#include <engine/image.h>
#include <engine/shared/config.h>

#include <game/client/QmUi/UiTokens.h>

#include <algorithm>
#include <cmath>

namespace qm_glint
{
	SStyle Style(CConfig &Config, ETarget Target)
	{
#define QM_STYLE(Name) \
	Config.m_QmGlint##Name##Enabled, Config.m_QmGlint##Name##Mode, Config.m_QmGlint##Name##Primary, Config.m_QmGlint##Name##Secondary, \
		Config.m_QmGlint##Name##Flow, Config.m_QmGlint##Name##Speed, Config.m_QmGlint##Name##Angle, Config.m_QmGlint##Name##Shape, \
		Config.m_QmGlint##Name##Width, Config.m_QmGlint##Name##Opacity, Config.m_QmGlint##Name##Softness, Config.m_QmGlint##Name##Bloom, \
		Config.m_QmGlint##Name##Intensity, Config.m_QmGlint##Name##Quality, Config.m_QmGlint##Name##Blur, Config.m_QmGlint##Name##Exposure, Config.m_QmGlint##Name##Strength
		switch(Target)
		{
		case HOOK: return {QM_STYLE(Hook)};
		case GUN: return {QM_STYLE(Gun), &Config.m_QmGlintGunHollow};
		case SHOTGUN: return {QM_STYLE(Shotgun), &Config.m_QmGlintShotgunHollow};
		case GRENADE: return {QM_STYLE(Grenade), &Config.m_QmGlintGrenadeHollow};
		case LASER: return {QM_STYLE(Laser), &Config.m_QmGlintLaserHollow};
		case NINJA: return {QM_STYLE(Ninja), &Config.m_QmGlintNinjaHollow};
		case SLASH: return {QM_STYLE(Slash), &Config.m_QmGlintSlashHollow};
		case PARTICLES: return {QM_STYLE(Particles)};
		case EXTRAS: return {QM_STYLE(Extras)};
		case CURSOR: return {QM_STYLE(Cursor), nullptr, &Config.m_QmGlintCursorAdaptive, &Config.m_QmGlintCursorRadius};
		case CROSSHAIR: return {QM_STYLE(Crosshair), nullptr, &Config.m_QmGlintCrosshairAdaptive, &Config.m_QmGlintCrosshairRadius};
		default: return {QM_STYLE(Hammer), &Config.m_QmGlintHammerHollow};
		}
#undef QM_STYLE
	}

	// 预设只覆盖风格参数，保留开关、颜色、镂空模式、总强度和性能选择。
	struct SPreset
	{
		int m_Mode, m_Flow, m_Speed, m_Angle, m_Shape, m_Width, m_Opacity, m_Softness, m_Bloom, m_Intensity, m_Exposure;
		bool operator==(const SPreset &) const = default;
	};

	static constexpr SPreset s_aPresets[] = {
		{1, 1, 40, 30, 0, 25, 95, 35, 12, 85, 20},
		{0, 0, 40, 30, 0, 15, 80, 90, 24, 115, 28},
		{2, 2, 32, 0, 0, 32, 100, 45, 15, 100, 24},
		{3, 1, 25, 45, 2, 22, 95, 20, 10, 80, 16},
	};

	EPreset CurrentPreset(SStyle S)
	{
		const SPreset Current{S.m_Mode, S.m_Flow, S.m_Speed, S.m_Angle, S.m_Shape, S.m_Width, S.m_Opacity, S.m_Softness, S.m_Bloom, S.m_Intensity, S.m_Exposure};
		for(int i = CLASSIC; i <= MATERIAL; ++i)
			if(s_aPresets[i - CLASSIC] == Current)
				return (EPreset)i;
		return CUSTOM;
	}

	void ApplyPreset(SStyle S, EPreset Preset)
	{
		if(Preset < CLASSIC || Preset > MATERIAL)
			return;
		const auto &P = s_aPresets[Preset - CLASSIC];
		S.m_Mode = P.m_Mode;
		S.m_Flow = P.m_Flow;
		S.m_Speed = P.m_Speed;
		S.m_Angle = P.m_Angle;
		S.m_Shape = P.m_Shape;
		S.m_Width = P.m_Width;
		S.m_Opacity = P.m_Opacity;
		S.m_Softness = P.m_Softness;
		S.m_Bloom = P.m_Bloom;
		S.m_Intensity = P.m_Intensity;
		S.m_Exposure = P.m_Exposure;
	}

	vec2 SMotion::Update(vec2 Position, double Time, int ExposureMs)
	{
		const float Dt = (float)(Time - m_Time);
		const vec2 Delta = Position - m_Position;
		if(m_Time < 0 || Dt <= 0 || Dt > 0.10f || length(Delta) > 320 || !ExposureMs)
			m_Velocity = vec2(0, 0);
		else
		{
			// 在屏幕空间平滑速度，停下快速收尾，反向时不把上一段速度带过去。
			if(dot(Delta, m_Velocity) < 0)
				m_Velocity = vec2(0, 0);
			m_Velocity = mix(m_Velocity, Delta / Dt, 1 - std::exp(-Dt * 90));
		}
		m_Position = Position;
		m_Time = Time;
		const float Speed = length(m_Velocity);
		return Speed < 10 ? vec2(0, 0) : m_Velocity * std::min(ExposureMs * 0.001f, 96.0f / Speed);
	}

	STrail STrail::AtOffset(vec2 Offset) const
	{
		const vec2 Axis = direction(-m_Rotation);
		const vec2 Previous = Axis * Offset.x + vec2(-Axis.y, Axis.x) * Offset.y;
		return {m_Delta + Offset - Previous, m_Rotation};
	}

	STrail STrackedPose::Update(const SPose &Pose, double Time, int ExposureMs, unsigned Frame)
	{
		const float Dt = (float)(Time - m_Motion.m_Time);
		const float Turn = std::remainder(Pose.m_Angle - m_Angle, 2.0f * pi);
		// 切武器、收钩后再出钩、翻面或瞬移时不能连接两段轨迹。
		if(m_Motion.m_Time < 0 || m_Frame + 1 != Frame || Pose.m_Flip != m_Flip || Dt <= 0 || Dt > 0.10f ||
			ExposureMs <= 0 || length(Pose.m_Center - m_Motion.m_Position) > 320 || std::abs(Turn) > pi * 0.75f)
		{
			m_Motion = {};
			m_AngularSpeed = 0;
		}
		else
		{
			if(Turn * m_AngularSpeed < 0)
				m_AngularSpeed = 0;
			m_AngularSpeed = mix(m_AngularSpeed, Turn / Dt, 1 - std::exp(-Dt * 90));
		}
		m_Frame = Frame;
		m_Flip = Pose.m_Flip;
		m_Angle = Pose.m_Angle;
		return {m_Motion.Update(Pose.m_Center, Time, ExposureMs), std::clamp(m_AngularSpeed * ExposureMs * 0.001f, -1.3f, 1.3f)};
	}

	void CSystem::BeginFrame(int Owner)
	{
		++m_Frame;
		if(m_Owner != Owner)
		{
			m_Owner = Owner;
			m_aTracks = {};
		}
	}

	STrackedPose &CSystem::TrackState(ETarget Target, int Owner)
	{
		Owner = std::clamp(Owner, 0, MAX_TRACK_OWNERS - 1);
		return m_aTracks[Owner][Target];
	}

	STrail CSystem::Track(ETarget Target, const SPose &Pose, double Time, int Owner)
	{
		const SStyle Settings = Style(g_Config, Target);
		if(!Settings.Blur() || !Settings.Active())
			return {};
		return TrackState(Target, Owner).Update(Pose, Time, Settings.m_Exposure, m_Frame);
	}

	static float Luma(ColorRGBA C)
	{
		return C.r * 0.2126f + C.g * 0.7152f + C.b * 0.0722f;
	}

	ColorRGBA ContrastColor(ColorRGBA Background, ColorRGBA Foreground)
	{
		const float Brightness = Luma(Background);
		const float Contrast = std::abs(Brightness - Luma(Foreground));
		const float Level = Brightness > 0.52f ? 0.025f : 1.0f;
		return ColorRGBA(Level, Level, Level, 1.0f - 0.48f * Contrast);
	}

	ColorRGBA SContrast::Update(ColorRGBA Background, ColorRGBA Foreground, double Time)
	{
		const float Dt = (float)(Time - m_Time);
		const float Brightness = Luma(Background);
		if(m_Time < 0 || Dt < 0 || Dt > 0.5f)
		{
			m_Brightness = Brightness;
			m_Dark = Brightness > 0.52f;
			m_Level = m_Dark ? 0.025f : 1.0f;
		}
		else
		{
			// 亮暗切换留出滞回区，避免背景纹理、文字边缘引起黑白反复跳变。
			m_Brightness = mix(m_Brightness, Brightness, 1 - std::exp(-Dt * 6));
			if(m_Brightness > 0.68f)
				m_Dark = true;
			else if(m_Brightness < 0.36f)
				m_Dark = false;
			m_Level = mix(m_Level, m_Dark ? 0.025f : 1.0f, 1 - std::exp(-Dt * 18));
		}
		m_Time = Time;
		return ColorRGBA(m_Level, m_Level, m_Level, 1.0f - 0.48f * std::abs(m_Brightness - Luma(Foreground)));
	}

	void CSystem::SLayer::Clear(IGraphics &Graphics)
	{
		if(m_Texture.IsValid())
			Graphics.UnloadTexture(&m_Texture);
		m_Texture.Invalidate();
	}

	bool CSystem::SLayer::Prepare(IGraphics &Graphics, const SSource &Source, SGeometry Geometry)
	{
		if(m_Texture.IsValid() && m_Geometry == Geometry)
			return true;
		Clear(Graphics);
		SMask Mask = BuildMask(Source, Geometry);
		if(Mask.m_vRgba.empty())
			return false;
		CImageInfo Image;
		Image.m_Width = Mask.m_Width;
		Image.m_Height = Mask.m_Height;
		Image.m_Format = CImageInfo::FORMAT_RGBA;
		Image.m_pData = Mask.m_vRgba.data();
		m_Texture = Graphics.LoadTextureRaw(Image, 0, "qm_glint");
		if(m_Texture.IsNullTexture())
			m_Texture.Invalidate();
		m_Geometry = Geometry;
		m_Extent = Mask.m_Extent;
		return m_Texture.IsValid();
	}

	CSystem::SSprite &CSystem::Sprite(ETarget Target, int Variant)
	{
		static constexpr int s_aStart[] = {0, 1, 2, 3, 4, 5, 6, 9, 19, 23, 24, 30, 32};
		static_assert(std::size(s_aStart) == NUM_TARGETS + 1);
		dbg_assert(Target >= HAMMER && Target < NUM_TARGETS && Variant >= 0 && Variant < s_aStart[Target + 1] - s_aStart[Target], "Invalid glint sprite");
		return m_aSprites[s_aStart[Target] + Variant];
	}

	void CSystem::Replace(IGraphics &Graphics, ETarget Target, int Variant, SSource Source)
	{
		auto &Entry = Sprite(Target, Variant);
		Entry.m_Shell.Clear(Graphics);
		Entry.m_Highlight.Clear(Graphics);
		Entry.m_PreviewHighlight.Clear(Graphics);
		for(auto &vTracks : m_aTracks)
			vTracks[Target] = {};
		Entry = {};
		PrepareCoverage(Source, Target);
		Entry.m_Source = std::move(Source);
		if(Target == CURSOR || Target == CROSSHAIR)
			m_aPointers[Target - CURSOR] = {};
	}

	void CSystem::ResetMotion()
	{
		m_aPointers = {};
		m_aTracks = {};
		m_NextSample = 0;
	}

	void CSystem::Reset(IGraphics *pGraphics)
	{
		for(auto &Entry : m_aSprites)
		{
			// 设备重建时旧句柄已失效，不能再卸载相同编号的新纹理。
			if(pGraphics)
			{
				Entry.m_Shell.Clear(*pGraphics);
				Entry.m_Highlight.Clear(*pGraphics);
				Entry.m_PreviewHighlight.Clear(*pGraphics);
			}
			Entry = {};
		}
		ResetMotion();
	}

	CBatch::~CBatch()
	{
		if(m_Texture >= 0)
			m_Graphics.QuadsEnd();
	}

	void CBatch::Bind(IGraphics::CTextureHandle Texture)
	{
		if(m_Texture == Texture.Id())
			return;
		if(m_Texture >= 0)
			m_Graphics.QuadsEnd();
		m_Texture = Texture.Id();
		m_Graphics.TextureSet(Texture);
		m_Graphics.QuadsBegin();
	}

	static ColorRGBA Ramp(ColorRGBA A, ColorRGBA B, float T)
	{
		T = T * T * (3 - 2 * T);
		auto Channel = [T](float X, float Y) { return std::sqrt(mix(X * X, Y * Y, T)); };
		return ColorRGBA(Channel(A.r, B.r), Channel(A.g, B.g), Channel(A.b, B.b), 1);
	}

	static void TintGrid(std::vector<ColorRGBA> &vColors, const SSource &Source, const SStyle &Settings, int N, vec2 Extent, double Time)
	{
		const ColorRGBA A = color_cast<ColorRGBA>(ColorHSLA(Settings.m_Primary));
		const ColorRGBA B = color_cast<ColorRGBA>(ColorHSLA(Settings.m_Secondary));
		const float Angle = Settings.m_Angle * pi / 180;
		const vec2 Axis = direction(Angle);
		const float Offset = Settings.m_Flow ? (float)std::fmod(Time * Settings.m_Speed * 0.01, 1.0) : 0;
		const size_t Side = static_cast<size_t>(N) + 1;
		vColors.resize(Side * Side);
		for(int y = 0; y <= N; ++y)
			for(int x = 0; x <= N; ++x)
			{
				const vec2 P = (vec2((float)x / N, (float)y / N) - vec2(0.5f, 0.5f)) * Extent;
				float T = Settings.m_Flow == 2 ? (std::atan2(P.y, P.x) - Angle) / (2 * pi) : dot(Axis, P) + 0.25f;
				T -= Offset;
				T -= std::floor(T);
				ColorRGBA C = A;
				if(Settings.m_Mode == 1)
					C = Ramp(A, B, 1 - std::abs(2 * T - 1));
				else if(Settings.m_Mode == 2)
					C = color_cast<ColorRGBA>(ColorHSVA(T, 0.88f, 1.0f));
				else if(Settings.m_Mode == 3)
				{
					const float Index = T * Source.m_Colors;
					const int I = (int)Index % Source.m_Colors;
					C = Ramp(Source.m_aPalette[I], Source.m_aPalette[(I + 1) % Source.m_Colors], Index - std::floor(Index));
				}
				if(Settings.m_Flow)
				{
					const float Band = std::max(0.0f, 1 - std::abs(T - 0.5f) * 6);
					C = Ramp(C, ui_token::color::NEUTRAL_WHITE, Band * 0.72f);
					C.a = 0.78f + 0.22f * Band;
				}
				vColors[y * Side + x] = C;
			}
	}

	// 用同一批带顶点色的四边形画出渐变，动画只改顶点，不逐帧上传像素。
	static void DrawGrid(IGraphics &Graphics, const SPose &Pose, vec2 Extent, const ColorRGBA *pColors, int N)
	{
		const vec2 Size = Pose.m_Size * Extent;
		const vec2 Axis = direction(Pose.m_Angle);
		const vec2 X = Axis * Size.x;
		const vec2 Y = vec2(-Axis.y, Axis.x) * (Pose.m_Flip ? -Size.y : Size.y);
		const vec2 Origin = Pose.m_Center - (X + Y) * 0.5f;
		std::array<IGraphics::TQuadVertices, 16> aRow;
		auto Vertex = [&](int x, int y) -> GL_SVertex {
			const vec2 Uv((float)x / N, (float)y / N);
			const ColorRGBA C = pColors[y * (N + 1) + x].WithMultipliedAlpha(Pose.m_Alpha);
			return {Origin + X * Uv.x + Y * Uv.y, {Uv.x, Uv.y}, IGraphics::NormalizeColor(C)};
		};
		for(int y = 0; y < N; ++y)
		{
			for(int x = 0; x < N; ++x)
				aRow[x] = {Vertex(x, y), Vertex(x + 1, y), Vertex(x + 1, y + 1), Vertex(x, y + 1)};
			Graphics.QuadsDrawVertices({aRow.data(), (size_t)N});
		}
	}

	static SGeometry ShellGeometry(const SStyle &Settings)
	{
		return {Settings.m_Shape, Settings.m_Width, Settings.m_Softness, Settings.m_Bloom, Settings.m_Intensity, Settings.m_Quality};
	}

	void CSystem::Blur(IGraphics &Graphics, ETarget Target, int Variant, IGraphics::CTextureHandle Texture, const SPose &Pose, STrail Trail, ColorRGBA Tint, CBatch *pBatch)
	{
		const SStyle Settings = Style(g_Config, Target);
		if(!Settings.Blur() || !Settings.m_Strength || Pose.m_Size.x <= 0 || Pose.m_Size.y <= 0 || Pose.m_Alpha <= 0)
			return;
		const float Size = std::max(Pose.m_Size.x, Pose.m_Size.y);
		const float Travel = length(Trail.m_Delta);
		const float Limit = 1.5f * Size;
		if(Travel > Limit)
			Trail.m_Delta *= Limit / Travel;
		Trail.m_Rotation = std::clamp(Trail.m_Rotation, -1.3f, 1.3f);
		const float Amount = std::min(1.0f, (Travel / Size + std::abs(Trail.m_Rotation) * 0.5f) * 5.0f);
		if(Amount < 0.025f)
			return;

		vec2 Extent(1, 1);
		if(Settings.m_Enabled && Settings.m_pHollow && *Settings.m_pHollow)
		{
			// 镂空武器的拖影也只取外壳，否则运动时原贴图会重新出现。
			auto &Entry = Sprite(Target, Variant);
			if(!Entry.m_Shell.Prepare(Graphics, Entry.m_Source, ShellGeometry(Settings)))
				return;
			Texture = Entry.m_Shell.m_Texture;
			Extent = Entry.m_Shell.m_Extent;
			Tint = Settings.m_Mode == 3 ? Entry.m_Source.m_aPalette[0] : color_cast<ColorRGBA>(ColorHSLA(Settings.m_Primary));
			Tint.a = Settings.m_Opacity * 0.01f;
		}
		if(!Texture.IsValid() || Texture.IsNullTexture())
			return;
		CBatch Local(Graphics);
		(pBatch ? *pBatch : Local).Bind(Texture);
		const bool Many = Target == PARTICLES || Target == EXTRAS || Target == HOOK;
		const int Steps = Many ? 2 + Settings.m_Quality : 5 + 4 * Settings.m_Quality;
		const float Weight = Amount * Settings.m_Strength * 0.0145f / Steps;
		for(int i = Steps; i > 0; --i)
		{
			const float T = (float)i / (Steps + 1);
			const ColorRGBA C = Tint.WithMultipliedAlpha((1 - T) * Weight);
			const ColorRGBA aColors[] = {C, C, C, C};
			SPose Ghost = Pose;
			Ghost.m_Center -= Trail.m_Delta * T;
			Ghost.m_Angle -= Trail.m_Rotation * T;
			DrawGrid(Graphics, Ghost, Extent, aColors, 1);
		}
	}

	bool CSystem::DrawMoving(IGraphics &Graphics, ETarget Target, int Variant, IGraphics::CTextureHandle Texture, const SPose &Pose, double Time, ColorRGBA Tint, int Owner)
	{
		const SStyle Settings = Style(g_Config, Target);
		if(Settings.Blur())
		{
			const STrail Trail = Track(Target, Pose, Time, Owner);
			Blur(Graphics, Target, Variant, Texture, Pose, Trail, Tint);
		}
		return Draw(Graphics, Target, Variant, Pose, Time, false);
	}

	bool CSystem::DrawPreview(IGraphics &Graphics, ETarget Target, int Variant, IGraphics::CTextureHandle Texture, const SPose &Pose, double Time, ColorRGBA Tint, const STrail &Trail)
	{
		if(Style(g_Config, Target).Blur())
			Blur(Graphics, Target, Variant, Texture, Pose, Trail, Tint);
		return Draw(Graphics, Target, Variant, Pose, Time, true);
	}

	bool CSystem::Draw(IGraphics &Graphics, ETarget Target, int Variant, const SPose &Pose, double Time, bool Preview, CBatch *pBatch)
	{
		const SStyle Settings = Style(g_Config, Target);
		if(!Settings.m_Enabled || !Settings.m_Strength || Pose.m_Size.x <= 0 || Pose.m_Size.y <= 0 || Pose.m_Alpha <= 0)
			return false;
		auto &Entry = Sprite(Target, Variant);
		if(!Entry.m_Shell.Prepare(Graphics, Entry.m_Source, ShellGeometry(Settings)))
			return false;
		const bool Particle = !Preview && (Target == PARTICLES || Target == EXTRAS || Target == HOOK);
		const int N = !Settings.m_Flow && !Settings.m_Mode ? 1 : (Particle ? 2 + Settings.m_Quality : 8 + 4 * Settings.m_Quality);
		if(Entry.m_Time != Time || Entry.m_Divisions != N || !Particle)
		{
			TintGrid(Entry.m_vColors, Entry.m_Source, Settings, N, Entry.m_Shell.m_Extent, Time);
			Entry.m_Divisions = N;
			Entry.m_Time = Time;
		}
		CBatch Local(Graphics);
		(pBatch ? *pBatch : Local).Bind(Entry.m_Shell.m_Texture);
		SPose Shell = Pose;
		Shell.m_Alpha *= Settings.m_Opacity * Settings.m_Strength * 0.0001f;
		DrawGrid(Graphics, Shell, Entry.m_Shell.m_Extent, Entry.m_vColors.data(), N);
		return Settings.m_pHollow && *Settings.m_pHollow;
	}

	void CSystem::Pointer(IGraphics &Graphics, ETarget Target, int Variant, IGraphics::CTextureHandle Texture, const SPose &Pose, double Time, bool Preview)
	{
		const SStyle Settings = Style(g_Config, Target);
		if(!Settings.Active() || Pose.m_Size.x <= 0 || Pose.m_Size.y <= 0)
			return;
		auto &Entry = Sprite(Target, Variant);
		auto &State = m_aPointers[Target - CURSOR];
		const vec2 Scale = Graphics.ScreenPixelScale();
		const vec2 Pixels = (Pose.m_Center - Graphics.GetScreen().m_TopLeft) * Scale;
		const float Size = std::max(1.0f, Pose.m_Size.x * Scale.x);
		if(Settings.Blur())
		{
			const float PreviewLength = length(Pose.m_Size) * Scale.x;
			const float WorldLength = Target == CROSSHAIR ? 64.0f * 0.36f : length(vec2(24.0f, 24.0f));
			const vec2 Trail = Preview ? vec2(std::cos(Time * 3) * ReferenceTrailDistance(PreviewLength, WorldLength, Settings.m_Exposure), 0) :
						     State.m_Motion.Update(Pixels, Time, Settings.m_Exposure);
			if(length(Trail) > 0.5f)
				Blur(Graphics, Target, Variant, Texture, Pose, {Trail / Scale}, ui_token::color::NEUTRAL_WHITE);
		}
		else if(!Preview)
			State.m_Motion = {};

		if(Settings.Adaptive() && Entry.m_Source.m_Colors)
		{
			const int Radius = *Settings.m_pRadius;
			// 交换缓冲时才读回颜色。固定在空间足够的一侧取样，避开指针和光晕，预览不参与取样。
			if(!Preview && (Time >= m_NextSample || Time < m_NextSample - 1) && Graphics.ScreenWidth() > 0 && Graphics.ScreenHeight() > 0)
			{
				const float Offset = 0.5f * length(Pose.m_Size * Scale) + std::max((float)Radius, Settings.m_Enabled ? Size * (Settings.m_Bloom * 0.01f + Settings.m_Width * 0.001f) : 0.0f) + 4;
				const float X = Pixels.x + (Pixels.x + Offset < Graphics.ScreenWidth() ? Offset : -Offset);
				const ivec2 P(std::clamp(round_to_int(X), 0, Graphics.ScreenWidth() - 1), std::clamp(round_to_int(Pixels.y), 0, Graphics.ScreenHeight() - 1));
				Graphics.ReadPixel(P, &State.m_Background);
				m_NextSample = Time + 0.1;
			}
			const ColorRGBA Foreground = Entry.m_Source.m_aPalette[0];
			ColorRGBA Color = Preview ? ContrastColor(ui_token::color::NEUTRAL_BLACK, Foreground) : State.m_Contrast.Update(State.m_Background, Foreground, Time);
			Color.a *= Settings.m_Strength * 0.01f;
			auto &Highlight = Preview ? Entry.m_PreviewHighlight : Entry.m_Highlight;
			const SGeometry Geometry{0, round_to_int(1600 / Size), 25, round_to_int(100 * Radius / Size), 150, Settings.m_Quality};
			if(Highlight.Prepare(Graphics, Entry.m_Source, Geometry))
			{
				CBatch Batch(Graphics);
				Batch.Bind(Highlight.m_Texture);
				const ColorRGBA aColors[] = {Color, Color, Color, Color};
				DrawGrid(Graphics, Pose, Highlight.m_Extent, aColors, 1);
			}
		}
		Draw(Graphics, Target, Variant, Pose, Time, Preview);
	}
}
