/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_CAMERA_H
#define GAME_CLIENT_COMPONENTS_CAMERA_H
#include <base/bezier.h>
#include <base/vmath.h>

#include <engine/client.h>
#include <engine/console.h>
#include <engine/shared/protocol.h>

#include <game/client/component.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>

namespace QmCameraEffects
{
	// 同一个人物位置同时交给镜头与准星。速度漂移只移动取景，不进入鼠标输入。
	struct SLocalView
	{
		vec2 m_Position;
		vec2 m_Follow;
		vec2 m_Target;
		vec2 m_Drift;
		float m_Zoom;

		vec2 Center() const { return m_Position + m_Follow + m_Drift; }

		vec2 Cursor(vec2 Mouse) const
		{
			vec2 Delta = m_Target - m_Follow;
			// 准星按缩放 1 绘制，角色按实际缩放绘制。镜头漂移也要随取景偏移一起投影，
			// 否则世界准星会额外偏移 (1 - 缩放) × 漂移，竖直出钩时尤其明显。
			if(m_Zoom != 1.0f)
				Delta -= m_Drift;
			return m_Position + Mouse - Delta + Delta / m_Zoom;
		}
	};

	// 真身、分身各自保留平滑进度。切换连接不应把另一人的速度当成自己刚刚反打。
	struct SFollowMotion
	{
		vec2 m_LastTarget{0, 0};
		vec2 m_TargetOffset{0, 0};
		// 只在交给渲染和准星时转回 float。高帧率下每步可能小于当前坐标的浮点间距。
		using TPosition = vector2_base<double>;
		TPosition m_Offset{0, 0};
		TPosition m_Drift{0, 0};
		float m_SpeedBias = 0.5f;
		double m_DynamicFov = 1.0;

		static void Approach(TPosition &Current, vec2 Target, float Amount)
		{
			const TPosition Goal{Target.x, Target.y};
			if(Amount >= 1.0f)
				Current = Goal;
			else if(Amount > 0.0f)
				Current += (Goal - Current) * Amount;
		}

		static vec2 Visible(TPosition Value)
		{
			return vec2(static_cast<float>(Value.x), static_cast<float>(Value.y));
		}

		vec2 Offset() const { return Visible(m_Offset); }
		float DynamicFov() const { return static_cast<float>(m_DynamicFov); }

		SLocalView View(vec2 Position, float Zoom) const
		{
			return {Position, Offset(), m_TargetOffset, Visible(m_Drift), Zoom};
		}

		void ResetEffects()
		{
			m_Drift = {0, 0};
			m_DynamicFov = 1.0;
		}
	};

	inline float ClampViewAxis(float Position, int MapTiles)
	{
		const float Extent = static_cast<float>(MapTiles) * 32.0f;
		const float Margin = std::min(200.0f, Extent * 0.5f);
		return std::clamp(Position, Margin, Extent - Margin);
	}

	inline vec2 ViewTarget(ivec2 TilePosition, vec2 Current, bool Relative, int MapWidth, int MapHeight)
	{
		const vec2 Offset(TilePosition.x * 32.0, TilePosition.y * 32.0);
		const vec2 Desired = Relative ? Current + Offset : Offset;
		return vec2(ClampViewAxis(Desired.x, MapWidth), ClampViewAxis(Desired.y, MapHeight));
	}

	class CGotoTeleCycle
	{
		size_t m_Offset = 0;
		int m_LastNumber = -1;
		std::optional<ivec2> m_LastPos;

	public:
		void Reset() { *this = CGotoTeleCycle{}; }

		template<typename TGetTilePosition>
		std::optional<ivec2> Select(int Number, int Offset, size_t Count, TGetTilePosition GetTilePosition)
		{
			if(m_LastNumber != Number)
				m_LastPos.reset();
			if(Count == 0)
				return std::nullopt;

			ivec2 MatchPos;
			if(Offset != -1 || !m_LastPos)
			{
				m_Offset = Offset >= 0 && static_cast<size_t>(Offset) < Count ? static_cast<size_t>(Offset) : 0;
				MatchPos = GetTilePosition(m_Offset);
			}
			else
			{
				bool FullRound = false;
				do
				{
					MatchPos = GetTilePosition(m_Offset);
					if(++m_Offset >= Count)
					{
						m_Offset = 0;
						if(FullRound)
						{
							MatchPos = *m_LastPos;
							break;
						}
						FullRound = true;
					}
				} while(distance(*m_LastPos, MatchPos) < 10.0f);
			}

			m_LastPos = MatchPos;
			m_LastNumber = Number;
			return MatchPos;
		}
	};

