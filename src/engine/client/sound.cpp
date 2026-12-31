/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "sound.h"

#include "audio_sdl3.h"
#include "sound_buffer.h"

#include <base/dbg.h>
#include <base/hash_ctxt.h>
#include <base/log.h>
#include <base/math.h>
#include <base/mem.h>
#include <base/str.h>
#include <base/time.h>

#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/shared/jobs.h>
#include <engine/storage.h>

#include <SDL3/SDL.h>

#if defined(CONF_VIDEORECORDER)
#include <engine/shared/video.h>
#endif
extern "C" {
#include <opusfile.h>
#include <wavpack.h>
}

#include <algorithm>
#include <array>
#include <bit>
#include <bitset>
#include <cinttypes>
#include <cmath>
#include <cstdio> // SEEK_*
#include <cstring>
#include <limits>
#include <new>
#include <utility>

static constexpr int SAMPLE_INDEX_USED = -2;
static constexpr int SAMPLE_INDEX_FULL = -1;

// 调试开关来自全局配置，由主线程发布给后台音效加载任务。
static std::atomic<bool> s_DebugSoundLoads = false;

namespace
{
	// 状态锁串行化写入，回调只发布首尾两个标记，不需要等待无锁预检的读者。
	class CPlaybackBatch
	{
		std::atomic<uint64_t> &m_Published;
		uint64_t m_Revision;

	public:
		explicit CPlaybackBatch(std::atomic<uint64_t> &Published) :
			m_Published(Published), m_Revision(Published.load(std::memory_order_relaxed))
		{
			// 声部也会在取块时自然结束。嵌套的撤销由最外层一次发布。
			if(!m_Revision)
				return;
			if(++m_Revision == 0)
				++m_Revision;
			m_Published.store(0, std::memory_order_release);
		}
		CPlaybackBatch(const CPlaybackBatch &) = delete;
		CPlaybackBatch &operator=(const CPlaybackBatch &) = delete;
		~CPlaybackBatch()
		{
			if(m_Revision)
				m_Published.store(m_Revision, std::memory_order_release);
		}
		uint64_t Revision() const { return m_Revision; }
	};
}

void CSound::ReleaseVoiceLocked(int VoiceId)
{
	auto &Voice = m_aVoices[VoiceId];
	if(!Voice.m_pSample)
		return;
	m_aSampleVoices[Voice.m_pSample->m_Index].Remove(VoiceId);
	m_ActiveVoices.Remove(VoiceId);
	InvalidateVoiceLocked(VoiceId);
	Voice.Release();
	m_ActiveVoiceCount.store(m_ActiveVoiceCount.load(std::memory_order_relaxed) - 1, std::memory_order_release);
}

unsigned CSound::AdvanceVoice(int VoiceId, unsigned Frames)
{
	auto &Voice = m_aVoices[VoiceId];
	const auto &Sample = *Voice.m_pSample;
	if(Sample.m_NumFrames <= 0 || Voice.m_Tick < 0 || Voice.m_Tick > Sample.m_NumFrames)
	{
		ReleaseVoiceLocked(VoiceId);
		return 0;
	}
	const unsigned Remaining = static_cast<unsigned>(Sample.m_NumFrames - Voice.m_Tick);
	if(Frames < Remaining)
	{
		Voice.m_Tick += static_cast<int>(Frames);
		PublishVoiceTickLocked(VoiceId);
		return Frames;
	}

	if((Voice.m_Flags & ISound::FLAG_LOOP) && Sample.m_LoopStart >= 0 && Sample.m_LoopStart < Sample.m_NumFrames)
	{
		const unsigned Period = static_cast<unsigned>(Sample.m_NumFrames - Sample.m_LoopStart);
		// 显式拖到结尾时保留原来下一块才开始的行为。自然循环则用本块余下的帧继续播放。
		Voice.m_Tick = Sample.m_LoopStart;
		if(Remaining && Frames > Remaining)
			Voice.m_Tick += static_cast<int>((Frames - Remaining) % Period);
		PublishVoiceTickLocked(VoiceId);
	}
	else
		ReleaseVoiceLocked(VoiceId);
	return Remaining;
}

CSound::SMixBlock CSound::CaptureBlock(unsigned Frames, vec2 Listener)
{
	if(m_ActiveVoiceCount.load(std::memory_order_acquire) == 0)
		return {{}, Frames, vec2(0, 0), 0};

	const int MasterVol = m_SoundVolume.load(std::memory_order_relaxed);
	size_t Count = 0;
	// 一次取走本块的播放区间。此后允许控制线程复用声部，混音完成时无需回写。
	const CLockScope LockScope(m_SoundLock);
	const CPlaybackBatch Publish(m_PlaybackRevision);
	if(++m_ReadSerial == 0)
		++m_ReadSerial;
	for(int Id = m_ActiveVoices.Next(); Id >= 0; Id = m_ActiveVoices.Next(Id + 1))
	{
		auto &Voice = m_aVoices[Id];
		CSample *pSample = Voice.m_pSample;
		const int StartTick = Voice.m_Tick;
		const unsigned Length = AdvanceVoice(Id, Frames);
		if(!Length || !MasterVol || !Voice.m_Vol || !Voice.m_pChannel->m_Vol)
			continue;

		const unsigned LoopFrames = Length < Frames && Voice.m_pSample ? static_cast<unsigned>(pSample->m_NumFrames - pSample->m_LoopStart) : 0;
		const int Channels = pSample->m_Channels;
		pSample->m_LastRead = m_ReadSerial;
		auto &Source = m_aMixVoices[Count++];
		Source = {pSample->m_pData.get() + StartTick * Channels, Length, LoopFrames, Channels, *Voice.m_pChannel, static_cast<const CVoiceSettings &>(Voice)};
		// 只投影本块的副本。与声场衰减使用同一个听者位置，镜头跳转不会读到上一帧的视差。
		if(Voice.m_Projection)
			Source.m_Settings.m_Position = Voice.m_Projection->WorldPosition(Voice.m_Position, Listener);
	}
	if(Count)
		m_ReadingBlock.store(m_ReadSerial, std::memory_order_release);
	return {{m_aMixVoices, Count}, Frames, Listener, MasterVol};
}

namespace
{
	struct SVoiceField
	{
		float m_RangeX;
		float m_DeltaX;
		float m_Falloff;

		void Apply(int &Left, int &Right, bool Pan) const
		{
			if(m_RangeX == 0.0f)
			{
				Left = Right = 0;
				return;
			}
			if(Pan)
			{
				// 先平移声像、取整，再做衰减。不同音量不能共用取整后的结果。
				auto &Side = m_DeltaX > 0 ? Left : Right;
				Side = ((m_RangeX - absolute(m_DeltaX)) * Side) / m_RangeX;
			}
			Left *= m_Falloff;
			Right *= m_Falloff;
		}
	};

	SVoiceField ProjectVoiceField(const CVoiceSettings &Voice, vec2 Listener)
	{
		const vec2 Delta = Voice.m_Position - Listener;
		if(Voice.m_Shape == ISound::SHAPE_CIRCLE)
		{
			const float Radius = Voice.m_Circle.m_Radius;
			const float Dist = length(Delta);
			if(!(Dist < Radius))
				return {};
			const float Start = Radius * Voice.m_Falloff;
			const float Falloff = Dist > Start ? (Radius - Dist) / (Radius - Start) : 1.0f;
			return {Radius, Delta.x, Falloff * Falloff};
		}
		if(Voice.m_Shape == ISound::SHAPE_RECTANGLE)
		{
			const vec2 Distance(absolute(Delta.x), absolute(Delta.y));
			const vec2 Half(Voice.m_Rectangle.m_Width / 2.0f, Voice.m_Rectangle.m_Height / 2.0f);
			if(!(Distance.x < Half.x && Distance.y < Half.y))
				return {};
			const vec2 Start = Half * Voice.m_Falloff;
			const float X = Distance.x > Start.x ? (Half.x - Distance.x) / (Half.x - Start.x) : 1.0f;
			const float Y = Distance.y > Start.y ? (Half.y - Distance.y) / (Half.y - Start.y) : 1.0f;
			return {Half.x, Delta.x, X * Y};
		}
		return {};
	}

	bool SameVoiceField(const CVoiceSettings &A, const CVoiceSettings &B)
	{
		if(A.m_Position != B.m_Position || A.m_Shape != B.m_Shape || A.m_Falloff != B.m_Falloff)
			return false;
		if(A.m_Shape == ISound::SHAPE_CIRCLE)
			return A.m_Circle.m_Radius == B.m_Circle.m_Radius;
		return A.m_Shape == ISound::SHAPE_RECTANGLE && A.m_Rectangle.m_Width == B.m_Rectangle.m_Width &&
		       A.m_Rectangle.m_Height == B.m_Rectangle.m_Height;
	}

	// 块内声部快照与听者位置固定。叠在同一处的声音共用声场，音量、声像开关和采样仍逐项应用。
	class CVoiceFields
	{
		struct SEntry
		{
			const CVoiceSettings *m_pVoice;
			SVoiceField m_Field;
		};
		std::array<SEntry, 32> m_aEntries;
		uint32_t m_Used = 0;

	public:
		SVoiceField Get(const CVoiceSettings &Voice, vec2 Listener)
		{
			const uint32_t Key = std::bit_cast<uint32_t>(Voice.m_Position.x) * 0x9e3779b9u +
					     std::bit_cast<uint32_t>(Voice.m_Position.y) * 0x85ebca6bu;
			const unsigned Slot = Key >> 27;
			const uint32_t Bit = uint32_t{1} << Slot;
			auto &Entry = m_aEntries[Slot];
			if(!(m_Used & Bit) || !SameVoiceField(*Entry.m_pVoice, Voice))
			{
				Entry = {&Voice, ProjectVoiceField(Voice, Listener)};
				m_Used |= Bit;
			}
			return Entry.m_Field;
		}
	};
}

