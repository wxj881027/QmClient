#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_QM_HOOK_COLL_TUNING_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_QM_HOOK_COLL_TUNING_H

#include <engine/shared/protocol.h>

#include <optional>

// 未预测玩家沿用本地角色调参；没有本地角色时，由调用方使用连接调参。
inline std::optional<int> QmHookCollTuningClient(bool IsPredicted, int RenderedId, int LocalId)
{
	const int Id = IsPredicted ? RenderedId : LocalId;
	if(Id < 0 || Id >= MAX_CLIENTS)
		return std::nullopt;
	return Id;
}

// 钩子辅助线按归属取专用透明度：本地玩家用自己的值，其他玩家用 other 值。
// 两份配置独立保存，互不覆盖；百分比按配置声明的 0..100 钳制。
inline int QmHookCollAlphaPercent(bool Local, int OwnAlphaPercent, int OtherAlphaPercent)
{
	const int Percent = Local ? OwnAlphaPercent : OtherAlphaPercent;
	return Percent < 0 ? 0 : (Percent > 100 ? 100 : Percent);
}

#endif