	inline int EncodeNonNegativeInt(float Value)
	{
		if(!(Value > 0.0f))
			return 0;
		constexpr int Max = std::numeric_limits<int>::max();
		return static_cast<double>(Value) >= Max ? Max : static_cast<int>(Value);
	}

	inline int EncodeZoom(float Zoom)
	{
		// 仅限制在线/录像整数参数；游戏内仍允许无限缩放。
		if(!(Zoom > 0.0f))
			return 0;
		constexpr int Max = std::numeric_limits<int>::max();
		if(static_cast<double>(Zoom) >= static_cast<double>(Max) / 1000.0)
			return Max;
		// 正常范围保持原float乘法及向零截断，避免量化精度变化。
		return EncodeNonNegativeInt(Zoom * 1000.0f);
	}

	inline bool IsValidZoom(float Value, float MinZoom, float MaxZoom)
	{
		return std::isfinite(Value) && Value >= MinZoom && Value <= MaxZoom;
	}

	inline void SnapSpectatingZoom(bool SpectatingChanged, std::optional<float> AcceptedTarget, float &Zoom, bool &Zooming)
	{
		if(!SpectatingChanged || !AcceptedTarget)
			return;
		Zoom = *AcceptedTarget;
		Zooming = false;
	}

	inline float TransitionProgress(double Now, double Start, double End)
	{
		// 零时长或浮点时间戳重合表示过渡已经结束，不再用零作分母。
		return End > Start ? static_cast<float>((Now - Start) / (End - Start)) : 1.0f;
	}

	inline float ZoomWithoutDynamicFov(float EffectiveZoom, float AppliedFactor)
	{
		return AppliedFactor > 0.0f ? EffectiveZoom / AppliedFactor : EffectiveZoom;
	}

	inline double UpdateDynamicFovFactor(double Current, float Target, float DeltaTime, int Smoothness, bool Fng)
	{
		// 进 FNG 时立即清除上一帧倍率，避免平滑过渡继续扩大视野。
		if(Fng)
			return 1.0f;
		if(Smoothness <= 0)
			return std::max(1.0f, Target);
		const float SmoothFactor = std::max(0.1f, (1.0f - (Smoothness / 100.0f)) * 10.0f);
		return std::max(1.0, Current + (Target - Current) * std::clamp(DeltaTime * SmoothFactor, 0.0f, 1.0f));
	}

	// 输入为已移除上一帧效果的 base；普通范围保持原 float 乘除。
	class CDynamicFovZoom
	{
		float m_AppliedFactor = 1.0f;
		std::optional<float> m_ClippedBaseZoom;

	public:
		void Reset()
		{
			m_AppliedFactor = 1.0f;
			m_ClippedBaseZoom.reset();
		}
		bool Active() const { return m_AppliedFactor != 1.0f || m_ClippedBaseZoom.has_value(); }
		float Apply(float Base, float Factor)
		{
			Reset();
			if(!std::isfinite(Base) || !(Base > 0.0f) || !std::isfinite(Factor) || !(Factor > 1.0f))
				return Base;
			constexpr float Max = std::numeric_limits<float>::max();
			if(static_cast<double>(Base) * Factor > Max)
			{
				// 有效镜头值已无法表示完整乘积，单独保留可精确还原的原始 base。
				m_ClippedBaseZoom = Base;
				return Max;
			}
			m_AppliedFactor = Factor;
			return Base * Factor;
		}
		float BaseZoom(float EffectiveZoom) const
		{
			if(m_ClippedBaseZoom)
				return *m_ClippedBaseZoom;
			return ZoomWithoutDynamicFov(EffectiveZoom, m_AppliedFactor);
		}
		float Remove(float EffectiveZoom)
		{
			if(!Active())
				return EffectiveZoom;
			const float Base = BaseZoom(EffectiveZoom);
			Reset();
			return Base;
		}
	};

