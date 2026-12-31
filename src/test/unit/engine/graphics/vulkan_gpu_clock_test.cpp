#include <engine/client/backend/vulkan/vulkan_gpu_clock.h>

#include <gtest/gtest.h>

#include <limits>

namespace
{
	constexpr uint64_t HZ = 10'000'000;
	constexpr uint64_t CPU = 123'456'789'001'234;
}

TEST(VulkanGpuClock, PastFrameCanStraddleCalibrationAndDeviceCounterWrap)
{
	CVulkanGpuClock Clock;
	ASSERT_TRUE(Clock.Calibrate(CPU - 1, CPU + 1, CPU, 20, HZ, 500, 10.0, 32));
	const auto Time = Clock.Resolve((uint64_t{1} << 32) - 80, 220, CPU - 30, CPU + 50);
	ASSERT_TRUE(Time);
	EXPECT_EQ(Time->m_Start, CPU - 10);
	EXPECT_EQ(Time->m_End, CPU + 20);
	EXPECT_EQ(Time->m_DeviationNs, 500u);
}

TEST(VulkanGpuClock, FullWidthCountersKeepPrecisionAndRejectStaleMeasurements)
{
	CVulkanGpuClock Clock;
	constexpr uint64_t Device = std::numeric_limits<uint64_t>::max() - 50;
	ASSERT_TRUE(Clock.Calibrate(CPU, CPU, CPU, Device, HZ, 50, 1.0, 64));
	const auto Time = Clock.Resolve(Device - 100, 149, CPU - 2, CPU + 3);
	ASSERT_TRUE(Time);
	EXPECT_EQ(Time->m_Start, CPU - 1);
	EXPECT_EQ(Time->m_End, CPU + 2);
	EXPECT_FALSE(Clock.Due(CPU + HZ / 4 - 1));
	EXPECT_TRUE(Clock.Due(CPU + HZ / 4));
	EXPECT_FALSE(Clock.Resolve(0, 1, CPU, CPU + HZ / 4));
	EXPECT_FALSE(Clock.Resolve(0, 1, 0, CPU + 1));
}

TEST(VulkanGpuClock, ClockMismatchOrExcessiveDeviationNeverInventsCpuTimestamps)
{
	CVulkanGpuClock Clock;
	EXPECT_TRUE(Clock.Due(CPU));
	ASSERT_TRUE(Clock.Calibrate(CPU - 2, CPU + 2, CPU, 1000, HZ, 40, 10.0, 64));
	EXPECT_FALSE(Clock.Calibrate(CPU + 1, CPU + 2, CPU, 1000, HZ, 40, 10.0, 64));
	EXPECT_FALSE(Clock.Resolve(990, 1020, CPU - 2, CPU + 3));
	EXPECT_FALSE(Clock.Calibrate(CPU, CPU, CPU, 0, HZ, 100001, 1.0, 64));
	EXPECT_FALSE(Clock.Calibrate(CPU, CPU, CPU, 0, HZ, 10, 1.0, 0));
	EXPECT_FALSE(Clock.Calibrate(CPU, CPU, CPU, 0, HZ, 10, 1.0, 65));
	EXPECT_FALSE(Clock.Calibrate(CPU, CPU, CPU, 0, HZ, 10, 0.1, 32));
	EXPECT_FALSE(Clock.Calibrate(CPU, CPU, CPU, 0, 0, 10, 1.0, 64));
	EXPECT_FALSE(Clock.Calibrate(CPU, CPU, CPU, 0, HZ, 10, std::numeric_limits<double>::quiet_NaN(), 64));
	EXPECT_EQ(CVulkanGpuClock::DurationNs(543, 10.0), 5430);
	EXPECT_FALSE(CVulkanGpuClock::DurationNs(std::numeric_limits<uint64_t>::max(), 100.0));
}

TEST(VulkanGpuClock, CalibrationUncertaintyAllowsSignedJitterButRejectsImpossibleExecution)
{
	CVulkanGpuClock Clock;
	ASSERT_TRUE(Clock.Calibrate(CPU, CPU, CPU, 1000, HZ, 300, 10.0, 36));
	const auto Early = Clock.Resolve(980, 1020, CPU, CPU + 5);
	ASSERT_TRUE(Early);
	EXPECT_EQ(Early->m_Start, CPU - 2);
	EXPECT_FALSE(Clock.Resolve(900, 1020, CPU, CPU + 5));
	EXPECT_FALSE(Clock.Resolve(1010, 1500, CPU, CPU + 5));
	EXPECT_FALSE(Clock.Resolve(1020, 1000, CPU, CPU + 5));
}
