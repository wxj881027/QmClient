#version 450
#extension GL_ARB_separate_shader_objects : enable

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec4 inColor;
layout(location = 4) in float inKeyIndex;

layout(push_constant) uniform SMesh3DPush
{
	mat4 uModel;
	float uPressScale;
	int uUseAtlas;
	int uPad0;
	int uPad1;
} gPush;

layout(std140, set = 1, binding = 1) uniform SView3DUBO
{
	mat4 uViewProj;
	vec4 uCameraPos_Exposure;
	vec4 uLightDir_KeyBrightness;
	vec4 uLightColor_HoverKey;
	vec4 uSkyColor_SelectedKey;
	vec4 uGroundColor_Pad;
	vec4 uKeyPress[32];
	vec4 uKeyColor[128];
} gView;

layout(location = 0) out vec3 vWorldPos;
layout(location = 1) out vec3 vNormal;
layout(location = 2) out vec2 vUV;
layout(location = 3) out vec4 vColor;
layout(location = 4) flat out int vKeyIndex;

void main()
{
	int KeyIdx = int(floor(inKeyIndex + 0.5));
	vec3 LocalPos = inPos;
	if(KeyIdx >= 0 && KeyIdx < 128)
		LocalPos.y -= gView.uKeyPress[KeyIdx >> 2][KeyIdx & 3] * gPush.uPressScale;

	vec4 WorldPos = gPush.uModel * vec4(LocalPos, 1.0);
	vWorldPos = WorldPos.xyz;
	vNormal = normalize(mat3(gPush.uModel) * inNormal);
	vUV = inUV;
	vColor = inColor;
	vKeyIndex = KeyIdx;

	vec4 ClipPos = gView.uViewProj * WorldPos;
	// OpenGL 右手裁剪空间 [-1,1] 转 Vulkan NDC：Y 取反匹配离屏 RT 上原点，Z 映射到 [0,1]
	ClipPos.y = -ClipPos.y;
	ClipPos.z = (ClipPos.z + ClipPos.w) * 0.5;
	gl_Position = ClipPos;
}
