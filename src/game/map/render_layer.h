#ifndef GAME_MAP_RENDER_LAYER_H
#define GAME_MAP_RENDER_LAYER_H

#include <array>
#include <chrono>
#include <cstdint>

using offset_ptr_size = char *;
using offset_ptr = uintptr_t;
using offset_ptr32 = unsigned int;

#include <base/color.h>

#include <engine/graphics.h>

#include <game/map/envelope_manager.h>
#include <game/map/map_load_task.h>
#include <game/map/qm_entity_procedural.h>
#include <game/map/qm_outline_gradient.h>
#include <game/map/render_component.h>
#include <game/map/render_map.h>
#include <game/mapitems.h>
#include <game/mapitems_ex.h>

#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <vector>

// 一次 RenderTileLayer 提交：起始索引偏移与索引数量。
struct STileLayerDrawRange
{
	offset_ptr m_Offset;
	unsigned int m_Count;
};

// 把可见行区间折算成提交段：整层左右边界都在可见区时所有可见行连续，只有一段；
// 否则逐行合并相邻行。与渲染后端无关，可单独测量。
template<typename TOffsetAt, typename TQuadCountAt>
void QmBuildTileLayerDrawRanges(int Width, int X0, int X1, int Y0, int Y1, TOffsetAt OffsetAt, TQuadCountAt QuadCountAt, std::vector<STileLayerDrawRange> &vRanges)
{
	vRanges.clear();
	if(Width <= 0 || X0 < 0 || X0 >= X1 || X1 > Width || Y0 < 0 || Y0 >= Y1)
		return;

	if(X0 == 0 && X1 == Width)
	{
		const size_t StartIndex = (size_t)Y0 * (size_t)Width;
		const size_t EndIndex = (size_t)Y1 * (size_t)Width - 1;
		const offset_ptr Start = OffsetAt(StartIndex);
		const offset_ptr End = OffsetAt(EndIndex);
		dbg_assert(End >= Start, "Tile offsets are not monotone.");
		const unsigned int Count = (unsigned int)((End - Start) / sizeof(unsigned int)) + 6u * QuadCountAt(EndIndex);
		if(Count != 0)
			vRanges.push_back({Start, Count});
		return;
	}

	const int XR = X1 - 1;
	for(int y = Y0; y < Y1; ++y)
	{
		const size_t StartIndex = (size_t)y * (size_t)Width + (size_t)X0;
		const size_t EndIndex = (size_t)y * (size_t)Width + (size_t)XR;
		const offset_ptr RowStart = OffsetAt(StartIndex);
		const offset_ptr RowEnd = OffsetAt(EndIndex);
		dbg_assert(RowEnd >= RowStart, "Tile offsets are not monotone.");
		const unsigned int Count = (unsigned int)((RowEnd - RowStart) / sizeof(unsigned int)) + 6u * QuadCountAt(EndIndex);
		if(Count == 0)
			continue;
		if(!vRanges.empty())
		{
			STileLayerDrawRange &Last = vRanges.back();
			if(Last.m_Offset + (offset_ptr)Last.m_Count * sizeof(unsigned int) == RowStart &&
				std::numeric_limits<unsigned int>::max() - Last.m_Count >= Count)
			{
				Last.m_Count += Count;
				continue;
			}
		}
		vRanges.push_back({RowStart, Count});
	}
}

class CMapLayers;
class CMapItemLayerTilemap;
class CMapItemLayerQuads;
class IMap;
class CMapImages;

constexpr int BorderRenderDistance = 201;

class CClipRegion
{
public:
	CClipRegion() = default;
	CClipRegion(float X, float Y, float Width, float Height) :
		m_X(X), m_Y(Y), m_Width(Width), m_Height(Height) {}

	float m_X;
	float m_Y;
	float m_Width;
	float m_Height;
};

