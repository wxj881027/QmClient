// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include "assets_resource_registry.h"

#include <engine/gfx/image_manipulation.h>
#include <engine/image.h>

#include <generated/client_data.h>

#include <algorithm>
#include <cstring>
#include <new>
#include <unordered_map>
#include <unordered_set>

bool NeedsGameFreezePickupFallback(const CImageInfo &Image, const CDataSprite &Sprite, bool IsCustom)
{
	if(!IsCustom)
		return false;

	size_t X, Y, Width, Height;
	return ResolveSpritePixelRect(Image.m_Width, Image.m_Height, Sprite.m_pSet->m_Gridx, Sprite.m_pSet->m_Gridy,
		       Sprite.m_X, Sprite.m_Y, Sprite.m_W, Sprite.m_H, X, Y, Width, Height) &&
	       IsImageRectFullyTransparent(Image, X, Y, Width, Height);
}

SEntitiesAssetSelection ResolveEntitiesAssetSelection(std::string_view AssetName, bool BlankAssetFallback)
{
	const bool IsBlank = IsBlankAssetName(AssetName);
	return {
		AssetName == "default" || IsBlank ? "editor/entities_clear" : "assets/entities/" + std::string(AssetName),
		IsBlank && !BlankAssetFallback};
}

namespace
{
	constexpr std::string_view ENTITY_BG_WORKSHOP_PREFIX = "entity_bg/";
	constexpr std::string_view ENTITY_BG_WORKSHOP_FOLDER_TOKEN = "//entity_bg";
	constexpr std::string_view ENTITY_BG_WORKSHOP_FOLDER_PREFIX = "//entity_bg/";
	constexpr std::string_view ENTITY_BG_INSTALL_PREFIX = "assets/entity_bg/";
	constexpr std::string_view ENTITY_BG_MAP_SUFFIX = ".map";
	constexpr const char *ENTITY_BG_WORKSHOP_FOLDER_LABEL = "entity_bg (Workshop)";

	constexpr const char *s_apWorkshopHudAliases[] = {
		"HUD",
		"界面（HUD）",
	};

	constexpr const char *s_apWorkshopEntitiesAliases[] = {
		"实体层",
		"实体（Entities）",
		"实体（ENTITIES）",
	};

	constexpr const char *s_apWorkshopGameAliases[] = {
		"游戏",
		"游戏（Game）",
		"游戏（GAME）",
	};

	constexpr const char *s_apWorkshopEmoticonsAliases[] = {
		"表情",
		"表情（Emoticons）",
		"表情（EMOTICONS）",
	};

	constexpr const char *s_apWorkshopParticlesAliases[] = {
		"粒子",
		"粒子（Particles）",
		"粒子（PARTICLES）",
	};

	constexpr const char *s_apWorkshopMouseAliases[] = {
		"Mouse",
		"鼠标",
	};

	constexpr const char *s_apWorkshopArrowAliases[] = {
		"Arrow",
		"方向键",
	};

	constexpr const char *s_apWorkshopStrongWeakAliases[] = {
		"Strong Weak Hook",
		"强弱钩",
	};

	constexpr const char *s_apWorkshopEntityBgAliases[] = {
		"Entity Background Image",
		"实体层背景图",
	};

	constexpr const char *s_apWorkshopExtrasAliases[] = {
		"Extras",
		"其他",
	};
}

static EEntityBgHierarchyEntrySource ResolveEntityBgAssetSource(const std::string &AssetName, const std::unordered_map<std::string, EEntityBgHierarchyEntrySource> *pAssetSources);

