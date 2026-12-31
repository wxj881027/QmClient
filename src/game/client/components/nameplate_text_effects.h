#ifndef GAME_CLIENT_COMPONENTS_NAMEPLATE_TEXT_EFFECTS_H
#define GAME_CLIENT_COMPONENTS_NAMEPLATE_TEXT_EFFECTS_H

#include <engine/graphics.h>

#include <game/client/components/qmclient/qm_title_appearance.h>
#include <game/client/render.h>

#include <algorithm>

inline bool QmNameplateUsesPhysicalPixelAlignment(const float HiDpiScale, const bool IsMacos)
{
	return IsMacos && HiDpiScale > 1.0f;
}

inline bool QmNameplateUsesPhysicalPixelAlignment(const IGraphics &Graphics)
{
#if defined(CONF_PLATFORM_MACOS)
	return QmNameplateUsesPhysicalPixelAlignment(Graphics.ScreenHiDPIScale(), true);
#else
	(void)Graphics;
	return false;
#endif
}

// 名牌文字特效预算按逻辑层数计，批量提交和逐层回退共用同一档位。
// 辉光每一圈画 4 个方向，描边每一圈画 8 个方向，本体固定 1 次且永远保留。
inline constexpr int QM_NAMEPLATE_EFFECT_GLOW_DRAWS_PER_PASS = 4;
inline constexpr int QM_NAMEPLATE_EFFECT_BORDER_DRAWS_PER_PASS = 8;
inline constexpr int QM_NAMEPLATE_EFFECT_GLOW_MAX_PASSES = 6;
inline constexpr int QM_NAMEPLATE_EFFECT_BORDER_MAX_PASSES = 4;
// 同屏名牌数的抖动死区与每帧跟随步长：死区内不动，上升快（尽快保护帧率），下降慢（避免特效闪烁）。
inline constexpr int QM_NAMEPLATE_EFFECT_LOD_DEAD_ZONE_NAMEPLATES = 2;
inline constexpr int QM_NAMEPLATE_EFFECT_LOD_STEP_UP_NAMEPLATES = 8;
inline constexpr int QM_NAMEPLATE_EFFECT_LOD_STEP_DOWN_NAMEPLATES = 2;

// 两端颜色只将 RGB 烘焙到字形。玩家可见度由绘制时的 tint 控制，配置色的透明通道也不参与渐变。
struct SQmNameplateGradient
{
	bool m_Enabled = false;
	ColorRGBA m_Base{1.f, 1.f, 1.f, 1.f};
	unsigned m_Target = 0;

	static SQmNameplateGradient From(bool Enabled, ColorRGBA Base, unsigned Target)
	{
		return Enabled ? SQmNameplateGradient{true, Base.WithAlpha(1.f), Target & 0xffffffu} : SQmNameplateGradient{};
	}

	bool operator==(const SQmNameplateGradient &) const = default;
};

// 头衔顶点只烘焙逐字 RGB 和位移。透明度、徽标和底板形状影响提交与定位，
// 不影响 CQmTitleTextRun 生成的色段。底板开启时文字本来也不带括号。
inline SQmTitleAppearance QmNameplateTitleTextAppearance(SQmTitleAppearance Appearance)
{
	Appearance.m_Opacity = 100;
	Appearance.m_ShowLogo = false;
	Appearance.m_BackdropShape = EQmTitleBackdropShape::PILL;
	if(Appearance.m_BackdropEnabled)
		Appearance.m_TextBrackets = false;
	return Appearance;
}

// 同屏名牌共用两种设置色。仅缓存打包颜色的转换结果，动画和透明度仍按本次绘制取值。
class CQmNameplateEffectColor
{
	unsigned m_Packed = 0;
	ColorRGBA m_Color{0.f, 0.f, 0.f, 0.f};

public:
	ColorRGBA Resolve(unsigned Packed)
	{
		if(m_Packed != Packed)
		{
			m_Color = color_cast<ColorRGBA>(ColorHSLA(Packed, true));
			m_Packed = Packed;
		}
		return m_Color;
	}
};

inline float QmNameplateTextEffectPadding(int Effects, int BorderRange, int GlowRange)
{
	float Padding = 0.0f;
	if((Effects & QM_TEXT_EFFECT_BORDER) != 0)
		Padding = (float)std::clamp(BorderRange, 1, 4);
	if((Effects & QM_TEXT_EFFECT_GLOW) != 0)
		Padding = std::max(Padding, (float)std::clamp(GlowRange, 1, 12));
	return Padding;
}

