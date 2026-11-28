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

vec3 StudioSoftboxReflect(vec3 N, vec3 V, float Roughness, vec3 F0, vec3 SkyCol, vec3 GroundCol)
{
	vec3 R = reflect(-V, N);
	float NdotV = max(dot(N, V), 0.001);
	vec3 Fresnel = F0 + (1.0 - F0) * pow(1.0 - NdotV, 5.0);

	// 影棚顶部柔光箱 + 左冷轮廓灯 + 右前补光灯带 + 天地环境反射（近似 Keyboards-main PMREM 商业灯棚）
	vec3 TopSoftbox = normalize(vec3(0.0, 1.0, -0.12));
	vec3 FrontStrip = normalize(vec3(0.15, 0.48, 0.86));
	vec3 LeftRim = normalize(vec3(-0.72, 0.46, -0.52));

	float SharpExp = mix(72.0, 12.0, clamp(Roughness, 0.05, 1.0));
	float SoftExp = mix(24.0, 5.0, clamp(Roughness, 0.05, 1.0));

	float SpecTop = pow(max(dot(R, TopSoftbox), 0.0), SoftExp) * 0.42;
	float SpecFront = pow(max(dot(R, FrontStrip), 0.0), SharpExp) * 0.52;
	float SpecRim = pow(max(dot(R, LeftRim), 0.0), SharpExp * 0.7) * 0.46;

	vec3 EnvAmbient = mix(GroundCol, SkyCol, clamp(R.y * 0.5 + 0.5, 0.0, 1.0)) * 0.36;
	vec3 EnvColor = EnvAmbient + vec3(1.0, 0.97, 0.94) * (SpecTop + SpecFront) + vec3(0.62, 0.78, 1.0) * SpecRim;
	return Fresnel * EnvColor * (1.18 - Roughness * 0.72);
}

// 三维值噪声：没有方向性。用二维 sin 组合做拉丝会在平整大面上按相位拍出
// 等距条纹（相机一斜就非常明显），这里改成哈希插值噪声，只有颗粒感没有条纹。
float Hash13(vec3 P)
{
	P = fract(P * 0.1031);
	P += dot(P, P.yzx + 33.33);
	return fract((P.x + P.y) * P.z);
}

float ValueNoise(vec3 X)
{
	vec3 I = floor(X);
	vec3 F = fract(X);
	F = F * F * (3.0 - 2.0 * F);
	float N000 = Hash13(I + vec3(0.0, 0.0, 0.0));
	float N100 = Hash13(I + vec3(1.0, 0.0, 0.0));
	float N010 = Hash13(I + vec3(0.0, 1.0, 0.0));
	float N110 = Hash13(I + vec3(1.0, 1.0, 0.0));
	float N001 = Hash13(I + vec3(0.0, 0.0, 1.0));
	float N101 = Hash13(I + vec3(1.0, 0.0, 1.0));
	float N011 = Hash13(I + vec3(0.0, 1.0, 1.0));
	float N111 = Hash13(I + vec3(1.0, 1.0, 1.0));
	float NX00 = mix(N000, N100, F.x);
	float NX10 = mix(N010, N110, F.x);
	float NX01 = mix(N001, N101, F.x);
	float NX11 = mix(N011, N111, F.x);
	return mix(mix(NX00, NX10, F.y), mix(NX01, NX11, F.y), F.z);
}

// 两个八度的表面颗粒：金属是「细密机加工砂面」，塑料是「磨砂粉粒」，
// 都只调制粗糙度与极轻的明度，不改变材质底色。
float SurfaceGrain(vec3 P)
{
	return ValueNoise(P * 23.0) * 0.62 + ValueNoise(P * 67.0) * 0.38;
}

