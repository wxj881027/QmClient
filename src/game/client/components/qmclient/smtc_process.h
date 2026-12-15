#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SMTC_PROCESS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SMTC_PROCESS_H

#include <base/detect.h>

#if defined(CONF_FAMILY_WINDOWS) && defined(_MSC_VER)
#include "media_volume_logic.h"
#include "prepared_media_art.h"

#include <game/client/components/system_media_controls.h>

namespace QmSmtc
{
	using SPlayback = CSystemMediaControls::SPlayback;
	using ECommand = CQmMediaCommandQueue::ECommand;

	struct SDecodedAlbumArt : CQmPreparedMediaArt
	{
		using CQmPreparedMediaArt::CQmPreparedMediaArt;
		SystemMediaControls::SAlbumArtFingerprint m_Fingerprint{};
		SystemMediaControls::SAlbumArtGradient m_Gradient{};
	};

	// 未设置表示沿用封面，空指针表示清除，非空指针表示替换。
	using TAlbumArtUpdate = std::optional<std::unique_ptr<SDecodedAlbumArt>>;

	struct SRequests
	{
		uint64_t m_SessionGeneration = 0;
		std::array<ECommand, 64> m_aCommands{};
		size_t m_Count = 0;
		QmMediaVolume::SRequest m_Volume{};
		bool m_ReloadArt = false;

		void Append(const SRequests &Newer);
	};

	class CSignal
	{
		friend class CChannel;
		void *m_pEvent;

	public:
		CSignal();
		~CSignal();
		CSignal(const CSignal &) = delete;
		CSignal &operator=(const CSignal &) = delete;
		void Notify() const noexcept;
		void Wait(unsigned TimeoutMs) const;
	};

	class CReceiver
	{
	public:
		CSignal m_Changed;
		virtual ~CReceiver() = default;
		virtual SRequests Collect() = 0;
		virtual void Receive(const SPlayback &Playback, TAlbumArtUpdate &Art) = 0;
		virtual void Reset() = 0;

		void Supervise(const std::atomic_bool &Enabled, const std::atomic_bool &Stop);
	};

	// 客户端与辅助进程各自持有通道一端。只有后台线程访问跨进程互斥量。
	class CChannel
	{
		struct SImpl;
		std::unique_ptr<SImpl> m_pImpl;
		friend class CReceiver;
		explicit CChannel(uint64_t Generation);
		void Pump(CReceiver &Receiver, const std::atomic_bool &Enabled, const std::atomic_bool &Stop);

	public:
		CChannel(int argc, const char **ppArgv);
		~CChannel();
		uint64_t FirstGeneration() const;
		const std::atomic_bool &StopRequested() const;
		bool WaitForRequest(const CSignal &Local, unsigned TimeoutMs);
		SRequests TakeRequests();
		void Publish(const SPlayback &Playback, const SystemMediaControls::STimelineProperties &Timeline, const TAlbumArtUpdate &Art);
	};

	int RunWorker(int argc, const char **ppArgv);
}
#endif
#endif
