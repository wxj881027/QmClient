/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_MAPIMAGES_H
#define GAME_CLIENT_COMPONENTS_MAPIMAGES_H

#include <base/color.h>

#include <engine/console.h>
#include <engine/graphics.h>

#include <game/client/component.h>
#include <game/map/map_load_task.h>
#include <game/map/render_interfaces.h>
#include <game/mapitems.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>

class CMapImageDecodeJob;
class CQmEntityPrewarmBuildJob;
class IJob;
class CLayers;
class IMap;
class CGameInfo;

// 仅 quad 图的渲染纹理尺寸上限：巨型背景 quad（可达 24000x16000、1.5 GB
// 原始像素）全尺寸上传既超过常见显存与后端纹理上限，又让加载多等数秒；
// 它只铺满屏幕，4096 已覆盖 4K 显示，与编辑器延后纹理和菜单背景既有先例一致。
// tile 图集 UV 依赖原始尺寸，不走此上限。调用方配置可进一步收紧，但不能放宽。
inline int MapImageQuadMaxDimension(int ConfiguredMaxDimension)
{
	constexpr int MaxQuadTextureDimension = 4096;
	return ConfiguredMaxDimension > 0 ? std::min(ConfiguredMaxDimension, MaxQuadTextureDimension) : MaxQuadTextureDimension;
}

struct SMapImageDecodeStart
{
	enum class EResult
	{
		NO_JOB,
		RESOURCE_FAILED,
		REJECTED,
		STARTED,
	};

	EResult m_Result = EResult::NO_JOB;
	std::shared_ptr<CMapImageDecodeJob> m_pJob;
};

// 只有队列接纳后才交出在途作业。
template<typename TPrepare, typename TSubmit>
SMapImageDecodeStart TryStartMapImageDecode(TPrepare &&Prepare, TSubmit &&Submit)
{
	using EResult = SMapImageDecodeStart::EResult;
	try
	{
		auto pJob = std::forward<TPrepare>(Prepare)();
		if(!pJob)
			return {};
		if(!std::forward<TSubmit>(Submit)(pJob))
			return {EResult::REJECTED, nullptr};
		return {EResult::STARTED, std::move(pJob)};
	}
	catch(const std::bad_alloc &)
	{
		return {EResult::RESOURCE_FAILED, nullptr};
	}
	catch(const std::length_error &)
	{
		return {EResult::RESOURCE_FAILED, nullptr};
	}
}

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

constexpr const char *const gs_apModEntitiesNames[] = {
	"ddnet",
	"ddrace",
	"race",
	"blockworlds",
	"fng",
	"vanilla",
	"f-ddrace",
};

class CMapImages : public CComponent, public IMapImages
{
	friend class CBackground;
	friend class CMenuBackground;

	IGraphics::CTextureHandle m_aTextures[MAX_MAPIMAGES];
	int m_Count;

	char m_aEntitiesPath[IO_MAX_PATH_LENGTH];
	// 当前生效的透明状态：选中 blank 且关闭自动回退时造全透明层。
	bool m_EntitiesIsBlank = false;

public:
	CMapImages();
	~CMapImages() override;
	int Sizeof() const override { return sizeof(*this); }

	IGraphics::CTextureHandle Get(int Index) const override { return m_aTextures[Index]; }
	int Num() const override { return m_Count; }

	bool ImagesReady() const { return m_ImageLoad.Done(); }
	void AdvanceImageLoad();
	void OnMapLoad() override;
	void OnInit() override;
	void Unload();
	void LoadBackground(class CLayers *pLayers, class IMap *pMap);

	// DDRace
	IGraphics::CTextureHandle GetEntities(EMapImageEntityLayerType EntityLayerType) override;
	// 实体纹理跨地图保留；worker 只做 CPU 解码/复制/着色，主线程逐层提交
	// 纹理上传，避免首次进服或加载画面出现一次性 219ms 阻塞。
	void PrewarmEntities();
	// 服务器浏览器已能确定实际 entities 槽位；在连接/地图下载期间按该
	// 信息预热，不能被 OnReset 清空的默认 GameInfo 覆盖。
	void PrewarmEntitiesForGameInfo(const CGameInfo &GameInfo, bool ReplaceLoaded = false);
	void AdvanceEntitiesPrewarm();
	bool EntitiesPrewarmFinished() const;
	IGraphics::CTextureHandle GetSpeedupArrow() override;
	IGraphics::CTextureHandle GetTuneColors() override;

