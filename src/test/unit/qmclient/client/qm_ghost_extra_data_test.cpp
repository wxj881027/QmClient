#include <game/client/components/qmclient/ghost_extra_data.h>

#include <gtest/gtest.h>

TEST(QmGhostExtraData, LegacyDirectionsRemainReadable)
{
	EXPECT_EQ(QmDecodeGhostDirection(-1), -1);
	EXPECT_EQ(QmDecodeGhostDirection(0), 0);
	EXPECT_EQ(QmDecodeGhostDirection(1), 1);
	EXPECT_EQ(QmDecodeGhostStrongWeak(-1), -1);
	EXPECT_EQ(QmDecodeGhostStrongWeak(0), -1);
	EXPECT_EQ(QmDecodeGhostStrongWeak(1), -1);
}

TEST(QmGhostExtraData, DirectionAndStrongWeakRoundTrip)
{
	for(const int Direction : {-1, 0, 1})
	{
		for(const int StrongWeakId : {0, 7, 63})
		{
			for(const bool Jumped : {false, true})
			{
				for(const bool AirJumped : {false, true})
				{
					const int Packed = QmEncodeGhostDirection(Direction, StrongWeakId, Jumped, AirJumped);
					EXPECT_EQ(QmDecodeGhostDirection(Packed), Direction);
					EXPECT_EQ(QmDecodeGhostStrongWeak(Packed), StrongWeakId);
					EXPECT_EQ(QmDecodeGhostJumped(Packed), Jumped);
					EXPECT_EQ(QmDecodeGhostAirJumped(Packed), AirJumped);
				}
			}
		}
	}
}

TEST(QmGhostExtraData, LegacyRawDirectionHasNoJump)
{
	EXPECT_FALSE(QmDecodeGhostJumped(-1));
	EXPECT_FALSE(QmDecodeGhostJumped(0));
	EXPECT_FALSE(QmDecodeGhostJumped(1));
	EXPECT_FALSE(QmDecodeGhostAirJumped(-1));
	EXPECT_FALSE(QmDecodeGhostAirJumped(0));
	EXPECT_FALSE(QmDecodeGhostAirJumped(1));
}

TEST(QmGhostExtraData, DirectionPackMasksOutOfRangeValues)
{
	const int Packed = QmEncodeGhostDirection(9, 999);
	EXPECT_EQ(QmDecodeGhostDirection(Packed), 1);
	EXPECT_EQ(QmDecodeGhostStrongWeak(Packed), 254);
}
