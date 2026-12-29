#include "map_difficulty_catalog.h"

#include "axiom_scores_data.h"
#include "bounded_file_reader.h"

#include <base/log.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/console.h>
#include <engine/engine.h>
#include <engine/http.h>
#include <engine/serverbrowser.h>
#include <engine/shared/jobs.h>
#include <engine/shared/json.h>
#include <engine/shared/jsonwriter.h>
#include <engine/shared/localization.h>
#include <engine/shared/qm_storage_layout.h>
#include <engine/sqlite.h>
#include <engine/storage.h>

#include <sqlite3.h>

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace
{
	constexpr const char *MAP_DIFFICULTY_SQL = "qmclient/map_difficulty.sql";
	constexpr size_t MAX_MAP_DIFFICULTY_SQL_BYTES = 2 * 1024 * 1024;
	constexpr unsigned MAX_DDNET_CACHE_BYTES = 2 * 1024 * 1024;
	constexpr size_t MAX_DDNET_ENTRIES = 4096;
	constexpr const char *AXIOM_CACHE_PATH = qm_storage::MAP_DIFFICULTY_CACHE_FILE;
	// 统一存档布局前的路径；迁移遇到内容冲突时会同时保留两份，这里负责并入缺失条目。
	constexpr const char *LEGACY_AXIOM_CACHE_PATH = "qmclient/axiom_map_difficulty.json";
	constexpr unsigned MAX_AXIOM_CACHE_BYTES = 2 * 1024 * 1024;
	constexpr size_t MAX_AXIOM_ENTRIES = 4096;

	class CScopedFile
	{
		IOHANDLE m_File;

	public:
		explicit CScopedFile(IOHANDLE File) :
			m_File(File) {}
		CScopedFile(const CScopedFile &) = delete;
		CScopedFile &operator=(const CScopedFile &) = delete;
		~CScopedFile() { Close(); }
		IOHANDLE Get() const { return m_File; }
		bool Close() { return !m_File || io_close(std::exchange(m_File, nullptr)) == 0; }
	};

	struct SCacheCandidate
	{
		IStorage &m_Storage;
		const char *m_pPath;
		bool m_Owned = false;

		~SCacheCandidate()
		{
			if(!m_Owned)
				return;
			try
			{
				m_Storage.RemoveFile(m_pPath, IStorage::TYPE_SAVE);
			}
			catch(...)
			{
				// 清理失败不能让原保存失败变成进程退出。
			}
		}
	};

	bool SaveCacheFile(IStorage &Storage, const char *pPath, const std::string &Json)
	{
		qm_storage::EnsureFolder(&Storage, qm_storage::CACHE_MAPS_DIR);
		char aTempPath[IO_MAX_PATH_LENGTH];
		str_format(aTempPath, sizeof(aTempPath), "%s.%d.tmp", pPath, pid());
		SCacheCandidate Candidate{Storage, aTempPath};
		CScopedFile File(Storage.OpenFile(aTempPath, IOFLAG_WRITE, IStorage::TYPE_SAVE));
		if(!File.Get())
			return false;
		Candidate.m_Owned = true;
		const bool Written = io_write(File.Get(), Json.data(), (unsigned)Json.size()) == Json.size();
		const bool Closed = File.Close();
		if(!Written || !Closed || !Storage.RenameFile(aTempPath, pPath, IStorage::TYPE_SAVE, false))
			return false;
		Candidate.m_Owned = false;
		return true;
	}

	void ReportLoadFailure(IConsole *pConsole) noexcept
	{
		try
		{
			log_warn("map_difficulty", "failed to load '%s'", MAP_DIFFICULTY_SQL);
		}
		catch(...)
		{
		}
		if(pConsole != nullptr)
		{
			try
			{
				pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "map_difficulty", "map difficulty SQL is unavailable or invalid");
			}
			catch(...)
			{
			}
		}
	}

	// 玩法只用于隔离同名地图，星级上限由 Axiom 公告自身决定。
	// Axiom 已把 Gores 的星级从 3 格改为 5 格，不能再用玩法硬编码上限。
	enum class EAxiomMode
	{
		NONE = -1,
		GORES = 0,
		AXRACE = 1,
	};

	EAxiomMode AxiomMode(const CServerInfo &Server)
	{
		if(str_comp_nocase(Server.m_aCommunityId, "axiom") != 0)
			return EAxiomMode::NONE;
		if(str_comp_nocase(Server.m_aGameType, "Gores") == 0)
			return EAxiomMode::GORES;
		if(str_comp_nocase(Server.m_aGameType, "AXRace") == 0)
			return EAxiomMode::AXRACE;
		const bool IsDdrace = str_comp_nocase(Server.m_aGameType, "DDNet") == 0 ||
				      str_comp_nocase(Server.m_aGameType, "DDRaceNetwork") == 0 ||
				      str_comp_nocase(Server.m_aGameType, "DDRace") == 0;
		if(IsDdrace && str_comp_nocase(Server.m_aCommunityType, "Gores") == 0)
			return EAxiomMode::GORES;
		if(IsDdrace && str_comp_nocase(Server.m_aCommunityType, "Other") == 0)
			return EAxiomMode::AXRACE;
		return EAxiomMode::NONE;
	}

	bool ValidField(const std::string &Value, size_t MaxLength)
	{
		return !Value.empty() && Value.size() <= MaxLength && str_utf8_check(Value.c_str()) &&
		       std::none_of(Value.begin(), Value.end(), [](unsigned char Ch) { return Ch < 0x20 || Ch == 0x7f; });
	}

	// DDNet 排行页公布的积分规则：分数 = 星数 × 倍率 + 基础分。未知玩法或不能整除时不猜星级。
	int DdnetStars(std::string_view Type, int Points)
	{
		struct SRule
		{
			std::string_view m_Type;
			int m_Multiplier;
			int m_Offset;
		};
		static constexpr SRule s_aRules[] = {
			{"Novice", 1, 0}, {"Moderate", 2, 5}, {"Brutal", 3, 15}, {"Insane", 4, 30},
			{"Dummy", 5, 5}, {"DDmaX", 4, 0}, {"Event", 4, 0}, {"Oldschool", 6, 0},
			{"Solo", 4, 0}, {"Race", 2, 0}};
		if(Type == "Fun" && Points == 0)
			return 0;
		if(Type.starts_with("DDmaX."))
			Type = "DDmaX";
		for(const auto &Rule : s_aRules)
		{
			if(Type != Rule.m_Type)
				continue;
			const int Value = Points - Rule.m_Offset;
			if(Value < 0 || Value % Rule.m_Multiplier != 0 || Value / Rule.m_Multiplier > 5)
				return -1;
			return Value / Rule.m_Multiplier;
		}
		return -1;
	}

	bool IsDdnetServer(const CServerInfo &Server)
	{
		const bool IsDdrace = str_comp_nocase(Server.m_aGameType, "DDNet") == 0 ||
				      str_comp_nocase(Server.m_aGameType, "DDRaceNetwork") == 0 ||
				      str_comp_nocase(Server.m_aGameType, "DDRace") == 0;
		return IsDdrace && str_comp_nocase(Server.m_aCommunityId, "axiom") != 0 &&
		       str_comp_nocase(Server.m_aCommunityId, "kog") != 0 && str_find_nocase(Server.m_aCommunityType, "gores") == nullptr;
	}

	bool ParseDdnetEntry(const json_value *pRoot, CQmMapDifficultyCatalog::SEntry &Entry)
	{
		if(!pRoot || pRoot->type != json_object)
			return false;
		const auto *pName = json_object_get(pRoot, "name");
		const auto *pType = json_object_get(pRoot, "type");
		const auto *pDifficulty = json_object_get(pRoot, "difficulty");
		const auto *pPoints = json_object_get(pRoot, "points");
		if(pName->type != json_string || pType->type != json_string || pDifficulty->type != json_integer ||
			pDifficulty->u.integer < 0 || pDifficulty->u.integer > 5)
			return false;
		// ddnet.org 的 maps 接口已经带 points；旧缓存没有该字段时保持 -1。
		if(pPoints->type == json_integer)
		{
			// -1 是「目录尚未提供分数」的缓存哨兵；其余负数视为损坏。
			if(pPoints->u.integer < -1 || pPoints->u.integer > std::numeric_limits<int>::max())
				return false;
			Entry.m_Points = (int)pPoints->u.integer;
		}
		else if(pPoints->type != json_none && pPoints->type != json_null)
			return false;
		Entry.m_MapName.assign(pName->u.string.ptr, pName->u.string.length);
		Entry.m_Category.assign(pType->u.string.ptr, pType->u.string.length);
		Entry.m_Stars = (int)pDifficulty->u.integer;
		return ValidField(Entry.m_MapName, MAX_MAP_LENGTH - 1) && ValidField(Entry.m_Category, 64);
	}

	bool MotdField(std::string_view Motd, std::string_view Prefix, std::string &Out)
	{
		bool Found = false;
		while(!Motd.empty())
		{
			const size_t End = Motd.find('\n');
			std::string_view Line = Motd.substr(0, End);
			const size_t Start = Line.find_first_not_of(" \t\r");
			if(Start != std::string_view::npos)
				Line.remove_prefix(Start);
			if(Line.substr(0, Prefix.size()) == Prefix)
			{
				if(Found)
					return false;
				Line.remove_prefix(Prefix.size());
				const size_t Last = Line.find_last_not_of(" \t\r");
				Out = Line.substr(0, Last == std::string_view::npos ? 0 : Last + 1);
				Found = true;
			}
			if(End == std::string_view::npos)
				break;
			Motd.remove_prefix(End + 1);
		}
		return Found;
	}

	bool IsStarGlyph(int Codepoint)
	{
		return Codepoint == 0x2605 || Codepoint == 0x2606 || Codepoint == 0x2730;
	}

	// 只接受 3 格或 5 格星制；实心星必须全部排在空心星之前。
	bool ParseStars(std::string_view Text, int &Stars, int &MaxStars)
	{
		const char *pCursor = Text.data();
		const char *pEnd = Text.data() + Text.size();
		int Total = 0;
		int Filled = 0;
		bool EmptySeen = false;
		while(pCursor < pEnd)
		{
			const char *pBefore = pCursor;
			const int Codepoint = str_utf8_decode(&pCursor);
			if(pCursor <= pBefore)
				return false;
			if(Codepoint == 0x2605)
			{
				if(EmptySeen)
					return false;
				++Filled;
			}
			else if(Codepoint == 0x2606 || Codepoint == 0x2730)
			{
				EmptySeen = true;
			}
			else
			{
				return false;
			}
			if(++Total > 5)
				return false;
		}
		if(Total != 3 && Total != 5)
			return false;
		Stars = Filled;
		MaxStars = Total;
		return true;
	}

	bool IsBlankCodepoint(int Codepoint)
	{
		return Codepoint == ' ' || Codepoint == '\t' || Codepoint == '\r' || Codepoint == 0x00a0 || Codepoint == 0x3000;
	}

	bool ParsePoints(std::string_view Text, int &Points)
	{
		while(!Text.empty() && (Text.front() == ' ' || Text.front() == '\t'))
			Text.remove_prefix(1);
		while(!Text.empty() && (Text.back() == ' ' || Text.back() == '\t'))
			Text.remove_suffix(1);
		if(Text.empty())
			return false;
		int64_t Value = 0;
		for(const char Character : Text)
		{
			if(Character < '0' || Character > '9')
				return false;
			Value = Value * 10 + (Character - '0');
			if(Value > std::numeric_limits<int>::max())
				return false;
		}
		Points = (int)Value;
		return true;
	}

	// 新公告写成「难度：疯狂  ★★★✰✰」，类别与星级之间可能有多个空格。
	bool ParseCombinedDifficulty(std::string_view Text, std::string &Category, int &Stars, int &MaxStars)
	{
		size_t CategoryStart = std::string_view::npos;
		size_t CategoryEnd = 0;
		size_t StarOffset = std::string_view::npos;
		for(size_t Offset = 0; Offset < Text.size();)
		{
			const char *pCursor = Text.data() + Offset;
			const char *pBefore = pCursor;
			const int Codepoint = str_utf8_decode(&pCursor);
			if(pCursor <= pBefore)
				return false;
			if(IsStarGlyph(Codepoint))
			{
				StarOffset = Offset;
				break;
			}
			if(!IsBlankCodepoint(Codepoint))
			{
				if(CategoryStart == std::string_view::npos)
					CategoryStart = Offset;
				CategoryEnd = (size_t)(pCursor - Text.data());
			}
			Offset = (size_t)(pCursor - Text.data());
		}
		if(StarOffset == std::string_view::npos || CategoryStart == std::string_view::npos)
			return false;
		std::string ParsedCategory(Text.substr(CategoryStart, CategoryEnd - CategoryStart));
		if(!ValidField(ParsedCategory, 64))
			return false;
		if(!ParseStars(Text.substr(StarOffset), Stars, MaxStars))
			return false;
		Category = std::move(ParsedCategory);
		return true;
	}

	bool EntryLess(const CQmMapDifficultyCatalog::SEntry &A, const CQmMapDifficultyCatalog::SEntry &B)
	{
		const int MapCompare = str_comp_nocase(A.m_MapName.c_str(), B.m_MapName.c_str());
		return MapCompare != 0 ? MapCompare < 0 : str_comp_nocase(A.m_Category.c_str(), B.m_Category.c_str()) < 0;
	}

	bool SameMap(const CQmMapDifficultyCatalog::SEntry &Entry, const char *pMapName)
	{
		return pMapName != nullptr && str_comp_nocase(Entry.m_MapName.c_str(), pMapName) == 0;
	}
}

