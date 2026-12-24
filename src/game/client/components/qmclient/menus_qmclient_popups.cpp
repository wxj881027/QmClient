#include <base/log.h>
#include <base/math.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/graphics.h>
#include <engine/http.h>
#include <engine/shared/config.h>
#include <engine/shared/localization.h>
#include <engine/shared/qm_storage_layout.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <game/client/QmUi/QmCardRegistry.h>
#include <game/client/QmUi/QmIslandNotice.h>
#include <game/client/QmUi/QmIslandSurface.h>
#include <game/client/QmUi/SecondaryPanel.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiSurfaceText.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/qm_markdown.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/client/ui_scrollregion.h>
#include <game/localization.h>
#include <game/version.h>

#include <algorithm>
#include <iterator>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

void CMenus::RenderSponsorNudge(CUIRect Screen)
{
	CGameClient *pGameClient = GameClient();
	// 两种触发共用同一套灵动岛表现：启动提醒，以及关掉提醒后的那句问话。
	const bool Visible = pGameClient->SponsorNudgeVisible() || pGameClient->SponsorNudgeFarewellActive();
	// 出场动画收完之前必须继续画，否则「收缩成黑球再上滑」会退化成瞬间消失。
	if(!qm_island::NeedsRender(m_QmSponsorNudgeNotice, Visible))
	{
		qm_island::Reset(m_QmSponsorNudgeNotice);
		return;
	}
	const float DeltaSeconds = GameClient()->UiRuntimeV2()->FrameDt();
	const float UiScale = QmUiScaleFactor(g_Config.m_QmUiScale);
	// 顶部居中；主体高度取 HUD 动态岛同一档设计高度的量级，保证「一眼是灵动岛」。
	// 倒计时环整条都在主体外轮廓外侧，所以外边距还要留出环的宽度。
	const float BodyH = 26.0f * UiScale;
	const qm_island::SNoticeLayout Layout = qm_island::ResolveLayout(
		Screen, 300.0f * UiScale, BodyH, 10.0f * UiScale, 2.0f * UiScale, 1.5f * UiScale);
	// 入场「掉落 → 展开」与出场「收缩 → 上滑」共用同两条弹簧，先后顺序由状态机门控。
	CUiV2AnimationRuntime &Anim = GameClient()->UiRuntimeV2()->AnimRuntime();
	const uint64_t NodeBase = MakeUiScopeHash("menu_sponsor_nudge_island");
	const SHudMediaIslandEntranceSpringResult Entrance = qm_island::ResolveSprings(
		Anim, NodeBase ^ 0x11u, NodeBase ^ 0x22u, m_QmSponsorNudgeNotice, Visible);
	m_QmSponsorNudgeNotice.m_DropProgress = Entrance.m_DropProgress;
	m_QmSponsorNudgeNotice.m_ExpandProgress = Entrance.m_ExpandProgress;
	// 倒计时只在完整展开后开始，否则形变阶段就把时间吃掉一截；到时收起，转入出场动画。
	if(qm_island::AdvanceCountdown(m_QmSponsorNudgeNotice, Visible, DeltaSeconds))
		pGameClient->DismissSponsorNudge(false);
	const float Remaining = qm_island::RemainingFraction(m_QmSponsorNudgeNotice);
	const SHudMediaIslandEntrancePose Pose = QmHudMediaIslandEntrancePose(
		Layout.m_Body, Layout.m_Body.h * 0.5f, ui_token::color::SURFACE_ELEVATED, Entrance.m_ExpandProgress, Entrance.m_DropProgress, Screen.y);
	// 组 SDF 状态：主体是胶囊；倒计时环贴主体外轮廓绕一圈（完全展开后随 ContentAlpha 淡入）。
	// 不画外圈阴影：整块岛与黑球都只留本体轮廓。
	SHudMediaIslandSdfRenderState SdfState;
	SdfState.m_MainRect = Pose.m_Rect;
	SdfState.m_MainRadius = Pose.m_Rect.h * 0.5f;
	SdfState.m_MainCorners = IGraphics::CORNER_ALL;
	SdfState.m_BackgroundColor = Pose.m_BackgroundColor;
	SdfState.m_ScreenPixelSize = Ui()->PixelSize();
	SdfState.m_OutlineRingThickness = Layout.m_RingThickness;
	SdfState.m_OutlineRingOffset = Layout.m_RingOffset;
	SdfState.m_ItemCount = 1;
	SdfState.m_Items[0].m_Center = vec2(Pose.m_Rect.x + Pose.m_Rect.w * 0.5f, Pose.m_Rect.y + Pose.m_Rect.h * 0.5f);
	SdfState.m_Items[0].m_Radii = vec2(Pose.m_Rect.w * 0.5f, Pose.m_Rect.h * 0.5f);
	SdfState.m_Items[0].m_ContentAlpha = Pose.m_ContentAlpha;
	// 进度取「剩余」：弧线随时间消耗，时间到走满一圈。
	SdfState.m_Items[0].m_CountdownProgress = Remaining;
	SdfState.m_Items[0].m_RingColor = qm_island::CountdownRingColor(Remaining);
	SdfState.m_Rect = QmHudMediaIslandSdfOuterRect(SdfState);
	qm_island::Render(Graphics(), SdfState);
	if(Ui()->RenderOnly())
		return;
	char aText[256];
	if(pGameClient->SponsorNudgeFarewellActive())
		str_copy(aText, Localize("Really? Not even a little?"), sizeof(aText));
	else if(!pGameClient->m_QmClient.QmSponsorNames().empty())
		str_format(aText, sizeof(aText), Localize("Still free after %d sponsors. Take a look?"), (int)pGameClient->m_QmClient.QmSponsorNames().size());
	else
		str_copy(aText, Localize("Thanks for supporting QmClient"), sizeof(aText));
	// 内容淡入必须跟着入场 pose 的 ContentAlpha，否则形变期间文字会先于外形出现。
	const ColorRGBA TextColor = ui_token::color::TEXT_PRIMARY.WithMultipliedAlpha(Pose.m_ContentAlpha);
	CUIRect TextRect = Pose.m_Rect;
	TextRect.Margin(10.0f * UiScale, &TextRect);
	TextRender()->TextColor(TextColor);
	Ui()->DoLabel(&TextRect, aText, ui_token::font::BODY * UiScale, TEXTALIGN_MC);
	TextRender()->TextColor(TextRender()->DefaultTextColor());
}

namespace
{
	// 「新功能」弹窗条目：名称 / 说明 / 用法 / 入口。
	// 入口按「设置 → QmClient → 页签 → 卡片」拼装，全部复用已有译文；
	// 带 tab 与 stableId 时额外显示跳转按钮，直接跳到设置页对应卡片。
	struct SQmNewFeatureEntry
	{
		const char *m_pName;
		const char *m_pSummary;
		const char *m_pUsage;
		const char *m_pSection;
		const char *m_pCardTab;
		const char *m_pCardStableId;
	};

	// 表内字符串用 Localizable 标记为 i18n 源 key，绘制时再走 Localize。
	const SQmNewFeatureEntry g_aQmNewFeatures[] = {
		{
			Localizable("Sponsor title"),
			Localizable("Redeem your sponsor code to unlock a custom title, shown in chat and on your nameplate."),
			Localizable("Enter the sponsor code, press Redeem, then write the title and press Save. Tick \"Only show with this nickname\" to bind it to one nickname."),
			Localizable("Contributors"),
			"qmclient-contributors",
			"deck:qmclient-contributors-title",
		},
		{
			Localizable("DDRace HUD Pro"),
			Localizable("Adds dummy key, hammer, control and copy status to the HUD, plus your own bind status list."),
			Localizable("Switch on the status rows you need, then list the binds you want to watch."),
			Localizable("HUD"),
			"hud",
			"qm:bind_status_hud",
		},
		{
			Localizable("Lyrics"),
			Localizable("Shows lyrics from NetEase Cloud Music, Soda Music, Kugou and QQ Music on the dynamic island."),
			Localizable("Pick the source that matches your music app and keep it playing; the lyrics follow automatically."),
			Localizable("HUD"),
			"hud",
			// 歌词没有独立设置卡，开关在灵动岛卡内；指向不存在的卡会让跳转落空。
			"qm:dynamic_island",
		},
		{
			Localizable("Weapon animation"),
			Localizable("Your weapon slides and rotates in when you switch, and flips while reloading."),
			Localizable("Enable weapon switch animation or reload animation, then tune range, duration, rotation and easing."),
			Localizable("Character effects"),
			"tee-effects",
			"qm:weapon_animation",
		},
		{
			Localizable("Skin transition"),
			Localizable("Plays an animation whenever your skin changes, including skins stolen with the hammer."),
			Localizable("Enable skin transition animation, then choose the type, scope, duration and easing."),
			Localizable("Visuals"),
			"visual",
			"qm:skin_transition",
		},
		{
			Localizable("Message merging"),
			Localizable("Merges chat messages repeated within a short time into a single line."),
			Localizable("Turn on \"Message merging\" in Dream Features."),
			Localizable("Tools"),
			"qm-tools",
			"qm:mini_features",
		},
	};

