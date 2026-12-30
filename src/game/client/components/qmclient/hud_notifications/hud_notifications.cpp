// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include "hud_notifications.h"

#include <base/color.h>
#include <base/system.h>

#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/components/hud_editor.h>
#include <game/client/components/qmclient/demo_display.h>
#include <game/client/gameclient.h>
#include <game/client/ui.h>
#include <game/localization.h>

#include <algorithm>
#include <cmath>

namespace
{
	float SmoothStep(float t)
	{
		t = std::clamp(t, 0.0f, 1.0f);
		return t * t * (3.0f - 2.0f * t);
	}

	ColorRGBA ApplyAlpha(ColorRGBA Color, float Alpha)
	{
		Color.a *= std::clamp(Alpha, 0.0f, 1.0f);
		return Color;
	}

	struct SNotificationTextLayout
	{
		STextBoundingBox m_TextBox;
		STextBoundingBox m_RepeatTextBox;
		float m_TextWrapWidth = 1.0f;
		float m_RepeatGap = 0.0f;
		float m_BoxWidth = 0.0f;
		float m_BoxHeight = 0.0f;
	};

	SNotificationTextLayout MeasureNotificationText(ITextRender *pTextRender, const QmHudNotifications::SNotification &Notification, float BaseWidth, float FontSize, float PaddingX, float PaddingY, float MinBoxWidth)
	{
		const float TextMaxWidth = std::max(1.0f, BaseWidth - PaddingX * 2.0f);
		const bool HasRepeatText = Notification.m_aRepeatText[0] != '\0';
		const float RepeatGap = HasRepeatText ? 4.0f * QmHudNotifications::SmallTextScale(FontSize) : 0.0f;
		const STextBoundingBox RepeatTextBox = HasRepeatText ? pTextRender->TextBoundingBox(FontSize, Notification.m_aRepeatText, -1, TextMaxWidth) : STextBoundingBox{};
		const float TextWrapWidth = std::max(1.0f, TextMaxWidth - (HasRepeatText ? RepeatGap + RepeatTextBox.m_W : 0.0f));
		const STextBoundingBox TextBox = pTextRender->TextBoundingBox(FontSize, Notification.m_aText, -1, TextWrapWidth);
		const float NaturalBoxW = std::max(MinBoxWidth, TextBox.m_W + RepeatGap + RepeatTextBox.m_W + PaddingX * 2.0f);
		return {TextBox, RepeatTextBox, TextWrapWidth, RepeatGap,
			std::min(BaseWidth, NaturalBoxW),
			std::max(FontSize + PaddingY * 2.0f, TextBox.m_H + PaddingY * 2.0f)};
	}
} // namespace

int CQmHudNotifications::BuildVisibleNotificationList(bool PreviewContent, const SNotification *(&apVisible)[8], SNotification &PreviewNotification, const SQmFocusModeDecisions &Focus)
{
	int NumVisible = 0;
	if(PreviewContent)
	{
		PreviewNotification.m_Kind = EKind::SoloEnter;
		str_copy(PreviewNotification.m_aText, Localize("You are now in a solo part"));
		PreviewNotification.m_StartTime = time_get();
		apVisible[NumVisible++] = &PreviewNotification;
	}
	else
	{
		const int MaxVisible = QmHudNotifications::ClampVisibleCount(g_Config.m_QmHudNotificationsMaxVisible);
		for(int SourceIndex = (int)m_vNotifications.size() - 1; SourceIndex >= 0 && NumVisible < MaxVisible; --SourceIndex)
		{
			SNotification &Notification = m_vNotifications[SourceIndex];
			if(QmHudNotifications::ShouldHideNotificationForFocus(Notification.m_Kind, Notification.m_IsBasicInfo, Focus))
				continue;
			if(CQmIslandMessages::PrivateMode() && CQmIslandMessages::IsSaveCodeLine(Notification.m_aCollapseText, Notification.m_Kind == EKind::System))
				str_copy(Notification.m_aText, Localize("Save details hidden"));
			QmStreamerWordFilter::Filter(Notification.m_aText, g_Config.m_QmStreamerFilterWords != 0);
			apVisible[NumVisible++] = &Notification;
		}
	}
	return NumVisible;
}

