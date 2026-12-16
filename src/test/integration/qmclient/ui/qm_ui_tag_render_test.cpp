#include <game/client/QmUi/QmTextSwap.h>
#include <game/client/QmUi/UiTag.h>

#include <test/support/qm_real_ui_fixture.h>

#include <cmath>

using QmUiTagRender = qm_ui_test::CRealUiFixture;

TEST_F(QmUiTagRender, FailedLabelUploadKeepsThePillAndRestoresTextColor)
{
	ITextRender &Text = *m_Ui.TextRender();
	const ColorRGBA CallerColor(0.2f, 0.3f, 0.4f, 0.5f);
	Text.TextColor(CallerColor);
	const CUIRect Tag{20.0f, 40.0f, 120.0f, 20.0f};
	const auto DrawTag = [&] {
		ui_tag::DrawInRect(&m_Ui, Tag, "Follow", ui_tag::EColorMode::FIXED, {0.1f, 0.2f, 0.6f, 0.8f});
	};
	const size_t Fills = Graphics().m_vRoundedSubmissions.size();
	const size_t Labels = Graphics().m_vTextSubmissions.size();
	const size_t Buffers = Graphics().m_Buffers.size();
	Graphics().m_FailBufferContainerCreate = true;

	EXPECT_NO_THROW(DrawTag());
	ASSERT_FALSE(Graphics().m_FailBufferContainerCreate);
	EXPECT_EQ(Graphics().m_vRoundedSubmissions.size(), Fills + 1);
	EXPECT_EQ(Graphics().m_vTextSubmissions.size(), Labels);
	EXPECT_EQ(Text.GetTextColor(), CallerColor);
	Text.QmTextFrameEnd();
	EXPECT_EQ(Graphics().m_Buffers.size(), Buffers);

	ASSERT_NO_THROW(DrawTag());
	EXPECT_GT(Graphics().m_vTextSubmissions.size(), Labels);
	EXPECT_EQ(Text.GetTextColor(), CallerColor);
}

