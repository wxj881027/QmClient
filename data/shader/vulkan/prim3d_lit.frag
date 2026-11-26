#version 450
#extension GL_ARB_separate_shader_objects : enable

layout(set = 0, binding = 0) uniform sampler2D uAtlas;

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

layout(location = 0) in vec3 vWorldPos;
layout(location = 1) in vec3 vNormal;
layout(location = 2) in vec2 vUV;
layout(location = 3) in vec4 vColor;
layout(location = 4) flat in int vKeyIndex;

layout(location = 0) out vec4 FragClr;

vec3 AcesFilm(vec3 x)
{
	float a = 2.51;
	float b = 0.03;
	float c = 2.43;
	float d = 0.59;
	float e = 0.14;
	return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

void main()
{
	vec3 N = normalize(vNormal);
	vec3 L = normalize(gView.uLightDir_KeyBrightness.xyz);
	vec3 V = normalize(gView.uCameraPos_Exposure.xyz - vWorldPos);
	vec3 H = normalize(L + V);

	vec3 Albedo = pow(max(vColor.rgb, vec3(0.0)), vec3(2.2));
	if(gPush.uUseAtlas != 0)
	{
		vec4 AtlasSample = texture(uAtlas, vUV);
		vec3 Legend = pow(max(AtlasSample.rgb, vec3(0.0)), vec3(2.2));
		Albedo = mix(Albedo, Legend, AtlasSample.a);
	}

	float NdotL = max(dot(N, L), 0.0);
	vec3 Ambient = mix(gView.uGroundColor_Pad.xyz, gView.uSkyColor_SelectedKey.xyz, N.y * 0.5 + 0.5) * 0.55;
	vec3 Diffuse = gView.uLightColor_HoverKey.xyz * NdotL;
	float Spec = pow(max(dot(N, H), 0.0), 48.0) * 0.35 * step(0.005, dot(vColor.rgb, vec3(1.0)));

	int HoverKey = int(floor(gView.uLightColor_HoverKey.w + 0.5));
	int SelectedKey = int(floor(gView.uSkyColor_SelectedKey.w + 0.5));
	float KeyBrightness = gView.uLightDir_KeyBrightness.w;

	vec3 Emissive = vec3(0.0);
	if(vKeyIndex >= 0 && vKeyIndex < 128)
	{
		vec4 KeyRgba = gView.uKeyColor[vKeyIndex];
		Emissive = KeyRgba.rgb * (KeyRgba.a * KeyBrightness);
		if(vKeyIndex == SelectedKey)
			Emissive += vec3(0.18, 0.28, 0.45);
		else if(vKeyIndex == HoverKey)
			Emissive += vec3(0.10, 0.12, 0.16);
	}

	vec3 LinearColor = Albedo * (Ambient + Diffuse) + vec3(Spec) + Emissive;
	vec3 Mapped = AcesFilm(LinearColor * max(gView.uCameraPos_Exposure.w, 0.01));
	vec3 Srgb = pow(Mapped, vec3(1.0 / 2.2));
	FragClr = vec4(Srgb, vColor.a);
}
