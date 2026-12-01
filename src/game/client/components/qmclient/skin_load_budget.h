#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_LOAD_BUDGET_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_LOAD_BUDGET_H

#include <chrono>
#include <cstddef>
#include <limits>

inline std::chrono::milliseconds QmSkinContainerUpdateInterval(std::chrono::milliseconds AdaptiveInterval, bool TeeRequestsPending)
{
	return TeeRequestsPending ? std::chrono::milliseconds(25) : AdaptiveInterval;
}

inline bool QmSkinCanFinalize(int Processed, std::chrono::nanoseconds Elapsed, std::chrono::nanoseconds Budget)
{
	// 首个已就绪皮肤始终取得进展，后续皮肤按时间预算留到下一轮处理。
	return Processed == 0 || Elapsed < Budget;
}

// 驻留皮肤源字节的增量计数。此前每轮 OnUpdate 都遍历全部皮肤容器重算，
// 7 千条目录时单帧可到 7 ms；这里只在皮肤装载/卸载时维护总量。
class CQmSkinSourceBytesTracker
{
public:
	void SetLoaded(size_t OldBytes, size_t NewBytes)
	{
		Remove(OldBytes);
		if(NewBytes > std::numeric_limits<size_t>::max() - m_BytesInUse)
			m_BytesInUse = std::numeric_limits<size_t>::max();
		else
			m_BytesInUse += NewBytes;
	}
	void Remove(size_t Bytes)
	{
		m_BytesInUse = Bytes >= m_BytesInUse ? 0 : m_BytesInUse - Bytes;
	}
	void Reset() { m_BytesInUse = 0; }
	size_t BytesInUse() const { return m_BytesInUse; }

private:
	size_t m_BytesInUse = 0;
};

class CQmSkinUploadFrameBudget
{
public:
	static constexpr int ONLINE_MAX_ATTEMPTS = 8;
	static constexpr size_t ONLINE_MAX_PREPARED_BYTES = 512 * 1024;

	bool CanUpload() const
	{
		return m_UploadTime < m_Limit && m_Attempts < m_MaxAttempts && m_PreparedBytes < m_MaxPreparedBytes;
	}
	void RecordUpload(std::chrono::nanoseconds Duration, bool Submitted = true, size_t PreparedBytes = 0)
	{
		m_UploadTime += Duration;
		m_Attempts++;
		m_Submitted += Submitted;
		m_PreparedBytes += PreparedBytes;
	}
	int Attempts() const { return m_Attempts; }
	int Submitted() const { return m_Submitted; }
	size_t PreparedBytes() const { return m_PreparedBytes; }
	std::chrono::nanoseconds UploadTime() const { return m_UploadTime; }
	std::chrono::nanoseconds Limit() const { return m_Limit; }
	void Reset(std::chrono::nanoseconds Limit = std::chrono::milliseconds(1), bool Online = false)
	{
		m_UploadTime = {};
		m_Limit = Limit;
		m_MaxAttempts = Online ? ONLINE_MAX_ATTEMPTS : std::numeric_limits<int>::max();
		m_MaxPreparedBytes = Online ? ONLINE_MAX_PREPARED_BYTES : std::numeric_limits<size_t>::max();
		m_Attempts = 0;
		m_Submitted = 0;
		m_PreparedBytes = 0;
	}

private:
	std::chrono::nanoseconds m_UploadTime{};
	std::chrono::nanoseconds m_Limit = std::chrono::milliseconds(1);
	int m_MaxAttempts = std::numeric_limits<int>::max();
	size_t m_MaxPreparedBytes = std::numeric_limits<size_t>::max();
	int m_Attempts = 0;
	int m_Submitted = 0;
	size_t m_PreparedBytes = 0;
};

#endif
