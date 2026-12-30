#include <base/math.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/graphics.h>
#include <engine/keys.h>
#include <engine/shared/config.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <game/client/QmUi/QmAnimResolve.h>
#include <game/client/QmUi/QmEntryListEditor.h>
#include <game/client/QmUi/QmPieOptionPool.h>
#include <game/client/QmUi/QmTextSwap.h>
#include <game/client/QmUi/SecondaryPanel.h>
#include <game/client/QmUi/SettingsCard.h>
#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiSurfaceText.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/QmUi/cards/QmCardCatalog.h>
#include <game/client/QmUi/cards/QmCardCatalogTClientInternal.h>
#include <game/client/QmUi/cards/QmProfilesLayout.h>
#include <game/client/animstate.h>
#include <game/client/components/assets_resource_registry.h>
#include <game/client/components/binds.h>
#include <game/client/components/countryflags.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/bind_editor.h>
#include <game/client/components/qmclient/bind_menu.h>
#include <game/client/components/qmclient/bind_menu_preview.h>
#include <game/client/components/qmclient/practice_menu.h>
#include <game/client/components/qmclient/settings_asset_image_job.h>
#include <game/client/components/qmclient/wheel_presets.h>
#include <game/client/components/skins.h>
#include <game/client/components/tclient/bindwheel.h>
#include <game/client/components/tclient/skinprofiles.h>
#include <game/client/components/tooltips.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/client/render.h>
#include <game/localization.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace qm_tclient_cards;

namespace
{
	qm_wheel_presets::SPreset CaptureCurrentIdentity()
	{
		using namespace qm_wheel_presets;
		SPreset Preset;
		Preset.m_Type = EType::IDENTITY;
		for(int Tee = 0; Tee < 2; ++Tee)
		{
			auto &Values = Preset.m_aTees[Tee].m_aValues;
			Values[NAME] = Tee ? g_Config.m_ClDummyName : g_Config.m_PlayerName;
			Values[CLAN] = Tee ? g_Config.m_ClDummyClan : g_Config.m_PlayerClan;
			Values[SKIN] = Tee ? g_Config.m_ClDummySkin : g_Config.m_ClPlayerSkin;
			Values[CUSTOM_COLORS] = std::to_string(Tee ? g_Config.m_ClDummyUseCustomColor : g_Config.m_ClPlayerUseCustomColor);
			Values[BODY_COLOR] = std::to_string(Tee ? g_Config.m_ClDummyColorBody : g_Config.m_ClPlayerColorBody);
			Values[FEET_COLOR] = std::to_string(Tee ? g_Config.m_ClDummyColorFeet : g_Config.m_ClPlayerColorFeet);
			Values[COUNTRY] = std::to_string(Tee ? g_Config.m_ClDummyCountry : g_Config.m_PlayerCountry);
			Values[EYES] = std::to_string(Tee ? g_Config.m_ClDummyDefaultEyes : g_Config.m_ClPlayerDefaultEyes);
		}
		return Preset;
	}

	qm_wheel_presets::SPreset CaptureCurrentAssets()
	{
		using namespace qm_wheel_presets;
		SPreset Preset;
		Preset.m_Type = EType::ASSETS;
		Preset.m_aAssets = {
			g_Config.m_ClAssetsEntities,
			g_Config.m_ClAssetGame,
			g_Config.m_ClAssetEmoticons,
			g_Config.m_ClAssetParticles,
			g_Config.m_ClAssetHud,
			g_Config.m_ClAssetExtras,
			g_Config.m_ClAssetArrow,
			g_Config.m_ClAssetGuiCursor,
			g_Config.m_ClAssetStrongWeak,
		};
		return Preset;
	}

	const char *AssetPresetLabel(const qm_wheel_presets::SPreset &Preset)
	{
		for(const auto &Asset : Preset.m_aAssets)
		{
			if(!Asset.empty() && str_comp(Asset.c_str(), "default") != 0)
				return Asset.c_str();
		}
		return Localize("Assets");
	}

	std::string TruncateLabel(const char *pText, const char *pFallback)
	{
		std::string Label = pText != nullptr && pText[0] != '\0' ? pText : pFallback;
		if(Label.size() >= BINDWHEEL_MAX_NAME)
			Label.resize(BINDWHEEL_MAX_NAME - 1);
		const auto Trim = [&]() {
			while(!Label.empty() && (Label.back() == ' ' || Label.back() == '\t'))
				Label.pop_back();
		};
		Trim();
		if(Label.empty() && pFallback != nullptr)
		{
			Label = pFallback;
			if(Label.size() >= BINDWHEEL_MAX_NAME)
				Label.resize(BINDWHEEL_MAX_NAME - 1);
			Trim();
		}
		return Label;
	}

	struct SLegacyMigrationCandidate
	{
		std::vector<CBindSlot> m_vSlots;
		std::vector<std::string> m_vKeyNames;
		std::string m_SourcePath;
		std::string m_Name;
		qm_bind_menu::EMenu m_Type = qm_bind_menu::EMenu::CUSTOM;
		EQmBindWheelLayout m_Layout = EQmBindWheelLayout::LIST;
		std::vector<CBindWheel::CBind> m_vBinds;
		bool m_Fallback = false;
	};

	struct SLegacyMigrationIssue
	{
		enum class EReason
		{
			UNREADABLE,
			INCOMPLETE,
			EMPTY,
		};

		CBindSlot m_Slot = EMPTY_BIND_SLOT;
		std::string m_KeyName;
		std::string m_Path;
		EReason m_Reason = EReason::UNREADABLE;
	};

	struct SMigrationState
	{
		CMenus *m_pMenus = nullptr;
		std::vector<SLegacyMigrationCandidate> m_vCandidates;
		std::vector<SLegacyMigrationIssue> m_vIssues;
		int m_Selected = 0;
		CListBox m_List;
		std::array<int, BINDWHEEL_MAX_MENUS> m_aItemIds{};
		CButtonContainer m_ApplyButton;
		CButtonContainer m_CloseButton;
		std::string m_Message;
		bool m_Applied = false;
	};

	SMigrationState &MigrationState()
	{
		static SMigrationState s_State;
		return s_State;
	}

	struct SIdentityEditorState
	{
		CUi *m_pUi = nullptr;
		CGameClient *m_pGameClient = nullptr;
		ITextRender *m_pTextRender = nullptr;
		CLineInput *m_pEntryName = nullptr;
		SSettingsContentMetrics m_Metrics;
		IUiContext m_Ctx;
		qm_wheel_presets::SPreset m_Preset;
		bool m_Rebuildable = false;
		int m_PopupTee = -1;
		int m_PopupSelected = -1;
		bool m_RequestPopup = false;
		bool m_PopupOpen = false;
		SPopupMenuId m_PopupId;
		CListBox m_PopupList;
		std::vector<int> m_vPopupItemIds;
		CButtonContainer m_aProfileButtons[2];
		CButtonContainer m_PopupClose;
		ui_widget::SSecondaryPanelLabel m_PopupTitle;
		ui_widget::SSecondaryPanelLabel m_PopupCaption;
	};

	SIdentityEditorState &IdentityEditor()
	{
		static SIdentityEditorState s_State;
		return s_State;
	}

	CUi::EPopupMenuFunctionResult PopupIdentityProfilePicker(void *pContext, CUIRect View, bool Active)
	{
		auto *pState = static_cast<SIdentityEditorState *>(pContext);
		if(pState == nullptr || pState->m_pUi == nullptr || pState->m_pGameClient == nullptr || pState->m_PopupTee < 0 || pState->m_PopupTee > 1)
			return CUi::POPUP_CLOSE_CURRENT;
		CUi *pUi = pState->m_pUi;
		CGameClient *pGameClient = pState->m_pGameClient;
		const SSettingsContentMetrics Metrics = pState->m_Metrics;
		const SUiTheme Theme = ResolveConfiguredSecondaryPanelTheme();
		IUiContext Ctx = pState->m_Ctx;
		Ctx.m_pTheme = &Theme;
		CUiScopedSurfaceText SurfaceText(pState->m_pTextRender, Theme.m_Surface);

		ui_widget::CSecondaryPanel Panel(Ctx, View, Active,
			ui_widget::ResolveSecondaryPanelMetrics(pUi->Screen()->w, ESettingsSecondaryPanelKind::LIBRARY, Metrics.m_UiScale), {});
		if(Panel.Header(pState->m_PopupTitle, pState->m_PopupClose, Localize("Choose a profile"), &pState->m_PopupCaption,
			   pState->m_PopupTee == 0 ? Localize("Main tee") : Localize("Dummy tee")))
			return CUi::POPUP_CLOSE_CURRENT;
		View = Panel.ContentRect();

		auto &vProfiles = pGameClient->m_SkinProfiles.m_Profiles;
		if(vProfiles.empty())
		{
			pUi->DoLabel(&View, Localize("No saved profiles available yet. Save one first."), Metrics.m_BodySize, TEXTALIGN_MC);
			return CUi::POPUP_KEEP_OPEN;
		}

		if(pState->m_vPopupItemIds.size() != vProfiles.size())
		{
			pState->m_vPopupItemIds.resize(vProfiles.size());
			for(size_t Index = 0; Index < pState->m_vPopupItemIds.size(); ++Index)
				pState->m_vPopupItemIds[Index] = static_cast<int>(Index);
		}

		CListBox &List = pState->m_PopupList;
		const float RowHeight = Metrics.m_LineHeight * ui_token::tclient::profiles::GALLERY_ROW_LINES + Metrics.m_LineSpacing;
		List.SetActive(Active);
		List.SetWheelOwnerPriority(EUiWheelOwnerPriority::POPUP);
		List.SetScrollProfile(EQmScrollProfile::POPUP_LIST);
		List.SetCapsuleRows(Metrics.m_BodySize);
		List.SetContainerPadding(ui_token::list::ContainerPadding(RowHeight));
		List.SetContainerPaddingX(ui_token::list::ContainerPadding(RowHeight));
		List.SetDeferredItemFeedback(true);
		List.DoAutoSpacing(ui_token::list::ROW_SPACING);
		List.SetVisibleRowRange(1, ui_token::list::MAX_VISIBLE_ROWS);
		List.DoStart(RowHeight, static_cast<int>(vProfiles.size()), 2, ui_token::list::MAX_VISIBLE_ROWS, pState->m_PopupSelected, &View, false);
		static std::vector<SCountryFlagCellEntryState> s_vPopupFlagEntryStates;
		static std::vector<uint64_t> s_vPopupFlagEntryKeys;
		s_vPopupFlagEntryStates.resize(vProfiles.size());
		s_vPopupFlagEntryKeys.resize(vProfiles.size());
		const int64_t FlagNow = time_get();
		const int64_t FlagFrequency = std::max<int64_t>(1, time_freq());
		const auto ProfileFlagKey = [](const CProfile &Profile) {
			uint64_t Key = 1469598103934665603ULL;
			const auto Mix = [&Key](const char *pText) {
				Key ^= str_quickhash(pText != nullptr ? pText : "");
				Key *= 1099511628211ULL;
			};
			Key ^= Profile.m_Fields;
			Key *= 1099511628211ULL;
			Mix(Profile.m_Label);
			Mix(Profile.m_Name);
			Mix(Profile.m_Clan);
			Mix(Profile.m_SkinName);
			Key = Key * 1099511628211ULL + static_cast<uint64_t>(static_cast<uint32_t>(Profile.m_CountryFlag));
			return Key;
		};
		for(size_t Index = 0; Index < vProfiles.size(); ++Index)
		{
			const CListboxItem Item = List.DoNextItem(&pState->m_vPopupItemIds[Index], static_cast<int>(Index) == pState->m_PopupSelected);
			if(!Item.m_Visible)
				continue;
			const uint64_t FlagKey = ProfileFlagKey(vProfiles[Index]);
			if(s_vPopupFlagEntryKeys[Index] != FlagKey)
			{
				s_vPopupFlagEntryKeys[Index] = FlagKey;
				s_vPopupFlagEntryStates[Index] = SCountryFlagCellEntryState{};
			}
			const int64_t FlagEntryStart = ResolveCountryFlagCellEntryStart(s_vPopupFlagEntryStates[Index], true, pUi->MeasurementOnly(), FlagNow, FlagFrequency);
			DrawRoundedSurface(pUi, Item.m_Rect, ui_token::color::SURFACE_HIGHLIGHT, ui_token::color::BORDER_SUBTLE, ui_token::radius::MENU);
			List.DrawItemFeedback(static_cast<int>(Index), Item, ui_token::radius::MENU);
			qm_profiles_layout::RenderProfileCard(pUi, pGameClient, Item.m_ContentRect, vProfiles[Index], Metrics, nullptr, FlagEntryStart);
		}
		const int NewSelected = List.DoEnd();
		if(Active && NewSelected >= 0 && NewSelected < static_cast<int>(vProfiles.size()))
			pState->m_PopupSelected = NewSelected;
		const bool Picked = Active && pState->m_PopupSelected >= 0 && pState->m_PopupSelected < static_cast<int>(vProfiles.size()) &&
				    (List.WasItemSelected() || List.WasItemActivated());
		if(Picked)
		{
			const CProfile &Profile = vProfiles[pState->m_PopupSelected];
			const auto &OldIdentity = pState->m_Preset.m_aTees[pState->m_PopupTee];
			const auto OldMatch = qm_wheel_presets::MatchProfile(OldIdentity, vProfiles);
			const char *pOldTitle = pState->m_pEntryName != nullptr ? pState->m_pEntryName->GetString() : "";
			const char *pFallback = Localize("Identity");
			// 旧条目的占位标题和上一份身份自动填入的标题跟随选中的身份。
			const bool UseAutomaticTitle = pOldTitle[0] == '\0' ||
						       str_comp(pOldTitle, pFallback) == 0 ||
						       str_comp(pOldTitle, "Identity") == 0 ||
						       str_comp(pOldTitle, "身份") == 0 ||
						       str_comp(pOldTitle, OldIdentity.FixedName()) == 0 ||
						       (OldMatch && str_comp(pOldTitle, vProfiles[*OldMatch].m_Label) == 0);
			qm_wheel_presets::ApplyProfileToIdentity(Profile, pState->m_PopupTee, pState->m_Preset);
			if(pState->m_pEntryName != nullptr && UseAutomaticTitle)
			{
				const char *pTitle = Profile.m_Label[0] != '\0' ? Profile.m_Label : qm_wheel_presets::DefaultIdentityTitle(pState->m_Preset, vProfiles, pFallback);
				pState->m_pEntryName->Set(TruncateLabel(pTitle, pFallback).c_str());
			}
			pState->m_Rebuildable = true;
			return CUi::POPUP_CLOSE_CURRENT;
		}
		return CUi::POPUP_KEEP_OPEN;
	}

	int CollectAssetName(const char *pName, int IsDir, int DirType, void *pUser)
	{
		auto *pNames = static_cast<std::vector<std::string> *>(pUser);
		if(pName == nullptr || pName[0] == '\0' || pName[0] == '.')
			return 0;
		if(IsDir)
		{
			if(str_comp(pName, "default") == 0)
				return 0;
			pNames->emplace_back(pName);
			return 0;
		}
		if(!str_endswith(pName, ".png"))
			return 0;
		std::string Name(pName, str_length(pName) - 4);
		if(str_comp(Name.c_str(), "default") == 0)
			return 0;
		pNames->push_back(std::move(Name));
		return 0;
	}

