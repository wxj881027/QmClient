// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include "system_media_controls.h"

#include <base/time.h>

#include <engine/client/client.h>
// SyncNeteaseHookConfiguration / OnUpdate 在非 WINRT 平台也会编译
#include <engine/client.h>
#include <engine/shared/config.h>

#include <game/client/components/qmclient/perf_logging.h>

#if SYSTEM_MEDIA_CONTROLS_WINRT_ENABLED
#include <base/perf_timer.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/gfx/image_loader.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/image.h>

#include <game/client/components/qmclient/media_volume_logic.h>
#include <game/client/components/qmclient/player_volume.h>
#include <game/client/components/qmclient/prepared_media_art.h>

#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/base.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#endif

#if SYSTEM_MEDIA_CONTROLS_MPRIS_ENABLED
#include "system_media_controls_mpris_policy.h"

#include <base/str.h>

#include <game/client/components/qmclient/media_volume_logic.h>

#include <dbus/dbus.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#endif

#if SYSTEM_MEDIA_CONTROLS_BACKEND_ENABLED
// NOLINTNEXTLINE(misc-use-internal-linkage)
struct SPlainState
{
	bool m_CanPlay = false;
	bool m_CanPause = false;
	bool m_CanPrev = false;
	bool m_CanNext = false;
	bool m_CanSetVolume = false;
	float m_Volume = 0.0f;
	uint64_t m_VolumeGeneration = 0;
	CSystemMediaControls::EPlaybackState m_PlaybackState = CSystemMediaControls::EPlaybackState::Unknown;
	bool m_Playing = false;
	char m_aSourceAppId[128] = {};
#if SYSTEM_MEDIA_CONTROLS_WINRT_ENABLED
	// 比较来源和投递命令时使用完整 ID，公开快照仍沿用固定缓冲。
	std::shared_ptr<const std::string> m_pSourceAppId;
#endif
	char m_aTitle[128] = {};
	char m_aArtist[128] = {};
	char m_aAlbum[128] = {};
	int64_t m_PositionMs = 0;
	int64_t m_DurationMs = 0;
	int64_t m_PositionUpdatedTick = 0;
	uint64_t m_TimelineGeneration = 0;
	double m_PlaybackRate = 1.0;
};

using ECommand = CQmMediaCommandQueue::ECommand;
using SMediaCommand = CQmMediaCommandQueue::SCommand;

#if SYSTEM_MEDIA_CONTROLS_WINRT_ENABLED
struct SDecodedAlbumArt : CQmPreparedMediaArt
{
	using CQmPreparedMediaArt::CQmPreparedMediaArt;
	SystemMediaControls::SAlbumArtGradient m_Gradient;
};

// 未设置表示沿用封面，空指针表示清除，非空指针表示替换。
using TAlbumArtUpdate = std::optional<std::unique_ptr<SDecodedAlbumArt>>;
#endif

struct CSystemMediaControls::SShared
{
	std::mutex m_Mutex;
	SPlainState m_State{};
	bool m_HasMedia = false;
	CQmMediaCommandQueue m_Commands;
	QmMediaVolume::CPendingVolume m_PendingVolume;
#if SYSTEM_MEDIA_CONTROLS_WINRT_ENABLED
	TAlbumArtUpdate m_AlbumArtUpdate;
	bool m_AlbumArtUploadFailed = false;

	// 与状态快照使用同一把锁，换下的像素由调用方在锁外释放。
	void PublishAlbumArtUpdate(TAlbumArtUpdate &Update)
	{
		if(!Update)
			return;
		m_AlbumArtUpdate.swap(Update);
		m_AlbumArtUploadFailed = false;
	}
#endif
};

// 把后台线程发布的状态搬到主线程副本；SMTC 与 MPRIS 后端共用这段搬运逻辑。
static void ApplySharedState(const SPlainState &Source, CSystemMediaControls::SState &Target)
{
	Target.m_CanPlay = Source.m_CanPlay;
	Target.m_CanPause = Source.m_CanPause;
	Target.m_CanPrev = Source.m_CanPrev;
	Target.m_CanNext = Source.m_CanNext;
	Target.m_CanSetVolume = Source.m_CanSetVolume;
	Target.m_Volume = Source.m_Volume;
	Target.m_VolumeGeneration = Source.m_VolumeGeneration;
	Target.m_PlaybackState = Source.m_PlaybackState;
	Target.m_Playing = Source.m_Playing;
	str_copy(Target.m_aSourceAppId, Source.m_aSourceAppId, sizeof(Target.m_aSourceAppId));
	str_copy(Target.m_aTitle, Source.m_aTitle, sizeof(Target.m_aTitle));
	str_copy(Target.m_aArtist, Source.m_aArtist, sizeof(Target.m_aArtist));
	str_copy(Target.m_aAlbum, Source.m_aAlbum, sizeof(Target.m_aAlbum));
	Target.m_PositionMs = Source.m_PositionMs;
	Target.m_DurationMs = Source.m_DurationMs;
	Target.m_PositionUpdatedTick = Source.m_PositionUpdatedTick;
	Target.m_TimelineGeneration = Source.m_TimelineGeneration;
	Target.m_PlaybackRate = Source.m_PlaybackRate;
}

// 两个后端都不持有专辑封面以外的主线程资源，清理逻辑因此可以共用。
static void ClearAlbumArtLocal(CSystemMediaControls::SState &State, IGraphics *pGraphics)
{
	if(pGraphics && State.m_AlbumArt.IsValid())
	{
		pGraphics->UnloadTexture(&State.m_AlbumArt);
	}
	if(pGraphics && State.m_AlbumArtCircular.IsValid())
	{
		pGraphics->UnloadTexture(&State.m_AlbumArtCircular);
	}
	State.m_AlbumArtGradient = {};
	State.m_AlbumArt.Invalidate();
	State.m_AlbumArtCircular.Invalidate();
	State.m_AlbumArtWidth = 0;
	State.m_AlbumArtHeight = 0;
}

static void ClearState(CSystemMediaControls::SState &State, IGraphics *pGraphics)
{
	ClearAlbumArtLocal(State, pGraphics);
	State = CSystemMediaControls::SState{};
}
#endif

#if SYSTEM_MEDIA_CONTROLS_WINRT_ENABLED
struct CSystemMediaControls::SWinrt
{
	CSystemMediaControls::SState m_State{};
	std::shared_ptr<const std::string> m_pSourceAppId;
	bool m_HasMedia = false;
};
#endif
#if SYSTEM_MEDIA_CONTROLS_MPRIS_ENABLED
struct CSystemMediaControls::SMpris
{
	CSystemMediaControls::SState m_State{};
	bool m_HasMedia = false;
};
#endif
#if SYSTEM_MEDIA_CONTROLS_BACKEND_ENABLED
// 完整准备资源后由 worker 持有，工作线程只借用这个稳定地址。
struct CSystemMediaControls::SRuntime : public CQmMediaWorker::CState
{
	CSystemMediaControls &m_Owner;
	std::unique_ptr<SShared> m_pShared;
#if SYSTEM_MEDIA_CONTROLS_WINRT_ENABLED
	std::unique_ptr<SWinrt> m_pWinrt;
	uint64_t m_NextVolumeGeneration = 1;
#endif
#if SYSTEM_MEDIA_CONTROLS_MPRIS_ENABLED
	std::unique_ptr<SMpris> m_pMpris;
	SystemMediaControls::CMprisSessionIdentity m_SessionIdentity;
#endif
	explicit SRuntime(CSystemMediaControls &Owner) :
		m_Owner(Owner), m_pShared(std::make_unique<SShared>())
	{
#if SYSTEM_MEDIA_CONTROLS_WINRT_ENABLED
		m_pWinrt = std::make_unique<SWinrt>();
#endif
#if SYSTEM_MEDIA_CONTROLS_MPRIS_ENABLED
		m_pMpris = std::make_unique<SMpris>();
#endif
	}
	~SRuntime() override { ClearMainState(); }
	void Run(const std::atomic_bool &Stop) override { m_Owner.ThreadMain(*this, Stop); }
	void OnFailure() noexcept override
	{
#if SYSTEM_MEDIA_CONTROLS_WINRT_ENABLED
		TAlbumArtUpdate ClearAlbumArt(std::in_place);
#endif
		try
		{
			const std::scoped_lock Lock(m_pShared->m_Mutex);
			m_pShared->m_State = {};
			m_pShared->m_HasMedia = false;
			m_pShared->m_PendingVolume.Reset();
			m_pShared->m_Commands.Clear();
#if SYSTEM_MEDIA_CONTROLS_WINRT_ENABLED
			m_pShared->PublishAlbumArtUpdate(ClearAlbumArt);
#endif
		}
		catch(...)
		{
			// worker 的完成标记仍会使主线程停止公开这份快照。
		}
#if SYSTEM_MEDIA_CONTROLS_MPRIS_ENABLED
		m_SessionIdentity.Clear();
#endif
	}
	void BeforeRestart() noexcept override
	{
		OnFailure();
		ClearMainState();
	}
	void ClearMainState() noexcept
	{
		try
		{
#if SYSTEM_MEDIA_CONTROLS_WINRT_ENABLED
			if(m_pWinrt)
			{
				m_pWinrt->m_HasMedia = false;
				m_pWinrt->m_pSourceAppId.reset();
				ClearState(m_pWinrt->m_State, m_Owner.Graphics());
			}
#endif
#if SYSTEM_MEDIA_CONTROLS_MPRIS_ENABLED
			if(m_pMpris)
			{
				m_pMpris->m_HasMedia = false;
				ClearState(m_pMpris->m_State, m_Owner.Graphics());
			}
#endif
		}
		catch(...)
		{
			// 图形失败不允许逃出状态析构；原生图形恢复仍由图形 owner 负责。
		}
	}
};
#endif

#if SYSTEM_MEDIA_CONTROLS_WINRT_ENABLED
using namespace winrt::Windows::Media::Control;

template<typename TAsyncOp>
static bool WaitForAsync(const TAsyncOp &Operation, const std::atomic_bool &StopFlag)
{
	using SystemMediaControls::EMediaRequestStatus;
	using winrt::Windows::Foundation::AsyncStatus;
	AsyncStatus Status = AsyncStatus::Started;
	const auto StopRequested = [&] { return StopFlag.load(std::memory_order_relaxed); };
	const bool Completed = SystemMediaControls::WaitForMediaRequest(
		[&] {
			Status = Operation.Status();
			if(Status == AsyncStatus::Started)
				return EMediaRequestStatus::PENDING;
			return Status == AsyncStatus::Completed ? EMediaRequestStatus::COMPLETE : EMediaRequestStatus::FAILED;
		},
		StopRequested,
		[] { return std::chrono::steady_clock::now(); },
		[](std::chrono::steady_clock::duration Delay) { std::this_thread::sleep_for(Delay); });
	if(!Completed && Status == AsyncStatus::Started && !StopRequested())
	{
		try
		{
			Operation.Cancel();
		}
		catch(const winrt::hresult_error &)
		{
			// 请求可能在超时与取消之间已经结束，继续走失败回退。
		}
	}
	return Completed;
}

