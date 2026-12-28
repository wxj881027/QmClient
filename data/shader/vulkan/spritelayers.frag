#version 450
#extension GL_ARB_separate_shader_objects : enable

#ifndef TW_TEXTURE_SLOTS
#define TW_TEXTURE_SLOTS 3
#endif

layout(set = 1, binding = 0) uniform sampler2D tex0;
layout(set = 2, binding = 0) uniform sampler2D tex1;
layout(set = 3, binding = 0) uniform sampler2D tex2;
#if TW_TEXTURE_SLOTS >= 5
layout(set = 4, binding = 0) uniform sampler2D tex3;
layout(set = 5, binding = 0) uniform sampler2D tex4;
#endif
#if TW_TEXTURE_SLOTS >= 7
layout(set = 6, binding = 0) uniform sampler2D tex5;
layout(set = 7, binding = 0) uniform sampler2D tex6;
#endif

layout(location = 0) noperspective in vec2 texCoord;
#ifdef TW_MATERIAL_GRID
layout(location = 1) noperspective in vec4 tint;
#else
layout(location = 1) flat in vec4 tint;
#endif
layout(location = 2) flat in int slot;
layout(location = 0) out vec4 FragClr;

void main()
{
	// 在分支外求导，保持纹理缩放级别，兼容不支持非一致描述符索引的设备。
	vec2 dx = dFdx(texCoord);
	vec2 dy = dFdy(texCoord);
	vec4 color;
	switch(slot)
	{
	case 1: color = textureGrad(tex1, texCoord, dx, dy); break;
	case 2: color = textureGrad(tex2, texCoord, dx, dy); break;
#if TW_TEXTURE_SLOTS >= 5
	case 3: color = textureGrad(tex3, texCoord, dx, dy); break;
	case 4: color = textureGrad(tex4, texCoord, dx, dy); break;
#endif
#if TW_TEXTURE_SLOTS >= 7
	case 5: color = textureGrad(tex5, texCoord, dx, dy); break;
	case 6: color = textureGrad(tex6, texCoord, dx, dy); break;
#endif
	default: color = textureGrad(tex0, texCoord, dx, dy); break;
	}
	#ifdef TW_MATERIAL_GRID
	color *= tint;
	FragClr = vec4(clamp(color.rgb, 0.0, 1.0), color.a);
#else
	FragClr = color * tint;
#endif
}
