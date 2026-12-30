#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_QM_GLINT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_QM_GLINT_H

#include <engine/gfx/material.h>
#include <engine/image.h>
#include <engine/shared/protocol.h>

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

class CConfig;
class IEngine;
class IJob;

namespace qm_glint
{
	enum ETarget
	{
		HAMMER,
		GUN,
		SHOTGUN,
		GRENADE,
		LASER,
		NINJA,
		SLASH,
		PARTICLES,
		EXTRAS,
		CURSOR,
		CROSSHAIR,
		HOOK,
		NUM_TARGETS,
	};

	struct SStyle
	{
		int &m_Enabled, &m_Mode;
		unsigned &m_Primary, &m_Secondary;
		int &m_Flow, &m_Speed, &m_Angle, &m_Shape, &m_Width, &m_Opacity, &m_Softness, &m_Bloom, &m_Intensity, &m_Quality;
		int &m_Blur, &m_Exposure, &m_Strength;
		int *m_pHollow = nullptr;
		int *m_pAdaptive = nullptr;
		int *m_pRadius = nullptr;

		bool Adaptive() const { return m_pAdaptive && *m_pAdaptive; }
		bool Blur() const { return m_Blur != 0; }
		bool Active() const { return m_Strength > 0 && (m_Enabled || Adaptive() || Blur()); }
	};

	enum EScope
	{
		SCOPE_MAIN,
		SCOPE_DUMMY,
		SCOPE_OTHERS,
		SCOPE_ALL,
		NUM_SCOPES,
	};

	inline bool ScopeAllows(EScope Scope, bool IsMain, bool IsDummy)
	{
		switch(Scope)
		{
		case SCOPE_MAIN: return IsMain && !IsDummy;
		case SCOPE_DUMMY: return IsDummy && !IsMain;
		case SCOPE_OTHERS: return !IsMain && !IsDummy;
		case SCOPE_ALL: return true;
		default: return false;
		}
	}

	// 正常地面移动速度：15.625 格/秒 × 32 单位/格 = 500 单位/秒。
	inline constexpr float REFERENCE_MOVE_SPEED = 15.625f * 32.0f;

	// 相同移动速度与曝光下，按原图与预览的显示长度比换算拖影位移。
	inline float ReferenceTrailDistance(float DisplayLength, float WorldLength, int ExposureMs)
	{
		if(DisplayLength <= 0.0f || WorldLength <= 0.0f || ExposureMs <= 0)
			return 0.0f;
		return DisplayLength * (REFERENCE_MOVE_SPEED * ExposureMs * 0.001f / WorldLength);
	}

	SStyle Style(CConfig &Config, ETarget Target);

	enum EPreset
	{
		CUSTOM,
		CLASSIC,
		SOFT,
		RAINBOW,
		MATERIAL,
	};
	EPreset CurrentPreset(SStyle Settings);
	void ApplyPreset(SStyle Settings, EPreset Preset);

	struct SSource
	{
		int m_Width = 0, m_Height = 0;
		std::vector<unsigned char> m_vAlpha;
		std::array<ColorRGBA, 6> m_aPalette{};
		int m_Colors = 0;
	};

	SSource Capture(const CImageInfo &Image, size_t X, size_t Y, size_t Width, size_t Height);
	void PrepareCoverage(SSource &Source, ETarget Target);

	struct SGeometry
	{
		int m_Shape, m_Width, m_Softness, m_Bloom, m_Intensity, m_Quality;
		bool operator==(const SGeometry &) const = default;
	};

	struct SMask
	{
		COwnedImage m_Pixels;
		vec2 m_Extent = vec2(1, 1);
	};

	SMask BuildMask(const SSource &Source, const SGeometry &Geometry, const IJob *pJob = nullptr);

	struct SMotion
	{
		vec2 m_Position{}, m_Velocity{};
		double m_Time = -1;
		vec2 Update(vec2 Position, double Time, int ExposureMs);
	};

	ColorRGBA ContrastColor(ColorRGBA Background, ColorRGBA Foreground);

	using material::SPose;

	struct STrail
	{
		vec2 m_Delta{};
		float m_Rotation = 0;
		STrail AtOffset(vec2 Offset) const;
	};

	struct STrackedPose
	{
		SMotion m_Motion;
		float m_Angle = 0;
		float m_AngularSpeed = 0;
		bool m_Flip = false;
		unsigned m_Frame = 0;
		STrail Update(const SPose &Pose, double Time, int ExposureMs, unsigned Frame);
	};

	struct SContrast
	{
		float m_Brightness = -1;
		float m_Level = 1;
		bool m_Dark = false;
		double m_Time = -1;
		ColorRGBA Update(ColorRGBA Background, ColorRGBA Foreground, double Time);
	};

