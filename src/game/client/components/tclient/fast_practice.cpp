/* Copyright © 2026 BestProject Team */
#include "fast_practice.h"

#include <base/math.h>
#include <base/system.h>
#include <base/vmath.h>

#include <engine/shared/config.h>

#include <generated/client_data.h>

#include <game/client/animstate.h>
#include <game/client/components/binds.h>
#include <game/client/components/ghost.h>
#include <game/client/components/particles.h>
#include <game/client/components/qmclient/map_mechanism_builder.h>
#include <game/client/components/qmclient/modes.h>
#include <game/client/components/qmclient/practice_branch_state.h>
#include <game/client/components/qmclient/practice_cursor.h>
#include <game/client/components/qmclient/practice_predict_publish.h>
#include <game/client/components/qmclient/practice_rescue.h>
#include <game/client/components/qmclient/practice_tick_shift.h>
#include <game/client/components/qmclient/practice_timeline.h>
#include <game/client/components/qmclient/snapshot_entities.h>
#include <game/client/gameclient.h>
#include <game/client/laser_data.h>
#include <game/client/pickup_data.h>
#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/entities/door.h>
#include <game/client/prediction/entities/dragger.h>
#include <game/client/prediction/entities/laser.h>
#include <game/client/prediction/entities/pickup.h>
#include <game/client/prediction/entities/plasma.h>
#include <game/client/prediction/entities/practice_light.h>
#include <game/client/prediction/entities/projectile.h>
#include <game/client/prediction/input_step.h>
#include <game/client/projectile_data.h>
#include <game/gamecore.h>
#include <game/mapitems.h>
#include <game/penalty_sampling.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <limits>
#include <new>

namespace
{
	// 预测写回的 CGameClient 适配器：模板只认字段槽位，不依赖客户端类型。
	class CPracticePredictStateSink
	{
	public:
		explicit CPracticePredictStateSink(CGameClient *pGameClient) :
			m_pGameClient(pGameClient) {}

		CGameWorld &PredictedWorld() { return m_pGameClient->m_PredictedWorld; }
		CPredictionRenderFrame &PreviousPrediction() { return m_pGameClient->m_PreviousPrediction; }
		CCharacterCore &PredictedChar() { return m_pGameClient->m_PredictedChar; }
		SPreviousPrediction &PredictedPrevChar() { return m_pGameClient->m_PredictedPrevChar; }
		CCharacterCore &ClientPredicted(int ClientId) { return m_pGameClient->m_Predictions.Current(ClientId); }
		SPreviousPrediction &ClientPrevPredicted(int ClientId) { return m_pGameClient->m_Predictions.Previous(ClientId); }

	private:
		CGameClient *m_pGameClient;
	};

	// 两个预测循环共用的分身锤瞄准：让分身朝向本体所在方向挥锤。
	void ApplyDummyHammerAim(CCharacter *pLocalChar, CCharacter *pDummyChar, CNetObj_PlayerInput &DummyInput)
	{
		const vec2 Dir = pLocalChar->Core()->m_Pos - pDummyChar->Core()->m_Pos;
		DummyInput.m_TargetX = (int)Dir.x;
		DummyInput.m_TargetY = (int)Dir.y;
		if(DummyInput.m_TargetX == 0 && DummyInput.m_TargetY == 0)
			DummyInput.m_TargetY = -1;
	}

	void StepPracticeWorld(CPreInputPlayback &PreInputs, CGameWorld &World, int Tick, CCharacter *pLocalChar, CCharacter *pDummyChar, const CNetObj_PlayerInput *pLocalInput, const CNetObj_PlayerInput *pDummyInput, int FreezeReferenceTick)
	{
		pLocalChar->m_CanMoveInFreeze = g_Config.m_ClPredictFreeze == 2 && FreezeReferenceTick - 1 - FreezeReferenceTick % 2 <= Tick;
		if(pDummyChar)
			pDummyChar->m_CanMoveInFreeze = false;

		const bool DummyFirst = pLocalInput && pDummyInput && pDummyChar && pDummyChar->GetCid() < pLocalChar->GetCid();
		SPredictionInputs{pLocalInput, pDummyInput, DummyFirst}.Apply(World, Tick, *pLocalChar, pDummyChar, PreInputs);
	}

	bool IsFrozenState(const CCharacter *pChar)
	{
		if(!pChar)
			return false;
		const CCharacterCore &Core = *pChar->Core();
		return QmPracticeIsFrozenForRescue(pChar->m_FreezeTime, Core.m_DeepFrozen, Core.m_LiveFrozen, Core.m_FreezeEnd);
	}

	void AddProjectileHitEffect(CGameClient *pGameClient, vec2 Pos, vec2 Direction)
	{
		if(!pGameClient || pGameClient->m_SuppressEvents)
			return;

		CParticle Particle;
		Particle.SetDefault();
		Particle.m_Spr = SPRITE_PART_HIT01;
		Particle.m_Pos = Pos;
		Particle.m_LifeSpan = 0.18f;
		Particle.m_StartSize = 56.0f;
		Particle.m_EndSize = 0.0f;
		Particle.m_Rot = length(Direction) > 0.001f ? angle(Direction) + pi : random_angle();
		Particle.m_Color.a = 0.85f;
		Particle.m_StartAlpha = 0.85f;
		Particle.m_Collides = false;
		pGameClient->m_Particles.Add(CParticles::GROUP_EXPLOSIONS, &Particle);
	}

	vec2 CalcTrackedProjectilePos(const CProjectileData &Proj, int Tick, int TickSpeed, const CTuningParams *pTuning)
	{
		float Curvature = 0.0f;
		float Speed = 0.0f;
		if(Proj.m_Type == WEAPON_GRENADE)
		{
			Curvature = pTuning->m_GrenadeCurvature;
			Speed = pTuning->m_GrenadeSpeed;
		}
		else if(Proj.m_Type == WEAPON_SHOTGUN)
		{
			Curvature = pTuning->m_ShotgunCurvature;
			Speed = pTuning->m_ShotgunSpeed;
		}
		else
		{
			Curvature = pTuning->m_GunCurvature;
			Speed = pTuning->m_GunSpeed;
		}

		const float Ct = std::max(0.0f, (Tick - Proj.m_StartTick) / (float)TickSpeed);
		return CalcPos(Proj.m_StartPos, Proj.m_StartVel, Curvature, Speed, Ct);
	}

	// 弹丸消失时的落地/命中反馈。普通预测和旁观分支共用，避免 /spec 期间
	// 枪/霰弹命中粒子与非 DDNet 爆炸反馈缺失。
	void ApplyTrackedProjectileEndFeedback(CGameClient *pGameClient, CGameWorld &World, const CProjectileData &TrackedProj, int Tick)
	{
		const int TickSpeed = pGameClient->Client()->GameTickSpeed();
		const int TuneZone = std::clamp(TrackedProj.m_TuneZone, 0, NUM_TUNEZONES - 1);
		const CTuningParams *pTuning = pGameClient->GetTuning(TuneZone);
		const vec2 PrevPos = CalcTrackedProjectilePos(TrackedProj, Tick - 1, TickSpeed, pTuning);
		const vec2 CurPos = CalcTrackedProjectilePos(TrackedProj, Tick, TickSpeed, pTuning);
		vec2 ImpactPos = CurPos;
		pGameClient->Collision()->IntersectLine(PrevPos, CurPos, &ImpactPos, nullptr);

		if(TrackedProj.m_Explosive || TrackedProj.m_Type == WEAPON_GRENADE)
		{
			// DDNet 预测世界会为爆炸创建标准预测事件，由统一消费路径播放。
			// 非 DDNet 世界没有该事件，保留练习模式原有的即时反馈。
			if(!World.m_WorldConfig.m_IsDDRace)
			{
				if(!pGameClient->m_SuppressEvents)
					pGameClient->m_Effects.Explosion(ImpactPos, pGameClient->OtherTeamAlpha(TrackedProj.m_Owner));
				if(g_Config.m_SndGame && !pGameClient->m_SuppressEvents)
					pGameClient->m_Sounds.PlayAndRecord(CSounds::CHN_WORLD, SOUND_GRENADE_EXPLODE, 1.0f, ImpactPos);
			}
		}
		else
		{
			AddProjectileHitEffect(pGameClient, ImpactPos, CurPos - PrevPos);
		}
	}
} // namespace

void CFastPractice::ConFastPracticeToggle(IConsole::IResult *pResult, void *pUserData)
{
	(void)pResult;
	auto *pSelf = static_cast<CFastPractice *>(pUserData);
	pSelf->Toggle();
}

void CFastPractice::ResetPracticeState()
{
	m_DuoPracticeRescue.Reset();
	m_Enabled = false;
	SetRenderActive(false);
	m_Clock = {};
	m_aLastFeedbackTick.fill(-1);
	m_RequireDummy = false;
	m_PracticeRunTicks = 0;
	// 下一次进入练习是新的分支时间线，事件屏障从零开始。
	m_EventBarrierTick = -1;
	m_EnableLocalConn = -1;
	m_EnableLocalClientId = -1;
	m_EnableDummyClientId = -1;
	m_PracticeWorldInitialized = false;
	m_SpectatingBranch = false;
	m_SpectateMode = EPracticeSpectateMode::NONE;
	m_LocalSpec = false;
	m_aBranchSpecHidden.fill(false);
	m_HasDummyAnchor = false;
	m_HasPendingLocalTee = false;
	m_PendingLocalTee = {};
	m_PracticeBranchLive = false;
	m_BranchParticipants = {};
	// 换图、重进和 OnReset 不一定经过 Disable，录制状态也必须在这里结束。
	m_Recorder.End(GameClient()->m_LocalWorld);
	m_TransientFailureTicks = 0;
	m_InputLock.Reset();
	m_MainAnchor = {};
	m_DummyAnchor = {};
	std::fill(std::begin(m_aPracticePrevCoreValid), std::end(m_aPracticePrevCoreValid), false);
	m_aPracticeInputFilterStates = {};
	// 退出/重开练习时预测世界还可能是分支世界的副本，里面排队的音效与特效
	// 属于练习时间线。不清掉的话，下一帧正常预测会把最后一枪/爆炸带进主世界，
	// 表现为退出瞬间莫名开枪或冒出粒子。
	GameClient()->m_PredictedWorld.m_PredictedEvents.Clear();
	GameClient()->m_FastInputWorld.m_PredictedEvents.Clear();
	GameClient()->m_ExtraPredictedWorld.m_PredictedEvents.Clear();
	GameClient()->m_PredSmoothingWorld.m_PredictedEvents.Clear();
	m_ProjectileImpacts = {};
	m_PracticeBaseWorld.Clear();
	// 分支里的门在销毁时会清掉共享 CCollision 上的门碰撞端点；主世界的门
	// 需要立即重新装回，否则退出练习后要等下一次快照才恢复实体碰撞。
	GameClient()->m_GameWorld.ResetDoorCollision(GameClient()->m_GameWorld.GameTickSpeed());
	// 退出练习即销毁分支，重开快照随分支一起丢弃；下次进入重新采样。
	m_PracticeStartWorld.Clear();
	ResetAttackTickHistory();
	ResetCommandState();
}

void CFastPractice::ResetCommandState()
{
	for(auto &State : m_aPracticeCommandState)
		State = {};
}

void CFastPractice::OnReset()
{
	ResetPracticeState();
}

void CFastPractice::OnMapLoad()
{
	ResetPracticeState();
}

void CFastPractice::OnStateChange(int NewState, int OldState)
{
	(void)OldState;
	if(NewState == IClient::STATE_OFFLINE || NewState == IClient::STATE_CONNECTING || NewState == IClient::STATE_LOADING)
	{
		InvalidateBufferedInputState();
		ResetPracticeState();
	}
}

bool CFastPractice::CanEnable() const
{
	if(Client()->State() != IClient::STATE_ONLINE)
		return false;

	if(!GameClient()->m_Snap.m_pLocalInfo || !GameClient()->m_Snap.m_pLocalCharacter)
		return false;

	if(GameClient()->m_Snap.m_SpecInfo.m_Active || GameClient()->m_Snap.m_pLocalInfo->m_Team == TEAM_SPECTATORS)
		return false;

	if(GameClient()->m_Snap.m_pGameInfoObj && (GameClient()->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_PAUSED))
		return false;

	const int LocalClientId = GameClient()->m_Snap.m_LocalClientId;
	if(LocalClientId < 0 || LocalClientId >= MAX_CLIENTS)
		return false;

	if(!GameClient()->m_Snap.m_aCharacters[LocalClientId].m_Active || GameClient()->m_aClients[LocalClientId].m_Paused)
		return false;

	const int ActiveConn = g_Config.m_ClDummy ? IClient::CONN_DUMMY : IClient::CONN_MAIN;
	const int ActiveClientId = GameClient()->m_aLocalIds[ActiveConn];
	if(ActiveClientId >= 0 && ActiveClientId < MAX_CLIENTS)
	{
		if(!GameClient()->m_Snap.m_aCharacters[ActiveClientId].m_Active || GameClient()->m_aClients[ActiveClientId].m_Paused)
			return false;
	}

	return true;
}

int CFastPractice::DummyClientId() const
{
	if(!Client()->DummyConnected())
		return -1;

	const int DummySlot = !g_Config.m_ClDummy;
	const int DummyId = GameClient()->m_aLocalIds[DummySlot];
	if(DummyId < 0 || DummyId >= MAX_CLIENTS)
		return -1;

	if(!GameClient()->m_Snap.m_aCharacters[DummyId].m_Active || GameClient()->m_aClients[DummyId].m_Paused)
		return -1;

	return DummyId;
}

bool CFastPractice::ResolveParticipantInputs(int LocalClientId, int DummyClientId, int &LocalInputConn, int &DummyInputConn) const
{
	LocalInputConn = QmPracticeInputSlot(LocalClientId, m_EnableLocalConn, m_EnableLocalClientId, m_EnableDummyClientId);
	DummyInputConn = QmPracticeInputSlot(DummyClientId, m_EnableLocalConn, m_EnableLocalClientId, m_EnableDummyClientId);
	return LocalInputConn >= 0 && (!m_RequireDummy || (DummyInputConn >= 0 && LocalInputConn != DummyInputConn));
}

int CFastPractice::CurrentLocalPracticeId() const
{
	if(!m_Enabled)
		return -1;

	// 当前控制的连接优先，切换 cl_dummy 后命令与检查点跟着换人。
	return QmResolveControlledPracticeClientId(GameClient()->m_aLocalIds, g_Config.m_ClDummy != 0,
		m_EnableLocalClientId, m_EnableDummyClientId);
}

bool CFastPractice::ResolvePracticeRoles(int &LocalClientId, int &DummyClientId) const
{
	LocalClientId = CurrentLocalPracticeId();
	DummyClientId = -1;

	if(LocalClientId < 0)
	{
		const bool Spectating = GameClient()->m_Snap.m_SpecInfo.m_Active ||
					(GameClient()->m_Snap.m_pLocalInfo && GameClient()->m_Snap.m_pLocalInfo->m_Team == TEAM_SPECTATORS);
		if(Spectating)
			LocalClientId = m_EnableLocalClientId;
	}
	if(LocalClientId < 0)
		return false;
	if(LocalClientId != m_EnableLocalClientId && LocalClientId != m_EnableDummyClientId)
		return false;

	if(m_RequireDummy)
		DummyClientId = LocalClientId == m_EnableLocalClientId ? m_EnableDummyClientId : m_EnableLocalClientId;

	return true;
}

bool CFastPractice::TryRebindPracticeParticipants()
{
	// 服务器上死亡后重进会分配新的 client id。分支世界按 client id 找角色，
	// 旧 id 在重新 fork 的世界里已经不存在；不重绑的话本轮练习会被判失效，
	// 输入锁随之解除——练习中的输入瞬间打到真身上，表现为"莫名其妙切出去然后死了"。
	if(!m_Enabled)
		return false;

	// 角色身份跟着连接走：启用时本体来自哪条连接，重绑后仍是同一条连接的新 id，
	// 这样中途切换 cl_dummy 也不会把两个参与者互换。
	int LocalConn = m_EnableLocalConn;
	if(LocalConn < 0)
		LocalConn = g_Config.m_ClDummy ? IClient::CONN_DUMMY : IClient::CONN_MAIN;
	const SQmPracticeRebindDecision Decision = QmResolvePracticeRebind(
		GameClient()->m_aLocalIds, LocalConn, m_EnableLocalClientId, m_EnableDummyClientId, m_RequireDummy);
	if(!Decision.m_Changed || (m_RequireDummy && Decision.m_DummyClientId < 0))
		return false;

	if(g_Config.m_Debug)
		dbg_msg("fast_practice", "rebind participants: local %d->%d dummy %d->%d",
			m_EnableLocalClientId, Decision.m_LocalClientId, m_EnableDummyClientId, Decision.m_DummyClientId);

	// 检查点、救援点等按 client id 索引；id 换了以后跟着迁移，重进后还能继续用。
	if(Decision.m_MigrateLocalState)
		m_aPracticeCommandState[Decision.m_LocalClientId] = m_aPracticeCommandState[m_EnableLocalClientId];
	if(Decision.m_MigrateDummyState)
		m_aPracticeCommandState[Decision.m_DummyClientId] = m_aPracticeCommandState[m_EnableDummyClientId];

	m_EnableLocalClientId = Decision.m_LocalClientId;
	m_EnableDummyClientId = Decision.m_DummyClientId;
	return true;
}