class CRenderLayerParams
{
public:
	int m_RenderType;
	int m_EntityOverlayVal;
	float m_EntityTime = 0.0f;
	vec2 m_EntityLocalPos{};
	vec2 m_Center;
	float m_Zoom;
	bool m_RenderText;
	bool m_RenderInvalidTiles;
	bool m_RenderTileBorder;
	// 仅供缩略图/编辑器预览使用：忽略 cl_background_show_tiles_layers、
	// cl_show_quads、gfx_high_detail 与 gfx_noclip，保证输出不受玩家画质设置影响。
	bool m_PreviewOnly = false;
	bool m_DebugRenderGroupClips;
	bool m_DebugRenderQuadClips;
	bool m_DebugRenderClusterClips;
	bool m_DebugRenderTileClips;
	bool m_DeferEntitySurfaceOutlines = false;
	// 只有地图时钟稳定时，才复用同一采样时刻的动态四边形。
	std::optional<std::chrono::nanoseconds> m_EnvelopeTime;
};

class CRenderLayer : public CRenderComponent
{
public:
	CRenderLayer(int GroupId, int LayerId, int Flags);
	virtual void OnInit(IGraphics *pGraphics, ITextRender *pTextRender, CRenderMap *pRenderMap, std::shared_ptr<CEnvelopeManager> &pEnvelopeManager, IMap *pMap, IMapImages *pMapImages, bool TileAndQuadBuffering);

	virtual CMapLoadTask Init() = 0;
	virtual CMapLoadTask Prepare() { return Init(); }
	virtual void Render(const CRenderLayerParams &Params) = 0;
	virtual bool DoRender(const CRenderLayerParams &Params) = 0;
	virtual bool IsValid() const { return true; }
	virtual bool IsGroup() const { return false; }
	virtual bool IsDesignLayer() const { return true; }
	virtual void Unload() = 0;

	bool IsVisibleInClipRegion(const std::optional<CClipRegion> &ClipRegion) const;
	int GetGroup() const { return m_GroupId; }
	int GetLayer() const { return m_LayerId; }

protected:
	bool m_TileAndQuadBuffering = true;
	int m_GroupId;
	int m_LayerId;
	int m_Flags;

	void UseTexture(IGraphics::CTextureHandle TextureHandle);
	virtual IGraphics::CTextureHandle GetTexture() const = 0;

	class IMap *m_pMap = nullptr;
	IMapImages *m_pMapImages = nullptr;
	std::shared_ptr<CEnvelopeManager> m_pEnvelopeManager;
	std::optional<CClipRegion> m_LayerClip;
};

class CRenderLayerGroup : public CRenderLayer
{
public:
	CRenderLayerGroup(int GroupId, const CMapItemGroup *pGroup);
	~CRenderLayerGroup() override = default;
	CMapLoadTask Init() override;
	void Render(const CRenderLayerParams &Params) override;
	bool DoRender(const CRenderLayerParams &Params) override;
	bool ApplyView(const CRenderLayerParams &Params, const std::array<float, 4> &aInterface);
	bool IsValid() const override { return m_pGroup != nullptr; }
	bool IsGroup() const override { return true; }
	void Unload() override {}

protected:
	IGraphics::CTextureHandle GetTexture() const override { return IGraphics::CTextureHandle(); }

	std::optional<std::array<float, 4>> ScreenForGroup(const CRenderLayerParams &Params, const std::array<float, 4> *pInterface = nullptr) const;
	bool ApplyClip(const CRenderLayerParams &Params, const std::array<float, 4> *pInterface);
	const CMapItemGroup *m_pGroup;
};

class CRenderLayerTile : public CRenderLayer
{
public:
	CRenderLayerTile(int GroupId, int LayerId, int Flags, const CMapItemLayerTilemap *pLayerTilemap);
	~CRenderLayerTile() override = default;
	void Render(const CRenderLayerParams &Params) override;
	bool DoRender(const CRenderLayerParams &Params) override;
	CMapLoadTask Init() override;
	void OnInit(IGraphics *pGraphics, ITextRender *pTextRender, CRenderMap *pRenderMap, std::shared_ptr<CEnvelopeManager> &pEnvelopeManager, IMap *pMap, IMapImages *pMapImages, bool TileAndQuadBuffering) override;

	CMapLoadTask Prepare() override;
	virtual int GetDataIndex() const;
	bool IsValid() const override
	{
		// 设计层上传 GPU 后会释放原始 tile 数据，有效性不能只看 map 数据。
		return m_pLayerTilemap != nullptr && m_pLayerTilemap->m_Width > 0 && m_pLayerTilemap->m_Height > 0 &&
		       (m_TileDataLoaded || (m_VisualTiles.has_value() && m_VisualTiles->m_BufferContainerIndex != -1));
	}
	void Unload() override;

protected:
	virtual void *GetRawData() const;
	template<class T>
	T *GetData() const;

