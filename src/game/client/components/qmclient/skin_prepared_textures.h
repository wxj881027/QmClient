#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_PREPARED_TEXTURES_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_PREPARED_TEXTURES_H

#include <engine/gfx/image_manipulation.h>
#include <engine/shared/jobs.h>

#include <generated/client_data.h>

#include <array>
#include <memory>

// 未上传的像素由任务持有；上传后 CImageInfo 被移空，析构只回收剩余 CPU 数据。
// 与远程的差别：越界精灵在本地是**预期情形**（空白材质包只做了图集的部分区域），
// 故按精灵粒度记录可用性，任一提取失败都不让整批预备作废——主线程对缺失精灵
// 仍需回落到 LoadSpriteTexture，以触发 qm_blank_asset_fallback 的空白素材回退。
class CQmPreparedSkinTextures
{
	std::array<std::array<CImageInfo, 12>, 2> m_aaImages;
	std::array<std::array<bool, 12>, 2> m_aaAvailable{};

public:
	CQmPreparedSkinTextures() = default;
	CQmPreparedSkinTextures(const CQmPreparedSkinTextures &) = delete;
	CQmPreparedSkinTextures &operator=(const CQmPreparedSkinTextures &) = delete;
	// NOLINTNEXTLINE(modernize-use-equals-default) -- CImageInfo 没有析构函数，必须显式释放
	~CQmPreparedSkinTextures()
	{
		for(auto &aImages : m_aaImages)
			for(auto &Image : aImages)
				Image.Free();
	}

	static int SpriteId(size_t Index)
	{
		constexpr int aSprites[] = {SPRITE_TEE_BODY, SPRITE_TEE_BODY_OUTLINE, SPRITE_TEE_FOOT, SPRITE_TEE_FOOT_OUTLINE,
			SPRITE_TEE_HAND, SPRITE_TEE_HAND_OUTLINE, SPRITE_TEE_EYE_NORMAL, SPRITE_TEE_EYE_ANGRY,
			SPRITE_TEE_EYE_PAIN, SPRITE_TEE_EYE_HAPPY, SPRITE_TEE_EYE_DEAD, SPRITE_TEE_EYE_SURPRISE};
		return aSprites[Index];
	}
	CImageInfo &Image(size_t Variant, size_t Index) { return m_aaImages[Variant][Index]; }
	bool Available(size_t Variant, size_t Index) const { return m_aaAvailable[Variant][Index]; }
	bool PrepareVariant(size_t Variant, const CImageInfo &Source, const CDataSprite *pSprites, const IJob *pJob = nullptr)
	{
		bool Complete = true;
		for(size_t Index = 0; Index < m_aaImages[Variant].size(); ++Index)
		{
			if(pJob && pJob->State() == IJob::STATE_ABORTED)
				return false;
			m_aaAvailable[Variant][Index] = ExtractSpriteImage(Source, &pSprites[SpriteId(Index)], Image(Variant, Index));
			if(!m_aaAvailable[Variant][Index])
				Complete = false;
		}
		return Complete;
	}
};

inline std::unique_ptr<CQmPreparedSkinTextures> QmPrepareSkinTextures(const CImageInfo &Original, const CImageInfo &Colorable, const CDataSprite *pSprites)
{
	auto pResult = std::make_unique<CQmPreparedSkinTextures>();
	pResult->PrepareVariant(0, Original, pSprites);
	pResult->PrepareVariant(1, Colorable, pSprites);
	return pResult;
}

#endif
