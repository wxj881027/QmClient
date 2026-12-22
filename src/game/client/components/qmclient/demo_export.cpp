#include "demo_render_queue.h"
#include "media_paths.h"

#include <base/fs.h>
#include <base/fs_path.h>
#include <base/time.h>

#include <engine/client/demoedit.h>
#include <engine/shared/config.h>
#include <engine/shared/video.h>
#include <engine/storage.h>
#if defined(CONF_VIDEORECORDER)
#include <engine/client/video_export.h>
#endif

#include <game/client/QmUi/QmToast.h>
#include <game/client/components/menus.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

#include <algorithm>
#include <filesystem>
#include <utility>

namespace
{
	using namespace qm_demo_export;

#if defined(CONF_VIDEORECORDER)
	void RestoreDemoView(CGameClient &Game, const SQmDemoExport &Export)
	{
		Game.m_DemoSpecId = Export.m_SpectatorId;
		Game.m_MultiView.RestoreDemoSelection(Export.m_MultiView, Export.m_View.m_Center);
		Game.m_Camera.SetDemoView(Export.m_View.m_Center, Export.m_View.m_Zoom);
		if(Export.m_SpectatorId == SPEC_FREEVIEW && !Export.m_MultiView.m_Active)
			Game.m_Camera.SetViewWorld(Export.m_View.m_Center);
	}
#endif

	bool FilterDemoChat(const void *pData, int Size, void *)
	{
		CUnpacker Unpacker;
		Unpacker.Reset(pData, Size);
		const int Message = Unpacker.GetInt();
		// 0.6 和 0.7 的聊天消息 ID 相同。
		static_assert(static_cast<int>(NETMSGTYPE_SV_CHAT) == static_cast<int>(protocol7::NETMSGTYPE_SV_CHAT));
		return !Unpacker.Error() && !(Message & 1) && (Message >> 1) == NETMSGTYPE_SV_CHAT;
	}

	EPathState ProbeTarget(const std::vector<SSource> &vSources, const std::string &Path, EType Type)
	{
		const auto Target = fs_path_from_utf8(Path);
		std::error_code Error;
		const auto Status = std::filesystem::symlink_status(Target, Error);
		if(Error && Error != std::errc::no_such_file_or_directory)
			return EPathState::BLOCKED;
		if(Type == EType::DEMO)
		{
			const std::string Camera = Path + ".qm-camera.json";
			const std::string Draft = Path + ".qm-clips.json";
			if(fs_is_dir(Camera.c_str()) || fs_is_dir(Draft.c_str()))
				return EPathState::BLOCKED;
			// 输出路径上遗留的剪辑草稿属于原回放，给新导出自动分配新文件名。
			if(fs_is_file(Draft.c_str()))
				return EPathState::BLOCKED;
			if(!std::filesystem::exists(Status) && fs_is_file(Camera.c_str()))
				return EPathState::FILE;
		}
		if(!std::filesystem::exists(Status))
			return EPathState::MISSING;
		if(!std::filesystem::is_regular_file(Status))
			return EPathState::BLOCKED;
		for(const auto &Source : vSources)
		{
			if(!Source.m_Path.empty() && std::filesystem::equivalent(Target, fs_path_from_utf8(Source.m_Path), Error))
				return EPathState::BLOCKED;
		}
		return EPathState::FILE;
	}
}

int CMenus::NumSelectedExportableDemos() const
{
	int Count = 0;
	for(const auto *pDemo : m_vpFilteredDemos)
	{
		if(!IsDemoItemSelected(*pDemo))
			continue;
		if(pDemo->m_IsDir || !pDemo->IsDemoFile())
			return 0;
		++Count;
	}
	return Count;
}

void CMenus::OpenBrowserDemoExport()
{
	std::vector<SSource> vSources;
	const char *pFolder = m_aCurrentDemoFolder[0] ? m_aCurrentDemoFolder : DemoBrowserBaseFolder();
	for(const auto *pDemo : m_vpFilteredDemos)
	{
		if(!IsDemoItemSelected(*pDemo))
			continue;
		if(pDemo->m_IsDir || !pDemo->IsDemoFile())
			return;
		const std::string LogicalPath = qmclient::media_paths::Join(pFolder, pDemo->m_aFilename);
		std::string Path = qm_demo_clips::ResolveSource(*Storage(), LogicalPath.c_str(), pDemo->m_StorageType);
		char aName[IO_MAX_PATH_LENGTH];
		fs_split_file_extension(pDemo->m_aFilename, aName, sizeof(aName));
		vSources.push_back({std::move(Path), aName, -1, {}});
	}
	OpenDemoExport(std::move(vSources), false);
}

