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
	int n = int(batch.data[0].x);
	int side = n + 1;
	// 共用四边形索引。格子按行排列，四个顶点从左上角开始沿轮廓取样。
	int cell = gl_VertexIndex / 4;
	int corner = gl_VertexIndex % 4;
	int row = cell / n;
	int x = cell - row * n + ((corner == 1 || corner == 2) ? 1 : 0);
	int y = row + (corner >= 2 ? 1 : 0);
	vec2 uv = vec2(x, y) / float(n);

	texCoord = uv;
	int steps = int(batch.data[0].y);
	vec4 projection;
	vec4 color;
	precise vec2 world;
	int units = int(batch.data[0].z);
	if(units > 0)
	{
		// 单位精灵共享投影，旋转后再缩放。每两个实例的颜色和纹理槽合为一个向量。
		projection = batch.data[1];
		vec4 pose = batch.data[2 + gl_InstanceIndex];
		vec2 p = texCoord - vec2(0.5);
		if(pose.w != 0.0)
		{
			vec2 axis = vec2(cos(pose.w), sin(pose.w));
			p = vec2(p.x * axis.x - p.y * axis.y, p.x * axis.y + p.y * axis.x);
		}
		world = p * pose.z + pose.xy;
		vec4 pairData = batch.data[2 + units + gl_InstanceIndex / 2];
		ivec2 channels = ivec2((gl_InstanceIndex & 1) == 0 ? pairData.xy : pairData.zw);
		slot = channels.x >> 16;
		color = vec4((channels.x >> 8) & 255, channels.x & 255, channels.y >> 8, channels.y & 255);
	}
	else if(steps > 0)
	{
		// 一段轨迹只上传一次，按原来由远到近的顺序展开各个样本。
		int index = gl_InstanceIndex / steps;
		int base = 1 + 5 * index;
		float t = float(steps - (gl_InstanceIndex - index * steps)) / float(steps + 1);
		projection = batch.data[base];
		vec4 pose = batch.data[base + 1];
		vec4 motion = batch.data[base + 2];
		color = batch.data[base + 3];
		vec2 strength = batch.data[base + 4].xy;
		slot = int(batch.data[base + 4].w);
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
		int base = 1 + side * side + 3 * gl_InstanceIndex;
		projection = batch.data[base];
		vec4 axes = batch.data[base + 1];
		vec4 origin = batch.data[base + 2];
		world = origin.xy + axes.xy * texCoord.x + axes.zw * texCoord.y;
		color = batch.data[1 + y * side + x];
		slot = int(origin.w);
		color.a *= origin.z;
	}
	vec2 clip = world * projection.xy + projection.zw;
	gl_Position = vec4(clip.x, clip.y, 0.0, 1.0);
	// 与即时顶点流一致，先应用实例透明度，再量化并插值。
	precise vec4 quantized = units > 0 ? color : floor(clamp(color, 0.0, 1.0) * 255.0 + 0.5);
	tint = quantized / 255.0;
}
