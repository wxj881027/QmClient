#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_MUSIC_LYRICS_MUSIC_WORLD_LYRICS_STATE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_MUSIC_LYRICS_MUSIC_WORLD_LYRICS_STATE_H

#include "music_lyrics_display.h"

#include <game/client/QmUi/QmAnimationBackend.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/qmclient/netease/netease_lyric_timeline.h>
#include <game/client/components/qmclient/netease_hook/qm_netease_hook_protocol.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>

namespace QmMusicLyrics
{
	namespace world_lyrics = ui_token::world_lyrics;

	// 播放器有时仅上报时间轴和进度。只补当前时间段内的句子，保留间奏和显式空白行。
	inline SSourceSnapshot ResolveWorldLyric(SSourceSnapshot Source)
	{
		if(!Source.m_Active || Source.m_SongId == 0 || !Source.m_Original.empty() || !Source.m_pData)
			return Source;
		const auto Selected = NeteaseLyrics::SelectCurrentLine(Source.m_pData->m_Timeline, Source.m_PositionMs);
		if(Selected.m_pLine)
		{
			Source.m_Original = Selected.m_pLine->m_Text;
			Source.m_Translation = TranslationAt(*Source.m_pData, Selected.m_Index);
			Source.m_LineStartMs = Selected.m_pLine->m_StartMs;
			Source.m_LineEndMs = Selected.m_pLine->m_EndMs;
		}
		return Source;
	}

	// 示例只供预览使用，不参与社区歌词查询、岛上歌词、唱歌或哼歌。
	struct SWorldLyricPreviewSource
	{
		SSourceSnapshot m_Source;
		bool m_Example;
	};

	inline SWorldLyricPreviewSource WorldLyricPreviewSource(const SSourceSnapshot &Input, bool Playing, int64_t NowMs, std::string_view Translation)
	{
		const auto Source = ResolveWorldLyric(Input);
		if(Playing && Source.m_Active && Source.m_SongId != 0 && DisplayRows(Source.m_Original, Source.m_Translation, 0).m_Count > 0)
			return {Source, false};

		constexpr int64_t DurationMs = 4800;
		const int64_t Start = NowMs - NowMs % DurationMs;
		return {{1, 0, 0, true, nullptr, "Chasing the morning light", Translation, Start, Start + DurationMs, NowMs}, true};
	}

	enum class EWorldLyricStyle
	{
		KARAOKE,
		REVEAL,
		CLASSIC,
	};

	enum class EWorldLyricLayer
	{
		FOREGROUND,
		BACKGROUND,
	};

	using SWorldLyricPalette = world_lyrics::SPalette;

	inline ColorRGBA WorldLyricMixColor(const ColorRGBA &From, const ColorRGBA &To, float T)
	{
		return {mix(From.r, To.r, T), mix(From.g, To.g, T), mix(From.b, To.b, T), mix(From.a, To.a, T)};
	}

	inline SWorldLyricPalette WorldLyricPalette(int Preset)
	{
		const auto &aPalettes = world_lyrics::PALETTES;
		return Preset >= 0 && static_cast<size_t>(Preset) < std::size(aPalettes) ? aPalettes[Preset] : aPalettes[0];
	}

	inline ColorRGBA WorldLyricPaletteColor(const SWorldLyricPalette &Palette, float Y)
	{
		if(Y <= 0.0f)
			return Palette.m_Top;
		if(Y >= 1.0f)
			return Palette.m_Bottom;
		return WorldLyricMixColor(Palette.m_Top, Palette.m_Bottom, Y);
	}

	inline float WorldLyricFraction(double Elapsed, double Duration)
	{
		return static_cast<float>(std::clamp(Elapsed / Duration, 0.0, 1.0));
	}

	inline float WorldLyricSmooth(float T)
	{
		T = std::clamp(T, 0.0f, 1.0f);
		return T * T * (3.0f - 2.0f * T);
	}

