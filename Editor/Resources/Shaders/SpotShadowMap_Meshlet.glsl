// SpotShadowMap from meshlets ("Mesh Shaders").
#version 460 core
#pragma stage : task

#extension GL_EXT_mesh_shader : require

#define MESHLET_SPOT_SHADOW
#include <ShadowMeshletTask.glslh>

#version 460 core
#pragma stage : mesh

#extension GL_EXT_mesh_shader : require

#define MESHLET_SPOT_SHADOW
#include <ShadowMeshlet.glslh>

#version 460 core
#pragma stage : frag

void main()
{
}
