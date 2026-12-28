#version 450

layout(binding = 1) uniform sampler2D gTextOutlineSampler;
layout(location = 0) noperspective in vec2 texCoord;
layout(location = 1) flat in vec4 outline;
layout(location = 0) out vec4 FragClr;

void main()
{
	// 与 text.frag 中填充透明时的计算顺序一致。
	float alpha = outline.a * texture(gTextOutlineSampler, texCoord).r;
	// 此变体只用于透明混合。零覆盖样本不读写目标，保留所有非零边缘。
	if(!(alpha > 0.0))
		discard;
	FragClr = vec4(outline.rgb * alpha / alpha, alpha);
}
