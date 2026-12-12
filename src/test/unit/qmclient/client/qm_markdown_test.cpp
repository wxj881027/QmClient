#include <game/client/components/qmclient/qm_markdown.h>

#include <gtest/gtest.h>

#include <string>

TEST(QmMarkdown, ParsesRestrictedBlocksAndSafeLinks)
{
	const auto vBlocks = qm_md::Parse("# Title\n- **bold** and *italic* [safe](https://example.test)\n> `code`\n---");
	ASSERT_EQ(vBlocks.size(), 4u);
	EXPECT_EQ(vBlocks[0].m_Kind, qm_md::EBlockKind::HEADING1);
	EXPECT_EQ(vBlocks[1].m_Kind, qm_md::EBlockKind::BULLET);
	ASSERT_EQ(vBlocks[1].m_vSpans.size(), 5u);
	EXPECT_TRUE(vBlocks[1].m_vSpans[0].m_Bold);
	EXPECT_TRUE(vBlocks[1].m_vSpans[2].m_Italic);
	EXPECT_EQ(vBlocks[1].m_vSpans[4].m_Link, "https://example.test");
	EXPECT_EQ(vBlocks[2].m_Kind, qm_md::EBlockKind::QUOTE);
	EXPECT_TRUE(vBlocks[2].m_vSpans[0].m_Code);
	EXPECT_EQ(vBlocks[3].m_Kind, qm_md::EBlockKind::SEPARATOR);
}

TEST(QmMarkdown, RejectsUnsafeLinksAndCapsInput)
{
	const auto vBlocks = qm_md::Parse("[unsafe](file:///tmp/a) [safe](http://example.test)", {.m_MaxBlocks = 4, .m_MaxSpans = 4, .m_MaxBytes = 1024});
	ASSERT_EQ(vBlocks.size(), 1u);
	ASSERT_EQ(vBlocks[0].m_vSpans.size(), 2u);
	EXPECT_EQ(vBlocks[0].m_vSpans[0].m_Text, "[unsafe](file:///tmp/a) ");
	EXPECT_EQ(vBlocks[0].m_vSpans[1].m_Link, "http://example.test");
	EXPECT_LE(qm_md::Parse(std::string(512, 'x').c_str(), {.m_MaxBlocks = 3, .m_MaxSpans = 3, .m_MaxBytes = 8})[0].m_vSpans[0].m_Text.size(), 8u);
}

TEST(QmMarkdown, EmitsSettingsButtonsOutsideTextFlow)
{
	const auto vBlocks = qm_md::Parse("before [[settings:qm:lyrics|Open lyrics]] after");
	ASSERT_EQ(vBlocks.size(), 2u);
	EXPECT_EQ(vBlocks[0].m_Kind, qm_md::EBlockKind::PARAGRAPH);
	EXPECT_EQ(vBlocks[1].m_Kind, qm_md::EBlockKind::SETTINGS_BUTTON);
	EXPECT_EQ(vBlocks[1].m_SettingsCardId, "qm:lyrics");
	EXPECT_EQ(vBlocks[1].m_SettingsLabel, "Open lyrics");
}

TEST(QmMarkdown, KeepsUnsupportedSyntaxAsNonClickableText)
{
	const auto vBlocks = qm_md::Parse("[unsafe](javascript:alert(1))\n![image](https://example.test/image.png)\n<script>x</script>");
	ASSERT_EQ(vBlocks.size(), 3u);
	EXPECT_EQ(vBlocks[0].m_vSpans[0].m_Text, "[unsafe](javascript:alert(1))");
	EXPECT_TRUE(vBlocks[0].m_vSpans[0].m_Link.empty());
	EXPECT_EQ(vBlocks[1].m_vSpans[0].m_Text, "![image](https://example.test/image.png)");
	EXPECT_TRUE(vBlocks[1].m_vSpans[0].m_Link.empty());
	EXPECT_EQ(vBlocks[2].m_vSpans[0].m_Text, "<script>x</script>");
}