std::span<const CSound::SMixRun> CSound::PrepareMixRuns(const SMixBlock &Block)
{
	CVoiceFields Fields;
	unsigned Count = 0;
	bool CanShare = true;
	for(unsigned i = 0; i < Block.m_Voices.size(); ++i)
	{
		const auto &Source = Block.m_Voices[i];
		const auto &Voice = Source.m_Settings;
		int VolumeR = round_truncate(Source.m_Channel.m_Vol * (Voice.m_Vol / 255.0f));
		int VolumeL = VolumeR;

		if((Voice.m_Flags & ISound::FLAG_POS) && Source.m_Channel.m_Pan)
		{
			const auto Field = Block.m_Voices.size() == 1 ? ProjectVoiceField(Voice, Block.m_Listener) : Fields.Get(Voice, Block.m_Listener);
			Field.Apply(VolumeL, VolumeR, !(Voice.m_Flags & ISound::FLAG_NO_PANNING));
		}

		// 静音和范围外的声部已经推进，不读取它们的 PCM。
		if(VolumeL == 0 && VolumeR == 0)
			continue;
		m_aMixRuns[Count++] = {i, VolumeL, VolumeR};
		CanShare &= static_cast<unsigned>(VolumeL) <= 255 && static_cast<unsigned>(VolumeR) <= 255;
	}

	if(!CanShare || Count < 2 ||
		(Count == 2 && Block.m_Voices[m_aMixRuns[0].m_Source].m_pData != Block.m_Voices[m_aMixRuns[1].m_Source].m_pData))
		return {m_aMixRuns, Count};

	// 增益在声场、平移和取整之后才相加。即使所有声部同相满幅，任意部分和也在 int 范围内，
	// 可先按同一采样合并增益。超出常规增益的通道已在上面退回原顺序。
	static_assert(int64_t{NUM_VOICES} * 255 * -int64_t{std::numeric_limits<short>::min()} <= std::numeric_limits<int>::max());
	static_assert(NUM_VOICES <= std::numeric_limits<uint16_t>::max());
	// 同一份只读 PCM 可以登记在多个槽位，同一槽位也可以交错播放多个起点。
	// 只在当前快照内按实际读段查找；混音结束后，地址不能再充当缓存键。
	static_assert(std::has_single_bit(static_cast<unsigned>(NUM_VOICES)));
	std::array<uint16_t, 2 * NUM_VOICES> aByPcm;
	const unsigned Capacity = std::bit_ceil(2u * Count);
	const unsigned Shift = 32u - static_cast<unsigned>(std::bit_width(Capacity - 1));
	std::fill_n(aByPcm.begin(), Capacity, uint16_t{0});
	unsigned Unique = 0;
	for(unsigned i = 0; i < Count; ++i)
	{
		const auto Run = m_aMixRuns[i];
		const auto &Source = Block.m_Voices[Run.m_Source];
		const auto Offset = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(Source.m_pData) / sizeof(short));
		unsigned Slot = (Offset * 2654435769u) >> Shift;
		bool Shared = false;
		// 限制探测次数。碰撞过多只会少合并，不丢声部，也不在回调中回扫整张表。
		for(unsigned Probe = 0; Probe < 8; ++Probe)
		{
			auto &Previous = aByPcm[Slot];
			if(!Previous)
			{
				Previous = static_cast<uint16_t>(Unique + 1);
				break;
			}
			auto &Target = m_aMixRuns[Previous - 1];
			const auto &Other = Block.m_Voices[Target.m_Source];
			if(Source.m_pData == Other.m_pData && Source.m_Frames == Other.m_Frames &&
				Source.m_LoopFrames == Other.m_LoopFrames && Source.m_Channels == Other.m_Channels)
			{
				Target.m_Left += Run.m_Left;
				Target.m_Right += Run.m_Right;
				Shared = true;
				break;
			}
			Slot = (Slot + 1) & (Capacity - 1);
		}
		if(!Shared)
			m_aMixRuns[Unique++] = Run;
	}
	return {m_aMixRuns, Unique};
}

namespace
{
	struct SPcmRead
	{
		const short *m_pData;
		int m_Left;
		int m_Right;
	};

	// 每段的通道数在编译时固定。单声道同时供给左右两侧，双声道读取各自的交错采样。
	// 相邻声部共用一次输出读写，逐声部累加后才限幅或缩放。
	template<bool Add, unsigned FirstChannels, unsigned SecondChannels = FirstChannels, size_t Count, typename TWrite>
	void MixPcm(const int *pMix, unsigned Begin, unsigned Frames, const std::array<SPcmRead, Count> &aReads, const TWrite &Write)
	{
		static_assert(Count == 1 || Count == 2);
		for(unsigned i = 0; i < Frames; ++i)
		{
			const unsigned Frame = Begin + i;
			int Left = Add ? pMix[2 * Frame] : 0;
			int Right = Add ? pMix[2 * Frame + 1] : 0;
			const auto Accumulate = [&](const SPcmRead &Read, unsigned Channels) {
				Left += Read.m_pData[Channels * i] * Read.m_Left;
				Right += Read.m_pData[Channels * i + Channels - 1] * Read.m_Right;
			};
			Accumulate(aReads[0], FirstChannels);
			if constexpr(Count == 2)
				Accumulate(aReads[1], SecondChannels);
			Write(Frame, Left, Right);
		}
	}
}

template<bool Add, typename TWrite>
void CSound::MixVoice(const int *pMix, const SMixBlock &Block, const SMixRun &Run, const SMixRun *pNext, const TWrite &Write)
{
	const auto &Source = Block.m_Voices[Run.m_Source];
	unsigned Begin = 0;
	const auto Mix = [&](unsigned Length, const auto &aReads) {
		if(Source.m_Channels == 1)
			MixPcm<Add, 1>(pMix, Begin, Length, aReads, Write);
		else
			MixPcm<Add, 2>(pMix, Begin, Length, aReads, Write);
		Begin += Length;
	};
	const SPcmRead First{Source.m_pData, Run.m_Left, Run.m_Right};
	if(pNext)
	{
		const auto &Other = Block.m_Voices[pNext->m_Source];
		const std::array aReads{First, SPcmRead{Other.m_pData, pNext->m_Left, pNext->m_Right}};
		if(Source.m_Channels == Other.m_Channels)
			Mix(Source.m_Frames, aReads);
		else if(Source.m_Channels == 1)
			MixPcm<Add, 1, 2>(pMix, 0, Source.m_Frames, aReads, Write);
		else
			MixPcm<Add, 2, 1>(pMix, 0, Source.m_Frames, aReads, Write);
		return;
	}
	Mix(Source.m_Frames, std::array{First});
	if(!Source.m_LoopFrames)
		return;

	// 第一段恰好抵达样本末尾，从循环起点继续填满本块，不按设备分块插入静音。
	const short *pEnd = Source.m_pData + Source.m_Frames * Source.m_Channels;
	const short *pLoop = pEnd - Source.m_LoopFrames * Source.m_Channels;
	unsigned Remaining = Block.m_Frames - Source.m_Frames;
	if(Source.m_LoopFrames == 1)
	{
		const int L = pLoop[0] * Run.m_Left;
		const int R = pLoop[Source.m_Channels - 1] * Run.m_Right;
		for(unsigned i = Begin; i < Block.m_Frames; ++i)
			Write(i, (Add ? pMix[2 * i] : 0) + L, (Add ? pMix[2 * i + 1] : 0) + R);
		return;
	}
	const std::array Loop{SPcmRead{pLoop, Run.m_Left, Run.m_Right}};
	while(Remaining)
	{
		const unsigned Length = std::min(Remaining, Source.m_LoopFrames);
		Mix(Length, Loop);
		Remaining -= Length;
	}
}

size_t CSound::MixBlock(short *pFinalOut, const SMixBlock &Block)
{
	const unsigned Frames = Block.m_Frames;
	unsigned Written = 0;
	int *pMix = m_pMixBuffer.get();
	const auto Runs = PrepareMixRuns(Block);
	// 居中单声道只需做一次主音量转换，再把结果写到左右两侧。
	if(Runs.size() == 1)
	{
		const auto &Run = Runs.front();
		const auto &Source = Block.m_Voices[Run.m_Source];
		if(!Source.m_LoopFrames && Source.m_Channels == 1 && Run.m_Left == Run.m_Right)
		{
			for(unsigned i = 0; i < Source.m_Frames; ++i)
			{
				const short Sample = QmSoundMixSample(Source.m_pData[i] * Run.m_Left, Block.m_MasterVolume);
				pFinalOut[2 * i] = pFinalOut[2 * i + 1] = Sample;
			}
			m_ReadingBlock.store(0, std::memory_order_release);
			std::fill(pFinalOut + Source.m_Frames * 2, pFinalOut + Frames * 2, short{0});
			return 1;
		}
	}

	unsigned Converted = 0;
	for(size_t i = 0; i < Runs.size(); ++i)
	{
		const auto &Run = Runs[i];
		const auto &Source = Block.m_Voices[Run.m_Source];
		const unsigned End = Source.m_LoopFrames ? Frames : Source.m_Frames;
		// 相同长度的连续段可以一起读到末尾。跨循环边界的声部仍单独分段。
		const SMixRun *pNext = nullptr;
		if(!Source.m_LoopFrames && i + 1 < Runs.size())
		{
			const auto &Other = Block.m_Voices[Runs[i + 1].m_Source];
			if(!Other.m_LoopFrames && Other.m_Frames == Source.m_Frames)
				pNext = &Runs[++i];
		}
		// 第一段直接覆盖，后续声部只有超出已写范围时才补零。
		if(Written && End > Written)
			std::fill(pMix + Written * 2, pMix + End * 2, 0);
		const auto Mix = [&](const auto &Write) {
			if(Written)
				MixVoice<true>(pMix, Block, Run, pNext, Write);
			else
				MixVoice<false>(pMix, Block, Run, pNext, Write);
		};
		if(i + 1 == Runs.size())
		{
			// 最后一组累加完直接写声卡或录像缓冲，不把最终整数和写回再读出。
			Mix([pFinalOut, Master = Block.m_MasterVolume](unsigned Frame, int Left, int Right) {
				pFinalOut[2 * Frame] = QmSoundMixSample(Left, Master);
				pFinalOut[2 * Frame + 1] = QmSoundMixSample(Right, Master);
			});
			Converted = End;
		}
		else
		{
			Mix([pMix](unsigned Frame, int Left, int Right) {
				pMix[2 * Frame] = Left;
				pMix[2 * Frame + 1] = Right;
			});
		}
		Written = std::max(Written, End);
	}

	// 此后只读混音缓冲，控制线程可以回收本块撤销的 PCM。
	if(!Block.m_Voices.empty())
		m_ReadingBlock.store(0, std::memory_order_release);
	// 最后一组先结束时，较长声部的尾段仍在整数缓冲里。
	for(unsigned i = Converted * 2; i < Written * 2; ++i)
		pFinalOut[i] = QmSoundMixSample(pMix[i], Block.m_MasterVolume);
	std::fill(pFinalOut + Written * 2, pFinalOut + Frames * 2, short{0});
	return Runs.size();
}

bool CSound::MixFrames(short *pFinalOut, unsigned Frames, vec2 Listener)
{
	// 声卡和录像共用一个时间轴。容量只限制单块工作量，不能截断录像请求的尾部。
	const CLockScope MixScope(m_MixLock);
	if(!m_pMixBuffer)
	{
		std::fill_n(pFinalOut, static_cast<size_t>(Frames) * 2, short{0});
		return false;
	}
	bool HasInput = false;
	while(Frames > 0)
	{
		const unsigned Chunk = std::min(Frames, m_MaxFrames);
		HasInput |= MixBlock(pFinalOut, CaptureBlock(Chunk, Listener)) != 0;
		pFinalOut += Chunk * 2;
		Frames -= Chunk;
	}
	return HasInput;
}

void CSound::Mix(short *pFinalOut, unsigned Frames)
{
	MixFrames(pFinalOut, Frames, m_ListenerPosition.load(std::memory_order_relaxed));
}

