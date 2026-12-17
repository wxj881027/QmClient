#include "QmDemoExport.h"

#include "SettingsPageLayout.h"
#include "UiButtons.h"
#include "UiForms.h"

#include <base/fs.h>

#include <engine/shared/config.h>
#include <engine/shared/video.h>

#include <game/client/components/menus.h>
#include <game/client/components/qmclient/demo_ui.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

#include <algorithm>

namespace
{
	using namespace qm_demo_export;
	using namespace ui_token;

	CUIRect ExportRow(CUIRect &View, float Height = replay::WORKBENCH_ROW)
	{
		const CUIRect Rect{View.x, View.y, View.w, Height};
		View.y += Height + spacing::XS;
		View.h -= Height + spacing::XS;
		return Rect;
	}

	void ExportLabel(CUi &Ui, const CUIRect &Rect, const char *pText, float FontSize = font::BODY)
	{
		Ui.DoLabel(&Rect, pText, FontSize, TEXTALIGN_ML, {.m_MaxWidth = Rect.w, .m_EllipsisAtEnd = true});
	}

	const char *PlanError(EPlanError Error)
	{
		switch(Error)
		{
		case EPlanError::INVALID_NAME: return Localize("This name cannot be used for files and folders");
		case EPlanError::EMPTY_SELECTION: return Localize("Enable at least one clip to export.");
		case EPlanError::INCOMPLETE: return Localize("Set the missing clip points before exporting.");
		case EPlanError::BLOCKED: return Localize("An output path is unavailable or belongs to a source replay.");
		default: return "";
		}
	}

	const char *ExportResult(EResult Result)
	{
		switch(Result)
		{
		case EResult::SAVED: return Localize("Saved");
		case EResult::CAMERA_FAILED: return Localize("Replay saved, camera path failed");
		case EResult::SKIPPED: return Localize("Skipped");
		case EResult::CANCELED: return Localize("Canceled");
		default: return Localize("Failed");
		}
	}
}

