#include "QmCardCatalog.h"
#include "QmCardCatalogInternal.h"

#include <base/system.h>

#include <engine/client.h>
#include <engine/config.h>
#include <engine/shared/config.h>
#include <engine/shared/localization.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <game/client/QmUi/QmToast.h>
#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/components/chat.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/config_package.h>
#include <game/client/components/tooltips.h>
#include <game/client/ui_listbox.h>
#include <game/localization.h>
#include <game/version.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace
{
	const char *PackageStatus(const std::string &Text)
	{
		static constexpr const char *s_apMessages[] = {
			Localizable("Configuration package exported."),
			Localizable("Could not list configuration files."),
			Localizable("Too many configuration files."),
			Localizable("Invalid configuration package metadata."),
			Localizable("Invalid or duplicate configuration path."),
			Localizable("Configuration package is too large."),
			Localizable("Configuration package is missing required files."),
			Localizable("Invalid configuration package."),
			Localizable("Could not read configuration files."),
			Localizable("Invalid configuration package path."),
			Localizable("Configuration package already exists."),
			Localizable("Could not save configuration package."),
			Localizable("Could not read configuration package."),
			Localizable("Could not back up configuration files."),
			Localizable("Configuration restore temporary files already exist."),
			Localizable("Could not stage configuration restore."),
			Localizable("Configuration restore failed; previous files were restored."),
			Localizable("Configuration restore failed; recover from the saved backup."),
			Localizable("Error saving settings")};
		for(const char *pMessage : s_apMessages)
			if(Text == pMessage)
				return Localize(pMessage);
		return Text.c_str();
	}

	struct SConfigFileItem
	{
		std::string m_Path;
		bool m_Selected = false;
	};

	struct SConfigPackageUiState
	{
		bool m_Open = false;
		bool m_Import = false;
		bool m_Initialized = false;
		bool m_PreviewValid = false;
		bool m_RestorePending = false;
		uint64_t m_LastRestoreFrame = 0;
		CUi::SConfirmPopupContext m_RestoreConfirm;
		std::array<CButtonContainer, 11> m_aButtons;
		CListBox m_CustomList;
		CListBox m_PackageList;
		CListBox m_PreviewList;
		std::vector<SConfigFileItem> m_vCustomFiles;
		std::vector<std::string> m_vPackages;
		// 刷新会替换文件列表，控件与提示气泡的 ID 继续复用这组固定地址。
		std::array<char, qm_config_package::MAX_FILES> m_aCustomIds{};
		std::array<char, qm_config_package::MAX_FILES> m_aPackageIds{};
		std::array<char, qm_config_package::MAX_FILES> m_aPreviewIds{};
		qm_config_package::SPackage m_Preview;
		std::string m_CustomListError;
		std::string m_PackageListError;
		std::string m_Status;
		std::string m_ResultPath;
		int m_SelectedPackage = -1;
		int m_CustomSelection = -1;
	};

	SConfigPackageUiState &PackageUi()
	{
		static SConfigPackageUiState s_State;
		return s_State;
	}

	void ResetFileList(CUi &Ui, CListBox &List, const std::array<char, qm_config_package::MAX_FILES> &aIds)
	{
		const auto OwnsItem = [&aIds](const void *pItem) {
			return pItem != nullptr && std::any_of(aIds.begin(), aIds.end(), [pItem](const char &Id) { return pItem == &Id; });
		};
		if(OwnsItem(Ui.ActiveItem()))
			Ui.SetActiveItem(nullptr);
		if(OwnsItem(Ui.KeyboardFocusItem()))
			Ui.SetKeyboardFocus(nullptr);
		List.Reset();
	}

	void ClearPreview(CUi &Ui, SConfigPackageUiState &State)
	{
		State.m_PreviewValid = false;
		State.m_Preview = {};
		ResetFileList(Ui, State.m_PreviewList, State.m_aPreviewIds);
	}

	void RefreshFiles(IStorage &Storage, CUi &Ui)
	{
		auto &State = PackageUi();
		std::vector<std::string> vPaths;
		const bool CustomListed = qm_config_package::ListCustomConfigs(Storage, vPaths, State.m_CustomListError);
		if(CustomListed)
		{
			std::vector<SConfigFileItem> vNewCustom;
			vNewCustom.reserve(vPaths.size());
			for(auto &Path : vPaths)
			{
				bool Selected = false;
				for(const auto &Previous : State.m_vCustomFiles)
					if(Previous.m_Path == Path)
						Selected = Previous.m_Selected;
				vNewCustom.push_back({std::move(Path), Selected});
			}
			ResetFileList(Ui, State.m_CustomList, State.m_aCustomIds);
			State.m_vCustomFiles = std::move(vNewCustom);
			State.m_CustomSelection = -1;
		}
		const bool PackagesListed = qm_config_package::ListPackages(Storage, vPaths, State.m_PackageListError);
		if(PackagesListed)
		{
			ResetFileList(Ui, State.m_PackageList, State.m_aPackageIds);
			State.m_vPackages = std::move(vPaths);
			State.m_SelectedPackage = -1;
			ClearPreview(Ui, State);
		}
		if(CustomListed && PackagesListed)
			State.m_Initialized = true;
	}
}

