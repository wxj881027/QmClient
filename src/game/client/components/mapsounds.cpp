#include "mapsounds.h"

#include "map_sound_decode_job.h"

#include <base/log.h>

#include <engine/demo.h>
#include <engine/engine.h>
#include <engine/shared/config.h>
#include <engine/sound.h>

#include <game/client/components/camera.h>
#include <game/client/components/sounds.h>
#include <game/client/gameclient.h>
#include <game/collision.h>
#include <game/layers.h>
#include <game/localization.h>
#include <game/map/map_render_items.h>
#include <game/mapitems.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <exception>
#include <new>
#include <utility>

CMapSounds::CMapSounds()
{
	m_Count = 0;
	std::fill(std::begin(m_aSounds), std::end(m_aSounds), -1);
}

CMapSounds::~CMapSounds()
{
	Clear();
}

void CMapSounds::Play(int Channel, int SoundId)
{
	if(!SoundEnabled() || !Layers()->Map())
		return;
	if(SoundId < 0 || SoundId >= m_Count)
		return;

	GameClient()->m_Sounds.PlaySample(Channel, m_aSounds[SoundId], 0, 1.0f);
}

void CMapSounds::PlayAt(int Channel, int SoundId, vec2 Position)
{
	if(!SoundEnabled() || !Layers()->Map())
		return;
	if(SoundId < 0 || SoundId >= m_Count)
		return;

	GameClient()->m_Sounds.PlaySampleAt(Channel, m_aSounds[SoundId], 0, 1.0f, Position);
}

void CMapSounds::StopAll()
{
	m_Activity.Wake();
	if(!m_HasVoices)
		return;
	m_HasVoices = false;
	for(auto &Source : m_vSourceQueue)
	{
		if(Source.m_Voice.IsValid())
		{
			if(!Source.m_Finished)
				Sound()->StopVoice(Source.m_Voice);
			Source.m_Finished = false;
			Source.m_Voice = ISound::CVoiceHandle();
		}
	}
}

void CMapSounds::OnMapLoad()
{
	IMap *pMap = Kernel()->RequestInterface<IMap>();

	Clear();

	if(!Sound()->IsSoundEnabled())
		return;

	// load samples
	int Start;
	pMap->GetType(MAPITEMTYPE_SOUND, &Start, &m_Count);

	m_Count = std::clamp<int>(m_Count, 0, MAX_MAPSOUNDS);

	std::vector<CQmMapSoundDecodeJob::SInput> vInputs;
	bool ShowWarning = false;
	try
	{
		vInputs.reserve(m_Count);
		for(int Index = 0; Index < m_Count; ++Index)
		{
			const auto Item = MapRenderItems::ReadSound(*pMap, Start + Index);
			if(!Item)
			{
				log_error("mapsounds", "Failed to load map sound %d: invalid header.", Index);
				ShowWarning = true;
				continue;
			}
			vInputs.push_back({Index, Item->m_SoundName, Item->m_SoundData, Item->m_External != 0});
		}
	}
	catch(const std::bad_alloc &)
	{
		ShowWarning = true;
	}

	m_DecodeWarning = ShowWarning;
	if(vInputs.empty())
	{
		FinishLoading();
		return;
	}

	const bool Demo = GameClient()->IsPreparingDemoMap();
	const bool Live = Client()->State() == IClient::STATE_LOADING;
	try
	{
		m_pDecodeJob = std::make_shared<CQmMapSoundDecodeJob>(Sound(), Storage(), Client()->GetCurrentMapPath(), std::move(vInputs), Demo);
		m_DecodeReady = false;
		if(QmPerfEnabled())
		{
			char aPayload[192];
			str_format(aPayload, sizeof(aPayload), "event=map_sounds_decode_start count=%zu", m_pDecodeJob->Count());
			QmPerfLogPayloadForce("perf/connect", aPayload, Client());
		}
		// 独立合影等没有加载循环，仍在调用返回前交付；普通回放准备期间允许刷新加载画面。
		if(!Live && !Demo)
			m_pDecodeJob->DecodeInline();
		else if(!Engine()->TryAddJob(m_pDecodeJob))
			m_pDecodeJob = m_pDecodeJob->DecodeRejectedInline();
	}
	catch(const std::exception &)
	{
		m_pDecodeJob.reset();
		m_DecodeWarning = true;
		FinishLoading();
		return;
	}
	if(Demo && !m_pDecodeJob->Ready())
	{
		GameClient()->PrepareDemoMapResources([this](auto Deadline) {
			if(m_pDecodeJob)
				m_pDecodeJob->WaitForDemoFrame(Deadline);
			return PollDecode();
		});
	}
	else
		PollDecode();
}

