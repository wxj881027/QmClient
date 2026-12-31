layout (location = 0) in vec4 inVertex;
layout (location = 1) in vec4 inColor;
#ifdef TW_QUAD_TEXTURED
layout (location = 2) in vec2 inVertexTexCoord;
#endif

uniform mat4x2 gPos;

#ifdef TW_QUAD_GROUPED
uniform vec4 gQuadData[2];
#else
uniform vec4 gQuadData[TW_MAX_QUADS * 2];
uniform int gQuadOffset;
flat out vec4 QuadModulation;
#endif

noperspective out vec4 QuadColor;

#ifdef TW_QUAD_TEXTURED
noperspective out vec2 TexCoord;
#endif

void main()
{
	vec2 FinalPos = vec2(inVertex.xy);

#ifdef TW_QUAD_GROUPED
	const int Base = 0;
#else
	int Base = (gl_VertexID / 4 - gQuadOffset) * 2;
	QuadModulation = gQuadData[Base];
#endif
	vec3 Transform = gQuadData[Base + 1].xyz;
	if(Transform.z != 0.0)
	{
		float X = FinalPos.x - inVertex.z;
		float Y = FinalPos.y - inVertex.w;

		FinalPos.x = X * cos(Transform.z) - Y * sin(Transform.z) + inVertex.z;
		FinalPos.y = X * sin(Transform.z) + Y * cos(Transform.z) + inVertex.w;
	}
	FinalPos += Transform.xy;

	gl_Position = vec4(gPos * vec4(FinalPos, 0.0, 1.0), 0.0, 1.0);
	QuadColor = inColor;

#ifdef TW_QUAD_TEXTURED
	TexCoord = inVertexTexCoord;
#endif
}