	virtual ColorRGBA GetRenderColor(const CRenderLayerParams &Params) const;
	virtual bool RenderTileLayerProcedural(const CRenderLayerParams &Params) { return false; }
	virtual bool InitTileData();
	virtual void GetTileData(unsigned char *pIndex, unsigned char *pFlags, int *pAngleRotate, unsigned int x, unsigned int y, int CurOverlay) const;
	IGraphics::CTextureHandle GetTexture() const override { return m_TextureHandle; }
	const CTile *m_pTiles = nullptr;

private:
	IGraphics::CTextureHandle m_TextureHandle;
	bool m_TileDataLoaded = false;

protected:
	class CTileLayerVisuals : public CRenderComponent
	{
	public:
		CTileLayerVisuals()
		{
			m_Width = 0;
			m_Height = 0;
			m_BufferContainerIndex = -1;
			m_BufferObjectIndex = -1;
			m_IsTextured = false;
		}

		bool Init(unsigned int Width, unsigned int Height);
		void Unload();

		class CTileVisual
		{
		public:
			CTileVisual() :
				m_QuadOffsetAndDrawFlag(0) {}

		private:
			// 偏移按四边形计数，最高位保留给绘制状态。
			static constexpr offset_ptr32 DRAW_FLAG = 0x80000000u;
			static constexpr offset_ptr32 QUAD_OFFSET_MASK = ~DRAW_FLAG;
			offset_ptr32 m_QuadOffsetAndDrawFlag;

		public:
			bool DoDraw() const
			{
				return (m_QuadOffsetAndDrawFlag & DRAW_FLAG) != 0;
			}

			void Draw(bool SetDraw)
			{
				m_QuadOffsetAndDrawFlag = (SetDraw ? DRAW_FLAG : 0u) | (m_QuadOffsetAndDrawFlag & QUAD_OFFSET_MASK);
			}

			offset_ptr IndexBufferByteOffset() const
			{
				return static_cast<offset_ptr>(m_QuadOffsetAndDrawFlag & QUAD_OFFSET_MASK) * 6 * sizeof(uint32_t);
			}

			void SetIndexBufferByteOffset(offset_ptr32 QuadOffset)
			{
				m_QuadOffsetAndDrawFlag = QuadOffset | (m_QuadOffsetAndDrawFlag & DRAW_FLAG);
			}

			void AddIndexBufferByteOffset(offset_ptr32 QuadOffset)
			{
				m_QuadOffsetAndDrawFlag = ((m_QuadOffsetAndDrawFlag & QUAD_OFFSET_MASK) + QuadOffset) | (m_QuadOffsetAndDrawFlag & DRAW_FLAG);
			}
		};

		// 图内每个块记录首个四边形，末尾哨兵指向边框数据之前。
		std::vector<offset_ptr32> m_vBlockOffsets;
		bool m_HasRepeatedTiles = false;

		struct SDrawBatch
		{
			std::array<int, 4> m_aBlocks{};
			std::vector<char *> m_vpOffsets;
			std::vector<unsigned int> m_vCounts;
		};

		// 主视图与小窗可各自保留一组块范围。同一范围的裁剪、颜色和投影仍逐次提交。
		std::array<SDrawBatch, 2> m_aDrawBatches;
		unsigned int m_RecentBatch = 0;
		SDrawBatch &DrawBatch(int X0, int Y0, int X1, int Y1, std::vector<STileLayerDrawRange> &vScratch);

		CTileVisual m_BorderTopLeft;
		CTileVisual m_BorderTopRight;
		CTileVisual m_BorderBottomRight;
		CTileVisual m_BorderBottomLeft;

		CTileVisual m_BorderKillTile; // end of map kill tile -- game layer only

		std::vector<CTileVisual> m_vBorderTop;
		std::vector<CTileVisual> m_vBorderLeft;
		std::vector<CTileVisual> m_vBorderRight;
		std::vector<CTileVisual> m_vBorderBottom;

