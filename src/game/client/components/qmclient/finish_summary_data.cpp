#include "finish_summary_data.h"

#include "map_cover_art.h"

#include <base/detect.h>
#include <base/str.h>
#include <base/time.h>

#include <engine/shared/json.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <ctime>
#include <iomanip>
#include <limits>
#include <map>
#include <memory>
#include <sstream>
#include <utility>

namespace
{
	using namespace QmFinishSummary;
	constexpr size_t MAX_JSON_BYTES = 8 * 1024 * 1024;
	constexpr unsigned MAX_TEXT_BYTES = 512;
	constexpr int64_t MAX_TIME_MS = std::numeric_limits<int>::max();

	int64_t Centiseconds(int64_t Milliseconds)
	{
		return Milliseconds / 10 + (Milliseconds % 10 >= 5 ? 1 : 0);
	}

	bool RankReflectsFinish(std::optional<int64_t> Best, int64_t Finish, bool ConfirmedFinish)
	{
		if(!Best)
			return false;
		return *Best <= Finish || (ConfirmedFinish && Centiseconds(*Best) == Centiseconds(Finish));
	}

	const json_value *Parse(CJsonDocument &Document, const char *pJson, size_t Length)
	{
		return pJson && Length > 0 && Length <= MAX_JSON_BYTES ? Document.Parse(pJson, Length, 0) : nullptr;
	}

	const json_value *Field(const json_value *pObject, const char *pName)
	{
		return pObject && pObject->type == json_object ? json_object_get(pObject, pName) : &json_value_none;
	}

	bool Text(const json_value *pValue, std::string &Out)
	{
		if(pValue->type != json_string || pValue->u.string.length > MAX_TEXT_BYTES)
			return false;
		const char *pText = json_string_get(pValue);
		if(!pText || !str_utf8_check(pText) || pValue->u.string.length != static_cast<unsigned>(str_length(pText)))
			return false;
		if(std::any_of(pText, pText + pValue->u.string.length, [](unsigned char Ch) { return Ch < 0x20 || Ch == 0x7f; }))
			return false;
		Out = pText;
		return true;
	}

	bool Matches(const json_value *pObject, const char *pField, const std::string &Expected)
	{
		std::string Value;
		return Text(Field(pObject, pField), Value) && Value == Expected;
	}

	std::optional<int64_t> Integer(const json_value *pValue, int64_t Minimum = 0)
	{
		if(pValue->type != json_integer || pValue->u.integer < Minimum)
			return std::nullopt;
		return pValue->u.integer;
	}

	std::optional<int64_t> TimeMs(const json_value *pValue)
	{
		double Seconds;
		if(pValue->type == json_integer)
			Seconds = static_cast<double>(pValue->u.integer);
		else if(pValue->type == json_double)
			Seconds = pValue->u.dbl;
		else
			return std::nullopt;
		if(!std::isfinite(Seconds) || Seconds <= 0 || Seconds * 1000.0 > MAX_TIME_MS)
			return std::nullopt;
		const int64_t Milliseconds = static_cast<int64_t>(std::llround(Seconds * 1000.0));
		return Milliseconds > 0 ? std::optional<int64_t>(Milliseconds) : std::nullopt;
	}

	std::optional<int64_t> MapFinishes(const json_value *pMap)
	{
		const json_value *pFinishes = Field(pMap, "finishes");
		if(pFinishes->type != json_none)
			return Integer(pFinishes);
		// 部分已部署的玩家接口省略未完成地图的 finishes，仍提供目录分值和总完成数。
		if(Integer(Field(pMap, "points")) && Integer(Field(pMap, "total_finishes")) &&
			Field(pMap, "time")->type == json_none && Field(pMap, "rank")->type == json_none &&
			Field(pMap, "first_finish")->type == json_none)
			return 0;
		return std::nullopt;
	}

	std::optional<int64_t> UnixTimestamp(const json_value *pValue)
	{
		if(pValue->type == json_integer)
		{
			const auto Timestamp = Integer(pValue);
			return Timestamp && *Timestamp < 253402300800LL ? Timestamp : std::nullopt;
		}
		if(pValue->type == json_double && std::isfinite(pValue->u.dbl) && pValue->u.dbl >= 0 && pValue->u.dbl < 253402300800.0)
			return static_cast<int64_t>(pValue->u.dbl);
		return std::nullopt;
	}

	const json_value *AxiomData(const json_value *pRoot, const char *pMode = nullptr, bool ModeOptional = false)
	{
		const auto Code = Integer(Field(pRoot, "code"));
		const json_value *pData = Field(pRoot, "data");
		if(pMode && !(ModeOptional && Field(pData, "mode")->type == json_none) && !Matches(pData, "mode", pMode))
			return &json_value_none;
		return Code == 200 && pData->type == json_object ? pData : &json_value_none;
	}

	bool UserMatches(const json_value *pObject, int64_t UserId)
	{
		return UserId >= 0 && Integer(Field(Field(pObject, "user"), "user_id")) == UserId;
	}

	bool ReadMap(const json_value *pMap, const char *pNameField, const char *pCategoryField, const char *pStarsField, const std::string &Map, SRemoteData &Out)
	{
		if(!Matches(pMap, pNameField, Map))
			return false;
		SRemoteData Result;
		Result.m_Map = Map;
		Text(Field(pMap, "mapper"), Result.m_Mapper);
		Text(Field(pMap, pCategoryField), Result.m_Category);
		const auto Stars = Integer(Field(pMap, pStarsField));
		if(Stars && *Stars <= 5)
			Result.m_Stars = static_cast<int>(*Stars);
		const auto Points = Integer(Field(pMap, "points"));
		if(Points && *Points <= std::numeric_limits<int>::max())
			Result.m_MapPoints = static_cast<int>(*Points);
		Out = std::move(Result);
		return true;
	}

