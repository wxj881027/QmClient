#include <game/client/components/qmclient/word_filter_list.h>

#include <gtest/gtest.h>

using QmWordFilterList::EWordFilterMode;

TEST(QmWordFilterList, InlineEntriesKeepInternalWhitespaceAndRegexSyntax)
{
	std::vector<std::string> vWords{"旧内容"};
	QmWordFilterList::ParseInline(" ;  a  b，　测试词　；\r\n|^foo\\d+$ , ;   ", vWords);
	EXPECT_EQ(vWords, (std::vector<std::string>{"a  b", "测试词", "^foo\\d+$"}));
}

TEST(QmWordFilterList, ReopeningTheSameMessageDoesNotAppendItAgain)
{
	char aList[64] = "";
	const auto Additions = [&] {
		return QmWordFilterList::ChatAppendChunk(3, "你个傻逼，别再卖挂了，傻逼", aList, sizeof(aList), {}, EWordFilterMode::BOTH);
	};
	const auto Chunk = Additions();
	ASSERT_EQ(Chunk, "傻逼;卖挂");
	ASSERT_TRUE(QmWordFilterList::AppendInlineChunk(aList, sizeof(aList), Chunk.c_str()));
	EXPECT_TRUE(Additions().empty());
	EXPECT_STREQ(aList, "傻逼;卖挂");
}

TEST(QmWordFilterList, DoesNotAppendEmptyOrPartiallyFittingMessages)
{
	char aList[8] = "old";
	EXPECT_TRUE(QmWordFilterList::ChatAppendChunk(5, "", aList, sizeof(aList), {}, EWordFilterMode::BOTH).empty());
	EXPECT_TRUE(QmWordFilterList::ChatAppendChunk(5, "卖挂", aList, sizeof(aList), {}, EWordFilterMode::BOTH).empty());
	EXPECT_TRUE(QmWordFilterList::ChatAppendChunk(5, "卖挂，傻逼", "", 8, {}, EWordFilterMode::BOTH).empty());
	EXPECT_EQ(QmWordFilterList::ChatAppendChunk(5, "卖挂", "", 7, {}, EWordFilterMode::BOTH), "卖挂");
	EXPECT_STREQ(aList, "old");
}

TEST(QmWordFilterList, ChatSkipsUncertainTextAndMaskedWords)
{
	for(const char *pText : {"一起练这张图吗", "这是广告吗？加群一起玩", "https://ddnet.org/", "你好，***", "a.*b;foo|bar", "@nmsl", "nmsl123", "abc_fuck", "abc\xff卖挂"})
		EXPECT_TRUE(QmWordFilterList::ChatAppendChunk(2, pText, "原有词", 128, {}, EWordFilterMode::BOTH).empty()) << pText;
}

TEST(QmWordFilterList, ChatAddsOnlyRecognizedPhrasesInMessageOrder)
{
	const auto Chunk = QmWordFilterList::ChatAppendChunk(2, "低价代练，加我 QQ 123456，出售外挂 www.example.org", "保留", 128, {}, EWordFilterMode::BOTH);
	EXPECT_EQ(Chunk, ";低价代练;出售外挂");
}

TEST(QmWordFilterList, ChatChecksWholeTrimmedEntriesAndFileWords)
{
	const char *pList = "傻逼队友,  卖挂　；NMSL，其他|低价代练\r\n  脑残 ";
	const auto Chunk = QmWordFilterList::ChatAppendChunk(0, "卖挂 nmsl 低价代练 脑残 出售外挂 傻逼", pList, 256, {"出售外挂"}, EWordFilterMode::BOTH);
	EXPECT_EQ(Chunk, ";傻逼");
}

TEST(QmWordFilterList, ChatRespectsRegexCaseAndKeepsTheOriginalSpelling)
{
	EXPECT_EQ(QmWordFilterList::ChatAppendChunk(2, "Selling cheats, contact me", "", 64, {}, EWordFilterMode::BOTH), "Selling cheats");
	EXPECT_EQ(QmWordFilterList::ChatAppendChunk(1, "NMSL nmsl NMSL", "", 64, {}, EWordFilterMode::BOTH), "NMSL");
	EXPECT_EQ(QmWordFilterList::ChatAppendChunk(1, "NMSL nmsl NMSL", "nmsl", 64, {}, EWordFilterMode::REGEX), ";NMSL");
}

