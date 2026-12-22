#include "QmMediaDirectorySettings.h"

#include <base/fs.h>
#include <base/log.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/shared/config.h>
#include <engine/storage.h>

#include <game/client/QmUi/QmChoiceDialog.h>
#include <game/client/QmUi/QmToast.h>
#include <game/client/QmUi/SecondaryPanel.h>
#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiSurfaceText.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/media_directory_job.h>
#include <game/client/components/qmclient/media_drives.h>
#include <game/client/components/qmclient/media_migration.h>
#include <game/client/components/qmclient/media_paths.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace qm_media_directory
{
	namespace
	{
		using qmclient::media_paths::EKind;

		constexpr int NUM_KINDS = 4;

		EKind KindAt(int Index)
		{
			switch(Index)
			{
			case 0: return EKind::DEMOS;
			case 1: return EKind::VIDEOS;
			case 2: return EKind::SCREENSHOTS;
			default: return EKind::GHOSTS;
			}
		}

		const char *KindId(EKind Kind)
		{
			switch(Kind)
			{
			case EKind::DEMOS: return "demo";
			case EKind::VIDEOS: return "video";
			case EKind::SCREENSHOTS: return "screenshot";
			case EKind::GHOSTS: return "ghost";
			}
			return "demo";
		}

		const char *KindLabel(EKind Kind)
		{
			switch(Kind)
			{
			case EKind::DEMOS: return Localize("Demo directory");
			case EKind::VIDEOS: return Localize("Video directory");
			case EKind::SCREENSHOTS: return Localize("Screenshot directory");
			case EKind::GHOSTS: return Localize("Ghosts directory");
			}
			return "";
		}

		char *SettingBuffer(EKind Kind)
		{
			switch(Kind)
			{
			case EKind::DEMOS: return g_Config.m_QmDemoDirectory;
			case EKind::VIDEOS: return g_Config.m_QmVideoDirectory;
			case EKind::SCREENSHOTS: return g_Config.m_QmScreenshotDirectory;
			case EKind::GHOSTS: return g_Config.m_QmGhostDirectory;
			}
			return g_Config.m_QmDemoDirectory;
		}

		const char *SettingText(EKind Kind)
		{
			return qmclient::media_paths::DirectorySetting(g_Config, Kind);
		}

		std::string CurrentDirectory(CMenus *pMenus, EKind Kind)
		{
			return qmclient::media_paths::Directory(pMenus->Storage(), g_Config, Kind);
		}

		std::string AbsoluteDirectory(CMenus *pMenus, EKind Kind)
		{
			return qmclient::media_paths::CompletePath(pMenus->Storage(), CurrentDirectory(pMenus, Kind));
		}

		std::string DefaultDirectory(CMenus *pMenus, EKind Kind)
		{
			return qmclient::media_paths::CompletePath(pMenus->Storage(), qmclient::media_paths::DefaultDirectory(Kind));
		}

		bool DirectoryHasEntries(CMenus *pMenus, const std::string &Directory)
		{
			if(Directory.empty() || !pMenus->Storage()->FolderExists(Directory.c_str(), IStorage::TYPE_ABSOLUTE))
				return false;
			struct SContext
			{
				bool m_Found = false;
			} Context;
			pMenus->Storage()->ListDirectoryInfo(IStorage::TYPE_ABSOLUTE, Directory.c_str(), [](const CFsFileInfo *pInfo, int, int, void *pUser) {
				if(pInfo == nullptr || pInfo->m_pName == nullptr)
					return 0;
				if(str_comp(pInfo->m_pName, ".") == 0 || str_comp(pInfo->m_pName, "..") == 0)
					return 0;
				static_cast<SContext *>(pUser)->m_Found = true;
				return 1; }, &Context);
			return Context.m_Found;
		}

		std::string SettingForAbsolutePath(CMenus *pMenus, EKind Kind, const std::string &Absolute)
		{
			const std::string Default = DefaultDirectory(pMenus, Kind);
			if(!Default.empty() && qmclient::media_migration::EqualPath(Absolute, Default))
				return "";

			const std::string SaveRoot = qmclient::media_migration::StorageRoot(pMenus->Storage(), IStorage::TYPE_SAVE);
			if(!SaveRoot.empty() && !qmclient::media_migration::EqualPath(SaveRoot, Absolute) &&
				qmclient::media_migration::IsAncestorOrSame(SaveRoot, Absolute))
			{
				size_t Offset = SaveRoot.size();
				if(Offset < Absolute.size() && Absolute[Offset] == '/')
					++Offset;
				return Absolute.substr(Offset);
			}
			return Absolute;
		}

		void ApplySetting(CMenus *pMenus, EKind Kind, const std::string &Setting)
		{
			str_copy(SettingBuffer(Kind), Setting.c_str(), 512);
			if(pMenus->ConfigManager() != nullptr)
				pMenus->ConfigManager()->Save();

			if(Kind == EKind::GHOSTS)
			{
				pMenus->GameClient()->m_Ghost.UnloadAll();
				pMenus->GameClient()->m_RankGhost.OnGhostsUnloaded();
			}
		}

		struct SPendingRequest
		{
			bool m_Active = false;
			EKind m_Kind = EKind::DEMOS;
			std::string m_AbsolutePath;
		};

		struct SPendingMove
		{
			bool m_Active = false;
			bool m_SawDialog = false;
			EKind m_Kind = EKind::DEMOS;
			std::string m_From;
			std::string m_To;
			std::string m_Setting;
		};

		struct SState
		{
			SPendingRequest m_Request;
			SPendingMove m_Move;
			std::shared_ptr<qmclient::media_migration::CMigrateDirectoryJob> m_pJob;
			EKind m_JobKind = EKind::DEMOS;
			std::string m_JobSetting;
			std::string m_JobTarget;
		};

		SState gs_State;
		SQmChoiceDialogContext gs_MoveDialog;

		void StartMoveJob(CMenus *pMenus, EKind Kind, const std::string &From, const std::string &To, const std::string &Setting)
		{
			auto pJob = std::make_shared<qmclient::media_migration::CMigrateDirectoryJob>(pMenus->Storage(), From, To);
			if(!pMenus->GameClient()->Engine()->TryAddJob(pJob))
			{
				qm_ui::Toast(EQmToastKind::FAILED, Localize("Could not start the directory migration"));
				return;
			}
			gs_State.m_pJob = std::move(pJob);
			gs_State.m_JobKind = Kind;
			gs_State.m_JobSetting = Setting;
			gs_State.m_JobTarget = To;
		}

		void ShowMoveDialog(CMenus *pMenus, EKind Kind, const std::string &From, const std::string &To, const std::string &Setting)
		{
			gs_State.m_Move.m_Active = true;
			gs_State.m_Move.m_SawDialog = false;
			gs_State.m_Move.m_Kind = Kind;
			gs_State.m_Move.m_From = From;
			gs_State.m_Move.m_To = To;
			gs_State.m_Move.m_Setting = Setting;

			QmShowChoiceDialog(
				pMenus->QmSettingsUiContext("qm-media-directory-choice", pMenus->QmCurrentSettingsContentMetrics().m_UiScale),
				&gs_MoveDialog,
				Localize("Change directory"),
				Localize("This folder contains files. Choose whether to move them to the new directory."),
				Localize("From"),
				From.c_str(),
				Localize("To"),
				To.c_str(),
				Localize("Cancel"),
				Localize("Switch only"),
				Localize("Move and switch"));
		}

		void ProcessRequest(CMenus *pMenus)
		{
			if(!gs_State.m_Request.m_Active)
				return;
			SPendingRequest Request = std::move(gs_State.m_Request);
			gs_State.m_Request = {};

			const std::string Target = qmclient::media_migration::NormalizeAbsolutePath(Request.m_AbsolutePath);
			if(Target.empty() || !qmclient::media_migration::IsSafeMediaRoot(pMenus->Storage(), Target))
			{
				qm_ui::Toast(EQmToastKind::FAILED, Localize("This folder cannot be used as a media directory"));
				return;
			}

			const std::string From = AbsoluteDirectory(pMenus, Request.m_Kind);
			if(!From.empty())
			{
				if(qmclient::media_migration::EqualPath(From, Target))
				{
					qm_ui::Toast(EQmToastKind::INFO, Localize("This is already the current directory"));
					return;
				}
				if(qmclient::media_migration::PathsOverlap(From, Target))
				{
					qm_ui::Toast(EQmToastKind::FAILED, Localize("The new directory cannot be inside the old one, or contain it"));
					return;
				}
			}

			const std::string Setting = SettingForAbsolutePath(pMenus, Request.m_Kind, Target);
			if(From.empty() || !DirectoryHasEntries(pMenus, From))
			{
				ApplySetting(pMenus, Request.m_Kind, Setting);
				qm_ui::Toast(EQmToastKind::SUCCESS, Localize("Directory changed"));
				return;
			}
			if(!qmclient::media_migration::IsSafeMediaRoot(pMenus->Storage(), From))
			{
				qm_ui::Toast(EQmToastKind::FAILED, Localize("The old directory is not safe to migrate automatically"));
				return;
			}
			ShowMoveDialog(pMenus, Request.m_Kind, From, Target, Setting);
		}

		void PollMoveDialog(CMenus *pMenus)
		{
			if(!gs_State.m_Move.m_Active)
				return;
			if(pMenus->Ui()->IsPopupOpen(&gs_MoveDialog))
			{
				gs_State.m_Move.m_SawDialog = true;
				return;
			}
			if(!gs_State.m_Move.m_SawDialog)
				return;

			const SQmChoiceDialogContext::EResult Result = gs_MoveDialog.m_Result;
			gs_MoveDialog.m_Result = SQmChoiceDialogContext::EResult::UNSET;
			if(Result == SQmChoiceDialogContext::EResult::PRIMARY)
			{
				const SPendingMove Move = std::move(gs_State.m_Move);
				gs_State.m_Move = {};
				StartMoveJob(pMenus, Move.m_Kind, Move.m_From, Move.m_To, Move.m_Setting);
			}
			else if(Result == SQmChoiceDialogContext::EResult::SECONDARY)
			{
				const SPendingMove Move = std::move(gs_State.m_Move);
				gs_State.m_Move = {};
				ApplySetting(pMenus, Move.m_Kind, Move.m_Setting);
				qm_ui::Toast(EQmToastKind::SUCCESS, Localize("Directory changed"));
			}
			else
			{
				gs_State.m_Move = {};
				qm_ui::Toast(EQmToastKind::INFO, Localize("Directory unchanged"));
			}
		}

		void PollJob(CMenus *pMenus)
		{
			if(!gs_State.m_pJob || !gs_State.m_pJob->Finished())
				return;

			const qmclient::media_migration::SResult Result = gs_State.m_pJob->TakeResult();
			const EKind Kind = gs_State.m_JobKind;
			const std::string Setting = gs_State.m_JobSetting;
			gs_State.m_pJob.reset();

			if(Result.m_Success)
			{
				ApplySetting(pMenus, Kind, Setting);
				char aMessage[256];
				if(Result.m_RemovedDuplicates > 0)
					str_format(aMessage, sizeof(aMessage), Localize("Moved %d files and removed %d duplicates"), Result.m_MovedFiles, Result.m_RemovedDuplicates);
				else
					str_format(aMessage, sizeof(aMessage), Localize("Moved %d files to the new directory"), Result.m_MovedFiles);
				qm_ui::Toast(EQmToastKind::SUCCESS, aMessage);
			}
			else if(Result.m_Cancelled)
			{
				qm_ui::Toast(EQmToastKind::WARNING, Localize("Directory migration cancelled; the old directory is still active"));
			}
			else
			{
				char aMessage[384];
				str_format(aMessage, sizeof(aMessage),
					Localize("Directory unchanged: moved %d files, %d failed. Retry or choose another folder."),
					Result.m_MovedFiles, Result.m_Failed);
				qm_ui::Toast(EQmToastKind::FAILED, aMessage);
				if(!Result.m_Error.empty())
					log_warn("media_directory", "Migration failed: %s", Result.m_Error.c_str());
			}
		}

		class CQmMediaDirectoryPicker : public SPopupMenuId
		{
		public:
			CMenus *m_pMenus = nullptr;
			std::function<void(const std::string &)> m_OnChosen;
			std::string m_Path;
			std::vector<std::string> m_vEntries;
			std::vector<qmclient::media_drives::SDriveInfo> m_vDrives;
			bool m_DrivesRoot = true;
			int m_Selected = -1;
			CLineInputBuffered<IO_MAX_PATH_LENGTH> m_PathInput;
			CLineInputBuffered<64> m_NewFolderInput;
			CListBox m_ListBox;
			CButtonContainer m_CancelButton;
			CButtonContainer m_GoButton;
			CButtonContainer m_UseButton;
			CButtonContainer m_NewFolderButton;
			CButtonContainer m_CreateFolderButton;
			bool m_NewFolderActive = false;
			char m_aError[256] = "";

			static int ScanEntry(const CFsFileInfo *pInfo, int IsDir, int, void *pUser)
			{
				if(pInfo == nullptr || pInfo->m_pName == nullptr || !IsDir)
					return 0;
				if(str_comp(pInfo->m_pName, ".") == 0 || str_comp(pInfo->m_pName, "..") == 0)
					return 0;
				auto *pPicker = static_cast<CQmMediaDirectoryPicker *>(pUser);
				pPicker->m_vEntries.emplace_back(pInfo->m_pName);
				return 0;
			}

			static bool IsDriveRoot(const std::string &Path)
			{
#if defined(CONF_FAMILY_WINDOWS)
				return (Path.size() == 2 || (Path.size() == 3 && Path[2] == '/')) &&
				       Path[1] == ':' && std::isalpha(static_cast<unsigned char>(Path[0]));
#else
				(void)Path;
				return false;
#endif
			}

			static std::string ParentOf(const std::string &Path)
			{
				if(Path.empty() || Path == "/" || IsDriveRoot(Path))
					return {};
				std::string Trimmed = Path;
				if(Trimmed.size() > 1 && Trimmed.back() == '/')
					Trimmed.pop_back();
				// UNC 共享根本身就是浏览起点，再往上只有 \\server，不是可进入的目录。
				if(qmclient::media_migration::IsUncShareRoot(Trimmed))
					return {};
				const size_t Slash = Trimmed.rfind('/');
				if(Slash == std::string::npos)
					return {};
				if(Slash == 0)
					return "/";
				if(Slash == 2 && Trimmed[1] == ':')
					return Trimmed.substr(0, 3);
				return Trimmed.substr(0, Slash);
			}

			static std::string NormalizePickerPath(const char *pPath)
			{
				std::string Path = qmclient::media_migration::NormalizeAbsolutePath(pPath != nullptr ? pPath : "");
				if(IsDriveRoot(Path) && Path.size() == 2)
					Path += '/';
				return Path;
			}

			void Refresh()
			{
				m_vEntries.clear();
				m_Selected = -1;
				m_ListBox.ResetScroll();
				if(m_pMenus == nullptr)
					return;
				if(m_DrivesRoot)
				{
					m_vDrives = qmclient::media_drives::Enumerate();
					return;
				}
				m_vDrives.clear();
				// 盘符根也要能回到「此电脑」；Unix 的 / 是唯一根，不提供上一级。
				if(m_Path != "/")
					m_vEntries.emplace_back("..");
				m_pMenus->Storage()->ListDirectoryInfo(IStorage::TYPE_ABSOLUTE, m_Path.c_str(), ScanEntry, this);
				std::stable_sort(m_vEntries.begin() + (m_vEntries.empty() || m_vEntries.front() != ".." ? 0 : 1), m_vEntries.end(), [](const std::string &Left, const std::string &Right) {
					return str_comp_nocase(Left.c_str(), Right.c_str()) < 0;
				});
			}

			void Navigate(const std::string &Path)
			{
				if(Path.empty() || !fs_is_dir(Path.c_str()))
				{
					str_copy(m_aError, Localize("This folder does not exist"), sizeof(m_aError));
					return;
				}
				if(m_NewFolderActive)
				{
					m_NewFolderActive = false;
					m_NewFolderInput.Set("");
					if(m_pMenus != nullptr)
						m_pMenus->Ui()->ReleaseActiveTextInput(&m_NewFolderInput);
				}
				m_Path = Path;
				m_DrivesRoot = false;
				m_aError[0] = '\0';
				m_PathInput.Set(m_Path.c_str());
				Refresh();
			}

			void CreateFolder()
			{
				if(m_DrivesRoot)
				{
					str_copy(m_aError, Localize("Open a drive first"), sizeof(m_aError));
					return;
				}
				std::string Name = m_NewFolderInput.GetString();
				const size_t Begin = Name.find_first_not_of(' ');
				const size_t End = Name.find_last_not_of(' ');
				Name = Begin == std::string::npos ? std::string() : Name.substr(Begin, End - Begin + 1);
				if(Name.empty())
				{
					str_copy(m_aError, Localize("Enter a folder name"), sizeof(m_aError));
					return;
				}
				if(Name == "." || Name == ".." || Name.back() == '.' || Name.find_first_of("/\\:*?\"<>|") != std::string::npos)
				{
					str_copy(m_aError, Localize("The folder name contains invalid characters"), sizeof(m_aError));
					return;
				}
				const std::string Target = qmclient::media_migration::Join(m_Path, Name);
				if(Target.empty())
				{
					str_copy(m_aError, Localize("The folder path is too long"), sizeof(m_aError));
					return;
				}
				if(fs_is_dir(Target.c_str()))
				{
					str_copy(m_aError, Localize("A folder with that name already exists"), sizeof(m_aError));
					return;
				}
				if(fs_makedir(Target.c_str()) != 0 && !fs_is_dir(Target.c_str()))
				{
					str_copy(m_aError, Localize("Could not create the folder"), sizeof(m_aError));
					return;
				}
				m_NewFolderInput.Set("");
				Navigate(Target);
			}

			void EnterEntry(const std::string &Entry)
			{
				if(Entry == "..")
				{
					const std::string Parent = ParentOf(m_Path);
					if(Parent.empty())
					{
						if(m_NewFolderActive)
						{
							m_NewFolderActive = false;
							m_NewFolderInput.Set("");
							if(m_pMenus != nullptr)
								m_pMenus->Ui()->ReleaseActiveTextInput(&m_NewFolderInput);
						}
						m_DrivesRoot = true;
						m_Path.clear();
						m_PathInput.Set("");
						m_aError[0] = '\0';
						Refresh();
					}
					else
					{
						Navigate(Parent);
					}
					return;
				}
				if(!Entry.empty() && Entry.back() == '/')
				{
					Navigate(Entry);
					return;
				}
				Navigate(qmclient::media_migration::Join(m_Path, Entry));
			}

			void EnterDrive(int Index)
			{
				if(Index < 0 || Index >= (int)m_vDrives.size())
					return;
				Navigate(m_vDrives[Index].m_Root);
			}
		};

		CQmMediaDirectoryPicker gs_Picker;

		void DrawDriveRow(CMenus *pMenus, CUIRect Rect, const qmclient::media_drives::SDriveInfo &Drive, const SSettingsContentMetrics &Metrics)
		{
			const float Pad = std::max(2.0f, Metrics.m_LineSpacing * 0.35f);
			Rect.Margin(vec2(Pad, Pad), &Rect);
			const float BarHeight = std::max(3.0f, Metrics.m_LineSpacing * 0.28f);
			CUIRect Top, Bar, Info;
			Rect.HSplitTop(Metrics.m_LineHeight, &Top, &Rect);
			Rect.HSplitTop(std::max(1.0f, Metrics.m_LineSpacing * 0.15f), nullptr, &Rect);
			Rect.HSplitTop(BarHeight, &Bar, &Rect);
			Rect.HSplitTop(std::max(1.0f, Metrics.m_LineSpacing * 0.15f), nullptr, &Rect);
			Info = Rect;

			const float IconSize = std::min(Top.h, Metrics.m_LineHeight * 0.78f);
			CUIRect Icon = {Top.x, Top.y + (Top.h - IconSize) * 0.5f, IconSize, IconSize};
			Icon.Draw(ui_token::color::TINT_CONTROL_SELECTED, IGraphics::CORNER_ALL, ui_token::radius::SMALL_MENU);
			char aLetter[4] = {Drive.m_Root.empty() ? '?' : Drive.m_Root[0], ':', '\0'};
			pMenus->Ui()->DoLabel(&Icon, aLetter, Metrics.m_SmallSize, TEXTALIGN_MC);

			CUIRect NameRow = Top;
			NameRow.x = Icon.x + Icon.w + Metrics.m_LineSpacing * 0.5f;
			NameRow.w = std::max(0.0f, Top.x + Top.w - NameRow.x);
			CUIRect PercentRow;
			NameRow.VSplitRight(std::min(NameRow.w * 0.3f, Metrics.m_LineSpacing * 5.0f), &NameRow, &PercentRow);

			char aName[256];
			const char *pLabel = Drive.m_Label.empty() ? Localize("Local Disk") : Drive.m_Label.c_str();
			str_format(aName, sizeof(aName), "%s (%c:)", pLabel, Drive.m_Root.empty() ? '?' : Drive.m_Root[0]);
			SLabelProperties Props;
			Props.m_MaxWidth = NameRow.w;
			Props.m_DisallowNewline = true;
			Props.m_EllipsisAtEnd = true;
			Props.m_EnableWidthCheck = false;
			pMenus->Ui()->DoLabel(&NameRow, aName, Metrics.m_BodySize, TEXTALIGN_ML, Props);

			int Percent = 0;
			if(Drive.m_HasUsage && Drive.m_TotalBytes > 0)
			{
				const double Used = (double)(Drive.m_TotalBytes - std::min(Drive.m_FreeBytes, Drive.m_TotalBytes));
				Percent = (int)std::lround(100.0 * Used / (double)Drive.m_TotalBytes);
			}
			char aPercent[16];
			str_format(aPercent, sizeof(aPercent), "%d%%", Percent);
			pMenus->Ui()->DoLabel(&PercentRow, aPercent, Metrics.m_SmallSize, TEXTALIGN_MR);

			Bar.Draw(ui_token::color::SLIDER_TRACK, IGraphics::CORNER_ALL, ui_token::radius::PILL);
			if(Percent > 0)
			{
				CUIRect Fill = Bar;
				Fill.w = std::max(1.0f, Bar.w * std::clamp(Percent / 100.0f, 0.0f, 1.0f));
				Fill.Draw(ui_token::color::ACCENT_PRIMARY, IGraphics::CORNER_ALL, ui_token::radius::PILL);
			}

			if(Drive.m_HasUsage)
			{
				char aInfo[128];
				str_format(aInfo, sizeof(aInfo), Localize("%s free of %s"),
					qmclient::media_drives::FormatByteSize(Drive.m_FreeBytes).c_str(),
					qmclient::media_drives::FormatByteSize(Drive.m_TotalBytes).c_str());
				pMenus->Ui()->DoLabel(&Info, aInfo, Metrics.m_SmallSize, TEXTALIGN_ML, Props);
			}
		}

		CUi::EPopupMenuFunctionResult PopupDirectoryPicker(void *pContext, CUIRect View, bool Active)
		{
			auto *pPicker = static_cast<CQmMediaDirectoryPicker *>(pContext);
			CMenus *pMenus = pPicker->m_pMenus;
			if(pMenus == nullptr)
				return CUi::POPUP_CLOSE_CURRENT;

			const SSettingsContentMetrics Metrics = pMenus->QmCurrentSettingsContentMetrics();
			const SUiTheme Theme = ResolveConfiguredSecondaryPanelTheme();
			IUiContext Ctx = pMenus->QmSettingsUiContext("qm-media-directory-picker", Metrics.m_UiScale);
			Ctx.m_pTheme = &Theme;
			CUiScopedSurfaceText SurfaceText(pMenus->TextRender(), Theme.m_Surface);
			static ui_widget::SSecondaryPanelLabel s_Title;
			static CButtonContainer s_Close;
			ui_widget::CSecondaryPanel Panel(Ctx, View, Active,
				ui_widget::ResolveSecondaryPanelMetrics(pMenus->Ui()->Screen()->w, ESettingsSecondaryPanelKind::LIBRARY, Metrics.m_UiScale), {});
			if(Panel.Header(s_Title, s_Close, Localize("Choose folder")))
				return CUi::POPUP_CLOSE_CURRENT;
			View = Panel.ContentRect();

			CUIRect PathRow, List, Footer, ErrorRow;
			View.HSplitTop(Metrics.m_LineHeight, &PathRow, &View);
			View.HSplitTop(Metrics.m_LineSpacing, nullptr, &View);
			const float NewFolderHeight = pPicker->m_NewFolderActive ? Metrics.m_LineHeight + Metrics.m_LineSpacing : 0.0f;
			View.HSplitBottom(Metrics.m_ButtonHeight + NewFolderHeight, &View, &Footer);
			View.HSplitBottom(Metrics.m_SmallSize + Metrics.m_LineSpacing, &View, &ErrorRow);
			List = View;

			CUIRect Input, Go;
			PathRow.VSplitRight(std::min(PathRow.w * 0.28f, Metrics.m_ButtonHeight * 2.0f), &Input, &Go);
			PathRow = Input;
			ui_widget::SInputFieldOptions InputOptions;
			InputOptions.m_FontSize = Metrics.m_BodySize;
			InputOptions.m_pPlaceholder = Localize("Type a folder path");
			InputOptions.m_Clearable = true;
			ui_widget::InputField(Ctx, &pPicker->m_PathInput, PathRow, InputOptions);
			const bool GoPressed = ui_widget::SecondaryButton(Ctx, &pPicker->m_GoButton, Localize("Go"), Go, !Active);
			const bool EnterPressed = Active && CLineInput::GetActiveInput() == &pPicker->m_PathInput && pMenus->Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER);
			if(Active && (GoPressed || EnterPressed))
				pPicker->Navigate(CQmMediaDirectoryPicker::NormalizePickerPath(pPicker->m_PathInput.GetString()));

			SLabelProperties SingleLine;
			SingleLine.m_MaxWidth = View.w;
			SingleLine.m_DisallowNewline = true;
			SingleLine.m_EllipsisAtEnd = true;
			SingleLine.m_EnableWidthCheck = false;
			if(pPicker->m_aError[0] != '\0')
			{
				pMenus->TextRender()->TextColor(ui_token::color::DANGER);
				pMenus->Ui()->DoLabel(&ErrorRow, pPicker->m_aError, Metrics.m_SmallSize, TEXTALIGN_ML, SingleLine);
				pMenus->TextRender()->TextColor(pMenus->TextRender()->DefaultTextColor());
			}
			else
			{
				pMenus->Ui()->DoLabel(&ErrorRow, pPicker->m_DrivesRoot ? Localize("This PC") : pPicker->m_Path.c_str(), Metrics.m_SmallSize, TEXTALIGN_ML, SingleLine);
			}

			CListBox &ListBox = pPicker->m_ListBox;
			ListBox.SetActive(Active);
			ListBox.SetWheelOwnerPriority(EUiWheelOwnerPriority::POPUP);
			ListBox.SetScrollProfile(EQmScrollProfile::POPUP_LIST);
			const float DriveRowHeight = Metrics.m_LineHeight * 3.0f;
			const int NumRows = pPicker->m_DrivesRoot ? (int)pPicker->m_vDrives.size() : (int)pPicker->m_vEntries.size();
			ListBox.DoStart(pPicker->m_DrivesRoot ? DriveRowHeight : Metrics.m_LineHeight, NumRows, 1, 3, pPicker->m_Selected, &List, false);
			for(int Index = 0; Index < NumRows; ++Index)
			{
				const void *pItemId = pPicker->m_DrivesRoot ? (const void *)&pPicker->m_vDrives[Index] : (const void *)&pPicker->m_vEntries[Index];
				const CListboxItem Item = ListBox.DoNextItem(pItemId, Index == pPicker->m_Selected);
				if(!Item.m_Visible)
					continue;
				if(pPicker->m_DrivesRoot)
				{
					DrawDriveRow(pMenus, Item.m_ContentRect, pPicker->m_vDrives[Index], Metrics);
					continue;
				}
				const std::string &Entry = pPicker->m_vEntries[Index];
				char aLabel[IO_MAX_PATH_LENGTH + 2];
				str_format(aLabel, sizeof(aLabel), "%s%s", Entry.c_str(), Entry == ".." || (!Entry.empty() && Entry.back() == '/') ? "" : "/");
				SingleLine.m_MaxWidth = Item.m_ContentRect.w;
				pMenus->Ui()->DoLabel(&Item.m_ContentRect, aLabel, Metrics.m_BodySize, TEXTALIGN_ML, SingleLine);
			}
			const int Selected = ListBox.DoEnd();
			pPicker->m_Selected = Selected >= 0 && Selected < NumRows ? Selected : -1;
			if(NumRows == 0)
				pMenus->Ui()->DoLabel(&List, pPicker->m_DrivesRoot ? Localize("No drives found") : Localize("No subfolders"), Metrics.m_BodySize, TEXTALIGN_MC);
			if(Active && pPicker->m_Selected >= 0)
			{
				if(ListBox.WasItemActivated())
				{
					if(pPicker->m_DrivesRoot)
						pPicker->EnterDrive(pPicker->m_Selected);
					else
						pPicker->EnterEntry(pPicker->m_vEntries[pPicker->m_Selected]);
				}
				else if(ListBox.WasItemSelected())
				{
					if(pPicker->m_DrivesRoot)
					{
						// 盘符根不能直接作为媒体目录，但单击盘符就进入它，避免
						// “选中了盘符却没反应”后直接点“使用此文件夹”。
						pPicker->EnterDrive(pPicker->m_Selected);
					}
					else
					{
						// 单击文件夹只更新目标路径，双击才进入；这样紧接着点
						// “使用此文件夹”会选中当前高亮的文件夹，而不是旧路径。
						const std::string &Entry = pPicker->m_vEntries[pPicker->m_Selected];
						if(Entry == "..")
						{
							const std::string Parent = CQmMediaDirectoryPicker::ParentOf(pPicker->m_Path);
							pPicker->m_PathInput.Set(Parent.c_str());
						}
						else
						{
							const std::string Target = qmclient::media_migration::Join(pPicker->m_Path, Entry);
							if(!Target.empty())
								pPicker->m_PathInput.Set(Target.c_str());
						}
					}
				}
			}

			CUIRect NewFolderRow, ButtonRow;
			if(pPicker->m_NewFolderActive)
			{
				Footer.HSplitTop(Metrics.m_LineHeight, &NewFolderRow, &Footer);
				Footer.HSplitTop(Metrics.m_LineSpacing, nullptr, &Footer);
			}
			ButtonRow = Footer;

			if(pPicker->m_NewFolderActive)
			{
				CUIRect CreateRect;
				const float CreateWidth = std::min(NewFolderRow.w * 0.3f, Metrics.m_ButtonHeight * 2.5f);
				NewFolderRow.VSplitRight(CreateWidth, &NewFolderRow, &CreateRect);
				NewFolderRow.w = std::max(0.0f, NewFolderRow.w - Metrics.m_LineSpacing * 0.5f);
				ui_widget::SInputFieldOptions FolderOptions;
				FolderOptions.m_FontSize = Metrics.m_BodySize;
				FolderOptions.m_pPlaceholder = Localize("Folder name");
				FolderOptions.m_Clearable = true;
				ui_widget::InputField(Ctx, &pPicker->m_NewFolderInput, NewFolderRow, FolderOptions);
				const bool CreatePressed = ui_widget::SecondaryButton(Ctx, &pPicker->m_CreateFolderButton, Localize("Create"), CreateRect, !Active);
				const bool CreateEnter = Active && CLineInput::GetActiveInput() == &pPicker->m_NewFolderInput && pMenus->Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER);
				if(Active && (CreatePressed || CreateEnter))
					pPicker->CreateFolder();
			}

			CUIRect NewRect, CancelRect, UseRect;
			ButtonRow.VSplitMid(&NewRect, &UseRect, Metrics.m_LineSpacing);
			NewRect.VSplitMid(&NewRect, &CancelRect, Metrics.m_LineSpacing);
			if(ui_widget::SecondaryButton(Ctx, &pPicker->m_NewFolderButton, Localize("New folder"), NewRect, !Active || pPicker->m_DrivesRoot))
			{
				pPicker->m_NewFolderActive = true;
				pPicker->m_aError[0] = '\0';
				pPicker->m_NewFolderInput.Activate(EInputPriority::UI);
				pPicker->m_NewFolderInput.SelectAll();
			}
			if(ui_widget::SecondaryButton(Ctx, &pPicker->m_CancelButton, Localize("Cancel"), CancelRect, !Active))
			{
				pMenus->Ui()->ReleaseActiveTextInput(&pPicker->m_PathInput);
				pMenus->Ui()->ReleaseActiveTextInput(&pPicker->m_NewFolderInput);
				return CUi::POPUP_CLOSE_CURRENT;
			}
			if(Active && pMenus->Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE))
			{
				if(pPicker->m_NewFolderActive)
				{
					pPicker->m_NewFolderActive = false;
					pPicker->m_NewFolderInput.Set("");
					pMenus->Ui()->ReleaseActiveTextInput(&pPicker->m_NewFolderInput);
				}
				else
				{
					pMenus->Ui()->ReleaseActiveTextInput(&pPicker->m_PathInput);
					return CUi::POPUP_CLOSE_CURRENT;
				}
			}
			if(ui_widget::PrimaryButton(Ctx, &pPicker->m_UseButton, Localize("Use this folder"), UseRect, !Active))
			{
				const std::string Chosen = CQmMediaDirectoryPicker::NormalizePickerPath(pPicker->m_PathInput.GetString());
				if(Chosen.empty() || !fs_is_dir(Chosen.c_str()))
				{
					str_copy(pPicker->m_aError, Localize("This folder does not exist"), sizeof(pPicker->m_aError));
					return CUi::POPUP_KEEP_OPEN;
				}
				if(pPicker->m_OnChosen)
					pPicker->m_OnChosen(Chosen);
				pMenus->Ui()->ReleaseActiveTextInput(&pPicker->m_PathInput);
				pMenus->Ui()->ReleaseActiveTextInput(&pPicker->m_NewFolderInput);
				return CUi::POPUP_CLOSE_CURRENT;
			}
			return CUi::POPUP_KEEP_OPEN;
		}

		void OpenDirectory(CMenus *pMenus, EKind Kind)
		{
			const std::string Directory = CurrentDirectory(pMenus, Kind);
			if(Directory.empty())
			{
				qm_ui::Toast(EQmToastKind::FAILED, Localize("The configured directory is invalid"));
				return;
			}
			const int StorageType = fs_is_relative_path(Directory.c_str()) ? IStorage::TYPE_SAVE : IStorage::TYPE_ABSOLUTE;
			char aComplete[IO_MAX_PATH_LENGTH];
			pMenus->Storage()->GetCompletePath(StorageType, Directory.c_str(), aComplete, sizeof(aComplete));
			std::string Probe = aComplete;
			if(Probe.empty())
				return;
			if(Probe.back() != '/')
				Probe += '/';
			Probe += ".qm_media_directory_probe";
			fs_makedir_rec_for(Probe.c_str());
			pMenus->Client()->ViewFile(aComplete);
		}

	} // namespace

	void ChooseFolder(CMenus *pMenus, const std::string &Initial, std::function<void(const std::string &)> OnChosen)
	{
		gs_Picker.m_pMenus = pMenus;
		gs_Picker.m_OnChosen = std::move(OnChosen);
		gs_Picker.m_DrivesRoot = true;
		gs_Picker.m_Path.clear();
		gs_Picker.m_PathInput.Set("");
		gs_Picker.m_NewFolderActive = false;
		gs_Picker.m_NewFolderInput.Set("");
		gs_Picker.m_aError[0] = '\0';
		gs_Picker.m_Selected = -1;
		if(!Initial.empty() && fs_is_dir(Initial.c_str()))
			gs_Picker.Navigate(Initial);
		else
			gs_Picker.Refresh();

		const CUIRect Screen = *pMenus->Ui()->Screen();
		const float Width = std::max(0.0f, std::min(560.0f, Screen.w - 20.0f));
		const float Height = std::max(0.0f, std::min(420.0f, Screen.h - 20.0f));
		auto Props = ui_widget::SecondaryPanelProperties();
		Props.m_OnClosed = [pMenus] {
			gs_Picker.m_OnChosen = {};
			pMenus->Ui()->ReleaseActiveTextInput(&gs_Picker.m_PathInput);
			pMenus->Ui()->ReleaseActiveTextInput(&gs_Picker.m_NewFolderInput);
		};
		pMenus->Ui()->DoPopupMenu(&gs_Picker, Screen.x + (Screen.w - Width) * 0.5f, Screen.y + (Screen.h - Height) * 0.5f,
			Width, Height, &gs_Picker, PopupDirectoryPicker, Props);
	}

	void Poll(CMenus *pMenus)
	{
		ProcessRequest(pMenus);
		PollMoveDialog(pMenus);
		PollJob(pMenus);
	}

	void Render(CMenus *pMenus, CSettingsContentLayoutFlow &Flow, const SSettingsContentMetrics &Metrics, const IUiContext &Ctx)
	{
		const bool Migrating = gs_State.m_pJob != nullptr;
		static CLineInputBuffered<IO_MAX_PATH_LENGTH> s_aDirectoryInputs[NUM_KINDS];
		static CButtonContainer s_aChangeButtons[NUM_KINDS];
		static CButtonContainer s_aOpenButtons[NUM_KINDS];
		static CButtonContainer s_aResetButtons[NUM_KINDS];
		float WidestLabel = 0.0f;
		for(int Index = 0; Index < NUM_KINDS; ++Index)
			WidestLabel = std::max(WidestLabel, pMenus->TextRender()->TextWidth(Metrics.m_BodySize, KindLabel(KindAt(Index)), -1, -1.0f));
		for(int Index = 0; Index < NUM_KINDS; ++Index)
		{
			const EKind Kind = KindAt(Index);
			const std::string Id = std::string("general-") + KindId(Kind) + "-directory";
			CUIRect Row;
			if(Flow.Control(Id.c_str(), Metrics.m_LineHeight, Row, ui_token::settings::RowGap(Metrics.m_LineSpacing)))
			{
				const float ButtonSize = std::min(Row.h, Metrics.m_ButtonHeight);
				const float ButtonGap = std::max(2.0f, Metrics.m_LineSpacing * 0.25f);
				const float ButtonsWidth = ButtonSize * 3.0f + ButtonGap * 2.0f;
				const float MaxLabelWidth = std::max(0.0f, Row.w - ButtonsWidth - Metrics.m_LineSpacing - 80.0f);
				const float LabelWidth = std::min(MaxLabelWidth, WidestLabel + Metrics.m_LineSpacing);
				CUIRect LabelRect, InputRect, ButtonsRect;
				Row.VSplitLeft(LabelWidth, &LabelRect, &InputRect);
				LabelRect.VSplitRight(std::min(LabelWidth, Metrics.m_LineSpacing), &LabelRect, nullptr);
				InputRect.VSplitRight(ButtonsWidth, &InputRect, &ButtonsRect);
				InputRect.VSplitRight(Metrics.m_LineSpacing * 0.5f, &InputRect, nullptr);
				SLabelProperties LabelProps;
				LabelProps.m_MaxWidth = LabelRect.w;
				LabelProps.m_EllipsisAtEnd = true;
				if(LabelRect.w > 0.0f)
					pMenus->Ui()->DoLabel(&LabelRect, KindLabel(Kind), Metrics.m_BodySize, TEXTALIGN_ML, LabelProps);

				CLineInputBuffered<IO_MAX_PATH_LENGTH> &Input = s_aDirectoryInputs[Index];
				const std::string Absolute = AbsoluteDirectory(pMenus, Kind);
				const bool InputActive = CLineInput::GetActiveInput() == &Input;
				if(!InputActive && str_comp(Input.GetString(), Absolute.c_str()) != 0)
					Input.Set(Absolute.c_str());
				ui_widget::SInputFieldOptions InputOptions;
				InputOptions.m_FontSize = Metrics.m_BodySize;
				InputOptions.m_pPlaceholder = Localize("Invalid path");
				InputOptions.m_Clearable = true;
				ui_widget::InputField(Ctx, &Input, InputRect, InputOptions);
				if(InputActive && pMenus->Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER))
				{
					const std::string Entered = qmclient::media_paths::CompletePath(pMenus->Storage(), Input.GetString());
					pMenus->Ui()->ReleaseActiveTextInput(&Input);
					if(Entered.empty())
						qm_ui::Toast(EQmToastKind::FAILED, Localize("This folder does not exist"));
					else
					{
						gs_State.m_Request.m_Active = true;
						gs_State.m_Request.m_Kind = Kind;
						gs_State.m_Request.m_AbsolutePath = Entered;
					}
				}

				const auto IconAction = [pMenus](CButtonContainer *pButton, const char *pId, const char *pTooltip, const CUIRect &Rect, EQmIcon Icon, const char *pFallback, bool Enabled) {
					const bool Clicked = pMenus->Ui()->DoButton_QmIcon(pButton, Icon, pFallback, 0, &Rect, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, Enabled) != 0;
					pMenus->GameClient()->m_Tooltips.DoToolTipForRect(pId, &Rect, pTooltip);
					return Clicked && Enabled;
				};
				CUIRect ChangeRect, OpenRect, ResetRect;
				ButtonsRect.VSplitLeft(ButtonSize, &ChangeRect, &ButtonsRect);
				ButtonsRect.VSplitLeft(ButtonGap, nullptr, &ButtonsRect);
				ButtonsRect.VSplitLeft(ButtonSize, &OpenRect, &ButtonsRect);
				ButtonsRect.VSplitLeft(ButtonGap, nullptr, &ButtonsRect);
				ResetRect = ButtonsRect;
				if(IconAction(&s_aChangeButtons[Index], (Id + "-change").c_str(), Localize("Change..."), ChangeRect, EQmIcon::PENCIL, FontIcons::FONT_ICON_PENCIL, !Migrating))
					ChooseFolder(pMenus, {}, [Kind](const std::string &Chosen) {
						gs_State.m_Request.m_Active = true;
						gs_State.m_Request.m_Kind = Kind;
						gs_State.m_Request.m_AbsolutePath = Chosen;
					});
				if(IconAction(&s_aOpenButtons[Index], (Id + "-open").c_str(), Localize("Open"), OpenRect, EQmIcon::FOLDER_OPEN, FontIcons::FONT_ICON_FOLDER_OPEN, !Migrating))
					OpenDirectory(pMenus, Kind);
				const bool CanReset = !Migrating && SettingText(Kind)[0] != '\0';
				if(IconAction(&s_aResetButtons[Index], (Id + "-reset").c_str(), Localize("Reset"), ResetRect, EQmIcon::ARROW_ROTATE_LEFT, FontIcons::FONT_ICON_ARROW_ROTATE_LEFT, CanReset))
				{
					gs_State.m_Request.m_Active = true;
					gs_State.m_Request.m_Kind = Kind;
					gs_State.m_Request.m_AbsolutePath = DefaultDirectory(pMenus, Kind);
				}
			}
		}

		if(Migrating)
		{
			const auto &Progress = gs_State.m_pJob->Progress();
			char aStatus[256];
			str_format(aStatus, sizeof(aStatus), Localize("Moving files... %d moved, %d failed"),
				Progress.m_MovedFiles.load(), Progress.m_Failed.load());
			CUIRect StatusRow, CancelRow;
			if(Flow.Control("general-directory-migration-status", Metrics.m_LineHeight, StatusRow, Metrics.m_SectionGap))
				pMenus->Ui()->DoLabel(&StatusRow, aStatus, Metrics.m_BodySize, TEXTALIGN_ML);
			if(Flow.Control("general-directory-migration-cancel", Metrics.m_ButtonHeight, CancelRow))
			{
				static CButtonContainer s_CancelMigration;
				if(pMenus->DoSettingsButton_Menu(CMenus::SETTINGS_GENERAL, -1, -1, &s_CancelMigration, "general-directory-migration-cancel", Localize("Cancel move"), 0, &CancelRow, Metrics))
					gs_State.m_pJob->Abort();
			}
		}
	}
} // namespace qm_media_directory
