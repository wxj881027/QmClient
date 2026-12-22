#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_DEMO_CLIPS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_DEMO_CLIPS_H

#include <engine/demo.h>

#include <cstdint>
#include <span>
#include <string>
#include <vector>

class IStorage;

namespace qm_demo_clips
{
	constexpr int MAX_CLIPS = 512;
	constexpr int MAX_NAME_BYTES = 96;

	inline int64_t ToCentiseconds(int64_t Ticks, int TickSpeed)
	{
		return Ticks * 100 / TickSpeed;
	}

	// 编辑器和视频使用半开区间，未设置的端点为 -1。
	struct SClip
	{
		int m_Id;
		int m_StartTick;
		int m_EndTick;
		std::string m_Name;
		bool m_Enabled;

		bool Complete() const { return m_StartTick >= 0 && m_EndTick > m_StartTick; }
	};

	struct SSelection
	{
		int m_Enabled = 0;
		int m_Incomplete = 0;
		int64_t m_Ticks = 0;
	};

	class CClips
	{
		struct SState
		{
			std::vector<SClip> m_vClips;
			int m_Selected = 0;
		};

		SState m_State;
		std::vector<SState> m_vUndo;
		std::vector<SState> m_vRedo;
		int m_First = 0;
		int m_Last = 0;
		int m_NextId = 1;
		uint64_t m_Revision = 0;

		void Record();
		bool Restore(std::vector<SState> &vSource, std::vector<SState> &vDestination);
		int Insert(int Start, int End, std::string Name, bool Enabled);
		SClip *FindMutable(int Id);

	public:
		void Reset(int First, int Last, std::vector<SClip> vClips = {});
		int First() const { return m_First; }
		int Last() const { return m_Last; }
		uint64_t Revision() const { return m_Revision; }
		const std::vector<SClip> &Clips() const { return m_State.m_vClips; }
		int Selected() const { return m_State.m_Selected; }
		const SClip *Find(int Id) const;
		void Select(int Id);
		bool CanUndo() const { return !m_vUndo.empty(); }
		bool CanRedo() const { return !m_vRedo.empty(); }
		bool Undo() { return Restore(m_vUndo, m_vRedo); }
		bool Redo() { return Restore(m_vRedo, m_vUndo); }
		bool NewClip(int Tick, bool Full = false);
		bool AddRange(int Anchor, int Cursor);
		bool SetPoint(bool In, int Tick);
		bool Trim(int Id, bool In, int Tick);
		bool Split(int Id, int Tick);
		bool Duplicate(int Id);
		bool Remove(int Id);
		bool Move(int Id, int Direction);
		bool Rename(int Id, const char *pName);
		bool Toggle(int Id);
		bool CompleteDrafts();
		bool GenerateFromMarkers(std::span<const int> Markers);
		SSelection Summary() const;
		std::vector<SDemoSliceSegment> Ranges() const;
	};

	// 播放顺序来自操作开始时的片段快照。跳转与暂停由播放器负责。
	class CPreview
	{
		std::vector<SDemoSliceSegment> m_vRanges;
		size_t m_Index = 0;
		bool m_Finished = false;

	public:
		struct SStep
		{
			int m_Tick;
			bool m_Stop;
		};

		void Reset();
		int Start(std::vector<SDemoSliceSegment> vRanges);
		bool Active() const { return m_Index < m_vRanges.size(); }
		bool Finished() const { return m_Finished; }
		// m_Tick 为 -1 时继续播放当前片段。
		SStep Advance(int Tick);
	};

	enum class EDraftLoad
	{
		MISSING,
		LOADED,
		FAILED,
	};

	std::string EncodeDraft(const std::vector<SClip> &vClips);
	bool DecodeDraft(const std::string &Json, std::vector<SClip> &vClips);
	std::string ResolveSource(IStorage &Storage, const char *pFilename, int StorageType);
	EDraftLoad LoadDraft(IStorage &Storage, const std::string &Source, std::vector<SClip> &vClips);
	bool SaveDraft(IStorage &Storage, const std::string &Source, const std::vector<SClip> &vClips);

	// 文件裁剪的引擎接口含末 tick。源末帧只在出点到达源末时保留。
	std::vector<SDemoSliceSegment> SliceRanges(const std::vector<SDemoSliceSegment> &vRanges, int SourceLastTick);
}

#endif