	struct SWorldLyricTiming
	{
		float m_Characters = 0.0f;
		int m_WordStart = 0;
		int m_WordEnd = 0;
		float m_WordProgress = 0.0f;
	};

	struct SWorldLyricSettings
	{
		bool m_Follow = false;
		vec2 m_Offset = vec2(0.0f, 0.0f);
		float m_Zoom = 1.0f;
		bool m_Effects = false;
		// 设置页预览：歌曲名常显在预览框左上角，不随题头计时退场。
		bool m_Preview = false;
		SWorldLyricPalette m_Palette;
		std::string_view m_Title;
		std::string_view m_Artist;
	};
	struct SWorldLyric
	{
		bool m_Active = false;
		vec2 m_Anchor = vec2(0.0f, 0.0f);
		double m_CreatedAt = 0.0;
		double m_FadeAt = -1.0;
		float m_FadeAlpha = 1.0f;
		vec2 m_FadeOffset = vec2(0.0f, 0.0f);
		float m_Stagger = 0.0f;
		uint64_t m_Serial = 0;
		SWorldLyricTiming m_Timing;
		float m_LineProgress = 0.0f;
		int64_t m_LineStartMs = -1;
		std::string m_Original;
		std::string m_Translation;
		std::array<std::string, 2> m_aRows;
		std::array<int, 2> m_aCharacterCounts{};
		std::array<int, 2> m_aVisibleCharacters{};
		int m_RowCount = 0;
	};

	struct SWorldLyricVisual
	{
		vec2 m_Position = vec2(0.0f, 0.0f);
		float m_Alpha = 0.0f;
	};

	inline SWorldLyricVisual WorldLyricVisual(const SWorldLyric &Line, double Now)
	{
		if(!Line.m_Active)
			return {};
		if(Line.m_FadeAt >= 0.0)
		{
			const float T = WorldLyricFraction(Now - Line.m_FadeAt, world_lyrics::FADE_SECONDS);
			const float Fade = WorldLyricSmooth(T);
			return {Line.m_Anchor + Line.m_FadeOffset + vec2(world_lyrics::EXIT_DRIFT * Fade, -world_lyrics::EXIT_LIFT * Fade), Line.m_FadeAlpha * (1.0f - Fade)};
		}
		const float Age = static_cast<float>(std::max(0.0, Now - Line.m_CreatedAt));
		const float T = WorldLyricFraction(Age, world_lyrics::ENTER_SECONDS);
		const float Enter = 1.0f - (1.0f - T) * (1.0f - T) * (1.0f - T);
		const float WindX = std::sin(Age * world_lyrics::WIND_SLOW) + world_lyrics::WIND_SECONDARY * std::sin(Age * world_lyrics::WIND_FAST);
		const float WindY = std::sin(Age * world_lyrics::WIND_FAST) - world_lyrics::WIND_SECONDARY * std::sin(Age * world_lyrics::WIND_SLOW);
		return {
			Line.m_Anchor + vec2(Line.m_Stagger + world_lyrics::WIND_X * WindX, world_lyrics::ENTER_LIFT * (1.0f - Enter) + world_lyrics::WIND_Y * WindY),
			Enter};
	}

	inline int WorldLyricVisibleCharacters(const SWorldLyric &Line, size_t Row)
	{
		if(!Line.m_Active || Row >= Line.m_aVisibleCharacters.size())
			return 0;
		return Line.m_aVisibleCharacters[Row];
	}

