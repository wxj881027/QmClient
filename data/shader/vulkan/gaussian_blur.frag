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
	if(gBlur.gMode == 2 || gBlur.gMode == 3)
	{
		if(gBlur.gPass == 0)
		{
			vec2 Offset = gBlur.gTexelOffset * 0.5;
			vec4 Result = texture(gTextureSampler, texCoord) * 4.0;
			Result += texture(gTextureSampler, texCoord + vec2(-Offset.x, -Offset.y));
			Result += texture(gTextureSampler, texCoord + vec2(Offset.x, -Offset.y));
			Result += texture(gTextureSampler, texCoord + vec2(-Offset.x, Offset.y));
			Result += texture(gTextureSampler, texCoord + vec2(Offset.x, Offset.y));
			FragClr = Result / 8.0;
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
