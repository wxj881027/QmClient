#ifndef ENGINE_CLIENT_BACKEND_VULKAN_VULKAN_GPU_CLOCK_H
#define ENGINE_CLIENT_BACKEND_VULKAN_VULKAN_GPU_CLOCK_H

#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>

// Vulkan 设备计数器只保证低若干位有效。只相减相邻时间点，不把整台机器的运行时间转为浮点。
class CVulkanGpuClock
{
	uint64_t m_Cpu = 0;
	uint64_t m_Device = 0;
	uint64_t m_Frequency = 0;
	uint64_t m_DeviationNs = 0;
	uint64_t m_Mask = 0;
	double m_PeriodNs = 0;

	std::optional<uint64_t> Counter(uint64_t Stamp) const
	{
		const uint64_t Delta = (Stamp - m_Device) & m_Mask;
		const bool Negative = Delta > m_Mask / 2;
		const uint64_t Magnitude = Negative ? (m_Device - Stamp) & m_Mask : Delta;
		const double Ns = static_cast<double>(Magnitude) * m_PeriodNs;
		if(Ns > 1e9)
			return std::nullopt;
		const uint64_t Ticks = static_cast<uint64_t>(std::llround(Ns * m_Frequency / 1e9));
		if(Negative ? Ticks > m_Cpu : Ticks > std::numeric_limits<uint64_t>::max() - m_Cpu)
			return std::nullopt;
		return Negative ? m_Cpu - Ticks : m_Cpu + Ticks;
	}

public:
	struct SInterval
	{
		uint64_t m_Start;
		uint64_t m_End;
		uint64_t m_DeviationNs;
	};

	static std::optional<int64_t> DurationNs(uint64_t Delta, double PeriodNs)
	{
		const double Duration = static_cast<double>(Delta) * PeriodNs;
		if(!std::isfinite(Duration) || Duration < 0.0 || Duration >= static_cast<double>(std::numeric_limits<int64_t>::max()))
			return std::nullopt;
		return static_cast<int64_t>(Duration);
	}

	bool Due(uint64_t Now) const
	{
		return !m_Frequency || Now < m_Cpu || Now - m_Cpu >= m_Frequency / 4;
	}

	bool Calibrate(uint64_t Before, uint64_t After, uint64_t Cpu, uint64_t Device, uint64_t Frequency, uint64_t DeviationNs, double PeriodNs, unsigned ValidBits)
	{
		*this = {};
		// CPU 计数器必须落在取样前后读数内，避免把其他时钟域误认为 QPC。
		if(!Cpu || Cpu < Before || Cpu > After || !Frequency || Frequency > 1'000'000'000'000ULL ||
			DeviationNs > 100'000 || !ValidBits || ValidBits > 64 || !std::isfinite(PeriodNs) || PeriodNs <= 0)
			return false;
		m_Mask = std::numeric_limits<uint64_t>::max() >> (64 - ValidBits);
		// 覆盖校准周期与在途时间。半个循环内才能唯一地判断样本位于基准前后哪一侧。
		if(static_cast<double>(m_Mask / 2) * PeriodNs <= 1e9)
			return false;
		m_Cpu = Cpu;
		m_Device = Device;
		m_Frequency = Frequency;
		m_DeviationNs = DeviationNs;
		m_PeriodNs = PeriodNs;
		return true;
	}

	std::optional<SInterval> Resolve(uint64_t Start, uint64_t End, uint64_t Submit, uint64_t Observed) const
	{
		if(Due(Observed) || !Submit || Observed < Submit || Observed - Submit > m_Frequency / 2)
			return std::nullopt;
		const auto First = Counter(Start);
		const auto Last = Counter(End);
		if(!First || !Last || *Last < *First || !*First)
			return std::nullopt;
		// 只容许驱动报告的校准误差及计数器舍入。保留原始时间，不把负等待强制改成零。
		const uint64_t Tolerance = (m_DeviationNs * m_Frequency + 999'999'999) / 1'000'000'000 + 1;
		if((*First < Submit && Submit - *First > Tolerance) || (*Last > Observed && *Last - Observed > Tolerance))
			return std::nullopt;
		return SInterval{*First, *Last, m_DeviationNs};
	}
};

#endif
