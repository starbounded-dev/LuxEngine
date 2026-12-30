#version 460 core
#pragma stage : comp
#extension GL_EXT_ray_query : require
#extension GL_EXT_nonuniform_qualifier : require

#define LUX_RTGI_NRD
#define LUX_CLOUD_SKY_MAP
#include <RTGITraceCommon.glslh>
