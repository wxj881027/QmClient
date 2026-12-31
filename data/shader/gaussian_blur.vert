noperspective out vec2 texCoord;

void main()
{
	bool right = gl_VertexID == 1 || gl_VertexID == 2;
	bool top = gl_VertexID >= 2;
	gl_Position = vec4(right ? 1.0 : -1.0, top ? 1.0 : -1.0, 0.0, 1.0);
	texCoord = vec2(right ? 1.0 : 0.0, top ? 1.0 : 0.0);
}