static constexpr SAssetResourceCategory s_aAssetCategories[] = {
	{"entities", EAssetResourceKind::DIRECTORY, "assets/entities", true, "entities", "entity", s_apWorkshopEntitiesAliases, EAssetPreviewKind::PNG_TEXTURE, false},
	{"game", EAssetResourceKind::DIRECTORY, "assets/game", true, "game", nullptr, s_apWorkshopGameAliases, EAssetPreviewKind::PNG_TEXTURE, false},
	{"hud", EAssetResourceKind::DIRECTORY, "assets/hud", true, "hud", nullptr, s_apWorkshopHudAliases, EAssetPreviewKind::PNG_TEXTURE, false},
	{"emoticons", EAssetResourceKind::DIRECTORY, "assets/emoticons", true, "emoticons", "emoticon", s_apWorkshopEmoticonsAliases, EAssetPreviewKind::PNG_TEXTURE, false},
	{"particles", EAssetResourceKind::DIRECTORY, "assets/particles", true, "particles", "particle", s_apWorkshopParticlesAliases, EAssetPreviewKind::PNG_TEXTURE, false},
	{"gui_cursor", EAssetResourceKind::NAMED_SINGLE_FILE, "assets/gui_cursor", true, "gui_cursor", "mouse", s_apWorkshopMouseAliases, EAssetPreviewKind::PNG_TEXTURE, false},
	{"arrow", EAssetResourceKind::NAMED_SINGLE_FILE, "assets/arrow", true, "arrow", nullptr, s_apWorkshopArrowAliases, EAssetPreviewKind::PNG_TEXTURE, false},
	{"strong_weak", EAssetResourceKind::NAMED_SINGLE_FILE, "assets/strong_weak", true, "strong_weak", nullptr, s_apWorkshopStrongWeakAliases, EAssetPreviewKind::PNG_TEXTURE, false},
	{"entity_bg", EAssetResourceKind::MAP_FILE, "assets/entity_bg", true, "entity_bg", nullptr, s_apWorkshopEntityBgAliases, EAssetPreviewKind::MAP_PREVIEW_OR_ICON, false},
	{"extras", EAssetResourceKind::DIRECTORY, "assets/extras", true, "extras", nullptr, s_apWorkshopExtrasAliases, EAssetPreviewKind::PNG_TEXTURE, false},
};

const SAssetResourceCategory *FindAssetResourceCategory(const char *pId)
{
	if(pId == nullptr)
		return nullptr;

	for(const auto &Category : s_aAssetCategories)
	{
		if(std::strcmp(Category.m_pId, pId) == 0)
			return &Category;
	}

	return nullptr;
}

std::span<const SAssetResourceCategory> GetAssetResourceCategories()
{
	return s_aAssetCategories;
}

bool HasEntityBgWorkshopFolder(const std::vector<std::string> &vAssetNames, const std::unordered_map<std::string, EEntityBgHierarchyEntrySource> *pAssetSources)
{
	return std::any_of(vAssetNames.begin(), vAssetNames.end(), [pAssetSources](const std::string &AssetName) {
		return ResolveEntityBgAssetSource(AssetName, pAssetSources) == EEntityBgHierarchyEntrySource::WORKSHOP;
	});
}

bool IsEntityBgWorkshopRootEntry(const SEntityBgHierarchyEntry &Entry)
{
	return Entry.m_IsDirectory &&
	       Entry.m_Source == EEntityBgHierarchyEntrySource::WORKSHOP &&
	       IsEntityBgWorkshopFolderPath(Entry.m_aName);
}

EEntityBgHierarchyEntrySource MergeEntityBgHierarchyEntrySource(EEntityBgHierarchyEntrySource Existing, EEntityBgHierarchyEntrySource Incoming)
{
	if(Existing == EEntityBgHierarchyEntrySource::WORKSHOP || Incoming == EEntityBgHierarchyEntrySource::WORKSHOP)
		return EEntityBgHierarchyEntrySource::WORKSHOP;
	if(Existing == EEntityBgHierarchyEntrySource::LOCAL || Incoming == EEntityBgHierarchyEntrySource::LOCAL)
		return EEntityBgHierarchyEntrySource::LOCAL;
	return Incoming;
}

bool IsProtectedDefaultAsset(std::string_view AssetName)
{
	return AssetName == "default";
}

bool AssetResourceNeedsLegacyImport(std::string_view CurrentName)
{
	return !IsProtectedDefaultAsset(CurrentName);
}