		unsigned int m_Width;
		unsigned int m_Height;
		int m_BufferContainerIndex;
		// container 创建失败时仍保留 BO，只有删除返回后才清除身份。
		int m_BufferObjectIndex;
		bool m_IsTextured;
	};

	using FTileFilter = std::function<bool(unsigned char Index, unsigned char Flags, int AngleRotate, unsigned int x, unsigned int y, int CurOverlay)>;
	CMapLoadTask UploadTileData(std::optional<CTileLayerVisuals> &VisualsOptional, int CurOverlay, bool AddAsSpeedup, bool IsGameLayer = false, FTileFilter Filter = {}, bool ForceUntextured = false, std::optional<size_t> TileCount = std::nullopt);

	virtual void RenderTileLayerWithTileBuffer(const ColorRGBA &Color, const CRenderLayerParams &Params);
	virtual void RenderTileLayerNoTileBuffer(const ColorRGBA &Color, const CRenderLayerParams &Params);

	void RenderTileLayer(const ColorRGBA &Color, const CRenderLayerParams &Params, CTileLayerVisuals *pTileLayerVisuals = nullptr);
	void RenderTileBorder(const ColorRGBA &Color, int BorderX0, int BorderY0, int BorderX1, int BorderY1, CTileLayerVisuals *pTileLayerVisuals);
	void RenderKillTileBorder(const ColorRGBA &Color);

	std::vector<STileLayerDrawRange> m_vRenderTileLayerRanges;

	std::optional<CRenderLayerTile::CTileLayerVisuals> m_VisualTiles;
	const CMapItemLayerTilemap *m_pLayerTilemap;
	ColorRGBA m_Color;
};

class CRenderLayerQuads : public CRenderLayer
{
public:
	CRenderLayerQuads(int GroupId, int LayerId, int Flags, const CMapItemLayerQuads *pLayerQuads);
	void OnInit(IGraphics *pGraphics, ITextRender *pTextRender, CRenderMap *pRenderMap, std::shared_ptr<CEnvelopeManager> &pEnvelopeManager, IMap *pMap, IMapImages *pMapImages, bool TileAndQuadBuffering) override;
	CMapLoadTask Init() override;
	bool IsValid() const override { return m_pLayerQuads->m_NumQuads > 0 && m_pQuads; }
	void Render(const CRenderLayerParams &Params) override;
	bool DoRender(const CRenderLayerParams &Params) override;
	void Unload() override;

protected:
	IGraphics::CTextureHandle GetTexture() const override { return m_TextureHandle; }

	class CQuadLayerVisuals : public CRenderComponent
	{
	public:
		void Unload();

		int m_BufferContainerIndex = -1;
		// container 创建失败时仍保留 BO，只有删除返回后才清除身份。
		int m_BufferObjectIndex = -1;
	};
	void RenderQuadLayer(float Alpha, const CRenderLayerParams &Params);
	bool AllQuadsOpaqueNoTexture();

	std::optional<CRenderLayerQuads::CQuadLayerVisuals> m_VisualQuad;
	const CMapItemLayerQuads *m_pLayerQuads;
	// 缓冲路径随顶点上传统计不透明性，立即模式首次需要时再扫描。
	bool m_OpaqueChecked = false;
	bool m_AllQuadsOpaque = false;

	class CQuadCluster
	{
	public:
		bool m_Grouped;
		int m_StartIndex;
		int m_NumQuads;

		struct SAnimation
		{
			int m_PosEnv = -1;
			int m_PosEnvOffset = 0;
			int m_ColorEnv = -1;
			int m_ColorEnvOffset = 0;
			bool operator==(const SAnimation &) const = default;
		};
		struct SBounds
		{
			vec2 m_Min;
			vec2 m_Max;
		};

