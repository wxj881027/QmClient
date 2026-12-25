#ifndef GAME_CLIENT_QMUI_QMISLANDMESSAGE_H
#define GAME_CLIENT_QMUI_QMISLANDMESSAGE_H

#include <game/client/components/hud_media_island_logic.h>
#include <game/client/components/qmclient/island_messages/message_state.h>
#include <game/client/ui_rect.h>

#include <algorithm>

class CQmBadgeGeometry;
class CUi;
class IGraphics;
class ITextRender;

// 下方空间不足时放到整组岛上方，避免后续练习提示盖住消息。
inline float QmIslandAttachmentY(const CUIRect &Group, float Height, float ScreenHeight)
{
	constexpr float Gap = 3.5f;
	const float Below = Group.y + Group.h + Gap;
	const float Above = Group.y - Height - Gap;
	const float Y = Below + Height > ScreenHeight && Above >= 0.0f ? Above : Below;
	return std::clamp(Y, 0.0f, std::max(0.0f, ScreenHeight - Height));
}

// 使用主岛经过 HUD 编辑器变换后的实际边界，不受歌词宽度设置和正文长度影响。
inline CUIRect QmIslandMessagePanel(const CUIRect &Main, float ScreenHeight)
{
	const float Height = std::clamp(ScreenHeight, 0.0f, 11.2f);
	return {Main.x, QmIslandAttachmentY(Main, Height, ScreenHeight), std::max(0.0f, Main.w), Height};
}

inline CUIRect QmIslandPracticeAnchor(const CUIRect &Main, const CUIRect &Attached)
{
	const float Top = std::min(Main.y, Attached.y);
	const float Bottom = std::max(Main.y + Main.h, Attached.y + Attached.h);
	return {Attached.x, Top, Attached.w, Bottom - Top};
}

// 消息只保留运动状态。正文和存档码始终由消息槽管理，撤销或进入主播模式时不会重现。
struct SQmIslandMessageMotion
{
	SHudMediaIslandBlobSpring m_Spring;
	int64_t m_VisibleSince = -1;
	int64_t m_MessageStart = -1;
	int64_t m_LastTick = -1;
	bool m_Reduced = false;

	void Update(const QmIslandMessages::SMessage &Message, int64_t Now, int64_t Frequency, int MotionLevel)
	{
		if(Message.m_Kind == QmIslandMessages::EKind::NONE || Frequency <= 0 || Now < Message.m_Start)
		{
			*this = {};
			return;
		}
		m_MessageStart = Message.m_Start;
		if(m_VisibleSince != Message.m_VisibleSince || Now < m_LastTick)
		{
			m_Spring = {};
			m_VisibleSince = Message.m_VisibleSince;
			m_LastTick = m_VisibleSince;
		}
		m_Reduced = MotionLevel == 1;
		if(MotionLevel <= 0)
			QmHudMediaIslandBlobSetBinary(m_Spring, true);
		else
		{
			// 收回第一次触及主岛的时刻恰好是消息截止时间。长帧跨过转折点时分段积分。
			constexpr double Damping = QmHudMediaIslandBlobSpringDamping;
			static const double ReturnTime = (pi - std::acos(Damping)) / (QmHudMediaIslandBlobSpringAngularFrequency * std::sqrt(1.0 - Damping * Damping));
			const int64_t CloseAt = Message.m_Start + static_cast<int64_t>((QmIslandMessages::CSlot::DURATION_SECONDS - ReturnTime) * Frequency);
			const auto Advance = [&](int64_t End, bool Visible) {
				const float Dt = static_cast<float>((End - m_LastTick) / static_cast<double>(Frequency));
				QmHudMediaIslandBlobSpringAdvance(m_Spring, Dt, QmHudMediaIslandBlobSpringWindowSeconds(), Visible);
				m_LastTick = End;
			};
			if(m_LastTick <= CloseAt)
				Advance(std::min(Now, CloseAt), true);
			if(Now > CloseAt)
				Advance(Now, false);
		}
		m_LastTick = Now;
	}

	SHudMediaIslandLiquidCapsule Layout(const CUIRect &Main, float ScreenHeight) const
	{
		const CUIRect Rest = QmIslandMessagePanel(Main, ScreenHeight);
		const auto Pose = QmHudMediaIslandBlobPose(m_Spring);
		if(Rest.w <= 0.0f || Rest.h <= 0.0f || Pose.m_Travel <= 0.0f)
			return {};
		const float Radius = std::min(Rest.w, Rest.h) * 0.5f;
		if(m_Reduced || (Pose.m_Travel == 1.0f && Pose.m_Velocity == 0.0f))
			return {Rest, Radius, 0.0f, Pose.m_ContentAlpha};

		const bool Above = Rest.y < Main.y;
		const float Spawn = Above ? Main.y + Radius * 0.15f : Main.y + Main.h - Radius * 0.15f;
		const float CenterY = mix(Spawn, Rest.Center().y, Pose.m_Travel);
		const float Width = mix(Radius * 2.0f, Rest.w, Pose.m_ContentAlpha) * Pose.m_RadiusScale * Pose.m_StretchY;
		const float Height = std::min(ScreenHeight, Rest.h * Pose.m_RadiusScale * Pose.m_StretchX);
		const CUIRect Panel{Rest.Center().x - Width * 0.5f, std::clamp(CenterY - Height * 0.5f, 0.0f, ScreenHeight - Height), Width, Height};
		const float Blend = QmHudMediaIslandBlobBlend(Radius, Pose.m_RadiusScale) * QmHudMediaIslandBlobConnectionStrength(Pose.m_Travel);
		return {Panel, std::min(Width, Height) * 0.5f, Blend, Pose.m_ContentAlpha};
	}

	SHudMediaIslandSdfCapsule Attachment(const CUIRect &Main, float ScreenHeight, const CUIRect &Transform, const CUIRect &Target) const
	{
		if(m_Reduced || Target.w <= 0.0f || Transform.w <= 0.0f)
			return {};
		// 主岛在编辑器的局部投影里绘制，通知内容和练习计时器在 HUD 坐标里绘制。
		const auto Capsule = Layout(Main, ScreenHeight);
		const auto &Rect = Capsule.m_Rect;
		const float Scale = Transform.w / Target.w;
		return {{Transform.x + (Rect.x - Target.x) * Scale, Transform.y + (Rect.y - Target.y) * Scale, Rect.w * Scale, Rect.h * Scale},
			Capsule.m_Radius * Scale, Capsule.m_SmoothUnion * Scale};
	}
};

void QmRenderIslandMessage(IGraphics &Graphics, ITextRender &TextRender, CUi &Ui, const SHudMediaIslandLiquidCapsule &Capsule,
	bool SurfaceDrawn, const QmIslandMessages::SMessage &Message, const CQmBadgeGeometry &QqIcon);

#endif
