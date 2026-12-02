/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */

#include "sounds.h"

#include <base/dbg.h>
#include <base/mem.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/engine.h>
#include <engine/shared/config.h>
#include <engine/sound.h>
#include <engine/storage.h>

#include <generated/client_data.h>
#include <generated/protocol.h>

#include <game/client/components/camera.h>
#include <game/client/components/menus.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

#include <new>

CSoundLoading::CSoundLoading(CGameClient *pGameClient, bool Render, bool StageSamples, const char *pSoundPack) :
	m_pGameClient(pGameClient),
	m_Render(Render),
	m_StageSamples(StageSamples),
	m_SoundPack(pSoundPack != nullptr ? pSoundPack : g_Config.m_SndPack)
{
	Abortable(true);
}

static bool IsSoundMuted(int SoundId)
{
	switch(SoundId)
	{
	case SOUND_GUN_FIRE:
	case SOUND_SHOTGUN_FIRE:
	case SOUND_GRENADE_FIRE:
	case SOUND_HAMMER_FIRE:
	case SOUND_HAMMER_HIT:
	case SOUND_NINJA_FIRE:
	case SOUND_NINJA_HIT:
	case SOUND_GRENADE_EXPLODE:
	case SOUND_LASER_FIRE:
	case SOUND_LASER_BOUNCE:
	case SOUND_HIT:
		return g_Config.m_ClSndMuteWeapon != 0;

	case SOUND_WEAPON_SWITCH:
		return g_Config.m_ClSndMuteWeaponSwitch != 0;

	case SOUND_WEAPON_NOAMMO:
		return g_Config.m_ClSndMuteWeaponNoAmmo != 0;

	case SOUND_HOOK_LOOP:
	case SOUND_HOOK_ATTACH_GROUND:
	case SOUND_HOOK_ATTACH_PLAYER:
	case SOUND_HOOK_NOATTACH:
		return g_Config.m_ClSndMuteHook != 0;

	case SOUND_PLAYER_JUMP:
	case SOUND_PLAYER_AIRJUMP:
	case SOUND_BODY_LAND:
	case SOUND_PLAYER_SKID:
		return g_Config.m_ClSndMuteMovement != 0;

	case SOUND_PLAYER_PAIN_SHORT:
	case SOUND_PLAYER_PAIN_LONG:
	case SOUND_PLAYER_DIE:
	case SOUND_PLAYER_SPAWN:
	case SOUND_TEE_CRY:
		return g_Config.m_ClSndMutePlayerState != 0;

	case SOUND_PICKUP_HEALTH:
	case SOUND_PICKUP_ARMOR:
	case SOUND_PICKUP_GRENADE:
	case SOUND_PICKUP_SHOTGUN:
	case SOUND_PICKUP_NINJA:
	case SOUND_WEAPON_SPAWN:
		return g_Config.m_ClSndMutePickup != 0;

	case SOUND_CTF_DROP:
	case SOUND_CTF_RETURN:
	case SOUND_CTF_GRAB_PL:
	case SOUND_CTF_GRAB_EN:
	case SOUND_CTF_CAPTURE:
		return g_Config.m_ClSndMuteFlag != 0;

	default:
		return false;
	}
}

static int LoadSoundPackSample(const CSoundPack &SoundPack, const char *pFilename, IStorage *pStorage, ISound *pSound)
{
	char aPath[IO_MAX_PATH_LENGTH];
	const char *pLoadFilename;
	try
	{
		pLoadFilename = SoundPack.Resolve(pFilename, pStorage, aPath, sizeof(aPath));
	}
	catch(const std::bad_alloc &)
	{
		// Windows 路径查询的分配失败只影响当前样本。
		return -1;
	}
	// 内置音效沿用 WV；Qm 自有音效可用体积更小的 Opus，按扩展名分派解码器。
	if(str_endswith_nocase(pLoadFilename, ".opus") != nullptr)
		return pSound->LoadOpus(pLoadFilename);
	return pSound->LoadWV(pLoadFilename);
}

