#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_PLAYBACK_SHORTCUTS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_PLAYBACK_SHORTCUTS_H

#include <engine/keys.h>

// 回放播放器（demo 与 Rank 1 查看模式共用）的快捷键清单。
// 这里是唯一的登记处：菜单侧的快捷键处理只认表里的键，绑定层也按同一张表
// 让路。两处各写一份清单时，新增快捷键很容易只改一边，结果就是回放按键
// 漏进在线游戏（默认 k = kill，按 K 暂停会顺手杀掉自己的 tee）。
// 新增快捷键时先在这里登记，菜单侧再调用同一个键；漏登记会直接失效，
// 不会静默漏进绑定层。J/K/L 不属于本面板快捷键，必须留给玩家绑定。
inline bool QmPlaybackShortcutKey(int Key, bool LocalEditing = false)
{
	switch(Key)
	{
	case KEY_I:
	case KEY_O:
	case KEY_N:
	case KEY_S:
	case KEY_DELETE:
	case KEY_Z:
	case KEY_Y:
		return LocalEditing;
	case KEY_P:
	case KEY_UP:
	case KEY_DOWN:
	case KEY_SPACE:
	case KEY_RETURN:
	case KEY_KP_ENTER:
	case KEY_LEFT:
	case KEY_RIGHT:
	case KEY_0:
	case KEY_1:
	case KEY_2:
	case KEY_3:
	case KEY_4:
	case KEY_5:
	case KEY_6:
	case KEY_7:
	case KEY_8:
	case KEY_9:
	case KEY_HOME:
	case KEY_END:
	case KEY_PERIOD:
	case KEY_COMMA:
	case KEY_C:
	case KEY_MOUSE_WHEEL_UP:
	case KEY_MOUSE_WHEEL_DOWN:
		return true;
	default:
		return false;
	}
}

// Rank 1 查看模式中滚轮始终交给玩家绑定（zoom+/-），不参与播放倍速快捷键；
// 其余键沿用统一回放表，J/K/L 已不在表内。
inline bool QmOnlineReplayShortcutKey(int Key)
{
	return QmPlaybackShortcutKey(Key) && Key != KEY_MOUSE_WHEEL_UP && Key != KEY_MOUSE_WHEEL_DOWN;
}

// 方向键与其他回放快捷键共用 cl_demo_keyboard_shortcuts 总开关；
// 仍让位于输入框、聊天、控制台与弹层，关闭后将按键交还绑定层。
inline bool QmPlaybackDirectionKey(int Key)
{
	return Key == KEY_UP || Key == KEY_DOWN || Key == KEY_LEFT || Key == KEY_RIGHT;
}

#endif
