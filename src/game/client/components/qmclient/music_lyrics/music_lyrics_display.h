#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_MUSIC_LYRICS_MUSIC_LYRICS_DISPLAY_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_MUSIC_LYRICS_MUSIC_LYRICS_DISPLAY_H

#include "music_lyrics_metadata.h"
#include "music_lyrics_model.h"

#include <game/client/components/qmclient/netease/netease_lyric_timeline.h>

#include <algorithm>
#include <array>
#include <string>
#include <string_view>

namespace QmMusicLyrics
{
	enum class EDisplayLanguage
	{
		ORIGINAL,
		TRANSLATION,
		BILINGUAL,
	};

	struct SDisplayRows
	{
		std::array<std::string_view, 2> m_aRows{};
		int m_Count = 0;
	};

	inline bool IsBlankLyric(std::string_view Text)
	{
		while(!Text.empty())
		{
			char aPrefix[5] = {};
			Text.copy(aPrefix, std::min<size_t>(4, Text.size()));
			const char *pNext = aPrefix;
			const int Code = str_utf8_decode(&pNext);
			const size_t Length = std::min<size_t>(pNext - aPrefix, Text.size());
			if(!str_utf8_isspace(Code))
				return false;
			Text.remove_prefix(Length);
		}
		return true;
	}

	inline SDisplayRows DisplayRows(std::string_view Original, std::string_view Translation, int Language)
	{
		if(Original.empty() || IsBlankLyric(Original) || IsLyricCredit(Original))
			return {};
		if(IsBlankLyric(Translation) || IsLyricCredit(Translation))
			Translation = {};
		if(Language == static_cast<int>(EDisplayLanguage::TRANSLATION) && !Translation.empty())
			return {{{Translation, {}}}, 1};
		if(Language == static_cast<int>(EDisplayLanguage::BILINGUAL) && !Translation.empty() && Translation != Original)
			return {{{Original, Translation}}, 2};
		return {{{Original, {}}}, 1};
	}

	inline std::string_view TranslationAt(const SLyricsData &Data, int Index)
	{
		return Index >= 0 && static_cast<size_t>(Index) < Data.m_vTranslations.size() ?
			       std::string_view(Data.m_vTranslations[Index]) :
			       std::string_view();
	}

	// 借用的数据只在当前主线程更新期间有效，展示组件复制文字后才跨帧保存。
	struct SSourceSnapshot
	{
		uint64_t m_SongId = 0;
		uint64_t m_Generation = 0;
		uint32_t m_ProducerPid = 0;
		bool m_Active = false;
		const SLyricsData *m_pData = nullptr;
		std::string_view m_Original;
		std::string_view m_Translation;
		// 相同歌词可以在不同时间重复，用行时间戳区分每次出现。
		int64_t m_LineStartMs = -1;
		int64_t m_LineEndMs = -1;
		int64_t m_PositionMs = -1;
		// 平台真实曲目 ID；本地歌曲哈希不能用于社区歌词查询。
		std::string_view m_CatalogId;
		bool m_HasWordTiming = false;
	};

	// 时间轴由各来源持有。只记行号，播放进度仍逐帧更新，所有读端借用同一行和对应翻译。
	class CPlaybackLine
	{
		int m_Latest = -1;
		int m_Selected = -1;

	public:
		void Reset() { *this = {}; }

		void Update(const SLyricsData &Data, int64_t PositionMs, bool HoldGaps = false)
		{
			const auto &Timeline = Data.m_Timeline;
			const auto &vLines = Timeline.m_vLines;
			if(!Timeline.m_HasTiming || PositionMs < 0 || vLines.empty())
			{
				Reset();
				return;
			}
			// 每次用当前时间轴的两端校验区间。拖动、重载或同起点多句都沿原有 upper_bound 语义。
			if(m_Latest < 0 || static_cast<size_t>(m_Latest) >= vLines.size() ||
				vLines[m_Latest].m_StartMs > PositionMs ||
				(static_cast<size_t>(m_Latest) + 1 < vLines.size() && vLines[m_Latest + 1].m_StartMs <= PositionMs))
				m_Latest = NeteaseLyrics::SelectLatestStartedLine(Timeline, PositionMs).m_Index;
			m_Selected = m_Latest;
			if(!HoldGaps && m_Selected >= 0 && vLines[m_Selected].m_EndMs >= 0 && PositionMs >= vLines[m_Selected].m_EndMs)
				m_Selected = -1;
		}

		std::string_view Text(const SLyricsData &Data) const
		{
			const auto &vLines = Data.m_Timeline.m_vLines;
			return m_Selected >= 0 && static_cast<size_t>(m_Selected) < vLines.size() ? std::string_view(vLines[m_Selected].m_Text) : std::string_view();
		}

		SSourceSnapshot Snapshot(SSourceSnapshot Source, bool PublishText = true) const
		{
			if(Source.m_pData && m_Selected >= 0 && static_cast<size_t>(m_Selected) < Source.m_pData->m_Timeline.m_vLines.size())
			{
				const auto &Line = Source.m_pData->m_Timeline.m_vLines[m_Selected];
				if(PublishText)
				{
					Source.m_Original = Line.m_Text;
					Source.m_Translation = TranslationAt(*Source.m_pData, m_Selected);
				}
				Source.m_LineStartMs = Line.m_StartMs;
				Source.m_LineEndMs = Line.m_EndMs;
			}
			return Source;
		}
	};

