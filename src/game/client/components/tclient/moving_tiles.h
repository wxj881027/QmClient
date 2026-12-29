#ifndef GAME_CLIENT_COMPONENTS_TCLIENT_MOVING_TILES_H
#define GAME_CLIENT_COMPONENTS_TCLIENT_MOVING_TILES_H

#include <game/client/component.h>
#include <game/map/map_load_task.h>
#include <game/map/qm_moving_tiles.h>
#include <game/qm_axiom_quad_collision.h>

#include <optional>
#include <vector>

class CMovingTiles : public CComponent
{
	struct SQuad
	{
		const CQuad *m_pQuad;
		qm_axiom::CQuadAnimation::STracks m_Tracks;
		bool m_UseEntityColor;
	};
	struct SLayer
	{
		const CMapItemGroup *m_pClipGroup;
		int m_Image;
		int m_Tile;
		EQmMovingTileType m_Type = EQmMovingTileType::NONE;
		bool m_RequiresMovingWater = false;
		std::vector<SQuad> m_vQuads;
	};

	bool ShouldRenderMovingWater() const;
	void Reset();
	CMapLoadTask PrepareMap();
	void Render(const std::vector<SLayer> &vLayers);

	// 两个渲染位置共用背景组件的地图缓存，只遍历一次地图。
	COptionalMapPreparation m_MapPreparation;
	bool m_Ready = false;
	bool m_HasRequiresMovingWaterQuads = false;
	std::vector<SLayer> m_vBackground;
	std::vector<SLayer> m_vForeground;
	qm_axiom::CQuadAnimation m_Animation;
	bool m_RenderAbove;
	std::optional<double> m_ViewSeconds;

public:
	explicit CMovingTiles(bool Above) :
		m_RenderAbove(Above)
	{
	}

	void OnStateChange(int NewState, int OldState) override;
	void OnMapLoad() override;
	void OnRender() override;
	void SetViewPlaybackTime(double Seconds) { m_ViewSeconds = Seconds; }
	void ClearViewPlaybackTime() { m_ViewSeconds.reset(); }

	int Sizeof() const override { return sizeof(*this); }
};

#endif
