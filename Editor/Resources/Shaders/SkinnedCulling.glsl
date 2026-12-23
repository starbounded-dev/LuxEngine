// GPU visibility of animated meshes (SceneRenderer, GPU Animated Culling): per skinned draw, the camera,
// each directional cascade and the spot atlas. A visible target's indirect command gets its instances,
// and the mesh's skinning dispatch its groups, so a mesh nothing sees is neither skinned nor drawn.
#version 450 core
#pragma stage : comp

// Six planes per frustum (four cascades, then the spot tiles), then two uvec4 per draw:
//   [0] floatBits of the world bounding sphere
//   [1] x skinned mesh, y first command, z instances, w targets (bit 0 camera, 1-4 cascades, 5 spot,
//       8 skin even when unseen)
// Mirrors SceneRenderer::BuildSkinnedCulling.
layout(std430, set = 1, binding = 236) readonly buffer SkinnedCullData
{
	uvec4 Data[];
} r_Cull;

// Per skinned mesh: x the dispatch's groups (written here), y 1, z 1, w its groups when visible.
layout(std430, set = 1, binding = 237) buffer SkinnedDispatchArgs
{
	uvec4 Meshes[];
} b_Dispatch;

layout(std430, set = 1, binding = 4) buffer IndirectDrawCommands
{
	uint Data[];
} b_Commands;

layout(push_constant) uniform PushConstants
{
	mat4 ViewProjection;
	uint RecordBase;
	uint RecordCount;
	uint FrustumCullingEnabled;
	uint ShadowCullingEnabled;
	uint CascadeCount;
	uint SpotCount;
} u_PushConstants;

const uint SpotTarget = 5u;

vec4 NormalizePlane(vec4 plane)
{
	float lengthSq = dot(plane.xyz, plane.xyz);
	return lengthSq <= 0.0 ? plane : plane * inversesqrt(lengthSq);
}

// MeshCulling.glsl's camera test, so a draw it keeps in the G-buffer is skinned here.
bool IsInCamera(vec4 sphere)
{
	if (u_PushConstants.FrustumCullingEnabled == 0u)
		return true;

	mat4 vp = u_PushConstants.ViewProjection;
	vec4 planes[6];
	planes[0] = vec4(vp[0][3] + vp[0][0], vp[1][3] + vp[1][0], vp[2][3] + vp[2][0], vp[3][3] + vp[3][0]);
	planes[1] = vec4(vp[0][3] - vp[0][0], vp[1][3] - vp[1][0], vp[2][3] - vp[2][0], vp[3][3] - vp[3][0]);
	planes[2] = vec4(vp[0][3] + vp[0][1], vp[1][3] + vp[1][1], vp[2][3] + vp[2][1], vp[3][3] + vp[3][1]);
	planes[3] = vec4(vp[0][3] - vp[0][1], vp[1][3] - vp[1][1], vp[2][3] - vp[2][1], vp[3][3] - vp[3][1]);
	planes[4] = vec4(vp[0][2], vp[1][2], vp[2][2], vp[3][2]);
	planes[5] = vec4(vp[0][3] - vp[0][2], vp[1][3] - vp[1][2], vp[2][3] - vp[2][2], vp[3][3] - vp[3][2]);
	for (int i = 0; i < 6; i++)
	{
		vec4 plane = NormalizePlane(planes[i]);
		if (dot(plane.xyz, sphere.xyz) + plane.w < -sphere.w)
			return false;
	}
	return true;
}

bool IsInFrustum(uint frustum, vec4 sphere)
{
	for (uint i = 0u; i < 6u; i++)
	{
		vec4 plane = uintBitsToFloat(r_Cull.Data[frustum * 6u + i]);
		if (dot(plane.xyz, sphere.xyz) + plane.w < -sphere.w)
			return false;
	}
	return true;
}

layout(local_size_x = 64) in;
void main()
{
	uint index = gl_GlobalInvocationID.x;
	if (index >= u_PushConstants.RecordCount)
		return;

	vec4 sphere = uintBitsToFloat(r_Cull.Data[u_PushConstants.RecordBase + index * 2u]);
	uvec4 draw = r_Cull.Data[u_PushConstants.RecordBase + index * 2u + 1u];
	uint mesh = draw.x;
	uint targets = draw.w;
	bool visible = (targets & 0x100u) != 0u;

	bool cullShadows = u_PushConstants.ShadowCullingEnabled != 0u;
	for (uint target = 0u; target <= SpotTarget; target++)
	{
		if ((targets & (1u << target)) == 0u)
			continue;

		bool seen = false;
		if (target == 0u)
			seen = IsInCamera(sphere);
		else if (target < SpotTarget)
			// shortcut: no tiny-caster cull for skinned casters; add it if distant crowds cost in far cascades.
			seen = target - 1u < u_PushConstants.CascadeCount && (!cullShadows || IsInFrustum(target - 1u, sphere));
		else
		{
			seen = !cullShadows && u_PushConstants.SpotCount > 0u;
			for (uint spot = 0u; cullShadows && !seen && spot < u_PushConstants.SpotCount; spot++)
				seen = IsInFrustum(4u + spot, sphere);
		}

		if (seen)
		{
			visible = true;
			atomicMax(b_Commands.Data[(draw.y + target) * 5u + 1u], draw.z);
		}
	}

	if (visible)
		atomicMax(b_Dispatch.Meshes[mesh].x, b_Dispatch.Meshes[mesh].w);
}
