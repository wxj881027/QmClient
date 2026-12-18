#include "qm_title_badge_motion.h"

#include <engine/graphics.h>

#include <game/client/ui_rect.h>

#include <span>

namespace
{
	constexpr float PI = pi;
	constexpr float TAU = 2.0f * PI;
	constexpr float HEIGHT = QM_TITLE_BADGE_HEIGHT;
	constexpr float RADIUS = HEIGHT * 0.5f;
	constexpr float BORDER = 1.05f;
	constexpr ColorRGBA WHITE(1.0f, 1.0f, 1.0f, 1.0f);
	constexpr ColorRGBA STAR_WHITE(0xfffdf2);
	constexpr ColorRGBA EVENT_HORIZON(0x040306);
	constexpr ColorRGBA PILL_SHADOW(0x04050a);

	float Wrap(float Value) { return Value - std::floor(Value); }
	float Square(float Value) { return Value * Value; }

	vec2 Direction(float Angle)
	{
		return {std::cos(Angle), std::sin(Angle)};
	}

	template<int Segments>
	std::span<const vec2> CircleDirections()
	{
		// 保留最后一个点的原始角度，避免用零度替代整圈时产生微小坐标差。
		static const auto s_aDirections = [] {
			std::array<vec2, Segments> aDirections;
			for(int Index = 0; Index < Segments; ++Index)
				aDirections[Index] = Direction(TAU * (Index + 1) / Segments);
			return aDirections;
		}();
		return s_aDirections;
	}

	ColorRGBA Blend(ColorRGBA A, ColorRGBA B, float T)
	{
		return {mix(A.r, B.r, T), mix(A.g, B.g, T), mix(A.b, B.b, T), mix(A.a, B.a, T)};
	}

	float PixelFeather(const IGraphics &Graphics, float DesignScale)
	{
		const vec2 PixelScale = Graphics.ScreenPixelScale();
		const float PixelsPerUnit = std::min(PixelScale.x, PixelScale.y) * DesignScale;
		return PixelsPerUnit > 0.0f ? std::min(1.0f, 0.5f / PixelsPerUnit) : 0.5f;
	}

	struct SEllipse
	{
		vec2 m_Center;
		vec2 m_Radii;
		float m_Tilt = 0.0f;

		vec2 Point(vec2 Unit, float Inset = 0.0f) const
		{
			const vec2 P(Unit.x * (m_Radii.x - Inset), Unit.y * (m_Radii.y - Inset));
			return m_Center + rotate(P, m_Tilt);
		}

		vec2 Point(float Angle) const { return Point(Direction(Angle)); }
	};

	class CGeometry
	{
		IGraphics &m_Graphics;
		vec2 m_Origin;
		float m_Scale;
		bool m_Pill;

		// 每批暂存一圈光晕的 24 对图元，按生成顺序提交，避免跨层重排半透明顶点。
		std::array<IGraphics::TQuadVertices, 48> m_aQuads;
		size_t m_NumQuads = 0;

		void Flush()
		{
			if(m_NumQuads == 0)
				return;
			m_Graphics.QuadsDrawVertices({m_aQuads.data(), m_NumQuads});
			m_NumQuads = 0;
		}

		void WriteQuad(vec2 A, vec2 B, vec2 C, vec2 D, GL_SColor Ca, GL_SColor Cb, GL_SColor Cc, GL_SColor Cd)
		{
			// 原自由四边形按 A、B、D、C 传入，再由前端交换末两角。这里直接按轮廓写入。
			auto &Quad = m_aQuads[m_NumQuads++];
			Quad[0] = {m_Origin + A * m_Scale, {0.0f, 0.0f}, Ca};
			Quad[1] = {m_Origin + B * m_Scale, {1.0f, 0.0f}, Cb};
			Quad[2] = {m_Origin + C * m_Scale, {0.0f, 1.0f}, Cc};
			Quad[3] = {m_Origin + D * m_Scale, {1.0f, 1.0f}, Cd};
			if(m_NumQuads == m_aQuads.size())
				Flush();
		}

	public:
		const float m_Width;
		const float m_Feather;

		CGeometry(IGraphics &Graphics, const CUIRect &Rect, bool Pill) :
			m_Graphics(Graphics),
			m_Origin(Rect.x, Rect.y),
			m_Scale(Rect.h / HEIGHT),
			m_Pill(Pill),
			m_Width(Rect.w / m_Scale),
			m_Feather(PixelFeather(Graphics, m_Scale))
		{
			m_Graphics.TextureClear();
			m_Graphics.QuadsBegin();
		}

		~CGeometry()
		{
			Flush();
			m_Graphics.QuadsEnd();
			m_Graphics.SetColor(WHITE);
		}

		void Quad(vec2 A, vec2 B, vec2 C, vec2 D, ColorRGBA Ca, ColorRGBA Cb, ColorRGBA Cc, ColorRGBA Cd)
		{
			WriteQuad(A, B, C, D, IGraphics::NormalizeColor(Ca), IGraphics::NormalizeColor(Cb), IGraphics::NormalizeColor(Cc), IGraphics::NormalizeColor(Cd));
		}

		void Triangle(vec2 A, vec2 B, vec2 C, ColorRGBA Ca, ColorRGBA Cb, ColorRGBA Cc)
		{
			const auto Last = IGraphics::NormalizeColor(Cc);
			WriteQuad(A, B, C, C, IGraphics::NormalizeColor(Ca), IGraphics::NormalizeColor(Cb), Last, Last);
		}

		void RingSegment(vec2 InnerA, vec2 OuterA, vec2 InnerB, vec2 OuterB, ColorRGBA A, ColorRGBA B)
		{
			const auto First = IGraphics::NormalizeColor(A);
			const auto Last = IGraphics::NormalizeColor(B);
			WriteQuad(InnerA, OuterA, OuterB, InnerB, First, First, Last, Last);
		}

		void FeatherSegment(vec2 InnerA, vec2 OuterA, vec2 InnerB, vec2 OuterB, ColorRGBA A, ColorRGBA B)
		{
			const auto First = IGraphics::NormalizeColor(A);
			const auto Last = IGraphics::NormalizeColor(B);
			WriteQuad(InnerA, OuterA, OuterB, InnerB, First, {First.r, First.g, First.b, 0}, {Last.r, Last.g, Last.b, 0}, Last);
		}

