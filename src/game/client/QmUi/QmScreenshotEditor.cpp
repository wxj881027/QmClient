#include "QmScreenshotEditor.h"

#include <base/time.h>

#include <engine/engine.h>

#include <game/client/QmUi/QmMotion.h>
#include <game/client/QmUi/QmToast.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/menus.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

#include <SDL3/SDL_dialog.h>

#include <algorithm>
#include <cmath>
#include <mutex>
#include <new>
#include <optional>

struct CQmScreenshotEditor::SLogoDialog
{
	std::mutex m_Mutex;
	bool m_Done = false;
	bool m_Failed = false;
	std::string m_Path;
};

namespace
{
	// 拖拽期间直接在 GPU 上按图层变换绘制印章，底图和印章纹理只上传一次。
	// 最终松手后的精确合成仍走 CPU 预览任务，交互画面与导出像素保持一致。
	void RenderWatermarkOverlayLayer(IGraphics *pGraphics, const CUIRect &ImageRect, int ImageWidth, int ImageHeight,
		const IGraphics::CTextureHandle &Texture, int StampWidth, int StampHeight, const SQmWatermarkLayer &Layer, float OpacityScale = 1.0f)
	{
		if(pGraphics == nullptr || !Texture.IsValid() || StampWidth <= 0 || StampHeight <= 0 || ImageWidth <= 0 || ImageHeight <= 0 || ImageRect.w <= 0.0f || ImageRect.h <= 0.0f)
			return;
		const float Opacity = std::clamp(Layer.m_Opacity, 0, 100) / 100.0f * std::clamp(OpacityScale, 0.0f, 1.0f);
		if(Opacity <= 0.0f)
			return;
		const auto G = QmWatermarkGeometry(ImageWidth, ImageHeight, StampWidth, StampHeight, Layer);
		if(G.m_Width <= 0.0f || G.m_Height <= 0.0f)
			return;
		const auto B = QmWatermarkBounds(ImageWidth, ImageHeight, StampWidth, StampHeight, Layer);
		const float Scale = ImageRect.w / (float)ImageWidth;

		pGraphics->TextureSet(Texture);
		pGraphics->WrapClamp();
		pGraphics->QuadsBegin();
		// Freeform 的槽位顺序是 (X0, X1, X3, X2)，纹理槽位同理；与文字网格一样
		// 交换后两个角和对应 UV，保证旋转后的四角仍是 TL/TR/BR/BL 的正确绕序。
		pGraphics->QuadsSetSubsetFree(0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f);
		pGraphics->SetColor(1.0f, 1.0f, 1.0f, Opacity);
		const auto DrawAt = [&](float CenterX, float CenterY) {
			const float ScreenX = ImageRect.x + CenterX * Scale;
			const float ScreenY = ImageRect.y + CenterY * Scale;
			const float HalfWidth = G.m_Width * Scale * 0.5f;
			const float HalfHeight = G.m_Height * Scale * 0.5f;
			const auto Point = [&](float X, float Y) {
				return vec2(ScreenX + X * G.m_Cos - Y * G.m_Sin, ScreenY + X * G.m_Sin + Y * G.m_Cos);
			};
			const IGraphics::CFreeformItem Quad(Point(-HalfWidth, -HalfHeight), Point(HalfWidth, -HalfHeight), Point(-HalfWidth, HalfHeight), Point(HalfWidth, HalfHeight));
			pGraphics->QuadsDrawFreeform(&Quad, 1);
		};
		if(Layer.m_Tile)
		{
			const float StepX = std::max(G.m_BoundsWidth * 1.5f, ImageWidth * 0.08f);
			const float StepY = std::max(G.m_BoundsHeight * 1.5f, ImageHeight * 0.08f);
			const float OffsetX = std::fmod(B.m_X + B.m_Width / 2, StepX);
			const float OffsetY = std::fmod(B.m_Y + B.m_Height / 2, StepY);
			for(float Y = OffsetY - StepY; Y < ImageHeight + StepY; Y += StepY)
				for(float X = OffsetX - StepX; X < ImageWidth + StepX; X += StepX)
					DrawAt(X, Y);
		}
		else
			DrawAt(B.m_X + B.m_Width / 2, B.m_Y + B.m_Height / 2);
		pGraphics->QuadsEnd();
		pGraphics->WrapNormal();
	}
}

void CQmScreenshotEditor::MarkOptionsDirty(bool bInvalidateOverlay)
{
	m_Dirty = true;
	++m_OptionsRevision;
	if(bInvalidateOverlay)
		m_bOverlayReady = false;
}

void CQmScreenshotEditor::ClearOverlayResources(IGraphics *pGraphics)
{
	const auto Release = [&](IGraphics::CTextureHandle &Texture) {
		if(!Texture.IsValid())
			return;
		if(pGraphics != nullptr)
			pGraphics->UnloadTexture(&Texture);
		else
			Texture.Invalidate();
	};
	Release(m_TextStampTexture);
	Release(m_LogoStampTexture);
	m_pTextStampSource.reset();
	m_pLogoStampSource.reset();
	m_TextStampWidth = m_TextStampHeight = 0;
	m_LogoStampWidth = m_LogoStampHeight = 0;
	m_bOverlayReady = false;
}

