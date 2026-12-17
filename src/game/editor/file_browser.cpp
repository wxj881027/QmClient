/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */

#include "file_browser.h"

#include "editor_workspace.h"

#include <engine/keys.h>
#include <engine/sound.h>
#include <engine/storage.h>

#include <game/client/qm_icon.h>
#include <game/editor/editor.h>
#include <game/localization.h>

using namespace FontIcons;

static constexpr const char *FILETYPE_EXTENSIONS[] = {
	".map",
	".png",
	".opus"};

void CFileBrowser::ShowFileDialog(
	int StorageType, EFileType FileType,
	const char *pTitle, const char *pButtonText,
	const char *pInitialPath, const char *pInitialFilename,
	FFileDialogOpenCallback pfnOpenCallback, void *pOpenCallbackUser)
{
	m_StorageType = StorageType;
	m_FileType = FileType;
	if(m_StorageType == IStorage::TYPE_ALL)
	{
		int NumStoragesWithFolder = 0;
		for(int CheckStorageType = IStorage::TYPE_SAVE; CheckStorageType < Storage()->NumPaths(); ++CheckStorageType)
		{
			if(Storage()->FolderExists(pInitialPath, CheckStorageType))
			{
				NumStoragesWithFolder++;
			}
		}
		m_MultipleStorages = NumStoragesWithFolder > 1;
	}
	else
	{
		m_MultipleStorages = false;
	}
	m_SaveAction = m_StorageType == IStorage::TYPE_SAVE;

	Ui()->ClosePopupMenus();
	str_copy(m_aTitle, pTitle);
	str_copy(m_aButtonText, pButtonText);
	m_pfnOpenCallback = pfnOpenCallback;
	m_pOpenCallbackUser = pOpenCallbackUser;
	m_ShowingRoot = false;
	str_copy(m_aInitialFolder, pInitialPath);
	str_copy(m_aCurrentFolder, pInitialPath);
	m_aCurrentLink[0] = '\0';
	m_pCurrentPath = m_aCurrentFolder;
	m_FilenameInput.Set(pInitialFilename);
	m_FilterInput.Clear();
	dbg_assert(m_PreviewState == EPreviewState::UNLOADED, "Preview was not unloaded before showing file dialog");
	m_ListBox.Reset();

	FilelistPopulate(m_StorageType, false);

	if(m_SaveAction)
	{
		Ui()->SetActiveItem(&m_FilenameInput);
		if(!m_FilenameInput.IsEmpty())
		{
			UpdateSelectedIndex(m_FilenameInput.GetString());
		}
	}
	else
	{
		Ui()->SetActiveItem(&m_FilterInput);
		UpdateFilenameInput();
	}

	Editor()->m_Dialog = DIALOG_FILE;
}

