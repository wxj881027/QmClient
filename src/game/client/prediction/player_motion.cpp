#include "player_motion.h"

#include <base/time.h>

#include <algorithm>
#include <cmath>
#include <new>

void CPlayerMotion::EnablePoseHistory(bool All, const CClientIdSet *pReturning)
{
	if(!All && !pReturning)
	{
		m_pPoses.reset();
		m_Recording.clear();
		return;
	}

	// 同一模式下频繁接触不会反复分配。重新开始记录时旧的同拍样本已失效。
	const auto Next = All ? CClientIdSet::All() : *pReturning;
	if(!m_pPoses && !Next.empty())
		m_pPoses.reset(new(std::nothrow) CPoseHistory[MAX_CLIENTS]);
	else if(m_pPoses && Next != m_Recording)
		Next.Without(m_Recording).VisitSnapshot([&](int Id) { m_pPoses[Id].Reset(); });
	m_Recording = Next;
}

void CPlayerMotion::BeginAppearance(int Id)
{
	// 同一玩家可以重生或重新进入视野，玩家信息不一定会消失。
	m_AwaitingAppearance.insert(Id);
	m_Active.erase(Id);
	m_Filtered.erase(Id);
}

void CPlayerMotion::Reset(int Id, vec2 Pos)
{
	m_AwaitingAppearance.erase(Id);
	m_Active.erase(Id);
	m_Filtered.erase(Id);
	m_aTracks[Id].Reset(Pos);
	if(m_pPoses)
		m_pPoses[Id].Reset();
	m_aPrevious[Id] = Pos;
	m_aCorrections[Id] = {};
	m_aFiltered[Id] = {Pos, Pos, 0.0f};
}

CPlayerMotion::SCorrection CPlayerMotion::SCorrection::Sample(int64_t Now, int PredictionMs)
{
	const int Ms = std::clamp(PredictionMs, 0, 800);
	const float Pace = 4.0f - 1.5f * Ms / 800.0f;
	// 保留传统平滑模式已有的时间尺度，不把这个可选效果扩展到本人的输入。
	return {Now, static_cast<int64_t>(1000 * Ms * Pace), std::min(Ms, 200)};
}

void CPlayerMotion::Correct(int Id, const SCorrection &Time, vec2 Current, vec2 Previous, vec2 Predicted, vec2 Rendered, vec2 Snapshot)
{
	if(!m_Active.contains(Id) || Time.m_ErrorScale <= 0)
		return;
	const vec2 Error = (m_aPrevious[Id] - Current) / static_cast<float>(Time.m_ErrorScale);
	if(!in_range(length(Error), 0.05f, 5.0f))
		return;

	auto &aAxes = m_aCorrections[Id];
	const auto Duration = Time.m_Duration;
	const vec2 RenderDiff = Predicted - Rendered;
	const vec2 PredDiff = Predicted - Snapshot;
	float aMix[2]{1.0f, 1.0f};
	for(int Axis = 0; Axis < 2; ++Axis)
	{
		if(std::abs(Error[Axis]) > 0.05f)
		{
			aMix[Axis] = 0.0f;
			if(std::abs(RenderDiff[Axis]) > 0.01f && PredDiff[Axis] != 0.0f)
			{
				const float Amount = 1.0f - std::clamp(RenderDiff[Axis] / PredDiff[Axis], 0.0f, 1.0f);
				aMix[Axis] = 1.0f - std::pow(1.0f - Amount, 1.0f / 1.2f);
			}
		}
		const int64_t Elapsed = Time.m_Now - aAxes[Axis].m_Start;
		if(Elapsed >= 0 && Elapsed < Duration)
			aMix[Axis] = std::min(aMix[Axis], static_cast<float>(Elapsed / static_cast<double>(Duration)));
	}
	for(int Axis = 0; Axis < 2; ++Axis)
		if(std::abs(RenderDiff[Axis]) < 0.01f && std::abs(PredDiff[Axis]) < 0.01f && std::abs(Previous[Axis] - Current[Axis]) < 0.01f)
			aMix[Axis] = std::min(aMix[Axis], aMix[Axis ^ 1]);
	for(int Axis = 0; Axis < 2; ++Axis)
	{
		const int64_t Remaining = static_cast<int64_t>(std::min((1.0f - aMix[Axis]) * Duration, std::min(time_freq() * 0.700f, (1.0f - aMix[Axis ^ 1]) * Duration + time_freq() * 0.300f)));
		const int64_t Start = Time.m_Now - (Duration - Remaining);
		if(!in_range(Start + Duration, aAxes[Axis].m_Start, aAxes[Axis].m_Start + Duration))
			aAxes[Axis] = {Start, Duration};
	}
}

