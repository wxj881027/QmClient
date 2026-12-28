#ifndef ENGINE_GFX_FRAME_STREAM_H
#define ENGINE_GFX_FRAME_STREAM_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace graphics_memory
{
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

	// 每个录制线程独占一组映射页。提交后只有对应帧槽完成才可归还给其他帧。
	template<typename TAllocation>
	class CFrameStream
	{
		struct SPage
		{
			TAllocation m_Allocation;
			SStreamCursor m_Cursor;
			uint64_t m_LastFrame = 0;

			explicit SPage(size_t Capacity) :
				m_Cursor{Capacity} {}
		};
		using TPages = std::vector<std::unique_ptr<SPage>>;
		std::vector<TPages> m_vSubmitted;
		TPages m_vRecording;
		TPages m_vIdle;
		size_t m_Count = 0;
		size_t m_FirstDirty = 0;
		size_t m_IdleBudget;
		size_t m_IdleBytes = 0;

		void Recycle(TPages &vPages)
		{
			for(auto &pPage : vPages)
			{
				// 预算只作用于栅栏完成的闲置内存，大图上传不会挤掉在途帧或限制单次上传。
				const size_t Size = pPage->m_Cursor.m_Capacity;
				if(Size > m_IdleBudget - m_IdleBytes)
				{
					--m_Count;
					continue;
				}
				m_IdleBytes += Size;
				m_vIdle.push_back(std::move(pPage));
			}
			vPages.clear();
		}

	public:
		static constexpr size_t PAGE_SIZE = 256 * 1024;
		explicit CFrameStream(size_t SlotCount, size_t IdleBudget = static_cast<size_t>(-1)) :
			m_vSubmitted(SlotCount), m_IdleBudget(IdleBudget) {}
		CFrameStream(CFrameStream &&) noexcept = default;
		CFrameStream(const CFrameStream &) = delete;

		template<typename TAllocate>
		TAllocation *Reserve(size_t Bytes, size_t Range, size_t Alignment, size_t &Offset, TAllocate &&Allocate)
		{
			if(!m_vRecording.empty())
			{
				auto &Page = *m_vRecording.back();
				if(auto Start = Page.m_Cursor.Reserve(Bytes, Range, Alignment))
				{
					Offset = *Start;
					return &Page.m_Allocation;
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
			std::unique_ptr<SPage> pPage;
			for(size_t i = m_vIdle.size(); i != 0; --i)
			{
				const size_t Size = m_vIdle[i - 1]->m_Cursor.m_Capacity;
				if(Size == Capacity)
				{
					std::swap(m_vIdle[i - 1], m_vIdle.back());
					pPage = std::move(m_vIdle.back());
					m_IdleBytes -= Size;
					m_vIdle.pop_back();
					break;
				}
			}
			if(!pPage)
			{
				if(m_Count == m_vIdle.capacity())
					m_vIdle.reserve(std::max<size_t>(4, m_Count * 2));
				pPage = std::make_unique<SPage>(Capacity);
				if(!Allocate(pPage->m_Allocation, Capacity))
					return nullptr;
				++m_Count;
			}
			pPage->m_Cursor = Cursor;
			Offset = *Start;
			m_vRecording.push_back(std::move(pPage));
			return &m_vRecording.back()->m_Allocation;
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
			for(auto &pPage : m_vRecording)
				pPage->m_LastFrame = Frame;
			m_vRecording.swap(m_vSubmitted[Slot]);
			m_FirstDirty = 0;
		}

		void Complete(size_t Slot) { Recycle(m_vSubmitted[Slot]); }
		void DiscardRecording()
		{
			Recycle(m_vRecording);
			m_FirstDirty = 0;
		}

		// 常规回收分摊到多帧，分配失败时允许立即释放所有空闲页。
		size_t Trim(uint64_t Before, size_t Limit)
		{
			size_t Released = 0;
			for(size_t i = m_vIdle.size(); i && Released < Limit; --i)
			{
				if(m_vIdle[i - 1]->m_LastFrame >= Before)
					continue;
				std::swap(m_vIdle[i - 1], m_vIdle.back());
				m_IdleBytes -= m_vIdle.back()->m_Cursor.m_Capacity;
				m_vIdle.pop_back();
				--m_Count;
				++Released;
			}
			return Released;
		}
	};
}

#endif
