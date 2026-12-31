#ifndef ENGINE_GFX_FRAME_STREAM_H
#define ENGINE_GFX_FRAME_STREAM_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace graphics_memory
{
	// 最新帧提交后只约束前一帧。图形线程归还空闲时，主线程可读取新输入，
	// 同时 GPU 正在处理最新帧。帧槽回转、重建和切换同步路径后不追等旧工作。
	class CFrameOverlap
	{
		size_t m_Slot = 0;
		uint64_t m_Submission = 0;

	public:
		template<typename TSlots, typename TPending>
		[[nodiscard]] std::optional<size_t> Submit(bool Limit, const TSlots &Slots, size_t Current, TPending &&Pending)
		{
			if(!Limit)
			{
				m_Submission = 0;
				return std::nullopt;
			}
			const size_t Previous = std::exchange(m_Slot, Current);
			const uint64_t Ticket = std::exchange(m_Submission, Pending(Slots[Current]));
			if(!Ticket || !m_Submission || Previous == Current || Previous >= Slots.size() || Pending(Slots[Previous]) != Ticket)
				return std::nullopt;
			return Previous;
		}
	};

	// 同一页由两端向中间写入。顶点保持连续，常量偏移单独对齐，动态描述符始终能覆盖完整声明范围。
	struct SStreamCursor
	{
		size_t m_Capacity;
		size_t m_VertexEnd = 0;
		size_t m_UniformBegin = m_Capacity;
		size_t m_UniformEnd = 0;
		size_t m_VertexFlushed = 0;
		size_t m_UniformFlushed = m_Capacity;

		std::optional<size_t> Reserve(size_t Bytes, size_t UniformRange, size_t Alignment)
		{
			if(!Bytes || !Alignment || (Alignment & (Alignment - 1)) || Bytes > m_UniformBegin - m_VertexEnd)
				return std::nullopt;
			if(UniformRange == 0)
			{
				// 顶点和传输数据均从页首追加，先检查填充量，避免地址向上取整时溢出。
				const size_t Padding = (size_t{0} - m_VertexEnd) & (Alignment - 1);
				if(Padding > m_UniformBegin - m_VertexEnd - Bytes)
					return std::nullopt;
				const size_t Start = m_VertexEnd + Padding;
				m_VertexEnd = Start + Bytes;
				return Start;
			}
			if(Bytes > UniformRange || UniformRange > m_Capacity)
				return std::nullopt;
			const size_t Start = std::min(m_UniformBegin - Bytes, m_Capacity - UniformRange) & ~(Alignment - 1);
			if(Start < m_VertexEnd)
				return std::nullopt;
			m_UniformBegin = Start;
			if(!m_UniformEnd)
				m_UniformEnd = Start + Bytes;
			return Start;
		}
	};

	enum class EPageUse
	{
		NORMAL,
		TEXTURE_UPDATE,
	};

	// 每个录制线程独占一组映射页。提交后只有对应帧槽完成才可归还给其他帧。
	template<typename TAllocation>
	class CFrameStream
	{
		struct SPage
		{
			TAllocation m_Allocation;
			SStreamCursor m_Cursor;
			uint64_t m_LastFrame = 0;
			bool m_ContinueUpdates = false;

			explicit SPage(size_t Capacity) :
				m_Cursor{Capacity} {}
		};
		// 普通上传页在提交前仍可继续追加数据。被保留的页提交后只读，多个帧槽可同时引用。
		struct SSharedPage
		{
			struct SSlice
			{
				uint64_t m_Key;
				uint32_t m_Offset;
				uint32_t m_Bytes;
			};
			std::array<SSlice, 4> m_aSlices{};
			size_t m_NumSlices = 0;
			std::optional<size_t> m_Recording;
			std::unique_ptr<SPage> m_pPage;
			uint64_t m_Readers = 0;
			bool m_Used = false;

			bool Idle() const { return m_pPage && !m_Used && !m_Readers; }
		};
		using TPages = std::vector<std::unique_ptr<SPage>>;
		struct SBatch
		{
			TPages m_vPages;
			uint64_t m_Frame = 0;
		};
		std::vector<SBatch> m_vSubmitted;
		TPages m_vRecording;
		// 常规页放在紧凑前缀，超大页放在尾部。普通申请和释放均不扫描大页。
		TPages m_vIdle;
		// 常规预算装不下的动态纹理最多缓存一页，覆盖 3840×2160 RGBA 上传。
		// 初次加载的大图不占用这个位置，主动回收和内存不足时一并释放。
		static constexpr size_t UPDATE_CACHE_LIMIT = 32 * 1024 * 1024;
		std::unique_ptr<SPage> m_pIdleUpdate;
		size_t m_StandardCount = 0;
		size_t m_Count = 0;
		size_t m_FirstDirty = 0;
		size_t m_Spare = 0;
		size_t m_IdleBudget;
		size_t m_IdleBytes = 0;
		// 最多四页，共 1 MiB，计入原有闲置预算。没有保留数据的线程不扫描这些槽。
		std::array<SSharedPage, 4> m_aShared{};
		size_t m_SharedCount = 0;

		std::unique_ptr<SPage> TakeIdle(size_t Index)
		{
			auto pPage = std::move(m_vIdle[Index]);
			if(Index < m_StandardCount)
			{
				--m_StandardCount;
				if(Index != m_StandardCount)
					m_vIdle[Index] = std::move(m_vIdle[m_StandardCount]);
				Index = m_StandardCount;
			}
			if(Index + 1 != m_vIdle.size())
				m_vIdle[Index] = std::move(m_vIdle.back());
			m_vIdle.pop_back();
			m_IdleBytes -= pPage->m_Cursor.m_Capacity;
			return pPage;
		}

		std::unique_ptr<SPage> FindIdle(size_t Capacity)
		{
			if(Capacity == PAGE_SIZE)
				return m_StandardCount ? TakeIdle(m_StandardCount - 1) : nullptr;
			if(m_pIdleUpdate && m_pIdleUpdate->m_Cursor.m_Capacity == Capacity)
				return std::move(m_pIdleUpdate);
			for(size_t i = m_vIdle.size(); i > m_StandardCount; --i)
				if(m_vIdle[i - 1]->m_Cursor.m_Capacity == Capacity)
					return TakeIdle(i - 1);
			return nullptr;
		}

		void RecyclePage(std::unique_ptr<SPage> pPage, uint64_t Frame)
		{
			// 预算只作用于栅栏完成的闲置内存，大图上传不会挤掉在途帧或限制单次上传。
			const size_t Size = pPage->m_Cursor.m_Capacity;
			if(Frame)
				pPage->m_LastFrame = Frame;
			if(Size > m_IdleBudget - m_IdleBytes)
			{
				if(pPage->m_ContinueUpdates && (!m_pIdleUpdate || m_pIdleUpdate->m_LastFrame < pPage->m_LastFrame))
					std::swap(m_pIdleUpdate, pPage);
				if(pPage)
					--m_Count;
				return;
			}
			m_IdleBytes += Size;
			m_vIdle.push_back(std::move(pPage));
			if(Size == PAGE_SIZE)
			{
				if(m_StandardCount + 1 < m_vIdle.size())
					std::swap(m_vIdle[m_StandardCount], m_vIdle.back());
				++m_StandardCount;
			}
		}

		void Recycle(TPages &vPages, uint64_t Frame)
		{
			for(auto &pPage : vPages)
				RecyclePage(std::move(pPage), Frame);
			vPages.clear();
		}

		void SubmitShared(size_t Slot, uint64_t Frame)
		{
			bool Transferred = false;
			for(auto &Page : m_aShared)
			{
				if(!Page.m_Used)
					continue;
				if(Page.m_Recording)
				{
					Page.m_pPage = std::move(m_vRecording[*Page.m_Recording]);
					Page.m_Recording.reset();
					Transferred = true;
				}
				Page.m_pPage->m_LastFrame = Frame;
				Page.m_Readers |= uint64_t{1} << Slot;
				Page.m_Used = false;
			}
			if(Transferred)
				std::erase(m_vRecording, nullptr);
		}

	public:
		static constexpr size_t PAGE_SIZE = 256 * 1024;
		explicit CFrameStream(size_t SlotCount, size_t IdleBudget = static_cast<size_t>(-1)) :
			m_vSubmitted(SlotCount), m_IdleBudget(IdleBudget) {}
		CFrameStream(CFrameStream &&) noexcept = default;
		CFrameStream(const CFrameStream &) = delete;

		template<typename TAllocate>
		TAllocation *Reserve(size_t Bytes, size_t Range, size_t Alignment, size_t &Offset, TAllocate &&Allocate, EPageUse Use = EPageUse::NORMAL)
		{
			if(!m_vRecording.empty())
			{
				auto &Page = *m_vRecording.back();
				if(auto Start = Page.m_Cursor.Reserve(Bytes, Range, Alignment))
				{
					Offset = *Start;
					return &Page.m_Allocation;
				}
				// 大块几何或纹理可能暂时占满新页。在前页中保留一个剩余空间较大的候选，
				// 不遍历历史分配，也不改变先前返回的地址或 GPU 命令顺序。
				if(m_Spare + 1 < m_vRecording.size())
				{
					auto &Spare = *m_vRecording[m_Spare];
					if(auto Start = Spare.m_Cursor.Reserve(Bytes, Range, Alignment))
					{
						m_FirstDirty = std::min(m_FirstDirty, m_Spare);
						Offset = *Start;
						return &Spare.m_Allocation;
					}
				}
			}
			// 按标准页的整数倍分档。大小浮动的几何不反复分配，小请求不会长期占用大页。
			if(!Bytes || Bytes > static_cast<size_t>(-1) - (PAGE_SIZE - 1))
				return nullptr;
			const size_t Capacity = (Bytes + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
			SStreamCursor Cursor{Capacity};
			const auto Start = Cursor.Reserve(Bytes, Range, Alignment);
			if(!Start)
				return nullptr;
			// 先确保记录可以发布。分配失败时，空闲链和计数仍描述同一组页。
			if(m_vRecording.size() == m_vRecording.capacity())
				m_vRecording.reserve(std::max<size_t>(4, m_vRecording.size() * 2));
			auto pPage = FindIdle(Capacity);
			if(!pPage)
			{
				if(m_Count == m_vIdle.capacity())
					m_vIdle.reserve(std::max<size_t>(4, m_Count * 2));
				pPage = std::make_unique<SPage>(Capacity);
				if(!Allocate(pPage->m_Allocation, Capacity))
					return nullptr;
				++m_Count;
			}
			if(m_vRecording.size() > 1)
			{
				const auto Space = [](const SStreamCursor &Value) { return Value.m_UniformBegin - Value.m_VertexEnd; };
				if(Space(m_vRecording.back()->m_Cursor) > Space(m_vRecording[m_Spare]->m_Cursor))
					m_Spare = m_vRecording.size() - 1;
			}
			pPage->m_Cursor = Cursor;
			pPage->m_ContinueUpdates = Use == EPageUse::TEXTURE_UPDATE && Capacity > PAGE_SIZE && Capacity <= UPDATE_CACHE_LIMIT;
			Offset = *Start;
			m_vRecording.push_back(std::move(pPage));
			return &m_vRecording.back()->m_Allocation;
		}

		// 命中直接借用已提交的只读区间，不重新映射或刷新。未命中时仍走正常分配。
		const TAllocation *Reuse(uint64_t Key, size_t Bytes, size_t &Offset)
		{
			if(!Key || !m_SharedCount)
				return nullptr;
			for(auto &Page : m_aShared)
			{
				for(size_t i = 0; i < Page.m_NumSlices; ++i)
				{
					const auto &Slice = Page.m_aSlices[i];
					if(Slice.m_Key != Key || Slice.m_Bytes != Bytes)
						continue;
					Page.m_Used = true;
					Offset = Slice.m_Offset;
					return &(Page.m_Recording ? m_vRecording[*Page.m_Recording] : Page.m_pPage)->m_Allocation;
				}
			}
			return nullptr;
		}

		// 仅在刚刚成功写入的顶点分配上调用。引用区间必须完全落在原页的顶点区域内。
		template<typename TMatches>
		void Remember(uint64_t Key, size_t Bytes, size_t Offset, TMatches &&Matches)
		{
			if(!Key || !Bytes || m_vRecording.empty() || m_vSubmitted.size() > 64)
				return;
			size_t Index = m_vRecording.size() - 1;
			if(!Matches(m_vRecording[Index]->m_Allocation))
			{
				if(Index == m_Spare || !Matches(m_vRecording[m_Spare]->m_Allocation))
					return;
				Index = m_Spare;
			}
			const auto &Cursor = m_vRecording[Index]->m_Cursor;
			if(Cursor.m_Capacity != PAGE_SIZE || Offset > Cursor.m_VertexEnd || Bytes > Cursor.m_VertexEnd - Offset)
				return;

			SSharedPage *pFree = nullptr;
			SSharedPage *pOldest = nullptr;
			const typename SSharedPage::SSlice Slice{Key, static_cast<uint32_t>(Offset), static_cast<uint32_t>(Bytes)};
			for(auto &Page : m_aShared)
			{
				if(Page.m_Recording == Index)
				{
					if(Page.m_NumSlices < Page.m_aSlices.size())
						Page.m_aSlices[Page.m_NumSlices++] = Slice;
					return;
				}
				if(!Page.m_NumSlices)
					pFree = &Page;
				else if(Page.Idle() && (!pOldest || Page.m_pPage->m_LastFrame < pOldest->m_pPage->m_LastFrame))
					pOldest = &Page;
			}
			if(pFree && PAGE_SIZE <= m_IdleBudget - m_IdleBytes)
			{
				m_IdleBytes += PAGE_SIZE;
				++m_SharedCount;
			}
			else if(pOldest)
			{
				pFree = pOldest;
				RecyclePage(std::move(pFree->m_pPage), 0);
			}
			else
				return;
			pFree->m_Recording = Index;
			pFree->m_Used = true;
			pFree->m_aSlices[0] = Slice;
			pFree->m_NumSlices = 1;
		}

		template<typename TWrite>
		void FlushWrites(TWrite &&Write)
		{
			// 截图和读像素可能在一帧内提交多次。先前上传的单帧几何仍可被后续命令引用。
			for(size_t i = m_FirstDirty; i < m_vRecording.size(); ++i)
			{
				auto &Page = *m_vRecording[i];
				auto &Cursor = Page.m_Cursor;
				if(Cursor.m_VertexEnd > Cursor.m_VertexFlushed)
				{
					Write(Page.m_Allocation, Cursor.m_VertexFlushed, Cursor.m_VertexEnd - Cursor.m_VertexFlushed);
					Cursor.m_VertexFlushed = Cursor.m_VertexEnd;
				}
				if(Cursor.m_UniformBegin < Cursor.m_UniformFlushed)
				{
					Write(Page.m_Allocation, Cursor.m_UniformBegin, std::min(Cursor.m_UniformEnd, Cursor.m_UniformFlushed) - Cursor.m_UniformBegin);
					Cursor.m_UniformFlushed = Cursor.m_UniformBegin;
				}
			}
			if(!m_vRecording.empty())
				m_FirstDirty = m_vRecording.size() - 1;
		}

		void Submit(size_t Slot, uint64_t Frame)
		{
			if(m_SharedCount)
				SubmitShared(Slot, Frame);
			m_FirstDirty = m_Spare = 0;
			if(m_vRecording.empty())
				return;
			// 整个批次只标一次帧号。完成时本来就要归还每一页，再写入各自的闲置时间。
			auto &Batch = m_vSubmitted[Slot];
			Batch.m_Frame = Frame;
			m_vRecording.swap(Batch.m_vPages);
		}

		void Complete(size_t Slot)
		{
			if(m_SharedCount)
			{
				for(auto &Page : m_aShared)
					Page.m_Readers &= ~(uint64_t{1} << Slot);
			}
			auto &Batch = m_vSubmitted[Slot];
			Recycle(Batch.m_vPages, Batch.m_Frame);
			Batch.m_Frame = 0;
		}

		void DiscardRecording()
		{
			// 丢弃本帧未提交的引用。已经交给其他帧槽的读操作仍须等各自的完成信号。
			if(m_SharedCount)
			{
				for(auto &Page : m_aShared)
				{
					Page.m_Used = false;
					if(!Page.m_Recording)
						continue;
					Page = {};
					m_IdleBytes -= PAGE_SIZE;
					--m_SharedCount;
				}
			}
			Recycle(m_vRecording, 0);
			m_FirstDirty = m_Spare = 0;
		}

		// 常规回收分摊到多帧，分配失败时允许立即释放所有空闲页。
		size_t Trim(uint64_t Before, size_t Limit)
		{
			size_t Released = 0;
			if(Limit && m_pIdleUpdate && m_pIdleUpdate->m_LastFrame < Before)
			{
				m_pIdleUpdate.reset();
				--m_Count;
				++Released;
			}
			for(size_t i = m_vIdle.size(); i && Released < Limit; --i)
			{
				if(m_vIdle[i - 1]->m_LastFrame >= Before)
					continue;
				TakeIdle(i - 1);
				--m_Count;
				++Released;
			}
			if(m_SharedCount && Released < Limit)
			{
				for(auto &Page : m_aShared)
				{
					if(!Page.Idle() || Page.m_pPage->m_LastFrame >= Before)
						continue;
					Page = {};
					m_IdleBytes -= PAGE_SIZE;
					--m_SharedCount;
					--m_Count;
					if(++Released == Limit)
						break;
				}
			}
			return Released;
		}
	};
}

#endif