bool CFastPractice::IsPracticeParticipant(int ClientId) const
{
	if(!m_Enabled || ClientId < 0 || ClientId >= MAX_CLIENTS)
		return false;
	return ClientId == m_EnableLocalClientId || (m_EnableDummyClientId >= 0 && ClientId == m_EnableDummyClientId);
}

bool CFastPractice::IsPracticeCharacterHidden(int ClientId) const
{
	return ClientId >= 0 && ClientId < MAX_CLIENTS && m_aBranchSpecHidden[ClientId];
}

float CFastPractice::ServerTeeAlpha(int ClientId, float DefaultAlpha) const
{
	// 参与者渲染的是分支世界里的自己，必须保持原样；其余客户端（包括其他玩家）
	// 的位置全部来自服务器快照，属于同一条"主世界"时间线。旁观时同理：
	// 练习中的旁观应当看分支世界，而不是主世界的其他玩家。
	if(!m_Enabled || ClientId < 0 || IsPracticeParticipant(ClientId))
		return DefaultAlpha;
	// 关掉开关就是整组隐藏，配合不透明度调整"看得见但让位"的程度。
	if(!g_Config.m_QmFastPracticeShowMainWorld)
		return 0.0f;
	const float GhostAlpha = std::clamp(g_Config.m_QmFastPracticeMainWorldAlpha, 0, 100) / 100.0f;
	return std::min(DefaultAlpha, GhostAlpha);
}

float CFastPractice::ServerTeeNameplateAlpha(int ClientId, float DefaultAlpha) const
{
	if(!m_Enabled || ClientId < 0 || IsPracticeParticipant(ClientId))
		return DefaultAlpha;
	// 整组关闭影子时名牌一起隐藏；只调低影子透明度时名牌保持正常亮度。
	return g_Config.m_QmFastPracticeShowMainWorld ? DefaultAlpha : 0.0f;
}

float CFastPractice::ServerTeeShadowAlpha(int ClientId, float DefaultAlpha) const
{
	// 未预测影子画的是服务器快照位置。参与者在练习里已由分支世界接管，
	// 主世界快照位置只会变成缩放时从身后露出的残影，练习期间直接隐藏。
	if(m_Enabled && IsPracticeParticipant(ClientId))
		return 0.0f;
	return ServerTeeAlpha(ClientId, DefaultAlpha);
}

int CFastPractice::CurrentPracticeDummyId() const
{
	if(!m_Enabled || !m_RequireDummy)
		return -1;
	// 只用分支自己的旁观态判断，不读取服务器快照的暂停/旁观字段：服务器
	// /pause 或残留的 /spec 快照只影响主世界，不能让练习里的分身消失。
	if(IsLocalPracticeSpectating() || IsBranchTeamSpectating())
		return -1;

	int LocalClientId = -1;
	int DummyClientId = -1;
	if(!ResolvePracticeRoles(LocalClientId, DummyClientId))
		return -1;
	return DummyClientId;
}

int CFastPractice::PracticeDummyId() const
{
	return CurrentPracticeDummyId();
}

bool CFastPractice::IsPracticeDummy(int ClientId) const
{
	return ClientId >= 0 && ClientId == CurrentPracticeDummyId();
}

int64_t CFastPractice::PracticeRunCentiseconds() const
{
	return QmPracticeRunCentiseconds(m_PracticeRunTicks, Client()->GameTickSpeed());
}

bool CFastPractice::IsBranchTeamSpectating() const
{
	if(!m_Enabled || !GameClient()->m_Snap.m_pLocalInfo || GameClient()->m_Snap.m_pLocalInfo->m_Team != TEAM_SPECTATORS)
		return false;
	const int LocalInfoClientId = GameClient()->m_Snap.m_pLocalInfo->m_ClientId;
	if(LocalInfoClientId < 0 || LocalInfoClientId >= MAX_CLIENTS)
		return true;
	// 服务器 /pause、/spec 会把快照队伍写成观赏者；那只是主世界状态，
	// 不能把练习分支判成旁客观战。
	return !GameClient()->m_aClients[LocalInfoClientId].m_Paused &&
	       !GameClient()->m_aClients[LocalInfoClientId].m_Spec;
}

bool CFastPractice::ForcePredictPractice() const
{
	// 练习内旁观/真实队伍旁观都交给分支自己的渲染路径，不再接管主世界预测。
	return m_Enabled && !IsLocalPracticeSpectating() && !IsBranchTeamSpectating();
}

void CFastPractice::PrunePracticeWorld(CGameWorld &World) const
{
	CGameWorld::CEntityIterator CharacterIterator(&World, CGameWorld::ENTTYPE_CHARACTER);
	CharacterIterator.AllowEntityRemoval();
	while(CCharacter *pChar = static_cast<CCharacter *>(CharacterIterator.Next()))
	{
		const int ClientId = pChar->GetCid();
		if(ClientId != m_EnableLocalClientId && ClientId != m_EnableDummyClientId)
			pChar->Destroy();
	}

	CGameWorld::CEntityIterator ProjectileIterator(&World, CGameWorld::ENTTYPE_PROJECTILE);
	ProjectileIterator.AllowEntityRemoval();
	while(CProjectile *pProj = static_cast<CProjectile *>(ProjectileIterator.Next()))
	{
		const int Owner = pProj->GetOwner();
		if(Owner >= 0 && Owner != m_EnableLocalClientId && Owner != m_EnableDummyClientId)
			pProj->Destroy();
	}

	CGameWorld::CEntityIterator LaserIterator(&World, CGameWorld::ENTTYPE_LASER);
	LaserIterator.AllowEntityRemoval();
	while(CLaser *pLaser = static_cast<CLaser *>(LaserIterator.Next()))
	{
		const int Owner = pLaser->GetOwner();
		if(Owner >= 0 && Owner != m_EnableLocalClientId && Owner != m_EnableDummyClientId)
			pLaser->Destroy();
	}
}

bool CFastPractice::ShiftPracticeWorldTicks(int64_t TickDelta)
{
	if(TickDelta <= 0)
		return true;
	using QmTickShift::EMode;
	const auto Shift = [&](EMode Mode) {
		if(!QmPractice::ShiftWorldTicks(m_PracticeBaseWorld, TickDelta, m_aLastAttackTick, Mode) ||
			!GameClient()->m_LocalWorld.ShiftTrackTicks(TickDelta, Mode) ||
			!QmTickShift::TryShiftFields(TickDelta, Mode, {m_EventBarrierTick >= 0 ? &m_EventBarrierTick : nullptr}))
			return false;
		if(!m_PracticeBaseWorld.m_PredictedEvents.ShiftTicks(TickDelta, Mode))
			return false;
		for(auto &State : m_aPracticeCommandState)
			if(!QmTickShift::TryShiftFields(TickDelta, Mode, {State.m_EyeEmote.m_EndTick >= 0 ? &State.m_EyeEmote.m_EndTick : nullptr}))
				return false;
		return true;
	};
	if(!Shift(EMode::CHECK))
		return false;

	// 诊断点只记录真正的时钟追赶：服务器暂停期间每帧都会补一两 tick 的节奏差，
	// 那不是异常，逐帧打印会淹掉控制台；只有回到游戏时一次性平移才值得记录。
	if(TickDelta >= 10)
		dbg_msg("fast_practice", "tick shift: +%lld branch_tick=%d track_start=%d frames=%d",
			(long long)TickDelta, m_PracticeBaseWorld.GameTick(), GameClient()->m_LocalWorld.TrackStartTick(),
			GameClient()->m_LocalWorld.CurrentFrameCount());
	return Shift(EMode::COMMIT);
}

void CFastPractice::HoldPracticeWorldForSuspension()
{
	// 解析失败时仍由练习接管渲染：把最后一次有效的分支世界铺到预测世界，
	// 镜头停在练习位置等服务器状态恢复，而不是瞬间弹回真身。
	if(!m_PracticeWorldInitialized)
		return;

	const int TargetTick = m_Clock.Tick();
	if(!ShiftPracticeWorldTicks(static_cast<int64_t>(TargetTick) - m_PracticeBaseWorld.GameTick()))
		return;
	PublishPracticeWorldSnapshot(m_PracticeBaseWorld, m_EnableLocalClientId, m_RequireDummy ? m_EnableDummyClientId : -1);
}

bool CFastPractice::SuspendPracticeForTransientFailure(const char *pReason)
{
	m_DuoPracticeRescue.Suspend();
	// 服务器重进、分身重连等过渡期里角色与 id 会短暂对不上。直接 Disable 会连同
	// 输入锁一起丢掉，练习输入立刻打到真身上；先冻结练习世界等恢复，宽限超时才退出。
	const int GraceTicks = QmPracticeTransientGraceTicks(Client()->GameTickSpeed());
	m_TransientFailureTicks++;
	if(QmResolvePracticeTransientFailure(m_TransientFailureTicks, GraceTicks) == EQmPracticeTransientFailureAction::HOLD)
	{
		if(g_Config.m_Debug)
			dbg_msg("fast_practice", "transient failure (%s): %d/%d ticks", pReason, m_TransientFailureTicks, GraceTicks);
		HoldPracticeWorldForSuspension();
		// 分支世界还没 fork（例如刚重进）时没有可冻结的内容，这一帧交回普通预测，
		// 否则本地角色会停在上一次画面、输入也打不进去。
		return m_PracticeWorldInitialized;
	}

	if(g_Config.m_Debug)
		dbg_msg("fast_practice", "practice disabled after persistent failure (%s)", pReason);
	EchoPractice("fast practice disabled: practice state unavailable (%s)", pReason);
	Disable();
	return false;
}

void CFastPractice::SyncPracticeWorldConfig(CGameWorld &World)
{
	World.m_WorldConfig = GameClient()->m_GameWorld.m_WorldConfig;
	// 分支世界不消费服务器事件（ProcessEvents 在练习里直接返回），开火声、
	// 子弹命中、爆炸和锤击特效只能来自预测事件。cl_predict_events 默认关闭，
	// 沿用主世界开关会让练习里所有武器都没有开火反馈。
	World.m_WorldConfig.m_PredictEvents = true;
	World.m_WorldConfig.m_PredictWeapons = true;
	World.m_WorldConfig.m_PredictFreeze = true;
	World.m_WorldConfig.m_PredictTiles = true;
	World.m_WorldConfig.m_PredictDDRace = true;
	World.m_WorldConfig.m_PredictTeleport = true;
	World.m_WorldConfig.m_PredictDeath = false;
	World.m_WorldConfig.m_AutoSwitchWeaponOnPickup = g_Config.m_ClAutoswitchWeapons != 0;
	// 队伍号以服务器为准：/team 是服务器动作，分支若只在 fork 时取一次，
	// 换队后门、激光和拖拉仍按旧队伍计算。这里只同步参与者本人，保留分支
	// 自己的 solo 与队伍元数据，不整份覆盖。
	const int aParticipants[] = {m_EnableLocalClientId, m_RequireDummy ? m_EnableDummyClientId : -1};
	for(const int ClientId : aParticipants)
	{
		if(ClientId < 0 || ClientId >= MAX_CLIENTS)
			continue;
		const int ServerTeam = GameClient()->m_Teams.Team(ClientId);
		// 旁观期间服务器队伍是 TEAM_SPECTATORS，不能用它覆盖分支里的可玩队伍。
		if(ServerTeam < TEAM_FLOCK || ServerTeam >= NUM_DDRACE_TEAMS)
			continue;
		if(World.m_Teams.Team(ClientId) != ServerTeam)
			World.m_Teams.Team(ClientId, ServerTeam);
	}
}

void CFastPractice::ResetPracticeMapEntities(CGameWorld &World)
{
	// 主世界按预测开关与快照范围只包含一部分拾取物/门/拖拉。分支世界如果
	// 继续带着它们，再叠加地图重建的同位置实体会让拖拉翻倍、拾取物重复生效。
	const int aTypes[] = {CGameWorld::ENTTYPE_PICKUP, CGameWorld::ENTTYPE_DOOR, CGameWorld::ENTTYPE_DRAGGER, CGameWorld::ENTTYPE_LIGHT, CGameWorld::ENTTYPE_PLASMA};
	for(const int Type : aTypes)
	{
		CGameWorld::CEntityIterator Iterator(&World, Type);
		Iterator.AllowEntityRemoval();
		while(CEntity *pEnt = Iterator.Next())
			pEnt->Destroy();
	}
}

void CFastPractice::LoadPracticeMapMechanisms(CGameWorld &World, int &NextEntityId)
{
	// 分支世界从服务器世界 fork，而快照只覆盖镜头附近；练习路线一旦走出
	// 网络裁剪范围，武器、门与拖拉就会凭空消失。地图图层是整张地图的
	// 静态数据源，直接按服务端 IGameController::OnEntity 的规则重建这些
	// 机制。机关炮在同一遍地图扫描中创建，后续随分支世界复制。
	std::vector<qm_map_mechanisms::SSnapshotLaser> vSnapshots;
	for(const auto &Data : GameClient()->SnapshotObjects().Lasers())
	{
		if(Data.m_Type != LASERTYPE_DOOR && (m_PracticeBranchLive ||
							    (Data.m_Type != LASERTYPE_FREEZE && Data.m_Type != LASERTYPE_DRAGGER && Data.m_Type != LASERTYPE_GUN)))
			continue;
		vSnapshots.push_back({Data.m_To, Data.m_From, Data.m_StartTick, Data.m_Type, Data.m_SwitchNumber, false, Data.m_Subtype});
	}
	qm_map_mechanisms::SBuildOptions Options;
	Options.m_pSnapshots = &vSnapshots;
	// 暂存世界不能提前改写共享碰撞，成功移交后统一登记所有门。
	Options.m_RegisterDoorCollision = false;
	Options.m_DoorsOnly = m_PracticeBranchLive;
	if(!m_PracticeBranchLive)
		Options.m_pGunSettings = &GameClient()->PracticeGunSettings();
	const qm_map_mechanisms::SBuildCounts Counts = qm_map_mechanisms::Build(World, NextEntityId, Options);
	dbg_msg("fast_practice", "map mechanisms: pickups=%d doors=%d draggers=%d lights=%d guns=%d",
		Counts.m_Pickups, Counts.m_Doors, Counts.m_Draggers, Counts.m_Lights, Counts.m_Guns);
}

void CFastPractice::EnsurePracticeParticipants(CGameWorld &World)
{
	// solo 区里客户端世界只收可碰撞角色（NetCharAdd 的 IsLocalTeam 过滤），本体或分身
	// 因此可能不在从服务器世界 fork 出来的分支世界里。练习必须两个参与者同时在场，
	// 这里按快照补建；团队关系仍沿用世界里的 m_Teams，碰撞与 solo 语义不变。
	const int aParticipants[] = {m_EnableLocalClientId, m_RequireDummy ? m_EnableDummyClientId : -1};
	for(const int ClientId : aParticipants)
	{
		if(ClientId < 0 || ClientId >= MAX_CLIENTS || World.GetAliveCharacterById(ClientId))
			continue;
		CGameClient::CSnapState::CCharacterInfo &Info = GameClient()->m_Snap.m_aCharacters[ClientId];
		if(!Info.m_Active)
			continue;
		const int GameTeam = GameClient()->IsTeamPlay() ? GameClient()->m_aClients[ClientId].m_Team : ClientId;
		// 与 UpdatePrediction 的判定保持一致：本体或正在预测的分身都算本地。
		const bool IsLocal = ClientId == GameClient()->m_Snap.m_LocalClientId ||
				     (GameClient()->PredictDummy() && ClientId == GameClient()->m_aLocalIds[!g_Config.m_ClDummy]);
		World.NetCharAdd(ClientId, &Info.m_Cur,
			Info.m_HasExtendedData ? &Info.m_ExtendedData : nullptr, GameTeam, IsLocal, true);
	}
}