void CMenus::OpenPlayerDemoExport()
{
	auto &Work = m_DemoWorkbench;
	const bool Online = GameClient()->ReplaySessionStatus().ViewMode();
	if((!Online && Client()->State() != IClient::STATE_DEMOPLAYBACK) || Work.m_Online != Online || Work.m_Source.empty())
		return;
	char aName[IO_MAX_PATH_LENGTH];
	PlaybackPlayer()->GetDemoName(aName, sizeof(aName));
	SSource Source{Work.m_Source, aName, Work.m_Clips.Last(), Work.m_Clips.Clips()};
	if(Online)
		Source.m_DefaultRange = SDemoSliceSegment{Work.m_Clips.First(), Work.m_Clips.Last()};
	OpenDemoExport({std::move(Source)}, true);
}

void CMenus::OpenDemoExport(std::vector<SSource> vSources, bool FromPlayer)
{
	if(vSources.empty() || m_DemoExport.m_Running || m_Popup != POPUP_NONE)
		return;
#if defined(CONF_VIDEORECORDER)
	if(IVideo::Current() || Client()->VideoExportConcatPending() || Client()->ClipVideoExportActive())
		return;
#endif

	auto &Export = m_DemoExport;
	Export.m_vSources = std::move(vSources);
	Export.m_FromPlayer = FromPlayer;
	Export.m_Online = FromPlayer && GameClient()->ReplaySessionStatus().ViewMode();
	Export.m_OnlineGeneration = Export.m_Online ? GameClient()->m_RankGhost.ViewGeneration() : 0;
	Export.m_SourceOwner = Export.m_Online ? GameClient()->m_RankGhost.ViewDemoSourceOwner() : nullptr;
	Export.m_PlayerWasExpanded = FromPlayer && m_DemoWorkbench.m_Expanded;
	Export.m_PlayerWasPaused = FromPlayer && PlaybackPlayer()->BaseInfo()->m_Paused;
	Export.m_PlayerTick = FromPlayer ? PlaybackPlayer()->BaseInfo()->m_CurrentTick : -1;
	Export.m_PlayerSpeed = FromPlayer ? PlaybackPlayer()->BaseInfo()->m_Speed : 1.0f;
	Export.m_Options = {};
#if defined(CONF_VIDEORECORDER)
	InitDemoRenderInputs();
	if(FromPlayer && !Export.m_Online)
	{
		Export.m_SpectatorId = GameClient()->m_DemoSpecId;
		Export.m_MultiView = GameClient()->m_MultiView.DemoSelection();
		Export.m_View = {GameClient()->m_Camera.m_Center, GameClient()->m_Camera.m_Zoom};
		if(m_DemoWorkbench.m_Display.m_Clean)
			Export.m_VideoOptions.m_QmVideoRenderDemoOnly = 1;
	}
#else
	Export.m_Options.m_Type = EType::DEMO;
#endif
	if(Export.m_Online)
	{
		Export.m_Options.m_Type = EType::DEMO;
		Export.m_ExportCamera = false;
	}
	Export.m_Name.Set(Export.m_vSources.size() == 1 ? Export.m_vSources.front().m_Name.c_str() : "replay");
	if(str_length(Export.m_Name.GetString()) > 180 || !str_valid_filename(Export.m_Name.GetString()))
		Export.m_Name.Set("replay");
	Export.m_Options.m_VideoDirectory = qmclient::media_paths::CompletePath(Storage(),
		qmclient::media_paths::Directory(Storage(), g_Config, qmclient::media_paths::EKind::VIDEOS));
	Export.m_Options.m_DemoDirectory = qmclient::media_paths::CompletePath(Storage(),
		qmclient::demo_browser::DemoCutOutputDirectory(*Storage(), g_Config, m_aCurrentDemoFolder, DemoBrowserBrowsingScreenshots()));
	if(FromPlayer)
	{
		m_DemoWorkbench.m_Preview.Reset();
		PlaybackPlayer()->Pause();
	}
	RebuildDemoExportPlan();
	m_Popup = POPUP_DEMO_EXPORT;
	SetActive(true);
	Ui()->ClosePopupMenus(false);
	Ui()->SetActiveItem(nullptr);
}