void CMenus::RenderDemoExportPopup(CUIRect Screen)
{
	using namespace ui_token;
	auto &Export = m_DemoExport;
#if defined(CONF_VIDEORECORDER)
	if(IVideo::Current() && IVideo::Current()->IsRecording())
		return;
#endif
	const bool Done = m_Popup == POPUP_DEMO_EXPORT_DONE;
	const bool Busy = Export.m_Running;
	const bool Review = Export.m_ConfirmOverwrite;
	const bool CancelPrompt = Busy && Export.m_CancelPrompt;
	const bool Settings = !Done && !Busy && !Review;

	const float TargetHeight = Settings || Done ? replay::EXPORT_HEIGHT : replay::EXPORT_HEIGHT * 0.40f;
	CUIRect Box = qm_demo_ui::PopupRect(Screen, TargetHeight, replay::EXPORT_WIDTH);
	Screen.Draw(replay::POPUP_BACKDROP, IGraphics::CORNER_NONE, 0.0f);
	RenderDemoCard(Box);
	AddMenuHitRegion(Box);
	Box.Margin(std::min({panel::PADDING, Box.w * 0.2f, Box.h * 0.2f}), &Box);
	const auto Metrics = ResolveSettingsContentMetrics(Box.w);
	Ui()->ClipEnable(&Box);
	CUIRect Title;
	Box.HSplitTop(std::min(replay::WORKBENCH_ROW, Box.h * 0.25f), &Title, &Box);
	Box.HSplitTop(std::min(spacing::XS, Box.h * 0.1f), nullptr, &Box);
	const char *pTitle = Done ? Localize("Export results") : CancelPrompt ? Localize("Cancel replay export?") :
							 Review               ? Localize("Review existing files") :
							 Busy                 ? Localize("Export in progress") :
										Localize("Export replay");
	ExportLabel(*Ui(), Title, pTitle, Metrics.m_HeadlineSize);

	CUIRect Footer;
	Box.HSplitBottom(std::min(Box.h * 0.45f, replay::WORKBENCH_ROW), &Box, &Footer);
	Box.HSplitBottom(std::min(Box.h, spacing::XS), &Box, nullptr);
	CUIRect Secondary, Primary;
	Footer.VSplitMid(&Secondary, &Primary, std::min(spacing::SM, Footer.w * 0.05f));

	auto It = std::find_if(Export.m_Plan.m_vTargets.begin(), Export.m_Plan.m_vTargets.end(), [](const STarget &Target) { return Target.m_Ask; });
	const bool HasConflicts = It != Export.m_Plan.m_vTargets.end();
	const bool CanStart = Settings && Export.m_Plan.m_Error == EPlanError::NONE && !Export.m_Plan.m_vTargets.empty();
	bool SecondaryPressed = false;
	bool PrimaryPressed = false;
	const char *pPrimary = Done ? Localize("Close") : CancelPrompt   ? Localize("Cancel export") :
						  Review && HasConflicts ? Localize("Overwrite") :
						  Busy                   ? Localize("Cancel export") :
						  HasConflicts           ? Localize("Review existing files") :
									   Localize("Start export");
	const char *pSecondary = Review && HasConflicts ? Localize("Skip") : CancelPrompt ? Localize("Continue export") :
											    Localize("Cancel");

	const auto FooterButton = [&](CButtonContainer *pId, const char *pLabel, int Checked, const CUIRect &Rect) {
		return DoButton_Menu(pId, pLabel, Checked, &Rect, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL,
			radius::BASE, 0.0f, color::NEUTRAL_WHITE.WithAlpha(0.5f), nullptr, Metrics.m_BodySize);
	};
	static CButtonContainer s_Primary, s_Secondary;
	if(Done)
	{
		CUIRect Videos, Replays;
		Secondary.VSplitMid(&Videos, &Replays, std::min(spacing::XS, Secondary.w * 0.1f));
		static CButtonContainer s_Videos, s_Replays;
		const auto &vResults = Export.m_Queue.Results();
		const auto HasOutput = [&](const std::string &Directory) {
			return std::any_of(vResults.begin(), vResults.end(), [&](const SResult &Result) {
				return (Result.m_Result == EResult::SAVED || Result.m_Result == EResult::CAMERA_FAILED) &&
				       Result.m_Path.rfind(Directory + "/", 0) == 0;
			});
		};
		const bool VideoOutput = HasOutput(Export.m_Options.m_VideoDirectory);
		const bool DemoOutput = HasOutput(Export.m_Options.m_DemoDirectory);
		if(FooterButton(&s_Videos, Localize("Videos directory"), VideoOutput ? 0 : -1, Videos) && VideoOutput)
			Client()->ViewFile(Export.m_Options.m_VideoDirectory.c_str());
		if(FooterButton(&s_Replays, Localize("Demos directory"), DemoOutput ? 0 : -1, Replays) && DemoOutput)
			Client()->ViewFile(Export.m_Options.m_DemoDirectory.c_str());
	}
	else if(!Busy || CancelPrompt)
		SecondaryPressed = FooterButton(&s_Secondary, pSecondary, 0, Secondary) != 0;

	const bool PrimaryEnabled = Done || CancelPrompt || (Busy && !Export.m_CancelRequested) || Review || CanStart;
	PrimaryPressed = DoButton_Menu(&s_Primary, pPrimary, PrimaryEnabled ? 0 : -1, &Primary, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL,
				 radius::BASE, 0.0f, Ui()->QmControlTheme().m_Accent, nullptr, Metrics.m_BodySize) &&
			 PrimaryEnabled;

	if(Settings || Done)
	{
		Export.m_Scroll.Begin(&Box);
		CUIRect Content{Box.x, Box.y, Box.w, 0.0f};
		const float ContentTop = Content.y;
		if(Settings)
			RenderDemoExportOptions(Content);
		else
			RenderDemoExportSummary(Content);
		Export.m_Scroll.AddRect({Box.x, ContentTop, Box.w, std::max(0.0f, Content.y - ContentTop - spacing::XS)});
		Export.m_Scroll.End();
	}
	else if(Review && HasConflicts)
	{
		const int Remaining = static_cast<int>(std::count_if(It, Export.m_Plan.m_vTargets.end(), [](const STarget &Target) { return Target.m_Ask; }));
		char aMessage[160];
		str_format(aMessage, sizeof(aMessage), Localize("%d files still need a decision."), Remaining);
		ExportLabel(*Ui(), ExportRow(Box), aMessage, Metrics.m_BodySize);
		ExportLabel(*Ui(), ExportRow(Box), fs_filename(It->m_Path.c_str()), Metrics.m_BodySize);
	}
	else if(CancelPrompt)
		ExportLabel(*Ui(), ExportRow(Box), Localize("Completed files will stay on disk."), Metrics.m_BodySize);
	else if(Busy)
	{
		const auto &Queue = Export.m_Queue;
		const auto vNext = Queue.Next();
		char aProgress[128];
		str_format(aProgress, sizeof(aProgress), Localize("%d of %d outputs processed"), static_cast<int>(Queue.Results().size()), static_cast<int>(Queue.Total()));
		ExportLabel(*Ui(), ExportRow(Box), aProgress, Metrics.m_BodySize);
		const char *pPhase = Export.m_CancelRequested ? Localize("Finishing cancellation") : Localize("Writing replay files");
#if defined(CONF_VIDEORECORDER)
		if(!Export.m_CancelRequested && !vNext.empty() && vNext.front().m_Type == EType::VIDEO)
			pPhase = Client()->VideoExportConcatPending() ? Localize("Publishing video") : Localize("Preparing video segment");
#endif
		ExportLabel(*Ui(), ExportRow(Box), pPhase, font::SMALL);
		if(!vNext.empty())
			ExportLabel(*Ui(), ExportRow(Box), fs_filename(vNext.front().m_Path.c_str()), font::SMALL);
		if(Queue.Total() > 0)
		{
			const CUIRect Progress = ExportRow(Box, spacing::SM);
			float Fraction = static_cast<float>(Queue.Results().size()) / Queue.Total();
#if defined(CONF_VIDEORECORDER)
			if(Export.m_StartedVideo)
				Fraction += static_cast<float>(vNext.size()) / Queue.Total() * Client()->ClipVideoProgress() / 100.0f;
#endif
			Ui()->RenderProgressBar(Progress, std::clamp(Fraction, 0.0f, 1.0f));
		}
	}
	Ui()->ClipDisable();

	if(Ui()->IsPopupOpen() || Ui()->RenderOnly())
		return;
	const bool Escape = Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE);
	if(Done)
	{
		if(PrimaryPressed || Escape || Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER))
			CloseDemoExport();
	}
	else if(Busy)
	{
		if(CancelPrompt && PrimaryPressed)
		{
			Export.m_CancelRequested = true;
			Export.m_CancelPrompt = false;
		}
		else if(CancelPrompt && (Escape || SecondaryPressed))
		{
			Export.m_CancelPrompt = false;
			// 本帧已经绘制确认界面，下一次更新才恢复抓帧。
			Export.m_ResumeRequested = true;
		}
		else if(PrimaryPressed || Escape)
			PromptCancelDemoExport();
	}
	else if(Review)
	{
		if(Escape)
		{
			Export.m_ConfirmOverwrite = false;
			RebuildDemoExportPlan();
		}
		else if(HasConflicts && (PrimaryPressed || SecondaryPressed))
		{
			It->m_Ask = false;
			It->m_Skip = SecondaryPressed;
			It->m_Replace = PrimaryPressed;
			if(std::none_of(Export.m_Plan.m_vTargets.begin(), Export.m_Plan.m_vTargets.end(), [](const STarget &Target) { return Target.m_Ask; }))
				StartDemoExportQueue();
		}
		else if(PrimaryPressed && !HasConflicts)
			StartDemoExportQueue();
	}
	else if(Escape || SecondaryPressed)
		CloseDemoExport();
	else if(PrimaryPressed)
	{
		RebuildDemoExportPlan();
		if(std::any_of(Export.m_Plan.m_vTargets.begin(), Export.m_Plan.m_vTargets.end(), [](const STarget &Target) { return Target.m_Ask; }))
			Export.m_ConfirmOverwrite = true;
		else
			StartDemoExportQueue();
	}
}