void CSound::FillAudioStream(SDL_AudioStream *pStream, int AdditionalAmount)
{
	// 一次设备请求可能拆成多块。全程用同一对听者坐标，音量和声部控制仍可逐块生效。
	const vec2 Listener = m_ListenerPosition.load(std::memory_order_relaxed);
	bool FoundSignal = false;
	const bool Filled = FillSdlPlaybackAudioStream(pStream, AdditionalAmount, 2, m_pCallbackBuffer.get(), m_MaxFrames,
		[this, &FoundSignal, Listener](int16_t *pBuffer, int Frames) {
			if(!MixFrames(pBuffer, Frames, Listener))
				return;
			// 仅检查到第一段非静音数据，回调内不写日志、不保存采样。
			if(!FoundSignal && !m_HasSignal.load(std::memory_order_relaxed))
				FoundSignal = std::any_of(pBuffer, pBuffer + Frames * 2, [](int16_t Sample) { return Sample != 0; });
		});
	if(Filled)
	{
		if(FoundSignal)
			m_HasSignal.store(true, std::memory_order_relaxed);
		// 按完成回调的时刻计时。主线程可能隔几秒才轮到设备检查。
		m_LastFeedAt.store(time_get_impl(), std::memory_order_relaxed);
	}
}

static void SDLCALL SdlCallback(void *pUser, SDL_AudioStream *pStream, int AdditionalAmount, int TotalAmount)
{
	if(AdditionalAmount <= 0)
		return;
	static_cast<CSound *>(pUser)->FillAudioStream(pStream, AdditionalAmount);
}

int CSound::Init()
{
	m_pGraphics = Kernel()->RequestInterface<IEngineGraphics>();
	m_pStorage = Kernel()->RequestInterface<IStorage>();
	log_info("audio/device", "enabled=%d volume=%d game=%d game_volume=%d music=%d mute_inactive=%d mix_hz=%d buffer=%d voice=%d mic_muted=%d",
		g_Config.m_SndEnable, g_Config.m_SndVolume, g_Config.m_SndGame, g_Config.m_SndGameVolume, g_Config.m_SndMusic, g_Config.m_SndNonactiveMute, g_Config.m_SndRate, g_Config.m_SndBufferSize, g_Config.m_QmVoiceEnable, g_Config.m_QmVoiceMicMute);
	if(g_Config.m_SndEnable)
	{
		UpdateVolume();
		char aBufferSize[16];
		str_format(aBufferSize, sizeof(aBufferSize), "%d", g_Config.m_SndBufferSize);
		SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, aBufferSize);
	}
	return InitPlayback(g_Config.m_SndEnable != 0, g_Config.m_SndRate, g_Config.m_SndBufferSize);
}

bool CSound::PrepareMixBuffers(unsigned MaxFrames)
{
	// 设备启动前分配并清零，回调只借用固定容量。两块都成功后才发布。
	if(MaxFrames == 0 || MaxFrames > std::numeric_limits<int>::max() / (2 * sizeof(short)))
		return false;
	auto pMix = std::unique_ptr<int[]>(new(std::nothrow) int[MaxFrames * 2]{});
	auto pCallback = std::unique_ptr<short[]>(new(std::nothrow) short[MaxFrames * 2]{});
	if(!pMix || !pCallback)
		return false;

	const CLockScope MixScope(m_MixLock);
	const CLockScope LockScope(m_SoundLock);
	m_pMixBuffer = std::move(pMix);
	m_pCallbackBuffer = std::move(pCallback);
	if(m_MaxFrames != MaxFrames)
	{
		// 定位容差取决于块大小，旧容差不能沿用到新设备。
		const CPlaybackBatch Publish(m_PlaybackRevision);
		for(int Id = m_ActiveVoices.Next(); Id >= 0; Id = m_ActiveVoices.Next(Id + 1))
			m_aPlaybackCursors[Id].m_Revision.store(0, std::memory_order_release);
	}
	m_MaxFrames = MaxFrames;
	return true;
}

int CSound::InitPlayback(bool Enabled, int Rate, int BufferSize)
{
	m_SoundEnabled = false;
	m_DevicePaused = false;
	m_PlaybackTime = 0;
	// Initialize sample indices. We always need them to load sounds in
	// the editor even if sound is disabled or failed to be enabled.
	{
		const CLockScope MixScope(m_MixLock);
		const CLockScope LockScope(m_SoundLock);
		if(Enabled)
			m_MixingRate.store(Rate, std::memory_order_relaxed);
		m_FirstFreeSampleIndex = 0;
		StopAllLocked();
		for(int i = 0; i < NUM_SAMPLES; ++i)
		{
			m_aSamples[i].m_Index = i;
			m_aSamples[i].m_NextFreeSampleIndex = i + 1 == NUM_SAMPLES ? SAMPLE_INDEX_FULL : i + 1;
			m_aSamples[i].m_pData = nullptr;
			m_aSamples[i].m_LastRead = 0;
		}
	}

	if(!Enabled)
		return 0;

	// The spec given to SDL_OpenAudioDeviceStream is the app's side of the stream: the
	// callback has to produce data at this rate and SDL resamples it for the device.
	m_AudioSpec.freq = Rate;
	m_AudioSpec.format = SDL_AUDIO_S16;
	m_AudioSpec.channels = 2;

	// 设备周期由 SDL 和玩家设置决定。这里仅为单次填充及录像预留上限。
	unsigned MaxFrames = BufferSize > 0 ? 2u * static_cast<unsigned>(BufferSize) : 0u;
#if defined(CONF_VIDEORECORDER)
	MaxFrames = std::max(MaxFrames, 2048u);
#endif
	if(!PrepareMixBuffers(MaxFrames))
	{
		log_error("sound", "Unable to allocate audio buffers");
		return -1;
	}
	// 设备暂不可用时仍加载音效，待 SDL 初始化或耳机连接成功后直接播放。
	m_SoundEnabled = true;
	m_DeviceChanged.store(true, std::memory_order_relaxed);
	UpdateDevice(time_get());
	return 0;
}

bool SDLCALL CSound::HandleAudioDeviceEvent(void *pUser, SDL_Event *pEvent)
{
	if((pEvent->type == SDL_EVENT_AUDIO_DEVICE_ADDED || pEvent->type == SDL_EVENT_AUDIO_DEVICE_REMOVED || pEvent->type == SDL_EVENT_AUDIO_DEVICE_FORMAT_CHANGED) && !pEvent->adevice.recording)
	{
		auto *pSound = static_cast<CSound *>(pUser);
		// 事件可能来自其他线程，设备销毁和重开只在主线程进行。
		if(pEvent->type == SDL_EVENT_AUDIO_DEVICE_REMOVED)
		{
			auto Removed = pEvent->adevice.which;
			pSound->m_LogicalDevice.compare_exchange_strong(Removed, 0, std::memory_order_relaxed);
		}
		pSound->m_DeviceChanged.store(true, std::memory_order_release);
	}
	return true;
}

bool CSound::OpenDevice()
{
	dbg_assert(m_pDevice == nullptr, "Audio device already open");

	// The stream is opened paused, so the callback cannot run before the buffers exist
	m_pDevice = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &m_AudioSpec, SdlCallback, this);
	if(m_pDevice == nullptr)
		return false;

	const auto Device = SDL_GetAudioStreamDevice(m_pDevice);
	if(!Device)
	{
		CloseDevice();
		return false;
	}
	m_LogicalDevice.store(Device, std::memory_order_relaxed);
	m_LastFeedAt.store(-1, std::memory_order_relaxed);
	m_HasSignal.store(false, std::memory_order_relaxed);
	m_ReportedFeed = false;
	m_ReportedSignal = false;
	if(!m_DevicePaused && !SDL_ResumeAudioStreamDevice(m_pDevice))
	{
		CloseDevice();
		return false;
	}
	SDL_AudioSpec Spec{};
	int Frames = 0;
	SDL_GetAudioDeviceFormat(Device, &Spec, &Frames);
	m_FeedStarted = time_get_impl();
	m_FeedPeriod = 0;
	SetFeedPeriod(Spec.freq, Frames, m_FeedStarted);
	log_info("audio/device", "Default playback opened: driver='%s' device=%u format=%dch@%dHz frames=%d", SDL_GetCurrentAudioDriver(), Device, Spec.channels, Spec.freq, Frames);
	return true;
}

void CSound::CloseDevice()
{
	if(m_pDevice == nullptr)
		return;

	m_LogicalDevice.store(0, std::memory_order_relaxed);
	SDL_DestroyAudioStream(m_pDevice);
	m_pDevice = nullptr;
}

bool CSound::SetFeedPeriod(int Rate, int Frames, int64_t Now)
{
	// 默认输出可能在同一条 SDL 流上迁移。保留大缓冲、低采样率设备的三个完整周期。
	if(Rate <= 0 || Frames <= 0)
		return false;
	const int64_t Period = (time_freq() * Frames + Rate - 1) / Rate;
	if(Period != m_FeedPeriod)
	{
		m_FeedPeriod = Period;
		m_FeedStarted = Now;
	}
	return true;
}

bool CSound::FeedTimedOut(int64_t Now) const
{
	const int64_t Last = std::max(m_FeedStarted, m_LastFeedAt.load(std::memory_order_relaxed));
	return !m_DevicePaused && Now - Last >= 3 * std::max(time_freq(), m_FeedPeriod);
}

void CSound::RetireUnheardVoices(int64_t Now)
{
	// 旧流已销毁。若关闭前最后一个回调完成了供给，或录像拥有时间轴，不能作静音推进。
	if(!FeedTimedOut(Now) || HasAudioOutput())
		return;
	const int64_t Last = std::max(m_FeedStarted, m_LastFeedAt.load(std::memory_order_relaxed));
	const CLockScope LockScope(m_SoundLock);
	for(int Id = m_ActiveVoices.Next(); Id >= 0; Id = m_ActiveVoices.Next(Id + 1))
	{
		const auto &Voice = m_aVoices[Id];
		// 保留已起音、手动定位、预览、地图和循环声部。仅清理整个播放区间都落在停顿内的短音。
		if(Voice.m_Tick != 0 || Voice.m_RequestedAt < 0)
			continue;
		const auto &Sample = *Voice.m_pSample;
		if(Sample.m_Rate <= 0 || Sample.m_NumFrames <= 0)
			continue;
		const int64_t Duration = (time_freq() * Sample.m_NumFrames + Sample.m_Rate - 1) / Sample.m_Rate;
		// 即使命令刚错过回调，也保留下一次正常设备周期和全部采样所需的时间。
		if(Now - std::max(Last, Voice.m_RequestedAt) >= m_FeedPeriod + Duration)
			ReleaseVoiceLocked(Id);
	}
}

