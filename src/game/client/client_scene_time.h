#ifndef GAME_CLIENT_CLIENT_SCENE_TIME_H
#define GAME_CLIENT_CLIENT_SCENE_TIME_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <optional>

// 动画在发布画面时前进一次。网络快照、角色预测、主视图和小窗都不能再次推进它。
class CSceneAnimationTime
{
public:
	struct SPulses
	{
		bool m_Hz5 = false;
		bool m_Hz50 = false;
		bool m_Hz100 = false;

		// 同一帧只发射一轮，保留跨过周期边界的余量，避免帧率不能整除时节拍不断后移。
		static SPulses Between(double PreviousNs, double NowNs)
		{
			const double Before = std::floor(PreviousNs / 10000000.0);
			const double Now = std::floor(NowNs / 10000000.0);
			if(Now <= Before)
				return {};
			return {std::floor(Now / 20) != std::floor(Before / 20), std::floor(Now / 2) != std::floor(Before / 2), true};
		}
	};

	// 同类物品共享角度。第一次实际出现时从零开始，之后即使暂时不可见也跟随场景时间。
	class CPhase
	{
		double m_Start = -1.0;
		double m_Last = -1.0;
		float m_Angle = 0;
		const double m_RadiansPerSecond;

	public:
		explicit CPhase(double RadiansPerSecond) :
			m_RadiansPerSecond(RadiansPerSecond) {}

		void Reset() { m_Start = m_Last = -1.0; }

		float Angle(double Seconds)
		{
			if(m_Last != Seconds)
			{
				if(m_Start < 0.0 || Seconds < m_Last)
					m_Start = Seconds;
				m_Last = Seconds;
				m_Angle = static_cast<float>(std::fmod((Seconds - m_Start) * m_RadiansPerSecond, 2.0 * std::numbers::pi));
			}
			return m_Angle;
		}
	};

	void Publish(int64_t WallNs, float Speed, std::optional<int64_t> VideoNs = std::nullopt)
	{
		const bool Recording = VideoNs.has_value();
		const int64_t Now = VideoNs.value_or(WallNs);
		const bool Continuous = m_Ready && Recording == m_Recording && m_Last >= 0 && Now >= m_Last;
		const int64_t FrameNs = Continuous ? Now - m_Last : 0;
		m_FrameSeconds = static_cast<float>(FrameNs / 1e9);
		const bool WasPlaying = m_Speed > 0.0f;
		m_Speed = Speed > 0.0f && std::isfinite(Speed) ? Speed : 0.0f;
		const double DeltaNs = WasPlaying ? static_cast<double>(FrameNs) * m_Speed : 0.0;
		m_Delta = static_cast<float>(DeltaNs / 1e9);
		const double Previous = m_ElapsedNs;
		m_ElapsedNs += DeltaNs;
		m_World = SPulses::Between(Previous, m_ElapsedNs);
		if(!m_Started && m_Speed > 0.0f)
		{
			m_World = {true, true, true};
			m_Started = true;
		}
		// 设置预览继续按墙钟运行，暂停或导出录像不会让预览跟着停住。
		m_Preview = m_Ready ? SPulses::Between(static_cast<double>(m_LastWall), static_cast<double>(WallNs)) : SPulses{true, true, true};
		m_LastWall = WallNs;
		m_Recording = Recording;
		m_Last = Now;
		m_Ready = true;
	}

	double Seconds() const { return m_ElapsedNs / 1e9; }
	float Delta() const { return m_Delta; }
	float Speed() const { return m_Speed; }
	float PresentationDelta(float RenderFrameTime) const { return m_Recording ? m_FrameSeconds : RenderFrameTime; }
	const SPulses &Pulses(bool Preview = false) const { return Preview ? m_Preview : m_World; }

private:
	bool m_Ready = false;
	bool m_Recording = false;
	bool m_Started = false;
	int64_t m_Last = 0;
	int64_t m_LastWall = 0;
	double m_ElapsedNs = 0.0;
	float m_Delta = 0.0f;
	float m_FrameSeconds = 0.0f;
	float m_Speed = 1.0f;
	SPulses m_World;
	SPulses m_Preview;
};

// 一次发布主视图和分身视图共用的时钟。先用整数做 tick 差，再转秒，避免长局丢失亚 tick 精度。
class CClientSceneTime
{
public:
	struct SPhase
	{
		float m_Intra = 0.0f;
		bool m_Ahead = false;

		static SPhase Sample(float Intra, float Lead)
		{
			const float Shifted = Intra + Lead;
			return Shifted >= 1.0f ? SPhase{Shifted - 1.0f, true} : SPhase{Shifted, false};
		}

