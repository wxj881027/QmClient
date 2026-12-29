#version 450
#extension GL_ARB_separate_shader_objects : enable

layout (location = 0) in vec4 inBounds;
layout (location = 4) in vec4 inMaterial;

layout (set = 0, binding = 1) uniform SEntityParams {
	vec4 gEntityParams[15];
} gEntityParamsBO;

layout(push_constant) uniform SPosBO {
	layout(offset = 0) mat4x2 gPos;
} gPosBO;

layout (location = 0) out vec2 vTexCoord;
layout (location = 1) flat out int vPacked;
layout (location = 2) out vec2 vWorldPos;
layout (location = 3) flat out vec4 vEntityColor;

void main()
{
	int Corner = gl_VertexIndex;
	bool Right = Corner == 1 || Corner == 2;
	bool Bottom = Corner >= 2;
	vec2 inVertex = vec2(Right ? inBounds.z : inBounds.x, Bottom ? inBounds.w : inBounds.y);
	gl_Position = vec4(gPosBO.gPos * vec4(inVertex, 0.0, 1.0), 0.0, 1.0);
	vTexCoord = vec2(Right ? 1.0 : 0.0, Bottom ? 1.0 : 0.0);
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
		Base = gEntityParamsBO.gEntityParams[13 + clamp(Category, 0, 1)];
	else if(Category == 7)
		Base = gEntityParamsBO.gEntityParams[9 + clamp(Variant, 0, 3)];
	else
		Base = gEntityParamsBO.gEntityParams[2 + Category];
	float Brightness = Category == 7 ? 1.0 : float(Variant) / 100.0;
	Base.rgb = clamp(Base.rgb * Brightness, vec3(0.0), vec3(1.0));
	vEntityColor = Base;
}
