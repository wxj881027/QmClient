#include "demo_clips.h"

#include <base/fs.h>
#include <base/io.h>

#include <engine/storage.h>

#include <algorithm>
#include <utility>

namespace qm_demo_clips
{
	void CCutSelection::Reset(int First, int Last)
	{
		m_First = First;
		m_Last = Last;
		m_Begin = m_End = -1;
		m_vAdded.clear();
	}

	void CCutSelection::SetPoint(bool In, int Tick)
	{
		if(m_First >= m_Last)
			return;
		const int Point = Tick < 0 ? -1 : std::clamp(Tick, m_First, m_Last);
		if(In)
		{
			m_Begin = Point;
			if(m_Begin > m_End)
				m_End = -1;
		}
		else
		{
			m_End = Point;
			if(m_End >= 0 && m_End < m_Begin)
				m_Begin = -1;
		}
	}

	void CCutSelection::Clear(bool AddedOnly)
	{
		if(AddedOnly || !HasMarker())
			m_vAdded.clear();
		else
			m_Begin = m_End = -1;
	}

	std::optional<SDemoSliceSegment> CCutSelection::Pending() const
	{
		if(!HasMarker() || m_First < 0 || m_First >= m_Last)
			return std::nullopt;
		const int Start = m_Begin < 0 ? m_First : m_Begin;
		const int End = m_End < 0 ? m_Last : m_End;
		if(Start >= End)
			return std::nullopt;
		return SDemoSliceSegment{Start, End};
	}

	bool CCutSelection::Add()
	{
		const auto Range = Pending();
		if(!Range || m_vAdded.size() >= MAX_CLIPS)
			return false;
		// 旧剪辑栏按源回放时间顺序合并，重复添加时保留当前选区。
		const auto It = std::lower_bound(m_vAdded.begin(), m_vAdded.end(), *Range, [](const SClip &Clip, const SDemoSliceSegment &Segment) {
			return Clip.m_StartTick < Segment.m_StartTick || (Clip.m_StartTick == Segment.m_StartTick && Clip.m_EndTick < Segment.m_EndTick);
		});
		if(It != m_vAdded.end() && It->m_StartTick == Range->m_StartTick && It->m_EndTick == Range->m_EndTick)
			return false;
		m_vAdded.insert(It, SClip{0, Range->m_StartTick, Range->m_EndTick, {}, true});
		m_Begin = m_End = -1;
		return true;
	}

	void CCutSelection::Remove(size_t Index)
	{
		if(Index < m_vAdded.size())
			m_vAdded.erase(m_vAdded.begin() + Index);
	}

	std::vector<SClip> CCutSelection::ExportClips() const
	{
		if(!m_vAdded.empty())
			return m_vAdded;
		if(const auto Range = Pending())
			return {{0, Range->m_StartTick, Range->m_EndTick, {}, true}};
		return {};
	}

	void CPreview::Reset()
	{
		m_vRanges.clear();
		m_Index = 0;
		m_Finished = false;
	}

	int CPreview::Start(std::vector<SDemoSliceSegment> vRanges)
	{
		Reset();
		if(vRanges.empty() || std::any_of(vRanges.begin(), vRanges.end(), [](const auto &Range) {
			   return Range.m_StartTick < 0 || Range.m_EndTick <= Range.m_StartTick;
		   }))
			return -1;
		m_vRanges = std::move(vRanges);
		return m_vRanges.front().m_StartTick;
	}

	CPreview::SStep CPreview::Advance(int Tick)
	{
		if(!Active() || Tick < m_vRanges[m_Index].m_EndTick)
			return {-1, false};
		const int End = m_vRanges[m_Index++].m_EndTick;
		m_Finished = !Active();
		return m_Finished ? SStep{End, true} : SStep{m_vRanges[m_Index].m_StartTick, false};
	}

	std::string ResolveSource(IStorage &Storage, const char *pFilename, int StorageType)
	{
		char aPath[IO_MAX_PATH_LENGTH];
		IOHANDLE File = Storage.OpenFile(pFilename, IOFLAG_READ, StorageType, aPath, sizeof(aPath));
		if(!File)
			return {};
		io_close(File);
		if(!fs_is_relative_path(aPath))
			return aPath;
		char aDirectory[IO_MAX_PATH_LENGTH];
		return fs_getcwd(aDirectory, sizeof(aDirectory)) ? std::string(aDirectory) + "/" + aPath : std::string();
	}

	std::vector<SDemoSliceSegment> SliceRanges(const std::vector<SDemoSliceSegment> &vRanges, int SourceLastTick)
	{
		auto vSlices = vRanges;
		for(auto &Slice : vSlices)
			if(Slice.m_EndTick < SourceLastTick)
				--Slice.m_EndTick;
		return vSlices;
	}
}
