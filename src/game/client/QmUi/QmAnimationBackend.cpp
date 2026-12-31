// 请抬头享受阳光｜日子很好 我很我---------致咩子
/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "QmAnimationBackend.h"

#include <engine/shared/config.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <span>
#include <unordered_set>
#include <utility>

namespace qm_animation
{
	int NormalizeMotionLevel(const int MotionLevel)
	{
		return std::clamp(MotionLevel, 0, 2);
	}

	SUiAnimTransition ApplyMotionLevel(SUiAnimTransition Transition, const int MotionLevel)
	{
		switch(NormalizeMotionLevel(MotionLevel))
		{
		case 0:
			Transition.m_DurationSec = 0.0f;
			Transition.m_DelaySec = 0.0f;
			Transition.m_Driver = EUiAnimDriver::TWEEN;
			Transition.m_Easing = EEasing::LINEAR;
			break;
		case 1:
			Transition.m_DurationSec *= 0.45f;
			Transition.m_DelaySec *= 0.25f;
			Transition.m_Spring.m_Damping *= 1.35f;
			Transition.m_Spring.m_RestEpsilon *= 2.0f;
			Transition.m_Spring.m_RestVelocity *= 2.0f;
			break;
		case 2:
		default:
			break;
		}
		return Transition;
	}
} // namespace qm_animation

namespace
{
	// 按属性差异化的休眠阈值：空间属性像素级吸附（0.25px 且速度 <0.5px/s，
	// DDNet 玩家对亚像素抖动与渐近尾迹的开销都敏感）；感知属性用感知无阶跃
	// 的紧阈值（ALPHA 0.002、COLOR 0.001）。未列出属性沿用弹簧配置。
	// 注意：POS_*/WIDTH/HEIGHT 的像素级阈值只对像素量纲轨道成立；调用方用
	// 归一化量纲（如滑条 [0,1]）时弹簧配置会带更紧的显式阈值，故两者取更紧者，
	// 否则相邻档位（间距 << 阈值）的滑动会在轨道起步时就判定休眠、被截断成 snap。
	float RestEpsilonFor(EUiAnimProperty Property, const SUiSpringConfig &Spring)
	{
		switch(Property)
		{
		case EUiAnimProperty::POS_X:
		case EUiAnimProperty::POS_Y:
		case EUiAnimProperty::WIDTH:
		case EUiAnimProperty::HEIGHT:
			return std::min(0.25f, Spring.m_RestEpsilon);
		case EUiAnimProperty::ALPHA:
			return std::min(0.002f, Spring.m_RestEpsilon);
		case EUiAnimProperty::COLOR_R:
		case EUiAnimProperty::COLOR_G:
		case EUiAnimProperty::COLOR_B:
		case EUiAnimProperty::COLOR_A:
			return std::min(0.001f, Spring.m_RestEpsilon);
		default:
			return Spring.m_RestEpsilon;
		case EUiAnimProperty::COLOR_MIX:
			return std::min(0.001f, Spring.m_RestEpsilon);
		}
	}

	float RestVelocityFor(EUiAnimProperty Property, const SUiSpringConfig &Spring)
	{
		switch(Property)
		{
		case EUiAnimProperty::POS_X:
		case EUiAnimProperty::POS_Y:
		case EUiAnimProperty::WIDTH:
		case EUiAnimProperty::HEIGHT:
			return std::min(0.5f, Spring.m_RestVelocity);
		default:
			return Spring.m_RestVelocity;
		}
	}

	// 感知属性（ALPHA/COLOR）禁用欠阻尼：过冲超过 1.0 被 Clamp 截断会产生
	// 视觉曝光停滞；空间属性允许回弹体现液态张力。由 RequestAnimation 强制。
	bool IsPerceptualProperty(EUiAnimProperty Property)
	{
		return Property == EUiAnimProperty::ALPHA || Property == EUiAnimProperty::COLOR_R ||
		       Property == EUiAnimProperty::COLOR_G || Property == EUiAnimProperty::COLOR_B ||
		       Property == EUiAnimProperty::COLOR_A || Property == EUiAnimProperty::COLOR_MIX;
	}

}

static bool ColorChanged(const ColorRGBA &A, const ColorRGBA &B)
{
	constexpr float COLOR_EPSILON = 0.0001f;
	return std::abs(A.r - B.r) > COLOR_EPSILON ||
	       std::abs(A.g - B.g) > COLOR_EPSILON ||
	       std::abs(A.b - B.b) > COLOR_EPSILON ||
	       std::abs(A.a - B.a) > COLOR_EPSILON;
}

void CQmAnimationBackend::Reset()
{
	m_TimeSec = 0.0f;
	m_CompletedEvents.clear();
	m_GroupCompletedEvents.clear();
	m_NextTrackId = 1;
	m_NextGroupId = 1;
	m_Values.clear();
	m_ValueUseCounter = 0;
	m_ActiveTracks.clear();
	m_QueuedTracks.clear();
	m_CustomEasings.clear();
	m_LastTargets.clear();
	m_ResolveUseCounter = 0;
	m_ColorTargets.clear();
	m_ColorUseCounter = 0;
	m_TrackAwaitGroups.clear();
	m_AwaitGroups.clear();
}