void CSoundLoading::Run()
{
	int TotalSamples = 0;
	if(m_StageSamples)
	{
		for(int s = 0; s < g_pData->m_NumSounds; s++)
			TotalSamples += g_pData->m_aSounds[s].m_NumSounds;
		m_vSampleIds.assign(TotalSamples, -1);
	}

	int SampleIndex = 0;
	bool Complete = true;
	try
	{
		for(int s = 0; s < g_pData->m_NumSounds; s++)
		{
			const char *pLoadingCaption = m_Render ? Localize("Loading DDNet Client") : nullptr;
			const char *pLoadingContent = m_Render ? Localize("Loading sound files") : nullptr;

			for(int i = 0; i < g_pData->m_aSounds[s].m_NumSounds; i++)
			{
				if(State() == IJob::STATE_ABORTED)
				{
					if(m_StageSamples)
						DiscardStagedSamples();
					return;
				}

				auto &Sample = g_pData->m_aSounds[s].m_aSounds[i];
				const int SampleId = LoadSoundPackSample(m_SoundPack, Sample.m_pFilename, m_pGameClient->Storage(), m_pGameClient->Sound());
				if(m_StageSamples)
					m_vSampleIds[SampleIndex++] = SampleId;
				else
					Sample.m_Id = SampleId;
				if(SampleId == -1)
					Complete = false;
				// try to render a frame
				if(m_Render)
					m_pGameClient->m_Menus.RenderLoading(pLoadingCaption, pLoadingContent, 0);
			}

			if(m_Render)
				m_pGameClient->m_Menus.RenderLoading(pLoadingCaption, pLoadingContent, 1);
		}
	}
	catch(...)
	{
		if(m_StageSamples)
			DiscardStagedSamples();
		throw;
	}

	if(State() == IJob::STATE_ABORTED && m_StageSamples)
	{
		DiscardStagedSamples();
		return;
	}
	if(m_StageSamples)
		m_Complete = Complete;
}

void CSoundLoading::DiscardStagedSamples()
{
	for(const int SampleId : m_vSampleIds)
	{
		if(SampleId != -1)
			m_pGameClient->Sound()->UnloadSample(SampleId);
	}
	m_vSampleIds.clear();
}

void CSounds::UpdateChannels()
{
	const float NewGuiSoundVolume = g_Config.m_SndChatVolume / 100.0f;
	if(NewGuiSoundVolume != m_GuiSoundVolume)
	{
		m_GuiSoundVolume = NewGuiSoundVolume;
		Sound()->SetChannel(CSounds::CHN_GUI, m_GuiSoundVolume, 0.0f);
	}

	const float NewGameSoundVolume = g_Config.m_SndGameVolume / 100.0f;
	if(NewGameSoundVolume != m_GameSoundVolume)
	{
		m_GameSoundVolume = NewGameSoundVolume;
		Sound()->SetChannel(CSounds::CHN_WORLD, 0.9f * m_GameSoundVolume, 1.0f);
		Sound()->SetChannel(CSounds::CHN_GLOBAL, m_GameSoundVolume, 0.0f);
	}

	const float NewMapSoundVolume = g_Config.m_SndMapVolume / 100.0f;
	if(NewMapSoundVolume != m_MapSoundVolume)
	{
		m_MapSoundVolume = NewMapSoundVolume;
		Sound()->SetChannel(CSounds::CHN_MAPSOUND, m_MapSoundVolume, 1.0f);
	}

	const float NewBackgroundMusicVolume = g_Config.m_SndBackgroundMusicVolume / 100.0f;
	if(NewBackgroundMusicVolume != m_BackgroundMusicVolume)
	{
		m_BackgroundMusicVolume = NewBackgroundMusicVolume;
		Sound()->SetChannel(CSounds::CHN_MUSIC, m_BackgroundMusicVolume, 1.0f);
	}
}