	inline SWorldLyricTiming WorldLyricTimedCharacters(const SSourceSnapshot &Source, std::string_view Text, int CharacterCount)
	{
		if(Source.m_PositionMs < 0 || Source.m_LineStartMs < 0 || Text.empty())
			return {static_cast<float>(CharacterCount)};
		if(!Source.m_pData)
		{
			const float Progress = LyricProgress(Source);
			return {Progress >= 0.0f ? Progress * CharacterCount : static_cast<float>(CharacterCount)};
		}
		const auto &vLines = Source.m_pData->m_Timeline.m_vLines;
		auto It = std::lower_bound(vLines.begin(), vLines.end(), Source.m_LineStartMs,
			[](const NeteaseLyrics::SLine &Line, int64_t Start) { return Line.m_StartMs < Start; });
		// 来源快照和显示文字都可能在 UTF-8 边界截短，只匹配同一时间戳的原文前缀。
		for(; It != vLines.end() && It->m_StartMs == Source.m_LineStartMs; ++It)
			if(std::string_view(It->m_Text).starts_with(Source.m_Original))
				break;
		if(It == vLines.end() || It->m_StartMs != Source.m_LineStartMs || It->m_vWords.empty())
		{
			const float Progress = LyricProgress(Source);
			return {Progress >= 0.0f ? Progress * CharacterCount : static_cast<float>(CharacterCount)};
		}

		size_t Offset = 0;
		SWorldLyricTiming Timing;
		int CharactersBeforeWord = 0;
		int64_t PreviousStart = -1;
		bool Waiting = false;
		// 只遍历实际显示的前缀，不复制词表；每帧不分配，也不扫描整首歌词。
		for(const auto &Word : It->m_vWords)
		{
			if(Offset == Text.size())
				break;
			if(Word.m_Text.empty())
				continue;
			const size_t Length = std::min(Word.m_Text.size(), Text.size() - Offset);
			if(Word.m_StartMs < 0 || Word.m_EndMs < Word.m_StartMs || Word.m_StartMs < PreviousStart ||
				Text.substr(Offset, Length) != std::string_view(Word.m_Text).substr(0, Length))
				return {static_cast<float>(CharacterCount)};
			PreviousStart = Word.m_StartMs;
			const size_t Characters = str_utf8_offset_bytes_to_chars(Word.m_Text.c_str(), Length);
			// 末词可能只显示前缀，展开比例仍使用完整词的字符数。
			const size_t FullCharacters = Length == Word.m_Text.size() ? Characters :
										     str_utf8_offset_bytes_to_chars(Word.m_Text.c_str(), Word.m_Text.size());
			const float Progress = Source.m_PositionMs >= Word.m_EndMs   ? 1.0f :
					       Source.m_PositionMs <= Word.m_StartMs ? 0.0f :
										       WorldLyricFraction(static_cast<double>(Source.m_PositionMs) - Word.m_StartMs, static_cast<double>(Word.m_EndMs) - Word.m_StartMs);
			const float Sung = Progress == 1.0f ? static_cast<float>(Characters) : std::min(static_cast<float>(Characters), Progress * FullCharacters);
			if(!Waiting)
			{
				Timing.m_Characters += Sung;
				if(Progress > 0.0f && Progress < 1.0f && Sung < Characters)
				{
					Timing.m_WordStart = CharactersBeforeWord;
					Timing.m_WordEnd = CharactersBeforeWord + static_cast<int>(Characters);
					Timing.m_WordProgress = Progress;
				}
			}
			Waiting = Waiting || Sung < Characters;
			CharactersBeforeWord += static_cast<int>(Characters);
			Offset += Length;
		}
		// 不完整或不匹配的词时间保持整行可读。
		return Offset == Text.size() ? Timing : SWorldLyricTiming{static_cast<float>(CharacterCount)};
	}

	class CWorldLyricsState
	{
	public:
		static constexpr size_t SLOT_COUNT = 4;

	private:
		struct SIdentity
		{
			int m_Source;
			uint64_t m_SongId;
			uint64_t m_Generation;
			uint32_t m_ProducerPid;
			bool operator==(const SIdentity &) const = default;
		};
		SIdentity m_Identity{};
		bool m_HasIdentity = false;
		double m_LastNow = 0.0;
		int m_Language = -1;
		std::array<SWorldLyric, SLOT_COUNT> m_aLines;
		size_t m_Newest = 0;
		uint64_t m_Serial = 0;
		uint64_t m_Epoch = 0;
		vec2 m_FollowVelocity = vec2(0.0f, 0.0f);
		vec2 m_LastOffset = vec2(0.0f, 0.0f);
		SWorldLyricPalette m_StartPalette;
		SWorldLyricPalette m_TargetPalette;
		double m_PaletteAt = 0.0;
		double m_TitleAt = -1.0;
		std::array<char, 257> m_aTitle{};

