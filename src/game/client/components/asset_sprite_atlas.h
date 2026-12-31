#ifndef GAME_CLIENT_COMPONENTS_ASSET_SPRITE_ATLAS_H
#define GAME_CLIENT_COMPONENTS_ASSET_SPRITE_ATLAS_H

#include <engine/gfx/image_manipulation.h>
#include <engine/image.h>
#include <engine/storage.h>

#include <generated/client_data.h>

#include <optional>
#include <utility>

// 一次资源包加载独占回退图。纹理、轮廓和光效在同一作用域借用，失败也只尝试一次。
template<typename TGraphics>
class CAssetSpriteAtlas
{
	TGraphics &m_Graphics;
	const CImageInfo &m_Image;
	const char *m_pDefaultPath;
	bool m_AllowFallback;
	bool m_Tried = false;
	std::optional<CImageInfo> m_Default;
	inline static const std::optional<CImageInfo> s_NoFallback{};

public:
	CAssetSpriteAtlas(TGraphics &Graphics, const CImageInfo &Image, const char *pDefaultPath, bool AllowFallback) :
		m_Graphics(Graphics),
		m_Image(Image),
		m_pDefaultPath(pDefaultPath),
		m_AllowFallback(AllowFallback)
	{
	}
	~CAssetSpriteAtlas() { ReleaseDefault(); }
	CAssetSpriteAtlas(const CAssetSpriteAtlas &) = delete;
	CAssetSpriteAtlas &operator=(const CAssetSpriteAtlas &) = delete;

	void ReleaseDefault()
	{
		if(m_Default)
		{
			m_Default->Free();
			m_Default.reset();
		}
	}

	// 旧版游戏图集的冰冻拾取物独立补齐，不能顺带启用其他空白格的回退。
	const std::optional<CImageInfo> &Default()
	{
		if(!m_Tried)
		{
			m_Tried = true;
			COwnedImage Image;
			if(m_Graphics.LoadPng(Image.Image(), m_pDefaultPath, IStorage::TYPE_ALL))
				m_Default.emplace(std::move(Image.Image()));
		}
		return m_Default;
	}

	const std::optional<CImageInfo> &Fallback() const
	{
		return m_AllowFallback ? m_Default : s_NoFallback;
	}

	// 需要同步生成轮廓或空白告警时，返回当前格实际选用的回退图，避免重复扫描。
	const std::optional<CImageInfo> &FallbackFor(const CDataSprite &Sprite, bool *pStaysBlank = nullptr)
	{
		if(pStaysBlank)
			*pStaysBlank = false;
		if(!pStaysBlank && (!m_AllowFallback || (m_Tried && !m_Default)))
			return s_NoFallback;

		size_t X, Y, Width, Height;
		bool Outside = false;
		const bool Resolved = Sprite.m_pSet && m_Image.m_pData &&
				      ResolveSpritePixelRect(m_Image.m_Width, m_Image.m_Height, Sprite.m_pSet->m_Gridx, Sprite.m_pSet->m_Gridy,
					      Sprite.m_X, Sprite.m_Y, Sprite.m_W, Sprite.m_H, X, Y, Width, Height, &Outside);
		const bool Blank = Resolved && IsImageRectFullyTransparent(m_Image, X, Y, Width, Height);
		if(!Blank && !Outside)
			return s_NoFallback;
		if(m_AllowFallback && Default())
			return m_Default;
		if(pStaysBlank)
			*pStaysBlank = Blank;
		return s_NoFallback;
	}

	auto Load(const CDataSprite &Sprite)
	{
		// 仅需纹理时，取得回退图后继续由图形接口按格判断。
		const auto &FallbackImage = m_Tried ? Fallback() : FallbackFor(Sprite);
		return m_Graphics.LoadSpriteTexture(m_Image, FallbackImage, &Sprite);
	}

	auto Load(int SpriteId) { return Load(g_pData->m_aSprites[SpriteId]); }
};

#endif
