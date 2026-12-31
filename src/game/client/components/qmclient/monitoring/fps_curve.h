// 请抬头享受阳光｜日子很好 我很我---------致咩子
#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_MONITORING_FPS_CURVE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_MONITORING_FPS_CURVE_H

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

// FPS 实时曲线：纯算法与 CPU 栅格化，输出透明底、白色 alpha 蒙版纹理，
// 由监控面板按原主题强调色叠加，不依赖图形后端或配置，便于单元测试。
namespace qm_fps_curve
{
	inline constexpr int WIDTH = 640;
	inline constexpr int HEIGHT = 260;
	inline constexpr int HISTORY_CAPACITY = 75; // 60 秒窗口 + 两侧各 12.5% 余量
	inline constexpr double WINDOW_SECONDS = 60.0;
	inline constexpr double WINDOW_MARGIN_SECONDS = WINDOW_SECONDS * 0.125;
	inline constexpr float VALUE_MIN = 0.0f;
	inline constexpr float VALUE_MAX = 100.0f;
	inline constexpr float STROKE_WIDTH = 1.5f;
	inline constexpr float BASE_ALPHA = 0.30f;
	inline constexpr int GRID_COLUMNS = 6;
	inline constexpr int GRID_ROWS = 4;
	inline constexpr float GRID_ALPHA = 0.13f;
	inline constexpr float BORDER_ALPHA = 0.45f;
	inline constexpr float SLOPE_EPSILON = 1e-6f;
	inline constexpr float FLATTEN_TOLERANCE = 0.05f;

	struct SCanvas
	{
		int m_Width = WIDTH;
		int m_Height = HEIGHT;
		float m_StrokeWidth = STROKE_WIDTH;
		float m_FillAlpha = BASE_ALPHA;
	};

	struct SSample
	{
		double m_Time = 0.0;
		float m_Value = 0.0f; // 非有限值表示未知样本（null），在此断开
	};

	struct SBezier
	{
		float m_X0, m_Y0;
		float m_C1X, m_C1Y;
		float m_C2X, m_C2Y;
		float m_X1, m_Y1;
	};

	struct SRun
	{
		std::vector<SBezier> m_vSegments;
	};

	struct SPoint
	{
		float m_X;
		float m_Y;
	};

	inline float XForTime(double Time, double WindowStart, int Width = WIDTH)
	{
		return static_cast<float>((Time - WindowStart) / WINDOW_SECONDS * static_cast<double>(Width));
	}

	inline float YForValue(float Value, float ScaleMax = VALUE_MAX, int Height = HEIGHT, float StrokeWidth = STROKE_WIDTH)
	{
		if(!(ScaleMax > VALUE_MIN))
			ScaleMax = VALUE_MAX;
		if(Height <= 0)
			Height = HEIGHT;
		const float Clamped = std::clamp(std::isfinite(Value) ? Value : VALUE_MIN, VALUE_MIN, ScaleMax);
		const float UsableHeight = static_cast<float>(Height) - StrokeWidth * 0.5f;
		return static_cast<float>(Height) - (Clamped - VALUE_MIN) / (ScaleMax - VALUE_MIN) * UsableHeight;
	}

	// 量程以 0–100 为基准；客户端实际 FPS 超过 100 时按 1/2/5 档位扩展，避免整条曲线贴顶。
	inline float ChooseValueMax(const SSample *pSamples, size_t NumSamples, double WindowStart = 0.0)
	{
		float Peak = VALUE_MAX;
		const double MinTime = WindowStart - WINDOW_MARGIN_SECONDS;
		const double MaxTime = WindowStart + WINDOW_SECONDS + WINDOW_MARGIN_SECONDS;
		for(size_t i = 0; i < NumSamples; ++i)
		{
			const SSample &Sample = pSamples[i];
			if(!std::isfinite(Sample.m_Time) || !std::isfinite(Sample.m_Value))
				continue;
			if(Sample.m_Time < MinTime || Sample.m_Time > MaxTime)
				continue;
			Peak = std::max(Peak, Sample.m_Value);
		}
		if(Peak <= VALUE_MAX)
			return VALUE_MAX;
		float Base = VALUE_MAX;
		while(true)
		{
			for(const float Step : {1.0f, 2.0f, 5.0f})
			{
				const float Candidate = Base * Step;
				if(Candidate >= Peak)
					return Candidate;
			}
			Base *= 10.0f;
		}
	}

	inline float AreaRowAlpha(int Row, const SCanvas &Canvas = {})
	{
		const float Height = static_cast<float>(Canvas.m_Height);
		const float Y = static_cast<float>(Row) + 0.5f;
		const float UsableHeight = Height - Canvas.m_StrokeWidth * 0.5f;
		const float Ratio = UsableHeight > 0.0f ? (Height - Y) / UsableHeight : 0.0f;
		return Canvas.m_FillAlpha * std::clamp(Ratio, 0.0f, 1.0f);
	}

