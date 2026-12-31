#ifndef GAME_CLIENT_PREDICTION_INPUT_PREVIEW_H
#define GAME_CLIENT_PREDICTION_INPUT_PREVIEW_H

#include <engine/shared/config.h>

// 统一决定要模拟到哪一拍、哪些玩家共用预览。网络余量和发包时钟不读取这份显示策略。
struct SInputPreview
{
	bool m_Precision = false;
	bool m_AllPlayers = false;
	int m_FastMillis = 0;
	int m_FreezeDelay = 0;
	int m_MaxFreezeLag = 0;
	bool m_PreviewHammer = false;

	static constexpr SInputPreview Resolve(bool Precision, bool Fast, int Millis, bool Others)
	{
		return {Precision, QmEffectiveFastInputOthers(Fast, Others), !Precision && Fast && Millis > 0 ? Millis : 0};
	}

	static SInputPreview Configured(bool Precision)
	{
		auto Settings = Resolve(Precision, g_Config.m_QmFastInput != 0, g_Config.m_QmFastInputAmount, g_Config.m_QmFastInputOthers != 0);
		// 切换分身锤也会改变下一拍的物理结果，即使主号按键没有变化。
		Settings.m_PreviewHammer = Precision && g_Config.m_ClDummyHammer;
		if(g_Config.m_QmRemoveAnti)
		{
			Settings.m_FreezeDelay = g_Config.m_QmUnfreezeLagDelayTicks;
			Settings.m_MaxFreezeLag = g_Config.m_QmUnfreezeLagTicks;
		}
		return Settings;
	}

	constexpr bool operator==(const SInputPreview &) const = default;
	constexpr bool Enabled() const { return m_Precision || m_FastMillis > 0; }
	constexpr float FastOffset() const { return QmEffectiveFastInputOffsetTicks({m_FastMillis > 0, m_FastMillis}); }
	constexpr int Ticks() const { return m_Precision ? 1 : QmFastInputPredictionTicks(FastOffset()); }
	// QPI 的其他玩家由独立的预览帧选择。常规角色核心必须留在同一个物理时刻。
	constexpr int OtherTicks() const { return !m_Precision && m_AllPlayers ? Ticks() : 0; }
};

#endif
