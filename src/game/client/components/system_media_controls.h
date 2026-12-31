// 请抬头享受阳光｜日子很好 我很我---------致咩子
#ifndef GAME_CLIENT_COMPONENTS_SYSTEM_MEDIA_CONTROLS_H
#define GAME_CLIENT_COMPONENTS_SYSTEM_MEDIA_CONTROLS_H

#include "system_media_controls_timeline.h"

#include <base/str.h>

#include <engine/graphics.h>

#include <game/client/component.h>
#include <game/client/components/qmclient/media_command_queue.h>
#include <game/client/components/qmclient/media_worker.h>
#include <game/client/components/qmclient/netease_hook/qm_netease_hook_provider.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace SystemMediaControls
{
	constexpr uint32_t ALBUM_ART_MAX_DIMENSION = 256;
	// 网易云 Hook 是跨进程共享内存读取，按墙钟限流而不是主循环帧数；
	// 菜单空闲时主循环可能达到上万 Hz，三帧限流会变成每秒数千次读取。
	constexpr int64_t NETEASE_HOOK_REFRESH_INTERVAL_MS = 50;

	inline bool ShouldRefreshNeteaseHookSnapshot(int64_t NowTicks, int64_t LastReadTicks, bool HasRead, int64_t IntervalTicks)
	{
		if(!HasRead || NowTicks < LastReadTicks)
			return true;
		return NowTicks - LastReadTicks >= IntervalTicks;
	}

	inline bool SameSmtcSession(const void *pLeft, std::string_view LeftAppId, const void *pRight, std::string_view RightAppId)
	{
		return pLeft != nullptr && pLeft == pRight && LeftAppId == RightAppId;
	}

	enum class ESessionActivity
	{
		CLOSED = -1,
		STOPPED,
		UNKNOWN,
		PAUSED,
		PLAYING,
	};

	inline int SessionActivityPriority(ESessionActivity Activity, bool HasMetadata)
	{
		return HasMetadata ? static_cast<int>(Activity) : -1;
	}

	inline ESessionActivity SmtcPlayingActivity(const STimelineProperties &Timeline, int64_t NowUtc100ns, double PlaybackRate)
	{
		return MediaTimelineLooksStale(Timeline, NowUtc100ns, PlaybackRate) ? ESessionActivity::PAUSED : ESessionActivity::PLAYING;
	}

	// 同分保留系统当前会话。当前会话无效时取第一个最高分，负分不可选。
	inline int PickMediaSession(const int *pPriorities, int Count, int CurrentIndex)
	{
		int Best = CurrentIndex >= 0 && CurrentIndex < Count && pPriorities[CurrentIndex] >= 0 ? CurrentIndex : -1;
		for(int i = 0; i < Count; ++i)
		{
			if(pPriorities[i] >= 0 && (Best < 0 || pPriorities[i] > pPriorities[Best]))
				Best = i;
		}
		return Best;
	}

	struct SMediaText
	{
		std::string m_Title;
		std::string m_Artist;
		std::string m_Album;

		bool Empty() const { return m_Title.empty() && m_Artist.empty() && m_Album.empty(); }
		bool operator==(const SMediaText &Other) const = default;
	};

	inline std::string TrimMediaText(std::string Value)
	{
		Value.erase(0, str_utf8_skip_whitespaces(Value.c_str()) - Value.c_str());
		str_utf8_trim_right(Value.data());
		Value.resize(str_length(Value.c_str()));
		return Value;
	}

	inline std::string SelectMediaArtist(std::string Artist, std::string AlbumArtist, std::string Subtitle)
	{
		Artist = TrimMediaText(std::move(Artist));
		if(!Artist.empty())
			return Artist;
		AlbumArtist = TrimMediaText(std::move(AlbumArtist));
		return AlbumArtist.empty() ? TrimMediaText(std::move(Subtitle)) : std::move(AlbumArtist);
	}

	using TSmtcTime = std::chrono::steady_clock::time_point;
	constexpr auto SMTC_METADATA_RETRY_DELAY = std::chrono::milliseconds(150);

	// 合并播放器连续派发的进度和元数据事件。只限制事件驱动的重读，控制命令和定时轮询仍可提前唤醒。
	class CSmtcRefreshSchedule
	{
		TSmtcTime m_NextEventAllowed = TSmtcTime::min();
		TSmtcTime m_Wakeup = TSmtcTime::max();
		bool m_MediaPropertiesChanged = false;

	public:
		bool NotifyEvent(bool MediaPropertiesChanged)
		{
			m_MediaPropertiesChanged |= MediaPropertiesChanged;
			if(m_Wakeup <= m_NextEventAllowed)
				return false;
			m_Wakeup = m_NextEventAllowed;
			return true;
		}

		void NotifyImmediate(bool MediaPropertiesChanged)
		{
			m_MediaPropertiesChanged |= MediaPropertiesChanged;
			m_Wakeup = TSmtcTime::min();
		}

		TSmtcTime NextRefresh(TSmtcTime Poll) const { return std::min(Poll, m_Wakeup); }
		bool HasMediaPropertiesChange() const { return m_MediaPropertiesChanged; }

		bool BeginRefresh(TSmtcTime Now)
		{
			m_Wakeup = TSmtcTime::max();
			m_NextEventAllowed = Now + SMTC_METADATA_RETRY_DELAY;
			return std::exchange(m_MediaPropertiesChanged, false);
		}
	};

	class CSmtcMetadataRecovery
	{
	public:
		bool KeepCachedAfterFailure(TSmtcTime Now)
		{
			if(!m_FirstFailure)
				m_FirstFailure = Now;
			return ++m_Failures < 3 && Now - *m_FirstFailure < std::chrono::milliseconds(1200);
		}

		void Reset() { *this = {}; }

	private:
		std::optional<TSmtcTime> m_FirstFailure;
		int m_Failures = 0;
	};

	enum class EMediaRequestStatus
	{
		PENDING,
		COMPLETE,
		FAILED,
	};

	template<typename TReadStatus, typename TStopRequested, typename TNow, typename TSleep>
	bool WaitForMediaRequest(TReadStatus ReadStatus, TStopRequested StopRequested, TNow Now, TSleep Sleep, std::chrono::steady_clock::duration Budget = std::chrono::seconds(3))
	{
		using TDuration = std::chrono::steady_clock::duration;
		constexpr auto PollInterval = std::chrono::duration_cast<TDuration>(std::chrono::milliseconds(20));
		const auto Deadline = Now() + Budget;
		while(!StopRequested())
		{
			const auto Status = ReadStatus();
			if(Status != EMediaRequestStatus::PENDING)
				return Status == EMediaRequestStatus::COMPLETE;
			const auto Remaining = Deadline - Now();
			if(Remaining <= TDuration::zero())
				return false;
			Sleep(std::min(Remaining, PollInterval));
		}
		return false;
	}

	struct SAlbumArtKey
	{
		uint64_t m_SessionGeneration;
		SMediaText m_Text;

		bool operator==(const SAlbumArtKey &Other) const = default;
	};

	struct SAlbumArtFingerprint
	{
		size_t m_ByteCount;
		uint64_t m_Hash;

		bool operator==(const SAlbumArtFingerprint &Other) const = default;
	};

	inline SAlbumArtFingerprint AlbumArtFingerprint(std::span<const uint8_t> Pixels)
	{
		uint64_t Hash = 14695981039346656037ULL;
		for(uint8_t Byte : Pixels)
			Hash = (Hash ^ Byte) * 1099511628211ULL;
		return {Pixels.size(), Hash};
	}

	enum class EAlbumArtProbeResult
	{
		PUBLISH,
		UNCHANGED,
		RETRY_MISSING,
		RETRY_PREVIOUS,
		NO_ART,
	};

	class CAlbumArtRefresh
	{
	public:
		bool BeginTrack(SAlbumArtKey Key, TSmtcTime Now)
		{
			if(m_Key == Key)
				return false;
			m_Key = std::move(Key);
			if(m_CurrentFingerprint)
				m_PreviousFingerprint = std::exchange(m_CurrentFingerprint, std::nullopt);
			m_Reload = false;
			m_Pending = false;
			m_NextProbe = Now;
			RequestProbe(Now);
			return true;
		}

		void RequestProbe(TSmtcTime Now, bool Reload = false)
		{
			if(!m_Key)
				return;
			if(Reload)
				m_NextProbe = std::min(m_NextProbe, m_EarliestReload);
			m_Reload |= Reload;
			if(!m_Pending)
			{
				m_Pending = true;
				m_Deadline = Now + std::chrono::seconds(4);
				m_Backoff = std::chrono::milliseconds(150);
			}
		}

		TSmtcTime NextProbe() const { return m_Pending ? m_NextProbe : TSmtcTime::max(); }
		bool ProbeDue(TSmtcTime Now) const { return Now >= NextProbe(); }

		// 读取中再收到元数据事件时，先让下一轮核对曲目，不沿用已到期的截止时间反复启动解码。
		void DeferProbe(TSmtcTime Now)
		{
			m_NextProbe = Now + m_Backoff;
			m_Backoff = std::min(m_Backoff * 2, std::chrono::milliseconds(750));
		}

		EAlbumArtProbeResult FinishProbe(TSmtcTime Now, std::optional<SAlbumArtFingerprint> Fingerprint)
		{
			const bool PreviousArt = Fingerprint && !m_CurrentFingerprint && Fingerprint == m_PreviousFingerprint;
			if(Now < m_Deadline && (!Fingerprint || PreviousArt))
			{
				DeferProbe(Now);
				m_NextProbe = std::min(m_Deadline, m_NextProbe);
				return PreviousArt ? EAlbumArtProbeResult::RETRY_PREVIOUS : EAlbumArtProbeResult::RETRY_MISSING;
			}

			m_Pending = false;
			// 同曲目按元数据轮询周期复查。上传失败和图形重建可提前重试，但不能逐帧重传。
			m_EarliestReload = Now + SMTC_METADATA_RETRY_DELAY;
			m_NextProbe = Fingerprint ? Now + std::chrono::seconds(1) : m_EarliestReload;
			const bool Reload = std::exchange(m_Reload, false);
			if(!Fingerprint)
				return EAlbumArtProbeResult::NO_ART;
			if(Fingerprint == m_CurrentFingerprint && !Reload)
				return EAlbumArtProbeResult::UNCHANGED;
			m_CurrentFingerprint = Fingerprint;
			return EAlbumArtProbeResult::PUBLISH;
		}

	private:
		std::optional<SAlbumArtKey> m_Key;
		std::optional<SAlbumArtFingerprint> m_PreviousFingerprint;
		std::optional<SAlbumArtFingerprint> m_CurrentFingerprint;
		TSmtcTime m_Deadline{};
		TSmtcTime m_NextProbe{};
		TSmtcTime m_EarliestReload{};
		std::chrono::milliseconds m_Backoff{};
		bool m_Pending = false;
		bool m_Reload = false;
	};

	using TAlbumArtTextures = std::array<IGraphics::CTextureHandle, 2>;

	inline TAlbumArtTextures RetireAlbumArtTextures(TAlbumArtTextures Current, TAlbumArtTextures &Outgoing)
	{
		if(!Current[0].IsValid() && !Current[1].IsValid())
			return {};
		return std::exchange(Outgoing, Current);
	}

	struct SAlbumArtCrop
	{
		uint32_t m_X;
		uint32_t m_Y;
		uint32_t m_Size;
	};

	constexpr SAlbumArtCrop AlbumArtCenterCrop(uint32_t Width, uint32_t Height)
	{
		const uint32_t Side = std::min(Width, Height);
		return {(Width - Side) / 2, (Height - Side) / 2, Side};
	}

	inline bool AnyMediaSourceEnabled(bool SmtcEnabled, bool LyricsSourceEnabled)
	{
		return SmtcEnabled || LyricsSourceEnabled;
	}

	struct SAlbumArtGradient
	{
		std::array<ColorRGBA, 3> m_aStops{};
		bool m_Valid = false;
		std::array<ColorRGBA, 7> m_aBarColors{};
		bool m_HasBarColors = false;
		ColorRGBA m_DominantColor{};
	};

	inline SAlbumArtGradient ExtractAlbumArtGradient(const uint8_t *pRgba, uint32_t Width, uint32_t Height)
	{
		if(!pRgba || !Width || !Height)
			return {};
		struct SSector
		{
			float m_Weight = 0.0f;
			vec3 m_Sum{0.0f, 0.0f, 0.0f};
		};
		using TSectors = std::array<SSector, 25>; // 最后一格保留灰阶及低饱和度原色。
		TSectors aSectors{};
		std::array<TSectors, 7> aBands{};
		std::array<float, 7> aVisibleSamples{};
		std::array<int, 7> aSampleCounts{};
		vec3 Sum(0.0f, 0.0f, 0.0f);
		float Samples = 0.0f;
		const uint32_t Rows = std::min(Height, 24u);
		for(uint32_t Y = 0; Y < Rows; ++Y)
		{
			const size_t Row = static_cast<size_t>((uint64_t(2 * Y + 1) * Height) / (2 * Rows));
			for(uint32_t X = 0; X < 24; ++X)
			{
				const size_t Col = static_cast<size_t>((uint64_t(2 * X + 1) * Width) / 48);
				const auto *pPixel = pRgba + (Row * Width + Col) * 4;
				const int Band = (2 * X + 1) * 7 / 48;
				++aSampleCounts[Band];
				if(pPixel[3] < 32)
					continue;
				const float Alpha = pPixel[3] / 255.0f;
				const vec3 Rgb = vec3(pPixel[0], pPixel[1], pPixel[2]) / 255.0f;
				Sum += Rgb * Alpha;
				Samples += Alpha;
				const auto Hsl = color_cast<ColorHSLA>(ColorRGBA(Rgb.x, Rgb.y, Rgb.z));
				if(Hsl.l < 0.03f)
					continue;
				aVisibleSamples[Band] += Alpha;
				const int Bin = Hsl.s < 0.14f ? 24 : static_cast<int>(Hsl.h * 24) % 24;
				const float Weight = Alpha * (0.12f + Hsl.s) * (1.0f - 0.85f * std::abs(2.0f * Hsl.l - 1.0f));
				for(auto *pSector : {&aSectors[Bin], &aBands[Band][Bin]})
				{
					pSector->m_Sum += Rgb * Weight;
					pSector->m_Weight += Weight;
				}
			}
		}
		if(!Samples)
			return {};
		const auto LighterWeight = [](const SSector &A, const SSector &B) { return A.m_Weight < B.m_Weight; };
		const auto Representative = [&](const TSectors &Sectors, vec3 Fallback) {
			const auto &Best = *std::max_element(Sectors.begin(), Sectors.end(), LighterWeight);
			return Best.m_Weight > 0.0f ? Best.m_Sum / Best.m_Weight : Fallback;
		};
		const vec3 Global = Representative(aSectors, Sum / Samples);
		std::array<vec3, 7> aColors;
		for(size_t i = 0; i < aColors.size(); ++i)
			aColors[i] = aVisibleSamples[i] >= 0.12f * aSampleCounts[i] ? Representative(aBands[i], Global) : Global;

		SAlbumArtGradient Result;
		Result.m_Valid = true;
		Result.m_HasBarColors = true;
		Result.m_DominantColor = {Global.x, Global.y, Global.z};
		for(int i = 0; i < 7; ++i)
		{
			// 跨色相边缘降低邻带权重，保留分色封面的边界。
			vec3 Rgb = aColors[i];
			for(const int Adjacent : {std::max(0, i - 1), std::min(6, i + 1)})
			{
				const vec3 Delta = aColors[Adjacent] - aColors[i];
				Rgb += Delta * (0.09f / (1.0f + 4.0f * dot(Delta, Delta)));
			}
			const float Luma = dot(Rgb, vec3(0.2126f, 0.7152f, 0.0722f));
			if(Luma < 0.28f)
			{
				// 优先沿 RGB 原方向提高曝光。蓝色等单通道饱和时限制混白量。
				const float Peak = std::max({Rgb.x, Rgb.y, Rgb.z, 0.001f});
				const float Gain = std::min(1.0f / Peak, 0.28f / std::max(0.001f, Luma));
				Rgb *= Gain;
				const float Chroma = std::max({Rgb.x, Rgb.y, Rgb.z}) - std::min({Rgb.x, Rgb.y, Rgb.z});
				const float Lift = std::min(0.28f * (1.0f - Chroma) + 0.045f * Chroma,
					std::max(0.0f, 0.28f - Luma * Gain) / (1.0f - Luma * Gain));
				Rgb = mix(Rgb, vec3(1.0f, 1.0f, 1.0f), Lift);
			}
			Result.m_aBarColors[i] = {Rgb.x, Rgb.y, Rgb.z};
		}
		// 三停靠色仍按旧接口的浅色渐变语义生成。
		// MSVC 的 std::array 迭代器不是裸指针，不能写成 auto *const。
		// NOLINTNEXTLINE(readability-qualified-auto)
		const auto Dominant = std::max_element(aSectors.begin(), aSectors.end() - 1, LighterWeight);
		const auto Tint = [](vec3 Rgb) { return color_cast<ColorHSLA>(ColorRGBA(Rgb.x, Rgb.y, Rgb.z)); };
		if(Dominant->m_Weight == 0.0f)
		{
			const auto Neutral = Tint(Sum / static_cast<float>(Samples));
			auto Silver = [&](float Lightness) {
				return color_cast<ColorRGBA>(ColorHSLA(Neutral.h, std::min(Neutral.s, 0.12f), Lightness));
			};
			Result.m_aStops = {Silver(0.68f), Silver(0.80f), Silver(0.92f)};
			return Result;
		}
		auto First = Tint(Dominant->m_Sum / Dominant->m_Weight);
		auto Last = First;
		float BestWeight = 0.0f;
		for(int Bin = 0; Bin < 24; ++Bin)
		{
			const auto &Sector = aSectors[Bin];
			if(Sector.m_Weight <= BestWeight)
				continue;
			const auto Candidate = Tint(Sector.m_Sum / Sector.m_Weight);
			if(std::abs(std::remainder(Candidate.h - First.h, 1.0f)) >= 35.0f / 360.0f)
			{
				Last = Candidate;
				BestWeight = Sector.m_Weight;
			}
		}
		if(BestWeight == 0.0f)
		{
			First.h -= 14.0f / 360.0f;
			Last.h += 14.0f / 360.0f;
			Last.l = std::max(First.l, 0.60f) + 0.12f;
		}
		auto Stop = [&](float Fraction) {
			const float Hue = First.h + Fraction * std::remainder(Last.h - First.h, 1.0f);
			return color_cast<ColorRGBA>(ColorHSLA(Hue - std::floor(Hue),
				std::clamp(mix(First.s, Last.s, Fraction), 0.42f, 0.92f),
				std::clamp(mix(First.l, Last.l, Fraction), 0.60f, 0.86f)));
		};
		Result.m_aStops = {Stop(0.0f), Stop(0.5f), Stop(1.0f)};
		return Result;
	}

	struct SAlbumArtDecodeSize
	{
		uint32_t m_Width = 0;
		uint32_t m_Height = 0;
	};

	// 缩放只限制输出，原图解码仍可能占用完整的像素缓冲。
	inline bool AlbumArtSourceFitsBudget(uint32_t Width, uint32_t Height)
	{
		constexpr uint64_t MaxPixels = 4096ULL * 4096;
		return Width > 0 && Height > 0 && static_cast<uint64_t>(Width) * Height <= MaxPixels;
	}

	inline SAlbumArtDecodeSize CalculateAlbumArtDecodeSize(uint32_t Width, uint32_t Height)
	{
		if(Width == 0 || Height == 0)
			return {};
		if(Width <= ALBUM_ART_MAX_DIMENSION && Height <= ALBUM_ART_MAX_DIMENSION)
			return {Width, Height};

		if(Width >= Height)
		{
			const uint32_t ScaledHeight = (uint32_t)(((uint64_t)Height * ALBUM_ART_MAX_DIMENSION + Width / 2) / Width);
			return {ALBUM_ART_MAX_DIMENSION, ScaledHeight > 0 ? ScaledHeight : 1};
		}
		const uint32_t ScaledWidth = (uint32_t)(((uint64_t)Width * ALBUM_ART_MAX_DIMENSION + Height / 2) / Height);
		return {ScaledWidth > 0 ? ScaledWidth : 1, ALBUM_ART_MAX_DIMENSION};
	}

	inline float AlbumArtCircleMaskAlpha(float PixelCenterX, float PixelCenterY, uint32_t Width, uint32_t Height, float Feather)
	{
		if(Width == 0 || Height == 0 || Feather <= 0.0f)
			return 0.0f;

		const float CenterX = Width * 0.5f;
		const float CenterY = Height * 0.5f;
		const float RadiusX = CenterX - 0.5f;
		const float RadiusY = CenterY - 0.5f;
		if(RadiusX <= 0.0f || RadiusY <= 0.0f)
			return 0.0f;

		const float NormalizedX = (PixelCenterX - CenterX) / RadiusX;
		const float NormalizedY = (PixelCenterY - CenterY) / RadiusY;
		const float NormalizedDistance = std::sqrt(NormalizedX * NormalizedX + NormalizedY * NormalizedY);
		const float DistanceInside = (1.0f - NormalizedDistance) * std::min(RadiusX, RadiusY);
		const float Coverage = std::clamp(DistanceInside / Feather, 0.0f, 1.0f);
		return Coverage * Coverage * (3.0f - 2.0f * Coverage);
	}

} // namespace SystemMediaControls