	// 文本按 m_MaxWidth 换行后的行数，用于给弹窗条目预留高度。
	int QmWrappedLineCount(ITextRender *pTextRender, float FontSize, const char *pText, float MaxWidth)
	{
		if(pTextRender == nullptr || pText == nullptr || pText[0] == '\0' || MaxWidth <= 0.0f)
			return 1;
		int LineCount = 0;
		STextSizeProperties TextSizeProps{};
		TextSizeProps.m_pLineCount = &LineCount;
		pTextRender->TextWidth(FontSize, pText, -1, MaxWidth, 0, TextSizeProps);
		return std::max(1, LineCount);
	}

	std::string QmMarkdownBlockText(const qm_md::SBlock &Block)
	{
		std::string Text;
		for(const qm_md::SSpan &Span : Block.m_vSpans)
			Text += Span.m_Text;
		return Text;
	}

	// 表格单元格在解析层用 \x1f 拼成一行 spans，这里按列拆回每格的样式片段。
	std::vector<std::vector<qm_md::SSpan>> SplitQmMarkdownTableRow(const std::vector<qm_md::SSpan> &vRowSpans, size_t Columns)
	{
		std::vector<std::vector<qm_md::SSpan>> vCells(Columns);
		size_t Col = 0;
		for(const qm_md::SSpan &Span : vRowSpans)
		{
			if(Span.m_Text == "\x1f")
			{
				++Col;
				continue;
			}
			if(Col < Columns)
				vCells[Col].push_back(Span);
		}
		return vCells;
	}

	std::string QmMarkdownCellsText(const std::vector<qm_md::SSpan> &vSpans)
	{
		std::string Text;
		for(const qm_md::SSpan &Span : vSpans)
			Text += Span.m_Text;
		return Text;
	}

	// 表格列宽：每列先保底可读宽度，剩余空间按最长单元格内容分配（与 Wiki 表格同思路）。
	struct SQmMarkdownTableLayout
	{
		std::vector<float> m_vColWidths;
		std::vector<int> m_vRowLineCounts;
		float m_Pad = 0.0f;
		float m_Height = 0.0f;
	};

	SQmMarkdownTableLayout LayoutQmMarkdownTable(ITextRender *pTextRender, const qm_md::SBlock &Block, float Width, float FontSize, float LineFactor)
	{
		SQmMarkdownTableLayout Layout;
		const size_t Columns = Block.m_vAligns.size();
		if(Columns == 0 || Block.m_vRows.empty() || Width <= 0.0f)
			return Layout;
		const float EqualWidth = Width / (float)Columns;
		Layout.m_Pad = std::min(FontSize * 0.7f, EqualWidth * 0.25f);
		const float MinContentWidth = std::min(FontSize * 3.0f, std::max(1.0f, EqualWidth - Layout.m_Pad * 2.0f));
		const float MinColumnWidth = MinContentWidth + Layout.m_Pad * 2.0f;
		std::vector<float> vDesired(Columns, 0.0f);
		std::vector<std::vector<std::vector<qm_md::SSpan>>> vAllCells;
		vAllCells.reserve(Block.m_vRows.size());
		for(const std::vector<qm_md::SSpan> &RowSpans : Block.m_vRows)
		{
			std::vector<std::vector<qm_md::SSpan>> vCells = SplitQmMarkdownTableRow(RowSpans, Columns);
			for(size_t Col = 0; Col < Columns; ++Col)
			{
				const std::string Text = QmMarkdownCellsText(vCells[Col]);
				vDesired[Col] = std::max(vDesired[Col], pTextRender->TextWidth(FontSize, Text.c_str()));
			}
			vAllCells.push_back(std::move(vCells));
		}
		float TotalWeight = 0.0f;
		for(float &Desired : vDesired)
		{
			Desired = std::max(0.0f, Desired - MinContentWidth);
			TotalWeight += Desired;
		}
		Layout.m_vColWidths.assign(Columns, EqualWidth);
		if(TotalWeight > 0.0f)
		{
			const float Remaining = std::max(0.0f, Width - MinColumnWidth * (float)Columns);
			for(size_t Col = 0; Col < Columns; ++Col)
				Layout.m_vColWidths[Col] = MinColumnWidth + Remaining * (vDesired[Col] / TotalWeight);
		}
		for(const auto &vCells : vAllCells)
		{
			int MaxLines = 1;
			for(size_t Col = 0; Col < Columns; ++Col)
			{
				const std::string Text = QmMarkdownCellsText(vCells[Col]);
				const float CellWidth = std::max(FontSize, Layout.m_vColWidths[Col] - Layout.m_Pad * 2.0f);
				MaxLines = std::max(MaxLines, QmWrappedLineCount(pTextRender, FontSize, Text.c_str(), CellWidth));
			}
			Layout.m_vRowLineCounts.push_back(MaxLines);
			Layout.m_Height += (float)MaxLines * FontSize * LineFactor + Layout.m_Pad * 2.0f;
		}
		return Layout;
	}

	// 在 Rect 内画一张表：表头行加粗，其余行用面板边框色分隔；对齐按分隔行的冒号。
	// 行分隔线与列内边距让表格成块可读，而不是把管道字符原样吐出来。
	void DrawQmMarkdownTable(CMenus *pMenus, const IUiContext &Ctx, const qm_md::SBlock &Block, const SQmMarkdownTableLayout &Layout, const CUIRect &Rect, float FontSize, float LineFactor, const ColorRGBA &Border)
	{
		const size_t Columns = Layout.m_vColWidths.size();
		if(Columns == 0 || Block.m_vRows.empty())
			return;
		float Y = Rect.y;
		for(size_t Row = 0; Row < Block.m_vRows.size(); ++Row)
		{
			const float RowHeight = (Row < Layout.m_vRowLineCounts.size() ? (float)Layout.m_vRowLineCounts[Row] : 1.0f) * FontSize * LineFactor + Layout.m_Pad * 2.0f;
			if(Row > 0)
			{
				const CUIRect Line{Rect.x, Y, Rect.w, std::max(1.0f, FontSize * 0.08f)};
				DrawRoundedSurface(Ctx, Line, Border, ColorRGBA(), 0.0f);
			}
			const std::vector<std::vector<qm_md::SSpan>> vCells = SplitQmMarkdownTableRow(Block.m_vRows[Row], Columns);
			float X = Rect.x;
			for(size_t Col = 0; Col < Columns; ++Col)
			{
				const std::string Text = QmMarkdownCellsText(vCells[Col]);
				if(!Text.empty())
				{
					CUIRect CellRect{X + Layout.m_Pad, Y + Layout.m_Pad, std::max(1.0f, Layout.m_vColWidths[Col] - Layout.m_Pad * 2.0f), RowHeight - Layout.m_Pad * 2.0f};
					const char Align = Col < Block.m_vAligns.size() ? Block.m_vAligns[Col] : 'l';
					const int TextAlign = Align == 'c' ? TEXTALIGN_TC : Align == 'r' ? TEXTALIGN_TR :
													   TEXTALIGN_TL;
					SLabelProperties Props;
					Props.m_MaxWidth = CellRect.w;
					Props.m_LineSpacing = FontSize * (LineFactor - 1.0f);
					CUIRect CellLabel = CellRect;
					pMenus->Ui()->DoLabel(&CellLabel, Text.c_str(), FontSize, TextAlign, Props);
					if(Row == 0)
					{
						// 表头加粗：同 Wiki 表格一样错开一帧像素重绘（无粗体字重接口时的廉价做法）。
						CellLabel.x += FontSize * 0.04f;
						pMenus->Ui()->DoLabel(&CellLabel, Text.c_str(), FontSize, TextAlign, Props);
					}
				}
				X += Layout.m_vColWidths[Col];
			}
			Y += RowHeight;
		}
	}

	template<typename T, typename F>
	bool TryPrepareQmPopupMarkdown(const char *pMarkdown, std::vector<T> &vOutput, F PrepareBlock)
	{
		try
		{
			std::vector<qm_md::SBlock> vBlocks;
			if(!qm_md::TryParse(pMarkdown, vBlocks))
				return false;

			std::vector<T> vPrepared;
			vPrepared.reserve(vBlocks.size());
			for(qm_md::SBlock &Block : vBlocks)
				PrepareBlock(Block, vPrepared);
			vOutput.swap(vPrepared);
			return true;
		}
		catch(const std::bad_alloc &)
		{
			return false;
		}
		catch(const std::length_error &)
		{
			return false;
		}
	}
}