bool CFastPractice::InitPracticeWorld(bool KeepShots)
try
{
	const SPracticeGunParticipants Next{m_EnableLocalClientId, m_RequireDummy ? m_EnableDummyClientId : -1};
	// fork 源是服务器世界 m_GameWorld，它只按快照带武器；客户端刚切出的
	// 锤子/武器只存在于 m_PredictedWorld。先记住预测核心的武器状态，等参与者
	// 建好后覆盖回分支，进练习不会把锤子变成手枪。
	struct SPracticeWeaponCarry
	{
		bool m_Valid = false;
		CCharacterCore m_Core;
		int m_LastWeapon = -1;
		int m_QueuedWeapon = -1;
		int m_SourceTick = 0;
	};
	std::array<SPracticeWeaponCarry, NUM_DUMMIES> aWeaponCarry{};
	const int aWeaponClientIds[NUM_DUMMIES] = {m_EnableLocalClientId, m_EnableDummyClientId};
	for(int Slot = 0; Slot < NUM_DUMMIES; Slot++)
	{
		const int ClientId = aWeaponClientIds[Slot];
		if(ClientId < 0 || ClientId >= MAX_CLIENTS || (Slot == 1 && ClientId == aWeaponClientIds[0]))
			continue;
		SPracticeWeaponCarry &Carry = aWeaponCarry[Slot];
		if(CCharacter *pPredicted = GameClient()->m_PredictedWorld.GetCharacterById(ClientId))
		{
			Carry.m_Core = pPredicted->GetCore();
			Carry.m_LastWeapon = pPredicted->GetLastWeapon();
			Carry.m_QueuedWeapon = pPredicted->GetQueuedWeapon();
			Carry.m_SourceTick = pPredicted->GameWorld()->GameTick();
		}
		else
		{
			Carry.m_Core = GameClient()->m_Predictions.Current(ClientId);
			Carry.m_LastWeapon = Carry.m_Core.m_ActiveWeapon;
			Carry.m_QueuedWeapon = -1;
			Carry.m_SourceTick = GameClient()->m_GameWorld.GameTick();
		}
		const int Weapon = Carry.m_Core.m_ActiveWeapon;
		Carry.m_Valid = Weapon >= 0 && Weapon < NUM_WEAPONS && Carry.m_Core.m_aWeapons[Weapon].m_Got;
	}

	// 候选世界准备完成前保留原分支。旧角色、开关、在途弹体和炮位直到最后一步才移交。
	CGameWorld Candidate;
	if(!Candidate.CopyWorldClean(&GameClient()->m_GameWorld))
		return false;
	ResetPracticeMapEntities(Candidate);
	int NextEntityId = m_NextPracticeMapEntityId;
	LoadPracticeMapMechanisms(Candidate, NextEntityId);
	// 先用快照原拍恢复角色。提前改世界时间会让补建分身读到错误的冻结和装填剩余时间。
	Candidate.m_PredictedEvents.Clear();
	PrunePracticeWorld(Candidate);
	EnsurePracticeParticipants(Candidate);
	if(!Candidate.GetAliveCharacterById(Next.m_Local) || (m_RequireDummy && !Candidate.GetAliveCharacterById(Next.m_Dummy)))
		return false;

	for(int Slot = 0; Slot < NUM_DUMMIES; Slot++)
	{
		const SPracticeWeaponCarry &Carry = aWeaponCarry[Slot];
		if(!Carry.m_Valid)
			continue;
		CCharacter *pChar = Slot == 0 ? Candidate.GetCharacterById(m_EnableLocalClientId) :
						(m_RequireDummy ? Candidate.GetCharacterById(m_EnableDummyClientId) : nullptr);
		if(pChar == nullptr)
			continue;
		CCharacterCore Core = pChar->GetCore();
		std::copy(std::begin(Carry.m_Core.m_aWeapons), std::end(Carry.m_Core.m_aWeapons), std::begin(Core.m_aWeapons));
		Core.m_ActiveWeapon = Carry.m_Core.m_ActiveWeapon;
		Core.m_Ninja = Carry.m_Core.m_Ninja;
		// 武器可能来自已经向前预测的世界。先还原到快照时钟，随后与角色一起平移。
		if(Core.m_aWeapons[WEAPON_NINJA].m_Got &&
			!QmTickShift::TryShiftFields(static_cast<int64_t>(Candidate.GameTick()) - Carry.m_SourceTick,
				QmTickShift::EMode::COMMIT, {&Core.m_Ninja.m_ActivationTick}))
			return false;
		pChar->SetCore(Core);
		pChar->SetLastWeapon(Carry.m_LastWeapon >= 0 && Carry.m_LastWeapon < NUM_WEAPONS ? Carry.m_LastWeapon : Core.m_ActiveWeapon);
		pChar->SetQueuedWeapon(Carry.m_QueuedWeapon);
	}
	SanitizePracticeWorldHooks(Candidate);
	SyncPracticeWorldConfig(Candidate);
	SAnchorData MainAnchor;
	SAnchorData DummyAnchor;
	if(!KeepShots)
	{
		// 复位按当前快照重采锚点。在候选世界的原拍读入，失败时保留整条旧分支。
		CaptureAnchorFromSnapshot(Next.m_Local, MainAnchor);
		CaptureAnchorFromSnapshot(Next.m_Dummy, DummyAnchor);
		if(!ApplyAnchorToCharacter(Candidate, MainAnchor) ||
			(m_RequireDummy && !ApplyAnchorToCharacter(Candidate, DummyAnchor)))
			return false;
	}

	// 回锚会重读网络角色。之后再按连接槽恢复旧分支的交互开关，避免编号互换时串号。
	for(int Slot = 0; Slot < NUM_DUMMIES; ++Slot)
	{
		const int Id = Slot == 0 ? Next.m_Local : Next.m_Dummy;
		CCharacter *pChar = Candidate.GetCharacterById(Id);
		if(!pChar || (Slot == 1 && Id == Next.m_Local))
			continue;
		const int OldId = Slot == 0 ? m_BranchParticipants.m_Local : m_BranchParticipants.m_Dummy;
		const CCharacter *pPrevious = m_PracticeBranchLive ? m_PracticeBaseWorld.GetCharacterById(OldId) : nullptr;
		if(!pPrevious && Slot == 1)
			pPrevious = Candidate.GetCharacterById(Next.m_Local);
		if(!pPrevious)
			continue;
		const CCharacterCore *pSource = pPrevious->Core();
		CCharacterCore Core = pChar->GetCore();
		Core.m_CollisionDisabled = pSource->m_CollisionDisabled;
		Core.m_HookHitDisabled = pSource->m_HookHitDisabled;
		Core.m_HammerHitDisabled = pSource->m_HammerHitDisabled;
		Core.m_ShotgunHitDisabled = pSource->m_ShotgunHitDisabled;
		Core.m_GrenadeHitDisabled = pSource->m_GrenadeHitDisabled;
		Core.m_LaserHitDisabled = pSource->m_LaserHitDisabled;
		pChar->SetCore(Core);
	}

	if(m_PracticeBranchLive)
	{
		for(int OldId : {m_BranchParticipants.m_Local, m_BranchParticipants.m_Dummy})
		{
			const int NewId = m_BranchParticipants.Rebind(OldId, Next);
			if(NewId >= 0 && m_PracticeBaseWorld.GetCharacterById(OldId))
				Candidate.GetCharacterById(NewId)->SetSolo(m_PracticeBaseWorld.m_Teams.GetSolo(OldId));
		}
	}

	// 首次进入先平移全部绝对时间，再封存入口。之后重绑只对齐到练习自己的时钟。
	const int TargetTick = m_PracticeBranchLive ? m_Clock.Tick() :
						      QmPracticeClockTarget(Client()->PredGameTick(g_Config.m_ClDummy), Candidate.GameTick());
	if(!QmPractice::TrySetWorldTick(Candidate, TargetTick))
		return false;
	if(m_PracticeBranchLive)
	{
		const int64_t Delta = static_cast<int64_t>(Candidate.GameTick()) - m_PracticeBaseWorld.GameTick();
		if(!QmCarryPracticeSwitchers(Candidate.EditSwitchers(), m_PracticeBaseWorld.Switchers(), Delta))
			return false;
	}
	if(KeepShots && m_HasPendingLocalTee)
		ApplyPracticeRescueTee(Candidate.GetCharacterById(Next.m_Local), m_PendingLocalTee);

	if(m_PracticeBranchLive)
	{
		// 重绑和回锚都可能替换角色，先按物理连接找回上一份输入。两个编号互换也只读旧分支。
		for(int OldId : {m_BranchParticipants.m_Local, m_BranchParticipants.m_Dummy})
		{
			const int NewId = m_BranchParticipants.Rebind(OldId, Next);
			auto *pPrevious = m_PracticeBaseWorld.GetCharacterById(OldId);
			auto *pNext = Candidate.GetCharacterById(NewId);
			if(!pPrevious || !pNext)
				continue;
			auto Input = *pNext->LatestInput();
			QmPracticeSuppressActionInput(Input, SQmInputCounters::From(*pPrevious->LatestInput()).Released());
			pNext->RebaseInput(Input);
		}
	}

	// 封存轨迹可能分配，须在世界移交前完成。
	m_Recorder.MarkBoundary(GameClient()->m_LocalWorld);
	if(m_PracticeBranchLive)
	{
		if(!m_PracticeBaseWorld.AdoptPracticeRebind(Candidate, m_BranchParticipants, Next, KeepShots))
			return false;
	}
	else
	{
		// 入口快照只取首次进入时的世界。重开仍从该快照开始，不继承后续发射的弹体。
		if(!m_PracticeStartWorld.CopyWorldClean(&Candidate))
			return false;
		m_PracticeBaseWorld.AdoptCleanWorld(Candidate);
	}
	m_PracticeBaseWorld.ResetDoorCollision(Client()->GameTickSpeed());
	m_NextPracticeMapEntityId = NextEntityId;
	if(!KeepShots)
	{
		m_MainAnchor = MainAnchor;
		m_DummyAnchor = DummyAnchor;
		m_HasDummyAnchor = DummyAnchor.m_Valid;
	}
	m_BranchParticipants = Next;
	m_PracticeBranchLive = true;
	m_PracticeWorldInitialized = true;
	m_HasPendingLocalTee = false;
	m_PendingLocalTee = {};
	m_DuoPracticeRescue.Reset();
	return true;
}
catch(const std::bad_alloc &)
{
	return false;
}

bool CFastPractice::SanitizePracticeWorldHooks(CGameWorld &World) const
{
	bool Changed = false;
	const int aParticipants[] = {m_EnableLocalClientId, m_EnableDummyClientId};
	for(const int ClientId : aParticipants)
	{
		CCharacter *pChar = ClientId >= 0 ? World.GetCharacterById(ClientId) : nullptr;
		if(!pChar)
			continue;

		CCharacterCore Core = pChar->GetCore();
		bool CharChanged = false;

		const int HookedPlayer = Core.HookedPlayer();
		if(HookedPlayer >= 0 && HookedPlayer < MAX_CLIENTS &&
			(QmPracticeHookShouldRelease(HookedPlayer, aParticipants[0], aParticipants[1]) || World.GetAliveCharacterById(HookedPlayer) == nullptr))
		{
			// 目标可能已被 PrunePracticeWorld 销毁，SetHookedPlayer 会安全跳过空槽。
			Core.SetHookedPlayer(-1);
			Core.m_HookState = HOOK_RETRACTED;
			Core.m_HookPos = Core.m_Pos;
			Core.m_HookDir = vec2(0.0f, 0.0f);
			Core.m_HookTick = 0;
			Core.m_NewHook = false;
			CharChanged = true;
		}

		// 被裁掉的玩家可能仍挂在 m_AttachedPlayers 里，留下无效 Cid。
		for(auto It = Core.m_AttachedPlayers.begin(); It != Core.m_AttachedPlayers.end();)
		{
			if(World.GetAliveCharacterById(*It) == nullptr)
			{
				It = Core.m_AttachedPlayers.erase(It);
				CharChanged = true;
			}
			else
			{
				++It;
			}
		}

		if(CharChanged)
		{
			pChar->SetCore(Core);
			pChar->ResetHook();
			Changed = true;
		}
	}
	return Changed;
}

bool CFastPractice::ResolvePracticeSpectatorPosition(vec2 &Position)
{
	if(!m_Enabled || !m_PracticeWorldInitialized)
		return false;

	const auto &SpecInfo = GameClient()->m_Snap.m_SpecInfo;
	if(!SpecInfo.m_Active || !SpecInfo.m_UsePosition)
		return false;
	if(SpecInfo.m_SpectatorId != m_EnableLocalClientId && SpecInfo.m_SpectatorId != m_EnableDummyClientId)
		return false;

	// 被跟随的只能在分支世界内找：裁剪后其他玩家不存在，快照位置更是另一个世界线。
	CCharacter *pChar = m_PracticeBaseWorld.GetCharacterById(SpecInfo.m_SpectatorId);
	if(!pChar)
		return false;

	const auto *pPrevCore = ResolvePracticePreviousCore(SpecInfo.m_SpectatorId);
	if(pPrevCore != nullptr)
		Position = QmPracticeInterpolatedPosition(pPrevCore->m_Pos, pChar->Core()->m_Pos, PracticeIntraTick());
	else
		Position = pChar->Core()->m_Pos;
	return true;
}

bool CFastPractice::ResolvePracticeSoloState(int ClientId, bool &Solo) const
{
	if(!m_Enabled || !m_PracticeWorldInitialized)
		return false;
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return false;
	if(ClientId != m_EnableLocalClientId && ClientId != m_EnableDummyClientId)
		return false;

	Solo = m_PracticeBaseWorld.m_Teams.GetSolo(ClientId);
	return true;
}

bool CFastPractice::ResolvePracticeHookCollTarget(int ClientId, vec2 &Pos, bool &Solo, bool &Super, bool &HookHitDisabled)
{
	if(!IsPracticeParticipant(ClientId) || !m_PracticeWorldInitialized)
		return false;

	const CCharacterCore *pCore = nullptr;
	int Tick = 0;
	if(!ResolvePracticeCharacterCore(ClientId, &pCore, Tick) || pCore == nullptr)
		return false;

	// 取场景发布的最终位置，与辅助线的绘制起点保持一致，
	// 目标与起点必须落在同一帧的画面上，插值误差才不会让线贴着身体边缘漏过去。
	Pos = GameClient()->Scene().Position(ClientId);
	Solo = m_PracticeBaseWorld.m_Teams.GetSolo(ClientId);
	Super = pCore->m_Super;
	HookHitDisabled = pCore->m_HookHitDisabled;
	return true;
}

CCharacter *CFastPractice::ResolvePracticeCharacter(int ClientId)
{
	if(!IsPracticeParticipant(ClientId) || !m_PracticeWorldInitialized)
		return nullptr;
	return m_PracticeBaseWorld.GetCharacterById(ClientId);
}

int CFastPractice::ResolvePracticeEyeEmote(int ClientId, int ServerEmote, bool ServerActive, bool ServerAfk)
{
	if(!IsPracticeParticipant(ClientId))
		return ServerEmote;
	const CCharacterCore *pCore = nullptr;
	if(CCharacter *pChar = m_PracticeBaseWorld.GetCharacterById(ClientId))
		pCore = pChar->Core();
	const int ConfiguredEmote = ClientId == m_EnableDummyClientId ? g_Config.m_ClDummyDefaultEyes : g_Config.m_ClPlayerDefaultEyes;
	return QmResolvePracticeEyeEmote(ServerEmote, ServerActive, ServerAfk,
		pCore != nullptr && pCore->m_DeepFrozen, pCore != nullptr && pCore->m_LiveFrozen,
		pCore != nullptr && pCore->m_FreezeEnd != 0, ConfiguredEmote,
		m_aPracticeCommandState[ClientId].m_EyeEmote, m_PracticeBaseWorld.GameTick());
}

const std::vector<SSwitchers> *CFastPractice::PracticeSwitchers()
{
	if(!m_Enabled || !m_PracticeWorldInitialized)
		return nullptr;
	return &m_PracticeBaseWorld.Switchers();
}

int CFastPractice::PracticeSwitchTeam() const
{
	if(!m_Enabled || !m_PracticeWorldInitialized)
		return -1;

	// 开关状态按当前操控的 tee 所在队伍取；分身接管时同样成立。
	int ClientId = GameClient()->m_Snap.m_LocalClientId;
	if(ClientId != m_EnableLocalClientId && ClientId != m_EnableDummyClientId)
		ClientId = m_EnableLocalClientId;
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return -1;

	return std::clamp(m_PracticeBaseWorld.m_Teams.Team(ClientId), (int)TEAM_FLOCK, NUM_DDRACE_TEAMS - 1);
}