		void Arc(const SEllipse &Ellipse, float Start, float End, float Thickness, ColorRGBA Color)
		{
			if(End <= Start || Color.a <= 0.0f)
				return;
			const int Segments = std::max(2, static_cast<int>(std::ceil((End - Start) * 6.0f)));
			const auto Packed = IGraphics::NormalizeColor(Color);
			const vec2 StartDir = Direction(Start);
			vec2 Outer = Ellipse.Point(StartDir, -Thickness * 0.5f);
			vec2 Inner = Ellipse.Point(StartDir, Thickness * 0.5f);
			for(int Index = 1; Index <= Segments; ++Index)
			{
				const vec2 Dir = Direction(mix(Start, End, static_cast<float>(Index) / Segments));
				const vec2 NextOuter = Ellipse.Point(Dir, -Thickness * 0.5f);
				const vec2 NextInner = Ellipse.Point(Dir, Thickness * 0.5f);
				WriteQuad(Inner, Outer, NextOuter, NextInner, Packed, Packed, Packed, Packed);
				Outer = NextOuter;
				Inner = NextInner;
			}
		}

		void Disc(vec2 Center, float Radius, ColorRGBA Core, ColorRGBA Rim, vec2 LightOffset = {})
		{
			const auto Directions = Radius < 2.0f ? CircleDirections<8>() : CircleDirections<24>();
			const float Feather = std::min(m_Feather, Radius);
			const auto CoreColor = IGraphics::NormalizeColor(Core);
			const auto RimColor = IGraphics::NormalizeColor(Rim);
			const GL_SColor Clear(RimColor.r, RimColor.g, RimColor.b, 0);
			vec2 Prev{1.0f, 0.0f};
			for(const vec2 Next : Directions)
			{
				const vec2 InnerA = Center + Prev * (Radius - Feather);
				const vec2 InnerB = Center + Next * (Radius - Feather);
				if(Radius > Feather)
					WriteQuad(Center + LightOffset, InnerA, InnerB, InnerB, CoreColor, RimColor, RimColor, RimColor);
				WriteQuad(InnerA, Center + Prev * (Radius + Feather), Center + Next * (Radius + Feather), InnerB, RimColor, Clear, Clear, RimColor);
				Prev = Next;
			}
		}

		void Disc(vec2 Center, float Radius, ColorRGBA Color) { Disc(Center, Radius, Color, Color); }

		void Glow(vec2 Center, float Radius, ColorRGBA Color, bool StageOnly = false)
		{
			const auto Edge = [&](vec2 Dir) {
				float Limit = Radius;
				if(StageOnly)
				{
					if(Dir.x < 0.0f)
						Limit = std::min(Limit, (m_Width - QM_TITLE_BADGE_STAGE_WIDTH - Center.x) / Dir.x);
				}
				if(StageOnly && m_Pill)
				{
					if(Dir.y != 0.0f)
						Limit = std::min(Limit, ((Dir.y < 0.0f ? 0.0f : HEIGHT) - Center.y) / Dir.y);
					// 右端半圆与射线的远交点。
					const vec2 Offset = Center - vec2(m_Width - RADIUS, RADIUS);
					const float Along = dot(Offset, Dir);
					const float Disc = Along * Along + RADIUS * RADIUS - dot(Offset, Offset);
					if(Disc >= 0.0f)
					{
						const float Exit = -Along + std::sqrt(Disc);
						if(Center.x + Exit * Dir.x > m_Width - RADIUS)
							Limit = std::min(Limit, Exit);
					}
				}
				return Dir * std::max(0.0f, Limit);
			};
			const auto Core = IGraphics::NormalizeColor(Color);
			const auto Middle = IGraphics::NormalizeColor(Color.WithMultipliedAlpha(0.32f));
			const GL_SColor Transparent(Core.r, Core.g, Core.b, 0);
			vec2 Prev = Edge({1.0f, 0.0f});
			for(const vec2 Dir : CircleDirections<24>())
			{
				const vec2 Next = Edge(Dir);
				const vec2 A = Center + Prev * 0.48f;
				const vec2 B = Center + Next * 0.48f;
				WriteQuad(Center, A, B, B, Core, Middle, Middle, Middle);
				WriteQuad(A, Center + Prev, Center + Next, B, Middle, Transparent, Transparent, Middle);
				Prev = Next;
			}
		}

		// 椭圆的每一圈共享同一组点，全向羽化至透明。
		void Nebula(const SEllipse &Ellipse, ColorRGBA Peak)
		{
			constexpr float aRadii[] = {0.32f, 0.62f, 0.84f, 1.0f};
			constexpr float aAlpha[] = {0.72f, 0.28f, 0.06f, 0.0f};
			const auto Core = IGraphics::NormalizeColor(Peak);
			GL_SColor aColors[std::size(aAlpha)];
			for(size_t Ring = 0; Ring < std::size(aAlpha); ++Ring)
				aColors[Ring] = IGraphics::NormalizeColor(Peak.WithMultipliedAlpha(aAlpha[Ring]));
			vec2 Prev = Ellipse.Point(0.0f) - Ellipse.m_Center;
			for(const vec2 Dir : CircleDirections<24>())
			{
				const vec2 Next = Ellipse.Point(Dir) - Ellipse.m_Center;
				vec2 A = Ellipse.m_Center + Prev * aRadii[0];
				vec2 B = Ellipse.m_Center + Next * aRadii[0];
				WriteQuad(Ellipse.m_Center, A, B, B, Core, aColors[0], aColors[0], aColors[0]);
				for(size_t Ring = 1; Ring < std::size(aRadii); ++Ring)
				{
					const vec2 OuterA = Ellipse.m_Center + Prev * aRadii[Ring];
					const vec2 OuterB = Ellipse.m_Center + Next * aRadii[Ring];
					WriteQuad(A, OuterA, OuterB, B, aColors[Ring - 1], aColors[Ring], aColors[Ring], aColors[Ring - 1]);
					A = OuterA;
					B = OuterB;
				}
				Prev = Next;
			}
		}

		void Sparkle(vec2 Center, float Radius, float Angle, ColorRGBA Color, float Slimness)
		{
			const auto Packed = IGraphics::NormalizeColor(Color);
			vec2 Prev = Center + Direction(Angle) * Radius;
			for(int Index = 1; Index <= 8; ++Index)
			{
				const float Length = Index % 2 == 0 ? Radius : Radius * Slimness;
				const vec2 Next = Center + Direction(Angle + Index * PI * 0.25f) * Length;
				WriteQuad(Center, Prev, Next, Next, Packed, Packed, Packed, Packed);
				Prev = Next;
			}
		}
	};

	// 两端圆弧与直边共用轮廓，供底板、描边和扫光裁切使用。
	using CCapsule = std::array<vec2, 18>;
	CCapsule Capsule(float Width, float Inset = 0.0f)
	{
		CCapsule Points;
		for(int Side = 0; Side < 2; ++Side)
		{
			const vec2 Center(Side == 0 ? Width - RADIUS : RADIUS, RADIUS);
			for(int Step = 0; Step <= 8; ++Step)
				Points[Side * 9 + Step] = Center + Direction((Side - 0.5f + Step / 8.0f) * PI) * (RADIUS - Inset);
		}
		return Points;
	}