void CQmScreenshotEditor::RefreshOverlayResources(IGraphics *pGraphics, const CQmScreenshotWatermarkJob &Job, int ImageWidth)
{
	if(pGraphics == nullptr || m_pPreviewCache == nullptr)
	{
		m_bOverlayReady = false;
		return;
	}
	if(m_PreviewRevision != m_OptionsRevision)
		return; // 方案已变化，保留现有交互叠层，等最新任务完成后再刷新纹理。
	const auto Replace = [&](IGraphics::CTextureHandle &Texture, std::shared_ptr<const CImageInfo> &pSource, int &Width, int &Height, const std::shared_ptr<const CImageInfo> &pNew, const char *pName) {
		if(pSource == pNew && (pNew == nullptr || (Texture.IsValid() && Width == (int)pNew->m_Width && Height == (int)pNew->m_Height)))
			return true;
		if(Texture.IsValid())
			pGraphics->UnloadTexture(&Texture);
		Texture.Invalidate();
		pSource.reset();
		Width = Height = 0;
		if(!pNew || pNew->m_pData == nullptr)
			return pNew == nullptr;
		auto NewTexture = pGraphics->LoadTextureRaw(*pNew, 0, pName);
		if(!NewTexture.IsValid())
			return false;
		Texture = NewTexture;
		pSource = pNew;
		Width = (int)pNew->m_Width;
		Height = (int)pNew->m_Height;
		return true;
	};

	const std::shared_ptr<const CImageInfo> pTextStamp = Job.Text().empty() ? nullptr : m_pPreviewCache->TextStamp(Job.Text(), ImageWidth, m_Options.m_TextLayer.m_Size);
	const std::shared_ptr<const CImageInfo> pLogo = m_Options.m_LogoPath.empty() ? nullptr : m_pPreviewCache->CachedLogoImage(m_Options.m_LogoPath, std::min(4096, ImageWidth));
	bool Ok = Replace(m_TextStampTexture, m_pTextStampSource, m_TextStampWidth, m_TextStampHeight, pTextStamp, "watermark-text-stamp");
	Ok = Replace(m_LogoStampTexture, m_pLogoStampSource, m_LogoStampWidth, m_LogoStampHeight, pLogo, "watermark-logo") && Ok;
	if((!Job.Text().empty() && pTextStamp == nullptr) || (!m_Options.m_LogoPath.empty() && pLogo == nullptr))
		Ok = false;
	m_bOverlayReady = Ok && (m_Texture.IsValid() || m_TransitionTexture.IsValid());
}

void CQmScreenshotEditor::BeginImageTransition(IGraphics *pGraphics, IGraphics::CTextureHandle Texture)
{
	if(!Texture.IsValid())
		return;
	if(g_Config.m_QmUiMotionLevel <= 0 || m_Texture.IsNullTexture())
	{
		if(m_TransitionTexture.IsValid() && pGraphics != nullptr)
			pGraphics->UnloadTexture(&m_TransitionTexture);
		m_TransitionTexture.Invalidate();
		m_ImageFadeStart = 0;
		if(m_Texture.IsValid() && pGraphics != nullptr)
			pGraphics->UnloadTexture(&m_Texture);
		m_Texture = Texture;
		return;
	}
	if(m_TransitionTexture.IsValid() && pGraphics != nullptr)
		pGraphics->UnloadTexture(&m_TransitionTexture);
	m_TransitionTexture = Texture;
	m_ImageFadeStart = time_get();
}

void CQmScreenshotEditor::FinalizeImageTransition(IGraphics *pGraphics)
{
	if(!m_TransitionTexture.IsValid())
		return;
	if(m_Texture.IsValid() && pGraphics != nullptr)
		pGraphics->UnloadTexture(&m_Texture);
	m_Texture = m_TransitionTexture;
	m_TransitionTexture.Invalidate();
	m_ImageFadeStart = 0;
}

float CQmScreenshotEditor::ResolveImageFade(IGraphics *pGraphics, int64_t Now)
{
	if(!m_TransitionTexture.IsValid() || g_Config.m_QmUiMotionLevel <= 0)
	{
		if(m_TransitionTexture.IsValid())
			FinalizeImageTransition(pGraphics);
		return 1.0f;
	}
	const float Alpha = qm_motion::ResolveSmoothAppearFade(&m_ImageFadeStart, Now, time_freq(), g_Config.m_QmUiMotionLevel,
		ui_token::motion::ASSETS_CARD_APPEAR_FADE, ui_token::motion::ASSETS_CARD_APPEAR_FADE_REDUCED);
	if(Alpha >= 1.0f)
	{
		FinalizeImageTransition(pGraphics);
		return 1.0f;
	}
	return Alpha;
}

void CQmScreenshotEditor::ChooseLogo()
{
	if(m_pDialog)
		return;
	std::unique_ptr<std::shared_ptr<SLogoDialog>> pOwner;
	try
	{
		pOwner = std::make_unique<std::shared_ptr<SLogoDialog>>(std::make_shared<SLogoDialog>());
	}
	catch(const std::bad_alloc &)
	{
		qm_ui::Toast(EQmToastKind::FAILED, Localize("Unable to open the file picker"));
		return;
	}
	m_pDialog = *pOwner;
	// 回调可能在其他线程发生，也可能晚于编辑器关闭；不捕获菜单或图形对象。
	static const SDL_DialogFileFilter s_aFilters[] = {{"PNG/WEBP", "png;webp"}};
	SDL_ShowOpenFileDialog([](void *pData, const char *const *ppFiles, int) {
		std::unique_ptr<std::shared_ptr<SLogoDialog>> pLifetime(static_cast<std::shared_ptr<SLogoDialog> *>(pData));
		auto &Result = **pLifetime;
		const std::lock_guard<std::mutex> Lock(Result.m_Mutex);
		Result.m_Failed = ppFiles == nullptr;
		try
		{
			if(ppFiles && ppFiles[0])
				Result.m_Path = ppFiles[0];
		}
		catch(...)
		{
			Result.m_Failed = true;
		}
		Result.m_Done = true;
	},
		pOwner.release(), nullptr, s_aFilters, 1, nullptr, false);
}

