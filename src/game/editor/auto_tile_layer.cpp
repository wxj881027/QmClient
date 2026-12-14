#include "auto_tile_layer.h"

#include "editor.h"
#include "editor_action.h"
#include "mapitems/image.h"
#include "mapitems/layer_game.h"
#include "mapitems/layer_group.h"
#include "mapitems/layer_tiles.h"
#include "mapitems/map.h"

#include <base/hash.h>
#include <base/log.h>
#include <base/str.h>

#include <game/localization.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <stdexcept>
#include <utility>

namespace EditorAutoTile
{
	bool Ready(const CEditorImage &Image)
	{
		return Image.m_Texture.IsValid() && !Image.m_Texture.IsNullTexture() && Image.Graphics()->IsTextureHandleAllocated(Image.m_Texture) && !Image.m_pDecodeJob &&
		       Image.m_pData && Image.m_Format == CImageInfo::FORMAT_RGBA && Image.m_Width > 0 && Image.m_Height > 0 &&
		       Image.m_Width <= std::numeric_limits<int>::max() && Image.m_Height <= std::numeric_limits<int>::max();
	}

	bool CanUse(const CEditorMap &Map, const std::shared_ptr<CLayerTiles> &pSource)
	{
		return pSource && Map.m_vSelectedLayers.size() == 1 && Map.SelectedGroup() && Map.SelectedLayer(0) == pSource &&
		       (pSource == Map.m_pGameLayer || !pSource->IsEntitiesLayer()) && pSource->m_pTiles &&
		       pSource->m_Width > 0 && pSource->m_Height > 0 && pSource->m_Width <= std::numeric_limits<int>::max() / pSource->m_Height;
	}

	bool SLink::Usable(const CLayerGroup &Group, const CLayerTiles &Target) const
	{
		const auto pSource = m_pSource.lock();
		const auto pImage = m_pImage.lock();
		const auto &vpImages = Group.Map()->m_vpImages;
		return pSource && pSource.get() != &Target && pImage && Ready(*pImage) && !Target.m_Readonly && !Target.IsEntitiesLayer() &&
		       Target.m_Image >= 0 && (size_t)Target.m_Image < vpImages.size() && vpImages[Target.m_Image] == pImage &&
		       pImage->m_Texture.Id() == m_TextureId && pImage->m_Texture.Generation() == m_Generation &&
		       pSource->m_Width == Target.m_Width && pSource->m_Height == Target.m_Height &&
		       std::find(Group.m_vpLayers.begin(), Group.m_vpLayers.end(), pSource) != Group.m_vpLayers.end();
	}

	static STiles View(const CLayerTiles &Layer)
	{
		return {Layer.m_pTiles, Layer.m_Width, Layer.m_Height};
	}

	void SyncFollowers(CLayerGroup &Group)
	{
		for(const auto &pLayer : Group.m_vpLayers)
		{
			if(pLayer->m_Type != LAYERTYPE_TILES)
				continue;
			auto &Target = static_cast<CLayerTiles &>(*pLayer);
			const auto &pLink = Target.m_pAutoTileLink;
			if(!pLink || !pLink->m_Follow || !pLink->Usable(Group, Target))
				continue;

			const auto pSource = pLink->m_pSource.lock();
			if(!pSource || pSource->m_TilesHistory.empty())
				continue;
			try
			{
				// 暂存完再一次提交。直接写装饰层，避免触发“实时游戏图块”反向改写物理层。
				EditorTileStateChangeHistory<STileStateChange> Pending;
				pLink->m_Plan.Changes(View(*pSource), View(Target), pSource->m_TilesHistory, [&](int X, int Y, uint8_t Index) {
					const auto Row = Target.m_TilesHistory.find(Y);
					if(Row != Target.m_TilesHistory.end() && Row->second.contains(X))
						return;
					const CTile Previous = Target.m_pTiles[(size_t)Y * Target.m_Width + X];
					Pending[Y][X] = {true, Previous, CTile{Index, 0, 0, 0}};
				});
				for(auto &[Y, Line] : Pending)
				{
					for(const auto &[X, Change] : Line)
						Target.SetTileIgnoreHistory(X, Y, Change.m_Current);
					auto Existing = Target.m_TilesHistory.find(Y);
					if(Existing != Target.m_TilesHistory.end())
						Existing->second.merge(Line);
				}
				Target.m_TilesHistory.merge(Pending);
			}
			catch(const std::bad_alloc &)
			{
				pLink->m_Follow = false;
				log_error("editor/autotile", "Out of memory updating the decoration layer");
				Group.Editor()->ShowFileDialogError("%s", Localize("Out of memory. Follow drawing was turned off.", "Editor"));
			}
		}
	}

