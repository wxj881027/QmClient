#include "qm_qqmusic_protocol.h"

#include <engine/external/json-parser/json.h>
#include <engine/external/zlib/zlib.h>

#include <game/client/components/qmclient/music_lyrics/music_lyrics_qrc.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <vector>

namespace QmMusicHook::QQMusic
{
	namespace
	{
		// PlayerCap 的旧版兼容表只按实测版本使用，不猜测邻近版本。
		constexpr SOffsets OFFSETS[] = {
			{20, 5, 0xB63ED0, 0x70, 0x74, 0x78, 0x40, 0x44, 0x68, 0, 0, 0, 0xB61E78, true, true},
			{21, 81, 0xB75840, 0, 0x18, 0x30, 0x60, 0x68, 0x6C, 0, 0, 0, 0, false, false},
			{22, 16, 0xC87C80, 0, 0x18, 0x30, 0x60, 0x68, 0x6C, 0, 0xC157D8, 0x618, 0, false, false},
			{22, 22, 0xC95EA0, 0x80, 0x98, 0xB0, 0xE0, 0xE8, 0xEC, 0, 0xC23994, 0x798, 0, false, false},
			{22, 31, 0xC332D8, 0, 4, 8, 0x71FD8, 0x10, 0x0C, 0x71FE0, 0, 0, 0, true, false},
			{22, 41, 0xC40548, 0, 4, 8, 0x722E8, 0x10, 0x0C, 0x722F0, 0, 0, 0, true, false},
			{22, 52, 0xC58BD0, 0, 4, 8, 0x726C0, 0x10, 0x0C, 0x726C8, 0, 0, 0, true, false},
			{22, 60, 0xC6DBA0, 0, 4, 8, 0x726F0, 0x10, 0x0C, 0x726F8, 0, 0, 0, true, false}};

		// QQ 音乐 x86 曲目特征参考 TaskbarLyrics 的 QqMusicModuleLayout.cs（MIT，见 license.txt）。
		// 地址、调用距离和短跳转会随构建改变，用 -1 跳过，另核对同一对象的相邻字段。
		constexpr int16_t PLAYING_GETTER[] = {
			0x59, 0x8b, 0xe5, 0x5d, 0xc3, 0xb8, -1, -1, -1, -1, 0x8b, 0x4d, 0xf4, 0x64,
			0x89, 0x0d, 0, 0, 0, 0, 0x59, 0x8b, 0xe5, 0x5d, 0xc3, 0x68, -1, -1, -1, -1};
		constexpr int16_t PLAYING_INIT[] = {
			0x83, 0x3d, -1, -1, -1, -1, 0xff, 0x75, -1, 0xb9, -1, -1, -1, -1,
			0xc7, 0x45, 0xfc, 0, 0, 0, 0, 0xe8, -1, -1, -1, -1, 0x68, -1, -1, -1, -1, 0xe8};
		constexpr int16_t SESSION_INIT_ALIGNED[] = {
			0x8d, 0x4d, 0xd4, 0x0f, 0x57, 0xc0, 0xa3, -1, -1, -1, -1, 0x66, 0x0f, 0x13, 0x05,
			-1, -1, -1, -1, 0x0f, 0x28, 0x05, -1, -1, -1, -1, 0x0f, 0x29, 0x05,
			-1, -1, -1, -1, 0x0f, 0x57};
		constexpr int16_t SESSION_INIT_UNALIGNED[] = {
			0x0f, 0x57, 0xc0, 0x89, 0x45, 0xe4, 0x66, 0x0f, 0x13, 0x05, -1, -1, -1, -1,
			0x0f, 0x28, 0x05, -1, -1, -1, -1, 0x0f, 0x11, 0x05, -1, -1, -1, -1,
			0xc7, 0x45, 0xe8, 0x0f, 0, 0, 0};

		uint32_t ReadOperand(const uint8_t *pBytes)
		{
			return uint32_t(pBytes[0]) | (uint32_t(pBytes[1]) << 8) | (uint32_t(pBytes[2]) << 16) | (uint32_t(pBytes[3]) << 24);
		}