void CQmScreenshotEditor::Open(CMenus *pMenus, const char *pPath, int StorageType)
{
	Close(pMenus);
	m_SourcePath = pPath;
	m_SourceType = StorageType;
	m_Options = CQmScreenshotManager::CurrentWatermarkOptions();
	m_Options.m_Editor = true;
	m_Options.m_TextLayer.m_NativeStampSize = true;
	m_Options.m_LogoLayer.m_Size = 15;
	m_Options.m_LogoLayer.m_X = 0;
	m_Options.m_TextLayer.m_X = m_Options.m_Position == CQmScreenshotManager::EWatermarkPosition::BOTTOM_RIGHT || m_Options.m_Position == CQmScreenshotManager::EWatermarkPosition::TOP_RIGHT ? 1000 : 0;
	m_Options.m_TextLayer.m_Y = m_Options.m_Position == CQmScreenshotManager::EWatermarkPosition::TOP_LEFT || m_Options.m_Position == CQmScreenshotManager::EWatermarkPosition::TOP_RIGHT ? 0 : 1000;
	m_TextInput.Set(m_Options.m_CustomText.c_str());
	m_ActiveLayer = 0;
	m_Open = true;
	m_Failed = false;
	m_LastRequest = 0;
	m_bDragging = false;
	m_bOverlayReady = false;
	m_RequestedPreviewEdge = 0;
	m_OptionsRevision = 0;
	m_PreviewRevision = 0;
	m_pPreviewCache = CQmScreenshotManager::CreateWatermarkPreviewCache();
	MarkOptionsDirty();
}

void CQmScreenshotEditor::Close(CMenus *pMenus)
{
	if(!m_Open && !m_Texture.IsValid() && !m_pPreview && !m_pExport)
		return;
	if(m_pPreview)
		m_pPreview->Cancel();
	if(m_pExport)
		m_pExport->Cancel();
	m_pPreview.reset();
	m_pExport.reset();
	m_pPreviewCache.reset();
	m_pDialog.reset();
	ClearOverlayResources(pMenus->Graphics());
	if(m_TransitionTexture.IsValid())
		pMenus->Graphics()->UnloadTexture(&m_TransitionTexture);
	if(m_Texture.IsValid())
		pMenus->Graphics()->UnloadTexture(&m_Texture);
	m_ImageFadeStart = 0;
	pMenus->Ui()->ReleaseActiveTextInput(&m_TextInput);
	if(pMenus->Ui()->ActiveItem() == &m_DragStart)
		pMenus->Ui()->SetActiveItem(nullptr);
	m_Width = m_Height = 0;
	m_aBounds = {};
	m_bDragging = false;
	m_bOverlayReady = false;
	m_RequestedPreviewEdge = 0;
	m_vCheckerLight.clear();
	m_vCheckerDark.clear();
	m_CheckerRect = {};
	m_Open = false;
}

void CQmScreenshotEditor::Pump(CMenus *pMenus, int PreviewMaxEdge)
{
	auto *pGraphics = pMenus->Graphics();
	if((m_Texture.IsValid() && !pGraphics->IsTextureHandleAllocated(m_Texture)) ||
		(m_TransitionTexture.IsValid() && !pGraphics->IsTextureHandleAllocated(m_TransitionTexture)))
	{
		m_Texture.Invalidate();
		m_TransitionTexture.Invalidate();
		m_ImageFadeStart = 0;
		m_TextStampTexture.Invalidate();
		m_LogoStampTexture.Invalidate();
		m_pTextStampSource.reset();
		m_pLogoStampSource.reset();
		m_TextStampWidth = m_TextStampHeight = 0;
		m_LogoStampWidth = m_LogoStampHeight = 0;
		m_bOverlayReady = false;
		m_Width = m_Height = 0;
		m_aBounds = {};
		m_Dirty |= !m_pPreview;
		m_Failed = false;
		if(pMenus->Ui()->ActiveItem() == &m_DragStart)
			pMenus->Ui()->SetActiveItem(nullptr);
	}
	if(m_pDialog)
	{
		bool Done;
		bool Failed = false;
		bool LogoChanged = false;
		{
			const std::lock_guard<std::mutex> Lock(m_pDialog->m_Mutex);
			Done = m_pDialog->m_Done;
			Failed = Done && m_pDialog->m_Failed;
			if(Done && !Failed && !m_pDialog->m_Path.empty())
			{
				m_Options.m_LogoPath.swap(m_pDialog->m_Path);
				LogoChanged = true;
			}
		}
		if(LogoChanged)
			MarkOptionsDirty();
		if(Done)
			m_pDialog.reset();
		if(Failed)
			qm_ui::Toast(EQmToastKind::FAILED, Localize("Unable to open the file picker"));
	}
	if(m_pExport && m_pExport->Finished())
	{
		const bool Saved = m_pExport->State() == IJob::STATE_DONE && m_pExport->Saved();
		if(!m_pExport->Canceled())
			qm_ui::Toast(Saved ? EQmToastKind::SUCCESS : EQmToastKind::FAILED,
				Saved ? Localize("The watermarked screenshot was saved next to the original") : Localize("Unable to save the watermarked screenshot"));
		m_pExport.reset();
	}
	if(m_pPreview && m_pPreview->Finished())
	{
		// 同时只保留一个预览任务。连续拖动时也发布已完成帧，再请求最新参数。
		if(!m_pPreview->Canceled())
		{
			const bool Succeeded = m_pPreview->Succeeded();
			CImageInfo PreviewImage = m_pPreview->TakePreview();
			if(!Succeeded)
			{
				m_Failed = true;
				m_bOverlayReady = false;
			}
			else
			{
				bool UploadFailed = false;
				if(PreviewImage.m_pData != nullptr)
				{
					const int Width = (int)PreviewImage.m_Width;
					const int Height = (int)PreviewImage.m_Height;
					// 编辑器首次/缩放时只上传一份底图，水印由 GPU 叠层绘制，避免同一帧上传底图+合成图两份 4K 纹理。
					auto Texture = pGraphics->LoadTextureRawMove(PreviewImage, 0, "watermark-base-preview");
					if(Texture.IsValid())
					{
						BeginImageTransition(pGraphics, Texture);
						m_Width = Width;
						m_Height = Height;
					}
					else
						UploadFailed = true;
				}
				m_aBounds = m_pPreview->Bounds();
				if(UploadFailed || (!m_Texture.IsValid() && !m_TransitionTexture.IsValid()))
				{
					m_Failed = true;
					m_bOverlayReady = false;
				}
				else
				{
					m_Failed = false;
					RefreshOverlayResources(pGraphics, *m_pPreview, m_Width);
				}
			}
		}
		m_pPreview.reset();
	}
	const bool TargetChanged = PreviewMaxEdge != m_RequestedPreviewEdge;
	if((m_Dirty || TargetChanged) && !m_pPreview && !m_bDragging && time_get() - m_LastRequest >= time_freq() / 20)
	{
		m_Options.m_CustomText = m_aText;
		const bool NeedBaseImage = (!m_Texture.IsValid() && !m_TransitionTexture.IsValid()) || TargetChanged;
		m_RequestedPreviewEdge = PreviewMaxEdge;
		m_PreviewRevision = m_OptionsRevision;
		m_pPreview = pMenus->m_ScreenshotManager.CreateWatermarkJob(pMenus->Storage(), m_SourcePath.c_str(), m_SourceType, "screenshots/.watermark-preview.png", m_Options, PreviewMaxEdge, m_pPreviewCache, true, NeedBaseImage);
		m_Dirty = false;
		m_LastRequest = time_get();
		m_Failed = !m_pPreview;
		if(m_pPreview)
			pMenus->Engine()->AddJob(m_pPreview);
		else
			m_bOverlayReady = false;
	}
}

