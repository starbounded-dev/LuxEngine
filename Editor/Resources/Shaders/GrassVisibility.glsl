// Blade coverage comes entirely from the geometry.
#version 450 core
#pragma stage : vert
#include <GrassView.glslh>

void main()
{
	uint kind;
	float t, side, projected;
	vec3 derivative, across;
	vec4 view = GrassViewPosition(b_Blades.Data[gl_InstanceIndex], kind, t, side, derivative, across, projected);
	gl_Position = u_Camera.ProjectionMatrix * view;
}

#version 450 core
#pragma stage : frag

void main()
{
}
