#version 450

layout(location = 0) in vec2 inVertex;
layout(location = 1) in vec2 inVertexTexCoord;
layout(location = 0) noperspective out vec2 texCoord;
layout(location = 1) flat out vec4 outline;

struct SOutline {
	vec4 transform;
	vec4 color;
};

layout(push_constant) uniform SParams {
	float textureSize;
} params;

layout(std140, set = 1, binding = 1) uniform SInstances {
	SOutline layers[64];
} instances;

void main()
{
	SOutline layer = instances.layers[gl_InstanceIndex];
	vec4 t = layer.transform;
	mat4x2 projection = mat4x2(t.x, 0.0, 0.0, t.y, 0.0, 0.0, t.z, t.w);
	gl_Position = vec4(projection * vec4(inVertex, 0.0, 1.0), 0.0, 1.0);
	texCoord = inVertexTexCoord / params.textureSize;
	outline = layer.color;
}
