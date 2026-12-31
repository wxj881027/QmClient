/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */

#include "sounds.h"

#include <base/dbg.h>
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

#include <algorithm>
#include <new>
#include <span>
#include <utility>

CSoundLoading::CSoundLoading(CGameClient *pGameClient, bool Render, bool StageSamples, const char *pSoundPack) :
	m_pGameClient(pGameClient),
	m_Render(Render),
	m_StageSamples(StageSamples),
	m_SoundPack(pSoundPack != nullptr ? pSoundPack : g_Config.m_SndPack)
{
	Abortable(true);
	if(m_StageSamples)
	{
		// 只在主线程记录当前包的编号。后台解码期间游戏继续使用原包。
		size_t Total = 0;
		for(int s = 0; s < g_pData->m_NumSounds; ++s)
			Total += g_pData->m_aSounds[s].m_NumSounds;
		m_vStagedSamples.reserve(Total);
		for(int s = 0; s < g_pData->m_NumSounds; ++s)
			for(int i = 0; i < g_pData->m_aSounds[s].m_NumSounds; ++i)
				m_vStagedSamples.push_back({g_pData->m_aSounds[s].m_aSounds[i].m_Id, {}});
	}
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

static ISound::CDecodedSample PrepareSoundPackSample(const CSoundPack &SoundPack, const char *pFilename, IStorage *pStorage, ISound *pSound, const IJob *pJob, const ISound::CDecodedSample *pPrevious)
{
	if(!pSound->IsSoundEnabled())
		return {};
	char aPath[IO_MAX_PATH_LENGTH];
	const char *pLoadFilename;
	try
	{
		pLoadFilename = SoundPack.Resolve(pFilename, pStorage, aPath, sizeof(aPath));
	}
	catch(const std::bad_alloc &)
	{
		// Windows 路径查询的分配失败只影响当前样本。
		return {};
	}
	const auto Format = str_endswith_nocase(pLoadFilename, ".opus") ? ISound::ESampleFormat::OPUS : ISound::ESampleFormat::WAVPACK;
	return pSound->PrepareSampleFile(pLoadFilename, IStorage::TYPE_ALL, Format, pJob, pPrevious);
}

void CSoundLoading::Run()
{
	auto *pSound = m_pGameClient->Sound();
	auto *pStorage = m_pGameClient->Storage();
	// 暂存持有不可变 PCM，不占混音槽。失败、异常和取消都在工作线程释放本轮已解码数据。
	std::vector<ISound::SSoundPackSample> vStaged;
	if(m_StageSamples)
	{
		vStaged.swap(m_vStagedSamples);
		pSound->SnapshotSoundPack(vStaged);
	}

	size_t Index = 0;
	for(int s = 0; s < g_pData->m_NumSounds; s++)
	{
		const char *pLoadingCaption = m_Render ? Localize("Loading DDNet Client") : nullptr;
		const char *pLoadingContent = m_Render ? Localize("Loading sound files") : nullptr;
		for(int i = 0; i < g_pData->m_aSounds[s].m_NumSounds; i++)
		{
			if(State() == IJob::STATE_ABORTED)
				return;
			auto &Sample = g_pData->m_aSounds[s].m_aSounds[i];
			const auto *pPrevious = m_StageSamples ? &vStaged[Index].m_Sample : nullptr;
			auto Decoded = PrepareSoundPackSample(m_SoundPack, Sample.m_pFilename, pStorage, pSound, this, pPrevious);
			if(m_StageSamples)
			{
				if(!Decoded.IsLoaded())
					return;
				vStaged[Index++].m_Sample = std::move(Decoded);
			}
			else
				Sample.m_Id = pSound->RegisterSample(Decoded);
			if(m_Render)
				m_pGameClient->m_Menus.RenderLoading(pLoadingCaption, pLoadingContent, 0);
		}
		// 首次加载时，整组变体的编号全部写完才允许主线程选样。重载仍须整包交换。
		if(!m_StageSamples)
			m_ReadySets.store(s + 1, std::memory_order_release);
		if(m_Render)
			m_pGameClient->m_Menus.RenderLoading(pLoadingCaption, pLoadingContent, 1);
	}
	if(m_StageSamples && State() != IJob::STATE_ABORTED)
		m_vStagedSamples = std::move(vStaged);
}

bool CSoundLoading::PublishSoundPack()
{
	// 主线程复核准备期间的样本绑定。设备检查、缺项补位和整包交换是一次事务。
	if(m_vStagedSamples.empty())
		return false;
	size_t Index = 0;
	for(int s = 0; s < g_pData->m_NumSounds; ++s)
		for(int i = 0; i < g_pData->m_aSounds[s].m_NumSounds; ++i)
		{
			if(Index >= m_vStagedSamples.size() || m_vStagedSamples[Index].m_Id != g_pData->m_aSounds[s].m_aSounds[i].m_Id)
				return false;
			++Index;
		}
	if(Index != m_vStagedSamples.size() || !m_pGameClient->Sound()->ReplaceSoundPack(m_vStagedSamples))
		return false;

	Index = 0;
	for(int s = 0; s < g_pData->m_NumSounds; ++s)
		for(int i = 0; i < g_pData->m_aSounds[s].m_NumSounds; ++i)
			g_pData->m_aSounds[s].m_aSounds[i].m_Id = m_vStagedSamples[Index++].m_Id;
	m_vStagedSamples.clear();
	return true;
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

bool CSounds::IsSetReady(int SetId) const
{
	return SetId >= 0 && SetId < g_pData->m_NumSounds && (!m_pSoundJob || m_pSoundJob->IsSetReady(SetId));
}

int CSounds::GetSampleId(int SetId)
{
	if(!g_Config.m_SndEnable || !Sound()->IsSoundEnabled() || !IsSetReady(SetId))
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
			m_pSoundJob->NotifyOnCompletion(UpdateSignal());
		}
		catch(const std::bad_alloc &)
		{
			// 异步启动的进度总数未计入各声音组。
			m_pSoundJob.reset();
		}
		if(!m_pSoundJob || !Engine()->TryAddJob(m_pSoundJob))
		{
			m_pSoundJob.reset();
			CSoundLoading(GameClient(), false).Run();
		}
		else if(!UpdateSignal())
			RequestUpdate();
		GameClient()->m_Menus.RenderLoading(Localize("Loading DDNet Client"), Localize("Loading sound files"), 0);
	}
	else
		CSoundLoading(GameClient(), true).Run();
}

