#ifndef ENGINE_CLIENT_FRAME_PACER_H
#define ENGINE_CLIENT_FRAME_PACER_H

#include <base/time.h>

#include <algorithm>
#include <cstdint>
#include <limits>

// 主循环的定时唤醒与实际提交分开记账。网络、输入可以提早叫醒主循环，
// 图形线程晚归还命令缓冲时，本轮已经到期的画面仍可以在下一轮立即提交。
class CFramePacer
{
	class CDeadline
	{
		int m_Rate = 0;
		int64_t m_At = NO_DEADLINE;
		int64_t m_Period = 0;
		int m_Remainder = 0;
		int m_Fraction = 0;

	public:
		void Configure(int64_t Now, int Rate)
		{
			if(Rate == m_Rate)
				return;
			m_Rate = Rate;
			m_At = Rate ? Now : NO_DEADLINE;
			if(Rate)
			{
				m_Period = time_freq() / Rate;
				m_Remainder = static_cast<int>(time_freq() % Rate);
				m_Fraction = 0;
			}
		}

		bool Due(int64_t Now) const { return !m_Rate || Now >= m_At; }
		int64_t At() const { return m_At; }
		int Rate() const { return m_Rate; }

		void Advance(int64_t Now)
		{
			if(!m_Rate)
				return;

			// 保留正常唤醒误差和非整数周期余数。若下一整帧也已错过，从当前时刻重新计时，
			// 避免加载结束后在相邻两轮突发提交相同的画面。
			m_Fraction += m_Remainder;
			m_At += m_Period;
			if(m_Fraction >= m_Rate)
			{
				m_Fraction -= m_Rate;
				++m_At;
			}
			if(m_At <= Now)
			{
				m_At = Now + m_Period;
				m_Fraction = m_Remainder;
			}
		}
	};

	CDeadline m_Update;
	CDeadline m_Render;
	bool m_Visible = false;

public:
	static constexpr int64_t NO_DEADLINE = std::numeric_limits<int64_t>::max();

	// 只控制主循环何时最晚醒来，不阻止提早收到的按键或网络包生效。
	// 隐藏时停用绘制时钟，仍允许加载阶段按更新节拍准备资源。
	[[nodiscard]] bool Begin(int64_t Now, int UpdateRate, int GraphicsRate, bool Visible)
	{
		const int RenderRate = !GraphicsRate || (UpdateRate && GraphicsRate >= UpdateRate) ? UpdateRate : GraphicsRate;
		m_Visible = Visible;
		m_Update.Configure(Now, UpdateRate);
		m_Render.Configure(Now, Visible ? RenderRate : 0);
		const bool UpdateDue = m_Update.Due(Now);
		if(UpdateDue)
			m_Update.Advance(Now);
		return Visible ? m_Render.Due(Now) : UpdateDue;
	}

	int RenderRate() const { return m_Render.Rate(); }

	void Submitted(int64_t Now) { m_Render.Advance(Now); }

	[[nodiscard]] int64_t WakeTime(int64_t Now, bool Inactive) const
	{
		// 后台已有更新上限，图形线程长时间占用时也不空转。再次激活会立即看到待提交帧。
		if(!m_Visible || (Inactive && m_Render.Due(Now)))
			return m_Update.At();
		// 同频时只保留实际绘制的相位，长时间占用后不为已经错开的旧节拍再唤醒一次。
		return m_Render.Rate() == m_Update.Rate() ? m_Render.At() : std::min(m_Update.At(), m_Render.At());
	}
};

#endif // ENGINE_CLIENT_FRAME_PACER_H
