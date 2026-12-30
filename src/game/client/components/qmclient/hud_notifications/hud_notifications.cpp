// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include "hud_notifications.h"

#include <base/color.h>
#include <base/system.h>

#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <game/client/components/hud_editor.h>
#include <game/client/components/qmclient/demo_display.h>
#include <game/client/gameclient.h>
#include <game/client/ui.h>
#include <game/localization.h>

#include <algorithm>
#include <array>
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
} // namespace

// 两次定位和最后一次绘制借用同一组队列槽。HUD 编辑器可能在中途改变投影，
// 因此测量结果只在当前帧、相同屏幕映射和字体状态下复用。
struct CQmHudNotifications::SFrame
{
	struct SRow
	{
		SNotification *m_pNotification = nullptr;
		STextBoundingBox m_TextBox{};
		uint64_t m_AtlasRevision = 0;
		bool m_Measured = false;
	};
	const float m_FontSize = (float)QmHudNotifications::ClampTextSize(g_Config.m_QmHudNotificationsTextSize);
	const float m_PaddingX = QmHudNotifications::PaddingX(m_FontSize);
	const float m_PaddingY = QmHudNotifications::PaddingY(m_FontSize);
	const float m_MinBoxWidth = QmHudNotifications::MinBoxWidth(m_FontSize);
	const float m_Gap = 4.0f * QmHudNotifications::SmallTextScale(m_FontSize);
	const int m_MaxVisible = QmHudNotifications::ClampVisibleCount(g_Config.m_QmHudNotificationsMaxVisible);
	SNotification m_Preview;
	const bool m_PreviewContent;
	std::array<SRow, QmHudNotifications::MAX_NOTIFICATIONS> m_aRows{};
	int m_Count = 0;
	float m_TextMaxWidth = 0.0f;
	STextContainerLayout m_Layout{};
	std::array<float, 4> m_aScreen{};
	QmHudNotifications::SDisplayContext m_Display{};

	SFrame(QmHudNotifications::CNotificationQueue &Queue, bool PreviewContent, const SQmFocusModeDecisions &Focus) :
		m_PreviewContent(PreviewContent)
	{
		m_Preview.m_Kind = EKind::SoloEnter;
		str_copy(m_Preview.m_aText, Localize("You are now in a solo part"));
		if(PreviewContent)
		{
			m_aRows[m_Count++].m_pNotification = &m_Preview;
			return;
		}
		for(int Index = (int)Queue.size() - 1; Index >= 0 && m_Count < m_MaxVisible; --Index)
		{
			auto &Notification = Queue[Index];
			if(!QmHudNotifications::ShouldHideNotificationForFocus(Notification.m_Kind, Notification.m_IsBasicInfo, Focus))
				m_aRows[m_Count++].m_pNotification = &Notification;
		}
	}
	SFrame(const SFrame &) = delete;
	SFrame &operator=(const SFrame &) = delete;

	float TextWidthLimit(float Width) const { return std::max(1.0f, Width - m_PaddingX * 2.0f); }
	float BoxHeight(const STextBoundingBox &Box) const { return std::max(m_FontSize + m_PaddingY * 2.0f, Box.m_H + m_PaddingY * 2.0f); }
	float ReportedWidth(const STextBoundingBox &Box, float Width) const { return std::min(Width, std::max(m_MinBoxWidth, Box.m_W + m_PaddingX * 2.0f)); }

	void BeginPass(const IGraphics &Graphics, const ITextRender &Text, float Width)
	{
		const float TextMaxWidth = TextWidthLimit(Width);
		const auto Layout = Text.GetTextContainerLayout();
		std::array<float, 4> aScreen;
		Graphics.GetScreen(&aScreen[0], &aScreen[1], &aScreen[2], &aScreen[3]);
		if(TextMaxWidth != m_TextMaxWidth || Layout != m_Layout || aScreen != m_aScreen)
		{
			m_TextMaxWidth = TextMaxWidth;
			m_Layout = Layout;
			m_aScreen = aScreen;
			for(int i = 0; i < m_Count; ++i)
				m_aRows[i].m_Measured = false;
		}
		if(!m_PreviewContent && m_Count)
		{
			const bool Filter = g_Config.m_QmStreamerFilterWords != 0;
			m_Display = {g_Localization.Revision(), Filter ? QmStreamerWordFilter::Revision() : 0, CQmIslandMessages::PrivateMode(), Filter};
		}
	}