const char *CQmMapDifficultyCatalog::SEntry::StarLabel() const
{
	static constexpr const char *s_apFive[] = {"☆☆☆☆☆", "★☆☆☆☆", "★★☆☆☆", "★★★☆☆", "★★★★☆", "★★★★★"};
	static constexpr const char *s_apThree[] = {"☆☆☆", "★☆☆", "★★☆", "★★★"};
	if(m_Stars < 0 || m_Stars > m_MaxStars)
		return "";
	if(m_MaxStars == 3)
		return s_apThree[m_Stars];
	return m_MaxStars == 5 ? s_apFive[m_Stars] : "";
}

const char *CQmMapDifficultyCatalog::SEntry::AxiomCategoryKey() const
{
	static constexpr const char *s_apKeys[] = {
		Localizable("Main", "Axiom map difficulty"),
		Localizable("Easy", "Axiom map difficulty"),
		Localizable("Hard", "Axiom map difficulty"),
		Localizable("Insane", "Axiom map difficulty"),
		Localizable("Extreme", "Axiom map difficulty"),
		Localizable("Train", "Axiom map difficulty"),
		Localizable("Mod", "Axiom map difficulty"),
		Localizable("Solo", "Axiom map difficulty"),
		Localizable("Brutal", "Axiom map difficulty"),
	};
	for(const char *pKey : s_apKeys)
	{
		if(str_comp_nocase(m_Category.c_str(), pKey) == 0)
			return pKey;
	}
	return nullptr;
}

void CQmMapDifficultyCatalog::SEntry::CellLabel(const char *pCategoryText, char *pOut, size_t OutSize) const
{
	if(pOut == nullptr || OutSize == 0)
		return;
	pOut[0] = '\0';
	const char *pStars = StarLabel();
	if(pStars[0] == '\0')
		return;
	if(pCategoryText == nullptr || pCategoryText[0] == '\0')
	{
		str_copy(pOut, pStars, (int)OutSize);
		return;
	}
	str_format(pOut, (int)OutSize, "%s %s", pCategoryText, pStars);
}

