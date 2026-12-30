/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */

#include "maplayers.h"
#include "menus.h"
#include "qmclient/demo_display.h"
#include "qmclient/demo_ui.h"
#include "qmclient/perf_logging.h"
#include "qmclient/playback_shortcuts.h"
#include "qmclient/pose_capture.h"
#include "qmclient/rank_demo_manifest.h"

#include <base/hash.h>
#include <base/math.h>
#include <base/perf_timer.h>
#include <base/system.h>

#include <engine/client.h>
#include <engine/demo.h>
#include <engine/gfx/image_loader.h>
#include <engine/graphics.h>
#include <engine/keys.h>
#include <engine/shared/json.h>
#include <engine/shared/localization.h>
#include <engine/shared/snapshot.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <generated/client_data.h>

#include <game/client/QmUi/QmAnimResolve.h>
#include <game/client/QmUi/QmCardWikiPanel.h>
#include <game/client/QmUi/QmIconSwap.h>
#include <game/client/QmUi/QmToast.h>
#include <game/client/QmUi/QmWikiDocs.h>
#include <game/client/QmUi/SettingsCard.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiDiscreteSlider.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiKeyHints.h>
#include <game/client/QmUi/UiNavigation.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/console.h>
#include <game/client/components/qmclient/browser_status_layout.h>
#include <game/client/components/qmclient/media_paths.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/client/ui.h>
#include <game/client/ui_listbox.h>
#include <game/localization.h>

#include <zlib.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

using namespace FontIcons;
using namespace std::chrono_literals;

namespace
{
	// 演示浏览器里的确认窗：播放回放、删除选中项共用一条上下文 + 动作枚举，
	// 结果在 RenderDemoBrowserButtons 帧首轮询（取消时什么都不做）。
	enum class EDemoConfirm
	{
		NONE = 0,
		PLAY_DEMO,
		DELETE_SELECTED,
	};
	EDemoConfirm gs_DemoConfirmAction = EDemoConfirm::NONE;
	CUi::SConfirmPopupContext gs_DemoConfirm;
	std::string gs_PendingDemoPath;
	int gs_PendingDemoStorage = IStorage::TYPE_ALL;

	// 需要读原因的错误统一走居中 Alert（不用 Toast：一行放不下、用户要读）。
	void ShowDemoError(CUi *pUi, const char *pMessage)
	{
		if(pUi == nullptr || pMessage == nullptr || pMessage[0] == '\0')
			return;
		static CUi::SMessagePopupContext s_Context;
		if(pUi->IsPopupOpen(&s_Context))
			return;
		str_copy(s_Context.m_aMessage, pMessage);
		s_Context.ErrorColor();
		pUi->ShowPopupMessage(0.0f, 0.0f, &s_Context);
	}

	void ShowDemoConfirm(CUi *pUi, EDemoConfirm Action, const char *pMessage)
	{
		if(pUi == nullptr || pMessage == nullptr || pMessage[0] == '\0')
			return;
		if(gs_DemoConfirmAction != EDemoConfirm::NONE || pUi->IsPopupOpen(&gs_DemoConfirm))
			return;
		gs_DemoConfirm.Reset();
		gs_DemoConfirm.DefaultButtons();
		gs_DemoConfirm.m_Tone = CUi::SConfirmPopupContext::ETone::DANGER;
		str_copy(gs_DemoConfirm.m_aMessage, pMessage);
		pUi->ShowPopupConfirm(pUi->MouseX(), pUi->MouseY(), &gs_DemoConfirm);
		gs_DemoConfirmAction = Action;
	}

	constexpr const char *RANK_DEMO_MANIFEST_URL = "https://ddnet.org/watch/watchable.jsonl";
	constexpr const char *RANK_DEMO_URL_PREFIX = "https://ddnet.org/watch/demos";
	constexpr size_t RANK_DEMO_MAX_MANIFEST_BYTES = 16 * 1024 * 1024;
	constexpr size_t RANK_DEMO_MAX_DOWNLOAD_BYTES = 128 * 1024 * 1024;
	constexpr size_t RANK_DEMO_MAX_UNPACKED_BYTES = 256 * 1024 * 1024;

	// 取该图最新一条 Rank 1 记录：后续的缓存判定与落盘命名都要用完整条目身份，
	// 只拿 demo 名和 ts 无法构造出与 Rank 1 页一致的缓存路径。
	bool FindRankOneDemo(const unsigned char *pData, size_t DataSize, const char *pMapName, qmclient::rank_demo::SEntry &Entry)
	{
		std::vector<qmclient::rank_demo::SEntry> Entries;
		if(!qmclient::rank_demo::ParseManifest(pData, DataSize, Entries))
			return false;
		const qmclient::rank_demo::SEntry *pEntry = qmclient::rank_demo::FindLatest(Entries, pMapName, 1);
		if(pEntry == nullptr)
			return false;
		Entry = *pEntry;
		return true;
	}

	bool IsGzipData(const unsigned char *pData, size_t DataSize)
	{
		return DataSize >= 2 && pData[0] == 0x1f && pData[1] == 0x8b;
	}

	bool HasDemoMagic(const unsigned char *pData, size_t DataSize)
	{
		return DataSize >= 7 && mem_comp(pData, "TWDEMO\0", 7) == 0;
	}

	bool IsStoredDemoValid(IStorage *pStorage, const char *pPath)
	{
		if(pStorage == nullptr || pPath == nullptr || pPath[0] == '\0')
			return false;
		// CSnapshotDelta 每个约 512 KiB，两个值对象放栈上会超过 Windows 默认 1 MiB 栈。
		auto pDelta = std::make_unique<CSnapshotDelta>();
		auto pDeltaSixup = std::make_unique<CSnapshotDelta>();
		auto pDemoPlayer = std::make_unique<CDemoPlayer>(pDelta.get(), pDeltaSixup.get(), false);
		const int Result = pDemoPlayer->Load(pStorage, pPath, IStorage::TYPE_SAVE_OR_ABSOLUTE);
		// CDemoPlayer 析构要求文件已关闭，否则 dbg_assert 在 Release 下也会 abort
		pDemoPlayer->Stop();
		return Result == 0;
	}

	bool UnpackRankDemo(IStorage *pStorage, const char *pSourcePath, const char *pDestinationPath)
	{
		if(pStorage == nullptr || pSourcePath == nullptr || pSourcePath[0] == '\0' || pDestinationPath == nullptr || pDestinationPath[0] == '\0')
			return false;

		char aTempPath[IO_MAX_PATH_LENGTH];
		if(str_format(aTempPath, sizeof(aTempPath), "%s.tmp", pDestinationPath) >= (int)sizeof(aTempPath))
			return false;
		pStorage->RemoveFile(aTempPath, qmclient::media_paths::StorageType(aTempPath));
		const auto RemoveTemp = [&]() { pStorage->RemoveFile(aTempPath, qmclient::media_paths::StorageType(aTempPath)); };

		void *pData = nullptr;
		unsigned DataSize = 0;
		if(!pStorage->ReadFile(pSourcePath, IStorage::TYPE_SAVE_OR_ABSOLUTE, &pData, &DataSize) || pData == nullptr || DataSize == 0)
		{
			free(pData);
			return false;
		}

		if(!IsGzipData(static_cast<const unsigned char *>(pData), DataSize))
		{
			const bool Valid = HasDemoMagic(static_cast<const unsigned char *>(pData), DataSize);
			if(Valid)
			{
				IOHANDLE File = pStorage->OpenFile(aTempPath, IOFLAG_WRITE, IStorage::TYPE_SAVE_OR_ABSOLUTE);
				if(File == nullptr)
				{
					free(pData);
					return false;
				}
				const bool Written = io_write(File, pData, DataSize) == DataSize;
				io_close(File);
				free(pData);
				if(!Written || !pStorage->RenameFile(aTempPath, pDestinationPath, qmclient::media_paths::StorageType(aTempPath)))
				{
					RemoveTemp();
					return false;
				}
				return true;
			}
			free(pData);
			return false;
		}

		z_stream Stream = {};
		Stream.next_in = static_cast<Bytef *>(pData);
		Stream.avail_in = DataSize;
		if(inflateInit2(&Stream, 15 + 32) != Z_OK)
		{
			free(pData);
			return false;
		}

		std::vector<unsigned char> Output;
		Output.resize(std::min<size_t>(std::max<size_t>(static_cast<size_t>(DataSize) * 4, 1024 * 1024), RANK_DEMO_MAX_UNPACKED_BYTES));
		size_t OutputLength = 0;
		int Result = Z_OK;
		while(Result == Z_OK)
		{
			if(OutputLength == Output.size())
			{
				if(Output.size() >= RANK_DEMO_MAX_UNPACKED_BYTES)
				{
					inflateEnd(&Stream);
					free(pData);
					return false;
				}
				Output.resize(std::min(Output.size() * 2, RANK_DEMO_MAX_UNPACKED_BYTES));
			}
			Stream.next_out = Output.data() + OutputLength;
			Stream.avail_out = static_cast<uInt>(std::min<size_t>(Output.size() - OutputLength, 0x40000000));
			Result = inflate(&Stream, Z_NO_FLUSH);
			OutputLength = Output.size() - Stream.avail_out;
		}
		inflateEnd(&Stream);
		free(pData);

		if(Result != Z_STREAM_END || OutputLength > RANK_DEMO_MAX_UNPACKED_BYTES || !HasDemoMagic(Output.data(), OutputLength))
			return false;

		IOHANDLE File = pStorage->OpenFile(aTempPath, IOFLAG_WRITE, IStorage::TYPE_SAVE_OR_ABSOLUTE);
		if(File == nullptr)
			return false;
		const bool Written = io_write(File, Output.data(), OutputLength) == OutputLength;
		io_close(File);
		if(!Written || !pStorage->RenameFile(aTempPath, pDestinationPath, qmclient::media_paths::StorageType(aTempPath)))
		{
			RemoveTemp();
			return false;
		}
		return true;
	}

	bool IsScreenshotBrowserFile(const char *pName)
	{
		return str_endswith_nocase(pName, ".png") != nullptr ||
		       str_endswith_nocase(pName, ".jpg") != nullptr ||
		       str_endswith_nocase(pName, ".jpeg") != nullptr ||
		       str_endswith_nocase(pName, ".webp") != nullptr;
	}

	const char *DemoBrowserListColumnLabel(bool BrowsingScreenshots)
	{
		return BrowsingScreenshots ? Localize("Screenshot") : Localize("Demo");
	}

	void FormatBrowserFileSize(int64_t SizeBytes, char *pBuf, size_t BufSize)
	{
		const float SizeKiB = SizeBytes / 1024.0f;
		if(SizeKiB > 1024.0f)
			str_format(pBuf, BufSize, Localize("%.2f MiB"), SizeKiB / 1024.0f);
		else
			str_format(pBuf, BufSize, Localize("%.2f KiB"), SizeKiB);
	}

}

void CMenus::RenderDemoCard(const CUIRect &Rect, bool Popup)
{
	// 弹窗走 qm_ui_layer_* 浮层底色；回放 HUD / 剪辑工作台是界面面板，走界面表面
	// qm_ui_color / qm_ui_opacity，和计分板、设置页保持同一套颜色语义。
	// 两者共用静态边框、圆角，不再额外铺投影。
	ColorRGBA Surface;
	ColorRGBA Border;
	if(Popup)
	{
		const SUiTheme Theme = ResolveConfiguredSecondaryPanelTheme();
		Surface = Theme.m_Surface;
		Border = Theme.m_Border;
	}
	else
	{
		Surface = ResolveConfiguredInterfaceSurface();
		Border = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmUiCardBorderColor, true));
	}
	if(Ui()->GaussianBlurScopeActive() && Surface.a > 0.0f && Surface.a < 1.0f)
		Ui()->RenderGaussianBlur(Rect, 1.0f, IGraphics::CORNER_ALL, ui_token::radius::CARD);
	CUiScopedGaussianBlurSuppression BlurSuppression(Ui());
	DrawRoundedSurface(Ui(), Rect, Surface, ResolveUiStaticBorder(Border), ui_token::radius::CARD,
		ResolveUiStaticBorderWidth(ResolveSettingsCardBorderWidth(1.0f, Ui()->PixelSize())));
}

void CMenus::RenderDemoDisplaySettings(CUIRect View, bool Enabled, bool WithToggles, CConfig *pExportOptions)
{
	CConfig &Config = pExportOptions ? *pExportOptions : g_Config;
	CUiScopedGaussianBlurSuppression BlurSuppression(Ui());
	const auto Metrics = ResolveSettingsContentMetrics(View.w);
	if(pExportOptions)
	{
		// 导出弹窗里的「回放显示」和设置卡片共用同一份头部几何与标题字号。
		const float Scale = std::max(0.01f, Metrics.m_UiScale);
		const SSettingsCardFrame Frame = qm_demo_ui::BuildSettingsGroupFrame(View, Metrics, 3, Localize("Demo display"), "demo-export-display");
		View.Draw(ui_token::color::SURFACE_HIGHLIGHT, IGraphics::CORNER_ALL, ui_token::settings::CARD_RADIUS * Scale);
		Ui()->DoLabel(&Frame.m_TitleRect, Localize("Demo display"), ui_token::font::TITLE * Scale, TEXTALIGN_ML, {.m_MaxWidth = Frame.m_TitleRect.w, .m_EllipsisAtEnd = true});
		View = Frame.m_ContentRect;
	}
	else
	{
		View.Draw(ui_token::color::SURFACE_HIGHLIGHT, IGraphics::CORNER_ALL, ui_token::radius::BASE);
		View.Margin(ui_token::settings::CARD_PADDING, &View);
		CUIRect Row;
		View.HSplitTop(ui_token::settings::CARD_HEADER_TITLE_HEIGHT, &Row, &View);
		Ui()->DoLabel(&Row, Localize("Demo display"), ui_token::font::HEADLINE, TEXTALIGN_ML);
		View.HSplitTop(ui_token::settings::CARD_HEADER_GAP, nullptr, &View);
	}
	const float LabelFontSize = Metrics.m_BodySize;
	const float SegmentFontSize = Metrics.m_SmallSize;
	CUIRect Row;

	const float RowHeight = Metrics.m_LineHeight;
	const float RowGap = Metrics.m_LineSpacing;
	// 三组段选使用胶囊滑块：整排是一条深色轨道，选中项由滑动胶囊指示。
	// 槽位仍按等宽均分，长标签由绘制层裁切，不在窄视口退化成下拉框。
	const auto Segments = [&](const char *pLabel, int *pValue, const char *const *ppLabels, int Count, CButtonContainer *pButtons, bool Available = true) {
		CUIRect Label, Options;
		View.HSplitTop(RowHeight, &Row, &View);
		View.HSplitTop(RowGap, nullptr, &View);
		Row.VSplitLeft(std::min(116.0f, Row.w * 0.27f), &Label, &Options);
		Ui()->DoLabel(&Label, pLabel, LabelFontSize, TEXTALIGN_ML, {.m_MaxWidth = Label.w - 4.0f});

		CUIRect Slots[8];
		const float Gap = std::min(ui_token::spacing::XS, Options.w / (2.0f * Count));
		const float SlotWidth = (Options.w - Gap * (Count - 1)) / Count;
		for(int i = 0; i < Count; ++i)
			Slots[i] = {Options.x + (SlotWidth + Gap) * i, Options.y, SlotWidth, Options.h};

		const auto Style = CapsuleTabBarStyleFor(ResolveConfiguredControlSurface());
		const uint64_t Group = MakeUiScopeHash("demo_display_segments") ^ reinterpret_cast<uint64_t>(pButtons);
		const IUiContext TabCtx = TabBarUiContext();
		ui_widget::CapsuleTabBarChrome(TabCtx, Group, Slots, Count, Available ? *pValue : -1, Style);
		const ui_widget::SCapsuleTabBarIndicator Indicator = ui_widget::CapsuleTabBarIndicatorFor(Group);

		const bool InputEnabled = Enabled && !Ui()->IsPopupOpen() && Available;
		for(int i = 0; i < Count; ++i)
		{
			bool Clicked = false;
			if(InputEnabled)
			{
				Clicked = DoButton_MenuTab(&pButtons[i], ppLabels[i], *pValue == i, &Slots[i], IGraphics::CORNER_ALL, nullptr, nullptr, nullptr, nullptr, Slots[i].h * 0.5f, nullptr, nullptr, SegmentFontSize, true) != 0;
			}
			else
			{
				const ColorRGBA PreviousColor = TextRender()->GetTextColor();
				TextRender()->TextColor(!Available ? ui_token::color::TEXT_DISABLED : ui_widget::CapsuleTabBarLabelColor(TabCtx, Indicator, &Slots[i], Slots[i], *pValue == i, Style.m_ActiveLabelColor, Style.m_InactiveLabelColor));
				Ui()->DoLabel(&Slots[i], ppLabels[i], SegmentFontSize, TEXTALIGN_MC, {.m_MaxWidth = Slots[i].w - 4.0f});
				TextRender()->TextColor(PreviousColor);
			}
			if(Clicked)
				*pValue = i;
			GameClient()->m_Tooltips.DoToolTipForRect(&pButtons[i], &Slots[i], ppLabels[i], 220.0f);
		}
	};
	static CButtonContainer s_aDirectionButtons[4], s_aStrongWeakButtons[3], s_aScopeButtons[5];
	const char *apDirection[] = {Localize("None", "Show players' key presses"), Localize("Others", "Show players' key presses"), Localize("All", "Show players' key presses"), Localize("Own", "Show players' key presses")};
	Segments(Localize("Show key presses"), &Config.m_QmDemoShowDirection, apDirection, std::size(apDirection), s_aDirectionButtons);
	const char *apStrength[] = {Localize("Off"), Localize("Icons"), Localize("Icon and number")};
	Segments(Localize("Strong Weak Hook"), &Config.m_QmDemoShowStrongWeak, apStrength, std::size(apStrength), s_aStrongWeakButtons);
	const char *apScope[] = {Localize("Self"), Localize("Others"), Localize("Strong hook"), Localize("Weak hook"), Localize("All")};
	Segments(Localize("Hook strength scope"), &Config.m_QmDemoStrongWeakScope, apScope, std::size(apScope), s_aScopeButtons);

	// 渲染回放弹窗的 HUD 与聊天开关由主区提供，显示分组内不重复绘制。
	if(!WithToggles)
		return;

	// 开关行与服务器筛选共用文本胶囊按钮：选中态由胶囊底色与描边表达，不再画圆形开关。
	IUiContext Context = SettingsUiContext("demo_display", Metrics.m_UiScale);
	View.HSplitTop(RowHeight, &Row, &View);
	static int s_aToggleIds[4];
	const auto ChipToggle = [&](int Index, CUIRect Rect, const char *pLabel, int *pValue) {
		const bool Selected = *pValue != 0;
		if(ui_widget::FilterChip(Context, &s_aToggleIds[Index], Rect, pLabel, Selected, Enabled, LabelFontSize))
		{
			*pValue = Selected ? 0 : 1;
			return true;
		}
		return false;
	};
	const bool ViewMode = GameClient()->ReplaySessionStatus().ViewMode();
	const auto Bindings = qm_demo_display::ConfigBindings(Config, ViewMode);
	const int CellCount = ViewMode ? 4 : 3;
	CUIRect Cells[4];
	const float Gap = std::min(ui_token::spacing::SM, Row.w * 0.02f);
	const float CellWidth = (Row.w - (CellCount - 1) * Gap) / CellCount;
	for(int i = 0; i < CellCount; ++i)
		Cells[i] = {Row.x + (CellWidth + Gap) * i, Row.y, CellWidth, Row.h};
	ChipToggle(0, Cells[0], Localize("Show ingame HUD"), Bindings.m_pHud);
	ChipToggle(1, Cells[1], Localize("Show chat"), Bindings.m_pChat);
	int Cell = 2;
	if(ViewMode)
	{
		// 查看模式的回放音效按来源分开：Rank 1 默认开，影子回放默认关。
		int *pSound = GameClient()->m_RankGhost.ViewIsRankReplay() ? &Config.m_QmRankGhostViewFeedback : &Config.m_QmGhostViewFeedback;
		ChipToggle(Cell, Cells[Cell], Localize("Sound"), pSound);
		Cell++;
	}
	int EntityLayer = g_Config.m_ClOverlayEntities != 0;
	if(ChipToggle(Cell, Cells[Cell], Localize("Show entity layer"), &EntityLayer))
		g_Config.m_ClOverlayEntities = EntityLayer ? 100 : 0;
}

IDemoPlayer *CMenus::PlaybackPlayer() const
{
	return GameClient()->ReplaySessionStatus().ViewMode() ? GameClient()->m_RankGhost.ViewPlayer() : DemoPlayer();
}

bool CMenus::PlaybackShortcutsActive(bool IgnoreKeyboardShortcutSetting) const
{
	return !Client()->PoseSessionActive() && !GameClient()->m_PieMenu.IsActive() && !GameClient()->m_GameConsole.IsActive() && m_Popup == POPUP_NONE &&
	       (IgnoreKeyboardShortcutSetting || g_Config.m_ClDemoKeyboardShortcuts) && CLineInput::GetActiveInput() == nullptr &&
	       !Ui()->IsPopupOpen() && !GameClient()->m_Chat.IsActive() && (!GameClient()->ReplaySessionStatus().ViewMode() || !m_MenuActive) &&
	       !GameClient()->m_Spectator.IsActive() && !GameClient()->m_HudEditor.IsActive();
}

bool CMenus::PlaybackDirectionShortcutsActive() const
{
	// 官方 DDNet 把方向键、滚轮倍速与其它回放快捷键放在同一个 cl_demo_keyboard_shortcuts
	// 开关里：关闭后全部停用并交还给绑定层，开启时方向键仍让位于输入框、聊天、控制台与弹层。
	// 查看模式的控制面板只承载鼠标操作与提示，方向键/倍速不应要求面板保持展开。
	if(GameClient()->ReplaySessionStatus().ViewMode())
		return PlaybackShortcutsActive();
	return m_MenuActive && PlaybackShortcutsActive();
}

bool CMenus::ClaimOnlineReplaySpectatorBind(int Key)
{
	if(!GameClient()->ReplaySessionStatus().ViewMode() || GameClient()->m_RankGhost.ViewCameraMode() != CRankGhost::EViewCameraMode::FREE ||
		m_MenuActive || OnlineReplayPopupActive() || Ui()->IsPopupOpen() || GameClient()->m_GameConsole.IsActive() || GameClient()->m_Chat.IsActive() || GameClient()->m_HudEditor.IsActive() ||
		Key <= KEY_UNKNOWN || Key >= KEY_LAST)
		return false;
	const int Mask = CBinds::GetModifierMask(Input()) & ~CBinds::GetModifierMaskOfKey(Key);
	const char *pBind = GameClient()->m_Binds.Get(Key, Mask);
	if(pBind[0] == '\0' && CBinds::AllowsUnmodifiedFallback(Key, Mask))
		pBind = GameClient()->m_Binds.Get(Key, KeyModifier::NONE);
	if(!OnlineReplayHasSpectatorBind(pBind))
		return false;
	m_OnlineReplayShortcutClaims.Claim(Client()->PerfFrame(), Key);
	return true;
}

void CMenus::HandleDemoSeeking(float PositionToSeek, float TimeToSeek, int TickToSeek, bool PreserveClipPreview)
{
	if((PositionToSeek >= 0.0f && PositionToSeek <= 1.0f) || TimeToSeek != 0.0f || TickToSeek >= 0)
	{
		if(!PreserveClipPreview)
			m_DemoCuts.m_Preview.Reset();
		if(GameClient()->ReplaySessionStatus().ViewMode())
		{
			if(TickToSeek >= 0)
				PlaybackPlayer()->SetPos(TickToSeek);
			else if(TimeToSeek != 0.0f)
				PlaybackPlayer()->SeekTime(TimeToSeek);
			else
				PlaybackPlayer()->SeekPercent(PositionToSeek);
			if(PositionToSeek == 1.0f)
				PlaybackPlayer()->Pause();
			return;
		}
		GameClient()->m_Chat.Reset();
		GameClient()->m_DamageInd.OnReset();
		GameClient()->m_InfoMessages.OnReset();
		GameClient()->m_Particles.OnReset();
		GameClient()->m_Trails.OnReset();
		GameClient()->m_Sounds.OnReset();
		GameClient()->m_Scoreboard.OnReset();
		GameClient()->m_Statboard.OnReset();
		GameClient()->m_SuppressEvents = true;
		if(TickToSeek >= 0)
			PlaybackPlayer()->SetPos(TickToSeek + 1);
		else if(TimeToSeek != 0.0f)
			PlaybackPlayer()->SeekTime(TimeToSeek);
		else
			PlaybackPlayer()->SeekPercent(PositionToSeek);
		GameClient()->m_SuppressEvents = false;

		if(!PlaybackPlayer()->BaseInfo()->m_Paused &&
			!PlaybackPlayer()->BaseInfo()->m_LiveDemo &&
			PositionToSeek == 1.0f)
		{
			PlaybackPlayer()->Pause();
		}
	}
}

bool CMenus::DemoSeekToTick(int Tick)
{
	if(Tick < 0)
		return false;
	HandleDemoSeeking(-1.0f, 0.0f, Tick);
	return PlaybackPlayer()->IsPlaying();
}

void CMenus::DemoSeekTick(IDemoPlayer::ETickOffset TickOffset)
{
	m_DemoCuts.m_Preview.Reset();
	if(GameClient()->ReplaySessionStatus().ViewMode())
	{
		PlaybackPlayer()->SeekTick(TickOffset);
		PlaybackPlayer()->Pause();
		return;
	}
	GameClient()->m_Trails.OnReset();
	GameClient()->m_SuppressEvents = true;
	PlaybackPlayer()->SeekTick(TickOffset);
	GameClient()->m_SuppressEvents = false;
	PlaybackPlayer()->Pause();
}

const char *CMenus::DemoBrowserBaseFolder() const
{
	return m_aDemoBrowserBaseFolder;
}

bool CMenus::DemoBrowserBrowsingScreenshots() const
{
	return m_DemoBrowserSource == DEMO_BROWSER_SOURCE_SCREENSHOTS;
}

bool CMenus::DemoBrowserSupportedFile(const char *pName) const
{
	return DemoBrowserBrowsingScreenshots() ? IsScreenshotBrowserFile(pName) :
						  (str_endswith_nocase(pName, ".demo") != nullptr || str_endswith_nocase(pName, ".poses") != nullptr);
}

void CMenus::SetDemoBrowserSource(EDemoBrowserSource Source)
{
	if(Source < DEMO_BROWSER_SOURCE_DEMOS || Source >= NUM_DEMO_BROWSER_SOURCES)
		return;

	// 来源切换只由菜单栏入口发起，避免目录与选择状态残留。
	m_DemoBrowserSource = Source;
	if(DemoBrowserBrowsingScreenshots() && (g_Config.m_BrDemoSort == SORT_MARKERS || g_Config.m_BrDemoSort == SORT_LENGTH))
		g_Config.m_BrDemoSort = SORT_DATE;
	ResetDemoBrowserFolder();
	m_DemoSearchInput.Clear();
	ResetDemoScreenshotPreview();
	DemolistPopulate(true);
}

void CMenus::ResetDemoBrowserFolder()
{
	const auto Kind = DemoBrowserBrowsingScreenshots() ? qmclient::media_paths::EKind::SCREENSHOTS : qmclient::media_paths::EKind::DEMOS;
	str_copy(m_aDemoBrowserDirectorySetting, qmclient::media_paths::DirectorySetting(g_Config, Kind));
	const std::string Directory = qmclient::media_paths::Directory(Storage(), g_Config, Kind);
	str_copy(m_aDemoBrowserBaseFolder, Directory.c_str());
	str_copy(m_aCurrentDemoFolder, DemoBrowserBaseFolder());
	m_DemolistStorageType = m_aDemoBrowserDirectorySetting[0] == '\0' ? IStorage::TYPE_ALL : IStorage::TYPE_ABSOLUTE;
}

void CMenus::SyncDemoBrowserDirectory()
{
	DemolistPoll();
	const auto Kind = DemoBrowserBrowsingScreenshots() ? qmclient::media_paths::EKind::SCREENSHOTS : qmclient::media_paths::EKind::DEMOS;
	if(str_comp(m_aDemoBrowserDirectorySetting, qmclient::media_paths::DirectorySetting(g_Config, Kind)) == 0)
		return;
	ResetDemoBrowserFolder();
	ResetDemoScreenshotPreview();
	DemolistPopulate(true);
}

