#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BROWSER_FILTER_PRESETS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BROWSER_FILTER_PRESETS_H

#include "browser_filter.h"

#include <base/str.h>

#include <engine/shared/config.h>
#include <engine/shared/json.h>
#include <engine/shared/jsonwriter.h>

#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

// 服务器筛选预设：完整筛选快照 + JSON 持久化 + 内置只读预设。
// 界面只负责交互与触发一次 ServerBrowserUpdate，采集/应用/比较都在这里。
namespace QmServerFilter
{
	struct SServerBrowserFilterPreset
	{
		std::string m_Name;
		std::string m_Search;
		std::string m_Exclude;
		std::string m_ServerAddress;
		std::string m_GameType;
		int m_GametypeStrict = 0;
		int m_Spectators = 0;
		int m_ConnectingPlayers = 1;
		int m_FavoriteOnly = 0;
		int m_FilterCountry = 0;
		int m_FilterCountryIndex = -1;
		int m_StarMask = 0;
		int m_StarExcludeMask = 0;
		int m_CategoryMask = 0;
		int m_CategoryExcludeMask = 0;
		// 地图完成标记影响 BOOL_UNFINISHED 的可用性与刷新，必须随预设一起恢复。
		int m_IndicateFinished = 1;
		int m_BoolStates[BOOL_COUNT] = {};
		bool m_Builtin = false;
	};

	constexpr int MAX_PRESET_COUNT = 16;
	constexpr int MAX_PRESET_NAME_LENGTH = 64;

	inline void ClearPresetFilters(SServerBrowserFilterPreset &Preset)
	{
		Preset.m_Search.clear();
		Preset.m_Exclude.clear();
		Preset.m_ServerAddress.clear();
		Preset.m_GameType.clear();
		Preset.m_GametypeStrict = 0;
		Preset.m_Spectators = 0;
		Preset.m_ConnectingPlayers = 1;
		Preset.m_FavoriteOnly = 0;
		Preset.m_FilterCountry = 0;
		Preset.m_FilterCountryIndex = -1;
		Preset.m_StarMask = 0;
		Preset.m_StarExcludeMask = 0;
		Preset.m_CategoryMask = 0;
		Preset.m_CategoryExcludeMask = 0;
		Preset.m_IndicateFinished = 1;
		for(int &State : Preset.m_BoolStates)
			State = TRI_OFF;
	}

	// 唯一内置、不可删除、可保存修改的默认预设；显示名在 UI 层本地化。
	inline SServerBrowserFilterPreset MakeDefaultPreset()
	{
		SServerBrowserFilterPreset Preset;
		ClearPresetFilters(Preset);
		Preset.m_Name.clear();
		Preset.m_Builtin = true;
		return Preset;
	}

	inline int StarBitMask(int Mask)
	{
		return Mask & 62;
	}

	inline int CategoryBitMask(int Mask)
	{
		return Mask & ((1 << QmMapVotes::MAP_BROWSER_CATEGORY_COUNT) - 1);
	}

