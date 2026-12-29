uniform sampler2D gTextOutlineSampler;
noperspective in vec2 texCoord;
#ifdef TW_TEXT_OUTLINES
flat in vec4 outline;
#else
uniform sampler2D gTextSampler;
uniform vec4 gVertColor;
uniform vec4 gVertOutlineColor;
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
	vec4 textColor = gVertColor * outVertColor;
	vec4 textOutlineTex = gVertOutlineColor;
	// 用整批共享的颜色判断，避免在透明填充或透明描边时读取无贡献的纹理。
	if(gVertColor.a != 0.0)
		textColor.a *= texture(gTextSampler, texCoord).r;
	if(gVertOutlineColor.a != 0.0)
		textOutlineTex.a *= texture(gTextOutlineSampler, texCoord).r;

	// ratio between the two textures
	float OutlineBlend = (1.0 - textColor.a);	

	// since the outline is always black, or even if it has decent colors, it can be just added to the actual color
	// without losing any or too much color
	
	// lerp isn't commutative, so add the color the fragment looses by lerping
	// this reduces the chance of false color calculation if the text is transparent
	
	// first get the right color
	vec4 textOutlineFrag = vec4(textOutlineTex.rgb * textOutlineTex.a, textOutlineTex.a) * OutlineBlend;
	vec3 textFrag = (textColor.rgb * textColor.a);
	vec3 finalFragColor = textOutlineFrag.rgb + textFrag;
	
	float RealAlpha = (textOutlineFrag.a + textColor.a);
	
	// simply add the color we will loose through blending
	if(RealAlpha > 0.0)
		FragClr = vec4(finalFragColor / RealAlpha, RealAlpha);
	else
		FragClr = vec4(0.0, 0.0, 0.0, 0.0);
#endif
}
