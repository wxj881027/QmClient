#include "QmDemoExport.h"

#include "QmAnimResolve.h"
#include "SettingsPageLayout.h"
#include "UiButtons.h"
#include "UiForms.h"

#include <base/fs.h>
#include <base/time.h>

#include <engine/shared/config.h>
#include <engine/shared/video.h>

#include <game/client/components/menus.h>
#include <game/client/components/qmclient/demo_ui.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/localization.h>

#include <algorithm>

namespace
{
	using namespace qm_demo_export;
	using namespace ui_token;

	CUIRect ExportRow(CUIRect &View, float Height = settings::ROW_HEIGHT)
	{
		const CUIRect Rect{View.x, View.y, View.w, Height};
		View.y += Height + settings::ROW_GAP;
		View.h -= Height + settings::ROW_GAP;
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
	// 弹窗布局使用带安全边距的 Screen，但遮罩必须铺满整个窗口，不能跟着四边内缩。
	const CUIRect FullScreen = *Ui()->Screen();
	FullScreen.Draw(color::SURFACE_OVERLAY, IGraphics::CORNER_NONE, 0.0f);
	RenderDemoCard(Box, true);
	AddMenuHitRegion(Box);
	const auto OuterMetrics = ResolveSettingsContentMetrics(std::max(0.0f, Box.w - 2.0f * settings::CARD_PADDING));
	const float OuterPadding = std::min({settings::CARD_PADDING * OuterMetrics.m_UiScale, Box.w * 0.2f, Box.h * 0.2f});
	Box.Margin(OuterPadding, &Box);
	const auto Metrics = ResolveSettingsContentMetrics(Box.w);
	Ui()->ClipEnable(&Box);
	CUIRect Title;
	Box.HSplitTop(std::min(Metrics.m_LineHeight, Box.h * 0.25f), &Title, &Box);
	Box.HSplitTop(std::min(Metrics.m_LineSpacing, Box.h * 0.1f), nullptr, &Box);
	const char *pTitle = Done ? Localize("Export results") : CancelPrompt ? Localize("Cancel replay export?") :
							 Review               ? Localize("Review existing files") :
							 Busy                 ? Localize("Export in progress") :
										Localize("Export replay");
	ExportLabel(*Ui(), Title, pTitle, Metrics.m_HeadlineSize);

	CUIRect Footer;
	Box.HSplitBottom(std::min(Box.h * 0.45f, Metrics.m_ButtonHeight), &Box, &Footer);
	Box.HSplitBottom(std::min(Box.h, Metrics.m_LineSpacing), &Box, nullptr);
	CUIRect Secondary, Primary;
	Footer.VSplitMid(&Secondary, &Primary, std::min(Metrics.m_LineSpacing, Footer.w * 0.05f));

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

	IUiContext FooterCtx = ui_widget::ControlContext(Ui());
	FooterCtx.m_UiScale = Metrics.m_UiScale;
	const auto FooterButton = [&](CButtonContainer *pId, const char *pLabel, int Checked, const CUIRect &Rect) {
		return ui_widget::SecondaryButton(FooterCtx, pId, pLabel, Rect, Checked < 0);
	};
	static CButtonContainer s_Primary, s_Secondary;
	if(Done)
	{
		CUIRect Videos, Replays;
		Secondary.VSplitMid(&Videos, &Replays, std::min(Metrics.m_LineSpacing, Secondary.w * 0.1f));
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
	PrimaryPressed = ui_widget::PrimaryButton(FooterCtx, &s_Primary, pPrimary, Primary, !PrimaryEnabled) && PrimaryEnabled;

	int PreviewIndex = -1;
	int DeleteIndex = -1;
	if(Settings || Done)
	{
		// 导出弹窗是整面板级滚动面：沿用设置页的滚轮步进倍率与滚动条样式，
		// 不再落回 CScrollRegion 默认的 1/12 档位（展开子分组后滚轮慢到几乎不动）。
		CScrollRegionParams ScrollParams = QmScrollRegionParamsForSize(EQmScrollSize::MEDIUM, Metrics.m_UiScale);
		ScrollParams.m_ScrollbarAlwaysReserved = true;
		Export.m_Scroll.Begin(&Box, &ScrollParams);
		CUIRect Content{Box.x, Box.y, Box.w, 0.0f};
		const float ContentTop = Content.y;
		if(Settings)
		{
			if(Export.m_FromPlayer)
				RenderDemoExportCuts(Content, PreviewIndex, DeleteIndex);
			RenderDemoExportOptions(Content);
		}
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
	else if(PreviewIndex >= 0)
	{
		const auto &Clip = Export.m_vSources.front().m_vClips[PreviewIndex];
		auto &Cuts = m_DemoCuts.m_Selection;
		Cuts.SetPoint(true, Clip.m_StartTick);
		Cuts.SetPoint(false, Clip.m_EndTick);
		CloseDemoExport(false);
		PreviewDemoCut();
	}
	else if(DeleteIndex >= 0)
	{
		// 滚动区域结束后再换掉导出快照，避免绘制中途使行按钮失效。
		auto &Cuts = m_DemoCuts.m_Selection;
		Cuts.Remove(DeleteIndex);
		Ui()->SetActiveItem(nullptr);
		if(Cuts.Added().empty())
		{
			CloseDemoExport();
			return;
		}
		Export.m_vSources.front().m_vClips = Cuts.ExportClips();
		if(Cuts.Added().size() == 1)
			Export.m_Options.m_Separate = false;
		RebuildDemoExportPlan();
	}
	else if(PrimaryPressed)
	{
		RebuildDemoExportPlan();
		if(std::any_of(Export.m_Plan.m_vTargets.begin(), Export.m_Plan.m_vTargets.end(), [](const STarget &Target) { return Target.m_Ask; }))
			Export.m_ConfirmOverwrite = true;
		else
			StartDemoExportQueue();
	}
}

void CMenus::RenderDemoExportCuts(CUIRect &View, int &PreviewIndex, int &DeleteIndex)
{
	const auto &Export = m_DemoExport;
	const auto &vClips = Export.m_vSources.front().m_vClips;
	if(vClips.empty() || (Export.m_Online && (!GameClient()->ReplaySessionStatus().ViewMode() || GameClient()->m_RankGhost.ViewGeneration() != Export.m_OnlineGeneration)))
		return;
	const bool Added = !m_DemoCuts.m_Selection.Added().empty();
	const auto Metrics = ResolveSettingsContentMetrics(View.w);
	const auto Context = SettingsUiContext("demo_export_cuts", Metrics.m_UiScale);
	const int First = PlaybackPlayer()->BaseInfo()->m_FirstTick;
	for(size_t i = 0; i < vClips.size(); ++i)
	{
		CUIRect Row = ExportRow(View, Metrics.m_LineHeight);
		if(Export.m_Scroll.RectClipped(Row))
			continue;
		const auto &Clip = vClips[i];
		if(Added)
		{
			CUIRect Preview, Delete;
			const float Width = std::min(Row.h, Row.w * 0.25f);
			Row.VSplitRight(Width, &Row, &Delete);
			Row.VSplitRight(Width, &Row, &Preview);
			if(ui_widget::DoListRowAction(Context, &Clip.m_StartTick, EQmIcon::PLAY, FontIcons::FONT_ICON_PLAY, Preview, Metrics.m_BodySize))
				PreviewIndex = static_cast<int>(i);
			if(ui_widget::DoListRowAction(Context, &Clip.m_EndTick, EQmIcon::CLOSE, FontIcons::FONT_ICON_XMARK, Delete, Metrics.m_BodySize))
				DeleteIndex = static_cast<int>(i);
		}
		char aBegin[32], aEnd[32], aLabel[96];
		str_time(qm_demo_clips::ToCentiseconds(Clip.m_StartTick - First, Client()->GameTickSpeed()), TIME_HOURS_CENTISECS, aBegin, sizeof(aBegin));
		str_time(qm_demo_clips::ToCentiseconds(Clip.m_EndTick - First, Client()->GameTickSpeed()), TIME_HOURS_CENTISECS, aEnd, sizeof(aEnd));
		str_format(aLabel, sizeof(aLabel), "#%d  %s – %s", static_cast<int>(i + 1), aBegin, aEnd);
		ExportLabel(*Ui(), Row, aLabel, Metrics.m_BodySize);
	}
}

void CMenus::RenderDemoExportOptions(CUIRect &View)
{
	using namespace ui_token;
	auto &Export = m_DemoExport;
	const auto Metrics = ResolveSettingsContentMetrics(View.w);
#if defined(CONF_VIDEORECORDER)
	const auto ResolveExportExpandProgress = [&](const char *pKey, bool Expanded) {
		float Progress = Expanded ? 1.0f : 0.0f;
		if(g_Config.m_QmUiMotionLevel > 0)
		{
			CUiV2AnimationRuntime *pAnimRuntime = &GameClient()->UiRuntimeV2()->AnimRuntime();
			const uint64_t AnimKey = str_quickhash(pKey);
			if(Ui()->AnimationsBlocked())
				Progress = pAnimRuntime->GetValue(AnimKey, EUiAnimProperty::SCALE, Progress);
			else
				Progress = ResolveUiAnimSpringValue(*pAnimRuntime, AnimKey, EUiAnimProperty::SCALE, Progress, ui_token::motion::CARD_LAYOUT_SPRING, 2);
			Progress = std::clamp(Progress, 0.0f, 1.0f);
		}
		return Progress;
	};
	const auto OptionsButton = [&](CButtonContainer *pId, const char *pLabel, int Checked, const CUIRect &Rect) {
		return DoButton_Menu(pId, pLabel, Checked, &Rect, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL,
			radius::BASE, 0.0f, color::NEUTRAL_WHITE, nullptr, Metrics.m_BodySize);
	};
#endif
	auto &Options = Export.m_Options;
	const bool Batch = Export.m_vSources.size() > 1;
	const auto &vClips = Export.m_vSources.front().m_vClips;
	const bool HasClips = !vClips.empty();
	const auto Row = [&](float Height = -1.0f) {
		const float RowHeight = Height >= 0.0f ? Height : Metrics.m_LineHeight;
		const CUIRect Rect{View.x, View.y, View.w, RowHeight};
		View.y += RowHeight + Metrics.m_LineSpacing;
		View.h -= RowHeight + Metrics.m_LineSpacing;
		return Rect;
	};
	IUiContext ToggleCtx = SettingsUiContext("demo_export_toggle", Metrics.m_UiScale);
	const auto ToggleRow = [&](const CUIRect &Rect, const void *pId, const char *pText, bool *pValue) {
		const auto Layout = ui_widget::ResolveBooleanControlLayout(Rect, true, Metrics.m_BodySize);
		SLabelProperties LabelProps;
		LabelProps.m_MaxWidth = std::max(0.0f, Layout.m_LabelRect.w);
		LabelProps.m_EllipsisAtEnd = true;
		Ui()->DoLabel(&Layout.m_LabelRect, pText, Metrics.m_BodySize, TEXTALIGN_ML, LabelProps);
		bool Value = *pValue;
		if(ui_widget::ToggleInput(ToggleCtx, pId, &Value, Layout.m_ControlRect, Rect, true).m_Changed)
			*pValue = Value;
		ui_widget::DrawToggle(ToggleCtx, pId, Value, Layout.m_ControlRect, true, true, &Rect);
	};
	bool PlanChanged = false;
#if defined(CONF_VIDEORECORDER)
	if(!Export.m_Online)
	{
		static CButtonContainer s_aTypes[2];
		const char *apTypes[] = {Localize("Video (MP4 / MOV / MKV)"), Localize("Replay (.demo)")};
		const CUIRect TypeRow = Row();
		const auto Type = static_cast<EType>(DoSegmentedChoice(s_aTypes, apTypes, 2, static_cast<int>(Options.m_Type), TypeRow, radius::BASE, nullptr, Metrics.m_BodySize));
		PlanChanged |= Type != Options.m_Type;
		Options.m_Type = Type;
	}
#endif
	if(vClips.size() > 1)
	{
		static CButtonContainer s_aModes[2];
		const char *apModes[] = {Localize("Merge into one file"), Localize("Export clips separately")};
		const CUIRect ModeRow = Row();
		const bool Separate = DoSegmentedChoice(s_aModes, apModes, 2, Options.m_Separate, ModeRow, radius::BASE, nullptr, Metrics.m_BodySize) != 0;
		PlanChanged |= Separate != Options.m_Separate;
		Options.m_Separate = Separate;
	}
	if(Options.m_Type == EType::VIDEO && HasClips)
	{
		const CUIRect Companion = Row();
		const bool OldValue = Options.m_SaveDemo;
		ToggleRow(Companion, &Options.m_SaveDemo, Localize("Also save the cut replay (.demo)"), &Options.m_SaveDemo);
		PlanChanged |= OldValue != Options.m_SaveDemo;
	}

	CUIRect NameLabel, NameField;
	CUIRect NameRow = Row();
	NameRow.VSplitMid(&NameLabel, &NameField, std::min(Metrics.m_LineSpacing, View.w * 0.10f));
	const char *pNameLabel = Batch || Options.m_Separate ? Localize("File name prefix") : Localize("File name");
	ExportLabel(*Ui(), NameLabel, pNameLabel, Metrics.m_BodySize);
	ui_widget::SInputFieldOptions NameOptions;
	NameOptions.m_pPlaceholder = pNameLabel;
	NameOptions.m_FontSize = Metrics.m_BodySize;
	PlanChanged |= ui_widget::InputField(ui_widget::ControlContext(Ui()), &Export.m_Name, NameField, NameOptions).m_Changed;

	static CUi::SDropDownState s_Conflict;
	const char *apConflicts[] = {Localize("Auto-number"), Localize("Overwrite all"), Localize("Skip existing files"), Localize("Ask for each file")};
	CUIRect ConflictLabel, Conflict;
	CUIRect ConflictRow = Row();
	ConflictRow.VSplitMid(&ConflictLabel, &Conflict, std::min(Metrics.m_LineSpacing, View.w * 0.10f));
	ExportLabel(*Ui(), ConflictLabel, Localize("If the output exists"), Metrics.m_BodySize);
	CUi::SDropDownProperties ConflictProps;
	ConflictProps.m_FontSize = Metrics.m_BodySize;
	const auto Strategy = static_cast<EConflict>(Ui()->DoDropDown(&Conflict, static_cast<int>(Options.m_Conflict), apConflicts, std::size(apConflicts), s_Conflict, ConflictProps));
	PlanChanged |= Strategy != Options.m_Conflict;
	Options.m_Conflict = Strategy;

	if(PlanChanged)
		RebuildDemoExportPlan();
	if(Export.m_Plan.m_Error != EPlanError::NONE)
		ExportLabel(*Ui(), Row(), PlanError(Export.m_Plan.m_Error), font::SMALL);
	else
	{
		const auto &vTargets = Export.m_Plan.m_vTargets;
		for(size_t i = 0; i < vTargets.size() && i < 2; ++i)
			ExportLabel(*Ui(), Row(Metrics.m_SmallSize + spacing::XS), fs_filename(vTargets[i].m_Path.c_str()), font::SMALL);
		if(vTargets.size() > 2)
		{
			char aMore[80];
			str_format(aMore, sizeof(aMore), Localize("%d more outputs"), static_cast<int>(vTargets.size() - 2));
			ExportLabel(*Ui(), Row(Metrics.m_SmallSize + spacing::XS), aMore, font::SMALL);
		}
	}

	if(Options.m_Type == EType::DEMO || (HasClips && Options.m_SaveDemo))
	{
		const CUIRect Chat = Row();
		ToggleRow(Chat, &Export.m_RemoveChat, Localize("Remove chat"), &Export.m_RemoveChat);
		if(!Export.m_Online)
		{
			const CUIRect Camera = Row();
			ToggleRow(Camera, &Export.m_ExportCamera, Localize("Export camera path"), &Export.m_ExportCamera);
		}
	}

#if defined(CONF_VIDEORECORDER)
	if(Options.m_Type == EType::VIDEO)
	{
		const CUIRect Common = Row(qm_demo_ui::VideoFormatCommonHeight(Metrics));
		RenderDemoExportSettings(Common, false);
		RenderDemoPlaybackSettings(Row(qm_demo_ui::PlaybackGroupHeight(Metrics)));
		static CButtonContainer s_Display, s_Advanced;
		const CUIRect VideoOptionsRow = Row();
		CUIRect Display, Advanced;
		VideoOptionsRow.VSplitMid(&Display, &Advanced, std::min(Metrics.m_LineSpacing, VideoOptionsRow.w * 0.1f));
		if(OptionsButton(&s_Display, Localize("Demo display"), Export.m_Display, Display))
			Export.m_Display = !Export.m_Display;
		if(OptionsButton(&s_Advanced, Localize("Advanced encoding and segmentation"), Export.m_Advanced, Advanced))
			Export.m_Advanced = !Export.m_Advanced;
		const float DisplayProgress = ResolveExportExpandProgress("demo-export-display-expand", Export.m_Display);
		if(Export.m_Display || DisplayProgress > 0.001f)
		{
			const float FullHeight = qm_demo_ui::DisplayGroupHeight(Metrics);
			const CUIRect Slot = Row(FullHeight * DisplayProgress);
			if(DisplayProgress > 0.001f)
			{
				CUIRect Full = Slot;
				Full.h = FullHeight;
				Ui()->ClipEnable(&Slot);
				RenderDemoDisplaySettings(Full, !Ui()->IsPopupOpen() && DisplayProgress > 0.999f, false, &Export.m_VideoOptions);
				Ui()->ClipDisable();
			}
		}
		const float AdvancedProgress = ResolveExportExpandProgress("demo-export-advanced-expand", Export.m_Advanced);
		if(Export.m_Advanced || AdvancedProgress > 0.001f)
		{
			const float FormatHeight = qm_demo_ui::VideoFormatAdvancedHeight(Metrics);
			const float EncodeHeight = qm_demo_ui::EncodeGroupHeight(Metrics);
			const float GroupGap = Metrics.m_LineSpacing;
			const float FullHeight = FormatHeight + GroupGap + EncodeHeight;
			const CUIRect Slot = Row(FullHeight * AdvancedProgress);
			if(AdvancedProgress > 0.001f)
			{
				CUIRect FormatCard = Slot;
				FormatCard.h = FormatHeight;
				CUIRect EncodeCard = Slot;
				EncodeCard.y = Slot.y + FormatHeight + GroupGap;
				EncodeCard.h = EncodeHeight;
				Ui()->ClipEnable(&Slot);
				RenderDemoExportSettings(FormatCard, true);
				RenderDemoEncodeSettings(EncodeCard);
				Ui()->ClipDisable();
			}
		}
		if(Options.m_Container != m_DemoRenderContainer.GetString())
			RebuildDemoExportPlan();
		if(Client()->State() == IClient::STATE_ONLINE)
			ExportLabel(*Ui(), Row(), Localize("You will be disconnected from the server."), font::SMALL);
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
