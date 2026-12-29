#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_NAMEPLATE_TEXT_CACHE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_NAMEPLATE_TEXT_CACHE_H

#include <engine/textrender.h>

#include <cmath>

// 游戏内的物理像素采样由名牌密度代次管理，镜头移动本身不能使网格失效。
// 预览直接依赖 UI 投影，保留缩放。文字部件单独覆盖的字体预设在比较前再设置。
inline STextContainerLayout QmNameplateTextLayout(STextContainerLayout Layout, bool InGame, bool PhysicalAlignment, bool Baked)
{
	Layout.m_RenderFlags = TEXT_RENDER_FLAG_QM_NAMEPLATE | TEXT_RENDER_FLAG_NO_FIRST_CHARACTER_X_BEARING | TEXT_RENDER_FLAG_NO_LAST_CHARACTER_ADVANCE;
	if(InGame && !PhysicalAlignment)
		Layout.m_RenderFlags |= TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT;
	if(InGame && Baked)
		Layout.m_PixelScale = {};
	return Layout;
}

// 视口只在当前提交中有效，不能随文字一起缓存。额外保留一个屏幕像素避免边缘舍入。
struct SQmNameplateViewport
{
	vec2 m_Min{};
	vec2 m_Max{};

	static SQmNameplateViewport From(vec2 Min, vec2 Max, vec2 Pixels)
	{
		if(!(Max.x > Min.x && Max.y > Min.y && Pixels.x > 0.f && Pixels.y > 0.f))
			return {};
		const vec2 Margin = (Max - Min) / Pixels;
		return {Min - Margin, Max + Margin};
	}
};

// 只裁剪无逐字变换、按世界坐标平移的文字。使用真实墨迹而非排版宽度，保留伸出的字形。
// 名牌最小栅格字号为 6，字形两侧各留 ceil(字号 / 20) + 1 像素。放宽一整字号
// 可覆盖图集描边和采样留白。额外特效按本次配置的完整范围计算，不随档位缩小。
class CQmNameplateTextBounds
{
	vec2 m_Min{};
	vec2 m_Max{};
	bool m_Valid = false;

public:
	void Capture(const CTextCursor &Cursor, unsigned Flags)
	{
		const float Margin = Cursor.m_AlignedFontSize;
		m_Valid = Cursor.m_HasVisualBoundingBox && Cursor.m_vCharOffsets.empty() &&
			  (Flags & TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT) != 0 && Margin > 0.f && std::isfinite(Margin) &&
			  std::isfinite(Cursor.m_VisualLeft) && std::isfinite(Cursor.m_VisualTop) &&
			  std::isfinite(Cursor.m_VisualRight) && std::isfinite(Cursor.m_VisualBottom) &&
			  Cursor.m_VisualRight >= Cursor.m_VisualLeft && Cursor.m_VisualBottom >= Cursor.m_VisualTop;
		if(m_Valid)
		{
			m_Min = vec2(Cursor.m_VisualLeft - Margin, Cursor.m_VisualTop - Margin);
			m_Max = vec2(Cursor.m_VisualRight + Margin, Cursor.m_VisualBottom + Margin);
		}
	}

	bool Outside(const SQmNameplateViewport &View, vec2 Origin, float EffectPadding) const
	{
		if(!m_Valid || !(View.m_Max.x > View.m_Min.x && View.m_Max.y > View.m_Min.y))
			return false;
		return Origin.x + m_Max.x + EffectPadding < View.m_Min.x || Origin.x + m_Min.x - EffectPadding > View.m_Max.x ||
		       Origin.y + m_Max.y + EffectPadding < View.m_Min.y || Origin.y + m_Min.y - EffectPadding > View.m_Max.y;
	}
};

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
