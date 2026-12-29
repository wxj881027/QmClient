layout (location = 0) in vec2 inVertex;
layout (location = 1) in vec2 inVertexTexCoord;
layout (location = 2) in vec4 inVertexColor;

uniform mat4x2 gPos;

#ifndef TW_SPRITE_VECTORS
#define TW_SPRITE_VECTORS 228
#endif

#ifdef TW_SPRITE_COLORS
uniform vec4 gColoredSprites[TW_SPRITE_VECTORS];
flat out vec4 spriteColor;
#else
uniform vec4 gRSP[TW_SPRITE_VECTORS];
#endif
uniform vec2 gCenter;

noperspective out vec2 texCoord;
noperspective out vec4 vertColor;

void main()
{
#ifdef TW_SPRITE_COLORS
	vec4 sprite = gColoredSprites[gl_InstanceID * 2];
	spriteColor = gColoredSprites[gl_InstanceID * 2 + 1];
#else
	vec4 sprite = gRSP[gl_InstanceID];
#endif
	vec2 FinalPos = vec2(inVertex.xy);
	if(sprite.w != 0.0)
	{
		float X = FinalPos.x - gCenter.x;
		float Y = FinalPos.y - gCenter.y;
		
		FinalPos.x = X * cos(sprite.w) - Y * sin(sprite.w) + gCenter.x;
		FinalPos.y = X * sin(sprite.w) + Y * cos(sprite.w) + gCenter.y;
	}
	
	FinalPos.x *= sprite.z;
	FinalPos.y *= sprite.z;
		
	FinalPos.x += sprite.x;
	FinalPos.y += sprite.y;

	gl_Position = vec4(gPos * vec4(FinalPos, 0.0, 1.0), 0.0, 1.0);
	texCoord = inVertexTexCoord;
	vertColor = inVertexColor;
}