	inline SServerBrowserFilterPreset CaptureFromConfig(const CConfig &Config, const char *pName = "")
	{
		SServerBrowserFilterPreset Preset;
		Preset.m_Name = pName != nullptr ? pName : "";
		Preset.m_Search = Config.m_BrFilterString;
		Preset.m_Exclude = Config.m_BrExcludeString;
		Preset.m_ServerAddress = Config.m_BrFilterServerAddress;
		Preset.m_GameType = Config.m_BrFilterGametype;
		Preset.m_GametypeStrict = Config.m_BrFilterGametypeStrict ? 1 : 0;
		Preset.m_Spectators = Config.m_BrFilterSpectators ? 1 : 0;
		Preset.m_ConnectingPlayers = Config.m_BrFilterConnectingPlayers ? 1 : 0;
		Preset.m_FavoriteOnly = Config.m_QmMapBrowserFavoriteOnly ? 1 : 0;
		Preset.m_FilterCountry = Config.m_BrFilterCountry ? 1 : 0;
		Preset.m_FilterCountryIndex = Config.m_BrFilterCountryIndex;
		Preset.m_StarMask = StarBitMask(Config.m_QmMapBrowserStarMask);
		Preset.m_StarExcludeMask = StarBitMask(Config.m_QmMapBrowserStarExcludeMask);
		Preset.m_CategoryMask = CategoryBitMask(Config.m_QmMapBrowserCategoryMask);
		Preset.m_CategoryExcludeMask = CategoryBitMask(Config.m_QmMapBrowserCategoryExcludeMask);
		Preset.m_IndicateFinished = Config.m_BrIndicateFinished ? 1 : 0;
		const int ExcludeMask = Config.m_QmMapBrowserFilterExcludeMask;
		Preset.m_BoolStates[BOOL_HAS_PLAYERS] = ResolveTriState(Config.m_BrFilterEmpty != 0, ExcludeMask, BOOL_HAS_PLAYERS);
		Preset.m_BoolStates[BOOL_NOT_FULL] = ResolveTriState(Config.m_BrFilterFull != 0, ExcludeMask, BOOL_NOT_FULL);
		Preset.m_BoolStates[BOOL_HAS_FRIENDS] = ResolveTriState(Config.m_BrFilterFriends != 0, ExcludeMask, BOOL_HAS_FRIENDS);
		Preset.m_BoolStates[BOOL_NO_PASSWORD] = ResolveTriState(Config.m_BrFilterPw != 0, ExcludeMask, BOOL_NO_PASSWORD);
		Preset.m_BoolStates[BOOL_NO_LOGIN] = ResolveTriState(Config.m_BrFilterLogin != 0, ExcludeMask, BOOL_NO_LOGIN);
		Preset.m_BoolStates[BOOL_EMPTY_ONLY] = ResolveTriState(Config.m_QmMapBrowserEmptyOnly != 0, ExcludeMask, BOOL_EMPTY_ONLY);
		Preset.m_BoolStates[BOOL_UNFINISHED] = ResolveTriState(Config.m_BrFilterUnfinishedMap != 0, ExcludeMask, BOOL_UNFINISHED);
		return Preset;
	}

	inline void ApplyToConfig(const SServerBrowserFilterPreset &Preset, CConfig &Config)
	{
		str_copy(Config.m_BrFilterString, Preset.m_Search.c_str(), sizeof(Config.m_BrFilterString));
		str_copy(Config.m_BrExcludeString, Preset.m_Exclude.c_str(), sizeof(Config.m_BrExcludeString));
		str_copy(Config.m_BrFilterServerAddress, Preset.m_ServerAddress.c_str(), sizeof(Config.m_BrFilterServerAddress));
		str_copy(Config.m_BrFilterGametype, Preset.m_GameType.c_str(), sizeof(Config.m_BrFilterGametype));
		Config.m_BrFilterGametypeStrict = Preset.m_GametypeStrict;
		Config.m_BrFilterSpectators = Preset.m_Spectators;
		Config.m_BrFilterConnectingPlayers = Preset.m_ConnectingPlayers;
		Config.m_QmMapBrowserFavoriteOnly = Preset.m_FavoriteOnly;
		Config.m_BrFilterCountry = Preset.m_FilterCountry;
		Config.m_BrFilterCountryIndex = Preset.m_FilterCountryIndex;
		Config.m_QmMapBrowserStarMask = StarBitMask(Preset.m_StarMask);
		Config.m_QmMapBrowserStarExcludeMask = StarBitMask(Preset.m_StarExcludeMask);
		Config.m_QmMapBrowserCategoryMask = CategoryBitMask(Preset.m_CategoryMask);
		Config.m_QmMapBrowserCategoryExcludeMask = CategoryBitMask(Preset.m_CategoryExcludeMask);
		Config.m_BrIndicateFinished = Preset.m_IndicateFinished != 0 || Preset.m_BoolStates[BOOL_UNFINISHED] != TRI_OFF ? 1 : 0;
		int ExcludeMask = 0;
		for(int Index = 0; Index < BOOL_COUNT; ++Index)
		{
			const int State = Preset.m_BoolStates[Index] == TRI_EXCLUDE ? TRI_EXCLUDE : Preset.m_BoolStates[Index] == TRI_INCLUDE ? TRI_INCLUDE :
																		TRI_OFF;
			if(State == TRI_EXCLUDE)
				ExcludeMask |= 1 << Index;
		}
		Config.m_QmMapBrowserFilterExcludeMask = ExcludeMask;
		Config.m_BrFilterEmpty = Preset.m_BoolStates[BOOL_HAS_PLAYERS] == TRI_INCLUDE ? 1 : 0;
		Config.m_BrFilterFull = Preset.m_BoolStates[BOOL_NOT_FULL] == TRI_INCLUDE ? 1 : 0;
		Config.m_BrFilterFriends = Preset.m_BoolStates[BOOL_HAS_FRIENDS] == TRI_INCLUDE ? 1 : 0;
		Config.m_BrFilterPw = Preset.m_BoolStates[BOOL_NO_PASSWORD] == TRI_INCLUDE ? 1 : 0;
		Config.m_BrFilterLogin = Preset.m_BoolStates[BOOL_NO_LOGIN] == TRI_INCLUDE ? 1 : 0;
		Config.m_QmMapBrowserEmptyOnly = Preset.m_BoolStates[BOOL_EMPTY_ONLY] == TRI_INCLUDE ? 1 : 0;
		Config.m_BrFilterUnfinishedMap = Preset.m_BoolStates[BOOL_UNFINISHED] == TRI_INCLUDE ? 1 : 0;
	}

