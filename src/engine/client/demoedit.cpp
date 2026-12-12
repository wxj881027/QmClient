#include "demoedit.h"

#include <base/fs.h>
#include <base/fs_path.h>
#include <base/log.h>
#include <base/str.h>

#include <engine/shared/demo.h>
#include <engine/shared/demo_output.h>
#include <engine/storage.h>

#include <filesystem>
#include <stdexcept>
#include <utility>

bool CDemoEdit::COperations::RemoveSource(IStorage &Storage, const char *pPath)
{
	return Storage.RemoveFile(pPath, fs_is_relative_path(pPath) ? IStorage::TYPE_SAVE : IStorage::TYPE_ABSOLUTE);
}

CDemoEdit::COperations &CDemoEdit::Operations()
{
	static COperations s_Operations;
	return m_pOperations ? *m_pOperations : s_Operations;
}

CDemoEdit::CDemoEdit(const char *pNetVersion, CSnapshotDelta *pSnapshotDelta, CSnapshotDelta *pSnapshotDeltaSixup, IStorage *pStorage, const char *pDemo, const char *pDst, int StartTick, int EndTick, COperations *pOperations, bool IsHighlight) :
	m_pSnapshotDelta(std::make_unique<CSnapshotDelta>(*pSnapshotDelta)),
	m_pSnapshotDeltaSixup(std::make_unique<CSnapshotDelta>(*pSnapshotDeltaSixup)),
	m_pStorage(pStorage),
	m_pOperations(pOperations),
	m_IsHighlight(IsHighlight)
{
	std::string Source, Destination;
	if(!demo_output::Resolve(*pStorage, pDemo, Source) ||
		!demo_output::Resolve(*pStorage, pDst, Destination) || !demo_output::ValidDestination(*pStorage, pDst))
		throw std::invalid_argument("Invalid replay path");
	std::error_code Error;
	const bool Same = std::filesystem::equivalent(fs_path_from_utf8(Source), fs_path_from_utf8(Destination), Error);
	if(Same || (Error && Error != std::errc::no_such_file_or_directory))
		throw std::invalid_argument("Replay destination must differ from its source");
	m_pSourceFile.reset(io_open_read_regular_checked(Source.c_str(), nullptr));
	if(!m_pSourceFile)
		throw std::invalid_argument("Replay source could not be opened");
	str_copy(m_aDemo, Source.c_str());
	str_copy(m_aDst, Destination.c_str());

	m_StartTick = StartTick;
	m_EndTick = EndTick;

	// Init the demoeditor
	m_DemoEditor.Init(m_pSnapshotDelta.get(), m_pSnapshotDeltaSixup.get(), pStorage, nullptr, m_pOperations);
}

void CDemoEdit::Run()
{
	m_Success = false;
	try
	{
		auto pSourceFile = std::move(m_pSourceFile);
		demo_output::CCapturedSource Source;
		if(!pSourceFile || !Source.Claim(pSourceFile.get(), m_aDemo))
			return;
		pSourceFile.reset();
		m_Success = m_DemoEditor.Slice(Source.Filename(), m_aDst, m_StartTick, m_EndTick, nullptr, nullptr);
		// 输出完成后才移除源文件；清理失败不能把已发布结果改成失败。
		if(m_Success)
		{
			if(Operations().RemoveSource(*m_pStorage, Source.Filename()))
				Source.Removed();
			else
				log_warn("replay", "Replay was saved, but its source could not be removed");
		}
	}
	catch(...)
	{
	}
}

CDemoExportJob::CDemoExportJob(const CSnapshotDelta &Delta, const CSnapshotDelta &DeltaSixup, IStorage &Storage,
	std::string Source, std::string Destination, std::vector<SDemoSliceSegment> vSegments,
	DEMOFUNC_FILTER pFilter, bool ReplaceExisting, FExportCamera ExportCamera) :
	m_Delta(Delta),
	m_DeltaSixup(DeltaSixup),
	m_Storage(Storage),
	m_Source(std::move(Source)),
	m_Destination(std::move(Destination)),
	m_vSegments(std::move(vSegments)),
	m_pFilter(pFilter),
	m_ReplaceExisting(ReplaceExisting),
	m_ExportCamera(std::move(ExportCamera))
{
}

void CDemoExportJob::Run()
{
	std::error_code Error;
	const bool Same = std::filesystem::equivalent(fs_path_from_utf8(m_Source.c_str()), fs_path_from_utf8(m_Destination.c_str()), Error);
	if(Same || (Error && Error != std::errc::no_such_file_or_directory))
		return;

	class CExportOperations : public demo_output::COperations
	{
		bool m_Replace;

	public:
		explicit CExportOperations(bool Replace) :
			m_Replace(Replace) {}
		bool Publish(const char *pTemporary, const char *pDestination) override
		{
			return m_Replace ? COperations::Publish(pTemporary, pDestination) :
					   fs_move_file_no_replace(pTemporary, pDestination) == 0;
		}
	} Operations(m_ReplaceExisting);

	CDemoEditor Editor;
	Editor.Init(&m_Delta, &m_DeltaSixup, &m_Storage, nullptr, &Operations);
	if(!Editor.Slice(m_Source.c_str(), m_Destination.c_str(), m_vSegments, m_pFilter, nullptr, EDemoSliceOrder::AS_GIVEN))
		return;
	m_Result = !m_ExportCamera || m_ExportCamera() ? EResult::SAVED : EResult::CAMERA_FAILED;
}
