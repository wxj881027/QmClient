#include "map_preview_panel.h"

#include <base/perf_timer.h>

#include <engine/client/client.h>
#include <engine/client/map_download_resolver.h>
#include <engine/gfx/image_loader.h>
#include <engine/http.h>
#include <engine/shared/config.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <game/client/QmUi/SecondaryPanel.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/background.h>
#include <game/client/components/mapimages.h>
#include <game/client/components/qmclient/browser_map_preview_loader.h>
#include <game/client/components/qmclient/dummy_mini_view_layout.h>
#include <game/client/components/qmclient/map_download_index.h>
#include <game/client/components/qmclient/map_preview_panel.h>
#include <game/client/components/qmclient/perf_logging.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/client/ui.h>
#include <game/layers.h>
#include <game/localization.h>
#include <game/map/map_render_items.h>
#include <game/map/qm_entity_overlay_build_plan.h>
#include <game/map/qm_moving_tiles.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace
{
	// 失败条目的重查间隔：投票页下载完成后，占位应自行换成预览。
	constexpr float MAP_PREVIEW_FAILED_RETRY_DELAY = CQmMapPreviewLayerPreparation::RETRY_DELAY;

	// 地图贴图属于缓存项；实体和数字图集复用客户端资源，避免预览重复加载、
	// 丢失玩家实体包配置，或逐出地图后遗留实体纹理。
	class CMapPreviewImages : public CMapImages
	{
		std::vector<IGraphics::CTextureHandle> m_vTextures;
		CMapImages &m_Shared;

	public:
		explicit CMapPreviewImages(CMapImages &Shared) :
			m_Shared(Shared) {}
		IGraphics::CTextureHandle Get(int Index) const override { return m_vTextures[Index]; }
		int Num() const override { return m_vTextures.size(); }
		void Resize(int Count) { m_vTextures.resize(Count); }
		bool Upload(int Index, const CImageInfo &Image, int Usage)
		{
			// 未使用或解码失败的图片沿原规则跳过；有像素的上传拒绝必须重试。
			if(Image.m_pData == nullptr || Image.m_Width == 0 || Image.m_Height == 0)
				return true;
			const int ArrayFlag = Graphics()->TextureLoadFlags();
			const int Flags = ((Usage & 1) ? ArrayFlag : 0) | ((Usage & 2) ? 0 : (Graphics()->HasTextureArraysSupport() ? IGraphics::TEXLOAD_NO_2D_TEXTURE : 0));
			const auto Texture = Graphics()->LoadTextureRaw(Image, Flags, "map-preview");
			if(!Texture.IsValid())
				return false;
			m_vTextures[Index] = Texture;
			return true;
		}
		void UnloadPreview()
		{
			for(auto &Texture : m_vTextures)
				Graphics()->UnloadTexture(&Texture);
			m_vTextures.clear();
		}
		IGraphics::CTextureHandle GetEntities(EMapImageEntityLayerType Type) override { return m_Shared.GetEntities(Type); }
		IGraphics::CTextureHandle GetSpeedupArrow() override { return m_Shared.GetSpeedupArrow(); }
		IGraphics::CTextureHandle GetTuneColors() override { return m_Shared.GetTuneColors(); }
		IGraphics::CTextureHandle GetOverlayBottom() override { return m_Shared.GetOverlayBottom(); }
		IGraphics::CTextureHandle GetOverlayTop() override { return m_Shared.GetOverlayTop(); }
		IGraphics::CTextureHandle GetOverlayCenter() override { return m_Shared.GetOverlayCenter(); }
	};

	// 离线渲染器（OnlineOnly=false）：菜单内直接 RenderCustomWithCamera。
	// SetEntityOnly：100 = 只渲染实体层（关贴图），0 = 正常完整渲染。
	class CMapPreviewLayers : public CMapLayers
	{
	public:
		CMapPreviewLayers() :
			CMapLayers(ERenderType::RENDERTYPE_FULL_DESIGN, false) {}
		void SetSources(CLayers *pLayers, CMapImages *pImages)
		{
			m_pLayers = pLayers;
			m_pImages = pImages;
		}
		void SetEntityOnly(bool EntityOnly)
		{
			m_EntityOverlayValOverride = EntityOnly ? 100 : 0;
		}

		// 实体层预览只画实体砖；移动水/移动方块仍需按游戏内 cmovingtiles 的方式叠加，
		// 否则预览图里整块移动水域会直接消失。这里按同一套 Q 图层规则与实体贴图回退绘制。
		void RenderMovingTiles(const vec2 &Center, float Zoom)
		{
			IMap *pMap = m_pLayers ? m_pLayers->Map() : nullptr;
			if(pMap == nullptr || m_pImages == nullptr)
				return;

			int GroupsStart = 0, GroupsNum = 0;
			int LayersStart = 0, LayersNum = 0;
			pMap->GetType(MAPITEMTYPE_GROUP, &GroupsStart, &GroupsNum);
			pMap->GetType(MAPITEMTYPE_LAYER, &LayersStart, &LayersNum);

			float SavedScreenX0, SavedScreenY0, SavedScreenX1, SavedScreenY1;
			Graphics()->GetScreen(&SavedScreenX0, &SavedScreenY0, &SavedScreenX1, &SavedScreenY1);
			CEnvelopeState &Env = EnvEvaluator();

			for(int GroupIndex = 0; GroupIndex < GroupsNum; GroupIndex++)
			{
				const CMapItemGroup *pGroup = m_pLayers->GetGroup(GroupIndex);
				if(pGroup == nullptr)
					continue;

				for(int LayerIndex = 0; LayerIndex < pGroup->m_NumLayers; LayerIndex++)
				{
					const int ItemIndex = LayersStart + pGroup->m_StartLayer + LayerIndex;
					const int LayerIndexAbs = pGroup->m_StartLayer + LayerIndex;
					if(LayerIndexAbs < 0 || LayerIndexAbs >= LayersNum)
						continue;
					const CMapItemLayer *pLayerItem = m_pLayers->GetLayer(LayerIndexAbs);
					if(pLayerItem == nullptr || pLayerItem->m_Type != LAYERTYPE_QUADS)
						continue;
					const CMapItemLayerQuads *pLayer = MapRenderItems::QuadLayer(*pMap, ItemIndex);
					if(pLayer == nullptr)
						continue;

					char aLayerName[30]{};
					if(pMap->GetItemSize(ItemIndex) >= static_cast<int>(sizeof(CMapItemLayerQuads)))
						QmMovingTileLayerName(pLayer->m_aName, std::size(pLayer->m_aName), aLayerName, sizeof(aLayerName));

					EQmMovingTileType Type = QmMovingTileTypeFromLayerName(aLayerName);
					if(Type == EQmMovingTileType::NONE && QmIsMovingWaterImageName(aLayerName))
						Type = EQmMovingTileType::FREEZE;
					if(Type == EQmMovingTileType::NONE && pLayer->m_Image >= 0)
					{
						int ImagesStart = 0, ImagesNum = 0;
						pMap->GetType(MAPITEMTYPE_IMAGE, &ImagesStart, &ImagesNum);
						if(pLayer->m_Image < ImagesNum)
						{
							const auto ImageItem = MapRenderItems::ReadImage(*pMap, ImagesStart + pLayer->m_Image);
							if(ImageItem)
							{
								const char *pImageName = pMap->GetDataString(ImageItem->m_ImageName);
								if(QmIsMovingWaterImageName(pImageName))
									Type = EQmMovingTileType::FREEZE;
								pMap->UnloadData(ImageItem->m_ImageName);
							}
						}
					}
					if(Type == EQmMovingTileType::NONE)
						continue;

					const auto Quads = MapRenderItems::QuadData(*pMap, *pLayer);
					if(Quads.empty())
						continue;

					Graphics()->ClipDisable();
					if(!g_Config.m_GfxNoclip && pGroup->m_Version >= 2 && pGroup->m_UseClipping)
					{
						Graphics()->MapScreenToGameInterface(Center.x, Center.y, Zoom);
						float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
						Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
						const float ScreenWidth = ScreenX1 - ScreenX0;
						const float ScreenHeight = ScreenY1 - ScreenY0;
						const float Left = pGroup->m_ClipX - ScreenX0;
						const float Top = pGroup->m_ClipY - ScreenY0;
						const float Right = pGroup->m_ClipX + pGroup->m_ClipW - ScreenX0;
						const float Bottom = pGroup->m_ClipY + pGroup->m_ClipH - ScreenY0;
						if(Right < 0.0f || Left > ScreenWidth || Bottom < 0.0f || Top > ScreenHeight)
							continue;
						const int ClipX = (int)std::round(Left * Graphics()->ScreenWidth() / ScreenWidth);
						const int ClipY = (int)std::round(Top * Graphics()->ScreenHeight() / ScreenHeight);
						Graphics()->ClipEnable(
							ClipX,
							ClipY,
							(int)std::round(Right * Graphics()->ScreenWidth() / ScreenWidth) - ClipX,
							(int)std::round(Bottom * Graphics()->ScreenHeight() / ScreenHeight) - ClipY);
					}

					const int ParallaxZoom = std::clamp(std::max(pGroup->m_ParallaxX, pGroup->m_ParallaxY), 0, 100);
					float aScreen[4];
					Graphics()->MapScreenToWorld(
						Center.x, Center.y,
						pGroup->m_ParallaxX, pGroup->m_ParallaxY, (float)ParallaxZoom,
						pGroup->m_OffsetX, pGroup->m_OffsetY,
						Graphics()->GameScreenAspect(), Zoom, aScreen);
					Graphics()->MapScreen(aScreen[0], aScreen[1], aScreen[2], aScreen[3]);

					IGraphics::CTextureHandle LayerTexture;
					if(pLayer->m_Image >= 0 && pLayer->m_Image < m_pImages->Num())
						LayerTexture = m_pImages->Get(pLayer->m_Image);
					int EntityFallbackTile = -1;
					CMapImages::SQmEntityTile2DInfo EntityFallbackInfo;
					if(!LayerTexture.IsValid() && g_Config.m_QmEntityRenderStyle == QM_ENTITY_STYLE_SKIN)
					{
						const int CandidateTile = QmMovingTileEntityTile(Type);
						if(CandidateTile >= 0)
						{
							const IGraphics::CTextureHandle EntityTexture = m_pImages->GetEntities2DTile(MAP_IMAGE_ENTITY_LAYER_TYPE_ALL_EXCEPT_SWITCH, CandidateTile);
							if(EntityTexture.IsValid())
							{
								EntityFallbackTile = CandidateTile;
								EntityFallbackInfo = m_pImages->GetEntities2DTileInfo(MAP_IMAGE_ENTITY_LAYER_TYPE_ALL_EXCEPT_SWITCH, CandidateTile);
								LayerTexture = EntityTexture;
							}
						}
					}
					if(LayerTexture.IsValid())
						Graphics()->TextureSet(LayerTexture);
					else
						Graphics()->TextureClear();

					constexpr float ColorConv = 1.0f / 255.0f;
					std::vector<std::array<vec2, 4>> RenderQuads;
					RenderQuads.reserve(Quads.size());
					Graphics()->TrianglesBegin();
					for(const CQuad &Quad : Quads)
					{
						ColorRGBA Color(1.0f, 1.0f, 1.0f, 1.0f);
						Env.EnvelopeEval(Quad.m_ColorEnvOffset, Quad.m_ColorEnv, Color, 4);
						if(Color.a <= 0.0f)
							continue;

						ColorRGBA PositionEval(0.0f, 0.0f, 0.0f, 0.0f);
						Env.EnvelopeEval(Quad.m_PosEnvOffset, Quad.m_PosEnv, PositionEval, 3);
						const vec2 Offset(PositionEval.r, PositionEval.g);
						const float Rotation = PositionEval.b / 180.0f * pi;

						vec2 aPoints[4] = {
							vec2(fx2f(Quad.m_aPoints[0].x), fx2f(Quad.m_aPoints[0].y)),
							vec2(fx2f(Quad.m_aPoints[1].x), fx2f(Quad.m_aPoints[1].y)),
							vec2(fx2f(Quad.m_aPoints[2].x), fx2f(Quad.m_aPoints[2].y)),
							vec2(fx2f(Quad.m_aPoints[3].x), fx2f(Quad.m_aPoints[3].y))};
						if(Rotation != 0.0f)
						{
							const vec2 Pivot(fx2f(Quad.m_aPoints[4].x), fx2f(Quad.m_aPoints[4].y));
							for(vec2 &Point : aPoints)
							{
								const vec2 Local = Point - Pivot;
								Point = Pivot + vec2(Local.x * std::cos(Rotation) - Local.y * std::sin(Rotation), Local.x * std::sin(Rotation) + Local.y * std::cos(Rotation));
							}
						}
						for(vec2 &Point : aPoints)
							Point += Offset;
						RenderQuads.push_back({aPoints[0], aPoints[1], aPoints[2], aPoints[3]});

						if(EntityFallbackTile >= 0)
						{
							const float EntityAlpha = Color.a * QmMovingTileEntityAlpha(Type, 100);
							QmDrawMovingTileEntityQuad(Graphics(), aPoints, ColorRGBA(1.0f, 1.0f, 1.0f, EntityAlpha), EntityFallbackInfo.m_UVInset);
							continue;
						}

						Graphics()->QuadsSetSubsetFree(
							fx2f(Quad.m_aTexcoords[0].x), fx2f(Quad.m_aTexcoords[0].y),
							fx2f(Quad.m_aTexcoords[1].x), fx2f(Quad.m_aTexcoords[1].y),
							fx2f(Quad.m_aTexcoords[2].x), fx2f(Quad.m_aTexcoords[2].y),
							fx2f(Quad.m_aTexcoords[3].x), fx2f(Quad.m_aTexcoords[3].y));
						const IGraphics::CColorVertex aColors[4] = {
							IGraphics::CColorVertex(0, ColorRGBA(Quad.m_aColors[0].r, Quad.m_aColors[0].g, Quad.m_aColors[0].b, Quad.m_aColors[0].a).Multiply(Color).Multiply(ColorConv)),
							IGraphics::CColorVertex(1, ColorRGBA(Quad.m_aColors[1].r, Quad.m_aColors[1].g, Quad.m_aColors[1].b, Quad.m_aColors[1].a).Multiply(Color).Multiply(ColorConv)),
							IGraphics::CColorVertex(2, ColorRGBA(Quad.m_aColors[2].r, Quad.m_aColors[2].g, Quad.m_aColors[2].b, Quad.m_aColors[2].a).Multiply(Color).Multiply(ColorConv)),
							IGraphics::CColorVertex(3, ColorRGBA(Quad.m_aColors[3].r, Quad.m_aColors[3].g, Quad.m_aColors[3].b, Quad.m_aColors[3].a).Multiply(Color).Multiply(ColorConv)),
						};
						Graphics()->SetColorVertex(aColors, std::size(aColors));
						const IGraphics::CFreeformItem Freeform(aPoints[0], aPoints[1], aPoints[2], aPoints[3]);
						Graphics()->QuadsDrawFreeform(&Freeform, 1);
					}
					Graphics()->TrianglesEnd();

					if(QmMovingTileOutlineStyle(Type, 1.0f).m_Enabled && !RenderQuads.empty())
					{
						Graphics()->TextureClear();
						Graphics()->QuadsBegin();
						QmDrawMovingTileOutlines(Graphics(), RenderQuads.data(), RenderQuads.size(), Type, 1.0f);
						Graphics()->QuadsEnd();
					}
					Graphics()->ClipDisable();
				}
			}
			Graphics()->MapScreen(SavedScreenX0, SavedScreenY0, SavedScreenX1, SavedScreenY1);
		}
	};

	struct SMapPreviewEntry
	{
		char m_aMapName[MAX_MAP_LENGTH] = {0};
		char m_aCurrentMapPath[IO_MAX_PATH_LENGTH] = {};
		bool m_Sixup = false;
		std::unique_ptr<CMap> m_pMap;
		std::unique_ptr<CLayers> m_pLayers;
		std::unique_ptr<CMapPreviewImages> m_pImages;
		std::shared_ptr<CQmBrowserMapPreviewLoadJob> m_pLoadJob;
		std::weak_ptr<IHttpRequest> m_ValidationDownload;
		int m_UploadIndex = 0;
		std::unique_ptr<CMapPreviewLayers> m_pRenderer;
		CQmMapPreviewLayerPreparation m_LayerPreparation;
		IGraphics::CRenderTargetHandle m_RenderTarget;
		bool m_NeedsRender = true;
		vec2 m_RenderedCenter{};
		float m_RenderedZoom = 0.0f;
		bool m_RenderedEntities = false;
		unsigned m_RenderedBackgroundColor = 0;
		ColorRGBA m_RenderedBackdrop{};
		char m_aRenderedBackground[IO_MAX_PATH_LENGTH] = {};
		int m_TargetHeight = 0;
		int m_TargetWidth = 0;
		std::optional<vec2> m_Start;
		uint32_t m_GraphicsResetVersion = 0;
		vec2 m_WorldSize = vec2(32.0f * 64, 32.0f * 64);
		bool m_LoadFailed = false;
		bool m_Retiring = false;
		float m_LastUseTime = 0.0f;
		float m_RetryAfterTime = 0.0f;
		// 每次完整重绘递增；左下提示的模糊缓存据此判断是否需要重算。
		uint64_t m_RenderSerial = 0;
		// 高帧率下相机移动时隔帧重绘，避免预览离屏渲染把整帧拖慢。
		bool m_RenderPhase = false;

		void CancelLoad() noexcept
		{
			if(m_pLoadJob != nullptr)
				m_pLoadJob->m_Cancelled.store(true);
		}
	};

	// 下载状态整块居中：文字在上、进度条在下，不再贴着预览框底部。
	void DrawCenteredPreviewStatus(CUi *pUi, const CUIRect &Rect, const char *pLabel, int Progress)
	{
		if(pUi == nullptr || Rect.w <= 0.0f || Rect.h <= 0.0f)
			return;
		const int Percent = std::clamp(Progress, 0, 100);
		const float BlockWidth = std::min(std::max(0.0f, Rect.w - 2.0f * ui_token::spacing::LG),
			std::clamp(Rect.w * 0.55f, 160.0f, 420.0f));
		const float LabelHeight = ui_token::font::BODY * 1.35f;
		const float TrackHeight = std::max(3.0f, ui_token::font::BODY * 0.35f);
		const float BlockHeight = LabelHeight + ui_token::spacing::SM + TrackHeight;
		if(BlockWidth <= 2.0f || Rect.h < BlockHeight)
			return;
		const CUIRect Block{Rect.x + (Rect.w - BlockWidth) * 0.5f, Rect.y + (Rect.h - BlockHeight) * 0.5f, BlockWidth, BlockHeight};
		CUIRect Label, Track;
		Block.HSplitTop(LabelHeight, &Label, &Track);
		Track.HSplitTop(ui_token::spacing::SM, nullptr, &Track);
		Track.HSplitTop(TrackHeight, &Track, nullptr);

		SLabelProperties LabelProps;
		LabelProps.m_MaxWidth = Label.w;
		LabelProps.m_EllipsisAtEnd = true;
		pUi->DoLabel(&Label, pLabel, ui_token::font::BODY, TEXTALIGN_MC, LabelProps);

		DrawRoundedSurface(pUi, Track, ui_token::color::LIST_ITEM_HOVER, ColorRGBA(), Track.h * 0.5f);
		CUIRect Fill = Track;
		Fill.w *= Percent / 100.0f;
		if(Progress >= 0 && Fill.w > 1.0f)
			DrawRoundedSurface(pUi, Fill, pUi->QmControlTheme().m_Accent, ColorRGBA(), Track.h * 0.5f);
	}

	void DrawDownloadProgress(CGameClient *pGameClient, const CUIRect &Rect, int Progress)
	{
		CUi *pUi = pGameClient->Ui();
		if(pUi == nullptr)
			return;
		char aBuf[64];
		if(Progress >= 0)
			str_format(aBuf, sizeof(aBuf), Localize("Downloading map %d%%"), std::clamp(Progress, 0, 100));
		else
			str_copy(aBuf, Localize("Downloading map"));
		DrawCenteredPreviewStatus(pUi, Rect, aBuf, Progress);
	}

	// 预览凹槽底板：与设置卡片预览同一配方（面板层色压暗 25%），但强制不透明，
	// 避免地图留白处把菜单主题背景透进来。
	ColorRGBA ResolvePreviewBackdrop()
	{
		const ColorRGBA Surface = CompositeUiSurface(ResolveConfiguredSecondaryPanelTheme().m_Surface);
		const float Darken = 1.0f - ui_token::color::PREVIEW_BACKDROP.a;
		return ColorRGBA(Surface.r * Darken, Surface.g * Darken, Surface.b * Darken, 1.0f);
	}

	// 左下操作提示：模糊底只在相机静止、地图内容变化后重算一次并缓存，
	// 其余帧直接绘制缓存，避免每帧一次全屏降采样 + 高斯模糊。
	template<typename TRenderer>
	void DrawMapPreviewHint(CGameClient *pGameClient, CUi *pUi, TRenderer &Renderer, SMapPreviewEntry &Entry, const CUIRect &Preview, bool TopLeftOrigin, bool CameraMoving)
	{
		if(pGameClient == nullptr || pUi == nullptr || pUi->Graphics() == nullptr || !Entry.m_RenderTarget.IsValid())
			return;
		const char *pHint = Localize("Drag to pan, scroll to zoom");
		const auto Metrics = ui_widget::ResolveSecondaryPanelMetrics(pUi->Screen()->w);
		const float HintHeight = std::min(Metrics.m_RowHeight, Preview.h * 0.5f);
		const float HintMaxWidth = std::max(0.0f, Preview.w - 2.0f * Metrics.m_Spacing);
		const float HintTextWidth = pUi->TextRender()->TextWidth(Metrics.m_FontSize, pHint, -1, -1.0f);
		const float HintWidth = std::min(HintMaxWidth, HintTextWidth + 2.0f * Metrics.m_Spacing);
		if(HintHeight <= 2.0f || HintWidth <= 2.0f * Metrics.m_Spacing || Preview.h < HintHeight + 2.0f * Metrics.m_Spacing)
			return;
		const CUIRect Hint{Preview.x + Metrics.m_Spacing, Preview.y + Preview.h - HintHeight - Metrics.m_Spacing, HintWidth, HintHeight};

		IGraphics *pGraphics = pUi->Graphics();
		if(g_Config.m_QmGaussianBlur && pGraphics->IsRenderTargetGaussianBlurSupported())
		{
			const uint32_t ResetVersion = pGraphics->GraphicsResourcesResetVersion();
			const int BlurWidth = UiGaussianBlurTargetDimension(pGraphics->ScreenWidth());
			const int BlurHeight = UiGaussianBlurTargetDimension(pGraphics->ScreenHeight());
			if(BlurWidth <= 0 || BlurHeight <= 0)
				return;
			if(Renderer.m_HintBlurResetVersion != ResetVersion)
			{
				// 旧图形代的句柄已失效，只清身份，不向新设备发删除。
				Renderer.m_HintBlurTarget.Invalidate();
				Renderer.m_HintBlurResetVersion = ResetVersion;
				Renderer.m_HintBlurWidth = 0;
				Renderer.m_HintBlurHeight = 0;
				Renderer.m_HintBlurSerial = 0;
				Renderer.m_aHintBlurMap[0] = '\0';
			}
			const bool CacheSized = Renderer.m_HintBlurTarget.IsValid() && Renderer.m_HintBlurWidth == BlurWidth && Renderer.m_HintBlurHeight == BlurHeight;
			const int BlurMode = std::clamp(g_Config.m_QmBlurMode, 0, IGraphics::BLUR_MODE_COUNT - 1);
			bool CacheUsable = CacheSized && Renderer.m_HintBlurMode == BlurMode && str_comp(Renderer.m_aHintBlurMap, Entry.m_aMapName) == 0;
			const bool CacheFresh = CacheUsable && Renderer.m_HintBlurSerial == Entry.m_RenderSerial;
			if(!CacheFresh && (!CameraMoving || !CacheUsable))
			{
				if(pUi->PrepareGaussianBlurFromTarget(Entry.m_RenderTarget) && pUi->GaussianBlurTargetReady())
				{
					if(!CacheSized)
					{
						if(Renderer.m_HintBlurTarget.IsValid())
							pGraphics->DestroyRenderTarget(&Renderer.m_HintBlurTarget);
						Renderer.m_HintBlurTarget = pGraphics->CreateRenderTarget(BlurWidth, BlurHeight);
						Renderer.m_HintBlurWidth = Renderer.m_HintBlurTarget.IsValid() ? BlurWidth : 0;
						Renderer.m_HintBlurHeight = Renderer.m_HintBlurTarget.IsValid() ? BlurHeight : 0;
					}
					if(Renderer.m_HintBlurTarget.IsValid())
					{
						pUi->FlushQuadBatch();
						bool Copied = false;
						try
						{
							CQmMapPreviewDrawScope CopyScope(*pUi);
							if(CopyScope.BeginRenderTarget(Renderer.m_HintBlurTarget, ui_token::color::COLOR_TRANSPARENT))
							{
								CacheUsable = false;
								Renderer.m_aHintBlurMap[0] = '\0';
								pGraphics->MapScreen(0.0f, 0.0f, (float)BlurWidth, (float)BlurHeight);
								IGraphics::SRenderTargetDrawParams CopyParams;
								CopyParams.m_W = (float)BlurWidth;
								CopyParams.m_H = (float)BlurHeight;
								pGraphics->DrawRenderTarget(pUi->GaussianBlurTarget(), CopyParams);
								CopyScope.EndRenderTarget();
								Copied = true;
							}
						}
						catch(const std::bad_alloc &)
						{
						}
						catch(const std::length_error &)
						{
						}
						if(Copied)
						{
							CacheUsable = true;
							Renderer.m_HintBlurMode = BlurMode;
							Renderer.m_HintBlurSerial = Entry.m_RenderSerial;
							str_copy(Renderer.m_aHintBlurMap, Entry.m_aMapName);
						}
					}
				}
				pUi->ResetGaussianBlurFromTarget();
			}

			if(CacheUsable)
			{
				const auto U = [&](float X) { return std::clamp((X - Preview.x) / Preview.w, 0.0f, 1.0f); };
				const auto V = [&](float Y) { return std::clamp((Y - Preview.y) / Preview.h, 0.0f, 1.0f); };
				IGraphics::SRenderTargetDrawParams Params;
				Params.m_X = Hint.x;
				Params.m_Y = Hint.y;
				Params.m_W = Hint.w;
				Params.m_H = Hint.h;
				Params.m_Alpha = pUi->ControlAlphaScale();
				Params.m_Corners = IGraphics::CORNER_ALL;
				Params.m_Rounding = Hint.h * 0.5f;
				Params.m_CornerSmoothing = QmEffectiveCornerSmoothing();
				Params.m_CornerCurve = (float)g_Config.m_QmUiCornerCurve;
				Params.m_CornerSeam = QmEffectiveCapsuleSeam();
				if(TopLeftOrigin)
					Params.SetTextureCoordinates(U(Hint.x), V(Hint.y), U(Hint.x + Hint.w), V(Hint.y + Hint.h));
				else
					Params.SetTextureCoordinates(U(Hint.x), 1.0f - V(Hint.y + Hint.h), U(Hint.x + Hint.w), 1.0f - V(Hint.y));
				try
				{
					pGraphics->DrawRenderTarget(Renderer.m_HintBlurTarget, Params);
				}
				catch(const std::bad_alloc &)
				{
				}
				catch(const std::length_error &)
				{
				}
			}
		}

		DrawRoundedSurface(pUi, Hint, ui_token::color::SURFACE_ELEVATED.WithAlpha(ui_token::map_preview::HINT_SURFACE_ALPHA), ColorRGBA(), Hint.h * 0.5f);
		SLabelProperties HintProps;
		HintProps.m_MaxWidth = std::max(0.0f, Hint.w - 2.0f * Metrics.m_Spacing);
		HintProps.m_EllipsisAtEnd = true;
		CUIRect HintLabel = Hint;
		HintLabel.VMargin(Metrics.m_Spacing, &HintLabel);
		pUi->DoLabel(&HintLabel, pHint, Metrics.m_FontSize, TEXTALIGN_ML, HintProps);
	}
} // namespace

