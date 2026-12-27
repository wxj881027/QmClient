#include <game/client/components/qmclient/nameplate_text_cache.h>

#include <gtest/gtest.h>

#include <optional>

TEST(QmNameplateTextCache, ClanTextIsSkippedOnlyWhenNeitherLayoutUsesIt)
{
	EXPECT_EQ(QmNameplateClanText(true, true, false, false, false), EQmNameplateClanText::NONE);
	EXPECT_EQ(QmNameplateClanText(false, false, true, false, false), EQmNameplateClanText::NONE);
	EXPECT_EQ(QmNameplateClanText(false, true, true, false, false), EQmNameplateClanText::FILTERED);
	EXPECT_EQ(QmNameplateClanText(true, false, true, false, false), EQmNameplateClanText::FILTERED);
}

TEST(QmNameplateTextCache, ForcedWarClanKeepsThePrivacyPlaceholderForBothLayouts)
{
	EXPECT_EQ(QmNameplateClanText(true, false, false, true, false), EQmNameplateClanText::FILTERED);
	EXPECT_EQ(QmNameplateClanText(true, false, false, true, true), EQmNameplateClanText::PRIVACY_PLACEHOLDER);
	EXPECT_EQ(QmNameplateClanText(false, true, false, true, true), EQmNameplateClanText::PRIVACY_PLACEHOLDER);
	EXPECT_EQ(QmNameplateClanText(false, false, false, true, true), EQmNameplateClanText::NONE);
}

TEST(QmNameplateTextCache, HiddenRowsAcquireAnIndexOnlyOnTheirFirstVisibleUpdate)
{
	CQmNameplateTextCache Cache;
	std::optional<STextContainerIndex> Index;
	EXPECT_FALSE(Cache.BeginUpdate(Index, false, true));
	EXPECT_FALSE(Index.has_value());

	ASSERT_TRUE(Cache.BeginUpdate(Index, true, false));
	ASSERT_TRUE(Index.has_value());
	const auto pUsage = Index->m_UseCount;
	ASSERT_NE(pUsage, nullptr);
	Index->m_Index = 7;
	Cache.OnUpdate(1);
	EXPECT_FALSE(Cache.BeginUpdate(Index, false, true));
	EXPECT_FALSE(Cache.BeginUpdate(Index, true, false));
	ASSERT_TRUE(Cache.BeginUpdate(Index, true, true));
	EXPECT_EQ(Index->m_UseCount, pUsage);
	EXPECT_EQ(Index->m_Index, 7);
}

TEST(QmNameplateTextCache, GradientFadeUpdatesTheDrawTintWithoutRebakingText)
{
	const ColorRGBA Base(0.25f, 0.5f, 0.75f);
	const auto Gradient = SQmNameplateGradient::Resolve(true, Base, 0xff2080c0u);
	for(const float Alpha : {0.0f, 0.15f, 0.4f, 1.0f})
	{
		const ColorRGBA Faded = Base.WithAlpha(Alpha);
		EXPECT_EQ(SQmNameplateGradient::Resolve(true, Faded, 0x002080c0u), Gradient);
		EXPECT_EQ(Gradient.RenderColor(Faded), ColorRGBA(1.0f, 1.0f, 1.0f, Alpha));
	}
}

TEST(QmNameplateTextCache, GradientChangesTrackBothBakedColorsAndTheEffectSwitch)
{
	const ColorRGBA Team(0.7f, 0.7f, 1.0f, 0.4f);
	const ColorRGBA Enemy(1.0f, 0.5f, 0.5f, 0.4f);
	const auto Gradient = SQmNameplateGradient::Resolve(true, Team, 0xff2080c0u);
	EXPECT_NE(Gradient, SQmNameplateGradient::Resolve(true, Enemy, 0xff2080c0u));
	EXPECT_NE(Gradient, SQmNameplateGradient::Resolve(true, Team, 0xff20a0c0u));
	const auto Solid = SQmNameplateGradient::Resolve(false, Team, 0xff2080c0u);
	EXPECT_NE(Gradient, Solid);
	EXPECT_EQ(Solid, SQmNameplateGradient::Resolve(false, Enemy, 0xff20a0c0u));
	EXPECT_EQ(Solid.RenderColor(Enemy), Enemy);
}

