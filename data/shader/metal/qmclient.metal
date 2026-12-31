#include <metal_stdlib>
#include "metal_types.h"

using namespace metal;

struct SMetalVertex
{
	float2 m_Position [[attribute(0)]];
	float2 m_TexCoord [[attribute(1)]];
	float4 m_Color [[attribute(2)]];
};

struct SMetalTex3DVertex
{
	float2 m_Position [[attribute(0)]];
	float4 m_Color [[attribute(1)]];
	float3 m_TexCoord [[attribute(2)]];
};

struct SMetalVertexOut
{
	float4 m_Position [[position]];
	float2 m_TexCoord;
	float4 m_Color;
};

struct SMetalTex3DVertexOut
{
	float4 m_Position [[position]];
	float3 m_TexCoord;
	float4 m_Color;
};

struct SMetalTileVertex
{
	float2 m_Position [[attribute(0)]];
	uchar4 m_TexCoord [[attribute(1)]];
};

struct SMetalTilePlainVertex
{
	float2 m_Position [[attribute(0)]];
};

struct SMetalQuadVertex
{
	float4 m_PositionCenter [[attribute(0)]];
	float4 m_Color [[attribute(1)]];
	float2 m_TexCoord [[attribute(2)]];
};

struct SMetalQuadPlainVertex
{
	float4 m_PositionCenter [[attribute(0)]];
	float4 m_Color [[attribute(1)]];
};

vertex SMetalVertexOut qmclient_vertex(SMetalVertex Vertex [[stage_in]], constant SMetalUniforms &Uniforms [[buffer(1)]])
{
	SMetalVertexOut Out;
	Out.m_Position = Uniforms.m_MVP * float4(Vertex.m_Position, 0.0, 1.0);
	Out.m_TexCoord = Vertex.m_TexCoord;
	Out.m_Color = float4(Vertex.m_Color) * Uniforms.m_Color;
	return Out;
}

struct SMetalSolidVertex
{
	packed_float2 m_Position;
	uchar4 m_Color;
};

vertex SMetalVertexOut qmclient_solid_vertex(device const SMetalSolidVertex *Vertices [[buffer(0)]], constant SMetalUniforms &Uniforms [[buffer(1)]], uint VertexId [[vertex_id]])
{
	const SMetalSolidVertex Vertex = Vertices[VertexId];
	SMetalVertexOut Out;
	Out.m_Position = Uniforms.m_MVP * float4(float2(Vertex.m_Position), 0.0f, 1.0f);
	Out.m_TexCoord = float2(0);
	Out.m_Color = float4(Vertex.m_Color) / 255.0f;
	return Out;
}

fragment float4 qmclient_fragment(SMetalVertexOut Input [[stage_in]])
{
	return Input.m_Color;
}

fragment float4 qmclient_textured_fragment(SMetalVertexOut Input [[stage_in]], texture2d<float> Texture [[texture(0)]], sampler Sampler [[sampler(0)]], constant SMetalUniforms &Uniforms [[buffer(1)]])
{
	// UI 模糊最终全分辨率合成输出到 8-bit 帧缓冲：Uniforms.m_Params.x = 1 时叠加 (-0.5,+0.5) LSB 静态 IGN 抖动（仅 RGB）。
	float4 Clr = Texture.sample(Sampler, Input.m_TexCoord) * Input.m_Color;
	float Ign = fract(52.9829189 * fract(dot(Input.m_Position.xy, float2(0.06711056, 0.00583715))));
	float Dither = (Ign - 0.5) * (0.99 / 255.0) * Uniforms.m_Params.x;
	Clr.rgb = clamp(Clr.rgb + float3(Dither), 0.0, 1.0);
	return Clr;
}

struct SMetalRing
{
	float4 m_Pos01 [[attribute(0)]];
	float4 m_Pos23 [[attribute(1)]];
	float4 m_Ring [[attribute(2)]];
	float4 m_Color [[attribute(3)]];
};

struct SMetalRingOut
{
	float4 m_Position [[position]];
	float2 m_TexCoord;
	float4 m_Color;
	float4 m_Ring [[flat]];
};

vertex SMetalRingOut qmclient_procedural_ring_vertex(SMetalRing Vertex [[stage_in]], constant SMetalUniforms &Uniforms [[buffer(1)]], uint Corner [[vertex_id]])
{
	const float4 Pair = Corner < 2 ? Vertex.m_Pos01 : Vertex.m_Pos23;
	const float2 Position = (Corner & 1) == 0 ? Pair.xy : Pair.zw;
	SMetalRingOut Out;
	Out.m_Position = Uniforms.m_MVP * float4(Position, 0.0, 1.0);
	Out.m_TexCoord = float2(Corner == 1 || Corner == 2 ? 1.0 : 0.0, Corner >= 2 ? 1.0 : 0.0);
	Out.m_Color = Vertex.m_Color;
	Out.m_Ring = Vertex.m_Ring;
	return Out;
}

fragment float4 qmclient_procedural_ring_fragment(SMetalRingOut Input [[stage_in]])
{
	const float4 RingParams = Input.m_Ring;
	const float InnerRadius = RingParams.x;
	const float OuterRadius = RingParams.y;
	const float Sweep = max(RingParams.w - RingParams.z, 0.0);
	const float2 Point = Input.m_TexCoord - float2(0.5);
	const float Radius = length(Point);
	const float RadialDistance = max(InnerRadius - Radius, Radius - OuterRadius);
	const float RadialFeather = max(fwidth(Radius), 0.0005);
	const float RadialCoverage = 1.0 - smoothstep(-RadialFeather * 0.5, RadialFeather * 0.5, RadialDistance);
	if(Sweep >= 6.2830)
		return float4(Input.m_Color.rgb, Input.m_Color.a * RadialCoverage);
	const float Angle = atan2(Point.y, Point.x);
	float RelativeAngle = fmod(Angle - RingParams.z, 6.28318530718);
	if(RelativeAngle < 0.0)
		RelativeAngle += 6.28318530718;
	const float AngularFeather = max(fwidth(Angle), 0.0015);
	const float AngularCoverage = smoothstep(0.0, AngularFeather, RelativeAngle) * smoothstep(0.0, AngularFeather, Sweep - RelativeAngle);
	return float4(Input.m_Color.rgb, Input.m_Color.a * RadialCoverage * AngularCoverage);
}

struct SMetalProceduralEntityInstance
{
	float4 m_Bounds [[attribute(0)]];
	float4 m_Material [[attribute(1)]];
};

struct SMetalProceduralEntityOut
{
	float4 m_Position [[position]];
	float2 m_TexCoord;
	int m_Packed [[flat]];
	float4 m_EntityColor [[flat]];
	float2 m_WorldPos;
};

vertex SMetalProceduralEntityOut qmclient_entity_instances_vertex(SMetalProceduralEntityInstance Instance [[stage_in]],
	constant SMetalUniforms &Uniforms [[buffer(1)]], constant float4 *Params [[buffer(2)]], uint Corner [[vertex_id]])
{
	const bool Right = Corner == 1 || Corner == 2;
	const bool Bottom = Corner >= 2;
	const float2 Position = float2(Right ? Instance.m_Bounds.z : Instance.m_Bounds.x, Bottom ? Instance.m_Bounds.w : Instance.m_Bounds.y);
	SMetalProceduralEntityOut Out;
	Out.m_Position = Uniforms.m_MVP * float4(Position, 0.0, 1.0);
	Out.m_TexCoord = float2(Right ? 1.0 : 0.0, Bottom ? 1.0 : 0.0);
	int3 Bytes = int3(round(Instance.m_Material.rgb * 255.0));
	int Packed = Bytes.r | (Bytes.g << 8) | (Bytes.b << 16);
	Out.m_Packed = Packed;
	Out.m_WorldPos = Position;
	int Category = (Packed >> 4) & 7;
	bool Wall = Category <= 1 && (Packed & 256) != 0;
	int Variant = (Packed >> 9) & 127;
	float4 Base;
	if(Wall)
		Base = Params[13 + clamp(Category, 0, 1)];
	else if(Category == 7)
		Base = Params[9 + clamp(Variant, 0, 3)];
	else
		Base = Params[2 + Category];
	float Brightness = Category == 7 ? 1.0 : Variant / 100.0;
	Base.rgb = clamp(Base.rgb * Brightness, float3(0.0), float3(1.0));
	Out.m_EntityColor = Base;
	return Out;
}

static float QmEntityCornerRadius(int Packed, float2 UV)
{
	bool Left = UV.x < 0.5;
	bool Top = UV.y < 0.5;
	int Bit;
	if(Top)
		Bit = Left ? 1 : 2;
	else
		Bit = Left ? 8 : 4;
	return (Packed & Bit) != 0 ? 6.0 : 0.0;
}

static float QmEntityCellDistance(float2 UV, int Packed, int Boundary)
{
	float2 Point = (UV - float2(0.5)) * 32.0;
	float Radius = QmEntityCornerRadius(Packed, UV);
	float2 HalfSize = float2(16.0 - Radius);
	float2 Q = abs(Point) - HalfSize;
	float Distance = max((Boundary & 1) != 0 ? -Point.x - 16.0 : -32.0, (Boundary & 2) != 0 ? Point.x - 16.0 : -32.0);
	Distance = max(Distance, (Boundary & 4) != 0 ? -Point.y - 16.0 : -32.0);
	Distance = max(Distance, (Boundary & 8) != 0 ? Point.y - 16.0 : -32.0);
	if(Radius > 0.0 && Q.x > 0.0 && Q.y > 0.0)
		Distance = length(Q) - Radius;
	return Distance;
}

static float3 QmEntityEdgeColor(float3 Base, float2 UV, float2 World, int Packed, float Time)
{
	int Effect = (Packed >> 20) & 3;
	float Distance = QmEntityCellDistance(UV, Packed, (Packed >> 16) & 15);
	float Depth = max(-Distance, 0.0f);
	if(Depth >= 5.0f)
		return Base;

	float Along = World.x + World.y;
	float Fade = 1.0f - smoothstep(0.5f, 5.0f, Depth);
	if(Effect == 1)
	{
		float3 Rainbow = 0.5f + 0.5f * cos(Along * 0.012f - Time * 0.7f + float3(0.0f, 2.0944f, 4.1888f));
		return mix(Base, max(Base, Rainbow), 0.23f * Fade);
	}
	if(Effect == 2)
	{
		float Branch = abs(fract(Along * 0.08333f) - 0.5f);
		float Crystal = 1.0f - smoothstep(0.05f, 0.14f, min(Branch, abs(Branch - Depth * 0.14f)));
		return mix(Base, max(Base, float3(0.73f, 0.88f, 1.0f)), (0.12f + 0.24f * Crystal) * Fade);
	}
	float Wave = 0.5f + 0.5f * sin(Along * 0.11f - Time * 1.8f + Depth * 1.3f);
	return mix(Base, max(Base, float3(1.0f, 0.69f, 0.37f)), Wave * Fade * 0.16f);
}

