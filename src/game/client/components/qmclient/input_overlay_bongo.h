#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_INPUT_OVERLAY_BONGO_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_INPUT_OVERLAY_BONGO_H

#include <base/str.h>
#include <base/vmath.h>

#include <engine/keys.h>

#include <game/client/QmUi/QmAnimResolve.h>
#include <game/client/QmUi/UiContext.h>
#include <game/client/QmUi/UiTokens.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string_view>
#include <vector>

class CBindStorage;

namespace QmInputOverlay::Bongo
{
	// 坐标沿用标准桌面的透视，左侧和底部留出加大的鼠标垫和键盘外壳。
	inline constexpr vec2 TOP_LEFT(-28, -16);
	inline constexpr vec2 DESIGN_SIZE(640, 392);
	inline constexpr vec2 MOUSE_HOME(115, 214);
	inline constexpr vec2 HAND_REST(427, 180);

	inline float MenuOpacity(CUiV2AnimationRuntime &Runtime, const void *pOwner, bool MenuActive, bool MenuClosing)
	{
		// 菜单收起时会释放按键，显隐轨道跟随组件，不能绑到会重建的手部动画上。
		const auto Node = BuildUiAnimNodeKey(MakeUiScopeHash("input_overlay_bongo"), reinterpret_cast<uintptr_t>(pOwner));
		return Runtime.ResolveTargetValue(Node, EUiAnimProperty::ALPHA, MenuActive && !MenuClosing ? 0.0f : 1.0f, ui_token::motion::LIST_ENTRY_FADE);
	}

	inline const char *ResolveSkinName(const char *pFixedSkin)
	{
		// 仅固定皮肤覆盖跟随；空串交给调用方按当前在线角色或本地配置皮肤解析。
		const char *pName = str_utf8_skip_whitespaces(pFixedSkin);
		return pName[0] != '\0' ? pName : nullptr;
	}

	struct SConfiguredBongoSkin
	{
		const char *m_pSkin = nullptr;
		bool m_UseCustomColor = false;
		int m_ColorBody = 0;
		int m_ColorFeet = 0;
	};

	inline SConfiguredBongoSkin ResolveConfiguredBongoSkin(bool Dummy, const SConfiguredBongoSkin &Main, const SConfiguredBongoSkin &DummyTee)
	{
		return Dummy ? DummyTee : Main;
	}

	template<typename TInfo, typename TSkins>
	inline void ApplyConfiguredBongoSkin(TInfo &Info, TSkins &Skins, const SConfiguredBongoSkin &Configured)
	{
		Info.Apply(Skins.FindUnprefixed(Configured.m_pSkin));
		Info.ApplyColors(Configured.m_UseCustomColor, Configured.m_ColorBody, Configured.m_ColorFeet);
	}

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