bool qm_card_catalog::QmCardRenderHook::BuildConfigFilesCard(const SQmCardBuildContext &Ctx, SSettingsCardDefinition &Out)
{
	CMenus *pMenus = Ctx.m_pMenus;
	CTooltips *pTooltips = Ctx.m_UiContext.m_pTooltips;
	const auto Metrics = Ctx.m_Metrics;
	const bool ReadOnly = Ctx.m_ReadOnly;
	// 沿用同一 stable ID，普通页面和搜索结果共享文件选择及导入预览。
	Out.m_Render = [pMenus, pTooltips, Metrics, ReadOnly](CUIRect Content) {
		auto &State = PackageUi();
		CUi *pUi = pMenus->Ui();
		CSettingsContentLayoutFlow Flow(Content);
		const bool AcceptsInput = Flow.Input() && !ReadOnly && !pUi->RenderOnly();
		const uint64_t Frame = pUi->PopupSourceFrame();
		if(AcceptsInput && State.m_RestorePending)
		{
			// 离页后丢弃旧确认，弹窗打开时由当前卡片续期。
			if(Frame > State.m_LastRestoreFrame + 1)
			{
				pUi->ClosePopupMenu(&State.m_RestoreConfirm);
				State.m_RestorePending = false;
			}
			else if(pUi->IsPopupOpen(&State.m_RestoreConfirm))
			{
				State.m_LastRestoreFrame = Frame;
				pUi->RefreshPopupMenuSource(&State.m_RestoreConfirm, true, Frame);
			}
			else
			{
				// 先消费弹窗结果，避免同一帧的列表按键换掉已确认的预览。
				State.m_RestorePending = false;
				if(State.m_RestoreConfirm.m_Result == CUi::SConfirmPopupContext::CONFIRMED)
				{
					pMenus->PopupConfirmRestoreConfigPackage();
					return;
				}
			}
		}
		const bool Interactive = AcceptsInput && !State.m_RestorePending;
		const float RowHeight = Metrics.m_ButtonHeight;
		const auto RowAction = [&](const char *pId, float Rows, auto &&Action) {
			CUIRect Rect;
			if(Flow.Control(pId, Rows * RowHeight + (Rows - 1.0f) * Metrics.m_LineSpacing, Rect))
				Action(Rect);
			Flow.Space(ui_token::settings::RowGap(Metrics.m_LineSpacing));
		};
		// 列表行按胶囊行渲染：高度按整数行派生（PaddedRowsHeight），与 CListBox 的自适应上限
		// 同源；行数取实际条目数，空列表不占高度（留一块没有背景的空面板没有意义），
		// 所以容器内边距也一并随行数走：0 行时留白为 0，不会凭空多出一小块面板。
		const auto ListRowAction = [&](const char *pId, int ItemCount, int MaxRows, auto &&Action) {
			CUIRect Rect;
			const int Rows = ui_token::list::VisibleRows(ItemCount, 1, 1, MaxRows);
			const float Padding = Rows > 0 ? ui_token::list::ContainerPadding(RowHeight) : 0.0f;
			if(Flow.Control(pId, ui_token::list::PaddedRowsHeight(Rows, RowHeight, ui_token::list::ROW_SPACING, Padding), Rect))
				Action(Rect, Rows, Padding);
			Flow.Space(ui_token::settings::RowGap(Metrics.m_LineSpacing));
		};
		const auto Text = [&](const char *pId, const char *pValue, float Rows = 1) {
			Flow.Text(pId, pValue, 0.0f, Metrics.m_BodySize, ui_token::settings::RowGap(Metrics.m_LineSpacing), [pMenus](const char *pText, float Width, float FontSize) { return pMenus->TextRender()->TextBoundingBox(FontSize, pText, -1, Width).m_H + FontSize * 0.25f; }, [pMenus, Metrics](const CUIRect &Rect, const char *pText) { pMenus->Ui()->DoLabel(&Rect, pText, Metrics.m_BodySize, TEXTALIGN_ML, {.m_MaxWidth = Rect.w, .m_EnableWidthCheck = false}); }, Rows * RowHeight + (Rows - 1) * Metrics.m_LineSpacing);
		};
		// 图标类动作：方形图标按钮 + 悬停气泡，与全仓刷新/复制按钮同一入口。
		const auto IconAction = [pMenus, pTooltips, Interactive](CButtonContainer *pButton, const char *pId, const char *pTooltip, const CUIRect &Rect, EQmIcon Icon, const char *pFallback) {
			const bool Clicked = pMenus->Ui()->DoButton_QmIcon(pButton, Icon, pFallback, 0, &Rect, BUTTONFLAG_LEFT) != 0;
			if(pTooltips != nullptr)
				pTooltips->DoToolTipForRect(pId, &Rect, pTooltip);
			return Interactive && Clicked;
		};
		const auto Button = [pMenus, Metrics, Interactive, &State](int Index, const char *pId, const char *pLabel, const CUIRect &Rect, bool Checked = false) {
			const bool Clicked = pMenus->DoSettingsButton_Menu(CMenus::SETTINGS_GENERAL, -1, -1, &State.m_aButtons[Index], pId, pLabel, Checked, &Rect, Metrics);
			return Interactive && Clicked;
		};
		const auto PathLabel = [pMenus, pTooltips, Metrics](const void *pId, CUIRect Rect, const char *pText, const char *pFullPath) {
			SLabelProperties Props;
			Props.m_MaxWidth = Rect.w;
			Props.m_DisallowNewline = true;
			Props.m_EllipsisAtEnd = true;
			Props.m_EnableWidthCheck = false;
			pMenus->Ui()->DoLabel(&Rect, pText, Metrics.m_BodySize, TEXTALIGN_ML, Props);
			if(pTooltips != nullptr)
				pTooltips->DoToolTipForRect(pId, &Rect, pFullPath);
		};
		const auto ViewPath = [pMenus](const char *pPath) {
			char aCompletePath[IO_MAX_PATH_LENGTH];
			pMenus->Storage()->GetCompletePath(IStorage::TYPE_SAVE, pPath, aCompletePath, sizeof(aCompletePath));
			return pMenus->Client()->ViewFile(aCompletePath);
		};
		const auto ShowOpenError = [](const char *pFormat, const char *pPath) {
			char aMessage[IO_MAX_PATH_LENGTH];
			str_format(aMessage, sizeof(aMessage), pFormat, pPath);
			qm_ui::Toast(EQmToastKind::FAILED, aMessage);
		};
		CUIRect Left, Right;
		const auto FileButtons = [&](const CUIRect &Rect, int LeftId, int RightId, ConfigDomain LeftDomain, ConfigDomain RightDomain, const char *pLeft, const char *pRight) {
			static constexpr const char *s_apFileIds[] = {"tclient-files-qmclient-settings", "tclient-files-profiles", "tclient-files-warlist", "tclient-files-chatbinds"};
			const char *apLabels[] = {pLeft, pRight};
			static ui_widget::SSettingsActionGroupState s_aFileWidths[2];
			const auto Actions = ui_widget::PrepareSettingsActionGroup(*pMenus->Ui(), s_aFileWidths[LeftId / 2], Rect, apLabels, 2, Metrics, ESettingsActionGroupWidth::FILL);
			Left = Actions.m_aButtons[0];
			Right = Actions.m_aButtons[1];
			if(pTooltips != nullptr && LeftDomain == ConfigDomain::QMCLIENT)
				pTooltips->DoToolTipForRect(&State.m_aButtons[LeftId], &Left, Localize("Open the settings file"));
			const auto Open = [&](ConfigDomain Domain) {
				const char *pPath = s_aConfigDomains[Domain].m_aConfigPath;
				if(!pMenus->Storage()->FileExists(pPath, IStorage::TYPE_SAVE) || !ViewPath(pPath))
					ShowOpenError(Localize("Failed to open file '%s'.", "Editor"), pPath);
			};
			if(Button(LeftId, s_apFileIds[LeftId], pLeft, Left))
				Open(LeftDomain);
			if(Button(RightId, s_apFileIds[RightId], pRight, Right))
				Open(RightDomain);
		};
		RowAction("config-files-primary", 1, [&](CUIRect Rect) { FileButtons(Rect, 0, 1, ConfigDomain::QMCLIENT, ConfigDomain::TCLIENTPROFILES, Localize("QmClient Settings"), Localize("Profiles")); });
		RowAction("config-files-secondary", 1, [&](CUIRect Rect) { FileButtons(Rect, 2, 3, ConfigDomain::TCLIENTWARLIST, ConfigDomain::TCLIENTCHATBINDS, Localize("War List"), Localize("Chat Binds")); });
		const auto OpenShortcut = [&](CButtonContainer &Id, const char *pTextId, const char *pLabel, const char *pPath, bool CreateDirectory, const char *pTooltip, const CUIRect &Rect) {
			if(pTooltips != nullptr)
				pTooltips->DoToolTipForRect(&Id, &Rect, pTooltip);
			if(pMenus->DoSettingsButton_Menu(CMenus::SETTINGS_GENERAL, -1, -1, &Id, pTextId, pLabel, 0, &Rect, Metrics) && Interactive)
			{
				if(CreateDirectory)
					pMenus->Storage()->CreateFolder(pPath, IStorage::TYPE_SAVE);
				ViewPath(pPath);
			}
		};
		static CButtonContainer s_SavesButtonId, s_ConfigDirButtonId, s_ThemesDirButtonId;
		RowAction("config-files-saves", 1, [&](CUIRect Rect) {
			OpenShortcut(s_SavesButtonId, "general-saves-file", Localize("Saves file"), SAVES_FILE, false, Localize("Open the saves file"), Rect);
		});
		RowAction("general-directories", 1, [&](CUIRect Rect) {
			static ui_widget::SSettingsActionGroupState s_DirectoryWidths;
			const char *apLabels[] = {Localize("Config directory"), Localize("Themes directory")};
			const auto Actions = ui_widget::PrepareSettingsActionGroup(*pUi, s_DirectoryWidths, Rect, apLabels, 2, Metrics, ESettingsActionGroupWidth::FILL);
			OpenShortcut(s_ConfigDirButtonId, "general-config-directory", apLabels[0], "", false, Localize("Open the directory that contains the configuration and user files"), Actions.m_aButtons[0]);
			OpenShortcut(s_ThemesDirButtonId, "general-themes-directory", apLabels[1], "themes", true, Localize("Open the directory to add custom themes"), Actions.m_aButtons[1]);
		});
		RowAction("config-package-toggle", 1, [&](CUIRect Rect) {
			if(Button(4, "config-package-manager", Localize("Configuration packages"), Rect, State.m_Open))
			{
				State.m_Open = !State.m_Open;
				// 列表入场不依赖渲染间隙启发：反复展开的间隔常常短于 0.4 秒，
				// 间隙判据永远不成立，逐行浮现会静默失效，这里显式重放。
				if(State.m_Open)
				{
					State.m_CustomList.RestartEntryAnimation();
					State.m_PackageList.RestartEntryAnimation();
				}
				if(State.m_Open && !State.m_Initialized)
					RefreshFiles(*pMenus->Storage(), *pUi);
				// 输入提交后公共 Deck 会重新声明展开内容。
			}
		});
		if(!State.m_Open)
			return;
		RowAction("config-package-mode", 1, [&](CUIRect Rect) {
			const char *apModes[] = {Localize("Export configuration package"), Localize("Import configuration package")};
			static CButtonContainer s_aModeButtons[2];
			const bool Import = pMenus->DoSegmentedChoice(s_aModeButtons, apModes, 2, State.m_Import ? 1 : 0, Rect) == 1;
			// 两张列表各自持有入场生命周期；切模式只重放即将显示的那一张。
			if(Interactive && Import != State.m_Import)
			{
				State.m_Import = Import;
				(Import ? State.m_PackageList : State.m_CustomList).RestartEntryAnimation();
			}
		});
		qm_config_package::CStorageFiles Files(*pMenus->Storage());
		if(!State.m_Import)
		{
			Text("config-export-help", Localize("Settings, binds, profiles, chat binds and the war list are included. Select additional cfg files below."), 2);
			ListRowAction("config-export-files", (int)State.m_vCustomFiles.size(), 8, [&](CUIRect ListRect, int Rows, float Padding) {
				State.m_CustomList.SetActive(Interactive);
				State.m_CustomList.SetScrollProfile(EQmScrollProfile::SETTINGS_INNER);
				// 胶囊行 + 锁死整数可见行：行距与行内退走列表 token，末行不会被裁一半。
				State.m_CustomList.SetCapsuleRows(Metrics.m_BodySize);
				State.m_CustomList.SetContainerPadding(Padding);
				State.m_CustomList.SetVisibleRowRange(Rows, Rows);
				State.m_CustomList.DoStart(RowHeight, State.m_vCustomFiles.size(), 1, 4, State.m_CustomSelection, &ListRect);
				for(size_t Index = 0; Index < State.m_vCustomFiles.size(); ++Index)
				{
					const auto &Item = State.m_vCustomFiles[Index];
					const void *pId = &State.m_aCustomIds[Index];
					const auto ListItem = State.m_CustomList.DoNextItem(pId);
					if(ListItem.m_Visible)
					{
						// 圆形多选指示器 + 文件路径；点击整行仍然切换选择。
						CUIRect Row = ListItem.m_ContentRect;
						CUIRect CheckRect, TextRect;
						Row.VSplitLeft(std::min(Row.h, Row.w), &CheckRect, &TextRect);
						TextRect.VSplitLeft(std::min(ui_token::spacing::XS, TextRect.w), nullptr, &TextRect);
						ui_widget::DrawCircleCheck(ui_widget::ControlContext(pUi), pId, Item.m_Selected, CheckRect, true, true, &ListItem.m_ContentRect);
						PathLabel(pId, TextRect, Item.m_Path.c_str(), Item.m_Path.c_str());
					}
				}
				const int Selected = State.m_CustomList.DoEnd();
				if(Interactive && Selected >= 0 && Selected < static_cast<int>(State.m_vCustomFiles.size()))
				{
					State.m_CustomSelection = Selected;
					if(State.m_CustomList.WasItemSelected() || State.m_CustomList.WasItemActivated())
						State.m_vCustomFiles[Selected].m_Selected = !State.m_vCustomFiles[Selected].m_Selected;
				}
			});
			RowAction("config-export-action", 1, [&](CUIRect Rect) {
				if(Button(7, "config-package-export", Localize("Export configuration package"), Rect))
				{
					State.m_ResultPath.clear();
					std::vector<std::string> vSelected;
					for(const auto &Item : State.m_vCustomFiles)
						if(Item.m_Selected)
							vSelected.push_back(Item.m_Path);
					qm_config_package::SPackage Package;
					std::string Error;
					const std::string Path = qm_config_package::NewPackagePath(Files);
					if(!pMenus->ConfigManager()->Save(true))
						State.m_Status = "Error saving settings";
					else if(qm_config_package::Collect(Files, vSelected, QMCLIENT_VERSION, qm_config_package::ExportTimestamp().c_str(), Package, Error) && qm_config_package::Save(Files, Path, Package, Error))
					{
						State.m_Status = "Configuration package exported.";
						State.m_ResultPath = Path;
						RefreshFiles(*pMenus->Storage(), *pUi);
					}
					else
						State.m_Status = Error;
				}
			});
		}
		else
		{
			// 空包列表不占位：没有包时只留一行说明，卡片高度交给公共 Deck 的高度
			// 动画过渡，避免导入页在空状态下留下一大块空白区域。
			const bool HasPackages = !State.m_vPackages.empty();
			Text("config-import-help", Localize("Copy a .qmconfig file into the package folder, then refresh."));
			if(HasPackages)
			{
				ListRowAction("config-package-list", (int)State.m_vPackages.size(), 5, [&](CUIRect ListRect, int Rows, float Padding) {
					State.m_PackageList.SetActive(Interactive);
					State.m_PackageList.SetScrollProfile(EQmScrollProfile::SETTINGS_INNER);
					State.m_PackageList.SetCapsuleRows(Metrics.m_BodySize);
					State.m_PackageList.SetContainerPadding(Padding);
					State.m_PackageList.SetVisibleRowRange(Rows, Rows);
					State.m_PackageList.DoStart(RowHeight, State.m_vPackages.size(), 1, 4, State.m_SelectedPackage, &ListRect);
					for(size_t Index = 0; Index < State.m_vPackages.size(); ++Index)
					{
						const auto &Path = State.m_vPackages[Index];
						const void *pId = &State.m_aPackageIds[Index];
						const auto ListItem = State.m_PackageList.DoNextItem(pId, false);
						if(ListItem.m_Visible)
							PathLabel(pId, ListItem.m_ContentRect, Path.c_str() + str_length(qm_config_package::PACKAGE_DIRECTORY) + 1, Path.c_str());
					}
					const int Selected = State.m_PackageList.DoEnd();
					const bool Retry = !State.m_PreviewValid && (State.m_PackageList.WasItemSelected() || State.m_PackageList.WasItemActivated());
					if(Interactive && Selected >= 0 && Selected < static_cast<int>(State.m_vPackages.size()) && (Selected != State.m_SelectedPackage || Retry))
					{
						ClearPreview(*pUi, State);
						State.m_ResultPath.clear();
						State.m_SelectedPackage = Selected;
						State.m_PreviewValid = qm_config_package::Load(Files, State.m_vPackages[Selected], State.m_Preview, State.m_Status);
					}
				});
			}
			if(State.m_PreviewValid)
			{
				std::string Metadata = State.m_Preview.m_ClientVersion + " | " + State.m_Preview.m_ExportedAt;
				Text("config-package-metadata", Metadata.c_str(), 2);
				ListRowAction("config-package-preview", (int)State.m_Preview.m_vFiles.size(), 7, [&](CUIRect ListRect, int Rows, float Padding) {
					State.m_PreviewList.SetActive(false);
					State.m_PreviewList.SetScrollProfile(EQmScrollProfile::SETTINGS_INNER);
					State.m_PreviewList.SetCapsuleRows(Metrics.m_BodySize);
					State.m_PreviewList.SetContainerPadding(Padding);
					State.m_PreviewList.SetVisibleRowRange(Rows, Rows);
					State.m_PreviewList.DoStart(RowHeight, State.m_Preview.m_vFiles.size(), 1, 4, -1, &ListRect);
					for(size_t Index = 0; Index < State.m_Preview.m_vFiles.size(); ++Index)
					{
						const auto &File = State.m_Preview.m_vFiles[Index];
						const auto Item = State.m_PreviewList.DoNextItem(&State.m_aPreviewIds[Index]);
						if(Item.m_Visible)
						{
							const std::string Text = File.m_Path + (File.m_Present ? " (" + std::to_string(File.m_Content.size()) + " B)" : std::string(" (") + Localize("Remove") + ")");
							PathLabel(&State.m_aPreviewIds[Index], Item.m_ContentRect, Text.c_str(), File.m_Path.c_str());
						}
					}
					State.m_PreviewList.DoEnd();
				});
				Text("config-restore-help", Localize("Complete restore replaces the listed files. A backup is saved before importing. The client will restart."), 2);
				RowAction("config-restore-action", 1, [&](CUIRect Rect) {
					if(Button(7, "config-package-restore", Localize("Import and restart"), Rect))
					{
						// 等待确认时暂停底层输入，保留玩家打开弹窗时所见的预览。
						auto &Confirm = State.m_RestoreConfirm;
						Confirm.Reset();
						Confirm.DefaultButtons();
						Confirm.m_Tone = CUi::SConfirmPopupContext::ETone::DANGER;
						str_copy(Confirm.m_aMessage, Localize("Replace settings, binds and the listed cfg files, then restart? The current configuration will be backed up first."), sizeof(Confirm.m_aMessage));
						pUi->ShowPopupConfirm(pUi->MouseX(), pUi->MouseY(), &Confirm);
						State.m_RestorePending = pUi->IsPopupOpen(&Confirm);
						if(State.m_RestorePending)
						{
							State.m_LastRestoreFrame = Frame;
							pUi->RefreshPopupMenuSource(&Confirm, true, Frame);
						}
					}
				});
			}
			else if(HasPackages)
				Text("config-package-no-preview", Localize("Select a configuration package to preview its contents."), 2);
		}
		RowAction("config-package-actions", 1, [&](CUIRect Rect) {
			// 刷新改图标按钮：方形按钮与行高同高，文字动作吃掉剩余宽度。
			CUIRect RefreshRect, Rest;
			Rect.VSplitLeft(std::min(Rect.h, Rect.w), &RefreshRect, &Rest);
			Rest.VSplitLeft(std::min(ui_token::spacing::XS, Rest.w), nullptr, &Rest);
			static CButtonContainer s_RefreshIconButton;
			if(IconAction(&s_RefreshIconButton, "config-package-refresh", Localize("Refresh"), RefreshRect, EQmIcon::ARROW_ROTATE_RIGHT, FontIcons::FONT_ICON_ARROW_ROTATE_RIGHT))
				RefreshFiles(*pMenus->Storage(), *pUi);
			if(Button(9, "config-package-folder", Localize("Open package folder"), Rest))
			{
				IStorage &Storage = *pMenus->Storage();
				const char *pPath = qm_config_package::PACKAGE_DIRECTORY;
				if(!Storage.FolderExists(pPath, IStorage::TYPE_SAVE))
				{
					Storage.CreateFolder("qmclient", IStorage::TYPE_SAVE);
					Storage.CreateFolder(pPath, IStorage::TYPE_SAVE);
				}
				if(!Storage.FolderExists(pPath, IStorage::TYPE_SAVE) || !ViewPath(pPath))
					ShowOpenError(Localize("Failed to open the directory '%s'.", "Editor"), pPath);
			}
		});
		const std::string &ListError = State.m_Import ? State.m_PackageListError : State.m_CustomListError;
		if(!ListError.empty())
			Text("config-package-list-error", PackageStatus(ListError), 2);
		if(!State.m_Status.empty())
			Text("config-package-status", PackageStatus(State.m_Status), 2);
		if(!State.m_ResultPath.empty())
			RowAction("config-package-result", 1, [&](CUIRect Rect) { PathLabel(&State.m_ResultPath, Rect, State.m_ResultPath.c_str(), State.m_ResultPath.c_str()); });
	};
	const auto Render = Out.m_Render;
	Out.m_RenderMeasured = [Render](CUIRect &Content) { Render(Content); };
	Out.m_HasPendingPreLayoutInput = [ReadOnly] { return !ReadOnly && PackageUi().m_RestorePending; };
	qm_card_catalog::UseDeclaredModuleContent(Ctx, Out);
	return true;
}