void CQmScreenshotEditor::RenderImage(CMenus *pMenus, CUIRect Rect)
{
	const CUIRect CanvasRect = Rect;
	Rect.Draw(pMenus->MenuPanelColor(), IGraphics::CORNER_ALL, ui_token::radius::BASE);
	auto *pGraphics = pMenus->Graphics();
	auto *pUi = pMenus->Ui();
	Rect.Margin(14, &Rect);
	if((!m_Texture.IsValid() && !m_TransitionTexture.IsValid()) || m_Width <= 0 || m_Height <= 0)
	{
		if(m_Failed)
		{
			pUi->DoLabel(&Rect, Localize("Could not preview this image"), ui_token::font::BODY, TEXTALIGN_MC);
		}
		else
		{
			pUi->DoLabel(&Rect, Localize("Loading…"), ui_token::font::BODY, TEXTALIGN_MC);
		}
		DrawCanvasButtons(pMenus, CanvasRect);
		return;
	}
	// 新底图就绪后 0.25s 淡入（低动效 0.15s，关闭动效直接就位）；
	// 缩放/切换底图时上一张留作底，新图覆盖淡入，结束时再卸载旧纹理。
	const float TransitionAlpha = ResolveImageFade(pGraphics, time_get());
	const bool HasStableBase = m_Texture.IsValid();
	const float ContentAlpha = HasStableBase ? 1.0f : (m_TransitionTexture.IsValid() ? TransitionAlpha : 1.0f);
	const float Scale = std::min(Rect.w / m_Width, Rect.h / m_Height);
	CUIRect ImageRect{Rect.x + (Rect.w - m_Width * Scale) / 2, Rect.y + (Rect.h - m_Height * Scale) / 2, m_Width * Scale, m_Height * Scale};
	// 对齐到物理像素网格，避免 1:1 纹理落在半像素位置被线性过滤整张抹糊。
	const float PhysicalPerUi = static_cast<float>(pGraphics->ScreenWidth()) / std::max(1.0f, pUi->Screen()->w);
	if(PhysicalPerUi > 0.0f)
	{
		const auto Snap = [&](float V) { return std::round(V * PhysicalPerUi) / PhysicalPerUi; };
		const float Left = Snap(ImageRect.x), Top = Snap(ImageRect.y);
		const float Right = Snap(ImageRect.x + ImageRect.w), Bottom = Snap(ImageRect.y + ImageRect.h);
		ImageRect = {Left, Top, std::max(0.0f, Right - Left), std::max(0.0f, Bottom - Top)};
	}
	// 始终用常驻底图纹理 + GPU 印章纹理渲染：编辑参数变化不再整图 CPU 合成，
	// 松手后也无需重传大纹理。
	const bool UseGpuPreview = m_bOverlayReady && (m_Texture.IsValid() || m_TransitionTexture.IsValid()) && m_Width > 0 && m_Height > 0;
	// 棋盘只在图片布局变化时重建，并按明暗两批提交；逐格 SetColor/QuadsDrawTL
	// 在大画布上会产生数千次状态与提交调用，拖拽时直接拖慢渲染线程。
	if(ImageRect.x != m_CheckerRect.x || ImageRect.y != m_CheckerRect.y || ImageRect.w != m_CheckerRect.w || ImageRect.h != m_CheckerRect.h)
	{
		m_CheckerRect = ImageRect;
		m_vCheckerLight.clear();
		m_vCheckerDark.clear();
		const int Columns = ImageRect.w > 0 ? (int)std::ceil(ImageRect.w / 12.0f) : 0;
		const int Rows = ImageRect.h > 0 ? (int)std::ceil(ImageRect.h / 12.0f) : 0;
		const size_t CellCount = (size_t)Columns * (size_t)Rows;
		m_vCheckerLight.reserve((CellCount + 1) / 2);
		m_vCheckerDark.reserve(CellCount / 2);
		for(int Row = 0; Row < Rows; ++Row)
			for(int Column = 0; Column < Columns; ++Column)
			{
				const float X = ImageRect.x + Column * 12.0f;
				const float Y = ImageRect.y + Row * 12.0f;
				IGraphics::CQuadItem Cell(X, Y, std::min(12.0f, ImageRect.x + ImageRect.w - X), std::min(12.0f, ImageRect.y + ImageRect.h - Y));
				if(((Column + Row) & 1) != 0)
					m_vCheckerDark.push_back(Cell);
				else
					m_vCheckerLight.push_back(Cell);
			}
	}
	pGraphics->TextureClear();
	pGraphics->QuadsBegin();
	if(!m_vCheckerLight.empty())
	{
		pGraphics->SetColor(0.26f, 0.26f, 0.26f, 1);
		pGraphics->QuadsDrawTL(m_vCheckerLight.data(), (int)m_vCheckerLight.size());
	}
	if(!m_vCheckerDark.empty())
	{
		pGraphics->SetColor(0.20f, 0.20f, 0.20f, 1);
		pGraphics->QuadsDrawTL(m_vCheckerDark.data(), (int)m_vCheckerDark.size());
	}
	pGraphics->QuadsEnd();
	const auto DrawImageTexture = [&](const IGraphics::CTextureHandle &Texture, float Alpha) {
		if(!Texture.IsValid() || Alpha <= 0.001f)
			return;
		pGraphics->TextureSet(Texture);
		pGraphics->WrapClamp();
		pGraphics->QuadsBegin();
		pGraphics->SetColor(1, 1, 1, std::clamp(Alpha, 0.0f, 1.0f));
		IGraphics::CQuadItem Quad(ImageRect.x, ImageRect.y, ImageRect.w, ImageRect.h);
		pGraphics->QuadsDrawTL(&Quad, 1);
		pGraphics->QuadsEnd();
		pGraphics->WrapNormal();
	};
	if(m_Texture.IsValid())
		DrawImageTexture(m_Texture, 1.0f);
	if(m_TransitionTexture.IsValid())
		DrawImageTexture(m_TransitionTexture, TransitionAlpha);
	if(UseGpuPreview)
	{
		pUi->ClipEnable(&ImageRect);
		if(m_TextStampTexture.IsValid() && m_TextStampWidth > 0 && m_TextStampHeight > 0)
			RenderWatermarkOverlayLayer(pGraphics, ImageRect, m_Width, m_Height, m_TextStampTexture, m_TextStampWidth, m_TextStampHeight, m_Options.m_TextLayer, ContentAlpha);
		if(m_LogoStampTexture.IsValid() && m_LogoStampWidth > 0 && m_LogoStampHeight > 0)
			RenderWatermarkOverlayLayer(pGraphics, ImageRect, m_Width, m_Height, m_LogoStampTexture, m_LogoStampWidth, m_LogoStampHeight, m_Options.m_LogoLayer, ContentAlpha);
		pUi->ClipDisable();
	}

	auto &Layer = m_ActiveLayer == 0 ? m_Options.m_TextLayer : m_Options.m_LogoLayer;
	SQmWatermarkBounds Bounds = m_aBounds[m_ActiveLayer];
	if(UseGpuPreview)
	{
		const int StampWidth = m_ActiveLayer == 0 ? m_TextStampWidth : m_LogoStampWidth;
		const int StampHeight = m_ActiveLayer == 0 ? m_TextStampHeight : m_LogoStampHeight;
		if(StampWidth > 0 && StampHeight > 0)
			Bounds = QmWatermarkBounds(m_Width, m_Height, StampWidth, StampHeight, Layer);
	}
	CUIRect Box{ImageRect.x + Bounds.m_X * Scale, ImageRect.y + Bounds.m_Y * Scale, Bounds.m_Width * Scale, Bounds.m_Height * Scale};
	if(Box.w > 0 && Box.h > 0)
	{
		const ColorRGBA Outline(0.4f, 0.8f, 1, 0.9f * ContentAlpha);
		CUIRect Top{Box.x, Box.y, Box.w, 1}, Bottom{Box.x, Box.y + Box.h - 1, Box.w, 1}, Left{Box.x, Box.y, 1, Box.h}, Right{Box.x + Box.w - 1, Box.y, 1, Box.h};
		Top.Draw(Outline, 0, 0);
		Bottom.Draw(Outline, 0, 0);
		Left.Draw(Outline, 0, 0);
		Right.Draw(Outline, 0, 0);
		if(!pUi->ActiveItem() && pUi->MouseHovered(Layer.m_Tile ? &ImageRect : &Box) && pUi->MouseButtonClicked(0))
		{
			m_DragStart = vec2(pUi->MouseX(), pUi->MouseY());
			m_DragPosition = vec2(Layer.m_X, Layer.m_Y);
			m_DragSpace = vec2(std::max(1.0f, ImageRect.w - Box.w), std::max(1.0f, ImageRect.h - Box.h));
			pUi->SetActiveItem(&m_DragStart);
			m_bDragging = true;
		}
	}
	if(pUi->CheckActiveItem(&m_DragStart))
	{
		if(!pUi->MouseButton(0))
		{
			pUi->SetActiveItem(nullptr);
			m_bDragging = false;
		}
		else
		{
			m_bDragging = true;
			const int X = std::clamp((int)(m_DragPosition.x + (pUi->MouseX() - m_DragStart.x) / m_DragSpace.x * 1000), 0, 1000);
			const int Y = std::clamp((int)(m_DragPosition.y + (pUi->MouseY() - m_DragStart.y) / m_DragSpace.y * 1000), 0, 1000);
			m_Dirty |= X != Layer.m_X || Y != Layer.m_Y;
			Layer.m_X = X;
			Layer.m_Y = Y;
		}
	}
	else
		m_bDragging = false;
	DrawCanvasButtons(pMenus, CanvasRect);
}

