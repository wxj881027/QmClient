#ifndef GAME_CLIENT_PREDICTION_INPUT_STEP_H
#define GAME_CLIENT_PREDICTION_INPUT_STEP_H

#include "entities/character.h"
#include "gameworld.h"
#include "pre_input_history.h"

#include <optional>

// 直接输入发生在世界向前走一拍之前。长帧跨过多拍时只取已经发布的最近共同起点，
// 不使用包含下一锤的预览，也不能把画面里已提前的主号与常规拍的分身相减。
inline std::optional<vec2> QpiPairDirection(int Local, int Partner, int Origin, int SnapshotTick, int PublishedTick, CGameWorld &Snapshot, CGameWorld &Regular)
{
	const auto Read = [Local, Partner](CGameWorld &World) -> std::optional<vec2> {
		const auto *pLocal = World.GetCharacterById(Local);
		const auto *pPartner = World.GetCharacterById(Partner);
		if(!pLocal || !pPartner || pLocal == pPartner)
			return std::nullopt;
		return pLocal->Core()->m_Pos - pPartner->Core()->m_Pos;
	};
	if(PublishedTick > SnapshotTick && PublishedTick <= Origin && Regular.GameTick() == PublishedTick)
	{
		if(const auto Direction = Read(Regular))
			return Direction;
	}
	if(SnapshotTick >= 0 && Snapshot.GameTick() == SnapshotTick && SnapshotTick <= Origin)
		return Read(Snapshot);
	return std::nullopt;
}

// 只在一次模拟调用内借用输入页。直接输入、预测输入和同拍对照分支共享已经排好序的记录，
// 角色指针则必须从各自世界重新取得。消息改写或玩家离开时版本号使旧引用立即失效。
class CPreInputPlayback
{
	struct SEntry
	{
		int m_Id;
		const CNetObj_PlayerInput *m_pInput;
	};
	const CQmPreInputHistory *m_pHistory;
	int m_MainId;
	int m_DummyId;
	int m_Tick = -1;
	uint64_t m_Revision = 0;
	int m_Count = 0;
	SEntry m_aEntries[MAX_CLIENTS];

public:
	CPreInputPlayback(const CQmPreInputHistory *pHistory, int MainId, int DummyId) :
		m_pHistory(pHistory), m_MainId(MainId), m_DummyId(DummyId)
	{
	}

	CPreInputPlayback(const CPreInputPlayback &) = delete;
	CPreInputPlayback &operator=(const CPreInputPlayback &) = delete;

	void operator()(int Tick, bool Direct, CGameWorld &World)
	{
		if(!m_pHistory)
			return;
		if(m_Tick != Tick || m_Revision != m_pHistory->Revision())
		{
			m_Tick = Tick;
			m_Revision = m_pHistory->Revision();
			m_Count = 0;
			m_pHistory->ForEach(Tick, [&](int Id, const CNetObj_PlayerInput &Input) {
				if(Id != m_MainId && Id != m_DummyId)
					m_aEntries[m_Count++] = {Id, &Input};
			});
		}
		for(int i = 0; i < m_Count; ++i)
		{
			const auto &Entry = m_aEntries[i];
			auto *pChar = World.GetCharacterById(Entry.m_Id);
			if(!pChar)
				continue;
			if(Direct)
				pChar->OnDirectInput(Entry.m_pInput);
			else
				pChar->OnPredictedInput(Entry.m_pInput);
		}
	}
};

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
		const bool WithDummy = m_pDummy && pDummy;
		if(WithDummy && m_DummyFirst)
			pDummy->OnDirectInput(m_pDummy);
		if(m_pMain)
			Main.OnDirectInput(m_pMain);
		if(WithDummy && !m_DummyFirst)
			pDummy->OnDirectInput(m_pDummy);

		PreInputs(Tick, true, World);
		World.m_GameTick = Tick;
		if(m_pMain)
			Main.OnPredictedInput(m_pMain);
		if(WithDummy)
			pDummy->OnPredictedInput(m_pDummy);
		PreInputs(Tick, false, World);
	}
};

template<typename F>
[[nodiscard]] bool QmFinishRegularPredictionTick(CGameWorld &World, CGameWorld &FastInputWorld, int FinalTickRegular, F &&HandleEvents, bool ForkFastInput = true)
{
	const int Tick = World.GameTick();
	if(Tick > FinalTickRegular)
		return true;

	HandleEvents(Tick);
	// 常规末 tick 先消费事件。快速输入只在独立子世界继续，不再回拷常规世界。
	return Tick != FinalTickRegular || !ForkFastInput || FastInputWorld.ForkFastInput(World);
}

#endif
