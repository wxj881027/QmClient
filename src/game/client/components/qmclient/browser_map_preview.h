#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BROWSER_MAP_PREVIEW_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BROWSER_MAP_PREVIEW_H

#include <base/vmath.h>

#include <game/client/QmUi/UiTokens.h>
#include <game/client/ui.h>

#include <algorithm>
#include <cmath>

// 引擎 Zoom 越大，视野越大；整图适配必须取两个维度的最大比例。
inline float QmBrowserMapPreviewFitZoom(vec2 WorldSize, vec2 BaseView)
{
	WorldSize = vec2(std::max(1.0f, WorldSize.x), std::max(1.0f, WorldSize.y));
	BaseView = vec2(std::max(1.0f, BaseView.x), std::max(1.0f, BaseView.y));
	return std::max(WorldSize.x / BaseView.x, WorldSize.y / BaseView.y);
}

// 相机直接消费引擎的视野尺寸；缩放后重新渲染，避免放大整图缩略纹理。
class CQmBrowserMapPreviewView
{
	vec2 m_WorldSize{1.0f, 1.0f};
	vec2 m_BaseView{1.0f, 1.0f};
	vec2 m_Center{0.5f, 0.5f};
	vec2 m_DragMouse{};
	float m_FitZoom = 1.0f;
	float m_ZoomFactor = 1.0f;
	// 滚轮只改目标值，渲染帧按指数趋近；中心和视野同步插值，
	// 目标中心按锚点反算，因此动画期间鼠标下的世界点保持稳定。
	float m_TargetZoomFactor = 1.0f;
	vec2 m_TargetCenter{0.5f, 0.5f};
	vec2 m_ZoomAnchor{0.5f, 0.5f};
	vec2 m_ZoomAnchorWorld{0.5f, 0.5f};
	bool m_ZoomAnchorActive = false;
	bool m_ZoomAnimating = false;
	bool m_Dragging = false;

	vec2 ClampCenterPoint(vec2 Center) const
	{
		// 允许边缘留白，整图适配时也能拖动；中心不离开地图，避免拖到完全找不到图。
		Center.x = std::clamp(Center.x, 0.0f, m_WorldSize.x);
		Center.y = std::clamp(Center.y, 0.0f, m_WorldSize.y);
		return Center;
	}
	void ClampCenter() { m_Center = ClampCenterPoint(m_Center); }
	float MaxZoomFactor() const { return std::max(64.0f, m_FitZoom / 0.25f); }
	void StopZoomAnimation()
	{
		m_TargetZoomFactor = m_ZoomFactor;
		m_TargetCenter = m_Center;
		m_ZoomAnchorActive = false;
		m_ZoomAnimating = false;
	}

public:
	void FocusStart(vec2 Position)
	{
		m_Center = Position;
		m_ZoomFactor = std::max(1.0f, m_FitZoom);
		StopZoomAnimation();
		ClampCenter();
		EndDrag();
	}

	void Configure(vec2 WorldSize, vec2 BaseView)
	{
		WorldSize = vec2(std::max(1.0f, WorldSize.x), std::max(1.0f, WorldSize.y));
		BaseView = vec2(std::max(1.0f, BaseView.x), std::max(1.0f, BaseView.y));
		if(WorldSize != m_WorldSize)
		{
			m_WorldSize = WorldSize;
			m_Center = WorldSize * 0.5f;
			m_ZoomFactor = 1.0f;
			StopZoomAnimation();
			EndDrag();
		}
		m_BaseView = BaseView;
		m_FitZoom = QmBrowserMapPreviewFitZoom(WorldSize, BaseView);
		m_ZoomFactor = std::clamp(m_ZoomFactor, 1.0f, MaxZoomFactor());
		m_TargetZoomFactor = std::clamp(m_TargetZoomFactor, 1.0f, MaxZoomFactor());
		if(m_ZoomAnchorActive)
			m_TargetCenter = m_ZoomAnchorWorld - (m_ZoomAnchor - vec2(0.5f, 0.5f)) * (m_BaseView * (m_FitZoom / m_TargetZoomFactor));
		m_TargetCenter = ClampCenterPoint(m_TargetCenter);
		if(!m_ZoomAnimating)
			m_TargetCenter = m_Center;
		ClampCenter();
	}

	vec2 Center() const { return m_Center; }
	float Zoom() const { return m_FitZoom / m_ZoomFactor; }
	float ZoomFactor() const { return m_ZoomFactor; }
	float TargetZoomFactor() const { return m_TargetZoomFactor; }
	vec2 ViewSize() const { return m_BaseView * Zoom(); }
	bool Dragging() const { return m_Dragging; }
	bool ZoomAnimating() const { return m_ZoomAnimating; }