	std::vector<std::string> CollectAssetOptions(IStorage *pStorage, int Category, const std::string &Current)
	{
		std::vector<std::string> vNames;
		const char *pCategoryId = qm_wheel_presets::AssetCategoryId(Category);
		const SAssetResourceCategory *pCategory = FindAssetResourceCategory(pCategoryId);
		if(pStorage != nullptr && pCategory != nullptr)
			pStorage->ListDirectory(IStorage::TYPE_ALL, pCategory->m_pInstallFolder, CollectAssetName, &vNames);
		EnsureDefaultAssetVisible(vNames);
		EnsureBlankAssetVisible(vNames);
		if(!Current.empty() && std::find(vNames.begin(), vNames.end(), Current) == vNames.end())
			vNames.push_back(Current);
		std::sort(vNames.begin(), vNames.end(), [](const std::string &Left, const std::string &Right) {
			return AssetResourceNameLess(Left, Right);
		});
		vNames.erase(std::unique(vNames.begin(), vNames.end()), vNames.end());
		return vNames;
	}

	const char *AssetDisplayName(const std::string &Name)
	{
		if(Name.empty() || Name == "default")
			return Localize("Default");
		if(IsBlankAssetName(Name))
			return Localize("Blank: hides this asset");
		return Name.c_str();
	}

	struct SAssetEditorState
	{
		CUi *m_pUi = nullptr;
		CGameClient *m_pGameClient = nullptr;
		IStorage *m_pStorage = nullptr;
		ITextRender *m_pTextRender = nullptr;
		SSettingsContentMetrics m_Metrics;
		IUiContext m_Ctx;
		qm_wheel_presets::SPreset m_Preset;
		bool m_Rebuildable = false;
		int m_PopupCategory = -1;
		int m_PopupSelected = -1;
		int m_PopupHovered = -1;
		bool m_RequestPopup = false;
		bool m_PopupOpen = false;
		SPopupMenuId m_PopupId;
		CListBox m_PopupList;
		std::vector<std::string> m_vOptions;
		std::vector<int> m_vItemIds;
		std::shared_ptr<CFullAsyncImageLoadJob> m_pPreviewJob;
		std::string m_PreviewJobKey;
		std::shared_ptr<STooltipImage> m_pPreviewImage;
		std::string m_PreviewImageKey;
		std::string m_PreviewFailedKey;
		std::vector<std::shared_ptr<STooltipImage>> m_vRetiredPreviewImages;
		std::string m_PreviewHoverKey;
		double m_PreviewHoverSince = 0.0;
		CButtonContainer m_aCategoryButtons[qm_wheel_presets::NUM_ASSETS];
		CButtonContainer m_PopupClose;
		ui_widget::SSecondaryPanelLabel m_PopupTitle;
		ui_widget::SSecondaryPanelLabel m_PopupCaption;

		void ClearPreview(IGraphics *)
		{
			m_pPreviewJob.reset();
			m_PreviewJobKey.clear();
			m_PreviewHoverKey.clear();
			m_PreviewFailedKey.clear();
			if(m_pPreviewImage != nullptr)
			{
				if(m_pPreviewImage.use_count() == 1)
					m_pPreviewImage->Release();
				else
					m_vRetiredPreviewImages.push_back(std::move(m_pPreviewImage));
			}
			m_pPreviewImage.reset();
			m_PreviewImageKey.clear();
		}
	};

	SAssetEditorState &AssetEditor()
	{
		static SAssetEditorState s_State;
		return s_State;
	}

	struct SAssetPreviewSearch
	{
		std::string m_Name;
	};

	int CollectFirstAssetPng(const char *pName, int IsDir, int DirType, void *pUser)
	{
		auto *pSearch = static_cast<SAssetPreviewSearch *>(pUser);
		if(pSearch->m_Name.empty() && !IsDir && pName != nullptr && pName[0] != '\0' && pName[0] != '.' && str_endswith(pName, ".png"))
			pSearch->m_Name = pName;
		return pSearch->m_Name.empty() ? 0 : 1;
	}

	void CollectAssetPreviewPaths(IStorage *pStorage, int Category, const std::string &Name, std::vector<std::string> &vPaths)
	{
		const char *pCategoryId = qm_wheel_presets::AssetCategoryId(Category);
		const SAssetResourceCategory *pCategory = FindAssetResourceCategory(pCategoryId);
		if(pStorage == nullptr || pCategory == nullptr || Name.empty() || IsBlankAssetName(Name))
			return;
		char aPath[IO_MAX_PATH_LENGTH];
		if(Name == "default")
		{
			// “默认”不是空白项：它指向随包 data 里的实际贴图。先允许分类目录里
			// 的 default.png 覆盖，再回落到客户端内置的原始资源文件。
			str_format(aPath, sizeof(aPath), "assets/%s/default.png", pCategoryId);
			vPaths.emplace_back(aPath);
			if(str_comp(pCategoryId, "entities") == 0)
			{
				vPaths.emplace_back("editor/entities_clear/ddnet.png");
			}
			else
			{
				const char *pBuiltin = nullptr;
				if(str_comp(pCategoryId, "game") == 0)
					pBuiltin = "game.png";
				else if(str_comp(pCategoryId, "emoticons") == 0)
					pBuiltin = "emoticons.png";
				else if(str_comp(pCategoryId, "particles") == 0)
					pBuiltin = "particles.png";
				else if(str_comp(pCategoryId, "hud") == 0)
					pBuiltin = "hud.png";
				else if(str_comp(pCategoryId, "extras") == 0)
					pBuiltin = "extras.png";
				else
					pBuiltin = BuiltinSingleFileAssetFilename(*pCategory);
				if(pBuiltin != nullptr)
					vPaths.emplace_back(pBuiltin);
			}
			return;
		}
		str_format(aPath, sizeof(aPath), "assets/%s/%s.png", pCategoryId, Name.c_str());
		vPaths.emplace_back(aPath);
		str_format(aPath, sizeof(aPath), "assets/%s/%s/%s.png", pCategoryId, Name.c_str(), pCategoryId);
		vPaths.emplace_back(aPath);
		str_format(aPath, sizeof(aPath), "assets/%s/%s/%s.png", pCategoryId, Name.c_str(), Name.c_str());
		vPaths.emplace_back(aPath);
		if(pCategory->m_Kind == EAssetResourceKind::DIRECTORY)
		{
			SAssetPreviewSearch Search;
			str_format(aPath, sizeof(aPath), "assets/%s/%s", pCategoryId, Name.c_str());
			pStorage->ListDirectory(IStorage::TYPE_ALL, aPath, CollectFirstAssetPng, &Search);
			if(!Search.m_Name.empty())
			{
				str_format(aPath, sizeof(aPath), "assets/%s/%s/%s", pCategoryId, Name.c_str(), Search.m_Name.c_str());
				vPaths.emplace_back(aPath);
			}
		}
	}

	std::shared_ptr<STooltipImage> CreateAssetPlaceholderImage(IGraphics *pGraphics, bool Blank)
	{
		if(pGraphics == nullptr)
			return {};
		constexpr int Width = 96;
		constexpr int Height = 54;
		constexpr int Cell = 8;
		CImageInfo Image;
		Image.m_Width = Width;
		Image.m_Height = Height;
		Image.m_Format = CImageInfo::FORMAT_RGBA;
		Image.m_pData = static_cast<uint8_t *>(std::malloc((size_t)Width * Height * 4));
		if(Image.m_pData == nullptr)
			return {};
		const ColorRGBA Dark = Blank ? ui_token::tclient::bindwheel::ASSET_PLACEHOLDER_BLANK_DARK :
					       ui_token::tclient::bindwheel::ASSET_PLACEHOLDER_DEFAULT_DARK;
		const ColorRGBA Light = Blank ? ui_token::tclient::bindwheel::ASSET_PLACEHOLDER_BLANK_LIGHT :
						ui_token::tclient::bindwheel::ASSET_PLACEHOLDER_DEFAULT_LIGHT;
		for(int Y = 0; Y < Height; ++Y)
		{
			for(int X = 0; X < Width; ++X)
			{
				const ColorRGBA Color = ((X / Cell) + (Y / Cell)) % 2 == 0 ? Dark : Light;
				uint8_t *pPixel = &Image.m_pData[((size_t)Y * Width + X) * 4];
				pPixel[0] = (uint8_t)round_truncate(Color.r * 255);
				pPixel[1] = (uint8_t)round_truncate(Color.g * 255);
				pPixel[2] = (uint8_t)round_truncate(Color.b * 255);
				pPixel[3] = 255;
			}
		}
		IGraphics::CTextureHandle Texture = pGraphics->LoadTextureRawMove(Image, IGraphics::TEXLOAD_NO_MIPMAPS,
			Blank ? "qm-bind-asset-blank" : "qm-bind-asset-default");
		if(!Texture.IsValid())
			return {};
		auto pPreview = QmCreateTooltipImage(pGraphics, Texture, Width, Height);
		if(pPreview == nullptr)
			pGraphics->UnloadTexture(&Texture);
		return pPreview;
	}

	void RetirePreviewImage(SAssetEditorState &State, std::shared_ptr<STooltipImage> pImage);

	void SetAssetPlaceholderPreview(SAssetEditorState &State, IGraphics *pGraphics, const std::string &Key, bool Blank)
	{
		if(Key == State.m_PreviewImageKey)
			return;
		State.m_pPreviewJob.reset();
		State.m_PreviewJobKey.clear();
		auto pPreview = CreateAssetPlaceholderImage(pGraphics, Blank);
		if(pPreview == nullptr)
		{
			State.m_PreviewFailedKey = Key;
			return;
		}
		RetirePreviewImage(State, std::move(State.m_pPreviewImage));
		State.m_pPreviewImage = std::move(pPreview);
		State.m_PreviewImageKey = Key;
	}

	void CollectSettledPreviewImages(SAssetEditorState &State)
	{
		for(auto Iter = State.m_vRetiredPreviewImages.begin(); Iter != State.m_vRetiredPreviewImages.end();)
		{
			if(Iter->use_count() == 1)
			{
				(*Iter)->Release();
				Iter = State.m_vRetiredPreviewImages.erase(Iter);
			}
			else
			{
				++Iter;
			}
		}
	}

	void RetirePreviewImage(SAssetEditorState &State, std::shared_ptr<STooltipImage> pImage)
	{
		if(pImage == nullptr)
			return;
		if(pImage.use_count() == 1)
		{
			pImage->Release();
			return;
		}
		State.m_vRetiredPreviewImages.push_back(std::move(pImage));
	}

	void PollAssetPreview(SAssetEditorState &State, IGraphics *pGraphics)
	{
		CollectSettledPreviewImages(State);
		if(State.m_pPreviewJob == nullptr || !State.m_pPreviewJob->IsCompleted())
			return;
		const std::string Key = State.m_PreviewJobKey;
		CFullAsyncImageLoadJob::SResult Result = State.m_pPreviewJob->GetResult();
		State.m_pPreviewJob.reset();
		State.m_PreviewJobKey.clear();
		if(!Result.m_Success || pGraphics == nullptr || Result.m_Image.m_Width == 0 || Result.m_Image.m_Height == 0)
		{
			if(!Key.empty())
				State.m_PreviewFailedKey = Key;
			if(Key.size() > 8 && Key.compare(Key.size() - 8, 8, "|default") == 0)
				SetAssetPlaceholderPreview(State, pGraphics, Key, false);
			return;
		}
		const int Width = (int)Result.m_Image.m_Width;
		const int Height = (int)Result.m_Image.m_Height;
		IGraphics::CTextureHandle Texture = pGraphics->LoadTextureRawMove(Result.m_Image, IGraphics::TEXLOAD_NO_MIPMAPS, Key.c_str());
		if(!Texture.IsValid())
		{
			State.m_PreviewFailedKey = Key;
			if(Key.size() > 8 && Key.compare(Key.size() - 8, 8, "|default") == 0)
				SetAssetPlaceholderPreview(State, pGraphics, Key, false);
			return;
		}
		auto pImage = QmCreateTooltipImage(pGraphics, Texture, Width, Height);
		if(pImage == nullptr)
		{
			pGraphics->UnloadTexture(&Texture);
			State.m_PreviewFailedKey = Key;
			return;
		}
		RetirePreviewImage(State, std::move(State.m_pPreviewImage));
		State.m_pPreviewImage = std::move(pImage);
		State.m_PreviewImageKey = Key;
	}

	void RequestAssetPreview(SAssetEditorState &State, IStorage *pStorage, IGraphics *pGraphics, int Category, const std::string &Name)
	{
		const std::string Key = std::to_string(Category) + "|" + Name;
		const double Now = time_get() / static_cast<double>(time_freq());
		if(Key != State.m_PreviewHoverKey)
		{
			State.m_PreviewHoverKey = Key;
			State.m_PreviewHoverSince = Now;
		}
		if(Key == State.m_PreviewImageKey || Key == State.m_PreviewJobKey || Key == State.m_PreviewFailedKey)
			return;
		if(IsBlankAssetName(Name))
		{
			SetAssetPlaceholderPreview(State, pGraphics, Key, true);
			return;
		}
		// 悬停稳定一小段再发作业，快速扫过列表不会为每一行都排一次 PNG 解码。
		if(Now - State.m_PreviewHoverSince < ui_token::tclient::bindwheel::ASSET_PREVIEW_HOVER_DELAY_SECONDS)
			return;
		// 最多只保留一个在途作业；旧作业完成后下一帧再补新悬停项。
		if(State.m_pPreviewJob != nullptr && !State.m_pPreviewJob->IsCompleted())
			return;
		std::vector<std::string> vPaths;
		CollectAssetPreviewPaths(pStorage, Category, Name, vPaths);
		if(vPaths.empty())
		{
			SetAssetPlaceholderPreview(State, pGraphics, Key, false);
			return;
		}
		if(State.m_pGameClient == nullptr || State.m_pGameClient->Engine() == nullptr)
			return;
		auto pJob = QmTryQueueSettingsAssetImage(std::move(vPaths), pStorage, *State.m_pGameClient->Engine(), Name.c_str(),
			IStorage::TYPE_ALL, ui_token::tooltip::PREVIEW_TEXTURE_MAX_SIZE);
		if(pJob == nullptr)
			return;
		State.m_pPreviewJob = std::move(pJob);
		State.m_PreviewJobKey = Key;
	}

