#ifndef GAME_CLIENT_QMUI_QMFINISHSUMMARYMOTION_H
#define GAME_CLIENT_QMUI_QMFINISHSUMMARYMOTION_H

#include <game/client/ui_rect.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace qm_finish_summary
{
	struct SCardPose
	{
		CUIRect m_Rect{};
		CUIRect m_NeckRect{};
		float m_Radius = 0.0f;
		float m_Connection = 0.0f;
		float m_ContentAlpha = 0.0f;
		float m_Pinch = 0.0f;
		float m_TopShade = 0.0f;
	};

	inline SCardPose Layout(const CUIRect &Island, const CUIRect &Target, float Progress)
	{
		const float T = std::clamp(Progress, 0.0f, 1.0f);
		const float Grow = T * T * (3.0f - 2.0f * T);
		// 靠近岛的上缘先贴到宿主，下缘继续向上收拢。
		const float Travel = T * T * T;
		const float BudY = Island.y + Island.h * 0.75f;
		const float CenterX = mix(Island.x + Island.w * 0.5f, Target.x + Target.w * 0.5f, Grow);
		SCardPose Pose;
		const float Top = mix(BudY, Target.y, Travel);
		const float Bottom = mix(BudY, Target.y + Target.h, Grow);
		Pose.m_Rect = {CenterX - Target.w * Grow * 0.5f, Top, Target.w * Grow, Bottom - Top};
		Pose.m_Radius = Pose.m_Rect.h * mix(0.5f, 0.08f, Grow);
		// 芽尖离开主岛后，融合半径归零，独立表面从同一个轮廓接手。
		Pose.m_Connection = Island.h * 0.65f * std::max(1.0f - T / 0.65f, 0.0f);
		Pose.m_ContentAlpha = std::clamp((T - 0.35f) / 0.55f, 0.0f, 1.0f);
		return Pose;
	}

	// 近端先抵达岛口，远端随后加速穿过同一位置，保留窗口被吸入的轮廓。
	inline SCardPose ClosingLayout(const CUIRect &Island, const CUIRect &Target, float Start, float Progress)
	{
		const bool Attached = Start <= 0.65f;
		SCardPose Pose = Layout(Island, Target, Attached ? Progress : Start);
		if(Start <= 0.0f)
			return Pose;
		const float T = std::clamp(1.0f - Progress / Start, 0.0f, 1.0f);
		const float Neck = std::min(T / 0.42f, 1.0f);
		const float NeckEase = Neck * Neck * (3.0f - 2.0f * Neck);
		Pose.m_TopShade = 0.96f * NeckEase;
		if(Attached)
			return Pose;

		const CUIRect From = Pose.m_Rect;
		const float Pull = T * T * (2.0f - T);
		const float Overlap = Island.h * 0.12f;
		const float MouthY = Island.y + Island.h - Overlap;
		const float Top = std::lerp(From.y, MouthY, NeckEase);
		const float Bottom = std::lerp(From.y + From.h, MouthY, Pull);
		const float Width = From.w * (1.0f - Pull);
		const float HostCenter = Island.x + Island.w * 0.5f;
		const float Center = mix(From.x + From.w * 0.5f, HostCenter, NeckEase);
		Pose.m_Rect = {Center - Width * 0.5f, Top, Width, std::max(0.0f, Bottom - Top)};
		Pose.m_Radius *= (1.0f - Pull);
		constexpr float MaxPinch = 0.82f;
		Pose.m_Pinch = MaxPinch * NeckEase;

		// 岛底与卡片上缘各压住一小段接颈；卡片靠屏幕边缘时只取两者重合的宽度。
		const float FlatHalf = std::max(0.0f, Width * 0.5f - Pose.m_Radius) * (1.0f - Pose.m_Pinch);
		const float SocketHalf = std::min(Island.w * 0.25f, From.w * (1.0f - MaxPinch) * 0.5f);
		const float Left = std::max(Center - FlatHalf, HostCenter - SocketHalf);
		const float Right = std::min(Center + FlatHalf, HostCenter + SocketHalf);
		const float NeckWidth = std::max(0.0f, Right - Left) * NeckEase;
		const float NeckBottom = Top + std::min(Overlap, Pose.m_Rect.h * 0.5f);
		Pose.m_NeckRect = {(Left + Right - NeckWidth) * 0.5f, MouthY, NeckWidth, std::max(0.0f, NeckBottom - MouthY)};
		return Pose;
	}

	class CCardMotion
	{
		uint64_t m_Id = 0;
		double m_LastTime = 0.0;
		vec2 m_Tilt{};
		float m_HostScale = 1.0f;

	public:
		void Update(uint64_t Id, double Now, bool Opening, float Progress, vec2 Velocity, int MotionLevel)
		{
			if(Id == 0 || m_Id != Id)
			{
				*this = {};
				m_Id = Id;
				m_LastTime = Now;
			}
			if(!Id)
				return;
			const float Dt = static_cast<float>(std::clamp(Now - m_LastTime, 0.0, 1.0));
			m_LastTime = Now;
			const bool Moving = dot(Velocity, Velocity) > 0.04f;
			const float Blend = -std::expm1(-Dt * (Moving ? 14.0f : 8.0f));
			if(MotionLevel <= 0)
			{
				m_Tilt = {};
				m_HostScale = 1.0f;
				return;
			}
			const vec2 TargetTilt = Moving ? vec2(std::clamp(-Velocity.y * 0.008f, -0.12f, 0.12f),
								 std::clamp(Velocity.x * 0.012f, -0.16f, 0.16f)) :
							 vec2();
			m_Tilt = mix(m_Tilt, TargetTilt, Blend);
			const float Pulse = 4.0f * Progress * (1.0f - Progress);
			m_HostScale = mix(m_HostScale, 1.0f + (Opening ? -0.09f : 0.07f) * Pulse, -std::expm1(-20.0f * Dt));
		}

		float TiltX() const { return m_Tilt.x; }
		float TiltY() const { return m_Tilt.y; }
		CUIRect HostRect(CUIRect Shell) const
		{
			if(m_HostScale > 1.0f)
			{
				// 收回时四条边向外移动相同的距离，长条形主岛也能看清上下膨胀。
				Shell.Margin(-Shell.h * (m_HostScale - 1.0f), &Shell);
			}
			else
			{
				Shell.x += Shell.w * (1.0f - m_HostScale) * 0.5f;
				Shell.w *= m_HostScale;
				Shell.h *= 1.0f + (m_HostScale - 1.0f) * 0.45f;
			}
			return Shell;
		}
	};

	struct SMorphPose
	{
		CUIRect m_Rect{};
		float m_Radius = 0.0f;
		float m_IslandContentAlpha = 1.0f;
		float m_BlackMix = 0.0f;
		float m_CardContentAlpha = 0.0f;
		float m_TiltBlend = 0.0f;
		float m_SeqTime = 0.0f;
		bool m_Active = false;
		bool m_Closing = false;
		bool m_WidthExpandStarted = false;
		bool m_HeightReached = false;
	};

	// 灵动岛原位纯黑变形状态机：清空元素并渐变纯黑 -> 以当时岛宽为基准扩宽 -> 向下扩高 -> 反向收回。
	class CIslandMorph
	{
	public:
		static constexpr float T_CLEAR = 0.24f;
		static constexpr float T_WIDTH_START = 0.24f;
		static constexpr float T_WIDTH_DUR = 0.34f;
		static constexpr float T_HEIGHT_START = 0.58f;
		static constexpr float T_HEIGHT_DUR = 0.38f;
		static constexpr float T_HEIGHT_END = T_HEIGHT_START + T_HEIGHT_DUR;
		static constexpr float CLOSE_DURATION = 0.56f;

	private:
		uint64_t m_Id = 0;
		double m_LastTime = 0.0;
		bool m_Active = false;
		bool m_Closing = false;
		bool m_Captured = false;
		float m_SeqTime = 0.0f;
		float m_CloseTime = 0.0f;
		CUIRect m_StartRect{};
		float m_StartRadius = 0.0f;
		CUIRect m_CloseStartRect{};
		float m_CloseStartRadius = 0.0f;
		float m_CloseStartTilt = 0.0f;
		CUIRect m_LastRect{};
		float m_LastRadius = 0.0f;
		float m_LastTilt = 0.0f;

		static float SmoothStep01(float Value)
		{
			const float T = std::clamp(Value, 0.0f, 1.0f);
			return T * T * (3.0f - 2.0f * T);
		}

		static float EaseOutCubic(float Value)
		{
			const float T = std::clamp(Value, 0.0f, 1.0f);
			const float Inv = 1.0f - T;
			return 1.0f - Inv * Inv * Inv;
		}

	public:
		void Reset()
		{
			*this = {};
		}

		bool Active() const { return m_Active; }

		SMorphPose Update(uint64_t Id, double Now, bool Opening, const CUIRect &HostRect, float HostRadius, const CUIRect &TargetRect, int MotionLevel)
		{
			SMorphPose Pose;
			Pose.m_Rect = HostRect;
			Pose.m_Radius = HostRadius;
			Pose.m_IslandContentAlpha = 1.0f;
			Pose.m_BlackMix = 0.0f;

			if(Id == 0)
			{
				Reset();
				return Pose;
			}

			const float TargetRadius = TargetRect.h * 0.08f;
			if(MotionLevel <= 0)
			{
				if(!Opening)
				{
					Reset();
					return Pose;
				}
				m_Id = Id;
				m_LastTime = Now;
				m_Active = true;
				m_Closing = false;
				m_Captured = true;
				m_SeqTime = T_HEIGHT_END;
				m_StartRect = HostRect;
				m_StartRadius = HostRadius;
				m_LastRect = TargetRect;
				m_LastRadius = TargetRadius;

				Pose.m_Rect = TargetRect;
				Pose.m_Radius = TargetRadius;
				Pose.m_IslandContentAlpha = 0.0f;
				Pose.m_BlackMix = 1.0f;
				Pose.m_CardContentAlpha = 1.0f;
				Pose.m_SeqTime = T_HEIGHT_END;
				Pose.m_Active = true;
				Pose.m_WidthExpandStarted = true;
				Pose.m_HeightReached = true;
				return Pose;
			}

			if(Opening)
			{
				if(!m_Active || m_Id != Id)
				{
					m_Id = Id;
					m_LastTime = Now;
					m_Active = true;
					m_Closing = false;
					m_Captured = true;
					m_SeqTime = 0.0f;
					m_CloseTime = 0.0f;
					m_StartRect = HostRect;
					m_StartRadius = std::min(HostRadius, HostRect.h * 0.5f);
					m_LastRect = HostRect;
					m_LastRadius = m_StartRadius;
				}
				else if(m_Closing)
				{
					// 收回中途再次展开时，从当前外壳平滑衔接。
					m_Closing = false;
					m_StartRect = m_LastRect;
					m_StartRadius = m_LastRadius;
					m_SeqTime = T_CLEAR;
					m_LastTime = Now;
				}
				else
				{
					const float Dt = static_cast<float>(std::clamp(Now - m_LastTime, 0.0, 0.25));
					m_LastTime = Now;
					m_SeqTime += Dt;
				}

				const float ClearProg = SmoothStep01(m_SeqTime / T_CLEAR);
				const float WidthProg = EaseOutCubic((m_SeqTime - T_WIDTH_START) / T_WIDTH_DUR);
				const float HeightProg = EaseOutCubic((m_SeqTime - T_HEIGHT_START) / T_HEIGHT_DUR);
				const float StartCenterX = m_StartRect.x + m_StartRect.w * 0.5f;
				const float TargetCenterX = TargetRect.x + TargetRect.w * 0.5f;
				const float CurCenterX = mix(StartCenterX, TargetCenterX, WidthProg);
				const float CurW = mix(m_StartRect.w, TargetRect.w, WidthProg);
				const float CurH = mix(m_StartRect.h, TargetRect.h, HeightProg);
				const float CurY = mix(m_StartRect.y, TargetRect.y, WidthProg);

				Pose.m_Rect = {CurCenterX - CurW * 0.5f, CurY, CurW, CurH};
				Pose.m_Radius = mix(m_StartRadius, TargetRadius, HeightProg);
				Pose.m_IslandContentAlpha = 1.0f - ClearProg;
				Pose.m_BlackMix = ClearProg;
				Pose.m_CardContentAlpha = 1.0f;
				Pose.m_TiltBlend = m_SeqTime >= T_HEIGHT_END ? SmoothStep01((m_SeqTime - T_HEIGHT_END) / 0.32f) : 0.0f;
				Pose.m_SeqTime = m_SeqTime;
				Pose.m_Active = true;
				Pose.m_Closing = false;
				Pose.m_WidthExpandStarted = m_SeqTime >= T_WIDTH_START;
				Pose.m_HeightReached = m_SeqTime >= T_HEIGHT_END;
				m_LastRect = Pose.m_Rect;
				m_LastRadius = Pose.m_Radius;
				m_LastTilt = Pose.m_TiltBlend;
				return Pose;
			}

			if(!m_Active || !m_Captured)
			{
				Reset();
				return Pose;
			}

			if(!m_Closing)
			{
				m_Closing = true;
				m_CloseTime = 0.0f;
				m_CloseStartRect = m_LastRect;
				m_CloseStartRadius = m_LastRadius;
				m_CloseStartTilt = m_LastTilt;
				m_LastTime = Now;
			}
			else
			{
				const float Dt = static_cast<float>(std::clamp(Now - m_LastTime, 0.0, 0.25));
				m_LastTime = Now;
				m_CloseTime += Dt;
			}

			if(m_CloseTime >= CLOSE_DURATION)
			{
				Reset();
				return Pose;
			}

			const float CloseFade = SmoothStep01(m_CloseTime / 0.16f);
			const float HeightRev = EaseOutCubic((m_CloseTime - 0.16f) / 0.18f);
			const float WidthRev = EaseOutCubic((m_CloseTime - 0.30f) / 0.20f);
			const float FromCenterX = m_CloseStartRect.x + m_CloseStartRect.w * 0.5f;
			const float DstCenterX = HostRect.x + HostRect.w * 0.5f;
			const float CurCenterX = mix(FromCenterX, DstCenterX, WidthRev);
			const float CurW = mix(m_CloseStartRect.w, HostRect.w, WidthRev);
			const float CurH = mix(m_CloseStartRect.h, HostRect.h, HeightRev);
			const float CurY = mix(m_CloseStartRect.y, HostRect.y, WidthRev);

			Pose.m_Rect = {CurCenterX - CurW * 0.5f, CurY, CurW, CurH};
			Pose.m_Radius = mix(m_CloseStartRadius, std::min(HostRadius, HostRect.h * 0.5f), HeightRev);
			Pose.m_IslandContentAlpha = SmoothStep01((m_CloseTime - 0.34f) / 0.22f);
			Pose.m_BlackMix = 1.0f - SmoothStep01((m_CloseTime - 0.30f) / 0.24f);
			Pose.m_CardContentAlpha = 1.0f - CloseFade;
			Pose.m_TiltBlend = m_CloseStartTilt * (1.0f - CloseFade);
			Pose.m_SeqTime = m_SeqTime;
			Pose.m_Active = true;
			Pose.m_Closing = true;
			Pose.m_WidthExpandStarted = false;
			Pose.m_HeightReached = m_SeqTime >= T_HEIGHT_END;
			m_LastRect = Pose.m_Rect;
			m_LastRadius = Pose.m_Radius;
			m_LastTilt = Pose.m_TiltBlend;
			return Pose;
		}
	};
}

#endif
