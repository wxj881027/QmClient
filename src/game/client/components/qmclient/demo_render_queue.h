#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_DEMO_RENDER_QUEUE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_DEMO_RENDER_QUEUE_H

#include "demo_clips.h"

#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace qm_demo_export
{
	enum class EType
	{
		VIDEO,
		DEMO,
	};

	enum class EConflict
	{
		NUMBER,
		OVERWRITE,
		SKIP,
		ASK,
	};

	enum class EPathState
	{
		MISSING,
		FILE,
		BLOCKED,
	};

	struct SSource
	{
		std::string m_Path;
		std::string m_Name;
		int m_LastTick = -1;
		std::vector<qm_demo_clips::SClip> m_vClips;
		std::optional<SDemoSliceSegment> m_DefaultRange = std::nullopt;
	};

	struct SOptions
	{
		EType m_Type = EType::VIDEO;
		EConflict m_Conflict = EConflict::NUMBER;
		bool m_Separate = false;
		bool m_SaveDemo = false;
		bool m_UseClipNames = false;
		std::string m_Prefix;
		std::string m_VideoDirectory;
		std::string m_DemoDirectory;
		std::string m_Container;
	};

	struct STarget
	{
		EType m_Type;
		size_t m_Source;
		std::string m_Name;
		std::string m_Path;
		std::vector<SDemoSliceSegment> m_vRanges;
		bool m_Skip = false;
		bool m_Ask = false;
		bool m_Replace = false;
	};

	using FProbe = std::function<EPathState(const std::string &, EType)>;

	enum class EPlanError
	{
		NONE,
		INVALID_NAME,
		EMPTY_SELECTION,
		INCOMPLETE,
		BLOCKED,
	};

	struct SPlan
	{
		std::vector<STarget> m_vTargets;
		EPlanError m_Error = EPlanError::NONE;
	};

	SPlan Plan(const std::vector<SSource> &vSources, const SOptions &Options, const FProbe &Probe);

	enum class EResult
	{
		SAVED,
		CAMERA_FAILED,
		FAILED,
		SKIPPED,
		CANCELED,
	};

	struct SResult
	{
		std::string m_Path;
		EResult m_Result;
		std::string m_Error;
	};

	class CDemoRenderQueue
	{
		std::vector<STarget> m_vTargets;
		std::vector<SResult> m_vResults;
		size_t m_Current = 0;

	public:
		bool Start(std::vector<STarget> vTargets);
		std::span<const STarget> Next() const;
		bool Complete(std::vector<SResult> vResults);
		void Cancel();
		bool Done() const { return m_Current == m_vTargets.size(); }
		size_t Total() const { return m_vTargets.size() + (m_vResults.size() - m_Current); }
		const std::vector<SResult> &Results() const { return m_vResults; }
	};
}

#endif