void CMenus::RenderDemoPlayer(CUIRect MainView)
{
	SyncDemoBrowserDirectory();
	const bool OnlineReplay = GameClient()->ReplaySessionStatus().ViewMode();
	const bool ControlsActive = OnlineReplay ? GameClient()->m_Spectator.PlaybackControlsActive() : m_MenuActive;
	const uint64_t Generation = OnlineReplay ? GameClient()->m_RankGhost.ViewGeneration() : 0;
	if(m_DemoControlsWereOnline != OnlineReplay || m_OnlineReplayControlsGeneration != Generation)
	{
		m_DemoDisplayExpanded = false;
		m_DemoControlsWereOnline = OnlineReplay;
		m_OnlineReplayControlsGeneration = Generation;
		m_DemoControlsDragOperation = 0;
		m_DemoControlsPositionOffset = vec2(0.0f, 0.0f);
		m_DemoCuts = {};
		m_PrevSeekAmount = -1.0f;
		m_PausedBeforeSeeking = true;
		m_DemoTouchSeeking = false;
		Ui()->SetActiveItem(nullptr);
	}
	const IDemoPlayer::CInfo *pInfo = PlaybackPlayer()->BaseInfo();
	// 回放控制卡的强调色跟随 qm_ui_accent_color；不能再用写死的蓝色。
	const ColorRGBA ReplayAccent = Ui()->QmControlTheme().m_Accent;
	SyncDemoCuts();
	const bool ShowCutControls = !m_DemoCuts.m_Source.empty();
	const int CurrentTick = pInfo->m_CurrentTick - pInfo->m_FirstTick;
	const int TotalTicks = std::max(1, pInfo->m_LastTick - pInfo->m_FirstTick);
	const char *pMarkerSource = PlaybackPlayer()->Filename();
	if(pMarkerSource == nullptr)
		pMarkerSource = "";
	const int FileMarkerCount = std::clamp(pInfo->m_NumTimelineMarkers, 0, (int)std::size(pInfo->m_aTimelineMarkers));
	if(str_comp(m_aDemoRuntimeMarkerSource, pMarkerSource) != 0)
	{
		m_vDemoRuntimeMarkers.clear();
		m_vDemoTimelineMarkers.clear();
		m_DemoMarkerFileCount = -1;
		str_copy(m_aDemoRuntimeMarkerSource, pMarkerSource, sizeof(m_aDemoRuntimeMarkerSource));
	}
	bool MarkersDirty = m_DemoMarkerFileCount != FileMarkerCount;
	if(!MarkersDirty)
	{
		for(int i = 0; i < FileMarkerCount; ++i)
		{
			if(m_aDemoMarkerFileSnapshot[i] != pInfo->m_aTimelineMarkers[i])
			{
				MarkersDirty = true;
				break;
			}
		}
	}
	if(MarkersDirty)
	{
		m_vDemoTimelineMarkers.reserve(FileMarkerCount + m_vDemoRuntimeMarkers.size());
		m_vDemoTimelineMarkers.clear();
		for(int i = 0; i < FileMarkerCount; ++i)
		{
			m_aDemoMarkerFileSnapshot[i] = pInfo->m_aTimelineMarkers[i];
			m_vDemoTimelineMarkers.push_back(pInfo->m_aTimelineMarkers[i]);
		}
		m_DemoMarkerFileCount = FileMarkerCount;
		m_vDemoTimelineMarkers.insert(m_vDemoTimelineMarkers.end(), m_vDemoRuntimeMarkers.begin(), m_vDemoRuntimeMarkers.end());
		std::sort(m_vDemoTimelineMarkers.begin(), m_vDemoTimelineMarkers.end());
		m_vDemoTimelineMarkers.erase(std::unique(m_vDemoTimelineMarkers.begin(), m_vDemoTimelineMarkers.end()), m_vDemoTimelineMarkers.end());
	}
	const std::vector<int> &vTimelineMarkers = m_vDemoTimelineMarkers;

	// When rendering a demo and starting paused, render the pause indicator permanently.
#if defined(CONF_VIDEORECORDER)
	const bool VideoRendering = IVideo::Current() != nullptr;
	bool InitialVideoPause = VideoRendering && m_LastPauseChange < 0.0f && pInfo->m_Paused;
#else
	const bool VideoRendering = false;
	bool InitialVideoPause = false;
#endif

	// 普通 demo、Rank 1 查看回放与影子回放共用同一条左上角操作提示；
	// 键帽和文案由 UiKeyHints 统一绘制，不再把按键塞进一个文本串里。
	if(!VideoRendering && m_Popup == POPUP_NONE)
	{
		ui_widget::SKeyHintItem aHints[8];
		int HintCount = 0;
		const char *pToggleHud = ControlsActive ? Localize("Hide HUD") : Localize("Show HUD");
		if(OnlineReplay)
		{
			aHints[HintCount++] = {"R", pToggleHud};
			aHints[HintCount++] = {"ESC", Localize("Ingame Menu", "Predefined touch button behaviors")};
		}
		else
			aHints[HintCount++] = {"ESC", pToggleHud};
		// 控制面板收起时只保留开关/菜单快捷键；普通回放与影子回放一致。
		if(g_Config.m_ClDemoKeyboardShortcuts && ControlsActive)
		{
			aHints[HintCount++] = {"SPACE", Localize("Play/Pause")};
			aHints[HintCount++] = {"", Localize("Rewind / Fast forward"), EQmIcon::ARROW_LEFT, FONT_ICON_CHEVRON_LEFT, EQmIcon::ARROW_RIGHT, FONT_ICON_CHEVRON_RIGHT};
			aHints[HintCount++] = {"", Localize("Playback speed"), EQmIcon::CHEVRON_UP, FONT_ICON_CHEVRON_UP, EQmIcon::CHEVRON_DOWN, FONT_ICON_CHEVRON_DOWN};
		}
		constexpr float Padding = ui_token::spacing::SM;
		constexpr float FontSize = ui_token::font::SMALL * 0.8f;
		const IUiContext HintCtx = ui_widget::ControlContext(Ui());
		const float MaxHintWidth = std::max(0.0f, MainView.w - 2.0f * Padding);
		const float HintWidth = std::min(ui_widget::MeasureKeyHintPill(HintCtx, aHints, HintCount, FontSize), MaxHintWidth);
		const float HintHeight = ui_widget::KeyHintHeight(FontSize);
		const CUIRect Hint{MainView.x + Padding, MainView.y + Padding, HintWidth, HintHeight};
		ui_widget::DrawKeyHintPill(HintCtx, Hint, aHints, HintCount, FontSize);
	}

	const auto &&UpdateLastPauseChange = [&]() {
		// Immediately hide the pause indicator when unpausing the initial pause when rendering a demo.
		m_LastPauseChange = InitialVideoPause ? 0.0f : Client()->GlobalTime();
		InitialVideoPause = false;
	};
	const auto &&UpdateLastSpeedChange = [&]() {
		m_LastSpeedChange = Client()->GlobalTime();
	};

	// threshold value, accounts for slight inaccuracy when setting demo position
	constexpr int Threshold = 10;
	const auto &&FindPreviousMarkerPosition = [&]() {
		for(int i = (int)vTimelineMarkers.size() - 1; i >= 0; i--)
		{
			const int MarkerTick = vTimelineMarkers[i] - pInfo->m_FirstTick;
			if(MarkerTick < CurrentTick && absolute(MarkerTick - CurrentTick) > Threshold)
				return (float)MarkerTick / TotalTicks;
		}
		return 0.0f;
	};
	const auto &&FindNextMarkerPosition = [&]() {
		for(int Marker : vTimelineMarkers)
		{
			const int MarkerTick = Marker - pInfo->m_FirstTick;
			if(MarkerTick > CurrentTick && absolute(MarkerTick - CurrentTick) > Threshold)
				return (float)MarkerTick / TotalTicks;
		}
		return 1.0f;
	};

	static constexpr float SKIP_DURATIONS_SECONDS[] = {0.1f, 0.5f, 1.0f, 5.0f, 10.0f, 30.0f, 60.0f, 5.0f * 60.0f, 10.0f * 60.0f};
	static constexpr const char *SKIP_DURATIONS_STRINGS[] = {"0.1", "0.5", "1", "5", "10", "30", "1", "5", "10"};
	static_assert(SKIP_DURATIONS_SECONDS[DEFAULT_SKIP_DURATION_INDEX] == 5.0f);
	static_assert(std::size(SKIP_DURATIONS_SECONDS) == std::size(SKIP_DURATIONS_STRINGS));

	const float DemoLengthSeconds = TotalTicks / static_cast<float>(Client()->GameTickSpeed());
	int NumDurationLabels = 0;
	for(size_t i = 0; i < std::size(SKIP_DURATIONS_SECONDS); ++i)
	{
		if(SKIP_DURATIONS_SECONDS[i] >= DemoLengthSeconds)
			break;
		NumDurationLabels = i + 1;
	}
	if(NumDurationLabels < 2)
	{
		m_SkipDurationIndex = 0;
	}
	else if(m_SkipDurationIndex >= NumDurationLabels)
	{
		m_SkipDurationIndex = NumDurationLabels - 1;
	}

	// handle keyboard shortcuts independent of active menu
	float PositionToSeek = -1.0f;
	float TimeToSeek = 0.0f;
	// 单帧步进是即时跳转（不走 PositionToSeek），末帧回卷必须知道本帧已经步进过。
	bool TickSteppedThisFrame = false;
	const bool ShortcutsActive = PlaybackShortcutsActive();
	const bool DirectionShortcutsActive = PlaybackDirectionShortcutsActive();
	const auto ShortcutPressed = [&](int Key) {
		// 键表是唯一登记处：表外的键不参与回放快捷键，绑定层也用同一张表让路，
		// 两处口径不会漂移。
		if(Ui()->RenderOnly() || CBinds::IsReservedShortcutChord(CBinds::GetModifierMask(Input())) ||
			!(OnlineReplay ? QmOnlineReplayShortcutKey(Key) : QmPlaybackShortcutKey(Key, ShowCutControls)))
			return false;
		return Input()->KeyPress(Key) && (!OnlineReplay || !m_OnlineReplayShortcutClaims.Claimed(Client()->PerfFrame(), Key));
	};
	if(ShortcutsActive && !Ui()->RenderOnly())
	{
		const bool Control = Input()->ModifierIsPressed();
		const bool Shift = Input()->ShiftIsPressed();
		if(ShowCutControls && !VideoRendering && !Control && !Shift && !Input()->AltIsPressed() && ShortcutPressed(KEY_P))
			PreviewDemoCut();

		// pause/unpause
		if(!Control && !Shift && !Input()->AltIsPressed() && (ShortcutPressed(KEY_SPACE) || ShortcutPressed(KEY_RETURN) || ShortcutPressed(KEY_KP_ENTER)))
		{
			if(pInfo->m_Paused)
			{
				PlaybackPlayer()->Unpause();
			}
			else
			{
				PlaybackPlayer()->Pause();
			}
			UpdateLastPauseChange();
		}
	}

	// 上下调倍速：与官方一致，受 cl_demo_keyboard_shortcuts 总开关控制。
	if(DirectionShortcutsActive && !Ui()->RenderOnly() && !Input()->ModifierIsPressed() && !Input()->ShiftIsPressed() && !Input()->AltIsPressed())
	{
		if(ShortcutPressed(KEY_UP) || (ControlsActive && ShortcutPressed(KEY_MOUSE_WHEEL_UP)))
		{
			PlaybackPlayer()->AdjustSpeedIndex(+1);
			UpdateLastSpeedChange();
		}
		else if(ShortcutPressed(KEY_DOWN) || (ControlsActive && ShortcutPressed(KEY_MOUSE_WHEEL_DOWN)))
		{
			PlaybackPlayer()->AdjustSpeedIndex(-1);
			UpdateLastSpeedChange();
		}
	}

	// 左右跳转：只使用方向键，遵循 cl_demo_keyboard_shortcuts 总开关。
	if(DirectionShortcutsActive)
	{
		const bool SeekBackward = ShortcutPressed(KEY_LEFT);
		const bool SeekForward = ShortcutPressed(KEY_RIGHT);
		if(SeekBackward)
		{
			if(Input()->ModifierIsPressed())
				PositionToSeek = FindPreviousMarkerPosition();
			else if(Input()->ShiftIsPressed())
			{
				if(m_SkipDurationIndex > 0)
				{
					--m_SkipDurationIndex;
				}
			}
			else
				TimeToSeek = -SKIP_DURATIONS_SECONDS[m_SkipDurationIndex];
		}
		else if(SeekForward)
		{
			if(Input()->ModifierIsPressed())
				PositionToSeek = FindNextMarkerPosition();
			else if(Input()->ShiftIsPressed())
			{
				if(m_SkipDurationIndex < NumDurationLabels - 1)
				{
					++m_SkipDurationIndex;
				}
			}
			else
				TimeToSeek = SKIP_DURATIONS_SECONDS[m_SkipDurationIndex];
		}
	}

	if(ShortcutsActive && CBinds::GetModifierMask(Input()) == KeyModifier::NONE)
	{
		// seek to 0-90%
		const int aSeekPercentKeys[] = {KEY_0, KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7, KEY_8, KEY_9};
		for(unsigned i = 0; i < std::size(aSeekPercentKeys); i++)
		{
			if(ShortcutPressed(aSeekPercentKeys[i]))
			{
				PositionToSeek = i * 0.1f;
				break;
			}
		}

		// seek to the beginning/end
		if(ShortcutPressed(KEY_HOME))
		{
			PositionToSeek = 0.0f;
		}
		else if(ShortcutPressed(KEY_END))
		{
			PositionToSeek = 1.0f;
		}

		// Advance single frame forward/backward with period/comma key
		if(ShortcutPressed(KEY_PERIOD))
		{
			DemoSeekTick(IDemoPlayer::TICK_NEXT);
			TickSteppedThisFrame = true;
		}
		else if(ShortcutPressed(KEY_COMMA))
		{
			DemoSeekTick(IDemoPlayer::TICK_PREVIOUS);
			TickSteppedThisFrame = true;
		}
	}

	const bool DisplayExpanded = m_DemoDisplayExpanded;
	const auto ResolveExpandProgress = [&](const char *pKey, bool Expanded) {
		float Progress = Expanded ? 1.0f : 0.0f;
		if(g_Config.m_QmUiMotionLevel > 0)
		{
			CUiV2AnimationRuntime *pAnimRuntime = &GameClient()->UiRuntimeV2()->AnimRuntime();
			const uint64_t AnimKey = str_quickhash(pKey);
			if(Ui()->AnimationsBlocked())
				Progress = pAnimRuntime->GetValue(AnimKey, EUiAnimProperty::SCALE, Progress);
			else
				Progress = ResolveUiAnimSpringValue(*pAnimRuntime, AnimKey, EUiAnimProperty::SCALE, Progress, ui_token::motion::CARD_LAYOUT_SPRING, 2);
			Progress = std::clamp(Progress, 0.0f, 1.0f);
		}
		return Progress;
	};
	const float DisplayExpandProgress = ResolveExpandProgress("demo-display-expand", DisplayExpanded);
	const bool CameraExpanded = !OnlineReplay && GameClient()->m_DemoCamera.PanelOpen();
	const float CameraExpandProgress = ResolveExpandProgress("demo-camera-expand", CameraExpanded);
	const bool ShowSkipDuration = NumDurationLabels >= 2;
	const float PlayerPanelWidth = std::min(qm_demo_ui::PLAYER_MAX_WIDTH, std::max(0.0f, MainView.w - qm_demo_ui::PLAYER_SCREEN_MARGIN));
	const float DisplayContentWidth = std::max(0.0f, PlayerPanelWidth - 2.0f * qm_demo_ui::PLAYER_MARGIN);
	const float DisplayHeight = qm_demo_ui::DisplaySettingsHeight(DisplayContentWidth);
	const float CutControlsHeight = ShowCutControls ? ui_token::settings::ROW_HEIGHT + ui_token::settings::ROW_GAP : 0.0f;
	const CUIRect PlayerRect = qm_demo_ui::PlayerRect(MainView, CutControlsHeight + (DisplayHeight + ui_token::settings::ROW_GAP) * DisplayExpandProgress, CameraExpandProgress);
	const float SeekBarHeight = qm_demo_ui::SEEK_BAR_HEIGHT;
	char aTransportCurrent[32], aTransportTotal[32];
	const int TickSpeed = Client()->GameTickSpeed();
	const int UiScaleKey = g_Config.m_QmUiScale;
	str_time(qm_demo_clips::ToCentiseconds(CurrentTick, TickSpeed), TIME_HOURS_CENTISECS, aTransportCurrent, sizeof(aTransportCurrent));
	str_time(qm_demo_clips::ToCentiseconds(TotalTicks, TickSpeed), TIME_HOURS_CENTISECS, aTransportTotal, sizeof(aTransportTotal));
	// 时间槽拆成当前时间/分隔符/总时长三段固定槽位：当前时间右对齐，总时长起点固定，
	// 数字变化不会推动右侧总时长；宽度按总时长与界面缩放缓存。
	constexpr int MAX_DROPDOWN_SPEEDS = 12; // DEMO_SPEEDS 中 <= 8x 的档位数
	if(m_DemoTransportCacheTotalTicks != TotalTicks || m_DemoTransportCacheTickSpeed != TickSpeed || m_DemoTransportCacheUiScale != UiScaleKey)
	{
		char aTransportWidest[160];
		str_copy(aTransportWidest, aTransportTotal, sizeof(aTransportWidest));
		for(char *pCh = aTransportWidest; *pCh != '\0'; ++pCh)
		{
			if(*pCh >= '0' && *pCh <= '9')
				*pCh = '8';
		}
		const auto MeasureTimeWidth = [this](const char *pText) {
			// 固定槽位宽度留 1px 余量，避免等宽测量命中行宽边界被自动换行。
			return std::ceil(TextRender()->TextWidth(ui_token::font::CAPTION, pText)) + 1.0f;
		};
		m_DemoCachedCurrentTimeWidth = MeasureTimeWidth(aTransportWidest);
		m_DemoCachedTimeSeparatorWidth = MeasureTimeWidth(" / ");
		m_DemoCachedTotalTimeWidth = MeasureTimeWidth(aTransportTotal);
		m_DemoCachedTimeLabelWidth = m_DemoCachedCurrentTimeWidth + m_DemoCachedTimeSeparatorWidth + m_DemoCachedTotalTimeWidth + ui_token::spacing::XS;
		m_DemoTransportCacheTotalTicks = TotalTicks;
		m_DemoTransportCacheTickSpeed = TickSpeed;
		m_DemoTransportCacheUiScale = UiScaleKey;
	}
	const float TimeLabelWidth = m_DemoCachedTimeLabelWidth;
	char aSpeedDropDownLabel[16];
	str_format(aSpeedDropDownLabel, sizeof(aSpeedDropDownLabel), "×%g", pInfo->m_Speed);
	const int SpeedWidthKey = (int)std::lround(pInfo->m_Speed * 1000.0f);
	if(m_DemoSpeedWidthCacheKey != SpeedWidthKey || m_DemoSpeedWidthCacheUiScale != UiScaleKey)
	{
		float SpeedTextWidth = TextRender()->TextWidth(ui_token::font::SMALL, aSpeedDropDownLabel);
		for(int i = 0; i < MAX_DROPDOWN_SPEEDS && i < (int)std::size(DEMO_SPEEDS); ++i)
		{
			char aBuf[32];
			str_format(aBuf, sizeof(aBuf), "×%g", (float)DEMO_SPEEDS[i]);
			SpeedTextWidth = std::max(SpeedTextWidth, TextRender()->TextWidth(ui_token::font::SMALL, aBuf));
		}
		// 触发器宽度需覆盖最宽档位文案 + 下拉弹层外壳/左右内退/覆盖式滚动条。
		const float SpeedEntryInset = ui_token::dropdown::EntryInsetX(ui_token::font::SMALL, qm_demo_ui::SPEED_DROPDOWN_ENTRY_INSET);
		const float SpeedPopupChrome = CUi::PopupMenuContentInset() + 2.0f * SpeedEntryInset + qm_demo_ui::SPEED_DROPDOWN_BORDER + ui_token::list::OverlayRailReserve();
		m_DemoCachedSpeedDropDownWidth = std::max(qm_demo_ui::SPEED_DROPDOWN_MIN_WIDTH, SpeedTextWidth + SpeedPopupChrome);
		m_DemoSpeedWidthCacheKey = SpeedWidthKey;
		m_DemoSpeedWidthCacheUiScale = UiScaleKey;
	}
	const float SpeedDropDownWidth = m_DemoCachedSpeedDropDownWidth;
	const float ButtonbarHeight = qm_demo_ui::TransportButtonSize(PlayerRect.w, ShowSkipDuration, SpeedDropDownWidth, TimeLabelWidth);
	const float NameBarHeight = ui_token::settings::ROW_HEIGHT;
	const float Margins = qm_demo_ui::CONTROL_MARGIN;

	const bool ShowPauseIndicator = g_Config.m_ClDemoShowPause && (InitialVideoPause || (!VideoRendering && Client()->GlobalTime() - m_LastPauseChange < 0.5f));
	const bool ShowSpeedIndicator = g_Config.m_ClDemoShowSpeed && Client()->GlobalTime() - m_LastSpeedChange < 1.0f;
	if(!ControlsActive)
	{
		// Render pause indicator：复用 Qm 图标字体/图形，不再自绘粗糙的几何三角。
		if(ShowPauseIndicator)
		{
			const float Time = InitialVideoPause ? 0.5f : ((Client()->GlobalTime() - m_LastPauseChange) / 0.5f);
			const float Alpha = (Time < 0.5f ? Time : (1.0f - Time)) * 2.0f;
			if(Alpha > 0.0f)
			{
				const CUIRect *pScreen = Ui()->Screen();
				const float Size = 56.0f + Time * 18.0f;
				CUIRect IconRect = {
					pScreen->x + (pScreen->w - Size) * 0.5f,
					pScreen->y + (pScreen->h - Size) * 0.5f,
					Size,
					Size};
				const bool Paused = pInfo->m_Paused;
				Ui()->DrawQmIcon(IconRect, Paused ? EQmIcon::PAUSE : EQmIcon::PLAY, Paused ? FONT_ICON_PAUSE : FONT_ICON_PLAY,
					ColorRGBA(1.0f, 1.0f, 1.0f, Alpha));
			}
		}

		// Render speed info（上游位置：左下角，退开播放器面板高度）
		if(ShowSpeedIndicator)
		{
			const CUIRect *pScreen = Ui()->Screen();
			char aSpeedBuf[16];
			str_format(aSpeedBuf, sizeof(aSpeedBuf), "×%.2f", pInfo->m_Speed);
			TextRender()->Text(120.0f, pScreen->y + pScreen->h - 120.0f, 60.0f, aSpeedBuf, -1.0f);
		}
	}
	else
	{
		if(m_LastPauseChange > 0.0f)
			m_LastPauseChange = 0.0f;
		if(m_LastSpeedChange > 0.0f)
			m_LastSpeedChange = 0.0f;
	}

	// 播到末尾自动回到开头；但不能覆盖同一帧里玩家自己按下的跳转与单帧步进
	// （Home/End/数字写 PositionToSeek，方向键写 TimeToSeek，句号/逗号立即跳）。
	if(CurrentTick == TotalTicks && !m_DemoCuts.m_Preview.Finished() && PositionToSeek < 0.0f && TimeToSeek == 0.0f && !TickSteppedThisFrame)
	{
		PlaybackPlayer()->Pause();
		PositionToSeek = 0.0f;
		UpdateLastPauseChange();
	}

	if(!ControlsActive)
	{
		m_DemoControlsDragOperation = 0;
		HandleDemoSeeking(PositionToSeek, TimeToSeek);
		return;
	}

	const CUIRect DemoControlsOriginal = PlayerRect;
	CUIRect DemoControls = qm_demo_ui::DraggedPlayerRect(MainView, DemoControlsOriginal, m_DemoControlsPositionOffset.x, m_DemoControlsPositionOffset.y);
	RenderDemoCard(DemoControls);
	std::optional<CUiScopedGaussianBlurSuppression> DemoControlsBlurSuppression(std::in_place, Ui());
	const CUIRect DemoControlsPanel = DemoControls;
	if(OnlineReplay)
		m_OnlineReplayPanelRect = DemoControlsPanel;
	AddMenuHitRegion(DemoControlsPanel);

	CUIRect SeekBar, ButtonBar, NameBar, DisplayBar, CameraBar, TimeRect, CutBar;
	DemoControls.Margin(qm_demo_ui::PLAYER_MARGIN, &DemoControls);
	DemoControls.HSplitTop(NameBarHeight, &NameBar, &DemoControls);
	const CUIRect DemoControlsDragRect = qm_demo_ui::PanelDragRect(DemoControlsPanel, NameBar, Ui()->DirectTouchInput());
	DemoControls.HSplitTop(ui_token::settings::ROW_GAP, nullptr, &DemoControls);
	DemoControls.HSplitTop(SeekBarHeight, &SeekBar, &DemoControls);
	DemoControls.HSplitTop(ui_token::settings::ROW_GAP, nullptr, &DemoControls);
	DemoControls.HSplitTop(ui_token::settings::ROW_HEIGHT, &ButtonBar, &DemoControls);
	if(ShowCutControls)
	{
		DemoControls.HSplitTop(ui_token::settings::ROW_GAP, nullptr, &DemoControls);
		DemoControls.HSplitTop(ui_token::settings::ROW_HEIGHT, &CutBar, &DemoControls);
	}
	if(DisplayExpandProgress > 0.001f)
	{
		DemoControls.HSplitTop(ui_token::settings::ROW_GAP * DisplayExpandProgress, nullptr, &DemoControls);
		DemoControls.HSplitTop(DisplayHeight * DisplayExpandProgress, &DisplayBar, &DemoControls);
	}
	if(CameraExpandProgress > 0.001f)
	{
		DemoControls.HSplitTop(ui_token::settings::ROW_GAP * CameraExpandProgress, nullptr, &DemoControls);
		DemoControls.HSplitTop(qm_demo_ui::CAMERA_HEIGHT * CameraExpandProgress, &CameraBar, &DemoControls);
	}
	ButtonBar.Draw(ui_token::color::SURFACE_HIGHLIGHT, IGraphics::CORNER_ALL, ui_token::radius::BASE);
	const float ControlsGroupWidth = qm_demo_ui::TransportWidth(ButtonbarHeight, ShowSkipDuration, SpeedDropDownWidth, TimeLabelWidth);
	CUIRect ControlsRow = ButtonBar;
	ControlsRow.VMargin(std::max(0.0f, (ControlsRow.w - ControlsGroupWidth) * 0.5f), &ControlsRow);
	ControlsRow.HMargin((ControlsRow.h - ButtonbarHeight) * 0.5f, &ControlsRow);
	ControlsRow.VSplitLeft(TimeLabelWidth, &TimeRect, &ControlsRow);
	if(TimeRect.w > 0.0f)
	{
		SLabelProperties TimeProps;
		TimeProps.m_EnableWidthCheck = false;
		TimeProps.m_DisallowNewline = true;
		CUIRect CurrentRect{TimeRect.x, TimeRect.y, m_DemoCachedCurrentTimeWidth, TimeRect.h};
		CUIRect SeparatorRect{CurrentRect.x + CurrentRect.w, TimeRect.y, m_DemoCachedTimeSeparatorWidth, TimeRect.h};
		CUIRect TotalRect{SeparatorRect.x + SeparatorRect.w, TimeRect.y, m_DemoCachedTotalTimeWidth, TimeRect.h};
		TimeProps.m_MaxWidth = CurrentRect.w;
		Ui()->DoLabel(&CurrentRect, aTransportCurrent, ui_token::font::CAPTION, TEXTALIGN_MR, TimeProps);
		TimeProps.m_MaxWidth = SeparatorRect.w;
		Ui()->DoLabel(&SeparatorRect, " / ", ui_token::font::CAPTION, TEXTALIGN_ML, TimeProps);
		TimeProps.m_MaxWidth = TotalRect.w;
		Ui()->DoLabel(&TotalRect, aTransportTotal, ui_token::font::CAPTION, TEXTALIGN_ML, TimeProps);
	}
	ControlsRow.VSplitLeft(ui_token::spacing::SM, nullptr, &ControlsRow);
	ButtonBar = ControlsRow;

	// handle draggable demo controls
	{
		enum EDragOperation
		{
			OP_NONE,
			OP_DRAGGING,
			OP_CLICKED
		};
		if(!ControlsActive)
			m_DemoControlsDragOperation = OP_NONE;

		bool Clicked;
		bool Abrupted;
		if(int Result = Ui()->DoDraggableButtonLogic(&m_DemoControlsDragOperation, 8, &DemoControlsDragRect, &Clicked, &Abrupted))
		{
			if(m_DemoControlsDragOperation == OP_NONE && Result == 1)
			{
				m_DemoControlsDragInitialMouse = Ui()->MousePos();
				m_DemoControlsDragOperation = OP_CLICKED;
			}

			if(Clicked || Abrupted)
				m_DemoControlsDragOperation = OP_NONE;

			if(m_DemoControlsDragOperation == OP_CLICKED && length(Ui()->MousePos() - m_DemoControlsDragInitialMouse) > 5.0f)
			{
				m_DemoControlsDragOperation = OP_DRAGGING;
				m_DemoControlsDragInitialMouse -= m_DemoControlsPositionOffset;
			}

			if(m_DemoControlsDragOperation == OP_DRAGGING)
			{
				m_DemoControlsPositionOffset = Ui()->MousePos() - m_DemoControlsDragInitialMouse;
				const CUIRect Dragged = qm_demo_ui::DraggedPlayerRect(MainView, DemoControlsOriginal, m_DemoControlsPositionOffset.x, m_DemoControlsPositionOffset.y);
				m_DemoControlsPositionOffset = vec2(Dragged.x - DemoControlsOriginal.x, Dragged.y - DemoControlsOriginal.y);
			}
		}
	}

	// Live button
	if(pInfo->m_LiveDemo)
	{
		CUiScopedGaussianBlurSuppression GaussianBlurSuppression(Ui());
		CUIRect LiveButton;
		SeekBar.VSplitRight(SeekBar.h, &SeekBar, &LiveButton);
		SeekBar.VSplitRight(2.0f, &SeekBar, nullptr);
		static char s_LiveButtonId;
		ui_widget::DrawButtonSurface(ui_widget::ControlContext(Ui()), &s_LiveButtonId, LiveButton);
		TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
		TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT | ETextRenderFlags::TEXT_RENDER_FLAG_NO_OVERSIZE);
		TextRender()->TextColor(pInfo->m_LivePlayback ? ui_token::color::DANGER : ui_token::color::TEXT_DISABLED);
		Ui()->DoLabel_QmIcon(&LiveButton, EQmIcon::CIRCLE, FONT_ICON_CIRCLE, qm_demo_ui::LIVE_ICON_SIZE, TEXTALIGN_MC);
		TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
		TextRender()->SetRenderFlags(0);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
		if(Ui()->DoButtonLogic(&s_LiveButtonId, 0, &LiveButton, BUTTONFLAG_LEFT))
		{
			PositionToSeek = 1.0f;
			PlaybackPlayer()->SetSpeedIndex(DEMO_SPEED_INDEX_DEFAULT);
			UpdateLastSpeedChange();
		}
		GameClient()->m_Tooltips.DoToolTip(&s_LiveButtonId, &LiveButton,
			pInfo->m_LivePlayback ? Localize("Live", "Demo playback") : Localize("Go to Live", "Demo playback"));
	}

	// do seekbar
	{
		// draw seek bar
		const float Rounding = qm_demo_ui::SEEK_ROUNDING;
		SeekBar.Draw(ResolveConfiguredControlSurface(), IGraphics::CORNER_ALL, Rounding);

		// draw filled bar
		float Amount = CurrentTick / (float)TotalTicks;
		CUIRect FilledBar = SeekBar;
		FilledBar.w = 2 * Rounding + (FilledBar.w - 2 * Rounding) * Amount;
		FilledBar.Draw(ReplayAccent.WithAlpha(0.40f), IGraphics::CORNER_ALL, Rounding);

		if(ShowCutControls)
			RenderDemoCutHighlights(SeekBar, Rounding);

		// draw markers（文件自带标记 + 本次回放手动追加的标记）
		for(const int Marker : vTimelineMarkers)
		{
			const float Ratio = (Marker - pInfo->m_FirstTick) / (float)TotalTicks;
			const float MarkerX = Rounding + SeekBar.x + (SeekBar.w - 2 * Rounding) * Ratio;
			const float MarkerWidth = std::max(2.0f, Ui()->PixelSize() * 2.0f);
			Graphics()->TextureClear();
			Graphics()->QuadsBegin();
			Graphics()->SetColor(ui_token::color::SURFACE_SHADOW);
			IGraphics::CQuadItem MarkerShadow(MarkerX - MarkerWidth * 0.5f + 1.0f, SeekBar.y - 3.0f, MarkerWidth, SeekBar.h + 6.0f);
			Graphics()->QuadsDrawTL(&MarkerShadow, 1);
			Graphics()->SetColor(ui_token::color::WARNING);
			IGraphics::CQuadItem MarkerLine(MarkerX - MarkerWidth * 0.5f, SeekBar.y - 3.0f, MarkerWidth, SeekBar.h + 6.0f);
			Graphics()->QuadsDrawTL(&MarkerLine, 1);
			IGraphics::CQuadItem MarkerHead(MarkerX - 4.0f, SeekBar.y - 4.0f, 8.0f, 4.0f);
			Graphics()->QuadsDrawTL(&MarkerHead, 1);
			Graphics()->QuadsEnd();
		}

		CUIRect Playhead{SeekBar.x + Rounding + (SeekBar.w - 2.0f * Rounding) * Amount - 2.0f, SeekBar.y - 2.0f, 4.0f, SeekBar.h + 4.0f};
		Playhead.Draw(ui_token::color::NEUTRAL_WHITE, IGraphics::CORNER_ALL, qm_demo_ui::PLAYHEAD_RADIUS);

		// do the logic
		const auto &&SnapToTimelineMarker = [&](float AmountSeek) {
			if(vTimelineMarkers.empty())
				return AmountSeek;
			const float SnapPixels = 10.0f;
			float ClosestAmount = AmountSeek;
			float ClosestDistance = SnapPixels + 1.0f;
			for(const int Marker : vTimelineMarkers)
			{
				const float MarkerAmount = std::clamp((Marker - pInfo->m_FirstTick) / (float)TotalTicks, 0.0f, 1.0f);
				const float Distance = absolute((MarkerAmount - AmountSeek) * (SeekBar.w - 2 * Rounding));
				if(Distance < ClosestDistance)
				{
					ClosestDistance = Distance;
					ClosestAmount = MarkerAmount;
				}
			}
			return ClosestDistance <= SnapPixels ? ClosestAmount : AmountSeek;
		};

		const bool TouchSeeking = Ui()->CaptureTouchDrag(&m_DemoSeekBarId, &SeekBar);
		if(TouchSeeking && !Ui()->IsActiveItem(&m_DemoSeekBarId))
		{
			m_DemoTouchSeeking = true;
			m_PrevSeekAmount = -1.0f;
			m_PausedBeforeSeeking = pInfo->m_Paused;
			if(!pInfo->m_Paused)
				PlaybackPlayer()->Pause();
			Ui()->SetActiveItem(&m_DemoSeekBarId);
		}
		if(Ui()->CheckActiveItem(&m_DemoSeekBarId))
		{
			if(!Ui()->MouseButton(0))
			{
				if(!m_PausedBeforeSeeking)
				{
					PlaybackPlayer()->Unpause();
				}
				Ui()->SetActiveItem(nullptr);
			}
			else
			{
				float SeekAmount = std::clamp((Ui()->MouseX() - SeekBar.x - Rounding) / (SeekBar.w - 2 * Rounding), 0.0f, 1.0f);
				if(!Input()->ShiftIsPressed())
					SeekAmount = SnapToTimelineMarker(SeekAmount);
				if(Input()->ShiftIsPressed())
				{
					Ui()->SetMouseSlow(true);
				}
				if(absolute(m_PrevSeekAmount - SeekAmount) >= 0.0001f)
				{
					PositionToSeek = m_PrevSeekAmount = SeekAmount;
				}
			}
		}
		else if(Ui()->HotItem() == &m_DemoSeekBarId)
		{
			if(Ui()->MouseButton(0))
			{
				m_PrevSeekAmount = -1.0f;
				m_PausedBeforeSeeking = pInfo->m_Paused;
				if(!pInfo->m_Paused)
				{
					PlaybackPlayer()->Pause();
				}
				Ui()->SetActiveItem(&m_DemoSeekBarId);
			}
		}

		if(Ui()->MouseInside(&SeekBar) && !Ui()->MouseButton(0))
			Ui()->SetHotItem(&m_DemoSeekBarId);

		if(Ui()->HotItem() == &m_DemoSeekBarId)
		{
			const float HoveredAmount = SnapToTimelineMarker(std::clamp((Ui()->MouseX() - SeekBar.x - Rounding) / (SeekBar.w - 2 * Rounding), 0.0f, 1.0f));
			const int HoveredTick = (int)(HoveredAmount * TotalTicks);
			static char s_aHoveredTime[32];
			str_time(qm_demo_clips::ToCentiseconds(HoveredTick, Client()->GameTickSpeed()), TIME_HOURS_CENTISECS, s_aHoveredTime, sizeof(s_aHoveredTime));
			GameClient()->m_Tooltips.DoToolTip(&m_DemoSeekBarId, &SeekBar, s_aHoveredTime);
		}
	}

	bool IncreaseDemoSpeed = false, DecreaseDemoSpeed = false;

	// do buttons
	CUIRect Button;
	const auto NextControl = [&](bool NewGroup) {
		ButtonBar.VSplitLeft(NewGroup ? qm_demo_ui::TRANSPORT_GROUP_GAP : Margins, nullptr, &ButtonBar);
	};

	// combined play and pause button
	ButtonBar.VSplitLeft(ButtonbarHeight, &Button, &ButtonBar);
	static CButtonContainer s_PlayPauseButton;
	// 播放/暂停是同位置双态：有轮廓字重的形变帧条走弹簧，Fill 字重回交叉淡化。
	// 静止态仍由 DrawIconSwapBinding 画原字形，避免帧条与字形字号不一致。
	IUiContext PlayPauseCtx = ui_widget::ControlContext(Ui());
	const ui_widget::SIconSwapBinding PlayPauseIcon = ui_widget::ResolvePlayPauseIconSwapBinding(
		PlayPauseCtx, !pInfo->m_Paused, str_quickhash("demo-playpause"), &s_PlayPauseButton);
	ui_widget::SIconButtonIconDraw PlayPauseDraw{&ui_widget::DrawIconSwapBinding, &PlayPauseIcon};
	if(Ui()->DoButton_QmIcon(&s_PlayPauseButton, EQmIcon::COUNT, nullptr, false, &Button, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, true, ReplayAccent, false, &PlayPauseDraw))
	{
		if(pInfo->m_Paused)
		{
			PlaybackPlayer()->Unpause();
		}
		else
		{
			PlaybackPlayer()->Pause();
		}
		UpdateLastPauseChange();
	}
	GameClient()->m_Tooltips.DoToolTip(&s_PlayPauseButton, &Button, pInfo->m_Paused ? Localize("Play the current demo") : Localize("Pause the current demo"));

	// stop button
	NextControl(false);
	ButtonBar.VSplitLeft(ButtonbarHeight, &Button, &ButtonBar);
	static CButtonContainer s_ResetButton;
	if(Ui()->DoButton_QmIcon(&s_ResetButton, EQmIcon::STOP, FONT_ICON_STOP, false, &Button, BUTTONFLAG_LEFT))
	{
		PlaybackPlayer()->Pause();
		PositionToSeek = 0.0f;
	}
	GameClient()->m_Tooltips.DoToolTip(&s_ResetButton, &Button, Localize("Stop the current demo"));

	// skip time back
	NextControl(true);
	ButtonBar.VSplitLeft(ButtonbarHeight, &Button, &ButtonBar);
	static CButtonContainer s_TimeBackButton;
	if(Ui()->DoButton_QmIcon(&s_TimeBackButton, EQmIcon::BACKWARD, FONT_ICON_BACKWARD, 0, &Button, BUTTONFLAG_LEFT))
	{
		TimeToSeek = -SKIP_DURATIONS_SECONDS[m_SkipDurationIndex];
	}
	GameClient()->m_Tooltips.DoToolTip(&s_TimeBackButton, &Button, Localize("Go back the specified duration"));

	// skip time dropdown
	if(ShowSkipDuration)
	{
		NextControl(false);
		ButtonBar.VSplitLeft(qm_demo_ui::SKIP_DURATION_WIDTH, &Button, &ButtonBar);

		static std::vector<std::string> s_vDurationNames;
		static std::vector<const char *> s_vpDurationNames;
		s_vDurationNames.resize(NumDurationLabels);
		s_vpDurationNames.resize(NumDurationLabels);

		for(int i = 0; i < NumDurationLabels; ++i)
		{
			char aBuf[256];
			if(SKIP_DURATIONS_SECONDS[i] >= 60)
				str_format(aBuf, sizeof(aBuf), Localize("%s min.", "Demo player duration"), SKIP_DURATIONS_STRINGS[i]);
			else
				str_format(aBuf, sizeof(aBuf), Localize("%s sec.", "Demo player duration"), SKIP_DURATIONS_STRINGS[i]);
			s_vDurationNames[i] = aBuf;
			s_vpDurationNames[i] = s_vDurationNames[i].c_str();
		}

		static CUi::SDropDownState s_SkipDurationDropDownState;
		static CScrollRegion s_SkipDurationDropDownScrollRegion;
		s_SkipDurationDropDownState.m_SelectionPopupContext.m_pScrollRegion = &s_SkipDurationDropDownScrollRegion;
		CUi::SDropDownProperties SkipDurationProps;
		SkipDurationProps.m_FontSize = ui_token::font::BODY;
		m_SkipDurationIndex = Ui()->DoDropDown(&Button, m_SkipDurationIndex, s_vpDurationNames.data(), NumDurationLabels, s_SkipDurationDropDownState, SkipDurationProps);
		GameClient()->m_Tooltips.DoToolTip(&s_SkipDurationDropDownState.m_ButtonContainer, &Button, Localize("Change the skip duration"));
	}

	// skip time forward
	NextControl(false);
	ButtonBar.VSplitLeft(ButtonbarHeight, &Button, &ButtonBar);
	static CButtonContainer s_TimeForwardButton;
	if(Ui()->DoButton_QmIcon(&s_TimeForwardButton, EQmIcon::FORWARD, FONT_ICON_FORWARD, 0, &Button, BUTTONFLAG_LEFT))
	{
		TimeToSeek = SKIP_DURATIONS_SECONDS[m_SkipDurationIndex];
	}
	GameClient()->m_Tooltips.DoToolTip(&s_TimeForwardButton, &Button, Localize("Go forward the specified duration"));

	// one tick back
	NextControl(true);
	ButtonBar.VSplitLeft(ButtonbarHeight, &Button, &ButtonBar);
	static CButtonContainer s_OneTickBackButton;
	if(Ui()->DoButton_QmIcon(&s_OneTickBackButton, EQmIcon::BACKWARD_STEP, FONT_ICON_BACKWARD_STEP, 0, &Button, BUTTONFLAG_LEFT))
	{
		DemoSeekTick(IDemoPlayer::TICK_PREVIOUS);
	}
	GameClient()->m_Tooltips.DoToolTip(&s_OneTickBackButton, &Button, Localize("Go back one tick"));

	// one tick forward
	NextControl(false);
	ButtonBar.VSplitLeft(ButtonbarHeight, &Button, &ButtonBar);
	static CButtonContainer s_OneTickForwardButton;
	if(Ui()->DoButton_QmIcon(&s_OneTickForwardButton, EQmIcon::FORWARD_STEP, FONT_ICON_FORWARD_STEP, 0, &Button, BUTTONFLAG_LEFT))
	{
		DemoSeekTick(IDemoPlayer::TICK_NEXT);
	}
	GameClient()->m_Tooltips.DoToolTip(&s_OneTickForwardButton, &Button, Localize("Go forward one tick"));

	// one marker back
	NextControl(true);
	ButtonBar.VSplitLeft(ButtonbarHeight, &Button, &ButtonBar);
	static CButtonContainer s_OneMarkerBackButton;
	if(Ui()->DoButton_QmIcon(&s_OneMarkerBackButton, EQmIcon::BACKWARD_FAST, FONT_ICON_BACKWARD_FAST, 0, &Button, BUTTONFLAG_LEFT))
	{
		PositionToSeek = FindPreviousMarkerPosition();
	}
	GameClient()->m_Tooltips.DoToolTip(&s_OneMarkerBackButton, &Button, Localize("Go back one marker"));

	// one marker forward
	NextControl(false);
	ButtonBar.VSplitLeft(ButtonbarHeight, &Button, &ButtonBar);
	static CButtonContainer s_OneMarkerForwardButton;
	if(Ui()->DoButton_QmIcon(&s_OneMarkerForwardButton, EQmIcon::FORWARD_FAST, FONT_ICON_FORWARD_FAST, 0, &Button, BUTTONFLAG_LEFT))
	{
		PositionToSeek = FindNextMarkerPosition();
	}
	GameClient()->m_Tooltips.DoToolTip(&s_OneMarkerForwardButton, &Button, Localize("Go forward one marker"));

	// add marker
	NextControl(false);
	ButtonBar.VSplitLeft(ButtonbarHeight, &Button, &ButtonBar);
	static CButtonContainer s_AddMarkerButton;
	if(Ui()->DoButton_QmIcon(&s_AddMarkerButton, EQmIcon::PLUS, FONT_ICON_PLUS, 0, &Button, BUTTONFLAG_LEFT))
	{
		const int FileMarkers = std::clamp(pInfo->m_NumTimelineMarkers, 0, (int)std::size(pInfo->m_aTimelineMarkers));
		const int MarkerTick = pInfo->m_CurrentTick;
		const bool Duplicate = std::find(vTimelineMarkers.begin(), vTimelineMarkers.end(), MarkerTick) != vTimelineMarkers.end();
		if(!Duplicate && FileMarkers + (int)m_vDemoRuntimeMarkers.size() < MAX_TIMELINE_MARKERS)
		{
			m_vDemoRuntimeMarkers.push_back(MarkerTick);
			const auto InsertAt = std::lower_bound(m_vDemoTimelineMarkers.begin(), m_vDemoTimelineMarkers.end(), MarkerTick);
			m_vDemoTimelineMarkers.insert(InsertAt, MarkerTick);
		}
	}
	GameClient()->m_Tooltips.DoToolTip(&s_AddMarkerButton, &Button, Localize("Add marker"));

	// speed dropdown（只列 0.1x–8x；倍速按钮仍沿用完整 DEMO_SPEEDS 档位）
	NextControl(true);
	ButtonBar.VSplitLeft(SpeedDropDownWidth, &Button, &ButtonBar);
	const int ExtraSpeedKey = pInfo->m_Speed > 8.0f ? SpeedWidthKey : -1;
	if(m_DemoSpeedNamesExtraKey != ExtraSpeedKey || m_vDemoSpeedNames.size() < (size_t)MAX_DROPDOWN_SPEEDS)
	{
		m_vDemoSpeedNames.clear();
		for(int i = 0; i < MAX_DROPDOWN_SPEEDS && i < (int)std::size(DEMO_SPEEDS); ++i)
		{
			char aBuf[32];
			str_format(aBuf, sizeof(aBuf), "×%g", (float)DEMO_SPEEDS[i]);
			m_vDemoSpeedNames.emplace_back(aBuf);
		}
		if(ExtraSpeedKey >= 0)
			m_vDemoSpeedNames.emplace_back(aSpeedDropDownLabel);
		m_vpDemoSpeedNames.resize(m_vDemoSpeedNames.size());
		for(size_t i = 0; i < m_vDemoSpeedNames.size(); ++i)
			m_vpDemoSpeedNames[i] = m_vDemoSpeedNames[i].c_str();
		m_DemoSpeedNamesExtraKey = ExtraSpeedKey;
	}
	int SpeedSelection = -1;
	for(int i = 0; i < MAX_DROPDOWN_SPEEDS && i < (int)std::size(DEMO_SPEEDS); ++i)
	{
		if(absolute((float)DEMO_SPEEDS[i] - pInfo->m_Speed) < 0.0001f)
			SpeedSelection = i;
	}
	if(SpeedSelection < 0 && ExtraSpeedKey >= 0)
		SpeedSelection = MAX_DROPDOWN_SPEEDS;
	static CUi::SDropDownState s_SpeedDropDownState;
	static CScrollRegion s_SpeedDropDownScrollRegion;
	s_SpeedDropDownState.m_SelectionPopupContext.m_pScrollRegion = &s_SpeedDropDownScrollRegion;
	CUi::SDropDownProperties SpeedProps;
	SpeedProps.m_FontSize = ui_token::font::SMALL;
	const int NewSpeedSelection = Ui()->DoDropDown(&Button, SpeedSelection, m_vpDemoSpeedNames.data(), (int)m_vpDemoSpeedNames.size(), s_SpeedDropDownState, SpeedProps);
	if(NewSpeedSelection != SpeedSelection && NewSpeedSelection >= 0 && NewSpeedSelection < MAX_DROPDOWN_SPEEDS)
	{
		// 同步 m_SpeedIndex，避免后续倍速按钮从旧档位再加减。
		PlaybackPlayer()->SetSpeedIndex(NewSpeedSelection);
		UpdateLastSpeedChange();
	}
	GameClient()->m_Tooltips.DoToolTip(&s_SpeedDropDownState.m_ButtonContainer, &Button, Localize("Playback speed"));

	// slowdown
	NextControl(false);
	ButtonBar.VSplitLeft(ButtonbarHeight, &Button, &ButtonBar);
	static CButtonContainer s_SlowDownButton;
	if(Ui()->DoButton_QmIcon(&s_SlowDownButton, EQmIcon::CHEVRON_DOWN, FONT_ICON_CHEVRON_DOWN, 0, &Button, BUTTONFLAG_LEFT))
		DecreaseDemoSpeed = true;
	GameClient()->m_Tooltips.DoToolTip(&s_SlowDownButton, &Button, Localize("Slow down the demo"));

	// fastforward
	NextControl(false);
	ButtonBar.VSplitLeft(ButtonbarHeight, &Button, &ButtonBar);
	static CButtonContainer s_SpeedUpButton;
	if(Ui()->DoButton_QmIcon(&s_SpeedUpButton, EQmIcon::CHEVRON_UP, FONT_ICON_CHEVRON_UP, 0, &Button, BUTTONFLAG_LEFT))
		IncreaseDemoSpeed = true;
	GameClient()->m_Tooltips.DoToolTip(&s_SpeedUpButton, &Button, Localize("Speed up the demo"));

	const bool CutControlsEnabled = !VideoRendering && m_Popup == POPUP_NONE && !Ui()->IsPopupOpen();
	if(ShowCutControls)
		RenderDemoCutBar(CutBar, ButtonbarHeight, CutControlsEnabled);

	// close button
	NameBar.VSplitRight(NameBarHeight, &NameBar, &Button);
	static CButtonContainer s_ExitButton;
	if(Ui()->DoButton_QmIcon(&s_ExitButton, EQmIcon::CLOSE, FONT_ICON_XMARK, 0, &Button, BUTTONFLAG_LEFT) || (ShortcutPressed(KEY_C) && ShortcutsActive && CBinds::GetModifierMask(Input()) == KeyModifier::NONE))
	{
		if(OnlineReplay)
		{
			GameClient()->m_RankGhost.ViewStop();
			GameClient()->m_Spectator.OnReset();
			return;
		}
		Client()->Disconnect();
		SetMenuPage(PAGE_DEMOS);
		DemolistOnUpdate(false);
	}
	GameClient()->m_Tooltips.DoToolTip(&s_ExitButton, &Button, Localize("Close the demo player"));

	// 仅隐藏控制卡、不结束查看模式；R 再次呼出。
	if(OnlineReplay)
	{
		NameBar.VSplitRight(Margins, &NameBar, nullptr);
		NameBar.VSplitRight(NameBarHeight, &NameBar, &Button);
		static CButtonContainer s_HideHudButton;
		if(Ui()->DoButton_QmIcon(&s_HideHudButton, EQmIcon::EYE_OFF, FONT_ICON_EYE_SLASH, 0, &Button, BUTTONFLAG_LEFT))
			GameClient()->m_Spectator.CloseReplayPanel();
		char aHideHint[128];
		str_format(aHideHint, sizeof(aHideHint), "%s (R)", Localize("Hide HUD"));
		GameClient()->m_Tooltips.DoToolTip(&s_HideHudButton, &Button, aHideHint);
	}

	// toggle keyboard shortcuts button
	NameBar.VSplitRight(Margins, &NameBar, nullptr);
	NameBar.VSplitRight(NameBarHeight, &NameBar, &Button);
	static CButtonContainer s_KeyboardShortcutsButton;
	const bool KeyboardShortcutsEnabled = g_Config.m_ClDemoKeyboardShortcuts != 0;
	if(Ui()->DoButton_QmIcon(&s_KeyboardShortcutsButton, EQmIcon::KEYBOARD, FONT_ICON_KEYBOARD, KeyboardShortcutsEnabled ? 1 : 0, &Button, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, true, std::nullopt, true))
		g_Config.m_ClDemoKeyboardShortcuts ^= 1;
	char aShortcutHint[1024];
	str_format(aShortcutHint, sizeof(aShortcutHint), "%s\n← / → · %s / %s\n↓ / ↑ · %s / %s",
		Localize("Toggle keyboard shortcuts"), Localize("Go back the specified duration"), Localize("Go forward the specified duration"),
		Localize("Slow down the demo"), Localize("Speed up the demo"));
	if(OnlineReplay)
	{
		char aOnlineHint[256];
		str_format(aOnlineHint, sizeof(aOnlineHint), "\nESC · %s\nR · %s", Localize("Ingame Menu", "Predefined touch button behaviors"), Localize("Hide HUD"));
		str_append(aShortcutHint, aOnlineHint);
	}
	if(KeyboardShortcutsEnabled)
	{
		str_append(aShortcutHint, "\nSPACE / K · ");
		str_append(aShortcutHint, Localize("Play/Pause"));
	}
	GameClient()->m_Tooltips.DoToolTip(&s_KeyboardShortcutsButton, &Button, aShortcutHint);

	// auto camera button (only available when it is possible to use)
	if(!OnlineReplay && GameClient()->m_Camera.CanUseAutoSpecCamera())
	{
		NameBar.VSplitRight(Margins, &NameBar, nullptr);
		NameBar.VSplitRight(NameBarHeight, &NameBar, &Button);
		static CButtonContainer s_AutoCameraButton;
		if(Ui()->DoButton_QmIcon(&s_AutoCameraButton, EQmIcon::CAMERA, FONT_ICON_CAMERA, GameClient()->m_Camera.m_AutoSpecCamera ? 1 : 0, &Button, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, true, std::nullopt, true))
		{
			GameClient()->m_Camera.m_AutoSpecCamera = !GameClient()->m_Camera.m_AutoSpecCamera;
		}
		GameClient()->m_Tooltips.DoToolTip(&s_AutoCameraButton, &Button, Localize("Toggle auto camera"));
	}

	NameBar.VSplitRight(Margins, &NameBar, nullptr);
	NameBar.VSplitRight(qm_demo_ui::DEMO_DISPLAY_BUTTON_WIDTH, &NameBar, &Button);
	if(DoButton_Menu(&m_DemoDisplayButton, Localize("Demo display"), CutControlsEnabled ? static_cast<int>(DisplayExpanded) : -1, &Button, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, ui_token::radius::BASE, 0.0f, ui_token::color::NEUTRAL_WHITE, nullptr, ui_token::font::SMALL) && CutControlsEnabled)
	{
		m_DemoDisplayExpanded = !DisplayExpanded;
		if(m_DemoDisplayExpanded && !OnlineReplay)
			GameClient()->m_DemoCamera.SetPanelOpen(false);
	}
	NameBar.VSplitRight(8.0f, &NameBar, nullptr);
	if(DisplayExpandProgress > 0.001f && m_Popup == POPUP_NONE)
	{
		if(DisplayExpandProgress >= 0.999f)
		{
			RenderDemoDisplaySettings(DisplayBar, CutControlsEnabled);
		}
		else
		{
			// 内容按完整面板排版，再用底边固定的裁剪区逐步露出：
			// 高度动画和面板内容不会互相挤压，收起时也能反向滑出。
			CUIRect FullDisplay{
				DisplayBar.x,
				DisplayBar.y - DisplayHeight * (1.0f - DisplayExpandProgress),
				DisplayBar.w,
				DisplayHeight};
			Ui()->ClipEnable(&DisplayBar);
			RenderDemoDisplaySettings(FullDisplay, false);
			Ui()->ClipDisable();
		}
	}

	if(!OnlineReplay)
	{
		NameBar.VSplitRight(qm_demo_ui::CAMERA_BUTTON_WIDTH, &NameBar, &Button);
		if(DoButton_Menu(&m_DemoCameraButton, Localize("Camera path"), CutControlsEnabled ? static_cast<int>(CameraExpanded) : -1, &Button, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, ui_token::radius::BASE, 0.0f, ui_token::color::NEUTRAL_WHITE, nullptr, ui_token::font::SMALL) && CutControlsEnabled)
		{
			GameClient()->m_DemoCamera.SetPanelOpen(!CameraExpanded);
			if(!CameraExpanded)
				m_DemoDisplayExpanded = false;
		}
		NameBar.VSplitRight(8.0f, &NameBar, nullptr);
		if(CameraExpandProgress > 0.001f && m_Popup == POPUP_NONE)
		{
			if(CameraExpandProgress >= 0.999f)
				RenderDemoCameraPanel(CameraBar, CutControlsEnabled);
			else
			{
				CUIRect FullCamera{CameraBar.x, CameraBar.y + CameraBar.h - qm_demo_ui::CAMERA_HEIGHT, CameraBar.w, qm_demo_ui::CAMERA_HEIGHT};
				Ui()->ClipEnable(&CameraBar);
				RenderDemoCameraPanel(FullCamera, false);
				Ui()->ClipDisable();
			}
		}
	}

	char aBuf[IO_MAX_PATH_LENGTH + 128];
	auto &Viewer = GameClient()->m_RankGhost;
	if(const auto *pRun = Viewer.ViewedRun())
	{
		str_format(aBuf, sizeof(aBuf), "%s %s%s#%d  %s  %ss", qmclient::rank_demo::IsTeamEntry(*pRun) ? Localize("Team") : Localize("Solo"),
			pRun->m_Kept ? Localize("History") : "", pRun->m_Kept ? " " : "", pRun->m_Rank, pRun->m_Names.c_str(), pRun->m_Time.c_str());
		char aTask[128];
		if(Viewer.IsBusy() && Viewer.DescribeTask(aTask, sizeof(aTask)))
			str_copy(aBuf, aTask);
	}
	else
	{
		char aDemoName[IO_MAX_PATH_LENGTH];
		PlaybackPlayer()->GetDemoName(aDemoName, sizeof(aDemoName));
		qm_demo_ui::DemoDisplayFilename(aDemoName, aBuf, sizeof(aBuf));
	}
	if(OnlineReplay && NameBar.w >= 2.0f * (NameBarHeight + Margins))
	{
		const bool Enabled = CutControlsEnabled && !Viewer.IsBusy();
		const auto Action = [&](CButtonContainer &Id, EQmIcon Icon, const char *pIcon, const char *pHint) {
			NameBar.VSplitRight(NameBarHeight, &NameBar, &Button);
			NameBar.VSplitRight(Margins, &NameBar, nullptr);
			const bool Clicked = Ui()->DoButton_QmIcon(&Id, Icon, pIcon, 0, &Button, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, Enabled);
			GameClient()->m_Tooltips.DoToolTip(&Id, &Button, pHint);
			return Enabled && Clicked;
		};
		static CButtonContainer s_Locate, s_Previous, s_Next;
		if(Viewer.HasAdjacentRun() && NameBar.w >= 3.0f * (NameBarHeight + Margins))
		{
			if(Action(s_Next, EQmIcon::CHEVRON_RIGHT, FONT_ICON_CHEVRON_RIGHT, Localize("Next replay")))
				Viewer.SwitchRun(1);
			if(Action(s_Previous, EQmIcon::CHEVRON_LEFT, FONT_ICON_CHEVRON_LEFT, Localize("Previous replay")))
				Viewer.SwitchRun(-1);
		}
		if(NameBar.w >= 2.0f * (NameBarHeight + Margins) && Action(s_Locate, EQmIcon::MAP, FONT_ICON_MAP, Localize("Go to current position")))
			Viewer.LocateView();
	}
	SLabelProperties Props;
	Props.m_MaxWidth = NameBar.w;
	Props.m_EllipsisAtEnd = true;
	Props.m_EnableWidthCheck = false;
	Ui()->DoLabel(&NameBar, aBuf, ui_token::font::BODY, TEXTALIGN_ML, Props);

	if(IncreaseDemoSpeed)
	{
		PlaybackPlayer()->AdjustSpeedIndex(+1);
		UpdateLastSpeedChange();
	}
	else if(DecreaseDemoSpeed)
	{
		PlaybackPlayer()->AdjustSpeedIndex(-1);
		UpdateLastSpeedChange();
	}

	HandleDemoSeeking(PositionToSeek, TimeToSeek);
}

