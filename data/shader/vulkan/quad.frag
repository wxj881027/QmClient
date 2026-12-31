#version 450
#extension GL_ARB_separate_shader_objects : enable

#ifdef TW_QUAD_TEXTURED
layout (set = 0, binding = 0) uniform sampler2D gTextureSampler;
#endif

struct SQuadUniformEl {
	vec4 gVertColor;
	vec2 gOffset;
	float gRotation;
};

layout(push_constant) uniform SPosBO {
	layout(offset = 0) uniform mat4x2 gPos;
#ifdef TW_QUAD_GROUPED
	layout(offset = 32) uniform SQuadUniformEl gUniEls[1];
	layout(offset = 64) uniform float gDitherBand;
#else
	layout(offset = 32) uniform int gQuadOffset;
	layout(offset = 36) uniform float gDitherBand;
#endif
} gPosBO;

layout (location = 0) noperspective in vec4 QuadColor;
#ifndef TW_QUAD_GROUPED
layout (location = 1) flat in vec4 QuadModulation;
#else
#define QuadModulation gPosBO.gUniEls[0].gVertColor
#endif
#ifdef TW_QUAD_TEXTURED
#ifndef TW_QUAD_GROUPED
layout (location = 2) noperspective in vec2 TexCoord;
#else
layout (location = 1) noperspective in vec2 TexCoord;
#endif
#endif

layout (location = 0) out vec4 FragClr;
void main()
{
#ifdef TW_QUAD_TEXTURED
	vec4 TexColor = texture(gTextureSampler, TexCoord);
	FragClr = TexColor * QuadColor * QuadModulation;
#else
	vec4 Clr = QuadColor * QuadModulation;
	// 暗部平滑渐变在 8-bit 帧缓冲里只有几级台阶；写入前叠加 (-0.5,+0.5) LSB 的静态 IGN 抖动（仅 RGB，不动 Alpha）。
	if(gPosBO.gDitherBand != 0.0)
	{
		float Ign = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
		Clr.rgb += (Ign - 0.5) * (0.99 / 255.0) * gPosBO.gDitherBand;
	}
	Clr.rgb = clamp(Clr.rgb, 0.0, 1.0);
	FragClr = Clr;
#endif
}
