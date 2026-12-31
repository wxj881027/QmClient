#ifndef GAME_CLIENT_QMUI_QMAUTHORNAME_H
#define GAME_CLIENT_QMUI_QMAUTHORNAME_H

#include <engine/gfx/material_filter.h>

namespace QmSponsorAuthors
{
	struct SAuthor;
}

class CUi;
class CUIRect;

// 只持有夏日名字使用的小尺寸工作纹理，图形接口仍存活时由菜单释放。
class CQmAuthorName
{
	material::CBlurFilter m_Blur;
	uint32_t m_GraphicsVersion = 0;
	bool m_Redacted = false;
	uint64_t m_LastRenderFrame = 0;

public:
	CQmAuthorName() = default;
	CQmAuthorName(const CQmAuthorName &) = delete;
	CQmAuthorName &operator=(const CQmAuthorName &) = delete;
	void Reset(IGraphics *pGraphics);
	void Render(CUi *pUi, IGraphics *pGraphics, const QmSponsorAuthors::SAuthor &Author, const CUIRect &Label, float FontSize, bool PointerActive);
};

#endif