TEST(QmMarkdown, NormalizesLineEndingsAndNumbers)
{
	const auto vBlocks = qm_md::Parse("1. one\r\n2. two\rparagraph\n1. reset");
	ASSERT_EQ(vBlocks.size(), 4u);
	EXPECT_EQ(vBlocks[0].m_Number, 1);
	EXPECT_EQ(vBlocks[1].m_Number, 2);
	EXPECT_EQ(vBlocks[3].m_Number, 1);
	const auto vGlyphs = qm_md::SplitUtf8("a中🙂");
	ASSERT_EQ(vGlyphs.size(), 3u);
	EXPECT_EQ(vGlyphs[2], "🙂");
}

TEST(QmMarkdown, ReadsOnlyTheExplicitByteBudgetWithoutTerminator)
{
	const char aText[] = {'a', 'b', 'c'};
	const auto vBlocks = qm_md::Parse(aText, {.m_MaxBytes = sizeof(aText)});
	ASSERT_EQ(vBlocks.size(), 1u);
	ASSERT_EQ(vBlocks[0].m_vSpans.size(), 1u);
	EXPECT_EQ(vBlocks[0].m_vSpans[0].m_Text, "abc");
}

TEST(QmMarkdown, ZeroByteBudgetProducesNoBlocks)
{
	const char Text = 'x';
	EXPECT_TRUE(qm_md::Parse(&Text, {.m_MaxBytes = 0}).empty());
}

TEST(QmMarkdown, SuccessfulEmptyParseReplacesPreviousOutput)
{
	auto vBlocks = qm_md::Parse("kept");
	ASSERT_FALSE(vBlocks.empty());
	EXPECT_TRUE(qm_md::TryParse(nullptr, vBlocks));
	EXPECT_TRUE(vBlocks.empty());
	vBlocks = qm_md::Parse("kept again");
	EXPECT_TRUE(qm_md::TryParse("", vBlocks));
	EXPECT_TRUE(vBlocks.empty());
}

TEST(QmMarkdown, TruncatedInputPreservesOnlyItsBudgetedPrefix)
{
	const auto vBlocks = qm_md::Parse("# title\nignored", {.m_MaxBytes = 7});
	ASSERT_EQ(vBlocks.size(), 1u);
	EXPECT_EQ(vBlocks[0].m_Kind, qm_md::EBlockKind::HEADING1);
	ASSERT_EQ(vBlocks[0].m_vSpans.size(), 1u);
	EXPECT_EQ(vBlocks[0].m_vSpans[0].m_Text, "title");
}

TEST(QmMarkdown, SettingsButtonsAndTextShareTheBlockBudget)
{
	const auto vBlocks = qm_md::Parse("text [[settings:one|first]][[settings:two|second]]\nignored", {.m_MaxBlocks = 2});
	ASSERT_EQ(vBlocks.size(), 2u);
	EXPECT_EQ(vBlocks[0].m_Kind, qm_md::EBlockKind::PARAGRAPH);
	EXPECT_EQ(vBlocks[1].m_SettingsCardId, "one");
}

