#include "mapsounds.h"

#include <base/log.h>

#include <engine/demo.h>
#include <engine/engine.h>
#include <engine/shared/config.h>
#include <engine/shared/datafile.h>
#include <engine/shared/jobs.h>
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
#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>
#include <thread>
#include <utility>

class CQmMapSoundDecodeJob final : public IJob
{
public:
	struct SInput
	{
		int m_SoundIndex = -1;
		int m_NameIndex = -1;
		int m_DataIndex = -1;
		bool m_External = false;
	};

private:
	ISound *m_pSound;
	IStorage *m_pStorage;
	std::string m_MapPath;
	std::vector<SInput> m_vInputs;
	std::vector<int> m_vSampleIds;
	std::atomic<bool> m_InlineComplete = false;
	int64_t m_StartNs = time_get_nanoseconds().count();
	int64_t m_EndNs = 0;

protected:
	void Run() override { Decode(); }

public:
	CQmMapSoundDecodeJob(ISound *pSound, IStorage *pStorage, const char *pMapPath, std::vector<SInput> &&vInputs) :
		m_pSound(pSound),
		m_pStorage(pStorage),
		m_MapPath(pMapPath),
		m_vInputs(std::move(vInputs)),
		m_vSampleIds(m_vInputs.size(), -1)
	{
		Abortable(true);
	}

	void Decode()
	{
		CDataFileReader Map;
		if(State() != STATE_ABORTED && Map.Open(m_pStorage, m_MapPath.c_str(), IStorage::TYPE_ALL_OR_ABSOLUTE))
		{
			for(size_t Index = 0; Index < m_vInputs.size() && State() != STATE_ABORTED; ++Index)
			{
				const SInput &Input = m_vInputs[Index];
				try
				{
					const char *pName = Map.GetDataString(Input.m_NameIndex);
					if(Input.m_External)
					{
						char aPath[IO_MAX_PATH_LENGTH];
						if(pName && pName[0] && str_length(pName) <= (int)(sizeof(aPath) - sizeof("mapres/.opus")))
						{
							str_format(aPath, sizeof(aPath), "mapres/%s.opus", pName);
							m_vSampleIds[Index] = m_pSound->LoadOpus(aPath);
						}
					}
					else
					{
						const int Size = Map.GetDataSize(Input.m_DataIndex);
						if(Size > 0)
							if(const auto *pData = Map.GetData(Input.m_DataIndex))
								m_vSampleIds[Index] = m_pSound->LoadOpusFromMem(pData, Size, false, pName ? pName : "(error)");
						Map.UnloadData(Input.m_DataIndex);
					}
				}
				catch(...)
				{
					m_vSampleIds[Index] = -1;
				}
			}
		}
		else if(State() != STATE_ABORTED)
			log_error("mapsounds", "Could not reopen map for sound decoding: '%s'.", m_MapPath.c_str());
		m_EndNs = time_get_nanoseconds().count();
		m_InlineComplete.store(true, std::memory_order_release);
	}

	bool Ready() const { return m_InlineComplete.load(std::memory_order_acquire) || Finished(); }
	bool InlineComplete() const { return m_InlineComplete.load(std::memory_order_acquire); }
	const std::vector<SInput> &Inputs() const { return m_vInputs; }
	const std::vector<int> &SampleIds() const { return m_vSampleIds; }
	double ElapsedMs() const { return (m_EndNs - m_StartNs) / 1000000.0; }
};

static float s_MapSoundTime = 0.0f;

CMapSounds::CMapSounds()
{
	m_Count = 0;
	std::fill(std::begin(m_aSounds), std::end(m_aSounds), -1);
}

