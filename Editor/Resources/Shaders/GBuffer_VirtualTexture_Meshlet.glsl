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

// The feedback writes are side effects, which would otherwise make the GPU shade every hidden fragment before the depth
// test. These pipelines never write depth, so testing first gives the same image.
layout(early_fragment_tests) in;

#define LUX_VIRTUAL_TEXTURE_FEEDBACK
#include <GBufferStaticFragment.glslh>