CGameWorld *CFastPractice::PracticeLightWorld()
{
	if(!m_Enabled || !m_PracticeWorldInitialized)
		return nullptr;
	return &m_PracticeBaseWorld;
}

void CFastPractice::CapturePracticePrevCores()
{
	m_aPracticePrevCoreValid[0] = false;
	m_aPracticePrevCoreValid[1] = false;
	const int aClientIds[NUM_DUMMIES] = {m_EnableLocalClientId, m_EnableDummyClientId};
	for(int Slot = 0; Slot < NUM_DUMMIES; Slot++)
	{
		const int ClientId = aClientIds[Slot];
		if(ClientId < 0 || ClientId >= MAX_CLIENTS || (Slot == 1 && ClientId == aClientIds[0]))
			continue;
		if(CCharacter *pChar = m_PracticeBaseWorld.GetCharacterById(ClientId))
		{
			m_aPracticePrevCore[Slot] = SPreviousPrediction::Capture(*pChar->Core());
			m_aPracticePrevCoreTick[Slot] = m_PracticeBaseWorld.GameTick();
			m_aPracticePrevCoreValid[Slot] = true;
		}
	}
}

const SPreviousPrediction *CFastPractice::ResolvePracticePreviousCore(int ClientId) const
{
	if(!m_PracticeWorldInitialized || !IsPracticeParticipant(ClientId))
		return nullptr;
	// 只接受紧邻当前 tick 的上一 tick。重新 fork、时间线平移或刚进入旁观时，
	// 旧快照可能停在很久以前；直接拿来插值会从旧位置拉出一道快速滑影。
	const int CurrentTick = m_PracticeBaseWorld.GameTick();
	if(ForcePredictPractice() && GameClient()->m_PreviousPrediction.GameTick() == CurrentTick - 1)
	{
		if(const auto *pPrev = GameClient()->m_PreviousPrediction.FindPreviousCharacter(ClientId))
			return pPrev;
	}
	if(ClientId == m_EnableLocalClientId && m_aPracticePrevCoreValid[0] && m_aPracticePrevCoreTick[0] == CurrentTick - 1)
		return &m_aPracticePrevCore[0];
	if(ClientId == m_EnableDummyClientId && m_aPracticePrevCoreValid[1] && m_aPracticePrevCoreTick[1] == CurrentTick - 1)
		return &m_aPracticePrevCore[1];
	return nullptr;
}

bool CFastPractice::ResolvePracticeCharacterCore(int ClientId, const CCharacterCore **ppCore, int &Tick)
{
	if(!m_Enabled || !m_PracticeWorldInitialized)
		return false;
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return false;
	if(ClientId != m_EnableLocalClientId && ClientId != m_EnableDummyClientId)
		return false;

	CCharacter *pChar = m_PracticeBaseWorld.GetCharacterById(ClientId);
	if(!pChar)
		return false;

	*ppCore = pChar->Core();
	Tick = m_PracticeBaseWorld.GameTick();
	return true;
}

bool CFastPractice::ResolvePracticePlaybackTick(int &PlaybackTick) const
{
	if(!m_Enabled || !m_PracticeWorldInitialized)
		return false;
	// 幽灵的起点、播放头和插值都使用同一条练习时间线。
	PlaybackTick = m_PracticeBaseWorld.GameTick() - GameClient()->m_Ghost.RunningPlaybackStartTick();
	return true;
}

vec2 CFastPractice::ResolvePracticeCursorTarget()
{
	const auto &Camera = GameClient()->m_Camera;
	const auto &SpecInfo = GameClient()->m_Snap.m_SpecInfo;
	vec2 SpecPosition = SpecInfo.m_Position;
	ResolvePracticeSpectatorPosition(SpecPosition);
	return QmPracticeCursorWorldPosition(
		GameClient()->m_Controls.m_aTargetPos[g_Config.m_ClDummy],
		Camera.m_Center, SpecPosition, Camera.m_Zoom,
		QmPracticeCursorSpaceFor(SpecInfo.m_Active, SpecInfo.m_UsePosition));
}

void CFastPractice::CaptureAnchorsFromSnapshot()
{
	m_MainAnchor = {};
	m_DummyAnchor = {};
	m_HasDummyAnchor = false;

	CaptureAnchorFromSnapshot(m_EnableLocalClientId, m_MainAnchor);
	CaptureAnchorFromSnapshot(m_EnableDummyClientId, m_DummyAnchor);
	m_HasDummyAnchor = m_DummyAnchor.m_Valid;
}

void CFastPractice::CaptureAnchorFromSnapshot(int ClientId, SAnchorData &Anchor)
{
	Anchor = {};
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !GameClient()->m_Snap.m_aCharacters[ClientId].m_Active)
		return;

	Anchor.m_Valid = true;
	Anchor.m_ClientId = ClientId;
	Anchor.m_Char = GameClient()->m_Snap.m_aCharacters[ClientId].m_Cur;
	Anchor.m_HasDDNet = GameClient()->m_Snap.m_aCharacters[ClientId].m_HasExtendedData;
	if(Anchor.m_HasDDNet)
		Anchor.m_DDNet = GameClient()->m_Snap.m_aCharacters[ClientId].m_ExtendedData;
}

bool CFastPractice::ApplyAnchorToCharacter(CGameWorld &World, const SAnchorData &Anchor) const
{
	if(!Anchor.m_Valid)
		return false;

	CCharacter *pChar = World.GetCharacterById(Anchor.m_ClientId);
	if(!pChar)
		return false;

	CNetObj_Character CharObj = Anchor.m_Char;
	if(Anchor.m_HasDDNet)
	{
		CNetObj_DDNetCharacter DDNetObj = Anchor.m_DDNet;
		pChar->Read(&CharObj, &DDNetObj, true);
	}
	else
	{
		pChar->Read(&CharObj, nullptr, true);
	}

	pChar->RebaseInput(QmBuildPracticeSpectatorInput(*pChar->LatestInput()));
	pChar->m_CanMoveInFreeze = false;
	NormalizeDefaultPracticeWeapons(pChar, Anchor.m_HasDDNet);
	return true;
}

void CFastPractice::ResetAttackTickHistory()
{
	m_aLastAttackTick.fill(-1);

	if(CCharacter *pChar = m_PracticeBaseWorld.GetCharacterById(m_EnableLocalClientId))
		m_aLastAttackTick[m_EnableLocalClientId] = pChar->GetAttackTick();
	if(m_EnableDummyClientId >= 0)
		if(CCharacter *pChar = m_PracticeBaseWorld.GetCharacterById(m_EnableDummyClientId))
			m_aLastAttackTick[m_EnableDummyClientId] = pChar->GetAttackTick();
}

void CFastPractice::Enable(bool PreserveHeldInput)
{
	if(m_Enabled || !CanEnable())
		return;

	GameClient()->m_Binds.RefreshActiveBinds();

	const int ActiveConn = g_Config.m_ClDummy ? IClient::CONN_DUMMY : IClient::CONN_MAIN;
	const int InactiveConn = ActiveConn ^ 1;
	const int ActiveClientId = GameClient()->m_aLocalIds[ActiveConn];
	m_EnableLocalConn = ActiveConn;
	m_EnableLocalClientId = (ActiveClientId >= 0 && ActiveClientId < MAX_CLIENTS) ? ActiveClientId : GameClient()->m_Snap.m_LocalClientId;

	const int CandidateDummyId = Client()->DummyConnected() ? GameClient()->m_aLocalIds[InactiveConn] : -1;
	m_EnableDummyClientId = CandidateDummyId;
	if(m_EnableDummyClientId < 0 || m_EnableDummyClientId >= MAX_CLIENTS ||
		!GameClient()->m_Snap.m_aCharacters[m_EnableDummyClientId].m_Active || GameClient()->m_aClients[m_EnableDummyClientId].m_Paused)
	{
		m_EnableDummyClientId = -1;
	}
	m_RequireDummy = m_EnableDummyClientId >= 0;

	CaptureAnchorsFromSnapshot();
	if(!m_MainAnchor.m_Valid || (m_RequireDummy && !m_HasDummyAnchor) || !InitPracticeWorld())
	{
		// 尚未接管实战世界，不走清空预测事件和重挂碰撞的退出路径。
		m_EnableLocalConn = -1;
		m_EnableLocalClientId = -1;
		m_EnableDummyClientId = -1;
		m_RequireDummy = false;
		m_MainAnchor = {};
		m_DummyAnchor = {};
		m_HasDummyAnchor = false;
		return;
	}

	GameClient()->m_PredictionPrefix.Invalidate();
	m_Clock.Start(m_PracticeBaseWorld.GameTick(), time_get());
	if(!PublishPracticeWorldSnapshot(m_PracticeBaseWorld, m_EnableLocalClientId, m_RequireDummy ? m_EnableDummyClientId : -1))
	{
		ResetPracticeState();
		return;
	}

	CaptureServerLockedInputs();
	CapturePracticeInputFilterStates();
	if(PreserveHeldInput)
		PreserveCurrentPracticeInputFilterStates();
	ReleaseBufferedActionInputState();
	m_Enabled = true;
	SetRenderActive(true);
	m_PracticeRunTicks = 0;
	// 进入练习前的普通预测已经播到当前预测 tick，分支事件从它之后算起。
	m_EventBarrierTick = m_PracticeBaseWorld.GameTick();
	// 录制是全手动的：进入练习不再自动开录，由“开始录制”按键启动轨迹。
	m_Recorder.Reset();
	GameClient()->m_PredictedDummyId = CurrentPracticeDummyId();
	ResetCommandState();
	ResetAttackTickHistory();
	if(CCharacter *pLocal = m_PracticeBaseWorld.GetCharacterById(m_EnableLocalClientId))
		TrackSafeRescuePosition(m_EnableLocalClientId, pLocal);
	if(m_RequireDummy && m_EnableDummyClientId >= 0)
		if(CCharacter *pDummy = m_PracticeBaseWorld.GetCharacterById(m_EnableDummyClientId))
			TrackSafeRescuePosition(m_EnableDummyClientId, pDummy);
}

bool CFastPractice::TryAttachDummyFromSnapshot()
{
	if(!m_Enabled || m_RequireDummy || !Client()->DummyConnected())
		return false;

	// 快照可能先于 OnPredict 收到重登后的新 ID。本体未重绑时先等待，不能把本体接为分身。
	const auto Participants = QmResolvePracticeRebind(
		GameClient()->m_aLocalIds, m_EnableLocalConn, m_EnableLocalClientId, -1, true);
	const int CandidateDummyId = Participants.m_DummyClientId;
	if(Participants.m_LocalClientId != m_EnableLocalClientId || CandidateDummyId < 0 ||
		GameClient()->m_aClients[CandidateDummyId].m_Paused)
		return false;

	// 主角色锚点属于整个练习会话；延迟接入只采样另一条连接。
	SAnchorData CandidateAnchor;
	CaptureAnchorFromSnapshot(CandidateDummyId, CandidateAnchor);
	if(!m_MainAnchor.m_Valid || !CandidateAnchor.m_Valid)
		return false;

	// 接入分身要重新 fork 世界。fork 出来的本地角色在服务器世界的位置上，
	// 先把练习分支里的本地 tee 存起来，fork 成功后由 InitPracticeWorld 放回去。
	// 分支世界没建好时（旁观返回、重进）不保存，让重新 fork 的结果作准。
	if(m_PracticeWorldInitialized)
	{
		if(CCharacter *pLocalChar = m_PracticeBaseWorld.GetCharacterById(m_EnableLocalClientId))
		{
			CapturePracticeRescueTee(pLocalChar, m_PracticeBaseWorld.GameTick(), m_PendingLocalTee);
			m_HasPendingLocalTee = true;
		}
	}

	m_EnableDummyClientId = CandidateDummyId;
	m_RequireDummy = true;
	if(!InitPracticeWorld())
	{
		// 失败未改写当前世界，保留原单人分支，下一次直接重试接入。
		m_EnableDummyClientId = -1;
		m_RequireDummy = false;
		if(m_PracticeWorldInitialized)
			m_HasPendingLocalTee = false;
		return false;
	}

	m_DummyAnchor = CandidateAnchor;
	m_HasDummyAnchor = true;

	CaptureServerLockedInputs();
	CapturePracticeInputFilterStates();
	ReleaseBufferedActionInputState();
	ResetAttackTickHistory();
	if(CCharacter *pLocal = m_PracticeBaseWorld.GetCharacterById(m_EnableLocalClientId))
		TrackSafeRescuePosition(m_EnableLocalClientId, pLocal);
	if(CCharacter *pDummy = m_PracticeBaseWorld.GetCharacterById(m_EnableDummyClientId))
		TrackSafeRescuePosition(m_EnableDummyClientId, pDummy);

	GameClient()->m_PredictedDummyId = CurrentPracticeDummyId();

	return PublishPracticeWorldSnapshot(m_PracticeBaseWorld, m_EnableLocalClientId, m_EnableDummyClientId);
}

void CFastPractice::Disable()
{
	if(!m_Enabled)
		return;
	GameClient()->m_PredictionPrefix.Invalidate();
	GameClient()->m_PredictedDummyId = -1;
	ReleaseBufferedActionInputState(EInputWorld::SERVER);
	// 世界树：主服务器世界 m_GameWorld 一直独立推进，练习是其 fork 出的分支。
	// 退出即销毁分支——ResetPracticeState 会结束录制会话、清掉机关炮缓存并
	// m_PracticeBaseWorld.Clear() 销毁所有实体；下次进入重新 fork。
	// 已 /pg 落盘的 .gho 组是独立文件，分支销毁后依然存在。
	ResetPracticeState();
	m_InputLock.BeginPostPracticeSuppression(2);
	GameClient()->ResumeServerPrediction();
}

void CFastPractice::Toggle(bool PreserveHeldInput)
{
	if(m_Enabled)
		Disable();
	else
		Enable(PreserveHeldInput);
}

bool CFastPractice::ConsumeKillCommand()
{
	if(!m_Enabled)
		return false;
	ResetPracticeToAnchor();
	return true;
}

void CFastPractice::StandbyCharacter(CCharacter *pChar) const
{
	if(!pChar)
		return;

	CNetObj_PlayerInput NeutralInput = *pChar->LatestInput();
	QmNeutralizePracticeInput(NeutralInput);
	QmPracticeCopyWeaponSelection(*pChar->LatestInput(), NeutralInput);
	pChar->RebaseInput(NeutralInput);

	CCharacterCore Core = pChar->GetCore();
	Core.m_Vel = vec2(0.0f, 0.0f);
	Core.m_Direction = 0;
	Core.m_Input = NeutralInput;
	Core.m_HookState = HOOK_RETRACTED;
	Core.SetHookedPlayer(-1);
	Core.m_HookPos = Core.m_Pos;
	Core.m_HookDir = vec2(0.0f, 0.0f);
	Core.m_HookTick = 0;
	Core.m_NewHook = false;
	Core.m_TriggeredEvents = 0;
	pChar->SetCore(Core);
}

void CFastPractice::ToggleLocalPracticeSpectating()
{
	if(!m_Enabled)
		return;
	m_LocalSpec = !m_LocalSpec;
	// 进入旁观先占住分支渲染权；实际推进在 UpdateLocalPrediction 的旁观帧处理。
	// 退出由 !SpectatingNow 立即调用 FinishPracticeBranchSpectating 恢复。
	if(m_LocalSpec)
		m_SpectatingBranch = m_PracticeWorldInitialized;
	else
		GameClient()->m_PredictedDummyId = CurrentPracticeDummyId();
}

void CFastPractice::FinishPracticeBranchSpectating()
{
	const EPracticeSpectateMode PrevMode = m_SpectateMode;
	m_SpectatingBranch = false;
	m_SpectateMode = EPracticeSpectateMode::NONE;
	ResumePracticeCharactersFromSpectate();

	// 离开旁观的第一帧可能还没跨过本地 tick；这里立即把分支世界发布成
	// 预测/渲染世界并同步本地角色核心，否则这一帧仍会显示旁观期间残留的
	// 服务器预测世界和旧镜头位置，表现为屏幕回闪一下之前画面。
	int LocalClientId = -1;
	int DummyClientId = -1;
	if(ResolvePracticeRoles(LocalClientId, DummyClientId))
	{
		if(m_PracticeWorldInitialized)
		{
			PublishPracticeWorldSnapshot(m_PracticeBaseWorld, LocalClientId, DummyClientId);
			CapturePracticePrevCores();
		}
		GameClient()->m_PredictedDummyId = DummyClientId;
	}
	if(PrevMode == EPracticeSpectateMode::TEAM || PrevMode == EPracticeSpectateMode::NONE)
	{
		CapturePracticeInputFilterStates(true);
		ReleaseBufferedActionInputState();
		// 旁观期间不继承指定武器。保留已对齐的按键计数，避免下一拍重复切枪。
		if(m_PracticeWorldInitialized)
		{
			if(CCharacter *pMain = m_PracticeBaseWorld.GetCharacterById(m_EnableLocalClientId))
				NormalizeWeaponSelectionInput(pMain);
			if(CCharacter *pDummy = m_PracticeBaseWorld.GetCharacterById(m_EnableDummyClientId))
				NormalizeWeaponSelectionInput(pDummy);
		}
	}
}