	CUi::EPopupMenuFunctionResult PopupAssetPicker(void *pContext, CUIRect View, bool Active)
	{
		auto *pState = static_cast<SAssetEditorState *>(pContext);
		if(pState == nullptr || pState->m_pUi == nullptr || pState->m_pGameClient == nullptr ||
			pState->m_PopupCategory < 0 || pState->m_PopupCategory >= qm_wheel_presets::NUM_ASSETS)
			return CUi::POPUP_CLOSE_CURRENT;
		CUi *pUi = pState->m_pUi;
		CGameClient *pGameClient = pState->m_pGameClient;
		const SSettingsContentMetrics Metrics = pState->m_Metrics;
		const SUiTheme Theme = ResolveConfiguredSecondaryPanelTheme();
		IUiContext Ctx = pState->m_Ctx;
		Ctx.m_pTheme = &Theme;
		CUiScopedSurfaceText SurfaceText(pState->m_pTextRender, Theme.m_Surface);

		ui_widget::CSecondaryPanel Panel(Ctx, View, Active,
			ui_widget::ResolveSecondaryPanelMetrics(pUi->Screen()->w, ESettingsSecondaryPanelKind::LIBRARY, Metrics.m_UiScale), {});
		if(Panel.Header(pState->m_PopupTitle, pState->m_PopupClose, Localize("Choose an asset"), &pState->m_PopupCaption,
			   Localize(qm_wheel_presets::AssetCategoryName(pState->m_PopupCategory))))
			return CUi::POPUP_CLOSE_CURRENT;
		View = Panel.ContentRect();

		if(pState->m_vItemIds.size() != pState->m_vOptions.size())
		{
			pState->m_vItemIds.resize(pState->m_vOptions.size());
			for(size_t Index = 0; Index < pState->m_vItemIds.size(); ++Index)
				pState->m_vItemIds[Index] = static_cast<int>(Index);
		}

		CListBox &List = pState->m_PopupList;
		const float RowHeight = Metrics.m_LineHeight * ui_token::tclient::bindwheel::ASSET_ROW_HEIGHT_ROWS;
		const float ListPadding = ui_token::list::ContainerPadding(RowHeight);
		const float ListSpacing = ui_token::list::ROW_SPACING;
		// 行距只存在于行与行之间：由可用内容高度反推行数时要补回最后一行少掉的那条
		// 行距，否则刚好整数行的视口会被算成少一行，列表底部又空出一条。
		const float ContentHeight = std::max(0.0f, View.h - ui_token::tclient::bindwheel::ASSET_LIST_PADDING_FACTOR * ListPadding);
		const int MaxRows = std::max(1, static_cast<int>(std::lround((ContentHeight + ListSpacing) /
									     (RowHeight + ListSpacing))));
		const int VisibleRows = ui_token::list::VisibleRows(static_cast<int>(pState->m_vOptions.size()), 1, 1, std::min(MaxRows, ui_token::list::MAX_VISIBLE_ROWS));
		const float ListHeight = std::min(View.h, ui_token::list::PaddedRowsHeight(VisibleRows, RowHeight, ListSpacing, ListPadding));
		CUIRect ListView = View;
		ListView.h = ListHeight;
		List.SetActive(Active);
		List.SetWheelOwnerPriority(EUiWheelOwnerPriority::POPUP);
		List.SetScrollProfile(EQmScrollProfile::POPUP_LIST);
		List.SetCapsuleRows(Metrics.m_BodySize);
		List.SetContainerPadding(ListPadding);
		List.SetContainerPaddingX(ListPadding);
		List.SetDeferredItemFeedback(true);
		List.DoAutoSpacing(ListSpacing);
		// 这里此前没有显式放宽可见行数，SetCapsuleRows 的默认上限是 3 行；
		// 资源分类稍多就会被压成三行加滚动条。
		List.SetVisibleRowRange(1, std::min(MaxRows, ui_token::list::MAX_VISIBLE_ROWS));
		List.DoStart(RowHeight, static_cast<int>(pState->m_vOptions.size()), 1, std::min(MaxRows, ui_token::list::MAX_VISIBLE_ROWS), pState->m_PopupSelected, &ListView, false);
		if(pState->m_PopupHovered < 0)
			pState->m_PopupHovered = pState->m_PopupSelected;
		int HoveredIndex = -1;
		CUIRect HoveredRowRect;
		for(size_t Index = 0; Index < pState->m_vOptions.size(); ++Index)
		{
			const CListboxItem Item = List.DoNextItem(&pState->m_vItemIds[Index], static_cast<int>(Index) == pState->m_PopupSelected);
			if(!Item.m_Visible)
				continue;
			List.DrawItemFeedback(static_cast<int>(Index), Item, ui_token::list::ContainerRadius(Item.m_Rect.w, Item.m_Rect.h));
			pUi->DoLabel(&Item.m_ContentRect, AssetDisplayName(pState->m_vOptions[Index]), Metrics.m_BodySize, TEXTALIGN_ML);
			if(Item.m_Rect.Inside(pUi->MousePos()))
			{
				pState->m_PopupHovered = static_cast<int>(Index);
				HoveredIndex = static_cast<int>(Index);
				HoveredRowRect = Item.m_Rect;
			}
		}
		const int NewSelected = List.DoEnd();
		PollAssetPreview(*pState, pGameClient->Graphics());
		if(HoveredIndex >= 0)
		{
			const std::string &HoveredName = pState->m_vOptions[HoveredIndex];
			RequestAssetPreview(*pState, pState->m_pStorage, pGameClient->Graphics(), pState->m_PopupCategory, HoveredName);
			const std::string Key = std::to_string(pState->m_PopupCategory) + "|" + HoveredName;
			const std::shared_ptr<const STooltipImage> pPreview = pState->m_PreviewImageKey == Key ? pState->m_pPreviewImage : nullptr;
			// 资源名已经写在列表行里，气泡只放预览图；标题重复出现没有信息量。
			pGameClient->m_Tooltips.DoToolTipWithImage(&pState->m_vItemIds[HoveredIndex], &HoveredRowRect, "", pPreview);
		}
		if(Active && NewSelected >= 0 && NewSelected < static_cast<int>(pState->m_vOptions.size()))
			pState->m_PopupSelected = NewSelected;
		const bool Picked = Active && pState->m_PopupSelected >= 0 && pState->m_PopupSelected < static_cast<int>(pState->m_vOptions.size()) &&
				    (List.WasItemSelected() || List.WasItemActivated());
		if(Picked)
		{
			pState->m_Preset.m_Type = qm_wheel_presets::EType::ASSETS;
			pState->m_Preset.m_aAssets[pState->m_PopupCategory] = pState->m_vOptions[pState->m_PopupSelected];
			pState->m_Rebuildable = true;
			return CUi::POPUP_CLOSE_CURRENT;
		}
		return CUi::POPUP_KEEP_OPEN;
	}

	std::string WheelNameFromPath(const char *pPath, const char *pFallback)
	{
		const std::string Raw = pPath != nullptr ? pPath : "";
		std::string Normalized = Raw;
		std::replace(Normalized.begin(), Normalized.end(), '\\', '/');

		// 旧脚本通常放在 Bind/<轮盘名>/... 下，优先取 Bind 后的第一层目录；
		// 这样 "Bind\\改名字\\改名字_轮盘版\\加载轮盘.cfg" 迁移后直接叫 "改名字"，
		// 而不是所有轮盘都叫 "加载轮盘"。
		std::string Lower = Normalized;
		std::transform(Lower.begin(), Lower.end(), Lower.begin(), [](unsigned char Char) { return (char)std::tolower(Char); });
		std::string Name;
		for(const std::string Prefix : {"bind/", "binds/"})
		{
			const size_t Pos = Lower.find(Prefix);
			if(Pos == std::string::npos)
				continue;
			const size_t Start = Pos + Prefix.size();
			const size_t End = Normalized.find('/', Start);
			if(End != std::string::npos && End > Start)
			{
				Name = Normalized.substr(Start, End - Start);
				break;
			}
		}
		if(Name.empty())
		{
			Name = Normalized;
			const size_t Separator = Name.find_last_of('/');
			if(Separator != std::string::npos)
				Name.erase(0, Separator + 1);
			if(Name.size() >= 4 && str_comp_nocase(Name.c_str() + Name.size() - 4, ".cfg") == 0)
				Name.resize(Name.size() - 4);
		}
		if(Name.empty())
			Name = pFallback != nullptr ? pFallback : Localize("Legacy wheel");
		if(Name.size() >= BINDWHEEL_MAX_NAME)
			Name.resize(BINDWHEEL_MAX_NAME - 1);
		return Name;
	}

	qm_bind_menu::EMenu CommonTypeFor(CGameClient *pGameClient, const std::vector<CBindWheel::CBind> &vBinds)
	{
		std::optional<qm_bind_menu::EMenu> CommonType;
		bool Mixed = false;
		for(const auto &Bind : vBinds)
		{
			const auto Type = pGameClient->m_BindWheel.ClassifyCommand(Bind.m_aCommand);
			if(!Type)
			{
				Mixed = true;
				continue;
			}
			if(!CommonType)
				CommonType = Type;
			else if(*CommonType != *Type)
				Mixed = true;
		}
		return CommonType && !Mixed ? *CommonType : qm_bind_menu::EMenu::CUSTOM;
	}

	std::vector<SLegacyMigrationCandidate> DiscoverLegacyWheels(CGameClient *pGameClient, std::vector<SLegacyMigrationIssue> &vIssues)
	{
		std::vector<SLegacyMigrationCandidate> vCandidates;
		vIssues.clear();
		const size_t WheelLimit = static_cast<size_t>(BINDWHEEL_MAX_MENUS);
		const size_t MaxCandidates = WheelLimit > pGameClient->m_BindWheel.m_vWheels.size() ?
						     WheelLimit - pGameClient->m_BindWheel.m_vWheels.size() :
						     0;
		if(MaxCandidates == 0)
			return vCandidates;
		CBinds &Binds = pGameClient->m_Binds;
		std::vector<SLegacyMigrationIssue> vFailed;
		for(int Modifier = 0; Modifier < KeyModifier::COMBINATION_COUNT; ++Modifier)
		{
			for(int Key = 0; Key < KEY_LAST; ++Key)
			{
				const char *pCommand = Binds.Get(Key, Modifier);
				if(pCommand[0] == '\0')
					continue;
				const auto Path = qm_wheel_presets::LegacyWheelExecPath(pCommand);
				if(!Path)
					continue;
				const CBindSlot Slot(Key, Modifier);
				char aKeyName[128];
				Binds.GetKeyBindName(Key, Modifier, aKeyName, sizeof(aKeyName));
				const auto Text = pGameClient->m_BindWheel.ReadExecConfig(Path->c_str());
				if(!Text)
				{
					vFailed.push_back({Slot, aKeyName, *Path, SLegacyMigrationIssue::EReason::UNREADABLE});
					continue;
				}
				const auto Config = qm_wheel_presets::ParseLegacyWheelConfig(*Text);
				if(!Config)
				{
					vFailed.push_back({Slot, aKeyName, *Path, SLegacyMigrationIssue::EReason::INCOMPLETE});
					continue;
				}
				if(Config->m_vEntries.empty())
				{
					vFailed.push_back({Slot, aKeyName, *Path, SLegacyMigrationIssue::EReason::EMPTY});
					continue;
				}

				SLegacyMigrationCandidate Candidate;
				Candidate.m_vSlots.push_back(Slot);
				Candidate.m_vKeyNames.emplace_back(aKeyName);
				Candidate.m_SourcePath = *Path;
				Candidate.m_Name = WheelNameFromPath(Path->c_str(), aKeyName);
				Candidate.m_Layout = static_cast<EQmBindWheelLayout>(std::clamp(g_Config.m_QmBindWheelLayout, 0, 1));

				for(const auto &Entry : Config->m_vEntries)
				{
					if(Candidate.m_vBinds.size() >= BINDWHEEL_MAX_BINDS)
						break;
					CBindWheel::CBind Bind;
					str_copy(Bind.m_aName, Entry.m_Name.c_str());
					str_copy(Bind.m_aCommand, Entry.m_Command.c_str());
					Candidate.m_vBinds.push_back(Bind);
				}
				Candidate.m_Type = CommonTypeFor(pGameClient, Candidate.m_vBinds);
				vCandidates.push_back(std::move(Candidate));
				if(vCandidates.size() >= MaxCandidates)
					return vCandidates;
			}
		}

		// cfg 被删除或路径失效时，按当前 +bindwheel 实际展示的旧公共条目回退迁移。
		// 这些条目本来就在 settings.cfg 里，迁移只读配置，不改旧文件。
		std::vector<CBindWheel::CBind> vPublicBinds;
		for(const auto &Bind : pGameClient->m_BindWheel.m_vBinds)
		{
			if(Bind.m_aWheel[0] == '\0')
				vPublicBinds.push_back(Bind);
			if(vPublicBinds.size() >= BINDWHEEL_MAX_BINDS)
				break;
		}
		if(!vPublicBinds.empty())
		{
			for(const auto &Issue : vFailed)
			{
				if(Issue.m_Reason != SLegacyMigrationIssue::EReason::UNREADABLE)
					continue;
				auto Existing = std::find_if(vCandidates.begin(), vCandidates.end(), [&](const SLegacyMigrationCandidate &Candidate) {
					return Candidate.m_Fallback && Candidate.m_SourcePath == Issue.m_Path;
				});
				if(Existing != vCandidates.end())
				{
					Existing->m_vSlots.push_back(Issue.m_Slot);
					Existing->m_vKeyNames.push_back(Issue.m_KeyName);
					continue;
				}
				if(vCandidates.size() >= MaxCandidates)
					break;
				SLegacyMigrationCandidate Candidate;
				Candidate.m_Fallback = true;
				Candidate.m_vSlots.push_back(Issue.m_Slot);
				Candidate.m_vKeyNames.push_back(Issue.m_KeyName);
				Candidate.m_SourcePath = Issue.m_Path;
				Candidate.m_Name = WheelNameFromPath(Issue.m_Path.c_str(), Issue.m_KeyName.c_str());
				Candidate.m_Layout = static_cast<EQmBindWheelLayout>(std::clamp(g_Config.m_QmBindWheelLayout, 0, 1));
				Candidate.m_vBinds = vPublicBinds;
				Candidate.m_Type = CommonTypeFor(pGameClient, Candidate.m_vBinds);
				vCandidates.push_back(std::move(Candidate));
			}
		}
		vIssues = std::move(vFailed);
		return vCandidates;
	}

	bool ApplyLegacyWheel(CGameClient *pGameClient, const SLegacyMigrationCandidate &Candidate)
	{
		auto &BindWheel = pGameClient->m_BindWheel;
		if(Candidate.m_vSlots.empty())
			return false;

		const int Wheel = BindWheel.AddWheel(Candidate.m_Name.c_str(), Candidate.m_Type, Candidate.m_Layout);
		if(Wheel < 0)
			return false;
		const std::string WheelId = BindWheel.m_vWheels[Wheel].m_aId;
		for(const auto &Bind : Candidate.m_vBinds)
		{
			if(!BindWheel.AddBindToWheel(WheelId.c_str(), Bind.m_aName, Bind.m_aCommand))
			{
				BindWheel.RemoveWheel(Wheel);
				return false;
			}
		}

		std::vector<CBindSlot> vRebound;
		std::vector<std::string> vOriginals;
		for(size_t Index = 0; Index < Candidate.m_vSlots.size(); ++Index)
		{
			const CBindSlot &Slot = Candidate.m_vSlots[Index];
			const std::string Original = pGameClient->m_Binds.Get(Slot);
			const auto Command = qm_wheel_presets::MigrateLegacyWheelCommand(Original, Candidate.m_SourcePath, WheelId);
			if(!Command || !pGameClient->m_Binds.Rebind(Slot, Slot, Command->c_str()))
			{
				for(size_t Rebound = 0; Rebound < vRebound.size(); ++Rebound)
					pGameClient->m_Binds.Rebind(vRebound[Rebound], vRebound[Rebound], vOriginals[Rebound].c_str());
				BindWheel.RemoveWheel(Wheel);
				return false;
			}
			vRebound.push_back(Slot);
			vOriginals.push_back(Original);
		}
		return true;
	}
} // namespace