void CFileBrowser::Render()
{
	if(Editor()->m_Dialog != DIALOG_FILE)
	{
		return;
	}

	Ui()->MapScreen();
	CUIRect View = *Ui()->Screen();
	CUIRect Preview = {0.0f, 0.0f, 0.0f, 0.0f};
	const float OriginalWidth = View.w;
	const float OriginalHeight = View.h;

	// Prevent UI elements below the file browser from being activated.
	Ui()->SetHotItem(this);

	View.Draw(ui_token::color::SURFACE_SHADOW, IGraphics::CORNER_NONE, ui_token::radius::NONE);
	View.VMargin(std::clamp((View.w - 640.0f) * 0.5f, EditorWorkspace::INSET, 150.0f), &View);
	View.HMargin(50.0f, &View);
	EditorWorkspace::Dock(Editor(), View);
	View.Margin(2 * EditorWorkspace::INSET, &View);

	CUIRect Title, FileBox, FileBoxLabel, ButtonBar, PathBox;
	View.HSplitTop(EditorWorkspace::TAB, &Title, &View);
	View.HSplitTop(5.0f, nullptr, &View);
	View.HSplitBottom(EditorWorkspace::TAB, &View, &ButtonBar);
	View.HSplitBottom(5.0f, &View, nullptr);
	View.HSplitBottom(15.0f, &View, &PathBox);
	View.HSplitBottom(5.0f, &View, nullptr);
	View.HSplitBottom(EditorWorkspace::TAB, &View, &FileBox);
	FileBox.VSplitLeft(55.0f, &FileBoxLabel, &FileBox);
	View.HSplitBottom(5.0f, &View, nullptr);
	if(CanPreviewFile())
	{
		View.VSplitMid(&View, &Preview);
	}

	// Title bar sort buttons
	if(!m_ShowingRoot)
	{
		CUIRect ButtonTimeModified, ButtonFilename;
		Title.VSplitRight(m_ListBox.ScrollbarWidthMax(), &Title, nullptr);
		Title.VSplitRight(90.0f, &Title, &ButtonTimeModified);
		Title.VSplitRight(5.0f, &Title, nullptr);
		Title.VSplitRight(90.0f, &Title, &ButtonFilename);
		Title.VSplitRight(5.0f, &Title, nullptr);

		static constexpr const char *SORT_INDICATORS[] = {"", "▲", "▼"};

		char aLabelButtonSortTimeModified[64];
		str_format(aLabelButtonSortTimeModified, sizeof(aLabelButtonSortTimeModified), Localize("Time modified %s", "Editor"), SORT_INDICATORS[(int)m_SortByTimeModified]);
		if(Editor()->DoButton_Editor(&m_ButtonSortTimeModifiedId, aLabelButtonSortTimeModified, 0, &ButtonTimeModified, BUTTONFLAG_LEFT, Localize("Sort by time modified.", "Editor")))
		{
			if(m_SortByTimeModified == ESortDirection::ASCENDING)
			{
				m_SortByTimeModified = ESortDirection::DESCENDING;
			}
			else if(m_SortByTimeModified == ESortDirection::DESCENDING)
			{
				m_SortByTimeModified = ESortDirection::NEUTRAL;
			}
			else
			{
				m_SortByTimeModified = ESortDirection::ASCENDING;
			}

			RefreshFilteredFileList();
		}

		char aLabelButtonSortFilename[64];
		str_format(aLabelButtonSortFilename, sizeof(aLabelButtonSortFilename), Localize("Filename %s", "Editor"), SORT_INDICATORS[(int)m_SortByFilename]);
		if(Editor()->DoButton_Editor(&m_ButtonSortFilenameId, aLabelButtonSortFilename, 0, &ButtonFilename, BUTTONFLAG_LEFT, Localize("Sort by filename.", "Editor")))
		{
			if(m_SortByFilename == ESortDirection::DESCENDING)
			{
				m_SortByFilename = ESortDirection::ASCENDING;
				m_SortByTimeModified = ESortDirection::NEUTRAL;
			}
			else
			{
				m_SortByFilename = ESortDirection::DESCENDING;
				m_SortByTimeModified = ESortDirection::NEUTRAL;
			}

			RefreshFilteredFileList();
		}
	}

	// Title
	Title.Draw(EditorWorkspace::Accent().WithAlpha(0.12f), IGraphics::CORNER_ALL, ui_token::radius::SMALL_MENU);
	Title.VMargin(10.0f, &Title);
	EditorWorkspace::Label(Editor(), Title, m_aTitle, true);

	// Current path
	if(m_SelectedFileIndex >= 0 && m_vpFilteredFileList[m_SelectedFileIndex]->m_StorageType >= IStorage::TYPE_SAVE)
	{
		char aPath[IO_MAX_PATH_LENGTH];
		Storage()->GetCompletePath(m_vpFilteredFileList[m_SelectedFileIndex]->m_StorageType, m_pCurrentPath, aPath, sizeof(aPath));
		char aPathLabel[128 + IO_MAX_PATH_LENGTH];
		str_format(aPathLabel, sizeof(aPathLabel), Localize("Current path: %s", "Editor"), aPath);
		Ui()->DoLabel(&PathBox, aPathLabel, 10.0f, TEXTALIGN_ML, {.m_MaxWidth = PathBox.w, .m_EllipsisAtEnd = true});
	}

	m_ListBox.SetActive(!Ui()->IsPopupOpen() && (!m_SaveAction || !m_FilenameInput.IsActive()));

	// 输入框在确认时会释放焦点，先保留本帧属于文件名输入框的提交事件。
	const bool SubmitFilename = m_SaveAction && m_FilenameInput.IsActive() && !Ui()->IsPopupOpen() && Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER);

	// Filename/filter input
	if(m_SaveAction)
	{
		// Filename input when saving
		Ui()->DoLabel(&FileBoxLabel, Localize("Filename:", "Editor"), 10.0f, TEXTALIGN_ML);
		if(Ui()->DoEditBox(&m_FilenameInput, &FileBox, 10.0f))
		{
			UpdateSelectedIndex(m_FilenameInput.GetString());
		}
	}
	else
	{
		// Filter input when loading
		Ui()->DoLabel(&FileBoxLabel, Localize("Search:", "Editor"), 10.0f, TEXTALIGN_ML);
		if(Input()->KeyPress(KEY_F) && Input()->ModifierIsPressed())
		{
			Ui()->SetActiveItem(&m_FilterInput);
			m_FilterInput.SelectAll();
		}
		if(Ui()->DoClearableEditBox(&m_FilterInput, &FileBox, 10.0f))
		{
			RefreshFilteredFileList();
			if(m_vpFilteredFileList.empty())
			{
				m_SelectedFileIndex = -1;
			}
			else if(m_SelectedFileIndex == -1 ||
				(!m_FilterInput.IsEmpty() && !str_find_nocase(m_vpFilteredFileList[m_SelectedFileIndex]->m_aDisplayName, m_FilterInput.GetString())))
			{
				m_SelectedFileIndex = -1;
				for(size_t i = 0; i < m_vpFilteredFileList.size(); i++)
				{
					if(str_find_nocase(m_vpFilteredFileList[i]->m_aDisplayName, m_FilterInput.GetString()))
					{
						m_SelectedFileIndex = i;
						break;
					}
				}
				if(m_SelectedFileIndex == -1)
				{
					m_SelectedFileIndex = 0;
				}
			}
			str_copy(m_aSelectedFileDisplayName, m_SelectedFileIndex >= 0 ? m_vpFilteredFileList[m_SelectedFileIndex]->m_aDisplayName : "");
			UpdateFilenameInput();
			m_ListBox.ScrollToSelected();
			ResetPreview();
		}
	}

	// File preview
	if(m_SelectedFileIndex >= 0 && CanPreviewFile())
	{
		UpdateFilePreview();
		Preview.Margin(10.0f, &Preview);
		RenderFilePreview(Preview);
	}

	// File list
	m_ListBox.DoStart(EditorWorkspace::ROW, (int)m_vpFilteredFileList.size(), 1, 5, m_SelectedFileIndex, &View, false, IGraphics::CORNER_ALL);

	for(size_t i = 0; i < m_vpFilteredFileList.size(); i++)
	{
		const CListboxItem Item = m_ListBox.DoNextItem(m_vpFilteredFileList[i], m_SelectedFileIndex >= 0 && (size_t)m_SelectedFileIndex == i);
		if(!Item.m_Visible)
		{
			continue;
		}

		CUIRect Button, FileIcon, TimeModified;
		Item.m_Rect.VMargin(2.0f, &Button);
		Button.VSplitLeft(Button.h, &FileIcon, &Button);
		Button.VSplitLeft(5.0f, nullptr, &Button);
		Button.VSplitRight(100.0f, &Button, &TimeModified);
		Button.VSplitRight(5.0f, &Button, nullptr);

		const char *pFileIconFallback = nullptr;
		const EQmIcon FileIconType = DetermineFileQmIcon(m_vpFilteredFileList[i], &pFileIconFallback);
		Ui()->DoLabel_QmIcon(&FileIcon, FileIconType, pFileIconFallback, 12.0f, TEXTALIGN_ML);

		Ui()->DoLabel(&Button, m_vpFilteredFileList[i]->m_aDisplayName, 10.0f, TEXTALIGN_ML, {.m_MaxWidth = Button.w, .m_EllipsisAtEnd = true, .m_pTooltipId = m_vpFilteredFileList[i]});

		if(!m_vpFilteredFileList[i]->m_IsLink && str_comp(m_vpFilteredFileList[i]->m_aFilename, "..") != 0)
		{
			char aLabelTimeModified[64];
			str_timestamp_ex(m_vpFilteredFileList[i]->m_TimeModified, aLabelTimeModified, sizeof(aLabelTimeModified), "%d.%m.%Y %H:%M");
			Ui()->DoLabel(&TimeModified, aLabelTimeModified, 10.0f, TEXTALIGN_MR);
		}
	}

	const int NewSelection = m_ListBox.DoEnd();
	const bool ListChoseItem = m_ListBox.WasItemSelected() || m_ListBox.WasItemActivated();
	if(NewSelection != m_SelectedFileIndex || (m_SaveAction && ListChoseItem && NewSelection >= 0))
	{
		m_SelectedFileIndex = NewSelection;
		str_copy(m_aSelectedFileDisplayName, m_SelectedFileIndex >= 0 ? m_vpFilteredFileList[m_SelectedFileIndex]->m_aDisplayName : "");
		const bool SyncFilenameInput = !m_SaveAction || (ListChoseItem && m_SelectedFileIndex >= 0);
		if(SyncFilenameInput)
		{
			const bool WasChanged = m_FilenameInput.WasChanged();
			UpdateFilenameInput();
			if(!WasChanged) // ensure that changed flag is not set if it wasn't previously set, as this would reset the selection after DoEditBox is called
			{
				m_FilenameInput.WasChanged(); // this clears the changed flag
			}
		}
		ResetPreview();
	}

	// Buttons
	const float ButtonSpacing = EditorWorkspace::INSET;

	CUIRect Button;
	ButtonBar.VSplitRight(70.0f, &ButtonBar, &Button);
	const bool IsDir = m_SelectedFileIndex >= 0 && m_vpFilteredFileList[m_SelectedFileIndex]->m_IsDir;
	const char *pOpenTooltip = IsDir ? Localize("Open the selected folder.", "Editor") : (m_SaveAction ? Localize("Save file with the specified name.", "Editor") : Localize("Open the selected file.", "Editor"));
	if(Editor()->DoButton_Editor(&m_ButtonOkId, IsDir ? Localize("Open", "Editor") : m_aButtonText, 1, &Button, BUTTONFLAG_LEFT, pOpenTooltip) ||
		SubmitFilename || m_ListBox.WasItemActivated() ||
		(m_ListBox.Active() && Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER)))
	{
		if(IsDir)
		{
			const CFilelistItem &Item = *m_vpFilteredFileList[m_SelectedFileIndex];
			const bool ParentFolder = str_comp(Item.m_aFilename, "..") == 0;
			char aChildPath[IO_MAX_PATH_LENGTH];
			if(!ParentFolder && !Item.m_IsLink && !BuildCurrentEntryPath(aChildPath, Item.m_aFilename, Item.m_StorageType))
			{
				Editor()->ShowFileDialogError(Localize("The file path is too long.", "Editor"));
				return;
			}
			m_FilterInput.Clear();
			Ui()->SetActiveItem(&m_FilterInput);
			if(ParentFolder)
			{
				str_copy(m_aSelectedFileDisplayName, fs_filename(m_pCurrentPath));
				str_append(m_aSelectedFileDisplayName, "/");
				if(fs_parent_dir(m_pCurrentPath))
				{
					if(str_comp(m_pCurrentPath, m_aCurrentFolder) == 0)
					{
						m_ShowingRoot = true;
						if(m_StorageType == IStorage::TYPE_ALL)
						{
							m_aSelectedFileDisplayName[0] = '\0'; // will select first list item
						}
						else
						{
							Storage()->GetCompletePath(m_StorageType, m_pCurrentPath, m_aSelectedFileDisplayName, sizeof(m_aSelectedFileDisplayName));
							str_append(m_aSelectedFileDisplayName, "/");
						}
					}
					else
					{
						m_pCurrentPath = m_aCurrentFolder; // leave the link
						str_copy(m_aSelectedFileDisplayName, m_aCurrentLink);
						str_append(m_aSelectedFileDisplayName, "/");
					}
				}
			}
			else // sub folder
			{
				if(Item.m_IsLink)
				{
					m_pCurrentPath = m_aCurrentLink; // follow the link
					str_copy(m_aCurrentLink, Item.m_aFilename);
				}
				else
				{
					str_copy(m_pCurrentPath, aChildPath, IO_MAX_PATH_LENGTH);
				}
				if(m_ShowingRoot)
				{
					m_StorageType = m_vpFilteredFileList[m_SelectedFileIndex]->m_StorageType;
				}
				m_ShowingRoot = false;
			}
			FilelistPopulate(m_StorageType, ParentFolder);
			UpdateFilenameInput();
		}
		else if(m_SaveAction || m_SelectedFileIndex >= 0)
		{
			const int StorageType = m_SelectedFileIndex >= 0 ? m_vpFilteredFileList[m_SelectedFileIndex]->m_StorageType : m_StorageType;

			char aFilename[IO_MAX_PATH_LENGTH];
			const char *pFilename;
			if(m_SaveAction)
			{
				const char *pTypedName = m_FilenameInput.GetString();
				const char *pExtension = FILETYPE_EXTENSIONS[(int)m_FileType];
				const char *pSuffix = str_endswith(pTypedName, pExtension) ? "" : pExtension;
				if(str_length(pTypedName) + str_length(pSuffix) >= IO_MAX_PATH_LENGTH)
				{
					Editor()->ShowFileDialogError(Localize("The file path is too long.", "Editor"));
					return;
				}
				str_format(aFilename, sizeof(aFilename), "%s%s", pTypedName, pSuffix);
				if(!str_valid_filename(aFilename))
				{
					Editor()->ShowFileDialogError(Localize("This name cannot be used for files and folders.", "Editor"));
					return;
				}
				pFilename = aFilename;
			}
			else
			{
				pFilename = m_vpFilteredFileList[m_SelectedFileIndex]->m_aFilename;
			}

			char aSaveFilePath[IO_MAX_PATH_LENGTH];
			if(!BuildCurrentEntryPath(aSaveFilePath, pFilename, StorageType))
			{
				Editor()->ShowFileDialogError(Localize("The file path is too long.", "Editor"));
				return;
			}
			if(m_SaveAction && m_FileType == EFileType::MAP)
			{
				char aTempPath[2 * IO_MAX_PATH_LENGTH];
				IStorage::FormatTmpPath(aTempPath, sizeof(aTempPath), aSaveFilePath);
				if(str_length(aTempPath) >= IO_MAX_PATH_LENGTH || !FitsStoragePath(aTempPath, StorageType))
				{
					Editor()->ShowFileDialogError(Localize("The file path is too long.", "Editor"));
					return;
				}
			}
			if(m_SaveAction && Storage()->FileExists(aSaveFilePath, StorageType))
			{
				m_PopupConfirmOverwrite.m_pFileBrowser = this;
				str_copy(m_PopupConfirmOverwrite.m_aOverwritePath, aSaveFilePath);
				constexpr float PopupWidth = 400.0f;
				constexpr float PopupHeight = 150.0f;
				Ui()->DoPopupMenu(&m_PopupConfirmOverwrite,
					OriginalWidth / 2.0f - PopupWidth / 2.0f, OriginalHeight / 2.0f - PopupHeight / 2.0f, PopupWidth, PopupHeight,
					&m_PopupConfirmOverwrite, CPopupConfirmOverwrite::Render, EditorWorkspace::PopupProperties());
			}
			else if(m_pfnOpenCallback)
			{
				m_pfnOpenCallback(aSaveFilePath, StorageType, m_pOpenCallbackUser);
				if(Editor()->m_Dialog != DIALOG_FILE)
					return;
			}
		}
	}

	ButtonBar.VSplitRight(ButtonSpacing, &ButtonBar, nullptr);
	ButtonBar.VSplitRight(50.0f, &ButtonBar, &Button);
	if(Editor()->DoButton_Editor(&m_ButtonCancelId, Localize("Cancel", "Editor"), 0, &Button, BUTTONFLAG_LEFT, Localize("Close this dialog.", "Editor")) ||
		(m_ListBox.Active() && Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE)))
	{
		Editor()->OnDialogClose();
		return;
	}

	ButtonBar.VSplitRight(ButtonSpacing, &ButtonBar, nullptr);
	ButtonBar.VSplitRight(50.0f, &ButtonBar, &Button);
	if(Editor()->DoButton_Editor(&m_ButtonRefreshId, Localize("Refresh", "Editor"), 0, &Button, BUTTONFLAG_LEFT, Localize("Refresh the list of files.", "Editor")) ||
		(m_ListBox.Active() && (Input()->KeyIsPressed(KEY_F5) || (Input()->ModifierIsPressed() && Input()->KeyIsPressed(KEY_R)))))
	{
		FilelistPopulate(m_StorageType, true);
	}

	if(m_SelectedFileIndex >= 0 && m_vpFilteredFileList[m_SelectedFileIndex]->m_StorageType != IStorage::TYPE_ALL)
	{
		ButtonBar.VSplitRight(ButtonSpacing, &ButtonBar, nullptr);
		ButtonBar.VSplitRight(90.0f, &ButtonBar, &Button);
		if(Editor()->DoButton_Editor(&m_ButtonShowDirectoryId, Localize("Show Directory", "Editor"), 0, &Button, BUTTONFLAG_LEFT, Localize("Open the current directory in the file browser.", "Editor")))
		{
			char aOpenPath[2 * IO_MAX_PATH_LENGTH];
			Storage()->GetCompletePath(m_vpFilteredFileList[m_SelectedFileIndex]->m_StorageType, m_pCurrentPath, aOpenPath, sizeof(aOpenPath));
			if(str_length(aOpenPath) >= IO_MAX_PATH_LENGTH)
			{
				Editor()->ShowFileDialogError(Localize("The file path is too long.", "Editor"));
			}
			else if(!Client()->ViewFile(aOpenPath))
			{
				Editor()->ShowFileDialogError(Localize("Failed to open the directory '%s'.", "Editor"), aOpenPath);
			}
		}
	}

	ButtonBar.VSplitRight(ButtonSpacing, &ButtonBar, nullptr);
	ButtonBar.VSplitRight(50.0f, &ButtonBar, &Button);
	if(m_SelectedFileIndex >= 0 &&
		m_vpFilteredFileList[m_SelectedFileIndex]->m_StorageType == IStorage::TYPE_SAVE &&
		!m_vpFilteredFileList[m_SelectedFileIndex]->m_IsLink &&
		str_comp(m_vpFilteredFileList[m_SelectedFileIndex]->m_aFilename, "..") != 0)
	{
		const CFilelistItem &Item = *m_vpFilteredFileList[m_SelectedFileIndex];
		if(Editor()->DoButton_Editor(&m_ButtonDeleteId, Localize("Delete", "Editor"), 0, &Button, BUTTONFLAG_LEFT, Item.m_IsDir ? Localize("Delete the selected folder.", "Editor") : Localize("Delete the selected file.", "Editor")) ||
			(m_ListBox.Active() && Ui()->ConsumeHotkey(CUi::HOTKEY_DELETE)))
		{
			if(!BuildCurrentEntryPath(m_PopupConfirmDelete.m_aDeletePath, Item.m_aFilename, Item.m_StorageType))
			{
				Editor()->ShowFileDialogError(Localize("The file path is too long.", "Editor"));
				return;
			}
			m_PopupConfirmDelete.m_pFileBrowser = this;
			m_PopupConfirmDelete.m_IsDirectory = Item.m_IsDir;
			constexpr float PopupWidth = 400.0f;
			constexpr float PopupHeight = 150.0f;
			Ui()->DoPopupMenu(&m_PopupConfirmDelete,
				OriginalWidth / 2.0f - PopupWidth / 2.0f, OriginalHeight / 2.0f - PopupHeight / 2.0f, PopupWidth, PopupHeight,
				&m_PopupConfirmDelete, CPopupConfirmDelete::Render, EditorWorkspace::PopupProperties());
		}
	}

	if(!m_ShowingRoot && m_StorageType == IStorage::TYPE_SAVE)
	{
		ButtonBar.VSplitLeft(70.0f, &Button, &ButtonBar);
		if(Editor()->DoButton_Editor(&m_ButtonNewFolderId, Localize("New folder", "Editor"), 0, &Button, BUTTONFLAG_LEFT, Localize("Create a new folder.", "Editor")))
		{
			m_PopupNewFolder.m_pFileBrowser = this;
			m_PopupNewFolder.m_NewFolderNameInput.Clear();
			constexpr float PopupWidth = 400.0f;
			constexpr float PopupHeight = 110.0f;
			Ui()->DoPopupMenu(&m_PopupNewFolder,
				OriginalWidth / 2.0f - PopupWidth / 2.0f, OriginalHeight / 2.0f - PopupHeight / 2.0f, PopupWidth, PopupHeight,
				&m_PopupNewFolder, CPopupNewFolder::Render, EditorWorkspace::PopupProperties());
			Ui()->SetActiveItem(&m_PopupNewFolder.m_NewFolderNameInput);
		}
	}
}