void CFastPractice::ResumePracticeCharactersFromSpectate()
{
	const int aClientIds[2] = {m_EnableLocalClientId, m_EnableDummyClientId};
	for(const int ClientId : aClientIds)
	{
		if(ClientId < 0 || ClientId >= MAX_CLIENTS || !m_aBranchSpecHidden[ClientId])
			continue;
		if(CCharacter *pChar = m_PracticeBaseWorld.GetCharacterById(ClientId))
		{
			// 对齐服务器 CPlayer::Pause(PAUSE_NONE) 重新插入角色：速度归零，
			// 位置、钩子状态与输入沿用旁观期间的结果（/tc 可以移动隐藏中的角色）。
			pChar->SetPredictedDead(false);
			pChar->ResetVelocity();
		}
	}
	m_aBranchSpecHidden.fill(false);
}

void CFastPractice::PrepareForSpectating()
{
	if(!m_Enabled)
		return;
	if(Client()->State() != IClient::STATE_ONLINE)
		return;
	if(GameClient()->m_Snap.m_SpecInfo.m_Active || (GameClient()->m_Snap.m_pLocalInfo && GameClient()->m_Snap.m_pLocalInfo->m_Team == TEAM_SPECTATORS))
		return;

	// 只释放练习输入并保存待机状态，调用方仍须把进入旁观的请求发给服务器。
	int LocalClientId = -1;
	int DummyClientId = -1;
	if(!ResolvePracticeRoles(LocalClientId, DummyClientId))
	{
		m_PracticeWorldInitialized = false;
		GameClient()->m_PredictedDummyId = -1;
		return;
	}
	if(!m_PracticeWorldInitialized && !InitPracticeWorld())
	{
		m_PracticeWorldInitialized = false;
		GameClient()->m_PredictedDummyId = -1;
		return;
	}

	SyncPracticeWorldConfig(m_PracticeBaseWorld);
	// 进入旁观前把分支对齐到当前练习时刻；实体绝对 tick 必须一起走，
	// 否则从这一刻开始继续推进时会看到已经过期的投射物和机关相位。
	if(!ShiftPracticeWorldTicks(static_cast<int64_t>(m_Clock.Tick()) - m_PracticeBaseWorld.GameTick()))
		return;

	StandbyCharacter(m_PracticeBaseWorld.GetCharacterById(LocalClientId));
	if(m_RequireDummy && DummyClientId >= 0)
		StandbyCharacter(m_PracticeBaseWorld.GetCharacterById(DummyClientId));

	CapturePracticeInputFilterStates();
	ReleaseBufferedActionInputState();

	PublishPracticeWorldSnapshot(m_PracticeBaseWorld, LocalClientId, m_RequireDummy ? DummyClientId : -1);
	GameClient()->m_PredictedDummyId = CurrentPracticeDummyId();
	ResetAttackTickHistory();
}

void CFastPractice::ResetPracticeToAnchor()
{
	if(!m_Enabled)
		return;

	if(!InitPracticeWorld(false))
		return;

	if(CCharacter *pMain = m_PracticeBaseWorld.GetCharacterById(m_EnableLocalClientId))
		NormalizeCharacterAfterReset(pMain, false);
	if(m_RequireDummy)
	{
		if(CCharacter *pDummy = m_PracticeBaseWorld.GetCharacterById(m_EnableDummyClientId))
			NormalizeCharacterAfterReset(pDummy, false);
	}

	PublishPracticeWorldState();
}

void CFastPractice::ResetPracticeTimelineState()
{
	m_DuoPracticeRescue.Reset();
	// 时间线整条换掉：救援点、/lasttp 从零开始。练习计时是整段会话的
	// 累计时长，不随重开清零。
	for(auto &State : m_aPracticeCommandState)
	{
		// 救援模式是用户偏好，重开后保留；其余记录都指向旧时间线，必须清空。
		State.m_HasRescueAuto = false;
		State.m_HasRescueManual = false;
		State.m_AutoTee = {};
		State.m_ManualTee = {};
		State.m_Records = {};
	}
}

bool CFastPractice::RestartPracticeFromStart()
{
	if(!m_Enabled || !m_PracticeWorldInitialized || !m_PracticeBranchLive)
		return false;

	// 快照采样时分身可能还没接入。这条时间线里没有分身，重开无法同时还原两个角色，
	// 与其恢复出半个世界，不如明确拒绝；/unpractice 后重进会重新采样。
	if(!m_PracticeStartWorld.GetCharacterById(m_EnableLocalClientId) ||
		(m_RequireDummy && !m_PracticeStartWorld.GetCharacterById(m_EnableDummyClientId)))
	{
		EchoPractice("restart unavailable: the participant set changed since practice started");
		return false;
	}

	// 入口世界中的旧按键已经过时，重开后接续当前角色的开火和两种切枪计数。
	const auto RestartInput = [&](int Id) {
		auto *pChar = m_PracticeBaseWorld.GetCharacterById(Id);
		return QmBuildPracticeSpectatorInput(pChar ? *pChar->LatestInput() : CNetObj_PlayerInput{});
	};
	const auto LocalInput = RestartInput(m_EnableLocalClientId);
	const auto DummyInput = RestartInput(m_EnableDummyClientId);

	// 世界树：主世界一直在推进，重新 fork 只会得到“现在”。这里改用启用练习那一刻的
	// 快照，机关、移动方块、投射物、开关与角色一起回到入口状态。
	const CTeamsCore BranchTeams = m_PracticeBaseWorld.m_Teams;
	CGameWorld RestartedWorld;
	if(!RestartedWorld.CopyWorldClean(&m_PracticeStartWorld))
		return false;
	// 一起平移入口快照中的开关、弹道和机关炮冷却，避免重开后立刻过期。
	if(!QmPractice::TrySetWorldTick(RestartedWorld, m_Clock.Tick()))
		return false;
	m_PracticeBaseWorld.AdoptCleanWorld(RestartedWorld);
	// 重开只重置世界实体；队伍与 solo 是整段练习会话的分支配置，不随入口快照回退。
	m_PracticeBaseWorld.m_Teams = BranchTeams;
	CGameWorld::CEntityIterator CharacterIterator(&m_PracticeBaseWorld, CGameWorld::ENTTYPE_CHARACTER);
	while(CCharacter *pChar = static_cast<CCharacter *>(CharacterIterator.Next()))
		if(const int ClientId = pChar->GetCid(); ClientId >= 0 && ClientId < MAX_CLIENTS)
			pChar->SetSolo(BranchTeams.GetSolo(ClientId));
	// 入口快照可能仍包含已经断开的分身，或缺少刚接入的分身。重开后必须
	// 按当前参与者集合重新裁剪/补建，不能把旧 client id 作为隐形容器留下。
	PrunePracticeWorld(m_PracticeBaseWorld);
	EnsurePracticeParticipants(m_PracticeBaseWorld);
	// 门副本不接管碰撞，重开后必须重新装回共享 CCollision 的端点。
	m_PracticeBaseWorld.ResetDoorCollision(Client()->GameTickSpeed());
	// 快照初刻留下的事件 tick 早已被屏障盖过，留着会在下一帧集中播放。
	m_PracticeBaseWorld.m_PredictedEvents.DropThrough(m_EventBarrierTick);
	SanitizePracticeWorldHooks(m_PracticeBaseWorld);
	SyncPracticeWorldConfig(m_PracticeBaseWorld);

	if(auto *pMain = m_PracticeBaseWorld.GetCharacterById(m_EnableLocalClientId))
		pMain->RebaseInput(LocalInput);
	if(m_RequireDummy)
		if(auto *pDummy = m_PracticeBaseWorld.GetCharacterById(m_EnableDummyClientId))
			pDummy->RebaseInput(DummyInput);

	ResetPracticeTimelineState();
	PublishPracticeWorldState();

	// 重开是一次瞬移。轨迹历史保留，只切段，避免回放里连出一条穿墙直线。
	m_Recorder.MarkBoundary(GameClient()->m_LocalWorld);
	return true;
}

void CFastPractice::SetPracticeCheckpoint()
{
	if(!m_Enabled || !m_PracticeWorldInitialized)
		return;
	// 与 /r、/tp 等聊天命令一致：操作当前控制的 tee。分身接管时按的是分身，
	// 只有解析不到当前角色（例如旁观）才回落到启用练习时的本体。
	int ClientId = CurrentLocalPracticeId();
	if(ClientId < 0)
		ClientId = m_EnableLocalClientId;
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	CCharacter *pChar = m_PracticeBaseWorld.GetCharacterById(ClientId);
	if(!pChar)
		return;
	auto &State = m_aPracticeCommandState[ClientId];
	State.m_HasCheckpoint = true;
	CapturePracticeRescueTee(pChar, m_PracticeBaseWorld.GameTick(), State.m_CheckpointTee);
	EchoPractice("practice checkpoint set");
}

void CFastPractice::RestorePracticeCheckpoint()
{
	if(!m_Enabled || !m_PracticeWorldInitialized)
		return;
	int ClientId = CurrentLocalPracticeId();
	if(ClientId < 0)
		ClientId = m_EnableLocalClientId;
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	auto &State = m_aPracticeCommandState[ClientId];
	if(!State.m_HasCheckpoint || !State.m_CheckpointTee.m_Valid)
	{
		EchoPractice("no practice checkpoint set");
		return;
	}
	CCharacter *pChar = m_PracticeBaseWorld.GetCharacterById(ClientId);
	if(!pChar)
		return;
	// 与 /r 相同，重生点只回滚 tee，不动世界状态。
	OnPracticePositionJump();
	ApplyPracticeRescueTee(pChar, State.m_CheckpointTee);
	pChar->Unfreeze();
	PublishPracticeWorldState();
}

void CFastPractice::PublishPracticeWorldState()
{
	GameClient()->m_Players.ResetPlayerAnimation(m_EnableLocalClientId);
	GameClient()->m_Players.ResetPlayerAnimation(m_EnableDummyClientId);
	// 调用方要么整条时间线重开（/kill、/restart），要么把人挪回检查点：
	// 两者都只是位置突变，练习计时继续累计，不在这里清零。
	ResetAttackTickHistory();
	if(CCharacter *pMain = m_PracticeBaseWorld.GetCharacterById(m_EnableLocalClientId))
		TrackSafeRescuePosition(m_EnableLocalClientId, pMain);
	if(m_RequireDummy && m_EnableDummyClientId >= 0)
		if(CCharacter *pDummy = m_PracticeBaseWorld.GetCharacterById(m_EnableDummyClientId))
			TrackSafeRescuePosition(m_EnableDummyClientId, pDummy);
	ReleaseBufferedActionInputState();

	// Keep camera interpolation coherent after hard reset.
	PublishPracticeWorldSnapshot(m_PracticeBaseWorld, m_EnableLocalClientId, m_RequireDummy ? m_EnableDummyClientId : -1);
	CapturePracticePrevCores();
}

bool CFastPractice::PublishPracticeWorldSnapshot(CGameWorld &World, int LocalClientId, int DummyClientId)
{
	GameClient()->InvalidateRenderedPrediction();
	CPracticePredictStateSink Sink(GameClient());
	if(!QmPublishPracticeWorldSnapshot(Sink, World, LocalClientId, DummyClientId, GameClient()->m_PredictedTick))
		return false;
	World.ResetDoorCollision(Client()->GameTickSpeed());
	// 重开、传送和重绑后不能沿用旧位置的外推样本。
	m_aPositionHistory = {};
	PublishPracticePredictedPositions(World, World.GameTick());
	return true;
}

bool CFastPractice::PublishPracticePredictionBeforeStep(CGameWorld &World, const SPracticePredictTickPlan &Plan, int Tick, bool CopyWorldToPredicted, int LocalClientId)
{
	CPracticePredictStateSink Sink(GameClient());
	return QmPublishPracticePredictionBeforeStep(Sink, World, Plan, Tick, CopyWorldToPredicted, LocalClientId);
}

void CFastPractice::PublishPracticePredictionAfterStep(CGameWorld &World, const SPracticePredictTickPlan &Plan, int Tick, int LocalClientId)
{
	CPracticePredictStateSink Sink(GameClient());
	QmPublishPracticePredictionAfterStep(Sink, World, Plan, Tick, LocalClientId);
}

void CFastPractice::PublishPracticePredictedPositions(CGameWorld &World, int Tick)
{
	// 固定按进入练习时的角色划分记录，切换控制权不交换历史。
	QmPublishPracticePredictedPosition(m_aPositionHistory[0], World, m_EnableLocalClientId, Tick);
	if(m_RequireDummy)
		QmPublishPracticePredictedPosition(m_aPositionHistory[1], World, m_EnableDummyClientId, Tick);
}

vec2 CFastPractice::FastInputPosition(int ClientId, vec2 Fallback) const
{
	int Tick = PracticeTick();
	float Intra = PracticeIntraTick();
	QmApplyFastInputOffset(SInputPreview::Configured(false).FastOffset(), Tick, Intra);
	return m_aPositionHistory[ClientId == m_EnableLocalClientId ? 0 : 1].Interpolate(Tick, Intra, Fallback);
}

bool CFastPractice::PublishPracticeNewPredictedFeedback(int Slot, CCharacter *pChar, int Tick)
{
	if(!pChar)
		return false;
	if(!QmPracticeConsumeNewPredictedTick(Tick, m_aLastFeedbackTick[Slot]))
		return false;

	const vec2 Pos = pChar->Core()->m_Pos;
	const int Events = pChar->Core()->m_TriggeredEvents;
	if(!GameClient()->m_SuppressEvents)
	{
		if(Events & COREEVENT_AIR_JUMP)
			GameClient()->m_Effects.AirJump(Pos, GameClient()->OtherTeamAlpha(pChar->GetCid()), 1.0f);
	}
	if(g_Config.m_SndGame && !GameClient()->m_SuppressEvents)
	{
		if(Events & COREEVENT_GROUND_JUMP)
			if(GetQmFocusModeDecisions().m_AirJump.m_PlaySound)
				GameClient()->m_Sounds.PlayAndRecord(CSounds::CHN_WORLD, SOUND_PLAYER_JUMP, 1.0f, Pos);
		if(Events & COREEVENT_HOOK_ATTACH_PLAYER)
			GameClient()->m_Sounds.PlayAndRecord(CSounds::CHN_WORLD, SOUND_HOOK_ATTACH_PLAYER, 1.0f, Pos);
		if(Events & COREEVENT_HOOK_ATTACH_GROUND)
			GameClient()->m_Sounds.PlayAndRecord(CSounds::CHN_WORLD, SOUND_HOOK_ATTACH_GROUND, 1.0f, Pos);
		if(Events & COREEVENT_HOOK_HIT_NOHOOK)
			GameClient()->m_Sounds.PlayAndRecord(CSounds::CHN_WORLD, SOUND_HOOK_NOATTACH, 1.0f, Pos);
	}
	return true;
}

