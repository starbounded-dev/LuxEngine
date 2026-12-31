#version 450 core
#pragma stage : vert

layout(location = 0) in vec3 a_Position;
layout(location = 1) in vec2 a_TexCoord;

void main()
{
	gl_Position = vec4(a_Position.xy, 0.0, 1.0);
}

#version 450 core
#pragma stage : frag
#extension GL_EXT_samplerless_texture_functions : require

// The water surface into the scene depth, so later passes sort against it.
layout(set = 1, binding = 335) uniform texture2D u_WaterSurfaceDepth;

void main()
{
	const float depth = texelFetch(u_WaterSurfaceDepth, ivec2(gl_FragCoord.xy), 0).r;
	if (depth <= 0.0)
		discard;
	gl_FragDepth = depth;
}