bool CQmMapDifficultyCatalog::RecordAxiomMotd(const CServerInfo &Server, const char *pMotd)
try
{
	const EAxiomMode Mode = AxiomMode(Server);
	if(Mode == EAxiomMode::NONE || pMotd == nullptr || str_length(pMotd) > 4096 || !str_utf8_check(pMotd))
		return false;
	const std::string_view Motd(pMotd);
	// 旧公告标题为「当前地图信息」，新公告标题为「当前地图」，共同前缀足以覆盖两者。
	if(Motd.find("Axiom") == std::string_view::npos || Motd.find("当前地图") == std::string_view::npos)
		return false;

	SEntry Entry;
	std::string Difficulty;
	std::string Category;
	std::string Stars;
	if(!MotdField(Motd, "│ 地图：", Entry.m_MapName) || !ValidField(Entry.m_MapName, MAX_MAP_LENGTH - 1))
		return false;

	// 新格式把类别和星级合并到「难度」一行，旧格式分为「类型」和「星级」两行。
	// 一份公告里只能出现其中一种，混用或缺失都视为不可信。
	const bool HasCombined = MotdField(Motd, "│ 难度：", Difficulty);
	const bool HasCategory = MotdField(Motd, "│ 类型：", Category);
	const bool HasStars = MotdField(Motd, "│ 星级：", Stars);
	if(HasCombined == (HasCategory || HasStars))
		return false;
	if(HasCombined)
	{
		if(!ParseCombinedDifficulty(Difficulty, Entry.m_Category, Entry.m_Stars, Entry.m_MaxStars))
			return false;
	}
	else
	{
		if(!HasCategory || !HasStars || !ValidField(Category, 64) ||
			!ParseStars(Stars, Entry.m_Stars, Entry.m_MaxStars))
			return false;
		Entry.m_Category = std::move(Category);
	}

	// 公告同时带官方分数；缺失时保留 -1，由 API 补查。
	std::string PointsText;
	if(MotdField(Motd, "│ 分数：", PointsText) && !ParsePoints(PointsText, Entry.m_Points))
		return false;

	// 首次连接或地图仍在下载时，当前地图名可能为空或仍是上一张图；
	// 此时信任已验证社区的公告，已知地图名时仍要求与公告一致。
	if(Server.m_aMap[0] != '\0' && Entry.m_MapName != Server.m_aMap)
		return false;
	return StoreAxiomEntry((int)Mode, std::move(Entry));
}
catch(const std::bad_alloc &)
{
	return false;
}
catch(const std::length_error &)
{
	return false;
}

bool CQmMapDifficultyCatalog::StoreAxiomEntry(int ModeId, SEntry Entry)
try
{
	const auto Key = std::make_pair(ModeId, Entry.m_MapName);
	const auto It = m_AxiomEntries.find(Key);
	if(It != m_AxiomEntries.end() && Entry.m_Points < 0)
		Entry.m_Points = It->second.m_Points;
	if(It != m_AxiomEntries.end() && It->second.m_Stars == Entry.m_Stars &&
		It->second.m_MaxStars == Entry.m_MaxStars && It->second.m_Points == Entry.m_Points &&
		It->second.m_Category == Entry.m_Category)
		return false;
	if(It == m_AxiomEntries.end() && m_AxiomEntries.size() >= MAX_AXIOM_ENTRIES)
		return false;
	m_AxiomEntries.insert_or_assign(Key, std::move(Entry));
	m_AxiomCache.Changed();
	++m_Revision;
	return true;
}
catch(const std::bad_alloc &)
{
	return false;
}
catch(const std::length_error &)
{
	return false;
}

namespace
{
	int RecordMode(const std::string &) { return 0; }
	int RecordMode(const std::pair<int, std::string> &Key) { return Key.first; }
	int RecordMode(int Mode) { return Mode; }

	template<typename TEntries>
	std::string SerializeRecords(bool Axiom, const TEntries &Entries)
	{
		CJsonStringWriter Writer;
		Writer.BeginObject();
		Writer.WriteAttribute("version");
		Writer.WriteIntValue(Axiom ? 2 : 1);
		Writer.WriteAttribute("entries");
		Writer.BeginArray();
		for(const auto &[Key, Entry] : Entries)
		{
			Writer.BeginObject();
			if(Axiom)
			{
				Writer.WriteAttribute("mode");
				Writer.WriteStrValue(RecordMode(Key) == (int)EAxiomMode::GORES ? "Gores" : "AXRace");
			}
			Writer.WriteAttribute(Axiom ? "map" : "name");
			Writer.WriteStrValue(Entry.m_MapName.c_str());
			Writer.WriteAttribute(Axiom ? "category" : "type");
			Writer.WriteStrValue(Entry.m_Category.c_str());
			Writer.WriteAttribute(Axiom ? "stars" : "difficulty");
			Writer.WriteIntValue(Entry.m_Stars);
			if(Axiom)
			{
				Writer.WriteAttribute("max_stars");
				Writer.WriteIntValue(Entry.m_MaxStars);
			}
			Writer.WriteAttribute("points");
			Writer.WriteIntValue(Entry.m_Points);
			Writer.EndObject();
		}
		Writer.EndArray();
		Writer.EndObject();
		return Writer.GetOutputString();
	}
}

class CQmMapDifficultyCatalog::CCacheWrite final : public IJob
{
	IStorage *m_pStorage;
	const bool m_Axiom;
	SCacheState::TRecords m_vRecords;
	std::mutex m_Mutex;
	bool m_Success = false;

	void Run() override { Finish(); }

public:
	CCacheWrite(IStorage &Storage, bool Axiom, SCacheState::TRecords &&vRecords) :
		IJob(EPriority::BACKGROUND),
		m_pStorage(&Storage),
		m_Axiom(Axiom),
		m_vRecords(std::move(vRecords))
	{
	}

	// 退出时池可能已经停接任务。同步接手尚未开始的写入，迟到的工作线程不再访问存储。
	bool Finish()
	{
		const std::lock_guard Lock(m_Mutex);
		if(auto *pStorage = std::exchange(m_pStorage, nullptr))
		{
			const auto vRecords = std::move(m_vRecords);
			try
			{
				const std::string Json = SerializeRecords(m_Axiom, vRecords);
				m_Success = Json.size() <= (m_Axiom ? MAX_AXIOM_CACHE_BYTES : MAX_DDNET_CACHE_BYTES) &&
					    SaveCacheFile(*pStorage, m_Axiom ? AXIOM_CACHE_PATH : qm_storage::DDNET_MAP_DIFFICULTY_CACHE_FILE, Json);
			}
			catch(...)
			{
				m_Success = false;
			}
		}
		return m_Success;
	}
};

void CQmMapDifficultyCatalog::SCacheState::Changed()
{
	m_Dirty = true;
	m_ChangedDuringSave = m_pWrite != nullptr;
	// 已捕获的记录可能被更改，下一轮从头覆盖并复用字符串空间。
	m_Captured = 0;
}

bool CQmMapDifficultyCatalog::SCacheState::Drain()
{
	m_Captured = 0;
	m_vRecords.clear();
	if(!m_pWrite)
		return false;
	const bool Saved = m_pWrite->Finish();
	m_pWrite.reset();
	if(Saved && !m_ChangedDuringSave)
		m_Dirty = false;
	return !m_Dirty;
}

template<typename TMap>
void CQmMapDifficultyCatalog::SCacheState::Poll(const TMap &Entries, IStorage &Storage, IEngine &Engine, int64_t Now)
{
	if(!m_Dirty)
		return;
	constexpr bool Axiom = std::is_same_v<TMap, TAxiomEntryMap>;
	const auto Failed = [&] {
		m_NextSave = Now + 10 * time_freq();
		log_warn("map_difficulty", "could not save %s map difficulty cache", Axiom ? "Axiom" : "DDNet");
	};
	if(m_pWrite)
	{
		if(!m_pWrite->Finished())
			return;
		// 只有退出时可以接手写盘。异步任务未执行就被撤回的情形保留待写状态。
		const bool Saved = m_pWrite->State() == IJob::STATE_DONE && m_pWrite->Finish();
		m_pWrite.reset();
		if(!Saved)
		{
			Failed();
			return;
		}
		if(!m_ChangedDuringSave)
		{
			m_Dirty = false;
			return;
		}
	}
	if(Now < m_NextSave)
		return;
	try
	{
		// 不跨帧借用目录节点，按上一条记录的有序键恢复，整批始终属于同一次修订。
		constexpr size_t SLICE = 64;
		auto It = Entries.begin();
		if(!m_Captured)
			m_vRecords.reserve(Entries.size());
		else
		{
			if constexpr(Axiom)
				It = Entries.upper_bound(std::make_pair(m_vRecords[m_Captured - 1].first, std::string_view(m_ResumeKey)));
			else
				It = Entries.upper_bound(m_ResumeKey);
		}
		size_t Count = m_Captured;
		for(size_t i = 0; i < SLICE && It != Entries.end(); ++i, ++It, ++Count)
		{
			const auto &[Key, Entry] = *It;
			if(Count < m_vRecords.size())
			{
				m_vRecords[Count].first = RecordMode(Key);
				m_vRecords[Count].second = Entry;
			}
			else
				m_vRecords.emplace_back(RecordMode(Key), Entry);
		}
		if(It != Entries.end())
		{
			// 接口返回的显示名可能与查询键大小写不同。只使用目录的原始键续读。
			--It;
			if constexpr(Axiom)
				m_ResumeKey = It->first.second;
			else
				m_ResumeKey = It->first;
			m_Captured = Count;
			return;
		}
		m_vRecords.resize(Count);
		m_Captured = 0;
		auto pWrite = std::make_shared<CCacheWrite>(Storage, Axiom, std::move(m_vRecords));
		if(Engine.TryAddJob(pWrite))
		{
			m_ChangedDuringSave = false;
			m_pWrite = std::move(pWrite);
			m_NextSave = Now + 10 * time_freq();
			return;
		}
	}
	catch(...)
	{
		// 未入队时磁盘仍是原文件。稍后从最新目录继续。
	}
	Failed();
}