	inline bool SamePresetFilters(const SServerBrowserFilterPreset &A, const SServerBrowserFilterPreset &B)
	{
		if(A.m_Search != B.m_Search || A.m_Exclude != B.m_Exclude || A.m_ServerAddress != B.m_ServerAddress ||
			A.m_GameType != B.m_GameType || A.m_GametypeStrict != B.m_GametypeStrict ||
			A.m_Spectators != B.m_Spectators || A.m_ConnectingPlayers != B.m_ConnectingPlayers ||
			A.m_FavoriteOnly != B.m_FavoriteOnly || A.m_FilterCountry != B.m_FilterCountry ||
			A.m_FilterCountryIndex != B.m_FilterCountryIndex || A.m_StarMask != B.m_StarMask ||
			A.m_StarExcludeMask != B.m_StarExcludeMask || A.m_CategoryMask != B.m_CategoryMask ||
			A.m_CategoryExcludeMask != B.m_CategoryExcludeMask || A.m_IndicateFinished != B.m_IndicateFinished)
			return false;
		for(int Index = 0; Index < BOOL_COUNT; ++Index)
		{
			if(A.m_BoolStates[Index] != B.m_BoolStates[Index])
				return false;
		}
		return true;
	}

	inline bool PresetMatchesConfig(const SServerBrowserFilterPreset &Preset, const CConfig &Config)
	{
		return SamePresetFilters(Preset, CaptureFromConfig(Config));
	}

	inline bool ValidPresetName(const char *pName)
	{
		if(pName == nullptr)
			return false;
		const int Length = str_length(pName);
		if(Length <= 0 || Length > MAX_PRESET_NAME_LENGTH)
			return false;
		if(!str_utf8_check(pName))
			return false;
		for(const char *p = pName; *p; ++p)
		{
			if(*p == '\n' || *p == '\r')
				return false;
		}
		return true;
	}

	inline bool ValidPresetLengths(const SServerBrowserFilterPreset &Preset)
	{
		const auto ValidText = [](const std::string &Text, size_t MaxBytes) {
			return Text.size() < MaxBytes && str_utf8_check(Text.c_str());
		};
		return Preset.m_Name.size() <= MAX_PRESET_NAME_LENGTH && str_utf8_check(Preset.m_Name.c_str()) &&
		       ValidText(Preset.m_Search, 128) && ValidText(Preset.m_Exclude, 128) &&
		       ValidText(Preset.m_ServerAddress, 128) && ValidText(Preset.m_GameType, 128);
	}

	inline void WriteJsonPreset(CJsonStringWriter &Writer, const SServerBrowserFilterPreset &Preset, const bool IncludeName)
	{
		Writer.BeginObject();
		if(IncludeName)
		{
			Writer.WriteAttribute("name");
			Writer.WriteStrValue(Preset.m_Name.c_str());
		}
		Writer.WriteAttribute("search");
		Writer.WriteStrValue(Preset.m_Search.c_str());
		Writer.WriteAttribute("exclude");
		Writer.WriteStrValue(Preset.m_Exclude.c_str());
		Writer.WriteAttribute("server_address");
		Writer.WriteStrValue(Preset.m_ServerAddress.c_str());
		Writer.WriteAttribute("gametype");
		Writer.WriteStrValue(Preset.m_GameType.c_str());
		Writer.WriteAttribute("gametype_strict");
		Writer.WriteIntValue(Preset.m_GametypeStrict);
		Writer.WriteAttribute("spectators");
		Writer.WriteIntValue(Preset.m_Spectators);
		Writer.WriteAttribute("connecting_players");
		Writer.WriteIntValue(Preset.m_ConnectingPlayers);
		Writer.WriteAttribute("favorite_only");
		Writer.WriteIntValue(Preset.m_FavoriteOnly);
		Writer.WriteAttribute("filter_country");
		Writer.WriteIntValue(Preset.m_FilterCountry);
		Writer.WriteAttribute("filter_country_index");
		Writer.WriteIntValue(Preset.m_FilterCountryIndex);
		Writer.WriteAttribute("star_mask");
		Writer.WriteIntValue(Preset.m_StarMask);
		Writer.WriteAttribute("star_exclude_mask");
		Writer.WriteIntValue(Preset.m_StarExcludeMask);
		Writer.WriteAttribute("category_mask");
		Writer.WriteIntValue(Preset.m_CategoryMask);
		Writer.WriteAttribute("category_exclude_mask");
		Writer.WriteIntValue(Preset.m_CategoryExcludeMask);
		Writer.WriteAttribute("indicate_finished");
		Writer.WriteIntValue(Preset.m_IndicateFinished);
		Writer.WriteAttribute("bool_states");
		Writer.BeginArray();
		for(int Index = 0; Index < BOOL_COUNT; ++Index)
			Writer.WriteIntValue(Preset.m_BoolStates[Index]);
		Writer.EndArray();
		Writer.EndObject();
	}

