uniform vec4 gGrid[TW_GRID_VECTORS];

noperspective out vec2 texCoord;
noperspective out vec4 tint;
#if TW_TEXTURE_SLOTS > 1
flat out int slot;
#endif

void main()
{
	int n = int(gGrid[0].x);
	int side = n + 1;
	ivec2 point = ivec2(gl_VertexID % side, gl_VertexID / side);
	texCoord = vec2(point) / float(n);

	int steps = int(gGrid[0].y);
	bool discardTransparentTrail = false;
	vec4 projection;
	vec4 color;
	vec2 world;
	int units = int(gGrid[0].z);
	if(units > 0)
	{
		// 单位精灵共享投影，旋转后再缩放。每两个实例的颜色和纹理槽合为一个向量。
		projection = gGrid[1];
		vec4 pose = gGrid[2 + gl_InstanceID];
		vec2 p = texCoord - vec2(0.5);
		if(pose.w != 0.0)
		{
			vec2 axis = vec2(cos(pose.w), sin(pose.w));
			p = vec2(p.x * axis.x - p.y * axis.y, p.x * axis.y + p.y * axis.x);
		}
		world = p * pose.z + pose.xy;
		vec4 pairData = gGrid[2 + units + gl_InstanceID / 2];
		ivec2 channels = ivec2((gl_InstanceID & 1) == 0 ? pairData.xy : pairData.zw);
#if TW_TEXTURE_SLOTS > 1
		slot = channels.x >> 16;
#endif
		color = vec4((channels.x >> 8) & 255, channels.x & 255, channels.y >> 8, channels.y & 255);
	}
	else if(steps > 0)
	{
		// 一段轨迹只上传一次，按原来由远到近的顺序展开各个样本。
		int index = gl_InstanceID / steps;
		int start = int(gGrid[0].w);
		int base = start + 4 * index;
		float t = float(steps - (gl_InstanceID - index * steps)) / float(steps + 1);
		vec4 pose = gGrid[base];
		vec4 motion = gGrid[base + 1];
		color = gGrid[base + 2];
		vec4 params = gGrid[base + 3];
		discardTransparentTrail = params.z == 1.0;
		vec2 strength = params.xy;
		int selector = int(params.w);
		projection = gGrid[start - 1 - ((selector >> 3) & 7)];
#if TW_TEXTURE_SLOTS > 1
		slot = selector & 7;
#endif
		float angle = motion.z - motion.w * t;
		vec2 axis = vec2(cos(angle), sin(angle));
		vec2 xAxis = axis * pose.z;
		vec2 yAxis = vec2(-axis.y, axis.x) * pose.w;
		vec2 origin = pose.xy - motion.xy * t - (xAxis + yAxis) * 0.5;
		world = origin + xAxis * texCoord.x + yAxis * texCoord.y;
		color.a *= (1.0 - t) * strength.y;
		color.a *= strength.x;
	}
	else
	{
		// 头部记录实例起点。负号表示每个四边形自带一份完整颜色。
		bool inlineTint = gGrid[0].w < 0.0;
		int start = int(abs(gGrid[0].w));
		int base = start + (inlineTint ? 3 : 2) * gl_InstanceID;
		vec4 axes = gGrid[base];
		vec4 origin = gGrid[base + 1];
		int selector = int(origin.w);
		projection = gGrid[start - 1 - ((selector >> 3) & 7)];
		world = origin.xy + axes.xy * texCoord.x + axes.zw * texCoord.y;
		// 负值表示整列或整行共用采样点，几何位置和纹理坐标仍取自完整网格。
		int sampleIndex = units == -1 ? point.x : (units == -2 ? point.y : gl_VertexID);
		color = gGrid[inlineTint ? base + 2 : 1 + (selector >> 6) + sampleIndex];
#if TW_TEXTURE_SLOTS > 1
		slot = selector & 7;
#endif
		color.a *= origin.z;
	}
	vec2 clip = world * projection.xy + projection.zw;
	gl_Position = vec4(clip.x, -clip.y, 0.0, 1.0);
	// 与即时顶点流一致，先应用实例透明度，再量化并插值。
	vec4 quantized = units > 0 ? color : floor(clamp(color, 0.0, 1.0) * 255.0 + 0.5);
	tint = quantized / 255.0;
	// 同一拖影样本四角透明度一致。只在最终量化为零时整体移出裁剪范围。
	if(discardTransparentTrail && quantized.a == 0.0)
		gl_Position = vec4(2.0, 0.0, 0.0, 1.0);
}