namespace
{
	std::string NextIndexedAssetName(std::span<const std::string> ExistingNames, std::string_view BaseName, const SAssetResourceCategory *pReservedCategory)
	{
		const auto IsReserved = [pReservedCategory](std::string_view Name) {
			return pReservedCategory && IsReservedNamedSingleFileAssetName(*pReservedCategory, Name);
		};
		const auto HasName = [ExistingNames](std::string_view Name) {
			return std::any_of(ExistingNames.begin(), ExistingNames.end(), [Name](const auto &Existing) { return Existing == Name; });
		};
		if(!IsReserved(BaseName) && !HasName(BaseName))
			return std::string(BaseName);

		const std::string Prefix = std::string(BaseName) + "_";
		std::string Candidate = Prefix + "2";
		if(!IsReserved(Candidate) && !HasName(Candidate))
			return Candidate;

		// 只索引同族名称；基础名或首个数字名可用时不分配索引。
		const auto InFamily = [&Prefix](const std::string &Name) { return Name.starts_with(Prefix); };
		const auto FamilyCount = static_cast<std::size_t>(std::count_if(ExistingNames.begin(), ExistingNames.end(), InFamily));
		std::vector<std::string_view> Occupied;
		bool Indexed = false;
		try
		{
			Occupied.reserve(FamilyCount);
			for(const auto &Name : ExistingNames)
				if(InFamily(Name))
					Occupied.emplace_back(Name);
			std::sort(Occupied.begin(), Occupied.end());
			Indexed = true;
		}
		catch(const std::bad_alloc &)
		{
			// 辅助索引申请失败时仍可按原扫描规则选名，不改变迁移结果。
		}

		for(std::size_t Suffix = 3;; ++Suffix)
		{
			Candidate = Prefix + std::to_string(Suffix);
			if(IsReserved(Candidate))
				continue;
			const bool Exists = Indexed ? std::binary_search(Occupied.begin(), Occupied.end(), std::string_view(Candidate)) : HasName(Candidate);
			if(!Exists)
				return Candidate;
		}
	}
}

std::string NextLegacyAssetName(std::span<const std::string> ExistingNames)
{
	return NextIndexedAssetName(ExistingNames, "legacy", nullptr);
}

std::string NextReservedNamedSingleFileMigrationName(const SAssetResourceCategory &Category, std::string_view OldName, std::span<const std::string> ExistingNames)
{
	return NextIndexedAssetName(ExistingNames, std::string(OldName) + "_local", &Category);
}

namespace
{
	// 内置虚拟条目的固定次序：default 最前，blank 其次，其余按名称排序。
	int AssetResourceNameRank(std::string_view AssetName)
	{
		if(IsProtectedDefaultAsset(AssetName))
			return 0;
		if(IsBlankAssetName(AssetName))
			return 1;
		return 2;
	}
} // namespace

bool AssetResourceNameLess(std::string_view LeftName, std::string_view RightName)
{
	const int LeftRank = AssetResourceNameRank(LeftName);
	const int RightRank = AssetResourceNameRank(RightName);
	if(LeftRank != RightRank)
		return LeftRank < RightRank;

	return LeftName < RightName;
}

void EnsureDefaultAssetVisible(std::vector<std::string> &vAssetNames)
{
	const auto HasDefault = std::any_of(vAssetNames.begin(), vAssetNames.end(), [](const std::string &Name) {
		return IsProtectedDefaultAsset(Name);
	});
	if(!HasDefault)
		vAssetNames.emplace_back("default");

	std::sort(vAssetNames.begin(), vAssetNames.end(), [](const std::string &LeftName, const std::string &RightName) {
		// NOLINTNEXTLINE(clang-analyzer-cplusplus.Move)
		return AssetResourceNameLess(LeftName, RightName);
	});
}