static float SolveBezierY(float TargetX, const SUiBezier &Bezier)
{
	auto SampleX = [&](float t) {
		const float OneMinusT = 1.0f - t;
		return 3.0f * OneMinusT * OneMinusT * t * Bezier.m_X1 + 3.0f * OneMinusT * t * t * Bezier.m_X2 + t * t * t;
	};
	auto SampleXPrime = [&](float t) {
		const float OneMinusT = 1.0f - t;
		return 3.0f * OneMinusT * OneMinusT * Bezier.m_X1 + 6.0f * OneMinusT * t * (Bezier.m_X2 - Bezier.m_X1) + 3.0f * t * t * (1.0f - Bezier.m_X2);
	};

	float t = TargetX;
	for(int i = 0; i < 8; ++i)
	{
		const float CurrentX = SampleX(t);
		const float Err = CurrentX - TargetX;
		if(std::abs(Err) < 1e-5f)
			break;
		const float Slope = SampleXPrime(t);
		if(std::abs(Slope) < 1e-6f)
			break;
		t -= Err / Slope;
		t = std::clamp(t, 0.0f, 1.0f);
	}

	const float OneMinusT = 1.0f - t;
	return 3.0f * OneMinusT * OneMinusT * t * Bezier.m_Y1 + 3.0f * OneMinusT * t * t * Bezier.m_Y2 + t * t * t;
}

float CQmAnimationBackend::ApplyEasing(float t, const SUiAnimTransition &Transition) const
{
	const float Clamped = std::clamp(t, 0.0f, 1.0f);
	switch(Transition.m_Easing)
	{
	case EEasing::LINEAR:
		return Clamped;
	case EEasing::EASE_IN:
		return Clamped * Clamped;
	case EEasing::EASE_OUT:
		return Clamped * (2.0f - Clamped);
	case EEasing::EASE_IN_OUT:
		return Clamped < 0.5f ? 2.0f * Clamped * Clamped : -1.0f + (4.0f - 2.0f * Clamped) * Clamped;
	case EEasing::EASE_OUT_QUART:
	{
		const float OneMinusT = 1.0f - Clamped;
		return 1.0f - OneMinusT * OneMinusT * OneMinusT * OneMinusT;
	}
	case EEasing::EASE_OUT_BACK:
	{
		constexpr float C1 = 1.70158f;
		constexpr float C3 = C1 + 1.0f;
		const float Shifted = Clamped - 1.0f;
		return 1.0f + C3 * Shifted * Shifted * Shifted + C1 * Shifted * Shifted;
	}
	case EEasing::EASE_IN_OUT_CUBIC:
		return Clamped < 0.5f ? 4.0f * Clamped * Clamped * Clamped : 1.0f - std::pow(-2.0f * Clamped + 2.0f, 3.0f) / 2.0f;
	case EEasing::CUBIC_BEZIER:
		return SolveBezierY(Clamped, Transition.m_Bezier);
	case EEasing::CUSTOM:
	{
		const auto ItCustom = m_CustomEasings.find(Transition.m_CustomEasingId);
		if(ItCustom != m_CustomEasings.end() && ItCustom->second.m_pfnEasing != nullptr)
			return std::clamp(ItCustom->second.m_pfnEasing(Clamped, ItCustom->second.m_pUser), 0.0f, 1.0f);
		return Clamped;
	}
	}
	return Clamped;
}

float CQmAnimationBackend::ApplyTrackEasing(float t, const SActiveTrack &Track) const
{
	const float Clamped = std::clamp(t, 0.0f, 1.0f);
	if(Track.m_Transition.m_Easing == EEasing::CUSTOM)
	{
		if(Track.m_pfnCustomEasing != nullptr)
			return std::clamp(Track.m_pfnCustomEasing(Clamped, Track.m_pCustomEasingUser), 0.0f, 1.0f);
		return Clamped;
	}
	return ApplyEasing(Clamped, Track.m_Transition);
}

float CQmAnimationBackend::TrackProgress(const SActiveTrack &Track) const
{
	const float Duration = std::max(0.0f, Track.m_Transition.m_DurationSec);
	const float Delay = std::max(0.0f, Track.m_Transition.m_DelaySec);
	const float LocalElapsed = std::max(0.0f, Track.m_ElapsedSec - Delay);
	if(Duration <= 0.0f)
		return Track.m_ElapsedSec >= Delay ? 1.0f : 0.0f;
	return std::clamp(LocalElapsed / Duration, 0.0f, 1.0f);
}

