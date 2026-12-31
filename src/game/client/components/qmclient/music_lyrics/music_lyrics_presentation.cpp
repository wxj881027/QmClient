#include "music_lyrics_presentation.h"

#include "music_lyrics_display.h"

#include <base/secure.h>
#include <base/str.h>
#include <base/time.h>

#include <engine/client.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <game/client/components/qmclient/netease_hook/qm_netease_hook_protocol.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

#include <new>
#include <stdexcept>
#include <string>
#include <string_view>

namespace
{
	int NextGroupDelayMs()
	{
		// 组间按整秒随机等待 360～1200 秒，组内句间隔仍为 3 秒。
		return (360 + secure_rand_below(841)) * 1000;
	}
}

void CQmLyricsPresentation::OnConsoleInit()
{
	Console()->Register("+qm_sing", "", CFGFLAG_CLIENT, ConSing, this, "Double-tap the bound key within 400 ms to send the current lyric to public chat");
}

void CQmLyricsPresentation::ConSing(IConsole::IResult *pResult, void *pUserData)
{
	auto *pThis = static_cast<CQmLyricsPresentation *>(pUserData);
	if(!g_Config.m_QmLyricsEnable)
	{
		pThis->m_Singing.Reset();
		return;
	}
	if(pResult->GetInteger(0) == 0)
	{
		pThis->m_Singing.OnStroke(false, 0, {});
		return;
	}
	int64_t NowMs = 0;
	std::string Message;
	try
	{
		int SourceId;
		const auto Source = pThis->CurrentSource(SourceId);
		pThis->SynchronizeSinging(Source, SourceId);
		// time_freq 固定为纳秒频率，先除避免长时间运行后中间乘法溢出。
		NowMs = time_get() / (time_freq() / 1000);
		Message = pThis->m_Singing.OnStroke(true, NowMs, Source.m_Original);
	}
	catch(const std::bad_alloc &)
	{
		return;
	}
	catch(const std::length_error &)
	{
		return;
	}
	if(!Message.empty())
	{
		const bool Sent = pThis->GameClient()->m_Chat.SendAutomaticChat(g_Config.m_ClDummy, Message.c_str());
		pThis->m_Humming.OnSingingResult(Sent, NowMs, NextGroupDelayMs());
	}
}

void CQmLyricsPresentation::OnReset()
{
	m_CommunityLyrics.Reset();
	m_Frame = {};
	m_DisplayHold.Reset();
	m_Humming.Reset();
	m_Singing.Reset();
	OnMapLoad();
}

void CQmLyricsPresentation::OnMapLoad()
{
	m_WorldLyrics.Reset();
	m_WorldLyricsRenderer.Reset(*TextRender());
	ResetPreview();
}

void CQmLyricsPresentation::OnShutdown()
{
	m_CommunityLyrics.Reset();
	OnMapLoad();
}

void CQmLyricsPresentation::OnWindowResize()
{
	OnMapLoad();
}

void CQmLyricsPresentation::OnRender()
{
	// 此时相机已完成本帧更新。两个绘制层共享一次定位，避免换图或切换观战时把首句留在旧视野。
	const bool Available = g_Config.m_QmLyricsEnable && g_Config.m_QmWorldLyrics && g_Config.m_QmWorldLyricsOpacity &&
			       Client()->State() == IClient::STATE_ONLINE &&
			       (g_Config.m_ClDummy == IClient::CONN_MAIN || Client()->DummyConnected());
	const double Now = time_get() / static_cast<double>(time_freq());
	if(Available)
	{
		int SourceId;
		const auto Raw = RawSource(SourceId);
		const auto Source = m_CommunityLyrics.Apply(SourceId, Raw);
		QmMusicLyrics::SWorldLyricSettings Settings;
		Settings.m_Follow = g_Config.m_QmWorldLyricsAnchor != 0;
		Settings.m_Effects = g_Config.m_QmWorldLyricsEffects != 0;
		Settings.m_Palette = QmMusicLyrics::WorldLyricPalette(g_Config.m_QmWorldLyricsColor);
		const auto *pSong = Raw.m_pData ? &Raw.m_pData->m_Song : nullptr;
		const auto *pMedia = Settings.m_Effects && (!pSong || pSong->m_Title.empty() || pSong->m_Artist.empty()) ?
					     GameClient()->m_SystemMediaControls.Playback() : nullptr;
		Settings.m_Title = pSong && !pSong->m_Title.empty() ? std::string_view(pSong->m_Title) : (pMedia ? pMedia->m_aTitle : "");
		Settings.m_Artist = pSong && !pSong->m_Artist.empty() ? std::string_view(pSong->m_Artist) : (pMedia ? pMedia->m_aArtist : "");
		const auto &Camera = GameClient()->m_Camera;
		Settings.m_Offset = vec2(g_Config.m_QmWorldLyricsOffsetX, -g_Config.m_QmWorldLyricsOffsetY);
		Settings.m_Zoom = Camera.m_Zoom;
		m_WorldLyrics.Update(true, SourceId, Source, g_Config.m_QmLyricsLanguage, Camera.m_Center, Now, Settings);
	}
	else
		m_WorldLyrics.Update(false, 0, {}, 0, vec2(0.0f, 0.0f), Now);
	if(!m_WorldLyrics.HasLines() && m_WorldLyricsRenderer.HasRows() &&
		(!g_Config.m_QmWorldLyricsEffects || m_WorldLyrics.TitleAlpha(Now) <= 0.0f))
		m_WorldLyricsRenderer.Reset(*TextRender());
}

