#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_IMAGE_DECODE_JOB_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_IMAGE_DECODE_JOB_H

#include <engine/image.h>
#include <engine/shared/jobs.h>

#include <chrono>
#include <memory>
#include <string>

class CDataFileReader;
class IStorage;

// 任务拥有解码后的像素。内嵌图片可依次复用独立的后台地图读取器。
class CMapImageDecodeJob : public IJob
{
	IStorage *m_pStorage;
	bool m_Trace;

public:
	CMapImageDecodeJob(IStorage *pStorage, const char *pPath, bool Trace, EPriority Priority = EPriority::NORMAL, bool Demo = false);
	~CMapImageDecodeJob() override;
	void Run() override;

	// 队列明确拒收时只对全新对象调用；不能复位已发布取消状态的旧作业。
	void DecodeInline();
	void WaitForDemoSlice(std::chrono::steady_clock::time_point Deadline) const;
	bool Ready() const { return m_InlineComplete || Finished(); }
	bool CanPublish() const { return m_InlineComplete ? State() != STATE_ABORTED : State() == STATE_DONE && Finished(); }

	std::string m_Path;
	std::shared_ptr<CDataFileReader> m_pEmbeddedMap;
	std::string m_MapPath;
	int m_MapDataIndex = -1;
	CImageInfo m_Image;
	int m_PngliteIncompatible = 0;
	// 直接请求实体时使用 LoadPng；仅原生 RGBA PNG 可直接接管其准备结果。
	bool m_NativeRgbaPng = false;
	// 0 表示保留原始分辨率；菜单背景等只用于屏幕渲染的场景可设置上限，
	// 在 worker 内完成缩放，避免主线程和后端处理超大纹理。
	int m_MaxDimension = 0;
	double m_ReadMs = 0.0;
	double m_DecodeMs = 0.0;

private:
	struct SDemoWait;
	std::unique_ptr<SDemoWait> m_pDemoWait;
	bool m_InlineComplete = false;
	void Decode();
};

// 只允许相邻的小内嵌图并行。每个在途任务独占一个读取器，按地图顺序交给图形线程。
class CMapImagePrefetch
{
public:
	struct SItem
	{
		std::shared_ptr<CMapImageDecodeJob> m_pJob;
		int m_Index = 0;
		int m_LoadFlags = 0;
		int m_DataSize = 0;
		bool m_Trace = false;
	};

	CMapImagePrefetch() = default;
	~CMapImagePrefetch();
	CMapImagePrefetch(const CMapImagePrefetch &) = delete;
	CMapImagePrefetch &operator=(const CMapImagePrefetch &) = delete;

	bool Empty() const { return m_Count == 0; }
	bool Full() const { return m_Count == 2; }
	// 返回 false 时先等待并提交队首纹理。外部文件传 0，解码前无法估计像素量。
	bool Prepare(int DataSize);
	std::shared_ptr<CDataFileReader> NextReader();
	void Push(SItem Item);
	bool Pending(int Index) const;
	void WaitForDemoSlice(std::chrono::steady_clock::time_point Deadline) const;
	SItem PopReady(bool DeadlineExpired = false);
	void BeginSlice() { m_SubmittedBytes = 0; }

private:
	static constexpr size_t MAX_BATCH_BYTES = 8 * 1024 * 1024;
	size_t m_SubmittedBytes = 0;
	int Next() const { return (m_First + m_Count) % 2; }
	int m_First = 0;
	int m_Count = 0;
	SItem m_aItems[2];
	std::shared_ptr<CDataFileReader> m_apReaders[2];
};

#endif
