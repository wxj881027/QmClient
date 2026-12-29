#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_QM_GLINT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_QM_GLINT_H

#include <engine/graphics.h>

#include <array>
#include <vector>

class CConfig;
class CImageInfo;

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
		int m_Width = 0, m_Height = 0;
		vec2 m_Extent = vec2(1, 1);
		std::vector<unsigned char> m_vRgba;
	};

	SMask BuildMask(const SSource &Source, const SGeometry &Geometry);

	struct SMotion
	{
		vec2 m_Position{}, m_Velocity{};
		double m_Time = -1;
		vec2 Update(vec2 Position, double Time, int ExposureMs);
	};

	ColorRGBA ContrastColor(ColorRGBA Background, ColorRGBA Foreground);

	struct SPose
	{
		vec2 m_Center, m_Size;
		float m_Angle, m_Alpha;
		bool m_Flip = false;
	};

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

	class CBatch
	{
		IGraphics &m_Graphics;
		int m_Texture = -1;

	public:
		explicit CBatch(IGraphics &Graphics) : m_Graphics(Graphics) {}
		~CBatch();
		void Bind(IGraphics::CTextureHandle Texture);
	};

	class CSystem
	{
		struct SLayer
		{
			IGraphics::CTextureHandle m_Texture;
			SGeometry m_Geometry{};
			vec2 m_Extent{};
			void Clear(IGraphics &Graphics);
			bool Prepare(IGraphics &Graphics, const SSource &Source, SGeometry Geometry);
		};

		struct SSprite
		{
			SSource m_Source;
			SLayer m_Shell, m_Highlight, m_PreviewHighlight;
			double m_Time = -1;
			std::vector<ColorRGBA> m_vColors;
			int m_Divisions = 0;
		};

		struct SPointer
		{
			SMotion m_Motion;
			ColorRGBA m_Background{};
			SContrast m_Contrast;
		};

		// 六把武器、三帧刀光、十种粒子、四种额外精灵、菜单指针、六个准星、钩头和钩链。
		std::array<SSprite, 6 + 3 + 10 + 4 + 1 + 6 + 2> m_aSprites;
		static constexpr int MAX_TRACK_OWNERS = 64;
		std::array<std::array<STrackedPose, NUM_TARGETS>, MAX_TRACK_OWNERS> m_aTracks{};
		unsigned m_Frame = 0;
		int m_Owner = -1;
		std::array<SPointer, 2> m_aPointers;
		double m_NextSample = 0;
		SSprite &Sprite(ETarget Target, int Variant);
		STrackedPose &TrackState(ETarget Target, int Owner);

	public:
		void Replace(IGraphics &Graphics, ETarget Target, int Variant, SSource Source);
		void Reset(IGraphics *pGraphics);
		void ResetMotion();
		void BeginFrame(int Owner);
		STrail Track(ETarget Target, const SPose &Pose, double Time, int Owner = 0);
		void Blur(IGraphics &Graphics, ETarget Target, int Variant, IGraphics::CTextureHandle Texture, const SPose &Pose, STrail Trail, ColorRGBA Tint, CBatch *pBatch = nullptr);
		bool DrawMoving(IGraphics &Graphics, ETarget Target, int Variant, IGraphics::CTextureHandle Texture, const SPose &Pose, double Time, ColorRGBA Tint, int Owner = 0);
		bool DrawPreview(IGraphics &Graphics, ETarget Target, int Variant, IGraphics::CTextureHandle Texture, const SPose &Pose, double Time, ColorRGBA Tint, const STrail &Trail);
		// 只在外壳成功画出且选择镂空时请求调用方跳过原图。
		bool Draw(IGraphics &Graphics, ETarget Target, int Variant, const SPose &Pose, double Time, bool Preview = false, CBatch *pBatch = nullptr);
		void Pointer(IGraphics &Graphics, ETarget Target, int Variant, IGraphics::CTextureHandle Texture, const SPose &Pose, double Time, bool Preview = false);
	};
}

#endif