	const STextBoundingBox &Measure(ITextRender &Text, int Index)
	{
		auto &Row = m_aRows[Index];
		auto &Notification = *Row.m_pNotification;
		if(!m_PreviewContent && Notification.PrepareDisplay(m_Display, [](const char *pRaw, bool Server) {
			   return CQmIslandMessages::IsSaveCodeLine(pRaw, Server) ? Localize("Save details hidden") : nullptr;
		   }, [](char *pText) { return QmStreamerWordFilter::Filter(pText, true); }))
			Row.m_Measured = false;
		const uint64_t Revision = Text.GlyphAtlasRevision();
		if(!Row.m_Measured || Row.m_AtlasRevision != Revision)
		{
			Row.m_TextBox = Text.TextBoundingBox(m_FontSize, Notification.m_aText, -1, m_TextMaxWidth);
			Row.m_AtlasRevision = Revision;
			Row.m_Measured = true;
		}
		return Row.m_TextBox;
	}

	CUIRect EditorAnchor(const IGraphics &Graphics, ITextRender &Text, const CUIRect &BaseRect)
	{
		if(m_PreviewContent)
			BeginPass(Graphics, Text, BaseRect.w);
		const auto Box = m_PreviewContent ? Measure(Text, 0) : Text.TextBoundingBox(m_FontSize, m_Preview.m_aText, -1, TextWidthLimit(BaseRect.w));
		return QmHudNotifications::EditorPreviewDragRect(BaseRect, ReportedWidth(Box, BaseRect.w), BoxHeight(Box), m_Gap, m_MaxVisible);
	}
};