bool CFileBrowser::IsValidSaveFilename() const
{
	return m_pCurrentPath == m_aCurrentFolder ||
	       (m_pCurrentPath == m_aCurrentLink && str_startswith(m_aCurrentLink, "themes"));
}

void CFileBrowser::OnEditorClose()
{
	if(m_PreviewSound >= 0 && Sound()->IsPlaying(m_PreviewSound))
	{
		Sound()->Pause(m_PreviewSound);
	}
}

void CFileBrowser::OnDialogClose()
{
	ResetPreview();
}

bool CFileBrowser::BuildCurrentEntryPath(char (&aPath)[IO_MAX_PATH_LENGTH], const char *pName, int StorageType)
{
	return FormatEntryPath(aPath, m_pCurrentPath, pName) && FitsStoragePath(aPath, StorageType);
}

bool CFileBrowser::FitsStoragePath(const char *pPath, int StorageType)
{
	// 存储操作会把存储根目录也拼进同样大小的缓冲区。
	char aCompletePath[2 * IO_MAX_PATH_LENGTH];
	Storage()->GetCompletePath(StorageType, pPath, aCompletePath, sizeof(aCompletePath));
	return str_length(aCompletePath) < IO_MAX_PATH_LENGTH;
}

void CFileBrowser::ResetPreview()
{
	m_PreviewState = EPreviewState::UNLOADED;
	Graphics()->UnloadTexture(&m_PreviewImage);
	m_PreviewImageWidth = -1;
	m_PreviewImageHeight = -1;
	if(m_PreviewSound >= 0)
		Sound()->UnloadSample(m_PreviewSound);
	m_PreviewSound = -1;
}