fragment float4 qmclient_procedural_entity_fragment(SMetalProceduralEntityOut Input [[stage_in]], constant float4 *Params [[buffer(1)]])
{
	int Packed = Input.m_Packed;
	int Category = (Packed >> 4) & 7;
	bool Horizontal = (Packed & 128) != 0;
	bool Wall = Category <= 1 && (Packed & 256) != 0;
	float4 Base = Input.m_EntityColor;

	if(Wall || Category < 5)
	{
		float Coverage = 1.0;
		if((Packed & 15) != 0)
		{
			float Radius = QmEntityCornerRadius(Packed, Input.m_TexCoord);
			float2 Arc = abs((Input.m_TexCoord - float2(0.5)) * 32.0) - float2(16.0 - Radius);
			float2 ArcPixel = fwidth(Input.m_TexCoord) * 32.0;
			if(Radius > 0.0 && Arc.x > 0.0 && Arc.y > 0.0)
			{
				float Feather = max(length(ArcPixel), 0.55);
				Coverage = 1.0 - smoothstep(-Feather * 0.5, Feather * 0.5, length(Arc) - Radius);
			}
		}
		if((Packed & 0x300000) != 0 && Coverage > 0.0f)
			Base.rgb = QmEntityEdgeColor(Base.rgb, Input.m_TexCoord, Input.m_WorldPos, Packed, Params[0].x);
		return float4(Base.rgb, Base.a * Coverage);
	}
	float2 UV = clamp(Input.m_TexCoord, float2(0.0), float2(1.0));
	float Distance = QmEntityCellDistance(UV, Packed, Packed >> 16);
	float Feather = max(fwidth(Distance), 0.55);
	float Inside = 1.0 - smoothstep(-Feather * 0.5, Feather * 0.5, Distance);
	if(Inside <= 0.0)
		return float4(0.0);

	if(Category == 7)
		return float4(Base.rgb, Base.a * Inside);

	if(Params[0].w > 0.5)
	{
		float2 Tile = Input.m_WorldPos / 32.0;
		float2 UVInTile = fract(Tile);
		float2 Grid = floor(UVInTile * 8.0);
		float2 Pixel = fwidth(Tile) * 8.0;
		float Fade = smoothstep(0.25, 0.65, max(Pixel.x, Pixel.y));
		float Highlight = mix(1.0 - fmod(Grid.x + Grid.y, 2.0), 0.5, Fade);
		float Dark = float((UVInTile.x < 0.5) != (UVInTile.y < 0.5));
		Dark = mix(Dark, 0.5, smoothstep(0.25, 0.65, max(Pixel.x, Pixel.y) * 0.25));
		float3 LightColor = mix(Base.rgb, float3(1.0), 0.12 * Highlight);
		float3 DarkColor = Base.rgb * mix(0.39, 0.34, Highlight);
		return float4(mix(LightColor, DarkColor, Dark), Base.a * Inside);
	}

	if(Category == 5)
	{
		float2 ShapeUV = Horizontal ? float2(UV.y, UV.x) : UV;
		float2 Grid = min(floor(ShapeUV * 8.0), float2(7.0));
		float Fade = smoothstep(0.25, 0.65, max(fwidth(ShapeUV.x), fwidth(ShapeUV.y)) * 8.0);
		float Mosaic = mix(mix(0.28, 1.0, fmod(Grid.x + Grid.y, 2.0)), 0.64, Fade);
		return float4(Base.rgb, Base.a * Mosaic * Inside);
	}

	if(Category == 6)
	{
		float2 Grid = floor(Input.m_WorldPos / 8.0);
		float Fade = smoothstep(2.0, 5.2, max(fwidth(Input.m_WorldPos.x), fwidth(Input.m_WorldPos.y)));
		float Mosaic = mix(mix(0.35, 1.0, fmod(Grid.x + Grid.y, 2.0)), 0.675, Fade);
		return float4(Base.rgb, Base.a * Mosaic * Inside);
	}

	return float4(Base.rgb, Base.a * Inside);
}

// 圆角形状由曲线档位 CurveType、连续曲率强度 Smoothing（0 = 圆弧）和外扩 Expand
// （整块形状按距离场向外偏移，等价于同一条曲线的等距外扩）描述。
//
// 曲线档位：0 = 原圆弧（旧外观），1 = 超椭圆（p 范数），2 = 五次贝塞尔，
// 3 = 圆锥贝塞尔（有理二次）。超椭圆与五次贝塞尔的端点曲率都是 0，是真正的
// 连续曲率；圆锥贝塞尔的端点曲率恒为 1/(2W^2 E)，只能把接缝跳变压小，做不到 0。
// 圆锥曲线角（有理二次 Bézier）：P0=(E,0)、P1=(E,E)、P2=(0,E)，权重 W。
// W = 0.7071 时正好是圆弧；W 越大角越平。零等值线就是这条曲线本身。
float2 ConicCornerPoint(float T, float E, float W)
{
	const float B0 = (1.0 - T) * (1.0 - T);
	const float B1 = 2.0 * W * T * (1.0 - T);
	const float B2 = T * T;
	const float Den = B0 + B1 + B2;
	return float2((B0 + B1) * E, (B1 + B2) * E) / Den;
}

float2 ConicCornerDerivative(float T, float E, float W)
{
	const float B0 = (1.0 - T) * (1.0 - T);
	const float B1 = 2.0 * W * T * (1.0 - T);
	const float B2 = T * T;
	const float D0 = -2.0 * (1.0 - T);
	const float D1 = 2.0 * W * (1.0 - 2.0 * T);
	const float D2 = 2.0 * T;
	const float Den = B0 + B1 + B2;
	const float DDen = D0 + D1 + D2;
	const float2 Num = float2((B0 + B1) * E, (B1 + B2) * E);
	const float2 DNum = float2((D0 + D1) * E, (D1 + D2) * E);
	return (DNum * Den - Num * DDen) / (Den * Den);
}

float ConicCornerDistance(float2 P, float E, float W)
{
	float Best = 1e9;
	float BestT = 0.5;
	for(int i = 0; i <= 4; i++)
	{
		const float T = float(i) / 4.0;
		const float Dist = length(ConicCornerPoint(T, E, W) - P);
		if(Dist < Best)
		{
			Best = Dist;
			BestT = T;
		}
	}
	float T = BestT;
	for(int i = 0; i < 4; i++)
	{
		const float2 Q = ConicCornerPoint(T, E, W);
		const float2 D = ConicCornerDerivative(T, E, W);
		T = clamp(T - dot(Q - P, D) / max(dot(D, D), 0.000001), 0.0, 1.0);
	}
	const float2 Q = ConicCornerPoint(T, E, W);
	const float Dist = length(Q - P);
	// Corner 坐标离角点越近越靠内：比曲线更近角点 = 形状内部 = 负值。
	return dot(P - Q, P) > 0.0 ? Dist : -Dist;
}

// 连续曲率的代价是曲率峰值升高：90° 转弯、端点曲率归零、圆角长度不变时，峰值
// 必然高于圆弧（超椭圆满强度能到 2.5 倍）。所以圆角沿边拉长来补偿，拉长量受有效
// 半径上限约束，曲线强度按「实际拿到多少生长」反解——扩不动时（胶囊、短边很近的
// 小控件）自动退回圆弧，不会被强行压弯。
// x = 实际生效的圆角半径（含沿边拉长），y = 实际生效的曲线强度。
float2 RoundedCornerShape(float2 HalfSize, float Radius, float Smoothing, float CurveType, float SeamAmount, float CapsuleStrength)
{
	// 原圆弧档就是旧外观：不扩展、也不换曲线。
	const float Amount = CurveType > 0.5 ? clamp(Smoothing, 0.0, 1.0) : 0.0;
	const float MinHalf = max(min(HalfSize.x, HalfSize.y), 0.0001);
	const float ClampedRadius = clamp(Radius, 0.0, MinHalf);
	// 苹果胶囊即使全局曲线档是「原圆弧」也要生效，所以这里给接缝参数留一个例外。
	if(ClampedRadius <= 0.0 || (Amount <= 0.0 && SeamAmount <= 0.9))
		return float2(ClampedRadius, 0.0);
	// 只有「真的有一段直边」的胶囊才谈得上接缝：正圆（滑块圆点、单选按钮）四个角
	// 本来就是连续的，不该被压成方圆，所以再要求长边明显长于短边。
	// 判据与 CPU 侧 ResolveRoundedCornerShape 必须逐字一致，否则两边生长上限不同。
	const bool Capsule = ClampedRadius >= MinHalf * (9.0 / 10.0) && max(HalfSize.x, HalfSize.y) > MinHalf * 1.2;
	// 生长上限：普通控件封在短边的 25%，已经是胶囊的元素放宽到短边的 40%；
	// 这里用半边长表示，所以系数是 0.5 / 0.8。上限只限制生长，不回收更大的半径。
	const float MaxRadius = max(MinHalf * (Capsule ? 0.8 : 0.5), ClampedRadius);
	float EffectiveRadius = clamp(ClampedRadius * (1.0 + 1.3 * Amount), ClampedRadius, MaxRadius);
	float EffectiveAmount = clamp((EffectiveRadius / ClampedRadius - 1.0) / 1.3, 0.0, 1.0);
	// 苹果连续曲率自己负责沿边外扩（足迹 = r*(1 + 0.528665*s)），半径不再按 1.3 倍生长，
	// 强度直接取平滑度；否则会和曲线自身的扩边叠加，圆角被放大两次。
	if(int(CurveType + 0.5) == 4)
	{
		EffectiveRadius = ClampedRadius;
		// 足迹必须塞进短边半高，塞不下就按短边等比削这一个标量：分轴各钳一次就是把端帽
		// 拉成橄榄头，上下两个角的肩部还会互相穿过中线，端边挤出外凸的唇边。
		const float MaxAmount = max(MinHalf / ClampedRadius - 1.0, 0.0) / 0.528665;
		EffectiveAmount = clamp(min(clamp(Smoothing, 0.0, 1.0), MaxAmount), 0.0, 1.0);
	}
	// 胶囊端帽由端头构造单独负责（正圆 / 丝滑肩部 / 苹果端帽，见 RoundedRectDistance），
	// 圆角曲线不参与：半径已经贴到短边一半，任何沿边外扩都会穿过中线。
	// 几何兜底因此按正圆胶囊生成，与端头构造最多差 0.021 r。
	if(Capsule)
		EffectiveAmount = 0.0;
	return float2(EffectiveRadius, EffectiveAmount);
}

// 五次贝塞尔圆角：控制点 P0=(1,0)、P1=(1,y1)、P2=(x2,y2)、P3=(y2,x2)、
// P4=(y1,1)、P5=(0,1)。前两个控制点都落在 x=1 上，端点切向沿直边、曲率恒为 0，
// 这就是「真连续曲率」的来源。两组取值之间按强度插值：0 取曲率匹配的三次圆弧
// 升阶结果（几乎就是圆弧），1 取拟合圆锥 W=1.2 手感的那组（外形偏差 0.6%）。
// 一次返回点与切向量：牛顿迭代每轮两样都要，分开写会把伯恩斯坦求和做两遍。
float4 QuinticCorner(float T, float E, float Amount)
{
	const float Y1 = mix(0.3291504, 0.14, Amount);
	const float X2 = mix(0.8645747, 1.0, Amount);
	const float Y2 = mix(0.6291504, 0.80, Amount);
	const float U = 1.0 - T;
	const float U2 = U * U;
	const float T2 = T * T;
	const float B0 = U2 * U2 * U;
	const float B1 = 5.0 * T * U2 * U2;
	const float B2 = 10.0 * T2 * U2 * U;
	const float B3 = 10.0 * T2 * T * U2;
	const float B4 = 5.0 * T2 * T2 * U;
	const float B5 = T2 * T2 * T;
	const float2 Point = B0 * float2(1.0, 0.0) + B1 * float2(1.0, Y1) + B2 * float2(X2, Y2) + B3 * float2(Y2, X2) + B4 * float2(Y1, 1.0) + B5 * float2(0.0, 1.0);
	const float D0 = 5.0 * U2 * U2;
	const float D1 = 20.0 * T * U2 * U;
	const float D2 = 30.0 * T2 * U2;
	const float D3 = 20.0 * T2 * T * U;
	const float D4 = 5.0 * T2 * T2;
	const float2 Derivative = D0 * float2(0.0, Y1) + D1 * (float2(X2, Y2) - float2(1.0, Y1)) + D2 * (float2(Y2, X2) - float2(X2, Y2)) + D3 * (float2(Y1, 1.0) - float2(Y2, X2)) + D4 * (float2(0.0, 1.0) - float2(Y1, 1.0));
	return float4(Point.x, Point.y, Derivative.x, Derivative.y) * E;
}