	struct SPolygon
	{
		std::array<vec2, 28> m_aPoints{};
		size_t m_Size = 0;

		void Clip(vec2 Normal, float Limit)
		{
			if(m_Size == 0)
				return;
			SPolygon Result;
			vec2 Prev = m_aPoints[m_Size - 1];
			float PrevDist = dot(Prev, Normal) - Limit;
			for(size_t Index = 0; Index < m_Size; ++Index)
			{
				const vec2 Next = m_aPoints[Index];
				const float Dist = dot(Next, Normal) - Limit;
				if((PrevDist > 0.0f) != (Dist > 0.0f))
					Result.m_aPoints[Result.m_Size++] = Prev + (Next - Prev) * (PrevDist / (PrevDist - Dist));
				if(Dist <= 0.0f)
					Result.m_aPoints[Result.m_Size++] = Next;
				Prev = Next;
				PrevDist = Dist;
			}
			*this = Result;
		}

		template<typename F>
		void Draw(CGeometry &G, F &&Color) const
		{
			if(m_Size < 3)
				return;
			const vec2 Anchor = m_aPoints[0];
			for(size_t Index = 1; Index + 1 < m_Size; ++Index)
				G.Triangle(Anchor, m_aPoints[Index], m_aPoints[Index + 1], Color(Anchor), Color(m_aPoints[Index]), Color(m_aPoints[Index + 1]));
		}
	};

	SPolygon Polygon(std::span<const vec2> Points)
	{
		SPolygon Poly;
		std::copy(Points.begin(), Points.end(), Poly.m_aPoints.begin());
		Poly.m_Size = Points.size();
		return Poly;
	}

	struct SStop
	{
		float m_Position;
		ColorRGBA m_Color;
	};

	void DrawGradient(CGeometry &G, const SPolygon &Outline, vec2 Normal, std::span<const SStop> Stops)
	{
		for(size_t Index = 1; Index < Stops.size(); ++Index)
		{
			const auto &A = Stops[Index - 1];
			const auto &B = Stops[Index];
			SPolygon Strip = Outline;
			Strip.Clip(-Normal, -A.m_Position);
			Strip.Clip(Normal, B.m_Position);
			Strip.Draw(G, [&](vec2 Point) {
				const float T = std::clamp((dot(Point, Normal) - A.m_Position) / (B.m_Position - A.m_Position), 0.0f, 1.0f);
				return Blend(A.m_Color, B.m_Color, T);
			});
		}
	}

	template<typename F>
	void FeatherCapsule(CGeometry &G, const CCapsule &Inside, const CCapsule &Outside, const F &Color)
	{
		for(size_t Index = 0; Index < Inside.size(); ++Index)
		{
			const size_t Next = (Index + 1) % Inside.size();
			G.FeatherSegment(Inside[Index], Outside[Index], Inside[Next], Outside[Next], Color(Inside[Index]), Color(Inside[Next]));
		}
	}

	void DrawPillShadow(CGeometry &G, CCapsule Inside, CCapsule Outside, float Alpha)
	{
		constexpr vec2 Offset{0.0f, 1.1f};
		const ColorRGBA Color = PILL_SHADOW.WithAlpha(Alpha);
		for(size_t Index = 0; Index < Inside.size(); ++Index)
		{
			Inside[Index] += Offset;
			Outside[Index] += Offset;
		}
		Polygon(Inside).Draw(G, [&](vec2) { return Color; });
		FeatherCapsule(G, Inside, Outside, [&](vec2) { return Color; });
	}

	void DrawPillBackdrop(CGeometry &G, const CCapsule &Inside, const CCapsule &Outside, const SQmTitleBadgePalette &Palette)
	{
		const float W = G.m_Width;
		const SPolygon Surface = Polygon(Inside);
		const SStop aFill[] = {{0.0f, Palette.m_BgDeep.WithMultipliedAlpha(0.97f)},
			{W * 0.68f, Palette.m_BgDeep.WithMultipliedAlpha(0.97f)}, {W, Palette.m_BgGlow.WithMultipliedAlpha(0.94f)}};
		DrawGradient(G, Surface, {1.0f, 0.0f}, aFill);
		FeatherCapsule(G, Inside, Outside, [&](vec2 Point) {
			return Blend(aFill[1].m_Color, aFill[2].m_Color, std::clamp((Point.x / W - 0.68f) / 0.32f, 0.0f, 1.0f));
		});
		const SStop aHighlight[] = {{0.0f, Palette.m_CoreBright.WithMultipliedAlpha(0.10f)}, {HEIGHT * 0.45f, Palette.m_CoreBright.WithAlpha(0.0f)}};
		DrawGradient(G, Surface, {0.0f, 1.0f}, aHighlight);
		FeatherCapsule(G, Inside, Outside, [&](vec2 Point) {
			return Blend(aHighlight[0].m_Color, aHighlight[1].m_Color, std::clamp(Point.y / aHighlight[1].m_Position, 0.0f, 1.0f));
		});
	}

	void DrawRim(CGeometry &G, const CCapsule &Inside, const CCapsule &Outside, const SQmTitleBadgePalette &Palette)
	{
		const auto Inner = Capsule(G.m_Width, BORDER);
		const auto Color = [&](vec2 P) {
			const float T = P.x / G.m_Width;
			return Blend(Palette.m_Border, Palette.m_BorderBright, std::clamp((T - 0.65f) / 0.35f, 0.0f, 1.0f)).WithMultipliedAlpha(mix(0.72f, 0.95f, T));
		};
		for(size_t Index = 0; Index < Inside.size(); ++Index)
		{
			const size_t Next = (Index + 1) % Inside.size();
			G.RingSegment(Inner[Index], Inside[Index], Inner[Next], Inside[Next], Color(Inside[Index]), Color(Inside[Next]));
		}
		FeatherCapsule(G, Inside, Outside, Color);
	}

	float Harmonic(double TimeSec, double Period)
	{
		return static_cast<float>(std::fmod(TimeSec, Period) / Period) * TAU;
	}