CUIRect CQmHudNotifications::MeasureVisibleRect(const CUIRect &BaseRect, bool PreviewContent, QmHudNotifications::EHorizontalFlow Flow, bool StableEditorGeometry, const SQmFocusModeDecisions &Focus)
{
	const float FontSize = (float)QmHudNotifications::ClampTextSize(g_Config.m_QmHudNotificationsTextSize);
	const float PaddingX = QmHudNotifications::PaddingX(FontSize);
	const float PaddingY = QmHudNotifications::PaddingY(FontSize);
	const float MinBoxWidth = QmHudNotifications::MinBoxWidth(FontSize);
	const float Gap = 4.0f * QmHudNotifications::SmallTextScale(FontSize);
	(void)StableEditorGeometry;

	SNotification PreviewNotification;
	const SNotification *apVisible[8] = {};
	const int NumVisible = BuildVisibleNotificationList(PreviewContent, apVisible, PreviewNotification, Focus);
	if(NumVisible == 0)
		return {BaseRect.x, BaseRect.y, 0.0f, 0.0f};

	float MaxWidth = 0.0f;
	float UsedHeight = 0.0f;
	for(int i = 0; i < NumVisible; ++i)
	{
		const SNotificationTextLayout Layout = MeasureNotificationText(TextRender(), *apVisible[i], BaseRect.w, FontSize, PaddingX, PaddingY, MinBoxWidth);
		MaxWidth = std::max(MaxWidth, Layout.m_BoxWidth);
		UsedHeight += Layout.m_BoxHeight + (i + 1 < NumVisible ? Gap : 0.0f);
	}

	return QmHudNotifications::NotificationVisibleRect(BaseRect, MaxWidth, UsedHeight, Flow);
}

CQmHudNotifications::SEditorPreviewMetrics CQmHudNotifications::MeasureEditorPreviewMetrics(const CUIRect &BaseRect)
{
	const float FontSize = (float)QmHudNotifications::ClampTextSize(g_Config.m_QmHudNotificationsTextSize);
	const float PaddingX = QmHudNotifications::PaddingX(FontSize);
	const float PaddingY = QmHudNotifications::PaddingY(FontSize);
	const float MinBoxWidth = QmHudNotifications::MinBoxWidth(FontSize);
	const float Gap = 4.0f * QmHudNotifications::SmallTextScale(FontSize);
	const float TextMaxWidth = std::max(1.0f, BaseRect.w - PaddingX * 2.0f);
	const int PreviewCount = QmHudNotifications::ClampVisibleCount(g_Config.m_QmHudNotificationsMaxVisible);

	SNotification PreviewNotification;
	const SNotification *apVisible[8] = {};
	const SQmFocusModeDecisions PreviewFocus;
	const int NumVisible = BuildVisibleNotificationList(true, apVisible, PreviewNotification, PreviewFocus);
	if(NumVisible == 0)
		return {};

	const STextBoundingBox TextBox = TextRender()->TextBoundingBox(FontSize, apVisible[0]->m_aText, -1, TextMaxWidth);
	const float BoxW = std::min(BaseRect.w, std::max(MinBoxWidth, TextBox.m_W + PaddingX * 2.0f));
	const float BoxH = std::max(FontSize + PaddingY * 2.0f, TextBox.m_H + PaddingY * 2.0f);
	return {BoxW, BoxH, Gap, PreviewCount, true};
}

