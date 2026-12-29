#ifndef GAME_CLIENT_CLIENT_SCENE_TIME_H
#define GAME_CLIENT_CLIENT_SCENE_TIME_H

#include <algorithm>
#include <cstdint>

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