void CSound::UpdateDevice(int64_t Now)
{
	if(!m_SoundEnabled || (Now < m_NextDeviceCheck && !m_DeviceChanged.load(std::memory_order_acquire)))
		return;
	const bool DeviceChanged = m_DeviceChanged.exchange(false, std::memory_order_acquire);
	m_NextDeviceCheck = Now + time_freq();
	if(!m_AudioInitialized)
	{
		if(!SDL_InitSubSystem(SDL_INIT_AUDIO))
		{
			if(DeviceChanged)
			{
				log_error("sound", "Unable to init SDL audio, will retry: %s", SDL_GetError());
				log_warn("audio/device", "Audio initialization failed, retrying");
			}
			m_NextDeviceCheck = time_get_impl() + time_freq();
			return;
		}
		m_AudioInitialized = true;
		if(!SDL_AddEventWatch(HandleAudioDeviceEvent, this))
			log_warn("sound", "Unable to watch audio devices, using polling: %s", SDL_GetError());
	}

	// SDL 默认设备迁移失败时会保留旧流，断开的设备甚至仍会请求数据。
	// 名称只用于判断路由是否一致，重开时始终跟随系统默认输出。
	const char *pDefault = SDL_GetAudioDeviceName(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK);
	const bool WasOpen = m_pDevice != nullptr;
	const bool Available = (WasOpen && !DeviceChanged) || SdlDefaultPlaybackAvailable(pDefault);
	if(WasOpen)
	{
		const auto Device = m_LogicalDevice.load(std::memory_order_relaxed);
		const char *pCurrent = Device ? SDL_GetAudioDeviceName(Device) : nullptr;
		const bool Fed = m_LastFeedAt.load(std::memory_order_relaxed) >= 0;
		const bool Signal = m_HasSignal.load(std::memory_order_relaxed);
		if((Fed && !m_ReportedFeed) || (Signal && !m_ReportedSignal))
		{
			log_info("audio/device", "Playback callback active: nonzero_pcm=%d effective_volume=%d", Signal, m_SoundVolume.load(std::memory_order_relaxed));
			m_ReportedFeed = true;
			m_ReportedSignal = Signal;
		}
		bool PeriodKnown = false;
		if(!Available || !pCurrent)
			log_info("audio/device", "Playback device disconnected");
		else if(pDefault && str_comp(pCurrent, pDefault) != 0)
			log_info("audio/device", "Playback still routed to previous device, reopening default");
		else
		{
			// 事件监听不可用时，超时前仍要复核实际设备周期。正常轮询不额外查询格式。
			if(!DeviceChanged && !FeedTimedOut(Now))
				return;
			SDL_AudioSpec Spec{};
			int Frames = 0;
			PeriodKnown = SDL_GetAudioDeviceFormat(Device, &Spec, &Frames) && SetFeedPeriod(Spec.freq, Frames, Now);
			if(!FeedTimedOut(Now))
				return;
			log_warn("audio/device", "Playback stream stalled, reopening default");
		}
		CloseDevice();
		if(PeriodKnown)
			RetireUnheardVoices(Now);
	}
	if(Available)
	{
		if(!OpenDevice() && (DeviceChanged || WasOpen))
		{
			log_error("sound", "Unable to open default playback, will retry: %s", SDL_GetError());
			log_warn("audio/device", "Default playback failed to open, retrying");
		}
	}
	else if(DeviceChanged)
		log_info("audio/device", "Waiting for an available default playback device");
	// 从驱动返回后开始计时，避免驱动打开失败后立即再试。
	m_NextDeviceCheck = time_get_impl() + time_freq();
}

bool CSound::HasAudioOutput() const
{
#if defined(CONF_VIDEORECORDER)
	if(IVideo::Current() && IVideo::Current()->HasAudio())
		return true;
#endif
	return m_pDevice != nullptr;
}

int CSound::Update()
{
	UpdateVolume();
	UpdateDevice(time_get());
	AdvancePlayback();
	const uint64_t Held = m_HeldBlock.load(std::memory_order_acquire);
	if(Held && Held != m_ReadingBlock.load(std::memory_order_acquire))
		CollectPcm();
	return 0;
}

void CSound::AdvancePlayback()
{
	if(!m_SoundEnabled || HasAudioOutput())
	{
		m_PlaybackTime = 0;
		return;
	}

	// Advance the voices in real time while there is no device, so that sounds
	// end and loop like they would during playback
	const int64_t Now = time_get();
	if(m_PlaybackTime == 0)
	{
		m_PlaybackTime = Now;
		return;
	}

	// Drop the backlog after the client was blocked for a long time
	m_PlaybackTime = std::max(m_PlaybackTime, Now - time_freq());

	const int Rate = MixingRate();
	const int64_t Frames = ((Now - m_PlaybackTime) * Rate) / time_freq();
	if(Frames <= 0)
		return;
	// Only count the whole frames, keeping the remainder for the next update
	m_PlaybackTime += (Frames * time_freq()) / Rate;
	AdvanceSilentPlayback(static_cast<unsigned>(Frames));
}

void CSound::AdvanceSilentPlayback(unsigned Frames)
{
	if(!Frames || m_ActiveVoiceCount.load(std::memory_order_acquire) == 0)
		return;

	const CLockScope LockScope(m_SoundLock);
	if(!m_MaxFrames)
		return;
	const CPlaybackBatch Publish(m_PlaybackRevision);
	// 无设备时只需最后的播放位置。跨越多块的循环直接取余，每个活跃声部只遍历一次。
	for(int Id = m_ActiveVoices.Next(); Id >= 0; Id = m_ActiveVoices.Next(Id + 1))
	{
		const auto &Voice = m_aVoices[Id];
		if(Frames > m_MaxFrames && Voice.m_Tick == Voice.m_pSample->m_NumFrames)
		{
			// 编辑器拖到结尾的循环声部会让第一块保持静音，然后才回到循环起点。
			AdvanceVoice(Id, m_MaxFrames);
			if(Voice.m_pSample)
				AdvanceVoice(Id, Frames - m_MaxFrames);
		}
		else
			AdvanceVoice(Id, Frames);
	}
}

void CSound::UpdateVolume()
{
	s_DebugSoundLoads.store(g_Config.m_Debug != 0, std::memory_order_relaxed);
	int WantedVolume = g_Config.m_SndVolume;
	if(g_Config.m_SndNonactiveMute && !m_pGraphics->WindowActive())
		WantedVolume = 0;
	m_SoundVolume.store(WantedVolume, std::memory_order_relaxed);
}

void CSound::Shutdown()
{
	StopAll();

	if(m_AudioInitialized)
	{
		// 先停止回调，再释放本实例持有的 SDL 音频引用和混音数据。
		SDL_RemoveEventWatch(HandleAudioDeviceEvent, this);
		CloseDevice();
		SDL_QuitSubSystem(SDL_INIT_AUDIO);
		m_AudioInitialized = false;
	}

	m_pCallbackBuffer.reset();

	std::array<std::shared_ptr<const short[]>, NUM_SAMPLES> aRetired;
	TPcmHolds Released;
	const CLockScope MixScope(m_MixLock);
	m_pMixBuffer.reset();
	const CLockScope LockScope(m_SoundLock);
	StopAllLocked();
	// 此时设备已关闭，录像也已交还混音锁，不再有借用 PCM 的读者。
	m_ReadingBlock.store(0, std::memory_order_release);
	CollectPcmLocked(Released);
	for(size_t i = 0; i < aRetired.size(); ++i)
		aRetired[i] = std::move(m_aSamples[i].m_pData);

	m_MaxFrames = 0;
	m_SoundEnabled = false;
}

CSample *CSound::AllocSampleLocked()
{
	if(m_FirstFreeSampleIndex == SAMPLE_INDEX_FULL)
		return nullptr;

	CSample *pSample = &m_aSamples[m_FirstFreeSampleIndex];
	dbg_assert(
		pSample->m_pData == nullptr && pSample->m_NextFreeSampleIndex != SAMPLE_INDEX_USED,
		"Sample was not unloaded (index=%d, next=%d, duration=%f, data=%p)",
		pSample->m_Index, pSample->m_NextFreeSampleIndex, pSample->TotalTime(), pSample->m_pData.get());
	m_FirstFreeSampleIndex = pSample->m_NextFreeSampleIndex;
	pSample->m_NextFreeSampleIndex = SAMPLE_INDEX_USED;
	++m_aSampleGenerations[pSample->m_Index];
	pSample->m_PausedAt = 0;
	pSample->m_LastRead = 0;
	return pSample;
}

uint64_t CSound::CollectPcmLocked(TPcmHolds &Released)
{
	// 状态锁内不会开始下一块，但当前块可能同时读完。沿用本次读到的编号至多多保留一帧。
	const uint64_t Reading = m_ReadingBlock.load(std::memory_order_acquire);
	if(m_HeldCount && m_HeldBlock.load(std::memory_order_relaxed) != Reading)
	{
		std::move(m_apHeldPcm.begin(), m_apHeldPcm.begin() + m_HeldCount, Released.begin());
		m_HeldCount = 0;
		m_HeldBlock.store(0, std::memory_order_release);
	}
	return Reading;
}

void CSound::HoldPcmLocked(CSample &Sample, uint64_t Reading)
{
	if(Reading && Sample.m_LastRead == Reading)
	{
		// 每个槽位在被当前块读到之后只会被撤销一次，涉及的独立样本不会多于声部数量。
		dbg_assert(m_HeldCount < m_apHeldPcm.size(), "Too many outstanding audio samples");
		m_apHeldPcm[m_HeldCount++] = Sample.m_pData;
		m_HeldBlock.store(Reading, std::memory_order_release);
	}
	Sample.m_LastRead = 0;
}

void CSound::CollectPcm()
{
	TPcmHolds Released;
	const CLockScope LockScope(m_SoundLock);
	CollectPcmLocked(Released);
}

bool CSound::AdoptPcm(CDecodedSample &Sample, short *pPcm)
{
	try
	{
		// 控制块分配失败时 shared_ptr 也会调用传入的释放器。
		Sample.m_pData.reset(pPcm, &free);
		return true;
	}
	catch(const std::bad_alloc &)
	{
		return false;
	}
}