CQmMapDifficultyCatalog::~CQmMapDifficultyCatalog()
{
	m_DdnetCache.Drain();
	m_AxiomCache.Drain();
}

void CQmMapDifficultyCatalog::PollCacheWrites(IStorage &Storage, IEngine &Engine, int64_t Now)
{
	m_DdnetCache.Poll(m_DdnetEntries, Storage, Engine, Now);
	m_AxiomCache.Poll(m_AxiomEntries, Storage, Engine, Now);
}

void CQmMapDifficultyCatalog::RequestAxiomCacheWrite()
{
	m_AxiomCache.m_NextSave = 0;
}

CQmMapDifficultyCatalog::CQmMapDifficultyCatalog(TRequestFactory CreateRequest) :
	m_CreateRequest(CreateRequest ? CreateRequest : HttpGet)
{
}

bool CQmMapDifficultyCatalog::SDdnetKeyLess::operator()(std::string_view A, std::string_view B) const
{
	// 不能把 data() 直接喂给 str_comp_nocase_num：string_view 不保证以 '\0' 结尾，
	// 这里按字节逐位比较（与 str_comp_nocase_num 的 ASCII 大小写规则一致）。
	const size_t Length = std::min(A.size(), B.size());
	for(size_t Index = 0; Index < Length; ++Index)
	{
		const int CharA = str_utf8_tolower_codepoint((unsigned char)A[Index]);
		const int CharB = str_utf8_tolower_codepoint((unsigned char)B[Index]);
		if(CharA != CharB)
			return CharA < CharB;
	}
	return A.size() < B.size();
}

class CQmMapDifficultyCatalog::CRatingsJob final : public IJob
{
	std::shared_ptr<IHttpRequest> m_pRequest;

	void Run() override
	{
		try
		{
			if(State() == STATE_ABORTED)
				return;
			std::unique_ptr<json_value, decltype(&json_value_free)> pRoot(m_pRequest->ResultJson(), json_value_free);
			m_pRequest.reset();
			if(State() == STATE_ABORTED || !pRoot || pRoot->type != json_object)
				return;
			const json_value *pTypes = json_object_get(pRoot.get(), "types");
			if(pTypes->type != json_object || pTypes->u.object.length > 64)
				return;
			size_t Count = 0;
			for(unsigned i = 0; i < pTypes->u.object.length; ++i)
			{
				const auto &Type = pTypes->u.object.values[i];
				const json_value *pMaps = json_object_get(Type.value, "maps");
				if(pMaps->type != json_object || pMaps->u.object.length > MAX_DDNET_ENTRIES - Count)
					return;
				Count += pMaps->u.object.length;
			}
			m_vEntries.reserve(Count);
			for(unsigned i = 0; i < pTypes->u.object.length; ++i)
			{
				const auto &Type = pTypes->u.object.values[i];
				const std::string Category(Type.name, Type.name_length);
				if(!ValidField(Category, 64))
					return;
				const json_value *pMaps = json_object_get(Type.value, "maps");
				for(unsigned j = 0; j < pMaps->u.object.length; ++j)
				{
					if((j & 255u) == 0 && State() == STATE_ABORTED)
						return;
					const auto &Map = pMaps->u.object.values[j];
					const json_value *pPoints = json_object_get(Map.value, "points");
					// 同一批里混有残缺记录时，不能用剩下的几张图覆盖之前的完整评分。
					if(pPoints->type != json_integer || pPoints->u.integer < 0 || pPoints->u.integer > 10000)
						return;
					const int Points = static_cast<int>(pPoints->u.integer);
					const int Stars = DdnetStars(Category, Points);
					if(Stars < 0 || Map.name_length >= MAX_MAP_LENGTH)
						continue;
					SEntry Entry{std::string(Map.name, Map.name_length), Category, Stars, 5, Points};
					if(ValidField(Entry.m_MapName, MAX_MAP_LENGTH - 1))
						m_vEntries.push_back(std::move(Entry));
				}
			}
			if(State() == STATE_ABORTED)
				return;
			std::sort(m_vEntries.begin(), m_vEntries.end(), [](const SEntry &A, const SEntry &B) { return A.m_MapName < B.m_MapName; });
			// 同名出现在多个分类时整批保留上次结果，避免发布互相矛盾的评级。
			m_Success = !m_vEntries.empty() && std::adjacent_find(m_vEntries.begin(), m_vEntries.end(), [](const SEntry &A, const SEntry &B) {
				return A.m_MapName == B.m_MapName;
			}) == m_vEntries.end();
		}
		catch(...)
		{
			m_Success = false;
		}
	}

public:
	explicit CRatingsJob(std::shared_ptr<IHttpRequest> pRequest) :
		IJob(EPriority::BACKGROUND),
		m_pRequest(std::move(pRequest))
	{
		Abortable(true);
	}
	std::vector<SEntry> m_vEntries;
	bool m_Success = false;
};

bool CQmMapDifficultyCatalog::PollCompleted(IEngine &Engine, CQmAxiomRequestBudget &Budget, int64_t Now)
{
	if(!m_Completed.Take())
		return false;
	bool Changed = PollDdnetRequests(Now);
	Changed |= PollDdnetRatings(Engine);
	Changed |= PollAxiomRequests(Budget, Now);
	return Changed;
}

void CQmMapDifficultyCatalog::RequestDdnetRatings(IHttp &Http, int64_t Now, bool Refresh)
{
	if(Now < (Refresh ? m_NextRatingsRefresh : m_NextRatingsRequest) || m_pRatingsRequest || m_pRatingsJob)
		return;
	m_NextRatingsRefresh = Now + 3 * time_freq();
	m_NextRatingsRequest = Now + 60 * time_freq();
	try
	{
		// 公开的默认玩家页包含全服地图积分。固定使用公共地址，只读取 types，既不上传本地昵称也不逐图请求。
		m_pRatingsRequest = m_CreateRequest("https://ddnet.org/players/?json2=nameless%20tee");
		if(!m_pRatingsRequest)
			return;
		m_pRatingsRequest->Timeout({5000, 15000, 1024, 10});
		m_pRatingsRequest->MaxResponseSize(MAX_DDNET_CACHE_BYTES);
		m_pRatingsRequest->LogProgress(HTTPLOG::NONE);
		m_pRatingsRequest->NotifyOnCompletion(m_Completed.Signal());
		Http.Run(m_pRatingsRequest);
	}
	catch(...)
	{
		m_pRatingsRequest.reset();
	}
}

bool CQmMapDifficultyCatalog::PollDdnetRatings(IEngine &Engine)
{
	if(m_pRatingsRequest && m_pRatingsRequest->Done())
	{
		if(m_pRatingsRequest->State() == EHttpState::DONE && m_pRatingsRequest->CompletedStatusCode() == 200)
		{
			try
			{
				auto pJob = std::make_shared<CRatingsJob>(m_pRatingsRequest);
				pJob->NotifyOnCompletion(m_Completed.Signal());
				if(Engine.TryAddJob(pJob))
					m_pRatingsJob = std::move(pJob);
			}
			catch(...)
			{
				// 内存或任务队列不可用时保留上次快照，等下一个刷新窗口。
			}
		}
		m_pRatingsRequest.reset();
	}
	if(!m_pRatingsJob || !m_pRatingsJob->Finished())
		return false;
	auto pJob = std::move(m_pRatingsJob);
	if(pJob->State() != IJob::STATE_DONE || !pJob->m_Success || pJob->m_vEntries == m_vRatings)
		return false;
	m_vRatings.swap(pJob->m_vEntries);
	++m_RatingsRevision;
	++m_Revision;
	return true;
}