class CQmMapPreviewCache
{
public:
	explicit CQmMapPreviewCache(IGraphics *pGraphics) :
		m_pGraphics(pGraphics), m_Entries(pGraphics) {}

	// 请求和取消状态独立于客户端，只在这里借用传输接口与本地路径。
	bool EnsureDownloaded(CGameClient *pGameClient, const char *pMapName)
	{
		auto *pClient = static_cast<CClient *>(pGameClient->Client());
		if(pClient == nullptr || pClient->Http() == nullptr)
			return false;
		return m_Download.Ensure(pMapName, g_Config.m_ClMapDownloadUrl, *pClient->Http(), pGameClient->Storage());
	}
	int DownloadProgress(const char *pMapName) const { return m_Download.Progress(pMapName); }
	bool DownloadFailed(const char *pMapName) const { return m_Download.HasFailed(pMapName); }
	void CancelDownload() { m_Download.Retry(); }
	void RecheckDownloaded(const char *pMapName)
	{
		if(m_Download.TakeCompletedDownload(pMapName))
			m_Entries.RetryMissing(pMapName);
	}
	bool Clear()
	{
		// Init 替换缓存也必须等旧文件请求结束，不能让两个 cache 写同一临时路径。
		const bool DownloadStopped = m_Download.Stop();
		const bool EntriesReleased = m_Entries.Clear();
		return DownloadStopped && EntriesReleased;
	}