	// API 的 recorded_at 使用带时区的 ISO 日期，按 UTC 转换，避免客户端时区影响确认。
	std::optional<int64_t> IsoTimestamp(const json_value *pValue)
	{
		std::string TextValue;
		if(!Text(pValue, TextValue) || TextValue.size() < 20)
			return std::nullopt;
		std::tm Date{};
		std::istringstream Input(TextValue.substr(0, 19));
		Input >> std::get_time(&Date, "%Y-%m-%dT%H:%M:%S");
		if(Input.fail() || Date.tm_year < 70 || Date.tm_year > 8099 || Date.tm_sec > 59)
			return std::nullopt;
		size_t Offset = 19;
		if(TextValue[Offset] == '.')
		{
			++Offset;
			const size_t Start = Offset;
			while(Offset < TextValue.size() && TextValue[Offset] >= '0' && TextValue[Offset] <= '9')
				++Offset;
			if(Offset == Start || Offset == TextValue.size())
				return std::nullopt;
		}
		int ZoneSeconds = 0;
		if(TextValue.substr(Offset) != "Z")
		{
			if(TextValue.size() != Offset + 6 || (TextValue[Offset] != '+' && TextValue[Offset] != '-') || TextValue[Offset + 3] != ':')
				return std::nullopt;
			for(size_t Index : {Offset + 1, Offset + 2, Offset + 4, Offset + 5})
				if(TextValue[Index] < '0' || TextValue[Index] > '9')
					return std::nullopt;
			const int Hours = (TextValue[Offset + 1] - '0') * 10 + TextValue[Offset + 2] - '0';
			const int Minutes = (TextValue[Offset + 4] - '0') * 10 + TextValue[Offset + 5] - '0';
			if(Hours > 23 || Minutes > 59)
				return std::nullopt;
			ZoneSeconds = (Hours * 3600 + Minutes * 60) * (TextValue[Offset] == '+' ? 1 : -1);
		}
		const std::tm Original = Date;
#if defined(CONF_FAMILY_WINDOWS)
		const int64_t Timestamp = _mkgmtime(&Date);
#else
		const int64_t Timestamp = timegm(&Date);
#endif
		if(Timestamp < 0 || Original.tm_year != Date.tm_year || Original.tm_mon != Date.tm_mon || Original.tm_mday != Date.tm_mday)
			return std::nullopt;
		return Timestamp - ZoneSeconds;
	}

	SValue RemoteValue(std::optional<int64_t> Current, std::optional<int64_t> Previous, bool CurrentReady)
	{
		if(Current)
			return {*Current, CurrentReady ? EStatus::READY : EStatus::STALE};
		if(Previous)
			return {*Previous, EStatus::STALE};
		return {-1, EStatus::LOADING};
	}

	std::optional<int64_t> RankChange(std::optional<int64_t> Previous, const SValue &Current)
	{
		if(Previous && Current.m_Value > 0)
			return *Previous - Current.m_Value;
		return std::nullopt;
	}

	void ApplyGain(SSnapshot &Snapshot, std::optional<int64_t> PreviousPoints, int Gain)
	{
		Snapshot.m_PointsGained = {Gain, EStatus::READY};
		if(PreviousPoints && !Snapshot.m_PreviousPoints)
			Snapshot.m_PreviousPoints = PreviousPoints;
		// 回包可能仍是通关前的总分；同一份奖励只与固定基线相加一次。
		if(Gain > 0 && PreviousPoints && *PreviousPoints <= std::numeric_limits<int64_t>::max() - Gain)
			Snapshot.m_Points = {std::max(Snapshot.m_Points.m_Value, *PreviousPoints + Gain), EStatus::READY};
	}

	std::optional<int64_t> ParsePositiveInt(std::string_view Text, size_t &Consumed)
	{
		int64_t Value = 0;
		const char *pEnd = Text.data() + Text.size();
		// NOLINTNEXTLINE(bugprone-suspicious-stringview-data-usage) -- from_chars 使用首尾指针，长度已由 pEnd 提供
		const auto [pAfter, Error] = std::from_chars(Text.data(), pEnd, Value);
		if(Error != std::errc{} || pAfter == Text.data() || Value <= 0)
			return std::nullopt;
		Consumed = static_cast<size_t>(pAfter - Text.data());
		return Value;
	}

	std::optional<int64_t> ParseClockTimeMs(std::string_view Text)
	{
		while(!Text.empty() && Text.front() == ' ')
			Text.remove_prefix(1);
		while(!Text.empty() && Text.back() == ' ')
			Text.remove_suffix(1);
		if(Text.empty())
			return std::nullopt;
		const size_t Dot = Text.find('.');
		std::string_view Main = Dot == std::string_view::npos ? Text : Text.substr(0, Dot);
		int64_t Millis = 0;
		if(Dot != std::string_view::npos)
		{
			std::string_view Frac = Text.substr(Dot + 1);
			if(Frac.empty() || Frac.size() > 3)
				return std::nullopt;
			int64_t FracVal = 0;
			const auto [pAfter, Error] = std::from_chars(Frac.data(), Frac.data() + Frac.size(), FracVal);
			if(Error != std::errc{} || pAfter != Frac.data() + Frac.size() || FracVal < 0)
				return std::nullopt;
			if(Frac.size() == 1)
				Millis = FracVal * 100;
			else if(Frac.size() == 2)
				Millis = FracVal * 10;
			else
				Millis = FracVal;
		}
		int64_t Parts[3]{};
		int PartCount = 0;
		size_t Pos = 0;
		while(Pos < Main.size())
		{
			if(PartCount >= 3)
				return std::nullopt;
			const size_t Colon = Main.find(':', Pos);
			std::string_view Token = Colon == std::string_view::npos ? Main.substr(Pos) : Main.substr(Pos, Colon - Pos);
			if(Token.empty())
				return std::nullopt;
			int64_t Val = 0;
			const auto [pAfter, Error] = std::from_chars(Token.data(), Token.data() + Token.size(), Val);
			if(Error != std::errc{} || pAfter != Token.data() + Token.size() || Val < 0 || Val > MAX_TIME_MS / 1000)
				return std::nullopt;
			Parts[PartCount++] = Val;
			if(Colon == std::string_view::npos)
				break;
			Pos = Colon + 1;
		}
		if(PartCount == 0 || Main.back() == ':')
			return std::nullopt;
		int64_t TotalSeconds = 0;
		if(PartCount == 1)
		{
			if(Parts[0] >= 60)
				return std::nullopt;
			TotalSeconds = Parts[0];
		}
		else if(PartCount == 2)
		{
			if(Parts[1] >= 60)
				return std::nullopt;
			TotalSeconds = Parts[0] * 60 + Parts[1];
		}
		else
		{
			if(Parts[1] >= 60 || Parts[2] >= 60)
				return std::nullopt;
			TotalSeconds = Parts[0] * 3600 + Parts[1] * 60 + Parts[2];
		}
		if(TotalSeconds > MAX_TIME_MS / 1000)
			return std::nullopt;
		const int64_t TotalMs = TotalSeconds * 1000 + Millis;
		return TotalMs > 0 && TotalMs <= MAX_TIME_MS ? std::optional<int64_t>(TotalMs) : std::nullopt;
	}