bool CMenus::EnsureDemoDate(CDemoItem &Item)
{
	if(Item.m_IsDir)
		return false;
	if(Item.m_DateLoaded)
		return Item.m_DateValid;

	char aBuffer[IO_MAX_PATH_LENGTH];
	str_format(aBuffer, sizeof(aBuffer), "%s/%s", m_aCurrentDemoFolder, Item.m_aFilename);
	time_t Created;
	time_t Modified;
	Item.m_DateValid = Storage()->RetrieveTimes(aBuffer, Item.m_StorageType, &Created, &Modified);
	Item.m_Date = Item.m_DateValid ? Modified : 0;
	Item.m_DateLoaded = true;
	return Item.m_DateValid;
}

bool CMenus::EnsureDemoSize(CDemoItem &Item)
{
	if(Item.m_IsDir)
		return false;
	if(Item.m_SizeLoaded)
		return true;

	char aBuffer[IO_MAX_PATH_LENGTH];
	str_format(aBuffer, sizeof(aBuffer), "%s/%s", m_aCurrentDemoFolder, Item.m_aFilename);
	IOHANDLE File = Storage()->OpenFile(aBuffer, IOFLAG_READ, Item.m_StorageType);
	if(!File)
		return false;

	Item.m_Size = io_length(File);
	Item.m_SizeLoaded = true;
	io_close(File);
	return true;
}

void CMenus::EnsureAllDemoDates()
{
	m_DemoDateFetchCursor = 0;
	m_DemoDateFetchComplete = false;
	SSettingsAdaptiveBudgetInput Input;
	Input.m_FrameId = Client()->PerfFrame();
	str_copy(Input.m_aOperation, SettingsPerfActiveOperation());
	str_copy(Input.m_aPage, "demo_browser");
	str_copy(Input.m_aTab, "metadata");
	str_copy(Input.m_aContext, SettingsPerfContextName());
	Input.m_FrameMsAverage = QmUiCpuMsAverage();
	Input.m_FrameMsP95 = QmUiCpuMsP95();
	Input.m_TargetFrameMs = QmUiTargetFrameMs();
	Input.m_BackgroundBacklog = (int)m_vDemos.size();
	Input.m_WindowActive = true;
	const SSettingsAdaptiveBudgetOutput AdaptiveBudget = BeginSettingsUiFrameScheduler(EFrameSchedulerConsumer::DemoBrowser, "demo_browser", Input);
	AdvanceDemoBrowserMetadata(0, std::max(1, AdaptiveBudget.m_DemoMetadataTokens), "ensure_dates");
}

void CMenus::ResetDemoBrowserMetadataProgress()
{
	m_DemoHeaderFetchCursor = 0;
	m_DemoDateFetchCursor = 0;
	m_DemoHeaderFetchComplete = DemoBrowserBrowsingScreenshots() || !g_Config.m_BrDemoFetchInfo;
	m_DemoDateFetchComplete = g_Config.m_BrDemoSort != SORT_DATE;
}

void CMenus::AdvanceDemoBrowserMetadata(int HeaderBudget, int DateBudget, const char *pTrigger, int VisibleFirst, int VisibleEnd)
{
	const char *pSource = DemoBrowserBrowsingScreenshots() ? "screenshots" : "demos";
	const auto ClampVisibleWindow = [&](int &First, int &End) {
		if(First < 0 || End <= First || m_vpFilteredDemos.empty())
		{
			First = -1;
			End = -1;
			return;
		}
		First = std::min(std::max(First, 0), (int)m_vpFilteredDemos.size());
		End = std::min(std::max(End, First), (int)m_vpFilteredDemos.size());
	};
	ClampVisibleWindow(VisibleFirst, VisibleEnd);
	const bool HasVisibleWindow = VisibleFirst >= 0 && VisibleEnd > VisibleFirst;
	if(!m_DemoHeaderFetchComplete && HeaderBudget > 0 && m_pDemoMetadataJob == nullptr)
	{
		CPerfTimer Timer;
		int Scanned = 0;
		int Done = 0;
		int VisibleScanned = 0;
		int VisibleDone = 0;
		int BackgroundScanned = 0;
		int BackgroundDone = 0;
		int RemainingBudget = HeaderBudget;
		if(HasVisibleWindow)
		{
			for(int i = VisibleFirst; i < VisibleEnd && RemainingBudget > 0; ++i)
			{
				CDemoItem &Item = *m_vpFilteredDemos[i];
				if(!Item.IsDemoFile())
					continue;
				++Scanned;
				++VisibleScanned;
				if(!Item.m_InfosLoaded)
				{
					FetchHeader(Item);
					--RemainingBudget;
				}
				if(Item.m_InfosLoaded)
				{
					++Done;
					++VisibleDone;
				}
			}
		}
		while(m_DemoBrowserMetadataBackgroundAllowed && m_DemoHeaderFetchCursor < m_vDemos.size() && RemainingBudget > 0)
		{
			CDemoItem &Item = m_vDemos[m_DemoHeaderFetchCursor++];
			if(!Item.IsDemoFile())
				continue;
			// 已加载条目也要消耗预算：排序/切列时整表都已完成时不能一帧扫完。
			--RemainingBudget;
			++Scanned;
			++BackgroundScanned;
			if(!Item.m_InfosLoaded)
			{
				FetchHeader(Item);
			}
			if(Item.m_InfosLoaded)
			{
				++Done;
				++BackgroundDone;
			}
		}
		m_DemoHeaderFetchComplete = m_DemoHeaderFetchCursor >= m_vDemos.size();
		if(m_DemoHeaderFetchComplete)
		{
			std::stable_sort(m_vDemos.begin(), m_vDemos.end());
			DemolistOnUpdate(false);
		}
		if(QmPerfEnabled())
		{
			char aPayload[384];
			str_format(aPayload, sizeof(aPayload), "event=demo_browser_header_fetch items_total=%d items_scanned=%d items_done=%d visible_first=%d visible_end=%d visible_scanned=%d visible_done=%d background_scanned=%d background_done=%d remaining=%d budget=%d dur_ms=%.3f trigger=%s source=%s sort=%d fetch_info=%d",
				(int)m_vDemos.size(), Scanned, Done, VisibleFirst, VisibleEnd, VisibleScanned, VisibleDone, BackgroundScanned, BackgroundDone, std::max(0, (int)m_vDemos.size() - (int)m_DemoHeaderFetchCursor), HeaderBudget, Timer.ElapsedMs(), pTrigger, pSource, g_Config.m_BrDemoSort, g_Config.m_BrDemoFetchInfo);
			QmPerfLogPayload("perf/interaction", aPayload, Client(), "demo_browser");
		}
	}

	if(!m_DemoDateFetchComplete && DateBudget > 0)
	{
		CPerfTimer Timer;
		int Scanned = 0;
		int Done = 0;
		int VisibleScanned = 0;
		int VisibleDone = 0;
		int BackgroundScanned = 0;
		int BackgroundDone = 0;
		int RemainingBudget = DateBudget;
		if(HasVisibleWindow)
		{
			for(int i = VisibleFirst; i < VisibleEnd && RemainingBudget > 0; ++i)
			{
				CDemoItem &Item = *m_vpFilteredDemos[i];
				if(Item.m_IsDir)
					continue;
				++Scanned;
				++VisibleScanned;
				if(!Item.m_DateLoaded)
				{
					EnsureDemoDate(Item);
					--RemainingBudget;
				}
				if(Item.m_DateLoaded)
				{
					++Done;
					++VisibleDone;
				}
			}
		}
		while(m_DemoBrowserMetadataBackgroundAllowed && m_DemoDateFetchCursor < m_vDemos.size() && RemainingBudget > 0)
		{
			CDemoItem &Item = m_vDemos[m_DemoDateFetchCursor++];
			if(Item.m_IsDir)
				continue;
			// 同 header：已带回时间的条目也占预算，避免切日期排序列时 O(N) 扫表。
			--RemainingBudget;
			++Scanned;
			++BackgroundScanned;
			if(!Item.m_DateLoaded)
			{
				EnsureDemoDate(Item);
			}
			if(Item.m_DateLoaded)
			{
				++Done;
				++BackgroundDone;
			}
		}
		m_DemoDateFetchComplete = m_DemoDateFetchCursor >= m_vDemos.size();
		if(m_DemoDateFetchComplete)
		{
			std::stable_sort(m_vDemos.begin(), m_vDemos.end());
			DemolistOnUpdate(false);
		}
		if(QmPerfEnabled())
		{
			char aPayload[384];
			str_format(aPayload, sizeof(aPayload), "event=demo_browser_date_fetch items_total=%d items_scanned=%d items_done=%d visible_first=%d visible_end=%d visible_scanned=%d visible_done=%d background_scanned=%d background_done=%d remaining=%d budget=%d dur_ms=%.3f trigger=%s source=%s sort=%d fetch_info=%d",
				(int)m_vDemos.size(), Scanned, Done, VisibleFirst, VisibleEnd, VisibleScanned, VisibleDone, BackgroundScanned, BackgroundDone, std::max(0, (int)m_vDemos.size() - (int)m_DemoDateFetchCursor), DateBudget, Timer.ElapsedMs(), pTrigger, pSource, g_Config.m_BrDemoSort, g_Config.m_BrDemoFetchInfo);
			QmPerfLogPayload("perf/interaction", aPayload, Client(), "demo_browser");
		}
	}
}

