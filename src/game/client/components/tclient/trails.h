#ifndef GAME_CLIENT_COMPONENTS_TCLIENT_TRAILS_H
#define GAME_CLIENT_COMPONENTS_TCLIENT_TRAILS_H

#include <base/color.h>

#include <engine/gfx/material.h>
#include <engine/shared/protocol.h>

#include <game/client/client_scene.h>
#include <game/client/component.h>
#include <game/client/components/qmclient/tee_trail_styles.h>
#include <game/client/components/tclient/qm_tee_trail.h>

#include <array>
#include <memory>
#include <new>

// 只为参与绘制的玩家按需创建历史。稳定名单只比较位集，切换视角不会搬动存活的队列。
class CTrailHistories
{
	std::array<std::unique_ptr<qm_tee_trail::CTrailState>, MAX_CLIENTS> m_apStates;
	CClientScene::CIds m_Tracked;

public:
	const CClientScene::CIds &Tracked() const { return m_Tracked; }
	bool Select(const CClientScene::CIds &Next)
	{
		if(Next.Members() == m_Tracked.Members())
			return true;

		// 在推进时钟或采样前准备整批历史。失败时旧名单中的每条轨迹都留在同一帧。
		try
		{
			for(int Id : Next)
				if(!m_apStates[Id])
					m_apStates[Id] = std::make_unique<qm_tee_trail::CTrailState>();
		}
		catch(const std::bad_alloc &)
		{
			for(int Id : Next)
				if(!m_Tracked.Contains(Id))
					m_apStates[Id].reset();
			return false;
		}
		for(int Id : m_Tracked)
			if(!Next.Contains(Id))
				m_apStates[Id].reset();
		m_Tracked = Next;
		return true;
	}
	void Reset(int Id) { State(Id).Reset(); }
	qm_tee_trail::CTrailState &State(int Id) { return *m_apStates[Id]; }
};

class CTrails : public CComponent
{
public:
	CTrails() = default;
	int Sizeof() const override { return sizeof(*this); }
	void OnRender() override;
	void OnReset() override;
	void OnNewSnapshot() override;

	enum COLORMODES
	{
		COLORMODE_SOLID = 1,
		COLORMODE_TEE,
		COLORMODE_RAINBOW,
		COLORMODE_SPEED,
		COLORMODE_RANDOM,
	};

private:
	CTrailHistories m_Histories;
	CClientScene::CIds m_Local;
	qm_tee_trail::CTrailClock m_Clock;
	int m_aPositionSources[MAX_CLIENTS] = {};
	std::vector<CTrailPart> m_vTrail;
	std::vector<IGraphics::TSolidQuad> m_vSplitGlow;
	material::CSolidMesh m_Frame;
	std::unique_ptr<qm_tee_trail::CPixelNoiseCache> m_pPixelNoiseCache;
	int m_LastDummy = -1;
	int m_LastStyle = -1;
	int m_LastLength = -1;
	void UpdateHistories(int Style, double Time, bool DummyChanged);
	void RenderTeeTrails();
};

#endif
