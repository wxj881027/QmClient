#ifndef GAME_CLIENT_COMPONENTS_TCLIENT_TRAILS_H
#define GAME_CLIENT_COMPONENTS_TCLIENT_TRAILS_H

#include <base/color.h>

#include <engine/shared/protocol.h>

#include <game/client/component.h>
#include <game/client/components/qmclient/tee_trail_styles.h>
#include <game/client/components/tclient/qm_tee_trail.h>

#include <array>
#include <memory>
#include <optional>
#include <vector>

namespace qm_tee_trail
{
	class CTrailRuntime
	{
	public:
		struct SPlayer
		{
			CTrailState m_State;
			int m_PositionSource = -1;
		};

		// 仅在可渲染时持有本轮资源。玩家采样和像素噪声在准备绘制时按需分配。
		struct SRun
		{
			SRun(int Style, int Length) :
				m_Style(Style), m_Length(Length) {}

			std::array<std::unique_ptr<SPlayer>, MAX_CLIENTS> m_apPlayers;
			std::unique_ptr<CPixelNoiseCache> m_pPixelNoiseCache;
			CTrailClock m_Clock;
			std::vector<CTrailPart> m_vTrail;
			std::vector<SQuad> m_vQuads;
			std::vector<SQuad> m_vFrameQuads;
			int m_Style;
			int m_Length;
			int m_Dummy = -1;
			bool m_DummyChanged = false;

			SPlayer &Player(int ClientId)
			{
				auto &pPlayer = m_apPlayers[ClientId];
				if(!pPlayer)
					pPlayer = std::make_unique<SPlayer>();
				return *pPlayer;
			}

			const CTrailState &Sample(int ClientId, int Source, vec2 Position, double Time, float Speed)
			{
				auto &Data = Player(ClientId);
				const bool SourceChanged = Data.m_PositionSource != Source;
				Data.m_PositionSource = Source;
				const auto Mode = m_DummyChanged ? EUpdateMode::KEEP_HISTORY : SourceChanged ? EUpdateMode::RESET : EUpdateMode::NORMAL;
				Data.m_State.Update(Position, Time, Speed, Lifetime(m_Style, m_Length, Speed), Mode);
				return Data.m_State;
			}

			bool HasSample(int ClientId) const
			{
				return m_apPlayers[ClientId] && m_apPlayers[ClientId]->m_PositionSource >= 0;
			}

			void ResetPlayer(int ClientId)
			{
				if(!HasSample(ClientId))
					return;
				m_apPlayers[ClientId]->m_State.Reset();
				m_apPlayers[ClientId]->m_PositionSource = -1;
			}

			CPixelNoiseCache *PixelNoiseCache()
			{
				if(m_Style != STYLE_PIXEL)
					return nullptr;
				if(!m_pPixelNoiseCache)
					m_pPixelNoiseCache = std::make_unique<CPixelNoiseCache>();
				return m_pPixelNoiseCache.get();
			}
		};

	private:
		std::optional<SRun> m_Run;

	public:
		bool Active() const { return m_Run.has_value(); }
		void Stop() { m_Run.reset(); }

		SRun &BeginFrame(int Style, int Length, int Dummy)
		{
			if(!m_Run)
				m_Run.emplace(Style, Length);
			else if(m_Run->m_Style != Style || m_Run->m_Length != Length)
			{
				// 拖动长度滑块只清历史，保留已分配的玩家和几何缓冲。
				for(int ClientId = 0; ClientId < MAX_CLIENTS; ++ClientId)
					m_Run->ResetPlayer(ClientId);
				m_Run->m_Clock.Reset();
				m_Run->m_Dummy = -1;
				if(Style != STYLE_PIXEL)
					m_Run->m_pPixelNoiseCache.reset();
			}
			m_Run->m_DummyChanged = m_Run->m_Dummy >= 0 && m_Run->m_Dummy != Dummy;
			m_Run->m_Dummy = Dummy;
			m_Run->m_Style = Style;
			m_Run->m_Length = Length;
			return *m_Run;
		}

		template<typename TIsActive, typename TForEachDeath>
		void OnNewSnapshot(bool Enabled, TIsActive &&IsActive, TForEachDeath &&ForEachDeath)
		{
			if(!Enabled)
			{
				Stop();
				return;
			}
			if(!m_Run)
				return;

			// 角色可能在两帧之间死亡并重生，仍需读取本次快照里的死亡事件。
			bool HasPlayers = false;
			for(int ClientId = 0; ClientId < MAX_CLIENTS; ++ClientId)
			{
				if(!m_Run->HasSample(ClientId))
					continue;
				if(!IsActive(ClientId))
					m_Run->ResetPlayer(ClientId);
				else
					HasPlayers = true;
			}
			if(!HasPlayers)
				return;
			ForEachDeath([this](int ClientId) {
				if(ClientId >= 0 && ClientId < MAX_CLIENTS)
					m_Run->ResetPlayer(ClientId);
			});
		}
	};
} // namespace qm_tee_trail

class CTrails : public CComponent
{
public:
	CTrails() = default;
	int Sizeof() const override { return sizeof(*this); }
	void OnRender() override;
	void OnReset() override;
	void OnNewSnapshot() override;
	void OnShutdown() override { OnReset(); }
	bool Active() const { return m_Runtime.Active(); }

	enum COLORMODES
	{
		COLORMODE_SOLID = 1,
		COLORMODE_TEE,
		COLORMODE_RAINBOW,
		COLORMODE_SPEED,
		COLORMODE_RANDOM,
	};

private:
	qm_tee_trail::CTrailRuntime m_Runtime;
	void RenderTeeTrails();
};

#endif
