#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_QM_MUSIC_HOOK_REGISTRY_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_QM_MUSIC_HOOK_REGISTRY_H

#include <base/str.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

// 值沿用歌词展示、歌曲切换和社区歌词使用的来源编号，和设置行顺序无关。
enum class EQmMusicSource
{
	NONE = 0,
	NETEASE = 1,
	SODA = 2,
	KUGOU = 3,
	QQMUSIC = 4,
	SPOTIFY = 5,
	LX_MUSIC = 6,
};

// 媒体会话和进程识别共用同一套来源编号，不依赖设置页或已保存的播放器开关。
struct SQmMusicHookEntry
{
	// Windows 下目标音乐应用主进程名(如 cloudmusic.exe);非 Windows 平台不使用。
	const wchar_t *m_pProcessName;
	EQmMusicSource m_Source = EQmMusicSource::NONE;
	const char *m_pAppId = nullptr;
};

// 对一条进程快照同时匹配所有已注册 Hook，避免为每个应用重复遍历系统进程表。
inline uint64_t QmMusicHookMaskForProcess(const wchar_t *pProcessName, const SQmMusicHookEntry *pHooks, size_t Count)
{
	if(pProcessName == nullptr || pHooks == nullptr)
		return 0;
	const auto EqualsIgnoreCase = [](const wchar_t *pLeft, const wchar_t *pRight) {
		for(;;)
		{
			const wchar_t Left = *pLeft++;
			const wchar_t Right = *pRight++;
			const wchar_t LowerLeft = Left >= L'A' && Left <= L'Z' ? (wchar_t)(Left - L'A' + L'a') : Left;
			const wchar_t LowerRight = Right >= L'A' && Right <= L'Z' ? (wchar_t)(Right - L'A' + L'a') : Right;
			if(LowerLeft != LowerRight)
				return false;
			if(LowerLeft == L'\0')
				return true;
		}
	};
	uint64_t Mask = 0;
	for(size_t i = 0; i < Count && i < 64; ++i)
		if(pHooks[i].m_pProcessName != nullptr && EqualsIgnoreCase(pProcessName, pHooks[i].m_pProcessName))
			Mask |= uint64_t(1) << i;
	return Mask;
}

inline const SQmMusicHookEntry *QmMusicHookRegistry(size_t *pCount)
{
	static const SQmMusicHookEntry aEntries[] = {
		{L"cloudmusic.exe", EQmMusicSource::NETEASE, "cloudmusic"},
		{L"SodaMusic.exe", EQmMusicSource::SODA, "SodaMusic"},
		{L"Spotify.exe", EQmMusicSource::SPOTIFY, "Spotify"},
		{L"KuGou.exe", EQmMusicSource::KUGOU, "KuGou"},
		{L"QQMusic.exe", EQmMusicSource::QQMUSIC, "QQMusic"},
		{L"lx-music-desktop.exe", EQmMusicSource::LX_MUSIC, "lx-music-desktop"},
	};
	if(pCount != nullptr)
		*pCount = sizeof(aEntries) / sizeof(aEntries[0]);
	return aEntries;
}

// 桌面应用可报告可执行文件路径、包标识或媒体会话名。只匹配完整字段，避免把辅助进程认作播放器。
inline EQmMusicSource QmPlayingMusicSource(const char *pAppId)
{
	if(!pAppId || !*pAppId)
		return EQmMusicSource::NONE;
	if(const char *pLast = str_rchr(pAppId, '/'))
		pAppId = pLast + 1;
	if(const char *pLast = str_rchr(pAppId, '\\'))
		pAppId = pLast + 1;
	const char *pExe = str_endswith_nocase(pAppId, ".exe");
	const auto Matches = [pAppId, pExe](const char *pName) {
		const int Length = str_length(pName);
		if(pExe)
			return pExe - pAppId == Length && str_comp_nocase_num(pAppId, pName, Length) == 0;
		const auto IsSeparator = [](char Ch) {
			return Ch == '.' || Ch == '!' || Ch == '_' || Ch == '\0';
		};
		for(const char *p = str_find_nocase(pAppId, pName); p; p = str_find_nocase(p + Length, pName))
			if((p == pAppId || IsSeparator(p[-1])) && IsSeparator(p[Length]))
				return true;
		return false;
	};

	size_t Count;
	const auto *pHooks = QmMusicHookRegistry(&Count);
	for(size_t i = 0; i < Count; ++i)
		if(pHooks[i].m_pAppId && Matches(pHooks[i].m_pAppId))
			return pHooks[i].m_Source;
	if(Matches("SpotifyMusic"))
		return EQmMusicSource::SPOTIFY;
	if(Matches("QQ Music") || Matches("QQ音乐") || Matches("Tencent.QQMusic"))
		return EQmMusicSource::QQMUSIC;
	if(Matches("toside.music.desktop") || Matches("lx-music"))
		return EQmMusicSource::LX_MUSIC;
	if(Matches("NeteaseMusic") || Matches("NetEase Cloud Music") || Matches("网易云音乐"))
		return EQmMusicSource::NETEASE;
	return EQmMusicSource::NONE;
}

class CQmMusicSourceSelection
{
	EQmMusicSource m_Source = EQmMusicSource::NONE;
	bool m_HasSession = false;
	char m_aLastAppId[128] = {};
	EQmMusicSource m_LastAppSource = EQmMusicSource::NONE;

public:
	void Reset()
	{
		m_Source = EQmMusicSource::NONE;
		m_HasSession = false;
		m_aLastAppId[0] = '\0';
	}

	// 会话更新和集成读取可能跨过一次媒体状态发布，只按完整标识复用识别结果。
	EQmMusicSource ResolveApp(const char *pAppId)
	{
		if(!pAppId || !*pAppId)
			return EQmMusicSource::NONE;
		if(str_comp(m_aLastAppId, pAppId) == 0)
			return m_LastAppSource;
		const auto Source = QmPlayingMusicSource(pAppId);
		const size_t Length = std::strlen(pAppId);
		if(Length < sizeof(m_aLastAppId))
		{
			std::memcpy(m_aLastAppId, pAppId, Length + 1);
			m_LastAppSource = Source;
		}
		return Source;
	}

	// 空指针表示没有会话；SessionActive 表示会话未停止（含暂停）。
	// 即使暂停也保留已识别播放器的来源，API/歌词集成才能继续提供暂停态的音量、时长和歌词；
	// 停止或不支持的会话仍归 NONE，并阻止后台扫描把其他播放器顶上来。
	bool UpdateSession(const char *pAppId, bool SessionActive = true)
	{
		if(!pAppId)
		{
			if(m_HasSession)
				Reset();
			return false;
		}
		m_HasSession = true;
		m_Source = SessionActive ? ResolveApp(pAppId) : EQmMusicSource::NONE;
		return true;
	}

	void UpdateRunningApps(uint64_t RunningMask)
	{
		if(m_HasSession)
			return;
		m_Source = EQmMusicSource::NONE;
		if(RunningMask == 0 || (RunningMask & (RunningMask - 1)) != 0)
			return;
		size_t Count;
		const auto *pHooks = QmMusicHookRegistry(&Count);
		for(size_t i = 0; i < Count && i < 64; ++i)
			if(RunningMask == (uint64_t(1) << i))
				m_Source = pHooks[i].m_Source;
	}

	EQmMusicSource Active(bool Enabled) const { return Enabled ? m_Source : EQmMusicSource::NONE; }
};

#endif