void EnsureBlankAssetVisible(std::vector<std::string> &vAssetNames)
{
	const auto HasBlank = std::any_of(vAssetNames.begin(), vAssetNames.end(), [](const std::string &Name) {
		return IsBlankAssetName(Name);
	});
	if(!HasBlank)
		vAssetNames.emplace_back(QM_BLANK_ASSET_NAME);

	std::sort(vAssetNames.begin(), vAssetNames.end(), [](const std::string &LeftName, const std::string &RightName) {
		return AssetResourceNameLess(LeftName, RightName);
	});
}

std::string RebuildEntityBgWorkshopLocalName(std::string_view InstallPath)
{
	std::string Path(InstallPath);
	std::replace(Path.begin(), Path.end(), '\\', '/');

	std::string_view PathView(Path);
	if(!PathView.starts_with(ENTITY_BG_INSTALL_PREFIX) || !PathView.ends_with(ENTITY_BG_MAP_SUFFIX))
		return "";

	PathView.remove_prefix(ENTITY_BG_INSTALL_PREFIX.size());
	PathView.remove_suffix(ENTITY_BG_MAP_SUFFIX.size());
	if(PathView.empty())
		return "";

	return std::string(ENTITY_BG_WORKSHOP_PREFIX) + std::string(PathView);
}

std::string NormalizeEntityBgWorkshopInstallPath(std::string_view InstallPath)
{
	std::string NormalizedPath(InstallPath);
	std::replace(NormalizedPath.begin(), NormalizedPath.end(), '\\', '/');

	std::string_view PathView(NormalizedPath);
	if(!PathView.starts_with(ENTITY_BG_INSTALL_PREFIX))
		return {};

	PathView.remove_prefix(ENTITY_BG_INSTALL_PREFIX.size());
	if(PathView.empty())
		return {};

	const size_t LastSlashPos = PathView.find_last_of('/');
	std::string_view Filename = LastSlashPos == std::string_view::npos ? PathView : PathView.substr(LastSlashPos + 1);
	if(Filename.empty())
		return {};

	if(const size_t DotPos = PathView.find_last_of('.'); DotPos != std::string_view::npos && (LastSlashPos == std::string_view::npos || DotPos > LastSlashPos))
		PathView = PathView.substr(0, DotPos);
	if(PathView.empty())
		return {};

	return std::string(ENTITY_BG_INSTALL_PREFIX) + std::string(PathView) + std::string(ENTITY_BG_MAP_SUFFIX);
}

const char *LegacySingleFileAssetSourcePath(const SAssetResourceCategory &Category)
{
	if(Category.m_Kind != EAssetResourceKind::NAMED_SINGLE_FILE)
		return nullptr;

	if(std::strcmp(Category.m_pId, "gui_cursor") == 0)
		return "gui_cursor.png";
	if(std::strcmp(Category.m_pId, "arrow") == 0)
		return "arrow.png";
	if(std::strcmp(Category.m_pId, "strong_weak") == 0)
		return "strong_weak.png";
	return nullptr;
}

const char *BuiltinSingleFileAssetFilename(const SAssetResourceCategory &Category)
{
	if(Category.m_Kind != EAssetResourceKind::NAMED_SINGLE_FILE)
		return nullptr;

	if(std::strcmp(Category.m_pId, "gui_cursor") == 0)
		return "gui_cursor.png";
	if(std::strcmp(Category.m_pId, "arrow") == 0)
		return "arrow.png";
	if(std::strcmp(Category.m_pId, "strong_weak") == 0)
		return "strong_weak.png";
	return nullptr;
}

bool IsReservedNamedSingleFileAssetName(const SAssetResourceCategory &Category, std::string_view AssetName)
{
	if(Category.m_Kind != EAssetResourceKind::NAMED_SINGLE_FILE)
		return false;
	if(IsProtectedDefaultAsset(AssetName))
		return true;
	if(AssetName == Category.m_pId)
		return true;

	const auto MatchesFilenameStem = [AssetName](const char *pFilename) {
		if(pFilename == nullptr || pFilename[0] == '\0')
			return false;

		std::string_view Filename(pFilename);
		if(const size_t DotPos = Filename.find_last_of('.'); DotPos != std::string_view::npos)
			Filename = Filename.substr(0, DotPos);
		return Filename == AssetName;
	};

	return MatchesFilenameStem(BuiltinSingleFileAssetFilename(Category)) || MatchesFilenameStem(LegacySingleFileAssetSourcePath(Category));
}