#if defined(CONF_FAMILY_WINDOWS) && defined(_MSC_VER)
#define SYSTEM_MEDIA_CONTROLS_WINRT_ENABLED 1
#else
#define SYSTEM_MEDIA_CONTROLS_WINRT_ENABLED 0
#endif

// Windows 之外的平台改用 MPRIS（org.mpris.MediaPlayer2）D-Bus 接口，
// 由 CMake 在找到 libdbus-1 时定义 CONF_MPRIS。
#if !SYSTEM_MEDIA_CONTROLS_WINRT_ENABLED && defined(CONF_FAMILY_UNIX) && defined(CONF_MPRIS)
#define SYSTEM_MEDIA_CONTROLS_MPRIS_ENABLED 1
#else
#define SYSTEM_MEDIA_CONTROLS_MPRIS_ENABLED 0
#endif

// 两个后端共用同一份后台线程状态，因此共享部分只在任一后端可用时编译。
#if SYSTEM_MEDIA_CONTROLS_WINRT_ENABLED || SYSTEM_MEDIA_CONTROLS_MPRIS_ENABLED
#define SYSTEM_MEDIA_CONTROLS_BACKEND_ENABLED 1
#else
#define SYSTEM_MEDIA_CONTROLS_BACKEND_ENABLED 0
#endif

