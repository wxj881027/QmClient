#include <game/client/skin_binding.h>

#include <gtest/gtest.h>

namespace
{
	TEST(SkinBinding, LocalSelectionFollowsSlotProtocolAndCommunity)
	{
		SSkinFrame Frame{3, 7, true, false, false, false, false, false};
		const auto Main = Frame.Resolve(3, true, true, false, TEAM_RED);
		EXPECT_TRUE(Main.m_LocalConfig);
		EXPECT_EQ(Main.m_LocalSlot, 0);
		EXPECT_EQ(Main.m_Protocol, EServerSkinProtocol::SIX);
		const auto Dummy = Frame.Resolve(7, true, false, true, TEAM_BLUE);
		EXPECT_TRUE(Dummy.m_LocalConfig);
		EXPECT_EQ(Dummy.m_LocalSlot, 1);
		EXPECT_FALSE(Dummy.m_BotDecoration);
		EXPECT_FALSE(Frame.Resolve(9, true, true, false, TEAM_RED).m_LocalConfig);
		EXPECT_EQ(Frame.Resolve(3, false, true, false, TEAM_RED).m_Protocol, EServerSkinProtocol::NONE);
		Frame.m_ServerControlled = true;
		const auto Server = Frame.Resolve(3, true, true, false, TEAM_RED);
		EXPECT_FALSE(Server.m_LocalConfig);
		EXPECT_EQ(Server.m_Protocol, EServerSkinProtocol::SIX);
		Frame.m_Demo = true;
		EXPECT_EQ(Frame.Resolve(3, true, true, false, TEAM_RED).m_LocalSlot, -1);
	}

	TEST(SkinBinding, SevenPartsRequireOnlineServerSelectionAndReceivedParts)
	{
		for(bool Online : {true, false})
			for(bool Controlled : {true, false})
				for(bool Parts : {true, false})
				{
					SSkinFrame Frame{3, 7, Online, false, true, Controlled, true, true};
					for(int Id : {3, 7, 11})
					{
						const auto Resolved = Frame.Resolve(Id, true, Parts, true, TEAM_RED);
						EXPECT_EQ(Resolved.m_Protocol, Online && Controlled && Parts ? EServerSkinProtocol::SEVEN : EServerSkinProtocol::NONE);
						EXPECT_FALSE(Resolved.m_LocalConfig);
					}
				}
	}

	TEST(SkinBinding, DescriptionUsesSeparateRemotePartsAndSelectedLocalConnection)
	{
		SSkinParts aParts[NUM_DUMMIES];
		str_copy(aParts[0].m_aaSkinPartNames[protocol7::SKINPART_BODY], "main");
		str_copy(aParts[1].m_aaSkinPartNames[protocol7::SKINPART_BODY], "dummy");
		const SSkinFrame Frame{3, 7, true, false, true, true, true, true};
		const auto Remote = Frame.Resolve(11, false, true, true, TEAM_RED).Describe("", aParts);
		EXPECT_EQ(Remote.m_Flags, CSkinDescriptor::FLAG_SEVEN);
		EXPECT_STREQ(Remote.m_aSixup[0].m_aaSkinPartNames[protocol7::SKINPART_BODY], "main");
		EXPECT_STREQ(Remote.m_aSixup[1].m_aaSkinPartNames[protocol7::SKINPART_BODY], "dummy");
		EXPECT_TRUE(Remote.m_aSixup[1].m_BotDecoration);
		EXPECT_TRUE(Remote.m_aSixup[0].m_XmasHat);
		const auto Local = Frame.Resolve(7, true, true, false, TEAM_RED).Describe("", aParts);
		for(const auto &Slot : Local.m_aSixup)
		{
			EXPECT_STREQ(Slot.m_aaSkinPartNames[protocol7::SKINPART_BODY], "dummy");
			EXPECT_FALSE(Slot.m_BotDecoration);
			EXPECT_TRUE(Slot.m_XmasHat);
		}
	}

	TEST(SkinBinding, InvalidSixNamesUseDefaultAndUnavailableSourcesStayEmpty)
	{
		SSkinParts aParts[NUM_DUMMIES];
		const SSkinFrame Frame{3, 7, true, false, false, false, false, false};
		const auto Remote = Frame.Resolve(11, true, false, false, TEAM_RED);
		EXPECT_STREQ(Remote.Describe("", aParts).m_aSkinName, "default");
		EXPECT_STREQ(Remote.Describe("blue", aParts).m_aSkinName, "blue");
		EXPECT_FALSE(Frame.Resolve(-1, true, true, true, TEAM_RED).Describe("blue", aParts).IsValid());
		EXPECT_FALSE(Frame.Resolve(MAX_CLIENTS, true, false, false, TEAM_RED).Describe("blue", aParts).IsValid());
	}

	TEST(SkinBinding, TeamPartsPrivacyAndResourceEventsInvalidateReuse)
	{
		const SSkinFrame Frame{3, 7, true, false, true, true, true, false};
		const auto Blue = Frame.Resolve(11, true, true, false, TEAM_BLUE);
		CSkinBindingState State;
		State.Bind(Blue);
		State.Applied(false, false);
		EXPECT_FALSE(State.Reusable(Blue, false));
		State.Applied(true, false);
		EXPECT_TRUE(State.Reusable(Blue, false));
		EXPECT_FALSE(State.Reusable(Blue, true));
		EXPECT_FALSE(State.Reusable(Frame.Resolve(11, true, true, false, TEAM_RED), false));
		EXPECT_FALSE(State.Reusable(Frame.Resolve(11, true, true, true, TEAM_BLUE), false));
		EXPECT_FALSE(State.Reusable(Frame.Resolve(7, true, true, false, TEAM_BLUE), false));
		auto Xmas = Frame;
		Xmas.m_Xmas = true;
		EXPECT_FALSE(State.Reusable(Xmas.Resolve(11, true, true, false, TEAM_BLUE), false));
		State.Applied(true, true);
		EXPECT_FALSE(State.Reusable(Blue, false));
		State.Applied(true, false);
		State.Invalidate();
		EXPECT_FALSE(State.Reusable(Blue, false));
	}

	TEST(SkinBinding, AppearanceKeyIgnoresUnusedPalettesButTracksReadyTextures)
	{
		CSkinTransitionKey Key;
		Key.m_SkinDescriptor.m_Flags = CSkinDescriptor::FLAG_SIX;
		auto Other = Key;
		Other.m_ColorBody = 0xABCD;
		EXPECT_EQ(Key, Other);
		Other.m_UseCustomColor = 1;
		EXPECT_NE(Key, Other);
		Key.m_SkinDescriptor.m_Flags = Other.m_SkinDescriptor.m_Flags = CSkinDescriptor::FLAG_SEVEN;
		EXPECT_EQ(Key, Other);
		Other.m_aaSixupSkinPartColors[1][protocol7::SKINPART_BODY] = 42;
		EXPECT_EQ(Key, Other);
		Other.m_aaSixupUseCustomColors[1][protocol7::SKINPART_BODY] = 1;
		EXPECT_NE(Key, Other);
		Other = Key;
		++Other.m_SkinGeneration;
		EXPECT_NE(Key, Other);
	}
}
