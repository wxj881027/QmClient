#ifndef GAME_CLIENT_SKIN_TRANSITION_H
#define GAME_CLIENT_SKIN_TRANSITION_H

#include "render.h"

#include <chrono>
#include <memory>

// 同一个样本同时提供贴图和权重，避免绘制方跨时刻读取两次。
struct SSkinBlendSample
{
	const CTeeRenderInfo *m_pPrevious = nullptr;
	float m_Progress = 1.0f;
};

class CSkinBlend
{
	std::shared_ptr<CTeeRenderInfo> m_pPrevious;
	std::chrono::nanoseconds m_Start{};

public:
	bool HasPrevious() const { return m_pPrevious != nullptr; }
	const CTeeRenderInfo *Previous() const { return m_pPrevious.get(); }
	void Cancel() { m_pPrevious.reset(); }

	void Start(const CTeeRenderInfo &Info, std::chrono::nanoseconds Now, bool KeepPrevious = false)
	{
		if(!m_pPrevious)
			m_pPrevious = std::make_shared<CTeeRenderInfo>(Info);
		else if(!KeepPrevious)
		{
			// 拖动颜色滑块会连续更新预览，独占的旧副本可以原地复用。
			if(m_pPrevious.use_count() == 1)
				*m_pPrevious = Info;
			else
				m_pPrevious = std::make_shared<CTeeRenderInfo>(Info);
		}
		m_Start = Now;
	}

	SSkinBlendSample Sample(std::chrono::nanoseconds Now, int DurationMs) const
	{
		if(!m_pPrevious || DurationMs <= 0)
			return {};
		const float Elapsed = std::chrono::duration<float>(Now - m_Start).count();
		const float Progress = ResolveSkinChangeTransitionProgress(Elapsed, DurationMs);
		if(Progress >= 1.0f)
			return {};
		return {m_pPrevious.get(), Progress};
	}

	void Expire(std::chrono::nanoseconds Now, int MaxDurationMs)
	{
		// 滑块可延长进行中的动画，在最长可配置时间后释放旧贴图引用。
		if(m_pPrevious && Now - m_Start >= std::chrono::milliseconds(MaxDurationMs))
			Cancel();
	}
};

#endif
