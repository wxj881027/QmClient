#ifdef TW_TEXT_GRID
#ifdef GL_ES
precision highp int;
#endif
uniform uvec4 gTextGrid[TW_TEXT_GRID];
uint GridWord(uint index)
{
	return gTextGrid[index >> 2u][index & 3u];
}
#elif defined(TW_TEXT_STREAM)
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
uniform bool gGroupedOutlines;
flat out vec4 outline;
#else
uniform mat4x2 gPos;
noperspective out vec4 outVertColor;
#endif
uniform float gTextureSize;

noperspective out vec2 texCoord;

void main()
{
#ifdef TW_TEXT_GRID
	// 同一字形的相邻格子引用同一个顶点。位置与图集坐标均由 CPU 按原顺序计算。
	uvec4 header = gTextGrid[0];
	uint width = header.x + 1u;
	uint point = uint(gl_VertexID);
	uint base = 4u + uint(gl_InstanceID) * header.z;
	uint x = base + (point % width) * 2u;
	uint y = base + (width + point / width) * 2u;
	uint color = GridWord(base + 2u * (width + header.y + 1u) + point);
	vec2 inVertex = vec2(uintBitsToFloat(GridWord(x)), uintBitsToFloat(GridWord(y)));
	vec2 inVertexTexCoord = vec2(uintBitsToFloat(GridWord(x + 1u)), uintBitsToFloat(GridWord(y + 1u)));
	vec4 inVertexColor = vec4((uvec4(color) >> uvec4(0u, 8u, 16u, 24u)) & uvec4(255u)) / 255.0;
#elif defined(TW_TEXT_STREAM)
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
	int base = gGroupedOutlines ? (gl_InstanceID / 4) * 5 : gl_InstanceID * 2;
	vec4 t = gOutlines[base + (gGroupedOutlines ? (gl_InstanceID % 4) : 0)];
	mat4x2 projection = mat4x2(t.x, 0.0, 0.0, -t.y, 0.0, 0.0, t.z, -t.w);
	gl_Position = vec4(projection * vec4(inVertex, 0.0, 1.0), 0.0, 1.0);
	outline = gOutlines[base + (gGroupedOutlines ? 4 : 1)];
#else
	gl_Position = vec4(gPos * vec4(inVertex, 0.0, 1.0), 0.0, 1.0);
	outVertColor = inVertexColor;
#endif
	texCoord = vec2(inVertexTexCoord.x / gTextureSize, inVertexTexCoord.y / gTextureSize);
}
