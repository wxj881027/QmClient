#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_NAMEPLATE_DENSITY_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_NAMEPLATE_DENSITY_H

#include <algorithm>
#include <cmath>
#include <cstdint>

// 小字号无 hinting 字形保留少量额外采样；仅改变烘焙密度，不改变游标字号或世界坐标尺寸。
// 使用物理像素而非相机 zoom 判定，分辨率、DPI 和用户字号共同决定是否需要补偿。
inline float QmNameplateSmallTextSamplingScale(float FontSize, float PixelsPerUnit)
{
	if(!std::isfinite(FontSize) || FontSize <= 0.0f ||
		!std::isfinite(PixelsPerUnit) || PixelsPerUnit <= 0.0f)
		return 1.0f;
	const float Pixels = FontSize * PixelsPerUnit;
	return 1.0f + 0.25f * std::clamp((12.0f - Pixels) / 4.0f, 0.0f, 1.0f);
}

// 整块名牌共用一次密度决策和重建预算。
class CQmNameplateDensity
{
	float m_Ratio = 0.0f;
	float m_ReferencePixels = 0.0f;
	uint64_t m_Revision = 0;

public:
	float Ratio() const { return m_Ratio; }
	uint64_t Revision() const { return m_Revision; }
	void Reset() { *this = CQmNameplateDensity(); }
	bool Update(float RequestedRatio, float ReferencePixels, float Grid, bool Zooming, int Cost, int FrameBudget, int &Budget, float MinimumRatio = 0.0f, bool MultiView = false)
	{
		return UpdateWithDeferredCost(RequestedRatio, ReferencePixels, Grid, Zooming, [Cost] { return Cost; }, FrameBudget, Budget, MinimumRatio, MultiView);
	}

	bool UpdateWithDeferredCost(float RequestedRatio, float ReferencePixels, float Grid, bool Zooming, const auto &GetCost, int FrameBudget, int &Budget, float MinimumRatio = 0.0f, bool MultiView = false)
	{
		if(!std::isfinite(RequestedRatio) || RequestedRatio <= 0.0f ||
			!std::isfinite(ReferencePixels) || ReferencePixels <= 0.0f ||
			!std::isfinite(Grid) || Grid <= 0.0f || Grid > 1.0f)
			return false;
		const float Minimum = MinimumRatio == 0.0f ? RequestedRatio : MinimumRatio;
		if(!std::isfinite(Minimum) || Minimum <= 0.0f || Minimum > RequestedRatio)
			return false;
		// 多人同框会连续调整缩放目标，已有字形低于当前视野所需的物理密度时就允许重建。
		const bool BelowMinimum = m_Ratio * m_ReferencePixels < Minimum * ReferencePixels;
		if(Zooming && m_Ratio > 0.0f && (!MultiView || !BelowMinimum))
			return false;
		const float PhysicalDensity = RequestedRatio * ReferencePixels;
		if(!std::isfinite(PhysicalDensity) || PhysicalDensity <= 0.0f)
			return false;
		// 仅多烘焙一个相机档位；缩放使用滞回，窗口尺寸和 DPI 独立检测。
		const float Drift = m_Ratio > 0.0f ? std::log(PhysicalDensity / (m_Ratio * m_ReferencePixels)) + Grid : 0.0f;
		const bool ReferenceChanged = m_ReferencePixels > 0.0f && ReferencePixels != m_ReferencePixels && std::abs(std::log(ReferencePixels / m_ReferencePixels)) > 0.0001f;
		// 动画和滞回不能将旧低密度容器永久放大；原版当前视野密度是下限。
		if(m_Ratio > 0.0f && !BelowMinimum && !ReferenceChanged && std::abs(Drift) <= Grid * 0.65f)
			return false;
		// 物理密度固定在对数档位上，分辨率和非整数停点共用同一组栅格字号。
		const float Target = std::exp((std::round(std::log(PhysicalDensity) / Grid) + 1.0f) * Grid) / ReferencePixels;
		if(!std::isfinite(Target) || Target <= 0.0f)
			return false;
		// 只有需要换档时才遍历文字，预算不足重试时仍按当帧可见内容计费。
		const int Cost = GetCost();
		if(Cost < 0)
			return false;
		// 初次内容必须立即出现。超预算名牌在完整预算帧独占一次，避免永久饥饿。
		const int Charge = std::min(Cost, std::max(0, FrameBudget));
		if(m_Ratio > 0.0f && ((Cost > 0 && Charge == 0) || Budget < Charge))
			return false;
		Budget = std::max(0, Budget - Charge);
		m_Ratio = Target;
		m_ReferencePixels = ReferencePixels;
		++m_Revision;
		return true;
	}
};

#endif
