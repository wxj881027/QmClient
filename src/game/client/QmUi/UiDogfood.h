// 请抬头享受阳光｜日子很好 我很我---------致咩子
/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_QMUI_UIDOGFOOD_H
#define GAME_CLIENT_QMUI_UIDOGFOOD_H

#include "UiContext.h"

class CUIRect;

// 渲染开发构建专用的 UI 组件 Dogfood 页面，展示共享控件与当前 Token 样式。
// 仅随 DEV=ON 的开发客户端编译，CI 与正式打包构建不包含。
void RenderQmUiDogfood(const IUiContext &Ctx, const CUIRect &Rect);

#endif
