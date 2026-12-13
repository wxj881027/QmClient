#include "auto_tile.h"

#include <base/hash.h>
#include <base/io.h>

#include <engine/storage.h>

#include <charconv>
#include <cstdlib>
#include <memory>

namespace EditorAutoTile
{
	std::string Serialize(const SRecipe &Recipe)
	{
		const auto &Grid = Recipe.m_Grid;
		std::string Result = "QmAutoTile 1";
		const auto Add = [&](int Value) {
			Result += ' ';
			Result += std::to_string(Value);
		};
		Add(Grid.m_Columns);
		Add(Grid.m_Rows);
		Add(Grid.m_Native);
		for(const auto &Pattern : Recipe.m_aPatterns)
		{
			Result += '\n';
			for(int Cell : Pattern.m_aSlots)
				Add(Cell);
			for(const auto &Rule : Pattern.m_aRules)
			{
				Add(Rule.m_Cell);
				Add(Rule.m_Same);
				Add(Rule.m_Different);
			}
		}
		return Result + '\n';
	}

	std::optional<SRecipe> Parse(std::string_view Text)
	{
		if(Text.size() > MAX_PRESET_SIZE || !Text.starts_with("QmAutoTile "))
			return std::nullopt;
		Text.remove_prefix(sizeof("QmAutoTile ") - 1);
		const auto Trim = [&]() {
			while(!Text.empty() && (Text.front() == ' ' || Text.front() == '\r' || Text.front() == '\n' || Text.front() == '\t'))
				Text.remove_prefix(1);
		};
		const auto Read = [&](int &Value) {
			Trim();
			if(Text.empty())
				return false;
			const auto [pEnd, Error] = std::from_chars(Text.data(), Text.data() + Text.size(), Value);
			if(Error != std::errc{})
				return false;
			Text.remove_prefix(pEnd - Text.data());
			return Text.empty() || Text.front() == ' ' || Text.front() == '\r' || Text.front() == '\n' || Text.front() == '\t';
		};
		SRecipe Result;
		int Version, Native;
		if(!Read(Version) || Version != 1 || !Read(Result.m_Grid.m_Columns) || !Read(Result.m_Grid.m_Rows) || !Read(Native) || (Native != 0 && Native != 1))
			return std::nullopt;
		Result.m_Grid.m_Native = Native != 0;
		for(auto &Pattern : Result.m_aPatterns)
		{
			for(int &Cell : Pattern.m_aSlots)
				if(!Read(Cell))
					return std::nullopt;
			for(auto &Rule : Pattern.m_aRules)
			{
				int Same, Different;
				if(!Read(Rule.m_Cell) || !Read(Same) || !Read(Different) || Same < 0 || Same > 255 || Different < 0 || Different > 255)
					return std::nullopt;
				Rule.m_Same = (uint8_t)Same;
				Rule.m_Different = (uint8_t)Different;
			}
		}
		Trim();
		if(!Text.empty() || !ValidRecipe(Result))
			return std::nullopt;
		return Result;
	}

	// 图像名来自地图，不能直接拼进文件名。游戏层与普通层的预设独立保存。
	static std::string PresetPath(std::string_view Name, bool Game)
	{
		char aKey[SHA256_MAXSTRSIZE];
		sha256_str(sha256(Name.data(), Name.size()), aKey, sizeof(aKey));
		return std::string("editor/automap/") + aKey + (Game ? ".game.qmtile" : ".outline.qmtile");
	}

	bool SavePreset(IStorage &Storage, std::string_view Name, bool Game, const SRecipe &Recipe)
	{
		if(Name.empty() || !ValidRecipe(Recipe))
			return false;
		const auto Path = PresetPath(Name, Game);
		const auto Temp = Path + ".tmp";
		const auto Text = Serialize(Recipe);
		if(Text.size() > MAX_PRESET_SIZE)
			return false;
		for(const char *pFolder : {"editor", "editor/automap"})
			if(!Storage.FolderExists(pFolder, IStorage::TYPE_SAVE) && !Storage.CreateFolder(pFolder, IStorage::TYPE_SAVE))
				return false;
		IOHANDLE File = Storage.OpenFile(Temp.c_str(), IOFLAG_WRITE, IStorage::TYPE_SAVE);
		if(!File)
			return false;
		const bool Written = io_write(File, Text.data(), (unsigned)Text.size()) == Text.size() && io_sync(File) == 0;
		const bool Closed = io_close(File) == 0;
		if(Written && Closed && Storage.RenameFile(Temp.c_str(), Path.c_str(), IStorage::TYPE_SAVE, false))
			return true;
		Storage.RemoveFile(Temp.c_str(), IStorage::TYPE_SAVE);
		return false;
	}

	std::optional<SRecipe> LoadPreset(IStorage &Storage, std::string_view Name, bool Game)
	{
		if(Name.empty())
			return std::nullopt;
		void *pData = nullptr;
		unsigned Length = 0;
		const auto Result = Storage.ReadFileCheckedBounded(PresetPath(Name, Game).c_str(), IStorage::TYPE_SAVE, &pData, &Length, MAX_PRESET_SIZE);
		const std::unique_ptr<void, decltype(&std::free)> pOwned(pData, &std::free);
		if(Result != IStorage::EReadFileResult::SUCCESS || !pData || Length > MAX_PRESET_SIZE)
			return std::nullopt;
		return Parse({static_cast<const char *>(pData), Length});
	}
}