	// 返回命中的缓存项；没有可回收槽位时返回空，由画布显示初始化占位。
	SMapPreviewEntry *Acquire(const char *pMapName, float NowTime, CGameClient *pGameClient)
	{
		const auto *pClient = pGameClient->Client();
		const char *pCurrentMapPath = str_comp(pClient->GetCurrentMap(), pMapName) == 0 ? pClient->GetCurrentMapPath() : "";
		const bool Sixup = pClient->IsSixup();
		if(auto *pEntry = m_Entries.Find(pMapName))
		{
			// 同名地图可能对应不同文件，外部图集也随协议模式变化。
			const bool SourceChanged = str_comp(pEntry->m_aCurrentMapPath, pCurrentMapPath) != 0 || pEntry->m_Sixup != Sixup;
			if(pEntry->m_Retiring || SourceChanged || pEntry->m_GraphicsResetVersion != m_pGraphics->GraphicsResourcesResetVersion())
			{
				if(!m_Entries.Release(*pEntry))
					return pEntry;
				*pEntry = SMapPreviewEntry{};
				str_copy(pEntry->m_aMapName, pMapName);
				pEntry->m_GraphicsResetVersion = m_pGraphics->GraphicsResourcesResetVersion();
				LoadEntry(*pEntry, pGameClient, pCurrentMapPath, Sixup, NowTime);
			}
			pEntry->m_LayerPreparation.Retry(pEntry->m_pRenderer, NowTime, [&] {
				return CreateRenderer(pGameClient, pEntry->m_pLayers.get(), pEntry->m_pImages.get());
			});
			if(pEntry->m_LoadFailed && NowTime >= pEntry->m_RetryAfterTime)
			{
				pEntry->m_RetryAfterTime = NowTime + MAP_PREVIEW_FAILED_RETRY_DELAY;
				pEntry->m_LoadFailed = false;
				LoadEntry(*pEntry, pGameClient, pCurrentMapPath, Sixup, NowTime);
				pEntry->m_GraphicsResetVersion = m_pGraphics->GraphicsResourcesResetVersion();
			}
			m_Entries.Touch(*pEntry, NowTime);
			return pEntry;
		}

		if(!m_Entries.MakeRoom(NowTime))
			return nullptr;
		return m_Entries.Create([&](SMapPreviewEntry &Entry) {
			str_copy(Entry.m_aMapName, pMapName);
			Entry.m_LastUseTime = NowTime;
			LoadEntry(Entry, pGameClient, pCurrentMapPath, Sixup, NowTime);
			Entry.m_GraphicsResetVersion = m_pGraphics->GraphicsResourcesResetVersion();
		});
	}

