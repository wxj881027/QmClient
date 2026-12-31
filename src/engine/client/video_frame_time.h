#ifndef ENGINE_CLIENT_VIDEO_FRAME_TIME_H
#define ENGINE_CLIENT_VIDEO_FRAME_TIME_H

#include <cstdint>

// 录像画面按纳秒、混音按采样数前进。两者各保留自己的余数，每帧只推进一次。
// 例如 144 帧后两条时间轴必须都恰好经过一秒，即使每帧的时长或采样数无法整除。
inline void AdvanceVideoTimeline(int64_t &Position, uint64_t &Remainder, int64_t UnitsPerSecond, int Fps)
{
	if(UnitsPerSecond <= 0 || Fps <= 0)
		return;
	Position += UnitsPerSecond / Fps;
	Remainder += static_cast<uint64_t>(UnitsPerSecond % Fps);
	if(Remainder >= static_cast<uint64_t>(Fps))
	{
		++Position;
		Remainder -= static_cast<uint64_t>(Fps);
	}
}

#endif
