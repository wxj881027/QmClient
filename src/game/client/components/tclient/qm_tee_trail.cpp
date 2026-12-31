// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include "qm_tee_trail.h"

#include <base/math.h>

#include <game/client/components/qmclient/tee_trail_styles.h>
#include <game/client/components/qmclient/trail_band_geometry.h>
#include <game/client/components/qmclient/trail_band_section.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <span>

namespace
{
	using namespace qm_tee_trail;
	using SSample = SStyleSample;

	constexpr float s_aLifeFactors[STYLE_COUNT] = {
		// 原版与三种旧艺术样式
		1.0f,
		0.9f,
		1.25f,
		1.0f,
		// 4、5 是旧配置编号，不会作为已解析样式传入
		1.0f,
		1.0f,
		// 极光、水墨、焰灵、星链、黑闪
		1.15f,
		1.35f,
		1.25f,
		1.45f,
		1.2f,
	};

	float Smooth(float X)
	{
		X = std::clamp(X, 0.0f, 1.0f);
		return X * X * (3.0f - 2.0f * X);
	}

	vec2 Unit(vec2 V, vec2 Fallback = vec2(1, 0))
	{
		const float Len = length(V);
		return Len > 0.0001f ? V / Len : Fallback;
	}

	ColorRGBA Tint(ColorRGBA A, ColorRGBA B, float T)
	{
		return ColorRGBA(mix(A.r, B.r, T), mix(A.g, B.g, T), mix(A.b, B.b, T), mix(A.a, B.a, T));
	}

	struct SBandPoint
	{
		vec2 m_Pos;
		float m_Left, m_Right;
		ColorRGBA m_Color;
	};
}

std::optional<int64_t> qm_tee_trail::TickFromTime(double Time)
{
	// 最大int64转double会舍入到2^63，必须在转换前排除这个上界。
	if(!std::isfinite(Time) || Time < 0.0 || Time >= static_cast<double>(std::numeric_limits<int64_t>::max()))
		return std::nullopt;
	return static_cast<int64_t>(Time);
}

float qm_tee_trail::LegacySpeed(float Segment, int64_t TickA, int64_t TickB)
{
	const uint64_t Difference = TickA >= TickB ? static_cast<uint64_t>(TickA) - static_cast<uint64_t>(TickB) :
						     static_cast<uint64_t>(TickB) - static_cast<uint64_t>(TickA);
	return Segment / std::max(0.01f, static_cast<float>(Difference));
}

qm_tee_trail::SPreparedCurve qm_tee_trail::PrepareCurve(vec2 P0, vec2 P1, vec2 P2, vec2 P3)
{
	// 限制三次曲线切向量，折返时压短到零，避免普通 Catmull-Rom 在尖角处过冲。
	const float D = distance(P1, P2);
	const vec2 Segment = Unit(P2 - P1);
	const vec2 Before = Unit(P1 - P0, Segment);
	const vec2 After = Unit(P3 - P2, Segment);
	const vec2 M1 = Unit(Before + Segment, Segment) * D * std::max(0.0f, dot(Before, Segment));
	const vec2 M2 = Unit(Segment + After, Segment) * D * std::max(0.0f, dot(Segment, After));
	return {P1, P2, M1, M2};
}

vec2 qm_tee_trail::SPreparedCurve::Evaluate(float T) const
{
	return m_Start * (2 * T * T * T - 3 * T * T + 1) + m_StartTangent * (T * T * T - 2 * T * T + T) + m_End * (-2 * T * T * T + 3 * T * T) + m_EndTangent * (T * T * T - T * T);
}

void qm_tee_trail::CTrailClock::Reset()
{
	m_LastGameTime = -1.0;
	m_Time = 0.0;
}

double qm_tee_trail::CTrailClock::Update(double GameTime, double FrameTicks, bool SwitchSource)
{
	if(m_LastGameTime < 0.0)
		m_Time = GameTime;
	else
		m_Time += SwitchSource ? std::max(0.0, FrameTicks) : GameTime - m_LastGameTime;
	m_LastGameTime = GameTime;
	return m_Time;
}

