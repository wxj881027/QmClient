// 请抬头享受阳光｜日子很好 我很我---------致咩子
#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_HUD_NOTIFICATIONS_HUD_NOTIFICATIONS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_HUD_NOTIFICATIONS_HUD_NOTIFICATIONS_H

#include "hud_notification_queue.h"
#include "hud_notification_rules.h"

#include <base/color.h>
#include <base/math.h>
#include <base/system.h>

#include <engine/shared/config.h>

#include <game/client/component.h>
#include <game/client/components/hud_editor.h>
#include <game/client/components/qmclient/colored_parts.h>
#include <game/client/components/qmclient/modes.h>
#include <game/client/components/qmclient/streamer_word_filter.h>
#include <game/client/ui_rect.h>
#include <game/localization.h>

#include <algorithm>

namespace QmHudNotifications
{
	enum class EHorizontalFlow
	{
		LeftToRight,
		RightToLeft,
	};

	enum class ETextSource
	{
		System,
		Echo,
	};

	struct STextColorConfig
	{
		unsigned m_Color = 0;
		bool m_HasAlpha = false;
	};

	struct SEchoNotificationPayload
	{
		char m_aText[256] = {};
		unsigned m_Color = 0;
	};

	// Echo 的颜色要在入队时固化，否则后续 bind 恢复颜色后会把旧通知一起改掉。
	inline SEchoNotificationPayload BuildEchoNotificationPayload(const char *pMessage, unsigned FallbackColor)
	{
		SEchoNotificationPayload Payload;
		Payload.m_Color = FallbackColor;
		if(pMessage == nullptr || pMessage[0] == '\0')
			return Payload;

		CColoredParts ColoredParts(pMessage, true);
		if(!ColoredParts.Colors().empty() && ColoredParts.Colors()[0].m_Index == 0)
			Payload.m_Color = color_cast<ColorHSLA>(ColoredParts.Colors()[0].m_Color).Pack(false);
		str_copy(Payload.m_aText, ColoredParts.Text(), sizeof(Payload.m_aText));
		return Payload;
	}

	inline int ClampVisibleCount(int Value)
	{
		return std::clamp(Value, 1, MAX_NOTIFICATIONS);
	}

	inline int ClampHoldMs(int Value)
	{
		return std::clamp(Value, 500, 10000);
	}

	// 通知动画时长固定为 220ms，不再提供用户配置；仅保留弹出动画类型选项。
	inline constexpr int ANIMATION_MS = 220;

	inline int ClampTextSize(int Value)
	{
		return std::clamp(Value, 1, 24);
	}

	inline float SmallTextScale(float FontSize)
	{
		return std::clamp(FontSize / 8.0f, 0.33f, 1.0f);
	}

	inline float PaddingX(float FontSize)
	{
		return 4.0f * SmallTextScale(FontSize);
	}

	inline float PaddingY(float FontSize)
	{
		return 2.5f * SmallTextScale(FontSize);
	}

	inline float MinBoxWidth(float FontSize)
	{
		return 82.0f * SmallTextScale(FontSize);
	}

	inline float RepeatCountElasticScale(float t)
	{
		t = std::clamp(t, 0.0f, 1.0f);
		const float Overshoot = std::sin(t * pi) * 0.28f;
		return 1.0f + Overshoot * (1.0f - t);
	}

	inline EHorizontalFlow ResolveHorizontalFlow(bool AnchoredLeft, bool AnchoredRight, float VisibleCenterX, float ScreenCenterX)
	{
		if(AnchoredLeft)
			return EHorizontalFlow::LeftToRight;
		if(AnchoredRight)
			return EHorizontalFlow::RightToLeft;
		return VisibleCenterX <= ScreenCenterX ? EHorizontalFlow::LeftToRight : EHorizontalFlow::RightToLeft;
	}

	inline float NotificationBoxX(const CUIRect &BaseRect, float BoxW, EHorizontalFlow Flow, float SlideOffset)
	{
		if(Flow == EHorizontalFlow::LeftToRight)
			return BaseRect.x - SlideOffset;
		return BaseRect.x + BaseRect.w - BoxW + SlideOffset;
	}

	inline float StackedVisibleHeight(float BoxHeight, float Gap, int VisibleCount)
	{
		if(VisibleCount <= 0)
			return 0.0f;
		return BoxHeight * VisibleCount + Gap * (VisibleCount - 1);
	}

	inline float NotificationBoxWidth(const CUIRect &BaseRect, float NaturalBoxWidth)
	{
		return std::min(BaseRect.w, NaturalBoxWidth);
	}

