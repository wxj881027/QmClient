#include <base/str.h>

#include <gtest/gtest.h>

TEST(StrValidFilename, RejectsReservedNameBeforeSpaceAndPeriod)
{
	EXPECT_FALSE(str_valid_filename("con .txt"));
	EXPECT_FALSE(str_valid_filename("con .tar.gz"));
}

TEST(StrValidFilename, AllowsReservedNameFollowedByNonPeriodSuffix)
{
	EXPECT_TRUE(str_valid_filename("COM1 abc"));
	EXPECT_TRUE(str_valid_filename("COM1 abc.txt"));
	EXPECT_TRUE(str_valid_filename("Auxiliary"));
	EXPECT_TRUE(str_valid_filename("Null.txt"));
}
