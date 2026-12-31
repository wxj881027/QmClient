#ifndef ENGINE_CLIENT_FRAME_PACER_H
#define ENGINE_CLIENT_FRAME_PACER_H

#include <base/time.h>

#include <engine/shared/qm_loading_frame_budget.h>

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
	enum class EConnectionWork
	{
		NONE,
		WAITING,
		PREPARING,
	};

private:
	int64_t m_ConnectionAt = NO_DEADLINE;
	EConnectionWork m_ConnectionWork = EConnectionWork::NONE;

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

	// 地图工作与展示分开计时。渲染时沿用原有切片；低帧率时也能在两帧之间继续准备。
	// 网络或输入额外唤醒主循环时不重复领取同一片时间，也不推进绘制相位。
	[[nodiscard]] bool ScheduleConnection(int64_t Now, EConnectionWork Work, int DisplayRate, bool Submitting)
	{
		// 无限帧的前台主循环没有休眠截止时间，不能因进服产生一个新的限帧器。
		if(Work == EConnectionWork::NONE || (m_Visible && !m_Render.Rate()))
		{
			m_ConnectionWork = EConnectionWork::NONE;
			m_ConnectionAt = NO_DEADLINE;
			return Submitting;
		}
		const bool Changed = Work != m_ConnectionWork;
		m_ConnectionWork = Work;
		if(!Changed && !Submitting && Now < m_ConnectionAt)
			return false;

		// 后台即使只绘制 1 Hz，握手、收包和工作线程的完成通知也需要及时处理。
		if(Work == EConnectionWork::WAITING)
		{
			m_ConnectionAt = Now + time_freq() / 60;
			return Submitting;
		}

		const auto Budget = QmLoadingFrameBudget(DisplayRate).m_Resources.count();
		// 不在即将绘制前再插入一整个切片。后端忙时保留到期帧，不在后台反复空转。
		if(!Submitting && m_Visible && m_Render.At() > Now && m_Render.At() - Now <= Budget)
		{
			m_ConnectionAt = m_Render.At();
			return false;
		}
		// 不追赶因加载超时而错过的切片。两次准备之间为输入、网络和其他任务留出时间。
		m_ConnectionAt = Now + std::max<int64_t>(time_freq() / 1000, Budget * 2);
		return true;
	}

	void Submitted(int64_t Now) { m_Render.Advance(Now); }

	[[nodiscard]] int64_t WakeTime(int64_t Now, bool Inactive) const
	{
		// 后台已有更新上限，图形线程长时间占用时也不空转。再次激活会立即看到待提交帧。
		if(!m_Visible || (Inactive && m_Render.Due(Now)))
			return !m_Update.Rate() ? NO_DEADLINE : std::min(m_ConnectionAt, m_Update.At());
		// 同频时只保留实际绘制的相位，长时间占用后不为已经错开的旧节拍再唤醒一次。
		const int64_t NextFrame = m_Render.Rate() == m_Update.Rate() ? m_Render.At() : std::min(m_Update.At(), m_Render.At());
		return std::min(m_ConnectionAt, NextFrame);
	}
};

#endif // ENGINE_CLIENT_FRAME_PACER_H
