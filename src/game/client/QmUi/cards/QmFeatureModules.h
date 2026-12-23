#ifndef GAME_CLIENT_QMUI_CARDS_QMFEATUREMODULES_H
#define GAME_CLIENT_QMUI_CARDS_QMFEATUREMODULES_H

#include <base/str.h>

#include <engine/shared/config.h>
#include <engine/shared/localization.h>

#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/localization.h>

#include <functional>

namespace qm_feature_modules
{
	// 卡片只读取现有运行状态，开关始终写回原配置。
	struct SActivity
	{
		bool m_ParticlesActive = false;
		bool m_VoiceSupported = false;
		bool m_VoiceRunning = false;
		bool m_MediaSupported = false;
		bool m_MediaRunning = false;
		bool m_MediaStopping = false;
		bool m_LyricsSupported = false;
		bool m_PlayerDetected = false;
		bool m_TrailsActive = false;
		bool m_IslandActive = false;
	};

	struct SFeature
	{
		const char *m_pId;
		const char *m_pInfoId;
		int *m_pEnabled;
		const char *m_pLabel;
		const char *m_pDescription;
		bool m_Supported;
		bool m_Active;
		bool m_Stopping = false;
		const char *m_pActiveLabel = nullptr;
	};

	template<typename TToggle>
	void RenderRows(CSettingsContentLayoutFlow &Flow, const SSettingsContentMetrics &Metrics, CConfig &Config,
		const SActivity &Activity, bool ReadOnly, TToggle &&Toggle, const CSettingsContentLayoutCache::FMeasureText &Measure,
		const std::function<void(const CUIRect &, const char *)> &Draw)
	{
		const SFeature aFeatures[] = {
			{"feature-particles", "feature-particles-info", &Config.m_Qm3DParticles, Localizable("Enable 3D background particles"),
				Localizable("Simulate and draw particles behind the map."), true, Activity.m_ParticlesActive},
			{"feature-voice", "feature-voice-info", &Config.m_QmVoiceEnable, Localizable("Enable voice"),
				Localizable("Talk and listen in game. Speaking requires microphone access."), Activity.m_VoiceSupported, Activity.m_VoiceRunning},
			{"feature-media", "feature-media-info", &Config.m_QmSmtcEnable, Localizable("Enable system media control"),
				Localizable("Read and control playback through the system media session."), Activity.m_MediaSupported, Activity.m_MediaRunning, Activity.m_MediaStopping},
			{"feature-lyrics", "feature-lyrics-info", &Config.m_QmLyricsEnable, Localizable("Enable lyrics"),
				Localizable("Follow the current song. Spotify and NetEase need system media control."), Activity.m_LyricsSupported, Activity.m_PlayerDetected, false, Localizable("Player detected")},
			{"feature-trails", "feature-trails-info", &Config.m_QmTeeTrail, Localizable("Enable tee trails"),
				Localizable("Shows a trail behind Tees so their recent movement stays visible."), true, Activity.m_TrailsActive},
			{"feature-island", "feature-island-info", &Config.m_QmHudIslandEnabled, Localizable("Enable Dynamic Island"),
				Localizable("Turning this off restores the classic HUD. Media controls and lyrics stay independent."), true, Activity.m_IslandActive},
		};

		float Gap = 0.0f;
		for(const auto &Feature : aFeatures)
		{
			CUIRect Row;
			const bool Interactive = Feature.m_Supported && Flow.Input() && !ReadOnly;
			if(Flow.Control(Feature.m_pId, Metrics.m_LineHeight, Row, Gap) && Toggle(Feature, Row, Interactive) && Interactive)
				*Feature.m_pEnabled ^= 1;
			Gap = Metrics.m_SectionGap;

			// 回放直接使用已发布的换行文本，避免输入和绘制时重复拼接。
			char aInfo[1024];
			aInfo[0] = '\0';
			if(Flow.Declaring() || CSettingsContentLayoutScope::Current() == nullptr)
			{
				const char *pStatus = Localize("Off");
				if(!Feature.m_Supported)
					pStatus = Localize("Unavailable");
				else if(Feature.m_Stopping)
					pStatus = Localize("Stopping…");
				else if(*Feature.m_pEnabled && Feature.m_Active)
					pStatus = Feature.m_pActiveLabel ? Localize(Feature.m_pActiveLabel) : Localize("Running");
				else if(*Feature.m_pEnabled)
					pStatus = Localize("Idle");
				str_format(aInfo, sizeof(aInfo), "%s · %s", pStatus, Localize(Feature.m_pDescription));
			}
			Flow.Text(Feature.m_pInfoId, aInfo, 0.0f, Metrics.m_SmallSize, 0.0f, Measure, Draw);
		}
	}
} // namespace qm_feature_modules

#endif // GAME_CLIENT_QMUI_CARDS_QMFEATUREMODULES_H