bool CQmAnimationBackend::StartTrack(const STrackKey &Key, const SUiAnimRequest &Request, float StartValue, float StartVelocity)
{
	SActiveTrack Track;
	Track.m_Start = StartValue;
	Track.m_Target = Request.m_Target;
	Track.m_Current = StartValue;
	Track.m_ElapsedSec = 0.0f;
	Track.m_Velocity = StartVelocity;
	Track.m_RestTimerSec = 0.0f;
	Track.m_Transition = Request.m_Transition;
	Track.m_Clock = Track.m_Transition.m_Clock;
	Track.m_StepStartValue = StartValue;
	Track.m_DisplayValue = StartValue;
	if(Track.m_Transition.m_DurationSec < 0.0f)
		Track.m_Transition.m_DurationSec = 0.0f;
	if(Track.m_Transition.m_DelaySec < 0.0f)
		Track.m_Transition.m_DelaySec = 0.0f;
	Track.m_TrackId = Request.m_TrackId != 0 ? Request.m_TrackId : m_NextTrackId++;
	if(Track.m_Transition.m_Easing == EEasing::CUSTOM)
	{
		const auto ItCustom = m_CustomEasings.find(Track.m_Transition.m_CustomEasingId);
		if(ItCustom != m_CustomEasings.end())
		{
			Track.m_pfnCustomEasing = ItCustom->second.m_pfnEasing;
			Track.m_pCustomEasingUser = ItCustom->second.m_pUser;
		}
	}

	const bool IsSpring = Track.m_Transition.m_Driver == EUiAnimDriver::SPRING;
	// 首次解析目标时当前值就是目标，补间没有必要再挂一帧“从目标到目标”的空轨道。
	// 弹簧路径下面已有同一判定；补间若漏掉会污染 ActiveTrackCount，也会让只读观察
	// 误以为页面正在播放过渡。
	if(!IsSpring && Track.m_Transition.m_DelaySec <= 0.0f &&
		std::abs(Track.m_Current - Track.m_Target) <= 0.0001f)
	{
		StoreValue(Key, Track.m_Target);
		m_CompletedEvents.push_back({Key.m_NodeKey, Key.m_Property, Track.m_TrackId});
		CompleteAwaitedTrack(Track.m_TrackId);
		return false;
	}
	if(!IsSpring && Track.m_Transition.m_DurationSec <= 0.0f && Track.m_Transition.m_DelaySec <= 0.0f)
	{
		StoreValue(Key, Track.m_Target);
		m_CompletedEvents.push_back({Key.m_NodeKey, Key.m_Property, Track.m_TrackId});
		CompleteAwaitedTrack(Track.m_TrackId);
		return false;
	}

	if(IsSpring && std::abs(Track.m_Current - Track.m_Target) < RestEpsilonFor(Key.m_Property, Track.m_Transition.m_Spring) && std::abs(Track.m_Velocity) < RestVelocityFor(Key.m_Property, Track.m_Transition.m_Spring))
	{
		StoreValue(Key, Track.m_Target);
		m_CompletedEvents.push_back({Key.m_NodeKey, Key.m_Property, Track.m_TrackId});
		CompleteAwaitedTrack(Track.m_TrackId);
		return false;
	}

	m_ActiveTracks[Key] = Track;
	StoreValue(Key, StartValue);
	return true;
}

void CQmAnimationBackend::StartQueuedTracks(const STrackKey &Key, float StartValue)
{
	float CurrentStartValue = StartValue;
	while(true)
	{
		auto ItQueue = m_QueuedTracks.find(Key);
		if(ItQueue == m_QueuedTracks.end() || ItQueue->second.empty())
			return;

		SUiAnimRequest Next = ItQueue->second.front();
		ItQueue->second.pop_front();
		if(ItQueue->second.empty())
			m_QueuedTracks.erase(ItQueue);

		if(StartTrack(Key, Next, CurrentStartValue))
			return;

		CurrentStartValue = Next.m_Target;
	}
}

namespace
{
	// 固定时长缓动被打断后转弹簧接管：响应时间≈原时长、轻微欠阻尼，保留速度感。
	// 映射是启发式的（苹果把曲线动画打断后同样落到弹簧语义），集中在此便于统一调参。
	SUiSpringConfig InterruptSpringFromTween(const SUiAnimTransition &Transition)
	{
		constexpr float QM_PI = 3.14159265358979323846f;
		constexpr float TAKEOVER_DAMPING_RATIO = 0.85f;
		constexpr float MIN_RESPONSE_SEC = 0.05f;
		constexpr float MAX_RESPONSE_SEC = 0.75f;

		SUiSpringConfig Spring;
		Spring.m_Mass = 1.0f;
		const float Response = std::clamp(Transition.m_DurationSec, MIN_RESPONSE_SEC, MAX_RESPONSE_SEC);
		const float Omega = 2.0f * QM_PI / std::max(Response, 1e-4f);
		Spring.m_Stiffness = Omega * Omega;
		Spring.m_Damping = 2.0f * TAKEOVER_DAMPING_RATIO * Omega;
		Spring.m_RestEpsilon = 0.001f;
		Spring.m_RestVelocity = 0.05f;
		return Spring;
	}
} // namespace

bool CQmAnimationBackend::StartTrackInterrupt(const STrackKey &Key, const SUiAnimRequest &Request, const SActiveTrack &Active)
{
	// 先复制当前状态再移除旧轨道，避免立即完成的接管请求把旧轨道遗留在表中。
	// 打断以玩家当前看到的值为起点；LOGIC 轨道的 m_Current 可能领先一逻辑步。
	const float StartValue = Active.m_DisplayValue;
	const float StartVelocity = Active.m_Velocity;
	const uint32_t ActiveTrackId = Active.m_TrackId;

	// 同值替换应结束旧轨道；继承旧速度会让已经到位的目标再次偏移。
	if(Request.m_Transition.m_Interrupt == EUiAnimInterruptPolicy::REPLACE &&
		Request.m_Transition.m_DelaySec <= 0.0f && std::abs(StartValue - Request.m_Target) <= 0.0001f)
	{
		const uint32_t TrackId = Request.m_TrackId != 0 ? Request.m_TrackId : ActiveTrackId;
		StoreValue(Key, Request.m_Target);
		m_CompletedEvents.push_back({Key.m_NodeKey, Key.m_Property, TrackId});
		CompleteAwaitedTrack(TrackId);
		if(TrackId != ActiveTrackId)
			CancelAwaitedTrack(ActiveTrackId);
		m_ActiveTracks.erase(Key);
		StartQueuedTracks(Key, Request.m_Target);
		return false;
	}

	// 0 时长 tween = 显式瞬移（如 motion level 0 下 ApplyMotionLevel 产生的请求）：
	// 所有中断策略都直接到位，不转弹簧接管。
	const bool RequestIsTween = Request.m_Transition.m_Driver == EUiAnimDriver::TWEEN;
	if(RequestIsTween && Request.m_Transition.m_DurationSec <= 0.0f && Request.m_Transition.m_DelaySec <= 0.0f)
	{
		const uint32_t TrackId = Request.m_TrackId != 0 ? Request.m_TrackId : Active.m_TrackId;
		StoreValue(Key, Request.m_Target);
		m_CompletedEvents.push_back({Key.m_NodeKey, Key.m_Property, TrackId});
		CompleteAwaitedTrack(TrackId);
		if(TrackId != ActiveTrackId)
			CancelAwaitedTrack(ActiveTrackId);
		m_ActiveTracks.erase(Key);
		StartQueuedTracks(Key, Request.m_Target);
		return true;
	}

	// 保留接管请求的延迟。等待结束后，弹簧从打断时的值和速度接续。
	SUiAnimRequest Takeover = Request;
	Takeover.m_Transition.m_Driver = EUiAnimDriver::SPRING;
	Takeover.m_Transition.m_DurationSec = 0.0f;
	if(Request.m_Transition.m_Driver != EUiAnimDriver::SPRING)
		Takeover.m_Transition.m_Spring = InterruptSpringFromTween(Request.m_Transition);
	if(Takeover.m_TrackId != ActiveTrackId)
		CancelAwaitedTrack(ActiveTrackId);
	m_ActiveTracks.erase(Key);
	const bool Started = StartTrack(Key, Takeover, StartValue, StartVelocity);
	if(!Started)
		StartQueuedTracks(Key, Request.m_Target);
	return Started;
}

