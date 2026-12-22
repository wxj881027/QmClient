#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SCREENSHOT_IMAGE_JOB_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SCREENSHOT_IMAGE_JOB_H

#include <engine/image.h>
#include <engine/shared/jobs.h>

#include <algorithm>
#include <cstdint>
#include <new>
#include <string>

class IStorage;

// 截图页的图片一律异步加载：后台线程读盘、解码并等比缩小，渲染线程只在预算内上传纹理。
// 同步解码整张截图会在滚动时每帧卡住渲染线程，这是图片页卡顿的根因。
enum
{
	QM_SCREENSHOT_THUMBNAIL_MAX_EDGE = 512,
	QM_SCREENSHOT_THUMBNAIL_MAX_RESIDENT = 64,
	QM_SCREENSHOT_THUMBNAIL_MAX_CONCURRENT_JOBS = 4,
	QM_SCREENSHOT_THUMBNAIL_MAX_UPLOADS_PER_FRAME = 8,
	// 四个常规缩略图解码任务的像素总量最多 512 MiB；标准 8K RGBA 仍在单图预算内。
	QM_SCREENSHOT_IMAGE_MAX_DECODED_BYTES = 128 * 1024 * 1024,
	// 合影超采样静帧（4K 窗口 4 倍 = 15360×8640 ≈ 530 MB RGBA）：与看图窗口一致的单张预算。
	// 超过常规预算的缩略图独占全部并发槽位串行解码，避免多张大图同时撑爆内存。
	QM_SCREENSHOT_IMAGE_LARGE_DECODED_BYTES = 768 * 1024 * 1024,
};

// 本帧可以补足的后台解码任务数：只在有可见请求时启动，且不超过并发上限。
inline int QmScreenshotImageJobsToStart(int RunningJobs, int PendingRequests, int MaxConcurrent)
{
	if(RunningJobs < 0 || PendingRequests <= 0 || MaxConcurrent <= 0)
		return 0;
	return std::max(0, std::min(PendingRequests, MaxConcurrent - RunningJobs));
}

// 常驻条目超过上限后需要淘汰的数量；MaxResident 为 0 表示不保留常驻条目。
// 调用方只淘汰非加载中、且本帧不可见的条目。
inline int QmScreenshotImageEvictionCount(int ResidentEntries, int MaxResident)
{
	if(ResidentEntries <= 0)
		return 0;
	if(MaxResident <= 0)
		return ResidentEntries;
	return std::max(0, ResidentEntries - MaxResident);
}

// 大预算任务独占全部并发槽位；普通缩略图任务占 1 个槽位。
inline int QmScreenshotImageJobSlotCost(bool LargeBudget, int MaxConcurrent)
{
	if(MaxConcurrent <= 0)
		return 0;
	return LargeBudget ? MaxConcurrent : 1;
}

// 有大预算请求等待时先为它清空槽位：只在没有任何在途任务时放行一个，
// 避免可见区里的普通缩略图持续占用空出的槽位，让大图始终排不上。
inline int QmScreenshotImageAdmissionBudget(int OutstandingUnits, int PendingRequests, bool PendingLarge, int MaxConcurrent)
{
	if(OutstandingUnits < 0 || MaxConcurrent <= 0)
		return 0;
	if(PendingLarge)
		return OutstandingUnits == 0 ? 1 : 0;
	return QmScreenshotImageJobsToStart(OutstandingUnits, PendingRequests, MaxConcurrent);
}

// 队列准备成功后才发布请求标记；失败时保留未请求状态，后续帧可以重试。
template<typename TRequests, typename TKey>
bool QmTryQueueScreenshotThumbnailRequest(TRequests &Requests, bool &Requested, const TKey &Key)
{
	if(Requested)
		return true;
	try
	{
		Requests.push_back(Key);
	}
	catch(const std::bad_alloc &)
	{
		return false;
	}
	Requested = true;
	return true;
}

// 后台读取、解码并按最大边等比缩小的图片任务。
// 像素在 State() == STATE_DONE 之后归渲染线程所有，随任务对象一起释放。
// 文件头声明的解码尺寸超过本次预算时不读取整份文件：仍在可重试的大预算内则报告
// NeedsLargerBudget()，由调度器按独占槽位重试，避免把有效大图当损坏文件。
class CQmScreenshotImageJob : public IJob
{
	IStorage *m_pStorage;
	std::string m_Path;
	int m_StorageType;
	int m_MaxEdge;
	size_t m_MaxDecodedBytes;
	CImageInfo m_Image;
	bool m_NeedsLargerBudget = false;

	void Run() override;

public:
	// 超采样静帧（4K×4 ≈ 530 MB RGBA）比缩略图预算大得多：调用方可以显式给更大的解码预算，
	// 不给就沿用列表页的 128 MiB（常规任务有 4 个并发，超预算的大图改独占槽位串行）。
	static bool LoadImageFromDisk(IStorage *pStorage, const std::string &Path, int StorageType, int MaxEdge, CImageInfo &Image, size_t MaxDecodedBytes = QM_SCREENSHOT_IMAGE_MAX_DECODED_BYTES);
	// 查看器加载完整 RGBA 图片，失败时不保留旧像素。
	static bool LoadRgbaImageFromDisk(IStorage *pStorage, const std::string &Path, int StorageType, CImageInfo &Image, size_t MaxDecodedBytes = QM_SCREENSHOT_IMAGE_MAX_DECODED_BYTES);

	CQmScreenshotImageJob(IStorage *pStorage, std::string Path, int StorageType, int MaxEdge, size_t MaxDecodedBytes = QM_SCREENSHOT_IMAGE_MAX_DECODED_BYTES);
	~CQmScreenshotImageJob() override;

	// 可直接绘制的结果；State() != STATE_DONE 或解码失败时返回 nullptr。
	CImageInfo *Image() { return State() == STATE_DONE && m_Image.m_pData != nullptr ? &m_Image : nullptr; }
	// 仅在 State() == STATE_DONE 后有意义：文件头尺寸超过本次预算、但仍在可重试的大预算内。
	// 调度器据此换大预算重试，不能当终态失败提交给界面。
	bool NeedsLargerBudget() const { return State() == STATE_DONE && m_NeedsLargerBudget; }
	// 仅在 State() == STATE_DONE 后有意义。
	bool LoadFailed() const { return State() == STATE_DONE && m_Image.m_pData == nullptr && !m_NeedsLargerBudget; }
};

#endif