	// 只用于镜头缩放；普通 float 结果保持原值，非有限结果再用宽精度重算。
	class CZoomSmoothingCurve
	{
		CCubicBezier m_Curve = CCubicBezier::With(1.0f, 0.0f, 0.0f, 1.0f);
		float m_Start = 1.0f;
		float m_StartDerivative = 0.0f;
		float m_End = 1.0f;

		static float Representable(double Value)
		{
			constexpr double Max = std::numeric_limits<float>::max();
			return static_cast<float>(std::clamp(Value, -Max, Max));
		}

	public:
		// 调用方提供有限端点、导数与进度；不改变其它路径已有的无效输入语义。
		static CZoomSmoothingCurve With(float Start, float StartDerivative, float End)
		{
			CZoomSmoothingCurve Result;
			Result.m_Start = Start;
			Result.m_StartDerivative = StartDerivative;
			Result.m_End = End;
			Result.m_Curve = CCubicBezier::With(Start, StartDerivative, 0.0f, End);
			return Result;
		}
		float Evaluate(float Progress) const
		{
			const float Value = m_Curve.Evaluate(Progress);
			if(std::isfinite(Value))
				return Value;
			const double T = Progress;
			const double U = 1.0 - T;
			const double Control = static_cast<double>(m_Start) + static_cast<double>(m_StartDerivative) / 3.0;
			return Representable(U * U * U * m_Start + 3.0 * U * U * T * Control + 3.0 * U * T * T * m_End + T * T * T * m_End);
		}
		float Derivative(float Progress) const
		{
			const float Value = m_Curve.Derivative(Progress);
			if(std::isfinite(Value))
				return Value;
			const double T = Progress;
			const double U = 1.0 - T;
			const double Control = static_cast<double>(m_Start) + static_cast<double>(m_StartDerivative) / 3.0;
			return Representable(3.0 * U * U * (Control - m_Start) + 6.0 * U * T * (m_End - Control));
		}
	};

	// 帧率无关指数阻尼：FrameTime 为本帧时长（秒），HalfLife 为逼近目标剩余一半所需的秒数。
	inline vec2 SmoothPosition(vec2 Current, vec2 Target, float FrameTime, float HalfLife)
	{
		if(!std::isfinite(FrameTime) || FrameTime <= 0.0f || !(HalfLife > 0.0f))
			return Current;
		const float Step = 1.0f - std::exp2(-FrameTime / HalfLife);
		return Current + (Target - Current) * Step;
	}

	inline vec2 SmoothCinematicPosition(vec2 Current, vec2 Target, float FrameTime)
	{
		constexpr float HalfLife = 0.09f;
		return SmoothPosition(Current, Target, FrameTime, HalfLife);
	}

	struct SFreeviewCameraInput
	{
		int m_ClientState = IClient::STATE_OFFLINE;
		bool m_Spectating = false;
		bool m_UsePosition = false;
		int m_SpectatorId = SPEC_FREEVIEW;
		int m_Connection = 0;
		bool m_Enabled = false;
		int m_Smoothness = 80;
		bool m_DemoPaused = false;
		float m_DemoSpeed = 1.0f;
		int m_DemoTick = 0;
		int m_TickSpeed = SERVER_TICK_SPEED;
	};

	inline bool IsMouseFreeview(const SFreeviewCameraInput &Input)
	{
		return (Input.m_ClientState == IClient::STATE_ONLINE || Input.m_ClientState == IClient::STATE_DEMOPLAYBACK) &&
		       Input.m_Spectating && !Input.m_UsePosition && Input.m_SpectatorId == SPEC_FREEVIEW;
	}

	// 默认关闭时保留原生镜头过渡；启用但强度为零时仍接管过渡，以保证即时定位。
	inline bool UseFreeviewCameraSettings(const SFreeviewCameraInput &Input)
	{
		return Input.m_Enabled && IsMouseFreeview(Input);
	}

	// 只保留当前自由视角的锚点；Demo 控制变化不能把旧时间线的跟随状态带入新一帧。
	class CFreeviewCameraSmoothing
	{
		bool m_Active = false;
		vec2 m_Position{};
		SFreeviewCameraInput m_Previous;

	public:
		void Reset() { *this = CFreeviewCameraSmoothing{}; }
		bool Active() const { return m_Active; }