void CQmAnimationBackend::CompleteTrack(const STrackKey &Key, const SActiveTrack &Track)
{
	const float Target = Track.m_Target;
	const uint32_t TrackId = Track.m_TrackId;
	StoreValue(Key, Target);
	m_CompletedEvents.push_back({Key.m_NodeKey, Key.m_Property, TrackId});
	CompleteAwaitedTrack(TrackId);
	m_ActiveTracks.erase(Key);
	StartQueuedTracks(Key, Target);
}

void CQmAnimationBackend::CompleteAwaitedTrack(uint32_t TrackId)
{
	auto ItTrackGroup = m_TrackAwaitGroups.find(TrackId);
	if(ItTrackGroup != m_TrackAwaitGroups.end())
	{
		const std::vector<uint32_t> vGroupIds = std::move(ItTrackGroup->second);
		m_TrackAwaitGroups.erase(ItTrackGroup);
		for(const uint32_t GroupId : vGroupIds)
		{
			auto ItGroup = m_AwaitGroups.find(GroupId);
			if(ItGroup != m_AwaitGroups.end())
			{
				--ItGroup->second.m_Remaining;
				if(ItGroup->second.m_Remaining <= 0)
				{
					m_GroupCompletedEvents.push_back({GroupId});
					m_AwaitGroups.erase(ItGroup);
				}
			}
		}
	}
}

void CQmAnimationBackend::CancelAwaitedTrack(uint32_t TrackId)
{
	auto ItTrackGroup = m_TrackAwaitGroups.find(TrackId);
	if(ItTrackGroup == m_TrackAwaitGroups.end())
		return;
	// 接管已有列表，取消本身不再为成员快照申请内存。
	const std::vector<uint32_t> vGroupIds = std::move(ItTrackGroup->second);
	m_TrackAwaitGroups.erase(ItTrackGroup);
	for(const uint32_t GroupId : vGroupIds)
		CancelAwaitGroup(GroupId);
}

void CQmAnimationBackend::CancelAwaitGroup(uint32_t GroupId)
{
	if(m_AwaitGroups.erase(GroupId) == 0)
		return;

	for(auto ItTrackGroup = m_TrackAwaitGroups.begin(); ItTrackGroup != m_TrackAwaitGroups.end();)
	{
		std::vector<uint32_t> &vGroupIds = ItTrackGroup->second;
		vGroupIds.erase(std::remove(vGroupIds.begin(), vGroupIds.end(), GroupId), vGroupIds.end());
		if(vGroupIds.empty())
			ItTrackGroup = m_TrackAwaitGroups.erase(ItTrackGroup);
		else
			++ItTrackGroup;
	}
}

void CQmAnimationBackend::CancelQueuedTracksForKey(const STrackKey &Key)
{
	const auto ItQueued = m_QueuedTracks.find(Key);
	if(ItQueued == m_QueuedTracks.end())
		return;
	for(const SUiAnimRequest &Request : ItQueued->second)
		CancelAwaitedTrack(Request.m_TrackId);
	m_QueuedTracks.erase(ItQueued);
}

bool CQmAnimationBackend::IsTrackPending(uint32_t TrackId) const
{
	if(TrackId == 0)
		return false;
	for(const auto &Pair : m_ActiveTracks)
	{
		if(Pair.second.m_TrackId == TrackId)
			return true;
	}
	for(const auto &Pair : m_QueuedTracks)
	{
		for(const SUiAnimRequest &Request : Pair.second)
		{
			if(Request.m_TrackId == TrackId)
				return true;
		}
	}
	return false;
}

float CQmAnimationBackend::CurrentValueFor(const STrackKey &Key, float DefaultValue) const
{
	const auto ItActive = m_ActiveTracks.find(Key);
	if(ItActive != m_ActiveTracks.end())
		return ItActive->second.m_DisplayValue;

	const auto ItValue = m_Values.find(Key);
	if(ItValue != m_Values.end())
	{
		// 读也算一次使用：仍然可见的元素每帧都会被读到，因此不会在淘汰窗口内过期。
		ItValue->second.m_LastUseCounter = m_ValueUseCounter;
		return ItValue->second.m_Value;
	}

	return DefaultValue;
}

