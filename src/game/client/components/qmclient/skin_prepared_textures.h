#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_PREPARED_TEXTURES_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_PREPARED_TEXTURES_H

#include <engine/gfx/image_manipulation.h>
#include <engine/shared/jobs.h>

#include <generated/client_data.h>

#include <game/client/skin.h>

#include <array>
#include <cstdint>
#include <iterator>
#include <memory>

// 每个槽指向自己或同一皮肤内更早的原始槽。0 预留给提取失败的精灵，上传时仍走
// LoadSpriteTexture，以保留 qm_blank_asset_fallback 对不完整材质包的处理。
class CQmPreparedSkinTextures
{
	std::array<CImageInfo, CSkin::NUM_TEXTURE_SLOTS> m_aImages;
	std::array<uint8_t, CSkin::NUM_TEXTURE_SLOTS> m_aSources{};
	unsigned m_Refusals = 0;
	bool m_LegacyUpload = false;

	size_t SourceSlot(size_t Slot) const { return m_aSources[Slot] ? m_aSources[Slot] - 1 : Slot; }
	size_t FindSource(size_t Slot, const CImageInfo &Source, const CDataSprite &Sprite, const IJob *pJob) const;

public:
	CQmPreparedSkinTextures() = default;
	CQmPreparedSkinTextures(const CQmPreparedSkinTextures &) = delete;
	CQmPreparedSkinTextures &operator=(const CQmPreparedSkinTextures &) = delete;
	// NOLINTNEXTLINE(modernize-use-equals-default) -- CImageInfo 没有析构函数，必须显式释放
	~CQmPreparedSkinTextures()
	{
		for(auto &Image : m_aImages)
			Image.Free();
	}

	static int SpriteId(size_t Index)
	{
		constexpr int aSprites[] = {SPRITE_TEE_BODY, SPRITE_TEE_BODY_OUTLINE, SPRITE_TEE_FOOT, SPRITE_TEE_FOOT_OUTLINE,
			SPRITE_TEE_HAND, SPRITE_TEE_HAND_OUTLINE, SPRITE_TEE_EYE_NORMAL, SPRITE_TEE_EYE_ANGRY,
			SPRITE_TEE_EYE_PAIN, SPRITE_TEE_EYE_HAPPY, SPRITE_TEE_EYE_DEAD, SPRITE_TEE_EYE_SURPRISE};
		static_assert(std::size(aSprites) == CSkin::SPRITES_PER_VARIANT);
		return aSprites[Index];
	}
	const CImageInfo &Image(size_t Variant, size_t Index) const { return m_aImages[SourceSlot(Variant * CSkin::SPRITES_PER_VARIANT + Index)]; }
	bool Available(size_t Variant, size_t Index) const { return m_aSources[Variant * CSkin::SPRITES_PER_VARIANT + Index] != 0; }
	bool VariantsShare(size_t Index) const { return m_aSources[Index] != 0 && m_aSources[Index] == m_aSources[CSkin::SPRITES_PER_VARIANT + Index]; }
	bool PrepareVariant(size_t Variant, const CImageInfo &Source, const CDataSprite *pSprites, const IJob *pJob = nullptr);

	// 每次只上传一张独立纹理，然后立即绑定后续已就绪的别名。游标使用逻辑槽位。
	int UploadCount(size_t First = 0) const;
	bool UploadNext(IGraphics &Graphics, CSkin &Skin, size_t &Slot, const CImageInfo &Original, const CImageInfo &Colorable, const CDataSprite *pSprites, size_t *pPreparedBytes = nullptr, bool AllowDefer = false);
	bool Deferred() const { return m_Refusals != 0; }
};

inline std::unique_ptr<CQmPreparedSkinTextures> QmPrepareSkinTextures(const CImageInfo &Original, const CImageInfo &Colorable, const CDataSprite *pSprites)
{
	auto pResult = std::make_unique<CQmPreparedSkinTextures>();
	pResult->PrepareVariant(0, Original, pSprites);
	pResult->PrepareVariant(1, Colorable, pSprites);
	return pResult;
}

#endif
