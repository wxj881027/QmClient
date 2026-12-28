#ifndef GAME_CLIENT_COMPONENTS_MAP_SOUND_DECODE_JOB_H
#define GAME_CLIENT_COMPONENTS_MAP_SOUND_DECODE_JOB_H

#include <base/log.h>
#include <base/str.h>
#include <base/time.h>

#include <engine/shared/datafile.h>
#include <engine/shared/jobs.h>
#include <engine/sound.h>
#include <engine/storage.h>

#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// 只持有地图路径、条目副本和解码结果。切图取消不必等待工作线程或追踪旧混音槽。
class CQmMapSoundDecodeJob final : public IJob
{
public:
	struct SInput
	{
		int m_SoundIndex = -1;
		int m_NameIndex = -1;
		int m_DataIndex = -1;
		bool m_External = false;
	};

private:
	ISound *m_pSound;
	IStorage *m_pStorage;
	std::string m_MapPath;
	std::vector<SInput> m_vInputs;
	std::vector<ISound::CDecodedSample> m_vSamples;
	bool m_InlineComplete = false;
	bool m_Success = false;
	int64_t m_StartNs = time_get_nanoseconds().count();
	int64_t m_EndNs = 0;

	// 仅回放首帧需要在加载画面的剩余预算内等待。联网路径完全异步。
	struct SDemoWait
	{
		std::mutex m_Mutex;
		std::condition_variable m_Condition;
		bool m_Returning = false;
	};
	std::optional<SDemoWait> m_DemoWait;

	void Decode()
	{
		CDataFileReader Map;
		if(State() == STATE_ABORTED)
			return;
		if(!Map.Open(m_pStorage, m_MapPath.c_str(), IStorage::TYPE_ALL_OR_ABSOLUTE))
		{
			log_error("mapsounds", "Could not reopen map for sound decoding: '%s'.", m_MapPath.c_str());
			return;
		}
		// 地图最多含 64 个声音条目。成功项直接复用 PCM，失败项不遮蔽之后的重试。
		std::vector<std::string> vPaths(m_vInputs.size());
		for(size_t i = 0; i < m_vInputs.size() && State() != STATE_ABORTED; ++i)
		{
			const SInput &Input = m_vInputs[i];
			try
			{
				if(Input.m_External)
				{
					const char *pName = Map.GetDataString(Input.m_NameIndex);
					if(!pName || !pName[0] || str_length(pName) > static_cast<int>(IO_MAX_PATH_LENGTH - sizeof("mapres/.opus")))
						continue;
					vPaths[i] = std::string("mapres/") + pName + ".opus";
				}
				for(size_t j = 0; j < i; ++j)
				{
					const auto &Other = m_vInputs[j];
					if(Input.m_External == Other.m_External && m_vSamples[j].IsLoaded() &&
						(Input.m_External ? vPaths[i] == vPaths[j] : Input.m_DataIndex == Other.m_DataIndex))
					{
						m_vSamples[i] = m_vSamples[j];
						break;
					}
				}
				if(m_vSamples[i].IsLoaded() || State() == STATE_ABORTED)
					continue;
				if(Input.m_External)
				{
					void *pData = nullptr;
					unsigned Size = 0;
					const bool Read = m_pStorage->ReadFile(vPaths[i].c_str(), IStorage::TYPE_ALL, &pData, &Size);
					const std::unique_ptr<void, decltype(&free)> File(pData, &free);
					if(Read && State() != STATE_ABORTED)
						m_vSamples[i] = m_pSound->PrepareOpusSample(pData, Size, vPaths[i].c_str(), this);
					else if(!Read)
						log_error("mapsounds", "Failed to open file. Filename='%s'", vPaths[i].c_str());
				}
				else
				{
					const char *pName = Map.GetDataString(Input.m_NameIndex);
					if(Map.GetDataSize(Input.m_DataIndex) <= 0 || State() == STATE_ABORTED)
						continue;
					const auto Unload = [&](CDataFileReader *pMap) { pMap->UnloadData(Input.m_DataIndex); };
					const std::unique_ptr<CDataFileReader, decltype(Unload)> Guard(&Map, Unload);
					const auto *pData = Map.GetData(Input.m_DataIndex);
					const int Size = Map.GetDataSize(Input.m_DataIndex);
					if(pData && Size > 0 && State() != STATE_ABORTED)
						m_vSamples[i] = m_pSound->PrepareOpusSample(pData, Size, pName ? pName : "(error)", this);
				}
			}
			catch(...)
			{
				m_vSamples[i] = {};
			}
		}
	}

	void Run() override
	{
		try
		{
			Decode();
			m_Success = State() != STATE_ABORTED;
		}
		catch(...)
		{
			m_Success = false;
		}
		m_EndNs = time_get_nanoseconds().count();
		if(m_DemoWait)
		{
			const std::lock_guard Lock(m_DemoWait->m_Mutex);
			m_DemoWait->m_Returning = true;
			m_DemoWait->m_Condition.notify_one();
		}
	}

public:
	CQmMapSoundDecodeJob(ISound *pSound, IStorage *pStorage, const char *pMapPath, std::vector<SInput> &&vInputs, bool Demo) :
		IJob(EPriority::INTERACTIVE),
		m_pSound(pSound),
		m_pStorage(pStorage),
		m_MapPath(pMapPath),
		m_vInputs(std::move(vInputs)),
		m_vSamples(m_vInputs.size())
	{
		if(Demo)
			m_DemoWait.emplace();
		Abortable(true);
	}

	void DecodeInline()
	{
		Run();
		m_InlineComplete = true;
	}

	// 仅用于任务池明确拒收的情况。原作业可能已发布 ABORTED 和 Finished，不能复位或再写入它的结果。
	std::shared_ptr<CQmMapSoundDecodeJob> DecodeRejectedInline() const
	{
		auto pRetry = std::make_shared<CQmMapSoundDecodeJob>(m_pSound, m_pStorage, m_MapPath.c_str(), std::vector<SInput>(m_vInputs), false);
		pRetry->m_StartNs = m_StartNs;
		pRetry->DecodeInline();
		return pRetry;
	}

	void WaitForDemoFrame(std::chrono::steady_clock::time_point Deadline)
	{
		if(!m_DemoWait || Ready())
			return;
		std::unique_lock Lock(m_DemoWait->m_Mutex);
		m_DemoWait->m_Condition.wait_until(Lock, Deadline, [&] { return m_DemoWait->m_Returning; });
	}

	bool Ready() const { return m_InlineComplete || Finished(); }
	bool Successful() const { return Ready() && (m_InlineComplete ? State() != STATE_ABORTED : State() == STATE_DONE) && m_Success; }
	size_t Count() const { return m_vInputs.size(); }
	double ElapsedMs() const { return ((Ready() && m_EndNs ? m_EndNs : time_get_nanoseconds().count()) - m_StartNs) / 1000000.0; }

	bool Publish(std::span<int> aSounds) const
	{
		if(!Successful())
			return false;
		bool Complete = true;
		for(size_t i = 0; i < m_vInputs.size(); ++i)
		{
			const int Index = m_vInputs[i].m_SoundIndex;
			if(Index < 0 || static_cast<size_t>(Index) >= aSounds.size() || aSounds[Index] != -1 || !m_vSamples[i].IsLoaded())
			{
				Complete = false;
				continue;
			}
			aSounds[Index] = m_pSound->RegisterSample(m_vSamples[i]);
			Complete &= aSounds[Index] >= 0;
		}
		return Complete;
	}
};

#endif
