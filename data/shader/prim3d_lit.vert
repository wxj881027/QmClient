layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec4 inColor;
layout(location = 4) in float inKeyIndex;

uniform mat4 uViewProj;
uniform mat4 uModel;
uniform float uPressScale;
uniform float uKeyPress[128];

out vec3 vWorldPos;
out vec3 vNormal;
out vec2 vUV;
out vec4 vColor;
flat out int vKeyIndex;

void main()
{
	int KeyIdx = int(floor(inKeyIndex + 0.5));
	vec3 LocalPos = inPos;
	if(KeyIdx >= 0 && KeyIdx < 128)
		LocalPos.y -= uKeyPress[KeyIdx] * uPressScale;

	vec4 WorldPos = uModel * vec4(LocalPos, 1.0);
	vWorldPos = WorldPos.xyz;
	vNormal = normalize(mat3(uModel) * inNormal);
	vUV = inUV;
	vColor = inColor;
	vKeyIndex = KeyIdx;
	gl_Position = uViewProj * WorldPos;
}
