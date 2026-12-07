#include <game/client/components/qmclient/chat_command_usage.h>

#include <gtest/gtest.h>
#include <test/test.h>

TEST(QmChatCommandUsageStorage, RestartRestoresCountsAndMalformedFileDoesNotPublishPartialRows)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_TRUE(pStorage);
	CQmChatCommandUsage First;
	First.Record("/spec Alice");
	ASSERT_TRUE(First.Save(*pStorage));
	First.Record("/Spec Bob");
	First.Record("/rank");
	ASSERT_TRUE(First.Save(*pStorage));
	CQmChatCommandUsage Restart;
	Restart.Load(*pStorage);
	EXPECT_EQ(Restart.Lookup("spec").m_UsageCount, 2u);
	Restart.Record("/spec");
	EXPECT_GT(Restart.Lookup("spec").m_LastUsedSeq, Restart.Lookup("rank").m_LastUsedSeq);

	const char *pPath = "qmclient/state/chat_command_usage.txt";
	auto File = pStorage->OpenFile(pPath, IOFLAG_WRITE, IStorage::TYPE_SAVE);
	ASSERT_NE(File, nullptr);
	constexpr char aBroken[] = "QmChatUsage1\nrank\t2\t1\nspec\tbad\t2\nend\n";
	ASSERT_EQ(io_write(File, aBroken, sizeof(aBroken) - 1), sizeof(aBroken) - 1);
	ASSERT_EQ(io_close(File), 0);
	CQmChatCommandUsage Recovery;
	Recovery.Load(*pStorage);
	EXPECT_EQ(Recovery.Lookup("rank").m_UsageCount, 0u);
	EXPECT_TRUE(Recovery.Record("/help"));
	EXPECT_TRUE(Recovery.Save(*pStorage));
}