	// 单调三次 Hermite：同号相邻段取加权调和平均切线，异号归零，避免过冲。
	inline std::vector<SRun> BuildRuns(const SSample *pSamples, size_t NumSamples, double WindowStart = 0.0, float ScaleMax = VALUE_MAX, const SCanvas &Canvas = {})
	{
		std::vector<SSample> vWindow;
		vWindow.reserve(NumSamples);
		const double MinTime = WindowStart - WINDOW_MARGIN_SECONDS;
		const double MaxTime = WindowStart + WINDOW_SECONDS + WINDOW_MARGIN_SECONDS;
		for(size_t i = 0; i < NumSamples; ++i)
		{
			if(!std::isfinite(pSamples[i].m_Time))
				continue;
			if(pSamples[i].m_Time < MinTime || pSamples[i].m_Time > MaxTime)
				continue;
			vWindow.push_back(pSamples[i]);
		}
		std::stable_sort(vWindow.begin(), vWindow.end(), [](const SSample &Left, const SSample &Right) {
			return Left.m_Time < Right.m_Time;
		});

		std::vector<SRun> vRuns;
		std::vector<SPoint> vPoints;
		const auto Flush = [&]() {
			if(vPoints.size() >= 2)
			{
				const size_t Count = vPoints.size();
				std::vector<float> vSlopes(Count - 1);
				for(size_t i = 0; i + 1 < Count; ++i)
				{
					const float Dx = vPoints[i + 1].m_X - vPoints[i].m_X;
					const float Dy = vPoints[i + 1].m_Y - vPoints[i].m_Y;
					vSlopes[i] = Dy / std::max(Dx, SLOPE_EPSILON);
				}

				std::vector<float> vTangents(Count);
				vTangents.front() = vSlopes.front();
				vTangents.back() = vSlopes.back();
				for(size_t i = 1; i + 1 < Count; ++i)
				{
					const float S1 = vSlopes[i - 1];
					const float S2 = vSlopes[i];
					if((S1 > 0.0f && S2 > 0.0f) || (S1 < 0.0f && S2 < 0.0f))
					{
						const float H1 = vPoints[i].m_X - vPoints[i - 1].m_X;
						const float H2 = vPoints[i + 1].m_X - vPoints[i].m_X;
						const float L = 2.0f * H2 + H1;
						const float R = H2 + 2.0f * H1;
						const float Denom = L / S1 + R / S2;
						vTangents[i] = std::abs(Denom) > SLOPE_EPSILON ? (L + R) / Denom : 0.0f;
					}
					else
					{
						vTangents[i] = 0.0f;
					}
				}

				SRun Run;
				Run.m_vSegments.reserve(Count - 1);
				for(size_t i = 0; i + 1 < Count; ++i)
				{
					const SPoint &StartPoint = vPoints[i];
					const SPoint &EndPoint = vPoints[i + 1];
					const float Dx = EndPoint.m_X - StartPoint.m_X;
					Run.m_vSegments.push_back({
						StartPoint.m_X,
						StartPoint.m_Y,
						StartPoint.m_X + Dx / 3.0f,
						StartPoint.m_Y + vTangents[i] * Dx / 3.0f,
						EndPoint.m_X - Dx / 3.0f,
						EndPoint.m_Y - vTangents[i + 1] * Dx / 3.0f,
						EndPoint.m_X,
						EndPoint.m_Y,
					});
				}
				vRuns.push_back(std::move(Run));
			}
			vPoints.clear();
		};

		for(const SSample &Sample : vWindow)
		{
			if(!std::isfinite(Sample.m_Value))
			{
				Flush();
				continue;
			}
			vPoints.push_back({XForTime(Sample.m_Time, WindowStart, Canvas.m_Width), YForValue(Sample.m_Value, ScaleMax, Canvas.m_Height, Canvas.m_StrokeWidth)});
		}
		Flush();
		return vRuns;
	}

