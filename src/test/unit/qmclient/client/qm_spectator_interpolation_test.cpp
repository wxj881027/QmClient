#include <game/client/components/qmclient/spectator_interpolation.h>

#include <gtest/gtest.h>

namespace
{
	class QmSpectatorInterpolation : public testing::Test
	{
	protected:
		struct CCharacterInfo
		{
			bool m_Active = false;
			CNetObj_Character m_Cur{};
		};

		CCharacterInfo m_aCharacters[MAX_CLIENTS]{};
		CQmSpectatorInterpolation m_Buffer;
		CNetObj_Character m_Prev{};
		CNetObj_Character m_Cur{};

		void Push(int Tick, int X, int Target = 0)
		{
			auto &Player = m_aCharacters[Target];
			Player.m_Active = true;
			Player.m_Cur.m_X = X;
			Player.m_Cur.m_HookX = X + 30;
			Player.m_Cur.m_HookedPlayer = -1;
			Player.m_Cur.m_HookState = 1;
			m_Buffer.Push(Tick, Target, vec2(X + 5, 0), m_aCharacters);
		}

		float Position(int ClientId = 0)
		{
			m_Buffer.ReadCharacter(ClientId, m_Prev, m_Cur);
			return m_Buffer.Position(m_Prev, m_Cur).x;
		}
	};
}

TEST_F(QmSpectatorInterpolation, CameraCharacterAndFlyingHookUseTheSameHistoricalPair)
{
	Push(100, 10);
	Push(102, 50);
	Push(104, 90);

	// 已发布 104，但额外延迟一个 tick 后仍在 100 和 102 之间。
	EXPECT_FLOAT_EQ(m_Buffer.Advance(102.5).x, 45.0f);
	EXPECT_FLOAT_EQ(Position(), 40.0f);
	EXPECT_FLOAT_EQ(m_Buffer.Intra(), 0.75f);
	EXPECT_EQ(m_Prev.m_HookX, 40);
	EXPECT_EQ(m_Cur.m_HookX, 80);
	EXPECT_EQ(m_Cur.m_HookState, 1);
	EXPECT_FLOAT_EQ(m_Buffer.Advance(103.5).x, 65.0f);
	EXPECT_FLOAT_EQ(Position(), 60.0f);
}

TEST_F(QmSpectatorInterpolation, LateSnapshotsIncreaseDelayAndStableDeliveryGraduallyRestoresIt)
{
	Push(100, 0);
	Push(102, 20);
	EXPECT_FLOAT_EQ(m_Buffer.Advance(104).x, 25.0f);
	Push(104, 40);
	m_Buffer.Advance(105);
	EXPECT_NEAR(Position(), 30.0f, 0.2f);

	for(int Tick = 106; Tick <= 206; Tick += 2)
	{
		Push(Tick, (Tick - 100) * 10);
		m_Buffer.Advance(Tick);
	}
	EXPECT_FLOAT_EQ(Position(), 1050.0f);
}

TEST_F(QmSpectatorInterpolation, DeliveryStallHoldsTheEndpointAndBurstDoesNotJumpStraightToLatest)
{
	Push(100, 0);
	Push(102, 20);
	EXPECT_FLOAT_EQ(m_Buffer.Advance(108).x, 25.0f);
	EXPECT_FLOAT_EQ(Position(), 20.0f);
	EXPECT_FLOAT_EQ(m_Buffer.Intra(), 1.0f);
	Push(104, 40);
	Push(106, 60);
	Push(108, 80);
	m_Buffer.Advance(108.25);
	EXPECT_GT(Position(), 20.0f);
	EXPECT_LT(Position(), 24.0f);
}

TEST_F(QmSpectatorInterpolation, GameClockCorrectionCannotReverseMovement)
{
	Push(100, 0);
	Push(102, 20);
	m_Buffer.Advance(102.5);
	EXPECT_FLOAT_EQ(Position(), 15.0f);
	m_Buffer.Advance(102.0);
	EXPECT_FLOAT_EQ(Position(), 15.0f);
	m_Buffer.Advance(103.0);
	EXPECT_FLOAT_EQ(Position(), 20.0f);
}

TEST_F(QmSpectatorInterpolation, TargetChangeStartsWithNewCameraAndResetsDelay)
{
	Push(100, 0);
	m_Buffer.Advance(105);
	Push(106, 50, 1);
	EXPECT_FLOAT_EQ(m_Buffer.Advance(106.5).x, 55.0f);
	Push(108, 70, 1);
	m_Buffer.Advance(108);
	EXPECT_FLOAT_EQ(Position(1), 60.0f);
}

TEST_F(QmSpectatorInterpolation, DeathFreeViewAndExitDiscardHistory)
{
	Push(100, 0);
	m_aCharacters[0].m_Active = false;
	m_Buffer.Push(102, 0, vec2(0, 0), m_aCharacters);
	EXPECT_FALSE(m_Buffer.Active());
	Push(104, 50);
	EXPECT_FLOAT_EQ(m_Buffer.Advance(104).x, 55.0f);
	m_Buffer.Push(106, SPEC_FREEVIEW, vec2(0, 0), m_aCharacters);
	EXPECT_FALSE(m_Buffer.Active());
	Push(108, 100);
	m_Buffer.Reset();
	EXPECT_FALSE(m_Buffer.Active());
	Push(110, 120);
	EXPECT_FLOAT_EQ(m_Buffer.Advance(110).x, 125.0f);
}

TEST_F(QmSpectatorInterpolation, TeleportSnapsCameraAndPlayerTogether)
{
	Push(100, 0);
	Push(102, 1000);
	EXPECT_FLOAT_EQ(m_Buffer.Advance(102).x, 1005.0f);
	EXPECT_FLOAT_EQ(Position(), 1000.0f);
	EXPECT_EQ(m_Prev.m_HookX, m_Cur.m_HookX);
}

TEST_F(QmSpectatorInterpolation, HighSpeedTravelConsistentWithVelocityRemainsContinuous)
{
	m_aCharacters[0].m_Cur.m_VelX = 100 * 256;
	Push(100, 0);
	Push(102, 200);
	m_Buffer.Advance(102);
	EXPECT_FLOAT_EQ(Position(), 100.0f);
}

TEST_F(QmSpectatorInterpolation, AnotherPlayerReappearingCannotReuseOldPositionOrResetCamera)
{
	m_aCharacters[1].m_Active = true;
	m_aCharacters[1].m_Cur.m_X = 70;
	Push(100, 0);
	m_aCharacters[1].m_Active = false;
	Push(102, 20);
	m_aCharacters[1].m_Active = true;
	m_aCharacters[1].m_Cur.m_X = 110;
	Push(104, 40);
	EXPECT_FLOAT_EQ(m_Buffer.Advance(104).x, 35.0f);
	EXPECT_FLOAT_EQ(Position(1), 110.0f);
}

TEST_F(QmSpectatorInterpolation, SingleTickSnapshotsRetainPrecisionAfterRingWrap)
{
	const int Start = 100000000;
	for(int i = 0; i < 10; ++i)
		Push(Start + i, i * 10);
	m_Buffer.Advance(Start + 9.25);
	EXPECT_FLOAT_EQ(Position(), 82.5f);
}

TEST_F(QmSpectatorInterpolation, TickRewindOrLongGapCannotBlendSeparateRuns)
{
	Push(100, 10);
	Push(40, 20);
	EXPECT_FLOAT_EQ(m_Buffer.Advance(40.0).x, 25.0f);
	Push(80, 50);
	EXPECT_FLOAT_EQ(m_Buffer.Advance(80.0).x, 55.0f);
}
