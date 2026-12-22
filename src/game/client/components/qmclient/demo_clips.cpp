#include "demo_clips.h"

#include <base/fs.h>
#include <base/str.h>

#include <engine/shared/demo_output.h>
#include <engine/shared/json.h>
#include <engine/storage.h>

#include <algorithm>
#include <limits>
#include <locale>
#include <memory>
#include <sstream>
#include <utility>

namespace qm_demo_clips
{
	namespace
	{
		constexpr size_t MAX_HISTORY = 64;
		constexpr size_t MAX_DRAFT_BYTES = 512 * 1024;

		bool ValidPoint(int Tick, int First, int Last)
		{
			return Tick == -1 || (Tick >= First && Tick <= Last);
		}

		std::string DraftPath(const std::string &Source)
		{
			const std::string Path = Source + ".qm-clips.json";
			return Source.empty() || Path.size() + 4 >= IO_MAX_PATH_LENGTH ? std::string() : Path;
		}

		bool ReadInt(const json_value *pObject, const char *pKey, int &Value)
		{
			const auto *pField = json_object_get(pObject, pKey);
			if(!pField || pField->type != json_integer || pField->u.integer < -1 || pField->u.integer >= std::numeric_limits<int>::max())
				return false;
			Value = static_cast<int>(pField->u.integer);
			return true;
		}
	}

	void CClips::Reset(int First, int Last, std::vector<SClip> vClips)
	{
		m_First = First;
		m_Last = Last;
		m_NextId = 1;
		m_State = {};
		m_vUndo.clear();
		m_vRedo.clear();
		m_Revision = 0;
		for(auto &Clip : vClips)
		{
			if(Clip.m_Id <= 0 || Clip.m_Id >= std::numeric_limits<int>::max() - MAX_CLIPS ||
				!ValidPoint(Clip.m_StartTick, First, Last) || !ValidPoint(Clip.m_EndTick, First, Last) ||
				(Clip.m_StartTick >= 0 && Clip.m_EndTick >= 0 && !Clip.Complete()) || Find(Clip.m_Id))
				continue;
			m_NextId = std::max(m_NextId, Clip.m_Id + 1);
			m_State.m_vClips.push_back(std::move(Clip));
			if(m_State.m_vClips.size() == MAX_CLIPS)
				break;
		}
	}

	void CClips::Record()
	{
		if(m_vUndo.size() == MAX_HISTORY)
			m_vUndo.erase(m_vUndo.begin());
		m_vUndo.push_back(m_State);
		m_vRedo.clear();
		++m_Revision;
	}

	bool CClips::Restore(std::vector<SState> &vSource, std::vector<SState> &vDestination)
	{
		if(vSource.empty())
			return false;
		vDestination.push_back(std::move(m_State));
		m_State = std::move(vSource.back());
		vSource.pop_back();
		++m_Revision;
		return true;
	}

	const SClip *CClips::Find(int Id) const
	{
		const auto It = std::find_if(Clips().begin(), Clips().end(), [Id](const SClip &Clip) { return Clip.m_Id == Id; });
		return It == Clips().end() ? nullptr : &*It;
	}

	SClip *CClips::FindMutable(int Id)
	{
		return const_cast<SClip *>(Find(Id));
	}

	void CClips::Select(int Id)
	{
		m_State.m_Selected = Find(Id) ? Id : 0;
	}

	int CClips::Insert(int Start, int End, std::string Name, bool Enabled)
	{
		const int Id = m_NextId++;
		m_State.m_vClips.push_back({Id, Start, End, std::move(Name), Enabled});
		m_State.m_Selected = Id;
		return Id;
	}

	bool CClips::NewClip(int Tick, bool Full)
	{
		if(m_First >= m_Last || Clips().size() >= MAX_CLIPS)
			return false;
		Record();
		Insert(Full ? m_First : std::clamp(Tick, m_First, m_Last - 1), Full ? m_Last : -1, {}, true);
		return true;
	}

	bool CClips::AddRange(int Anchor, int Cursor)
	{
		if(m_First >= m_Last || Clips().size() >= MAX_CLIPS)
			return false;
		const int Start = std::clamp(std::min(Anchor, Cursor), m_First, m_Last);
		const int End = std::clamp(std::max(Anchor, Cursor), m_First, m_Last);
		if(Start == End)
			return false;
		Record();
		Insert(Start, End, {}, true);
		return true;
	}

	bool CClips::SetPoint(bool In, int Tick)
	{
		if(m_First >= m_Last)
			return false;
		Tick = std::clamp(Tick, m_First + !In, m_Last - In);
		if(auto *pClip = FindMutable(Selected()))
		{
			if(In ? pClip->m_StartTick == Tick : pClip->m_EndTick == Tick)
				return false;
			Record();
			if(In)
			{
				pClip->m_StartTick = Tick;
				if(pClip->m_EndTick <= Tick)
					pClip->m_EndTick = -1;
			}
			else
			{
				pClip->m_EndTick = Tick;
				if(pClip->m_StartTick >= Tick)
					pClip->m_StartTick = -1;
			}
		}
		else
		{
			if(Clips().size() >= MAX_CLIPS)
				return false;
			Record();
			Insert(In ? Tick : -1, In ? -1 : Tick, {}, true);
		}
		return true;
	}

