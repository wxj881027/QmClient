#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_PLAYER_STATE_HUD_BOUNDS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_PLAYER_STATE_HUD_BOUNDS_H

#include <game/client/components/qmclient/hud_weapon_bar_anim.h>
#include <game/client/ui_rect.h>

#include <algorithm>
#include <span>

// 按当前玩家状态的布局计算编辑框，不计入预留行和独立媒体面板。
class CQmPlayerStateHudBounds
{
	CUIRect m_Rect{};

public:
	void AddRect(const CUIRect &Rect)
	{
		if(Rect.w <= 0.0f || Rect.h <= 0.0f)
			return;
		if(m_Rect.w <= 0.0f || m_Rect.h <= 0.0f)
		{
			m_Rect = Rect;
			return;
		}
		const float Right = std::max(m_Rect.x + m_Rect.w, Rect.x + Rect.w);
		const float Bottom = std::max(m_Rect.y + m_Rect.h, Rect.y + Rect.h);
		m_Rect.x = std::min(m_Rect.x, Rect.x);
		m_Rect.y = std::min(m_Rect.y, Rect.y);
		m_Rect.w = Right - m_Rect.x;
		m_Rect.h = Bottom - m_Rect.y;
	}

	void AddWeapon(float CenterX, float CenterY, vec2 Size)
	{
		// 武器绕中心旋转 -45 度，横纵包围长度均为 (宽 + 高) / sqrt(2)。
		constexpr float DiagonalScale = 0.7071067811865475f;
		const float Extent = (Size.x + Size.y) * DiagonalScale;
		AddRect({CenterX - Extent * 0.5f, CenterY - Extent * 0.5f, Extent, Extent});
	}

	void AddWeaponBar(const qm_hud_weapon_bar::CAnimation &Bar, float CenterY, std::span<const vec2, NUM_WEAPONS> aSizes)
	{
		// 编辑器用上一帧的边界恢复贴边位置。为每个持有的武器预留选中时的稳态尺寸，切枪时整栏就不会移动。
		for(int Weapon = 0; Weapon < NUM_WEAPONS; ++Weapon)
		{
			const auto &Slot = Bar.Slot(Weapon);
			if(Slot.m_Held)
				AddWeapon(Slot.m_TargetX, CenterY, aSizes[Weapon] * qm_hud_weapon_bar::ACTIVE_SCALE);
		}
	}

	CUIRect Rect() const
	{
		if(m_Rect.w <= 0.0f || m_Rect.h <= 0.0f)
			return {};
		constexpr float Padding = 2.0f;
		return {m_Rect.x - Padding, m_Rect.y - Padding, m_Rect.w + Padding * 2.0f, m_Rect.h + Padding * 2.0f};
	}
};

#endif
