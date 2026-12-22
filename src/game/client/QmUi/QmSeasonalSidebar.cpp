#include "QmSeasonalSidebar.h"

#include <base/time.h>

#include <engine/graphics.h>

#include <game/client/ui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace
{
	void Triangle(IGraphics *pGraphics, vec2 A, vec2 B, vec2 C)
	{
		const IGraphics::CFreeformItem Item(A, B, C, C);
		pGraphics->QuadsDrawFreeform(&Item, 1);
	}

	void Stroke(IGraphics *pGraphics, vec2 A, vec2 B, float Width)
	{
		const vec2 D = B - A;
		const float Length = length(D);
		if(Length <= 0.0f)
			return;
		const vec2 N(-D.y / Length * Width * 0.5f, D.x / Length * Width * 0.5f);
		const IGraphics::CFreeformItem Item(A + N, B + N, A - N, B - N);
		pGraphics->QuadsDrawFreeform(&Item, 1);
	}

	void Ellipse(IGraphics *pGraphics, vec2 Center, vec2 Radius, int Segments = 24)
	{
		for(int Index = 0; Index < Segments; ++Index)
		{
			const float A = Index * 2.0f * pi / Segments;
			const float B = (Index + 1) * 2.0f * pi / Segments;
			Triangle(pGraphics, Center, Center + vec2(std::cos(A), std::sin(A)) * Radius, Center + vec2(std::cos(B), std::sin(B)) * Radius);
		}
	}

	void Star(IGraphics *pGraphics, vec2 Center, float Radius)
	{
		for(int Index = 0; Index < 10; ++Index)
		{
			const float A = Index * pi / 5.0f - pi * 0.5f;
			const float B = (Index + 1) * pi / 5.0f - pi * 0.5f;
			Triangle(pGraphics, Center, Center + direction(A) * Radius * (Index % 2 == 0 ? 1.0f : 0.43f),
				Center + direction(B) * Radius * (Index % 2 == 0 ? 0.43f : 1.0f));
		}
	}

	// 四芒星射线：用于树顶星芒与高级雪花核心高光。
	void FourPointStar(IGraphics *pGraphics, vec2 Center, float OuterR, float InnerR, float Angle)
	{
		for(int Index = 0; Index < 8; ++Index)
		{
			const float A = Angle + Index * pi * 0.25f;
			const float B = Angle + (Index + 1) * pi * 0.25f;
			const float RA = (Index % 2 == 0) ? OuterR : InnerR;
			const float RB = (Index % 2 == 0) ? InnerR : OuterR;
			Triangle(pGraphics, Center, Center + direction(A) * RA, Center + direction(B) * RB);
		}
	}

	unsigned HashSeed(unsigned Value)
	{
		Value ^= Value >> 16;
		Value *= 0x7feb352du;
		Value ^= Value >> 15;
		Value *= 0x846ca68bu;
		Value ^= Value >> 16;
		return Value;
	}

	float SeedUnit(unsigned Seed)
	{
		return static_cast<float>(HashSeed(Seed) & 0xFFFFu) / 65535.0f;
	}

	// 精致多层次圣诞树：雪垫、木干、5 层弧形下垂松针（带底层暗影与积雪高光）、
	// 若隐若现的金丝彩带、微光呼吸彩球与双层八芒星顶光。
	void DrawChristmasTree(IGraphics *pGraphics, vec2 BaseCenter, float Scale, double TimeSec, float PhaseOffset, bool Mirror)
	{
		const float Time = static_cast<float>(std::fmod(TimeSec, 120.0));
		const float SwayBase = std::sin(Time * 0.95f + PhaseOffset) * Scale * 0.045f;
		const float Sign = Mirror ? -1.0f : 1.0f;

		// 柔和地面雪垫
		pGraphics->SetColor(ColorRGBA(0.84f, 0.93f, 1.0f, 0.22f));
		Ellipse(pGraphics, BaseCenter + vec2(0.0f, Scale * 0.04f), vec2(Scale * 0.62f, Scale * 0.14f), 20);
		pGraphics->SetColor(ColorRGBA(0.92f, 0.97f, 1.0f, 0.30f));
		Ellipse(pGraphics, BaseCenter + vec2(-Sign * Scale * 0.06f, Scale * 0.02f), vec2(Scale * 0.42f, Scale * 0.085f), 16);

		// 树干（暗面 + 高光面）
		const float TrunkW = Scale * 0.14f;
		const float TrunkH = Scale * 0.34f;
		pGraphics->SetColor(ColorRGBA(0.28f, 0.17f, 0.11f, 0.85f));
		{
			const IGraphics::CFreeformItem Item(
				BaseCenter + vec2(-TrunkW, -TrunkH),
				BaseCenter + vec2(TrunkW, -TrunkH),
				BaseCenter + vec2(-TrunkW * 1.25f, 0.0f),
				BaseCenter + vec2(TrunkW * 1.25f, 0.0f));
			pGraphics->QuadsDrawFreeform(&Item, 1);
		}
		pGraphics->SetColor(ColorRGBA(0.42f, 0.27f, 0.17f, 0.65f));
		{
			const IGraphics::CFreeformItem Item(
				BaseCenter + vec2(-TrunkW * 0.25f, -TrunkH),
				BaseCenter + vec2(TrunkW * 0.72f, -TrunkH),
				BaseCenter + vec2(-TrunkW * 0.20f, 0.0f),
				BaseCenter + vec2(TrunkW * 0.90f, 0.0f));
			pGraphics->QuadsDrawFreeform(&Item, 1);
		}

		// 5 层松针（由底向上）
		struct STierSpec
		{
			float m_TopY;
			float m_BottomY;
			float m_HalfWidth;
			float m_Droop;
			float m_Shade;
		};
		static constexpr STierSpec s_aTiers[] = {
			{1.10f, 0.24f, 0.86f, 0.15f, 0.00f},
			{1.48f, 0.68f, 0.73f, 0.13f, 0.22f},
			{1.82f, 1.12f, 0.59f, 0.11f, 0.44f},
			{2.12f, 1.54f, 0.44f, 0.09f, 0.68f},
			{2.40f, 1.92f, 0.29f, 0.07f, 0.92f},
		};
		const ColorRGBA DeepPine(0.08f, 0.29f, 0.22f, 0.90f);
		const ColorRGBA FreshSpruce(0.24f, 0.58f, 0.45f, 0.88f);
		const ColorRGBA ShadowColor(0.04f, 0.14f, 0.11f, 0.36f);

		auto TierTop = [&](float HeightFactor, int Index) {
			const float T = (Index + 1) / 5.0f;
			return BaseCenter + vec2(SwayBase * T * T, -Scale * HeightFactor);
		};

		// 弧形下垂枝裙采样
		auto BoughEdgePoint = [&](vec2 Apex, float HalfW, float BottomOffset, float Droop, float U, int TierIdx) {
			const float Asym = (U > 0.0f ? 1.0f : -1.0f) * Sign * 0.03f * (TierIdx % 2 == 0 ? 1.0f : -0.6f);
			const float X = Apex.x + (U + Asym) * HalfW;
			// 中央略向下垂、外梢再微微下弯，形成自然松枝轮廓
			const float Arch = std::cos(U * pi * 0.5f) * Droop * 0.45f + (U * U) * Droop * 0.55f;
			// 锯齿状松针簇起伏
			const float Scallop = std::abs(std::sin(U * pi * 2.5f)) * Scale * 0.032f;
			return vec2(X, Apex.y + BottomOffset + Arch + Scallop);
		};

		for(int TierIdx = 0; TierIdx < 5; ++TierIdx)
		{
			const STierSpec &Tier = s_aTiers[TierIdx];
			const vec2 Apex = TierTop(Tier.m_TopY, TierIdx);
			const float HalfW = Scale * Tier.m_HalfWidth;
			const float DropH = Scale * (Tier.m_TopY - Tier.m_BottomY);
			const float Droop = Scale * Tier.m_Droop;
			const ColorRGBA BodyColor(
				mix(DeepPine.r, FreshSpruce.r, Tier.m_Shade),
				mix(DeepPine.g, FreshSpruce.g, Tier.m_Shade),
				mix(DeepPine.b, FreshSpruce.b, Tier.m_Shade),
				mix(DeepPine.a, FreshSpruce.a, Tier.m_Shade));
			const ColorRGBA LitSideColor(
				std::min(1.0f, BodyColor.r + 0.09f),
				std::min(1.0f, BodyColor.g + 0.12f),
				std::min(1.0f, BodyColor.b + 0.09f),
				BodyColor.a * 0.85f);

			constexpr int Segments = 10;
			// 先画下沿柔和投影（最底层省略）
			if(TierIdx > 0)
			{
				pGraphics->SetColor(ShadowColor);
				for(int s = 0; s < Segments; ++s)
				{
					const float U0 = -1.0f + 2.0f * s / Segments;
					const float U1 = -1.0f + 2.0f * (s + 1) / Segments;
					const vec2 P0 = BoughEdgePoint(Apex, HalfW * 0.96f, DropH + Scale * 0.045f, Droop, U0, TierIdx);
					const vec2 P1 = BoughEdgePoint(Apex, HalfW * 0.96f, DropH + Scale * 0.045f, Droop, U1, TierIdx);
					Triangle(pGraphics, Apex + vec2(0.0f, Scale * 0.05f), P0, P1);
				}
			}

			// 主枝叶层（受光侧略提亮，增强体积感）
			for(int s = 0; s < Segments; ++s)
			{
				const float U0 = -1.0f + 2.0f * s / Segments;
				const float U1 = -1.0f + 2.0f * (s + 1) / Segments;
				const vec2 P0 = BoughEdgePoint(Apex, HalfW, DropH, Droop, U0, TierIdx);
				const vec2 P1 = BoughEdgePoint(Apex, HalfW, DropH, Droop, U1, TierIdx);
				const bool LitSide = Mirror ? (U0 + U1 < 0.0f) : (U0 + U1 > 0.0f);
				pGraphics->SetColor(LitSide ? LitSideColor : BodyColor);
				Triangle(pGraphics, Apex, P0, P1);
			}

			// 枝梢薄雪高光（轻盈点缀，避免厚重白块）
			pGraphics->SetColor(ColorRGBA(0.90f, 0.96f, 1.0f, 0.42f));
			for(int s = 0; s < Segments; ++s)
			{
				const float U0 = -1.0f + 2.0f * s / Segments;
				const float U1 = -1.0f + 2.0f * (s + 1) / Segments;
				if(std::abs(U0 + U1) < 0.35f)
					continue;
				const vec2 P0 = BoughEdgePoint(Apex, HalfW * 0.99f, DropH, Droop, U0, TierIdx);
				const vec2 P1 = BoughEdgePoint(Apex, HalfW * 0.99f, DropH, Droop, U1, TierIdx);
				Stroke(pGraphics, P0 + vec2(0.0f, -Scale * 0.015f), P1 + vec2(0.0f, -Scale * 0.015f), std::max(0.65f, Scale * 0.036f));
			}

			// 极细暖金斜向灯串
			if(TierIdx < 4)
			{
				const float YL = DropH * (0.48f + 0.05f * (TierIdx % 2));
				const float YR = DropH * (0.76f - 0.03f * (TierIdx % 2));
				const int Beads = 6;
				for(int b = 0; b < Beads; ++b)
				{
					const float T0 = static_cast<float>(b) / Beads;
					const float T1 = static_cast<float>(b + 1) / Beads;
					const auto ArcPt = [&](float T) {
						const float U = mix(-0.78f, 0.78f, T) * Sign;
						const float Y = mix(YL, YR, T) + std::sin(T * pi) * Scale * 0.09f;
						return Apex + vec2(U * HalfW * 0.78f, Y);
					};
					const vec2 A = ArcPt(T0);
					const vec2 B = ArcPt(T1);
					pGraphics->SetColor(ColorRGBA(1.0f, 0.88f, 0.56f, 0.28f));
					Stroke(pGraphics, A, B, std::max(0.45f, Scale * 0.018f));
					if(b % 2 == 1)
					{
						const float Twinkle = 0.55f + 0.45f * std::sin(Time * 2.2f + PhaseOffset + TierIdx * 1.7f + b * 2.1f);
						pGraphics->SetColor(ColorRGBA(1.0f, 0.90f, 0.62f, 0.26f * Twinkle));
						Ellipse(pGraphics, A, vec2(Scale * 0.055f, Scale * 0.055f), 8);
						pGraphics->SetColor(ColorRGBA(1.0f, 0.95f, 0.80f, 0.72f * Twinkle));
						Ellipse(pGraphics, A, vec2(Scale * 0.022f, Scale * 0.022f), 6);
					}
				}
			}
		}

		// 柔和微光装饰球
		struct SOrnament
		{
			float m_X;
			float m_Y;
			ColorRGBA m_Color;
			float m_Size;
		};
		static constexpr SOrnament s_aOrnaments[] = {
			{-0.46f, 0.58f, ColorRGBA(0.95f, 0.34f, 0.38f, 0.86f), 0.060f},
			{0.34f, 0.46f, ColorRGBA(1.00f, 0.80f, 0.35f, 0.86f), 0.056f},
			{-0.18f, 0.96f, ColorRGBA(0.56f, 0.85f, 1.00f, 0.82f), 0.052f},
			{0.40f, 1.04f, ColorRGBA(0.95f, 0.34f, 0.38f, 0.84f), 0.050f},
			{-0.30f, 1.42f, ColorRGBA(1.00f, 0.80f, 0.35f, 0.84f), 0.048f},
			{0.20f, 1.56f, ColorRGBA(0.56f, 0.85f, 1.00f, 0.82f), 0.044f},
			{-0.14f, 1.88f, ColorRGBA(1.00f, 0.80f, 0.35f, 0.86f), 0.040f},
		};
		for(int i = 0; i < static_cast<int>(sizeof(s_aOrnaments) / sizeof(s_aOrnaments[0])); ++i)
		{
			const auto &O = s_aOrnaments[i];
			const float T = std::clamp(O.m_Y / 2.4f, 0.0f, 1.0f);
			const vec2 Pos = BaseCenter + vec2(O.m_X * Sign * Scale + SwayBase * T * T, -O.m_Y * Scale);
			const float Pulse = 0.65f + 0.35f * std::sin(Time * 1.9f + PhaseOffset + i * 1.37f);
			pGraphics->SetColor(O.m_Color.WithAlpha(0.18f * Pulse));
			Ellipse(pGraphics, Pos, vec2(Scale * O.m_Size * 2.1f, Scale * O.m_Size * 2.1f), 10);
			pGraphics->SetColor(O.m_Color.WithAlpha(O.m_Color.a * (0.78f + 0.22f * Pulse)));
			Ellipse(pGraphics, Pos, vec2(Scale * O.m_Size, Scale * O.m_Size), 10);
			pGraphics->SetColor(ColorRGBA(1.0f, 1.0f, 1.0f, 0.52f * Pulse));
			Ellipse(pGraphics, Pos + vec2(-Scale * O.m_Size * 0.32f, -Scale * O.m_Size * 0.32f), vec2(Scale * O.m_Size * 0.28f, Scale * O.m_Size * 0.28f), 6);
		}

		// 顶部双层八芒星与柔光晕
		const vec2 StarPos = TierTop(2.44f, 4);
		const float StarPulse = 0.82f + 0.18f * std::sin(Time * 2.4f + PhaseOffset);
		pGraphics->SetColor(ColorRGBA(1.0f, 0.86f, 0.45f, 0.10f * StarPulse));
		Ellipse(pGraphics, StarPos, vec2(Scale * 0.46f, Scale * 0.46f), 16);
		pGraphics->SetColor(ColorRGBA(1.0f, 0.89f, 0.52f, 0.20f * StarPulse));
		Ellipse(pGraphics, StarPos, vec2(Scale * 0.26f, Scale * 0.26f), 14);
		pGraphics->SetColor(ColorRGBA(1.0f, 0.85f, 0.40f, 0.92f));
		FourPointStar(pGraphics, StarPos, Scale * 0.28f * StarPulse, Scale * 0.08f, pi * 0.25f);
		pGraphics->SetColor(ColorRGBA(1.0f, 0.97f, 0.82f, 0.95f));
		FourPointStar(pGraphics, StarPos, Scale * 0.22f, Scale * 0.06f, 0.0f);
	}

	// 六重对称枝晶雪花：随种子改变分叉位置、分叉数量、主臂粗细与核心六角环，
	// 避免所有雪花长成一个死板的十字星。
	void DrawDendriticSnowflake(IGraphics *pGraphics, vec2 Center, float Radius, float Rotation, int Variant, ColorRGBA Color, float Growth)
	{
		const float R = Radius * Growth;
		if(R <= 0.35f)
			return;
		const float LineW = std::clamp(R * 0.13f, 0.45f, 1.15f);
		pGraphics->SetColor(Color);

		if(Variant == 0)
		{
			// 远景柔光雪粒
			Ellipse(pGraphics, Center, vec2(R * 0.62f, R * 0.62f), 8);
			pGraphics->SetColor(Color.WithMultipliedAlpha(0.35f));
			Ellipse(pGraphics, Center, vec2(R * 1.15f, R * 1.15f), 10);
			return;
		}

		// 中心微弱冰晶核
		const float CoreR = R * 0.24f;
		if(Variant >= 2)
		{
			for(int k = 0; k < 6; ++k)
			{
				const float A0 = Rotation + k * pi / 3.0f;
				const float A1 = Rotation + (k + 1) * pi / 3.0f;
				Stroke(pGraphics, Center + direction(A0) * CoreR, Center + direction(A1) * CoreR, LineW * 0.72f);
			}
		}

		const float BranchAngle = pi / 3.0f;
		for(int Arm = 0; Arm < 6; ++Arm)
		{
			const float Angle = Rotation + Arm * BranchAngle;
			const vec2 Dir = direction(Angle);
			const vec2 Tip = Center + Dir * R;
			Stroke(pGraphics, Center, Tip, LineW);

			if(Variant >= 1)
			{
				const float ForkPos = 0.56f;
				const float ForkLen = R * 0.36f * std::clamp((Growth - 0.15f) / 0.85f, 0.0f, 1.0f);
				if(ForkLen > 0.25f)
				{
					const vec2 Anchor = Center + Dir * (R * ForkPos);
					for(float Side : {-1.0f, 1.0f})
						Stroke(pGraphics, Anchor, Anchor + direction(Angle + Side * BranchAngle) * ForkLen, LineW * 0.78f);
				}
			}
			if(Variant >= 2)
			{
				const float InnerPos = 0.32f;
				const float InnerLen = R * 0.24f * std::clamp((Growth - 0.28f) / 0.72f, 0.0f, 1.0f);
				const float OuterPos = 0.78f;
				const float OuterLen = R * 0.18f * std::clamp((Growth - 0.42f) / 0.58f, 0.0f, 1.0f);
				for(float Side : {-1.0f, 1.0f})
				{
					const vec2 SideDir = direction(Angle + Side * BranchAngle);
					if(InnerLen > 0.25f)
						Stroke(pGraphics, Center + Dir * (R * InnerPos), Center + Dir * (R * InnerPos) + SideDir * InnerLen, LineW * 0.68f);
					if(OuterLen > 0.20f)
						Stroke(pGraphics, Center + Dir * (R * OuterPos), Center + Dir * (R * OuterPos) + SideDir * OuterLen, LineW * 0.62f);
				}
			}
			if(Variant == 3)
			{
				// 冰晶尖端小菱片
				const float Cap = R * 0.13f;
				pGraphics->SetColor(Color.WithMultipliedAlpha(0.85f));
				FourPointStar(pGraphics, Tip, Cap, Cap * 0.45f, Angle);
				pGraphics->SetColor(Color);
			}
		}
	}

	void DrawChristmasSnowfield(IGraphics *pGraphics, const CUIRect &Rect, double TimeSec)
	{
		constexpr int SNOW_COUNT = 34;
		const float Time = static_cast<float>(std::fmod(std::max(TimeSec, 0.0), 600.0));
		const bool Narrow = Rect.w < 90.0f;

		for(int i = 0; i < SNOW_COUNT; ++i)
		{
			const unsigned Base = static_cast<unsigned>(i + 1) * 747796405u + 2891336453u;
			const float LayerRand = SeedUnit(Base + 1);
			const int Layer = LayerRand < 0.42f ? 0 : (LayerRand < 0.76f ? 1 : 2); // 0=远景 1=中景 2=近景
			const float StartY = SeedUnit(Base + 2);
			const float FallSpeed = (Layer == 0 ? 0.022f : (Layer == 1 ? 0.036f : 0.052f)) * (0.75f + 0.55f * SeedUnit(Base + 3));
			const float Progress = std::fmod(StartY + Time * FallSpeed, 1.0f);

			// 边缘偏密、中心更克制且降低透明度，确保文字始终清晰可读。
			float NormX = SeedUnit(Base + 4);
			if(!Narrow && i % 3 != 0)
				NormX = (i % 2 == 0) ? (0.03f + 0.22f * NormX) : (0.97f - 0.22f * NormX);
			const float SwayAmp = (Layer == 0 ? 0.018f : (Layer == 1 ? 0.034f : 0.048f)) * (0.6f + 0.8f * SeedUnit(Base + 5));
			const float SwayFreq = 0.55f + 0.75f * SeedUnit(Base + 6);
			const float SwayPhase = SeedUnit(Base + 7) * 2.0f * pi;
			const float Wind = std::sin(Time * SwayFreq + SwayPhase) * SwayAmp + std::sin(Time * (SwayFreq * 0.43f) + SwayPhase * 1.7f) * SwayAmp * 0.45f;
			const float X = Rect.x + std::clamp(NormX + Wind, 0.02f, 0.98f) * Rect.w;
			const float Y = Rect.y + (-0.04f + Progress * 1.08f) * Rect.h;

			// 中心区域透明度柔和压低
			const float EdgeFactor = Narrow ? 0.75f : std::clamp(std::abs(NormX - 0.5f) * 2.1f, 0.26f, 1.0f);
			const float VerticalFade = std::clamp(std::min(Progress / 0.12f, (1.0f - Progress) / 0.14f), 0.0f, 1.0f);
			const float Twinkle = 0.72f + 0.28f * std::sin(Time * (1.2f + SeedUnit(Base + 8) * 1.6f) + SwayPhase);
			const float BaseAlpha = Layer == 0 ? 0.24f : (Layer == 1 ? 0.34f : 0.46f);
			const float Alpha = BaseAlpha * EdgeFactor * VerticalFade * Twinkle;
			if(Alpha <= 0.015f)
				continue;

			// 雪花在下落过程中轻微绽放生长与收缩
			const float GrowthOpen = std::clamp(0.45f + Progress * 2.2f, 0.45f, 1.0f);
			const float GrowthTail = std::clamp((1.0f - Progress) * 3.0f + 0.55f, 0.55f, 1.0f);
			const float Growth = std::min(GrowthOpen, GrowthTail) * (0.90f + 0.10f * std::sin(Time * 0.9f + SwayPhase));

			const float Radius = (Layer == 0 ? 1.5f : (Layer == 1 ? 2.9f : 4.8f)) * (0.78f + 0.48f * SeedUnit(Base + 9));
			const float SpinDir = (HashSeed(Base + 10) & 1u) ? 1.0f : -1.0f;
			const float SpinSpeed = (0.15f + 0.45f * SeedUnit(Base + 11)) * SpinDir;
			const float Rotation = SeedUnit(Base + 12) * 2.0f * pi + Time * SpinSpeed;
			const int Variant = Layer == 0 ? 0 : (Layer == 1 ? 1 : (SeedUnit(Base + 13) > 0.45f ? 3 : 2));

			const float Tint = SeedUnit(Base + 14);
			const ColorRGBA Color = Tint < 0.45f
				? ColorRGBA(0.94f, 0.98f, 1.0f, Alpha)
				: (Tint < 0.80f ? ColorRGBA(0.76f, 0.91f, 1.0f, Alpha) : ColorRGBA(0.84f, 0.95f, 0.99f, Alpha));
			DrawDendriticSnowflake(pGraphics, vec2(X, Y), Radius, Rotation, Variant, Color, Growth);
		}
	}

	ColorRGBA Accent(EQmSidebarHoliday Holiday, float Alpha)
	{
		switch(Holiday)
		{
		case EQmSidebarHoliday::SPRING_FESTIVAL:
		case EQmSidebarHoliday::NATIONAL_DAY: return ColorRGBA(1.0f, 0.76f, 0.29f, Alpha);
		case EQmSidebarHoliday::QINGMING: return ColorRGBA(0.48f, 0.79f, 0.65f, Alpha);
		case EQmSidebarHoliday::LABOUR_DAY: return ColorRGBA(0.96f, 0.70f, 0.35f, Alpha);
		case EQmSidebarHoliday::DRAGON_BOAT: return ColorRGBA(0.41f, 0.85f, 0.61f, Alpha);
		case EQmSidebarHoliday::MID_AUTUMN: return ColorRGBA(1.0f, 0.87f, 0.53f, Alpha);
		case EQmSidebarHoliday::HALLOWEEN: return ColorRGBA(1.0f, 0.55f, 0.16f, Alpha);
		default: return ColorRGBA(0.83f, 0.96f, 1.0f, Alpha);
		}
	}

	void Emblem(IGraphics *pGraphics, EQmSidebarHoliday Holiday, vec2 P, float R, double TimeSec)
	{
		const float Sway = std::sin(static_cast<float>(std::fmod(TimeSec, 6.0) * pi / 3.0)) * R * 0.10f;
		P.x += Sway;
		pGraphics->SetColor(Accent(Holiday, 0.58f));
		switch(Holiday)
		{
		case EQmSidebarHoliday::SPRING_FESTIVAL:
			Stroke(pGraphics, P - vec2(0, R * 1.4f), P + vec2(0, R * 1.5f), R * 0.10f);
			pGraphics->SetColor(ColorRGBA(0.91f, 0.20f, 0.22f, 0.68f));
			Ellipse(pGraphics, P, vec2(R * 0.72f, R));
			pGraphics->SetColor(Accent(Holiday, 0.65f));
			Stroke(pGraphics, P - vec2(R * 0.4f, R * 0.8f), P + vec2(R * 0.4f, -R * 0.8f), R * 0.13f);
			Stroke(pGraphics, P - vec2(R * 0.4f, -R * 0.8f), P + vec2(R * 0.4f, R * 0.8f), R * 0.13f);
			break;
		case EQmSidebarHoliday::QINGMING:
			for(int Branch = -1; Branch <= 1; ++Branch)
			{
				const vec2 A = P + vec2(Branch * R * 0.55f, -R);
				const vec2 B = A + vec2(Sway + Branch * R * 0.25f, R * 2.2f);
				Stroke(pGraphics, A, B, R * 0.07f);
				for(int Leaf = 0; Leaf < 4; ++Leaf)
				{
					const vec2 C = mix(A, B, 0.25f + Leaf * 0.2f);
					Triangle(pGraphics, C, C + vec2(-R * 0.4f, R * 0.4f), C + vec2(-R * 0.05f, R * 0.45f));
				}
			}
			break;
		case EQmSidebarHoliday::LABOUR_DAY:
			Stroke(pGraphics, P - vec2(0, R), P + vec2(0, R), R * 0.09f);
			for(int Index = 0; Index < 4; ++Index)
				for(int Side : {-1, 1})
				{
					const vec2 C = P + vec2(0, R * (0.65f - Index * 0.43f));
					Triangle(pGraphics, C, C + vec2(Side * R * 0.75f, -R * 0.45f), C + vec2(Side * R * 0.35f, -R * 0.65f));
				}
			break;
		case EQmSidebarHoliday::DRAGON_BOAT:
			Triangle(pGraphics, P - vec2(0, R), P + vec2(-R, R * 0.7f), P + vec2(R, R * 0.7f));
			pGraphics->SetColor(ColorRGBA(1.0f, 0.85f, 0.48f, 0.72f));
			Stroke(pGraphics, P + vec2(-R * 0.5f, 0), P + vec2(R * 0.7f, R * 0.45f), R * 0.12f);
			Stroke(pGraphics, P + vec2(R * 0.5f, 0), P + vec2(-R * 0.7f, R * 0.45f), R * 0.12f);
			break;
		case EQmSidebarHoliday::MID_AUTUMN:
			for(int Index = 0; Index < 24; ++Index)
			{
				const float A = pi * 0.5f + Index * pi / 24.0f;
				const float B = pi * 0.5f + (Index + 1) * pi / 24.0f;
				const IGraphics::CFreeformItem Item(P + direction(A) * R, P + direction(B) * R,
					P + vec2(std::cos(A) * R * 0.25f, std::sin(A) * R), P + vec2(std::cos(B) * R * 0.25f, std::sin(B) * R));
				pGraphics->QuadsDrawFreeform(&Item, 1);
			}
			break;
		case EQmSidebarHoliday::NATIONAL_DAY:
			pGraphics->SetColor(ColorRGBA(0.95f, 0.22f, 0.25f, 0.48f));
			Triangle(pGraphics, P + vec2(-R, -R), P + vec2(R, -R), P + vec2(-R, R));
			pGraphics->SetColor(Accent(Holiday, 0.75f));
			Star(pGraphics, P + vec2(-R * 0.25f, -R * 0.25f), R * 0.48f);
			break;
		case EQmSidebarHoliday::HALLOWEEN:
			Ellipse(pGraphics, P, vec2(R, R * 0.77f));
			pGraphics->SetColor(ColorRGBA(0.40f, 0.70f, 0.38f, 0.72f));
			Stroke(pGraphics, P - vec2(0, R * 0.6f), P - vec2(-R * 0.12f, R), R * 0.22f);
			pGraphics->SetColor(ColorRGBA(0.17f, 0.10f, 0.23f, 0.90f));
			for(int Side : {-1, 1})
			{
				const vec2 Eye = P + vec2(Side * R * 0.4f, -R * 0.13f);
				Triangle(pGraphics, Eye + vec2(0, -R * 0.18f), Eye + vec2(-R * 0.16f, R * 0.12f), Eye + vec2(R * 0.16f, R * 0.12f));
			}
			Stroke(pGraphics, P + vec2(-R * 0.32f, R * 0.3f), P + vec2(0, R * 0.44f), R * 0.10f);
			Stroke(pGraphics, P + vec2(0, R * 0.44f), P + vec2(R * 0.32f, R * 0.3f), R * 0.10f);
			break;
		default: break;
		}
	}
}

