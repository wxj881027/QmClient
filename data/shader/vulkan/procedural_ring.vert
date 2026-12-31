#version 450
#extension GL_ARB_separate_shader_objects : enable

layout (location = 0) in vec4 inPos01;
layout (location = 1) in vec4 inPos23;
layout (location = 2) in vec4 inRing;
layout (location = 3) in vec4 inColor;

layout(push_constant) uniform SPosBO {
	layout(offset = 0) mat4x2 gPos;
} gPosBO;

layout (location = 0) noperspective out vec2 TexCoord;
layout (location = 1) noperspective out vec4 Tint;
layout (location = 2) flat out vec4 Ring;

void main()
{
	int Corner = gl_VertexIndex;
	vec4 Pair = Corner < 2 ? inPos01 : inPos23;
	vec2 Vertex = (Corner & 1) == 0 ? Pair.xy : Pair.zw;
	gl_Position = vec4(gPosBO.gPos * vec4(Vertex, 0.0, 1.0), 0.0, 1.0);
	TexCoord = vec2(Corner == 1 || Corner == 2 ? 1.0 : 0.0, Corner >= 2 ? 1.0 : 0.0);
	Tint = inColor;
	Ring = inRing;
}