	bool AdvanceEntry(SMapPreviewEntry &Entry, CGameClient *pGameClient, float Now)
	try
	{
		if(!Entry.m_pLoadJob)
			return Entry.m_pRenderer != nullptr;
		auto &Job = *Entry.m_pLoadJob;
		if(!Job.Finished())
			return false;
		const bool Loaded = Job.State() == IJob::STATE_DONE && Job.m_Success;
		m_Download.LocalLoadResult(Entry.m_ValidationDownload, Loaded);
		Entry.m_ValidationDownload.reset();
		if(!Loaded)
		{
			Entry.m_LoadFailed = true;
			Entry.m_RetryAfterTime = Now + MAP_PREVIEW_FAILED_RETRY_DELAY;
			Entry.m_pLoadJob.reset();
			return false;
		}
		if(!Entry.m_pImages)
		{
			auto pImages = std::make_unique<CMapPreviewImages>(pGameClient->m_MapImages);
			pImages->OnInterfacesInit(pGameClient);
			pImages->Resize(Job.m_vImages.size());
			Entry.m_pImages = std::move(pImages);
		}
		// 一帧最多上传一张贴图，不让高分辨率纹理集中复制并挤满图形命令缓冲。
		if(Entry.m_UploadIndex < static_cast<int>(Job.m_vImages.size()))
		{
			const CPerfTimer Timer(QmPerfEnabled());
			const int Index = Entry.m_UploadIndex;
			if(!Entry.m_pImages->Upload(Index, Job.m_vImages[Index], Job.m_vUsage[Index]))
				return false;
			Job.m_vImages[Index].Free();
			++Entry.m_UploadIndex;
			QmPerfLogStage("perf/map_preview", "upload", Timer.ElapsedMs(), false, pGameClient->Client());
			return false;
		}
		// OnMapLoad 在离线模式只 BeginLoad，尚未上传图层；失败候选可直接析构。
		// 先备好求值器和加载状态，再移走 job 的来源，避免下一帧读取半发布状态。
		auto pRenderer = CreateRenderer(pGameClient, Job.m_pLayers.get(), Entry.m_pImages.get());
		Entry.m_pMap = std::move(Job.m_pMap);
		Entry.m_Start = Job.m_Start;
		Entry.m_pLayers = std::move(Job.m_pLayers);
		Entry.m_pRenderer = std::move(pRenderer);

		// 整图范围以游戏层瓦片数为准；缺游戏层的地图退回 64x64 默认值。
		if(Entry.m_pLayers->GameLayer() != nullptr)
			Entry.m_WorldSize = vec2(Entry.m_pLayers->GameLayer()->m_Width * 32.0f, Entry.m_pLayers->GameLayer()->m_Height * 32.0f);
		Entry.m_NeedsRender = true;
		Entry.m_pLoadJob.reset();
		return false;
	}
	catch(const std::bad_alloc &)
	{
		// 保留完成的 job、当前图片和已成功上传的纹理，下帧继续当前准备阶段。
		return false;
	}
	catch(const std::length_error &)
	{
		return false;
	}

private:
	static std::unique_ptr<CMapPreviewLayers> CreateRenderer(CGameClient *pGameClient, CLayers *pLayers, CMapPreviewImages *pImages)
	{
		auto pRenderer = std::make_unique<CMapPreviewLayers>();
		pRenderer->OnInterfacesInit(pGameClient);
		pRenderer->SetSources(pLayers, pImages);
		pRenderer->OnMapLoad();
		return pRenderer;
	}

