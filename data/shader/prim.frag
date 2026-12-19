uniform sampler2D gTextureSampler;
#ifdef TW_TEXTURED
// UI 模糊最终全分辨率合成输出到 8-bit 帧缓冲前的静态 IGN 抖动开关；其余带贴图三角形绘制传 0。
uniform float gDitherBand;
#endif

noperspective in vec2 texCoord;
noperspective in vec4 vertColor;

out vec4 FragClr;
void main()
{
#ifdef TW_TEXTURED
	vec4 tex = texture(gTextureSampler, texCoord);
	vec4 Clr = tex * vertColor;
	float Ign = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
	Clr.rgb = clamp(Clr.rgb + (Ign - 0.5) * (0.99 / 255.0) * gDitherBand, 0.0, 1.0);
	FragClr = Clr;
#else
	FragClr = vertColor;
#endif
}
