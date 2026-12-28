#version 450
#extension GL_ARB_separate_shader_objects : enable

struct SLayer
{
	vec4 projection;
	vec4 geometry;
	vec4 uv;
	vec4 color;
};

layout(std140, set = 0, binding = 1) uniform SLayers
{
	SLayer layers[128];
} batch;

layout(location = 0) noperspective out vec2 texCoord;
layout(location = 1) flat out vec4 tint;
layout(location = 2) flat out int slot;

void main()
{
	SLayer layer = batch.layers[gl_InstanceIndex];
	bool right = gl_VertexIndex == 1 || gl_VertexIndex == 2;
	bool bottom = gl_VertexIndex >= 2;
	vec2 clip;
	if(layer.projection.x == 0.0)
		clip = vec2(right ? layer.geometry.x : layer.projection.z, bottom ? layer.geometry.y : layer.projection.w);
	else
	{
		vec2 p = layer.geometry.xy * vec2(right ? 1.0 : -1.0, bottom ? 1.0 : -1.0);
		float angle = layer.geometry.z;
		if(angle != 0.0)
			p = vec2(p.x * cos(angle) - p.y * sin(angle), p.x * sin(angle) + p.y * cos(angle));
		clip = p * layer.projection.xy + layer.projection.zw;
	}
	gl_Position = vec4(clip, 0.0, 1.0);
	texCoord = vec2(right ? layer.uv.z : layer.uv.x, bottom ? layer.uv.w : layer.uv.y);
	tint = layer.color;
	slot = int(layer.geometry.w);
}