ColorRGBA qm_tee_trail::STrailPalette::Sample(const CTrailPart &Point) const
{
	switch(m_Mode)
	{
	case EMode::RAINBOW:
	{
		const double Period = std::max(5, m_Length) * 2.0;
		const double Phase = m_ClientId * 0.37;
		return color_cast<ColorRGBA>(ColorHSLA(float(std::fmod(Point.m_Time / Period + Phase, 1.0)), 1.0f, 0.5f)).WithAlpha(m_Color.a);
	}
	case EMode::SPEED:
		return color_cast<ColorRGBA>(ColorHSLA(0.66f * (1 - std::clamp(Point.m_Speed / 30.0f, 0.0f, 1.0f)), 1.0f, 0.55f)).WithAlpha(m_Color.a);
	case EMode::RANDOM:
	{
		const unsigned Seed = unsigned(m_ClientId) * 0x45d9f3bu + unsigned(Point.m_Tick) * 0x119de1f3u;
		return color_cast<ColorRGBA>(ColorHSLA((Seed & 0xffff) / 65535.0f, 1.0f, 0.55f)).WithAlpha(m_Color.a);
	}
	default:
		return m_Color;
	}
}

void qm_tee_trail::CTrailState::PrepareColors(const STrailPalette &Palette)
{
	// 环形队列只在最新一端写入。固定点的时间、tick 和速度不随帧变化，渐隐仍由几何阶段逐帧计算。
	const size_t Changed = m_Palette == Palette ? std::min(m_Uncolored, m_Count) : m_Count;
	for(size_t i = 0; i < Changed; ++i)
	{
		auto &Point = m_aPoints[(m_First + m_Count - 1 - i) % MAX_POINTS];
		Point.m_Col = Palette.Sample(Point);
	}
	m_Head.m_Col = Palette.Sample(m_Head);
	m_Palette = Palette;
	m_Uncolored = 0;
}

void qm_tee_trail::CTrailState::Reset()
{
	m_First = m_Count = 0;
	m_Uncolored = 0;
	m_LastTime = -1.0;
	m_Carry = 0.0;
	m_LastSpeed = 0.0f;
	m_Head = CTrailPart();
}

void qm_tee_trail::CTrailState::IncludePosition(vec2 Pos)
{
	m_MinPos.x = std::min(m_MinPos.x, Pos.x);
	m_MinPos.y = std::min(m_MinPos.y, Pos.y);
	m_MaxPos.x = std::max(m_MaxPos.x, Pos.x);
	m_MaxPos.y = std::max(m_MaxPos.y, Pos.y);
}

void qm_tee_trail::CTrailState::Push(const CTrailPart &Point)
{
	// 只扩张固定采样点的范围。过期和环形覆盖最多让范围偏大，移动端帽单独检查。
	if(m_Count == 0)
		m_MinPos = m_MaxPos = Point.m_Pos;
	else
		IncludePosition(Point.m_Pos);
	if(m_Count == MAX_POINTS)
	{
		m_First = (m_First + 1) % MAX_POINTS;
		--m_Count;
	}
	m_aPoints[(m_First + m_Count++) % MAX_POINTS] = Point;
	m_Uncolored = std::min(m_Uncolored + 1, m_Count);
}

