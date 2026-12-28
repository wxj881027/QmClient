/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_MAPLAYERS_H
#define GAME_CLIENT_COMPONENTS_MAPLAYERS_H

#include <game/client/component.h>
#include <game/client/components/envelope_state.h>
#include <game/map/map_renderer.h>

class CCamera;
class CLayers;
class CMapImages;
class ColorRGBA;

class CMapLayers : public CComponent
{
	// TClient
	friend class CScriptRunner;
	friend class COutlines;

	friend class CBackground;
	friend class CMenuBackground;

	// 图层来源与渲染模式。protected：派生类（如菜单背景、地图预览渲染器）
	// 需要注入独立的 CLayers/CMapImages 来源。
protected:
	CLayers *m_pLayers = nullptr;
	CMapImages *m_pImages = nullptr;
	ERenderType m_Type;
	bool m_OnlineOnly;
	void RenderWithCamera(const vec2 &Center, float Zoom, std::optional<ERenderType> RenderType = std::nullopt);

public:
	CMapLayers(ERenderType Type, bool OnlineOnly = true);
	int Sizeof() const override { return sizeof(*this); }
	void OnInit() override;
	void OnRender() override;
	void OnMapLoad() override;
	void OnStateChange(int NewState, int OldState) override;
	bool AdvanceMapLoad(int MaxLayers = 2, CMapLoadTask::TClock::time_point Deadline = CMapLoadTask::TClock::time_point::max());
	// 离线地图缓存逐出时，必须在图形接口仍存活期间释放图层 GPU 资源。
	void UnloadMap();
	void RenderCustom(const vec2 &Center, float Zoom);
	void RenderCustomWithCamera(const vec2 &Center, float Zoom, std::optional<ERenderType> RenderType = std::nullopt);
	void SwapState(CMapLayers &Other);

	virtual CCamera *GetCurCamera();

	// QmClient: 供菜单背景等调用方判断图层是否已经可以渲染，避免加载期间误报渲染成功。
	bool IsMapLoaded() const { return m_MapLoaded; }

	// QmClient: 离线用途（地图预览等）覆盖实体叠加透明度；>=0 时生效，
	// 100 = 只渲染实体层（贴图层与四边形全部跳过，引擎既有语义）。
protected:
	int m_EntityOverlayValOverride = -1;
	// 预览渲染参数：忽略玩家画质开关，保证缩略图输出稳定。
	bool m_PreviewOnly = false;

public:
	void SetPreviewOnly(bool PreviewOnly) { m_PreviewOnly = PreviewOnly; }
	CEnvelopeState &EnvEvaluator() { return m_EnvEvaluator; }

private:
	CRenderLayerParams ViewParams(const vec2 &Center, float Zoom, ERenderType RenderType, int Overlay) const;
	CMapRenderer m_MapRenderer;
	CEnvelopeState m_EnvEvaluator;
	bool m_MapLoaded = false;
	bool m_MapLoadInProgress = false;
	double m_LoadLayerCpuMs = 0.0;
	double m_LoadLayerPeakMs = 0.0;
	uint64_t m_LoadLayerPeakFrame = 0;
	unsigned m_LoadLayerSlices = 0;
};

#endif