int CSounds::GetSampleId(int SetId)
{
	if(!g_Config.m_SndEnable || !Sound()->IsSoundEnabled() || m_WaitForSoundJob || SetId < 0 || SetId >= g_pData->m_NumSounds)
		return -1;

	CDataSoundset *pSet = &g_pData->m_aSounds[SetId];
	if(!pSet->m_NumSounds)
		return -1;

	if(pSet->m_NumSounds == 1)
		return pSet->m_aSounds[0].m_Id;

	// return random one
	int Id;
	do
	{
		Id = rand() % pSet->m_NumSounds;
	} while(Id == pSet->m_Last);
	if(pSet->m_aSounds[Id].m_Id == -1)
	{
		// 另外还有已加载变体时，继续避开上次播放的变体。
		for(int Offset = 1; Offset < pSet->m_NumSounds; ++Offset)
		{
			const int Candidate = (Id + Offset) % pSet->m_NumSounds;
			if(Candidate == pSet->m_Last || pSet->m_aSounds[Candidate].m_Id == -1)
				continue;
			pSet->m_Last = Candidate;
			return pSet->m_aSounds[Candidate].m_Id;
		}
		return pSet->m_Last >= 0 ? pSet->m_aSounds[pSet->m_Last].m_Id : -1;
	}
	pSet->m_Last = Id;
	return pSet->m_aSounds[Id].m_Id;
}

void CSounds::OnInit()
{
	str_copy(m_aLoadedSoundPack, g_Config.m_SndPack, sizeof(m_aLoadedSoundPack));
	m_pReloadJob.reset();
	m_ReloadRestartPending = false;

	UpdateChannels();
	ClearQueue();

	// load sounds
	if(g_Config.m_ClThreadsoundloading)
	{
		try
		{
			m_pSoundJob = std::make_shared<CSoundLoading>(GameClient(), false);
			m_WaitForSoundJob = true;
		}
		catch(const std::bad_alloc &)
		{
			// 异步启动的进度总数未计入各声音组。
			m_WaitForSoundJob = false;
		}
		if(m_WaitForSoundJob)
			GameClient()->Engine()->AddJob(m_pSoundJob);
		else
			CSoundLoading(GameClient(), false).Run();
		GameClient()->m_Menus.RenderLoading(Localize("Loading DDNet Client"), Localize("Loading sound files"), 0);
	}
	else
	{
		CSoundLoading(GameClient(), true).Run();
		m_WaitForSoundJob = false;
	}
}

bool CSounds::StartReload(const char *pSoundPack)
{
	std::shared_ptr<CSoundLoading> pJob;
	try
	{
		pJob = std::make_shared<CSoundLoading>(GameClient(), false, true, pSoundPack);
	}
	catch(const std::bad_alloc &)
	{
		return false;
	}
	if(!Engine()->TryAddJob(pJob))
		return false;
	m_pReloadJob = std::move(pJob);
	return true;
}

bool CSounds::Reload()
{
	if(m_WaitForSoundJob)
	{
		if(m_pSoundJob && m_pSoundJob->Finished())
		{
			m_WaitForSoundJob = false;
		}
		else
		{
			return false;
		}
	}

	if(g_Config.m_SndPack[0] == '\0')
		return false;

	if(m_pReloadJob != nullptr)
	{
		if(!m_ReloadRestartPending && str_comp(m_pReloadJob->SoundPack(), g_Config.m_SndPack) == 0)
			return true;
		str_copy(m_aPendingSoundPack, g_Config.m_SndPack, sizeof(m_aPendingSoundPack));
		m_ReloadRestartPending = true;
		if(!m_pReloadJob->Finished())
			m_pReloadJob->Abort();
		return true;
	}

	return StartReload(g_Config.m_SndPack);
}

