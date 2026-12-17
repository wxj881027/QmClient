#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_QM_DEVELOPER_BADGE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_QM_DEVELOPER_BADGE_H

#include "qm_developer_badge_motion.h"

#include <engine/textrender.h>

#include <game/client/QmUi/QmBadgeGeometry.h>
#include <game/client/ui_rect.h>

#include <algorithm>
#include <array>
#include <cstdint>

struct SQmDeveloperTitlePolicy
{
	bool m_ShowDeveloperBadge;
	bool m_PreferDeveloperBadge;
};

inline SQmDeveloperTitlePolicy QmDeveloperTitlePolicy(int Mode, bool HasCredential)
{
	return {HasCredential && (Mode == 1 || Mode == 2), HasCredential && Mode == 2};
}

inline bool QmUseDeveloperBadgeFallback(const char *pTitle, bool HasDeveloperBadge, bool BadgeAvailable)
{
	return (!pTitle || !pTitle[0]) && HasDeveloperBadge && BadgeAvailable;
}

inline vec2 QmDeveloperBadgeSize(float FontSize)
{
	const float Height = std::max(FontSize, 0.0f);
	return vec2(Height * (ui_token::developer_badge::WIDTH / ui_token::developer_badge::HEIGHT), Height);
}

inline float QmDeveloperBadgeAdvance(float FontSize)
{
	return QmDeveloperBadgeSize(FontSize).x + std::max(FontSize, 0.0f) * ui_token::developer_badge::CHAT_GAP_EM;
}

// 头衔行高仍与其他头衔对齐。在行内缩小徽章，靠昵称一侧多留一点空间。
inline CUIRect QmDeveloperNameplateBadge(vec2 Center, float SlotHeight)
{
	const vec2 Size = QmDeveloperBadgeSize(SlotHeight * ui_token::developer_badge::NAMEPLATE_SCALE);
	const float Gap = std::max(0.0f, SlotHeight - Size.y);
	return {Center.x - Size.x * 0.5f, Center.y - Size.y * 0.5f - Gap * 0.25f, Size.x, Size.y};
}

// 测量和绘制共用这次游标推进，徽章作为整体换行，不拆成文字占位。
inline CUIRect QmLayoutDeveloperBadge(CTextCursor &Cursor)
{
	const float FontSize = Cursor.m_FontSize;
	const float LineFontSize = Cursor.m_AlignedFontSize > 0.0f ? Cursor.m_AlignedFontSize : FontSize;
	vec2 Size = QmDeveloperBadgeSize(FontSize);
	float Advance = QmDeveloperBadgeAdvance(FontSize);
	if(Advance <= 0.0f)
		return {};
	if(Cursor.m_LineWidth > 0.0f)
	{
		if(Cursor.m_X > Cursor.m_StartX && Cursor.m_X - Cursor.m_StartX + Advance > Cursor.m_LineWidth)
		{
			Cursor.m_LongestLineWidth = std::max(Cursor.m_LongestLineWidth, Cursor.m_X - Cursor.m_StartX);
			Cursor.m_X = Cursor.m_StartX;
			Cursor.m_Y += LineFontSize + (Cursor.m_AlignedFontSize > 0.0f ? Cursor.m_AlignedLineSpacing : Cursor.m_LineSpacing);
			++Cursor.m_LineCount;
		}
		// 极窄聊天区仍保留完整胶囊比例。
		const float Scale = std::min(1.0f, Cursor.m_LineWidth / Advance);
		Size *= Scale;
		Advance *= Scale;
	}
	const CUIRect Rect = {Cursor.m_X, Cursor.m_Y + (LineFontSize - Size.y) * 0.5f, Size.x, Size.y};
	Cursor.m_X += Advance;
	Cursor.m_LongestLineWidth = std::max(Cursor.m_LongestLineWidth, Cursor.m_X - Cursor.m_StartX);
	Cursor.m_MaxCharacterHeight = std::max(Cursor.m_MaxCharacterHeight, Size.y);
	return Rect;
}

class CQmDeveloperBadge
{
	CQmBadgeGeometry m_Icon{EQmBadgeGeometry::DEVELOPER};
	CQmBadgeGeometry m_Lettering{EQmBadgeGeometry::DEVELOPER_LETTERING};
	std::array<IGraphics::CTextureHandle, 2> m_aDistanceTextures;
	uint32_t m_DistanceGraphicsVersion = 0;
	bool RenderDistanceFields(IGraphics *pGraphics, const CUIRect &Rect, float IconOffset, float Alpha) const;

public:
	void Init(IGraphics *pGraphics);
	void Shutdown(IGraphics *pGraphics);
	bool Available() const { return m_Icon.Available() && m_Lettering.Available(); }
	void Render(IGraphics *pGraphics, const CUIRect &Rect, float Alpha, double TimeSec) const;
};

#endif