class CSystemMediaControls : public CComponent
{
public:
	enum class EPlaybackState : uint8_t
	{
		Unknown = 0,
		Playing,
		Paused,
		Stopped,
	};

	struct SPlayback
	{
		bool m_CanPlay = false;
		bool m_CanPause = false;
		bool m_CanPrev = false;
		bool m_CanNext = false;
		bool m_CanSetVolume = false;
		float m_Volume = 0.0f;
		uint64_t m_VolumeGeneration = 0;
		EPlaybackState m_PlaybackState = EPlaybackState::Unknown;
		bool m_Playing = false;
		char m_aSourceAppId[128] = {};
		uint64_t m_SessionGeneration = 0;
		char m_aTitle[128] = {};
		char m_aArtist[128] = {};
		char m_aAlbum[128] = {};
		int64_t m_PositionMs = 0;
		int64_t m_DurationMs = 0;
		int64_t m_PositionUpdatedTick = 0;
		uint64_t m_TimelineGeneration = 0;
		double m_PlaybackRate = 1.0;
	};

	// 后台合并连续的系统媒体快照。只有 Pending 能在共享锁之外调用。
	// 封面单独移交；没有图形设备时保留像素，但不反复复制曲目信息。
	class CPlaybackPublication
	{
		enum class EPending : uint8_t
		{
			NONE,
			PLAYBACK,
			ART,
		};
		std::atomic<EPending> m_Pending{EPending::NONE};
		SPlayback m_Current{};
		bool m_HasMedia = false;