	inline bool SerializePresets(const SServerBrowserFilterPreset &DefaultPreset, const std::vector<SServerBrowserFilterPreset> &vPresets, std::string &Out)
	{
		Out.clear();
		if(!ValidPresetLengths(DefaultPreset))
			return false;
		CJsonStringWriter Writer;
		Writer.BeginObject();
		Writer.WriteAttribute("version");
		Writer.WriteIntValue(1);
		Writer.WriteAttribute("default");
		WriteJsonPreset(Writer, DefaultPreset, false);
		Writer.WriteAttribute("presets");
		Writer.BeginArray();
		for(const SServerBrowserFilterPreset &Preset : vPresets)
		{
			if(Preset.m_Builtin || !ValidPresetName(Preset.m_Name.c_str()) || !ValidPresetLengths(Preset))
				continue;
			WriteJsonPreset(Writer, Preset, true);
		}
		Writer.EndArray();
		Writer.EndObject();
		Out = std::move(Writer.GetOutputString());
		return true;
	}

	inline bool ReadJsonInt(const json_value *pObject, const char *pName, int &Out)
	{
		const json_value *pValue = json_object_get(pObject, pName);
		if(pValue == nullptr || pValue->type != json_integer)
			return false;
		if(pValue->u.integer < -2147483647 || pValue->u.integer > 2147483647)
			return false;
		Out = (int)pValue->u.integer;
		return true;
	}

	inline bool ReadJsonString(const json_value *pObject, const char *pName, std::string &Out)
	{
		const json_value *pValue = json_object_get(pObject, pName);
		if(pValue == nullptr || pValue->type != json_string)
			return false;
		const char *pString = json_string_get(pValue);
		if(pString == nullptr)
			return false;
		Out = pString;
		return true;
	}

