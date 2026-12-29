#version 450
#extension GL_ARB_separate_shader_objects : enable

layout(binding = 0) uniform sampler2D gTextSampler;
layout(binding = 1) uniform sampler2D gTextOutlineSampler;

layout(push_constant) uniform SFragConstBO {
	layout(offset = 48) uniform vec4 gVertColor;
	layout(offset = 64) uniform vec4 gVertOutlineColor;
	layout(offset = 80) uint gDiscardTransparent;
} gFragConst;

layout (location = 0) noperspective in vec2 texCoord;
layout (location = 1) noperspective in vec4 outVertColor;

layout(location = 0) out vec4 FragClr;

void main()
{
	// 整次绘制共享填充和描边色。先取得梯度，只有未被正文完全盖住的像素才需要读描边。
	vec4 Text = gFragConst.gVertColor * outVertColor;
	vec2 Dx = dFdx(texCoord);
	vec2 Dy = dFdy(texCoord);
	if(gFragConst.gVertColor.a != 0.0)
		Text.a *= texture(gTextSampler, texCoord).r;
	if(Text.a == 1.0)
	{
		FragClr = Text;
		return;
	}

	float OutlineAlpha = 0.0;
	if(gFragConst.gVertOutlineColor.a != 0.0)
		OutlineAlpha = gFragConst.gVertOutlineColor.a * textureGrad(gTextOutlineSampler, texCoord, Dx, Dy).r;
	float Remaining = 1.0 - Text.a;
	float Alpha = OutlineAlpha * Remaining + Text.a;
	if(!(Alpha > 0.0))
	{
		if(gFragConst.gDiscardTransparent != 0u)
			discard;
		FragClr = vec4(0.0);
		return;
	}
	// 抗锯齿边缘保留原先的预乘、混合和除法顺序。
	vec3 Premultiplied = gFragConst.gVertOutlineColor.rgb * OutlineAlpha * Remaining + Text.rgb * Text.a;
	FragClr = vec4(Premultiplied / Alpha, Alpha);
}