	inline CUIRect NotificationVisibleRect(const CUIRect &BaseRect, float VisibleWidth, float UsedHeight, EHorizontalFlow Flow, float MaxSlideOffset = 0.0f)
	{
		const float Width = std::max(0.0f, VisibleWidth) + std::max(0.0f, MaxSlideOffset);
		const float Height = std::max(0.0f, UsedHeight);
		const float X = Flow == EHorizontalFlow::LeftToRight ? BaseRect.x - std::max(0.0f, MaxSlideOffset) : BaseRect.x + BaseRect.w - std::max(0.0f, VisibleWidth);
		return {X, BaseRect.y, Width, Height};
	}

	inline CUIRect EditorPreviewVisibleRect(const CUIRect &BaseRect, float StableWidth, float BoxHeight, float Gap, int VisibleCount, EHorizontalFlow Flow)
	{
		return NotificationVisibleRect(BaseRect, StableWidth, StackedVisibleHeight(BoxHeight, Gap, VisibleCount), Flow);
	}

	inline CUIRect EditorPreviewDragRect(const CUIRect &BaseRect, float StableWidth, float BoxHeight, float Gap, int VisibleCount)
	{
		return {BaseRect.x, BaseRect.y, std::max(0.0f, StableWidth), StackedVisibleHeight(BoxHeight, Gap, VisibleCount)};
	}

	inline CUIRect EditorPreviewRenderBaseRect(const CUIRect &AnchorRect, float RenderWidth, EHorizontalFlow Flow)
	{
		const float Width = std::max(AnchorRect.w, RenderWidth);
		const float X = Flow == EHorizontalFlow::LeftToRight ? AnchorRect.x : AnchorRect.x + AnchorRect.w - Width;
		return {X, AnchorRect.y, Width, AnchorRect.h};
	}

	inline CUIRect InsetAnchoredRect(const CUIRect &Rect, float Margin, bool AnchoredLeft, bool AnchoredRight, bool AnchoredTop, bool AnchoredBottom)
	{
		return QmHudEditor::ApplyEdgeMargin(Rect, QmHudEditor::SEdgeMargin::Uniform(Margin), AnchoredLeft, AnchoredRight, AnchoredTop, AnchoredBottom);
	}

	// Echo 默认跟随聊天里当时的实际颜色，系统提示跟随聊天框的系统消息颜色；
	// 两项都不再提供独立配置，避免同一屏出现两套文字配色。
	inline STextColorConfig TextColorConfig(ETextSource Source, unsigned SystemColor, unsigned EchoColor)
	{
		return {Source == ETextSource::Echo ? EchoColor : SystemColor, false};
	}

	// 禅模式对已入队通知的可见性判定：与服务器消息入队时共用同一分类。
	// Echo 由 QueueEcho 入队入口按 ForceVisible 统一控制，这里不重复过滤。
	inline bool ShouldHideNotificationForFocus(ENotificationKind Kind, bool IsBasicInfo, const SQmFocusModeDecisions &Focus)
	{
		if(Kind == ENotificationKind::Echo)
			return false;
		return ShouldHideFocusServerNotification(Focus.m_HideSystemInfoMessages, Focus.m_HideSystemPromptMessages, IsBasicInfo);
	}
} // namespace QmHudNotifications

class CQmHudNotifications : public COnDemandComponent
{
public:
	int Sizeof() const override { return sizeof(*this); }
	void OnReset() override
	{
		m_vNotifications.clear();
		SetRenderActive(m_HudEditorPreview);
		m_HasLastSolo = false;
		m_LastSolo = false;
		m_PendingCompatPrompt = QmHudNotifications::ESoloPrompt::None;
		m_PendingCompatUntil = 0;
	}
	void OnRelease() override { OnReset(); }
	void OnNewSnapshot() override;
	void OnRender() override;

	// 释放输入时编辑器仍可能打开，只有编辑器本身能结束空队列预览。
	void SetHudEditorPreview(bool Active)
	{
		m_HudEditorPreview = Active;
		SetRenderActive(Active || !m_vNotifications.empty());
	}

	static bool HandleServerChatCoreForTests(QmHudNotifications::ESoloPrompt &PendingCompatPrompt, int64_t &PendingCompatUntil, const char *pMessage, const QmHudNotifications::SServerMessageRouteConfig &RouteConfig, QmHudNotifications::SServerMessageAnalysis *pAnalysisResult = nullptr, QmHudNotifications::SServerMessageEntryDecision *pDecisionResult = nullptr)
	{
		if(PendingCompatPrompt != QmHudNotifications::ESoloPrompt::None && time_get() > PendingCompatUntil)
			PendingCompatPrompt = QmHudNotifications::ESoloPrompt::None;

		const QmHudNotifications::SServerMessageAnalysis Analysis = QmHudNotifications::AnalyzeServerMessage(pMessage, PendingCompatPrompt);
		const QmHudNotifications::SServerMessageEntryDecision Decision = QmHudNotifications::DecideServerMessageEntry(Analysis, RouteConfig);
		if(Decision.m_ClearPendingCompatPrompt)
			PendingCompatPrompt = QmHudNotifications::ESoloPrompt::None;
		if(pAnalysisResult != nullptr)
			*pAnalysisResult = Analysis;
		if(pDecisionResult != nullptr)
			*pDecisionResult = Decision;
		return Decision.m_QueueNotification;
	}