TEST(QmMarkdown, ParsesPipeTableWithHeaderAndRows)
{
	// 截图里的发布说明下载表就是这个形状：表头 + |---| 分隔行 + 数据行。
	const auto vBlocks = qm_md::Parse("## 下载\n| 平台 | 下载 |\n| --- | --- |\n| Windows x64 | 安装包 · 便携版 |\n| Linux x86_64 | tar.xz |\n尾注");
	ASSERT_EQ(vBlocks.size(), 3u);
	EXPECT_EQ(vBlocks[0].m_Kind, qm_md::EBlockKind::HEADING2);
	ASSERT_EQ(vBlocks[1].m_Kind, qm_md::EBlockKind::TABLE);
	ASSERT_EQ(vBlocks[1].m_vRows.size(), 3u);
	ASSERT_EQ(vBlocks[1].m_vAligns.size(), 2u);
	EXPECT_EQ(vBlocks[1].m_vAligns[0], 'l');
	EXPECT_EQ(vBlocks[1].m_vAligns[1], 'l');
	const auto CellText = [](const qm_md::SBlock &Block, size_t Row, size_t Col) {
		std::string Text;
		size_t Current = 0;
		for(const qm_md::SSpan &Span : Block.m_vRows[Row])
		{
			if(Span.m_Text == "\x1f")
			{
				++Current;
				continue;
			}
			if(Current == Col)
				Text += Span.m_Text;
		}
		return Text;
	};
	EXPECT_EQ(CellText(vBlocks[1], 0, 0), "平台");
	EXPECT_EQ(CellText(vBlocks[1], 0, 1), "下载");
	EXPECT_EQ(CellText(vBlocks[1], 1, 0), "Windows x64");
	EXPECT_EQ(CellText(vBlocks[1], 1, 1), "安装包 · 便携版");
	EXPECT_EQ(CellText(vBlocks[1], 2, 1), "tar.xz");
	// 表格之后的普通行仍按段落解析，尾注没有被吞进表里。
	EXPECT_EQ(vBlocks[2].m_Kind, qm_md::EBlockKind::PARAGRAPH);
	ASSERT_EQ(vBlocks[2].m_vSpans.size(), 1u);
	EXPECT_EQ(vBlocks[2].m_vSpans[0].m_Text, "尾注");
}

TEST(QmMarkdown, TableAlignsEscapedPipesAndShortRows)
{
	const auto vBlocks = qm_md::Parse("| a | b | c |\n| :--- | :---: | ---: |\n| x\\|y | **bold** |\n| only |");
	ASSERT_EQ(vBlocks.size(), 1u);
	const qm_md::SBlock &Table = vBlocks[0];
	ASSERT_EQ(Table.m_Kind, qm_md::EBlockKind::TABLE);
	ASSERT_EQ(Table.m_vAligns.size(), 3u);
	EXPECT_EQ(Table.m_vAligns[0], 'l');
	EXPECT_EQ(Table.m_vAligns[1], 'c');
	EXPECT_EQ(Table.m_vAligns[2], 'r');
	ASSERT_EQ(Table.m_vRows.size(), 3u);
	// 转义竖线留在单元格里，不切列；缺列补空、多列截断到分隔行列数。
	EXPECT_EQ(Table.m_vRows[1].size(), 4u); // x|y、分隔、bold、分隔（第三列补空不产生片段）
	EXPECT_EQ(Table.m_vRows[1][0].m_Text, "x|y");
	EXPECT_TRUE(Table.m_vRows[1][2].m_Bold);
	EXPECT_EQ(Table.m_vRows[2].size(), 3u); // only、分隔、空（第三列补空无分隔尾随）
}

TEST(QmMarkdown, PipeLineWithoutSeparatorStaysParagraph)
{
	const auto vBlocks = qm_md::Parse("| 不是表格 | 只是竖线 |\n下一行");
	ASSERT_EQ(vBlocks.size(), 2u);
	EXPECT_EQ(vBlocks[0].m_Kind, qm_md::EBlockKind::PARAGRAPH);
	EXPECT_EQ(vBlocks[0].m_vSpans[0].m_Text, "| 不是表格 | 只是竖线 |");
}

TEST(QmMarkdown, ResultOwnsTextAfterInputChanges)
{
	std::string Markdown = "[original](https://example.test)";
	std::vector<qm_md::SBlock> vBlocks;
	ASSERT_TRUE(qm_md::TryParse(Markdown.c_str(), vBlocks));
	Markdown.assign("replaced");
	ASSERT_EQ(vBlocks.size(), 1u);
	ASSERT_EQ(vBlocks[0].m_vSpans.size(), 1u);
	EXPECT_EQ(vBlocks[0].m_vSpans[0].m_Text, "original");
	EXPECT_EQ(vBlocks[0].m_vSpans[0].m_Link, "https://example.test");
}