void CMenus::DemolistCancelJob()
{
	if(m_pDemoMetadataJob)
	{
		m_pDemoMetadataJob->Abort();
		m_pDemoMetadataJob.reset();
	}
	if(m_pDemoListJob)
	{
		m_pDemoListJob->Abort();
		m_pDemoListJob.reset();
	}
	m_DemoListLoading = false;
}

void CMenus::DemolistPopulate(bool UpdateSelection)
{
	m_DemoListPendingReset = UpdateSelection;
	m_DemoPopulateStartTime = time_get_nanoseconds();
	const char *pBaseFolder = DemoBrowserBaseFolder();
	int NumStoragesWithDemos = 0;
	for(int StorageType = IStorage::TYPE_SAVE; fs_is_relative_path(pBaseFolder) && StorageType < Storage()->NumPaths(); ++StorageType)
	{
		if(Storage()->FolderExists(pBaseFolder, StorageType))
			NumStoragesWithDemos++;
	}
	m_DemolistMultipleStorages = NumStoragesWithDemos > 1;
	// 顶层只有几条虚拟入口，没有目录枚举成本，保持同步即可。
	if(pBaseFolder[0] == '\0' || m_aCurrentDemoFolder[0] == '\0')
	{
		DemolistPopulateSync();
		return;
	}

	DemolistCancelJob();
	const bool SameTarget = m_DemoListLoaded &&
				str_comp(m_aDemoListLoadedFolder, m_aCurrentDemoFolder) == 0 &&
				m_DemoListLoadedStorageType == m_DemolistStorageType &&
				m_DemoListLoadedScreenshots == DemoBrowserBrowsingScreenshots();
	if(!SameTarget)
	{
		// 切目录时不再短暂展示上一个目录的行，避免用户点到已经失效的条目。
		m_vDemos.clear();
		m_vpFilteredDemos.clear();
		m_vDemoSelection.clear();
		m_DemolistSelectedIndex = -1;
		m_DemoSelectionAnchorIndex = -1;
	}
	// 浏览 demo 时不必每次刷新都释放截图缩略图；只有进入/离开截图源时才清一次。
	if(DemoBrowserBrowsingScreenshots() || m_DemoListLoadedScreenshots)
		m_ScreenshotManager.ClearThumbnails(Graphics());
	m_DemoListLoading = true;

	try
	{
		m_pDemoListJob = std::make_shared<qm_demo_list::CListJob>(Storage(), m_DemolistStorageType, m_aCurrentDemoFolder);
	}
	catch(...)
	{
		m_pDemoListJob.reset();
	}
	if(!m_pDemoListJob || !Engine()->TryAddJob(m_pDemoListJob))
	{
		// 作业池拒收或分配失败时回退到同步枚举，功能不因后台失败而不可用。
		m_pDemoListJob.reset();
		DemolistPopulateSync();
	}
}

void CMenus::DemolistPoll()
{
	if(m_pDemoMetadataJob)
	{
		const IJob::EJobState MetadataState = m_pDemoMetadataJob->State();
		if(MetadataState == IJob::STATE_DONE || MetadataState == IJob::STATE_FAILED || MetadataState == IJob::STATE_ABORTED)
		{
			std::shared_ptr<qm_demo_list::CMetadataJob> pFinishedMetadataJob = std::move(m_pDemoMetadataJob);
			m_pDemoMetadataJob.reset();
			if(MetadataState == IJob::STATE_DONE && pFinishedMetadataJob->Succeeded())
				ApplyDemoMetadataResults(pFinishedMetadataJob->TakeResults());
			else
				m_DemoHeaderFetchComplete = false;
		}
	}

	if(!m_pDemoListJob)
		return;
	const IJob::EJobState State = m_pDemoListJob->State();
	if(State != IJob::STATE_DONE && State != IJob::STATE_FAILED && State != IJob::STATE_ABORTED)
		return;

	std::shared_ptr<qm_demo_list::CListJob> pFinishedJob = std::move(m_pDemoListJob);
	m_pDemoListJob.reset();
	if(State == IJob::STATE_DONE && pFinishedJob->Succeeded())
	{
		const bool UpdateSelection = m_DemoListPendingReset;
		m_DemoListPendingReset = false;
		m_DemoListLoading = false;
		DemolistApplyEntries(pFinishedJob->TakeEntries(), UpdateSelection);
		return;
	}

	// 失败、取消或结果不可用时回退同步路径；正常换目录时旧作业已不再被持有，
	// 这里只处理当前请求自身的异常终态。
	m_DemoListLoading = false;
	DemolistPopulateSync();
}

void CMenus::DemolistApplyEntries(std::vector<qm_demo_list::SEntry> &&vEntries, bool UpdateSelection)
{
	m_vDemos.clear();
	m_vDemos.reserve(vEntries.size() + 2);

	const char *pBaseFolder = DemoBrowserBaseFolder();
	for(qm_demo_list::SEntry &Entry : vEntries)
	{
		const char *pName = Entry.m_Name.c_str();
		if(str_comp(pName, ".") == 0 ||
			(str_comp(pName, "..") == 0 && (m_aCurrentDemoFolder[0] == '\0' || (!m_DemolistMultipleStorages && str_comp(m_aCurrentDemoFolder, pBaseFolder) == 0))) ||
			(!Entry.m_IsDir && !DemoBrowserSupportedFile(pName)))
		{
			continue;
		}
		if(m_aCurrentDemoFolder[0] != '\0' && str_comp(pName, "..") != 0 && qmclient::media_paths::Join(m_aCurrentDemoFolder, pName).empty())
			continue;

		CDemoItem Item;
		str_copy(Item.m_aFilename, pName);
		if(Entry.m_IsDir)
		{
			// QmClient：上级目录显示可读文案，代替技术风格的 "../"
			if(str_comp(pName, "..") == 0)
				str_copy(Item.m_aName, Localize("Parent Folder"));
			else
				str_format(Item.m_aName, sizeof(Item.m_aName), "%s/", pName);
			Item.m_Date = 0;
			Item.m_DateLoaded = true;
			Item.m_DateValid = false;
			Item.m_Size = 0;
			Item.m_SizeLoaded = true;
		}
		else
		{
			str_copy(Item.m_aName, pName);
			// 目录枚举已经带回修改时间，列表日期列不再为每个文件单独查询一次。
			Item.m_Date = Entry.m_TimeValid ? Entry.m_TimeModified : 0;
			Item.m_DateLoaded = true;
			Item.m_DateValid = Entry.m_TimeValid;
			Item.m_Size = 0;
			Item.m_SizeLoaded = false;
		}
		Item.m_InfosLoaded = false;
		Item.m_Valid = false;
		Item.m_IsDir = Entry.m_IsDir;
		Item.m_IsLink = false;
		Item.m_StorageType = Entry.m_StorageType;
		m_vDemos.push_back(Item);
	}

	// QmClient: 顶层追加 Rank 1 回放缓存入口（文件存放在 qmclient/content/rank1/demos，不在 demos/ 下建目录）
	if(str_comp(m_aCurrentDemoFolder, pBaseFolder) == 0 && Storage()->FolderExists(CRankGhost::DEMO_CACHE_DIR, IStorage::TYPE_SAVE))
	{
		CDemoItem Item;
		str_copy(Item.m_aFilename, CRankGhost::DEMO_CACHE_DIR);
		str_copy(Item.m_aName, Localize("Rank 1 replays"));
		Item.m_Date = 0;
		Item.m_DateLoaded = true;
		Item.m_DateValid = false;
		Item.m_Size = 0;
		Item.m_SizeLoaded = true;
		Item.m_InfosLoaded = false;
		Item.m_Valid = false;
		Item.m_IsDir = true;
		Item.m_IsLink = true;
		Item.m_StorageType = IStorage::TYPE_SAVE;
		m_vDemos.push_back(Item);
	}

	// Make sure there is a demo item to navigate back to the parent folder, if the folder contents could not be enumerated.
	if(m_vDemos.empty() && (str_comp(m_aCurrentDemoFolder, pBaseFolder) != 0 || m_DemolistMultipleStorages))
	{
		CDemoItem Item;
		str_copy(Item.m_aFilename, "..");
		str_copy(Item.m_aName, Localize("Parent Folder"));
		Item.m_Date = 0;
		Item.m_DateLoaded = true;
		Item.m_DateValid = false;
		Item.m_Size = 0;
		Item.m_SizeLoaded = true;
		Item.m_InfosLoaded = false;
		Item.m_Valid = false;
		Item.m_IsDir = true;
		Item.m_IsLink = false;
		Item.m_StorageType = m_DemolistStorageType;
		m_vDemos.push_back(Item);
	}

	std::stable_sort(m_vDemos.begin(), m_vDemos.end());
	DemolistFinish(UpdateSelection);
}

void CMenus::DemolistFinish(bool UpdateSelection)
{
	if(DemoBrowserBrowsingScreenshots())
	{
		const char *pFolder = m_aCurrentDemoFolder[0] != '\0' ? m_aCurrentDemoFolder : DemoBrowserBaseFolder();
		m_ScreenshotManager.Refresh(Storage(), pFolder, m_DemolistStorageType);
	}
	ResetDemoBrowserMetadataProgress();
	// 列表枚举已经带回修改时间：日期列无需再逐文件查询。
	m_DemoDateFetchComplete = true;
	RefreshFilteredDemos();
	DemolistOnUpdate(UpdateSelection);
	m_DemoListLoading = false;
	m_DemoListLoaded = true;
	str_copy(m_aDemoListLoadedFolder, m_aCurrentDemoFolder);
	m_DemoListLoadedStorageType = m_DemolistStorageType;
	m_DemoListLoadedScreenshots = DemoBrowserBrowsingScreenshots();
	StartDemoMetadataJob();

	if(QmPerfEnabled())
	{
		char aPayload[256];
		const int MetadataRemaining = (m_DemoHeaderFetchComplete ? 0 : (int)m_vDemos.size()) + (m_DemoDateFetchComplete ? 0 : (int)m_vDemos.size());
		const double DurationMs = m_DemoPopulateStartTime == std::chrono::nanoseconds::zero() ? 0.0 : std::chrono::duration<double, std::milli>(time_get_nanoseconds() - m_DemoPopulateStartTime).count();
		str_format(aPayload, sizeof(aPayload), "event=demo_browser_startup items_total=%d items_scanned=%d items_done=%d remaining=%d metadata_remaining=%d budget=%d dur_ms=%.3f trigger=populate source=%s sort=%d fetch_info=%d",
			(int)m_vDemos.size(), (int)m_vDemos.size(), (int)m_vDemos.size(), 0, MetadataRemaining, 0, DurationMs, DemoBrowserBrowsingScreenshots() ? "screenshots" : "demos", g_Config.m_BrDemoSort, g_Config.m_BrDemoFetchInfo);
		QmPerfLogPayload("perf/interaction", aPayload, Client(), "demo_browser");
	}
}

void CMenus::DemolistPopulateSync()
{
	DemolistCancelJob();
	if(DemoBrowserBrowsingScreenshots() || m_DemoListLoadedScreenshots)
		m_ScreenshotManager.ClearThumbnails(Graphics());
	m_vDemos.clear();

	const char *pBaseFolder = DemoBrowserBaseFolder();
	if(pBaseFolder[0] == '\0')
	{
		DemolistFinish(m_DemoListPendingReset);
		m_DemoListPendingReset = false;
		return;
	}

	if(m_aCurrentDemoFolder[0] == '\0')
	{
		{
			CDemoItem Item;
			str_copy(Item.m_aFilename, pBaseFolder);
			str_copy(Item.m_aName, Localize("All combined"));
			Item.m_InfosLoaded = false;
			Item.m_Valid = false;
			Item.m_Date = 0;
			Item.m_DateLoaded = true;
			Item.m_DateValid = false;
			Item.m_Size = 0;
			Item.m_SizeLoaded = true;
			Item.m_IsDir = true;
			Item.m_IsLink = true;
			Item.m_StorageType = IStorage::TYPE_ALL;
			m_vDemos.push_back(Item);
		}

		for(int StorageType = IStorage::TYPE_SAVE; fs_is_relative_path(pBaseFolder) && StorageType < Storage()->NumPaths(); ++StorageType)
		{
			if(Storage()->FolderExists(pBaseFolder, StorageType))
			{
				CDemoItem Item;
				str_copy(Item.m_aFilename, pBaseFolder);
				Storage()->GetCompletePath(StorageType, pBaseFolder, Item.m_aName, sizeof(Item.m_aName));
				str_append(Item.m_aName, "/");
				Item.m_InfosLoaded = false;
				Item.m_Valid = false;
				Item.m_Date = 0;
				Item.m_DateLoaded = true;
				Item.m_DateValid = false;
				Item.m_Size = 0;
				Item.m_SizeLoaded = true;
				Item.m_IsDir = true;
				Item.m_IsLink = true;
				Item.m_StorageType = StorageType;
				m_vDemos.push_back(Item);
			}
		}
		DemolistFinish(m_DemoListPendingReset);
		m_DemoListPendingReset = false;
		return;
	}

	std::vector<qm_demo_list::SEntry> vEntries;
	const bool Success = qm_demo_list::Collect(Storage(), m_DemolistStorageType, m_aCurrentDemoFolder, vEntries) == qm_demo_list::ECollectResult::SUCCESS;
	const bool UpdateSelection = m_DemoListPendingReset;
	m_DemoListPendingReset = false;
	if(!Success)
		vEntries.clear();
	DemolistApplyEntries(std::move(vEntries), UpdateSelection);
}

void CMenus::RefreshFilteredDemos()
{
	m_vpFilteredDemos.clear();
	for(auto &Demo : m_vDemos)
	{
		if(str_find_nocase(Demo.m_aFilename, m_DemoSearchInput.GetString()) || str_find_nocase(Demo.m_aName, m_DemoSearchInput.GetString()))
		{
			m_vpFilteredDemos.push_back(&Demo);
		}
	}
}

CMenus::SDemoSelectionEntry CMenus::DemoSelectionEntryFromItem(const CDemoItem &Item) const
{
	SDemoSelectionEntry Entry{};
	str_copy(Entry.m_aFilename, Item.m_aFilename);
	Entry.m_StorageType = Item.m_StorageType;
	return Entry;
}

bool CMenus::IsDemoItemSelected(const CDemoItem &Item) const
{
	const SDemoSelectionEntry Entry = DemoSelectionEntryFromItem(Item);
	return std::find(m_vDemoSelection.begin(), m_vDemoSelection.end(), Entry) != m_vDemoSelection.end();
}

bool CMenus::IsDemoItemDeletable(const CDemoItem &Item) const
{
	return m_aCurrentDemoFolder[0] != '\0' && (Item.m_StorageType == IStorage::TYPE_SAVE || Item.m_StorageType == IStorage::TYPE_ABSOLUTE) && !Item.m_IsLink && str_comp(Item.m_aFilename, "..") != 0;
}

void CMenus::SetDemoSelectionSingle(int Index)
{
	m_vDemoSelection.clear();

	if(Index < 0 || Index >= (int)m_vpFilteredDemos.size())
	{
		m_DemolistSelectedIndex = -1;
		m_DemoSelectionAnchorIndex = -1;
		m_aCurrentDemoSelectionName[0] = '\0';
		return;
	}

	m_DemolistSelectedIndex = Index;
	m_vDemoSelection.push_back(DemoSelectionEntryFromItem(*m_vpFilteredDemos[Index]));
	m_DemoSelectionAnchorIndex = Index;
	str_copy(m_aCurrentDemoSelectionName, m_vpFilteredDemos[Index]->m_aName);
}

void CMenus::ToggleDemoSelection(int Index)
{
	if(Index < 0 || Index >= (int)m_vpFilteredDemos.size())
		return;

	const SDemoSelectionEntry Entry = DemoSelectionEntryFromItem(*m_vpFilteredDemos[Index]);
	auto It = std::find(m_vDemoSelection.begin(), m_vDemoSelection.end(), Entry);
	if(It != m_vDemoSelection.end())
		m_vDemoSelection.erase(It);
	else
		m_vDemoSelection.push_back(Entry);

	m_DemolistSelectedIndex = Index;
	m_DemoSelectionAnchorIndex = Index;

	if(m_vDemoSelection.empty())
	{
		m_DemolistSelectedIndex = -1;
		m_aCurrentDemoSelectionName[0] = '\0';
		return;
	}

	if(IsValidDemoIndex(m_DemolistSelectedIndex) && !IsDemoItemSelected(*m_vpFilteredDemos[m_DemolistSelectedIndex]))
	{
		for(int DemoIndex = 0; DemoIndex < (int)m_vpFilteredDemos.size(); ++DemoIndex)
		{
			if(IsDemoItemSelected(*m_vpFilteredDemos[DemoIndex]))
			{
				m_DemolistSelectedIndex = DemoIndex;
				break;
			}
		}
	}

	if(IsValidDemoIndex(m_DemolistSelectedIndex))
		str_copy(m_aCurrentDemoSelectionName, m_vpFilteredDemos[m_DemolistSelectedIndex]->m_aName);
}

void CMenus::SelectDemoRange(int StartIndex, int EndIndex, bool Additive)
{
	if(m_vpFilteredDemos.empty())
		return;

	StartIndex = std::clamp(StartIndex, 0, (int)m_vpFilteredDemos.size() - 1);
	EndIndex = std::clamp(EndIndex, 0, (int)m_vpFilteredDemos.size() - 1);

	if(!Additive)
		m_vDemoSelection.clear();

	const int RangeStart = std::min(StartIndex, EndIndex);
	const int RangeEnd = std::max(StartIndex, EndIndex);
	for(int DemoIndex = RangeStart; DemoIndex <= RangeEnd; ++DemoIndex)
	{
		const SDemoSelectionEntry Entry = DemoSelectionEntryFromItem(*m_vpFilteredDemos[DemoIndex]);
		if(std::find(m_vDemoSelection.begin(), m_vDemoSelection.end(), Entry) == m_vDemoSelection.end())
			m_vDemoSelection.push_back(Entry);
	}

	m_DemolistSelectedIndex = EndIndex;
	str_copy(m_aCurrentDemoSelectionName, m_vpFilteredDemos[m_DemolistSelectedIndex]->m_aName);
}

void CMenus::SelectAllDemos()
{
	m_vDemoSelection.clear();

	for(const auto *pDemo : m_vpFilteredDemos)
		m_vDemoSelection.push_back(DemoSelectionEntryFromItem(*pDemo));

	if(m_vDemoSelection.empty())
	{
		m_DemolistSelectedIndex = -1;
		m_DemoSelectionAnchorIndex = -1;
		m_aCurrentDemoSelectionName[0] = '\0';
		return;
	}

	if(m_DemolistSelectedIndex < 0 || m_DemolistSelectedIndex >= (int)m_vpFilteredDemos.size())
		m_DemolistSelectedIndex = 0;

	str_copy(m_aCurrentDemoSelectionName, m_vpFilteredDemos[m_DemolistSelectedIndex]->m_aName);
	m_DemoSelectionAnchorIndex = m_DemolistSelectedIndex;
}

void CMenus::SyncDemoSelection()
{
	const auto &&SelectionEntryExistsInList = [&](const SDemoSelectionEntry &SelectionEntry) {
		for(const auto *pDemo : m_vpFilteredDemos)
		{
			if(pDemo->m_StorageType == SelectionEntry.m_StorageType && str_comp(pDemo->m_aFilename, SelectionEntry.m_aFilename) == 0)
				return true;
		}
		return false;
	};

	m_vDemoSelection.erase(std::remove_if(m_vDemoSelection.begin(), m_vDemoSelection.end(), [&](const SDemoSelectionEntry &SelectionEntry) {
		return !SelectionEntryExistsInList(SelectionEntry);
	}),
		m_vDemoSelection.end());

	if(m_vpFilteredDemos.empty())
	{
		m_vDemoSelection.clear();
		m_DemolistSelectedIndex = -1;
		m_DemoSelectionAnchorIndex = -1;
		m_aCurrentDemoSelectionName[0] = '\0';
		return;
	}

	const auto &&IsValidIndex = [&](int Index) { return Index >= 0 && Index < (int)m_vpFilteredDemos.size(); };

	if(m_vDemoSelection.empty())
	{
		// 截图画廊进入时不预选任何条目：以前这里把第 0 项（通常是 auto 文件夹）
		// 顺手选上，界面一打开就带着一块选中底衬，用户没点过任何东西。
		// 回放列表保持原有的「首项预选」，右侧详情一开始就有内容。
		if(DemoBrowserBrowsingScreenshots())
		{
			m_DemolistSelectedIndex = -1;
			m_DemoSelectionAnchorIndex = -1;
		}
		else
		{
			if(!IsValidIndex(m_DemolistSelectedIndex))
				m_DemolistSelectedIndex = 0;
			if(IsValidIndex(m_DemolistSelectedIndex))
				m_vDemoSelection.push_back(DemoSelectionEntryFromItem(*m_vpFilteredDemos[m_DemolistSelectedIndex]));
		}
	}
	else if(!IsValidIndex(m_DemolistSelectedIndex) || !IsDemoItemSelected(*m_vpFilteredDemos[m_DemolistSelectedIndex]))
	{
		m_DemolistSelectedIndex = -1;
		for(int DemoIndex = 0; DemoIndex < (int)m_vpFilteredDemos.size(); ++DemoIndex)
		{
			if(IsDemoItemSelected(*m_vpFilteredDemos[DemoIndex]))
			{
				m_DemolistSelectedIndex = DemoIndex;
				break;
			}
		}
	}

	if(IsValidIndex(m_DemolistSelectedIndex))
		str_copy(m_aCurrentDemoSelectionName, m_vpFilteredDemos[m_DemolistSelectedIndex]->m_aName);
	else
		m_aCurrentDemoSelectionName[0] = '\0';

	if(!IsValidIndex(m_DemoSelectionAnchorIndex) ||
		!IsDemoItemSelected(*m_vpFilteredDemos[m_DemoSelectionAnchorIndex]))
	{
		m_DemoSelectionAnchorIndex = m_DemolistSelectedIndex;
	}
}

int CMenus::NumSelectedDemos() const
{
	int NumSelected = 0;
	for(const auto *pDemo : m_vpFilteredDemos)
	{
		if(IsDemoItemSelected(*pDemo))
			++NumSelected;
	}
	return NumSelected;
}

int CMenus::NumSelectedDeletableDemos() const
{
	int NumSelectedDeletable = 0;
	for(const auto *pDemo : m_vpFilteredDemos)
	{
		if(IsDemoItemSelected(*pDemo) && IsDemoItemDeletable(*pDemo))
			++NumSelectedDeletable;
	}
	return NumSelectedDeletable;
}

void CMenus::PrepareDemoDeleteTargetsFromSelection()
{
	m_vDemoDeleteTargets.clear();
	for(const auto *pDemo : m_vpFilteredDemos)
	{
		if(!IsDemoItemSelected(*pDemo) || !IsDemoItemDeletable(*pDemo))
			continue;

		SDemoDeleteTarget Target{};
		Target.m_Selection = DemoSelectionEntryFromItem(*pDemo);
		Target.m_IsDir = pDemo->m_IsDir;
		m_vDemoDeleteTargets.push_back(Target);
	}
}

void CMenus::ResetDemoScreenshotPreview()
{
	m_DemoScreenshotPreviewLogged = false;
	m_aDemoScreenshotPreviewFolder[0] = '\0';
	m_DemoScreenshotPreviewSelection = {};
	m_DemoScreenshotPreviewRequest = {};
}

bool CMenus::IsDemoScreenshotPreviewItem(const CDemoItem &Item) const
{
	return str_comp(m_aDemoScreenshotPreviewFolder, m_aCurrentDemoFolder) == 0 &&
	       m_DemoScreenshotPreviewSelection.m_StorageType == Item.m_StorageType &&
	       str_comp(m_DemoScreenshotPreviewSelection.m_aFilename, Item.m_aFilename) == 0;
}

void CMenus::SyncDemoScreenshotPreview()
{
	if(m_DemoScreenshotPreviewSelection.m_aFilename[0] == '\0')
		return;
	if(!DemoBrowserBrowsingScreenshots() || str_comp(m_aDemoScreenshotPreviewFolder, m_aCurrentDemoFolder) != 0)
	{
		ResetDemoScreenshotPreview();
		return;
	}

	for(const CDemoItem *pItem : m_vpFilteredDemos)
	{
		if(IsDemoScreenshotPreviewItem(*pItem))
			return;
	}
	ResetDemoScreenshotPreview();
}

const CQmScreenshotManager::SThumbnail *CMenus::LoadDemoScreenshotPreviewTexture(const CDemoItem &Item)
{
	// 右侧预览复用网格缩略图缓存：解码与缩小都在后台任务里，渲染线程只查缓存，
	// 选中大图不会再在渲染线程同步读盘、解码并上传整张全尺寸纹理。
	if(!IsDemoScreenshotPreviewItem(Item))
	{
		ResetDemoScreenshotPreview();
		str_copy(m_aDemoScreenshotPreviewFolder, m_aCurrentDemoFolder);
		m_DemoScreenshotPreviewSelection = DemoSelectionEntryFromItem(Item);
		m_DemoScreenshotPreviewRequest = time_get_nanoseconds();
	}
	char aPath[IO_MAX_PATH_LENGTH];
	str_format(aPath, sizeof(aPath), "%s/%s", m_aCurrentDemoFolder, Item.m_aFilename);
	const CQmScreenshotManager::SThumbnail *pThumbnail = m_ScreenshotManager.LoadThumbnail(aPath, Item.m_StorageType);
	if(pThumbnail != nullptr && !m_DemoScreenshotPreviewLogged && (pThumbnail->m_Texture.IsValid() || pThumbnail->m_LoadFailed))
	{
		m_DemoScreenshotPreviewLogged = true;
		if(QmPerfEnabled())
		{
			const auto Elapsed = time_get_nanoseconds() - m_DemoScreenshotPreviewRequest;
			const double DurationMs = Elapsed.count() > 0 ? std::chrono::duration<double, std::milli>(Elapsed).count() : 0.0;
			char aPayload[256];
			str_format(aPayload, sizeof(aPayload), "event=demo_browser_preview_load items_total=1 items_scanned=1 items_done=%d remaining=0 budget=1 dur_ms=%.3f trigger=preview source=%s sort=%d fetch_info=%d",
				pThumbnail->m_Texture.IsValid() ? 1 : 0, DurationMs, DemoBrowserBrowsingScreenshots() ? "screenshots" : "demos", g_Config.m_BrDemoSort, g_Config.m_BrDemoFetchInfo);
			QmPerfLogPayload("perf/interaction", aPayload, Client(), "demo_browser");
		}
	}
	return pThumbnail;
}

void CMenus::DemolistOnUpdate(bool Reset)
{
	if(Reset)
	{
		if(m_vpFilteredDemos.empty())
		{
			m_DemolistSelectedIndex = -1;
			m_aCurrentDemoSelectionName[0] = '\0';
		}
		else
		{
			m_DemolistSelectedIndex = 0;
			str_copy(m_aCurrentDemoSelectionName, m_vpFilteredDemos[m_DemolistSelectedIndex]->m_aName);
		}
		m_vDemoSelection.clear();
		m_DemoSelectionAnchorIndex = -1;
	}
	else
	{
		RefreshFilteredDemos();

		// search for selected index
		m_DemolistSelectedIndex = -1;
		int SelectedIndex = -1;
		for(const auto &pItem : m_vpFilteredDemos)
		{
			SelectedIndex++;
			if(str_comp(m_aCurrentDemoSelectionName, pItem->m_aName) == 0)
			{
				m_DemolistSelectedIndex = SelectedIndex;
				break;
			}
		}
	}

	SyncDemoSelection();
	SyncDemoScreenshotPreview();

	if(m_DemolistSelectedIndex >= 0)
		m_DemolistSelectedReveal = true;
}

bool CMenus::FetchHeader(CDemoItem &Item)
{
	if(!Item.IsDemoFile())
		return false;

	if(!Item.m_InfosLoaded)
	{
		char aBuffer[IO_MAX_PATH_LENGTH];
		str_format(aBuffer, sizeof(aBuffer), "%s/%s", m_aCurrentDemoFolder, Item.m_aFilename);
		IOHANDLE File;
		Item.m_Valid = DemoPlayer()->GetDemoInfo(Storage(), aBuffer, Item.m_StorageType, &Item.m_Info, &Item.m_TimelineMarkers, &Item.m_MapInfo, &File);
		Item.m_InfosLoaded = true;

		if(Item.m_Valid && File)
		{
			Item.m_Size = io_length(File);
			Item.m_SizeLoaded = true;
			io_close(File);
		}
	}
	return Item.m_Valid;
}

void CMenus::FetchAllHeaders()
{
	m_DemoHeaderFetchCursor = 0;
	m_DemoHeaderFetchComplete = DemoBrowserBrowsingScreenshots() || !g_Config.m_BrDemoFetchInfo;
	if(g_Config.m_BrDemoSort == SORT_DATE)
	{
		m_DemoDateFetchCursor = 0;
		m_DemoDateFetchComplete = false;
	}
	if(!m_DemoHeaderFetchComplete)
		StartDemoMetadataJob();
	// 后台作业不可用（池拒收/分配失败）时保留逐帧少量读取的兜底，避免完全拿不到长度。
	if(!m_pDemoMetadataJob)
		AdvanceDemoBrowserMetadata(2, g_Config.m_BrDemoSort == SORT_DATE ? 4 : 0, "fetch_info");
}