		bool ValidMid(std::string_view Mid)
		{
			return Mid.size() == 14 && std::all_of(Mid.begin(), Mid.end(), [](unsigned char C) {
				return (C >= '0' && C <= '9') || (C >= 'A' && C <= 'Z') || (C >= 'a' && C <= 'z');
			});
		}

		const json_value *Field(const json_value *pObject, std::string_view Name)
		{
			if(!pObject || pObject->type != json_object)
				return nullptr;
			for(unsigned i = 0; i < pObject->u.object.length; ++i)
			{
				const auto &Entry = pObject->u.object.values[i];
				if(std::string_view(Entry.name, Entry.name_length) == Name)
					return Entry.value;
			}
			return nullptr;
		}

		bool IsInteger(const json_value *pValue, int64_t Value)
		{
			return pValue && pValue->type == json_integer && pValue->u.integer == Value;
		}

		std::string String(const json_value *pValue)
		{
			return pValue && pValue->type == json_string ? std::string(pValue->u.string.ptr, pValue->u.string.length) : std::string();
		}

		int HexDigit(char C)
		{
			if(C >= '0' && C <= '9')
				return C - '0';
			if(C >= 'a' && C <= 'f')
				return C - 'a' + 10;
			if(C >= 'A' && C <= 'F')
				return C - 'A' + 10;
			return -1;
		}

		bool DecodeLyric(std::string_view Raw, std::string &Out)
		{
			Out.clear();
			const bool Hex = !Raw.empty() && std::all_of(Raw.begin(), Raw.end(), [](char C) { return HexDigit(C) >= 0; });
			if(Hex)
			{
				if(Raw.size() % 16 != 0)
					return false;
				std::vector<uint8_t> Cipher(Raw.size() / 2);
				for(size_t i = 0; i < Cipher.size(); ++i)
					Cipher[i] = static_cast<uint8_t>((HexDigit(Raw[i * 2]) << 4) | HexDigit(Raw[i * 2 + 1]));
				std::vector<uint8_t> Plain;
				constexpr char KEY[] = "!@#)(*$%123ZXC!@!@#)(NHL";
				static_assert(sizeof(KEY) == 25);
				if(!QmMusicLyrics::QrcTripleDesDecrypt(Cipher.data(), Cipher.size(), reinterpret_cast<const uint8_t *>(KEY), &Plain))
					return false;
				Out.resize(2 * 1024 * 1024);
				uLongf Size = static_cast<uLongf>(Out.size());
				if(uncompress(reinterpret_cast<Bytef *>(Out.data()), &Size, Plain.data(), static_cast<uLong>(Plain.size())) != Z_OK)
				{
					Out.clear();
					return false;
				}
				Out.resize(Size);
			}
			else
				Out.assign(Raw);
			if(Out.find("LyricContent=\"") != std::string::npos)
			{
				std::string Content;
				if(!QmMusicLyrics::ExtractQrcLyricContent(Out, &Content))
					return false;
				Out = std::move(Content);
			}
			else
			{
				// 复用 XML 属性解码处理官方接口的实体，先保护原有引号。
				std::string Attribute;
				for(char C : Out)
					Attribute += C == '"' ? "&quot;" : std::string(1, C);
				QmMusicLyrics::ExtractQrcLyricContent("LyricContent=\"" + Attribute + "\"", &Out);
			}
			return true;
		}
	}

	const SOffsets *FindOffsets(int Major, int Minor)
	{
		for(const auto &Offsets : OFFSETS)
			if(Offsets.m_Major == Major && Offsets.m_Minor == Minor)
				return &Offsets;
		return nullptr;
	}

