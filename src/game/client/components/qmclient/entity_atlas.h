#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_ENTITY_ATLAS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_ENTITY_ATLAS_H

#include <base/color.h>

#include <engine/image.h>

#include <game/map/render_interfaces.h>

#include <array>
#include <memory>

class CMapImageDecodeJob;
class IEngine;
class IJob;
class IStorage;

enum EMapImageModType
{
	MAP_IMAGE_MOD_TYPE_DDNET = 0,
	MAP_IMAGE_MOD_TYPE_DDRACE,
	MAP_IMAGE_MOD_TYPE_RACE,
	MAP_IMAGE_MOD_TYPE_BLOCKWORLDS,
	MAP_IMAGE_MOD_TYPE_FNG,
	MAP_IMAGE_MOD_TYPE_VANILLA,
	MAP_IMAGE_MOD_TYPE_FDDRACE,

	MAP_IMAGE_MOD_TYPE_COUNT,
};


// 各图层共用一份已准备好的只读像素。只按图层顺序交出结果，上传和切换纹理由主线程负责。
class CEntityAtlasQueue
{
public:
	struct SStyle
	{
		EMapImageModType m_Mod;
		bool m_Masked;
		ColorRGBA m_FreezeTint;
	};
	enum class EResult
	{
		PENDING,
		READY,
		FAILED,
	};
	static constexpr int TUNE_COLORS = MAP_IMAGE_ENTITY_LAYER_TYPE_COUNT;

	CEntityAtlasQueue() = default;
	CEntityAtlasQueue(const CEntityAtlasQueue &) = delete;
	CEntityAtlasQueue &operator=(const CEntityAtlasQueue &) = delete;
	~CEntityAtlasQueue();

	// 移动砖使用独立的 2D 纹理。先从原图取色，再将静态图集的调校砖转灰。
	struct SMovingTiles
	{
		SStyle m_Style;
		std::array<COwnedImage, 256> m_aTiles;
		explicit SMovingTiles(const SStyle &Style) : m_Style(Style) {}
		void Prepare(const CImageInfo &Source, const IJob *pJob = nullptr);
	};
	static bool ValidTile(int Layer, bool Masked, EMapImageModType Mod, int Tile);
	static bool BuildTile(const CImageInfo &Source, COwnedImage &TileImage, int Layer, int Tile, const SStyle &Style);
	static std::shared_ptr<CMapImageDecodeJob> CreateDecodeJob(IStorage *pStorage, const char *pPath, bool Blank, std::shared_ptr<SMovingTiles> pMoving = {});
	static void PrepareSource(CImageInfo &Source);
	static bool Build(const CImageInfo &Source, CImageInfo &Atlas, int Step, const SStyle &Style, const IJob *pJob = nullptr);

	// 传入已经 PrepareSource 的只读图像。Reset 后运行中的任务仍持有自己的引用。
	bool Begin(std::shared_ptr<const CImageInfo> pSource, const SStyle &Style);
	void Reset();
	const CImageInfo *Source() const { return m_pSource.get(); }
	int Next() const { return m_Next; }
	bool CanOverlap() const { return m_pSource && m_Window > 1; }
	bool Prefetch(IEngine &Engine, bool NeedTune);
	// 当帧需要时，撤回未完成的当前图层并就地构建，不等待队列，也不影响已完成的后续图层。
	EResult Take(CImageInfo &Output, bool Required);

private:
	class CBuildJob;
	std::shared_ptr<const CImageInfo> m_pSource;
	std::array<std::shared_ptr<CBuildJob>, TUNE_COLORS + 1> m_apJobs;
	SStyle m_Style{};
	int m_Next = 0;
	int m_Window = 1;
};

#endif