		void FadeCurrent(double Now)
		{
			SWorldLyric &Line = m_aLines[m_Newest];
			if(!Line.m_Active || Line.m_FadeAt >= 0.0)
				return;
			const auto Visual = WorldLyricVisual(Line, Now);
			Line.m_FadeAt = Now;
			Line.m_FadeAlpha = Visual.m_Alpha;
			Line.m_FadeOffset = Visual.m_Position - Line.m_Anchor;
		}

		void UpdateTitle(const SSourceSnapshot &Source, const SWorldLyricSettings &Settings)
		{
			const SSongInfo *pSong = Source.m_pData ? &Source.m_pData->m_Song : nullptr;
			const std::string_view Title = pSong && !pSong->m_Title.empty() ? std::string_view(pSong->m_Title) : Settings.m_Title;
			const std::string_view Artist = pSong && !pSong->m_Artist.empty() ? std::string_view(pSong->m_Artist) : Settings.m_Artist;
			char *pOut = m_aTitle.data();
			size_t Remaining = m_aTitle.size();
			const auto Append = [&](std::string_view Text) {
				if(Text.empty())
					return;
				const size_t Count = QmNeteaseHook::CopyUtf8Truncated(pOut, Remaining, Text.data(), Text.size());
				pOut += Count;
				Remaining -= Count;
			};
			*pOut = '\0';
			Append(Title);
			if(!Title.empty() && !Artist.empty())
				Append(" · ");
			Append(Artist);
		}

		static void UpdateVisibleCharacters(SWorldLyric &Line, const SSourceSnapshot &Source, int Language)
		{
			const bool TranslationOnly = Language == static_cast<int>(EDisplayLanguage::TRANSLATION) &&
						     !Source.m_Translation.empty() && !IsBlankLyric(Source.m_Translation) && !IsLyricCredit(Source.m_Translation);
			Line.m_Timing = TranslationOnly ? SWorldLyricTiming{static_cast<float>(Line.m_aCharacterCounts[0])} :
							  WorldLyricTimedCharacters(Source, Line.m_aRows[0], Line.m_aCharacterCounts[0]);
			Line.m_aVisibleCharacters[0] = std::min(Line.m_aCharacterCounts[0], static_cast<int>(std::ceil(Line.m_Timing.m_Characters)));
			Line.m_aVisibleCharacters[1] = Line.m_aCharacterCounts[1];
			const float TranslationProgress = TranslationOnly ? LyricProgress(Source) : -1.0f;
			Line.m_LineProgress = TranslationProgress >= 0.0f    ? TranslationProgress :
					      Line.m_aCharacterCounts[0] > 0 ? Line.m_Timing.m_Characters / Line.m_aCharacterCounts[0] :
									       0.0f;
		}

	public:
		void Reset()
		{
			const uint64_t Serial = m_Serial;
			const uint64_t Epoch = m_Epoch;
			*this = {};
			m_Serial = Serial;
			m_Epoch = Epoch + 1;
		}

		uint64_t Epoch() const { return m_Epoch; }
		size_t SlotByAge(size_t Age) const { return (m_Newest + m_aLines.size() - Age) % m_aLines.size(); }
		const auto &Lines() const { return m_aLines; }
		const SWorldLyric &Current() const
		{
			static const SWorldLyric s_Empty;
			return m_aLines[m_Newest].m_FadeAt < 0.0 ? m_aLines[m_Newest] : s_Empty;
		}
		const SWorldLyric &Previous() const
		{
			return Current().m_Active ? m_aLines[SlotByAge(1)] : m_aLines[m_Newest];
		}
		bool HasLines() const
		{
			return std::any_of(m_aLines.begin(), m_aLines.end(), [](const SWorldLyric &Line) { return Line.m_Active; });
		}

