#version 450
#extension GL_ARB_separate_shader_objects : enable

layout(set = 1, binding = 0) uniform sampler2D tex0;

layout(location = 0) noperspective in vec2 texCoord;
layout(location = 1) noperspective in vec4 vertColor;
layout(location = 0) out vec4 FragClr;

void main()
{
	vec4 color = texture(tex0, texCoord) * vertColor;
	FragClr = vec4(clamp(color.rgb, 0.0, 1.0), color.a);
}