CUIRect CQmHudNotifications::MeasureEditorPreviewRect(const CUIRect &BaseRect, QmHudNotifications::EHorizontalFlow Flow)
{
	const SEditorPreviewMetrics Metrics = MeasureEditorPreviewMetrics(BaseRect);
	if(!Metrics.m_Valid)
		return {BaseRect.x, BaseRect.y, 0.0f, 0.0f};
	return QmHudNotifications::EditorPreviewVisibleRect(BaseRect, Metrics.m_BoxWidth, Metrics.m_BoxHeight, Metrics.m_Gap, Metrics.m_VisibleCount, Flow);
}

CUIRect CQmHudNotifications::MeasureEditorPreviewDragRect(const CUIRect &BaseRect)
{
	const SEditorPreviewMetrics Metrics = MeasureEditorPreviewMetrics(BaseRect);
	if(!Metrics.m_Valid)
		return {BaseRect.x, BaseRect.y, 0.0f, 0.0f};
	return QmHudNotifications::EditorPreviewDragRect(BaseRect, Metrics.m_BoxWidth, Metrics.m_BoxHeight, Metrics.m_Gap, Metrics.m_VisibleCount);
}

void CQmHudNotifications::OnReset()
{
	m_vNotifications.clear();
	m_HasLastSolo = false;
	m_LastSolo = false;
	m_PendingCompatPrompt = QmHudNotifications::ESoloPrompt::None;
	m_PendingCompatUntil = 0;
}

void CQmHudNotifications::OnRelease()
{
	OnReset();
}

void CQmHudNotifications::OnNewSnapshot()
{
	bool Solo = false;
	if(!LocalSoloState(Solo))
	{
		m_HasLastSolo = false;
		return;
	}

	if(!m_HasLastSolo)
	{
		m_HasLastSolo = true;
		m_LastSolo = Solo;
		return;
	}

	if(Solo == m_LastSolo)
		return;

	// 兼容自定义服务器的单人区域提示固定开启：状态变化后短窗口内匹配对应文本。
	m_PendingCompatPrompt = Solo ? QmHudNotifications::ESoloPrompt::Enter : QmHudNotifications::ESoloPrompt::Leave;
	m_PendingCompatUntil = time_get() + time_freq() / 2;
	m_LastSolo = Solo;
}

