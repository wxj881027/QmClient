#ifndef GAME_CLIENT_QMUI_QMSCREENSHOTEDITOR_H
#define GAME_CLIENT_QMUI_QMSCREENSHOTEDITOR_H

#include <game/client/components/qmclient/screenshot_manager.h>
#include <game/client/lineinput.h>
#include <game/client/ui.h>
#include <game/client/ui_scrollregion.h>

class CMenus;

// 编辑会话归菜单所有；工作线程与系统文件选择器只发布独立结果。
class CQmScreenshotEditor
{
	struct SLogoDialog;
	bool m_Open = false;
	bool m_Dirty = false;
	bool m_Failed = false;
	bool m_bDragging = false;
	bool m_bOverlayReady = false;
	int m_ActiveLayer = 0;
	int m_SourceType = 0;
	std::string m_SourcePath;
	std::string m_TargetPath;
	CQmScreenshotManager::SWatermarkOptions m_Options;
	char m_aText[512]{};
	CLineInput m_TextInput{m_aText, sizeof(m_aText)};
	CButtonContainer m_aButtons[20];
	CScrollRegion m_Scroll;
	IGraphics::CTextureHandle m_Texture;
	IGraphics::CTextureHandle m_TransitionTexture;
	IGraphics::CTextureHandle m_TextStampTexture;
	IGraphics::CTextureHandle m_LogoStampTexture;
	std::shared_ptr<const CImageInfo> m_pTextStampSource;
	std::shared_ptr<const CImageInfo> m_pLogoStampSource;
	int m_TextStampWidth = 0, m_TextStampHeight = 0;
	int m_LogoStampWidth = 0, m_LogoStampHeight = 0;
	int64_t m_ImageFadeStart = 0;
	uint64_t m_OptionsRevision = 0;
	uint64_t m_PreviewRevision = 0;
	int m_Width = 0, m_Height = 0;
	int m_RequestedPreviewEdge = 0;
	std::array<SQmWatermarkBounds, 2> m_aBounds{};
	std::shared_ptr<CQmScreenshotWatermarkJob> m_pPreview;
	std::shared_ptr<CQmScreenshotWatermarkJob> m_pExport;
	std::shared_ptr<CQmScreenshotWatermarkCache> m_pPreviewCache;
	std::shared_ptr<SLogoDialog> m_pDialog;
	std::vector<IGraphics::CQuadItem> m_vCheckerLight;
	std::vector<IGraphics::CQuadItem> m_vCheckerDark;
	CUIRect m_CheckerRect{};
	int64_t m_LastRequest = 0;
	vec2 m_DragStart{}, m_DragPosition{}, m_DragSpace{};
	void ChooseLogo();
	void MarkOptionsDirty(bool bInvalidateOverlay = true);
	void ClearOverlayResources(IGraphics *pGraphics);
	void RefreshOverlayResources(IGraphics *pGraphics, const CQmScreenshotWatermarkJob &Job, int ImageWidth);
	void BeginImageTransition(IGraphics *pGraphics, IGraphics::CTextureHandle Texture);
	void FinalizeImageTransition(IGraphics *pGraphics);
	float ResolveImageFade(IGraphics *pGraphics, int64_t Now);
	void Pump(CMenus *pMenus, int PreviewMaxEdge);
	void RenderImage(CMenus *pMenus, CUIRect Rect);
	bool DrawCanvasButtons(CMenus *pMenus, const CUIRect &CanvasRect);

public:
	bool IsOpen() const { return m_Open; }
	void Open(CMenus *pMenus, const char *pPath, int StorageType);
	void Close(CMenus *pMenus);
	void Render(CMenus *pMenus, CUIRect Rect);
};

#endif