CMapSounds::~CMapSounds()
{
	while((m_pDecodeJob && !m_pDecodeJob->Ready()) || std::any_of(m_vRetiredDecodeJobs.begin(), m_vRetiredDecodeJobs.end(), [](const auto &pJob) { return pJob && !pJob->Ready(); }))
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	if(Sound())
	{
		for(int Index = 0; Index < m_Count; ++Index)
			Sound()->UnloadSample(m_aSounds[Index]);
		if(m_pDecodeJob)
			for(int SampleId : m_pDecodeJob->SampleIds())
				Sound()->UnloadSample(SampleId);
		for(const auto &pJob : m_vRetiredDecodeJobs)
			if(pJob)
				for(int SampleId : pJob->SampleIds())
					Sound()->UnloadSample(SampleId);
	}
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
	for(auto &Source : m_vSourceQueue)
	{
		if(Source.m_Voice.IsValid())
		{
			Sound()->StopVoice(Source.m_Voice);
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
		m_DecodeReady = true;
		if(!PrepareMapSoundSourceQueue(*Layers(), std::span<const int>(m_aSounds, m_Count), m_vSourceQueue))
			m_DecodeWarning = true;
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
		return;
	}
	m_DecodeReady = false;
	try
	{
		m_pDecodeJob = std::make_shared<CQmMapSoundDecodeJob>(Sound(), Storage(), Client()->GetCurrentMapPath(), std::move(vInputs));
	}
	catch(const std::bad_alloc &)
	{
		m_DecodeWarning = true;
		m_DecodeReady = true;
	}
	if(m_pDecodeJob)
	{
		if(Client()->State() != IClient::STATE_LOADING)
			m_pDecodeJob->Decode();
		else if(!Engine()->TryAddJob(m_pDecodeJob))
		{
			m_pDecodeJob.reset();
			m_DecodeWarning = true;
			m_DecodeReady = true;
		}
		if(m_pDecodeJob && QmPerfEnabled())
		{
			char aPayload[192];
			str_format(aPayload, sizeof(aPayload), "event=map_sounds_decode_start count=%zu", m_pDecodeJob->Inputs().size());
			QmPerfLogPayloadForce("perf/connect", aPayload, Client());
		}
	}
	if(m_DecodeReady)
	{
		if(!PrepareMapSoundSourceQueue(*Layers(), std::span<const int>(m_aSounds, m_Count), m_vSourceQueue))
			m_DecodeWarning = true;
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
	PollDecode();
}

bool CMapSounds::PollDecode()
{
	for(auto It = m_vRetiredDecodeJobs.begin(); It != m_vRetiredDecodeJobs.end();)
	{
		if(!(*It)->Ready())
		{
			++It;
			continue;
		}
		for(int SampleId : (*It)->SampleIds())
			Sound()->UnloadSample(SampleId);
		if(QmPerfEnabled())
		{
			char aPayload[192];
			str_format(aPayload, sizeof(aPayload), "event=map_sounds_decode_canceled count=%zu duration_ms=%.3f", (*It)->Inputs().size(), (*It)->ElapsedMs());
			QmPerfLogPayloadForce("perf/connect", aPayload, Client());
		}
		It = m_vRetiredDecodeJobs.erase(It);
	}
	if(m_DecodeReady || !m_pDecodeJob || !m_pDecodeJob->Ready())
		return m_DecodeReady;
	if(!m_pDecodeJob->InlineComplete() && m_pDecodeJob->State() != IJob::STATE_DONE)
		m_DecodeWarning = true;
	const auto &vInputs = m_pDecodeJob->Inputs();
	const auto &vSampleIds = m_pDecodeJob->SampleIds();
	for(size_t Index = 0; Index < vInputs.size() && Index < vSampleIds.size(); ++Index)
	{
		const int SoundIndex = vInputs[Index].m_SoundIndex;
		if(SoundIndex < 0 || SoundIndex >= m_Count)
		{
			Sound()->UnloadSample(vSampleIds[Index]);
			m_DecodeWarning = true;
			continue;
		}
		m_aSounds[SoundIndex] = vSampleIds[Index];
		m_DecodeWarning |= m_aSounds[SoundIndex] < 0;
	}
	m_DecodeReady = true;
	if(!PrepareMapSoundSourceQueue(*Layers(), std::span<const int>(m_aSounds, m_Count), m_vSourceQueue))
	{
		m_DecodeWarning = true;
		log_error("mapsounds", "Failed to prepare map sound sources.");
	}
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
	if(QmPerfEnabled())
	{
		char aPayload[192];
		str_format(aPayload, sizeof(aPayload), "event=map_sounds_decode_complete count=%zu duration_ms=%.3f", vInputs.size(), m_pDecodeJob->ElapsedMs());
		QmPerfLogPayloadForce("perf/connect", aPayload, Client());
	}
	m_pDecodeJob.reset();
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

	bool DemoPlayerPaused = Client()->State() == IClient::STATE_DEMOPLAYBACK && DemoPlayer()->BaseInfo()->m_Paused;
	if(!SoundEnabled())
	{
		for(auto &Source : m_vSourceQueue)
		{
			if(Source.m_Voice.IsValid())
			{
				Sound()->StopVoice(Source.m_Voice);
				Source.m_Voice = ISound::CVoiceHandle();
			}
		}
		return;
	}

	if(const auto *pGameInfo = GameClient()->m_Snap.m_pGameInfoObj; !m_vSourceQueue.empty() && pGameInfo)
	{
		const std::int64_t RoundStartTick = pGameInfo->m_RoundStartTick;
		const float TickSpeed = static_cast<float>(Client()->GameTickSpeed());
		s_MapSoundTime = mix(static_cast<float>(Client()->PrevGameTick(g_Config.m_ClDummy) - RoundStartTick) / TickSpeed,
			static_cast<float>(Client()->GameTick(g_Config.m_ClDummy) - RoundStartTick) / TickSpeed,
			Client()->IntraGameTick(g_Config.m_ClDummy));
	}

	// enqueue sounds
	for(auto &Source : m_vSourceQueue)
	{
		const CSoundSource &SoundSource = Source.m_Source;
		const float Offset = s_MapSoundTime - SoundSource.m_TimeDelay;
		if(!DemoPlayerPaused && Offset >= 0.0f && SoundEnabled() && (g_Config.m_GfxHighDetail || !Source.m_HighDetail))
		{
			if(Source.m_Voice.IsValid())
			{
				// currently playing, set offset
				Sound()->SetVoiceTimeOffset(Source.m_Voice, Offset);
			}
			else
			{
				// need to enqueue
				int Flags = 0;
				if(SoundSource.m_Loop)
					Flags |= ISound::FLAG_LOOP;
				if(!SoundSource.m_Pan)
					Flags |= ISound::FLAG_NO_PANNING;

				Source.m_Voice = GameClient()->m_Sounds.PlaySampleAt(CSounds::CHN_MAPSOUND, m_aSounds[Source.m_Sound], Flags, 1.0f, vec2(fx2f(SoundSource.m_Position.x), fx2f(SoundSource.m_Position.y)));
				Sound()->SetVoiceTimeOffset(Source.m_Voice, Offset);
				Sound()->SetVoiceFalloff(Source.m_Voice, SoundSource.m_Falloff / 255.0f);
				switch(SoundSource.m_Shape.m_Type)
				{
				case CSoundShape::SHAPE_CIRCLE:
				{
					Sound()->SetVoiceCircle(Source.m_Voice, SoundSource.m_Shape.m_Circle.m_Radius);
					break;
				}

				case CSoundShape::SHAPE_RECTANGLE:
				{
					Sound()->SetVoiceRectangle(Source.m_Voice, fx2f(SoundSource.m_Shape.m_Rectangle.m_Width), fx2f(SoundSource.m_Shape.m_Rectangle.m_Height));
					break;
				}
				};
			}
		}
		else
		{
			// stop voice
			Sound()->StopVoice(Source.m_Voice);
			Source.m_Voice = ISound::CVoiceHandle();
		}
	}

	CEnvelopeState &EnvEvaluator = GameClient()->m_MapLayersBackground.EnvEvaluator();
	EnvEvaluator.Update();

	const vec2 Center = GameClient()->m_Camera.m_Center;
	for(const auto &Source : m_vSourceQueue)
	{
		if(!Source.m_Voice.IsValid())
			continue;

		const CSoundSource &SoundSource = Source.m_Source;
		ColorRGBA Position = ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f);
		EnvEvaluator.EnvelopeEval(SoundSource.m_PosEnvOffset, SoundSource.m_PosEnv, Position, 2);

		float x = fx2f(SoundSource.m_Position.x) + Position.r;
		float y = fx2f(SoundSource.m_Position.y) + Position.g;

		x += Center.x * (1.0f - Source.m_pGroup->m_ParallaxX / 100.0f);
		y += Center.y * (1.0f - Source.m_pGroup->m_ParallaxY / 100.0f);

		x -= Source.m_pGroup->m_OffsetX;
		y -= Source.m_pGroup->m_OffsetY;

		Sound()->SetVoicePosition(Source.m_Voice, vec2(x, y));

		ColorRGBA Volume = ColorRGBA(1.0f, 0.0f, 0.0f, 0.0f);
		EnvEvaluator.EnvelopeEval(SoundSource.m_SoundEnvOffset, SoundSource.m_SoundEnv, Volume, 1);

		Sound()->SetVoiceVolume(Source.m_Voice, std::clamp(Volume.r, 0.0f, 1.0f));
	}
}

void CMapSounds::Clear()
{
	s_MapSoundTime = 0.0f;
	if(m_pDecodeJob)
	{
		if(m_pDecodeJob->Ready())
		{
			for(int SampleId : m_pDecodeJob->SampleIds())
				Sound()->UnloadSample(SampleId);
		}
		else
		{
			m_pDecodeJob->Abort();
			try
			{
				m_vRetiredDecodeJobs.push_back(std::move(m_pDecodeJob));
			}
			catch(const std::bad_alloc &)
			{
				while(!m_pDecodeJob->Ready())
					std::this_thread::sleep_for(std::chrono::milliseconds(1));
				for(int SampleId : m_pDecodeJob->SampleIds())
					Sound()->UnloadSample(SampleId);
			}
		}
		m_pDecodeJob.reset();
	}
	// unload all samples
	m_vSourceQueue.clear();
	for(int i = 0; i < m_Count; i++)
	{
		Sound()->UnloadSample(m_aSounds[i]);
		m_aSounds[i] = -1;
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
