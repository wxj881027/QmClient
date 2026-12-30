#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_PRACTICE_BRANCH_STATE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_PRACTICE_BRANCH_STATE_H

#include <engine/client/enums.h>
#include <engine/shared/protocol.h>

#include <generated/protocol.h>

#include <game/client/components/qmclient/input_state.h>
#include <game/client/components/qmclient/world_event_gate.h>
#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/gameworld.h>
#include <game/client/prediction/tick_shift.h>

#include <algorithm>
#include <string_view>
#include <vector>

// 快速练习分支世界的生命周期判定。这里只放不依赖 CUi / CGameClient 的纯策略，
// 让「重进换 id」「真实输入锁」「瞬态失败宽限」「暂停平移事件」这些出过实机
// 问题的路径可以被行为测试直接覆盖。

// 开火位图里 bit0 表示「本 tick 按下」。把按住状态改写成已释放，避免服务器把
// 练习期间一直按住的键当成一次新的按下（退出或重开落地时立刻挥锤、开枪）。
inline int QmPracticeReleasedFireState(int FireState)
{
	return QmReleasedFireState(FireState) & INPUT_STATE_MASK;
}

// 换武器字段是计数器，不是布尔值：把它归零再恢复真实输入时，CountInput 会把
// 历史累计值当成大量上/下一把按键，落地后武器疯狂跳。
inline void QmPracticeCopyWeaponSelection(const CNetObj_PlayerInput &From, CNetObj_PlayerInput &To)
{
	To.m_WantedWeapon = From.m_WantedWeapon;
	To.m_NextWeapon = From.m_NextWeapon;
	To.m_PrevWeapon = From.m_PrevWeapon;
}

// 瞬移、双人救援会在同一条时间线中直接替换角色位置。保留三个当前计数，
// 既不模拟额外松手，也不把仍然按住的键在下一步重新记成按下。
inline CNetObj_PlayerInput QmBuildPracticeRelocationInput(const CNetObj_PlayerInput &Latest)
{
	CNetObj_PlayerInput Input{};
	Input.m_TargetY = -1;
	SQmInputCounters::From(Latest).Store(Input);
	Input.m_WantedWeapon = Latest.m_WantedWeapon;
	return Input;
}

// 只压制开火，保留换武器计数器连续性（分支世界的过渡 tick 用）。
inline void QmPracticeSuppressFireInput(CNetObj_PlayerInput &Input, int FireState)
{
	Input.m_Fire = FireState & INPUT_STATE_MASK;
}

// 旁观时仍会执行 OnDirectInput。计数器直接归零会让 CountInput 把回绕算成按下，
// 因此只释放当前角色的开火键，其余输入（含换武器计数器）保持中性连续。
inline CNetObj_PlayerInput QmBuildPracticeSpectatorInput(const CNetObj_PlayerInput &Latest)
{
	CNetObj_PlayerInput Input = {};
	Input.m_TargetY = -1;
	QmPracticeSuppressFireInput(Input, QmPracticeReleasedFireState(Latest.m_Fire));
	QmPracticeCopyWeaponSelection(Latest, Input);
	return Input;
}

// 压制动作请求：只改开火位图与换武器请求，不动瞄准、移动或钩子。
inline void QmPracticeSuppressActionInput(CNetObj_PlayerInput &Input, const SQmInputCounters &Released)
{
	Released.Store(Input);
	Input.m_WantedWeapon = 0;
}

// 练习期间发往真实服务器的输入：保留瞄准与钩子（挂墙本体不会松钩掉落），
// 释放移动、跳跃与开火。WantedWeapon 由调用方传入进入练习时的可见武器，
// 让服务器保持在同一条武器上，退出后不会突然变成手枪。
// 瞄准为零向量时补一个合法方向。
inline CNetObj_PlayerInput QmBuildPracticeServerLockedInput(const CNetObj_PlayerInput &Source, int WantedWeapon = 0)
{
	CNetObj_PlayerInput Input = Source;
	if(Input.m_TargetX == 0 && Input.m_TargetY == 0)
		Input.m_TargetX = 1;
	Input.m_Direction = 0;
	Input.m_Jump = 0;
	QmPracticeSuppressActionInput(Input, SQmInputCounters::From(Input).Released());
	Input.m_WantedWeapon = WantedWeapon;
	return Input;
}