const CQmMapDifficultyCatalog::SEntry *CQmMapDifficultyCatalog::CurrentDdnetRating(std::string_view Map) const
{
	const auto It = std::lower_bound(m_vRatings.begin(), m_vRatings.end(), Map, [](const SEntry &Entry, std::string_view Name) {
		return Entry.m_MapName < Name;
	});
	return It != m_vRatings.end() && It->m_MapName == Map ? &*It : nullptr;
}

void CQmMapDifficultyCatalog::RequestDdnetDifficulty(const CServerInfo &Server, IHttp &Http, int64_t Now)
{
	if(Now < m_NextDdnetRequestTime || m_DdnetRequests.size() >= 2 || m_DdnetEntries.size() >= MAX_DDNET_ENTRIES ||
		!IsDdnetServer(Server) || Server.m_aMap[0] == '\0' || Find(Server.m_aMap) || m_DdnetRequests.contains(Server.m_aMap))
		return;
	auto Retry = m_DdnetRetryAfter.find(Server.m_aMap);
	if(Retry != m_DdnetRetryAfter.end() && Now < Retry->second)
		return;
	// 多个房间共用地图查询；每秒最多开始一次，失败准备也占用本次额度。
	m_NextDdnetRequestTime = Now + time_freq();
	std::shared_ptr<IHttpRequest> pRequest;
	try
	{
		if(Retry == m_DdnetRetryAfter.end())
		{
			if(m_DdnetRetryAfter.size() >= MAX_DDNET_ENTRIES)
				m_DdnetRetryAfter.erase(m_DdnetRetryAfter.begin());
			Retry = m_DdnetRetryAfter.try_emplace(Server.m_aMap, 0).first;
		}
		auto RetryNode = m_DdnetRetryAfter.extract(Retry);
		if(!ValidField(RetryNode.key(), MAX_MAP_LENGTH - 1))
			return;
		char aEscaped[MAX_MAP_LENGTH * 3];
		EscapeUrl(aEscaped, RetryNode.key().c_str());
		char aUrl[1024];
		str_format(aUrl, sizeof(aUrl), "https://ddnet.org/maps/?json=%s", aEscaped);
		pRequest = m_CreateRequest(aUrl);
		if(!pRequest)
			return;
		pRequest->Timeout({3000, 8000, 0, 0});
		pRequest->MaxResponseSize(2 * 1024 * 1024);
		pRequest->LogProgress(HTTPLOG::NONE);
		const auto [Pending, Inserted] = m_DdnetRequests.try_emplace(RetryNode.key());
		if(!Inserted)
			return;
		Pending->second = {pRequest, std::move(RetryNode)};
		pRequest->NotifyOnCompletion(m_Completed.Signal());
		Http.Run(pRequest);
		return;
	}
	catch(const std::bad_alloc &)
	{
	}
	catch(const std::length_error &)
	{
	}
	// 只移除本次提交，保留同步回调期间登记的其他请求。
	if(pRequest)
	{
		pRequest->Abort();
		const auto Pending = std::find_if(m_DdnetRequests.begin(), m_DdnetRequests.end(), [&](const auto &Entry) {
			return Entry.second.m_pRequest == pRequest;
		});
		if(Pending != m_DdnetRequests.end())
			m_DdnetRequests.erase(Pending);
	}
}

bool CQmMapDifficultyCatalog::RecordDdnetResponse(const std::string &Map, const IHttpRequest &Request)
try
{
	std::unique_ptr<json_value, decltype(&json_value_free)> pRoot(Request.ResultJson(), json_value_free);
	SEntry Entry;
	if(!ParseDdnetEntry(pRoot.get(), Entry) || str_comp_nocase(Entry.m_MapName.c_str(), Map.c_str()) != 0)
		return false;
	if(m_DdnetEntries.size() >= MAX_DDNET_ENTRIES)
		return false;
	m_DdnetEntries.insert_or_assign(Map, std::move(Entry));
	m_DdnetCache.Changed();
	++m_Revision;
	return true;
}
catch(const std::bad_alloc &)
{
	return false;
}
catch(const std::length_error &)
{
	return false;
}

bool CQmMapDifficultyCatalog::PollDdnetRequests(int64_t Now)
{
	bool Changed = false;
	for(auto It = m_DdnetRequests.begin(); It != m_DdnetRequests.end();)
	{
		if(!It->second.m_pRequest->Done())
		{
			++It;
			continue;
		}
		auto Completed = m_DdnetRequests.extract(It++);
		const auto &Request = *Completed.mapped().m_pRequest;
		const int Code = Request.CompletedStatusCode();
		if(Code == 429)
			m_NextDdnetRequestTime = std::max(m_NextDdnetRequestTime, Now + 60 * time_freq());
		if(Code == 200 && Request.State() == EHttpState::DONE && RecordDdnetResponse(Completed.key(), Request))
			Changed = true;
		else
		{
			if(m_DdnetRetryAfter.size() >= MAX_DDNET_ENTRIES)
				m_DdnetRetryAfter.erase(m_DdnetRetryAfter.begin());
			auto &RetryNode = Completed.mapped().m_RetryNode;
			RetryNode.mapped() = Now + (Code == 404 ? 600 : 30) * time_freq();
			m_DdnetRetryAfter.insert(std::move(RetryNode));
		}
	}
	return Changed;
}

void CQmMapDifficultyCatalog::CancelDdnetRequests()
{
	if(m_pRatingsRequest)
		m_pRatingsRequest->Abort();
	m_pRatingsRequest.reset();
	if(m_pRatingsJob)
		m_pRatingsJob->Abort();
	m_pRatingsJob.reset();
	m_NextRatingsRequest = m_NextRatingsRefresh = 0;
	for(const auto &[Key, Request] : m_DdnetRequests)
		Request.m_pRequest->Abort();
	m_DdnetRequests.clear();
}

bool CQmMapDifficultyCatalog::LoadDdnetCacheJson(const char *pJson, size_t Length)
try
{
	if(!pJson || Length == 0 || Length > MAX_DDNET_CACHE_BYTES)
		return false;
	CJsonDocument Document;
	const auto *pRoot = Document.Parse(pJson, Length, 0);
	if(!pRoot || pRoot->type != json_object)
		return false;
	const auto *pVersion = json_object_get(pRoot, "version");
	const auto *pEntries = json_object_get(pRoot, "entries");
	if(pVersion->type != json_integer || pVersion->u.integer != 1 || pEntries->type != json_array ||
		pEntries->u.array.length > MAX_DDNET_ENTRIES)
		return false;
	TDdnetEntryMap Entries;
	for(unsigned i = 0; i < pEntries->u.array.length; ++i)
	{
		SEntry Entry;
		if(!ParseDdnetEntry(pEntries->u.array.values[i], Entry))
			return false;
		const std::string Key = Entry.m_MapName;
		if(!Entries.emplace(Key, std::move(Entry)).second)
			return false;
	}
	m_DdnetCache.Drain();
	m_DdnetCache = {};
	m_DdnetEntries.swap(Entries);
	++m_Revision;
	return true;
}
catch(const std::bad_alloc &)
{
	return false;
}
catch(const std::length_error &)
{
	return false;
}

std::string CQmMapDifficultyCatalog::SerializeDdnetCache() const
{
	return SerializeRecords(false, m_DdnetEntries);
}

void CQmMapDifficultyCatalog::LoadDdnetCache(IStorage *pStorage)
try
{
	CQmCheckedFileData Cache;
	if(pStorage && Cache.Read(*pStorage, qm_storage::DDNET_MAP_DIFFICULTY_CACHE_FILE, IStorage::TYPE_SAVE, MAX_DDNET_CACHE_BYTES) &&
		!LoadDdnetCacheJson(static_cast<const char *>(Cache.Data()), Cache.Size()))
		log_warn("map_difficulty", "ignoring invalid DDNet map cache");
}
catch(const std::bad_alloc &)
{
}
catch(const std::length_error &)
{
}