	bool EqualsAsciiNoCase(std::string_view Left, std::string_view Right)
	{
		if(Left.size() != Right.size())
			return false;
		for(size_t i = 0; i < Left.size(); ++i)
		{
			const unsigned char A = static_cast<unsigned char>(Left[i]);
			const unsigned char B = static_cast<unsigned char>(Right[i]);
			const unsigned char LA = (A >= 'A' && A <= 'Z') ? static_cast<unsigned char>(A + ('a' - 'A')) : A;
			const unsigned char LB = (B >= 'A' && B <= 'Z') ? static_cast<unsigned char>(B + ('a' - 'A')) : B;
			if(LA != LB)
				return false;
		}
		return true;
	}
}

namespace QmFinishSummary
{
	std::optional<int> ParseFinishAward(std::string_view Message)
	{
		constexpr std::string_view ENGLISH = "You earned ";
		constexpr std::string_view CHINESE = "你完成这张地图后获得了 ";
		const bool English = Message.starts_with(ENGLISH);
		if(!English && !Message.starts_with(CHINESE))
			return std::nullopt;
		Message.remove_prefix(English ? ENGLISH.size() : CHINESE.size());
		int Points;
		const char *pEnd = Message.data() + Message.size();
		// NOLINTNEXTLINE(bugprone-suspicious-stringview-data-usage) -- from_chars 使用首尾指针，长度已由 pEnd 提供
		const auto [pAfter, Error] = std::from_chars(Message.data(), pEnd, Points);
		if(Error != std::errc{} || Points < 0)
			return std::nullopt;
		const std::string_view Suffix(pAfter, pEnd - pAfter);
		const std::string_view Expected = English ? (Points == 1 ? " point for finishing this map!" : " points for finishing this map!") : " 积分！";
		if(Suffix != Expected)
			return std::nullopt;
		return Points;
	}

	void ApplyServerAward(SSnapshot &Snapshot, std::optional<int64_t> PreviousPoints, int Award)
	{
		Snapshot.m_ConfirmedAward = Award;
		ApplyGain(Snapshot, PreviousPoints, Award);
	}

	SRankMessage ParseRankMessage(std::string_view Message, std::string_view Player, bool ExpectRankLine)
	{
		SRankMessage Result;
		if(Message.empty() || Player.empty())
			return Result;

		// 1) 未上榜回包（中英文）
		if(Message.starts_with(Player))
		{
			const std::string_view Rest = Message.substr(Player.size());
			if(Rest == " is not ranked" || Rest == " 尚未上榜" || Rest == " 未上榜")
			{
				Result.m_Kind = ERankMessageKind::UNRANKED;
				return Result;
			}
			// 2) 成绩摘要行："<Player> - <Time> - better than <N>%" / "<Player> - <Time> - 超过 <N>% 的玩家"
			// 忽略他人代查回包（带 "requested by" 或 "由 ... 查询"）。
			if(Rest.starts_with(" - ") &&
				Rest.find(" - requested by ") == std::string_view::npos &&
				Rest.find(" - 由 ") == std::string_view::npos)
			{
				const std::string_view AfterDash = Rest.substr(3);
				const size_t Sep = AfterDash.find(" - ");
				if(Sep != std::string_view::npos)
				{
					const std::string_view TimePart = AfterDash.substr(0, Sep);
					const std::string_view Tail = AfterDash.substr(Sep + 3);
					if(Tail.starts_with("better than ") || Tail.starts_with("超过 "))
					{
						if(const auto BestMs = ParseClockTimeMs(TimePart))
						{
							Result.m_Kind = ERankMessageKind::SUMMARY_LINE;
							Result.m_BestTimeMs = BestMs;
							return Result;
						}
					}
				}
			}
		}

		// 匿名排名行只匹配紧邻的本人摘要。
		if(!ExpectRankLine)
			return Result;

		std::string_view Tail;
		if(Message.starts_with("Global rank "))
			Tail = Message.substr(std::string_view("Global rank ").size());
		else if(Message.starts_with("Ranked "))
			Tail = Message.substr(std::string_view("Ranked ").size());
		else if(Message.starts_with("全局排名 "))
			Tail = Message.substr(std::string_view("全局排名 ").size());
		else if(Message.starts_with("排名 "))
			Tail = Message.substr(std::string_view("排名 ").size());
		else
			return Result;

		size_t Consumed = 0;
		const auto GlobalRank = ParsePositiveInt(Tail, Consumed);
		if(!GlobalRank)
			return Result;
		Result.m_Kind = ERankMessageKind::RANK_LINE;
		Result.m_Rank = GlobalRank;
		Tail.remove_prefix(Consumed);

		// 可选区域排名后缀：" - <Region> ranked <RegRank>" / " - <Region> 排名 <RegRank>" / "unranked" / "未上榜"
		if(Tail.starts_with(" - "))
		{
			Tail.remove_prefix(3);
			const size_t Space = Tail.find(' ');
			if(Space != std::string_view::npos)
			{
				const std::string_view Region = Tail.substr(0, Space);
				const std::string_view RegTail = Tail.substr(Space + 1);
				if(EqualsAsciiNoCase(Region, "CHN"))
				{
					Result.m_ChinaRankKnown = true;
					std::string_view NumPart;
					if(RegTail.starts_with("rank "))
						NumPart = RegTail.substr(std::string_view("rank ").size());
					else if(RegTail.starts_with("ranked "))
						NumPart = RegTail.substr(std::string_view("ranked ").size());
					else if(RegTail.starts_with("排名 "))
						NumPart = RegTail.substr(std::string_view("排名 ").size());
					if(!NumPart.empty())
					{
						size_t RegConsumed = 0;
						Result.m_ChinaRank = ParsePositiveInt(NumPart, RegConsumed);
					}
				}
			}
		}
		return Result;
	}