bool CFileBrowser::CanPreviewFile() const
{
	return m_FileType == CFileBrowser::EFileType::IMAGE ||
	       m_FileType == CFileBrowser::EFileType::SOUND;
}

void CFileBrowser::UpdateFilePreview()
{
	const CFilelistItem &Item = *m_vpFilteredFileList[m_SelectedFileIndex];
	if(m_PreviewState != EPreviewState::UNLOADED || Item.m_IsDir ||
		!str_endswith(Item.m_aFilename, FILETYPE_EXTENSIONS[(int)m_FileType]))
	{
		return;
	}

	char aPath[IO_MAX_PATH_LENGTH];
	m_PreviewState = EPreviewState::ERROR;
	if(!BuildCurrentEntryPath(aPath, Item.m_aFilename, Item.m_StorageType))
		return;

	if(m_FileType == CFileBrowser::EFileType::IMAGE)
	{
		CImageInfo PreviewImageInfo;
		if(Graphics()->LoadPng(PreviewImageInfo, aPath, Item.m_StorageType))
		{
			m_PreviewImageWidth = PreviewImageInfo.m_Width;
			m_PreviewImageHeight = PreviewImageInfo.m_Height;
			m_PreviewImage = Graphics()->LoadTextureRawMove(PreviewImageInfo, 0, aPath);
			if(m_PreviewImage.IsValid() && !m_PreviewImage.IsNullTexture())
				m_PreviewState = EPreviewState::LOADED;
		}
	}
	else if(m_FileType == CFileBrowser::EFileType::SOUND)
	{
		m_PreviewSound = Sound()->LoadOpus(aPath, Item.m_StorageType);
		if(m_PreviewSound >= 0)
			m_PreviewState = EPreviewState::LOADED;
	}
}