CUIRect CQmHudNotifications::MeasureVisibleRect(const CUIRect &BaseRect, SFrame &Frame, QmHudNotifications::EHorizontalFlow Flow)
{
	if(Frame.m_Count == 0)
		return {BaseRect.x, BaseRect.y, 0.0f, 0.0f};

	Frame.BeginPass(*Graphics(), *TextRender(), BaseRect.w);
	float MaxWidth = 0.0f;
	float UsedHeight = 0.0f;
	for(int i = 0; i < Frame.m_Count; ++i)
	{
		const auto &TextBox = Frame.Measure(*TextRender(), i);
		// 与原编辑器占位一致，重复计数只参与最终绘制的框宽。
		MaxWidth = std::max(MaxWidth, Frame.ReportedWidth(TextBox, BaseRect.w));
		UsedHeight += Frame.BoxHeight(TextBox) + (i + 1 < Frame.m_Count ? Frame.m_Gap : 0.0f);
	}
	return QmHudNotifications::NotificationVisibleRect(BaseRect, MaxWidth, UsedHeight, Flow);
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
	if(!g_Config.m_QmHudNotificationsEnabled && !HudEditorPreview)
	{
		m_vNotifications.clear();
		return;
	}
	const bool PreviewContent = HudEditorPreview && m_vNotifications.empty();
	if(!HudEditorPreview && m_vNotifications.empty())
		return;
	if(!HudEditorPreview && Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;
	// 合影超采样静帧：通知内容来自聊天，抓帧那一帧同样不进成片。
	if(!HudEditorPreview && Client()->PoseCaptureActive())
		return;
#if defined(CONF_VIDEORECORDER)
	// 通知内容来自聊天消息（被路由成通知的聊天行会被抑制），因此回放/导出跟随回放聊天显示配置，
	// 普通录制跟随 cl_video_showchat，避免出现「聊天被抑制但通知又不录」的丢消息。
	if(!HudEditorPreview && IVideo::Current() && !qm_demo_display::Resolve(g_Config, Client()->State() == IClient::STATE_DEMOPLAYBACK || GameClient()->ReplaySessionStatus().ViewMode(), true).m_Chat)
		return;
#endif

	const int HoldMs = QmHudNotifications::ClampHoldMs(g_Config.m_QmHudNotificationsHoldMs);
	const int AnimMs = QmHudNotifications::ANIMATION_MS;
	const int64_t Now = time_get();
	const int64_t Lifetime = (int64_t)(HoldMs + 2 * AnimMs) * time_freq() / 1000;
	while(!m_vNotifications.empty() && Now - m_vNotifications.front().m_StartTime > Lifetime)
		m_vNotifications.pop_front();
	if(!HudEditorPreview && m_vNotifications.empty())
		return;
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

	SFrame Frame(m_vNotifications, PreviewContent, Focus);
	const CUIRect AnchorRect = Frame.EditorAnchor(*Graphics(), *TextRender(), DefaultRect);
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
	CUIRect ReportedVisibleRect = MeasureVisibleRect(RenderBaseRect, Frame, Flow);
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
	ReportedVisibleRect = MeasureVisibleRect(RenderBaseRect, Frame, Flow);
	if(ReportedVisibleRect.w <= 0.0f || ReportedVisibleRect.h <= 0.0f)
		ReportedVisibleRect = RenderAnchorRect;
	const auto HudEditorScope = GameClient()->m_HudEditor.BeginTransform(EHudEditorElement::HudNotifications, AnchorRect, ReportedVisibleRect, Margin);
	RenderNotifications(RenderBaseRect, ReportedVisibleRect, Frame, HudEditorPreview, Flow);
	GameClient()->m_HudEditor.EndTransform(HudEditorScope);
	Graphics()->MapScreen(SavedScreenX0, SavedScreenY0, SavedScreenX1, SavedScreenY1);
}

bool CQmHudNotifications::QueueEcho(const char *pMessage, unsigned EchoColor)
{
	if(!g_Config.m_QmHudNotificationsEnabled || !g_Config.m_QmHudNotificationsEcho)
		return false;
	if(pMessage == nullptr || pMessage[0] == '\0')
		return false;

	// 队列里只保存已经解析好的文本和颜色，渲染阶段不再依赖后续配置状态。
	return QmHudNotifications::TryDelivery([&] {
		const QmHudNotifications::SEchoNotificationPayload Payload = QmHudNotifications::BuildEchoNotificationPayload(pMessage, EchoColor);
		return Queue(EKind::Echo, Payload.m_aText, Payload.m_Color, true);
	});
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

void CQmHudNotifications::RenderNotifications(const CUIRect &BaseRect, const CUIRect &VisibleRect, SFrame &Frame, bool StableEditorGeometry, QmHudNotifications::EHorizontalFlow Flow)
{
	if(!Frame.m_Count)
		return;
	Frame.BeginPass(*Graphics(), *TextRender(), BaseRect.w);
	const int HoldMs = QmHudNotifications::ClampHoldMs(g_Config.m_QmHudNotificationsHoldMs);
	const int AnimMs = QmHudNotifications::ANIMATION_MS;
	const int AnimType = std::clamp(g_Config.m_QmHudNotificationsAnimType, 0, 2);
	const float FontSize = Frame.m_FontSize;
	const float PaddingX = Frame.m_PaddingX;
	const float PaddingY = Frame.m_PaddingY;
	const float MinBoxWidth = Frame.m_MinBoxWidth;
	const float Gap = Frame.m_Gap;
	const float TextMaxWidth = Frame.m_TextMaxWidth;
	const bool PreviewContent = Frame.m_PreviewContent;
	const int64_t Now = time_get();
	const float Blend = !PreviewContent && !StableEditorGeometry ? 1.0f - std::exp(-15.0f * std::clamp(Client()->RenderFrameTime(), 0.001f, 0.1f)) : 0.0f;

	ColorRGBA BgColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmHudNotificationsBgColor, true));
	float Y = BaseRect.y;

	for(int i = 0; i < Frame.m_Count; ++i)
	{
		SNotification &Notification = *Frame.m_aRows[i].m_pNotification;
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

		const auto &TextBox = Frame.Measure(*TextRender(), i);
		const bool HasRepeatText = Notification.m_aRepeatText[0] != '\0';
		const STextBoundingBox RepeatTextBox = HasRepeatText ? TextRender()->TextBoundingBox(FontSize, Notification.m_aRepeatText, -1, TextMaxWidth) : STextBoundingBox{};
		const float RepeatGap = HasRepeatText ? Gap : 0.0f;
		const float NaturalBoxW = std::max(MinBoxWidth, TextBox.m_W + RepeatGap + RepeatTextBox.m_W + PaddingX * 2.0f);
		const float BoxW = QmHudNotifications::NotificationBoxWidth(BaseRect, NaturalBoxW);
		const float BoxH = Frame.BoxHeight(TextBox);

		// onetake Reflow 顺滑续接：位置变动时平滑吸附到目标 Y，消除列表项消除时的硬跳（帧率无关阻尼）
		float RenderY = Y;
		if(!PreviewContent && !StableEditorGeometry)
		{
			if(Notification.m_VisualY < 0.0f)
				Notification.m_VisualY = Y;
			else
			{
				Notification.m_VisualY = Notification.m_VisualY + (Y - Notification.m_VisualY) * Blend;
				if(std::fabs(Y - Notification.m_VisualY) < 0.2f)
					Notification.m_VisualY = Y;
			}
			RenderY = Notification.m_VisualY;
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
		TextRender()->Text(Box.x + PaddingX, Box.y + PaddingY, FontSize, Notification.m_aText, TextMaxWidth);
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