	inline void FlattenCubic(const SBezier &Segment, int Depth, std::vector<SPoint> &vOut)
	{
		const float Dx = Segment.m_X1 - Segment.m_X0;
		const float Dy = Segment.m_Y1 - Segment.m_Y0;
		const float Length = std::sqrt(Dx * Dx + Dy * Dy);
		bool Flat = Depth <= 0;
		if(!Flat && Length > 1e-6f)
		{
			const float D1 = std::abs((Segment.m_C1X - Segment.m_X0) * Dy - (Segment.m_C1Y - Segment.m_Y0) * Dx) / Length;
			const float D2 = std::abs((Segment.m_C2X - Segment.m_X0) * Dy - (Segment.m_C2Y - Segment.m_Y0) * Dx) / Length;
			Flat = std::max(D1, D2) <= FLATTEN_TOLERANCE;
		}
		else if(!Flat)
		{
			Flat = std::abs(Segment.m_C1X - Segment.m_X0) + std::abs(Segment.m_C1Y - Segment.m_Y0) + std::abs(Segment.m_C2X - Segment.m_X1) + std::abs(Segment.m_C2Y - Segment.m_Y1) <= FLATTEN_TOLERANCE;
		}
		if(Flat)
		{
			vOut.push_back(SPoint{Segment.m_X1, Segment.m_Y1});
			return;
		}

		const float P01X = (Segment.m_X0 + Segment.m_C1X) * 0.5f;
		const float P01Y = (Segment.m_Y0 + Segment.m_C1Y) * 0.5f;
		const float P12X = (Segment.m_C1X + Segment.m_C2X) * 0.5f;
		const float P12Y = (Segment.m_C1Y + Segment.m_C2Y) * 0.5f;
		const float P23X = (Segment.m_C2X + Segment.m_X1) * 0.5f;
		const float P23Y = (Segment.m_C2Y + Segment.m_Y1) * 0.5f;
		const float P012X = (P01X + P12X) * 0.5f;
		const float P012Y = (P01Y + P12Y) * 0.5f;
		const float P123X = (P12X + P23X) * 0.5f;
		const float P123Y = (P12Y + P23Y) * 0.5f;
		const float MidX = (P012X + P123X) * 0.5f;
		const float MidY = (P012Y + P123Y) * 0.5f;

		const SBezier Left = {
			Segment.m_X0,
			Segment.m_Y0,
			P01X,
			P01Y,
			P012X,
			P012Y,
			MidX,
			MidY,
		};
		const SBezier Right = {
			MidX,
			MidY,
			P123X,
			P123Y,
			P23X,
			P23Y,
			Segment.m_X1,
			Segment.m_Y1,
		};
		FlattenCubic(Left, Depth - 1, vOut);
		FlattenCubic(Right, Depth - 1, vOut);
	}

	inline void CombineAlpha(float &Slot, float Alpha)
	{
		if(Alpha <= 0.0f)
			return;
		Slot = 1.0f - (1.0f - Slot) * (1.0f - std::min(Alpha, 1.0f));
	}

	inline void RasterizeFill(const std::vector<SPoint> &vPoints, const std::vector<float> &vRowAlpha, std::vector<float> &vAlpha, const SCanvas &Canvas)
	{
		if(vPoints.size() < 2)
			return;
		const float StartX = vPoints.front().m_X;
		const float EndX = vPoints.back().m_X;
		if(!(EndX > StartX))
			return;
		size_t SegmentIndex = 0;
		for(int Column = 0; Column < Canvas.m_Width; ++Column)
		{
			const float CellLeft = static_cast<float>(Column);
			const float CellRight = CellLeft + 1.0f;
			const float Overlap = std::min(CellRight, EndX) - std::max(CellLeft, StartX);
			if(Overlap <= 0.0f)
				continue;
			const float CoverageX = std::min(Overlap, 1.0f);
			const float SampleX = std::clamp(CellLeft + 0.5f, StartX, EndX);
			while(SegmentIndex + 2 < vPoints.size() && vPoints[SegmentIndex + 1].m_X <= SampleX)
				++SegmentIndex;
			const SPoint &A = vPoints[SegmentIndex];
			const SPoint &B = vPoints[SegmentIndex + 1];
			const float Span = B.m_X - A.m_X;
			const float T = Span > SLOPE_EPSILON ? (SampleX - A.m_X) / Span : 0.0f;
			const float CurveY = A.m_Y + (B.m_Y - A.m_Y) * T;
			const int FirstRow = std::clamp(static_cast<int>(std::floor(CurveY)), 0, Canvas.m_Height);
			for(int Row = FirstRow; Row < Canvas.m_Height; ++Row)
			{
				const float CoverageY = std::clamp(static_cast<float>(Row + 1) - CurveY, 0.0f, 1.0f);
				if(CoverageY <= 0.0f)
					continue;
				float &Slot = vAlpha[static_cast<size_t>(Row) * Canvas.m_Width + Column];
				CombineAlpha(Slot, vRowAlpha[Row] * CoverageX * CoverageY);
			}
		}
	}

