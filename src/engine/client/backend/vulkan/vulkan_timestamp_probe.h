#ifndef ENGINE_CLIENT_BACKEND_VULKAN_VULKAN_TIMESTAMP_PROBE_H
#define ENGINE_CLIENT_BACKEND_VULKAN_VULKAN_TIMESTAMP_PROBE_H

#include "vulkan_gpu_clock.h"

#include <base/detect.h>

#include <game/client/components/qmclient/smoothness_samples.h>

#include <SDL3/SDL_timer.h>
#include <vulkan/vulkan_core.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <vector>

// 校准失败时仍可使用 GPU 自身的帧时长。只复用已经完成的帧查询，不额外等待或提交命令。
class CVulkanTimestampProbe
{
	bool m_Enabled = false;
	bool m_CaptureInput = false;
	uint64_t m_FirstSubmit = 0;
#if defined(CONF_FAMILY_WINDOWS) && defined(VK_EXT_calibrated_timestamps)
	CVulkanGpuClock m_Clock;
	PFN_vkGetCalibratedTimestampsEXT m_pGetTimestamps = nullptr;
	uint64_t m_NextCalibration = 0;

	std::optional<CVulkanGpuClock::SInterval> Resolve(VkDevice Device, uint64_t Start, uint64_t End, uint64_t Submit, double Period, unsigned Bits)
	{
		if(!m_pGetTimestamps)
			return std::nullopt;
		uint64_t Now = SDL_GetPerformanceCounter();
		if(m_Clock.Due(Now))
		{
			if(Now < m_NextCalibration)
				return std::nullopt;
			const uint64_t Hz = SDL_GetPerformanceFrequency();
			std::array<VkCalibratedTimestampInfoEXT, 2> aInfo{};
			aInfo[0].sType = aInfo[1].sType = VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_EXT;
			aInfo[0].timeDomain = VK_TIME_DOMAIN_DEVICE_EXT;
			aInfo[1].timeDomain = VK_TIME_DOMAIN_QUERY_PERFORMANCE_COUNTER_EXT;
			std::array<uint64_t, 2> aTimes{};
			uint64_t Deviation = 0;
			const VkResult Result = m_pGetTimestamps(Device, aInfo.size(), aInfo.data(), aTimes.data(), &Deviation);
			const uint64_t After = SDL_GetPerformanceCounter();
			m_NextCalibration = After + Hz / 4;
			if(Result != VK_SUCCESS || !m_Clock.Calibrate(Now, After, aTimes[1], aTimes[0], Hz, Deviation, Period, Bits))
				return std::nullopt;
			Now = After;
		}
		return m_Clock.Resolve(Start, End, Submit, Now);
	}
#endif

public:
	struct SPending
	{
		bool m_Pending = false;
		qm_smoothness::SGpuTarget m_Target;
		uint64_t m_Submit = 0;
	};

	struct SImageQueries
	{
		SPending m_Frame;
		bool m_RecordingUpload = false;
		bool m_PendingUpload = false;
		uint64_t m_UploadFrame = 0;

		// 仅写入命令缓冲尚不表示 GPU 会执行它。提交失败时不能把旧查询结果当作本轮上传。
		void UploadSubmitted(uint64_t Frame)
		{
			if(m_RecordingUpload)
			{
				m_RecordingUpload = false;
				m_PendingUpload = true;
				m_UploadFrame = Frame;
			}
		}
	};

	template<typename TFrame, typename TUpload>
	static void CollectIdle(VkResult Idle, const std::vector<SImageQueries> &vImages, TFrame ReadFrame, TUpload ReadUpload)
	{
		if(Idle != VK_SUCCESS)
			return;
		for(size_t i = 0; i < vImages.size(); ++i)
		{
			if(vImages[i].m_Frame.m_Pending)
				ReadFrame(i);
			if(vImages[i].m_PendingUpload)
				ReadUpload(i);
		}
	}