void CMenus::CloseDemoExport(bool RestorePlayback)
{
	auto &Export = m_DemoExport;
	const bool SamePlayer = Export.m_Online ?
					GameClient()->ReplaySessionStatus().ViewMode() && GameClient()->m_RankGhost.ViewGeneration() == Export.m_OnlineGeneration :
					Client()->State() == IClient::STATE_DEMOPLAYBACK && !Export.m_vSources.empty() &&
						m_DemoWorkbench.m_Source == Export.m_vSources.front().m_Path;
	if(RestorePlayback && Export.m_FromPlayer && SamePlayer && !Export.m_PlayerWasPaused)
		PlaybackPlayer()->Unpause();
	if(Export.m_Online && SamePlayer)
		SetActive(false);

	Export.m_SourceOwner.reset();
	Export.m_Online = false;
	Export.m_vSources.clear();
	Export.m_Plan = {};
	Export.m_Queue = {};
	Export.m_Advanced = false;
	Export.m_Display = false;
	Export.m_ConfirmOverwrite = false;
	Export.m_RemoveChat = false;
	Export.m_ExportCamera = true;
	Export.m_UsedVideo = false;
	Export.m_Scroll.Reset();
	Ui()->ClosePopupMenus(false);
	Ui()->SetActiveItem(nullptr);
	m_Popup = POPUP_NONE;
}

void CMenus::RebuildDemoExportPlan()
{
	auto &Export = m_DemoExport;
	Export.m_Options.m_Prefix = Export.m_Name.GetString();
#if defined(CONF_VIDEORECORDER)
	Export.m_Options.m_Container = m_DemoRenderContainer.GetString();
#endif
	Export.m_Plan = Plan(Export.m_vSources, Export.m_Options, [&](const std::string &Path, EType Type) {
		return ProbeTarget(Export.m_vSources, Path, Type);
	});
}

void CMenus::StartDemoExportQueue()
{
	auto &Export = m_DemoExport;
#if defined(CONF_VIDEORECORDER)
	const bool Video = Export.m_Options.m_Type == EType::VIDEO;
	if(Video)
	{
		if(IVideo::Current() || Client()->VideoExportConcatPending() || Client()->ClipVideoExportActive())
			return;
	}
#endif
	if(Export.m_FromPlayer && (Export.m_Options.m_Type == EType::VIDEO || Export.m_ExportCamera) &&
		GameClient()->m_DemoCamera.Dirty() && !GameClient()->m_DemoCamera.Save())
	{
		qm_ui::Toast(EQmToastKind::FAILED, Localize("Failed to save camera path"));
		return;
	}
	if(Export.m_Plan.m_Error != EPlanError::NONE || !Export.m_Queue.Start(std::move(Export.m_Plan.m_vTargets)))
		return;
	Export.m_Running = true;
	Export.m_ConfirmOverwrite = false;
	Export.m_LastProgress = -1;
	Export.m_NextTitleUpdate = 0;
	Export.m_CancelRequested = false;
	Export.m_ResumeRequested = false;
	Export.m_CancelPrompt = false;
	Export.m_Scroll.Reset();
	Ui()->ClosePopupMenus(false);
	Ui()->SetActiveItem(nullptr);
}

void CMenus::PromptCancelDemoExport()
{
	if(!m_DemoExport.m_Running || m_DemoExport.m_CancelRequested || m_DemoExport.m_CancelPrompt)
		return;
	m_DemoExport.m_CancelPrompt = true;
#if defined(CONF_VIDEORECORDER)
	if(m_DemoExport.m_StartedVideo)
		Client()->PauseClipVideoExport(true);
#endif
	Ui()->SetActiveItem(nullptr);
	SetActive(true);
}