	bool QueueEcho(const char *pMessage, unsigned EchoColor, bool ForceVisible = false)
	{
		if(!g_Config.m_QmHudNotificationsEnabled || !g_Config.m_QmHudNotificationsEcho)
			return false;
		if(pMessage == nullptr || pMessage[0] == '\0')
			return false;
		// 聊天 Echo 入口之外还有按键/保护提示直接入队，这里统一执行禅模式隐藏，避免绕过 HideEcho。
		if(!ForceVisible && GetQmFocusModeDecisions().m_HideEchoMessages)
			return false;

		// 队列里只保存已经解析好的文本和颜色，渲染阶段不再依赖后续配置状态。
		return QmHudNotifications::TryDelivery([&] {
			const QmHudNotifications::SEchoNotificationPayload Payload = QmHudNotifications::BuildEchoNotificationPayload(pMessage, EchoColor);
			return Queue(EKind::Echo, Payload.m_aText, Payload.m_Color, true);
		});
	}
	bool HandleServerChat(const char *pMessage, const QmHudNotifications::SServerMessageRouteConfig &RouteConfig, QmHudNotifications::SServerMessageAnalysis *pAnalysisResult = nullptr)
	{
		if(pAnalysisResult != nullptr)
			*pAnalysisResult = {};
		return QmHudNotifications::TryDelivery([&] {
			// 入队失败不能消费兼容提示；未接管的普通分析仍保留原来的清理规则。
			auto PendingPrompt = m_PendingCompatPrompt;
			auto PendingUntil = m_PendingCompatUntil;
			QmHudNotifications::SServerMessageAnalysis Analysis;
			QmHudNotifications::SServerMessageEntryDecision Decision;
			const bool ShouldQueue = HandleServerChatCoreForTests(PendingPrompt, PendingUntil, pMessage, RouteConfig, &Analysis, &Decision);
			if(pAnalysisResult != nullptr)
				*pAnalysisResult = Analysis;
			// 禅模式按类别隐藏服务器提示：与聊天框过滤共用同一判定，被隐藏的消息不再进入通知栏，
			// 避免聊天行已隐藏但通知栏仍弹出公告或通关成绩提示。
			const SQmFocusModeDecisions Focus = GetQmFocusModeDecisions();
			const bool IsBasicInfo = Analysis.m_Class == QmHudNotifications::EServerMessageClass::BasicInfo;
			const bool FocusHidden = Analysis.m_Class != QmHudNotifications::EServerMessageClass::None &&
						 ShouldHideFocusServerNotification(Focus.m_HideSystemInfoMessages, Focus.m_HideSystemPromptMessages, IsBasicInfo);
			if(!ShouldQueue || FocusHidden)
			{
				m_PendingCompatPrompt = PendingPrompt;
				m_PendingCompatUntil = PendingUntil;
				return false;
			}
			bool Queued = false;
			if(Analysis.m_Route == QmHudNotifications::EServerMessageRoute::Solo)
				Queued = QueueSolo(Analysis.m_SoloPrompt);
			else if(Decision.m_UseFallbackNotification)
				Queued = Queue(EKind::System, Localize(pMessage), 0, false, IsBasicInfo);
			else if(Analysis.m_aLocalizedText[0] != '\0')
				Queued = Queue(EKind::System, Analysis.m_aLocalizedText, 0, false, IsBasicInfo);
			if(Queued)
			{
				m_PendingCompatPrompt = PendingPrompt;
				m_PendingCompatUntil = PendingUntil;
			}
			return Queued;
		});
	}

