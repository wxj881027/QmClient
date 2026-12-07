#version 450
#extension GL_ARB_separate_shader_objects : enable

layout (set = 0, binding = 1) uniform SEntityParams {
	vec4 gEntityParams[15];
} gEntityParamsBO;

layout (location = 0) in vec2 vTexCoord;
layout (location = 1) flat in int vPacked;
layout (location = 2) in vec2 vWorldPos;

layout (location = 0) out vec4 FragClr;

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

float CellDistance(vec2 UV, int Packed, int Boundary)
{
	vec2 Point = (UV - vec2(0.5)) * 32.0;
	float Radius = CornerRadius(Packed, UV);
	vec2 HalfSize = vec2(16.0 - Radius);
	vec2 Q = abs(Point) - HalfSize;
	float Distance = max((Boundary & 1) != 0 ? -Point.x - 16.0 : -32.0, (Boundary & 2) != 0 ? Point.x - 16.0 : -32.0);
	Distance = max(Distance, (Boundary & 4) != 0 ? -Point.y - 16.0 : -32.0);
	Distance = max(Distance, (Boundary & 8) != 0 ? Point.y - 16.0 : -32.0);
	if(Radius > 0.0 && Q.x > 0.0 && Q.y > 0.0)
		Distance = length(Q) - Radius;
	return Distance;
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

	vec2 Scroll = vec2(Time * 0.035, -Time * 0.022);
	float Noise = 0.65 * ValueNoise(Point * 0.031 * Frequency + Scroll);
	Noise += 0.35 * ValueNoise(Point * 0.071 * Frequency - Scroll * 1.7);
	return Noise;
}

vec3 EntityEdgeColor(vec3 Base, vec2 UV, vec2 World, int Packed, float Time)
{
	int Effect = (Packed >> 20) & 3;
	float Distance = CellDistance(UV, Packed, (Packed >> 16) & 15);
	float Depth = max(-Distance, 0.0);
	if(Depth >= 5.0)
		return Base;

	float Along = World.x + World.y;
	float Fade = 1.0 - smoothstep(0.5, 5.0, Depth);
	if(Effect == 1)
	{
		vec3 Rainbow = 0.5 + 0.5 * cos(Along * 0.012 - Time * 0.7 + vec3(0.0, 2.0944, 4.1888));
		return mix(Base, max(Base, Rainbow), 0.23 * Fade);
	}
	if(Effect == 2)
	{
		float Branch = abs(fract(Along * 0.08333) - 0.5);
		float Crystal = 1.0 - smoothstep(0.05, 0.14, min(Branch, abs(Branch - Depth * 0.14)));
		return mix(Base, max(Base, vec3(0.73, 0.88, 1.0)), (0.12 + 0.24 * Crystal) * Fade);
	}
	float Wave = 0.5 + 0.5 * sin(Along * 0.11 - Time * 1.8 + Depth * 1.3);
	return mix(Base, max(Base, vec3(1.0, 0.69, 0.37)), Wave * Fade * 0.16);
}

void main()
{
	int Packed = vPacked;
	int Category = (Packed >> 4) & 7;
	bool Horizontal = (Packed & 128) != 0;
	bool Wall = Category <= 1 && (Packed & 256) != 0;
	int Variant = (Packed >> 9) & 127;
	vec4 Base;
	if(Wall)
		Base = gEntityParamsBO.gEntityParams[13 + clamp(Category, 0, 1)];
	else if(Category == 7)
		Base = gEntityParamsBO.gEntityParams[9 + clamp(Variant, 0, 3)];
	else
		Base = gEntityParamsBO.gEntityParams[2 + Category];
	float Brightness = Category == 7 ? 1.0 : float(Variant) / 100.0;
	Base.rgb = clamp(Base.rgb * Brightness, vec3(0.0), vec3(1.0));

	if(Wall || Category < CATEGORY_START)
	{
		float Coverage = 1.0;
		if((Packed & 15) != 0)
		{
			float Radius = CornerRadius(Packed, vTexCoord);
			vec2 Arc = abs((vTexCoord - vec2(0.5)) * 32.0) - vec2(16.0 - Radius);
			vec2 ArcPixel = fwidth(vTexCoord) * 32.0;
			if(Radius > 0.0 && Arc.x > 0.0 && Arc.y > 0.0)
			{
				float Feather = max(length(ArcPixel), 0.55);
				Coverage = 1.0 - smoothstep(-Feather * 0.5, Feather * 0.5, length(Arc) - Radius);
			}
		}
		if((Packed & 0x300000) != 0 && Coverage > 0.0)
			Base.rgb = EntityEdgeColor(Base.rgb, vTexCoord, vWorldPos, Packed, gEntityParamsBO.gEntityParams[0].x);
		FragClr = vec4(Base.rgb, Base.a * Coverage);
		return;
	}
	vec2 UV = clamp(vTexCoord, vec2(0.0), vec2(1.0));
	float Distance = CellDistance(UV, Packed, Packed >> 16);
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

	if(gEntityParamsBO.gEntityParams[0].w > 0.5)
	{
		vec2 Tile = vWorldPos / 32.0;
		vec2 UVInTile = fract(Tile);
		vec2 Grid = floor(UVInTile * 8.0);
		vec2 Pixel = fwidth(Tile) * 8.0;
		float Fade = smoothstep(0.25, 0.65, max(Pixel.x, Pixel.y));
		float Highlight = mix(1.0 - mod(Grid.x + Grid.y, 2.0), 0.5, Fade);
		float Dark = float((UVInTile.x < 0.5) != (UVInTile.y < 0.5));
		Dark = mix(Dark, 0.5, smoothstep(0.25, 0.65, max(Pixel.x, Pixel.y) * 0.25));
		vec3 LightColor = mix(Base.rgb, vec3(1.0), 0.12 * Highlight);
		vec3 DarkColor = Base.rgb * mix(0.39, 0.34, Highlight);
		FragClr = vec4(mix(LightColor, DarkColor, Dark), Base.a * Inside);
		return;
	}

	if(Category == CATEGORY_START)
	{
		vec2 ShapeUV = Horizontal ? vec2(UV.y, UV.x) : UV;
		vec2 Grid = min(floor(ShapeUV * 8.0), vec2(7.0));
		float Fade = smoothstep(0.25, 0.65, max(fwidth(ShapeUV.x), fwidth(ShapeUV.y)) * 8.0);
		float Mosaic = mix(mix(0.28, 1.0, mod(Grid.x + Grid.y, 2.0)), 0.64, Fade);
		FragClr = vec4(Base.rgb, Base.a * Mosaic * Inside);
		return;
	}

	if(Category == CATEGORY_FINISH)
	{
		vec2 Grid = floor(vWorldPos / 8.0);
		float Fade = smoothstep(2.0, 5.2, max(fwidth(vWorldPos.x), fwidth(vWorldPos.y)));
		float Mosaic = mix(mix(0.35, 1.0, mod(Grid.x + Grid.y, 2.0)), 0.675, Fade);
		FragClr = vec4(Base.rgb, Base.a * Mosaic * Inside);
		return;
	}

	FragClr = vec4(Base.rgb, Base.a * Inside);
}
