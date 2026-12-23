#version 450
#extension GL_ARB_separate_shader_objects : enable

layout(set = 0, binding = 0) uniform sampler2D gTextureSampler;
layout(push_constant) uniform SGaussianBlurPushConstants
{
	vec2 gTexelOffset;
	int gRadius;
	int gMode;
	float gWeights[11];
	int gPass;
} gBlur;

layout(location = 0) noperspective in vec2 texCoord;
layout(location = 0) out vec4 FragClr;

const int GAUSSIAN_BLUR_MAX_RADIUS = 10;

float InterleavedGradientNoise(vec2 PixelCoord)
{
	return fract(52.9829189 * fract(dot(PixelCoord, vec2(0.06711056, 0.00583715))));
}

vec4 DualKawaseUpsample(vec2 SampleCoord, vec2 Texel)
{
	vec2 Offset = Texel * 0.5;
	vec4 Result = texture(gTextureSampler, SampleCoord + vec2(-2.0 * Offset.x, 0.0));
	Result += texture(gTextureSampler, SampleCoord + vec2(2.0 * Offset.x, 0.0));
	Result += texture(gTextureSampler, SampleCoord + vec2(0.0, -2.0 * Offset.y));
	Result += texture(gTextureSampler, SampleCoord + vec2(0.0, 2.0 * Offset.y));
	Result += texture(gTextureSampler, SampleCoord + vec2(-Offset.x, -Offset.y)) * 2.0;
	Result += texture(gTextureSampler, SampleCoord + vec2(Offset.x, -Offset.y)) * 2.0;
	Result += texture(gTextureSampler, SampleCoord + vec2(-Offset.x, Offset.y)) * 2.0;
	Result += texture(gTextureSampler, SampleCoord + vec2(Offset.x, Offset.y)) * 2.0;
	return Result / 12.0;
}

// 严格两倍放大时，每轴采样中心都在原像素中心两侧的四分之一处。
// 以右下相位为例，原八次线性采样展开后的权重为以下矩阵除以 192。
//   2 17  9 0
//  17 38 34 3
//   9 34 24 1
//   0  3  1 0
// 下面六次双线性采样覆盖同一矩阵，其余相位按轴镜像。固定 LOD，
// 避免相邻片元的不同相位参与隐式导数及各向异性过滤。
vec4 DualKawaseUpsample2x(vec2 Coord, vec2 Texel)
{
	vec2 Phase = vec2(ivec2(gl_FragCoord.xy) & ivec2(1)) * 2.0 - 1.0;
	vec2 Unit = Phase * Texel * (1.0 / 16.0);
	vec4 Result = textureLod(gTextureSampler, Coord + Unit * vec2(-12.0, -6.0), 0.0);
	Result += textureLod(gTextureSampler, Coord + Unit * vec2(2.0, -16.0), 0.0);
	Result += textureLod(gTextureSampler, Coord + Unit * vec2(-10.0, 8.0), 0.0);
	Result *= 3.0;
	Result += textureLod(gTextureSampler, Coord + Unit * vec2(0.0, 18.0), 0.0);
	Result += textureLod(gTextureSampler, Coord + Unit * vec2(15.0, 0.0), 0.0) * 2.0;
	Result += textureLod(gTextureSampler, Coord + Unit * vec2(5.0, 4.0), 0.0) * 6.0;
	return Result / 18.0;
}

// Karis 加权：高亮度样本权重更低，抑制高对比边缘在首级降采样时产生的闪烁。
float KarisWeight(vec4 Color)
{
	return 1.0 / (1.0 + dot(Color.rgb, vec3(0.2126, 0.7152, 0.0722)));
}

