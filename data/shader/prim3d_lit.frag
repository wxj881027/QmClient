uniform vec3 uCameraPos;
uniform vec3 uLightDir;
uniform vec3 uLightColor;
uniform vec3 uSkyColor;
uniform vec3 uGroundColor;
uniform float uExposure;
uniform float uKeyBrightness;
uniform int uHoverKey;
uniform int uSelectedKey;
uniform int uUseAtlas;
uniform sampler2D uAtlas;
uniform vec4 uKeyColor[128];

in vec3 vWorldPos;
in vec3 vNormal;
in vec2 vUV;
in vec4 vColor;
flat in int vKeyIndex;

out vec4 FragClr;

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
	vec3 L = normalize(uLightDir);
	vec3 V = normalize(uCameraPos - vWorldPos);
	vec3 H = normalize(L + V);

	vec3 Albedo = pow(max(vColor.rgb, vec3(0.0)), vec3(2.2));
	if(uUseAtlas != 0)
	{
		vec4 AtlasSample = texture(uAtlas, vUV);
		vec3 Legend = pow(max(AtlasSample.rgb, vec3(0.0)), vec3(2.2));
		Albedo = mix(Albedo, Legend, AtlasSample.a);
	}

	float NdotL = max(dot(N, L), 0.0);
	vec3 Ambient = mix(uGroundColor, uSkyColor, N.y * 0.5 + 0.5) * 0.55;
	vec3 Diffuse = uLightColor * NdotL;
	float Spec = pow(max(dot(N, H), 0.0), 48.0) * 0.35 * step(0.005, dot(vColor.rgb, vec3(1.0)));

	vec3 Emissive = vec3(0.0);
	if(vKeyIndex >= 0 && vKeyIndex < 128)
	{
		vec4 KeyRgba = uKeyColor[vKeyIndex];
		Emissive = KeyRgba.rgb * (KeyRgba.a * uKeyBrightness);
		if(vKeyIndex == uSelectedKey)
			Emissive += vec3(0.18, 0.28, 0.45);
		else if(vKeyIndex == uHoverKey)
			Emissive += vec3(0.10, 0.12, 0.16);
	}

	vec3 LinearColor = Albedo * (Ambient + Diffuse) + vec3(Spec) + Emissive;
	vec3 Mapped = AcesFilm(LinearColor * max(uExposure, 0.01));
	vec3 Srgb = pow(Mapped, vec3(1.0 / 2.2));
	FragClr = vec4(Srgb, vColor.a);
}