		vec2 Update(const SFreeviewCameraInput &Input, vec2 Current, vec2 Target, float FrameTime)
		{
			if(!std::isfinite(Target.x) || !std::isfinite(Target.y))
			{
				Reset();
				return Current;
			}
			if(!UseFreeviewCameraSettings(Input) || Input.m_Smoothness <= 0)
			{
				Reset();
				return Target;
			}
			const float Delta = std::isfinite(FrameTime) && FrameTime > 0.0f ? FrameTime : 0.0f;
			bool Restart = !m_Active || Input.m_ClientState != m_Previous.m_ClientState || Input.m_Connection != m_Previous.m_Connection;
			if(m_Active && Input.m_ClientState == IClient::STATE_DEMOPLAYBACK)
			{
				const int64_t TickDelta = static_cast<int64_t>(Input.m_DemoTick) - m_Previous.m_DemoTick;
				const float Speed = std::isfinite(Input.m_DemoSpeed) && Input.m_DemoSpeed > 0.0f ? Input.m_DemoSpeed : 1.0f;
				// 连续播放允许一帧按当前速度前进，并留两 tick 的取样误差；暂停中 tick 改变就是 seek。
				const double ExpectedAdvance = std::ceil(static_cast<double>(Delta) * Speed * std::max(Input.m_TickSpeed, 1)) + 2.0;
				Restart = Restart || Input.m_DemoPaused != m_Previous.m_DemoPaused || Input.m_DemoSpeed != m_Previous.m_DemoSpeed ||
					  TickDelta < 0 || (Input.m_DemoPaused ? TickDelta != 0 : TickDelta > ExpectedAdvance);
			}
			if(Restart)
				m_Position = std::isfinite(Current.x) && std::isfinite(Current.y) ? Current : Target;
			m_Active = true;
			m_Previous = Input;
			// WT1 的强度映射保持不变；暂停和变速都使用真实渲染帧时长，不使用 Demo 时间。
			const float HalfLife = 0.0012f * std::clamp(Input.m_Smoothness, 1, 100);
			m_Position = SmoothPosition(m_Position, Target, Delta, HalfLife);
			return m_Position;
		}
	};

	// 反向按键时的步进基准：与当前动画方向相反时改用画面当前值
	// 否则旧目标可能仍停在旧方向那一侧，整段动画会继续朝旧方向跑，按键在视觉上等于没反应
	inline float ZoomTargetBaseOnRetarget(float Value, float Target, float Factor, bool Zooming, bool InstantReverse, bool IsReset)
	{
		if(!Zooming)
			return Value;
		// 重置途中仍以默认目标步进，避免相对缩放丢失已请求的默认档位。
		if(InstantReverse && !IsReset && (Factor - 1.0f) * (Target - Value) < 0.0f)
			return Value;
		return Target;
	}

	// 反向按键继承的速度：新目标在速度反方向时归零
	// 否则新曲线会带着旧方向的速度先减速滑行再掉头，观感上就是"顿一下"
	inline float ZoomDerivativeOnRetarget(float Current, float Derivative, float Target, bool InstantReverse)
	{
		if(InstantReverse && (Target - Current) * Derivative < 0.0f)
			return 0.0f;
		return Derivative;
	}
}

class CCamera : public CComponent
{
	friend class CMenuBackground;

public:
	enum
	{
		CAMTYPE_UNDEFINED = -1,
		CAMTYPE_SPEC,
		CAMTYPE_PLAYER,
	};

private:
	int m_CamType;
	vec2 m_aLastPos[NUM_DUMMIES];
	vec2 m_PrevCenter;

	int m_PrevSpecId;
	bool m_WasSpectating;

	bool m_CameraSmoothing;
	vec2 m_CameraSmoothingCenter;
	vec2 m_CameraSmoothingTarget;
	CCubicBezier m_CameraSmoothingBezierX;
	CCubicBezier m_CameraSmoothingBezierY;
	double m_CameraSmoothingStart = 0.0;
	double m_CameraSmoothingEnd = 0.0;
	vec2 m_CenterBeforeSmoothing;

	float CameraSmoothingProgress(double CurrentTime) const;

	QmCameraEffects::CZoomSmoothingCurve m_ZoomSmoothing;
	double m_ZoomSmoothingStart = 0.0;
	double m_ZoomSmoothingEnd = 0.0;
	bool m_ZoomSmoothingIsReset;

