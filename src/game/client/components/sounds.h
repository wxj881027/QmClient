/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_SOUNDS_H
#define GAME_CLIENT_COMPONENTS_SOUNDS_H

#include <base/time.h>
#include <base/vmath.h>

#include <engine/shared/jobs.h>
#include <engine/sound.h>

#include <game/client/component.h>
#include <game/client/components/qmclient/bind_switch_sound.h>
#include <game/client/sound_pack.h>

#include <array>
#include <atomic>
#include <vector>

class CSoundLoading : public IJob
{
	CGameClient *m_pGameClient;
	bool m_Render;
	bool m_StageSamples;
	const CSoundPack m_SoundPack;
	std::atomic<int> m_ReadySets{0};
	std::vector<ISound::SSoundPackSample> m_vStagedSamples;

public:
	CSoundLoading(CGameClient *pGameClient, bool Render, bool StageSamples = false, const char *pSoundPack = nullptr);
	void Run() override; // NOLINT(misc-override-with-different-visibility)

	const char *SoundPack() const { return m_SoundPack.Name(); }
	bool PublishSoundPack();
	bool IsSetReady(int SetId) const { return SetId >= 0 && SetId < m_ReadySets.load(std::memory_order_acquire); }
};

class CSounds : public COnDemandUpdateComponent
{
public:
	// sound channels
	enum
	{
		CHN_GUI = 0,
		CHN_MUSIC,
		CHN_WORLD,
		CHN_GLOBAL,
		CHN_MAPSOUND,
	};

	// 只有夺旗提示和菜单音乐使用间隔队列。普通世界音效直接提交给混音器。
	class CQueue
	{
		struct SEntry
		{
			int m_Channel;
			int m_SetId;
		};
		std::array<SEntry, 32> m_aEntries{};
		size_t m_Head = 0;
		size_t m_Count = 0;
		int64_t m_LastDispatch = -1;

	public:
		bool Empty() const { return m_Count == 0; }

		void Clear()
		{
			m_Head = m_Count = 0;
			m_LastDispatch = -1;
		}

		bool Push(int Channel, int SetId)
		{
			if(m_Count == m_aEntries.size())
				return false;
			if(Channel == CHN_MUSIC)
			{
				for(size_t i = 0; i < m_Count; ++i)
				{
					const auto &Entry = m_aEntries[(m_Head + i) % m_aEntries.size()];
					if(Entry.m_Channel == Channel && Entry.m_SetId == SetId)
						return false;
				}
			}
			m_aEntries[(m_Head + m_Count) % m_aEntries.size()] = {Channel, SetId};
			++m_Count;
			return true;
		}

		template<typename F>
		void Dispatch(int64_t Now, F &&Consume)
		{
			// 结束离屏录制后可能回到较早的实时时钟，不能继续等旧时钟的期限。
			if(Empty() || (m_LastDispatch >= 0 && Now >= m_LastDispatch && Now - m_LastDispatch < time_freq() * 3 / 10))
				return;
			const auto &Entry = m_aEntries[m_Head];
			if(!Consume(Entry.m_Channel, Entry.m_SetId))
				return;
			m_Head = (m_Head + 1) % m_aEntries.size();
			--m_Count;
			m_LastDispatch = Now;
		}
	};

private:
	CQueue m_Queue;
	qm_bind_studio::CSwitchSoundCache m_BindSwitchSounds;
	std::shared_ptr<CSoundLoading> m_pSoundJob;
	std::shared_ptr<CSoundLoading> m_pReloadJob;
	bool m_ReloadRestartPending = false;
	char m_aPendingSoundPack[sizeof(CConfig::m_SndPack)] = "";
	char m_aLoadedSoundPack[sizeof(CConfig::m_SndPack)] = "";

	void UpdateChannels();
	void DispatchQueue();
	bool IsSetReady(int SetId) const;
	bool InitialLoadFinished();
	bool StartReload(const char *pSoundPack);
	void UpdateReload();
	void ApplyReload(CSoundLoading &ReloadJob);
	int GetSampleId(int SetId);

	float m_GuiSoundVolume = -1.0f;
	float m_GameSoundVolume = -1.0f;
	float m_MapSoundVolume = -1.0f;
	float m_BackgroundMusicVolume = -1.0f;

public:
	int Sizeof() const override { return sizeof(*this); }
	void OnInit() override;
	void OnShutdown() override;
	void OnReset() override;
	void OnStateChange(int NewState, int OldState) override;
	void OnUpdate() override;
	void OnRender() override;

	bool Reload();
	bool IsReloading() const { return m_pReloadJob != nullptr || m_ReloadRestartPending; }
	const char *LoadedSoundPack() const { return m_aLoadedSoundPack; }

	void ClearQueue();
	void Enqueue(int Channel, int SetId);
	void SetBindSwitchPreload(bool Enabled);
	void PlayBindSwitch(qm_bind_studio::ESwitchSoundVariant Variant);
	void Play(int Channel, int SetId, float Volume);
	void PlayAt(int Channel, int SetId, float Volume, vec2 Position);
	void PlayAndRecord(int Channel, int SetId, float Volume, vec2 Position);
	void Stop(int SetId);
	bool IsPlaying(int SetId);

	ISound::CVoiceHandle PlaySample(int Channel, int SampleId, int Flags, float Volume);
	ISound::CVoiceHandle PlaySampleAt(int Channel, int SampleId, int Flags, float Volume, vec2 Position, const ISound::SVoiceStart *pStart = nullptr);
};

#endif