void CMenus::StartDemoMetadataJob()
{
	if(m_pDemoMetadataJob)
	{
		m_pDemoMetadataJob->Abort();
		m_pDemoMetadataJob.reset();
	}
	if(DemoBrowserBrowsingScreenshots() || !g_Config.m_BrDemoFetchInfo || m_aCurrentDemoFolder[0] == '\0')
	{
		m_DemoHeaderFetchComplete = true;
		return;
	}

	std::vector<qm_demo_list::SMetadataSource> vSources;
	try
	{
		vSources.reserve(m_vDemos.size());
		for(const CDemoItem &Item : m_vDemos)
		{
			if(!Item.IsDemoFile() || Item.m_InfosLoaded)
				continue;
			vSources.push_back({Item.m_aFilename, Item.m_StorageType});
		}
	}
	catch(...)
	{
		m_DemoHeaderFetchComplete = false;
		return;
	}
	if(vSources.empty())
	{
		m_DemoHeaderFetchComplete = true;
		m_DemoHeaderFetchCursor = m_vDemos.size();
		return;
	}

	try
	{
		m_pDemoMetadataJob = std::make_shared<qm_demo_list::CMetadataJob>(DemoPlayer(), Storage(), m_aCurrentDemoFolder, std::move(vSources));
	}
	catch(...)
	{
		m_pDemoMetadataJob.reset();
		m_DemoHeaderFetchComplete = false;
		return;
	}
	if(!m_pDemoMetadataJob || !Engine()->TryAddJob(m_pDemoMetadataJob))
	{
		m_pDemoMetadataJob.reset();
		m_DemoHeaderFetchComplete = false;
		return;
	}
	m_DemoHeaderFetchComplete = false;
}

void CMenus::ApplyDemoMetadataResults(std::vector<qm_demo_list::SMetadataResult> &&vResults)
{
	std::map<std::pair<int, std::string>, CDemoItem *> Items;
	for(CDemoItem &Item : m_vDemos)
	{
		if(Item.IsDemoFile())
			Items.emplace(std::make_pair(Item.m_StorageType, std::string(Item.m_aFilename)), &Item);
	}
	for(const qm_demo_list::SMetadataResult &Result : vResults)
	{
		const auto It = Items.find(std::make_pair(Result.m_StorageType, Result.m_Name));
		if(It == Items.end())
			continue;
		CDemoItem &Item = *It->second;
		Item.m_Valid = Result.m_Valid;
		Item.m_Info = Result.m_Header;
		Item.m_TimelineMarkers = Result.m_TimelineMarkers;
		Item.m_MapInfo = Result.m_MapInfo;
		Item.m_InfosLoaded = true;
		if(Result.m_SizeValid)
		{
			Item.m_Size = Result.m_Size;
			Item.m_SizeLoaded = true;
		}
	}
	m_DemoHeaderFetchComplete = true;
	m_DemoHeaderFetchCursor = m_vDemos.size();
	std::stable_sort(m_vDemos.begin(), m_vDemos.end());
	DemolistOnUpdate(false);
}

void CMenus::FinishRankDemoDownload(bool Success, const char *pMessage)
{
	if(m_aRankDemoManifestPath[0] != '\0')
		Storage()->RemoveFile(m_aRankDemoManifestPath, qmclient::media_paths::StorageType(m_aRankDemoManifestPath));
	if(m_aRankDemoTempPath[0] != '\0')
		Storage()->RemoveFile(m_aRankDemoTempPath, qmclient::media_paths::StorageType(m_aRankDemoTempPath));
	m_pRankDemoManifestRequest = nullptr;
	m_pRankDemoRequest = nullptr;
	m_RankDemoDownloadStage = ERankDemoDownloadStage::IDLE;

	if(Success)
	{
		DemolistPopulate(false);
		// 下载成功不需要打断操作：轻提示即可；失败才用模态说明原因。
		qm_ui::Toast(EQmToastKind::SUCCESS, pMessage);
	}
	else
	{
		ShowDemoError(Ui(), pMessage);
	}
}

void CMenus::StartRankDemoDownload(const char *pMapName)
{
	if(m_RankDemoDownloadStage != ERankDemoDownloadStage::IDLE || pMapName == nullptr || pMapName[0] == '\0')
		return;
	if(Http() == nullptr)
	{
		qm_ui::Toast(EQmToastKind::FAILED, Localize("HTTP is not available"));
		return;
	}

	// 这里不再按“地图 + 名次”猜测 Rank 1 页是否已经缓存：必须先拿到 manifest
	// 里的完整条目，才能判断缓存的是不是同一场次（同一地图有多条历史 Rank 1）。
	const std::string ManifestPath = qmclient::media_paths::Resolve(Storage(), g_Config, "demos/.qm_rank_watchable.jsonl");
	const std::string TempPath = qmclient::media_paths::Resolve(Storage(), g_Config, "demos/.qm_rank1_download.demo.gz");
	if(!qmclient::media_paths::PrepareWrite(Storage(), ManifestPath) || TempPath.empty())
	{
		FinishRankDemoDownload(false, Localize("Failed to save demo"));
		return;
	}
	m_RankDemoMap = pMapName;
	str_copy(m_aRankDemoManifestPath, ManifestPath.c_str());
	str_copy(m_aRankDemoTempPath, TempPath.c_str());
	m_aRankDemoDestinationPath[0] = '\0';

	m_pRankDemoManifestRequest = HttpGetFile(RANK_DEMO_MANIFEST_URL, Storage(), m_aRankDemoManifestPath, qmclient::media_paths::StorageType(m_aRankDemoManifestPath));
	m_pRankDemoManifestRequest->MaxResponseSize(RANK_DEMO_MAX_MANIFEST_BYTES);
	m_pRankDemoManifestRequest->Timeout(CTimeout{5000, 120000, 200, 10});
	m_pRankDemoManifestRequest->LogProgress(HTTPLOG::FAILURE);
	m_pRankDemoManifestRequest->FailOnErrorStatus(false);
	m_pRankDemoManifestRequest->SkipByFileTime(false);
	m_pRankDemoManifestRequest->HeaderString("User-Agent", "QmClient demo browser");
	Http()->Run(m_pRankDemoManifestRequest);
	m_RankDemoDownloadStage = ERankDemoDownloadStage::FETCH_MANIFEST;
}

void CMenus::UpdateRankDemoDownload()
{
	if(m_RankDemoDownloadStage == ERankDemoDownloadStage::IDLE)
		return;

	if(m_RankDemoDownloadStage == ERankDemoDownloadStage::FETCH_MANIFEST)
	{
		if(!m_pRankDemoManifestRequest || !m_pRankDemoManifestRequest->Done())
			return;
		if(m_pRankDemoManifestRequest->State() != EHttpState::DONE || m_pRankDemoManifestRequest->StatusCode() != 200)
		{
			FinishRankDemoDownload(false, Localize("Failed to fetch the replay list"));
			return;
		}

		void *pData = nullptr;
		unsigned DataSize = 0;
		const bool ReadOk = Storage()->ReadFile(m_aRankDemoManifestPath, IStorage::TYPE_SAVE_OR_ABSOLUTE, &pData, &DataSize);
		m_pRankDemoManifestRequest = nullptr;
		if(!ReadOk || pData == nullptr || DataSize == 0)
		{
			free(pData);
			FinishRankDemoDownload(false, Localize("The replay list is empty or malformed"));
			return;
		}

		qmclient::rank_demo::SEntry Entry;
		const bool Found = FindRankOneDemo(static_cast<const unsigned char *>(pData), DataSize, m_RankDemoMap.c_str(), Entry);
		free(pData);
		Storage()->RemoveFile(m_aRankDemoManifestPath, qmclient::media_paths::StorageType(m_aRankDemoManifestPath));
		if(!Found)
		{
			FinishRankDemoDownload(false, Localize("No rank 1 replay was found for this map"));
			return;
		}

		// Rank 1 页已经缓存过同一场次：按完整条目身份判断。
		// 按“地图 + 名次”取最新文件会把同图另一条历史 Rank 1 当成已下载。
		char aCachedRankDemo[IO_MAX_PATH_LENGTH];
		if(GameClient()->m_RankGhost.IsEntryDemoCached(Entry, aCachedRankDemo, sizeof(aCachedRankDemo)))
		{
			char aMessage[IO_MAX_PATH_LENGTH + 128];
			str_format(aMessage, sizeof(aMessage), Localize("Rank 1 demo already cached under 'Rank 1 replays': %s"), aCachedRankDemo);
			FinishRankDemoDownload(true, aMessage);
			return;
		}

		// 与 Rank 1 页面复用同一套完整场次命名，避免两处各自拼接后漂移。
		// 地图名取 manifest 里的条目值：浏览器写盘与后续复用查找必须算出同一个名字。
		const int64_t DemoTs = Entry.m_Ts == std::numeric_limits<int64_t>::min() ? 0 : Entry.m_Ts;
		const std::string BrowserName = qmclient::rank_demo::BrowserDemoFileName(
			Entry.m_Map.c_str(), Entry.m_Demo.c_str(), DemoTs, 1);
		if(BrowserName.empty() || BrowserName.size() >= IO_MAX_PATH_LENGTH)
		{
			FinishRankDemoDownload(false, Localize("Failed to save demo"));
			return;
		}
		char aDirectory[IO_MAX_PATH_LENGTH];
		str_copy(aDirectory, m_aRankDemoTempPath);
		fs_parent_dir(aDirectory);
		char aName[IO_MAX_PATH_LENGTH];
		str_copy(aName, BrowserName.c_str(), sizeof(aName));
		const std::string Destination = qmclient::media_paths::Join(aDirectory, aName);
		if(Destination.empty())
		{
			FinishRankDemoDownload(false, Localize("Failed to save demo"));
			return;
		}
		str_copy(m_aRankDemoDestinationPath, Destination.c_str());
		if(Storage()->FileExists(m_aRankDemoDestinationPath, qmclient::media_paths::StorageType(m_aRankDemoDestinationPath)))
		{
			if(IsStoredDemoValid(Storage(), m_aRankDemoDestinationPath))
			{
				FinishRankDemoDownload(true, Localize("The rank 1 demo is already downloaded"));
				return;
			}
			Storage()->RemoveFile(m_aRankDemoDestinationPath, qmclient::media_paths::StorageType(m_aRankDemoDestinationPath));
		}

		char aUrl[1024];
		str_format(aUrl, sizeof(aUrl), "%s/%s", RANK_DEMO_URL_PREFIX, Entry.m_Demo.c_str());
		m_pRankDemoRequest = HttpGetFile(aUrl, Storage(), m_aRankDemoTempPath, qmclient::media_paths::StorageType(m_aRankDemoTempPath));
		m_pRankDemoRequest->MaxResponseSize(RANK_DEMO_MAX_DOWNLOAD_BYTES);
		m_pRankDemoRequest->Timeout(CTimeout{5000, 120000, 200, 10});
		m_pRankDemoRequest->LogProgress(HTTPLOG::FAILURE);
		m_pRankDemoRequest->FailOnErrorStatus(false);
		m_pRankDemoRequest->SkipByFileTime(false);
		m_pRankDemoRequest->HeaderString("User-Agent", "QmClient demo browser");
		Http()->Run(m_pRankDemoRequest);
		m_RankDemoDownloadStage = ERankDemoDownloadStage::FETCH_DEMO;
		return;
	}

	if(!m_pRankDemoRequest || !m_pRankDemoRequest->Done())
		return;
	if(m_pRankDemoRequest->State() != EHttpState::DONE || m_pRankDemoRequest->StatusCode() != 200)
	{
		FinishRankDemoDownload(false, Localize("Failed to download the rank 1 demo"));
		return;
	}
	if(!UnpackRankDemo(Storage(), m_aRankDemoTempPath, m_aRankDemoDestinationPath) || !IsStoredDemoValid(Storage(), m_aRankDemoDestinationPath))
	{
		Storage()->RemoveFile(m_aRankDemoDestinationPath, qmclient::media_paths::StorageType(m_aRankDemoDestinationPath));
		FinishRankDemoDownload(false, Localize("The downloaded file is not a valid demo"));
		return;
	}

	char aMessage[IO_MAX_PATH_LENGTH + 64];
	str_format(aMessage, sizeof(aMessage), Localize("Rank 1 demo downloaded to '%s'"), m_aRankDemoDestinationPath);
	FinishRankDemoDownload(true, aMessage);
}

void CMenus::RenderDemoBrowser(CUIRect MainView)
{
	if(m_ScreenshotEditor.IsOpen())
	{
		m_ScreenshotEditor.Render(this, MainView);
		return;
	}

	SyncDemoBrowserDirectory();
	UpdateRankDemoDownload();
	GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_DEMOS);

	// 面板间距与内边距统一取全局面板档（与服务器列表一致）：三个面板之间的缝、
	// 内容到面板边缘的距离不再各自写 10。
	// 最外层留白（含底部操作条到窗口底）以 panel::MARGIN 为准，但**要扣掉菜单壳层
	// 已经内缩的全局安全区**：menus.cpp 会先 Screen.Margin(MARGIN)，页面再切一次就成了 16。
	// 安全区不生效的回放/幽灵视角则由这里补足，最终「面板底 → 窗口底」恒为 8。
	CUIRect ListView, DetailsView, ButtonsView;
	const float BottomInset = QmResolveBrowserBottomInset(*Ui()->Screen(), MainView);
	MainView.HSplitBottom(BottomInset, &MainView, nullptr);
	MainView.HSplitBottom(44.0f, &ListView, &ButtonsView);
	ListView.HSplitBottom(ui_token::panel::GAP, &ListView, nullptr);
	ListView.VSplitRight(205.0f, &ListView, &DetailsView);
	ListView.VSplitRight(ui_token::panel::GAP, &ListView, nullptr);
	AddMenuHitRegion(ListView);
	AddMenuHitRegion(DetailsView);
	AddMenuHitRegion(ButtonsView);
	ListView.Draw(MenuPanelColor(), IGraphics::CORNER_ALL, ui_token::radius::CARD);
	DetailsView.Draw(MenuPanelColor(), IGraphics::CORNER_ALL, ui_token::radius::CARD);
	ButtonsView.Draw(MenuPanelElevatedColor(), IGraphics::CORNER_ALL, ui_token::radius::CARD);
	ListView.Margin(ui_token::panel::PADDING, &ListView);
	DetailsView.Margin(ui_token::panel::PADDING, &DetailsView);
	ButtonsView.Margin(ui_token::panel::PADDING, &ButtonsView);

	bool WasListboxItemActivated;
	RenderDemoBrowserList(ListView, WasListboxItemActivated);
	RenderDemoBrowserDetails(DetailsView);
	RenderDemoBrowserButtons(ButtonsView, WasListboxItemActivated);
}

void CMenus::RenderDemoBrowserList(CUIRect ListView, bool &WasListboxItemActivated)
{
	bool BrowsingScreenshots = DemoBrowserBrowsingScreenshots();

	if(!m_DemoBrowserListInitialized)
	{
		DemolistPopulate(true);
		m_DemoBrowserListInitialized = true;
	}

	class CColumn
	{
	public:
		int m_Id;
		int m_Sort;
		const char *m_pCaption;
		int m_Direction;
		bool m_FontIcon;
		float m_Width;
		CUIRect m_Rect;
		const char *m_pTooltip;
	};

	enum
	{
		COL_ICON = 0,
		COL_DEMONAME,
		COL_MARKERS,
		COL_LENGTH,
		COL_DATE,
	};

	static CListBox s_ListBox;
	// 胶囊行先开：行距、行内左右内退、胶囊圆角和覆盖式滚动条一次给齐。表头列宽要按行
	// 让位收，而 RowReserveWidth() 由 token 直接算（厚度 + 外边距 + 行缝 = 16），不依赖
	// 上一帧解析出的滚动条宽度，表头与行胶囊右缘因此是同一条公式。
	s_ListBox.SetCapsuleRows(12.0f);
	// 容器内边距（显式能力）：demo 列表与其它胶囊列表同一条留白，首/末行不再贴容器圆角。
	s_ListBox.SetContainerPadding(ui_token::list::ContainerPadding(ui_token::list::ROW_HEIGHT));
	// 表头最后一列给滚动条让位：与行右侧让出的宽度同源。
	const float ColumnScrollbarReserve = s_ListBox.RowReserveWidth();
	const float HeaderHeight = ms_ListheaderHeight + 8.0f;
	const float HeaderOuterPadding = 2.0f;
	const float HeaderGap = 4.0f;
	const float RowHeight = ms_ListheaderHeight + 1.0f;
	CColumn aCols[] = {
		{-1, -1, "", -1, false, HeaderGap, {0}, nullptr},
		{COL_ICON, -1, "", -1, false, HeaderHeight - HeaderOuterPadding * 2.0f, {0}, nullptr},
		{-1, -1, "", -1, false, HeaderGap, {0}, nullptr},
		{COL_DEMONAME, SORT_DEMONAME, Localizable("Demo"), 0, false, 0.0f, {0}, nullptr},
		{-1, -1, "", 1, false, HeaderGap, {0}, nullptr},
		{COL_MARKERS, SORT_MARKERS, FONT_ICON_BOOKMARK, 1, true, 34.0f, {0}, Localizable("Markers")},
		{-1, -1, "", 1, false, HeaderGap, {0}, nullptr},
		{COL_LENGTH, SORT_LENGTH, Localizable("Length"), 1, false, 84.0f, {0}, nullptr},
		{-1, -1, "", 1, false, HeaderGap, {0}, nullptr},
		{COL_DATE, SORT_DATE, Localizable("Date"), 1, false, 156.0f, {0}, nullptr},
		{-1, -1, "", 1, false, ColumnScrollbarReserve + HeaderGap, {0}, nullptr},
	};
	aCols[3].m_pCaption = DemoBrowserListColumnLabel(BrowsingScreenshots);
	aCols[4].m_Width = BrowsingScreenshots ? 0.0f : HeaderGap;
	aCols[5].m_Width = BrowsingScreenshots ? 0.0f : 34.0f;
	aCols[6].m_Width = BrowsingScreenshots ? 0.0f : HeaderGap;
	aCols[7].m_Width = BrowsingScreenshots ? 0.0f : 84.0f;
	aCols[8].m_Width = BrowsingScreenshots ? 0.0f : HeaderGap;
	aCols[9].m_Width = BrowsingScreenshots ? 176.0f : 156.0f;

	CUIRect HeaderArea, Headers, ListBox;
	ListView.HSplitTop(HeaderHeight, &HeaderArea, &ListBox);
	HeaderArea.Draw(MenuPanelElevatedColor(), IGraphics::CORNER_T, ui_token::radius::BASE);
	HeaderArea.Margin(HeaderOuterPadding, &Headers);
	// 表头内容区与行内容区同一坐标系：胶囊行按 RowInsetX(12) 左右内退，表头补到同一档。
	// 外圈 HeaderOuterPadding 已经算在里面，再叠一档会让列标题比行内列右移 4px、右缘短 4px。
	Headers.VMargin(ui_token::list::RowInsetX(12.0f) - HeaderOuterPadding, &Headers);
	// 列布局会吃掉 Headers，先留一份内容区原点，行内列按它重定基准。
	const CUIRect HeaderContent = Headers;
	ListBox.Draw(MenuPanelColor(0.72f), IGraphics::CORNER_B, ui_token::radius::BASE);

	for(auto &Col : aCols)
	{
		if(Col.m_Direction == -1)
		{
			Headers.VSplitLeft(Col.m_Width, &Col.m_Rect, &Headers);
		}
	}

	for(int i = std::size(aCols) - 1; i >= 0; i--)
	{
		if(aCols[i].m_Direction == 1)
		{
			Headers.VSplitRight(aCols[i].m_Width, &Headers, &aCols[i].m_Rect);
		}
	}

	for(auto &Col : aCols)
	{
		if(Col.m_Direction == 0)
			Col.m_Rect = Headers;
	}

	for(auto &Col : aCols)
	{
		if(Col.m_pCaption[0] != '\0' && Col.m_Sort != -1)
		{
			if(BrowsingScreenshots && (Col.m_Id == COL_MARKERS || Col.m_Id == COL_LENGTH))
				continue;
			if(Col.m_FontIcon)
			{
				TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
				TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING);
			}
			CUIRect HeaderButton = Col.m_Rect;
			HeaderButton.HMargin(1.0f, &HeaderButton);
			const int HeaderAlign = (Col.m_FontIcon || Col.m_Id == COL_LENGTH || Col.m_Id == COL_DATE) ? TEXTALIGN_MC : TEXTALIGN_ML;
			const int ButtonPressed = DoButton_GridHeader(&Col.m_Id, Col.m_FontIcon ? Col.m_pCaption : Localize(Col.m_pCaption), g_Config.m_BrDemoSort == Col.m_Sort, &HeaderButton, g_Config.m_BrDemoSortOrder != 0, HeaderAlign);
			if(Col.m_pTooltip != nullptr)
			{
				GameClient()->m_Tooltips.DoToolTip(&Col.m_Id, &HeaderButton, Localize(Col.m_pTooltip));
			}
			if(Col.m_FontIcon)
			{
				TextRender()->SetRenderFlags(0);
				TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
			}
			if(ButtonPressed)
			{
				if(g_Config.m_BrDemoSort == Col.m_Sort)
					g_Config.m_BrDemoSortOrder ^= 1;
				else
					g_Config.m_BrDemoSortOrder = 0;
				g_Config.m_BrDemoSort = Col.m_Sort;
				// Don't rescan in order to keep fetched headers, just resort
				if(g_Config.m_BrDemoSort == SORT_DATE)
				{
					m_DemoDateFetchCursor = 0;
					m_DemoDateFetchComplete = false;
				}
				std::stable_sort(m_vDemos.begin(), m_vDemos.end());
				DemolistOnUpdate(false);
			}
		}
	}

	if(BrowsingScreenshots)
	{
		RenderDemoScreenshotGallery(ListBox, WasListboxItemActivated);
		return;
	}

	if(m_DemolistSelectedReveal)
	{
		s_ListBox.ScrollToSelected();
		m_DemolistSelectedReveal = false;
	}

	// 行距只留半档：胶囊行之间留一条读得出的缝。这个列表没有 SkipItems，行距走
	// DoAutoSpacing 就行，不需要把行距并进行高再补回来。
	s_ListBox.DoAutoSpacing(ui_token::list::ROW_SPACING);
	// 视口按可用高度收敛到整数行：滚动边界落在行与行的缝隙里，首/末行不会被裁成半个
	// 胶囊。最小与最大行数都取这个值——列表要填满外层给的 ListBox，而且末尾还跟着
	// 缓存为空时的提示行，按条目数收高度会把提示行裁掉。
	const int ListVisibleRows = std::max(1, (int)((std::max(0.0f, ListBox.h) + ui_token::list::ROW_SPACING) / (RowHeight + ui_token::list::ROW_SPACING)));
	s_ListBox.SetVisibleRowRange(ListVisibleRows, ListVisibleRows);
	s_ListBox.DoStart(RowHeight, m_vpFilteredDemos.size(), 1, 3, m_DemolistSelectedIndex, &ListBox, false, IGraphics::CORNER_ALL);

	if(m_DemoListLoading && m_vpFilteredDemos.empty() &&
		m_DemoPopulateStartTime != std::chrono::nanoseconds::zero() &&
		time_get_nanoseconds() - m_DemoPopulateStartTime > 120ms)
	{
		CUIRect Loading = ListBox;
		Loading.HSplitTop(std::max(0.0f, (Loading.h - 32.0f) * 0.5f), nullptr, &Loading);
		Loading.HSplitTop(32.0f, &Loading, nullptr);
		Ui()->DoLabel(&Loading, BrowsingScreenshots ? Localize("Loading screenshot files") : Localize("Loading demo files"), 12.0f, TEXTALIGN_MC);
	}

	char aBuf[64];
	int ItemIndex = -1;
	int VisibleRows = 0;
	int FirstVisibleIndex = -1;
	int EndVisibleIndex = -1;
	const bool MenuUiPerfEnabled = QmPerfEnabled();
	const auto ListFrameStartTime = MenuUiPerfEnabled ? time_get_nanoseconds() : std::chrono::nanoseconds::zero();
	for(auto &pItem : m_vpFilteredDemos)
	{
		ItemIndex++;

		const bool Focused = ItemIndex == m_DemolistSelectedIndex;
		const bool Selected = IsDemoItemSelected(*pItem);
		const CListboxItem ListItem = s_ListBox.DoNextItem(pItem, Focused);

		if(ListItem.m_Visible)
		{
			auto GaussianBlurSuppression = ListItem.SuppressGaussianBlur();
			VisibleRows++;
			if(FirstVisibleIndex < 0)
				FirstVisibleIndex = ItemIndex;
			EndVisibleIndex = ItemIndex + 1;
			if(Selected && !Focused)
				ListItem.m_Rect.Draw(ui_token::color::ACCENT_PRIMARY_DIM.WithMultipliedAlpha(1.35f), IGraphics::CORNER_ALL, ui_token::list::RowRadius(RowHeight));

			for(const auto &Col : aCols)
			{
				CUIRect Button;
				// 列位置相对表头内容区定义，再落到行的内容区上：行内列不会探出胶囊的
				// 左右内退（表头内容区与行内容区同一条内退，两者逐像素对齐）。
				Button.x = ListItem.m_ContentRect.x + (Col.m_Rect.x - HeaderContent.x);
				Button.y = ListItem.m_Rect.y;
				Button.h = ListItem.m_Rect.h;
				Button.w = Col.m_Rect.w;

				if(Col.m_Id == COL_ICON)
				{
					Button.Margin(1.0f, &Button);

					EQmIcon IconType;
					const char *pIconType;
					if(pItem->m_IsLink || str_comp(pItem->m_aFilename, "..") == 0)
					{
						IconType = EQmIcon::FOLDER_TREE;
						pIconType = FONT_ICON_FOLDER_TREE;
					}
					else if(pItem->m_IsDir)
					{
						IconType = EQmIcon::FOLDER;
						pIconType = FONT_ICON_FOLDER;
					}
					else if(BrowsingScreenshots)
					{
						IconType = EQmIcon::IMAGE;
						pIconType = FONT_ICON_IMAGE;
					}
					else if(pItem->IsPoseFile())
					{
						// .poses 是合影数据，使用人物图标区别于可播放的录像胶片。
						IconType = EQmIcon::USER;
						pIconType = FONT_ICON_USER;
					}
					else
					{
						IconType = EQmIcon::FILM;
						pIconType = FONT_ICON_FILM;
					}

					ColorRGBA IconColor;
					if(!pItem->m_IsDir && pItem->IsDemoFile() && (!pItem->m_InfosLoaded || !pItem->m_Valid))
						IconColor = ui_token::color::TEXT_DISABLED; // not loaded
					else
						IconColor = ui_token::color::TEXT_PRIMARY;

					TextRender()->TextColor(IconColor);
					Ui()->DoLabel_QmIcon(&Button, IconType, pIconType, 12.0f, TEXTALIGN_ML);
					TextRender()->TextColor(TextRender()->DefaultTextColor());
				}
				else if(Col.m_Id == COL_DEMONAME)
				{
					SLabelProperties Props;
					Props.m_MaxWidth = Button.w;
					Props.m_EllipsisAtEnd = true;
					Props.m_EnableWidthCheck = false;
					Props.m_pTooltipId = pItem;
					Ui()->DoLabel(&Button, pItem->m_aName, 12.0f, TEXTALIGN_ML, Props);
				}
				else if(Col.m_Id == COL_MARKERS && pItem->IsDemoFile() && pItem->m_Valid)
				{
					str_format(aBuf, sizeof(aBuf), "%d", pItem->NumMarkers());
					Button.VMargin(4.0f, &Button);
					Ui()->DoLabel(&Button, aBuf, 12.0f, TEXTALIGN_MR);
				}
				else if(Col.m_Id == COL_LENGTH)
				{
					if(pItem->IsDemoFile() && pItem->m_Valid)
						str_time((int64_t)pItem->Length() * 100, TIME_HOURS, aBuf, sizeof(aBuf));
					else if(!pItem->m_IsDir)
						str_copy(aBuf, "-");
					else
						continue;
					Button.VMargin(4.0f, &Button);
					Ui()->DoLabel(&Button, aBuf, 12.0f, TEXTALIGN_MR);
				}
				else if(Col.m_Id == COL_DATE && !pItem->m_IsDir)
				{
					if(!pItem->m_DateLoaded || !pItem->m_DateValid || !str_timestamp_ex_try(pItem->m_Date, aBuf, sizeof(aBuf), FORMAT_SPACE))
						str_copy(aBuf, "-");
					Button.VMargin(4.0f, &Button);
					Ui()->DoLabel(&Button, aBuf, 12.0f, TEXTALIGN_MR);
				}
			}
		}
	}

	// QmClient：Rank 1 缓存目录里没有任何回放时给出引导，避免空列表只有上级目录项让人困惑
	{
		const size_t RankCacheDirLen = str_length(CRankGhost::DEMO_CACHE_DIR);
		const bool InRankCacheFolder = str_startswith(m_aCurrentDemoFolder, CRankGhost::DEMO_CACHE_DIR) &&
					       (m_aCurrentDemoFolder[RankCacheDirLen] == '\0' || m_aCurrentDemoFolder[RankCacheDirLen] == '/');
		const bool AnyDemoFile = std::any_of(m_vpFilteredDemos.begin(), m_vpFilteredDemos.end(), [](const CDemoItem *pItem) { return !pItem->m_IsDir; });
		if(InRankCacheFolder && !AnyDemoFile)
		{
			const CListboxItem HintItem = s_ListBox.DoCustomRow(RowHeight, false);
			if(HintItem.m_Visible)
			{
				TextRender()->TextColor(0.55f, 0.55f, 0.55f, 1.0f);
				Ui()->DoLabel(&HintItem.m_ContentRect, Localize("No Rank 1 replays cached yet. Search and download from the Rank 1 page."), 12.0f, TEXTALIGN_ML);
				TextRender()->TextColor(TextRender()->DefaultTextColor());
			}
		}
	}

	const int OldSelected = m_DemolistSelectedIndex;
	const bool WasItemSelected = s_ListBox.WasItemSelected();
	const int NewSelected = s_ListBox.DoEnd();
	const bool ListScrollActive = QmMenuUiScrollPerfActive(s_ListBox.WheelConsumedThisFrame(), s_ListBox.ScrollbarActive(), s_ListBox.ScrollbarAnimating());
	if(WasItemSelected && NewSelected >= 0)
	{
		if(Input()->ShiftIsPressed())
		{
			const int Anchor = m_DemoSelectionAnchorIndex >= 0 ? m_DemoSelectionAnchorIndex : (OldSelected >= 0 ? OldSelected : NewSelected);
			SelectDemoRange(Anchor, NewSelected, Input()->ModifierIsPressed());
			if(m_DemoSelectionAnchorIndex < 0)
				m_DemoSelectionAnchorIndex = Anchor;
		}
		else if(Input()->ModifierIsPressed())
		{
			ToggleDemoSelection(NewSelected);
		}
		else
		{
			SetDemoSelectionSingle(NewSelected);
		}
	}
	else if(NewSelected != OldSelected)
	{
		SetDemoSelectionSingle(NewSelected);
	}

	WasListboxItemActivated = s_ListBox.WasItemActivated() && NumSelectedDemos() == 1;
	static int s_DemoLastFirstVisibleIndex = -1;
	static int s_DemoLastEndVisibleIndex = -1;
	const bool DemoListScrollActive = s_ListBox.ScrollbarActive() || s_ListBox.ScrollbarAnimating();
	const int DemoJumpThreshold = std::max(1, VisibleRows * 2);
	const bool DemoListJumpScrollActive =
		FirstVisibleIndex >= 0 && EndVisibleIndex > FirstVisibleIndex &&
		s_DemoLastFirstVisibleIndex >= 0 &&
		(abs(FirstVisibleIndex - s_DemoLastFirstVisibleIndex) >= DemoJumpThreshold ||
			abs((EndVisibleIndex - 1) - (s_DemoLastEndVisibleIndex - 1)) >= DemoJumpThreshold);
	SSettingsAdaptiveBudgetInput AdaptiveBudgetInput;
	AdaptiveBudgetInput.m_FrameId = Client()->PerfFrame();
	str_copy(AdaptiveBudgetInput.m_aOperation, SettingsPerfActiveOperation());
	str_copy(AdaptiveBudgetInput.m_aPage, "demo_browser");
	str_copy(AdaptiveBudgetInput.m_aTab, "list");
	str_copy(AdaptiveBudgetInput.m_aContext, SettingsPerfContextName());
	AdaptiveBudgetInput.m_FrameMsAverage = QmUiCpuMsAverage();
	AdaptiveBudgetInput.m_FrameMsP95 = QmUiCpuMsP95();
	AdaptiveBudgetInput.m_TargetFrameMs = QmUiTargetFrameMs();
	AdaptiveBudgetInput.m_ScrollActive = DemoListScrollActive;
	AdaptiveBudgetInput.m_JumpScrollActive = DemoListJumpScrollActive;
	AdaptiveBudgetInput.m_VisibleWaiting = std::max(0, VisibleRows);
	AdaptiveBudgetInput.m_BackgroundBacklog =
		(m_DemoHeaderFetchComplete ? 0 : std::max(0, (int)m_vDemos.size() - (int)m_DemoHeaderFetchCursor)) +
		(m_DemoDateFetchComplete ? 0 : std::max(0, (int)m_vDemos.size() - (int)m_DemoDateFetchCursor));
	AdaptiveBudgetInput.m_WindowActive = true;
	const SSettingsAdaptiveBudgetOutput AdaptiveBudget = BeginSettingsUiFrameScheduler(EFrameSchedulerConsumer::DemoBrowser, "demo_browser", AdaptiveBudgetInput);
	const bool MetadataBackgroundAllowed = AdaptiveBudget.m_BackgroundTokens > 0 && !AdaptiveBudgetInput.m_ScrollActive && !AdaptiveBudgetInput.m_JumpScrollActive;
	const int DemoHeaderBudget = g_Config.m_BrDemoFetchInfo && !BrowsingScreenshots ?
					     (MetadataBackgroundAllowed ? std::max(1, AdaptiveBudget.m_DemoMetadataTokens / 2) : std::min(AdaptiveBudget.m_DemoMetadataTokens, std::max(0, EndVisibleIndex - FirstVisibleIndex))) :
					     0;
	const int DemoDateBudget = g_Config.m_BrDemoSort == SORT_DATE ?
					   (MetadataBackgroundAllowed ? std::max(1, AdaptiveBudget.m_DemoMetadataTokens) : std::min(AdaptiveBudget.m_DemoMetadataTokens, std::max(0, EndVisibleIndex - FirstVisibleIndex))) :
					   0;
	m_DemoBrowserMetadataBackgroundAllowed = MetadataBackgroundAllowed;
	AdvanceDemoBrowserMetadata(
		DemoHeaderBudget,
		DemoDateBudget,
		"list_frame",
		FirstVisibleIndex,
		EndVisibleIndex);
	m_DemoBrowserMetadataBackgroundAllowed = true;
	s_DemoLastFirstVisibleIndex = FirstVisibleIndex;
	s_DemoLastEndVisibleIndex = EndVisibleIndex;
	const double ListFrameDurationMs = MenuUiPerfEnabled ? std::chrono::duration<double, std::milli>(time_get_nanoseconds() - ListFrameStartTime).count() : -1.0;
	if(QmPerfEnabled() && ListFrameDurationMs >= QmPerfThresholdMs())
	{
		char aPayload[160];
		str_format(aPayload, sizeof(aPayload), "event=list_frame page=demo_browser items_total=%d rows_visible=%d rows_processed=%d rows_skipped=%d dur_ms=%.3f",
			(int)m_vpFilteredDemos.size(), VisibleRows, VisibleRows, (int)m_vpFilteredDemos.size() - VisibleRows, ListFrameDurationMs);
		QmPerfLogPayload("perf/interaction", aPayload, Client(), "demo_browser");
	}
	if(ListScrollActive)
	{
		StartSettingsPerfScrollWindow("demo_browser_scroll", SettingsPerfContextName(), "demo_browser", "none");
		SQmMenuUiFramePerf MenuUiPerf;
		MenuUiPerf.m_pPage = "demo_browser";
		MenuUiPerf.m_pOperation = "demo_browser_scroll";
		MenuUiPerf.m_ItemsTotal = (int)m_vpFilteredDemos.size();
		MenuUiPerf.m_ItemsVisible = VisibleRows;
		MenuUiPerf.m_ItemsProcessed = VisibleRows;
		MenuUiPerf.m_ItemsSkipped = std::max(0, (int)m_vpFilteredDemos.size() - VisibleRows);
		MenuUiPerf.m_UiMs = (float)ListFrameDurationMs;
		QmLogMenuUiFramePerf(MenuUiPerf, Client());
	}
}

