#include <game/client/components/qmclient/media_drives.h>

#include <gtest/gtest.h>

TEST(QmMediaDrives, FormatsGigabytesWithOneDecimal)
{
	EXPECT_EQ(qmclient::media_drives::FormatByteSize((uint64_t)(245.7 * 1024.0 * 1024.0 * 1024.0)), "245.7 GB");
}

TEST(QmMediaDrives, SwitchesUnitsAtMegabyteAndGigabyteBoundaries)
{
	EXPECT_EQ(qmclient::media_drives::FormatByteSize(512ull * 1024ull), "512.0 KB");
	EXPECT_EQ(qmclient::media_drives::FormatByteSize(512ull * 1024ull * 1024ull), "512.0 MB");
	EXPECT_EQ(qmclient::media_drives::FormatByteSize(2ull * 1024ull * 1024ull * 1024ull), "2.0 GB");
}

TEST(QmMediaDrives, EnumeratedRootsAreAbsoluteWithTrailingSeparator)
{
	const auto vDrives = qmclient::media_drives::Enumerate();
	for(const auto &Drive : vDrives)
	{
		ASSERT_FALSE(Drive.m_Root.empty());
		EXPECT_EQ(Drive.m_Root.back(), '/');
		if(Drive.m_HasUsage)
			EXPECT_LE(Drive.m_FreeBytes, Drive.m_TotalBytes);
	}
#if defined(CONF_FAMILY_WINDOWS)
	EXPECT_FALSE(vDrives.empty());
#endif
}
