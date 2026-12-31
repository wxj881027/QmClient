uniform mat4x2 gPos;
#ifndef TW_ROUNDED_BATCH
#define TW_ROUNDED_BATCH 1
#endif
uniform vec4 gRoundedBatch[18 * TW_ROUNDED_BATCH];

noperspective out vec2 texCoord;
flat out int vBase;

void main()
{
#if TW_ROUNDED_BATCH == 1
	int Base = 0;
#else
	int Base = 18 * gl_InstanceID;
#endif
	vec2 TopLeft = gRoundedBatch[Base].xy;
	vec2 BottomRight = gRoundedBatch[Base + 17].zw;
	bool Right = gl_VertexID == 1 || gl_VertexID == 2;
	bool Bottom = gl_VertexID >= 2;
	vec2 Position = vec2(Right ? BottomRight.x : TopLeft.x, Bottom ? BottomRight.y : TopLeft.y);
	gl_Position = vec4(gPos * vec4(Position, 0.0, 1.0), 0.0, 1.0);
	texCoord = vec2(Right ? 1.0 : 0.0, Bottom ? 1.0 : 0.0);
	vBase = Base;
}