bool CQmMapDifficultyCatalog::SaveDdnetCache(IStorage *pStorage)
try
{
	if(!pStorage)
		return false;
	if(m_DdnetCache.Drain())
		return true;
	const std::string Json = SerializeDdnetCache();
	if(Json.size() > MAX_DDNET_CACHE_BYTES || !SaveCacheFile(*pStorage, qm_storage::DDNET_MAP_DIFFICULTY_CACHE_FILE, Json))
		return false;
	m_DdnetCache.m_Dirty = false;
	return true;
}
catch(const std::bad_alloc &)
{
	return false;
}
catch(const std::length_error &)
{
	return false;
}

void CQmMapDifficultyCatalog::RequestAxiomDifficulty(const CServerInfo &Server, IHttp &Http, CQmAxiomRequestBudget &Budget, const char *pApiKey, int64_t Now)
{
	if(m_AxiomRequests.size() >= 4 || m_AxiomEntries.size() >= MAX_AXIOM_ENTRIES)
		return;
	const EAxiomMode Mode = AxiomMode(Server);
	if(Mode == EAxiomMode::NONE || !Server.m_aMap[0])
		return;
	const auto Key = std::make_pair((int)Mode, std::string_view(Server.m_aMap));
	// 公告先到时只有类别/星级；分数仍要靠 API 补齐，不能因为已有条目就跳过。
	const auto Existing = m_AxiomEntries.find(Key);
	if((Existing != m_AxiomEntries.end() && Existing->second.m_Points >= 0) || m_AxiomRequests.contains(Key))
		return;
	auto Retry = m_AxiomRetryAfter.find(Key);
	if(Retry != m_AxiomRetryAfter.end() && Now < Retry->second)
		return;
	const bool HasApiKey = pApiKey && pApiKey[0];
	if(!Budget.TryStart(Now, HasApiKey))
		return;
	std::shared_ptr<IHttpRequest> pRequest;
	try
	{
		if(Retry == m_AxiomRetryAfter.end())
			Retry = m_AxiomRetryAfter.try_emplace(TAxiomKey{(int)Mode, Server.m_aMap}, 0).first;
		auto RetryNode = m_AxiomRetryAfter.extract(Retry);
		const EQmAxiomMode ApiMode = Mode == EAxiomMode::GORES ? EQmAxiomMode::GORES : EQmAxiomMode::AXRACE;
		const auto Url = QmBuildAxiomMapInfoUrl(RetryNode.key().second.c_str(), ApiMode);
		pRequest = m_CreateRequest(Url.c_str());
		if(!pRequest)
			return;
		pRequest->Timeout({3000, 8000, 0, 0});
		pRequest->MaxResponseSize(16 * 1024);
		pRequest->LogProgress(HTTPLOG::NONE);
		if(HasApiKey)
			pRequest->Header((std::string("Authorization: Bearer ") + pApiKey).c_str());
		const auto [Pending, Inserted] = m_AxiomRequests.try_emplace(RetryNode.key());
		if(!Inserted)
			return;
		Pending->second = {pRequest, std::move(RetryNode)};
		pRequest->NotifyOnCompletion(m_Completed.Signal());
		Http.Run(pRequest);
		return;
	}
	catch(const std::bad_alloc &)
	{
	}
	catch(const std::length_error &)
	{
	}

	// 提交过程中可能同步处理其他请求，只回收这一次登记。
	if(pRequest)
	{
		const auto Pending = std::find_if(m_AxiomRequests.begin(), m_AxiomRequests.end(), [&](const auto &Entry) {
			return Entry.second.m_pRequest == pRequest;
		});
		if(Pending != m_AxiomRequests.end())
			m_AxiomRequests.erase(Pending);
	}
}

bool CQmMapDifficultyCatalog::RecordAxiomResponse(const TAxiomKey &Key, const IHttpRequest &Request)
try
{
	constexpr int MaxStars = 5;
	std::unique_ptr<json_value, decltype(&json_value_free)> pRoot(Request.ResultJson(), json_value_free);
	if(!pRoot || pRoot->type != json_object)
		return false;
	const auto *pCode = json_object_get(pRoot.get(), "code");
	const auto *pData = json_object_get(pRoot.get(), "data");
	if(pCode->type != json_integer || pCode->u.integer != 200 || pData->type != json_object)
		return false;
	const auto *pMap = json_object_get(pData, "map");
	const auto *pStars = json_object_get(pData, "stars");
	const auto *pCategory = json_object_get(pData, "difficulty");
	const auto *pPoints = json_object_get(pData, "points");
	if(pMap->type != json_string || std::string_view(pMap->u.string.ptr, pMap->u.string.length) != Key.second ||
		pStars->type != json_integer || pStars->u.integer < 0 || pStars->u.integer > MaxStars || pCategory->type != json_string)
		return false;
	std::string Category(pCategory->u.string.ptr, pCategory->u.string.length);
	if(!ValidField(Key.second, MAX_MAP_LENGTH - 1) || !ValidField(Category, 64))
		return false;
	int Points = -1;
	if(pPoints->type == json_integer)
	{
		if(pPoints->u.integer < 0 || pPoints->u.integer > std::numeric_limits<int>::max())
			return false;
		Points = (int)pPoints->u.integer;
	}
	else if(pPoints->type != json_none && pPoints->type != json_null)
		return false;
	const auto Existing = m_AxiomEntries.find(Key);
	if(Existing != m_AxiomEntries.end())
	{
		// 公告先到时类别/星级已经是权威值；迟到的 API 响应只补分数。
		if(Existing->second.m_Points >= 0 || Points < 0)
			return false;
		Existing->second.m_Points = Points;
		m_AxiomCache.Changed();
		++m_Revision;
		return true;
	}
	return StoreAxiomEntry(Key.first, {Key.second, std::move(Category), (int)pStars->u.integer, MaxStars, Points});
}
catch(const std::bad_alloc &)
{
	return false;
}
catch(const std::length_error &)
{
	return false;
}

bool CQmMapDifficultyCatalog::PollAxiomRequests(CQmAxiomRequestBudget &Budget, int64_t Now)
{
	bool Changed = false;
	for(auto It = m_AxiomRequests.begin(); It != m_AxiomRequests.end();)
	{
		if(!It->second.m_pRequest->Done())
		{
			++It;
			continue;
		}
		auto Completed = m_AxiomRequests.extract(It++);
		const auto &Request = *Completed.mapped().m_pRequest;
		const int Code = Request.CompletedStatusCode();
		if(Code == 429)
			Budget.RateLimited(Now);
		const auto Existing = m_AxiomEntries.find(Completed.key());
		if(Existing != m_AxiomEntries.end() && Existing->second.m_Points >= 0)
			continue;
		if(Code == 200 && Request.State() == EHttpState::DONE && RecordAxiomResponse(Completed.key(), Request))
			Changed = true;
		else
		{
			if(m_AxiomRetryAfter.size() >= MAX_AXIOM_ENTRIES)
				m_AxiomRetryAfter.erase(m_AxiomRetryAfter.begin());
			int DelaySeconds = 30;
			if(Code == 404)
				DelaySeconds = 600;
			else if(Code == 429)
				DelaySeconds = 1;
			auto &RetryNode = Completed.mapped().m_RetryNode;
			RetryNode.mapped() = Now + DelaySeconds * time_freq();
			m_AxiomRetryAfter.insert(std::move(RetryNode));
		}
	}
	return Changed;
}

void CQmMapDifficultyCatalog::CancelAxiomRequests()
{
	for(const auto &[Key, Request] : m_AxiomRequests)
		Request.m_pRequest->Abort();
	m_AxiomRequests.clear();
}