	bool StoreServerRanks(SRemoteData &Data, const SRankMessage &Ranks, std::optional<int64_t> BestMs, std::optional<int64_t> FinishMs)
	{
		if(!Ranks.m_Rank || !BestMs || (FinishMs && Centiseconds(*BestMs) > Centiseconds(*FinishMs)))
			return false;
		Data.m_ServerRank = Ranks.m_Rank;
		if(Ranks.m_ChinaRank)
			Data.m_ServerChinaRank = Ranks.m_ChinaRank;
		return true;
	}

	bool ParseDdnetMap(const char *pJson, size_t Length, const std::string &Map, SRemoteData &Out)
	{
		CJsonDocument Document;
		const auto *pRoot = Parse(Document, pJson, Length);
		if(!ReadMap(pRoot, "name", "type", "difficulty", Map, Out))
			return false;
		std::string Thumbnail;
		if(Text(Field(pRoot, "thumbnail"), Thumbnail) && QmMapCover::ValidThumbnailUrl(Thumbnail.c_str()))
			Out.m_Thumbnail = std::move(Thumbnail);
		return true;
	}

	bool ParseDdnetPlayer(const char *pJson, size_t Length, const std::string &Player, const std::string &Map, SRemoteData &Out)
	{
		CJsonDocument Document;
		const auto *pRoot = Parse(Document, pJson, Length);
		const json_value *pTypes = Field(pRoot, "types");
		if(!Matches(pRoot, "player", Player) || pTypes->type != json_object)
			return false;
		SRemoteData Result;
		const json_value *pPoints = Field(pRoot, "points");
		Result.m_Points = Integer(Field(pPoints, "points"));
		if(Field(pPoints, "rank")->type == json_null && Field(pPoints, "points")->type == json_none)
			Result.m_Points = 0;
		const json_value *pRank = Field(pRoot, "rank");
		Result.m_RankPoints = Integer(Field(pRank, "points"));
		// DDNet 对未上榜的玩家明确返回 {"rank": null}，字段缺失时仍保留未知。
		if(Field(pRank, "rank")->type == json_null && Field(pRank, "points")->type == json_none)
			Result.m_RankPoints = 0;
		for(unsigned Type = 0; Type < pTypes->u.object.length; ++Type)
		{
			const auto &TypeEntry = pTypes->u.object.values[Type];
			const json_value *pMaps = Field(TypeEntry.value, "maps");
			const json_value *pMap = Field(pMaps, Map.c_str());
			if(pMap->type != json_object)
				continue;
			// 同名地图出现在多个分类时保持未知，避免选择错误的分类分母。
			if(!Result.m_Map.empty())
				return false;
			if(TypeEntry.name_length > MAX_TEXT_BYTES || TypeEntry.name_length != static_cast<unsigned>(str_length(TypeEntry.name)) || !str_utf8_check(TypeEntry.name))
				return false;
			Result.m_Map = Map;
			Result.m_Category.assign(TypeEntry.name, TypeEntry.name_length);
			const auto Finishes = MapFinishes(pMap);
			Result.m_BestTimeMs = TimeMs(Field(pMap, "time"));
			Result.m_HistoryKnown = Finishes && (*Finishes == 0 || Result.m_BestTimeMs.has_value());
			Result.m_Rank = Integer(Field(pMap, "rank"), 1);
			const auto Points = Integer(Field(pMap, "points"));
			if(Points && *Points <= std::numeric_limits<int>::max())
				Result.m_MapPoints = static_cast<int>(*Points);
			int64_t Completed = 0;
			bool CompleteInventory = true;
			for(unsigned Index = 0; Index < pMaps->u.object.length; ++Index)
			{
				const auto Count = MapFinishes(pMaps->u.object.values[Index].value);
				if(!Count)
					CompleteInventory = false;
				else if(*Count > 0)
					++Completed;
			}
			if(CompleteInventory && Finishes)
			{
				Result.m_CompletedMaps = Completed;
				Result.m_TotalMaps = pMaps->u.object.length;
				Result.m_ProgressCategory = Result.m_Category;
				Result.m_ProgressIncludesMap = *Finishes > 0;
			}
		}
		const json_value *pFinishes = Field(pRoot, "last_finishes");
		if(pFinishes->type == json_array)
		{
			for(unsigned Index = 0; Index < pFinishes->u.array.length; ++Index)
			{
				const json_value *pFinish = pFinishes->u.array.values[Index];
				const auto Timestamp = UnixTimestamp(Field(pFinish, "timestamp"));
				const auto Time = TimeMs(Field(pFinish, "time"));
				if(Matches(pFinish, "map", Map) && Timestamp && Time && (!Result.m_LatestTimestamp || *Timestamp > *Result.m_LatestTimestamp))
				{
					Result.m_LatestTimestamp = Timestamp;
					Result.m_LatestTimeMs = Time;
				}
			}
		}
		Out = std::move(Result);
		return true;
	}

