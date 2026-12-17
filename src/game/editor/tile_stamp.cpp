#include "tile_stamp.h"

#include <array>
#include <cmath>

namespace
{
	struct SRow
	{
		int m_Left;
		int m_Right;
	};

	using TRows = std::array<SRow, CEditorTileStamp::MAX_SIZE>;

	// 将凸多边形贴合输入的外接矩形。以格中心为采样点，尖端也至少占一格。
	void PolygonRows(TRows &aRows, int Width, int Height, int Sides)
	{
		std::array<double, CEditorTileStamp::MAX_SIDES> aX, aY;
		for(int i = 0; i < Sides; ++i)
		{
			const double Angle = 2.0 * std::acos(-1.0) * i / Sides;
			aX[i] = std::sin(Angle);
			aY[i] = -std::cos(Angle);
		}
		const auto Fit = [Sides](auto &aValues, int Size) {
			const auto Range = std::minmax_element(aValues.begin(), aValues.begin() + Sides);
			const double Start = *Range.first;
			const double Scale = (Size - 1) / (*Range.second - Start);
			for(int i = 0; i < Sides; ++i)
				aValues[i] = (aValues[i] - Start) * Scale;
		};
		Fit(aX, Width);
		Fit(aY, Height);
		for(int y = 0; y < Height; ++y)
		{
			double Left = Width - 1;
			double Right = 0;
			for(int i = 0, j = Sides - 1; i < Sides; j = i++)
			{
				const double Dy = aY[i] - aY[j];
				if(std::abs(Dy) < 0.00001 || y < std::min(aY[i], aY[j]) - 0.00001 || y > std::max(aY[i], aY[j]) + 0.00001)
					continue;
				const double X = aX[j] + (aX[i] - aX[j]) * std::clamp((y - aY[j]) / Dy, 0.0, 1.0);
				Left = std::min(Left, X);
				Right = std::max(Right, X);
			}
			// 宽扁的多边形可能没有扫描线正好穿过左右顶点。
			for(int i = 0; i < Sides; ++i)
			{
				if(std::abs(aY[i] - y) <= 0.50001)
				{
					Left = std::min(Left, aX[i]);
					Right = std::max(Right, aX[i]);
				}
			}
			aRows[y] = {static_cast<int>(std::ceil(Left - 0.50001)), static_cast<int>(std::floor(Right + 0.50001))};
		}
	}
}

bool CEditorTileStamp::SSettings::operator==(const SSettings &Other) const
{
	return m_Shape == Other.m_Shape && m_Radius == Other.m_Radius &&
	       m_Width == Other.m_Width && m_Height == Other.m_Height &&
	       m_Sides == Other.m_Sides && m_Outline == Other.m_Outline && m_Thickness == Other.m_Thickness;
}

void CEditorTileStamp::Update(SSettings Settings)
{
	Settings.m_Radius = std::clamp(Settings.m_Radius, 1, MAX_RADIUS);
	Settings.m_Width = std::clamp(Settings.m_Width, 1, MAX_SIZE);
	Settings.m_Height = std::clamp(Settings.m_Height, 1, MAX_SIZE);
	Settings.m_Thickness = std::clamp(Settings.m_Thickness, 1, MAX_THICKNESS);
	Settings.m_Sides = std::clamp(Settings.m_Sides, 3, MAX_SIDES);
	if(m_Width != 0 && m_LastSettings == Settings)
		return;

	m_LastSettings = Settings;
	const bool Circle = Settings.m_Shape == EShape::CIRCLE;
	m_Width = Circle ? 2 * Settings.m_Radius + 1 : Settings.m_Width;
	m_Height = Circle ? m_Width : Settings.m_Height;
	m_NumTiles = 0;
	m_vSpans.clear();
	m_vSpans.reserve(2 * m_Height);

	TRows aRows{};
	if(m_Height == 1 || m_Width == 1 || Settings.m_Shape == EShape::RECT)
		std::fill_n(aRows.begin(), m_Height, SRow{0, m_Width - 1});
	else if(Circle || Settings.m_Shape == EShape::ELLIPSE)
	{
		const double Rx = (m_Width - 1) * 0.5;
		const double Ry = (m_Height - 1) * 0.5;
		for(int y = 0; y < m_Height; ++y)
		{
			// 沿两轴用同一判据取格中心，避免圆的上下端只剩一个突出的格子。
			const double Dy = y - Ry;
			const double Dx2 = Rx * (Rx + 1.0) * (1.0 - Dy * Dy / (Ry * (Ry + 1.0)));
			int Left = 0;
			if(std::abs(Dy) > 0.5)
			{
				while(Left + 1 <= Rx + 0.5 && (Left - Rx) * (Left - Rx) >= Dx2 - 1e-8)
					++Left;
				Left = std::min(Left, (m_Width - 1) / 2);
			}
			aRows[y] = {Left, m_Width - 1 - Left};
		}
	}
	else
		PolygonRows(aRows, m_Width, m_Height, Settings.m_Shape == EShape::TRIANGLE ? 3 : Settings.m_Sides);

	// 描边从外往里收，取相邻行的交集，避免斜边断开或描边超出给定尺寸。
	for(int y = 0; y < m_Height; ++y)
	{
		const auto AddSpan = [&](int Left, int Right) {
			if(Left <= Right)
			{
				m_vSpans.push_back({y - m_Height / 2, Left - m_Width / 2, Right - m_Width / 2});
				m_NumTiles += Right - Left + 1;
			}
		};
		const SRow Outer = aRows[y];
		const int Inset = Settings.m_Thickness;
		if(!Settings.m_Outline || y < Inset || y + Inset >= m_Height)
		{
			AddSpan(Outer.m_Left, Outer.m_Right);
			continue;
		}
		SRow Inner = Outer;
		for(int Offset = -Inset; Offset <= Inset; ++Offset)
		{
			const SRow Row = aRows[y + Offset];
			const int Padding = Inset - std::abs(Offset);
			Inner.m_Left = std::max(Inner.m_Left, Row.m_Left + Padding);
			Inner.m_Right = std::min(Inner.m_Right, Row.m_Right - Padding);
		}
		if(Inner.m_Left > Inner.m_Right)
			AddSpan(Outer.m_Left, Outer.m_Right);
		else
		{
			AddSpan(Outer.m_Left, Inner.m_Left - 1);
			AddSpan(Inner.m_Right + 1, Outer.m_Right);
		}
	}
}
