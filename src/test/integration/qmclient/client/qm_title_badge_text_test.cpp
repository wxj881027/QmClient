#include <game/client/components/qmclient/qm_title_badge.h>

#include <test/support/qm_real_ui_fixture.h>

#include <cmath>

class QmTitleBadgeText : public qm_ui_test::CRealUiFixture
{
protected:
	qm_ui_test::CRealUiTestGraphics &Graphics()
	{
		return *static_cast<qm_ui_test::CRealUiTestGraphics *>(m_Ui.Graphics());
	}
};

TEST_F(QmTitleBadgeText, SmallRealGlyphsSnapToPixelsNearTheBadgeCenter)
{
	auto *pText = m_Ui.TextRender();
	for(const float ScreenHeight : {300.0f, 600.0f})
	{
		Graphics().MapScreen(0.0f, 0.0f, ScreenHeight * 16.0f / 9.0f, ScreenHeight);
		const float Pixel = ScreenHeight / Graphics().ScreenHeight();
		for(const float Height : {6.0f, 9.25f, 24.0f})
		{
			for(const char *pLabel : {"很有问题", "Agpy", "A猫g"})
			{
				SCOPED_TRACE(::testing::Message() << ScreenHeight << ", " << Height << ", " << pLabel);
				SQmTitleBadgePlacement Badge;
				Badge.m_Rect = {17.15f, 21.35f, 96.0f, Height};
				Badge.UpdateText(*pText, pLabel, false, 0.0);
				ASSERT_TRUE(Badge.m_TextContainerIndex.Valid());
				ASSERT_GT(Badge.m_TextVisualBounds.h, 0.0f);
				Graphics().m_vTextSubmissions.clear();
				const vec2 AnimationOffset(0.23f, 0.37f);
				CUIRect Shifted = Badge.m_Rect;
				Shifted.x += AnimationOffset.x;
				Shifted.y += AnimationOffset.y;
				QmRenderTitleText(*pText, Badge.m_TextContainerIndex, Shifted, Badge.m_TextVisualBounds, Badge.m_Appearance, 1.0f);
				ASSERT_EQ(Graphics().m_vTextSubmissions.size(), 1u);
				const auto &Submission = Graphics().m_vTextSubmissions.front();
				const float PixelX = Submission.m_Screen.x / Pixel;
				const float PixelY = Submission.m_Screen.y / Pixel;
				EXPECT_NEAR(PixelX, std::round(PixelX), 0.0001f);
				EXPECT_NEAR(PixelY, std::round(PixelY), 0.0001f);
				// 读取真实文字绘制提交时的投影，验证最终字形中心而非预先计算的位置。
				const float CenterY = Badge.m_TextVisualBounds.y + Badge.m_TextVisualBounds.h * 0.5f - Submission.m_Screen.y;
				const float CenterX = Badge.m_TextVisualBounds.x + Badge.m_TextVisualBounds.w * 0.5f - Submission.m_Screen.x;
				EXPECT_NEAR(CenterY, Badge.m_Rect.y + Height * 0.5f + AnimationOffset.y, Pixel * 0.5f + 0.0001f);
				EXPECT_NEAR(CenterX, Badge.m_Rect.x + Badge.m_Rect.w * 0.5f - 0.5f * Height / 24.0f + AnimationOffset.x, Pixel * 0.5f + 0.0001f);
				EXPECT_FLOAT_EQ(Submission.m_OutlineColor.a, 0.0f);
				Badge.DeleteText(pText);
			}
		}
	}
}

TEST_F(QmTitleBadgeText, StaticBadgeRebuildsGlyphsWhenThePixelScaleChanges)
{
	auto &TextRender = *m_Ui.TextRender();
	SQmTitleBadgePlacement Badge;
	Badge.m_Rect = {17.15f, 21.35f, 80.0f, 9.25f};
	Badge.m_Appearance.m_TextShimmer = false;
	Graphics().MapScreen(0.0f, 0.0f, 960.0f, 540.0f);
	Badge.UpdateText(TextRender, "星河", false, 0.0);
	ASSERT_TRUE(Badge.m_TextContainerIndex.Valid());

	Graphics().ResetCounters();
	Graphics().MapScreen(0.0f, 0.0f, 640.0f, 360.0f);
	Badge.UpdateText(TextRender, "星河", false, 0.0);
	EXPECT_GT(Graphics().m_BufferBytes, 0u);

	Graphics().ResetCounters();
	Badge.UpdateText(TextRender, "星河", false, 0.0);
	EXPECT_EQ(Graphics().m_BufferBytes, 0u);
	Badge.DeleteText(&TextRender);
}

