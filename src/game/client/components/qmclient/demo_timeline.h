#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_DEMO_TIMELINE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_DEMO_TIMELINE_H

#include "demo_clips.h"

#include <game/client/ui_rect.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace qm_demo_clips
{
	class CTimeline
	{
		int m_First = 0;
		int m_Last = 1;
		double m_Left = 0.0;
		double m_Length = 1.0;

		double Span() const { return static_cast<double>(m_Last) - m_First; }
		void Window(double Left, double Length)
		{
			m_Length = std::clamp(Length, std::min(Span(), 8.0), Span());
			m_Left = std::clamp(Left, static_cast<double>(m_First), m_Last - m_Length);
		}

	public:
		void Reset(int First, int Last)
		{
			m_First = std::max(0, First);
			m_Last = std::max(m_First, Last);
			Fit();
		}
		void Fit() { Window(m_First, Span()); }
		void Focus(int Start, int End)
		{
			const double Padding = (static_cast<double>(End) - Start) * 0.10;
			Window(Start - Padding, End - static_cast<double>(Start) + 2.0 * Padding);
		}
		double Left() const { return m_Left; }
		double Right() const { return m_Left + m_Length; }
		double Length() const { return m_Length; }
		double Fraction(double Tick) const { return m_Length > 0.0 ? (Tick - m_Left) / m_Length : 0.0; }
		int TickAt(double Fraction) const { return static_cast<int>(std::round(m_Left + std::clamp(Fraction, 0.0, 1.0) * m_Length)); }
		void Zoom(double Fraction, bool In)
		{
			Fraction = std::clamp(Fraction, 0.0, 1.0);
			const double NewLength = std::clamp(m_Length * (In ? 0.75 : 1.0 / 0.75), std::min(Span(), 8.0), Span());
			Window(m_Left + Fraction * (m_Length - NewLength), NewLength);
		}
		float PanFraction() const { return Span() > m_Length ? static_cast<float>((m_Left - m_First) / (Span() - m_Length)) : 0.0f; }
		void Pan(float Fraction) { Window(m_First + std::clamp(Fraction, 0.0f, 1.0f) * (Span() - m_Length), m_Length); }

		int RulerStep(int TargetLabels) const
		{
			const double Desired = std::max(1.0, m_Length / std::max(1, TargetLabels));
			double Scale = 1.0;
			while(Scale * 10.0 <= Desired)
				Scale *= 10.0;
			const double Step = Desired <= Scale ? Scale : Desired <= Scale * 2.0 ? Scale * 2.0 :
							       Desired <= Scale * 5.0         ? Scale * 5.0 :
												Scale * 10.0;
			return static_cast<int>(std::min(Step, static_cast<double>(std::numeric_limits<int>::max())));
		}

		int Snap(int Tick, double Distance, std::span<const int> Markers, std::span<const SClip> Clips, int ExcludedId = 0) const
		{
			int Best = std::clamp(Tick, m_First, m_Last);
			const auto Check = [&](int Point) {
				if(Point < m_First || Point > m_Last)
					return;
				const double Delta = std::abs(static_cast<double>(Point) - Tick);
				if(Delta <= Distance)
				{
					Best = Point;
					Distance = Delta;
				}
			};
			for(int Marker : Markers)
				Check(Marker);
			for(const auto &Clip : Clips)
			{
				if(Clip.m_Id == ExcludedId)
					continue;
				Check(Clip.m_StartTick);
				Check(Clip.m_EndTick);
			}
			return Best;
		}
	};

	struct SDockLayout
	{
		CUIRect m_Dock;
		bool m_SideBySide;
	};

	inline SDockLayout DockLayout(const CUIRect &Screen, float Margin, float PreferredHeight, float MinColumnsWidth)
	{
		const float InsetX = std::min(Margin, Screen.w * 0.5f);
		const float InsetY = std::min(Margin, Screen.h * 0.5f);
		const float Width = std::max(0.0f, Screen.w - 2.0f * InsetX);
		const float Height = std::min({PreferredHeight, Screen.h * 0.56f, std::max(0.0f, Screen.h - 2.0f * InsetY)});
		return {{Screen.x + InsetX, Screen.y + Screen.h - InsetY - Height, Width, Height}, Width >= MinColumnsWidth};
	}
}

#endif
