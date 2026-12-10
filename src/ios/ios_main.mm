#include "ios_main.h"

#include <base/fs.h>
#include <base/log.h>

// Keep our own main, SDL_main.h would rename it to SDL_main otherwise.
#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#if !defined(QM_IOS_NO_MAIN)
extern "C" int SDL_main(int argc, char **argv);

int main(int argc, char **argv)
{
	return SDL_RunApp(argc, argv, SDL_main, nullptr);
}
#endif

void IosDisplayCutoutInsets(SDL_Window *pWindow, int *pLeft, int *pRight)
{
	// QmClient 采用全屏渲染：不把刘海/灵动岛安全区从视口里裁掉。
	// 横屏时安全区只覆盖左侧边缘的一条区域，裁视口会让整条左边变成黑边，
	// 与 Android 端不一致；菜单和 HUD 的关键内容都避开了该区域。
	*pLeft = 0;
	*pRight = 0;
	(void)pWindow;
}

const char *InitIos()
{
	const char *pBasePath = SDL_GetBasePath();
	if(!pBasePath)
	{
		return "Failed to determine the app base path.";
	}
	if(fs_chdir(pBasePath) != 0)
	{
		return "Failed to change current directory to the app bundle.";
	}
	log_info("ios", "Changed current directory to '%s'", pBasePath);

	if(!fs_is_dir("data"))
	{
		return "Missing data directory in app bundle. Ensure data is packaged into the app.";
	}

	return nullptr;
}