bool CSounds::InitialLoadFinished()
{
	if(!m_pSoundJob)
		return true;
	if(!m_pSoundJob->Finished())
		return false;
	m_pSoundJob.reset();
	return true;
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
	pJob->NotifyOnCompletion(UpdateSignal());
	if(!Engine()->TryAddJob(pJob))
		return false;
	m_pReloadJob = std::move(pJob);
	if(!UpdateSignal())
		RequestUpdate();
	return true;
}

bool CSounds::Reload()
{
	if(!InitialLoadFinished())
		return false;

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

void CSounds::ApplyReload(CSoundLoading &ReloadJob)
{
	if(!ReloadJob.PublishSoundPack())
		return;
	GameClient()->m_MapSounds.StopAll();
	ClearQueue();

	UpdateChannels();
	str_copy(m_aLoadedSoundPack, ReloadJob.SoundPack(), sizeof(m_aLoadedSoundPack));
	if(Client()->State() == IClient::STATE_OFFLINE && g_Config.m_SndEnable && g_Config.m_SndMusic)
		Enqueue(CHN_MUSIC, SOUND_MENU);
}

void CSounds::UpdateReload()
{
	if(m_pReloadJob == nullptr || !m_pReloadJob->Finished())
		return;

	const std::shared_ptr<CSoundLoading> pReloadJob = std::move(m_pReloadJob);
	if(!m_ReloadRestartPending && pReloadJob->State() == IJob::STATE_DONE)
		ApplyReload(*pReloadJob);

	if(m_ReloadRestartPending)
	{
		m_ReloadRestartPending = false;
		StartReload(m_aPendingSoundPack);
	}
}

void CSounds::OnShutdown()
{
	const auto aIds = m_BindSwitchSounds.Release();
	if(ISound *pSound = Sound(); pSound && std::any_of(aIds.begin(), aIds.end(), [](int Id) { return Id >= 0; }))
		pSound->UnloadSamples(aIds);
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

void CSounds::OnUpdate()
{
	if(InitialLoadFinished())
		UpdateReload();
	DispatchQueue();
	SetUpdateActive(!m_Queue.Empty() || (!UpdateSignal() && (m_pSoundJob || m_pReloadJob)));
}

void CSounds::OnRender()
{
	// 镜头在绘制阶段更新。保留仅绘制时的交接机会，更新和绘制共用同一队列。
	Sound()->SetListenerPosition(GameClient()->m_Camera.m_Center);
	UpdateChannels();
	if(!m_Queue.Empty() || (m_pSoundJob && m_pSoundJob->Finished()) || (m_pReloadJob && m_pReloadJob->Finished()))
		OnUpdate();
}

void CSounds::DispatchQueue()
{
	if(m_Queue.Empty())
		return;

	m_Queue.Dispatch(time(), [this](int Channel, int SetId) {
		if(!IsSetReady(SetId))
			return false;
		// 等待期间可能关闭声音，或已由其他菜单入口启动了同一首循环音乐。
		if((Channel == CHN_GLOBAL && !g_Config.m_SndGame) || (Channel == CHN_MUSIC && IsPlaying(SetId)))
			return true;
		Play(Channel, SetId, 1.0f);
		return true;
	});
}

void CSounds::ClearQueue()
{
	m_Queue.Clear();
}

void CSounds::Enqueue(int Channel, int SetId)
{
	if(GameClient()->m_SuppressEvents || SetId < 0 || SetId >= g_pData->m_NumSounds)
		return;
	if(Channel != CHN_MUSIC && g_Config.m_ClEditor)
		return;
	if(IsSoundMuted(SetId) || (Channel == CHN_GLOBAL && !g_Config.m_SndGame))
		return;

	// 第一条就绪消息当场交给混音器，后续消息仍按游戏或录像时钟间隔播放。
	if(m_Queue.Push(Channel, SetId))
	{
		DispatchQueue();
		if(!m_Queue.Empty())
			RequestUpdate();
	}
}

void CSounds::PlayAndRecord(int Channel, int SetId, float Volume, vec2 Position)
{
	// 先让声卡看到本次反馈，再处理录像消息。静音时仍按原规则记录。
	PlayAt(Channel, SetId, Volume, Position);

	// TODO: Volume and position are currently not recorded for sounds played with this function
	// TODO: This also causes desync sounds during demo playback of demos recorded on high ping servers:
	//       https://github.com/ddnet/ddnet/issues/1282
	CNetMsg_Sv_SoundGlobal Msg;
	Msg.m_SoundId = SetId;
	Client()->SendPackMsgActive(&Msg, MSGFLAG_NOSEND | MSGFLAG_RECORD);
}

void CSounds::SetBindSwitchPreload(bool Enabled)
{
	if(!Enabled)
	{
		m_BindSwitchSounds.CancelPreparation();
		return;
	}
	// 只在可听见工作台点击声时预备，不改变静音、切换设备或运行中调节音量后的播放规则。
	if(!g_Config.m_SndEnable || !g_Config.m_SndVolume || !g_Config.m_SndChatVolume || !GameClient() || GameClient()->m_SuppressEvents ||
		!Sound() || !Sound()->IsSoundEnabled() || !Engine())
		return;
	m_BindSwitchSounds.Prepare([this](const auto &pJob) { return Engine()->TryAddJob(pJob); });
}

void CSounds::PlayBindSwitch(qm_bind_studio::ESwitchSoundVariant Variant)
{
	ISound *pSound = Sound();
	if(!pSound || !pSound->IsSoundEnabled() || GameClient()->m_SuppressEvents)
		return;
	const int SampleId = m_BindSwitchSounds.Resolve(Variant, [pSound](std::span<const int16_t> Pcm, const char *pName) {
		return pSound->LoadRawPcmFromMem(Pcm.data(), static_cast<int64_t>(Pcm.size()), 48000, 1, false, pName);
	});
	if(SampleId >= 0)
		PlaySample(CHN_GUI, SampleId, 0, 0.42f);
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
	if(!IsSetReady(SetId))
		return;

	const CDataSoundset *pSet = &g_pData->m_aSounds[SetId];
	for(int i = 0; i < pSet->m_NumSounds; i++)
		if(pSet->m_aSounds[i].m_Id != -1)
			Sound()->Stop(pSet->m_aSounds[i].m_Id);
}

bool CSounds::IsPlaying(int SetId)
{
	if(!IsSetReady(SetId))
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

	UpdateChannels();
	if(Channel == CHN_MUSIC)
		Flags |= ISound::FLAG_LOOP;

	return Sound()->Play(Channel, SampleId, Flags, Volume);
}

ISound::CVoiceHandle CSounds::PlaySampleAt(int Channel, int SampleId, int Flags, float Volume, vec2 Position, const ISound::SVoiceStart *pStart)
{
	if(GameClient()->m_SuppressEvents || (Channel == CHN_MUSIC && !g_Config.m_SndMusic) || SampleId == -1)
		return ISound::CVoiceHandle();

	UpdateChannels();
	if(Channel == CHN_MUSIC)
		Flags |= ISound::FLAG_LOOP;

	return Sound()->PlayAt(Channel, SampleId, Flags, Volume, Position, pStart);
}