// 没有可锁定的服务器输入时使用的中性输入：清掉移动/跳跃/钩子/换武器，
// 保留瞄准方向（零向量时补一个合法方向），开火位图改为已释放。
inline void QmNeutralizePracticeInput(CNetObj_PlayerInput &Input)
{
	Input.m_Direction = 0;
	Input.m_Jump = 0;
	Input.m_Hook = 0;
	QmPracticeSuppressActionInput(Input, SQmInputCounters::From(Input).Released());
	if(Input.m_TargetX == 0 && Input.m_TargetY == 0)
	{
		Input.m_TargetX = 1;
		Input.m_TargetY = 0;
	}
}

// 服务器 /spec（CPlayer::PAUSE_SPEC）在落地且静止后才调用 CCharacter::Pause(true)
// 把角色移出世界；没落地前与 /pause 一样留在世界里按上一份输入继续物理。
inline bool QmPracticeCanServerSpecPause(CCharacter *pCharacter)
{
	return pCharacter != nullptr && pCharacter->IsGrounded() &&
	       pCharacter->Core()->m_Pos == pCharacter->m_PrevPos;
}

// 对齐服务器 CCharacter::Pause(true) 的移除部分：钩在玩家身上的钩子必须断开
// （服务器注释：保留会允许作弊），并释放挂在本角色身上的其他钩子。
// 分支世界保留实体本身供 /tc 与恢复使用，用 m_PredictedDead 停止 tick 与渲染，
// 由调用方另画服务器同款 x_spec 轮廓。
inline void QmApplyPracticeServerSpecPause(CCharacter *pCharacter, CGameWorld &World)
{
	if(!pCharacter)
		return;

	CCharacterCore Core = pCharacter->GetCore();
	if(Core.HookedPlayer() != -1)
	{
		Core.SetHookedPlayer(-1);
		Core.m_HookState = HOOK_RETRACTED;
		Core.m_HookPos = Core.m_Pos;
		Core.m_TriggeredEvents |= COREEVENT_HOOK_RETRACT;
	}
	// 隐藏角色停止 tick，上一 tick 的触发事件不能留到下一 tick 被重新消费。
	Core.m_TriggeredEvents = 0;
	pCharacter->SetCore(Core);
	World.ReleaseHooked(pCharacter->GetCid());
	pCharacter->PauseForPractice();
}

// 练习录制的事件过滤：只保留 .qmevt 读取器认识、且播放侧当时确实会发声/画特效
// 的类型。世界音效与查看模式共用 QmShouldPlayWorldSound；地图世界音效与
// DispatchViewEvent 一样只看游戏音效总开关。
inline bool QmShouldRecordPracticeEvent(int EventId, int ExtraInfo, bool SndGame, bool PlayJumpSound,
	bool PlayDeathOrSpawnSound, bool RaceSounds, bool SndGun, bool SndLongPain)
{
	switch(EventId)
	{
	case NETEVENTTYPE_HAMMERHIT:
	case NETEVENTTYPE_EXPLOSION:
	case NETEVENTTYPE_DAMAGEIND:
		return true;
	case NETEVENTTYPE_SOUNDWORLD:
		return QmShouldPlayWorldSound(ExtraInfo, SndGame, PlayJumpSound, PlayDeathOrSpawnSound, RaceSounds, SndGun, SndLongPain);
	case NETEVENTTYPE_MAPSOUNDWORLD:
		return SndGame;
	default:
		return false;
	}
}

// 分身晚接入时，主角色必须继续沿用进入练习前的锁定输入；只有还没锁过的槽位
// （新接入的分身）才重新采样。按连接槽位对应的 client id 判断，而不是槽位号，
// 因为 cl_dummy 切换会改变哪个槽位控制哪个角色。
inline bool QmPracticeShouldCaptureServerLockedInput(bool Enabled, bool AlreadyLocked, int SlotClientId, int EnableLocalClientId)
{
	return !Enabled || !AlreadyLocked || SlotClientId != EnableLocalClientId;
}

// 入口角色与连接绑定到整段练习，切换视角只改变当前操作的人。
inline int QmPracticeInputSlot(int ClientId, int LocalConnection, int LocalClientId, int DummyClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || LocalConnection < 0 || LocalConnection >= NUM_DUMMIES)
		return -1;
	if(ClientId == LocalClientId)
		return LocalConnection;
	return ClientId == DummyClientId ? LocalConnection ^ 1 : -1;
}

inline bool QmIsPracticeParticipant(int ClientId, int EnableLocalClientId, int EnableDummyClientId)
{
	return ClientId >= 0 && ClientId < MAX_CLIENTS &&
	       (ClientId == EnableLocalClientId || ClientId == EnableDummyClientId);
}