void CMapSounds::FinishLoading()
{
	m_DecodeReady = true;
	if(!PrepareMapSoundSourceQueue(*Layers(), std::span<const int>(m_aSounds, m_Count), m_vSourceQueue))
	{
		m_DecodeWarning = true;
		log_error("mapsounds", "Failed to prepare map sound sources.");
	}
	// 每个物理声部最多一条校验记录。内存不足时照常通过同步路径更新，不影响声音。
	if(!m_vSourceQueue.empty())
		m_pUpdateCache.reset(new(std::nothrow) ISound::CVoiceUpdateCache);
	if(m_DecodeWarning)
	{
		try
		{
			Client()->AddWarning(SWarning(Localize("Some map sounds could not be loaded. Check the local console for details.")));
		}
		catch(...)
		{
		}
	}
}

bool CMapSounds::PollDecode()
{
	if(m_DecodeReady || !m_pDecodeJob || !m_pDecodeJob->Ready())
		return m_DecodeReady;
	auto pJob = std::move(m_pDecodeJob);
	m_DecodeWarning |= !pJob->Publish(std::span<int>(m_aSounds, m_Count));
	FinishLoading();
	if(QmPerfEnabled())
	{
		char aPayload[192];
		str_format(aPayload, sizeof(aPayload), "event=map_sounds_decode_complete count=%zu duration_ms=%.3f", pJob->Count(), pJob->ElapsedMs());
		QmPerfLogPayloadForce("perf/connect", aPayload, Client());
	}
	return true;
}

