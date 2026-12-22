// -------------------------------------------------
// -- Lux path tracer (editor reference renderer) --
// -------------------------------------------------
//
// Unidirectional path tracer over a TLAS using ray queries (GL_EXT_ray_query), one pixel per
// invocation, accumulating a running mean in an RGBA32F image and writing the HDR result to an
// RGBA16F image the renderer copies into scene colour. Opt-in (SceneRendererOptions::EnablePathTracer);
// editor-only; see docs/GI_PLAN.md.
//
// The shared kernel estimates direct light and continues paths with BSDF sampling. It reads the
// scene environment and material table, including bindless textures. Scenes with cutout instances
// select PathTraceCutout.glsl instead.
//
#version 460 core
#pragma stage : comp
#extension GL_EXT_ray_query : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_samplerless_texture_functions : require

#define LUX_PATH_TRACE_OPAQUE_ONLY
#define LUX_PATH_TRACE_CACHE
#include <PathTraceDispatch.glslh>