bool CQmScreenshotEditor::DrawCanvasButtons(CMenus *pMenus, const CUIRect &CanvasRect)
{
	auto *pUi = pMenus->Ui();
	const float Size = std::min(ui_token::settings::ROW_HEIGHT, std::min(CanvasRect.w, CanvasRect.h));
	const float Top = CanvasRect.y + ui_token::spacing::XS;
	const CUIRect BackButton{CanvasRect.x + ui_token::spacing::XS, Top, Size, Size};
	if(pUi->DoButton_QmIcon(&m_aButtons[0], EQmIcon::ARROW_LEFT, FontIcons::FONT_ICON_CHEVRON_LEFT, 0, &BackButton, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, true, std::nullopt, true) || pUi->ConsumeHotkey(CUi::HOTKEY_ESCAPE))
	{
		Close(pMenus);
		pMenus->DemolistPopulate();
		pMenus->DemolistOnUpdate(false);
		return true;
	}
	pMenus->GameClient()->m_Tooltips.DoToolTip(&m_aButtons[0], &BackButton, Localize("Back"));

	const CUIRect ResetButton{CanvasRect.x + CanvasRect.w - ui_token::spacing::XS - Size, Top, Size, Size};
	if(pUi->DoButton_QmIcon(&m_aButtons[18], EQmIcon::ARROW_ROTATE_LEFT, FontIcons::FONT_ICON_ARROW_ROTATE_LEFT, 0, &ResetButton, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, true) != 0)
	{
		auto &Layer = m_ActiveLayer == 0 ? m_Options.m_TextLayer : m_Options.m_LogoLayer;
		Layer = {};
		Layer.m_Size = m_ActiveLayer == 0 ? 35 : 15;
		MarkOptionsDirty(m_ActiveLayer == 0);
	}
	pMenus->GameClient()->m_Tooltips.DoToolTip(&m_aButtons[18], &ResetButton, Localize("Reset layer"));
	return false;
}