void qm_tee_trail::CTrailState::Update(vec2 Position, double Time, float Speed, float Life, EUpdateMode Mode)
{
	const auto Tick = TickFromTime(Time);
	if(!std::isfinite(Position.x) || !std::isfinite(Position.y) || !Tick || !std::isfinite(Speed))
	{
		Reset();
		return;
	}
	Speed = std::max(0.0f, Speed);
	Life = std::clamp(Life, 1.0f, 400.0f);
	const double Dt = Time - m_LastTime;
	const bool ResetHistory = Mode == EUpdateMode::RESET || Dt < 0 || Dt > 12.5;
	const float Dist = m_LastTime >= 0 && !ResetHistory ? distance(Position, m_LastPos) : 0.0f;
	if(!std::isfinite(Dist))
	{
		Reset();
		return;
	}
	const bool PositionJump = m_LastTime >= 0 && Dist > 48.0 + std::max(Speed, m_LastSpeed) * std::max(Dt, 0.0) * 2.5;
	// 长帧间隔不猜测漏掉的运动；正常高速位移由速度预算区分，允许补齐多个中间点。
	if(ResetHistory || (PositionJump && Mode != EUpdateMode::KEEP_HISTORY))
		Reset();
	while(m_Count > 0 && Time - m_aPoints[m_First].m_Time >= m_aPoints[m_First].m_Life)
	{
		m_First = (m_First + 1) % MAX_POINTS;
		--m_Count;
	}
	const bool Split = Mode == EUpdateMode::KEEP_HISTORY && PositionJump && m_LastTime >= 0 && m_Count > 0;
	if(m_LastTime < 0 || m_Count == 0 || Split)
	{
		const unsigned Segment = Split ? m_Head.m_Segment + 1 : 0;
		const double PathDistance = Split ? m_Head.m_Distance : 0.0;
		// 固定旧段的端帽，避免切换后它随新位置移动或被提前丢弃。
		if(Split)
		{
			CTrailPart &LastPoint = m_aPoints[(m_First + m_Count - 1) % MAX_POINTS];
			if(distance(LastPoint.m_Pos, m_Head.m_Pos) > 0.001f)
				Push(m_Head);
			else
			{
				LastPoint = m_Head;
				IncludePosition(m_Head.m_Pos);
				m_Uncolored = std::max(m_Uncolored, size_t{1});
			}
		}
		m_Head = CTrailPart();
		m_Head.m_Pos = Position;
		m_Head.m_Time = Time;
		m_Head.m_Tick = *Tick;
		m_Head.m_Life = Life;
		m_Head.m_Speed = Speed;
		m_Head.m_Segment = Segment;
		m_Head.m_Distance = PathDistance;
		m_Carry = 0;
		Push(m_Head);
	}
	else if(Dt > 0 && Speed >= MIN_SPEED && Dist / Dt >= MIN_SPEED && Dist > 0.0001f)
	{
		const double StartDistance = m_Head.m_Distance;
		const double EndDistance = StartDistance + Dist;
		double Along = SAMPLE_SPACING - m_Carry;
		// 极端速度也只保留最后一个容量窗口，不为将被覆盖的点做无用循环。
		if((Dist - Along) / SAMPLE_SPACING > MAX_POINTS)
			Along += std::floor((Dist - Along) / SAMPLE_SPACING - MAX_POINTS) * SAMPLE_SPACING;
		for(; Along <= Dist + 0.00001;)
		{
			const float T = std::clamp(float(Along / Dist), 0.0f, 1.0f);
			CTrailPart Point;
			Point.m_Pos = mix(m_LastPos, Position, T);
			Point.m_Time = m_LastTime + Dt * T;
			const auto PointTick = TickFromTime(Point.m_Time);
			if(!PointTick)
			{
				Reset();
				return;
			}
			Point.m_Tick = *PointTick;
			Point.m_Distance = StartDistance + Along;
			Point.m_Speed = mix(m_LastSpeed, Speed, T);
			Point.m_Life = mix(m_Head.m_Life, Life, T);
			Point.m_Segment = m_Head.m_Segment;
			Push(Point);
			const double NextAlong = Along + SAMPLE_SPACING;
			if(NextAlong <= Along)
			{
				// 极大距离的double步长可能已大于采样间距，不能停在同一位置循环。
				Reset();
				return;
			}
			Along = NextAlong;
		}
		m_Carry = std::max(0.0, std::fmod(m_Carry + Dist + 0.00001, double(SAMPLE_SPACING)) - 0.00001);
		m_Head.m_Pos = Position;
		m_Head.m_Time = Time;
		m_Head.m_Tick = *Tick;
		m_Head.m_Distance = EndDistance;
		m_Head.m_Speed = Speed;
		m_Head.m_Life = Life;
	}
	m_LastPos = Position;
	m_LastTime = Time;
	m_LastSpeed = Speed;
}

static bool DistinctTrailPoint(const CTrailPart &A, const CTrailPart &B)
{
	return A.m_Segment != B.m_Segment || distance(A.m_Pos, B.m_Pos) > 0.001f;
}

void qm_tee_trail::CTrailState::Export(std::vector<CTrailPart> &vOut) const
{
	vOut.clear();
	if(m_Count == 0)
		return;
	vOut.reserve(MAX_POINTS + 1);
	vOut.push_back(m_Head);
	for(size_t i = m_Count; i > 0; --i)
	{
		const CTrailPart &Point = m_aPoints[(m_First + i - 1) % MAX_POINTS];
		if(DistinctTrailPoint(vOut.back(), Point))
			vOut.push_back(Point);
	}
}