static void ClearMediaText(SPlainState &State)
{
	State.m_aTitle[0] = '\0';
	State.m_aArtist[0] = '\0';
	State.m_aAlbum[0] = '\0';
}

static bool IsAppleMusicPlayerId(const char *pSourceAppId)
{
	return pSourceAppId != nullptr &&
	       (str_find_nocase(pSourceAppId, "AppleMusic.exe") != nullptr ||
		       str_startswith_nocase(pSourceAppId, "AppleInc.AppleMusicWin_") != nullptr);
}

static void RemoveSuffixNoCase(std::string &Value, const char *pSuffix)
{
	if(pSuffix == nullptr)
		return;
	const char *pMatch = str_endswith_nocase(Value.c_str(), pSuffix);
	if(pMatch != nullptr)
		Value.erase((size_t)(pMatch - Value.c_str()));
}

static void ApplyAppleMusicMetadataFix(const char *pSourceAppId, std::string &Artist, std::string &Album)
{
	if(!IsAppleMusicPlayerId(pSourceAppId))
		return;
	constexpr char APPLE_MUSIC_ARTIST_ALBUM_SEPARATOR[] = " \xE2\x80\x94 ";
	const size_t Separator = Artist.find(APPLE_MUSIC_ARTIST_ALBUM_SEPARATOR);
	if(Separator == std::string::npos)
		return;
	Album = Artist.substr(Separator + str_length(APPLE_MUSIC_ARTIST_ALBUM_SEPARATOR));
	Artist = Artist.substr(0, Separator);
	RemoveSuffixNoCase(Album, " - Single");
	RemoveSuffixNoCase(Album, " - EP");
}

static void ClearMediaDetails(SPlainState &State, std::string &AlbumArtKey, TAlbumArtUpdate &AlbumArtUpdate)
{
	ClearMediaText(State);
	AlbumArtKey.clear();
	AlbumArtUpdate.emplace();
}

static void ResetSharedState(CSystemMediaControls::SShared *pShared, SPlainState &State, bool &HasMedia, std::string &AlbumArtKey)
{
	HasMedia = false;
	State = SPlainState{};
	AlbumArtKey.clear();
	TAlbumArtUpdate ClearAlbumArt(std::in_place);
	std::scoped_lock Lock(pShared->m_Mutex);
	pShared->m_State = State;
	pShared->m_HasMedia = false;
	pShared->m_PendingVolume.Reset();
	pShared->m_Commands.Clear();
	pShared->PublishAlbumArtUpdate(ClearAlbumArt);
}

static void ApplyRoundedMask(std::vector<uint8_t> &Pixels, int Width, int Height, float Radius);
static void ApplyCircularFeatherMask(std::vector<uint8_t> &Pixels, int Width, int Height);

static std::unique_ptr<SDecodedAlbumArt> PrepareAlbumArt(const winrt::Windows::Storage::Streams::IRandomAccessStreamReference &Thumbnail, const std::atomic_bool &StopFlag)
{
	try
	{
		const auto StreamOp = Thumbnail.OpenReadAsync();
		if(!WaitForAsync(StreamOp, StopFlag))
			return nullptr;
		const auto Stream = StreamOp.GetResults();
		if(!Stream)
			return nullptr;

		const auto DecoderOp = winrt::Windows::Graphics::Imaging::BitmapDecoder::CreateAsync(Stream);
		if(!WaitForAsync(DecoderOp, StopFlag))
			return nullptr;
		const auto Decoder = DecoderOp.GetResults();
		if(!Decoder)
			return nullptr;
		const SystemMediaControls::SAlbumArtDecodeSize DecodeSize = SystemMediaControls::CalculateAlbumArtDecodeSize(Decoder.PixelWidth(), Decoder.PixelHeight());
		if(DecodeSize.m_Width == 0 || DecodeSize.m_Height == 0)
			return nullptr;

		winrt::Windows::Graphics::Imaging::BitmapTransform Transform;
		Transform.ScaledWidth(DecodeSize.m_Width);
		Transform.ScaledHeight(DecodeSize.m_Height);
		Transform.InterpolationMode(winrt::Windows::Graphics::Imaging::BitmapInterpolationMode::Fant);
		const auto PixelDataOp = Decoder.GetPixelDataAsync(
			winrt::Windows::Graphics::Imaging::BitmapPixelFormat::Rgba8,
			winrt::Windows::Graphics::Imaging::BitmapAlphaMode::Straight,
			Transform,
			winrt::Windows::Graphics::Imaging::ExifOrientationMode::IgnoreExifOrientation,
			winrt::Windows::Graphics::Imaging::ColorManagementMode::DoNotColorManage);
		if(!WaitForAsync(PixelDataOp, StopFlag))
			return nullptr;
		const auto PixelData = PixelDataOp.GetResults();
		if(!PixelData)
			return nullptr;

		const auto Pixels = PixelData.DetachPixelData();
		const size_t ExpectedSize = (size_t)DecodeSize.m_Width * (size_t)DecodeSize.m_Height * 4;
		if(Pixels.size() < ExpectedSize)
			return nullptr;

		std::vector<uint8_t> Copy(Pixels.begin(), Pixels.begin() + ExpectedSize);
		std::vector<uint8_t> CircularCopy = Copy;
		ApplyCircularFeatherMask(CircularCopy, (int)DecodeSize.m_Width, (int)DecodeSize.m_Height);
		const float RoundingRatio = 2.0f / 14.0f;
		const float Radius = (float)std::min(DecodeSize.m_Width, DecodeSize.m_Height) * RoundingRatio;
		ApplyRoundedMask(Copy, (int)DecodeSize.m_Width, (int)DecodeSize.m_Height, Radius);
		auto pPrepared = std::make_unique<SDecodedAlbumArt>(Copy, CircularCopy, (int)DecodeSize.m_Width, (int)DecodeSize.m_Height);
		if(!pPrepared->m_Original.m_pData || !pPrepared->m_Circular.m_pData)
			return nullptr;
		pPrepared->m_Gradient = SystemMediaControls::ExtractAlbumArtGradient(Pixels.data(), DecodeSize.m_Width, DecodeSize.m_Height);
		return pPrepared;
	}
	catch(const winrt::hresult_error &)
	{
		return nullptr;
	}
}

static void ApplyRoundedMask(std::vector<uint8_t> &Pixels, int Width, int Height, float Radius)
{
	if(Pixels.empty() || Width <= 0 || Height <= 0 || Radius <= 0.0f)
		return;

	const float MaxRadius = 0.5f * (float)std::min(Width, Height);
	const float R = std::min(Radius, MaxRadius);
	if(R <= 0.0f)
		return;

	const float Left = R;
	const float Right = (float)Width - R;
	const float Top = R;
	const float Bottom = (float)Height - R;
	const float OuterR2 = R * R;
	const float InnerR = R - 1.0f;
	const float InnerR2 = InnerR > 0.0f ? InnerR * InnerR : 0.0f;
	const bool UseSoftEdge = InnerR > 0.0f;

	for(int y = 0; y < Height; ++y)
	{
		const float Fy = (float)y + 0.5f;
		for(int x = 0; x < Width; ++x)
		{
			const float Fx = (float)x + 0.5f;
			float Dx = 0.0f;
			float Dy = 0.0f;
			bool Corner = false;

			if(Fx < Left && Fy < Top)
			{
				Dx = Left - Fx;
				Dy = Top - Fy;
				Corner = true;
			}
			else if(Fx > Right && Fy < Top)
			{
				Dx = Fx - Right;
				Dy = Top - Fy;
				Corner = true;
			}
			else if(Fx < Left && Fy > Bottom)
			{
				Dx = Left - Fx;
				Dy = Fy - Bottom;
				Corner = true;
			}
			else if(Fx > Right && Fy > Bottom)
			{
				Dx = Fx - Right;
				Dy = Fy - Bottom;
				Corner = true;
			}

			if(!Corner)
				continue;

			const float Dist2 = Dx * Dx + Dy * Dy;
			if(Dist2 <= (UseSoftEdge ? InnerR2 : OuterR2))
				continue;

			float Alpha = 0.0f;
			if(UseSoftEdge && Dist2 < OuterR2)
			{
				const float Dist = std::sqrt(Dist2);
				Alpha = std::clamp(R - Dist, 0.0f, 1.0f);
			}

			const size_t Index = (size_t)(y * Width + x) * 4;
			if(Alpha <= 0.0f)
			{
				Pixels[Index + 3] = 0;
			}
			else if(Alpha < 1.0f)
			{
				Pixels[Index + 3] = (uint8_t)std::round(Pixels[Index + 3] * Alpha);
			}
		}
	}
}

static void ApplyCircularFeatherMask(std::vector<uint8_t> &Pixels, int Width, int Height)
{
	if(Width <= 0 || Height <= 0)
		return;
	const size_t ExpectedSize = (size_t)Width * (size_t)Height * 4;
	if(Pixels.size() < ExpectedSize)
		return;

	const float Feather = std::clamp((float)std::min(Width, Height) / 64.0f, 1.0f, 6.0f);
	for(int y = 0; y < Height; ++y)
	{
		for(int x = 0; x < Width; ++x)
		{
			const float Alpha = SystemMediaControls::AlbumArtCircleMaskAlpha((float)x + 0.5f, (float)y + 0.5f, Width, Height, Feather);
			if(Alpha >= 1.0f)
				continue;

			const size_t Index = (size_t)(y * Width + x) * 4;
			if(Alpha <= 0.0f)
			{
				Pixels[Index + 3] = 0;
			}
			else
			{
				Pixels[Index + 3] = (uint8_t)std::round(Pixels[Index + 3] * Alpha);
			}
		}
	}
}

// 像素在后台线程已备好：这里直接把 CImageInfo 交给 LoadTextureRawMove，
// 主线程不再为上传复制一份 RGBA 缓冲。
static IGraphics::CTextureHandle LoadAlbumArtTexture(IGraphics *pGraphics, CImageInfo &Image, const char *pName)
{
	if(pGraphics == nullptr || Image.m_pData == nullptr)
		return {};
	return pGraphics->LoadTextureRawMove(Image, 0, pName);
}