void CFileBrowser::RenderFilePreview(CUIRect Preview)
{
	if(m_FileType == CFileBrowser::EFileType::IMAGE)
	{
		if(m_PreviewState == EPreviewState::LOADED)
		{
			CUIRect PreviewLabel, PreviewImage;
			Preview.HSplitTop(20.0f, &PreviewLabel, &PreviewImage);

			char aSizeLabel[64];
			str_format(aSizeLabel, sizeof(aSizeLabel), Localize("Size: %d × %d", "Editor"), m_PreviewImageWidth, m_PreviewImageHeight);
			Ui()->DoLabel(&PreviewLabel, aSizeLabel, 12.0f, TEXTALIGN_ML);

			int Width = m_PreviewImageWidth;
			int Height = m_PreviewImageHeight;
			if(m_PreviewImageWidth > PreviewImage.w)
			{
				Height = m_PreviewImageHeight * PreviewImage.w / m_PreviewImageWidth;
				Width = PreviewImage.w;
			}
			if(Height > PreviewImage.h)
			{
				Width = Width * PreviewImage.h / Height;
				Height = PreviewImage.h;
			}

			Graphics()->TextureSet(m_PreviewImage);
			Graphics()->QuadsBegin();
			IGraphics::CQuadItem QuadItem(PreviewImage.x, PreviewImage.y, Width, Height);
			Graphics()->QuadsDrawTL(&QuadItem, 1);
			Graphics()->QuadsEnd();
		}
		else if(m_PreviewState == EPreviewState::ERROR)
		{
			Ui()->DoLabel(&Preview, Localize("Failed to load the image (check the local console for details).", "Editor"), 12.0f, TEXTALIGN_TL, {.m_MaxWidth = Preview.w});
		}
	}
	else if(m_FileType == CFileBrowser::EFileType::SOUND)
	{
		if(m_PreviewState == EPreviewState::LOADED)
		{
			Preview.HSplitTop(20.0f, &Preview, nullptr);
			Preview.VSplitLeft(Preview.h / 4.0f, nullptr, &Preview);
			Editor()->DoAudioPreview(Preview, &m_ButtonPlayPauseId, &m_ButtonStopId, &m_SeekBarId, m_PreviewSound);
		}
		else if(m_PreviewState == EPreviewState::ERROR)
		{
			Ui()->DoLabel(&Preview, Localize("Failed to load the sound (check the local console for details). Make sure you enabled sounds in the settings.", "Editor"), 12.0f, TEXTALIGN_TL, {.m_MaxWidth = Preview.w});
		}
	}
}

EQmIcon CFileBrowser::DetermineFileQmIcon(const CFilelistItem *pItem, const char **ppFallbackIcon) const
{
	if(!pItem->m_IsDir)
	{
		switch(m_FileType)
		{
		case EFileType::MAP:
			*ppFallbackIcon = FONT_ICON_MAP;
			return EQmIcon::MAP;
		case EFileType::IMAGE:
			*ppFallbackIcon = FONT_ICON_IMAGE;
			return EQmIcon::IMAGE;
		case EFileType::SOUND:
			*ppFallbackIcon = FONT_ICON_MUSIC;
			return EQmIcon::MUSIC;
		default:
			dbg_assert_failed("m_FileType invalid: %d", (int)m_FileType);
			*ppFallbackIcon = FONT_ICON_FILE;
			return EQmIcon::FILE;
		}
	}
	else if(pItem->m_IsLink || str_comp(pItem->m_aFilename, "..") == 0)
	{
		*ppFallbackIcon = FONT_ICON_FOLDER_TREE;
		return EQmIcon::FOLDER_TREE;
	}
	else
	{
		*ppFallbackIcon = FONT_ICON_FOLDER;
		return EQmIcon::FOLDER;
	}
}

