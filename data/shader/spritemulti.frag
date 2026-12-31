uniform sampler2D gTextureSampler;

#ifdef TW_SPRITE_COLORS
flat in vec4 spriteColor;
#else
uniform vec4 gVerticesColor;
#endif

noperspective in vec2 texCoord;
noperspective in vec4 vertColor;

out vec4 FragClr;
void main()
{
	vec4 tex = texture(gTextureSampler, texCoord);
#ifdef TW_SPRITE_COLORS
	FragClr = tex * vertColor * spriteColor;
#else
	FragClr = tex * vertColor * gVerticesColor;
#endif
}
