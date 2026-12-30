#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsRow.h>
#include <game/client/QmUi/SettingsRowReveal.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/components/chat.h>
#include <game/client/components/menus.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

#include <SDL3/SDL_dialog.h>

#include <algorithm>
#include <memory>
#include <mutex>
#include <string>

namespace
{
	struct SWordFileDialogResult
	{
		std::mutex m_Mutex;
		bool m_Done = false;
		bool m_Failed = false;
		std::string m_Path;
	};

	using SWordFileDialogHandle = std::shared_ptr<SWordFileDialogResult>;

	void WordFileDialogCallback(void *pData, const char *const *ppFiles, int)
	{
		std::unique_ptr<SWordFileDialogHandle> pLifetime(static_cast<SWordFileDialogHandle *>(pData));
		auto &Result = **pLifetime;
		const std::lock_guard<std::mutex> Lock(Result.m_Mutex);
		Result.m_Failed = ppFiles == nullptr;
		try
		{
			if(ppFiles != nullptr && ppFiles[0] != nullptr)
				Result.m_Path = ppFiles[0];
		}
		catch(...)
		{
			Result.m_Failed = true;
		}
		Result.m_Done = true;
	}

	SWordFileDialogHandle gs_aWordFileDialogs[2];

	void OpenWordFileDialog(const int Index)
	{
		if(Index < 0 || Index >= 2 || gs_aWordFileDialogs[Index])
			return;
		try
		{
			auto pResult = std::make_shared<SWordFileDialogResult>();
			gs_aWordFileDialogs[Index] = pResult;
			const SDL_DialogFileFilter aFilters[] = {
				{Localize("Text files"), "txt;log;csv;md"},
				{Localize("All files"), "*"},
			};
			SDL_ShowOpenFileDialog(WordFileDialogCallback, new SWordFileDialogHandle(pResult), nullptr, aFilters, 2, nullptr, false);
		}
		catch(...)
		{
			gs_aWordFileDialogs[Index].reset();
		}
	}
} // namespace

