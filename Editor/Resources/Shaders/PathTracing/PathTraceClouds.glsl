// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#version 460 core
#pragma stage : comp
#extension GL_EXT_ray_query : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_samplerless_texture_functions : require
#extension GL_EXT_control_flow_attributes : require

// Used while the scene has a cloud and no cutout; PathTraceCloudsCutout.glsl otherwise. No radiance cache, which only
// the fast mode uses. Cutout support is most of a kernel's first compile, so scenes without it do not pay for it.
#define LUX_PATH_TRACE_OPAQUE_ONLY
#define LUX_CLOUDS
#include <PathTraceDispatch.glslh>
