#ifndef ENGINE_CLIENT_DEMOEDIT_H
#define ENGINE_CLIENT_DEMOEDIT_H

#include <engine/shared/demo.h>
#include <engine/shared/demo_output.h>
#include <engine/shared/jobs.h>
#include <engine/shared/snapshot.h>

#include <functional>
#include <memory>
#include <string>

class IStorage;

class CDemoEdit : public IJob
{
public:
	class COperations : public demo_output::COperations
	{
	public:
		virtual bool RemoveSource(IStorage &Storage, const char *pPath);
	};

private:
	std::unique_ptr<CSnapshotDelta> m_pSnapshotDelta;
	std::unique_ptr<CSnapshotDelta> m_pSnapshotDeltaSixup;
	std::unique_ptr<void, decltype(&io_close)> m_pSourceFile{nullptr, &io_close};
	IStorage *m_pStorage;
	COperations *m_pOperations;
	COperations &Operations();

	CDemoEditor m_DemoEditor;

	char m_aDemo[IO_MAX_PATH_LENGTH];
	char m_aDst[IO_MAX_PATH_LENGTH];
	int m_StartTick;
	int m_EndTick;
	const bool m_IsHighlight;
	bool m_Success = false;

protected:
	void Run() override;

public:
	// 存储与操作对象为借用，须覆盖作业完成；快照差分器在构造时复制。
	CDemoEdit(const char *pNetVersion, CSnapshotDelta *pSnapshotDelta, CSnapshotDelta *pSnapshotDeltaSixup, IStorage *pStorage, const char *pDemo, const char *pDst, int StartTick, int EndTick, COperations *pOperations = nullptr, bool IsHighlight = false);
	const char *Destination() const { return m_aDst; }
	bool IsHighlight() const { return m_IsHighlight; }
	bool Success() const { return m_Success; }
};
// 编辑器导出保留源回放；剪辑和相机路径写入共用一个作业。
class CDemoExportJob : public IJob
{
public:
	enum class EResult
	{
		FAILED,
		SAVED,
		CAMERA_FAILED,
	};
	using FExportCamera = std::function<bool()>;

	CDemoExportJob(const CSnapshotDelta &Delta, const CSnapshotDelta &DeltaSixup, IStorage &Storage,
		std::string Source, std::string Destination, std::vector<SDemoSliceSegment> vSegments,
		DEMOFUNC_FILTER pFilter, bool ReplaceExisting, FExportCamera ExportCamera);
	EResult Result() const { return m_Result; }

protected:
	void Run() override;

private:
	CSnapshotDelta m_Delta;
	CSnapshotDelta m_DeltaSixup;
	IStorage &m_Storage;
	std::string m_Source;
	std::string m_Destination;
	std::vector<SDemoSliceSegment> m_vSegments;
	DEMOFUNC_FILTER m_pFilter;
	bool m_ReplaceExisting;
	FExportCamera m_ExportCamera;
	EResult m_Result = EResult::FAILED;
};

#endif