	void DrawAura(CGeometry &G, const SQmTitleBadgePalette &P, double Time, bool ShowLogo)
	{
		const float W = G.m_Width;
		const float Drift = std::sin(Harmonic(Time, 8.0)) * 1.8f;
		const float Breath = 0.5f + 0.5f * std::cos(Harmonic(Time, 7.2));
		G.Nebula({{W * 0.45f, 12.3f}, {W * 0.50f, 14.5f}, -0.04f}, P.m_NebulaDeep.WithMultipliedAlpha(0.84f));
		G.Nebula({{W - 15.0f, 11.8f}, {22.5f, 14.8f}, 0.14f}, P.m_NebulaDeep.WithMultipliedAlpha(0.76f));
		if(ShowLogo)
			G.Nebula({{14.5f, 12.2f}, {16.5f, 11.5f}, -0.10f}, P.m_NebulaDeep.WithMultipliedAlpha(0.62f));
		G.Nebula({{W * 0.54f + Drift, 10.6f}, {W * 0.42f, 9.6f}, -0.10f}, P.m_Accent.WithMultipliedAlpha(0.30f + 0.08f * Breath));
		G.Nebula({{W - 16.5f - Drift * 0.6f, 13.6f}, {19.0f, 8.2f}, 0.22f}, P.m_BorderBright.WithMultipliedAlpha(0.24f + 0.07f * (1.0f - Breath)));

		struct SMote
		{
			float m_X, m_Y, m_Radius, m_Phase;
		};
		constexpr SMote aMotes[] = {{0.10f, 7.2f, 0.75f, 0.2f}, {0.23f, 17.8f, 0.65f, 1.5f},
			{0.39f, 4.8f, 0.85f, 2.7f}, {0.58f, 18.9f, 0.70f, 4.1f},
			{0.72f, 5.5f, 0.80f, 5.2f}, {0.86f, 19.4f, 0.65f, 0.9f}};
		const float Twinkle = Harmonic(Time, 4.0);
		const float FloatX = Harmonic(Time, 10.0);
		const float FloatY = Harmonic(Time, 8.0);
		for(const auto &Mote : aMotes)
		{
			const float Light = 0.25f + 0.75f * Square(0.5f + 0.5f * std::cos(Twinkle + Mote.m_Phase));
			const vec2 Center(W * Mote.m_X + std::sin(FloatX + Mote.m_Phase) * 1.1f, Mote.m_Y + std::cos(FloatY + Mote.m_Phase) * 0.7f);
			G.Disc(Center, Mote.m_Radius, P.m_CoreBright.WithMultipliedAlpha(0.75f * Light));
		}
		G.Sparkle({W * 0.16f, 18.2f}, 1.8f + 0.8f * Breath, 0.15f, P.m_CoreBright.WithMultipliedAlpha(0.58f), 0.22f);
		G.Sparkle({W * 0.67f, 4.4f}, 1.6f + 0.7f * (1.0f - Breath), 0.30f, P.m_CoreBright.WithMultipliedAlpha(0.52f), 0.22f);
	}

	struct SStarTrack
	{
		vec2 m_A, m_B, m_C;

		vec2 Point(float T) const
		{
			return m_A * Square(1.0f - T) + m_B * (2.0f * T * (1.0f - T)) + m_C * Square(T);
		}

		vec2 Normal(float T) const
		{
			const vec2 Tangent = (m_B - m_A) * (1.0f - T) + (m_C - m_B) * T;
			return normalize(vec2(-Tangent.y, Tangent.x));
		}
	};

	SStarTrack HorizonTrack(float W)
	{
		return {{4.5f, 20.2f}, {W * 0.5f, 23.1f}, {W - 3.5f, 19.6f}};
	}

	void DrawTrack(CGeometry &G, const SStarTrack &Track, float Width, std::span<const SStop> Stops)
	{
		for(size_t Index = 1; Index < Stops.size(); ++Index)
		{
			const SStop &A = Stops[Index - 1], &B = Stops[Index];
			const int Segments = std::max(1, static_cast<int>(std::ceil((B.m_Position - A.m_Position) * 24.0f)));
			vec2 Prev = Track.Point(A.m_Position);
			vec2 PrevN = Track.Normal(A.m_Position) * (Width * 0.5f);
			ColorRGBA PrevColor = A.m_Color;
			for(int Step = 1; Step <= Segments; ++Step)
			{
				const float T = static_cast<float>(Step) / Segments;
				const float U = mix(A.m_Position, B.m_Position, T);
				const vec2 Point = Track.Point(U);
				const vec2 N = Track.Normal(U) * (Width * 0.5f);
				const ColorRGBA Color = Blend(A.m_Color, B.m_Color, T);
				const auto PrevClear = PrevColor.WithAlpha(0.0f);
				const auto Clear = Color.WithAlpha(0.0f);
				G.Quad(Prev - PrevN, Point - N, Point, Prev, PrevClear, Clear, Color, PrevColor);
				G.Quad(Prev, Point, Point + N, Prev + PrevN, PrevColor, Color, Clear, PrevClear);
				Prev = Point;
				PrevN = N;
				PrevColor = Color;
			}
		}
	}

	void DrawHorizonMist(CGeometry &G, const SQmTitleBadgePalette &P)
	{
		const float W = G.m_Width;
		G.Nebula({{W * 0.48f, 14.0f}, {W * 0.48f, 11.8f}}, P.m_NebulaDeep.WithMultipliedAlpha(0.74f));
		G.Nebula({{W - 15.0f, 12.6f}, {20.0f, 12.2f}}, P.m_NebulaDeep.WithMultipliedAlpha(0.66f));
		G.Nebula({{W - 14.5f, 19.4f}, {24.0f, 5.2f}}, P.m_Accent.WithMultipliedAlpha(0.34f));
	}

	void DrawHorizonTracks(CGeometry &G, const SQmTitleBadgePalette &P)
	{
		const float W = G.m_Width;
		const SStarTrack Main = HorizonTrack(W);
		const auto Clear = P.m_Accent.WithAlpha(0.0f);
		const SStop aGlow[] = {{0.0f, Clear}, {0.22f, P.m_Accent.WithMultipliedAlpha(0.32f)},
			{0.76f, P.m_CoreBright.WithMultipliedAlpha(0.54f)}, {1.0f, Clear}};
		const SStop aCore[] = {{0.0f, Clear}, {0.14f, P.m_BorderBright.WithMultipliedAlpha(0.78f)},
			{0.74f, P.m_CoreBright.WithMultipliedAlpha(0.96f)}, {0.92f, P.m_Accent.WithMultipliedAlpha(0.72f)}, {1.0f, Clear}};
		const SStop aEcho[] = {{0.0f, Clear}, {0.55f, P.m_Accent.WithMultipliedAlpha(0.34f)}, {1.0f, Clear}};
		DrawTrack(G, Main, 3.2f, aGlow);
		DrawTrack(G, Main, 1.15f, aCore);
		DrawTrack(G, {{W * 0.28f, 22.8f}, {W * 0.62f, 24.4f}, {W - 8.0f, 21.8f}}, 0.6f, aEcho);
		G.Sparkle(Main.Point(0.11f), 2.2f, 0.0f, P.m_CoreBright.WithMultipliedAlpha(0.92f), 0.28f);
	}