TEST_F(QmTitleBadgeText, PreparingBadgePreservesChatContainerAndRendererState)
{
	auto *pText = m_Ui.TextRender();
	const unsigned Flags = TEXT_RENDER_FLAG_NO_AUTOMATIC_QUAD_UPLOAD;
	const ColorRGBA ChatColor(0.2f, 0.3f, 0.4f, 0.5f);
	pText->SetRenderFlags(Flags);
	pText->TextColor(ChatColor);
	CTextCursor ChatCursor;
	ChatCursor.m_FontSize = 12.0f;
	ChatCursor.m_LineWidth = 200.0f;
	STextContainerIndex ChatContainer;
	pText->CreateOrAppendTextContainer(ChatContainer, &ChatCursor, "1: ");
	const auto Before = pText->GetBoundingBoxTextContainer(ChatContainer);

	SQmTitleBadgePlacement Badge;
	Badge.m_Rect = {30.0f, 20.0f, 100.0f, 24.0f};
	Badge.UpdateText(*pText, "很有问题", false, 0.0);
	ASSERT_TRUE(Badge.m_TextContainerIndex.Valid());
	EXPECT_NE(Badge.m_TextContainerIndex.m_Index, ChatContainer.m_Index);
	EXPECT_EQ(pText->GetRenderFlags(), Flags);
	EXPECT_EQ(pText->GetTextColor(), ChatColor);
	const auto After = pText->GetBoundingBoxTextContainer(ChatContainer);
	EXPECT_FLOAT_EQ(Before.m_W, After.m_W);
	EXPECT_FLOAT_EQ(Before.m_H, After.m_H);

	Badge.DeleteText(pText);
	EXPECT_TRUE(ChatContainer.Valid());
	pText->DeleteTextContainer(ChatContainer);
}

TEST_F(QmTitleBadgeText, FailedBadgeUploadRestoresChatStateAndAllowsRetry)
{
	auto *pText = m_Ui.TextRender();
	const unsigned Flags = TEXT_RENDER_FLAG_NO_AUTOMATIC_QUAD_UPLOAD;
	const ColorRGBA ChatColor(0.2f, 0.3f, 0.4f, 0.5f);
	pText->SetRenderFlags(Flags);
	pText->TextColor(ChatColor);
	const auto InitialBuffers = Graphics().m_Buffers.size();
	const auto InitialContainers = Graphics().m_Containers.size();
	SQmTitleBadgePlacement Badge;
	Badge.m_Rect = {30.0f, 20.0f, 100.0f, 24.0f};

	Graphics().m_FailBufferContainerCreate = true;
	EXPECT_NO_THROW(Badge.UpdateText(*pText, "Badge", false, 0.0));
	EXPECT_FALSE(Graphics().m_FailBufferContainerCreate);
	EXPECT_FALSE(Badge.m_TextContainerIndex.Valid());
	EXPECT_EQ(pText->GetRenderFlags(), Flags);
	EXPECT_EQ(pText->GetTextColor(), ChatColor);
	pText->QmTextFrameEnd();
	EXPECT_EQ(Graphics().m_Buffers.size(), InitialBuffers);
	EXPECT_EQ(Graphics().m_Containers.size(), InitialContainers);

	Badge.UpdateText(*pText, "Badge", false, 0.0);
	ASSERT_TRUE(Badge.m_TextContainerIndex.Valid());
	EXPECT_GT(Badge.m_TextVisualBounds.h, 0.0f);
	Badge.DeleteText(pText);
}

TEST_F(QmTitleBadgeText, TextOpacityCombinesAppearanceAndChatFadeOnce)
{
	auto *pText = m_Ui.TextRender();
	SQmTitleBadgePlacement Badge;
	Badge.m_Rect = {10.0f, 20.0f, 100.0f, 24.0f};
	Badge.m_Appearance.m_Opacity = 40;
	Badge.UpdateText(*pText, "头衔", false, 0.0);
	Graphics().m_vTextSubmissions.clear();
	QmRenderTitleText(*pText, Badge.m_TextContainerIndex, Badge.m_Rect, Badge.m_TextVisualBounds, Badge.m_Appearance, 0.5f);
	ASSERT_EQ(Graphics().m_vTextSubmissions.size(), 1u);
	EXPECT_FLOAT_EQ(Graphics().m_vTextSubmissions.front().m_TextColor.a, 0.2f);
	EXPECT_FLOAT_EQ(Graphics().m_vTextSubmissions.front().m_OutlineColor.a, 0.0f);
	Badge.DeleteText(pText);
}

