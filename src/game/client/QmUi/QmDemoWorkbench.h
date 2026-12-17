#ifndef GAME_CLIENT_QMUI_QMDEMOWORKBENCH_H
#define GAME_CLIENT_QMUI_QMDEMOWORKBENCH_H

#include <game/client/components/qmclient/demo_timeline.h>
#include <game/client/lineinput.h>
#include <game/client/ui.h>
#include <game/client/ui_scrollregion.h>

#include <map>

struct SQmDemoWorkbench
{
	qm_demo_clips::CClips m_Clips;
	qm_demo_clips::CPreview m_Preview;
	qm_demo_clips::CTimeline m_Timeline;
	std::string m_Filename;
	std::string m_Source;
	uint64_t m_SavedRevision = 0;
	int64_t m_SaveRetry = 0;
	bool m_Online = false;
	bool m_LoadFailed = false;
	bool m_SaveFailed = false;
	bool m_Expanded = false;
	bool m_List = false;
	bool m_Camera = false;
	bool m_Help = false;
	bool m_Scrubbing = false;
	int m_LastScrub = -1;
	int m_TrimId = 0;
	int m_TrimTick = 0;
	bool m_TrimIn = false;
	bool m_RenameFocus = false;
	int m_RenameId = 0;
	int m_ContextId = 0;
	char m_ScrubId = 0;
	char m_PanId = 0;
	char m_TrimHandle = 0;
	SPopupMenuId m_ContextPopup;
	CScrollRegion m_TimelineScroll;
	CScrollRegion m_ClipScroll;
	CLineInputBuffered<qm_demo_clips::MAX_NAME_BYTES> m_RenameInput;
	struct SClipButtons
	{
		CButtonContainer m_Row;
		CButtonContainer m_Enable;
	};
	std::map<int, SClipButtons> m_ClipButtons;
};

void QmDemoClipName(const qm_demo_clips::SClip &Clip, char *pBuffer, size_t Size);
void QmDemoClipTime(int64_t Ticks, int TickSpeed, char *pBuffer, size_t Size);

#endif
