#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_KEYBOARD_2D_MOTION_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_KEYBOARD_2D_MOTION_H

#include "bind_studio_layout.h"

#include <game/client/QmUi/QmAnimResolve.h>
#include <game/client/QmUi/UiContext.h>

#include <algorithm>

namespace qm_bind_studio
{
	// 位置都按键距保存。只在交互帧提交目标，绘制和拾取读取同一份展示值。
	class CKeyboard2DMotion
	{
		bool m_Initialized = false;
		vec2 m_PivotGrid{};
		float m_Progress = 0.0f;
		vec2 m_FocusCenterGrid{};
		vec2 m_FocusSizeGrid{};

		static float Follow(CUiV2AnimationRuntime &Anim, uint64_t Node, EUiAnimProperty Property, float Previous,
			float Target, const SUiSpringConfig &Spring)
		{
			// 改变目标时后端会继承速度。快速反向或突然停在近处时，不允许旧速度把
			// 画面带出「上一帧到新目标」的区间，到达边界就清掉这条轨道的余速。
			const float Value = ResolveUiAnimSpringValue(Anim, Node, Property, Target, Spring);
			const float Bounded = std::clamp(Value, std::min(Previous, Target), std::max(Previous, Target));
			if(Bounded != Value)
			{
				Anim.SetValue(Node, Property, Bounded);
				if(Bounded != Target)
					ResolveUiAnimSpringValue(Anim, Node, Property, Target, Spring);
			}
			return Bounded;
		}

	public:
		float Progress() const { return m_Progress; }
		vec2 PivotGrid() const { return m_PivotGrid; }

		void UpdateCamera(CUiV2AnimationRuntime &Anim, vec2 PivotGrid, bool CloseUp, bool Pressed)
		{
			using namespace ui_token::bind_studio;
			const auto Node = BuildUiAnimNodeKey(MakeUiScopeHash("qm_bind_2d_camera"), 1);
			if(!m_Initialized)
				Anim.SetValue(Node, EUiAnimProperty::SCALE, 0.0f);
			// 全景下移动光轴没有可见位移。首次进入直接对准落点，不从上次关闭位置飞过来。
			if(!m_Initialized || (m_Progress == 0.0f && PivotGrid != m_PivotGrid))
			{
				m_PivotGrid = PivotGrid;
				Anim.SetValue(Node, EUiAnimProperty::POS_X, PivotGrid.x);
				Anim.SetValue(Node, EUiAnimProperty::POS_Y, PivotGrid.y);
			}
			m_Initialized = true;
			if(Pressed)
			{
				// 鼠标按下后到松开前固定画面，不能让镜头运动取消一次合法的点击。
				Anim.SetValue(Node, EUiAnimProperty::SCALE, m_Progress);
				Anim.SetValue(Node, EUiAnimProperty::POS_X, m_PivotGrid.x);
				Anim.SetValue(Node, EUiAnimProperty::POS_Y, m_PivotGrid.y);
				return;
			}
			m_Progress = Follow(Anim, Node, EUiAnimProperty::SCALE, m_Progress, CloseUp ? 1.0f : 0.0f, CAMERA_ZOOM_2D);
			m_PivotGrid.x = Follow(Anim, Node, EUiAnimProperty::POS_X, m_PivotGrid.x, PivotGrid.x, CAMERA_PAN_2D);
			m_PivotGrid.y = Follow(Anim, Node, EUiAnimProperty::POS_Y, m_PivotGrid.y, PivotGrid.y, CAMERA_PAN_2D);
		}

		CUIRect FocusRect(CUiV2AnimationRuntime &Anim, const SKeyboardLayout2D &Layout, const CUIRect &Key, bool ReadOnly)
		{
			const float Pitch = Layout.m_Pitch;
			if(Pitch <= 0.0f || Key.w <= 0.0f || m_Progress == 0.0f)
			{
				if(!ReadOnly)
					m_FocusSizeGrid = {};
				return Key;
			}
			const vec2 Origin = Layout.m_Board.TopLeft();
			if(!ReadOnly)
			{
				const auto Node = BuildUiAnimNodeKey(MakeUiScopeHash("qm_bind_2d_focus"), 1);
				const bool First = m_FocusSizeGrid.x <= 0.0f;
				const auto Move = [&](EUiAnimProperty Property, float Previous, float Target) {
					if(First)
					{
						Anim.SetValue(Node, Property, Target);
						return Target;
					}
					return Follow(Anim, Node, Property, Previous, Target, ui_token::bind_studio::FOCUS_MOVE_2D);
				};
				// 先跟随中心再独立改变宽高，跨过空格等长键时中心不会被宽度带偏。
				const vec2 Center = (Key.Center() - Origin) / Pitch;
				m_FocusCenterGrid.x = Move(EUiAnimProperty::POS_X, m_FocusCenterGrid.x, Center.x);
				m_FocusCenterGrid.y = Move(EUiAnimProperty::POS_Y, m_FocusCenterGrid.y, Center.y);
				m_FocusSizeGrid.x = Move(EUiAnimProperty::WIDTH, m_FocusSizeGrid.x, Key.w / Pitch);
				m_FocusSizeGrid.y = Move(EUiAnimProperty::HEIGHT, m_FocusSizeGrid.y, Key.h / Pitch);
			}
			if(m_FocusSizeGrid.x <= 0.0f)
				return Key;
			const vec2 Corner = Origin + (m_FocusCenterGrid - m_FocusSizeGrid * 0.5f) * Pitch;
			return {Corner.x, Corner.y, m_FocusSizeGrid.x * Pitch, m_FocusSizeGrid.y * Pitch};
		}
	};
}

#endif