	void DrawSatellite(CGeometry &G, const SEllipse &Orbit, const SQmTitleBadgePalette &P, float Theta, bool Moon, float Depth)
	{
		const int Points = Moon ? 6 : 5;
		const float Light = std::clamp((Depth + 0.24f) / 0.48f, 0.0f, 1.0f);
		for(int Index = Points; Index > 0; --Index)
		{
			const float Tail = 1.0f - static_cast<float>(Index) / (Points + 1);
			const auto Color = Moon ? P.m_Accent.WithMultipliedAlpha(mix(0.23f, 0.49f, Light)) :
						  P.m_CoreBright.WithMultipliedAlpha(mix(0.25f, 0.65f, Light));
			G.Disc(Orbit.Point(Theta - Index * (Moon ? 0.13f : 0.14f)), Moon ? 0.45f + Tail * 0.55f : 0.4f + Tail * 0.4f, Color.WithMultipliedAlpha(Tail));
		}
		const vec2 Center = Orbit.Point(Theta);
		if(Moon)
			G.Glow(Center, 3.8f, P.m_CoreBright.WithMultipliedAlpha(mix(0.25f, 0.55f, Light)));
		G.Disc(Center, Moon ? 1.25f : 1.15f, P.m_CoreBright.WithMultipliedAlpha(mix(0.43f, 0.96f, Light)));
	}

	void DrawMoon(CGeometry &G, vec2 Center, const SQmTitleBadgePalette &P, float Angle, float Pulse)
	{
		G.Glow(Center, 14.5f, P.m_Accent.WithMultipliedAlpha(0.28f + 0.08f * Pulse), true);
		const SEllipse Orbit{Center, {9.5f, 3.1f}, -0.36f};
		const float Theta = Angle + 0.4f;
		const float Depth = std::sin(Theta);
		G.Arc(Orbit, PI, TAU, 0.85f, P.m_Accent.WithMultipliedAlpha(0.25f));
		if(Depth < 0.0f)
			DrawSatellite(G, Orbit, P, Theta, true, Depth);

		constexpr float TIP = PI * 0.36f;
		constexpr float R = 5.9f;
		const vec2 Tip = Direction(TIP) * R;
		const auto Point = [&](vec2 V) { return Center + vec2(0.8f, 0.0f) + rotate(V, -0.26f); };
		const auto Color = [&](vec2 V) { return Blend(P.m_CoreBright, P.m_Accent, std::clamp((V.x + V.y + 9.0f) / 18.0f, 0.0f, 1.0f)); };
		vec2 PrevOuter = Tip, PrevInner = Tip;
		vec2 PrevOuterFeather = Tip, PrevInnerFeather = Tip;
		constexpr int SEGMENTS = 24;
		for(int Index = 1; Index <= SEGMENTS; ++Index)
		{
			const float T = static_cast<float>(Index) / SEGMENTS;
			const vec2 Outer = Direction(mix(TIP, TAU - TIP, T)) * R;
			const vec2 Inner(Tip.x * (Square(1.0f - T) + Square(T)) - 12.8f * T * (1.0f - T), Tip.y * (1.0f - 2.0f * T));
			G.Quad(Point(PrevInner), Point(PrevOuter), Point(Outer), Point(Inner), Color(PrevInner), Color(PrevOuter), Color(Outer), Color(Inner));
			const float Feather = std::min(G.m_Feather, distance(Outer, Inner) * 0.5f);
			const vec2 InnerNormal = normalize(vec2(2.0f * Tip.y, (4.0f * T - 2.0f) * (Tip.x + 6.4f)));
			const vec2 OuterFeather = Outer * (1.0f + Feather / R);
			const vec2 InnerFeather = Inner + InnerNormal * Feather;
			G.FeatherSegment(Point(PrevOuter), Point(PrevOuterFeather), Point(Outer), Point(OuterFeather), Color(PrevOuter), Color(Outer));
			G.FeatherSegment(Point(PrevInner), Point(PrevInnerFeather), Point(Inner), Point(InnerFeather), Color(PrevInner), Color(Inner));
			PrevOuter = Outer;
			PrevInner = Inner;
			PrevOuterFeather = OuterFeather;
			PrevInnerFeather = InnerFeather;
		}
		G.Arc(Orbit, 0.0f, PI, 1.0f, P.m_CoreBright.WithMultipliedAlpha(0.58f));
		if(Depth >= 0.0f)
			DrawSatellite(G, Orbit, P, Theta, true, Depth);
	}

	void DrawSun(CGeometry &G, vec2 Center, const SQmTitleBadgePalette &P, float Angle, float Pulse)
	{
		G.Glow(Center, 16.5f, P.m_Accent.WithMultipliedAlpha(0.34f + 0.10f * Pulse), true);
		for(int Index = 0; Index < 8; ++Index)
		{
			const bool Major = Index % 2 == 0;
			const float Length = (Major ? 8.8f : 7.0f) + (Major ? 0.9f : 0.5f) * std::sin(Angle * 2.0f + Index);
			const float HalfWidth = Major ? 0.95f : 0.65f;
			const float RayAngle = Angle + Index * PI / 4.0f;
			const auto Core = P.m_CoreBright.WithMultipliedAlpha(Major ? 0.85f : 0.62f);
			G.Triangle(Center + rotate(vec2(4.6f, -HalfWidth), RayAngle), Center + Direction(RayAngle) * Length,
				Center + rotate(vec2(4.6f, HalfWidth), RayAngle), Core, P.m_Accent.WithAlpha(0.0f), Core);
		}
		const SEllipse Outer{Center, {9.6f, 3.0f}, -0.35f};
		const SEllipse Inner{Center, {7.6f, 2.2f}, -0.21f};
		G.Arc(Outer, PI, TAU, 0.75f, P.m_Accent.WithMultipliedAlpha(0.30f));
		G.Arc(Inner, PI, TAU, 0.6f, P.m_CoreBright.WithMultipliedAlpha(0.25f));
		G.Disc(Center, 4.35f + 0.2f * Pulse, STAR_WHITE.WithAlpha(P.m_Accent.a * 0.98f), P.m_Accent.WithMultipliedAlpha(0.90f), {-1.1f, -1.1f});
		G.Arc(Outer, 0.0f, PI, 0.95f, P.m_CoreBright.WithMultipliedAlpha(0.62f));
		G.Arc(Inner, 0.0f, PI, 0.70f, P.m_Accent.WithMultipliedAlpha(0.50f));
		const float Flare = std::clamp((std::sin(Angle * 2.0f) + 0.2f) / 0.35f, 0.0f, 1.0f);
		if(Flare > 0.0f)
			G.Glow(Outer.Point(Angle * 2.0f), 3.2f, P.m_CoreBright.WithMultipliedAlpha(0.65f * Flare));
	}

