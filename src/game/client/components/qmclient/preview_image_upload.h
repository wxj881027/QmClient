#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_PREVIEW_IMAGE_UPLOAD_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_PREVIEW_IMAGE_UPLOAD_H

#include <engine/graphics.h>

enum class EQmMapPreviewUpload
{
	COMPLETE,
	RETRY,
	DISCARDED,
};

// 浏览器、菜单主题和实体背景共用同一份像素所有权约定。已提交的纹理由预览缓存负责卸载，
// 尚未接管的像素归加载任务所有，可以在下一帧重试。
inline EQmMapPreviewUpload QmUploadMapPreviewImage(IGraphics &Graphics, CImageInfo &Image, int Usage, const char *pName, IGraphics::CTextureHandle &Output)
{
	if(!Image.m_pData || !Image.m_Width || !Image.m_Height)
	{
		Image.Free();
		return EQmMapPreviewUpload::COMPLETE;
	}
	const int Flags = ((Usage & 1) ? Graphics.TextureLoadFlags() : 0) |
			  ((Usage & 2) ? 0 : (Graphics.HasTextureArraysSupport() ? IGraphics::TEXLOAD_NO_2D_TEXTURE : 0));
	SGraphicsUploadRelease Release{};
	IGraphics::CTextureHandle Texture;
	if(Graphics.TryLoadTextureRawMoveOwned(Image, Flags, pName, Release, Texture))
	{
		if(!Texture.IsValid())
			return EQmMapPreviewUpload::DISCARDED;
	}
	else
	{
		// 无法接管时仍可走原有复制上传。复制也失败时保留源图。
		Texture = Graphics.LoadTextureRaw(Image, Flags, pName);
		if(!Texture.IsValid())
			return EQmMapPreviewUpload::RETRY;
		Image.Free();
	}
	Output = Texture;
	return EQmMapPreviewUpload::COMPLETE;
}

#endif