std::array<std::string, 4> BuildNamedSingleFileAssetCandidates(std::string_view CategoryId, std::string_view ActiveName)
{
	std::array<std::string, 4> aCandidates;

	const std::string CategoryIdString(CategoryId);
	if(const SAssetResourceCategory *pCategory = FindAssetResourceCategory(CategoryIdString.c_str()))
	{
		const char *pBuiltinFilename = BuiltinSingleFileAssetFilename(*pCategory);
		if(ActiveName == "default")
		{
			if(pBuiltinFilename != nullptr)
				aCandidates[0] = pBuiltinFilename;
			return aCandidates;
		}

		aCandidates[0] = "assets/" + std::string(CategoryId) + "/" + std::string(ActiveName) + ".png";
		aCandidates[1] = "assets/" + std::string(CategoryId) + "/" + std::string(ActiveName) + "/" + std::string(CategoryId) + ".png";
		if(pBuiltinFilename != nullptr)
			aCandidates[2] = pBuiltinFilename;
	}

	return aCandidates;
}

bool IsEntityBgWorkshopFolderPath(const char *pPath)
{
	return pPath != nullptr && (str_comp(pPath, ENTITY_BG_WORKSHOP_FOLDER_TOKEN.data()) == 0 || str_comp(pPath, "entity_bg") == 0);
}

bool IsEntityBgParentFolderPath(const char *pPath)
{
	return pPath != nullptr && str_comp(pPath, "/") == 0;
}

bool EntityBgWorkshopAssetMatchesFolder(std::string_view AssetName, const char *pCurrentFolder)
{
	if(!IsEntityBgWorkshopFolderOrChildPath(pCurrentFolder))
		return false;
	if(IsEntityBgWorkshopFolderPath(pCurrentFolder))
		return true;
	std::string_view Folder(pCurrentFolder);
	if(Folder.starts_with("//"))
		Folder.remove_prefix(2);
	return AssetName.size() > Folder.size() && AssetName.starts_with(Folder) && AssetName[Folder.size()] == '/';
}

int EntityBgLocalAssetPinOrder(bool IsDirectory, const char *pName)
{
	if(IsDirectory && IsEntityBgParentFolderPath(pName))
		return 0;
	if(IsDirectory && IsEntityBgWorkshopFolderPath(pName))
		return 1;
	if(IsProtectedDefaultAsset(pName != nullptr ? pName : ""))
		return 2;
	if(IsBlankAssetName(pName != nullptr ? pName : ""))
		return 3;
	return -1;
}

bool EntityBgHierarchyEntryLess(const SEntityBgHierarchyEntry &Left, const SEntityBgHierarchyEntry &Right)
{
	const bool LeftIsParent = Left.m_IsDirectory && IsEntityBgParentFolderPath(Left.m_aName);
	const bool RightIsParent = Right.m_IsDirectory && IsEntityBgParentFolderPath(Right.m_aName);
	if(LeftIsParent != RightIsParent)
		return LeftIsParent;

	const bool LeftIsWorkshopRoot = IsEntityBgWorkshopRootEntry(Left);
	const bool RightIsWorkshopRoot = IsEntityBgWorkshopRootEntry(Right);
	if(LeftIsWorkshopRoot != RightIsWorkshopRoot)
		return LeftIsWorkshopRoot;

	if(Left.m_IsDirectory != Right.m_IsDirectory)
		return Left.m_IsDirectory;

	const bool LeftIsDefault = IsProtectedDefaultAsset(Left.m_aName);
	const bool RightIsDefault = IsProtectedDefaultAsset(Right.m_aName);
	if(LeftIsDefault != RightIsDefault)
		return LeftIsDefault;

	const int DisplayComp = str_comp_nocase(Left.m_aDisplayName, Right.m_aDisplayName);
	if(DisplayComp != 0)
		return DisplayComp < 0;

	return str_comp_nocase(Left.m_aName, Right.m_aName) < 0;
}