float QuinticCornerDistance(float2 P, float E, float Amount)
{
	float Best = 1e9;
	float BestT = 0.5;
	for(int i = 0; i <= 5; i++)
	{
		const float T = float(i) / 5.0;
		const float Dist = length(QuinticCorner(T, E, Amount).xy - P);
		if(Dist < Best)
		{
			Best = Dist;
			BestT = T;
		}
	}
	float T = BestT;
	for(int i = 0; i < 4; i++)
	{
		const float4 Node = QuinticCorner(T, E, Amount);
		T = clamp(T - dot(Node.xy - P, Node.zw) / max(dot(Node.zw, Node.zw), 0.000001), 0.0, 1.0);
	}
	const float2 Q = QuinticCorner(T, E, Amount).xy;
	const float Dist = length(Q - P);
	// Corner 坐标离角点越近越靠内：比曲线更近角点 = 形状内部 = 负值。
	return dot(P - Q, P) > 0.0 ? Dist : -Dist;
}

// 苹果连续曲率圆角的控制点：P0 是起点，之后每段两个手柄加一个段末点，共 10 个。
// 前 5 个独立，P5..P9 关于对角线镜像（P[9-i] = P[i].yx）。
// [0] = 三段 30° 圆弧（手柄 k = 4/3·tan(7.5°)），[1] = UIBezierPath(roundedRect:) 实测值
// （与 CoreAnimation 逐像素一致：足迹 1.528665 r，最贴角点 0.41225 r）。
// 坐标：角点在原点、直边沿 +x/+y，曲线从 (足迹, 0) 走到 (0, 足迹)。
float2 AppleCornerControlPoint(int Index, float S)
{
	const int Mirrored = Index > 4 ? 9 - Index : Index;
	float2 Arc;
	float2 Continuous;
	if(Mirrored == 0)
	{
		Arc = float2(1.000000, 0.000000);
		Continuous = float2(1.528665, 0.000000);
	}
	else if(Mirrored == 1)
	{
		Arc = float2(0.824462, 0.000000);
		Continuous = float2(1.088493, 0.000000);
	}
	else if(Mirrored == 2)
	{
		Arc = float2(0.652020, 0.046206);
		Continuous = float2(0.868407, 0.000000);
	}
	else if(Mirrored == 3)
	{
		Arc = float2(0.500000, 0.133975);
		Continuous = float2(0.631494, 0.074911);
	}
	else
	{
		Arc = float2(0.347980, 0.221744);
		Continuous = float2(0.372824, 0.169060);
	}
	const float2 Point = mix(Arc, Continuous, S);
	return Index > 4 ? Point.yx : Point;
}

// 苹果连续曲率：三段首尾相连的三次贝塞尔（T 三等分），同时给出对 T 的导数（牛顿要用）。
// 强度只在「三段圆弧」与实测曲线之间逐点插值，两个轴共用同一个标量：分轴各算一个系数
// 会把端帽在短轴上压扁、长轴上拉长（1.53:1 的橄榄头），端头外凸就是这么来的。
// 结果转回调用方坐标（圆弧中心为原点、从 (1,0) 到 (0,1)）：x = 1 - y_apple、y = 1 - x_apple。
float4 AppleCorner(float T, float E, float S)
{
	const int Segment = T < 0.3333333 ? 0 : (T < 0.6666667 ? 1 : 2);
	const float U = clamp(T * 3.0 - float(Segment), 0.0, 1.0);
	const float2 P0 = AppleCornerControlPoint(Segment * 3 + 0, S);
	const float2 P1 = AppleCornerControlPoint(Segment * 3 + 1, S);
	const float2 P2 = AppleCornerControlPoint(Segment * 3 + 2, S);
	const float2 P3 = AppleCornerControlPoint(Segment * 3 + 3, S);
	const float V = 1.0 - U;
	const float2 Point = V * V * V * P0 + 3.0 * V * V * U * P1 + 3.0 * V * U * U * P2 + U * U * U * P3;
	const float2 Derivative = 3.0 * (V * V * (P1 - P0) + 2.0 * V * U * (P2 - P1) + U * U * (P3 - P2)) * 3.0;
	return float4(1.0 - Point.y, 1.0 - Point.x, -Derivative.y, -Derivative.x) * E;
}

float AppleCornerDistance(float2 P, float E, float S)
{
	float Best = 1e9;
	float BestT = 0.5;
	for(int i = 0; i <= 7; i++)
	{
		const float T = float(i) / 7.0;
		const float Dist = length(AppleCorner(T, E, S).xy - P);
		if(Dist < Best)
		{
			Best = Dist;
			BestT = T;
		}
	}
	float T = BestT;
	for(int i = 0; i < 5; i++)
	{
		const float4 Node = AppleCorner(T, E, S);
		T = clamp(T - dot(Node.xy - P, Node.zw) / max(dot(Node.zw, Node.zw), 0.000001), 0.0, 1.0);
	}
	const float2 Q = AppleCorner(T, E, S).xy;
	const float Dist = length(Q - P);
	// 内外判定用半径比较：角盒外扩后会包含直边内侧的点，点积会误判。
	return length(P) > length(Q) ? Dist : -Dist;
}

// 丝滑胶囊（苹果那种连续曲率端头）：端帽仍是精确正圆，只把直边靠近端帽的一段按回旋线
// 把曲率从 0 升到 1/R。曲率单调上升、边界单调内收，所以横条会提前微微弯向端帽，
// 接缝处没有曲率突变，也不会出现「鼓一下再退回来」的起伏。
float SilkyCapsuleSdf(float2 Point, float2 HalfSize, float Radius)
{
	const float Drop = 0.04894348;   // 1 - cos(18°)
	const float Span = 0.32669;      // 肩部在长轴方向占多少倍半径
	const float Power = 2.16882;     // 让末端曲率正好等于 1/R 的幂次
	const bool Horizontal = HalfSize.x >= HalfSize.y;
	const float LongHalf = Horizontal ? HalfSize.x : HalfSize.y;
	const float Along = abs(Horizontal ? Point.x : Point.y);
	const float Across = abs(Horizontal ? Point.y : Point.x);
	const float R = Radius;
	const float Junction = LongHalf - R * (1.0 - 0.30901699);   // 1 - sin(18°)
	if(Along >= Junction)
		return length(float2(Along - (LongHalf - R), Across)) - R;
	const float Start = Junction - R * Span;
	if(Along <= Start)
		return Across - R;
	const float U = (Along - Start) / (R * Span);
	const float Edge = R * (1.0 - Drop * pow(U, Power));
	const float Slope = Drop * Power * pow(U, Power - 1.0) / Span;
	return (Across - Edge) / sqrt(1.0 + Slope * Slope);
}

// 苹果连续胶囊：端帽永远是半径 = 短边一半的正圆（半径不缩、端帽不拉长），多出来的
// 长度全部体现在「直边提前起弯」的肩部。肩部从直边距切点 λ = 0.4154 R 处起弯，到端帽
// 34.24° 处接上，两端 G1；三次贝塞尔手柄 0.2591 R（直边侧）/ 0.3102 R（端帽侧）。
// 这组常数是对原生 iOS 胶囊做亚像素拟合的结果（残差 < 0.5 px），相对正圆胶囊的最大
// 内收 0.021 R，向外越界 ≈ 0。直边不够长时 λ 与 φ 一起等比收窄，方盒退化成正圆。
float AppleCapsuleSdf(float2 Point, float2 HalfSize, float Radius, float Strength)
{
	const float Shoulder = 0.4154;
	const float Phi0 = 0.5976;
	const float HandleEdge = 0.2591;
	const float HandleCap = 0.3102;
	const bool Horizontal = HalfSize.x >= HalfSize.y;
	const float LongHalf = Horizontal ? HalfSize.x : HalfSize.y;
	const float Along = abs(Horizontal ? Point.x : Point.y);
	const float Across = abs(Horizontal ? Point.y : Point.x);
	const float R = Radius;
	const float Center = LongHalf - R;
	// 强度按可用直边夹住：肩部再长也不能让两端的曲线连起来。
	float A = clamp(Strength, 0.0, 1.0);
	A = min(A, max(Center, 0.0) / max(Shoulder * R, 0.0001));
	if(A <= 0.001)
		return length(float2(max(Along - Center, 0.0), Across)) - R;
	const float Lambda = Shoulder * A * R;
	const float Phi = Phi0 * A;
	const float CapX = Center + R * sin(Phi);
	const float CapY = R * cos(Phi);
	const float2 P0 = float2(Center - Lambda, R);
	const float2 P1 = float2(P0.x + HandleEdge * A * R, R);
	const float2 P3 = float2(CapX, CapY);
	const float2 P2 = P3 - float2(cos(Phi), -sin(Phi)) * (HandleCap * A * R);
	if(Along >= CapX)
		return length(float2(Along - Center, Across)) - R;
	if(Along <= P0.x)
		return Across - R;
	// 高度场：曲线沿长轴单调，先反解参数，再按切线斜率把竖向差换成垂直距离。
	float U = clamp((Along - P0.x) / max(P3.x - P0.x, 0.0001), 0.0, 1.0);
	for(int i = 0; i < 3; i++)
	{
		const float V = 1.0 - U;
		const float X = V * V * V * P0.x + 3.0 * V * V * U * P1.x + 3.0 * V * U * U * P2.x + U * U * U * P3.x;
		const float DX = 3.0 * (V * V * (P1.x - P0.x) + 2.0 * V * U * (P2.x - P1.x) + U * U * (P3.x - P2.x));
		U = clamp(U - (X - Along) / (abs(DX) > 0.0001 ? DX : 0.0001), 0.0, 1.0);
	}
	const float V = 1.0 - U;
	const float2 Q = V * V * V * P0 + 3.0 * V * V * U * P1 + 3.0 * V * U * U * P2 + U * U * U * P3;
	const float2 D = 3.0 * (V * V * (P1 - P0) + 2.0 * V * U * (P2 - P1) + U * U * (P3 - P2));
	const float Slope = D.y / (abs(D.x) > 0.0001 ? D.x : 0.0001);
	return (Across - Q.y) / sqrt(1.0 + Slope * Slope);
}

