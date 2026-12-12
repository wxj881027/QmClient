#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_QM_MUSIC_HOOK_REGISTRY_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_QM_MUSIC_HOOK_REGISTRY_H

#include <base/str.h>

#include <engine/shared/config.h>

#include <cstddef>
#include <cstdint>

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

// 音乐 Hook 注册表:一个 Hook 一行。未来新增音乐客户端 Hook 时在此追加一行,
// 设置页的互斥开关与「跟随正在运行的音乐应用」共用这里的来源。
// 注意:设置页文案需要像现有条目一样在 translations/i18n 源文件中登记
// (extract_strings 只扫描字面量 Localize 调用)。
struct SQmMusicHookEntry
{
	// 启用开关配置项指针(0=关闭,非 0=启用)。
	int *m_pEnableConfig;
	// 设置页按钮 id 与显示文案(显示文案为英文源串,运行时经 Localize 翻译)。
	const char *m_pSettingsTextId;
	const char *m_pSettingsText;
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
		{&g_Config.m_QmNeteaseHookEnable, "Enable Netease music Hook", "Enable Netease music Hook", L"cloudmusic.exe", EQmMusicSource::NETEASE, "cloudmusic"},
		{&g_Config.m_QmSodaHookEnable, "Enable SodaMusic Hook", "Enable SodaMusic Hook", L"SodaMusic.exe", EQmMusicSource::SODA, "SodaMusic"},
		{&g_Config.m_QmSpotifyEnable, "Enable Spotify lyrics", "Enable Spotify lyrics", L"Spotify.exe", EQmMusicSource::SPOTIFY, "Spotify"},
		{&g_Config.m_QmKugouHookEnable, "Enable Kugou Music lyrics", "Enable Kugou Music lyrics", L"KuGou.exe", EQmMusicSource::KUGOU, "KuGou"},
		{&g_Config.m_QmQQMusicHookEnable, "Enable QQ Music lyrics", "Enable QQ Music lyrics", L"QQMusic.exe", EQmMusicSource::QQMUSIC, "QQMusic"},
		{&g_Config.m_QmLxMusicEnable, "Enable LX Music lyrics", "Enable LX Music lyrics", L"lx-music-desktop.exe", EQmMusicSource::LX_MUSIC, "lx-music-desktop"},
	};
	if(pCount != nullptr)
		*pCount = sizeof(aEntries) / sizeof(aEntries[0]);
	return aEntries;
}

inline EQmMusicSource QmManualMusicSource()
{
	size_t Count;
	const auto *pHooks = QmMusicHookRegistry(&Count);
	for(size_t i = 0; i < Count; ++i)
		if(*pHooks[i].m_pEnableConfig)
			return pHooks[i].m_Source;
	return EQmMusicSource::NONE;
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
	if(Matches("toside.music.desktop") || Matches("lx-music"))
		return EQmMusicSource::LX_MUSIC;
	if(Matches("NeteaseMusic"))
		return EQmMusicSource::NETEASE;
	return EQmMusicSource::NONE;
}

class CQmMusicSourceSelection
{
	// 自动跟随只改变运行时来源，关闭跟随后立即恢复原来的手选项。
	EQmMusicSource m_Followed = EQmMusicSource::NONE;

public:
	void Reset() { m_Followed = EQmMusicSource::NONE; }

	// 返回是否已识别正在播放的会话，命中时无需再采样进程。
	bool Update(const char *pPlayingAppId, uint64_t RunningMask)
	{
		const auto Playing = QmPlayingMusicSource(pPlayingAppId);
		if(Playing != EQmMusicSource::NONE)
		{
			m_Followed = Playing;
			return true;
		}
		if(RunningMask == 0 || (RunningMask & (RunningMask - 1)) != 0)
			return false;
		size_t Count;
		const auto *pHooks = QmMusicHookRegistry(&Count);
		for(size_t i = 0; i < Count && i < 64; ++i)
			if(RunningMask == (uint64_t(1) << i))
				m_Followed = pHooks[i].m_Source;
		return false;
	}

	EQmMusicSource Active(bool Enabled, bool Follow, EQmMusicSource Manual) const
	{
		if(!Enabled)
			return EQmMusicSource::NONE;
		return Follow && m_Followed != EQmMusicSource::NONE ? m_Followed : Manual;
	}
};

#endif
