#version 450
#extension GL_ARB_separate_shader_objects : enable

layout(location = 0) noperspective out vec2 texCoord;

// 与原四顶点索引网格保持同一条对角线和顶点顺序。
const vec2 corners[6] = vec2[](
	vec2(0.0, 0.0), vec2(1.0, 0.0), vec2(1.0, 1.0),
	vec2(0.0, 0.0), vec2(1.0, 1.0), vec2(0.0, 1.0));

void main()
{
	vec2 uv = corners[gl_VertexIndex];
	gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);
	texCoord = uv;
}