void main()
{
	if(gBlur.gMode == 1)
	{
		float Step = gBlur.gPass == 0 ? 1.5 : 2.5;
		vec2 Offset = gBlur.gTexelOffset * Step;
		FragClr = (texture(gTextureSampler, texCoord + vec2(Offset.x, Offset.y)) +
			texture(gTextureSampler, texCoord + vec2(-Offset.x, Offset.y)) +
			texture(gTextureSampler, texCoord + vec2(Offset.x, -Offset.y)) +
			texture(gTextureSampler, texCoord - Offset)) * 0.25;
		return;
	}
	if(gBlur.gMode == 2 && gBlur.gRadius == 0)
	{
		// 对齐的 2×2 块等权混合，恰好等于原降采样的中心和四角加权。
		// 首级降采样需要 Karis 加权，只能逐样本采样；后续层保持单次双线性合并。
		if(gBlur.gPass == 0)
		{
			vec2 Offset = gBlur.gTexelOffset * 0.5;
			vec4 Center = textureLod(gTextureSampler, texCoord, 0.0);
			vec4 Corner0 = textureLod(gTextureSampler, texCoord + vec2(-Offset.x, -Offset.y), 0.0);
			vec4 Corner1 = textureLod(gTextureSampler, texCoord + vec2(Offset.x, -Offset.y), 0.0);
			vec4 Corner2 = textureLod(gTextureSampler, texCoord + vec2(-Offset.x, Offset.y), 0.0);
			vec4 Corner3 = textureLod(gTextureSampler, texCoord + vec2(Offset.x, Offset.y), 0.0);
			float WCenter = 4.0 * KarisWeight(Center);
			float W0 = KarisWeight(Corner0);
			float W1 = KarisWeight(Corner1);
			float W2 = KarisWeight(Corner2);
			float W3 = KarisWeight(Corner3);
			FragClr = (Center * WCenter + Corner0 * W0 + Corner1 * W1 + Corner2 * W2 + Corner3 * W3) / (WCenter + W0 + W1 + W2 + W3);
		}
		else if(gBlur.gPass == 4)
		{
			FragClr = textureLod(gTextureSampler, texCoord, 0.0);
		}
		else
		{
			FragClr = DualKawaseUpsample2x(texCoord, gBlur.gTexelOffset);
		}
		return;
	}
	if(gBlur.gMode == 2 || gBlur.gMode == 3)
	{
		if(gBlur.gPass == 0 || gBlur.gPass == 4)
		{
			vec2 Offset = gBlur.gTexelOffset * 0.5;
			vec4 Center = texture(gTextureSampler, texCoord);
			vec4 Corner0 = texture(gTextureSampler, texCoord + vec2(-Offset.x, -Offset.y));
			vec4 Corner1 = texture(gTextureSampler, texCoord + vec2(Offset.x, -Offset.y));
			vec4 Corner2 = texture(gTextureSampler, texCoord + vec2(-Offset.x, Offset.y));
			vec4 Corner3 = texture(gTextureSampler, texCoord + vec2(Offset.x, Offset.y));
			if(gBlur.gPass == 0)
			{
				// 首级降采样按 Karis 权重加权；后续层（gBlur.gPass == 4）保持等权盒式采样。
				float WCenter = 4.0 * KarisWeight(Center);
				float W0 = KarisWeight(Corner0);
				float W1 = KarisWeight(Corner1);
				float W2 = KarisWeight(Corner2);
				float W3 = KarisWeight(Corner3);
				FragClr = (Center * WCenter + Corner0 * W0 + Corner1 * W1 + Corner2 * W2 + Corner3 * W3) / (WCenter + W0 + W1 + W2 + W3);
			}
			else
			{
				FragClr = (Center * 4.0 + Corner0 + Corner1 + Corner2 + Corner3) / 8.0;
			}
		}
		else
		{
			vec2 Texel = gBlur.gTexelOffset;
			if(gBlur.gMode == 3 && gBlur.gPass == 2)
			{
				vec2 PixelCoord = floor(gl_FragCoord.xy);
				float IgnA = InterleavedGradientNoise(PixelCoord);
				float IgnB = InterleavedGradientNoise(PixelCoord + vec2(17.0, 31.0));
				float ScatterAngle = IgnA * 6.2831853;
				float ScatterRadius = (0.25 + 0.75 * IgnB) * 0.35;
				vec2 SampleCoord = clamp(texCoord + vec2(cos(ScatterAngle), sin(ScatterAngle)) * (Texel * ScatterRadius),
					Texel * 0.5, vec2(1.0) - Texel * 0.5);
				vec4 Result = DualKawaseUpsample(SampleCoord, Texel);
				float Grain = IgnA + IgnB - 1.0;
				float Luma = dot(Result.rgb, vec3(0.2126, 0.7152, 0.0722));
				float GrainEnvelope = 0.50 + 0.50 * (1.0 - abs(2.0 * Luma - 1.0));
				float GrainDelta = Grain * (0.065 * GrainEnvelope);
				FragClr = vec4(clamp(Result.rgb + vec3(GrainDelta), 0.0, 1.0), Result.a);
				return;
			}
			FragClr = DualKawaseUpsample(texCoord, Texel);
		}
		return;
	}
	vec4 Result = texture(gTextureSampler, texCoord) * gBlur.gWeights[0];
	for(int Offset = 1; Offset <= GAUSSIAN_BLUR_MAX_RADIUS; ++Offset)
	{
		if(Offset > gBlur.gRadius)
			break;
		vec2 SampleOffset = gBlur.gTexelOffset * float(Offset);
		Result += texture(gTextureSampler, texCoord + SampleOffset) * gBlur.gWeights[Offset];
		Result += texture(gTextureSampler, texCoord - SampleOffset) * gBlur.gWeights[Offset];
	}
	FragClr = Result;
}