float RoundedRectDistance(float2 Point, float2 HalfSize, float Radius, float Smoothing, float CurveType, float SeamAmount, float CapsuleStrength)
{
	const float2 Shape = RoundedCornerShape(HalfSize, Radius, Smoothing, CurveType, SeamAmount, CapsuleStrength);
	const float EffectiveRadius = Shape.x;
	const float Amount = Shape.y;
	const float2 DistanceToInner = abs(Point) - HalfSize + EffectiveRadius;
	const float2 Corner = max(DistanceToInner, float2(0.0));
	const float Flat = min(max(DistanceToInner.x, DistanceToInner.y), 0.0);
	// 胶囊端头分两套，都要求「真的有一段直边」，正圆（滑块圆点、单选按钮）不参与：
	// 丝滑档只改直边（端帽仍是正圆 + 回旋线肩部），苹果档整块端头单独构造。
	const float MinHalf = min(HalfSize.x, HalfSize.y);
	const bool SeamCapsule = SeamAmount > 0.001 && EffectiveRadius >= MinHalf * 0.9 && max(HalfSize.x, HalfSize.y) > MinHalf * 1.2;
	if(SeamCapsule)
	{
		if(SeamAmount > 0.9)
			return AppleCapsuleSdf(Point, HalfSize, EffectiveRadius, clamp(CapsuleStrength, 0.0, 1.0));
		return SilkyCapsuleSdf(Point, HalfSize, EffectiveRadius);
	}
	// 曲线档位：1 = 超椭圆（p 范数），2 = 五次贝塞尔，3 = 圆锥贝塞尔，4 = 苹果三段式。
	const int Type = int(CurveType + 0.5);
	// 苹果连续圆角的曲线会沿两条直边各外扩 Ext，所以角区判定也要跟着外扩，
	// 否则那一段会被当成直边，曲线在直边上被直接切断。
	// 注意必须同时要求「至少有一个分量在角盒内」：两个分量都为负说明在直边内侧，
	// 那里最近的边界是直边本身，交给下面的早退分支；否则会拿角点做符号参照，
	// 把一块矩形内部误判成外部，四角出现方块。
	// 外扩量已由 RoundedCornerShape 按短边夹住（足迹 ≤ 短边半高），所以不会撞到中线。
	const float AppleExt = Type == 4 ? EffectiveRadius * 0.528665 * Amount : 0.0;
	if(Type == 4 && Amount > 0.001 && DistanceToInner.x > -AppleExt && DistanceToInner.y > -AppleExt &&
		(DistanceToInner.x > 0.0 || DistanceToInner.y > 0.0))
		return AppleCornerDistance(DistanceToInner, EffectiveRadius, Amount);
	// 只有两个分量都为正才是圆角区；边上和内部直接用圆的距离。
	if(Amount <= 0.001 || Corner.x <= 0.0 || Corner.y <= 0.0)
		return length(Corner) + Flat - EffectiveRadius;
	if(Type == 2)
		return QuinticCornerDistance(Corner, EffectiveRadius, Amount);
	if(Type == 3)
		return ConicCornerDistance(Corner, EffectiveRadius, mix(0.70710678, 1.2, Amount));
	const float Exponent = mix(2.0, 4.0, Amount);
	const float PowX = pow(Corner.x, Exponent);
	const float PowY = pow(Corner.y, Exponent);
	const float Sum = max(PowX + PowY, 0.0000001);
	// 角区里 Flat 恒为 0，形状值就是 p 范数减半径。
	const float Norm = pow(Sum, 1.0 / Exponent);
	const float ShapeValue = Norm - EffectiveRadius;
	// p 范数的梯度不是单位长度，要把「整份形状值」除以梯度模长才换成近似距离。
	const float Scale = pow(Sum, 1.0 / Exponent - 1.0);
	const float GradientX = PowX / max(Corner.x, 0.0000001) * Scale;
	const float GradientY = PowY / max(Corner.y, 0.0000001) * Scale;
	const float GradientLength = max(length(float2(GradientX, GradientY)), 0.0001);
	return ShapeValue / GradientLength;
}
float RoundedRectCornerRadius(float2 Point, float4 CornerRadii)
{
	if(Point.y < 0.0)
		return Point.x < 0.0 ? CornerRadii.x : CornerRadii.y;
	return Point.x < 0.0 ? CornerRadii.w : CornerRadii.z;
}

float RoundedRectCoverage(float DistanceValue, float PixelSize)
{
	// 像素足迹是方形：沿距离场法线的投影宽度是 |dfdx| + |dfdy|。
	// 欧氏长度只有它的 1/√2（45° 斜边少约 29.3%），圆弧斜段因此发硬、发锯齿。
	const float Feather = max(PixelSize, abs(dfdx(DistanceValue)) + abs(dfdy(DistanceValue)));
	return 1.0 - smoothstep(-Feather * 0.5, Feather * 0.5, DistanceValue);
}

// 渐变语义与 CPU 端 SQmColorGradient::Position/Sample 保持一致。
float RoundedRectGradientAmount(float2 UV, float4 Params0, float4 Params1)
{
	const float2 Offset = UV - Params0.yz;
	const float Along = dot(Offset, Params1.xy);
	const float Across = dot(Offset, float2(-Params1.y, Params1.x));
	const float Extent = abs(Params1.x) + abs(Params1.y);
	const float Range = max(Params0.w, 0.0001);
	float Amount = 0.0;
	const int Type = int(Params0.x + 0.5);
	if(Type == 0)
		Amount = 0.5 + Along / max(Range * Extent, 0.0001);
	else if(Type == 1)
		Amount = length(Offset) * 2.0 / Range;
	else if(Type == 2)
	{
		if(length(Offset) > 0.00001)
		{
			Amount = atan2(Across, Along) / (2.0 * 3.14159265359);
			Amount -= floor(Amount);
			Amount /= Range;
		}
	}
	else if(Type == 3)
		Amount = abs(Along) * 2.0 / max(Range * Extent, 0.0001);
	else
		Amount = (abs(Along) + abs(Across)) * 2.0 / Range;
	Amount = clamp(Amount, 0.0, 1.0);
	return Params1.z > 0.5 ? 1.0 - Amount : Amount;
}

float4 RoundedRectGradientColor(float2 UV, float4 SolidColor, constant float4 *Params)
{
	if(Params[14].x < 0.5)
		return SolidColor;
	const int Count = clamp(int(Params[13].w + 0.5), 1, 7);
	if(Count <= 1)
		return Params[5];
	const float Amount = RoundedRectGradientAmount(UV, Params[12], Params[13]);
	const float Scaled = Amount * float(Count - 1);
	const int Index = min(int(floor(Scaled)), Count - 2);
	const float T = Scaled - float(Index);
	return mix(Params[5 + Index], Params[5 + Index + 1], T);
}

struct SMetalRoundedRectOut
{
	float4 m_Position [[position]];
	float2 m_TexCoord;
	uint m_Base [[flat]];
};

vertex SMetalRoundedRectOut qmclient_rounded_rect_sdf_vertex(constant float4 *Batch [[buffer(0)]], constant float4x4 &Mvp [[buffer(1)]], uint VertexId [[vertex_id]], uint InstanceId [[instance_id]])
{
	const uint Base = InstanceId * 18;
	const float2 TopLeft = Batch[Base].xy;
	const float2 BottomRight = Batch[Base + 17].zw;
	const bool Right = VertexId == 1 || VertexId == 2;
	const bool Bottom = VertexId >= 2;
	const float2 Position = float2(Right ? BottomRight.x : TopLeft.x, Bottom ? BottomRight.y : TopLeft.y);
	SMetalRoundedRectOut Out;
	Out.m_Position = Mvp * float4(Position, 0.0f, 1.0f);
	Out.m_TexCoord = float2(Right ? 1.0f : 0.0f, Bottom ? 1.0f : 0.0f);
	Out.m_Base = Base;
	return Out;
}

struct SMetalRoundedSurface
{
	float2 m_Point;
	float2 m_InnerHalfSize;
	float m_BorderWidth;
	float m_InnerDistance;
	float m_FillCoverage;
	float m_BorderCoverage;
};

SMetalRoundedSurface RoundedRectSurface(SMetalRoundedRectOut Input, constant float4 *Params, bool Textured)
{
	const float4 Rect = Params[0];
	const float4 CornerRadii = Params[3];
	const float4 RenderParams = Params[4];
	const float CornerSmoothing = clamp(Params[14].w, 0.0, 1.0);
	// 圆角曲线档位：0 = 原圆弧，1 = 超椭圆，2 = 五次贝塞尔，3 = 圆锥贝塞尔。
	// 档位在 Params[17].x、胶囊接缝软化在 Params[17].y；RenderParams.w 仍然是
	// 「边框取渐变」开关，两者不共用分量。
	const float CurveType = Params[17].x;
	const float CornerSeam = clamp(Params[17].y, 0.0, 2.0);
	// 形状外扩：四角形状按基础矩形算完再整体外扩，叠层之间因此保持等距。
	const float ShapeExpand = clamp(Params[16].w, 0.0, 64.0);
	const float2 HalfSize = Rect.zw * 0.5;
	const float2 Point = (Input.m_TexCoord - float2(0.5)) * (Rect.zw + float2(RenderParams.z * 2.0));
	const float BorderWidth = clamp(RenderParams.x, 0.0, min(HalfSize.x, HalfSize.y));
	// 渐变坐标必须和几何回退一致：都以边框内缩后的矩形为 0..1 范围。
	const float2 InnerHalfSize = HalfSize - float2(BorderWidth);
	const float2 BaseHalfSize = max(HalfSize - float2(ShapeExpand), float2(0.5));
	const float Radius = clamp(RoundedRectCornerRadius(Point, CornerRadii), 0.0, min(BaseHalfSize.x, BaseHalfSize.y));
	const float OuterDistance = RoundedRectDistance(Point, BaseHalfSize, Radius, CornerSmoothing, CurveType, CornerSeam, clamp(CornerSeam - 1.0, 0.0, 1.0)) - ShapeExpand;
	const float OuterCoverage = RoundedRectCoverage(OuterDistance, RenderParams.y);
	// 内缘是同一形状向内偏移一个边框宽度：连续曲率下「半径减边框」不是等距内缩。
	const float InnerDistance = OuterDistance + BorderWidth;
	const float InnerCoverage = BorderWidth > 0.0 && min(InnerHalfSize.x, InnerHalfSize.y) > 0.0 ? RoundedRectCoverage(InnerDistance, RenderParams.y) : 0.0;
	const bool BorderOnly = BorderWidth > 0.0 && Params[14].y > 0.5;
	const float FillCoverage = BorderOnly ? 0.0 : (BorderWidth > 0.0 ? InnerCoverage : OuterCoverage);
	const float BorderCoverage = BorderWidth > 0.0 ? max(OuterCoverage - InnerCoverage, 0.0) : 0.0;
	// 贴图按整个外轮廓裁剪，边框覆盖在上面。纯描边实例仍不绘制填充。
	const bool UseTexture = Textured && !BorderOnly && Params[15].x > 0.5;
	return {Point, InnerHalfSize, BorderWidth, InnerDistance, UseTexture ? OuterCoverage : FillCoverage, BorderCoverage};
}

float4 RoundedRectFill(SMetalRoundedSurface Surface, constant float4 *Params)
{
	const float2 Point = Surface.m_Point;
	const float2 InnerHalfSize = Surface.m_InnerHalfSize;
	const float2 GradientExtent = max(InnerHalfSize, float2(0.0));
	const float2 GradientUV = clamp((Point + GradientExtent) / max(GradientExtent * 2.0, float2(0.0001)), float2(0.0), float2(1.0));
	return RoundedRectGradientColor(GradientUV, Params[1], Params);
}

float4 RoundedRectComposite(SMetalRoundedSurface Surface, constant float4 *Params, float4 FillColor)
{
	const float4 Rect = Params[0];
	const float4 BorderColor = Params[2];
	const float4 RenderParams = Params[4];
	const float2 Point = Surface.m_Point;
	const float BorderWidth = Surface.m_BorderWidth;
	const float InnerDistance = Surface.m_InnerDistance;
	const float FillCoverage = Surface.m_FillCoverage;
	float BorderCoverage = Surface.m_BorderCoverage;
	if(BorderWidth <= 0.0)
		return float4(FillColor.rgb, FillColor.a * FillCoverage);
	// GradientParams2.z > 0 时按带宽指数羽化，边框从内缘向外缘淡出成光晕。
	const float BorderFalloff = Params[14].z;
	if(BorderCoverage != 0.0 && BorderFalloff > 0.0)
	{
		const float BandT = clamp(InnerDistance / max(BorderWidth, 0.0001), 0.0, 1.0);
		BorderCoverage *= pow(max(1.0 - BandT, 0.0), BorderFalloff);
	}
	// RenderParams.w 是"边框取渐变"开关（默认 0 保持既有单色边框行为）。
	float4 BorderTint = BorderColor;
	if(BorderCoverage != 0.0 && RenderParams.w > 0.5)
	{
		// 渐变只提供色相，描边强弱仍由调用方给的 BorderColor.a 决定。
		// 角度渐变用相对几何中心的 Point（等比例逻辑单位），避免归一化 UV
		// 把长条卡片的角度压扁成横向色带。
		const float2 PolarUV = float2(Point.x / max(Rect.z, 0.0001) + 0.5, Point.y / max(Rect.z, 0.0001) + 0.5);
		float4 GradientBorder = RoundedRectGradientColor(PolarUV, BorderColor, Params);
		GradientBorder.a = BorderColor.a;
		BorderTint = GradientBorder;
	}
	const float BorderAlpha = BorderTint.a * BorderCoverage;
	const float FillAlpha = FillColor.a * FillCoverage;
	const float OutputAlpha = FillAlpha + BorderAlpha;
	const float3 Premultiplied = FillColor.rgb * FillAlpha + BorderTint.rgb * BorderAlpha;
	return OutputAlpha > 0.0 ? float4(Premultiplied / OutputAlpha, OutputAlpha) : float4(0.0);
}