	void LoadEntry(SMapPreviewEntry &Entry, CGameClient *pGameClient, const char *pCurrentMapPath, bool Sixup, float Now) noexcept
	{
		str_copy(Entry.m_aCurrentMapPath, pCurrentMapPath);
		Entry.m_Sixup = Sixup;
		try
		{
			// 先记录下载终态，再提交 worker；不能给早已开始的旧任务补挂新下载身份。
			const auto ValidationDownload = m_Download.ValidationRequest(Entry.m_aMapName);
			auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(pGameClient->Storage(), Entry.m_aMapName, Entry.m_aCurrentMapPath, Entry.m_Sixup);
			if(pGameClient->Engine()->TryAddJob(pJob))
			{
				Entry.m_pLoadJob = std::move(pJob);
				Entry.m_ValidationDownload = ValidationDownload;
				Entry.m_UploadIndex = 0;
				return;
			}
		}
		catch(...)
		{
			// 创建或提交失败沿预览现有退避重试。
		}
		Entry.m_LoadFailed = true;
		Entry.m_RetryAfterTime = Now + MAP_PREVIEW_FAILED_RETRY_DELAY;
	}

	IGraphics *m_pGraphics;
	CQmMapPreviewCacheEntries<SMapPreviewEntry> m_Entries;
	CQmMapPreviewDownloadState m_Download;
};

