#include "focus_mode_component.h"

#include <base/str.h>

#include <engine/shared/config.h>

#include <game/client/gameclient.h>
#include <game/localization.h>

void CQmFocusMode::ApplyFocusModeEffects()
{
	const SQmFocusModeDecisions Focus = GetQmFocusModeDecisions();
	const bool FocusActive = Focus.m_FocusActive;
	// 被禅模式临时改写的配置项集中在这张表里：配置名、运行值、隐藏值与覆盖状态一一对应，
	// 新增目标只需加一行。改写值只属于运行时状态，因此同时登记写盘覆盖，让 Save() 仍写出
	// 用户自己的设置；否则隐藏值会落盘，下次启动无法还原（名字板/HUD 关不掉）。
	struct SFocusOverrideTarget
	{
		const char *m_pScriptName;
		int *m_pValue;
		int m_HiddenValue;
		bool m_HideActive;
		SQmFocusConfigOverrideState *m_pState;
	};
	const SFocusOverrideTarget aTargets[] = {
		{"cl_showhud", &g_Config.m_ClShowhud, 0, Focus.m_HideHud, &m_FocusHudOverrideState},
		{"qm_statusbar", &g_Config.m_QmStatusBar, 0, Focus.m_HideHud, &m_FocusStatusBarOverrideState},
		// 名字文本行：禅模式"隐藏名字"与"隐藏名字板"都会隐藏它；坐标行只跟随"隐藏名字板"。
		// 昵称显示范围是六档枚举，隐藏时压到 0（无）；旧的两开关保留在同表内，避免残留接管状态。
		{"qm_nameplate_show_scope", &g_Config.m_QmNameplateShowScope, 0, Focus.m_HideNames || Focus.m_HideNameplates, &m_FocusNameplateShowScopeOverrideState},
		{"cl_nameplates", &g_Config.m_ClNamePlates, 0, Focus.m_HideNames || Focus.m_HideNameplates, &m_FocusNamePlatesOverrideState},
		{"cl_nameplates_own", &g_Config.m_ClNamePlatesOwn, 0, Focus.m_HideNames || Focus.m_HideNameplates, &m_FocusNamePlatesOwnOverrideState},
		{"qm_nameplate_coords", &g_Config.m_QmNameplateCoords, 0, Focus.m_HideNameplates, &m_FocusNameplateCoordsOverrideState},
		{"qm_nameplate_coords_own", &g_Config.m_QmNameplateCoordsOwn, 0, Focus.m_HideNameplates, &m_FocusNameplateCoordsOwnOverrideState},
		{"qm_nameplate_coord_x", &g_Config.m_QmNameplateCoordX, 0, Focus.m_HideNameplates, &m_FocusNameplateCoordXOverrideState},
		{"qm_nameplate_coord_y", &g_Config.m_QmNameplateCoordY, 0, Focus.m_HideNameplates, &m_FocusNameplateCoordYOverrideState},
		{"cl_show_direction", &g_Config.m_ClShowDirection, 0, Focus.m_HideDirectionIndicators, &m_FocusDirectionOverrideState},
		// 禅模式只接管实时观感，不接管录像配置（cl_video_showhud / cl_video_show_direction）：
		// 那两个是录像输出的独立偏好，进出禅模式时改动它们会让录制中途画面突变。
	};
	const bool StateWasKnown = m_FocusModeStateKnown;
	if(!m_FocusModeStateKnown)
	{
		m_FocusModeStateKnown = true;
		if(!FocusActive)
		{
			m_PrevFocusModeActive = false;
			return;
		}
		m_PrevFocusModeActive = false;
	}

	if(StateWasKnown && FocusActive != m_PrevFocusModeActive)
	{
		char aFocusMsg[128];
		str_format(aFocusMsg, sizeof(aFocusMsg), "%s%s: %s",
			FocusActive ? "[[$FF7F7F]]" : "[[$A5FFA5]]",
			Localize("Zen Mode"),
			Localize(FocusActive ? "On" : "Off"));
		// 这个状态回显属于按键直接反馈：即使禅模式自己勾了「隐藏 Echo」也要走通知栏接管，
		// 否则开启时被过滤进聊天历史（退出后才冒出来），关闭时却进通知栏。
		GameClient()->Echo(aFocusMsg, true);
	}

	for(const SFocusOverrideTarget &Target : aTargets)
	{
		bool Changed = false;
		const bool OwnedBefore = Target.m_pState->m_AutoChangedValue;
		const int NextValue = ApplyQmFocusConfigOverride(*Target.m_pState, Target.m_HideActive, *Target.m_pValue, Target.m_HiddenValue, Changed);
		if(Changed)
			*Target.m_pValue = NextValue;
		if(Target.m_pState->m_AutoChangedValue != OwnedBefore)
			ConfigManager()->SetSaveValueOverride(Target.m_pScriptName, Target.m_pState->m_AutoChangedValue, Target.m_pState->m_SavedValue, "qm_zen_mode");
	}
	m_PrevFocusModeActive = FocusActive;
}