CUi::EPopupMenuFunctionResult CMenus::PopupQmMigrateLegacyWheels(void *pContext, CUIRect View, const bool Active)
{
	auto &State = *static_cast<SMigrationState *>(pContext);
	CMenus *pMenus = State.m_pMenus;
	if(pMenus == nullptr)
		return CUi::POPUP_CLOSE_CURRENT;
	CUi *pUi = pMenus->Ui();
	const SSettingsContentMetrics Metrics = ResolveSettingsContentMetrics(View.w);
	View.Margin(Metrics.m_LineSpacing, &View);

	CUIRect Header, Body, Footer;
	View.HSplitTop(Metrics.m_LineHeight * ui_token::tclient::bindwheel::MIGRATION_HEADER_HEIGHT_ROWS, &Header, &View);
	View.HSplitTop(Metrics.m_LineSpacing, nullptr, &View);
	View.HSplitBottom(Metrics.m_ButtonHeight, &View, &Footer);
	View.HSplitTop(Metrics.m_LineSpacing, nullptr, &View);
	Body = View;

	{
		SLabelProperties Props;
		Props.m_MaxWidth = Header.w;
		Props.m_EllipsisAtEnd = true;
		CUIRect Title, Hint;
		Header.HSplitTop(Metrics.m_LineHeight * ui_token::tclient::bindwheel::MIGRATION_TITLE_HEIGHT_ROWS, &Title, &Hint);
		pUi->DoLabel(&Title, Localize("Migrate legacy bind wheels"), Metrics.m_BodySize, TEXTALIGN_ML, Props);
		pUi->TextRender()->TextColor(ui_token::color::TEXT_TIP);
		pUi->DoLabel(&Hint,
			Localize("Recognition: one key runs an exec cfg together with +bindwheel.\nThe cfg is read only; add_bindwheel / bindwheel lines are imported."),
			Metrics.m_SmallSize, TEXTALIGN_ML, Props);
		pUi->TextRender()->TextColor(pUi->TextRender()->DefaultTextColor());
	}

	if(State.m_vCandidates.empty())
	{
		CUIRect Title, Issues;
		Body.HSplitTop(Metrics.m_LineHeight * ui_token::tclient::bindwheel::MIGRATION_EMPTY_TITLE_HEIGHT_ROWS, &Title, &Issues);
		const bool HasIssues = !State.m_vIssues.empty();
		pUi->DoLabel(&Title,
			HasIssues ? Localize("Legacy keys found, but their cfg files could not be imported.") : Localize("No legacy bind wheels found."),
			Metrics.m_BodySize, TEXTALIGN_ML);
		if(HasIssues)
		{
			CSettingsContentLayoutFlow Flow(Issues);
			for(size_t Index = 0; Index < State.m_vIssues.size() && Index < 6; ++Index)
			{
				const auto &Issue = State.m_vIssues[Index];
				CUIRect Row;
				char aId[64];
				str_format(aId, sizeof(aId), "bind-migration-issue-%d", (int)Index);
				if(!Flow.Control(aId, Metrics.m_LineHeight, Row))
					break;
				const char *pReason = Issue.m_Reason == SLegacyMigrationIssue::EReason::UNREADABLE ? Localize("cfg not found or unreadable") :
						      Issue.m_Reason == SLegacyMigrationIssue::EReason::INCOMPLETE ? Localize("cfg is not a legacy wheel script") :
														     Localize("cfg has no bindwheel entries");
				const std::string DisplayKeyName = qm_bind_editor::FormatStandardBindKeyName(Issue.m_Slot.m_Key, Issue.m_Slot.m_ModifierMask, Issue.m_KeyName.c_str());
				char aText[512];
				str_format(aText, sizeof(aText), "%s  ·  %s  ·  %s", DisplayKeyName.c_str(), Issue.m_Path.c_str(), pReason);
				SLabelProperties IssueProps;
				IssueProps.m_MaxWidth = Row.w;
				IssueProps.m_EllipsisAtEnd = true;
				pUi->DoLabel(&Row, aText, Metrics.m_SmallSize, TEXTALIGN_ML, IssueProps);
			}
		}
	}
	else
	{
		CUIRect ListRect, PreviewRect;
		const float MaxListWidth = std::max(0.0f, Body.w * ui_token::tclient::bindwheel::MIGRATION_LIST_MAX_WIDTH_RATIO);
		const float MinListWidth = std::min(MaxListWidth, Metrics.m_LineHeight * ui_token::tclient::bindwheel::MIGRATION_LIST_MIN_WIDTH_ROWS);
		const float ListWidth = std::clamp(Body.w * ui_token::tclient::bindwheel::MIGRATION_LIST_WIDTH_RATIO, MinListWidth, MaxListWidth);
		CUIRect Columns = Body;
		Columns.VSplitLeft(ListWidth, &ListRect, &PreviewRect);
		PreviewRect.VSplitLeft(Metrics.m_LineSpacing, nullptr, &PreviewRect);

		const float RowHeight = Metrics.m_ListRowHeight;
		const float Padding = ui_token::list::ContainerPadding(RowHeight);
		const int Rows = ui_token::list::VisibleRows((int)State.m_vCandidates.size(), 1, 1, 5);
		State.m_List.SetActive(Active);
		State.m_List.SetScrollProfile(EQmScrollProfile::SETTINGS_INNER);
		State.m_List.SetCapsuleRows(Metrics.m_BodySize);
		State.m_List.SetContainerPadding(Padding);
		State.m_List.SetContainerPaddingX(Padding);
		State.m_List.SetDeferredItemFeedback(true);
		State.m_List.SetVisibleRowRange(Rows, Rows);
		State.m_List.DoAutoSpacing(ui_token::list::ROW_SPACING);
		State.m_List.DoStart(RowHeight, (int)State.m_vCandidates.size(), 1, 2, State.m_Selected, &ListRect);
		for(int Index = 0; Index < (int)State.m_vCandidates.size(); ++Index)
		{
			const CListboxItem Item = State.m_List.DoNextItem(&State.m_aItemIds[Index], Index == State.m_Selected);
			if(!Item.m_Visible)
				continue;
			CUIRect OptionRect = Item.m_ContentRect;
			State.m_List.DrawItemFeedback(Index, Item, ui_token::list::ContainerRadius(Item.m_Rect.w, Item.m_Rect.h));
			const auto &Candidate = State.m_vCandidates[Index];
			char aLabel[256];
			const int KeyCount = (int)Candidate.m_vSlots.size();
			const CBindSlot FirstSlot = Candidate.m_vSlots.empty() ? EMPTY_BIND_SLOT : Candidate.m_vSlots[0];
			const std::string FirstKeyName = qm_bind_editor::FormatStandardBindKeyName(FirstSlot.m_Key, FirstSlot.m_ModifierMask,
				Candidate.m_vKeyNames.empty() ? nullptr : Candidate.m_vKeyNames[0].c_str());
			if(KeyCount > 1)
				str_format(aLabel, sizeof(aLabel), "%s +%d  ·  %s  ·  %d", FirstKeyName.c_str(), KeyCount - 1,
					Candidate.m_Name.c_str(), (int)Candidate.m_vBinds.size());
			else
				str_format(aLabel, sizeof(aLabel), "%s  ·  %s  ·  %d", FirstKeyName.c_str(),
					Candidate.m_Name.c_str(), (int)Candidate.m_vBinds.size());
			pUi->DoLabel(&OptionRect, aLabel, Metrics.m_BodySize, TEXTALIGN_ML);
		}
		const int NewSelected = State.m_List.DoEnd();
		if(Active && NewSelected >= 0 && NewSelected < (int)State.m_vCandidates.size())
			State.m_Selected = NewSelected;

		const auto &Candidate = State.m_vCandidates[std::clamp(State.m_Selected, 0, (int)State.m_vCandidates.size() - 1)];
		CSettingsContentLayoutFlow Flow(PreviewRect);
		CUIRect Info, Preview;
		if(Flow.Control("bind-migration-info", Metrics.m_LineHeight * ui_token::tclient::bindwheel::MIGRATION_INFO_HEIGHT_ROWS, Info))
		{
			char aInfo[512];
			if(Candidate.m_Fallback)
				str_format(aInfo, sizeof(aInfo), "%s\n%s\n%s", Candidate.m_Name.c_str(), Candidate.m_SourcePath.c_str(),
					Localize("cfg not found; using current legacy entries from settings.cfg"));
			else
				str_format(aInfo, sizeof(aInfo), "%s\n%s", Candidate.m_Name.c_str(), Candidate.m_SourcePath.c_str());
			pUi->DoLabel(&Info, aInfo, Metrics.m_SmallSize, TEXTALIGN_ML);
		}
		if(Flow.Control("bind-migration-preview", std::max(1.0f, PreviewRect.h - Metrics.m_LineHeight * ui_token::tclient::bindwheel::MIGRATION_PREVIEW_RESERVED_ROWS), Preview))
		{
			std::vector<qm_bind_menu_preview::SOption> vOptions;
			vOptions.reserve(Candidate.m_vBinds.size());
			for(const auto &Bind : Candidate.m_vBinds)
				vOptions.push_back({Bind.m_aName, Bind.m_aCommand, pMenus->GameClient()->m_BindWheel.PresetForCommand(Bind.m_aCommand), false});
			const auto LayoutKind = Candidate.m_Layout == EQmBindWheelLayout::LIST ? qm_bind_menu::ELayout::PANEL : qm_bind_menu::ELayout::WHEEL;
			const auto Layout = qm_bind_menu_preview::BuildLayout(Preview, LayoutKind, (int)vOptions.size(), 0, 1.0f, false, Candidate.m_Type);
			qm_bind_menu_preview::Render(pUi, pMenus->GameClient(), Layout, Candidate.m_Type, vOptions.data(), (int)vOptions.size(), -1, 0, 1.0f, 1.0f,
				Candidate.m_Name.c_str());
		}
	}

	CUIRect ApplyRect, CloseRect;
	const float ButtonWidth = std::min(ui_token::tclient::bindwheel::MIGRATION_BUTTON_WIDTH * Metrics.m_UiScale,
		Footer.w * ui_token::tclient::bindwheel::MIGRATION_BUTTON_MAX_WIDTH_RATIO);
	Footer.VSplitRight(ButtonWidth, &Footer, &CloseRect);
	Footer.VSplitRight(Metrics.m_LineSpacing, &Footer, nullptr);
	Footer.VSplitRight(ButtonWidth, &Footer, &ApplyRect);
	const bool CanApply = Active && !State.m_Applied && !State.m_vCandidates.empty();
	if(pMenus->DoSettingsButton_Menu(SETTINGS_TCLIENT, TCLIENT_TAB_BINDWHEEL, TCLIENT_TAB_BINDWHEEL, &State.m_ApplyButton,
		   "bind-migration-apply", Localize("Migrate"), CanApply ? 0 : -1, &ApplyRect, Metrics) &&
		CanApply)
	{
		int Applied = 0;
		int Failed = 0;
		for(const auto &Candidate : State.m_vCandidates)
		{
			if(ApplyLegacyWheel(pMenus->GameClient(), Candidate))
				++Applied;
			else
				++Failed;
		}
		State.m_Applied = true;
		if(Failed == 0)
			State.m_Message = Localize("Legacy bind wheels migrated.");
		else if(Applied > 0)
			State.m_Message = Localize("Some legacy bind wheels could not be migrated.");
		else
			State.m_Message = Localize("Legacy bind wheels could not be migrated.");
	}
	if(pMenus->DoSettingsButton_Menu(SETTINGS_TCLIENT, TCLIENT_TAB_BINDWHEEL, TCLIENT_TAB_BINDWHEEL, &State.m_CloseButton,
		   "bind-migration-close", Localize("Close"), Active ? 0 : -1, &CloseRect, Metrics) &&
		Active)
		return CUi::POPUP_CLOSE_CURRENT;
	if(!State.m_Message.empty())
		pUi->DoLabel(&Footer, State.m_Message.c_str(), Metrics.m_SmallSize, TEXTALIGN_ML);
	return CUi::POPUP_KEEP_OPEN;
}

