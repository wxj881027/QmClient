#ifndef ENGINE_CLIENT_PREDICTION_TIMELINE_H
#define ENGINE_CLIENT_PREDICTION_TIMELINE_H

#include "enums.h"
#include "prediction_window.h"
#include "smooth_time.h"

#include <array>
#include <cstdint>

// 两个快照时钟共用一个输入时钟。只在主循环发布一份不可变的本帧样本。
// 发包、校正、场景和诊断读的是同一时间点，等待网络时的试算不会覆盖它。
class CPredictionTimeline
{
public:
	struct SFrame
	{
		SPredictionWindow m_Window{};
		int64_t m_AppliedMargin = 0;
		int m_Connection = -1;
	};

private:
	std::array<CSmoothTime, NUM_DUMMIES> m_aGame{};
	CSmoothTime m_Predicted{};
	SFrame m_Frame;

public:
	explicit CPredictionTimeline(int64_t Now)
	{
		for(auto &Game : m_aGame)
			Game.Init(0, Now);
		m_Predicted.Init(0, Now);
	}

	void ResetGame(int Conn, int64_t Target, int64_t Now)
	{
		m_aGame[Conn].Init(Target, Now);
		if(m_Frame.m_Connection == Conn)
			m_Frame.m_Connection = -1;
	}

	void ResetPrediction(int64_t Target, int64_t Now, bool InitialSnapshot = false)
	{
		m_Predicted.Init(Target, Now);
		if(InitialSnapshot)
			m_Predicted.SetAdjustSpeed(CSmoothTime::ADJUSTDIRECTION_UP, 1000.0f);
		m_Frame.m_Connection = -1;
	}

	void CorrectGame(int Conn, CGraph &Graph, int64_t Target, int Left, int64_t Now)
	{
		m_aGame[Conn].Update(&Graph, Target, Left, CSmoothTime::ADJUSTDIRECTION_DOWN, Now);
		if(m_Frame.m_Connection == Conn)
			m_Frame.m_Connection = -1;
	}

	CSmoothTime::EUpdateStatus CorrectPrediction(CGraph &Graph, int64_t Target, int Left, int64_t Now)
	{
		m_Frame.m_Connection = -1;
		return m_Predicted.Update(&Graph, Target, Left, CSmoothTime::ADJUSTDIRECTION_UP, Now);
	}

	int64_t GameAt(int Conn, int64_t Now) const { return m_aGame[Conn].GetWithoutMargin(Now); }
	int64_t PredictAt(int64_t Now) const { return m_Predicted.Get(Now); }
	bool SmoothMargin() const { return m_Predicted.SmoothMargin(); }

	void BeginFrame(int Conn, int64_t Now, bool Smooth, const auto &ChooseMargin)
	{
		const int64_t Game = GameAt(Conn, Now);
		const int64_t Base = m_Predicted.GetWithoutMargin(Now);
		// 自适应算法只看未加边距的时间，避免把上帧的保护量当成网络延迟。
		const int64_t Margin = m_Predicted.UpdateMargin(ChooseMargin(Base, Game), Now, Smooth);
		m_Frame = {{Now, Game, Base + Margin}, Margin, Conn};
	}

	SFrame FrameAt(int Conn, int64_t Now) const
	{
		if(m_Frame.m_Connection == Conn && m_Frame.m_Window.m_At == Now)
			return m_Frame;
		// 切分身、重置时钟或在快照回调中查询时，不能复用前一个视角的值。
		const int64_t Margin = m_Predicted.AppliedMargin(Now);
		return {{Now, GameAt(Conn, Now), m_Predicted.GetWithoutMargin(Now) + Margin}, Margin, Conn};
	}
};

#endif