	using material::CBatch;

	class CSystem
	{
		class CMaskJob;
		struct SLayer : material::CMaskCache<SGeometry>
		{
			bool Prepare(IGraphics &Graphics, const SSource &Source, SGeometry Geometry, SMask *pReady = nullptr);
		};

		// 同一配置组的变体可共用相同轮廓。任务只持有不可变源，纹理在主线程按组管理。
		struct SMasks
		{
			unsigned m_Users = 0;
			ETarget m_Target = HAMMER;
			std::shared_ptr<const SSource> m_pSource;
			std::shared_ptr<CMaskJob> m_pJob;
			SLayer m_Shell, m_Highlight, m_PreviewHighlight;

			void Cancel();
			void Clear(IGraphics *pGraphics);
			bool PrepareShell(IGraphics &Graphics, SGeometry Geometry, bool Required);
		};

		// 每个变体独立持有色板和采样结果，已借给批次的颜色不会被相邻变体覆盖。
		struct SSprite
		{
			int m_MaskIndex = -1;
			decltype(SSource::m_aPalette) m_aPalette{};
			int m_Colors = 0;
			material::CColorProgram m_Program;
			material::CColorProgram m_PreviewProgram;
		};

		struct SPointer
		{
			SMotion m_Motion;
			ColorRGBA m_Background{};
			std::array<uint64_t, 4> m_aPixelTickets{};
			SContrast m_Contrast;
		};

		// 六把武器、三帧刀光、十种粒子、四种额外精灵、菜单指针、六个准星、钩头和钩链。
		static constexpr int NUM_SPRITES = 6 + 3 + 10 + 4 + 1 + 6 + 2;
		static_assert(NUM_SPRITES <= 32);
		std::array<SSprite, NUM_SPRITES> m_aSprites;
		std::array<SMasks, NUM_SPRITES> m_aMasks;
		static constexpr unsigned MAX_WARMUP_JOBS = 2;
		uint32_t m_Requested = 0;
		uint32_t m_Building = 0;
		// 按协议支持的全部客户端编号隔离轨迹，切换描边范围时不能共用上一名角色的速度。
		std::array<std::array<STrackedPose, NUM_TARGETS>, MAX_CLIENTS> m_aTracks{};
		unsigned m_Frame = 0;
		int m_Owner = -1;
		std::array<SPointer, 2> m_aPointers;
		double m_NextSample = 0;
		SSprite &Sprite(ETarget Target, int Variant);
		int AcquireMasks(ETarget Target, SSource &&Source);
		void ReleaseMasks(IGraphics *pGraphics, int Index);
		static vec2 MaskExtent(const SSource &Source, const SGeometry &Geometry);
		bool Visible(IGraphics &Graphics, ETarget Target, int Variant, const SPose &Pose, const SStyle &Settings, vec2 Delta);

	public:
		CSystem() = default;
		CSystem(const CSystem &) = delete;
		CSystem &operator=(const CSystem &) = delete;

		void PumpMasks(IEngine *pEngine, IGraphics &Graphics);
		void Replace(IGraphics &Graphics, ETarget Target, int Variant, SSource Source);
		void Reset(IGraphics *pGraphics);
		void ResetMotion();
		void BeginFrame(int Owner);
		STrail Track(ETarget Target, const SPose &Pose, double Time, int Owner = 0);
		material::STrailPass PrepareTrail(IGraphics &Graphics, ETarget Target, int Variant, IGraphics::CTextureHandle Texture);
		material::SFillPass PrepareShell(IGraphics &Graphics, ETarget Target, int Variant, double Time, bool Preview = false);
		void Blur(IGraphics &Graphics, ETarget Target, int Variant, IGraphics::CTextureHandle Texture, const SPose &Pose, STrail Trail, ColorRGBA Tint);
		bool DrawMoving(IGraphics &Graphics, ETarget Target, int Variant, IGraphics::CTextureHandle Texture, const SPose &Pose, double Time, ColorRGBA Tint, int Owner = 0);
		bool DrawPreview(IGraphics &Graphics, ETarget Target, int Variant, IGraphics::CTextureHandle Texture, const SPose &Pose, double Time, ColorRGBA Tint, const STrail &Trail);
		// 只在外壳成功画出且选择镂空时请求调用方跳过原图。
		bool Draw(IGraphics &Graphics, ETarget Target, int Variant, const SPose &Pose, double Time, bool Preview = false);
		void Pointer(IGraphics &Graphics, ETarget Target, int Variant, IGraphics::CTextureHandle Texture, const SPose &Pose, double Time, bool Preview = false);
	};
}

#endif