void CMenus::RenderQmWordFilterFileContent(CUIRect &Content, bool Streamer, float LineHeight, float BodySize)
{
	CSettingsContentLayoutFlow Flow(Content);
	const auto &Metrics = CurrentSettingsContentMetrics();
	// 计数与状态说明行取小字档；测量与绘制共用同一个字号变量，不再借正文字号。
	const float SmallSize = Metrics.m_SmallSize;
	static CLineInputBuffered<1024> s_aPathInputs[2];
	static CButtonContainer s_aBrowseButtons[2];
	static CButtonContainer s_aReloadButtons[2];
	static int s_aLabelTooltipIds[2];
	static int s_aInputTooltipIds[2];
	const int Index = Streamer ? 1 : 0;
	auto &Input = s_aPathInputs[Index];
	char *pPath = Streamer ? g_Config.m_QmStreamerWordsFile : g_Config.m_QmBlockWordsFile;
	if(Flow.Input() && !Ui()->RenderOnly() && !Input.IsActive() && str_comp(Input.GetString(), pPath) != 0)
		Input.Set(pPath);

	// 系统文件选择器是异步回调；只在输入趟取回结果并立即加载词表，不在回调线程碰配置。
	if(Flow.Input() && !Ui()->RenderOnly())
	{
		if(auto pDialog = gs_aWordFileDialogs[Index])
		{
			bool Done = false;
			bool Failed = false;
			std::string Selected;
			{
				const std::lock_guard<std::mutex> Lock(pDialog->m_Mutex);
				Done = pDialog->m_Done;
				Failed = pDialog->m_Failed;
				if(Done)
					Selected = pDialog->m_Path;
			}
			if(Done)
			{
				gs_aWordFileDialogs[Index].reset();
				if(!Failed && !Selected.empty())
				{
					str_copy(pPath, Selected.c_str(), Streamer ? sizeof(g_Config.m_QmStreamerWordsFile) : sizeof(g_Config.m_QmBlockWordsFile));
					Input.Set(pPath);
					GameClient()->m_Chat.ReloadWordFilterFile(Streamer, false);
				}
			}
		}
	}

	// 「词表文件」标签、路径输入框、文件选择与重新加载按钮同一行：
	// 输入框吃掉余宽，两个图标按钮贴右端；词表格式说明放在悬浮提示里。
	const qm_settings_row::CSettingsRow FileRow(Flow, "word-filter-file-label", LineHeight);
	if(FileRow)
	{
		CUIRect Row = FileRow.Get();
		CUIRect LabelColumn, ControlColumn;
		SplitSettingsControlRow(Row, Metrics, &LabelColumn, &ControlColumn);
		Ui()->DoLabel(&LabelColumn, Localize("Word list file"), BodySize, TEXTALIGN_ML);
		const float Gap = ui_token::spacing::XS * Metrics.m_UiScale;
		const float ButtonSide = std::min({ControlColumn.h, Metrics.m_ButtonHeight, std::max(0.0f, (ControlColumn.w - 2.0f * Gap) / 3.0f)});
		CUIRect InputRect{ControlColumn.x, ControlColumn.y, std::max(0.0f, ControlColumn.w - 2.0f * ButtonSide - 2.0f * Gap), ControlColumn.h};
		const float ButtonY = ControlColumn.y + (ControlColumn.h - ButtonSide) * 0.5f;
		CUIRect BrowseRect{InputRect.x + InputRect.w + Gap, ButtonY, ButtonSide, ButtonSide};
		CUIRect ReloadRect{BrowseRect.x + ButtonSide + Gap, ButtonY, ButtonSide, ButtonSide};
		IUiContext Context = SettingsUiContext(Streamer ? "streamer_word_file" : "chat_word_file", Metrics.m_UiScale);
		const char *pHint = Localize("UTF-8 text, one word per line (max 2 MiB).");
		GameClient()->m_Tooltips.DoToolTip(&s_aLabelTooltipIds[Index], &LabelColumn, pHint);
		GameClient()->m_Tooltips.DoToolTip(&s_aInputTooltipIds[Index], &InputRect, pHint);
		const char *pPlaceholder = Localize("Word list file path (.txt/.log/.csv/.md)");
		if(ui_widget::InputField(Context, &Input, InputRect, pPlaceholder, BodySize, nullptr, true) && Flow.Input() && !Ui()->RenderOnly())
		{
			str_copy(pPath, Input.GetString(), Streamer ? sizeof(g_Config.m_QmStreamerWordsFile) : sizeof(g_Config.m_QmBlockWordsFile));
			GameClient()->m_Chat.ReloadWordFilterFile(Streamer, false);
		}
		if(Ui()->DoButton_QmIcon(&s_aBrowseButtons[Index], EQmIcon::FOLDER_OPEN, FontIcons::FONT_ICON_FOLDER_OPEN, 0, &BrowseRect, BUTTONFLAG_LEFT) != 0 && Flow.Input() && !Ui()->RenderOnly())
			OpenWordFileDialog(Index);
		GameClient()->m_Tooltips.DoToolTip(&s_aBrowseButtons[Index], &BrowseRect, Localize("Select word list file"));
		if(Ui()->DoButton_QmIcon(&s_aReloadButtons[Index], EQmIcon::ARROW_ROTATE_RIGHT, FontIcons::FONT_ICON_ARROW_ROTATE_RIGHT, 0, &ReloadRect, BUTTONFLAG_LEFT) != 0 && Flow.Input() && !Ui()->RenderOnly())
			GameClient()->m_Chat.ReloadWordFilterFile(Streamer);
		GameClient()->m_Tooltips.DoToolTip(&s_aReloadButtons[Index], &ReloadRect, Localize("Reload"));
	}

	const auto &File = GameClient()->m_Chat.WordFilterFile(Streamer);
	const bool ShowCount = pPath[0] != '\0' && File.Error().empty();
	const bool ShowStatus = !File.Error().empty();
	// 小字说明行走带显隐动画的行级组件：出现/消失时由 reveal 驱动行高与透明度，
	// 消失过程中保留上一份文本，不与相邻行瞬切。
	static qm_settings_row::SFadeText s_aCountFade[2];
	static qm_settings_row::SFadeText s_aStatusFade[2];
	char aCount[128] = "";
	if(ShowCount)
		str_format(aCount, sizeof(aCount), Localize("%d words loaded"), static_cast<int>(File.Words().size()));
	qm_settings_row::RevealNoteRow(Flow, this, "word-filter-file-count", ShowCount, aCount, s_aCountFade[Index], 0.0f, SmallSize, [this](const char *pText, float Width, float FontSize) { return TextRender()->TextBoundingBox(FontSize, pText, -1, Width).m_H + FontSize * 0.25f; }, [this, &Metrics](const CUIRect &TextRect, const char *pText) {
			SLabelProperties Props;
			Props.m_MaxWidth = TextRect.w;
			QmDrawSettingsSecondaryLabel(*Ui(), *TextRender(), TextRect, pText, Metrics.m_SmallSize, TEXTALIGN_ML, Props); }, LineHeight);
	const char *pStatus = ShowStatus ? Localize(File.Error().c_str()) : "";
	qm_settings_row::RevealNoteRow(Flow, this, "word-filter-file-status", ShowStatus, pStatus, s_aStatusFade[Index], 0.0f, SmallSize, [this](const char *pText, float Width, float Size) { return TextRender()->TextBoundingBox(Size, pText, -1, Width).m_H; }, [this, SmallSize](const CUIRect &Rect, const char *pText) { Ui()->DoLabel(&Rect, pText, SmallSize, TEXTALIGN_ML, {.m_MaxWidth = Rect.w}); }, LineHeight);
}
