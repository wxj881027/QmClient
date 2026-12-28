#include <base/system.h>

#include <engine/storage.h>

#include <game/client/components/qmclient/ghost_team_metadata.h>

#include <gtest/gtest.h>
#include <test/test.h>

#include <memory>
#include <string>
#include <vector>

TEST(QmGhostTeamMetadata, RoundTripsPerTrackTeams)
{
	CTestInfo Info;
	std::unique_ptr<IStorage> pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);

	const std::vector<SGhostTeamEntry> vExpected = {
		{"00.gho", 3},
		{"01.gho", 7},
	};
	ASSERT_TRUE(QmWriteGhostTeamMetadata(pStorage.get(), "teams.qmtm", vExpected));

	std::vector<SGhostTeamEntry> vActual;
	ASSERT_TRUE(QmReadGhostTeamMetadata(pStorage.get(), "teams.qmtm", vActual));
	ASSERT_EQ(vActual.size(), 2u);
	EXPECT_EQ(QmGhostTeamForFile(vActual, "00.gho"), 3);
	EXPECT_EQ(QmGhostTeamForFile(vActual, "01.gho"), 7);
	EXPECT_EQ(QmGhostTeamForFile(vActual, "missing.gho"), -1);
}

TEST(QmGhostTeamMetadata, RejectsCorruptOrUnversionedFiles)
{
	CTestInfo Info;
	std::unique_ptr<IStorage> pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);

	IOHANDLE File = pStorage->OpenFile("broken.qmtm", IOFLAG_WRITE, IStorage::TYPE_SAVE);
	ASSERT_NE(File, nullptr);
	const char aBroken[] = "00.gho\t4\n";
	ASSERT_EQ(io_write(File, aBroken, sizeof(aBroken) - 1), sizeof(aBroken) - 1);
	ASSERT_EQ(io_close(File), 0);

	std::vector<SGhostTeamEntry> vEntries;
	EXPECT_FALSE(QmReadGhostTeamMetadata(pStorage.get(), "broken.qmtm", vEntries));
	EXPECT_TRUE(vEntries.empty());
}

TEST(QmGhostTeamMetadata, RejectsMissingEmptyOversizedAndInvalidUtf8Files)
{
	CTestInfo Info;
	std::unique_ptr<IStorage> pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);

	std::vector<SGhostTeamEntry> vEntries = {{"stale.gho", 4}};
	EXPECT_FALSE(QmReadGhostTeamMetadata(pStorage.get(), "missing.qmtm", vEntries));
	EXPECT_TRUE(vEntries.empty());

	auto WriteBytes = [&](const char *pName, const std::string &Data) {
		IOHANDLE File = pStorage->OpenFile(pName, IOFLAG_WRITE, IStorage::TYPE_SAVE);
		ASSERT_NE(File, nullptr);
		ASSERT_EQ(io_write(File, Data.data(), (unsigned)Data.size()), (unsigned)Data.size());
		ASSERT_EQ(io_close(File), 0);
	};

	WriteBytes("empty.qmtm", "");
	vEntries = {{"stale.gho", 4}};
	EXPECT_FALSE(QmReadGhostTeamMetadata(pStorage.get(), "empty.qmtm", vEntries));
	EXPECT_TRUE(vEntries.empty());

	std::string InvalidUtf8 = "QMGTEAM 1\n";
	InvalidUtf8.push_back((char)0xff);
	InvalidUtf8.push_back('\n');
	WriteBytes("invalid_utf8.qmtm", InvalidUtf8);
	vEntries = {{"stale.gho", 4}};
	EXPECT_FALSE(QmReadGhostTeamMetadata(pStorage.get(), "invalid_utf8.qmtm", vEntries));
	EXPECT_TRUE(vEntries.empty());

	WriteBytes("oversized.qmtm", std::string(1024 * 1024 + 1, 'x'));
	vEntries = {{"stale.gho", 4}};
	EXPECT_FALSE(QmReadGhostTeamMetadata(pStorage.get(), "oversized.qmtm", vEntries));
	EXPECT_TRUE(vEntries.empty());

	// 只有版本头是合法 sidecar，读取成功但没有任何队伍条目。
	WriteBytes("header_only.qmtm", "QMGTEAM 1\n");
	vEntries = {{"stale.gho", 4}};
	EXPECT_TRUE(QmReadGhostTeamMetadata(pStorage.get(), "header_only.qmtm", vEntries));
	EXPECT_TRUE(vEntries.empty());
}

TEST(QmGhostTeamMetadata, UnknownTeamsAreNotPublished)
{
	CTestInfo Info;
	std::unique_ptr<IStorage> pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);

	const std::vector<SGhostTeamEntry> vExpected = {
		{"00.gho", -1},
		{"01.gho", 5},
	};
	ASSERT_TRUE(QmWriteGhostTeamMetadata(pStorage.get(), "teams.qmtm", vExpected));

	std::vector<SGhostTeamEntry> vActual;
	ASSERT_TRUE(QmReadGhostTeamMetadata(pStorage.get(), "teams.qmtm", vActual));
	ASSERT_EQ(vActual.size(), 1u);
	EXPECT_EQ(vActual[0].m_Filename, "01.gho");
	EXPECT_EQ(vActual[0].m_Team, 5);
}
