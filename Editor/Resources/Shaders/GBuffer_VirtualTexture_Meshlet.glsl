// GBuffer_Meshlet with virtual texture feedback, as GBuffer_VirtualTexture is to GBuffer_Static.
#version 460 core
#pragma stage : task

#extension GL_EXT_mesh_shader : require

#include <MeshletCameraTask.glslh>

#version 460 core
#pragma stage : mesh

#extension GL_EXT_mesh_shader : require

#include <GBufferMeshlet.glslh>

#version 460 core

#extension GL_EXT_nonuniform_qualifier : enable

#pragma stage : frag

#define LUX_VIRTUAL_TEXTURE_FEEDBACK
#include <GBufferStaticFragment.glslh>
