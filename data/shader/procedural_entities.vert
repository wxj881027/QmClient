#ifdef GL_ES
precision highp int;
#endif

layout (location = 0) in vec2 inUv;
layout (location = 1) in vec4 inBounds;
layout (location = 2) in vec4 inMaterial;

uniform mat4x2 gPos;
uniform vec4 gEntityParams[15];

out vec2 vTexCoord;
flat out int vPacked;
out vec2 vWorldPos;
flat out vec4 vEntityColor;

void main()
{
	vec2 inVertex = vec2(inUv.x == 0.0 ? inBounds.x : inBounds.z, inUv.y == 0.0 ? inBounds.y : inBounds.w);
	gl_Position = vec4(gPos * vec4(inVertex, 0.0, 1.0), 0.0, 1.0);
	vTexCoord = inUv;
	ivec3 Bytes = ivec3(inMaterial.rgb * 255.0 + 0.5);
	vPacked = Bytes.r | (Bytes.g << 8) | (Bytes.b << 16);
	vWorldPos = inVertex;

	// 分类、材质索引和亮度只依赖该图元的打包数据，和像素位置无关。
	int Packed = vPacked;
	int Category = (Packed >> 4) & 7;
	bool Wall = Category <= 1 && (Packed & 256) != 0;
	int Variant = (Packed >> 9) & 127;
	vec4 Base;
	if(Wall)
		Base = gEntityParams[13 + clamp(Category, 0, 1)];
	else if(Category == 7)
		Base = gEntityParams[9 + clamp(Variant, 0, 3)];
	else
		Base = gEntityParams[2 + Category];
	float Brightness = Category == 7 ? 1.0 : float(Variant) / 100.0;
	Base.rgb = clamp(Base.rgb * Brightness, vec3(0.0), vec3(1.0));
	vEntityColor = Base;
}
