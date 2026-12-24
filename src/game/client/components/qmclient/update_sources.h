#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_UPDATE_SOURCES_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_UPDATE_SOURCES_H

#include <algorithm>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace qm_update
{
	enum EResource : unsigned
	{
		RELEASE = 1,
		RAW = 2,
		API = 4,
	};

	// 下载源策略：0 自动（官方优先，失败回退镜像），1 仅官方 GitHub，2 仅批准镜像。
	enum ESourceMode
	{
		SOURCE_MODE_AUTO = 0,
		SOURCE_MODE_OFFICIAL = 1,
		SOURCE_MODE_MIRROR = 2,
	};

	struct CSource
	{
		std::string m_Prefix;
		std::string m_Group;
		int m_Priority;
		unsigned m_Resources;
		bool m_Enabled = true;
		// 远程目录中形如 github.com 的路径前缀；为空时沿用 m_Prefix + 官方 URL。
		std::string m_PathPrefix;
	};

	// 统一把官方 GitHub URL 映射到镜像 URL；禁止把非 GitHub Release 路径拼进镜像。
	inline std::string SourceUrl(const CSource &Source, const std::string &OfficialUrl)
	{
		if(Source.m_PathPrefix.empty())
			return Source.m_Prefix + OfficialUrl;
		constexpr char OFFICIAL_PREFIX[] = "https://github.com/";
		constexpr size_t OFFICIAL_PREFIX_LENGTH = sizeof(OFFICIAL_PREFIX) - 1;
		if(OfficialUrl.compare(0, OFFICIAL_PREFIX_LENGTH, OFFICIAL_PREFIX) != 0)
			return {};
		return Source.m_Prefix + Source.m_PathPrefix + "/" + OfficialUrl.substr(OFFICIAL_PREFIX_LENGTH);
	}

	// 内置保底服务；运行期会合并远程镜像目录，但不能移除这些保底源。
	inline std::vector<CSource> BuiltinSources()
	{
		return {
			{"https://gh-proxy.com/", "gh-proxy", 10, RELEASE | RAW | API},
			{"https://gh-proxy.org/", "gh-proxy", 20, RELEASE | RAW | API},
			// TLS 验证未通过，未批准任何能力；重新验证后才可启用。
			{"https://cdn.gh-proxy.org/", "gh-proxy", 30, 0, false},
			// 截至 2026-12-24 已标记离线且 DNS 无法解析；保留条目但禁用，避免每次探测白等。
			{"https://ghfast.top/", "ghproxy", 40, RELEASE | RAW, false},
			{"https://ghproxy.net/", "ghproxy", 50, RELEASE | RAW},
		};
	}

	inline constexpr const char *MANUAL_DOWNLOAD_URL = "https://github.com/wxj881027/QmClient/releases";
	inline constexpr const char *MIRROR_CATALOG_URL = "https://git.hiwiki.org/data/mirror-speeds.json";

	inline bool IsOfficialUrl(const std::string &Url, EResource Resource)
	{
		const std::string Prefix = Resource == API ? "https://api.github.com/repos/wxj881027/QmClient/releases" :
					   Resource == RAW ? "https://raw.githubusercontent.com/wxj881027/QmClient/" :
							     "https://github.com/wxj881027/QmClient/releases/download/";
		if(Url.compare(0, Prefix.size(), Prefix) != 0 || Url.find_first_of("\\\r\n\t #") != std::string::npos)
			return false;
		if(Resource == API && Url.size() > Prefix.size() && Url[Prefix.size()] != '/' && Url[Prefix.size()] != '?')
			return false;
		// URL 必须来自官方地址，不能把镜像 URL 再嵌套到另一代理。
		return Url.find("://", Prefix.size()) == std::string::npos && Url.find('@') == std::string::npos;
	}

	inline bool URLIsMirrorCatalog(const std::string &Url)
	{
		return Url == MIRROR_CATALOG_URL;
	}

	inline bool UpdateUsesSystemProxy(const std::string &Url)
	{
		return URLIsMirrorCatalog(Url) || IsOfficialUrl(Url, API) || IsOfficialUrl(Url, RELEASE) || IsOfficialUrl(Url, RAW);
	}

	class CSourceRegistry
	{
		std::vector<CSource> m_vBaseSources;
		std::vector<CSource> m_vSources;
		std::unordered_map<std::string, double> m_DegradedUntil;
		std::string m_Recent;
		int m_Mode = SOURCE_MODE_AUTO;

	public:
		explicit CSourceRegistry(std::vector<CSource> vSources = BuiltinSources()) :
			m_vBaseSources(vSources), m_vSources(std::move(vSources)) {}

		// 远程目录只扩展镜像候选池；内置保底源和调用方自定义源始终保留。
		void SetRemoteSources(std::vector<CSource> vSources)
		{
			auto vMerged = m_vBaseSources;
			for(auto &Source : vSources)
			{
				if(Source.m_Prefix.empty() || Source.m_Group.empty())
					continue;
				const bool Exists = std::any_of(vMerged.begin(), vMerged.end(), [&](const CSource &Existing) {
					return Existing.m_Prefix == Source.m_Prefix && Existing.m_PathPrefix == Source.m_PathPrefix;
				});
				if(!Exists)
					vMerged.push_back(std::move(Source));
			}
			m_vSources = std::move(vMerged);
		}

		void SetRecent(const std::string &Prefix) { m_Recent = Prefix; }
		const std::string &Recent() const { return m_Recent; }
		void SetMode(int Mode) { m_Mode = std::clamp(Mode, static_cast<int>(SOURCE_MODE_AUTO), static_cast<int>(SOURCE_MODE_MIRROR)); }
		int Mode() const { return m_Mode; }

		std::vector<CSource> Candidates(const std::string &OfficialUrl, EResource Resource, double Now) const
		{
			if(!IsOfficialUrl(OfficialUrl, Resource))
				return {};
			auto vSorted = m_vSources;
			std::stable_sort(vSorted.begin(), vSorted.end(), [&](const CSource &Left, const CSource &Right) {
				if((Left.m_Prefix == m_Recent) != (Right.m_Prefix == m_Recent))
					return Left.m_Prefix == m_Recent;
				return Left.m_Priority < Right.m_Priority;
			});
			std::unordered_set<std::string> Groups;
			std::unordered_set<std::string> Urls;
			std::vector<CSource> vResult;
			// 检测先使用系统代理或直连访问官方，失败后才换镜像；限流仍遵守冷却。
			const auto OfficialDegraded = m_DegradedUntil.find("github");
			if(m_Mode != SOURCE_MODE_MIRROR && (OfficialDegraded == m_DegradedUntil.end() || Now >= OfficialDegraded->second))
				vResult.push_back({"", "github", 0, RELEASE | RAW | API});
			if(m_Mode != SOURCE_MODE_OFFICIAL)
				for(const auto &Source : vSorted)
				{
					const auto Degraded = m_DegradedUntil.find(Source.m_Group);
					const std::string CandidateUrl = SourceUrl(Source, OfficialUrl);
					if(!Source.m_Enabled || !(Source.m_Resources & Resource) || Source.m_Prefix.empty() || Source.m_Group.empty() || CandidateUrl.empty() ||
						(Degraded != m_DegradedUntil.end() && Now < Degraded->second) ||
						Groups.count(Source.m_Group) || Urls.count(CandidateUrl))
						continue;
					Groups.insert(Source.m_Group);
					Urls.insert(CandidateUrl);
					vResult.push_back(Source);
				}
			return vResult;
		}

		void Failed(const CSource &Source, double Now, double RetryAfter = 0)
		{
			if(Source.m_Group == "github" && RetryAfter <= 0)
				return;
			m_DegradedUntil[Source.m_Group] = std::max(m_DegradedUntil[Source.m_Group], Now + std::max(300.0, RetryAfter));
		}
		void Succeeded(const CSource &Source)
		{
			m_Recent = Source.m_Prefix;
			m_DegradedUntil.erase(Source.m_Group);
		}
	};

	// 每个操作固定候选快照，每组至多一次；取消与耗尽后不再切换。
	class CSourceAttempt
	{
		std::vector<CSource> m_vSources;
		size_t m_Index = 0;
		bool m_Cancelled = false;

	public:
		void Begin(std::vector<CSource> vSources)
		{
			m_vSources = std::move(vSources);
			m_Index = 0;
			m_Cancelled = false;
		}
		const CSource *Current() const
		{
			return !m_Cancelled && m_Index < m_vSources.size() ? &m_vSources[m_Index] : nullptr;
		}
		bool Next()
		{
			if(Current())
				++m_Index;
			return Current() != nullptr;
		}
		void Cancel() { m_Cancelled = true; }
		bool HasNext() const { return Current() && m_Index + 1 < m_vSources.size(); }
		const CSource *NextCandidate() const { return HasNext() ? &m_vSources[m_Index + 1] : nullptr; }
	};

	// 显示用下载速率：排除分段/换源后的字节回退，并按时间间隔平滑瞬时抖动。
	class CDownloadSpeedTracker
	{
		double m_LastTime = 0;
		double m_LastBytes = 0;
		double m_Speed = 0;
		bool m_Started = false;

	public:
		static constexpr double MIN_INTERVAL = 0.25;
		void Reset()
		{
			m_Started = false;
			m_LastTime = 0;
			m_LastBytes = 0;
			m_Speed = 0;
		}
		void Update(double Now, double Bytes)
		{
			if(!m_Started || Now < m_LastTime || Bytes < m_LastBytes)
			{
				m_Started = true;
				m_LastTime = Now;
				m_LastBytes = Bytes;
				m_Speed = 0;
				return;
			}
			const double Interval = Now - m_LastTime;
			if(Interval < MIN_INTERVAL)
				return;
			const double Instant = std::max(0.0, Bytes - m_LastBytes) / Interval;
			m_Speed = m_Speed > 0 ? m_Speed * 0.6 + Instant * 0.4 : Instant;
			m_LastTime = Now;
			m_LastBytes = Bytes;
		}
		double Speed() const { return m_Speed; }
	};

	inline void FormatDownloadSpeed(double BytesPerSecond, char *pBuffer, size_t Size)
	{
		if(BytesPerSecond >= 1000000.0)
			std::snprintf(pBuffer, Size, "%.2f MB/s", BytesPerSecond / 1000000.0);
		else if(BytesPerSecond >= 1000.0)
			std::snprintf(pBuffer, Size, "%.1f KB/s", BytesPerSecond / 1000.0);
		else if(BytesPerSecond >= 10.0)
			std::snprintf(pBuffer, Size, "%.2f KB/s", BytesPerSecond / 1000.0);
		else
			std::snprintf(pBuffer, Size, "0 KB/s");
	}

	// 只有还有备用源时才切换持续低速的大包；完整窗口消除瞬时停顿与每帧噪声。
	class CDownloadSpeedMonitor
	{
		double m_WindowStart = 0;
		double m_WindowBytes = 0;
		double m_LastObservedBytes = 0;

	public:
		static constexpr double WINDOW_SECONDS = 5;
		static constexpr double MIN_BYTES_PER_SECOND = 100 * 1024;
		void Begin(double Now)
		{
			m_WindowStart = Now;
			m_WindowBytes = 0;
			m_LastObservedBytes = 0;
		}
		bool ShouldSwitch(double Now, double Bytes, double Total, double AlternativeSpeed, bool Official = false)
		{
			// 与上一观察值比较，窗口内的分段回退也必须重新等待完整窗口。
			const bool ProgressRegressed = Bytes < m_LastObservedBytes;
			m_LastObservedBytes = Bytes;
			if(ProgressRegressed)
			{
				m_WindowStart = Now;
				m_WindowBytes = Bytes;
				return false;
			}
			if(Now - m_WindowStart < WINDOW_SECONDS)
				return false;
			const double Rate = (Bytes - m_WindowBytes) / (Now - m_WindowStart);
			m_WindowStart = Now;
			m_WindowBytes = Bytes;
			// 接近完成时保留当前包，避免为最后一小段重新下载整个文件。
			return (Official || AlternativeSpeed > Rate * 2) && AlternativeSpeed > 0 && Rate < MIN_BYTES_PER_SECOND && (Total <= 0 || Total - Bytes > 256 * 1024);
		}
	};

	// 使用传输字节变化监控首字节和无进展时间，不给正常大包设置总超时。
	class CProgressDeadline
	{
		double m_LastProgress = 0;
		double m_Bytes = 0;
		bool m_Active = false;

	public:
		void Begin(double Now)
		{
			m_Active = true;
			m_LastProgress = Now;
			m_Bytes = 0;
		}
		void Reset()
		{
			m_Active = false;
			m_Bytes = 0;
		}
		// 排队中的请求不启动计时；首次真正传输时才从当前时刻起算。
		bool Expired(double Now, double Bytes, double FirstByteSeconds = 10, double IdleSeconds = 20)
		{
			if(!m_Active)
			{
				Begin(Now);
				m_Bytes = Bytes;
				return false;
			}
			if(Bytes > m_Bytes)
			{
				m_Bytes = Bytes;
				m_LastProgress = Now;
			}
			return Now - m_LastProgress >= (m_Bytes == 0 ? FirstByteSeconds : IdleSeconds);
		}
	};
}
#endif
