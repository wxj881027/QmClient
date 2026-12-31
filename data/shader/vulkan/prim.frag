#version 450
#extension GL_ARB_separate_shader_objects : enable

#ifdef TW_TEXTURED
layout(binding = 0) uniform sampler2D gTextureSampler;
#endif

layout(push_constant) uniform SPosBO {
	layout(offset = 0) mat4x2 gPos;
	layout(offset = 32) float gDitherBand;
} gPosBO;
layout(location = 0) noperspective in vec2 texCoord;
layout(location = 1) noperspective in vec4 vertColor;

layout(location = 0) out vec4 FragClr;
void main()
{
#ifdef TW_TEXTURED
	vec4 tex = texture(gTextureSampler, texCoord);
	vec4 Clr = tex * vertColor;
	// UI 模糊最终全分辨率合成输出到 8-bit 帧缓冲前的静态 IGN 抖动；其余带贴图三角形绘制传 0。
	if(gPosBO.gDitherBand != 0.0)
	{
		float Ign = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
		Clr.rgb += (Ign - 0.5) * (0.99 / 255.0) * gPosBO.gDitherBand;
	}
	Clr.rgb = clamp(Clr.rgb, 0.0, 1.0);
	FragClr = Clr;
#else
	FragClr = vertColor;
#endif
}