	bool CClips::Trim(int Id, bool In, int Tick)
	{
		auto *pClip = FindMutable(Id);
		if(!pClip || !pClip->Complete())
			return false;
		int &Point = In ? pClip->m_StartTick : pClip->m_EndTick;
		Tick = In ? std::clamp(Tick, m_First, pClip->m_EndTick - 1) : std::clamp(Tick, pClip->m_StartTick + 1, m_Last);
		if(Point == Tick)
			return false;
		Record();
		Point = Tick;
		return true;
	}

	bool CClips::Split(int Id, int Tick)
	{
		auto *pClip = FindMutable(Id);
		if(!pClip || !pClip->Complete() || Tick <= pClip->m_StartTick || Tick >= pClip->m_EndTick || Clips().size() >= MAX_CLIPS)
			return false;
		Record();
		const size_t Index = pClip - m_State.m_vClips.data();
		SClip Right{m_NextId++, Tick, pClip->m_EndTick, pClip->m_Name, pClip->m_Enabled};
		pClip->m_EndTick = Tick;
		m_State.m_Selected = Right.m_Id;
		m_State.m_vClips.insert(m_State.m_vClips.begin() + Index + 1, std::move(Right));
		return true;
	}

	bool CClips::Duplicate(int Id)
	{
		const auto *pClip = Find(Id);
		if(!pClip || Clips().size() >= MAX_CLIPS)
			return false;
		Record();
		const auto Position = m_State.m_vClips.begin() + (pClip - m_State.m_vClips.data()) + 1;
		SClip Copy = *pClip;
		Copy.m_Id = m_NextId++;
		m_State.m_Selected = Copy.m_Id;
		m_State.m_vClips.insert(Position, std::move(Copy));
		return true;
	}

	bool CClips::Remove(int Id)
	{
		const auto *pClip = Find(Id);
		if(!pClip)
			return false;
		Record();
		const size_t Index = pClip - m_State.m_vClips.data();
		m_State.m_vClips.erase(m_State.m_vClips.begin() + Index);
		if(Selected() == Id)
			m_State.m_Selected = Clips().empty() ? 0 : Clips()[std::min(Index, Clips().size() - 1)].m_Id;
		return true;
	}

	bool CClips::Move(int Id, int Direction)
	{
		const auto *pClip = Find(Id);
		if(!pClip || (Direction != -1 && Direction != 1))
			return false;
		const int Index = static_cast<int>(pClip - m_State.m_vClips.data());
		const int Next = Index + Direction;
		if(Next < 0 || Next >= static_cast<int>(Clips().size()))
			return false;
		Record();
		std::swap(m_State.m_vClips[Index], m_State.m_vClips[Next]);
		return true;
	}

	bool CClips::Rename(int Id, const char *pName)
	{
		auto *pClip = FindMutable(Id);
		if(!pClip)
			return false;
		char aName[MAX_NAME_BYTES];
		str_utf8_truncate(aName, sizeof(aName), pName, MAX_NAME_BYTES - 1);
		str_sanitize_cc(aName);
		if(pClip->m_Name == aName)
			return false;
		Record();
		pClip->m_Name = aName;
		return true;
	}

	bool CClips::Toggle(int Id)
	{
		auto *pClip = FindMutable(Id);
		if(!pClip)
			return false;
		Record();
		pClip->m_Enabled = !pClip->m_Enabled;
		return true;
	}

	bool CClips::CompleteDrafts()
	{
		if(Summary().m_Incomplete == 0 || m_First >= m_Last)
			return false;
		Record();
		for(auto &Clip : m_State.m_vClips)
		{
			if(!Clip.m_Enabled || Clip.Complete())
				continue;
			Clip.m_StartTick = Clip.m_StartTick >= 0 ? std::min(Clip.m_StartTick, m_Last - 1) : m_First;
			Clip.m_EndTick = Clip.m_EndTick >= 0 ? std::max(Clip.m_EndTick, m_First + 1) : m_Last;
		}
		return true;
	}

	bool CClips::GenerateFromMarkers(std::span<const int> Markers)
	{
		if(m_First >= m_Last)
			return false;
		std::vector<int> vTicks{m_First, m_Last};
		for(int Tick : Markers)
			if(Tick > m_First && Tick < m_Last)
				vTicks.push_back(Tick);
		std::sort(vTicks.begin(), vTicks.end());
		vTicks.erase(std::unique(vTicks.begin(), vTicks.end()), vTicks.end());
		if(vTicks.size() <= 2 || Clips().size() + vTicks.size() - 1 > MAX_CLIPS)
			return false;
		Record();
		for(size_t i = 1; i < vTicks.size(); ++i)
			Insert(vTicks[i - 1], vTicks[i], {}, true);
		return true;
	}

