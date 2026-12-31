#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_HUD_READOUT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_HUD_READOUT_H

#include "race_timing.h"

#include <base/dbg.h>
#include <base/math.h>
#include <base/str.h>
#include <base/vmath.h>

#include <engine/graphics.h>
#include <engine/shared/protocol.h>
#include <engine/textrender.h>

#include <generated/protocol.h>

#include <game/client/QmUi/UiTokens.h>
#include <game/gamecore.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

constexpr bool QmHudHasClientTarget(int ClientId)
{
	return ClientId >= 0 && ClientId < MAX_CLIENTS;
}

constexpr uint32_t QmHudSnapshotSpeed(int PreviousVelocity, int CurrentVelocity, float IntraTick)
{
	// 沿用整数采样：两个快照之间用上一份速度，到达下一快照再切换。
	const int64_t Velocity = IntraTick >= 1.0f ? CurrentVelocity : PreviousVelocity;
	return static_cast<uint32_t>(Velocity < 0 ? -Velocity : Velocity);
}

namespace qm_hud
{
	struct SView
	{
		int m_Id;
		bool m_Local;
		bool m_Spectating;

		constexpr bool HasCharacter() const { return QmHudHasClientTarget(m_Id); }

		// 回放查看模式从录制状态单独重建生命、弹药与武器栏，不读取在线角色。
		static constexpr SView Resolve(int LocalId, bool HasLocal, bool GameOver, bool Spectating, int SpectatorId, bool ReplayView)
		{
			if(ReplayView)
				return {SPEC_FREEVIEW, false, true};
			if(Spectating)
				return {SpectatorId, false, true};
			const bool Local = HasLocal && !GameOver && QmHudHasClientTarget(LocalId);
			return {Local ? LocalId : -1, Local, false};
		}
	};

	struct SBarLayout
	{
		int m_HealthHeight;
		int m_AmmoHeight;

		static constexpr SBarLayout From(bool Enabled, bool HealthArmor, bool Ammo)
		{
			return {Enabled && HealthArmor ? 24 : 0, Enabled && Ammo ? 12 : 0};
		}

		constexpr int Height() const { return m_HealthHeight + m_AmmoHeight; }
		constexpr float WeaponsY() const { return 17.0f + Height(); }
	};

	// 三排依次为能力、禁用项和模式。只有实际放入图标的行才占高度。
	class CStatusRows
	{
		static constexpr size_t MAX_ICONS = 6 + 8 + 5;
		std::array<IGraphics::SSpriteLayer, MAX_ICONS> m_aLayers;
		size_t m_Count = 0;
		float m_X = 5.0f;
		float m_Y;

	public:
		explicit CStatusRows(float Top) :
			m_Y(Top) {}

		void Add(bool Visible, IGraphics::CTextureHandle Texture, int Offset)
		{
			if(!Visible)
				return;
			dbg_assert(m_Count < m_aLayers.size(), "Too many HUD status icons");
			m_aLayers[m_Count++] = {Texture, Offset, vec2(m_X + 6.0f, m_Y + 6.0f), vec2(1.0f, 1.0f), ui_token::color::NEUTRAL_WHITE, 0.0f, true};
			m_X += 12.0f;
		}

		void NextRow()
		{
			if(m_X > 5.0f)
				m_Y += 12.0f;
			m_X = 5.0f;
		}

		std::span<const IGraphics::SSpriteLayer> Layers() const { return {m_aLayers.data(), m_Count}; }
	};

	// 同一投影内的主读数只更新字形和顶点。分身读数沿用直接格式化，避免二次舍入。
	struct SMovementValue
	{
		STextContainerIndex m_Text;
		float m_Value = 0.0f;
		float m_Width = 0.0f;
		float m_FontSize = 0.0f;

		template<typename TTextRender>
		bool Update(TTextRender &TextRender, float FontSize, float Value)
		{
			Value = std::round(Value * 100.0f) / 100.0f;
			const bool Reuse = m_Text.Valid() && m_FontSize == FontSize;
			if(Reuse && m_Value == Value)
				return true;

			char aBuf[128];
			str_format(aBuf, sizeof(aBuf), "%.2f", Value);
			CTextCursor Cursor;
			Cursor.m_FontSize = FontSize;
			if(Reuse)
				TextRender.RecreateTextContainerSoft(m_Text, &Cursor, aBuf);
			else
				TextRender.RecreateTextContainer(m_Text, &Cursor, aBuf);
			if(!m_Text.Valid() || Cursor.m_GlyphCount == 0)
			{
				// 软更新失败后容器仍可能有效，不能把空读数当作命中。
				TextRender.DeleteTextContainer(m_Text);
				return false;
			}
			m_Value = Value;
			m_FontSize = FontSize;
			m_Width = Cursor.m_LongestLineWidth;
			return true;
		}
	};

