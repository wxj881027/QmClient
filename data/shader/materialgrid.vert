uniform vec4 gGrid[TW_GRID_VECTORS];

noperspective out vec2 texCoord;
noperspective out vec4 vertColor;

void main()
{
	int n = int(gGrid[0].x);
	int side = n + 1;
	int cell = gl_VertexID / 6;
	int corner = gl_VertexID % 6;
	ivec2 point = ivec2(cell % n, cell / n);
	if(corner == 1 || corner == 2 || corner == 4)
		++point.x;
	if(corner == 2 || corner >= 4)
		++point.y;
	texCoord = vec2(point) / float(n);

	int steps = int(gGrid[0].y);
	vec4 projection;
	vec4 color;
	vec2 world;
	if(steps > 0)
	{
		// 一段轨迹只上传一次，按原来由远到近的顺序展开各个样本。
		int index = gl_InstanceID / steps;
		int base = 1 + 5 * index;
		float t = float(steps - (gl_InstanceID - index * steps)) / float(steps + 1);
		projection = gGrid[base];
		vec4 pose = gGrid[base + 1];
		vec4 motion = gGrid[base + 2];
		color = gGrid[base + 3];
		vec2 strength = gGrid[base + 4].xy;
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
		int base = 1 + side * side + 3 * gl_InstanceID;
		projection = gGrid[base];
		vec4 axes = gGrid[base + 1];
		vec4 origin = gGrid[base + 2];
		world = origin.xy + axes.xy * texCoord.x + axes.zw * texCoord.y;
		color = gGrid[1 + point.y * side + point.x];
		color.a *= origin.z;
	}
	vec2 clip = world * projection.xy + projection.zw;
	gl_Position = vec4(clip.x, -clip.y, 0.0, 1.0);
	// 与即时顶点流一致，先应用实例透明度，再量化并插值。
	vertColor = floor(clamp(color, 0.0, 1.0) * 255.0 + 0.5) / 255.0;
}