	// 设备扩展在创建前确定。SDL 的计数器与驱动报告的 QPC 必须经逐次校验才能关联。
	const char *Configure(bool Enabled, [[maybe_unused]] VkInstance Instance, [[maybe_unused]] VkPhysicalDevice Gpu,
		[[maybe_unused]] const std::vector<VkExtensionProperties> &vAvailable, [[maybe_unused]] std::vector<const char *> &vEnabled,
		[[maybe_unused]] PFN_vkGetInstanceProcAddr pGetProc)
	{
		*this = {};
		m_Enabled = Enabled;
#if defined(CONF_FAMILY_WINDOWS) && defined(VK_EXT_calibrated_timestamps)
		if(!Enabled || !pGetProc)
			return nullptr;
		const auto Try = [&](const char *pExtension, const char *pFunction) {
			if(std::none_of(vAvailable.begin(), vAvailable.end(), [&](const auto &Property) { return std::strcmp(Property.extensionName, pExtension) == 0; }))
				return false;
			auto pDomains = reinterpret_cast<PFN_vkGetPhysicalDeviceCalibrateableTimeDomainsEXT>(pGetProc(Instance, pFunction));
			if(!pDomains)
				return false;
			std::array<VkTimeDomainEXT, 16> aDomains{};
			uint32_t Count = aDomains.size();
			const VkResult Result = pDomains(Gpu, &Count, aDomains.data());
			if((Result != VK_SUCCESS && Result != VK_INCOMPLETE) || Count > aDomains.size())
				return false;
			const auto Has = [&](VkTimeDomainEXT Domain) {
				return std::find(aDomains.begin(), aDomains.begin() + Count, Domain) != aDomains.begin() + Count;
			};
			if(!Has(VK_TIME_DOMAIN_DEVICE_EXT) || !Has(VK_TIME_DOMAIN_QUERY_PERFORMANCE_COUNTER_EXT))
				return false;
			vEnabled.push_back(pExtension);
			return true;
		};
#ifdef VK_KHR_calibrated_timestamps
		if(Try(VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME, "vkGetPhysicalDeviceCalibrateableTimeDomainsKHR"))
			return "vkGetCalibratedTimestampsKHR";
#endif
		if(Try(VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME, "vkGetPhysicalDeviceCalibrateableTimeDomainsEXT"))
			return "vkGetCalibratedTimestampsEXT";
#endif
		return nullptr;
	}

	void Bind([[maybe_unused]] VkDevice Device, [[maybe_unused]] const char *pName, [[maybe_unused]] PFN_vkGetDeviceProcAddr pGetProc)
	{
#if defined(CONF_FAMILY_WINDOWS) && defined(VK_EXT_calibrated_timestamps)
		if(pName && pGetProc)
			m_pGetTimestamps = reinterpret_cast<PFN_vkGetCalibratedTimestampsEXT>(pGetProc(Device, pName));
#endif
	}

	// 启动时确定设备能力，逐帧决定是否采样。普通图形跟踪仍可独立使用帧时长。
	[[nodiscard]] bool Begin(bool InputRequested, bool FrameProfiling)
	{
		m_CaptureInput = m_Enabled && InputRequested;
		m_FirstSubmit = 0;
		return m_CaptureInput || FrameProfiling;
	}

	template<typename TCounter>
	void Submitting(TCounter Counter)
	{
		if(m_CaptureInput && !m_FirstSubmit)
			m_FirstSubmit = Counter();
	}

	SPending Submitted(qm_smoothness::SGpuTarget Target) const
	{
		return {true, m_CaptureInput ? Target : qm_smoothness::SGpuTarget{}, m_FirstSubmit};
	}

	void Complete([[maybe_unused]] VkDevice Device, SPending Pending, [[maybe_unused]] uint64_t Start, [[maybe_unused]] uint64_t End,
		uint64_t DurationNs, [[maybe_unused]] double Period, [[maybe_unused]] unsigned Bits)
	{
		if(!Pending.m_Target.m_pSlot || !Pending.m_Submit)
			return;
#if defined(CONF_FAMILY_WINDOWS) && defined(VK_EXT_calibrated_timestamps)
		if(const auto Interval = Resolve(Device, Start, End, Pending.m_Submit, Period, Bits))
		{
			Pending.m_Target.Complete(Pending.m_Submit, DurationNs, Interval->m_Start, Interval->m_End, Interval->m_DeviationNs);
			return;
		}
#endif
		Pending.m_Target.Complete(Pending.m_Submit, DurationNs, 0, 0, 0);
	}
};

#endif
