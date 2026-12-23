#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_DEMO_CLIPS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_DEMO_CLIPS_H

#include <engine/demo.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

class IStorage;

namespace qm_demo_clips
{
	constexpr int MAX_CLIPS = 512;

	inline int64_t ToCentiseconds(int64_t Ticks, int TickSpeed)
	{
		return Ticks * 100 / TickSpeed;
	}

	// 导出队列使用半开区间。
	struct SClip
	{
		int m_Id;
		int m_StartTick;
		int m_EndTick;
		std::string m_Name;
		bool m_Enabled;

		bool Complete() const { return m_StartTick >= 0 && m_EndTick > m_StartTick; }
	};

	// 当前起止点只用于预览。点击添加后才进入剪辑列表，未添加任何片段时可直接导出当前选区。
	class CCutSelection
	{
		int m_First = 0;
		int m_Last = 0;
		int m_Begin = -1;
		int m_End = -1;
		std::vector<SClip> m_vAdded;

	public:
		void Reset(int First, int Last);
		int First() const { return m_First; }
		int Last() const { return m_Last; }
		int Begin() const { return m_Begin; }
		int End() const { return m_End; }
		bool HasMarker() const { return m_Begin >= 0 || m_End >= 0; }
		void SetPoint(bool In, int Tick);
		void Clear(bool AddedOnly);
		std::optional<SDemoSliceSegment> Pending() const;
		bool Add();
		void Remove(size_t Index);
		const std::vector<SClip> &Added() const { return m_vAdded; }
		std::vector<SClip> ExportClips() const;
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

	std::string ResolveSource(IStorage &Storage, const char *pFilename, int StorageType);

	// 文件裁剪的引擎接口含末 tick。源末帧只在出点到达源末时保留。
	std::vector<SDemoSliceSegment> SliceRanges(const std::vector<SDemoSliceSegment> &vRanges, int SourceLastTick);
}

#endif
