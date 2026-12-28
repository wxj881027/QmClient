#version 450
#extension GL_ARB_separate_shader_objects : enable

layout(push_constant) uniform SPosBO {
	layout(offset = 0) mat4x2 gPos;
	layout(offset = 32) vec4 gBounds[6];
} gPosBO;

layout (location = 0) noperspective out vec2 texCoord;
layout (location = 1) flat out int vInstance;

void main()
{
	vec4 Bounds = gPosBO.gBounds[gl_InstanceIndex];
	bool Right = gl_VertexIndex == 1 || gl_VertexIndex == 2;
	bool Bottom = gl_VertexIndex >= 2;
	vec2 Position = vec2(Right ? Bounds.z : Bounds.x, Bottom ? Bounds.w : Bounds.y);
	gl_Position = vec4(gPosBO.gPos * vec4(Position, 0.0, 1.0), 0.0, 1.0);
	texCoord = vec2(Right ? 1.0 : 0.0, Bottom ? 1.0 : 0.0);
	vInstance = gl_InstanceIndex;
}