float CPlayerMotion::AxisProgress(int Id, int Axis, int64_t Now) const
{
	const auto &Window = m_aCorrections[Id][Axis];
	const int64_t Elapsed = Now - Window.m_Start;
	if(Elapsed < 0 || Elapsed >= Window.m_Duration)
		return 1.0f;
	return 1.0f - std::pow(1.0f - Elapsed / static_cast<float>(Window.m_Duration), 1.2f);
}

CPlayerMotion::SComparison CPlayerMotion::SComparison::Sample(int PrevGameTick, float ElapsedTicks, int PredictedTick,
	int TickSpeed, int PredictionMs, int ScalePercent, bool NegativeBuffer, bool StableDirection)
{
	// 以真实经过的拍数取当前插值右端点。服务器一次下发两拍时，不能用上一个玩家的取样位置推断进度。
	int Start = PredictedTick;
	const int64_t Span = static_cast<int64_t>(PredictedTick) - PrevGameTick;
	if(Span > 0 && ElapsedTicks >= 0.0f && ElapsedTicks < static_cast<double>(Span))
		Start = static_cast<int>(PrevGameTick + static_cast<int64_t>(ElapsedTicks) + 1);
	const float Duration = std::clamp(PredictionMs, 0, 8000) * (ScalePercent / 100.0f);
	// 零延迟时不存在需要跨拍消化的误差，即使启用负缓冲也应立即恢复。
	const float Recovery = Duration > 0.0f && TickSpeed > 0 ? (1000.0f / TickSpeed) / Duration : 3.0f;
	return {Start, PredictedTick, Recovery, NegativeBuffer ? -1.0f : 0.0f, StableDirection};
}

void CPlayerMotion::Compare(int Id, const SComparison &Time, vec2 Current, vec2 PriorPrediction)
{
	const auto &History = m_aTracks[Id];
	auto &State = m_aFiltered[Id];
	CPositionTrack::SMotion Motion;
	if(!m_Active.contains(Id) || !History.Motion(Time.m_Start, Time.m_End, Motion))
	{
		State = {PriorPrediction, Current, 0.0f};
		m_Filtered.erase(Id);
		return;
	}
	// 初次启用、断档和角色重新出现时，不能从零坐标或过期的滤波端点开始插值。
	if(static_cast<int64_t>(State.m_Tick) + 1 != Time.m_End)
	{
		State.m_Current = m_aPrevious[Id];
		State.m_Uncertainty = 0.0f;
	}
	State.m_Tick = Time.m_End;
	const vec2 Server = History.At(Time.m_Start).m_Pos;
	const vec2 PredVector = Current - Server;
	const float Distance = length(PredVector);
	const vec2 Direction = Distance == 0.0f ? vec2(0, 0) : PredVector * (1.0f / Distance);
	const float Alignment = Distance == 0.0f ? 1.0f : std::max(0.0f, dot(normalize(PriorPrediction - Server), Direction));
	const float Uncertainty = 1.0f - std::pow(Alignment, 4.0f);
	float Confidence = std::clamp(1.0f - State.m_Uncertainty - Uncertainty + Time.m_Recovery, Time.m_MinConfidence, 1.0f);
	State.m_Uncertainty = 1.0f - Confidence;
	Confidence = std::max(0.0f, Confidence);

	// 只给沿稳定移动方向的分量额外信任。垂直分量始终使用本拍的真实校正幅度。
	const vec2 Forward = normalize(Motion.m_Direction);
	const float Projected = std::max(0.0f, dot(Direction, Forward));
	const vec2 Parallel = Forward * Projected * Distance;
	const vec2 Perpendicular = PredVector - Parallel;
	float Trust = Confidence;
	if(Time.m_StableDirection && Confidence < 1.0f)
	{
		const float Scale = Distance / Motion.m_Distance;
		const float Sigma = Scale > 0.0f ? 1.5f / Scale : 1.5f;
		Trust = std::max(Trust, 1.0f - std::sqrt(Motion.m_Variance) / Sigma);
	}
	vec2 Offset = Parallel * Trust + Perpendicular * Confidence;
	if(length(Offset) > Motion.m_Distance)
		Offset = mix(normalize(Offset) * Motion.m_Distance, Offset, Confidence);

	const vec2 Filtered = Server + Offset;
	State.m_Previous = State.m_Current;
	State.m_Current = vec2(std::clamp(Filtered.x, Motion.m_Min.x, Motion.m_Max.x), std::clamp(Filtered.y, Motion.m_Min.y, Motion.m_Max.y));
	if(distance(Server, History.At(Time.m_Start - 1).m_Pos) > 600.0f || distance(State.m_Previous, State.m_Current) > 600.0f)
	{
		State.m_Previous = State.m_Current;
		State.m_Uncertainty = 0.0f;
	}
	m_Filtered.insert(Id);
}