namespace
{
	struct SRenderer
	{
		std::unique_ptr<CQmMapPreviewCache> m_pCache;
		IGraphics *m_pGraphics = nullptr;
		// 左下提示模糊的独立副本：共享模糊目标每帧会被其它 UI 复用，
		// 不能跨帧直接引用；只在一张地图静止且重绘后拷贝一次。
		IGraphics::CRenderTargetHandle m_HintBlurTarget;
		int m_HintBlurWidth = 0;
		int m_HintBlurHeight = 0;
		int m_HintBlurMode = -1;
		uint64_t m_RenderSerial = 0;
		uint64_t m_HintBlurSerial = 0;
		uint32_t m_HintBlurResetVersion = 0;
		char m_aHintBlurMap[MAX_MAP_LENGTH] = {};

		// 终态析构不碰图形设备；图形存活期间的替换 / Shutdown 显式释放。
		void ReleaseHintBlur()
		{
			if(m_pGraphics != nullptr && m_HintBlurTarget.IsValid() && m_HintBlurResetVersion == m_pGraphics->GraphicsResourcesResetVersion())
				m_pGraphics->DestroyRenderTarget(&m_HintBlurTarget);
			else
				m_HintBlurTarget.Invalidate();
		}
	};

	// 预览画布可以有独立于游戏视口的宽高比；渲染地图层期间临时覆盖，
	// 结束后恢复原值（原值本来就等于窗口比例时清回 0，避免窗口缩放后留下旧比例）。
	class CScopedPreviewAspect
	{
		IGraphics &m_Graphics;
		float m_PreviousAspect = 1.0f;
		bool m_RestoreOverride = false;

	public:
		CScopedPreviewAspect(IGraphics &Graphics, float Aspect) :
			m_Graphics(Graphics)
		{
			m_PreviousAspect = Graphics.GameScreenAspect();
			m_RestoreOverride = std::abs(m_PreviousAspect - Graphics.ScreenAspect()) > 1e-4f;
			Graphics.SetGameScreenAspectOverride(Aspect);
		}
		~CScopedPreviewAspect()
		{
			m_Graphics.SetGameScreenAspectOverride(m_RestoreOverride ? m_PreviousAspect : 0.0f);
		}
		CScopedPreviewAspect(const CScopedPreviewAspect &) = delete;
		CScopedPreviewAspect &operator=(const CScopedPreviewAspect &) = delete;
	};