	inline bool ReadJsonPreset(const json_value *pObject, SServerBrowserFilterPreset &Preset, const bool RequireName)
	{
		if(pObject == nullptr || pObject->type != json_object)
			return false;
		ClearPresetFilters(Preset);
		Preset.m_Name.clear();
		Preset.m_Builtin = !RequireName;
		if(RequireName && (!ReadJsonString(pObject, "name", Preset.m_Name) || !ValidPresetName(Preset.m_Name.c_str())))
			return false;
		if(!ReadJsonString(pObject, "search", Preset.m_Search) || !ReadJsonString(pObject, "exclude", Preset.m_Exclude) ||
			!ReadJsonString(pObject, "server_address", Preset.m_ServerAddress) || !ReadJsonString(pObject, "gametype", Preset.m_GameType))
			return false;
		if(!ReadJsonInt(pObject, "gametype_strict", Preset.m_GametypeStrict) ||
			!ReadJsonInt(pObject, "spectators", Preset.m_Spectators) ||
			!ReadJsonInt(pObject, "connecting_players", Preset.m_ConnectingPlayers) ||
			!ReadJsonInt(pObject, "favorite_only", Preset.m_FavoriteOnly) ||
			!ReadJsonInt(pObject, "filter_country", Preset.m_FilterCountry) ||
			!ReadJsonInt(pObject, "filter_country_index", Preset.m_FilterCountryIndex) ||
			!ReadJsonInt(pObject, "star_mask", Preset.m_StarMask) ||
			!ReadJsonInt(pObject, "star_exclude_mask", Preset.m_StarExcludeMask) ||
			!ReadJsonInt(pObject, "category_mask", Preset.m_CategoryMask) ||
			!ReadJsonInt(pObject, "category_exclude_mask", Preset.m_CategoryExcludeMask))
			return false;
		// 新字段：旧版预设没有该项时保持默认开启。
		if(const json_value *pIndicate = json_object_get(pObject, "indicate_finished"))
		{
			if(pIndicate->type != json_integer || (pIndicate->u.integer != 0 && pIndicate->u.integer != 1))
				return false;
			Preset.m_IndicateFinished = (int)pIndicate->u.integer;
		}
		const json_value *pStates = json_object_get(pObject, "bool_states");
		if(pStates == nullptr || pStates->type != json_array || pStates->u.array.length != BOOL_COUNT)
			return false;
		for(int Index = 0; Index < BOOL_COUNT; ++Index)
		{
			const json_value *pState = pStates->u.array.values[Index];
			if(pState == nullptr || pState->type != json_integer || pState->u.integer < TRI_OFF || pState->u.integer > TRI_EXCLUDE)
				return false;
			Preset.m_BoolStates[Index] = (int)pState->u.integer;
		}
		Preset.m_GametypeStrict = Preset.m_GametypeStrict != 0;
		Preset.m_Spectators = Preset.m_Spectators != 0;
		Preset.m_ConnectingPlayers = Preset.m_ConnectingPlayers != 0;
		Preset.m_FavoriteOnly = Preset.m_FavoriteOnly != 0;
		Preset.m_FilterCountry = Preset.m_FilterCountry != 0;
		Preset.m_FilterCountryIndex = Preset.m_FilterCountryIndex < -1 ? -1 : Preset.m_FilterCountryIndex;
		Preset.m_StarMask = StarBitMask(Preset.m_StarMask);
		Preset.m_StarExcludeMask = StarBitMask(Preset.m_StarExcludeMask);
		Preset.m_CategoryMask = CategoryBitMask(Preset.m_CategoryMask);
		Preset.m_CategoryExcludeMask = CategoryBitMask(Preset.m_CategoryExcludeMask);
		return ValidPresetLengths(Preset);
	}

	inline bool ParsePresetsRoot(const json_value *pRoot, SServerBrowserFilterPreset &DefaultOut, std::vector<SServerBrowserFilterPreset> &vOut)
	{
		if(pRoot == nullptr || pRoot->type != json_object)
			return false;
		bool VersionOk = false;
		const json_value *pVersion = json_object_get(pRoot, "version");
		if(pVersion != nullptr && pVersion->type == json_integer && pVersion->u.integer == 1)
			VersionOk = true;
		if(!VersionOk)
			return false;
		DefaultOut = MakeDefaultPreset();
		if(const json_value *pDefault = json_object_get(pRoot, "default"))
		{
			SServerBrowserFilterPreset LoadedDefault;
			if(ReadJsonPreset(pDefault, LoadedDefault, false))
				DefaultOut = std::move(LoadedDefault);
		}
		const json_value *pPresets = json_object_get(pRoot, "presets");
		if(pPresets == nullptr || pPresets->type != json_array)
			return false;
		for(unsigned Index = 0; Index < pPresets->u.array.length && vOut.size() < (size_t)MAX_PRESET_COUNT; ++Index)
		{
			SServerBrowserFilterPreset Preset;
			if(!ReadJsonPreset(pPresets->u.array.values[Index], Preset, true))
				continue;
			bool Duplicate = false;
			for(const auto &Existing : vOut)
			{
				if(str_comp_nocase(Existing.m_Name.c_str(), Preset.m_Name.c_str()) == 0)
				{
					Duplicate = true;
					break;
				}
			}
			if(!Duplicate)
				vOut.push_back(std::move(Preset));
		}
		return true;
	}

	inline bool DeserializePresets(const char *pJson, SServerBrowserFilterPreset &DefaultOut, std::vector<SServerBrowserFilterPreset> &vOut)
	{
		vOut.clear();
		DefaultOut = MakeDefaultPreset();
		if(pJson == nullptr || pJson[0] == '\0')
			return true;
		json_value *pRoot = JsonParse(pJson, str_length(pJson));
		if(pRoot == nullptr)
			return false;
		const bool Ok = ParsePresetsRoot(pRoot, DefaultOut, vOut);
		json_value_free(pRoot);
		if(!Ok)
		{
			DefaultOut = MakeDefaultPreset();
			vOut.clear();
		}
		return Ok;
	}
}

#endif