void CMenus::RenderDemoBrowserDetails(CUIRect DetailsView)
{
	const bool BrowsingScreenshots = DemoBrowserBrowsingScreenshots();
	CUIRect Contents, Header;
	DetailsView.HSplitTop(ms_ListheaderHeight, &Header, &Contents);
	Contents.Draw(MenuPanelColor(0.72f), IGraphics::CORNER_B, ui_token::radius::BASE);
	Contents.Margin(10.0f, &Contents);

	const int NumSelected = NumSelectedDemos();
	CDemoItem *pItem = nullptr;
	if(NumSelected == 1 &&
		m_DemolistSelectedIndex >= 0 &&
		m_DemolistSelectedIndex < (int)m_vpFilteredDemos.size() &&
		IsDemoItemSelected(*m_vpFilteredDemos[m_DemolistSelectedIndex]))
	{
		pItem = m_vpFilteredDemos[m_DemolistSelectedIndex];
	}

	Header.Draw(MenuPanelElevatedColor(), IGraphics::CORNER_T, ui_token::radius::BASE);
	const char *pHeaderLabel;
	if(NumSelected == 0)
		pHeaderLabel = DemoBrowserBrowsingScreenshots() ? Localize("No screenshot selected") : Localize("No demo selected");
	else if(NumSelected > 1)
		pHeaderLabel = Localize("Selection");
	else if(pItem == nullptr)
		pHeaderLabel = DemoBrowserBrowsingScreenshots() ? Localize("No screenshot selected") : Localize("No demo selected");
	else if(str_comp(pItem->m_aFilename, "..") == 0)
		pHeaderLabel = Localize("Parent Folder");
	else if(pItem->m_IsLink)
		pHeaderLabel = Localize("Folder Link");
	else if(pItem->m_IsDir)
		pHeaderLabel = Localize("Folder");
	else if(pItem->IsDemoFile() && !pItem->m_InfosLoaded)
		pHeaderLabel = Localize("Loading Demo");
	else if(pItem->IsDemoFile() && !pItem->m_Valid)
		pHeaderLabel = Localize("Invalid Demo");
	else if(pItem->IsPoseFile())
		pHeaderLabel = Localize("Pose file");
	else if(DemoBrowserBrowsingScreenshots())
		pHeaderLabel = Localize("Screenshot");
	else
		pHeaderLabel = Localize("Demo");
	Ui()->DoLabel(&Header, pHeaderLabel, ui_token::font::HEADLINE, TEXTALIGN_MC);

	if(NumSelected > 1)
	{
		char aBuf[64];
		str_format(aBuf, sizeof(aBuf), Localize("%d items selected"), NumSelected);
		Ui()->DoLabel(&Contents, aBuf, ui_token::font::BODY, TEXTALIGN_ML);
		return;
	}

	if(pItem == nullptr || pItem->m_IsDir)
		return;

	if(BrowsingScreenshots)
	{
		// 截图详情交给独立模块绘制，窄面板内按纵向表单排列，避免本页继续堆叠截图专属控件。
		RenderDemoScreenshotDetails(Contents, *pItem);
		return;
	}

	char aBuf[256];
	CUIRect Left, Right;

	Contents.HSplitTop(18.0f, &Left, &Contents);
	Left.VSplitLeft(Contents.w / 2.f + 30.f, &Left, &Right);
	Ui()->DoLabel(&Left, Localize("Created"), ui_token::font::BODY, TEXTALIGN_ML);
	Ui()->DoLabel(&Right, Localize("Size"), ui_token::font::BODY, TEXTALIGN_ML);
	if(!pItem->m_DateLoaded || !pItem->m_DateValid || !str_timestamp_ex_try(pItem->m_Date, aBuf, sizeof(aBuf), FORMAT_SPACE))
		str_copy(aBuf, "-");
	Contents.HSplitTop(18.0f, &Left, &Contents);
	Left.VSplitLeft(Contents.w / 2.f + 30.f, &Left, &Right);
	Ui()->DoLabel(&Left, aBuf, ui_token::font::SMALL, TEXTALIGN_ML);
	if(pItem->m_SizeLoaded)
		FormatBrowserFileSize(pItem->m_Size, aBuf, sizeof(aBuf));
	else
		str_copy(aBuf, "-");
	Ui()->DoLabel(&Right, aBuf, ui_token::font::SMALL, TEXTALIGN_ML);
	Contents.HSplitTop(4.0f, nullptr, &Contents);

	if(!pItem->IsDemoFile())
		return;

	if(!pItem->m_InfosLoaded)
	{
		Contents.HSplitTop(18.0f, &Left, &Contents);
		Left.VSplitLeft(Contents.w / 2.f + 30.f, &Left, &Right);
		Ui()->DoLabel(&Left, Localize("Loading demo info"), ui_token::font::BODY, TEXTALIGN_ML);
		Ui()->DoLabel(&Right, "-", ui_token::font::BODY, TEXTALIGN_ML);
		return;
	}

	if(!pItem->m_Valid)
		return;

	Contents.HSplitTop(18.0f, &Left, &Contents);
	Left.VSplitLeft(Contents.w / 2.f + 30.f, &Left, &Right);
	Ui()->DoLabel(&Left, Localize("Type"), ui_token::font::BODY, TEXTALIGN_ML);
	Ui()->DoLabel(&Right, Localize("Version"), ui_token::font::BODY, TEXTALIGN_ML);
	Contents.HSplitTop(18.0f, &Left, &Contents);
	Left.VSplitLeft(Contents.w / 2.f + 30.f, &Left, &Right);
	Ui()->DoLabel(&Left, pItem->m_Info.m_aType, ui_token::font::SMALL, TEXTALIGN_ML);
	str_format(aBuf, sizeof(aBuf), "%d", pItem->m_Info.m_Version);
	Ui()->DoLabel(&Right, aBuf, ui_token::font::SMALL, TEXTALIGN_ML);
	Contents.HSplitTop(4.0f, nullptr, &Contents);

	Contents.HSplitTop(18.0f, &Left, &Contents);
	Left.VSplitLeft(Contents.w / 2.f + 30.f, &Left, &Right);
	Ui()->DoLabel(&Left, Localize("Length"), ui_token::font::BODY, TEXTALIGN_ML);
	Ui()->DoLabel(&Right, Localize("Markers"), ui_token::font::BODY, TEXTALIGN_ML);
	Contents.HSplitTop(18.0f, &Left, &Contents);
	Left.VSplitLeft(Contents.w / 2.f + 30.f, &Left, &Right);
	str_time((int64_t)pItem->Length() * 100, TIME_HOURS, aBuf, sizeof(aBuf));
	Ui()->DoLabel(&Left, aBuf, ui_token::font::SMALL, TEXTALIGN_ML);
	str_format(aBuf, sizeof(aBuf), "%d", pItem->NumMarkers());
	Ui()->DoLabel(&Right, aBuf, ui_token::font::SMALL, TEXTALIGN_ML);
	Contents.HSplitTop(4.0f, nullptr, &Contents);

	Contents.HSplitTop(18.0f, &Left, &Contents);
	Ui()->DoLabel(&Left, Localize("Netversion"), ui_token::font::BODY, TEXTALIGN_ML);
	Contents.HSplitTop(18.0f, &Left, &Contents);
	Ui()->DoLabel(&Left, pItem->m_Info.m_aNetversion, ui_token::font::SMALL, TEXTALIGN_ML);
	Contents.HSplitTop(16.0f, nullptr, &Contents);

	Contents.HSplitTop(18.0f, &Left, &Contents);
	Ui()->DoLabel(&Left, Localize("Map"), ui_token::font::BODY, TEXTALIGN_ML);
	Contents.HSplitTop(18.0f, &Left, &Contents);
	Ui()->DoLabel(&Left, pItem->m_Info.m_aMapName, ui_token::font::SMALL, TEXTALIGN_ML);
	Contents.HSplitTop(4.0f, nullptr, &Contents);

	Contents.HSplitTop(18.0f, &Left, &Contents);
	Ui()->DoLabel(&Left, Localize("Map size"), ui_token::font::BODY, TEXTALIGN_ML);
	Contents.HSplitTop(18.0f, &Left, &Contents);
	const float MapSize = pItem->MapSize() / 1024.0f;
	if(MapSize == 0.0f)
		str_copy(aBuf, Localize("map not included", "Demo details"));
	else if(MapSize > 1024)
		str_format(aBuf, sizeof(aBuf), Localize("%.2f MiB"), MapSize / 1024.0f);
	else
		str_format(aBuf, sizeof(aBuf), Localize("%.2f KiB"), MapSize);
	Ui()->DoLabel(&Left, aBuf, ui_token::font::SMALL, TEXTALIGN_ML);
	Contents.HSplitTop(4.0f, nullptr, &Contents);

	Contents.HSplitTop(18.0f, &Left, &Contents);
	if(pItem->m_MapInfo.m_Sha256.has_value())
	{
		Ui()->DoLabel(&Left, "SHA256", ui_token::font::BODY, TEXTALIGN_ML);
		Contents.HSplitTop(18.0f, &Left, &Contents);
		char aSha[SHA256_MAXSTRSIZE];
		sha256_str(pItem->m_MapInfo.m_Sha256.value(), aSha, sizeof(aSha));
		SLabelProperties Props;
		Props.m_MaxWidth = Left.w;
		Props.m_EllipsisAtEnd = true;
		Props.m_EnableWidthCheck = false;
		Ui()->DoLabel(&Left, aSha, ui_token::font::SMALL, TEXTALIGN_ML, Props);
	}
	else
	{
		Ui()->DoLabel(&Left, "CRC32", ui_token::font::BODY, TEXTALIGN_ML);
		Contents.HSplitTop(18.0f, &Left, &Contents);
		str_format(aBuf, sizeof(aBuf), "%08x", pItem->m_MapInfo.m_Crc);
		Ui()->DoLabel(&Left, aBuf, ui_token::font::SMALL, TEXTALIGN_ML);
	}
	Contents.HSplitTop(4.0f, nullptr, &Contents);
}

void CMenus::RenderDemoBrowserButtons(CUIRect ButtonsView, bool WasListboxItemActivated)
{
	// 确认窗结果：确认就调原来的动作，取消/被切页收掉时只清状态。
	if(gs_DemoConfirmAction != EDemoConfirm::NONE)
	{
		const CUi::SConfirmPopupContext::EConfirmationResult Result = gs_DemoConfirm.m_Result;
		if(Result != CUi::SConfirmPopupContext::UNSET || !Ui()->IsPopupOpen(&gs_DemoConfirm))
		{
			const EDemoConfirm Action = gs_DemoConfirmAction;
			gs_DemoConfirmAction = EDemoConfirm::NONE;
			if(Result == CUi::SConfirmPopupContext::CONFIRMED)
			{
				if(Action == EDemoConfirm::PLAY_DEMO)
				{
					const CDemoItem *pDemo = GetSelectedDemo();
					if(pDemo && NumSelectedDemos() == 1 && IsDemoItemSelected(*pDemo) && pDemo->IsDemoFile() && pDemo->m_StorageType == gs_PendingDemoStorage &&
						gs_PendingDemoPath == std::string(m_aCurrentDemoFolder) + "/" + pDemo->m_aFilename)
						PopupConfirmPlayDemo();
					return;
				}
				else if(Action == EDemoConfirm::DELETE_SELECTED)
					PopupConfirmDeleteSelectedDemos();
			}
		}
	}

	const bool BrowsingScreenshots = DemoBrowserBrowsingScreenshots();
	const char *pBaseFolder = DemoBrowserBaseFolder();
	const IUiContext DemoBrowserSearchCtx = SettingsUiContext("demo_browser_search");

	// 按钮和鼠标后退侧键共用目录切换，保留链接目录与多存储入口的返回规则。
	const auto OpenFolder = [&](const CDemoItem &Item) {
		m_DemoSearchInput.Clear();
		const bool ParentFolder = str_comp(Item.m_aFilename, "..") == 0;
		if(ParentFolder) // 上级目录
		{
			// QmClient: Rank 1 缓存目录（含其子目录）是挂在顶层的链接入口，
			// .. 直接回到 demos 根目录，不逐级穿过 qmclient/ 等内部目录
			const size_t RankCacheDirLen = str_length(CRankGhost::DEMO_CACHE_DIR);
			const bool InRankCacheFolder = str_startswith(m_aCurrentDemoFolder, CRankGhost::DEMO_CACHE_DIR) &&
						       (m_aCurrentDemoFolder[RankCacheDirLen] == '\0' || m_aCurrentDemoFolder[RankCacheDirLen] == '/');
			if(InRankCacheFolder)
			{
				str_copy(m_aCurrentDemoFolder, pBaseFolder);
				m_DemolistStorageType = fs_is_relative_path(pBaseFolder) ? IStorage::TYPE_ALL : IStorage::TYPE_ABSOLUTE;
				str_copy(m_aCurrentDemoSelectionName, Localize("Rank 1 replays"));
			}
			else
			{
				str_copy(m_aCurrentDemoSelectionName, fs_filename(m_aCurrentDemoFolder));
				str_append(m_aCurrentDemoSelectionName, "/");
				if(fs_parent_dir(m_aCurrentDemoFolder))
				{
					m_aCurrentDemoFolder[0] = '\0';
					if(m_DemolistStorageType == IStorage::TYPE_ALL)
					{
						m_aCurrentDemoSelectionName[0] = '\0'; // 默认选中第一项
					}
					else
					{
						Storage()->GetCompletePath(m_DemolistStorageType, pBaseFolder, m_aCurrentDemoSelectionName, sizeof(m_aCurrentDemoSelectionName));
						str_append(m_aCurrentDemoSelectionName, "/");
					}
				}
			}
		}
		else // 子目录
		{
			// QmClient: 链接项携带完整存储路径（如 Rank 1 回放缓存目录），直接跳转
			if(str_find(Item.m_aFilename, "/") != nullptr)
			{
				str_copy(m_aCurrentDemoFolder, Item.m_aFilename);
				m_DemolistStorageType = Item.m_StorageType;
			}
			else
			{
				if(m_aCurrentDemoFolder[0] != '\0')
					str_append(m_aCurrentDemoFolder, "/");
				else
					m_DemolistStorageType = Item.m_StorageType;
				str_append(m_aCurrentDemoFolder, Item.m_aFilename);
			}
		}
		DemolistPopulate(!ParentFolder);
	};

	if(IsActive() && Ui()->Enabled() && !Ui()->RenderOnly() && m_Popup == POPUP_NONE &&
		!Ui()->IsPopupOpen() && !GameClient()->m_GameConsole.IsActive() && Input()->KeyPress(KEY_MOUSE_4))
	{
		// 从完整列表查找，搜索隐藏上级目录或当前多选时仍能返回。
		const auto Parent = std::find_if(m_vDemos.begin(), m_vDemos.end(), [](const CDemoItem &Item) {
			return Item.m_IsDir && str_comp(Item.m_aFilename, "..") == 0;
		});
		if(Parent != m_vDemos.end())
		{
			OpenFolder(*Parent);
			return;
		}
	}

	const auto &&SetIconMode = [&](bool Enable) {
		if(Enable)
		{
			TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
			TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT | ETextRenderFlags::TEXT_RENDER_FLAG_NO_OVERSIZE);
		}
		else
		{
			TextRender()->SetRenderFlags(0);
			TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
		}
	};

	ButtonsView.HSplitTop(3.0f, nullptr, &ButtonsView);
	ButtonsView.HSplitBottom(3.0f, &ButtonsView, nullptr);

	const float RowHeight = std::min(22.0f, ButtonsView.h);
	if(ButtonsView.h > RowHeight)
	{
		const float VerticalMargin = (ButtonsView.h - RowHeight) / 2.0f;
		ButtonsView.HMargin(VerticalMargin, &ButtonsView);
	}

	CUIRect MainRow = ButtonsView;
	const float ButtonWidth = MainRow.h * 1.55f;
	const float TightSpacing = 4.0f;
	const float GroupSpacing = 6.0f;

	bool HasSingleSelection =
		NumSelectedDemos() == 1 &&
		m_DemolistSelectedIndex >= 0 &&
		m_DemolistSelectedIndex < (int)m_vpFilteredDemos.size() &&
		IsDemoItemSelected(*m_vpFilteredDemos[m_DemolistSelectedIndex]);
	CDemoItem *pSelectedItem = HasSingleSelection ? m_vpFilteredDemos[m_DemolistSelectedIndex] : nullptr;
	if(!BrowsingScreenshots && pSelectedItem != nullptr && pSelectedItem->IsDemoFile() && !pSelectedItem->m_InfosLoaded && !m_pDemoMetadataJob)
		FetchHeader(*pSelectedItem);
	int NumSelectedDeletable = NumSelectedDeletableDemos();
	CUIRect LeftGroup = MainRow;
	CUIRect RightGroup;
	int NumExportable = BrowsingScreenshots ? 0 : NumSelectedExportableDemos();
	bool RenderPose = false;
#if defined(CONF_VIDEORECORDER)
	RenderPose = !BrowsingScreenshots && pSelectedItem && !pSelectedItem->m_IsDir && pSelectedItem->IsPoseFile();
#endif
	char aBatchLabel[96];
	str_format(aBatchLabel, sizeof(aBatchLabel), Localize("Batch render (%d)"), NumExportable);
#if !defined(CONF_VIDEORECORDER)
	str_format(aBatchLabel, sizeof(aBatchLabel), Localize("Export %d replays"), NumExportable);
#endif
	const float ExportWidth = NumExportable > 1 ? std::max(ButtonWidth, TextRender()->TextWidth(ui_token::font::SMALL, aBatchLabel) + ui_token::spacing::LG) : ButtonWidth;
	const bool CanDownloadRankDemo = !BrowsingScreenshots && HasSingleSelection && pSelectedItem->IsDemoFile() && pSelectedItem->m_InfosLoaded && pSelectedItem->m_Valid && pSelectedItem->m_Info.m_aMapName[0] != '\0';
	const auto CanViewOnline = [this, BrowsingScreenshots](const CDemoItem *pItem) {
		return Client()->State() == IClient::STATE_ONLINE && !BrowsingScreenshots && pItem && !pItem->m_IsDir && pItem->IsDemoFile();
	};
	int NumRightButtons = CanViewOnline(pSelectedItem) ? 1 : 0;
	if(NumSelectedDeletable > 0)
		NumRightButtons++;
	if(m_aCurrentDemoFolder[0] != '\0' && HasSingleSelection && IsDemoItemDeletable(*pSelectedItem))
		NumRightButtons++;
	if(HasSingleSelection)
		NumRightButtons++;
	if(BrowsingScreenshots && HasSingleSelection && pSelectedItem != nullptr && !pSelectedItem->m_IsDir &&
		(str_endswith_nocase(pSelectedItem->m_aFilename, ".png") != nullptr || str_endswith_nocase(pSelectedItem->m_aFilename, ".webp") != nullptr))
		NumRightButtons++;
	if(NumExportable > 0 || RenderPose)
		NumRightButtons++;
	if(CanDownloadRankDemo)
		NumRightButtons++;

	if(NumRightButtons > 0)
	{
		const float RightGroupWidth = NumRightButtons * ButtonWidth + (NumRightButtons - 1) * TightSpacing + ExportWidth - ButtonWidth;
		MainRow.VSplitRight(RightGroupWidth, &LeftGroup, &RightGroup);
		if(LeftGroup.w > GroupSpacing)
			LeftGroup.VSplitRight(GroupSpacing, &LeftGroup, nullptr);
	}

	// quick search
	{
		CUIRect DemoSearch;
		const float SearchWidth = std::max(220.0f, std::min(LeftGroup.w * 0.48f, 360.0f));
		LeftGroup.VSplitLeft(std::min(SearchWidth, LeftGroup.w), &DemoSearch, &LeftGroup);
		if(LeftGroup.w > TightSpacing)
			LeftGroup.VSplitLeft(TightSpacing, nullptr, &LeftGroup);
		ui_widget::SInputFieldOptions NewUiSearchOptions;
		NewUiSearchOptions.m_Mode = ui_widget::EInputFieldMode::SEARCH;
		NewUiSearchOptions.m_Clearable = true;
		NewUiSearchOptions.m_SearchHotkeyEnabled = !Ui()->IsPopupOpen() && !GameClient()->m_GameConsole.IsActive();
		NewUiSearchOptions.m_FontSize = ui_token::font::BODY;
		if(ui_widget::InputField(DemoBrowserSearchCtx, &m_DemoSearchInput, DemoSearch, NewUiSearchOptions).m_Changed)
		{
			RefreshFilteredDemos();
			DemolistOnUpdate(false);
		}
	}

	if(!Ui()->IsPopupOpen() && !GameClient()->m_GameConsole.IsActive() && !m_DemoSearchInput.IsActive() && Input()->ModifierIsPressed() && Input()->KeyPress(KEY_A))
	{
		SelectAllDemos();
	}

	// refresh button
	{
		CUIRect RefreshButton;
		LeftGroup.VSplitLeft(ButtonWidth, &RefreshButton, &LeftGroup);
		if(LeftGroup.w > TightSpacing)
			LeftGroup.VSplitLeft(TightSpacing, nullptr, &LeftGroup);
		SetIconMode(true);
		static CButtonContainer s_RefreshButton;
		if(DoButton_Menu_QmIcon(&s_RefreshButton, EQmIcon::ARROW_ROTATE_RIGHT, FONT_ICON_ARROW_ROTATE_RIGHT, 0, &RefreshButton) || Input()->KeyPress(KEY_F5) || (Input()->KeyPress(KEY_R) && Input()->ModifierIsPressed()))
		{
			SetIconMode(false);
			DemolistPopulate(false);
		}
		SetIconMode(false);
		GameClient()->m_Tooltips.DoToolTip(&s_RefreshButton, &RefreshButton, Localize("Refresh the demo list"));
	}

	// 「回放信息」开关已移除：它只是「刷新时批量预读 demo 头部」的开关，列表的
	// 时长/标记/地图三列却依赖它，关着的时候整列显示 0，读起来像坏了。
	// 读取本身是后台分帧预算的（DemoHeaderBudget），不必让用户为它做决定；
	// 批量预读改为常开（qm 默认值 1），个别用户仍可在控制台关掉。
	// 空出来的宽度留给搜索框，底栏不再有一个说不清作用的控件。

	// demos directory button
	if(HasSingleSelection && pSelectedItem->m_StorageType != IStorage::TYPE_ALL)
	{
		CUIRect DemosDirectoryButton;
		const float DirectoryWidth = std::min(std::max(LeftGroup.w, 120.0f), 188.0f);
		LeftGroup.VSplitLeft(std::min(DirectoryWidth, LeftGroup.w), &DemosDirectoryButton, &LeftGroup);
		static CButtonContainer s_DemosDirectoryButton;
		if(DoButton_Menu(&s_DemosDirectoryButton, BrowsingScreenshots ? Localize("Screenshots directory") : Localize("Demos directory"), 0, &DemosDirectoryButton,
			   BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, ui_token::radius::BASE, 0.0f, ui_token::color::NEUTRAL_WHITE, nullptr, ui_token::font::BODY))
		{
			if(qm_mobile_spectator::PlatformSupported() && !BrowsingScreenshots)
				GameClient()->m_QmMobileSpectator.ShowMediaFiles(false);
			else
			{
				char aBuf[IO_MAX_PATH_LENGTH];
				Storage()->GetCompletePath(pSelectedItem->m_StorageType, m_aCurrentDemoFolder[0] == '\0' ? pBaseFolder : m_aCurrentDemoFolder, aBuf, sizeof(aBuf));
				Client()->ViewFile(aBuf);
			}
		}
		GameClient()->m_Tooltips.DoToolTip(&s_DemosDirectoryButton, &DemosDirectoryButton, BrowsingScreenshots ? Localize("Open the folder containing screenshots") : Localize("Open the folder containing demo files"));
	}

	// play/open button
	if(HasSingleSelection)
	{
		CUIRect PlayButton;
		RightGroup.VSplitRight(ButtonWidth, &RightGroup, &PlayButton);
		if(RightGroup.w > TightSpacing)
			RightGroup.VSplitRight(TightSpacing, &RightGroup, nullptr);
		SetIconMode(true);
		static CButtonContainer s_PlayButton;
		const EQmIcon OpenIcon = pSelectedItem->m_IsDir ? EQmIcon::FOLDER_OPEN : (BrowsingScreenshots ? EQmIcon::IMAGE : (pSelectedItem->IsPoseFile() ? EQmIcon::USER : EQmIcon::PLAY));
		const char *pOpenIcon = pSelectedItem->m_IsDir ? FONT_ICON_FOLDER_OPEN : (BrowsingScreenshots ? FONT_ICON_IMAGE : (pSelectedItem->IsPoseFile() ? FONT_ICON_USER : FONT_ICON_PLAY));
		// 提示文本在点击处理前取好：点击文件夹会在本帧重建列表，之后 pSelectedItem 可能已失效
		const char *pPlayTooltip = pSelectedItem->m_IsDir ? Localize("Open the selected folder") : (BrowsingScreenshots ? Localize("Open the selected screenshot") : (pSelectedItem->IsPoseFile() ? Localize("View the selected pose file") : Localize("Play the selected demo")));
		if(DoButton_Menu_QmIcon(&s_PlayButton, OpenIcon, pOpenIcon, 0, &PlayButton) || WasListboxItemActivated || Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER) || (!BrowsingScreenshots && Input()->KeyPress(KEY_P) && !GameClient()->m_GameConsole.IsActive() && !m_DemoSearchInput.IsActive()))
		{
			SetIconMode(false);
			if(pSelectedItem->m_IsDir) // folder
			{
				OpenFolder(*pSelectedItem);
				// 列表已经重建，本帧不再使用旧选中项绘制后续按钮。
				return;
			}
			else // file
			{
				if(BrowsingScreenshots)
				{
					OpenDemoScreenshotViewer(*pSelectedItem);
				}
				else if(pSelectedItem->IsPoseFile())
				{
					// .poses 没有地图字段：已加载地图就直接打开，没有就先让玩家选一张。
					char aPosesPath[IO_MAX_PATH_LENGTH];
					str_format(aPosesPath, sizeof(aPosesPath), "%s/%s", m_aCurrentDemoFolder, pSelectedItem->m_aFilename);
					QmStartPoseAction(aPosesPath, qm_pose_map::EAction::OPEN, nullptr);
					return;
				}
				else if(Client()->State() == IClient::STATE_ONLINE)
				{
					if(gs_DemoConfirmAction != EDemoConfirm::NONE)
						return;
					gs_PendingDemoPath = std::string(m_aCurrentDemoFolder) + "/" + pSelectedItem->m_aFilename;
					gs_PendingDemoStorage = pSelectedItem->m_StorageType;
					ShowDemoConfirm(Ui(), EDemoConfirm::PLAY_DEMO, Localize("Are you sure that you want to disconnect and play this demo?"));
				}
				else
				{
					CMenus::PopupConfirmPlayDemo();
				}
				return;
			}
		}
		SetIconMode(false);
		GameClient()->m_Tooltips.DoToolTip(&s_PlayButton, &PlayButton, pPlayTooltip);
	}

	if(BrowsingScreenshots && HasSingleSelection && pSelectedItem != nullptr && !pSelectedItem->m_IsDir &&
		(str_endswith_nocase(pSelectedItem->m_aFilename, ".png") != nullptr || str_endswith_nocase(pSelectedItem->m_aFilename, ".webp") != nullptr))
	{
		CUIRect WatermarkButton;
		RightGroup.VSplitRight(ButtonWidth, &RightGroup, &WatermarkButton);
		if(RightGroup.w > TightSpacing)
			RightGroup.VSplitRight(TightSpacing, &RightGroup, nullptr);
		if(DoDemoScreenshotWatermarkButton(WatermarkButton))
		{
			if(!ApplyDemoScreenshotWatermark(*pSelectedItem))
				qm_ui::Toast(EQmToastKind::FAILED, Localize("Unable to save the watermarked screenshot"));
		}
	}

	HasSingleSelection =
		NumSelectedDemos() == 1 &&
		m_DemolistSelectedIndex >= 0 &&
		m_DemolistSelectedIndex < (int)m_vpFilteredDemos.size() &&
		IsDemoItemSelected(*m_vpFilteredDemos[m_DemolistSelectedIndex]);
	pSelectedItem = HasSingleSelection ? m_vpFilteredDemos[m_DemolistSelectedIndex] : nullptr;
	NumSelectedDeletable = NumSelectedDeletableDemos();
	NumExportable = BrowsingScreenshots ? 0 : NumSelectedExportableDemos();