fragment float4 qmclient_rounded_rect_sdf_fragment(SMetalRoundedRectOut Input [[stage_in]], constant float4 *Batch [[buffer(1)]])
{
	constant float4 *Params = Batch + Input.m_Base;
	const SMetalRoundedSurface Surface = RoundedRectSurface(Input, Params, false);
	if(Surface.m_FillCoverage == 0.0 && Surface.m_BorderCoverage == 0.0)
		discard_fragment();
	const float4 FillColor = Surface.m_FillCoverage != 0.0 ? RoundedRectFill(Surface, Params) : float4(0.0);
	return RoundedRectComposite(Surface, Params, FillColor);
}

fragment float4 qmclient_rounded_rect_texture_fragment(SMetalRoundedRectOut Input [[stage_in]], constant float4 *Batch [[buffer(1)]],
	texture2d<float> Image [[texture(0)]], sampler Sampler [[sampler(0)]])
{
	constant float4 *Params = Batch + Input.m_Base;
	const SMetalRoundedSurface Surface = RoundedRectSurface(Input, Params, true);
	const float4 TexParams0 = Params[15];
	const float4 TexParams1 = Params[16];
	const float2 TexUV = Surface.m_Point * TexParams0.yz + float2(TexParams0.w, TexParams1.x);
	// 覆盖判断会分开相邻片元，先取得纹理和图标边界的屏幕导数。
	const float2 TexDx = dfdx(TexUV);
	const float2 TexDy = dfdy(TexUV);
	const float2 UVWidth = max(abs(TexDx) + abs(TexDy), float2(0.000001));
	if(Surface.m_FillCoverage == 0.0 && Surface.m_BorderCoverage == 0.0)
		discard_fragment();
	float4 FillColor = float4(0.0);
	if(Surface.m_FillCoverage != 0.0)
	{
		if(TexParams0.x <= 0.5 || TexParams0.x > 1.5)
			FillColor = RoundedRectFill(Surface, Params);
		if(TexParams0.x > 0.5)
		{
			float4 TexColor = float4(0.0);
			if(all(TexUV >= float2(0.0)) && all(TexUV <= float2(1.0)))
				TexColor = Image.sample(Sampler, TexUV, gradient2d(TexDx, TexDy));
			if(TexParams0.x > 1.5)
			{
				const float ScreenRange = max(0.5 * dot(float2(TexParams1.z), float2(1.0) / UVWidth), 1.0);
				const float IconCoverage = clamp((TexColor.r - 0.5) * ScreenRange + 0.5, 0.0, 1.0);
				TexColor = float4(FillColor.rgb, FillColor.a * IconCoverage);
			}
			TexColor.a *= clamp(TexParams1.y, 0.0, 1.0);
			FillColor = TexColor;
		}
	}
	return RoundedRectComposite(Surface, Params, FillColor);
}

constant float MEDIA_ISLAND_PI = 3.14159265359;
constant float MEDIA_ISLAND_TAU = 6.28318530718;
constant int MEDIA_ISLAND_MAX_ITEMS = 12;
constant int MEDIA_ISLAND_ITEM_BASE = 8;
constant int MEDIA_ISLAND_ITEM_STRIDE = 3;
constant int MEDIA_ISLAND_BACKDROP_UV = 44;

bool MediaIslandHasCorner(float Flags, int Bit)
{
	return fmod(floor(Flags / float(Bit)), 2.0) > 0.5;
}

float MediaIslandRoundedRectDistance(float2 Point, float4 Rect, float Radius, float Corners, float DisabledRadius)
{
	if(Rect.z <= 0.0 || Rect.w <= 0.0)
		return 1000000.0;
	const float2 HalfSize = Rect.zw * 0.5;
	const float2 Local = Point - (Rect.xy + HalfSize);
	int Corner = 8;
	if(Local.x < 0.0)
		Corner = Local.y < 0.0 ? 1 : 4;
	else if(Local.y < 0.0)
		Corner = 2;
	const float RequestedRadius = MediaIslandHasCorner(Corners, Corner) ? Radius : DisabledRadius;
	const float CornerRadius = clamp(RequestedRadius, 0.0, min(HalfSize.x, HalfSize.y));
	const float2 DistanceToInner = abs(Local) - HalfSize + CornerRadius;
	const float2 Outside = max(DistanceToInner, float2(0.0));
	return length(Outside) + min(max(DistanceToInner.x, DistanceToInner.y), 0.0) - CornerRadius;
}

float MediaIslandBlobExponent(float2 Radii)
{
	const float MaxRadius = max(Radii.x, Radii.y);
	const float RadiusDifference = MaxRadius > 0.0 ? abs(Radii.x - Radii.y) / MaxRadius : 0.0;
	return mix(2.0, 5.0, smoothstep(0.0, 0.1, RadiusDifference));
}

float MediaIslandBlobDistance(float2 Point, float2 Center, float2 Radii)
{
	if(Radii.x <= 0.0 || Radii.y <= 0.0)
		return 1000000.0;
	const float Exponent = MediaIslandBlobExponent(Radii);
	const float2 Normalized = abs((Point - Center) / Radii);
	const float NormalizedDistance = pow(pow(Normalized.x, Exponent) + pow(Normalized.y, Exponent), 1.0 / Exponent);
	return (NormalizedDistance - 1.0) * min(Radii.x, Radii.y);
}

float MediaIslandSmoothUnion(float Left, float Right, float Blend)
{
	if(Blend <= 0.0)
		return min(Left, Right);
	const float H = max(Blend - abs(Left - Right), 0.0) / Blend;
	return min(Left, Right) - H * H * Blend * 0.25;
}

float MediaIslandCoverage(float DistanceValue, float Feather)
{
	Feather = max(Feather, 0.0001);
	const float T = clamp((DistanceValue + Feather) / (Feather * 2.0), 0.0, 1.0);
	return 1.0 - (T * T * (3.0 - 2.0 * T));
}

float MediaIslandArcDistance(float2 Point, float2 Center, float Radius, float HalfThickness, float Progress)
{
	const float2 Relative = Point - Center;
	Progress = clamp(Progress, 0.0, 1.0);
	if(Progress <= 0.0)
		return 1000000.0;
	if(Progress >= 0.9999)
		return abs(length(Relative) - Radius) - HalfThickness;
	float Angle = atan2(Relative.y, Relative.x) + MEDIA_ISLAND_PI * 0.5;
	if(Angle < 0.0)
		Angle += MEDIA_ISLAND_TAU;
	const float EndAngle = Progress * MEDIA_ISLAND_TAU;
	if(Angle <= EndAngle)
		return abs(length(Relative) - Radius) - HalfThickness;
	const float2 StartPoint = Center + float2(0.0, -Radius);
	const float2 EndPoint = Center + float2(sin(EndAngle) * Radius, -cos(EndAngle) * Radius);
	return min(distance(Point, StartPoint), distance(Point, EndPoint)) - HalfThickness;
}

void MediaIslandComposite(thread float3 &PremulColor, thread float &Alpha, float4 Color, float ShapeCoverage)
{
	const float SourceAlpha = clamp(Color.a * ShapeCoverage, 0.0, 1.0);
	PremulColor = Color.rgb * SourceAlpha + PremulColor * (1.0 - SourceAlpha);
	Alpha = SourceAlpha + Alpha * (1.0 - SourceAlpha);
}

fragment float4 qmclient_media_island_sdf_fragment(SMetalVertexOut Input [[stage_in]], texture2d<float> BackdropTexture [[texture(0)]], sampler BackdropSampler [[sampler(0)]], constant float4 *Data [[buffer(1)]])
{
	const float4 OuterRect = Data[0];
	const float4 MainParams = Data[4];
	const float4 Metadata = Data[5];
	const float4 ShadowParams = Data[7];
	const float2 Point = OuterRect.xy + Input.m_TexCoord * OuterRect.zw;
	const float ScreenPixelSize = max(Metadata.w, 0.0001);
	const float Feather = max(ScreenPixelSize * 0.8, max(fwidth(Point.x), fwidth(Point.y)) * 0.9);
	const int ItemCount = clamp(int(Metadata.x + 0.5), 0, MEDIA_ISLAND_MAX_ITEMS);
	const float MainRadius = MainParams.x;
	const float MainDistance = MediaIslandRoundedRectDistance(Point, Data[1], MainRadius, Metadata.y, MainParams.y);
	float SatelliteDistance = 1000000.0;
	float ShapeDistance = MainDistance;
	for(int i = 0; i < ItemCount; ++i)
	{
		const float4 ItemShape = Data[MEDIA_ISLAND_ITEM_BASE + i * MEDIA_ISLAND_ITEM_STRIDE];
		const float4 ItemParams = Data[MEDIA_ISLAND_ITEM_BASE + i * MEDIA_ISLAND_ITEM_STRIDE + 1];
		const float ItemDistance = MediaIslandBlobDistance(Point, ItemShape.xy, ItemShape.zw);
		SatelliteDistance = i == 0 ? ItemDistance : MediaIslandSmoothUnion(SatelliteDistance, ItemDistance, MainRadius * 0.28);
		if(ItemParams.x > 0.0)
			ShapeDistance = min(ShapeDistance, MediaIslandSmoothUnion(MainDistance, ItemDistance, ItemParams.x));
	}
	ShapeDistance = min(ShapeDistance, SatelliteDistance);

	const float4 CapsuleRect = Data[2];
	const float4 CapsuleParams = Data[6];
	if(Metadata.z > 0.5 && CapsuleRect.z > 0.0 && CapsuleRect.w > 0.0)
	{
		const float CapsuleDistance = MediaIslandRoundedRectDistance(Point, CapsuleRect, CapsuleParams.x, 15.0, 0.0);
		ShapeDistance = min(ShapeDistance, CapsuleDistance);
		if(CapsuleParams.y > 0.0)
			ShapeDistance = min(ShapeDistance, MediaIslandSmoothUnion(MainDistance, CapsuleDistance, CapsuleParams.y));
	}

	const float4 Card = Data[45];
	if(Card.z > 0.0 && Card.w > 0.0)
	{
		const float2 Params = Data[46].xy;
		const float CardDistance = MediaIslandRoundedRectDistance(Point, Card, Params.x, 15.0, 0.0);
		ShapeDistance = min(ShapeDistance, MediaIslandSmoothUnion(MainDistance, CardDistance, Params.y));
	}

	float3 PremulColor = float3(0.0);
	float Alpha = 0.0;
	const float ShadowSize = max(ShadowParams.x, 0.0);
	if(ShadowSize > 0.0 && ShadowParams.y > 0.0)
	{
		const float OutsideMask = smoothstep(-Feather, Feather, ShapeDistance);
		const float ShadowFalloff = 1.0 - smoothstep(0.0, ShadowSize, max(ShapeDistance, 0.0));
		MediaIslandComposite(PremulColor, Alpha, float4(0.0, 0.0, 0.0, ShadowParams.y), OutsideMask * ShadowFalloff);
	}
	const float ShapeCoverage = MediaIslandCoverage(ShapeDistance, Feather);
	const float4 Background = Data[3];
	const float4 BackdropUv = Data[MEDIA_ISLAND_BACKDROP_UV];
	if(abs(BackdropUv.z) > 0.000001 && abs(BackdropUv.w) > 0.000001)
	{
		const float3 Backdrop = BackdropTexture.sample(BackdropSampler, BackdropUv.xy + Input.m_TexCoord * BackdropUv.zw).rgb;
		MediaIslandComposite(PremulColor, Alpha, float4(mix(Backdrop, Background.rgb, clamp(Background.a, 0.0, 1.0)), 1.0), ShapeCoverage);
	}
	else
		MediaIslandComposite(PremulColor, Alpha, Background, ShapeCoverage);
	// 从主岛上方顺时针着色。用液态融合后的距离裁边，倒计时环仍在最上层。
	float4 Glow = Data[47];
	if(Glow.y > 0.0 && ShapeDistance > -Glow.z - Feather && ShapeDistance < Glow.w + Feather)
	{
		float4 MainRect = Data[1];
		float2 Local = (Point - MainRect.xy) / max(MainRect.zw, float2(0.0001)) - float2(0.5);
		float Angle = dot(Local, Local) > 0.000001 ? atan2(Local.y, Local.x) / MEDIA_ISLAND_TAU : 0.0;
		float Stop = fract(Angle + 0.25 - Glow.x) * 4.0;
		int Index = min(int(Stop), 3);
		float3 Start = Data[48 + Index].rgb;
		float3 End = Data[48 + (Index + 1) % 4].rgb;
		float3 Tint = mix(Start, End, smoothstep(0.0, 1.0, fract(Stop)));
		float Rim = MediaIslandCoverage(abs(ShapeDistance) - Glow.z * 0.5, Feather);
		float Halo = 1.0 - smoothstep(0.0, Glow.w, max(ShapeDistance, 0.0));
		float Outside = smoothstep(-Feather, Feather, ShapeDistance);
		MediaIslandComposite(PremulColor, Alpha, float4(Tint, Glow.y), Rim + (1.0 - Rim) * Outside * Halo * Halo * 0.36);
	}
	for(int i = 0; i < ItemCount; ++i)
	{
		const float4 ItemShape = Data[MEDIA_ISLAND_ITEM_BASE + i * MEDIA_ISLAND_ITEM_STRIDE];
		const float4 ItemParams = Data[MEDIA_ISLAND_ITEM_BASE + i * MEDIA_ISLAND_ITEM_STRIDE + 1];
		if(ItemParams.y > 0.001)
		{
			const float RingRadius = MainParams.z * ItemParams.z;
			const float RingThickness = MainParams.w * ItemParams.z;
			const float2 Relative = Point - ItemShape.xy;
			if(abs(Relative.x) <= RingRadius + RingThickness + Feather && abs(Relative.y) <= RingRadius + RingThickness + Feather)
			{
				const float TrackDistance = abs(length(Relative) - RingRadius) - RingThickness * 0.5;
				float4 ItemColor = Data[MEDIA_ISLAND_ITEM_BASE + i * MEDIA_ISLAND_ITEM_STRIDE + 2];
				float4 TrackColor = ItemColor;
				TrackColor.a *= 0.18 * ItemParams.y;
				MediaIslandComposite(PremulColor, Alpha, TrackColor, MediaIslandCoverage(TrackDistance, Feather));
				ItemColor.a *= ItemParams.y;
				MediaIslandComposite(PremulColor, Alpha, ItemColor, MediaIslandCoverage(MediaIslandArcDistance(Point, ItemShape.xy, RingRadius, RingThickness * 0.5, ItemParams.w), Feather));
			}
		}
	}
	const float InvAlpha = Alpha > 0.0001 ? 1.0 / Alpha : 0.0;
	return float4(clamp(PremulColor * InvAlpha, 0.0, 1.0), clamp(Alpha, 0.0, 1.0)) * Input.m_Color;
}

