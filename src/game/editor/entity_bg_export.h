#ifndef GAME_EDITOR_ENTITY_BG_EXPORT_H
#define GAME_EDITOR_ENTITY_BG_EXPORT_H

#include <game/client/components/qmclient/entity_bg_map_preview.h>

#include <memory>
#include <string>
#include <utility>

// 编辑器导出按接近游戏内原生视野（约 1430x804 世界单位）的 720p 输出，
// 避免 480x270 缩略图被拉伸成背景图。
inline constexpr int QM_ENTITY_BG_EXPORT_WIDTH = 1280;
inline constexpr int QM_ENTITY_BG_EXPORT_HEIGHT = 720;

// 编辑器导出实体层背景图：复用设置页的离屏渲染核心，
// 结果直接写到文件浏览器给出的保存路径（TYPE_SAVE）。
class CQmEditorEntityBgExportJob
{
public:
	CQmEditorEntityBgExportJob(std::string SourcePath, std::string OutputPath,
		IStorage *pStorage, IEngine *pEngine, IGraphics *pGraphics, CGameClient *pGameClient, CUi *pUi, ERenderType RenderType) :
		m_OutputPath(std::move(OutputPath)),
		m_pStorage(pStorage)
	{
		const std::string MapName = SourcePath;
		m_pRender = std::make_unique<CQmEntityBgMapRenderJob>(std::move(SourcePath), MapName, pStorage, pEngine, pGraphics, pGameClient, pUi,
			QM_ENTITY_BG_EXPORT_WIDTH, QM_ENTITY_BG_EXPORT_HEIGHT, RenderType);
	}

	bool Advance()
	{
		if(m_pRender == nullptr)
			return true;
		if(!m_pRender->Advance())
			return false;
		if(m_pRender->RenderFailed())
			m_Failed = true;
		else
		{
			try
			{
				m_Failed = !QmExportEntityBgPreviewImage(m_pStorage, m_OutputPath.c_str(), m_pRender->Image());
			}
			catch(...)
			{
				m_Failed = true;
			}
		}
		m_pRender.reset();
		return true;
	}

	bool Failed() const { return m_Failed; }
	const char *OutputPath() const { return m_OutputPath.c_str(); }

private:
	std::string m_OutputPath;
	IStorage *m_pStorage = nullptr;
	std::unique_ptr<CQmEntityBgMapRenderJob> m_pRender;
	bool m_Failed = false;
};

#endif // GAME_EDITOR_ENTITY_BG_EXPORT_H