void CMenus::RenderDemoExportOptions(CUIRect &View)
{
	using namespace ui_token;
	auto &Export = m_DemoExport;
	const auto Metrics = ResolveSettingsContentMetrics(View.w);
	const auto OptionsButton = [&](CButtonContainer *pId, const char *pLabel, int Checked, const CUIRect &Rect) {
		return DoButton_Menu(pId, pLabel, Checked, &Rect, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL,
			radius::BASE, 0.0f, color::NEUTRAL_WHITE.WithAlpha(0.5f), nullptr, Metrics.m_BodySize);
	};
	auto &Options = Export.m_Options;
	const bool Batch = Export.m_vSources.size() > 1;
	const auto &vClips = Export.m_vSources.front().m_vClips;
	const bool HasClips = !vClips.empty();
	int EnabledClips = 0;
	int Drafts = 0;
	int64_t Ticks = 0;
	for(const auto &Clip : vClips)
	{
		if(Clip.m_Enabled)
		{
			++EnabledClips;
			if(Clip.Complete())
				Ticks += Clip.m_EndTick - Clip.m_StartTick;
			else
				++Drafts;
		}
	}
	char aSummary[160];
	if(Batch)
		str_format(aSummary, sizeof(aSummary), Localize("Batch export of %d replays"), static_cast<int>(Export.m_vSources.size()));
	else if(HasClips)
	{
		char aTime[32];
		QmDemoClipTime(Ticks, Client()->GameTickSpeed(), aTime, sizeof(aTime));
		str_format(aSummary, sizeof(aSummary), Localize("%d enabled clips · %s"), EnabledClips, aTime);
	}
	else
		str_format(aSummary, sizeof(aSummary), Localize("Full replay: %s"), Export.m_vSources.front().m_Name.c_str());

	static CButtonContainer s_Details, s_Complete;
	CUIRect Summary = ExportRow(View);
	if(OptionsButton(&s_Details, aSummary, Export.m_Details, Summary))
		Export.m_Details = !Export.m_Details;
	if(Export.m_Details)
	{
		if(HasClips)
		{
			for(const auto &Clip : vClips)
			{
				if(!Clip.m_Enabled)
					continue;
				char aName[qm_demo_clips::MAX_NAME_BYTES], aStart[32], aEnd[32], aLabel[192];
				QmDemoClipName(Clip, aName, sizeof(aName));
				if(Clip.Complete())
				{
					QmDemoClipTime(Clip.m_StartTick - m_DemoWorkbench.m_Clips.First(), Client()->GameTickSpeed(), aStart, sizeof(aStart));
					QmDemoClipTime(Clip.m_EndTick - m_DemoWorkbench.m_Clips.First(), Client()->GameTickSpeed(), aEnd, sizeof(aEnd));
					str_format(aLabel, sizeof(aLabel), "%s  %s–%s", aName, aStart, aEnd);
				}
				else
					str_format(aLabel, sizeof(aLabel), Localize("%s (draft)"), aName);
				ExportLabel(*Ui(), ExportRow(View), aLabel, font::SMALL);
			}
		}
		else
		{
			for(const auto &Source : Export.m_vSources)
				ExportLabel(*Ui(), ExportRow(View), Source.m_Name.c_str(), font::SMALL);
		}
	}

	bool PlanChanged = false;
	if(Drafts > 0)
	{
		const CUIRect Row = ExportRow(View);
		if(OptionsButton(&s_Complete, Localize("Fill missing points from replay bounds"), 0, Row) && m_DemoWorkbench.m_Clips.CompleteDrafts())
		{
			Export.m_vSources.front().m_vClips = m_DemoWorkbench.m_Clips.Clips();
			PlanChanged = true;
		}
	}

#if defined(CONF_VIDEORECORDER)
	if(!Export.m_Online)
	{
		static CButtonContainer s_aTypes[2];
		const char *apTypes[] = {Localize("Video (MP4 / MOV / MKV)"), Localize("Replay (.demo)")};
		const auto Type = static_cast<EType>(DoSegmentedChoice(s_aTypes, apTypes, 2, static_cast<int>(Options.m_Type), ExportRow(View), radius::BASE, nullptr, Metrics.m_BodySize));
		PlanChanged |= Type != Options.m_Type;
		Options.m_Type = Type;
	}
#endif
	if(EnabledClips > 1)
	{
		static CButtonContainer s_aModes[2];
		const char *apModes[] = {Localize("Merge into one file"), Localize("Export clips separately")};
		const bool Separate = DoSegmentedChoice(s_aModes, apModes, 2, Options.m_Separate, ExportRow(View), radius::BASE, nullptr, Metrics.m_BodySize) != 0;
		PlanChanged |= Separate != Options.m_Separate;
		Options.m_Separate = Separate;
	}
	if(Options.m_Separate && HasClips)
	{
		const CUIRect Names = ExportRow(View);
		if(DoButton_CheckBox(&Options.m_UseClipNames, Localize("Use custom clip names"), Options.m_UseClipNames, &Names, Metrics.m_BodySize))
		{
			Options.m_UseClipNames = !Options.m_UseClipNames;
			PlanChanged = true;
		}
	}
	if(Options.m_Type == EType::VIDEO && HasClips)
	{
		const CUIRect Companion = ExportRow(View);
		if(DoButton_CheckBox(&Options.m_SaveDemo, Localize("Also save the cut replay (.demo)"), Options.m_SaveDemo, &Companion, Metrics.m_BodySize))
		{
			Options.m_SaveDemo = !Options.m_SaveDemo;
			PlanChanged = true;
		}
	}

	CUIRect NameLabel, NameField;
	ExportRow(View).VSplitMid(&NameLabel, &NameField, std::min(spacing::SM, View.w * 0.10f));
	const char *pNameLabel = Batch || Options.m_Separate ? Localize("File name prefix") : Localize("File name");
	ExportLabel(*Ui(), NameLabel, pNameLabel, Metrics.m_BodySize);
	ui_widget::SInputFieldOptions NameOptions;
	NameOptions.m_pPlaceholder = pNameLabel;
	NameOptions.m_FontSize = Metrics.m_BodySize;
	PlanChanged |= ui_widget::InputField(ui_widget::ControlContext(Ui()), &Export.m_Name, NameField, NameOptions).m_Changed;

	static CUi::SDropDownState s_Conflict;
	const char *apConflicts[] = {Localize("Auto-number"), Localize("Overwrite all"), Localize("Skip existing files"), Localize("Ask for each file")};
	CUIRect ConflictLabel, Conflict;
	ExportRow(View).VSplitMid(&ConflictLabel, &Conflict, std::min(spacing::SM, View.w * 0.10f));
	ExportLabel(*Ui(), ConflictLabel, Localize("If the output exists"), Metrics.m_BodySize);
	CUi::SDropDownProperties ConflictProps;
	ConflictProps.m_FontSize = Metrics.m_BodySize;
	const auto Strategy = static_cast<EConflict>(Ui()->DoDropDown(&Conflict, static_cast<int>(Options.m_Conflict), apConflicts, std::size(apConflicts), s_Conflict, ConflictProps));
	PlanChanged |= Strategy != Options.m_Conflict;
	Options.m_Conflict = Strategy;

	if(PlanChanged)
		RebuildDemoExportPlan();
	if(Export.m_Plan.m_Error != EPlanError::NONE)
		ExportLabel(*Ui(), ExportRow(View), PlanError(Export.m_Plan.m_Error), font::SMALL);
	else
	{
		const auto &vTargets = Export.m_Plan.m_vTargets;
		for(size_t i = 0; i < vTargets.size() && (Export.m_Details || i < 2); ++i)
			ExportLabel(*Ui(), ExportRow(View, font::BODY + spacing::XS), fs_filename(vTargets[i].m_Path.c_str()), font::SMALL);
		if(!Export.m_Details && vTargets.size() > 2)
		{
			char aMore[80];
			str_format(aMore, sizeof(aMore), Localize("%d more outputs"), static_cast<int>(vTargets.size() - 2));
			ExportLabel(*Ui(), ExportRow(View, font::BODY + spacing::XS), aMore, font::SMALL);
		}
	}

	if(Options.m_Type == EType::DEMO || (HasClips && Options.m_SaveDemo))
	{
		const CUIRect Chat = ExportRow(View);
		if(DoButton_CheckBox(&Export.m_RemoveChat, Localize("Remove chat"), Export.m_RemoveChat, &Chat, Metrics.m_BodySize))
			Export.m_RemoveChat = !Export.m_RemoveChat;
		if(!Export.m_Online)
		{
			const CUIRect Camera = ExportRow(View);
			if(DoButton_CheckBox(&Export.m_ExportCamera, Localize("Export camera path"), Export.m_ExportCamera, &Camera, Metrics.m_BodySize))
				Export.m_ExportCamera = !Export.m_ExportCamera;
		}
	}

#if defined(CONF_VIDEORECORDER)
	if(Options.m_Type == EType::VIDEO)
	{
		const CUIRect Common = ExportRow(View, qm_demo_ui::VIDEO_FORMAT_COMMON_HEIGHT);
		RenderDemoExportSettings(Common, false);
		RenderDemoPlaybackSettings(ExportRow(View, qm_demo_ui::PLAYBACK_GROUP_HEIGHT));
		static CButtonContainer s_Display, s_Advanced;
		const CUIRect Display = ExportRow(View);
		if(OptionsButton(&s_Display, Localize("Demo display"), Export.m_Display, Display))
			Export.m_Display = !Export.m_Display;
		if(Export.m_Display)
			RenderDemoDisplaySettings(ExportRow(View, qm_demo_ui::DISPLAY_GROUP_HEIGHT), !Ui()->IsPopupOpen(), false, &Export.m_VideoOptions);

		const CUIRect Advanced = ExportRow(View);
		if(OptionsButton(&s_Advanced, Localize("Advanced encoding and segmentation"), Export.m_Advanced, Advanced))
			Export.m_Advanced = !Export.m_Advanced;
		if(Export.m_Advanced)
		{
			RenderDemoExportSettings(ExportRow(View, qm_demo_ui::VIDEO_FORMAT_ADVANCED_HEIGHT), true);
			RenderDemoEncodeSettings(ExportRow(View, qm_demo_ui::ENCODE_HEIGHT));
		}
		if(Options.m_Container != m_DemoRenderContainer.GetString())
			RebuildDemoExportPlan();
		if(Client()->State() == IClient::STATE_ONLINE)
			ExportLabel(*Ui(), ExportRow(View), Localize("You will be disconnected from the server."), font::SMALL);
	}
#endif
}