static EEntityBgHierarchyEntrySource ResolveEntityBgAssetSource(const std::string &AssetName, const std::unordered_map<std::string, EEntityBgHierarchyEntrySource> *pAssetSources)
{
	if(pAssetSources != nullptr)
	{
		const auto It = pAssetSources->find(AssetName);
		if(It != pAssetSources->end())
			return It->second;
	}

	return AssetName.starts_with(ENTITY_BG_WORKSHOP_PREFIX) ? EEntityBgHierarchyEntrySource::WORKSHOP : EEntityBgHierarchyEntrySource::LOCAL;
}

static std::string_view EntityBgHierarchyPath(std::string_view AssetName)
{
	if(AssetName.starts_with(ENTITY_BG_WORKSHOP_PREFIX))
		return AssetName.substr(ENTITY_BG_WORKSHOP_PREFIX.size());
	return AssetName;
}

bool IsEntityBgWorkshopFolderOrChildPath(const char *pPath)
{
	return pPath != nullptr && (IsEntityBgWorkshopFolderPath(pPath) || str_startswith(pPath, ENTITY_BG_WORKSHOP_FOLDER_PREFIX.data()) || str_startswith(pPath, "entity_bg/"));
}

static std::string_view EntityBgLogicalFolder(std::string_view CurrentFolder)
{
	if(CurrentFolder == ENTITY_BG_WORKSHOP_FOLDER_TOKEN)
		return "";
	if(CurrentFolder.starts_with(ENTITY_BG_WORKSHOP_FOLDER_PREFIX))
		return CurrentFolder.substr(ENTITY_BG_WORKSHOP_FOLDER_PREFIX.size());
	// LOCAL 目录用前导斜杠隔离导航身份；只去掉该标记，不再解释同名 Workshop 前缀。
	if(CurrentFolder.starts_with('/'))
		return CurrentFolder.substr(1);
	if(CurrentFolder == "entity_bg")
		return "";
	if(CurrentFolder.starts_with(ENTITY_BG_WORKSHOP_PREFIX))
		return CurrentFolder.substr(ENTITY_BG_WORKSHOP_PREFIX.size());
	return CurrentFolder;
}

