#version 450
#extension GL_ARB_separate_shader_objects : enable

layout (set = 0, binding = 0) uniform SEntityParams {
	vec4 gEntityParams[15];
} gEntityParamsBO;

layout (location = 0) in vec2 vTexCoord;
layout (location = 1) in vec4 vTint;
layout (location = 2) in vec2 vWorldPos;

layout (location = 0) out vec4 FragClr;

const int CATEGORY_DEATH = 0;
const int CATEGORY_FREEZE = 1;
const int CATEGORY_UNFREEZE = 2;
const int CATEGORY_DEEP_FREEZE = 3;
const int CATEGORY_DEEP_UNFREEZE = 4;
const int CATEGORY_START = 5;
const int CATEGORY_FINISH = 6;
const int CATEGORY_DIGIT = 7;

float Hash21(vec2 Point)
{
	vec3 P = fract(vec3(Point.xyx) * vec3(0.1031, 0.1030, 0.0973));
	P += dot(P, P.yzx + 33.33);
	return fract((P.x + P.y) * P.z);
}

float ValueNoise(vec2 Point)
{
	vec2 Cell = floor(Point);
	vec2 Frac = fract(Point);
	Frac = Frac * Frac * (3.0 - 2.0 * Frac);
	float A = Hash21(Cell);
	float B = Hash21(Cell + vec2(1.0, 0.0));
	float C = Hash21(Cell + vec2(0.0, 1.0));
	float D = Hash21(Cell + vec2(1.0, 1.0));
	return mix(mix(A, B, Frac.x), mix(C, D, Frac.x), Frac.y);
}

float CornerRadius(int Packed, vec2 UV)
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

float CellDistance(vec2 UV, int Packed)
{
	vec2 Point = (UV - vec2(0.5)) * 32.0;
	float Radius = CornerRadius(Packed, UV);
	vec2 HalfSize = vec2(16.0 - Radius);
	vec2 Q = abs(Point) - HalfSize;
	return length(max(Q, vec2(0.0))) + min(max(Q.x, Q.y), 0.0) - Radius;
}

float MaterialNoise(int Category, bool Wall, vec2 World, float Time)
{
	vec2 Point = World;
	float Frequency = 1.0;
	if(Wall)
	{
		Frequency = 0.85;
	}
	else if(Category == CATEGORY_DEEP_FREEZE)
	{
		const float C = 0.70710678;
		const float S = 0.70710678;
		Point = vec2(World.x * C - World.y * S, World.x * S + World.y * C);
		Frequency = 1.55;
	}
	else if(Category == CATEGORY_UNFREEZE || Category == CATEGORY_DEEP_UNFREEZE)
	{
		Point = vec2(World.x * 0.45, World.y * 2.4);
		Frequency = 1.1;
	}

	float Noise = 0.0;
	if(!Wall && Category == CATEGORY_DEATH)
	{
		Noise = 0.5 + 0.5 * sin((World.x + World.y) * 0.09 - Time * 0.9);
	}
	else
	{
		vec2 Scroll = vec2(Time * 0.035, -Time * 0.022);
		Noise = 0.65 * ValueNoise(Point * 0.031 * Frequency + Scroll);
		Noise += 0.35 * ValueNoise(Point * 0.071 * Frequency - Scroll * 1.7);
	}
	return Noise;
}

void main()
{
	int Packed = int(vTint.r * 255.0 + 0.5) | (int(vTint.g * 255.0 + 0.5) << 8);
	int Category = (Packed >> 4) & 7;
	bool Horizontal = (Packed & 128) != 0;
	bool Wall = (Packed & 256) != 0;
	bool Reverse = (Packed & 256) != 0 && !Wall;
	int Variant = (Packed >> 9) & 127;
	float Motion = gEntityParamsBO.gEntityParams[0].z;
	float Animation = Motion > 0.5 ? gEntityParamsBO.gEntityParams[0].x : 0.0;
	vec4 Base;
	if(Wall)
		Base = gEntityParamsBO.gEntityParams[13 + clamp(Category, 0, 1)];
	else if(Category == 7)
		Base = gEntityParamsBO.gEntityParams[9 + clamp(Variant, 0, 3)];
	else
		Base = gEntityParamsBO.gEntityParams[2 + Category];
	float Brightness = Category == 7 ? 1.0 : Variant / 100.0;
	Base.rgb = clamp(Base.rgb * Brightness, vec3(0.0), vec3(1.0));

	vec2 UV = clamp(vTexCoord, vec2(0.0), vec2(1.0));
	float Distance = CellDistance(UV, Packed);
	float Feather = max(fwidth(Distance), 0.55);
	float Inside = 1.0 - smoothstep(-Feather * 0.5, Feather * 0.5, Distance);

	if(Inside <= 0.0)
	{
		FragClr = vec4(0.0);
		return;
	}

	if(Category == CATEGORY_DIGIT)
	{
		FragClr = vec4(Base.rgb, Base.a * Inside);
		return;
	}

	if(Category == CATEGORY_START)
	{
		vec2 ShapeUV = Horizontal ? vec2(UV.y, UV.x) : UV;
		float Offset = abs(ShapeUV.x - 0.5);
		float Band = 1.0 - smoothstep(0.16, 0.235, Offset);
		float Core = 1.0 - smoothstep(0.0, 0.032, Offset);
		float Position = fract(ShapeUV.y + (Reverse ? 0.5 : 0.0) - Animation * 1.25);
		float Sweep = exp(-pow((Position - 0.5) * 9.5, 2.0));
		float Shape = Band * (0.68 + 0.32 * Core) + Band * Sweep * 0.38;
		FragClr = vec4(Base.rgb * (1.0 + 0.22 * Core + 0.30 * Sweep), Base.a * Shape * Inside);
		return;
	}

	if(Category == CATEGORY_FINISH)
	{
		vec2 ShapeUV = Horizontal ? vec2(UV.y, UV.x) : UV;
		float Curtain = clamp(1.0 - abs(ShapeUV.x - 0.5) * 1.55, 0.28, 1.0);
		float Position = fract(ShapeUV.y + (Reverse ? 0.5 : 0.0) - Animation / 2.2);
		float Sweep = exp(-pow((Position - 0.5) * 7.5, 2.0));
		FragClr = vec4(Base.rgb * (0.88 + 0.24 * Curtain + 0.34 * Sweep), Base.a * Curtain * Inside);
		return;
	}

	float GradientStrength = clamp(gEntityParamsBO.gEntityParams[1].x, 0.0, 1.0);
	float Gradient = 1.0 + GradientStrength * 0.10 * sin((vWorldPos.x + vWorldPos.y) * 0.045 + Animation * 0.18);
	float Footprint = max(fwidth(vWorldPos.x), fwidth(vWorldPos.y));
	float NoiseFade = 1.0 - smoothstep(0.85, 1.9, Footprint);
	float NoiseAmount = clamp(gEntityParamsBO.gEntityParams[0].w, 0.0, 1.0) * NoiseFade;
	float Noise = (MaterialNoise(Category, Wall, vWorldPos, Animation) - 0.5) * NoiseAmount;
	float Glow = exp(min(Distance, 0.0) / 8.0);
	float Body = clamp(0.86 + 0.26 * Glow, 0.0, 1.15);
	vec3 Color = clamp(Base.rgb * Gradient * (1.0 + 0.18 * Glow + 0.22 * Noise), vec3(0.0), vec3(1.0));
	float Alpha = clamp(Base.a * Body * (1.0 + 0.35 * Noise), 0.0, 1.0);
	FragClr = vec4(Color, Alpha * Inside);
}
