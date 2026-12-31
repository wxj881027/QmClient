layout (location = 0) in vec2 inUv;
layout (location = 1) in vec4 inPos01;
layout (location = 2) in vec4 inPos23;
layout (location = 3) in vec4 inRing;
layout (location = 4) in vec4 inColor;

uniform mat4x2 gPos;

noperspective out vec2 TexCoord;
noperspective out vec4 Tint;
flat out vec4 Ring;

void main()
{
	vec4 Pair = inUv.y == 0.0 ? inPos01 : inPos23;
	vec2 Vertex = inUv.x == inUv.y ? Pair.xy : Pair.zw;
	gl_Position = vec4(gPos * vec4(Vertex, 0.0, 1.0), 0.0, 1.0);
	TexCoord = inUv;
	Tint = inColor;
	Ring = inRing;
}