void CMenus::UpdateDemoExport()
{
	auto &Export = m_DemoExport;
	if(!Export.m_Running || Client()->State() >= IClient::STATE_QUITTING)
		return;
	m_Popup = POPUP_DEMO_EXPORT;
	const auto vNext = Export.m_Queue.Next();
#if defined(CONF_VIDEORECORDER)
	if(Export.m_ResumeRequested)
	{
		Export.m_ResumeRequested = false;
		if(Export.m_StartedVideo && Client()->ClipVideoExportActive())
			Client()->PauseClipVideoExport(false);
	}
	if(Export.m_StartedVideo)
	{
		if(Export.m_CancelRequested && Client()->State() == IClient::STATE_DEMOPLAYBACK)
		{
			Client()->Disconnect();
			m_Popup = POPUP_DEMO_EXPORT;
		}
		const bool Capturing = IVideo::Current() && IVideo::Current()->IsRecording();
		if(IsActive() == Capturing)
			SetActive(!Capturing);
		if(Client()->ClipVideoExportActive())
		{
			const int64_t Now = time_get();
			if(Now >= Export.m_NextTitleUpdate)
			{
				Export.m_NextTitleUpdate = Now + time_freq() / 4;
				const size_t Done = Export.m_Queue.Results().size();
				const size_t Total = Export.m_Queue.Total();
				const int Progress = static_cast<int>((Done * 100 + vNext.size() * Client()->ClipVideoProgress()) / Total);
				if(Progress != Export.m_LastProgress)
				{
					char aTitle[160];
					str_format(aTitle, sizeof(aTitle), Localize("[%d/%d %d%%] Rendering replay"), static_cast<int>(Done + 1), static_cast<int>(Total), Progress);
					Client()->SetDemoExportWindowTitle(aTitle);
					Export.m_LastProgress = Progress;
				}
			}
			return;
		}

		const auto vPublished = Client()->TakeClipVideoOutputs();
		std::vector<SResult> vResults;
		for(const auto &Target : vNext)
		{
			const bool Saved = std::find(vPublished.begin(), vPublished.end(), Target.m_Name) != vPublished.end();
			const auto Result = Saved ? EResult::SAVED : Export.m_CancelRequested ? EResult::CANCELED :
												EResult::FAILED;
			vResults.push_back({Target.m_Path, Result, Result == EResult::FAILED ? Localize("Failed to save video. See local console for details.") : ""});
		}
		Export.m_Queue.Complete(std::move(vResults));
		Export.m_StartedVideo = false;
		Client()->SetDemoExportWindowTitle(nullptr);
		Export.m_LastProgress = -1;
		return;
	}
#endif
	if(!IsActive())
		SetActive(true);
	if(Export.m_pDemoJob)
	{
		if(!Export.m_pDemoJob->Done())
			return;
		const auto JobResult = Export.m_pDemoJob->State() == IJob::STATE_DONE ? Export.m_pDemoJob->Result() : CDemoExportJob::EResult::FAILED;
		const EResult Result = JobResult == CDemoExportJob::EResult::SAVED         ? EResult::SAVED :
				       JobResult == CDemoExportJob::EResult::CAMERA_FAILED ? EResult::CAMERA_FAILED :
											     EResult::FAILED;
		Export.m_Queue.Complete({{vNext.front().m_Path, Result, Result == EResult::FAILED ? Localize("Could not slice or save the replay.") : ""}});
		Export.m_pDemoJob.reset();
		return;
	}
	if(Export.m_CancelPrompt)
		return;
	if(Export.m_CancelRequested)
		Export.m_Queue.Cancel();
	if(Export.m_Queue.Done())
	{
		FinishDemoExport();
		return;
	}

	const auto &Target = vNext.front();
	const auto &Source = Export.m_vSources[Target.m_Source];
	if(Target.m_Type == EType::VIDEO)
	{
#if defined(CONF_VIDEORECORDER)
		SClipVideoExport Request{Source.m_Path, IStorage::TYPE_ABSOLUTE, m_DemoRenderSpeed,
			vNext.size() > 1 ? EVideoExportMode::SEPARATE_FILES : EVideoExportMode::MERGE_SINGLE, {}, {}};
		for(const auto &Video : vNext)
		{
			Request.m_vClips.insert(Request.m_vClips.end(), Video.m_vRanges.begin(), Video.m_vRanges.end());
			Request.m_vTargets.push_back({Video.m_Name, Video.m_Path, Video.m_Replace});
		}
		if(Export.m_FromPlayer)
		{
			// 选人、多人同框和取景变化后，不能拼入同名旧任务的已完成片段。
			const auto &View = Export.m_View;
			const auto &Group = Export.m_MultiView;
			Request.m_ViewIdentity = std::to_string(Export.m_SpectatorId) + "|" + std::to_string(View.m_Zoom) +
						 "|" + std::to_string(EntityOverlay()) + "|" + std::to_string(DemoDisplay().NameScope(g_Config.m_QmNameplateShowScope));
			if(Export.m_SpectatorId == SPEC_FREEVIEW || Group.m_Active)
				Request.m_ViewIdentity += "|" + std::to_string(View.m_Center.x) + "|" + std::to_string(View.m_Center.y);
			if(Group.m_Active)
				Request.m_ViewIdentity += "|" + std::to_string(Group.m_Team) + "|" + std::to_string(Group.m_Zoom) + "|" + Group.m_Members.to_string();
		}
		ApplyDemoVideoOptions();
		Export.m_UsedVideo = true;
		GameClient()->m_DemoCamera.PrepareSource(Source.m_Path.c_str(), IStorage::TYPE_ABSOLUTE);
		const char *pError = Client()->DemoPlayer_RenderClips(Request);
		Export.m_StartedVideo = pError == nullptr;
		if(Export.m_StartedVideo && Export.m_FromPlayer)
			RestoreDemoView(*GameClient(), Export);
		m_Popup = POPUP_DEMO_EXPORT;
		if(!pError)
			return;
		std::vector<SResult> vResults;
		for(const auto &Video : vNext)
			vResults.push_back({Video.m_Path, EResult::FAILED, pError});
		Export.m_Queue.Complete(std::move(vResults));
#endif
		return;
	}

	auto vSegments = qm_demo_clips::SliceRanges(Target.m_vRanges, Source.m_LastTick);
	Export.m_pDemoJob = Client()->StartDemoExport(Source.m_Path, Target.m_Path, vSegments, Export.m_RemoveChat ? FilterDemoChat : nullptr, Target.m_Replace,
		[pStorage = Storage(), SourcePath = Source.m_Path, Destination = Target.m_Path, vSegments,
			Include = Export.m_ExportCamera, Online = Export.m_Online, SourceOwner = Export.m_SourceOwner] {
			// 后台切片完成前保留在线导入的临时源文件。
			(void)SourceOwner;
			return Online || CQmDemoCamera::ExportCut(pStorage, SourcePath, Destination, vSegments, Include);
		});
	if(!Export.m_pDemoJob)
		Export.m_Queue.Complete({{Target.m_Path, EResult::FAILED, Localize("Could not start the replay export job.")}});
}

