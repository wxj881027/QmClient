#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_INPUT_OVERLAY_BONGO_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_INPUT_OVERLAY_BONGO_H

#include <base/vmath.h>

#include <engine/keys.h>

#include <game/client/QmUi/UiTokens.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iterator>

namespace QmInputOverlay::Bongo
{
	// 坐标沿用标准桌面的透视，左侧和底部留出加大的鼠标垫和键盘外壳。
	inline constexpr vec2 TOP_LEFT(-28, -16);
	inline constexpr vec2 DESIGN_SIZE(640, 392);
	inline constexpr vec2 MOUSE_HOME(115, 214);
	inline constexpr vec2 HAND_REST(427, 180);

	struct SKeycap
	{
		int m_Key;
		// 左上、右上、左下、右下。着色、计数和手掌落点共用同一组顶点。
		std::array<vec2, 4> m_aCorners;

		constexpr vec2 Center() const
		{
			return (m_aCorners[0] + m_aCorners[1] + m_aCorners[2] + m_aCorners[3]) * 0.25f;
		}
	};

	// Fn 由键盘硬件处理，保留图案，不为它虚构输入事件。
	inline constexpr SKeycap s_aKeycaps[] = {
		{KEY_RCTRL, {vec2(313, 215), vec2(354, 222), vec2(301, 225), vec2(344, 233)}},
		{KEY_RALT, {vec2(354, 222), vec2(372, 226), vec2(344, 233), vec2(362, 236)}},
		{KEY_SPACE, {vec2(372, 226), vec2(473, 245), vec2(362, 236), vec2(465, 258)}},
		{KEY_LALT, {vec2(473, 245), vec2(493, 248), vec2(465, 258), vec2(487, 260)}},
		{KEY_LGUI, {vec2(493, 248), vec2(514, 252), vec2(487, 260), vec2(507, 264)}},
		{KEY_LCTRL, {vec2(514, 252), vec2(556, 260), vec2(507, 264), vec2(550, 272)}},
		{KEY_RSHIFT, {vec2(299, 226), vec2(340, 234), vec2(286, 236), vec2(329, 244)}},
		{KEY_SLASH, {vec2(340, 234), vec2(358, 237), vec2(329, 244), vec2(348, 248)}},
		{KEY_M, {vec2(358, 237), vec2(376, 241), vec2(348, 248), vec2(366, 251)}},
		{KEY_N, {vec2(376, 241), vec2(395, 245), vec2(366, 251), vec2(385, 255)}},
		{KEY_B, {vec2(395, 245), vec2(414, 248), vec2(385, 255), vec2(405, 260)}},
		{KEY_V, {vec2(414, 248), vec2(434, 252), vec2(405, 260), vec2(425, 264)}},
		{KEY_C, {vec2(434, 252), vec2(454, 256), vec2(425, 264), vec2(445, 268)}},
		{KEY_X, {vec2(454, 256), vec2(474, 260), vec2(445, 268), vec2(466, 273)}},
		{KEY_Z, {vec2(474, 260), vec2(494, 264), vec2(466, 273), vec2(486, 277)}},
		{KEY_LSHIFT, {vec2(494, 264), vec2(548, 274), vec2(486, 277), vec2(541, 288)}},
		{KEY_RETURN, {vec2(283, 238), vec2(317, 245), vec2(269, 248), vec2(305, 256)}},
		{KEY_L, {vec2(317, 245), vec2(335, 249), vec2(305, 256), vec2(324, 260)}},
		{KEY_K, {vec2(335, 249), vec2(353, 252), vec2(324, 260), vec2(342, 264)}},
		{KEY_J, {vec2(353, 252), vec2(372, 256), vec2(342, 264), vec2(361, 268)}},
		{KEY_H, {vec2(372, 256), vec2(391, 260), vec2(361, 268), vec2(381, 272)}},
		{KEY_G, {vec2(391, 260), vec2(410, 264), vec2(381, 272), vec2(402, 276)}},
		{KEY_F, {vec2(410, 264), vec2(431, 268), vec2(402, 276), vec2(422, 280)}},
		{KEY_D, {vec2(431, 268), vec2(452, 272), vec2(422, 280), vec2(443, 285)}},
		{KEY_S, {vec2(452, 272), vec2(473, 276), vec2(443, 285), vec2(465, 289)}},
		{KEY_A, {vec2(473, 276), vec2(495, 281), vec2(465, 289), vec2(488, 294)}},
		{KEY_CAPSLOCK, {vec2(495, 281), vec2(540, 290), vec2(488, 294), vec2(533, 304)}},
		{KEY_DELETE, {vec2(267, 250), vec2(292, 255), vec2(251, 261), vec2(279, 267)}},
		{KEY_P, {vec2(292, 255), vec2(310, 259), vec2(279, 267), vec2(298, 271)}},
		{KEY_O, {vec2(310, 259), vec2(329, 263), vec2(298, 271), vec2(318, 276)}},
		{KEY_I, {vec2(329, 263), vec2(348, 267), vec2(318, 276), vec2(337, 280)}},
		{KEY_U, {vec2(348, 267), vec2(367, 271), vec2(337, 280), vec2(357, 285)}},
		{KEY_Y, {vec2(367, 271), vec2(387, 276), vec2(357, 285), vec2(378, 289)}},
		{KEY_T, {vec2(387, 276), vec2(408, 280), vec2(378, 289), vec2(399, 294)}},
		{KEY_R, {vec2(408, 280), vec2(429, 285), vec2(399, 294), vec2(420, 299)}},
		{KEY_E, {vec2(429, 285), vec2(451, 290), vec2(420, 299), vec2(443, 304)}},
		{KEY_W, {vec2(451, 290), vec2(473, 295), vec2(443, 304), vec2(465, 309)}},
		{KEY_Q, {vec2(473, 295), vec2(496, 300), vec2(465, 309), vec2(488, 314)}},
		{KEY_TAB, {vec2(496, 300), vec2(531, 307), vec2(488, 314), vec2(524, 322)}},
		{KEY_BACKSPACE, {vec2(247, 263), vec2(282, 271), vec2(231, 275), vec2(269, 284)}},
		{KEY_0, {vec2(282, 271), vec2(302, 275), vec2(269, 284), vec2(289, 289)}},
		{KEY_9, {vec2(302, 275), vec2(321, 279), vec2(289, 289), vec2(309, 293)}},
		{KEY_8, {vec2(321, 279), vec2(341, 284), vec2(309, 293), vec2(329, 298)}},
		{KEY_7, {vec2(341, 284), vec2(361, 289), vec2(329, 298), vec2(350, 303)}},
		{KEY_6, {vec2(361, 289), vec2(382, 294), vec2(350, 303), vec2(371, 308)}},
		{KEY_5, {vec2(382, 294), vec2(404, 298), vec2(371, 308), vec2(393, 313)}},
		{KEY_4, {vec2(404, 298), vec2(426, 303), vec2(393, 313), vec2(416, 319)}},
		{KEY_3, {vec2(426, 303), vec2(449, 309), vec2(416, 319), vec2(439, 324)}},
		{KEY_2, {vec2(449, 309), vec2(472, 314), vec2(439, 324), vec2(463, 330)}},
		{KEY_1, {vec2(472, 314), vec2(496, 320), vec2(463, 330), vec2(489, 336)}},
		{KEY_GRAVE, {vec2(496, 320), vec2(522, 326), vec2(489, 336), vec2(514, 342)}},
		{KEY_ESCAPE, {vec2(487, 339), vec2(512, 345), vec2(481, 348), vec2(507, 354)}},
	};