void CQmAnimationBackend::StoreValue(const STrackKey &Key, float Value)
{
	SValueEntry &Entry = m_Values[Key];
	Entry.m_Value = Value;
	Entry.m_LastUseCounter = m_ValueUseCounter;
}

void CQmAnimationBackend::PruneValueCache()
{
	// 只在超过软上限后、且每千帧一次：这张表是每帧都要查的热结构，逐帧全表扫描
	// 在"很多键都还新鲜、一个也删不掉"时会变成稳定的每帧开销，直接摊到帧时间上。
	if(m_Values.size() <= MAX_VALUES_SOFT || (m_ValueUseCounter % 1024) != 0)
		return;

	for(auto It = m_Values.begin(); It != m_Values.end();)
	{
		if(m_ValueUseCounter - It->second.m_LastUseCounter <= MAX_VALUE_IDLE_FRAMES)
		{
			++It;
			continue;
		}
		// 活跃与排队中的轨道持有当前值，淘汰会让弹簧/补间在下一帧从"无值"重启。
		if(m_ActiveTracks.find(It->first) != m_ActiveTracks.end() || m_QueuedTracks.find(It->first) != m_QueuedTracks.end())
		{
			++It;
			continue;
		}
		It = m_Values.erase(It);
	}
	// 超过硬上限时释放其余缓存值，避免 HasValue 把仍在播放或排队的轨道报成首见。
	if(m_Values.size() > MAX_VALUES_HARD)
	{
		std::erase_if(m_Values, [this](const auto &Pair) {
			return !m_ActiveTracks.contains(Pair.first) && !m_QueuedTracks.contains(Pair.first);
		});
	}
}

void CQmAnimationBackend::SetValue(uint64_t NodeKey, EUiAnimProperty Property, float Value)
{
	const STrackKey Key{NodeKey, Property};
	StoreValue(Key, Value);
	const auto ItActive = m_ActiveTracks.find(Key);
	if(ItActive != m_ActiveTracks.end())
	{
		CancelAwaitedTrack(ItActive->second.m_TrackId);
		m_ActiveTracks.erase(ItActive);
	}
	const auto ItQueued = m_QueuedTracks.find(Key);
	if(ItQueued != m_QueuedTracks.end())
	{
		CancelQueuedTracksForKey(Key);
	}
}

float CQmAnimationBackend::GetValue(uint64_t NodeKey, EUiAnimProperty Property, float DefaultValue) const
{
	const STrackKey Key{NodeKey, Property};
	return CurrentValueFor(Key, DefaultValue);
}

bool CQmAnimationBackend::HasValue(uint64_t NodeKey, EUiAnimProperty Property) const
{
	const auto ItValue = m_Values.find(STrackKey{NodeKey, Property});
	if(ItValue == m_Values.end())
		return false;
	ItValue->second.m_LastUseCounter = m_ValueUseCounter;
	return true;
}

bool CQmAnimationBackend::RequestAnimation(const SUiAnimRequest &Request)
{
	SUiAnimRequest EffectiveRequest = Request;
	if(Request.m_Transition.m_RespectMotionLevel)
		EffectiveRequest.m_Transition = qm_animation::ApplyMotionLevel(Request.m_Transition, g_Config.m_QmUiMotionLevel);

	// 感知属性双轨阻尼守卫：ALPHA/COLOR_* 强制临界阻尼（欠阻尼过冲被 Clamp
	// 截断会产生曝光停滞）；空间属性保留配置的回弹张力。显式构造的临界/过阻
	// 尼配置不受影响。
	if(EffectiveRequest.m_Transition.m_Driver == EUiAnimDriver::SPRING && IsPerceptualProperty(EffectiveRequest.m_Property))
	{
		SUiSpringConfig &Spring = EffectiveRequest.m_Transition.m_Spring;
		const float Mass = std::max(Spring.m_Mass, 1e-4f);
		const float CriticalDamping = 2.0f * std::sqrt(Spring.m_Stiffness * Mass);
		Spring.m_Damping = std::max(Spring.m_Damping, CriticalDamping);
	}

	const STrackKey Key{EffectiveRequest.m_NodeKey, EffectiveRequest.m_Property};
	// 轨道首见时当前值 = 目标（与 ResolveTargetValue 的「无值即同步」判断层一致）：
	// 否则首帧会把颜色/位置从 0 拉向目标，产生一次多余的进场闪变。需要从
	// 特定值起步的调用方先 SetValue 落值（如弹窗 ALPHA 预置 0）。
	const float BaseValue = CurrentValueFor(Key, EffectiveRequest.m_Target);
	auto ItActive = m_ActiveTracks.find(Key);
	if(ItActive == m_ActiveTracks.end())
	{
		StartTrack(Key, EffectiveRequest, BaseValue);
		return true;
	}

	SActiveTrack &Active = ItActive->second;
	switch(EffectiveRequest.m_Transition.m_Interrupt)
	{
	case EUiAnimInterruptPolicy::REPLACE:
	{
		CancelQueuedTracksForKey(Key);
		return StartTrackInterrupt(Key, EffectiveRequest, Active);
	}
	case EUiAnimInterruptPolicy::QUEUE:
	{
		m_QueuedTracks[Key].push_back(EffectiveRequest);
		return true;
	}
	case EUiAnimInterruptPolicy::KEEP_HIGHER_PRIORITY:
	{
		if(Active.m_Transition.m_Priority > EffectiveRequest.m_Transition.m_Priority)
			return false;
		CancelQueuedTracksForKey(Key);
		return StartTrackInterrupt(Key, EffectiveRequest, Active);
	}
	case EUiAnimInterruptPolicy::MERGE_TARGET:
	{
		if(Active.m_Transition.m_Priority > EffectiveRequest.m_Transition.m_Priority)
			return false;
		// MERGE_TARGET 语义：轨道延续，未显式给 TrackId 时沿用活动轨道 id，
		// 让等待组跟踪不被打断（与打断前行为一致）。
		if(EffectiveRequest.m_TrackId == 0)
			EffectiveRequest.m_TrackId = Active.m_TrackId;
		return StartTrackInterrupt(Key, EffectiveRequest, Active);
	}
	}

	return false;
}

