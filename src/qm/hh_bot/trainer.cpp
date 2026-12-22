#include "trainer.h"

#include <game/client/components/qmclient/hammer_hit_detection.h>
#include <game/client/components/qmclient/input_state.h>

#include <algorithm>
#include <cmath>

namespace hh_bot
{
bool STee::Available() const
{
	return m_Playing && m_HasCharacter && m_HasExtended && m_Ext.m_FreezeEnd >= 0 &&
		!(m_Ext.m_Flags & (CHARACTERFLAG_SOLO | CHARACTERFLAG_MOVEMENTS_DISABLED | CHARACTERFLAG_HAMMER_HIT_DISABLED | CHARACTERFLAG_HOOK_HIT_DISABLED));
}

CTrainer::EReply CTrainer::OnChat(const SFrame &Frame, int Sender, std::string_view Text)
{
	if(Sender < 0 || Sender >= MAX_CLIENTS || Frame.m_LocalId < 0 || Frame.m_LocalId >= MAX_CLIENTS || Sender == Frame.m_LocalId)
		return EReply::NONE;
	if(Text == "!stop" && Sender == m_Partner)
	{
		m_Partner = -1;
		StopActions();
		return EReply::STOPPED;
	}
	const STee &Player = Frame.m_aTees[Sender];
	const STee &Bot = Frame.m_aTees[Frame.m_LocalId];
	if(Text != "!hh" || !Player.m_Playing || !Bot.m_Playing || Player.m_Team != Bot.m_Team || Sender == m_Partner)
		return EReply::NONE;
	if(m_Partner != -1)
		return EReply::BUSY;
	m_Partner = Sender;
	m_aPartnerName = Player.m_aName;
	return EReply::CLAIMED;
}

bool CTrainer::WokenByPartner(const SFrame &Prev, const SFrame &Frame) const
{
	const int LocalId = Frame.m_LocalId;
	const STee &OldBot = Prev.m_aTees[LocalId];
	const STee &OldPartner = Prev.m_aTees[m_Partner];
	if(!OldBot.Available() || !OldPartner.Available() || OldPartner.m_aName != m_aPartnerName ||
		!QmIsHammerWakeupTransition(OldBot.m_Ext.m_FreezeEnd, Frame.m_aTees[LocalId].m_Ext.m_FreezeEnd, Frame.m_Tick) ||
		Frame.m_NumHammerHits == 0 || Frame.m_aTees[m_Partner].m_Char.m_AttackTick == OldPartner.m_Char.m_AttackTick)
		return false;

	// 解冻可能来自计时结束、救援或第三个人。只接受能归到这对玩家的锤击事件。
	SQmHammerAttackSample aAttacks[MAX_CLIENTS];
	SQmHammerTargetSample aTargets[MAX_CLIENTS];
	int Count = 0;
	for(int Id = 0; Id < MAX_CLIENTS; ++Id)
	{
		const STee &Tee = Frame.m_aTees[Id];
		if(!Tee.m_HasCharacter)
			continue;
		const STee &Old = Prev.m_aTees[Id];
		SQmHammerAttackSample &Attack = aAttacks[Count];
		Attack.m_ClientId = Id;
		Attack.m_AttackTick = Tee.m_Char.m_AttackTick;
		Attack.m_Weapon = Tee.m_Char.m_Weapon;
		Attack.m_PrevWeapon = Old.m_HasCharacter ? Old.m_Char.m_Weapon : Tee.m_Char.m_Weapon;
		Attack.m_HammerHitEnabled = !(Tee.m_Ext.m_Flags & CHARACTERFLAG_HAMMER_HIT_DISABLED);
		Attack.m_PrevPos = Old.m_HasCharacter ? Old.Pos() : Tee.Pos();
		Attack.m_CurPos = Tee.Pos();
		Attack.m_Direction = direction(Tee.m_Char.m_Angle / 256.0f);
		Attack.m_DDTeam = Tee.m_Team;
		Attack.m_Solo = (Tee.m_Ext.m_Flags & CHARACTERFLAG_SOLO) != 0;
		Attack.m_Super = (Tee.m_Ext.m_Flags & CHARACTERFLAG_SUPER) != 0;
		aTargets[Count++] = {Id, Attack.m_PrevPos, Attack.m_CurPos, CCharacterCore::PhysicalSize(), Tee.m_Team, Attack.m_Solo, Attack.m_Super};
	}
	for(int i = 0; i < Frame.m_NumHammerHits; ++i)
	{
		const auto Match = QmMatchHammerHitEvent(Frame.m_aHammerHits[i], Frame.m_Tick, aAttacks, Count, aTargets, Count);
		if(Match.m_AttackerId == m_Partner && Match.m_TargetId == LocalId)
			return true;
	}
	return false;
}

CNetObj_PlayerInput CTrainer::Idle()
{
	CNetObj_PlayerInput Input{};
	Input.m_PlayerFlags = PLAYERFLAG_PLAYING;
	Input.m_TargetY = -1;
	Input.m_WantedWeapon = WEAPON_HAMMER + 1;
	m_Fire = QmInputCounterAfterEvent(m_Fire, 0);
	Input.m_Fire = m_Fire;
	return Input;
}

CNetObj_PlayerInput CTrainer::StopActions()
{
	m_Phase = EPhase::WAIT;
	return Idle();
}

CNetObj_PlayerInput CTrainer::Step(const SFrame &Prev, const SFrame &Frame)
{
	if(m_Partner < 0 || Frame.m_LocalId < 0 || Frame.m_LocalId >= MAX_CLIENTS)
		return StopActions();

	const STee &Bot = Frame.m_aTees[Frame.m_LocalId];
	const STee &Player = Frame.m_aTees[m_Partner];
	if(!Player.m_Playing || Player.m_aName != m_aPartnerName || Player.m_Team != Bot.m_Team || Frame.m_LocalId == m_Partner)
	{
		m_Partner = -1;
		return StopActions();
	}
	if(!Bot.Available() || !Player.Available() || Bot.m_Ext.m_FreezeEnd != 0 ||
		Prev.m_LocalId != Frame.m_LocalId || Frame.m_Tick <= Prev.m_Tick || Frame.m_Tick - Prev.m_Tick > SERVER_TICK_SPEED / 4)
		return StopActions();

	const vec2 Delta = Player.Pos() - Bot.Pos();
	const float Distance = length(Delta);
	if(Distance < 1.0f || Distance > CTuningParams::DEFAULT.m_HookLength)
		return StopActions();

	if(m_Phase == EPhase::WAIT)
	{
		if(!WokenByPartner(Prev, Frame))
			return Idle();
		m_StartTick = Frame.m_Tick;
		m_Forward = (std::abs(Bot.Vel().x) > 1.0f ? Bot.Vel().x : -Delta.x) < 0 ? -1 : 1;
		m_Phase = EPhase::RISE;
	}
	if(Frame.m_Tick - m_StartTick > 2 * SERVER_TICK_SPEED)
		return StopActions();

	CNetObj_PlayerInput Input = Idle();
	Input.m_TargetX = round_to_int(Delta.x);
	Input.m_TargetY = round_to_int(Delta.y);

	// 平地先留约三格横向距离，低锤时在上升末尾补一次空跳。
	// 出钩后固定接人位置，避免跟着被拉过来的玩家一起往前跑。
	constexpr float LEAD = 3.0f * 32.0f;
	constexpr float MIN_LIFT = 3.5f * 32.0f;
	if(m_Phase == EPhase::RISE)
	{
		m_BrakeX = Player.Pos().x + m_Forward * LEAD;
		const bool CanJump = !(Bot.m_Char.m_Jumped & 2) && Bot.m_Ext.m_Jumps >= 2;
		if(Delta.y < MIN_LIFT && Bot.Vel().y >= -1.0f && CanJump)
			Input.m_Jump = 1;
		else if(Player.m_Ext.m_FreezeEnd > 0 && Delta.y > CCharacterCore::PhysicalSize() && Bot.Vel().y >= 1.5f)
			m_Phase = EPhase::PULL;
	}
	const float ToBrake = m_BrakeX - Bot.Pos().x - Bot.Vel().x * 3.0f;
	if(std::abs(ToBrake) > 6.0f)
		Input.m_Direction = ToBrake > 0.0f ? 1 : -1;

	if(m_Phase != EPhase::PULL)
		return Input;
	if(Player.m_Ext.m_FreezeEnd == 0 || (Bot.m_Char.m_HookState == HOOK_GRABBED && Bot.m_Char.m_HookedPlayer != m_Partner))
		return StopActions();

	// 有人挡在钩线上或紧贴落锤点时放弃本轮，避免误拉、误锤旁人。
	const vec2 Aim = Delta / Distance;
	for(int Id = 0; Id < MAX_CLIENTS; ++Id)
	{
		const STee &Other = Frame.m_aTees[Id];
		if(Id == m_Partner || Id == Frame.m_LocalId || !Other.m_HasCharacter || Other.m_Team != Bot.m_Team)
			continue;
		const vec2 Offset = Other.Pos() - Bot.Pos();
		const float Along = std::clamp(dot(Offset, Aim), 0.0f, Distance);
		if(length(Offset - Aim * Along) < 1.5f * CCharacterCore::PhysicalSize())
			return StopActions();
	}

	// 队友快速从头顶经过时，等到完全越过自己才出锤可能已经够不到。
	// 此时允许提前一个身位出锤；仍在身后且没有向前速度时继续拉。
	const bool Crossing = Delta.y < 0 && Delta.x * m_Forward >= -CCharacterCore::PhysicalSize() &&
		(Player.Vel().x - Bot.Vel().x) * m_Forward > 4.0f;
	// 锤心在前方 0.75 个身位，判定还包括目标半径和 0.5 个身位的搜索半径。
	constexpr float REACH = CCharacterCore::PhysicalSize() * 2.25f;
	if(Bot.m_Char.m_HookState == HOOK_GRABBED && Bot.m_Char.m_Weapon == WEAPON_HAMMER &&
		!(Player.m_Ext.m_Flags & CHARACTERFLAG_IN_FREEZE) && Distance < REACH && (Delta.x * m_Forward >= 0.0f || Crossing))
	{
		m_Fire = QmInputCounterAfterEvent(m_Fire, 1);
		Input.m_Fire = m_Fire;
		Input.m_Direction = 0;
		m_Phase = EPhase::WAIT;
	}
	else if(Bot.m_Char.m_HookState == HOOK_IDLE || Bot.m_Char.m_HookState == HOOK_FLYING || Bot.m_Char.m_HookState == HOOK_GRABBED)
		Input.m_Hook = 1;
	return Input;
}
}
