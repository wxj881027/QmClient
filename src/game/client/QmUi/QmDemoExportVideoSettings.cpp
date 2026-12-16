#include <game/client/components/menus.h>

#if defined(CONF_VIDEORECORDER)

#include <engine/client/video_encoder.h>
#include <engine/shared/config.h>

#include <game/client/QmUi/QmCardWikiPanel.h>
#include <game/client/QmUi/QmDemoEncoderChoices.h>
#include <game/client/QmUi/QmWikiDocs.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/components/qmclient/demo_display.h>
#include <game/client/components/qmclient/demo_ui.h>
#include <game/client/components/qmclient/video_preset_labels.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

#include <algorithm>

using namespace FontIcons;

// 渲染回放弹窗中的视频导出分组：分辨率/编码器/容器/画质/导出预设/GOP/名称/范围。
// 所有行共用 20 高控件与 4 间距；分辨率在普通状态只显示下拉框，选“自定义”后
// 左侧展开两个等宽输入框，下拉框移到右侧。
void CMenus::RenderDemoExportSettings(CUIRect View, bool Advanced)
{
	CUiScopedGaussianBlurSuppression BlurSuppression(Ui());
	View.Draw(ui_token::color::SURFACE_HIGHLIGHT, IGraphics::CORNER_ALL, ui_token::radius::BASE);
	View.Margin(qm_demo_ui::RENDER_SECTION_PADDING, &View);

	const auto Metrics = ResolveSettingsContentMetrics(View.w);
	const float FontSize = Metrics.m_BodySize;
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
	Ui()->DoLabel(&TitleRow, Advanced ? Localize("Encoding format") : Localize("Video export"), Metrics.m_HeadlineSize, TEXTALIGN_ML);
	static CButtonContainer s_VideoExportGuideButton;
	if(Ui()->DoButton_QmIcon(&s_VideoExportGuideButton, EQmIcon::INFO, FontIcons::FONT_ICON_INFO, 0, &InfoButton, BUTTONFLAG_LEFT))
		OpenWikiDocumentPopup(SettingsUiContext("qm_demo_export_wiki"), qm_wiki_docs::VideoExport());
	GameClient()->m_Tooltips.DoToolTip(&s_VideoExportGuideButton, &InfoButton, Localize("Open the guide"));
	View.HSplitTop(qm_demo_ui::RENDER_SECTION_TITLE_GAP, nullptr, &View);

	if(!Advanced)
	{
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
			m_DemoRenderContainer.Set(m_DemoExport.m_VideoOptions.m_QmVideoContainer[0] != '\0' ? m_DemoExport.m_VideoOptions.m_QmVideoContainer : "mp4");
		const int CurrentExportPreset = m_DemoRenderPresetSel >= 0 ? m_DemoRenderPresetSel : m_DemoExport.m_VideoOptions.m_QmVideoPreset;
		View.HSplitTop(qm_demo_ui::RENDER_ROW_HEIGHT, &Row, &View);
		const CUIRect ExportPresetRow = Row;
		Row.VSplitLeft(std::min(LabelWidth, Row.w * 0.3f), &Label, &Control);
		Ui()->DoLabel(&Label, Localize("Export preset:"), FontSize, TEXTALIGN_ML, {.m_MaxWidth = std::max(0.0f, Label.w - ui_token::spacing::XS)});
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

		// 分辨率：固定档位下拉；自定义时左侧两个等宽输入框，中间乘号，右侧下拉框。
		View.HSplitTop(qm_demo_ui::RENDER_ROW_HEIGHT, &Row, &View);
		const CUIRect ResolutionRow = Row;
		Row.VSplitLeft(std::min(LabelWidth, Row.w * 0.3f), &Label, &Control);
		Ui()->DoLabel(&Label, Localize("Output resolution"), FontSize, TEXTALIGN_ML, {.m_MaxWidth = std::max(0.0f, Label.w - ui_token::spacing::XS)});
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
		return;
	}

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
	Ui()->DoLabel(&Label, Localize("Encoder:"), FontSize, TEXTALIGN_ML, {.m_MaxWidth = std::max(0.0f, Label.w - ui_token::spacing::XS)});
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
	Ui()->DoLabel(&Label, pQualityLabel, FontSize, TEXTALIGN_ML, {.m_MaxWidth = std::max(0.0f, Label.w - ui_token::spacing::XS)});
	if(FixedQuality)
	{
		CUIRect FixedControl = Control;
		FixedControl.Draw(ui_token::replay::CONTROL_FILL_SUBTLE, IGraphics::CORNER_ALL, ui_token::radius::BASE);
		FixedControl.VMargin(std::min(ui_token::spacing::SM, FixedControl.w * 0.2f), &FixedControl);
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
	const int CurrentPixelFormat = std::clamp(m_DemoRenderPixelFormat >= 0 ? m_DemoRenderPixelFormat : m_DemoExport.m_VideoOptions.m_QmVideoPixelFormat, 0, 3);
	View.HSplitTop(qm_demo_ui::RENDER_ROW_HEIGHT, &Row, &View);
	const CUIRect PixelFormatRow = Row;
	Row.VSplitLeft(std::min(LabelWidth, Row.w * 0.3f), &Label, &Control);
	Ui()->DoLabel(&Label, Localize("Color sampling:"), FontSize, TEXTALIGN_ML, {.m_MaxWidth = std::max(0.0f, Label.w - ui_token::spacing::XS)});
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
	const int EffectiveVideoFsaa = m_DemoRenderFsaa != -2 ? m_DemoRenderFsaa : m_DemoExport.m_VideoOptions.m_QmVideoFsaa;
	for(int i = 0; i < (int)std::size(qm_demo_ui::VIDEO_FSAA_CHOICES); ++i)
	{
		if(qm_demo_ui::VIDEO_FSAA_CHOICES[i] == EffectiveVideoFsaa)
			CurrentVideoFsaa = i;
	}
	View.HSplitTop(qm_demo_ui::RENDER_ROW_HEIGHT, &Row, &View);
	const CUIRect VideoFsaaRow = Row;
	Row.VSplitLeft(std::min(LabelWidth, Row.w * 0.3f), &Label, &Control);
	Ui()->DoLabel(&Label, Localize("Anti-aliasing:"), FontSize, TEXTALIGN_ML, {.m_MaxWidth = std::max(0.0f, Label.w - ui_token::spacing::XS)});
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
	Ui()->DoLabel(&Label, Localize("Container:"), FontSize, TEXTALIGN_ML, {.m_MaxWidth = std::max(0.0f, Label.w - ui_token::spacing::XS)});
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

	// 关键帧间隔：剪辑切点只能落在关键帧上；0 = 编码器默认。
	View.HSplitTop(qm_demo_ui::RENDER_ROW_HEIGHT, &Row, &View);
	const CUIRect GopRow = Row;
	Row.VSplitLeft(std::min(LabelWidth, Row.w * 0.3f), &Label, &Control);
	Ui()->DoLabel(&Label, Localize("Keyframe interval (GOP):"), FontSize, TEXTALIGN_ML, {.m_MaxWidth = std::max(0.0f, Label.w - ui_token::spacing::XS)});
	ui_widget::SInputFieldOptions GopOptions;
	GopOptions.m_pPlaceholder = Localize("0 = auto");
	GopOptions.m_FontSize = FontSize;
	ui_widget::InputField(InputCtx, &m_DemoRenderGop, Control, GopOptions);
	GameClient()->m_Tooltips.DoToolTipForRect(&s_aRowTipIds[5], &GopRow, Localize("Cut points can only land on keyframes. Smaller values add more cut points and larger files; 0 uses the encoder default."), TipWidth);
	View.HSplitTop(qm_demo_ui::RENDER_ROW_GAP, nullptr, &View);
}

// 渲染回放弹窗中的播放选项：纯净渲染开关、三个录制开关、速度与暂停控制。
void CMenus::RenderDemoPlaybackSettings(CUIRect View)
{
	CUiScopedGaussianBlurSuppression BlurSuppression(Ui());
	View.Draw(ui_token::color::SURFACE_HIGHLIGHT, IGraphics::CORNER_ALL, ui_token::radius::BASE);
	View.Margin(qm_demo_ui::RENDER_SECTION_PADDING, &View);

	const auto Metrics = ResolveSettingsContentMetrics(View.w);
	const float FontSize = Metrics.m_BodySize;
	CUIRect Row, Label;
	View.HSplitTop(qm_demo_ui::RENDER_SECTION_TITLE_HEIGHT, &Row, &View);
	Ui()->DoLabel(&Row, Localize("Playback options"), Metrics.m_HeadlineSize, TEXTALIGN_ML);
	View.HSplitTop(qm_demo_ui::RENDER_SECTION_TITLE_GAP, nullptr, &View);

	IUiContext ToggleCtx;
	ToggleCtx.m_pUi = Ui();
	ToggleCtx.m_pAnim = &GameClient()->UiRuntimeV2()->AnimRuntime();
	ToggleCtx.m_pTree = &GameClient()->UiRuntimeV2()->Tree();
	ToggleCtx.m_ScopeHash = MakeUiScopeHash("demo_playback");
	ToggleCtx.m_FrameDt = GameClient()->UiRuntimeV2()->FrameDt();

	static char s_aPlaybackTipIds[6];
	const auto Bindings = qm_demo_display::ConfigBindings(m_DemoExport.m_VideoOptions);
	const auto Toggle = [&](CUIRect Cell, const char *pText, int *pValue, bool InputEnabled = true, bool ForceOff = false) {
		CUIRect Switch;
		Cell.VSplitRight(std::min(38.0f, Cell.w * 0.5f), &Cell, &Switch);
		Switch.HMargin(1.0f, &Switch);
		SLabelProperties LabelProps;
		LabelProps.m_MaxWidth = std::max(0.0f, Cell.w - ui_token::spacing::XS);
		if(ForceOff)
			LabelProps.SetColor(ui_token::color::TEXT_DISABLED);
		Ui()->DoLabel(&Cell, pText, FontSize, TEXTALIGN_ML, LabelProps);
		bool Value = ForceOff ? false : *pValue != 0;
		if(ui_widget::Toggle(ToggleCtx, pValue, &Value, Switch, InputEnabled && !ForceOff))
			*pValue = Value;
	};

	// 仅渲染 demo：导出开始后不再把 HUD、聊天、旁观信息和操作提示录进视频。
	View.HSplitTop(qm_demo_ui::RENDER_ROW_HEIGHT, &Row, &View);
	const CUIRect RenderDemoOnlyRow = Row;
	CUIRect RenderDemoOnlyLabel = Row;
	CUIRect RenderDemoOnlySwitch;
	RenderDemoOnlyLabel.VSplitRight(std::min(38.0f, RenderDemoOnlyLabel.w * 0.5f), &RenderDemoOnlyLabel, &RenderDemoOnlySwitch);
	RenderDemoOnlySwitch.HMargin(1.0f, &RenderDemoOnlySwitch);
	Ui()->DoLabel(&RenderDemoOnlyLabel, Localize("Render demo only"), FontSize, TEXTALIGN_ML, {.m_MaxWidth = std::max(0.0f, RenderDemoOnlyLabel.w - ui_token::spacing::XS)});
	bool RenderDemoOnly = m_DemoExport.m_VideoOptions.m_QmVideoRenderDemoOnly != 0;
	if(ui_widget::Toggle(ToggleCtx, &m_DemoExport.m_VideoOptions.m_QmVideoRenderDemoOnly, &RenderDemoOnly, RenderDemoOnlySwitch, true))
		m_DemoExport.m_VideoOptions.m_QmVideoRenderDemoOnly = RenderDemoOnly ? 1 : 0;
	RenderDemoOnly = m_DemoExport.m_VideoOptions.m_QmVideoRenderDemoOnly != 0;
	GameClient()->m_Tooltips.DoToolTipForRect(&s_aPlaybackTipIds[0], &RenderDemoOnlyRow, Localize("Hide the in-game HUD, chat and spectator overlays while recording. Camera switching still works."), 320.0f);
	View.HSplitTop(qm_demo_ui::RENDER_ROW_GAP, nullptr, &View);

	View.HSplitTop(qm_demo_ui::RENDER_ROW_HEIGHT, &Row, &View);
	const float ToggleGap = std::min(ui_token::spacing::MD, Row.w / 6.0f);
	const float ToggleWidth = (Row.w - 2.0f * ToggleGap) / 3.0f;
	CUIRect HudCell{Row.x, Row.y, ToggleWidth, Row.h};
	CUIRect ChatCell{Row.x + ToggleWidth + ToggleGap, Row.y, ToggleWidth, Row.h};
	CUIRect SoundCell{Row.x + 2.0f * (ToggleWidth + ToggleGap), Row.y, ToggleWidth, Row.h};
	Toggle(HudCell, Localize("Show ingame HUD"), Bindings.m_pHud, !RenderDemoOnly, RenderDemoOnly);
	Toggle(ChatCell, Localize("Show chat"), Bindings.m_pChat, !RenderDemoOnly, RenderDemoOnly);
	Toggle(SoundCell, Localize("Use sounds"), &m_DemoExport.m_VideoOptions.m_ClVideoSndEnable);
	GameClient()->m_Tooltips.DoToolTipForRect(&s_aPlaybackTipIds[1], &HudCell, Localize("Include the in-game HUD in the recording."), 220.0f);
	GameClient()->m_Tooltips.DoToolTipForRect(&s_aPlaybackTipIds[2], &ChatCell, Localize("Include chat in the recording."), 220.0f);
	GameClient()->m_Tooltips.DoToolTipForRect(&s_aPlaybackTipIds[3], &SoundCell, Localize("Include game audio in the recording."), 220.0f);
	View.HSplitTop(qm_demo_ui::RENDER_ROW_GAP, nullptr, &View);

	View.HSplitTop(qm_demo_ui::RENDER_ROW_HEIGHT, &Row, &View);
	CUIRect Speed, Fps;
	Row.VSplitMid(&Speed, &Fps, std::min(ui_token::spacing::SM, Row.w * 0.1f));
	CUIRect SpeedLabel, FpsLabel;
	Speed.VSplitMid(&SpeedLabel, &Speed);
	Fps.VSplitMid(&FpsLabel, &Fps);
	Ui()->DoLabel(&SpeedLabel, Localize("Speed"), FontSize, TEXTALIGN_ML, {.m_MaxWidth = SpeedLabel.w, .m_EllipsisAtEnd = true});
	Ui()->DoLabel(&FpsLabel, Localize("Recorder FPS"), FontSize, TEXTALIGN_ML, {.m_MaxWidth = FpsLabel.w, .m_EllipsisAtEnd = true});
	char aaSpeedLabels[std::size(DEMO_SPEEDS)][16];
	const char *apSpeedLabels[std::size(DEMO_SPEEDS)];
	for(size_t i = 0; i < std::size(DEMO_SPEEDS); ++i)
	{
		str_format(aaSpeedLabels[i], sizeof(aaSpeedLabels[i]), "×%g", DEMO_SPEEDS[i]);
		apSpeedLabels[i] = aaSpeedLabels[i];
	}
	static CUi::SDropDownState s_Speed;
	m_DemoRenderSpeed = Ui()->DoDropDown(&Speed, m_DemoRenderSpeed, apSpeedLabels, std::size(DEMO_SPEEDS), s_Speed);
	static CLineInputNumber s_Fps;
	ui_widget::STextFieldOptions FpsOptions;
	FpsOptions.m_FontSize = FontSize;
	FpsOptions.m_TextAlign = TEXTALIGN_MC;
	ui_widget::IntegerField(ToggleCtx, &s_Fps, &m_DemoExport.m_VideoOptions.m_ClVideoRecorderFPS, 1, 1000, Fps, FpsOptions);
}

// 高级编码和采集选项在确认前只更新本次导出参数。
// 每行两栏：左标签、右控件；数值行用 DoScrollbarH + 数值输入框（ui_widget::IntegerField，
// 与"视频名称"输入框同族），Preset 用 DoDropDown；三行控件列相互对齐。
void CMenus::RenderDemoEncodeSettings(CUIRect View)
{
	CUiScopedGaussianBlurSuppression BlurSuppression(Ui());
	View.Draw(ui_token::color::SURFACE_HIGHLIGHT, IGraphics::CORNER_ALL, ui_token::radius::BASE);
	View.Margin(qm_demo_ui::RENDER_SECTION_PADDING, &View);

	const auto Metrics = ResolveSettingsContentMetrics(View.w);
	const float FontSize = Metrics.m_BodySize;
	constexpr float LabelWidth = 110.0f;
	CUIRect Row;

	// 分组标题 + 行尾"恢复推荐"小按钮（CRF / Preset / FPS 一起恢复默认值）。
	CUIRect ResetButton;
	const char *pResetLabel = Localize("Restore recommended");
	const float ResetWidth = std::clamp(TextRender()->TextWidth(10.0f, pResetLabel) + 12.0f, 60.0f, 160.0f);
	View.HSplitTop(qm_demo_ui::RENDER_SECTION_TITLE_HEIGHT, &Row, &View);
	Row.VSplitRight(std::min(ResetWidth, Row.w * 0.55f), &Row, &ResetButton);
	Ui()->DoLabel(&Row, Localize("Video encoding"), Metrics.m_HeadlineSize, TEXTALIGN_ML);
	static CButtonContainer s_ResetEncodeButton;
	if(DoButton_Menu(&s_ResetEncodeButton, pResetLabel, 0, &ResetButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, ResetButton.h * 0.5f, 0.0f, ui_token::replay::CONTROL_FILL, nullptr, FontSize))
	{
		m_DemoExport.m_VideoOptions.m_ClVideoX264Crf = qm_video_encode::CRF_DEFAULT;
		m_DemoExport.m_VideoOptions.m_ClVideoX264Preset = qm_video_encode::PRESET_RECOMMENDED;
		m_DemoExport.m_VideoOptions.m_ClVideoRecorderFPS = qm_video_encode::FPS_DEFAULT;
	}
	GameClient()->m_Tooltips.DoToolTip(&s_ResetEncodeButton, &ResetButton, Localize("Restore recommended"));

	// 两栏行：先切行间隔，再切左标签列，右侧整块交给控件。
	const auto TwoColumn = [&](float Height, const char *pLabel, CUIRect *pControl) {
		View.HSplitTop(qm_demo_ui::RENDER_ROW_GAP, nullptr, &View);
		View.HSplitTop(Height, &Row, &View);
		CUIRect Label;
		Row.VSplitLeft(std::min(LabelWidth, Row.w * 0.3f), &Label, pControl);
		Ui()->DoLabel(&Label, pLabel, FontSize, TEXTALIGN_ML, {.m_MaxWidth = std::max(0.0f, Label.w - ui_token::spacing::XS)});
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
	Control.VSplitRight(std::min(TierWidth, Control.w * 0.35f), &FieldArea, &TierLabel);
	TierLabel.VSplitLeft(std::min(ui_token::spacing::XS, TierLabel.w), nullptr, &TierLabel);
	FieldArea.VSplitRight(std::min(ValueWidth, FieldArea.w * 0.45f), &Control, &Value);
	Value.VSplitLeft(std::min(ui_token::spacing::XS, Value.w), nullptr, &Value);
	static CLineInputNumber s_CrfInput;
	ui_widget::STextFieldOptions CrfFieldOptions;
	CrfFieldOptions.m_FontSize = FontSize;
	CrfFieldOptions.m_TextAlign = TEXTALIGN_MC;
	ui_widget::IntegerField(EncodeInputCtx, &s_CrfInput, &m_DemoExport.m_VideoOptions.m_ClVideoX264Crf, 0, 51, Value, CrfFieldOptions);
	const int SliderCrf = std::clamp(m_DemoExport.m_VideoOptions.m_ClVideoX264Crf, 0, 51);
	const int NewCrf = CUi::ms_LinearScrollbarScale.ToAbsolute(Ui()->DoScrollbarH(&m_DemoExport.m_VideoOptions.m_ClVideoX264Crf, &Control, CUi::ms_LinearScrollbarScale.ToRelative(SliderCrf, 0, 51)), 0, 51);
	if(NewCrf != SliderCrf)
		m_DemoExport.m_VideoOptions.m_ClVideoX264Crf = NewCrf;
	GameClient()->m_Tooltips.DoToolTip(&m_DemoExport.m_VideoOptions.m_ClVideoX264Crf, &Row, Localize("Lower means better quality and larger files; 18 is recommended"));
	Ui()->DoLabel(&TierLabel, qm_video_encode::QmVideoCrfTierLabel(m_DemoExport.m_VideoOptions.m_ClVideoX264Crf), FontSize, TEXTALIGN_MR, {.m_MaxWidth = TierLabel.w - 2.0f});

	// Preset 行：独立下拉（选项自带名称+说明），行尾跟随显示当前选中的说明；
	// placebo（最慢，官方不推荐）说明红色警示。
	CUIRect HintLabel;
	TwoColumn(qm_demo_ui::RENDER_ROW_HEIGHT, Localize("Render preset"), &Control);
	Control.VSplitRight(std::min(TierWidth + ValueWidth, Control.w * 0.55f), &Control, &HintLabel);
	HintLabel.VSplitLeft(std::min(ui_token::spacing::XS, HintLabel.w), nullptr, &HintLabel);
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
	m_DemoExport.m_VideoOptions.m_ClVideoX264Preset = Ui()->DoDropDown(&Control, m_DemoExport.m_VideoOptions.m_ClVideoX264Preset, s_vpPresetLabels.data(), qm_video_encode::PRESET_COUNT, s_PresetDropDownState, PresetProps);
	GameClient()->m_Tooltips.DoToolTip(&m_DemoExport.m_VideoOptions.m_ClVideoX264Preset, &Row, Localize("Faster presets encode quicker but produce larger files"));
	const bool PlaceboPreset = m_DemoExport.m_VideoOptions.m_ClVideoX264Preset == qm_video_encode::PRESET_COUNT - 1;
	const ColorRGBA PreviousColor = TextRender()->GetTextColor();
	if(PlaceboPreset)
		TextRender()->TextColor(ui_token::color::DANGER);
	Ui()->DoLabel(&HintLabel, qm_video_encode::QmVideoPresetHint(m_DemoExport.m_VideoOptions.m_ClVideoX264Preset), FontSize, TEXTALIGN_MR, {.m_MaxWidth = HintLabel.w - 2.0f});
	TextRender()->TextColor(PreviousColor);

	// 导出管线参数：缓冲线程、采集队列、分段，以及 ProRes 档位。
	// 这些只在启动导出时读取，因此即时写回配置即可，不需要额外的「应用」按钮。
	const auto DoPipelineIntRow = [&](const char *pLabel, CLineInputNumber &Input, int *pValue, int Min, int Max, const char *pHint, const char *pTip) {
		CUIRect PipelineControl, PipelineField, PipelineValue, PipelineHint;
		TwoColumn(qm_demo_ui::RENDER_ROW_HEIGHT, pLabel, &PipelineControl);
		PipelineControl.VSplitRight(std::min(TierWidth, PipelineControl.w * 0.35f), &PipelineField, &PipelineHint);
		PipelineHint.VSplitLeft(std::min(ui_token::spacing::XS, PipelineHint.w), nullptr, &PipelineHint);
		PipelineField.VSplitRight(std::min(ValueWidth, PipelineField.w), &PipelineField, &PipelineValue);
		PipelineValue.VSplitLeft(std::min(ui_token::spacing::XS, PipelineValue.w), nullptr, &PipelineValue);
		ui_widget::STextFieldOptions PipelineOptions;
		PipelineOptions.m_FontSize = FontSize;
		PipelineOptions.m_TextAlign = TEXTALIGN_MC;
		ui_widget::IntegerField(EncodeInputCtx, &Input, pValue, Min, Max, PipelineValue, PipelineOptions);
		GameClient()->m_Tooltips.DoToolTip(pValue, &Row, pTip);
		Ui()->DoLabel(&PipelineHint, pHint, FontSize, TEXTALIGN_MR, {.m_MaxWidth = PipelineHint.w - 2.0f});
	};
	static CLineInputNumber s_ConvertThreadsInput;
	DoPipelineIntRow(Localize("Convert threads"), s_ConvertThreadsInput, &m_DemoExport.m_VideoOptions.m_QmVideoConvertThreads, 1, 8, "1-8",
		Localize("Worker threads that convert captured frames to the encoder pixel format. 2-4 is enough for most CPUs; more threads only help when the encoder is fast."));
	static CLineInputNumber s_QueueFramesInput;
	DoPipelineIntRow(Localize("Capture queue"), s_QueueFramesInput, &m_DemoExport.m_VideoOptions.m_QmVideoQueueFrames, 2, 32, "2-32",
		Localize("Frames buffered between capture and encoding. Deeper queues absorb slow encoder frames at the cost of memory; lower values apply back-pressure earlier."));
	static CLineInputNumber s_SegmentSecondsInput;
	DoPipelineIntRow(Localize("Segment length (s)"), s_SegmentSecondsInput, &m_DemoExport.m_VideoOptions.m_QmVideoSegmentSeconds, 0, 3600, "0-3600",
		Localize("Split the exported video into segments of this length. 0 writes a single file. Segments disable B-frames so they can be joined without timestamp errors."));
	static CLineInputNumber s_SegmentWarmupInput;
	DoPipelineIntRow(Localize("Segment warmup (ticks)"), s_SegmentWarmupInput, &m_DemoExport.m_VideoOptions.m_QmVideoSegmentWarmup, 0, 500, "0-500",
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
		if(s_aProresValues[i] == m_DemoExport.m_VideoOptions.m_QmVideoProresProfile)
		{
			ProresIndex = i;
			break;
		}
	}
	CUIRect ProresControl, ProresHint;
	TwoColumn(qm_demo_ui::RENDER_ROW_HEIGHT, Localize("ProRes profile"), &ProresControl);
	ProresControl.VSplitRight(std::min(TierWidth, ProresControl.w * 0.35f), &ProresControl, &ProresHint);
	ProresHint.VSplitLeft(std::min(ui_token::spacing::XS, ProresHint.w), nullptr, &ProresHint);
	static CUi::SDropDownState s_ProresDropDownState;
	CUi::SDropDownProperties ProresDropDownProps;
	ProresDropDownProps.m_FontSize = FontSize;
	const int NewProres = Ui()->DoDropDown(&ProresControl, ProresIndex, apProresLabels, (int)std::size(apProresLabels), s_ProresDropDownState, ProresDropDownProps);
	if(NewProres != ProresIndex)
		m_DemoExport.m_VideoOptions.m_QmVideoProresProfile = s_aProresValues[NewProres];
	GameClient()->m_Tooltips.DoToolTip(&m_DemoExport.m_VideoOptions.m_QmVideoProresProfile, &Row,
		Localize("ProRes profile for 4:4:4 input; other encoders ignore it."));
	Ui()->DoLabel(&ProresHint, m_DemoExport.m_VideoOptions.m_QmVideoProresProfile < 0 ? Localize("Auto") : apProresLabels[ProresIndex], FontSize, TEXTALIGN_MR, {.m_MaxWidth = ProresHint.w - 2.0f});
	View.HSplitTop(qm_demo_ui::RENDER_ROW_GAP, nullptr, &View);
}

void CMenus::InitDemoRenderInputs()
{
	m_DemoExport.m_VideoOptions = g_Config;
	// 只在弹窗打开时调用一次：把当前配置回填为输入初值。此后输入框完全由用户
	// 控制（清空 = Ok 时沿用默认），不每帧回填，否则清空会被旧配置值弹回。
	m_DemoRenderEncoder.Set(m_DemoExport.m_VideoOptions.m_QmVideoEncoder);
	m_DemoRenderContainer.Set(str_comp(m_DemoExport.m_VideoOptions.m_QmVideoContainer, "mov") == 0 ? "mov" :
				  str_comp(m_DemoExport.m_VideoOptions.m_QmVideoContainer, "mkv") == 0 ? "mkv" :
													 "mp4");
	m_DemoRenderQuality.Clear();
	m_DemoRenderOutputWidth.Clear();
	m_DemoRenderOutputHeight.Clear();
	m_DemoRenderGop.Clear();
	m_DemoRenderPresetSel = -1;
	m_DemoRenderFsaa = -2;
	m_DemoRenderPixelFormat = -1;
	m_DemoRenderResolutionPreset = -1;
	m_DemoRenderSpeed = DEMO_SPEED_INDEX_DEFAULT;
	if(m_DemoRenderQuality.IsEmpty() && m_DemoExport.m_VideoOptions.m_QmVideoQuality >= 0)
	{
		char aQuality[8];
		str_format(aQuality, sizeof(aQuality), "%d", m_DemoExport.m_VideoOptions.m_QmVideoQuality);
		m_DemoRenderQuality.Set(aQuality);
	}
	if(m_DemoRenderOutputWidth.IsEmpty() && m_DemoExport.m_VideoOptions.m_QmVideoWidth > 0)
	{
		char aRes[8];
		str_format(aRes, sizeof(aRes), "%d", m_DemoExport.m_VideoOptions.m_QmVideoWidth);
		m_DemoRenderOutputWidth.Set(aRes);
	}
	if(m_DemoRenderOutputHeight.IsEmpty() && m_DemoExport.m_VideoOptions.m_QmVideoHeight > 0)
	{
		char aRes[8];
		str_format(aRes, sizeof(aRes), "%d", m_DemoExport.m_VideoOptions.m_QmVideoHeight);
		m_DemoRenderOutputHeight.Set(aRes);
	}
	if(m_DemoRenderResolutionPreset < 0)
		m_DemoRenderResolutionPreset = qm_demo_ui::MatchResolutionPreset(str_toint(m_DemoRenderOutputWidth.GetString()), str_toint(m_DemoRenderOutputHeight.GetString()));
	if(m_DemoRenderGop.IsEmpty())
	{
		char aGop[8];
		str_format(aGop, sizeof(aGop), "%d", m_DemoExport.m_VideoOptions.m_QmVideoGop);
		m_DemoRenderGop.Set(aGop);
	}
	if(m_DemoRenderPixelFormat < 0)
		m_DemoRenderPixelFormat = std::clamp(m_DemoExport.m_VideoOptions.m_QmVideoPixelFormat, 0, 3);
}

void CMenus::ApplyDemoVideoOptions()
{
	const CConfig &Options = m_DemoExport.m_VideoOptions;
	g_Config.m_QmVideoRenderDemoOnly = Options.m_QmVideoRenderDemoOnly;
	g_Config.m_ClVideoRecorderFPS = Options.m_ClVideoRecorderFPS;
	g_Config.m_ClVideoSndEnable = Options.m_ClVideoSndEnable;
	g_Config.m_ClVideoX264Crf = Options.m_ClVideoX264Crf;
	g_Config.m_ClVideoX264Preset = Options.m_ClVideoX264Preset;
	g_Config.m_QmVideoConvertThreads = Options.m_QmVideoConvertThreads;
	g_Config.m_QmVideoQueueFrames = Options.m_QmVideoQueueFrames;
	g_Config.m_QmVideoSegmentSeconds = Options.m_QmVideoSegmentSeconds;
	g_Config.m_QmVideoSegmentWarmup = Options.m_QmVideoSegmentWarmup;
	g_Config.m_QmVideoProresProfile = Options.m_QmVideoProresProfile;
	g_Config.m_QmDemoShowHud = Options.m_QmDemoShowHud;
	g_Config.m_QmDemoShowChat = Options.m_QmDemoShowChat;
	g_Config.m_QmDemoShowDirection = Options.m_QmDemoShowDirection;
	g_Config.m_QmDemoShowStrongWeak = Options.m_QmDemoShowStrongWeak;
	g_Config.m_QmDemoStrongWeakScope = Options.m_QmDemoStrongWeakScope;
	str_copy(g_Config.m_QmVideoEncoder, m_DemoRenderEncoder.GetString());
	str_copy(g_Config.m_QmVideoContainer, m_DemoRenderContainer.GetString());
	g_Config.m_QmVideoQuality = m_DemoRenderQuality.IsEmpty() ? -1 : std::clamp(str_toint(m_DemoRenderQuality.GetString()), 0, 51);
	g_Config.m_QmVideoWidth = m_DemoRenderOutputWidth.IsEmpty() ? 0 : std::clamp(str_toint(m_DemoRenderOutputWidth.GetString()), 16, 7680);
	g_Config.m_QmVideoHeight = m_DemoRenderOutputHeight.IsEmpty() ? 0 : std::clamp(str_toint(m_DemoRenderOutputHeight.GetString()), 16, 4320);
	if(!m_DemoRenderGop.IsEmpty())
		g_Config.m_QmVideoGop = std::clamp(str_toint(m_DemoRenderGop.GetString()), 0, 600);
	if(m_DemoRenderPresetSel >= 0)
		g_Config.m_QmVideoPreset = m_DemoRenderPresetSel;
	if(m_DemoRenderPixelFormat >= 0)
		g_Config.m_QmVideoPixelFormat = std::clamp(m_DemoRenderPixelFormat, 0, 3);
	if(m_DemoRenderFsaa != -2)
		g_Config.m_QmVideoFsaa = std::clamp(m_DemoRenderFsaa, -1, 8);
}

#endif