	void ZoomAt(float Steps, vec2 Anchor)
	{
		// 至少支持 64 倍放大；大地图继续放大到可辨认单个瓦片的视野。
		const float Target = std::clamp(m_TargetZoomFactor * std::pow(1.25f, std::clamp(Steps, -32.0f, 32.0f)), 1.0f, MaxZoomFactor());
		if(std::abs(Target - m_TargetZoomFactor) <= 1e-5f)
			return;
		const vec2 AnchorOffset = Anchor - vec2(0.5f, 0.5f);
		const vec2 AnchorWorld = m_Center + AnchorOffset * ViewSize();
		m_TargetZoomFactor = Target;
		// 缩回整图时直接回中，避免整图停在某个角落；其余档位保持鼠标下世界点不动。
		if(Target <= 1.0f)
		{
			m_TargetCenter = m_WorldSize * 0.5f;
			m_ZoomAnchorActive = false;
		}
		else
		{
			m_ZoomAnchor = Anchor;
			m_ZoomAnchorWorld = AnchorWorld;
			m_ZoomAnchorActive = true;
			m_TargetCenter = AnchorWorld - AnchorOffset * (m_BaseView * (m_FitZoom / Target));
		}
		m_TargetCenter = ClampCenterPoint(m_TargetCenter);
		m_ZoomAnimating = true;
	}

	void AdvanceZoom(float Dt)
	{
		if(!m_ZoomAnimating)
			return;
		Dt = std::clamp(Dt, 0.0f, 0.1f);
		if(Dt <= 0.0f)
			return;
		const float Smooth = 1.0f - std::exp(-Dt / std::max(ui_token::map_preview::ZOOM_SMOOTH_SECONDS, 1e-4f));
		m_ZoomFactor += (m_TargetZoomFactor - m_ZoomFactor) * Smooth;
		// 视野尺寸与 1/ZoomFactor 成正比；直接插值中心会随缩放非线性漂移，
		// 锚点模式下每帧由锚点世界坐标反算中心，保证鼠标下的点不动。
		if(m_ZoomAnchorActive)
			m_Center = m_ZoomAnchorWorld - (m_ZoomAnchor - vec2(0.5f, 0.5f)) * ViewSize();
		else
			m_Center += (m_TargetCenter - m_Center) * Smooth;
		ClampCenter();
		const float ZoomEpsilon = std::max(1.0f, m_TargetZoomFactor) * 1e-4f;
		if(std::abs(m_TargetZoomFactor - m_ZoomFactor) <= ZoomEpsilon && length(m_TargetCenter - m_Center) <= 0.05f)
		{
			m_ZoomFactor = m_TargetZoomFactor;
			m_Center = m_TargetCenter;
			StopZoomAnimation();
		}
	}

	void BeginDrag(vec2 Mouse)
	{
		// 开始拖拽等价于接管相机：停在当前缩放，避免动画继续改中心与拖拽打架。
		StopZoomAnimation();
		m_DragMouse = Mouse;
		m_Dragging = true;
	}
	void EndDrag() { m_Dragging = false; }
	void DragTo(vec2 Mouse, vec2 ViewportSize)
	{
		if(!m_Dragging || ViewportSize.x <= 0.0f || ViewportSize.y <= 0.0f)
			return;
		m_Center -= (Mouse - m_DragMouse) * ViewSize() / ViewportSize;
		m_DragMouse = Mouse;
		// 逐次消费鼠标位移，抵达边界后反向拖动立即生效。
		ClampCenter();
	}
};

inline void QmBrowserMapPreviewInput(CUi &Ui, CQmBrowserMapPreviewView &View, const CUIRect &Canvas, bool Active, float Dt = 1.0f / 60.0f)
{
	if(!Active || Ui.RenderOnly())
	{
		View.EndDrag();
		if(!Ui.RenderOnly() && Ui.IsActiveItem(&View))
			Ui.SetActiveItem(nullptr);
		return;
	}
	Ui.RegisterWheelOwner(&View, EUiWheelOwnerPriority::COMPOSITE_CONTROL, Canvas, Ui.MouseHovered(&Canvas));
	float Wheel = 0.0f;
	if(Canvas.w > 0.0f && Canvas.h > 0.0f && Ui.TryConsumeWheel(&View, &Wheel))
		View.ZoomAt(Wheel / 120.0f, (Ui.MousePos() - Canvas.TopLeft()) / Canvas.Size());
	View.AdvanceZoom(Dt);
	if(Ui.CheckActiveItem(&View))
	{
		if(!Ui.MouseButton(0))
		{
			View.EndDrag();
			Ui.SetActiveItem(nullptr);
		}
		else
			View.DragTo(Ui.MousePos(), Canvas.Size());
	}
	else if(Ui.MouseHovered(&Canvas) && Ui.MouseButtonClicked(0))
	{
		View.BeginDrag(Ui.MousePos());
		Ui.SetActiveItem(&View);
	}
	else
		View.EndDrag();
}

#endif