bool qm_tee_trail::CTrailState::ExportVisible(std::vector<CTrailPart> &vOut, vec2 Min, vec2 Max, const STrailPalette &Palette)
{
	// 只有全部采样点都落在同一条边之外才能剔除。头部入屏时不扫描历史，
	// 整条出屏时不向暂存数组写入。去重条件与 Export 相同，边界上的点可见。
	const auto Outside = [Min, Max](vec2 P) {
		return int(P.x < Min.x) | (int(P.x > Max.x) << 1) | (int(P.y < Min.y) << 2) | (int(P.y > Max.y) << 3);
	};
	if(m_Count != 0)
	{
		int Mask = Outside(m_Head.m_Pos);
		if(Mask && !(Mask & Outside(m_MinPos) & Outside(m_MaxPos)))
		{
			// 旧尾端可能已经出队。仅在范围跨过视口边缘时检查去重后的实际采样。
			const CTrailPart *pPrevious = &m_Head;
			for(size_t i = m_Count; Mask && i > 0; --i)
			{
				const auto &Point = m_aPoints[(m_First + i - 1) % MAX_POINTS];
				if(DistinctTrailPoint(*pPrevious, Point))
				{
					Mask &= Outside(Point.m_Pos);
					pPrevious = &Point;
				}
			}
			if(Mask)
			{
				// 收紧一次即可让后续屏外帧跳过整条历史。
				m_MinPos = m_MaxPos = m_aPoints[m_First].m_Pos;
				for(size_t i = 1; i < m_Count; ++i)
					IncludePosition(m_aPoints[(m_First + i) % MAX_POINTS].m_Pos);
			}
		}
		if(!Mask)
		{
			PrepareColors(Palette);
			Export(vOut);
			if(vOut.size() >= 2)
				return true;
		}
	}
	vOut.clear();
	return false;
}

int qm_tee_trail::ResolveStyle(int Style)
{
	// 继续接受旧配置编号，但不再保留旧特效的渲染分支。
	if(Style == 4)
		return STYLE_MANGA;
	if(Style == 5)
		return STYLE_MAGIC;
	return Style > STYLE_ORIGINAL && Style < STYLE_COUNT ? Style : STYLE_ORIGINAL;
}

float qm_tee_trail::Lifetime(int Style, int Length, float Speed)
{
	const float Energy = std::clamp(Speed / 30.0f, 0.0f, 1.0f);
	return std::clamp(Length, 5, 200) * s_aLifeFactors[ResolveStyle(Style)] * (0.75f + 0.45f * Energy);
}