	struct SMouseButton
	{
		int m_Key;
		int m_NativeButton;
		vec2 m_Offset;

		// 录像里的鼠标位按原生按钮顺序排列，与按键计数的游戏键码不同。
		constexpr int DemoKey() const { return KEY_MOUSE_1 + m_NativeButton - 1; }
	};

	inline constexpr SMouseButton s_aMouseButtons[] = {
		{KEY_MOUSE_1, 1, vec2(-2, 17)},
		{KEY_MOUSE_2, 3, vec2(-26, 10)},
		{KEY_MOUSE_3, 2, vec2(-15, 11)},
		{KEY_MOUSE_4, 4, vec2(29, 4)},
		{KEY_MOUSE_5, 5, vec2(30, -6)},
	};

	inline bool HasKey(int Key)
	{
		return (Key >= KEY_MOUSE_1 && Key <= KEY_MOUSE_5) ||
		       std::any_of(std::begin(s_aKeycaps), std::end(s_aKeycaps), [Key](const auto &Cap) { return Cap.m_Key == Key; });
	}

	inline CUIRect Layout(const CUIRect &Screen, float PosX, float PosY, float ScalePercent)
	{
		const float Scale = std::min({ScalePercent * 0.004f, Screen.w / DESIGN_SIZE.x, Screen.h / DESIGN_SIZE.y});
		const vec2 Extent = DESIGN_SIZE * std::max(0.0f, Scale);
		return {Screen.x + std::clamp(Screen.w * PosX * 0.01f, 0.0f, std::max(0.0f, Screen.w - Extent.x)),
			Screen.y + std::clamp(Screen.h * PosY * 0.01f, 0.0f, std::max(0.0f, Screen.h - Extent.y)), Extent.x, Extent.y};
	}

