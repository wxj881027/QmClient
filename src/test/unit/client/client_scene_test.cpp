#include <game/client/client_scene.h>

#include <gtest/gtest.h>

namespace
{
	class CCharacterPublication : public testing::Test
	{
	protected:
		using ESource = CClientScene::ESource;
		struct SSnapshot
		{
			CNetObj_Character m_Prev{};
			CNetObj_Character m_Cur{};
		};
		struct SCore
		{
			int m_X;
			int m_Angle;
			void Write(CNetObj_CharacterCore *pOut) const
			{
				pOut->m_X = m_X;
				pOut->m_Angle = m_Angle;
			}
		};
		struct SPlayer
		{
			SCore m_PrevPredicted{10, 100};
			SCore m_Predicted{20, 200};
		};

		CClientScene m_Scene;
		SSnapshot m_Snapshot;
		SPlayer m_Player;
		int m_Initializations = 0;

		CClientScene::SCharacter &Publish(int Id, ESource Source, bool Transient = false)
		{
			return m_Scene.PrepareCharacter(Id, Source, Transient, m_Snapshot, m_Player, [&](auto &Frame) {
				++m_Initializations;
				Frame.m_Prev = m_Snapshot.m_Prev;
				Frame.m_Cur = m_Snapshot.m_Cur;
			});
		}
	};
}

TEST_F(CCharacterPublication, StaticCoresKeepInterpolatingUntilPredictionChangesWithinTheSameTick)
{
	m_Snapshot.m_Cur.m_X = 4;
	m_Snapshot.m_Cur.m_Angle = 42;
	for(int Step = 1; Step <= 40; ++Step)
	{
		m_Scene.BeginFrame();
		const auto &Frame = Publish(0, ESource::PREDICTED_REMOTE);
		EXPECT_EQ(Frame.m_Cur.m_Angle, 42);
		EXPECT_EQ(Frame.m_Cur.m_X, 20);
		m_Scene.PublishPosition(0, vec2(10 + Step * 0.25f, 0), false);
		Publish(1, ESource::SNAPSHOT);
		EXPECT_EQ(m_Scene.Positions()[0], vec2(10 + Step * 0.25f, 0));
	}
	EXPECT_EQ(m_Initializations, 2);
	m_Player.m_Predicted.m_X = 18;
	m_Scene.InvalidatePredictions();
	EXPECT_EQ(Publish(0, ESource::PREDICTED_REMOTE).m_Cur.m_X, 18);
	EXPECT_EQ(Publish(1, ESource::SNAPSHOT).m_Cur.m_X, 4);
	EXPECT_EQ(m_Initializations, 3);
	m_Scene.Invalidate();
	m_Snapshot.m_Cur.m_X = 9;
	EXPECT_EQ(Publish(1, ESource::SNAPSHOT).m_Cur.m_X, 9);
}

TEST_F(CCharacterPublication, ChangingOwnersRestoresAimAndWeaponWithoutWaitingForSnapshot)
{
	m_Snapshot.m_Cur.m_Angle = 3;
	m_Snapshot.m_Prev.m_Angle = 2;
	m_Snapshot.m_Cur.m_Weapon = 1;
	m_Snapshot.m_Cur.m_AttackTick = 51;
	auto &Local = Publish(7, ESource::PREDICTED_LOCAL);
	EXPECT_EQ(Local.m_Cur.m_Angle, 200);
	Local.m_Cur.m_AttackTick = 52;
	Local.m_Cur.m_Weapon = 2;
	Local.m_PredictedDead = true;
	const auto &Restored = Publish(7, ESource::PREDICTED_LOCAL);
	EXPECT_EQ(Restored.m_Cur.m_AttackTick, 51);
	EXPECT_EQ(Restored.m_Cur.m_Weapon, 1);
	EXPECT_FALSE(Restored.m_PredictedDead);
	const auto &Remote = Publish(7, ESource::PREDICTED_REMOTE);
	EXPECT_EQ(Remote.m_Prev.m_Angle, 2);
	EXPECT_EQ(Remote.m_Cur.m_Angle, 3);
	EXPECT_EQ(Publish(7, ESource::PREDICTED_LOCAL).m_Prev.m_Angle, 100);
	EXPECT_EQ(Publish(7, ESource::SNAPSHOT).m_Cur.m_X, 0);
}

TEST_F(CCharacterPublication, TransientWorldAndSlotReuseCannotLeakIntoStableFrames)
{
	m_Snapshot.m_Cur.m_X = 7;
	Publish(1, ESource::SNAPSHOT);
	Publish(1, ESource::SNAPSHOT, true).m_Cur.m_X = 12;
	EXPECT_EQ(Publish(1, ESource::SNAPSHOT, true).m_Cur.m_X, 7);
	EXPECT_EQ(Publish(1, ESource::SNAPSHOT).m_Cur.m_X, 7);
	EXPECT_EQ(m_Initializations, 4);
	Publish(1, ESource::PREDICTED_LOCAL);
	m_Scene.PublishPosition(1, vec2(42, 9), true);
	m_Scene.DiscardPredictionView();
	EXPECT_FALSE(m_Scene.Character(1).m_IsPredictedLocal);
	EXPECT_EQ(m_Scene.Position(1), vec2(42, 9));
	m_Scene.ResetCharacter(1);
	EXPECT_EQ(m_Scene.Position(1), vec2(0, 0));
	EXPECT_EQ(m_Scene.Character(1).m_Cur.m_Tick, -1);
	EXPECT_EQ(m_Scene.Character(1).m_Prev.m_Tick, -1);
	m_Snapshot.m_Cur.m_X = -30;
	EXPECT_EQ(Publish(1, ESource::SNAPSHOT).m_Cur.m_X, -30);
}