#if defined(CONF_VIDEORECORDER)
	RenderPose = !BrowsingScreenshots && pSelectedItem && !pSelectedItem->m_IsDir && pSelectedItem->IsPoseFile();
#endif
	if(CanViewOnline(pSelectedItem))
	{
		CUIRect ViewButton;
		RightGroup.VSplitRight(ButtonWidth, &RightGroup, &ViewButton);
		if(RightGroup.w > TightSpacing)
			RightGroup.VSplitRight(TightSpacing, &RightGroup, nullptr);
		static CButtonContainer s_ViewButton;
		auto &Viewer = GameClient()->m_RankGhost;
		SetIconMode(true);
		const bool Clicked = DoButton_Menu_QmIcon(&s_ViewButton, EQmIcon::EYE, FONT_ICON_EYE, Viewer.IsBusy() ? -1 : 0, &ViewButton);
		SetIconMode(false);
		GameClient()->m_Tooltips.DoToolTip(&s_ViewButton, &ViewButton, Viewer.IsBusy() ? Localize("Loading Demo") : Localize("View replay"));
		if(Clicked && !Viewer.IsBusy())
		{
			const std::string Path = std::string(m_aCurrentDemoFolder) + "/" + pSelectedItem->m_aFilename;
			Viewer.ImportDemo(Path.c_str(), pSelectedItem->m_StorageType);
			return;
		}
	}
	const bool CanDownloadRankDemoNow = !BrowsingScreenshots && HasSingleSelection && pSelectedItem != nullptr && pSelectedItem->IsDemoFile() && pSelectedItem->m_InfosLoaded && pSelectedItem->m_Valid && pSelectedItem->m_Info.m_aMapName[0] != '\0';
	if(CanDownloadRankDemoNow)
	{
		CUIRect DownloadButton;
		RightGroup.VSplitRight(ButtonWidth, &RightGroup, &DownloadButton);
		if(RightGroup.w > TightSpacing)
			RightGroup.VSplitRight(TightSpacing, &RightGroup, nullptr);
		SetIconMode(true);
		static CButtonContainer s_RankDemoDownloadButton;
		const bool DownloadActive = m_RankDemoDownloadStage != ERankDemoDownloadStage::IDLE;
		if(DoButton_Menu_QmIcon(&s_RankDemoDownloadButton, EQmIcon::FILE, FONT_ICON_FILE, DownloadActive ? -1 : 0, &DownloadButton))
			StartRankDemoDownload(pSelectedItem->m_Info.m_aMapName);
		GameClient()->m_Tooltips.DoToolTip(&s_RankDemoDownloadButton, &DownloadButton, DownloadActive ? Localize("Downloading rank 1 demo") : Localize("Download the rank 1 demo for this map"));
		SetIconMode(false);
	}

	if(m_aCurrentDemoFolder[0] != '\0')
	{
		if(HasSingleSelection && IsDemoItemDeletable(*pSelectedItem))
		{
			// rename button
			CUIRect RenameButton;
			RightGroup.VSplitRight(ButtonWidth, &RightGroup, &RenameButton);
			if(RightGroup.w > TightSpacing)
				RightGroup.VSplitRight(TightSpacing, &RightGroup, nullptr);
			SetIconMode(true);
			static CButtonContainer s_RenameButton;
			if(DoButton_Menu_QmIcon(&s_RenameButton, EQmIcon::PENCIL, FONT_ICON_PENCIL, 0, &RenameButton))
			{
				SetIconMode(false);
				m_Popup = POPUP_RENAME_DEMO;
				if(pSelectedItem->m_IsDir)
				{
					m_DemoRenameInput.Set(pSelectedItem->m_aFilename);
				}
				else
				{
					char aNameWithoutExt[IO_MAX_PATH_LENGTH];
					fs_split_file_extension(pSelectedItem->m_aFilename, aNameWithoutExt, sizeof(aNameWithoutExt));
					m_DemoRenameInput.Set(aNameWithoutExt);
				}
				Ui()->SetActiveItem(&m_DemoRenameInput);
				return;
			}
			const char *pRenameTooltip = pSelectedItem->m_IsDir ? Localize("Rename folder") : (BrowsingScreenshots ? Localize("Rename screenshot") : Localize("Rename demo"));
			GameClient()->m_Tooltips.DoToolTip(&s_RenameButton, &RenameButton, pRenameTooltip);
			SetIconMode(false);
		}

		if(NumSelectedDeletable > 0)
		{
			static CButtonContainer s_DeleteButton;
			CUIRect DeleteButton;
			RightGroup.VSplitRight(ButtonWidth, &RightGroup, &DeleteButton);
			if(RightGroup.w > TightSpacing)
				RightGroup.VSplitRight(TightSpacing, &RightGroup, nullptr);
			SetIconMode(true);
			const bool DeleteHotkey = !GameClient()->m_GameConsole.IsActive() && !m_DemoSearchInput.IsActive() &&
						  (Ui()->ConsumeHotkey(CUi::HOTKEY_DELETE) ||
							  (Input()->ModifierIsPressed() && !Input()->ShiftIsPressed() && !Input()->AltIsPressed() && Input()->KeyPress(KEY_D)));
			if(DoButton_Menu_QmIcon(&s_DeleteButton, EQmIcon::TRASH, FONT_ICON_TRASH, 0, &DeleteButton) || DeleteHotkey)
			{
				SetIconMode(false);
				PrepareDemoDeleteTargetsFromSelection();
				if(m_vDemoDeleteTargets.empty())
					return;

				if(m_vDemoDeleteTargets.size() == 1)
				{
					char aBuf[128 + IO_MAX_PATH_LENGTH];
					str_format(aBuf, sizeof(aBuf), m_vDemoDeleteTargets[0].m_IsDir ? Localize("Are you sure that you want to delete the folder '%s'?") : (BrowsingScreenshots ? Localize("Are you sure that you want to delete the screenshot '%s'?") : Localize("Are you sure that you want to delete the demo '%s'?")), m_vDemoDeleteTargets[0].m_Selection.m_aFilename);
					ShowDemoConfirm(Ui(), EDemoConfirm::DELETE_SELECTED, aBuf);
				}
				else
				{
					char aBuf[128];
					str_format(aBuf, sizeof(aBuf), Localize("Are you sure that you want to delete %d selected items?"), (int)m_vDemoDeleteTargets.size());
					ShowDemoConfirm(Ui(), EDemoConfirm::DELETE_SELECTED, aBuf);
				}
				return;
			}
			const char *pDeleteTooltip = NumSelectedDeletable > 1 ? Localize("Delete selected items") : (pSelectedItem != nullptr && pSelectedItem->m_IsDir ? Localize("Delete folder") : (BrowsingScreenshots ? Localize("Delete screenshot") : Localize("Delete demo")));
			GameClient()->m_Tooltips.DoToolTip(&s_DeleteButton, &DeleteButton, pDeleteTooltip);
			SetIconMode(false);
		}

#if !defined(CONF_VIDEORECORDER)
		// 手机端没有视频渲染（Android 的 VIDEORECORDER 关闭），但必须有导出入口：
		// 打开系统文件对话框，把选中的 demo 另存到手机可见的位置。
		if(qm_mobile_spectator::PlatformSupported() && pSelectedItem != nullptr && !pSelectedItem->m_IsDir)
		{
			CUIRect ExportButton;
			RightGroup.VSplitRight(ButtonWidth, &RightGroup, &ExportButton);
			if(RightGroup.w > TightSpacing)
				RightGroup.VSplitRight(TightSpacing, &RightGroup, nullptr);
			SetIconMode(true);
			static CButtonContainer s_ExportDemoButton;
			if(DoButton_Menu_QmIcon(&s_ExportDemoButton, EQmIcon::DOWNLOAD_SIMPLE, FONT_ICON_DOWNLOAD_SIMPLE, 0, &ExportButton))
			{
				SetIconMode(false);
				// 只导出当前选中的这个文件，直接落进系统下载目录，不弹目录浏览。
				char aDir[IO_MAX_PATH_LENGTH];
				Storage()->GetCompletePath(pSelectedItem->m_StorageType, m_aCurrentDemoFolder[0] == '\0' ? pBaseFolder : m_aCurrentDemoFolder, aDir, sizeof(aDir));
				char aPath[IO_MAX_PATH_LENGTH];
				str_format(aPath, sizeof(aPath), "%s/%s", aDir, pSelectedItem->m_aFilename);
				GameClient()->m_QmMobileSpectator.ExportFile(aPath);
				return;
			}
			GameClient()->m_Tooltips.DoToolTip(&s_ExportDemoButton, &ExportButton, Localize("Export to downloads"));
			SetIconMode(false);
		}
#endif
		if(NumExportable > 0 || RenderPose)
		{
			CUIRect RenderButton;
			RightGroup.VSplitRight(std::min(ExportWidth, RightGroup.w), &RightGroup, &RenderButton);
			static CButtonContainer s_RenderButton;
			str_format(aBatchLabel, sizeof(aBatchLabel), Localize("Batch render (%d)"), NumExportable);
#if !defined(CONF_VIDEORECORDER)
			str_format(aBatchLabel, sizeof(aBatchLabel), Localize("Export %d replays"), NumExportable);
#endif
			const bool Clicked = NumExportable > 1 ?
						     DoButton_Menu(&s_RenderButton, aBatchLabel, 0, &RenderButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL,
							     ui_token::radius::BASE, 0.0f, ui_token::color::NEUTRAL_WHITE, nullptr, ui_token::font::SMALL) != 0 :
						     DoButton_Menu_QmIcon(&s_RenderButton, EQmIcon::VIDEO, FONT_ICON_VIDEO, 0, &RenderButton) != 0;
			if(Clicked)
			{
#if defined(CONF_VIDEORECORDER)
				if(RenderPose)
				{
					char aBaseName[IO_MAX_PATH_LENGTH];
					fs_split_file_extension(pSelectedItem->m_aFilename, aBaseName, sizeof(aBaseName));
					char aPosesPath[IO_MAX_PATH_LENGTH];
					str_format(aPosesPath, sizeof(aPosesPath), "%s/%s", m_aCurrentDemoFolder, pSelectedItem->m_aFilename);
					QmStartPoseAction(aPosesPath, qm_pose_map::EAction::RENDER, aBaseName);
					return;
				}
#endif
				OpenBrowserDemoExport();
				return;
			}
			GameClient()->m_Tooltips.DoToolTip(&s_RenderButton, &RenderButton,
				RenderPose ? Localize("Render pose file") : NumExportable > 1 ? aBatchLabel :
												Localize("Export replay"));
		}
	}
}

void CMenus::PopupConfirmPlayDemo()
{
	CDemoItem *pSelectedDemo = GetSelectedDemo();
	if(pSelectedDemo == nullptr)
	{
		qm_ui::Toast(EQmToastKind::FAILED, Localize("No demo selected"));
		return;
	}
	char aBuf[IO_MAX_PATH_LENGTH];
	str_format(aBuf, sizeof(aBuf), "%s/%s", m_aCurrentDemoFolder, pSelectedDemo->m_aFilename);
	if(!Storage()->FileExists(aBuf, pSelectedDemo->m_StorageType))
	{
		char aError[IO_MAX_PATH_LENGTH + 128];
		str_format(aError, sizeof(aError), Localize("Failed to open file '%s'.", "Editor"), aBuf);
		ShowDemoError(Ui(), aError);
		return;
	}
	GameClient()->m_DemoCamera.PrepareSource(aBuf, pSelectedDemo->m_StorageType);
	const char *pError = Client()->DemoPlayer_Play(aBuf, pSelectedDemo->m_StorageType);
	m_LastPauseChange = -1.0f;
	m_LastSpeedChange = -1.0f;
	if(pError)
	{
		ShowDemoError(Ui(), pError);
	}
	else
	{
		Ui()->SetActiveItem(nullptr);
		return;
	}
}

void CMenus::QmRequestPoseMap(const char *pPosesPath, qm_pose_map::EAction Action, const char *pOutputName)
{
	// 界面按钮和引擎（Windows 双击 .poses）共用这一条入口：
	// 先把这次请求记下来，再把玩家带回回放列表，弹窗只负责选择地图。
	auto &State = m_QmPoseMap;
	State.m_Selection.Begin(Action, pPosesPath, pOutputName);
	State.m_IndexStarted = false;
	State.m_Attempted = false;
	State.m_aSelectedPath[0] = '\0';
	State.m_aCachedQuery[0] = '\0';
	State.m_Input.Clear();
	State.m_vMatches.clear();
	State.m_vKnownPaths.clear();
	State.m_ListBox.ResetScroll();
	State.m_FocusInput = true;
	// 弹窗同时提供「预览」和「渲染」，输出选项常显：同一个框里两个动作，不再按入口切换形态。
	State.m_RenderMode = true;
	// 选项从配置回填：这三项是玩家的长期偏好，不该每次重选。
	State.m_RenderOutput = g_Config.m_QmPoseOutput;
	State.m_RenderScale = qm_pose::NormalizeCaptureScale(g_Config.m_QmPoseCaptureScale);
	State.m_RenderEntityLayer = g_Config.m_QmPoseEntityLayer != 0;
	State.m_RenderSharpen = g_Config.m_QmPoseSharpen;
	if(State.m_RenderMode)
	{
		State.m_Selection.SetOutput(State.m_RenderOutput == 1 ? qm_pose_map::EOutput::WEBP : qm_pose_map::EOutput::PNG);
		State.m_Selection.SetCaptureScale(State.m_RenderScale);
		State.m_Selection.SetEntityLayer(State.m_RenderEntityLayer);
	}
	m_Popup = POPUP_QM_POSE_MAP;

	SetShowStart(false);
	SetMenuPage(PAGE_DEMOS);
	// 弹窗要自己吃鼠标和键盘：把菜单切成活跃态，软件光标、输入捕获和热键才会走正常路径。
	SetActive(true);
	Ui()->SetActiveItem(nullptr);
}

void CMenus::QmStartPoseAction(const char *pPosesPath, qm_pose_map::EAction Action, const char *pOutputName)
{
	const qm_pose_map::SPlan Plan = qm_pose_map::PlanStart(Action, pPosesPath, pOutputName, Client()->GetCurrentMapPath());
	// 没有地图就不要硬开：换弹窗让玩家选择，绝不退回 dm1。
	// 渲染即使已经有地图也要问一句时长（输出是一段视频，不是一帧截图）。
	if(Plan.m_NeedsSelection || Action == qm_pose_map::EAction::RENDER)
	{
		QmRequestPoseMap(pPosesPath, Action, pOutputName);
		return;
	}
	Console()->ExecuteLine(Plan.m_Command.c_str(), IConsole::CLIENT_ID_UNSPECIFIED, false);
	Ui()->SetActiveItem(nullptr);
	if(Client()->PoseSessionActive())
	{
		SetActive(false);
		// 预览没有时间轴：进来就把控制条叫出来，玩家才知道 Esc 能换取景、拍一张。
		if(Action == qm_pose_map::EAction::OPEN)
			m_QmPoseHud.m_Open = true;
	}
}

void CMenus::QmConfirmPoseMap(qm_pose_map::EAction Action)
{
	auto &State = m_QmPoseMap;
	State.m_Attempted = true;
	State.m_Selection.SetAction(Action);
	std::string Command;
	// 列表点选过的地图优先用完整路径：输入框里放的是去掉指纹的可读名字，
	// maps/ 与 downloadedmaps/ 里有同名地图时只看名字无法区分。
	// 玩家改过输入框（和回填文本不一致）就按他敲的内容重新解析。
	const char *pInput = State.m_Input.GetString();
	if(State.m_aSelectedPath[0] != '\0' && str_comp(pInput, State.m_aProgrammaticInput) == 0)
		pInput = State.m_aSelectedPath;
	if(State.m_RenderMode)
	{
		State.m_Selection.SetOutput(State.m_RenderOutput == 1 ? qm_pose_map::EOutput::WEBP : qm_pose_map::EOutput::PNG);
		State.m_Selection.SetCaptureScale(State.m_RenderScale);
		State.m_Selection.SetEntityLayer(State.m_RenderEntityLayer);
	}
	// 失败时保持弹窗：输入、列表和当前选中都还在，错误显示在列表下方。
	if(!State.m_Selection.Confirm(pInput, State.m_vKnownPaths, Command))
		return;

	m_Popup = POPUP_NONE;
	State.m_Input.Clear();
	State.m_vMatches.clear();
	State.m_vKnownPaths.clear();
	State.m_aSelectedPath[0] = '\0';
	State.m_aCachedQuery[0] = '\0';
	State.m_IndexStarted = false;
	State.m_Attempted = false;
	State.m_FocusInput = false;
	Ui()->SetActiveItem(nullptr);
	Console()->ExecuteLine(Command.c_str(), IConsole::CLIENT_ID_UNSPECIFIED, false);
	// 会话真的建立起来了才关菜单：让合影画面/录制画面露出来，而不是继续看着回放列表。
	if(Client()->PoseSessionActive())
	{
		SetActive(false);
		if(Action == qm_pose_map::EAction::OPEN)
		{
			g_Config.m_ClOverlayEntities = State.m_RenderEntityLayer ? 100 : 0;
			m_QmPoseHud.m_Open = true;
		}
	}
}

void CMenus::QmCancelPoseMap()
{
	auto &State = m_QmPoseMap;
	// 取消必须彻底清空：下一次打开不能沿用这一次的选择。
	State.m_Selection.Cancel();
	State.m_Input.Clear();
	State.m_vMatches.clear();
	State.m_vKnownPaths.clear();
	State.m_aSelectedPath[0] = '\0';
	State.m_aCachedQuery[0] = '\0';
	State.m_IndexStarted = false;
	State.m_Attempted = false;
	State.m_FocusInput = false;
	m_Popup = POPUP_NONE;
	Ui()->SetActiveItem(nullptr);
}

bool CMenus::QmPoseHudActive()
{
	// 会话还在、HUD 打开、菜单页没铺上来，三者同时成立才算 HUD 在吃输入。
	// 弹窗（例如回头改渲染设置）盖在上面时，鼠标和键位让给弹窗；
	// 抓帧的那几帧也要让位，否则软件光标会被一起拍进照片。
	return m_QmPoseHud.m_Open && !IsActive() && !QmPoseMapPopupOpen() &&
	       Client()->PoseSessionActive() && !Client()->PoseCaptureActive();
}

void CMenus::RenderQmPoseHud(CUIRect MainView)
{
	if(!QmPoseHudActive())
		return;

	auto &State = m_QmPoseHud;
	auto &PoseMap = m_QmPoseMap;

	// 版式照回放 HUD 的卡片：贴底居中、整张可拖、拖动范围夹在屏幕内。
	// 高度固定：预览没有时间轴、倍速和切片条，只留名称、信息、取景、动作四行。
	constexpr float CARD_HEIGHT = 8.0f + 18.0f + 4.0f + 14.0f + 6.0f + 24.0f + 6.0f + 24.0f + 8.0f;
	const float Width = std::min(560.0f, std::max(0.0f, MainView.w - 24.0f));
	const CUIRect Base = {MainView.x + (MainView.w - Width) * 0.5f, MainView.y + MainView.h - CARD_HEIGHT - 12.0f, Width, CARD_HEIGHT};
	CUIRect Card = qm_demo_ui::DraggedPlayerRect(MainView, Base, State.m_PositionOffset.x, State.m_PositionOffset.y);
	RenderDemoCard(Card);
	CUiScopedGaussianBlurSuppression BlurSuppression(Ui());
	State.m_CardRect = Card;

	CUIRect Content = Card;
	Content.Margin(8.0f, &Content);
	CUIRect NameBar, InfoBar, ControlsBar, ActionBar;
	Content.HSplitTop(18.0f, &NameBar, &Content);
	const CUIRect DragRect = qm_demo_ui::PanelDragRect(Card, NameBar, Ui()->DirectTouchInput());
	Content.HSplitTop(4.0f, nullptr, &Content);
	Content.HSplitTop(14.0f, &InfoBar, &Content);
	Content.HSplitTop(6.0f, nullptr, &Content);
	Content.HSplitTop(24.0f, &ControlsBar, &Content);
	Content.HSplitTop(6.0f, nullptr, &Content);
	Content.HSplitTop(24.0f, &ActionBar, &Content);

	// 拖动整张卡片：和回放 HUD 同一套操作，点空白处拖走，按钮仍然优先拿到点击。
	{
		enum EDragOperation
		{
			OP_NONE,
			OP_DRAGGING,
			OP_CLICKED
		};
		if(!QmPoseHudActive())
			State.m_DragOperation = OP_NONE;

		bool Clicked;
		bool Abrupted;
		if(int Result = Ui()->DoDraggableButtonLogic(&State.m_DragOperation, 8, &DragRect, &Clicked, &Abrupted))
		{
			if(State.m_DragOperation == OP_NONE && Result == 1)
			{
				State.m_DragInitialMouse = Ui()->MousePos();
				State.m_DragOperation = OP_CLICKED;
			}
			if(Clicked || Abrupted)
				State.m_DragOperation = OP_NONE;
			if(State.m_DragOperation == OP_CLICKED && length(Ui()->MousePos() - State.m_DragInitialMouse) > 5.0f)
			{
				State.m_DragOperation = OP_DRAGGING;
				State.m_DragInitialMouse -= State.m_PositionOffset;
			}
			if(State.m_DragOperation == OP_DRAGGING)
			{
				State.m_PositionOffset = Ui()->MousePos() - State.m_DragInitialMouse;
				const CUIRect Dragged = qm_demo_ui::DraggedPlayerRect(MainView, Base, State.m_PositionOffset.x, State.m_PositionOffset.y);
				State.m_PositionOffset = vec2(Dragged.x - Base.x, Dragged.y - Base.y);
			}
		}
	}

	// .poses 只带文件名：只取最后一段，标题上不铺一整条绝对路径。
	const char *pSource = Client()->PoseSource();
	const char *pSourceName = pSource;
	for(const char *p = pSource; *p != '\0'; ++p)
	{
		if(*p == '/' || *p == '\\')
			pSourceName = p + 1;
	}

	// 名称行：左边说明这是预览（不写盘），右边是文件名；X 只收起卡片，不退出会话。
	CUIRect TitleBar = NameBar;
	CUIRect CloseButton;
	TitleBar.VSplitRight(18.0f, &TitleBar, &CloseButton);
	{
		static CButtonContainer s_PoseHudCloseButton;
		if(Ui()->DoButton_QmIcon(&s_PoseHudCloseButton, EQmIcon::CLOSE, FONT_ICON_XMARK, 0, &CloseButton, BUTTONFLAG_LEFT))
		{
			State.m_Open = false;
			State.m_DragOperation = 0;
			Ui()->SetActiveItem(nullptr);
		}
	}
	{
		char aTitle[IO_MAX_PATH_LENGTH + 64];
		str_format(aTitle, sizeof(aTitle), "%s · %s", Localize("Pose preview"), pSourceName[0] != '\0' ? pSourceName : Localize("Poses"));
		CUIRect Title = TitleBar;
		SLabelProperties TitleProps;
		TitleProps.m_MaxWidth = (int)Title.w;
		TitleProps.m_DisallowNewline = true;
		TitleProps.m_EllipsisAtEnd = true;
		TitleProps.m_EnableWidthCheck = false;
		Ui()->DoLabel(&Title, aTitle, 12.0f, TEXTALIGN_ML, TitleProps);
	}

	// 信息行：一眼看到「哪张地图、出多大、什么格式」，右侧是当前放大倍数。
	{
		const char *pMapPath = Client()->GetCurrentMapPath();
		const char *pMapName = pMapPath;
		for(const char *p = pMapPath; *p != '\0'; ++p)
		{
			if(*p == '/' || *p == '\\')
				pMapName = p + 1;
		}
		const qm_pose_map::EOutput Output = PoseMap.m_RenderOutput == 1 ? qm_pose_map::EOutput::WEBP : qm_pose_map::EOutput::PNG;
		const std::string MapLabel = pMapName[0] != '\0' ? qm_pose_map::DisplayName(pMapName) : std::string(Localize("No map"));
		// 目标尺寸和拍摄走同一份计算：超过像素预算时这里先显示降级后的真实倍数，
		// 玩家不会以为选了 4x 就真出了 4 倍图。预算与抓帧共用 ConfiguredPixelBudget，
		// 否则这里按旧的 8K 常量算、实际抓帧按配置算，显示和出图会对不上。
		const qm_pose::SCaptureSize Captured = qm_pose::ComputeCaptureSize(
			Graphics()->ScreenWidth(), Graphics()->ScreenHeight(), PoseMap.m_RenderScale,
			qm_pose::MAX_CAPTURE_DIMENSION, qm_pose::ConfiguredPixelBudget(g_Config.m_QmPoseCaptureMaxMegapixels));
		const int EffectiveScale = Captured.m_Width > 0 ? Captured.m_Scale : PoseMap.m_RenderScale;
		const int OutputWidth = Captured.m_Width > 0 ? Captured.m_Width : Graphics()->ScreenWidth();
		const int OutputHeight = Captured.m_Height > 0 ? Captured.m_Height : Graphics()->ScreenHeight();
		char aInfo[IO_MAX_PATH_LENGTH + 128];
		str_format(aInfo, sizeof(aInfo), "%s · %dx · %s · %dx%d", MapLabel.c_str(), EffectiveScale,
			Output == qm_pose_map::EOutput::WEBP ? "WebP" : "PNG", OutputWidth, OutputHeight);

		CUIRect InfoLeft = InfoBar;
		CUIRect InfoRight;
		InfoLeft.VSplitRight(56.0f, &InfoLeft, &InfoRight);
		SLabelProperties InfoProps;
		InfoProps.SetColor(TextRender()->DefaultTextColor().WithMultipliedAlpha(0.62f));
		InfoProps.m_MaxWidth = (int)InfoLeft.w;
		InfoProps.m_DisallowNewline = true;
		InfoProps.m_EllipsisAtEnd = true;
		InfoProps.m_EnableWidthCheck = false;
		Ui()->DoLabel(&InfoLeft, aInfo, 11.0f, TEXTALIGN_ML, InfoProps);

		char aZoom[32];
		str_format(aZoom, sizeof(aZoom), "%d%%", (int)(Client()->PoseCameraZoomLevel() * 100.0f + 0.5f));
		Ui()->DoLabel(&InfoRight, aZoom, 11.0f, TEXTALIGN_MR, InfoProps);
	}

	// ui_widget 的开关要一份上下文（动画/树/作用域），每帧重建。
	IUiContext ToggleCtx;
	ToggleCtx.m_pUi = Ui();
	ToggleCtx.m_pAnim = &GameClient()->UiRuntimeV2()->AnimRuntime();
	ToggleCtx.m_pTree = &GameClient()->UiRuntimeV2()->Tree();
	ToggleCtx.m_ScopeHash = MakeUiScopeHash("qm_pose_hud");
	ToggleCtx.m_FrameDt = GameClient()->UiRuntimeV2()->FrameDt();

	// 取景行：− / 适配 / + 控制镜头，右侧是「是否显示实体层」的开关（所见即所拍）。
	{
		CUIRect Row = ControlsBar;
		CUIRect EntityButton = {Row.x + Row.w - 158.0f, Row.y, 158.0f, Row.h};
		CUIRect Left = Row;
		Left.w = std::max(0.0f, EntityButton.x - 8.0f - Left.x);
		CUIRect ZoomOut, ZoomIn, FitButton;
		Left.VSplitLeft(28.0f, &ZoomOut, &Left);
		Left.VSplitLeft(4.0f, nullptr, &Left);
		Left.VSplitLeft(28.0f, &ZoomIn, &Left);
		Left.VSplitLeft(8.0f, nullptr, &Left);
		FitButton = Left;

		static CButtonContainer s_PoseHudZoomOutButton;
		static CButtonContainer s_PoseHudZoomInButton;
		static CButtonContainer s_PoseHudFitButton;
		if(DoButton_Menu(&s_PoseHudZoomOutButton, "-", 0, &ZoomOut))
			Client()->PoseCameraZoomBy(1.0f / 1.25f);
		if(DoButton_Menu(&s_PoseHudZoomInButton, "+", 0, &ZoomIn))
			Client()->PoseCameraZoomBy(1.25f);
		if(DoButton_Menu(&s_PoseHudFitButton, Localize("Fit view"), 0, &FitButton))
			Client()->PoseCameraFit();
		// 实体层用开关而不是按钮：文案直接问「是否显示实体层」，
		// 改的就是拍摄时用的 cl_overlay_entities，预览里所见即所拍。
		CUIRect EntityLabel = EntityButton;
		CUIRect EntitySwitch;
		EntityLabel.VSplitRight(36.0f, &EntityLabel, &EntitySwitch);
		EntitySwitch.HMargin(3.0f, &EntitySwitch);
		SLabelProperties EntityProps;
		EntityProps.m_MaxWidth = EntityLabel.w - 4.0f;
		EntityProps.m_DisallowNewline = true;
		EntityProps.m_EllipsisAtEnd = true;
		EntityProps.m_EnableWidthCheck = false;
		Ui()->DoLabel(&EntityLabel, Localize("Show entity layer"), 11.5f, TEXTALIGN_ML, EntityProps);
		// Toggle 写的是 0/1，而 cl_overlay_entities 的「开」是 100：用影子值中转。
		static int s_PoseHudEntityValue = 0;
		bool EntitiesOn = g_Config.m_ClOverlayEntities != 0;
		s_PoseHudEntityValue = EntitiesOn ? 1 : 0;
		if(ui_widget::Toggle(ToggleCtx, &s_PoseHudEntityValue, &EntitiesOn, EntitySwitch, true))
		{
			g_Config.m_ClOverlayEntities = EntitiesOn ? 100 : 0;
			PoseMap.m_RenderEntityLayer = EntitiesOn;
		}
	}

	// 动作行：拍一张（留在预览里）/ 渲染（出图即收尾）/ 退出预览。
	{
		CUIRect ShotButton, RenderButton, LeaveButton;
		constexpr float GAP = 8.0f;
		const float ButtonWidth = (ActionBar.w - GAP * 2.0f) / 3.0f;
		CUIRect Row = ActionBar;
		Row.VSplitLeft(ButtonWidth, &ShotButton, &Row);
		Row.VSplitLeft(GAP, nullptr, &Row);
		Row.VSplitLeft(ButtonWidth, &RenderButton, &Row);
		Row.VSplitLeft(GAP, nullptr, &Row);
		LeaveButton = Row;

		// 输出文件名由会话自己的 .poses 派生：玩家不用再挑一次文件，也不会覆盖别人的图。
		char aBase[IO_MAX_PATH_LENGTH];
		str_copy(aBase, pSourceName);
		char *pDot = nullptr;
		for(char *p = aBase; *p != '\0'; ++p)
		{
			if(*p == '.')
				pDot = p;
		}
		if(pDot != nullptr)
			*pDot = '\0';
		if(aBase[0] == '\0')
			str_copy(aBase, "scene");
		const qm_pose_map::EOutput Output = PoseMap.m_RenderOutput == 1 ? qm_pose_map::EOutput::WEBP : qm_pose_map::EOutput::PNG;
		char aOutputName[IO_MAX_PATH_LENGTH];
		str_format(aOutputName, sizeof(aOutputName), "poses_%s.%s", aBase, qm_pose_map::OutputExtension(Output));

		static CButtonContainer s_PoseHudShotButton;
		static CButtonContainer s_PoseHudRenderButton;
		static CButtonContainer s_PoseHudLeaveButton;
		if(DoButton_Menu(&s_PoseHudShotButton, Localize("Take photo"), 0, &ShotButton))
			Client()->RequestPoseCapture(aOutputName, PoseMap.m_RenderScale, true, PoseMap.m_RenderSharpen, g_Config.m_ClOverlayEntities != 0);
		if(DoButton_Menu(&s_PoseHudRenderButton, Localize("Render"), 0, &RenderButton))
		{
			State.m_Open = false;
			Ui()->SetActiveItem(nullptr);
			Client()->RequestPoseCapture(aOutputName, PoseMap.m_RenderScale, false, PoseMap.m_RenderSharpen, g_Config.m_ClOverlayEntities != 0);
			return;
		}
		if(DoButton_Menu(&s_PoseHudLeaveButton, Localize("Leave preview"), 0, &LeaveButton))
		{
			State.m_Open = false;
			State.m_DragOperation = 0;
			Ui()->SetActiveItem(nullptr);
			Console()->ExecuteLine("poses_close", IConsole::CLIENT_ID_UNSPECIFIED, false);
			return;
		}
	}
}