void CQmAnimationBackend::AdvanceSpring(SActiveTrack &Track, float Dt, EUiAnimProperty Property) const
{
	const float Delay = std::max(0.0f, Track.m_Transition.m_DelaySec);
	if(Track.m_ElapsedSec < Delay)
		return;

	const SUiSpringConfig &Cfg = Track.m_Transition.m_Spring;
	// 积分本身是共用实现（QmAnimationBackend.h 的 QmSpringAdvance）：滚动越界回弹
	// 走同一条闭式解，两处手感不会各自漂移。此处只负责延迟与静止判定。
	QmSpringAdvance(Track.m_Current, Track.m_Velocity, Track.m_Target, Cfg, Dt);

	const bool AtRest = std::abs(Track.m_Current - Track.m_Target) < RestEpsilonFor(Property, Cfg) && std::abs(Track.m_Velocity) < RestVelocityFor(Property, Cfg);
	if(AtRest)
		Track.m_RestTimerSec += Dt;
	else
		Track.m_RestTimerSec = 0.0f;
}

void CQmAnimationBackend::Advance(float Dt)
{
	Advance(Dt, Dt);
}

void CQmAnimationBackend::Advance(float DtVisual, float DtLogic, float LogicFraction)
{
	if(!std::isfinite(DtVisual) || DtVisual < 0.0f)
		DtVisual = 0.0f;
	if(!std::isfinite(DtLogic) || DtLogic < 0.0f)
		DtLogic = 0.0f;
	LogicFraction = std::clamp(std::isfinite(LogicFraction) ? LogicFraction : 1.0f, 0.0f, 1.0f);
	if(DtVisual <= 0.0f && DtLogic <= 0.0f)
		return;
	m_TimeSec += DtVisual;
	// 值缓存的使用时钟按帧推进，与 m_TimeSec 解耦（只在淘汰判据里当"最近第几帧"用）。
	m_ValueUseCounter++;
	if(m_ActiveTracks.empty())
	{
		PruneValueCache();
		return;
	}

	constexpr float KSpringRestHoldSec = 0.033f;
	const auto DisplayValue = [](const SActiveTrack &Track, float Fraction) {
		if(Track.m_Clock != EUiAnimClock::LOGIC)
			return Track.m_Current;
		return Track.m_StepStartValue + (Track.m_Current - Track.m_StepStartValue) * std::clamp(Fraction, 0.0f, 1.0f);
	};
	const auto AdvanceTrack = [&](const STrackKey &Key, SActiveTrack &Track, float Elapsed, float &Remaining, float Fraction) {
		Remaining = 0.0f;
		// 关闭动效后结算已有轨道和队列；显式忽略全局等级的轨道保持时间推进。
		if(Track.m_Transition.m_RespectMotionLevel && qm_animation::NormalizeMotionLevel(g_Config.m_QmUiMotionLevel) == 0)
		{
			Remaining = Elapsed;
			return true;
		}
		if(Track.m_Clock == EUiAnimClock::LOGIC)
			Track.m_StepStartValue = Track.m_Current;
		Track.m_ElapsedSec += Elapsed;
		const float Delay = std::max(0.0f, Track.m_Transition.m_DelaySec);
		if(Track.m_Transition.m_Driver == EUiAnimDriver::SPRING)
		{
			// 跨过延迟边界时只积分真正开始运动后的时间，长帧也不丢弃经过时间。
			const float ActiveDt = std::min(Elapsed, std::max(0.0f, Track.m_ElapsedSec - Delay));
			if(ActiveDt > 0.0f)
				AdvanceSpring(Track, ActiveDt, Key.m_Property);
			Track.m_DisplayValue = DisplayValue(Track, Fraction);
			StoreValue(Key, Track.m_DisplayValue);
			return Track.m_RestTimerSec >= KSpringRestHoldSec;
		}

		const float Previous = Track.m_Current;
		const float RawProgress = TrackProgress(Track);
		const float Progress = ApplyTrackEasing(RawProgress, Track);
		Track.m_Current = Track.m_Start + (Track.m_Target - Track.m_Start) * Progress;
		// 有限差分速度用于被打断后的弹簧接续。
		Track.m_Velocity = (Track.m_Current - Previous) / Elapsed;
		Track.m_DisplayValue = DisplayValue(Track, Fraction);
		StoreValue(Key, Track.m_DisplayValue);
		if(RawProgress < 1.0f)
			return false;
		// 固定时长轨道可精确交接剩余时间；后续轨道仍保留自己的延迟。
		Remaining = std::max(0.0f, Track.m_ElapsedSec - Delay - Track.m_Transition.m_DurationSec);
		return true;
	};

	struct SCompletedTrack
	{
		STrackKey m_Key;
		float m_Remaining;
		EUiAnimClock m_Clock;
	};
	// 先推进全部轨道，再按原顺序结算。常见的小批次留在栈上，大批次按本轮轨道数一次扩容。
	std::array<SCompletedTrack, 16> aLocal;
	std::unique_ptr<SCompletedTrack[]> pBatch;
	std::span<SCompletedTrack> CompletedTracks = aLocal;
	size_t NumCompleted = 0;
	for(auto &[Key, Track] : m_ActiveTracks)
	{
		const bool Logic = Track.m_Clock == EUiAnimClock::LOGIC;
		const float Elapsed = Logic ? DtLogic : DtVisual;
		if(Elapsed <= 0.0f)
		{
			// 本帧没有推进对应时钟：LOGIC 轨道仍要把展示值插值到下一逻辑步，
			// 否则高刷屏上会连续多帧停在同一进度。
			if(Logic)
			{
				Track.m_DisplayValue = DisplayValue(Track, LogicFraction);
				StoreValue(Key, Track.m_DisplayValue);
			}
			continue;
		}
		float Remaining;
		if(!AdvanceTrack(Key, Track, Elapsed, Remaining, Logic ? LogicFraction : 1.0f))
			continue;
		if(NumCompleted == CompletedTracks.size())
		{
			const size_t Capacity = std::max(m_ActiveTracks.size(), NumCompleted * 2);
			auto pExpanded = std::make_unique<SCompletedTrack[]>(Capacity);
			std::copy(CompletedTracks.begin(), CompletedTracks.end(), pExpanded.get());
			pBatch = std::move(pExpanded);
			CompletedTracks = {pBatch.get(), Capacity};
		}
		CompletedTracks[NumCompleted++] = {Key, Remaining, Track.m_Clock};
	}

	for(const SCompletedTrack &Completed : CompletedTracks.first(NumCompleted))
	{
		float Remaining = Completed.m_Remaining;
		auto ItTrack = m_ActiveTracks.find(Completed.m_Key);
		while(ItTrack != m_ActiveTracks.end())
		{
			CompleteTrack(Completed.m_Key, ItTrack->second);
			if(Remaining <= 0.0f)
				break;
			ItTrack = m_ActiveTracks.find(Completed.m_Key);
			if(ItTrack == m_ActiveTracks.end())
				break;
			// 队列续接只在同一时钟内传递剩余时间；跨时钟类别的后续轨道
			// 从下一帧自己的步长开始，不能用另一条时钟的时间提前推进。
			const float Elapsed = ItTrack->second.m_Clock == Completed.m_Clock ? Remaining : 0.0f;
			if(Elapsed <= 0.0f)
				break;
			if(!AdvanceTrack(Completed.m_Key, ItTrack->second, Elapsed, Remaining, 1.0f))
				break;
		}
	}

	PruneValueCache();
}