TEST_F(QmTitleBadgeText, RebuildingAndDeletingReleasesTheOwnedTextResources)
{
	auto *pText = m_Ui.TextRender();
	const auto InitialContainers = Graphics().m_Containers.size();
	const auto InitialBuffers = Graphics().m_Buffers.size();
	SQmTitleBadgePlacement Badge;
	Badge.m_Rect = {10.0f, 20.0f, 150.0f, 12.0f};
	Badge.UpdateText(*pText, "A", false, 0.0);
	ASSERT_TRUE(Badge.m_TextContainerIndex.Valid());
	const float InitialHeight = Badge.m_TextVisualBounds.h;
	Badge.m_Rect.h = 24.0f;
	Badge.UpdateText(*pText, "Agpy", false, 0.0);
	ASSERT_TRUE(Badge.m_TextContainerIndex.Valid());
	EXPECT_GT(Badge.m_TextVisualBounds.h, InitialHeight);
	Badge.DeleteText(pText);
	EXPECT_FALSE(Badge.m_TextContainerIndex.Valid());
	EXPECT_EQ(Graphics().m_Containers.size(), InitialContainers);
	EXPECT_EQ(Graphics().m_Buffers.size(), InitialBuffers);
	Badge.DeleteText(pText);
	EXPECT_FALSE(Badge.m_TextContainerIndex.Valid());
}

TEST_F(QmTitleBadgeText, SwitchingWaveOffUploadsTheStaticTitleOnce)
{
	auto *pText = m_Ui.TextRender();
	SQmTitleBadgePlacement Title;
	Title.m_Rect = {15.0f, 20.0f, 65.0f, 12.0f};
	Title.m_Appearance.m_TextShimmer = false;
	Title.m_DisplayText = "[青蓝]";
	Title.UpdateText(*pText, Title.m_DisplayText.c_str(), true, 1.0);
	ASSERT_TRUE(Title.m_TextContainerIndex.Valid());

	Graphics().ResetCounters();
	Title.UpdateText(*pText, Title.m_DisplayText.c_str(), false, 1.2);
	EXPECT_GT(Graphics().m_BufferBytes, 0u);
	Graphics().ResetCounters();
	Title.UpdateText(*pText, Title.m_DisplayText.c_str(), false, 2.0);
	EXPECT_EQ(Graphics().m_BufferBytes, 0u);
	Title.DeleteText(pText);
}

TEST_F(QmTitleBadgeText, PlainTitleFadesAtTheStartOfTheChatPrefix)
{
	auto *pText = m_Ui.TextRender();
	SQmTitleBadgePlacement Title;
	Title.m_Rect = {17.5f, 23.0f, 62.0f, 12.0f};
	Title.m_Appearance.m_BackdropEnabled = false;
	Title.m_Appearance.m_Opacity = 40;
	Title.m_DisplayText = QmTitleDisplayText("A猫", Title.m_Appearance);
	Title.UpdateText(*pText, Title.m_DisplayText.c_str(), false, 0.0);
	Graphics().m_vTextSubmissions.clear();
	const CUIRect Shifted{Title.m_Rect.x + 1.25f, Title.m_Rect.y + 2.5f, Title.m_Rect.w, Title.m_Rect.h};
	QmRenderTitleText(*pText, Title.m_TextContainerIndex, Shifted, Title.m_TextVisualBounds, Title.m_Appearance, 0.5f);
	ASSERT_EQ(Graphics().m_vTextSubmissions.size(), 1u);
	const auto &Submitted = Graphics().m_vTextSubmissions.front();
	const vec2 PixelScale = Graphics().ScreenPixelScale();
	EXPECT_NEAR(Title.m_TextVisualBounds.x + Title.m_TextVisualBounds.w * 0.5f - Submitted.m_Screen.x, Shifted.x + Shifted.w * 0.5f, 0.5f / PixelScale.x + 0.0001f);
	EXPECT_NEAR(Title.m_TextVisualBounds.y + Title.m_TextVisualBounds.h * 0.5f - Submitted.m_Screen.y, Shifted.y + Shifted.h * 0.5f, 0.5f / PixelScale.y + 0.0001f);
	EXPECT_FLOAT_EQ(Submitted.m_TextColor.a, 0.2f);
	EXPECT_FLOAT_EQ(Submitted.m_OutlineColor.a, 0.1f);
	Title.DeleteText(pText);
}