float GaussianBlurWeight(constant SMetalGaussianBlurUniforms &Uniforms, int Offset)
{
	if(Offset < 4)
		return Uniforms.m_Weights0[Offset];
	if(Offset < 8)
		return Uniforms.m_Weights1[Offset - 4];
	return Uniforms.m_Weights2[Offset - 8];
}

// Karis 加权：高亮度样本权重更低，抑制高对比边缘在首级降采样时产生的闪烁。
float KarisWeight(float4 Color)
{
	return 1.0 / (1.0 + dot(Color.rgb, float3(0.2126, 0.7152, 0.0722)));
}

float InterleavedGradientNoise(float2 PixelCoord)
{
	return fract(52.9829189 * fract(dot(PixelCoord, float2(0.06711056, 0.00583715))));
}

float4 DualKawaseUpsample(texture2d<float> Texture, sampler Sampler, float2 SampleCoord, float2 Texel)
{
	const float2 Offset = Texel * 0.5;
	float4 Result = Texture.sample(Sampler, SampleCoord + float2(-2.0 * Offset.x, 0.0));
	Result += Texture.sample(Sampler, SampleCoord + float2(2.0 * Offset.x, 0.0));
	Result += Texture.sample(Sampler, SampleCoord + float2(0.0, -2.0 * Offset.y));
	Result += Texture.sample(Sampler, SampleCoord + float2(0.0, 2.0 * Offset.y));
	Result += Texture.sample(Sampler, SampleCoord + float2(-Offset.x, -Offset.y)) * 2.0;
	Result += Texture.sample(Sampler, SampleCoord + float2(Offset.x, -Offset.y)) * 2.0;
	Result += Texture.sample(Sampler, SampleCoord + float2(-Offset.x, Offset.y)) * 2.0;
	Result += Texture.sample(Sampler, SampleCoord + float2(Offset.x, Offset.y)) * 2.0;
	return Result / 12.0;
}

fragment float4 qmclient_gaussian_blur_fragment(SMetalVertexOut Input [[stage_in]], texture2d<float> Texture [[texture(0)]], sampler Sampler [[sampler(0)]], constant SMetalGaussianBlurUniforms &Uniforms [[buffer(1)]])
{
	const int Mode = int(Uniforms.m_TexelOffsetRadius.w);
	const int Pass = int(Uniforms.m_Weights2.w);
	const float2 Texel = Uniforms.m_TexelOffsetRadius.xy;
	if(Mode == 1)
	{
		const float Step = Pass == 0 ? 1.5 : 2.5;
		const float2 Offset = Texel * Step;
		return (Texture.sample(Sampler, Input.m_TexCoord + float2(Offset.x, Offset.y)) +
			Texture.sample(Sampler, Input.m_TexCoord + float2(-Offset.x, Offset.y)) +
			Texture.sample(Sampler, Input.m_TexCoord + float2(Offset.x, -Offset.y)) +
			Texture.sample(Sampler, Input.m_TexCoord - Offset)) * 0.25;
	}
	if(Mode == 2 || Mode == 3)
	{
		if(Pass == 0 || Pass == 4)
		{
			const float2 Offset = Texel * 0.5;
			const float4 Center = Texture.sample(Sampler, Input.m_TexCoord);
			const float4 Corner0 = Texture.sample(Sampler, Input.m_TexCoord + float2(-Offset.x, -Offset.y));
			const float4 Corner1 = Texture.sample(Sampler, Input.m_TexCoord + float2(Offset.x, -Offset.y));
			const float4 Corner2 = Texture.sample(Sampler, Input.m_TexCoord + float2(-Offset.x, Offset.y));
			const float4 Corner3 = Texture.sample(Sampler, Input.m_TexCoord + float2(Offset.x, Offset.y));
			if(Pass == 0)
			{
				// 首级降采样按 Karis 权重加权；后续层（Pass 4）保持等权盒式采样。
				const float WCenter = 4.0 * KarisWeight(Center);
				const float W0 = KarisWeight(Corner0);
				const float W1 = KarisWeight(Corner1);
				const float W2 = KarisWeight(Corner2);
				const float W3 = KarisWeight(Corner3);
				return (Center * WCenter + Corner0 * W0 + Corner1 * W1 + Corner2 * W2 + Corner3 * W3) / (WCenter + W0 + W1 + W2 + W3);
			}
			return (Center * 4.0 + Corner0 + Corner1 + Corner2 + Corner3) / 8.0;
		}
		if(Mode == 3 && Pass == 2)
		{
			const float2 PixelCoord = floor(Input.m_Position.xy);
			const float IgnA = InterleavedGradientNoise(PixelCoord);
			const float IgnB = InterleavedGradientNoise(PixelCoord + float2(17.0, 31.0));
			const float ScatterAngle = IgnA * 6.2831853;
			const float ScatterRadius = (0.25 + 0.75 * IgnB) * 0.35;
			const float2 SampleCoord = clamp(Input.m_TexCoord + float2(cos(ScatterAngle), sin(ScatterAngle)) * (Texel * ScatterRadius),
				Texel * 0.5, float2(1.0) - Texel * 0.5);
			const float4 Result = DualKawaseUpsample(Texture, Sampler, SampleCoord, Texel);
			const float Grain = IgnA + IgnB - 1.0;
			const float Luma = dot(Result.rgb, float3(0.2126, 0.7152, 0.0722));
			const float GrainEnvelope = 0.50 + 0.50 * (1.0 - abs(2.0 * Luma - 1.0));
			const float GrainDelta = Grain * (0.065 * GrainEnvelope);
			return float4(clamp(Result.rgb + float3(GrainDelta), 0.0, 1.0), Result.a);
		}
		return DualKawaseUpsample(Texture, Sampler, Input.m_TexCoord, Texel);
	}
	float4 Result = Texture.sample(Sampler, Input.m_TexCoord) * GaussianBlurWeight(Uniforms, 0);
	const float2 TexelOffset = Uniforms.m_TexelOffsetRadius.xy;
	const int Radius = int(Uniforms.m_TexelOffsetRadius.z);
	for(int Offset = 1; Offset <= 10; ++Offset)
	{
		if(Offset > Radius)
			break;
		const float2 SampleOffset = TexelOffset * float(Offset);
		const float Weight = GaussianBlurWeight(Uniforms, Offset);
		Result += Texture.sample(Sampler, Input.m_TexCoord + SampleOffset) * Weight;
		Result += Texture.sample(Sampler, Input.m_TexCoord - SampleOffset) * Weight;
	}
	return Result;
}

vertex SMetalTex3DVertexOut qmclient_tex_array_vertex(SMetalTex3DVertex Vertex [[stage_in]], constant SMetalUniforms &Uniforms [[buffer(1)]])
{
	SMetalTex3DVertexOut Out;
	Out.m_Position = Uniforms.m_MVP * float4(Vertex.m_Position, 0.0, 1.0);
	Out.m_TexCoord = Vertex.m_TexCoord;
	Out.m_Color = float4(Vertex.m_Color) * Uniforms.m_Color;
	return Out;
}

fragment float4 qmclient_tex_array_fragment(SMetalTex3DVertexOut Input [[stage_in]], texture2d_array<float> Texture [[texture(0)]], sampler Sampler [[sampler(0)]])
{
	return Texture.sample(Sampler, Input.m_TexCoord.xy, uint(Input.m_TexCoord.z)) * Input.m_Color;
}

struct SMetalGlyph
{
	float4 m_Bounds [[attribute(0)]];
	float4 m_Uv [[attribute(1)]];
	float4 m_TopLeft [[attribute(2)]];
	float4 m_TopRight [[attribute(3)]];
	float4 m_BottomRight [[attribute(4)]];
	float4 m_BottomLeft [[attribute(5)]];
};

vertex SMetalVertexOut qmclient_text_stream_vertex(SMetalGlyph Glyph [[stage_in]], constant SMetalTextUniforms &Uniforms [[buffer(1)]], uint VertexId [[vertex_id]])
{
	const bool Right = VertexId == 1 || VertexId == 2;
	const bool Bottom = VertexId >= 2;
	const float2 Position = float2(Right ? Glyph.m_Bounds.z : Glyph.m_Bounds.x, Bottom ? Glyph.m_Bounds.w : Glyph.m_Bounds.y);
	const float4 Color = Bottom ? (Right ? Glyph.m_BottomRight : Glyph.m_BottomLeft) : (Right ? Glyph.m_TopRight : Glyph.m_TopLeft);
	SMetalVertexOut Out;
	Out.m_Position = Uniforms.m_MVP * float4(Position, 0.0f, 1.0f);
	Out.m_TexCoord = float2(Right ? Glyph.m_Uv.z : Glyph.m_Uv.x, Bottom ? Glyph.m_Uv.w : Glyph.m_Uv.y);
	Out.m_Color = Color * Uniforms.m_Color;
	return Out;
}