bool CSound::FinishPcm(CDecodedSample &Sample, const IJob *pJob, const short *pBorrowed) const
{
	// Opus 已经拥有解码缓冲，外部 PCM 仅在本次调用期间有效。两条路径都只生成最终需要的副本。
	dbg_assert(Sample.IsLoaded() != (pBorrowed != nullptr), "Expected owned or borrowed PCM");
	if(pJob && pJob->State() == IJob::STATE_ABORTED)
		return false;
	const int OutputRate = MixingRate();
	const bool Convert = Sample.m_Rate != OutputRate;
	if(!Convert && !pBorrowed)
		return true;

	const short *pSource = pBorrowed ? pBorrowed : Sample.m_pData.get();
	const int Channels = Sample.m_Channels;
	const int Frames = Convert ? QmSoundResampledFrames(Sample.m_NumFrames, Channels, Sample.m_Rate, OutputRate) : Sample.m_NumFrames;
	auto pData = QmCreateSoundBuffer<short>(Frames, Channels, [&](short *pOutput, int Count) {
		if(!Convert)
		{
			std::memcpy(pOutput, pSource, static_cast<size_t>(Count) * sizeof(short));
			return true;
		}
		for(int i = 0; i < Frames; ++i)
		{
			if(pJob && (i & 16383) == 0 && pJob->State() == IJob::STATE_ABORTED)
				return false;
			const int Source = QmSoundSourceFrame(i, Sample.m_NumFrames, Frames);
			pOutput[i * Channels] = pSource[Source * Channels];
			if(Channels == 2)
				pOutput[i * 2 + 1] = pSource[Source * 2 + 1];
		}
		return true;
	});
	if(!pData || !AdoptPcm(Sample, pData.release()))
		return false;
	if(Convert)
		Sample.m_LoopStart = QmSoundResampledLoopStart(Sample.m_LoopStart, Sample.m_Rate, OutputRate, Frames);
	Sample.m_NumFrames = Frames;
	Sample.m_Rate = OutputRate;
	return true;
}

bool CSound::DecodeOpus(CDecodedSample &Sample, const void *pData, unsigned DataSize, const char *pContextName, const IJob *pJob) const
{
	const auto Cancelled = [pJob] { return pJob && pJob->State() == IJob::STATE_ABORTED; };
	if(Cancelled())
		return false;
	int OpusError = 0;
	OggOpusFile *pOpusFile = op_open_memory((const unsigned char *)pData, DataSize, &OpusError);
	if(pOpusFile)
	{
		const std::unique_ptr<OggOpusFile, decltype(&op_free)> OpusFile(pOpusFile, &op_free);
		int MinChannels = 2;
		int NumChannels = 1;
		const int NumLinks = op_link_count(pOpusFile);
		for(int Link = 0; Link < NumLinks; ++Link)
		{
			if(Cancelled())
				return false;
			const int LinkChannels = op_channel_count(pOpusFile, Link);
			if(LinkChannels < 1 || LinkChannels > 2)
			{
				log_error("sound/opus", "File is not mono or stereo. Filename='%s'", pContextName);
				return false;
			}
			MinChannels = std::min(MinChannels, LinkChannels);
			NumChannels = std::max(NumChannels, LinkChannels);
		}
		// 串接的 Opus 段可以切换声道数，混合声道时统一解码为立体声。
		const bool MixedChannels = MinChannels != NumChannels;

		const int64_t NumSamples = op_pcm_total(pOpusFile, -1); // per channel!
		size_t SampleCount = 0;
		if(!QmSoundSampleCount(NumSamples, NumChannels, SampleCount))
		{
			log_error("sound/opus", "Number of samples is %" PRId64 ", not supported. Filename='%s'", NumSamples, pContextName);
			return false;
		}

		if(Cancelled())
			return false;
		int Pos = 0;
		auto pSampleData = QmCreateSoundBuffer<short>(NumSamples, NumChannels, [&](short *pBuffer, int Count) {
			while(Pos < NumSamples)
			{
				if(Cancelled())
					return false;
				const int Offset = Pos * NumChannels;
				const int Read = MixedChannels ?
							 op_read_stereo(pOpusFile, pBuffer + Offset, Count - Offset) :
							 op_read(pOpusFile, pBuffer + Offset, Count - Offset, nullptr);
				if(Read < 0)
				{
					log_error("sound/opus", "op_read error %d at %d. Filename='%s'", Read, Pos, pContextName);
					return false;
				}
				else if(Read == 0)
					break;
				Pos += Read;
			}
			return Pos > 0;
		});
		if(Cancelled())
			return false;
		if(!pSampleData)
		{
			log_error("sound/opus", "Failed to allocate or decode sample data. Filename='%s'", pContextName);
			return false;
		}

		if(!AdoptPcm(Sample, pSampleData.release()))
			return false;
		Sample.m_NumFrames = Pos;
		Sample.m_Rate = 48000;
		Sample.m_Channels = NumChannels;
		Sample.m_LoopStart = 0;

		const OpusTags *pTags = op_tags(pOpusFile, -1);
		if(pTags)
		{
			for(int i = 0; i < pTags->comments; ++i)
			{
				const char *pComment = pTags->user_comments[i];
				if(!pComment)
					continue;
				if(!str_startswith(pComment, "LOOP_START="))
					continue;
				int LoopStart = -1;
				if(!str_toint(pComment + str_length("LOOP_START="), &LoopStart))
				{
					log_error("sound/opus", "Invalid LOOP_START tag. Value='%s' Filename='%s'", pComment + str_length("LOOP_START="), pContextName);
					break;
				}
				if(LoopStart < 0 || LoopStart >= Sample.m_NumFrames)
				{
					log_error("sound/opus", "Tag LOOP_START out of range. Value=%d Min=0 Max=%d Filename='%s'", LoopStart, Sample.m_NumFrames - 1, pContextName);
					break;
				}
				Sample.m_LoopStart = LoopStart;
				break;
			}
		}
	}
	else
	{
		log_error("sound/opus", "Failed to decode sample, error %d. Filename='%s'", OpusError, pContextName);
		return false;
	}

	return true;
}

// Buffer being decoded, passed to the wavpack callbacks as their pId parameter
class CWavpackReader
{
	const char *m_pBuffer;
	int m_Size;
	int m_Position = 0;

public:
	CWavpackReader(const void *pBuffer, int Size) :
		m_pBuffer(static_cast<const char *>(pBuffer)), m_Size(Size)
	{
	}

	static int ReadData(void *pId, void *pBuffer, int Size)
	{
		CWavpackReader *pReader = static_cast<CWavpackReader *>(pId);
		if(Size <= 0 || pReader->m_Position >= pReader->m_Size)
			return 0;
		const int ChunkSize = std::min(Size, pReader->m_Size - pReader->m_Position);
		mem_copy(pBuffer, pReader->m_pBuffer + pReader->m_Position, ChunkSize);
		pReader->m_Position += ChunkSize;
		return ChunkSize;
	}

	static int CanSeek(void *pId)
	{
		return 1;
	}

	static int SetPosAbs(void *pId, uint32_t Position)
	{
		CWavpackReader *pReader = static_cast<CWavpackReader *>(pId);
		if(Position > (uint32_t)pReader->m_Size)
			return -1;
		pReader->m_Position = Position;
		return 0;
	}

	static int SetPosRel(void *pId, int32_t Delta, int Mode)
	{
		CWavpackReader *pReader = static_cast<CWavpackReader *>(pId);
		const int64_t Base = Mode == SEEK_SET ? 0 : (Mode == SEEK_CUR ? pReader->m_Position : pReader->m_Size);
		const int64_t Position = Base + Delta;
		if(Position < 0 || Position > pReader->m_Size)
			return -1;
		pReader->m_Position = Position;
		return 0;
	}

	static unsigned int GetPos(void *pId)
	{
		return static_cast<CWavpackReader *>(pId)->m_Position;
	}

	static unsigned int GetLength(void *pId)
	{
		return static_cast<CWavpackReader *>(pId)->m_Size;
	}

	static int PushBackByte(void *pId, int Char)
	{
		auto *pReader = static_cast<CWavpackReader *>(pId);
		if(pReader->m_Position == 0)
			return -1;
		--pReader->m_Position;
		return 0;
	}
};

bool CSound::DecodeWV(CDecodedSample &Sample, const void *pData, unsigned DataSize, const char *pContextName, const IJob *pJob) const
{
	const auto Cancelled = [pJob] { return pJob && pJob->State() == IJob::STATE_ABORTED; };
	if(!m_SoundEnabled || Cancelled())
		return false;
	// Wavpack 的内存 reader 使用有符号偏移，不能把超大文件截成负长度。
	if(pData == nullptr || DataSize == 0 || DataSize > static_cast<unsigned>(std::numeric_limits<int>::max()))
		return false;

	char aError[100];

	CWavpackReader Reader(pData, DataSize);
	WavpackStreamReader Callback = {};
	Callback.can_seek = CWavpackReader::CanSeek;
	Callback.get_length = CWavpackReader::GetLength;
	Callback.get_pos = CWavpackReader::GetPos;
	Callback.push_back_byte = CWavpackReader::PushBackByte;
	Callback.read_bytes = CWavpackReader::ReadData;
	Callback.set_pos_abs = CWavpackReader::SetPosAbs;
	Callback.set_pos_rel = CWavpackReader::SetPosRel;
	WavpackContext *pContext = WavpackOpenFileInputEx(&Callback, &Reader, nullptr, aError, 0, 0);
	if(pContext)
	{
		const std::unique_ptr<WavpackContext, decltype(&WavpackCloseFile)> Context(pContext, &WavpackCloseFile);
		const int BitsPerSample = WavpackGetBitsPerSample(pContext);
		const unsigned int SampleRate = WavpackGetSampleRate(pContext);
		const int NumChannels = WavpackGetNumChannels(pContext);

		if(NumChannels < 1 || NumChannels > 2)
		{
			log_error("sound/wv", "File is not mono or stereo. Filename='%s'", pContextName);
			return false;
		}

		if(BitsPerSample != 16)
		{
			log_error("sound/wv", "Bits per sample is %d, not 16. Filename='%s'", BitsPerSample, pContextName);
			return false;
		}
		if(SampleRate == 0 || SampleRate > static_cast<unsigned>(std::numeric_limits<int>::max()))
			return false;

		// wavpack reports -1 when the length of the stream is unknown
		const int64_t NumSamples = WavpackGetNumSamples64(pContext);
		size_t SampleCount = 0;
		if(!QmSoundSampleCount(NumSamples, NumChannels, SampleCount))
		{
			log_error("sound/wv", "Number of samples is %" PRId64 ", not supported. Filename='%s'", NumSamples, pContextName);
			return false;
		}

		const int OutputRate = MixingRate();
		int Frames = 0;
		auto pSampleData = QmDecodeWavpackPcm(static_cast<int>(NumSamples), NumChannels, static_cast<int>(SampleRate), OutputRate, [pContext](int32_t *pDecoded, int Length) {
				const auto Requested = static_cast<uint32_t>(Length);
				return WavpackUnpackSamples(pContext, pDecoded, Requested) == Requested; }, Cancelled, Frames);
		if(!pSampleData)
		{
			if(!Cancelled())
				log_error("sound/wv", "Failed to allocate or decode sample data. NumSamples=%" PRId64 " NumChannels=%d Filename='%s'", NumSamples, NumChannels, pContextName);
			return false;
		}

		if(!AdoptPcm(Sample, pSampleData.release()))
			return false;
		Sample.m_NumFrames = Frames;
		Sample.m_Rate = OutputRate;
		Sample.m_Channels = NumChannels;
		Sample.m_LoopStart = 0;
	}
	else
	{
		log_error("sound/wv", "Failed to decode sample (%s). Filename='%s'", aError, pContextName);
		return false;
	}

	return true;
}