bool CQmAnimationBackend::HasActiveAnimation(uint64_t NodeKey, EUiAnimProperty Property) const
{
	return m_ActiveTracks.contains({NodeKey, Property});
}

void CQmAnimationBackend::PruneResolveTargetCache(uint64_t CurrentUseCounter)
{
	if(m_LastTargets.empty())
		m_LastTargets.reserve(MAX_LAST_TARGETS_SOFT);

	if((CurrentUseCounter % 1024) != 0 || m_LastTargets.size() <= MAX_LAST_TARGETS_SOFT)
		return;

	for(auto It = m_LastTargets.begin(); It != m_LastTargets.end();)
	{
		if(CurrentUseCounter - It->second.m_LastUseCounter > MAX_LAST_TARGETS_HARD)
			It = m_LastTargets.erase(It);
		else
			++It;
	}
	if(m_LastTargets.size() > MAX_LAST_TARGETS_HARD)
		m_LastTargets.clear();
}

float CQmAnimationBackend::ResolveTargetValue(uint64_t NodeKey, EUiAnimProperty Property, float Target, const SUiAnimTransition &Transition)
{
	return ResolveTargetValue(NodeKey, Property, Target, Transition, 0.0001f);
}

float CQmAnimationBackend::ResolveTargetValue(uint64_t NodeKey, EUiAnimProperty Property, float Target, const SUiAnimTransition &Transition, float Epsilon)
{
	const float Threshold = std::max(Epsilon, 0.0001f);
	const STrackKey Key{NodeKey, Property};
	if(Transition.m_RespectMotionLevel && qm_animation::NormalizeMotionLevel(g_Config.m_QmUiMotionLevel) == 0)
	{
		// 目标未变也须结算旧轨道；沿正常完成出口通知等待组，并保留显式例外队列。
		auto ItActive = m_ActiveTracks.find(Key);
		while(ItActive != m_ActiveTracks.end() && ItActive->second.m_Transition.m_RespectMotionLevel)
		{
			CompleteTrack(Key, ItActive->second);
			ItActive = m_ActiveTracks.find(Key);
		}
	}
	float CurrentValue = GetValue(NodeKey, Property, Target);
	const uint64_t CurrentUseCounter = ++m_ResolveUseCounter;

	PruneResolveTargetCache(CurrentUseCounter);

	auto [ItLastTarget, Inserted] = m_LastTargets.try_emplace(Key, SResolveTargetState{Target, Transition.m_Driver, CurrentUseCounter});
	const bool HasLastTarget = !Inserted;
	const bool TargetChanged = !HasLastTarget || std::abs(Target - ItLastTarget->second.m_Target) > Threshold;
	const bool DriverChanged = !HasLastTarget || ItLastTarget->second.m_Driver != Transition.m_Driver;
	if(TargetChanged || DriverChanged || (std::abs(Target - CurrentValue) > Threshold && !HasActiveAnimation(NodeKey, Property)))
	{
		SUiAnimRequest Request;
		Request.m_NodeKey = NodeKey;
		Request.m_Property = Property;
		Request.m_Target = Target;
		Request.m_Transition = Transition;
		RequestAnimation(Request);
		ItLastTarget->second.m_Target = Target;
		ItLastTarget->second.m_Driver = Transition.m_Driver;
		// 请求可能当场结算；没有请求时仍是本次入口读取的展示值。
		CurrentValue = GetValue(NodeKey, Property, Target);
	}
	ItLastTarget->second.m_LastUseCounter = CurrentUseCounter;

	return CurrentValue;
}