static void RequestAlbumArtRetry(CSystemMediaControls::SShared *pShared)
{
	std::scoped_lock Lock(pShared->m_Mutex);
	// 已有待上传封面时，由它的上传结果决定是否重试。
	if(!pShared->m_AlbumArtUpdate)
		pShared->m_AlbumArtUploadFailed = true;
}

static void ApplyAlbumArtUpdate(CSystemMediaControls::SShared *pShared, const TAlbumArtUpdate &Update, CSystemMediaControls::SState &State, IGraphics *pGraphics, const IClient *pClient)
{
	if(!Update)
		return;
	const auto &pAlbumArt = *Update;
	const int AlbumArtWidth = pAlbumArt ? (int)pAlbumArt->m_Original.m_Width : 0;
	const int AlbumArtHeight = pAlbumArt ? (int)pAlbumArt->m_Original.m_Height : 0;
	CPerfTimer ApplyTimer;

	ClearAlbumArtLocal(State, pGraphics);

	if(pAlbumArt != nullptr)
	{
		State.m_AlbumArt = LoadAlbumArtTexture(pGraphics, pAlbumArt->m_Original, "smtc_album_art");
		if(State.m_AlbumArt.IsValid())
			State.m_AlbumArtGradient = pAlbumArt->m_Gradient;
		State.m_AlbumArtCircular = LoadAlbumArtTexture(pGraphics, pAlbumArt->m_Circular, "smtc_album_art_circular");
		if(!State.m_AlbumArt.IsValid() || !State.m_AlbumArtCircular.IsValid())
			RequestAlbumArtRetry(pShared);
	}
	if(State.m_AlbumArt.IsValid())
	{
		State.m_AlbumArtWidth = AlbumArtWidth;
		State.m_AlbumArtHeight = AlbumArtHeight;
	}

	char aExtra[128];
	str_format(aExtra, sizeof(aExtra), "width=%d height=%d valid=%d circular_valid=%d", AlbumArtWidth, AlbumArtHeight, State.m_AlbumArt.IsValid() ? 1 : 0, State.m_AlbumArtCircular.IsValid() ? 1 : 0);
	QmPerfLogStage("perf/system_media_controls", "album_art_apply", ApplyTimer.ElapsedMs(), true, pClient, nullptr, nullptr, aExtra);
}

#endif

CSystemMediaControls::CSystemMediaControls() = default;
CSystemMediaControls::~CSystemMediaControls() = default;

static int64_t MediaNowMs() { return time_get_impl() / (time_freq() / 1000); }

bool CSystemMediaControls::SyncNeteaseHookConfiguration() noexcept
{
	const bool HookEnabled = g_Config.m_QmNeteaseHookEnable != 0;
	const bool Changed = !m_NeteaseHookConfigInitialized || HookEnabled != m_LastNeteaseHookEnabled ||
			     (HookEnabled && m_LastNeteaseHookHelperPath != g_Config.m_QmNeteaseHookHelperPath);
	if(!Changed)
		return true;
	if(HookEnabled && !m_HookRetry.Begin(MediaNowMs(), 200))
		return false;
	try
	{
		std::string Path = HookEnabled ? g_Config.m_QmNeteaseHookHelperPath : "";
		if(HookEnabled)
		{
			std::unique_ptr<CQmNeteaseHookProvider> pPrepared;
			if(!m_pNeteaseHook)
				pPrepared = std::make_unique<CQmNeteaseHookProvider>();
			auto *pProvider = pPrepared ? pPrepared.get() : m_pNeteaseHook.get();
			pProvider->Start(Path.c_str(), g_Config.m_QmNeteaseHookTimeoutMs);
			if(pPrepared)
				m_pNeteaseHook = std::move(pPrepared);
		}
		else if(m_pNeteaseHook)
		{
			// 停止也要走后台状态发布：helper 退出可能等待映射确认，
			// 在设置页关闭开关时不能卡住逻辑帧。
			m_pNeteaseHook->RequestStop();
		}
		m_LastNeteaseHookHelperPath.swap(Path);
		m_NeteaseHookConfigInitialized = true;
		m_LastNeteaseHookEnabled = HookEnabled;
		m_HookRetry.Reset();
	}
	catch(...)
	{
		m_HasNeteaseSnapshot = false;
		m_NeteaseSnapshot = {};
		return false;
	}
	m_HasNeteaseSnapshot = false;
	m_NeteaseSnapshot = {};
	m_LastNeteaseHookReadTime = 0;
	m_NeteaseHookReadTimeInitialized = false;
	return true;
}

