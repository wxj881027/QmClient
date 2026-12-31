#version 450

layout(location = 0) in vec2 inVertex;
layout(location = 1) in vec2 inVertexTexCoord;
layout(location = 0) noperspective out vec2 texCoord;
layout(location = 1) flat out vec4 outline;

layout(push_constant) uniform SParams {
	float textureSize;
} params;

layout(std140, set = 1, binding = 1) uniform SInstances {
	vec4 vectors[128];
} instances;

void main()
{
	// 低八位是跨命令的层号。共享颜色时每四份独立投影后紧跟一份颜色。
	int index = gl_InstanceIndex & 255;
	bool grouped = (gl_InstanceIndex & 256) != 0;
	int base = grouped ? (index >> 2) * 5 : index * 2;
	vec4 t = instances.vectors[base + (grouped ? (index & 3) : 0)];
	mat4x2 projection = mat4x2(t.x, 0.0, 0.0, t.y, 0.0, 0.0, t.z, t.w);
	gl_Position = vec4(projection * vec4(inVertex, 0.0, 1.0), 0.0, 1.0);
	texCoord = inVertexTexCoord / params.textureSize;
	outline = instances.vectors[base + (grouped ? 4 : 1)];
}
