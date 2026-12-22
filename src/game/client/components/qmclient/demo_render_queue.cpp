#include "demo_render_queue.h"

#include <base/str.h>
#include <base/system.h>

#include <algorithm>
#include <set>
#include <utility>

namespace qm_demo_export
{
	namespace
	{
		constexpr size_t MAX_PREFIX_BYTES = 180;
		constexpr int MAX_NUMBERED_COPIES = 9999;

		struct CPathOrder
		{
			bool operator()(const std::string &Left, const std::string &Right) const
			{
#if defined(CONF_FAMILY_WINDOWS) || defined(CONF_PLATFORM_MACOS)
				return str_utf8_comp_nocase(Left.c_str(), Right.c_str()) < 0;
#else
				return Left < Right;
#endif
			}
		};
	}

	SPlan Plan(const std::vector<SSource> &vSources, const SOptions &Options, const FProbe &Probe)
	{
		if(Options.m_Prefix.size() > MAX_PREFIX_BYTES || !str_valid_filename(Options.m_Prefix.c_str()))
			return {{}, EPlanError::INVALID_NAME};
		if(vSources.empty())
			return {{}, EPlanError::EMPTY_SELECTION};

		SPlan Plan;
		std::set<std::string, CPathOrder> Reserved;
		const bool Numbered = Options.m_Separate || vSources.size() > 1;
		for(size_t i = 0; i < vSources.size(); ++i)
		{
			const auto &Source = vSources[i];
			std::vector<SDemoSliceSegment> vRanges;
			std::vector<const qm_demo_clips::SClip *> vClips;
			for(const auto &Clip : Source.m_vClips)
			{
				if(!Clip.m_Enabled)
					continue;
				if(!Clip.Complete())
					return {{}, EPlanError::INCOMPLETE};
				vClips.push_back(&Clip);
				vRanges.push_back({Clip.m_StartTick, Clip.m_EndTick});
			}
			if(vRanges.empty() && !Source.m_vClips.empty())
				return {{}, EPlanError::EMPTY_SELECTION};

			const size_t Count = Options.m_Separate && !vRanges.empty() ? vRanges.size() : 1;
			for(size_t j = 0; j < Count; ++j)
			{
				std::string Base = Options.m_Prefix;
				if(Numbered)
				{
					char aIndex[32];
					str_format(aIndex, sizeof(aIndex), "_%02zu", vSources.size() > 1 ? i + 1 : j + 1);
					Base += aIndex;
				}
				if(Options.m_UseClipNames && Options.m_Separate && !vClips.empty())
				{
					const auto &Name = vClips[j]->m_Name;
					if(!Name.empty() && str_valid_filename(Name.c_str()) && Options.m_Prefix.size() + Name.size() + 1 <= MAX_PREFIX_BYTES)
						Base = Options.m_Prefix + "_" + Name;
				}
				for(EType Type : {Options.m_Type, EType::DEMO})
				{
					const auto &Directory = Type == EType::VIDEO ? Options.m_VideoDirectory : Options.m_DemoDirectory;
					const auto &Extension = Type == EType::VIDEO ? Options.m_Container : "demo";
					if(Directory.empty() || Extension.empty())
						return {{}, EPlanError::BLOCKED};

					STarget Target{Type, i, {}, {}, {}};
					if(Options.m_Separate && !vRanges.empty())
						Target.m_vRanges.push_back(vRanges[j]);
					else
						Target.m_vRanges = vRanges;
					if(Target.m_vRanges.empty() && Source.m_DefaultRange)
						Target.m_vRanges.push_back(*Source.m_DefaultRange);
					bool Resolved = false;
					for(int Number = 1; Number <= MAX_NUMBERED_COPIES; ++Number)
					{
						Target.m_Name = Number == 1 ? Base : Base + "_" + std::to_string(Number);
						Target.m_Path = Directory;
						if(Target.m_Path.back() != '/')
							Target.m_Path += '/';
						Target.m_Path.append(Target.m_Name).append(".").append(Extension);
						if(Target.m_Path.size() + 16 >= IO_MAX_PATH_LENGTH)
							return {{}, EPlanError::INVALID_NAME};
						if(Reserved.contains(Target.m_Path))
							continue;

						const EPathState Existing = Probe(Target.m_Path, Type);
						if(Existing != EPathState::MISSING && Options.m_Conflict == EConflict::NUMBER)
							continue;
						if(Existing == EPathState::BLOCKED && Options.m_Conflict != EConflict::SKIP)
							return {{}, EPlanError::BLOCKED};
						Target.m_Skip = Existing != EPathState::MISSING && Options.m_Conflict == EConflict::SKIP;
						Target.m_Ask = Existing == EPathState::FILE && Options.m_Conflict == EConflict::ASK;
						Target.m_Replace = Existing == EPathState::FILE && Options.m_Conflict == EConflict::OVERWRITE;
						Reserved.insert(Target.m_Path);
						Resolved = true;
						break;
					}
					if(!Resolved)
						return {{}, EPlanError::BLOCKED};
					Plan.m_vTargets.push_back(std::move(Target));
					if(Type == EType::DEMO || !Options.m_SaveDemo || vRanges.empty())
						break;
				}
			}
		}
		// 每个源的所有视频产物先交给同一个录制任务，回放文件各自进入后台切片。
		std::stable_sort(Plan.m_vTargets.begin(), Plan.m_vTargets.end(), [](const STarget &Left, const STarget &Right) {
			if(Left.m_Source != Right.m_Source)
				return Left.m_Source < Right.m_Source;
			return Left.m_Type < Right.m_Type;
		});
		return Plan;
	}

	bool CDemoRenderQueue::Start(std::vector<STarget> vTargets)
	{
		if(!Done() || vTargets.empty() ||
			std::any_of(vTargets.begin(), vTargets.end(), [](const STarget &Target) { return Target.m_Ask; }))
			return false;
		m_vTargets.clear();
		m_vResults.clear();
		m_Current = 0;
		for(auto &Target : vTargets)
		{
			if(Target.m_Skip)
				m_vResults.push_back({std::move(Target.m_Path), EResult::SKIPPED, {}});
			else
				m_vTargets.push_back(std::move(Target));
		}
		return true;
	}

	std::span<const STarget> CDemoRenderQueue::Next() const
	{
		if(Done())
			return {};
		const auto &First = m_vTargets[m_Current];
		size_t End = m_Current + 1;
		if(First.m_Type == EType::VIDEO)
		{
			while(End < m_vTargets.size() && m_vTargets[End].m_Type == EType::VIDEO && m_vTargets[End].m_Source == First.m_Source)
				++End;
		}
		return std::span(m_vTargets).subspan(m_Current, End - m_Current);
	}

	bool CDemoRenderQueue::Complete(std::vector<SResult> vResults)
	{
		const auto NextTargets = Next();
		if(NextTargets.empty() || vResults.size() != NextTargets.size())
			return false;
		for(size_t i = 0; i < vResults.size(); ++i)
			if(vResults[i].m_Path != NextTargets[i].m_Path)
				return false;
		m_Current += vResults.size();
		for(auto &Result : vResults)
			m_vResults.push_back(std::move(Result));
		return true;
	}

	void CDemoRenderQueue::Cancel()
	{
		while(!Done())
			m_vResults.push_back({m_vTargets[m_Current++].m_Path, EResult::CANCELED, {}});
	}
}
