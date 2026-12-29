// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#version 460 core
#pragma stage : comp
#extension GL_EXT_ray_query : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_samplerless_texture_functions : require
#extension GL_EXT_control_flow_attributes : require

// Used while the scene has a cloud. Handles cutouts too; no radiance cache, which only the fast mode uses.
#define LUX_CLOUDS
#include <PathTraceDispatch.glslh>