void CQmScreenshotEditor::Render(CMenus *pMenus, CUIRect Rect)
{
	using namespace ui_token;
	auto *pGraphics = pMenus->Graphics();
	auto *pUi = pMenus->Ui();
	constexpr float FontSize = font::BODY;
	constexpr float SmallSize = font::SMALL;
	constexpr float RowHeight = settings::ROW_HEIGHT;
	constexpr float RowGap = settings::ROW_GAP;

	// 顶栏与底部提示都收进右侧编辑面板，画布和属性栏占满完整高度。
	// 不再为外部标题/状态各占一整行，避免两块面板同时被上下压缩。
	CUIRect Canvas, Panel;
	Rect.VSplitRight(std::min(240.0f, Rect.w * 0.42f), &Canvas, &Panel);
	Canvas.VSplitRight(spacing::SM, &Canvas, nullptr);
	// 预览纹理按画布物理像素 1:1 生成；若仍按屏幕长边估算，4K 下会被 GPU
	// 二次缩到画布尺寸，文字边缘反而发虚。
	CUIRect ImageArea = Canvas;
	ImageArea.Margin(14, &ImageArea);
	const float PhysicalPerUi = static_cast<float>(pGraphics->ScreenWidth()) / std::max(1.0f, pUi->Screen()->w);
	const int CanvasWidthPx = std::max(1, (int)std::lround(ImageArea.w * PhysicalPerUi));
	const int CanvasHeightPx = std::max(1, (int)std::lround(ImageArea.h * PhysicalPerUi));
	int SourceWidth = 0, SourceHeight = 0;
	if(m_pPreviewCache)
	{
		if(const auto pBase = m_pPreviewCache->CachedPreviewBase())
		{
			SourceWidth = (int)pBase->m_Width;
			SourceHeight = (int)pBase->m_Height;
		}
	}
	const int PreviewMaxEdge = QmScreenshotPreviewEdge(CanvasWidthPx, CanvasHeightPx, SourceWidth, SourceHeight);
	Pump(pMenus, PreviewMaxEdge);

	Panel.Draw(pMenus->MenuPanelColor(), IGraphics::CORNER_ALL, radius::BASE);
	Panel.Margin(panel::PADDING, &Panel);

	CUIRect PanelHeader, PanelFooter, PanelBody = Panel;
	PanelBody.HSplitTop(RowHeight, &PanelHeader, &PanelBody);
	PanelBody.HSplitTop(spacing::XS, nullptr, &PanelBody);
	const float PanelFooterHeight = std::max(ui_token::settings::MIN_ROW_HEIGHT, SmallSize + 4.0f);
	PanelBody.HSplitBottom(PanelFooterHeight, &PanelBody, &PanelFooter);
	PanelBody.HSplitBottom(spacing::XS, &PanelBody, nullptr);

	// 返回按钮移到左侧画布面板；右侧标题栏保留标题与保存图标，标题在栏内居中。
	const char *pSaveLabel = m_pExport ? Localize("Cancel") : Localize("Save PNG copy");
	CUIRect SaveButton = PanelHeader;
	SaveButton.w = SaveButton.h;
	SaveButton.x = PanelHeader.x + PanelHeader.w - SaveButton.w;
	CUIRect TitleArea = PanelHeader;
	const float TitleInset = SaveButton.w + spacing::XS;
	TitleArea.x += TitleInset;
	TitleArea.w = std::max(0.0f, TitleArea.w - 2.0f * TitleInset);
	SLabelProperties TitleProps;
	TitleProps.m_MaxWidth = TitleArea.w;
	TitleProps.m_EllipsisAtEnd = true;
	TitleProps.m_EnableWidthCheck = false;
	pUi->DoLabel(&TitleArea, Localize("Watermark editor"), FontSize, TEXTALIGN_MC, TitleProps);

	const bool CanSave = !m_Dirty && !m_pPreview && !m_Failed && m_Texture.IsValid();
	const bool SaveEnabled = m_pExport || CanSave;
	const bool SaveClicked = pUi->DoButton_QmIcon(&m_aButtons[1],
					 m_pExport ? EQmIcon::CLOSE : EQmIcon::DOWNLOAD_SIMPLE,
					 m_pExport ? FontIcons::FONT_ICON_XMARK : FontIcons::FONT_ICON_DOWNLOAD_SIMPLE,
					 0, &SaveButton, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, SaveEnabled) != 0;
	pMenus->GameClient()->m_Tooltips.DoToolTip(&m_aButtons[1], &SaveButton, pSaveLabel);
	if(SaveClicked)
	{
		if(m_pExport)
			m_pExport->Cancel();
		else if(CanSave)
		{
			// 每次另存新名字；不替换原图或上一次导出。
			const auto Dot = m_SourcePath.find_last_of('.');
			m_TargetPath = m_SourcePath.substr(0, Dot) + "_watermarked_" + std::to_string(pid()) + "_" + std::to_string(time_get()) + ".png";
			m_Options.m_CustomText = m_aText;
			m_pExport = pMenus->m_ScreenshotManager.CreateWatermarkJob(pMenus->Storage(), m_SourcePath.c_str(), m_SourceType, m_TargetPath.c_str(), m_Options, 0, m_pPreviewCache);
			if(m_pExport)
				pMenus->Engine()->AddJob(m_pExport);
			else
				qm_ui::Toast(EQmToastKind::FAILED, Localize("Unable to save the watermarked screenshot"));
		}
	}
	const char *pStatus = Localize("Drag the selected watermark to move it. The original image is preserved.");
	if(m_Failed)
		pStatus = Localize("Preview failed. Check the image and Logo, then retry.");
	else if(m_Dirty || m_pPreview)
		pStatus = Localize("Updating preview…");
	else if(m_pExport)
		pStatus = Localize("Saving…");
	SLabelProperties StatusProps;
	StatusProps.m_MaxWidth = PanelFooter.w;
	StatusProps.m_EllipsisAtEnd = true;
	StatusProps.m_EnableWidthCheck = false;
	pUi->DoLabel(&PanelFooter, pStatus, SmallSize, TEXTALIGN_ML, StatusProps);

	CScrollRegionParams ScrollParams = QmScrollRegionParamsForSize(EQmScrollSize::MEDIUM, 1.0f);
	m_Scroll.Begin(&PanelBody, &ScrollParams);
	const float ContentX = PanelBody.x;
	const float ContentWidth = PanelBody.w;
	float CursorY = PanelBody.y;
	const auto NextRow = [&](float Height = ui_token::settings::ROW_HEIGHT) {
		const CUIRect Next{ContentX, CursorY, ContentWidth, Height};
		CursorY += Height + RowGap;
		return Next;
	};
	const IUiContext InputCtx = pMenus->SettingsUiContext("screenshot_editor_input");
	const IUiContext ToggleCtx = pMenus->SettingsUiContext("screenshot_editor_toggle");
	const IUiContext ControlCtx = ui_widget::ControlContext(pUi);

	CUIRect Tabs = NextRow(settings::TAB_HEIGHT);
	const char *apTabs[2] = {Localize("Text"), "Logo"};
	const int NewLayer = pMenus->DoSegmentedChoice(&m_aButtons[2], apTabs, 2, m_ActiveLayer, Tabs, radius::BASE, nullptr, FontSize);
	if(NewLayer != m_ActiveLayer)
		m_ActiveLayer = NewLayer;

	const auto ToggleRow = [&](const void *pId, const CUIRect &Row, const char *pLabel, bool *pValue, bool InvalidateOverlay = true) {
		const auto Layout = ui_widget::ResolveBooleanControlLayout(Row, true, FontSize);
		SLabelProperties LabelProps;
		LabelProps.m_MaxWidth = std::max(0.0f, Layout.m_LabelRect.w - spacing::XS);
		LabelProps.m_EllipsisAtEnd = true;
		pUi->DoLabel(&Layout.m_LabelRect, pLabel, FontSize, TEXTALIGN_ML, LabelProps);
		bool Value = *pValue;
		const bool Changed = ui_widget::ToggleInput(ToggleCtx, pId, &Value, Layout.m_ControlRect, Row).m_Changed;
		ui_widget::DrawToggle(ToggleCtx, pId, Value, Layout.m_ControlRect, true, true, &Row);
		if(Changed)
		{
			*pValue = Value;
			MarkOptionsDirty(InvalidateOverlay);
		}
	};

	if(m_ActiveLayer == 0)
	{
		CUIRect Row = NextRow();
		ui_widget::SInputFieldOptions EditOptions;
		EditOptions.m_FontSize = FontSize;
		if(ui_widget::InputField(InputCtx, &m_TextInput, Row, EditOptions).m_Changed)
			MarkOptionsDirty();
		Row = NextRow();
		ToggleRow(&m_aButtons[4], Row, Localize("Timestamp"), &m_Options.m_ShowTimestamp);
		Row = NextRow();
		ToggleRow(&m_aButtons[5], Row, Localize("Map name"), &m_Options.m_ShowMapName);
	}
	else
	{
		CUIRect Row = NextRow();
		if(ui_widget::SecondaryButton(ControlCtx, &m_aButtons[6], Localize("Choose Logo (PNG / WebP)"), Row))
			ChooseLogo();
		Row = NextRow();
		if(ui_widget::SecondaryButton(ControlCtx, &m_aButtons[7], Localize("Remove Logo"), Row))
		{
			m_Options.m_LogoPath.clear();
			MarkOptionsDirty();
		}
		Row = NextRow();
		SLabelProperties Props;
		Props.m_MaxWidth = Row.w;
		Props.m_EllipsisAtEnd = true;
		Props.m_EnableWidthCheck = false;
		pUi->DoLabel(&Row, m_Options.m_LogoPath.empty() ? Localize("No Logo selected") : m_Options.m_LogoPath.c_str(), SmallSize, TEXTALIGN_ML, Props);
	}
	auto &Layer = m_ActiveLayer == 0 ? m_Options.m_TextLayer : m_Options.m_LogoLayer;
	const auto SliderRow = [&](void *pId, const char *pLabel, int *pValue, int Min, int Max, const char *pSuffix, bool InvalidateOverlay = false) {
		CUIRect Row = NextRow();
		CUIRect LabelRect, Track;
		Row.VSplitMid(&LabelRect, &Track, std::min(spacing::SM, Row.w * 0.05f));
		char aBuf[96];
		str_format(aBuf, sizeof(aBuf), "%s: %d%s", pLabel, *pValue, pSuffix != nullptr ? pSuffix : "");
		SLabelProperties Props;
		Props.m_MaxWidth = LabelRect.w;
		Props.m_EllipsisAtEnd = true;
		Props.m_EnableWidthCheck = false;
		pUi->DoLabel(&LabelRect, aBuf, FontSize, TEXTALIGN_ML, Props);
		const float Relative = std::clamp(static_cast<float>(*pValue - Min) / static_cast<float>(Max - Min), 0.0f, 1.0f);
		const float NewRelative = pUi->DoScrollbarH(pId, &Track, Relative);
		const int NewValue = std::clamp((int)std::lround(Min + NewRelative * static_cast<float>(Max - Min)), Min, Max);
		if(NewValue != *pValue)
		{
			*pValue = NewValue;
			MarkOptionsDirty(InvalidateOverlay);
		}
	};
	SliderRow(&Layer.m_Size, Localize("Size"), &Layer.m_Size, 3, 70, "%", m_ActiveLayer == 0);
	SliderRow(&Layer.m_Padding, Localize("Padding"), &Layer.m_Padding, 0, 100, "%");
	SliderRow(&Layer.m_Opacity, Localize("Opacity"), &Layer.m_Opacity, 0, 100, "%");
	SliderRow(&Layer.m_Angle, Localize("Rotation"), &Layer.m_Angle, -180, 180, nullptr);
	{
		CUIRect Row = NextRow();
		ToggleRow(&m_aButtons[8], Row, Localize("Tile watermark"), &Layer.m_Tile, false);
	}
	{
		CUIRect Row = NextRow();
		pUi->DoLabel(&Row, Localize("Alignment"), FontSize, TEXTALIGN_ML);
	}
	for(int Y = 0; Y < 3; ++Y)
	{
		const CUIRect Row = NextRow();
		const float CellGap = spacing::XS;
		const float CellWidth = std::max(0.0f, (Row.w - 2.0f * CellGap) / 3.0f);
		for(int X = 0; X < 3; ++X)
		{
			const CUIRect Button{Row.x + X * (CellWidth + CellGap), Row.y, CellWidth, Row.h};
			if(ui_widget::SecondaryButton(ControlCtx, &m_aButtons[9 + Y * 3 + X], "•", Button, false, EUiButtonGeometry::CONTROL,
				   Layer.m_X == X * 500 && Layer.m_Y == Y * 500))
			{
				Layer.m_X = X * 500;
				Layer.m_Y = Y * 500;
				MarkOptionsDirty(false);
			}
		}
	}
	if(m_Failed)
	{
		const CUIRect Row = NextRow();
		// 重试是图标类动作：方形按钮居中在行内，悬停给气泡。
		const float RetrySize = std::min(Row.h, Row.w);
		const CUIRect Retry{Row.x + (Row.w - RetrySize) * 0.5f, Row.y, RetrySize, RetrySize};
		if(pUi->DoButton_QmIcon(&m_aButtons[19], EQmIcon::ARROW_ROTATE_RIGHT, FontIcons::FONT_ICON_ARROW_ROTATE_RIGHT, 0, &Retry, BUTTONFLAG_LEFT) != 0)
			MarkOptionsDirty();
		pMenus->GameClient()->m_Tooltips.DoToolTip(&m_aButtons[19], &Retry, Localize("Retry"));
	}
	const CUIRect ContentRect{PanelBody.x, PanelBody.y, PanelBody.w, std::max(0.0f, CursorY - PanelBody.y - RowGap)};
	m_Scroll.AddRect(ContentRect);
	m_Scroll.End();
	RenderImage(pMenus, Canvas);
}