std::vector<SEntityBgHierarchyEntry> BuildEntityBgHierarchyEntries(const std::vector<std::string> &vAssetNames, const char *pCurrentFolder, bool ShowWorkshopFolder, const std::unordered_map<std::string, EEntityBgHierarchyEntrySource> *pAssetSources, bool ForceShowWorkshopFolder)
{
	std::vector<SEntityBgHierarchyEntry> vEntries;
	std::unordered_set<std::string> vSeenNames;

	char aFolder[IO_MAX_PATH_LENGTH];
	str_copy(aFolder, pCurrentFolder != nullptr ? pCurrentFolder : "", sizeof(aFolder));
	const bool IsWorkshopFolder = IsEntityBgWorkshopFolderOrChildPath(aFolder);
	const std::string_view LogicalFolder = EntityBgLogicalFolder(aFolder);

	auto AddEntry = [&](const char *pName, const char *pDisplayName, bool IsDirectory, EEntityBgHierarchyEntrySource Source) {
		if(pName == nullptr || pName[0] == '\0')
			return;
		if(!vSeenNames.insert(pName).second)
			return;

		SEntityBgHierarchyEntry Entry;
		str_copy(Entry.m_aName, pName, sizeof(Entry.m_aName));
		str_copy(Entry.m_aDisplayName, pDisplayName != nullptr && pDisplayName[0] != '\0' ? pDisplayName : pName, sizeof(Entry.m_aDisplayName));
		Entry.m_IsDirectory = IsDirectory;
		Entry.m_Source = Source;
		vEntries.push_back(Entry);
	};

	if(aFolder[0] != '\0')
		AddEntry("/", "..", true, EEntityBgHierarchyEntrySource::NAVIGATION);

	for(const std::string &AssetName : vAssetNames)
	{
		if(AssetName.empty())
			continue;

		const EEntityBgHierarchyEntrySource Source = ResolveEntityBgAssetSource(AssetName, pAssetSources);
		const bool IsWorkshopAsset = Source == EEntityBgHierarchyEntrySource::WORKSHOP;
		const std::string_view HierarchyName = EntityBgHierarchyPath(AssetName);

		if(aFolder[0] == '\0')
		{
			if(IsWorkshopAsset)
				continue;

			const size_t SlashPos = HierarchyName.find('/');
			if(SlashPos == std::string_view::npos)
			{
				AddEntry(AssetName.c_str(), std::string(HierarchyName).c_str(), false, Source);
			}
			else
			{
				const std::string FolderDisplayName(HierarchyName.substr(0, SlashPos));
				const std::string FolderPath = "/" + std::string(HierarchyName.substr(0, SlashPos));
				AddEntry(FolderPath.c_str(), FolderDisplayName.c_str(), true, Source);
			}
			continue;
		}

		if(IsWorkshopFolder)
		{
			if(!IsWorkshopAsset)
				continue;
		}
		else
		{
			if(IsWorkshopAsset)
				continue;
		}

		const std::string_view MatchFolder = LogicalFolder;
		if(HierarchyName == MatchFolder)
			continue;
		if(!MatchFolder.empty())
		{
			if(HierarchyName.size() <= MatchFolder.size() || HierarchyName.substr(0, MatchFolder.size()) != MatchFolder || HierarchyName[MatchFolder.size()] != '/')
				continue;
		}

		const std::string_view Remainder = MatchFolder.empty() ? HierarchyName : HierarchyName.substr(MatchFolder.size() + 1);
		if(Remainder.empty())
			continue;

		const size_t SlashPos = Remainder.find('/');
		if(SlashPos == std::string_view::npos)
		{
			AddEntry(AssetName.c_str(), std::string(Remainder).c_str(), false, Source);
		}
		else
		{
			const std::string ChildDisplayName(Remainder.substr(0, SlashPos));
			const std::string ChildLogicalPath = MatchFolder.empty() ? std::string(Remainder.substr(0, SlashPos)) :
										   std::string(MatchFolder) + "/" + std::string(Remainder.substr(0, SlashPos));
			const std::string ChildPath = IsWorkshopFolder ? std::string(ENTITY_BG_WORKSHOP_FOLDER_PREFIX) + ChildLogicalPath : "/" + ChildLogicalPath;
			AddEntry(ChildPath.c_str(), ChildDisplayName.c_str(), true, Source);
		}
	}

	if(aFolder[0] == '\0' && ShowWorkshopFolder && (ForceShowWorkshopFolder || HasEntityBgWorkshopFolder(vAssetNames, pAssetSources)))
		AddEntry(ENTITY_BG_WORKSHOP_FOLDER_TOKEN.data(), ENTITY_BG_WORKSHOP_FOLDER_LABEL, true, EEntityBgHierarchyEntrySource::WORKSHOP);

	std::stable_sort(vEntries.begin(), vEntries.end(), EntityBgHierarchyEntryLess);
	return vEntries;
}

bool ShouldShowEntityBgDirectorySubtitle(bool IsDirectory)
{
	return !IsDirectory;
}

void BuildEntityBgParentFolder(const char *pCurrentFolder, char *pOut, int OutSize)
{
	if(OutSize <= 0)
		return;

	str_copy(pOut, pCurrentFolder != nullptr ? pCurrentFolder : "", OutSize);
	if(pOut[0] == '\0')
		return;

	if(IsEntityBgWorkshopFolderPath(pOut) || fs_parent_dir(pOut) != 0)
		pOut[0] = '\0';
}

bool ShouldShowAssetCardAuthorRow(bool HasAuthorText, bool IsDirectory)
{
	return HasAuthorText && !IsDirectory;
}