TEST_F(QmUiTagRender, SwapRollsLabelsWithinMorphingCapsule)
{
	ITextRender &Text = *m_Ui.TextRender();
	const CUIRect Slot{20.0f, 40.0f, 160.0f, 24.0f};
	const float FromWidth = ui_tag::MeasureWidth(&Text, "Network", 1.0f);
	const float ToWidth = ui_tag::MeasureWidth(&Text, "Downloaded", 1.0f);
	ASSERT_NE(FromWidth, ToWidth);

	qm_text_swap::SBinding Binding;
	Binding.m_pFromText = "Network";
	Binding.m_pToText = "Downloaded";
	Binding.m_Progress = 0.5f;
	Binding.m_Active = true;
	const ColorRGBA FromColor(0.35f, 0.45f, 0.56f, 0.80f);
	const ColorRGBA ToColor(0.18f, 0.62f, 0.32f, 0.60f);
	Graphics().m_vRoundedSubmissions.clear();
	Graphics().m_vTextSubmissions.clear();
	{
		CUiScopedControlAlphaScale Fade(&m_Ui, 0.5f);
		ui_tag::DrawSwapInRect(&m_Ui, Slot, Binding, ui_tag::EColorMode::FIXED, FromColor, ToColor);
	}

	ASSERT_EQ(Graphics().m_vRoundedSubmissions.size(), 1u);
	const auto &Pill = Graphics().m_vRoundedSubmissions.back();
	// 胶囊右缘钉在槽位右缘，宽度取新旧词宽的中间值（而不是直接跳到目标宽度）。
	const float ExpectedWidth = FromWidth + (ToWidth - FromWidth) * 0.5f;
	EXPECT_NEAR(Pill.m_Rect.z, ExpectedWidth, 1.0f);
	EXPECT_NEAR(Pill.m_Rect.x + Pill.m_Rect.z, Slot.x + Slot.w, 1.0f);
	EXPECT_NEAR(Pill.m_Rect.w, ui_tag::HEIGHT, 1.0f);
	// 底色按进度混合并只乘一次父层透明度。
	EXPECT_NEAR(Pill.m_FillColor.x, (0.35f + 0.18f) * 0.5f, 0.001f);
	EXPECT_NEAR(Pill.m_FillColor.y, (0.45f + 0.62f) * 0.5f, 0.001f);
	EXPECT_NEAR(Pill.m_FillColor.z, (0.56f + 0.32f) * 0.5f, 0.001f);
	EXPECT_NEAR(Pill.m_FillColor.w, (0.80f + 0.60f) * 0.5f * 0.5f, 0.001f);
	// 旧词与新词都在胶囊裁剪内各提交一次：不是单层淡入淡出。
	ASSERT_EQ(Graphics().m_vTextSubmissions.size(), 2u);
	const auto &Clip = Graphics().m_vTextSubmissions.front().m_Clip;
	EXPECT_GT(Clip.m_W, 0);
	EXPECT_GT(Clip.m_H, 0);
	EXPECT_GT(Clip.m_X, 0);
	EXPECT_GT(Clip.m_Y, 0);
	// 旧词与新词共用同一个胶囊裁剪区（只裁到这一颗标签，不是整卡或整屏）。
	EXPECT_EQ(Clip.m_X, Graphics().m_vTextSubmissions[1].m_Clip.m_X);
	EXPECT_EQ(Clip.m_Y, Graphics().m_vTextSubmissions[1].m_Clip.m_Y);
	EXPECT_EQ(Clip.m_W, Graphics().m_vTextSubmissions[1].m_Clip.m_W);
	EXPECT_EQ(Clip.m_H, Graphics().m_vTextSubmissions[1].m_Clip.m_H);
	EXPECT_LT(Clip.m_W, 150);
	// DrawSwap 的裁剪必须自行收尾。
	EXPECT_FALSE(Graphics().m_Clipped);
	EXPECT_TRUE(Graphics().m_vClipStack.empty());
}

TEST_F(QmUiTagRender, ControlAlphaScaleAppliesToPillAndTextOnce)
{
	ITextRender &Text = *m_Ui.TextRender();
	const ColorRGBA CallerColor(0.2f, 0.3f, 0.4f, 0.5f);
	Text.TextColor(CallerColor);
	const CUIRect Tag{20.0f, 40.0f, 120.0f, 20.0f};
	Graphics().m_vRoundedSubmissions.clear();
	Graphics().m_vTextSubmissions.clear();
	// 立即路径把文字颜色烘进字形顶点；非缓冲后端把最终填充色逐字提交给设备，
	// 可以直接验证父层透明度只乘了一次。
	Graphics().m_TextBuffering = false;
	Graphics().m_vQuadVertexColors.clear();

	{
		CUiScopedControlAlphaScale Fade(&m_Ui, 0.5f);
		ui_tag::DrawInRect(&m_Ui, Tag, "Follow", ui_tag::EColorMode::FIXED, {0.1f, 0.2f, 0.6f, 0.8f});
	}

	ASSERT_EQ(Graphics().m_vRoundedSubmissions.size(), 1u);
	EXPECT_FLOAT_EQ(Graphics().m_vRoundedSubmissions.back().m_FillColor.w, 0.4f);
	ASSERT_FALSE(Graphics().m_vQuadVertexColors.empty());
	const ColorRGBA ExpectedText = ResolveConfiguredTextColor().WithMultipliedAlpha(0.5f);
	for(const auto &Vertex : Graphics().m_vQuadVertexColors)
	{
		EXPECT_NEAR(Vertex.m_a / 255.0f, ExpectedText.a, 1.0f / 255.0f);
	}
	EXPECT_FLOAT_EQ(m_Ui.ControlAlphaScale(), 1.0f);
	EXPECT_EQ(Text.GetTextColor(), CallerColor);
	Text.QmTextFrameEnd();
}