// 满档特效绘制次数（不含本体），必须与 RenderTextContainerWithEffects 里的圈数上限一致。
inline int QmNameplateEffectFullDraws(int Effects, int BorderRange, int GlowRange)
{
	int Draws = 0;
	if((Effects & QM_TEXT_EFFECT_GLOW) != 0)
		Draws += QM_NAMEPLATE_EFFECT_GLOW_DRAWS_PER_PASS * std::clamp(GlowRange, 1, QM_NAMEPLATE_EFFECT_GLOW_MAX_PASSES);
	if((Effects & QM_TEXT_EFFECT_BORDER) != 0 && BorderRange > 1)
		Draws += QM_NAMEPLATE_EFFECT_BORDER_DRAWS_PER_PASS * std::clamp(BorderRange, 1, QM_NAMEPLATE_EFFECT_BORDER_MAX_PASSES);
	return Draws;
}

// 平滑同屏名牌数：屏幕边缘单个玩家进出造成的 1~2 个名牌抖动不该改变档位，
// 真实变化（缩放镜头）按每帧步长跟上。
inline int QmNameplateEffectLodSmoothCount(int PreviousCount, int CurrentCount, int DeadZone, int MaxStepUp, int MaxStepDown)
{
	const int Delta = CurrentCount - PreviousCount;
	if(Delta <= DeadZone && Delta >= -DeadZone)
		return PreviousCount;
	if(Delta > 0)
		return std::min(CurrentCount, PreviousCount + MaxStepUp);
	return std::max(CurrentCount, PreviousCount - MaxStepDown);
}

// 名牌数不超过满档阈值时，每行使用满档预算。超过后按平滑人数向下取整均摊。
// 预算不足一圈时，渲染器仍绘制文字本体。
inline int QmNameplateEffectLodIdealDraws(int SmoothedCount, int FullDraws, int FullQualityNameplates)
{
	if(FullDraws <= 0 || FullQualityNameplates <= 0)
		return FullDraws;
	if(SmoothedCount <= FullQualityNameplates)
		return FullDraws;
	return FullDraws * FullQualityNameplates / SmoothedCount;
}

// 上一次完整提交的人数属于当前客户端。新视口先在局部副本上计算，异常退出不发布半帧人数。
class CQmNameplateEffectLod
{
	int m_Smoothed = 0;
	int m_Visible = 0;

public:
	int Begin(bool Automatic, int FullDraws, int Threshold)
	{
		const int Previous = m_Visible;
		m_Visible = 0;
		if(!Automatic || FullDraws <= 0)
		{
			m_Smoothed = Previous;
			return QM_TEXT_EFFECT_DRAWS_UNLIMITED;
		}
		m_Smoothed = QmNameplateEffectLodSmoothCount(m_Smoothed, Previous,
			QM_NAMEPLATE_EFFECT_LOD_DEAD_ZONE_NAMEPLATES, QM_NAMEPLATE_EFFECT_LOD_STEP_UP_NAMEPLATES,
			QM_NAMEPLATE_EFFECT_LOD_STEP_DOWN_NAMEPLATES);
		return QmNameplateEffectLodIdealDraws(m_Smoothed, FullDraws, std::clamp(Threshold, 4, 64));
	}

	void RecordPlate() { ++m_Visible; }
};

// 档位换算成实际圈数：本体永远画；预算不足时先砍外层辉光（外层 alpha 最低、视觉贡献最小），
// 再砍外层描边，留下的都是最内圈。
struct SQmNameplateEffectPasses
{
	int m_BorderPasses = 0;
	int m_GlowPasses = 0;
};

inline SQmNameplateEffectPasses QmNameplateEffectResolvePasses(int MaxEffectDraws, int BorderPasses, int GlowPasses)
{
	SQmNameplateEffectPasses Result;
	if(MaxEffectDraws < 0)
	{
		Result.m_BorderPasses = BorderPasses;
		Result.m_GlowPasses = GlowPasses;
		return Result;
	}
	int Remaining = MaxEffectDraws;
	Result.m_BorderPasses = std::min(BorderPasses, Remaining / QM_NAMEPLATE_EFFECT_BORDER_DRAWS_PER_PASS);
	Remaining -= Result.m_BorderPasses * QM_NAMEPLATE_EFFECT_BORDER_DRAWS_PER_PASS;
	Result.m_GlowPasses = std::min(GlowPasses, Remaining / QM_NAMEPLATE_EFFECT_GLOW_DRAWS_PER_PASS);
	return Result;
}

#endif