	bool ParseDdnetChinaRank(const char *pJson, size_t Length, const std::string &Player, const std::string &Map, SRemoteData &Out)
	{
		CJsonDocument Document;
		const auto *pRoot = Parse(Document, pJson, Length);
		const json_value *pRanks = Field(pRoot, "ranks");
		if(!Matches(pRoot, "name", Map) || pRanks->type != json_array)
			return false;
		SRemoteData Result;
		Result.m_Map = Map;
		Result.m_ChinaRankKnown = true;
		for(unsigned Index = 0; Index < pRanks->u.array.length; ++Index)
		{
			const json_value *pEntry = pRanks->u.array.values[Index];
			if(Matches(pEntry, "player", Player))
			{
				if(Result.m_ChinaRank)
					return false;
				Result.m_ChinaRank = Integer(Field(pEntry, "rank"), 1);
				Result.m_ChinaBestTimeMs = TimeMs(Field(pEntry, "time"));
				if(!Result.m_ChinaRank || !Result.m_ChinaBestTimeMs)
					return false;
			}
		}
		Out = std::move(Result);
		return true;
	}

	std::string DdqueryChinaRankSql(std::string_view Player, std::string_view Map)
	{
		const auto Quote = [](std::string_view Value) {
			std::string Literal("'");
			for(char Ch : Value)
			{
				Literal += Ch;
				if(Ch == '\'')
					Literal += Ch;
			}
			return Literal + "'";
		};
		return "SELECT variant,map,player,rank,time FROM v_best_country WHERE variant='chn' AND player=" + Quote(Player) + " AND map=" + Quote(Map);
	}

	bool ParseDdqueryChinaRank(const char *pJson, size_t Length, const std::string &Player, const std::string &Map, SRemoteData &Out)
	{
		CJsonDocument Document;
		const auto *pRoot = Parse(Document, pJson, Length);
		const auto *pOk = Field(pRoot, "ok");
		const auto *pRows = Field(pRoot, "rows");
		if(pOk->type != json_boolean || !json_boolean_get(pOk) || pRows->type != json_array || pRows->u.array.length > 1)
			return false;
		SRemoteData Result;
		Result.m_Map = Map;
		if(pRows->u.array.length == 1)
		{
			const auto *pRow = json_array_get(pRows, 0);
			if(pRow->type != json_array || pRow->u.array.length != 5)
				return false;
			std::string Region, RowMap, RowPlayer;
			if(!Text(json_array_get(pRow, 0), Region) || Region != "chn" ||
				!Text(json_array_get(pRow, 1), RowMap) || RowMap != Map ||
				!Text(json_array_get(pRow, 2), RowPlayer) || RowPlayer != Player)
				return false;
			Result.m_SnapshotChinaRank = Integer(json_array_get(pRow, 3), 1);
			Result.m_SnapshotChinaBestMs = TimeMs(json_array_get(pRow, 4));
			if(!Result.m_SnapshotChinaRank || !Result.m_SnapshotChinaBestMs)
				return false;
		}
		Out = std::move(Result);
		return true;
	}

	bool ParseAxiomSearch(const char *pJson, size_t Length, const std::string &Player, SRemoteData &Out)
	{
		CJsonDocument Document;
		const auto *pRoot = Parse(Document, pJson, Length);
		const json_value *pData = AxiomData(pRoot);
		const json_value *pItems = Field(pData, "items");
		const json_value *pDirectUser = Field(pData, "user");
		if(pItems->type != json_array && pDirectUser->type != json_object)
			return false;
		SRemoteData Result;
		const unsigned Count = pItems->type == json_array ? pItems->u.array.length : 1;
		for(unsigned Index = 0; Index < Count; ++Index)
		{
			const json_value *pUser = pItems->type == json_array ? Field(pItems->u.array.values[Index], "user") : pDirectUser;
			const auto UserId = Integer(Field(pUser, "user_id"));
			const json_value *pRole = Field(pUser, "player");
			if(!Matches(pRole, "name", Player))
				pRole = Field(pUser, "dummy");
			if(!UserId || !Matches(pRole, "name", Player))
				continue;
			if(Result.m_UserId >= 0)
				return false;
			Result.m_UserId = *UserId;
		}
		if(Result.m_UserId < 0)
			return false;
		Out = std::move(Result);
		return true;
	}

	bool ParseAxiomMap(const char *pJson, size_t Length, const std::string &Map, SRemoteData &Out, const char *pMode)
	{
		CJsonDocument Document;
		const auto *pRoot = Parse(Document, pJson, Length);
		const json_value *pData = AxiomData(pRoot, pMode, true);
		SRemoteData Result;
		if(!ReadMap(pData, "map", "difficulty", "stars", Map, Result))
			return false;
		Result.m_BestTimeMs = TimeMs(Field(pData, "player_best_time"));
		// null 同时表示未提供角色 ID，不能据此判定首次完成。
		Result.m_HistoryKnown = Result.m_BestTimeMs.has_value();
		Out = std::move(Result);
		return true;
	}

