/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include <base/system.h>

#include <game/client/frame_scheduler.h>

#include <algorithm>
#include <array>
#include <bitset>

void IFrameScheduler::ConfigureResources(bool TeeActive, bool AssetsActive, int TeeLimit, int TeeBudget, const SSettingsResourceFrameContext &Context)
{
	if(m_Configured)
		return;
	m_Configured = true;
	constexpr int ASSET_UPLOADS = 8;
	m_Uploads.SetLimit(TeeActive ? TeeLimit : AssetsActive ? ASSET_UPLOADS :
								 CGpuUploadLimiter::DefaultMaxUploadsPerFrame());
	if(TeeActive || AssetsActive)
	{
		const int Granted = TeeActive ? (TeeBudget >= 0 ? TeeBudget : SettingsSkinGpuUploadFrameUnits(Context, true)) : ASSET_UPLOADS;
		const int Spent = SSettingsWarmupFrameBudget{}.m_MaxGpuUploads - m_Settings.m_MaxGpuUploads;
		m_SettingsUploadLimit = std::max(0, Granted);
		m_Settings.m_MaxGpuUploads = std::max(0, m_SettingsUploadLimit - std::max(Spent, 0));
		if(TeeActive)
		{
			SSettingsWarmupFrameBudget Tee;
			SettingsApplyActiveTeeSkinFrameBudget(Tee, true);
			m_Settings.m_MaxJobResultMerges += Tee.m_MaxJobResultMerges - SSettingsWarmupFrameBudget{}.m_MaxJobResultMerges;
		}
	}
}

class CFrameScheduler : public IFrameScheduler
{
	struct SConsumer
	{
		SSettingsAdaptiveBudgetState m_State;
		SSettingsAdaptiveBudgetState m_FrameStart;
		SSettingsAdaptiveBudgetOutput m_LastOutput;
		bool m_JumpScroll = false;
		bool m_TabSwitch = false;
		int m_Backlog = 0;
		int m_VisibleWaiting = 0;

		SSettingsAdaptiveBudgetOutput Step(const SSettingsAdaptiveBudgetInput &Input)
		{
			m_LastOutput = SettingsAdaptiveBudgetStep(Input, m_State);
			return m_LastOutput;
		}

		SSettingsAdaptiveBudgetOutput UpdateFrame(SSettingsAdaptiveBudgetInput Input)
		{
			// 同一帧的预热、列表和详情可能先后请求预算。保留已观察到的限制，
			// 从帧初窗口重新计算，避免重复扩容、减半或被后来的空队列抹去积压。
			using EMode = ESettingsAdaptiveBudgetMode;
			Input.m_WindowActive = Input.m_WindowActive && m_LastOutput.m_Mode != EMode::WINDOW_INACTIVE;
			Input.m_FramePressure = Input.m_FramePressure || m_LastOutput.m_Mode == EMode::FRAME_PRESSURE;
			Input.m_ScrollActive = Input.m_ScrollActive || m_LastOutput.m_Mode == EMode::SCROLL_ACTIVE;
			if(m_LastOutput.m_Mode == EMode::POST_SCROLL_RECOVERY)
				Input.m_PostScrollRecoveryFrames = std::max(Input.m_PostScrollRecoveryFrames, 1);
			Input.m_JumpScrollActive = Input.m_JumpScrollActive || m_JumpScroll;
			Input.m_TabSwitchFirstFrame = Input.m_TabSwitchFirstFrame || m_TabSwitch;
			Input.m_BackgroundBacklog = std::max(Input.m_BackgroundBacklog, m_Backlog);
			Input.m_VisibleWaiting = std::max(Input.m_VisibleWaiting, m_VisibleWaiting);
			m_State = m_FrameStart;
			return StepInFrame(Input);
		}

		SSettingsAdaptiveBudgetOutput StepInFrame(const SSettingsAdaptiveBudgetInput &Input)
		{
			m_JumpScroll = Input.m_JumpScrollActive;
			m_TabSwitch = Input.m_TabSwitchFirstFrame;
			m_Backlog = Input.m_BackgroundBacklog;
			m_VisibleWaiting = Input.m_VisibleWaiting;
			return Step(Input);
		}
	};

	std::array<SConsumer, FRAME_SCHEDULER_CONSUMER_COUNT> m_aConsumers{};
	std::bitset<FRAME_SCHEDULER_CONSUMER_COUNT> m_Sampled;
	bool m_InFrame = false;
	uint64_t m_CurrentFrameId = 0;

	static size_t ConsumerIndex(EFrameSchedulerConsumer Consumer)
	{
		const size_t Index = static_cast<size_t>(Consumer);
		dbg_assert(Index < FRAME_SCHEDULER_CONSUMER_COUNT, "invalid EFrameSchedulerConsumer");
		return Index;
	}

public:
	SSettingsAdaptiveBudgetOutput ComputeBudget(
		EFrameSchedulerConsumer Consumer,
		const SSettingsAdaptiveBudgetInput &Input) override
	{
		const size_t Index = ConsumerIndex(Consumer);
		auto &Budget = m_aConsumers[Index];
		if(!m_InFrame)
		{
			Text(Consumer == EFrameSchedulerConsumer::IngameServerInfo) = {};
			return Budget.Step(Input);
		}
		if(m_Sampled[Index])
			return Budget.UpdateFrame(Input);

		m_Sampled[Index] = true;
		Budget.m_FrameStart = Budget.m_State;
		return Budget.StepInFrame(Input);
	}

	void Reset() override
	{
		ClearResources();
		m_aConsumers = {};
		m_InFrame = false;
		m_Sampled.reset();
		m_CurrentFrameId = 0;
	}

	const SSettingsAdaptiveBudgetState &State(EFrameSchedulerConsumer Consumer) const override
	{
		return m_aConsumers[ConsumerIndex(Consumer)].m_State;
	}

	const SSettingsAdaptiveBudgetOutput &LastOutput(EFrameSchedulerConsumer Consumer) const override
	{
		return m_aConsumers[ConsumerIndex(Consumer)].m_LastOutput;
	}

	void BeginFrame(uint64_t FrameId) override
	{
		StartResources();
		m_CurrentFrameId = FrameId;
		m_InFrame = true;
		m_Sampled.reset();
	}

	void EndFrame() override
	{
		m_InFrame = false;
	}

	uint64_t CurrentFrameId() const override
	{
		return m_CurrentFrameId;
	}
};

IFrameScheduler *CreateFrameScheduler()
{
	return new CFrameScheduler();
}
