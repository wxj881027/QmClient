#include <base/system.h>

#include <generated/protocol.h>

#include <game/client/components/qmclient/bestclient_detection.h>
#include <game/client/components/qmclient/scoreboard_client_marker.h>

#include <gtest/gtest.h>

#include <string>

namespace
{
	using namespace scoreboard_client_marker;
	using namespace std::chrono_literals;

	TEST(QmScoreboardClientMarker, StartAndChangeKeepVisibleColorsAndDisabledCustomization)
	{
		CNetMsg_Cl_StartInfo Start{"Main", "Clan", 156, "default", 0, 0, 0};
		ApplyColors06(Start, 0x00123456, 0x00abcdef, true);
		EXPECT_EQ(Start.m_ColorBody, 0x06123456);
		EXPECT_EQ(Start.m_ColorFeet, 0x00abcdef);
		EXPECT_EQ(Start.m_UseCustomColor, 0);
		EXPECT_EQ(Start.m_Country, 156);
		EXPECT_STREQ(Start.m_pSkin, "default");

		CNetMsg_Cl_ChangeInfo Change{"Finish", "Dummy", -1, "bluekitty", 1, 0, 0};
		ApplyColors06(Change, 0x03123456, 0xffabcdef, true);
		EXPECT_EQ(Change.m_ColorBody, Start.m_ColorBody);
		EXPECT_EQ(Change.m_ColorFeet, Start.m_ColorFeet);
		EXPECT_STREQ(Change.m_pName, "Finish");
		EXPECT_STREQ(Change.m_pClan, "Dummy");
		EXPECT_EQ(Change.m_UseCustomColor, 1);
		ApplyColors06(Change, Change.m_ColorBody, 0x01abcdef, false);
		EXPECT_EQ(Change.m_ColorBody, 0x00123456);
		EXPECT_EQ(Change.m_ColorFeet, 0x00abcdef);
	}

	TEST(QmScoreboardClientMarker, EchoComparisonIgnoresAnyHighByteOnly)
	{
		for(uint32_t Byte = 0; Byte < 256; ++Byte)
		{
			const uint32_t Color = EncodeColor(0xfe123456u, static_cast<uint8_t>(Byte));
			EXPECT_EQ(ColorId(Color), Byte);
			EXPECT_EQ(VisibleColor(Color), 0x123456u);
			EXPECT_NE(VisibleColor(Color ^ 1), 0x123456u);
		}
	}

	TEST(QmScoreboardClientMarker, RapidChangesCoalesceIndependentlyOfDummyAndPendingRename)
	{
		CAnnouncement Main, Dummy;
		Main.Sent(false, true, 0s);
		Dummy.Sent(false, true, 2s);
		EXPECT_FALSE(Main.TakeUpdate(true, false, false, 1s));
		EXPECT_FALSE(Main.TakeUpdate(false, false, true, 2s));
		EXPECT_FALSE(Main.TakeUpdate(false, false, true, 6s));
		EXPECT_FALSE(Main.TakeUpdate(true, false, false, 7s));
		EXPECT_FALSE(Dummy.TakeUpdate(true, false, false, 7s));
		EXPECT_TRUE(Main.TakeUpdate(true, false, false, 8s));
		EXPECT_FALSE(Dummy.TakeUpdate(true, true, false, 8s));
		Dummy.Sent(true, false, 9s);
		EXPECT_FALSE(Dummy.TakeUpdate(true, false, true, 15s));
		EXPECT_FALSE(Main.TakeUpdate(true, false, true, 15s));
		EXPECT_FALSE(Main.TakeUpdate(false, false, false, 16s));
		EXPECT_TRUE(Main.TakeUpdate(false, false, false, 17s));
	}