	void ScaleZoom(float Factor);
	std::optional<float> ChangeZoom(float Target, int Smoothness, bool IsUser, bool IsReset = false);
	float ZoomProgress(double CurrentTime) const;

	float MinZoomLevel();
	float MaxZoomLevel();

	// QmClient：影子查看模式的"多人同框"由自动取景接管缩放，
	// zoom+/- 改为调整用户倍率（与 DDNet multiview 的 personal zoom 同语义）
	bool GhostMultiViewZoomActive() const;

	std::array<QmCameraEffects::SFollowMotion, NUM_DUMMIES> m_aFollow;
	bool m_CanUseCameraInfo;
	bool m_UsingAutoSpecCamera;

	char m_aAutoSpecCameraTooltip[512];

	QmCameraEffects::CDynamicFovZoom m_DynamicFovZoom;
	QmCameraEffects::CFreeviewCameraSmoothing m_FreeviewCameraSmoothing;

	struct SFollowMode
	{
		bool m_CanUseCameraInfo;
		bool m_UsingAutoSpecCamera;
	};
	bool UseOverrideView();
	SFollowMode UpdateZoom();
	void UpdateOffsets(SFollowMode Mode);
	void UpdateCenter();
	void RemoveDynamicFovZoom();

public:
	static constexpr float ZOOM_STEP = 0.866025f;

	/**
	 * Convert zoom steps to zoom value
	 *
	 * @param Steps - Zoom steps, 0.0f converts to default zoom (returns 1.0f)
	 * @return converted zoom value
	 **/
	static float ZoomStepsToValue(float Steps) { return std::pow(CCamera::ZOOM_STEP, Steps); }

	vec2 m_Center;
	bool m_ZoomSet;
	bool m_Zooming;
	float m_Zoom;
	float m_ZoomSmoothingTarget;

	bool m_AutoSpecCameraZooming;
	bool m_AutoSpecCamera;
	float m_UserZoomTarget;

	CCamera();
	int Sizeof() const override { return sizeof(*this); }

	// DDRace

	void OnConsoleInit() override;
	void OnMapLoad() override;
	void OnReset() override;
	void OnStateChange(int NewState, int OldState) override;

	void SetView(ivec2 Pos, bool Relative = false);
	void SetViewWorld(vec2 Pos);
	void SetDemoView(vec2 Center, float Zoom);
	void GotoSwitch(int Number, int Offset = -1);
	void GotoTele(int Number, int Offset = -1);
	void SpectatorTeleportToHoveredTele();

	void SetZoom(float Target, int Smoothness, bool IsUser);
	float BaseZoom() const { return m_DynamicFovZoom.BaseZoom(m_Zoom); }
	bool ZoomAllowed() const;

	int Deadzone() const;
	int FollowFactor() const;
	int CamType() const { return m_CamType; }

	void UpdateCamera();
	void RefreshConnectionZoom();
	QmCameraEffects::SLocalView LocalView() const;
	void ResetAutoSpecCamera();
	bool SpectatingPlayer() const { return m_CanUseCameraInfo; }
	bool CanUseAutoSpecCamera() const;
	void ToggleAutoSpecCamera();
	void UpdateAutoSpecCameraTooltip();

	const char *AutoSpecCameraTooltip() { return m_aAutoSpecCameraTooltip; }

private:
	static void ConZoomPlus(IConsole::IResult *pResult, void *pUserData);
	static void ConZoomMinus(IConsole::IResult *pResult, void *pUserData);
	static void ConZoom(IConsole::IResult *pResult, void *pUserData);
	static void ConSetView(IConsole::IResult *pResult, void *pUserData);
	static void ConSetViewRelative(IConsole::IResult *pResult, void *pUserData);
	static void ConGotoSwitch(IConsole::IResult *pResult, void *pUserData);
	static void ConGotoTele(IConsole::IResult *pResult, void *pUserData);
	static void ConSpectatorTeleportToHoveredTele(IConsole::IResult *pResult, void *pUserData);

	bool m_ForceFreeview;
	vec2 m_ForceFreeviewPos;
	int m_GotoSwitchOffset;
	ivec2 m_GotoSwitchLastPos;
	QmCameraEffects::CGotoTeleCycle m_GotoTeleCycle;
};

#endif