bool CQmMapDifficultyCatalog::ParseAxiomCacheJson(const char *pJson, size_t Length, TAxiomEntryMap &Out) const
try
{
	if(pJson == nullptr || Length == 0 || Length > MAX_AXIOM_CACHE_BYTES)
		return false;
	CJsonDocument Document;
	const auto *pRoot = Document.Parse(pJson, Length, 0);
	if(!pRoot || pRoot->type != json_object)
		return false;
	const json_value *pVersion = json_object_get(pRoot, "version");
	const json_value *pEntries = json_object_get(pRoot, "entries");
	if(pVersion == nullptr || pEntries == nullptr || pVersion->type != json_integer ||
		(pVersion->u.integer != 1 && pVersion->u.integer != 2) ||
		pEntries->type != json_array || pEntries->u.array.length > MAX_AXIOM_ENTRIES)
		return false;
	// 版本 1 没有 max_stars，按旧规则还原上限；版本 2 保存公告自己的星制。
	const bool Legacy = pVersion->u.integer == 1;
	TAxiomEntryMap Entries;
	for(unsigned i = 0; i < pEntries->u.array.length; ++i)
	{
		const json_value *pItem = pEntries->u.array.values[i];
		if(pItem == nullptr || pItem->type != json_object)
			return false;
		const json_value *pMap = json_object_get(pItem, "map");
		const json_value *pCategory = json_object_get(pItem, "category");
		const json_value *pMode = json_object_get(pItem, "mode");
		const json_value *pStars = json_object_get(pItem, "stars");
		const json_value *pMaxStars = json_object_get(pItem, "max_stars");
		const json_value *pPoints = json_object_get(pItem, "points");
		if(pMap == nullptr || pCategory == nullptr || pMode == nullptr || pStars == nullptr ||
			pMap->type != json_string || pCategory->type != json_string ||
			pMode->type != json_string || pStars->type != json_integer)
			return false;
		if(!Legacy && (pMaxStars == nullptr || pMaxStars->type != json_integer))
			return false;

		const std::string Mode(pMode->u.string.ptr, pMode->u.string.length);
		int ModeId = -1;
		int MaxStars = 0;
		if(Mode == "Gores")
		{
			ModeId = (int)EAxiomMode::GORES;
			MaxStars = 3;
		}
		else if(Mode == "AXRace")
		{
			ModeId = (int)EAxiomMode::AXRACE;
			MaxStars = 5;
		}
		else
		{
			return false;
		}
		if(!Legacy)
		{
			const json_int_t SavedMaxStars = pMaxStars->u.integer;
			if(SavedMaxStars != 3 && SavedMaxStars != 5)
				return false;
			MaxStars = (int)SavedMaxStars;
		}

		SEntry Entry;
		Entry.m_MapName.assign(pMap->u.string.ptr, pMap->u.string.length);
		Entry.m_Category.assign(pCategory->u.string.ptr, pCategory->u.string.length);
		Entry.m_MaxStars = MaxStars;
		if(pPoints != nullptr && pPoints->type == json_integer)
		{
			if(pPoints->u.integer < -1 || pPoints->u.integer > std::numeric_limits<int>::max())
				return false;
			Entry.m_Points = (int)pPoints->u.integer;
		}
		else if(pPoints != nullptr && pPoints->type != json_none && pPoints->type != json_null)
			return false;
		if(!ValidField(Entry.m_MapName, MAX_MAP_LENGTH - 1) || !ValidField(Entry.m_Category, 64) ||
			pStars->u.integer < 0 || pStars->u.integer > Entry.m_MaxStars)
			return false;
		Entry.m_Stars = (int)pStars->u.integer;
		const auto Key = std::make_pair(ModeId, Entry.m_MapName);
		if(!Entries.emplace(Key, std::move(Entry)).second)
			return false;
	}
	Out = std::move(Entries);
	return true;
}
catch(const std::bad_alloc &)
{
	return false;
}
catch(const std::length_error &)
{
	return false;
}

bool CQmMapDifficultyCatalog::LoadAxiomCacheJson(const char *pJson, size_t Length)
try
{
	TAxiomEntryMap Entries;
	if(!ParseAxiomCacheJson(pJson, Length, Entries))
		return false;
	m_AxiomCache.Drain();
	m_AxiomCache = {};
	m_AxiomEntries = std::move(Entries);
	++m_Revision;
	return true;
}
catch(const std::bad_alloc &)
{
	return false;
}
catch(const std::length_error &)
{
	return false;
}

bool CQmMapDifficultyCatalog::MergeAxiomCacheJson(const char *pJson, size_t Length)
try
{
	TAxiomEntryMap Entries;
	if(!ParseAxiomCacheJson(pJson, Length, Entries))
		return false;
	bool Added = false;
	for(const auto &[Key, Entry] : Entries)
	{
		if(m_AxiomEntries.size() >= MAX_AXIOM_ENTRIES)
			break;
		if(m_AxiomEntries.emplace(Key, Entry).second)
			Added = true;
	}
	if(Added)
	{
		m_AxiomCache.Changed();
		++m_Revision;
	}
	return true;
}
catch(const std::bad_alloc &)
{
	return false;
}
catch(const std::length_error &)
{
	return false;
}

std::string CQmMapDifficultyCatalog::SerializeAxiomCache() const
{
	return SerializeRecords(true, m_AxiomEntries);
}

void CQmMapDifficultyCatalog::LoadAxiomCache(IStorage *pStorage)
try
{
	if(pStorage == nullptr)
		return;
	const auto ReadCacheText = [&](const char *pPath, std::string &Out) {
		void *pRawData = nullptr;
		unsigned Size = 0;
		const auto Result = pStorage->ReadFileCheckedBounded(pPath, IStorage::TYPE_SAVE, &pRawData, &Size, MAX_AXIOM_CACHE_BYTES);
		const std::unique_ptr<void, decltype(&free)> pData(pRawData, free);
		if(Result != IStorage::EReadFileResult::SUCCESS || pRawData == nullptr)
			return false;
		Out.assign(static_cast<const char *>(pData.get()), Size);
		return true;
	};

	bool AnyFile = false;
	bool Loaded = false;
	std::string Text;
	if(ReadCacheText(AXIOM_CACHE_PATH, Text))
	{
		AnyFile = true;
		Loaded = LoadAxiomCacheJson(Text.data(), Text.size());
	}
	// 旧文件只补缺失条目：新文件里已有的评分优先，避免迁移冲突把旧值盖回来。
	if(ReadCacheText(LEGACY_AXIOM_CACHE_PATH, Text))
	{
		AnyFile = true;
		const bool Merged = MergeAxiomCacheJson(Text.data(), Text.size());
		if(!Merged && !Loaded)
			log_warn("map_difficulty", "ignoring invalid Axiom map cache");
	}
	else if(AnyFile && !Loaded)
		log_warn("map_difficulty", "ignoring invalid Axiom map cache");
}
catch(const std::bad_alloc &)
{
}
catch(const std::length_error &)
{
}

bool CQmMapDifficultyCatalog::SaveAxiomCache(IStorage *pStorage)
try
{
	if(pStorage == nullptr)
		return false;
	if(m_AxiomCache.Drain())
		return true;
	// 候选内容先准备，资源失败不能截断候选文件或留下未关闭的句柄。
	const std::string Json = SerializeAxiomCache();
	if(!SaveCacheFile(*pStorage, AXIOM_CACHE_PATH, Json))
		return false;
	m_AxiomCache.m_Dirty = false;
	return true;
}
catch(const std::bad_alloc &)
{
	return false;
}
catch(const std::length_error &)
{
	return false;
}