TEST(QmWordFilterList, ChatKeepsOnlyKnownAdvertisingHandlesAndKeywords)
{
	const auto Chunk = QmWordFilterList::ChatAppendChunk(2,
		"@bratvachiti Neverdox caxardx / deanon，деанон caxaphaя сахарная @ddnetforyou @teammate 傻逼",
		"", 256, {}, EWordFilterMode::BOTH);
	EXPECT_EQ(Chunk, "@bratvachiti;Neverdox;caxardx;deanon;деанон;caxaphaя;сахарная;@ddnetforyou;傻逼");
}

TEST(QmWordFilterList, ChatRecognizesMixedAlphabetsAndDeduplicatesAgainstBothLists)
{
	const auto Chunk = QmWordFilterList::ChatAppendChunk(2,
		"@BRATVACHITI @Neverdox ДЕАНОН деанон CAXAPHAЯ САХАРНАЯ @ddnetforyou", "Деанон;@bratvachiti", 256,
		{"сахарная", "NEVERDOX"}, EWordFilterMode::BOTH);
	EXPECT_EQ(Chunk, ";CAXAPHAЯ;@ddnetforyou");
}

TEST(QmWordFilterList, ChatSkipsLookalikeNamesAndUnrelatedDomains)
{
	for(const char *pText : {"@ddnetforyou_2", "@bratvachiti123", "bratvachiti", "xNeverdox", "деаноним", "сахарнаяя", "predeanon", "not.me/a", "tXme/a", "t.meet/a", "t.me"})
		EXPECT_TRUE(QmWordFilterList::ChatAppendChunk(2, pText, "", 128, {}, EWordFilterMode::BOTH).empty()) << pText;
}

TEST(QmWordFilterList, ChatAddsOneTelegramPatternForSpacedAndMixedCaseLinks)
{
	constexpr const char *pPattern = R"([Tt]\.\s*[Mm][Ee]/)";
	for(const auto Mode : {EWordFilterMode::REGEX, EWordFilterMode::BOTH})
	{
		const auto Chunk = QmWordFilterList::ChatAppendChunk(2, "https://T.  Me/chat t.me/foo T.\tmE/bar", "", 128, {}, Mode);
		EXPECT_EQ(Chunk, pPattern);
		EXPECT_TRUE(QmWordFilterList::ChatAppendChunk(2, "t. me/foo", pPattern, 128, {}, Mode).empty());
		EXPECT_TRUE(QmWordFilterList::ChatAppendChunk(2, "t.me/bar", "", 128, {pPattern}, Mode).empty());
	}
}

TEST(QmWordFilterList, ChatLiteralModeKeepsOnlyTheVisibleTelegramPrefix)
{
	const auto Chunk = QmWordFilterList::ChatAppendChunk(2, "T. Me/chat t. me/foo t.me/bar", "", 128, {}, EWordFilterMode::LITERAL);
	EXPECT_EQ(Chunk, "T. Me/;t.me/");
	EXPECT_TRUE(QmWordFilterList::ChatAppendChunk(2, "t.\nme/foo", "", 128, {}, EWordFilterMode::LITERAL).empty());
}

TEST(QmWordFilterList, ReadsPlainAndQuotedWordsWithBomAndCrLf)
{
	std::vector<std::string> vWords;
	std::string Error;
	ASSERT_TRUE(QmWordFilterList::ParseFile("\xef\xbb\xbf# comment\r\n 测试词 \r\n\"其他词\",\r\n\"测试词\"\r\n", vWords, Error));
	EXPECT_EQ(vWords, (std::vector<std::string>{"测试词", "其他词"}));
	EXPECT_TRUE(Error.empty());
}