	IGraphics::CTextureHandle GetOverlayBottom() override;
	IGraphics::CTextureHandle GetOverlayTop() override;
	IGraphics::CTextureHandle GetOverlayCenter() override;

	void SetTextureScale(int Scale);
	int GetTextureScale() const;

	// 仅限制用于屏幕渲染的纹理尺寸；0 表示保持地图图片原始分辨率。
	void SetMaxTextureDimension(int MaxDimension) { m_MaxTextureDimension = MaxDimension; }

	void ChangeEntitiesPath(const char *pPath);

	// 钩子碰撞预览 tile 的取图来源。
	enum class EHookPreviewTileSource
	{
		// 小图就绪：用返回的纹理画单个 tile quad，菜单会话无需加载完整 entities。
		SMALL_TEXTURE,
		// 完整 entities 纹理已在显存：调用方沿用 GetEntities+RenderTile 原路径（零加载成本）。
		FULL_ENTITIES_LOADED,
		// 空白包 / 包缺失 / 后台解码中：跳过 tile 绘制。
		UNAVAILABLE,
	};
	// 取钩子碰撞预览 tile 纹理；返回来源状态，SMALL_TEXTURE 时填充 Texture。
	EHookPreviewTileSource GetHookPreviewTileSource(int TileIndex, IGraphics::CTextureHandle &Texture);

	// 移动砖按 tile 平铺用的 UV 半像素内缩（占单格比例），避免线性/mip 采样到贴图边缘外。
	struct SQmEntityTile2DInfo
	{
		float m_UVInset = 0.0f;
	};
	// 按需构建单格 2D 纹理（带 mipmap）：与静态实体层的 texture array 一样每格独立，
	// 缩远时不会把相邻图集格的透明像素混进来，也能保留 Enamel 等皮肤的角点。
	IGraphics::CTextureHandle GetEntities2DTile(EMapImageEntityLayerType EntityLayerType, int TileIndex);
	SQmEntityTile2DInfo GetEntities2DTileInfo(EMapImageEntityLayerType EntityLayerType, int TileIndex);
	// 空闲预热：确保预览小图后台解码 job 在跑（幂等），把解码成本挪离首次点击。
	void RequestHookPreviewTileTextures();

	void OnRender() override;

private:
	void CancelImageLoad();
	CMapLoadTask LoadMapImages(CLayers *pLayers, IMap *pMap, bool Live, std::string MapPath = {});
	CMapLoadTask m_ImageLoad;
	std::shared_ptr<IJob> m_pMapImageDecode;

	bool m_aEntitiesIsLoaded[MAP_IMAGE_MOD_TYPE_COUNT * 2];
	bool m_SpeedupArrowIsLoaded;
	bool m_TuneColorsIsLoaded;
	IGraphics::CTextureHandle m_aaEntitiesTextures[MAP_IMAGE_MOD_TYPE_COUNT * 2][MAP_IMAGE_ENTITY_LAYER_TYPE_COUNT];
	IGraphics::CTextureHandle m_aaEntities2DTextures[MAP_IMAGE_MOD_TYPE_COUNT * 2][MAP_IMAGE_ENTITY_LAYER_TYPE_COUNT][256];
	SQmEntityTile2DInfo m_aaEntities2DTileInfo[MAP_IMAGE_MOD_TYPE_COUNT * 2][MAP_IMAGE_ENTITY_LAYER_TYPE_COUNT][256];
	void BuildMovingTile2DTextures(int Slot, int ModType, bool Masked, const CImageInfo &Source, size_t CopyWidth, size_t CopyHeight, const char *pPath, const ColorRGBA &FreezeTint);
	IGraphics::CTextureHandle m_SpeedupArrowTexture;
	IGraphics::CTextureHandle m_TuneColorMapTexture;
	IGraphics::CTextureHandle m_OverlayBottomTexture;
	IGraphics::CTextureHandle m_OverlayTopTexture;
	IGraphics::CTextureHandle m_OverlayCenterTexture;
	int m_TextureScale;
	int m_MaxTextureDimension = 0;

