uniform sampler2D gTextureSampler;

noperspective in vec2 texCoord;
noperspective in vec4 vertColor;

out vec4 FragClr;

void main()
{
	FragClr = texture(gTextureSampler, texCoord) * vertColor;
}
