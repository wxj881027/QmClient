#ifdef GL_ES
precision highp int;
#endif

uniform sampler2D gTextures[TW_TEXTURE_SLOTS];

noperspective in vec2 texCoord;
#ifdef TW_GRID_VECTORS
noperspective in vec4 tint;
#else
flat in vec4 tint;
#endif
#if TW_TEXTURE_SLOTS > 1
flat in int slot;
#endif
out vec4 FragClr;

void main()
{
#if TW_TEXTURE_SLOTS == 1
	FragClr = texture(gTextures[0], texCoord) * tint;
#else
	vec2 dx = dFdx(texCoord);
	vec2 dy = dFdy(texCoord);
	vec4 color;
	switch(slot)
	{
	case 1: color = textureGrad(gTextures[1], texCoord, dx, dy); break;
	case 2: color = textureGrad(gTextures[2], texCoord, dx, dy); break;
#if TW_TEXTURE_SLOTS >= 5
	case 3: color = textureGrad(gTextures[3], texCoord, dx, dy); break;
	case 4: color = textureGrad(gTextures[4], texCoord, dx, dy); break;
#endif
#if TW_TEXTURE_SLOTS >= 7
	case 5: color = textureGrad(gTextures[5], texCoord, dx, dy); break;
	case 6: color = textureGrad(gTextures[6], texCoord, dx, dy); break;
#endif
	default: color = textureGrad(gTextures[0], texCoord, dx, dy); break;
	}
	FragClr = color * tint;
#endif
}
