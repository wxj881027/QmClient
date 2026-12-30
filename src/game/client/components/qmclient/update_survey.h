#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_UPDATE_SURVEY_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_UPDATE_SURVEY_H

#include "update_request.h"

#include <base/mem.h>

namespace qm_update
{
	// 先探测签名附件延迟，再只对最早响应的少量候选采样下载速度；
	// 活动请求最多 4 路，避免远程镜像目录同时打满公共镜像。
	// 探测成功不构成真实性保证，安装前仍须完整签名、大小和哈希验证。
	class CSourceSurvey
	{
	public:
		static constexpr size_t SAMPLE_BYTES = 256 * 1024;
		static constexpr size_t MAX_ACTIVE_PROBES = 4;
		static constexpr size_t MAX_SAMPLE_PROBES = 3;
		using TSampleFactory = std::function<std::shared_ptr<IHttpRequest>(const std::string &, bool)>;

	private:
		struct CProbe
		{
			CSource m_Source;
			std::shared_ptr<IHttpRequest> m_pRequest;
			double m_Start = 0;
			double m_Latency = 0;
			bool m_Started = false;
			bool m_Finished = false;
			bool m_Reachable = false;
			bool m_DirectRetried = false;
			bool m_Sampling = false;
			double m_Speed = 0;
		};
		std::vector<CProbe> m_vProbes;
		CUpdateRequest::TFactory m_DirectOfficialFactory;
		CUpdateRequest::TFactory m_Factory;
		bool m_Running = false;
		bool m_LocalError = false;
		size_t m_SampleCount = 0;
		std::string m_SignatureUrl;
		std::string m_PackageUrl;
		TSampleFactory m_SampleFactory;

		void FailLocally() noexcept
		{
			m_LocalError = true;
			Cancel();
		}

		bool StartPending(double Now)
		{
			size_t Active = 0;
			for(const auto &Probe : m_vProbes)
				if(Probe.m_Started && !Probe.m_Finished)
					++Active;
			if(m_SampleCount >= MAX_SAMPLE_PROBES)
			{
				for(auto &Probe : m_vProbes)
				{
					if(!Probe.m_Started)
						Probe.m_Finished = true;
				}
				return true;
			}
			for(auto &Probe : m_vProbes)
			{
				if(Active >= MAX_ACTIVE_PROBES)
					break;
				if(Probe.m_Started || Probe.m_Finished)
					continue;
				const std::string Url = SourceUrl(Probe.m_Source, m_SignatureUrl);
				if(Url.empty())
				{
					Probe.m_Started = true;
					Probe.m_Finished = true;
					continue;
				}
				Probe.m_Started = true;
				Probe.m_Start = Now;
				Probe.m_pRequest = m_Factory(Url);
				if(!Probe.m_pRequest)
				{
					FailLocally();
					return false;
				}
				++Active;
			}
			return true;
		}

		bool StartSample(CProbe &Probe, double Now)
		{
			if(!m_SampleFactory || m_SampleCount >= MAX_SAMPLE_PROBES)
				return false;
			const std::string Url = SourceUrl(Probe.m_Source, m_PackageUrl);
			if(Url.empty())
				return false;
			Probe.m_Sampling = true;
			Probe.m_Reachable = false;
			Probe.m_Finished = false;
			Probe.m_Start = Now;
			Probe.m_pRequest = m_SampleFactory(Url, Probe.m_DirectRetried);
			++m_SampleCount;
			return true;
		}

		void StartSamples(double Now)
		{
			if(!m_SampleFactory)
			{
				for(auto &Probe : m_vProbes)
					if(Probe.m_Started && !Probe.m_Finished && Probe.m_Reachable && !Probe.m_Sampling)
						Probe.m_Finished = true;
				return;
			}
			std::vector<CProbe *> vpReady;
			for(auto &Probe : m_vProbes)
			{
				if(Probe.m_Finished || Probe.m_Sampling || !Probe.m_Reachable)
					continue;
				if(Probe.m_Started)
					vpReady.push_back(&Probe);
			}
			std::stable_sort(vpReady.begin(), vpReady.end(), [](const CProbe *pLeft, const CProbe *pRight) {
				return pLeft->m_Latency < pRight->m_Latency;
			});
			for(auto *pProbe : vpReady)
			{
				if(m_SampleCount >= MAX_SAMPLE_PROBES || !StartSample(*pProbe, Now))
				{
					pProbe->m_Finished = true;
					pProbe->m_Reachable = false;
					continue;
				}
				if(!pProbe->m_pRequest)
				{
					FailLocally();
					return;
				}
			}
		}