void CQmLyricsPresentation::RenderWorldLyrics(QmMusicLyrics::EWorldLyricLayer Layer)
{
	using namespace QmMusicLyrics;
	if(!g_Config.m_QmLyricsEnable || !g_Config.m_QmWorldLyrics || !g_Config.m_QmWorldLyricsOpacity ||
		Client()->State() != IClient::STATE_ONLINE || static_cast<EWorldLyricLayer>(g_Config.m_QmWorldLyricsLayer) != Layer)
		return;
	const auto Capture = GameClient()->m_HudEditor.CaptureWorld("world_lyrics");
	SWorldLyricRenderPass Pass{Layer, Layer, true, nullptr, g_Config.m_QmWorldLyricsOpacity / 100.0f, Capture.Scale()};
	const auto &Camera = GameClient()->m_Camera;
	const auto &Snap = GameClient()->m_Snap;
	const int Target = Snap.m_SpecInfo.m_Active ? Snap.m_SpecInfo.m_SpectatorId : Snap.m_LocalClientId;
	if(g_Config.m_QmWorldLyricsPlayerGap > 0 && Target >= 0 && Target < MAX_CLIENTS && Snap.m_aCharacters[Target].m_Active)
	{
		Pass.m_Player.m_Center = GameClient()->Scene().Position(Target);
		Pass.m_Player.m_Radius = CCharacterCore::PhysicalSize() * 0.5f + g_Config.m_QmWorldLyricsPlayerGap * Camera.m_Zoom;
	}
	m_WorldLyricsRenderer.Render(*TextRender(), *Graphics(), m_WorldLyrics,
		Camera.m_Center, Camera.m_Zoom, Camera.m_Zooming || GameClient()->m_HudEditor.IsActive(), time_get() / static_cast<double>(time_freq()),
		static_cast<EWorldLyricStyle>(g_Config.m_QmWorldLyricsStyle), g_Config.m_QmWorldLyricsEffects != 0, Pass);
}

void CQmLyricsPresentation::ResetPreview()
{
	m_Preview.Reset();
	m_PreviewRenderer.Reset(*TextRender());
	m_LastPreviewTick = 0;
}

void CQmLyricsPresentation::RenderWorldLyricsPreview(const CUIRect &Rect)
{
	using namespace QmMusicLyrics;
	if(!g_Config.m_QmLyricsEnable || !g_Config.m_QmWorldLyricsOpacity)
		return;

	m_LastPreviewTick = time_get();
	const double Now = m_LastPreviewTick / static_cast<double>(time_freq());
	int SourceId;
	const auto Current = CurrentSource(SourceId);
	const auto *pMedia = GameClient()->m_SystemMediaControls.Playback();
	const auto [Source, Example] = WorldLyricPreviewSource(Current, !pMedia || pMedia->m_Playing,
		m_LastPreviewTick / (time_freq() / 1000), Localize("Chasing the morning light"));

	SWorldLyricSettings Settings;
	Settings.m_Effects = g_Config.m_QmWorldLyricsEffects != 0;
	Settings.m_Preview = true;
	Settings.m_Palette = WorldLyricPalette(g_Config.m_QmWorldLyricsColor);
	Settings.m_Title = Example ? Localize("World lyrics") : (pMedia ? pMedia->m_aTitle : "");
	Settings.m_Artist = !Example && pMedia ? pMedia->m_aArtist : "";
	m_Preview.Update(true, Example ? -1 : SourceId, Source, g_Config.m_QmLyricsLanguage, vec2(0.0f, 0.0f), Now, Settings);
	SWorldLyricRenderPass Pass;
	Pass.m_pPreview = &Rect;
	Pass.m_Opacity = g_Config.m_QmWorldLyricsOpacity / 100.0f;
	m_PreviewRenderer.Render(*TextRender(), *Graphics(), m_Preview, vec2(0.0f, 0.0f), 1.0f, false, Now,
		static_cast<EWorldLyricStyle>(g_Config.m_QmWorldLyricsStyle), Settings.m_Effects, Pass);
}

