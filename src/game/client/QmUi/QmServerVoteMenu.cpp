#include "QmTree.h"
#include "QmVoteMenu.h"
#include "UiButtons.h"
#include "UiForms.h"
#include "UiSurface.h"

#include <engine/client.h>
#include <engine/keys.h>
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/components/menus.h>
#include <game/client/components/voting.h>
#include <game/client/gameclient.h>
#include <game/client/ui_listbox.h>
#include <game/localization.h>

#include <algorithm>

void CMenus::RenderServerVoteList(CUIRect MainView)
{
	auto &List = m_QmVoteMenu.m_ServerList;
	auto &SearchInput = m_QmVoteMenu.m_ServerSearch;
	auto &Voting = GameClient()->m_Voting;
	const auto BatchStatus = Voting.OptionBatchStatus();
	const bool Receiving = BatchStatus == CQmVoteOptionBatch::EStatus::RECEIVING;
	const char *pStatus = nullptr;
	if(Receiving)
		pStatus = Localize("Loading…");
	else if(BatchStatus == CQmVoteOptionBatch::EStatus::INCOMPLETE)
		pStatus = Localize("Failed to load");

	const ColorRGBA PanelColor = MenuPanelColor();
	AddMenuHitRegion(MainView);
	MainView.Draw(PanelColor, IGraphics::CORNER_ALL, 10.0f);
	CUiScopedSurfaceText SurfaceText(TextRender(), PanelColor);
	MainView.Margin(12.0f, &MainView);
	CUIRect Search, Bottom;
	MainView.HSplitTop(28.0f, &Search, &MainView);
	MainView.HSplitTop(8.0f, nullptr, &MainView);
	MainView.HSplitBottom(28.0f, &MainView, &Bottom);
	MainView.HSplitBottom(8.0f, &MainView, nullptr);

	IUiContext Ctx = ui_widget::ControlContext(Ui());
	Ctx.m_pTree = &GameClient()->UiRuntimeV2()->Tree();
	Ctx.m_FrameDt = GameClient()->UiRuntimeV2()->FrameDt();
	Ctx.m_ScopeHash = MakeUiScopeHash("qm_server_vote_search");
	ui_widget::SInputFieldOptions InputOptions;
	InputOptions.m_Mode = ui_widget::EInputFieldMode::SEARCH;
	InputOptions.m_Clearable = true;
	InputOptions.m_FontSize = 13.0f;
	InputOptions.m_pPlaceholder = Localize("Search");
	InputOptions.m_SearchHotkeyEnabled = !Ui()->IsPopupOpen() && !GameClient()->m_GameConsole.IsActive();
	if(m_ControlPageOpening)
	{
		m_ControlPageOpening = false;
		Ui()->SetActiveItem(&SearchInput);
		SearchInput.SelectAll();
	}
	const bool Searching = ui_widget::InputField(Ctx, &SearchInput, Search, InputOptions).m_Changed;
	if(List.NeedsUpdate(Voting.OptionsRevision(), SearchInput.GetString()))
	{
		// 行文本由列表持有，重建前释放旧行的交互 ID，保留输入框焦点。
		for(const auto &Description : List.Options())
		{
			if(Ui()->HotItem() == &Description)
				Ui()->SetHotItem(nullptr);
			if(Ui()->ActiveItem() == &Description)
				Ui()->SetActiveItem(nullptr);
		}
		// 候选准备失败时本帧不绘制或提交旧选项，下帧继续重试。
		if(!List.Update(Voting.FirstOption(), Voting.OptionsRevision(), SearchInput.GetString()))
			return;
	}

	auto Label = [&](CUIRect Rect, const char *pText, int Align = TEXTALIGN_ML) {
		SLabelProperties Props;
		Props.m_DisallowNewline = true;
		Props.m_MaxWidth = Rect.w;
		Props.m_StopAtEnd = true;
		Props.m_EllipsisAtEnd = true;
		Ui()->DoLabel(&Rect, pText, 13.0f, Align, Props);
	};
	static CListBox s_Options;
	// 选中/悬浮走 CListBox 的统一默认（主题选中色 / 列表 token），行距半档，
	// 圆角按行高推导成胶囊；不再用本页 Ink 另调一套。
	s_Options.DoAutoSpacing(ui_token::list::ROW_SPACING);
	s_Options.SetActive(!Ui()->IsPopupOpen() && !SearchInput.IsActive() && !m_CallvoteReasonInput.IsActive());
	if(Searching)
		s_Options.ScrollToSelected();
	s_Options.DoStart(24.0f, (int)List.Visible().size(), 1, 3, List.SelectedRow(), &MainView, false);
	for(const int Index : List.Visible())
	{
		const auto &Description = List.Options()[Index];
		const CListboxItem Item = s_Options.DoNextItem(&Description, false, ui_token::list::RowRadius(s_Options.RowHeight()));
		if(!Item.m_Visible)
			continue;
		auto Blur = Item.SuppressGaussianBlur();
		// 行内容跟着内容区左右内退，不再手写 VMargin 补偿。
		CUIRect Text = Item.m_ContentRect;
		Label(Text, Description.c_str());
		GameClient()->m_Tooltips.DoToolTip(&Description, &Text, Description.c_str());
	}
	List.Select(s_Options.DoEnd());
	const bool Activated = s_Options.WasItemActivated();
	if(List.Visible().empty())
		Label(MainView, pStatus != nullptr ? pStatus : Localize("No results"), TEXTALIGN_MC);

	CUIRect CallButton, ForceButton, Reason;
	Bottom.VSplitRight(std::min(112.0f, Bottom.w * 0.3f), &Bottom, &CallButton);
	Bottom.VSplitRight(8.0f, &Bottom, nullptr);
	const bool CanForce = Client()->RconAuthed();
	if(CanForce)
	{
		Bottom.VSplitRight(std::min(112.0f, Bottom.w * 0.4f), &Bottom, &ForceButton);
		Bottom.VSplitRight(8.0f, &Bottom, nullptr);
	}
	Bottom.VSplitRight(std::min(240.0f, Bottom.w * 0.6f), &Bottom, &Reason);
	Bottom.VSplitRight(8.0f, &Bottom, nullptr);
	InputOptions = {};
	InputOptions.m_pPlaceholder = Localize("Reason (optional)");
	InputOptions.m_FontSize = 12.0f;
	InputOptions.m_Clearable = true;
	Ctx.m_ScopeHash = MakeUiScopeHash("qm_server_vote_reason");
	if(Input()->KeyPress(KEY_R) && Input()->ModifierIsPressed())
	{
		Ui()->SetActiveItem(&m_CallvoteReasonInput);
		m_CallvoteReasonInput.SelectAll();
	}
	ui_widget::InputField(Ctx, &m_CallvoteReasonInput, Reason, InputOptions);
	const int Option = List.SelectedOption(Voting.OptionsRevision());
	const bool CanCall = Option >= 0 && !Receiving;
	if(pStatus != nullptr && !List.Visible().empty())
		Label(Bottom, pStatus);
	else if(Option >= 0)
		Label(Bottom, List.Options()[Option].c_str());
	static CButtonContainer s_Call, s_Force;
	const bool Force = CanForce && ui_widget::SecondaryButton(Ctx, &s_Force, Localize("Force vote"), ForceButton, !CanCall);
	const bool Call = ui_widget::PrimaryButton(Ctx, &s_Call, Localize("Call vote"), CallButton, !CanCall);
	// 模式服可用 option 打开子菜单，由服务器决定当前是否允许执行。
	if(CanCall && (Call || Activated || Force))
	{
		Voting.ClearUnfinishedMapVoteChain();
		Voting.CallvoteOption(Option, m_CallvoteReasonInput.GetString(), Force);
		m_CallvoteReasonInput.Clear();
		if(g_Config.m_UiCloseWindowAfterChangingSetting)
			SetActive(false);
	}
}
