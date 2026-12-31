#version 450
#extension GL_ARB_separate_shader_objects : enable

layout(std140, set = 0, binding = 1) uniform SLayers
{
	vec4 vectors[512];
} batch;

layout(location = 0) noperspective out vec2 texCoord;
layout(location = 1) flat out vec4 tint;
layout(location = 2) flat out int slot;

void main()
{
	// 三向量格式用负值标记整张贴图，低四位为纹理槽，再两位为翻转方向。
	int offset = gl_InstanceIndex >> 11;
	bool compact = batch.vectors[offset + 1].w < 0.0;
	int stride = compact ? 3 : 4;
	int base = offset + (gl_InstanceIndex & 2047) * stride;
	vec4 projection = batch.vectors[base];
	vec4 geometry = batch.vectors[base + 1];
	vec4 uv;
	if(compact)
	{
		int code = int(-geometry.w) - 1;
		geometry.w = float(code & 15);
		vec2 flip = vec2(float((code >> 4) & 1), float((code >> 5) & 1));
		uv = vec4(flip, vec2(1.0) - flip);
	}
	else
		uv = batch.vectors[base + 2];
	vec4 color = batch.vectors[base + stride - 1];
	bool right = gl_VertexIndex == 1 || gl_VertexIndex == 2;
	bool bottom = gl_VertexIndex >= 2;
	vec2 clip;
	if(projection.x == 0.0)
		clip = vec2(right ? geometry.x : projection.z, bottom ? geometry.y : projection.w);
	else
	{
		vec2 p = geometry.xy * vec2(right ? 1.0 : -1.0, bottom ? 1.0 : -1.0);
		float angle = geometry.z;
		if(angle != 0.0)
			p = vec2(p.x * cos(angle) - p.y * sin(angle), p.x * sin(angle) + p.y * cos(angle));
		clip = p * projection.xy + projection.zw;
	}
	gl_Position = vec4(clip, 0.0, 1.0);
	texCoord = vec2(right ? uv.z : uv.x, bottom ? uv.w : uv.y);
	tint = color;
	slot = int(geometry.w);
}
