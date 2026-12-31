#ifndef ENGINE_CLIENT_SOUND_BUFFER_H
#define ENGINE_CLIENT_SOUND_BUFFER_H

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <memory>

// 先用宽整数计算主音量，再限制到 PCM 范围，保留原来的音量缩放规则。
inline short QmSoundMixSample(int MixedSample, int MasterVolume)
{
	const int64_t Scaled = ((static_cast<int64_t>(MixedSample) * MasterVolume) / 101) >> 8;
	return static_cast<short>(std::clamp<int64_t>(Scaled, std::numeric_limits<short>::min(), std::numeric_limits<short>::max()));
}

// 混音索引和解码器的缓冲区长度均使用 int，先检查完整的交错采样数。
inline bool QmSoundSampleCount(int64_t Frames, int Channels, size_t &Count)
{
	Count = 0;
	if(Frames <= 0 || Channels < 1 || Channels > 2 || Frames > std::numeric_limits<int>::max() / Channels)
		return false;
	Count = static_cast<size_t>(Frames) * Channels;
	return true;
}

// 解码器完整写入已发布的帧，避免先对整段 PCM 清零。填充失败时不发布残缺数据。
template<typename TSample, typename TFill, typename TAllocate = decltype(&malloc)>
std::unique_ptr<TSample, decltype(&free)> QmCreateSoundBuffer(int64_t Frames, int Channels, TFill Fill, TAllocate Allocate = &malloc)
{
	std::unique_ptr<TSample, decltype(&free)> pBuffer(nullptr, &free);
	size_t Count = 0;
	if(!QmSoundSampleCount(Frames, Channels, Count) || Count > std::numeric_limits<size_t>::max() / sizeof(TSample))
		return pBuffer;
	pBuffer.reset(static_cast<TSample *>(Allocate(Count * sizeof(TSample))));
	if(pBuffer && !Fill(pBuffer.get(), static_cast<int>(Count)))
		pBuffer.reset();
	return pBuffer;
}

inline int QmSoundResampledFrames(int Frames, int Channels, int SourceRate, int TargetRate)
{
	size_t Count = 0;
	if(!QmSoundSampleCount(Frames, Channels, Count) || SourceRate <= 0 || TargetRate <= 0)
		return 0;
	const double Resampled = static_cast<double>(Frames) * TargetRate / SourceRate;
	if(Resampled < 1.0 || Resampled > std::numeric_limits<int>::max() / Channels)
		return 0;
	return static_cast<int>(Resampled);
}

// 与整段转换使用同一取整顺序。直接算 i * 源帧数 / 目标帧数会改变部分边界采样。
inline int QmSoundSourceFrame(int Frame, int SourceFrames, int OutputFrames)
{
	const double Fraction = Frame / static_cast<double>(OutputFrames);
	const double SourceFrame = Fraction * SourceFrames;
	return static_cast<int>(std::min(SourceFrame, static_cast<double>(SourceFrames - 1)));
}

// WavPack 提供交错的 32 位整数。固定 16 KiB 暂存，每次只转换本段覆盖的目标帧，
// 即使下采样跳过整段也继续解码，以便发现尾部损坏或短读。
template<typename TRead, typename TCancelled>
auto QmDecodeWavpackPcm(int SourceFrames, int Channels, int SourceRate, int OutputRate, TRead &&Read, TCancelled &&Cancelled, int &OutputFrames)
{
	using TBuffer = std::unique_ptr<short, decltype(&free)>;
	OutputFrames = 0;
	size_t Count = 0;
	if(!QmSoundSampleCount(SourceFrames, Channels, Count) || SourceRate <= 0 || OutputRate <= 0 || Cancelled())
		return TBuffer(nullptr, &free);
	const int Frames = SourceRate == OutputRate ? SourceFrames : QmSoundResampledFrames(SourceFrames, Channels, SourceRate, OutputRate);
	auto pData = QmCreateSoundBuffer<short>(Frames, Channels, [&](short *pOutput, int) {
		std::array<int32_t, 4096> aSamples;
		const int Capacity = static_cast<int>(aSamples.size()) / Channels;
		int Written = 0;
		for(int Start = 0; Start < SourceFrames;)
		{
			const int Length = std::min(Capacity, SourceFrames - Start);
			if(Cancelled() || !Read(aSamples.data(), Length))
				return false;
			const int End = Start + Length;
			if(SourceRate == OutputRate)
			{
				for(int i = 0; i < Length * Channels; ++i)
					pOutput[Start * Channels + i] = static_cast<short>(aSamples[i]);
				Written = End;
			}
			else
			{
				while(Written < Frames)
				{
					if((Written & 16383) == 0 && Cancelled())
						return false;
					const int Source = QmSoundSourceFrame(Written, SourceFrames, Frames);
					if(Source >= End)
						break;
					const int Index = (Source - Start) * Channels;
					pOutput[Written * Channels] = static_cast<short>(aSamples[Index]);
					if(Channels == 2)
						pOutput[Written * 2 + 1] = static_cast<short>(aSamples[Index + 1]);
					++Written;
				}
			}
			Start = End;
		}
		return Written == Frames && !Cancelled();
	});
	if(pData)
		OutputFrames = Frames;
	return pData;
}

inline int QmSoundResampledLoopStart(int LoopStart, int SourceRate, int TargetRate, int Frames)
{
	if(LoopStart < 0 || SourceRate <= 0 || TargetRate <= 0 || Frames <= 0)
		return 0;
	// 下采样的四舍五入可能恰好落在末尾，循环起点必须指向一个真实采样帧。
	return static_cast<int>(std::clamp(std::round(static_cast<double>(LoopStart) * TargetRate / SourceRate), 0.0, static_cast<double>(Frames - 1)));
}

#endif
