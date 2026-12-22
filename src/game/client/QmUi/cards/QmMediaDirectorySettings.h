#ifndef GAME_CLIENT_QMUI_CARDS_QMMEDIADIRECTORYSETTINGS_H
#define GAME_CLIENT_QMUI_CARDS_QMMEDIADIRECTORYSETTINGS_H

#include <functional>
#include <string>

class CMenus;
class CSettingsContentLayoutFlow;
struct IUiContext;
struct SSettingsContentMetrics;

namespace qm_media_directory
{
	// 迁移任务可能跨帧运行；每帧进入目录设置组时先收取确认弹窗和任务结果。
	void Poll(CMenus *pMenus);
	// 只返回本次选中的目录，不写媒体路径设置，也不发起文件迁移。
	void ChooseFolder(CMenus *pMenus, const std::string &Initial, std::function<void(const std::string &)> OnChosen);
	void Render(CMenus *pMenus, CSettingsContentLayoutFlow &Flow, const SSettingsContentMetrics &Metrics, const IUiContext &Ctx);
} // namespace qm_media_directory

#endif
