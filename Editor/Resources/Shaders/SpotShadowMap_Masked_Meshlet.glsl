// SpotShadowMap_Masked from meshlets ("Mesh Shaders").
#version 460 core
#pragma stage : task

#extension GL_EXT_mesh_shader : require

#define MESHLET_SPOT_SHADOW
#include <ShadowMeshletTask.glslh>

#version 460 core
#pragma stage : mesh

#extension GL_EXT_mesh_shader : require

#define MESHLET_SPOT_SHADOW
#define MESHLET_CUTOUT
#include <ShadowMeshlet.glslh>

#version 460 core

#extension GL_EXT_nonuniform_qualifier : enable

#pragma stage : frag

#include <ShadowCutoutFragment.glslh>
