#ifdef TW_TEXT_STREAM
layout (location = 0) in vec4 inGlyphBounds;
layout (location = 1) in vec4 inGlyphUV;
layout (location = 2) in vec4 inGlyphTopLeft;
layout (location = 3) in vec4 inGlyphTopRight;
layout (location = 4) in vec4 inGlyphBottomRight;
layout (location = 5) in vec4 inGlyphBottomLeft;
#else
layout (location = 0) in vec2 inVertex;
layout (location = 1) in vec2 inVertexTexCoord;
layout (location = 2) in vec4 inVertexColor;
#endif

#ifdef TW_TEXT_OUTLINES
uniform vec4 gOutlines[TW_OUTLINE_VECTORS];
flat out vec4 outline;
#else
uniform mat4x2 gPos;
noperspective out vec4 outVertColor;
#endif
uniform float gTextureSize;

noperspective out vec2 texCoord;

void main()
{
#ifdef TW_TEXT_STREAM
	bool right = gl_VertexID == 1 || gl_VertexID == 2;
	bool bottom = gl_VertexID >= 2;
	vec2 inVertex = vec2(right ? inGlyphBounds.z : inGlyphBounds.x, bottom ? inGlyphBounds.w : inGlyphBounds.y);
	vec2 inVertexTexCoord = vec2(right ? inGlyphUV.z : inGlyphUV.x, bottom ? inGlyphUV.w : inGlyphUV.y);
	vec4 inVertexColor = bottom ? (right ? inGlyphBottomRight : inGlyphBottomLeft) : (right ? inGlyphTopRight : inGlyphTopLeft);
#ifdef TW_TEXT_STREAM_BIG_ENDIAN
	inVertexColor = inVertexColor.abgr;
#endif
#endif
#ifdef TW_TEXT_OUTLINES
	vec4 t = gOutlines[gl_InstanceID * 2];
	mat4x2 projection = mat4x2(t.x, 0.0, 0.0, -t.y, 0.0, 0.0, t.z, -t.w);
	gl_Position = vec4(projection * vec4(inVertex, 0.0, 1.0), 0.0, 1.0);
	outline = gOutlines[gl_InstanceID * 2 + 1];
#else
	gl_Position = vec4(gPos * vec4(inVertex, 0.0, 1.0), 0.0, 1.0);
	outVertColor = inVertexColor;
#endif
	texCoord = vec2(inVertexTexCoord.x / gTextureSize, inVertexTexCoord.y / gTextureSize);
}
