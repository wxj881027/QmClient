#ifndef GAME_CLIENT_QMUI_QMDEMOEXPORT_H
#define GAME_CLIENT_QMUI_QMDEMOEXPORT_H

#include <engine/shared/config.h>

#include <game/client/components/multiview.h>
#include <game/client/components/qmclient/demo_camera_path.h>
#include <game/client/components/qmclient/demo_render_queue.h>
#include <game/client/lineinput.h>
#include <game/client/ui_scrollregion.h>

#include <memory>

class CDemoExportJob;

struct SQmDemoExport
{
	std::vector<qm_demo_export::SSource> m_vSources;
	qm_demo_export::SOptions m_Options;
#if defined(CONF_VIDEORECORDER)
	CConfig m_VideoOptions{};
	int m_SpectatorId = SPEC_FOLLOW;
	CMultiView::SDemoSelection m_MultiView;
	qm_demo_camera::SView m_View;
#endif
	qm_demo_export::SPlan m_Plan;
	qm_demo_export::CDemoRenderQueue m_Queue;
	std::shared_ptr<CDemoExportJob> m_pDemoJob;
	CLineInputBuffered<IO_MAX_PATH_LENGTH> m_Name;
	CScrollRegion m_Scroll;
	std::shared_ptr<const void> m_SourceOwner;
	uint64_t m_OnlineGeneration = 0;
	bool m_Online = false;
	bool m_FromPlayer = false;
	bool m_PlayerWasPaused = false;
	bool m_PlayerWasExpanded = false;
	int m_PlayerTick = -1;
	float m_PlayerSpeed = 1.0f;
	bool m_Advanced = false;
	bool m_Display = false;
	bool m_ConfirmOverwrite = false;
	bool m_RemoveChat = false;
	bool m_ExportCamera = true;
	bool m_Running = false;
	bool m_StartedVideo = false;
	bool m_UsedVideo = false;
	bool m_CancelPrompt = false;
	bool m_CancelRequested = false;
	bool m_ResumeRequested = false;
	int m_LastProgress = -1;
	int64_t m_NextTitleUpdate = 0;
};

#endif
