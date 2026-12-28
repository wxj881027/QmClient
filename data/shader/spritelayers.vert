uniform vec4 gLayers[TW_LAYER_VECTORS];

noperspective out vec2 texCoord;
flat out vec4 tint;
#if TW_TEXTURE_SLOTS > 1
flat out int slot;
#endif

void main()
{
	int base = gl_InstanceID * 4;
	vec4 projection = gLayers[base];
	vec4 geometry = gLayers[base + 1];
	vec4 uv = gLayers[base + 2];
	bool right = gl_VertexID == 1 || gl_VertexID == 2;
	bool bottom = gl_VertexID >= 2;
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
	gl_Position = vec4(clip.x, -clip.y, 0.0, 1.0);
	texCoord = vec2(right ? uv.z : uv.x, bottom ? uv.w : uv.y);
	tint = gLayers[base + 3];
#if TW_TEXTURE_SLOTS > 1
	slot = int(geometry.w);
#endif
}
