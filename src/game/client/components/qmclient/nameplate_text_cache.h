#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_NAMEPLATE_TEXT_CACHE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_NAMEPLATE_TEXT_CACHE_H

#include <engine/textrender.h>

// 头衔动画与姓名渐变同步消费逐字颜色和位移。每次仍创建全新的游标，
// 只借用两个空数组的容量；嵌套创建不会取得外层正在填写的数据。
class CQmNameplateStyledCursor
{
	inline static thread_local decltype(CTextCursor::m_vColorSplits) s_vColorSplits;
	inline static thread_local decltype(CTextCursor::m_vCharOffsets) s_vCharOffsets;
	CTextCursor m_Cursor;

public:
	CQmNameplateStyledCursor()
	{
		m_Cursor.m_vColorSplits.swap(s_vColorSplits);
		m_Cursor.m_vCharOffsets.swap(s_vCharOffsets);
	}
	CQmNameplateStyledCursor(const CQmNameplateStyledCursor &) = delete;
	CQmNameplateStyledCursor &operator=(const CQmNameplateStyledCursor &) = delete;
	~CQmNameplateStyledCursor()
	{
		m_Cursor.m_vColorSplits.clear();
		m_Cursor.m_vCharOffsets.clear();
		if(m_Cursor.m_vColorSplits.capacity() > s_vColorSplits.capacity())
			m_Cursor.m_vColorSplits.swap(s_vColorSplits);
		if(m_Cursor.m_vCharOffsets.capacity() > s_vCharOffsets.capacity())
			m_Cursor.m_vCharOffsets.swap(s_vCharOffsets);
	}
	CTextCursor &Get() { return m_Cursor; }
};

// 空文字也可能是有效布局结果，不能用容器不存在判断是否需要每帧重试。
class CQmNameplateTextCache
{
	bool m_Updated = false;
	uint64_t m_GlyphAtlasRevision = 0;

public:
	bool NeedsUpdate(bool Visible, bool Changed) const { return Visible && (Changed || !m_Updated); }
	bool ResourcesChanged(uint64_t GlyphAtlasRevision) const { return m_Updated && m_GlyphAtlasRevision != GlyphAtlasRevision; }
	void OnUpdate(uint64_t GlyphAtlasRevision)
	{
		m_Updated = true;
		m_GlyphAtlasRevision = GlyphAtlasRevision;
	}
	void Reset()
	{
		m_Updated = false;
		m_GlyphAtlasRevision = 0;
	}
};

// 坐标文字持续变化时复用缓冲；窗口重建使容器失效后重新创建。
template<typename TTextRender>
void QmUpdateNameplateTextContainer(TTextRender *pTextRender, STextContainerIndex &Index, CTextCursor *pCursor, const char *pText)
{
	if(Index.Valid())
		pTextRender->RecreateTextContainerSoft(Index, pCursor, pText);
	else
		pTextRender->CreateOrAppendTextContainer(Index, pCursor, pText);
}

#endif