void CMenus::FinishDemoExport()
{
	auto &Export = m_DemoExport;
#if defined(CONF_VIDEORECORDER)
	Client()->SetDemoExportWindowTitle(nullptr);
	if(Export.m_UsedVideo)
	{
		if(Export.m_FromPlayer)
		{
			const auto &Source = Export.m_vSources.front();
			GameClient()->m_DemoCamera.PrepareSource(Source.m_Path.c_str(), IStorage::TYPE_ABSOLUTE);
			if(Client()->DemoPlayer_Play(Source.m_Path.c_str(), IStorage::TYPE_ABSOLUTE) == nullptr)
			{
				m_DemoWorkbench.m_Filename = DemoPlayer()->Filename();
				DemoPlayer()->Pause();
				RestoreDemoView(*GameClient(), Export);
				DemoSeekToTick(Export.m_PlayerTick);
				DemoPlayer()->SetSpeed(Export.m_PlayerSpeed);
				SetDemoWorkbenchExpanded(Export.m_PlayerWasExpanded);
				GameClient()->m_DemoCamera.SetPanelOpen(m_DemoWorkbench.m_Expanded && m_DemoWorkbench.CameraPanel());
			}
			else
				ResetDemoWorkbench();
		}
		else
		{
			if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
				Client()->Disconnect();
			SetMenuPage(PAGE_DEMOS);
		}
	}
#endif
	Export.m_Running = false;
	Export.m_Scroll.Reset();
	m_Popup = POPUP_DEMO_EXPORT_DONE;
	SetActive(true);
	Ui()->SetActiveItem(nullptr);
	if(!Export.m_FromPlayer && Client()->State() == IClient::STATE_OFFLINE)
		DemolistOnUpdate(false);
}