struct SQmPracticeEyeEmoteState
{
	int m_Emote = -1;
	int m_EndTick = -1;
};

inline bool QmPracticeEyeEmoteNameEquals(std::string_view Name, std::string_view Expected)
{
	if(Name.size() != Expected.size())
		return false;
	for(size_t Index = 0; Index < Name.size(); ++Index)
	{
		char Left = Name[Index];
		char Right = Expected[Index];
		if(Left >= 'A' && Left <= 'Z')
			Left = (char)(Left - 'A' + 'a');
		if(Right >= 'A' && Right <= 'Z')
			Right = (char)(Right - 'A' + 'a');
		if(Left != Right)
			return false;
	}
	return true;
}

// 与服务器 /emote 使用同一组名字；close 是 blink 的别名。
inline int QmParsePracticeEyeEmote(std::string_view Name)
{
	if(QmPracticeEyeEmoteNameEquals(Name, "normal"))
		return EMOTE_NORMAL;
	if(QmPracticeEyeEmoteNameEquals(Name, "pain"))
		return EMOTE_PAIN;
	if(QmPracticeEyeEmoteNameEquals(Name, "happy"))
		return EMOTE_HAPPY;
	if(QmPracticeEyeEmoteNameEquals(Name, "surprise"))
		return EMOTE_SURPRISE;
	if(QmPracticeEyeEmoteNameEquals(Name, "angry"))
		return EMOTE_ANGRY;
	if(QmPracticeEyeEmoteNameEquals(Name, "blink") || QmPracticeEyeEmoteNameEquals(Name, "close"))
		return EMOTE_BLINK;
	return -1;
}

inline bool QmPracticeEyeEmoteActive(const SQmPracticeEyeEmoteState &Override, int Tick)
{
	return Override.m_Emote >= 0 && Override.m_Emote < NUM_EMOTES && Override.m_EndTick >= Tick;
}

// 练习参与者的眼睛以分支世界为准：服务器输入被锁成中性后会长期判 AFK，
// 快照表情固定成眨眼；快照也可能停在主世界的冻结/疼痛表情上。分支里正常
// 站立时只接受 happy/angry/surprised 这类明确表情，blink/pain 不再泄漏；
// 真正冻结时由分支核心给出 blink/pain。手动 /emote 在有效期内优先。
inline int QmResolvePracticeEyeEmote(int ServerEmote, bool ServerActive, bool ServerAfk,
	bool BranchDeepFrozen, bool BranchLiveFrozen, bool BranchFrozen, int ConfiguredEmote,
	const SQmPracticeEyeEmoteState &Override, int Tick)
{
	if(QmPracticeEyeEmoteActive(Override, Tick))
		return Override.m_Emote;
	if(BranchDeepFrozen || BranchLiveFrozen)
		return EMOTE_PAIN;
	if(BranchFrozen)
		return EMOTE_BLINK;
	if(ServerActive && !ServerAfk && ServerEmote >= 0 && ServerEmote < NUM_EMOTES &&
		ServerEmote != EMOTE_BLINK && ServerEmote != EMOTE_PAIN)
		return ServerEmote;
	return std::clamp(ConfiguredEmote, 0, NUM_EMOTES - 1);
}

// 练习命令、检查点与死亡回退都作用在“当前控制的 tee”上：cl_dummy 切换后，
// 用户按的键属于另一条连接。控制连接不是参与者时退回另一条参与者连接；
// 两条都不是（旁观、掉线）返回 -1，由调用方决定是否回退到启用时的本体。
// 不能用启用时记录的 m_EnableLocalClientId 直接代替——分身接管时那会操作错人。
inline int QmResolveControlledPracticeClientId(const int aLocalIds[NUM_DUMMIES], bool ControlDummy, int EnableLocalClientId, int EnableDummyClientId)
{
	const int ActiveClientId = aLocalIds[ControlDummy ? 1 : 0];
	if(QmIsPracticeParticipant(ActiveClientId, EnableLocalClientId, EnableDummyClientId))
		return ActiveClientId;

	const int InactiveClientId = aLocalIds[ControlDummy ? 0 : 1];
	if(QmIsPracticeParticipant(InactiveClientId, EnableLocalClientId, EnableDummyClientId))
		return InactiveClientId;

	return -1;
}

// 服务器 HandleSkippableTiles：super / invincible 时死亡 tile 完全不生效（也不播死亡反馈）；
// 练习队伍里命中死亡 tile 只是 Freeze()。快速练习的分支世界把这个反馈改成
// “播一次死亡效果并回到救援点”，与 /r 的落点一致。
struct SQmPracticeDeathTileDecision
{
	bool m_PlayFeedback = false;
	bool m_ReturnToSavedPoint = false;
};

