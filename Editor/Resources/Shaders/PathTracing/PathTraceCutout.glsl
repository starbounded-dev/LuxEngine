// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#version 460 core
#pragma stage : comp
#extension GL_EXT_ray_query : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_samplerless_texture_functions : require

// Used when the viewport TLAS contains ordinary masked instances.
#define LUX_PATH_TRACE_CACHE
#include <PathTraceDispatch.glslh>