#if SYSTEM_MEDIA_CONTROLS_WINRT_ENABLED
void CSystemMediaControls::ThreadMain(SRuntime &Runtime, const std::atomic_bool &Stop)
{
	auto *pShared = Runtime.m_pShared.get();
	struct CApartmentScope
	{
		CApartmentScope() { winrt::init_apartment(winrt::apartment_type::multi_threaded); }
		~CApartmentScope() { winrt::uninit_apartment(); }
	} Apartment;

	{
		// Release WinRT objects before tearing down the apartment.
		GlobalSystemMediaTransportControlsSessionManager Manager{nullptr};
		GlobalSystemMediaTransportControlsSession Session{nullptr};
		SPlainState State{};
		bool HasMedia = false;
		std::string AlbumArtKey;
		SystemMediaControls::CTimelineGenerationTracker TimelineGenerationTracker;
		CQmPlayerVolume PlayerVolume(Runtime.m_NextVolumeGeneration);
		auto LastPropsUpdate = std::chrono::steady_clock::now() - std::chrono::seconds(2);

		while(!Stop)
		{
			try
			{
				if(!m_BackendEnabled.load(std::memory_order_relaxed))
				{
					PlayerVolume.Reset();
					if(HasMedia)
						ResetSharedState(pShared, State, HasMedia, AlbumArtKey);
					std::this_thread::sleep_for(std::chrono::milliseconds(200));
					continue;
				}

				if(!Manager)
				{
					try
					{
						const auto RequestOp = GlobalSystemMediaTransportControlsSessionManager::RequestAsync();
						if(!WaitForAsync(RequestOp, Stop))
						{
							if(Stop.load(std::memory_order_relaxed))
								break;
							Manager = nullptr;
						}
						else
						{
							// NOLINTNEXTLINE(clang-analyzer-core.CallAndMessage)
							Manager = RequestOp.GetResults();
						}
					}
					catch(const winrt::hresult_error &)
					{
						Manager = nullptr;
					}
				}

				if(!Manager)
				{
					if(HasMedia)
					{
						ResetSharedState(pShared, State, HasMedia, AlbumArtKey);
					}
					std::this_thread::sleep_for(std::chrono::milliseconds(500));
					continue;
				}

				// 系统的「当前会话」不会因为浏览器视频停下就自动让位：它要等下一次媒体
				// 事件（典型是切歌）才切换，于是会出现「网页早就停了还显示网页媒体」。
				// 这里自己枚举会话按播放状态挑：正在播放 > 暂停 > 未知 > 停止/关闭，
				// 同档才保留系统当前会话。时间轴停住的「假播放」按暂停参与选源。
				const auto ScoreSession = [](const GlobalSystemMediaTransportControlsSession &Candidate, int64_t NowUtc100ns) {
					using Activity = SystemMediaControls::ESessionActivity;
					int Priority = SystemMediaControls::SessionActivityPriority(Activity::UNKNOWN);
					try
					{
						const auto Info = Candidate.GetPlaybackInfo();
						if(!Info)
							return Priority;
						const auto Status = Info.PlaybackStatus();
						if(Status == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing)
						{
							Priority = SystemMediaControls::SessionActivityPriority(Activity::PLAYING);
							const auto Timeline = Candidate.GetTimelineProperties();
							if(Timeline)
							{
								SystemMediaControls::STimelineProperties Properties;
								Properties.m_Start100ns = Timeline.StartTime().count();
								Properties.m_End100ns = Timeline.EndTime().count();
								Properties.m_LastUpdatedUtc100ns = Timeline.LastUpdatedTime().time_since_epoch().count();
								if(SystemMediaControls::MediaTimelineLooksStale(Properties, NowUtc100ns))
									Priority = SystemMediaControls::SessionActivityPriority(Activity::PAUSED);
							}
						}
						else if(Status == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Paused)
						{
							Priority = SystemMediaControls::SessionActivityPriority(Activity::PAUSED);
						}
						else if(Status == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Stopped ||
							Status == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Closed)
						{
							Priority = SystemMediaControls::SessionActivityPriority(Activity::STOPPED);
						}
					}
					catch(const winrt::hresult_error &)
					{
					}
					return Priority;
				};
				GlobalSystemMediaTransportControlsSession CurrentSession{nullptr};
				try
				{
					CurrentSession = Manager.GetCurrentSession();
				}
				catch(const winrt::hresult_error &)
				{
					CurrentSession = nullptr;
				}
				Session = CurrentSession;
				try
				{
					const auto Sessions = Manager.GetSessions();
					constexpr int MAX_SESSION_CANDIDATES = 8;
					// WinRT 会话对象没有默认构造函数，用 vector 而不是 std::array，
					// 数量最多 8 个，reserve 后不会反复分配。
					std::vector<GlobalSystemMediaTransportControlsSession> vSessions;
					std::array<int, MAX_SESSION_CANDIDATES> aPriorities{};
					const int CandidateCount = minimum(static_cast<int>(Sessions.Size()), MAX_SESSION_CANDIDATES);
					vSessions.reserve(CandidateCount);
					const int64_t NowUtc100ns = winrt::clock::now().time_since_epoch().count();
					const std::string CurrentAppId = CurrentSession ? winrt::to_string(CurrentSession.SourceAppUserModelId()) : std::string();
					int CurrentIndex = -1;
					for(int i = 0; i < CandidateCount; ++i)
					{
						const auto &Candidate = Sessions.GetAt(i);
						vSessions.push_back(Candidate);
						if(!CurrentAppId.empty() && winrt::to_string(Candidate.SourceAppUserModelId()) == CurrentAppId)
							CurrentIndex = i;
						aPriorities[i] = ScoreSession(Candidate, NowUtc100ns);
					}
					const int Chosen = SystemMediaControls::PickMediaSession(aPriorities.data(), CandidateCount, CurrentIndex);
					if(Chosen >= 0)
						Session = vSessions[Chosen];
				}
				catch(const winrt::hresult_error &)
				{
					Session = CurrentSession;
				}
				if(!Session)
				{
					PlayerVolume.Reset();
					if(HasMedia)
					{
						ResetSharedState(pShared, State, HasMedia, AlbumArtKey);
					}
					std::this_thread::sleep_for(std::chrono::milliseconds(200));
					continue;
				}

				const auto PlaybackInfo = Session.GetPlaybackInfo();
				if(!PlaybackInfo)
				{
					if(HasMedia)
						ResetSharedState(pShared, State, HasMedia, AlbumArtKey);
					std::this_thread::sleep_for(std::chrono::milliseconds(200));
					continue;
				}
				const auto Controls = PlaybackInfo.Controls();
				if(!Controls)
				{
					if(HasMedia)
						ResetSharedState(pShared, State, HasMedia, AlbumArtKey);
					std::this_thread::sleep_for(std::chrono::milliseconds(200));
					continue;
				}
				State.m_CanPlay = Controls.IsPlayEnabled();
				State.m_CanPause = Controls.IsPauseEnabled();
				State.m_CanPrev = Controls.IsPreviousEnabled();
				State.m_CanNext = Controls.IsNextEnabled();
				const auto PlaybackStatus = PlaybackInfo.PlaybackStatus();
				switch(PlaybackStatus)
				{
				case GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing:
					State.m_PlaybackState = CSystemMediaControls::EPlaybackState::Playing;
					break;
				case GlobalSystemMediaTransportControlsSessionPlaybackStatus::Paused:
					State.m_PlaybackState = CSystemMediaControls::EPlaybackState::Paused;
					break;
				case GlobalSystemMediaTransportControlsSessionPlaybackStatus::Stopped:
				case GlobalSystemMediaTransportControlsSessionPlaybackStatus::Closed:
					State.m_PlaybackState = CSystemMediaControls::EPlaybackState::Stopped;
					break;
				default:
					State.m_PlaybackState = CSystemMediaControls::EPlaybackState::Unknown;
					break;
				}
				State.m_Playing = State.m_PlaybackState == CSystemMediaControls::EPlaybackState::Playing;
				const auto PlaybackRate = PlaybackInfo.PlaybackRate();
				State.m_PlaybackRate = PlaybackRate ? std::max(0.0, PlaybackRate.Value()) : 1.0;
				std::string SelectedAppId = winrt::to_string(Session.SourceAppUserModelId());
				const bool SourceChanged = !State.m_pSourceAppId ||
							   SystemMediaControls::MediaSourceChanged(State.m_pSourceAppId->c_str(), SelectedAppId.c_str());
				TAlbumArtUpdate AlbumArtUpdate;
				if(SourceChanged)
				{
					// 换来源后立即重读属性，旧播放器的文字和封面不能一起带过去。
					State.m_pSourceAppId = std::make_shared<const std::string>(std::move(SelectedAppId));
					str_copy(State.m_aSourceAppId, State.m_pSourceAppId->c_str(), sizeof(State.m_aSourceAppId));
					ClearMediaDetails(State, AlbumArtKey, AlbumArtUpdate);
					TimelineGenerationTracker.Reset();
				}
				const std::string &SourceAppId = *State.m_pSourceAppId;

				auto Volume = PlayerVolume.Refresh(SourceAppId);
				std::optional<QmMediaVolume::SRequest> VolumeRequest;
				{
					std::scoped_lock Lock(pShared->m_Mutex);
					VolumeRequest = pShared->m_PendingVolume.Take(Volume.m_Generation);
				}
				if(VolumeRequest && Volume.m_Available &&
					!Stop.load(std::memory_order_relaxed) && m_BackendEnabled.load(std::memory_order_relaxed))
				{
					PlayerVolume.SetVolume(VolumeRequest->m_Generation, VolumeRequest->m_Level);
					Volume = PlayerVolume.Refresh(SourceAppId);
				}
				State.m_CanSetVolume = Volume.m_Available;
				State.m_Volume = Volume.m_Level;
				State.m_VolumeGeneration = Volume.m_Generation;
				if(Volume.m_Generation != 0)
					Runtime.m_NextVolumeGeneration = Volume.m_Generation + 1;

				const auto Timeline = Session.GetTimelineProperties();
				if(!Timeline)
				{
					if(HasMedia)
						ResetSharedState(pShared, State, HasMedia, AlbumArtKey);
					std::this_thread::sleep_for(std::chrono::milliseconds(200));
					continue;
				}
				const int64_t TimelineReadTick = time_get_impl();
				const auto TimelineObservedUtc = winrt::clock::now();
				SystemMediaControls::STimelineProperties TimelineProperties;
				TimelineProperties.m_Start100ns = Timeline.StartTime().count();
				TimelineProperties.m_End100ns = Timeline.EndTime().count();
				TimelineProperties.m_Position100ns = Timeline.Position().count();
				TimelineProperties.m_LastUpdatedUtc100ns = Timeline.LastUpdatedTime().time_since_epoch().count();
				const SystemMediaControls::STimelineSnapshot TimelineSnapshot = SystemMediaControls::NormalizeTimelineProperties(
					TimelineProperties,
					TimelineObservedUtc.time_since_epoch().count(),
					TimelineReadTick,
					time_freq());
				State.m_PositionMs = TimelineSnapshot.m_PositionMs;
				State.m_DurationMs = TimelineSnapshot.m_DurationMs;
				State.m_PositionUpdatedTick = TimelineSnapshot.m_PositionUpdatedTick;
				State.m_TimelineGeneration = TimelineGenerationTracker.Update(TimelineProperties);
				HasMedia = true;

				const auto Now = std::chrono::steady_clock::now();
				if(SourceChanged || Now - LastPropsUpdate >= std::chrono::seconds(1))
				{
					LastPropsUpdate = Now;
					try
					{
						const auto MediaPropsOp = Session.TryGetMediaPropertiesAsync();
						if(!WaitForAsync(MediaPropsOp, Stop))
						{
							if(Stop.load(std::memory_order_relaxed))
								break;
							ClearMediaDetails(State, AlbumArtKey, AlbumArtUpdate);
						}
						else
						{
							const auto MediaProps = MediaPropsOp.GetResults();
							if(!MediaProps)
							{
								ClearMediaDetails(State, AlbumArtKey, AlbumArtUpdate);
							}
							else
							{
								const std::string Title = winrt::to_string(MediaProps.Title());
								std::string Artist = winrt::to_string(MediaProps.Artist());
								std::string Album = winrt::to_string(MediaProps.AlbumTitle());
								ApplyAppleMusicMetadataFix(SourceAppId.c_str(), Artist, Album);

								if(!Title.empty())
								{
									str_copy(State.m_aTitle, Title.c_str(), sizeof(State.m_aTitle));
								}
								else
								{
									State.m_aTitle[0] = '\0';
								}

								if(!Artist.empty())
								{
									str_copy(State.m_aArtist, Artist.c_str(), sizeof(State.m_aArtist));
								}
								else
								{
									State.m_aArtist[0] = '\0';
								}

								if(!Album.empty())
								{
									str_copy(State.m_aAlbum, Album.c_str(), sizeof(State.m_aAlbum));
								}
								else
								{
									State.m_aAlbum[0] = '\0';
								}

								const bool HasText = !Title.empty() || !Artist.empty() || !Album.empty();
								if(HasText)
								{
									bool UploadFailed;
									{
										std::scoped_lock Lock(pShared->m_Mutex);
										UploadFailed = std::exchange(pShared->m_AlbumArtUploadFailed, false);
									}
									std::string NewKey = Title;
									NewKey.push_back('\n');
									NewKey.append(Artist);
									NewKey.push_back('\n');
									NewKey.append(Album);
									SystemMediaControls::RefreshAlbumArt(AlbumArtKey, std::move(NewKey), UploadFailed, [&] {
										const auto Thumbnail = MediaProps.Thumbnail();
										AlbumArtUpdate.emplace(Thumbnail ? PrepareAlbumArt(Thumbnail, Stop) : nullptr);
										return !Thumbnail || *AlbumArtUpdate != nullptr;
									});
								}
								else
								{
									ClearMediaDetails(State, AlbumArtKey, AlbumArtUpdate);
								}
							}
						}
					}
					catch(const winrt::hresult_error &)
					{
						ClearMediaDetails(State, AlbumArtKey, AlbumArtUpdate);
					}
				}

				if(Stop.load(std::memory_order_relaxed))
					break;
				{
					std::scoped_lock Lock(pShared->m_Mutex);
					pShared->m_State = State;
					pShared->m_HasMedia = HasMedia;
					pShared->PublishAlbumArtUpdate(AlbumArtUpdate);
				}

				CQmMediaCommandQueue::TBatch Commands;
				{
					std::scoped_lock Lock(pShared->m_Mutex);
					pShared->m_Commands.Take(Commands);
				}
				if(Session)
				{
					for(const auto &Command : Commands)
					{
						if(Stop.load(std::memory_order_relaxed))
							break;
						try
						{
							// 当前选中的播放会话可能与系统前台会话不同，按所选应用 id 分派。
							if(!m_BackendEnabled.load(std::memory_order_relaxed) || Command.m_SourceAppId != SourceAppId)
								continue;
							switch(Command.m_Type)
							{
							case ECommand::Prev:
								Session.TrySkipPreviousAsync();
								break;
							case ECommand::PlayPause:
								Session.TryTogglePlayPauseAsync();
								break;
							case ECommand::Next:
								Session.TrySkipNextAsync();
								break;
							}
						}
						catch(const winrt::hresult_error &)
						{
							continue;
						}
					}
				}
			}

			catch(const winrt::hresult_error &)
			{
				PlayerVolume.Reset();
				ResetSharedState(pShared, State, HasMedia, AlbumArtKey);
			}
			catch(...)
			{
				PlayerVolume.Reset();
				ResetSharedState(pShared, State, HasMedia, AlbumArtKey);
			}

			std::this_thread::sleep_for(std::chrono::milliseconds(200));
		}
	}
}
#endif

#if SYSTEM_MEDIA_CONTROLS_MPRIS_ENABLED
// Linux/BSD 的媒体集成走 MPRIS：会话总线上每个播放器都提供
// org.mpris.MediaPlayer2.Player，属性语义与 SMTC 基本一一对应。

static constexpr int MPRIS_POLL_INTERVAL_MS = 500;
static constexpr const char *MPRIS_NAME_PREFIX = "org.mpris.MediaPlayer2.";
static constexpr const char *MPRIS_OBJECT_PATH = "/org/mpris/MediaPlayer2";
static constexpr const char *MPRIS_PLAYER_INTERFACE = "org.mpris.MediaPlayer2.Player";
static constexpr const char *MPRIS_PROPERTIES_INTERFACE = "org.freedesktop.DBus.Properties";
static constexpr const char *DBUS_SERVICE_NAME = "org.freedesktop.DBus";
static constexpr const char *DBUS_OBJECT_PATH = "/org/freedesktop/DBus";
static constexpr const char *DBUS_INTERFACE_NAME = "org.freedesktop.DBus";

