#version 450
#extension GL_ARB_separate_shader_objects : enable

layout(push_constant) uniform SPosBO {
	layout(offset = 0) mat4x2 gPos;
} gPosBO;

struct SRoundedRectSdf
{
	vec4 gRoundedRectSdfData[18];
};

#ifdef TW_ROUNDED_SDF_TEXTURED
layout(std140, set = 1, binding = 1)
#else
layout(std140, set = 0, binding = 1)
#endif
uniform SRoundedRectBatch
{
	SRoundedRectSdf gRects[12];
} gBatch;

layout (location = 0) noperspective out vec2 texCoord;
layout (location = 1) flat out int vInstance;

void main()
{
	vec2 TopLeft = gBatch.gRects[gl_InstanceIndex].gRoundedRectSdfData[0].xy;
	vec2 BottomRight = gBatch.gRects[gl_InstanceIndex].gRoundedRectSdfData[17].zw;
	bool Right = gl_VertexIndex == 1 || gl_VertexIndex == 2;
	bool Bottom = gl_VertexIndex >= 2;
	vec2 Position = vec2(Right ? BottomRight.x : TopLeft.x, Bottom ? BottomRight.y : TopLeft.y);
	gl_Position = vec4(gPosBO.gPos * vec4(Position, 0.0, 1.0), 0.0, 1.0);
	texCoord = vec2(Right ? 1.0 : 0.0, Bottom ? 1.0 : 0.0);
	vInstance = gl_InstanceIndex;
}
