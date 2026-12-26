#ifndef GAME_CLIENT_QMUI_QMMODULETYPES_H
#define GAME_CLIENT_QMUI_QMMODULETYPES_H

#include <cstddef>

// 栖梦侧栏模块的类型定义。
// 从 RenderSettingsQmClient 函数体提取到公共头，供 QmModuleLayoutAdapter 适配层与渲染层共享。
// 注：QmModuleIdName（id→UI 名，如 QiaFen→keyword_reply）与 s_aQmModuleDefaults.m_pKey（持久化 key，如 qiafen）
// 是数据/lambda，留 menus_qmclient.cpp；本头只含类型与计数。
namespace qm_module
{
	enum class EQmModuleId
	{
		Info,
		ChatBubble,
		GoresActor,
		Gores,
		SoloSplit,
		FocusMode,
		KeyBinds,
		MiniFeatures,
		JumpHint,
		SkinTransition,
		SkinAppearance,
		CameraView,
		DummyMiniView,
		Coords,
		Streamer,
		FriendNotify,
		BlockWords,
		Translate,
		TranslateUi,
		QiaFen,
		PieMenu,
		EntityOverlay,
		Laser,
		PlayerStats,
		CollisionHitbox,
		HJAssist,
		// 卡片已移除（并入图像页「显示 FPS」的从属行）；保留枚举与 stableId 供旧布局解析。
		DebugGraph,
		InputOverlay,
		HudNotifications,
		Voice,
		DynamicIsland,
		SystemMediaControls,
		Lyrics,
		Background3D,
		WeaponTrajectory,
		WeaponAnimation,
		BindStatusHud,
		// 本地差异：远程把 Emoticons / MapUpload 插在枚举中段；本地扩展项追加到末尾，
		// 本地改为**追加到末尾**——严格增量，不重编号任何既有 ID，避免顺序迁移与任何
		// 以 (int)Id 为下标的既有表被整体位移。持久化走 m_pKey 字符串，与枚举序无关。
		Emoticons,
		MapUpload,
		Steam,
		WaterHammerHighlight,
		GoresDrownBoard,
		BetterScoreboard,
		Ime,
		AppearancePreset,
		// 卡片已移除；保留枚举避免重编号后续模块，旧布局解析仍可识别并跳过。
		Tooltip,
		Console,
		SpectatorMode,
		ChatCompletion,
		Timers,
		// Axiom（Gores）服务器辅助卡：从 Gores 模式拆出移动水/方块、自动登录与官网入口。
		AxiomGores,
		ModeProfiles,
		Count,
	};

	enum class EQmModuleColumn
	{
		Full,
		Left,
		Right,
	};

	struct SQmModuleEntry
	{
		EQmModuleId m_Id;
		EQmModuleColumn m_Column;
		int m_OrderInColumn;
		const char *m_pKey;
	};

	constexpr size_t QmModuleCount = static_cast<size_t>(EQmModuleId::Count);
} // namespace qm_module

#endif // GAME_CLIENT_QMUI_QMMODULETYPES_H
