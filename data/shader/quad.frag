#ifdef TW_QUAD_TEXTURED
uniform sampler2D gTextureSampler;
#else
// 8-bit 输出前的静态 IGN 抖动开关（qm_dither_banding）：仅无贴图纯顶点色 Quad 分支使用。
uniform float gDitherBand;
#endif

// 共享组直接读取常量。独立颜色由顶点阶段取出，每个图元保持同一数值。
#ifdef TW_QUAD_GROUPED
uniform vec4 gQuadData[2];
#define QuadModulation gQuadData[0]
#else
flat in vec4 QuadModulation;
#endif

noperspective in vec4 QuadColor;
#ifdef TW_QUAD_TEXTURED
noperspective in vec2 TexCoord;
#endif

out vec4 FragClr;
void main()
{
#ifdef TW_QUAD_TEXTURED
	vec4 TexColor = texture(gTextureSampler, TexCoord);
	FragClr = TexColor * QuadColor * QuadModulation;
#else
	vec4 Clr = QuadColor * QuadModulation;
	// 暗部平滑渐变在 8-bit 帧缓冲里只有几级台阶；写入前叠加 (-0.5,+0.5) LSB 的静态 IGN 抖动（仅 RGB，不动 Alpha）。
	if(gDitherBand != 0.0)
	{
		float Ign = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
		Clr.rgb += (Ign - 0.5) * (0.99 / 255.0) * gDitherBand;
	}
	Clr.rgb = clamp(Clr.rgb, 0.0, 1.0);
	FragClr = Clr;
#endif
}
