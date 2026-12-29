// 请抬头享受阳光｜日子很好 我很我---------致咩子
/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_JELLY_TEE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_JELLY_TEE_H

#include <base/vmath.h>

#include <array>
#include <cstddef>

class CGameClient;

struct SQmJellyDeform
{
	vec2 m_BodyScale = vec2(1.0f, 1.0f);
	vec2 m_FeetScale = vec2(1.0f, 1.0f);
	float m_BodyAngle = 0.0f;
	float m_FeetAngle = 0.0f;
};

class CQmJelly
{
public:
	// 正身、残影各由对应的动画样本持有状态。小窗重用同一帧的结果，不能再次推进。
	class CState
	{
		friend class CQmJelly;

		vector2_base<double> m_Deform{0.0, 0.0};
		vector2_base<double> m_DeformVelocity{0.0, 0.0};
		double m_Compression = 0.0;
		double m_CompressionVelocity = 0.0;
		vec2 m_SegmentStart{0.0f, 0.0f};
		vec2 m_PrevInputVel{0.0f, 0.0f};
		float m_LookX = 0.0f;
		bool m_InAir = false;
		bool m_Initialized = false;
	};

	explicit CQmJelly(CGameClient *pClient);

	void Reset();
	// 角色先判断是否需要形变，再探测墙体与锤击；关闭或角色更换时由持有者清空对应状态。
	bool IsEnabledFor(int ClientId) const;
	SQmJellyDeform GetDeform(CState &State, vec2 PrevVel, vec2 Vel, vec2 LookDir, bool InAir, bool WantOtherDir, float DeltaTime, vec2 ExtraDeformImpulse = vec2(0.0f, 0.0f), float ExtraCompression = 0.0f);
	SQmJellyDeform GetPreviewDeform(size_t Sample, bool Enabled, bool Clicked, vec2 LookDir, float DeltaTime);

private:
	// 同一播放时间步的所有角色共用两组弹簧系数。
	struct SSpring
	{
		double m_Displacement;
		double m_Drift;
		double m_Acceleration;
		double m_Retention;
		double m_Kick;

		static SSpring Compute(double Spring, double Damping, double Seconds);
		void Step(double &Position, double &Velocity, double Target, double Impulse) const;
	};

	CGameClient *m_pClient;
	std::array<CState, 3> m_aPreviewStates{};
	int m_DurationSetting = -1;
	double m_Duration = 1.0;
	float m_StepSeconds = 0.0f;
	SSpring m_Stretch{};
	SSpring m_Squash{};

	void PrepareStep(float DeltaTime);
	static SQmJellyDeform Pose(const CState &State);
};

#endif