	bool ParseAxiomTop(const char *pJson, size_t Length, const std::string &Map, int64_t UserId, SRemoteData &Out, const char *pMode)
	{
		CJsonDocument Document;
		const auto *pRoot = Parse(Document, pJson, Length);
		const json_value *pData = AxiomData(pRoot, pMode);
		const json_value *pItems = Field(pData, "items");
		if(UserId < 0 || !Matches(pData, "map", Map) || pItems->type != json_array || pItems->u.array.length > 200)
			return false;
		SRemoteData Result;
		Result.m_Map = Map;
		Result.m_UserId = UserId;
		for(unsigned Index = 0; Index < pItems->u.array.length; ++Index)
		{
			const json_value *pEntry = pItems->u.array.values[Index];
			if(!UserMatches(pEntry, UserId))
				continue;
			if(Result.m_Rank)
				return false;
			Result.m_Rank = Integer(Field(pEntry, "rank"), 1);
			Result.m_AccountBestTimeMs = TimeMs(Field(pEntry, "time"));
			if(!Result.m_Rank || !Result.m_AccountBestTimeMs)
				return false;
			Result.m_AccountHistoryKnown = true;
		}
		Out = std::move(Result);
		return true;
	}

	bool ParseAxiomPoints(const char *pJson, size_t Length, int64_t UserId, SRemoteData &Out, const char *pMode)
	{
		CJsonDocument Document;
		const auto *pRoot = Parse(Document, pJson, Length);
		const json_value *pData = AxiomData(pRoot, pMode);
		const auto Points = Integer(Field(pData, "points"));
		if(!UserMatches(pData, UserId) || !Points)
			return false;
		SRemoteData Result;
		Result.m_UserId = UserId;
		Result.m_Points = Points;
		Out = std::move(Result);
		return true;
	}

	bool ParseAxiomProgress(const char *pJson, size_t Length, int64_t UserId, const std::string &Category, SRemoteData &Out, const char *pMode)
	{
		CJsonDocument Document;
		const auto *pRoot = Parse(Document, pJson, Length);
		const json_value *pData = AxiomData(pRoot, pMode);
		const json_value *pItems = Field(pData, "items");
		if(!UserMatches(pData, UserId) || Category.empty() || pItems->type != json_array)
			return false;
		SRemoteData Result;
		Result.m_UserId = UserId;
		for(unsigned Index = 0; Index < pItems->u.array.length; ++Index)
		{
			const json_value *pItem = pItems->u.array.values[Index];
			if(!Matches(pItem, "difficulty", Category))
				continue;
			if(!Result.m_Category.empty())
				return false;
			Result.m_Category = Category;
			Result.m_CompletedMaps = Integer(Field(pItem, "completed_maps"));
			Result.m_TotalMaps = Integer(Field(pItem, "total_maps"));
			if(!Result.m_CompletedMaps || !Result.m_TotalMaps || *Result.m_CompletedMaps > *Result.m_TotalMaps)
				return false;
			Result.m_ProgressCategory = Category;
		}
		Out = std::move(Result);
		return true;
	}

	bool ParseAxiomTimes(const char *pJson, size_t Length, const std::string &Map, int64_t UserId, SRemoteData &Out, const char *pMode)
	{
		CJsonDocument Document;
		const auto *pRoot = Parse(Document, pJson, Length);
		const json_value *pData = AxiomData(pRoot, pMode);
		const json_value *pItems = Field(pData, "items");
		if(UserId < 0 || !Matches(pData, "map", Map) || pItems->type != json_array || pItems->u.array.length > 5)
			return false;
		SRemoteData Result;
		Result.m_Map = Map;
		Result.m_UserId = UserId;
		for(unsigned Index = 0; Index < pItems->u.array.length; ++Index)
		{
			const json_value *pItem = pItems->u.array.values[Index];
			if(!UserMatches(pItem, UserId))
				continue;
			const auto Timestamp = IsoTimestamp(Field(pItem, "recorded_at"));
			const auto Time = TimeMs(Field(pItem, "time"));
			if(Timestamp && Time && (!Result.m_LatestTimestamp || *Timestamp > *Result.m_LatestTimestamp))
			{
				Result.m_LatestTimestamp = Timestamp;
				Result.m_LatestTimeMs = Time;
			}
		}
		Out = std::move(Result);
		return true;
	}

	void ApplyBestPreviewDate(SSnapshot &Snapshot, const SRemoteData &Remote)
	{
		if(Remote.m_LatestTimeMs != Snapshot.m_TimeMs || !Remote.m_LatestTimestamp)
			return;
		char aDate[64];
		if(str_timestamp_ex_try(*Remote.m_LatestTimestamp, aDate, sizeof(aDate), "%Y-%m-%d %H:%M"))
			Snapshot.m_FinishedAt = aDate;
		else
			Snapshot.m_FinishedAt.clear();
	}

	void ResolveComparison(SSnapshot &Snapshot, std::optional<int64_t> PreviousBest, bool HistoryKnown, std::optional<int64_t> Difference, bool PersonalRecord)
	{
		Snapshot.m_Comparison = EComparison::UNKNOWN;
		Snapshot.m_DifferenceMs = 0;
		if(Snapshot.m_TimeMs <= 0 || Snapshot.m_TimeMs > MAX_TIME_MS || (PreviousBest && (*PreviousBest <= 0 || *PreviousBest > MAX_TIME_MS)))
			return;
		if(!Difference && PreviousBest && *PreviousBest > 0)
			Difference = (Centiseconds(Snapshot.m_TimeMs) - Centiseconds(*PreviousBest)) * 10;
		if(Difference && *Difference != 0)
		{
			// 消息和历史时间范围均有限，避免异常输入触发有符号取反溢出。
			if(*Difference < -MAX_TIME_MS || *Difference > MAX_TIME_MS)
				return;
			if(std::abs(*Difference) < 10)
			{
				if(PreviousBest)
				{
					const int64_t DisplayDifference = (Centiseconds(Snapshot.m_TimeMs) - Centiseconds(*PreviousBest)) * 10;
					if((DisplayDifference < 0 && *Difference < 0) || (DisplayDifference > 0 && *Difference > 0))
					{
						Snapshot.m_DifferenceMs = std::abs(DisplayDifference);
						Snapshot.m_Comparison = DisplayDifference < 0 ? EComparison::IMPROVED : EComparison::SLOWER;
						return;
					}
				}
				Snapshot.m_Comparison = *Difference < 0 ? EComparison::BEST : EComparison::TIED;
				return;
			}
			Snapshot.m_DifferenceMs = std::abs(*Difference);
			Snapshot.m_Comparison = *Difference < 0 ? EComparison::IMPROVED : EComparison::SLOWER;
		}
		else if(PreviousBest)
			Snapshot.m_Comparison = EComparison::TIED;
		else if(HistoryKnown)
			Snapshot.m_Comparison = EComparison::FIRST;
		else if(PersonalRecord)
			Snapshot.m_Comparison = EComparison::BEST;
		else if(Difference)
			Snapshot.m_Comparison = EComparison::TIED;
	}

