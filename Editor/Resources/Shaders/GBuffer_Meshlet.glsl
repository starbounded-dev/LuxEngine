// G-buffer, mesh-shader path ("Mesh Shaders" in the renderer options): GBuffer_Static from meshlets.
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

#include <GBufferStaticFragment.glslh>
