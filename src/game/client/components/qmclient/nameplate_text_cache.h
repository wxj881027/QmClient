#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_NAMEPLATE_TEXT_CACHE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_NAMEPLATE_TEXT_CACHE_H

#include <engine/textrender.h>

#include <optional>

enum class EQmNameplateClanText
{
	NONE,
	FILTERED,
	PRIVACY_PLACEHOLDER
};

// 自由移动参考框按完整姓名行测量。隐私模式用原文占位，绘制时仍由部件隐藏。
inline EQmNameplateClanText QmNameplateClanText(bool ShowName, bool UseLayoutReference, bool ShowClan, bool ForceWarClan, bool HideIdentity)
{
	if((!ShowName && !UseLayoutReference) || (!ShowClan && !ForceWarClan))
		return EQmNameplateClanText::NONE;
	return HideIdentity ? EQmNameplateClanText::PRIVACY_PLACEHOLDER : EQmNameplateClanText::FILTERED;
}

// 昵称和战队将渐变颜色烘焙到顶点，透明度由绘制时的乘色统一处理。
struct SQmNameplateGradient
{
	bool m_Enabled = false;
	ColorRGBA m_BaseColor{};
	unsigned m_TargetColor = 0;

	static SQmNameplateGradient Resolve(bool Enabled, ColorRGBA BaseColor, unsigned TargetColor)
	{
		if(!Enabled)
			return {};
		return {true, BaseColor.WithAlpha(1.0f), TargetColor & 0x00ffffffu};
	}

	ColorRGBA RenderColor(ColorRGBA Color) const
	{
		return m_Enabled ? ColorRGBA(1.0f, 1.0f, 1.0f, Color.a) : Color;
	}

	bool operator==(const SQmNameplateGradient &Other) const = default;
};

// 空文字也可能是有效布局结果，不能用容器不存在判断是否需要每帧重试。
class CQmNameplateTextCache
{
	bool m_Updated = false;
	uint64_t m_GlyphAtlasRevision = 0;

public:
	bool NeedsUpdate(bool Visible, bool Changed) const { return Visible && (Changed || !m_Updated); }
	bool BeginUpdate(std::optional<STextContainerIndex> &Index, bool Visible, bool Changed) const
	{
		if(!NeedsUpdate(Visible, Changed))
			return false;
		// 默认构造索引会分配共享的使用记录，只为实际需要构建的文字行分配一次。
		if(!Index)
			Index.emplace();
		return true;
	}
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
