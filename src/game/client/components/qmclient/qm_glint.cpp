#include "qm_glint.h"

#include <engine/engine.h>
#include <engine/image.h>
#include <engine/shared/config.h>
#include <engine/shared/jobs.h>

#include <game/client/QmUi/UiTokens.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <utility>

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
			for(auto &aTracks : m_aTracks)
				aTracks = {};
		}
	}

	STrail CSystem::Track(ETarget Target, const SPose &Pose, double Time, int Owner)
	{
		const SStyle Settings = Style(g_Config, Target);
		if(!Settings.Blur() || !Settings.Active())
			return {};
		if(Owner < 0 || Owner >= MAX_CLIENTS)
			return {};
		return m_aTracks[Owner][Target].Update(Pose, Time, Settings.m_Exposure, m_Frame);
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

	class CSystem::CMaskJob final : public IJob
	{
		const std::shared_ptr<const SSource> m_pSource;

		void Run() override { m_Result = BuildMask(*m_pSource, m_Geometry, this); }

	public:
		using IJob::FinishPreparation;
		const SGeometry m_Geometry;
		SMask m_Result;

		CMaskJob(std::shared_ptr<const SSource> pSource, SGeometry Geometry) :
			IJob(EPriority::BACKGROUND), m_pSource(std::move(pSource)), m_Geometry(Geometry)
		{
			Abortable(true);
		}
	};

	bool CSystem::SLayer::Prepare(IGraphics &Graphics, const SSource &Source, SGeometry Geometry, SMask *pReady)
	{
		return material::CMaskCache<SGeometry>::Prepare(Graphics, Geometry, [&]() -> material::SSurface {
			SMask Mask = pReady ? std::move(*pReady) : BuildMask(Source, Geometry);
			auto &Image = Mask.m_Pixels.Image();
			if(!Image.m_pData)
				return {};
			SGraphicsUploadRelease Release{};
			IGraphics::CTextureHandle Texture;
			if(!Graphics.TryLoadTextureRawMoveOwned(Image, IGraphics::TEXLOAD_MASK, "qm_glint", Release, Texture))
				Texture = Graphics.LoadTextureRaw(Image, IGraphics::TEXLOAD_MASK, "qm_glint");
			return {Texture, Mask.m_Extent};
		});
	}

	void CSystem::SMasks::Cancel()
	{
		if(m_pJob && !m_pJob->Finished())
			m_pJob->Abort();
		m_pJob.reset();
	}

	void CSystem::SMasks::Clear(IGraphics *pGraphics)
	{
		Cancel();
		// 设备重建后旧编号可能已经分配给新纹理，只丢弃记录。
		if(pGraphics)
		{
			m_Shell.Clear(*pGraphics);
			m_Highlight.Clear(*pGraphics);
			m_PreviewHighlight.Clear(*pGraphics);
		}
		*this = {};
	}

	bool CSystem::SMasks::PrepareShell(IGraphics &Graphics, SGeometry Geometry, bool Required)
	{
		if(!m_pSource)
			return false;
		if(m_pJob && m_pJob->m_Geometry != Geometry)
			Cancel();
		auto pJob = std::move(m_pJob);
		if(pJob && (Required ? pJob->FinishPreparation() : pJob->State() == IJob::STATE_DONE))
			return m_Shell.Prepare(Graphics, *m_pSource, Geometry, &pJob->m_Result);
		return Required && m_Shell.Prepare(Graphics, *m_pSource, Geometry);
	}

	CSystem::SSprite &CSystem::Sprite(ETarget Target, int Variant)
	{
		static constexpr int s_aStart[] = {0, 1, 2, 3, 4, 5, 6, 9, 19, 23, 24, 30, 32};
		static_assert(std::size(s_aStart) == NUM_TARGETS + 1 && s_aStart[NUM_TARGETS] == NUM_SPRITES);
		dbg_assert(Target >= HAMMER && Target < NUM_TARGETS && Variant >= 0 && Variant < s_aStart[Target + 1] - s_aStart[Target], "Invalid glint sprite");
		return m_aSprites[s_aStart[Target] + Variant];
	}

	int CSystem::AcquireMasks(ETarget Target, SSource &&Source)
	{
		// 只在更换素材时比较覆盖率，逐帧绘制通过固定下标直接定位。不同目标的形状设置独立。
		int Free = -1;
		for(int i = 0; i < NUM_SPRITES; ++i)
		{
			auto &Masks = m_aMasks[i];
			if(!Masks.m_Users)
			{
				if(Free < 0)
					Free = i;
				continue;
			}
			if(Masks.m_Target == Target && Masks.m_pSource->m_Width == Source.m_Width &&
				Masks.m_pSource->m_Height == Source.m_Height && Masks.m_pSource->m_vAlpha == Source.m_vAlpha)
			{
				++Masks.m_Users;
				return i;
			}
		}

		// 调用方已释放一个变体，即使每个变体的轮廓都不同也有空位。
		dbg_assert(Free >= 0, "No free glint mask slot");
		auto &Masks = m_aMasks[Free];
		Masks.m_pSource = std::make_shared<const SSource>(std::move(Source));
		Masks.m_Target = Target;
		Masks.m_Users = 1;
		const SStyle Settings = Style(g_Config, Target);
		if(Settings.m_Enabled && Settings.m_Strength)
			m_Requested |= uint32_t{1} << Free;
		return Free;
	}

	void CSystem::ReleaseMasks(IGraphics *pGraphics, int Index)
	{
		auto &Masks = m_aMasks[Index];
		if(Masks.m_Users > 1)
		{
			--Masks.m_Users;
			return;
		}

		const uint32_t Bit = uint32_t{1} << Index;
		m_Requested &= ~Bit;
		m_Building &= ~Bit;
		Masks.Clear(pGraphics);
	}

	void CSystem::Replace(IGraphics &Graphics, ETarget Target, int Variant, SSource Source)
	{
		auto &Entry = Sprite(Target, Variant);
		if(Entry.m_MaskIndex >= 0)
			ReleaseMasks(&Graphics, Entry.m_MaskIndex);
		Entry = {};
		for(auto &aTracks : m_aTracks)
			aTracks[Target] = {};
		if(Target == CURSOR || Target == CROSSHAIR)
			m_aPointers[Target - CURSOR] = {};

		PrepareCoverage(Source, Target);
		if(Source.m_Colors > 0 && !Source.m_vAlpha.empty())
		{
			Entry.m_Colors = std::min(Source.m_Colors, static_cast<int>(Entry.m_aPalette.size()));
			Entry.m_aPalette = Source.m_aPalette;
			Entry.m_MaskIndex = AcquireMasks(Target, std::move(Source));
		}
	}

	void CSystem::ResetMotion()
	{
		m_aPointers = {};
		for(auto &aTracks : m_aTracks)
			aTracks = {};
		m_NextSample = 0;
	}

	void CSystem::Reset(IGraphics *pGraphics)
	{
		// 每释放一个引用就清掉对应的变体。即便设备卸载中断，也不会留下指向已回收槽位的下标。
		for(auto &Entry : m_aSprites)
		{
			if(Entry.m_MaskIndex >= 0)
				ReleaseMasks(pGraphics, Entry.m_MaskIndex);
			Entry = {};
		}
		ResetMotion();
	}

	static SGeometry ShellGeometry(const SStyle &Settings)
	{
		// 没有光晕时强度不参与遮罩计算，调整它不应淘汰仍可用的轮廓。
		return {Settings.m_Shape, Settings.m_Width, Settings.m_Softness, Settings.m_Bloom,
			Settings.m_Bloom ? Settings.m_Intensity : 0, Settings.m_Quality};
	}

	void CSystem::PumpMasks(IEngine *pEngine, IGraphics &Graphics)
	{
		if(!(m_Requested | m_Building))
			return;

		// 按轮廓领取任务。后台不碰显卡和配置，每帧最多主动上传一张。
		bool Uploaded = false;
		for(uint32_t Active = m_Building; Active; Active &= Active - 1)
		{
			const int Index = std::countr_zero(Active);
			auto &Entry = m_aMasks[Index];
			const auto Settings = Style(g_Config, Entry.m_Target);
			const SGeometry Geometry = ShellGeometry(Settings);
			if(Entry.m_pJob)
			{
				if(!Settings.m_Enabled || !Settings.m_Strength || Entry.m_pJob->m_Geometry != Geometry)
					Entry.Cancel();
				else if(Uploaded || !Entry.m_pJob->Finished())
					continue;
				else
					Uploaded = Entry.PrepareShell(Graphics, Geometry, false);
			}
			m_Building &= ~(uint32_t{1} << Index);
		}

		while(m_Requested && std::popcount(m_Building) < static_cast<int>(MAX_WARMUP_JOBS))
		{
			const int Index = std::countr_zero(m_Requested);
			m_Requested &= m_Requested - 1;
			auto &Entry = m_aMasks[Index];
			const auto Settings = Style(g_Config, Entry.m_Target);
			if(!pEngine || !Settings.m_Enabled || !Settings.m_Strength || !Entry.m_pSource)
				continue;
			const SGeometry Geometry = ShellGeometry(Settings);
			if(Entry.m_Shell.Ready(Graphics, Geometry))
				continue;
			try
			{
				Entry.m_pJob = std::make_shared<CMaskJob>(Entry.m_pSource, Geometry);
				if(!pEngine->TryAddJob(Entry.m_pJob))
				{
					Entry.Cancel();
					continue;
				}
				m_Building |= uint32_t{1} << Index;
			}
			catch(...)
			{
				// 预热失败不影响首帧显示，实际需要时仍可同步构建。
				Entry.Cancel();
			}
		}
	}

	material::STrailPass CSystem::PrepareTrail(IGraphics &Graphics, ETarget Target, int Variant, IGraphics::CTextureHandle Texture)
	{
		const SStyle Settings = Style(g_Config, Target);
		if(!Settings.Blur() || !Settings.m_Strength)
			return {};

		material::STrailPass Pass;
		if(Settings.m_Enabled && Settings.m_pHollow && *Settings.m_pHollow)
		{
			// 镂空武器的拖影也只取外壳，否则运动时原贴图会重新出现。
			auto &Entry = Sprite(Target, Variant);
			if(Entry.m_MaskIndex < 0)
				return {};
			auto &Masks = m_aMasks[Entry.m_MaskIndex];
			if(!Masks.PrepareShell(Graphics, ShellGeometry(Settings), true))
				return {};
			Pass.m_Surface = Masks.m_Shell.Surface();
			Pass.m_Override = Settings.m_Mode == 3 ? Entry.m_aPalette[0] : color_cast<ColorRGBA>(ColorHSLA(Settings.m_Primary));
			Pass.m_Override->a = Settings.m_Opacity * 0.01f;
		}
		else
			Pass.m_Surface.m_Texture = Texture;
		if(!Pass.m_Surface.Valid(Graphics))
			return {};
		const bool Many = Target == PARTICLES || Target == EXTRAS || Target == HOOK;
		Pass.m_Steps = Many ? 2 + Settings.m_Quality : 5 + 4 * Settings.m_Quality;
		Pass.m_Strength = static_cast<float>(Settings.m_Strength);
		return Pass;
	}

	bool CSystem::Visible(IGraphics &Graphics, ETarget Target, int Variant, const SPose &Pose, const SStyle &Settings, vec2 Delta)
	{
		// 每次按当前投影判断，主视角和离屏视角不能复用裁剪结果。编辑器可能在提交时再次变换坐标。
		const CScreenRect View = Graphics.GetScreen();
		if(Graphics.HudCapture() || View.Width() <= 0 || View.Height() <= 0 || View.Inside(Pose.m_Center))
			return true;

		vec2 Size = Pose.m_Size;
		if(Settings.m_Enabled)
		{
			const int Index = Sprite(Target, Variant).m_MaskIndex;
			if(Index >= 0)
				Size = Size * MaskExtent(*m_aMasks[Index].m_pSource, ShellGeometry(Settings));
		}
		// 任意旋转均在两半边长之和内。保留整段位移，包括起点在屏外但尾迹仍可见的情况。
		const float Radius = (Size.x + Size.y) * 0.5f + 1.0f;
		const vec2 Previous = Pose.m_Center - Delta;
		return std::max(Pose.m_Center.x, Previous.x) + Radius >= View.m_TopLeft.x &&
		       std::max(Pose.m_Center.y, Previous.y) + Radius >= View.m_TopLeft.y &&
		       std::min(Pose.m_Center.x, Previous.x) - Radius <= View.m_BottomRight.x &&
		       std::min(Pose.m_Center.y, Previous.y) - Radius <= View.m_BottomRight.y;
	}

	void CSystem::Blur(IGraphics &Graphics, ETarget Target, int Variant, IGraphics::CTextureHandle Texture, const SPose &Pose, STrail Trail, ColorRGBA Tint)
	{
		if(Pose.m_Size.x <= 0 || Pose.m_Size.y <= 0 || Pose.m_Alpha <= 0 || (Trail.m_Delta == vec2(0, 0) && !Trail.m_Rotation))
			return;
		const auto Settings = Style(g_Config, Target);
		if(!Settings.Blur() || !Settings.m_Strength || !Visible(Graphics, Target, Variant, Pose, Settings, Trail.m_Delta))
			return;
		CBatch Batch(Graphics);
		PrepareTrail(Graphics, Target, Variant, Texture).Draw(Batch, Pose, Trail.m_Delta, Trail.m_Rotation, Tint);
	}

	bool CSystem::DrawMoving(IGraphics &Graphics, ETarget Target, int Variant, IGraphics::CTextureHandle Texture, const SPose &Pose, double Time, ColorRGBA Tint, int Owner)
	{
		const SStyle Settings = Style(g_Config, Target);
		if(!Settings.Blur())
			return Draw(Graphics, Target, Variant, Pose, Time, false);

		// 即使离开屏幕也要更新速度，返回时不能把几帧的位移连成一条拖影。
		const STrail Trail = Track(Target, Pose, Time, Owner);
		if(!Settings.m_Strength || Pose.m_Size.x <= 0 || Pose.m_Size.y <= 0 || Pose.m_Alpha <= 0 ||
			!Visible(Graphics, Target, Variant, Pose, Settings, Trail.m_Delta))
			return false;

		// 镂空武器的拖影和外壳使用同一张遮罩。相邻图层共用批次，保持先拖影再外壳。
		const bool Moving = Trail.m_Delta != vec2(0, 0) || Trail.m_Rotation != 0.0f;
		const auto BlurPass = Moving ? PrepareTrail(Graphics, Target, Variant, Texture) : material::STrailPass{};
		const auto Shell = PrepareShell(Graphics, Target, Variant, Time, false);
		CBatch Batch(Graphics);
		BlurPass.Draw(Batch, Pose, Trail.m_Delta, Trail.m_Rotation, Tint);
		return Shell.Draw(Batch, Pose) && Settings.m_pHollow && *Settings.m_pHollow;
	}

	bool CSystem::DrawPreview(IGraphics &Graphics, ETarget Target, int Variant, IGraphics::CTextureHandle Texture, const SPose &Pose, double Time, ColorRGBA Tint, const STrail &Trail)
	{
		if(Style(g_Config, Target).Blur())
			Blur(Graphics, Target, Variant, Texture, Pose, Trail, Tint);
		return Draw(Graphics, Target, Variant, Pose, Time, true);
	}

	material::SFillPass CSystem::PrepareShell(IGraphics &Graphics, ETarget Target, int Variant, double Time, bool Preview)
	{
		const SStyle Settings = Style(g_Config, Target);
		if(!Settings.m_Enabled || !Settings.m_Strength)
			return {};
		auto &Entry = Sprite(Target, Variant);
		if(Entry.m_MaskIndex < 0)
			return {};
		auto &Masks = m_aMasks[Entry.m_MaskIndex];
		if(!Masks.PrepareShell(Graphics, ShellGeometry(Settings), true))
			return {};
		const bool Particle = !Preview && (Target == PARTICLES || Target == EXTRAS || Target == HOOK);
		const unsigned N = !Settings.m_Flow && !Settings.m_Mode ? 1 : (Particle ? 2 + Settings.m_Quality : 8 + 4 * Settings.m_Quality);
		const auto &Surface = Masks.m_Shell.Surface();
		const material::SMapping Mapping{N, Surface.m_Extent, Settings.m_Angle * pi / 180, Settings.m_Flow == 2};
		const material::SBrush Brush{static_cast<material::EColorSource>(Settings.m_Mode), Settings.m_Primary, Settings.m_Secondary, Settings.m_Flow != 0};
		const float Offset = Settings.m_Flow ? static_cast<float>(std::fmod(Time * Settings.m_Speed * 0.01, 1.0)) : 0;
		const auto Palette = std::span(Entry.m_aPalette).first(static_cast<size_t>(Entry.m_Colors));
		auto &Program = Preview ? Entry.m_PreviewProgram : Entry.m_Program;
		const auto Colors = Program.Evaluate(Mapping, Brush, Palette, Offset);
		return {Surface, Colors, Settings.m_Opacity * Settings.m_Strength * 0.0001f};
	}

	bool CSystem::Draw(IGraphics &Graphics, ETarget Target, int Variant, const SPose &Pose, double Time, bool Preview)
	{
		if(Pose.m_Size.x <= 0 || Pose.m_Size.y <= 0 || Pose.m_Alpha <= 0)
			return false;
		const auto Settings = Style(g_Config, Target);
		if(!Settings.m_Enabled || !Settings.m_Strength || !Visible(Graphics, Target, Variant, Pose, Settings, vec2(0, 0)))
			return false;
		CBatch Batch(Graphics);
		return PrepareShell(Graphics, Target, Variant, Time, Preview).Draw(Batch, Pose) && Settings.m_pHollow && *Settings.m_pHollow;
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

		if(Settings.Adaptive() && Entry.m_MaskIndex >= 0)
		{
			auto &Masks = m_aMasks[Entry.m_MaskIndex];
			const int Radius = *Settings.m_pRadius;
			// 只消费该指针自己的结果。预览、重置和切换材质不会接管旧请求。
			auto &aTickets = State.m_aPixelTickets;
			if(!Preview)
			{
				// 低帧率下多个采样可能同时在途。消费已完成的最新一次，同时保留更晚的请求。
				for(size_t i = 0; i < aTickets.size() && aTickets[i]; ++i)
				{
					if(Graphics.ReadPixelSample(aTickets[i], State.m_Background))
					{
						std::fill(aTickets.begin() + i, aTickets.end(), 0);
						break;
					}
				}
			}
			// 交换缓冲时才读回颜色。固定在空间足够的一侧取样，避开指针和光晕，预览不参与取样。
			if(!Preview && (Time >= m_NextSample || Time < m_NextSample - 1) && Graphics.ScreenWidth() > 0 && Graphics.ScreenHeight() > 0)
			{
				const float Offset = 0.5f * length(Pose.m_Size * Scale) + std::max((float)Radius, Settings.m_Enabled ? Size * (Settings.m_Bloom * 0.01f + Settings.m_Width * 0.001f) : 0.0f) + 4;
				const float X = Pixels.x + (Pixels.x + Offset < Graphics.ScreenWidth() ? Offset : -Offset);
				const ivec2 P(std::clamp(round_to_int(X), 0, Graphics.ScreenWidth() - 1), std::clamp(round_to_int(Pixels.y), 0, Graphics.ScreenHeight() - 1));
				if(const uint64_t Ticket = Graphics.RequestPixelSample(P))
				{
					std::move_backward(aTickets.begin(), aTickets.end() - 1, aTickets.end());
					aTickets.front() = Ticket;
				}
				else
				{
					aTickets.fill(0);
					Graphics.ReadPixel(P, &State.m_Background);
				}
				m_NextSample = Time + 0.1;
			}
			const ColorRGBA Foreground = Entry.m_aPalette[0];
			ColorRGBA Color = Preview ? ContrastColor(ui_token::color::NEUTRAL_BLACK, Foreground) : State.m_Contrast.Update(State.m_Background, Foreground, Time);
			Color.a *= Settings.m_Strength * 0.01f;
			auto &Highlight = Preview ? Masks.m_PreviewHighlight : Masks.m_Highlight;
			const SGeometry Geometry{0, round_to_int(1600 / Size), 25, round_to_int(100 * Radius / Size), 150, Settings.m_Quality};
			if(Highlight.Prepare(Graphics, *Masks.m_pSource, Geometry))
			{
				CBatch Batch(Graphics);
				Batch.Draw(Highlight.Surface(), Pose, Color);
			}
		}
		Draw(Graphics, Target, Variant, Pose, Time, Preview);
	}
}