	// 保留打包后的图像，重做不依赖磁盘上的原文件。按对象查找避免资源重排后误删。
	class CGenerateAction final : public IEditorAction
	{
		std::shared_ptr<CLayerGroup> m_pGroup;
		std::shared_ptr<CLayerTiles> m_pLayer;
		std::shared_ptr<CEditorImage> m_pImage;
		bool m_OwnsImage;

	public:
		CGenerateAction(CEditorMap *pMap, std::shared_ptr<CLayerGroup> pGroup, std::shared_ptr<CLayerTiles> pLayer, std::shared_ptr<CEditorImage> pImage, bool OwnsImage) :
			IEditorAction(pMap), m_pGroup(std::move(pGroup)), m_pLayer(std::move(pLayer)), m_pImage(std::move(pImage)), m_OwnsImage(OwnsImage)
		{
			str_copy(m_aDisplayText, Localize("Auto tile", "Editor"));
		}

		void Undo() override
		{
			auto &vpLayers = m_pGroup->m_vpLayers;
			const auto Layer = std::find(vpLayers.begin(), vpLayers.end(), m_pLayer);
			if(Layer == vpLayers.end())
				return;
			vpLayers.erase(Layer);
			auto &vpImages = Map()->m_vpImages;
			const auto Image = std::find(vpImages.begin(), vpImages.end(), m_pImage);
			const auto &Link = *m_pLayer->m_pAutoTileLink;
			if(m_OwnsImage && Image != vpImages.end() && m_pImage->m_Texture.Id() == Link.m_TextureId &&
				m_pImage->m_Texture.Generation() == Link.m_Generation && !Map()->IsImageUsed((int)(Image - vpImages.begin())))
			{
				const int Removed = (int)(Image - vpImages.begin());
				vpImages.erase(Image);
				Map()->ModifyImageIndex([Removed](int *pIndex) {
					if(*pIndex > Removed)
						--*pIndex;
				});
				if(Map()->m_SelectedImage >= Removed)
					Map()->m_SelectedImage = std::max(0, Map()->m_SelectedImage - 1);
			}
			const auto Source = std::find(vpLayers.begin(), vpLayers.end(), Link.m_pSource.lock());
			const auto Group = std::find(Map()->m_vpGroups.begin(), Map()->m_vpGroups.end(), m_pGroup);
			if(Group != Map()->m_vpGroups.end() && Source != vpLayers.end())
				Map()->SelectLayer((int)(Source - vpLayers.begin()), (int)(Group - Map()->m_vpGroups.begin()));
			else
				Map()->NormalizeSelection();
			Map()->OnModify();
		}

		void Redo() override { TryRedo(); }

		bool TryRedo() override
		{
			auto &vpImages = Map()->m_vpImages;
			auto &vpLayers = m_pGroup->m_vpLayers;
			const auto Group = std::find(Map()->m_vpGroups.begin(), Map()->m_vpGroups.end(), m_pGroup);
			if(Group == Map()->m_vpGroups.end() || std::find(vpLayers.begin(), vpLayers.end(), m_pLayer) != vpLayers.end())
				return false;
			if(!Ready(*m_pImage) || m_pImage->m_Texture.Id() != m_pLayer->m_pAutoTileLink->m_TextureId || m_pImage->m_Texture.Generation() != m_pLayer->m_pAutoTileLink->m_Generation)
				return false;
			auto Image = std::find(vpImages.begin(), vpImages.end(), m_pImage);
			vpLayers.reserve(vpLayers.size() + 1);
			if(Image == vpImages.end())
			{
				if(!m_OwnsImage || vpImages.size() >= MAX_MAPIMAGES || std::any_of(vpImages.begin(), vpImages.end(), [&](const auto &pOther) {
					   return str_comp(pOther->m_aName, m_pImage->m_aName) == 0;
				   }))
					return false;
				// 与编辑器的图像排序一致，只移动新图像之后的引用。
				const auto Insert = std::find_if(vpImages.begin(), vpImages.end(), [&](const auto &pOther) {
					return str_comp(pOther->m_aName, m_pImage->m_aName) > 0;
				});
				Image = vpImages.insert(Insert, m_pImage);
				const int Added = (int)(Image - vpImages.begin());
				Map()->ModifyImageIndex([Added](int *pIndex) {
					if(*pIndex >= Added)
						++*pIndex;
				});
				if(Map()->m_SelectedImage >= Added)
					++Map()->m_SelectedImage;
			}
			m_pLayer->m_Image = (int)(Image - vpImages.begin());
			m_pGroup->AddLayer(m_pLayer);
			m_pGroup->m_Collapse = false;
			Map()->SelectLayer((int)vpLayers.size() - 1, (int)(Group - Map()->m_vpGroups.begin()));
			return true;
		}
	};

