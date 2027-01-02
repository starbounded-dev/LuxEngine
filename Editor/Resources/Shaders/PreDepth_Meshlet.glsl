// Pre-depth, mesh-shader path (VK_EXT_mesh_shader).
//
// The task stage culls meshlets (frustum + backface cone) and the mesh stage
// expands the survivors into triangles. Replaces vertex-pipeline draws for
// static meshes when "Mesh Shaders" is enabled in the renderer options.
//
// Set 0 is the per-mesh meshlet data (bound by MeshSource::RT_GetOrCreateMeshletBindingSet):
//   binding 0 = meshlet descriptors, 1 = meshlet vertex indices,
//   binding 2 = packed meshlet triangles, 3 = the shared render vertex buffer.

#version 460 core
#pragma stage : task

#extension GL_EXT_mesh_shader : require

#include <MeshletCameraTask.glslh>

#version 460 core
#pragma stage : mesh

#extension GL_EXT_mesh_shader : require

#include <Buffers.glslh>
#include <MeshletVertex.glslh>
#include <Sway.glslh>

// The GBuffer pass depth-tests with Equal against this pass's output, so the
// position math must match the vertex-pipeline shaders bit-for-bit: same
// two-step expression as GBuffer_Static/PreDepth, with gl_Position invariant.
out gl_MeshPerVertexEXT
{
	invariant vec4 gl_Position;
} gl_MeshVerticesEXT[];

// What the fragment stage's alpha test needs, as PreDepth.glsl's vertex stage outputs it.
layout(location = 0) out vec2 OutputTexCoord[];
layout(location = 1) flat out uint OutputObjectIndex[];
layout(location = 2) out vec3 OutputViewPosition[];
layout(location = 3) out vec3 OutputWorldPosition[];
layout(location = 4) out vec3 OutputNormal[];
layout(location = 5) out mat3 OutputWorldNormals[];

void main()
{
	const MeshletData meshlet = r_Meshlets.Data[i_Payload.MeshletIndices[gl_WorkGroupID.x]];
	const uint vertexCount = meshlet.Counts.z;

	SetMeshOutputsEXT(vertexCount, meshlet.Counts.w);

	const mat4 transform = GetInstanceTransform(i_Payload.ObjectIndex);

	for (uint i = gl_LocalInvocationIndex; i < vertexCount; i += 64u)
	{
		const uint vertexIndex = r_MeshletVertices.Data[meshlet.Counts.x + i];
		const vec4 restPosition = transform * vec4(MeshletPosition(vertexIndex), 1.0);
		vec4 worldPosition = LuxSway(i_Payload.ObjectIndex, transform[3].xyz, restPosition);
		gl_MeshVerticesEXT[i].gl_Position = u_Camera.ViewProjectionMatrix * worldPosition;

		// The UVs GBuffer_Static samples, or the two passes discard different texels.
		OutputTexCoord[i] = MeshletTexCoord(vertexIndex);
		OutputObjectIndex[i] = i_Payload.ObjectIndex;
		OutputViewPosition[i] = vec3(u_Camera.ViewMatrix * worldPosition);
		const mat3 worldFrame = LuxSwayFrame(i_Payload.ObjectIndex, transform[3].xyz, restPosition.xyz,
			LuxWorldTangentFrame(mat3(transform), MeshletTangentFrame(vertexIndex)));
		OutputWorldPosition[i] = worldPosition.xyz;
		OutputNormal[i] = worldFrame[2];
		OutputWorldNormals[i] = worldFrame;
	}

	MeshletEmitTriangles(meshlet);
}

#version 460 core

// Samplers.glslh indexes the bindless material texture array with nonuniformEXT; every shader
// that samples it declares the extension itself (the headers do not).
#extension GL_EXT_nonuniform_qualifier : enable

#pragma stage : frag

#include <Buffers.glslh>
#include <MaterialScene.glslh>
#include <Samplers.glslh>
#include <MaterialCutout.glslh>
#include <LODFade.glslh>

// Tested at every sample, not once a pixel, or MSAA cannot smooth a cut-out edge (no effect with one sample).
layout(location = 0) sample in vec2 InputTexCoord;
layout(location = 1) flat in uint InputObjectIndex;
layout(location = 2) in vec3 InputViewPosition;
layout(location = 3) in vec3 InputWorldPosition;
layout(location = 4) in vec3 InputNormal;
layout(location = 5) in mat3 InputWorldNormals;

// Must stay identical to GBuffer_Static's and PreDepth's GetMaterialMipBias: the passes have to
// sample the same mip, or they discard different fragments and the G-buffer fails its depth-equal test.
float GetMaterialMipBias()
{
	float mipBias = u_RendererData.TextureMipBias;
	if (u_RendererData.EnableDistanceMipBias)
	{
		float distanceToCamera = length(InputViewPosition);
		float biasRange = max(u_RendererData.DistanceMipBiasEnd - u_RendererData.DistanceMipBiasStart, 1.0);
		float distanceFactor = clamp((distanceToCamera - u_RendererData.DistanceMipBiasStart) / biasRange, 0.0, 1.0);
		mipBias += distanceFactor * u_RendererData.DistanceMipBiasMax;
	}
	return mipBias;
}

// Cutout materials discard here as in PreDepth.glsl, or they punch full depth and occlude whatever
// is behind the transparent parts of the texture.
void main()
{
	LuxDiscardLODFade(GetInstanceLODFade(InputObjectIndex));

	GPUMaterial gpuMaterial = GetGPUMaterialForObject(InputObjectIndex);
	if (GetGPUMaterialAlphaMode(gpuMaterial, GPU_MATERIAL_ALPHA_OPAQUE) != GPU_MATERIAL_ALPHA_MASKED)
		return;

	const float faceSign = gl_FrontFacing ? 1.0 : -1.0;
	float alpha = LuxMaterialCutoutOpacity(gpuMaterial, InputTexCoord, InputWorldPosition, InputNormal * faceSign,
		InputWorldNormals * faceSign, InputObjectIndex, GetMaterialMipBias());
	if (alpha < GetGPUMaterialAlphaCutoff(gpuMaterial, 0.5))
		discard;
}
