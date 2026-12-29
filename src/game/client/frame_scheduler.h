/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_FRAME_SCHEDULER_H
#define GAME_CLIENT_FRAME_SCHEDULER_H

#include <engine/client/gpu_upload_limiter.h>
#include <engine/kernel.h>

#include <game/client/components/settings_resource_jobs.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>

enum class EFrameSchedulerConsumer : int
{
	SettingsText = 0,
	IngameText = 1,
	Assets = 2,
	DemoBrowser = 3,
	IngameServerInfo = 4,
	SettingsTee = 5,
	Count
};

constexpr size_t FRAME_SCHEDULER_CONSUMER_COUNT = static_cast<size_t>(EFrameSchedulerConsumer::Count);

// 同一帧里菜单预热、快照文字和延迟队列可以多次询问额度。
// 每次根据最新上限扣除已经完成的工作，压力消退也不会丢失本帧用量。
class CFrameTextWork
{
	int m_Built = 0;
	int m_LaidOut = 0;
	int m_Containers = 0;
	int m_Paragraphs = 0;

public:
	void Apply(const SSettingsAdaptiveBudgetOutput &Output, bool Visible)
	{
		m_Containers = std::max(Visible ? 1 : 0, Output.m_TextContainerTokens);
		m_Paragraphs = std::max(0, Output.m_ParagraphLayoutTokens);
	}

	bool CanBuild() const { return m_Built < m_Containers; }
	bool TakeContainer()
	{
		if(!CanBuild())
			return false;
		++m_Built;
		return true;
	}

	int Paragraphs() const { return std::max(0, m_Paragraphs - m_LaidOut); }
	bool TakeParagraph()
	{
		if(!Paragraphs())
			return false;
		++m_LaidOut;
		return true;
	}
};

class IFrameScheduler : public IInterface
{
	MACRO_INTERFACE("frame_scheduler")
	CGpuUploadLimiter m_Uploads;
	SSettingsWarmupFrameBudget m_Settings;
	int m_SettingsUploadLimit = m_Settings.m_MaxGpuUploads;
	CFrameTextWork m_MenuText;
	CFrameTextWork m_IngameText;
	bool m_Configured = false;

protected:
	void StartResources()
	{
		m_Uploads.OnFrameStart();
		m_Settings = {};
		m_SettingsUploadLimit = m_Settings.m_MaxGpuUploads;
		m_MenuText = {};
		m_IngameText = {};
		m_Configured = false;
	}
	void ClearResources()
	{
		m_Uploads = {};
		StartResources();
	}

public:
	class CFrame
	{
		IFrameScheduler &m_Scheduler;

	public:
		CFrame(IFrameScheduler &Scheduler, uint64_t FrameId) :
			m_Scheduler(Scheduler)
		{
			m_Scheduler.BeginFrame(FrameId);
		}
		CFrame(const CFrame &) = delete;
		CFrame &operator=(const CFrame &) = delete;
		~CFrame() { m_Scheduler.EndFrame(); }
	};

	// 动态皮肤窗口在组件更新前才能确定。在此前已开始的上传保留计数。
	void ConfigureResources(bool TeeActive, bool AssetsActive, int TeeLimit, int TeeBudget, const SSettingsResourceFrameContext &Context);
	// 卡片可在知道可见列表后申请更大的窗口。重复布局只能增加差额。
	void ExpandSettingsUploadLimit(int Limit)
	{
		Limit = std::min(m_Uploads.MaxUploadsPerFrame(), Limit);
		if(Limit > m_SettingsUploadLimit)
		{
			m_Settings.m_MaxGpuUploads += Limit - m_SettingsUploadLimit;
			m_SettingsUploadLimit = Limit;
		}
	}
	CGpuUploadLimiter &Uploads() { return m_Uploads; }
	SSettingsWarmupFrameBudget &Settings() { return m_Settings; }
	CFrameTextWork &Text(bool Ingame) { return Ingame ? m_IngameText : m_MenuText; }

	virtual SSettingsAdaptiveBudgetOutput ComputeBudget(
		EFrameSchedulerConsumer Consumer,
		const SSettingsAdaptiveBudgetInput &Input) = 0;
	virtual void Reset() = 0;
	virtual const SSettingsAdaptiveBudgetState &State(EFrameSchedulerConsumer Consumer) const = 0;
	virtual const SSettingsAdaptiveBudgetOutput &LastOutput(EFrameSchedulerConsumer Consumer) const = 0;
	// 每轮主循环从采集输入前开始，包含快照、组件更新和任意数量的视图。
	// 即使没有提交画面，离开作用域时仍归还本轮资源。帧号只用于记录。
	virtual void BeginFrame(uint64_t FrameId) = 0;
	virtual void EndFrame() = 0;
	virtual uint64_t CurrentFrameId() const = 0;
};

IFrameScheduler *CreateFrameScheduler();

#endif