qm_card_catalog::STClientCardResult CMenus::RunTClientBindWheelCard(const qm_card_catalog::SQmCardBuildContext &Ctx, const char *pStableId, CUIRect &Content, qm_card_catalog::ETClientCardPass Pass)
{
	CUIRect MainView = Ctx.m_Page.m_ContentViewport;
	const CTClientCardMetricsScope CardMetrics(Ctx.m_Metrics);
	const bool ReadOnly = Ctx.m_ReadOnly || Pass != qm_card_catalog::ETClientCardPass::RENDER;
	std::unique_ptr<CUiRenderOnlyGuard> pRenderOnlyGuard;
	if(ReadOnly && !Ui()->RenderOnly())
		pRenderOnlyGuard = std::make_unique<CUiRenderOnlyGuard>(Ui());

	const auto &Metrics = Ctx.m_Metrics;
	const float UiScale = SettingsPageUiScale(MainView.w);
	IUiContext InputCtx = SettingsUiContext("settings_tclient_bind_menu_inputs", UiScale);
	if(ReadOnly)
	{
		InputCtx.m_pAnim = nullptr;
		InputCtx.m_pTree = nullptr;
	}

	static int s_Wheel = 0;
	static CTClientBindWheelSelection s_Selection;
	enum class EEntryEditMode
	{
		NONE,
		EDIT,
		ADD,
	};
	static EEntryEditMode s_EntryEditMode = EEntryEditMode::NONE;
	static int s_EntryEditSource = -1;
	static int s_ChatTeam = 0;
	static const char *s_pStatus = "";
	static CLineInputBuffered<BINDWHEEL_MAX_NAME> s_WheelName;
	static CLineInputBuffered<BINDWHEEL_MAX_NAME> s_EntryName;
	static CLineInputBuffered<BINDWHEEL_MAX_CMD> s_EntryCommand;
	static CLineInputBuffered<256> s_EntryChatText;
	// 选中不同选项时，详情输入框复用文本切换过渡；同一选项内逐字编辑不触发。
	static qm_text_swap::SState s_EntryNameSwap;
	static qm_text_swap::SState s_EntryCommandSwap;
	static qm_text_swap::SState s_EntryChatTextSwap;
	static int s_WheelFieldsSource = -2;
	static CButtonContainer s_aMenuButtons[qm_bind_menu::NUM_MENUS];
	static CButtonContainer s_aLayoutButtons[2];
	static CButtonContainer s_ReaderButton, s_ClearButton;
	static CButtonContainer s_AddButton, s_SaveButton, s_CancelButton;
	static SPopupMenuId s_MigrationPopup;
	static bool s_RequestMigrationPopup = false;
	static qm_entry_list_editor::SState s_OptionsList;
	static std::vector<qm_entry_list_editor::SItem> s_vOptionItems;
	static qm_entry_list_editor::SState s_WheelList;
	static std::vector<qm_entry_list_editor::SItem> s_vWheelItems;
	static std::vector<std::string> s_vWheelLabels;
	// 练习 HUD 卡片的独立预览与选项池状态，不与轮盘预览卡片共用。
	static int s_PracticePreviewMode = 1;
	static SQmPieOptionPoolDrag s_PracticePoolDrag;
	static CButtonContainer s_PracticeReaderButton, s_PracticeClearButton;
	static CButtonContainer s_aPracticePreviewButtons[2];

	auto &BindWheel = GameClient()->m_BindWheel;
	auto &IdentityEdit = IdentityEditor();
	auto &AssetEdit = AssetEditor();
	CollectSettledPreviewImages(AssetEdit);
	if(s_Wheel < 0 || s_Wheel >= static_cast<int>(BindWheel.m_vWheels.size()))
		s_Wheel = 0;
	const auto &vBinds = BindWheel.m_vBinds;
	const auto &vProfiles = GameClient()->m_SkinProfiles.m_Profiles;
	const int InitialWheel = s_Wheel;
	if(BindWheel.m_vWheels.empty())
		return {0.0f, 0};
	const qm_bind_menu::EMenu Menu = BindWheel.m_vWheels[InitialWheel].m_Type;
	const EQmBindWheelLayout WheelLayout = BindWheel.m_vWheels[InitialWheel].m_Layout;
	const std::string WheelId = BindWheel.m_vWheels[InitialWheel].m_aId;
	const std::string WheelName = BindWheel.m_vWheels[InitialWheel].m_aName;
	const char *pWheelNameDisplay = BindWheel.WheelDisplayName(InitialWheel);
	if(s_WheelFieldsSource != InitialWheel)
	{
		s_WheelFieldsSource = InitialWheel;
		s_WheelName.Set(pWheelNameDisplay);
	}
	else if(!s_WheelName.IsActive() && str_comp(s_WheelName.GetString(), pWheelNameDisplay) != 0)
		s_WheelName.Set(pWheelNameDisplay);
	const auto vVisible = BindWheel.VisibleBindIndices(InitialWheel);
	const auto *pScope = CSettingsContentLayoutScope::Current();
	const bool CanInput = !ReadOnly && !Ui()->RenderOnly() && (pScope == nullptr || pScope->m_Pass == ESettingsContentPass::INPUT);
	const bool CanEdit = !ReadOnly;
	int SelectedSource = s_Selection.Resolve(vBinds);
	if(std::find(vVisible.begin(), vVisible.end(), SelectedSource) == vVisible.end())
	{
		SelectedSource = -1;
		if(CanInput)
			s_Selection.Clear();
	}

	const auto ClearEntryFields = [&] {
		s_EntryName.Clear();
		s_EntryCommand.Clear();
		s_EntryChatText.Clear();
		s_ChatTeam = 0;
	};
	const auto ResetEntryEdit = [&] {
		s_EntryEditMode = EEntryEditMode::NONE;
		s_EntryEditSource = -1;
		ClearEntryFields();
		s_EntryNameSwap.Reset();
		s_EntryCommandSwap.Reset();
		s_EntryChatTextSwap.Reset();
		IdentityEdit.m_Rebuildable = false;
		IdentityEdit.m_Preset = {};
		IdentityEdit.m_PopupTee = -1;
		IdentityEdit.m_PopupSelected = -1;
		IdentityEdit.m_PopupOpen = false;
		AssetEdit.m_Preset = {};
		AssetEdit.m_Rebuildable = false;
		AssetEdit.m_PopupCategory = -1;
		AssetEdit.m_PopupSelected = -1;
		AssetEdit.m_PopupHovered = -1;
		AssetEdit.ClearPreview(GameClient()->Graphics());
		AssetEdit.m_PopupOpen = false;
	};
	const auto LoadEntryFields = [&](int Source) {
		ClearEntryFields();
		if(Source < 0 || Source >= (int)vBinds.size())
			return;
		s_EntryName.Set(vBinds[Source].m_aName);
		const auto *pPreset = BindWheel.PresetForBind(Source);
		if(Menu == qm_bind_menu::EMenu::IDENTITY)
		{
			if(pPreset != nullptr && (pPreset->m_Type == qm_wheel_presets::EType::IDENTITY || pPreset->m_Type == qm_wheel_presets::EType::NAME))
			{
				IdentityEdit.m_Preset = *pPreset;
				IdentityEdit.m_Rebuildable = true;
			}
			else
			{
				// 无法完整还原的旧命令保持原样，只有玩家主动选择身份后才改写。
				IdentityEdit.m_Preset = CaptureCurrentIdentity();
				IdentityEdit.m_Rebuildable = false;
			}
		}
		else if(Menu == qm_bind_menu::EMenu::CUSTOM)
			s_EntryCommand.Set(vBinds[Source].m_aCommand);
		else if(Menu == qm_bind_menu::EMenu::CHAT && pPreset != nullptr && pPreset->m_Type == qm_wheel_presets::EType::CHAT)
		{
			s_EntryChatText.Set(pPreset->m_Chat.c_str());
			s_ChatTeam = pPreset->m_TeamChat ? 1 : 0;
		}
		else if(Menu == qm_bind_menu::EMenu::ASSETS)
		{
			if(pPreset != nullptr && pPreset->m_Type == qm_wheel_presets::EType::ASSETS)
			{
				AssetEdit.m_Preset = *pPreset;
				AssetEdit.m_Rebuildable = true;
			}
			else
			{
				// 无法完整还原的旧资源命令先保留原样，玩家改选资源后再重建。
				AssetEdit.m_Preset = CaptureCurrentAssets();
				AssetEdit.m_Rebuildable = false;
			}
		}
	};
	const auto BeginEdit = [&](int Source) {
		if(Source < 0)
			return;
		LoadEntryFields(Source);
		s_EntryEditMode = EEntryEditMode::EDIT;
		s_EntryEditSource = Source;
		s_pStatus = "";
	};
	const auto BeginAdd = [&] {
		ClearEntryFields();
		s_EntryNameSwap.Reset();
		s_EntryCommandSwap.Reset();
		s_EntryChatTextSwap.Reset();
		s_EntryEditMode = EEntryEditMode::ADD;
		s_EntryEditSource = -1;
		s_Selection.Clear();
		SelectedSource = -1;
		s_pStatus = "";
		if(Menu == qm_bind_menu::EMenu::IDENTITY)
		{
			IdentityEdit.m_Preset = CaptureCurrentIdentity();
			IdentityEdit.m_Rebuildable = true;
			IdentityEdit.m_PopupTee = -1;
			IdentityEdit.m_PopupSelected = -1;
		}
		else if(Menu == qm_bind_menu::EMenu::ASSETS)
		{
			AssetEdit.m_Preset = CaptureCurrentAssets();
			AssetEdit.m_Rebuildable = true;
			AssetEdit.m_PopupCategory = -1;
			AssetEdit.m_PopupSelected = -1;
			AssetEdit.m_PopupHovered = -1;
		}
		if(Menu == qm_bind_menu::EMenu::CUSTOM)
			Ui()->FocusTextInput(&s_EntryCommand);
		else if(Menu == qm_bind_menu::EMenu::CHAT)
			Ui()->FocusTextInput(&s_EntryChatText);
		else
			Ui()->FocusTextInput(&s_EntryName);
	};
	const auto ClearSelection = [&] {
		s_Selection.Clear();
		SelectedSource = -1;
	};
	const auto IdentityNeedsTitle = [&] {
		return Menu == qm_bind_menu::EMenu::IDENTITY &&
		       IdentityEdit.m_Preset.m_aTees[0].FixedName()[0] == '\0' &&
		       IdentityEdit.m_Preset.m_aTees[1].FixedName()[0] == '\0';
	};
	const auto CommitEntry = [&] {
		const bool Editing = s_EntryEditMode == EEntryEditMode::EDIT && s_EntryEditSource >= 0;
		const int Target = Editing ? s_EntryEditSource : -1;
		std::string Command;
		std::string Fallback = Localize("Custom");
		if(Menu == qm_bind_menu::EMenu::CUSTOM)
		{
			Command = s_EntryCommand.GetString();
			if(Command.empty())
			{
				s_pStatus = Localize("Enter a command and keep the menu under 64 entries.");
				return;
			}
		}
		else if(Menu == qm_bind_menu::EMenu::CHAT)
		{
			if(s_EntryChatText.GetString()[0] == '\0')
			{
				if(!Editing)
				{
					s_pStatus = Localize("Enter a phrase.");
					return;
				}
				Command = vBinds[Target].m_aCommand;
				Fallback = vBinds[Target].m_aName;
			}
			else
			{
				qm_wheel_presets::SPreset Preset;
				Preset.m_Type = qm_wheel_presets::EType::CHAT;
				Preset.m_Chat = s_EntryChatText.GetString();
				Preset.m_TeamChat = s_ChatTeam != 0;
				if(!qm_wheel_presets::BuildCommand(Preset, Command))
				{
					s_pStatus = Localize("Enter a phrase.");
					return;
				}
				Fallback = Preset.m_Chat;
			}
		}
		else if(Menu == qm_bind_menu::EMenu::ASSETS)
		{
			if(Editing && !AssetEdit.m_Rebuildable)
			{
				Command = vBinds[Target].m_aCommand;
				Fallback = vBinds[Target].m_aName;
			}
			else
			{
				if(!AssetEdit.m_Rebuildable)
				{
					AssetEdit.m_Preset = CaptureCurrentAssets();
					AssetEdit.m_Rebuildable = true;
				}
				if(!qm_wheel_presets::BuildCommand(AssetEdit.m_Preset, Command))
				{
					s_pStatus = Localize("Could not add this entry.");
					return;
				}
				Fallback = AssetPresetLabel(AssetEdit.m_Preset);
			}
		}
		else
		{
			if(Editing && !IdentityEdit.m_Rebuildable)
			{
				Command = vBinds[Target].m_aCommand;
				Fallback = vBinds[Target].m_aName;
			}
			else
			{
				// 新条目或能完整还原的身份条目：用当前编辑中的预设重建，
				// 这样选择 Profile 后保存才会真正写进 Bind 命令。
				if(!IdentityEdit.m_Rebuildable)
				{
					IdentityEdit.m_Preset = CaptureCurrentIdentity();
					IdentityEdit.m_Rebuildable = true;
				}
				if(!qm_wheel_presets::BuildCommand(IdentityEdit.m_Preset, Command))
				{
					s_pStatus = Localize("Could not add this entry.");
					return;
				}
				Fallback = qm_wheel_presets::DefaultIdentityTitle(IdentityEdit.m_Preset, vProfiles, Localize("Identity"));
			}
		}
		const std::string Label = TruncateLabel(s_EntryName.GetString(), Fallback.c_str());
		if(!BindWheel.SetBindForWheel(WheelId.c_str(), Target, Label.c_str(), Command.c_str()))
		{
			s_pStatus = Localize("The bind menu is full.");
			return;
		}
		s_pStatus = "";
		if(Editing)
		{
			s_Selection.Select(Target, vBinds[Target]);
			SelectedSource = Target;
		}
		else
			ClearSelection();
		ResetEntryEdit();
	};

	auto RenderEditor = [&](CUIRect &View) {
		CSettingsContentLayoutFlow Flow(View);
		const auto TextRow = [&](const char *pId, const char *pText, const char *pTextId, float Size = ui_token::tclient::NONE, float Spacing = ui_token::tclient::NONE) {
			CUIRect Row;
			const float ResolvedSize = Size > 0.0f ? Size : Metrics.m_BodySize;
			const float ResolvedSpacing = Spacing >= 0.0f ? Spacing : ui_token::settings::RowGap(Metrics.m_LineSpacing);
			if(!Flow.Control(pId, ResolvedSize * ui_token::tclient::bindwheel::TEXT_ROW_HEIGHT_RATIO, Row, ResolvedSpacing))
				return;
			DoSettingsLabel(SETTINGS_TCLIENT, TCLIENT_TAB_BINDWHEEL, pTextId, &Row, pText, ResolvedSize, TEXTALIGN_ML);
		};
		const float EntryIndent = ui_token::spacing::MD * UiScale;
		const auto InputRow = [&](const char *pId, const char *pLabel, CLineInput *pInput, float Spacing, bool Indented = false,
					      qm_text_swap::SState *pSwap = nullptr, uint64_t SwapContentId = 0) {
			CUIRect Row;
			if(!Flow.Control(pId, Metrics.m_ButtonHeight, Row, Spacing))
				return;
			if(Indented)
			{
				Row.x += EntryIndent;
				Row.w = std::max(0.0f, Row.w - EntryIndent);
			}
			CUIRect Label, Control;
			SplitSettingsControlRow(Row, Metrics, &Label, &Control);
			DoSettingsLabel(SETTINGS_TCLIENT, TCLIENT_TAB_BINDWHEEL, pId, &Label, pLabel, Metrics.m_BodySize, TEXTALIGN_ML);
			ui_widget::SInputFieldOptions Options;
			Options.m_pPlaceholder = pLabel;
			Options.m_FontSize = Metrics.m_BodySize;
			Options.m_Clearable = true;
			qm_text_swap::SBinding Swap;
			if(pSwap != nullptr)
			{
				const uint64_t SwapKey = BuildUiAnimNodeKey(InputCtx.m_ScopeHash ^ 0x54535745u,
					reinterpret_cast<uintptr_t>(pInput));
				Swap = qm_text_swap::Resolve(InputCtx, *pSwap, SwapKey, SwapContentId, pInput->GetString());
				Options.m_TextAlpha = pInput->IsActive() ? 1.0f : Swap.m_Progress;
				Options.m_TextOffsetY = pInput->IsActive() ? 0.0f : qm_text_swap::ToOffsetY(Swap);
				Options.m_DefaultTextTransition = false;
			}
			ui_widget::SInputFieldLayout FieldLayout;
			ui_widget::InputField(InputCtx, pInput, Control, Options, &FieldLayout);
			if(pSwap != nullptr)
				qm_text_swap::DrawInputEcho(*Ui(), FieldLayout, Metrics.m_BodySize, Swap, pInput->IsActive());
		};
		const auto ProfileRow = [&](const char *pId, const char *pLabel, int Tee) {
			CUIRect Row;
			if(!Flow.Control(pId, Metrics.m_ButtonHeight, Row))
				return;
			Row.x += EntryIndent;
			Row.w = std::max(0.0f, Row.w - EntryIndent);
			CUIRect Label, Control;
			SplitSettingsControlRow(Row, Metrics, &Label, &Control);
			DoSettingsLabel(SETTINGS_TCLIENT, TCLIENT_TAB_BINDWHEEL, pId, &Label, pLabel, Metrics.m_BodySize, TEXTALIGN_ML);
			const auto &Identity = IdentityEdit.m_Preset.m_aTees[Tee];
			const auto Match = qm_wheel_presets::MatchProfile(Identity, vProfiles);
			char aText[static_cast<int>(BINDWHEEL_MAX_NAME) + MAX_NAME_LENGTH + MAX_CLAN_LENGTH + 16];
			if(Match)
			{
				const CProfile &Profile = vProfiles[*Match];
				const char *pName = Identity.FixedName();
				const char *pTitle = Profile.m_Label[0] != '\0' ? Profile.m_Label : pName[0] != '\0' ? pName :
														       Localize("Identity");
				str_copy(aText, pTitle);
				if(pName[0] != '\0' && str_comp(pName, pTitle) != 0)
				{
					str_append(aText, " · ");
					str_append(aText, pName);
				}
				if(const auto &Clan = Identity.m_aValues[qm_wheel_presets::CLAN]; Clan && !Clan->empty())
				{
					str_append(aText, " · ");
					str_append(aText, Clan->c_str());
				}
			}
			else
				str_copy(aText, Localize("Choose a profile"));
			if(DoSettingsButton_Menu(SETTINGS_TCLIENT, TCLIENT_TAB_BINDWHEEL, TCLIENT_TAB_BINDWHEEL, &IdentityEdit.m_aProfileButtons[Tee],
				   pId, aText, 0, &Control, Metrics) &&
				CanInput)
			{
				IdentityEdit.m_PopupTee = Tee;
				IdentityEdit.m_PopupSelected = Match.value_or(-1);
				IdentityEdit.m_PopupList.Reset();
				IdentityEdit.m_RequestPopup = true;
				IdentityEdit.m_PopupOpen = true;
			}
		};
		const auto AssetRow = [&](int Index) {
			char aId[64];
			str_format(aId, sizeof(aId), "bind-menu-asset-%d", Index);
			CUIRect Row;
			if(!Flow.Control(aId, Metrics.m_ButtonHeight, Row))
				return;
			Row.x += EntryIndent;
			Row.w = std::max(0.0f, Row.w - EntryIndent);
			CUIRect Label, Control;
			SplitSettingsControlRow(Row, Metrics, &Label, &Control);
			DoSettingsLabel(SETTINGS_TCLIENT, TCLIENT_TAB_BINDWHEEL, aId, &Label,
				Localize(qm_wheel_presets::AssetCategoryName(Index)), Metrics.m_BodySize, TEXTALIGN_ML);
			const std::string &Value = AssetEdit.m_Preset.m_aAssets[Index];
			if(DoSettingsButton_Menu(SETTINGS_TCLIENT, TCLIENT_TAB_BINDWHEEL, TCLIENT_TAB_BINDWHEEL, &AssetEdit.m_aCategoryButtons[Index],
				   aId, AssetDisplayName(Value), 0, &Control, Metrics) &&
				CanInput)
			{
				AssetEdit.ClearPreview(GameClient()->Graphics());
				AssetEdit.m_pStorage = Storage();
				AssetEdit.m_vOptions = CollectAssetOptions(AssetEdit.m_pStorage, Index, Value);
				AssetEdit.m_vItemIds.clear();
				AssetEdit.m_PopupCategory = Index;
				const std::string Wanted = Value.empty() ? "default" : Value;
				const auto It = std::find(AssetEdit.m_vOptions.begin(), AssetEdit.m_vOptions.end(), Wanted);
				AssetEdit.m_PopupSelected = It != AssetEdit.m_vOptions.end() ? static_cast<int>(It - AssetEdit.m_vOptions.begin()) : 0;
				AssetEdit.m_PopupHovered = AssetEdit.m_PopupSelected;
				AssetEdit.m_PopupList.Reset();
				AssetEdit.m_RequestPopup = true;
				AssetEdit.m_PopupOpen = true;
			}
		};
		const auto IconButton = [&](CButtonContainer &Id, EQmIcon Icon, const char *pGlyph, const CUIRect &Rect,
						bool IconEnabled, const char *pHint) {
			const bool Clicked = Ui()->DoButton_QmIcon(&Id, Icon, pGlyph, 0, &Rect, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL,
						     IconEnabled, std::nullopt, false, nullptr, Rect.h / 2) != 0;
			GameClient()->m_Tooltips.DoToolTipForRectDelayed(&Id, &Rect, pHint);
			return CanInput && IconEnabled && Clicked;
		};
		const float IconSize = Metrics.m_ButtonHeight;
		const float IconGap = ui_token::spacing::SM * UiScale;
		struct SSectionIconRow
		{
			CUIRect m_Title;
			std::array<CUIRect, 4> m_aIcons{};
		};
		const auto SplitIconStrip = [&](const CUIRect &Row, int Count) {
			SSectionIconRow Rects;
			Rects.m_Title = Row;
			const int Clamped = std::clamp(Count, 0, 4);
			if(Clamped <= 0)
				return Rects;
			CUIRect Strip;
			const float Width = Clamped * IconSize + (Clamped - 1) * IconGap;
			Rects.m_Title.VSplitRight(Width, &Rects.m_Title, &Strip);
			for(int Index = 0; Index < Clamped; ++Index)
			{
				Strip.VSplitLeft(IconSize, &Rects.m_aIcons[Index], &Strip);
				if(Index + 1 < Clamped)
					Strip.VSplitLeft(IconGap, nullptr, &Strip);
			}
			return Rects;
		};

		CUIRect Row;
		s_vWheelItems.clear();
		s_vWheelLabels.clear();
		s_vWheelItems.reserve(BindWheel.m_vWheels.size());
		s_vWheelLabels.reserve(BindWheel.m_vWheels.size());
		for(int Index = 0; Index < (int)BindWheel.m_vWheels.size(); ++Index)
		{
			char aLabel[BINDWHEEL_MAX_NAME + 32];
			str_format(aLabel, sizeof(aLabel), "%s  ·  %s", BindWheel.WheelDisplayName(Index),
				Localize(qm_bind_menu::LocalizedName(BindWheel.m_vWheels[Index].m_Type)));
			s_vWheelLabels.emplace_back(aLabel);
		}
		for(int Index = 0; Index < (int)BindWheel.m_vWheels.size(); ++Index)
		{
			s_vWheelItems.push_back({s_vWheelLabels[Index].c_str(), nullptr, BindWheel.CanDeleteWheel(Index)});
		}
		const qm_entry_list_editor::SMetrics WheelMetrics{
			.m_UiScale = UiScale,
			.m_HeaderHeight = Metrics.m_ButtonHeight,
			.m_RowHeight = Metrics.m_ListRowHeight,
			.m_BodySize = Metrics.m_BodySize,
			.m_SmallSize = Metrics.m_SmallSize,
			.m_HeaderGap = ui_token::settings::RowGap(Metrics.m_LineSpacing),
		};
		qm_entry_list_editor::SOptions WheelOptions;
		WheelOptions.m_MaxVisibleRows = 4;
		WheelOptions.m_AllowAdd = CanEdit && BindWheel.m_vWheels.size() < BINDWHEEL_MAX_MENUS;
		WheelOptions.m_AllowDelete = BindWheel.m_vWheels.size() > 1;
		WheelOptions.m_HasSecondaryAction = true;
		WheelOptions.m_SecondaryActionIcon = EQmIcon::DOWNLOAD_SIMPLE;
		WheelOptions.m_pSecondaryActionFallbackIcon = FontIcons::FONT_ICON_DOWNLOAD_SIMPLE;
		WheelOptions.m_pSecondaryActionTooltip = Localize("Migrate legacy");
		WheelOptions.m_pAddTooltip = Localize("New wheel");
		WheelOptions.m_pDeleteTooltip = Localize("Delete wheel");
		if(Flow.Control("bind-menu-wheel-list", qm_entry_list_editor::ResolveHeight(WheelMetrics, (int)s_vWheelItems.size(), WheelOptions), Row,
			   ui_token::settings::SectionGap(Metrics.m_LineSpacing)))
		{
			IUiContext WheelCtx = SettingsUiContext("settings_tclient_bindwheel_preset_list", UiScale);
			const auto Result = qm_entry_list_editor::Do(WheelCtx, s_WheelList, Row, WheelMetrics, Localize("Preset bar"),
				s_vWheelItems, s_Wheel, CanEdit, WheelOptions);
			if(CanInput && Result.m_AddClicked)
			{
				const int NewWheel = BindWheel.AddWheel("New wheel", qm_bind_menu::EMenu::CUSTOM, WheelLayout);
				if(NewWheel >= 0)
				{
					s_Wheel = NewWheel;
					s_WheelList.ScrollToSelected();
					s_WheelFieldsSource = -2;
					s_Selection.Clear();
					SelectedSource = -1;
					ResetEntryEdit();
					Ui()->FocusTextInput(&s_WheelName);
					s_pStatus = "";
				}
			}
			if(CanInput && Result.m_SecondaryActionClicked)
			{
				s_RequestMigrationPopup = true;
				auto &Migration = MigrationState();
				Migration.m_pMenus = this;
				Migration.m_vCandidates = DiscoverLegacyWheels(GameClient(), Migration.m_vIssues);
				Migration.m_Selected = 0;
				Migration.m_List.Reset();
				Migration.m_Message.clear();
				Migration.m_Applied = false;
			}
			if(CanInput && Result.m_Delete >= 0 && Result.m_Delete < (int)BindWheel.m_vWheels.size() &&
				BindWheel.RemoveWheel(Result.m_Delete))
			{
				s_Wheel = std::clamp(Result.m_Delete, 0, (int)BindWheel.m_vWheels.size() - 1);
				s_WheelFieldsSource = -2;
				s_Selection.Clear();
				SelectedSource = -1;
				ResetEntryEdit();
				s_pStatus = "";
			}
			else if(CanInput && Result.m_Selected != s_Wheel && Result.m_Selected >= 0 &&
				Result.m_Selected < (int)BindWheel.m_vWheels.size())
			{
				s_Wheel = Result.m_Selected;
				s_Selection.Clear();
				SelectedSource = -1;
				ResetEntryEdit();
				s_WheelFieldsSource = -2;
				s_pStatus = "";
			}
		}

		if(!ReadOnly && (s_RequestMigrationPopup || Ui()->IsPopupOpen(&s_MigrationPopup)))
		{
			const CUIRect Screen = *Ui()->Screen();
			const float Width = std::min(std::max(Screen.w * ui_token::tclient::bindwheel::MIGRATION_POPUP_WIDTH_RATIO,
							     ui_token::tclient::bindwheel::MIGRATION_POPUP_MIN_WIDTH),
				Screen.w - 2 * ui_token::tclient::bindwheel::MIGRATION_SCREEN_MARGIN);
			const float Height = std::min(std::max(Screen.h * ui_token::tclient::bindwheel::MIGRATION_POPUP_HEIGHT_RATIO,
							      ui_token::tclient::bindwheel::MIGRATION_POPUP_MIN_HEIGHT),
				Screen.h - 2 * ui_token::tclient::bindwheel::MIGRATION_SCREEN_MARGIN);
			Ui()->DoPopupMenu(&s_MigrationPopup, Screen.x + (Screen.w - Width) / 2, Screen.y + (Screen.h - Height) / 2,
				Width, Height, &MigrationState(), PopupQmMigrateLegacyWheels, ui_widget::SecondaryPanelProperties());
			s_RequestMigrationPopup = false;
		}

		InputRow("bind-menu-wheel-name", Localize("Wheel name"), &s_WheelName, ui_token::settings::RowGap(Metrics.m_LineSpacing));
		const auto CurrentWheelName = [&]() -> const char * {
			return s_WheelName.GetString()[0] != '\0' && str_comp(s_WheelName.GetString(), pWheelNameDisplay) != 0 ?
				       s_WheelName.GetString() :
				       WheelName.c_str();
		};
		if(CanInput && s_WheelName.GetString()[0] != '\0' && str_comp(s_WheelName.GetString(), pWheelNameDisplay) != 0)
			BindWheel.SetWheel(s_Wheel, s_WheelName.GetString(), Menu, WheelLayout);

		if(Flow.Control("bind-menu-kind", Metrics.m_ButtonHeight, Row))
		{
			CUIRect Label, Control;
			SplitSettingsControlRow(Row, Metrics, &Label, &Control);
			DoSettingsLabel(SETTINGS_TCLIENT, TCLIENT_TAB_BINDWHEEL, "bind-menu-kind-label", &Label, Localize("Wheel style"), Metrics.m_BodySize, TEXTALIGN_ML);
			const char *apLabels[] = {Localize("Identity"), Localize("Chat"), Localize("Assets"), Localize("Custom")};
			const int NewMenu = DoSegmentedChoice(s_aMenuButtons, apLabels, qm_bind_menu::NUM_MENUS, (int)Menu, Control, ui_token::radius::BASE, nullptr, Metrics.m_BodySize);
			if(CanInput && NewMenu != (int)Menu)
			{
				BindWheel.SetWheel(s_Wheel, CurrentWheelName(), (qm_bind_menu::EMenu)NewMenu, WheelLayout);
				ClearSelection();
				ResetEntryEdit();
				s_pStatus = "";
			}
		}

		if(Flow.Control("bind-menu-layout", Metrics.m_ButtonHeight, Row))
		{
			CUIRect Label, Control;
			SplitSettingsControlRow(Row, Metrics, &Label, &Control);
			DoSettingsLabel(SETTINGS_TCLIENT, TCLIENT_TAB_BINDWHEEL, "bind-menu-layout-label", &Label, Localize("Layout"), Metrics.m_BodySize, TEXTALIGN_ML);
			const char *apLabels[] = {Localize("Wheel"), Localize("Panel")};
			const int NewLayout = DoSegmentedChoice(s_aLayoutButtons, apLabels, 2, (int)WheelLayout, Control, ui_token::radius::BASE, nullptr, Metrics.m_BodySize);
			if(CanInput && NewLayout != (int)WheelLayout)
				BindWheel.SetWheel(s_Wheel, CurrentWheelName(), Menu, (EQmBindWheelLayout)NewLayout);
		}

		if(Flow.Control("bind-menu-key", Metrics.m_ButtonHeight, Row))
		{
			char aTrigger[64];
			str_format(aTrigger, sizeof(aTrigger), "+bindmenu %s", WheelId.c_str());
			DoLine_KeyReader(Row, s_ReaderButton, s_ClearButton, Localize("Trigger key"), aTrigger, Metrics);
		}

		if(Flow.Control("bind-menu-options-title", Metrics.m_ButtonHeight, Row, ui_token::settings::SectionGap(Metrics.m_LineSpacing)))
		{
			const bool Editing = s_EntryEditMode != EEntryEditMode::NONE;
			auto Section = SplitIconStrip(Row, Editing ? 3 : 1);
			DoSettingsLabel(SETTINGS_TCLIENT, TCLIENT_TAB_BINDWHEEL, "bind-menu-options-title-label", &Section.m_Title,
				Localize("Options"), Metrics.m_BodySize, TEXTALIGN_ML);
			if(IconButton(s_AddButton, EQmIcon::PLUS, FontIcons::FONT_ICON_PLUS, Section.m_aIcons[0], CanEdit, Localize("Add Entry")))
				BeginAdd();
			if(Editing)
			{
				if(IconButton(s_SaveButton, EQmIcon::CHECK, FontIcons::FONT_ICON_CHECK, Section.m_aIcons[1], CanEdit, Localize("Save")))
					CommitEntry();
				if(IconButton(s_CancelButton, EQmIcon::CLOSE, FontIcons::FONT_ICON_XMARK, Section.m_aIcons[2], CanEdit, Localize("Cancel")))
				{
					ResetEntryEdit();
					s_pStatus = "";
				}
			}
		}

		const float RowHeightRows = Menu == qm_bind_menu::EMenu::CHAT ? ui_token::bind_menu::CHAT_OPTION_ROW_HEIGHT_ROWS :
										ui_token::bind_menu::OPTION_ROW_HEIGHT_ROWS;
		const float RowHeight = Metrics.m_ListRowHeight * RowHeightRows;
		s_vOptionItems.clear();
		s_vOptionItems.reserve(vVisible.size());
		for(const int Source : vVisible)
		{
			const auto &Bind = vBinds[Source];
			s_vOptionItems.push_back({Bind.m_aName, Bind.m_aCommand, CanEdit});
		}
		qm_entry_list_editor::SMetrics OptionMetrics{
			.m_UiScale = UiScale,
			.m_RowHeight = RowHeight,
			.m_BodySize = Metrics.m_BodySize,
			.m_SmallSize = Metrics.m_SmallSize,
		};
		qm_entry_list_editor::SOptions OptionListOptions;
		OptionListOptions.m_ShowHeader = false;
		OptionListOptions.m_AllowAdd = false;
		OptionListOptions.m_AllowDelete = CanEdit;
		OptionListOptions.m_MaxVisibleRows = ui_token::list::MAX_VISIBLE_ROWS;
		OptionListOptions.m_pEmptyText = Localize("No entries yet");
		OptionListOptions.m_pDeleteTooltip = Localize("Delete entry");
		const float OptionsListHeight = qm_entry_list_editor::ResolveHeight(OptionMetrics, (int)vVisible.size(), OptionListOptions);
		if(Flow.Control("bind-menu-options", OptionsListHeight, Row))
		{
			int SelectedVisible = -1;
			for(int Index = 0; Index < (int)vVisible.size(); ++Index)
				if(vVisible[Index] == SelectedSource)
					SelectedVisible = Index;
			IUiContext OptionCtx = SettingsUiContext("settings_tclient_bindwheel_options", UiScale);
			OptionListOptions.m_RowRenderer = [&](const IUiContext &RowCtx, const CUIRect &OptionRect, const qm_entry_list_editor::SItem &, int Index, bool) {
				const int Source = vVisible[Index];
				const auto &Bind = vBinds[Source];
				const auto *pPreset = BindWheel.PresetForBind(Source);
				const qm_bind_menu_preview::SOption Option{Bind.m_aName, Bind.m_aCommand, pPreset, pPreset == nullptr};
				qm_bind_menu_preview::RenderOption(RowCtx.m_pUi, GameClient(), OptionRect, Menu, Option, UiScale, 1.0f, true);
				const bool Hovered = RowCtx.m_pUi->VisualMouseHovered(&OptionRect) ||
						     RowCtx.m_pUi->VisualHotItem(&s_OptionsList.m_vRowIds[Index]);
				if(Hovered && RowCtx.m_pUi->HotItem() != &s_OptionsList.m_vDeleteButtons[Index])
					GameClient()->m_Tooltips.DoToolTipForRectDelayed(&s_OptionsList.m_vRowIds[Index], &OptionRect,
						qm_bind_menu_preview::BuildHoverText(Menu, Option, pPreset).c_str());
			};
			const auto Result = qm_entry_list_editor::Do(OptionCtx, s_OptionsList, Row, OptionMetrics, "",
				s_vOptionItems, SelectedVisible, CanEdit, OptionListOptions);
			if(CanInput && Result.m_Delete >= 0 && Result.m_Delete < (int)vVisible.size())
			{
				BindWheel.RemoveBind(vVisible[Result.m_Delete]);
				ClearSelection();
				ResetEntryEdit();
				s_pStatus = "";
			}
			else if(CanInput && s_Wheel == InitialWheel &&
				(Result.m_Selected != SelectedVisible || (Result.m_ItemClicked && Result.m_Selected >= 0)))
			{
				if(Result.m_Selected >= 0 && Result.m_Selected < (int)vVisible.size())
				{
					const int Source = vVisible[Result.m_Selected];
					SelectedSource = Source;
					s_Selection.Select(Source, vBinds[Source]);
					if(s_EntryEditMode != EEntryEditMode::EDIT || s_EntryEditSource != Source)
						BeginEdit(Source);
				}
				else
				{
					ClearSelection();
					ResetEntryEdit();
				}
			}
		}

		const uint64_t EntrySwapContentId = (static_cast<uint64_t>(Menu) << 48) ^
						    (static_cast<uint64_t>(s_EntryEditMode) << 32) ^
						    static_cast<uint64_t>(s_EntryEditSource + 2);
		if(s_EntryEditMode != EEntryEditMode::NONE)
		{
			const bool TitleField = Menu == qm_bind_menu::EMenu::CHAT || Menu == qm_bind_menu::EMenu::ASSETS || Menu == qm_bind_menu::EMenu::IDENTITY;
			const char *pNameLabel = TitleField ? Localize("Title") : Localize("Name");
			s_EntryName.SetEmptyText(pNameLabel);
			if(Menu != qm_bind_menu::EMenu::IDENTITY || IdentityNeedsTitle())
				InputRow("bind-menu-entry-name", pNameLabel, &s_EntryName,
					ui_token::settings::RowGap(Metrics.m_LineSpacing), true, &s_EntryNameSwap, EntrySwapContentId);
			if(Menu == qm_bind_menu::EMenu::IDENTITY)
			{
				ProfileRow("bind-menu-entry-main-profile", Localize("Main tee"), 0);
				ProfileRow("bind-menu-entry-dummy-profile", Localize("Dummy tee"), 1);
			}

			if(Menu == qm_bind_menu::EMenu::CUSTOM)
			{
				s_EntryCommand.SetEmptyText(Localize("Console command"));
				InputRow("bind-menu-entry-command", Localize("Command"), &s_EntryCommand,
					ui_token::settings::RowGap(Metrics.m_LineSpacing), true, &s_EntryCommandSwap, EntrySwapContentId);
			}
			else if(Menu == qm_bind_menu::EMenu::CHAT)
			{
				const int EditedIndex = s_EntryEditMode == EEntryEditMode::EDIT ? s_EntryEditSource : -1;
				if(BindWheel.HasDuplicateChatShortcut(s_EntryName.GetString(), EditedIndex) &&
					Flow.Control("bind-menu-entry-title-warning", Metrics.m_LineHeight, Row))
				{
					Row.x += EntryIndent;
					Row.w = std::max(0.0f, Row.w - EntryIndent);
					Ui()->DoLabel(&Row, Localize("Duplicate chat shortcut title"), Metrics.m_SmallSize, TEXTALIGN_ML);
				}
				s_EntryChatText.SetEmptyText(Localize("Chat phrase"));
				InputRow("bind-menu-entry-phrase", Localize("Phrase"), &s_EntryChatText,
					ui_token::settings::RowGap(Metrics.m_LineSpacing), true, &s_EntryChatTextSwap, EntrySwapContentId);
				if(Flow.Control("bind-menu-entry-team", Metrics.m_ButtonHeight, Row))
				{
					Row.x += EntryIndent;
					Row.w = std::max(0.0f, Row.w - EntryIndent);
					CMenus::SSettingsFlowToggleSpec Spec;
					Spec.m_Checked = s_ChatTeam != 0;
					Spec.m_pFlipValue = &s_ChatTeam;
					Spec.m_pConfigValue = &s_ChatTeam;
					Spec.m_pOverrideValue = &s_ChatTeam;
					Spec.m_ProcessInput = CanInput;
					DoSettingsFlowToggleRect(Row, SETTINGS_TCLIENT, TCLIENT_TAB_BINDWHEEL, TCLIENT_TAB_BINDWHEEL, &s_ChatTeam, "bind-menu-entry-team", Localize("Team chat"), Spec);
				}
			}
			else if(Menu == qm_bind_menu::EMenu::ASSETS)
			{
				for(int Index = 0; Index < qm_wheel_presets::NUM_ASSETS; ++Index)
					AssetRow(Index);
			}
		}

		// 弹层关闭动画期间仍要持续提交自身，动画结束后再清掉打开标记；
		// 否则留下 m_PopupOpen=true 会在下一帧把同一弹层重新创建。
		if(!ReadOnly && s_EntryEditMode != EEntryEditMode::NONE && IdentityEdit.m_PopupOpen &&
			!IdentityEdit.m_RequestPopup && !Ui()->IsPopupOpen(&IdentityEdit.m_PopupId))
			IdentityEdit.m_PopupOpen = false;
		if(!ReadOnly && s_EntryEditMode != EEntryEditMode::NONE && IdentityEdit.m_PopupOpen)
		{
			IdentityEdit.m_pUi = Ui();
			IdentityEdit.m_pGameClient = GameClient();
			IdentityEdit.m_pTextRender = TextRender();
			IdentityEdit.m_pEntryName = &s_EntryName;
			IdentityEdit.m_Metrics = Metrics;
			IdentityEdit.m_Ctx = SettingsUiContext("bindwheel-identity-profile", Metrics.m_UiScale);
			const CUIRect Screen = *Ui()->Screen();
			const float PopupMargin = ui_token::tclient::bindwheel::MIGRATION_SCREEN_MARGIN;
			const float Width = std::min(std::clamp(Screen.w * ui_token::tclient::bindwheel::CHOICE_POPUP_WIDTH_RATIO,
							     ui_token::tclient::bindwheel::CHOICE_POPUP_MIN_WIDTH,
							     ui_token::tclient::bindwheel::CHOICE_POPUP_MAX_WIDTH),
				Screen.w - ui_token::tclient::bindwheel::CHOICE_POPUP_MARGIN_FACTOR * PopupMargin);
			const float Height = std::min(std::clamp(Screen.h * ui_token::tclient::bindwheel::CHOICE_POPUP_HEIGHT_RATIO,
							      ui_token::tclient::bindwheel::CHOICE_POPUP_MIN_HEIGHT,
							      ui_token::tclient::bindwheel::CHOICE_POPUP_MAX_HEIGHT),
				Screen.h - ui_token::tclient::bindwheel::CHOICE_POPUP_MARGIN_FACTOR * PopupMargin);
			Ui()->DoPopupMenu(&IdentityEdit.m_PopupId,
				Screen.x + (Screen.w - Width) * ui_token::tclient::bindwheel::CHOICE_POPUP_HALF,
				Screen.y + (Screen.h - Height) * ui_token::tclient::bindwheel::CHOICE_POPUP_HALF,
				Width, Height, &IdentityEdit, PopupIdentityProfilePicker, ui_widget::SecondaryPanelProperties());
			IdentityEdit.m_RequestPopup = false;
		}

		if(!ReadOnly && s_EntryEditMode != EEntryEditMode::NONE && AssetEdit.m_PopupOpen &&
			!AssetEdit.m_RequestPopup && !Ui()->IsPopupOpen(&AssetEdit.m_PopupId))
		{
			AssetEdit.m_PopupOpen = false;
			AssetEdit.m_PopupHovered = -1;
			AssetEdit.ClearPreview(GameClient()->Graphics());
		}
		if(!ReadOnly && s_EntryEditMode != EEntryEditMode::NONE && AssetEdit.m_PopupOpen)
		{
			AssetEdit.m_pUi = Ui();
			AssetEdit.m_pGameClient = GameClient();
			AssetEdit.m_pStorage = Storage();
			AssetEdit.m_pTextRender = TextRender();
			AssetEdit.m_Metrics = Metrics;
			AssetEdit.m_Ctx = SettingsUiContext("bindwheel-asset-picker", Metrics.m_UiScale);
			const CUIRect Screen = *Ui()->Screen();
			const float PopupMargin = ui_token::tclient::bindwheel::MIGRATION_SCREEN_MARGIN;
			const float Width = std::min(std::clamp(Screen.w * ui_token::tclient::bindwheel::CHOICE_POPUP_WIDTH_RATIO,
							     ui_token::tclient::bindwheel::CHOICE_POPUP_MIN_WIDTH,
							     ui_token::tclient::bindwheel::CHOICE_POPUP_MAX_WIDTH),
				Screen.w - ui_token::tclient::bindwheel::CHOICE_POPUP_MARGIN_FACTOR * PopupMargin);
			// 资源列表按选项数自适应：外框只承载标题栏和实际可见行，超过行数上限
			// 才由列表内部出现滚动条。此前固定取屏幕高度比例，少选项时下方会空出一大块。
			const auto PanelMetrics = ui_widget::ResolveSecondaryPanelMetrics(Screen.w, ESettingsSecondaryPanelKind::LIBRARY, Metrics.m_UiScale);
			const float PanelChrome = 2 * PanelMetrics.m_Margin + PanelMetrics.m_TitleHeight +
						  (PanelMetrics.m_DividerHeight > 0.0f ? 2 * PanelMetrics.m_Spacing + PanelMetrics.m_DividerHeight : 0.0f);
			const float AssetRowHeight = Metrics.m_LineHeight * ui_token::tclient::bindwheel::ASSET_ROW_HEIGHT_ROWS;
			const float AssetListPadding = ui_token::list::ContainerPadding(AssetRowHeight);
			const int AssetRows = ui_token::list::VisibleRows((int)AssetEdit.m_vOptions.size(), 1, 1, ui_token::list::MAX_VISIBLE_ROWS);
			const float DesiredHeight = PanelChrome + ui_token::list::PaddedRowsHeight(AssetRows, AssetRowHeight,
									  ui_token::list::ROW_SPACING, AssetListPadding);
			const float MaxHeight = std::min(ui_token::tclient::bindwheel::CHOICE_POPUP_MAX_HEIGHT,
				Screen.h - ui_token::tclient::bindwheel::CHOICE_POPUP_MARGIN_FACTOR * PopupMargin);
			const float MinHeight = std::min(PanelChrome + ui_token::list::PaddedRowsHeight(1, AssetRowHeight,
									       ui_token::list::ROW_SPACING, AssetListPadding),
				MaxHeight);
			const float Height = std::clamp(DesiredHeight, MinHeight, MaxHeight);
			Ui()->DoPopupMenu(&AssetEdit.m_PopupId,
				Screen.x + (Screen.w - Width) * ui_token::tclient::bindwheel::CHOICE_POPUP_HALF,
				Screen.y + (Screen.h - Height) * ui_token::tclient::bindwheel::CHOICE_POPUP_HALF,
				Width, Height, &AssetEdit, PopupAssetPicker, ui_widget::SecondaryPanelProperties());
			AssetEdit.m_RequestPopup = false;
		}

		if(s_pStatus[0] != '\0')
			TextRow("bind-menu-status", s_pStatus, "bind-menu-status-label", Metrics.m_SmallSize, 0.0f);
	};

	uint64_t CardRevision = ((uint64_t)vBinds.size() << 8) ^ (uint64_t)s_Wheel ^ ((uint64_t)(SelectedSource + 1) << 16) ^
				((uint64_t)BindWheel.m_vWheels.size() << 24) ^ (uint64_t)WheelLayout ^
				((uint64_t)Menu << 40) ^ ((uint64_t)s_EntryEditMode << 44) ^
				((uint64_t)(s_EntryEditSource + 1) << 52) ^
				((uint64_t)s_PracticePreviewMode) ^
				(static_cast<uint64_t>(BindWheel.PracticeMenuToggleMask()) * 1099511628211ULL);
	// 隐藏位图覆盖 32 位，必须完整参与混合，不能左移 56 位只保留低 8 位。
	CardRevision = CardRevision * 1099511628211ULL ^ static_cast<uint64_t>(static_cast<unsigned>(g_Config.m_QmPracticeMenuHidden));
	if(Menu == qm_bind_menu::EMenu::IDENTITY)
	{
		CardRevision = CardRevision * 1099511628211ULL ^ static_cast<uint64_t>(IdentityNeedsTitle());
		CardRevision = CardRevision * 1099511628211ULL ^ str_quickhash(s_EntryName.GetString());
		if(SelectedSource >= 0)
			CardRevision = CardRevision * 1099511628211ULL ^ str_quickhash(vBinds[SelectedSource].m_aName);
	}
	if(Pass == qm_card_catalog::ETClientCardPass::REVISION)
		return {0.0f, CardRevision};
	if(str_comp(pStableId, "deck:tclient-bind-wheel-practice") == 0)
	{
		const float SavedY = Content.y;
		const float BodySize = Metrics.m_BodySize;
		const float LineHeight = Metrics.m_LineHeight;
		CSettingsContentLayoutFlow Flow(Content);
		CUIRect Row;

		if(Flow.Control("practice-hud-trigger", Metrics.m_ButtonHeight, Row))
			DoLine_KeyReader(Row, s_PracticeReaderButton, s_PracticeClearButton, Localize("Trigger key"),
				qm_bind_menu::TriggerCommand(qm_bind_menu::EMenu::PRACTICE), Metrics);

		if(Flow.Control("practice-hud-preview-mode", Metrics.m_ButtonHeight, Row))
		{
			CUIRect Label, Control;
			SplitSettingsControlRow(Row, Metrics, &Label, &Control);
			DoSettingsLabel(SETTINGS_TCLIENT, TCLIENT_TAB_BINDWHEEL, "practice-hud-preview-mode-label", &Label, Localize("Preview"),
				BodySize, TEXTALIGN_ML);
			const char *apLabels[] = {Localize("Practice"), Localize("Fast practice")};
			const int NewMode = DoSegmentedChoice(s_aPracticePreviewButtons, apLabels, 2, s_PracticePreviewMode, Control,
				ui_token::radius::BASE, nullptr, BodySize);
			if(CanInput && NewMode != s_PracticePreviewMode)
				s_PracticePreviewMode = NewMode;
		}

		const bool FastPracticePreview = s_PracticePreviewMode != 0;
		const unsigned PreviewHidden = static_cast<unsigned>(g_Config.m_QmPracticeMenuHidden);
		qm_practice_menu::TToggleMask PreviewToggleMask = BindWheel.PracticeMenuToggleMask();
		const qm_practice_menu::TToggleMask FastPracticeBit = static_cast<qm_practice_menu::TToggleMask>(qm_practice_menu::EToggle::FAST_PRACTICE);
		PreviewToggleMask = FastPracticePreview ? (PreviewToggleMask | FastPracticeBit) : (PreviewToggleMask & ~FastPracticeBit);
		std::vector<qm_bind_menu_preview::SOption> vPreviewOptions;
		std::vector<const char *> vPreviewCategories;
		vPreviewOptions.reserve(qm_practice_menu::NUM_OPTIONS);
		vPreviewCategories.reserve(qm_practice_menu::NUM_OPTIONS);
		for(size_t Index = 0; Index < qm_practice_menu::NUM_OPTIONS; ++Index)
		{
			if(!qm_practice_menu::IsOptionAvailable(Index, FastPracticePreview, PreviewHidden))
				continue;
			const auto &Entry = qm_practice_menu::s_aOptions[Index];
			const char *pCategory = Localize(qm_practice_menu::CategoryName(Entry.m_Category));
			vPreviewOptions.push_back({Localize(qm_practice_menu::DisplayName(Entry, PreviewToggleMask)),
				qm_practice_menu::Command(Entry, PreviewToggleMask), nullptr, false, pCategory});
			vPreviewCategories.push_back(pCategory);
		}
		const char *const *ppPreviewCategories = vPreviewCategories.empty() ? nullptr : vPreviewCategories.data();
		const float PreviewHeight = std::max(ui_token::bind_menu::PRACTICE_PREVIEW_MIN_HEIGHT * UiScale,
			qm_bind_menu_preview::MeasurePanelHeight(CUIRect{0.0f, 0.0f, Content.w, 0.0f}, (int)vPreviewOptions.size(), UiScale,
				false, qm_bind_menu::EMenu::PRACTICE, ppPreviewCategories));
		CUIRect Preview;
		if(Flow.Control("practice-hud-preview", PreviewHeight, Preview) && !ReadOnly && Flow.Drawing())
		{
			const auto Layout = qm_bind_menu_preview::BuildLayout(Preview, qm_bind_menu::ELayout::PANEL, (int)vPreviewOptions.size(), 0,
				UiScale, false, qm_bind_menu::EMenu::PRACTICE, ppPreviewCategories);
			const vec2 PreviewMouse = Ui()->MousePos();
			const int Hovered = Ui()->VisualMouseHovered(&Preview) ?
						    qm_bind_menu_preview::HitTest(Layout, PreviewMouse, (int)vPreviewOptions.size(), 0) :
						    -1;
			qm_bind_menu_preview::Render(Ui(), GameClient(), Layout, qm_bind_menu::EMenu::PRACTICE, vPreviewOptions.data(),
				(int)vPreviewOptions.size(), Hovered, 0, UiScale, 1.0f,
				FastPracticePreview ? Localize("Fast practice") : Localize("Practice"));
		}

		const unsigned Hidden = static_cast<unsigned>(g_Config.m_QmPracticeMenuHidden);
		std::array<int, qm_practice_menu::NUM_OPTIONS> aInOptions{}, aOutOptions{};
		float aInWidths[qm_practice_menu::NUM_OPTIONS] = {};
		float aOutWidths[qm_practice_menu::NUM_OPTIONS] = {};
		int InCount = 0;
		int OutCount = 0;
		for(size_t Index = 0; Index < qm_practice_menu::NUM_OPTIONS; ++Index)
		{
			const char *pLabel = Localize(qm_practice_menu::PoolName(qm_practice_menu::s_aOptions[Index]));
			// 练习选项池没有颜色点，也没有图标：胶囊只按文本加左右内边距收紧。
			const float Width = QmPieOptionChipWidth(TextRender()->TextWidth(BodySize, pLabel), BodySize, false, false);
			if(qm_practice_menu::IsOptionHidden(Hidden, Index))
			{
				aOutOptions[OutCount] = (int)Index;
				aOutWidths[OutCount++] = Width;
			}
			else
			{
				aInOptions[InCount] = (int)Index;
				aInWidths[InCount++] = Width;
			}
		}
		const SQmPieOptionPoolLayout MeasuredIn = QmResolvePieOptionPool({0.0f, 0.0f, Content.w, 0.0f}, InCount,
			aInWidths, LineHeight, BodySize);
		const SQmPieOptionPoolLayout MeasuredOut = QmResolvePieOptionPool({0.0f, 0.0f, Content.w, 0.0f}, OutCount,
			aOutWidths, LineHeight, BodySize);
		SQmPieOptionPoolLayout InLayout{};
		SQmPieOptionPoolLayout OutLayout{};

		const auto RenderPracticePool = [&](const char *pPoolId, const char *pHeading, const char *pEmptyText, const char *pChipTooltip,
							float PoolHeight, const std::array<int, qm_practice_menu::NUM_OPTIONS> &Order, int Count,
							const float *pChipWidths, SQmPieOptionPoolLayout &OutPool, bool InPool) {
			char aHeadingId[96];
			str_format(aHeadingId, sizeof(aHeadingId), "%s-heading", pPoolId);
			if(Flow.Control(aHeadingId, BodySize, Row))
				DoSettingsLabel(SETTINGS_TCLIENT, TCLIENT_TAB_BINDWHEEL, aHeadingId, &Row, Localize(pHeading), BodySize, TEXTALIGN_ML);
			if(Flow.Control(pPoolId, PoolHeight, Row))
			{
				OutPool = QmResolvePieOptionPool(Row, Count, pChipWidths, LineHeight, BodySize);
				if(Flow.Drawing())
				{
					DrawRoundedSurface(Ui(), OutPool.m_Container, ui_token::color::PREVIEW_BACKDROP, ui_token::color::COLOR_TRANSPARENT,
						ui_token::radius::MENU, 0.0f);
					if(OutPool.m_Count == 0)
					{
						CUIRect EmptyRow = OutPool.m_Container;
						SLabelProperties EmptyProps;
						EmptyProps.SetColor(ui_token::color::TEXT_DISABLED);
						Ui()->DoLabel(&EmptyRow, Localize(pEmptyText), BodySize, TEXTALIGN_MC, EmptyProps);
					}
				}
				for(int Slot = 0; Slot < OutPool.m_Count; ++Slot)
				{
					const int Option = Order[Slot];
					const auto &Entry = qm_practice_menu::s_aOptions[Option];
					const bool Dragged = Ui()->IsActiveItem(&s_PracticePoolDrag) && s_PracticePoolDrag.m_Option == Option;
					if(Flow.Drawing())
						QmDrawPieOptionChip(SettingsUiContext("settings_tclient_practice_option_pool"), OutPool.m_aChips[Slot].m_Rect,
							Localize(qm_practice_menu::PoolName(Entry)), nullptr,
							InPool ? ui_token::color::ACCENT_PRIMARY : ui_token::color::TEXT_SECONDARY,
							BodySize, Ui()->VisualMouseHovered(&OutPool.m_aChips[Slot].m_Rect), Dragged, false);
					if(!ReadOnly)
						GameClient()->m_Tooltips.DoToolTip(&Entry, &OutPool.m_aChips[Slot].m_Rect, Localize(pChipTooltip));
				}
			}
		};
		RenderPracticePool("practice-pool-in", "Included in practice menu", "Drag options here to show them",
			"Drag to the other list to hide this option", MeasuredIn.m_Height, aInOptions, InCount, aInWidths, InLayout, true);
		RenderPracticePool("practice-pool-out", "Excluded from practice menu", "Drag options here to hide them",
			"Drag to the other list to include this option", MeasuredOut.m_Height, aOutOptions, OutCount, aOutWidths, OutLayout, false);

		const bool HasPools = InLayout.m_Container.w > 0.0f && OutLayout.m_Container.w > 0.0f;
		if(CanInput && s_PracticePoolDrag.Active() &&
			(!HasPools || !Ui()->CheckActiveItem(&s_PracticePoolDrag) || Ui()->MouseButtonClicked(0)))
		{
			if(Ui()->IsActiveItem(&s_PracticePoolDrag))
				Ui()->SetActiveItem(nullptr);
			s_PracticePoolDrag.Reset();
		}
		if(CanInput && HasPools)
		{
			const auto HitTestPool = [&](const SQmPieOptionPoolLayout &Pool, const std::array<int, qm_practice_menu::NUM_OPTIONS> &Order, int &Option) {
				for(int Slot = 0; Slot < Pool.m_Count; ++Slot)
				{
					if(Ui()->MouseHovered(&Pool.m_aChips[Slot].m_Rect))
					{
						Option = Order[Slot];
						return true;
					}
				}
				return false;
			};
			int HoverOption = -1;
			int HoverPool = -1;
			if(HitTestPool(InLayout, aInOptions, HoverOption))
				HoverPool = 0;
			else if(HitTestPool(OutLayout, aOutOptions, HoverOption))
				HoverPool = 1;
			int HoverContainer = -1;
			if(HoverPool < 0)
			{
				if(Ui()->MouseHovered(&InLayout.m_Container))
					HoverContainer = 0;
				else if(Ui()->MouseHovered(&OutLayout.m_Container))
					HoverContainer = 1;
			}
			if(!s_PracticePoolDrag.Active() && Ui()->MouseButtonClicked(0) && HoverPool >= 0 && HoverOption >= 0)
			{
				Ui()->SetActiveItem(&s_PracticePoolDrag);
				s_PracticePoolDrag.m_Pool = HoverPool;
				s_PracticePoolDrag.m_Option = HoverOption;
				s_PracticePoolDrag.m_Start = Ui()->MousePos();
				const SQmPieOptionPoolLayout &SourcePool = HoverPool == 0 ? InLayout : OutLayout;
				s_PracticePoolDrag.m_GhostRect = {0.0f, 0.0f, 0.0f, 0.0f};
				for(int Slot = 0; Slot < SourcePool.m_Count; ++Slot)
				{
					const int Option = HoverPool == 0 ? aInOptions[Slot] : aOutOptions[Slot];
					if(Option == HoverOption)
					{
						s_PracticePoolDrag.m_GhostRect = SourcePool.m_aChips[Slot].m_Rect;
						s_PracticePoolDrag.m_GrabOffset = Ui()->MousePos() -
										  vec2(SourcePool.m_aChips[Slot].m_Rect.x, SourcePool.m_aChips[Slot].m_Rect.y);
						break;
					}
				}
				s_PracticePoolDrag.m_Dragging = false;
			}
			if(s_PracticePoolDrag.Active() && Ui()->MouseButton(0))
			{
				if(!s_PracticePoolDrag.m_Dragging && distance(Ui()->MousePos(), s_PracticePoolDrag.m_Start) > ui_token::spacing::XS)
					s_PracticePoolDrag.m_Dragging = true;
			}
			else if(s_PracticePoolDrag.Active())
			{
				const auto SetHidden = [](int Option, bool HiddenValue) {
					const unsigned Bit = 1u << Option;
					unsigned Mask = static_cast<unsigned>(g_Config.m_QmPracticeMenuHidden);
					Mask = HiddenValue ? (Mask | Bit) : (Mask & ~Bit);
					g_Config.m_QmPracticeMenuHidden = static_cast<int>(Mask);
				};
				int TargetPool = HoverPool >= 0 ? HoverPool : HoverContainer;
				if(TargetPool < 0)
					TargetPool = s_PracticePoolDrag.m_Pool;
				if(s_PracticePoolDrag.m_Option >= 0 && TargetPool != s_PracticePoolDrag.m_Pool)
					SetHidden(s_PracticePoolDrag.m_Option, TargetPool != 0);
				else if(!s_PracticePoolDrag.m_Dragging && s_PracticePoolDrag.m_Option >= 0)
					SetHidden(s_PracticePoolDrag.m_Option, (g_Config.m_QmPracticeMenuHidden & (1 << s_PracticePoolDrag.m_Option)) == 0);
				Ui()->SetActiveItem(nullptr);
				s_PracticePoolDrag.Reset();
			}
		}

		if(Flow.Drawing() && Ui()->IsActiveItem(&s_PracticePoolDrag) && s_PracticePoolDrag.m_Dragging)
		{
			int TargetPool = -1;
			if(Ui()->MouseHovered(&InLayout.m_Container))
				TargetPool = 0;
			else if(Ui()->MouseHovered(&OutLayout.m_Container))
				TargetPool = 1;
			if(TargetPool >= 0)
			{
				const CUIRect &TargetRect = TargetPool == 0 ? InLayout.m_Container : OutLayout.m_Container;
				DrawRoundedSurface(Ui(), TargetRect, ui_token::color::COLOR_TRANSPARENT, ui_token::feedback::ACTIVE_BORDER,
					ui_token::radius::MENU, ui_token::feedback::ICON_BORDER_WIDTH);
			}
			if(s_PracticePoolDrag.m_Option >= 0 && s_PracticePoolDrag.m_GhostRect.w > 0.0f)
			{
				const auto &Entry = qm_practice_menu::s_aOptions[s_PracticePoolDrag.m_Option];
				CUIRect Ghost = s_PracticePoolDrag.m_GhostRect;
				Ghost.x = Ui()->MousePos().x - s_PracticePoolDrag.m_GrabOffset.x;
				Ghost.y = Ui()->MousePos().y - s_PracticePoolDrag.m_GrabOffset.y;
				CUIRect GhostShadow = Ghost;
				GhostShadow.x += ui_token::elevation::SHADOW_X_LOW;
				GhostShadow.y += ui_token::elevation::SHADOW_Y_MED;
				DrawRoundedSurface(Ui(), GhostShadow, ui_token::color::SURFACE_SHADOW, ui_token::color::COLOR_TRANSPARENT,
					ui_token::radius::PILL);
				QmDrawPieOptionChip(SettingsUiContext("settings_tclient_practice_option_pool"), Ghost,
					Localize(qm_practice_menu::PoolName(Entry)), nullptr,
					ui_token::color::ACCENT_PRIMARY, BodySize, true, true, false);
			}
		}
		return {Content.y - SavedY, CardRevision};
	}
	if(str_comp(pStableId, "deck:tclient-bind-wheel-editor") == 0)
	{
		const float SavedY = Content.y;
		RenderEditor(Content);
		return {Content.y - SavedY, CardRevision};
	}
	if(str_comp(pStableId, "deck:tclient-bind-wheel-preview") == 0)
	{
		CSettingsContentLayoutFlow Flow(Content);
		CUIRect Preview;
		const float Height = std::clamp(Content.w * ui_token::bind_menu::PREVIEW_HEIGHT_RATIO,
			ui_token::bind_menu::PREVIEW_MIN_HEIGHT * UiScale, ui_token::bind_menu::PREVIEW_MAX_HEIGHT * UiScale);
		if(!Flow.Control("bind-menu-preview", Height, Preview))
			return {0.0f, CardRevision};
		if(ReadOnly)
			return {Height, CardRevision};
		const auto LayoutKind = WheelLayout == EQmBindWheelLayout::LIST ? qm_bind_menu::ELayout::PANEL : qm_bind_menu::ELayout::WHEEL;
		std::vector<qm_bind_menu_preview::SOption> vOptions;
		vOptions.reserve(vVisible.size());
		for(const int SourceIndex : vVisible)
		{
			const auto &Bind = vBinds[SourceIndex];
			const auto *pPreset = BindWheel.PresetForBind(SourceIndex);
			vOptions.push_back({Bind.m_aName, Bind.m_aCommand, pPreset, pPreset == nullptr});
		}
		const auto Layout = qm_bind_menu_preview::BuildLayout(Preview, LayoutKind, (int)vOptions.size(), 0, UiScale, false, Menu);
		const vec2 PreviewMouse = Ui()->MousePos();
		const int PreviewHovered = Ui()->VisualMouseHovered(&Preview) ?
						   qm_bind_menu_preview::HitTest(Layout, PreviewMouse, (int)vOptions.size(), 0) :
						   -1;
		qm_bind_menu_preview::Render(Ui(), GameClient(), Layout, Menu, vOptions.data(), (int)vOptions.size(), PreviewHovered, 0,
			UiScale, 1.0f, pWheelNameDisplay);
		return {Height, CardRevision};
	}
	return {0.0f, CardRevision};
}
