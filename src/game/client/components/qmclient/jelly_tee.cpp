// 请抬头享受阳光｜日子很好 我很我---------致咩子
/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "jelly_tee.h"

#include <base/math.h>

#include <engine/shared/config.h>
#include <engine/shared/protocol.h>

#include <game/client/gameclient.h>

#include <algorithm>
#include <cmath>

namespace
{
	// 旧效果在 60 Hz 下，急停或落地只推动弹簧一帧。保留这份冲量，
	// 分离持续的接触力和瞬时速度变化，不把参考帧长用作动画时钟。
	constexpr double IMPULSE_SECONDS = 1.0 / 60.0;

	struct SResponse
	{
		vec2 m_Deform{};
		float m_Stop = 0.0f;
		float m_Turn = 0.0f;

		// 同一快照内从起点到当前位置的累计响应，限幅只对整个速度变化做一次。
		static SResponse At(vec2 Start, vec2 Vel, bool WantOtherDir)
		{
			if(Start == Vel)
				return {};
			const vec2 Delta = Vel - Start;
			const bool Reversed = Start.x * Vel.x < 0.0f;
			SResponse Result;
			// 反打时一帧可能跨过速度为零的时刻。用整段内最小速度计算刹停，
			// 否则高帧率会多获得一次低帧率看不到的压缩。
			const float StartSlope = dot(Start, Delta);
			if(StartSlope < 0.0f)
			{
				const float EndSlope = dot(Vel, Delta);
				const vec2 Slowest = EndSlope > 0.0f ? Start + Delta * (StartSlope / (StartSlope - EndSlope)) : Vel;
				Result.m_Stop = std::clamp((length(Start) - length(Slowest)) / 4.8f, 0.0f, 1.3f);
			}
			Result.m_Turn = std::min(absolute(Delta.x) / 5.8f, Reversed ? 1.2f : 0.8f);
			const float Side = std::min(absolute(Delta.x) / 5.2f, Reversed ? 1.15f : 0.75f);
			Result.m_Deform.x = std::clamp(-Delta.x / 6.0f, -0.9f, 0.9f) + std::clamp(-Delta.x / 5.0f, -0.5f, 0.5f) * Side;
			Result.m_Deform.x += std::clamp(-Vel.x / 22.0f, -0.28f, 0.28f) * Result.m_Stop;
			if(Reversed && !WantOtherDir)
				Result.m_Deform.x += std::clamp(-Vel.x / 17.0f, -0.28f, 0.28f);
			Result.m_Deform.y = std::clamp(-Delta.y / 10.0f, -1.0f, 1.0f);
			return Result;
		}
	};

	float Landing(float Start, float Speed)
	{
		return std::clamp((Start - Speed) / 13.0f, 0.0f, 1.8f);
	}

	float LandingImpulse(float Start, float From, float Prev, float To, bool WasInAir)
	{
		// 一次着地可横跨很多插值帧。只补上新出现的下落速度损失，
		// 即使下一帧仍然使用同一对快照，也不会重复按压身体。
		if(WasInAir)
			return Landing(std::max(Prev, From), To);
		if(From <= To)
			return 0.0f;
		const float Previous = Landing(Start, From);
		if(Start == Prev)
			return std::max(0.0f, Landing(Prev, To) - Previous);
		if(Previous > 0.0f && From > Prev && Prev >= To)
			return std::max(0.0f, Landing(Start, Prev) - Previous) + Landing(Prev, To);
		// 一帧跨过整个落地快照时，用两端实际显示过的速度还原下落冲量。
		return Landing(From, To);
	}

	struct SImpulse
	{
		vec2 m_Deform{};
		float m_Compression = 0.0f;

		void Add(vec2 Start, vec2 From, vec2 To, bool WantOtherDir)
		{
			if(From == To)
				return;

			// 预测修正可能沿原插值段折返。此时从实际转折点起算新冲量。
			if((From.x - Start.x) * (To.x - From.x) < 0.0f)
				Start.x = From.x;
			if((From.y - Start.y) * (To.y - From.y) < 0.0f)
				Start.y = From.y;
			const SResponse Before = SResponse::At(Start, From, WantOtherDir);
			const SResponse After = SResponse::At(Start, To, WantOtherDir);
			const float Stop = std::max(0.0f, After.m_Stop - Before.m_Stop);
			m_Deform += After.m_Deform - Before.m_Deform;
			m_Compression += Stop * 0.55f + std::max(0.0f, After.m_Turn - Before.m_Turn) * 0.30f;
		}
	};

