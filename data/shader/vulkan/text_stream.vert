#version 450
#extension GL_ARB_separate_shader_objects : enable

layout(push_constant) uniform SPosBO {
	layout(offset = 0) mat4x2 gPos;
	layout(offset = 32) float gTextureSize;
} gPosBO;

struct SGlyph {
	vec4 bounds;
	vec4 uv;
	uvec4 colors;
};

layout(std140, set = 1, binding = 1) uniform SGlyphs {
	SGlyph glyphs[128];
} stream;

layout(location = 0) noperspective out vec2 texCoord;
layout(location = 1) noperspective out vec4 outVertColor;

void main()
{
	int corner = gl_VertexIndex & 3;
	SGlyph glyph = stream.glyphs[gl_VertexIndex >> 2];
	bool right = corner == 1 || corner == 2;
	bool bottom = corner >= 2;
	vec2 vertex = vec2(right ? glyph.bounds.z : glyph.bounds.x, bottom ? glyph.bounds.w : glyph.bounds.y);
	gl_Position = vec4(gPosBO.gPos * vec4(vertex, 0.0, 1.0), 0.0, 1.0);
	texCoord = vec2(right ? glyph.uv.z : glyph.uv.x, bottom ? glyph.uv.w : glyph.uv.y) / gPosBO.gTextureSize;
	outVertColor = unpackUnorm4x8(glyph.colors[corner]);
}
