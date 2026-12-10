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
#include "qmclient/video_preset_labels.h"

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
#if defined(CONF_VIDEORECORDER)
#include <engine/client/video_encoder.h>

#include <game/client/QmUi/QmDemoEncoderChoices.h>
#endif

#include <generated/client_data.h>

#include <game/client/QmUi/QmCardWikiPanel.h>
#include <game/client/QmUi/QmAnimResolve.h>
#include <game/client/QmUi/QmIconSwap.h>
#include <game/client/QmUi/QmToast.h>
#include <game/client/QmUi/QmWikiDocs.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiDiscreteSlider.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiNavigation.h>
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

void CMenus::RenderDemoCard(const CUIRect &Rect)
{
	// 只模糊回放背景，控件与文字保持清晰。
	Ui()->RenderGaussianBlur(Rect, 1.0f, IGraphics::CORNER_ALL, qm_demo_ui::CARD_RADIUS);
	CUiScopedGaussianBlurSuppression BlurSuppression(Ui());
	CUIRect Shadow = Rect;
	Shadow.y += qm_demo_ui::CARD_SHADOW_OFFSET_Y;
	Shadow.Draw(ui_token::replay::CARD_SHADOW, IGraphics::CORNER_ALL, qm_demo_ui::CARD_RADIUS);
	Rect.Draw(ui_token::replay::CARD_BORDER, IGraphics::CORNER_ALL, qm_demo_ui::CARD_RADIUS);
	CUIRect Inner;
	Rect.Margin(qm_demo_ui::CARD_BORDER_WIDTH, &Inner);
	const bool BlurSupported = g_Config.m_QmGaussianBlur && Graphics()->IsBackbufferCaptureSupported() && Graphics()->IsRenderTargetGaussianBlurSupported();
	Inner.Draw(BlurSupported ? ui_token::replay::CARD_FILL_BLURRED : ui_token::replay::CARD_FILL_OPAQUE, IGraphics::CORNER_ALL, qm_demo_ui::CARD_INNER_RADIUS);
}

void CMenus::RenderDemoDisplayToggle(const CUIRect &Rect, bool &Expanded, CButtonContainer &Button, bool Enabled)
{
	Enabled = Enabled && !Ui()->IsPopupOpen();
	// 箭头内嵌在同一枚胶囊里：整条胶囊既是标签也是展开/折叠开关，
	// 不再拆成「文字按钮 + 右侧独立圆钮」两组命中区与两种底色。
	const float ChevronBox = std::min(Rect.h - 4.0f, ui_token::control::IconBox(ui_token::font::BODY));
	// 胶囊右端是半径 = 半高的圆头：箭头盒中心必须落在圆心，
	// 即距右边 h/2；此前把盒子贴在最右边，实际中心只距右边 box/2，才会偏右。
	const float ChevronRightInset = std::max(0.0f, Rect.h * 0.5f - ChevronBox * 0.5f);
	const CUIRect ChevronRect{
		Rect.x + Rect.w - ChevronRightInset - ChevronBox,
		Rect.y + (Rect.h - ChevronBox) * 0.5f,
		ChevronBox,
		ChevronBox};
	if(DoButton_Menu(&Button, Localize("Demo display"), Enabled ? (Expanded ? 1 : 0) : -1, &Rect, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, qm_demo_ui::CONTROL_RADIUS, 0.0f, Expanded ? ui_token::color::ACCENT_PRIMARY_DIM.WithAlpha(0.18f) : ui_token::replay::CONTROL_FILL, nullptr, ui_token::font::BODY) && Enabled)
		Expanded = !Expanded;

	if(!Ui()->DrawingSuppressed())
	{
		IUiContext ChevronCtx = ui_widget::ControlContext(Ui());
		const ui_widget::SIconSwapBinding ChevronIcon = ui_widget::ResolveIconSwapBinding(
			ChevronCtx, EQmIconSwapPair::CHEVRON,
			EQmIcon::CHEVRON_DOWN, FONT_ICON_CHEVRON_DOWN,
			EQmIcon::CHEVRON_UP, FONT_ICON_CHEVRON_UP,
			Expanded ? 1.0f : 0.0f, str_quickhash("demo-export-display-chevron"), &Button);
		const ColorRGBA ChevronColor = Enabled ? ui_token::color::TEXT_PRIMARY : ui_token::color::TEXT_DISABLED;
		ui_widget::DrawIconSwapBinding(ChevronCtx, ChevronRect, ChevronColor, &ChevronIcon);
	}
	GameClient()->m_Tooltips.DoToolTip(&Button, &Rect, Expanded ? Localize("Collapse") : Localize("Expand"));
}