	void ResolveLocalRank(SSnapshot &Snapshot, const std::vector<SOnlineTime> &vTimes, std::optional<int64_t> PreviousBest, bool Precise)
	{
		Snapshot.m_LocalRank = {-1, EStatus::UNAVAILABLE};
		Snapshot.m_LocalRankTotal = {-1, EStatus::UNAVAILABLE};
		Snapshot.m_LocalRankChange.reset();
		if(!Precise || Snapshot.m_TimeMs <= 0 || Snapshot.m_Player.empty())
			return;
		const int64_t Best = PreviousBest && *PreviousBest > 0 ? std::min(*PreviousBest, Snapshot.m_TimeMs) : Snapshot.m_TimeMs;
		std::map<std::string, int64_t> Times;
		Times.emplace(Snapshot.m_Player, Centiseconds(Best));
		for(const SOnlineTime &Entry : vTimes)
		{
			if(Entry.m_Identity.empty() || !Entry.m_Known)
				return;
			if(!Entry.m_TimeMs)
				continue;
			if(*Entry.m_TimeMs <= 0)
				return;
			const int64_t Time = Centiseconds(*Entry.m_TimeMs);
			auto [It, Inserted] = Times.emplace(Entry.m_Identity, Time);
			if(!Inserted)
				It->second = std::min(It->second, Time);
		}
		const int64_t OwnBest = Times.at(Snapshot.m_Player);
		int64_t Rank = 1;
		int64_t PreviousRank = 1;
		for(const auto &Entry : Times)
		{
			if(PreviousBest && Entry.first != Snapshot.m_Player && Entry.second < Centiseconds(*PreviousBest))
				++PreviousRank;
			if(Entry.second < OwnBest)
				++Rank;
		}
		Snapshot.m_LocalRank = {Rank, EStatus::READY};
		if(PreviousBest)
		{
			Snapshot.m_PreviousLocalRank = PreviousRank;
			Snapshot.m_LocalRankChange = PreviousRank - Rank;
		}
		else
		{
			Snapshot.m_PreviousLocalRank.reset();
		}
		Snapshot.m_LocalRankTotal = {static_cast<int64_t>(Times.size()), EStatus::READY};
	}

