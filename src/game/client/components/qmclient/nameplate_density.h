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

// 视口只在当前镜头有效。相同旧密度的名牌共享采样决策，重建开销和预算仍由各自决定。
class CQmNameplateSampling
{
	float m_RequestedRatio;
	float m_ReferencePixels;
	float m_Grid;
	bool m_Zooming;
	float m_MinimumRatio;
	bool m_MultiView;
	mutable float m_LastRatio = -1.0f;
	mutable float m_LastReference = 0.0f;
	mutable float m_LastTarget = 0.0f;

	float Resolve(float Ratio, float PreviousPixels) const
	{
		if(!std::isfinite(m_RequestedRatio) || m_RequestedRatio <= 0.0f ||
			!std::isfinite(m_ReferencePixels) || m_ReferencePixels <= 0.0f ||
			!std::isfinite(m_Grid) || m_Grid <= 0.0f || m_Grid > 1.0f)
			return 0.0f;
		const float Minimum = m_MinimumRatio == 0.0f ? m_RequestedRatio : m_MinimumRatio;
		if(!std::isfinite(Minimum) || Minimum <= 0.0f || Minimum > m_RequestedRatio)
			return 0.0f;
		// 多人同框会连续调整缩放目标，已有字形低于当前视野所需的物理密度时就允许重建。
		const bool BelowMinimum = Ratio * PreviousPixels < Minimum * m_ReferencePixels;
		if(m_Zooming && Ratio > 0.0f && (!m_MultiView || !BelowMinimum))
			return 0.0f;
		const float PhysicalDensity = m_RequestedRatio * m_ReferencePixels;
		if(!std::isfinite(PhysicalDensity) || PhysicalDensity <= 0.0f)
			return 0.0f;
		// 仅多烘焙一个相机档位；缩放使用滞回，窗口尺寸和 DPI 独立检测。
		const float Drift = Ratio > 0.0f ? std::log(PhysicalDensity / (Ratio * PreviousPixels)) + m_Grid : 0.0f;
		const bool ReferenceChanged = PreviousPixels > 0.0f && m_ReferencePixels != PreviousPixels && std::abs(std::log(m_ReferencePixels / PreviousPixels)) > 0.0001f;
		// 动画和滞回不能将旧低密度容器永久放大；原版当前视野密度是下限。
		if(Ratio > 0.0f && !BelowMinimum && !ReferenceChanged && std::abs(Drift) <= m_Grid * 0.65f)
			return 0.0f;
		// 物理密度固定在对数档位上，分辨率和非整数停点共用同一组栅格字号。
		const float Desired = std::exp((std::round(std::log(PhysicalDensity) / m_Grid) + 1.0f) * m_Grid) / m_ReferencePixels;
		if(!std::isfinite(Desired) || Desired <= 0.0f)
			return 0.0f;
		return Desired;
	}

public:
	CQmNameplateSampling(float RequestedRatio, float ReferencePixels, float Grid, bool Zooming, float MinimumRatio, bool MultiView) :
		m_RequestedRatio(RequestedRatio),
		m_ReferencePixels(ReferencePixels),
		m_Grid(Grid),
		m_Zooming(Zooming),
		m_MinimumRatio(MinimumRatio),
		m_MultiView(MultiView)
	{
	}

	float ReferencePixels() const { return m_ReferencePixels; }
	float Target(float Ratio, float PreviousPixels) const
	{
		if(m_LastRatio != Ratio || m_LastReference != PreviousPixels)
		{
			m_LastRatio = Ratio;
			m_LastReference = PreviousPixels;
			m_LastTarget = Resolve(Ratio, PreviousPixels);
		}
		return m_LastTarget;
	}
};

// 整块名牌共用一次密度决策和重建预算。
class CQmNameplateDensity
{
	float m_Ratio = 0.0f;
	float m_ReferencePixels = 0.0f;
	uint64_t m_Revision = 0;

public:
	float Ratio() const { return m_Ratio; }
	uint64_t Revision() const { return m_Revision; }
	// 代次只在单块名牌内有意义。跨名牌复用还要核对烘焙时的物理像素基准。
	bool SameSampling(const CQmNameplateDensity &Other) const
	{
		return m_Ratio == Other.m_Ratio && m_ReferencePixels == Other.m_ReferencePixels;
	}
	void Reset() { *this = CQmNameplateDensity(); }
	bool Update(float RequestedRatio, float ReferencePixels, float Grid, bool Zooming, int Cost, int FrameBudget, int &Budget, float MinimumRatio = 0.0f, bool MultiView = false)
	{
		return UpdateWithDeferredCost(RequestedRatio, ReferencePixels, Grid, Zooming, [Cost] { return Cost; }, FrameBudget, Budget, MinimumRatio, MultiView);
	}

	bool UpdateWithDeferredCost(float RequestedRatio, float ReferencePixels, float Grid, bool Zooming, const auto &GetCost, int FrameBudget, int &Budget, float MinimumRatio = 0.0f, bool MultiView = false)
	{
		return Apply({RequestedRatio, ReferencePixels, Grid, Zooming, MinimumRatio, MultiView}, GetCost, FrameBudget, Budget);
	}

	bool Apply(const CQmNameplateSampling &Sampling, const auto &GetCost, int FrameBudget, int &Budget)
	{
		const float Target = Sampling.Target(m_Ratio, m_ReferencePixels);
		if(Target == 0.0f)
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
		m_ReferencePixels = Sampling.ReferencePixels();
		++m_Revision;
		return true;
	}
};

#endif
