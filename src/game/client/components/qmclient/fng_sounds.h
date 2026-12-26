#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_FNG_SOUNDS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_FNG_SOUNDS_H

#include "fng.h"

#include <game/client/component.h>

class CQmFngSounds : public CComponent
{
	QmFng::CFeedback m_Feedback;
	std::array<int, static_cast<int>(QmFng::ECue::COUNT)> m_aSamples;

	bool Active() const;
	void PlayCue(QmFng::ECue Cue);

public:
	CQmFngSounds() { m_aSamples.fill(-1); }
	int Sizeof() const override { return sizeof(*this); }

	void OnInit() override;
	void OnReset() override;
	void OnShutdown() override;
	void OnNewSnapshot() override;
	void OnMessage(int MsgType, void *pRawMsg) override;
};

#endif
