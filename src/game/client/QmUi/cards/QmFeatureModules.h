#ifndef GAME_CLIENT_QMUI_CARDS_QMFEATUREMODULES_H
#define GAME_CLIENT_QMUI_CARDS_QMFEATUREMODULES_H

#include <base/str.h>

#include <engine/shared/config.h>
#include <engine/shared/localization.h>

#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/localization.h>

#include <array>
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
		bool m_BlurSupported = false;
		bool m_BlurActive = false;
	};

	// 数值用于保存上次选择和原组合，与行的显示顺序无关。语音不参与预设。
	enum class EPreset
	{
		FULL = 0,
		BALANCED = 1,
		LIGHT = 2,
		COMPETITIVE = 3,
		CUSTOM = 4,
	};
	inline constexpr int PRESET_COUNT = static_cast<int>(EPreset::CUSTOM) + 1;
	static_assert(CConfig::ms_QmFeaturePresetLast == static_cast<int>(EPreset::CUSTOM));

	enum EFeatureBit
	{
		PARTICLES = 1 << 0,
		TRAILS = 1 << 1,
		BLUR = 1 << 2,
		FOCUS_GLOW = 1 << 3,
		TEAM_GLOW = 1 << 4,
		ISLAND = 1 << 5,
		MEDIA = 1 << 6,
		LYRICS = 1 << 7,
	};

	struct SFeature
	{
		int m_PresetBit;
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

	using TFeatures = std::array<SFeature, 9>;
	inline TFeatures FeatureRows(CConfig &Config, const SActivity &Activity)
	{
		return {{
			{PARTICLES, "feature-particles", "feature-particles-info", &Config.m_Qm3DParticles, Localizable("Enable 3D background particles"),
				Localizable("Simulate and draw particles behind the map."), true, Activity.m_ParticlesActive},
			{0, "feature-voice", "feature-voice-info", &Config.m_QmVoiceEnable, Localizable("Enable voice"),
				Localizable("Talk and listen in game. Speaking requires microphone access."), Activity.m_VoiceSupported, Activity.m_VoiceRunning},
			{MEDIA, "feature-media", "feature-media-info", &Config.m_QmSmtcEnable, Localizable("Enable system media control"),
				Localizable("Read and control playback through the system media session."), Activity.m_MediaSupported, Activity.m_MediaRunning, Activity.m_MediaStopping},
			{LYRICS, "feature-lyrics", "feature-lyrics-info", &Config.m_QmLyricsEnable, Localizable("Enable lyrics"),
				Localizable("Follow the current song. Spotify and NetEase need system media control."), Activity.m_LyricsSupported, Activity.m_PlayerDetected, false, Localizable("Player detected")},
			{TRAILS, "feature-trails", "feature-trails-info", &Config.m_QmTeeTrail, Localizable("Enable tee trails"),
				Localizable("Shows a trail behind Tees so their recent movement stays visible."), true, Activity.m_TrailsActive},
			{ISLAND, "feature-island", "feature-island-info", &Config.m_QmHudIslandEnabled, Localizable("Enable Dynamic Island"),
				Localizable("Turning this off restores the classic HUD. Media controls and lyrics stay independent."), true, Activity.m_IslandActive},
			{BLUR, "feature-blur", "feature-blur-info", &Config.m_QmGaussianBlur, Localizable("Enable backdrop blur"),
				Localizable("Blur the background behind translucent menus and HUD panels."), Activity.m_BlurSupported, Activity.m_BlurActive},
			{FOCUS_GLOW, "feature-focus-glow", "feature-focus-glow-info", &Config.m_QmUiFocusGlow, Localizable("Enable focus glow"),
				Localizable("Add a glow to the active text field. The focus border stays visible when disabled."), true, true, false, Localizable("Enabled")},
			{TEAM_GLOW, "feature-team-glow", "feature-team-glow-info", &Config.m_QmTeamTeeGlow, Localizable("Team tee glow"),
				Localizable("Show team colors around tees. Other player highlights stay independent."), true, Config.m_QmTeamTeeGlowStrength > 0 && Config.m_QmTeamTeeGlowSize > 0, false, Localizable("Enabled")},
		}};
	}

	inline constexpr int DisabledFeatures(EPreset Preset)
	{
		constexpr int Balanced = BLUR | PARTICLES | TRAILS;
		constexpr int Light = Balanced | FOCUS_GLOW | TEAM_GLOW | ISLAND;
		switch(Preset)
		{
		case EPreset::BALANCED: return Balanced;
		case EPreset::LIGHT: return Light;
		case EPreset::COMPETITIVE: return Light | MEDIA | LYRICS;
		default: return 0;
		}
	}

	inline bool HasOriginal(const CConfig &Config)
	{
		return Config.m_QmFeaturePresetOriginal >= 0 && Config.m_QmFeaturePresetOriginal <= DisabledFeatures(EPreset::COMPETITIVE) &&
		       Config.m_QmFeaturePresetLast >= 0 && Config.m_QmFeaturePresetLast < PRESET_COUNT;
	}

	inline EPreset CurrentPreset(const CConfig &Config, const TFeatures &aFeatures)
	{
		if(!HasOriginal(Config) || Config.m_QmFeaturePresetLast == static_cast<int>(EPreset::CUSTOM))
			return EPreset::CUSTOM;
		const auto Last = static_cast<EPreset>(Config.m_QmFeaturePresetLast);
		// 原设置页、控制台和配置导入均可直接改开关。仅在卡片需要显示时比对。
		const int Expected = Config.m_QmFeaturePresetOriginal & ~DisabledFeatures(Last);
		for(const auto &Feature : aFeatures)
		{
			if(!Feature.m_Supported || Feature.m_PresetBit == 0)
				continue;
			const bool ExpectedEnabled = (Expected & Feature.m_PresetBit) != 0;
			if((*Feature.m_pEnabled != 0) != ExpectedEnabled)
				return EPreset::CUSTOM;
		}
		return Last;
	}

	inline void ApplyPreset(CConfig &Config, const TFeatures &aFeatures, EPreset Preset)
	{
		if(static_cast<int>(Preset) < 0 || static_cast<int>(Preset) >= PRESET_COUNT)
			return;
		if(Preset == EPreset::CUSTOM)
		{
			if(!HasOriginal(Config) || Config.m_QmFeaturePresetLast == static_cast<int>(EPreset::FULL))
				Config.m_QmFeaturePresetOriginal = CConfig::ms_QmFeaturePresetOriginal;
			Config.m_QmFeaturePresetLast = static_cast<int>(EPreset::CUSTOM);
			return;
		}
		// 从完整体验开始新一轮时重新记住玩家的组合。降档、升档和手调都不覆盖这份备份。
		if(!HasOriginal(Config) || Config.m_QmFeaturePresetLast == static_cast<int>(EPreset::FULL))
		{
			Config.m_QmFeaturePresetOriginal = 0;
			for(const auto &Feature : aFeatures)
			{
				if(*Feature.m_pEnabled)
					Config.m_QmFeaturePresetOriginal |= Feature.m_PresetBit;
			}
		}
		Config.m_QmFeaturePresetLast = static_cast<int>(Preset);
		const int Enabled = Config.m_QmFeaturePresetOriginal & ~DisabledFeatures(Preset);
		for(const auto &Feature : aFeatures)
		{
			if(Feature.m_Supported && Feature.m_PresetBit)
				*Feature.m_pEnabled = (Enabled & Feature.m_PresetBit) != 0;
		}
	}

	using FPresetChoice = std::function<int(const CUIRect &, const char *const *, int, int)>;
	template<typename TToggle>
	void RenderRows(CSettingsContentLayoutFlow &Flow, const SSettingsContentMetrics &Metrics, CConfig &Config,
		const SActivity &Activity, bool ReadOnly, TToggle &&Toggle, const CSettingsContentLayoutCache::FMeasureText &Measure,
		const std::function<void(const CUIRect &, const char *)> &Draw, const FPresetChoice &Choose = {})
	{
		const auto aFeatures = FeatureRows(Config, Activity);
		const bool DeclareText = Flow.Declaring() || CSettingsContentLayoutScope::Current() == nullptr;
		Flow.Text("feature-preset-title", DeclareText ? Localize("Performance preset") : "", 0.0f, Metrics.m_SmallSize, Metrics.m_LineSpacing, Measure, Draw);
		CUIRect Choice;
		if(Flow.Control("feature-preset", Metrics.m_LineHeight, Choice) && Choose)
		{
			const char *apLabels[] = {Localize("Full experience"), Localize("Balanced"), Localize("Lightweight"), Localize("Competitive"), Localize("Custom")};
			static_assert(std::size(apLabels) == PRESET_COUNT);
			const int Current = static_cast<int>(CurrentPreset(Config, aFeatures));
			const int Picked = Choose(Choice, apLabels, PRESET_COUNT, Current);
			if(Flow.Input() && !ReadOnly && Picked >= 0 && Picked < PRESET_COUNT && Picked != Current)
				ApplyPreset(Config, aFeatures, static_cast<EPreset>(Picked));
		}
		Flow.Text("feature-preset-guide", DeclareText ? Localize("Balanced turns off blur, particles and trails. Lightweight also disables both glows and Dynamic Island. Competitive also disables media controls and lyrics.") : "",
			0.0f, Metrics.m_SmallSize, Metrics.m_LineSpacing, Measure, Draw);
		Flow.Text("feature-preset-help", DeclareText ? Localize("Full experience restores your original switches. Manual changes select Custom. Voice is always manual.") : "",
			0.0f, Metrics.m_SmallSize, 0.0f, Measure, Draw);

		for(const auto &Feature : aFeatures)
		{
			CUIRect Row;
			const bool Interactive = Feature.m_Supported && Flow.Input() && !ReadOnly;
			if(Flow.Control(Feature.m_pId, Metrics.m_LineHeight, Row, Metrics.m_SectionGap) && Toggle(Feature, Row, Interactive) && Interactive)
			{
				*Feature.m_pEnabled ^= 1;
				if(Feature.m_PresetBit && HasOriginal(Config))
					ApplyPreset(Config, aFeatures, EPreset::CUSTOM);
			}

			// 回放直接使用已发布的换行文本，避免输入和绘制时重复拼接。
			char aInfo[1024];
			aInfo[0] = '\0';
			if(DeclareText)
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