	struct SAim
	{
		vec2 m_Gaze;
		vec2 m_Mouse;
	};

	inline SAim ResolveAim(vec2 Aim, float MaxDistance)
	{
		const float Distance = length(Aim);
		if(!(Distance > 0.0f) || !std::isfinite(Distance))
			return {vec2(0, 0), MOUSE_HOME};

		// 眼睛朝屏幕上的准星看，鼠标沿面向 Tee 的两条桌面轴移动。
		const vec2 Offset = MaxDistance > 0.0f ? Aim / std::max(Distance, MaxDistance) : vec2(0, 0);
		return {Aim / Distance, MOUSE_HOME + vec2(-32 * Offset.x + 15 * Offset.y, -7 * Offset.x - 11 * Offset.y)};
	}

	class CBongoAnimation
	{
		struct SContact
		{
			unsigned m_Order = 0;
			float m_Age = 0;
			bool m_Down = false;

			bool Visible() const { return m_Down || (m_Order && m_Age < ui_token::motion::PRESS_SCALE.m_DurationSec); }
		};

		struct SPoint
		{
			vec2 m_Pos;
			vec2 m_Velocity = vec2(0, 0);

			void Follow(vec2 Target, const SUiSpringConfig &Spring, float Dt, bool Animate)
			{
				if(!Animate)
				{
					m_Pos = Target;
					m_Velocity = vec2(0, 0);
					return;
				}
				QmSpringAdvance(m_Pos.x, m_Velocity.x, Target.x, Spring, Dt);
				QmSpringAdvance(m_Pos.y, m_Velocity.y, Target.y, Spring, Dt);
			}
		};

		std::array<SContact, std::size(s_aKeycaps)> m_aKeys{};
		std::array<SContact, std::size(s_aMouseButtons)> m_aButtons{};
		unsigned m_Order = 0;
		std::array<float, 9> m_aRecentPresses{};
		float m_Time = 0.0f;
		float m_WheelRemaining = 0.0f;
		SPoint m_Gaze{vec2(0, 0)};
		SPoint m_Mouse{MOUSE_HOME};
		SPoint m_KeyboardHand{HAND_REST};
		SPoint m_MouseHand{vec2(14, -18)};