	public:
		bool Pending(bool CanReadArt) const
		{
			const auto Pending = m_Pending.load(std::memory_order_acquire);
			return Pending == EPending::PLAYBACK || (Pending == EPending::ART && CanReadArt);
		}

		void Publish(const SPlayback &State)
		{
			m_Current = State;
			m_HasMedia = true;
			m_Pending.store(EPending::PLAYBACK, std::memory_order_release);
		}

		void Clear()
		{
			m_Current = {};
			m_HasMedia = false;
			m_Pending.store(EPending::PLAYBACK, std::memory_order_release);
		}

		const SPlayback &Current() const { return m_Current; }
		bool AcceptsVolume(uint64_t Generation) const
		{
			return m_HasMedia && m_Current.m_CanSetVolume && m_Current.m_VolumeGeneration == Generation;
		}

		bool Read(SPlayback &Out, bool ArtDeferred)
		{
			if(m_HasMedia)
				Out = m_Current;
			m_Pending.store(ArtDeferred ? EPending::ART : EPending::NONE, std::memory_order_release);
			return m_HasMedia;
		}
	};

	struct SState : SPlayback
	{
		uint64_t m_AlbumArtGeneration = 0;
		IGraphics::CTextureHandle m_AlbumArt;
		IGraphics::CTextureHandle m_AlbumArtCircular;
		SystemMediaControls::SAlbumArtGradient m_AlbumArtGradient{};
		int m_AlbumArtWidth = 0;
		int m_AlbumArtHeight = 0;
	};

#if SYSTEM_MEDIA_CONTROLS_WINRT_ENABLED
	struct SWinrt;
#endif

#if SYSTEM_MEDIA_CONTROLS_MPRIS_ENABLED
	struct SMpris;
#endif

#if SYSTEM_MEDIA_CONTROLS_BACKEND_ENABLED
	struct SShared;
	struct SRuntime;
#endif