TEST_F(QmTitleBadgeText, RealGlyphBoundsStayOutsideTheCelestialStageAtEveryNameplateScale)
{
	auto &TextRender = *m_Ui.TextRender();
	const float HalfPixel = 0.5f / Graphics().ScreenPixelScale().x;
	for(int Scale : {50, 100, 200})
	{
		const float Height = QmNameplateTitleHeight(30.0f, Scale);
		const float Font = QmTitleBadgeLabelFontSize(Height);
		for(const char *pLabel : {"A", "A猫g", "星月地球晨星黑洞"})
		{
			for(bool ShowLogo : {false, true})
			{
				SCOPED_TRACE(pLabel);
				const auto Measured = QmMeasureTitleText(TextRender, pLabel, Font);
				const vec2 Size = QmTitleBadgeSize(Measured.w, Font, ShowLogo);
				SQmTitleBadgePlacement Badge;
				Badge.m_Rect = {17.15f, 21.35f, Size.x, Size.y};
				Badge.m_Appearance.m_ShowLogo = ShowLogo;
				Badge.UpdateText(TextRender, pLabel, true, 1.0);
				ASSERT_TRUE(Badge.m_TextContainerIndex.Valid());
				Graphics().m_vTextSubmissions.clear();
				QmRenderTitleText(TextRender, Badge.m_TextContainerIndex, Badge.m_Rect, Badge.m_TextVisualBounds, Badge.m_Appearance, 1.0f);
				ASSERT_EQ(Graphics().m_vTextSubmissions.size(), 1u);
				const float Left = Badge.m_TextVisualBounds.x - Graphics().m_vTextSubmissions[0].m_Screen.x;
				EXPECT_GE(Left + HalfPixel + 0.0001f, Badge.m_Rect.x + QmTitleBadgeLeftPad(ShowLogo) * Height / 24.0f);
				EXPECT_LE(Left + Badge.m_TextVisualBounds.w, Badge.m_Rect.x + Size.x - 27.5f * Height / 24.0f + HalfPixel + 0.0001f);
				Badge.DeleteText(&TextRender);
			}
		}
	}
}

TEST_F(QmTitleBadgeText, ZeroAppearanceOpacityAndZeroViewerAlphaSkipTextSubmission)
{
	auto &TextRender = *m_Ui.TextRender();
	SQmTitleBadgePlacement Badge;
	Badge.m_Rect = {10.0f, 20.0f, 100.0f, 24.0f};
	Badge.UpdateText(TextRender, "Moon", false, 1.0);
	ASSERT_TRUE(Badge.m_TextContainerIndex.Valid());
	Graphics().m_vTextSubmissions.clear();
	QmRenderTitleText(TextRender, Badge.m_TextContainerIndex, Badge.m_Rect, Badge.m_TextVisualBounds, Badge.m_Appearance, 0.0f);
	Badge.m_Appearance.m_Opacity = 0;
	QmRenderTitleText(TextRender, Badge.m_TextContainerIndex, Badge.m_Rect, Badge.m_TextVisualBounds, Badge.m_Appearance, 1.0f);
	EXPECT_TRUE(Graphics().m_vTextSubmissions.empty());
	Badge.DeleteText(&TextRender);
}

TEST_F(QmTitleBadgeText, OpenBackdropsProtectTheTextAndHorizonLiftsItAboveTheTrack)
{
	auto &TextRender = *m_Ui.TextRender();
	SQmTitleBadgePlacement Badge;
	Badge.m_Rect = {10.0f, 20.0f, 100.0f, 24.0f};
	Badge.m_Appearance.m_Opacity = 50;
	for(const auto Shape : {EQmTitleBackdropShape::PILL, EQmTitleBackdropShape::AURA, EQmTitleBackdropShape::HORIZON})
	{
		Badge.m_Appearance.m_BackdropShape = Shape;
		Badge.UpdateText(TextRender, "星轨", false, 1.0);
		Graphics().m_vTextSubmissions.clear();
		QmRenderTitleText(TextRender, Badge.m_TextContainerIndex, Badge.m_Rect, Badge.m_TextVisualBounds, Badge.m_Appearance, 0.5f);
		ASSERT_EQ(Graphics().m_vTextSubmissions.size(), 1u);
		const auto &Submission = Graphics().m_vTextSubmissions[0];
		EXPECT_FLOAT_EQ(Submission.m_TextColor.a, 0.25f);
		EXPECT_FLOAT_EQ(Submission.m_OutlineColor.a, Shape == EQmTitleBackdropShape::PILL ? 0.0f : 0.62f * 0.25f);
		const float CenterY = Badge.m_TextVisualBounds.y + Badge.m_TextVisualBounds.h * 0.5f - Submission.m_Screen.y;
		EXPECT_NEAR(CenterY, Shape == EQmTitleBackdropShape::HORIZON ? 31.0f : 32.0f, 0.5f / Graphics().ScreenPixelScale().y + 0.0001f);
	}
	Badge.DeleteText(&TextRender);
}