bool CQmMapDifficultyCatalog::LoadSqlText(const char *pSql, size_t Length)
try
{
	if(pSql == nullptr || Length == 0 || Length > MAX_MAP_DIFFICULTY_SQL_BYTES || std::char_traits<char>::find(pSql, Length, '\0') != nullptr)
		return false;

	sqlite3 *pRawDb = nullptr;
	const int OpenResult = sqlite3_open(":memory:", &pRawDb);
	CSqlite pDb{pRawDb};
	if(OpenResult != SQLITE_OK || !pDb)
		return false;
	const std::string SqlText(pSql, Length);

	char *pError = nullptr;
	const int ExecResult = sqlite3_exec(pDb.get(), SqlText.c_str(), nullptr, nullptr, &pError);
	const std::unique_ptr<char, decltype(&sqlite3_free)> Error(pError, sqlite3_free);
	if(ExecResult != SQLITE_OK)
	{
		if(pError != nullptr)
		{
			log_warn("map_difficulty", "failed to load SQL: %s", pError);
		}
		return false;
	}

	// points 是后加的列：旧测试/旧数据没有它时退回三星级查询，不能因为缺列整表失效。
	const char *pQueryWithPoints = "SELECT map_name, category, stars, points FROM map_difficulty ORDER BY map_name COLLATE NOCASE, category COLLATE NOCASE";
	const char *pQueryWithoutPoints = "SELECT map_name, category, stars FROM map_difficulty ORDER BY map_name COLLATE NOCASE, category COLLATE NOCASE";
	sqlite3_stmt *pRawStatement = nullptr;
	int PrepareResult = sqlite3_prepare_v2(pDb.get(), pQueryWithPoints, -1, &pRawStatement, nullptr);
	bool HasPointsColumn = PrepareResult == SQLITE_OK && pRawStatement != nullptr;
	if(!HasPointsColumn)
	{
		if(pRawStatement != nullptr)
		{
			sqlite3_finalize(pRawStatement);
			pRawStatement = nullptr;
		}
		PrepareResult = sqlite3_prepare_v2(pDb.get(), pQueryWithoutPoints, -1, &pRawStatement, nullptr);
	}
	CSqliteStmt pStatement{pRawStatement};
	if(PrepareResult != SQLITE_OK || !pStatement)
		return false;

	std::vector<SEntry> vEntries;
	while(true)
	{
		const int StepResult = sqlite3_step(pStatement.get());
		if(StepResult == SQLITE_DONE)
			break;
		if(StepResult != SQLITE_ROW)
			return false;

		const char *pMapName = reinterpret_cast<const char *>(sqlite3_column_text(pStatement.get(), 0));
		if(pMapName == nullptr && sqlite3_errcode(pDb.get()) == SQLITE_NOMEM)
			return false;
		const char *pCategory = reinterpret_cast<const char *>(sqlite3_column_text(pStatement.get(), 1));
		if(pCategory == nullptr && sqlite3_errcode(pDb.get()) == SQLITE_NOMEM)
			return false;
		const int StarType = sqlite3_column_type(pStatement.get(), 2);
		const sqlite3_int64 Stars = StarType == SQLITE_INTEGER ? sqlite3_column_int64(pStatement.get(), 2) : -1;
		const int PointsType = HasPointsColumn ? sqlite3_column_type(pStatement.get(), 3) : SQLITE_NULL;
		const sqlite3_int64 Points = PointsType == SQLITE_INTEGER ? sqlite3_column_int64(pStatement.get(), 3) : -1;
		if(pMapName == nullptr || pMapName[0] == '\0' || pCategory == nullptr || pCategory[0] == '\0' ||
			Stars < 0 || Stars > 5 ||
			str_length(pMapName) != sqlite3_column_bytes(pStatement.get(), 0) ||
			str_length(pCategory) != sqlite3_column_bytes(pStatement.get(), 1) || !str_utf8_check(pMapName) || !str_utf8_check(pCategory))
			continue;
		if(vEntries.size() >= static_cast<size_t>(std::numeric_limits<int>::max()))
			return false;

		SEntry Entry;
		Entry.m_MapName = pMapName;
		Entry.m_Category = pCategory;
		Entry.m_Stars = static_cast<int>(Stars);
		Entry.m_Points = Points >= 0 && Points <= std::numeric_limits<int>::max() ? static_cast<int>(Points) : -1;
		vEntries.push_back(std::move(Entry));
	}

	if(vEntries.empty())
		return false;
	std::sort(vEntries.begin(), vEntries.end(), EntryLess);
	m_vEntries.swap(vEntries);
	EnrichDdnetPointsFromSql();
	++m_Revision;
	return true;
}
catch(...)
{
	return false;
}

void CQmMapDifficultyCatalog::EnrichDdnetPointsFromSql()
{
	bool Changed = false;
	for(auto &[Map, Entry] : m_DdnetEntries)
	{
		if(Entry.m_Points >= 0)
			continue;
		const auto It = std::lower_bound(m_vEntries.begin(), m_vEntries.end(), Map.c_str(), [](const SEntry &Candidate, const char *pName) {
			return str_comp_nocase(Candidate.m_MapName.c_str(), pName) < 0;
		});
		if(It == m_vEntries.end() || !SameMap(*It, Map.c_str()))
			continue;
		const SEntry *pMatch = &*It;
		for(auto Match = It; Match != m_vEntries.end() && SameMap(*Match, Map.c_str()); ++Match)
		{
			if(str_comp_nocase(Match->m_Category.c_str(), Entry.m_Category.c_str()) == 0)
			{
				pMatch = &*Match;
				break;
			}
		}
		if(pMatch->m_Points < 0)
			continue;
		Entry.m_Points = pMatch->m_Points;
		Changed = true;
	}
	if(Changed)
		m_DdnetCache.Changed();
}

bool CQmMapDifficultyCatalog::Load(IStorage *pStorage, IConsole *pConsole)
{
	try
	{
		LoadAxiomCache(pStorage);
		LoadDdnetCache(pStorage);
		CQmCheckedFileData Sql;
		if(pStorage && Sql.Read(*pStorage, MAP_DIFFICULTY_SQL, IStorage::TYPE_ALL, MAX_MAP_DIFFICULTY_SQL_BYTES) &&
			LoadSqlText(static_cast<const char *>(Sql.Data()), Sql.Size()))
			return true;
	}
	catch(...)
	{
	}
	ReportLoadFailure(pConsole);
	return !m_DdnetEntries.empty();
}

bool CQmMapDifficultyCatalog::NeedsServerRequest(const CServerInfo &Server, const SEntry *pEntry)
{
	if(!Server.m_aMap[0])
		return false;
	if(AxiomMode(Server) != EAxiomMode::NONE)
		return !pEntry || pEntry->m_Points < 0;
	return !pEntry && IsDdnetServer(Server);
}

const CQmMapDifficultyCatalog::SEntry *CQmMapDifficultyCatalog::Find(const char *pMapName, const char *pCategoryHint) const
{
	return Lookup(pMapName, nullptr, pCategoryHint, nullptr);
}

const CQmMapDifficultyCatalog::SEntry *CQmMapDifficultyCatalog::FindForServer(const CServerInfo &Server, const char *pCategoryHint) const
{
	return Lookup(Server.m_aMap, &Server, pCategoryHint, nullptr);
}

const CQmMapDifficultyCatalog::SEntry *CQmMapDifficultyCatalog::FindForBrowser(const CServerInfo &Server, TCategoryHint ResolveHint) const
{
	return Lookup(Server.m_aMap, &Server, nullptr, ResolveHint);
}

const CQmMapDifficultyCatalog::SEntry *CQmMapDifficultyCatalog::Lookup(const char *pMapName, const CServerInfo *pServer, const char *pHint, TCategoryHint ResolveHint) const
{
	if(pServer)
	{
		if(str_comp_nocase(pServer->m_aCommunityId, "axiom") == 0)
		{
			const EAxiomMode Mode = AxiomMode(*pServer);
			if(Mode == EAxiomMode::NONE)
				return nullptr;
			const auto It = m_AxiomEntries.find(std::make_pair((int)Mode, std::string_view(pMapName)));
			return It == m_AxiomEntries.end() ? nullptr : &It->second;
		}
		// 接口缓存和随包星级共用玩法边界，不能把同名 DDNet 地图评分套给 Gores。
		if(!IsDdnetServer(*pServer))
			return nullptr;
	}
	if(pMapName == nullptr || pMapName[0] == '\0')
		return nullptr;
	if(!m_vRatings.empty())
	{
		if(const auto *pRating = CurrentDdnetRating(pMapName))
			return pRating;
	}
	const auto Cached = m_DdnetEntries.find(pMapName);
	if(Cached != m_DdnetEntries.end())
		return &Cached->second;

	const auto It = std::lower_bound(m_vEntries.begin(), m_vEntries.end(), pMapName, [](const SEntry &Entry, const char *pName) {
		return str_comp_nocase(Entry.m_MapName.c_str(), pName) < 0;
	});
	if(It == m_vEntries.end() || !SameMap(*It, pMapName))
		return nullptr;

	if(It + 1 == m_vEntries.end() || !SameMap(*(It + 1), pMapName))
		return &*It;
	if(ResolveHint)
		pHint = ResolveHint(pServer);
	if(!pHint || !pHint[0])
		return &*It;
	for(auto Match = It; Match != m_vEntries.end() && SameMap(*Match, pMapName); ++Match)
	{
		if(str_comp_nocase(Match->m_Category.c_str(), pHint) == 0)
			return &*Match;
	}
	return &*It;
}