	bool HandleServerChat(const char *pMessage, bool RouteSystemMessages, QmHudNotifications::SServerMessageAnalysis *pAnalysisResult = nullptr)
	{
		// 与界面开关保持同源：分类过滤、基础信息与帮助消息等开关必须实际参与入队判定。
		QmHudNotifications::SServerMessageRouteConfig RouteConfig = CurrentRouteConfig();
		RouteConfig.m_RouteSystemMessages = RouteSystemMessages;
		return HandleServerChat(pMessage, RouteConfig, pAnalysisResult);
	}
	// 这些测试接口只暴露入口级副作用，避免测试重新退回 helper 层，确保能直接验证 HandleServerChat 的真实行为。
	int NotificationCountForTests() const
	{
		return (int)m_vNotifications.size();
	}
	const char *LastNotificationTextForTests() const
	{
		return m_vNotifications.empty() ? "" : m_vNotifications.back().m_aText;
	}
	int LastNotificationRepeatCountForTests() const
	{
		return m_vNotifications.empty() ? 0 : m_vNotifications.back().m_RepeatCount;
	}
	const char *LastNotificationRepeatTextForTests() const
	{
		return m_vNotifications.empty() ? "" : m_vNotifications.back().m_aRepeatText;
	}
	QmHudNotifications::ESoloPrompt PendingCompatPromptForTests() const
	{
		return m_PendingCompatPrompt;
	}
	void SetPendingCompatPromptForTests(QmHudNotifications::ESoloPrompt Prompt, int64_t PendingUntil)
	{
		m_PendingCompatPrompt = Prompt;
		m_PendingCompatUntil = PendingUntil;
	}
	bool ShouldSuppressServerChat(const char *pMessage);

protected:
	bool PrepareNotifications(int64_t Now)
	{
		if(!g_Config.m_QmHudNotificationsEnabled)
			m_vNotifications.clear();

		const int HoldMs = QmHudNotifications::ClampHoldMs(g_Config.m_QmHudNotificationsHoldMs);
		const int64_t Lifetime = (int64_t)(HoldMs + 2 * QmHudNotifications::ANIMATION_MS) * time_freq() / 1000;
		while(!m_vNotifications.empty() && Now > m_vNotifications.front().m_StartTime && Now - m_vNotifications.front().m_StartTime > Lifetime)
			m_vNotifications.pop_front();
		if(m_HudEditorPreview || !m_vNotifications.empty())
			return true;
		SetRenderActive(false);
		return false;
	}

private:
	using EKind = QmHudNotifications::ENotificationKind;
	using SNotification = QmHudNotifications::SNotification;

	struct SFrame;

	QmHudNotifications::CNotificationQueue m_vNotifications;
	bool m_HudEditorPreview = false;
	bool m_HasLastSolo = false;
	bool m_LastSolo = false;
	QmHudNotifications::ESoloPrompt m_PendingCompatPrompt = QmHudNotifications::ESoloPrompt::None;
	int64_t m_PendingCompatUntil = 0;

	static QmHudNotifications::SServerMessageRouteConfig CurrentRouteConfig()
	{
		QmHudNotifications::SServerMessageRouteConfig Config;
		Config.m_RouteSystemMessages = g_Config.m_QmHudNotificationsEnabled != 0 && g_Config.m_QmHudNotificationsSystem != 0;
		Config.m_ShowBasicInfo = g_Config.m_QmHudNotificationsShowBasicInfo != 0;
		Config.m_ShowHelpInfo = g_Config.m_QmHudNotificationsShowHelpInfo != 0;
		Config.m_ShowPrompts = g_Config.m_QmHudNotificationsShowPrompts != 0;
		Config.m_ShowUnknown = g_Config.m_QmHudNotificationsShowUnknown != 0;
		return Config;
	}

	CUIRect MeasureVisibleRect(const CUIRect &BaseRect, SFrame &Frame, QmHudNotifications::EHorizontalFlow Flow);

	bool Queue(EKind Kind, const char *pText, unsigned EchoColor = 0, bool HasEchoColor = false, bool IsBasicInfo = false)
	{
		const bool Queued = m_vNotifications.Queue(Kind, pText, EchoColor, HasEchoColor, g_Config.m_QmHudNotificationsMaxVisible, time_get(), [](char *pCandidate) { QmStreamerWordFilter::Filter(pCandidate, g_Config.m_QmStreamerFilterWords != 0); }, IsBasicInfo);
		if(Queued)
			SetRenderActive(true);
		return Queued;
	}

	bool QueueSolo(QmHudNotifications::ESoloPrompt Prompt)
	{
		if(Prompt == QmHudNotifications::ESoloPrompt::Enter)
			return Queue(EKind::SoloEnter, Localize("You are now in a solo part"));
		if(Prompt == QmHudNotifications::ESoloPrompt::Leave)
			return Queue(EKind::SoloLeave, Localize("You are now out of the solo part"));
		return false;
	}

	bool LocalSoloState(bool &Solo) const;
	void RenderNotifications(const CUIRect &BaseRect, const CUIRect &VisibleRect, SFrame &Frame, bool StableEditorGeometry, QmHudNotifications::EHorizontalFlow Flow);
};

#endif