int CMenus::QmPoseMapScan(const CFsFileInfo *pInfo, int IsDir, int StorageType, void *pUser)
{
	auto *pState = static_cast<SQmPoseMapState *>(pUser);
	if(str_comp(pInfo->m_pName, ".") == 0 || str_comp(pInfo->m_pName, "..") == 0)
		return 0;
	if(!IsDir && !QmMapUpload::IsMapFilename(pInfo->m_pName))
		return 0;
	QmMapUpload::SMapFile File;
	if(str_length(pState->m_aFolder) + str_length(pInfo->m_pName) + 2 > (int)sizeof(File.m_aPath))
		return 0;
	str_copy(File.m_aFilename, pInfo->m_pName);
	str_format(File.m_aPath, sizeof(File.m_aPath), "%s/%s", pState->m_aFolder, pInfo->m_pName);
	File.m_IsDirectory = IsDir != 0;
	File.m_StorageType = StorageType;
	pState->m_vEntries.push_back(File);
	return 0;
}

void CMenus::PopulateQmPoseMapBrowser()
{
	auto &State = m_QmPoseMap;
	State.m_vEntries.clear();
	State.m_ListBox.ResetScroll();
	if(State.m_aFolder[0] == '\0')
	{
		// 根列表：只放两个真实存在的目录入口，玩家一眼知道去哪找地图。
		for(const char *pRoot : {"maps", "downloadedmaps"})
		{
			QmMapUpload::SMapFile Folder;
			str_copy(Folder.m_aFilename, pRoot);
			str_copy(Folder.m_aPath, pRoot);
			Folder.m_IsDirectory = true;
			Folder.m_StorageType = IStorage::TYPE_ALL;
			State.m_vEntries.push_back(Folder);
		}
		return;
	}
	QmMapUpload::SMapFile Parent;
	str_copy(Parent.m_aFilename, "..");
	str_copy(Parent.m_aPath, State.m_aFolder);
	Parent.m_IsDirectory = true;
	Parent.m_StorageType = State.m_StorageType;
	State.m_vEntries.push_back(Parent);
	Storage()->ListDirectoryInfo(State.m_StorageType, State.m_aFolder, QmPoseMapScan, &State);
	std::stable_sort(State.m_vEntries.begin() + 1, State.m_vEntries.end(), [](const QmMapUpload::SMapFile &Left, const QmMapUpload::SMapFile &Right) {
		if(Left.m_IsDirectory != Right.m_IsDirectory)
			return Left.m_IsDirectory;
		const int NameOrder = str_comp_filenames(Left.m_aFilename, Right.m_aFilename);
		return NameOrder != 0 ? NameOrder < 0 : Left.m_StorageType < Right.m_StorageType;
	});
}

int CMenus::QmPoseMapRowCount()
{
	const bool Searching = m_QmPoseMap.m_SearchMode && !m_QmPoseMap.m_Input.IsEmpty();
	return Searching ? (int)m_QmPoseMap.m_vMatches.size() : (int)m_QmPoseMap.m_vEntries.size();
}

void CMenus::RenderQmPoseMapPopup(CUIRect View)
{
	auto &State = m_QmPoseMap;
	if(!State.m_Selection.Active())
	{
		// 请求已被外部结束（例如重复请求后取消）：收起空弹窗，避免留下一个没有内容的框。
		m_Popup = POPUP_NONE;
		return;
	}

	if(!State.m_IndexStarted)
	{
		State.m_IndexStarted = true;
		State.m_Index.Reset(Storage()->NumPaths());
		State.m_vMatches.clear();
		State.m_vKnownPaths.clear();
		State.m_aSelectedPath[0] = '\0';
		State.m_aCachedQuery[0] = '\0';
		State.m_aFolder[0] = '\0';
		State.m_SearchMode = false;
		State.m_ListBox.ResetScroll();
		// 默认停在目录浏览：先看到 maps/ 与 downloadedmaps/，而不是一片空列表。
		PopulateQmPoseMapBrowser();
		// 当前已加载的地图先填进输入框：直接回车就等于沿用当前地图。
		const char *pCurrentMap = Client()->GetCurrentMapPath();
		State.m_Input.Set(pCurrentMap != nullptr ? pCurrentMap : "");
		str_copy(State.m_aProgrammaticInput, State.m_Input.GetString());
	}

	// 每帧只扫一个目录：地图目录很大时也不会卡住界面。
	const bool Scanned = State.m_Index.ScanNext(Storage());
	const bool QueryChanged = str_comp(State.m_aCachedQuery, State.m_Input.GetString()) != 0;
	// 玩家自己敲了字才切成跨目录搜索；程序回填（打开时沿用当前地图、点列表项）不算。
	if(QueryChanged && str_comp(State.m_Input.GetString(), State.m_aProgrammaticInput) != 0)
		State.m_SearchMode = true;
	if(Scanned || QueryChanged)
	{
		str_copy(State.m_aCachedQuery, State.m_Input.GetString());
		State.m_vMatches = State.m_Index.Find(State.m_Input.GetString());
		State.m_vKnownPaths.clear();
		for(const QmMapUpload::SMapFile &Known : State.m_Index.Find(""))
			State.m_vKnownPaths.emplace_back(Known.m_aPath);
	}

	// 空输入永远回到目录浏览：清空输入框不该弹回「全库平铺」。
	const bool Searching = State.m_SearchMode && !State.m_Input.IsEmpty();
	// 纵向节奏在本地算一遍并「由可用高度反推列表高度」：
	// 按钮永远贴在可用区底部、错误行在按钮上方、列表吃掉中间剩下的空间。
	// 这样即使外壳给的高度比预期小（不同 UI 缩放/窗口尺寸），按钮也不会被挤出可视区。
	constexpr float BUTTONS_HEIGHT = 26.0f;
	constexpr float BUTTONS_GAP = 8.0f;
	// 渲染模式多两行「输出格式 / 分辨率倍数」：盒子和列表一起下移，按钮仍然贴底。
	const float RenderRowHeight = qm_demo_ui::PoseMapRenderRowsHeight(State.m_RenderMode ? qm_demo_ui::POSE_MAP_RENDER_ROWS : 0);
	const float FixedAbove = qm_demo_ui::POSE_MAP_HINT_HEIGHT + qm_demo_ui::POSE_MAP_GAP + qm_demo_ui::POSE_MAP_ROW_HEIGHT + RenderRowHeight + qm_demo_ui::POSE_MAP_LIST_GAP;
	const float FixedBelow = qm_demo_ui::POSE_MAP_ERROR_HEIGHT + qm_demo_ui::POSE_MAP_GAP + BUTTONS_GAP + BUTTONS_HEIGHT;
	const float ListHeight = std::max(View.h - FixedAbove - FixedBelow, qm_demo_ui::POSE_MAP_ROW_HEIGHT);
	const float RowTop = View.y + qm_demo_ui::POSE_MAP_HINT_HEIGHT + qm_demo_ui::POSE_MAP_GAP;
	const float ListTop = RowTop + qm_demo_ui::POSE_MAP_ROW_HEIGHT + RenderRowHeight + qm_demo_ui::POSE_MAP_LIST_GAP;
	const float ButtonsTop = View.y + View.h - BUTTONS_HEIGHT;
	const float ErrorTop = ButtonsTop - BUTTONS_GAP - qm_demo_ui::POSE_MAP_ERROR_HEIGHT;

	// 三个按钮并排：取消 / 预览 / 渲染。预览和渲染是两个动作，不再让同一个按钮按上下文改名。
	CUIRect Buttons, Abort, Preview, Ok, Rest;
	Buttons = {View.x + 40.0f, ButtonsTop, View.w - 80.0f, 26.0f};
	const float ButtonSlot = (Buttons.w - 16.0f) / 3.0f;
	Buttons.VSplitLeft(ButtonSlot, &Abort, &Rest);
	Rest.VSplitLeft(8.0f, nullptr, &Rest);
	Rest.VSplitLeft(ButtonSlot, &Preview, &Rest);
	Rest.VSplitLeft(8.0f, nullptr, &Rest);
	Ok = Rest;

	// 先画按钮，再画输入框和列表：列表会设置裁剪区，放在后面容易被残留裁剪吃掉。
	static CButtonContainer s_CancelPoseMapButton;
	if(DoButton_Menu(&s_CancelPoseMapButton, Localize("Abort"), 0, &Abort) || Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE))
	{
		QmCancelPoseMap();
		return;
	}
	static CButtonContainer s_PreviewPoseMapButton;
	if(DoButton_Menu(&s_PreviewPoseMapButton, Localize("Preview"), 0, &Preview))
	{
		QmConfirmPoseMap(qm_pose_map::EAction::OPEN);
		return;
	}
	static CButtonContainer s_ConfirmPoseMapButton;
	if(DoButton_Menu(&s_ConfirmPoseMapButton, Localize("Render"), 0, &Ok) || Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER))
	{
		QmConfirmPoseMap(qm_pose_map::EAction::RENDER);
		return;
	}

	// 说明行保持单行：这里只交代「为什么会出现这个框」，不铺第二段文字。
	CUIRect Hint = {View.x, View.y, View.w, qm_demo_ui::POSE_MAP_HINT_HEIGHT};
	SLabelProperties HintProps;
	HintProps.SetColor(TextRender()->DefaultTextColor().WithMultipliedAlpha(0.7f));
	HintProps.m_MaxWidth = (int)Hint.w;
	HintProps.m_DisallowNewline = true;
	HintProps.m_EllipsisAtEnd = true;
	HintProps.m_EnableWidthCheck = false;
	Ui()->DoLabel(&Hint, Localize("This pose file does not record a map. Choose the map used for rendering."), 12.0f, TEXTALIGN_ML, HintProps);
	// 右侧常显当前位置：浏览时是目录，搜索时是搜索范围，玩家不用猜列表里是哪一层。
	{
		CUIRect Where = Hint;
		SLabelProperties WhereProps;
		WhereProps.SetColor(TextRender()->DefaultTextColor().WithMultipliedAlpha(0.55f));
		WhereProps.m_MaxWidth = (int)Hint.w * 4 / 10;
		WhereProps.m_DisallowNewline = true;
		WhereProps.m_EllipsisAtEnd = true;
		WhereProps.m_EnableWidthCheck = false;
		const char *pWhere = Searching ? Localize("Search results") : (State.m_aFolder[0] != '\0' ? State.m_aFolder : Localize("Map folders"));
		Ui()->DoLabel(&Where, pWhere, 12.0f, TEXTALIGN_MR, WhereProps);
	}

	// 输入行：左侧固定标签列，右侧输入框与列表行同高，控件节奏跟渲染弹窗一致。
	CUIRect LabelCol = {View.x, RowTop, 110.0f, qm_demo_ui::POSE_MAP_ROW_HEIGHT};
	CUIRect InputRect = {View.x + 110.0f, RowTop, View.w - 110.0f, qm_demo_ui::POSE_MAP_ROW_HEIGHT};
	Ui()->DoLabel(&LabelCol, Localize("Map name or path:"), 12.0f, TEXTALIGN_ML);

	// 错误行常驻高度：报错时列表和按钮不跳动。
	CUIRect ListArea = {View.x, ListTop, View.w, ListHeight};
	CUIRect ErrorRow = {View.x, ErrorTop, View.w, qm_demo_ui::POSE_MAP_ERROR_HEIGHT};

	IUiContext InputCtx;
	InputCtx.m_pUi = Ui();
	InputCtx.m_pAnim = &GameClient()->UiRuntimeV2()->AnimRuntime();
	InputCtx.m_pTree = &GameClient()->UiRuntimeV2()->Tree();
	InputCtx.m_ScopeHash = MakeUiScopeHash("qm_pose_map_input");
	InputCtx.m_FrameDt = GameClient()->UiRuntimeV2()->FrameDt();
	ui_widget::SInputFieldOptions InputOptions;
	InputOptions.m_pPlaceholder = Localize("Type a map name or pick one below");
	InputOptions.m_FontSize = 12.0f;
	InputOptions.m_Clearable = true;
	if(State.m_FocusInput)
	{
		Ui()->SetActiveItem(&State.m_Input);
		State.m_FocusInput = false;
	}
	ui_widget::InputField(InputCtx, &State.m_Input, InputRect, InputOptions);

	// 输出格式：合影就是一张照片，只做静帧，编码在 PNG / WebP 之间选。
	if(State.m_RenderMode)
	{
		const float FormatTop = RowTop + qm_demo_ui::POSE_MAP_ROW_HEIGHT + qm_demo_ui::POSE_MAP_GAP;
		CUIRect FormatLabel = {View.x, FormatTop, 110.0f, qm_demo_ui::POSE_MAP_ROW_HEIGHT};
		Ui()->DoLabel(&FormatLabel, Localize("Output:"), 12.0f, TEXTALIGN_ML);
		const float Gap = qm_demo_ui::POSE_MAP_GAP;
		const float ButtonWidth = (View.w - 110.0f - Gap * 2.0f) / 3.0f;
		CUIRect FormatRow = {View.x + 110.0f, FormatTop, View.w - 110.0f, qm_demo_ui::POSE_MAP_ROW_HEIGHT};
		CUIRect PngButton, WebpButton, EntityButton;
		FormatRow.VSplitLeft(ButtonWidth, &PngButton, &FormatRow);
		FormatRow.VSplitLeft(Gap, nullptr, &FormatRow);
		FormatRow.VSplitLeft(ButtonWidth, &WebpButton, &FormatRow);
		FormatRow.VSplitLeft(Gap, nullptr, &FormatRow);
		EntityButton = FormatRow;
		static CButtonContainer s_PosePngButton;
		static CButtonContainer s_PoseWebpButton;
		static CButtonContainer s_PoseEntityButton;
		if(DoButton_Menu(&s_PosePngButton, "PNG", State.m_RenderOutput == 0 ? 1 : 0, &PngButton))
		{
			State.m_RenderOutput = 0;
			g_Config.m_QmPoseOutput = 0;
		}
		if(DoButton_Menu(&s_PoseWebpButton, "WebP", State.m_RenderOutput == 1 ? 1 : 0, &WebpButton))
		{
			State.m_RenderOutput = 1;
			g_Config.m_QmPoseOutput = 1;
		}
		// 实体层：打开时用实体铺满背景（地图方块就不会出现在合照里）。
		if(DoButton_Menu(&s_PoseEntityButton, Localize("Entities"), State.m_RenderEntityLayer ? 1 : 0, &EntityButton))
		{
			State.m_RenderEntityLayer = !State.m_RenderEntityLayer;
			g_Config.m_QmPoseEntityLayer = State.m_RenderEntityLayer ? 1 : 0;
		}

		// 分辨率倍数：输出尺寸 = 窗口渲染尺寸 × 倍数，整幅画面按目标尺寸重新光栅化
		// （不是把窗口截图放大），因此 Tee 与名字文字的像素量随倍数线性提升。
		const float ScaleTop = FormatTop + qm_demo_ui::POSE_MAP_ROW_HEIGHT + qm_demo_ui::POSE_MAP_GAP;
		CUIRect ScaleLabel = {View.x, ScaleTop, 110.0f, qm_demo_ui::POSE_MAP_ROW_HEIGHT};
		Ui()->DoLabel(&ScaleLabel, Localize("Resolution:"), 12.0f, TEXTALIGN_ML);
		CUIRect ScaleRow = {View.x + 110.0f, ScaleTop, View.w - 110.0f, qm_demo_ui::POSE_MAP_ROW_HEIGHT};
		const float ScaleButtonWidth = (ScaleRow.w - Gap * 2.0f) / 3.0f;
		static CButtonContainer s_PoseScale1Button;
		static CButtonContainer s_PoseScale2Button;
		static CButtonContainer s_PoseScale4Button;
		static const int s_aPoseScales[] = {1, 2, 4};
		static const char *const s_apPoseScaleLabels[] = {"1x", "2x", "4x"};
		CButtonContainer *const apScaleButtons[] = {&s_PoseScale1Button, &s_PoseScale2Button, &s_PoseScale4Button};
		for(int ScaleIndex = 0; ScaleIndex < 3; ++ScaleIndex)
		{
			CUIRect ScaleButton;
			ScaleRow.VSplitLeft(ScaleButtonWidth, &ScaleButton, &ScaleRow);
			ScaleRow.VSplitLeft(Gap, nullptr, &ScaleRow);
			if(DoButton_Menu(apScaleButtons[ScaleIndex], s_apPoseScaleLabels[ScaleIndex], State.m_RenderScale == s_aPoseScales[ScaleIndex] ? 1 : 0, &ScaleButton))
			{
				State.m_RenderScale = s_aPoseScales[ScaleIndex];
				g_Config.m_QmPoseCaptureScale = State.m_RenderScale;
			}
		}

		// 锐化只影响出图，和输出格式/倍数同一类，所以放在这里而不是预览 HUD。
		const float SharpenTop = ScaleTop + qm_demo_ui::POSE_MAP_ROW_HEIGHT + qm_demo_ui::POSE_MAP_GAP;
		CUIRect SharpenLabel = {View.x, SharpenTop, 110.0f, qm_demo_ui::POSE_MAP_ROW_HEIGHT};
		char aSharpenLabel[64];
		str_format(aSharpenLabel, sizeof(aSharpenLabel), "%s: %d%%", Localize("Sharpen"), State.m_RenderSharpen);
		Ui()->DoLabel(&SharpenLabel, aSharpenLabel, 12.0f, TEXTALIGN_ML);
		CUIRect SharpenRow = {View.x + 110.0f, SharpenTop, View.w - 110.0f, qm_demo_ui::POSE_MAP_ROW_HEIGHT};
		SharpenRow.HMargin(4.0f, &SharpenRow);
		static ui_widget::SDiscreteSliderState s_PoseSharpenSliderState;
		static const int s_PoseSharpenSliderId = 0;
		const IUiContext SharpenCtx = ui_widget::ControlContext(Ui());
		if(ui_widget::DiscreteSlider(SharpenCtx, &s_PoseSharpenSliderId, s_PoseSharpenSliderState, &State.m_RenderSharpen, 0, 60, SharpenRow))
			g_Config.m_QmPoseSharpen = State.m_RenderSharpen;

		// 像素预算：超采样撞到显存/编码上限时的降级阈值，只影响这一次出图。
		// 和输出格式、倍数、锐化同属「出图」参数，所以跟着它们走，
		// 不放在回放卡片的常驻行上（那个位置会让人以为它管普通截图）。
		const float BudgetTop = SharpenTop + qm_demo_ui::POSE_MAP_ROW_HEIGHT + qm_demo_ui::POSE_MAP_GAP;
		CUIRect BudgetLabel = {View.x, BudgetTop, 110.0f, qm_demo_ui::POSE_MAP_ROW_HEIGHT};
		char aBudgetLabel[96];
		if(g_Config.m_QmPoseCaptureMaxMegapixels > 0)
			str_format(aBudgetLabel, sizeof(aBudgetLabel), "%s: %d MP", Localize("Pixel budget"), g_Config.m_QmPoseCaptureMaxMegapixels);
		else
			str_format(aBudgetLabel, sizeof(aBudgetLabel), "%s: %s", Localize("Pixel budget"), Localize("Unlimited"));
		Ui()->DoLabel(&BudgetLabel, aBudgetLabel, 12.0f, TEXTALIGN_ML);
		CUIRect BudgetRow = {View.x + 110.0f, BudgetTop, View.w - 110.0f, qm_demo_ui::POSE_MAP_ROW_HEIGHT};
		BudgetRow.HMargin(4.0f, &BudgetRow);
		static ui_widget::SDiscreteSliderState s_PoseBudgetSliderState;
		static const int s_PoseBudgetSliderId = 0;
		const IUiContext BudgetCtx = ui_widget::ControlContext(Ui());
		ui_widget::DiscreteSlider(BudgetCtx, &s_PoseBudgetSliderId, s_PoseBudgetSliderState, &g_Config.m_QmPoseCaptureMaxMegapixels, 0, 300, BudgetRow);
	}

	const std::vector<QmMapUpload::SMapFile> &vRows = Searching ? State.m_vMatches : State.m_vEntries;
	// 翻目录会重建列表，遍历结束后 vRows 可能失效：先把「有没有内容」记下来。
	const bool NoRows = vRows.empty();
	int SelectedIndex = -1;
	for(size_t Index = 0; Index < vRows.size(); ++Index)
	{
		if(State.m_aSelectedPath[0] != '\0' && str_comp(vRows[Index].m_aPath, State.m_aSelectedPath) == 0)
			SelectedIndex = (int)Index;
	}

	State.m_ListBox.SetActive(true);
	State.m_ListBox.SetWheelOwnerPriority(EUiWheelOwnerPriority::POPUP);
	State.m_ListBox.SetScrollProfile(EQmScrollProfile::POPUP_LIST);
	const int VisibleRows = std::max((int)(ListHeight / qm_demo_ui::POSE_MAP_ROW_HEIGHT), 1);
	State.m_ListBox.DoStart(qm_demo_ui::POSE_MAP_ROW_HEIGHT, (int)vRows.size(), 1, VisibleRows, SelectedIndex, &ListArea, true);
	for(size_t Index = 0; Index < vRows.size(); ++Index)
	{
		const QmMapUpload::SMapFile &File = vRows[Index];
		const CListboxItem Item = State.m_ListBox.DoNextItem(&File, (int)Index == SelectedIndex);
		if(!Item.m_Visible)
			continue;
		CUIRect Row = Item.m_Rect;
		Row.VMargin(6.0f, &Row);
		// 图标列：文件夹与地图分开，.. 用树形图标，和回放列表的语言一致。
		CUIRect IconRect;
		Row.VSplitLeft(16.0f, &IconRect, &Row);
		Row.VSplitLeft(4.0f, nullptr, &Row);
		if(str_comp(File.m_aFilename, "..") == 0)
			Ui()->DoLabel_QmIcon(&IconRect, EQmIcon::FOLDER_TREE, FONT_ICON_FOLDER_TREE, 12.0f, TEXTALIGN_ML);
		else if(File.m_IsDirectory)
			Ui()->DoLabel_QmIcon(&IconRect, EQmIcon::FOLDER, FONT_ICON_FOLDER, 12.0f, TEXTALIGN_ML);
		else
			Ui()->DoLabel_QmIcon(&IconRect, EQmIcon::MAP, FONT_ICON_MAP, 12.0f, TEXTALIGN_ML);
		SLabelProperties RowProps;
		RowProps.m_MaxWidth = (int)Row.w;
		RowProps.m_DisallowNewline = true;
		RowProps.m_EllipsisAtEnd = true;
		RowProps.m_EnableWidthCheck = false;
		// 只显示人能认出来的名字：downloadedmaps 的「名字_指纹.map」在这里退化成名字。
		const std::string DisplayName = File.m_IsDirectory ? std::string(File.m_aFilename) : qm_pose_map::DisplayName(File.m_aFilename);
		Ui()->DoLabel(&Row, DisplayName.c_str(), 12.0f, TEXTALIGN_ML, RowProps);
	}
	// 必须收尾：DoStart 打开了列表的裁剪区，不 End 的话后面画的东西（错误行、按钮、
	// 甚至 OnRender 里的软件光标）都会被裁在列表矩形里——这正是「光标只在文件夹区域出现」的原因。
	// DoEnd 的返回值才是本帧点中的行；DoNextItem 的 m_Selected 只表示调用方把这一行
	// 标记为选中（它在本帧点击处理之前就算好了），拿它当点击判定会让整个列表都点不动。
	const int ClickedRow = (int)State.m_ListBox.DoEnd();
	if(ClickedRow >= 0 && ClickedRow < (int)vRows.size() && ClickedRow != SelectedIndex)
	{
		// 翻目录会重建列表，先按值拷一份，之后不能再碰 vRows。
		const QmMapUpload::SMapFile Entry = vRows[ClickedRow];
		if(Entry.m_IsDirectory)
		{
			if(str_comp(Entry.m_aFilename, "..") == 0)
				str_copy(State.m_aFolder, qm_pose_map::BrowseParent(State.m_aFolder).c_str());
			else
			{
				str_copy(State.m_aFolder, qm_pose_map::BrowseChild(State.m_aFolder, Entry.m_aFilename).c_str());
				State.m_StorageType = Entry.m_StorageType;
			}
			State.m_SearchMode = false;
			State.m_aSelectedPath[0] = '\0';
			State.m_Attempted = false;
			State.m_Input.Clear();
			State.m_aProgrammaticInput[0] = '\0';
			State.m_FocusInput = false;
			PopulateQmPoseMapBrowser();
		}
		else
		{
			// 点选地图：记下完整相对路径（同名地图可能有两份），输入框回填人能认出的名字。
			str_copy(State.m_aSelectedPath, Entry.m_aPath);
			State.m_Input.Set(qm_pose_map::DisplayName(Entry.m_aFilename).c_str());
			str_copy(State.m_aProgrammaticInput, State.m_Input.GetString());
			State.m_Attempted = false;
			State.m_FocusInput = false;
		}
	}

	if(NoRows)
	{
		CUIRect Empty = ListArea;
		Ui()->DoLabel(&Empty, Searching ? Localize("No map matches the typed name") : (State.m_Index.Busy() ? Localize("Scanning the map folders...") : Localize("No .map files in this folder")), 12.0f, TEXTALIGN_MC);
	}

	char aError[256] = "";
	if(State.m_Attempted)
	{
		switch(State.m_Selection.Status())
		{
		case qm_pose_map::EStatus::EMPTY:
			str_copy(aError, Localize("Type a map name or choose one from the list."));
			break;
		case qm_pose_map::EStatus::NOT_FOUND:
			str_format(aError, sizeof(aError), Localize("No map named '%s' was found in maps/ or downloadedmaps/"), State.m_Input.GetString());
			break;
		case qm_pose_map::EStatus::INVALID:
			str_copy(aError, Localize("This map path cannot be used."));
			break;
		case qm_pose_map::EStatus::OK:
			break;
		}
	}
	if(aError[0] != '\0')
	{
		SLabelProperties ErrorProps;
		ErrorProps.SetColor(ui_token::color::DANGER);
		ErrorProps.m_MaxWidth = (int)ErrorRow.w;
		ErrorProps.m_DisallowNewline = true;
		ErrorProps.m_EllipsisAtEnd = true;
		ErrorProps.m_EnableWidthCheck = false;
		Ui()->DoLabel(&ErrorRow, aError, 12.0f, TEXTALIGN_ML, ErrorProps);
	}
}

void CMenus::PopupConfirmDeleteSelectedDemos()
{
	if(m_vDemoDeleteTargets.empty())
		return;
	const bool SelectNeighbor = m_vDemoDeleteTargets.size() == 1 && m_DemolistSelectedIndex >= 0 && m_DemolistSelectedIndex < (int)m_vpFilteredDemos.size();

	int NumDeleted = 0;
	int NumFailed = 0;
	bool FirstFailedWasDir = false;
	char aFirstFailedName[IO_MAX_PATH_LENGTH] = "";
	for(const auto &DeleteTarget : m_vDemoDeleteTargets)
	{
		char aPath[IO_MAX_PATH_LENGTH];
		str_format(aPath, sizeof(aPath), "%s/%s", m_aCurrentDemoFolder, DeleteTarget.m_Selection.m_aFilename);

		const bool Deleted = DeleteTarget.m_IsDir ? Storage()->RemoveFolder(aPath, DeleteTarget.m_Selection.m_StorageType) : Storage()->RemoveFile(aPath, DeleteTarget.m_Selection.m_StorageType);
		if(Deleted)
		{
			++NumDeleted;
		}
		else
		{
			if(NumFailed == 0)
			{
				FirstFailedWasDir = DeleteTarget.m_IsDir;
				str_copy(aFirstFailedName, DeleteTarget.m_Selection.m_aFilename);
			}
			++NumFailed;
		}
	}

	m_vDemoDeleteTargets.clear();

	if(NumDeleted > 0)
	{
		if(SelectNeighbor)
			DemolistSelectNeighbor();
		DemolistPopulate(false);
	}

	if(NumFailed == 0)
		return;

	char aError[256 + IO_MAX_PATH_LENGTH];
	if(NumFailed == 1)
	{
		str_format(aError, sizeof(aError), FirstFailedWasDir ? Localize("Unable to delete the folder '%s'. Make sure it's empty first.") : (DemoBrowserBrowsingScreenshots() ? Localize("Unable to delete the screenshot '%s'") : Localize("Unable to delete the demo '%s'")), aFirstFailedName);
	}
	else if(NumDeleted == 0)
	{
		str_format(aError, sizeof(aError), Localize("Unable to delete %d selected items. The first failing item was '%s'."), NumFailed, aFirstFailedName);
	}
	else
	{
		str_format(aError, sizeof(aError), Localize("%d selected items were deleted, but %d items could not be deleted. The first failing item was '%s'."), NumDeleted, NumFailed, aFirstFailedName);
	}
	ShowDemoError(Ui(), aError);
}

void CMenus::DemolistSelectNeighbor()
{
	const int NeighborIndex = m_DemolistSelectedIndex + 1 < (int)m_vpFilteredDemos.size() ? m_DemolistSelectedIndex + 1 : m_DemolistSelectedIndex - 1;
	str_copy(m_aCurrentDemoSelectionName, NeighborIndex >= 0 ? m_vpFilteredDemos[NeighborIndex]->m_aName : "");
}

void CMenus::PopupConfirmDeleteDemo()
{
	m_vDemoDeleteTargets.clear();
	if(m_DemolistSelectedIndex >= 0 && m_DemolistSelectedIndex < (int)m_vpFilteredDemos.size())
	{
		SDemoDeleteTarget Target{};
		Target.m_Selection = DemoSelectionEntryFromItem(*m_vpFilteredDemos[m_DemolistSelectedIndex]);
		Target.m_IsDir = false;
		m_vDemoDeleteTargets.push_back(Target);
	}
	PopupConfirmDeleteSelectedDemos();
}

void CMenus::PopupConfirmDeleteFolder()
{
	m_vDemoDeleteTargets.clear();
	if(m_DemolistSelectedIndex >= 0 && m_DemolistSelectedIndex < (int)m_vpFilteredDemos.size())
	{
		SDemoDeleteTarget Target{};
		Target.m_Selection = DemoSelectionEntryFromItem(*m_vpFilteredDemos[m_DemolistSelectedIndex]);
		Target.m_IsDir = true;
		m_vDemoDeleteTargets.push_back(Target);
	}
	PopupConfirmDeleteSelectedDemos();
}

void CMenus::ConchainDemoPlay(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CMenus *pThis = static_cast<CMenus *>(pUserData);
	pThis->m_LastPauseChange = pThis->Client()->GlobalTime();
	pfnCallback(pResult, pCallbackUserData);
}

void CMenus::ConchainDemoSpeed(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CMenus *pThis = static_cast<CMenus *>(pUserData);
	if(pResult->NumArguments() == 1)
	{
		pThis->m_LastSpeedChange = pThis->Client()->GlobalTime();
	}
	pfnCallback(pResult, pCallbackUserData);
}
