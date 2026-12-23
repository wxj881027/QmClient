#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BROWSER_FRIEND_ACTIONS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BROWSER_FRIEND_ACTIONS_H

#include <game/client/QmUi/UiTokens.h>
#include <game/client/ui.h>

#include <algorithm>
#include <optional>

struct SQmBrowserFriendActions
{
	// 有矩形的动作同时参与绘制和输入，离开行后不保留禁用态。
	std::optional<CUIRect> m_Pin;
	std::optional<CUIRect> m_Follow;
	std::optional<CUIRect> m_Copy;
	std::optional<CUIRect> m_Remove;
	std::optional<CUIRect> m_FollowPlayer;
	std::optional<CUIRect> m_IndividuallyFollowed;
	float m_LabelRight;

	float LabelMaxWidth(float LabelX) const { return std::max(0.0f, m_LabelRight - LabelX); }

	static constexpr unsigned ACTION_BUTTON_FLAGS = BUTTONFLAG_LEFT | BUTTONFLAG_CURRENT_HIT;

	// 只加高热区，保留相邻图标间的横向空隙。
	static CUIRect HitRect(const CUIRect &Icon)
	{
		CUIRect Hit = Icon;
		Hit.h = std::max(Icon.h, ui_token::server_browser::FRIENDS_ACTION_HIT_HEIGHT);
		Hit.y -= (Hit.h - Icon.h) * 0.5f;
		return Hit;
	}

	unsigned RowButtonFlags(vec2 Mouse) const
	{
		const auto Hovered = [Mouse](const std::optional<CUIRect> &Icon) {
			return Icon && HitRect(*Icon).Inside(Mouse);
		};
		if(Hovered(m_Pin) || Hovered(m_Follow) || Hovered(m_Copy) || Hovered(m_Remove) || Hovered(m_FollowPlayer))
			return BUTTONFLAG_RIGHT | BUTTONFLAG_CURRENT_HIT;
		return BUTTONFLAG_LEFT | BUTTONFLAG_RIGHT;
	}
};

// Content 已扣除跟随胶囊的当前槽宽。按条目支持的动作预留文字空间，悬停不改变截断位置。
inline SQmBrowserFriendActions QmBrowserFriendActions(const CUIRect &Content, bool Hovered, bool IsPlayerFriend, bool HasName, bool Pinned, float IndividuallyFollowedWidth = 0.0f, bool CanFollowPlayer = true, bool CrossServerFollowEnabled = true)
{
	using namespace ui_token::server_browser;
	float Right = Content.x + Content.w;
	const auto TakeSlot = [&](float Width, bool Visible) -> std::optional<CUIRect> {
		if(Width <= 0.0f || Right - Content.x < Width)
			return std::nullopt;
		const CUIRect Icon{Right - Width, Content.y + (FRIENDS_ACTION_ROW_HEIGHT - FRIENDS_ACTION_ICON_SIZE) * 0.5f, Width, FRIENDS_ACTION_ICON_SIZE};
		Right = std::max(Content.x, Icon.x - FRIENDS_ACTION_GAP);
		return Visible ? std::optional<CUIRect>{Icon} : std::nullopt;
	};

	SQmBrowserFriendActions Actions{};
	if(HasName)
	{
		if(IsPlayerFriend)
			Actions.m_Remove = TakeSlot(FRIENDS_ACTION_ICON_SIZE, Hovered);
		else if(IndividuallyFollowedWidth > 0.0f)
		{
			const float KeepWidth = 2.0f * (FRIENDS_ACTION_ICON_SIZE + FRIENDS_ACTION_GAP) + FRIENDS_CARD_BODY_HEIGHT + FRIENDS_CARD_NAME_MIN_WIDTH;
			Actions.m_IndividuallyFollowed = TakeSlot(std::min(IndividuallyFollowedWidth, Content.w - KeepWidth), true);
		}
		else if(CanFollowPlayer)
			Actions.m_FollowPlayer = TakeSlot(FRIENDS_ACTION_ICON_SIZE, Hovered);
		Actions.m_Copy = TakeSlot(FRIENDS_ACTION_ICON_SIZE, Hovered);
		if(CrossServerFollowEnabled)
			Actions.m_Follow = TakeSlot(FRIENDS_ACTION_ICON_SIZE, Hovered);
		if(IsPlayerFriend)
			Actions.m_Pin = TakeSlot(FRIENDS_ACTION_ICON_SIZE, Hovered || Pinned);
	}
	Actions.m_LabelRight = Right;
	return Actions;
}

#endif