void CFileBrowser::UpdateFilenameInput()
{
	if(m_SelectedFileIndex >= 0 && !m_vpFilteredFileList[m_SelectedFileIndex]->m_IsDir)
	{
		const char *pFilename = m_vpFilteredFileList[m_SelectedFileIndex]->m_aFilename;
		char aNameWithoutExt[IO_MAX_PATH_LENGTH];
		fs_split_file_extension(pFilename, aNameWithoutExt, sizeof(aNameWithoutExt));
		m_FilenameInput.Set(m_SaveAction && str_endswith(aNameWithoutExt, FILETYPE_EXTENSIONS[(int)m_FileType]) ? pFilename : aNameWithoutExt);
	}
	else
	{
		m_FilenameInput.Clear();
	}
}

void CFileBrowser::UpdateSelectedIndex(const char *pDisplayName)
{
	const int OldIndex = m_SelectedFileIndex;
	m_SelectedFileIndex = -1;
	m_aSelectedFileDisplayName[0] = '\0';
	for(size_t i = 0; i < m_vpFilteredFileList.size(); i++)
	{
		if(str_comp_nocase(m_vpFilteredFileList[i]->m_aDisplayName, pDisplayName) == 0)
		{
			m_SelectedFileIndex = i;
			str_copy(m_aSelectedFileDisplayName, m_vpFilteredFileList[i]->m_aDisplayName);
			break;
		}
	}
	if(m_SelectedFileIndex >= 0)
	{
		m_ListBox.ScrollToSelected();
	}
	if(OldIndex != m_SelectedFileIndex)
		ResetPreview();
}

void CFileBrowser::SortFilteredFileList()
{
	if(m_SortByFilename == ESortDirection::ASCENDING)
	{
		std::sort(m_vpFilteredFileList.begin(), m_vpFilteredFileList.end(), CFileBrowser::CompareFilenameAscending);
	}
	else
	{
		std::sort(m_vpFilteredFileList.begin(), m_vpFilteredFileList.end(), CFileBrowser::CompareFilenameDescending);
	}

	if(m_SortByTimeModified == ESortDirection::ASCENDING)
	{
		std::stable_sort(m_vpFilteredFileList.begin(), m_vpFilteredFileList.end(), CFileBrowser::CompareTimeModifiedAscending);
	}
	else if(m_SortByTimeModified == ESortDirection::DESCENDING)
	{
		std::stable_sort(m_vpFilteredFileList.begin(), m_vpFilteredFileList.end(), CFileBrowser::CompareTimeModifiedDescending);
	}
}

void CFileBrowser::RefreshFilteredFileList()
{
	m_vpFilteredFileList.clear();
	for(const CFilelistItem &Item : m_vCompleteFileList)
	{
		if(m_FilterInput.IsEmpty() || str_find_nocase(Item.m_aDisplayName, m_FilterInput.GetString()))
		{
			m_vpFilteredFileList.push_back(&Item);
		}
	}
	if(!m_ShowingRoot)
	{
		SortFilteredFileList();
	}
	if(!m_vpFilteredFileList.empty())
	{
		if(m_aSelectedFileDisplayName[0] != '\0')
		{
			for(size_t i = 0; i < m_vpFilteredFileList.size(); i++)
			{
				if(str_comp(m_vpFilteredFileList[i]->m_aDisplayName, m_aSelectedFileDisplayName) == 0)
				{
					m_SelectedFileIndex = i;
					break;
				}
			}
		}
		m_SelectedFileIndex = std::clamp<int>(m_SelectedFileIndex, 0, m_vpFilteredFileList.size() - 1);
		str_copy(m_aSelectedFileDisplayName, m_vpFilteredFileList[m_SelectedFileIndex]->m_aDisplayName);
	}
	else
	{
		m_SelectedFileIndex = -1;
		m_aSelectedFileDisplayName[0] = '\0';
	}
}

void CFileBrowser::FilelistPopulate(int StorageType, bool KeepSelection)
{
	m_vpFilteredFileList.clear();
	m_vCompleteFileList.clear();
	if(m_ShowingRoot)
	{
		{
			CFilelistItem Item;
			str_copy(Item.m_aFilename, m_pCurrentPath);
			str_copy(Item.m_aDisplayName, Localize("All combined", "Editor"));
			Item.m_IsDir = true;
			Item.m_IsLink = true;
			Item.m_StorageType = IStorage::TYPE_ALL;
			Item.m_TimeModified = 0;
			m_vCompleteFileList.push_back(Item);
		}

		for(int CheckStorageType = IStorage::TYPE_SAVE; CheckStorageType < Storage()->NumPaths(); ++CheckStorageType)
		{
			if(Storage()->FolderExists(m_pCurrentPath, CheckStorageType))
			{
				CFilelistItem Item;
				str_copy(Item.m_aFilename, m_pCurrentPath);
				Storage()->GetCompletePath(CheckStorageType, m_pCurrentPath, Item.m_aDisplayName, sizeof(Item.m_aDisplayName));
				str_append(Item.m_aDisplayName, "/");
				Item.m_IsDir = true;
				Item.m_IsLink = true;
				Item.m_StorageType = CheckStorageType;
				Item.m_TimeModified = 0;
				m_vCompleteFileList.push_back(Item);
			}
		}
	}
	else
	{
		// Add links for downloadedmaps and themes
		if(!str_comp(m_pCurrentPath, "maps"))
		{
			if(!m_SaveAction && Storage()->FolderExists("downloadedmaps", StorageType))
			{
				CFilelistItem Item;
				str_copy(Item.m_aFilename, "downloadedmaps");
				str_copy(Item.m_aDisplayName, "downloadedmaps/");
				Item.m_IsDir = true;
				Item.m_IsLink = true;
				Item.m_StorageType = StorageType;
				Item.m_TimeModified = 0;
				m_vCompleteFileList.push_back(Item);
			}

			if(Storage()->FolderExists("themes", StorageType))
			{
				CFilelistItem Item;
				str_copy(Item.m_aFilename, "themes");
				str_copy(Item.m_aDisplayName, "themes/");
				Item.m_IsDir = true;
				Item.m_IsLink = true;
				Item.m_StorageType = StorageType;
				Item.m_TimeModified = 0;
				m_vCompleteFileList.push_back(Item);
			}
		}
		Storage()->ListDirectoryInfo(StorageType, m_pCurrentPath, DirectoryListingCallback, this);
	}
	RefreshFilteredFileList();
	if(!KeepSelection)
	{
		m_SelectedFileIndex = m_vpFilteredFileList.empty() ? -1 : 0;
		str_copy(m_aSelectedFileDisplayName, m_SelectedFileIndex >= 0 ? m_vpFilteredFileList[m_SelectedFileIndex]->m_aDisplayName : "");
	}
	ResetPreview();
}