	static std::shared_ptr<CEditorImage> PackImage(CEditorMap &Map, const CEditorImage &Original, const SGrid &Grid, const SPlan &Plan)
	{
		const int Size = PackedSize(Grid, (int)Original.m_Width, (int)Original.m_Height);
		auto pImage = std::make_shared<CEditorImage>(&Map);
		pImage->m_Width = pImage->m_Height = Size;
		pImage->m_Format = CImageInfo::FORMAT_RGBA;
		size_t InputSize, OutputSize;
		if(!Size || !Original.DataSize(InputSize) || !pImage->DataSize(OutputSize))
			return nullptr;
		pImage->m_pData = static_cast<uint8_t *>(std::malloc(OutputSize));
		if(!pImage->m_pData || !Pack(Grid, Plan, (int)Original.m_Width, (int)Original.m_Height,
					       {Original.m_pData, InputSize}, {pImage->m_pData, OutputSize}))
			return nullptr;

		char aHash[SHA256_MAXSTRSIZE];
		sha256_str(sha256(pImage->m_pData, OutputSize), aHash, sizeof(aHash));
		str_format(pImage->m_aName, sizeof(pImage->m_aName), "autotile_%.16s", aHash);
		for(const auto &pExisting : Map.m_vpImages)
		{
			if(str_comp(pExisting->m_aName, pImage->m_aName) != 0)
				continue;
			if(Ready(*pExisting) && !pExisting->m_External && pExisting->m_Width == pImage->m_Width && pExisting->m_Height == pImage->m_Height &&
				std::memcmp(pExisting->m_pData, pImage->m_pData, OutputSize) == 0)
				return pExisting;
			return nullptr;
		}

		auto *pGraphics = Map.Editor()->Graphics();
		pImage->m_Texture = pGraphics->LoadTextureRaw(*pImage, pGraphics->TextureLoadFlags(), pImage->m_aName);
		return Ready(*pImage) ? pImage : nullptr;
	}

	const char *Generate(CEditorMap &Map, const std::shared_ptr<CLayerTiles> &pSource, const std::shared_ptr<CEditorImage> &pImage, const SRecipe &Recipe, bool Follow)
	try
	{
		if(!CanUse(Map, pSource) || !pImage || !Ready(*pImage) ||
			std::find(Map.m_vpImages.begin(), Map.m_vpImages.end(), pImage) == Map.m_vpImages.end() ||
			!Recipe.m_Grid.Fits((int)pImage->m_Width, (int)pImage->m_Height))
			return Localize("Check the source layer, image and grid size.", "Editor");
		const auto Plan = Compile(Recipe, pSource == Map.m_pGameLayer);
		if(!Plan || !Plan->m_NumCells)
			return Localize("Assign a tile before generating a layer.", "Editor");

		auto pArt = std::make_shared<CLayerTiles>(&Map, pSource->m_Width, pSource->m_Height);
		const auto Source = View(*pSource);
		bool HasTiles = false;
		for(int Y = 0; Y < Source.m_Height; ++Y)
			for(int X = 0; X < Source.m_Width; ++X)
			{
				const uint8_t Index = Plan->At(Source, X, Y);
				pArt->m_pTiles[(size_t)Y * Source.m_Width + X].m_Index = Index;
				HasTiles |= Index != 0;
			}
		if(!HasTiles && !Follow)
			return Localize("No matches. Draw the selected terrain or turn on follow drawing.", "Editor");

		const auto pAtlas = Recipe.m_Grid.m_Native ? pImage : PackImage(Map, *pImage, Recipe.m_Grid, *Plan);
		if(!pAtlas)
			return Localize("Could not build the tile atlas. The original image is unchanged.", "Editor");
		const bool NewImage = std::find(Map.m_vpImages.begin(), Map.m_vpImages.end(), pAtlas) == Map.m_vpImages.end();
		if(NewImage && Map.m_vpImages.size() >= MAX_MAPIMAGES)
			return Localize("Free an image slot for the generated tile atlas.", "Editor");

		const auto pGroup = Map.SelectedGroup();
		str_format(pArt->m_aName, sizeof(pArt->m_aName), "Auto %d", (int)pGroup->m_vpLayers.size() + 1);
		pArt->m_pAutoTileLink = std::make_shared<SLink>(SLink{pSource, pAtlas, pAtlas->m_Texture.Id(), pAtlas->m_Texture.Generation(), Follow, *Plan});

		auto pAction = std::make_shared<CGenerateAction>(&Map, pGroup, pArt, pAtlas, NewImage);
		if(!pAction->TryRedo())
			return Localize("Could not add the decoration layer.", "Editor");
		try
		{
			Map.m_EditorHistory.RecordAction(pAction);
		}
		catch(...)
		{
			pAction->Undo();
			throw;
		}
		return nullptr;
	}
	catch(const std::bad_alloc &)
	{
		return Localize("Not enough memory to create the decoration layer.", "Editor");
	}
	catch(const std::length_error &)
	{
		return Localize("The requested tile layer dimensions are too large.", "Editor");
	}
}