void CSounds::ApplyReload(const CSoundLoading &ReloadJob)
{
	Sound()->StopAll();
	GameClient()->m_MapSounds.StopAll();
	ClearQueue();

	const std::vector<int> &vSampleIds = ReloadJob.SampleIds();
	int TotalSamples = 0;
	for(int s = 0; s < g_pData->m_NumSounds; s++)
		TotalSamples += g_pData->m_aSounds[s].m_NumSounds;
	size_t SampleIndex = 0;
	bool LayoutMatched = vSampleIds.size() == static_cast<size_t>(TotalSamples);
	for(int s = 0; s < g_pData->m_NumSounds; s++)
	{
		for(int i = 0; i < g_pData->m_aSounds[s].m_NumSounds; i++)
		{
			const int NewSampleId = SampleIndex < vSampleIds.size() ? vSampleIds[SampleIndex++] : -1;
			int &SampleId = g_pData->m_aSounds[s].m_aSounds[i].m_Id;
			if(SampleId != -1 && SampleId != NewSampleId)
			{
				Sound()->UnloadSample(SampleId);
			}
			SampleId = NewSampleId;
		}
	}
	if(!LayoutMatched)
	{
		for(; SampleIndex < vSampleIds.size(); ++SampleIndex)
		{
			if(vSampleIds[SampleIndex] != -1)
				Sound()->UnloadSample(vSampleIds[SampleIndex]);
		}
	}

	UpdateChannels();
	if(LayoutMatched && ReloadJob.Complete())
		str_copy(m_aLoadedSoundPack, ReloadJob.SoundPack(), sizeof(m_aLoadedSoundPack));
	if(Client()->State() == IClient::STATE_OFFLINE && g_Config.m_SndEnable && g_Config.m_SndMusic)
		Enqueue(CHN_MUSIC, SOUND_MENU);
}

void CSounds::UpdateReload()
{
	if(m_pReloadJob == nullptr || !m_pReloadJob->Finished())
		return;

	const std::shared_ptr<CSoundLoading> pReloadJob = std::move(m_pReloadJob);
	m_pReloadJob.reset();
	if(!m_ReloadRestartPending && pReloadJob->State() == IJob::STATE_DONE)
		ApplyReload(*pReloadJob);
	else
		pReloadJob->DiscardStagedSamples();

	if(m_ReloadRestartPending)
	{
		m_ReloadRestartPending = false;
		StartReload(m_aPendingSoundPack);
	}
}

void CSounds::OnReset()
{
	if(GameClient()->ClientStateAtLeastOnline())
	{
		Sound()->StopAll();
		GameClient()->m_MapSounds.StopAll();
		ClearQueue();
	}
}

void CSounds::OnStateChange(int NewState, int OldState)
{
	if(NewState == IClient::STATE_ONLINE || NewState == IClient::STATE_DEMOPLAYBACK)
		OnReset();
	else if(OldState == IClient::STATE_ONLINE || OldState == IClient::STATE_DEMOPLAYBACK)
		ClearQueue();
}

void CSounds::OnRender()
{
	// check for sound initialisation
	if(m_WaitForSoundJob)
	{
		if(m_pSoundJob->Finished())
			m_WaitForSoundJob = false;
		else
			return;
	}

	UpdateReload();

	Sound()->SetListenerPosition(GameClient()->m_Camera.m_Center);
	UpdateChannels();

	// play sound from queue
	if(m_QueuePos > 0)
	{
		int64_t Now = time();
		if(m_QueueWaitTime <= Now)
		{
			Play(m_aQueue[0].m_Channel, m_aQueue[0].m_SetId, 1.0f);
			m_QueueWaitTime = Now + time_freq() * 3 / 10; // wait 300ms before playing the next one
			if(--m_QueuePos > 0)
				mem_move(m_aQueue, m_aQueue + 1, m_QueuePos * sizeof(CQueueEntry));
		}
	}
}

void CSounds::ClearQueue()
{
	mem_zero(m_aQueue, sizeof(m_aQueue));
	m_QueuePos = 0;
	m_QueueWaitTime = time();
}