	std::optional<SPlayerLayout> FindPlayerLayout(std::span<const uint8_t> Code, uint32_t ModuleBase, uint32_t DataRva, uint32_t DataSize)
	{
		static_assert(sizeof(SPlayerSession) == 16);
		const int64_t DataStart = int64_t{ModuleBase} + DataRva;
		const int64_t DataEnd = DataStart + DataSize;
		if(ModuleBase < 0x10000 || !DataRva || DataEnd > (int64_t{1} << 32))
			return std::nullopt;

		// 只接受已加载模块自身数据段中的唯一引用。缺失用 0，歧义用 -1，不能让另一条特征掩盖歧义。
		const auto FindField = [&](std::span<const int16_t> Pattern, size_t Operand, int64_t FieldSize, auto Related) -> int64_t {
			auto Remaining = Code;
			int64_t Result = 0;
			while(Remaining.size() >= Pattern.size())
			{
				const auto *pMatch = static_cast<const uint8_t *>(std::memchr(Remaining.data(), Pattern.front(), Remaining.size() - Pattern.size() + 1));
				if(!pMatch)
					break;
				Remaining = Remaining.subspan(static_cast<size_t>(pMatch - Remaining.data()) + 1);
				if(!std::equal(Pattern.begin(), Pattern.end(), pMatch, [](int16_t Expected, uint8_t Byte) { return Expected < 0 || Expected == Byte; }))
					continue;
				const int64_t Address = ReadOperand(pMatch + Operand);
				if(Address < DataStart || Address + FieldSize > DataEnd || !Related(pMatch, Address))
					continue;
				if(Result != 0)
					return -1;
				Result = Address;
			}
			return Result;
		};

		const int64_t Playing = FindField(PLAYING_GETTER, 6, sizeof(uint64_t), [](const uint8_t *p, int64_t Address) {
			return ReadOperand(p + 26) == Address - 4;
		});
		if(Playing <= 0)
			return std::nullopt;
		const int64_t Initialized = FindField(PLAYING_INIT, 10, sizeof(uint64_t), [](const uint8_t *p, int64_t Address) {
			return ReadOperand(p + 2) == Address - 4;
		});
		if(Playing != Initialized)
			return std::nullopt;

		const int64_t Aligned = FindField(SESSION_INIT_ALIGNED, 15, sizeof(SPlayerSession), [](const uint8_t *p, int64_t Address) {
			return ReadOperand(p + 7) == Address + 8 && ReadOperand(p + 29) == Address + 16;
		});
		const int64_t Unaligned = FindField(SESSION_INIT_UNALIGNED, 10, sizeof(SPlayerSession), [](const uint8_t *p, int64_t Address) {
			return ReadOperand(p + 24) == Address + 8;
		});
		if(Aligned < 0 || Unaligned < 0 || (Aligned && Unaligned && Aligned != Unaligned))
			return std::nullopt;
		const int64_t Session = std::max(Aligned, Unaligned);
		if(!Session || (Playing < Session + 16 && Session < Playing + 8))
			return std::nullopt;
		return SPlayerLayout{static_cast<uint32_t>(Playing - ModuleBase), static_cast<uint32_t>(Session - ModuleBase)};
	}

	bool IsCurrentSession(uint64_t PlayingId, const SPlayerSession &Session)
	{
		// 歌词接口使用会话的数字 songId。完整 ID 只用于交叉校验，不能把启动恢复记录当作正在播放的歌曲。
		return PlayingId > 0 && PlayingId <= INT64_MAX && Session.m_SongId == static_cast<uint32_t>(PlayingId) &&
		       Session.m_SongId > 0 && Session.m_SongId < 0x3F000000 &&
		       Session.m_DurationMs > 0 && Session.m_DurationMs <= 86400000 && Session.m_PositionMs <= Session.m_DurationMs + 2000;
	}