	void DrawEarth(CGeometry &G, vec2 Center, const SQmTitleBadgePalette &P, float Angle)
	{
		constexpr float R = 6.2f;
		constexpr float TILT = -0.36f;
		const SEllipse Orbit{Center, {9.8f, 3.4f}, -0.44f};
		const float Depth = std::sin(Angle);
		G.Glow(Center, 13.8f, P.m_Accent.WithMultipliedAlpha(0.30f), true);
		G.Arc(Orbit, PI, TAU, 0.75f, P.m_Accent.WithMultipliedAlpha(0.25f));
		if(Depth < 0.0f)
			DrawSatellite(G, Orbit, P, Angle, false, Depth);

		G.Disc(Center, R, Blend(P.m_BgGlow, P.m_Accent, 0.44f), P.m_BgDeep.WithMultipliedAlpha(0.95f), {-2.4f, -2.2f});
		for(const float Y : {-3.1f, 0.0f, 3.1f})
		{
			const float HalfWidth = std::sqrt(Square(R - 0.55f) - Square(Y));
			const SEllipse Latitude{Center + rotate(vec2(0.0f, Y), TILT), {HalfWidth, HalfWidth * 0.22f}, TILT};
			G.Arc(Latitude, 0.0f, PI, 0.6f, P.m_Accent.WithMultipliedAlpha(0.34f));
		}
		for(int Index = 0; Index < 6; ++Index)
		{
			const float Longitude = Angle + Index * PI / 3.0f;
			const float Front = std::cos(Longitude);
			if(Front <= -0.25f)
				continue;
			const float X = std::sin(Longitude) * (R - 0.45f);
			const float Start = X >= 0.0f ? -PI * 0.5f : PI * 0.5f;
			const float Visibility = Front > 0.0f ? 0.24f + 0.62f * Front : 0.24f * (Front + 0.25f) / 0.25f;
			const SEllipse Meridian{Center, {std::max(0.45f, std::abs(X)), R - 0.55f}, TILT};
			G.Arc(Meridian, Start, Start + PI, mix(0.42f, 0.82f, std::max(0.0f, Front)), Blend(P.m_Accent, P.m_CoreBright, std::max(0.0f, Front)).WithMultipliedAlpha(Visibility));
		}
		G.Arc({Center, {R, R}}, 0.0f, TAU, 0.85f, P.m_Accent.WithMultipliedAlpha(0.65f));
		G.Arc({Center, {R - 0.15f, R - 0.15f}, TILT}, PI * 0.92f, PI * 1.62f, 1.05f, P.m_CoreBright.WithMultipliedAlpha(0.78f));
		G.Arc(Orbit, 0.0f, PI, 0.88f, P.m_CoreBright.WithMultipliedAlpha(0.55f));
		if(Depth >= 0.0f)
			DrawSatellite(G, Orbit, P, Angle, false, Depth);
	}

	void DrawMorningStar(CGeometry &G, vec2 Center, const SQmTitleBadgePalette &P, float Angle, float Pulse)
	{
		G.Glow(Center, 15.0f, P.m_Accent.WithMultipliedAlpha(0.28f + 0.12f * Pulse), true);
		const float R = 5.2f + 0.4f * Pulse;
		for(int Index = 0; Index < 4; ++Index)
		{
			const float Start = Index * PI * 0.5f + 0.38f + Angle * 0.25f;
			G.Arc({Center, {R, R}}, Start, Start + 0.80f, 0.72f, P.m_Accent.WithMultipliedAlpha(0.34f + 0.16f * Pulse));
		}
		G.Sparkle(Center, 5.4f - 1.1f * Pulse, PI * 0.25f + 0.08f * std::sin(Angle), P.m_Accent.WithMultipliedAlpha(0.68f - 0.12f * Pulse), 0.16f);
		G.Sparkle(Center, 7.8f + 1.9f * Pulse, 0.06f * std::sin(Angle), P.m_CoreBright.WithMultipliedAlpha(0.86f + 0.14f * Pulse), 0.15f);
		G.Glow(Center, 4.2f, STAR_WHITE.WithAlpha(P.m_Accent.a * (0.60f + 0.20f * Pulse)));
		G.Disc(Center, 1.45f + 0.25f * Pulse, STAR_WHITE.WithAlpha(P.m_Accent.a * 0.96f));
		const float A = Square(0.5f + 0.5f * std::cos(Angle - 1.4f));
		const float B = Square(0.5f + 0.5f * std::cos(Angle - 3.6f));
		G.Sparkle(Center + vec2(-8.2f, -5.4f), 1.4f + 1.5f * A, 0.0f, P.m_CoreBright.WithMultipliedAlpha(0.30f + 0.65f * A), 0.2f);
		G.Sparkle(Center + vec2(6.8f, 5.6f), 1.1f + 1.4f * B, 0.2f, P.m_Accent.WithMultipliedAlpha(0.25f + 0.65f * B), 0.2f);
	}

	void DrawAccretionHighlights(CGeometry &G, const SEllipse &Orbit, ColorRGBA Color, float Phase, bool Front)
	{
		const float Min = Front ? 0.0f : PI;
		const float Max = Front ? PI : TAU;
		for(int Index = 0; Index < 2; ++Index)
		{
			const float Start = Wrap(Phase + Index * 0.5f) * TAU;
			for(const float Offset : {0.0f, -TAU})
			{
				const float A = std::max(Min, Start + Offset);
				const float B = std::min(Max, Start + Offset + 0.95f);
				if(B <= A)
					continue;
				const float Intensity = Front ? 0.88f * (0.55f + 0.45f * std::sin((A + B) * 0.5f)) : 0.42f;
				G.Arc(Orbit, A, B, Front ? 1.3f : 1.15f, Color.WithMultipliedAlpha(Intensity));
			}
		}
	}

