layout (location = 0) in vec2 inVertex;
layout (location = 1) in vec2 inVertexTexCoord;
layout (location = 2) in vec4 inVertexColor;

uniform mat4x2 gPos;

out vec2 vTexCoord;
flat out int vPacked;
out vec2 vWorldPos;

void main()
{
	gl_Position = vec4(gPos * vec4(inVertex, 0.0, 1.0), 0.0, 1.0);
	vTexCoord = inVertexTexCoord.xy;
	ivec3 Bytes = ivec3(inVertexColor.rgb * 255.0 + 0.5);
	vPacked = Bytes.r | (Bytes.g << 8) | (Bytes.b << 16);
	vWorldPos = inVertex;
}