	TEST(QmScoreboardClientMarker, FilteringServerGetsAtMostOneRetryAfterCooldown)
	{
		CAnnouncement State;
		State.Sent(false, true, 0s);
		EXPECT_FALSE(State.TakeUpdate(true, false, false, 1s));
		EXPECT_FALSE(State.TakeUpdate(true, false, false, 4s));
		EXPECT_FALSE(State.TakeUpdate(true, true, false, 9s));
		EXPECT_TRUE(State.TakeUpdate(true, false, false, 10s));
		EXPECT_FALSE(State.TakeUpdate(true, false, false, 11s));
		EXPECT_TRUE(State.TakeUpdate(true, false, false, 16s));
		EXPECT_FALSE(State.TakeUpdate(true, false, false, 22s));
		EXPECT_FALSE(State.TakeUpdate(true, false, false, 120s));
	}

	TEST(QmScoreboardClientMarker, AuthoritativeBrandsWinAndConflictingPublicSignalsStayBlank)
	{
		EXPECT_STREQ("BC", Label(Resolve(EClientBrand::NONE, EMarker::NONE, true)));
		EXPECT_EQ(Resolve(EClientBrand::ARG, EMarker::NONE, true), EMarker::ARG);
		EXPECT_EQ(Resolve(EClientBrand::QM, EMarker::KAIZO, true), EMarker::QM);
		EXPECT_EQ(Resolve(EClientBrand::NONE, EMarker::KAIZO, true), EMarker::NONE);
		EXPECT_EQ(Resolve(EClientBrand::NONE, EMarker::NONE, true, HasPublicSignal06(0x05000000, 0, -1)), EMarker::NONE);
		bool Signal = false;
		const char aaParts[][16] = {"gamer!", "fclient!eyes"};
		EXPECT_EQ(Detect07(aaParts, &Signal), EMarker::NONE);
		EXPECT_TRUE(Signal);
		EXPECT_EQ(Resolve(EClientBrand::NONE, EMarker::NONE, true, Signal), EMarker::NONE);
	}

	TEST(QmScoreboardClientMarker, ColorPairIgnoresTheVisibleColorChannels)
	{
		EXPECT_STREQ("KZ", Label(Detect06(0x01123456, 0x00abcdef, -1)));
		EXPECT_STREQ("CUX", Label(Detect06(0x03ffffff, 0, 156)));
		EXPECT_STREQ("RC", Label(Detect06(0x04000000, 0x00ffffff, 0)));
	}

	TEST(QmScoreboardClientMarker, OrdinaryColorsAndIncompletePairsStayBlank)
	{
		EXPECT_STREQ("", Label(Detect06(0x00ffffff, 0x00ffffff, 156)));
		EXPECT_EQ(EMarker::NONE, Detect06(0x01000000, 0x01000000, -1));
		EXPECT_EQ(EMarker::NONE, Detect06(0x03000000, -1, -1));
		EXPECT_EQ(EMarker::NONE, Detect06(-1, 0, -1));
		EXPECT_EQ(EMarker::NONE, Detect06(0x7f000000, 0, -1));
	}

	TEST(QmScoreboardClientMarker, UnlistedClientsDoNotReceiveLabels)
	{
		EXPECT_EQ(EMarker::NONE, Detect06(0x02000000, 0, -1));
		EXPECT_EQ(EMarker::NONE, Detect06(0x05000000, 0, -1));
		EXPECT_EQ(EMarker::NONE, Detect06(0, 0, 0x01000001));
		const char aaExcluded[][16] = {"fclient!body", "zilly!eyes"};
		EXPECT_EQ(EMarker::NONE, Detect07(aaExcluded));
	}

	TEST(QmScoreboardClientMarker, ExcludedDeclarationsCannotBeOverriddenByASecondMarker)
	{
		EXPECT_EQ(EMarker::NONE, Detect06(0x01000000, 0, 0x01000001));
		const char aaFirst[][16] = {"zilly!body", "gamer!eyes"};
		const char aaLast[][16] = {"kaizo!body", "fclient!eyes"};
		EXPECT_EQ(EMarker::NONE, Detect07(aaFirst));
		EXPECT_EQ(EMarker::NONE, Detect07(aaLast));
	}