	inline void RasterizeStrokeSegment(const SPoint &A, const SPoint &B, bool ButtStart, bool ButtEnd, std::vector<float> &vAlpha, const SCanvas &Canvas)
	{
		const float Dx = B.m_X - A.m_X;
		const float Dy = B.m_Y - A.m_Y;
		const float LengthSq = Dx * Dx + Dy * Dy;
		if(LengthSq <= 1e-8f)
			return;
		const float Length = std::sqrt(LengthSq);
		const float Ux = Dx / Length;
		const float Uy = Dy / Length;
		const float Radius = Canvas.m_StrokeWidth * 0.5f;
		const float Bound = Radius + 1.0f;
		const int MinX = std::max(0, static_cast<int>(std::floor(std::min(A.m_X, B.m_X) - Bound)));
		const int MaxX = std::min(Canvas.m_Width - 1, static_cast<int>(std::ceil(std::max(A.m_X, B.m_X) + Bound)));
		const int MinY = std::max(0, static_cast<int>(std::floor(std::min(A.m_Y, B.m_Y) - Bound)));
		const int MaxY = std::min(Canvas.m_Height - 1, static_cast<int>(std::ceil(std::max(A.m_Y, B.m_Y) + Bound)));
		for(int PixelY = MinY; PixelY <= MaxY; ++PixelY)
		{
			for(int PixelX = MinX; PixelX <= MaxX; ++PixelX)
			{
				const float Qx = PixelX + 0.5f - A.m_X;
				const float Qy = PixelY + 0.5f - A.m_Y;
				const float Projection = Qx * Ux + Qy * Uy;
				if(ButtStart && Projection < 0.0f)
					continue;
				if(ButtEnd && Projection > Length)
					continue;
				const float Clamped = std::clamp(Projection, 0.0f, Length);
				const float DxToLine = Qx - Clamped * Ux;
				const float DyToLine = Qy - Clamped * Uy;
				const float Distance = std::sqrt(DxToLine * DxToLine + DyToLine * DyToLine);
				const float Coverage = std::clamp(Radius + 0.5f - Distance, 0.0f, 1.0f);
				if(Coverage <= 0.0f)
					continue;
				float &Slot = vAlpha[static_cast<size_t>(PixelY) * Canvas.m_Width + PixelX];
				CombineAlpha(Slot, Coverage);
			}
		}
	}

	// 输出白色 RGBA 蒙版：RGB 恒为 255，A 为曲线描边与渐变填充的合成透明度。
	inline void RenderMask(uint8_t *pRgba, const SSample *pSamples, size_t NumSamples, double WindowStart, const SCanvas &Canvas, float ScaleMax = 0.0f)
	{
		if(Canvas.m_Width <= 0 || Canvas.m_Height <= 0)
			return;
		const size_t PixelCount = static_cast<size_t>(Canvas.m_Width) * Canvas.m_Height;
		for(size_t i = 0; i < PixelCount; ++i)
		{
			pRgba[i * 4 + 0] = 255;
			pRgba[i * 4 + 1] = 255;
			pRgba[i * 4 + 2] = 255;
			pRgba[i * 4 + 3] = 0;
		}

		std::vector<float> vRowAlpha(Canvas.m_Height, 0.0f);
		for(int Row = 0; Row < Canvas.m_Height; ++Row)
			vRowAlpha[Row] = AreaRowAlpha(Row, Canvas);

		const float ResolvedScaleMax = ScaleMax > VALUE_MIN ? ScaleMax : ChooseValueMax(pSamples, NumSamples, WindowStart);
		const std::vector<SRun> vRuns = BuildRuns(pSamples, NumSamples, WindowStart, ResolvedScaleMax, Canvas);
		std::vector<float> vAlpha(PixelCount, 0.0f);
		std::vector<SPoint> vPoints;
		vPoints.reserve(512);
		for(const SRun &Run : vRuns)
		{
			if(Run.m_vSegments.empty())
				continue;
			vPoints.clear();
			vPoints.push_back({Run.m_vSegments.front().m_X0, Run.m_vSegments.front().m_Y0});
			for(const SBezier &Segment : Run.m_vSegments)
				FlattenCubic(Segment, 12, vPoints);

			RasterizeFill(vPoints, vRowAlpha, vAlpha, Canvas);
			for(size_t i = 0; i + 1 < vPoints.size(); ++i)
				RasterizeStrokeSegment(vPoints[i], vPoints[i + 1], i == 0, i + 2 == vPoints.size(), vAlpha, Canvas);
		}

		for(size_t i = 0; i < PixelCount; ++i)
			pRgba[i * 4 + 3] = static_cast<uint8_t>(std::clamp<long>(std::lround(vAlpha[i] * 255.0f), 0, 255));
	}
} // namespace qm_fps_curve

#endif
