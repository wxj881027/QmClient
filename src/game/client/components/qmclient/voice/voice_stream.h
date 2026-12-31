#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_VOICE_VOICE_STREAM_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_VOICE_VOICE_STREAM_H

#include "voice_utils.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <span>

namespace VoiceUtils
{
	// SDL 录音流锁保护待取批次，工作线程拿走整批后解锁处理。回调只在工作线程
	// 来不及取走四个完整帧时暂存前三帧，正常的格式转换和编码仍在工作线程。
	class CVoiceCaptureBuffer
	{
	public:
		static constexpr int MAX_FRAMES = 3;
		static constexpr int FRAME_BYTES = VOICE_FRAME_SAMPLES * sizeof(int16_t);
		using TFrame = std::array<int16_t, VOICE_FRAME_SAMPLES>;

	private:
		std::array<std::array<TFrame, MAX_FRAMES>, 2> m_aaBatches{};
		int m_WriteBatch = 0;
		int m_Count = 0;
		std::atomic<bool> m_Ready{false};

		template<typename TSource>
		void ReadFrames(TSource &Source, int AvailableBytes)
		{
			while(m_Count < MAX_FRAMES && AvailableBytes >= FRAME_BYTES)
			{
				if(!Source.Read(m_aaBatches[m_WriteBatch][m_Count].data()))
				{
					Source.Clear();
					return;
				}
				++m_Count;
				AvailableBytes -= FRAME_BYTES;
			}
			if(AvailableBytes >= FRAME_BYTES)
				Source.Clear();
		}

	public:
		// 工作线程可在流锁外查询，空闲时无需反复访问 SDL。
		bool Ready() const { return m_Ready.load(std::memory_order_acquire); }

		// 以下操作均持有同一录音流锁，或在关闭录音流后执行。
		template<typename TSource>
		void OnInput(TSource &Source)
		{
			const int Available = Source.Available();
			const bool Overflow = Available >= (MAX_FRAMES - m_Count + 1) * FRAME_BYTES;
			if(Overflow)
				ReadFrames(Source, Available);
			m_Ready.store(m_Count > 0 || (!Overflow && Available >= FRAME_BYTES), std::memory_order_release);
		}

		// 返回的采样由工作线程独占，直到下一次 Take。仅测电平时清除松键期间的残帧。
		template<typename TSource>
		std::span<TFrame> Take(TSource &Source, bool MeterOnly)
		{
			ReadFrames(Source, Source.Available());
			if(MeterOnly)
				Source.Clear();
			auto Frames = std::span(m_aaBatches[m_WriteBatch]).first(m_Count);
			m_WriteBatch ^= 1;
			Reset();
			return Frames;
		}

		void Reset()
		{
			m_Count = 0;
			m_Ready.store(false, std::memory_order_release);
		}
	};

	// 一个 peer 只有一个解码线程和一个 SDL 回调。发布完整帧后才可读，读完最后
	// 一个采样后才允许复用。读写索引按无符号整型回绕，容量必须整除回绕周期。
	class CVoicePlaybackQueue
	{
		struct SFrame
		{
			std::array<int16_t, VOICE_FRAME_SAMPLES> m_aPcm;
			int m_Samples;
			float m_LeftGain;
			float m_RightGain;
		};

	public:
		static constexpr uint32_t CAPACITY = 8;

	private:
		static_assert((CAPACITY & (CAPACITY - 1)) == 0);
		static_assert(std::atomic<uint32_t>::is_always_lock_free);
		std::array<SFrame, CAPACITY> m_aFrames{};
		std::atomic<uint32_t> m_Write{0};
		std::atomic<uint32_t> m_Read{0};
		int m_ReadPos = 0;

	public:
		// 仅生产者调用。满时不运行解码器，失败时不发布半帧。
		uint32_t Queued() const
		{
			return m_Write.load(std::memory_order_relaxed) - m_Read.load(std::memory_order_acquire);
		}

		template<typename TFill>
		bool TryWrite(float LeftGain, float RightGain, TFill &&Fill)
		{
			const uint32_t Write = m_Write.load(std::memory_order_relaxed);
			if(Write - m_Read.load(std::memory_order_acquire) >= CAPACITY)
				return false;
			auto &Frame = m_aFrames[Write % CAPACITY];
			const int Samples = Fill(Frame.m_aPcm.data());
			if(Samples <= 0 || Samples > VOICE_FRAME_SAMPLES)
				return false;
			Frame.m_Samples = Samples;
			Frame.m_LeftGain = LeftGain;
			Frame.m_RightGain = RightGain;
			m_Write.store(Write + 1, std::memory_order_release);
			return true;
		}