vertex SMetalVertexOut qmclient_text_grid_vertex(device const uint *Grid [[buffer(0)]], constant SMetalTextUniforms &Uniforms [[buffer(1)]],
	uint VertexId [[vertex_id]], uint InstanceId [[instance_id]])
{
	const uint Width = Grid[0] + 1u;
	const uint Base = 4u + InstanceId * Grid[2];
	const uint X = Base + (VertexId % Width) * 2u;
	const uint Y = Base + (Width + VertexId / Width) * 2u;
	const uint Packed = Grid[Base + 2u * (Width + Grid[1] + 1u) + VertexId];
	const float2 Position = float2(as_type<float>(Grid[X]), as_type<float>(Grid[Y]));
	const float4 Color = float4((uint4(Packed) >> uint4(0u, 8u, 16u, 24u)) & uint4(255u)) / 255.0f;
	SMetalVertexOut Out;
	Out.m_Position = Uniforms.m_MVP * float4(Position, 0.0f, 1.0f);
	Out.m_TexCoord = float2(as_type<float>(Grid[X + 1u]), as_type<float>(Grid[Y + 1u]));
	Out.m_Color = Color * Uniforms.m_Color;
	return Out;
}

fragment float4 qmclient_text_fragment(SMetalVertexOut Input [[stage_in]], texture2d<float> TextTexture [[texture(0)]], texture2d<float> OutlineTexture [[texture(1)]], sampler Sampler [[sampler(0)]], constant SMetalTextUniforms &Uniforms [[buffer(1)]])
{
	const float2 TexCoord = Input.m_TexCoord / Uniforms.m_Params.x;
	const float2 Dx = dfdx(TexCoord);
	const float2 Dy = dfdy(TexCoord);
	const float TextAlpha = Uniforms.m_Color.a != 0.0f ? TextTexture.sample(Sampler, TexCoord).r * Input.m_Color.a : 0.0f;
	if(TextAlpha == 1.0f)
		return float4(Input.m_Color.rgb, TextAlpha);

	const float OutlineAlpha = Uniforms.m_OutlineColor.a != 0.0f ? OutlineTexture.sample(Sampler, TexCoord, gradient2d(Dx, Dy)).r * Uniforms.m_OutlineColor.a : 0.0f;
	const float OutlineBlend = 1.0f - TextAlpha;
	const float Alpha = OutlineAlpha * OutlineBlend + TextAlpha;
	if(!(Alpha > 0.0f))
	{
		if(Uniforms.m_Params.y != 0.0f)
			discard_fragment();
		return float4(0.0f);
	}
	const float3 Premultiplied = Uniforms.m_OutlineColor.rgb * OutlineAlpha * OutlineBlend + Input.m_Color.rgb * TextAlpha;
	return float4(Premultiplied / Alpha, Alpha);
}

struct SMetalTextOutlineOut
{
	float4 m_Position [[position]];
	float2 m_TexCoord;
	float4 m_Color [[flat]];
};

vertex SMetalTextOutlineOut qmclient_text_outline_rings_vertex(SMetalVertex Vertex [[stage_in]], constant float4 *Layers [[buffer(1)]], uint InstanceId [[instance_id]])
{
	// 低八位始终按真实图层寻址。共享颜色时每四层连续存放四份投影和一份颜色。
	const uint Index = InstanceId & 255u;
	const bool Grouped = (InstanceId & 256u) != 0u;
	const uint Base = Grouped ? (Index >> 2u) * 5u : Index * 2u;
	const float4 Transform = Layers[Base + (Grouped ? (Index & 3u) : 0u)];
	const float2 Position = Vertex.m_Position * Transform.xy + Transform.zw;
	SMetalTextOutlineOut Out;
	Out.m_Position = float4(Position.x, -Position.y, 0.0f, 1.0f);
	Out.m_TexCoord = Vertex.m_TexCoord;
	Out.m_Color = Layers[Base + (Grouped ? 4u : 1u)];
	return Out;
}

fragment float4 qmclient_text_outline_fragment(SMetalTextOutlineOut Input [[stage_in]], texture2d<float> OutlineTexture [[texture(1)]], sampler Sampler [[sampler(0)]], constant float &TextureSize [[buffer(1)]])
{
	const float Alpha = OutlineTexture.sample(Sampler, Input.m_TexCoord / TextureSize).r * Input.m_Color.a;
	if(!(Alpha > 0.0f))
		discard_fragment();
	return float4(Input.m_Color.rgb * Alpha / Alpha, Alpha);
}

struct SMetalTileVertexOut
{
	float4 m_Position [[position]];
	float4 m_TexCoord [[center_no_perspective]];
};

struct SMetalTileBorderVertexOut
{
	float4 m_Position [[position]];
	float4 m_TexCoord [[centroid_no_perspective]];
};

vertex SMetalTileVertexOut qmclient_tile_vertex(SMetalTileVertex Vertex [[stage_in]], constant SMetalTileUniforms &Uniforms [[buffer(1)]])
{
	SMetalTileVertexOut Out;
	const float2 Position = Vertex.m_Position * Uniforms.m_Transform.zw + Uniforms.m_Transform.xy;
	Out.m_Position = Uniforms.m_MVP * float4(Position, 0.0, 1.0);
	float2 TexScale = Uniforms.m_Transform.zw;
	if(Vertex.m_TexCoord.w > 0)
		TexScale = TexScale.yx;
	Out.m_TexCoord = float4(float2(Vertex.m_TexCoord.xy) * TexScale, float(Vertex.m_TexCoord.z), float(Vertex.m_TexCoord.w));
	return Out;
}

vertex SMetalTileBorderVertexOut qmclient_tile_border_vertex(SMetalTileVertex Vertex [[stage_in]], constant SMetalTileUniforms &Uniforms [[buffer(1)]])
{
	SMetalTileBorderVertexOut Out;
	const float2 Position = Vertex.m_Position * Uniforms.m_Transform.zw + Uniforms.m_Transform.xy;
	Out.m_Position = Uniforms.m_MVP * float4(Position, 0.0, 1.0);
	float2 TexScale = Uniforms.m_Transform.zw;
	if(Vertex.m_TexCoord.w > 0)
		TexScale = TexScale.yx;
	Out.m_TexCoord = float4(float2(Vertex.m_TexCoord.xy) * TexScale, float(Vertex.m_TexCoord.z), float(Vertex.m_TexCoord.w));
	return Out;
}

vertex SMetalTileVertexOut qmclient_tile_plain_vertex(SMetalTilePlainVertex Vertex [[stage_in]], constant SMetalTileUniforms &Uniforms [[buffer(1)]])
{
	SMetalTileVertexOut Out;
	const float2 Position = Vertex.m_Position * Uniforms.m_Transform.zw + Uniforms.m_Transform.xy;
	Out.m_Position = Uniforms.m_MVP * float4(Position, 0.0, 1.0);
	Out.m_TexCoord = float4(0.0);
	return Out;
}

fragment float4 qmclient_tile_fragment(SMetalTileVertexOut Input [[stage_in]], constant SMetalTileUniforms &Uniforms [[buffer(1)]])
{
	return Uniforms.m_Color;
}

fragment float4 qmclient_tile_textured_fragment(SMetalTileVertexOut Input [[stage_in]], texture2d_array<float> Texture [[texture(0)]], sampler Sampler [[sampler(0)]], constant SMetalTileUniforms &Uniforms [[buffer(1)]])
{
	return Texture.sample(Sampler, Input.m_TexCoord.xy, uint(Input.m_TexCoord.z)) * Uniforms.m_Color;
}

fragment float4 qmclient_tile_border_textured_fragment(SMetalTileBorderVertexOut Input [[stage_in]], texture2d_array<float> Texture [[texture(0)]], sampler Sampler [[sampler(0)]], constant SMetalTileUniforms &Uniforms [[buffer(1)]])
{
	const float2 TexCoord = fract(Input.m_TexCoord.xy);
	const float2 Dx = dfdx(Input.m_TexCoord.xy);
	const float2 Dy = dfdy(Input.m_TexCoord.xy);
	return Texture.sample(Sampler, TexCoord, uint(Input.m_TexCoord.z), gradient2d(Dx, Dy)) * Uniforms.m_Color;
}

struct SMetalQuadVertexOut
{
	float4 m_Position [[position]];
	float4 m_Color;
	float2 m_TexCoord;
};

SMetalQuadVertexOut QuadVertexImpl(float4 PositionCenter, float4 Color, float2 TexCoord,
	constant SMetalQuadUniforms &Uniforms, device const SMetalQuadInfo *Infos, uint VertexId, bool Grouped)
{
	SMetalQuadVertexOut Out;
	const uint QuadIndex = Grouped ? 0 : (VertexId / 4) - uint(Uniforms.m_QuadOffset);
	const SMetalQuadInfo Info = Infos[QuadIndex];
	float2 Position = PositionCenter.xy;
	const float Rotation = Info.m_OffsetsRotation.z;
	if(Rotation != 0.0)
	{
		const float2 Relative = Position - PositionCenter.zw;
		const float SinRotation = sin(Rotation);
		const float CosRotation = cos(Rotation);
		Position = float2(Relative.x * CosRotation - Relative.y * SinRotation, Relative.x * SinRotation + Relative.y * CosRotation) + PositionCenter.zw;
	}
	Position += Info.m_OffsetsRotation.xy;
	Out.m_Position = Uniforms.m_MVP * float4(Position, 0.0, 1.0);
	Out.m_Color = Color * Info.m_Color;
	Out.m_TexCoord = TexCoord;
	return Out;
}

vertex SMetalQuadVertexOut qmclient_quad_vertex_grouped_stream(SMetalQuadVertex Vertex [[stage_in]],
	constant SMetalQuadUniforms &Uniforms [[buffer(1)]], device const SMetalQuadInfo *Infos [[buffer(2)]], uint VertexId [[vertex_id]])
{
	return QuadVertexImpl(Vertex.m_PositionCenter, Vertex.m_Color, Vertex.m_TexCoord, Uniforms, Infos, VertexId, true);
}

vertex SMetalQuadVertexOut qmclient_quad_vertex_ungrouped_stream(SMetalQuadVertex Vertex [[stage_in]],
	constant SMetalQuadUniforms &Uniforms [[buffer(1)]], device const SMetalQuadInfo *Infos [[buffer(2)]], uint VertexId [[vertex_id]])
{
	return QuadVertexImpl(Vertex.m_PositionCenter, Vertex.m_Color, Vertex.m_TexCoord, Uniforms, Infos, VertexId, false);
}

vertex SMetalQuadVertexOut qmclient_quad_plain_vertex_grouped_stream(SMetalQuadPlainVertex Vertex [[stage_in]],
	constant SMetalQuadUniforms &Uniforms [[buffer(1)]], device const SMetalQuadInfo *Infos [[buffer(2)]], uint VertexId [[vertex_id]])
{
	return QuadVertexImpl(Vertex.m_PositionCenter, Vertex.m_Color, float2(0.0), Uniforms, Infos, VertexId, true);
}

vertex SMetalQuadVertexOut qmclient_quad_plain_vertex_ungrouped_stream(SMetalQuadPlainVertex Vertex [[stage_in]],
	constant SMetalQuadUniforms &Uniforms [[buffer(1)]], device const SMetalQuadInfo *Infos [[buffer(2)]], uint VertexId [[vertex_id]])
{
	return QuadVertexImpl(Vertex.m_PositionCenter, Vertex.m_Color, float2(0.0), Uniforms, Infos, VertexId, false);
}

fragment float4 qmclient_quad_fragment(SMetalQuadVertexOut Input [[stage_in]], constant SMetalQuadUniforms &Uniforms [[buffer(1)]])
{
	// 无贴图纯顶点色 Quad（主题天空渐变等）：写入 8-bit 帧缓冲前叠加 (-0.5,+0.5) LSB 静态 IGN 抖动（仅 RGB，不动 Alpha）。
	float4 Clr = Input.m_Color;
	float Ign = fract(52.9829189 * fract(dot(Input.m_Position.xy, float2(0.06711056, 0.00583715))));
	float Dither = (Ign - 0.5) * (0.99 / 255.0) * Uniforms.m_Dither;
	Clr.rgb = clamp(Clr.rgb + float3(Dither), 0.0, 1.0);
	return Clr;
}

