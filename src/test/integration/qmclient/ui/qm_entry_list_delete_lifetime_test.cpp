// 条目列表删除确认的生命周期：deque 在尾部缩容后再增长会复用同一批
// CButtonContainer 地址，旧行的待确认不能借地址复用落到新行上。
#include <engine/keys.h>

#include <game/client/QmUi/QmEntryListEditor.h>
#include <game/client/QmUi/UiTokens.h>

#include <test/support/qm_real_ui_fixture.h>
#include <test/support/qm_ui_test_client.h>
#include <test/support/qm_ui_test_input.h>

#include <array>
#include <vector>

namespace
{
	class QmEntryListDeleteLifetime : public qm_ui_test::CRealUiFixture
	{
	protected:
		qm_ui_test::CTestInput m_Input;
		qm_ui_test::CTestUiClient m_Client;
		qm_entry_list_editor::SState m_State;
		qm_entry_list_editor::SMetrics m_Metrics;
		std::array<CUIRect, 4> m_aContentRects{};
		const CUIRect m_Rect{60.0f, 60.0f, 320.0f, 240.0f};

		IInput *UiInput() override { return &m_Input; }
		IClient *UiClient() override { return &m_Client; }

		void SetUp() override
		{
			CRealUiFixture::SetUp();
			if(HasFatalFailure())
				return;
			m_Metrics.m_UiScale = 1.0f;
			m_Metrics.m_HeaderHeight = 26.0f;
			m_Metrics.m_RowHeight = 44.0f;
			m_Metrics.m_BodySize = 15.0f;
			m_Metrics.m_SmallSize = 12.0f;
			m_Metrics.m_HeaderGap = 6.0f;
			g_Config.m_QmUiMotionLevel = 0;
		}

		// 行渲染器拿到的是去掉行尾动作后的内容框；由它反推行尾垃圾桶的
		// 真实命中矩形，避免测试复制列表的行距与排列算法。
		CUIRect DeleteHitRect(int Index) const
		{
			const CUIRect &Content = m_aContentRects[Index];
			const float RemoveSize = ui_token::list::TrailingActionSize(m_Metrics.m_BodySize);
			const float RemoveGap = ui_token::spacing::XS * m_Metrics.m_UiScale;
			return {Content.x + Content.w + RemoveGap, Content.y, RemoveSize, Content.h};
		}

		qm_entry_list_editor::SResult Draw(const std::vector<const char *> &vNames, bool RenderPopups)
		{
			std::vector<qm_entry_list_editor::SItem> vItems;
			vItems.reserve(vNames.size());
			for(const char *pName : vNames)
			{
				qm_entry_list_editor::SItem Item;
				Item.m_pTitle = pName;
				vItems.push_back(Item);
			}
			qm_entry_list_editor::SOptions Options;
			Options.m_AlwaysShowDelete = true;
			Options.m_RowRenderer = [this](const IUiContext &, const CUIRect &Content, const qm_entry_list_editor::SItem &, int Index, bool) {
				if(Index >= 0 && Index < (int)m_aContentRects.size())
					m_aContentRects[Index] = Content;
			};
			UiGraphics()->m_vRoundedSubmissions.clear();
			const qm_entry_list_editor::SResult Result = qm_entry_list_editor::Do(ui_widget::ControlContext(&m_Ui),
				m_State, m_Rect, m_Metrics, "Rules", vItems, -1, true, Options);
			if(RenderPopups)
				m_Ui.RenderPopupMenus();
			return Result;
		}

		qm_entry_list_editor::SResult Advance(vec2 Cursor, bool Pressed, const std::vector<const char *> &vNames,
			bool RenderPopups = true)
		{
			const vec2 Pixels = Cursor * vec2(UiGraphics()->WindowWidth(), UiGraphics()->WindowHeight()) / m_Ui.Screen()->Size();
			const vec2 Delta = Pixels - m_Ui.UpdatedMousePos();
			m_Ui.OnCursorMove(Delta.x, Delta.y);
			m_Input.m_HeldKey = Pressed ? KEY_MOUSE_1 : 0;
			m_Client.AdvanceFrame();
			m_Ui.Update();
			return Draw(vNames, RenderPopups);
		}

		// 弹窗最后提交的圆角面就是确认按钮；不在测试里重算弹窗排版。
		vec2 ConfirmButtonCenter()
		{
			const auto &vSurfaces = UiGraphics()->m_vRoundedSubmissions;
			EXPECT_FALSE(vSurfaces.empty());
			if(vSurfaces.empty())
				return vec2(0.0f, 0.0f);
			const vec4 &Rect = vSurfaces.back().m_Rect;
			return vec2(Rect.x + Rect.z * 0.5f, Rect.y + Rect.w * 0.5f);
		}

		void OpenDeleteConfirm(int Index, const std::vector<const char *> &vNames)
		{
			Advance(vec2(0.0f, 0.0f), false, vNames);
			const vec2 Trash = DeleteHitRect(Index).Center();
			Advance(Trash, false, vNames);
			Advance(Trash, true, vNames);
			Advance(Trash, false, vNames);
		}
	};
} // namespace

TEST_F(QmEntryListDeleteLifetime, ConfirmDeletesTheRowThatOpenedIt)
{
	const std::vector<const char *> vNames{"Alpha", "Beta"};
	OpenDeleteConfirm(1, vNames);
	ASSERT_TRUE(m_Ui.IsPopupOpen());
	const vec2 Confirm = ConfirmButtonCenter();

	Advance(Confirm, false, vNames);
	Advance(Confirm, true, vNames);
	Advance(Confirm, false, vNames);
	// 确认在弹层渲染趟写入，删除结果在下一趟输入绘制才交回调用点。
	const qm_entry_list_editor::SResult Result = Advance(vec2(0.0f, 0.0f), false, vNames);
	EXPECT_EQ(Result.m_Delete, 1);
	EXPECT_FALSE(m_Ui.IsPopupOpen());
}

TEST_F(QmEntryListDeleteLifetime, RegrowAfterShrinkDoesNotInheritPendingConfirm)
{
	const std::vector<const char *> vTwo{"Alpha", "Beta"};
	const std::vector<const char *> vOne{"Alpha"};
	OpenDeleteConfirm(1, vTwo);
	ASSERT_TRUE(m_Ui.IsPopupOpen());
	const vec2 OldConfirm = ConfirmButtonCenter();
	const void *pOldDeleteId = &m_State.m_vDeleteButtons[1];

	// 缩容一帧：旧行不再渲染，弹层来源失效并在同一帧关闭、写入取消态。
	Advance(vec2(0.0f, 0.0f), false, vOne);
	ASSERT_EQ(m_State.m_vDeleteButtons.size(), 1u);
	EXPECT_FALSE(m_Ui.IsPopupOpen());

	// 增长回两行：deque 尾部地址被复用，但旧 pending 必须先被取消态清掉。
	Advance(vec2(0.0f, 0.0f), false, vTwo);
	ASSERT_EQ(m_State.m_vDeleteButtons.size(), 2u);
	EXPECT_EQ(&m_State.m_vDeleteButtons[1], pOldDeleteId);
	EXPECT_FALSE(m_Ui.IsPopupOpen());

	// 点旧确认按钮的位置：最多只会打开新行的确认气泡，不会直接删除任何行。
	Advance(OldConfirm, false, vTwo);
	Advance(OldConfirm, true, vTwo);
	EXPECT_EQ(Advance(OldConfirm, false, vTwo).m_Delete, -1);
	EXPECT_EQ(Advance(vec2(0.0f, 0.0f), false, vTwo).m_Delete, -1);
}