	inline float LyricProgress(const SSourceSnapshot &Source)
	{
		if(!Source.m_Active || Source.m_Original.empty() || Source.m_PositionMs < 0 || Source.m_LineStartMs < 0)
			return -1.0f;
		int64_t End = Source.m_LineEndMs;
		if(End <= Source.m_LineStartMs && Source.m_pData != nullptr)
		{
			const auto &Lines = Source.m_pData->m_Timeline.m_vLines;
			const auto Next = std::upper_bound(Lines.begin(), Lines.end(), Source.m_LineStartMs,
				[](int64_t Start, const NeteaseLyrics::SLine &Line) { return Start < Line.m_StartMs; });
			if(Next != Lines.end())
				End = Next->m_StartMs;
		}
		if(End <= Source.m_LineStartMs)
			return -1.0f;
		return static_cast<float>(std::clamp((static_cast<double>(Source.m_PositionMs) - Source.m_LineStartMs) /
							     (static_cast<double>(End) - Source.m_LineStartMs),
			0.0, 1.0));
	}
	struct SHoldResolvedFrame
	{
		bool m_Active = false;
		SDisplayRows m_Rows{};
		float m_Progress = -1.0f;
	};

	inline int FindLatestDisplayableLine(const SLyricsData &Data, int64_t PositionMs, int Language)
	{
		if(!Data.HasLyrics() || !Data.m_Timeline.m_HasTiming || PositionMs < 0)
			return -1;
		const auto &vLines = Data.m_Timeline.m_vLines;
		auto It = std::upper_bound(vLines.begin(), vLines.end(), PositionMs,
			[](int64_t Position, const auto &Line) { return Position < Line.m_StartMs; });
		while(It != vLines.begin())
		{
			--It;
			const int Index = static_cast<int>(It - vLines.begin());
			if(DisplayRows(It->m_Text, TranslationAt(Data, Index), Language).m_Count > 0)
				return Index;
		}
		return -1;
	}

	class CLyricDisplayHold
	{
		int m_SourceId = 0;
		uint64_t m_SongId = 0;
		uint64_t m_Generation = 0;
		uint32_t m_ProducerPid = 0;
		bool m_HasHeld = false;
		std::string m_Original;
		std::string m_Translation;
		int64_t m_LineStartMs = -1;
		int m_Language = 0;
		int m_RowCount = 0;
		bool m_TranslationOnly = false;

		SDisplayRows HeldRows(int Language)
		{
			// 自持有文本，跨帧只保存行布局，不保留指向 string 内部的视图。
			if(!m_RowCount || Language != m_Language)
			{
				const auto Rows = DisplayRows(m_Original, m_Translation, Language);
				m_Language = Language;
				m_RowCount = Rows.m_Count;
				m_TranslationOnly = Rows.m_Count == 1 && Rows.m_aRows[0] == m_Translation;
				return Rows;
			}
			if(m_RowCount == 2)
				return {{{m_Original, m_Translation}}, 2};
			return {{{m_TranslationOnly ? m_Translation : m_Original, {}}}, 1};
		}

	public:
		void Reset()
		{
			if(m_SongId)
				*this = {};
		}

		SHoldResolvedFrame Resolve(int SourceId, const SSourceSnapshot &Source, int Language)
		{
			if(Source.m_SongId == 0)
			{
				Reset();
				return {};
			}
			if(SourceId != m_SourceId || Source.m_SongId != m_SongId || Source.m_Generation != m_Generation || Source.m_ProducerPid != m_ProducerPid)
			{
				Reset();
				m_SourceId = SourceId;
				m_SongId = Source.m_SongId;
				m_Generation = Source.m_Generation;
				m_ProducerPid = Source.m_ProducerPid;
			}

			std::string_view Original = Source.m_Original;
			std::string_view Translation = Source.m_Translation;
			int64_t Start = Source.m_LineStartMs;
			float Progress = 1.0f;
			if(Source.m_Active && m_HasHeld && Original == m_Original && Translation == m_Translation)
			{
				m_LineStartMs = Start;
				return {true, HeldRows(Language), LyricProgress(Source)};
			}
			if(Source.m_Active && DisplayRows(Original, Translation, Language).m_Count > 0)
				Progress = LyricProgress(Source);
			else if(Source.m_pData && Source.m_pData->HasLyrics() && Source.m_pData->m_Timeline.m_HasTiming && Source.m_PositionMs >= 0)
			{
				const int Index = FindLatestDisplayableLine(*Source.m_pData, Source.m_PositionMs, Language);
				if(Index < 0)
				{
					m_HasHeld = false;
					return {};
				}
				const auto &Line = Source.m_pData->m_Timeline.m_vLines[Index];
				Original = Line.m_Text;
				Translation = TranslationAt(*Source.m_pData, Index);
				Start = Line.m_StartMs;
			}
			else
			{
				if(!m_HasHeld || (Source.m_PositionMs >= 0 && m_LineStartMs >= 0 && Source.m_PositionMs < m_LineStartMs - 500))
					return {};
				const auto Rows = HeldRows(Language);
				return {Rows.m_Count > 0, Rows, 1.0f};
			}
			if(Original != m_Original || Translation != m_Translation)
			{
				// 两行都准备好容量再发布，避免分配失败时混合新旧歌词。
				m_Original.reserve(Original.size());
				m_Translation.reserve(Translation.size());
				m_Original.assign(Original);
				m_Translation.assign(Translation);
				m_RowCount = 0;
			}
			m_LineStartMs = Start;
			m_HasHeld = true;
			return {true, HeldRows(Language), Progress};
		}
	};
}

#endif
