// Basic Texture Shader

#version 450 core
#pragma stage : vert

layout(location = 0) in vec3 a_Position;
layout(location = 1) in vec4 a_Color;
layout(location = 2) in vec2 a_TexCoord;
layout(location = 3) in float a_TexIndex;
layout(location = 4) in float a_TilingFactor;

layout (std140, set = 1, binding = 0) uniform Camera
{
	mat4 u_ViewProjection;
};

layout (push_constant) uniform Transform
{
	mat4 Transform;
} u_Renderer;

struct VertexOutput
{
	vec4 Color;
	vec2 TexCoord;
	float TilingFactor;
};

layout (location = 0) out VertexOutput Output;
layout (location = 5) out flat float TexIndex;

void main()
{
	Output.Color = a_Color;
	Output.TexCoord = a_TexCoord;
	TexIndex = a_TexIndex;
	Output.TilingFactor = a_TilingFactor;
	gl_Position = u_ViewProjection * u_Renderer.Transform * vec4(a_Position, 1.0);
}

#version 450 core
#pragma stage : frag

#include <Samplers.glslh>

#include <GlassMask.glslh>

layout(location = 0) out vec4 color;

struct VertexOutput
{
	vec4 Color;
	vec2 TexCoord;
	float TilingFactor;
};

layout (location = 0) in VertexOutput Input;
layout (location = 5) in flat float TexIndex;

layout (set = 0, binding = 0) uniform texture2D u_Textures[32];

void main()
{
	// A negative tiling factor asks for nearest-neighbour sampling (a sprite's Point Filter).
	vec2 uv = Input.TexCoord * abs(Input.TilingFactor);
	vec4 texel = Input.TilingFactor < 0.0
		? texture(sampler2D(u_Textures[int(TexIndex)], r_PointSampler), uv)
		: SampleDefault(u_Textures[int(TexIndex)], uv);
	color = texel * Input.Color;
	color.a *= GlassTransmittance();
	// Discard to avoid depth write
	if (color.a == 0.0)
		discard;
}