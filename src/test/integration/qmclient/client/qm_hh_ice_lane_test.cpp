#include <qm/hh_bot/trainer.h>

#include <game/collision.h>
#include <game/layers.h>

#include <gtest/gtest.h>
#include <test/support/prediction_collision_map.h>

namespace
{
using namespace hh_bot;

TEST(QmHhIceLane, PullsPartnerClearOfFlatIceBeforeReturningHammer)
{
	CPredictionCollisionMap Map;
	for(int X = 0; X < 16; ++X)
	{
		Map.SetGameTile(X, 13, TILE_FREEZE);
		Map.SetGameTile(X, 14, TILE_SOLID);
	}
	CLayers Layers;
	Layers.Init(&Map, false);
	CCollision Collision;
	Collision.Init(&Layers);
	CWorldCore World;
	CTeamsCore Teams;
	CCharacterCore aCores[2]{};
	SFrame Frame;
	Frame.m_Tick = 100;
	Frame.m_LocalId = 0;
	for(int Id = 0; Id < 2; ++Id)
	{
		auto &Core = aCores[Id];
		Core.Init(&World, &Collision, &Teams);
		Core.Reset();
		Core.m_Id = Id;
		Core.m_Pos = vec2(Id == 0 ? 168 : 128, 350);
		World.m_apCharacters[Id] = &Core;
		Teams.Team(Id, TEAM_FLOCK);
		auto &Tee = Frame.m_aTees[Id];
		Tee.m_Playing = Tee.m_HasCharacter = Tee.m_HasExtended = true;
		Tee.m_Char.m_Weapon = WEAPON_HAMMER;
		Tee.m_Ext.m_Jumps = 2;
		Core.Write(&Tee.m_Char);
	}
	auto &Bot = aCores[0];
	auto &Player = aCores[1];
	Frame.m_aTees[0].m_Ext.m_FreezeEnd = 200;
	CTrainer Trainer;
	ASSERT_EQ(Trainer.OnChat(Frame, 1, "!hh"), CTrainer::EReply::CLAIMED);

	// 从萌新把机器人锤醒的瞬间开始，之后只给机器人输入。
	SFrame Prev = Frame;
	Bot.m_Vel = vec2(5, -9);
	Bot.Write(&Frame.m_aTees[0].m_Char);
	Frame.m_Tick = 102;
	Frame.m_aTees[0].m_Ext.m_FreezeEnd = 0;
	Frame.m_aTees[1].m_Char.m_AttackTick = 101;
	Frame.m_aHammerHits[0] = vec2(154, 350);
	Frame.m_NumHammerHits = 1;
	bool Hooked = false;
	for(int Step = 0; Step < SERVER_TICK_SPEED; ++Step)
	{
		Bot.m_Input = Trainer.Step(Prev, Frame);
		if(Bot.m_Input.m_Fire & 1)
		{
			ASSERT_TRUE(Hooked);
			ASSERT_GT(Frame.m_aTees[1].m_Ext.m_FreezeEnd, 0);
			EXPECT_LT(Player.m_Pos.y, 13 * 32);
			EXPECT_EQ(Bot.m_Input.m_Hook, 0);
			const vec2 Aim = normalize(vec2(Bot.m_Input.m_TargetX, Bot.m_Input.m_TargetY));
			EXPECT_LT(distance(Bot.m_Pos + Aim * 21.0f, Player.m_Pos), 42.0f);
			return;
		}

		Prev = Frame;
		Frame.m_NumHammerHits = 0;
		// 普通带宽下每两 tick 观察一次。挂钩、加速度和碰撞都由角色核心处理。
		for(int Tick = 0; Tick < 2; ++Tick)
		{
			for(auto &Core : aCores)
				Core.Tick(true);
			Hooked |= Bot.HookedPlayer() == 1;
			for(auto &Core : aCores)
			{
				Core.Move();
				Core.Quantize();
				STee &Tee = Frame.m_aTees[Core.m_Id];
				Core.Write(&Tee.m_Char);
				const bool InIce = Collision.GetTileIndex(Collision.GetPureMapIndex(Core.m_Pos)) == TILE_FREEZE;
				Tee.m_Ext.m_Flags = InIce ? CHARACTERFLAG_IN_FREEZE : 0;
				if(InIce)
					Tee.m_Ext.m_FreezeEnd = Frame.m_Tick + 3 * SERVER_TICK_SPEED;
			}
			++Frame.m_Tick;
		}
	}
	FAIL() << "No return hammer before both tees landed";
}
}