ISound::CDecodedSample CSound::PrepareOpusSample(const void *pData, unsigned DataSize, const char *pContextName, const IJob *pJob) const
{
	CDecodedSample Sample;
	if(!pData || !DataSize || !DecodeOpus(Sample, pData, DataSize, pContextName, pJob) || !FinishPcm(Sample, pJob))
		return {};
	return Sample;
}

ISound::CDecodedSample CSound::PrepareSampleFile(const char *pFilename, int StorageType, ESampleFormat Format, const IJob *pJob, const CDecodedSample *pPrevious) const
{
	if(!m_SoundEnabled || Format == ESampleFormat::NONE || (pJob && pJob->State() == IJob::STATE_ABORTED))
		return {};

	const bool Opus = Format == ESampleFormat::OPUS;
	const char *pSystem = Opus ? "sound/opus" : "sound/wv";
	void *pData;
	unsigned DataSize;
	if(!m_pStorage->ReadFile(pFilename, StorageType, &pData, &DataSize))
	{
		log_error(pSystem, "Failed to open file. Filename='%s'", pFilename);
		return {};
	}
	std::unique_ptr<void, decltype(&free)> pFile(pData, &free);
	if(!pData || !DataSize || (pJob && pJob->State() == IJob::STATE_ABORTED))
		return {};

	CDecodedSample Sample;
	if(pJob || pPrevious)
	{
		// 只对声音包保留来源。摘要与解码使用同一份文件内容，覆盖文件和切换回退路径都不会命中过期 PCM。
		SHA256_CTX Context;
		sha256_init(&Context);
		for(unsigned Offset = 0; Offset < DataSize;)
		{
			const unsigned Length = std::min(DataSize - Offset, 256u * 1024u);
			sha256_update(&Context, static_cast<const unsigned char *>(pData) + Offset, Length);
			Offset += Length;
			if(pJob && pJob->State() == IJob::STATE_ABORTED)
				return {};
		}
		Sample.m_FileFormat = Format;
		Sample.m_FileDigest = sha256_finish(&Context);
		if(pPrevious && pPrevious->IsLoaded() && pPrevious->m_Rate == MixingRate() &&
			pPrevious->m_FileFormat == Format && pPrevious->m_FileDigest == Sample.m_FileDigest)
			return *pPrevious;
	}
	const bool Decoded = Opus ? DecodeOpus(Sample, pData, DataSize, pFilename, pJob) : DecodeWV(Sample, pData, DataSize, pFilename, pJob);
	pFile.reset();
	if(!Decoded || (Opus && !FinishPcm(Sample, pJob)))
		return {};
	if(s_DebugSoundLoads.load(std::memory_order_relaxed))
		log_trace(pSystem, "Decoded '%s'", pFilename);
	return Sample;
}

void CSound::SnapshotSoundPack(std::span<SSoundPackSample> Samples)
{
	// 一个短锁取得当前包的只读引用，随后文件读取、摘要计算和解码均与混音回调并行。
	const CLockScope LockScope(m_SoundLock);
	for(auto &Entry : Samples)
	{
		const int Id = Entry.m_Id;
		Entry.m_SlotGeneration = 0;
		if(Id < 0 || Id >= NUM_SAMPLES || !m_aSamples[Id].IsLoaded())
			continue;
		Entry.m_SlotGeneration = m_aSampleGenerations[Id];
		if(!Entry.m_Sample.IsLoaded() && m_aSamples[Id].m_FileFormat != ESampleFormat::NONE)
			Entry.m_Sample = static_cast<const CDecodedSample &>(m_aSamples[Id]);
	}
}

bool CSound::ValidSample(const CDecodedSample &Sample)
{
	size_t Count;
	return Sample.IsLoaded() && Sample.m_Rate > 0 && Sample.m_LoopStart >= 0 && Sample.m_LoopStart < Sample.m_NumFrames &&
	       QmSoundSampleCount(Sample.m_NumFrames, Sample.m_Channels, Count);
}

int CSound::RegisterSample(const CDecodedSample &Sample)
{
	if(!ValidSample(Sample))
		return -1;
	const CLockScope LockScope(m_SoundLock);
	if(Sample.m_Rate != MixingRate())
		return -1;
	auto *pSlot = AllocSampleLocked();
	if(!pSlot)
		return -1;
	static_cast<CDecodedSample &>(*pSlot) = Sample;
	return pSlot->m_Index;
}

bool CSound::ReplaceSoundPack(std::span<SSoundPackSample> Samples)
{
	if(Samples.empty() || Samples.size() > NUM_SAMPLES)
		return false;

	// 验证和提交共用一次锁。只读遍历空闲链，保证缺失的旧样本也有足够槽位。
	std::bitset<NUM_SAMPLES> Seen;
	TPcmHolds Released;
	const CLockScope LockScope(m_SoundLock);
	const int OutputRate = MixingRate();
	int Free = m_FirstFreeSampleIndex;
	for(const auto &Entry : Samples)
	{
		if(!ValidSample(Entry.m_Sample) || Entry.m_Sample.m_Rate != OutputRate)
			return false;
		const int Id = Entry.m_Id;
		if(Id == -1)
		{
			if(Free == SAMPLE_INDEX_FULL)
				return false;
			Free = m_aSamples[Free].m_NextFreeSampleIndex;
			continue;
		}
		// 同一编号在后台读取期间可能已交给其他使用方，即使重新登记同一份 PCM 也不能覆盖。
		if(Id < 0 || Id >= NUM_SAMPLES || Seen[Id] || m_aSampleGenerations[Id] != Entry.m_SlotGeneration ||
			m_aSamples[Id].m_NextFreeSampleIndex != SAMPLE_INDEX_USED || !m_aSamples[Id].IsLoaded())
			return false;
		Seen[Id] = true;
	}

	// 先撤销旧播放句柄，再交换只读 PCM。锁内不分配、不销毁缓冲，也不让回调看到半套声音。
	const uint64_t Reading = CollectPcmLocked(Released);
	StopAllLocked();
	for(auto &Entry : Samples)
	{
		CSample *pSlot = Entry.m_Id == -1 ? AllocSampleLocked() : &m_aSamples[Entry.m_Id];
		if(Entry.m_Id != -1)
		{
			HoldPcmLocked(*pSlot, Reading);
			++m_aSampleGenerations[Entry.m_Id];
		}
		Entry.m_Id = pSlot->m_Index;
		std::swap(static_cast<CDecodedSample &>(*pSlot), Entry.m_Sample);
		pSlot->m_PausedAt = 0;
	}
	return true;
}

int CSound::LoadOpus(const char *pFilename, int StorageType)
{
	return RegisterSample(PrepareSampleFile(pFilename, StorageType, ESampleFormat::OPUS, nullptr));
}

int CSound::LoadWV(const char *pFilename, int StorageType)
{
	return RegisterSample(PrepareSampleFile(pFilename, StorageType, ESampleFormat::WAVPACK, nullptr));
}

int CSound::LoadOpusFromMem(const void *pData, unsigned DataSize, bool ForceLoad, const char *pContextName)
{
	if(!m_SoundEnabled && !ForceLoad)
		return -1;
	return RegisterSample(PrepareOpusSample(pData, DataSize, pContextName, nullptr));
}

int CSound::LoadWVFromMem(const void *pData, unsigned DataSize, bool ForceLoad, const char *pContextName)
{
	if(!m_SoundEnabled && !ForceLoad)
		return -1;
	CDecodedSample Sample;
	return DecodeWV(Sample, pData, DataSize, pContextName, nullptr) ? RegisterSample(Sample) : -1;
}

int CSound::LoadRawPcmFromMem(const short *pSamples, int64_t NumFrames, int SampleRate, int Channels, bool ForceLoad, const char *pContextName)
{
	(void)pContextName;
	size_t SampleCount = 0;
	if((!m_SoundEnabled && !ForceLoad) || !pSamples || SampleRate <= 0 || !QmSoundSampleCount(NumFrames, Channels, SampleCount))
		return -1;

	CDecodedSample Sample;
	Sample.m_NumFrames = static_cast<int>(NumFrames);
	Sample.m_Rate = SampleRate;
	Sample.m_Channels = Channels;
	return FinishPcm(Sample, nullptr, pSamples) ? RegisterSample(Sample) : -1;
}

void CSound::UnloadSample(int SampleId)
{
	if(SampleId == -1)
		return;
	std::shared_ptr<const short[]> pRetired;
	RetireSamples({&SampleId, 1}, {&pRetired, 1});
}

void CSound::UnloadSamples(std::span<const int> SampleIds)
{
	// 一张地图最多 64 项。分批限制锁占用和临时空间，最后一份 PCM 在锁外交还。
	while(!SampleIds.empty())
	{
		std::array<std::shared_ptr<const short[]>, 64> aRetired;
		const auto Batch = SampleIds.first(std::min(SampleIds.size(), aRetired.size()));
		RetireSamples(Batch, aRetired);
		SampleIds = SampleIds.subspan(Batch.size());
	}
}

void CSound::RetireSamples(std::span<const int> SampleIds, std::span<std::shared_ptr<const short[]>> Retired)
{
	TPcmHolds Released;
	const CLockScope LockScope(m_SoundLock);
	const uint64_t Reading = CollectPcmLocked(Released);
	for(size_t i = 0; i < SampleIds.size(); ++i)
	{
		const int Id = SampleIds[i];
		if(Id == -1)
			continue;
		dbg_assert(Id >= 0 && Id < NUM_SAMPLES, "SampleId invalid: %d", Id);
		if(Id < 0 || Id >= NUM_SAMPLES)
			continue;
		auto &Sample = m_aSamples[Id];
		if(Sample.m_NextFreeSampleIndex != SAMPLE_INDEX_USED)
			continue;
		if(Sample.IsLoaded())
		{
			HoldPcmLocked(Sample, Reading);
			for(int VoiceId = m_aSampleVoices[Id].Next(); VoiceId >= 0; VoiceId = m_aSampleVoices[Id].Next(VoiceId + 1))
				ReleaseVoiceLocked(VoiceId);
			Retired[i] = std::move(Sample.m_pData);
		}
		Sample.m_NextFreeSampleIndex = m_FirstFreeSampleIndex;
		m_FirstFreeSampleIndex = Id;
	}
}

float CSound::GetSampleTotalTime(int SampleId)
{
	dbg_assert(SampleId >= 0 && SampleId < NUM_SAMPLES, "SampleId invalid: %d", SampleId);

	const CLockScope LockScope(m_SoundLock);
	dbg_assert(m_aSamples[SampleId].IsLoaded(), "Sample not loaded: %d", SampleId);
	return m_aSamples[SampleId].TotalTime();
}

float CSound::GetSampleCurrentTime(int SampleId)
{
	dbg_assert(SampleId >= 0 && SampleId < NUM_SAMPLES, "SampleId invalid: %d", SampleId);

	const CLockScope LockScope(m_SoundLock);
	dbg_assert(m_aSamples[SampleId].IsLoaded(), "Sample not loaded: %d", SampleId);
	CSample *pSample = &m_aSamples[SampleId];
	const int VoiceId = m_aSampleVoices[SampleId].Next();
	if(VoiceId >= 0)
		return m_aVoices[VoiceId].m_Tick / (float)pSample->m_Rate;

	return pSample->m_PausedAt / (float)pSample->m_Rate;
}