void CMenus::RenderDemoDisplaySettings(CUIRect View, bool Enabled, bool WithToggles)
{
	CUiScopedGaussianBlurSuppression BlurSuppression(Ui());
	View.Draw(ui_token::color::SURFACE_HIGHLIGHT, IGraphics::CORNER_ALL, ui_token::radius::BASE);
	View.Margin(qm_demo_ui::RENDER_SECTION_PADDING, &View);
	constexpr float LabelFontSize = ui_token::font::BODY;
	constexpr float SegmentFontSize = ui_token::font::SMALL;
	CUIRect Row;
	View.HSplitTop(qm_demo_ui::RENDER_SECTION_TITLE_HEIGHT, &Row, &View);
	Ui()->DoLabel(&Row, Localize("Demo display"), ui_token::font::HEADLINE, TEXTALIGN_ML);
	View.HSplitTop(qm_demo_ui::RENDER_SECTION_TITLE_GAP, nullptr, &View);

	// 三组段选使用胶囊滑块：整排是一条深色轨道，选中项由滑动胶囊指示。
	// 槽位仍按等宽均分，长标签由绘制层裁切，不在窄视口退化成下拉框。
	const auto Segments = [&](const char *pLabel, int *pValue, const char *const *ppLabels, int Count, CButtonContainer *pButtons, bool Available = true) {
		CUIRect Label, Options;
		View.HSplitTop(qm_demo_ui::RENDER_ROW_HEIGHT, &Row, &View);
		View.HSplitTop(qm_demo_ui::RENDER_ROW_GAP, nullptr, &View);
		Row.VSplitLeft(std::min(116.0f, Row.w * 0.27f), &Label, &Options);
		Ui()->DoLabel(&Label, pLabel, LabelFontSize, TEXTALIGN_ML, {.m_MaxWidth = Label.w - 4.0f});

		CUIRect Slots[8];
		const float Gap = 4.0f;
		const float SlotWidth = (Options.w - Gap * (Count - 1)) / Count;
		for(int i = 0; i < Count; ++i)
			Slots[i] = {Options.x + (SlotWidth + Gap) * i, Options.y, SlotWidth, Options.h};

		const auto Style = CapsuleTabBarStyleFor(ui_token::replay::DISPLAY_BASE);
		const uint64_t Group = MakeUiScopeHash("demo_display_segments") ^ reinterpret_cast<uint64_t>(pButtons);
		ui_widget::CapsuleTabBarChrome(TabBarUiContext(), Group, Slots, Count, Available ? *pValue : -1, Style);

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
				TextRender()->TextColor(!Available ? ui_token::color::TEXT_DISABLED : (*pValue == i ? Style.m_ActiveLabelColor : Style.m_InactiveLabelColor));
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
	Segments(Localize("Show key presses"), &g_Config.m_QmDemoShowDirection, apDirection, std::size(apDirection), s_aDirectionButtons);
	const char *apStrength[] = {Localize("Off"), Localize("Icons"), Localize("Icon and number")};
	Segments(Localize("Strong Weak Hook"), &g_Config.m_QmDemoShowStrongWeak, apStrength, std::size(apStrength), s_aStrongWeakButtons);
	const char *apScope[] = {Localize("Self"), Localize("Others"), Localize("Strong hook"), Localize("Weak hook"), Localize("All")};
	Segments(Localize("Hook strength scope"), &g_Config.m_QmDemoStrongWeakScope, apScope, std::size(apScope), s_aScopeButtons);

	// 渲染回放弹窗的 HUD 与聊天开关由主区提供，显示分组内不重复绘制。
	if(!WithToggles)
		return;

	// 两个开关并排：回放里是否画主 HUD 与聊天。
	IUiContext Context;
	Context.m_pUi = Ui();
	Context.m_pAnim = &GameClient()->UiRuntimeV2()->AnimRuntime();
	Context.m_ScopeHash = MakeUiScopeHash("demo_display");
	Context.m_FrameDt = GameClient()->UiRuntimeV2()->FrameDt();
	View.HSplitTop(qm_demo_ui::RENDER_ROW_HEIGHT, &Row, &View);
	CUIRect Hud, Chat;
	Row.VSplitMid(&Hud, &Chat, 16.0f);
	const auto Toggle = [&](CUIRect Rect, const char *pLabel, int *pValue) {
		const auto Layout = ui_widget::ResolveBooleanControlLayout(Rect, true, LabelFontSize);
		Ui()->DoLabel(&Layout.m_LabelRect, pLabel, LabelFontSize, TEXTALIGN_ML, {.m_MaxWidth = Layout.m_LabelRect.w - 4.0f});
		bool Value = *pValue != 0;
		if(ui_widget::Toggle(Context, pValue, &Value, Layout.m_ControlRect, Enabled))
			*pValue = Value;
	};
	const auto Bindings = qm_demo_display::ConfigBindings(g_Config, GameClient()->ReplaySessionStatus().ViewMode());
	Toggle(Hud, Localize("Show ingame HUD"), Bindings.m_pHud);
	Toggle(Chat, Localize("Show chat"), Bindings.m_pChat);
}

#if defined(CONF_VIDEORECORDER)
// 渲染回放弹窗中的视频导出分组：分辨率/编码器/容器/画质/导出预设/GOP/名称/范围。
// 所有行共用 20 高控件与 4 间距；分辨率在普通状态只显示下拉框，选“自定义”后
// 左侧展开两个等宽输入框，下拉框移到右侧。
void CMenus::RenderDemoExportSettings(CUIRect View)
{
	CUiScopedGaussianBlurSuppression BlurSuppression(Ui());
	View.Draw(ui_token::color::SURFACE_HIGHLIGHT, IGraphics::CORNER_ALL, ui_token::radius::BASE);
	View.Margin(qm_demo_ui::RENDER_SECTION_PADDING, &View);

	constexpr float FontSize = ui_token::font::BODY;
	constexpr float LabelWidth = 140.0f;
	constexpr float TipWidth = 360.0f;

	IUiContext InputCtx;
	InputCtx.m_pUi = Ui();
	InputCtx.m_pAnim = &GameClient()->UiRuntimeV2()->AnimRuntime();
	InputCtx.m_pTree = &GameClient()->UiRuntimeV2()->Tree();
	InputCtx.m_ScopeHash = MakeUiScopeHash("demo_export_input");
	InputCtx.m_FrameDt = GameClient()->UiRuntimeV2()->FrameDt();

	static char s_aRowTipIds[10];
	CUIRect Row, Label, Control;

	View.HSplitTop(qm_demo_ui::RENDER_SECTION_TITLE_HEIGHT, &Row, &View);
	// 标题右侧的 ⓘ 打开完整导出说明；和设置卡一致，面板只是解释，不承载操作。
	CUIRect TitleRow = Row, InfoButton;
	Row.VSplitRight(qm_demo_ui::RENDER_SECTION_TITLE_HEIGHT, &TitleRow, &InfoButton);
	const float InfoSize = std::min(InfoButton.w, InfoButton.h);
	InfoButton = {InfoButton.x + (InfoButton.w - InfoSize) * 0.5f, InfoButton.y + (InfoButton.h - InfoSize) * 0.5f, InfoSize, InfoSize};
	Ui()->DoLabel(&TitleRow, Localize("Video export"), ui_token::font::HEADLINE, TEXTALIGN_ML);
	static CButtonContainer s_VideoExportGuideButton;
	if(Ui()->DoButton_QmIcon(&s_VideoExportGuideButton, EQmIcon::INFO, FontIcons::FONT_ICON_INFO, 0, &InfoButton, BUTTONFLAG_LEFT))
		OpenWikiDocumentPopup(SettingsUiContext("qm_demo_export_wiki"), qm_wiki_docs::VideoExport());
	GameClient()->m_Tooltips.DoToolTip(&s_VideoExportGuideButton, &InfoButton, Localize("Open the guide"));
	View.HSplitTop(qm_demo_ui::RENDER_SECTION_TITLE_GAP, nullptr, &View);

	// 分辨率：固定档位下拉；自定义时左侧两个等宽输入框，中间乘号，右侧下拉框。
	View.HSplitTop(qm_demo_ui::RENDER_ROW_HEIGHT, &Row, &View);
	const CUIRect ResolutionRow = Row;
	Row.VSplitLeft(std::min(LabelWidth, Row.w * 0.3f), &Label, &Control);
	Ui()->DoLabel(&Label, Localize("Output resolution"), FontSize, TEXTALIGN_ML, {.m_MaxWidth = Label.w - 4.0f});
	if(m_DemoRenderResolutionPreset < 0 || m_DemoRenderResolutionPreset >= qm_demo_ui::RESOLUTION_PRESET_COUNT)
		m_DemoRenderResolutionPreset = qm_demo_ui::MatchResolutionPreset(str_toint(m_DemoRenderOutputWidth.GetString()), str_toint(m_DemoRenderOutputHeight.GetString()));
	const int CurrentResolution = std::clamp(m_DemoRenderResolutionPreset, 0, qm_demo_ui::RESOLUTION_PRESET_COUNT - 1);
	const bool CustomResolution = CurrentResolution == qm_demo_ui::RESOLUTION_PRESET_CUSTOM;
	qm_demo_ui::SResolutionControlLayout ResolutionLayout = qm_demo_ui::ResolutionControlLayout(Control, CustomResolution);

	static CUi::SDropDownState s_ResolutionDropDownState;
	char aaResolutionLabels[qm_demo_ui::RESOLUTION_PRESET_COUNT][64];
	const char *apResolutionLabels[qm_demo_ui::RESOLUTION_PRESET_COUNT];
	str_format(aaResolutionLabels[0], sizeof(aaResolutionLabels[0]), "%s (%d × %d)", Localize("Follow window"), Graphics()->ScreenWidth(), Graphics()->ScreenHeight());
	apResolutionLabels[0] = aaResolutionLabels[0];
	for(int i = 1; i < qm_demo_ui::RESOLUTION_PRESET_CUSTOM; ++i)
	{
		str_format(aaResolutionLabels[i], sizeof(aaResolutionLabels[i]), "%d × %d", qm_demo_ui::RESOLUTION_PRESETS[i].m_Width, qm_demo_ui::RESOLUTION_PRESETS[i].m_Height);
		apResolutionLabels[i] = aaResolutionLabels[i];
	}
	str_format(aaResolutionLabels[qm_demo_ui::RESOLUTION_PRESET_CUSTOM], sizeof(aaResolutionLabels[0]), "%s", Localize("Custom"));
	apResolutionLabels[qm_demo_ui::RESOLUTION_PRESET_CUSTOM] = aaResolutionLabels[qm_demo_ui::RESOLUTION_PRESET_CUSTOM];

	CUi::SDropDownProperties ResolutionDropDownProps;
	ResolutionDropDownProps.m_FontSize = FontSize;
	const int NewResolution = Ui()->DoDropDown(&ResolutionLayout.m_DropDown, CurrentResolution, apResolutionLabels, qm_demo_ui::RESOLUTION_PRESET_COUNT, s_ResolutionDropDownState, ResolutionDropDownProps);
	if(NewResolution != CurrentResolution)
	{
		m_DemoRenderResolutionPreset = NewResolution;
		if(NewResolution == 0)
		{
			m_DemoRenderOutputWidth.Clear();
			m_DemoRenderOutputHeight.Clear();
		}
		else if(NewResolution == qm_demo_ui::RESOLUTION_PRESET_CUSTOM)
		{
			char aValue[8];
			if(m_DemoRenderOutputWidth.IsEmpty())
			{
				str_format(aValue, sizeof(aValue), "%d", Graphics()->ScreenWidth());
				m_DemoRenderOutputWidth.Set(aValue);
			}
			if(m_DemoRenderOutputHeight.IsEmpty())
			{
				str_format(aValue, sizeof(aValue), "%d", Graphics()->ScreenHeight());
				m_DemoRenderOutputHeight.Set(aValue);
			}
		}
		else
		{
			char aValue[8];
			str_format(aValue, sizeof(aValue), "%d", qm_demo_ui::RESOLUTION_PRESETS[NewResolution].m_Width);
			m_DemoRenderOutputWidth.Set(aValue);
			str_format(aValue, sizeof(aValue), "%d", qm_demo_ui::RESOLUTION_PRESETS[NewResolution].m_Height);
			m_DemoRenderOutputHeight.Set(aValue);
		}
	}

	if(CustomResolution)
	{
		ui_widget::SInputFieldOptions WidthOptions;
		WidthOptions.m_pPlaceholder = Localize("Width");
		WidthOptions.m_FontSize = FontSize;
		WidthOptions.m_TextAlign = TEXTALIGN_MC;
		ui_widget::InputField(InputCtx, &m_DemoRenderOutputWidth, ResolutionLayout.m_WidthInput, WidthOptions);
		Ui()->DoLabel(&ResolutionLayout.m_Separator, "×", FontSize, TEXTALIGN_MC);
		ui_widget::SInputFieldOptions HeightOptions;
		HeightOptions.m_pPlaceholder = Localize("Height");
		HeightOptions.m_FontSize = FontSize;
		HeightOptions.m_TextAlign = TEXTALIGN_MC;
		ui_widget::InputField(InputCtx, &m_DemoRenderOutputHeight, ResolutionLayout.m_HeightInput, HeightOptions);
	}
	GameClient()->m_Tooltips.DoToolTipForRect(&s_aRowTipIds[0], &ResolutionRow, Localize("Choose a preset, or Custom to enter width and height. Follow window uses the current render size."), TipWidth);
	View.HSplitTop(qm_demo_ui::RENDER_ROW_GAP, nullptr, &View);

	// 编码器探测和选项准备失败不发布半列表，后续帧沿原入口重试。
	const std::vector<video_encoder::SProbeResult> &vProbed = video_encoder::ProbeEncoders();
	static CUi::SDropDownState s_EncoderDropDownState;
	static CQmDemoEncoderChoices s_EncoderChoices;
	const char *pDefaultEncoderLabel = Localize("Default (software)");
	const bool EncoderChoicesReady = s_EncoderChoices.TryBuild(vProbed, pDefaultEncoderLabel);
	// 下拉显示的是具体编码器；配置里可能是家族别名（h264/hevc/av1），先解析再匹配，
	// 否则选了「高效高画质」预设后下拉会错误地停在「Default (software)」上。
	char aResolvedEncoder[48];
	const char *pEncoderForMatch = m_DemoRenderEncoder.GetString();
	if(!vProbed.empty() && video_encoder::ResolveEncoderAlias(pEncoderForMatch, aResolvedEncoder, sizeof(aResolvedEncoder)))
		pEncoderForMatch = aResolvedEncoder;
	const int CurrentEncoder = s_EncoderChoices.FindSelection(pEncoderForMatch);

	View.HSplitTop(qm_demo_ui::RENDER_ROW_HEIGHT, &Row, &View);
	const CUIRect EncoderRow = Row;
	Row.VSplitLeft(std::min(LabelWidth, Row.w * 0.3f), &Label, &Control);
	Ui()->DoLabel(&Label, Localize("Encoder:"), FontSize, TEXTALIGN_ML, {.m_MaxWidth = Label.w - 4.0f});
	CUi::SDropDownProperties EncoderDropDownProps;
	EncoderDropDownProps.m_FontSize = FontSize;
	EncoderDropDownProps.m_Enabled = EncoderChoicesReady;
	const char *apEncoderFallback[] = {pEncoderForMatch[0] ? pEncoderForMatch : pDefaultEncoderLabel};
	const int NewEncoder = Ui()->DoDropDown(&Control, CurrentEncoder,
		EncoderChoicesReady ? s_EncoderChoices.Names() : apEncoderFallback,
		EncoderChoicesReady ? s_EncoderChoices.Num() : 1, s_EncoderDropDownState, EncoderDropDownProps);
	const char *pNewEncoder = s_EncoderChoices.Encoder(NewEncoder);
	if(EncoderChoicesReady && pNewEncoder && NewEncoder != CurrentEncoder)
	{
		m_DemoRenderEncoder.Set(pNewEncoder);
		// 手动改编码器 → 导出预设回到自定义，Ok 时兜底不再覆盖用户选择。
		m_DemoRenderPresetSel = 0;
	}
	GameClient()->m_Tooltips.DoToolTipForRect(&s_aRowTipIds[1], &EncoderRow, Localize("Encoder used for export. Hardware encoders appear only when available."), TipWidth);
	View.HSplitTop(qm_demo_ui::RENDER_ROW_GAP, nullptr, &View);

	// 画质：0-51，留空沿用下方视频编码 CRF；ProRes 的质量由 profile 固定。
	const video_encoder::SProbeResult *pSelected = vProbed.empty() ? nullptr : video_encoder::FindProbed(pEncoderForMatch);
	const bool FixedQuality = pSelected && pSelected->m_Available && pSelected->m_QualityKind == video_encoder::EQualityKind::NONE;
	const char *pQualityLabel = Localize("Quality (CRF):");
	if(pSelected && pSelected->m_Available)
	{
		switch(pSelected->m_QualityKind)
		{
		case video_encoder::EQualityKind::CQ_NVENC: pQualityLabel = Localize("Quality (CQ):"); break;
		case video_encoder::EQualityKind::CQP_AMF: pQualityLabel = Localize("Quality (QP):"); break;
		case video_encoder::EQualityKind::ICQ_QSV: pQualityLabel = Localize("Quality (ICQ):"); break;
		case video_encoder::EQualityKind::Q_VT: pQualityLabel = Localize("Quality:"); break;
		case video_encoder::EQualityKind::NONE: pQualityLabel = Localize("Quality (fixed):"); break;
		default: break;
		}
	}
	View.HSplitTop(qm_demo_ui::RENDER_ROW_HEIGHT, &Row, &View);
	const CUIRect QualityRow = Row;
	Row.VSplitLeft(std::min(LabelWidth, Row.w * 0.3f), &Label, &Control);
	Ui()->DoLabel(&Label, pQualityLabel, FontSize, TEXTALIGN_ML, {.m_MaxWidth = Label.w - 4.0f});
	if(FixedQuality)
	{
		CUIRect FixedControl = Control;
		FixedControl.Draw(ui_token::replay::CONTROL_FILL_SUBTLE, IGraphics::CORNER_ALL, qm_demo_ui::SEEK_ROUNDING);
		FixedControl.VMargin(8.0f, &FixedControl);
		Ui()->DoLabel(&FixedControl, "—", FontSize, TEXTALIGN_MC);
	}
	else
	{
		ui_widget::SInputFieldOptions QualityOptions;
		QualityOptions.m_pPlaceholder = Localize("0-51, empty = default");
		QualityOptions.m_FontSize = FontSize;
		ui_widget::InputField(InputCtx, &m_DemoRenderQuality, Control, QualityOptions);
	}
	GameClient()->m_Tooltips.DoToolTipForRect(&s_aRowTipIds[2], &QualityRow, FixedQuality ? Localize("Quality is fixed by the selected format.") : Localize("Quality from 0 to 51; lower is clearer and larger. Leave empty to use the video encoding CRF."), TipWidth);
	View.HSplitTop(qm_demo_ui::RENDER_ROW_GAP, nullptr, &View);

	// 色彩采样：4:2:0 最兼容；4:4:4 保留完整色度，细线、彩色小字与描边最清楚。
	static CUi::SDropDownState s_PixelFormatDropDownState;
	const char *const apPixelFormatLabels[] = {
		Localize("Auto"),
		Localize("4:2:0 (most compatible)"),
		Localize("4:2:2 (editing)"),
		Localize("4:4:4 (best details)"),
	};
	const int CurrentPixelFormat = std::clamp(m_DemoRenderPixelFormat >= 0 ? m_DemoRenderPixelFormat : g_Config.m_QmVideoPixelFormat, 0, 3);
	View.HSplitTop(qm_demo_ui::RENDER_ROW_HEIGHT, &Row, &View);
	const CUIRect PixelFormatRow = Row;
	Row.VSplitLeft(std::min(LabelWidth, Row.w * 0.3f), &Label, &Control);
	Ui()->DoLabel(&Label, Localize("Color sampling:"), FontSize, TEXTALIGN_ML, {.m_MaxWidth = Label.w - 4.0f});
	CUi::SDropDownProperties PixelFormatDropDownProps;
	PixelFormatDropDownProps.m_FontSize = FontSize;
	const int NewPixelFormat = Ui()->DoDropDown(&Control, CurrentPixelFormat, apPixelFormatLabels, (int)std::size(apPixelFormatLabels), s_PixelFormatDropDownState, PixelFormatDropDownProps);
	if(NewPixelFormat != CurrentPixelFormat)
	{
		m_DemoRenderPixelFormat = NewPixelFormat;
		// 手动改采样格式 → 导出预设回到自定义。
		m_DemoRenderPresetSel = 0;
	}
	GameClient()->m_Tooltips.DoToolTipForRect(&s_aRowTipIds[8], &PixelFormatRow, Localize("Chroma sampling. 4:2:0 is smallest and most compatible; 4:4:4 keeps full color detail for thin lines and small colored text. Rendering is 8-bit, so 10-bit formats do not add detail by themselves."), TipWidth);
	View.HSplitTop(qm_demo_ui::RENDER_ROW_GAP, nullptr, &View);

	// 导出抗锯齿：与全局 FSAA 分家的独立档位。跟随全局沿用窗口帧缓冲（窗口开 AA 导出就带）；
	// 显式档位（含「关」）整段录制画进离屏多采样目标，游玩可以关 AA 保帧率、导出单独开。
	static CUi::SDropDownState s_VideoFsaaDropDownState;
	const char *const apVideoFsaaLabels[] = {
		Localize("Follow graphics setting"),
		Localize("Off"),
		"2x",
		"4x",
		"8x",
	};
	int CurrentVideoFsaa = 0;
	const int EffectiveVideoFsaa = m_DemoRenderFsaa != -2 ? m_DemoRenderFsaa : g_Config.m_QmVideoFsaa;
	for(int i = 0; i < (int)std::size(qm_demo_ui::VIDEO_FSAA_CHOICES); ++i)
	{
		if(qm_demo_ui::VIDEO_FSAA_CHOICES[i] == EffectiveVideoFsaa)
			CurrentVideoFsaa = i;
	}
	View.HSplitTop(qm_demo_ui::RENDER_ROW_HEIGHT, &Row, &View);
	const CUIRect VideoFsaaRow = Row;
	Row.VSplitLeft(std::min(LabelWidth, Row.w * 0.3f), &Label, &Control);
	Ui()->DoLabel(&Label, Localize("Anti-aliasing:"), FontSize, TEXTALIGN_ML, {.m_MaxWidth = Label.w - 4.0f});
	CUi::SDropDownProperties VideoFsaaDropDownProps;
	VideoFsaaDropDownProps.m_FontSize = FontSize;
	const int NewVideoFsaa = Ui()->DoDropDown(&Control, CurrentVideoFsaa, apVideoFsaaLabels, (int)std::size(apVideoFsaaLabels), s_VideoFsaaDropDownState, VideoFsaaDropDownProps);
	if(NewVideoFsaa != CurrentVideoFsaa)
	{
		m_DemoRenderFsaa = qm_demo_ui::VIDEO_FSAA_CHOICES[NewVideoFsaa];
		// 抗锯齿只影响导出画面不影响编码参数，不把预设切回自定义（与分辨率行同策略）。
	}
	GameClient()->m_Tooltips.DoToolTipForRect(&s_aRowTipIds[9], &VideoFsaaRow, Localize("Anti-aliasing for the exported video only, independent of the graphics setting. Explicit levels render each frame into a multisampled offscreen target, so the game itself can stay at a lower setting for performance. Supersampling (output smaller than the window) already reduces jagged edges, so prefer one or the other."), TipWidth);
	View.HSplitTop(qm_demo_ui::RENDER_ROW_GAP, nullptr, &View);

	// 容器：自定义预设下可换 mp4/mov/mkv；导出文件后缀跟随此选择。
	static CUi::SDropDownState s_ContainerDropDownState;
	static const char *const s_apContainers[] = {"MP4", "MOV", "MKV"};
	static const char *const s_apContainerValues[] = {"mp4", "mov", "mkv"};
	int ContainerSelection = 0;
	for(int i = 0; i < (int)std::size(s_apContainerValues); ++i)
	{
		if(str_comp(s_apContainerValues[i], m_DemoRenderContainer.GetString()) == 0)
			ContainerSelection = i;
	}
	View.HSplitTop(qm_demo_ui::RENDER_ROW_HEIGHT, &Row, &View);
	const CUIRect ContainerRow = Row;
	Row.VSplitLeft(std::min(LabelWidth, Row.w * 0.3f), &Label, &Control);
	Ui()->DoLabel(&Label, Localize("Container:"), FontSize, TEXTALIGN_ML, {.m_MaxWidth = Label.w - 4.0f});
	CUi::SDropDownProperties ContainerDropDownProps;
	ContainerDropDownProps.m_FontSize = FontSize;
	const int NewContainer = Ui()->DoDropDown(&Control, ContainerSelection, s_apContainers, (int)std::size(s_apContainers), s_ContainerDropDownState, ContainerDropDownProps);
	if(NewContainer != ContainerSelection)
	{
		m_DemoRenderContainer.Set(s_apContainerValues[NewContainer]);
		// 手动改容器 → 导出预设回到自定义。
		m_DemoRenderPresetSel = 0;
	}
	GameClient()->m_Tooltips.DoToolTipForRect(&s_aRowTipIds[3], &ContainerRow, Localize("Container format: MP4 is the most compatible, MOV suits editing, MKV suits lossless archives."), TipWidth);
	View.HSplitTop(qm_demo_ui::RENDER_ROW_GAP, nullptr, &View);

	// 导出预设：选择即展开为编码器+容器组合；自定义时三项独立可选。
	static CUi::SDropDownState s_ExportPresetDropDownState;
	const char *const apExportPresets[] = {
		Localize("Custom"),
		Localize("Daily (H.264 / MP4)"),
		Localize("Efficient sharing (HEVC / MP4)"),
		Localize("Editing (all-intra H.264 / MP4)"),
		Localize("Exchange (ProRes 422 HQ / MOV)"),
		Localize("Best quality (all-intra 4:4:4 / MP4)"),
		Localize("Fastest (hardware H.264 / MP4)"),
	};
	if(m_DemoRenderContainer.IsEmpty())
		m_DemoRenderContainer.Set(g_Config.m_QmVideoContainer[0] != '\0' ? g_Config.m_QmVideoContainer : "mp4");
	const int CurrentExportPreset = m_DemoRenderPresetSel >= 0 ? m_DemoRenderPresetSel : g_Config.m_QmVideoPreset;
	View.HSplitTop(qm_demo_ui::RENDER_ROW_HEIGHT, &Row, &View);
	const CUIRect ExportPresetRow = Row;
	Row.VSplitLeft(std::min(LabelWidth, Row.w * 0.3f), &Label, &Control);
	Ui()->DoLabel(&Label, Localize("Export preset:"), FontSize, TEXTALIGN_ML, {.m_MaxWidth = Label.w - 4.0f});
	CUi::SDropDownProperties ExportPresetDropDownProps;
	ExportPresetDropDownProps.m_FontSize = FontSize;
	const int NewExportPreset = Ui()->DoDropDown(&Control, CurrentExportPreset, apExportPresets, (int)std::size(apExportPresets), s_ExportPresetDropDownState, ExportPresetDropDownProps);
	if(NewExportPreset != CurrentExportPreset)
	{
		m_DemoRenderPresetSel = NewExportPreset;
		// 展开预设：把组合写入弹窗输入，用户可看到并可切回自定义微调。
		switch(NewExportPreset)
		{
		case 1:
			m_DemoRenderEncoder.Set("");
			m_DemoRenderContainer.Set("mp4");
			break;
		case 2:
			// 家族别名：运行时按 NVENC → QSV → AMF → VideoToolbox 取第一个可用的，
			// 没有硬件的机器也不会因为预设写死 nvenc 而导出失败。
			// 文案是「高效分享」而非「高画质」：HEVC 的优势是同画质体积更小，
			// 保真上限在剪辑/最高画质预设（全帧内 4:4:4）那里。
			m_DemoRenderEncoder.Set("hevc");
			m_DemoRenderContainer.Set("mp4");
			break;
		case qm_demo_ui::EXPORT_PRESET_EDITING:
			m_DemoRenderEncoder.Set("");
			m_DemoRenderContainer.Set("mp4");
			break;
		case 4:
			m_DemoRenderEncoder.Set("prores_ks");
			m_DemoRenderContainer.Set("mov");
			break;
		case qm_demo_ui::EXPORT_PRESET_BEST_QUALITY:
			// 最高画质：剪辑组合之上把质量压到 14（肉眼无损档），体积比 18 再大一截。
			m_DemoRenderEncoder.Set("");
			m_DemoRenderContainer.Set("mp4");
			break;
		case qm_demo_ui::EXPORT_PRESET_FASTEST:
			// 最快速度：h264 家族别名（硬件优先，无硬件回落软件），质量 23 换编码速度。
			m_DemoRenderEncoder.Set("h264");
			m_DemoRenderContainer.Set("mp4");
			break;
		default: break;
		}
		// 每个预设都显式写回 GOP、采样格式与质量：剪辑/最高画质要全帧内 + 4:4:4，
		// 其余预设必须清回默认，否则从「剪辑」切到「日常分享」会残留 GOP=1 与 4:4:4，
		// 得到一份体积暴涨、部分播放器打不开的分享片。质量同理（最快速度的 23 不能
		// 残留到别的预设）。自定义（0）保留用户当前值。
		if(NewExportPreset != 0)
		{
			char aPresetGop[8];
			str_format(aPresetGop, sizeof(aPresetGop), "%d", qm_demo_ui::PresetGop(NewExportPreset));
			m_DemoRenderGop.Set(aPresetGop);
			m_DemoRenderPixelFormat = qm_demo_ui::PresetPixelFormat(NewExportPreset);
			const int PresetQualityValue = qm_demo_ui::PresetQuality(NewExportPreset);
			if(PresetQualityValue >= 0)
			{
				char aPresetQuality[8];
				str_format(aPresetQuality, sizeof(aPresetQuality), "%d", PresetQualityValue);
				m_DemoRenderQuality.Set(aPresetQuality);
			}
			else
				m_DemoRenderQuality.Clear();
		}
	}
	GameClient()->m_Tooltips.DoToolTipForRect(&s_aRowTipIds[4], &ExportPresetRow, Localize("An export preset applies an encoder, container and quality combination. Choose Custom to edit each setting."), TipWidth);
	View.HSplitTop(qm_demo_ui::RENDER_ROW_GAP, nullptr, &View);

	// 关键帧间隔：剪辑切点只能落在关键帧上；0 = 编码器默认。
	View.HSplitTop(qm_demo_ui::RENDER_ROW_HEIGHT, &Row, &View);
	const CUIRect GopRow = Row;
	Row.VSplitLeft(std::min(LabelWidth, Row.w * 0.3f), &Label, &Control);
	Ui()->DoLabel(&Label, Localize("Keyframe interval (GOP):"), FontSize, TEXTALIGN_ML, {.m_MaxWidth = Label.w - 4.0f});
	ui_widget::SInputFieldOptions GopOptions;
	GopOptions.m_pPlaceholder = Localize("0 = auto");
	GopOptions.m_FontSize = FontSize;
	ui_widget::InputField(InputCtx, &m_DemoRenderGop, Control, GopOptions);
	GameClient()->m_Tooltips.DoToolTipForRect(&s_aRowTipIds[5], &GopRow, Localize("Cut points can only land on keyframes. Smaller values add more cut points and larger files; 0 uses the encoder default."), TipWidth);
	View.HSplitTop(qm_demo_ui::RENDER_ROW_GAP, nullptr, &View);

	// 视频名称：不含扩展名，扩展名由容器决定。
	View.HSplitTop(qm_demo_ui::RENDER_ROW_HEIGHT, &Row, &View);
	const CUIRect NameRow = Row;
	Row.VSplitLeft(std::min(LabelWidth, Row.w * 0.3f), &Label, &Control);
	Ui()->DoLabel(&Label, Localize("Video name:"), FontSize, TEXTALIGN_ML, {.m_MaxWidth = Label.w - 4.0f});
	ui_widget::SInputFieldOptions NameOptions;
	NameOptions.m_pPlaceholder = Localize("Video name");
	NameOptions.m_FontSize = FontSize;
	ui_widget::InputField(InputCtx, &m_DemoRenderInput, Control, NameOptions);
	GameClient()->m_Tooltips.DoToolTipForRect(&s_aRowTipIds[6], &NameRow, Localize("Output file name without extension."), TipWidth);
	View.HSplitTop(qm_demo_ui::RENDER_ROW_GAP, nullptr, &View);

	// 导出范围（秒）：留空使用 demo 全范围（分段渲染 M3）。
	View.HSplitTop(qm_demo_ui::RENDER_ROW_HEIGHT, &Row, &View);
	const CUIRect RangeRow = Row;
	Row.VSplitLeft(std::min(LabelWidth, Row.w * 0.3f), &Label, &Control);
	Ui()->DoLabel(&Label, Localize("Export range (seconds):"), FontSize, TEXTALIGN_ML, {.m_MaxWidth = Label.w - 4.0f});
	CUIRect RangeStart, RangeEnd;
	Control.VSplitMid(&RangeStart, &RangeEnd, 10.0f);
	ui_widget::SInputFieldOptions RangeStartOptions;
	RangeStartOptions.m_pPlaceholder = Localize("Start (s)");
	RangeStartOptions.m_FontSize = FontSize;
	ui_widget::InputField(InputCtx, &m_DemoRenderRangeStart, RangeStart, RangeStartOptions);
	ui_widget::SInputFieldOptions RangeEndOptions;
	RangeEndOptions.m_pPlaceholder = Localize("End (s)");
	RangeEndOptions.m_FontSize = FontSize;
	ui_widget::InputField(InputCtx, &m_DemoRenderRangeEnd, RangeEnd, RangeEndOptions);
	GameClient()->m_Tooltips.DoToolTipForRect(&s_aRowTipIds[7], &RangeRow, Localize("Optional export range in seconds. Leave empty to export the whole demo."), TipWidth);
	View.HSplitTop(qm_demo_ui::RENDER_ROW_GAP, nullptr, &View);
}

// 渲染回放弹窗中的播放选项：纯净渲染开关、三个录制开关、速度与暂停控制。
void CMenus::RenderDemoPlaybackSettings(CUIRect View)
{
	CUiScopedGaussianBlurSuppression BlurSuppression(Ui());
	View.Draw(ui_token::color::SURFACE_HIGHLIGHT, IGraphics::CORNER_ALL, ui_token::radius::BASE);
	View.Margin(qm_demo_ui::RENDER_SECTION_PADDING, &View);

	constexpr float FontSize = ui_token::font::BODY;
	CUIRect Row, Label;
	View.HSplitTop(qm_demo_ui::RENDER_SECTION_TITLE_HEIGHT, &Row, &View);
	Ui()->DoLabel(&Row, Localize("Playback options"), ui_token::font::HEADLINE, TEXTALIGN_ML);
	View.HSplitTop(qm_demo_ui::RENDER_SECTION_TITLE_GAP, nullptr, &View);

	IUiContext ToggleCtx;
	ToggleCtx.m_pUi = Ui();
	ToggleCtx.m_pAnim = &GameClient()->UiRuntimeV2()->AnimRuntime();
	ToggleCtx.m_pTree = &GameClient()->UiRuntimeV2()->Tree();
	ToggleCtx.m_ScopeHash = MakeUiScopeHash("demo_playback");
	ToggleCtx.m_FrameDt = GameClient()->UiRuntimeV2()->FrameDt();

	static char s_aPlaybackTipIds[6];
	const auto Bindings = qm_demo_display::ConfigBindings(g_Config);
	const auto Toggle = [&](CUIRect Cell, const char *pText, int *pValue, bool InputEnabled = true, bool ForceOff = false) {
		const auto Layout = ui_widget::ResolveBooleanControlLayout(Cell, true, FontSize);
		SLabelProperties LabelProps;
		LabelProps.m_MaxWidth = Layout.m_LabelRect.w - 4.0f;
		if(ForceOff)
			LabelProps.SetColor(ui_token::color::TEXT_DISABLED);
		Ui()->DoLabel(&Layout.m_LabelRect, pText, FontSize, TEXTALIGN_ML, LabelProps);
		bool Value = ForceOff ? false : *pValue != 0;
		if(ui_widget::Toggle(ToggleCtx, pValue, &Value, Layout.m_ControlRect, InputEnabled && !ForceOff))
			*pValue = Value;
	};

	// 仅渲染 demo：导出开始后不再把 HUD、聊天、旁观信息和操作提示录进视频。
	View.HSplitTop(qm_demo_ui::RENDER_ROW_HEIGHT, &Row, &View);
	const CUIRect RenderDemoOnlyRow = Row;
	const auto RenderDemoOnlyLayout = ui_widget::ResolveBooleanControlLayout(Row, true, FontSize);
	Ui()->DoLabel(&RenderDemoOnlyLayout.m_LabelRect, Localize("Render demo only"), FontSize, TEXTALIGN_ML, {.m_MaxWidth = RenderDemoOnlyLayout.m_LabelRect.w - 4.0f});
	bool RenderDemoOnly = g_Config.m_QmVideoRenderDemoOnly != 0;
	if(ui_widget::Toggle(ToggleCtx, &g_Config.m_QmVideoRenderDemoOnly, &RenderDemoOnly, RenderDemoOnlyLayout.m_ControlRect, true))
		g_Config.m_QmVideoRenderDemoOnly = RenderDemoOnly ? 1 : 0;
	RenderDemoOnly = g_Config.m_QmVideoRenderDemoOnly != 0;
	GameClient()->m_Tooltips.DoToolTipForRect(&s_aPlaybackTipIds[0], &RenderDemoOnlyRow, Localize("Hide the in-game HUD, chat and spectator overlays while recording. Camera switching still works."), 320.0f);
	View.HSplitTop(qm_demo_ui::RENDER_ROW_GAP, nullptr, &View);

	View.HSplitTop(qm_demo_ui::RENDER_ROW_HEIGHT, &Row, &View);
	const float ToggleGap = 12.0f;
	const float ToggleWidth = (Row.w - 2.0f * ToggleGap) / 3.0f;
	CUIRect HudCell{Row.x, Row.y, ToggleWidth, Row.h};
	CUIRect ChatCell{Row.x + ToggleWidth + ToggleGap, Row.y, ToggleWidth, Row.h};
	CUIRect SoundCell{Row.x + 2.0f * (ToggleWidth + ToggleGap), Row.y, ToggleWidth, Row.h};
	Toggle(HudCell, Localize("Show ingame HUD"), Bindings.m_pHud, !RenderDemoOnly, RenderDemoOnly);
	Toggle(ChatCell, Localize("Show chat"), Bindings.m_pChat, !RenderDemoOnly, RenderDemoOnly);
	Toggle(SoundCell, Localize("Use sounds"), &g_Config.m_ClVideoSndEnable);
	GameClient()->m_Tooltips.DoToolTipForRect(&s_aPlaybackTipIds[1], &HudCell, Localize("Include the in-game HUD in the recording."), 220.0f);
	GameClient()->m_Tooltips.DoToolTipForRect(&s_aPlaybackTipIds[2], &ChatCell, Localize("Include chat in the recording."), 220.0f);
	GameClient()->m_Tooltips.DoToolTipForRect(&s_aPlaybackTipIds[3], &SoundCell, Localize("Include game audio in the recording."), 220.0f);
	View.HSplitTop(qm_demo_ui::RENDER_ROW_GAP, nullptr, &View);

	// 速度行：左侧说明、数字输入（带 × 单位），随后是回退/暂停/快进图标。
	View.HSplitTop(qm_demo_ui::RENDER_ROW_HEIGHT, &Row, &View);
	const CUIRect SpeedRow = Row;
	CUIRect SpeedLabel, SpeedBox;
	Row.VSplitLeft(110.0f, &SpeedLabel, &Row);
	Row.VSplitLeft(8.0f, nullptr, &Row);
	Row.VSplitLeft(std::min(96.0f, Row.w), &SpeedBox, &Row);
	Row.VSplitLeft(10.0f, nullptr, &Row);
	Ui()->DoLabel(&SpeedLabel, Localize("Speed"), FontSize, TEXTALIGN_ML, {.m_MaxWidth = SpeedLabel.w - 4.0f});

	static CLineInputBuffered<16> s_SpeedInput;
	static int s_LastSpeed = -1;
	if(m_Speed != s_LastSpeed && !Ui()->IsActiveItem(&s_SpeedInput))
	{
		char aSpeed[16];
		str_format(aSpeed, sizeof(aSpeed), "%g", DEMO_SPEEDS[m_Speed]);
		s_SpeedInput.Set(aSpeed);
		s_LastSpeed = m_Speed;
	}
	ui_widget::SInputFieldOptions SpeedOptions;
	SpeedOptions.m_pTrailingText = "×";
	SpeedOptions.m_InlineTrailingText = true;
	SpeedOptions.m_TrailingWidth = 12.0f;
	SpeedOptions.m_FontSize = FontSize;
	SpeedOptions.m_TextAlign = TEXTALIGN_MC;
	const auto SpeedResult = ui_widget::InputField(ToggleCtx, &s_SpeedInput, SpeedBox, SpeedOptions);
	if(SpeedResult.m_Committed)
	{
		const float RequestedSpeed = str_tofloat(s_SpeedInput.GetString());
		if(RequestedSpeed > 0.0f)
		{
			int ClosestSpeed = 0;
			float ClosestDistance = 1e9f;
			for(int i = 0; i < (int)std::size(DEMO_SPEEDS); ++i)
			{
				const float Distance = std::abs((float)DEMO_SPEEDS[i] - RequestedSpeed);
				if(Distance < ClosestDistance)
				{
					ClosestDistance = Distance;
					ClosestSpeed = i;
				}
			}
			m_Speed = ClosestSpeed;
		}
		s_LastSpeed = -1;
	}
	GameClient()->m_Tooltips.DoToolTipForRect(&s_aPlaybackTipIds[4], &SpeedRow, Localize("Export playback speed. The value snaps to the nearest available speed."), 240.0f);

	CUIRect SlowDownButton, PausedButton, FastForwardButton;
	Row.VSplitLeft(20.0f, &SlowDownButton, &Row);
	Row.VSplitLeft(5.0f, nullptr, &Row);
	Row.VSplitLeft(20.0f, &PausedButton, &Row);
	Row.VSplitLeft(5.0f, nullptr, &Row);
	Row.VSplitLeft(20.0f, &FastForwardButton, &Row);

	static CButtonContainer s_SlowDownButton;
	if(Ui()->DoButton_QmIcon(&s_SlowDownButton, EQmIcon::BACKWARD, FONT_ICON_BACKWARD, 0, &SlowDownButton, BUTTONFLAG_LEFT))
		m_Speed = std::clamp(m_Speed - 1, 0, (int)(std::size(DEMO_SPEEDS) - 1));
	GameClient()->m_Tooltips.DoToolTip(&s_SlowDownButton, &SlowDownButton, Localize("Slower export playback"));

	static CButtonContainer s_PausedButton;
	if(Ui()->DoButton_QmIcon(&s_PausedButton, EQmIcon::PAUSE, FONT_ICON_PAUSE, 0, &PausedButton, BUTTONFLAG_LEFT))
		m_StartPaused ^= 1;
	GameClient()->m_Tooltips.DoToolTip(&s_PausedButton, &PausedButton, Localize("Start the export paused"));

	static CButtonContainer s_FastForwardButton;
	if(Ui()->DoButton_QmIcon(&s_FastForwardButton, EQmIcon::FORWARD, FONT_ICON_FORWARD, 0, &FastForwardButton, BUTTONFLAG_LEFT))
		m_Speed = std::clamp(m_Speed + 1, 0, (int)(std::size(DEMO_SPEEDS) - 1));
	GameClient()->m_Tooltips.DoToolTip(&s_FastForwardButton, &FastForwardButton, Localize("Faster export playback"));
	View.HSplitTop(qm_demo_ui::RENDER_ROW_GAP, nullptr, &View);
}
#endif

// 渲染回放弹窗内的视频编码分组：CRF / Preset / 录制帧率，改动即时写 g_Config。
// 每行两栏：左标签、右控件；数值行用 DoScrollbarH + 数值输入框（ui_widget::IntegerField，
// 与"视频名称"输入框同族），Preset 用 DoDropDown；三行控件列相互对齐。
void CMenus::RenderDemoEncodeSettings(CUIRect View)
{
	CUiScopedGaussianBlurSuppression BlurSuppression(Ui());
	View.Draw(ui_token::color::SURFACE_HIGHLIGHT, IGraphics::CORNER_ALL, ui_token::radius::BASE);
	View.Margin(qm_demo_ui::RENDER_SECTION_PADDING, &View);

	constexpr float FontSize = ui_token::font::BODY;
	constexpr float LabelWidth = 110.0f;
	CUIRect Row;

	// 分组标题 + 行尾"恢复推荐"小按钮（CRF / Preset / FPS 一起恢复默认值）。
	CUIRect ResetButton;
	const char *pResetLabel = Localize("Restore recommended");
	const float ResetWidth = std::clamp(TextRender()->TextWidth(10.0f, pResetLabel) + 12.0f, 60.0f, 160.0f);
	View.HSplitTop(qm_demo_ui::RENDER_SECTION_TITLE_HEIGHT, &Row, &View);
	Row.VSplitRight(ResetWidth, &Row, &ResetButton);
	Ui()->DoLabel(&Row, Localize("Video encoding"), ui_token::font::HEADLINE, TEXTALIGN_ML);
	static CButtonContainer s_ResetEncodeButton;
	if(DoButton_Menu(&s_ResetEncodeButton, pResetLabel, 0, &ResetButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, ResetButton.h * 0.5f, 0.0f, ui_token::replay::CONTROL_FILL, nullptr, 10.0f))
	{
		g_Config.m_ClVideoX264Crf = qm_video_encode::CRF_DEFAULT;
		g_Config.m_ClVideoX264Preset = qm_video_encode::PRESET_RECOMMENDED;
		g_Config.m_ClVideoRecorderFPS = qm_video_encode::FPS_DEFAULT;
	}
	GameClient()->m_Tooltips.DoToolTip(&s_ResetEncodeButton, &ResetButton, Localize("Restore recommended"));

	// 两栏行：先切行间隔，再切左标签列，右侧整块交给控件。
	const auto TwoColumn = [&](float Height, const char *pLabel, CUIRect *pControl) {
		View.HSplitTop(qm_demo_ui::RENDER_ROW_GAP, nullptr, &View);
		View.HSplitTop(Height, &Row, &View);
		CUIRect Label;
		Row.VSplitLeft(std::min(LabelWidth, Row.w * 0.3f), &Label, pControl);
		Ui()->DoLabel(&Label, pLabel, FontSize, TEXTALIGN_ML, {.m_MaxWidth = Label.w - 4.0f});
	};

	// 数值输入框与"视频名称"同族（ui_widget 输入框组件）：失焦或回车写回配置，
	// 非法/越界输入回落钳制值。
	IUiContext EncodeInputCtx;
	EncodeInputCtx.m_pUi = Ui();
	EncodeInputCtx.m_pAnim = &GameClient()->UiRuntimeV2()->AnimRuntime();
	EncodeInputCtx.m_pTree = &GameClient()->UiRuntimeV2()->Tree();
	EncodeInputCtx.m_ScopeHash = MakeUiScopeHash("demo_encode_input");
	EncodeInputCtx.m_FrameDt = GameClient()->UiRuntimeV2()->FrameDt();

	// 行尾说明列 + 数值输入框列的固定宽度：三行控件列起点一致——CRF/FPS 滑条同宽、
	// Preset 下拉与滑条左缘平齐且行尾说明右缘对齐、数值输入框右缘对齐。
	constexpr float TierWidth = 96.0f;
	constexpr float ValueWidth = 48.0f;

	// CRF 行：滑条 0-51 + 数值输入框，行尾显示当前档位人话；越低越清晰、文件越大。
	CUIRect Control, FieldArea, Value, TierLabel;
	TwoColumn(qm_demo_ui::RENDER_ROW_HEIGHT, Localize("Video quality CRF"), &Control);
	Control.VSplitRight(TierWidth, &FieldArea, &TierLabel);
	TierLabel.VSplitLeft(4.0f, nullptr, &TierLabel);
	FieldArea.VSplitRight(ValueWidth, &Control, &Value);
	Value.VSplitLeft(4.0f, nullptr, &Value);
	static CLineInputNumber s_CrfInput;
	ui_widget::STextFieldOptions CrfFieldOptions;
	CrfFieldOptions.m_FontSize = FontSize;
	CrfFieldOptions.m_TextAlign = TEXTALIGN_MC;
	ui_widget::IntegerField(EncodeInputCtx, &s_CrfInput, &g_Config.m_ClVideoX264Crf, 0, 51, Value, CrfFieldOptions);
	const int SliderCrf = std::clamp(g_Config.m_ClVideoX264Crf, 0, 51);
	const int NewCrf = CUi::ms_LinearScrollbarScale.ToAbsolute(Ui()->DoScrollbarH(&g_Config.m_ClVideoX264Crf, &Control, CUi::ms_LinearScrollbarScale.ToRelative(SliderCrf, 0, 51)), 0, 51);
	if(NewCrf != SliderCrf)
		g_Config.m_ClVideoX264Crf = NewCrf;
	GameClient()->m_Tooltips.DoToolTip(&g_Config.m_ClVideoX264Crf, &Row, Localize("Lower means better quality and larger files; 18 is recommended"));
	Ui()->DoLabel(&TierLabel, qm_video_encode::QmVideoCrfTierLabel(g_Config.m_ClVideoX264Crf), FontSize, TEXTALIGN_MR, {.m_MaxWidth = TierLabel.w - 2.0f});

	// Preset 行：独立下拉（选项自带名称+说明），行尾跟随显示当前选中的说明；
	// placebo（最慢，官方不推荐）说明红色警示。
	CUIRect HintLabel;
	TwoColumn(qm_demo_ui::RENDER_ROW_HEIGHT, Localize("Render preset"), &Control);
	Control.VSplitRight(TierWidth + ValueWidth, &Control, &HintLabel);
	HintLabel.VSplitLeft(4.0f, nullptr, &HintLabel);
	static std::vector<std::string> s_vPresetLabels;
	static std::vector<const char *> s_vpPresetLabels;
	s_vPresetLabels.resize(qm_video_encode::PRESET_COUNT);
	s_vpPresetLabels.resize(qm_video_encode::PRESET_COUNT);
	for(int i = 0; i < qm_video_encode::PRESET_COUNT; ++i)
	{
		char aBuf[256];
		str_format(aBuf, sizeof(aBuf), "%s - %s", qm_video_encode::QmVideoPresetName(i), qm_video_encode::QmVideoPresetHint(i));
		s_vPresetLabels[i] = aBuf;
		s_vpPresetLabels[i] = s_vPresetLabels[i].c_str();
	}
	static CUi::SDropDownState s_PresetDropDownState;
	static CScrollRegion s_PresetDropDownScrollRegion;
	s_PresetDropDownState.m_SelectionPopupContext.m_pScrollRegion = &s_PresetDropDownScrollRegion;
	CUi::SDropDownProperties PresetProps;
	PresetProps.m_FontSize = FontSize;
	g_Config.m_ClVideoX264Preset = Ui()->DoDropDown(&Control, g_Config.m_ClVideoX264Preset, s_vpPresetLabels.data(), qm_video_encode::PRESET_COUNT, s_PresetDropDownState, PresetProps);
	GameClient()->m_Tooltips.DoToolTip(&g_Config.m_ClVideoX264Preset, &Row, Localize("Faster presets encode quicker but produce larger files"));
	const bool PlaceboPreset = g_Config.m_ClVideoX264Preset == qm_video_encode::PRESET_COUNT - 1;
	const ColorRGBA PreviousColor = TextRender()->GetTextColor();
	if(PlaceboPreset)
		TextRender()->TextColor(ui_token::color::DANGER);
	Ui()->DoLabel(&HintLabel, qm_video_encode::QmVideoPresetHint(g_Config.m_ClVideoX264Preset), FontSize, TEXTALIGN_MR, {.m_MaxWidth = HintLabel.w - 2.0f});
	TextRender()->TextColor(PreviousColor);

	// 录制帧率行：滑条 30-240 + 数值输入框；输入框允许 1-1000（含滑条外的值），
	// 滑条只在被拖动时写回，避免覆盖输入框写入的超范围值。
	CUIRect RangeHint;
	TwoColumn(qm_demo_ui::RENDER_ROW_HEIGHT, Localize("Recorder FPS"), &Control);
	Control.VSplitRight(TierWidth, &FieldArea, &RangeHint);
	RangeHint.VSplitLeft(4.0f, nullptr, &RangeHint);
	FieldArea.VSplitRight(ValueWidth, &Control, &Value);
	Value.VSplitLeft(4.0f, nullptr, &Value);
	static CLineInputNumber s_FpsInput;
	ui_widget::STextFieldOptions FpsFieldOptions;
	FpsFieldOptions.m_FontSize = FontSize;
	FpsFieldOptions.m_TextAlign = TEXTALIGN_MC;
	ui_widget::IntegerField(EncodeInputCtx, &s_FpsInput, &g_Config.m_ClVideoRecorderFPS, 1, 1000, Value, FpsFieldOptions);
	const int SliderFps = std::clamp(g_Config.m_ClVideoRecorderFPS, qm_video_encode::FPS_SLIDER_MIN, qm_video_encode::FPS_SLIDER_MAX);
	const int NewFps = CUi::ms_LinearScrollbarScale.ToAbsolute(Ui()->DoScrollbarH(&g_Config.m_ClVideoRecorderFPS, &Control, CUi::ms_LinearScrollbarScale.ToRelative(SliderFps, qm_video_encode::FPS_SLIDER_MIN, qm_video_encode::FPS_SLIDER_MAX)), qm_video_encode::FPS_SLIDER_MIN, qm_video_encode::FPS_SLIDER_MAX);
	if(NewFps != SliderFps)
		g_Config.m_ClVideoRecorderFPS = NewFps;
	GameClient()->m_Tooltips.DoToolTip(&g_Config.m_ClVideoRecorderFPS, &Row, Localize("Recorded frame rate; higher is smoother and larger"));
	Ui()->DoLabel(&RangeHint, "1-1000", FontSize, TEXTALIGN_MR, {.m_MaxWidth = RangeHint.w - 2.0f});

	// 导出管线参数：缓冲线程、采集队列、分段，以及 ProRes 档位。
	// 这些只在启动导出时读取，因此即时写回配置即可，不需要额外的「应用」按钮。
	const auto DoPipelineIntRow = [&](const char *pLabel, CLineInputNumber &Input, int *pValue, int Min, int Max, const char *pHint, const char *pTip) {
		CUIRect PipelineControl, PipelineField, PipelineValue, PipelineHint;
		TwoColumn(qm_demo_ui::RENDER_ROW_HEIGHT, pLabel, &PipelineControl);
		PipelineControl.VSplitRight(TierWidth, &PipelineField, &PipelineHint);
		PipelineHint.VSplitLeft(4.0f, nullptr, &PipelineHint);
		PipelineField.VSplitRight(ValueWidth, &PipelineField, &PipelineValue);
		PipelineValue.VSplitLeft(4.0f, nullptr, &PipelineValue);
		ui_widget::STextFieldOptions PipelineOptions;
		PipelineOptions.m_FontSize = FontSize;
		PipelineOptions.m_TextAlign = TEXTALIGN_MC;
		ui_widget::IntegerField(EncodeInputCtx, &Input, pValue, Min, Max, PipelineValue, PipelineOptions);
		GameClient()->m_Tooltips.DoToolTip(pValue, &Row, pTip);
		Ui()->DoLabel(&PipelineHint, pHint, FontSize, TEXTALIGN_MR, {.m_MaxWidth = PipelineHint.w - 2.0f});
	};
	static CLineInputNumber s_ConvertThreadsInput;
	DoPipelineIntRow(Localize("Convert threads"), s_ConvertThreadsInput, &g_Config.m_QmVideoConvertThreads, 1, 8, "1-8",
		Localize("Worker threads that convert captured frames to the encoder pixel format. 2-4 is enough for most CPUs; more threads only help when the encoder is fast."));
	static CLineInputNumber s_QueueFramesInput;
	DoPipelineIntRow(Localize("Capture queue"), s_QueueFramesInput, &g_Config.m_QmVideoQueueFrames, 2, 32, "2-32",
		Localize("Frames buffered between capture and encoding. Deeper queues absorb slow encoder frames at the cost of memory; lower values apply back-pressure earlier."));
	static CLineInputNumber s_SegmentSecondsInput;
	DoPipelineIntRow(Localize("Segment length (s)"), s_SegmentSecondsInput, &g_Config.m_QmVideoSegmentSeconds, 0, 3600, "0-3600",
		Localize("Split the exported video into segments of this length. 0 writes a single file. Segments disable B-frames so they can be joined without timestamp errors."));
	static CLineInputNumber s_SegmentWarmupInput;
	DoPipelineIntRow(Localize("Segment warmup (ticks)"), s_SegmentWarmupInput, &g_Config.m_QmVideoSegmentWarmup, 0, 500, "0-500",
		Localize("Ticks played without recording before each segment so effects and chat state match the segment start. 50 ticks equal one second."));

	// ProRes 档位：-1 = 自动（4:4:4 输入用 4444，其余用 HQ）。
	static const int s_aProresValues[] = {-1, 0, 1, 2, 3, 4, 5};
	const char *const apProresLabels[] = {
		Localize("Auto"),
		"Proxy",
		"LT",
		"422",
		"HQ",
		"4444",
		"4444XQ",
	};
	int ProresIndex = 0;
	for(int i = 0; i < (int)std::size(s_aProresValues); ++i)
	{
		if(s_aProresValues[i] == g_Config.m_QmVideoProresProfile)
		{
			ProresIndex = i;
			break;
		}
	}
	CUIRect ProresControl, ProresHint;
	TwoColumn(qm_demo_ui::RENDER_ROW_HEIGHT, Localize("ProRes profile"), &ProresControl);
	ProresControl.VSplitRight(TierWidth, &ProresControl, &ProresHint);
	ProresHint.VSplitLeft(4.0f, nullptr, &ProresHint);
	static CUi::SDropDownState s_ProresDropDownState;
	CUi::SDropDownProperties ProresDropDownProps;
	ProresDropDownProps.m_FontSize = FontSize;
	const int NewProres = Ui()->DoDropDown(&ProresControl, ProresIndex, apProresLabels, (int)std::size(apProresLabels), s_ProresDropDownState, ProresDropDownProps);
	if(NewProres != ProresIndex)
		g_Config.m_QmVideoProresProfile = s_aProresValues[NewProres];
	GameClient()->m_Tooltips.DoToolTip(&g_Config.m_QmVideoProresProfile, &Row,
		Localize("ProRes profile for 4:4:4 input; other encoders ignore it."));
	Ui()->DoLabel(&ProresHint, g_Config.m_QmVideoProresProfile < 0 ? Localize("Auto") : apProresLabels[ProresIndex], FontSize, TEXTALIGN_MR, {.m_MaxWidth = ProresHint.w - 2.0f});
	View.HSplitTop(qm_demo_ui::RENDER_ROW_GAP, nullptr, &View);
}

bool CMenus::DemoFilterChat(const void *pData, int Size, void *pUser)
{
	bool DoFilterChat = *(int *)pUser != 0;
	if(!DoFilterChat)
	{
		return false;
	}

	CUnpacker Unpacker;
	Unpacker.Reset(pData, Size);

	int Msg = Unpacker.GetInt();
	int Sys = Msg & 1;
	Msg >>= 1;

	return !Unpacker.Error() && !Sys && Msg == NETMSGTYPE_SV_CHAT;
}

IDemoPlayer *CMenus::PlaybackPlayer() const
{
	return GameClient()->ReplaySessionStatus().ViewMode() ? GameClient()->m_RankGhost.ViewPlayer() : DemoPlayer();
}

bool CMenus::PlaybackShortcutsActive(bool IgnoreKeyboardShortcutSetting) const
{
	return !GameClient()->m_GameConsole.IsActive() && !GameClient()->m_Spectator.IsEditingTeleNumber() && m_DemoPlayerState == DEMOPLAYER_NONE &&
	       (IgnoreKeyboardShortcutSetting || g_Config.m_ClDemoKeyboardShortcuts) && !Ui()->IsPopupOpen() && !GameClient()->m_Chat.IsActive() &&
	       (!GameClient()->ReplaySessionStatus().ViewMode() || !m_MenuActive) && !GameClient()->m_Spectator.IsActive() && !GameClient()->m_HudEditor.IsActive();
}

bool CMenus::PlaybackDirectionShortcutsActive() const
{
	// 方向键与其它回放快捷键共用总开关，但仍让位于输入框、聊天、控制台、弹层与 HUD 编辑器。
	const bool ControlsActive = GameClient()->ReplaySessionStatus().ViewMode() ? GameClient()->m_Spectator.PlaybackControlsActive() : m_MenuActive;
	return ControlsActive && PlaybackShortcutsActive(false);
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

void CMenus::HandleDemoSeeking(float PositionToSeek, float TimeToSeek, int TickToSeek)
{
	if((PositionToSeek >= 0.0f && PositionToSeek <= 1.0f) || TimeToSeek != 0.0f || TickToSeek >= 0)
	{
		m_DemoCutPreview.Reset();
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
	m_DemoCutPreview.Reset();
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
	// 裁剪弹窗是模态层：弹窗打开期间屏蔽下层 HUD 的指针命中，避免点外部时
	// 先触发播放/跳转再关闭弹窗，表现为一下卡顿。
	std::optional<CUiScopedPointerInputSuppression> SlicePopupInputSuppression;
	if(m_DemoPlayerState == DEMOPLAYER_SLICE_SAVE)
		SlicePopupInputSuppression.emplace(Ui(), true);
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
		m_DemoPlayerState = DEMOPLAYER_NONE;
		ClearDemoCutOverwriteConfirmation();
		m_DemoCutPreview.Reset();
		m_vDemoCutSegments.clear();
		g_Config.m_ClDemoSliceBegin = -1;
		g_Config.m_ClDemoSliceEnd = -1;
		m_PrevSeekAmount = -1.0f;
		m_PausedBeforeSeeking = true;
		m_DemoTouchSeeking = false;
		Ui()->SetActiveItem(nullptr);
	}
	const IDemoPlayer::CInfo *pInfo = PlaybackPlayer()->BaseInfo();
	// 回放控制卡的强调色跟随 qm_ui_accent_color；不能再用写死的蓝色。
	const ColorRGBA ReplayAccent = Ui()->QmControlTheme().m_Accent;
	// 查看模式没有源 demo：切片/导出整段隐藏，避免点了没有可导出的文件。
	const bool ShowCutControls = !OnlineReplay;
	if(m_DemoCutPreview.Update(pInfo->m_CurrentTick))
	{
		const int EndTick = m_DemoCutPreview.EndTick();
		if(pInfo->m_CurrentTick > EndTick)
		{
			const auto FinishedPreview = m_DemoCutPreview;
			HandleDemoSeeking(-1.0f, 0.0f, EndTick);
			m_DemoCutPreview = FinishedPreview;
		}
		PlaybackPlayer()->Pause();
	}
	const int CurrentTick = pInfo->m_CurrentTick - pInfo->m_FirstTick;
	const int TotalTicks = maximum(1, pInfo->m_LastTick - pInfo->m_FirstTick);

	// When rendering a demo and starting paused, render the pause indicator permanently.
#if defined(CONF_VIDEORECORDER)
	const bool VideoRendering = IVideo::Current() != nullptr;
	bool InitialVideoPause = VideoRendering && m_LastPauseChange < 0.0f && pInfo->m_Paused;
#else
	const bool VideoRendering = false;
	bool InitialVideoPause = false;
#endif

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
		const int NumTimelineMarkers = std::clamp(pInfo->m_NumTimelineMarkers, 0, (int)std::size(pInfo->m_aTimelineMarkers));
		for(int i = NumTimelineMarkers - 1; i >= 0; i--)
		{
			if((pInfo->m_aTimelineMarkers[i] - pInfo->m_FirstTick) < CurrentTick && absolute(((pInfo->m_aTimelineMarkers[i] - pInfo->m_FirstTick) - CurrentTick)) > Threshold)
			{
				return (float)(pInfo->m_aTimelineMarkers[i] - pInfo->m_FirstTick) / TotalTicks;
			}
		}
		return 0.0f;
	};
	const auto &&FindNextMarkerPosition = [&]() {
		const int NumTimelineMarkers = std::clamp(pInfo->m_NumTimelineMarkers, 0, (int)std::size(pInfo->m_aTimelineMarkers));
		for(int i = 0; i < NumTimelineMarkers; i++)
		{
			if((pInfo->m_aTimelineMarkers[i] - pInfo->m_FirstTick) > CurrentTick && absolute(((pInfo->m_aTimelineMarkers[i] - pInfo->m_FirstTick) - CurrentTick)) > Threshold)
			{
				return (float)(pInfo->m_aTimelineMarkers[i] - pInfo->m_FirstTick) / TotalTicks;
			}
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

	const auto &&NormalizePendingSlice = [&]() {
		SDemoCutSegment Range;
		qm_demo_cut::ResolveRange(g_Config.m_ClDemoSliceBegin, g_Config.m_ClDemoSliceEnd, pInfo->m_FirstTick, pInfo->m_LastTick, Range);
		return Range;
	};
	const auto PreviewCut = [&]() {
		if(VideoRendering || m_DemoPlayerState != DEMOPLAYER_NONE || Ui()->IsPopupOpen())
			return;
		if(m_DemoCutPreview.IsActive())
		{
			m_DemoCutPreview.Reset();
			PlaybackPlayer()->Pause();
			return;
		}
		const SDemoCutSegment Range = NormalizePendingSlice();
		if(Range.m_StartTick < 0 || Range.m_StartTick >= Range.m_EndTick)
			return;
		HandleDemoSeeking(-1.0f, 0.0f, Range.m_StartTick);
		if(PlaybackPlayer()->IsPlaying() && m_DemoCutPreview.Start(Range))
			PlaybackPlayer()->Unpause();
	};
	const auto &&AddPendingSlice = [&]() {
		if(g_Config.m_ClDemoSliceBegin == -1 && g_Config.m_ClDemoSliceEnd == -1)
			return false;
		SDemoCutSegment Segment = NormalizePendingSlice();
		if(Segment.m_StartTick < 0 || Segment.m_StartTick >= Segment.m_EndTick)
			return false;
		for(const auto &ExistingSegment : m_vDemoCutSegments)
		{
			if(ExistingSegment.m_StartTick == Segment.m_StartTick && ExistingSegment.m_EndTick == Segment.m_EndTick)
				return false;
		}
		m_vDemoCutSegments.push_back(Segment);
		m_DemoCutPreview.Reset();
		g_Config.m_ClDemoSliceBegin = -1;
		g_Config.m_ClDemoSliceEnd = -1;
		return true;
	};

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
		if(!QmPlaybackShortcutKey(Key))
			return false;
		return Input()->KeyPress(Key) && (!OnlineReplay || !m_OnlineReplayShortcutClaims.Claimed(Client()->PerfFrame(), Key));
	};
	// 上下调倍速：方向键属于播放 HUD 的基础操作，不受“快捷键总开关”影响。
	if(DirectionShortcutsActive && !Input()->ModifierIsPressed() && !Input()->ShiftIsPressed() && !Input()->AltIsPressed())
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

	if(ShortcutsActive)
	{
		if(!Input()->ModifierIsPressed() && !Input()->ShiftIsPressed() && !Input()->AltIsPressed() && ShortcutPressed(KEY_P))
			PreviewCut();
		// pause/unpause
		if(ShortcutPressed(KEY_SPACE) || ShortcutPressed(KEY_RETURN) || ShortcutPressed(KEY_KP_ENTER) || ShortcutPressed(KEY_K))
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

	// 左右跳转：方向键同样不依赖总开关；J/L 仍属于可选快捷键。
	if(DirectionShortcutsActive || ShortcutsActive)
	{
		const bool SeekBackward = (DirectionShortcutsActive && ShortcutPressed(KEY_LEFT)) || (ShortcutsActive && ShortcutPressed(KEY_J));
		const bool SeekForward = (DirectionShortcutsActive && ShortcutPressed(KEY_RIGHT)) || (ShortcutsActive && ShortcutPressed(KEY_L));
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

	if(ShortcutsActive)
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
	float DisplayExpandProgress = DisplayExpanded ? 1.0f : 0.0f;
	if(g_Config.m_QmUiMotionLevel > 0)
	{
		CUiV2AnimationRuntime *pAnimRuntime = &GameClient()->UiRuntimeV2()->AnimRuntime();
		const uint64_t AnimKey = str_quickhash("demo-display-expand");
		if(Ui()->AnimationsBlocked())
			DisplayExpandProgress = pAnimRuntime->GetValue(AnimKey, EUiAnimProperty::SCALE, DisplayExpandProgress);
		else
			DisplayExpandProgress = ResolveUiAnimSpringValue(*pAnimRuntime, AnimKey, EUiAnimProperty::SCALE, DisplayExpandProgress, ui_token::motion::CARD_LAYOUT_SPRING, 2);
		DisplayExpandProgress = std::clamp(DisplayExpandProgress, 0.0f, 1.0f);
	}
	const bool CameraExpanded = !OnlineReplay && GameClient()->m_DemoCamera.PanelOpen();
	const bool ShowSkipDuration = NumDurationLabels >= 2;
	const CUIRect PlayerRect = qm_demo_ui::PlayerRect(MainView, (qm_demo_ui::DISPLAY_HEIGHT + 6.0f) * DisplayExpandProgress, CameraExpanded, ShowCutControls);
	const float SeekBarHeight = qm_demo_ui::SEEK_BAR_HEIGHT;
	const float ButtonbarHeight = qm_demo_ui::TransportButtonSize(PlayerRect.w, ShowSkipDuration);
	const float NameBarHeight = qm_demo_ui::NAME_BAR_HEIGHT;
	const float CutBarHeight = qm_demo_ui::CUT_BAR_HEIGHT;
	const float Margins = qm_demo_ui::CONTROL_MARGIN;

	const bool ShowPauseIndicator = g_Config.m_ClDemoShowPause && (InitialVideoPause || (!VideoRendering && Client()->GlobalTime() - m_LastPauseChange < 0.5f));
	const bool ShowSpeedIndicator = g_Config.m_ClDemoShowSpeed && Client()->GlobalTime() - m_LastSpeedChange < 1.0f;
	if(!ControlsActive)
	{
		// Render pause indicator
		//
		// 图标用四边形直接画在帧缓冲上：文本管线在本帧沿用自己缓存的屏幕映射，
		// 与 Ui()->Screen() 的虚拟尺寸对不上（实测提示会跟着 tee 落到画面右下角），
		// 只有显式像素坐标的一手绘制能稳定居中。这里是纯几何图形，不依赖字形。
		if(ShowPauseIndicator)
		{
			const float Time = InitialVideoPause ? 0.5f : ((Client()->GlobalTime() - m_LastPauseChange) / 0.5f);
			const float Alpha = (Time < 0.5f ? Time : (1.0f - Time)) * 2.0f;
			if(Alpha > 0.0f)
			{
				float PrevScreenX0, PrevScreenY0, PrevScreenX1, PrevScreenY1;
				Graphics()->GetScreen(&PrevScreenX0, &PrevScreenY0, &PrevScreenX1, &PrevScreenY1);
				const float Width = (float)Graphics()->ScreenWidth();
				const float Height = (float)Graphics()->ScreenHeight();
				Graphics()->MapScreen(0.0f, 0.0f, Width, Height);

				const float Size = 36.0f + Time * 12.0f;
				const vec2 Center(Width * 0.5f, Height * 0.5f);
				Graphics()->TextureClear();
				Graphics()->QuadsBegin();
				Graphics()->SetColor(1.0f, 1.0f, 1.0f, Alpha);
				if(pInfo->m_Paused)
				{
					const float BarWidth = Size * 0.18f;
					const float BarHeight = Size * 0.8f;
					const float Gap = Size * 0.2f;
					const IGraphics::CQuadItem Bars[] = {
						IGraphics::CQuadItem(Center.x - Gap * 0.5f - BarWidth, Center.y - BarHeight * 0.5f, BarWidth, BarHeight),
						IGraphics::CQuadItem(Center.x + Gap * 0.5f, Center.y - BarHeight * 0.5f, BarWidth, BarHeight),
					};
					Graphics()->QuadsDrawTL(Bars, std::size(Bars));
				}
				else
				{
					// 播放三角：四点多边形让两个顶点重合，得到直角朝右的三角形。
					const float Half = Size * 0.5f;
					const IGraphics::CFreeformItem Triangle(
						vec2(Center.x - Half, Center.y - Half),
						vec2(Center.x + Half, Center.y),
						vec2(Center.x + Half, Center.y),
						vec2(Center.x - Half, Center.y + Half));
					Graphics()->QuadsDrawFreeform(&Triangle, 1);
				}
				Graphics()->QuadsEnd();
				Graphics()->MapScreen(PrevScreenX0, PrevScreenY0, PrevScreenX1, PrevScreenY1);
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
	if(CurrentTick == TotalTicks && !m_DemoCutPreview.IsFinished() && PositionToSeek < 0.0f && TimeToSeek == 0.0f && !TickSteppedThisFrame)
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

	CUIRect SeekBar, TimeBar, ButtonBar, NameBar, SpeedBar, CutBar, DisplayBar, CameraBar;
	DemoControls.Margin(qm_demo_ui::PLAYER_MARGIN, &DemoControls);
	DemoControls.HSplitTop(NameBarHeight, &NameBar, &DemoControls);
	const CUIRect DemoControlsDragRect = qm_demo_ui::PanelDragRect(DemoControlsPanel, NameBar, Ui()->DirectTouchInput());
	DemoControls.HSplitTop(qm_demo_ui::RENDER_ROW_GAP, nullptr, &DemoControls);
	DemoControls.HSplitTop(SeekBarHeight, &SeekBar, &DemoControls);
	DemoControls.HSplitTop(qm_demo_ui::TIME_BAR_HEIGHT, &TimeBar, &DemoControls);
	DemoControls.HSplitTop(qm_demo_ui::BUTTON_BAR_HEIGHT, &ButtonBar, &DemoControls);
	if(ShowCutControls)
	{
		DemoControls.HSplitTop(qm_demo_ui::CUT_BAR_GAP, nullptr, &DemoControls);
		DemoControls.HSplitTop(CutBarHeight, &CutBar, &DemoControls);
	}
	if(DisplayExpandProgress > 0.001f)
	{
		DemoControls.HSplitTop(6.0f * DisplayExpandProgress, nullptr, &DemoControls);
		DemoControls.HSplitTop(qm_demo_ui::DISPLAY_HEIGHT * DisplayExpandProgress, &DisplayBar, &DemoControls);
	}
	if(CameraExpanded)
	{
		DemoControls.HSplitTop(6.0f, nullptr, &DemoControls);
		DemoControls.HSplitTop(qm_demo_ui::CAMERA_HEIGHT, &CameraBar, &DemoControls);
	}
	ButtonBar.Draw(ui_token::replay::TRANSPORT_BAR, IGraphics::CORNER_ALL, qm_demo_ui::CONTROL_RADIUS);
	ButtonBar.VMargin(std::max(0.0f, (ButtonBar.w - qm_demo_ui::TransportWidth(ButtonbarHeight, ShowSkipDuration)) * 0.5f), &ButtonBar);
	ButtonBar.HMargin((ButtonBar.h - ButtonbarHeight) * 0.5f, &ButtonBar);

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
		TextRender()->TextColor(pInfo->m_LivePlayback ? ui_token::replay::LIVE_ON : ui_token::replay::LIVE_OFF);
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
		SeekBar.Draw(ui_token::replay::SEEK_TRACK, IGraphics::CORNER_ALL, Rounding);

		// draw filled bar
		float Amount = CurrentTick / (float)TotalTicks;
		CUIRect FilledBar = SeekBar;
		FilledBar.w = 2 * Rounding + (FilledBar.w - 2 * Rounding) * Amount;
		FilledBar.Draw(ReplayAccent.WithAlpha(0.40f), IGraphics::CORNER_ALL, Rounding);

		// draw highlighting
		for(const auto &Segment : m_vDemoCutSegments)
		{
			const float RatioBegin = (Segment.m_StartTick - pInfo->m_FirstTick) / (float)TotalTicks;
			const float RatioEnd = (Segment.m_EndTick - pInfo->m_FirstTick) / (float)TotalTicks;
			const float Span = ((SeekBar.w - 2 * Rounding) * RatioEnd) - ((SeekBar.w - 2 * Rounding) * RatioBegin);
			if(Span <= 0.0f)
				continue;
			Graphics()->TextureClear();
			Graphics()->QuadsBegin();
			Graphics()->SetColor(ui_token::color::ACCENT_PRIMARY_DIM);
			IGraphics::CQuadItem QuadItem(Rounding + SeekBar.x + (SeekBar.w - 2 * Rounding) * RatioBegin, SeekBar.y, Span, SeekBar.h);
			Graphics()->QuadsDrawTL(&QuadItem, 1);
			Graphics()->QuadsEnd();
		}

		if(g_Config.m_ClDemoSliceBegin != -1 && g_Config.m_ClDemoSliceEnd != -1)
		{
			float RatioBegin = (g_Config.m_ClDemoSliceBegin - pInfo->m_FirstTick) / (float)TotalTicks;
			float RatioEnd = (g_Config.m_ClDemoSliceEnd - pInfo->m_FirstTick) / (float)TotalTicks;
			float Span = ((SeekBar.w - 2 * Rounding) * RatioEnd) - ((SeekBar.w - 2 * Rounding) * RatioBegin);
			Graphics()->TextureClear();
			Graphics()->QuadsBegin();
			Graphics()->SetColor(ReplayAccent.WithAlpha(0.36f));
			IGraphics::CQuadItem QuadItem(Rounding + SeekBar.x + (SeekBar.w - 2 * Rounding) * RatioBegin, SeekBar.y, Span, SeekBar.h);
			Graphics()->QuadsDrawTL(&QuadItem, 1);
			Graphics()->QuadsEnd();
		}

		// draw markers
		for(int i = 0; i < pInfo->m_NumTimelineMarkers; i++)
		{
			const float Ratio = (pInfo->m_aTimelineMarkers[i] - pInfo->m_FirstTick) / (float)TotalTicks;
			const float MarkerX = Rounding + SeekBar.x + (SeekBar.w - 2 * Rounding) * Ratio;
			const float MarkerWidth = maximum(2.0f, Ui()->PixelSize() * 2.0f);
			Graphics()->TextureClear();
			Graphics()->QuadsBegin();
			Graphics()->SetColor(ui_token::replay::MARKER_SHADOW);
			IGraphics::CQuadItem MarkerShadow(MarkerX - MarkerWidth * 0.5f + 1.0f, SeekBar.y - 3.0f, MarkerWidth, SeekBar.h + 6.0f);
			Graphics()->QuadsDrawTL(&MarkerShadow, 1);
			Graphics()->SetColor(ui_token::color::WARNING);
			IGraphics::CQuadItem MarkerLine(MarkerX - MarkerWidth * 0.5f, SeekBar.y - 3.0f, MarkerWidth, SeekBar.h + 6.0f);
			Graphics()->QuadsDrawTL(&MarkerLine, 1);
			IGraphics::CQuadItem MarkerHead(MarkerX - 4.0f, SeekBar.y - 4.0f, 8.0f, 4.0f);
			Graphics()->QuadsDrawTL(&MarkerHead, 1);
			Graphics()->QuadsEnd();
		}

		// draw slice markers
		// begin
		if(g_Config.m_ClDemoSliceBegin != -1)
		{
			float Ratio = (g_Config.m_ClDemoSliceBegin - pInfo->m_FirstTick) / (float)TotalTicks;
			Graphics()->TextureClear();
			Graphics()->QuadsBegin();
			Graphics()->SetColor(ReplayAccent);
			IGraphics::CQuadItem QuadItem(Rounding + SeekBar.x + (SeekBar.w - 2 * Rounding) * Ratio, SeekBar.y - 2.0f, 3.0f, SeekBar.h + 4.0f);
			Graphics()->QuadsDrawTL(&QuadItem, 1);
			Graphics()->QuadsEnd();
		}

		// end
		if(g_Config.m_ClDemoSliceEnd != -1)
		{
			float Ratio = (g_Config.m_ClDemoSliceEnd - pInfo->m_FirstTick) / (float)TotalTicks;
			Graphics()->TextureClear();
			Graphics()->QuadsBegin();
			Graphics()->SetColor(ReplayAccent);
			IGraphics::CQuadItem QuadItem(Rounding + SeekBar.x + (SeekBar.w - 2 * Rounding) * Ratio, SeekBar.y - 2.0f, 3.0f, SeekBar.h + 4.0f);
			Graphics()->QuadsDrawTL(&QuadItem, 1);
			Graphics()->QuadsEnd();
		}

		// draw time
		char aCurrentTime[32];
		str_time(qm_demo_cut::ToCentiseconds(CurrentTick, Client()->GameTickSpeed()), TIME_HOURS_CENTISECS, aCurrentTime, sizeof(aCurrentTime));
		char aTotalTime[32];
		str_time(qm_demo_cut::ToCentiseconds(TotalTicks, Client()->GameTickSpeed()), TIME_HOURS_CENTISECS, aTotalTime, sizeof(aTotalTime));
		char aSeekBarLabel[128];
		str_format(aSeekBarLabel, sizeof(aSeekBarLabel), "%s / %s", aCurrentTime, aTotalTime);
		Ui()->DoLabel(&TimeBar, aSeekBarLabel, qm_demo_ui::TIME_LABEL_FONT_SIZE, TEXTALIGN_MC);
		CUIRect Playhead{SeekBar.x + Rounding + (SeekBar.w - 2.0f * Rounding) * Amount - 2.0f, SeekBar.y - 2.0f, 4.0f, SeekBar.h + 4.0f};
		Playhead.Draw(ui_token::replay::PLAYHEAD, IGraphics::CORNER_ALL, qm_demo_ui::PLAYHEAD_RADIUS);

		// do the logic
		const auto &&SnapToTimelineMarker = [&](float AmountSeek) {
			if(pInfo->m_NumTimelineMarkers <= 0)
				return AmountSeek;
			const float SnapPixels = 10.0f;
			float ClosestAmount = AmountSeek;
			float ClosestDistance = SnapPixels + 1.0f;
			for(int MarkerIndex = 0; MarkerIndex < pInfo->m_NumTimelineMarkers; ++MarkerIndex)
			{
				const float MarkerAmount = std::clamp((pInfo->m_aTimelineMarkers[MarkerIndex] - pInfo->m_FirstTick) / (float)TotalTicks, 0.0f, 1.0f);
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
			str_time(qm_demo_cut::ToCentiseconds(HoveredTick, Client()->GameTickSpeed()), TIME_HOURS_CENTISECS, s_aHoveredTime, sizeof(s_aHoveredTime));
			GameClient()->m_Tooltips.DoToolTip(&m_DemoSeekBarId, &SeekBar, s_aHoveredTime);
		}
	}

	bool IncreaseDemoSpeed = false, DecreaseDemoSpeed = false;

	// do buttons
	CUIRect Button;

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
	ButtonBar.VSplitLeft(Margins, nullptr, &ButtonBar);
	ButtonBar.VSplitLeft(ButtonbarHeight, &Button, &ButtonBar);
	static CButtonContainer s_ResetButton;
	if(Ui()->DoButton_QmIcon(&s_ResetButton, EQmIcon::STOP, FONT_ICON_STOP, false, &Button, BUTTONFLAG_LEFT))
	{
		PlaybackPlayer()->Pause();
		PositionToSeek = 0.0f;
	}
	GameClient()->m_Tooltips.DoToolTip(&s_ResetButton, &Button, Localize("Stop the current demo"));

	// skip time back
	ButtonBar.VSplitLeft(Margins + 3.0f, nullptr, &ButtonBar);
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
		ButtonBar.VSplitLeft(Margins, nullptr, &ButtonBar);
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
	ButtonBar.VSplitLeft(Margins, nullptr, &ButtonBar);
	ButtonBar.VSplitLeft(ButtonbarHeight, &Button, &ButtonBar);
	static CButtonContainer s_TimeForwardButton;
	if(Ui()->DoButton_QmIcon(&s_TimeForwardButton, EQmIcon::FORWARD, FONT_ICON_FORWARD, 0, &Button, BUTTONFLAG_LEFT))
	{
		TimeToSeek = SKIP_DURATIONS_SECONDS[m_SkipDurationIndex];
	}
	GameClient()->m_Tooltips.DoToolTip(&s_TimeForwardButton, &Button, Localize("Go forward the specified duration"));

	// one tick back
	ButtonBar.VSplitLeft(Margins + 3.0f, nullptr, &ButtonBar);
	ButtonBar.VSplitLeft(ButtonbarHeight, &Button, &ButtonBar);
	static CButtonContainer s_OneTickBackButton;
	if(Ui()->DoButton_QmIcon(&s_OneTickBackButton, EQmIcon::BACKWARD_STEP, FONT_ICON_BACKWARD_STEP, 0, &Button, BUTTONFLAG_LEFT))
	{
		DemoSeekTick(IDemoPlayer::TICK_PREVIOUS);
	}
	GameClient()->m_Tooltips.DoToolTip(&s_OneTickBackButton, &Button, Localize("Go back one tick"));

	// one tick forward
	ButtonBar.VSplitLeft(Margins, nullptr, &ButtonBar);
	ButtonBar.VSplitLeft(ButtonbarHeight, &Button, &ButtonBar);
	static CButtonContainer s_OneTickForwardButton;
	if(Ui()->DoButton_QmIcon(&s_OneTickForwardButton, EQmIcon::FORWARD_STEP, FONT_ICON_FORWARD_STEP, 0, &Button, BUTTONFLAG_LEFT))
	{
		DemoSeekTick(IDemoPlayer::TICK_NEXT);
	}
	GameClient()->m_Tooltips.DoToolTip(&s_OneTickForwardButton, &Button, Localize("Go forward one tick"));

	// one marker back
	ButtonBar.VSplitLeft(Margins + 3.0f, nullptr, &ButtonBar);
	ButtonBar.VSplitLeft(ButtonbarHeight, &Button, &ButtonBar);
	static CButtonContainer s_OneMarkerBackButton;
	if(Ui()->DoButton_QmIcon(&s_OneMarkerBackButton, EQmIcon::BACKWARD_FAST, FONT_ICON_BACKWARD_FAST, 0, &Button, BUTTONFLAG_LEFT))
	{
		PositionToSeek = FindPreviousMarkerPosition();
	}
	GameClient()->m_Tooltips.DoToolTip(&s_OneMarkerBackButton, &Button, Localize("Go back one marker"));

	// one marker forward
	ButtonBar.VSplitLeft(Margins, nullptr, &ButtonBar);
	ButtonBar.VSplitLeft(ButtonbarHeight, &Button, &ButtonBar);
	static CButtonContainer s_OneMarkerForwardButton;
	if(Ui()->DoButton_QmIcon(&s_OneMarkerForwardButton, EQmIcon::FORWARD_FAST, FONT_ICON_FORWARD_FAST, 0, &Button, BUTTONFLAG_LEFT))
	{
		PositionToSeek = FindNextMarkerPosition();
	}
	GameClient()->m_Tooltips.DoToolTip(&s_OneMarkerForwardButton, &Button, Localize("Go forward one marker"));

	// slowdown
	ButtonBar.VSplitLeft(Margins + 3.0f, nullptr, &ButtonBar);
	ButtonBar.VSplitLeft(ButtonbarHeight, &Button, &ButtonBar);
	static CButtonContainer s_SlowDownButton;
	if(Ui()->DoButton_QmIcon(&s_SlowDownButton, EQmIcon::CHEVRON_DOWN, FONT_ICON_CHEVRON_DOWN, 0, &Button, BUTTONFLAG_LEFT))
		DecreaseDemoSpeed = true;
	GameClient()->m_Tooltips.DoToolTip(&s_SlowDownButton, &Button, Localize("Slow down the demo"));

	// fastforward
	ButtonBar.VSplitLeft(Margins, nullptr, &ButtonBar);
	ButtonBar.VSplitLeft(ButtonbarHeight, &Button, &ButtonBar);
	static CButtonContainer s_SpeedUpButton;
	if(Ui()->DoButton_QmIcon(&s_SpeedUpButton, EQmIcon::CHEVRON_UP, FONT_ICON_CHEVRON_UP, 0, &Button, BUTTONFLAG_LEFT))
		IncreaseDemoSpeed = true;
	GameClient()->m_Tooltips.DoToolTip(&s_SpeedUpButton, &Button, Localize("Speed up the demo"));

	// speed meter
	ButtonBar.VSplitLeft(qm_demo_ui::SPEED_METER_WIDTH, &SpeedBar, &ButtonBar);
	char aBuffer[64];
	str_format(aBuffer, sizeof(aBuffer), "×%g", pInfo->m_Speed);
	SLabelProperties SpeedLabelProps;
	SpeedLabelProps.m_EnableWidthCheck = false;
	Ui()->DoLabel(&SpeedBar, aBuffer, Button.h * qm_demo_ui::SPEED_METER_FONT_RATIO, TEXTALIGN_MC, SpeedLabelProps);

	const bool CutControlsEnabled = !VideoRendering && m_DemoPlayerState == DEMOPLAYER_NONE && !Ui()->IsPopupOpen();
	if(ShowCutControls)
	{
		const auto CutControls = qm_demo_ui::CutControls(CutBar, ButtonbarHeight);
		const auto DoCutMarkerButton = [&](CButtonContainer *pButtonContainer, EQmIcon Icon, const char *pFallbackIcon, int Tick, const CUIRect &Rect) {
			const int Result = DoButton_Menu(pButtonContainer, nullptr, CutControlsEnabled ? 0 : -1, &Rect, BUTTONFLAG_LEFT | BUTTONFLAG_RIGHT, nullptr, IGraphics::CORNER_ALL, qm_demo_ui::CONTROL_RADIUS, 0.0f, ui_token::replay::CONTROL_FILL);
			CUIRect Label, IconRect;
			Rect.Margin(3.0f, &Label);
			Label.VSplitLeft(16.0f, &IconRect, &Label);
			Label.VSplitLeft(4.0f, nullptr, &Label);
			char aTime[32];
			if(Tick >= 0)
				str_time(qm_demo_cut::ToCentiseconds((int64_t)Tick - pInfo->m_FirstTick, Client()->GameTickSpeed()), TIME_HOURS_CENTISECS, aTime, sizeof(aTime));
			else
				str_copy(aTime, "--:--.--");
			TextRender()->TextColor(TextRender()->DefaultTextColor().WithMultipliedAlpha(CutControlsEnabled ? 1.0f : 0.5f));
			Ui()->DoLabel_QmIcon(&IconRect, Icon, pFallbackIcon, 12.0f, TEXTALIGN_MC);
			Ui()->DoLabel(&Label, aTime, 11.0f, TEXTALIGN_MC, {.m_MaxWidth = Label.w, .m_EllipsisAtEnd = true});
			TextRender()->TextColor(TextRender()->DefaultTextColor());
			return CutControlsEnabled ? Result : 0;
		};

		// slice begin button
		Button = CutControls.m_Start;
		static CButtonContainer s_SliceBeginButton;
		const int SliceBeginButtonResult = DoCutMarkerButton(&s_SliceBeginButton, EQmIcon::RIGHT_FROM_BRACKET, FONT_ICON_RIGHT_FROM_BRACKET, g_Config.m_ClDemoSliceBegin, Button);
		if(SliceBeginButtonResult == 1)
		{
			m_DemoCutPreview.Reset();
			g_Config.m_ClDemoSliceBegin = pInfo->m_CurrentTick;
			if(CurrentTick > (g_Config.m_ClDemoSliceEnd - pInfo->m_FirstTick))
				g_Config.m_ClDemoSliceEnd = -1;
		}
		else if(SliceBeginButtonResult == 2)
		{
			m_DemoCutPreview.Reset();
			g_Config.m_ClDemoSliceBegin = -1;
		}
		GameClient()->m_Tooltips.DoToolTip(&s_SliceBeginButton, &Button, Localize("Mark the beginning of a cut (right click to reset)"));

		// slice end button
		Button = CutControls.m_End;
		static CButtonContainer s_SliceEndButton;
		const int SliceEndButtonResult = DoCutMarkerButton(&s_SliceEndButton, EQmIcon::RIGHT_TO_BRACKET, FONT_ICON_RIGHT_TO_BRACKET, g_Config.m_ClDemoSliceEnd, Button);
		if(SliceEndButtonResult == 1)
		{
			m_DemoCutPreview.Reset();
			g_Config.m_ClDemoSliceEnd = pInfo->m_CurrentTick;
			if(CurrentTick < (g_Config.m_ClDemoSliceBegin - pInfo->m_FirstTick))
				g_Config.m_ClDemoSliceBegin = -1;
		}
		else if(SliceEndButtonResult == 2)
		{
			m_DemoCutPreview.Reset();
			g_Config.m_ClDemoSliceEnd = -1;
		}
		GameClient()->m_Tooltips.DoToolTip(&s_SliceEndButton, &Button, Localize("Mark the end of a cut (right click to reset)"));

		// add slice button
		Button = CutControls.m_Add;
		static CButtonContainer s_SliceAddButton;
		static CUi::SMessagePopupContext s_SliceAddMessagePopupContext;
		if(Ui()->DoButton_QmIcon(&s_SliceAddButton, EQmIcon::PLUS, FONT_ICON_PLUS, 0, &Button, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, CutControlsEnabled) && CutControlsEnabled)
		{
			if(!AddPendingSlice())
			{
				s_SliceAddMessagePopupContext.ErrorColor();
				str_copy(s_SliceAddMessagePopupContext.m_aMessage, Localize("Current cut is invalid or already added"));
				Ui()->ShowPopupMessage(Button.x, Button.y + Button.h + 5.0f, &s_SliceAddMessagePopupContext);
			}
		}
		GameClient()->m_Tooltips.DoToolTip(&s_SliceAddButton, &Button, Localize("Add current cut to the export list"));

		// clear slices button
		Button = CutControls.m_Clear;
		static CButtonContainer s_SliceClearButton;
		const int SliceClearButtonResult = Ui()->DoButton_QmIcon(&s_SliceClearButton, EQmIcon::TRASH, FONT_ICON_TRASH, 0, &Button, BUTTONFLAG_LEFT | BUTTONFLAG_RIGHT, IGraphics::CORNER_ALL, CutControlsEnabled);
		if(CutControlsEnabled && SliceClearButtonResult == 1)
		{
			m_DemoCutPreview.Reset();
			if(g_Config.m_ClDemoSliceBegin == -1 && g_Config.m_ClDemoSliceEnd == -1)
			{
				m_vDemoCutSegments.clear();
			}
			else
			{
				g_Config.m_ClDemoSliceBegin = -1;
				g_Config.m_ClDemoSliceEnd = -1;
			}
		}
		else if(CutControlsEnabled && SliceClearButtonResult == 2)
		{
			m_DemoCutPreview.Reset();
			m_vDemoCutSegments.clear();
		}
		GameClient()->m_Tooltips.DoToolTip(&s_SliceClearButton, &Button, Localize("Clear current cut (right click to clear all cuts)"));

		Button = CutControls.m_Preview;
		const SDemoCutSegment PendingCut = NormalizePendingSlice();
		const bool PreviewEnabled = CutControlsEnabled &&
					    ((PendingCut.m_StartTick >= 0 && PendingCut.m_StartTick < PendingCut.m_EndTick) || m_DemoCutPreview.IsActive());
		static CButtonContainer s_CutPreviewButton;
		// 预览/停止同位置双态：复用 PLAY_STOP 帧条（与好友跟随同资产），点击或快捷键 P
		// 切换时弹簧推进；预览自然结束 Reset() 引起的状态回落也由轨道自动收敛。
		IUiContext CutPreviewCtx = ui_widget::ControlContext(Ui());
		ui_widget::SIconSwapBinding CutPreviewIcon = ui_widget::ResolveIconSwapBinding(
			CutPreviewCtx, EQmIconSwapPair::PLAY_STOP,
			EQmIcon::PLAY, FONT_ICON_PLAY,
			EQmIcon::STOP, FONT_ICON_STOP,
			m_DemoCutPreview.IsActive() ? 1.0f : 0.0f, str_quickhash("demo-cut-preview"), &s_CutPreviewButton, 0.24f, true);
		ui_widget::SIconButtonIconDraw CutPreviewDraw{&ui_widget::DrawIconSwapBinding, &CutPreviewIcon};
		if(Ui()->DoButton_QmIcon(&s_CutPreviewButton, EQmIcon::COUNT, nullptr, 0, &Button, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, PreviewEnabled, std::nullopt, false, &CutPreviewDraw) &&
			PreviewEnabled)
			PreviewCut();
		GameClient()->m_Tooltips.DoToolTip(&s_CutPreviewButton, &Button, m_DemoCutPreview.IsActive() ? Localize("Stop preview (P)") : Localize("Preview cut (P)"));

		// slice save button
		const bool SliceEnabled = CutControlsEnabled;
		Button = CutControls.m_Export;
		static CButtonContainer s_SliceSaveButton;
		if(Ui()->DoButton_QmIcon(&s_SliceSaveButton, EQmIcon::ARROW_UP_RIGHT_FROM_SQUARE, FONT_ICON_ARROW_UP_RIGHT_FROM_SQUARE, 0, &Button, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, SliceEnabled, ReplayAccent) && SliceEnabled)
		{
			m_DemoCutPreview.Reset();
			char aDemoName[IO_MAX_PATH_LENGTH];
			PlaybackPlayer()->GetDemoName(aDemoName, sizeof(aDemoName));
			m_DemoSliceInput.Set(aDemoName);
			Ui()->SetActiveItem(&m_DemoSliceInput);
			m_DemoPlayerState = DEMOPLAYER_SLICE_SAVE;
		}
		GameClient()->m_Tooltips.DoToolTip(&s_SliceSaveButton, &Button, Localize("Export cut as a separate demo"));
	}

	// close button
	NameBar.VSplitRight(NameBarHeight, &NameBar, &Button);
	static CButtonContainer s_ExitButton;
	if(Ui()->DoButton_QmIcon(&s_ExitButton, EQmIcon::CLOSE, FONT_ICON_XMARK, 0, &Button, BUTTONFLAG_LEFT) || (ShortcutPressed(KEY_C) && ShortcutsActive))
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

	// 仅隐藏控制卡、不结束查看模式；Esc 再次呼出。
	if(OnlineReplay)
	{
		NameBar.VSplitRight(Margins, &NameBar, nullptr);
		NameBar.VSplitRight(NameBarHeight, &NameBar, &Button);
		static CButtonContainer s_HideHudButton;
		if(Ui()->DoButton_QmIcon(&s_HideHudButton, EQmIcon::EYE_OFF, FONT_ICON_EYE_SLASH, 0, &Button, BUTTONFLAG_LEFT))
			GameClient()->m_Spectator.CloseReplayPanel();
		GameClient()->m_Tooltips.DoToolTip(&s_HideHudButton, &Button, Localize("Hide HUD"));
	}

	// toggle keyboard shortcuts button
	NameBar.VSplitRight(Margins, &NameBar, nullptr);
	NameBar.VSplitRight(NameBarHeight, &NameBar, &Button);
	static CButtonContainer s_KeyboardShortcutsButton;
	const bool KeyboardShortcutsEnabled = g_Config.m_ClDemoKeyboardShortcuts != 0;
	{
		CUiScopedControlAlphaScale ShortcutStateAlpha(Ui(), KeyboardShortcutsEnabled ? 1.0f : ui_token::color::TEXT_DISABLED.a);
		if(Ui()->DoButton_QmIcon(&s_KeyboardShortcutsButton, EQmIcon::KEYBOARD, FONT_ICON_KEYBOARD, 0, &Button, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, true, std::nullopt, true))
		{
			g_Config.m_ClDemoKeyboardShortcuts ^= 1;
		}
	}
	GameClient()->m_Tooltips.DoToolTip(&s_KeyboardShortcutsButton, &Button, Localize("Toggle keyboard shortcuts"));

	// auto camera button (only available when it is possible to use)
	if(!OnlineReplay && GameClient()->m_Camera.CanUseAutoSpecCamera())
	{
		NameBar.VSplitRight(Margins, &NameBar, nullptr);
		NameBar.VSplitRight(NameBarHeight, &NameBar, &Button);
		static CButtonContainer s_AutoCameraButton;
		if(Ui()->DoButton_QmIcon(&s_AutoCameraButton, EQmIcon::CAMERA, FONT_ICON_CAMERA, 0, &Button, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, true, std::nullopt, !GameClient()->m_Camera.m_AutoSpecCamera))
		{
			GameClient()->m_Camera.m_AutoSpecCamera = !GameClient()->m_Camera.m_AutoSpecCamera;
		}
		GameClient()->m_Tooltips.DoToolTip(&s_AutoCameraButton, &Button, Localize("Toggle auto camera"));
	}

	NameBar.VSplitRight(Margins, &NameBar, nullptr);
	NameBar.VSplitRight(qm_demo_ui::DEMO_DISPLAY_BUTTON_WIDTH, &NameBar, &Button);
	if(DoButton_Menu(&m_DemoDisplayButton, Localize("Demo display"), CutControlsEnabled ? static_cast<int>(DisplayExpanded) : -1, &Button, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, qm_demo_ui::CONTROL_RADIUS, 0.0f, DisplayExpanded ? ReplayAccent : ui_token::color::SURFACE_HIGHLIGHT, nullptr, qm_demo_ui::CONTROL_FONT_SIZE) && CutControlsEnabled)
	{
		m_DemoDisplayExpanded = !DisplayExpanded;
		if(m_DemoDisplayExpanded && !OnlineReplay)
			GameClient()->m_DemoCamera.SetPanelOpen(false);
	}
	NameBar.VSplitRight(8.0f, &NameBar, nullptr);
	if(DisplayExpandProgress > 0.001f && m_DemoPlayerState == DEMOPLAYER_NONE && m_Popup == POPUP_NONE)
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
				DisplayBar.y - qm_demo_ui::DISPLAY_HEIGHT * (1.0f - DisplayExpandProgress),
				DisplayBar.w,
				qm_demo_ui::DISPLAY_HEIGHT};
			Ui()->ClipEnable(&DisplayBar);
			RenderDemoDisplaySettings(FullDisplay, false);
			Ui()->ClipDisable();
		}
	}

	if(!OnlineReplay)
	{
		NameBar.VSplitRight(qm_demo_ui::CAMERA_BUTTON_WIDTH, &NameBar, &Button);
		if(DoButton_Menu(&m_DemoCameraButton, Localize("Camera path"), CutControlsEnabled ? static_cast<int>(CameraExpanded) : -1, &Button, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, qm_demo_ui::CONTROL_RADIUS, 0.0f, CameraExpanded ? ReplayAccent : ui_token::color::SURFACE_HIGHLIGHT, nullptr, qm_demo_ui::CONTROL_FONT_SIZE) && CutControlsEnabled)
		{
			GameClient()->m_DemoCamera.SetPanelOpen(!CameraExpanded);
			if(!CameraExpanded)
				m_DemoDisplayExpanded = false;
		}
		NameBar.VSplitRight(8.0f, &NameBar, nullptr);
		if(CameraExpanded && m_DemoPlayerState == DEMOPLAYER_NONE && m_Popup == POPUP_NONE)
			RenderDemoCameraPanel(CameraBar, CutControlsEnabled);
	}

	// demo name
	char aDemoName[IO_MAX_PATH_LENGTH];
	PlaybackPlayer()->GetDemoName(aDemoName, sizeof(aDemoName));
	char aBuf[IO_MAX_PATH_LENGTH + 128];
	str_format(aBuf, sizeof(aBuf), Localize("Demofile: %s"), aDemoName);
	SLabelProperties Props;
	Props.m_MaxWidth = NameBar.w;
	Props.m_EllipsisAtEnd = true;
	Props.m_EnableWidthCheck = false;
	Ui()->DoLabel(&NameBar, aBuf, qm_demo_ui::NAME_LABEL_FONT_SIZE, TEXTALIGN_ML, Props);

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

	// 导出弹窗独立采样背景，不继承播放器控件的模糊抑制。
	DemoControlsBlurSuppression.reset();
	SlicePopupInputSuppression.reset();
	// render popups
	if(m_DemoPlayerState != DEMOPLAYER_NONE)
	{
		// prevent element under the active popup from being activated
		Ui()->SetHotItem(nullptr);
	}
	if(m_DemoPlayerState == DEMOPLAYER_SLICE_SAVE)
	{
		RenderDemoPlayerSliceSavePopup(MainView);
	}
}

void CMenus::ClearDemoCutOverwriteConfirmation()
{
	if(m_PendingDemoCutTarget.m_Path.empty())
		return;
	Ui()->ClosePopupMenu(&m_DemoCutOverwriteConfirm);
	m_DemoCutOverwriteConfirm.Reset();
	m_PendingDemoCutTarget = {};
}

void CMenus::RenderDemoPlayerSliceSavePopup(CUIRect MainView)
{
	const IDemoPlayer::CInfo *pInfo = PlaybackPlayer()->BaseInfo();

	const bool DisplayExpanded = m_DemoExportDisplayExpanded;
	float DisplayExpandProgress = DisplayExpanded ? 1.0f : 0.0f;
	if(g_Config.m_QmUiMotionLevel > 0)
	{
		CUiV2AnimationRuntime *pAnimRuntime = &GameClient()->UiRuntimeV2()->AnimRuntime();
		const uint64_t AnimKey = str_quickhash("demo-export-display-expand");
		if(Ui()->AnimationsBlocked())
			DisplayExpandProgress = pAnimRuntime->GetValue(AnimKey, EUiAnimProperty::SCALE, DisplayExpandProgress);
		else
			DisplayExpandProgress = ResolveUiAnimSpringValue(*pAnimRuntime, AnimKey, EUiAnimProperty::SCALE, DisplayExpandProgress, ui_token::motion::CARD_LAYOUT_SPRING, 2);
		DisplayExpandProgress = std::clamp(DisplayExpandProgress, 0.0f, 1.0f);
	}
	const float DisplayPanelHeight = (qm_demo_ui::DISPLAY_HEIGHT + 4.0f) * DisplayExpandProgress;
	const float ContentHeight = qm_demo_ui::SliceContentHeight((int)m_vDemoCutSegments.size(), DisplayExpandProgress);
	const CUIRect PopupBounds = qm_demo_ui::PopupRect(MainView, ContentHeight + qm_demo_ui::SLICE_POPUP_CHROME_HEIGHT);
	CUIRect Box = PopupBounds;

	// background
	Box.Draw(ui_token::replay::POPUP_BACKDROP, IGraphics::CORNER_ALL, qm_demo_ui::POPUP_RADIUS);
	// 自定义弹窗不会自动进入 CUi 的 popup 列表：把弹窗和整屏都登记成菜单命中区，
	// 避免点弹窗外沿被当成「点菜单外」触发整页收起动画；外部点击只关弹窗，见函数末尾。
	AddMenuHitRegion(PopupBounds);
	AddMenuHitRegion(*Ui()->Screen());
	Box.Margin(24.0f, &Box);

	// title
	CUIRect Title;
	Box.HSplitTop(24.0f, &Title, &Box);
	Box.HSplitTop(20.0f, nullptr, &Box);
	Ui()->DoLabel(&Title, Localize("Export demo cut"), ui_token::font::TITLE, TEXTALIGN_MC);

	CUIRect ButtonBar, AbortButton, OkButton;
	Box.HSplitBottom(24.0f, &Box, &ButtonBar);
	Box.HSplitBottom(qm_demo_ui::SLICE_POPUP_BUTTON_GAP, &Box, nullptr);
	static CScrollRegion s_ContentScroll;
	vec2 ScrollOffset;
	// 高度动画每帧都会改变视口与内容高度；先同步当前内容高度，
	// 避免 Begin 用上一帧的更大高度画出没有滑块的瞬态滚动条轨道。
	s_ContentScroll.SetContentHeightForNextFrame(ContentHeight);
	s_ContentScroll.Begin(&Box, &ScrollOffset);
	Box.y += ScrollOffset.y;
	Box.h = ContentHeight;
	s_ContentScroll.AddRect(Box);

	// slice times
	CUIRect SliceTimesBar, SliceInterval, SliceLength;
	Box.HSplitTop(24.0f, &SliceTimesBar, &Box);
	SliceTimesBar.VSplitMid(&SliceInterval, &SliceLength, 40.0f);
	Box.HSplitTop(20.0f, nullptr, &Box);

	std::vector<SDemoCutSegment> vExportSegments = m_vDemoCutSegments;
	if(vExportSegments.empty() && (g_Config.m_ClDemoSliceBegin != -1 || g_Config.m_ClDemoSliceEnd != -1))
	{
		SDemoCutSegment Range;
		if(qm_demo_cut::ResolveRange(g_Config.m_ClDemoSliceBegin, g_Config.m_ClDemoSliceEnd, pInfo->m_FirstTick, pInfo->m_LastTick, Range))
			vExportSegments.push_back(Range);
	}
	std::sort(vExportSegments.begin(), vExportSegments.end(), [](const SDemoCutSegment &Left, const SDemoCutSegment &Right) {
		if(Left.m_StartTick != Right.m_StartTick)
			return Left.m_StartTick < Right.m_StartTick;
		return Left.m_EndTick < Right.m_EndTick;
	});
	int64_t TotalCutTicks = 0;
	for(const auto &Segment : vExportSegments)
	{
		TotalCutTicks += maximum(0, Segment.m_EndTick - Segment.m_StartTick + 1);
	}
	char aSliceLength[32];
	str_time(qm_demo_cut::ToCentiseconds(maximum<int64_t>(0, TotalCutTicks - 1), Client()->GameTickSpeed()), TIME_HOURS_CENTISECS, aSliceLength, sizeof(aSliceLength));
	char aBuf[256];
	if(vExportSegments.size() > 1)
	{
		str_format(aBuf, sizeof(aBuf), "%s: %d", Localize("Cut segments"), (int)vExportSegments.size());
	}
	else
	{
		const int64_t RealSliceBegin = vExportSegments.empty() ? 0 : vExportSegments[0].m_StartTick - pInfo->m_FirstTick;
		const int64_t RealSliceEnd = vExportSegments.empty() ? 0 : vExportSegments[0].m_EndTick - pInfo->m_FirstTick;
		char aSliceBegin[32];
		str_time(qm_demo_cut::ToCentiseconds(RealSliceBegin, Client()->GameTickSpeed()), TIME_HOURS_CENTISECS, aSliceBegin, sizeof(aSliceBegin));
		char aSliceEnd[32];
		str_time(qm_demo_cut::ToCentiseconds(RealSliceEnd, Client()->GameTickSpeed()), TIME_HOURS_CENTISECS, aSliceEnd, sizeof(aSliceEnd));
		str_format(aBuf, sizeof(aBuf), "%s: %s – %s", Localize("Cut interval"), aSliceBegin, aSliceEnd);
	}
	Ui()->DoLabel(&SliceInterval, aBuf, ui_token::font::HEADLINE, TEXTALIGN_ML);
	str_format(aBuf, sizeof(aBuf), "%s: %s", Localize("Cut length"), aSliceLength);
	Ui()->DoLabel(&SliceLength, aBuf, ui_token::font::HEADLINE, TEXTALIGN_ML);

	if(!m_vDemoCutSegments.empty())
	{
		CUIRect SegmentsHeader, SegmentsList;
		const float RemainingControlsHeight = 110.0f + DisplayPanelHeight;
		constexpr float SegmentsHeaderHeight = 20.0f;
		constexpr float SegmentRowHeight = 20.0f;
		constexpr float MoreSegmentsHeight = 16.0f;
		constexpr float SegmentSpacing = 10.0f;
		const int DesiredVisibleSegments = minimum<int>((int)m_vDemoCutSegments.size(), 4);
		const float DesiredSegmentsHeight = SegmentsHeaderHeight + DesiredVisibleSegments * SegmentRowHeight +
						    ((int)m_vDemoCutSegments.size() > DesiredVisibleSegments ? MoreSegmentsHeight : 0.0f) + SegmentSpacing;
		const float SegmentsAreaHeight = std::clamp(Box.h - RemainingControlsHeight, 0.0f, DesiredSegmentsHeight);
		CUIRect SegmentsArea;
		Box.HSplitTop(SegmentsAreaHeight, &SegmentsArea, &Box);
		SegmentsArea.HSplitTop(std::min(SegmentsHeaderHeight, SegmentsArea.h), &SegmentsHeader, &SegmentsArea);
		str_format(aBuf, sizeof(aBuf), "%s: %d", Localize("Cut segments"), (int)m_vDemoCutSegments.size());
		Ui()->DoLabel(&SegmentsHeader, aBuf, ui_token::font::BODY, TEXTALIGN_ML);

		const int NumVisibleSegments = QmUiVisibleRows(SegmentsArea.h, 0.0f, SegmentRowHeight, (int)m_vDemoCutSegments.size(), 4);
		SegmentsArea.HSplitTop(NumVisibleSegments * SegmentRowHeight, &SegmentsList, &SegmentsArea);
		if(NumVisibleSegments > 0)
		{
			static CListBox s_CutSegmentsList;
			static std::vector<CButtonContainer> s_vDeleteButtons;
			static std::vector<CButtonContainer> s_vPreviewButtons;
			s_vDeleteButtons.resize(m_vDemoCutSegments.size());
			s_vPreviewButtons.resize(m_vDemoCutSegments.size());
			int DeleteIndex = -1;
			int PreviewIndex = -1;
			s_CutSegmentsList.SetActive(!Ui()->IsPopupOpen() && !m_DemoSliceInput.IsActive());
			s_CutSegmentsList.DoStart(SegmentRowHeight, (int)m_vDemoCutSegments.size(), 1, 3, -1, &SegmentsList, false);
			for(size_t SegmentIndex = 0; SegmentIndex < m_vDemoCutSegments.size(); ++SegmentIndex)
			{
				const SDemoCutSegment &Segment = m_vDemoCutSegments[SegmentIndex];
				const CListboxItem Item = s_CutSegmentsList.DoNextItem(&Segment);
				if(!Item.m_Visible)
					continue;
				CUIRect SegmentLabel, DeleteButton, PreviewButton;
				Item.m_Rect.VSplitRight(SegmentRowHeight, &SegmentLabel, &DeleteButton);
				SegmentLabel.VSplitRight(SegmentRowHeight, &SegmentLabel, &PreviewButton);
				char aSliceBegin[32], aSliceEnd[32];
				str_time(qm_demo_cut::ToCentiseconds((int64_t)Segment.m_StartTick - pInfo->m_FirstTick, Client()->GameTickSpeed()), TIME_HOURS_CENTISECS, aSliceBegin, sizeof(aSliceBegin));
				str_time(qm_demo_cut::ToCentiseconds((int64_t)Segment.m_EndTick - pInfo->m_FirstTick, Client()->GameTickSpeed()), TIME_HOURS_CENTISECS, aSliceEnd, sizeof(aSliceEnd));
				str_format(aBuf, sizeof(aBuf), "#%d  %s – %s", (int)SegmentIndex + 1, aSliceBegin, aSliceEnd);
				Ui()->DoLabel(&SegmentLabel, aBuf, ui_token::font::BODY, TEXTALIGN_ML, {.m_MaxWidth = SegmentLabel.w});
				if(Ui()->DoButton_QmIcon(&s_vDeleteButtons[SegmentIndex], EQmIcon::CLOSE, FONT_ICON_XMARK, 0, &DeleteButton, BUTTONFLAG_LEFT))
					DeleteIndex = (int)SegmentIndex;
				if(Ui()->DoButton_QmIcon(&s_vPreviewButtons[SegmentIndex], EQmIcon::PLAY, FONT_ICON_PLAY, 0, &PreviewButton, BUTTONFLAG_LEFT))
					PreviewIndex = (int)SegmentIndex;
				GameClient()->m_Tooltips.DoToolTip(&s_vPreviewButtons[SegmentIndex], &PreviewButton, Localize("Preview"));
			}
			s_CutSegmentsList.DoEnd();
			if(DeleteIndex >= 0)
			{
				m_vDemoCutSegments.erase(m_vDemoCutSegments.begin() + DeleteIndex);
				Ui()->SetActiveItem(nullptr);
				s_ContentScroll.End();
				return;
			}
			if(PreviewIndex >= 0)
			{
				const SDemoCutSegment Segment = m_vDemoCutSegments[PreviewIndex];
				g_Config.m_ClDemoSliceBegin = Segment.m_StartTick;
				g_Config.m_ClDemoSliceEnd = Segment.m_EndTick;
				HandleDemoSeeking(-1.0f, 0.0f, Segment.m_StartTick);
				if(PlaybackPlayer()->IsPlaying() && m_DemoCutPreview.Start(Segment))
					PlaybackPlayer()->Unpause();
				m_DemoPlayerState = DEMOPLAYER_NONE;
				Ui()->SetActiveItem(nullptr);
				s_ContentScroll.End();
				return;
			}
		}

		if((int)m_vDemoCutSegments.size() > NumVisibleSegments && SegmentsArea.h >= MoreSegmentsHeight)
		{
			CUIRect MoreSegments;
			SegmentsArea.HSplitTop(MoreSegmentsHeight, &MoreSegments, &SegmentsArea);
			str_format(aBuf, sizeof(aBuf), Localize("%d more cut segments"), (int)m_vDemoCutSegments.size() - NumVisibleSegments);
			Ui()->DoLabel(&MoreSegments, aBuf, ui_token::font::SMALL, TEXTALIGN_ML);
		}
	}

	IUiContext DemoSliceTextInputCtx;
	DemoSliceTextInputCtx.m_pUi = Ui();
	DemoSliceTextInputCtx.m_pAnim = &GameClient()->UiRuntimeV2()->AnimRuntime();
	DemoSliceTextInputCtx.m_pTree = &GameClient()->UiRuntimeV2()->Tree();
	DemoSliceTextInputCtx.m_ScopeHash = MakeUiScopeHash("demo_slice_text_input");
	DemoSliceTextInputCtx.m_FrameDt = GameClient()->UiRuntimeV2()->FrameDt();

	// file name
	CUIRect NameLabel, NameBox;
	Box.HSplitTop(24.0f, &NameLabel, &Box);
	Box.HSplitTop(20.0f, nullptr, &Box);
	NameLabel.VSplitLeft(150.0f, &NameLabel, &NameBox);
	NameBox.VSplitLeft(20.0f, nullptr, &NameBox);
	Ui()->DoLabel(&NameLabel, Localize("New name:"), ui_token::font::HEADLINE, TEXTALIGN_ML);
	ui_widget::SInputFieldOptions SliceNameInputOptions;
	SliceNameInputOptions.m_pPlaceholder = Localize("New name");
	SliceNameInputOptions.m_FontSize = 12.0f;
	ui_widget::InputField(DemoSliceTextInputCtx, &m_DemoSliceInput, NameBox, SliceNameInputOptions);

	// remove chat checkbox
	static int s_RemoveChat = 0;

	CUIRect CheckBoxBar, RemoveChatCheckBox, RenderCutCheckBox;
	Box.HSplitTop(24.0f, &CheckBoxBar, &Box);
	Box.HSplitTop(20.0f, nullptr, &Box);
	CheckBoxBar.VSplitMid(&RemoveChatCheckBox, &RenderCutCheckBox, 40.0f);
	// 开关行按设置卡的正文行高收敛到 20，轨道才能与设置卡同为约 33×20；
	// 行槽本身仍保留 24 的呼吸高度。
	RemoveChatCheckBox.HMargin(2.0f, &RemoveChatCheckBox);
	RenderCutCheckBox.HMargin(2.0f, &RenderCutCheckBox);
	if(DoButton_CheckBox(&s_RemoveChat, Localize("Remove chat"), s_RemoveChat, &RemoveChatCheckBox))
	{
		s_RemoveChat ^= 1;
	}
#if defined(CONF_VIDEORECORDER)
	static int s_RenderCut = 0;
	if(GameClient()->ReplaySessionStatus().ViewMode())
	{
		const ColorRGBA PreviousColor = TextRender()->GetTextColor();
		TextRender()->TextColor(PreviousColor.WithMultipliedAlpha(0.4f));
		DoButton_CheckBox_Common(&s_RenderCut, Localize("Render cut to video"), "-", &RenderCutCheckBox, BUTTONFLAG_LEFT, false);
		TextRender()->TextColor(PreviousColor);
		GameClient()->m_Tooltips.DoToolTip(&s_RenderCut, &RenderCutCheckBox, Localize("Video rendering is unavailable during online replay."));
	}
	else if(DoButton_CheckBox(&s_RenderCut, Localize("Render cut to video"), s_RenderCut, &RenderCutCheckBox))
	{
		s_RenderCut ^= 1;
	}
#endif

	// 回放/导出显示选项：折叠开关常驻，展开后显示三组段选与两个开关。
	CUIRect DisplayOptions;
	Box.HSplitTop(22.0f, &DisplayOptions, &Box);
	RenderDemoDisplayToggle(DisplayOptions, m_DemoExportDisplayExpanded, m_DemoExportDisplayButton);
	if(DisplayExpandProgress > 0.001f)
	{
		Box.HSplitTop(4.0f * DisplayExpandProgress, nullptr, &Box);
		Box.HSplitTop(qm_demo_ui::DISPLAY_HEIGHT * DisplayExpandProgress, &DisplayOptions, &Box);
		if(DisplayExpandProgress >= 0.999f)
		{
			RenderDemoDisplaySettings(DisplayOptions, !Ui()->IsPopupOpen());
		}
		else
		{
			// 内容按完整高度排版，再由当前展开高度裁剪；高度轨道推进时
			// 内容随底边一起滑出，不会因为逐帧压缩布局而抖动。
			const CUIRect FullDisplay{
				DisplayOptions.x,
				DisplayOptions.y - qm_demo_ui::DISPLAY_HEIGHT * (1.0f - DisplayExpandProgress),
				DisplayOptions.w,
				qm_demo_ui::DISPLAY_HEIGHT};
			Ui()->ClipEnable(&DisplayOptions);
			RenderDemoDisplaySettings(FullDisplay, false);
			Ui()->ClipDisable();
		}
	}
	s_ContentScroll.End();

	// buttons
	ButtonBar.VSplitMid(&AbortButton, &OkButton, 40.0f);

	static CButtonContainer s_ButtonAbort;
	const bool AbortPressed = DoButton_Menu(&s_ButtonAbort, Localize("Abort"), 0, &AbortButton);
	static CButtonContainer s_ButtonOk;
	const bool OkPressed = DoButton_Menu(&s_ButtonOk, Localize("Ok"), 0, &OkButton);
	if(Ui()->RenderOnly())
		return;

	if(m_DemoCutOverwriteConfirm.m_Result == CUi::SConfirmPopupContext::UNSET && !Ui()->IsPopupOpen(&m_DemoCutOverwriteConfirm))
		ClearDemoCutOverwriteConfirmation();
	if(!Ui()->IsPopupOpen() && (AbortPressed || Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE)))
	{
		m_DemoPlayerState = DEMOPLAYER_NONE;
		ClearDemoCutOverwriteConfirmation();
		Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER);
		return;
	}

	if(m_DemoCutOverwriteConfirm.m_Result == CUi::SConfirmPopupContext::UNSET && !Ui()->IsPopupOpen() && (OkPressed || Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER)))
	{
		if(str_endswith_nocase(m_DemoSliceInput.GetString(), ".demo"))
		{
			char aNameWithoutExt[IO_MAX_PATH_LENGTH];
			fs_split_file_extension(m_DemoSliceInput.GetString(), aNameWithoutExt, sizeof(aNameWithoutExt));
			m_DemoSliceInput.Set(aNameWithoutExt);
		}

		static CUi::SMessagePopupContext s_MessagePopupContext;
		char aDemoName[IO_MAX_PATH_LENGTH];
		PlaybackPlayer()->GetDemoName(aDemoName, sizeof(aDemoName));
		if(str_comp_nocase(aDemoName, m_DemoSliceInput.GetString()) == 0)
		{
			s_MessagePopupContext.ErrorColor();
			str_copy(s_MessagePopupContext.m_aMessage, Localize("Please use a different filename"));
			Ui()->ShowPopupMessage(Ui()->MouseX(), OkButton.y + OkButton.h + 5.0f, &s_MessagePopupContext);
		}
		else if(!str_valid_filename(m_DemoSliceInput.GetString()))
		{
			s_MessagePopupContext.ErrorColor();
			str_copy(s_MessagePopupContext.m_aMessage, Localize("This name cannot be used for files and folders"));
			Ui()->ShowPopupMessage(Ui()->MouseX(), OkButton.y + OkButton.h + 5.0f, &s_MessagePopupContext);
		}
		else if(vExportSegments.empty())
		{
			s_MessagePopupContext.ErrorColor();
			str_copy(s_MessagePopupContext.m_aMessage, Localize("Please add a valid cut first"));
			Ui()->ShowPopupMessage(Ui()->MouseX(), OkButton.y + OkButton.h + 5.0f, &s_MessagePopupContext);
		}
		else
		{
			SDemoCutTarget Target;
			Target.m_Directory = qmclient::demo_browser::DemoCutOutputDirectory(*Storage(), g_Config, m_aCurrentDemoFolder, DemoBrowserBrowsingScreenshots());
			Target.m_Path = qmclient::media_paths::Join(Target.m_Directory, std::string(m_DemoSliceInput.GetString()) + ".demo");
			if(!qmclient::media_paths::PrepareWrite(Storage(), Target.m_Path))
			{
				s_MessagePopupContext.ErrorColor();
				str_copy(s_MessagePopupContext.m_aMessage, Localize("Failed to save demo"));
				Ui()->ShowPopupMessage(Ui()->MouseX(), OkButton.y + OkButton.h + 5.0f, &s_MessagePopupContext);
				return;
			}
			m_PendingDemoCutTarget = std::move(Target);
			if(Storage()->FileExists(m_PendingDemoCutTarget.m_Path.c_str(), IStorage::TYPE_SAVE_OR_ABSOLUTE))
			{
				m_DemoCutOverwriteConfirm.Reset();
				// 覆盖已存在的 demo 文件是破坏性动作：按钮用 Cancel/OK（不用指代不明的 Yes/No），
				// 确认键走危险色。
				m_DemoCutOverwriteConfirm.DefaultButtons();
				m_DemoCutOverwriteConfirm.m_Tone = CUi::SConfirmPopupContext::ETone::DANGER;
				str_copy(m_DemoCutOverwriteConfirm.m_aMessage, Localize("File already exists, do you want to overwrite it?"));
				Ui()->ShowPopupConfirm(Ui()->MouseX(), OkButton.y + OkButton.h + 5.0f, &m_DemoCutOverwriteConfirm);
			}
			else
			{
				m_DemoCutOverwriteConfirm.m_Result = CUi::SConfirmPopupContext::CONFIRMED;
			}
		}
	}

	if(m_DemoCutOverwriteConfirm.m_Result == CUi::SConfirmPopupContext::CONFIRMED)
	{
		m_DemoCutOverwriteConfirm.Reset();
		const SDemoCutTarget Target = std::exchange(m_PendingDemoCutTarget, {});
		const std::string &Path = Target.m_Path;
		if(!qmclient::media_paths::PrepareWrite(Storage(), Path))
		{
			static CUi::SMessagePopupContext s_PathErrorContext;
			s_PathErrorContext.ErrorColor();
			str_copy(s_PathErrorContext.m_aMessage, Localize("Failed to save demo"));
			Ui()->ShowPopupMessage(Ui()->MouseX(), ButtonBar.y - 5.0f, &s_PathErrorContext);
			return;
		}
		std::vector<SDemoSliceSegment> vDemoSliceSegments;
		vDemoSliceSegments.reserve(vExportSegments.size());
		for(const auto &Segment : vExportSegments)
			vDemoSliceSegments.push_back({Segment.m_StartTick, Segment.m_EndTick});
		static CUi::SMessagePopupContext s_MessagePopupContext;
		const bool Exported = GameClient()->ReplaySessionStatus().ViewMode() ?
					      GameClient()->m_RankGhost.ExportViewCut(Path.c_str(), vDemoSliceSegments, CMenus::DemoFilterChat, &s_RemoveChat) :
					      Client()->DemoSlice(Path.c_str(), vDemoSliceSegments, CMenus::DemoFilterChat, &s_RemoveChat);
		if(!Exported)
		{
			s_MessagePopupContext.ErrorColor();
			str_copy(s_MessagePopupContext.m_aMessage, Localize("Failed to export demo cut"));
			Ui()->ShowPopupMessage(Ui()->MouseX(), ButtonBar.y - 5.0f, &s_MessagePopupContext);
			return;
		}
		if(!GameClient()->ReplaySessionStatus().ViewMode() && !GameClient()->m_DemoCamera.ExportCut(Path.c_str(), vDemoSliceSegments))
		{
			s_MessagePopupContext.ErrorColor();
			str_copy(s_MessagePopupContext.m_aMessage, Localize("Demo cut saved, but its camera path could not be saved"));
			Ui()->ShowPopupMessage(Ui()->MouseX(), ButtonBar.y - 5.0f, &s_MessagePopupContext);
			return;
		}
		const char *pFilename = fs_filename(Path.c_str());
		const bool ShowingCutFolder = !DemoBrowserBrowsingScreenshots() && Target.m_Directory == m_aCurrentDemoFolder;
		if(ShowingCutFolder)
		{
			str_copy(m_aCurrentDemoSelectionName, pFilename);
			DemolistPopulate(false);
		}
		m_vDemoCutSegments.clear();
		m_DemoCutPreview.Reset();
		m_DemoPlayerState = DEMOPLAYER_NONE;
#if defined(CONF_VIDEORECORDER)
		if(s_RenderCut && !GameClient()->ReplaySessionStatus().ViewMode())
		{
			m_HasPendingDemoRenderSource = true;
			str_copy(m_aPendingDemoRenderFolder, Target.m_Directory.c_str());
			str_copy(m_aPendingDemoRenderSelectionName, pFilename);
			m_PendingDemoRenderStorageType = qmclient::media_paths::StorageType(Path.c_str());
			m_Popup = POPUP_RENDER_DEMO;
			m_StartPaused = false;
			char aVideoName[IO_MAX_PATH_LENGTH];
			fs_split_file_extension(pFilename, aVideoName, sizeof(aVideoName));
			m_DemoRenderInput.Set(aVideoName);
			InitDemoRenderInputs();
			Ui()->SetActiveItem(&m_DemoRenderInput);
			if(ShowingCutFolder && m_DemolistStorageType != IStorage::TYPE_ALL && m_DemolistStorageType != m_PendingDemoRenderStorageType)
			{
				m_DemolistStorageType = fs_is_relative_path(Path.c_str()) ? IStorage::TYPE_ALL : IStorage::TYPE_ABSOLUTE;
				DemolistOnUpdate(false);
			}
		}
#endif
	}
	if(m_DemoCutOverwriteConfirm.m_Result == CUi::SConfirmPopupContext::CANCELED)
		ClearDemoCutOverwriteConfirmation();

	// 点击弹窗外只关闭裁剪弹窗，不连带收起整个回放 HUD；整屏命中区已在上方登记，
	// 所以不会再触发菜单关闭动画的那一下卡顿。
	if(!Ui()->IsPopupOpen() && !PopupBounds.Inside(Ui()->MousePos()) &&
		(Ui()->MouseButtonClicked(0) || Ui()->MouseButtonClicked(1)))
	{
		m_DemoPlayerState = DEMOPLAYER_NONE;
		ClearDemoCutOverwriteConfirmation();
		Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER);
	}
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
	AdvanceDemoBrowserMetadata(0, maximum(1, AdaptiveBudget.m_DemoMetadataTokens), "ensure_dates");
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
		First = minimum(maximum(First, 0), (int)m_vpFilteredDemos.size());
		End = minimum(maximum(End, First), (int)m_vpFilteredDemos.size());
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
				(int)m_vDemos.size(), Scanned, Done, VisibleFirst, VisibleEnd, VisibleScanned, VisibleDone, BackgroundScanned, BackgroundDone, maximum(0, (int)m_vDemos.size() - (int)m_DemoHeaderFetchCursor), HeaderBudget, Timer.ElapsedMs(), pTrigger, pSource, g_Config.m_BrDemoSort, g_Config.m_BrDemoFetchInfo);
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
				(int)m_vDemos.size(), Scanned, Done, VisibleFirst, VisibleEnd, VisibleScanned, VisibleDone, BackgroundScanned, BackgroundDone, maximum(0, (int)m_vDemos.size() - (int)m_DemoDateFetchCursor), DateBudget, Timer.ElapsedMs(), pTrigger, pSource, g_Config.m_BrDemoSort, g_Config.m_BrDemoFetchInfo);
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

	const int RangeStart = minimum(StartIndex, EndIndex);
	const int RangeEnd = maximum(StartIndex, EndIndex);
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
	if(m_DemoScreenshotPreviewTexture.IsValid())
		Graphics()->UnloadTexture(&m_DemoScreenshotPreviewTexture);
	m_DemoScreenshotPreviewLoadFailed = false;
	m_aDemoScreenshotPreviewFolder[0] = '\0';
	m_DemoScreenshotPreviewSelection = {};
	m_DemoScreenshotPreviewWidth = 0;
	m_DemoScreenshotPreviewHeight = 0;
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