void CFastPractice::TrackPracticeTileFeedback(int ClientId, CCharacter *pChar, const vec2 &BeforePos)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !pChar)
		return;

	const vec2 AfterPos = pChar->Core()->m_Pos;
	const CCollision *pCollision = Collision();
	const bool EnteredDeath = pCollision && pCollision->EnteredDeathAtRoundedBox(BeforePos, AfterPos, pChar->GetProximityRadius() / 3.0f);
	if(!EnteredDeath)
		return;

	// 死亡只写 /back 记录，来源是死亡前最后一次自动救援快照，与服务器
	// CCharacter::Die 写 m_LastDeath 的时机和内容一致。
	// 地图传送 tile 不写任何命令记录：服务器同样不更新 m_LastTeleTee 与 m_LastDeath。
	auto &State = m_aPracticeCommandState[ClientId];
	QmRecordPracticeDeath(State.m_Records, State.m_AutoTee);

	// 死亡 tile 的落点：manual 模式下用显式救援点，否则用最近的安全点；
	// 连救援点都还没采到时回到启用练习那一刻的起点。
	const SQmPracticeSavedTee *pTee = nullptr;
	if(State.m_RescueManual && State.m_ManualTee.m_Valid)
		pTee = &State.m_ManualTee;
	else if(State.m_AutoTee.m_Valid)
		pTee = &State.m_AutoTee;
	CCharacter *pStartChar = m_PracticeStartWorld.GetCharacterById(ClientId);

	const CCharacterCore *pCore = pChar->Core();
	const SQmPracticeDeathTileDecision DeathDecision = QmEvaluatePracticeDeathTile(
		EnteredDeath, pCore->m_Super || pCore->m_Invincible, pTee != nullptr || pStartChar != nullptr);
	if(!DeathDecision.m_PlayFeedback)
		return;

	// 服务器在 practice 队伍里对死亡 tile 只播一次/秒的死亡效果并冻结；
	// 分支世界不再冻结，改为立刻回退，所以每个新进入的 tick 播一次反馈。
	if(!GameClient()->m_SuppressEvents)
		GameClient()->m_Effects.PlayerDeath(AfterPos, ClientId, GameClient()->OtherTeamAlpha(ClientId));
	if(g_Config.m_SndGame && !GameClient()->m_SuppressEvents)
		if(GetQmFocusModeDecisions().m_PlayDeathOrSpawnSound)
			GameClient()->m_Sounds.PlayAndRecord(CSounds::CHN_WORLD, SOUND_PLAYER_DIE, 1.0f, AfterPos);

	if(!DeathDecision.m_ReturnToSavedPoint)
		return;

	// 位置突变必须切段，否则存成幽灵后回放会连出一条穿过死亡 tile 的直线。
	OnPracticePositionJump();
	if(pTee)
	{
		ApplyPracticeRescueTee(pChar, *pTee);
	}
	else if(pStartChar != nullptr)
	{
		TeleportCharacter(pChar, pStartChar->Core()->m_Pos);
	}
	pChar->Unfreeze();
}

void CFastPractice::UpdateDuoPracticeRescue(int LocalClientId, CCharacter *pLocalChar, int DummyClientId, CCharacter *pDummyChar)
{
	if(pLocalChar == nullptr || pDummyChar == nullptr || DummyClientId < 0)
	{
		// 角色暂时缺失不是解冻：暂停计时但保留已触发标记。
		m_DuoPracticeRescue.Suspend();
		return;
	}
	const bool Enabled = g_Config.m_QmDuoPracticeAutoRescue != 0;
	if(QmObserveDuoPracticeRescue(m_DuoPracticeRescue, m_PracticeRunTicks, Enabled, true,
		   IsFrozenState(pLocalChar), IsFrozenState(pDummyChar)))
	{
		RescuePracticeCharacter(LocalClientId, pLocalChar);
		RescuePracticeCharacter(DummyClientId, pDummyChar);
	}
}

void CFastPractice::TickPracticeWorldDuringSpectate()
{
	if(!m_PracticeWorldInitialized)
	{
		m_DuoPracticeRescue.Suspend();
		return;
	}

	const int LocalClientId = m_EnableLocalClientId;
	const int DummyClientId = m_RequireDummy ? m_EnableDummyClientId : -1;
	CCharacter *pLocalChar = m_PracticeBaseWorld.GetCharacterById(LocalClientId);
	CCharacter *pDummyChar = DummyClientId >= 0 ? m_PracticeBaseWorld.GetCharacterById(DummyClientId) : nullptr;
	if(!pLocalChar || (m_RequireDummy && !pDummyChar))
	{
		m_DuoPracticeRescue.Suspend();
		return;
	}

	const int BaseTick = m_PracticeBaseWorld.GameTick();
	const int TargetTick = m_Clock.Tick();
	const SPracticePredictTickPlan TickPlan = QmBuildPracticePredictTickPlan(BaseTick, TargetTick, 0, true);
	if(TickPlan.Empty())
		return;

	// 与主预测循环相同的断崖保护：超过两秒只平移时钟，不逐 tick 补算。
	if(QmPracticeCatchUpNeedsShift(TickPlan.StepCount(), Client()->GameTickSpeed()))
	{
		if(!ShiftPracticeWorldTicks(static_cast<int64_t>(TickPlan.m_FinalTickSelf) - BaseTick))
			Disable();
		return;
	}

	const bool TeamSpectating = IsBranchTeamSpectating();
	const bool SpecSpectating = IsLocalPracticeSpectating() || (!TeamSpectating && GameClient()->m_Snap.m_SpecInfo.m_Active);
	if(SpecSpectating)
		m_SpectateMode = EPracticeSpectateMode::SPEC;
	else if(TeamSpectating)
		m_SpectateMode = EPracticeSpectateMode::TEAM;
	else
		m_SpectateMode = EPracticeSpectateMode::NONE;
	const bool SpecMode = m_SpectateMode == EPracticeSpectateMode::SPEC;

	CQmAxiomQuadTimeScope PredictedQuadTime(Collision(), BaseTick, Client()->GameTickSpeed());
	m_PracticeBaseWorld.ResetDoorCollision();
	auto PreInputs = GameClient()->PredictionPreInputs();
	for(int64_t Cursor = TickPlan.m_FirstTick; Cursor <= TickPlan.m_FinalTickSelf; ++Cursor)
	{
		const int Tick = static_cast<int>(Cursor);
		Collision()->SetQmAxiomQuadTick(Tick, Client()->GameTickSpeed());
		pLocalChar = m_PracticeBaseWorld.GetCharacterById(LocalClientId);
		pDummyChar = DummyClientId >= 0 ? m_PracticeBaseWorld.GetCharacterById(DummyClientId) : nullptr;
		if(!pLocalChar || (m_RequireDummy && !pDummyChar))
		{
			m_DuoPracticeRescue.Suspend();
			return;
		}

		// 旁观期间分支世界仍是自己的时间线权威，事件只在屏障之后创建，随后统一消费。
		m_PracticeBaseWorld.m_WorldConfig.m_PredictEvents = QmPracticeTickAllowsPredictedEvents(Tick, m_EventBarrierTick);

		const auto ApplyHiddenState = [&](CCharacter *pChar) {
			if(!pChar || pChar->GetCid() < 0 || pChar->GetCid() >= MAX_CLIENTS)
				return;
			if(m_aBranchSpecHidden[pChar->GetCid()])
				pChar->PauseForPractice();
		};
		ApplyHiddenState(pLocalChar);
		ApplyHiddenState(pDummyChar);

		const vec2 LocalPosBeforeTick = pLocalChar->Core()->m_Pos;
		const vec2 DummyPosBeforeTick = pDummyChar ? pDummyChar->Core()->m_Pos : vec2(0.0f, 0.0f);
		CapturePracticePrevCores();
		if(SpecMode)
		{
			// 对齐服务器 CPlayer::ProcessPause：/spec 期间角色仍在世界里按上一份
			// 输入物理，落地且本 tick 没移动后才移出世界并保留 x_spec 轮廓。
			const auto TryPauseForSpec = [&](CCharacter *pChar) {
				if(!pChar || pChar->GetCid() < 0 || pChar->GetCid() >= MAX_CLIENTS)
					return;
				if(m_aBranchSpecHidden[pChar->GetCid()] || !QmPracticeCanServerSpecPause(pChar))
					return;
				QmApplyPracticeServerSpecPause(pChar, m_PracticeBaseWorld);
				m_aBranchSpecHidden[pChar->GetCid()] = true;
			};
			TryPauseForSpec(pLocalChar);
			TryPauseForSpec(pDummyChar);

			// 旁观期间（本地 /spec 或服务器 /spec）都不再调用 OnDirectInput/OnPredictedInput：
			// 角色沿用旁观前最后一份输入继续物理（钩住仍会被拖动），这里直接推进世界，
			// 不送中性输入，也不冻结角色。
			pLocalChar->m_CanMoveInFreeze = g_Config.m_ClPredictFreeze == 2 &&
							TargetTick - 1 - TargetTick % 2 <= Tick;
			if(pDummyChar)
				pDummyChar->m_CanMoveInFreeze = false;
			m_PracticeBaseWorld.m_GameTick = Tick;
		}
		else
		{
			// 队伍旁观/兼容旧协议：沿用待机中性输入，避免把本地操控输入带进旁观世界。
			CNetObj_PlayerInput LocalInput = QmBuildPracticeSpectatorInput(*pLocalChar->LatestInput());
			CNetObj_PlayerInput DummyInput = pDummyChar ? QmBuildPracticeSpectatorInput(*pDummyChar->LatestInput()) : CNetObj_PlayerInput{};

			StepPracticeWorld(PreInputs, m_PracticeBaseWorld, Tick, pLocalChar, pDummyChar, &LocalInput, pDummyChar ? &DummyInput : nullptr, TargetTick);
		}
		if(SpecMode)
			m_ProjectileImpacts.BeginStep(m_PracticeBaseWorld, LocalClientId, DummyClientId);
		m_PracticeBaseWorld.Tick();

		// 旁观期间画面仍在看练习分支世界：弹丸命中/爆炸与预测事件
		// 必须按分支自己的时间线播，否则和实际练习时看到的粒子/音效不一致。
		if(SpecMode)
		{
			for(const auto &TrackedProj : m_ProjectileImpacts.FinishStep(m_PracticeBaseWorld))
				ApplyTrackedProjectileEndFeedback(GameClient(), m_PracticeBaseWorld, TrackedProj, Tick);
		}

		m_PracticeRunTicks++;
		TrackPracticeTileFeedback(LocalClientId, pLocalChar, LocalPosBeforeTick);
		if(pDummyChar)
			TrackPracticeTileFeedback(DummyClientId, pDummyChar, DummyPosBeforeTick);
		// 旁观期间分支世界仍在真实推进，双人自动救援与操控时共用同一套计时与检查。
		UpdateDuoPracticeRescue(LocalClientId, pLocalChar, DummyClientId, pDummyChar);

		RecordPracticeFrames(m_PracticeBaseWorld, Tick, LocalClientId, DummyClientId);
		RecordPracticeEvents(m_PracticeBaseWorld, Tick);
		RecordPracticeSwitchState(m_PracticeBaseWorld, Tick);

		TrackSafeRescuePosition(LocalClientId, pLocalChar);
		if(pDummyChar)
			TrackSafeRescuePosition(DummyClientId, pDummyChar);

		// 旁观期间玩家仍观察练习分支世界，事件按与实际练习相同的
		// 门控消费，粒子与音效才不会和真正在跑的分支世界错位。队伍旁观仍只
		// 做去重记账，避免把不相关的练习世界声音叠到正在观察的玩家视角上。
		if(SpecMode && !GameClient()->m_SuppressEvents)
			GameClient()->HandlePredictedEvents(Tick, m_PracticeBaseWorld);
		else
			m_PracticeBaseWorld.m_PredictedEvents.Process(Tick, Client()->GameTickSpeed(),
				[](const CGameWorld::CPredictedEvent &) { return true; });
		if(SpecMode)
		{
			const int LocalTickSlot = m_EnableLocalConn >= 0 ? m_EnableLocalConn : g_Config.m_ClDummy;
			const int DummyTickSlot = LocalTickSlot ^ 1;
			if(!pLocalChar->IsPredictedDead())
				PublishPracticeNewPredictedFeedback(LocalTickSlot, pLocalChar, Tick);
			if(pDummyChar && !pDummyChar->IsPredictedDead())
				PublishPracticeNewPredictedFeedback(DummyTickSlot, pDummyChar, Tick);
		}
		m_EventBarrierTick = std::max(m_EventBarrierTick, Tick);
	}
}