		float Elapsed(int Tick, int StartTick, int Offset = -1) const
		{
			return static_cast<float>(static_cast<int64_t>(Tick) - StartTick + Offset + int(m_Ahead)) + m_Intra;
		}
	};

	struct SSample
	{
		int m_PrevTick;
		float m_GameTime;
		int m_PredTick;
		float m_PredIntra;
		int m_ItemTick;
		int m_Speed;
		bool m_Gunfire;
		bool m_Paused;
		bool m_Projectiles;
	};

	struct SAttack
	{
		float m_Time;
		float m_AnimationTime;
		bool m_Predicted;
	};

	void Publish(const SSample &Sample, float Lead)
	{
		m_Sample = Sample;
		m_Predicted = {Sample.m_PredIntra, false};
		m_Qpi = SPhase::Sample(Sample.m_PredIntra, Lead);
		if(!m_Ready || !Sample.m_Paused)
		{
			m_LastGameTime = Sample.m_GameTime;
			m_LastPredicted = m_Predicted;
			m_LastQpi = m_Qpi;
		}
		m_Ready = true;
	}

	const SPhase &Phase(bool Qpi) const { return Qpi ? m_Qpi : m_Predicted; }
	int ItemTick() const { return m_Sample.m_ItemTick; }
	bool PredictProjectiles() const { return m_Sample.m_Projectiles; }
	int PredTick() const { return m_Sample.m_PredTick; }
	bool Paused() const { return m_Sample.m_Paused; }

	// 回放的整 tick 和连续时间来自两个采样点。保留原有半帧容差，避免刚发射的弹丸消失。
	float ClampProjectile(float Seconds) const
	{
		return Seconds < 0.0f && Seconds > -m_LastGameTime / 2.0f ? 0.0f : Seconds;
	}

	float Projectile(int StartTick, const SPhase &Owner, bool OtherTeam) const
	{
		const float Speed = static_cast<float>(m_Sample.m_Speed);
		const float Seconds = m_Sample.m_Projectiles && !OtherTeam ?
					      Owner.Elapsed(m_Sample.m_ItemTick, StartTick) / Speed :
					      static_cast<float>(static_cast<int64_t>(m_Sample.m_PrevTick) - StartTick) / Speed + m_LastGameTime;
		return ClampProjectile(Seconds);
	}

	SAttack Attack(int StartTick, bool Local, bool Qpi) const
	{
		return Attack(StartTick, Local, Phase(Qpi), Qpi ? m_LastQpi : m_LastPredicted);
	}

	SAttack Attack(int StartTick, bool Local, const SPhase &Current, const SPhase &Last) const
	{
		const float Speed = static_cast<float>(m_Sample.m_Speed);
		if(Local && m_Sample.m_Gunfire)
		{
			return {Current.Elapsed(m_Sample.m_PredTick, StartTick) / Speed,
				std::max(0.0f, Last.Elapsed(m_Sample.m_PredTick, StartTick) / Speed), true};
		}
		const float Seconds = static_cast<float>(static_cast<int64_t>(m_Sample.m_PrevTick) - StartTick) / Speed;
		return {Seconds + m_Sample.m_GameTime, Seconds + m_LastGameTime, false};
	}

private:
	SSample m_Sample{0, 0, 0, 0, 0, 1, false, false, false};
	SPhase m_Predicted;
	SPhase m_Qpi;
	SPhase m_LastPredicted;
	SPhase m_LastQpi;
	float m_LastGameTime = 0.0f;
	bool m_Ready = false;
};

// 视觉提前时只发布未来端点上显示所需的状态。操作限制和服务器确认仍读取原来的物理世界。
struct SSceneCharacterEffects
{
	int m_FreezeStart = 0;
	int m_FreezeEnd = 0;
	bool m_LiveFrozen = false;
	bool m_IsInFreeze = false;
	bool m_Invincible = false;

	static SSceneCharacterEffects Capture(const SSceneCharacterEffects &Effects) { return Effects; }

	template<typename TCore>
	static SSceneCharacterEffects Capture(const TCore &Core)
	{
		// 同一拍可先计时冻再深冻。保留物理倒计时，发布时与服务端一样以深冻优先。
		// 关闭冻结预测时仍保留没有倒计时的快照，不凭地图格额外显示冻结。
		const int End = Core.m_DeepFrozen && Core.m_FreezeEnd > 0 ? -1 : Core.m_FreezeEnd;
		return {Core.m_FreezeStart, End, Core.m_LiveFrozen, Core.m_IsInFreeze, Core.m_Invincible};
	}
};

#endif
