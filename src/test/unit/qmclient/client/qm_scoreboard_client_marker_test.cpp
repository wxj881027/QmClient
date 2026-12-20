#include <game/client/components/qmclient/scoreboard_client_marker.h>

#include <gtest/gtest.h>

namespace
{
	using namespace scoreboard_client_marker;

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