void CMenus::RenderQmNewFeaturesPopup(CUIRect Screen)
{
	const SUiTheme PanelTheme = ResolveConfiguredSecondaryPanelTheme();
	IUiContext Ctx = SettingsUiContext("qm_new_features_popup");
	Ctx.m_pTheme = &PanelTheme;
	CUiScopedSurfaceText PanelText(TextRender(), PanelTheme.m_Surface);
	const ColorRGBA PanelForeground = ResolveConfiguredTextColor();
	const float UiScale = std::clamp(QmUiScaleFactor(g_Config.m_QmUiScale), 0.5f, 2.0f);
	const float HeadlineSize = ui_token::font::HEADLINE * UiScale;
	const float BodySize = ui_token::font::BODY * UiScale;
	const float TipSize = ui_token::font::TIP * UiScale;
	const float Gap = ui_token::spacing::MD * UiScale;
	const float ButtonH = ui_token::secondary_panel::NEWS_ACTION_HEIGHT * UiScale;
	const float JumpButtonW = 110.0f * UiScale;

	const CUIRect Panel = Screen;
	static ui_widget::SSecondaryPanelLabel s_Title;
	static CButtonContainer s_HeaderClose;
	ui_widget::CSecondaryPanel PanelHeader(Ctx, Panel, !Ui()->RenderOnly(), ui_widget::ResolveSecondaryPanelMetrics(std::max(0.0f, Ui()->Screen()->w - 16.0f), ESettingsSecondaryPanelKind::NEWS, UiScale), {});
	if(PanelHeader.Header(s_Title, s_HeaderClose, m_ShowBrowserGuide ? Localize("Server browser guide") : Localize("New features")))
	{
		m_Popup = POPUP_NONE;
		return;
	}
	CUIRect Inner = PanelHeader.ContentRect();

	CUIRect SubTitleRow;
	Inner.HSplitTop(TipSize * 1.6f, &SubTitleRow, &Inner);
	TextRender()->TextColor(PanelForeground.WithMultipliedAlpha(0.65f));
	Ui()->DoLabel(&SubTitleRow, m_ShowBrowserGuide ? Localize("Find a map and join a server") : Localize("Feature guide and announcements"), TipSize, TEXTALIGN_ML);
	TextRender()->TextColor(PanelForeground);
	Inner.HSplitTop(Gap, nullptr, &Inner);

	CQmClient &QmClient = GameClient()->m_QmClient;
	if(m_QmNewFeaturesScrollReset && QmClient.HasDeveloperCredential())
		QmClient.QmNewsReloadDraft();
	// 指南与公告共用启动页面板和滚动区域。
	CUIRect ButtonRow;
	Inner.HSplitBottom(ButtonH, &Inner, &ButtonRow);
	Inner.HSplitBottom(Gap, &Inner, nullptr);
	if(!m_ShowBrowserGuide && QmClient.HasDeveloperCredential())
	{
		// 开发者发布区：分隔线 + 标题行（标题左，状态胶囊与图标动作右）+ 草稿摘要。
		// 三个动作收成标题行右上角的图标按钮，不再单独占一整行大字按钮。
		const bool Publishing = QmClient.QmNewsPublishing();
		const bool DraftEmpty = QmClient.QmNewsDraft()[0] == '\0';
		const float DevIconSize = TipSize * 1.9f;
		const float DevIconGap = TipSize * 0.45f;
		const float DevClusterW = DevIconSize * 3.0f + DevIconGap * 2.0f;
		const float DevHeaderH = std::max(TipSize * 1.8f, DevIconSize);
		CUIRect DevBlock, DevDivider, DevHeader, DevHint;
		const float DevBlockH = Gap + DevHeaderH + TipSize * 1.7f;
		Inner.HSplitBottom(DevBlockH, &Inner, &DevBlock);
		Inner.HSplitBottom(Gap, &Inner, nullptr);
		DevBlock.HSplitTop(1.0f, &DevDivider, &DevBlock);
		DrawRoundedSurface(Ctx, DevDivider, PanelTheme.m_Border, ColorRGBA(), 0.0f);
		DevBlock.HSplitTop(Gap * 0.6f, nullptr, &DevBlock);
		DevBlock.HSplitTop(DevHeaderH, &DevHeader, &DevBlock);
		CUIRect DevTitle, DevActions;
		DevHeader.VSplitRight(DevClusterW, &DevTitle, &DevActions);

		const char *pDevStatus = nullptr;
		ColorRGBA DevStatusColor = PanelTheme.m_Border;
		switch(QmClient.QmNewsStatus())
		{
		case CQmClient::ENewsStatus::PUBLISHING:
			pDevStatus = Localize("Publishing…");
			DevStatusColor = PanelTheme.m_Accent;
			break;
		case CQmClient::ENewsStatus::PUBLISHED:
			pDevStatus = Localize("Published");
			DevStatusColor = ui_token::color::SUCCESS;
			break;
		case CQmClient::ENewsStatus::PUBLISH_DENIED:
		case CQmClient::ENewsStatus::PUBLISH_TOO_LARGE:
		case CQmClient::ENewsStatus::PUBLISH_FAILED:
			pDevStatus = Localize("Publish failed");
			DevStatusColor = ui_token::color::DANGER;
			break;
		default: pDevStatus = DraftEmpty ? Localize("Draft file is empty") : Localize("Ready to publish"); break;
		}
		// 状态胶囊贴在图标簇左侧：底色是状态色的低透明版本，字用同一颜色。
		const float ChipTextW = std::min(TextRender()->TextWidth(TipSize, pDevStatus), DevTitle.w * 0.55f);
		CUIRect Chip;
		Chip.h = TipSize * 1.5f;
		Chip.w = ChipTextW + TipSize * 1.6f;
		Chip.x = DevActions.x - Gap * 0.5f - Chip.w;
		Chip.y = DevHeader.y + (DevHeader.h - Chip.h) * 0.5f;
		if(Chip.x > DevTitle.x)
		{
			DrawRoundedSurface(Ctx, Chip, DevStatusColor.WithMultipliedAlpha(0.16f), ColorRGBA(), ui_token::radius::PILL);
			CUIRect ChipLabel = Chip;
			TextRender()->TextColor(DevStatusColor);
			Ui()->DoLabel(&ChipLabel, pDevStatus, TipSize, TEXTALIGN_MC, {.m_MaxWidth = ChipLabel.w, .m_EllipsisAtEnd = true});
			TextRender()->TextColor(PanelForeground);
			DevTitle.w = std::max(0.0f, Chip.x - Gap * 0.5f - DevTitle.x);
		}
		Ui()->DoLabel(&DevTitle, Localize("Developer publishing"), TipSize, TEXTALIGN_ML, {.m_MaxWidth = DevTitle.w, .m_EllipsisAtEnd = true});

		CUIRect ReloadRect = DevActions, FolderRect = DevActions, PublishRect = DevActions;
		ReloadRect.w = FolderRect.w = PublishRect.w = DevIconSize;
		FolderRect.x = DevActions.x + DevIconSize + DevIconGap;
		PublishRect.x = DevActions.x + 2.0f * (DevIconSize + DevIconGap);
		static CButtonContainer s_ReloadDraftButton, s_PublishButton, s_OpenFolderButton;
		if(ui_widget::IconButton(Ctx, &s_ReloadDraftButton, EQmIcon::ARROW_ROTATE_RIGHT, FontIcons::FONT_ICON_ARROW_ROTATE_RIGHT, ReloadRect, Publishing))
			QmClient.QmNewsReloadDraft();
		if(Ctx.m_pTooltips != nullptr)
			Ctx.m_pTooltips->DoToolTipForRect(&s_ReloadDraftButton, &ReloadRect, Localize("Reload the draft from news.md"));
		if(ui_widget::IconButton(Ctx, &s_OpenFolderButton, EQmIcon::FOLDER_OPEN, FontIcons::FONT_ICON_FOLDER_OPEN, FolderRect))
		{
			char aFolder[IO_MAX_PATH_LENGTH];
			Storage()->GetCompletePath(IStorage::TYPE_SAVE, qm_storage::CONFIG_DRAFTS_DIR, aFolder, sizeof(aFolder));
			Client()->ViewFile(aFolder);
		}
		if(Ctx.m_pTooltips != nullptr)
			Ctx.m_pTooltips->DoToolTipForRect(&s_OpenFolderButton, &FolderRect, Localize("Open the drafts folder"));
		if(ui_widget::IconButton(Ctx, &s_PublishButton, EQmIcon::ARROW_UP_RIGHT_FROM_SQUARE, FontIcons::FONT_ICON_ARROW_UP_RIGHT_FROM_SQUARE, PublishRect, Publishing || DraftEmpty))
			QmClient.QmNewsPublishDraft();
		if(Ctx.m_pTooltips != nullptr)
			Ctx.m_pTooltips->DoToolTipForRect(&s_PublishButton, &PublishRect, Localize("Publish this draft to the news feed"));

		DevBlock.HSplitTop(TipSize * 1.7f, &DevHint, &DevBlock);
		size_t DraftBytes = 0, DraftChars = 0;
		str_utf8_stats(QmClient.QmNewsDraft(), (size_t)-1, (size_t)-1, &DraftBytes, &DraftChars);
		char aDraftHint[192];
		str_format(aDraftHint, sizeof(aDraftHint), Localize("Draft: %d characters · saved as %s"), (int)DraftChars, "news.md");
		TextRender()->TextColor(PanelForeground.WithMultipliedAlpha(0.65f));
		Ui()->DoLabel(&DevHint, aDraftHint, TipSize, TEXTALIGN_ML, {.m_MaxWidth = DevHint.w, .m_EllipsisAtEnd = true});
		TextRender()->TextColor(PanelForeground);
	}
	static ui_widget::SSettingsActionGroupState s_NewsActionWidths;
	const char *apNewsActions[] = {m_ShowBrowserGuide ? Localize("Back") : Localize("Check for updates"), m_ShowBrowserGuide ? Localize("Open server browser") : Localize("Server browser guide")};
	const auto NewsActions = ui_widget::PrepareSettingsActionGroup(*Ui(), s_NewsActionWidths, ButtonRow, apNewsActions, 2, ResolveSettingsContentMetrics(ButtonRow.w));
	static CButtonContainer s_CheckUpdatesButton;
	static CButtonContainer s_GuideButton;
	if(ui_widget::SecondaryButton(Ctx, &s_GuideButton, apNewsActions[1], NewsActions.m_aButtons[1]))
	{
		if(m_ShowBrowserGuide)
		{
			m_Popup = POPUP_NONE;
			SetShowStart(false);
			SetMenuPage(PAGE_INTERNET);
			RefreshBrowserTab(true);
		}
		else
		{
			m_ShowBrowserGuide = true;
			m_QmNewFeaturesScrollReset = true;
		}
		return;
	}
	if(ui_widget::SecondaryButton(Ctx, &s_CheckUpdatesButton, apNewsActions[0], NewsActions.m_aButtons[0]))
	{
		if(m_ShowBrowserGuide)
			ShowQmNewFeaturesPopup();
		else
			ShowQmUpdatePopup();
		return;
	}

	// 条目区：内容超出时滚动；每次打开回到顶部。滚动条与速度沿用设置页策略，滑块用面板强调色。
	static CScrollRegion s_ScrollRegion;
	if(m_QmNewFeaturesScrollReset)
	{
		s_ScrollRegion.Reset();
		m_QmNewFeaturesScrollReset = false;
	}
	CScrollRegionParams ScrollParams = QmSettingsScrollRegionParams(1.0f);
	ScrollParams.m_pSliderThemeColor = &PanelTheme.m_Accent;
	CUIRect ScrollArea = Inner;
	s_ScrollRegion.Begin(&ScrollArea, &ScrollParams);

	CUIRect Content = ScrollArea;

	// 中心服广播有内容时优先显示受限 Markdown；没有广播时保留本地静态新功能列表。
	if(m_ShowBrowserGuide || QmClient.HasQmMarkdownBroadcast())
	{
		struct SBroadcastBlock
		{
			qm_md::SBlock m_Block;
			std::string m_Text;
		};
		static std::vector<SBroadcastBlock> s_vBroadcastBlocks;
		static int s_BroadcastRevision = -1;
		const int BroadcastRevision = m_ShowBrowserGuide ? -2 : QmClient.QmMarkdownBroadcastRevision();
		if(s_BroadcastRevision != BroadcastRevision)
		{
			const char *pText = m_ShowBrowserGuide ? Localize("\n## Find a server\n\nOpen Play from the start page and select Internet. Search by map or server name.\n\n## Narrow the list\n\nUse the map difficulty and category filters. If the list is empty, select Reset filter.\n\n## Join\n\nSelect a server and check its player count and ping. Press Enter after leaving the search box, or double-click the server row.") : QmClient.QmMarkdownBroadcast();
			const bool Prepared = TryPrepareQmPopupMarkdown(pText, s_vBroadcastBlocks, [](qm_md::SBlock &Block, auto &vPrepared) {
				std::string Text = QmMarkdownBlockText(Block);
				vPrepared.push_back({std::move(Block), std::move(Text)});
			});
			if(Prepared)
				s_BroadcastRevision = BroadcastRevision;
		}
		const bool CurrentBroadcastReady = s_BroadcastRevision == BroadcastRevision;
		static CButtonContainer s_aBroadcastButtons[16] = {};
		static CButtonContainer s_aBroadcastLinkButtons[16] = {};
		int BroadcastButtonIndex = 0;
		int BroadcastLinkButtonIndex = 0;
		for(const SBroadcastBlock &Prepared : s_vBroadcastBlocks)
		{
			const qm_md::SBlock &Block = Prepared.m_Block;
			if(Block.m_Kind == qm_md::EBlockKind::SETTINGS_BUTTON)
			{
				const qm_card_registry::SCardDefault *pCard = qm_card_registry::FindByStableId(Block.m_SettingsCardId.c_str());
				if(pCard == nullptr || pCard->m_pDefaultTab == nullptr)
					continue;
				CUIRect ButtonRect;
				Content.HSplitTop(ButtonH + Gap * 0.5f, &ButtonRect, &Content);
				if(s_ScrollRegion.AddRect(ButtonRect) && BroadcastButtonIndex < (int)std::size(s_aBroadcastButtons))
				{
					ButtonRect.w = std::min(ButtonRect.w, 240.0f * UiScale);
					const char *pLabel = Block.m_SettingsLabel.empty() ? Localize("Open settings") : Block.m_SettingsLabel.c_str();
					if(ui_widget::SecondaryButton(Ctx, &s_aBroadcastButtons[BroadcastButtonIndex], pLabel, ButtonRect))
					{
						qm_card_registry::SCardNavigationTarget Target;
						Target.m_pTab = pCard->m_pDefaultTab;
						Target.m_pStableId = pCard->m_pStableId;
						if(NavigateToSettingsCard(Target))
						{
							m_Popup = POPUP_NONE;
							SetShowStart(false);
							SetMenuPage(PAGE_SETTINGS);
							s_ScrollRegion.End();
							if(CurrentBroadcastReady && !m_ShowBrowserGuide)
								QmClient.MarkQmNewsRead();
							return;
						}
					}
				}
				++BroadcastButtonIndex;
				continue;
			}
			if(Block.m_Kind == qm_md::EBlockKind::SEPARATOR)
			{
				CUIRect Separator;
				Content.HSplitTop(1.0f + Gap * 0.5f, &Separator, &Content);
				if(s_ScrollRegion.AddRect(Separator))
				{
					Separator.h = 1.0f;
					DrawRoundedSurface(Ctx, Separator, PanelTheme.m_Border, ColorRGBA(), 0.0f);
				}
				continue;
			}
			if(Block.m_Kind == qm_md::EBlockKind::TABLE)
			{
				const float TableFont = BodySize;
				const SQmMarkdownTableLayout TableLayout = LayoutQmMarkdownTable(TextRender(), Block, std::max(80.0f, Content.w), TableFont, 1.55f);
				if(TableLayout.m_Height <= 0.0f)
					continue;
				CUIRect TableRect;
				Content.HSplitTop(TableLayout.m_Height + Gap * 0.5f, &TableRect, &Content);
				if(!s_ScrollRegion.AddRect(TableRect))
					continue;
				TextRender()->TextColor(PanelForeground.WithMultipliedAlpha(0.72f));
				DrawQmMarkdownTable(this, Ctx, Block, TableLayout, TableRect, TableFont, 1.55f, PanelTheme.m_Border);
				TextRender()->TextColor(PanelForeground);
				continue;
			}
			const std::string &Text = Prepared.m_Text;
			if(Text.empty())
				continue;
			float FontSize = BodySize;
			if(Block.m_Kind == qm_md::EBlockKind::HEADING1)
				FontSize = HeadlineSize * 1.25f;
			else if(Block.m_Kind == qm_md::EBlockKind::HEADING2)
				FontSize = HeadlineSize * 1.1f;
			else if(Block.m_Kind == qm_md::EBlockKind::HEADING3)
				FontSize = HeadlineSize;
			const float Indent = Block.m_Kind == qm_md::EBlockKind::BULLET || Block.m_Kind == qm_md::EBlockKind::NUMBERED ? 18.0f * UiScale : 0.0f;
			const int LineCount = QmWrappedLineCount(TextRender(), FontSize, Text.c_str(), std::max(80.0f, Content.w - Indent));
			CUIRect TextRect;
			Content.HSplitTop(LineCount * FontSize * 1.55f + Gap * 0.5f, &TextRect, &Content);
			if(!s_ScrollRegion.AddRect(TextRect))
				continue;
			if(Indent > 0.0f)
			{
				char aMarker[16];
				if(Block.m_Kind == qm_md::EBlockKind::BULLET)
					str_copy(aMarker, "•");
				else
					str_format(aMarker, sizeof(aMarker), "%d.", Block.m_Number);
				CUIRect Marker;
				TextRect.VSplitLeft(Indent, &Marker, &TextRect);
				TextRender()->TextColor(PanelForeground.WithMultipliedAlpha(0.65f));
				Ui()->DoLabel(&Marker, aMarker, BodySize, TEXTALIGN_TL);
				TextRender()->TextColor(PanelForeground);
			}
			if(Block.m_Kind == qm_md::EBlockKind::QUOTE)
			{
				CUIRect Bar = TextRect;
				Bar.w = 3.0f;
				DrawRoundedSurface(Ctx, Bar, ui_token::color::ACCENT_PRIMARY_DIM, ColorRGBA(), 0.0f);
				TextRect.VSplitLeft(10.0f * UiScale, nullptr, &TextRect);
			}
			TextRender()->TextColor(Block.m_Kind == qm_md::EBlockKind::HEADING1 || Block.m_Kind == qm_md::EBlockKind::HEADING2 || Block.m_Kind == qm_md::EBlockKind::HEADING3 ? PanelForeground : PanelForeground.WithMultipliedAlpha(0.72f));
			// 正文按 1.55 倍行高预留高度，绘制端必须用同一倍率，否则多行会挤成一团。
			SLabelProperties TextProps;
			TextProps.m_MaxWidth = TextRect.w;
			TextProps.m_LineSpacing = FontSize * 0.55f;
			Ui()->DoLabel(&TextRect, Text.c_str(), FontSize, TEXTALIGN_TL, TextProps);
			TextRender()->TextColor(PanelForeground);
			for(const qm_md::SSpan &Span : Block.m_vSpans)
			{
				if(Span.m_Link.empty() || BroadcastLinkButtonIndex >= (int)std::size(s_aBroadcastLinkButtons))
					continue;
				CUIRect LinkRect;
				Content.HSplitTop(ButtonH + Gap * 0.5f, &LinkRect, &Content);
				if(s_ScrollRegion.AddRect(LinkRect))
				{
					LinkRect.w = std::min(LinkRect.w, 240.0f * UiScale);
					if(ui_widget::SecondaryButton(Ctx, &s_aBroadcastLinkButtons[BroadcastLinkButtonIndex], Span.m_Text.c_str(), LinkRect))
						Client()->ViewLink(Span.m_Link.c_str());
				}
				++BroadcastLinkButtonIndex;
			}
		}
		s_ScrollRegion.End();
		// 准备失败时仍可能在画上一版公告，本次广播保留未读状态。
		if(CurrentBroadcastReady && !m_ShowBrowserGuide)
			QmClient.MarkQmNewsRead();
		return;
	}
	const float TextWidth = std::max(80.0f, Content.w - JumpButtonW - Gap - ui_token::spacing::MD * UiScale);

	static CButtonContainer s_aJumpButtons[std::size(g_aQmNewFeatures)] = {};
	for(size_t Index = 0; Index < std::size(g_aQmNewFeatures); ++Index)
	{
		const SQmNewFeatureEntry &Entry = g_aQmNewFeatures[Index];
		char aEntryPath[192];
		const char *pPage = str_comp(Entry.m_pCardTab, "tee-effects") == 0 ? Localize("Tee") : "QmClient";
		str_format(aEntryPath, sizeof(aEntryPath), "%s → %s → %s → %s", Localize("Settings"), pPage, Localize(Entry.m_pSection), Localize(Entry.m_pName));
		char aEntryLine[256];
		str_format(aEntryLine, sizeof(aEntryLine), Localize("Entry: %s"), aEntryPath);
		const int SummaryLines = QmWrappedLineCount(TextRender(), BodySize, Localize(Entry.m_pSummary), TextWidth);
		const int UsageLines = QmWrappedLineCount(TextRender(), TipSize, Localize(Entry.m_pUsage), TextWidth);
		const int EntryLines = QmWrappedLineCount(TextRender(), TipSize, aEntryLine, TextWidth);
		const float EntryHeight = HeadlineSize * 1.3f + ui_token::spacing::XS * UiScale +
					  SummaryLines * BodySize * 1.5f + (UsageLines + EntryLines) * TipSize * 1.6f +
					  Gap;

		CUIRect EntryRect;
		Content.HSplitTop(EntryHeight, &EntryRect, &Content);
		if(!s_ScrollRegion.AddRect(EntryRect))
			continue;

		CUIRect EntryContent = EntryRect;
		CUIRect JumpRow;
		EntryContent.HSplitTop(HeadlineSize * 1.3f, &JumpRow, &EntryContent);
		if(Index > 0)
		{
			CUIRect Separator;
			Separator.x = EntryRect.x;
			Separator.w = EntryRect.w;
			Separator.h = 1.0f;
			Separator.y = EntryRect.y - Gap * 0.5f;
			DrawRoundedSurface(Ctx, Separator, PanelTheme.m_Border, ColorRGBA(), 0.0f);
		}

		CUIRect TitleRect = JumpRow;
		TextRender()->TextColor(PanelForeground);
		Ui()->DoLabel(&TitleRect, Localize(Entry.m_pName), HeadlineSize, TEXTALIGN_ML);
		TextRender()->TextColor(PanelForeground);

		if(Entry.m_pCardTab != nullptr && Entry.m_pCardStableId != nullptr)
		{
			CUIRect JumpButtonRect = JumpRow;
			JumpButtonRect.VSplitRight(JumpButtonW, nullptr, &JumpButtonRect);
			JumpButtonRect.h = std::min(JumpButtonRect.h, ButtonH);
			if(ui_widget::SecondaryButton(Ctx, &s_aJumpButtons[Index], Localize("Open settings"), JumpButtonRect))
			{
				qm_card_registry::SCardNavigationTarget Target;
				Target.m_pTab = Entry.m_pCardTab;
				Target.m_pStableId = Entry.m_pCardStableId;
				if(NavigateToSettingsCard(Target))
				{
					m_Popup = POPUP_NONE;
					SetShowStart(false);
					SetMenuPage(PAGE_SETTINGS);
					s_ScrollRegion.End();
					QmClient.MarkQmNewsRead();
					return;
				}
			}
		}

		CUIRect SummaryRow, UsageRow, EntryRow;
		EntryContent.HSplitTop(SummaryLines * BodySize * 1.5f, &SummaryRow, &EntryContent);
		TextRender()->TextColor(PanelForeground.WithMultipliedAlpha(0.72f));
		Ui()->DoLabel(&SummaryRow, Localize(Entry.m_pSummary), BodySize, TEXTALIGN_TL, {.m_MaxWidth = TextWidth});
		TextRender()->TextColor(PanelForeground);

		EntryContent.HSplitTop(UsageLines * TipSize * 1.6f, &UsageRow, &EntryContent);
		EntryContent.HSplitTop(EntryLines * TipSize * 1.6f, &EntryRow, &EntryContent);
		TextRender()->TextColor(PanelForeground.WithMultipliedAlpha(0.65f));
		char aUsage[512];
		str_format(aUsage, sizeof(aUsage), Localize("Usage: %s"), Localize(Entry.m_pUsage));
		Ui()->DoLabel(&UsageRow, aUsage, TipSize, TEXTALIGN_TL, {.m_MaxWidth = TextWidth});
		Ui()->DoLabel(&EntryRow, aEntryLine, TipSize, TEXTALIGN_TL, {.m_MaxWidth = TextWidth});
		TextRender()->TextColor(PanelForeground);
	}
	s_ScrollRegion.End();
	QmClient.MarkQmNewsRead();
}