static thread_local SystemMediaControls::CMprisRequestContext s_MprisContext;
using CMprisMessage = std::unique_ptr<DBusMessage, decltype(&dbus_message_unref)>;
struct CMprisConnectionDeleter
{
	void operator()(DBusConnection *pConnection) const noexcept
	{
		dbus_connection_close(pConnection);
		dbus_connection_unref(pConnection);
	}
};
struct CMprisPendingDeleter
{
	void operator()(DBusPendingCall *pPending) const noexcept
	{
		if(!dbus_pending_call_get_completed(pPending))
			dbus_pending_call_cancel(pPending);
		dbus_pending_call_unref(pPending);
	}
};
static int64_t MprisNowMs() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static bool MprisRequestAllowed() { return s_MprisContext.Allowed(MprisNowMs()); }

static DBusMessage *MprisSendBlocking(DBusConnection *pConnection, DBusMessage *pRequest)
{
	const CMprisMessage Request(pRequest, dbus_message_unref);
	if(!Request || !MprisRequestAllowed())
		return nullptr;
	DBusPendingCall *pPending = nullptr;
	const int Timeout = s_MprisContext.Timeout(MprisNowMs());
	const SystemMediaControls::CMprisPollBudget RequestBudget(MprisNowMs(), Timeout);
	const bool Sent = dbus_connection_send_with_reply(pConnection, Request.get(), &pPending, Timeout) != FALSE;
	const std::unique_ptr<DBusPendingCall, CMprisPendingDeleter> Pending(pPending);
	if(!Sent || !Pending)
		return nullptr;
	const bool Completed = SystemMediaControls::MprisWaitForReply(RequestBudget, [] { return s_MprisContext.StopRequested(); }, [] { return MprisNowMs(); }, [pPending] { return dbus_pending_call_get_completed(pPending) != FALSE; }, [pConnection](int Slice) { return dbus_connection_read_write_dispatch(pConnection, Slice) != FALSE; });
	CMprisMessage Reply(Completed ? dbus_pending_call_steal_reply(pPending) : nullptr, dbus_message_unref);
	if(Reply && dbus_message_get_type(Reply.get()) != DBUS_MESSAGE_TYPE_METHOD_RETURN)
		return nullptr;
	return Reply.release();
}

static DBusMessage *MprisPropertiesGetAll(DBusConnection *pConnection, const char *pDestination, const char *pInterface)
{
	DBusMessage *pRequest = dbus_message_new_method_call(pDestination, MPRIS_OBJECT_PATH, MPRIS_PROPERTIES_INTERFACE, "GetAll");
	if(pRequest == nullptr)
		return nullptr;
	if(!dbus_message_append_args(pRequest, DBUS_TYPE_STRING, &pInterface, DBUS_TYPE_INVALID))
	{
		dbus_message_unref(pRequest);
		return nullptr;
	}
	return MprisSendBlocking(pConnection, pRequest);
}

static DBusMessage *MprisPropertiesGet(DBusConnection *pConnection, const char *pDestination, const char *pInterface, const char *pProperty)
{
	DBusMessage *pRequest = dbus_message_new_method_call(pDestination, MPRIS_OBJECT_PATH, MPRIS_PROPERTIES_INTERFACE, "Get");
	if(pRequest == nullptr)
		return nullptr;
	if(!dbus_message_append_args(pRequest, DBUS_TYPE_STRING, &pInterface, DBUS_TYPE_STRING, &pProperty, DBUS_TYPE_INVALID))
	{
		dbus_message_unref(pRequest);
		return nullptr;
	}
	return MprisSendBlocking(pConnection, pRequest);
}

// GetAll 的返回值就是 a{sv}，取出字典本体供后面按属性名查找。
static bool MprisPropertyDict(DBusMessage *pReply, DBusMessageIter *pDict)
{
	DBusMessageIter Iterator;
	if(pReply == nullptr || !dbus_message_iter_init(pReply, &Iterator) || dbus_message_iter_get_arg_type(&Iterator) != DBUS_TYPE_ARRAY)
		return false;
	dbus_message_iter_recurse(&Iterator, pDict);
	return true;
}

// 在 a{sv} 里按名字取一个变体，找到后 pValue 指向变体内部的值。
static bool MprisFindEntry(const DBusMessageIter *pDict, const char *pName, DBusMessageIter *pValue)
{
	DBusMessageIter Iterator = *pDict;
	while(dbus_message_iter_get_arg_type(&Iterator) == DBUS_TYPE_DICT_ENTRY)
	{
		DBusMessageIter Entry;
		dbus_message_iter_recurse(&Iterator, &Entry);
		if(dbus_message_iter_get_arg_type(&Entry) == DBUS_TYPE_STRING)
		{
			const char *pKey = nullptr;
			dbus_message_iter_get_basic(&Entry, &pKey);
			if(pKey != nullptr && str_comp(pKey, pName) == 0 && dbus_message_iter_next(&Entry) && dbus_message_iter_get_arg_type(&Entry) == DBUS_TYPE_VARIANT)
			{
				dbus_message_iter_recurse(&Entry, pValue);
				return true;
			}
		}
		dbus_message_iter_next(&Iterator);
	}
	return false;
}

static bool MprisGetString(const DBusMessageIter *pDict, const char *pName, std::string &Value)
{
	DBusMessageIter ValueIterator;
	if(!MprisFindEntry(pDict, pName, &ValueIterator) || dbus_message_iter_get_arg_type(&ValueIterator) != DBUS_TYPE_STRING)
		return false;
	const char *pText = nullptr;
	dbus_message_iter_get_basic(&ValueIterator, &pText);
	if(pText == nullptr)
		return false;
	Value = pText;
	return true;
}

static bool MprisGetTrackId(const DBusMessageIter *pDict, std::string &Value)
{
	DBusMessageIter Iterator;
	if(!MprisFindEntry(pDict, "mpris:trackid", &Iterator) || dbus_message_iter_get_arg_type(&Iterator) != DBUS_TYPE_OBJECT_PATH)
		return false;
	const char *pPath = nullptr;
	dbus_message_iter_get_basic(&Iterator, &pPath);
	if(pPath == nullptr)
		return false;
	Value = pPath;
	return true;
}

// MPRIS 的 xesam:artist 是字符串数组，这里只取第一个，避免拼接出奇怪的署名。
static bool MprisGetStringArrayFirst(const DBusMessageIter *pDict, const char *pName, std::string &Value)
{
	DBusMessageIter ValueIterator;
	if(!MprisFindEntry(pDict, pName, &ValueIterator) || dbus_message_iter_get_arg_type(&ValueIterator) != DBUS_TYPE_ARRAY)
		return false;
	DBusMessageIter ArrayIterator;
	dbus_message_iter_recurse(&ValueIterator, &ArrayIterator);
	if(dbus_message_iter_get_arg_type(&ArrayIterator) != DBUS_TYPE_STRING)
		return false;
	const char *pText = nullptr;
	dbus_message_iter_get_basic(&ArrayIterator, &pText);
	if(pText == nullptr)
		return false;
	Value = pText;
	return true;
}

static bool MprisGetBool(const DBusMessageIter *pDict, const char *pName, bool &Value)
{
	DBusMessageIter ValueIterator;
	if(!MprisFindEntry(pDict, pName, &ValueIterator) || dbus_message_iter_get_arg_type(&ValueIterator) != DBUS_TYPE_BOOLEAN)
		return false;
	dbus_bool_t Raw = FALSE;
	dbus_message_iter_get_basic(&ValueIterator, &Raw);
	Value = Raw != FALSE;
	return true;
}

static bool MprisGetDouble(const DBusMessageIter *pDict, const char *pName, double &Value)
{
	DBusMessageIter ValueIterator;
	if(!MprisFindEntry(pDict, pName, &ValueIterator) || dbus_message_iter_get_arg_type(&ValueIterator) != DBUS_TYPE_DOUBLE)
		return false;
	dbus_message_iter_get_basic(&ValueIterator, &Value);
	return true;
}

static bool MprisGetInt64(const DBusMessageIter *pDict, const char *pName, int64_t &Value)
{
	DBusMessageIter ValueIterator;
	if(!MprisFindEntry(pDict, pName, &ValueIterator) || dbus_message_iter_get_arg_type(&ValueIterator) != DBUS_TYPE_INT64)
		return false;
	dbus_int64_t Raw = 0;
	dbus_message_iter_get_basic(&ValueIterator, &Raw);
	Value = static_cast<int64_t>(Raw);
	return true;
}

static bool MprisListPlayers(DBusConnection *pConnection, std::vector<std::string> &Names)
{
	Names.clear();
	DBusMessage *pRequest = dbus_message_new_method_call(DBUS_SERVICE_NAME, DBUS_OBJECT_PATH, DBUS_INTERFACE_NAME, "ListNames");
	CMprisMessage pReply(MprisSendBlocking(pConnection, pRequest), dbus_message_unref);
	if(pReply == nullptr)
		return false;

	DBusMessageIter Iterator;
	if(dbus_message_iter_init(pReply.get(), &Iterator) && dbus_message_iter_get_arg_type(&Iterator) == DBUS_TYPE_ARRAY)
	{
		DBusMessageIter ArrayIterator;
		dbus_message_iter_recurse(&Iterator, &ArrayIterator);
		while(dbus_message_iter_get_arg_type(&ArrayIterator) == DBUS_TYPE_STRING)
		{
			const char *pName = nullptr;
			dbus_message_iter_get_basic(&ArrayIterator, &pName);
			// 前缀本身（不带播放器名）不是播放器，一并排除。
			if(pName != nullptr && str_startswith(pName, MPRIS_NAME_PREFIX) != nullptr && pName[str_length(MPRIS_NAME_PREFIX)] != '\0')
				Names.emplace_back(pName);
			dbus_message_iter_next(&ArrayIterator);
		}
	}
	return true;
}

