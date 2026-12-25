#version 450 core
#pragma stage:vert

#include <GBufferStaticVertex.glslh>

#version 450 core

#extension GL_EXT_nonuniform_qualifier : enable

#pragma stage : frag

// The feedback writes are side effects, which would otherwise make the GPU shade every hidden fragment before the depth
// test. These pipelines never write depth, so testing first gives the same image.
layout(early_fragment_tests) in;

#define LUX_VIRTUAL_TEXTURE_FEEDBACK
#include <GBufferStaticFragment.glslh>