void CQmSeasonalSidebar::Render(CUi *pUi, IGraphics *pGraphics, const CUIRect &Rect, double TimeSec, float TreeGroundY, float TreeMinTopY)
{
	if(pUi->DrawingSuppressed() || Rect.w < 24.0f || Rect.h < 40.0f)
		return;
	const int64_t Timestamp = time_timestamp();
	const int64_t Minute = Timestamp / 60;
	if(Minute != m_LastMinute)
	{
		m_LastMinute = Minute;
		char aDate[32];
		int Year, Month, Day;
		if(str_timestamp_ex_try(Timestamp, aDate, sizeof(aDate), "%Y-%m-%d") &&
			std::sscanf(aDate, "%d-%d-%d", &Year, &Month, &Day) == 3)
			m_Holiday = QmSidebarHoliday(Year, Month, Day);
		else
			m_Holiday = EQmSidebarHoliday::NONE;
	}
	if(m_Holiday == EQmSidebarHoliday::NONE)
		return;
	if(!std::isfinite(TimeSec))
		TimeSec = 0.0;
	CUIRect Clip;
	Rect.Margin(3.0f, &Clip);
	pUi->ClipEnable(&Clip);
	pUi->FlushQuadBatch();
	pGraphics->TextureClear();
	pGraphics->QuadsBegin();
	pGraphics->QuadsSetRotation(0.0f);
	if(m_Holiday == EQmSidebarHoliday::CHRISTMAS)
	{
		DrawChristmasSnowfield(pGraphics, Rect, TimeSec);
		// 窄图标栏模式下平滑缩沉隐去树景，仅保留六角雪花氛围，避免突然跳变。
		const float TreeReveal = std::clamp((Rect.w - 86.0f) / 42.0f, 0.0f, 1.0f);
		if(TreeReveal > 0.02f)
		{
			// 落在侧栏底部空白处（所有页签下方）；空间不足时按可用高度等比缩略或隐去，绝不遮挡文字。
			const float GroundY = (TreeGroundY > Rect.y) ? TreeGroundY : (Rect.y + Rect.h - 4.0f);
			const float MinTopY = (TreeMinTopY > Rect.y) ? TreeMinTopY : (Rect.y + 8.0f);
			const float AvailableH = GroundY - MinTopY;
			if(AvailableH >= 28.0f)
			{
				const float MaxScaleByHeight = std::max(0.0f, (AvailableH - 6.0f) / 2.75f);
				const float SmoothReveal = TreeReveal * TreeReveal * (3.0f - 2.0f * TreeReveal);
				const float MainScale = std::min(std::clamp(Rect.w * 0.125f, 12.0f, 19.5f), MaxScaleByHeight) * SmoothReveal;
				if(MainScale >= 4.0f)
				{
					// 分割线之上铺一层极柔和的薄雪坡，让松林稳稳「站」在雪地上。
					pGraphics->SetColor(ColorRGBA(0.84f, 0.93f, 1.0f, 0.13f * SmoothReveal));
					Ellipse(pGraphics, vec2(Rect.x + Rect.w * 0.25f, GroundY - 1.0f), vec2(Rect.w * 0.30f, 4.5f), 18);
					pGraphics->SetColor(ColorRGBA(0.86f, 0.94f, 1.0f, 0.11f * SmoothReveal));
					Ellipse(pGraphics, vec2(Rect.x + Rect.w * 0.77f, GroundY - 1.0f), vec2(Rect.w * 0.28f, 4.0f), 18);

					const float LeftX = Rect.x + std::max(MainScale * 1.15f, 14.0f);
					const float RightX = Rect.x + Rect.w - std::max(MainScale * 1.12f, 13.0f);
					const float SinkY = (1.0f - SmoothReveal) * 8.0f;
					// 左前景一高一矮微错落的小松林 + 右侧一棵呼应，留出正中呼吸空间。
					DrawChristmasTree(pGraphics, vec2(LeftX + MainScale * 0.90f, GroundY - 1.0f + SinkY), MainScale * 0.68f, TimeSec, 2.7f, false);
					DrawChristmasTree(pGraphics, vec2(LeftX, GroundY + SinkY), MainScale, TimeSec, 0.0f, false);
					DrawChristmasTree(pGraphics, vec2(RightX, GroundY - 0.5f + SinkY), MainScale * 0.86f, TimeSec, 1.6f, true);
				}
			}
		}
	}
	else
	{
		const float R = std::clamp(Rect.w * 0.075f, 4.0f, 8.0f);
		// 顶部角饰和两侧窄轨道留出文字及按钮中心，不创建任何输入控件。
		if(Rect.w >= 96.0f)
		{
			for(int Side : {-1, 1})
				Emblem(pGraphics, m_Holiday, vec2(Side < 0 ? Rect.x + R * 1.9f : Rect.x + Rect.w - R * 1.9f, Rect.y + R * 2.1f), R, TimeSec);
		}
		for(int Index = 0; Index < QM_SIDEBAR_HOLIDAY_PARTICLES; ++Index)
		{
			const auto Particle = QmSidebarHolidayParticle(m_Holiday, Index, TimeSec);
			const vec2 P = vec2(Rect.x, Rect.y) + Particle.m_Position * vec2(Rect.w, Rect.h);
			pGraphics->SetColor(Accent(m_Holiday, Particle.m_Alpha));
			if(m_Holiday == EQmSidebarHoliday::QINGMING)
				Stroke(pGraphics, P, P + vec2(-Particle.m_Size, Particle.m_Size * 2.0f), 0.6f);
			else if(m_Holiday == EQmSidebarHoliday::HALLOWEEN)
			{
				const float S = Particle.m_Size;
				Triangle(pGraphics, P, P + vec2(-S * 1.7f, -S), P + vec2(-S * 0.7f, S * 0.3f));
				Triangle(pGraphics, P, P + vec2(S * 1.7f, -S), P + vec2(S * 0.7f, S * 0.3f));
			}
			else
				Star(pGraphics, P, Particle.m_Size);
		}
	}
	pGraphics->QuadsEnd();
	pGraphics->SetColor(1, 1, 1, 1);
	pUi->ClipDisable();
}