// Position 不在 GetAll 的结果里（部分播放器刻意省略），需要单独读一次。
static std::string MprisGetOwner(DBusConnection *pConnection, const char *pName)
{
	DBusMessage *pRequest = dbus_message_new_method_call(DBUS_SERVICE_NAME, DBUS_OBJECT_PATH, DBUS_INTERFACE_NAME, "GetNameOwner");
	if(pRequest == nullptr)
		return {};
	if(!dbus_message_append_args(pRequest, DBUS_TYPE_STRING, &pName, DBUS_TYPE_INVALID))
	{
		dbus_message_unref(pRequest);
		return {};
	}
	CMprisMessage pReply(MprisSendBlocking(pConnection, pRequest), dbus_message_unref);
	if(pReply == nullptr)
		return {};
	const char *pOwner = nullptr;
	std::string Owner;
	if(dbus_message_get_args(pReply.get(), nullptr, DBUS_TYPE_STRING, &pOwner, DBUS_TYPE_INVALID) && pOwner != nullptr)
		Owner = pOwner;
	return Owner;
}

static bool MprisGetPosition(DBusConnection *pConnection, const char *pDestination, int64_t &PositionUs)
{
	CMprisMessage pReply(MprisPropertiesGet(pConnection, pDestination, MPRIS_PLAYER_INTERFACE, "Position"), dbus_message_unref);
	if(pReply == nullptr)
		return false;

	bool Success = false;
	DBusMessageIter Iterator;
	if(dbus_message_iter_init(pReply.get(), &Iterator) && dbus_message_iter_get_arg_type(&Iterator) == DBUS_TYPE_VARIANT)
	{
		DBusMessageIter Variant;
		dbus_message_iter_recurse(&Iterator, &Variant);
		if(dbus_message_iter_get_arg_type(&Variant) == DBUS_TYPE_INT64)
		{
			dbus_int64_t Raw = 0;
			dbus_message_iter_get_basic(&Variant, &Raw);
			PositionUs = static_cast<int64_t>(Raw);
			Success = true;
		}
	}
	return Success;
}

static bool MprisSetVolume(DBusConnection *pConnection, const char *pDestination, double Level)
{
	const CMprisMessage Request(dbus_message_new_method_call(pDestination, MPRIS_OBJECT_PATH, MPRIS_PROPERTIES_INTERFACE, "Set"), dbus_message_unref);
	if(!Request)
		return false;

	const char *pInterface = MPRIS_PLAYER_INTERFACE;
	const char *pProperty = "Volume";
	DBusMessageIter Iterator;
	dbus_message_iter_init_append(Request.get(), &Iterator);
	if(!dbus_message_iter_append_basic(&Iterator, DBUS_TYPE_STRING, &pInterface) ||
		!dbus_message_iter_append_basic(&Iterator, DBUS_TYPE_STRING, &pProperty))
		return false;
	DBusMessageIter Variant;
	if(!dbus_message_iter_open_container(&Iterator, DBUS_TYPE_VARIANT, "d", &Variant))
		return false;
	if(!dbus_message_iter_append_basic(&Variant, DBUS_TYPE_DOUBLE, &Level))
	{
		dbus_message_iter_abandon_container(&Iterator, &Variant);
		return false;
	}
	// close 失败也已经关闭子迭代器，不能再 abandon 或继续发送半份消息。
	if(!dbus_message_iter_close_container(&Iterator, &Variant))
		return false;

	// 异步发送由短片 dispatch 推进，不在退出路径执行可能阻塞的 flush。
	return dbus_connection_send(pConnection, Request.get(), nullptr) != FALSE;
}

static void MprisInvokeCommand(DBusConnection *pConnection, const char *pDestination, ECommand Command)
{
	const char *pMember = nullptr;
	switch(Command)
	{
	case ECommand::Prev: pMember = "Previous"; break;
	case ECommand::PlayPause: pMember = "PlayPause"; break;
	case ECommand::Next: pMember = "Next"; break;
	}
	DBusMessage *pRequest = dbus_message_new_method_call(pDestination, MPRIS_OBJECT_PATH, MPRIS_PLAYER_INTERFACE, pMember);
	if(pRequest == nullptr)
		return;
	dbus_connection_send(pConnection, pRequest, nullptr);
	dbus_message_unref(pRequest);
}

static void ResetMprisSharedState(CSystemMediaControls::SShared *pShared)
{
	std::scoped_lock Lock(pShared->m_Mutex);
	pShared->m_State = SPlainState{};
	pShared->m_HasMedia = false;
	pShared->m_PendingVolume.Reset();
	pShared->m_Commands.Clear();
}

void CSystemMediaControls::ThreadMain(SRuntime &Runtime, const std::atomic_bool &Stop)
{
	auto *pShared = Runtime.m_pShared.get();
	// libdbus 要求多线程程序在首次使用前初始化线程支持。
	if(!dbus_threads_init_default())
		return;

	SPlainState State{};
	bool HasMedia = false;
	std::string ActiveName;
	auto &SessionIdentity = Runtime.m_SessionIdentity;
	SystemMediaControls::CMprisTrackIdentity TrackIdentity;
	SystemMediaControls::CMprisCandidateScheduler CandidateScheduler;
	const SystemMediaControls::CMprisRequestContextScope Context(s_MprisContext, Stop);
	SystemMediaControls::CTimelineGenerationTracker TimelineGenerationTracker;
	std::vector<std::string> Players;

	while(!Stop)
	{
		DBusError Error;
		dbus_error_init(&Error);
		const std::unique_ptr<DBusConnection, CMprisConnectionDeleter> Connection(dbus_bus_get_private(DBUS_BUS_SESSION, &Error));
		DBusConnection *pConnection = Connection.get();
		dbus_error_free(&Error);
		if(pConnection == nullptr)
		{
			// 没有会话总线（例如纯 SSH 会话）时保持空状态，稍后重试。
			if(HasMedia)
				ResetMprisSharedState(pShared);
			HasMedia = false;
			State = SPlainState{};
			std::this_thread::sleep_for(std::chrono::milliseconds(MPRIS_POLL_INTERVAL_MS));
			continue;
		}
		dbus_connection_set_exit_on_disconnect(pConnection, FALSE);

		while(!Stop)
		{
			if(!m_BackendEnabled.load(std::memory_order_relaxed))
			{
				if(HasMedia)
					ResetMprisSharedState(pShared);
				HasMedia = false;
				State = SPlainState{};
				ActiveName.clear();
				TimelineGenerationTracker.Reset();
				SessionIdentity.Clear();
				TrackIdentity.Clear();
				if(!dbus_connection_read_write_dispatch(pConnection, MPRIS_POLL_INTERVAL_MS))
					break;
				continue;
			}

			const SystemMediaControls::CMprisPollBudget PollBudget(MprisNowMs(), 1000);
			const SystemMediaControls::CMprisRequestContextScope PollContext(s_MprisContext, Stop, &PollBudget, 200);
			MprisListPlayers(pConnection, Players);

			// 一次 GetAll 同时拿到播放状态和全部属性，顺便选出目标播放器。
			CMprisMessage pSelected(nullptr, dbus_message_unref);
			std::string SelectedName;
			std::string SelectedOwner;
			DBusMessageIter SelectedProperties;
			int BestScore = -1;
			CandidateScheduler.Visit(Players, ActiveName, PollBudget, [] { return MprisNowMs(); }, [&] { return Stop.load(); }, [&](const std::string &Name) {
				if(!MprisRequestAllowed())
					return false;
				const std::string Owner = MprisGetOwner(pConnection, Name.c_str());
				if(Owner.empty())
					return true;
				CMprisMessage pReply(MprisPropertiesGetAll(pConnection, Owner.c_str(), MPRIS_PLAYER_INTERFACE), dbus_message_unref);
				DBusMessageIter Properties;
				if(!MprisPropertyDict(pReply.get(), &Properties))
				{
					return true;
				}
				std::string PlaybackStatus;
				MprisGetString(&Properties, "PlaybackStatus", PlaybackStatus);
				// 选源优先级：正在播放 > 暂停 > 停止/未知。
				// 只认 "Playing" 的话，同时存在多个会话时会选中一个已停止、元数据
				// 全空的播放器（Electron 应用残留的 MPRIS 名字就是这样），
				// 于是能力位全为假、控件全部变灰。同分时保留先出现的那个，
				// 而先出现的已被换成了上一次的活动播放器。
				const int Score = PlaybackStatus == "Playing" ? 2 : (PlaybackStatus == "Paused" ? 1 : 0);
				if(pSelected == nullptr || Score > BestScore)
				{
					pSelected = std::move(pReply);
					SelectedName = Name;
					SelectedOwner = Owner;
					SelectedProperties = Properties;
					BestScore = Score;
					if(Score == 2)
						return false;
				}
				return true; });
			s_MprisContext.SetReserved(0);

			if(Stop.load())
			{
				break;
			}
			if(pSelected == nullptr)
			{
				if(HasMedia)
					ResetMprisSharedState(pShared);
				HasMedia = false;
				State = SPlainState{};
				ActiveName.clear();
				TimelineGenerationTracker.Reset();
				SessionIdentity.Clear();
				TrackIdentity.Clear();
				if(!dbus_connection_read_write_dispatch(pConnection, MPRIS_POLL_INTERVAL_MS))
					break;
				continue;
			}

			const bool SourceChanged = SessionIdentity.Update(SelectedName, SelectedOwner);
			const SPlainState PreviousState = State;
			// 属性是完整的本轮快照：缺失标题、艺术家、专辑和能力必须清空旧值。
			State = SPlainState{};
			if(SourceChanged)
			{
				// 换播放器时旧标题不能和新来源混在一起，世代号也一起翻新。
				State = SPlainState{};
				ActiveName = SelectedName;
				TimelineGenerationTracker.Reset();
			}
			str_copy(State.m_aSourceAppId, SelectedName.c_str() + str_length(MPRIS_NAME_PREFIX), sizeof(State.m_aSourceAppId));

			DBusMessageIter &Properties = SelectedProperties;

			std::string PlaybackStatus;
			MprisGetString(&Properties, "PlaybackStatus", PlaybackStatus);
			if(PlaybackStatus == "Playing")
			{
				State.m_PlaybackState = CSystemMediaControls::EPlaybackState::Playing;
				State.m_Playing = true;
			}
			else if(PlaybackStatus == "Paused")
			{
				State.m_PlaybackState = CSystemMediaControls::EPlaybackState::Paused;
				State.m_Playing = false;
			}
			else if(PlaybackStatus == "Stopped")
			{
				State.m_PlaybackState = CSystemMediaControls::EPlaybackState::Stopped;
				State.m_Playing = false;
			}
			else
			{
				State.m_PlaybackState = CSystemMediaControls::EPlaybackState::Unknown;
				State.m_Playing = false;
			}

			SystemMediaControls::SMprisPropertiesSnapshot Snapshot;
			MprisGetBool(&Properties, "CanControl", Snapshot.m_CanControl);
			MprisGetBool(&Properties, "CanPlay", Snapshot.m_CanPlay);
			MprisGetBool(&Properties, "CanPause", Snapshot.m_CanPause);
			MprisGetBool(&Properties, "CanGoPrevious", Snapshot.m_CanPrev);
			MprisGetBool(&Properties, "CanGoNext", Snapshot.m_CanNext);
			Snapshot.ApplyControlAvailability();
			State.m_CanPlay = Snapshot.m_CanPlay;
			State.m_CanPause = Snapshot.m_CanPause;
			State.m_CanPrev = Snapshot.m_CanPrev;
			State.m_CanNext = Snapshot.m_CanNext;
			double PlaybackRate = 1.0;
			State.m_PlaybackRate = MprisGetDouble(&Properties, "Rate", PlaybackRate) && std::isfinite(PlaybackRate) && PlaybackRate > 0.0 ? PlaybackRate : 1.0;

			double Volume = 0.0;
			if(MprisGetDouble(&Properties, "Volume", Volume) && std::isfinite(Volume))
			{
				// 规范里 Volume 只在 CanControl 为真时可写，没有单独的 CanSetVolume。
				State.m_CanSetVolume = Snapshot.m_CanControl;
				State.m_Volume = static_cast<float>(std::clamp(Volume, 0.0, 1.0));
			}
			else
			{
				State.m_CanSetVolume = false;
				State.m_Volume = 0.0f;
			}
			State.m_VolumeGeneration = SessionIdentity.Generation();

			std::optional<QmMediaVolume::SRequest> VolumeRequest;
			{
				std::scoped_lock Lock(pShared->m_Mutex);
				VolumeRequest = pShared->m_PendingVolume.Take(SessionIdentity.Generation());
			}
			if(VolumeRequest.has_value() && State.m_CanSetVolume &&
				!Stop.load(std::memory_order_relaxed) && m_BackendEnabled.load(std::memory_order_relaxed) &&
				MprisSetVolume(pConnection, SelectedOwner.c_str(), VolumeRequest->m_Level))
			{
				State.m_Volume = VolumeRequest->m_Level;
			}

			int64_t Duration100ns = 0;
			DBusMessageIter Metadata;
			if(MprisFindEntry(&Properties, "Metadata", &Metadata) && dbus_message_iter_get_arg_type(&Metadata) == DBUS_TYPE_ARRAY)
			{
				DBusMessageIter MetadataDict;
				dbus_message_iter_recurse(&Metadata, &MetadataDict);
				MprisGetString(&MetadataDict, "xesam:title", Snapshot.m_Title);
				MprisGetStringArrayFirst(&MetadataDict, "xesam:artist", Snapshot.m_Artist);
				MprisGetString(&MetadataDict, "xesam:album", Snapshot.m_Album);
				MprisGetTrackId(&MetadataDict, Snapshot.m_TrackId);

				int64_t LengthUs = 0;
				if(MprisGetInt64(&MetadataDict, "mpris:length", LengthUs) && LengthUs > 0)
					Duration100ns = SystemMediaControls::MprisMicrosecondsTo100ns(LengthUs);
			}

			str_copy(State.m_aTitle, Snapshot.m_Title.c_str(), sizeof(State.m_aTitle));
			str_copy(State.m_aArtist, Snapshot.m_Artist.c_str(), sizeof(State.m_aArtist));
			str_copy(State.m_aAlbum, Snapshot.m_Album.c_str(), sizeof(State.m_aAlbum));
			if(SourceChanged)
				TrackIdentity.Clear();
			const bool TrackChanged = TrackIdentity.Update(Snapshot);
			if(TrackChanged)
				TimelineGenerationTracker.Reset();
			int64_t PositionUs = 0;
			const bool HasPosition = MprisGetPosition(pConnection, SelectedOwner.c_str(), PositionUs);

			// Position 是查询当刻的实时值，因此不做 LastUpdatedTime 折算。
			SystemMediaControls::STimelineProperties TimelineProperties;
			TimelineProperties.m_Start100ns = 0;
			TimelineProperties.m_End100ns = Duration100ns;
			TimelineProperties.m_Position100ns = SystemMediaControls::MprisMicrosecondsTo100ns(PositionUs);
			TimelineProperties.m_LastUpdatedUtc100ns = 0;
			const SystemMediaControls::STimelineSnapshot TimelineSnapshot = SystemMediaControls::NormalizeTimelineProperties(
				TimelineProperties, 0, time_get_impl(), time_freq());
			State.m_DurationMs = TimelineSnapshot.m_DurationMs;
			const SystemMediaControls::SMprisPosition Position = SystemMediaControls::MprisResolvePosition(SourceChanged || TrackChanged, HasPosition,
				{PreviousState.m_PositionMs, PreviousState.m_PositionUpdatedTick, PreviousState.m_TimelineGeneration},
				{TimelineSnapshot.m_PositionMs, TimelineSnapshot.m_PositionUpdatedTick, HasPosition ? TimelineGenerationTracker.Update(TimelineProperties) : 0});
			State.m_PositionMs = Position.m_PositionMs;
			State.m_PositionUpdatedTick = Position.m_UpdatedTick;
			State.m_TimelineGeneration = Position.m_Generation;

			HasMedia = true;
			{
				std::scoped_lock Lock(pShared->m_Mutex);
				pShared->m_State = State;
				pShared->m_HasMedia = true;
			}

			CQmMediaCommandQueue::TBatch Commands;
			{
				std::scoped_lock Lock(pShared->m_Mutex);
				pShared->m_Commands.Take(Commands);
			}
			for(const SMediaCommand &Command : Commands)
			{
				if(!m_BackendEnabled.load(std::memory_order_relaxed) || !SessionIdentity.Accepts(Command.m_Generation))
					continue;
				if(Stop.load())
					break;
				MprisInvokeCommand(pConnection, SelectedOwner.c_str(), Command.m_Type);
			}

			pSelected.reset();

			// 带超时的读取代替 sleep：既不空转，又能及时清掉连接队列里的信号。
			if(!dbus_connection_read_write_dispatch(pConnection, MPRIS_POLL_INTERVAL_MS))
				break;
		}

		if(HasMedia)
			ResetMprisSharedState(pShared);
		HasMedia = false;
		State = SPlainState{};
		ActiveName.clear();
		TimelineGenerationTracker.Reset();
		SessionIdentity.Clear();
		TrackIdentity.Clear();
	}
}
#endif