	// 按面向 Tee 的顺序排列，键面与图集中的四排常用键一一对应。
	inline constexpr SKeycap s_aKeycaps[] = {
		{KEY_SPACE, {vec2(315, 216), vec2(374, 227), vec2(295, 233), vec2(356, 245)}},
		{KEY_V, {vec2(374, 227), vec2(409, 234), vec2(356, 245), vec2(393, 253)}},
		{KEY_C, {vec2(409, 234), vec2(444, 240), vec2(393, 253), vec2(429, 260)}},
		{KEY_X, {vec2(444, 240), vec2(480, 247), vec2(429, 260), vec2(466, 268)}},
		{KEY_Z, {vec2(480, 247), vec2(515, 253), vec2(466, 268), vec2(502, 275)}},
		{KEY_LALT, {vec2(515, 253), vec2(555, 261), vec2(502, 275), vec2(544, 284)}},
		{KEY_F, {vec2(294, 233), vec2(343, 244), vec2(274, 250), vec2(325, 261)}},
		{KEY_D, {vec2(343, 244), vec2(392, 254), vec2(325, 261), vec2(375, 272)}},
		{KEY_S, {vec2(392, 254), vec2(440, 264), vec2(375, 272), vec2(425, 284)}},
		{KEY_A, {vec2(440, 264), vec2(488, 274), vec2(425, 284), vec2(475, 295)}},
		{KEY_LSHIFT, {vec2(488, 274), vec2(543, 285), vec2(475, 295), vec2(532, 308)}},
		{KEY_R, {vec2(272, 250), vec2(322, 262), vec2(252, 267), vec2(303, 279)}},
		{KEY_E, {vec2(322, 262), vec2(371, 273), vec2(303, 279), vec2(354, 291)}},
		{KEY_W, {vec2(371, 273), vec2(420, 284), vec2(354, 291), vec2(405, 304)}},
		{KEY_Q, {vec2(420, 284), vec2(469, 295), vec2(405, 304), vec2(456, 316)}},
		{KEY_TAB, {vec2(469, 295), vec2(532, 309), vec2(456, 316), vec2(521, 332)}},
		{KEY_5, {vec2(251, 267), vec2(305, 281), vec2(231, 284), vec2(286, 298)}},
		{KEY_4, {vec2(305, 281), vec2(359, 294), vec2(286, 298), vec2(342, 313)}},
		{KEY_3, {vec2(359, 294), vec2(412, 307), vec2(342, 313), vec2(398, 327)}},
		{KEY_2, {vec2(412, 307), vec2(466, 320), vec2(398, 327), vec2(454, 342)}},
		{KEY_1, {vec2(466, 320), vec2(520, 333), vec2(454, 342), vec2(509, 356)}},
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

	inline bool HiddenForSpectator(bool BongoEnabled, bool Hide, bool Online, bool Spectating)
	{
		return BongoEnabled && Hide && Online && Spectating;
	}

	using TKeys = std::array<int, std::size(s_aKeycaps)>;
	inline constexpr TKeys DEFAULT_KEYS = [] {
		TKeys aKeys{};
		for(size_t i = 0; i < aKeys.size(); ++i)
			aKeys[i] = s_aKeycaps[i].m_Key;
		return aKeys;
	}();

	class CKeyboard
	{
		TKeys m_aKeys = DEFAULT_KEYS;
		std::optional<uint64_t> m_Revision;

	public:
		bool Update(const CBindStorage &Binds, bool Automatic);
		bool Automatic() const { return m_Revision.has_value(); }
		const TKeys &Keys() const { return m_aKeys; }
		bool HasKey(int Key) const
		{
			return (Key >= KEY_MOUSE_1 && Key <= KEY_MOUSE_5) ||
			       (Key > KEY_UNKNOWN && std::find(m_aKeys.begin(), m_aKeys.end(), Key) != m_aKeys.end());
		}
	};

	struct SKeyLabels
	{
		struct SGlyph
		{
			vec2 m_Uv;
			vec2 m_End;
			vec2 m_Size;
		};
		struct SLetter
		{
			vec2 m_Uv;
			vec2 m_End;
			std::array<vec2, 4> m_aCorners;
		};

		// 键名使用标准按键的可打印 ASCII 字符。空格只留间距。
		std::array<SGlyph, 95> m_aGlyphs{};
		std::vector<SLetter> m_vLetters;
		bool m_Dirty = true;

		void Append(const SKeycap &Cap, std::string_view Label)
		{
			const auto Glyph = [&](unsigned char c) -> const SGlyph & {
				return m_aGlyphs[(c >= ' ' && c <= '~' ? c : '?') - ' '];
			};
			float Width = 0.0f;
			float Height = 0.0f;
			for(char c : Label)
			{
				const auto Size = Glyph(c).m_Size;
				Width += Size.x;
				Height = std::max(Height, Size.y);
			}
			if(Width <= 0 || Height <= 0)
				return;

			const float Gap = Height * 0.09f;
			Width += Gap * (Label.size() - 1);
			// 用两个键面方向投影，保持与原图一致的倾角与朝向。
			const auto &a = Cap.m_aCorners;
			const vec2 Across = (a[0] + a[2] - a[1] - a[3]) * 0.5f;
			const vec2 Down = (a[0] + a[1] - a[2] - a[3]) * 0.5f;
			const float Fit = std::min(0.78f * length(Across) / Width, 0.61f * length(Down) / Height);
			const vec2 Step = normalize(Across) * Fit;
			const vec2 Row = normalize(Down) * Fit;
			vec2 Pen = Cap.Center() - (Step * Width + Row * Height) * 0.5f;
			for(char c : Label)
			{
				const auto &G = Glyph(c);
				if(G.m_Size.y > 0)
				{
					const vec2 Start = Pen + Row * (Height - G.m_Size.y);
					const vec2 X = Step * G.m_Size.x;
					const vec2 Y = Row * G.m_Size.y;
					m_vLetters.push_back({G.m_Uv, G.m_End, {Start, Start + X, Start + Y, Start + X + Y}});
				}
				Pen += Step * (G.m_Size.x + Gap);
			}
		}
	};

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

	struct SBodyPose
	{
		vec2 m_Position;
		vec2 m_Direction;
	};

	inline SAim ResolveAim(vec2 Aim, float MaxDistance)
	{
		const float Distance = length(Aim);
		if(!(Distance > 0.0f) || !std::isfinite(Distance))
			return {vec2(0, 0), MOUSE_HOME};

		// 眼睛朝屏幕上的准星看，鼠标沿面向 Tee 的两条桌面轴移动。
		const vec2 Offset = MaxDistance > 0.0f ? Aim / std::max(Distance, MaxDistance) : vec2(0, 0);
		const vec2 Gaze = Aim / std::max(Distance, MaxDistance * 0.15f);
		return {Gaze, MOUSE_HOME + vec2(-32 * Offset.x + 15 * Offset.y, -7 * Offset.x - 11 * Offset.y)};
	}

	inline vec2 ResolvePreviewAim(vec2 Cursor, vec2 Anchor, float FullRadius)
	{
		// 预览没有游戏准星：以 Bongo Tee 为原点，在缩放后的画布半径外保持满偏向。
		const vec2 Delta = Cursor - Anchor;
		const float Distance = length(Delta);
		if(!(FullRadius > 0.0f) || !std::isfinite(Distance) || !(Distance > 0.0f))
			return vec2(0.0f, 0.0f);
		return Delta / std::max(Distance, FullRadius);
	}

	inline vec2 FaceDirection(vec2 Gaze)
	{
		// 桌沿挡住了下半张脸，收窄标准渲染器的眼睛偏移，避免视线移到耳朵或桌沿上。
		return vec2(std::clamp(Gaze.x, -1.0f, 1.0f) * 0.56f, std::clamp(Gaze.y, -1.0f, 1.0f) * 0.44f + 0.08f);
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
		float m_Time = 0.0f;
		float m_WheelRemaining = 0.0f;
		vec2 m_BodyOffset = vec2(0, 0);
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

		SBodyPose BodyPose(float CenterY) const
		{
			return {vec2(315.0f, CenterY) + m_BodyOffset, FaceDirection(Gaze())};
		}

		void Advance(const SInput &Input, SAim Aim, float Dt, int Motion)
		{
			const bool Animate = Motion > 0;
			const bool Full = Motion == 2;
			constexpr auto Strike = SUiSpringConfig::FromResponse(ui_token::motion::HOVER_FADE.m_DurationSec, 1.0f);
			constexpr auto Return = ui_token::motion::NAVIGATION_SPRING;

			// 身体只跟随时间和视线，按键和手部动作不改变呼吸节奏或侧身幅度。
			m_Time += Dt;
			m_Gaze.Follow(Aim.m_Gaze, Return, Dt, Animate);
			m_Mouse.Follow(Aim.m_Mouse, Return, Dt, Animate);
			const float Bob = Full ? std::sin(m_Time * 2.4f) * 2.9f : 0.0f;
			m_BodyOffset = vec2(Full ? Gaze().x * 5.0f : 0.0f, Bob);

			m_WheelRemaining = Input.m_Wheel ? ui_token::motion::HOVER_FADE.m_DurationSec : std::max(0.0f, m_WheelRemaining - Dt);
			m_KeyboardIndex = UpdateContacts(m_aKeys, Input.m_aKeys, Dt);
			m_ButtonIndex = UpdateContacts(m_aButtons, Input.m_aButtons, Dt);
			const bool Typing = m_KeyboardIndex >= 0;
			const bool Clicking = m_ButtonIndex >= 0;
			vec2 Target = HAND_REST;
			if(Typing)
			{
				const float Phase = std::min(1.0f, m_aKeys[m_KeyboardIndex].m_Age / ui_token::motion::HOVER_FADE.m_DurationSec);
				const float Lift = Full ? 11.0f * std::sin(pi * Phase) : 0.0f;
				Target = s_aKeycaps[m_KeyboardIndex].Center() - vec2(4, 21 + Lift);
			}
			else if(Full)
				Target += vec2(Gaze().x * 4, Bob);
			m_KeyboardHand.Follow(Target, Typing ? Strike : Return, Dt, Animate);
			const vec2 Offset = Clicking ? vec2(14 + s_aMouseButtons[m_ButtonIndex].m_Offset.x * 0.34f, -10) : vec2(14, -18);
			m_MouseHand.Follow(Offset, Clicking ? Strike : Return, Dt, Animate);
		}
	};
}

#endif