	TEST(QmScoreboardClientMarker, LegacyCountryRequiresExactValueAndConsistentColors)
	{
		EXPECT_EQ(EMarker::KAIZO, Detect06(0, 0, 0x01000000));
		EXPECT_EQ(EMarker::CHILLERBOT_UX, Detect06(0, 0, 0x02000000));
		EXPECT_EQ(EMarker::CHILLERBOT_UX, Detect06(0x03112233, 0, 0x02000000));
		EXPECT_EQ(EMarker::NONE, Detect06(0x04000000, 0, 0x01000000));
		EXPECT_EQ(EMarker::NONE, Detect06(0x02000000, 0, 0x01000000));
		EXPECT_EQ(EMarker::NONE, Detect06(0, 0, 0x01000005));
		EXPECT_EQ(EMarker::NONE, Detect06(0, 0, -2));
	}

	TEST(QmScoreboardClientMarker, SixupMatchesFirstOrLastPartAndRepeatedPrefixes)
	{
		const char aaKaizo[][16] = {"kaizo!body", "", "kaizo!hands", "", "", ""};
		const char aaGamer[][16] = {"standard", "", "", "", "", "gamer!eyes"};
		EXPECT_STREQ("KZ", Label(Detect07(aaKaizo)));
		EXPECT_STREQ("TWG", Label(Detect07(aaGamer)));
	}

	TEST(QmScoreboardClientMarker, SixupRequiresAnUnambiguousPrefix)
	{
		const char aaOrdinary[][16] = {"mykaizo!", "Kaizo!body", "gamer", "gamer2026", "kaizo", ""};
		const char aaConflict[][16] = {"gamer!", "", "kaizo!"};
		const char aaShort[][5] = {{'k', 'a', 'i', 'z', 'o'}};
		EXPECT_EQ(EMarker::NONE, Detect07(aaOrdinary));
		EXPECT_EQ(EMarker::NONE, Detect07(aaConflict));
		EXPECT_EQ(EMarker::NONE, Detect07(aaShort));
	}

	TEST(QmScoreboardClientMarker, ExistingBrandTakesPriorityAndUnknownRemainsBlank)
	{
		EXPECT_STREQ("Qm", Label(Resolve(EClientBrand::QM, EMarker::RUSHIE)));
		EXPECT_STREQ("Arg", Label(Resolve(EClientBrand::ARG, EMarker::KAIZO)));
		EXPECT_STREQ("CUX", Label(Resolve(EClientBrand::NONE, EMarker::CHILLERBOT_UX)));
		EXPECT_STREQ("", Label(Resolve(EClientBrand::NONE, EMarker::NONE)));
	}
}

namespace
{
	class QmBestClientList : public ::testing::Test
	{
	protected:
		bestclient::TPlayers m_Players{};
		NETADDR m_Server{};

		void SetUp() override
		{
			ASSERT_EQ(net_addr_from_str(&m_Server, "192.0.2.1:8303"), 0);
			str_copy(m_Players[1], "Tee");
			str_copy(m_Players[5], "玩家");
		}

		auto Parse(std::string_view Body) const
		{
			return bestclient::Parse(Body, m_Server, m_Players);
		}
	};