void CQmLyricsPresentation::OnStateChange(int NewState, int OldState)
{
	OnReset();
}

void CQmLyricsPresentation::DescribeLyrics(char *pBuffer, size_t BufferSize) const
{
	int SourceId;
	const auto Raw = RawSource(SourceId);
	const auto Source = m_CommunityLyrics.Apply(SourceId, Raw);
	const auto &Media = GameClient()->m_SystemMediaControls;
	const auto &Integration = GameClient()->m_MusicLyricsIntegration;
	const char *pStatus = nullptr;
	char aDetail[512] = {};
	if(Source.m_pData && Source.m_pData != Raw.m_pData)
		pStatus = Localize("Using community lyrics");
	else if(SourceId == static_cast<int>(EQmMusicSource::NETEASE))
	{
		const auto *pState = Media.Playback();
		if(!pState || !pState->m_Playing)
			pStatus = Localize("Waiting for system media playback");
		else if(!Media.NeteaseSnapshot())
			pStatus = Localize("No player data. Reconnecting…");
	}
	else if(SourceId == static_cast<int>(EQmMusicSource::QQMUSIC))
	{
		Integration.GetStatus(aDetail, sizeof(aDetail));
		const std::string_view Detail(aDetail);
		if(Integration.RetryingLyricFile())
			pStatus = Localize("Could not read the lyrics file. Retrying…");
		else if(Detail == "QQ Music lyrics are unavailable")
			pStatus = Localize("Lyrics request failed. Retrying…");
		else if(Detail == "QQ Music returned empty lyrics")
			pStatus = Localize("Empty lyrics received. Retrying…");
		else if(Detail == "Waiting for QQ Music" || Detail == "Waiting for QQ Music playback")
			pStatus = Localize("Waiting for system media playback");
		else if(Detail == "Waiting for QQ Music song identity" || Source.m_CatalogId.starts_with("qqmusic:pending:"))
			pStatus = Localize("Waiting for song ID");
		else if(!Detail.empty())
			pStatus = aDetail;
		else if(Integration.WaitingForSnapshot())
			pStatus = Localize("No player data. Reconnecting…");
	}
	if(!pStatus)
	{
		if(!Source.m_SongId)
			pStatus = Localize("Waiting for song ID");
		else if(Source.m_PositionMs < 0 && Source.m_Original.empty())
			pStatus = Localize("Waiting for playback position");
		else if(!Source.m_Active || (!Source.m_pData && Source.m_Original.empty()))
			pStatus = Localize("Waiting for lyrics");
		else
			pStatus = Localize("Lyrics ready");
	}
	str_copy(pBuffer, pStatus, BufferSize);
}

QmMusicLyrics::SSourceSnapshot CQmLyricsPresentation::RawSource(int &SourceId) const
{
	const auto Active = GameClient()->m_MusicAppWatcher.ActiveSource();
	SourceId = static_cast<int>(Active);
	if((Active == EQmMusicSource::SODA || Active == EQmMusicSource::KUGOU || Active == EQmMusicSource::QQMUSIC) &&
		1 + GameClient()->m_MusicLyricsIntegration.ActiveSource() != SourceId)
		return {};
	QmMusicLyrics::SSourceSnapshot Source;
	QmVisitMusicIntegration(Active, *GameClient(), [&](const auto &Integration) { Source = Integration.LyricsSnapshot(); });
	return Active == EQmMusicSource::NETEASE ? QmMusicLyrics::ResolveWorldLyric(Source) : Source;
}

QmMusicLyrics::SSourceSnapshot CQmLyricsPresentation::CurrentSource(int &SourceId) const
{
	const auto Source = RawSource(SourceId);
	return m_CommunityLyrics.Apply(SourceId, Source);
}

void CQmLyricsPresentation::SynchronizeSinging(const QmMusicLyrics::SSourceSnapshot &Source, int SourceId)
{
	const int Connection = g_Config.m_ClDummy;
	const bool Online = Client()->State() == IClient::STATE_ONLINE &&
			    (Connection == IClient::CONN_MAIN || Client()->DummyConnected());
	bool Available = false;
	if(g_Config.m_QmSinging && Online && Source.m_SongId != 0 && Source.m_Active &&
		!GameClient()->m_Menus.IsActive() && !GameClient()->m_Chat.IsActive() && !GameClient()->m_GameConsole.IsActive())
	{
		IEngineGraphics *pEngineGraphics = Kernel()->RequestInterface<IEngineGraphics>();
		if(!pEngineGraphics || pEngineGraphics->WindowActive())
		{
			const auto *pMedia = GameClient()->m_SystemMediaControls.Playback();
			Available = pMedia && pMedia->m_Playing;
		}
	}
	m_Singing.Synchronize(Available, {SourceId, Source.m_SongId, Source.m_Generation, Source.m_ProducerPid,
						 Connection, Online ? GameClient()->m_aLocalIds[Connection] : -1});
}