		SWorldLyricPalette Palette(double Now) const
		{
			const float T = WorldLyricSmooth(WorldLyricFraction(Now - m_PaletteAt, world_lyrics::COLOR_SECONDS));
			if(T >= 1.0f)
				return m_TargetPalette;
			return {
				WorldLyricMixColor(m_StartPalette.m_Glow, m_TargetPalette.m_Glow, T),
				WorldLyricMixColor(m_StartPalette.m_Top, m_TargetPalette.m_Top, T),
				WorldLyricMixColor(m_StartPalette.m_Bottom, m_TargetPalette.m_Bottom, T)};
		}

		std::string_view Title() const { return m_aTitle.data(); }
		float TitleAlpha(double Now) const
		{
			if(m_TitleAt < 0.0 || Title().empty())
				return 0.0f;
			const double Age = Now - m_TitleAt;
			const float Enter = WorldLyricSmooth(WorldLyricFraction(Age, world_lyrics::ENTER_SECONDS));
			const float Exit = WorldLyricSmooth(WorldLyricFraction(world_lyrics::TITLE_SECONDS - Age, world_lyrics::TITLE_FADE_SECONDS));
			return world_lyrics::TITLE_ALPHA * Enter * Exit;
		}

		void Update(bool Available, int SourceId, const SSourceSnapshot &Input, int Language, vec2 Center, double Now, const SWorldLyricSettings &Settings = {})
		{
			if(!Available || Input.m_SongId == 0)
			{
				if(m_HasIdentity)
					Reset();
				return;
			}
			const vec2 Anchor = Center + Settings.m_Offset * Settings.m_Zoom;
			const auto Source = ResolveWorldLyric(Input);
			const SIdentity Identity{SourceId, Source.m_SongId, Source.m_Generation, Source.m_ProducerPid};
			const bool ResetIdentity = !m_HasIdentity || !(m_Identity == Identity) || Now < m_LastNow;
			const bool HasLine = Source.m_Active && !Source.m_Original.empty() && !IsBlankLyric(Source.m_Original) && !IsLyricCredit(Source.m_Original);
			const bool NewLine = HasLine && (ResetIdentity || !Current().m_Active ||
								Current().m_LineStartMs != Source.m_LineStartMs || Current().m_Original != Source.m_Original);
			const bool RowsChanged = HasLine && (NewLine || m_Language != Language || Current().m_Translation != Source.m_Translation);
			SWorldLyric Prepared;
			if(RowsChanged)
			{
				try
				{
					if(NewLine)
					{
						Prepared.m_Active = true;
						Prepared.m_Anchor = Anchor;
						Prepared.m_CreatedAt = Now;
						Prepared.m_LineStartMs = Source.m_LineStartMs;
						Prepared.m_Original = Source.m_Original;
					}
					Prepared.m_Translation = Source.m_Translation;
					const SDisplayRows Rows = DisplayRows(Source.m_Original, Source.m_Translation, Language);
					Prepared.m_RowCount = Rows.m_Count;
					for(size_t Index = 0; Index < Prepared.m_aRows.size(); ++Index)
					{
						Prepared.m_aRows[Index] = NeteaseLyrics::TruncateUtf8(Rows.m_aRows[Index], 1023);
						const auto &Text = Prepared.m_aRows[Index];
						Prepared.m_aCharacterCounts[Index] = static_cast<int>(str_utf8_offset_bytes_to_chars(Text.c_str(), Text.size()));
					}
					UpdateVisibleCharacters(Prepared, Source, Language);
				}
				catch(const std::bad_alloc &)
				{
					return;
				}
				catch(const std::length_error &)
				{
					return;
				}
			}
			// 候选准备成功后才提交时间与身份，分配失败时下一帧可以重试。
			if(ResetIdentity)
			{
				const auto OldPalette = Palette(Now);
				Reset();
				m_HasIdentity = true;
				m_Identity = Identity;
				m_StartPalette = m_TargetPalette = OldPalette;
			}
			if(!(m_TargetPalette == Settings.m_Palette))
			{
				m_StartPalette = Palette(Now);
				m_TargetPalette = Settings.m_Palette;
				m_PaletteAt = Now;
			}

			const float Dt = static_cast<float>(std::max(0.0, Now - m_LastNow));
			m_LastNow = Now;
			for(auto &Line : m_aLines)
				if(Line.m_FadeAt >= 0.0 && Now - Line.m_FadeAt >= world_lyrics::FADE_SECONDS)
					Line = {};
			if(!Settings.m_Preview && (!Settings.m_Effects || Now - m_TitleAt >= world_lyrics::TITLE_SECONDS))
				m_aTitle[0] = '\0';
			if(!HasLine)
			{
				FadeCurrent(Now);
				m_aLines[SlotByAge(m_aLines.size() - 1)] = {};
				return;
			}
			if(NewLine)
			{
				FadeCurrent(Now);
				if(HasLines())
				{
					const auto &Previous = m_aLines[m_Newest];
					const vec2 Delta = Anchor - Previous.m_Anchor;
					if(std::abs(Delta.x) < world_lyrics::LINE_WIDTH && std::abs(Delta.y) < world_lyrics::MAIN_SIZE + world_lyrics::TRANSLATION_SIZE + world_lyrics::STACK_GAP)
						Prepared.m_Stagger = Previous.m_Stagger > 0.0f ? -world_lyrics::STAGGER : world_lyrics::STAGGER;
				}
				m_Newest = (m_Newest + 1) % m_aLines.size();
				Prepared.m_Serial = ++m_Serial;
				m_aLines[m_Newest] = std::move(Prepared);
				m_FollowVelocity = vec2(0.0f, 0.0f);
				if(m_TitleAt < 0.0)
					m_TitleAt = Now;
			}
			else
			{
				SWorldLyric &Current = m_aLines[m_Newest];
				if(RowsChanged)
				{
					Current.m_Translation.swap(Prepared.m_Translation);
					Current.m_aRows.swap(Prepared.m_aRows);
					Current.m_aCharacterCounts = Prepared.m_aCharacterCounts;
					Current.m_aVisibleCharacters = Prepared.m_aVisibleCharacters;
					Current.m_Timing = Prepared.m_Timing;
					Current.m_LineProgress = Prepared.m_LineProgress;
					Current.m_RowCount = Prepared.m_RowCount;
				}
				else
					UpdateVisibleCharacters(Current, Source, Language);
				// 手动调位置时当前句立即重定位，单纯移动镜头或缩放仍遵循原锚点模式。
				if(Settings.m_Offset != m_LastOffset)
				{
					Current.m_Anchor = Anchor;
					m_FollowVelocity = vec2(0.0f, 0.0f);
				}
				else if(Settings.m_Follow)
				{
					static constexpr auto s_Follow = SUiSpringConfig::FromResponse(world_lyrics::FOLLOW_RESPONSE, world_lyrics::SPRING_DAMPING);
					QmSpringAdvance(Current.m_Anchor.x, m_FollowVelocity.x, Anchor.x, s_Follow, Dt);
					QmSpringAdvance(Current.m_Anchor.y, m_FollowVelocity.y, Anchor.y, s_Follow, Dt);
				}
				else
					m_FollowVelocity = vec2(0.0f, 0.0f);
			}
			if((Settings.m_Preview || (Settings.m_Effects && Now - m_TitleAt < world_lyrics::TITLE_SECONDS)) && m_aTitle[0] == '\0')
				UpdateTitle(Source, Settings);
			m_LastOffset = Settings.m_Offset;
			m_Language = Language;
		}
	};
}

#endif