void CMenus::PopupConfirmRestoreConfigPackage()
{
	auto &State = PackageUi();
	if(!State.m_PreviewValid)
		return;
	// 使用已预览的内存包，避免确认前文件变动使实际导入内容与预览不同。
	qm_config_package::CStorageFiles Files(*Storage());
	const std::string BackupPath = qm_config_package::NewPackagePath(Files, true);
	State.m_ResultPath.clear();
	std::string Error;
	if(!ConfigManager()->Save(true))
		Error = "Error saving settings";
	else if(qm_config_package::Restore(Files, State.m_Preview, BackupPath, Error, QMCLIENT_VERSION))
	{
		// 仅成功恢复并明确选择重启时，阻止退出阶段把旧内存配置写回刚恢复的文件。
		g_Config.m_ClSaveSettings = 0;
		Client()->Restart();
		return;
	}
	else if(!BackupPath.empty() && Storage()->FileExists(BackupPath.c_str(), IStorage::TYPE_SAVE))
		State.m_ResultPath = BackupPath;
	State.m_Status = Error;
	// 有备份时在失败弹窗里同时显示原因和备份路径。
	static CUi::SMessagePopupContext s_RestoreResult;
	if(State.m_ResultPath.empty())
		str_copy(s_RestoreResult.m_aMessage, PackageStatus(Error));
	else
		str_format(s_RestoreResult.m_aMessage, sizeof(s_RestoreResult.m_aMessage), "%s\n%s", PackageStatus(Error), State.m_ResultPath.c_str());
	s_RestoreResult.ErrorColor();
	Ui()->ShowPopupMessage(0.0f, 0.0f, &s_RestoreResult);
}