		template<size_t N>
		int UpdateContacts(std::array<SContact, N> &aContacts, const std::array<bool, N> &aPressed, float Dt)
		{
			int Last = -1;
			for(size_t i = 0; i < N; ++i)
			{
				SContact &Contact = aContacts[i];
				Contact.m_Age += Dt;
				if(aPressed[i] && !Contact.m_Down)
				{
					Contact.m_Age = 0;
					m_aRecentPresses[m_Order % m_aRecentPresses.size()] = m_Time + 1.65f;
					Contact.m_Order = ++m_Order;
				}
				Contact.m_Down = aPressed[i];
				if(Contact.Visible() && (Last < 0 || Contact.m_Order > aContacts[Last].m_Order))
					Last = static_cast<int>(i);
			}
			return Last;
		}

	public:
		struct SInput
		{
			std::array<bool, std::size(s_aKeycaps)> m_aKeys{};
			std::array<bool, std::size(s_aMouseButtons)> m_aButtons{};
			bool m_Wheel = false;
		};

		int m_KeyboardIndex = -1;
		int m_ButtonIndex = -1;
		uint64_t m_WheelSequence = 0;

		vec2 Gaze() const { return m_Gaze.m_Pos; }
		vec2 Mouse() const { return m_Mouse.m_Pos; }
		vec2 KeyboardHand() const { return m_KeyboardHand.m_Pos; }
		vec2 MouseHand() const { return Mouse() + m_MouseHand.m_Pos; }
		bool KeyVisible(size_t Index) const { return m_aKeys[Index].Visible(); }
		bool ButtonVisible(size_t Index) const { return m_aButtons[Index].Visible(); }
		bool WheelVisible() const { return m_WheelRemaining > 0.0f; }
		float Bob() const { return std::sin(m_Time * 2.4f) * 2.9f; }
		bool Blink() const { return std::abs(std::fmod(m_Time, 4.16f) - 3.73f) < 0.065f; }
		int RecentPresses() const
		{
			return static_cast<int>(std::count_if(m_aRecentPresses.begin(), m_aRecentPresses.end(), [this](float End) { return End > m_Time; }));
		}

		void Advance(const SInput &Input, SAim Aim, float Dt, int Motion)
		{
			m_Time += Dt;
			m_WheelRemaining = Input.m_Wheel ? ui_token::motion::HOVER_FADE.m_DurationSec : std::max(0.0f, m_WheelRemaining - Dt);
			m_KeyboardIndex = UpdateContacts(m_aKeys, Input.m_aKeys, Dt);
			m_ButtonIndex = UpdateContacts(m_aButtons, Input.m_aButtons, Dt);
			const bool Typing = m_KeyboardIndex >= 0;
			const bool Clicking = m_ButtonIndex >= 0;
			const bool Animate = Motion > 0;
			constexpr auto Strike = SUiSpringConfig::FromResponse(ui_token::motion::HOVER_FADE.m_DurationSec, 1.0f);
			constexpr auto Return = ui_token::motion::NAVIGATION_SPRING;
			m_Gaze.Follow(Aim.m_Gaze, Return, Dt, Animate);
			m_Mouse.Follow(Aim.m_Mouse, Return, Dt, Animate);
			vec2 Target = HAND_REST;
			if(Typing)
			{
				const float Phase = std::min(1.0f, m_aKeys[m_KeyboardIndex].m_Age / ui_token::motion::HOVER_FADE.m_DurationSec);
				const float Lift = Motion == 2 ? 11.0f * std::sin(pi * Phase) : 0.0f;
				Target = s_aKeycaps[m_KeyboardIndex].Center() - vec2(4, 21 + Lift);
			}
			else if(Motion == 2)
				Target += vec2(Gaze().x * 4, Bob());
			m_KeyboardHand.Follow(Target, Typing ? Strike : Return, Dt, Animate);
			const vec2 Offset = Clicking ? vec2(14 + s_aMouseButtons[m_ButtonIndex].m_Offset.x * 0.34f, -10) : vec2(14, -18);
			m_MouseHand.Follow(Offset, Clicking ? Strike : Return, Dt, Animate);
		}
	};
}

#endif