void CSound::SetSampleCurrentTime(int SampleId, float Time)
{
	dbg_assert(SampleId >= 0 && SampleId < NUM_SAMPLES, "SampleId invalid: %d", SampleId);

	const CLockScope LockScope(m_SoundLock);
	dbg_assert(m_aSamples[SampleId].IsLoaded(), "Sample not loaded: %d", SampleId);
	CSample *pSample = &m_aSamples[SampleId];
	if(!std::isfinite(Time))
		return;

	// 编辑器传入播放进度比例。保留总帧数的精度，拖到末尾时才能恰好停在最后一帧之后。
	const int Tick = static_cast<int>(pSample->m_NumFrames * std::clamp(static_cast<double>(Time), 0.0, 1.0));
	const int VoiceId = m_aSampleVoices[SampleId].Next();
	if(VoiceId >= 0)
	{
		m_aVoices[VoiceId].m_Tick = Tick;
		m_aVoices[VoiceId].m_RequestedAt = -1;
		const CPlaybackBatch Publish(m_PlaybackRevision);
		PublishVoiceTickLocked(VoiceId);
	}
	else
		pSample->m_PausedAt = Tick;
}

void CSound::SetChannel(int ChannelId, float Vol, float Pan)
{
	dbg_assert(ChannelId >= 0 && ChannelId < NUM_CHANNELS, "ChannelId invalid: %d", ChannelId);

	const CLockScope LockScope(m_SoundLock);
	m_aChannels[ChannelId].m_Vol = (int)(Vol * 255.0f);
	m_aChannels[ChannelId].m_Pan = (int)(Pan * 255.0f); // TODO: this is only on and off right now
}

void CSound::SetListenerPosition(vec2 Position)
{
	// 摄像机按渲染帧更新，一次发布一对坐标，混音不用与每帧位置写入争用状态锁。
	m_ListenerPosition.store(Position, std::memory_order_relaxed);
}

void CSound::SetVoiceVolume(CVoiceHandle Voice, float Volume)
{
	if(!Voice.IsValid())
		return;

	int VoiceId = Voice.Id();

	const CLockScope LockScope(m_SoundLock);
	if(m_aVoices[VoiceId].m_Age != Voice.Age())
		return;

	Volume = std::clamp(Volume, 0.0f, 1.0f);
	m_aVoices[VoiceId].m_Vol = (int)(Volume * 255.0f);
	InvalidateVoiceLocked(VoiceId);
}

void CSound::SetVoiceFalloff(CVoiceHandle Voice, float Falloff)
{
	if(!Voice.IsValid())
		return;

	int VoiceId = Voice.Id();

	const CLockScope LockScope(m_SoundLock);
	if(m_aVoices[VoiceId].m_Age != Voice.Age())
		return;

	Falloff = std::clamp(Falloff, 0.0f, 1.0f);
	m_aVoices[VoiceId].m_Falloff = Falloff;
}

void CSound::SetVoicePosition(CVoiceHandle Voice, vec2 Position)
{
	if(!Voice.IsValid())
		return;

	int VoiceId = Voice.Id();

	const CLockScope LockScope(m_SoundLock);
	if(m_aVoices[VoiceId].m_Age != Voice.Age())
		return;

	m_aVoices[VoiceId].m_Position = Position;
	InvalidateVoiceLocked(VoiceId);
}

void CSound::SetVoiceTimeOffset(CVoiceHandle Voice, float TimeOffset)
{
	if(!Voice.IsValid())
		return;

	int VoiceId = Voice.Id();

	const CLockScope LockScope(m_SoundLock);
	if(m_aVoices[VoiceId].m_Age != Voice.Age())
		return;

	SetVoiceTimeOffsetLocked(VoiceId, TimeOffset);
}

CSound::TVoiceTimeline CSound::VoiceTimeline(const CVoice &Voice) const
{
	const auto &Sample = *Voice.m_pSample;
	return {Sample.m_NumFrames, Sample.m_Rate, (Voice.m_Flags & FLAG_LOOP) ? Sample.m_LoopStart : -1,
		std::max(0.2f * Sample.m_Rate, static_cast<float>(m_MaxFrames))};
}

int CSound::ResolveTick(const TVoiceTimeline &Timeline, int Current, float TimeOffset)
{
	if(!(TimeOffset >= 0.0f))
		return Current;
	// 短声音的所有可能位置均在原容差内，循环声部还需计入跨边界的距离。
	const bool Looping = Timeline.m_LoopStart >= 0;
	if((Looping ? Timeline.m_Frames / 2 : Timeline.m_Frames) <= Timeline.m_Threshold)
		return Current;
	const float FrameOffset = Timeline.m_Rate * TimeOffset;
	if(!(FrameOffset < 0x1p64f))
		return Current;

	const uint64_t Offset = static_cast<uint64_t>(FrameOffset);
	const uint64_t Frames = static_cast<uint64_t>(Timeline.m_Frames);
	int Target;
	if(Offset < Frames)
		Target = static_cast<int>(Offset);
	else if(Looping && Timeline.m_LoopStart < Timeline.m_Frames)
	{
		const int Period = Timeline.m_Frames - Timeline.m_LoopStart;
		Target = Timeline.m_LoopStart + static_cast<int>((Offset - Frames) % Period);
	}
	else
		Target = Timeline.m_Frames;

	// 帧内预检与持锁定位共用同一套取整、容差和首段之后的循环规则。
	const int Distance = absolute(Current - Target);
	if(Distance <= Timeline.m_Threshold || (Looping && Timeline.m_Frames - Distance <= Timeline.m_Threshold))
		return Current;
	return Target;
}

void CSound::InvalidateVoiceLocked(int Id)
{
	auto &Cursor = m_aPlaybackCursors[Id];
	if(!Cursor.m_Revision.load(std::memory_order_relaxed))
		return;
	// 停止、手动改音量或位置也能发生在批量预检与取锁之间。
	const CPlaybackBatch Publish(m_PlaybackRevision);
	Cursor.m_Revision.store(0, std::memory_order_release);
}

void CSound::PublishVoiceTickLocked(int Id)
{
	auto &Cursor = m_aPlaybackCursors[Id];
	if(Cursor.m_Revision.load(std::memory_order_relaxed))
		Cursor.m_Tick.store(m_aVoices[Id].m_Tick, std::memory_order_release);
}

void CSound::SetVoiceTimeOffsetLocked(int Id, float TimeOffset)
{
	auto &Voice = m_aVoices[Id];
	if(!Voice.m_pSample)
		return;
	const int Tick = ResolveTick(VoiceTimeline(Voice), Voice.m_Tick, TimeOffset);
	if(Voice.m_Tick != Tick)
	{
		Voice.m_Tick = Tick;
		Voice.m_RequestedAt = -1;
		const CPlaybackBatch Publish(m_PlaybackRevision);
		PublishVoiceTickLocked(Id);
	}
}

static int VoiceVolume(float Volume, int Current)
{
	return std::isfinite(Volume) ? static_cast<int>(std::clamp(Volume, 0.0f, 1.0f) * 255.0f) : Current;
}

bool CSound::CheckVoice(const SVoiceUpdate &Update, const CVoiceUpdateCache &Cache, SVoiceCheck &Check) const
{
	Check.m_Revision = 0;
	const auto Handle = Update.m_Voice;
	const int Id = Handle.Id();
	if(!Handle.IsValid() || Id >= NUM_VOICES)
		return false;
	const auto &State = Cache.m_aStates[Id];
	if(!State.m_Revision || State.m_Handle != Handle)
		return false;
	const auto &Cursor = m_aPlaybackCursors[Id];
	if(Cursor.m_Revision.load(std::memory_order_acquire) != State.m_Revision)
		return false;

	const int Tick = Cursor.m_Tick.load(std::memory_order_acquire);
	Check = {State.m_Revision, Tick, ResolveTick(State.m_Timeline, Tick, Update.m_TimeOffset), VoiceVolume(Update.m_Volume, State.m_Volume)};
	return Check.m_NewTick == Tick && State.m_Position == Update.m_Position && Check.m_Volume == State.m_Volume &&
	       Cursor.m_Revision.load(std::memory_order_acquire) == State.m_Revision;
}

bool CSound::ApplyVoiceUpdateLocked(const SVoiceUpdate &Update, CVoiceUpdateCache *pCache, const SVoiceCheck *pCheck, uint64_t Revision)
{
	const auto Handle = Update.m_Voice;
	const int Id = Handle.Id();
	const bool Active = Handle.IsValid() && Id < NUM_VOICES && m_aVoices[Id].m_Age == Handle.Age() && m_aVoices[Id].m_pSample;
	if(!Active)
		return false;

	auto &Voice = m_aVoices[Id];
	auto &Cursor = m_aPlaybackCursors[Id];
	const uint64_t Previous = Cursor.m_Revision.load(std::memory_order_relaxed);
	// 混合批次只在游标或控制参数已改变时重复计算。前面的同句柄更新也会使过期的预检失效。
	int Tick;
	int Volume;
	if(pCheck && Previous && pCheck->m_Revision == Previous && pCheck->m_ObservedTick == Voice.m_Tick)
	{
		Tick = pCheck->m_NewTick;
		Volume = pCheck->m_Volume;
	}
	else
	{
		Tick = ResolveTick(VoiceTimeline(Voice), Voice.m_Tick, Update.m_TimeOffset);
		Volume = VoiceVolume(Update.m_Volume, Voice.m_Vol);
	}
	const bool Changed = Voice.m_Position != Update.m_Position || Voice.m_Vol != Volume;
	if(Changed)
	{
		if(Previous)
			Cursor.m_Revision.store(0, std::memory_order_release);
		Voice.m_Position = Update.m_Position;
		Voice.m_Vol = Volume;
	}
	if(Voice.m_Tick != Tick)
	{
		Voice.m_Tick = Tick;
		Voice.m_RequestedAt = -1;
		if(Previous && !Changed)
			Cursor.m_Tick.store(Tick, std::memory_order_release);
	}
	if(!pCache)
		return true;
	if(!Previous || Changed)
	{
		Cursor.m_Tick.store(Tick, std::memory_order_release);
		Cursor.m_Revision.store(Revision, std::memory_order_release);
	}
	else
		Revision = Previous;
	auto &State = pCache->m_aStates[Id];
	if(State.m_Revision != Revision || State.m_Handle != Handle || Changed)
		State = {Revision, Handle, Voice.m_Position, Volume, VoiceTimeline(Voice)};
	return true;
}

