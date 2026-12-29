#version 450
#extension GL_ARB_separate_shader_objects : enable

layout(push_constant) uniform SPosBO {
	layout(offset = 0) mat4x2 gPos;
	layout(offset = 32) float gTextureSize;
} gPosBO;

#ifdef TW_TEXT_GRID
layout(std140, set = 1, binding = 1) uniform STextGrid {
	uvec4 words[TW_TEXT_GRID];
} grid;

uint GridWord(uint index)
{
	return grid.words[index >> 2u][index & 3u];
}
#else
struct SGlyph {
	vec4 bounds;
	vec4 uv;
	uvec4 colors;
};

layout(std140, set = 1, binding = 1) uniform SGlyphs {
	SGlyph glyphs[128];
} stream;
#endif

layout(location = 0) noperspective out vec2 texCoord;
layout(location = 1) noperspective out vec4 outVertColor;

void main()
{
#ifdef TW_TEXT_GRID
	// 同一字形的相邻格子引用同一个顶点。位置与图集坐标均由 CPU 按原顺序计算。
	uvec4 header = grid.words[0];
	uint width = header.x + 1u;
	uint point = uint(gl_VertexIndex);
	uint base = 4u + uint(gl_InstanceIndex) * header.z;
	uint x = base + (point % width) * 2u;
	uint y = base + (width + point / width) * 2u;
	uint color = GridWord(base + 2u * (width + header.y + 1u) + point);
	vec2 inVertex = vec2(uintBitsToFloat(GridWord(x)), uintBitsToFloat(GridWord(y)));
	vec2 inVertexTexCoord = vec2(uintBitsToFloat(GridWord(x + 1u)), uintBitsToFloat(GridWord(y + 1u)));
	gl_Position = vec4(gPosBO.gPos * vec4(inVertex, 0.0, 1.0), 0.0, 1.0);
	texCoord = inVertexTexCoord / gPosBO.gTextureSize;
	outVertColor = unpackUnorm4x8(color);
#else
	int corner = gl_VertexIndex & 3;
	SGlyph glyph = stream.glyphs[gl_VertexIndex >> 2];
	bool right = corner == 1 || corner == 2;
	bool bottom = corner >= 2;
	vec2 vertex = vec2(right ? glyph.bounds.z : glyph.bounds.x, bottom ? glyph.bounds.w : glyph.bounds.y);
	gl_Position = vec4(gPosBO.gPos * vec4(vertex, 0.0, 1.0), 0.0, 1.0);
	texCoord = vec2(right ? glyph.uv.z : glyph.uv.x, bottom ? glyph.uv.w : glyph.uv.y) / gPosBO.gTextureSize;
	outVertColor = unpackUnorm4x8(glyph.colors[corner]);
#endif
}