bool CFastPractice::UpdateLocalPrediction()
{
	if(!m_Enabled)
		return false;

	if(Client()->State() != IClient::STATE_ONLINE)
	{
		Disable();
		return false;
	}
	// 每帧保留快速输入的按键边沿和瞄准方向。只有跨过本地 tick 边界才消费
	// 控制输入并推进世界，收到额外快照时保留上一帧的快速输入预览。
	const bool Advanced = m_Clock.Advance(time_get(), Client()->GameTickSpeed());
	if(Advanced)
		SamplePracticeInputs();
	// 服务器暂停/旁观状态只描述主世界，不能把练习分支停掉；练习内 /spec
	// 使用本地开关，真实队伍旁观仍沿用分支旁观模式。
	const bool TeamSpectating = IsBranchTeamSpectating();
	const bool LocalSpec = IsLocalPracticeSpectating();
	const bool SpectatingNow = LocalSpec || TeamSpectating;
	const bool Playing = m_Enabled && !SpectatingNow;
	if(Playing && SInputPreview::Configured(false).Enabled())
		GameClient()->m_Controls.CheckNewInput(false);

	// 离开旁观必须在帧首立即恢复并发布分支世界，不能等下一次本地 tick；
	// 否则第一帧仍会渲染旁观期间留在预测世界里的服务器身影和旧镜头位置。
	if(m_SpectatingBranch && !SpectatingNow)
	{
		FinishPracticeBranchSpectating();
		if(!Advanced)
			return m_PracticeWorldInitialized && Playing;
	}

	// 旁观不结束练习也不暂停救援计时：分支世界继续推进并保持预测/渲染权威。
	// 不再 return false 交给主世界 OnPredict，避免服务器快照和主预测覆盖分支。
	if(SpectatingNow)
	{
		if(!m_PracticeWorldInitialized)
			return false;
		m_SpectatingBranch = true;
		GameClient()->m_PredictedDummyId = -1;
		if(Advanced)
			TickPracticeWorldDuringSpectate();
		else if(GameClient()->m_NewTick)
			m_PracticeBaseWorld.ResetDoorCollision(Client()->GameTickSpeed());
		return m_Enabled && m_PracticeWorldInitialized;
	}
	if(!Advanced)
	{
		// 网络快照可能先于下一次练习步进发布。当前练习画面仍需要整张地图的门。
		if(m_PracticeWorldInitialized && Playing && GameClient()->m_NewTick)
			m_PracticeBaseWorld.ResetDoorCollision(Client()->GameTickSpeed());
		return m_PracticeWorldInitialized && Playing;
	}

	// 分支独立推进，远端角色也可能在本次步进中重新发布。
	GameClient()->InvalidateRenderedPrediction();
	GameClient()->UpdateQmAxiomPrediction();

	// 分身连接断开：降级为本体单人练习，并重新 fork 去掉分支世界里的残留分身。
	// 重新 fork 会把本地角色换到服务器世界的位置，先存住分支里的本地 tee。
	if(m_RequireDummy && !Client()->DummyConnected())
	{
		if(m_EnableLocalConn == IClient::CONN_DUMMY && m_BranchParticipants.m_Dummy >= 0)
		{
			// 开启练习时若正操控分身，活下来的主连接原来在第二槽。
			m_EnableLocalConn = IClient::CONN_MAIN;
			m_EnableLocalClientId = m_EnableDummyClientId;
			m_BranchParticipants.m_Local = m_BranchParticipants.m_Dummy;
			m_MainAnchor = m_DummyAnchor;
			m_HasPendingLocalTee = false;
		}
		if(m_PracticeBranchLive && !m_HasPendingLocalTee)
		{
			if(CCharacter *pLocalChar = m_PracticeBaseWorld.GetCharacterById(m_BranchParticipants.m_Local))
			{
				CapturePracticeRescueTee(pLocalChar, m_PracticeBaseWorld.GameTick(), m_PendingLocalTee);
				m_HasPendingLocalTee = true;
			}
		}
		m_RequireDummy = false;
		m_HasDummyAnchor = false;
		m_EnableDummyClientId = -1;
		// 即使本次重建失败，之后接入的新连接也不能继承断开者的弹体和独立冷却。
		m_BranchParticipants.m_Dummy = -1;
		m_PracticeWorldInitialized = false;
	}

	// 分身接入时拿到的 client id 可能只是连接初期的临时 id：服务器把同一条连接
	// 按正式 id 重登后，分支世界仍按旧 id 驱动一个幽灵角色。真人分身不参与模拟，
	// 画面上就会停在服务器世界最后的动作上（朝向、挥锤都卡住不动）。
	// 两条连接都要比较。只比较当前操控的一侧会漏掉另一侧重连或两个 ID 互换。
	if(m_PracticeWorldInitialized)
	{
		const SQmPracticeRebindDecision Rebind = QmResolvePracticeRebind(
			GameClient()->m_aLocalIds, m_EnableLocalConn, m_EnableLocalClientId, m_EnableDummyClientId, m_RequireDummy);
		// 分身刚上线、快照还没到时不重绑，等下一帧 id 稳定。
		if(Rebind.m_Changed && (!m_RequireDummy || Rebind.m_DummyClientId >= 0))
		{
			// 仅分身重连时保留本体位置。本体重进仍按新快照定位。
			if(Rebind.m_LocalClientId == m_EnableLocalClientId)
			{
				if(CCharacter *pLocalChar = m_PracticeBaseWorld.GetCharacterById(m_EnableLocalClientId))
				{
					CapturePracticeRescueTee(pLocalChar, m_PracticeBaseWorld.GameTick(), m_PendingLocalTee);
					m_HasPendingLocalTee = true;
				}
			}
			m_PracticeWorldInitialized = false;
		}
	}

	// 刚从旁观回到游戏时分支世界还没重新 fork，按本次连接的实际 id 重绑参与者。
	if(!m_PracticeWorldInitialized)
		TryRebindPracticeParticipants();
	if(!m_RequireDummy)
		TryAttachDummyFromSnapshot();

	int LocalClientId = -1;
	int DummyClientId = -1;
	if(!ResolvePracticeRoles(LocalClientId, DummyClientId))
	{
		// 重进过快、没观察到旁观帧时 client id 也可能已经换了：旧分支世界按旧 id
		// 建立，只有重绑并重新 fork 才能继续，否则会一直解析失败直到宽限退出。
		if(TryRebindPracticeParticipants())
			m_PracticeWorldInitialized = false;
		if(!ResolvePracticeRoles(LocalClientId, DummyClientId))
			return SuspendPracticeForTransientFailure("resolve roles");
	}

	int LocalInputConn = -1;
	int DummyInputConn = -1;
	if(!ResolveParticipantInputs(LocalClientId, DummyClientId, LocalInputConn, DummyInputConn))
		return SuspendPracticeForTransientFailure("resolve inputs");

	GameClient()->m_PredictedDummyId = DummyClientId;
	if(!m_PracticeWorldInitialized)
	{
		if(!InitPracticeWorld())
			return SuspendPracticeForTransientFailure("init practice world");
		// 只在新世界成功接管后重新对齐一次，空区间或复制失败不重复吞键。
		ReleaseBufferedActionInputState();
	}
	SyncPracticeWorldConfig(m_PracticeBaseWorld);

	const int BaseGameTick = m_PracticeBaseWorld.GameTick();
	const int FinalTickRegular = m_Clock.Tick();
	const SPracticePredictTickPlan TickPlan = QmBuildPracticePredictTickPlan(BaseGameTick, FinalTickRegular, 0, true);

	// 空区间直接原子发布插值两端。先检查源角色，避免多做一次预测世界复制。
	if(!m_PracticeBaseWorld.GetCharacterById(LocalClientId) || (m_RequireDummy && !m_PracticeBaseWorld.GetCharacterById(DummyClientId)))
		return SuspendPracticeForTransientFailure("missing practice character");
	if(TickPlan.Empty())
	{
		m_TransientFailureTicks = 0;
		PublishPracticeWorldSnapshot(m_PracticeBaseWorld, LocalClientId, DummyClientId);
		return true;
	}

	// 时钟平移失败时保留平移前的完整分支，避免继续显示上一轮的视觉外推。
	if(!GameClient()->m_PredictedWorld.CopyWorldClean(&m_PracticeBaseWorld))
		return true;
	m_TransientFailureTicks = 0;
	CCharacter *pLocalChar = nullptr;
	CCharacter *pDummyChar = nullptr;
	// 分支长时间未能发布时只平移时钟，不在主线程集中补算。
	if(QmPracticeCatchUpNeedsShift(TickPlan.StepCount(), Client()->GameTickSpeed()))
	{
		if(g_Config.m_Debug)
			dbg_msg("fast_practice", "catch-up guard: %lld steps, shifting branch clock", static_cast<long long>(TickPlan.StepCount()));
		if(!ShiftPracticeWorldTicks(static_cast<int64_t>(TickPlan.m_FinalTickSelf) - BaseGameTick) ||
			!GameClient()->m_PredictedWorld.CopyWorldClean(&m_PracticeBaseWorld))
			return true;
		pLocalChar = GameClient()->m_PredictedWorld.GetCharacterById(LocalClientId);
		pDummyChar = m_RequireDummy ? GameClient()->m_PredictedWorld.GetCharacterById(DummyClientId) : nullptr;
		if(!pLocalChar || (m_RequireDummy && !pDummyChar))
			return SuspendPracticeForTransientFailure("catch-up guard lost character");
		GameClient()->m_PredictedChar = pLocalChar->GetCore();
		GameClient()->m_Predictions.Current(LocalClientId) = GameClient()->m_PredictedChar;
		if(pDummyChar)
			GameClient()->m_Predictions.Current(DummyClientId) = pDummyChar->GetCore();
		m_PracticeBaseWorld.ResetDoorCollision(Client()->GameTickSpeed());
		GameClient()->m_PredictedTick = m_PracticeBaseWorld.GameTick();
		return true;
	}

	CQmAxiomQuadTimeScope PredictedQuadTime(Collision(), BaseGameTick, Client()->GameTickSpeed());
	// 网络快照只覆盖镜头附近。先用分支的门推进物理，不能等步进完成后才切换。
	m_PracticeBaseWorld.ResetDoorCollision();
	auto PreInputs = GameClient()->PredictionPreInputs();
	for(int64_t Cursor = TickPlan.m_FirstTick; Cursor <= TickPlan.m_FinalTickSelf; ++Cursor)
	{
		const int Tick = static_cast<int>(Cursor);
		Collision()->SetQmAxiomQuadTick(Tick, Client()->GameTickSpeed());

		pLocalChar = GameClient()->m_PredictedWorld.GetCharacterById(LocalClientId);
		pDummyChar = m_RequireDummy ? GameClient()->m_PredictedWorld.GetCharacterById(DummyClientId) : nullptr;
		if(!pLocalChar || (m_RequireDummy && !pDummyChar))
		{
			Disable();
			return false;
		}

		// 事件屏障：重算已经播过的 tick 时不允许再创建预测事件。去重表跟着世界
		// 重建，光靠 (id, tick) 匹配挡不住重复开火声，必须在源头关掉。
		GameClient()->m_PredictedWorld.m_WorldConfig.m_PredictEvents = QmPracticeTickAllowsPredictedEvents(Tick, m_EventBarrierTick);

		if(!PublishPracticePredictionBeforeStep(GameClient()->m_PredictedWorld, TickPlan, Tick, false, LocalClientId))
			return true;

		// 只消费本地采样。联网输入环保存的是真身的锁定输入，tick 也属于另一条时间线。
		CNetObj_PlayerInput LocalPracticeInput = GameClient()->m_Controls.m_aInputData[LocalInputConn];
		CNetObj_PlayerInput DummyPracticeInput = {};
		if(pDummyChar)
			DummyPracticeInput = GameClient()->m_Controls.DummyInput(DummyInputConn, g_Config.m_ClDummyHammer);
		CNetObj_PlayerInput *pInputData = &LocalPracticeInput;
		CNetObj_PlayerInput *pDummyInputData = pDummyChar ? &DummyPracticeInput : nullptr;

		FilterPracticeInput(*pInputData, LocalInputConn, true);
		if(pDummyInputData)
		{
			FilterPracticeInput(*pDummyInputData, DummyInputConn, true);
			if(g_Config.m_ClDummyHammer)
				ApplyDummyHammerAim(pLocalChar, pDummyChar, *pDummyInputData);
		}

		const vec2 LocalPosBeforeTick = pLocalChar->Core()->m_Pos;
		const vec2 DummyPosBeforeTick = pDummyChar ? pDummyChar->Core()->m_Pos : vec2(0.0f, 0.0f);
		StepPracticeWorld(PreInputs, GameClient()->m_PredictedWorld, Tick, pLocalChar, pDummyChar, pInputData, pDummyInputData, FinalTickRegular);

		m_ProjectileImpacts.BeginStep(GameClient()->m_PredictedWorld, LocalClientId, DummyClientId);
		GameClient()->m_PredictedWorld.Tick();
		// 两端都按步进后的地图判断是否刚踩入死亡区。回退后再采样安全点。
		// 分支世界每推进一 tick 记一次练习用时；服务器暂停时这个循环不跑，计时随之停住。
		// 计时跨 /r、传送、重开与死亡回退持续累计，只有进入/退出练习才归零。
		m_PracticeRunTicks++;
		TrackPracticeTileFeedback(LocalClientId, pLocalChar, LocalPosBeforeTick);
		if(pDummyChar)
			TrackPracticeTileFeedback(DummyClientId, pDummyChar, DummyPosBeforeTick);
		// 只在分支实际推进时计时。直接对两名参与者执行本地 /r，不经过服务器聊天。
		UpdateDuoPracticeRescue(LocalClientId, pLocalChar, DummyClientId, pDummyChar);
		// 采样分叉时空里本体与分身的这一 tick（多轨），连同本 tick 的交互事件，
		// 供 /pg 存成 demo 式可回看的幽灵。Rank 1 幽灵是另一个平行时空，只参与渲染。
		RecordPracticeFrames(GameClient()->m_PredictedWorld, Tick, LocalClientId, DummyClientId);
		RecordPracticeEvents(GameClient()->m_PredictedWorld, Tick);
		RecordPracticeSwitchState(GameClient()->m_PredictedWorld, Tick);

		TrackSafeRescuePosition(LocalClientId, pLocalChar);
		if(pDummyChar)
			TrackSafeRescuePosition(DummyClientId, pDummyChar);

		for(const auto &TrackedProj : m_ProjectileImpacts.FinishStep(GameClient()->m_PredictedWorld))
		{
			ApplyTrackedProjectileEndFeedback(GameClient(), GameClient()->m_PredictedWorld, TrackedProj, Tick);
		}

		// 快速练习接管预测循环，当前 tick 产生的事件必须在这里统一消费，
		// 这样开火声音和锤击反馈才能与普通预测共用同一份确认去重表。
		if(!GameClient()->m_SuppressEvents)
			GameClient()->HandlePredictedEvents(Tick);
		// 本 tick 的事件已经创建并消费；此后任何路径重算这段 tick 都不再发声。
		m_EventBarrierTick = std::max(m_EventBarrierTick, Tick);

		PublishPracticePredictionAfterStep(GameClient()->m_PredictedWorld, TickPlan, Tick, LocalClientId);
		PublishPracticePredictedPositions(GameClient()->m_PredictedWorld, Tick);

		if(PublishPracticeNewPredictedFeedback(LocalInputConn, pLocalChar, Tick))
			GameClient()->m_NewPredictedTick = true;
		if(pDummyChar)
			PublishPracticeNewPredictedFeedback(DummyInputConn, pDummyChar, Tick);
	}

	// 接回本次步进，保留仍然有效的门登记。失败时继续使用上一次完整分支。
	if(!m_PracticeBaseWorld.CommitPracticeStep(GameClient()->m_PredictedWorld, Client()->GameTickSpeed()))
		return true;
	GameClient()->m_PredictedTick = ApplyVisualFastInputPrediction(FinalTickRegular, LocalClientId, DummyClientId, LocalInputConn, DummyInputConn);
	if(GameClient()->m_NewPredictedTick)
		GameClient()->m_Ghost.OnNewPredictedSnapshot();

	return true;
}

int CFastPractice::ApplyVisualFastInputPrediction(int FinalTickRegular, int LocalClientId, int DummyClientId, int LocalInputConn, int DummyInputConn)
{
	const auto Preview = SInputPreview::Configured(false);
	const int FastInputTicks = Preview.Ticks();
	if(FastInputTicks <= 0)
		return FinalTickRegular;

	// 练习接管时不会同时执行联网外推。沿用同一个工作世界和已析构的空槽，
	// 干净复制保留练习机关且不继承联网世界的销毁回写关系。
	CGameWorld &VisualWorld = GameClient()->m_FastInputWorld;
	if(!VisualWorld.CopyWorldClean(&m_PracticeBaseWorld))
		return FinalTickRegular;

	CCharacter *pLocalChar = VisualWorld.GetCharacterById(LocalClientId);
	CCharacter *pDummyChar = m_RequireDummy ? VisualWorld.GetCharacterById(DummyClientId) : nullptr;
	if(!pLocalChar || (m_RequireDummy && !pDummyChar))
		return FinalTickRegular;

	// 视觉外推从真实末帧继续往前跑；他人是否一起外推由快速输入设置决定，
	// 关闭时停在真实末帧，避免把其他玩家画到未来位置。
	const SPracticePredictTickPlan TickPlan = QmBuildPracticePredictTickPlan(FinalTickRegular, FinalTickRegular, FastInputTicks, Preview.m_AllPlayers);

	CQmAxiomQuadTimeScope VisualQuadTime(Collision(), FinalTickRegular, Client()->GameTickSpeed());
	auto PreInputs = GameClient()->PredictionPreInputs();
	for(int64_t Cursor = TickPlan.m_FirstTick; Cursor <= TickPlan.m_FinalTickSelf; ++Cursor)
	{
		const int Tick = static_cast<int>(Cursor);
		Collision()->SetQmAxiomQuadTick(Tick, Client()->GameTickSpeed());
		pLocalChar = VisualWorld.GetCharacterById(LocalClientId);
		pDummyChar = m_RequireDummy ? VisualWorld.GetCharacterById(DummyClientId) : nullptr;
		if(!pLocalChar || (m_RequireDummy && !pDummyChar))
			return FinalTickRegular;

		if(!PublishPracticePredictionBeforeStep(VisualWorld, TickPlan, Tick, true, LocalClientId))
			return FinalTickRegular;

		CNetObj_PlayerInput LocalFastInput = GameClient()->m_Controls.m_aFastInput[LocalInputConn];
		CNetObj_PlayerInput DummyFastInput = {};
		CNetObj_PlayerInput DummyVisualInput = pDummyChar ? GameClient()->m_Controls.DummyInput(DummyInputConn, g_Config.m_ClDummyHammer) : CNetObj_PlayerInput{};
		CNetObj_PlayerInput *pInputData = &LocalFastInput;
		CNetObj_PlayerInput *pDummyInputData = pDummyChar ? &DummyVisualInput : nullptr;
		FilterPracticeInput(*pInputData, LocalInputConn, false);
		if(pDummyChar && GameClient()->GetDummyFastInput(DummyFastInput, pDummyInputData, pDummyChar, LocalInputConn, DummyInputConn))
			pDummyInputData = &DummyFastInput;
		if(pDummyInputData)
		{
			FilterPracticeInput(*pDummyInputData, DummyInputConn, false);
			if(g_Config.m_ClDummyHammer)
				ApplyDummyHammerAim(pLocalChar, pDummyChar, *pDummyInputData);
		}

		const bool TempPredEventState = VisualWorld.m_WorldConfig.m_PredictEvents;
		VisualWorld.m_WorldConfig.m_PredictEvents = false;

		StepPracticeWorld(PreInputs, VisualWorld, Tick, pLocalChar, pDummyChar, pInputData, pDummyInputData, FinalTickRegular);

		VisualWorld.Tick();
		VisualWorld.m_WorldConfig.m_PredictEvents = TempPredEventState;

		PublishPracticePredictionAfterStep(VisualWorld, TickPlan, Tick, LocalClientId);
		PublishPracticePredictedPositions(VisualWorld, Tick);
	}

	return TickPlan.m_FinalTickSelf;
}

void CFastPractice::UpdateGhostForClientId(int ClientId, SGhostData &Ghost)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
	{
		Ghost = SGhostData{};
		return;
	}

	if(GameClient()->m_Snap.m_aCharacters[ClientId].m_Active)
	{
		const CNetObj_Character &Char = GameClient()->m_Snap.m_aCharacters[ClientId].m_Cur;
		Ghost.m_Valid = true;
		Ghost.m_ClientId = ClientId;
		Ghost.m_Pos = vec2(Char.m_X, Char.m_Y);
		Ghost.m_Direction = vec2(Char.m_Direction == 0 ? 1.0f : (float)Char.m_Direction, 0.0f);
		Ghost.m_Angle = Char.m_Angle;
		Ghost.m_Weapon = Char.m_Weapon;
		Ghost.m_HookState = Char.m_HookState;
		Ghost.m_HookPos = vec2(Char.m_HookX, Char.m_HookY);
		return;
	}

	if(m_Enabled)
	{
		if(CCharacter *pChar = m_PracticeBaseWorld.GetCharacterById(ClientId))
		{
			const CCharacterCore *pCore = pChar->Core();
			Ghost.m_Valid = true;
			Ghost.m_ClientId = ClientId;
			Ghost.m_Pos = pCore->m_Pos;
			Ghost.m_Direction = vec2(pCore->m_Direction == 0 ? 1.0f : (float)pCore->m_Direction, 0.0f);
			Ghost.m_Angle = pCore->m_Angle;
			Ghost.m_Weapon = pCore->m_ActiveWeapon;
			Ghost.m_HookState = pCore->m_HookState;
			Ghost.m_HookPos = pCore->m_HookPos;
			return;
		}
	}

	Ghost = SGhostData{};
}