	std::optional<SAttachment> ResolveAttachment(EAttachProbe Probe, uint32_t ModuleSize, int Major, int Minor, std::optional<SPlayerLayout> Layout)
	{
		if(Probe == EAttachProbe::UNAVAILABLE)
			return std::nullopt;
		constexpr const char *pUnsupported = "QQ Music version is unsupported";
		if(Probe == EAttachProbe::UNSUPPORTED)
			return SAttachment{nullptr, pUnsupported, {}};

		if(Layout && (uint64_t{Layout->m_PlayingIdRva} + sizeof(uint64_t) > ModuleSize ||
				     uint64_t{Layout->m_SessionRva} + sizeof(SPlayerSession) > ModuleSize))
			Layout.reset();
		const SOffsets *pOffsets = FindOffsets(Major, Minor);
		if(!pOffsets && !Layout)
			return SAttachment{nullptr, std::string(pUnsupported) + " (" + std::to_string(Major) + "." + std::to_string(Minor) + ")", {}};
		if(pOffsets)
		{
			const uint32_t LargestField = std::max({pOffsets->m_SongId, pOffsets->m_Duration, pOffsets->m_SessionDuration, pOffsets->m_Progress});
			if(pOffsets->m_Struct + LargestField + 4 >= ModuleSize || pOffsets->m_TimerPointer >= ModuleSize || pOffsets->m_AbsoluteProgress >= ModuleSize)
				pOffsets = nullptr;
			// 同版号补丁也可能移动播放对象。只有两种定位结果一致才沿用旧版的附加信息。
			else if(Layout && pOffsets->m_Struct + pOffsets->m_SongId != Layout->m_SessionRva)
				pOffsets = nullptr;
		}
		return SAttachment{pOffsets, Layout || pOffsets ? "" : pUnsupported, Layout};
	}

	std::string ExtractSongMid(std::string_view StreamUrl, std::string_view Parameters)
	{
		const size_t Scheme = StreamUrl.find("://");
		if(Scheme != std::string_view::npos && (StreamUrl.substr(0, Scheme) == "https" || StreamUrl.substr(0, Scheme) == "http"))
		{
			const size_t Path = StreamUrl.find('/', Scheme + 3);
			const auto Host = StreamUrl.substr(Scheme + 3, Path - (Scheme + 3));
			const auto Suffix = std::string_view(".qqmusic.qq.com");
			if(Path != std::string_view::npos && Host.size() > Suffix.size() && Host.substr(Host.size() - Suffix.size()) == Suffix)
			{
				const auto File = StreamUrl.substr(StreamUrl.rfind('/') + 1);
				const auto Mid = File.substr(0, File.find('.'));
				if(ValidMid(Mid))
					return std::string(Mid);
			}
		}
		while(!Parameters.empty())
		{
			const size_t End = Parameters.find('&');
			const auto Param = Parameters.substr(0, End);
			if(Param.substr(0, 2) == "0=" && ValidMid(Param.substr(2)))
				return std::string(Param.substr(2));
			if(End == std::string_view::npos)
				break;
			Parameters.remove_prefix(End + 1);
		}
		return {};
	}

	bool DecodeSsoLayout(const unsigned char *pData, size_t Size, SSsoLayout &Out)
	{
		Out = {};
		if(!pData || Size < 24)
			return false;
		uint32_t Capacity;
		std::memcpy(&Out.m_Length, pData + 16, 4);
		std::memcpy(&Capacity, pData + 20, 4);
		if(Out.m_Length == 0 || Out.m_Length >= 1024 || Out.m_Length > Capacity)
			return false;
		if(Capacity > 15)
		{
			std::memcpy(&Out.m_Pointer, pData, 4);
			return Out.m_Pointer >= 0x10000;
		}
		return Out.m_Length <= 15;
	}