		// 混合簇仅保留每个四边形的包络参数，顶点数据上传后不再借用地图原始缓冲。
		SAnimation m_Animation;
		std::vector<SAnimation> m_vAnimations;
		std::vector<SBounds> m_vBlocks;
		std::vector<SQuadRenderInfo> m_vQuadRenderInfo;
		std::optional<CClipRegion> m_ClipRegion;
		std::optional<std::chrono::nanoseconds> m_PreparedTime;
		uint64_t m_PreparedRevision = 0;
		float m_PreparedAlpha = 0.0f;
		bool m_AnyVisible = false;
	};
	CMapLoadTask CalculateClipping(CQuadCluster &QuadCluster);
	CMapLoadTask CalculateQuadClipping(CQuadCluster &QuadCluster, float aQuadOffsetMin[2], float aQuadOffsetMax[2], bool &Available) const;

	std::vector<CQuadCluster> m_vQuadClusters;
	const CQuad *m_pQuads = nullptr;

private:
	IGraphics::CTextureHandle m_TextureHandle;
};

class CRenderLayerEntityBase : public CRenderLayerTile
{
public:
	struct SSharedSurfaceTopology
	{
		std::vector<unsigned> m_vCells;
		unsigned m_Visibility = ~0u;
	};

	CRenderLayerEntityBase(int GroupId, int LayerId, int Flags, const CMapItemLayerTilemap *pLayerTilemap);
	~CRenderLayerEntityBase() override = default;
	bool DoRender(const CRenderLayerParams &Params) override;
	void SetSharedSurfaceTopology(const std::shared_ptr<SSharedSurfaceTopology> &pTopology) { m_pSharedSurfaceTopology = pTopology; }
	void SetProceduralSurfaceTele(const CMapItemLayerTilemap *pTele);
	void RenderSurfaceOutlines(const CRenderLayerParams &Params);

protected:
	ColorRGBA GetRenderColor(const CRenderLayerParams &Params) const override { return ColorRGBA(1.0f, 1.0f, 1.0f, Params.m_EntityOverlayVal / 100.0f); }
	IGraphics::CTextureHandle GetTexture() const override;
	// 实体层在运行期仍要读取 tile 数据，不能在上传 GPU 后释放。
	bool IsDesignLayer() const override { return false; }
	CMapLoadTask BuildProceduralGrid();
	CMapLoadTask PrepareProceduralMarkers();
	unsigned ProceduralSurfaceVisibility() const;
	CMapLoadTask UpdateProceduralSurfaceTopology(bool NeedGradientRegions = false);
	void EnsureProceduralSurfaceTopology(bool NeedGradientRegions = false);
	void UnloadProceduralSurfaces();
	void UnloadDistantSurfaces();
	void RenderSpecialEntityTileLayers(const CRenderLayerParams &Params,
		const ColorRGBA &BaseColor,
		std::optional<CTileLayerVisuals> &Death,
		std::optional<CTileLayerVisuals> &Freeze,
		std::optional<CTileLayerVisuals> &Unfreeze,
		std::optional<CTileLayerVisuals> &DeepFreeze,
		std::optional<CTileLayerVisuals> &DeepUnfreeze,
		std::optional<CTileLayerVisuals> &Start,
		std::optional<CTileLayerVisuals> &Finish);
	void RenderSpecialEntityTilemap(const CRenderLayerParams &Params, int TileRenderFlags, const ColorRGBA &BaseColor);
	void RenderProceduralEntities(const CRenderLayerParams &Params);
	void RenderProceduralEntitiesGpu(const CRenderLayerParams &Params);
	bool ShouldRenderProceduralWallFill(const CRenderLayerParams &Params);
	void RenderProceduralWallFills(const CRenderLayerParams &Params);
	bool UseDistantProceduralSurfaces(bool Walls);
	CMapLoadTask PrepareDistantProceduralSurfaces(const CQmEntityOverlayBuildPlan &Plan, const std::array<size_t, 2> &aWallCounts);
	bool RenderBufferedProceduralSurfaces(const CRenderLayerParams &Params, bool Walls);
	bool UseProceduralWallSurface() const;
	void RenderProceduralMarkers(const CRenderLayerParams &Params);
	struct SQmEntityBatchPalette
	{
		std::array<ColorRGBA, CQmEntityOverlayBuildPlan::NUM_CATEGORIES> m_aCategories{};
		std::array<ColorRGBA, 4> m_aDigits{};
		std::array<ColorRGBA, 2> m_aWalls{};
	};
	// 墙和实体各保留主视图、小窗最近两组世界坐标矩形。调色板和着色参数不进缓存。
	struct SSurfaceView
	{
		int m_StartX, m_StartY, m_EndX, m_EndY;
		unsigned m_Categories;
		bool m_Rounded;
		bool operator==(const SSurfaceView &) const = default;
	};
	struct SSurfaceBatches
	{
		struct SBatch
		{
			std::optional<SSurfaceView> m_View;
			std::vector<IGraphics::SProceduralEntityInstance> m_vInstances;
			IGraphics::CProceduralEntitySurface m_Surface;