void CFastPractice::UpdateGhostData()
{
	if(m_Enabled)
	{
		UpdateGhostForClientId(m_EnableLocalClientId, m_MainGhost);
		UpdateGhostForClientId(m_EnableDummyClientId, m_DummyGhost);
	}
	else
	{
		UpdateGhostForClientId(GameClient()->m_aLocalIds[0], m_MainGhost);
		UpdateGhostForClientId(GameClient()->m_aLocalIds[1], m_DummyGhost);
	}
}

void CFastPractice::OnNewSnapshot()
{
	UpdateGhostData();

	if(!m_Enabled)
		return;

	if(Client()->State() != IClient::STATE_ONLINE)
	{
		Disable();
		return;
	}

	// 服务器 /pause 与 /spec 属于主世界状态，不冻结也不切换练习分支。
	// 分支旁观只由本地 /spec 开关或真实队伍旁观决定，避免快照延迟影响手感。
	if(IsLocalPracticeSpectating() || IsBranchTeamSpectating())
	{
		GameClient()->m_PredictedDummyId = -1;
		return;
	}
	if(!m_RequireDummy)
		TryAttachDummyFromSnapshot();
	GameClient()->m_PredictedDummyId = CurrentPracticeDummyId();
}

void CFastPractice::RenderGhost(const SGhostData &Ghost, float Alpha) const
{
	if(!Ghost.m_Valid || Ghost.m_ClientId < 0 || Ghost.m_ClientId >= MAX_CLIENTS)
		return;
	if(!GameClient()->m_aClients[Ghost.m_ClientId].m_Active)
		return;

	const STeeDrawInfo TeeInfo(GameClient()->m_aClients[Ghost.m_ClientId].m_RenderInfo, Ghost.m_ClientId == GameClient()->m_Snap.m_LocalClientId);
	vec2 Dir = Ghost.m_Direction;
	if(length(Dir) < 0.001f)
		Dir = vec2(1.0f, 0.0f);
	else
		Dir = normalize(Dir);

	RenderTools()->RenderTee(CAnimState::GetIdle(), TeeInfo, EMOTE_NORMAL, Dir, Ghost.m_Pos, Alpha);
}

void CFastPractice::OnRender()
{
	if(!m_Enabled)
		return;

	const auto RenderRealMarker = [&](const SGhostData &Ghost, float Alpha) {
		if(!Ghost.m_Valid)
			return;
		if(CCharacter *pPracticeChar = m_PracticeBaseWorld.GetCharacterById(Ghost.m_ClientId))
		{
			// Skip overlay when the real and local worlds are visually on top of each other.
			if(distance(pPracticeChar->Core()->m_Pos, Ghost.m_Pos) < 10.0f)
				return;
		}
		RenderGhost(Ghost, Alpha);
	};

	// 主世界影子：练习推进时，服务器那条时间线里的自己停在开练习那一刻。
	// 它和练习中的自己长同一个皮肤，重叠时很容易看错人，所以开关与不透明度
	// 都交给配置；需要干净画面的人可以整条关掉。
	if(!g_Config.m_QmFastPracticeShowMainWorld)
		return;
	const float MainAlpha = std::clamp(g_Config.m_QmFastPracticeMainWorldAlpha, 0, 100) / 100.0f;
	if(MainAlpha <= 0.0f)
		return;
	RenderRealMarker(m_MainGhost, MainAlpha);
	// 分身影子略淡：两条影子同时在场时，浅一点的那条更容易和本体分辨。
	RenderRealMarker(m_DummyGhost, MainAlpha * 0.8f);
}

void CFastPractice::EchoPractice(const char *pFormat, ...) const
{
	char aBody[256];
	va_list Args;
	va_start(Args, pFormat);
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wformat-nonliteral"
#endif
	str_format_v(aBody, sizeof(aBody), pFormat, Args);
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
	va_end(Args);

	char aMsg[320];
	str_format(aMsg, sizeof(aMsg), "[practice local] %s", aBody);
	GameClient()->Echo(aMsg);
}

bool CFastPractice::ParseCommandArgs(const char *pLine, std::vector<std::string> &vArgs)
{
	vArgs.clear();
	if(!pLine)
		return false;

	const char *p = pLine;
	while(*p)
	{
		while(*p == ' ' || *p == '\t')
			++p;
		if(*p == '\0')
			break;

		std::string Token;
		bool InQuotes = false;
		if(*p == '"')
		{
			InQuotes = true;
			++p;
		}

		while(*p)
		{
			if(InQuotes)
			{
				if(*p == '"')
				{
					++p;
					break;
				}
				if(*p == '\\' && p[1] == '"')
				{
					Token.push_back('"');
					p += 2;
					continue;
				}
				Token.push_back(*p++);
				continue;
			}

			if(*p == ' ' || *p == '\t')
				break;
			Token.push_back(*p++);
		}

		if(!Token.empty())
			vArgs.push_back(Token);

		while(*p == ' ' || *p == '\t')
			++p;
	}

	return !vArgs.empty();
}

bool CFastPractice::ParseCoordinateToken(const char *pToken, float Base, float &Out)
{
	if(!pToken || pToken[0] == '\0')
		return false;

	const bool Relative = pToken[0] == '~';
	const char *pValue = Relative ? pToken + 1 : pToken;
	float Parsed = 0.0f;
	if(pValue[0] != '\0' && !str_tofloat(pValue, &Parsed))
		return false;

	if(std::isnan(Parsed) || std::isinf(Parsed))
		return false;

	Out = (Relative ? Base : 0.0f) + Parsed * 32.0f;
	return true;
}

int CFastPractice::FindClientByName(const char *pName) const
{
	if(!pName || pName[0] == '\0')
		return -1;

	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		if(!GameClient()->m_aClients[ClientId].m_Active)
			continue;
		if(str_comp(GameClient()->m_aClients[ClientId].m_aName, pName) == 0)
			return ClientId;
	}

	return -1;
}

void CFastPractice::NormalizeCharacterAfterReset(CCharacter *pChar, bool KeepFreezeFlags, bool ResetHook) const
{
	if(!pChar)
		return;

	CCharacterCore Core = pChar->GetCore();
	Core.m_Vel = vec2(0.0f, 0.0f);
	Core.m_Jumped = 0;
	Core.m_JumpedTotal = 0;
	if(ResetHook)
	{
		// 复位/重生后的钩子直接回到空闲，不留在 RETRACTED：按住钩子键时下一
		// tick 仍能立刻发射，否则会一直卡到松手。
		Core.m_HookState = HOOK_IDLE;
		Core.m_HookPos = Core.m_Pos;
		Core.m_HookDir = vec2(0.0f, 0.0f);
		Core.m_HookTick = 0;
		Core.m_NewHook = false;
		Core.SetHookedPlayer(-1);
		Core.m_AttachedPlayers.clear();
	}
	if(!KeepFreezeFlags)
	{
		Core.m_DeepFrozen = false;
		Core.m_LiveFrozen = false;
		Core.m_IsInFreeze = false;
		Core.m_FreezeEnd = 0;
	}
	pChar->SetCore(Core);
	pChar->m_Pos = Core.m_Pos;
	pChar->m_PrevPos = Core.m_Pos;
	pChar->m_PrevPrevPos = Core.m_Pos;
	pChar->ResetVelocity();
	if(!KeepFreezeFlags)
	{
		pChar->Unfreeze();
		pChar->m_FreezeTime = 0;
	}
	pChar->m_CanMoveInFreeze = false;
	pChar->m_FrozenLastTick = false;

	pChar->RebaseInput(QmBuildPracticeRelocationInput(*pChar->LatestInput()));
}

void CFastPractice::NormalizeDefaultPracticeWeapons(CCharacter *pChar, bool HasExplicitWeaponFlags) const
{
	if(!pChar)
		return;

	CCharacterCore Core = pChar->GetCore();
	if(!HasExplicitWeaponFlags)
	{
		Core.m_aWeapons[WEAPON_HAMMER].m_Got = true;
		Core.m_aWeapons[WEAPON_GUN].m_Got = true;
	}
	if(Core.m_aWeapons[WEAPON_HAMMER].m_Got)
		Core.m_aWeapons[WEAPON_HAMMER].m_Ammo = -1;
	if(Core.m_aWeapons[WEAPON_GUN].m_Got)
		Core.m_aWeapons[WEAPON_GUN].m_Ammo = -1;
	if(Core.m_ActiveWeapon < WEAPON_HAMMER || Core.m_ActiveWeapon >= NUM_WEAPONS || !Core.m_aWeapons[Core.m_ActiveWeapon].m_Got)
	{
		if(Core.m_aWeapons[WEAPON_GUN].m_Got)
			Core.m_ActiveWeapon = WEAPON_GUN;
		else if(Core.m_aWeapons[WEAPON_HAMMER].m_Got)
			Core.m_ActiveWeapon = WEAPON_HAMMER;
		else
		{
			for(int Weapon = WEAPON_SHOTGUN; Weapon < NUM_WEAPONS; Weapon++)
			{
				if(Core.m_aWeapons[Weapon].m_Got)
				{
					Core.m_ActiveWeapon = Weapon;
					break;
				}
			}
		}
	}
	pChar->SetCore(Core);
}

void CFastPractice::NormalizeWeaponSelectionInput(CCharacter *pChar) const
{
	if(!pChar)
		return;

	CNetObj_PlayerInput Input = *pChar->LatestInput();
	Input.m_WantedWeapon = 0;
	pChar->RebaseInput(Input);
}

void CFastPractice::TeleportCharacter(CCharacter *pChar, const vec2 &Pos) const
{
	if(!pChar)
		return;

	CCharacterCore Core = pChar->GetCore();
	Core.m_Pos = Pos;
	pChar->SetCore(Core);
	pChar->m_Pos = Pos;
	pChar->m_PrevPos = Pos;
	pChar->m_PrevPrevPos = Pos;
	// 与服务器 /tp、/tc 一致：传送只挪位置并清速度/跳跃/冻结，不断开已经挂住的钩子。
	NormalizeCharacterAfterReset(pChar, false, false);
}

void CFastPractice::RecordPracticeCommandTeleport(int ClientId, CCharacter *pChar)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !pChar)
		return;

	// 服务器在 Teleport 之后先 ResetJumps/Unfreeze/ResetVelocity 再存 m_LastTeleTee，
	// 调用方已经做过等价的角色整理，这里直接采整份 tee。
	SQmPracticeSavedTee Tee;
	CapturePracticeRescueTee(pChar, m_PracticeBaseWorld.GameTick(), Tee);
	QmRecordPracticeCommandTeleport(m_aPracticeCommandState[ClientId].m_Records, Tee);
}

bool CFastPractice::IsInFreezePickupRange(CCharacter *pChar) const
{
	// 对齐服务器 CCharacter::TrySetRescue：站在冻结拾取物的作用范围内时不能刷新救援点。
	// 服务器只在不处于冻结区域时才扫描，调用方已经先判断了 m_IsInFreeze。
	if(!pChar || pChar->Core()->m_IsInFreeze)
		return false;

	CEntity *apEnts[9];
	const int Num = pChar->GameWorld()->FindEntities(pChar->m_Pos,
		pChar->GetProximityRadius() + CPickup::ms_CollisionExtraSize, apEnts, 9, CGameWorld::ENTTYPE_PICKUP);
	for(int i = 0; i < Num; i++)
	{
		if(static_cast<CPickup *>(apEnts[i])->Type() == POWERUP_FREEZE)
			return true;
	}
	return false;
}

void CFastPractice::CapturePracticeRescueTee(const CCharacter *pChar, int NowTick, SQmPracticeSavedTee &Tee) const
{
	if(!pChar)
		return;
	// 核心字段与服务器 CSaveTee 对应；角色侧字段单独补齐，Rescue() 不恢复的那部分
	//（速度、钩子、触发事件）由 QmApplyPracticeRescueCore 统一清空。
	QmCapturePracticeRescueCore(*pChar->Core(), NowTick, Tee);
	Tee.m_TeleCheckpoint = pChar->m_TeleCheckpoint;
	Tee.m_FreezeTime = pChar->m_FreezeTime;
	Tee.m_ReloadTimer = pChar->GetReloadTimer();
	Tee.m_LastWeapon = pChar->GetLastWeapon();
	Tee.m_QueuedWeapon = pChar->GetQueuedWeapon();
	Tee.m_NinjaJetpack = pChar->m_NinjaJetpack;
	Tee.m_TuneZone = pChar->GetPureTuneZone();
}

void CFastPractice::ApplyPracticeRescueTee(CCharacter *pChar, const SQmPracticeSavedTee &Tee) const
{
	if(!pChar || !Tee.m_Valid)
		return;

	// 只在有效的救援记录恢复时重新登记。普通 SetCore 编辑不会让死亡角色复活。
	pChar->SetPredictedDead(false);
	CCharacterCore Core = pChar->GetCore();
	QmApplyPracticeRescueCore(Core, pChar->GameWorld()->GameTick(), Tee);
	pChar->SetCore(Core);

	pChar->m_Pos = Tee.m_Pos;
	pChar->m_PrevPos = Tee.m_Pos;
	pChar->m_PrevPrevPos = Tee.m_Pos;
	pChar->m_FreezeTime = Tee.m_FreezeTime;
	pChar->m_TeleCheckpoint = Tee.m_TeleCheckpoint;
	pChar->m_NinjaJetpack = Tee.m_NinjaJetpack;
	pChar->SetReloadTimer(Tee.m_ReloadTimer);
	pChar->SetLastWeapon(Tee.m_LastWeapon);
	pChar->SetQueuedWeapon(Tee.m_QueuedWeapon);
	pChar->SetTuneZone(Tee.m_TuneZone);
	// 服务器 CSaveTee::Load 末尾用 SetSolo 同时更新角色核心与队伍核心。
	pChar->SetSolo(Tee.m_Solo);

	pChar->RebaseInput(QmBuildPracticeRelocationInput(*pChar->LatestInput()));
}

bool CFastPractice::IsInPracticePenaltyVolume(const CCharacter *pChar) const
{
	if(!pChar)
		return false;
	const CCharacterCore *pCore = pChar->Core();
	const float Size = CCharacterCore::PhysicalSize();
	return QmPracticeBoxTouchesPenaltyVolume(pCore->m_Pos, Size, QmCollision::CPenaltyArea(*Collision(), pCore->m_Pos, Size * 0.5f));
}

void CFastPractice::TrackSafeRescuePosition(int ClientId, CCharacter *pChar)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !pChar || pChar->IsPredictedDead())
		return;
	const CCharacterCore *pCore = pChar->Core();
	// 救援点规则对齐服务器 CCharacter::TrySetRescue(RESCUEMODE_AUTO)：只要
	// 不在冻结/水体积、非深冻、站在地面且不在冻结拾取物范围，就每个 tick 覆盖。
	// 不看 m_FreezeTime：被普通冻结但落在普通平台上时服务器同样会刷新救援点，
	// 这里若跳过，/r 会带人回到更早的平台，而不是在当前平台直接解冻。
	if(!QmPracticeCanSetRescuePoint(pCore->m_IsInFreeze, pCore->m_DeepFrozen,
		   pChar->IsGrounded(), IsInFreezePickupRange(pChar)) ||
		IsInPracticePenaltyVolume(pChar))
		return;

	auto &State = m_aPracticeCommandState[ClientId];
	State.m_HasRescueAuto = true;
	CapturePracticeRescueTee(pChar, pChar->GameWorld()->GameTick(), State.m_AutoTee);
}

bool CFastPractice::FindFinishPosition(vec2 &OutPos) const
{
	if(Collision() == nullptr || Collision()->GetWidth() <= 0 || Collision()->GetHeight() <= 0)
		return false;

	const int NumTiles = Collision()->GetWidth() * Collision()->GetHeight();
	for(int Index = 0; Index < NumTiles; Index++)
	{
		if(Collision()->GetTileIndex(Index) == TILE_FINISH)
		{
			OutPos = Collision()->GetPos(Index);
			return true;
		}
	}
	for(int Index = 0; Index < NumTiles; Index++)
	{
		if(Collision()->GetFrontTileIndex(Index) == TILE_FINISH)
		{
			OutPos = Collision()->GetPos(Index);
			return true;
		}
	}
	return false;
}