void CMapSounds::OnRender()
{
	// 加载中换图时可能没有状态切换回调，但旧图层已经被清除。
	if(m_Count > 0 && !Layers()->Map())
	{
		Clear();
		return;
	}

	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;

	if(m_vSourceQueue.empty())
		return;
	if(!SoundEnabled())
	{
		StopAll();
		return;
	}

	if(const auto *pGameInfo = GameClient()->m_Snap.m_pGameInfoObj)
	{
		const std::int64_t RoundStartTick = pGameInfo->m_RoundStartTick;
		const float TickSpeed = static_cast<float>(Client()->GameTickSpeed());
		m_MapSoundTime = mix(static_cast<float>(Client()->PrevGameTick(g_Config.m_ClDummy) - RoundStartTick) / TickSpeed,
			static_cast<float>(Client()->GameTick(g_Config.m_ClDummy) - RoundStartTick) / TickSpeed,
			Client()->IntraGameTick(g_Config.m_ClDummy));
	}
	if(Client()->State() == IClient::STATE_DEMOPLAYBACK && DemoPlayer()->BaseInfo()->m_Paused)
	{
		StopAll();
		return;
	}

	const bool HighDetail = g_Config.m_GfxHighDetail != 0;
	if(!m_Activity.BeginFrame(m_MapSoundTime, HighDetail))
		return;
	CMapSoundFrame Frame(GameClient()->m_MapLayersBackground.EnvEvaluator());
	std::array<ISound::SVoiceUpdate, ISound::VOICE_BATCH_SIZE> aUpdates;
	size_t Count = 0;
	const auto Flush = [&] {
		if(Count)
		{
			Sound()->UpdateVoices({aUpdates.data(), Count}, m_pUpdateCache.get());
			Count = 0;
		}
	};

	// 声源计算不持有混音锁。保持启动和停止的顺序，连续播放的声道一次交接时间、位置和音量。
	m_HasVoices = false;
	for(auto &Source : m_vSourceQueue)
	{
		const CSoundSource &SoundSource = *Source.m_pSource;
		const float Offset = m_MapSoundTime - SoundSource.m_TimeDelay;
		const bool Enabled = HighDetail || !Source.m_HighDetail;
		if(!(Offset >= 0.0f) || !Enabled)
		{
			if(Enabled)
				m_Activity.WaitUntil(SoundSource.m_TimeDelay);
			if(Source.m_Voice.IsValid())
			{
				if(!Source.m_Finished)
				{
					Flush();
					Sound()->StopVoice(Source.m_Voice);
				}
				Source.m_Finished = false;
				Source.m_Voice = {};
			}
			continue;
		}

		// 已播完的一次性声音不再反复计算包络。停止、回到延迟之前或重新进入该层时仍可再次播放。
		if(Source.m_Finished)
		{
			m_Activity.Finished(SoundSource.m_TimeDelay);
			m_HasVoices = true;
			continue;
		}
		// 播放中的来源和启动失败的来源都要逐帧重试，包括声部暂时用尽的情况。
		m_Activity.Wake();
		if(!Source.m_Voice.IsValid() && !Sound()->HasFreeVoice())
			continue;
		const vec2 Position = Frame.LocalPosition(SoundSource);
		const float Volume = Frame.Volume(SoundSource);
		if(!Source.m_Voice.IsValid())
		{
			// 与已有声部的更新保持顺序。首次混音即可看到最终位置、形状和时间，避免先按默认值播放一块。
			Flush();
			const int Flags = (SoundSource.m_Loop ? ISound::FLAG_LOOP : 0) | (SoundSource.m_Pan ? 0 : ISound::FLAG_NO_PANNING);
			ISound::SVoiceStart Start;
			const auto &Group = *Source.m_pGroup;
			if(Group.m_ParallaxX != 100 || Group.m_ParallaxY != 100 || Group.m_OffsetX || Group.m_OffsetY)
				Start.m_Projection = MapSoundProjection(Group);
			Start.m_TimeOffset = Offset;
			Start.m_Falloff = SoundSource.m_Falloff / 255.0f;
			switch(SoundSource.m_Shape.m_Type)
			{
			case CSoundShape::SHAPE_CIRCLE:
				Start.m_Circle.m_Radius = SoundSource.m_Shape.m_Circle.m_Radius;
				break;
			case CSoundShape::SHAPE_RECTANGLE:
				Start.m_Shape = ISound::SHAPE_RECTANGLE;
				Start.m_Rectangle = {fx2f(SoundSource.m_Shape.m_Rectangle.m_Width), fx2f(SoundSource.m_Shape.m_Rectangle.m_Height)};
				break;
			}
			Source.m_Voice = GameClient()->m_Sounds.PlaySampleAt(CSounds::CHN_MAPSOUND, m_aSounds[Source.m_Sound], Flags,
				std::isfinite(Volume) ? Volume : 1.0f, Position, &Start);
			if(!Source.m_Voice.IsValid())
				continue;
		}
		else
		{
			aUpdates[Count++] = {Source.m_Voice, Offset, Position, Volume, &Source.m_Finished};
			if(Count == aUpdates.size())
				Flush();
		}
		m_HasVoices = true;
	}
	Flush();
}

void CMapSounds::Clear()
{
	m_Activity.Wake();
	m_MapSoundTime = 0.0f;
	m_HasVoices = false;
	if(m_pDecodeJob)
	{
		if(!m_pDecodeJob->Ready())
			m_pDecodeJob->Abort();
		if(QmPerfEnabled())
		{
			char aPayload[192];
			str_format(aPayload, sizeof(aPayload), "event=map_sounds_decode_discarded count=%zu elapsed_ms=%.3f", m_pDecodeJob->Count(), m_pDecodeJob->ElapsedMs());
			QmPerfLogPayloadForce("perf/connect", aPayload, Client());
		}
		m_pDecodeJob.reset();
	}
	// unload all samples
	m_vSourceQueue.clear();
	m_pUpdateCache.reset();
	if(m_Count > 0)
	{
		Sound()->UnloadSamples({m_aSounds, static_cast<size_t>(m_Count)});
		std::fill_n(m_aSounds, m_Count, -1);
	}
	m_Count = 0;
	m_DecodeReady = true;
	m_DecodeWarning = false;
}

bool CMapSounds::SoundEnabled() const
{
	return g_Config.m_SndEnable && g_Config.m_SndGame && !g_Config.m_ClSndMuteMapSound;
}

void CMapSounds::OnStateChange(int NewState, int OldState)
{
	if(NewState < IClient::STATE_ONLINE)
		Clear();
}