	void ClampDeform(SQmJellyDeform &Deform)
	{
		Deform.m_BodyScale.x = std::clamp(Deform.m_BodyScale.x, 0.94f, 1.22f);
		Deform.m_BodyScale.y = std::clamp(Deform.m_BodyScale.y, 0.74f, 1.22f);
		Deform.m_FeetScale.x = std::clamp(Deform.m_FeetScale.x, 0.95f, 1.15f);
		Deform.m_FeetScale.y = std::clamp(Deform.m_FeetScale.y, 0.70f, 1.10f);
	}
} // namespace

CQmJelly::CQmJelly(CGameClient *pClient) :
	m_pClient(pClient)
{
}

void CQmJelly::Reset()
{
	m_aPreviewStates = {};
}

bool CQmJelly::IsEnabledFor(int ClientId) const
{
	if(!g_Config.m_QmJellyTee || g_Config.m_QmJellyTeeStrength <= 0 || !m_pClient || ClientId < 0 || ClientId >= MAX_CLIENTS)
		return false;
	if(g_Config.m_QmJellyTeeOthers)
		return true;
	for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
		if(ClientId == m_pClient->m_aLocalIds[Dummy])
			return true;
	return false;
}

CQmJelly::SSpring CQmJelly::SSpring::Compute(double Spring, double Damping, double Seconds)
{
	// 时长设置的整个范围内两组弹簧都欠阻尼。用恒定目标的解析解，
	// 即使录制帧很长也无需截断时间或补跑大量小步。
	const double DecayRate = Damping * 0.5;
	const double Omega = std::sqrt(Spring - DecayRate * DecayRate);
	const double Decay = std::exp(-DecayRate * Seconds);
	const double Phase = Omega * Seconds;
	const double Cos = Decay * std::cos(Phase);
	const double Sin = Decay * std::sin(Phase) / Omega;
	return {1.0 - Cos - DecayRate * Sin, Sin, Spring * Sin, Cos - DecayRate * Sin, Spring * IMPULSE_SECONDS};
}

void CQmJelly::SSpring::Step(double &Position, double &Velocity, double Target, double Impulse) const
{
	const double Distance = Target - Position;
	Velocity += Impulse * m_Kick;
	Position += Distance * m_Displacement + Velocity * m_Drift;
	Velocity = Velocity * m_Retention + Distance * m_Acceleration;
}

void CQmJelly::PrepareStep(float DeltaTime)
{
	if(m_DurationSetting != g_Config.m_QmJellyTeeDuration)
	{
		m_DurationSetting = g_Config.m_QmJellyTeeDuration;
		m_Duration = std::pow(std::clamp(m_DurationSetting / 100.0, 0.2, 5.0), 1.65);
	}
	else if(m_StepSeconds == DeltaTime)
		return;

	m_StepSeconds = DeltaTime;
	const double DampingScale = std::max(m_Duration, 0.35);
	m_Stretch = SSpring::Compute(6.0 / m_Duration, 1.9 / DampingScale, DeltaTime);
	m_Squash = SSpring::Compute(4.2 / m_Duration, 1.7 / DampingScale, DeltaTime);
}

SQmJellyDeform CQmJelly::GetPreviewDeform(size_t Sample, bool Enabled, bool Clicked, vec2 LookDir, float DeltaTime)
{
	if(Sample >= m_aPreviewStates.size())
		return {};
	CState &State = m_aPreviewStates[Sample];
	if(!Enabled || g_Config.m_QmJellyTeeStrength <= 0)
	{
		State = {};
		return {};
	}
	if(Clicked)
		State.m_CompressionVelocity = 2.2 * g_Config.m_QmJellyTeeStrength / 100.0;
	return GetDeform(State, {}, {}, LookDir, false, false, DeltaTime);
}