	void DrawBlackHole(CGeometry &G, vec2 Center, const SQmTitleBadgePalette &P, float Phase, float Pulse)
	{
		constexpr float R = 4.35f;
		constexpr float TILT = -0.28f;
		G.Glow(Center, 15.0f, P.m_Accent.WithMultipliedAlpha(0.32f + 0.08f * Pulse), true);
		G.Arc({Center + rotate(vec2(0.0f, 0.30f), TILT), {5.60f, 5.60f}, TILT}, PI * 1.06f, PI * 1.94f, 1.45f, P.m_Accent.WithMultipliedAlpha(0.72f));
		G.Arc({Center + rotate(vec2(0.0f, 0.25f), TILT), {5.30f, 5.30f}, TILT}, PI * 1.14f, PI * 1.86f, 0.65f, P.m_CoreBright.WithMultipliedAlpha(0.68f));
		G.Arc({Center + rotate(vec2(0.0f, -0.3f), TILT), {5.40f, 5.40f}, TILT}, PI * 0.12f, PI * 0.88f, 1.05f, P.m_Accent.WithMultipliedAlpha(0.45f));

		const SEllipse Disc{Center, {10.2f, 2.35f}, TILT};
		G.Arc(Disc, PI, TAU, 1.4f, P.m_Accent.WithMultipliedAlpha(0.35f));
		DrawAccretionHighlights(G, {Center, {9.8f, 2.25f}, TILT}, P.m_CoreBright, Phase, false);
		for(int Index = 0; Index < 4; ++Index)
		{
			const float T = Wrap(Phase + Index * 0.25f);
			const float Distance = mix(11.4f, R + 0.7f, T * T);
			const vec2 Dir = Direction(TILT + Index * PI * 0.5f + T * 3.4f);
			G.Disc(Center + vec2(Dir.x, Dir.y * 0.42f) * Distance, 0.45f + 0.55f * (1.0f - T), P.m_CoreBright.WithMultipliedAlpha(0.72f * std::sin(T * PI)));
		}
		G.Disc(Center, R, EVENT_HORIZON.WithAlpha(P.m_Accent.a * 0.98f));
		G.Arc({Center, {R + 0.2f, R + 0.2f}}, 0.0f, TAU, 0.75f, P.m_CoreBright.WithMultipliedAlpha(0.76f + 0.14f * Pulse));
		G.Arc(Disc, 0.0f, PI, 1.9f, P.m_Accent.WithMultipliedAlpha(0.78f));
		G.Arc({Center, {8.6f, 1.9f}, TILT}, 0.06f, PI - 0.06f, 0.95f, P.m_CoreBright.WithMultipliedAlpha(0.84f));
		DrawAccretionHighlights(G, {Center, {9.6f, 2.2f}, TILT}, P.m_CoreBright, Phase, true);
	}

	void DrawCelestialBody(CGeometry &G, EQmTitleBadgeStyle Style, const SQmTitleBadgePalette &P, double TimeSec, float Lift)
	{
		const double Period = QmTitleBadgeTheme(Style).m_Period;
		const float Phase = Wrap(static_cast<float>(std::fmod(TimeSec, Period) / Period));
		const float Angle = Phase * TAU;
		const float Pulse = 0.5f + 0.5f * std::cos(Angle);
		const vec2 Center(G.m_Width - 14.5f, RADIUS - Lift);
		if(Style == EQmTitleBadgeStyle::MOON || Style == EQmTitleBadgeStyle::EARTH || Style == EQmTitleBadgeStyle::MORNING_STAR)
		{
			const float A = 0.25f + 0.75f * Square(0.5f + 0.5f * std::cos(Angle + TAU * 0.1f));
			const float B = 0.25f + 0.75f * Square(0.5f + 0.5f * std::cos(Angle + TAU * 0.55f));
			G.Sparkle({std::min(G.m_Width * 0.34f, 34.0f), 3.5f}, 0.85f + A * 0.65f, 0.12f, P.m_CoreBright.WithMultipliedAlpha(0.45f * A), 0.22f);
			G.Sparkle({G.m_Width * 0.62f, 20.6f}, 0.85f + B * 0.65f, 0.12f, P.m_CoreBright.WithMultipliedAlpha(0.45f * B), 0.22f);
		}
		switch(Style)
		{
		case EQmTitleBadgeStyle::MOON: DrawMoon(G, Center, P, Angle, Pulse); break;
		case EQmTitleBadgeStyle::SUN: DrawSun(G, Center, P, Angle, Pulse); break;
		case EQmTitleBadgeStyle::EARTH: DrawEarth(G, Center, P, Angle); break;
		case EQmTitleBadgeStyle::MORNING_STAR: DrawMorningStar(G, Center, P, Angle, Pulse); break;
		case EQmTitleBadgeStyle::BLACK_HOLE: DrawBlackHole(G, Center, P, Phase, Pulse); break;
		}
	}
} // namespace

SQmTitleSweepSchedule QmTitleSweepSchedule(uint32_t Seed)
{
	uint32_t State = (Seed + 1u) * 0x9e3779b1u;
	const auto Random = [&]() {
		State += 0x6d2b79f5u;
		uint32_t T = (State ^ (State >> 15)) * (1u | State);
		T ^= T + (T ^ (T >> 7)) * (61u | T);
		return (T ^ (T >> 14)) / 4294967296.0;
	};
	SQmTitleSweepSchedule Schedule;
	const double First = Seed == 0 ? 0.6 : 0.4 + Random() * 4.2;
	const double End = First + QM_TITLE_SWEEP_CYCLE_SEC;
	constexpr double MIN_STEP = QM_TITLE_SWEEP_DURATION_SEC + 1.8;
	constexpr double MAX_STEP = QM_TITLE_SWEEP_DURATION_SEC + 6.8;
	double Start = First;
	while(true)
	{
		Schedule.m_aStarts[Schedule.m_Count++] = Start;
		const double Remaining = End - Start;
		if(Remaining <= MAX_STEP)
			break;
		// 留出最后一次扫光到下个周期首扫之间的最小间隔。
		const double Step = MIN_STEP + 5.0 * std::pow(Random(), 1.15);
		Start += std::min(Step, Remaining - MIN_STEP);
	}
	return Schedule;
}

double QmTitleSweepProgress(double TimeSec, uint32_t Seed)
{
	if(!std::isfinite(TimeSec))
		return -1.0;
	// 按渲染线程缓存最近的槽位，聊天历史和种子变化不会导致缓存无限增长。
	struct SCacheEntry
	{
		uint32_t m_Seed = 0;
		SQmTitleSweepSchedule m_Schedule;
	};
	static thread_local std::array<SCacheEntry, 128> s_aCache;
	SCacheEntry &Entry = s_aCache[Seed % s_aCache.size()];
	if(Entry.m_Schedule.m_Count == 0 || Entry.m_Seed != Seed)
	{
		Entry.m_Seed = Seed;
		Entry.m_Schedule = QmTitleSweepSchedule(Seed);
	}
	const auto &Schedule = Entry.m_Schedule;
	double Time = std::fmod(TimeSec, QM_TITLE_SWEEP_CYCLE_SEC);
	if(Time < 0.0)
		Time += QM_TITLE_SWEEP_CYCLE_SEC;
	if(Time < Schedule.m_aStarts[0])
		Time += QM_TITLE_SWEEP_CYCLE_SEC;
	// MSVC 的 std::array 迭代器不是裸指针，不能写成 auto *const。
	// NOLINTNEXTLINE(readability-qualified-auto)
	const auto Begin = Schedule.m_aStarts.begin();
	// NOLINTNEXTLINE(readability-qualified-auto)
	const auto Next = std::upper_bound(Begin, Begin + Schedule.m_Count, Time);
	const double Elapsed = Time - *(Next - 1);
	return Elapsed < QM_TITLE_SWEEP_DURATION_SEC ? Elapsed / QM_TITLE_SWEEP_DURATION_SEC : -1.0;
}