	struct SMovementFields
	{
		bool m_Position;
		bool m_Speed;
		bool m_Angle;

		constexpr bool Any() const { return m_Position || m_Speed || m_Angle; }
		constexpr int ExtraLines() const { return 2 * (m_Position + m_Speed) + m_Angle; }
	};

	constexpr int OtherLocalId(bool Spectating, int SpectatorId, int MainId, int DummyId, bool ControllingDummy)
	{
		if(Spectating && SpectatorId == MainId)
			return DummyId;
		if(Spectating && SpectatorId == DummyId)
			return MainId;
		return ControllingDummy ? MainId : DummyId;
	}

	// 数字速度始终插值两份服务器速度。死区只抑制显示值，横向速度坡度仍由未抑制的向量计算。
	inline vec2 Speed(const CNetObj_Character &Previous, const CNetObj_Character &Current, float Intra, int TickSpeed, const CTuningParams &Tuning)
	{
		const vec2 Velocity = mix(vec2(Previous.m_VelX, Previous.m_VelY), vec2(Current.m_VelX, Current.m_VelY), Intra);
		const vec2 PerTick = Velocity / 256.0f;
		const float X = std::abs(Velocity.x) <= 1.0f ? 0.0f : PerTick.x * TickSpeed;
		const float Y = std::abs(Velocity.y) <= 128.0f ? 0.0f : PerTick.y * TickSpeed;
		const float Ramp = VelocityRamp(length(PerTick) * TickSpeed, Tuning.m_VelrampStart, Tuning.m_VelrampRange, Tuning.m_VelrampCurvature);
		return vec2(X / 32.0f * Ramp, Y / 32.0f);
	}

	enum class ESpeedChange
	{
		NONE,
		INCREASE,
		DECREASE,
	};

	// 颜色仅在快照回调中推进。等速时保留上一方向，零速附近取消提示。
	class CSpeedFeedback
	{
		std::array<uint32_t, 2> m_aSpeed{};
		std::array<ESpeedChange, 2> m_aChange{};

		void Set(int Axis, uint32_t Speed)
		{
			if(Speed < 2)
				m_aChange[Axis] = ESpeedChange::NONE;
			else if(Speed != m_aSpeed[Axis])
				m_aChange[Axis] = Speed > m_aSpeed[Axis] ? ESpeedChange::INCREASE : ESpeedChange::DECREASE;
			m_aSpeed[Axis] = Speed;
		}

	public:
		void OnSnapshot(const CNetObj_Character &Previous, const CNetObj_Character &Current, float Intra, bool Grounded)
		{
			Set(0, QmHudSnapshotSpeed(Previous.m_VelX, Current.m_VelX, Intra));
			Set(1, Grounded ? 0u : QmHudSnapshotSpeed(Previous.m_VelY, Current.m_VelY, Intra));
		}
		ESpeedChange Change(int Axis) const { return m_aChange[Axis]; }
	};

	struct STimerSample
	{
		int64_t m_Centiseconds;
		bool m_Critical;
		bool m_Blink;

		static STimerSample Game(const CNetObj_GameInfo &GameInfo, int Tick, int TickSpeed)
		{
			const auto Seconds = qm_race_timing::GameTimerSeconds(Tick, GameInfo.m_RoundStartTick, GameInfo.m_WarmupTimer,
				GameInfo.m_TimeLimit, TickSpeed, (GameInfo.m_GameStateFlags & GAMESTATEFLAG_RACETIME) != 0,
				(GameInfo.m_GameStateFlags & GAMESTATEFLAG_GAMEOVER) != 0);
			return {Seconds * 100, GameInfo.m_TimeLimit && Seconds <= 60 && GameInfo.m_WarmupTimer <= 0, Seconds <= 10};
		}

		static STimerSample Rank(float Seconds)
		{
			return {std::llround(Seconds * 100.0f), false, false};
		}
	};
}

#endif