	enum class EQmEntityPrewarmState
	{
		NONE,
		DECODING,
		BUILDING,
		COMPLETE,
		FAILED,
	};
	EQmEntityPrewarmState m_QmEntityPrewarmState = EQmEntityPrewarmState::NONE;
	std::shared_ptr<CMapImageDecodeJob> m_pQmEntityPrewarmDecode;
	std::shared_ptr<CImageInfo> m_pQmEntityPrewarmSource;
	std::shared_ptr<CQmEntityPrewarmBuildJob> m_pQmEntityPrewarmBuildJob;
	IGraphics::CTextureHandle m_aEntitiesPrewarmTextures[MAP_IMAGE_ENTITY_LAYER_TYPE_COUNT];
	IGraphics::CTextureHandle m_EntitiesPrewarmTuneTexture;
	bool m_EntitiesPrewarmReplaceLoaded = false;
	char m_aQmEntityPrewarmPath[IO_MAX_PATH_LENGTH] = "";
	int m_QmEntityPrewarmModType = -1;
	bool m_QmEntityPrewarmMasked = false;
	int m_QmEntityPrewarmNextStep = 0;
	int m_QmEntityPrewarmTextureLoadFlag = 0;
	ColorRGBA m_QmEntityPrewarmFreezeTint = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
	size_t m_QmEntityPrewarmCopyWidth = 0;
	size_t m_QmEntityPrewarmCopyHeight = 0;
	int64_t m_QmEntityPrewarmStartNs = 0;
	int64_t m_QmEntityPrewarmDecodeDoneNs = 0;
	int64_t m_QmEntityPrewarmNextStepNs = 0;
	unsigned m_QmEntityOverlayFreezeColor = 0xFFFFFFFF;
	unsigned m_QmEntityOverlayPendingFreezeColor = 0xFFFFFFFF;
	int64_t m_QmEntityOverlayFreezeColorChangedAt = 0;

	// 钩子碰撞预览小图（owner：CMapImages；解码在 worker，纹理上传/卸载仅在主线程）。
	// 缓存 key = (m_aEntitiesPath, mod type, masked)；key 变化即失效并后台重解码。
	char m_aHookPreviewEntitiesPath[IO_MAX_PATH_LENGTH] = "";
	int m_HookPreviewModType = -1;
	bool m_HookPreviewMasked = false;
	bool m_HookPreviewFailed = false; // 当前 key 下解码失败（包缺失/损坏），key 变化前不再重试
	bool m_HookPreviewJobPending = false;
	IGraphics::CTextureHandle m_aHookPreviewTileTextures[3]; // [0]=TILE_NOHOOK [1]=TILE_SOLID [2]=TILE_FREEZE
	std::shared_ptr<IJob> m_pHookPreviewJob;

	static void ConchainClTextEntitiesSize(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	void InitOverlayTextures();
	void ReloadEntitiesTextures();
	bool HookPreviewKeyMatches(int ModType, bool Masked) const;
	void HookPreviewKickJob();
	void HookPreviewPollJob();
	void HookPreviewInvalidate();
	void CancelEntitiesPrewarm(bool UnloadPartialTextures = true);
	bool FinishEntitiesPrewarmDecode();
	bool AdvanceEntitiesPrewarmStep();
	IGraphics::CTextureHandle UploadEntityLayerText(int TextureSize, int MaxWidth, int YOffset);
	void UpdateEntityLayerText(CImageInfo &TextImage, int TextureSize, int MaxWidth, int YOffset, int NumbersPower, int MaxNumber = -1);
};

#endif
