uniform sampler2D gTextOutlineSampler;
noperspective in vec2 texCoord;
#ifdef TW_TEXT_OUTLINES
flat in vec4 outline;
#else
uniform sampler2D gTextSampler;
uniform vec4 gVertColor;
uniform vec4 gVertOutlineColor;
uniform bool gDiscardTransparent;
noperspective in vec4 outVertColor;
#endif

out vec4 FragClr;
void main()
{
#ifdef TW_TEXT_OUTLINES
	float alpha = outline.a * texture(gTextOutlineSampler, texCoord).r;
	// 此变体只用于透明混合。零覆盖样本不读写目标，保留所有非零边缘。
	if(!(alpha > 0.0))
		discard;
	FragClr = vec4(outline.rgb * alpha / alpha, alpha);
#else
	// 整次绘制共享填充和描边色。先取得梯度，只有未被正文完全盖住的像素才需要读描边。
	vec4 Text = gVertColor * outVertColor;
	vec2 Dx = dFdx(texCoord);
	vec2 Dy = dFdy(texCoord);
	if(gVertColor.a != 0.0)
		Text.a *= texture(gTextSampler, texCoord).r;
	if(Text.a == 1.0)
	{
		FragClr = Text;
		return;
	}

	float OutlineAlpha = 0.0;
	if(gVertOutlineColor.a != 0.0)
		OutlineAlpha = gVertOutlineColor.a * textureGrad(gTextOutlineSampler, texCoord, Dx, Dy).r;
	float Remaining = 1.0 - Text.a;
	float Alpha = OutlineAlpha * Remaining + Text.a;
	if(!(Alpha > 0.0))
	{
		if(gDiscardTransparent)
			discard;
		FragClr = vec4(0.0);
		return;
	}
	// 抗锯齿边缘保留原先的预乘、混合和除法顺序。
	vec3 Premultiplied = gVertOutlineColor.rgb * OutlineAlpha * Remaining + Text.rgb * Text.a;
	FragClr = vec4(Premultiplied / Alpha, Alpha);
#endif
}
