#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_PRACTICE_PREDICT_PUBLISH_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_PRACTICE_PREDICT_PUBLISH_H

#include "practice_predict_plan.h"

#include <engine/shared/protocol.h>

#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/gameworld.h>
#include <game/client/prediction/render_frame.h>
#include <game/gamecore.h>

// 预测状态写回：把一份 CGameWorld 与世界计划铺到渲染/预测读取面。
//
// 两条预测循环和五个快照入口（启用、延迟接入分身、进入旁观、暂停冻结、
// 复位）过去各自手写同一组赋值，漏写一处就会让镜头插值或分身预测抖一帧。
// 这里用模板接收目标槽位，生产代码传 CGameClient 适配器，行为测试传
// 记录结构；写回规则本身只在这里维护。
//
// TSink 需要提供：
//   CGameWorld &PredictedWorld();
//   CPredictionRenderFrame &PreviousPrediction();
//   CCharacterCore &PredictedChar();
//   SPreviousPrediction &PredictedPrevChar();
//   CCharacterCore &ClientPredicted(int ClientId);
//   SPreviousPrediction &ClientPrevPredicted(int ClientId);
// 预测 tick 由参数单独传入：CGameClient 的这个字段是私有的，只有友元
// CFastPractice 能写，避免模板反过来要求扩大客户端公开面。

template<typename TSink>
bool QmPublishPracticeFrame(TSink &Sink, CGameWorld &World, bool CopyWorldToPredicted)
{
	return World.PublishPracticeFrame(Sink.PreviousPrediction(), CopyWorldToPredicted ? &Sink.PredictedWorld() : nullptr);
}

template<typename TSink>
bool QmPublishPracticeWorldSnapshot(TSink &Sink, CGameWorld &World, int LocalClientId, int DummyClientId, int &PredictedTick)
{
	if(!QmPublishPracticeFrame(Sink, World, true))
		return false;
	if(CCharacter *pLocalChar = World.GetCharacterById(LocalClientId))
	{
		const CCharacterCore Core = pLocalChar->GetCore();
		Sink.PredictedChar() = Core;
		Sink.PredictedPrevChar() = SPreviousPrediction::Capture(Core);
		Sink.ClientPredicted(LocalClientId) = Core;
		Sink.ClientPrevPredicted(LocalClientId) = Sink.PredictedPrevChar();
	}
	if(DummyClientId >= 0)
	{
		if(CCharacter *pDummyChar = World.GetCharacterById(DummyClientId))
		{
			const CCharacterCore Core = pDummyChar->GetCore();
			Sink.ClientPredicted(DummyClientId) = Core;
			Sink.ClientPrevPredicted(DummyClientId) = SPreviousPrediction::Capture(Core);
		}
	}
	PredictedTick = World.GameTick();
	return true;
}

template<typename TSink>
bool QmPublishPracticePredictionBeforeStep(TSink &Sink, CGameWorld &World, const SPracticePredictTickPlan &Plan, int Tick, bool CopyWorldToPredicted, int LocalClientId)
{
	const SPracticePublishActions Actions = QmResolvePracticePublishActions(Plan, Tick);
	if(Actions.m_CapturePreviousFrame && !QmPublishPracticeFrame(Sink, World, CopyWorldToPredicted))
		return false;
	if(Actions.m_PublishPrevRole)
	{
		if(CCharacter *pLocalChar = World.GetCharacterById(LocalClientId))
		{
			Sink.PredictedPrevChar() = SPreviousPrediction::Capture(*pLocalChar->Core());
			Sink.ClientPrevPredicted(LocalClientId) = Sink.PredictedPrevChar();
		}
	}
	if(Actions.m_PublishPrevOthers)
	{
		World.VisitCharacters([&](int Id, const CCharacter &Character) {
			if(Id != LocalClientId || !Actions.m_PublishPrevRole)
				Sink.ClientPrevPredicted(Id) = SPreviousPrediction::Capture(*Character.Core());
		});
	}
	return true;
}

template<typename TSink>
void QmPublishPracticePredictionAfterStep(TSink &Sink, CGameWorld &World, const SPracticePredictTickPlan &Plan, int Tick, int LocalClientId)
{
	const SPracticePublishActions Actions = QmResolvePracticePublishActions(Plan, Tick);
	if(Actions.m_PublishPredRole)
	{
		if(CCharacter *pLocalChar = World.GetCharacterById(LocalClientId))
		{
			Sink.PredictedChar() = pLocalChar->GetCore();
			Sink.ClientPredicted(LocalClientId) = Sink.PredictedChar();
		}
	}
	if(Actions.m_PublishPredOthers)
	{
		World.VisitCharacters([&](int Id, const CCharacter &Character) {
			if(Id != LocalClientId || !Actions.m_PublishPredRole)
				Sink.ClientPredicted(Id) = Character.GetCore();
		});
	}
}

inline void QmPublishPracticePredictedPosition(CPracticePositionHistory &History, CGameWorld &World, int ClientId, int Tick)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	if(CCharacter *pChar = World.GetCharacterById(ClientId))
		History.Record(Tick, pChar->Core()->m_Pos);
}

#endif