void CQmHudNotifications::OnRender()
{
	const bool HudEditorPreview = GameClient()->m_HudEditor.IsActive();
	if(!g_Config.m_QmHudNotificationsEnabled)
	{
		// 总开关关闭后旧通知不再有展示语境，编辑器预览只保留占位内容。
		m_vNotifications.clear();
		if(!HudEditorPreview)
			return;
	}
	if(!HudEditorPreview && Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;
	// 合影超采样静帧：通知内容来自聊天，抓帧那一帧同样不进成片。
	if(!HudEditorPreview && Client()->PoseCaptureActive())
		return;

	const int HoldMs = QmHudNotifications::ClampHoldMs(g_Config.m_QmHudNotificationsHoldMs);
	const int AnimMs = QmHudNotifications::ANIMATION_MS;
	const int64_t Now = time_get();
	const int64_t Lifetime = (int64_t)(HoldMs + 2 * AnimMs) * time_freq() / 1000;
	while(!m_vNotifications.empty() && Now - m_vNotifications.front().m_StartTime > Lifetime)
		m_vNotifications.pop_front();
	// 过期清理先完成，编辑器最后一条到期当帧仍应回落到占位预览。
	const bool PreviewContent = HudEditorPreview && m_vNotifications.empty();
	if(!HudEditorPreview && m_vNotifications.empty())
		return;
#if defined(CONF_VIDEORECORDER)
	// 通知内容来自聊天消息（被路由成通知的聊天行会被抑制），因此普通录制跟随 cl_video_showchat，
	// 纯回放跟随回放聊天显示配置，避免出现「聊天被抑制但通知又不录」的丢消息。
	// 在线 Rank 1 查看模式的聊天仍来自实时服务器，不能按回放配置判定。
	if(!HudEditorPreview && IVideo::Current() && !qm_demo_display::Resolve(g_Config, Client()->State() == IClient::STATE_DEMOPLAYBACK, true).m_Chat)
		return;
#endif
	// HUD 编辑器预览豁免禅模式过滤；实时游戏下隐藏已入队的对应类别通知。
	SQmFocusModeDecisions Focus;
	if(!HudEditorPreview)
		Focus = GetQmFocusModeDecisions();

	const float Height = 300.0f;
	const float Width = Height * Graphics()->ScreenAspect();
	float SavedScreenX0 = 0.0f;
	float SavedScreenY0 = 0.0f;
	float SavedScreenX1 = 0.0f;
	float SavedScreenY1 = 0.0f;
	Graphics()->GetScreen(&SavedScreenX0, &SavedScreenY0, &SavedScreenX1, &SavedScreenY1);
	Graphics()->MapScreen(0.0f, 0.0f, Width, Height);

	CUIRect DefaultRect;
	DefaultRect.w = 172.0f;
	DefaultRect.h = 68.0f;
	DefaultRect.x = Width - DefaultRect.w - 8.0f;
	DefaultRect.y = 96.0f;

	const CUIRect AnchorRect = MeasureEditorPreviewDragRect(DefaultRect);
	const QmHudEditor::SEdgeMargin Margin = QmHudEditor::SEdgeMargin::Uniform((float)std::clamp(g_Config.m_QmHudNotificationsEdgeMargin, 0, 32));
	const auto PreviewScope = GameClient()->m_HudEditor.PreviewTransform(EHudEditorElement::HudNotifications, AnchorRect, AnchorRect, Margin);
	auto Flow = QmHudNotifications::ResolveHorizontalFlow(
		PreviewScope.m_AnchoredLeft,
		PreviewScope.m_AnchoredRight,
		PreviewScope.m_VisibleRect.x + PreviewScope.m_VisibleRect.w * 0.5f,
		Width * 0.5f);
	CUIRect RenderAnchorRect = QmHudEditor::ApplyEdgeMargin(
		AnchorRect,
		Margin,
		PreviewScope.m_AnchoredLeft,
		PreviewScope.m_AnchoredRight,
		PreviewScope.m_AnchoredTop,
		PreviewScope.m_AnchoredBottom);
	CUIRect RenderBaseRect = QmHudNotifications::EditorPreviewRenderBaseRect(RenderAnchorRect, DefaultRect.w, Flow);
	CUIRect ReportedVisibleRect = MeasureVisibleRect(RenderBaseRect, PreviewContent, Flow, HudEditorPreview, Focus);
	if(ReportedVisibleRect.w <= 0.0f || ReportedVisibleRect.h <= 0.0f)
		ReportedVisibleRect = AnchorRect;
	const auto VisiblePreviewScope = GameClient()->m_HudEditor.PreviewTransform(EHudEditorElement::HudNotifications, AnchorRect, ReportedVisibleRect, Margin);
	const auto VisibleFlow = QmHudNotifications::ResolveHorizontalFlow(
		VisiblePreviewScope.m_AnchoredLeft,
		VisiblePreviewScope.m_AnchoredRight,
		VisiblePreviewScope.m_VisibleRect.x + VisiblePreviewScope.m_VisibleRect.w * 0.5f,
		Width * 0.5f);
	Flow = VisibleFlow;
	RenderAnchorRect = QmHudEditor::ApplyEdgeMargin(
		AnchorRect,
		Margin,
		VisiblePreviewScope.m_AnchoredLeft,
		VisiblePreviewScope.m_AnchoredRight,
		VisiblePreviewScope.m_AnchoredTop,
		VisiblePreviewScope.m_AnchoredBottom);
	RenderBaseRect = QmHudNotifications::EditorPreviewRenderBaseRect(RenderAnchorRect, DefaultRect.w, Flow);
	ReportedVisibleRect = MeasureVisibleRect(RenderBaseRect, PreviewContent, Flow, HudEditorPreview, Focus);
	if(ReportedVisibleRect.w <= 0.0f || ReportedVisibleRect.h <= 0.0f)
		ReportedVisibleRect = RenderAnchorRect;
	const auto HudEditorScope = GameClient()->m_HudEditor.BeginTransform(EHudEditorElement::HudNotifications, AnchorRect, ReportedVisibleRect, Margin);
	RenderNotifications(RenderBaseRect, ReportedVisibleRect, PreviewContent, HudEditorPreview, Flow, Focus);
	GameClient()->m_HudEditor.EndTransform(HudEditorScope);
	Graphics()->MapScreen(SavedScreenX0, SavedScreenY0, SavedScreenX1, SavedScreenY1);
}

bool CQmHudNotifications::ShouldSuppressServerChat(const char *pMessage)
{
	return HandleServerChat(pMessage, CurrentRouteConfig());
}

bool CQmHudNotifications::LocalSoloState(bool &Solo) const
{
	const int LocalId = GameClient()->m_Snap.m_LocalClientId;
	if(LocalId < 0 || LocalId >= MAX_CLIENTS)
		return false;
	if(!GameClient()->m_aClients[LocalId].m_Active)
		return false;
	Solo = GameClient()->m_aClients[LocalId].m_Solo;
	return true;
}

void CQmHudNotifications::RenderNotifications(const CUIRect &BaseRect, const CUIRect &VisibleRect, bool PreviewContent, bool StableEditorGeometry, QmHudNotifications::EHorizontalFlow Flow, const SQmFocusModeDecisions &Focus)
{
	const int HoldMs = QmHudNotifications::ClampHoldMs(g_Config.m_QmHudNotificationsHoldMs);
	const int AnimMs = QmHudNotifications::ANIMATION_MS;
	const int AnimType = std::clamp(g_Config.m_QmHudNotificationsAnimType, 0, 2);
	const float FontSize = (float)QmHudNotifications::ClampTextSize(g_Config.m_QmHudNotificationsTextSize);
	const float PaddingX = QmHudNotifications::PaddingX(FontSize);
	const float PaddingY = QmHudNotifications::PaddingY(FontSize);
	const float MinBoxWidth = QmHudNotifications::MinBoxWidth(FontSize);
	const float Gap = 4.0f * QmHudNotifications::SmallTextScale(FontSize);
	const float TextMaxWidth = std::max(1.0f, BaseRect.w - PaddingX * 2.0f);
	const int64_t Now = time_get();

	SNotification PreviewNotification;
	const SNotification *apVisible[8] = {};
	const int NumVisible = BuildVisibleNotificationList(PreviewContent, apVisible, PreviewNotification, Focus);

	if(NumVisible == 0)
		return;

	ColorRGBA BgColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmHudNotificationsBgColor, true));
	float Y = BaseRect.y;

	for(int i = 0; i < NumVisible; ++i)
	{
		const SNotification &Notification = *apVisible[i];
		const int ElapsedMs = (PreviewContent || StableEditorGeometry) ? AnimMs : (int)((Now - Notification.m_StartTime) * 1000 / time_freq());
		float Alpha = 1.0f;
		float OffsetX = 0.0f;
		if(!StableEditorGeometry && AnimType != 2 && AnimMs > 0)
		{
			if(ElapsedMs < AnimMs)
				Alpha = SmoothStep(ElapsedMs / (float)AnimMs);
			else if(ElapsedMs > AnimMs + HoldMs)
				Alpha = 1.0f - SmoothStep((ElapsedMs - AnimMs - HoldMs) / (float)AnimMs);
			if(AnimType == 0)
				OffsetX = (1.0f - Alpha) * 14.0f * QmHudNotifications::SmallTextScale(FontSize);
		}

		const SNotificationTextLayout Layout = MeasureNotificationText(TextRender(), Notification, BaseRect.w, FontSize, PaddingX, PaddingY, MinBoxWidth);
		const STextBoundingBox &TextBox = Layout.m_TextBox;
		const bool HasRepeatText = Notification.m_aRepeatText[0] != '\0';
		const float RepeatGap = Layout.m_RepeatGap;
		const float BoxW = Layout.m_BoxWidth;
		const float BoxH = Layout.m_BoxHeight;

		// onetake Reflow 顺滑续接：位置变动时平滑吸附到目标 Y，消除列表项消除时的硬跳（帧率无关阻尼）
		float RenderY = Y;
		if(!PreviewContent && !StableEditorGeometry)
		{
			SNotification *pMutable = const_cast<SNotification *>(apVisible[i]);
			if(pMutable->m_VisualY < 0.0f)
				pMutable->m_VisualY = Y;
			else
			{
				const float Dt = std::clamp(Client()->RenderFrameTime(), 0.001f, 0.1f);
				const float Blend = 1.0f - std::exp(-15.0f * Dt);
				pMutable->m_VisualY = pMutable->m_VisualY + (Y - pMutable->m_VisualY) * Blend;
				if(std::fabs(Y - pMutable->m_VisualY) < 0.2f)
					pMutable->m_VisualY = Y;
			}
			RenderY = pMutable->m_VisualY;
		}

		CUIRect Box = {QmHudNotifications::NotificationBoxX(BaseRect, BoxW, Flow, OffsetX), RenderY, BoxW, BoxH};
		const float CornerRadius = std::min(6.0f, BoxH / 2.0f);
		{
			// 通知条和灵动岛/聊天 HUD 一样带背景模糊；作用域只包住本次底板，
			// CUIRect::Draw 在颜色半透明时自动提交模糊层。模糊层必须跟通知条同 Alpha 淡出，
			// 否则淡出时底板已透明、模糊底板仍保持全强度，看起来颜色叠层和边缘发白。
			const CUiScopedGaussianBlur Blur(Ui(), Alpha);
			Box.Draw(ApplyAlpha(BgColor, Alpha), IGraphics::CORNER_ALL, CornerRadius);
		}

		const QmHudNotifications::ETextSource TextSource = Notification.m_Kind == EKind::Echo ? QmHudNotifications::ETextSource::Echo : QmHudNotifications::ETextSource::System;
		const unsigned EchoColor = Notification.m_HasEchoColor ? Notification.m_EchoColor : g_Config.m_ClMessageClientColor;
		const QmHudNotifications::STextColorConfig TextColorConfig = QmHudNotifications::TextColorConfig(TextSource, g_Config.m_ClMessageSystemColor, EchoColor);
		const ColorRGBA TextColor = color_cast<ColorRGBA>(ColorHSLA(TextColorConfig.m_Color, TextColorConfig.m_HasAlpha));
		TextRender()->TextColor(ApplyAlpha(TextColor, Alpha));
		TextRender()->Text(Box.x + PaddingX, Box.y + PaddingY, FontSize, Notification.m_aText, Layout.m_TextWrapWidth);
		if(HasRepeatText)
		{
			const int RepeatElapsedMs = Notification.m_RepeatAnimTime > 0 ? (int)((Now - Notification.m_RepeatAnimTime) * 1000 / time_freq()) : AnimMs;
			float RepeatScale = QmHudNotifications::RepeatCountElasticScale(AnimMs > 0 ? RepeatElapsedMs / (float)AnimMs : 1.0f);
			const float RepeatX = Box.x + PaddingX + TextBox.m_W + RepeatGap;
			TextRender()->Text(RepeatX, Box.y + PaddingY, FontSize * RepeatScale, Notification.m_aRepeatText, TextMaxWidth);
		}

		Y += BoxH + Gap;
	}

	TextRender()->TextColor(TextRender()->DefaultTextColor());
	GameClient()->m_HudEditor.UpdateVisibleRect(EHudEditorElement::HudNotifications, VisibleRect);
}