#if SYSTEM_MEDIA_CONTROLS_BACKEND_ENABLED
CSystemMediaControls::SRuntime *CSystemMediaControls::Runtime() const
{
	return static_cast<SRuntime *>(m_Worker.State());
}

void CSystemMediaControls::EnsureBackendStarted() noexcept
{
	if(m_Worker.Running())
		return;
	class COperations : public CQmMediaWorker::COperations
	{
		CSystemMediaControls &m_Owner;

	public:
		explicit COperations(CSystemMediaControls &Owner) :
			m_Owner(Owner) {}
		std::unique_ptr<CQmMediaWorker::CState> CreateState() override { return std::make_unique<SRuntime>(m_Owner); }
	} Operations(*this);
#if SYSTEM_MEDIA_CONTROLS_WINRT_ENABLED
	constexpr int RetryMs = 200;
#else
	constexpr int RetryMs = MPRIS_POLL_INTERVAL_MS;
#endif
	m_Worker.EnsureStarted(Operations, MediaNowMs(), RetryMs);
}
#endif

void CSystemMediaControls::OnInit()
{
	if(m_Initialized)
		return;
	m_Initialized = true;
	m_LastNeteaseHookReadTime = 0;
	m_NeteaseHookReadTimeInitialized = false;
	SyncNeteaseHookConfiguration();
#if SYSTEM_MEDIA_CONTROLS_BACKEND_ENABLED
	m_BackendEnabled.store(g_Config.m_QmSmtcEnable != 0, std::memory_order_relaxed);
	EnsureBackendStarted();
#endif
}

void CSystemMediaControls::OnShutdown()
{
	m_Initialized = false;
#if SYSTEM_MEDIA_CONTROLS_BACKEND_ENABLED
	m_Worker.Stop();
	m_BackendEnabled.store(false, std::memory_order_relaxed);
#endif
	m_HookRetry.Reset();
	m_pNeteaseHook.reset();
	m_NeteaseHookConfigInitialized = false;
	m_LastNeteaseHookEnabled = false;
	m_LastNeteaseHookHelperPath.clear();
	m_HasNeteaseSnapshot = false;
	m_NeteaseSnapshot = {};
	m_LastNeteaseHookReadTime = 0;
	m_NeteaseHookReadTimeInitialized = false;
}

