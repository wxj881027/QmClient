#version 450
#extension GL_ARB_separate_shader_objects : enable

layout (location = 0) in vec2 inVertex;
layout (location = 1) in vec2 inVertexTexCoord;
layout (location = 2) in vec4 inVertexColor;

layout(push_constant) uniform SPosBO {
	layout(offset = 0) mat4x2 gPos;
} gPosBO;

layout (location = 0) out vec2 vTexCoord;
layout (location = 1) flat out int vPacked;
layout (location = 2) out vec2 vWorldPos;

void main()
{
	gl_Position = vec4(gPosBO.gPos * vec4(inVertex, 0.0, 1.0), 0.0, 1.0);
	vTexCoord = inVertexTexCoord.xy;
	ivec3 Bytes = ivec3(inVertexColor.rgb * 255.0 + 0.5);
	vPacked = Bytes.r | (Bytes.g << 8) | (Bytes.b << 16);
	vWorldPos = inVertex;
}