void CMenus::RenderQmUpdatePopup(CUIRect Screen)
{
	auto &Update = GameClient()->m_TClient;
	const int State = static_cast<int>(Update.QmClientUpdateStatus());
	if(State != m_QmUpdatePopupState)
	{
		m_QmUpdatePopupState = State;
		log_info("qm-update", "popup_state=%d", State);
	}
	const SUiTheme PanelTheme = ResolveConfiguredSecondaryPanelTheme();
	IUiContext Ctx = SettingsUiContext("qm_update_popup");
	Ctx.m_pTheme = &PanelTheme;
	CUiScopedSurfaceText PanelText(TextRender(), PanelTheme.m_Surface);
	// 分段选择的默认未选中文字是纯白，弹窗面板是浅色半透明时会看不见；
	// 统一改用面板前景色派生，选中态仍走强调色滑块上的对比色。
	const ColorRGBA PanelForeground = TextRender()->GetTextColor();
	const float RequestedScale = std::clamp(QmUiScaleFactor(g_Config.m_QmUiScale), 0.5f, 2.0f);
	const float ViewportWidth = std::max(0.0f, Ui()->Screen()->w - 16.0f);
	const CUIRect Panel = Screen;
	static ui_widget::SSecondaryPanelLabel s_Title;
	static CButtonContainer s_HeaderClose;
	const ui_widget::SSecondaryPanelMetrics PanelMetrics = ui_widget::ResolveSecondaryPanelMetrics(ViewportWidth, ESettingsSecondaryPanelKind::UPDATE, RequestedScale);
	ui_widget::CSecondaryPanel PanelHeader(Ctx, Panel, !Ui()->RenderOnly(), PanelMetrics, {});
	if(PanelHeader.Header(s_Title, s_HeaderClose, Localize("Update")))
	{
		Update.m_UpdatePopupRequested = false;
		m_Popup = POPUP_NONE;
		return;
	}
	// 版本发布页收进标题栏：关闭按钮左边的无边框外链图标，正文底部不再占一个文本按钮。
	{
		CUIRect HeaderRow = Panel;
		HeaderRow.Margin(PanelMetrics.m_Margin, &HeaderRow);
		HeaderRow.HSplitTop(PanelMetrics.m_TitleHeight, &HeaderRow, nullptr);
		const ui_widget::SSecondaryPanelHeaderLayout HeaderLayout = ui_widget::ResolveSecondaryPanelHeaderLayout(HeaderRow, PanelMetrics.m_Spacing);
		CUIRect ReleaseIcon = HeaderLayout.m_Close;
		ReleaseIcon.x -= ReleaseIcon.w + PanelMetrics.m_Spacing;
		static CButtonContainer s_ReleasePageButton;
		if(ui_widget::IconButton(Ctx, &s_ReleasePageButton, EQmIcon::ARROW_UP_RIGHT_FROM_SQUARE, FontIcons::FONT_ICON_ARROW_UP_RIGHT_FROM_SQUARE, ReleaseIcon))
			Client()->ViewLink(qm_update::MANUAL_DOWNLOAD_URL);
		if(Ctx.m_pTooltips != nullptr)
			Ctx.m_pTooltips->DoToolTipForRect(&s_ReleasePageButton, &ReleaseIcon, Localize("Open the release page in a browser"));
		// 各自动开关独立：标题右侧按实际开着的开关点明是哪一种自动行为，并直接告诉玩家去设置里关，
		// 避免笼统写「自动更新已开启」让他误以为各开关行为相同。
		float CaptionRight = ReleaseIcon.x - PanelMetrics.m_Spacing;
		const auto AutoHint = ResolveQmClientUpdateAutoHint(g_Config.m_QmUpdateAutoCheck != 0, g_Config.m_QmUpdateAutoDownload != 0, g_Config.m_QmUpdateAutoRestart != 0, g_Config.m_QmUpdateInstallOnExit != 0, Update.IsUpdateDownloading());
		if(AutoHint != EQmClientUpdateAutoHint::NONE)
		{
			// 提示右侧的齿轮直接跳到设置页的「更新」卡片，并高亮自动检查开关；
			// 不要求玩家先记住开关藏在哪个设置页。
			CUIRect SettingsIcon = ReleaseIcon;
			SettingsIcon.x -= SettingsIcon.w + PanelMetrics.m_Spacing;
			static CButtonContainer s_UpdateSettingsButton;
			if(ui_widget::IconButton(Ctx, &s_UpdateSettingsButton, EQmIcon::GEAR, FontIcons::FONT_ICON_GEAR, SettingsIcon))
			{
				qm_card_registry::SCardNavigationTarget Target;
				Target.m_pTab = "general";
				Target.m_pStableId = "deck:general-update";
				std::vector<std::string> vHighlightKeys;
				if(AutoHint == EQmClientUpdateAutoHint::AUTO_RESTART)
					vHighlightKeys.emplace_back("general-update-auto-restart");
				else if(AutoHint == EQmClientUpdateAutoHint::AUTO_DOWNLOAD)
					vHighlightKeys.emplace_back("general-update-auto-download");
				else if(AutoHint == EQmClientUpdateAutoHint::INSTALL_ON_EXIT)
					vHighlightKeys.emplace_back("general-update-install-on-exit");
				else if(AutoHint == EQmClientUpdateAutoHint::AUTO_CHECK_AND_INSTALL_ON_EXIT)
				{
					vHighlightKeys.emplace_back("general-update-auto-check");
					vHighlightKeys.emplace_back("general-update-install-on-exit");
				}
				else
					vHighlightKeys.emplace_back("general-update-auto-check");
				if(NavigateToSettingsCard(Target, "deck:general-update", vHighlightKeys))
				{
					Update.m_UpdatePopupRequested = false;
					m_Popup = POPUP_NONE;
					SetShowStart(false);
					SetMenuPage(PAGE_SETTINGS);
					return;
				}
			}
			if(Ctx.m_pTooltips != nullptr)
				Ctx.m_pTooltips->DoToolTipForRect(&s_UpdateSettingsButton, &SettingsIcon, Localize("Open settings"));

			CaptionRight = SettingsIcon.x - PanelMetrics.m_Spacing;
			const char *pHint = AutoHint == EQmClientUpdateAutoHint::DOWNLOADING                    ? Localize("Downloading an update in the background · turn it off in Settings") :
					    AutoHint == EQmClientUpdateAutoHint::AUTO_RESTART                   ? Localize("Restart to update automatically is on · turn it off in Settings") :
					    AutoHint == EQmClientUpdateAutoHint::AUTO_DOWNLOAD                  ? Localize("Download updates automatically is on · turn it off in Settings") :
					    AutoHint == EQmClientUpdateAutoHint::AUTO_CHECK_AND_INSTALL_ON_EXIT ? Localize("Auto-check on · downloaded updates install when you quit · turn them off in Settings") :
					    AutoHint == EQmClientUpdateAutoHint::INSTALL_ON_EXIT                ? Localize("Downloaded updates install when you quit · turn it off in Settings") :
														  Localize("Auto-check on · checks for new versions in the background, no download · turn it off in Settings");
			const float HintSize = PanelMetrics.m_FontSize * 0.8f;
			const float NaturalWidth = TextRender()->TextWidth(HintSize, pHint);
			const float HintWidth = std::min(std::max(0.0f, CaptionRight - HeaderLayout.m_Title.x), NaturalWidth);
			if(HintWidth > 0.0f)
			{
				const CUIRect HintRect{CaptionRight - HintWidth, HeaderLayout.m_Title.y, HintWidth, HeaderLayout.m_Title.h};
				TextRender()->TextColor(PanelForeground.WithMultipliedAlpha(0.6f));
				Ui()->DoLabel(&HintRect, pHint, HintSize, TEXTALIGN_MR, {.m_MaxWidth = HintRect.w, .m_EllipsisAtEnd = true});
				TextRender()->TextColor(PanelForeground);
				CaptionRight = HintRect.x - PanelMetrics.m_Spacing;
			}
		}
		// 版本与状态跟标题同一行，字号比标题小一号：正文第一行留给真正的更新内容，
		// 小字也不会被右侧图标压住（放不下就省略右端）。
		char aVersionLine[192];
		if(State == static_cast<int>(EQmClientUpdateStatus::CURRENT))
			str_format(aVersionLine, sizeof(aVersionLine), Localize("%s · Up to date"), CLIENT_RELEASE_VERSION);
		else if(State == static_cast<int>(EQmClientUpdateStatus::IDLE))
			str_copy(aVersionLine, CLIENT_RELEASE_VERSION, sizeof(aVersionLine));
		else if(Update.m_UpdateRelease.m_aVersion[0] != '\0')
			str_format(aVersionLine, sizeof(aVersionLine), "%s → %s · %s", CLIENT_RELEASE_VERSION, Update.m_UpdateRelease.m_aVersion, Update.QmClientUpdateStatusText());
		else
			str_format(aVersionLine, sizeof(aVersionLine), "%s · %s", CLIENT_RELEASE_VERSION, Update.QmClientUpdateStatusText());
		const float TitleWidth = TextRender()->TextWidth(PanelMetrics.m_TitleFontSize, Localize("Update"));
		CUIRect CaptionRect{HeaderLayout.m_Title.x + TitleWidth + PanelMetrics.m_Spacing, HeaderLayout.m_Title.y, 0.0f, HeaderLayout.m_Title.h};
		CaptionRect.w = std::max(0.0f, CaptionRight - CaptionRect.x);
		if(CaptionRect.w > 0.0f)
		{
			const float CaptionSize = PanelMetrics.m_TitleFontSize * 0.8f;
			TextRender()->TextColor(PanelForeground.WithMultipliedAlpha(0.6f));
			Ui()->DoLabel(&CaptionRect, aVersionLine, CaptionSize, TEXTALIGN_ML, {.m_MaxWidth = CaptionRect.w, .m_EllipsisAtEnd = true});
			TextRender()->TextColor(PanelForeground);
		}
	}
	CUIRect Content = PanelHeader.ContentRect();
	if(Content.w <= 0.0f || Content.h <= 0.0f)
		return;
	const float Scale = ui_widget::ResolveUpdatePanelContentScale(Content, RequestedScale);
	const float Gap = std::min(ui_token::spacing::MD * Scale, ViewportWidth * 0.02f);
	const float BodySize = ui_token::font::BODY * Scale;
	CUIRect Row;
	CUIRect Buttons;
	// 底部只留操作区：通道与自动检查已挪到设置页的「客户端」卡片，弹窗回到
	// 「看状态 → 下载 → 安装」这一件事。关闭交给标题栏 X 与点击外部。
	Content.HSplitBottom(BodySize * ui_token::secondary_panel::UPDATE_ACTION_LINE_FACTOR, &Content, &Buttons);
	Content.HSplitBottom(Gap, &Content, nullptr);
	// 下载能力固定在操作区上方，说明可独立滚动，缺包提示不会被长说明挤掉。
#if defined(CONF_QMCLIENT_PORTABLE)
	constexpr bool QmUpdatePortableBuild = true;
#else
	constexpr bool QmUpdatePortableBuild = false;
#endif
	if(Update.QmClientUpdateStatus() == EQmClientUpdateStatus::AVAILABLE && !Update.CanDownloadQmClientUpdate())
	{
		const char *pPackage = QmUpdatePortableBuild ? Localize("No downloadable portable package for this version") :
							       Localize("No compatible Windows update package for this version");
		CUIRect Availability;
		Content.HSplitBottom(QmWrappedLineCount(TextRender(), BodySize, pPackage, std::max(1.0f, Content.w)) * BodySize * 1.6f + Gap, &Content, &Availability);
		Ui()->DoLabel(&Availability, pPackage, BodySize, TEXTALIGN_TL, {.m_MaxWidth = Availability.w});
		Content.HSplitBottom(Gap, &Content, nullptr);
	}
	// 下载进度固定在说明滚动区外，长发布说明不会遮住下载结果。
	if(Update.IsUpdateDownloading() && Update.m_UpdateDownloadTasks.Get(qm_update::CDownloadTasks::PACKAGE))
	{
		const auto &Task = Update.m_UpdateDownloadTasks.Get(qm_update::CDownloadTasks::PACKAGE);
		char aProgress[128];
		char aSpeed[32];
		const bool KnownSize = Task->Size() > 0;
		const int Percent = std::clamp(Task->Progress(), 0, 100);
		qm_update::FormatDownloadSpeed(Update.QmClientUpdateDownloadSpeed(), aSpeed, sizeof(aSpeed));
		if(KnownSize)
			str_format(aProgress, sizeof(aProgress), "%.1f / %.1f MiB (%d%%) · %s", Task->Current() / 1048576.0, Task->Size() / 1048576.0, Percent, aSpeed);
		else
		{
			char aBase[96];
			str_format(aBase, sizeof(aBase), Localize("Downloaded: %.1f MiB (total size unknown)"), std::max(0.0, Task->Current()) / 1048576.0);
			str_format(aProgress, sizeof(aProgress), "%s · %s", aBase, aSpeed);
		}
		Content.HSplitTop(BodySize * 1.7f, &Row, &Content);
		Ui()->DoLabel(&Row, aProgress, BodySize, TEXTALIGN_ML, {.m_MaxWidth = Row.w});
		CUIRect Bar;
		Content.HSplitTop(std::max(4.0f, Gap), &Bar, &Content);
		DrawRoundedSurface(Ctx, Bar, PanelTheme.m_Border, ColorRGBA(), ui_token::radius::CARD);
		if(KnownSize)
			Bar.w *= Percent / 100.0f;
		else
		{
			// 无 Content-Length 时显示活动条，不伪造百分比或已完成状态。
			Bar.x += Bar.w * 0.7f * (0.5f + 0.5f * std::sin(Client()->LocalTime() * 3.0f));
			Bar.w *= 0.3f;
		}
		if(Bar.w > 0.0f)
			DrawRoundedSurface(Ctx, Bar, PanelTheme.m_Accent, ColorRGBA(), ui_token::radius::CARD);
		Content.HSplitTop(Gap, nullptr, &Content);
	}
	static CScrollRegion s_ScrollRegion;
	if(m_QmUpdateScrollReset)
	{
		s_ScrollRegion.Reset();
		m_QmUpdateScrollReset = false;
	}
	// 滚动条几何与滚轮速度沿用设置页外层策略，弹窗与设置页手感一致；
	// 滑块显式使用面板主题强调色，避免弹窗表面对比不足时回落成前景白。
	CScrollRegionParams ScrollParams = QmSettingsScrollRegionParams(1.0f);
	ScrollParams.m_pSliderThemeColor = &PanelTheme.m_Accent;
	s_ScrollRegion.Begin(&Content, &ScrollParams);
	const auto Label = [&](const CUIRect &Rect, const char *pText, float FontSize, int Alignment, float LineSpacing = 0.0f) {
		if(!s_ScrollRegion.AddRect(Rect))
			return;
		SLabelProperties Props;
		Props.m_MaxWidth = Rect.w;
		Props.m_LineSpacing = LineSpacing;
		Ui()->DoLabel(&Rect, pText, FontSize, Alignment, Props);
	};
	if(Update.m_UpdateReady)
	{
		const char *pReady = Localize("Download verified. Exit and install to replace this version; your settings are preserved. Later installs when you exit.");
		Content.HSplitTop(QmWrappedLineCount(TextRender(), BodySize, pReady, std::max(1.0f, Content.w)) * BodySize * 1.6f + Gap, &Row, &Content);
		Label(Row, pReady, BodySize, TEXTALIGN_TL);
	}
	const auto *pSource = Update.IsUpdateChecking() ? Update.m_UpdateMetadataRequest.Source() : Update.m_UpdateDownloadAttempt.Current();
	if(pSource && (Update.IsUpdateChecking() || Update.IsUpdateDownloading()))
	{
		const char *pSourceText = pSource->m_Prefix.empty() ? "GitHub" : pSource->m_Prefix.c_str();
		Content.HSplitTop(QmWrappedLineCount(TextRender(), BodySize, pSourceText, std::max(1.0f, Content.w)) * BodySize * 1.6f + Gap, &Row, &Content);
		Label(Row, pSourceText, BodySize, TEXTALIGN_TL);
	}
	if(Update.m_UpdateCheckFailed && Update.m_aUpdateError[0])
	{
		const char *pErrorText = Localize(Update.m_aUpdateError);
		Content.HSplitTop(QmWrappedLineCount(TextRender(), BodySize, pErrorText, std::max(1.0f, Content.w)) * BodySize * 1.6f + Gap, &Row, &Content);
		Label(Row, pErrorText, BodySize, TEXTALIGN_TL);
	}
	if(Update.m_FetchedQmClientUpdateInfo)
	{
		// 按元数据/字体/宽度版本缓存段落和测量；每帧只绘制滚动区域内的段落。
		struct SNoteParagraph
		{
			std::string m_Text;
			std::string m_Marker;
			qm_md::EBlockKind m_Kind = qm_md::EBlockKind::PARAGRAPH;
			float m_FontScale = 1;
			float m_Height = 0;
			float m_Indent = 0;
			qm_md::SBlock m_Block; // TABLE 时保存整块（行/对齐），m_Text 留空
			SQmMarkdownTableLayout m_Table;
		};
		// 说明是「读信息」不是「读正文」：比面板正文小一号、行距收紧，一屏能多看好几段。
		constexpr float QM_NOTE_SCALE = 0.9f;
		constexpr float QM_NOTE_LINE_FACTOR = 1.45f;
		const float NoteBody = BodySize * QM_NOTE_SCALE;
		const float NoteGap = Gap * 0.45f;
		static std::vector<SNoteParagraph> s_vNotes;
		static uint64_t s_NotesRevision = UINT64_MAX, s_FontRevision = UINT64_MAX;
		static float s_NotesWidth = -1, s_NotesSize = -1;
		const uint64_t NotesRevision = Update.m_UpdateInfoRevision;
		if(s_NotesRevision != NotesRevision)
		{
			const bool Prepared = TryPrepareQmPopupMarkdown(Update.m_UpdateRelease.m_Notes.c_str(), s_vNotes, [](const qm_md::SBlock &Block, auto &vPrepared) {
				SNoteParagraph Paragraph;
				Paragraph.m_Kind = Block.m_Kind;
				if(Block.m_Kind == qm_md::EBlockKind::BULLET)
					Paragraph.m_Marker = "•";
				else if(Block.m_Kind == qm_md::EBlockKind::NUMBERED)
					Paragraph.m_Marker = std::to_string(Block.m_Number) + ".";
				if(Block.m_Kind == qm_md::EBlockKind::TABLE)
					Paragraph.m_Block = Block;
				else
					Paragraph.m_Text = QmMarkdownBlockText(Block);
				// 发布说明中的链接与设置标记仅作文本，不执行第三方动作。
				if(Block.m_Kind == qm_md::EBlockKind::SETTINGS_BUTTON)
					Paragraph.m_Text = Block.m_SettingsLabel;
				if(Block.m_Kind == qm_md::EBlockKind::HEADING1 || Block.m_Kind == qm_md::EBlockKind::HEADING2 || Block.m_Kind == qm_md::EBlockKind::HEADING3)
					Paragraph.m_FontScale = 1.15f;
				if(Block.m_Kind == qm_md::EBlockKind::QUOTE)
					Paragraph.m_FontScale = ui_token::font::TIP / ui_token::font::BODY;
				if(!Paragraph.m_Text.empty() || Block.m_Kind == qm_md::EBlockKind::SEPARATOR || Block.m_Kind == qm_md::EBlockKind::TABLE)
					vPrepared.push_back(std::move(Paragraph));
			});
			if(Prepared)
			{
				s_NotesRevision = NotesRevision;
				s_NotesWidth = -1;
			}
		}
		const bool CurrentNotesReady = s_NotesRevision == NotesRevision;
		if(CurrentNotesReady && s_vNotes.empty())
		{
			Content.HSplitTop(BodySize * 1.7f, &Row, &Content);
			Label(Row, Localize("No release notes provided"), BodySize, TEXTALIGN_TL);
		}
		else if(CurrentNotesReady)
		{
			// 发布者已提供标题时直接使用，不再叠加同义的“发布说明”标题。
			const auto FirstKind = s_vNotes.front().m_Kind;
			if(FirstKind != qm_md::EBlockKind::HEADING1 && FirstKind != qm_md::EBlockKind::HEADING2 && FirstKind != qm_md::EBlockKind::HEADING3)
			{
				Content.HSplitTop(BodySize * 1.8f, &Row, &Content);
				Label(Row, Localize("Release notes"), BodySize, TEXTALIGN_ML);
			}
			if(s_NotesWidth != Content.w || s_NotesSize != BodySize || s_FontRevision != TextRender()->GlyphAtlasRevision())
			{
				for(auto &Paragraph : s_vNotes)
				{
					const float Size = NoteBody * Paragraph.m_FontScale;
					Paragraph.m_Indent = Paragraph.m_Marker.empty() ? 0.0f : std::min(Content.w * 0.25f, TextRender()->TextWidth(Size, Paragraph.m_Marker.c_str()) + NoteGap);
					if(Paragraph.m_Kind == qm_md::EBlockKind::TABLE)
					{
						Paragraph.m_Table = LayoutQmMarkdownTable(TextRender(), Paragraph.m_Block, std::max(1.0f, Content.w), Size, QM_NOTE_LINE_FACTOR);
						Paragraph.m_Height = Paragraph.m_Table.m_Height + NoteGap;
					}
					else
						Paragraph.m_Height = Paragraph.m_Kind == qm_md::EBlockKind::SEPARATOR ? 1.0f + NoteGap :
															QmWrappedLineCount(TextRender(), Size, Paragraph.m_Text.c_str(), std::max(1.0f, Content.w - Paragraph.m_Indent)) * Size * QM_NOTE_LINE_FACTOR + NoteGap;
				}
				s_NotesWidth = Content.w;
				s_NotesSize = BodySize;
				s_FontRevision = TextRender()->GlyphAtlasRevision();
			}
			for(const auto &Paragraph : s_vNotes)
			{
				Content.HSplitTop(Paragraph.m_Height, &Row, &Content);
				if(Paragraph.m_Kind == qm_md::EBlockKind::SEPARATOR)
				{
					if(s_ScrollRegion.AddRect(Row))
					{
						Row.h = 1.0f;
						DrawRoundedSurface(Ctx, Row, PanelTheme.m_Border, ColorRGBA(), 0.0f);
					}
					continue;
				}
				if(Paragraph.m_Kind == qm_md::EBlockKind::TABLE)
				{
					if(s_ScrollRegion.AddRect(Row))
					{
						Row.h = Paragraph.m_Table.m_Height;
						DrawQmMarkdownTable(this, Ctx, Paragraph.m_Block, Paragraph.m_Table, Row, NoteBody * Paragraph.m_FontScale, QM_NOTE_LINE_FACTOR, PanelTheme.m_Border);
					}
					continue;
				}
				if(Paragraph.m_Indent > 0.0f)
				{
					CUIRect Marker;
					Row.VSplitLeft(Paragraph.m_Indent, &Marker, &Row);
					Label(Marker, Paragraph.m_Marker.c_str(), NoteBody * Paragraph.m_FontScale, TEXTALIGN_TL);
				}
				const ColorRGBA TextColor = TextRender()->GetTextColor();
				if(Paragraph.m_Kind == qm_md::EBlockKind::QUOTE)
					TextRender()->TextColor(TextColor.WithMultipliedAlpha(0.65f));
				Label(Row, Paragraph.m_Text.c_str(), NoteBody * Paragraph.m_FontScale, TEXTALIGN_TL, NoteBody * Paragraph.m_FontScale * (QM_NOTE_LINE_FACTOR - 1.0f));
				TextRender()->TextColor(TextColor);
			}
		}
	}
	s_ScrollRegion.End();
	// 按可用宽度均分按钮；长译文由共享按钮的文本适配处理。
	CUIRect Action, Recheck;
	static CButtonContainer s_Action, s_Recheck;
	const bool Busy = Update.IsUpdateChecking() || Update.IsUpdateDownloading();
	// 缺包时仍可重新检查发布者后补的附件；下载能力由生产包选择器阻断。
	const EQmClientUpdateAction UpdateAction = ResolveQmClientUpdateAction(Busy, Update.m_UpdateReady, Update.m_FetchedQmClientUpdateInfo, Update.m_UpdateCheckFailed, Update.CanDownloadQmClientUpdate());
	const char *pAction = UpdateAction == EQmClientUpdateAction::CANCEL   ? Localize("Cancel") :
			      UpdateAction == EQmClientUpdateAction::INSTALL  ? Localize("Exit and install") :
			      UpdateAction == EQmClientUpdateAction::DOWNLOAD ? Localize("Download update") :
			      UpdateAction == EQmClientUpdateAction::RETRY    ? Localize("Retry") :
										Localize("Check for updates");
	const bool ShowRecheck = UpdateAction == EQmClientUpdateAction::DOWNLOAD;
	const char *pRecheck = Update.m_UpdateReady ? Localize("Discard update") : ShowRecheck ? Localize("Check again") :
												 Localize("New features");
	static ui_widget::SSettingsActionGroupState s_UpdateActionWidths;
	const char *apActions[] = {pAction, pRecheck};
	const auto ActionLayout = ui_widget::PrepareSettingsActionGroup(*Ui(), s_UpdateActionWidths, Buttons, apActions, 2, ResolveSettingsContentMetrics(Buttons.w));
	Action = ActionLayout.m_aButtons[0];
	Recheck = ActionLayout.m_aButtons[1];
	if(ui_widget::PrimaryButton(Ctx, &s_Action, pAction, Action, Update.m_UpdateInstallerStarted))
	{
		if(UpdateAction == EQmClientUpdateAction::CANCEL)
		{
			Update.CancelQmClientUpdate();
		}
		else if(UpdateAction == EQmClientUpdateAction::INSTALL)
			// 走统一的退出确认：显式安装同样要拦住未保存的地图/触控编辑。
			ShowQuitPopup(true);
		else if(UpdateAction == EQmClientUpdateAction::DOWNLOAD)
			Update.RequestQmClientUpdateDownload();
		else
			Update.RequestQmClientUpdateCheck();
	}
	if(ui_widget::SecondaryButton(Ctx, &s_Recheck, pRecheck, Recheck, Update.m_UpdateInstallerStarted))
	{
		if(Update.m_UpdateReady)
			Update.CancelQmClientUpdate();
		else if(ShowRecheck)
			Update.RequestQmClientUpdateCheck();
		else
			ShowQmNewFeaturesPopup();
	}
}