bool CMenus::LoadDemoScreenshotPreviewTexture(const CDemoItem &Item)
{
	// 右侧预览按文件身份缓存，单击切换截图也必须切换纹理。
	if(!IsDemoScreenshotPreviewItem(Item))
	{
		ResetDemoScreenshotPreview();
		str_copy(m_aDemoScreenshotPreviewFolder, m_aCurrentDemoFolder);
		m_DemoScreenshotPreviewSelection = DemoSelectionEntryFromItem(Item);
	}
	if(m_DemoScreenshotPreviewTexture.IsValid())
		return true;
	if(m_DemoScreenshotPreviewLoadFailed)
		return false;

	CPerfTimer Timer;
	char aPath[IO_MAX_PATH_LENGTH];
	str_format(aPath, sizeof(aPath), "%s/%s", m_aCurrentDemoFolder, Item.m_aFilename);

	CImageInfo Image;
	bool Loaded = false;
	if(str_endswith_nocase(Item.m_aFilename, ".png") != nullptr)
	{
		int PngliteIncompatible = 0;
		Loaded = CImageLoader::LoadPng(Storage()->OpenFile(aPath, IOFLAG_READ, Item.m_StorageType), aPath, Image, PngliteIncompatible);
	}
	else if(str_endswith_nocase(Item.m_aFilename, ".webp") != nullptr)
	{
		Loaded = CImageLoader::LoadWebP(Storage()->OpenFile(aPath, IOFLAG_READ, Item.m_StorageType), aPath, Image);
	}

	if(!Loaded)
	{
		m_DemoScreenshotPreviewLoadFailed = true;
		if(QmPerfEnabled())
		{
			char aPayload[256];
			str_format(aPayload, sizeof(aPayload), "event=demo_browser_preview_load items_total=1 items_scanned=1 items_done=0 remaining=0 budget=1 dur_ms=%.3f trigger=preview source=%s sort=%d fetch_info=%d",
				Timer.ElapsedMs(), DemoBrowserBrowsingScreenshots() ? "screenshots" : "demos", g_Config.m_BrDemoSort, g_Config.m_BrDemoFetchInfo);
			QmPerfLogPayload("perf/interaction", aPayload, Client(), "demo_browser");
		}
		return false;
	}

	m_DemoScreenshotPreviewWidth = (int)Image.m_Width;
	m_DemoScreenshotPreviewHeight = (int)Image.m_Height;
	m_DemoScreenshotPreviewTexture = Graphics()->LoadTextureRawMove(Image, 0, aPath);
	if(!m_DemoScreenshotPreviewTexture.IsValid())
	{
		m_DemoScreenshotPreviewLoadFailed = true;
		m_DemoScreenshotPreviewWidth = 0;
		m_DemoScreenshotPreviewHeight = 0;
		if(QmPerfEnabled())
		{
			char aPayload[256];
			str_format(aPayload, sizeof(aPayload), "event=demo_browser_preview_load items_total=1 items_scanned=1 items_done=0 remaining=0 budget=1 dur_ms=%.3f trigger=preview source=%s sort=%d fetch_info=%d",
				Timer.ElapsedMs(), DemoBrowserBrowsingScreenshots() ? "screenshots" : "demos", g_Config.m_BrDemoSort, g_Config.m_BrDemoFetchInfo);
			QmPerfLogPayload("perf/interaction", aPayload, Client(), "demo_browser");
		}
		return false;
	}
	if(QmPerfEnabled())
	{
		char aPayload[256];
		str_format(aPayload, sizeof(aPayload), "event=demo_browser_preview_load items_total=1 items_scanned=1 items_done=1 remaining=0 budget=1 dur_ms=%.3f trigger=preview source=%s sort=%d fetch_info=%d",
			Timer.ElapsedMs(), DemoBrowserBrowsingScreenshots() ? "screenshots" : "demos", g_Config.m_BrDemoSort, g_Config.m_BrDemoFetchInfo);
		QmPerfLogPayload("perf/interaction", aPayload, Client(), "demo_browser");
	}
	return true;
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

#if defined(CONF_VIDEORECORDER)
	if(!BrowsingScreenshots && !m_DemoRenderInput.IsEmpty())
	{
		if(DemoPlayer()->ErrorMessage()[0] != '\0')
		{
			m_DemoRenderInput.Clear();
		}
		else if(!Client()->VideoExportConcatPending())
		{
			// 分段导出的拼接在后台线程完成：成片写出前不弹"渲染完成"，
			// 否则用户点开目录只能看到尚未写完的文件。失败时给出可读提示而不谎报成功。
			if(Client()->VideoExportConcatFailed())
				GameClient()->Echo(Localize("Failed to save video. See local console for details."));
			else
				m_Popup = POPUP_RENDER_DONE;
			m_DemoRenderInput.Clear();
		}
	}
#endif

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
	const int ListVisibleRows = maximum(1, (int)((maximum(0.0f, ListBox.h) + ui_token::list::ROW_SPACING) / (RowHeight + ui_token::list::ROW_SPACING)));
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
	const int DemoJumpThreshold = maximum(1, VisibleRows * 2);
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
	AdaptiveBudgetInput.m_VisibleWaiting = maximum(0, VisibleRows);
	AdaptiveBudgetInput.m_BackgroundBacklog =
		(m_DemoHeaderFetchComplete ? 0 : maximum(0, (int)m_vDemos.size() - (int)m_DemoHeaderFetchCursor)) +
		(m_DemoDateFetchComplete ? 0 : maximum(0, (int)m_vDemos.size() - (int)m_DemoDateFetchCursor));
	AdaptiveBudgetInput.m_WindowActive = true;
	const SSettingsAdaptiveBudgetOutput AdaptiveBudget = BeginSettingsUiFrameScheduler(EFrameSchedulerConsumer::DemoBrowser, "demo_browser", AdaptiveBudgetInput);
	const bool MetadataBackgroundAllowed = AdaptiveBudget.m_BackgroundTokens > 0 && !AdaptiveBudgetInput.m_ScrollActive && !AdaptiveBudgetInput.m_JumpScrollActive;
	const int DemoHeaderBudget = g_Config.m_BrDemoFetchInfo && !BrowsingScreenshots ?
					     (MetadataBackgroundAllowed ? maximum(1, AdaptiveBudget.m_DemoMetadataTokens / 2) : minimum(AdaptiveBudget.m_DemoMetadataTokens, maximum(0, EndVisibleIndex - FirstVisibleIndex))) :
					     0;
	const int DemoDateBudget = g_Config.m_BrDemoSort == SORT_DATE ?
					   (MetadataBackgroundAllowed ? maximum(1, AdaptiveBudget.m_DemoMetadataTokens) : minimum(AdaptiveBudget.m_DemoMetadataTokens, maximum(0, EndVisibleIndex - FirstVisibleIndex))) :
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
		MenuUiPerf.m_ItemsSkipped = maximum(0, (int)m_vpFilteredDemos.size() - VisibleRows);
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

	const float FontSize = 12.0f;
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
	Ui()->DoLabel(&Header, pHeaderLabel, FontSize + 2.0f, TEXTALIGN_MC);

	if(NumSelected > 1)
	{
		char aBuf[64];
		str_format(aBuf, sizeof(aBuf), Localize("%d items selected"), NumSelected);
		Ui()->DoLabel(&Contents, aBuf, FontSize + 1.0f, TEXTALIGN_ML);
		return;
	}

	if(pItem == nullptr || pItem->m_IsDir)
		return;

	if(BrowsingScreenshots)
	{
		// 截图详情交给独立模块绘制，窄面板内按纵向表单排列，避免本页继续堆叠截图专属控件。
		RenderDemoScreenshotDetails(Contents, *pItem, FontSize);
		return;
	}

	char aBuf[256];
	CUIRect Left, Right;

	Contents.HSplitTop(18.0f, &Left, &Contents);
	Left.VSplitLeft(Contents.w / 2.f + 30.f, &Left, &Right);
	Ui()->DoLabel(&Left, Localize("Created"), FontSize, TEXTALIGN_ML);
	Ui()->DoLabel(&Right, Localize("Size"), FontSize, TEXTALIGN_ML);
	if(!pItem->m_DateLoaded || !pItem->m_DateValid || !str_timestamp_ex_try(pItem->m_Date, aBuf, sizeof(aBuf), FORMAT_SPACE))
		str_copy(aBuf, "-");
	Contents.HSplitTop(18.0f, &Left, &Contents);
	Left.VSplitLeft(Contents.w / 2.f + 30.f, &Left, &Right);
	Ui()->DoLabel(&Left, aBuf, FontSize - 1.0f, TEXTALIGN_ML);
	if(pItem->m_SizeLoaded)
		FormatBrowserFileSize(pItem->m_Size, aBuf, sizeof(aBuf));
	else
		str_copy(aBuf, "-");
	Ui()->DoLabel(&Right, aBuf, FontSize - 1.0f, TEXTALIGN_ML);
	Contents.HSplitTop(4.0f, nullptr, &Contents);

	if(!pItem->IsDemoFile())
		return;

	if(!pItem->m_InfosLoaded)
	{
		Contents.HSplitTop(18.0f, &Left, &Contents);
		Left.VSplitLeft(Contents.w / 2.f + 30.f, &Left, &Right);
		Ui()->DoLabel(&Left, Localize("Loading demo info"), FontSize, TEXTALIGN_ML);
		Ui()->DoLabel(&Right, "-", FontSize, TEXTALIGN_ML);
		return;
	}

	if(!pItem->m_Valid)
		return;

	Contents.HSplitTop(18.0f, &Left, &Contents);
	Left.VSplitLeft(Contents.w / 2.f + 30.f, &Left, &Right);
	Ui()->DoLabel(&Left, Localize("Type"), FontSize, TEXTALIGN_ML);
	Ui()->DoLabel(&Right, Localize("Version"), FontSize, TEXTALIGN_ML);
	Contents.HSplitTop(18.0f, &Left, &Contents);
	Left.VSplitLeft(Contents.w / 2.f + 30.f, &Left, &Right);
	Ui()->DoLabel(&Left, pItem->m_Info.m_aType, FontSize - 1.0f, TEXTALIGN_ML);
	str_format(aBuf, sizeof(aBuf), "%d", pItem->m_Info.m_Version);
	Ui()->DoLabel(&Right, aBuf, FontSize - 1.0f, TEXTALIGN_ML);
	Contents.HSplitTop(4.0f, nullptr, &Contents);

	Contents.HSplitTop(18.0f, &Left, &Contents);
	Left.VSplitLeft(Contents.w / 2.f + 30.f, &Left, &Right);
	Ui()->DoLabel(&Left, Localize("Length"), FontSize, TEXTALIGN_ML);
	Ui()->DoLabel(&Right, Localize("Markers"), FontSize, TEXTALIGN_ML);
	Contents.HSplitTop(18.0f, &Left, &Contents);
	Left.VSplitLeft(Contents.w / 2.f + 30.f, &Left, &Right);
	str_time((int64_t)pItem->Length() * 100, TIME_HOURS, aBuf, sizeof(aBuf));
	Ui()->DoLabel(&Left, aBuf, FontSize - 1.0f, TEXTALIGN_ML);
	str_format(aBuf, sizeof(aBuf), "%d", pItem->NumMarkers());
	Ui()->DoLabel(&Right, aBuf, FontSize - 1.0f, TEXTALIGN_ML);
	Contents.HSplitTop(4.0f, nullptr, &Contents);

	Contents.HSplitTop(18.0f, &Left, &Contents);
	Ui()->DoLabel(&Left, Localize("Netversion"), FontSize, TEXTALIGN_ML);
	Contents.HSplitTop(18.0f, &Left, &Contents);
	Ui()->DoLabel(&Left, pItem->m_Info.m_aNetversion, FontSize - 1.0f, TEXTALIGN_ML);
	Contents.HSplitTop(16.0f, nullptr, &Contents);

	Contents.HSplitTop(18.0f, &Left, &Contents);
	Ui()->DoLabel(&Left, Localize("Map"), FontSize, TEXTALIGN_ML);
	Contents.HSplitTop(18.0f, &Left, &Contents);
	Ui()->DoLabel(&Left, pItem->m_Info.m_aMapName, FontSize - 1.0f, TEXTALIGN_ML);
	Contents.HSplitTop(4.0f, nullptr, &Contents);

	Contents.HSplitTop(18.0f, &Left, &Contents);
	Ui()->DoLabel(&Left, Localize("Map size"), FontSize, TEXTALIGN_ML);
	Contents.HSplitTop(18.0f, &Left, &Contents);
	const float MapSize = pItem->MapSize() / 1024.0f;
	if(MapSize == 0.0f)
		str_copy(aBuf, Localize("map not included", "Demo details"));
	else if(MapSize > 1024)
		str_format(aBuf, sizeof(aBuf), Localize("%.2f MiB"), MapSize / 1024.0f);
	else
		str_format(aBuf, sizeof(aBuf), Localize("%.2f KiB"), MapSize);
	Ui()->DoLabel(&Left, aBuf, FontSize - 1.0f, TEXTALIGN_ML);
	Contents.HSplitTop(4.0f, nullptr, &Contents);

	Contents.HSplitTop(18.0f, &Left, &Contents);
	if(pItem->m_MapInfo.m_Sha256.has_value())
	{
		Ui()->DoLabel(&Left, "SHA256", FontSize, TEXTALIGN_ML);
		Contents.HSplitTop(18.0f, &Left, &Contents);
		char aSha[SHA256_MAXSTRSIZE];
		sha256_str(pItem->m_MapInfo.m_Sha256.value(), aSha, sizeof(aSha));
		SLabelProperties Props;
		Props.m_MaxWidth = Left.w;
		Props.m_EllipsisAtEnd = true;
		Props.m_EnableWidthCheck = false;
		Ui()->DoLabel(&Left, aSha, FontSize - 1.0f, TEXTALIGN_ML, Props);
	}
	else
	{
		Ui()->DoLabel(&Left, "CRC32", FontSize, TEXTALIGN_ML);
		Contents.HSplitTop(18.0f, &Left, &Contents);
		str_format(aBuf, sizeof(aBuf), "%08x", pItem->m_MapInfo.m_Crc);
		Ui()->DoLabel(&Left, aBuf, FontSize - 1.0f, TEXTALIGN_ML);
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
					PopupConfirmPlayDemo();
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

	const float RowHeight = minimum(22.0f, ButtonsView.h);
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
	bool CanRenderDemo =
#if defined(CONF_VIDEORECORDER)
		!BrowsingScreenshots && HasSingleSelection && !pSelectedItem->m_IsDir && pSelectedItem->IsReplayFile();
#else
		false;
#endif
	const bool CanDownloadRankDemo = !BrowsingScreenshots && HasSingleSelection && pSelectedItem->IsDemoFile() && pSelectedItem->m_InfosLoaded && pSelectedItem->m_Valid && pSelectedItem->m_Info.m_aMapName[0] != '\0';
	int NumRightButtons = 0;
	if(NumSelectedDeletable > 0)
		NumRightButtons++;
	if(m_aCurrentDemoFolder[0] != '\0' && HasSingleSelection && IsDemoItemDeletable(*pSelectedItem))
		NumRightButtons++;
	if(HasSingleSelection)
		NumRightButtons++;
	if(BrowsingScreenshots && HasSingleSelection && pSelectedItem != nullptr && !pSelectedItem->m_IsDir &&
		(str_endswith_nocase(pSelectedItem->m_aFilename, ".png") != nullptr || str_endswith_nocase(pSelectedItem->m_aFilename, ".webp") != nullptr))
		NumRightButtons++;
	if(CanRenderDemo)
		NumRightButtons++;
	if(CanDownloadRankDemo)
		NumRightButtons++;

	if(NumRightButtons > 0)
	{
		const float RightGroupWidth = NumRightButtons * ButtonWidth + (NumRightButtons - 1) * TightSpacing;
		MainRow.VSplitRight(RightGroupWidth, &LeftGroup, &RightGroup);
		if(LeftGroup.w > GroupSpacing)
			LeftGroup.VSplitRight(GroupSpacing, &LeftGroup, nullptr);
	}

	// quick search
	{
		CUIRect DemoSearch;
		const float SearchWidth = maximum(220.0f, minimum(LeftGroup.w * 0.48f, 360.0f));
		LeftGroup.VSplitLeft(minimum(SearchWidth, LeftGroup.w), &DemoSearch, &LeftGroup);
		if(LeftGroup.w > TightSpacing)
			LeftGroup.VSplitLeft(TightSpacing, nullptr, &LeftGroup);
		ui_widget::SInputFieldOptions NewUiSearchOptions;
		NewUiSearchOptions.m_Mode = ui_widget::EInputFieldMode::SEARCH;
		NewUiSearchOptions.m_Clearable = true;
		NewUiSearchOptions.m_SearchHotkeyEnabled = !Ui()->IsPopupOpen() && !GameClient()->m_GameConsole.IsActive();
		NewUiSearchOptions.m_FontSize = 13.0f;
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
		const float DirectoryWidth = minimum(maximum(LeftGroup.w, 120.0f), 188.0f);
		LeftGroup.VSplitLeft(minimum(DirectoryWidth, LeftGroup.w), &DemosDirectoryButton, &LeftGroup);
		static CButtonContainer s_DemosDirectoryButton;
		if(DoButton_Menu(&s_DemosDirectoryButton, BrowsingScreenshots ? Localize("Screenshots directory") : Localize("Demos directory"), 0, &DemosDirectoryButton))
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
				else if(GameClient()->CurrentRaceTime() / 60 >= g_Config.m_ClConfirmDisconnectTime && g_Config.m_ClConfirmDisconnectTime >= 0)
				{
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
#if defined(CONF_VIDEORECORDER)
	CanRenderDemo = !BrowsingScreenshots && HasSingleSelection && pSelectedItem != nullptr && !pSelectedItem->m_IsDir && pSelectedItem->IsReplayFile();
#else
	CanRenderDemo = false;
#endif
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
#if defined(CONF_VIDEORECORDER)
		// render demo / pose button
		if(CanRenderDemo)
		{
			CUIRect RenderButton;
			RightGroup.VSplitRight(ButtonWidth, &RightGroup, &RenderButton);
			if(RightGroup.w > TightSpacing)
				RightGroup.VSplitRight(TightSpacing, &RightGroup, nullptr);
			SetIconMode(true);
			static CButtonContainer s_RenderButton;
			if(DoButton_Menu_QmIcon(&s_RenderButton, EQmIcon::VIDEO, FONT_ICON_VIDEO, 0, &RenderButton) || (Input()->KeyPress(KEY_R) && !GameClient()->m_GameConsole.IsActive() && !m_DemoSearchInput.IsActive()))
			{
				SetIconMode(false);
				if(pSelectedItem->IsPoseFile())
				{
					// 渲染与打开共用同一份地图选择：没有地图时先弹窗，选完再渲染。
					char aBaseName[IO_MAX_PATH_LENGTH];
					fs_split_file_extension(pSelectedItem->m_aFilename, aBaseName, sizeof(aBaseName));
					char aPosesPath[IO_MAX_PATH_LENGTH];
					str_format(aPosesPath, sizeof(aPosesPath), "%s/%s", m_aCurrentDemoFolder, pSelectedItem->m_aFilename);
					QmStartPoseAction(aPosesPath, qm_pose_map::EAction::RENDER, aBaseName);
					return;
				}
				m_HasPendingDemoRenderSource = false;
				m_Popup = POPUP_RENDER_DEMO;
				m_StartPaused = false;
				char aNameWithoutExt[IO_MAX_PATH_LENGTH];
				fs_split_file_extension(pSelectedItem->m_aFilename, aNameWithoutExt, sizeof(aNameWithoutExt));
				m_DemoRenderInput.Set(aNameWithoutExt);
				InitDemoRenderInputs();
				Ui()->SetActiveItem(&m_DemoRenderInput);
				return;
			}
			GameClient()->m_Tooltips.DoToolTip(&s_RenderButton, &RenderButton, pSelectedItem->IsPoseFile() ? Localize("Render pose file") : Localize("Render demo"));
			SetIconMode(false);
		}
#endif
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
	GameClient()->m_DemoCamera.PrepareSource(aBuf, pSelectedDemo->m_StorageType);
	const char *pError = Client()->DemoPlayer_Play(aBuf, pSelectedDemo->m_StorageType);
	m_vDemoCutSegments.clear();
	m_DemoCutPreview.Reset();
	g_Config.m_ClDemoSliceBegin = -1;
	g_Config.m_ClDemoSliceEnd = -1;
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
	const float ListHeight = maximum(View.h - FixedAbove - FixedBelow, qm_demo_ui::POSE_MAP_ROW_HEIGHT);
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
	const int VisibleRows = maximum((int)(ListHeight / qm_demo_ui::POSE_MAP_ROW_HEIGHT), 1);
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