void CSound::UpdateVoices(std::span<const SVoiceUpdate> Updates, CVoiceUpdateCache *pCache)
{
	if(pCache && pCache->m_pOwner != this)
	{
		if(pCache->m_pOwner)
		{
			for(auto &State : pCache->m_aStates)
				State.m_Revision = 0;
		}
		pCache->m_pOwner = this;
	}
	std::array<SVoiceCheck, VOICE_BATCH_SIZE> aChecks;
	while(!Updates.empty())
	{
		const auto Batch = Updates.first(std::min(Updates.size(), VOICE_BATCH_SIZE));
		Updates = Updates.subspan(Batch.size());
		static_assert(VOICE_BATCH_SIZE <= std::numeric_limits<uint32_t>::digits);
		const uint64_t Before = pCache ? m_PlaybackRevision.load(std::memory_order_acquire) : 0;
		uint32_t Pending = 0;
		if(Before)
		{
			std::bitset<NUM_VOICES> Changed;
			for(size_t i = 0; i < Batch.size(); ++i)
			{
				const int Id = Batch[i].m_Voice.Id();
				// 前一项可能已经移动了同一声部。后续同槽更新仍须按提交顺序复核。
				if(CheckVoice(Batch[i], *pCache, aChecks[i]) && (!Pending || !Changed[Id]))
					continue;
				Pending |= uint32_t{1} << i;
				if(Id >= 0 && Id < NUM_VOICES)
					Changed[Id] = true;
			}
		}

		uint32_t Finished = 0;
		if(!Before || Pending || m_PlaybackRevision.load(std::memory_order_acquire) != Before)
		{
			const CLockScope LockScope(m_SoundLock);
			// 只有声卡或其他控制跨过预检区间时才退回整批。通常只处理移动和变音量的几项。
			if(!Before || m_PlaybackRevision.load(std::memory_order_relaxed) != Before)
				Pending = ~uint32_t{0} >> (std::numeric_limits<uint32_t>::digits - Batch.size());
			const CPlaybackBatch Publish(m_PlaybackRevision);
			for(; Pending; Pending &= Pending - 1)
			{
				const unsigned i = std::countr_zero(Pending);
				if(!ApplyVoiceUpdateLocked(Batch[i], pCache, Before ? &aChecks[i] : nullptr, Publish.Revision()))
					Finished |= uint32_t{1} << i;
			}
		}
		// 结果指针属于提交者，离开锁再写回。即使多项共用指针也保持最后一项生效。
		for(size_t i = 0; i < Batch.size(); ++i)
			if(Batch[i].m_pFinished)
				*Batch[i].m_pFinished = (Finished & (uint32_t{1} << i)) != 0;
	}
}

void CSound::SetVoiceCircle(CVoiceHandle Voice, float Radius)
{
	if(!Voice.IsValid())
		return;

	int VoiceId = Voice.Id();

	const CLockScope LockScope(m_SoundLock);
	if(m_aVoices[VoiceId].m_Age != Voice.Age())
		return;

	m_aVoices[VoiceId].m_Shape = ISound::SHAPE_CIRCLE;
	m_aVoices[VoiceId].m_Circle.m_Radius = std::max(0.0f, Radius);
}

void CSound::SetVoiceRectangle(CVoiceHandle Voice, float Width, float Height)
{
	if(!Voice.IsValid())
		return;

	int VoiceId = Voice.Id();

	const CLockScope LockScope(m_SoundLock);
	if(m_aVoices[VoiceId].m_Age != Voice.Age())
		return;

	m_aVoices[VoiceId].m_Shape = ISound::SHAPE_RECTANGLE;
	m_aVoices[VoiceId].m_Rectangle.m_Width = std::max(0.0f, Width);
	m_aVoices[VoiceId].m_Rectangle.m_Height = std::max(0.0f, Height);
}

ISound::CVoiceHandle CSound::Play(int ChannelId, int SampleId, int Flags, float Volume, vec2 Position, const SVoiceStart *pStart)
{
	dbg_assert(ChannelId >= 0 && ChannelId < NUM_CHANNELS, "ChannelId invalid: %d", ChannelId);
	dbg_assert(SampleId >= 0 && SampleId < NUM_SAMPLES, "SampleId invalid: %d", SampleId);

	const CLockScope LockScope(m_SoundLock);

	// 卸载可能先于延迟到达的播放请求。失效槽位不能再次进入混音器。
	if(ChannelId < 0 || ChannelId >= NUM_CHANNELS || SampleId < 0 || SampleId >= NUM_SAMPLES || !m_aSamples[SampleId].IsLoaded())
		return {};

	// 继续按原轮转顺序分配。全部占用时不夺取仍在播放的声部。
	const int Active = m_ActiveVoiceCount.load(std::memory_order_relaxed);
	if(Active == NUM_VOICES)
		return {};
	const int VoiceId = m_ActiveVoices.FreeFrom(m_NextVoice);
	if(VoiceId < 0)
		return {};
	// 在初始化参数前预占声部。空闲中的混音器此时若开始取块，会等到整套参数发布后才混音。
	m_ActiveVoiceCount.store(Active + 1, std::memory_order_release);
	m_NextVoice = (VoiceId + 1) % NUM_VOICES;

	auto &Sample = m_aSamples[SampleId];
	auto &Voice = m_aVoices[VoiceId];
	Voice.m_pSample = &Sample;
	Voice.m_pChannel = &m_aChannels[ChannelId];
	Voice.m_Tick = (Flags & (FLAG_LOOP | FLAG_PREVIEW)) ? Sample.m_PausedAt : 0;
	Voice.m_RequestedAt = !pStart && !(Flags & (FLAG_LOOP | FLAG_PREVIEW)) ? time_get_impl() : -1;
	if((Flags & FLAG_PREVIEW) && !(Flags & FLAG_LOOP))
		Sample.m_PausedAt = 0;
	Voice.m_Vol = static_cast<int>(std::clamp(Volume, 0.0f, 1.0f) * 255.0f);
	Voice.m_Flags = Flags;
	Voice.m_Position = Position;
	Voice.m_Projection = pStart ? pStart->m_Projection : std::nullopt;
	Voice.m_Falloff = pStart ? std::clamp(pStart->m_Falloff, 0.0f, 1.0f) : 0.0f;
	if(pStart && pStart->m_Shape == SHAPE_RECTANGLE)
	{
		Voice.m_Shape = SHAPE_RECTANGLE;
		Voice.m_Rectangle.m_Width = std::max(0.0f, pStart->m_Rectangle.m_Width);
		Voice.m_Rectangle.m_Height = std::max(0.0f, pStart->m_Rectangle.m_Height);
	}
	else
	{
		Voice.m_Shape = SHAPE_CIRCLE;
		Voice.m_Circle.m_Radius = pStart ? std::max(0.0f, pStart->m_Circle.m_Radius) : 1500.0f;
	}
	if(pStart)
		SetVoiceTimeOffsetLocked(VoiceId, pStart->m_TimeOffset);

	m_ActiveVoices.Add(VoiceId);
	m_aSampleVoices[SampleId].Add(VoiceId);
	return CreateVoiceHandle(VoiceId, Voice.m_Age);
}

ISound::CVoiceHandle CSound::PlayAt(int ChannelId, int SampleId, int Flags, float Volume, vec2 Position, const SVoiceStart *pStart)
{
	return Play(ChannelId, SampleId, Flags | ISound::FLAG_POS, Volume, Position, pStart);
}

ISound::CVoiceHandle CSound::Play(int ChannelId, int SampleId, int Flags, float Volume)
{
	return Play(ChannelId, SampleId, Flags, Volume, vec2(0.0f, 0.0f));
}

void CSound::StopSampleLocked(int SampleId, bool PausePlayback)
{
	dbg_assert(SampleId >= 0 && SampleId < NUM_SAMPLES, "SampleId invalid: %d", SampleId);
	dbg_assert(m_aSamples[SampleId].IsLoaded(), "Sample not loaded: %d", SampleId);
	const auto &Voices = m_aSampleVoices[SampleId];
	for(int Id = Voices.Next(); Id >= 0; Id = Voices.Next(Id + 1))
	{
		const auto &Voice = m_aVoices[Id];
		m_aSamples[SampleId].m_PausedAt = (PausePlayback || (Voice.m_Flags & FLAG_LOOP)) ? Voice.m_Tick : 0;
		ReleaseVoiceLocked(Id);
	}
}

void CSound::Pause(int SampleId)
{
	const CLockScope LockScope(m_SoundLock);
	StopSampleLocked(SampleId, true);
}

void CSound::Stop(int SampleId)
{
	const CLockScope LockScope(m_SoundLock);
	StopSampleLocked(SampleId, false);
}

void CSound::StopAll()
{
	const CLockScope LockScope(m_SoundLock);
	StopAllLocked();
}

void CSound::StopAllLocked()
{
	for(int Id = m_ActiveVoices.Next(); Id >= 0; Id = m_ActiveVoices.Next(Id + 1))
	{
		const auto &Voice = m_aVoices[Id];
		Voice.m_pSample->m_PausedAt = (Voice.m_Flags & FLAG_LOOP) ? Voice.m_Tick : 0;
		ReleaseVoiceLocked(Id);
	}
}

void CSound::StopVoice(CVoiceHandle Voice)
{
	if(!Voice.IsValid() || m_ActiveVoiceCount.load(std::memory_order_acquire) == 0)
		return;

	int VoiceId = Voice.Id();

	const CLockScope LockScope(m_SoundLock);
	if(m_aVoices[VoiceId].m_Age != Voice.Age())
		return;

	ReleaseVoiceLocked(VoiceId);
}

bool CSound::IsPlaying(int SampleId)
{
	dbg_assert(SampleId >= 0 && SampleId < NUM_SAMPLES, "SampleId invalid: %d", SampleId);
	const CLockScope LockScope(m_SoundLock);
	dbg_assert(m_aSamples[SampleId].IsLoaded(), "Sample not loaded: %d", SampleId);
	return m_aSampleVoices[SampleId].Next() >= 0;
}

void CSound::PauseAudioDevice()
{
	m_DevicePaused = true;
	if(!m_pDevice)
		return;

	// 录像对象将在暂停期间创建或销毁。等最后一次回调退出，失败时关闭旧流，
	// 避免设备刚好断开时仍由旧回调读取录像对象。
	if(SDL_PauseAudioStreamDevice(m_pDevice) && SDL_LockAudioStream(m_pDevice))
	{
		SDL_UnlockAudioStream(m_pDevice);
		return;
	}
	log_warn("sound", "Unable to pause playback, reopening device: %s", SDL_GetError());
	CloseDevice();
	m_DeviceChanged.store(true, std::memory_order_relaxed);
}

void CSound::UnpauseAudioDevice()
{
	m_DevicePaused = false;
	if(m_pDevice != nullptr)
	{
		m_FeedStarted = time_get_impl();
		if(!SDL_ResumeAudioStreamDevice(m_pDevice))
		{
			log_error("sound", "Unable to resume playback: %s", SDL_GetError());
			CloseDevice();
			m_DeviceChanged.store(true, std::memory_order_relaxed);
		}
	}
}

IEngineSound *CreateEngineSound() { return new CSound; }
