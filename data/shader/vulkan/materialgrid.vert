#version 450
#extension GL_ARB_separate_shader_objects : enable

layout(std140, set = 0, binding = 1) uniform SMaterialGrid
{
	vec4 data[512];
} batch;

layout(location = 0) noperspective out vec2 texCoord;
layout(location = 1) noperspective out vec4 tint;
layout(location = 2) flat out int slot;

void main()
{
	// 低 11 位为批内实例号，高位为材质头在共享上传区中的向量偏移。
	int offset = gl_InstanceIndex >> 11;
	int instance = gl_InstanceIndex & 2047;
	vec4 header = batch.data[offset];
	int n = int(header.x);
	int side = n + 1;
	ivec2 point = ivec2(gl_VertexIndex % side, gl_VertexIndex / side);
	texCoord = vec2(point) / float(n);
	int steps = int(header.y);
	bool discardTransparentTrail = false;
	vec4 projection;
	vec4 color;
	precise vec2 world;
	int units = int(header.z);
	if(units > 0)
	{
		// 单位精灵共享投影，旋转后再缩放。每两个实例的颜色和纹理槽合为一个向量。
		projection = batch.data[offset + 1];
		vec4 pose = batch.data[offset + 2 + instance];
		vec2 p = texCoord - vec2(0.5);
		if(pose.w != 0.0)
		{
			vec2 axis = vec2(cos(pose.w), sin(pose.w));
			p = vec2(p.x * axis.x - p.y * axis.y, p.x * axis.y + p.y * axis.x);
		}
		world = p * pose.z + pose.xy;
		vec4 pairData = batch.data[offset + 2 + units + instance / 2];
		ivec2 channels = ivec2((instance & 1) == 0 ? pairData.xy : pairData.zw);
		slot = channels.x >> 16;
		color = vec4((channels.x >> 8) & 255, channels.x & 255, channels.y >> 8, channels.y & 255);
	}
	else if(steps > 0)
	{
		// 一段轨迹只上传一次，按原来由远到近的顺序展开各个样本。
		int index = instance / steps;
		int start = offset + int(header.w);
		int base = start + 4 * index;
		float t = float(steps - (instance - index * steps)) / float(steps + 1);
		vec4 pose = batch.data[base];
		vec4 motion = batch.data[base + 1];
		color = batch.data[base + 2];
		vec4 params = batch.data[base + 3];
		discardTransparentTrail = params.z == 1.0;
		vec2 strength = params.xy;
		int selector = int(params.w);
		projection = batch.data[start - 1 - ((selector >> 3) & 7)];
		slot = selector & 7;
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
		bool inlineTint = header.w < 0.0;
		int start = offset + int(abs(header.w));
		int base = start + (inlineTint ? 3 : 2) * instance;
		vec4 axes = batch.data[base];
		vec4 origin = batch.data[base + 1];
		int selector = int(origin.w);
		projection = batch.data[start - 1 - ((selector >> 3) & 7)];
		world = origin.xy + axes.xy * texCoord.x + axes.zw * texCoord.y;
		// 负值表示整列或整行共用采样点，几何位置和纹理坐标仍取自完整网格。
		int sampleIndex = units == -1 ? point.x : (units == -2 ? point.y : gl_VertexIndex);
		color = batch.data[inlineTint ? base + 2 : offset + 1 + (selector >> 6) + sampleIndex];
		slot = selector & 7;
		color.a *= origin.z;
	}
	vec2 clip = world * projection.xy + projection.zw;
	gl_Position = vec4(clip.x, clip.y, 0.0, 1.0);
	// 与即时顶点流一致，先应用实例透明度，再量化并插值。
	precise vec4 quantized = units > 0 ? color : floor(clamp(color, 0.0, 1.0) * 255.0 + 0.5);
	tint = quantized / 255.0;
	// 同一拖影样本四角透明度一致。只在最终量化为零时整体移出裁剪范围。
	if(discardTransparentTrail && quantized.a == 0.0)
		gl_Position = vec4(2.0, 0.0, 0.0, 1.0);
}