void main()
{
	vec3 N = normalize(vNormal);
	vec3 L = normalize(gView.uLightDir_KeyBrightness.xyz);
	vec3 V = normalize(gView.uCameraPos_Exposure.xyz - vWorldPos);
	vec3 H = normalize(L + V);
	float Exposure = max(gView.uCameraPos_Exposure.w, 0.01);
	float KeyBrightness = gView.uLightDir_KeyBrightness.w;

	// RGB 底部漫射光晕（vColor.rgb == 0）：纯发光叠加，不参与表面漫反射
	if(vKeyIndex >= 0 && vKeyIndex < 128 && dot(vColor.rgb, vec3(1.0)) < 0.005)
	{
		vec4 KeyRgba = gView.uKeyColor[vKeyIndex];
		vec3 LinearKey = pow(max(KeyRgba.rgb, vec3(0.0)), vec3(2.2));
		vec3 Glow = LinearKey * (KeyRgba.a * KeyBrightness * 1.25);
		vec3 MappedGlow = AcesFilm(Glow * Exposure);
		FragClr = vec4(pow(MappedGlow, vec3(1.0 / 2.2)), vColor.a);
		return;
	}

	vec3 Albedo = pow(max(vColor.rgb, vec3(0.0)), vec3(2.2));
	if(gPush.uUseAtlas != 0)
	{
		vec4 AtlasSample = texture(uAtlas, vUV);
		vec3 Legend = pow(max(AtlasSample.rgb, vec3(0.0)), vec3(2.2));
		Albedo = mix(Albedo, Legend, AtlasSample.a);
	}

	// 按材质 ID 解析金属度与粗糙度。每个材质带一个颗粒幅度 GrainAmt：
	// 0 表示完全光滑（桌面、导光板），金属是机加工砂面，塑料是注塑磨砂。
	float Metalness = 0.04;
	float Roughness = 0.58;
	float DiffuserGlow = 0.0;
	float GrainAmt = 0.0;
	if(vKeyIndex == -1) // MAT_CNC_CASE：CNC 铝合金机箱
	{
		Metalness = 0.88;
		Roughness = 0.26;
		GrainAmt = 0.05;
	}
	else if(vKeyIndex == -2) // MAT_BRASS
	{
		Metalness = 0.94;
		Roughness = 0.20;
		GrainAmt = 0.03;
	}
	else if(vKeyIndex == -3) // MAT_MATTE_RUBBER
	{
		Metalness = 0.02;
		Roughness = 0.90;
		GrainAmt = 0.02;
	}
	else if(vKeyIndex == -4) // MAT_DIFFUSER
	{
		Metalness = 0.05;
		Roughness = 0.32;
		DiffuserGlow = 0.85;
	}
	else if(vKeyIndex == -5) // MAT_PLATE
	{
		Metalness = 0.76;
		Roughness = 0.32;
		GrainAmt = 0.04;
	}
	else if(vKeyIndex == -6) // MAT_DESK_MAT
	{
		Metalness = 0.0;
		Roughness = 0.96;
	}
	else if(vKeyIndex == -7) // MAT_SOFT_TOUCH：类肤涂层（鼠标壳体与主键）
	{
		Metalness = 0.0;
		Roughness = 0.66;
		GrainAmt = 0.11;
	}
	else if(vKeyIndex == -8) // MAT_SATIN_PLASTIC：哑光注塑（鼠标侧键、底壳、底盘件）
	{
		Metalness = 0.03;
		Roughness = 0.46;
		GrainAmt = 0.06;
	}
	else if(vKeyIndex >= 0) // 磨砂 PBT 键帽
	{
		Roughness = 0.58;
		GrainAmt = 0.07;
	}

	// 表面颗粒：方向无关的哈希噪声。旧版用 sin(x*a+z*b) 叠乘做纹理，在平整大面
	// 上会按相位拍出等距斜条纹（金属漆面尤其明显），正是实机看到的「有条纹」。
	// 颗粒只调制粗糙度与极轻的明度，不改底色、不产生任何方向性。
	if(GrainAmt > 0.0)
	{
		const float Grain = SurfaceGrain(vWorldPos);
		Roughness = clamp(Roughness + (Grain - 0.5) * GrainAmt, 0.12, 0.95);
		Albedo *= 1.0 + (Grain - 0.5) * GrainAmt * 0.18;
	}

	vec3 F0 = mix(vec3(0.04), Albedo, Metalness);
	vec3 DiffuseAlbedo = Albedo * (1.0 - Metalness * 0.88);

	float NdotL = max(dot(N, L), 0.0);
	vec3 RimDir = normalize(vec3(-0.72, 0.45, -0.52));
	vec3 FillDir = normalize(vec3(0.75, 0.36, 0.54));
	float RimDiff = max(dot(N, RimDir), 0.0) * 0.28;
	float FillDiff = max(dot(N, FillDir), 0.0) * 0.22;

	vec3 Ambient = mix(gView.uGroundColor_Pad.xyz, gView.uSkyColor_SelectedKey.xyz, N.y * 0.5 + 0.5) * 0.48;
	vec3 Diffuse = gView.uLightColor_HoverKey.xyz * NdotL + vec3(0.55, 0.72, 1.0) * RimDiff + vec3(1.0, 0.90, 0.78) * FillDiff;

	float SpecExp = mix(96.0, 12.0, Roughness);
	float SpecNorm = (SpecExp + 8.0) * 0.032;
	float NdotH = max(dot(N, H), 0.0);
	vec3 DirectSpec = F0 * (pow(NdotH, SpecExp) * SpecNorm * NdotL) * gView.uLightColor_HoverKey.xyz;
	vec3 StudioSpec = StudioSoftboxReflect(N, V, Roughness, F0, gView.uSkyColor_SelectedKey.xyz, gView.uGroundColor_Pad.xyz);
	if(vKeyIndex == -6)
	{
		DirectSpec = vec3(0.0);
		StudioSpec = vec3(0.0);
	}

	int HoverKey = int(floor(gView.uLightColor_HoverKey.w + 0.5));
	int SelectedKey = int(floor(gView.uSkyColor_SelectedKey.w + 0.5));

	vec3 Emissive = Albedo * DiffuserGlow;
	if(vKeyIndex >= 0 && vKeyIndex < 128)
	{
		vec4 KeyRgba = gView.uKeyColor[vKeyIndex];
		vec3 LinearKey = pow(max(KeyRgba.rgb, vec3(0.0)), vec3(2.2));
		// 仅保留克制的键帽表面物理反光染色，杜绝把不透明 PBT 键帽烤成霓虹灯管
		float BounceScale = gPush.uUseAtlas != 0 ? 0.055 : 0.022;
		Emissive += LinearKey * (KeyRgba.a * KeyBrightness * BounceScale);
		if(vKeyIndex == SelectedKey)
			Emissive += vec3(0.05, 0.04, 0.015);
		else if(vKeyIndex == HoverKey)
			Emissive += vec3(0.035, 0.04, 0.05);
	}

	vec3 LinearColor = DiffuseAlbedo * (Ambient + Diffuse) + DirectSpec + StudioSpec + Emissive;
	vec3 Mapped = AcesFilm(LinearColor * Exposure);
	vec3 Srgb = pow(Mapped, vec3(1.0 / 2.2));
	FragClr = vec4(Srgb, vColor.a);
}
