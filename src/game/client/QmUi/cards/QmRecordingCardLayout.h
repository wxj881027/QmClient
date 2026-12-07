#ifndef GAME_CLIENT_QMUI_CARDS_QMRECORDINGCARDLAYOUT_H
#define GAME_CLIENT_QMUI_CARDS_QMRECORDINGCARDLAYOUT_H

#include <engine/shared/config.h>

#include <game/client/QmUi/SettingsRowReveal.h>
#include <game/localization.h>

#include <iterator>

namespace qm_recording_card
{
	template<typename TToggle, typename TLimit, typename TReveal, typename TAfterDemo>
	void RenderRetentionRows(CSettingsContentLayoutFlow &Flow, const SSettingsContentMetrics &Metrics, CConfig &Config,
		TToggle &&DrawToggle, TLimit &&DrawLimit, TReveal &&RevealLimit, TAfterDemo &&RenderAfterDemo)
	{
		struct SSetting
		{
			int *m_pEnabled;
			const char *m_pToggleId;
			const char *m_pToggleLabel;
			int *m_pLimit;
			const char *m_pLimitId;
			const char *m_pLimitLabel;
		};
		const SSetting aSettings[] = {
			{&Config.m_ClAutoDemoRecord, "general-auto-demo-record", Localize("Automatically record demos"),
				&Config.m_ClAutoDemoMax, "general-auto-demo-max", Localize("Max demos")},
			{&Config.m_ClAutoScreenshot, "general-auto-screenshot", Localize("Automatically take game over screenshot"),
				&Config.m_ClAutoScreenshotMax, "general-auto-screenshot-max", Localize("Max automatic screenshots")},
			{&Config.m_ClAutoStatboardScreenshot, "general-auto-statboard-screenshot", Localize("Automatically take statboard screenshot"),
				&Config.m_ClAutoStatboardScreenshotMax, "general-auto-statboard-screenshot-max", Localize("Max statboard screenshots")},
			{&Config.m_ClAutoCSV, "general-auto-csv", Localize("Automatically create statboard csv"),
				&Config.m_ClAutoCSVMax, "general-auto-csv-max", Localize("Max CSVs")},
		};
		const float RowGap = ui_token::settings::RowGap(Metrics.m_LineSpacing);
		const float SubRowGap = ui_token::settings::SubRowGap(Metrics.m_LineSpacing);
		for(size_t Index = 0; Index < std::size(aSettings); ++Index)
		{
			const auto &Setting = aSettings[Index];
			CUIRect Row;
			if(Flow.Control(Setting.m_pToggleId, Metrics.m_LineHeight, Row, Index == 0 ? 0.0f : RowGap))
				DrawToggle(Setting.m_pEnabled, Setting.m_pToggleId, Setting.m_pToggleLabel, Row);
			{
				const bool Enabled = *Setting.m_pEnabled != 0;
				const auto Reveal = RevealLimit(Setting.m_pLimitId, Enabled);
				if(Reveal && Flow.Control(Setting.m_pLimitId, Metrics.m_LineHeight, Row, SubRowGap) && (Enabled || !Flow.Input()))
					DrawLimit(Setting.m_pLimit, Setting.m_pLimitId, Setting.m_pLimitLabel, Row);
			}
			if(Index == 0)
				RenderAfterDemo();
		}
	}

	template<typename TFold, typename TDetails>
	void RenderPersonalization(CUi *pUi, CSettingsContentLayoutFlow &Flow, TFold &&RevealFold, TDetails &&DrawDetails)
	{
		float Progress = 0.0f;
		if(!RevealFold(&Progress))
			return;

		const CSettingsContentRevealScope Reveal(pUi, Flow, Progress);
		DrawDetails();
	}
} // namespace qm_recording_card

#endif // GAME_CLIENT_QMUI_CARDS_QMRECORDINGCARDLAYOUT_H