void CMenus::RenderDemoExportSummary(CUIRect &View)
{
	using namespace ui_token;
	const auto Metrics = ResolveSettingsContentMetrics(View.w);
	const auto &vResults = m_DemoExport.m_Queue.Results();
	int Saved = 0;
	int Failed = 0;
	int NotWritten = 0;
	for(const auto &Result : vResults)
	{
		if(Result.m_Result == EResult::SAVED)
			++Saved;
		else if(Result.m_Result == EResult::FAILED || Result.m_Result == EResult::CAMERA_FAILED)
			++Failed;
		else
			++NotWritten;
	}

	char aSummary[128];
	str_format(aSummary, sizeof(aSummary), Localize("%d saved · %d failed · %d skipped or canceled"), Saved, Failed, NotWritten);
	ExportLabel(*Ui(), ExportRow(View), aSummary, Metrics.m_HeadlineSize);
	for(const auto &Result : vResults)
	{
		CUIRect Row = ExportRow(View);
		CUIRect State;
		Row.VSplitRight(Row.w * 0.42f, &Row, &State);
		ExportLabel(*Ui(), Row, fs_filename(Result.m_Path.c_str()), Metrics.m_BodySize);
		ExportLabel(*Ui(), State, ExportResult(Result.m_Result), font::SMALL);
		if(!Result.m_Error.empty())
			ExportLabel(*Ui(), ExportRow(View, font::BODY + spacing::XS), Result.m_Error.c_str(), font::SMALL);
	}
}
