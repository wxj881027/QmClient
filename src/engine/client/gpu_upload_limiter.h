/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef ENGINE_CLIENT_GPU_UPLOAD_LIMITER_H
#define ENGINE_CLIENT_GPU_UPLOAD_LIMITER_H

#include <base/time.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <limits>
#include <utility>

// 主线程统一记录本帧所有异步资源的上传。加载必需的保底资源仍用同步通道。
// 上一帧被抢占的整组贴图或预览图可以在下一帧先留位，取消后至多保留一帧。
class CGpuUploadLimiter
{
public:
	static constexpr int DEFAULT_MAX_UPLOADS_PER_FRAME = 30;

private:
	enum class EOwner
	{
		NONE,
		PART,
		PREVIEW,
	};

	struct SReservation
	{
		EOwner m_Owner = EOwner::NONE;
		int m_Count = 0;
	};

	int m_UploadsThisFrame = 0;
	int m_MaxUploadsThisFrame = DEFAULT_MAX_UPLOADS_PER_FRAME;
	SReservation m_Reserved;
	SReservation m_Waiting;
	EOwner m_LastPriority = EOwner::NONE;
	static constexpr size_t PREVIEW_BYTES = 8 * 1024 * 1024;
	size_t m_PreviewBytes = 0;
	std::chrono::nanoseconds m_PreviewDeadline{};

	int Free() const { return std::max(0, m_MaxUploadsThisFrame - m_UploadsThisFrame); }

	bool Admit(EOwner Owner, int Count)
	{
		if(Count <= 0)
			return false;
		if(Count <= RemainingUploads() || (m_Reserved.m_Owner == Owner && Count <= Free()))
		{
			if(m_Reserved.m_Owner == Owner && (Count >= m_Reserved.m_Count || Count > RemainingUploads()))
				m_Reserved = {};
			return true;
		}
		// 只为就绪任务保留下一帧的位置。按首次请求顺序排队，被保留的类别
		// 不得连续占满小额度，未用掉的预留也不会累积。
		if(m_Waiting.m_Owner == EOwner::NONE && m_LastPriority != Owner && Count <= m_MaxUploadsThisFrame)
			m_Waiting = {Owner, Count};
		return false;
	}

public:
	void OnFrameStart(int MaxUploadsPerFrame = DEFAULT_MAX_UPLOADS_PER_FRAME)
	{
		m_UploadsThisFrame = 0;
		m_PreviewBytes = 0;
		m_Reserved = std::exchange(m_Waiting, SReservation{});
		m_LastPriority = m_Reserved.m_Owner;
		SetLimit(MaxUploadsPerFrame);
	}

	// 切换页面、更新动态窗口时只调整上限，不能把帧内已发生的上传清零。
	void SetLimit(int Limit)
	{
		m_MaxUploadsThisFrame = std::max(Limit, 0);
		if(m_Reserved.m_Count > m_MaxUploadsThisFrame)
			m_Reserved = {};
	}

	bool CanUpload(int Count = 1) const { return Count >= 0 && Count <= RemainingUploads(); }
	bool AdmitPart(int Count) { return Admit(EOwner::PART, Count); }

	// 计入实际尝试，包括图形队列拒收后要重试的预览。超过字节窗口的首图也能单独前进。
	bool TryPreview(size_t Bytes, std::chrono::nanoseconds Now = time_get_nanoseconds())
	{
		if(Bytes == 0 || (m_PreviewBytes && (m_PreviewBytes >= PREVIEW_BYTES || Bytes > PREVIEW_BYTES - m_PreviewBytes || Now >= m_PreviewDeadline)))
			return false;
		if(!Admit(EOwner::PREVIEW, 1))
			return false;
		if(!m_PreviewBytes)
			m_PreviewDeadline = Now + std::chrono::microseconds(500);
		m_PreviewBytes += Bytes;
		OnUploaded();
		return true;
	}

	void OnUploaded()
	{
		if(m_UploadsThisFrame < std::numeric_limits<int>::max())
			++m_UploadsThisFrame;
	}

	int UploadsThisFrame() const { return m_UploadsThisFrame; }
	static constexpr int DefaultMaxUploadsPerFrame() { return DEFAULT_MAX_UPLOADS_PER_FRAME; }
	int MaxUploadsPerFrame() const { return m_MaxUploadsThisFrame; }
	int RemainingUploads() const { return std::max(0, Free() - m_Reserved.m_Count); }
};

#endif // ENGINE_CLIENT_GPU_UPLOAD_LIMITER_H