void QmDrawTitleBadgeSurface(IGraphics *pGraphics, const CUIRect &Rect, const SQmTitleAppearance &Appearance, float Alpha, double TimeSec)
{
	const auto Palette = QmTitleBadgePalette(Appearance, Alpha);
	const bool Pill = Appearance.m_BackdropShape == EQmTitleBackdropShape::PILL;
	CGeometry G(*pGraphics, Rect, Pill);
	switch(Appearance.m_BackdropShape)
	{
	case EQmTitleBackdropShape::PILL:
	{
		// 胶囊的可见轮廓落在透明带中央，按实际屏幕像素消除阶梯边缘。
		const float Feather = std::min(G.m_Feather, BORDER * 0.5f);
		const auto Inside = Capsule(G.m_Width, Feather);
		const auto Outside = Capsule(G.m_Width, -Feather);
		DrawPillShadow(G, Inside, Outside, Palette.m_BgDeep.a * 0.32f);
		DrawPillBackdrop(G, Inside, Outside, Palette);
		DrawCelestialBody(G, Appearance.m_Style, Palette, TimeSec, 0.0f);
		DrawRim(G, Inside, Outside, Palette);
		break;
	}
	case EQmTitleBackdropShape::AURA:
		DrawAura(G, Palette, TimeSec, Appearance.m_ShowLogo);
		DrawCelestialBody(G, Appearance.m_Style, Palette, TimeSec, 0.0f);
		break;
	case EQmTitleBackdropShape::HORIZON:
		DrawHorizonMist(G, Palette);
		DrawCelestialBody(G, Appearance.m_Style, Palette, TimeSec, 1.3f);
		DrawHorizonTracks(G, Palette);
		break;
	}
}

void QmDrawTitleBadgeSweep(IGraphics *pGraphics, const CUIRect &Rect, const SQmTitleAppearance &Appearance, float Alpha, double TimeSec, uint32_t Seed)
{
	const float P = static_cast<float>(QmTitleSweepProgress(TimeSec, Seed));
	if(P <= 0.0f)
		return;
	const float Envelope = std::clamp(std::min(P, 1.0f - P) * 6.0f, 0.0f, 1.0f);
	const float Ease = P < 0.5f ? 2.0f * P * P : 1.0f - 2.0f * Square(1.0f - P);
	const bool Pill = Appearance.m_BackdropShape == EQmTitleBackdropShape::PILL;
	CGeometry G(*pGraphics, Rect, Pill);
	const auto Palette = QmTitleBadgePalette(Appearance, Alpha * Envelope);
	const ColorRGBA White = WHITE.WithAlpha(Palette.m_CoreBright.a);
	const ColorRGBA Core = Palette.m_CoreBright;
	constexpr float TILT = 0.44f;
	if(!Pill)
	{
		const bool Horizon = Appearance.m_BackdropShape == EQmTitleBackdropShape::HORIZON;
		const vec2 Center(mix(4.0f, G.m_Width - 4.0f, Ease), Horizon ? HEIGHT * 0.52f : RADIUS);
		G.Nebula({Center, {14.5f, 13.5f}, TILT}, Core.WithMultipliedAlpha(0.24f));
		G.Nebula({Center, {4.6f, 12.2f}, TILT}, White.WithMultipliedAlpha(0.40f));
		G.Nebula({Center + vec2(5.2f, 1.2f), {2.0f, 9.8f}, TILT}, White.WithMultipliedAlpha(0.28f));
		if(Horizon)
		{
			const vec2 Spark = HorizonTrack(G.m_Width).Point(Ease);
			G.Glow(Spark, 7.5f, Core.WithMultipliedAlpha(0.72f));
			G.Disc(Spark, 1.35f, White.WithMultipliedAlpha(0.96f));
		}
		return;
	}

	const vec2 Normal = Direction(TILT);
	const float Offset = dot(vec2(mix(-24.0f, G.m_Width + 24.0f, Ease), RADIUS), Normal);
	const auto Outer = Capsule(G.m_Width);
	const SPolygon Surface = Polygon(Outer);
	const SStop aWide[] = {{Offset - 16.0f, Core.WithAlpha(0.0f)}, {Offset, Core.WithMultipliedAlpha(0.16f)}, {Offset + 16.0f, Core.WithAlpha(0.0f)}};
	const SStop aMain[] = {{Offset - 5.6f, White.WithAlpha(0.0f)}, {Offset - 1.344f, Core.WithMultipliedAlpha(0.28f)},
		{Offset, White.WithMultipliedAlpha(0.36f)}, {Offset + 1.344f, Core.WithMultipliedAlpha(0.28f)}, {Offset + 5.6f, White.WithAlpha(0.0f)}};
	const SStop aFine[] = {{Offset + 5.0f, White.WithAlpha(0.0f)}, {Offset + 6.8f, White.WithMultipliedAlpha(0.26f)}, {Offset + 8.6f, White.WithAlpha(0.0f)}};
	DrawGradient(G, Surface, Normal, aWide);
	DrawGradient(G, Surface, Normal, aMain);
	DrawGradient(G, Surface, Normal, aFine);
	const auto Inner = Capsule(G.m_Width, BORDER);
	const SStop aRim[] = {{Offset - 18.0f, Core.WithAlpha(0.0f)}, {Offset - 3.6f, Core.WithMultipliedAlpha(0.62f)},
		{Offset, White.WithMultipliedAlpha(0.90f)}, {Offset + 3.6f, Core.WithMultipliedAlpha(0.62f)}, {Offset + 18.0f, Core.WithAlpha(0.0f)}};
	for(size_t Index = 0; Index < Outer.size(); ++Index)
	{
		const size_t Next = (Index + 1) % Outer.size();
		const vec2 aEdge[] = {Outer[Index], Outer[Next], Inner[Next], Inner[Index]};
		DrawGradient(G, Polygon(aEdge), Normal, aRim);
	}
}