void CQmAnimationBackend::PruneColorTargetCache(uint64_t CurrentUseCounter)
{
	if(m_ColorTargets.empty())
		m_ColorTargets.reserve(4096);

	if((CurrentUseCounter % 1024) != 0 || m_ColorTargets.size() <= 4096)
		return;

	for(auto It = m_ColorTargets.begin(); It != m_ColorTargets.end();)
	{
		if(CurrentUseCounter - It->second.m_LastUseCounter > 8192)
			It = m_ColorTargets.erase(It);
		else
			++It;
	}
	if(m_ColorTargets.size() > 4096 * 2)
		m_ColorTargets.clear();
}

ColorRGBA CQmAnimationBackend::ResolveColorFromValue(uint64_t NodeKey, const ColorRGBA &Current, const ColorRGBA &Target)
{
	const uint64_t CurrentUseCounter = ++m_ColorUseCounter;
	PruneColorTargetCache(CurrentUseCounter);

	auto [ItTarget, Inserted] = m_ColorTargets.try_emplace(NodeKey, SColorTargetState{Current, Target, CurrentUseCounter});
	if(Inserted || ColorChanged(ItTarget->second.m_Target, Target))
	{
		SetValue(NodeKey, EUiAnimProperty::COLOR_MIX, 0.0f);
		ItTarget->second.m_From = Current;
		ItTarget->second.m_Target = Target;
	}
	ItTarget->second.m_LastUseCounter = CurrentUseCounter;
	return ItTarget->second.m_From;
}

float CQmAnimationBackend::ResolveColorMixValue(uint64_t NodeKey, const ColorRGBA &Target, float DurationSec, EEasing Easing)
{
	SUiAnimTransition Transition;
	Transition.m_DurationSec = DurationSec;
	Transition.m_DelaySec = 0.0f;
	Transition.m_Priority = 1;
	Transition.m_Interrupt = EUiAnimInterruptPolicy::MERGE_TARGET;
	Transition.m_Easing = Easing;
	Transition.m_Driver = EUiAnimDriver::TWEEN;
	return ResolveTargetValue(NodeKey, EUiAnimProperty::COLOR_MIX, 1.0f, Transition);
}

int CQmAnimationBackend::ActiveTrackCount() const
{
	return static_cast<int>(m_ActiveTracks.size());
}

int CQmAnimationBackend::QueuedTrackCount() const
{
	int Count = 0;
	for(const auto &Pair : m_QueuedTracks)
		Count += static_cast<int>(Pair.second.size());
	return Count;
}

void CQmAnimationBackend::RegisterCustomEasing(uint32_t EasingId, FCustomEasing pfnEasing, void *pUser)
{
	if(EasingId == 0 || pfnEasing == nullptr)
		return;
	m_CustomEasings[EasingId] = SCustomEasing{pfnEasing, pUser};
}

void CQmAnimationBackend::UnregisterCustomEasing(uint32_t EasingId)
{
	m_CustomEasings.erase(EasingId);
}

bool CQmAnimationBackend::PollCompletedEvent(SUiAnimCompleteEvent &EventOut)
{
	if(m_CompletedEvents.empty())
		return false;
	EventOut = m_CompletedEvents.front();
	m_CompletedEvents.pop_front();
	return true;
}

uint32_t CQmAnimationBackend::AwaitTracks(const uint32_t *pTrackIds, int NumTrackIds)
{
	if(pTrackIds == nullptr || NumTrackIds <= 0)
		return 0;

	const uint32_t GroupId = m_NextGroupId++;
	int Registered = 0;
	std::unordered_set<uint32_t> vSeenTrackIds;
	vSeenTrackIds.reserve(static_cast<size_t>(NumTrackIds));
	for(int i = 0; i < NumTrackIds; ++i)
	{
		const uint32_t TrackId = pTrackIds[i];
		if(TrackId == 0)
			continue;
		if(!vSeenTrackIds.insert(TrackId).second)
			continue;
		if(!IsTrackPending(TrackId))
			continue;
		m_TrackAwaitGroups[TrackId].push_back(GroupId);
		++Registered;
	}
	if(Registered <= 0)
		return 0;

	m_AwaitGroups[GroupId] = SAwaitGroup{Registered};
	return GroupId;
}

bool CQmAnimationBackend::PollGroupCompletedEvent(SUiAnimGroupCompleteEvent &EventOut)
{
	if(m_GroupCompletedEvents.empty())
		return false;
	EventOut = m_GroupCompletedEvents.front();
	m_GroupCompletedEvents.pop_front();
	return true;
}

float CQmAnimationBackend::TimeSec() const
{
	return m_TimeSec;
}