	void DrawCanvas(void *pRenderState, CGameClient *pGameClient, CQmMapPreviewPanel::SContext *pCtx, CUIRect Preview, CUi *pUi, bool Active)
	{
		auto *pRenderer = static_cast<SRenderer *>(pRenderState);
		if(pRenderer == nullptr || pRenderer->m_pCache == nullptr || pGameClient == nullptr || pCtx == nullptr || pUi == nullptr)
			return;
		CQmMapPreviewCache *pCache = pRenderer->m_pCache.get();

		// 预览框背板：与设置卡片预览同一配方，但保持不透明，
		// 地图留白处不再把菜单主题背景透出来。
		const ColorRGBA PreviewBackdrop = ResolvePreviewBackdrop();
		DrawRoundedSurface(pUi, Preview, PreviewBackdrop, ColorRGBA(), ui_token::radius::TIGHT);

		const float Now = pGameClient->Client()->GlobalTime();
		const float InputDt = pCtx->m_LastInputTime > 0.0f ? std::clamp(Now - pCtx->m_LastInputTime, 0.0f, 0.1f) : 0.0f;
		pCtx->m_LastInputTime = Now;
		SMapPreviewEntry *pEntry = pCache->Acquire(pCtx->m_Target.m_aMapName, Now, pGameClient);
		if(CQmMapPreviewCacheEntries<SMapPreviewEntry>::IsInitializing(pEntry) || pEntry->m_LayerPreparation.HasFailed())
		{
			pUi->DoLabel(&Preview, Localize("Initializing map layers"), 10.0f, TEXTALIGN_MC);
			return;
		}
		if(pEntry->m_LoadFailed)
		{
			if(pCtx->m_Target.m_AllowDownload)
			{
				if(pCache->DownloadFailed(pCtx->m_Target.m_aMapName))
				{
					if(pUi->DoButtonLogic(&pCtx->m_RetryButton, 0, &Preview, BUTTONFLAG_LEFT) != 0)
					{
						pCache->CancelDownload();
						pCache->EnsureDownloaded(pGameClient, pCtx->m_Target.m_aMapName);
					}
					pUi->DoLabel(&Preview, Localize("Map download failed, click to retry"), ui_token::font::SMALL, TEXTALIGN_MC);
					return;
				}
				if(pCache->EnsureDownloaded(pGameClient, pCtx->m_Target.m_aMapName))
				{
					DrawDownloadProgress(pGameClient, Preview, pCache->DownloadProgress(pCtx->m_Target.m_aMapName));
					pCache->RecheckDownloaded(pCtx->m_Target.m_aMapName);
				}
				else
					pUi->DoLabel(&Preview, Localize("Map not downloaded yet — join the server to preview it"), ui_token::font::SMALL, TEXTALIGN_MC);
				return;
			}
			// 骨架占位：未缓存不联网，进入服务器下载后才能预览。
			pUi->TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
			pUi->TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT | ETextRenderFlags::TEXT_RENDER_FLAG_NO_OVERSIZE);
			pUi->TextRender()->TextColor(ui_token::map_preview::PLACEHOLDER_ICON);
			pUi->DoLabel_QmIcon(&Preview, EQmIcon::MAP, FontIcons::FONT_ICON_MAP, 26.0f, TEXTALIGN_MC);
			pUi->TextRender()->SetRenderFlags(0);
			pUi->TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
			pUi->TextRender()->TextColor(pUi->TextRender()->DefaultTextColor());
			CUIRect HintRect;
			Preview.HSplitTop(Preview.h * 0.5f + 8.0f, nullptr, &HintRect);
			pUi->DoLabel(&HintRect, Localize("Map not downloaded yet — join the server to preview it"), 9.5f, TEXTALIGN_MC);
			return;
		}

		const CPerfTimer PrepareTimer(QmPerfEnabled());
		const bool Ready = pCache->AdvanceEntry(*pEntry, pGameClient, Now) && pEntry->m_LayerPreparation.Advance(pEntry->m_pRenderer, Now);
		QmPerfLogStage("perf/map_preview", "prepare", PrepareTimer.ElapsedMs(), false, pGameClient->Client());
		if(!Ready)
		{
			pUi->DoLabel(&Preview, Localize("Initializing map layers"), 10.0f, TEXTALIGN_MC);
			return;
		}

		// 预览画布铺满整个内容区：宽高比取预览框本身，不再沿用游戏视口留边。
		const CUIRect DrawRect = Preview;
		const float Aspect = Preview.w / std::max(1.0f, Preview.h);
		float BaseW, BaseH;
		pGameClient->Graphics()->CalcScreenParams(Aspect, 1.0f, &BaseW, &BaseH);
		auto &Camera = pCtx->m_View;
		Camera.Configure(pEntry->m_WorldSize, vec2(BaseW, BaseH));
		if(!pCtx->m_InitialViewSet)
		{
			if(pEntry->m_Start)
				Camera.FocusStart(*pEntry->m_Start);
			pCtx->m_InitialViewSet = true;
		}
		QmBrowserMapPreviewInput(*pUi, Camera, DrawRect, Active, InputDt);
		// 移动中按 180Hz 以上的输入帧隔帧重绘：预览纹理本身是全屏离屏渲染，
		// 每帧重绘会把帧率拖到两百多；隔帧后在 360+ 帧下预览仍有 180Hz 更新。
		const bool CameraMoving = Camera.Dragging() || Camera.ZoomAnimating();
		const bool DeferForHighFps = CameraMoving && InputDt > 0.0f && InputDt < (1.0f / 180.0f);

		// 使用画布对应的物理像素，避免高分屏把固定纹理再次放大。
		const int TargetWidth = std::clamp((int)std::ceil(Preview.w * pGameClient->Graphics()->ScreenWidth() / pUi->Screen()->w), 128, 4096);
		const int TargetHeight = std::max(32, (int)std::round(TargetWidth / Aspect));
		const uint32_t ResetVersion = pGameClient->Graphics()->GraphicsResourcesResetVersion();
		if(pEntry->m_GraphicsResetVersion != ResetVersion)
			pEntry->m_RenderTarget.Invalidate();
		if(!pEntry->m_RenderTarget.IsValid() || pEntry->m_TargetWidth != TargetWidth || pEntry->m_TargetHeight != TargetHeight)
		{
			// 候选创建失败时保留上一张完整目标与尺寸，下帧沿原条件重试。
			IGraphics::CRenderTargetHandle Target;
			try
			{
				Target = pGameClient->Graphics()->CreateRenderTarget(TargetWidth, TargetHeight);
			}
			catch(const std::bad_alloc &)
			{
			}
			catch(const std::length_error &)
			{
			}
			if(!Target.IsValid())
			{
				pUi->DoLabel(&Preview, Localize("Map preview rendering unavailable"), 10.0f, TEXTALIGN_MC);
				return;
			}
			if(pEntry->m_RenderTarget.IsValid())
				pGameClient->Graphics()->DestroyRenderTarget(&pEntry->m_RenderTarget);
			// 旧目标销毁命令已排队；无分配地把候选所有权交给缓存项。
			pEntry->m_RenderTarget = Target;
			pEntry->m_TargetHeight = TargetHeight;
			pEntry->m_TargetWidth = TargetWidth;
			pEntry->m_NeedsRender = true;
			pEntry->m_GraphicsResetVersion = ResetVersion;
		}
		if(!pEntry->m_RenderTarget.IsValid())
		{
			pUi->DoLabel(&Preview, Localize("Map preview rendering unavailable"), 10.0f, TEXTALIGN_MC);
			return;
		}