inline SQmPracticeDeathTileDecision QmEvaluatePracticeDeathTile(bool NewlyInDeath, bool InvincibleOrSuper, bool HasSavedPoint)
{
	SQmPracticeDeathTileDecision Decision;
	// 只在“刚踩进去”的那一 tick 触发：停在 tile 边缘时不能每 tick 都传送。
	if(!NewlyInDeath || InvincibleOrSuper)
		return Decision;
	Decision.m_PlayFeedback = true;
	Decision.m_ReturnToSavedPoint = HasSavedPoint;
	return Decision;
}

struct SQmPracticeRebindDecision
{
	bool m_Changed = false;
	int m_LocalClientId = -1;
	int m_DummyClientId = -1;
	// 旧 id 的检查点、救援点需要迁移到新 id；参与者 id 互换时不迁移，
	// 否则会把本体的状态覆盖到分身槽位上。
	bool m_MigrateLocalState = false;
	bool m_MigrateDummyState = false;
};

// 服务器死亡重进会分配新的 client id。角色身份跟着启用时的连接走（LocalConn），
// 而不是跟着 cl_dummy 当前指向，这样中途切换控制对象也不会把两个参与者互换。
// 分身重连期间允许暂时为 -1，连回来后的下一次重绑会补上。
inline SQmPracticeRebindDecision QmResolvePracticeRebind(const int aLocalIds[NUM_DUMMIES], int LocalConn, int OldLocalId, int OldDummyId, bool RequireDummy)
{
	SQmPracticeRebindDecision Decision;
	if(LocalConn < 0 || LocalConn >= NUM_DUMMIES)
		return Decision;
	const int LocalId = aLocalIds[LocalConn];
	if(LocalId < 0 || LocalId >= MAX_CLIENTS)
		return Decision;
	Decision.m_LocalClientId = LocalId;

	if(RequireDummy)
	{
		const int DummyId = aLocalIds[LocalConn ^ 1];
		if(DummyId >= 0 && DummyId < MAX_CLIENTS && DummyId != LocalId)
			Decision.m_DummyClientId = DummyId;
	}

	Decision.m_Changed = Decision.m_LocalClientId != OldLocalId || Decision.m_DummyClientId != OldDummyId;
	Decision.m_MigrateLocalState = OldLocalId >= 0 && OldLocalId < MAX_CLIENTS &&
				       Decision.m_LocalClientId != OldLocalId && Decision.m_LocalClientId != OldDummyId;
	Decision.m_MigrateDummyState = OldDummyId >= 0 && OldDummyId < MAX_CLIENTS &&
				       Decision.m_DummyClientId >= 0 && Decision.m_DummyClientId != OldDummyId && Decision.m_DummyClientId != OldLocalId;
	return Decision;
}

enum class EQmPracticeTransientFailureAction
{
	HOLD,
	DISABLE,
};

// 角色或输入短暂解析失败时先冻结分支世界等恢复；超过宽限才真正退出练习。
inline int QmPracticeTransientGraceTicks(int TickSpeed)
{
	return std::max(TickSpeed, 1) * 2;
}

inline EQmPracticeTransientFailureAction QmResolvePracticeTransientFailure(int ConsecutiveFailures, int GraceTicks)
{
	return ConsecutiveFailures <= GraceTicks ? EQmPracticeTransientFailureAction::HOLD : EQmPracticeTransientFailureAction::DISABLE;
}

// 重新 fork 会把分支世界换回服务器世界的开关状态，练习里 /setswitch 的改动会因此
// 丢失。把旧分支的开关状态搬进新分支：定时开关的结束/更新时间按 tick 差平移，
// 剩余时长保持不变；无限期开关的 tick 是 0，不平移。开关数量对不上（换图）时整份放弃。
[[nodiscard]] inline bool QmCarryPracticeSwitchers(std::vector<SSwitchers> &vTarget, const std::vector<SSwitchers> &vSource, int64_t TickDelta)
{
	if(vSource.size() != vTarget.size())
		return false;
	// 整份预检后再发布。任何正数时间戳平移越界时保留新世界状态，避免混合两条时间轴。
	for(const auto &Row : vSource)
	{
		for(int Team = 0; Team < NUM_DDRACE_TEAMS; ++Team)
		{
			const int End = Row.m_aEndTick[Team];
			const int Last = Row.m_aLastUpdateTick[Team];
			if((End > 0 && !QmTickShift::CanShift(End, TickDelta)) ||
				(Last > 0 && !QmTickShift::CanShift(Last, TickDelta)))
				return false;
		}
	}
	for(size_t Index = 0; Index < vTarget.size(); Index++)
	{
		SSwitchers Carried = vSource[Index];
		for(int Team = 0; Team < NUM_DDRACE_TEAMS; Team++)
		{
			if(Carried.m_aEndTick[Team] > 0)
				Carried.m_aEndTick[Team] = static_cast<int>(Carried.m_aEndTick[Team] + TickDelta);
			if(Carried.m_aLastUpdateTick[Team] > 0)
				Carried.m_aLastUpdateTick[Team] = static_cast<int>(Carried.m_aLastUpdateTick[Team] + TickDelta);
		}
		vTarget[Index] = Carried;
	}
	return true;
}