			void Invalidate()
			{
				m_View.reset();
				m_Surface.Recycle(m_vInstances);
			}
		};
		std::array<SBatch, 2> m_aBatches;
		unsigned m_Recent = 0;
	};
	SSurfaceBatches m_SurfaceFills;
	SSurfaceBatches m_SurfaceWalls;
	template<typename F>
	void RenderSurfaceBatch(SSurfaceBatches &Batches, const SSurfaceView &View, const CRenderLayerParams &Params, const SQmEntityBatchPalette &Palette, F &&Build);
	void DrawProceduralEntityBatch(const CRenderLayerParams &Params, const SQmEntityBatchPalette &Palette, std::span<const IGraphics::SProceduralEntityInstance> Instances, const IGraphics::CProceduralEntitySurface *pSurface = nullptr);
	void FlushProceduralEntityBatch(const CRenderLayerParams &Params, const SQmEntityBatchPalette &Palette);
	// 七段数字走同一条实体批量管线：每个亮段一个带圆角的 quad。
	void RenderSdfDigits(unsigned char Value, float CenterX, float CenterY, const CRenderLayerParams &Params, const SQmEntityBatchPalette &Palette);

	// 每格只保留材质。可见性、邻接、接缝及圆角由下方共享拓扑计算。
	std::vector<uint8_t> m_vProceduralGrid;
	qm_outline::CRegions m_GradientRegions;
	std::vector<uint32_t> m_vProceduralSurfaceTopology;
	CQmEntitySurfaceEdges m_ProceduralSurfaceEdges;
	CQmEntityCellSet m_ProceduralFillCells;
	CQmEntityWallRuns m_ProceduralWallRuns;
	std::array<std::optional<CTileLayerVisuals>, CQmEntityOverlayBuildPlan::NUM_CATEGORIES + 2> m_aDistantSurfaces;
	bool m_DistantSurfacesReady = false;
	std::vector<ivec2> m_vProceduralMarkers;
	const CMapItemLayerTilemap *m_pProceduralSurfacePeer = nullptr;
	int m_ProceduralSurfacePeerData = -1;
	int m_ProceduralSurfaceTeleData = -1;
	bool m_ProceduralSurfacePeerIsFront = false;
	std::shared_ptr<SSharedSurfaceTopology> m_pSharedSurfaceTopology;
	unsigned m_ProceduralSurfaceVisibility = ~0u;
	std::optional<CTileLayerVisuals> m_VisualTilesWithoutWalls;
	std::optional<CTileLayerVisuals> m_VisualTilesWithoutMarkers;
	std::vector<IGraphics::SProceduralEntityInstance> m_vProceduralEntityInstances;
	ivec2 m_ProceduralGridSize{};
	bool m_ProceduralGridBuilt = false;
	bool m_HasWallTiles = false;
};

class CRenderLayerEntityGame final : public CRenderLayerEntityBase
{
public:
	CRenderLayerEntityGame(int GroupId, int LayerId, int Flags, const CMapItemLayerTilemap *pLayerTilemap);
	void Render(const CRenderLayerParams &Params) override;
	void SetProceduralSurfacePeer(const CMapItemLayerTilemap *pFront);
	CMapLoadTask Init() override;
	void Unload() override;

protected:
	void RenderTileLayerWithTileBuffer(const ColorRGBA &Color, const CRenderLayerParams &Params) override;
	void RenderTileLayerNoTileBuffer(const ColorRGBA &Color, const CRenderLayerParams &Params) override;

private:
	void RenderProceduralKillBorder(const CRenderLayerParams &Params);
	ColorRGBA GetDeathBorderColor() const;
	std::optional<CRenderLayerTile::CTileLayerVisuals> m_VisualTilesDeath;
	std::optional<CRenderLayerTile::CTileLayerVisuals> m_VisualTilesFreeze;
	std::optional<CRenderLayerTile::CTileLayerVisuals> m_VisualTilesUnfreeze;
	std::optional<CRenderLayerTile::CTileLayerVisuals> m_VisualTilesDeepFreeze;
	std::optional<CRenderLayerTile::CTileLayerVisuals> m_VisualTilesDeepUnfreeze;
	std::optional<CRenderLayerTile::CTileLayerVisuals> m_VisualTilesStart;
	std::optional<CRenderLayerTile::CTileLayerVisuals> m_VisualTilesFinish;
};

