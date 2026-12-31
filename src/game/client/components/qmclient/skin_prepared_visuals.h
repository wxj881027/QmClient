#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_PREPARED_VISUALS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_PREPARED_VISUALS_H

#include "qm_chat_avatar.h"
#include "qm_skin_outline.h"
#include "skin_prepared_textures.h"

#include <generated/client_data.h>

#include <game/client/skin.h>

// 解码任务只准备 CPU 素材，发布后由主线程接管；此处不创建或释放 GPU 纹理。
// 字段名按本地 CSkin 的口径（m_Qm*），不采用远程的 m_p* 命名。
struct SQmPreparedSkinVisuals
{
	std::shared_ptr<const QmChatAvatar::SSource> m_pOriginalAvatar;
	std::shared_ptr<const QmChatAvatar::SSource> m_pColorableAvatar;
	std::shared_ptr<CQmSkinOutline> m_pBodyOutline;
	std::shared_ptr<CQmSkinOutline> m_pFeetOutline;

	void Apply(CSkin &Skin) const
	{
		Skin.m_OriginalSkin.m_QmChatAvatar = m_pOriginalAvatar;
		Skin.m_ColorableSkin.m_QmChatAvatar = m_pColorableAvatar;
		Skin.m_OriginalSkin.m_QmBodyOutline = m_pBodyOutline;
		Skin.m_OriginalSkin.m_QmFeetOutline = m_pFeetOutline;
	}
};

inline constexpr size_t QM_SKIN_AVATAR_SPRITES[] = {0, 1, 2, 3, 6};

// 聊天导出的头像素材：把皮肤图里用到的部件缩成 CPU 副本，之后与纹理句柄和皮肤缓存解耦。
// 单列出来供增量上传路径（设置页逐张上传收尾）复用，避免两处各留一份实现。
inline std::shared_ptr<const QmChatAvatar::SSource> QmPrepareSkinChatAvatar(const CImageInfo &Image, const CDataSprite *pSprites,
	const CQmPreparedSkinTextures *pPrepared = nullptr, const QmChatAvatar::SSource *pOriginal = nullptr)
{
	auto pSource = std::make_shared<QmChatAvatar::SSource>();
	for(size_t Index = 0; Index < std::size(QM_SKIN_AVATAR_SPRITES); ++Index)
	{
		const size_t Sprite = QM_SKIN_AVATAR_SPRITES[Index];
		// 只有少数部件着色时，原样复用其余部件已经做过四点采样的像素。
		if(pOriginal && pPrepared && pPrepared->VariantsShare(Sprite))
			pSource->m_aSprites[Index] = pOriginal->m_aSprites[Index];
		else
			pSource->m_aSprites[Index] = QmChatAvatar::CopySprite(Image, pSprites[CQmPreparedSkinTextures::SpriteId(Sprite)]);
	}
	return pSource;
}

inline SQmPreparedSkinVisuals QmPrepareOriginalSkinVisuals(const CImageInfo &Original, const CDataSprite *pSprites, const IJob *pJob = nullptr)
{
	SQmPreparedSkinVisuals Visuals;
	Visuals.m_pOriginalAvatar = QmPrepareSkinChatAvatar(Original, pSprites);
	if(pJob && pJob->State() == IJob::STATE_ABORTED)
		return {};
	Visuals.m_pBodyOutline = QmCreateSkinOutline(Original, pSprites[SPRITE_TEE_BODY], pSprites[SPRITE_TEE_BODY_OUTLINE], vec2(64, 64));
	if(pJob && pJob->State() == IJob::STATE_ABORTED)
		return {};
	Visuals.m_pFeetOutline = QmCreateSkinOutline(Original, pSprites[SPRITE_TEE_FOOT], pSprites[SPRITE_TEE_FOOT_OUTLINE], vec2(64, 32));
	return Visuals;
}

#endif