	TEST_F(QmBestClientList, SupportsAddressMapsAndArrayRecords)
	{
		for(const char *pJson : {
			    R"({"192.0.2.1:8303":["Tee",{"player_name":"玩家"}]})",
			    R"({"192.0.2.1:8303":{"players":[{"name":"Tee"},"玩家"]}})",
			    R"([{"server_address":"192.0.2.1:8303","name":"Tee"},{"address":"192.0.2.1:8303","player_name":"玩家"}])",
			    R"([{"server":"192.0.2.1:8303","players":{"1":"Tee","2":{"name":"玩家"}}}])",
			    R"({" tw-0.6+udp://192.0.2.1:8303 ":{"Tee":true,"玩家":true}})"})
		{
			const auto Result = Parse(pJson);
			ASSERT_TRUE(Result) << pJson;
			EXPECT_EQ(Result->count(), 2u);
			EXPECT_TRUE(Result->test(1));
			EXPECT_TRUE(Result->test(5));
		}
	}

	TEST_F(QmBestClientList, MatchesIpv6AndDdnetUrlsByNumericEndpoint)
	{
		ASSERT_EQ(net_addr_from_str(&m_Server, "[2001:db8::1]:8303"), 0);
		m_Server.type |= NETTYPE_TW7;
		const auto Result = Parse(R"({"tw-0.7+udp://[2001:0db8:0:0:0:0:0:1]:8303":["Tee"],"[2001:db8::2]:8303":["玩家"]})");
		ASSERT_TRUE(Result);
		EXPECT_TRUE(Result->test(1));
		EXPECT_FALSE(Result->test(5));
	}

	TEST_F(QmBestClientList, RequiresExactServerPortNameAndUniqueActivePlayer)
	{
		const auto Result = Parse(R"({"192.0.2.1:8304":["Tee"],"192.0.2.2:8303":["玩家"],"192.0.2.1:8303":["tee","Tee ","玩家2"]})");
		ASSERT_TRUE(Result);
		EXPECT_TRUE(Result->none());
		str_copy(m_Players[8], "Tee");
		const auto Duplicate = Parse(R"({"192.0.2.1:8303":["Tee","玩家","玩家"]})");
		ASSERT_TRUE(Duplicate);
		EXPECT_TRUE(Duplicate->none());
	}

	TEST_F(QmBestClientList, SameNameElsewhereDoesNotInvalidateLocalMatch)
	{
		const auto Result = Parse(R"({"192.0.2.1:8303":["Tee",{"name":"玩家","fake":true}],"192.0.2.2:8303":["Tee"]})");
		ASSERT_TRUE(Result);
		EXPECT_TRUE(Result->test(1));
		EXPECT_FALSE(Result->test(5));
	}

	TEST_F(QmBestClientList, ConflictingNamesAreNotGuessed)
	{
		const auto Result = Parse(R"([{"address":"192.0.2.1:8303","name":"Tee","player_name":"玩家"}])");
		ASSERT_TRUE(Result);
		EXPECT_TRUE(Result->none());
		EXPECT_FALSE(Parse(R"({"192.0.2.1:8303":[{"name":"Tee","name":"other"}]})"));
		EXPECT_FALSE(Parse(R"({"192.0.2.1:8303":[{"name":"Tee","server":"192.0.2.2:8303"}]})"));
		const auto Metadata = Parse(R"({"192.0.2.1:8303":[{"version":"Tee","developer":true}]})");
		ASSERT_TRUE(Metadata);
		EXPECT_TRUE(Metadata->none());
	}

	TEST_F(QmBestClientList, ValidEmptyListsDifferFromMissingOrInvalidData)
	{
		for(const auto *pJson : {"{}", "[]", R"({"192.0.2.1:8303":[]})"})
		{
			const auto Empty = Parse(pJson);
			ASSERT_TRUE(Empty);
			EXPECT_TRUE(Empty->none());
		}
		for(const auto *pJson : {"", "{", "not json", "null", R"([{"name":"Tee"}])", R"({"192.0.2.1":["Tee"]})",
			    R"({"192.0.2.1:8303":["Tee\u0000x"]})", R"([{"address":"192.0.2.1:8303","server":"192.0.2.2:8303","name":"Tee"}])",
			    R"({"192.0.2.1:8303,192.0.2.2:8303":["Tee"]})", R"({"192.0.2.1:65536":["Tee"]})"})
			EXPECT_FALSE(Parse(pJson)) << pJson;
	}

	TEST_F(QmBestClientList, EnforcesWholeResponseAndRecordLimits)
	{
		std::string Large = "[]";
		Large.resize(bestclient::MAX_BYTES + 1, ' ');
		EXPECT_FALSE(Parse(Large));
		std::string Records = R"({"192.0.2.1:8303":["Tee"],"192.0.2.2:8303":["a")";
		for(int i = 1; i < 4999; ++i)
			Records += R"(,"a")";
		ASSERT_TRUE(Parse(Records + "]}"));
		EXPECT_FALSE(Parse(Records + R"(,"a"]})"));
	}
}