	void ApplyRemote(SSnapshot &Snapshot, const SRemoteData &Before, const SRemoteData &After, bool ConfirmedFinish)
	{
		if((!Before.m_Map.empty() && Before.m_Map != Snapshot.m_Map) || (!After.m_Map.empty() && After.m_Map != Snapshot.m_Map))
			return;
		const bool Axiom = Snapshot.m_Community == ECommunity::AXIOM_GORES || Snapshot.m_Community == ECommunity::AXIOM_AXRACE;
		const auto PreviousBest = Axiom ? Before.m_AccountBestTimeMs : Before.m_BestTimeMs;
		const bool HistoryKnown = Axiom ? Before.m_AccountHistoryKnown : Before.m_HistoryKnown;
		const auto CurrentBest = Axiom ? After.m_AccountBestTimeMs : After.m_BestTimeMs;
		const bool CurrentHistory = Axiom ? After.m_AccountHistoryKnown : After.m_HistoryKnown;
		const bool HadFinish = HistoryKnown && PreviousBest.has_value();
		const bool FirstFinish = HistoryKnown && !PreviousBest &&
					 (Axiom || Snapshot.m_Comparison == EComparison::FIRST || Snapshot.m_Comparison == EComparison::UNKNOWN);
		Snapshot.m_Mapper = After.m_Mapper.empty() ? Before.m_Mapper : After.m_Mapper;
		Snapshot.m_Thumbnail = Snapshot.m_Community == ECommunity::DDNET ? (After.m_Thumbnail.empty() ? Before.m_Thumbnail : After.m_Thumbnail) : std::string();
		Snapshot.m_Category = After.m_Category.empty() ? Before.m_Category : After.m_Category;
		Snapshot.m_Stars = After.m_Stars >= 0 ? After.m_Stars : Before.m_Stars;
		const auto RankValue = [&](std::optional<int64_t> Current, std::optional<int64_t> Previous, std::optional<int64_t> Best) {
			const bool Ready = FirstFinish ? Best && Centiseconds(*Best) == Centiseconds(Snapshot.m_TimeMs) : RankReflectsFinish(Best, Snapshot.m_TimeMs, ConfirmedFinish);
			return RemoteValue(FirstFinish && !Ready ? std::nullopt : Current, FirstFinish ? std::nullopt : Previous, Ready);
		};
		Snapshot.m_Rank = RankValue(After.m_Rank, Before.m_Rank, CurrentBest);
		Snapshot.m_ChinaRank = RankValue(After.m_ChinaRank, Before.m_ChinaRank, After.m_ChinaBestTimeMs);
		if(!FirstFinish && After.m_ChinaRankKnown && !After.m_ChinaRank)
			Snapshot.m_ChinaRank = {-1, EStatus::UNAVAILABLE};
		if((!After.m_ChinaRank || (FirstFinish && Snapshot.m_ChinaRank.m_Status != EStatus::READY)) && After.m_SnapshotChinaRank)
			Snapshot.m_ChinaRank = RankValue(After.m_SnapshotChinaRank, std::nullopt, After.m_SnapshotChinaBestMs);
		if(After.m_ServerRank)
			Snapshot.m_Rank = {*After.m_ServerRank, EStatus::READY};
		if(After.m_ServerChinaRank)
			Snapshot.m_ChinaRank = {*After.m_ServerChinaRank, EStatus::READY};
		if(Axiom)
			Snapshot.m_ChinaRank = {-1, EStatus::UNAVAILABLE};
		Snapshot.m_RankChange = FirstFinish ? std::nullopt : RankChange(Before.m_Rank, Snapshot.m_Rank);
		Snapshot.m_ChinaRankChange = FirstFinish ? std::nullopt : RankChange(Before.m_ChinaRank, Snapshot.m_ChinaRank);
		// 只在本图的本次成绩已同步、个人 Rank 积分确有增长时记录一次，供回看复用。
		if(Snapshot.m_Community == ECommunity::DDNET && Snapshot.m_RankPointsGained == 0 && ConfirmedFinish &&
			Before.m_RankPoints && After.m_RankPoints && *After.m_RankPoints > *Before.m_RankPoints &&
			After.m_BestTimeMs && Centiseconds(*After.m_BestTimeMs) == Centiseconds(Snapshot.m_TimeMs))
			Snapshot.m_RankPointsGained = *After.m_RankPoints - *Before.m_RankPoints;

		Snapshot.m_IsFirstFinish = Snapshot.m_Comparison == EComparison::FIRST || FirstFinish;
		Snapshot.m_PreviousRank = Snapshot.m_IsFirstFinish ? std::nullopt : Before.m_Rank;
		Snapshot.m_PreviousChinaRank = (Snapshot.m_IsFirstFinish || Axiom) ? std::nullopt : Before.m_ChinaRank;
		Snapshot.m_PreviousPoints = Before.m_Points;
		const bool NewFinishVisible = ConfirmedFinish && CurrentHistory && CurrentBest.has_value();
		const int MapPoints = After.m_MapPoints >= 0 ? After.m_MapPoints : Before.m_MapPoints;
		const bool ShowMapAward = FirstFinish && MapPoints >= 0;
		Snapshot.m_FirstFinishBasePoints = ShowMapAward ? Before.m_Points : std::nullopt;
		if(!Snapshot.m_ConfirmedAward && ShowMapAward && NewFinishVisible)
			Snapshot.m_ConfirmedAward = MapPoints;
		bool PointsCurrent = HadFinish || NewFinishVisible;
		if(FirstFinish && Before.m_Points && MapPoints >= 0 && After.m_Points)
			PointsCurrent &= *After.m_Points >= *Before.m_Points && *After.m_Points - *Before.m_Points >= MapPoints;
		Snapshot.m_Points = RemoteValue(After.m_Points, Before.m_Points, PointsCurrent);
		if(Snapshot.m_ConfirmedAward)
			ApplyGain(Snapshot, Before.m_Points, *Snapshot.m_ConfirmedAward);
		else
		{
			// 首通先列出地图分值，实际奖励确认后才计入总分。
			Snapshot.m_PointsGained = {ShowMapAward ? MapPoints : 0, EStatus::READY};
			if(Snapshot.m_FirstFinishBasePoints)
				Snapshot.m_Points = {*Snapshot.m_FirstFinishBasePoints, EStatus::STALE};
		}
		const bool PreviousProgressMatches = !Snapshot.m_Category.empty() && Before.m_ProgressCategory == Snapshot.m_Category;
		const bool CurrentProgressMatches = !Snapshot.m_Category.empty() && After.m_ProgressCategory == Snapshot.m_Category;
		const auto PreviousCompleted = PreviousProgressMatches ? Before.m_CompletedMaps : std::nullopt;
		const auto PreviousTotal = PreviousProgressMatches ? Before.m_TotalMaps : std::nullopt;
		const auto CurrentCompleted = CurrentProgressMatches ? After.m_CompletedMaps : std::nullopt;
		const auto CurrentTotal = CurrentProgressMatches ? After.m_TotalMaps : std::nullopt;
		const bool CurrentIncludesMap = CurrentProgressMatches && After.m_ProgressIncludesMap == true;
		bool ProgressCurrent = HadFinish || NewFinishVisible;
		if(FirstFinish)
		{
			if(CurrentProgressMatches && After.m_ProgressIncludesMap)
				ProgressCurrent = CurrentIncludesMap;
			else if(PreviousCompleted && CurrentCompleted)
				ProgressCurrent &= *CurrentCompleted > *PreviousCompleted;
		}
		Snapshot.m_CompletedMaps = RemoteValue(CurrentCompleted, PreviousCompleted, ProgressCurrent);
		Snapshot.m_TotalMaps = RemoteValue(CurrentTotal, PreviousTotal, CurrentTotal.has_value());
		if(FirstFinish && PreviousCompleted && PreviousTotal && Before.m_ProgressIncludesMap)
		{
			// 用同一份通关前目录计算。迟到的旧回包或重复刷新不会再次计入本图。
			const bool AddMap = !*Before.m_ProgressIncludesMap && *PreviousCompleted < *PreviousTotal;
			const int64_t LocalCompleted = *PreviousCompleted + (AddMap ? 1 : 0);
			if(!CurrentIncludesMap || !CurrentCompleted || *CurrentCompleted < LocalCompleted)
			{
				Snapshot.m_CompletedMaps = {LocalCompleted, EStatus::READY};
				Snapshot.m_TotalMaps = {*PreviousTotal, EStatus::READY};
			}
		}
	}
}