class CRenderLayerEntityFront final : public CRenderLayerEntityBase
{
public:
	CRenderLayerEntityFront(int GroupId, int LayerId, int Flags, const CMapItemLayerTilemap *pLayerTilemap);
	void Render(const CRenderLayerParams &Params) override;
	void SetProceduralSurfacePeer(const CMapItemLayerTilemap *pGame);
	int GetDataIndex() const override;
	CMapLoadTask Init() override;
	void Unload() override;

protected:
	void RenderTileLayerWithTileBuffer(const ColorRGBA &Color, const CRenderLayerParams &Params) override;
	void RenderTileLayerNoTileBuffer(const ColorRGBA &Color, const CRenderLayerParams &Params) override;

private:
	std::optional<CRenderLayerTile::CTileLayerVisuals> m_VisualTilesDeath;
	std::optional<CRenderLayerTile::CTileLayerVisuals> m_VisualTilesFreeze;
	std::optional<CRenderLayerTile::CTileLayerVisuals> m_VisualTilesUnfreeze;
	std::optional<CRenderLayerTile::CTileLayerVisuals> m_VisualTilesDeepFreeze;
	std::optional<CRenderLayerTile::CTileLayerVisuals> m_VisualTilesDeepUnfreeze;
	std::optional<CRenderLayerTile::CTileLayerVisuals> m_VisualTilesStart;
	std::optional<CRenderLayerTile::CTileLayerVisuals> m_VisualTilesFinish;
};

class CRenderLayerEntityTele final : public CRenderLayerEntityBase
{
public:
	CRenderLayerEntityTele(int GroupId, int LayerId, int Flags, const CMapItemLayerTilemap *pLayerTilemap);
	void SetProceduralSurfacePeers(const CMapItemLayerTilemap *pGame, const CMapItemLayerTilemap *pFront);
	int GetDataIndex() const override;
	CMapLoadTask Init() override;
	void Unload() override;

protected:
	bool InitTileData() override;
	bool RenderTileLayerProcedural(const CRenderLayerParams &Params) override;
	void RenderTileLayerWithTileBuffer(const ColorRGBA &Color, const CRenderLayerParams &Params) override;
	void RenderTileLayerNoTileBuffer(const ColorRGBA &Color, const CRenderLayerParams &Params) override;
	void GetTileData(unsigned char *pIndex, unsigned char *pFlags, int *pAngleRotate, unsigned int x, unsigned int y, int CurOverlay) const override;

private:
	static constexpr char TELE_GLYPHS[] = "0123456789";
	static constexpr int TELE_GLYPH_CELL = 64;
	static constexpr int TELE_GLYPH_COLUMNS = 8;
	CMapLoadTask PrepareGlyphSdf();
	bool EnsureGlyphSdf();
	CMapLoadTask m_GlyphSdfTask;
	bool DrawGlyphSdfLabel(const char *pLabel, vec2 Center, float FontSize, float PixelSize, ColorRGBA Color);
	std::array<ivec2, sizeof(TELE_GLYPHS) - 1> m_aGlyphSizes{};
	IGraphics::CTextureHandle m_GlyphSdf;
	std::optional<uint64_t> m_GlyphSdfRevision;
	std::optional<CRenderLayerTile::CTileLayerVisuals> m_VisualCheckpointTiles;
	std::optional<CRenderLayerTile::CTileLayerVisuals> m_VisualTeleNumbers;
	std::optional<CRenderLayerTile::CTileLayerVisuals> m_VisualCheckpointNumbers;
	bool m_HasCheckpointTiles = false;
	const CTeleTile *m_pTeleTiles = nullptr;
	std::array<int, 2> m_aProceduralSurfacePeerData{-1, -1};
	CQmEntityTeleCells m_ProceduralTeleCells;
	qm_outline::CRegions m_TeleGradientRegions;
};