int CFileBrowser::DirectoryListingCallback(const CFsFileInfo *pInfo, int IsDir, int StorageType, void *pUser)
{
	CFileBrowser *pFileBrowser = static_cast<CFileBrowser *>(pUser);
	if(IsDir)
	{
		if(str_comp(pInfo->m_pName, ".") == 0)
		{
			return 0;
		}
		if(str_comp(pInfo->m_pName, "..") == 0 &&
			!pFileBrowser->m_MultipleStorages &&
			str_comp(pFileBrowser->m_aInitialFolder, pFileBrowser->m_pCurrentPath) == 0)
		{
			return 0;
		}
	}
	else
	{
		if(!str_endswith(pInfo->m_pName, FILETYPE_EXTENSIONS[(int)pFileBrowser->m_FileType]))
		{
			return 0;
		}
	}

	CFilelistItem Item;
	str_copy(Item.m_aFilename, pInfo->m_pName);
	if(IsDir)
	{
		str_format(Item.m_aDisplayName, sizeof(Item.m_aDisplayName), "%s/", pInfo->m_pName);
	}
	else
	{
		fs_split_file_extension(pInfo->m_pName, Item.m_aDisplayName, sizeof(Item.m_aDisplayName));
	}
	Item.m_IsDir = IsDir != 0;
	Item.m_IsLink = false;
	Item.m_StorageType = StorageType;
	Item.m_TimeModified = pInfo->m_TimeModified;
	pFileBrowser->m_vCompleteFileList.push_back(Item);
	return 0;
}

std::optional<bool> CFileBrowser::CompareCommon(const CFilelistItem *pLhs, const CFilelistItem *pRhs)
{
	if(str_comp(pRhs->m_aFilename, "..") == 0)
	{
		return false;
	}
	if(str_comp(pLhs->m_aFilename, "..") == 0)
	{
		return true;
	}
	if(pLhs->m_IsLink != pRhs->m_IsLink)
	{
		return pLhs->m_IsLink;
	}
	if(pLhs->m_IsDir != pRhs->m_IsDir)
	{
		return pLhs->m_IsDir;
	}
	return std::nullopt;
}

bool CFileBrowser::CompareFilenameAscending(const CFilelistItem *pLhs, const CFilelistItem *pRhs)
{
	return CompareCommon(pLhs, pRhs).value_or(str_comp_filenames(pLhs->m_aDisplayName, pRhs->m_aDisplayName) < 0);
}

bool CFileBrowser::CompareFilenameDescending(const CFilelistItem *pLhs, const CFilelistItem *pRhs)
{
	return CompareCommon(pLhs, pRhs).value_or(str_comp_filenames(pLhs->m_aDisplayName, pRhs->m_aDisplayName) > 0);
}

bool CFileBrowser::CompareTimeModifiedAscending(const CFilelistItem *pLhs, const CFilelistItem *pRhs)
{
	return CompareCommon(pLhs, pRhs).value_or(pLhs->m_TimeModified < pRhs->m_TimeModified);
}

bool CFileBrowser::CompareTimeModifiedDescending(const CFilelistItem *pLhs, const CFilelistItem *pRhs)
{
	return CompareCommon(pLhs, pRhs).value_or(pLhs->m_TimeModified > pRhs->m_TimeModified);
}

CUi::EPopupMenuFunctionResult CFileBrowser::CPopupNewFolder::Render(void *pContext, CUIRect View, bool Active)
{
	CPopupNewFolder *pNewFolderContext = static_cast<CPopupNewFolder *>(pContext);
	CFileBrowser *pFileBrowser = pNewFolderContext->m_pFileBrowser;
	CEditor *pEditor = pFileBrowser->Editor();

	CUIRect Label, ButtonBar, FolderName, ButtonCancel, ButtonCreate;

	View.Margin(10.0f, &View);
	View.HSplitBottom(20.0f, &View, &ButtonBar);
	ButtonBar.VSplitLeft(110.0f, &ButtonCancel, &ButtonBar);
	ButtonBar.VSplitRight(110.0f, &ButtonBar, &ButtonCreate);

	View.HSplitTop(20.0f, &Label, &View);
	pFileBrowser->Ui()->DoLabel(&Label, Localize("Create new folder", "Editor"), 20.0f, TEXTALIGN_MC);
	View.HSplitTop(10.0f, nullptr, &View);

	View.HSplitTop(20.0f, &Label, &View);
	pFileBrowser->Ui()->DoLabel(&Label, Localize("Name:", "Editor property label"), 10.0f, TEXTALIGN_ML);
	Label.VSplitLeft(50.0f, nullptr, &FolderName);
	FolderName.HMargin(2.0f, &FolderName);
	pEditor->DoEditBox(&pNewFolderContext->m_NewFolderNameInput, &FolderName, 12.0f);

	if(pEditor->DoButton_Editor(&pNewFolderContext->m_ButtonCancelId, Localize("Cancel", "Editor"), 0, &ButtonCancel, BUTTONFLAG_LEFT, nullptr))
	{
		return CUi::POPUP_CLOSE_CURRENT;
	}

	if(pEditor->DoButton_Editor(&pNewFolderContext->m_ButtonCreateId, Localize("Create", "Editor"), 0, &ButtonCreate, BUTTONFLAG_LEFT, nullptr) ||
		(Active && pFileBrowser->Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER)))
	{
		char aFolderPath[IO_MAX_PATH_LENGTH];
		const char *pFolderName = pNewFolderContext->m_NewFolderNameInput.GetString();
		if(!str_valid_filename(pFolderName))
		{
			pEditor->ShowFileDialogError(Localize("This name cannot be used for files and folders.", "Editor"));
		}
		else if(!pFileBrowser->BuildCurrentEntryPath(aFolderPath, pFolderName, pFileBrowser->m_StorageType))
		{
			pEditor->ShowFileDialogError(Localize("The file path is too long.", "Editor"));
		}
		else if(!pFileBrowser->Storage()->CreateFolder(aFolderPath, pFileBrowser->m_StorageType))
		{
			pEditor->ShowFileDialogError(Localize("Failed to create the folder '%s'.", "Editor"), aFolderPath);
		}
		else
		{
			char aFolderDisplayName[IO_MAX_PATH_LENGTH];
			str_format(aFolderDisplayName, sizeof(aFolderDisplayName), "%s/", pNewFolderContext->m_NewFolderNameInput.GetString());
			pFileBrowser->FilelistPopulate(pFileBrowser->m_StorageType, false);
			pFileBrowser->UpdateSelectedIndex(aFolderDisplayName);
			return CUi::POPUP_CLOSE_CURRENT;
		}
	}

	return CUi::POPUP_KEEP_OPEN;
}