TEST(QmWordFilterList, PreservesRegexBackslashesAndQuotedCommas)
{
	std::vector<std::string> vWords;
	std::string Error;
	ASSERT_TRUE(QmWordFilterList::ParseFile("\"spam\\d+\",\n\"a,b\",\n\"a\\\"b\"\n", vWords, Error));
	EXPECT_EQ(vWords, (std::vector<std::string>{"spam\\d+", "a,b", "a\"b"}));
}

TEST(QmWordFilterList, LoadsAListLargerThanTheOldInlineLimit)
{
	std::string Content;
	for(int Index = 0; Index < 2009; ++Index)
		Content += "\"测试词" + std::to_string(Index) + "\",\n";
	std::vector<std::string> vWords;
	std::string Error;
	ASSERT_TRUE(QmWordFilterList::ParseFile(Content, vWords, Error));
	ASSERT_EQ(vWords.size(), 2009u);
	EXPECT_EQ(vWords.back(), "测试词2008");
}

TEST(QmWordFilterList, MalformedFileDoesNotPublishPartialWords)
{
	QmWordFilterList::CFileList File;
	ASSERT_TRUE(File.UpdateFromText("原有词"));
	const uint64_t Revision = File.Revision();
	EXPECT_FALSE(File.UpdateFromText("新增词\n\"未闭合"));
	EXPECT_EQ(File.Words(), (std::vector<std::string>{"原有词"}));
	EXPECT_EQ(File.Revision(), Revision);
	EXPECT_FALSE(File.Error().empty());
	ASSERT_TRUE(File.UpdateFromText("原有词"));
	EXPECT_TRUE(File.Error().empty());
	EXPECT_EQ(File.Revision(), Revision);
}

TEST(QmWordFilterList, RejectsInvalidUtf8NulAndControlCharacters)
{
	std::vector<std::string> vWords{"保留词"};
	std::string Error;
	for(const std::string &Content : {std::string("\xff"), std::string("a\0b", 3), std::string("a\tb")})
	{
		SCOPED_TRACE(Content);
		EXPECT_FALSE(QmWordFilterList::ParseFile(Content, vWords, Error));
		EXPECT_EQ(vWords, (std::vector<std::string>{"保留词"}));
	}
}

TEST(QmWordFilterList, RejectsOversizedFilesWithoutReplacingPreviousWords)
{
	QmWordFilterList::CFileList File;
	ASSERT_TRUE(File.UpdateFromText("保留词"));
	EXPECT_FALSE(File.UpdateFromText(std::string(QmWordFilterList::MAX_FILE_BYTES + 1, 'a')));
	EXPECT_EQ(File.Words(), (std::vector<std::string>{"保留词"}));
}

TEST(QmWordFilterList, ClearingContentRemovesExternalRulesAndAdvancesRevision)
{
	QmWordFilterList::CFileList File;
	ASSERT_TRUE(File.UpdateFromText("测试词"));
	const uint64_t Revision = File.Revision();
	ASSERT_TRUE(File.UpdateFromText(""));
	EXPECT_TRUE(File.Words().empty());
	EXPECT_GT(File.Revision(), Revision);
}

TEST(QmWordFilterList, AppendRejectsOverflowAndInvalidChunksAtomically)
{
	char aList[10] = "abc";
	EXPECT_FALSE(QmWordFilterList::AppendInlineChunk(aList, sizeof(aList), "1234567"));
	EXPECT_STREQ(aList, "abc");
	EXPECT_FALSE(QmWordFilterList::AppendInlineHexChunk(aList, sizeof(aList), "00"));
	EXPECT_FALSE(QmWordFilterList::AppendInlineHexChunk(aList, sizeof(aList), "ff"));
	EXPECT_FALSE(QmWordFilterList::AppendInlineHexChunk(aList, sizeof(aList), "xyz"));
	EXPECT_STREQ(aList, "abc");
	ASSERT_TRUE(QmWordFilterList::AppendInlineHexChunk(aList, sizeof(aList), "2c646566"));
	EXPECT_STREQ(aList, "abc,def");
}
