layout (location = 0) in vec2 inVertex;
layout (location = 1) in vec2 inVertexTexCoord;
layout (location = 2) in vec4 inVertexColor;

uniform mat4x2 gPos;

out vec2 vTexCoord;
out vec4 vTint;
out vec2 vWorldPos;

void main()
{
	gl_Position = vec4(gPos * vec4(inVertex, 0.0, 1.0), 0.0, 1.0);
	vTexCoord = inVertexTexCoord.xy;
	vTint = inVertexColor;
	vWorldPos = inVertex;
}