void CSystemMediaControls::OnUpdate()
{
	if(!m_Initialized)
		return;
#if SYSTEM_MEDIA_CONTROLS_BACKEND_ENABLED
	const int64_t EntryStart = time_get_nanoseconds().count();
#endif
	const int64_t HookSyncStart = time_get_nanoseconds().count();
	const bool HookReady = SyncNeteaseHookConfiguration();
	const double HookSyncMs = (double)(time_get_nanoseconds().count() - HookSyncStart) * 1000.0 / time_freq();
	if(HookSyncMs >= 20.0)
		QmPerfLogStage("perf/system_media_controls", "netease_sync", HookSyncMs, true);
	// v5 是网易云私有补充数据。只在短帧窗口到期时读取，避免主线程每帧
	// 重试共享内存、复制快照和计算校验和。
	if(!HookReady || !m_LastNeteaseHookEnabled)
	{
		if(m_HasNeteaseSnapshot)
		{
			m_HasNeteaseSnapshot = false;
			m_NeteaseSnapshot = {};
		}
		if(m_NeteaseHookReadTimeInitialized)
		{
			m_LastNeteaseHookReadTime = 0;
			m_NeteaseHookReadTimeInitialized = false;
		}
	}
	else if(m_pNeteaseHook)
	{
		const int64_t Now = time_get_nanoseconds().count();
		const int64_t RefreshInterval = time_freq() * SystemMediaControls::NETEASE_HOOK_REFRESH_INTERVAL_MS / 1000;
		if(SystemMediaControls::ShouldRefreshNeteaseHookSnapshot(Now, m_LastNeteaseHookReadTime, m_NeteaseHookReadTimeInitialized, RefreshInterval))
		{
			m_LastNeteaseHookReadTime = Now;
			m_NeteaseHookReadTimeInitialized = true;
			QmNeteaseHook::SSnapshotV5 Snapshot{};
			const int64_t ReadStart = time_get_nanoseconds().count();
			const bool ReadOk = m_pNeteaseHook->ReadV5(&Snapshot, g_Config.m_QmNeteaseHookTimeoutMs);
			const double ReadMs = (double)(time_get_nanoseconds().count() - ReadStart) * 1000.0 / time_freq();
			if(ReadMs >= 20.0)
				QmPerfLogStage("perf/system_media_controls", "netease_read", ReadMs, true);
			if(ReadOk)
			{
				m_NeteaseSnapshot = Snapshot;
				m_HasNeteaseSnapshot = true;
			}
			else
			{
				m_NeteaseSnapshot = {};
				m_HasNeteaseSnapshot = false;
			}
		}
	}
#if SYSTEM_MEDIA_CONTROLS_BACKEND_ENABLED
	{
		const double NeteaseTotalMs = (double)(time_get_nanoseconds().count() - EntryStart) * 1000.0 / time_freq();
		if(NeteaseTotalMs >= 20.0)
			QmPerfLogStage("perf/system_media_controls", "netease_total", NeteaseTotalMs, true);
	}
	const bool BackendEnabled = g_Config.m_QmSmtcEnable != 0;
	m_BackendEnabled.store(BackendEnabled, std::memory_order_relaxed);
	{
		const int64_t Start = time_get_nanoseconds().count();
		EnsureBackendStarted();
		const double BackendStartMs = (double)(time_get_nanoseconds().count() - Start) * 1000.0 / time_freq();
		if(BackendStartMs >= 20.0)
			QmPerfLogStage("perf/system_media_controls", "backend_start", BackendStartMs, true);
	}
	auto *pRuntime = Runtime();
	auto *pShared = pRuntime ? pRuntime->m_pShared.get() : nullptr;
	SState *pMainState = MainState();
	{
		const double RuntimeTotalMs = (double)(time_get_nanoseconds().count() - EntryStart) * 1000.0 / time_freq();
		if(RuntimeTotalMs >= 20.0)
			QmPerfLogStage("perf/system_media_controls", "runtime_total", RuntimeTotalMs, true);
	}
	if(!pShared || !pMainState)
		return;

	if(!BackendEnabled || !m_Worker.Running())
	{
		if(MainHasMedia())
		{
#if SYSTEM_MEDIA_CONTROLS_WINRT_ENABLED
			pRuntime->m_pWinrt->m_pSourceAppId.reset();
			// 快速关闭再打开时，后台可能还保留当前曲目的封面缓存键。
			if(!BackendEnabled && (pMainState->m_AlbumArt.IsValid() || pMainState->m_AlbumArtCircular.IsValid()))
				RequestAlbumArtRetry(pShared);
#endif
			ClearState(*pMainState, Graphics());
			SetMainHasMedia(false);
		}
		return;
	}

	SPlainState SharedState{};
	bool HasMedia = false;
#if SYSTEM_MEDIA_CONTROLS_WINRT_ENABLED
	IGraphics *pGraphics = Graphics();
	TAlbumArtUpdate AlbumArtUpdate;
#endif
	{
		const int64_t LockStart = time_get_nanoseconds().count();
		{
			std::scoped_lock Lock(pShared->m_Mutex);
			SharedState = pShared->m_State;
			HasMedia = pShared->m_HasMedia;
#if SYSTEM_MEDIA_CONTROLS_WINRT_ENABLED
			if(pGraphics)
				AlbumArtUpdate.swap(pShared->m_AlbumArtUpdate);
#endif
		}
		const double LockMs = (double)(time_get_nanoseconds().count() - LockStart) * 1000.0 / time_freq();
		if(LockMs >= 20.0)
			QmPerfLogStage("perf/system_media_controls", "shared_state_lock", LockMs, true);
	}

	if(!HasMedia)
	{
		if(MainHasMedia())
			ClearState(*pMainState, Graphics());
		SetMainHasMedia(false);
#if SYSTEM_MEDIA_CONTROLS_WINRT_ENABLED
		pRuntime->m_pWinrt->m_pSourceAppId.reset();
#endif
	}
	else
	{
		const int64_t ApplyStart = time_get_nanoseconds().count();
		SetMainHasMedia(true);
		ApplySharedState(SharedState, *pMainState);
#if SYSTEM_MEDIA_CONTROLS_WINRT_ENABLED
		pRuntime->m_pWinrt->m_pSourceAppId = SharedState.m_pSourceAppId;
		if(pGraphics)
			ApplyAlbumArtUpdate(pShared, AlbumArtUpdate, *pMainState, pGraphics, Client());
#endif
		const double ApplyMs = (double)(time_get_nanoseconds().count() - ApplyStart) * 1000.0 / time_freq();
		if(ApplyMs >= 20.0)
			QmPerfLogStage("perf/system_media_controls", "apply_shared_state", ApplyMs, true);
	}
	{
		const double OnUpdateTotalMs = (double)(time_get_nanoseconds().count() - EntryStart) * 1000.0 / time_freq();
		if(OnUpdateTotalMs >= 20.0)
			QmPerfLogStage("perf/system_media_controls", "onupdate_total", OnUpdateTotalMs, true);
	}
#endif
}

bool CSystemMediaControls::GetStateSnapshot(SState &State) const
{
#if SYSTEM_MEDIA_CONTROLS_BACKEND_ENABLED
	if(!g_Config.m_QmSmtcEnable)
	{
		State = SState{};
		return false;
	}

	if(const SState *pMainState = MainState(); m_Worker.Running() && pMainState != nullptr && MainHasMedia())
	{
		State = *pMainState;
		return true;
	}
#endif
	State = SState{};
	return false;
}

#if SYSTEM_MEDIA_CONTROLS_BACKEND_ENABLED
CSystemMediaControls::SState *CSystemMediaControls::MainState()
{
	auto *pRuntime = Runtime();
	if(!pRuntime)
		return nullptr;
#if SYSTEM_MEDIA_CONTROLS_WINRT_ENABLED
	if(pRuntime->m_pWinrt)
		return &pRuntime->m_pWinrt->m_State;
#endif
#if SYSTEM_MEDIA_CONTROLS_MPRIS_ENABLED
	if(pRuntime->m_pMpris)
		return &pRuntime->m_pMpris->m_State;
#endif
	return nullptr;
}

const CSystemMediaControls::SState *CSystemMediaControls::MainState() const
{
	auto *pRuntime = Runtime();
	if(!pRuntime)
		return nullptr;
#if SYSTEM_MEDIA_CONTROLS_WINRT_ENABLED
	if(pRuntime->m_pWinrt)
		return &pRuntime->m_pWinrt->m_State;
#endif
#if SYSTEM_MEDIA_CONTROLS_MPRIS_ENABLED
	if(pRuntime->m_pMpris)
		return &pRuntime->m_pMpris->m_State;
#endif
	return nullptr;
}

bool CSystemMediaControls::MainHasMedia() const
{
	auto *pRuntime = Runtime();
	if(!pRuntime)
		return false;
#if SYSTEM_MEDIA_CONTROLS_WINRT_ENABLED
	if(pRuntime->m_pWinrt)
		return pRuntime->m_pWinrt->m_HasMedia;
#endif
#if SYSTEM_MEDIA_CONTROLS_MPRIS_ENABLED
	if(pRuntime->m_pMpris)
		return pRuntime->m_pMpris->m_HasMedia;
#endif
	return false;
}

void CSystemMediaControls::SetMainHasMedia(bool HasMedia)
{
	auto *pRuntime = Runtime();
	if(!pRuntime)
		return;
#if SYSTEM_MEDIA_CONTROLS_WINRT_ENABLED
	if(pRuntime->m_pWinrt)
		pRuntime->m_pWinrt->m_HasMedia = HasMedia;
#endif
#if SYSTEM_MEDIA_CONTROLS_MPRIS_ENABLED
	if(pRuntime->m_pMpris)
		pRuntime->m_pMpris->m_HasMedia = HasMedia;
#endif
}

const CSystemMediaControls::SState *CSystemMediaControls::ActiveState() const
{
	if(!g_Config.m_QmSmtcEnable || !m_Worker.Running() || !Runtime() || !MainHasMedia())
		return nullptr;
	return MainState();
}
#endif

bool CSystemMediaControls::GetNeteaseSnapshot(QmNeteaseHook::SSnapshotV5 &Snapshot) const
{
	if(!m_HasNeteaseSnapshot)
	{
		Snapshot = {};
		return false;
	}
	Snapshot = m_NeteaseSnapshot;
	return true;
}

void CSystemMediaControls::SubmitCommand(CQmMediaCommandQueue::ECommand Command) noexcept
{
#if SYSTEM_MEDIA_CONTROLS_BACKEND_ENABLED
	try
	{
		const SState *pMainState = ActiveState();
		if(pMainState == nullptr)
			return;
		auto *pRuntime = Runtime();
#if SYSTEM_MEDIA_CONTROLS_WINRT_ENABLED
		const auto &pFullSourceAppId = pRuntime->m_pWinrt->m_pSourceAppId;
		if(!pFullSourceAppId)
			return;
		const char *pSourceAppId = pFullSourceAppId->c_str();
#else
		const char *pSourceAppId = pMainState->m_aSourceAppId;
#endif
		auto *pShared = pRuntime->m_pShared.get();
		std::scoped_lock Lock(pShared->m_Mutex);
		pShared->m_Commands.TryEnqueue(Command, pSourceAppId, pMainState->m_VolumeGeneration);
	}
	catch(...)
	{
		// 后端不可用或提交失败只影响此命令，不让按钮回调中断主循环。
	}
#else
	(void)Command;
#endif
}

void CSystemMediaControls::Previous() noexcept
{
	SubmitCommand(CQmMediaCommandQueue::ECommand::Prev);
}

void CSystemMediaControls::PlayPause() noexcept
{
	SubmitCommand(CQmMediaCommandQueue::ECommand::PlayPause);
}

void CSystemMediaControls::Next() noexcept
{
	SubmitCommand(CQmMediaCommandQueue::ECommand::Next);
}

void CSystemMediaControls::SetVolume(uint64_t Generation, float Volume)
{
#if SYSTEM_MEDIA_CONTROLS_BACKEND_ENABLED
	auto *pRuntime = Runtime();
	if(!g_Config.m_QmSmtcEnable || !m_Worker.Running() || !pRuntime)
		return;
	auto *pShared = pRuntime->m_pShared.get();
	std::scoped_lock Lock(pShared->m_Mutex);
	if(pShared->m_HasMedia && pShared->m_State.m_CanSetVolume && pShared->m_State.m_VolumeGeneration == Generation)
		pShared->m_PendingVolume.Set(Generation, Volume);
#endif
}
