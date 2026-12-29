#ifndef GAME_CLIENT_COMPONENTS_MAPSOUNDS_H
#define GAME_CLIENT_COMPONENTS_MAPSOUNDS_H

#include "map_sound_source_queue.h"

#include <game/client/component.h>
#include <game/mapitems.h>

#include <cstdint>
#include <memory>
#include <vector>

class CQmMapSoundDecodeJob;

class CMapSounds : public CComponent
{
	int m_aSounds[MAX_MAPSOUNDS];
	int m_Count;

	std::vector<SMapSoundSource> m_vSourceQueue;
	std::unique_ptr<ISound::CVoiceUpdateCache> m_pUpdateCache;
	CMapSoundActivity m_Activity;
	std::shared_ptr<CQmMapSoundDecodeJob> m_pDecodeJob;
	float m_MapSoundTime = 0.0f;
	bool m_HasVoices = false;
	bool m_DecodeReady = true;
	bool m_DecodeWarning = false;
	void Clear();
	void FinishLoading();
	bool SoundEnabled() const;

public:
	CMapSounds();
	~CMapSounds() override;
	int Sizeof() const override { return sizeof(*this); }

	void Play(int Channel, int SoundId);
	void PlayAt(int Channel, int SoundId, vec2 Position);
	void StopAll();

	void OnMapLoad() override;
	void OnShutdown() override { Clear(); }
	bool PollDecode();
	bool DecodeReady() const { return m_DecodeReady; }
	void OnRender() override;
	void OnStateChange(int NewState, int OldState) override;
};

#endif // GAME_CLIENT_COMPONENTS_MAPSOUNDS_H