void CSounds::Enqueue(int Channel, int SetId)
{
	if(GameClient()->m_SuppressEvents)
		return;
	if(m_QueuePos >= QUEUE_SIZE)
		return;
	if(Channel != CHN_MUSIC && g_Config.m_ClEditor)
		return;
	if(IsSoundMuted(SetId))
		return;

	m_aQueue[m_QueuePos].m_Channel = Channel;
	m_aQueue[m_QueuePos++].m_SetId = SetId;
}

void CSounds::PlayAndRecord(int Channel, int SetId, float Volume, vec2 Position)
{
	// TODO: Volume and position are currently not recorded for sounds played with this function
	// TODO: This also causes desync sounds during demo playback of demos recorded on high ping servers:
	//       https://github.com/ddnet/ddnet/issues/1282
	CNetMsg_Sv_SoundGlobal Msg;
	Msg.m_SoundId = SetId;
	Client()->SendPackMsgActive(&Msg, MSGFLAG_NOSEND | MSGFLAG_RECORD);

	PlayAt(Channel, SetId, Volume, Position);
}

void CSounds::Play(int Channel, int SetId, float Volume)
{
	if(g_Config.m_DbgPredictEvents)
		dbg_msg("pred_event", "snd-out play ch=%d sound=%d", Channel, SetId);
	if(IsSoundMuted(SetId))
		return;
	PlaySample(Channel, GetSampleId(SetId), 0, Volume);
}

void CSounds::PlayAt(int Channel, int SetId, float Volume, vec2 Position)
{
	if(g_Config.m_DbgPredictEvents)
		dbg_msg("pred_event", "snd-out playat ch=%d sound=%d pos=%.1f,%.1f", Channel, SetId, Position.x, Position.y);
	if(IsSoundMuted(SetId))
		return;
	PlaySampleAt(Channel, GetSampleId(SetId), 0, Volume, Position);
}

void CSounds::Stop(int SetId)
{
	if(m_WaitForSoundJob || SetId < 0 || SetId >= g_pData->m_NumSounds)
		return;

	const CDataSoundset *pSet = &g_pData->m_aSounds[SetId];
	for(int i = 0; i < pSet->m_NumSounds; i++)
		if(pSet->m_aSounds[i].m_Id != -1)
			Sound()->Stop(pSet->m_aSounds[i].m_Id);
}

bool CSounds::IsPlaying(int SetId)
{
	if(m_WaitForSoundJob || SetId < 0 || SetId >= g_pData->m_NumSounds)
		return false;

	const CDataSoundset *pSet = &g_pData->m_aSounds[SetId];
	for(int i = 0; i < pSet->m_NumSounds; i++)
		if(pSet->m_aSounds[i].m_Id != -1 && Sound()->IsPlaying(pSet->m_aSounds[i].m_Id))
			return true;
	return false;
}

ISound::CVoiceHandle CSounds::PlaySample(int Channel, int SampleId, int Flags, float Volume)
{
	if(GameClient()->m_SuppressEvents || (Channel == CHN_MUSIC && !g_Config.m_SndMusic) || SampleId == -1)
		return ISound::CVoiceHandle();

	if(Channel == CHN_MUSIC)
		Flags |= ISound::FLAG_LOOP;

	return Sound()->Play(Channel, SampleId, Flags, Volume);
}

ISound::CVoiceHandle CSounds::PlaySampleAt(int Channel, int SampleId, int Flags, float Volume, vec2 Position)
{
	if(GameClient()->m_SuppressEvents || (Channel == CHN_MUSIC && !g_Config.m_SndMusic) || SampleId == -1)
		return ISound::CVoiceHandle();

	if(Channel == CHN_MUSIC)
		Flags |= ISound::FLAG_LOOP;

	return Sound()->PlayAt(Channel, SampleId, Flags, Volume, Position);
}