	CSystemMediaControls();
	~CSystemMediaControls() override;
	int Sizeof() const override { return sizeof(*this); }
	void OnInit() override;
	void OnShutdown() override;
	void OnUpdate() override;

	bool GetStateSnapshot(SState &State) const;
	// 仅限主线程当前回调内借用，不跨 OnUpdate 或关停。封面句柄仍通过 GetStateSnapshot 校验。
	const SPlayback *Playback() const;
	const QmNeteaseHook::SSnapshotV5 *NeteaseSnapshot() const { return m_HasNeteaseSnapshot ? &m_NeteaseSnapshot : nullptr; }
	int NeteaseSnapshotAgeSeconds() const;
	void Previous() noexcept;
	void PlayPause() noexcept;
	void Next() noexcept;
	void SetVolume(uint64_t Generation, float Volume);

private:
	void SubmitCommand(CQmMediaCommandQueue::ECommand Command) noexcept;
	bool SyncNeteaseHookConfiguration() noexcept;
	void UpdateNeteaseHook(bool TrackPerf);
	bool m_Initialized = false;
	CQmMediaRetryClock m_HookRetry;

	std::unique_ptr<CQmNeteaseHookProvider> m_pNeteaseHook;
	bool m_NeteaseHookConfigInitialized = false;
	bool m_LastNeteaseHookEnabled = false;
	int m_LastNeteaseHookTimeoutMs = 0;
	std::string m_LastNeteaseHookHelperPath;
	QmNeteaseHook::SSnapshotV5 m_NeteaseSnapshot{};
	bool m_HasNeteaseSnapshot = false;
	int64_t m_LastNeteaseSnapshotMs = -1;
	int64_t m_LastNeteaseHookReadTime = 0;
	bool m_NeteaseHookReadTimeInitialized = false;
#if SYSTEM_MEDIA_CONTROLS_BACKEND_ENABLED
	// 主线程发布开关快照；先析构 worker，再结束后台读取的原子值寿命。
	std::atomic_bool m_BackendEnabled{false};
#if SYSTEM_MEDIA_CONTROLS_WINRT_ENABLED
	uint64_t m_AlbumArtGeneration = 0;
#endif
	CQmMediaWorker m_Worker;

	void EnsureBackendStarted() noexcept;
	SRuntime *Runtime() const;
	void ThreadMain(SRuntime &Runtime, const std::atomic_bool &Stop);

	// 主线程持有的后端状态；同一时间只有一个后端存在，因此这里无需再加后端分支。
	SState *MainState();
	const SState *MainState() const;
	bool MainHasMedia() const;
	void SetMainHasMedia(bool HasMedia);

	// 只在开关打开、共享状态已就绪且当前确实有媒体时返回主线程状态。
	const SState *ActiveState() const;
#endif
};

#endif