namespace
{
	void BuildTrailSegment(std::span<const CTrailPart> Trail, int Style, bool UsePresetPalette, double CurTime, float Width, int Seed, const CQuadOutput &Output, float PixelSize, bool Taper, bool Fade, CPixelNoiseCache *pPixelNoiseCache)
	{
		const size_t Count = Trail.size();
		if(Count < 2)
			return;
		std::array<float, MAX_POINTS + 1> aLengths{};
		for(size_t i = 0; i < Count; ++i)
		{
			const auto &P = Trail[i];
			if(!std::isfinite(P.m_Pos.x) || !std::isfinite(P.m_Pos.y) || !std::isfinite(P.m_Time) || !std::isfinite(P.m_Distance))
				return;
			const double Time = P.m_Time >= 0 ? P.m_Time : P.m_Tick;
			if(Time > CurTime + 0.01)
				return;
			if(i > 0)
			{
				const float D = distance(Trail[i - 1].m_Pos, P.m_Pos);
				if(D > 192.0f)
					return;
				aLengths[i] = aLengths[i - 1] + D;
			}
		}
		const float Total = aLengths[Count - 1];
		if(Total < 0.01f)
			return;

		std::array<SSample, MAX_RENDER_POINTS> aSamples;
		size_t SampleCount = 0;
		// 每段至少一个截面，剩余预算用于屏幕空间细分，不会因达到上限丢掉整条尾部。
		// 像素风保持世界网格与锚点不随缩放变化；其余风格继续使用屏幕空间细分。
		const float Step = std::max({Style == STYLE_PIXEL ? SAMPLE_SPACING : PixelSize * 2.5f, 0.75f, Total / float(MAX_RENDER_POINTS - Count)});
		for(size_t i = 0; i + 1 < Count; ++i)
		{
			const auto &A = Trail[i];
			const auto &B = Trail[i + 1];
			const float Segment = aLengths[i + 1] - aLengths[i];
			const int Divisions = std::max(1, int(Segment / Step));
			const SPreparedCurve Curve = PrepareCurve(i > 0 ? Trail[i - 1].m_Pos : A.m_Pos * 2 - B.m_Pos, A.m_Pos, B.m_Pos, i + 2 < Count ? Trail[i + 2].m_Pos : B.m_Pos * 2 - A.m_Pos);
			for(int j = 0; j < Divisions + (i + 2 == Count ? 1 : 0); ++j)
			{
				if(SampleCount == MAX_RENDER_POINTS)
					break;
				const float T = float(j) / Divisions;
				SSample &S = aSamples[SampleCount++];
				const double Birth = mix(A.m_Time >= 0 ? A.m_Time : double(A.m_Tick), B.m_Time >= 0 ? B.m_Time : double(B.m_Tick), double(T));
				S.m_Age = std::max(0.0f, float(CurTime - Birth));
				const float Life = mix(A.m_Life > 0 ? A.m_Life : 25.0f * s_aLifeFactors[Style], B.m_Life > 0 ? B.m_Life : 25.0f * s_aLifeFactors[Style], T);
				const float Remaining = std::clamp(1.0f - S.m_Age / Life, 0.0f, 1.0f);
				const float Speed = A.m_Speed >= 0 && B.m_Speed >= 0 ? mix(A.m_Speed, B.m_Speed, T) : LegacySpeed(Segment, A.m_Tick, B.m_Tick);
				S.m_Energy = std::clamp(Speed / 30.0f, 0.0f, 1.0f);
				S.m_Head = mix(aLengths[i], aLengths[i + 1], T);
				S.m_Distance = A.m_Time >= 0 ? mix(A.m_Distance, B.m_Distance, double(T)) : -double(S.m_Head);
				S.m_Tint = Tint(A.m_Col, B.m_Col, T);
				const float Tail = Smooth((Total - S.m_Head) / std::max(1.0f, std::min(Total, 30.0f)));
				const float Tapering = Taper ? std::pow(Remaining, 0.65f) * Tail : 1.0f;
				S.m_Width = Width * (Style == STYLE_ORIGINAL ? 1.0f : 0.7f + 0.4f * S.m_Energy) * Tapering;
				S.m_Alpha = std::clamp(S.m_Tint.a, 0.0f, 1.0f) * Remaining * Remaining * Tail;
				if(Fade)
					S.m_Alpha *= 1.0f - S.m_Head / Total;
				S.m_Remaining = Remaining;
				S.m_Pos = Curve.Evaluate(T);
			}
		}
		if(SampleCount < 2)
			return;
		Output.Reserve();
		if(Style != STYLE_ORIGINAL)
		{
			for(size_t i = 0; i < SampleCount; ++i)
			{
				const vec2 Before = aSamples[i > 0 ? i - 1 : i].m_Pos;
				const vec2 After = aSamples[i + 1 < SampleCount ? i + 1 : i].m_Pos;
				const vec2 Tangent = Unit(After - Before);
				aSamples[i].m_Normal = vec2(-Tangent.y, Tangent.x);
			}
			BuildStyledEffect(aSamples.data(), SampleCount, Style, UsePresetPalette, Width, PixelSize, unsigned(Seed) * 0x9e3779b9u, Output, pPixelNoiseCache);
			return;
		}

		// 原版与艺术样式共用生成端过渡，中后段保留原有截面、接缝与柔边。
		std::array<SBandPoint, MAX_RENDER_POINTS> aBand;
		std::array<vec2, MAX_RENDER_POINTS> aNormals;
		for(size_t i = 0; i < SampleCount; ++i)
		{
			const SSample &S = aSamples[i];
			aBand[i] = {S.m_Pos, S.m_Width, S.m_Width, S.m_Tint.WithAlpha(S.m_Alpha)};
		}
		QmPrepareTrailBandHead(aBand.data(), SampleCount);
		QmPrepareTrailBandJoins(aBand.data(), SampleCount, aNormals.data());
		const auto PrepareSection = [&](size_t Index) {
			const SBandPoint &P = aBand[Index];
			return QmPrepareTrailBandSection(P.m_Pos, P.m_Left, P.m_Right, P.m_Color, aNormals[Index], 0.22f, PixelSize);
		};
		SQmTrailBandSection Previous = PrepareSection(0);
		for(size_t i = 1; i < SampleCount; ++i)
		{
			const SQmTrailBandSection Current = PrepareSection(i);
			Output.BandSegment(Previous, Current, false);
			Previous = Current;
		}
	}
}