fragment float4 qmclient_quad_textured_fragment(SMetalQuadVertexOut Input [[stage_in]], texture2d<float> Texture [[texture(0)]], sampler Sampler [[sampler(0)]])
{
	return Texture.sample(Sampler, Input.m_TexCoord) * Input.m_Color;
}

vertex SMetalVertexOut qmclient_quad_container_ex_vertex(SMetalVertex Vertex [[stage_in]], constant SMetalQuadContainerUniforms &Uniforms [[buffer(1)]])
{
	SMetalVertexOut Out;
	float2 Position = Vertex.m_Position;
	const float Rotation = Uniforms.m_CenterRotation.z;
	if(Rotation != 0.0)
	{
		const float2 Relative = Position - Uniforms.m_CenterRotation.xy;
		const float SinRotation = sin(Rotation);
		const float CosRotation = cos(Rotation);
		Position = float2(Relative.x * CosRotation - Relative.y * SinRotation, Relative.x * SinRotation + Relative.y * CosRotation) + Uniforms.m_CenterRotation.xy;
	}
	Out.m_Position = Uniforms.m_MVP * float4(Position, 0.0, 1.0);
	Out.m_TexCoord = Vertex.m_TexCoord;
	Out.m_Color = float4(Vertex.m_Color);
	return Out;
}

fragment float4 qmclient_quad_container_ex_fragment(SMetalVertexOut Input [[stage_in]], constant SMetalQuadContainerUniforms &Uniforms [[buffer(1)]])
{
	return Input.m_Color * Uniforms.m_VertexColor;
}

fragment float4 qmclient_quad_container_ex_textured_fragment(SMetalVertexOut Input [[stage_in]], texture2d<float> Texture [[texture(0)]], sampler Sampler [[sampler(0)]], constant SMetalQuadContainerUniforms &Uniforms [[buffer(1)]])
{
	return Texture.sample(Sampler, Input.m_TexCoord) * Input.m_Color * Uniforms.m_VertexColor;
}

struct SMetalLayerOut
{
	float4 m_Position [[position]];
	float2 m_TexCoord;
	float4 m_Color;
	uint m_Slot [[flat]];
};

vertex SMetalLayerOut qmclient_layers_vertex(device const float4 *Stream [[buffer(1)]], uint Vertex [[vertex_id]], uint First [[instance_id]])
{
	device const float4 *Data = Stream + (First >> 11);
	const uint Instance = First & 2047u;
	const bool Compact = Data[1].w < 0;
	const uint Stride = Compact ? 3 : 4;
	const uint Base = Instance * Stride;
	const float4 Projection = Data[Base];
	const float4 Geometry = Data[Base + 1];
	const bool Right = Vertex == 1 || Vertex == 2;
	const bool Bottom = Vertex >= 2;
	SMetalLayerOut Out;
	if(Compact)
	{
		const uint Code = uint(-Geometry.w) - 1;
		Out.m_Slot = Code & 15;
		Out.m_TexCoord = float2(float(uint(Right) ^ ((Code >> 4) & 1)), float(uint(Bottom) ^ ((Code >> 5) & 1)));
	}
	else
	{
		Out.m_Slot = uint(Geometry.w);
		const float4 Uv = Data[Base + 2];
		Out.m_TexCoord = float2(Right ? Uv.z : Uv.x, Bottom ? Uv.w : Uv.y);
	}
	float2 Clip;
	if(Projection.x == 0)
		Clip = float2(Right ? Geometry.x : Projection.z, Bottom ? Geometry.y : Projection.w);
	else
	{
		float2 P = Geometry.xy * float2(Right ? 1.0f : -1.0f, Bottom ? 1.0f : -1.0f);
		if(Geometry.z != 0)
		{
			const float2 Axis = float2(cos(Geometry.z), sin(Geometry.z));
			P = float2(P.x * Axis.x - P.y * Axis.y, P.x * Axis.y + P.y * Axis.x);
		}
		Clip = P * Projection.xy + Projection.zw;
	}
	Out.m_Position = float4(Clip.x, -Clip.y, 0, 1);
	Out.m_Color = Data[Base + Stride - 1];
	return Out;
}

vertex SMetalLayerOut qmclient_grid_vertex(device const float4 *Stream [[buffer(1)]], uint Vertex [[vertex_id]], uint First [[instance_id]])
{
	device const float4 *Data = Stream + (First >> 11);
	const uint Instance = First & 2047u;
	const float4 Header = Data[0];
	const uint N = uint(Header.x);
	const uint Steps = uint(Header.y);
	bool DiscardTransparentTrail = false;
	const int Units = int(Header.z);
	const uint2 Point = uint2(Vertex % (N + 1), Vertex / (N + 1));
	const float2 Uv = float2(Point) / float(N);
	float4 Projection;
	float2 World;
	float4 Color;
	SMetalLayerOut Out;
	if(Units > 0)
	{
		Projection = Data[1];
		const float4 Pose = Data[2 + Instance];
		float2 P = Uv - 0.5f;
		if(Pose.w != 0)
		{
			const float2 Axis = float2(cos(Pose.w), sin(Pose.w));
			P = float2(P.x * Axis.x - P.y * Axis.y, P.x * Axis.y + P.y * Axis.x);
		}
		World = P * Pose.z + Pose.xy;
		const float4 Pair = Data[2 + uint(Units) + Instance / 2];
		const uint2 Packed = uint2((Instance & 1) == 0 ? Pair.xy : Pair.zw);
		Out.m_Slot = Packed.x >> 16;
		Color = float4(uint4((Packed.x >> 8) & 255, Packed.x & 255, Packed.y >> 8, Packed.y & 255));
	}
	else
	{
		const uint Start = uint(abs(Header.w));
		uint Selector;
		if(Steps)
		{
			const uint Base = Start + 4 * (Instance / Steps);
			const float T = float(Steps - Instance % Steps) / float(Steps + 1);
			const float4 Pose = Data[Base];
			const float4 Motion = Data[Base + 1];
			const float4 Params = Data[Base + 3];
			DiscardTransparentTrail = Params.z == 1.0f;
			const float Angle = Motion.z - Motion.w * T;
			const float2 Axis = float2(cos(Angle), sin(Angle));
			const float2 X = Axis * Pose.z;
			const float2 Y = float2(-Axis.y, Axis.x) * Pose.w;
			const float2 Origin = Pose.xy - Motion.xy * T - (X + Y) * 0.5f;
			World = Origin + X * Uv.x + Y * Uv.y;
			Selector = uint(Params.w);
			Color = Data[Base + 2];
			Color.a *= (1.0f - T) * Params.y;
			Color.a *= Params.x;
		}
		else
		{
			const bool InlineTint = Header.w < 0;
			const uint Base = Start + (InlineTint ? 3 : 2) * Instance;
			const float4 Axes = Data[Base];
			const float4 Origin = Data[Base + 1];
			World = Origin.xy + Axes.xy * Uv.x + Axes.zw * Uv.y;
			Selector = uint(Origin.w);
			const uint SampleIndex = Units == -1 ? Point.x : (Units == -2 ? Point.y : Vertex);
			Color = Data[InlineTint ? Base + 2 : 1 + (Selector >> 6) + SampleIndex];
			Color.a *= Origin.z;
		}
		Projection = Data[Start - 1 - ((Selector >> 3) & 7)];
		Out.m_Slot = Selector & 7;
		Color = floor(clamp(Color, 0.0f, 1.0f) * 255.0f + 0.5f);
	}
	const float2 Clip = World * Projection.xy + Projection.zw;
	Out.m_Position = float4(Clip.x, -Clip.y, 0, 1);
	Out.m_TexCoord = Uv;
	Out.m_Color = Color / 255.0f;
	// 同一拖影样本四角透明度一致。只在最终量化为零时整体移出裁剪范围。
	if(DiscardTransparentTrail && Color.a == 0.0f)
		Out.m_Position = float4(2.0f, 0.0f, 0.0f, 1.0f);
	return Out;
}

fragment float4 qmclient_layers_fragment(SMetalLayerOut Input [[stage_in]], sampler Sampler [[sampler(0)]],
	texture2d<float> Tex0 [[texture(0)]], texture2d<float> Tex1 [[texture(1)]], texture2d<float> Tex2 [[texture(2)]],
	texture2d<float> Tex3 [[texture(3)]], texture2d<float> Tex4 [[texture(4)]], texture2d<float> Tex5 [[texture(5)]], texture2d<float> Tex6 [[texture(6)]])
{
	// 纹理切换前计算导数，透明图层按原来的先后顺序混合。
	const float2 Uv = Input.m_TexCoord;
	const float2 Dx = dfdx(Uv);
	const float2 Dy = dfdy(Uv);
	switch(Input.m_Slot)
	{
	case 1: return Tex1.sample(Sampler, Uv, gradient2d(Dx, Dy)) * Input.m_Color;
	case 2: return Tex2.sample(Sampler, Uv, gradient2d(Dx, Dy)) * Input.m_Color;
	case 3: return Tex3.sample(Sampler, Uv, gradient2d(Dx, Dy)) * Input.m_Color;
	case 4: return Tex4.sample(Sampler, Uv, gradient2d(Dx, Dy)) * Input.m_Color;
	case 5: return Tex5.sample(Sampler, Uv, gradient2d(Dx, Dy)) * Input.m_Color;
	case 6: return Tex6.sample(Sampler, Uv, gradient2d(Dx, Dy)) * Input.m_Color;
	default: return Tex0.sample(Sampler, Uv, gradient2d(Dx, Dy)) * Input.m_Color;
	}
}

vertex SMetalVertexOut qmclient_sprite_multiple_vertex_stream(SMetalVertex Vertex [[stage_in]],
	constant SMetalSpriteMultipleUniforms &Uniforms [[buffer(1)]], device const float4 *Instances [[buffer(2)]], uint InstanceId [[instance_id]])
{
	SMetalVertexOut Out;
	const bool Colored = Uniforms.m_Center.w != 0.0f;
	const float4 RenderInfo = Instances[Colored ? 2 * InstanceId : InstanceId];
	float2 Position = Vertex.m_Position;
	const float Rotation = RenderInfo.w;
	if(Rotation != 0.0)
	{
		const float2 Relative = Position - Uniforms.m_Center.xy;
		const float SinRotation = sin(Rotation);
		const float CosRotation = cos(Rotation);
		Position = float2(Relative.x * CosRotation - Relative.y * SinRotation, Relative.x * SinRotation + Relative.y * CosRotation) + Uniforms.m_Center.xy;
	}
	Position *= RenderInfo.z;
	Position += RenderInfo.xy;
	Out.m_Position = Uniforms.m_MVP * float4(Position, 0.0, 1.0);
	Out.m_TexCoord = Vertex.m_TexCoord;
	Out.m_Color = float4(Vertex.m_Color);
	if(Colored)
		Out.m_Color *= Instances[2 * InstanceId + 1];
	return Out;
}

fragment float4 qmclient_sprite_multiple_fragment(SMetalVertexOut Input [[stage_in]], constant SMetalSpriteMultipleUniforms &Uniforms [[buffer(1)]])
{
	return Input.m_Color * Uniforms.m_VertexColor;
}

fragment float4 qmclient_sprite_multiple_textured_fragment(SMetalVertexOut Input [[stage_in]], texture2d<float> Texture [[texture(0)]], sampler Sampler [[sampler(0)]], constant SMetalSpriteMultipleUniforms &Uniforms [[buffer(1)]])
{
	return Texture.sample(Sampler, Input.m_TexCoord) * Input.m_Color * Uniforms.m_VertexColor;
}