// 事件屏障：<= BarrierTick 的分支 tick 已经创建并消费过预测事件。
// 分支世界重新 fork（重进服务器、分身重连）会从服务器 tick 往回重算一段已经
// 播过的 tick；预测事件去重依赖世界里的队列记录，而重建世界会把记录换成
// 服务器世界那份旧快照，同一 tick 的开火声因此会被再排一份、再播一次。
// 屏障随分支时钟单调前进，重算范围内的 tick 直接关闭事件创建。
inline bool QmPracticeTickAllowsPredictedEvents(int Tick, int BarrierTick)
{
	return Tick > BarrierTick;
}

// 快速练习参与者的渲染状态。服务器快照的 ReadDDNet 会把主世界时间线的 Solo、
// 冻结与能力标志写进 ClientData 与 m_Predicted；本地/分身 Tee 的皮肤、武器隐藏
// 和左上角 HUD 都直接读这两份，所以渲染前必须把分支核心的完整状态统一写回。
// 只覆盖单个字段会让 HUD 图标在快照节拍上反复闪烁。
template<typename TClientData>
void QmApplyPracticeRenderState(TClientData &Client, const CCharacterCore &BranchCore)
{
	Client.m_Solo = BranchCore.m_Solo;
	Client.m_Jetpack = BranchCore.m_Jetpack;
	Client.m_CollisionDisabled = BranchCore.m_CollisionDisabled;
	Client.m_HammerHitDisabled = BranchCore.m_HammerHitDisabled;
	Client.m_GrenadeHitDisabled = BranchCore.m_GrenadeHitDisabled;
	Client.m_LaserHitDisabled = BranchCore.m_LaserHitDisabled;
	Client.m_ShotgunHitDisabled = BranchCore.m_ShotgunHitDisabled;
	Client.m_HookHitDisabled = BranchCore.m_HookHitDisabled;
	Client.m_Super = BranchCore.m_Super;
	Client.m_Invincible = BranchCore.m_Invincible;
	Client.m_EndlessHook = BranchCore.m_EndlessHook;
	Client.m_EndlessJump = BranchCore.m_EndlessJump;
	Client.m_HasTelegunGrenade = BranchCore.m_HasTelegunGrenade;
	Client.m_HasTelegunGun = BranchCore.m_HasTelegunGun;
	Client.m_HasTelegunLaser = BranchCore.m_HasTelegunLaser;
	Client.m_FreezeEnd = BranchCore.m_FreezeEnd;
	Client.m_DeepFrozen = BranchCore.m_DeepFrozen;
	Client.m_LiveFrozen = BranchCore.m_LiveFrozen;
	Client.m_IsInFreeze = BranchCore.m_IsInFreeze;

	// 猜测核心同样以分支为准，避免快照覆盖武器、跳跃和 solo 等展示字段。
	Client.m_Predicted = BranchCore;
}

// 旁观（Q）时预测循环停摆，分支世界仍按 tick 推进；镜头和 Tee 渲染必须在
// 上一 tick 与当前 tick 之间插值，否则高刷新率下会看到 60Hz 台阶式移动。
// 位置突变（传送、/r、死亡回退）超过阈值时直接落到当前 tick，避免拉出长线。
inline vec2 QmPracticeInterpolatedPosition(const CCharacterCore &Prev, const CCharacterCore &Cur, float Intra, float MaxInterpolationDistance = 200.0f)
{
	if(distance(Prev.m_Pos, Cur.m_Pos) > MaxInterpolationDistance)
		return Cur.m_Pos;
	return mix(Prev.m_Pos, Cur.m_Pos, std::clamp(Intra, 0.0f, 1.0f));
}


#endif