TEST(QmNameplateTextCache, HiddenAndEmptyRowsDoNotRebuildEveryFrame)
{
	CQmNameplateTextCache Cache;
	int Builds = 0;
	const auto Frame = [&](bool Visible, bool Changed) {
		if(Cache.NeedsUpdate(Visible, Changed))
		{
			++Builds;
			// 即使空文字没有生成容器，这次布局尝试也已完成。
			Cache.OnUpdate(1);
		}
	};
	for(int FrameIndex = 0; FrameIndex < 128; ++FrameIndex)
		Frame(false, true);
	EXPECT_EQ(Builds, 0);
	Frame(true, true);
	for(int FrameIndex = 0; FrameIndex < 128; ++FrameIndex)
		Frame(true, false);
	EXPECT_EQ(Builds, 1);
	Frame(false, false);
	Frame(true, false);
	EXPECT_EQ(Builds, 1);
	// 文字/字号变化和窗口容器失效都必须重建，不把空结果永久缓存。
	Frame(true, true);
	EXPECT_EQ(Builds, 2);
	Cache.Reset();
	Frame(false, false);
	Frame(true, false);
	EXPECT_EQ(Builds, 3);
}

TEST(QmNameplateTextCache, CoordinateUpdatesReuseContainerAndRecreateAfterInvalidation)
{
	struct CTextRecorder
	{
		int m_Creates = 0;
		int m_Rewrites = 0;
		std::string m_Text;
		void CreateOrAppendTextContainer(STextContainerIndex &Index, CTextCursor *, const char *pText)
		{
			EXPECT_FALSE(Index.Valid());
			Index.m_Index = 7;
			++m_Creates;
			m_Text = pText;
		}
		void RecreateTextContainerSoft(STextContainerIndex &Index, CTextCursor *, const char *pText)
		{
			EXPECT_EQ(Index.m_Index, 7);
			++m_Rewrites;
			m_Text = pText;
		}
	} Renderer;
	STextContainerIndex Index;
	CTextCursor Cursor;
	QmUpdateNameplateTextContainer(&Renderer, Index, &Cursor, "X:99.99");
	QmUpdateNameplateTextContainer(&Renderer, Index, &Cursor, "X:100.00");
	QmUpdateNameplateTextContainer(&Renderer, Index, &Cursor, "X:-0.01");
	EXPECT_EQ(Renderer.m_Creates, 1);
	EXPECT_EQ(Renderer.m_Rewrites, 2);
	EXPECT_EQ(Renderer.m_Text, "X:-0.01");
	Index.Reset();
	QmUpdateNameplateTextContainer(&Renderer, Index, &Cursor, "X:0.00");
	EXPECT_EQ(Renderer.m_Creates, 2);
	EXPECT_EQ(Renderer.m_Rewrites, 2);
}

TEST(QmNameplateTextCache, AtlasReplacementInvalidatesUnchangedTextWithoutZoom)
{
	CQmNameplateTextCache Cache;
	Cache.OnUpdate(10);
	EXPECT_FALSE(Cache.NeedsUpdate(true, false));
	EXPECT_FALSE(Cache.ResourcesChanged(10));
	// 字体预览清空并重用图集后，容器句柄和文本未变也必须重新创建。
	ASSERT_TRUE(Cache.ResourcesChanged(11));
	Cache.Reset();
	EXPECT_TRUE(Cache.NeedsUpdate(true, false));
	Cache.OnUpdate(11);
	EXPECT_FALSE(Cache.ResourcesChanged(11));
	EXPECT_FALSE(Cache.NeedsUpdate(true, false));
}

TEST(QmNameplateTextCache, HiddenPartRebuildsOnceWhenShownAfterAtlasReplacement)
{
	CQmNameplateTextCache Cache;
	Cache.OnUpdate(10);
	ASSERT_TRUE(Cache.ResourcesChanged(12));
	Cache.Reset();
	for(int Frame = 0; Frame < 32; ++Frame)
	{
		EXPECT_FALSE(Cache.ResourcesChanged(12));
		EXPECT_FALSE(Cache.NeedsUpdate(false, false));
	}
	ASSERT_TRUE(Cache.NeedsUpdate(true, false));
	Cache.OnUpdate(12);
	EXPECT_FALSE(Cache.ResourcesChanged(12));
	EXPECT_FALSE(Cache.NeedsUpdate(true, false));
}

TEST(QmNameplateTextCache, EmptyLayoutRecordsNewAtlasRevisionWithoutRetryLoop)
{
	CQmNameplateTextCache Cache;
	Cache.OnUpdate(10);
	ASSERT_TRUE(Cache.ResourcesChanged(11));
	Cache.Reset();
	ASSERT_TRUE(Cache.NeedsUpdate(true, false));
	Cache.OnUpdate(11);
	for(int Frame = 0; Frame < 32; ++Frame)
	{
		EXPECT_FALSE(Cache.ResourcesChanged(11));
		EXPECT_FALSE(Cache.NeedsUpdate(true, false));
	}
	EXPECT_TRUE(Cache.ResourcesChanged(12));
}