	bool ParseLyricsResponse(std::string_view Json, uint32_t ExpectedSongId, bool MidRequest, SLyrics &Out)
	{
		Out = {};
		if(Json.size() > 4 * 1024 * 1024)
			return false;
		std::unique_ptr<json_value, decltype(&json_value_free)> Root(json_parse(Json.data(), Json.size()), json_value_free);
		const json_value *pData = Root.get();
		if(MidRequest)
		{
			if(!IsInteger(Field(pData, "retcode"), 0))
				return false;
		}
		else
		{
			const auto *pRequest = Field(pData, "req_0");
			if(!IsInteger(Field(pRequest, "code"), 0))
				return false;
			pData = Field(pRequest, "data");
			if(!pData || pData->type != json_object)
				return false;
			// 同一接口有 songID/songId 两种字段拼写；有字段时必须精确匹配。
			const auto *pSongId = Field(pData, "songID");
			if(!pSongId)
				pSongId = Field(pData, "songId");
			if(ExpectedSongId == 0 || (pSongId && !IsInteger(pSongId, ExpectedSongId)))
				return false;
		}
		const auto *pLyric = Field(pData, "lyric");
		if(!pLyric || pLyric->type != json_string)
			return false;
		SLyrics Result;
		if(!DecodeLyric(String(pLyric), Result.m_Content))
			return false;
		if(!Result.m_Content.empty())
		{
			NeteaseLyrics::STimeline Timeline;
			if(QmMusicLyrics::ParseQrcRlrc(Result.m_Content, &Timeline))
				Result.m_Type = "qrc";
			else if(NeteaseLyrics::ParseLrc(Result.m_Content, &Timeline))
				Result.m_Type = "lrc";
			else
				return false;
		}
		DecodeLyric(String(Field(pData, "trans")), Result.m_Translation);
		Out = std::move(Result);
		return true;
	}

	bool CPlaybackClock::Update(std::string_view Identity, int64_t PositionMs, int64_t NowMs)
	{
		if(m_Identity != Identity)
		{
			m_Identity = Identity;
			m_Playing = false;
			m_LastAdvanceAt = NowMs;
		}
		else if(PositionMs != m_LastPosition)
		{
			const int64_t Advance = PositionMs - m_LastPosition;
			// 暂停拖动进度只更新位置；后续自然推进后才判恢复。
			m_Playing = Advance > 0 && Advance <= NowMs - m_LastObservedAt + 1500;
			m_LastAdvanceAt = NowMs;
		}
		else if(NowMs - m_LastAdvanceAt >= 1200)
			m_Playing = false;
		m_LastPosition = PositionMs;
		m_LastObservedAt = NowMs;
		return m_Playing;
	}

	bool CSongIdentity::SSong::Matches(std::string_view Title, std::string_view Artist, uint32_t DurationMs) const
	{
		const uint32_t DurationDelta = std::max(m_DurationMs, DurationMs) - std::min(m_DurationMs, DurationMs);
		const bool ArtistConflict = !m_Artist.empty() && !Artist.empty() && m_Artist != Artist;
		return m_Title == Title && !ArtistConflict && DurationDelta <= 1000;
	}

	std::string CSongIdentity::Update(std::string_view Title, std::string_view Artist, uint32_t DurationMs, std::string_view Key, int64_t NowMs)
	{
		// 只用已确认的元数据校验旧 ID。播放器短暂发布占位标题时，不覆盖这份基线。
		if(Key.empty() || (Key == m_Confirmed.m_Key && !m_Confirmed.Matches(Title, Artist, DurationMs)))
		{
			Suspend();
			return {};
		}
		// ID 和标题可能分帧到达。候选歌曲变化时重新等待，避免把旧标题和新 ID 配对。
		if(m_Candidate.m_Key != Key || !m_Candidate.Matches(Title, Artist, DurationMs))
		{
			m_Candidate.m_Key = Key;
			m_Candidate.m_Title = Title;
			m_Candidate.m_Artist = Artist;
			m_Candidate.m_DurationMs = DurationMs;
			m_CandidateSince = NowMs;
			return {};
		}
		if(m_Candidate.m_Artist.empty() && !Artist.empty())
			m_Candidate.m_Artist = Artist;
		if(NowMs - m_CandidateSince < 250)
			return {};
		if(Key != m_Confirmed.m_Key)
			m_Confirmed = m_Candidate;
		else if(m_Confirmed.m_Artist.empty() && !m_Candidate.m_Artist.empty())
			m_Confirmed.m_Artist = m_Candidate.m_Artist;
		return m_Confirmed.m_Key;
	}

	void CSongIdentity::Suspend()
	{
		m_Candidate.m_Key.clear();
	}
}
