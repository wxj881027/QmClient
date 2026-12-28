#ifndef GAME_CLIENT_PREDICTION_INPUT_STEP_H
#define GAME_CLIENT_PREDICTION_INPUT_STEP_H

#include "entities/character.h"
#include "gameworld.h"

// 联网、快速练习和只读预测分支使用同一顺序。直接输入仍发生在世界时钟推进之前，
// 主号与分身只有在直接输入阶段按角色编号决定先后。
struct SPredictionInputs
{
	const CNetObj_PlayerInput *m_pMain;
	const CNetObj_PlayerInput *m_pDummy;
	bool m_DummyFirst;

	template<typename TPreInputs>
	void Apply(CGameWorld &World, int Tick, CCharacter &Main, CCharacter *pDummy, TPreInputs &&PreInputs) const
	{
		if(m_DummyFirst)
			pDummy->OnDirectInput(m_pDummy);
		if(m_pMain)
			Main.OnDirectInput(m_pMain);
		if(m_pDummy && !m_DummyFirst)
			pDummy->OnDirectInput(m_pDummy);

		PreInputs(Tick, true, World);
		World.m_GameTick = Tick;
		if(m_pMain)
			Main.OnPredictedInput(m_pMain);
		if(m_pDummy)
			pDummy->OnPredictedInput(m_pDummy);
		PreInputs(Tick, false, World);
	}
};

#endif