void CQmLyricsPresentation::OnUpdate()
{
	if(m_LastPreviewTick != 0 && time_get() - m_LastPreviewTick > time_freq())
		ResetPreview();
	if(!g_Config.m_QmLyricsEnable)
	{
		// 取消未发送的哼歌和双击，清掉上一个来源的缓存。再次开启时从当前歌词开始。
		if(m_Enabled)
			OnReset();
		m_Enabled = false;
		return;
	}
	m_Enabled = true;
	int Connection = 0;
	int64_t NowMs = 0;
	const std::string *pMessage = nullptr;
	bool PreparingFrame = false;
	try
	{
		int SourceId;
		const auto Raw = RawSource(SourceId);
		// 预览只读当前结果，不启动或延长游戏内的取词任务。
		const bool NeedsLyrics = (g_Config.m_QmWorldLyrics && g_Config.m_QmWorldLyricsOpacity) || g_Config.m_QmLyricsInMediaIsland ||
					 g_Config.m_QmSinging || g_Config.m_QmHumming;
		m_CommunityLyrics.Update(SourceId, Raw, NeedsLyrics,
			time_get() / (time_freq() / 1000), Storage(), Engine(), Http());
		const auto Source = m_CommunityLyrics.Apply(SourceId, Raw);
		SynchronizeSinging(Source, SourceId);

		PreparingFrame = true;
		QmMusicLyrics::SHoldResolvedFrame Resolved;
		if(g_Config.m_QmLyricsInMediaIsland)
			Resolved = m_DisplayHold.Resolve(SourceId, Source, g_Config.m_QmLyricsLanguage);
		else
			m_DisplayHold.Reset();
		PreparingFrame = false;
		m_Frame.m_Active = Resolved.m_Active;
		m_Frame.m_Progress = Resolved.m_Progress;
		const auto &Rows = Resolved.m_Rows;
		for(int Index = 0; Index < Rows.m_Count; ++Index)
		{
			const auto Text = Rows.m_aRows[Index];
			auto &aRow = m_Frame.m_aaRows[Index];
			if(Text != aRow)
				QmNeteaseHook::CopyUtf8Truncated(aRow, sizeof(aRow), Text.data(), Text.size());
		}
		// HUD 同时读取两行字符串。双语切换为单语或不显示时，清除退场行的首字节。
		for(int Index = Rows.m_Count; Index < m_Frame.m_RowCount; ++Index)
			m_Frame.m_aaRows[Index][0] = '\0';
		m_Frame.m_RowCount = Rows.m_Count;

		const int ActiveConnection = g_Config.m_ClDummy;
		const bool MainOnline = Client()->State() == IClient::STATE_ONLINE;
		const auto *pMedia = g_Config.m_QmHumming && MainOnline ? GameClient()->m_SystemMediaControls.Playback() : nullptr;
		const bool MediaPlaying = pMedia && pMedia->m_Playing;
		const int64_t Now = time_get();
		Connection = QmMusicLyrics::ResolveHummingSendConnection(ActiveConnection, Client()->DummyConnected());
		const bool Available = g_Config.m_QmHumming && MainOnline && Source.m_SongId != 0 &&
				       Source.m_Active && Source.m_pData != nullptr && Source.m_pData->HasLyrics() &&
				       MediaPlaying;
		const QmMusicLyrics::SHummingIdentity Identity{SourceId, Source.m_SongId, Source.m_Generation,
			Source.m_ProducerPid, Connection, MainOnline ? GameClient()->m_aLocalIds[Connection] : -1};
		m_Humming.Synchronize(Available, Identity);
		if(!Available)
			return;
		NowMs = Now / (time_freq() / 1000);
		if(m_Humming.NeedsSchedule())
			m_Humming.Schedule(NowMs, NextGroupDelayMs());
		if(m_Humming.GroupDue(NowMs) && !m_Humming.BeginGroup(Source.m_pData->m_Timeline, secure_rand_below(0x7fffffff), NowMs))
			m_Humming.Schedule(NowMs, NextGroupDelayMs());
		pMessage = m_Humming.PendingLine(NowMs);
	}
	catch(const std::bad_alloc &)
	{
		if(PreparingFrame)
			m_Frame = {};
		// 只保护发送前的准备；尚未完成的歌词组沿后续帧继续准备。
		return;
	}
	catch(const std::length_error &)
	{
		if(PreparingFrame)
			m_Frame = {};
		return;
	}
	if(pMessage)
	{
		const bool Sent = GameClient()->m_Chat.SendAutomaticChat(Connection, pMessage->c_str());
		m_Humming.FinishLine(Sent, NowMs, NextGroupDelayMs());
	}
}