		bool ValidSample(const unsigned char *pBytes, size_t Size) const
		{
			if(!pBytes || Size < 6)
				return false;
			if(m_PackageUrl.ends_with(".7z"))
				return mem_comp(pBytes, "7z\xBC\xAF\x27\x1C", 6) == 0;
			if(m_PackageUrl.ends_with(".zip"))
				return mem_comp(pBytes, "PK\x03\x04", 4) == 0;
			return m_PackageUrl.ends_with(".exe") && pBytes[0] == 'M' && pBytes[1] == 'Z';
		}

	public:
		~CSourceSurvey() { Cancel(); }
		void Begin(std::vector<CSource> vSources, const std::string &OfficialSignatureUrl, double Now, const CUpdateRequest::TFactory &Factory, CUpdateRequest::TFactory DirectOfficialFactory = {}, const std::string &PackageUrl = {}, TSampleFactory SampleFactory = {})
		try
		{
			Cancel();
			m_LocalError = false;
			m_SampleCount = 0;
			m_DirectOfficialFactory = std::move(DirectOfficialFactory);
			m_Factory = Factory;
			m_SignatureUrl = OfficialSignatureUrl;
			m_PackageUrl = PackageUrl;
			m_SampleFactory = std::move(SampleFactory);
			// 所有追踪记录先准备完成，HTTP 启动后不再分配记录或复制来源。
			m_vProbes.reserve(vSources.size());
			for(auto &Source : vSources)
				m_vProbes.push_back({std::move(Source), nullptr, 0});
			m_Running = !m_vProbes.empty();
			if(m_Running)
				StartPending(Now);
		}
		catch(...)
		{
			FailLocally();
		}
		bool Poll(CSourceRegistry &Sources, double Now)
		try
		{
			if(!m_Running)
				return true;
			if(!StartPending(Now))
				return true;
			for(auto &Probe : m_vProbes)
			{
				if(!Probe.m_Started || Probe.m_Finished)
					continue;
				if(Probe.m_pRequest && !Probe.m_pRequest->Done())
				{
					if(Now - Probe.m_Start >= (Probe.m_Sampling ? 8 : 10))
						Probe.m_pRequest->Abort();
					continue;
				}
				if(Probe.m_Sampling)
				{
					Probe.m_Finished = true;
					Probe.m_Latency = Now - Probe.m_Start;
					if(Probe.m_pRequest && Probe.m_pRequest->State() == EHttpState::DONE && Probe.m_pRequest->CompletedStatusCode() == 200)
					{
						unsigned char *pBytes = nullptr;
						size_t Size = 0;
						Probe.m_pRequest->ResultResponseSample(&pBytes, &Size);
						Probe.m_Reachable = ValidSample(pBytes, Size);
						Probe.m_Speed = Size / std::max(0.001, Probe.m_Latency);
					}
					if(Probe.m_Reachable)
						continue;
				}
				else if(Probe.m_pRequest && Probe.m_pRequest->State() == EHttpState::DONE && Probe.m_pRequest->StatusCode() == 200)
				{
					unsigned char *pBytes = nullptr;
					size_t Size = 0;
					Probe.m_pRequest->Result(&pBytes, &Size);
					// 签名附件只做轻量响应与延迟筛选，下载速度采样由 StartSamples 限流。
					Probe.m_Reachable = Size == 64;
					if(Probe.m_Reachable)
					{
						Probe.m_Latency = Now - Probe.m_Start;
						continue;
					}
				}
				if(!Probe.m_Reachable)
				{
					const std::shared_ptr<IHttpRequest> apRequests[] = {Probe.m_pRequest};
					if(m_DirectOfficialFactory && CanRetryOfficialDirect(&Probe.m_Source, Probe.m_DirectRetried, apRequests))
					{
						const std::string Url = Probe.m_pRequest->Url();
						Probe.m_DirectRetried = true;
						Probe.m_Finished = false;
						Probe.m_Start = Now;
						Probe.m_pRequest = Probe.m_Sampling ? m_SampleFactory(Url, true) : m_DirectOfficialFactory(Url);
						if(!Probe.m_pRequest)
						{
							FailLocally();
							return true;
						}
						continue;
					}
					Probe.m_Finished = true;
					Sources.Failed(Probe.m_Source, Now, SourceRetryDelay(Probe.m_pRequest.get()));
				}
			}
			StartSamples(Now);
			if(m_LocalError)
				return true;
			if(m_SampleCount >= MAX_SAMPLE_PROBES)
			{
				for(auto &Probe : m_vProbes)
				{
					if(Probe.m_Sampling || Probe.m_Finished)
						continue;
					try
					{
						if(Probe.m_pRequest && !Probe.m_pRequest->Done() && !Probe.m_pRequest->IsAbortRequested())
							Probe.m_pRequest->Abort();
					}
					catch(...)
					{
						// 已足够采样时取消剩余轻量探测；取消失败不阻断已有候选。
					}
					Probe.m_Finished = true;
					Probe.m_Reachable = false;
				}
			}
			bool Complete = true;
			for(const auto &Probe : m_vProbes)
			{
				if(Probe.m_Finished)
					continue;
				Complete = false;
				break;
			}
			if(Complete)
				m_Running = false;
			return !m_Running;
		}
		catch(...)
		{
			FailLocally();
			return true;
		}
		std::vector<CSource> Candidates() const
		{
			if(m_Running)
				return {};
			auto vProbes = m_vProbes;
			double BestMirrorSpeed = 0;
			for(const auto &Probe : vProbes)
				if(Probe.m_Reachable && !Probe.m_Source.m_Prefix.empty())
					BestMirrorSpeed = std::max(BestMirrorSpeed, Probe.m_Speed);
			std::stable_sort(vProbes.begin(), vProbes.end(), [BestMirrorSpeed](const CProbe &Left, const CProbe &Right) {
				// 官方低于 100 KiB/s 时优先可达镜像，其余情况仍优先官方。
				if(Left.m_Source.m_Prefix.empty() != Right.m_Source.m_Prefix.empty())
				{
					const auto &Official = Left.m_Source.m_Prefix.empty() ? Left : Right;
					const bool PreferOfficial = Official.m_Speed >= CDownloadSpeedMonitor::MIN_BYTES_PER_SECOND || BestMirrorSpeed <= 0;
					return PreferOfficial ? Left.m_Source.m_Prefix.empty() : !Left.m_Source.m_Prefix.empty();
				}
				if(Left.m_Speed != Right.m_Speed)
					return Left.m_Speed > Right.m_Speed;
				return Left.m_Latency < Right.m_Latency;
			});
			std::vector<CSource> Result;
			for(const auto &Probe : vProbes)
				if(Probe.m_Reachable)
					Result.push_back(Probe.m_Source);
			return Result;
		}
		// PAC/系统代理的解析预算独立计算，移交 HTTP 后才计传输超时。
		void BeginTransfer(const std::shared_ptr<IHttpRequest> &Request, double Now)
		{
			for(auto &Probe : m_vProbes)
				if(Probe.m_pRequest == Request && !Probe.m_Finished)
					Probe.m_Start = Now;
		}
		bool Running() const { return m_Running; }
		bool LocalError() const { return m_LocalError; }
		double Speed(const CSource *pSource) const
		{
			if(pSource)
				for(const auto &Probe : m_vProbes)
					if(Probe.m_Source.m_Prefix == pSource->m_Prefix)
						return Probe.m_Speed;
			return 0;
		}
		bool Direct(const CSource &Source) const
		{
			for(const auto &Probe : m_vProbes)
				if(Probe.m_Source.m_Prefix == Source.m_Prefix)
					return Probe.m_DirectRetried;
			return false;
		}
		void Cancel() noexcept
		{
			m_Running = false;
			for(auto &Probe : m_vProbes)
			{
				try
				{
					if(Probe.m_pRequest && !Probe.m_pRequest->Done() && !Probe.m_pRequest->IsAbortRequested())
						Probe.m_pRequest->Abort();
				}
				catch(...)
				{
					// 单个外部取消失败不阻止其余探测解除引用，析构不传播异常。
				}
			}
			m_vProbes.clear();
			m_DirectOfficialFactory = {};
			m_Factory = {};
			m_SignatureUrl.clear();
			m_SampleFactory = {};
			m_PackageUrl.clear();
		}
	};
}
#endif