		// 仅消费者调用。按连续区间累加，保留每个声部独立取整、总和最后限幅的规则。
		void MixInto(std::span<int32_t> Output, int Channels)
		{
			if(Channels != 1 && Channels != 2)
				return;
			const uint32_t Start = m_Read.load(std::memory_order_relaxed);
			const uint32_t End = m_Write.load(std::memory_order_acquire);
			uint32_t Read = Start;
			while(Read != End && Output.size() >= static_cast<size_t>(Channels))
			{
				const auto &Frame = m_aFrames[Read % CAPACITY];
				const auto *pIn = Frame.m_aPcm.data() + m_ReadPos;
				const int Count = static_cast<int>(std::min<size_t>(Frame.m_Samples - m_ReadPos, Output.size() / Channels));
				if(Channels == 1)
				{
					const float Gain = 0.5f * (Frame.m_LeftGain + Frame.m_RightGain);
					for(int i = 0; i < Count; ++i)
						Output[i] += static_cast<int32_t>(pIn[i] * Gain);
				}
				else
				{
					for(int i = 0; i < Count; ++i)
					{
						Output[2 * i] += static_cast<int32_t>(pIn[i] * Frame.m_LeftGain);
						Output[2 * i + 1] += static_cast<int32_t>(pIn[i] * Frame.m_RightGain);
					}
				}
				Output = Output.subspan(Count * Channels);
				m_ReadPos += Count;
				if(m_ReadPos == Frame.m_Samples)
				{
					m_ReadPos = 0;
					++Read;
				}
			}
			if(Read != Start)
				m_Read.store(Read, std::memory_order_release);
		}

		// 下列操作只允许在持有输出流锁或已停止回调时执行。
		void ClearExclusive()
		{
			m_Read.store(m_Write.load(std::memory_order_relaxed), std::memory_order_release);
			m_ReadPos = 0;
		}

		void DropOldestIfFullExclusive()
		{
			if(Queued() == CAPACITY)
			{
				m_Read.store(m_Read.load(std::memory_order_relaxed) + 1, std::memory_order_release);
				m_ReadPos = 0;
			}
		}
	};

	// 压缩包和解码游标只归语音工作线程。元数据连续放置，起播复用已有的回绕序号比较。
	class CVoiceJitterBuffer
	{
	public:
		static constexpr int CAPACITY = 32;
		struct SPacket
		{
			std::array<uint8_t, VOICE_MAX_PAYLOAD> m_aData;
			int m_Size;
			float m_LeftGain;
			float m_RightGain;
		};

	private:
		std::array<SPacket, CAPACITY> m_aPackets{};
		std::array<uint8_t, CAPACITY> m_aValid{};
		std::array<uint16_t, CAPACITY> m_aSeq{};
		int m_Count = 0;
		uint16_t m_Next = 0;
		bool m_Started = false;
		bool m_Overrun = false;

		const SPacket *Find(uint16_t Seq) const
		{
			const int Slot = Seq % CAPACITY;
			return m_aValid[Slot] && m_aSeq[Slot] == Seq ? &m_aPackets[Slot] : nullptr;
		}

	public:
		int Queued() const { return m_Count; }
		void Clear()
		{
			m_aValid.fill(0);
			m_Count = 0;
			m_Next = 0;
			m_Started = false;
			m_Overrun = false;
		}

		bool Push(uint16_t Seq, std::span<const uint8_t> Data, float LeftGain, float RightGain)
		{
			if(Data.empty() || Data.size() > VOICE_MAX_PAYLOAD || (m_Started && VoiceSeqLess(Seq, m_Next)))
				return false;
			const int Slot = Seq % CAPACITY;
			if(m_aValid[Slot])
			{
				// 迟到的旧包不能覆盖同槽的新包，重复包也不重复计入丢包率。
				if(VoiceSeqDelta(Seq, m_aSeq[Slot]) <= 0)
					return false;
				if(m_Started && m_aSeq[Slot] == m_Next)
					m_Overrun = true;
			}
			else
				++m_Count;
			auto &Packet = m_aPackets[Slot];
			std::copy(Data.begin(), Data.end(), Packet.m_aData.begin());
			Packet.m_Size = static_cast<int>(Data.size());
			Packet.m_LeftGain = LeftGain;
			Packet.m_RightGain = RightGain;
			m_aSeq[Slot] = Seq;
			m_aValid[Slot] = 1;
			return true;
		}

		bool Ready(int TargetFrames)
		{
			if(!m_Count)
				return false;
			if(!m_Started)
				return SeedVoiceJitterStartSeq(m_Count, TargetFrames, false, 0, m_aValid.data(), m_aSeq.data(), CAPACITY, m_Started, m_Next);

			// 抖动窗口已经覆盖待读包时，从仍保留的最早序号继续，避免为被覆盖的
			// 整段积压反复合成丢包帧。普通缺口仍按原条件走 FEC 或 PLC。
			if(m_Overrun || (!Current() && !Following()))
			{
				uint16_t First;
				if(!FindMinLiveVoiceSeq(m_aValid.data(), m_aSeq.data(), CAPACITY, First))
					return false;
				if(m_Overrun || VoiceSeqDelta(First, m_Next) >= CAPACITY)
					m_Next = First;
				m_Overrun = false;
			}
			return true;
		}

		const SPacket *Current() const { return m_Started ? Find(m_Next) : nullptr; }
		const SPacket *Following() const { return m_Started ? Find(static_cast<uint16_t>(m_Next + 1)) : nullptr; }

		void Advance()
		{
			if(!m_Started || m_Count == 0)
				return;
			if(Current())
			{
				m_aValid[m_Next % CAPACITY] = 0;
				--m_Count;
			}
			++m_Next;
		}
	};
}

#endif