	SSelection CClips::Summary() const
	{
		SSelection Summary;
		for(const auto &Clip : Clips())
		{
			if(!Clip.m_Enabled)
				continue;
			++Summary.m_Enabled;
			if(Clip.Complete())
				Summary.m_Ticks += static_cast<int64_t>(Clip.m_EndTick) - Clip.m_StartTick;
			else
				++Summary.m_Incomplete;
		}
		return Summary;
	}

	std::vector<SDemoSliceSegment> CClips::Ranges() const
	{
		std::vector<SDemoSliceSegment> vRanges;
		for(const auto &Clip : Clips())
			if(Clip.m_Enabled && Clip.Complete())
				vRanges.push_back({Clip.m_StartTick, Clip.m_EndTick});
		return vRanges;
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

	std::string EncodeDraft(const std::vector<SClip> &vClips)
	{
		std::ostringstream Stream;
		Stream.imbue(std::locale::classic());
		Stream << "{\"version\":1,\"clips\":[";
		for(size_t i = 0; i < vClips.size(); ++i)
		{
			const auto &Clip = vClips[i];
			char aEscaped[MAX_NAME_BYTES * 6];
			EscapeJson(aEscaped, sizeof(aEscaped), Clip.m_Name.c_str());
			if(i != 0)
				Stream << ',';
			Stream << "{\"id\":" << Clip.m_Id << ",\"in\":" << Clip.m_StartTick
			       << ",\"out\":" << Clip.m_EndTick << ",\"name\":\"" << aEscaped
			       << "\",\"enabled\":" << JsonBool(Clip.m_Enabled) << '}';
		}
		Stream << "]}\n";
		return Stream.str();
	}

	bool DecodeDraft(const std::string &Json, std::vector<SClip> &vClips)
	{
		if(Json.size() > MAX_DRAFT_BYTES)
			return false;
		const std::unique_ptr<json_value, decltype(&json_value_free)> pRoot(JsonParse(Json.data(), Json.size()), &json_value_free);
		if(!pRoot)
			return false;
		int Version;
		const auto *pClips = json_object_get(pRoot.get(), "clips");
		if(!ReadInt(pRoot.get(), "version", Version) || Version != 1 || !pClips || pClips->type != json_array ||
			pClips->u.array.length > MAX_CLIPS)
			return false;

		std::vector<SClip> vParsed;
		for(const auto *pRow : std::span(pClips->u.array.values, pClips->u.array.length))
		{
			SClip Clip{};
			const auto *pName = json_object_get(pRow, "name");
			const auto *pEnabled = json_object_get(pRow, "enabled");
			if(!ReadInt(pRow, "id", Clip.m_Id) || !ReadInt(pRow, "in", Clip.m_StartTick) || !ReadInt(pRow, "out", Clip.m_EndTick) ||
				!pName || pName->type != json_string || pName->u.string.length >= MAX_NAME_BYTES ||
				!str_utf8_check(pName->u.string.ptr) || !pEnabled || pEnabled->type != json_boolean)
				continue;
			Clip.m_Name = pName->u.string.ptr;
			Clip.m_Enabled = pEnabled->u.boolean != 0;
			vParsed.push_back(std::move(Clip));
		}
		vClips = std::move(vParsed);
		return true;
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

	EDraftLoad LoadDraft(IStorage &Storage, const std::string &Source, std::vector<SClip> &vClips)
	{
		const std::string Path = DraftPath(Source);
		if(Path.empty())
			return EDraftLoad::FAILED;
		bool NotFound = false;
		std::unique_ptr<void, decltype(&io_close)> pFile(io_open_read_regular_checked(Path.c_str(), &NotFound), &io_close);
		if(!pFile)
			return NotFound ? EDraftLoad::MISSING : EDraftLoad::FAILED;
		const int64_t Length = io_length(pFile.get());
		if(Length <= 0 || Length > static_cast<int64_t>(MAX_DRAFT_BYTES))
			return EDraftLoad::FAILED;
		std::string Json(static_cast<size_t>(Length), '\0');
		return io_read(pFile.get(), Json.data(), static_cast<unsigned>(Length)) == Length &&
				       io_error(pFile.get()) == 0 && DecodeDraft(Json, vClips) ?
			       EDraftLoad::LOADED :
			       EDraftLoad::FAILED;
	}

	bool SaveDraft(IStorage &Storage, const std::string &Source, const std::vector<SClip> &vClips)
	{
		const std::string Path = DraftPath(Source);
		if(Path.empty())
			return false;
		const std::string Json = EncodeDraft(vClips);
		demo_output::CTransaction Output;
		if(!Output.Prepare(Storage, Path.c_str()))
			return false;
		IOHANDLE File = Storage.OpenFile(Output.Filename(), IOFLAG_WRITE, IStorage::TYPE_ABSOLUTE);
		if(!File)
			return false;
		const bool Written = io_write(File, Json.data(), static_cast<unsigned>(Json.size())) == Json.size() && io_sync(File) == 0 && io_error(File) == 0;
		const bool Closed = io_close(File) == 0;
		return Written && Closed && Output.Publish();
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
