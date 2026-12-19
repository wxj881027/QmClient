#include <game/client/components/qmclient/input_overlay_bongo_keys.h>

#include <gtest/gtest.h>
#include <test/support/prediction_allocation_failure.h>

TEST(QmBongoTeeAllocation, ActiveKeysAndUnchangedBindingsReuseThePreparedLayout)
{
	CBindStorage Binds;
	ASSERT_TRUE(Binds.Bind(KEY_J, "+left"));
	ASSERT_TRUE(Binds.Bind(KEY_L, "+right"));
	ASSERT_TRUE(Binds.Bind(KEY_I, "+jump"));
	QmInputOverlay::Bongo::CKeyboard Keyboard;
	ASSERT_TRUE(Keyboard.Update(Binds, true));
	bool Changed = false;
	size_t Hits = 0;
	size_t Attempts = 0;
	{
		CPredictionAllocationFailure Failure;
		for(int i = 0; i < 1000; ++i)
		{
			Changed |= Keyboard.Update(Binds, true);
			if(Keyboard.HasKey(i % 2 ? KEY_J : KEY_A))
				++Hits;
		}
		Attempts = Failure.Attempts();
	}
	EXPECT_FALSE(Changed);
	EXPECT_EQ(Hits, 500u);
	EXPECT_EQ(Attempts, 0u);
	ASSERT_TRUE(Binds.Bind(KEY_J, ""));
	EXPECT_TRUE(Keyboard.Update(Binds, true));
	EXPECT_FALSE(Keyboard.HasKey(KEY_J));
}
