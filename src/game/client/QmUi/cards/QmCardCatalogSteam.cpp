#include "QmCardCatalogInternal.h"
#include "QmSteamProbeState.h"

#include <engine/engine.h>
#include <engine/shared/config.h>
#include <engine/steam.h>
#include <engine/textrender.h>

#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsLabelMetadata.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/SettingsRowReveal.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/components/menus.h>
#include <game/client/components/tooltips.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

#include <algorithm>
#include <memory>

// Windows 探测结果经常是 d:\... 这种小写盘符，直接回填会和用户手写的 D:\ 看起来像两条路径。
void NormalizeSteamDriveLetter(char *pPath) noexcept
{
	if(pPath == nullptr || pPath[0] == '\0' || pPath[1] != ':')
		return;
	if(pPath[0] >= 'a' && pPath[0] <= 'z')
		pPath[0] = (char)(pPath[0] - 'a' + 'A');
}
void CMenus::RenderQmSteamSettings(CSettingsContentLayoutFlow &Flow, const SSettingsContentMetrics &Metrics)
{
	const bool ReadOnly = !Flow.Input() || Ui()->RenderOnly();
	DoSettingsSectionHeading(Ui(), Flow, "qm-steam-heading", "Steam", Metrics);
	static CSteamProbeState s_Probe;
	// 已有路径或自动回填一次后，清空路径会保留自动探测模式。
	static bool s_AllowAutoFill = true;
	static CLineInputBuffered<1024> s_ManualPathInput;
	static CButtonContainer s_DetectButton;
	if(Flow.Input() && !s_ManualPathInput.IsActive() && str_comp(s_ManualPathInput.GetString(), g_Config.m_QmSteamClientPath) != 0)
		s_ManualPathInput.Set(g_Config.m_QmSteamClientPath);
	if(!ReadOnly && s_AllowAutoFill && g_Config.m_QmSteamClientPath[0] != '\0')
		s_AllowAutoFill = false;
	const bool AutoFillPath = s_AllowAutoFill && !s_ManualPathInput.IsActive();
	if(!ReadOnly && s_Probe.Finish(g_Config.m_QmSteamClientPath, AutoFillPath, NormalizeSteamDriveLetter) && AutoFillPath && s_Probe.Info().m_aPath[0] != '\0')
	{
		// 完整检查键已与本次结果一起发布，回填只复制固定缓冲，不再分配。
		str_copy(g_Config.m_QmSteamClientPath, s_Probe.Info().m_aPath);
		s_ManualPathInput.Set(s_Probe.Info().m_aPath);
		s_AllowAutoFill = false;
	}
	IUiContext Ctx = SettingsUiContext("settings_steam", Metrics.m_UiScale);
	CUIRect Row;
	if(Flow.Control("qm-steam-auto-launch", Metrics.m_LineHeight, Row, ui_token::settings::RowGap(Metrics.m_LineSpacing)))
		RenderQmFunctionCheckbox(&g_Config.m_QmSteamAutoLaunch, "qm-steam-auto-launch", Localize("Launch Steam automatically when starting externally"), &g_Config.m_QmSteamAutoLaunch, &Row, ReadOnly);
	const char *pPathLabel = Localize("Steam client path (leave empty to detect automatically)");
	// 输入框为空时给路径参考示例（占位文本），不再用单独一行说明文字重复交代。
#if defined(CONF_FAMILY_WINDOWS)
	const char *pPathPlaceholder = Localize("e.g. D:\\Steam\\steam.exe");
#elif defined(CONF_PLATFORM_MACOS)
	const char *pPathPlaceholder = Localize("e.g. /Applications/Steam.app");
#else
	const char *pPathPlaceholder = Localize("e.g. /usr/bin/steam");
#endif
	const auto PathPresentation = ResolveSettingsLabelPresentation("qm-steam-client-path", pPathLabel, [](const char *pKey) { return Localize(pKey); });
	// 路径行压成一行：标签在左、输入框在右，重新检测收成输入框右侧的方形图标按钮，不再各占一行。
	if(Flow.Control("qm-steam-client-path", Metrics.m_LineHeight, Row, ui_token::settings::RowGap(Metrics.m_LineSpacing)))
	{
		CUIRect PathLabel, PathControls, PathInput, PathDetectButton;
		SplitSettingsControlRow(Row, Metrics, &PathLabel, &PathControls);
		const auto InputActions = ResolveSettingsInputActionsLayout(PathControls, 1, Metrics, Metrics.m_ButtonHeight);
		PathInput = InputActions.m_Input;
		PathDetectButton = InputActions.m_Actions.m_aButtons[0];
		SLabelProperties Props;
		Props.m_MaxWidth = PathLabel.w;
		DoSettingsMenuLabel(SETTINGS_GENERAL, -1, -1, "qm-steam-client-path", &PathLabel, PathPresentation.m_pText, Metrics.m_BodySize, TEXTALIGN_ML, Props);
		if(ui_widget::InputField(Ctx, &s_ManualPathInput, PathInput, pPathPlaceholder, Metrics.m_BodySize, nullptr, true) && !ReadOnly)
			str_copy(g_Config.m_QmSteamClientPath, s_ManualPathInput.GetString());
		// 重新检测只留图标，说明走悬浮提示，和卡片里其它刷新图标保持一致。
		if(Ui()->DoButton_QmIcon(&s_DetectButton, EQmIcon::ARROW_ROTATE_RIGHT, FontIcons::FONT_ICON_ARROW_ROTATE_RIGHT, 0, &PathDetectButton, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, !ReadOnly && !s_Probe.Pending()) && Flow.Input() && !ReadOnly)
			s_Probe.RequestRefresh();
		GameClient()->m_Tooltips.DoToolTip(&s_DetectButton, &PathDetectButton, Localize("Detect Steam again"));
	}
	if(!ReadOnly)
		s_Probe.TryStart(g_Config.m_QmSteamClientPath, !s_ManualPathInput.IsActive(), [](const char *pPath) { return std::make_shared<CSteamProbeJob>(pPath, SteamInspectClient); }, [this](const auto &pJob) { return Engine()->TryAddJob(pJob); });
	const SSteamClientInfo &Info = s_Probe.Info();
	const char *pStatus;
	if(s_Probe.Pending() || !s_Probe.HasResult())
		pStatus = Localize("Checking Steam...");
	else if(Info.m_aPath[0] == '\0')
		pStatus = Localize("Steam not found");
	else if(Info.m_Running)
		pStatus = Localize("Steam is running");
	else if(Info.m_RunningKnown)
		pStatus = Localize("Steam is installed but not running");
	else
		pStatus = Localize("Steam is installed");
	// 状态（含手动路径无效时的提示）合成一行说明文本：小字 + 次级色，不再单开一行讲解。
	if(s_Probe.HasResult() && Info.m_ManualPathRejected)
		pStatus = Localize("Manual Steam path is invalid; using automatic detection");
	Flow.Text("qm-steam-status", pStatus, 0.0f, Metrics.m_SmallSize, ui_token::settings::RowGap(Metrics.m_LineSpacing), [this](const char *pValue, float Width, float FontSize) { return TextRender()->TextBoundingBox(FontSize, pValue, -1, Width).m_H + FontSize * 0.25f; }, [this, &Metrics](const CUIRect &TextRect, const char *pValue) {
			SLabelProperties Props;
			Props.m_MaxWidth = TextRect.w;
			QmDrawSettingsSecondaryLabel(*Ui(), *TextRender(), TextRect, pValue, Metrics.m_SmallSize, TEXTALIGN_ML, Props); }, Metrics.m_LineHeight);
}