		const bool EntityOnly = g_Config.m_QmMapPreviewEntityOnly != 0;
		const bool DynamicBackground = EntityOnly && !IsDefaultBackgroundEntitiesValue(g_Config.m_ClBackgroundEntities) && !IsBackgroundImageExtension(g_Config.m_ClBackgroundEntities);
		const bool ViewChanged = Camera.Center() != pEntry->m_RenderedCenter || Camera.Zoom() != pEntry->m_RenderedZoom || EntityOnly != pEntry->m_RenderedEntities || PreviewBackdrop != pEntry->m_RenderedBackdrop ||
					 (EntityOnly && (pEntry->m_RenderedBackgroundColor != g_Config.m_ClBackgroundEntitiesColor || str_comp(pEntry->m_aRenderedBackground, g_Config.m_ClBackgroundEntities) != 0)) || DynamicBackground;
		const bool DeferRender = DeferForHighFps && !pEntry->m_NeedsRender && pEntry->m_RenderPhase;
		pEntry->m_RenderPhase = DeferForHighFps ? !pEntry->m_RenderPhase : false;
		if(pEntry->m_NeedsRender || (ViewChanged && !DeferRender))
		{
			try
			{
				// 离屏渲染期间禁用共享高斯模糊，避免预览内部触发 UI 玻璃效果；
				// 左下提示的模糊在作用域结束后单独准备。
				CUiScopedGaussianBlurSuppression RenderBlurSuppression(pUi);
				CScopedPreviewAspect AspectScope(*pGameClient->Graphics(), Aspect);
				CQmMapPreviewDrawScope DrawScope(*pUi);
				pEntry->m_pRenderer->SetEntityOnly(EntityOnly);
				if(DrawScope.BeginRenderTarget(pEntry->m_RenderTarget, PreviewBackdrop))
				{
					// Begin 已清除旧像素；只有整次绘制与 End 成功才重新标记完整。
					pEntry->m_NeedsRender = true;
					if(EntityOnly)
						pGameClient->m_Background.RenderPreview(Camera.Center(), Camera.Zoom(), *pEntry->m_pRenderer);
					// FULL_DESIGN 明确跳过实体；实体模式使用包含完整实体层的前景策略。
					pEntry->m_pRenderer->RenderCustomWithCamera(Camera.Center(), Camera.Zoom(), EntityOnly ? ERenderType::RENDERTYPE_FOREGROUND : ERenderType::RENDERTYPE_FULL_DESIGN);
					if(EntityOnly && g_Config.m_QmMovingTilesEntities)
						pEntry->m_pRenderer->RenderMovingTiles(Camera.Center(), Camera.Zoom());
					DrawScope.EndRenderTarget();
					pEntry->m_RenderedCenter = Camera.Center();
					pEntry->m_RenderedZoom = Camera.Zoom();
					pEntry->m_RenderedEntities = EntityOnly;
					pEntry->m_RenderedBackgroundColor = g_Config.m_ClBackgroundEntitiesColor;
					pEntry->m_RenderedBackdrop = PreviewBackdrop;
					str_copy(pEntry->m_aRenderedBackground, g_Config.m_ClBackgroundEntities);
					pEntry->m_NeedsRender = false;
					pEntry->m_RenderSerial = ++pRenderer->m_RenderSerial;
				}
			}
			catch(const std::bad_alloc &)
			{
			}
			catch(const std::length_error &)
			{
			}
		}
		if(pEntry->m_NeedsRender)
		{
			pUi->DoLabel(&Preview, Localize("Initializing map layers"), 10.0f, TEXTALIGN_MC);
			return;
		}

		int BackendMajor = 0, BackendMinor = 0, BackendPatch = 0;
		const char *pBackendName = "";
		const auto Backend = pGameClient->Graphics()->GetDetectedContextVersion(BackendMajor, BackendMinor, BackendPatch, pBackendName) ? QmDummyMiniViewLayout::ResolveBackend(pBackendName) : QmDummyMiniViewLayout::EBackend::UNKNOWN;
		IGraphics::SRenderTargetDrawParams DrawParams;
		DrawParams.m_X = DrawRect.x;
		DrawParams.m_Y = DrawRect.y;
		DrawParams.m_W = DrawRect.w;
		DrawParams.m_H = DrawRect.h;
		DrawParams.m_Alpha = pUi->ControlAlphaScale();
		DrawParams.m_Corners = IGraphics::CORNER_ALL;
		DrawParams.m_Rounding = ui_token::radius::TIGHT;
		DrawParams.m_CornerSmoothing = QmEffectiveCornerSmoothing();
		DrawParams.m_CornerCurve = (float)g_Config.m_QmUiCornerCurve;
		DrawParams.m_CornerSeam = QmEffectiveCapsuleSeam();
		if(Backend == QmDummyMiniViewLayout::EBackend::VULKAN)
			DrawParams.SetTextureCoordinates(0.0f, 0.0f, 1.0f, 1.0f);
		const CUIRect Clip = pUi->IsClipped() ? Preview.Intersection(*pUi->ClipArea()) : Preview;
		bool Drawn = false;
		try
		{
			CQmMapPreviewDrawScope DrawScope(*pUi);
			pUi->ClipEnable(&Clip);
			pGameClient->Graphics()->DrawRenderTarget(pEntry->m_RenderTarget, DrawParams);
			Drawn = true;
		}
		catch(const std::bad_alloc &)
		{
		}
		catch(const std::length_error &)
		{
		}
		if(Drawn)
			DrawMapPreviewHint(pGameClient, pUi, *pRenderer, *pEntry, DrawRect, Backend == QmDummyMiniViewLayout::EBackend::VULKAN, CameraMoving);
	}
} // namespace

void CQmMapPreviewPanel::Init(CGameClient *pGameClient)
{
	if(pGameClient == nullptr)
		return;
	if(m_pRenderState != nullptr && m_pGameClient == pGameClient && m_pfnDrawCanvas != nullptr && m_pInitRetryGameClient == nullptr)
	{
		m_pInitRetryGameClient = nullptr;
		m_pfnRetryInit = nullptr;
		return;
	}
	m_pInitRetryGameClient = pGameClient;
	m_pfnRetryInit = [](CQmMapPreviewPanel *pPanel) {
		pPanel->Init(pPanel->m_pInitRetryGameClient);
	};
	try
	{
		auto pRenderer = std::make_unique<SRenderer>();
		pRenderer->m_pGraphics = pGameClient->Graphics();
		pRenderer->m_pCache = std::make_unique<CQmMapPreviewCache>(pGameClient->Graphics());
		// 候选全部备齐后才回收原包；删除失败的包仍占着 owner，不能被候选覆盖。
		auto *pPrevious = static_cast<SRenderer *>(m_pRenderState);
		if(pPrevious != nullptr && !pPrevious->m_pCache->Clear())
		{
			m_pfnDrawCanvas = nullptr;
			return;
		}
		if(pPrevious != nullptr)
			pPrevious->ReleaseHintBlur();
		if(m_pfnDestroyRenderState != nullptr)
			m_pfnDestroyRenderState(m_pRenderState);
		m_pGameClient = pGameClient;
		m_pRenderState = pRenderer.release();
		m_pfnDestroyRenderState = [](void *pState) noexcept { delete static_cast<SRenderer *>(pState); };
		m_pfnDrawCanvas = &DrawCanvas;
		m_pInitRetryGameClient = nullptr;
		m_pfnRetryInit = nullptr;
	}
	catch(const std::bad_alloc &)
	{
	}
	catch(const std::length_error &)
	{
	}
}

void CQmMapPreviewPanel::Shutdown()
{
	m_pfnDrawCanvas = nullptr;
	m_pGameClient = nullptr;
	m_pInitRetryGameClient = nullptr;
	m_pfnRetryInit = nullptr;
	auto *pRenderer = static_cast<SRenderer *>(m_pRenderState);
	if(pRenderer != nullptr && !pRenderer->m_pCache->Clear())
		return;
	if(pRenderer != nullptr)
		pRenderer->ReleaseHintBlur();
	if(m_pfnDestroyRenderState != nullptr)
		m_pfnDestroyRenderState(m_pRenderState);
	m_pRenderState = nullptr;
	m_pfnDestroyRenderState = nullptr;
}
