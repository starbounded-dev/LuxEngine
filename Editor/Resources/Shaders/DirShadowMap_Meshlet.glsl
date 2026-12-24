// DirShadowMap from meshlets ("Mesh Shaders").
#version 460 core
#pragma stage : task

#extension GL_EXT_mesh_shader : require

#include <ShadowMeshletTask.glslh>

#version 460 core
#pragma stage : mesh

#extension GL_EXT_mesh_shader : require

#include <ShadowMeshlet.glslh>

#version 460 core
#pragma stage : frag

void main()
{
}
