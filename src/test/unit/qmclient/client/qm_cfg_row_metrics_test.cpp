#include <game/client/components/qmclient/cfg_text_editor.h>

#include <gtest/gtest.h>

using namespace qm_cfg_editor;

TEST(QmCfgRowMetrics, CountsWrappedRowsWithoutDuplicatingHardNewlines)
{
	const auto vStarts = VisualLineStarts("wrapped\r\n\nlast\n", [](std::string_view Line) {
		if(Line == "wrapped\r\n")
			return 4;
		EXPECT_TRUE(Line == "\n" || Line == "last\n");
		return 2;
	});
	EXPECT_EQ(vStarts, (std::vector<int>{0, 3, 4, 5, 6}));
}

TEST(QmCfgRowMetrics, EmptyDocumentStillHasOneVisibleRow)
{
	EXPECT_EQ(VisualLineStarts("", {}), (std::vector<int>{0, 1}));
}

TEST(QmCfgRowMetrics, ScrollingTranslatesWrappedRowsWithoutChangingSpacing)
{
	constexpr float Step = 13.75f;
	constexpr float Scroll = 17.5f;
	const float First = RowTopFor(96.0f, Scroll, 2, Step);
	const float Second = RowTopFor(96.0f, Scroll, 5, Step);
	EXPECT_FLOAT_EQ(First, 106.0f);
	EXPECT_FLOAT_EQ(Second - First, 3 * Step);
}