void qm_tee_trail::BuildEffect(const std::vector<CTrailPart> &vTrail, int Style, bool UsePresetPalette, double CurTime, float Width, int Seed, std::vector<SQuad> &vOut, float PixelSize, bool Taper, bool Fade, CPixelNoiseCache *pPixelNoiseCache)
{
	vOut.clear();
	AppendEffect(vTrail, Style, UsePresetPalette, CurTime, Width, Seed, vOut, PixelSize, Taper, Fade, pPixelNoiseCache);
}

template<typename TSubmit>
static void GenerateTrail(const std::vector<CTrailPart> &vTrail, int Style, bool UsePresetPalette, double CurTime, float Width, int Seed,
	float PixelSize, bool Taper, bool Fade, qm_tee_trail::CPixelNoiseCache *pPixelNoiseCache, TSubmit &&Submit)
{
	using namespace qm_tee_trail;
	if(vTrail.size() < 2 || !std::isfinite(CurTime) || !std::isfinite(Width) || !std::isfinite(PixelSize))
		return;
	Style = ResolveStyle(Style);
	PixelSize = std::clamp(PixelSize, 0.025f, 8.0f);
	Width = Width > 0 ? Width : (Style == STYLE_ORIGINAL ? PixelSize * 0.5f : 4.0f);
	const std::span<const CTrailPart> Trail(vTrail.data(), std::min(vTrail.size(), MAX_POINTS + 1));
	for(size_t First = 0; First < Trail.size();)
	{
		size_t End = First + 1;
		while(End < Trail.size() && Trail[End].m_Segment == Trail[First].m_Segment)
			++End;
		// 分段只隔开位置来源的跳变，全部段共用本角色的裁剪前预算。
		Submit(First != 0 || End != Trail.size(), [&](const CQuadOutput &Output) {
			BuildTrailSegment(Trail.subspan(First, End - First), Style, UsePresetPalette, CurTime, Width, Seed, Output, PixelSize, Taper, Fade, pPixelNoiseCache);
		});
		First = End;
	}
}

void qm_tee_trail::AppendEffect(const std::vector<CTrailPart> &vTrail, int Style, bool UsePresetPalette, double CurTime, float Width, int Seed, std::vector<SQuad> &vOut, float PixelSize, bool Taper, bool Fade, CPixelNoiseCache *pPixelNoiseCache)
{
	const CQuadOutput Output(vOut);
	size_t NormalEnd = vOut.size();
	GenerateTrail(vTrail, Style, UsePresetPalette, CurTime, Width, Seed, PixelSize, Taper, Fade, pPixelNoiseCache, [&](bool Split, auto &&Build) {
		const size_t PreviousSize = vOut.size();
		Build(Output);
		if(!Split)
			return;
		// 预览仍需完整浮点几何用于坐标变换，保留各段主体在前、发光在后的顺序。
		size_t BodyEnd = PreviousSize;
		while(BodyEnd < vOut.size() && !vOut[BodyEnd].m_Additive)
			++BodyEnd;
		if(NormalEnd < PreviousSize && BodyEnd > PreviousSize)
			std::rotate(vOut.begin() + NormalEnd, vOut.begin() + PreviousSize, vOut.begin() + BodyEnd);
		NormalEnd += BodyEnd - PreviousSize;
	});
}

void qm_tee_trail::BuildVisibleEffect(const std::vector<CTrailPart> &vTrail, int Style, bool UsePresetPalette, double CurTime, float Width, int Seed,
	const SVisibleMesh &Target, std::vector<IGraphics::TSolidQuad> &vSplitGlow, float PixelSize, bool Taper, bool Fade, CPixelNoiseCache *pPixelNoiseCache)
{
	vSplitGlow.clear();
	auto Layers = Target;
	const CQuadOutput Output(Layers);
	GenerateTrail(vTrail, Style, UsePresetPalette, CurTime, Width, Seed, PixelSize, Taper, Fade, pPixelNoiseCache, [&](bool Split, auto &&Build) {
		Layers.m_pDeferredGlow = Split ? &vSplitGlow : nullptr;
		Build(Output);
	});
	for(const auto &Quad : vSplitGlow)
		Target.m_Mesh.Add(Quad, true);
}