class CRenderLayerEntitySpeedup final : public CRenderLayerEntityBase
{
public:
	CRenderLayerEntitySpeedup(int GroupId, int LayerId, int Flags, const CMapItemLayerTilemap *pLayerTilemap);
	int GetDataIndex() const override;
	CMapLoadTask Init() override;
	void Unload() override;

protected:
	bool InitTileData() override;
	bool RenderTileLayerProcedural(const CRenderLayerParams &Params) override;
	void RenderTileLayerWithTileBuffer(const ColorRGBA &Color, const CRenderLayerParams &Params) override;
	void RenderTileLayerNoTileBuffer(const ColorRGBA &Color, const CRenderLayerParams &Params) override;
	void GetTileData(unsigned char *pIndex, unsigned char *pFlags, int *pAngleRotate, unsigned int x, unsigned int y, int CurOverlay) const override;
	IGraphics::CTextureHandle GetTexture() const override;

private:
	struct CProceduralArrow
	{
		ivec2 m_Tile;
		vec2 m_Direction;
	};
	void RenderNumbers(const ColorRGBA &Color, const CRenderLayerParams &Params, bool Procedural);
	std::vector<CProceduralArrow> m_vProceduralArrows;
	std::optional<CRenderLayerTile::CTileLayerVisuals> m_VisualForce;
	std::optional<CRenderLayerTile::CTileLayerVisuals> m_VisualMaxSpeed;
	const CSpeedupTile *m_pSpeedupTiles = nullptr;
};

class CRenderLayerEntitySwitch final : public CRenderLayerEntityBase
{
public:
	CRenderLayerEntitySwitch(int GroupId, int LayerId, int Flags, const CMapItemLayerTilemap *pLayerTilemap);
	int GetDataIndex() const override;
	CMapLoadTask Init() override;
	void Unload() override;

protected:
	bool InitTileData() override;
	void RenderTileLayerWithTileBuffer(const ColorRGBA &Color, const CRenderLayerParams &Params) override;
	void RenderTileLayerNoTileBuffer(const ColorRGBA &Color, const CRenderLayerParams &Params) override;
	void GetTileData(unsigned char *pIndex, unsigned char *pFlags, int *pAngleRotate, unsigned int x, unsigned int y, int CurOverlay) const override;
	IGraphics::CTextureHandle GetTexture() const override;

private:
	std::optional<CRenderLayerTile::CTileLayerVisuals> m_VisualSwitchNumberTop;
	std::optional<CRenderLayerTile::CTileLayerVisuals> m_VisualSwitchNumberBottom;
	std::optional<CRenderLayerTile::CTileLayerVisuals> m_VisualTilesFreeze;
	std::optional<CRenderLayerTile::CTileLayerVisuals> m_VisualTilesUnfreeze;
	std::optional<CRenderLayerTile::CTileLayerVisuals> m_VisualTilesDeepFreeze;
	std::optional<CRenderLayerTile::CTileLayerVisuals> m_VisualTilesDeepUnfreeze;
	const CSwitchTile *m_pSwitchTiles = nullptr;
};

class CRenderLayerEntityTune final : public CRenderLayerEntityBase
{
public:
	CRenderLayerEntityTune(int GroupId, int LayerId, int Flags, const CMapItemLayerTilemap *pLayerTilemap);
	int GetDataIndex() const override;
	CMapLoadTask Init() override;

protected:
	bool InitTileData() override;
	void RenderTileLayerNoTileBuffer(const ColorRGBA &Color, const CRenderLayerParams &Params) override;
	void GetTileData(unsigned char *pIndex, unsigned char *pFlags, int *pAngleRotate, unsigned int x, unsigned int y, int CurOverlay) const override;
	IGraphics::CTextureHandle GetTexture() const override;

private:
	const CTuneTile *m_pTuneTiles = nullptr;
	mutable CTuneColorMapper m_TuneColorMapper;
};
#endif