CUi::EPopupMenuFunctionResult CFileBrowser::CPopupConfirmDelete::Render(void *pContext, CUIRect View, bool Active)
{
	CPopupConfirmDelete *pConfirmDeleteContext = static_cast<CPopupConfirmDelete *>(pContext);
	CFileBrowser *pFileBrowser = pConfirmDeleteContext->m_pFileBrowser;
	CEditor *pEditor = pFileBrowser->Editor();

	CUIRect Label, ButtonBar, ButtonCancel, ButtonDelete;
	View.Margin(10.0f, &View);
	View.HSplitBottom(20.0f, &View, &ButtonBar);
	View.HSplitTop(20.0f, &Label, &View);
	ButtonBar.VSplitLeft(110.0f, &ButtonCancel, &ButtonBar);
	ButtonBar.VSplitRight(110.0f, &ButtonBar, &ButtonDelete);

	pFileBrowser->Ui()->DoLabel(&Label, Localize("Confirm delete", "Editor"), 20.0f, TEXTALIGN_MC);

	char aMessage[IO_MAX_PATH_LENGTH + 128];
	str_format(aMessage, sizeof(aMessage), Localize("Are you sure that you want to delete the %s '%s'?", "Editor"),
		pConfirmDeleteContext->m_IsDirectory ? Localize("folder", "Editor") : Localize("File", "Editor"), pConfirmDeleteContext->m_aDeletePath);
	pFileBrowser->Ui()->DoLabel(&View, aMessage, 10.0f, TEXTALIGN_ML, {.m_MaxWidth = View.w});

	if(pEditor->DoButton_Editor(&pConfirmDeleteContext->m_ButtonCancelId, Localize("Cancel", "Editor"), 0, &ButtonCancel, BUTTONFLAG_LEFT, nullptr))
	{
		return CUi::POPUP_CLOSE_CURRENT;
	}

	if(pEditor->DoButton_Editor(&pConfirmDeleteContext->m_ButtonDeleteId, Localize("Delete", "Editor"), EditorButtonChecked::DANGEROUS_ACTION, &ButtonDelete, BUTTONFLAG_LEFT, nullptr) ||
		(Active && pFileBrowser->Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER)))
	{
		if(pConfirmDeleteContext->m_IsDirectory)
		{
			if(pFileBrowser->Storage()->RemoveFolder(pConfirmDeleteContext->m_aDeletePath, IStorage::TYPE_SAVE))
			{
				pFileBrowser->FilelistPopulate(pFileBrowser->m_StorageType, true);
			}
			else
			{
				pEditor->ShowFileDialogError(Localize("Failed to delete folder '%s'. Make sure it's empty first. Check the local console for details.", "Editor"), pConfirmDeleteContext->m_aDeletePath);
			}
		}
		else
		{
			if(pFileBrowser->Storage()->RemoveFile(pConfirmDeleteContext->m_aDeletePath, IStorage::TYPE_SAVE))
			{
				pFileBrowser->FilelistPopulate(pFileBrowser->m_StorageType, true);
			}
			else
			{
				pEditor->ShowFileDialogError(Localize("Failed to delete file '%s'. Check the local console for details.", "Editor"), pConfirmDeleteContext->m_aDeletePath);
			}
		}
		pFileBrowser->UpdateFilenameInput();
		return CUi::POPUP_CLOSE_CURRENT;
	}

	return CUi::POPUP_KEEP_OPEN;
}

CUi::EPopupMenuFunctionResult CFileBrowser::CPopupConfirmOverwrite::Render(void *pContext, CUIRect View, bool Active)
{
	CPopupConfirmOverwrite *pConfirmOverwriteContext = static_cast<CPopupConfirmOverwrite *>(pContext);
	CFileBrowser *pFileBrowser = pConfirmOverwriteContext->m_pFileBrowser;
	CEditor *pEditor = pFileBrowser->Editor();

	CUIRect Label, ButtonBar, ButtonCancel, ButtonOverride;
	View.Margin(10.0f, &View);
	View.HSplitBottom(20.0f, &View, &ButtonBar);
	View.HSplitTop(20.0f, &Label, &View);
	ButtonBar.VSplitLeft(110.0f, &ButtonCancel, &ButtonBar);
	ButtonBar.VSplitRight(110.0f, &ButtonBar, &ButtonOverride);

	pFileBrowser->Ui()->DoLabel(&Label, Localize("Confirm overwrite", "Editor"), 20.0f, TEXTALIGN_MC);

	char aMessage[IO_MAX_PATH_LENGTH + 128];
	str_format(aMessage, sizeof(aMessage), Localize("The file '%s' already exists.\n\nAre you sure that you want to overwrite it?", "Editor"),
		pConfirmOverwriteContext->m_aOverwritePath);
	pFileBrowser->Ui()->DoLabel(&View, aMessage, 10.0f, TEXTALIGN_ML, {.m_MaxWidth = View.w});

	if(pEditor->DoButton_Editor(&pConfirmOverwriteContext->m_ButtonCancelId, Localize("Cancel", "Editor"), 0, &ButtonCancel, BUTTONFLAG_LEFT, nullptr))
	{
		return CUi::POPUP_CLOSE_CURRENT;
	}

	if(pEditor->DoButton_Editor(&pConfirmOverwriteContext->m_ButtonOverwriteId, Localize("Destructive", "Editor"), EditorButtonChecked::DANGEROUS_ACTION, &ButtonOverride, BUTTONFLAG_LEFT, nullptr) ||
		(Active && pFileBrowser->Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER)))
	{
		pFileBrowser->m_pfnOpenCallback(pConfirmOverwriteContext->m_aOverwritePath, IStorage::TYPE_SAVE, pFileBrowser->m_pOpenCallbackUser);
		return CUi::POPUP_CLOSE_CURRENT;
	}

	return CUi::POPUP_KEEP_OPEN;
}