SQmJellyDeform CQmJelly::GetDeform(CState &State, vec2 PrevVel, vec2 Vel, vec2 LookDir, bool InAir, bool WantOtherDir, float DeltaTime, vec2 ExtraDeformImpulse, float ExtraCompression)
{
	if(g_Config.m_QmJellyTeeStrength <= 0)
	{
		State = {};
		return {};
	}

	const bool Advance = DeltaTime > 0.0f && std::isfinite(DeltaTime);
	if(!Advance && State.m_Initialized)
		return Pose(State);

	SImpulse Impulse;
	if(Advance && State.m_Initialized)
	{
		const vec2 From = State.m_PrevInputVel;
		if(PrevVel == State.m_SegmentStart)
			Impulse.Add(PrevVel, From, Vel, WantOtherDir);
		else if(From != Vel)
		{
			// 跨过一个快照边界时，上一段末尾可能还没有采样。仅在新起点
			// 位于已显示的速度区间内时补齐它，避免跳帧时凭空绕经旧速度。
			if((PrevVel.x - From.x) * (Vel.x - PrevVel.x) >= 0.0f && (PrevVel.y - From.y) * (Vel.y - PrevVel.y) >= 0.0f)
			{
				Impulse.Add(State.m_SegmentStart, From, PrevVel, WantOtherDir);
				Impulse.Add(PrevVel, PrevVel, Vel, WantOtherDir);
			}
			else
				Impulse.Add(From, From, Vel, WantOtherDir);
		}
	}

	if(Advance && !InAir)
	{
		const float Impact = State.m_Initialized ?
					     LandingImpulse(State.m_SegmentStart.y, State.m_PrevInputVel.y, PrevVel.y, Vel.y, State.m_InAir) :
					     Landing(PrevVel.y, Vel.y);
		Impulse.m_Compression += Impact * 1.25f;
	}

	State.m_SegmentStart = PrevVel;
	State.m_PrevInputVel = Vel;
	State.m_LookX = LookDir.x;
	State.m_InAir = InAir;
	State.m_Initialized = true;
	if(!Advance)
		return Pose(State);

	// 未受力的静止角色和设置页预览不需要建立本帧的弹簧系数。
	if(Vel == vec2{} && State.m_Compression == 0.0 && State.m_CompressionVelocity == 0.0 &&
		State.m_Deform == vector2_base<double>{} && State.m_DeformVelocity == vector2_base<double>{} &&
		Impulse.m_Deform == vec2{} && Impulse.m_Compression == 0.0f && ExtraDeformImpulse == vec2{} && ExtraCompression == 0.0f)
		return {};

	const double Strength = g_Config.m_QmJellyTeeStrength / 100.0;
	const double Turn = WantOtherDir ? std::clamp(-Vel.x / 17.0f, -0.28f, 0.28f) : 0.0f;
	const double Compression = std::clamp(ExtraCompression, -0.8f, 2.2f) * Strength - std::clamp(-Vel.y / 24.0f, 0.0f, 0.25f);
	PrepareStep(DeltaTime);
	m_Stretch.Step(State.m_Deform.x, State.m_DeformVelocity.x, (ExtraDeformImpulse.x + Turn) * Strength, Impulse.m_Deform.x * Strength);
	m_Stretch.Step(State.m_Deform.y, State.m_DeformVelocity.y, ExtraDeformImpulse.y * Strength, Impulse.m_Deform.y * Strength);
	m_Squash.Step(State.m_Compression, State.m_CompressionVelocity, Compression, Impulse.m_Compression * Strength);
	return Pose(State);
}

SQmJellyDeform CQmJelly::Pose(const CState &State)
{
	SQmJellyDeform Deform;
	const vec2 Vel = State.m_PrevInputVel;
	const vec2 Stretch(static_cast<float>(State.m_Deform.x), static_cast<float>(State.m_Deform.y));
	const float Magnitude = length(Stretch);
	vec2 DeformDirection{};
	if(Magnitude > 0.0001f)
		DeformDirection = Stretch / Magnitude;
	else if(Magnitude > 0.0f)
		DeformDirection = length(Vel) > 0.0001f ? normalize(Vel) : normalize(vec2(State.m_LookX, -0.25f));
	const float DeformAmount = std::min(Magnitude, 1.10f);
	const float HorizontalStretch = absolute(DeformDirection.x) * DeformAmount;
	const float VerticalStretch = absolute(DeformDirection.y) * DeformAmount;
	const float LandingSquash = static_cast<float>(std::clamp(State.m_Compression, 0.0, 1.2));
	const float AirStretch = static_cast<float>(std::clamp(-State.m_Compression, 0.0, 0.5));

	Deform.m_BodyScale.x += HorizontalStretch * 0.14f + LandingSquash * 0.24f + VerticalStretch * 0.03f;
	Deform.m_BodyScale.y += VerticalStretch * 0.15f + AirStretch * 0.22f - HorizontalStretch * 0.05f - LandingSquash * 0.34f;

	Deform.m_FeetScale.x += LandingSquash * 0.15f + HorizontalStretch * 0.03f;
	Deform.m_FeetScale.y += AirStretch * 0.05f - LandingSquash * 0.24f - HorizontalStretch * 0.01f;

	const float MoveLean = std::clamp(Vel.x / 11.0f, -1.0f, 1.0f) * 0.055f * (State.m_InAir ? 0.70f : 1.0f);
	Deform.m_BodyAngle = std::clamp(-Stretch.x * 0.12f - static_cast<float>(State.m_DeformVelocity.x) * 0.008f + DeformDirection.x * VerticalStretch * 0.02f + MoveLean, -0.17f, 0.17f);
	Deform.m_FeetAngle = std::clamp(-Deform.m_BodyAngle * 0.30f + Stretch.x * 0.025f + MoveLean * 0.25f, -0.08f, 0.08f);
	ClampDeform(Deform);
	return Deform;
}
