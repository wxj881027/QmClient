/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef ENGINE_CLIENT_ENUMS_H
#define ENGINE_CLIENT_ENUMS_H

enum
{
	NUM_DUMMIES = 2,
};

// 只随本地输入历史保存。分身可以复制移动和切枪，同时独立出钩、跳跃或开火。
// 这些关系只影响预测对照轨迹，不占用玩家输入的任何网络字段。
struct SInputLink
{
	bool m_Copy : 1 = false;
	bool m_OwnButtons : 1 = false;
	// 交还复制移动时，本拍先松开此前独立控制的按键。
	bool m_ReleaseHook : 1 = false;
	bool m_ReleaseJump : 1 = false;
	bool m_ReleaseFire : 1 = false;

	bool operator==(const SInputLink &) const = default;
};

#endif
