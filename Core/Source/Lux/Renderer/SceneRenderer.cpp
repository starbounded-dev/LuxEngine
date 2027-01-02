// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "DrawDistance.h"
#include "Lux/Renderer/RayTracing/PathTraceQuality.h"
#include "Lux/Core/Hash.h"
#include "SceneRenderer.h"
#include "Lux/Renderer/RayTracing/PathTraceLights.h"

#include "Lux/Renderer/Renderer.h"
#include "Lux/Renderer/Renderer2D.h"
#include "Lux/Renderer/RenderScene.h"
#include "Lux/Renderer/Exposure.h"
#include "Lux/Renderer/TextureStreamingCache.h"
#include "Lux/Renderer/Shader.h"
#include "Lux/Core/Application.h"
#include "Lux/Core/Math/Frustum.h"
#include "Lux/Asset/AssetManager.h"
#include "Lux/Asset/AssetManager/EditorAssetManager.h"
#include "Lux/Project/Project.h"
#include "Lux/Renderer/RHI/RHIShader.h"
#include "Lux/Renderer/RHI/RHIDevice.h"
#include "Lux/Scene/Components.h"


// SMAA's precomputed lookup tables ship as headers in the reference implementation
// (github.com/iryoku/smaa, MIT) rather than as loadable assets. They are optional: without
// them SMAA reports itself unavailable and the renderer behaves exactly as it did before.
// Path is relative to this file so dropping the headers in needs no premake change.
#if __has_include("../../../vendor/smaa/AreaTex.h") && __has_include("../../../vendor/smaa/SearchTex.h")
	#include "../../../vendor/smaa/AreaTex.h"
	#include "../../../vendor/smaa/SearchTex.h"
	#define LUX_HAS_SMAA_TEXTURES 1
#endif

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace Lux {

	struct SceneRenderer::VirtualTextureFeedbackState : RefCounted
	{
		std::vector<NRIBuffer> Readbacks;             // render thread, one per frame slot
		std::vector<uint64_t> FrameGenerations;      // render thread
		std::mutex Mutex;
		std::vector<uint32_t> Words;
		uint64_t Generation = 0;
		uint64_t Sequence = 0;
		bool AllocationFailed = false;
	};

	// Push-constant layout that every mesh-draw shader in this engine expects.
	// Must match the first four fields of the mesh draw push_constant blocks.
	// Material data for scene geometry lives in GPUScene/GPUMaterials.
	struct MeshDrawPushConstants
	{
		uint32_t ObjectIndexBase = 0; // first index into ObjectIndexes SSBO
		uint32_t LightIndex = 0; // shadow cascade index (0 = single cascade)
		uint32_t BoneTransformBase = 0; // unused (no animation)
		uint32_t BoneTransformStride = 0; // unused
	};

	namespace
	{
		// splitmix64's finalizer: an even spread for hashes that are summed (order-independent sets).
		uint64_t MixHash(uint64_t value)
		{
			value ^= value >> 30;
			value *= 0xbf58476d1ce4e5b9ull;
			value ^= value >> 27;
			value *= 0x94d049bb133111ebull;
			value ^= value >> 31;
			return value;
		}

		uint64_t HashCombine(uint64_t seed, uint64_t value)
		{
			return seed ^ (value + 0x9e3779b97f4a7c15ull + (seed << 6) + (seed >> 2));
		}

		uint64_t HashFloat(float value)
		{
			uint32_t bits = 0;
			std::memcpy(&bits, &value, sizeof(float));
			return bits;
		}

		uint64_t HashVec3(uint64_t seed, const glm::vec3& value)
		{
			seed = HashCombine(seed, HashFloat(value.x));
			seed = HashCombine(seed, HashFloat(value.y));
			seed = HashCombine(seed, HashFloat(value.z));
			return seed;
		}

		uint64_t HashVec4(uint64_t seed, const glm::vec4& value)
		{
			seed = HashCombine(seed, HashFloat(value.x));
			seed = HashCombine(seed, HashFloat(value.y));
			seed = HashCombine(seed, HashFloat(value.z));
			seed = HashCombine(seed, HashFloat(value.w));
			return seed;
		}

		uint64_t SortKeyFromRef(const void* object)
		{
			return reinterpret_cast<uint64_t>(object);
		}

		// MeshCulling.glsl's push constants, for both its dispatches: edit both together.
		struct MeshCullingPushConstants
		{
			glm::mat4 ViewProjection;
			glm::vec4 HZBUVFactorAndViewportSize;
			uint32_t DrawCount = 0;
			uint32_t FrustumCullingEnabled = 1;
			uint32_t OcclusionCullingEnabled = 0;
			uint32_t NumDepthMips = 1;
			float DepthBias = 0.001f;
			float BoundsScale = 1.05f;
			uint32_t LODEnabled = 0;
			uint32_t EarlyPass = 0;
			glm::vec4 CameraPositionAndLODScale{ 0.0f };
		};
		static_assert(sizeof(MeshCullingPushConstants) == 128, "MeshCulling.glsl push constants");

		constexpr uint32_t TransientGPUSceneInstanceFlag = 0x80000000u;
		constexpr uint32_t TransientGPUSceneInstanceMask = ~TransientGPUSceneInstanceFlag;
		constexpr uint32_t TransientRenderMaterialFlag = 0x80000000u;
		constexpr uint32_t TransientRenderMaterialMask = ~TransientRenderMaterialFlag;
		constexpr uint32_t TransientGPUTextureFlag = 0x80000000u;
		constexpr uint32_t TransientGPUTextureMask = ~TransientGPUTextureFlag;
		// The bindless texture table's size: MaterialScene.glslh's cap, clamped to the device.
		// The last 16 slots of the table are the traced mesh particles' textures (c_MaxParticleTextures).
		uint32_t MaxGPUTextureSceneTextures() { return BindlessTextureTable::GetCapacity() - 16; }

		uint32_t EncodeTransientGPUSceneInstanceIndex(uint32_t index)
		{
			LUX_CORE_ASSERT((index & TransientGPUSceneInstanceFlag) == 0, "Transient GPUScene instance index overflow");
			return TransientGPUSceneInstanceFlag | index;
		}

		bool IsTransientGPUSceneInstanceIndex(uint32_t index)
		{
			return (index & TransientGPUSceneInstanceFlag) != 0;
		}

		uint32_t DecodeTransientGPUSceneInstanceIndex(uint32_t index)
		{
			return index & TransientGPUSceneInstanceMask;
		}

		RenderMaterialID EncodeTransientRenderMaterialIndex(uint32_t index)
		{
			LUX_CORE_ASSERT((index & TransientRenderMaterialFlag) == 0, "Transient material index overflow");
			return TransientRenderMaterialFlag | index;
		}

		bool IsTransientRenderMaterialID(RenderMaterialID materialID)
		{
			return (materialID & TransientRenderMaterialFlag) != 0;
		}

		uint32_t DecodeTransientRenderMaterialIndex(RenderMaterialID materialID)
		{
			return materialID & TransientRenderMaterialMask;
		}

		GPUTextureIndex EncodeTransientGPUTextureIndex(uint32_t index)
		{
			LUX_CORE_ASSERT((index & TransientGPUTextureFlag) == 0, "Transient GPU texture index overflow");
			return TransientGPUTextureFlag | index;
		}

		bool IsTransientGPUTextureIndex(GPUTextureIndex textureIndex)
		{
			return (textureIndex & TransientGPUTextureFlag) != 0;
		}

		uint32_t DecodeTransientGPUTextureIndex(GPUTextureIndex textureIndex)
		{
			return textureIndex & TransientGPUTextureMask;
		}

		void WriteGPUSceneTransformRows(glm::vec4 (&rows)[3], const glm::mat4& transform)
		{
			rows[0] = { transform[0][0], transform[1][0], transform[2][0], transform[3][0] };
			rows[1] = { transform[0][1], transform[1][1], transform[2][1], transform[3][1] };
			rows[2] = { transform[0][2], transform[1][2], transform[2][2], transform[3][2] };
		}

		GPUSceneInstanceData BuildTransientGPUSceneInstanceData(const glm::mat4& transform, const glm::vec4& boundsSphere, uint32_t submeshIndex, RenderMaterialID materialID)
		{
			GPUSceneInstanceData data;
			WriteGPUSceneTransformRows(data.TransformRows, transform);
			WriteGPUSceneTransformRows(data.PreviousTransformRows, transform);
			data.BoundsSphere = boundsSphere;
			data.Metadata = glm::uvec4(InvalidRenderPrimitiveID, submeshIndex, materialID, (uint32_t)GPUSceneInstanceFlags::Visible);
			return data;
		}

		bool IsFiniteVec4(const glm::vec4& value)
		{
			return std::isfinite(value.x)
				&& std::isfinite(value.y)
				&& std::isfinite(value.z)
				&& std::isfinite(value.w);
		}

		bool IsFiniteTransformRows(const glm::vec4 (&rows)[3])
		{
			return IsFiniteVec4(rows[0]) && IsFiniteVec4(rows[1]) && IsFiniteVec4(rows[2]);
		}

		uint32_t ResolveGPUSceneDebugMode(SceneRenderer::DebugViewMode mode)
		{
			switch (mode)
			{
				case SceneRenderer::DebugViewMode::GPUScenePrimitiveID: return 1;
				case SceneRenderer::DebugViewMode::GPUSceneMaterialIndex: return 2;
				case SceneRenderer::DebugViewMode::GPUSceneObjectID: return 3;
				case SceneRenderer::DebugViewMode::GPUSceneBounds: return 4;
				case SceneRenderer::DebugViewMode::GPUSceneMotion: return 5;
				case SceneRenderer::DebugViewMode::GPUMaterialTextureValidity: return 6;
				case SceneRenderer::DebugViewMode::GPUMaterialAlphaMode: return 7;
				case SceneRenderer::DebugViewMode::GPUMaterialRoughness: return 8;
				case SceneRenderer::DebugViewMode::GPUMaterialMetalness: return 9;
				case SceneRenderer::DebugViewMode::GPUMaterialMissing: return 10;
				default: return 0;
			}
		}

		uint32_t ResolveGBufferDebugMode(SceneRenderer::DebugViewMode mode)
		{
			switch (mode)
			{
				case SceneRenderer::DebugViewMode::GBufferBaseColor: return 1;
				case SceneRenderer::DebugViewMode::GBufferNormal: return 2;
				case SceneRenderer::DebugViewMode::GBufferMetalRough: return 3;
				case SceneRenderer::DebugViewMode::GBufferMaterialID:
				case SceneRenderer::DebugViewMode::GPUSceneMaterialIndex: return 4;
				case SceneRenderer::DebugViewMode::GBufferObjectID:
				case SceneRenderer::DebugViewMode::GPUScenePrimitiveID:
				case SceneRenderer::DebugViewMode::GPUSceneObjectID: return 5;
				case SceneRenderer::DebugViewMode::DeferredLighting: return 6;
				case SceneRenderer::DebugViewMode::GPUMaterialTextureValidity: return 7;
				case SceneRenderer::DebugViewMode::GPUMaterialAlphaMode: return 8;
				case SceneRenderer::DebugViewMode::GPUMaterialRoughness: return 9;
				case SceneRenderer::DebugViewMode::GPUMaterialMetalness: return 10;
				case SceneRenderer::DebugViewMode::GPUMaterialMissing: return 11;
				default: return 0;
			}
		}

		bool UsesGBufferDebugPass(SceneRenderer::DebugViewMode mode)
		{
			return ResolveGBufferDebugMode(mode) != 0;
		}

		glm::vec3 NormalizeOrFallback(const glm::vec3& value, const glm::vec3& fallback)
		{
			const float lengthSquared = glm::dot(value, value);
			if (lengthSquared <= 0.000001f)
				return fallback;

			return value * glm::inversesqrt(lengthSquared);
		}

		Ref<TextureCube> GetEnvironmentRadianceMap(const Ref<Environment>& environment)
		{
			return environment && environment->RadianceMap ? environment->RadianceMap : Renderer::GetBlackCubeTexture();
		}

		Ref<TextureCube> GetEnvironmentIrradianceMap(const Ref<Environment>& environment)
		{
			return environment && environment->IrradianceMap ? environment->IrradianceMap : Renderer::GetBlackCubeTexture();
		}

		AssetHandle GetStaticMeshKeyHandle(const Ref<StaticMesh>& staticMesh)
		{
			if (!staticMesh)
				return 0;

			return staticMesh->Handle ? staticMesh->Handle : staticMesh->GetMeshSource();
		}

		glm::vec4 CalculateWorldBoundsSphere(const AABB& localBounds, const glm::mat4& transform)
		{
			const BoundingSphere localSphere = localBounds.ToBoundingSphere();
			const glm::vec3 worldCenter = glm::vec3(transform * glm::vec4(localSphere.Center, 1.0f));
			const float maxScale = glm::max(
				glm::length(glm::vec3(transform[0])),
				glm::max(glm::length(glm::vec3(transform[1])), glm::length(glm::vec3(transform[2]))));

			return { worldCenter, localSphere.Radius * maxScale };
		}

		uint32_t AlignUp(uint32_t value, uint32_t alignment)
		{
			if (alignment == 0)
				return value;

			return ((value + alignment - 1u) / alignment) * alignment;
		}

		uint32_t DivideRoundUp(uint32_t value, uint32_t divisor)
		{
			return divisor == 0 ? value : (value + divisor - 1u) / divisor;
		}

		glm::uvec2 DivideRoundUp(const glm::uvec2& value, uint32_t divisor)
		{
			return { DivideRoundUp(value.x, divisor), DivideRoundUp(value.y, divisor) };
		}

		SceneRendererOptions::RenderResolutionScaleMode SanitizeRenderResolutionScaleMode(uint32_t mode)
		{
			if (mode > static_cast<uint32_t>(SceneRendererOptions::RenderResolutionScaleMode::Custom))
				return SceneRendererOptions::RenderResolutionScaleMode::Native;

			return static_cast<SceneRendererOptions::RenderResolutionScaleMode>(mode);
		}

		QualityPreset SanitizeQualityPreset(uint32_t preset)
		{
			// Custom is a legal stored value (a hand-edited category), so the valid range
			// runs to Custom, not Cinematic.
			if (preset > static_cast<uint32_t>(QualityPreset::Custom))
				return QualityPreset::Medium;

			return static_cast<QualityPreset>(preset);
		}

		SceneRendererOptions::EffectResolutionScale SanitizeEffectResolutionScale(uint32_t scale)
		{
			switch (scale)
			{
				case static_cast<uint32_t>(SceneRendererOptions::EffectResolutionScale::Full):
				case static_cast<uint32_t>(SceneRendererOptions::EffectResolutionScale::Half):
				case static_cast<uint32_t>(SceneRendererOptions::EffectResolutionScale::Quarter):
					return static_cast<SceneRendererOptions::EffectResolutionScale>(scale);
				default:
					return SceneRendererOptions::EffectResolutionScale::Half;
			}
		}

		template<typename TInput>
		void SetRenderPassInputIfValid(Ref<RenderPass> renderPass, std::string_view name, TInput&& input)
		{
			if (renderPass && renderPass->IsInputValid(name))
				renderPass->SetInput(name, std::forward<TInput>(input));
		}

		// Point-light shadows: one spot-atlas tile per cube face, in the order PointShadowFace
		// (ShadowMapping.glslh) selects them. 2 * atan(1 / 0.9) is a little over 90 degrees, so the face
		// picked by the major axis lands in [0.05, 0.95] of its tile and filter taps stay inside it.
		constexpr float k_PointShadowFaceFOV = 1.67596244f;
		constexpr float k_PointShadowNearPlane = 0.1f;

		// Rect and disk area-light shadows (ComputeAreaLightShadowFrustum): one spot-atlas tile, a
		// 120-degree cone across the shape's short side. The long side's FOV follows from the aspect, capped at 160 degrees
		// (tan(80) / tan(60) = 3.274); receivers outside the cone are unshadowed.
		constexpr float k_AreaShadowConeAngle = 2.09439510f; // 120 degrees
		constexpr float k_AreaShadowMaxAspect = 3.274f;
		// The near plane sits just in front of the emitter, so a fixture behind or flush with it casts nothing.
		constexpr float k_AreaShadowNearMargin = 0.01f;
		constexpr float k_AreaShadowMinNearPlane = 0.02f;
		// Sphere and tube shadows: six cube faces like a point light, the near plane at this times the radius.
		constexpr float k_AreaShadowCubeNearScale = 1.05f;

		// Clustered light culling slices depth exponentially from the near plane, which must be
		// positive. An orthographic camera's near plane can be zero or negative (SceneCamera
		// defaults to -1); fragments in front of this floor all land in the first slice.
		constexpr float k_MinClusterNearPlane = 0.01f;
		const glm::vec3 k_PointShadowFaceDirections[6] = {
			{ 1.0f, 0.0f, 0.0f }, { -1.0f, 0.0f, 0.0f },
			{ 0.0f, 1.0f, 0.0f }, { 0.0f, -1.0f, 0.0f },
			{ 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f, -1.0f } };
		const glm::vec3 k_PointShadowFaceUps[6] = {
			{ 0.0f, 1.0f, 0.0f }, { 0.0f, 1.0f, 0.0f },
			{ 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f, -1.0f },
			{ 0.0f, 1.0f, 0.0f }, { 0.0f, 1.0f, 0.0f } };

		bool IsFlatAreaLight(const AreaLight& light)
		{
			return light.Shape == static_cast<uint32_t>(AreaLightShape::Rect) || light.Shape == static_cast<uint32_t>(AreaLightShape::Disk);
		}

		// Atlas tiles a shadowed area light takes, in the order its shader reads them (LTC_AreaLightShadow).
		uint32_t GetAreaLightShadowTileCount(const AreaLight& light)
		{
			if (!IsFlatAreaLight(light))
				return 6;
			return (light.Flags & AreaLightTwoSided) != 0 ? 2u : 1u;
		}

		SceneRendererOptions::ShadowResolutionTier SanitizeShadowResolutionTier(uint32_t tier)
		{
			if (tier > static_cast<uint32_t>(SceneRendererOptions::ShadowResolutionTier::Tier_8K))
				return SceneRendererOptions::ShadowResolutionTier::Tier_4K;

			return static_cast<SceneRendererOptions::ShadowResolutionTier>(tier);
		}

		SceneRendererOptions::ShadowFilterMode SanitizeShadowFilterMode(uint32_t mode)
		{
			switch (mode)
			{
				case static_cast<uint32_t>(SceneRendererOptions::ShadowFilterMode::TunedPCF):
				case static_cast<uint32_t>(SceneRendererOptions::ShadowFilterMode::PCSS):
				case static_cast<uint32_t>(SceneRendererOptions::ShadowFilterMode::Hybrid):
					return static_cast<SceneRendererOptions::ShadowFilterMode>(mode);
				default:
					return SceneRendererOptions::ShadowFilterMode::Hybrid;
			}
		}

		uint32_t SanitizeActiveShadowCascadeCount(uint32_t count)
		{
			return glm::clamp(count, 1u, SceneRenderer::ShadowCascadeCount);
		}

		SceneRendererOptions::SSRQualityPreset SanitizeSSRQualityPreset(uint32_t quality)
		{
			switch (quality)
			{
				case static_cast<uint32_t>(SceneRendererOptions::SSRQualityPreset::Full):
				case static_cast<uint32_t>(SceneRendererOptions::SSRQualityPreset::HalfBilateral):
				case static_cast<uint32_t>(SceneRendererOptions::SSRQualityPreset::QuarterDebug):
					return static_cast<SceneRendererOptions::SSRQualityPreset>(quality);
				default:
					return SceneRendererOptions::SSRQualityPreset::HalfBilateral;
			}
		}

		SceneRendererOptions::EffectResolutionScale GetSSRQualityResolutionScale(SceneRendererOptions::SSRQualityPreset quality)
		{
			switch (SanitizeSSRQualityPreset(static_cast<uint32_t>(quality)))
			{
				case SceneRendererOptions::SSRQualityPreset::Full:
					return SceneRendererOptions::EffectResolutionScale::Full;
				case SceneRendererOptions::SSRQualityPreset::QuarterDebug:
					return SceneRendererOptions::EffectResolutionScale::Quarter;
				case SceneRendererOptions::SSRQualityPreset::HalfBilateral:
				default:
					return SceneRendererOptions::EffectResolutionScale::Half;
			}
		}

		uint32_t GetEffectResolutionDivisor(SceneRendererOptions::EffectResolutionScale scale)
		{
			return static_cast<uint32_t>(SanitizeEffectResolutionScale(static_cast<uint32_t>(scale)));
		}

		glm::uvec2 GetScaledExtent(const glm::uvec2& fullExtent, SceneRendererOptions::EffectResolutionScale scale)
		{
			const uint32_t divisor = GetEffectResolutionDivisor(scale);
			const glm::uvec2 extent = DivideRoundUp(fullExtent, divisor);
			return { glm::max(1u, extent.x), glm::max(1u, extent.y) };
		}

		uint32_t ResolveShadowResolutionTier(uint32_t tier)
		{
			constexpr std::array<uint32_t, 4> resolutions = { 1024u, 2048u, 4096u, 8192u };
			return resolutions[glm::min(tier, (uint32_t)resolutions.size() - 1u)];
		}

		float ResolveShadowDistance(float perLightDistance, float fallbackDistance)
		{
			const float resolved = perLightDistance > 0.0f ? perLightDistance : fallbackDistance;
			return glm::max(0.1f, resolved);
		}

		float CalculateLightLuminance(const glm::vec3& radiance)
		{
			return glm::dot(glm::max(radiance, glm::vec3(0.0f)), glm::vec3(0.2126f, 0.7152f, 0.0722f));
		}

		// Size is deduced, never written out: a std::array<T, N> initialised with fewer than
		// N elements is legal and silently value-initialises the tail to nullptr. Those nulls
		// reach ResetProfilingData, which stores them as PassProfile::Name, and the next
		// GetOrCreatePassProfile strcmps against a null pointer. Removing a pass from this
		// list without also editing the count is exactly how that happened once already.
		constexpr auto s_ProfiledSceneRendererPasses = std::to_array<const char*>({
			"ShadowMapPass",
			"ShadowRestoreDepth",
			"ShadowDrawMoving",
			"ShadowDrawCombined",
			"SpotShadowMapPass",
			"MeshCullingPass",
			"PreDepthPass",
			"VisibilityDepth",
			"VisibilityResolve",
			"VisibilityCopy",
			"HZB",
			"PreIntegration",
			"ClusterBuildPass",
			"ClusterLightCullingPass",
			"SkyboxPass",
			"GeometryPass",
			"GTAO",
			"GTAO-Denoise",
			"AOComposite",
			"PreConvolution",
			"SSR",
			"SSRComposite",
			"RTReflectionsPass",
			"RTReflectionsDenoise",
			"RTGITrace",
			"RTGIFilter",
			"RTGIUpscale",
			"RTBLASBuild",
			"RTBLASRefit",
			"RTTLASBuild",
			"RTTLASRefit",
			"RTPathTrace",
			"RTPathTraceReproject",
			"RTPathTraceResolve",
			"RTShadowsPass",
			"RTVisibilityFilter",
			"RTCausticsPass",
			"RTCausticPhotons",
			"RTCausticResolve",
			"HeightFog",
			"VolumetricFogSunMap", "VolumetricFogSkyMap", "Water", "WaterDepth",
			"VolumetricFogFar",
			"VolumetricFogMaterial",
			"VolumetricFogScatter",
			"VolumetricFogIntegrate",
			"VolumetricFogApply",
			"ReSTIRDI",
			"JumpFlood",
			"BloomCompute",
			"CompositePass",
			"JumpFloodComposite",
			"GridPass",
			"Renderer2D",
			"DOF",
			"SMAA",
			// CPU stages (RecordStageCPUProfile)
			"RenderSceneSync",
			"SubmitRenderScene",
			"FlushDrawList"
		});

		uint32_t NextPowerOfTwo(uint32_t value)
		{
			if (value <= 1)
				return 1;

			value--;
			value |= value >> 1;
			value |= value >> 2;
			value |= value >> 4;
			value |= value >> 8;
			value |= value >> 16;
			return value + 1;
		}
	}

	// The apex sits behind the emitter, by the distance that puts the short side's edges on the cone, so
	// the whole surface is inside the frustum (HDRP's area-light shadow frustum). The tile's vertical axis
	// is the short side.
	AreaLightShadowFrustum ComputeAreaLightShadowFrustum(const AreaLight& light)
	{
		const float halfRight = glm::length(light.HalfRight);
		const float halfUp = glm::length(light.HalfUp);
		const float halfShort = glm::max(glm::min(halfRight, halfUp), 1e-4f);
		const float halfLong = glm::max(halfRight, halfUp);
		const glm::vec3 emitDirection = -glm::normalize(glm::cross(light.HalfRight, light.HalfUp));
		const glm::vec3 shortAxis = halfUp <= halfRight ? light.HalfUp / glm::max(halfUp, 1e-6f) : light.HalfRight / glm::max(halfRight, 1e-6f);

		AreaLightShadowFrustum frustum;
		frustum.EmitterDepth = halfShort / glm::tan(0.5f * k_AreaShadowConeAngle);
		const float aspect = glm::clamp(halfLong / halfShort, 1.0f, k_AreaShadowMaxAspect);
		const glm::vec3 apex = light.Position - emitDirection * frustum.EmitterDepth;
		const glm::mat4 view = glm::lookAt(apex, apex + emitDirection, shortAxis);
		const float nearPlane = glm::max(frustum.EmitterDepth + k_AreaShadowNearMargin, k_AreaShadowMinNearPlane);
		const float farPlane = glm::max(frustum.EmitterDepth + light.Range, 2.0f * nearPlane);
		frustum.ViewProjection = glm::perspective(k_AreaShadowConeAngle, aspect, nearPlane, farPlane) * view;
		return frustum;
	}

	// ─────────────────────────────────────────────────────────────────────────
	// Construction / destruction
	// ─────────────────────────────────────────────────────────────────────────

	SceneRenderer::SceneRenderer(Ref<Scene> scene, SceneRendererSpecification specification)
		: m_Scene(scene), m_Specification(specification)
	{
		ApplySceneRayTracingSettings();
		Init();
		if (m_Scene)
			RefreshLightmap();
	}

	SceneRenderer::~SceneRenderer()
	{
		Shutdown();
	}

	void SceneRenderer::Shutdown()
	{
		// Ref<> handles GPU resource lifetimes automatically.
	}

	void SceneRenderer::SetScene(Ref<Scene> scene)
	{
		LUX_CORE_ASSERT(!m_Active, "Cannot change scene while rendering");
		if (m_Scene != scene)
		{
			m_ShadowDrawTrial = {};
			m_FrameRayTracingInstances = nullptr;
			m_RayTracingInstancePool = {};
		}
		m_Scene = scene;
		ApplySceneRayTracingSettings();
		m_ClearGIProbes |= m_GIProbesActive;
		if (m_LightmapRects)
			RefreshLightmap();
	}

	static_assert(PathTraceQuality::k_Presets[PathTraceQuality::k_Default].MaxBounces == ScenePathTracingSettings{}.MaxBounces
		&& PathTraceQuality::k_Presets[PathTraceQuality::k_Default].TargetSamples == ScenePathTracingSettings{}.TargetSamples
		&& PathTraceQuality::k_Presets[PathTraceQuality::k_Default].FireflyClamp == ScenePathTracingSettings{}.FireflyClamp
		&& ScenePathTracingSettings{}.Quality == PathTraceQuality::k_Default,
		"the default path tracing preset must be today's defaults");

	void SceneRenderer::ApplySceneRayTracingSettings()
	{
		const auto settings = m_Scene ? m_Scene->GetPathTracingSettings() : ScenePathTracingSettings{};
		m_Options.EnablePathTracer = settings.Enabled;
		m_Options.PathTracerMaxBounces = settings.MaxBounces;
		m_Options.PathTracerTargetSamples = settings.TargetSamples;
		m_Options.PathTracerReconstruction = settings.RayReconstruction;
		m_Options.PathTracerReconstructionMode = settings.ReconstructionMode;
		m_Options.PathTracerReconstructionSamples = settings.ReconstructionSamples;
		m_Options.PathTracerFireflyClamp = settings.FireflyClamp;
		m_Options.PathTracerQuality = settings.Quality;
		// A named tier wins over stray values (a hand-edited file): the three fields are exactly the preset's.
		if (settings.Quality < PathTraceQuality::k_PresetCount)
		{
			const PathTraceQuality::Values& preset = PathTraceQuality::k_Presets[settings.Quality];
			m_Options.PathTracerMaxBounces = preset.MaxBounces;
			m_Options.PathTracerTargetSamples = preset.TargetSamples;
			m_Options.PathTracerFireflyClamp = preset.FireflyClamp;
		}
		m_Options.PathTracerResetCounter++;
		const auto gi = m_Scene ? m_Scene->GetRayTracedGISettings() : SceneRayTracedGISettings{};
		m_Options.EnableRTGI = gi.Enabled;
		m_Options.RTGINRD = gi.UseNRD;
		m_Options.RTGIRadianceCascades = gi.RadianceCascades;
		static_cast<SceneRayTracingSettings&>(m_Options) = m_Scene ? m_Scene->GetRayTracingSettings() : SceneRayTracingSettings{};
	}

	void SceneRenderer::InitOptions()
	{
		using namespace Tiering::Renderer;

		const auto& tiering = m_Specification.Tiering;
		m_RendererDataUB.SoftShadows = tiering.ShadowQuality == ShadowQualitySetting::High;
		m_Options.SoftShadows = m_RendererDataUB.SoftShadows;
		m_Options.EnableGTAO = false;

		if (tiering.EnableAO && tiering.AOType == AmbientOcclusionTypeSetting::GTAO)
		{
			switch (tiering.AOQuality)
			{
				case AmbientOcclusionQualitySetting::High:
					m_Options.EnableGTAO = true;
					m_Options.GTAOResolutionScale = SceneRendererOptions::EffectResolutionScale::Half;
					m_GTAODataCB.ResolutionScale = 2;
					break;
				case AmbientOcclusionQualitySetting::Ultra:
					m_Options.EnableGTAO = true;
					m_Options.GTAOResolutionScale = SceneRendererOptions::EffectResolutionScale::Full;
					m_GTAODataCB.ResolutionScale = 1;
					break;
				case AmbientOcclusionQualitySetting::None:
					break;
			}
		}

		m_Options.EnableSSR = false;
		switch (tiering.SSRQuality)
		{
			case SSRQualitySetting::Medium:
				m_Options.EnableSSR = true;
				m_Options.SSRQuality = SceneRendererOptions::SSRQualityPreset::HalfBilateral;
				m_Options.SSRResolutionScale = GetSSRQualityResolutionScale(m_Options.SSRQuality);
				m_SSROptions.HalfRes = true;
				m_SSROptions.ResolutionScale = 2;
				break;
			case SSRQualitySetting::High:
				m_Options.EnableSSR = true;
				m_Options.SSRQuality = SceneRendererOptions::SSRQualityPreset::Full;
				m_Options.SSRResolutionScale = GetSSRQualityResolutionScale(m_Options.SSRQuality);
				m_SSROptions.HalfRes = false;
				m_SSROptions.ResolutionScale = 1;
				break;
			case SSRQualitySetting::Off:
				break;
		}

		m_BloomSettings.Enabled = tiering.EnableBloom;

		if (Ref<Project> project = Project::GetActive())
			ApplyProjectSettings(project->GetConfig().SceneRenderer);

		UpdateGTAOData();
	}

	QualityPreset& RendererQualityCategories::Get(QualityCategory category)
	{
		switch (category)
		{
			case QualityCategory::Shadows:          return Shadows;
			case QualityCategory::AmbientOcclusion: return AmbientOcclusion;
			case QualityCategory::Reflections:      return Reflections;
			case QualityCategory::AntiAliasing:     return AntiAliasing;
			case QualityCategory::Textures:         return Textures;
			case QualityCategory::ResolutionScale:  return ResolutionScale;
			case QualityCategory::PostProcessing:   return PostProcessing;
			case QualityCategory::Atmosphere:       return Atmosphere;
			default: break;
		}

		LUX_CORE_VERIFY(false, "Unhandled QualityCategory");
		return Shadows;
	}

	QualityPreset RendererQualityCategories::Get(QualityCategory category) const
	{
		return const_cast<RendererQualityCategories*>(this)->Get(category);
	}

	void RendererQualityCategories::SetAll(QualityPreset level)
	{
		for (uint32_t i = 0; i < static_cast<uint32_t>(QualityCategory::COUNT); ++i)
			Get(static_cast<QualityCategory>(i)) = level;
	}

	QualityPreset RendererQualityCategories::Unified() const
	{
		const QualityPreset first = Get(static_cast<QualityCategory>(0));
		for (uint32_t i = 1; i < static_cast<uint32_t>(QualityCategory::COUNT); ++i)
		{
			if (Get(static_cast<QualityCategory>(i)) != first)
				return QualityPreset::Custom;
		}

		return first;
	}

	const char* QualityPresetToDisplayString(QualityPreset preset)
	{
		switch (preset)
		{
			case QualityPreset::Low:       return "Low";
			case QualityPreset::Medium:    return "Medium";
			case QualityPreset::High:      return "High";
			case QualityPreset::Ultra:     return "Ultra";
			case QualityPreset::Cinematic: return "Cinematic";
			case QualityPreset::Custom:    return "Custom";
		}

		return "Unknown";
	}

	const char* QualityCategoryToDisplayString(QualityCategory category)
	{
		switch (category)
		{
			case QualityCategory::Shadows:          return "Shadows";
			case QualityCategory::AmbientOcclusion: return "Ambient Occlusion";
			case QualityCategory::Reflections:      return "Reflections";
			case QualityCategory::AntiAliasing:     return "Anti-Aliasing";
			case QualityCategory::Textures:         return "Textures";
			case QualityCategory::ResolutionScale:  return "Resolution Scale";
			case QualityCategory::PostProcessing:   return "Post-Processing";
			case QualityCategory::Atmosphere:       return "Atmosphere";
			default: break;
		}

		return "Unknown";
	}

	// ─────────────────────────────────────────────────────────────────────────
	// Per-category quality
	//
	// Each applier writes every field it owns, for every tier, so a tier is fully
	// described by reading its own branch - no field silently carries over from
	// whichever tier happened to be applied before. Categories own disjoint fields,
	// which is what lets them be mixed freely.
	// ─────────────────────────────────────────────────────────────────────────

	void SceneRenderer::ApplyShadowQuality(QualityPreset level)
	{
		if (level == QualityPreset::Custom)
			return;

		// Shared across tiers; only the fields listed per-tier below differ.
		m_Options.SoftShadows = true;
		m_Options.ShadowCascadeSplitLambda = 0.82f;
		m_Options.ShadowFilter = SceneRendererOptions::ShadowFilterMode::Hybrid;
		m_Options.ShadowPCFRadiusTexels = 1.25f;
		m_Options.SpotShadowPCFRadiusTexels = 1.5f;
		m_Options.ShadowFade = 25.0f;
		m_Options.ShadowBlockerSamples = 16;
		m_Options.ShadowFilterSamples = 24;

		switch (level)
		{
			case QualityPreset::Low:
				m_Options.SoftShadows = false;
				m_Options.ShadowBlockerSamples = 8;
				m_Options.ShadowFilterSamples = 12;
				m_Options.ActiveShadowCascadeCount = 2;
				m_Options.ShadowFilter = SceneRendererOptions::ShadowFilterMode::TunedPCF;
				m_Options.DirectionalPCSSCascadeCount = 0;
				m_Options.ShadowPCFRadiusTexels = 1.0f;
				m_Options.SpotShadowPCFRadiusTexels = 1.0f;
				m_Options.ShadowResolution = SceneRendererOptions::ShadowResolutionTier::Tier_1K;
				m_Options.MaxShadowDistance = 100.0f;
				m_Options.ShadowFade = 15.0f;
				break;
			case QualityPreset::Medium:
				m_Options.ActiveShadowCascadeCount = 3;
				m_Options.DirectionalPCSSCascadeCount = 1;
				m_Options.ShadowResolution = SceneRendererOptions::ShadowResolutionTier::Tier_2K;
				m_Options.MaxShadowDistance = 150.0f;
				break;
			case QualityPreset::High:
				m_Options.ActiveShadowCascadeCount = 3;
				m_Options.DirectionalPCSSCascadeCount = 1;
				// 2K + soft shadows as the realtime default; a 4-layer 4K array costs
				// ~268 MB and a lot of shadow-render bandwidth. Ultra raises to 4K.
				m_Options.ShadowResolution = SceneRendererOptions::ShadowResolutionTier::Tier_2K;
				m_Options.MaxShadowDistance = 200.0f;
				break;
			case QualityPreset::Ultra:
				m_Options.ActiveShadowCascadeCount = 4;
				m_Options.DirectionalPCSSCascadeCount = 2;
				m_Options.ShadowFilterSamples = 32;
				m_Options.ShadowPCFRadiusTexels = 1.5f;
				m_Options.SpotShadowPCFRadiusTexels = 1.75f;
				m_Options.ShadowResolution = SceneRendererOptions::ShadowResolutionTier::Tier_4K;
				m_Options.MaxShadowDistance = 300.0f;
				break;
			case QualityPreset::Cinematic:
				m_Options.ActiveShadowCascadeCount = 4;
				m_Options.DirectionalPCSSCascadeCount = 2;
				m_Options.ShadowBlockerSamples = 32;
				m_Options.ShadowFilterSamples = 32;
				m_Options.ShadowPCFRadiusTexels = 1.75f;
				m_Options.SpotShadowPCFRadiusTexels = 2.0f;
				// Deliberately 2K, not 8K: an 8K directional atlas is a large per-frame
				// shadow-pass cost for little visible gain at typical scene scale. Users
				// who want more can set the resolution by hand, which moves this category
				// to Custom and stops the tier overwriting it - which is exactly what the
				// old single-preset path got wrong.
				m_Options.ShadowResolution = SceneRendererOptions::ShadowResolutionTier::Tier_2K;
				m_Options.MaxShadowDistance = 450.0f;
				m_Options.ShadowFade = 50.0f;
				break;
			default:
				break;
		}
	}

	void SceneRenderer::SetGridSettings(const GridSettings& settings)
	{
		m_GridSettings = settings;
		for (glm::vec4* color : { &m_GridSettings.XAxisColor, &m_GridSettings.ZAxisColor, &m_GridSettings.MinorColor, &m_GridSettings.MajorColor })
			*color = glm::clamp(*color, glm::vec4(0.0f), glm::vec4(1.0f));
		m_GridSettings.CellSize = std::clamp(m_GridSettings.CellSize, 0.001f, 1000.0f);
		m_GridSettings.FadeDistance = std::clamp(m_GridSettings.FadeDistance, 1.0f, 100000.0f);
		m_GridSettings.AxisLineWidth = std::clamp(m_GridSettings.AxisLineWidth, 0.5f, 10.0f);
		m_GridSettings.MinorLineWidth = std::clamp(m_GridSettings.MinorLineWidth, 0.5f, 10.0f);
		m_GridSettings.MajorLineWidth = std::clamp(m_GridSettings.MajorLineWidth, 0.5f, 10.0f);

		if (!m_GridMaterial)
			return;

		m_GridMaterial->Set("u_Settings.XAxisColor", m_GridSettings.XAxisColor);
		m_GridMaterial->Set("u_Settings.ZAxisColor", m_GridSettings.ZAxisColor);
		m_GridMaterial->Set("u_Settings.MinorColor", m_GridSettings.MinorColor);
		m_GridMaterial->Set("u_Settings.MajorColor", m_GridSettings.MajorColor);
		m_GridMaterial->Set("u_Settings.BaseCellSize", m_GridSettings.CellSize);
		m_GridMaterial->Set("u_Settings.FadeDistance", m_GridSettings.FadeDistance);
		m_GridMaterial->Set("u_Settings.AxisLineWidthPx", m_GridSettings.AxisLineWidth);
		m_GridMaterial->Set("u_Settings.MinorLineWidthPx", m_GridSettings.MinorLineWidth);
		m_GridMaterial->Set("u_Settings.MajorLineWidthPx", m_GridSettings.MajorLineWidth);
	}

	void SceneRenderer::UpdateShadowKernel(uint32_t blockerSamples, uint32_t filterSamples)
	{
		blockerSamples = std::clamp(blockerSamples, 1u, ShadowKernelSize);
		filterSamples = std::clamp(filterSamples, 1u, ShadowKernelSize);
		if (blockerSamples == m_RendererDataUB.ShadowBlockerSampleCount
			&& filterSamples == m_RendererDataUB.ShadowFilterSampleCount
			&& m_RendererDataUB.ShadowKernel[0] != glm::vec4(0.0f))
			return;

		// A Vogel (golden-angle) disk per count: n points cover the unit disk evenly for any n, and
		// each set is built for its own count, so a lower tier is a coarser disk, not a clipped one.
		constexpr float goldenAngle = 2.39996323f;
		auto vogelTap = [](uint32_t index, uint32_t count)
			{
				const float radius = std::sqrt((static_cast<float>(index) + 0.5f) / static_cast<float>(count));
				const float angle = static_cast<float>(index) * goldenAngle;
				return glm::vec2(radius * std::cos(angle), radius * std::sin(angle));
			};

		for (uint32_t i = 0; i < ShadowKernelSize; i++)
		{
			const glm::vec2 filterTap = i < filterSamples ? vogelTap(i, filterSamples) : glm::vec2(0.0f);
			const glm::vec2 blockerTap = i < blockerSamples ? vogelTap(i, blockerSamples) : glm::vec2(0.0f);
			m_RendererDataUB.ShadowKernel[i] = glm::vec4(filterTap, blockerTap);
		}
		m_RendererDataUB.ShadowBlockerSampleCount = blockerSamples;
		m_RendererDataUB.ShadowFilterSampleCount = filterSamples;
	}

	void SceneRenderer::ApplyAmbientOcclusionQuality(QualityPreset level)
	{
		if (level == QualityPreset::Custom)
			return;

		m_Options.EnableGTAO = true;
		m_Options.GTAOBentNormals = false;
		m_Options.GTAONoisePasses = 1;
		// NEVER enabled by a tier. Temporal accumulation reprojects last frame's AO, which
		// smears ghosting behind anything that moves. Cost is paid with spatial denoise
		// passes and full-resolution AO instead - see the denoise counts below.

		switch (level)
		{
			case QualityPreset::Low:
				m_Options.EnableGTAO = false;
				m_Options.GTAOResolutionScale = SceneRendererOptions::EffectResolutionScale::Half;
				m_Options.GTAODenoisePasses = 0;
				m_Options.GTAOSliceCount = 1;
				m_Options.GTAOStepsPerSlice = 2;
				break;
			case QualityPreset::Medium:
				m_Options.GTAOResolutionScale = SceneRendererOptions::EffectResolutionScale::Half;
				m_Options.GTAODenoisePasses = 2;
				m_Options.GTAOSliceCount = 2;
				m_Options.GTAOStepsPerSlice = 2;
				break;
			case QualityPreset::High:
				m_Options.GTAOResolutionScale = SceneRendererOptions::EffectResolutionScale::Full;
				// 3 rather than 2: with temporal accumulation off, spatial denoising is the
				// only thing cleaning up GTAO's noise. More passes only smear the detail.
				m_Options.GTAODenoisePasses = 3;
				m_Options.GTAOSliceCount = 3;
				m_Options.GTAOStepsPerSlice = 3;
				break;
			case QualityPreset::Ultra:
				m_Options.GTAOBentNormals = true;
				m_Options.GTAOResolutionScale = SceneRendererOptions::EffectResolutionScale::Full;
				m_Options.GTAODenoisePasses = 3;
				m_Options.GTAONoisePasses = 2;
				m_Options.GTAOSliceCount = 9;
				m_Options.GTAOStepsPerSlice = 3;
				break;
			case QualityPreset::Cinematic:
				m_Options.GTAOBentNormals = true;
				m_Options.GTAOResolutionScale = SceneRendererOptions::EffectResolutionScale::Full;
				m_Options.GTAODenoisePasses = 3;
				m_Options.GTAONoisePasses = 3;
				m_Options.GTAOSliceCount = 9;
				m_Options.GTAOStepsPerSlice = 3;
				break;
			default:
				break;
		}
	}

	void SceneRenderer::ApplyReflectionQuality(QualityPreset level)
	{
		if (level == QualityPreset::Custom)
			return;

		m_Options.EnableSSR = true;
		// NEVER enabled by a tier. Reprojected reflections ghost badly on moving geometry
		// and on the camera cut. Ray count carries the quality instead.
		m_SSROptions.Brightness = 1.0f;
		m_SSROptions.DepthTolerance = 0.8f;

		switch (level)
		{
			case QualityPreset::Low:
				m_Options.EnableSSR = false;
				m_Options.SSRQuality = SceneRendererOptions::SSRQualityPreset::HalfBilateral;
				m_SSROptions.MaxSteps = 32;
				break;
			case QualityPreset::Medium:
				m_Options.SSRQuality = SceneRendererOptions::SSRQualityPreset::HalfBilateral;
				m_SSROptions.MaxSteps = 48;
				break;
			case QualityPreset::High:
				m_Options.SSRQuality = SceneRendererOptions::SSRQualityPreset::Full;
				m_SSROptions.MaxSteps = 70;
				break;
			case QualityPreset::Ultra:
				m_Options.SSRQuality = SceneRendererOptions::SSRQualityPreset::Full;
				m_SSROptions.MaxSteps = 96;
				break;
			case QualityPreset::Cinematic:
				m_Options.SSRQuality = SceneRendererOptions::SSRQualityPreset::Full;
				m_SSROptions.MaxSteps = 128;
				break;
			default:
				break;
		}
	}

	void SceneRenderer::ApplyAntiAliasingQuality(QualityPreset level)
	{
		if (level == QualityPreset::Custom)
			return;

		// NOTE: the previous single-preset path did not touch anti-aliasing at all, so
		// SMAA stayed at whatever the project last saved regardless of tier. Tiers now
		// drive it, which is a deliberate behaviour change.
		//
		// SMAA 1x only - never T2x, and never TAA. Both jitter the projection and resolve
		// against reprojected history, which is precisely the ghosting/smearing this engine
		// refuses to ship. SMAA 1x is purely spatial: it analyses edges within the current
		// frame and cannot smear.
		//
		// MSAASamples is intentionally NOT owned here: it is an expensive opt-in that
		// interacts with the deferred path, so it stays a manual choice.
		m_Options.SMAALocalContrastAdaptationFactor = 2.0f;

		switch (level)
		{
			case QualityPreset::Low:
				m_Options.EnableSMAA = false;
				m_Options.SMAAThreshold = 0.1f;
				break;
			case QualityPreset::Medium:
				m_Options.EnableSMAA = true;
				m_Options.SMAAThreshold = 0.1f;
				break;
			case QualityPreset::High:
			case QualityPreset::Ultra:
			case QualityPreset::Cinematic:
				m_Options.EnableSMAA = true;
				// Lower threshold catches more edges - the spatial way to buy quality,
				// since the temporal route is off the table.
				m_Options.SMAAThreshold = 0.05f;
				break;
			default:
				break;
		}
	}

	void SceneRenderer::ApplyTextureQuality(QualityPreset level)
	{
		if (level == QualityPreset::Custom)
			return;

		m_Options.EnableDistanceMipBias = true;

		// No temporal filter resolves what a sharper mip than the pixel needs, so a large negative
		// bias only shimmers. Anisotropic filtering (16x) is what keeps surfaces at a slant sharp.

		switch (level)
		{
			case QualityPreset::Low:
				m_Options.TextureMipBias = 1.0f;
				m_Options.DistanceMipBiasStart = 25.0f;
				m_Options.DistanceMipBiasEnd = 120.0f;
				m_Options.DistanceMipBiasMax = 3.0f;
				break;
			case QualityPreset::Medium:
				m_Options.TextureMipBias = 0.25f;
				m_Options.DistanceMipBiasStart = 50.0f;
				m_Options.DistanceMipBiasEnd = 250.0f;
				m_Options.DistanceMipBiasMax = 2.0f;
				break;
			case QualityPreset::High:
				m_Options.TextureMipBias = 0.0f;
				m_Options.DistanceMipBiasStart = 50.0f;
				m_Options.DistanceMipBiasEnd = 250.0f;
				m_Options.DistanceMipBiasMax = 0.5f;
				break;
			case QualityPreset::Ultra:
				m_Options.TextureMipBias = -0.25f;
				m_Options.DistanceMipBiasStart = 25.0f;
				m_Options.DistanceMipBiasEnd = 150.0f;
				m_Options.DistanceMipBiasMax = 0.25f;
				break;
			case QualityPreset::Cinematic:
				m_Options.TextureMipBias = -0.25f;
				m_Options.DistanceMipBiasStart = 10.0f;
				m_Options.DistanceMipBiasEnd = 100.0f;
				m_Options.DistanceMipBiasMax = 0.0f;
				break;
			default:
				break;
		}
	}

	void SceneRenderer::ApplyResolutionScaleQuality(QualityPreset level)
	{
		if (level == QualityPreset::Custom)
			return;

		m_Options.DynamicResolutionMinScale = 0.5f;
		m_Options.DynamicResolutionMaxScale = 1.0f;
		m_Options.DynamicResolutionTargetGPUTime = 16.67f;

		switch (level)
		{
			case QualityPreset::Low:
				m_Options.ResolutionScaleMode = SceneRendererOptions::RenderResolutionScaleMode::Scale50;
				break;
			case QualityPreset::Medium:
				m_Options.ResolutionScaleMode = SceneRendererOptions::RenderResolutionScaleMode::Scale75;
				break;
			case QualityPreset::High:
			case QualityPreset::Ultra:
			case QualityPreset::Cinematic:
				m_Options.ResolutionScaleMode = SceneRendererOptions::RenderResolutionScaleMode::Native;
				break;
			default:
				break;
		}
	}

	void SceneRenderer::ApplyPostProcessQuality(QualityPreset level)
	{
		if (level == QualityPreset::Custom)
			return;

		m_BloomSettings.Enabled = true;
		m_BloomSettings.Threshold = 1.0f;
		m_BloomSettings.Knee = 0.1f;
		m_BloomSettings.UpsampleScale = 1.0f;
		m_BloomSettings.Intensity = 1.0f;
		m_BloomSettings.DirtIntensity = 1.0f;
		const BloomSettings bloomDefaults;
		m_BloomSettings.StreakCount = bloomDefaults.StreakCount;
		m_BloomSettings.StreakLength = bloomDefaults.StreakLength;
		m_BloomSettings.StreakIntensity = bloomDefaults.StreakIntensity;
		m_BloomSettings.StreakRotation = bloomDefaults.StreakRotation;
		m_BloomSettings.HaloIntensity = bloomDefaults.HaloIntensity;
		m_BloomSettings.ChromaticSpread = bloomDefaults.ChromaticSpread;
		m_DOFSettings.ResolutionScale = SceneRendererOptions::EffectResolutionScale::Full;

		switch (level)
		{
			case QualityPreset::Low:
				m_BloomSettings.ResolutionScale = SceneRendererOptions::EffectResolutionScale::Quarter;
				break;
			case QualityPreset::Medium:
			case QualityPreset::High:
				m_BloomSettings.ResolutionScale = SceneRendererOptions::EffectResolutionScale::Half;
				break;
			case QualityPreset::Ultra:
			case QualityPreset::Cinematic:
				m_BloomSettings.ResolutionScale = SceneRendererOptions::EffectResolutionScale::Full;
				break;
			default:
				break;
		}
	}

	void SceneRenderer::FinalizeQualityChange()
	{
		// Derived scratch values the appliers feed. Recomputed once after any tier change
		// rather than inside each applier, since SSR spans two of them.
		m_Options.SSRResolutionScale = GetSSRQualityResolutionScale(m_Options.SSRQuality);
		m_GTAODataCB.ResolutionScale = GetEffectResolutionDivisor(m_Options.GTAOResolutionScale);
		m_SSROptions.HalfRes = GetEffectResolutionDivisor(m_Options.SSRResolutionScale) > 1u;
		m_SSROptions.ResolutionScale = GetEffectResolutionDivisor(m_Options.SSRResolutionScale);

		// The overall tier is a view onto the categories, never stored independently.
		m_Options.Quality = m_Options.QualityCategories.Unified();

		UpdateGTAOData();
	}

	void SceneRenderer::ApplyAllCategoryQuality()
	{
		ApplyShadowQuality(m_Options.QualityCategories.Shadows);
		ApplyAmbientOcclusionQuality(m_Options.QualityCategories.AmbientOcclusion);
		ApplyReflectionQuality(m_Options.QualityCategories.Reflections);
		ApplyAntiAliasingQuality(m_Options.QualityCategories.AntiAliasing);
		ApplyTextureQuality(m_Options.QualityCategories.Textures);
		ApplyResolutionScaleQuality(m_Options.QualityCategories.ResolutionScale);
		ApplyPostProcessQuality(m_Options.QualityCategories.PostProcessing);
		ApplyAtmosphereQuality(m_Options.QualityCategories.Atmosphere);

		FinalizeQualityChange();
	}

	void SceneRenderer::ApplyAtmosphereQuality(QualityPreset level)
	{
		if (level == QualityPreset::Custom)
			return;

		// Low, Medium, High, Ultra, Cinematic.
		struct Tier { uint32_t Steps, Octaves, LightVolume, PathScatters; float DrawDistance, DetailDistance; };
		constexpr Tier tiers[] = { { 32, 2, 12, 16, 30000.0f, 8000.0f }, { 48, 3, 16, 32, 45000.0f, 12000.0f }, { 64, 4, 20, 64, 60000.0f, 20000.0f },
			{ 96, 4, 32, 128, 60000.0f, 35000.0f }, { 128, 4, 48, 512, 100000.0f, 100000.0f } };
		const Tier& tier = tiers[std::min(static_cast<uint32_t>(level), 4u)];
		m_Options.Clouds.MaxSteps = tier.Steps;
		m_Options.Clouds.Octaves = tier.Octaves;
		m_Options.Clouds.LightVolumeSize = tier.LightVolume;
		m_Options.Clouds.PathTraceMaxScatters = tier.PathScatters;
		m_Options.Clouds.DrawDistance = tier.DrawDistance;
		m_Options.Clouds.DetailDistance = tier.DetailDistance;
	}

	void SceneRenderer::SetCategoryQuality(QualityCategory category, QualityPreset level)
	{
		level = SanitizeQualityPreset(static_cast<uint32_t>(level));
		m_Options.QualityCategories.Get(category) = level;

		switch (category)
		{
			case QualityCategory::Shadows:          ApplyShadowQuality(level); break;
			case QualityCategory::AmbientOcclusion: ApplyAmbientOcclusionQuality(level); break;
			case QualityCategory::Reflections:      ApplyReflectionQuality(level); break;
			case QualityCategory::AntiAliasing:     ApplyAntiAliasingQuality(level); break;
			case QualityCategory::Textures:         ApplyTextureQuality(level); break;
			case QualityCategory::ResolutionScale:  ApplyResolutionScaleQuality(level); break;
			case QualityCategory::PostProcessing:   ApplyPostProcessQuality(level); break;
			case QualityCategory::Atmosphere:       ApplyAtmosphereQuality(level); break;
			default: break;
		}

		FinalizeQualityChange();
	}

	void SceneRenderer::MarkCategoryCustom(QualityCategory category)
	{
		m_Options.QualityCategories.Get(category) = QualityPreset::Custom;
		m_Options.Quality = m_Options.QualityCategories.Unified();
	}

	void SceneRenderer::ApplyQualityPreset(QualityPreset preset)
	{
		preset = SanitizeQualityPreset(static_cast<uint32_t>(preset));

		// "Everything Custom" is meaningless - Custom means "leave these values alone",
		// so there is nothing to apply. Keep the categories as they are.
		if (preset == QualityPreset::Custom)
			return;

		m_Options.QualityCategories.SetAll(preset);
		ApplyAllCategoryQuality();
	}

	void SceneRenderer::UpdateGTAOData()
	{
		const bool gtaoEnabled = m_Options.EnableGTAO;
		const int aoMethod = (int)ShaderDef::GetAOMethod(gtaoEnabled);
		const int bentNormals = m_Options.GTAOBentNormals ? 1 : 0;
		// __HZ_AO_METHOD (GTAO on/off) recompiles the AO-Composite/AO-Debug shaders
		// into a new variant. The reload can't restore inputs (Camera/samplers/GTAO
		// textures) that weren't declared in the prior variant, so flag a full rebind
		// + rebake. The rebake self-gates on the new variant being live, so flagging is
		// always safe. (Bent-normals no longer recompiles these passes — they decode
		// the visibility byte at runtime from u_AOSettings.BentNormals — but it's kept
		// in the check as a harmless belt-and-suspenders rebake.)
		if (aoMethod != m_AppliedAOMethod || bentNormals != m_AppliedGTAOBentNormals)
		{
			m_AppliedAOMethod = aoMethod;
			m_AppliedGTAOBentNormals = bentNormals;
			m_AOPassInputsDirty = true;
		}
		Renderer::SetGlobalMacroInShaders("__HZ_AO_METHOD", std::to_string(aoMethod));
		Renderer::SetGlobalMacroInShaders("__HZ_GTAO_COMPUTE_BENT_NORMALS", bentNormals ? "1" : "0");

		m_Options.ReflectionOcclusionMethod = ShaderDef::AOMethod::None;
		Renderer::SetGlobalMacroInShaders("__HZ_REFLECTION_OCCLUSION_METHOD", std::to_string((int)m_Options.ReflectionOcclusionMethod));
	}

	void SceneRenderer::ApplyProjectSettings(const ProjectSceneRendererSettings& settings)
	{
		const auto previousScaleMode = m_Options.ResolutionScaleMode;
		const float previousMinScale = m_Options.DynamicResolutionMinScale;
		const float previousMaxScale = m_Options.DynamicResolutionMaxScale;
		const float previousTargetGPUTime = m_Options.DynamicResolutionTargetGPUTime;
		const auto previousGTAOScale = m_Options.GTAOResolutionScale;
		const auto previousSSRQuality = m_Options.SSRQuality;
		const auto previousSSRScale = m_Options.SSRResolutionScale;
		const bool previousGTAOBentNormals = m_Options.GTAOBentNormals;
		const auto previousBloomScale = m_BloomSettings.ResolutionScale;
		const auto previousDOFScale = m_DOFSettings.ResolutionScale;

		// The tiers are labels: the project stores every resolved value and those load as they
		// are, so retuning a tier in code never silently changes a saved project. Picking a tier
		// writes its values, which are then saved.
		static_assert(static_cast<uint32_t>(QualityCategory::COUNT) == ProjectSceneRendererSettings::QualityCategoryCount);
		for (uint32_t i = 0; i < ProjectSceneRendererSettings::QualityCategoryCount; i++)
			m_Options.QualityCategories.Get(static_cast<QualityCategory>(i)) = SanitizeQualityPreset(settings.QualityCategories[i]);
		m_Options.Quality = m_Options.QualityCategories.Unified();
		m_Options.EnableFrustumCulling = settings.EnableFrustumCulling;
		m_Options.Clouds.MaxSteps = std::clamp(settings.CloudMaxSteps, 8u, 256u);
		m_Options.Clouds.Octaves = std::clamp(settings.CloudOctaves, 1u, 4u);
		m_Options.Clouds.LightVolumeSize = std::clamp(settings.CloudLightVolumeSize, 8u, 64u);
		m_Options.Clouds.PathTraceMaxScatters = std::clamp(settings.CloudPathTraceMaxScatters, 1u, 1024u);
		m_Options.Clouds.DrawDistance = std::clamp(settings.CloudDrawDistance, 1000.0f, 200000.0f);
		m_Options.Clouds.DetailDistance = std::clamp(settings.CloudDetailDistance, 100.0f, 200000.0f);
		m_Options.Clouds.SkyReflections = settings.CloudSkyReflections;
		m_Options.Clouds.SkyLightShading = settings.CloudSkyLightShading;
		m_Options.Clouds.Reconstruction = settings.CloudReconstruction;
		m_Options.EnableOcclusionCulling = settings.EnableOcclusionCulling;
		m_Options.OcclusionDepthBias = std::clamp(settings.OcclusionDepthBias, 0.0f, 0.1f);
		m_Options.OcclusionBoundsScale = std::clamp(settings.OcclusionBoundsScale, 1.0f, 2.0f);
		m_Options.EnableGPUDrivenRendering = settings.EnableGPUDrivenRendering;
		m_Options.EnableMeshLODs = settings.EnableMeshLODs;
		m_Options.LODCrossFade = settings.LODCrossFade;
		m_Options.MeshLODDistanceScale = std::clamp(settings.MeshLODDistanceScale, 0.25f, 4.0f);
		m_Options.MaxDrawDistance = std::max(settings.MaxDrawDistance, 0.0f);
		m_Options.CompactMeshIndices = settings.CompactMeshIndices;
		m_Options.SkinnedMeshLODs = settings.SkinnedMeshLODs;
		m_Options.EnableVariableRateShading = settings.EnableVariableRateShading;
		m_Options.EnableMeshShaders = settings.EnableMeshShaders;
		m_Options.EnableAsyncCompute = settings.EnableAsyncCompute;
		m_Options.EnableMergedDraws = settings.EnableMergedDraws;
		m_Options.EnableGPUAnimatedCulling = settings.EnableGPUAnimatedCulling;
		m_Options.EnableGPUPicking = settings.EnableGPUPicking;
		m_Options.EnableGPU2DParticles = settings.EnableGPU2DParticles;
		m_Options.EnableGTAO = settings.EnableGTAO;
		m_Options.GTAOBentNormals = settings.GTAOBentNormals;
		m_Options.GTAODenoisePasses = settings.GTAODenoisePasses;
		m_Options.GTAOSliceCount = std::clamp(settings.GTAOSliceCount, 1u, 9u);
		m_Options.GTAOStepsPerSlice = std::clamp(settings.GTAOStepsPerSlice, 1u, 4u);
		m_Options.GTAOVisibilityBitmask = settings.GTAOVisibilityBitmask;
		m_Options.GTAOThickness = std::clamp(settings.GTAOThickness, 0.01f, 10.0f);
		m_Options.GTAONoisePasses = std::clamp(settings.GTAONoisePasses, 1u, 3u);
		m_Options.EnableSSR = settings.EnableSSR;
		m_Options.GTAOResolutionScale = SanitizeEffectResolutionScale(settings.GTAOResolutionScale);
		m_Options.SSRQuality = SanitizeSSRQualityPreset(settings.SSRQuality);
		m_Options.SSRResolutionScale = GetSSRQualityResolutionScale(m_Options.SSRQuality);
		m_Options.MSAASamples = ProjectSceneRendererSettings::SanitizeMSAASamples(settings.MSAASamples);
		m_Options.EnableSMAA = settings.EnableSMAA;
		m_Options.SMAAThreshold = std::clamp(settings.SMAAThreshold, 0.01f, 0.5f);
		m_Options.SMAALocalContrastAdaptationFactor = std::clamp(settings.SMAALocalContrastAdaptationFactor, 1.0f, 8.0f);
		m_Options.EnableJumpFlood = settings.EnableJumpFlood;
		m_Options.ResolutionScaleMode = SanitizeRenderResolutionScaleMode(settings.RenderScaleMode);
		m_Options.CustomRenderScale = std::clamp(settings.CustomRenderScale, 0.5f, 2.0f);
		m_Options.UpscaleSharpness = std::clamp(settings.UpscaleSharpness, 0.0f, 1.0f);
		m_Options.FixedRenderWidth = std::clamp(settings.FixedRenderWidth, 64u, 16384u);
		m_Options.FixedRenderHeight = std::clamp(settings.FixedRenderHeight, 64u, 16384u);
		m_Options.DynamicResolutionMinScale = std::clamp(settings.DynamicResolutionMinScale, 0.25f, 1.0f);
		m_Options.DynamicResolutionMaxScale = std::clamp(settings.DynamicResolutionMaxScale, m_Options.DynamicResolutionMinScale, 1.0f);
		m_Options.DynamicResolutionTargetGPUTime = std::max(1.0f, settings.DynamicResolutionTargetGPUTime);
		m_Options.DynamicResolutionScale = std::clamp(m_Options.DynamicResolutionScale, m_Options.DynamicResolutionMinScale, m_Options.DynamicResolutionMaxScale);
		m_Options.TextureMipBias = std::clamp(settings.TextureMipBias, -4.0f, 8.0f);
		m_Options.EnableDistanceMipBias = settings.EnableDistanceMipBias;
		m_Options.DistanceMipBiasStart = std::max(0.0f, settings.DistanceMipBiasStart);
		m_Options.DistanceMipBiasEnd = std::max(m_Options.DistanceMipBiasStart + 1.0f, settings.DistanceMipBiasEnd);
		m_Options.DistanceMipBiasMax = std::clamp(settings.DistanceMipBiasMax, 0.0f, 8.0f);

		m_Options.SoftShadows = settings.SoftShadows;
		m_Options.EnableShadowCulling = settings.EnableShadowCulling;
		m_Options.MaxShadowDistance = settings.MaxShadowDistance;
		m_Options.ShadowFade = settings.ShadowFade;
		m_Options.ActiveShadowCascadeCount = SanitizeActiveShadowCascadeCount(settings.ActiveShadowCascadeCount);
		m_Options.ShadowCascadeSplitLambda = std::clamp(settings.ShadowCascadeSplitLambda, 0.0f, 1.0f);
		m_Options.ShadowCascadeNearPlaneOffset = std::max(0.0f, settings.ShadowCascadeNearPlaneOffset);
		m_Options.ShadowCascadeFarPlaneOffset = std::max(0.0f, settings.ShadowCascadeFarPlaneOffset);
		m_Options.ShadowCascadeTransitionFade = std::max(0.0f, settings.ShadowCascadeTransitionFade);
		m_Options.ShadowFilter = SanitizeShadowFilterMode(settings.ShadowFilterMode);
		m_Options.DirectionalPCSSCascadeCount = glm::min(settings.DirectionalPCSSCascadeCount, m_Options.ActiveShadowCascadeCount);
		m_Options.ShadowBlockerSamples = std::clamp(settings.ShadowBlockerSamples, 1u, ShadowKernelSize);
		m_Options.ShadowFilterSamples = std::clamp(settings.ShadowFilterSamples, 1u, ShadowKernelSize);
		m_Options.ShadowPCFRadiusTexels = std::clamp(settings.ShadowPCFRadiusTexels, 0.25f, 8.0f);
		m_Options.SpotShadowPCFRadiusTexels = std::clamp(settings.SpotShadowPCFRadiusTexels, 0.25f, 8.0f);
		m_Options.ShadowResolution = SanitizeShadowResolutionTier(settings.ShadowResolution);

		m_BloomSettings.Enabled = settings.BloomEnabled;
		m_BloomSettings.ResolutionScale = SanitizeEffectResolutionScale(settings.BloomResolutionScale);
		m_BloomSettings.Threshold = settings.BloomThreshold;
		m_BloomSettings.Knee = settings.BloomKnee;
		m_BloomSettings.UpsampleScale = settings.BloomUpsampleScale;
		m_BloomSettings.Intensity = settings.BloomIntensity;
		m_BloomSettings.DirtIntensity = settings.BloomDirtIntensity;
		m_BloomSettings.StreakCount = settings.BloomStreakCount;
		m_BloomSettings.StreakLength = settings.BloomStreakLength;
		m_BloomSettings.StreakIntensity = settings.BloomStreakIntensity;
		m_BloomSettings.StreakRotation = settings.BloomStreakRotation;
		m_BloomSettings.HaloIntensity = settings.BloomHaloIntensity;
		m_BloomSettings.ChromaticSpread = settings.BloomChromaticSpread;

		m_DOFSettings.Enabled = settings.DOFEnabled;
		m_DOFSettings.ResolutionScale = SanitizeEffectResolutionScale(settings.DOFResolutionScale);
		m_DOFSettings.FocusDistance = settings.DOFFocusDistance;
		m_DOFSettings.BlurSize = settings.DOFBlurSize;

		m_SSROptions.HalfRes = GetEffectResolutionDivisor(m_Options.SSRResolutionScale) > 1u;
		m_SSROptions.ResolutionScale = GetEffectResolutionDivisor(m_Options.SSRResolutionScale);
		m_SSROptions.MaxSteps = settings.SSRMaxSteps;
		m_SSROptions.Brightness = settings.SSRBrightness;
		m_SSROptions.DepthTolerance = settings.SSRDepthTolerance;

		UpdateGTAOData();

		if (previousScaleMode != m_Options.ResolutionScaleMode
			|| previousMinScale != m_Options.DynamicResolutionMinScale
			|| previousMaxScale != m_Options.DynamicResolutionMaxScale
			|| previousTargetGPUTime != m_Options.DynamicResolutionTargetGPUTime)
		{
			RefreshRenderResolutionScale();
		}

		if (previousGTAOScale != m_Options.GTAOResolutionScale
			|| previousSSRQuality != m_Options.SSRQuality
			|| previousSSRScale != m_Options.SSRResolutionScale
			|| previousBloomScale != m_BloomSettings.ResolutionScale
			|| previousDOFScale != m_DOFSettings.ResolutionScale)
		{
			RefreshScreenSpaceEffectResources();
		}

	}

	void SceneRenderer::WriteProjectSettings(ProjectSceneRendererSettings& settings) const
	{
		settings.QualityPreset = static_cast<uint32_t>(SanitizeQualityPreset(static_cast<uint32_t>(m_Options.Quality)));
		for (uint32_t i = 0; i < ProjectSceneRendererSettings::QualityCategoryCount; i++)
			settings.QualityCategories[i] = static_cast<uint32_t>(m_Options.QualityCategories.Get(static_cast<QualityCategory>(i)));
		settings.EnableFrustumCulling = m_Options.EnableFrustumCulling;
		settings.CloudMaxSteps = m_Options.Clouds.MaxSteps;
		settings.CloudOctaves = m_Options.Clouds.Octaves;
		settings.CloudLightVolumeSize = m_Options.Clouds.LightVolumeSize;
		settings.CloudDrawDistance = m_Options.Clouds.DrawDistance;
		settings.CloudDetailDistance = m_Options.Clouds.DetailDistance;
		settings.CloudSkyReflections = m_Options.Clouds.SkyReflections;
		settings.CloudSkyLightShading = m_Options.Clouds.SkyLightShading;
		settings.CloudReconstruction = m_Options.Clouds.Reconstruction;
		settings.CloudPathTraceMaxScatters = m_Options.Clouds.PathTraceMaxScatters;
		settings.EnableOcclusionCulling = m_Options.EnableOcclusionCulling;
		settings.OcclusionDepthBias = m_Options.OcclusionDepthBias;
		settings.OcclusionBoundsScale = m_Options.OcclusionBoundsScale;
		settings.EnableGPUDrivenRendering = m_Options.EnableGPUDrivenRendering;
		settings.EnableMeshLODs = m_Options.EnableMeshLODs;
		settings.LODCrossFade = m_Options.LODCrossFade;
		settings.MeshLODDistanceScale = m_Options.MeshLODDistanceScale;
		settings.MaxDrawDistance = m_Options.MaxDrawDistance;
		settings.CompactMeshIndices = m_Options.CompactMeshIndices;
		MeshSource::SetCompactIndices(m_Options.CompactMeshIndices);
		settings.SkinnedMeshLODs = m_Options.SkinnedMeshLODs;
		MeshSource::SetSkinnedLODs(m_Options.SkinnedMeshLODs);
		settings.EnableVariableRateShading = m_Options.EnableVariableRateShading;
		settings.EnableMeshShaders = m_Options.EnableMeshShaders;
		settings.EnableAsyncCompute = m_Options.EnableAsyncCompute;
		settings.EnableMergedDraws = m_Options.EnableMergedDraws;
		settings.EnableGPUAnimatedCulling = m_Options.EnableGPUAnimatedCulling;
		settings.EnableGPUPicking = m_Options.EnableGPUPicking;
		settings.EnableGPU2DParticles = m_Options.EnableGPU2DParticles;
		settings.EnableGTAO = m_Options.EnableGTAO;
		settings.GTAOBentNormals = m_Options.GTAOBentNormals;
		settings.GTAODenoisePasses = m_Options.GTAODenoisePasses;
		settings.GTAOSliceCount = m_Options.GTAOSliceCount;
		settings.GTAOStepsPerSlice = m_Options.GTAOStepsPerSlice;
		settings.GTAOVisibilityBitmask = m_Options.GTAOVisibilityBitmask;
		settings.GTAOThickness = m_Options.GTAOThickness;
		settings.GTAONoisePasses = m_Options.GTAONoisePasses;
		settings.EnableSSR = m_Options.EnableSSR;
		settings.GTAOResolutionScale = GetEffectResolutionDivisor(m_Options.GTAOResolutionScale);
		const SceneRendererOptions::SSRQualityPreset ssrQuality = SanitizeSSRQualityPreset(static_cast<uint32_t>(m_Options.SSRQuality));
		const SceneRendererOptions::EffectResolutionScale ssrResolutionScale = GetSSRQualityResolutionScale(ssrQuality);
		settings.SSRQuality = static_cast<uint32_t>(ssrQuality);
		settings.SSRResolutionScale = GetEffectResolutionDivisor(ssrResolutionScale);
		settings.MSAASamples = ProjectSceneRendererSettings::SanitizeMSAASamples(m_Options.MSAASamples);
		settings.EnableSMAA = m_Options.EnableSMAA;
		settings.SMAAThreshold = m_Options.SMAAThreshold;
		settings.SMAALocalContrastAdaptationFactor = m_Options.SMAALocalContrastAdaptationFactor;
		settings.EnableJumpFlood = m_Options.EnableJumpFlood;
		settings.RenderScaleMode = static_cast<uint32_t>(m_Options.ResolutionScaleMode);
		settings.CustomRenderScale = m_Options.CustomRenderScale;
		settings.UpscaleSharpness = m_Options.UpscaleSharpness;
		settings.FixedRenderWidth = m_Options.FixedRenderWidth;
		settings.FixedRenderHeight = m_Options.FixedRenderHeight;
		settings.DynamicResolutionMinScale = m_Options.DynamicResolutionMinScale;
		settings.DynamicResolutionMaxScale = m_Options.DynamicResolutionMaxScale;
		settings.DynamicResolutionTargetGPUTime = m_Options.DynamicResolutionTargetGPUTime;
		settings.TextureMipBias = m_Options.TextureMipBias;
		settings.EnableDistanceMipBias = m_Options.EnableDistanceMipBias;
		settings.DistanceMipBiasStart = m_Options.DistanceMipBiasStart;
		settings.DistanceMipBiasEnd = m_Options.DistanceMipBiasEnd;
		settings.DistanceMipBiasMax = m_Options.DistanceMipBiasMax;

		settings.SoftShadows = m_Options.SoftShadows;
		settings.EnableShadowCulling = m_Options.EnableShadowCulling;
		settings.MaxShadowDistance = m_Options.MaxShadowDistance;
		settings.ShadowFade = m_Options.ShadowFade;
		settings.ActiveShadowCascadeCount = SanitizeActiveShadowCascadeCount(m_Options.ActiveShadowCascadeCount);
		settings.ShadowCascadeSplitLambda = m_Options.ShadowCascadeSplitLambda;
		settings.ShadowCascadeNearPlaneOffset = m_Options.ShadowCascadeNearPlaneOffset;
		settings.ShadowCascadeFarPlaneOffset = m_Options.ShadowCascadeFarPlaneOffset;
		settings.ShadowCascadeTransitionFade = m_Options.ShadowCascadeTransitionFade;
		settings.ShadowFilterMode = static_cast<uint32_t>(SanitizeShadowFilterMode(static_cast<uint32_t>(m_Options.ShadowFilter)));
		settings.DirectionalPCSSCascadeCount = glm::min(m_Options.DirectionalPCSSCascadeCount, settings.ActiveShadowCascadeCount);
		settings.ShadowBlockerSamples = std::clamp(m_Options.ShadowBlockerSamples, 1u, ShadowKernelSize);
		settings.ShadowFilterSamples = std::clamp(m_Options.ShadowFilterSamples, 1u, ShadowKernelSize);
		settings.ShadowPCFRadiusTexels = m_Options.ShadowPCFRadiusTexels;
		settings.SpotShadowPCFRadiusTexels = m_Options.SpotShadowPCFRadiusTexels;
		settings.ShadowResolution = static_cast<uint32_t>(SanitizeShadowResolutionTier(static_cast<uint32_t>(m_Options.ShadowResolution)));

		settings.BloomEnabled = m_BloomSettings.Enabled;
		settings.BloomResolutionScale = GetEffectResolutionDivisor(m_BloomSettings.ResolutionScale);
		settings.BloomThreshold = m_BloomSettings.Threshold;
		settings.BloomKnee = m_BloomSettings.Knee;
		settings.BloomUpsampleScale = m_BloomSettings.UpsampleScale;
		settings.BloomIntensity = m_BloomSettings.Intensity;
		settings.BloomDirtIntensity = m_BloomSettings.DirtIntensity;
		settings.BloomStreakCount = m_BloomSettings.StreakCount;
		settings.BloomStreakLength = m_BloomSettings.StreakLength;
		settings.BloomStreakIntensity = m_BloomSettings.StreakIntensity;
		settings.BloomStreakRotation = m_BloomSettings.StreakRotation;
		settings.BloomHaloIntensity = m_BloomSettings.HaloIntensity;
		settings.BloomChromaticSpread = m_BloomSettings.ChromaticSpread;

		settings.DOFEnabled = m_DOFSettings.Enabled;
		settings.DOFResolutionScale = GetEffectResolutionDivisor(m_DOFSettings.ResolutionScale);
		settings.DOFFocusDistance = m_DOFSettings.FocusDistance;
		settings.DOFBlurSize = m_DOFSettings.BlurSize;

		settings.SSRHalfRes = GetEffectResolutionDivisor(ssrResolutionScale) > 1u;
		settings.SSRMaxSteps = m_SSROptions.MaxSteps;
		settings.SSRBrightness = m_SSROptions.Brightness;
		settings.SSRDepthTolerance = m_SSROptions.DepthTolerance;
	}

	// ─────────────────────────────────────────────────────────────────────────
	// Init
	// ─────────────────────────────────────────────────────────────────────────

	void SceneRenderer::Init()
	{
		// Before any pass is set up: the material passes are handed this table.
		if (!m_BindlessTextures)
			m_BindlessTextures = Ref<BindlessTextureTable>::Create();
		InitOptions();

		for (size_t passIndex = 0; passIndex < m_MeshPasses.size(); passIndex++)
			m_MeshPasses[passIndex].Type = static_cast<MeshPassType>(passIndex);

		m_CommandBuffer = RenderCommandBuffer::Create(0, "SceneRenderer",       /*queries=*/true);
		m_UploadCommandBuffer = RenderCommandBuffer::Create(0, "SceneRenderer-Upload", /*queries=*/false);
		// Async-compute queue command buffer. Created unconditionally (the compute
		// queue is enabled at device creation); only used when EnableAsyncCompute
		// routes independent compute passes onto it.
		if (RHIDevice::GetQueue(GPUQueue::Compute))
			m_ComputeCommandBuffer = RenderCommandBuffer::Create(0, "SceneRenderer-AsyncCompute", /*queries=*/false, GPUQueue::Compute);

		m_Renderer2D = Ref<Renderer2D>::Create(Renderer2DSpecification{});
		m_Renderer2DScreenSpace = Ref<Renderer2D>::Create(Renderer2DSpecification{});
		m_DebugRenderer = Ref<DebugRenderer>::Create();

		// Use window size if none specified
		if (m_Specification.ViewportWidth == 0) m_Specification.ViewportWidth = Application::Get().GetWindow().GetWidth();
		if (m_Specification.ViewportHeight == 0) m_Specification.ViewportHeight = Application::Get().GetWindow().GetHeight();
		SetViewportSize(m_Specification.ViewportWidth, m_Specification.ViewportHeight);

		// ── Uniform buffer sets ───────────────────────────────────────────────
		m_UBSCamera = UniformBufferSet::Create(sizeof(UBCamera));
		m_UBSScene = UniformBufferSet::Create(sizeof(UBScene));
		m_UBSShadow = UniformBufferSet::Create(sizeof(UBShadow));
		m_UBSRendererData = UniformBufferSet::Create(sizeof(UBRendererData));
		m_UBSVolumetricFog = UniformBufferSet::Create(sizeof(UBVolumetricFog));
		m_UBSWater = UniformBufferSet::Create(sizeof(UBWater));
		m_UBSPointLights = UniformBufferSet::Create(sizeof(UBPointLights));
		m_UBSAreaLights = UniformBufferSet::Create(sizeof(UBAreaLights));
		m_UBSSpotLights = UniformBufferSet::Create(sizeof(UBSpotLights));
		m_UBSSpotShadow = UniformBufferSet::Create(sizeof(UBSpotShadow));
		m_UBSScreenData = UniformBufferSet::Create(sizeof(UBScreenData));

		// ── Storage buffer sets (start with generous initial capacity) ─────────
		{
			// Compute writes these outputs (the early mesh cull writes into ObjectIndexes too). CPU-visible
			// buffers are untracked (no barriers), so use GPU storage with staged CPU uploads.
			StorageBufferSpecification spec;
			spec.GPUOnly = true;
			spec.DebugName = "ObjectIndexes";
			m_SBSObjectIndexes = StorageBufferSet::Create(spec, sizeof(uint32_t) * 4096);

			spec.DebugName = "VisibleObjectIndexes";
			m_SBSVisibleObjectIndexes = StorageBufferSet::Create(spec, sizeof(uint32_t) * 4096);

			spec.GPUOnly = false;
			spec.DebugName = "GPUSceneInstances";
			m_SBSGPUSceneInstances = StorageBufferSet::Create(spec, sizeof(GPUSceneInstanceData) * 4096);

			spec.DebugName = "GPUMaterials";
			m_SBSGPUMaterials = StorageBufferSet::Create(spec, sizeof(GPUMaterialData) * 1024);
			CreateProbeAndDecalBuffers();
			StorageBufferSpecification feedbackSpec;
			feedbackSpec.DebugName = "VirtualTextureFeedback";
			m_SBSVirtualTextureFeedback = StorageBufferSet::Create(feedbackSpec, sizeof(uint32_t));

			spec.DebugName = "MeshCullDrawData";
			m_SBSMeshCullDrawData = StorageBufferSet::Create(spec, sizeof(MeshCullDrawData) * 4096);

			spec.GPUOnly = true;
			spec.DrawIndirect = true;
			spec.DebugName = "IndirectDrawCommands";
			m_SBSIndirectDrawCommands = StorageBufferSet::Create(spec, sizeof(DrawIndexedIndirectCommand) * 4096);

			spec.DebugName = "MergedDrawCommands";
			m_SBSMergedDrawCommands = StorageBufferSet::Create(spec, sizeof(DrawIndexedIndirectCommand) * 1024);
			spec.DrawIndirect = false;
			spec.DebugName = "MergedDrawEntries";
			m_SBSMergedDrawEntries = StorageBufferSet::Create(spec, sizeof(MergedDrawEntry) * 1024);
		}
		{
			StorageBufferSpecification indexSpec;
			indexSpec.GPUOnly = true;

			// Clustered light culling: per-cluster view-space AABB grid. Fixed size
			// (independent of viewport); rebuilt by ClusterBuildPass on the GPU.
			indexSpec.DebugName = "ClusterAABBs";
			m_SBSClusterAABBs = StorageBufferSet::Create(indexSpec, sizeof(glm::vec4) * 2 * ClusterCount);

			// Clustered light assignment outputs (parallel point/spot). Grids are
			// (offset,count) per cluster; index lists are dynamically packed.
			indexSpec.DebugName = "PointLightGrid";
			m_SBSPointLightGrid = StorageBufferSet::Create(indexSpec, sizeof(glm::uvec2) * ClusterCount);
			indexSpec.DebugName = "SpotLightGrid";
			m_SBSSpotLightGrid = StorageBufferSet::Create(indexSpec, sizeof(glm::uvec2) * ClusterCount);
			indexSpec.DebugName = "PointLightIndexList";
			m_SBSPointLightIndexList = StorageBufferSet::Create(indexSpec, sizeof(uint32_t) * MaxClusterPointIndices);
			indexSpec.DebugName = "SpotLightIndexList";
			m_SBSSpotLightIndexList = StorageBufferSet::Create(indexSpec, sizeof(uint32_t) * MaxClusterSpotIndices);
			indexSpec.DebugName = "ClusterLightCounter";
			m_SBSClusterLightCounter = StorageBufferSet::Create(indexSpec, sizeof(uint32_t) * 4);
		}
		{
			// Auto-exposure: a 256-bin luminance histogram and a tiny persistent
			// exposure state buffer ({ adapted luminance, exposure }).
			StorageBufferSpecification histogramSpec;
			histogramSpec.GPUOnly = true;
			histogramSpec.DebugName = "LuminanceHistogram";
			m_SBSLuminanceHistogram = StorageBufferSet::Create(histogramSpec, sizeof(uint32_t) * s_LuminanceHistogramBins);

			StorageBufferSpecification exposureSpec;
			exposureSpec.GPUOnly = true;
			exposureSpec.DebugName = "ExposureState";
			m_SBSExposureState = StorageBufferSet::Create(exposureSpec, sizeof(float) * 2);
		}

		// Common vertex layout for all opaque mesh pipelines
		// PackedVertex (Mesh.h): the tangent frame as a quaternion, decoded by QTangent.glslh.
		VertexBufferLayout vertexLayout = {
			{ ShaderDataType::Float3,  "a_Position" },
			{ ShaderDataType::Short4N, "a_QTangent" },
			{ ShaderDataType::Float2,  "a_TexCoord" }
		};

		// ── Directional shadow maps ───────────────────────────────────────────
		{
			ImageSpecification shadowMapSpec;
			shadowMapSpec.DebugName = "ShadowMapArray";
			shadowMapSpec.Dimension = TextureDimension::Texture2DArray;
			// Depth only: nothing uses a shadow map's stencil, and a stencil plane doubles the cache copy.
			shadowMapSpec.Format = ImageFormat::DEPTH32F;
			shadowMapSpec.Usage = ImageUsage::Attachment;
			shadowMapSpec.Width = 4096;
			shadowMapSpec.Height = 4096;
			shadowMapSpec.Layers = 4;
			m_ShadowMapImage = Image2D::Create(shadowMapSpec);
			m_ShadowMapImage->RT_Invalidate();

			ImageSpecification staticShadowMapSpec = shadowMapSpec;
			staticShadowMapSpec.DebugName = "StaticShadowMapCacheArray";
			m_ShadowMapStaticCacheImage = Image2D::Create(staticShadowMapSpec);
			m_ShadowMapStaticCacheImage->RT_Invalidate();

			Ref<Shader> shadowPassShader = Renderer::GetShaderLibrary()->Get("DirShadowMap");
			for (uint32_t cascade = 0; cascade < ShadowCascadeCount; cascade++)
			{
				FramebufferSpecification fbSpec;
				fbSpec.Width = 4096;
				fbSpec.Height = 4096;
				fbSpec.Attachments = { ImageFormat::DEPTH32F };
				fbSpec.DepthClearValue = 1.0f;
				fbSpec.DebugName = "ShadowMap-Cascade" + std::to_string(cascade);
				fbSpec.ExistingImage = m_ShadowMapImage;
				fbSpec.ExistingImageLayer = cascade;

				PipelineSpecification pipelineSpec;
				pipelineSpec.DebugName = "DirShadowMap-Cascade" + std::to_string(cascade);
				pipelineSpec.DepthClamp = true; // casters sunward of the cascade flatten onto its near plane
				pipelineSpec.Shader = shadowPassShader;
				pipelineSpec.TargetFramebuffer = Framebuffer::Create(fbSpec);
				pipelineSpec.Layout = vertexLayout;
				pipelineSpec.DepthOperator = DepthCompareOperator::LessOrEqual;
				pipelineSpec.BackfaceCulling = false; // avoid peter-panning

				RenderPassSpecification rpSpec;
				rpSpec.DebugName = "ShadowMapPass-Cascade" + std::to_string(cascade);
				rpSpec.Pipeline = Pipeline::Create(pipelineSpec);

				m_ShadowMapPasses[cascade] = RenderPass::Create(rpSpec);
				m_ShadowMapPasses[cascade]->SetInput("ShadowData", m_UBSShadow);
				m_ShadowMapPasses[cascade]->SetInput("GPUSceneInstances", m_SBSGPUSceneInstances);
				m_ShadowMapPasses[cascade]->SetInput("ObjectIndexes", m_SBSObjectIndexes);
				m_ShadowMapPasses[cascade]->SetInput("RendererData", m_UBSRendererData);
				LUX_CORE_VERIFY(m_ShadowMapPasses[cascade]->Validate());
				m_ShadowMapPasses[cascade]->Bake();

				FramebufferSpecification staticFBSpec = fbSpec;
				staticFBSpec.DebugName = "StaticShadowMapCache-Cascade" + std::to_string(cascade);
				staticFBSpec.ExistingImage = m_ShadowMapStaticCacheImage;

				PipelineSpecification staticPipelineSpec = pipelineSpec;
				staticPipelineSpec.DebugName = "StaticDirShadowMap-Cascade" + std::to_string(cascade);
				staticPipelineSpec.TargetFramebuffer = Framebuffer::Create(staticFBSpec);

				RenderPassSpecification staticRPSpec;
				staticRPSpec.DebugName = "StaticShadowMapCachePass-Cascade" + std::to_string(cascade);
				staticRPSpec.Pipeline = Pipeline::Create(staticPipelineSpec);

				m_ShadowMapStaticCachePasses[cascade] = RenderPass::Create(staticRPSpec);
				m_ShadowMapStaticCachePasses[cascade]->SetInput("ShadowData", m_UBSShadow);
				m_ShadowMapStaticCachePasses[cascade]->SetInput("GPUSceneInstances", m_SBSGPUSceneInstances);
				m_ShadowMapStaticCachePasses[cascade]->SetInput("ObjectIndexes", m_SBSObjectIndexes);
				m_ShadowMapStaticCachePasses[cascade]->SetInput("RendererData", m_UBSRendererData);
				LUX_CORE_VERIFY(m_ShadowMapStaticCachePasses[cascade]->Validate());
				m_ShadowMapStaticCachePasses[cascade]->Bake();

				FramebufferSpecification dynamicFBSpec = fbSpec;
				dynamicFBSpec.DebugName = "DynamicShadowMap-Cascade" + std::to_string(cascade);
				dynamicFBSpec.ClearDepthOnLoad = false;

				PipelineSpecification dynamicPipelineSpec = pipelineSpec;
				dynamicPipelineSpec.DebugName = "DynamicDirShadowMap-Cascade" + std::to_string(cascade);
				dynamicPipelineSpec.TargetFramebuffer = Framebuffer::Create(dynamicFBSpec);

				RenderPassSpecification dynamicRPSpec;
				dynamicRPSpec.DebugName = "DynamicShadowMapPass-Cascade" + std::to_string(cascade);
				dynamicRPSpec.Pipeline = Pipeline::Create(dynamicPipelineSpec);

				m_ShadowMapDynamicPasses[cascade] = RenderPass::Create(dynamicRPSpec);
				m_ShadowMapDynamicPasses[cascade]->SetInput("ShadowData", m_UBSShadow);
				m_ShadowMapDynamicPasses[cascade]->SetInput("GPUSceneInstances", m_SBSGPUSceneInstances);
				m_ShadowMapDynamicPasses[cascade]->SetInput("ObjectIndexes", m_SBSObjectIndexes);
				m_ShadowMapDynamicPasses[cascade]->SetInput("RendererData", m_UBSRendererData);
				LUX_CORE_VERIFY(m_ShadowMapDynamicPasses[cascade]->Validate());
				m_ShadowMapDynamicPasses[cascade]->Bake();
			}

			m_ShadowMapPass = m_ShadowMapPasses[0];
			m_ShadowPassMaterial = Material::Create(shadowPassShader, "ShadowPass");

			// Alpha-tested casters: one pipeline serves every cascade pass, which all render DEPTH32F.
			{
				PipelineSpecification maskedPipelineSpec = m_ShadowMapPass->GetPipeline()->GetSpecification();
				maskedPipelineSpec.DebugName = "DirShadowMap-Masked";
				maskedPipelineSpec.Shader = Renderer::GetShaderLibrary()->Get("DirShadowMap_Masked");

				RenderPassSpecification maskedRPSpec;
				maskedRPSpec.DebugName = "ShadowMapMaskedPass";
				maskedRPSpec.Pipeline = Pipeline::Create(maskedPipelineSpec);

				m_ShadowMapMaskedPass = RenderPass::Create(maskedRPSpec);
				m_ShadowMapMaskedPass->SetOptionalInput("SceneData", m_UBSScene);
				m_ShadowMapMaskedPass->SetOptionalInput("RendererData", m_UBSRendererData);
				m_ShadowMapMaskedPass->SetInput("ShadowData", m_UBSShadow);
				m_ShadowMapMaskedPass->SetInput("GPUSceneInstances", m_SBSGPUSceneInstances);
				m_ShadowMapMaskedPass->SetInput("ObjectIndexes", m_SBSObjectIndexes);
				SetRenderPassInputIfValid(m_ShadowMapMaskedPass, "GPUMaterials", m_SBSGPUMaterials);
				SetRenderPassInputIfValid(m_ShadowMapMaskedPass, "r_MaterialSampler", Renderer::GetRepeatSampler());
				m_ShadowMapMaskedPass->SetBindlessTextures(m_BindlessTextures);
				LUX_CORE_VERIFY(m_ShadowMapMaskedPass->Validate());
				m_ShadowMapMaskedPass->Bake();
			}
		}

		// ── Spot shadow atlas (single depth atlas) ───────────────────────────
		{
			m_SpotShadowMapSize = 2048;
			m_SpotShadowAtlasGridSize = 1;
			m_SpotShadowTileSize = m_SpotShadowMapSize;

			ImageSpecification spotShadowSpec;
			spotShadowSpec.DebugName = "SpotShadowAtlas";
			spotShadowSpec.Dimension = TextureDimension::Texture2D;
			spotShadowSpec.Format = ImageFormat::DEPTH32F;
			spotShadowSpec.Usage = ImageUsage::Attachment;
			spotShadowSpec.Width = m_SpotShadowMapSize;
			spotShadowSpec.Height = m_SpotShadowMapSize;
			m_SpotShadowMapImage = Image2D::Create(spotShadowSpec);
			m_SpotShadowMapImage->RT_Invalidate();

			ImageSpecification staticSpotShadowSpec = spotShadowSpec;
			staticSpotShadowSpec.DebugName = "StaticSpotShadowAtlas";
			m_SpotShadowStaticCacheImage = Image2D::Create(staticSpotShadowSpec);
			m_SpotShadowStaticCacheImage->RT_Invalidate();

			FramebufferSpecification fbSpec;
			fbSpec.Width = m_SpotShadowMapSize;
			fbSpec.Height = m_SpotShadowMapSize;
			fbSpec.Attachments = { ImageFormat::DEPTH32F };
			fbSpec.DepthClearValue = 1.0f;
			fbSpec.DebugName = "SpotShadowAtlas";
			fbSpec.ExistingImage = m_SpotShadowMapImage;

			PipelineSpecification pipelineSpec;
			pipelineSpec.DebugName = "SpotShadowMap";
			pipelineSpec.Shader = Renderer::GetShaderLibrary()->Get("SpotShadowMap");
			pipelineSpec.TargetFramebuffer = Framebuffer::Create(fbSpec);
			pipelineSpec.Layout = vertexLayout;
			pipelineSpec.DepthOperator = DepthCompareOperator::LessOrEqual;
			pipelineSpec.BackfaceCulling = false;

			RenderPassSpecification rpSpec;
			rpSpec.DebugName = "SpotShadowMapPass";
			rpSpec.Pipeline = Pipeline::Create(pipelineSpec);

			m_SpotShadowMapPass = RenderPass::Create(rpSpec);
			m_SpotShadowMapPass->SetInput("SpotShadowData", m_UBSSpotShadow);
			m_SpotShadowMapPass->SetInput("GPUSceneInstances", m_SBSGPUSceneInstances);
			m_SpotShadowMapPass->SetInput("ObjectIndexes", m_SBSObjectIndexes);
			m_SpotShadowMapPass->SetInput("RendererData", m_UBSRendererData);
			LUX_CORE_VERIFY(m_SpotShadowMapPass->Validate());
			m_SpotShadowMapPass->Bake();

			FramebufferSpecification staticFBSpec = fbSpec;
			staticFBSpec.DebugName = "StaticSpotShadowAtlas";
			staticFBSpec.ExistingImage = m_SpotShadowStaticCacheImage;

			PipelineSpecification staticPipelineSpec = pipelineSpec;
			staticPipelineSpec.DebugName = "StaticSpotShadowMap";
			staticPipelineSpec.TargetFramebuffer = Framebuffer::Create(staticFBSpec);

			RenderPassSpecification staticRPSpec;
			staticRPSpec.DebugName = "StaticSpotShadowMapPass";
			staticRPSpec.Pipeline = Pipeline::Create(staticPipelineSpec);

			m_SpotShadowStaticCachePass = RenderPass::Create(staticRPSpec);
			m_SpotShadowStaticCachePass->SetInput("SpotShadowData", m_UBSSpotShadow);
			m_SpotShadowStaticCachePass->SetInput("GPUSceneInstances", m_SBSGPUSceneInstances);
			m_SpotShadowStaticCachePass->SetInput("ObjectIndexes", m_SBSObjectIndexes);
			m_SpotShadowStaticCachePass->SetInput("RendererData", m_UBSRendererData);
			LUX_CORE_VERIFY(m_SpotShadowStaticCachePass->Validate());
			m_SpotShadowStaticCachePass->Bake();

			FramebufferSpecification dynamicFBSpec = fbSpec;
			dynamicFBSpec.DebugName = "DynamicSpotShadowAtlas";
			dynamicFBSpec.ClearDepthOnLoad = false;

			PipelineSpecification dynamicPipelineSpec = pipelineSpec;
			dynamicPipelineSpec.DebugName = "DynamicSpotShadowMap";
			dynamicPipelineSpec.TargetFramebuffer = Framebuffer::Create(dynamicFBSpec);

			RenderPassSpecification dynamicRPSpec;
			dynamicRPSpec.DebugName = "DynamicSpotShadowMapPass";
			dynamicRPSpec.Pipeline = Pipeline::Create(dynamicPipelineSpec);

			m_SpotShadowDynamicPass = RenderPass::Create(dynamicRPSpec);
			m_SpotShadowDynamicPass->SetInput("SpotShadowData", m_UBSSpotShadow);
			m_SpotShadowDynamicPass->SetInput("GPUSceneInstances", m_SBSGPUSceneInstances);
			m_SpotShadowDynamicPass->SetInput("ObjectIndexes", m_SBSObjectIndexes);
			m_SpotShadowDynamicPass->SetInput("RendererData", m_UBSRendererData);
			LUX_CORE_VERIFY(m_SpotShadowDynamicPass->Validate());
			m_SpotShadowDynamicPass->Bake();

			PipelineSpecification maskedPipelineSpec = pipelineSpec;
			maskedPipelineSpec.DebugName = "SpotShadowMap-Masked";
			maskedPipelineSpec.Shader = Renderer::GetShaderLibrary()->Get("SpotShadowMap_Masked");

			RenderPassSpecification maskedRPSpec;
			maskedRPSpec.DebugName = "SpotShadowMaskedPass";
			maskedRPSpec.Pipeline = Pipeline::Create(maskedPipelineSpec);

			m_SpotShadowMaskedPass = RenderPass::Create(maskedRPSpec);
			m_SpotShadowMaskedPass->SetOptionalInput("SceneData", m_UBSScene);
			m_SpotShadowMaskedPass->SetOptionalInput("RendererData", m_UBSRendererData);
			m_SpotShadowMaskedPass->SetInput("SpotShadowData", m_UBSSpotShadow);
			m_SpotShadowMaskedPass->SetInput("GPUSceneInstances", m_SBSGPUSceneInstances);
			m_SpotShadowMaskedPass->SetInput("ObjectIndexes", m_SBSObjectIndexes);
			SetRenderPassInputIfValid(m_SpotShadowMaskedPass, "GPUMaterials", m_SBSGPUMaterials);
			SetRenderPassInputIfValid(m_SpotShadowMaskedPass, "r_MaterialSampler", Renderer::GetRepeatSampler());
			m_SpotShadowMaskedPass->SetBindlessTextures(m_BindlessTextures);
			LUX_CORE_VERIFY(m_SpotShadowMaskedPass->Validate());
			m_SpotShadowMaskedPass->Bake();

			m_SpotShadowPassMaterial = Material::Create(pipelineSpec.Shader, "SpotShadowPass");
		}

		// ── Pre-depth pass ────────────────────────────────────────────────────
		m_PreDepthPass = CreateDepthPass(vertexLayout, 1, m_PreDepthVariants);
		m_PreDepthMaterial = Material::Create(m_PreDepthPass->GetPipeline()->GetShader(), "PreDepth");

		// ── Hierarchical depth + SSR pre-integration ──────────────────────────
		{
			TextureSpecification hzbSpec;
			hzbSpec.Format = ImageFormat::RED32F;
			hzbSpec.Width = 1;
			hzbSpec.Height = 1;
			hzbSpec.SamplerWrap = TextureWrap::Clamp;
			hzbSpec.SamplerFilter = TextureFilter::Nearest;
			hzbSpec.Storage = true;
			hzbSpec.GenerateMips = true;
			hzbSpec.DebugName = "HierarchicalZ";
			m_HierarchicalDepthTexture.Texture = Texture2D::Create(hzbSpec);
			hzbSpec.DebugName = "HierarchicalFarZ";
			m_HierarchicalFarDepthTexture.Texture = Texture2D::Create(hzbSpec);

			ComputePassSpecification hzbPassSpec;
			hzbPassSpec.DebugName = "HierarchicalDepth";
			hzbPassSpec.Pipeline = PipelineCompute::Create(Renderer::GetShaderLibrary()->Get("HZB"));
			m_HierarchicalDepthPass = ComputePass::Create(hzbPassSpec);
			m_HierarchicalDepthPass->SetInput("r_DefaultSampler", Renderer::GetDefaultSampler());
			m_HierarchicalDepthPass->SetInput("r_PointSampler", Renderer::GetPointSampler());
			m_HierarchicalDepthPass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
			LUX_CORE_VERIFY(m_HierarchicalDepthPass->Validate());
			m_HierarchicalDepthPass->Bake();

			TextureSpecification visibilitySpec;
			visibilitySpec.Format = ImageFormat::RED8UN;
			visibilitySpec.Width = 1;
			visibilitySpec.Height = 1;
			visibilitySpec.SamplerWrap = TextureWrap::Clamp;
			visibilitySpec.SamplerFilter = TextureFilter::Linear;
			visibilitySpec.Storage = true;
			visibilitySpec.GenerateMips = true;
			visibilitySpec.DebugName = "Pre-Integration";
			m_PreIntegrationVisibilityTexture.Texture = Texture2D::Create(visibilitySpec);

			ComputePassSpecification preIntegrationSpec;
			preIntegrationSpec.DebugName = "Pre-Integration";
			preIntegrationSpec.Pipeline = PipelineCompute::Create(Renderer::GetShaderLibrary()->Get("Pre-Integration"));
			m_PreIntegrationPass = ComputePass::Create(preIntegrationSpec);
			m_PreIntegrationPass->SetInput("r_DefaultSampler", Renderer::GetDefaultSampler());
			m_PreIntegrationPass->SetInput("r_PointSampler", Renderer::GetPointSampler());
			m_PreIntegrationPass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
			LUX_CORE_VERIFY(m_PreIntegrationPass->Validate());
			m_PreIntegrationPass->Bake();

			TextureSpecification preConvolutionSpec;
			// 16F: a blurred scene-color mip chain for SSR needs HDR range, not
			// fp32 precision — half the bandwidth/memory. Matches Pre-Convolution.glsl.
			preConvolutionSpec.Format = ImageFormat::RGBA16F;
			preConvolutionSpec.Width = 1;
			preConvolutionSpec.Height = 1;
			preConvolutionSpec.SamplerWrap = TextureWrap::Clamp;
			preConvolutionSpec.Storage = true;
			preConvolutionSpec.GenerateMips = true;
			preConvolutionSpec.DebugName = "Pre-Convoluted";
			m_PreConvolutedTexture.Texture = Texture2D::Create(preConvolutionSpec);

			ComputePassSpecification preConvolutionPassSpec;
			preConvolutionPassSpec.DebugName = "Pre-Convolution";
			preConvolutionPassSpec.Pipeline = PipelineCompute::Create(Renderer::GetShaderLibrary()->Get("Pre-Convolution"));
			m_PreConvolutionComputePass = ComputePass::Create(preConvolutionPassSpec);
			m_PreConvolutionComputePass->SetInput("r_DefaultSampler", Renderer::GetDefaultSampler());
			m_PreConvolutionComputePass->SetInput("r_PointSampler", Renderer::GetPointSampler());
			m_PreConvolutionComputePass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
			LUX_CORE_VERIFY(m_PreConvolutionComputePass->Validate());
			m_PreConvolutionComputePass->Bake();
		}

		// ── Mesh culling / GPU-driven indirect pass ─────────────────────────
		// Skinning: the pipeline, and the two buffers every skinned proxy shares (grown on demand, FlushDrawList).
		{
			m_SkinningPipeline = PipelineCompute::Create(Renderer::GetShaderLibrary()->Get("Skinning"));
			StorageBufferSpecification skinSpecification;
			skinSpecification.GPUOnly = true;
			skinSpecification.DebugName = "SkinPalette";
			m_SBSSkinPalette = StorageBufferSet::Create(skinSpecification, sizeof(glm::mat4) * 64);
			skinSpecification.DebugName = "SkinnedVertices";
			skinSpecification.VertexBuffer = true;
			m_SBSSkinnedVertices = StorageBufferSet::Create(skinSpecification, sizeof(PackedVertex) * 1024);

			skinSpecification.VertexBuffer = false;
			skinSpecification.DebugName = "SkinnedCullData";
			m_SBSSkinnedCullData = StorageBufferSet::Create(skinSpecification, sizeof(glm::uvec4) * 256);
			skinSpecification.DrawIndirect = true;
			skinSpecification.DebugName = "SkinnedDispatchArgs";
			m_SBSSkinnedDispatchArgs = StorageBufferSet::Create(skinSpecification, sizeof(glm::uvec4) * 64);

			ComputePassSpecification cullSpec;
			cullSpec.DebugName = "SkinnedCulling";
			cullSpec.Pipeline = PipelineCompute::Create(Renderer::GetShaderLibrary()->Get("SkinnedCulling"));
			m_SkinnedCullingPass = ComputePass::Create(cullSpec);
			m_SkinnedCullingPass->SetInput("SkinnedCullData", m_SBSSkinnedCullData);
			m_SkinnedCullingPass->SetInput("SkinnedDispatchArgs", m_SBSSkinnedDispatchArgs);
			m_SkinnedCullingPass->SetInput("IndirectDrawCommands", m_SBSIndirectDrawCommands);
			LUX_CORE_VERIFY(m_SkinnedCullingPass->Validate());
			m_SkinnedCullingPass->Bake();
		}

		{
			ComputePassSpecification computeSpec;
			computeSpec.DebugName = "MeshCulling";
			computeSpec.Pipeline = PipelineCompute::Create(Renderer::GetShaderLibrary()->Get("MeshCulling"));

			m_MeshCullingPass = ComputePass::Create(computeSpec);
			m_MeshCullingPass->SetInput("MeshCullDrawData", m_SBSMeshCullDrawData);
			m_MeshCullingPass->SetInput("ObjectIndexes", m_SBSObjectIndexes);
			m_MeshCullingPass->SetInput("GPUSceneInstances", m_SBSGPUSceneInstances);
			m_MeshCullingPass->SetInput("VisibleObjectIndexes", m_SBSVisibleObjectIndexes);
			m_MeshCullingPass->SetInput("IndirectDrawCommands", m_SBSIndirectDrawCommands);
			m_MeshCullingPass->SetInput("u_HZB", m_HierarchicalFarDepthTexture.Texture);
			m_MeshCullingPass->SetInput("r_PointSampler", Renderer::GetPointSampler());
			LUX_CORE_VERIFY(m_MeshCullingPass->Validate());
			m_MeshCullingPass->Bake();

			// The early cull writes its instances into ObjectIndexes (past every CPU-built range), where the
			// depth prepass reads them: its output binding is the ObjectIndexes buffer itself.
			ComputePassSpecification earlySpec;
			earlySpec.DebugName = "MeshEarlyCulling";
			earlySpec.Pipeline = PipelineCompute::Create(Renderer::GetShaderLibrary()->Get("MeshCulling"));
			m_MeshEarlyCullingPass = ComputePass::Create(earlySpec);
			m_MeshEarlyCullingPass->SetInput("MeshCullDrawData", m_SBSMeshCullDrawData);
			m_MeshEarlyCullingPass->SetInput("ObjectIndexes", m_SBSObjectIndexes);
			m_MeshEarlyCullingPass->SetInput("GPUSceneInstances", m_SBSGPUSceneInstances);
			m_MeshEarlyCullingPass->SetInput("VisibleObjectIndexes", m_SBSObjectIndexes);
			m_MeshEarlyCullingPass->SetInput("IndirectDrawCommands", m_SBSIndirectDrawCommands);
			m_MeshEarlyCullingPass->SetInput("u_HZB", m_HierarchicalFarDepthTexture.Texture);
			m_MeshEarlyCullingPass->SetInput("r_PointSampler", Renderer::GetPointSampler());
			LUX_CORE_VERIFY(m_MeshEarlyCullingPass->Validate());
			m_MeshEarlyCullingPass->Bake();

			// The shadow cull writes the shadow passes' instances into ObjectIndexes as well.
			ComputePassSpecification shadowSpec;
			shadowSpec.DebugName = "ShadowCulling";
			shadowSpec.Pipeline = PipelineCompute::Create(Renderer::GetShaderLibrary()->Get("ShadowCulling"));
			m_ShadowCullingPass = ComputePass::Create(shadowSpec);
			m_ShadowCullingPass->SetInput("MeshCullDrawData", m_SBSMeshCullDrawData);
			m_ShadowCullingPass->SetInput("ObjectIndexes", m_SBSObjectIndexes);
			m_ShadowCullingPass->SetInput("GPUSceneInstances", m_SBSGPUSceneInstances);
			m_ShadowCullingPass->SetInput("VisibleObjectIndexes", m_SBSObjectIndexes);
			m_ShadowCullingPass->SetInput("IndirectDrawCommands", m_SBSIndirectDrawCommands);
			LUX_CORE_VERIFY(m_ShadowCullingPass->Validate());
			m_ShadowCullingPass->Bake();

			ComputePassSpecification mergeSpec;
			mergeSpec.DebugName = "MergeDraws";
			mergeSpec.Pipeline = PipelineCompute::Create(Renderer::GetShaderLibrary()->Get("MergeDraws"));
			m_MergeDrawsPass = ComputePass::Create(mergeSpec);
			m_MergeDrawsPass->SetInput("MergedDrawEntries", m_SBSMergedDrawEntries);
			m_MergeDrawsPass->SetInput("IndirectDrawCommands", m_SBSIndirectDrawCommands);
			m_MergeDrawsPass->SetInput("MergedDrawCommands", m_SBSMergedDrawCommands);
			LUX_CORE_VERIFY(m_MergeDrawsPass->Validate());
			m_MergeDrawsPass->Bake();
		}

		// ── Cluster build pass (froxel AABB grid) ────────────────────────────
		{
			ComputePassSpecification computeSpec;
			computeSpec.DebugName = "ClusterBuild";
			computeSpec.Pipeline = PipelineCompute::Create(Renderer::GetShaderLibrary()->Get("ClusterBuild"));

			m_ClusterBuildPass = ComputePass::Create(computeSpec);
			m_ClusterBuildPass->SetInput("Camera", m_UBSCamera);
			m_ClusterBuildPass->SetInput("ClusterAABBBuffer", m_SBSClusterAABBs);
			LUX_CORE_VERIFY(m_ClusterBuildPass->Validate());
			m_ClusterBuildPass->Bake();
		}

		// ── Cluster light assignment pass ────────────────────────────────────
		{
			ComputePassSpecification computeSpec;
			computeSpec.DebugName = "ClusterLightCulling";
			computeSpec.Pipeline = PipelineCompute::Create(Renderer::GetShaderLibrary()->Get("ClusterLightCulling"));

			m_ClusterLightCullingPass = ComputePass::Create(computeSpec);
			m_ClusterLightCullingPass->SetInput("Camera", m_UBSCamera);
			m_ClusterLightCullingPass->SetInput("PointLightData", m_UBSPointLights);
			m_ClusterLightCullingPass->SetInput("SpotLightData", m_UBSSpotLights);
			m_ClusterLightCullingPass->SetInput("ClusterAABBBuffer", m_SBSClusterAABBs);
			m_ClusterLightCullingPass->SetInput("ClusterCounterBuffer", m_SBSClusterLightCounter);
			m_ClusterLightCullingPass->SetInput("PointLightGridBuffer", m_SBSPointLightGrid);
			m_ClusterLightCullingPass->SetInput("SpotLightGridBuffer", m_SBSSpotLightGrid);
			m_ClusterLightCullingPass->SetInput("PointLightIndexListBuffer", m_SBSPointLightIndexList);
			m_ClusterLightCullingPass->SetInput("SpotLightIndexListBuffer", m_SBSSpotLightIndexList);
			LUX_CORE_VERIFY(m_ClusterLightCullingPass->Validate());
			m_ClusterLightCullingPass->Bake();
		}

		// ── Scene color, GBuffer, forward fallback, and deferred lighting ─────
		{
			FramebufferSpecification sceneColorSpec;
			sceneColorSpec.Width = m_ViewportWidth;
			sceneColorSpec.Height = m_ViewportHeight;
			sceneColorSpec.Attachments = { ImageFormat::RGBA16F };
			sceneColorSpec.ClearColor = { 0.0f, 0.0f, 0.0f, 1.0f };
			sceneColorSpec.DebugName = "SceneColorHDR";
			m_SceneColorFramebuffer = Framebuffer::Create(sceneColorSpec);

			FramebufferTextureSpecification gbufferBaseColor = ImageFormat::RGBA16F;
			FramebufferTextureSpecification gbufferNormal = ImageFormat::RGBA16F;
			FramebufferTextureSpecification gbufferMetalRough = ImageFormat::RGBA;
			// Material + object IDs packed into one RG32UI target (one fewer
			// full-res attachment write/clear per frame).
			FramebufferTextureSpecification gbufferMaterialObjectID = ImageFormat::RG32UI;
			// Emission is written straight into scene color, over the sky already there; deferred
			// lighting then blends the lit result on top. Loaded, never cleared: the sky must survive.
			FramebufferTextureSpecification gbufferEmissive = ImageFormat::RGBA16F;
			gbufferEmissive.LoadOp = AttachmentLoadOp::Load;
			gbufferBaseColor.Blend = false;
			gbufferNormal.Blend = false;
			gbufferMetalRough.Blend = false;
			gbufferMaterialObjectID.Blend = false;
			gbufferEmissive.Blend = false;

			FramebufferSpecification gbufferSpec;
			gbufferSpec.Width = m_ViewportWidth;
			gbufferSpec.Height = m_ViewportHeight;
			gbufferSpec.Attachments = {
				gbufferBaseColor,
				gbufferNormal,
				gbufferMetalRough,
				gbufferMaterialObjectID,
				gbufferEmissive,
				ImageFormat::DEPTH32FSTENCIL8UINT
			};
			gbufferSpec.ExistingImages[4] = m_SceneColorFramebuffer->GetImage(0);
			gbufferSpec.ExistingImages[5] = m_PreDepthPass->GetDepthOutput();
			gbufferSpec.ClearColor = { 0.0f, 0.0f, 0.0f, 0.0f };
			gbufferSpec.ClearDepthOnLoad = false;
			gbufferSpec.Blend = false;
			gbufferSpec.DebugName = "GBuffer";
			m_GeometryPassFramebuffer = Framebuffer::Create(gbufferSpec);

			// Mesh particles: the G-buffer's images, loaded; they write the depth the prepass left.
			{
				FramebufferSpecification particleSpec = gbufferSpec;
				// 4 (scene color) and 5 (depth) are borrowed already.
				for (uint32_t i = 0; i < 4; i++)
					particleSpec.ExistingImages[i] = m_GeometryPassFramebuffer->GetImage(i);
				particleSpec.ClearColorOnLoad = false;
				for (auto& attachment : particleSpec.Attachments.Attachments)
					attachment.LoadOp = AttachmentLoadOp::Load;
				particleSpec.DebugName = "ParticleMeshes";

				PipelineSpecification meshParticleSpec;
				meshParticleSpec.DebugName = "ParticleMeshes";
				meshParticleSpec.Shader = Renderer::GetShaderLibrary()->Get("ParticleMesh");
				meshParticleSpec.TargetFramebuffer = Framebuffer::Create(particleSpec);
				meshParticleSpec.Layout = vertexLayout;
				meshParticleSpec.DepthOperator = DepthCompareOperator::GreaterOrEqual;
				meshParticleSpec.DepthWrite = true;
				RenderPassSpecification meshPassSpec;
				meshPassSpec.DebugName = "ParticleMeshPass";
				meshPassSpec.Pipeline = Pipeline::Create(meshParticleSpec);
				m_ParticleMeshPass = RenderPass::Create(meshPassSpec);
				m_ParticleMeshMaterial = Material::Create(meshParticleSpec.Shader, "ParticleMeshes");
			}

			// Blade grass: the same loaded images and depth write as the mesh particles.
			{
				FramebufferSpecification grassSpec = gbufferSpec;
				for (uint32_t i = 0; i < 4; i++)
					grassSpec.ExistingImages[i] = m_GeometryPassFramebuffer->GetImage(i);
				grassSpec.ClearColorOnLoad = false;
				for (auto& attachment : grassSpec.Attachments.Attachments)
					attachment.LoadOp = AttachmentLoadOp::Load;
				grassSpec.DebugName = "Grass";
				m_Grass = Ref<GrassRenderer>::Create(Framebuffer::Create(grassSpec), m_UBSCamera, m_UBSRendererData);
				m_Grass->CreateShadowPasses({ m_ShadowMapPasses[0]->GetPipeline()->GetSpecification(), m_ShadowMapPasses[1]->GetPipeline()->GetSpecification() },
					m_UBSShadow);
			}

			PipelineSpecification pipelineSpec;
			pipelineSpec.DebugName = "GBuffer-Static";
			const auto shaders = Renderer::GetShaderLibrary();
			m_VirtualTextureFeedbackSupported = RHIDevice::SupportsFragmentStorageAtomics() &&
				shaders->GetShaders().contains("GBuffer_VirtualTexture") && shaders->GetShaders().contains("Transparent_VirtualTexture");
			pipelineSpec.Shader = shaders->Get(m_VirtualTextureFeedbackSupported ? "GBuffer_VirtualTexture" : "GBuffer_Static");
			pipelineSpec.TargetFramebuffer = m_GeometryPassFramebuffer;
			pipelineSpec.Layout = vertexLayout;
			// Vertex colour and UV1 (Mesh.h VertexAttributes), for material graphs; the transparent
			// pipelines below copy this spec and so read it too.
			pipelineSpec.AttributeLayout = {
				{ ShaderDataType::UByte4N, "a_Color" },
				{ ShaderDataType::Half2,   "a_TexCoord1" }
			};
			pipelineSpec.DepthOperator = DepthCompareOperator::Equal;
			pipelineSpec.DepthWrite = false;
			m_GeometryPipeline = Pipeline::Create(pipelineSpec);

			PipelineSpecification twoSidedPipelineSpec = pipelineSpec;
			twoSidedPipelineSpec.DebugName = "GBuffer-Static-TwoSided";
			twoSidedPipelineSpec.BackfaceCulling = false;
			m_GeometryTwoSidedPipeline = Pipeline::Create(twoSidedPipelineSpec);

			PipelineSpecification mirroredPipelineSpec = pipelineSpec;
			mirroredPipelineSpec.DebugName = "GBuffer-Static-Mirrored";
			mirroredPipelineSpec.Mirrored = true;
			m_GeometryMirroredPipeline = Pipeline::Create(mirroredPipelineSpec);

			PipelineSpecification twoSidedMirroredPipelineSpec = twoSidedPipelineSpec;
			twoSidedMirroredPipelineSpec.DebugName = "GBuffer-Static-TwoSided-Mirrored";
			twoSidedMirroredPipelineSpec.Mirrored = true;
			m_GeometryTwoSidedMirroredPipeline = Pipeline::Create(twoSidedMirroredPipelineSpec);

			RenderPassSpecification rpSpec;
			rpSpec.DebugName = "GBufferPass";
			rpSpec.Pipeline = m_GeometryPipeline;
			m_GeometryPass = RenderPass::Create(rpSpec);
			m_GeometryPass->SetOptionalInput("SceneData", m_UBSScene);
			BindSceneRenderPassInputs(m_GeometryPass, PassInputCamera | PassInputRenderer | PassInputMaterialScene);
			SetRenderPassInputIfValid(m_GeometryPass, "DecalList", m_SBSDecals);
			{
				// Baked indirect diffuse inputs: zeroed (no lightmap) until a lightmap is set; never null, so the pass validates.
				StorageBufferSpecification lightmapSpec;
				lightmapSpec.DebugName = "Lightmap Rects";
				constexpr std::array<uint32_t, 64> emptyLightmap{};
				m_LightmapRects = StorageBuffer::Create(sizeof(emptyLightmap), lightmapSpec, emptyLightmap.data());
				lightmapSpec.DebugName = "Lightmap Atlas";
				m_LightmapAtlas = StorageBuffer::Create(sizeof(emptyLightmap), lightmapSpec, emptyLightmap.data());
				StorageBufferSpecification probeSpec;
				probeSpec.DebugName = "GI Probes";
				constexpr std::array<glm::vec4, 3> emptyProbes{};
				m_GIProbes = StorageBuffer::Create(sizeof(emptyProbes), probeSpec, emptyProbes.data());
				SetRenderPassInputIfValid(m_GeometryPass, "GIProbes", m_GIProbes);
				SetRenderPassInputIfValid(m_GeometryPass, "LightmapRects", m_LightmapRects);
				SetRenderPassInputIfValid(m_GeometryPass, "LightmapAtlas", m_LightmapAtlas);
			}
			LUX_CORE_VERIFY(m_GeometryPass->Validate());
			m_GeometryPass->Bake();

			if (Renderer::SupportsMeshShaders())
			{
				PipelineSpecification meshletSpec = m_GeometryPipeline->GetSpecification();
				meshletSpec.Shader = Renderer::GetShaderLibrary()->Get(m_VirtualTextureFeedbackSupported ? "GBuffer_VirtualTexture_Meshlet" : "GBuffer_Meshlet");
				meshletSpec.Layout = {};
				meshletSpec.AttributeLayout = {};
				for (uint32_t variant = 0; variant < 4; variant++)
				{
					PipelineSpecification spec = meshletSpec;
					spec.DebugName = "GBuffer-Meshlet-" + std::to_string(variant);
					spec.BackfaceCulling = (variant & 1u) == 0;
					spec.Mirrored = (variant & 2u) != 0;
					m_GeometryMeshletPipelines[variant] = Pipeline::Create(spec);
				}

				RenderPassSpecification meshletPassSpec;
				meshletPassSpec.DebugName = "GBufferMeshletPass";
				meshletPassSpec.Pipeline = m_GeometryMeshletPipelines[0];
				m_GeometryMeshletPass = RenderPass::Create(meshletPassSpec);
				m_GeometryMeshletPass->SetOptionalInput("SceneData", m_UBSScene);
				BindSceneRenderPassInputs(m_GeometryMeshletPass, PassInputCamera | PassInputRenderer | PassInputMaterialScene);
				SetRenderPassInputIfValid(m_GeometryMeshletPass, "DecalList", m_SBSDecals);
				SetRenderPassInputIfValid(m_GeometryMeshletPass, "GIProbes", m_GIProbes);
				SetRenderPassInputIfValid(m_GeometryMeshletPass, "LightmapRects", m_LightmapRects);
				SetRenderPassInputIfValid(m_GeometryMeshletPass, "LightmapAtlas", m_LightmapAtlas);
				m_GeometryMeshletPass->SetInput("IndirectDrawCommands", m_SBSIndirectDrawCommands);
				LUX_CORE_VERIFY(m_GeometryMeshletPass->Validate());
				m_GeometryMeshletPass->Bake();

				// Shadows: opaque and cutout, directional and spot, from the vertex passes' raster state.
				for (uint32_t spot = 0; spot < 2; spot++)
				{
					for (uint32_t masked = 0; masked < 2; masked++)
					{
						const std::string name = std::string(spot ? "SpotShadowMap" : "DirShadowMap") + (masked ? "_Masked" : "") + "_Meshlet";
						PipelineSpecification spec = (spot ? m_SpotShadowMapPass : m_ShadowMapPass)->GetPipeline()->GetSpecification();
						spec.DebugName = name;
						spec.Shader = Renderer::GetShaderLibrary()->Get(name);
						spec.Layout = {};

						RenderPassSpecification passSpec;
						passSpec.DebugName = name;
						passSpec.Pipeline = Pipeline::Create(spec);
						Ref<RenderPass> pass = RenderPass::Create(passSpec);
						pass->SetInput(spot ? "SpotShadowData" : "ShadowData", spot ? m_UBSSpotShadow : m_UBSShadow);
						pass->SetInput("GPUSceneInstances", m_SBSGPUSceneInstances);
						pass->SetInput("ObjectIndexes", m_SBSObjectIndexes);
						pass->SetInput("RendererData", m_UBSRendererData);
						pass->SetInput("ShadowIndirectDrawCommands", m_SBSIndirectDrawCommands);
						if (masked)
						{
							pass->SetOptionalInput("SceneData", m_UBSScene);
							SetRenderPassInputIfValid(pass, "GPUMaterials", m_SBSGPUMaterials);
							SetRenderPassInputIfValid(pass, "r_MaterialSampler", Renderer::GetRepeatSampler());
							pass->SetBindlessTextures(m_BindlessTextures);
						}
						LUX_CORE_VERIFY(pass->Validate());
						pass->Bake();
						m_ShadowMeshletPasses[spot][masked] = pass;
					}
				}
			}

			// Transparents draw into scene colour and the G-buffer's normal and metal/rough targets.
			FramebufferTextureSpecification forwardSceneColor = ImageFormat::RGBA16F;
			FramebufferTextureSpecification forwardNormal = ImageFormat::RGBA16F;
			FramebufferTextureSpecification forwardMetalRough = ImageFormat::RGBA;
			forwardSceneColor.Blend = false;
			forwardNormal.Blend = false;
			forwardMetalRough.Blend = false;
			// Depth and coverage of the nearest transparent surface, for the world 2D drawn over the frame.
			FramebufferTextureSpecification forwardGlassMask = ImageFormat::RG32F;
			forwardGlassMask.Blend = false;
			forwardGlassMask.LoadOp = AttachmentLoadOp::Clear;
			FramebufferSpecification transparentSpec;
			transparentSpec.Width = m_ViewportWidth;
			transparentSpec.Height = m_ViewportHeight;
			transparentSpec.Attachments = {
				forwardSceneColor,
				forwardNormal,
				forwardMetalRough,
				forwardGlassMask,
				ImageFormat::DEPTH32FSTENCIL8UINT
			};
			transparentSpec.ExistingImages[0] = m_SceneColorFramebuffer->GetImage(0);
			transparentSpec.ExistingImages[1] = m_GeometryPassFramebuffer->GetImage(1);
			transparentSpec.ExistingImages[2] = m_GeometryPassFramebuffer->GetImage(2);
			transparentSpec.ExistingImages[4] = m_PreDepthPass->GetDepthOutput();
			transparentSpec.ClearColorOnLoad = false;
			transparentSpec.ClearDepthOnLoad = false;
			transparentSpec.Blend = true;
			transparentSpec.BlendMode = FramebufferBlendMode::SrcAlphaOneMinusSrcAlpha;
			transparentSpec.DebugName = "TransparentForward";

			pipelineSpec.DebugName = "TransparentForward";
			pipelineSpec.Shader = Renderer::GetShaderLibrary()->Get(m_VirtualTextureFeedbackSupported ? "Transparent_VirtualTexture" : "LuxPBR_Transparent");
			pipelineSpec.TargetFramebuffer = Framebuffer::Create(transparentSpec);
			pipelineSpec.DepthOperator = DepthCompareOperator::GreaterOrEqual;
			pipelineSpec.DepthWrite = false;
			m_TransparentGeometryPipeline = Pipeline::Create(pipelineSpec);

			PipelineSpecification backFacesPipelineSpec = pipelineSpec;
			backFacesPipelineSpec.DebugName = "TransparentForward-BackFaces";
			backFacesPipelineSpec.FrontFaceCulling = true;
			m_TransparentBackFacesPipeline = Pipeline::Create(backFacesPipelineSpec);

			PipelineSpecification transparentMirroredPipelineSpec = pipelineSpec;
			transparentMirroredPipelineSpec.DebugName = "TransparentForward-Mirrored";
			transparentMirroredPipelineSpec.Mirrored = true;
			m_TransparentMirroredPipeline = Pipeline::Create(transparentMirroredPipelineSpec);

			PipelineSpecification backFacesMirroredPipelineSpec = backFacesPipelineSpec;
			backFacesMirroredPipelineSpec.DebugName = "TransparentForward-BackFaces-Mirrored";
			backFacesMirroredPipelineSpec.Mirrored = true;
			m_TransparentBackFacesMirroredPipeline = Pipeline::Create(backFacesMirroredPipelineSpec);

			rpSpec.DebugName = "TransparentForwardPass";
			rpSpec.Pipeline = m_TransparentGeometryPipeline;
			m_GeometryPassTransparent = RenderPass::Create(rpSpec);
			BindSceneRenderPassInputs(m_GeometryPassTransparent, PassInputPBRLighting | PassInputMaterialScene | PassInputDepth);
			// Rebound every frame in TransparentForwardPass: the pre-convolved scene with refraction, black without.
			m_GeometryPassTransparent->SetInput("u_RefractionSource", Renderer::GetBlackTexture());
			BindTransparentCloudShadows(nullptr);
			m_GeometryPassTransparent->SetInput("u_CloudSkyMap", Renderer::GetBlackTexture());
			m_GeometryPassTransparent->SetInput("AreaLightData", m_UBSAreaLights);
			m_GeometryPassTransparent->SetInput("u_LTCMatrixTexture", Renderer::GetLTCMatrixTexture());
			m_GeometryPassTransparent->SetInput("u_LTCAmplitudeTexture", Renderer::GetLTCAmplitudeTexture());
			BindProbeInputs(m_GeometryPassTransparent);
			LUX_CORE_VERIFY(m_GeometryPassTransparent->Validate());
			m_GeometryPassTransparent->Bake();

			// GTAO images are shared by the compute chain, AO composite, and debug
			// views. Keep them alive independently of the optional AO composite pass.
			{
				ImageSpecification gtaoImageSpec;
				gtaoImageSpec.Format = ImageFormat::RED32UI;
				gtaoImageSpec.Usage = ImageUsage::Storage;
				gtaoImageSpec.DebugName = "GTAO";
				m_GTAOOutputImage = Image2D::Create(gtaoImageSpec);

				gtaoImageSpec.DebugName = "GTAO-Denoise";
				m_GTAODenoiseImage = Image2D::Create(gtaoImageSpec);

				gtaoImageSpec.Format = ImageFormat::RED8UN;
				gtaoImageSpec.DebugName = "GTAO-Edges";
				m_GTAOEdgesOutputImage = Image2D::Create(gtaoImageSpec);

				gtaoImageSpec.Format = ImageFormat::RED32UI;
				gtaoImageSpec.DebugName = "GTAO-History-A";
				gtaoImageSpec.DebugName = "GTAO-History-B";

				m_GTAOFinalImage = (m_Options.GTAODenoisePasses % 2 != 0) ? m_GTAODenoiseImage : m_GTAOOutputImage;
			}

			FramebufferSpecification deferredSpec;
			deferredSpec.Width = m_ViewportWidth;
			deferredSpec.Height = m_ViewportHeight;
			// Additive over the emission the G-buffer pass wrote into scene color.
			FramebufferTextureSpecification deferredColor = ImageFormat::RGBA16F;
			deferredColor.BlendMode = FramebufferBlendMode::Additive;
			deferredSpec.Attachments = { deferredColor };
			deferredSpec.ExistingImages[0] = m_SceneColorFramebuffer->GetImage(0);
			deferredSpec.ClearColorOnLoad = false;
			deferredSpec.Blend = true;
			deferredSpec.DebugName = "DeferredLighting";

			PipelineSpecification deferredPipelineSpec;
			deferredPipelineSpec.DebugName = "DeferredLighting";
			deferredPipelineSpec.Shader = Renderer::GetShaderLibrary()->Get("DeferredLighting");
			deferredPipelineSpec.TargetFramebuffer = Framebuffer::Create(deferredSpec);
			deferredPipelineSpec.DepthTest = false;
			deferredPipelineSpec.DepthWrite = false;
			deferredPipelineSpec.Layout = {
				{ ShaderDataType::Float3, "a_Position" },
				{ ShaderDataType::Float2, "a_TexCoord" },
			};
			m_DeferredLightingPipeline = Pipeline::Create(deferredPipelineSpec);

			rpSpec.DebugName = "DeferredLightingPass";
			rpSpec.Pipeline = m_DeferredLightingPipeline;
			m_DeferredLightingPass = RenderPass::Create(rpSpec);
			BindSceneRenderPassInputs(m_DeferredLightingPass, PassInputPBRLighting | PassInputMaterialScene | PassInputDepth | PassInputGBuffer);
			m_DeferredLightingPass->SetInput("u_DepthTexture", m_PreDepthPass->GetDepthOutput());
			// Rebound every frame in BeginScene: the resolved GTAO image, or white when GTAO is off.
			m_DeferredLightingPass->SetInput("u_AmbientOcclusion", Renderer::GetWhiteTexture());
			m_DeferredLightingPass->SetInput("u_CloudShadowMask", Renderer::GetWhiteTexture());
			{
				ImageSpecification sky;
				sky.DebugName = "FogSkyMap";
				sky.Format = ImageFormat::RGBA32F;
				sky.Usage = ImageUsage::Storage;
				sky.Width = sky.Height = FogSkyMapSize;
				m_FogSkyMap = Image2D::Create(sky);
				m_FogSkyMap->Invalidate();
			}
			m_DeferredLightingPass->SetInput("VolumetricFogData", m_UBSVolumetricFog);
			m_DeferredLightingPass->SetInput("u_FogSkyMap", m_FogSkyMap);
			m_DeferredLightingPass->SetInput("u_RTShadowMask", Renderer::GetWhiteTexture()); // the ray-traced directional shadow mask while that option is on
			m_DeferredLightingPass->SetInput("r_PointSampler", Renderer::GetPointSampler());
			m_DeferredLightingPass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
			BindProbeInputs(m_DeferredLightingPass);
			LUX_CORE_VERIFY(m_DeferredLightingPass->Validate());
			m_DeferredLightingPass->Bake();
			m_DeferredLightingMaterial = Material::Create(deferredPipelineSpec.Shader, "DeferredLighting");

			// Area lights: a second additive full-screen pass, only in the graph when the frame has
			// area lights, so the deferred lighting shader never carries the LTC code's registers.
			FramebufferSpecification areaSpec = deferredSpec;
			areaSpec.DebugName = "AreaLights";

			PipelineSpecification areaPipelineSpec = deferredPipelineSpec;
			areaPipelineSpec.DebugName = "AreaLights";
			areaPipelineSpec.Shader = Renderer::GetShaderLibrary()->Get("DeferredLighting_Area");
			areaPipelineSpec.TargetFramebuffer = Framebuffer::Create(areaSpec);

			rpSpec.DebugName = "AreaLightPass";
			rpSpec.Pipeline = Pipeline::Create(areaPipelineSpec);
			m_AreaLightPass = RenderPass::Create(rpSpec);
			BindSceneRenderPassInputs(m_AreaLightPass, PassInputCommonScene | PassInputShadowMaps | PassInputDepth | PassInputGBuffer);
			m_AreaLightPass->SetInput("AreaLightData", m_UBSAreaLights);
			m_AreaLightPass->SetInput("u_LTCMatrixTexture", Renderer::GetLTCMatrixTexture());
			m_AreaLightPass->SetInput("u_LTCAmplitudeTexture", Renderer::GetLTCAmplitudeTexture());
			LUX_CORE_VERIFY(m_AreaLightPass->Validate());
			m_AreaLightPass->Bake();
			// Particles: camera-facing instanced quads in scene color, HDR, one pass per blend mode (a pipeline's blend state
			// comes from its framebuffer). No depth attachment: Particles.glsl reads PreDepth for the depth test and the soft edge.
			{
				const float corners[] = { -0.5f, -0.5f, 0.5f, -0.5f, 0.5f, 0.5f, -0.5f, 0.5f };
				const uint32_t indices[] = { 0, 1, 2, 2, 3, 0 };
				m_ParticleQuadVertices = VertexBuffer::Create(Buffer(corners, sizeof(corners)));
				m_ParticleQuadIndices = IndexBuffer::Create(Buffer(indices, sizeof(indices)));
				const uint32_t framesInFlight = Renderer::GetConfig().FramesInFlight;
				for (uint32_t i = 0; i < framesInFlight; i++)
					m_ParticleInstanceBuffers.push_back(VertexBuffer::Create(static_cast<uint64_t>(c_MaxParticlesPerFrame) * sizeof(Particles::Instance)));

				StorageBufferSpecification recordSpec;
				recordSpec.DebugName = "ParticleRecords";
				m_ParticleRecords = StorageBuffer::Create(c_ParticleRecordVec4s * sizeof(glm::vec4), recordSpec);
				recordSpec.DebugName = "ParticleState";
				m_ParticleState = StorageBuffer::Create(c_ParticleRecordVec4s * sizeof(glm::vec4), recordSpec);
				recordSpec.DebugName = "ParticleSorted";
				m_ParticleSorted = StorageBuffer::Create(c_ParticleRecordVec4s / 3 * sizeof(uint32_t), recordSpec);
				recordSpec.DebugName = "ParticleHistogram";
				m_ParticleHistogram = StorageBuffer::Create(c_MaxSortedParticleSystems * c_ParticleSortBuckets * sizeof(uint32_t), recordSpec);
				recordSpec.DebugName = "ParticleColliders";
				m_ParticleColliderBuffer = StorageBuffer::Create(c_MaxParticleColliders * sizeof(Particles::Collider), recordSpec);

				ComputePassSpecification simulateSpec;
				simulateSpec.DebugName = "ParticleSimulate";
				simulateSpec.Pipeline = PipelineCompute::Create(Renderer::GetShaderLibrary()->Get("ParticleSimulate"));
				m_ParticleSimulatePass = ComputePass::Create(simulateSpec);
				m_ParticleSimulatePass->SetInput("Camera", m_UBSCamera);
				m_ParticleSimulatePass->SetInput("ParticleRecords", m_ParticleRecords);
				m_ParticleSimulatePass->SetInput("ParticleState", m_ParticleState);
				m_ParticleSimulatePass->SetInput("ParticleSorted", m_ParticleSorted);
				m_ParticleSimulatePass->SetInput("ParticleHistogram", m_ParticleHistogram);
				m_ParticleSimulatePass->SetInput("ParticleColliders", m_ParticleColliderBuffer);
				m_ParticleSimulatePass->SetInput("u_DepthTexture", m_PreDepthPass->GetDepthOutput());
				m_ParticleSimulatePass->SetInput("r_PointSampler", Renderer::GetPointSampler());
				LUX_CORE_VERIFY(m_ParticleSimulatePass->Validate());
				m_ParticleSimulatePass->Bake();
				if (RHIDevice::SupportsRayQuery())
				{
					ComputePassSpecification instanceSpec;
					instanceSpec.DebugName = "ParticleRTInstances";
					instanceSpec.Pipeline = PipelineCompute::Create(Renderer::GetShaderLibrary()->Get("ParticleRTInstances"));
					m_ParticleRTInstancePass = ComputePass::Create(instanceSpec);
					m_ParticleRTInstancePass->SetInput("ParticleRecords", m_ParticleRecords);
					m_ParticleRTInstancePass->SetInput("ParticleState", m_ParticleState);
					// The outputs are the ray tracing scene's (SubmitRayTracingParticles); any buffer stands in until then.
					m_ParticleRTInstancePass->SetInput("RTInstances", m_ParticleSorted);
					m_ParticleRTInstancePass->SetInput("ParticleTLASRows", m_ParticleSorted);
					LUX_CORE_VERIFY(m_ParticleRTInstancePass->Validate());
					m_ParticleRTInstancePass->Bake();
				}
				BindSceneRenderPassInputs(m_ParticleMeshPass, PassInputCamera | PassInputSamplers);
				m_ParticleMeshPass->SetInput("ParticleRecords", m_ParticleRecords);
				m_ParticleMeshPass->SetInput("ParticleState", m_ParticleState);
				LUX_CORE_VERIFY(m_ParticleMeshPass->Validate());
				m_ParticleMeshPass->Bake();

				const Ref<Shader> shadowShader = Renderer::GetShaderLibrary()->Get("ParticleShadow");
				for (uint32_t cascade = 0; cascade < ShadowCascadeCount; cascade++)
				{
					PipelineSpecification spec = m_ShadowMapDynamicPasses[cascade]->GetPipeline()->GetSpecification();
					spec.DebugName = "ParticleShadows";
					spec.Shader = shadowShader;
					RenderPassSpecification passSpec;
					passSpec.DebugName = "ParticleShadowPass";
					passSpec.Pipeline = Pipeline::Create(spec);
					m_ParticleShadowPasses[cascade] = RenderPass::Create(passSpec);
					m_ParticleShadowPasses[cascade]->SetInput("ShadowData", m_UBSShadow);
					m_ParticleShadowPasses[cascade]->SetInput("SpotShadowData", m_UBSSpotShadow);
					m_ParticleShadowPasses[cascade]->SetInput("ParticleRecords", m_ParticleRecords);
					m_ParticleShadowPasses[cascade]->SetInput("ParticleState", m_ParticleState);
					LUX_CORE_VERIFY(m_ParticleShadowPasses[cascade]->Validate());
					m_ParticleShadowPasses[cascade]->Bake();
				}
				{
					PipelineSpecification spec = m_SpotShadowDynamicPass->GetPipeline()->GetSpecification();
					spec.DebugName = "ParticleSpotShadows";
					spec.Shader = shadowShader;
					RenderPassSpecification passSpec;
					passSpec.DebugName = "ParticleSpotShadowPass";
					passSpec.Pipeline = Pipeline::Create(spec);
					m_ParticleSpotShadowPass = RenderPass::Create(passSpec);
					m_ParticleSpotShadowPass->SetInput("ShadowData", m_UBSShadow);
					m_ParticleSpotShadowPass->SetInput("SpotShadowData", m_UBSSpotShadow);
					m_ParticleSpotShadowPass->SetInput("ParticleRecords", m_ParticleRecords);
					m_ParticleSpotShadowPass->SetInput("ParticleState", m_ParticleState);
					LUX_CORE_VERIFY(m_ParticleSpotShadowPass->Validate());
					m_ParticleSpotShadowPass->Bake();
				}

				VertexBufferLayout instanceLayout = {
					{ ShaderDataType::Float3, "a_Position" },
					{ ShaderDataType::Float,  "a_Rotation" },
					{ ShaderDataType::Float2, "a_Size" },
					{ ShaderDataType::Half2,  "a_ColorRG" },
					{ ShaderDataType::Half2,  "a_ColorBA" },
					{ ShaderDataType::Float4, "a_UVRect" }
				};
				instanceLayout.SetInstanced(true);

				const Ref<Shader> particleShader = Renderer::GetShaderLibrary()->Get("Particles");
				const FramebufferBlendMode blends[3] = { FramebufferBlendMode::SrcAlphaOneMinusSrcAlpha, FramebufferBlendMode::Additive, FramebufferBlendMode::PremultipliedAlpha };
				const char* names[3] = { "Particles-Alpha", "Particles-Additive", "Particles-Premultiplied" };
				for (int i = 0; i < 3; i++)
				{
					FramebufferTextureSpecification particleColor = ImageFormat::RGBA16F;
					particleColor.BlendMode = blends[i];
					FramebufferSpecification particleSpec;
					particleSpec.Width = m_ViewportWidth;
					particleSpec.Height = m_ViewportHeight;
					particleSpec.Attachments = { particleColor };
					particleSpec.ExistingImages[0] = m_SceneColorFramebuffer->GetImage(0);
					particleSpec.ClearColorOnLoad = false;
					particleSpec.Blend = true;
					particleSpec.DebugName = names[i];

					PipelineSpecification particlePipelineSpec;
					particlePipelineSpec.DebugName = names[i];
					particlePipelineSpec.Shader = particleShader;
					particlePipelineSpec.TargetFramebuffer = Framebuffer::Create(particleSpec);
					particlePipelineSpec.BackfaceCulling = false;
					particlePipelineSpec.DepthTest = false;
					particlePipelineSpec.DepthWrite = false;
					particlePipelineSpec.Layout = { { ShaderDataType::Float2, "a_Corner" } };
					particlePipelineSpec.AttributeLayout = instanceLayout;

					RenderPassSpecification particlePassSpec;
					particlePassSpec.DebugName = "ParticlesPass";
					particlePassSpec.Pipeline = Pipeline::Create(particlePipelineSpec);
					m_ParticlePasses[i] = RenderPass::Create(particlePassSpec);
					BindSceneRenderPassInputs(m_ParticlePasses[i], PassInputCamera | PassInputSamplers | PassInputDepth);
					m_ParticlePasses[i]->SetInput("ParticleRecords", m_ParticleRecords);
					m_ParticlePasses[i]->SetInput("ParticleState", m_ParticleState);
					m_ParticlePasses[i]->SetInput("ParticleSorted", m_ParticleSorted);
					m_ParticlePasses[i]->SetInput("u_GlassMask", Renderer::GetBlackTexture()); // set each frame
				BindForwardFog(m_ParticlePasses[i]);
					LUX_CORE_VERIFY(m_ParticlePasses[i]->Validate());
					m_ParticlePasses[i]->Bake();
				}
				m_ParticleMaterial = Material::Create(particleShader, "Particles");
			}

			m_AreaLightMaterial = Material::Create(areaPipelineSpec.Shader, "AreaLights");

			// Editor-only debug view target — not created in the standalone runtime.
			if (m_Specification.EnableEditorRenderTargets)
			{
				FramebufferSpecification debugSpec;
				debugSpec.Width = m_ViewportWidth;
				debugSpec.Height = m_ViewportHeight;
				debugSpec.Attachments = { ImageFormat::RGBA16F };
				debugSpec.ClearColor = { 0.0f, 0.0f, 0.0f, 1.0f };
				debugSpec.DebugName = "GBufferDebug";

				PipelineSpecification debugPipelineSpec = deferredPipelineSpec;
				debugPipelineSpec.DebugName = "GBufferDebug";
				debugPipelineSpec.Shader = Renderer::GetShaderLibrary()->Get("GBufferDebug");
				debugPipelineSpec.TargetFramebuffer = Framebuffer::Create(debugSpec);

				rpSpec.DebugName = "GBufferDebugPass";
				rpSpec.Pipeline = Pipeline::Create(debugPipelineSpec);
				m_GBufferDebugPass = RenderPass::Create(rpSpec);
				BindSceneRenderPassInputs(m_GBufferDebugPass, PassInputCommonScene | PassInputGBuffer | PassInputMaterialScene);
				m_GBufferDebugPass->SetInput("r_PointSampler", Renderer::GetPointSampler());
				LUX_CORE_VERIFY(m_GBufferDebugPass->Validate());
				m_GBufferDebugPass->Bake();
				m_GBufferDebugMaterial = Material::Create(debugPipelineSpec.Shader, "GBufferDebug");
				m_GBufferDebugMaterial->Set("u_Uniforms.Mode", 0u);
			}
		}

		// ── GTAO + AO composite ───────────────────────────────────────────────
		{
			Ref<Shader> gtaoShader = Renderer::GetShaderLibrary()->Get("GTAO");
			ComputePassSpecification gtaoSpec;
			gtaoSpec.DebugName = "GTAO-ComputePass";
			gtaoSpec.Pipeline = PipelineCompute::Create(gtaoShader);
			m_GTAOComputePass = ComputePass::Create(gtaoSpec);
			m_GTAOComputePass->SetInput("u_HiZDepth", m_HierarchicalDepthTexture.Texture);
			m_GTAOComputePass->SetInput("u_HilbertLut", Renderer::GetHilbertLut());
			m_GTAOComputePass->SetInput("u_ViewNormal", GetGeometryNormalOutput());
			m_GTAOComputePass->SetInput("o_AOwBentNormals", m_GTAOOutputImage);
			m_GTAOComputePass->SetInput("o_Edges", m_GTAOEdgesOutputImage);
			m_GTAOComputePass->SetInput("u_samplerPointClamp", Renderer::GetPointSampler());
			m_GTAOComputePass->SetInput("Camera", m_UBSCamera);
			m_GTAOComputePass->SetInput("ScreenData", m_UBSScreenData);
			LUX_CORE_VERIFY(m_GTAOComputePass->Validate());
			m_GTAOComputePass->Bake();

			Ref<Shader> denoiseShader = Renderer::GetShaderLibrary()->Get("GTAO-Denoise");
			m_GTAODenoiseMaterial[0] = Material::Create(denoiseShader, "GTAO-Denoise-Ping");
			m_GTAODenoiseMaterial[1] = Material::Create(denoiseShader, "GTAO-Denoise-Pong");

			ComputePassSpecification denoiseSpec;
			denoiseSpec.DebugName = "GTAO-Denoise";
			denoiseSpec.Pipeline = PipelineCompute::Create(denoiseShader);
			m_GTAODenoisePass[0] = ComputePass::Create(denoiseSpec);
			m_GTAODenoisePass[0]->SetInput("u_Edges", m_GTAOEdgesOutputImage);
			m_GTAODenoisePass[0]->SetInput("u_AOTerm", m_GTAOOutputImage);
			m_GTAODenoisePass[0]->SetInput("o_AOTerm", m_GTAODenoiseImage);
			m_GTAODenoisePass[0]->SetInput("ScreenData", m_UBSScreenData);
			m_GTAODenoisePass[0]->SetInput("r_DefaultSampler", Renderer::GetDefaultSampler());
			m_GTAODenoisePass[0]->SetInput("r_PointSampler", Renderer::GetPointSampler());
			m_GTAODenoisePass[0]->SetInput("r_LinearSampler", Renderer::GetClampSampler());
			LUX_CORE_VERIFY(m_GTAODenoisePass[0]->Validate());
			m_GTAODenoisePass[0]->Bake();

			m_GTAODenoisePass[1] = ComputePass::Create(denoiseSpec);
			m_GTAODenoisePass[1]->SetInput("u_Edges", m_GTAOEdgesOutputImage);
			m_GTAODenoisePass[1]->SetInput("u_AOTerm", m_GTAODenoiseImage);
			m_GTAODenoisePass[1]->SetInput("o_AOTerm", m_GTAOOutputImage);
			m_GTAODenoisePass[1]->SetInput("ScreenData", m_UBSScreenData);
			m_GTAODenoisePass[1]->SetInput("r_DefaultSampler", Renderer::GetDefaultSampler());
			m_GTAODenoisePass[1]->SetInput("r_PointSampler", Renderer::GetPointSampler());
			m_GTAODenoisePass[1]->SetInput("r_LinearSampler", Renderer::GetClampSampler());
			LUX_CORE_VERIFY(m_GTAODenoisePass[1]->Validate());
			m_GTAODenoisePass[1]->Bake();

			FramebufferSpecification aoFramebufferSpec;
			aoFramebufferSpec.Width = m_ViewportWidth;
			aoFramebufferSpec.Height = m_ViewportHeight;
			// Resolves GTAO to a full-resolution occlusion image that deferred lighting applies to
			// indirect light only; direct light already has shadow-map visibility.
			aoFramebufferSpec.Attachments = { ImageFormat::RED8UN };
			aoFramebufferSpec.ClearColorOnLoad = false;
			aoFramebufferSpec.Blend = false;
			aoFramebufferSpec.DebugName = "AO-Composite";

			PipelineSpecification aoPipelineSpec;
			aoPipelineSpec.DebugName = "AO-Composite";
			aoPipelineSpec.TargetFramebuffer = Framebuffer::Create(aoFramebufferSpec);
			aoPipelineSpec.DepthTest = false;
			aoPipelineSpec.DepthWrite = false;
			aoPipelineSpec.Layout = {
				{ ShaderDataType::Float3, "a_Position" },
				{ ShaderDataType::Float2, "a_TexCoord" },
			};
			aoPipelineSpec.Shader = Renderer::GetShaderLibrary()->Get("AO-Composite");

			RenderPassSpecification aoRenderPassSpec;
			aoRenderPassSpec.DebugName = "AO-Composite";
			aoRenderPassSpec.Pipeline = Pipeline::Create(aoPipelineSpec);
			m_AOCompositePass = RenderPass::Create(aoRenderPassSpec);
			if (m_AOCompositePass->IsInputValid("u_GTAOTex"))
			{
				m_AOCompositePass->SetInput("u_GTAOTex", m_GTAOFinalImage);
				m_AOCompositePass->SetInput("u_Depth", m_PreDepthPass->GetDepthOutput());
				m_AOCompositePass->SetInput("u_Normal", GetGeometryNormalOutput());
			}
			m_AOCompositePass->SetInput("Camera", m_UBSCamera);
			m_AOCompositePass->SetInput("r_DefaultSampler", Renderer::GetDefaultSampler());
			m_AOCompositePass->SetInput("r_PointSampler", Renderer::GetPointSampler());
			m_AOCompositePass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
			LUX_CORE_VERIFY(m_AOCompositePass->Validate());
			m_AOCompositePass->Bake();
			m_AOCompositeMaterial = Material::Create(aoPipelineSpec.Shader, "GTAO-Composite");

			// Editor-only AO debug view target — not created in the standalone runtime.
			if (m_Specification.EnableEditorRenderTargets)
			{
			FramebufferSpecification aoDebugFramebufferSpec;
			aoDebugFramebufferSpec.Width = m_ViewportWidth;
			aoDebugFramebufferSpec.Height = m_ViewportHeight;
			aoDebugFramebufferSpec.Attachments = { ImageFormat::RGBA32F };
			aoDebugFramebufferSpec.ClearColor = { 1.0f, 1.0f, 1.0f, 1.0f };
			aoDebugFramebufferSpec.DebugName = "AO-Debug";

			PipelineSpecification aoDebugPipelineSpec = aoPipelineSpec;
			aoDebugPipelineSpec.DebugName = "AO-Debug";
			aoDebugPipelineSpec.TargetFramebuffer = Framebuffer::Create(aoDebugFramebufferSpec);

			RenderPassSpecification aoDebugRenderPassSpec;
			aoDebugRenderPassSpec.DebugName = "AO-Debug";
			aoDebugRenderPassSpec.Pipeline = Pipeline::Create(aoDebugPipelineSpec);
			m_AODebugPass = RenderPass::Create(aoDebugRenderPassSpec);
			if (m_AODebugPass->IsInputValid("u_GTAOTex"))
			{
				m_AODebugPass->SetInput("u_GTAOTex", m_GTAOFinalImage);
				m_AODebugPass->SetInput("u_Depth", m_PreDepthPass->GetDepthOutput());
				m_AODebugPass->SetInput("u_Normal", GetGeometryNormalOutput());
			}
			m_AODebugPass->SetInput("Camera", m_UBSCamera);
			m_AODebugPass->SetInput("r_DefaultSampler", Renderer::GetDefaultSampler());
			m_AODebugPass->SetInput("r_PointSampler", Renderer::GetPointSampler());
			m_AODebugPass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
			LUX_CORE_VERIFY(m_AODebugPass->Validate());
			m_AODebugPass->Bake();
			m_AODebugMaterial = Material::Create(aoPipelineSpec.Shader, "AO-Debug");
			}
		}

		// ── SSR ────────────────────────────────────────────────────────────────
		{
			ImageSpecification ssrImageSpec;
			ssrImageSpec.Format = ImageFormat::RGBA16F;
			ssrImageSpec.Usage = ImageUsage::Storage;
			ssrImageSpec.DebugName = "SSR";
			m_SSRImage = Image2D::Create(ssrImageSpec);
			ssrImageSpec.DebugName = "SSR-History-A";
			ssrImageSpec.DebugName = "SSR-History-B";
			m_SSRFinalImage = m_SSRImage;

			ComputePassSpecification ssrComputeSpec;
			ssrComputeSpec.DebugName = "SSR-Compute";
			ssrComputeSpec.Pipeline = PipelineCompute::Create(Renderer::GetShaderLibrary()->Get("SSR"));
			m_SSRPass = ComputePass::Create(ssrComputeSpec);
			m_SSRPass->SetInput("outColor", m_SSRImage);
			m_SSRPass->SetInput("u_InputColor", m_PreConvolutedTexture.Texture);
			m_SSRPass->SetInput("u_Normal", GetGeometryNormalOutput());
			m_SSRPass->SetInput("u_HiZBuffer", m_HierarchicalDepthTexture.Texture);
			m_SSRPass->SetInput("u_MetalnessRoughness", GetGeometryMetalRoughOutput());
			m_SSRPass->SetInput("u_VisibilityBuffer", m_PreIntegrationVisibilityTexture.Texture);
			m_SSRPass->SetInput("u_BaseColor", GetGeometryBaseColorOutput());
			// Replaced every frame with the frame's environment and ambient occlusion, as deferred lighting's are.
			m_SSRPass->SetInput("u_EnvRadianceTex", Renderer::GetBlackCubeTexture());
			m_SSRPass->SetInput("u_CloudSkyMap", Renderer::GetBlackTexture());
			m_SSRPass->SetInput("u_AmbientOcclusion", Renderer::GetWhiteTexture());
			m_SSRPass->SetInput("u_BRDFLUTTexture", Renderer::GetBRDFLutTexture());
			m_SSRPass->SetInput("SceneData", m_UBSScene);
			m_SSRPass->SetInput("Camera", m_UBSCamera);
			m_SSRPass->SetInput("VolumetricFogData", m_UBSVolumetricFog);
			m_SSRPass->SetInput("ScreenData", m_UBSScreenData);
			m_SSRPass->SetInput("r_DefaultSampler", Renderer::GetDefaultSampler());
			m_SSRPass->SetInput("r_PointSampler", Renderer::GetPointSampler());
			m_SSRPass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
			BindProbeInputs(m_SSRPass);
			LUX_CORE_VERIFY(m_SSRPass->Validate());
			m_SSRPass->Bake();

			FramebufferSpecification ssrCompositeFBSpec;
			ssrCompositeFBSpec.Width = m_ViewportWidth;
			ssrCompositeFBSpec.Height = m_ViewportHeight;
			ssrCompositeFBSpec.Attachments = { ImageFormat::RGBA16F };
			ssrCompositeFBSpec.ExistingImages[0] = GetSceneColorOutput();
			ssrCompositeFBSpec.ClearColorOnLoad = false;
			ssrCompositeFBSpec.Blend = true;
			// The SSR buffer holds what to add to the lit image (SSR.glsl), negative where it replaces brighter sky.
			ssrCompositeFBSpec.BlendMode = FramebufferBlendMode::Additive;
			ssrCompositeFBSpec.DebugName = "SSR-Composite";

			PipelineSpecification ssrCompositePipelineSpec;
			ssrCompositePipelineSpec.DebugName = "SSR-Composite";
			ssrCompositePipelineSpec.Shader = Renderer::GetShaderLibrary()->Get("SSR-Composite");
			ssrCompositePipelineSpec.TargetFramebuffer = Framebuffer::Create(ssrCompositeFBSpec);
			ssrCompositePipelineSpec.DepthTest = false;
			ssrCompositePipelineSpec.DepthWrite = false;
			ssrCompositePipelineSpec.Layout = {
				{ ShaderDataType::Float3, "a_Position" },
				{ ShaderDataType::Float2, "a_TexCoord" },
			};

			RenderPassSpecification ssrRenderPassSpec;
			ssrRenderPassSpec.DebugName = "SSR-Composite";
			ssrRenderPassSpec.Pipeline = Pipeline::Create(ssrCompositePipelineSpec);
			m_SSRCompositePass = RenderPass::Create(ssrRenderPassSpec);
			// Hazel's composite only samples the SSR buffer - no depth/normal/Camera, since the
			// bilateral upscale (the one thing that needed them) is gone. Guarded so a shader
			// that no longer declares an input is skipped instead of erroring.
			m_SSRCompositePass->SetInput("u_SSR", m_SSRImage);
			if (m_SSRCompositePass->IsInputValid("r_DefaultSampler"))
				m_SSRCompositePass->SetInput("r_DefaultSampler", Renderer::GetDefaultSampler());
			if (m_SSRCompositePass->IsInputValid("r_PointSampler"))
				m_SSRCompositePass->SetInput("r_PointSampler", Renderer::GetPointSampler());
			if (m_SSRCompositePass->IsInputValid("r_LinearSampler"))
				m_SSRCompositePass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
			LUX_CORE_VERIFY(m_SSRCompositePass->Validate());
			m_SSRCompositePass->Bake();
			m_SSRCompositeMaterial = Material::Create(ssrCompositePipelineSpec.Shader, "SSR-Composite");
		}

		// ── Selected geometry (isolation for outline) ─────────────────────────
		// Editor-only (selection outline) — not created in the standalone runtime.
		if (m_Specification.EnableEditorRenderTargets)
		{
			FramebufferTextureSpecification selectedMaskAttachment = ImageFormat::RGBA32F;
			selectedMaskAttachment.Blend = false;

			FramebufferSpecification fbSpec;
			fbSpec.Width = m_ViewportWidth;
			fbSpec.Height = m_ViewportHeight;
			fbSpec.Attachments = { selectedMaskAttachment, ImageFormat::Depth };
			fbSpec.ClearColor = { 0.0f, 0.0f, 0.0f, 0.0f };
			fbSpec.DepthClearValue = 0.0f;
			fbSpec.DebugName = "SelectedGeometry";

			PipelineSpecification pipelineSpec;
			pipelineSpec.DebugName = "SelectedGeometry";
			pipelineSpec.Shader = Renderer::GetShaderLibrary()->Get("SelectedGeometry");
			pipelineSpec.TargetFramebuffer = Framebuffer::Create(fbSpec);
			pipelineSpec.Layout = vertexLayout;
			pipelineSpec.DepthOperator = DepthCompareOperator::GreaterOrEqual;

			RenderPassSpecification rpSpec;
			rpSpec.DebugName = "SelectedGeometryPass";
			rpSpec.Pipeline = Pipeline::Create(pipelineSpec);
			m_SelectedGeometryPass = RenderPass::Create(rpSpec);
			// The wind sway (Sway.glslh) reads the wind from it.
			m_SelectedGeometryPass->SetInput("RendererData", m_UBSRendererData);
			m_SelectedGeometryPass->SetInput("Camera", m_UBSCamera);
			m_SelectedGeometryPass->SetInput("GPUSceneInstances", m_SBSGPUSceneInstances);
			m_SelectedGeometryPass->SetInput("ObjectIndexes", m_SBSVisibleObjectIndexes);
			LUX_CORE_VERIFY(m_SelectedGeometryPass->Validate());
			m_SelectedGeometryPass->Bake();

			m_SelectedGeometryMaterial = Material::Create(pipelineSpec.Shader, "SelectedGeometry");
		}

		// ── Jump flood outline buffers ────────────────────────────────────────
		// Editor-only (selection outline; 3 full-viewport RGBA32F targets) — not
		// created in the standalone runtime.
		if (m_Specification.EnableEditorRenderTargets)
		{
			FramebufferTextureSpecification jumpFloodAttachment = ImageFormat::RGBA32F;
			jumpFloodAttachment.Blend = false;

			FramebufferSpecification fbSpec;
			fbSpec.Width = m_ViewportWidth;
			fbSpec.Height = m_ViewportHeight;
			fbSpec.Attachments = { jumpFloodAttachment };
			fbSpec.ClearColor = { 0.0f, 0.0f, 0.0f, 0.0f };
			fbSpec.DebugName = "JumpFlood-Init";

			PipelineSpecification pipelineSpec;
			pipelineSpec.DebugName = "JumpFlood-Init";
			pipelineSpec.Shader = Renderer::GetShaderLibrary()->Get("JumpFlood_Init");
			pipelineSpec.TargetFramebuffer = Framebuffer::Create(fbSpec);
			pipelineSpec.DepthTest = false;
			pipelineSpec.DepthWrite = false;
			pipelineSpec.Layout = {
				{ ShaderDataType::Float3, "a_Position" },
				{ ShaderDataType::Float2, "a_TexCoord" },
			};

			RenderPassSpecification rpSpec;
			rpSpec.DebugName = "JumpFlood-Init";
			rpSpec.Pipeline = Pipeline::Create(pipelineSpec);
			m_JumpFloodInitPass = RenderPass::Create(rpSpec);
			m_JumpFloodInitPass->SetInput("u_Texture", m_SelectedGeometryPass->GetOutput(0));
			m_JumpFloodInitPass->SetInput("r_DefaultSampler", Renderer::GetDefaultSampler());
			m_JumpFloodInitPass->SetInput("r_PointSampler", Renderer::GetPointSampler());
			m_JumpFloodInitPass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
			LUX_CORE_VERIFY(m_JumpFloodInitPass->Validate());
			m_JumpFloodInitPass->Bake();
			m_JumpFloodInitMaterial = Material::Create(pipelineSpec.Shader, "JumpFlood-Init");

			for (uint32_t i = 0; i < 2; i++)
			{
				fbSpec.DebugName = "JumpFlood-Pass" + std::to_string(i);
				pipelineSpec.DebugName = "JumpFlood-Pass" + std::to_string(i);
				pipelineSpec.Shader = Renderer::GetShaderLibrary()->Get("JumpFlood_Pass");
				pipelineSpec.TargetFramebuffer = Framebuffer::Create(fbSpec);

				rpSpec.DebugName = pipelineSpec.DebugName;
				rpSpec.Pipeline = Pipeline::Create(pipelineSpec);
				m_JumpFloodPasses[i] = RenderPass::Create(rpSpec);
				m_JumpFloodPasses[i]->SetInput("u_Texture", i == 0 ? m_JumpFloodInitPass->GetOutput(0) : m_JumpFloodPasses[0]->GetOutput(0));
				m_JumpFloodPasses[i]->SetInput("r_DefaultSampler", Renderer::GetDefaultSampler());
				m_JumpFloodPasses[i]->SetInput("r_PointSampler", Renderer::GetPointSampler());
				m_JumpFloodPasses[i]->SetInput("r_LinearSampler", Renderer::GetClampSampler());
				LUX_CORE_VERIFY(m_JumpFloodPasses[i]->Validate());
				m_JumpFloodPasses[i]->Bake();
				m_JumpFloodPassMaterials[i] = Material::Create(pipelineSpec.Shader, pipelineSpec.DebugName);
			}
		}

		// ── Wireframe pass (on top of geometry, for selected meshes) ──────────
		// Editor-only (selection wireframe / collider view) — not created in the
		// standalone runtime.
		if (m_Specification.EnableEditorRenderTargets)
		{
			FramebufferSpecification fbSpec;
			fbSpec.Width = m_ViewportWidth;
			fbSpec.Height = m_ViewportHeight;
			fbSpec.ExistingImages[0] = GetSceneColorOutput();
			fbSpec.Attachments = { ImageFormat::RGBA16F };
			fbSpec.ClearColorOnLoad = false;
			fbSpec.DebugName = "GeometryWireframe";

			PipelineSpecification pipelineSpec;
			pipelineSpec.DebugName = "GeometryWireframe";
			pipelineSpec.Shader = Renderer::GetShaderLibrary()->Get("Wireframe");
			pipelineSpec.TargetFramebuffer = Framebuffer::Create(fbSpec);
			pipelineSpec.Layout = vertexLayout;
			pipelineSpec.Wireframe = true;
			pipelineSpec.BackfaceCulling = false;
			pipelineSpec.DepthWrite = false;
			pipelineSpec.DepthTest = false;

			RenderPassSpecification rpSpec;
			rpSpec.DebugName = "GeometryWireframePass";
			rpSpec.Pipeline = Pipeline::Create(pipelineSpec);
			m_GeometryWireframePass = RenderPass::Create(rpSpec);
			m_GeometryWireframePass->SetInput("Camera", m_UBSCamera);
			m_GeometryWireframePass->SetInput("GPUSceneInstances", m_SBSGPUSceneInstances);
			m_GeometryWireframePass->SetInput("ObjectIndexes", m_SBSObjectIndexes);
			LUX_CORE_VERIFY(m_GeometryWireframePass->Validate());
			m_GeometryWireframePass->Bake();

			// Cache a depth-tested collider variant; selection wireframes stay on top.
			fbSpec.ExistingImages[1] = m_PreDepthPass->GetDepthOutput();
			fbSpec.Attachments = { ImageFormat::RGBA16F, ImageFormat::DEPTH32FSTENCIL8UINT };
			fbSpec.ClearDepthOnLoad = false;
			fbSpec.DebugName = "PhysicsCollider";
			pipelineSpec.TargetFramebuffer = Framebuffer::Create(fbSpec);
			pipelineSpec.DepthTest = true;
			pipelineSpec.DepthWrite = false;
			pipelineSpec.BackfaceCulling = false;
			pipelineSpec.DebugName = "PhysicsCollider";
			rpSpec.DebugName = "PhysicsColliderPass";
			rpSpec.Pipeline = Pipeline::Create(pipelineSpec);
			m_PhysicsColliderPass = RenderPass::Create(rpSpec);
			m_PhysicsColliderPass->SetInput("Camera", m_UBSCamera);
			m_PhysicsColliderPass->SetInput("GPUSceneInstances", m_SBSGPUSceneInstances);
			m_PhysicsColliderPass->SetInput("ObjectIndexes", m_SBSObjectIndexes);
			LUX_CORE_VERIFY(m_PhysicsColliderPass->Validate());
			m_PhysicsColliderPass->Bake();

			// Filled, alpha-blended variant for category views. It lies exactly on the scene's own
			// surfaces, so it needs the depth test's equal-passes compare (GreaterOrEqual, reversed Z).
			fbSpec.DebugName = "DebugCategoryFill";
			pipelineSpec.TargetFramebuffer = Framebuffer::Create(fbSpec);
			pipelineSpec.Wireframe = false;
			pipelineSpec.BackfaceCulling = true;
			pipelineSpec.DepthOperator = DepthCompareOperator::GreaterOrEqual;
			pipelineSpec.DebugName = "DebugCategoryFill";
			rpSpec.DebugName = "DebugCategoryFillPass";
			rpSpec.Pipeline = Pipeline::Create(pipelineSpec);
			m_DebugCategoryFillPass = RenderPass::Create(rpSpec);
			m_DebugCategoryFillPass->SetInput("Camera", m_UBSCamera);
			m_DebugCategoryFillPass->SetInput("GPUSceneInstances", m_SBSGPUSceneInstances);
			m_DebugCategoryFillPass->SetInput("ObjectIndexes", m_SBSObjectIndexes);
			LUX_CORE_VERIFY(m_DebugCategoryFillPass->Validate());
			m_DebugCategoryFillPass->Bake();

			m_WireframeMaterial = Material::Create(pipelineSpec.Shader, "Wireframe");
			m_WireframeMaterial->Set("u_MaterialUniforms.Color", glm::vec4{ 1.0f, 0.5f, 0.0f, 1.0f });
		}

		// ── Skybox (renders into the HDR scene color before geometry lighting) ─
		{
			FramebufferSpecification fbSpec;
			fbSpec.Width = m_ViewportWidth;
			fbSpec.Height = m_ViewportHeight;
			fbSpec.ExistingImages[0] = GetSceneColorOutput();
			fbSpec.Attachments = { ImageFormat::RGBA16F };
			fbSpec.ClearColor = { 0.0f, 0.0f, 0.0f, 1.0f };
			fbSpec.DebugName = "Skybox";

			PipelineSpecification pipelineSpec;
			pipelineSpec.DebugName = "Skybox";
			pipelineSpec.Shader = Renderer::GetShaderLibrary()->Get("Skybox");
			pipelineSpec.TargetFramebuffer = Framebuffer::Create(fbSpec);
			pipelineSpec.DepthWrite = false;
			pipelineSpec.DepthTest = false;
			pipelineSpec.Layout = {
				{ ShaderDataType::Float3, "a_Position" },
				{ ShaderDataType::Float2, "a_TexCoord" }
			};
			m_SkyboxPipeline = Pipeline::Create(pipelineSpec);
			m_SkyboxMaterial = Material::Create(pipelineSpec.Shader, "Skybox");
			m_SkyboxMaterial->SetFlag(MaterialFlag::DepthTest, false);

			RenderPassSpecification rpSpec;
			rpSpec.DebugName = "SkyboxPass";
			rpSpec.Pipeline = m_SkyboxPipeline;
			m_SkyboxPass = RenderPass::Create(rpSpec);
			m_SkyboxPass->SetInput("Camera", m_UBSCamera);
			LUX_CORE_VERIFY(m_SkyboxPass->Validate());
			m_SkyboxPass->Bake();
		}

		// ── Bloom: FFT convolution with a lens-glare kernel (feeds the scene composite) ──
		{
			ComputePassSpecification fftSpec;
			fftSpec.DebugName = "BloomFFT";
			fftSpec.Pipeline = PipelineCompute::Create(Renderer::GetShaderLibrary()->Get("BloomFFT"));
			m_BloomFFTPass = ComputePass::Create(fftSpec);
			m_BloomFFTPass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
			LUX_CORE_VERIFY(m_BloomFFTPass->Validate());
			m_BloomFFTPass->Bake();

			// The 512x512 transform grid and the kernel spectrum: fixed, independent of the viewport.
			TextureSpecification gridSpec;
			gridSpec.Width = BloomFFTSize;
			gridSpec.Height = BloomFFTSize;
			gridSpec.SamplerWrap = TextureWrap::Clamp;
			gridSpec.Storage = true;
			gridSpec.GenerateMips = false;
			gridSpec.FlipVertically = false;
			const ImageFormat formats[2] = { ImageFormat::RGBA32F, ImageFormat::RG32F };
			for (uint32_t i = 0; i < 2; i++)
			{
				gridSpec.Format = formats[i];
				gridSpec.DebugName = "BloomFFT-Grid" + std::to_string(i);
				m_BloomFFTGrid[i] = Texture2D::Create(gridSpec);
				gridSpec.DebugName = "BloomFFT-Kernel" + std::to_string(i);
				m_BloomFFTKernel[i] = Texture2D::Create(gridSpec);
			}

			// The resolved glare the composite adds, at the bloom resolution scale.
			TextureSpecification bloomSpec;
			bloomSpec.Format = ImageFormat::RGBA16F;
			bloomSpec.SamplerWrap = TextureWrap::Clamp;
			bloomSpec.Storage = true;
			bloomSpec.GenerateMips = false;
			bloomSpec.FlipVertically = false;
			bloomSpec.DebugName = "Bloom";
			m_BloomTexture = Texture2D::Create(bloomSpec);

			m_BloomDirtTexture = Renderer::GetBlackTexture();
			ResizeBloomResources();
			CreateBloomPassMaterials();
		}

		// ── Histogram auto-exposure compute passes ────────────────────────────
		{
			ComputePassSpecification histogramSpec;
			histogramSpec.DebugName = "LuminanceHistogram";
			histogramSpec.Pipeline = PipelineCompute::Create(Renderer::GetShaderLibrary()->Get("LuminanceHistogram"));
			m_LuminanceHistogramPass = ComputePass::Create(histogramSpec);
			m_LuminanceHistogramPass->SetInput("u_SceneColor", GetSceneColorOutput());
			m_LuminanceHistogramPass->SetInput("LuminanceHistogramBuffer", m_SBSLuminanceHistogram);
			m_LuminanceHistogramPass->SetInput("r_DefaultSampler", Renderer::GetDefaultSampler());
			m_LuminanceHistogramPass->SetInput("r_PointSampler", Renderer::GetPointSampler());
			m_LuminanceHistogramPass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
			LUX_CORE_VERIFY(m_LuminanceHistogramPass->Validate());
			m_LuminanceHistogramPass->Bake();

			ComputePassSpecification averageSpec;
			averageSpec.DebugName = "LuminanceAverage";
			averageSpec.Pipeline = PipelineCompute::Create(Renderer::GetShaderLibrary()->Get("LuminanceAverage"));
			m_LuminanceAveragePass = ComputePass::Create(averageSpec);
			m_LuminanceAveragePass->SetInput("LuminanceHistogramBuffer", m_SBSLuminanceHistogram);
			m_LuminanceAveragePass->SetInput("ExposureStateBuffer", m_SBSExposureState);
			LUX_CORE_VERIFY(m_LuminanceAveragePass->Validate());
			m_LuminanceAveragePass->Bake();
		}

		// ── Scene composite (tone-map + exposure + opacity) ───────────────────
		{
			FramebufferSpecification fbSpec;
			fbSpec.Width = m_ViewportWidth;
			fbSpec.Height = m_ViewportHeight;
			fbSpec.Attachments = { ImageFormat::RGBA, ImageFormat::DEPTH32FSTENCIL8UINT };
			fbSpec.ExistingImages[1] = m_PreDepthPass->GetDepthOutput();
			fbSpec.ClearColor = { 0.0f, 0.0f, 0.0f, 1.0f };
			fbSpec.ClearColorOnLoad = false;
			fbSpec.ClearDepthOnLoad = false;
			fbSpec.DebugName = "SceneComposite";
			m_CompositingFramebuffer = Framebuffer::Create(fbSpec);

			// 2D GPU particles: the 3D particle shader over this target, with the 2D renderer's depth and blend state.
			if (m_ParticleMaterial)
			{
				m_UBSOverlayCamera = UniformBufferSet::Create(sizeof(UBCamera));
				PipelineSpecification overlaySpec = m_ParticlePasses[0]->GetPipeline()->GetSpecification();
				overlaySpec.DebugName = "Particles-2D";
				// The composite images with premultiplied blending: the shader writes each blend mode in that form.
				FramebufferSpecification overlayTarget = fbSpec;
				overlayTarget.ExistingImages[0] = m_CompositingFramebuffer->GetImage(0);
				overlayTarget.Attachments.Attachments[0].BlendMode = FramebufferBlendMode::PremultipliedAlpha;
				overlayTarget.Blend = true;
				overlayTarget.DebugName = "Particles-2D";
				overlaySpec.TargetFramebuffer = Framebuffer::Create(overlayTarget);
				overlaySpec.DepthTest = true;
				RenderPassSpecification overlayPassSpec;
				overlayPassSpec.DebugName = "Particles-2D";
				overlayPassSpec.Pipeline = Pipeline::Create(overlaySpec);
				m_OverlayParticlePass = RenderPass::Create(overlayPassSpec);
				BindSceneRenderPassInputs(m_OverlayParticlePass, PassInputSamplers);
				m_OverlayParticlePass->SetInput("Camera", m_UBSOverlayCamera);
				m_OverlayParticlePass->SetInput("u_DepthTexture", Renderer::GetWhiteTexture()); // not sampled: the pipeline tests depth
				m_OverlayParticlePass->SetInput("u_GlassMask", Renderer::GetBlackTexture());
				BindForwardFog(m_OverlayParticlePass);
				m_OverlayParticlePass->SetInput("ParticleRecords", m_ParticleRecords);
				m_OverlayParticlePass->SetInput("ParticleState", m_ParticleState);
				m_OverlayParticlePass->SetInput("ParticleSorted", m_ParticleSorted);
				LUX_CORE_VERIFY(m_OverlayParticlePass->Validate());
				m_OverlayParticlePass->Bake();
			}

			// Tone mapping samples PreDepth, so it must not also bind that image as
			// an attachment. Keep the depth-bearing framebuffer for later overlays.
			fbSpec.Attachments = { ImageFormat::RGBA };
			fbSpec.ExistingImages.clear();
			fbSpec.ExistingImages[0] = m_CompositingFramebuffer->GetImage(0);
			fbSpec.DebugName = "SceneCompositeColor";

			PipelineSpecification pipelineSpec;
			pipelineSpec.DebugName = "SceneComposite";
			pipelineSpec.Shader = Renderer::GetShaderLibrary()->Get("SceneComposite");
			pipelineSpec.TargetFramebuffer = Framebuffer::Create(fbSpec);
			pipelineSpec.DepthWrite = false;
			pipelineSpec.DepthTest = false;
			pipelineSpec.Layout = {
				{ ShaderDataType::Float3, "a_Position" },
				{ ShaderDataType::Float2, "a_TexCoord" }
			};

			m_CompositeMaterial = Material::Create(pipelineSpec.Shader, "SceneComposite");
			m_CompositeMaterial->Set("u_Uniforms.Exposure", 1.0f);
			m_CompositeMaterial->Set("u_Uniforms.BloomIntensity", 0.0f);
			m_CompositeMaterial->Set("u_Uniforms.BloomDirtIntensity", 0.0f);
			m_CompositeMaterial->Set("u_Uniforms.Opacity", m_Opacity);
			m_CompositeMaterial->Set("u_Uniforms.Time", 0.0f);

			RenderPassSpecification rpSpec;
			rpSpec.DebugName = "CompositePass";
			rpSpec.Pipeline = Pipeline::Create(pipelineSpec);
			m_CompositePass = RenderPass::Create(rpSpec);
			// SceneColorHDR is produced by either deferred lighting or the forward fallback.
			m_CompositePass->SetInput("u_Texture", GetSceneColorOutput());
			m_CompositePass->SetInput("u_BloomTexture", m_BloomTexture);
			m_CompositePass->SetInput("u_BloomDirtTexture", m_BloomDirtTexture);
			m_CompositePass->SetInput("u_DepthTexture", m_PreDepthPass->GetDepthOutput());
			m_CompositePass->SetInput("u_TransparentDepthTexture", m_GeometryPassTransparent->GetDepthOutput());
			m_CompositePass->SetInput("ExposureStateBuffer", m_SBSExposureState);
			LUX_CORE_VERIFY(m_CompositePass->Validate());
			m_CompositePass->Bake();
		}

		// ── Depth of field and jump-flood composite overlays ─────────────────
		{
			FramebufferSpecification dofFBSpec;
			dofFBSpec.Width = m_ViewportWidth;
			dofFBSpec.Height = m_ViewportHeight;
			dofFBSpec.Attachments = { ImageFormat::RGBA };
			dofFBSpec.ClearColorOnLoad = false;
			dofFBSpec.DebugName = "POST-DepthOfField";

			PipelineSpecification dofPipelineSpec;
			dofPipelineSpec.DebugName = "POST-DepthOfField";
			dofPipelineSpec.Shader = Renderer::GetShaderLibrary()->Get("DOF");
			dofPipelineSpec.TargetFramebuffer = Framebuffer::Create(dofFBSpec);
			dofPipelineSpec.DepthTest = false;
			dofPipelineSpec.DepthWrite = false;
			dofPipelineSpec.Layout = {
				{ ShaderDataType::Float3, "a_Position" },
				{ ShaderDataType::Float2, "a_TexCoord" }
			};

			RenderPassSpecification dofPassSpec;
			dofPassSpec.DebugName = "POST-DepthOfField";
			dofPassSpec.Pipeline = Pipeline::Create(dofPipelineSpec);
			m_DOFPass = RenderPass::Create(dofPassSpec);
			m_DOFPass->SetInput("u_Texture", m_CompositePass->GetOutput(0));
			m_DOFPass->SetInput("u_DepthTexture", m_PreDepthPass->GetDepthOutput());
			m_DOFPass->SetInput("Camera", m_UBSCamera);
			m_DOFPass->SetInput("r_DefaultSampler", Renderer::GetDefaultSampler());
			m_DOFPass->SetInput("r_PointSampler", Renderer::GetPointSampler());
			m_DOFPass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
			LUX_CORE_VERIFY(m_DOFPass->Validate());
			m_DOFPass->Bake();
			m_DOFMaterial = Material::Create(dofPipelineSpec.Shader, "DepthOfField");
			CreateSMAAPasses();

			// Editor-only (selection outline composite) — not created in the
			// standalone runtime. References m_JumpFloodPasses, gated by the same flag.
			if (m_Specification.EnableEditorRenderTargets)
			{
			FramebufferSpecification jfCompositeFBSpec;
			jfCompositeFBSpec.Width = m_ViewportWidth;
			jfCompositeFBSpec.Height = m_ViewportHeight;
			jfCompositeFBSpec.Attachments = { ImageFormat::RGBA, ImageFormat::DEPTH32FSTENCIL8UINT };
			jfCompositeFBSpec.ExistingImages[0] = m_CompositingFramebuffer->GetImage(0);
			jfCompositeFBSpec.ExistingImages[1] = m_CompositingFramebuffer->GetDepthImage();
			jfCompositeFBSpec.ClearColorOnLoad = false;
			jfCompositeFBSpec.ClearDepthOnLoad = false;
			jfCompositeFBSpec.Blend = true;
			jfCompositeFBSpec.BlendMode = FramebufferBlendMode::SrcAlphaOneMinusSrcAlpha;
			jfCompositeFBSpec.DebugName = "JumpFlood-Composite";

			PipelineSpecification jfCompositePipelineSpec;
			jfCompositePipelineSpec.DebugName = "JumpFlood-Composite";
			jfCompositePipelineSpec.Shader = Renderer::GetShaderLibrary()->Get("JumpFlood_Composite");
			jfCompositePipelineSpec.TargetFramebuffer = Framebuffer::Create(jfCompositeFBSpec);
			jfCompositePipelineSpec.DepthTest = false;
			jfCompositePipelineSpec.DepthWrite = false;
			jfCompositePipelineSpec.Layout = {
				{ ShaderDataType::Float3, "a_Position" },
				{ ShaderDataType::Float2, "a_TexCoord" }
			};

			RenderPassSpecification jfCompositePassSpec;
			jfCompositePassSpec.DebugName = "JumpFlood-Composite";
			jfCompositePassSpec.Pipeline = Pipeline::Create(jfCompositePipelineSpec);
			m_JumpFloodCompositePass = RenderPass::Create(jfCompositePassSpec);
			m_JumpFloodCompositePass->SetInput("u_Texture", m_JumpFloodPasses[0]->GetOutput(0));
			m_JumpFloodCompositePass->SetInput("r_DefaultSampler", Renderer::GetDefaultSampler());
			m_JumpFloodCompositePass->SetInput("r_PointSampler", Renderer::GetPointSampler());
			m_JumpFloodCompositePass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
			LUX_CORE_VERIFY(m_JumpFloodCompositePass->Validate());
			m_JumpFloodCompositePass->Bake();
			m_JumpFloodCompositeMaterial = Material::Create(jfCompositePipelineSpec.Shader, "JumpFlood-Composite");
			}
		}

		// ── Editor grid (renders into composite output, preserves depth) ──────
		{
			FramebufferSpecification fbSpec;
			fbSpec.Width = m_ViewportWidth;
			fbSpec.Height = m_ViewportHeight;
			fbSpec.ExistingImages[0] = m_CompositingFramebuffer->GetImage(0);
			fbSpec.ExistingImages[1] = m_CompositingFramebuffer->GetDepthImage();
			fbSpec.Attachments = { ImageFormat::RGBA, ImageFormat::DEPTH32FSTENCIL8UINT };
			fbSpec.ClearColorOnLoad = false;
			fbSpec.ClearDepthOnLoad = false;
			fbSpec.DebugName = "Grid";

			PipelineSpecification pipelineSpec;
			pipelineSpec.DebugName = "Grid";
			pipelineSpec.BackfaceCulling = false;
			pipelineSpec.Shader = Renderer::GetShaderLibrary()->Get("Grid");
			pipelineSpec.TargetFramebuffer = Framebuffer::Create(fbSpec);
			pipelineSpec.DepthTest = true;
			pipelineSpec.DepthWrite = false;
			pipelineSpec.Layout = {
				{ ShaderDataType::Float3, "a_Position" },
				{ ShaderDataType::Float2, "a_TexCoord" }
			};

			RenderPassSpecification rpSpec;
			rpSpec.DebugName = "GridPass";
			rpSpec.Pipeline = Pipeline::Create(pipelineSpec);
			m_GridRenderPass = RenderPass::Create(rpSpec);
			m_GridRenderPass->SetInput("Camera", m_UBSCamera);
			LUX_CORE_VERIFY(m_GridRenderPass->Validate());
			m_GridRenderPass->Bake();

			// Grid.glsl draws the floor grid around the camera; colours are in display space (the pass
			// draws over the composited image).
			m_GridMaterial = Material::Create(pipelineSpec.Shader, "Grid");
			SetGridSettings(m_GridSettings);
		}

		// ── Physics collider debug materials ─────────────────────────────────
		{
			Ref<Shader> wireframeShader = Renderer::GetShaderLibrary()->Get("Wireframe");
			m_SimpleColliderMaterial = Material::Create(wireframeShader, "SimpleCollider");
			m_SimpleColliderMaterial->Set("u_MaterialUniforms.Color", glm::vec4{ 0.2f, 1.0f, 0.2f, 1.0f });
			m_ComplexColliderMaterial = Material::Create(wireframeShader, "ComplexCollider");
			m_ComplexColliderMaterial->Set("u_MaterialUniforms.Color", glm::vec4{ 0.5f, 0.5f, 1.0f, 1.0f });
			for (size_t i = 0; i < m_DebugCategoryMaterials.size(); ++i)
			{
				m_DebugCategoryMaterials[i] = Material::Create(wireframeShader, std::format("DebugCategory{}", i));
				m_DebugCategoryMaterials[i]->Set("u_MaterialUniforms.Color", glm::vec4(DebugCategoryPalette[i], DebugCategoryFillAlpha));
			}
		}

		ResizeScreenSpaceEffectResources();
		ApplyRenderTargetAliasing();

		// Signal render thread that GPU resources are ready
		Renderer::Submit([instance = Ref<SceneRenderer>(this)]() mutable {
			instance->m_ResourcesCreatedGPU = true;
			});
	}

	// ─────────────────────────────────────────────────────────────────────────
	// Viewport resize
	// ─────────────────────────────────────────────────────────────────────────

	void SceneRenderer::SetViewportSize(uint32_t width, uint32_t height)
	{
		m_OutputViewportWidth = width;
		m_OutputViewportHeight = height;

		if (m_Options.ResolutionScaleMode == SceneRendererOptions::RenderResolutionScaleMode::FixedResolution)
		{
			// An absolute target, so it cannot be expressed as a fraction of the output the way the
			// other modes are - the render aspect is whatever the fixed size says, independent of
			// the viewport. Presenters must letterbox this rather than stretch it to fill.
			width = glm::max(1u, m_Options.FixedRenderWidth);
			height = glm::max(1u, m_Options.FixedRenderHeight);
		}
		else
		{
			const float renderScale = ResolveRenderResolutionScale();
			// 16384 is the largest image side; only supersampling a huge output gets near it.
			width = glm::clamp((uint32_t)std::round((float)width * renderScale), 1u, 16384u);
			height = glm::clamp((uint32_t)std::round((float)height * renderScale), 1u, 16384u);
		}

		if (m_ViewportWidth != width || m_ViewportHeight != height)
		{
			m_ViewportWidth = width;
			m_ViewportHeight = height;
			m_InvViewportWidth = width > 0 ? 1.0f / (float)width : 0.0f;
			m_InvViewportHeight = height > 0 ? 1.0f / (float)height : 0.0f;
			m_NeedsResize = true;
		}
	}

	void SceneRenderer::RefreshRenderResolutionScale()
	{
		if (m_OutputViewportWidth == 0 || m_OutputViewportHeight == 0)
			return;

		SetViewportSize(m_OutputViewportWidth, m_OutputViewportHeight);
	}

	void SceneRenderer::RefreshScreenSpaceEffectResources()
	{
		// Defer to the BeginScene m_NeedsResize block instead of resizing here.
		// Resizing immediately is unsafe: render-target aliasing is still applied
		// and the main framebuffers (SceneColor/GBuffer/PreDepth) have not been
		// resized yet, so effect framebuffers that wrap them via ExistingImages
		// bake the soon-to-be-orphaned texture handles into their FramebufferDesc.
		// The resize block's Framebuffer::Resize then early-outs (size already
		// matches) and never repairs them — meshes disappear permanently until
		// the renderer is recreated.
		if (m_ViewportWidth == 0 || m_ViewportHeight == 0)
			return;

		m_NeedsResize = true;
	}

	void SceneRenderer::BindCommonSceneRenderPassInputs(Ref<RenderPass> renderPass, bool bindDepth)
	{
		BindSceneRenderPassInputs(renderPass, PassInputCommonScene | (bindDepth ? PassInputDepth : PassInputNone));
	}

	void SceneRenderer::BindSceneRenderPassInputs(Ref<RenderPass> renderPass, uint32_t inputMask)
	{
		if (!renderPass)
			return;

		auto hasInput = [inputMask](SceneRenderPassInput input)
			{
				return (inputMask & input) != 0;
			};

		if (hasInput(PassInputCamera))
			SetRenderPassInputIfValid(renderPass, "Camera", m_UBSCamera);
		if (hasInput(PassInputScene))
			SetRenderPassInputIfValid(renderPass, "SceneData", m_UBSScene);
		if (hasInput(PassInputScreen))
			SetRenderPassInputIfValid(renderPass, "ScreenData", m_UBSScreenData);
		if (hasInput(PassInputRenderer))
			SetRenderPassInputIfValid(renderPass, "RendererData", m_UBSRendererData);
		if (hasInput(PassInputScene))
			BindForwardFog(renderPass);
		if (hasInput(PassInputShadowData))
		{
			SetRenderPassInputIfValid(renderPass, "ShadowData", m_UBSShadow);
			SetRenderPassInputIfValid(renderPass, "SpotShadowData", m_UBSSpotShadow);
		}
		if (hasInput(PassInputLights))
		{
			SetRenderPassInputIfValid(renderPass, "PointLightData", m_UBSPointLights);
			SetRenderPassInputIfValid(renderPass, "SpotLightData", m_UBSSpotLights);
			// Clustered light lists (consumed by Lighting.glslh).
			SetRenderPassInputIfValid(renderPass, "PointLightGridBuffer", m_SBSPointLightGrid);
			SetRenderPassInputIfValid(renderPass, "SpotLightGridBuffer", m_SBSSpotLightGrid);
			SetRenderPassInputIfValid(renderPass, "PointLightIndexListBuffer", m_SBSPointLightIndexList);
			SetRenderPassInputIfValid(renderPass, "SpotLightIndexListBuffer", m_SBSSpotLightIndexList);
		}
		if (hasInput(PassInputSamplers))
		{
			SetRenderPassInputIfValid(renderPass, "r_DefaultSampler", Renderer::GetDefaultSampler());
			SetRenderPassInputIfValid(renderPass, "r_PointSampler", Renderer::GetPointSampler());
			SetRenderPassInputIfValid(renderPass, "r_LinearSampler", Renderer::GetClampSampler());
			SetRenderPassInputIfValid(renderPass, "r_RepeatSampler", Renderer::GetRepeatSampler());
		}
		if (hasInput(PassInputDepth) && m_PreDepthPass)
			SetRenderPassInputIfValid(renderPass, "u_DepthTexture", m_PreDepthPass->GetDepthOutput());
		if (hasInput(PassInputEnvironment))
		{
			SetRenderPassInputIfValid(renderPass, "u_EnvRadianceTex", Renderer::GetBlackCubeTexture());
			SetRenderPassInputIfValid(renderPass, "u_EnvIrradianceTex", Renderer::GetBlackCubeTexture());
			SetRenderPassInputIfValid(renderPass, "u_BRDFLUTTexture", Renderer::GetBRDFLutTexture());
		}
		if (hasInput(PassInputShadowMaps))
		{
			if (m_ShadowMapPass)
				SetRenderPassInputIfValid(renderPass, "u_ShadowMapTexture", m_ShadowMapPass->GetDepthOutput());
			SetRenderPassInputIfValid(renderPass, "u_SpotShadowTexture", m_SpotShadowMapImage);
			SetRenderPassInputIfValid(renderPass, "r_ShadowSampler", Renderer::GetShadowSampler());
		}
		if (hasInput(PassInputMaterialScene))
		{
			SetRenderPassInputIfValid(renderPass, "GPUSceneInstances", m_SBSGPUSceneInstances);
			SetRenderPassInputIfValid(renderPass, "GPUMaterials", m_SBSGPUMaterials);
			SetRenderPassInputIfValid(renderPass, "VirtualTextureFeedback", m_SBSVirtualTextureFeedback);
			SetRenderPassInputIfValid(renderPass, "ObjectIndexes", m_SBSVisibleObjectIndexes);
			SetRenderPassInputIfValid(renderPass, "r_MaterialSampler", Renderer::GetRepeatSampler());
			renderPass->SetBindlessTextures(m_BindlessTextures);
		}
		if (hasInput(PassInputGBuffer) && m_GeometryPass)
		{
			SetRenderPassInputIfValid(renderPass, "u_GBufferBaseColor", m_GeometryPass->GetOutput(0));
			SetRenderPassInputIfValid(renderPass, "u_GBufferNormal", m_GeometryPass->GetOutput(1));
			SetRenderPassInputIfValid(renderPass, "u_GBufferMetalRoughAO", m_GeometryPass->GetOutput(2));
			SetRenderPassInputIfValid(renderPass, "u_GBufferMaterialObjectID", m_GeometryPass->GetOutput(3));
			SetRenderPassInputIfValid(renderPass, "u_DeferredLighting", GetSceneColorOutput());
		}
		if (hasInput(PassInputSceneColor))
			SetRenderPassInputIfValid(renderPass, "u_SceneColor", GetSceneColorOutput());
	}

	float SceneRenderer::GetRenderResolutionScale() const
	{
		return ResolveRenderResolutionScale();
	}

	float SceneRenderer::ResolveRenderResolutionScale() const
	{
		switch (m_Options.ResolutionScaleMode)
		{
			case SceneRendererOptions::RenderResolutionScaleMode::Scale75:
				return 0.75f;
			case SceneRendererOptions::RenderResolutionScaleMode::Scale50:
				return 0.50f;
			case SceneRendererOptions::RenderResolutionScaleMode::Custom:
				return std::clamp(m_Options.CustomRenderScale, 0.5f, 2.0f);
			case SceneRendererOptions::RenderResolutionScaleMode::Dynamic:
				return std::clamp(m_Options.DynamicResolutionScale, m_Options.DynamicResolutionMinScale, m_Options.DynamicResolutionMaxScale);
			case SceneRendererOptions::RenderResolutionScaleMode::FixedResolution:
			{
				// SetViewportSize does not route through this for the fixed mode - it sets the
				// absolute size directly. Report the equivalent linear ratio so the stats HUD and
				// any other reader still show a meaningful "scale" figure.
				if (m_OutputViewportHeight == 0)
					return 1.0f;

				return (float)glm::max(1u, m_Options.FixedRenderHeight) / (float)m_OutputViewportHeight;
			}
			case SceneRendererOptions::RenderResolutionScaleMode::Native:
			default:
				return 1.0f;
		}
	}

	bool SceneRenderer::UpdateDynamicRenderResolution()
	{
		if (m_Options.ResolutionScaleMode != SceneRendererOptions::RenderResolutionScaleMode::Dynamic)
			return false;

		if (m_OutputViewportWidth == 0 || m_OutputViewportHeight == 0 || m_Statistics.TotalGPUTime <= 0.0f)
			return false;

		const float targetGPUTime = std::max(1.0f, m_Options.DynamicResolutionTargetGPUTime);
		const float minScale = std::clamp(m_Options.DynamicResolutionMinScale, 0.25f, 1.0f);
		const float maxScale = std::clamp(m_Options.DynamicResolutionMaxScale, minScale, 1.0f);
		const float previousScale = std::clamp(m_Options.DynamicResolutionScale, minScale, maxScale);
		float nextScale = previousScale;

		if (m_Statistics.TotalGPUTime > targetGPUTime * 1.08f)
			nextScale -= 0.05f;
		else if (m_Statistics.TotalGPUTime < targetGPUTime * 0.78f)
			nextScale += 0.05f;

		nextScale = std::clamp(nextScale, minScale, maxScale);
		if (std::abs(nextScale - previousScale) < 0.005f)
			return false;

		m_Options.DynamicResolutionScale = nextScale;
		RefreshRenderResolutionScale();
		return true;
	}

	void SceneRenderer::ResizeBloomResources()
	{
		if (!m_BloomTexture || m_ViewportWidth == 0 || m_ViewportHeight == 0)
			return;

		m_BloomTexture->Resize(GetScaledExtent({ glm::max(1u, m_ViewportWidth), glm::max(1u, m_ViewportHeight) }, m_BloomSettings.ResolutionScale));
	}

	void SceneRenderer::CreateBloomPassMaterials()
	{
		Ref<Image2D> sceneColor = GetSceneColorOutput();
		if (!m_BloomFFTPass || !sceneColor || !m_BloomTexture || !m_BloomFFTGrid[0] || !m_BloomFFTKernel[0])
			return;

		auto bindFFT = [&](Ref<Material> material, Ref<Texture2D> gridA, Ref<Texture2D> gridB)
			{
				material->Set("o_Bloom", m_BloomTexture->GetImage());
				material->Set("u_Input", sceneColor);
				material->Set("u_GridA", gridA->GetImage());
				material->Set("u_GridB", gridB->GetImage());
				material->Set("u_KernelA", m_BloomFFTKernel[0]->GetImage());
				material->Set("u_KernelB", m_BloomFFTKernel[1]->GetImage());
			};
		m_BloomFFTMaterial = Material::Create(m_BloomFFTPass->GetShader(), "BloomFFT");
		bindFFT(m_BloomFFTMaterial, m_BloomFFTGrid[0], m_BloomFFTGrid[1]);
		// The kernel's own transform runs the same FFT over the kernel images.
		m_BloomFFTKernelMaterial = Material::Create(m_BloomFFTPass->GetShader(), "BloomFFT-Kernel");
		bindFFT(m_BloomFFTKernelMaterial, m_BloomFFTKernel[0], m_BloomFFTKernel[1]);
	}

	void SceneRenderer::ResizeScreenSpaceEffectResources()
	{
		if (m_ViewportWidth == 0 || m_ViewportHeight == 0)
			return;

		const glm::uvec2 viewportSize{ glm::max(1u, m_ViewportWidth), glm::max(1u, m_ViewportHeight) };

		auto resizePass = [&](Ref<RenderPass> pass, const glm::uvec2& size)
		{
			if (pass && pass->GetTargetFramebuffer())
				pass->GetTargetFramebuffer()->Resize(size.x, size.y);
		};

		resizePass(m_AOCompositePass, viewportSize);
		resizePass(m_AODebugPass, viewportSize);
		// SMAA storage images track the viewport; all are null when SMAA is unavailable.
		if (m_SMAAEdgesImage)
		{
			m_SMAAEdgesImage->Resize(viewportSize.x, viewportSize.y);
			m_SMAAOutputImage->Resize(viewportSize.x, viewportSize.y);

			m_SMAAWorkGroups = {
				(uint32_t)glm::ceil(viewportSize.x / 8.0f),
				(uint32_t)glm::ceil(viewportSize.y / 8.0f),
				1
			};
		}
		resizePass(m_SSRCompositePass, viewportSize);
		resizePass(m_DeferredLightingPass, viewportSize);
		resizePass(m_AreaLightPass, viewportSize);
		for (const Ref<RenderPass>& particlePass : m_ParticlePasses)
			resizePass(particlePass, viewportSize);
		resizePass(m_OverlayParticlePass, viewportSize);
		resizePass(m_ParticleMeshPass, viewportSize);
		resizePass(m_GBufferDebugPass, viewportSize);
		resizePass(m_JumpFloodInitPass, viewportSize);
		resizePass(m_JumpFloodPasses[0], viewportSize);
		resizePass(m_JumpFloodPasses[1], viewportSize);
		resizePass(m_JumpFloodCompositePass, viewportSize);
		resizePass(m_DOFPass, GetScaledExtent(viewportSize, m_DOFSettings.ResolutionScale));

		// HZB uses a power-of-two texture with UV factor back to the real viewport.
		if (m_HierarchicalDepthTexture.Texture)
		{
			const uint32_t hzbWidth = NextPowerOfTwo(viewportSize.x);
			const uint32_t hzbHeight = NextPowerOfTwo(viewportSize.y);
			const uint32_t maxDimension = glm::max(hzbWidth, hzbHeight);
			m_SSROptions.NumDepthMips = glm::max(1u, (uint32_t)glm::floor(glm::log2((float)maxDimension)) + 1u);
			m_SSROptions.HZBUvFactor = glm::vec2(viewportSize) / glm::vec2(hzbWidth, hzbHeight);

			m_HierarchicalDepthTexture.Texture->Resize(hzbWidth, hzbHeight);
			m_HierarchicalFarDepthTexture.Texture->Resize(hzbWidth, hzbHeight);
			m_HZBPrimed = false;
			const uint32_t mipCount = m_HierarchicalDepthTexture.Texture->GetMipLevelCount();
			m_HierarchicalDepthTexture.ImageViews.resize(mipCount);

			ImageViewSpecification viewSpec;
			viewSpec.Image = m_HierarchicalDepthTexture.Texture->GetImage();
			viewSpec.MipCount = 1;
			for (uint32_t mip = 0; mip < mipCount; mip++)
			{
				viewSpec.Mip = mip;
				viewSpec.DebugName = "HierarchicalDepthTexture-" + std::to_string(mip);
				m_HierarchicalDepthTexture.ImageViews[mip] = ImageView::Create(viewSpec);
			}

			m_HierarchicalFarDepthTexture.ImageViews.resize(mipCount);
			viewSpec.Image = m_HierarchicalFarDepthTexture.Texture->GetImage();
			for (uint32_t mip = 0; mip < mipCount; mip++)
			{
				viewSpec.Mip = mip;
				viewSpec.DebugName = "HierarchicalFarDepthTexture-" + std::to_string(mip);
				m_HierarchicalFarDepthTexture.ImageViews[mip] = ImageView::Create(viewSpec);
			}

			CreateHZBPassMaterials();
		}

		if (m_PreIntegrationVisibilityTexture.Texture)
		{
			m_PreIntegrationVisibilityTexture.Texture->Resize(viewportSize);
			const uint32_t mipCount = m_PreIntegrationVisibilityTexture.Texture->GetMipLevelCount();
			m_PreIntegrationVisibilityTexture.ImageViews.resize(mipCount > 0 ? mipCount - 1 : 0);

			ImageViewSpecification viewSpec;
			viewSpec.Image = m_PreIntegrationVisibilityTexture.Texture->GetImage();
			viewSpec.MipCount = 1;
			for (uint32_t mip = 1; mip < mipCount; mip++)
			{
				viewSpec.Mip = mip;
				viewSpec.DebugName = "PreIntegrationVisibilityTexture-" + std::to_string(mip);
				m_PreIntegrationVisibilityTexture.ImageViews[mip - 1] = ImageView::Create(viewSpec);
			}
			m_PreIntegrationVisibilityClear = Ref<StorageImageClear>::Create(m_PreIntegrationVisibilityTexture.Texture->GetImage(), 0);

			CreatePreIntegrationPassMaterials();
		}

		if (m_Options.EnableGTAO && m_GTAOOutputImage && m_GTAODenoiseImage && m_GTAOEdgesOutputImage)
		{
			m_GTAODataCB.ResolutionScale = GetEffectResolutionDivisor(m_Options.GTAOResolutionScale);
			const glm::uvec2 gtaoSize = GetScaledExtent(viewportSize, m_Options.GTAOResolutionScale);
			const glm::uvec2 denoiseSize = gtaoSize;
			m_GTAOOutputImage->GetSpecification().Format = ImageFormat::RED32UI;
			m_GTAODenoiseImage->GetSpecification().Format = ImageFormat::RED32UI;

			constexpr uint32_t GTAO_WORKGROUP_SIZE = 16u;
			m_GTAOOutputImage->Resize(gtaoSize.x, gtaoSize.y);
			m_GTAOEdgesOutputImage->Resize(gtaoSize.x, gtaoSize.y);

			m_GTAOWorkGroups = { DivideRoundUp(gtaoSize.x, GTAO_WORKGROUP_SIZE), DivideRoundUp(gtaoSize.y, GTAO_WORKGROUP_SIZE), 1 };

			constexpr uint32_t DENOISE_WORKGROUP_SIZE = 8u;
			m_GTAODenoiseImage->Resize(denoiseSize.x, denoiseSize.y);
			m_GTAODenoiseWorkGroups = {
				DivideRoundUp(denoiseSize.x, DENOISE_WORKGROUP_SIZE * 2u),
				DivideRoundUp(denoiseSize.y, DENOISE_WORKGROUP_SIZE),
				1
			};

			m_GTAOFinalImage = (m_Options.GTAODenoisePasses % 2 != 0) ? m_GTAODenoiseImage : m_GTAOOutputImage;
			if (m_AOCompositePass && m_AOCompositePass->IsInputValid("u_GTAOTex"))
			{
				m_AOCompositePass->SetInput("u_GTAOTex", m_GTAOFinalImage);
				m_AOCompositePass->SetInput("u_Depth", m_PreDepthPass->GetDepthOutput());
				m_AOCompositePass->SetInput("u_Normal", GetGeometryNormalOutput());
			}
			if (m_AODebugPass && m_AODebugPass->IsInputValid("u_GTAOTex"))
			{
				m_AODebugPass->SetInput("u_GTAOTex", m_GTAOFinalImage);
				m_AODebugPass->SetInput("u_Depth", m_PreDepthPass->GetDepthOutput());
				m_AODebugPass->SetInput("u_Normal", GetGeometryNormalOutput());
			}
		}


		if (m_SSRImage && m_PreConvolutedTexture.Texture)
		{
			constexpr uint32_t SSR_WORKGROUP_SIZE = 8u;
			m_Options.SSRResolutionScale = GetSSRQualityResolutionScale(m_Options.SSRQuality);
			m_SSROptions.ResolutionScale = GetEffectResolutionDivisor(m_Options.SSRResolutionScale);
			m_SSROptions.HalfRes = m_SSROptions.ResolutionScale > 1u;
			glm::uvec2 ssrSize = GetScaledExtent(viewportSize, m_Options.SSRResolutionScale);

			m_SSRImage->Resize(ssrSize.x, ssrSize.y);
			m_SSRFinalImage = m_SSRImage;
			m_SSRWorkGroups = { DivideRoundUp(ssrSize.x, SSR_WORKGROUP_SIZE), DivideRoundUp(ssrSize.y, SSR_WORKGROUP_SIZE), 1 };
			if (m_SSRCompositePass)
				m_SSRCompositePass->SetInput("u_SSR", m_SSRFinalImage);

			m_PreConvolutedTexture.Texture->Resize(ssrSize.x, ssrSize.y);
			const uint32_t mipCount = m_PreConvolutedTexture.Texture->GetMipLevelCount();
			m_PreConvolutedTexture.ImageViews.resize(mipCount);

			ImageViewSpecification viewSpec;
			viewSpec.Image = m_PreConvolutedTexture.Texture->GetImage();
			viewSpec.MipCount = 1;
			for (uint32_t mip = 0; mip < mipCount; mip++)
			{
				viewSpec.Mip = mip;
				viewSpec.DebugName = "PreConvolutionCompute-" + std::to_string(mip);
				m_PreConvolutedTexture.ImageViews[mip] = ImageView::Create(viewSpec);
			}

			CreatePreConvolutionPassMaterials();
		}

		ResizeBloomResources();
		CreateBloomPassMaterials();
	}

	void SceneRenderer::CreateHZBPassMaterials()
	{
		if (!m_HierarchicalDepthPass || !m_PreDepthPass || !m_HierarchicalDepthTexture.Texture)
			return;

		constexpr uint32_t maxMipBatchSize = 4;
		const uint32_t hzbMipCount = m_HierarchicalDepthTexture.Texture->GetMipLevelCount();
		for (MippedTexture* pyramid : { &m_HierarchicalDepthTexture, &m_HierarchicalFarDepthTexture })
		{
			std::vector<Ref<Material>>& materials = pyramid == &m_HierarchicalDepthTexture ? m_HZBMaterials : m_HZBFarMaterials;
			materials.clear();
			materials.resize(DivideRoundUp(hzbMipCount, maxMipBatchSize));

			for (uint32_t startDestMip = 0; startDestMip < hzbMipCount; startDestMip += maxMipBatchSize)
			{
				Ref<Material> material = Material::Create(m_HierarchicalDepthPass->GetShader(), "HZB");
				if (startDestMip == 0)
					material->Set("u_InputDepth", m_PreDepthPass->GetDepthOutput());
				else
					material->Set("u_InputDepth", pyramid->ImageViews[startDestMip - 1u]);

				for (uint32_t outputIndex = 0; outputIndex < maxMipBatchSize; outputIndex++)
				{
					const uint32_t destMip = glm::min(startDestMip + outputIndex, hzbMipCount - 1u);
					material->Set("o_HZB", pyramid->ImageViews[destMip], outputIndex);
				}

				materials[startDestMip / maxMipBatchSize] = material;
			}
		}
	}

	void SceneRenderer::CreatePreIntegrationPassMaterials()
	{
		if (!m_PreIntegrationPass || !m_PreIntegrationVisibilityTexture.Texture || !m_HierarchicalDepthTexture.Texture)
			return;

		const uint32_t mipCount = m_PreIntegrationVisibilityTexture.Texture->GetMipLevelCount();
		if (mipCount < 2)
			return;

		m_PreIntegrationMaterials.clear();
		m_PreIntegrationMaterials.resize(mipCount - 1);

		for (uint32_t mip = 1; mip < mipCount; mip++)
		{
			Ref<Material> material = Material::Create(m_PreIntegrationPass->GetShader(), "Pre-Integration");
			material->Set("o_VisibilityImage", m_PreIntegrationVisibilityTexture.ImageViews[mip - 1]);
			ImageViewSpecification visibilityInputSpec;
			visibilityInputSpec.Image = m_PreIntegrationVisibilityTexture.Texture->GetImage();
			visibilityInputSpec.Mip = mip - 1u;
			visibilityInputSpec.MipCount = 1;
			visibilityInputSpec.DebugName = "PreIntegrationVisibilityTexture-Input-" + std::to_string(mip - 1u);
			material->Set("u_VisibilityTex", ImageView::Create(visibilityInputSpec));
			material->Set("u_HZB", m_HierarchicalDepthTexture.ImageViews[mip - 1u]);
			m_PreIntegrationMaterials[mip - 1] = material;
		}
	}

	void SceneRenderer::CreatePreConvolutionPassMaterials()
	{
		if (!m_PreConvolutionComputePass || !m_SkyboxPass || !m_PreConvolutedTexture.Texture)
			return;

		const uint32_t mipCount = m_PreConvolutedTexture.Texture->GetMipLevelCount();
		m_PreConvolutionMaterials.clear();
		m_PreConvolutionMaterials.resize(mipCount);

		for (uint32_t mip = 0; mip < mipCount; mip++)
		{
			Ref<Material> material = Material::Create(m_PreConvolutionComputePass->GetShader(), "Pre-Convolution");
			material->Set("o_Image", m_PreConvolutedTexture.ImageViews[mip]);
			// Not a ternary: Ref<Image2D> and Ref<ImageView> are unrelated types, so a ternary here
			// silently unifies through Ref's operator bool() instead of failing to compile, turning
			// the texture argument into `true` and asserting "Could not find uniform 'u_Input'".
			if (mip == 0)
				material->Set("u_Input", GetSceneColorOutput());
			else
				material->Set("u_Input", m_PreConvolutedTexture.ImageViews[mip - 1]);
			m_PreConvolutionMaterials[mip] = material;
		}
	}

	Ref<RenderPass> SceneRenderer::CreateDepthPass(const VertexBufferLayout& layout, uint32_t samples, DepthVariants& variants)
	{
		const bool multisampled = samples > 1;
		const std::string name = multisampled ? "VisibilityMSAA" : "PreDepth";
		FramebufferSpecification target;
		target.Width = glm::max(1u, m_ViewportWidth);
		target.Height = glm::max(1u, m_ViewportHeight);
		target.Attachments = { multisampled ? ImageFormat::DEPTH32F : ImageFormat::DEPTH32FSTENCIL8UINT };
		target.Samples = samples;
		target.DepthClearValue = 0.0f;
		target.ClearDepthOnLoad = true;
		target.DebugName = name;
		const Ref<Framebuffer> framebuffer = Framebuffer::Create(target);

		auto create = [&](const char* shader, const char* suffix, bool masked, bool meshlet,
			Ref<Pipeline>& twoSided, Ref<Pipeline>& mirrored) -> Ref<RenderPass>
		{
			PipelineSpecification spec;
			spec.DebugName = name + suffix;
			spec.Shader = Renderer::GetShaderLibrary()->Get(shader);
			spec.TargetFramebuffer = framebuffer;
			spec.DepthOperator = DepthCompareOperator::GreaterOrEqual;
			if (!meshlet)
				spec.Layout = layout;

			RenderPassSpecification passSpec;
			passSpec.DebugName = spec.DebugName + "Pass";
			passSpec.Pipeline = Pipeline::Create(spec);
			PipelineSpecification variant = spec;
			variant.DebugName += "-TwoSided";
			variant.BackfaceCulling = false;
			twoSided = Pipeline::Create(variant);
			variant = spec;
			variant.DebugName += "-Mirrored";
			variant.Mirrored = true;
			mirrored = Pipeline::Create(variant);

			Ref<RenderPass> pass = RenderPass::Create(passSpec);
			pass->SetInput("Camera", m_UBSCamera);
			pass->SetInput("GPUSceneInstances", m_SBSGPUSceneInstances);
			// Both passes precede HZB culling and consume exactly the same early instance list.
			pass->SetInput("ObjectIndexes", m_SBSObjectIndexes);
			if (meshlet)
				pass->SetInput("IndirectDrawCommands", m_SBSIndirectDrawCommands);
			// The wind sway (Sway.glslh) reads the wind from it, opaque draws too.
			SetRenderPassInputIfValid(pass, "RendererData", m_UBSRendererData);
			if (masked || meshlet)
			{
				// Match the G-buffer alpha test, including graph inputs and material mip bias.
				pass->SetOptionalInput("SceneData", m_UBSScene);
				pass->SetOptionalInput("RendererData", m_UBSRendererData);
				SetRenderPassInputIfValid(pass, "RendererData", m_UBSRendererData);
				SetRenderPassInputIfValid(pass, "GPUMaterials", m_SBSGPUMaterials);
				SetRenderPassInputIfValid(pass, "r_MaterialSampler", Renderer::GetRepeatSampler());
				pass->SetBindlessTextures(m_BindlessTextures);
			}
			LUX_CORE_VERIFY(pass->Validate());
			pass->Bake();
			return pass;
		};

		Ref<RenderPass> opaque = create("PreDepth", "", false, false, variants.TwoSided, variants.Mirrored);
		variants.Masked = create("PreDepth_Masked", "-Masked", true, false, variants.MaskedTwoSided, variants.MaskedMirrored);
		if (Renderer::SupportsMeshShaders())
			variants.Meshlet = create("PreDepth_Meshlet", "-Meshlet", false, true, variants.MeshletTwoSided, variants.MeshletMirrored);
		return opaque;
	}

	uint32_t SceneRenderer::GetVisibilitySamples() const
	{
		return RHIDevice::ResolveVisibilitySamples(m_Options.MSAASamples);
	}

	void SceneRenderer::UpdateVisibilityMSAA()
	{
		const uint32_t samples = GetVisibilitySamples();
		if (samples == m_VisibilitySamples || !m_ViewportWidth || !m_ViewportHeight)
			return;

		// A quality change replaces the pass set. Submitted commands retain the old
		// objects by Ref until they finish. The normal single-sample targets stay put.
		m_VisibilitySamples = samples;
		m_VisibilityResolve = nullptr;
		m_VisibilityDepthPass = nullptr;
		m_VisibilityVariants = {};
		m_VisibilityOutput = nullptr;
		if (samples == 1)
			return;

		const auto& library = Renderer::GetShaderLibrary();
		if (!library->GetShaders().contains("VisibilityResolve"))
		{
			LUX_CORE_WARN_TAG("Renderer", "Visibility MSAA disabled. This shader pack lacks VisibilityResolve.");
			return;
		}

		const VertexBufferLayout& layout = m_PreDepthPass->GetPipeline()->GetSpecification().Layout;
		m_VisibilityDepthPass = CreateDepthPass(layout, samples, m_VisibilityVariants);
		// Sequential resolves can share the same scratch image. A build without
		// SMAA lookup textures can still use hardware coverage independently.
		m_VisibilityOutput = m_SMAAOutputImage;
		if (!m_VisibilityOutput)
		{
			ImageSpecification spec;
			spec.Width = m_ViewportWidth;
			spec.Height = m_ViewportHeight;
			spec.Format = ImageFormat::RGBA;
			spec.Usage = ImageUsage::Storage;
			spec.DebugName = "Visibility-Output";
			m_VisibilityOutput = Image2D::Create(spec);
			m_VisibilityOutput->Invalidate();
		}

		ComputePassSpecification spec;
		spec.DebugName = "VisibilityResolve";
		spec.Pipeline = PipelineCompute::Create(library->Get("VisibilityResolve"));
		m_VisibilityResolve = ComputePass::Create(spec);
		m_VisibilityResolve->SetInput("u_InputTex", m_CompositePass->GetOutput(0));
		m_VisibilityResolve->SetInput("u_DepthTexture", m_PreDepthPass->GetDepthOutput());
		m_VisibilityResolve->SetInput("u_VisibilityDepth", m_VisibilityDepthPass->GetDepthOutput());
		m_VisibilityResolve->SetInput("o_Output", m_VisibilityOutput);
		LUX_CORE_VERIFY(m_VisibilityResolve->Validate());
		m_VisibilityResolve->Bake();
		LUX_CORE_INFO_TAG("Renderer", "Visibility MSAA configured at {}x", samples);
	}

	bool SceneRenderer::IsVisibilityReady() const
	{
		// Pipeline compilation can be asynchronous. Never resolve from a partial
		// draw list while a required pipeline variant is still being built.
		if (!m_VisibilityResolve || !m_VisibilityResolve->GetPipeline()->GetNRIPipeline()
			|| !m_VisibilityOutput->IsValid() || !m_VisibilityDepthPass->GetTargetFramebuffer()->GetDepthImage()->IsValid()
			|| m_Options.EnablePathTracer || m_Options.ProbeCaptureFirstBounce || m_DebugViewMode != DebugViewMode::Final)
			return false;

		const DepthVariants& variants = m_VisibilityVariants;
		if (UsesMeshlets())
			return variants.Meshlet && variants.Meshlet->GetPipeline()->IsMeshletPipeline()
				&& variants.MeshletTwoSided->IsMeshletPipeline() && variants.MeshletMirrored->IsMeshletPipeline();
		return m_VisibilityDepthPass->GetPipeline()->GetNRIPipeline() && variants.TwoSided->GetNRIPipeline()
			&& variants.Mirrored->GetNRIPipeline() && variants.Masked->GetPipeline()->GetNRIPipeline()
			&& variants.MaskedTwoSided->GetNRIPipeline() && variants.MaskedMirrored->GetNRIPipeline();
	}

	void SceneRenderer::VisibilityResolve()
	{
		ScopedCPUProfile cpuProfile(*this, "VisibilityResolve");
		BeginProfiledGPU("VisibilityResolve");
		const glm::uvec3 groups{ (m_ViewportWidth + 7u) / 8u, (m_ViewportHeight + 7u) / 8u, 1u };
		const float gamma = glm::max(GetResolvedPostProcessSettings().Gamma, 0.01f);
		Renderer::BeginComputePass(m_CommandBuffer, m_VisibilityResolve);
		Renderer::DispatchCompute(m_CommandBuffer, m_VisibilityResolve, nullptr, groups, Buffer(&gamma, sizeof(gamma)));
		Renderer::EndComputePass(m_CommandBuffer, m_VisibilityResolve);
		EndProfiledGPU();
	}

	void SceneRenderer::VisibilityCopy()
	{
		ScopedCPUProfile cpuProfile(*this, "VisibilityCopy");
		BeginProfiledGPU("VisibilityCopy");
		Renderer::CopyImage(m_CommandBuffer, m_VisibilityOutput, m_CompositePass->GetOutput(0));
		EndProfiledGPU();
	}

	void SceneRenderer::CreateSMAAPasses()
	{
		if (!m_CompositePass)
			return;

		// SMAA's blending-weight pass is driven by two precomputed lookup tables from the
		// reference implementation (AreaTex encodes analytic coverage per edge pattern,
		// SearchTex accelerates the edge-distance walk). They are vendored headers rather
		// than assets, so build without them and SMAA simply stays unavailable - the passes
		// below are still created where they can be, and IsSMAAReady() gates every use.
#if defined(LUX_HAS_SMAA_TEXTURES)
		{
			TextureSpecification areaSpec;
			areaSpec.Format = ImageFormat::RG8;
			areaSpec.Width = AREATEX_WIDTH;
			areaSpec.Height = AREATEX_HEIGHT;
			areaSpec.SamplerWrap = TextureWrap::Clamp;
			areaSpec.SamplerFilter = TextureFilter::Linear;
			areaSpec.GenerateMips = false;
			areaSpec.FlipVertically = false;
			m_SMAAAreaTexture = Texture2D::Create(areaSpec, Buffer((void*)areaTexBytes, AREATEX_SIZE));

			TextureSpecification searchSpec;
			searchSpec.Format = ImageFormat::RED8UN;
			searchSpec.Width = SEARCHTEX_WIDTH;
			searchSpec.Height = SEARCHTEX_HEIGHT;
			searchSpec.SamplerWrap = TextureWrap::Clamp;
			// The search texture must not be filtered - it is a lookup table, and
			// interpolating between entries returns distances that do not exist.
			searchSpec.SamplerFilter = TextureFilter::Nearest;
			searchSpec.GenerateMips = false;
			searchSpec.FlipVertically = false;
			m_SMAASearchTexture = Texture2D::Create(searchSpec, Buffer((void*)searchTexBytes, SEARCHTEX_SIZE));
		}
#else
		LUX_CORE_WARN_TAG("Renderer", "SMAA unavailable: vendored AreaTex.h/SearchTex.h not found under Core/vendor/smaa. Antialiasing will stay off.");
#endif

		// Without the lookup tables SMAA can never run, so create nothing at all rather than
		// paying for a pipeline and a full-viewport target that would sit idle - the same cost
		// that got TAA removed.
		if (!m_SMAAAreaTexture || !m_SMAASearchTexture)
			return;

		// ShaderLibrary::Get is a map::at, so asking for a shader that was never registered
		// throws std::out_of_range - and in Release the preceding assert is compiled out, so it
		// surfaces as an unhandled exception during init with no indication of which name was
		// missing. Check every shader up front and disable SMAA if any is absent.
		{
			const auto& shaders = Renderer::GetShaderLibrary()->GetShaders();
			for (const char* required : { "SMAA-EdgeDetection", "SMAA-WeightAndBlend" })
			{
				if (shaders.find(required) == shaders.end())
				{
					LUX_CORE_WARN_TAG("Renderer", "SMAA disabled: shader '{}' is not registered.", required);
					m_SMAAAreaTexture = nullptr;
					m_SMAASearchTexture = nullptr;
					return;
				}
			}
		}

		const uint32_t width = glm::max(1u, m_ViewportWidth);
		const uint32_t height = glm::max(1u, m_ViewportHeight);

		// Storage images for the intermediate results, mirroring how GTAO/SSR are built.
		auto createStorageImage = [&](ImageFormat format, const char* debugName) -> Ref<Image2D>
		{
			ImageSpecification imageSpec;
			imageSpec.Format = format;
			imageSpec.Usage = ImageUsage::Storage;
			imageSpec.Width = width;
			imageSpec.Height = height;
			imageSpec.DebugName = debugName;
			Ref<Image2D> image = Image2D::Create(imageSpec);
			image->Invalidate();
			return image;
		};

		m_SMAAEdgesImage = createStorageImage(ImageFormat::RG8, "SMAA-Edges");
		m_SMAAOutputImage = createStorageImage(ImageFormat::RGBA, "SMAA-Output");

		auto createComputePass = [&](const char* name) -> Ref<ComputePass>
		{
			ComputePassSpecification passSpec;
			passSpec.DebugName = name;
			passSpec.Pipeline = PipelineCompute::Create(Renderer::GetShaderLibrary()->Get(name));
			return ComputePass::Create(passSpec);
		};

		// Pass 1: edge detection on the tone-mapped image.
		m_SMAAEdgeComputePass = createComputePass("SMAA-EdgeDetection");
		m_SMAAEdgeComputePass->SetInput("o_Edges", m_SMAAEdgesImage);
		m_SMAAEdgeComputePass->SetInput("u_InputTex", m_CompositePass->GetOutput(0));
		LUX_CORE_VERIFY(m_SMAAEdgeComputePass->Validate());
		m_SMAAEdgeComputePass->Bake();

		// Pass 2: blending weights (driven by the AreaTex/SearchTex lookups) followed by
		// neighbourhood blending, in one dispatch. The weights never leave shared memory,
		// so there is no intermediate blend-weights target to allocate or round-trip.
		m_SMAAWeightAndBlendComputePass = createComputePass("SMAA-WeightAndBlend");
		m_SMAAWeightAndBlendComputePass->SetInput("o_Output", m_SMAAOutputImage);
		m_SMAAWeightAndBlendComputePass->SetInput("u_InputTex", m_CompositePass->GetOutput(0));
		m_SMAAWeightAndBlendComputePass->SetInput("u_EdgeTex", m_SMAAEdgesImage);
		m_SMAAWeightAndBlendComputePass->SetInput("u_AreaTex", m_SMAAAreaTexture);
		m_SMAAWeightAndBlendComputePass->SetInput("u_SearchTex", m_SMAASearchTexture);
		LUX_CORE_VERIFY(m_SMAAWeightAndBlendComputePass->Validate());
		m_SMAAWeightAndBlendComputePass->Bake();

		m_SMAAWorkGroups = {
			(uint32_t)glm::ceil(width / 8.0f),
			(uint32_t)glm::ceil(height / 8.0f),
			1
		};
	}

	bool SceneRenderer::IsSMAAReady() const
	{
		return m_Options.EnableSMAA
			&& m_SMAAEdgeComputePass && m_SMAAWeightAndBlendComputePass
			&& m_SMAAAreaTexture && m_SMAASearchTexture;
	}

	// Not const: RenderPass::GetOutput and CanCompositeDOFIntoFinalTarget are both non-const,
	// matching GetDebugViewImage which resolves the same image the same way.
	Ref<Image2D> SceneRenderer::GetPostProcessInputImage()
	{
		if (GetResolvedPostProcessSettings().DOFEnabled && m_DOFPass && !CanCompositeDOFIntoFinalTarget())
			return m_DOFPass->GetOutput(0);

		return m_CompositePass ? m_CompositePass->GetOutput(0) : nullptr;
	}

	// ─────────────────────────────────────────────────────────────────────────
	// Per-frame scene data setters (call between BeginScene and EndScene)
	// ─────────────────────────────────────────────────────────────────────────

	namespace {

		// The lights within their draw distance of the camera, faded near it. Empty distances: all of them.
		template<typename TLight>
		std::vector<TLight> LightsInRange(const std::vector<TLight>& lights, const std::vector<float>& distances, const glm::vec3& camera, float TLight::* radius)
		{
			std::vector<TLight> result;
			result.reserve(lights.size());
			for (size_t i = 0; i < lights.size(); i++)
			{
				const float fade = i < distances.size() ? DrawDistanceFade(lights[i].Position, lights[i].*radius, camera, distances[i]) : 1.0f;
				if (fade > 0.0f)
					result.emplace_back(lights[i]).Intensity *= fade;
			}
			return result;
		}

	}

	void SceneRenderer::SetLightEnvironment(const LightEnvironment& lightEnvironment)
	{
		if (!m_RayTracingLightsUsed)
		{
			m_AnalyticRayTracingLights = nullptr;
			m_RayTracingLightsWithMesh = nullptr;
			m_RayTracingLightsWithMeshValid = false;
		}
		else if ((m_AnalyticRayTracingLights || m_RayTracingLightsWithMeshValid) &&
			!EqualAnalyticRayTracingLights(m_SceneData.SceneLightEnvironment, lightEnvironment))
		{
			m_AnalyticRayTracingLights = nullptr;
			m_RayTracingLightsWithMeshValid = false;
		}
		m_RayTracingLightsUsed = false;
		m_SceneData.SceneLightEnvironment = lightEnvironment;

		const uint32_t shadowResolutionLimit = static_cast<uint32_t>(SanitizeShadowResolutionTier(static_cast<uint32_t>(m_Options.ShadowResolution)));
		for (DirectionalLight& light : m_SceneData.SceneLightEnvironment.DirectionalLights)
			light.ShadowResolutionTier = glm::min(light.ShadowResolutionTier, shadowResolutionLimit);

		for (SpotLight& light : m_SceneData.SceneLightEnvironment.SpotLights)
			light.ShadowResolutionTier = glm::min(light.ShadowResolutionTier, shadowResolutionLimit);

		RefreshFrameEnvironment();
	}

	void SceneRenderer::SetEnvironment(Ref<Environment> environment, float intensity, float skyboxLod, float rotationDegrees)
	{
		m_SceneData.SceneEnvironment = environment;
		m_SceneData.SceneEnvironmentIntensity = intensity;
		m_SceneData.SkyboxLod = skyboxLod;
		m_SceneData.EnvironmentRotation = rotationDegrees;
		RefreshFrameEnvironment();
	}

	void SceneRenderer::SetPostProcessSettings(const PostProcessSettings& postProcessSettings)
	{
		m_PostProcessSettings = postProcessSettings;
		RefreshFrameEnvironment();
	}

	PostProcessSettings SceneRenderer::GetEffectivePostProcessSettings(float cameraExposure) const
	{
		// Bloom, DOF and exposure are owned by the renderer (quality tiers and the camera
		// drive them), so they are overlaid onto the scene-authored values. Everything else
		// - exposure mode, physical camera, auto-exposure, grading, tonemap - has no other
		// source and comes through unchanged.
		PostProcessSettings settings = m_PostProcessSettings;
		settings.Exposure = cameraExposure;
		settings.BloomEnabled = m_BloomSettings.Enabled;
		settings.BloomThreshold = m_BloomSettings.Threshold;
		settings.BloomKnee = m_BloomSettings.Knee;
		settings.BloomUpsampleScale = m_BloomSettings.UpsampleScale;
		settings.BloomIntensity = m_BloomSettings.Intensity;
		settings.BloomDirtIntensity = m_BloomSettings.DirtIntensity;
		settings.DOFEnabled = m_DOFSettings.Enabled;
		settings.DOFFocusDistance = m_DOFSettings.FocusDistance;
		settings.DOFBlurSize = m_DOFSettings.BlurSize;
		return settings;
	}

	PostProcessSettings SceneRenderer::GetResolvedPostProcessSettings() const
	{
		return ResolveFrameEnvironment().PostProcess;
	}

	SceneRenderer::ResolvedFrameEnvironment SceneRenderer::ResolveFrameEnvironment() const
	{
		ResolvedFrameEnvironment frame;
		frame.DeferredPath = true;
		frame.Environment = m_SceneData.SceneEnvironment;
		frame.EnvironmentIntensity = m_SceneData.SceneEnvironmentIntensity;
		frame.SkyboxLod = m_SceneData.SkyboxLod;
		frame.EnvironmentRotation = m_SceneData.EnvironmentRotation;
		frame.PostProcess = GetEffectivePostProcessSettings(m_SceneData.SceneCamera.Camera.GetExposure());

		frame.BloomEnabled = frame.PostProcess.BloomEnabled;
		frame.DOFEnabled = frame.PostProcess.DOFEnabled;
		return frame;
	}

	void SceneRenderer::RefreshFrameEnvironment()
	{
		m_FrameEnvironment = ResolveFrameEnvironment();
	}

	SceneRenderer::RendererFrameDebugSnapshot SceneRenderer::GetRendererFrameDebugSnapshot() const
	{
		const ResolvedFrameEnvironment frame = ResolveFrameEnvironment();

		RendererFrameDebugSnapshot snapshot;
		snapshot.DeferredPath = frame.DeferredPath;
		snapshot.HasRenderScene = m_SubmittedRenderScene != nullptr;
		snapshot.BloomEnabled = frame.BloomEnabled;
		snapshot.DOFEnabled = frame.DOFEnabled;
		return snapshot;
	}

	void SceneRenderer::CalculateCascades(CascadeData* cascades, const SceneRendererCamera& sceneCamera, const glm::vec3& lightDirection, float maxShadowDistance, uint32_t activeCascadeCount) const
	{
		activeCascadeCount = SanitizeActiveShadowCascadeCount(activeCascadeCount);
		const float nearClip = glm::max(sceneCamera.Near, 0.001f);
		const float cameraFar = glm::max(sceneCamera.Far, nearClip + 0.001f);
		const float shadowFar = glm::clamp(maxShadowDistance, nearClip + 0.001f, cameraFar);
		const float cameraClipRange = cameraFar - nearClip;
		const float shadowRange = shadowFar - nearClip;
		const float ratio = shadowFar / nearClip;

		float cascadeSplits[ShadowCascadeCount]{};
		for (uint32_t cascade = 0; cascade < activeCascadeCount; cascade++)
		{
			if (m_UseManualCascadeSplits)
			{
				cascadeSplits[cascade] = glm::clamp(m_ShadowCascadeSplits[cascade], 0.0f, 1.0f);
			}
			else
			{
				const float p = (cascade + 1.0f) / static_cast<float>(activeCascadeCount);
				const float logSplit = nearClip * std::pow(ratio, p);
				const float uniformSplit = nearClip + shadowRange * p;
				const float splitDistance = glm::mix(uniformSplit, logSplit, glm::clamp(m_Options.ShadowCascadeSplitLambda, 0.0f, 1.0f));
				cascadeSplits[cascade] = (splitDistance - nearClip) / cameraClipRange;
			}
		}
		if (!m_UseManualCascadeSplits)
			cascadeSplits[activeCascadeCount - 1] = (shadowFar - nearClip) / cameraClipRange;
		for (uint32_t cascade = activeCascadeCount; cascade < ShadowCascadeCount; cascade++)
			cascadeSplits[cascade] = cascadeSplits[activeCascadeCount - 1];

		glm::mat4 viewMatrix = sceneCamera.ViewMatrix;
		if (m_ScaleShadowCascadesToOrigin > 0.0f)
		{
			constexpr glm::vec4 origin = glm::vec4(glm::vec3(0.0f), 1.0f);
			viewMatrix[3] = glm::mix(viewMatrix[3], origin, glm::clamp(m_ScaleShadowCascadesToOrigin, 0.0f, 1.0f));
		}

		const glm::mat4 viewProjection = sceneCamera.Camera.GetUnReversedProjectionMatrix() * viewMatrix;
		const glm::mat4 inverseViewProjection = glm::inverse(viewProjection);
		const float shadowMapResolution = m_ShadowMapPass ? static_cast<float>(m_ShadowMapPass->GetTargetFramebuffer()->GetWidth()) : 4096.0f;
		// Toward the light (as shading uses it): the light's eye sits on that side of each cascade.
		const glm::vec3 normalizedLightDirection = NormalizeOrFallback(lightDirection, { 0.0f, 1.0f, 0.0f });
		const glm::vec3 up = glm::abs(glm::dot(normalizedLightDirection, glm::vec3(0.0f, 1.0f, 0.0f))) < 0.99f
			? glm::vec3(0.0f, 1.0f, 0.0f)
			: glm::vec3(1.0f, 0.0f, 0.0f);

		float lastSplitDist = 0.0f;
		for (uint32_t cascade = 0; cascade < activeCascadeCount; cascade++)
		{
			const float splitDist = cascadeSplits[cascade];

			glm::vec3 frustumCorners[8] =
			{
				{ -1.0f,  1.0f, 0.0f },
				{  1.0f,  1.0f, 0.0f },
				{  1.0f, -1.0f, 0.0f },
				{ -1.0f, -1.0f, 0.0f },
				{ -1.0f,  1.0f, 1.0f },
				{  1.0f,  1.0f, 1.0f },
				{  1.0f, -1.0f, 1.0f },
				{ -1.0f, -1.0f, 1.0f },
			};

			for (glm::vec3& corner : frustumCorners)
			{
				const glm::vec4 worldCorner = inverseViewProjection * glm::vec4(corner, 1.0f);
				corner = glm::vec3(worldCorner) / worldCorner.w;
			}

			for (uint32_t i = 0; i < 4; i++)
			{
				const glm::vec3 cornerRay = frustumCorners[i + 4] - frustumCorners[i];
				frustumCorners[i + 4] = frustumCorners[i] + cornerRay * splitDist;
				frustumCorners[i] = frustumCorners[i] + cornerRay * lastSplitDist;
			}

			glm::vec3 frustumCenter(0.0f);
			for (const glm::vec3& corner : frustumCorners)
				frustumCenter += corner;
			frustumCenter /= 8.0f;

			float sliceRadius = 0.0f;
			for (const glm::vec3& corner : frustumCorners)
				sliceRadius = glm::max(sliceRadius, glm::length(corner - frustumCenter));
			// The margin costs that much texel density, and lets the camera move and turn while the
			// cascade's static casters stay cached.
			constexpr float cacheMargin = 0.15f;
			const float radius = glm::max(std::ceil(sliceRadius * (1.0f + cacheMargin) * 16.0f) / 16.0f, 0.01f);
			cascades[cascade].Center = frustumCenter;
			cascades[cascade].SliceRadius = sliceRadius;
			cascades[cascade].Radius = radius;

			const glm::vec3 maxExtents(radius);
			const glm::vec3 minExtents = -maxExtents;
			glm::mat4 lightView = glm::lookAt(frustumCenter + normalizedLightDirection * radius, frustumCenter, up);
			glm::mat4 lightProjection = glm::ortho(
				minExtents.x, maxExtents.x,
				minExtents.y, maxExtents.y,
				glm::max(0.0f, m_Options.ShadowCascadeNearPlaneOffset),
				maxExtents.z - minExtents.z + glm::max(0.0f, m_Options.ShadowCascadeFarPlaneOffset));

			glm::mat4 shadowMatrix = lightProjection * lightView;
			glm::vec4 shadowOrigin = (shadowMatrix * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f)) * shadowMapResolution * 0.5f;
			glm::vec4 roundedOrigin = glm::round(shadowOrigin);
			glm::vec4 roundOffset = (roundedOrigin - shadowOrigin) * (2.0f / shadowMapResolution);
			roundOffset.z = 0.0f;
			roundOffset.w = 0.0f;
			lightProjection[3] += roundOffset;

			cascades[cascade].SplitDepth = -(nearClip + splitDist * cameraClipRange);
			cascades[cascade].ViewProj = lightProjection * lightView;

			lastSplitDist = splitDist;
		}

		for (uint32_t cascade = activeCascadeCount; cascade < ShadowCascadeCount; cascade++)
			cascades[cascade] = cascades[activeCascadeCount - 1];
	}

	// ─────────────────────────────────────────────────────────────────────────
	// BeginScene
	// ─────────────────────────────────────────────────────────────────────────

	SceneRenderer::ScopedCPUProfile::ScopedCPUProfile(SceneRenderer& renderer, const char* name)
		: Renderer(renderer), Name(name)
	{
#if LUX_ENABLE_PROFILING
		// Open a Tracy zone whose name is the pass name. Because every SceneRenderer
		// pass already wraps itself in a ScopedCPUProfile, this single chokepoint makes
		// the entire render pipeline visible in a Tracy capture (no per-pass edits).
		ProfileZone = {};
		if (LUX_PROFILE_ZONE_ACTIVE)
		{
			const uint64_t srcloc = ___tracy_alloc_srcloc_name(
				(uint32_t)__LINE__, __FILE__, sizeof(__FILE__) - 1,
				"SceneRenderer::Pass", 19,
				name, std::strlen(name), 0);
			ProfileZone = ___tracy_emit_zone_begin_alloc_callstack(srcloc, LUX_PROFILE_ZONE_DEPTH, 1);
		}
#endif
	}

	SceneRenderer::ScopedCPUProfile::~ScopedCPUProfile()
	{
#if LUX_ENABLE_PROFILING
		___tracy_emit_zone_end(ProfileZone);
#endif
		Renderer.RecordCPUProfile(Name, ProfileTimer.ElapsedMillis());
	}

	size_t SceneRenderer::FindPassProfileIndex(std::string_view name) const
	{
		static const auto indices = []
		{
			std::unordered_map<std::string_view, size_t> result;
			result.reserve(s_ProfiledSceneRendererPasses.size());
			for (size_t i = 0; i < s_ProfiledSceneRendererPasses.size(); ++i)
				result.emplace(s_ProfiledSceneRendererPasses[i], i);
			return result;
		}();

		const auto& profiles = m_Statistics.PassProfiles;
		if (const auto it = indices.find(name); it != indices.end() && it->second < profiles.size() && name == profiles[it->second].Name)
			return it->second;

		// Profiles can be recorded before BeginScene seeds the standard entries, or added by name.
		const auto it = std::ranges::find_if(profiles, [name](const PassProfile& profile) { return name == profile.Name; });
		return static_cast<size_t>(it - profiles.begin());
	}

	const SceneRenderer::PassProfile* SceneRenderer::FindPassProfile(std::string_view name) const
	{
		const size_t index = FindPassProfileIndex(name);
		return index < m_Statistics.PassProfiles.size() ? &m_Statistics.PassProfiles[index] : nullptr;
	}

	SceneRenderer::PassProfile& SceneRenderer::GetOrCreatePassProfile(const char* name)
	{
		const size_t index = FindPassProfileIndex(name);
		auto& profiles = m_Statistics.PassProfiles;
		if (index < profiles.size())
			return profiles[index];

		PassProfile& profile = profiles.emplace_back();
		profile.Name = name;
		return profile;
	}

	void SceneRenderer::ResetProfilingData()
	{
		if (m_Statistics.PassProfiles.size() != s_ProfiledSceneRendererPasses.size())
		{
			m_Statistics.PassProfiles.clear();
			m_Statistics.PassProfiles.reserve(s_ProfiledSceneRendererPasses.size());
			for (const char* passName : s_ProfiledSceneRendererPasses)
			{
				PassProfile& profile = m_Statistics.PassProfiles.emplace_back();
				profile.Name = passName;
			}
		}

		m_Statistics.TotalCPUTime = 0.0f;
		for (PassProfile& profile : m_Statistics.PassProfiles)
		{
			profile.CPUTime = 0.0f;
			profile.GPUTime = 0.0f;
			profile.Active = false;
			profile.GPUActive = false;
		}
	}

	void SceneRenderer::RecordCPUProfile(const char* name, float cpuTime)
	{
		PassProfile& profile = GetOrCreatePassProfile(name);
		profile.CPUTime += cpuTime;
		profile.Active = true;
		m_Statistics.TotalCPUTime += cpuTime;
	}

	void SceneRenderer::RecordStageCPUProfile(const char* name, float milliseconds)
	{
		PassProfile& profile = GetOrCreatePassProfile(name);
		profile.CPUTime += milliseconds;
		profile.Active = true;
	}

	void SceneRenderer::BeginProfiledGPU(const char* name)
	{
		PassProfile& profile = GetOrCreatePassProfile(name);
		profile.GPUActive = true;
		Renderer::BeginGPUPerfMarker(m_CommandBuffer, name);
	}

	void SceneRenderer::EndProfiledGPU()
	{
		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	void SceneRenderer::UpdateGPUProfileTimes()
	{
		if (!m_CommandBuffer)
			return;

		for (PassProfile& profile : m_Statistics.PassProfiles)
			if (profile.GPUActive)
				m_GPUProfileReads.push_back({ profile.Name, profile.GPUTime });

		m_CommandBuffer->ReadTimerQueryTimes(m_GPUProfileReads);
		m_GPUProfileReads.clear();
	}

	void SceneRenderer::UpdateMemoryStatistics()
	{
		// Memory statistics are display-only (Render Stats / Renderer Debugger panels) and
		// are gathered with a driver memory-budget query plus a render-graph alias-plan
		// pass — too heavy to run every frame for numbers that change slowly.
		// Refresh a few times per second and keep the previous values in between.
		if (m_MemoryStatsCountdown > 0)
		{
			m_MemoryStatsCountdown--;
			return;
		}
		m_MemoryStatsCountdown = MemoryStatsRefreshFrameInterval;

		auto& memoryStats = m_Statistics.MemoryStats;
		memoryStats = {};

		const GPUMemoryStats gpuStats = Renderer::GetGPUMemoryStats();
		memoryStats.BudgetBytes = gpuStats.TotalAvailable;
		memoryStats.UsedBytes = gpuStats.Used;
		memoryStats.BufferBytes = gpuStats.BufferAllocationSize;
		memoryStats.BufferCount = static_cast<uint32_t>(gpuStats.BufferAllocationCount);

		uint64_t estimatedBufferBytes = 0;
		uint32_t estimatedBufferCount = 0;
		auto addUniformBufferSet = [&](const Ref<UniformBufferSet>& bufferSet)
			{
				if (!bufferSet)
					return;

				estimatedBufferBytes += bufferSet->GetAllocatedSize();
				estimatedBufferCount += bufferSet->GetBufferCount();
			};
		auto addStorageBufferSet = [&](const Ref<StorageBufferSet>& bufferSet)
			{
				if (!bufferSet)
					return;

				estimatedBufferBytes += bufferSet->GetAllocatedSize();
				estimatedBufferCount += bufferSet->GetBufferCount();
			};

		addUniformBufferSet(m_UBSCamera);
		addUniformBufferSet(m_UBSScene);
		addUniformBufferSet(m_UBSShadow);
		addUniformBufferSet(m_UBSSpotShadow);
		addUniformBufferSet(m_UBSRendererData);
		addUniformBufferSet(m_UBSScreenData);
		addUniformBufferSet(m_UBSPointLights);
		addUniformBufferSet(m_UBSSpotLights);
		addStorageBufferSet(m_SBSObjectIndexes);
		addStorageBufferSet(m_SBSVisibleObjectIndexes);
		addStorageBufferSet(m_SBSGPUSceneInstances);
		addStorageBufferSet(m_SBSGPUMaterials);
		addStorageBufferSet(m_SBSMeshCullDrawData);
		addStorageBufferSet(m_SBSIndirectDrawCommands);
		addStorageBufferSet(m_SBSClusterAABBs);
		addStorageBufferSet(m_SBSPointLightGrid);
		addStorageBufferSet(m_SBSSpotLightGrid);
		addStorageBufferSet(m_SBSPointLightIndexList);
		addStorageBufferSet(m_SBSSpotLightIndexList);
		addStorageBufferSet(m_SBSClusterLightCounter);

		memoryStats.BufferBytes = std::max(memoryStats.BufferBytes, estimatedBufferBytes);
		memoryStats.BufferCount = std::max(memoryStats.BufferCount, estimatedBufferCount);

		std::unordered_set<uint64_t> renderTargetImageHandles;
		std::unordered_set<const Framebuffer*> framebuffers;

		auto addRenderTargetImage = [&](const Ref<Image2D>& image)
			{
				if (!image || !image->GetHandle())
					return;

				const uint64_t handle = reinterpret_cast<uint64_t>(image->GetHandle());
				if (!renderTargetImageHandles.insert(handle).second)
					return;

				memoryStats.RenderTargetCount++;
				uint64_t imageSize = image->GetGPUMemoryUsage();
				if (imageSize == 0)
				{
					const ImageSpecification& spec = image->GetSpecification();
					imageSize = Utils::GetImageMemorySize(spec.Format, spec.Width, spec.Height, spec.Mips, spec.Layers, spec.Samples);
				}
				memoryStats.RenderTargetBytes += imageSize;
			};

		auto addFramebuffer = [&](const Ref<Framebuffer>& framebuffer)
			{
				if (!framebuffer || !framebuffers.insert(framebuffer.Raw()).second)
					return;

				memoryStats.FramebufferCount++;
				for (uint32_t attachment = 0; attachment < framebuffer->GetColorAttachmentCount(); attachment++)
					addRenderTargetImage(framebuffer->GetImage(attachment));

				if (framebuffer->HasDepthAttachment())
					addRenderTargetImage(framebuffer->GetDepthImage());
			};

		auto addRenderPass = [&](const Ref<RenderPass>& pass)
			{
				if (!pass)
					return;

				addFramebuffer(pass->GetTargetFramebuffer());

				memoryStats.DescriptorSetCount += pass->GetDescriptorSetCount();
			};

		auto addComputePass = [&](const Ref<ComputePass>& pass)
			{
				if (!pass)
					return;

				memoryStats.DescriptorSetCount += pass->GetDescriptorSetCount();
			};

		for (const Ref<RenderPass>& pass : m_ShadowMapPasses)
			addRenderPass(pass);
		for (const Ref<RenderPass>& pass : m_ShadowMapStaticCachePasses)
			addRenderPass(pass);
		for (const Ref<RenderPass>& pass : m_ShadowMapDynamicPasses)
			addRenderPass(pass);
		addRenderPass(m_ShadowMapMaskedPass);
		addRenderPass(m_SpotShadowMapPass);
		addRenderPass(m_SpotShadowStaticCachePass);
		addRenderPass(m_SpotShadowDynamicPass);
		addRenderPass(m_SpotShadowMaskedPass);
		addRenderPass(m_PreDepthPass);
		addRenderPass(m_PreDepthVariants.Masked);
		addRenderPass(m_VisibilityDepthPass);
		addRenderTargetImage(m_VisibilityOutput);
		addRenderPass(m_AOCompositePass);
		addRenderPass(m_AODebugPass);
		addRenderPass(m_SSRCompositePass);
		addRenderPass(m_DOFPass);
		addRenderPass(m_JumpFloodInitPass);
		addRenderPass(m_JumpFloodPasses[0]);
		addRenderPass(m_JumpFloodPasses[1]);
		addRenderPass(m_JumpFloodCompositePass);
		addRenderPass(m_GeometryPass);
		addRenderPass(m_GeometryMeshletPass);
		for (const auto& passes : m_ShadowMeshletPasses)
			for (const Ref<RenderPass>& pass : passes)
				addRenderPass(pass);
		addRenderPass(m_GeometryPassTransparent);
		addRenderPass(m_DeferredLightingPass);
		addRenderPass(m_AreaLightPass);
		for (const Ref<RenderPass>& particlePass : m_ParticlePasses)
			addRenderPass(particlePass);
		addRenderPass(m_ParticleMeshPass);
		addRenderPass(m_GBufferDebugPass);
		addRenderPass(m_SelectedGeometryPass);
		addRenderPass(m_GeometryWireframePass);
		addRenderPass(m_PhysicsColliderPass);
		addRenderPass(m_DebugCategoryFillPass);
		addRenderPass(m_SkyboxPass);
		addRenderPass(m_CompositePass);
		addRenderPass(m_GridRenderPass);

		addFramebuffer(m_GeometryPassFramebuffer);
		addFramebuffer(m_SceneColorFramebuffer);
		addFramebuffer(m_CompositingFramebuffer);

		addComputePass(m_MeshCullingPass);
		addComputePass(m_ClusterBuildPass);
		addComputePass(m_ClusterLightCullingPass);
		addComputePass(m_HierarchicalDepthPass);
		addComputePass(m_PreIntegrationPass);
		addComputePass(m_PreConvolutionComputePass);
		addComputePass(m_GTAOComputePass);
		addComputePass(m_GTAODenoisePass[0]);
		addComputePass(m_GTAODenoisePass[1]);
		addComputePass(m_SSRPass);
		addComputePass(m_BloomFFTPass);

		if (m_HierarchicalDepthTexture.Texture)
			addRenderTargetImage(m_HierarchicalDepthTexture.Texture->GetImage());
		if (m_HierarchicalFarDepthTexture.Texture)
			addRenderTargetImage(m_HierarchicalFarDepthTexture.Texture->GetImage());
		if (m_PreIntegrationVisibilityTexture.Texture)
			addRenderTargetImage(m_PreIntegrationVisibilityTexture.Texture->GetImage());
		if (m_PreConvolutedTexture.Texture)
			addRenderTargetImage(m_PreConvolutedTexture.Texture->GetImage());
		if (m_BloomTexture)
			addRenderTargetImage(m_BloomTexture->GetImage());
		for (const Ref<Texture2D>& texture : { m_BloomFFTGrid[0], m_BloomFFTGrid[1], m_BloomFFTKernel[0], m_BloomFFTKernel[1] })
		{
			if (texture)
				addRenderTargetImage(texture->GetImage());
		}

		addRenderTargetImage(m_GTAOOutputImage);
		addRenderTargetImage(m_GTAODenoiseImage);
		addRenderTargetImage(m_GTAOFinalImage);
		addRenderTargetImage(m_GTAOEdgesOutputImage);
		addRenderTargetImage(m_SSRImage);
		addRenderTargetImage(m_SSRFinalImage);

		uint64_t liveImageBytes = 0;
		uint32_t liveImageCount = 0;
		Image2D::ForEachLiveImage([&](const Image2D& image)
		{
			uint64_t imageSize = image.GetGPUMemoryUsage();
			if (imageSize == 0)
			{
				const ImageSpecification& spec = image.GetSpecification();
				imageSize = Utils::GetImageMemorySize(spec.Format, spec.Width, spec.Height, spec.Mips, spec.Layers, spec.Samples);
			}

			liveImageBytes += imageSize;
			liveImageCount++;
		});

		const uint64_t imageAllocationSize = std::max(gpuStats.ImageAllocationSize, liveImageBytes);
		const uint32_t imageAllocationCount = std::max<uint32_t>(static_cast<uint32_t>(gpuStats.ImageAllocationCount), liveImageCount);
		memoryStats.TextureBytes = imageAllocationSize > memoryStats.RenderTargetBytes
			? imageAllocationSize - memoryStats.RenderTargetBytes
			: 0;
		memoryStats.TextureCount = imageAllocationCount > memoryStats.RenderTargetCount
			? imageAllocationCount - memoryStats.RenderTargetCount
			: 0;

		UpdateRenderGraphStatistics();
	}

	void SceneRenderer::BuildRenderGraph(bool executable)
	{
		m_RenderGraph.Reset();
		const ResolvedFrameEnvironment frame = ResolveFrameEnvironment();
		std::unordered_map<const Image2D*, RenderGraph::ResourceHandle> resourceLookup;
		std::unordered_map<const StorageBufferSet*, RenderGraph::ResourceHandle> bufferLookup;

		// Resource/pass names are only consumed by diagnostics and the Renderer Debugger
		// snapshot (which builds the graph with executable=false). The per-frame executable
		// build never feeds the debugger, so skip all name materialization there — names are
		// passed as string_view and only copied into a std::string when captured. This avoids
		// dozens of per-frame heap allocations (long literals + the std::format'd names).
#ifdef LUX_DEBUG
		// Debug also names the executable graph: the render graph's undeclared-access check reports
		// resources and passes by name.
		const bool captureNames = true;
#else
		const bool captureNames = !executable;
#endif
		const auto graphName = [captureNames](std::string_view name) -> std::string
			{
				return captureNames ? std::string(name) : std::string{};
			};

		auto reportGraphDiagnostic = [&](RenderGraph::DiagnosticSeverity severity,
			RenderGraph::DiagnosticCode code,
			std::string passName,
			std::string resourceName,
			std::string message,
			RenderGraph::ResourceHandle resource = RenderGraph::InvalidResource)
			{
				RenderGraph::Diagnostic diagnostic;
				diagnostic.Severity = severity;
				diagnostic.Code = code;
				diagnostic.PassName = std::move(passName);
				diagnostic.Resource = resource;
				diagnostic.ResourceName = std::move(resourceName);
				diagnostic.Message = std::move(message);
				m_RenderGraph.AddDiagnostic(std::move(diagnostic));
			};

		auto makeExecute = [&](auto memberFunction) -> RenderGraph::ExecuteCallback
			{
				if (!executable)
					return {};

				return [this, memberFunction]()
					{
						(this->*memberFunction)();
					};
			};

		auto addTexture = [&](std::string_view name, const Ref<Image2D>& image) -> RenderGraph::ResourceHandle
			{
				if (!image)
				{
					reportGraphDiagnostic(RenderGraph::DiagnosticSeverity::Error,
						RenderGraph::DiagnosticCode::NullTexture,
						{},
						std::string(name),
						std::format("Render graph resource '{}' is missing an Image2D reference.", name));
					return RenderGraph::InvalidResource;
				}

				if (!image->IsValid())
				{
					reportGraphDiagnostic(RenderGraph::DiagnosticSeverity::Error,
						RenderGraph::DiagnosticCode::NullTexture,
						{},
						std::string(name),
						std::format("Render graph resource '{}' has no valid GPU image handle.", name));
					return RenderGraph::InvalidResource;
				}

				const Image2D* key = image.Raw();
				if (auto it = resourceLookup.find(key); it != resourceLookup.end())
					return it->second;

				const ImageSpecification& spec = image->GetSpecification();
				const bool allowAlias = IsRenderGraphAliasCandidate(image);
				RenderGraph::TextureDesc desc;
				desc.Name = graphName(name);
				desc.Image = image;
				desc.Format = spec.Format;
				desc.Usage = spec.Usage;
				desc.Dimension = spec.Dimension;
				desc.Width = spec.Width;
				desc.Height = spec.Height;
				desc.Mips = spec.Mips;
				desc.Layers = spec.Layers;
				desc.Samples = spec.Samples;
				desc.Transient = allowAlias;
				desc.AllowAlias = allowAlias;
				const RenderGraph::ResourceHandle resource = m_RenderGraph.AddTransientTexture(desc);
				resourceLookup[key] = resource;
				return resource;
			};

		auto addBuffer = [&](std::string_view name, const Ref<StorageBufferSet>& bufferSet) -> RenderGraph::ResourceHandle
			{
				if (!bufferSet)
					return RenderGraph::InvalidResource;

				if (auto it = bufferLookup.find(bufferSet.Raw()); it != bufferLookup.end())
					return it->second;

				RenderGraph::BufferDesc desc;
				desc.Name = graphName(name);
				desc.Set = bufferSet;
				const RenderGraph::ResourceHandle resource = m_RenderGraph.AddExternalBuffer(desc);
				bufferLookup[bufferSet.Raw()] = resource;
				return resource;
			};

		auto addFramebufferResources = [&](std::string_view name, const Ref<Framebuffer>& framebuffer)
			{
				std::vector<RenderGraph::ResourceHandle> resources;
				if (!framebuffer)
				{
					reportGraphDiagnostic(RenderGraph::DiagnosticSeverity::Error,
						RenderGraph::DiagnosticCode::NullTexture,
						std::string(name),
						std::string(name),
						std::format("Render graph pass '{}' has no target framebuffer.", name));
					return resources;
				}

				for (uint32_t attachment = 0; attachment < framebuffer->GetColorAttachmentCount(); attachment++)
				{
					std::string childName = captureNames ? std::format("{} Color {}", name, attachment) : std::string{};
					resources.push_back(addTexture(childName, framebuffer->GetImage(attachment)));
				}
				if (framebuffer->HasDepthAttachment())
				{
					std::string depthName = captureNames ? std::format("{} Depth", name) : std::string{};
					resources.push_back(addTexture(depthName, framebuffer->GetDepthImage()));
				}

				return resources;
			};

		auto addRenderPassResources = [&](std::string_view name, const Ref<RenderPass>& pass)
			{
				if (!pass)
				{
					reportGraphDiagnostic(RenderGraph::DiagnosticSeverity::Error,
						RenderGraph::DiagnosticCode::NullTexture,
						std::string(name),
						std::string(name),
						std::format("Render graph pass '{}' is missing its RenderPass object.", name));
					return std::vector<RenderGraph::ResourceHandle>{};
				}

				return addFramebufferResources(name, pass->GetTargetFramebuffer());
			};

		auto appendResources = [](std::vector<RenderGraph::ResourceHandle>& dst, const std::vector<RenderGraph::ResourceHandle>& src)
			{
				dst.insert(dst.end(), src.begin(), src.end());
			};

		// Access kinds for a pass's textures, from the same reads/writes the graph has always used (so
		// lifetimes and aliasing are unchanged):
		//   graphics: written textures are the framebuffer's attachments - color or depth by format, and
		//             read + write is load-and-store; read-only textures are sampled.
		//   compute:  written-only textures are storage writes, read-only ones are sampled. One both read
		//             and written (an in-place mip chain, a ping-pong) is declared as both, which leaves it
		//             to the dispatches' own requirements instead of a pass-entry state.
		auto textureAccesses = [&](const std::vector<RenderGraph::ResourceHandle>& reads,
			const std::vector<RenderGraph::ResourceHandle>& writes, RenderGraph::PassFlags flags)
			{
				using AccessKind = RenderGraph::AccessKind;
				const bool graphics = RenderGraph::HasFlag(flags, RenderGraph::PassFlags::Graphics);
				const auto& textures = m_RenderGraph.GetTextures();

				std::vector<RenderGraph::ResourceAccess> accesses;
				accesses.reserve(reads.size() + writes.size());
				auto contains = [](const std::vector<RenderGraph::ResourceHandle>& list, RenderGraph::ResourceHandle resource)
					{
						return std::find(list.begin(), list.end(), resource) != list.end();
					};

				for (RenderGraph::ResourceHandle resource : writes)
				{
					if (resource >= textures.size())
						continue;

					const bool alsoRead = contains(reads, resource);
					if (graphics)
					{
						const bool depth = Utils::IsDepthFormat(textures[resource].Format);
						const AccessKind kind = depth
							? (alsoRead ? AccessKind::DepthReadWrite : AccessKind::DepthWrite)
							: (alsoRead ? AccessKind::ColorReadWrite : AccessKind::ColorWrite);
						accesses.push_back({ resource, kind });
					}
					else
					{
						accesses.push_back({ resource, AccessKind::StorageWrite });
						if (alsoRead)
							accesses.push_back({ resource, AccessKind::SampledRead });
					}
				}

				for (RenderGraph::ResourceHandle resource : reads)
				{
					if (resource < textures.size() && !contains(writes, resource))
						accesses.push_back({ resource, AccessKind::SampledRead });
				}

				return accesses;
			};

		// `buffers`: the storage buffers the pass uses (the graph orders passes around them; buffers
		// never alias). Textures get their access kinds from `reads`/`writes` above.
		auto addPass = [&](std::string_view name,
			std::vector<RenderGraph::ResourceHandle> reads,
			std::vector<RenderGraph::ResourceHandle> writes,
			RenderGraph::PassFlags flags,
			RenderGraph::ExecuteCallback execute = {},
			std::initializer_list<RenderGraph::ResourceAccess> buffers = {})
			{
				if (reads.empty() && writes.empty() && buffers.size() == 0 && !execute)
					return;

				RenderGraph::PassDesc pass;
				pass.Name = graphName(name);
				pass.DebugName = name.data(); // string-literal backed; valid for the process lifetime
				pass.Accesses = textureAccesses(reads, writes, flags);
				for (const RenderGraph::ResourceAccess& buffer : buffers)
				{
					if (buffer.Resource != RenderGraph::InvalidResource)
						pass.Accesses.push_back(buffer);
				}
				pass.Reads = std::move(reads);
				pass.Writes = std::move(writes);
				pass.Flags = execute
					? RenderGraph::CombineFlags(flags, RenderGraph::PassFlags::SideEffect)
					: flags;
				pass.Execute = std::move(execute);
				m_RenderGraph.AddPass(std::move(pass));
			};

		// Storage buffers passes communicate through. Invalid when a set does not exist.
		using AccessKind = RenderGraph::AccessKind;
		const RenderGraph::ResourceHandle visibleObjectIndexes = addBuffer("Visible Object Indexes", m_SBSVisibleObjectIndexes);
		const RenderGraph::ResourceHandle objectIndexes = addBuffer("Object Indexes", m_SBSObjectIndexes);
		const RenderGraph::ResourceHandle indirectDrawCommands = addBuffer("Indirect Draw Commands", m_SBSIndirectDrawCommands);
		// Draw passes read the culled indirect arguments only with GPU-driven rendering on.
		const RenderGraph::ResourceHandle indirectArgs = m_Options.EnableGPUDrivenRendering ? indirectDrawCommands : RenderGraph::InvalidResource;
		const RenderGraph::ResourceHandle clusterAABBs = addBuffer("Cluster AABBs", m_SBSClusterAABBs);
		const RenderGraph::ResourceHandle pointLightGrid = addBuffer("Point Light Grid", m_SBSPointLightGrid);
		const RenderGraph::ResourceHandle spotLightGrid = addBuffer("Spot Light Grid", m_SBSSpotLightGrid);
		const RenderGraph::ResourceHandle pointLightIndexList = addBuffer("Point Light Index List", m_SBSPointLightIndexList);
		const RenderGraph::ResourceHandle spotLightIndexList = addBuffer("Spot Light Index List", m_SBSSpotLightIndexList);
		const RenderGraph::ResourceHandle clusterLightCounter = addBuffer("Cluster Light Counter", m_SBSClusterLightCounter);
		const RenderGraph::ResourceHandle giProbes = m_GIProbes ? m_RenderGraph.AddExternalBuffer({ graphName("GI Probes"), {}, m_GIProbes }) : RenderGraph::InvalidResource;
		const RenderGraph::ResourceHandle lightmapRects = m_LightmapRects ? m_RenderGraph.AddExternalBuffer({ graphName("Lightmap Rects"), {}, m_LightmapRects }) : RenderGraph::InvalidResource;
		const RenderGraph::ResourceHandle lightmapAtlas = m_LightmapAtlas ? m_RenderGraph.AddExternalBuffer({ graphName("Lightmap Atlas"), {}, m_LightmapAtlas }) : RenderGraph::InvalidResource;

		std::vector<RenderGraph::ResourceHandle> directionalShadowOutputs = { addTexture("Directional Shadow Atlas", m_ShadowMapImage) };
		std::vector<RenderGraph::ResourceHandle> spotShadowOutputs = { addTexture("Spot Shadow Atlas", m_SpotShadowMapImage) };
		// Skinning writes every skinned proxy's vertices first: the passes that draw them follow in declaration
		// order, and their draws require the output as a vertex buffer (the command buffer's tracker places the
		// barrier). Not in the graph at all in a frame with nothing skinned.
		if (!m_SkinnedMeshes.empty())
		{
			const RenderGraph::ResourceHandle skinnedVertices = addBuffer("Skinned Vertices", m_SBSSkinnedVertices);
			addPass("Skinning", {}, {}, RenderGraph::PassFlags::Compute, makeExecute(&SceneRenderer::SkinningPass),
				{ { skinnedVertices, AccessKind::StorageWrite } });
		}

		const bool grassActive = m_Grass && (!executable || HasGrass());
		if (grassActive)
			addPass("Grass Generate", {}, {}, static_cast<RenderGraph::PassFlags>(static_cast<uint32_t>(RenderGraph::PassFlags::Compute)
				| static_cast<uint32_t>(RenderGraph::PassFlags::UntrackedResources) | static_cast<uint32_t>(RenderGraph::PassFlags::NeverCull)), makeExecute(&SceneRenderer::GrassGeneratePass));

		if (m_UseGPUCullGroups)
		{
			// The shadow cull writes the shadow passes' instances and indirect args.
			addPass("Shadow Mesh Culling", {}, {}, RenderGraph::PassFlags::Compute, makeExecute(&SceneRenderer::ShadowMeshCullingPass),
				{ { objectIndexes, AccessKind::StorageReadWrite }, { indirectDrawCommands, AccessKind::StorageReadWrite } });
			addPass("Directional Shadow Maps", {}, directionalShadowOutputs, RenderGraph::PassFlags::Graphics, makeExecute(&SceneRenderer::ShadowMapPass),
				{ { objectIndexes, AccessKind::StorageRead }, { indirectDrawCommands, AccessKind::IndirectArgs } });
			addPass("Spot Shadow Maps", {}, spotShadowOutputs, RenderGraph::PassFlags::Graphics, makeExecute(&SceneRenderer::SpotShadowMapPass),
				{ { objectIndexes, AccessKind::StorageRead }, { indirectDrawCommands, AccessKind::IndirectArgs } });
		}
		else
		{
			addPass("Directional Shadow Maps", {}, directionalShadowOutputs, RenderGraph::PassFlags::Graphics, makeExecute(&SceneRenderer::ShadowMapPass));
			addPass("Spot Shadow Maps", {}, spotShadowOutputs, RenderGraph::PassFlags::Graphics, makeExecute(&SceneRenderer::SpotShadowMapPass));
		}

		std::vector<RenderGraph::ResourceHandle> shadowOutputs = directionalShadowOutputs;
		appendResources(shadowOutputs, spotShadowOutputs);

		// With cull groups the early cull (frustum and LOD) writes the prepass's instances into ObjectIndexes
		// and its indirect args; the prepass then draws those indirect.
		std::vector<RenderGraph::ResourceHandle> preDepthOutputs = addRenderPassResources("PreDepth", m_PreDepthPass);
		if (m_UseGPUCullGroups)
		{
			addPass("Early Mesh Culling", {}, {}, RenderGraph::PassFlags::Compute, makeExecute(&SceneRenderer::EarlyMeshCullingPass),
				{ { objectIndexes, AccessKind::StorageReadWrite }, { indirectDrawCommands, AccessKind::StorageReadWrite } });
			addPass("PreDepth", {}, preDepthOutputs, RenderGraph::PassFlags::Graphics, makeExecute(&SceneRenderer::PreDepthPass),
				{ { objectIndexes, AccessKind::StorageRead }, { indirectDrawCommands, AccessKind::IndirectArgs } });
		}
		else
		{
			addPass("PreDepth", {}, preDepthOutputs, RenderGraph::PassFlags::Graphics, makeExecute(&SceneRenderer::PreDepthPass));
		}

		const bool visibilityMSAA = IsVisibilityReady();
		RenderGraph::ResourceHandle visibilityDepth = RenderGraph::InvalidResource;
		if (visibilityMSAA)
		{
			visibilityDepth = addTexture("Visibility Depth", m_VisibilityDepthPass->GetDepthOutput());
			if (m_UseGPUCullGroups)
				addPass("Visibility Depth", {}, { visibilityDepth }, RenderGraph::PassFlags::Graphics, makeExecute(&SceneRenderer::VisibilityDepthPass),
					{ { objectIndexes, AccessKind::StorageRead }, { indirectDrawCommands, AccessKind::IndirectArgs } });
			else
				addPass("Visibility Depth", {}, { visibilityDepth }, RenderGraph::PassFlags::Graphics, makeExecute(&SceneRenderer::VisibilityDepthPass));
		}

		// Mesh culling needs conservative far depth before the G-buffer.
		std::vector<RenderGraph::ResourceHandle> farDepth;
		farDepth.push_back(m_HierarchicalFarDepthTexture.Texture ? addTexture("HZBFar", m_HierarchicalFarDepthTexture.Texture->GetImage()) : RenderGraph::InvalidResource);
		addPass("HZB Far", preDepthOutputs, farDepth, RenderGraph::PassFlags::Compute, makeExecute(&SceneRenderer::HZBCompute));
		addPass("Mesh Culling", farDepth, {}, RenderGraph::PassFlags::Compute, makeExecute(&SceneRenderer::MeshCullingPass),
			{ { objectIndexes, AccessKind::StorageRead }, { visibleObjectIndexes, AccessKind::StorageWrite }, { indirectDrawCommands, AccessKind::StorageReadWrite } });

		// Cluster build + light culling are depth-independent (they only need the
		// camera + light UBOs), so with EnableAsyncCompute they run on the compute
		// queue in FlushDrawList *before* this graphics graph and are omitted here.
		// Their SSBO outputs (light grids/index lists) feed deferred lighting; the
		// cross-queue ordering is a QueueWaitForCommandList, not a graph edge; the
		// in-graph readers then see the light buffers as external inputs. A cross-queue
		// graph edge is a follow-up (NRI migration plan, follow-ups).
		if (!m_Options.EnableAsyncCompute || !m_ComputeCommandBuffer)
		{
			// Cluster build runs before light culling; it only depends on the camera projection.
			addPass("Cluster Build", {}, {}, RenderGraph::PassFlags::Compute, makeExecute(&SceneRenderer::ClusterBuildPass),
				{ { clusterAABBs, AccessKind::StorageWrite } });

			// Cluster light assignment depends on the cluster AABBs + the light UBOs; it is
			// depth-independent. The grids and counter are cleared first (a transfer inside the pass).
			addPass("Cluster Light Culling", {}, {}, RenderGraph::PassFlags::Compute, makeExecute(&SceneRenderer::ClusterLightCullingPass),
				{
					{ clusterAABBs, AccessKind::StorageRead },
					{ clusterLightCounter, AccessKind::StorageReadWrite },
					{ pointLightGrid, AccessKind::StorageWrite },
					{ spotLightGrid, AccessKind::StorageWrite },
					{ pointLightIndexList, AccessKind::StorageWrite },
					{ spotLightIndexList, AccessKind::StorageWrite },
				});
		}

		// GPU particles move against the prepass depth, before the G-buffer (mesh particles) and the billboards.
		const bool particlesActive = m_ParticleSimulatePass && (executable ? !m_ParticleDraws.empty() : true);
		if (particlesActive)
			addPass("Particle Simulate", preDepthOutputs, {}, static_cast<RenderGraph::PassFlags>(static_cast<uint32_t>(RenderGraph::PassFlags::Compute)
				| static_cast<uint32_t>(RenderGraph::PassFlags::UntrackedResources) | static_cast<uint32_t>(RenderGraph::PassFlags::NeverCull)), makeExecute(&SceneRenderer::ParticleSimulatePass));

		if (particlesActive && m_ParticleShadowPasses[0] && !directionalShadowOutputs.empty()
			&& (!executable || std::any_of(m_ParticleDraws.begin(), m_ParticleDraws.end(), [](const ParticleDraw& draw) { return draw.MeshSource != nullptr; })))
			addPass("Particle Shadows", directionalShadowOutputs, directionalShadowOutputs, RenderGraph::PassFlags::Graphics, makeExecute(&SceneRenderer::ParticleShadowPass));

		if (particlesActive && m_ParticleSpotShadowPass
			&& (!executable || (m_SpotShadowCount > 0 && HasMeshParticles())))
			addPass("Particle Spot Shadows", spotShadowOutputs, spotShadowOutputs, RenderGraph::PassFlags::Graphics, makeExecute(&SceneRenderer::ParticleSpotShadowPass));

		// Scene color first so the image the G-buffer borrows for emission keeps its own name.
		std::vector<RenderGraph::ResourceHandle> sceneColorOutputs = addFramebufferResources("SceneColor", m_SceneColorFramebuffer);
		std::vector<RenderGraph::ResourceHandle> gbufferOutputs = addFramebufferResources("GBuffer", m_GeometryPassFramebuffer);
		// Keep gbufferOutputs meaning "the G-buffer targets" for its readers; the emission write into
		// scene color is declared on the GBuffer pass alone.
		std::erase_if(gbufferOutputs, [&](RenderGraph::ResourceHandle handle)
			{
				return std::find(sceneColorOutputs.begin(), sceneColorOutputs.end(), handle) != sceneColorOutputs.end();
			});
		std::vector<RenderGraph::ResourceHandle> skyboxOutputs = addRenderPassResources("Skybox", m_SkyboxPass);
		addPass("Skybox", {}, skyboxOutputs, RenderGraph::PassFlags::Graphics, makeExecute(&SceneRenderer::SkyboxPass));

		std::vector<RenderGraph::ResourceHandle> sceneColorCurrent = skyboxOutputs.empty() ? sceneColorOutputs : skyboxOutputs;

		std::vector<RenderGraph::ResourceHandle> selectedOutputs;
		if (m_SelectedGeometryPass && (executable ? !GetMeshPass(MeshPassType::SelectedMask).DrawList.empty() : true))
		{
			selectedOutputs = addRenderPassResources("SelectedGeometry", m_SelectedGeometryPass);
			addPass("Selected Geometry", preDepthOutputs, selectedOutputs, RenderGraph::PassFlags::Graphics, makeExecute(&SceneRenderer::SelectedGeometryPass),
				{ { visibleObjectIndexes, AccessKind::StorageRead }, { indirectArgs, AccessKind::IndirectArgs } });
		}

		std::vector<RenderGraph::ResourceHandle> geometryOutputs = gbufferOutputs;
		appendResources(geometryOutputs, sceneColorCurrent);

		{
			// Emission lands in scene color on top of the sky, so the pass reads what is there.
			std::vector<RenderGraph::ResourceHandle> gbufferReads = preDepthOutputs;
			appendResources(gbufferReads, sceneColorCurrent);
			std::vector<RenderGraph::ResourceHandle> gbufferWrites = gbufferOutputs;
			appendResources(gbufferWrites, sceneColorOutputs);
			addPass("GBuffer", gbufferReads, gbufferWrites, RenderGraph::PassFlags::Graphics, makeExecute(&SceneRenderer::GBufferPass),
				{ { visibleObjectIndexes, AccessKind::StorageRead }, { indirectArgs, AccessKind::IndirectArgs },
					{ lightmapRects, AccessKind::StorageReadWrite }, { lightmapAtlas, AccessKind::StorageRead },
					{ giProbes, m_ClearGIProbes || (m_GIProbesActive && !m_Options.EnableRealtimeGI) ? AccessKind::StorageReadWrite : AccessKind::StorageRead } });

			const bool meshParticles = particlesActive && (!executable || std::any_of(m_ParticleDraws.begin(), m_ParticleDraws.end(), [](const ParticleDraw& draw) { return draw.MeshSource != nullptr; }));
			if (meshParticles && m_ParticleMeshPass)
			{
				std::vector<RenderGraph::ResourceHandle> meshWrites = gbufferOutputs;
				appendResources(meshWrites, sceneColorOutputs);
				std::vector<RenderGraph::ResourceHandle> meshReads = meshWrites;
				appendResources(meshReads, preDepthOutputs);
				addPass("Particle Meshes", meshReads, meshWrites, RenderGraph::PassFlags::Graphics, makeExecute(&SceneRenderer::ParticleMeshPass));
			}
		}

		if (grassActive)
		{
			std::vector<RenderGraph::ResourceHandle> grassWrites = gbufferOutputs;
			appendResources(grassWrites, sceneColorOutputs);
			std::vector<RenderGraph::ResourceHandle> grassReads = grassWrites;
			appendResources(grassReads, preDepthOutputs);
			addPass("Grass", grassReads, grassWrites, RenderGraph::PassFlags::Graphics, makeExecute(&SceneRenderer::GrassPass));
		}

		// The near pyramid samples the shared depth attachment after foliage has written it.
		std::vector<RenderGraph::ResourceHandle> hzbOutputs;
		hzbOutputs.push_back(m_HierarchicalDepthTexture.Texture ? addTexture("HZB", m_HierarchicalDepthTexture.Texture->GetImage()) : RenderGraph::InvalidResource);
		if ((m_Options.EnableGTAO || SSRActive()) && !PathTracerCoversRaster())
			addPass("HZB", preDepthOutputs, hzbOutputs, RenderGraph::PassFlags::Compute, makeExecute(&SceneRenderer::SurfaceDepthPass));

		// PreIntegration's visibility pyramid is consumed only by SSR — skip the
		// whole pass (and its per-mip dispatches) when SSR is off or the path tracer replaces it. The vector stays
		// in scope because the SSR node below appends it as a read dependency.
		std::vector<RenderGraph::ResourceHandle> preIntegrationOutputs;
		if (SSRActive() && !PathTracerCoversRaster())
		{
			preIntegrationOutputs.push_back(m_PreIntegrationVisibilityTexture.Texture ? addTexture("PreIntegration Visibility", m_PreIntegrationVisibilityTexture.Texture->GetImage()) : RenderGraph::InvalidResource);
			addPass("PreIntegration", hzbOutputs, preIntegrationOutputs, RenderGraph::PassFlags::Compute, makeExecute(&SceneRenderer::PreIntegration));
		}

		// GTAO runs on GBuffer depth/normals, before deferred lighting: the AO composite resolves it to a
		// full-resolution occlusion image that lighting applies to indirect light only.
		std::vector<RenderGraph::ResourceHandle> aoFinalOutputs;
		std::vector<RenderGraph::ResourceHandle> aoResolvedOutputs;
		if (m_Options.EnableGTAO)
		{
			const RenderGraph::ResourceHandle gtaoOutput = addTexture("GTAO Output", m_GTAOOutputImage);
			const RenderGraph::ResourceHandle gtaoDenoise = addTexture("GTAO Denoise", m_GTAODenoiseImage);
			const RenderGraph::ResourceHandle gtaoEdges = addTexture("GTAO Edges", m_GTAOEdgesOutputImage);

			std::vector<RenderGraph::ResourceHandle> gtaoReads = gbufferOutputs;
			appendResources(gtaoReads, preDepthOutputs);
			appendResources(gtaoReads, hzbOutputs);
			addPass("GTAO", gtaoReads, { gtaoOutput, gtaoEdges }, RenderGraph::PassFlags::Compute, makeExecute(&SceneRenderer::GTAOCompute));
			addPass("GTAO Denoise", { gtaoOutput, gtaoEdges }, { gtaoDenoise, gtaoOutput }, RenderGraph::PassFlags::Compute, makeExecute(&SceneRenderer::GTAODenoiseCompute));

			aoFinalOutputs = { gtaoOutput, gtaoDenoise };

			if (m_AOCompositePass)
			{
				std::vector<RenderGraph::ResourceHandle> aoCompositeReads = gbufferOutputs;
				appendResources(aoCompositeReads, preDepthOutputs);
				appendResources(aoCompositeReads, aoFinalOutputs);
				aoResolvedOutputs = addRenderPassResources("AO Composite", m_AOCompositePass);
				addPass("AO Composite", aoCompositeReads, aoResolvedOutputs, RenderGraph::PassFlags::Graphics, makeExecute(&SceneRenderer::AOComposite));
			}
		}

		{
			if (GetRTVisibilityFlags() != 0u)
			{
				std::vector<RenderGraph::ResourceHandle> shadowReads = gbufferOutputs;
				appendResources(shadowReads, preDepthOutputs);
				addPass("RTShadows", shadowReads, {}, static_cast<RenderGraph::PassFlags>(static_cast<uint32_t>(RenderGraph::PassFlags::Compute) | static_cast<uint32_t>(RenderGraph::PassFlags::UntrackedResources) | static_cast<uint32_t>(RenderGraph::PassFlags::NeverCull)), makeExecute(&SceneRenderer::RTShadowsPass));
			}
			if (CloudPassActive() && m_Options.Clouds.SkyReflections)
				addPass("Cloud Sky Map", preDepthOutputs, {}, static_cast<RenderGraph::PassFlags>(static_cast<uint32_t>(RenderGraph::PassFlags::Compute) | static_cast<uint32_t>(RenderGraph::PassFlags::UntrackedResources) | static_cast<uint32_t>(RenderGraph::PassFlags::NeverCull)), makeExecute(&SceneRenderer::CloudSkyMapPass));
			if (CloudPassActive())
				addPass("Cloud Shadows", preDepthOutputs, {}, static_cast<RenderGraph::PassFlags>(static_cast<uint32_t>(RenderGraph::PassFlags::Compute) | static_cast<uint32_t>(RenderGraph::PassFlags::UntrackedResources) | static_cast<uint32_t>(RenderGraph::PassFlags::NeverCull)), makeExecute(&SceneRenderer::CloudShadowsPass));
			std::vector<RenderGraph::ResourceHandle> deferredReads = gbufferOutputs;
			appendResources(deferredReads, preDepthOutputs);
			appendResources(deferredReads, shadowOutputs);
			appendResources(deferredReads, sceneColorCurrent);
			appendResources(deferredReads, aoResolvedOutputs);
			std::vector<RenderGraph::ResourceHandle> deferredOutputs = addRenderPassResources("Deferred Lighting", m_DeferredLightingPass);
			addPass("Deferred Lighting", deferredReads, deferredOutputs, RenderGraph::PassFlags::Graphics, makeExecute(&SceneRenderer::DeferredLightingPass),
				{
					{ visibleObjectIndexes, AccessKind::StorageRead },
					{ pointLightGrid, AccessKind::StorageRead },
					{ spotLightGrid, AccessKind::StorageRead },
					{ pointLightIndexList, AccessKind::StorageRead },
					{ spotLightIndexList, AccessKind::StorageRead },
				});
			sceneColorCurrent = deferredOutputs;

			if (m_AreaLightCount > 0 && m_AreaLightPass)
			{
				std::vector<RenderGraph::ResourceHandle> areaReads = gbufferOutputs;
				appendResources(areaReads, preDepthOutputs);
				appendResources(areaReads, shadowOutputs);
				appendResources(areaReads, sceneColorCurrent);
				std::vector<RenderGraph::ResourceHandle> areaOutputs = addRenderPassResources("Area Lights", m_AreaLightPass);
				const auto areaFlags = (m_Options.EnableRTAreaLightShadows || m_Options.EnableRTTranslucentShadows) && RHIDevice::SupportsRayQuery()
					? static_cast<RenderGraph::PassFlags>(static_cast<uint32_t>(RenderGraph::PassFlags::Graphics) | static_cast<uint32_t>(RenderGraph::PassFlags::UntrackedResources))
					: RenderGraph::PassFlags::Graphics;
				addPass("Area Lights", areaReads, areaOutputs, areaFlags, makeExecute(&SceneRenderer::AreaLightPass));
				sceneColorCurrent = areaOutputs;
			}

			geometryOutputs = gbufferOutputs;
			appendResources(geometryOutputs, sceneColorCurrent);
		}

		if (UsesGBufferDebugPass(m_DebugViewMode) && m_GBufferDebugPass)
		{
			std::vector<RenderGraph::ResourceHandle> debugReads = gbufferOutputs;
			appendResources(debugReads, sceneColorCurrent);
			addPass("GBuffer Debug", debugReads, addRenderPassResources("GBuffer Debug", m_GBufferDebugPass), RenderGraph::PassFlags::Graphics, makeExecute(&SceneRenderer::GBufferDebugPass),
				{ { visibleObjectIndexes, AccessKind::StorageRead } });
		}

		if (m_Options.EnableGTAO && m_DebugViewMode == DebugViewMode::AO && m_AODebugPass)
		{
			std::vector<RenderGraph::ResourceHandle> aoDebugReads = geometryOutputs;
			appendResources(aoDebugReads, preDepthOutputs);
			appendResources(aoDebugReads, aoFinalOutputs);
			addPass("AO Debug", aoDebugReads, addRenderPassResources("AO Debug", m_AODebugPass), RenderGraph::PassFlags::Graphics, makeExecute(&SceneRenderer::AODebugPass));
		}

		if (m_Options.EnableRTCaustics && RHIDevice::SupportsRayQuery())
		{
			auto reads = sceneColorCurrent;
			appendResources(reads, gbufferOutputs);
			appendResources(reads, preDepthOutputs);
			addPass("RT Caustics", reads, sceneColorCurrent, static_cast<RenderGraph::PassFlags>(
				static_cast<uint32_t>(RenderGraph::PassFlags::Compute) | static_cast<uint32_t>(RenderGraph::PassFlags::UntrackedResources)
				| static_cast<uint32_t>(RenderGraph::PassFlags::NeverCull)), makeExecute(&SceneRenderer::RTCausticsPass));
		}

		// Opaque-surface GI belongs in the input to refraction, SSR and particle compositing.
		if (m_Options.EnableRTGI && RHIDevice::SupportsRayQuery())
		{
			auto reads = sceneColorCurrent;
			if (m_Options.RTGIHalfResolution)
			{
				appendResources(reads, gbufferOutputs);
				appendResources(reads, preDepthOutputs);
			}
			addPass("RTGI", reads, sceneColorCurrent, static_cast<RenderGraph::PassFlags>(
				static_cast<uint32_t>(RenderGraph::PassFlags::Compute) | static_cast<uint32_t>(RenderGraph::PassFlags::UntrackedResources)
				| static_cast<uint32_t>(RenderGraph::PassFlags::NeverCull)), makeExecute(&SceneRenderer::RTGIPass));
		}

		// The pre-convolved opaque scene feeds SSR and refraction; it runs when either needs it.
		std::vector<RenderGraph::ResourceHandle> preConvolutionOutputs;
		if (SSRActive() || m_FrameHasRefraction)
		{
			preConvolutionOutputs.push_back(m_PreConvolutedTexture.Texture ? addTexture("Pre-Convoluted Scene", m_PreConvolutedTexture.Texture->GetImage()) : RenderGraph::InvalidResource);
			addPass("Pre-Convolution", sceneColorCurrent, preConvolutionOutputs, RenderGraph::PassFlags::Compute, makeExecute(&SceneRenderer::PreConvolutionCompute));
		}

		std::vector<RenderGraph::ResourceHandle> ssrOutputs;
		if (SSRActive())
		{
			const RenderGraph::ResourceHandle ssrImage = addTexture("SSR", m_SSRImage);
			ssrOutputs.push_back(ssrImage);

			std::vector<RenderGraph::ResourceHandle> ssrReads = geometryOutputs;
			appendResources(ssrReads, hzbOutputs);
			appendResources(ssrReads, preIntegrationOutputs);
			appendResources(ssrReads, preConvolutionOutputs);
			appendResources(ssrReads, aoFinalOutputs);
			addPass("SSR", ssrReads, ssrOutputs, RenderGraph::PassFlags::Compute, makeExecute(&SceneRenderer::SSRCompute));


			std::vector<RenderGraph::ResourceHandle> ssrCompositeReads = geometryOutputs;
			appendResources(ssrCompositeReads, ssrOutputs);
			appendResources(ssrCompositeReads, sceneColorCurrent);
			std::vector<RenderGraph::ResourceHandle> ssrCompositeOutputs = addRenderPassResources("SSR Composite", m_SSRCompositePass);
			addPass("SSR Composite", ssrCompositeReads, ssrCompositeOutputs, RenderGraph::PassFlags::Graphics, makeExecute(&SceneRenderer::SSRCompositePass));
			sceneColorCurrent = ssrCompositeOutputs;
		}

		// Water goes over the opaque scene, under the clouds, the fog and the transparent meshes.
		if (m_WaterCount > 0)
		{
			auto reads = sceneColorCurrent;
			appendResources(reads, preDepthOutputs);
			appendResources(reads, shadowOutputs);
			addPass("Water", reads, sceneColorCurrent, static_cast<RenderGraph::PassFlags>(
				static_cast<uint32_t>(RenderGraph::PassFlags::Compute) | static_cast<uint32_t>(RenderGraph::PassFlags::UntrackedResources)
				| static_cast<uint32_t>(RenderGraph::PassFlags::NeverCull)), makeExecute(&SceneRenderer::WaterPass));
		}

		// Clouds go over the opaque scene and under the transparent meshes and particles. Absent with no cloud.
		if (CloudPassActive())
			addPass("Volumetric Clouds", sceneColorCurrent, sceneColorCurrent, static_cast<RenderGraph::PassFlags>(
				static_cast<uint32_t>(RenderGraph::PassFlags::Compute) | static_cast<uint32_t>(RenderGraph::PassFlags::UntrackedResources)
				| static_cast<uint32_t>(RenderGraph::PassFlags::NeverCull)), makeExecute(&SceneRenderer::CloudsPass));

		// Volumetric fog goes over the opaque scene and the clouds, under the transparent meshes and particles.
		if (VolumetricFogActive())
		{
			auto reads = sceneColorCurrent;
			appendResources(reads, preDepthOutputs);
			appendResources(reads, shadowOutputs);
			addPass("Volumetric Fog", reads, sceneColorCurrent, static_cast<RenderGraph::PassFlags>(
				static_cast<uint32_t>(RenderGraph::PassFlags::Compute) | static_cast<uint32_t>(RenderGraph::PassFlags::UntrackedResources)
				| static_cast<uint32_t>(RenderGraph::PassFlags::NeverCull)), makeExecute(&SceneRenderer::VolumetricFogPass),
				{
					{ pointLightGrid, AccessKind::StorageRead },
					{ spotLightGrid, AccessKind::StorageRead },
					{ pointLightIndexList, AccessKind::StorageRead },
					{ spotLightIndexList, AccessKind::StorageRead },
				});
		}

		// Executable graphs skip the node entirely when nothing transparent was
		// submitted (avoids the render-pass open/clear); non-executable (debug
		// snapshot) graphs keep the full topology.
		if (executable ? !GetMeshPass(MeshPassType::Transparent).DrawList.empty() : true)
		{
			std::vector<RenderGraph::ResourceHandle> transparentReads = shadowOutputs;
			appendResources(transparentReads, preDepthOutputs);
			appendResources(transparentReads, sceneColorCurrent);
			if (m_FrameHasRefraction)
				appendResources(transparentReads, preConvolutionOutputs);
			std::vector<RenderGraph::ResourceHandle> transparentOutputs = addRenderPassResources("Transparent Forward", m_GeometryPassTransparent);
			addPass("Transparent Forward", transparentReads, transparentOutputs, RenderGraph::PassFlags::Graphics, makeExecute(&SceneRenderer::TransparentForwardPass),
				{
					{ visibleObjectIndexes, AccessKind::StorageRead },
					{ indirectArgs, AccessKind::IndirectArgs },
					{ pointLightGrid, AccessKind::StorageRead },
					{ spotLightGrid, AccessKind::StorageRead },
					{ pointLightIndexList, AccessKind::StorageRead },
					{ spotLightIndexList, AccessKind::StorageRead },
				});
			sceneColorCurrent = transparentOutputs;
		}

		// Particles draw over the transparent meshes, in scene color, and read PreDepth for the depth test and the soft edge.
		// With the path tracer on they are added after it, since it replaces scene color.
		const bool pathTraced = m_Options.EnablePathTracer && RHIDevice::SupportsRayQuery();
		const auto addParticles = [&]()
		{
			if (!m_ParticlePasses[0] || (executable && m_ParticleDraws.empty()))
				return;
			std::vector<RenderGraph::ResourceHandle> particleReads;
			appendResources(particleReads, preDepthOutputs);
			appendResources(particleReads, sceneColorCurrent);
			std::vector<RenderGraph::ResourceHandle> particleOutputs = addRenderPassResources("Particles", m_ParticlePasses[0]);
			addPass("Particles", particleReads, particleOutputs, RenderGraph::PassFlags::Graphics, makeExecute(&SceneRenderer::ParticlesPass));
			sceneColorCurrent = particleOutputs;
		};
		if (!pathTraced)
			addParticles();

		// Ray-traced reflections: smooth surfaces add the reflected ray-traced scene to scene colour (after the GI, before the path tracer).
		if (m_Options.EnableRTReflections && RHIDevice::SupportsRayQuery())
			addPass("RTReflections", sceneColorCurrent, sceneColorCurrent, static_cast<RenderGraph::PassFlags>(static_cast<uint32_t>(RenderGraph::PassFlags::Compute) | static_cast<uint32_t>(RenderGraph::PassFlags::UntrackedResources) | static_cast<uint32_t>(RenderGraph::PassFlags::NeverCull)), makeExecute(&SceneRenderer::RTReflectionsPass));

		const auto& heightFog = frame.PostProcess.HeightFog;
		if (!VolumetricFogActive() && heightFog.Enabled && heightFog.Density > 0.0f && heightFog.MaxDistance > std::max(heightFog.StartDistance, 0.0f))
		{
			auto reads = sceneColorCurrent;
			appendResources(reads, preDepthOutputs);
			addPass("Height Fog", reads, sceneColorCurrent, static_cast<RenderGraph::PassFlags>(
				static_cast<uint32_t>(RenderGraph::PassFlags::Compute) | static_cast<uint32_t>(RenderGraph::PassFlags::UntrackedResources)
				| static_cast<uint32_t>(RenderGraph::PassFlags::NeverCull)), makeExecute(&SceneRenderer::HeightFogPass));
		}

		// Opt-in path tracer (RayTracing/PathTracePass.cpp): replaces the raster result in scene colour, before
		// the wireframe overlays and post-processing. Absent from the graph (zero cost) while off.
		if (pathTraced)
			addPass("Path Trace", sceneColorCurrent, sceneColorCurrent, static_cast<RenderGraph::PassFlags>(static_cast<uint32_t>(RenderGraph::PassFlags::Compute) | static_cast<uint32_t>(RenderGraph::PassFlags::UntrackedResources) | static_cast<uint32_t>(RenderGraph::PassFlags::NeverCull)), makeExecute(&SceneRenderer::PathTracePass));
		if (pathTraced)
			addParticles();

		// Realtime GI: the probe volume update, read by the G-buffer pass (a frame late is fine: the probes blend over time).
		if (m_Options.EnableRealtimeGI && RHIDevice::SupportsRayQuery())
			addPass("GI Probes", sceneColorCurrent, {}, static_cast<RenderGraph::PassFlags>(static_cast<uint32_t>(RenderGraph::PassFlags::Compute) | static_cast<uint32_t>(RenderGraph::PassFlags::UntrackedResources) | static_cast<uint32_t>(RenderGraph::PassFlags::NeverCull)),
				makeExecute(&SceneRenderer::RealtimeGIPass), { { giProbes, AccessKind::StorageReadWrite } });

		// Lightmap bake (editor action): runs only while one is in progress, after the raster frame it samples the scene from.
		if (IsLightmapBaking())
			addPass("Lightmap Bake", sceneColorCurrent, {}, static_cast<RenderGraph::PassFlags>(static_cast<uint32_t>(RenderGraph::PassFlags::Compute) | static_cast<uint32_t>(RenderGraph::PassFlags::UntrackedResources) | static_cast<uint32_t>(RenderGraph::PassFlags::NeverCull)), makeExecute(&SceneRenderer::LightmapBakePass));

		const bool wireframeActive = executable
			? ((m_Options.ShowSelectedInWireframe && !GetMeshPass(MeshPassType::Wireframe).DrawList.empty())
				|| ((m_Options.ShowPhysicsColliders || m_Options.ShowDebugCategories) && !GetMeshPass(MeshPassType::PhysicsCollider).DrawList.empty()))
			: true;
		if (m_GeometryWireframePass && wireframeActive)
		{
			std::vector<RenderGraph::ResourceHandle> wireframeReads = sceneColorCurrent;
			wireframeReads.insert(wireframeReads.end(), preDepthOutputs.begin(), preDepthOutputs.end());
			std::vector<RenderGraph::ResourceHandle> wireframeOutputs = addRenderPassResources("Geometry Wireframe", m_GeometryWireframePass);
			addPass("Geometry Wireframe", wireframeReads, wireframeOutputs, RenderGraph::PassFlags::Graphics, makeExecute(&SceneRenderer::GeometryWireframePass));
			sceneColorCurrent = wireframeOutputs;
		}

		std::vector<RenderGraph::ResourceHandle> jumpFloodAOutputs;
		std::vector<RenderGraph::ResourceHandle> jumpFloodBOutputs;
		const bool jumpFloodActive = m_Options.EnableJumpFlood && m_JumpFloodInitPass && (executable ? !GetMeshPass(MeshPassType::SelectedMask).DrawList.empty() : true);
		if (jumpFloodActive)
		{
			// The init target is scratch the pass writes and reads back itself, so it is not a
			// graph output (declaring it made it a dead write). A/B feed JumpFlood Composite.
			jumpFloodAOutputs = addRenderPassResources("JumpFlood A", m_JumpFloodPasses[0]);
			jumpFloodBOutputs = addRenderPassResources("JumpFlood B", m_JumpFloodPasses[1]);

			std::vector<RenderGraph::ResourceHandle> jumpFloodWrites = jumpFloodAOutputs;
			appendResources(jumpFloodWrites, jumpFloodBOutputs);
			addPass("JumpFlood", selectedOutputs, jumpFloodWrites, RenderGraph::PassFlags::Graphics, makeExecute(&SceneRenderer::JumpFloodPass));
		}

		const PostProcessSettings& postProcessSettings = frame.PostProcess;

		// Histogram auto-exposure reads the final scene color and writes the exposure state buffer,
		// which Composite reads.
		const RenderGraph::ResourceHandle exposureState = addBuffer("Exposure State", m_SBSExposureState);
		if (postProcessSettings.ExposureControl == ExposureMode::Automatic)
		{
			addPass("Auto Exposure", sceneColorCurrent, {}, RenderGraph::PassFlags::Compute, makeExecute(&SceneRenderer::AutoExposurePass),
				{
					{ addBuffer("Luminance Histogram", m_SBSLuminanceHistogram), AccessKind::StorageReadWrite },
					{ exposureState, AccessKind::StorageReadWrite },
				});
		}

		std::vector<RenderGraph::ResourceHandle> bloomOutputs;
		if (postProcessSettings.BloomEnabled)
		{
			if (m_BloomTexture)
				bloomOutputs.push_back(addTexture(captureNames ? "Bloom" : std::string{}, m_BloomTexture->GetImage()));
			addPass("Bloom", sceneColorCurrent, bloomOutputs, RenderGraph::PassFlags::Compute, makeExecute(&SceneRenderer::BloomCompute));
		}

		std::vector<RenderGraph::ResourceHandle> compositeReads = sceneColorCurrent;
		appendResources(compositeReads, geometryOutputs);
		appendResources(compositeReads, ssrOutputs);
		appendResources(compositeReads, bloomOutputs);
		appendResources(compositeReads, preDepthOutputs);
		std::vector<RenderGraph::ResourceHandle> compositeOutputs = addFramebufferResources("Composite", m_CompositingFramebuffer);
		addPass("Composite", compositeReads, addRenderPassResources("Composite Color", m_CompositePass), RenderGraph::PassFlags::Graphics, makeExecute(&SceneRenderer::CompositePass),
			{ { exposureState, AccessKind::StorageRead } });

		if (visibilityMSAA)
		{
			const auto color = addTexture("Composite Color", m_CompositePass->GetOutput(0));
			const auto depth = addTexture("PreDepth", m_PreDepthPass->GetDepthOutput());
			const auto resolved = addTexture("Visibility Output", m_VisibilityOutput);
			addPass("Visibility Resolve", { color, depth, visibilityDepth }, { resolved }, RenderGraph::PassFlags::Compute,
				makeExecute(&SceneRenderer::VisibilityResolve));
			addPass("Visibility Copy", {}, {}, RenderGraph::PassFlags::Transfer, makeExecute(&SceneRenderer::VisibilityCopy),
				{ { resolved, AccessKind::CopySource }, { color, AccessKind::CopyDest } });
		}

		// SMAA follows the composite and visibility resolve before DOF: morphological AA keys off
		// perceived edges so it needs post-tonemap colour, and depth of field should blur an
		// already-antialiased image rather than SMAA chewing on a blurred one. The three
		// compute dispatches copy their result back over the composite output, which the
		// graph sees as a side effect on compositeOutputs.
		if (IsSMAAReady())
		{
			constexpr auto smaaFlags = static_cast<RenderGraph::PassFlags>(
				static_cast<uint32_t>(RenderGraph::PassFlags::Compute) | static_cast<uint32_t>(RenderGraph::PassFlags::SideEffect));
			addPass("SMAA", compositeOutputs, compositeOutputs, smaaFlags, makeExecute(&SceneRenderer::SMAAPass));
		}

		const bool compositeDOFIntoFinalTarget = CanCompositeDOFIntoFinalTarget();
		std::vector<RenderGraph::ResourceHandle> dofOutputs = postProcessSettings.DOFEnabled
			? addRenderPassResources("DOF", m_DOFPass)
			: std::vector<RenderGraph::ResourceHandle>{};
		if (compositeDOFIntoFinalTarget)
		{
			std::vector<RenderGraph::ResourceHandle> dofWrites = dofOutputs;
			appendResources(dofWrites, compositeOutputs);
			addPass("DOF", compositeOutputs, dofWrites, RenderGraph::PassFlags::Graphics, makeExecute(&SceneRenderer::DOFPass));
		}

		if (executable && m_WorldOverlayRenderCallback)
		{
			addPass("WorldOverlay2D", compositeOutputs, compositeOutputs, RenderGraph::PassFlags::Graphics,
				[this]()
				{
					m_CommandBuffer->End();
					m_CommandBuffer->Submit();

					ScopedCPUProfile cpuProfile(*this, "WorldOverlay2D");
					m_WorldOverlayRenderCallback();
					m_WorldOverlayRenderCallback = nullptr;

					m_CommandBuffer->Begin(/*continueFrame*/ true);
				});
		}

		if (jumpFloodActive)
		{
			std::vector<RenderGraph::ResourceHandle> jumpFloodCompositeReads = compositeOutputs;
			appendResources(jumpFloodCompositeReads, jumpFloodAOutputs);
			appendResources(jumpFloodCompositeReads, jumpFloodBOutputs);
			addPass("JumpFlood Composite", jumpFloodCompositeReads, addRenderPassResources("JumpFlood Composite", m_JumpFloodCompositePass), RenderGraph::PassFlags::Graphics, makeExecute(&SceneRenderer::JumpFloodCompositePass));
		}

		if (m_Options.ShowGrid)
			addPass("Grid", compositeOutputs, addRenderPassResources("Grid", m_GridRenderPass), RenderGraph::PassFlags::Graphics, makeExecute(&SceneRenderer::GridPass));

		if (executable && m_DebugRenderer && !m_DebugRenderer->GetRenderQueue().empty())
		{
			addPass("Renderer2D Overlay", compositeOutputs, compositeOutputs, RenderGraph::PassFlags::Graphics,
				[this]()
				{
					ScopedCPUProfile cpuProfile(*this, "Renderer2D");

					const auto& sceneCamera = m_SceneData.SceneCamera;
					const glm::mat4 viewProj = sceneCamera.Camera.GetProjectionMatrix() * sceneCamera.ViewMatrix;

					Ref<Renderer2D> overlayRenderer = m_Renderer2DScreenSpace ? m_Renderer2DScreenSpace : m_Renderer2D;
					overlayRenderer->SetTargetFramebuffer(m_CompositingFramebuffer);
					overlayRenderer->ResetStats();
					overlayRenderer->BeginScene(viewProj, sceneCamera.ViewMatrix);

					for (auto& fn : m_DebugRenderer->GetRenderQueue())
						fn(overlayRenderer);
					m_DebugRenderer->ClearRenderQueue();

					overlayRenderer->EndScene();
				});
		}

		if (postProcessSettings.DOFEnabled && !compositeDOFIntoFinalTarget)
			addPass("DOF", compositeOutputs, dofOutputs, RenderGraph::PassFlags::Graphics, makeExecute(&SceneRenderer::DOFPass));

	}

	SceneRenderer::RenderGraphDebugSnapshot SceneRenderer::GetRenderGraphDebugSnapshot()
	{
		BuildRenderGraph();

		RenderGraphDebugSnapshot snapshot;
		const auto compileResult = m_RenderGraph.Compile();
		const auto& textures = m_RenderGraph.GetTextures();
		const auto& passes = m_RenderGraph.GetPasses();
		snapshot.ErrorCount = compileResult.ErrorCount;
		snapshot.WarningCount = compileResult.WarningCount;
		snapshot.InfoCount = compileResult.InfoCount;
		snapshot.ExecutedPassCount = static_cast<uint32_t>(compileResult.ExecutionOrder.size());
		snapshot.CulledPassCount = static_cast<uint32_t>(compileResult.CulledPasses.size());

		auto findProfile = [&](const std::string& passName) -> const PassProfile*
			{
				auto remapProfileName = [](const std::string& name) -> const char*
					{
						if (name == "Directional Shadow Maps") return "ShadowMapPass";
						if (name == "Spot Shadow Maps") return "SpotShadowMapPass";
						if (name == "PreDepth") return "PreDepthPass";
						if (name == "Visibility Depth") return "VisibilityDepth";
						if (name == "Visibility Resolve") return "VisibilityResolve";
						if (name == "Visibility Copy") return "VisibilityCopy";
						if (name == "Mesh Culling") return "MeshCullingPass";
						if (name == "Skybox") return "SkyboxPass";
						if (name == "Selected Geometry") return "SelectedGeometryPass";
						if (name == "GBuffer") return "GBufferPass";
						if (name == "Deferred Lighting") return "DeferredLightingPass";
						if (name == "Area Lights") return "AreaLightPass";
						if (name == "Transparent Forward") return "TransparentForwardPass";
						if (name == "Geometry Wireframe") return "GeometryWireframePass";
						if (name == "GBuffer Debug") return "GBufferDebugPass";
						if (name == "GTAO Denoise") return "GTAO-Denoise";
						if (name == "AO Composite") return "AOComposite";
						if (name == "AO Debug") return "AODebug";
						if (name == "Pre-Convolution") return "PreConvolution";
						if (name == "SSR Composite") return "SSRComposite";
						if (name == "RTReflections") return "RTReflectionsPass";
						if (name == "JumpFlood Composite") return "JumpFloodComposite";
						if (name == "Bloom") return "BloomCompute";
						if (name == "Composite") return "CompositePass";
						if (name == "Grid") return "GridPass";
						if (name == "Cluster Build") return "ClusterBuildPass";
						if (name == "Cluster Light Culling") return "ClusterLightCullingPass";
						return name.c_str();
					};

				const char* profileName = remapProfileName(passName);
				for (const PassProfile& profile : m_Statistics.PassProfiles)
				{
					if (profile.Name && std::strcmp(profile.Name, profileName) == 0)
						return &profile;
				}
				return nullptr;
			};

		snapshot.Textures.reserve(textures.size());
		for (uint32_t resource = 0; resource < textures.size(); resource++)
		{
			const RenderGraph::TextureDesc& texture = textures[resource];
			RenderGraphTextureDebugInfo& textureInfo = snapshot.Textures.emplace_back();
			textureInfo.Resource = resource;
			textureInfo.Name = texture.Name;
			textureInfo.Format = texture.Format;
			textureInfo.Usage = texture.Usage;
			textureInfo.Dimension = texture.Dimension;
			textureInfo.Width = texture.Width;
			textureInfo.Height = texture.Height;
			textureInfo.Mips = texture.Mips;
			textureInfo.Layers = texture.Layers;
			textureInfo.Samples = texture.Samples;
			textureInfo.EstimatedBytes = Utils::GetImageMemorySize(texture.Format, texture.Width, texture.Height, texture.Mips, texture.Layers, texture.Samples);
			textureInfo.Transient = texture.Transient;
			textureInfo.AllowAlias = texture.AllowAlias;

			if (resource < compileResult.Lifetimes.size())
			{
				const RenderGraph::ResourceLifetime& lifetime = compileResult.Lifetimes[resource];
				textureInfo.FirstPass = lifetime.FirstPass;
				textureInfo.LastPass = lifetime.LastPass;
				textureInfo.AliasGroup = lifetime.AliasIndex;
			}

			if (resource < compileResult.ResourceFirstWriter.size())
				textureInfo.FirstWriter = compileResult.ResourceFirstWriter[resource];
			if (resource < compileResult.ResourceLastReader.size())
				textureInfo.LastReader = compileResult.ResourceLastReader[resource];
			if (resource < compileResult.ResourceConsumers.size())
				textureInfo.Consumers = compileResult.ResourceConsumers[resource];

			if (texture.Image)
			{
				textureInfo.AliasedNow = texture.Image->IsTransientAlias();
				textureInfo.RestingState = texture.Image->GetImageInfo().Tracked.RestingState;
			}
		}

		const auto& buffers = m_RenderGraph.GetBuffers();
		snapshot.Buffers.reserve(buffers.size());
		for (uint32_t index = 0; index < buffers.size(); index++)
		{
			const RenderGraph::ResourceHandle resource = RenderGraph::BufferHandleBit | index;
			const uint32_t slot = m_RenderGraph.GetResourceSlot(resource);
			RenderGraphBufferDebugInfo& bufferInfo = snapshot.Buffers.emplace_back();
			bufferInfo.Resource = resource;
			bufferInfo.Name = buffers[index].Name;
			if (slot < compileResult.Lifetimes.size())
			{
				bufferInfo.FirstPass = compileResult.Lifetimes[slot].FirstPass;
				bufferInfo.LastPass = compileResult.Lifetimes[slot].LastPass;
			}
			if (slot < compileResult.ResourceFirstWriter.size())
				bufferInfo.FirstWriter = compileResult.ResourceFirstWriter[slot];
			if (slot < compileResult.ResourceLastReader.size())
				bufferInfo.LastReader = compileResult.ResourceLastReader[slot];
		}

		for (const RenderGraph::ResourceLifetime& lifetime : compileResult.Lifetimes)
		{
			if (lifetime.FirstPass == UINT32_MAX || lifetime.Resource >= textures.size())
				continue;

			const RenderGraph::TextureDesc& texture = textures[lifetime.Resource];
			if (!texture.Transient || !texture.AllowAlias)
				continue;

			snapshot.TransientBytes += Utils::GetImageMemorySize(texture.Format, texture.Width, texture.Height, texture.Mips, texture.Layers, texture.Samples);
		}

		snapshot.AliasGroups.reserve(compileResult.AliasGroups.size());
		for (const RenderGraph::AliasGroupSummary& aliasGroup : compileResult.AliasGroups)
		{
			RenderGraphAliasGroupDebugInfo& aliasInfo = snapshot.AliasGroups.emplace_back();
			aliasInfo.AliasGroup = aliasGroup.AliasIndex;
			aliasInfo.Compatible = aliasGroup.Compatible;

			for (RenderGraph::ResourceHandle resource : aliasGroup.Resources)
			{
				if (resource >= textures.size())
					continue;

				aliasInfo.Resources.push_back(resource);
				const RenderGraph::TextureDesc& texture = textures[resource];
				const uint64_t size = Utils::GetImageMemorySize(texture.Format, texture.Width, texture.Height, texture.Mips, texture.Layers, texture.Samples);
				aliasInfo.EstimatedBytes += size;
				aliasInfo.BackingBytes = std::max(aliasInfo.BackingBytes, size);
			}

			aliasInfo.SavedBytes = aliasInfo.EstimatedBytes > aliasInfo.BackingBytes ? aliasInfo.EstimatedBytes - aliasInfo.BackingBytes : 0;
			snapshot.AliasedBytes += aliasInfo.BackingBytes;
			snapshot.SavedBytes += aliasInfo.SavedBytes;
		}

		auto containsResource = [](const std::vector<RenderGraph::ResourceHandle>& resources, RenderGraph::ResourceHandle resource)
			{
				return std::find(resources.begin(), resources.end(), resource) != resources.end();
			};

		auto accessState = [&](const RenderGraph::PassDesc& pass, RenderGraph::ResourceHandle resource, bool asInput)
			{
				const bool read = containsResource(pass.Reads, resource);
				const bool write = containsResource(pass.Writes, resource);
				if (read && write)
					return std::string("ReadWrite");
				return std::string(asInput ? "Read" : "Write");
			};

		std::vector<bool> culledPasses(passes.size(), false);
		for (uint32_t passIndex : compileResult.CulledPasses)
		{
			if (passIndex < culledPasses.size())
				culledPasses[passIndex] = true;
		}

		snapshot.Passes.reserve(passes.size());
		for (uint32_t passIndex = 0; passIndex < passes.size(); passIndex++)
		{
			const RenderGraph::PassDesc& pass = passes[passIndex];
			RenderGraphPassDebugInfo& passInfo = snapshot.Passes.emplace_back();
			passInfo.Index = passIndex;
			passInfo.Name = pass.Name;
			passInfo.Flags = static_cast<uint32_t>(pass.Flags);
			passInfo.Executable = static_cast<bool>(pass.Execute);
			passInfo.Culled = culledPasses[passIndex];
			if (const PassProfile* profile = findProfile(pass.Name))
			{
				passInfo.CPUTime = profile->CPUTime;
				passInfo.GPUTime = profile->GPUTime;
			}

			for (RenderGraph::ResourceHandle resource : pass.Reads)
			{
				passInfo.Inputs.push_back({ resource, accessState(pass, resource, true) });
			}

			for (RenderGraph::ResourceHandle resource : pass.Writes)
			{
				passInfo.Outputs.push_back({ resource, accessState(pass, resource, false) });
			}
		}

		snapshot.Diagnostics.reserve(compileResult.Diagnostics.size());
		for (uint32_t diagnosticIndex = 0; diagnosticIndex < compileResult.Diagnostics.size(); diagnosticIndex++)
		{
			const RenderGraph::Diagnostic& diagnostic = compileResult.Diagnostics[diagnosticIndex];
			RenderGraphDiagnosticDebugInfo& debugDiagnostic = snapshot.Diagnostics.emplace_back();
			debugDiagnostic.Severity = diagnostic.Severity;
			debugDiagnostic.Code = diagnostic.Code;
			debugDiagnostic.PassIndex = diagnostic.PassIndex;
			debugDiagnostic.PassName = diagnostic.PassName;
			debugDiagnostic.Resource = diagnostic.Resource;
			debugDiagnostic.ResourceName = diagnostic.ResourceName;
			debugDiagnostic.Message = diagnostic.Message;

			if (diagnostic.PassIndex < snapshot.Passes.size())
				snapshot.Passes[diagnostic.PassIndex].Diagnostics.push_back(diagnosticIndex);

			if (diagnostic.Resource < snapshot.Textures.size())
			{
				RenderGraphTextureDebugInfo& textureInfo = snapshot.Textures[diagnostic.Resource];
				textureInfo.DiagnosticCount++;
				if (diagnostic.Severity == RenderGraph::DiagnosticSeverity::Error)
					textureInfo.ErrorCount++;
				else if (diagnostic.Severity == RenderGraph::DiagnosticSeverity::Warning)
					textureInfo.WarningCount++;
			}
		}

		// Found while executing (Debug, explicit barriers): a pass required a graph resource it did not
		// declare. Collected by the executable graph, which persists across frames.
		for (const RenderGraph::Diagnostic& diagnostic : m_RenderGraph.GetRuntimeDiagnostics())
		{
			const uint32_t diagnosticIndex = static_cast<uint32_t>(snapshot.Diagnostics.size());
			RenderGraphDiagnosticDebugInfo& debugDiagnostic = snapshot.Diagnostics.emplace_back();
			debugDiagnostic.Severity = diagnostic.Severity;
			debugDiagnostic.Code = diagnostic.Code;
			debugDiagnostic.PassIndex = diagnostic.PassIndex;
			debugDiagnostic.PassName = diagnostic.PassName;
			debugDiagnostic.Resource = diagnostic.Resource;
			debugDiagnostic.ResourceName = diagnostic.ResourceName;
			debugDiagnostic.Message = diagnostic.Message;
			snapshot.InfoCount++;

			// The executable graph's pass indices can differ from this snapshot graph's (conditional
			// passes), so match by name.
			auto pass = std::find_if(snapshot.Passes.begin(), snapshot.Passes.end(),
				[&](const RenderGraphPassDebugInfo& passInfo) { return passInfo.Name == diagnostic.PassName; });
			debugDiagnostic.PassIndex = pass != snapshot.Passes.end() ? pass->Index : UINT32_MAX;
			if (pass != snapshot.Passes.end())
				pass->Diagnostics.push_back(diagnosticIndex);
		}

		return snapshot;
	}

	void SceneRenderer::UpdateRenderGraphStatistics()
	{
		auto& memoryStats = m_Statistics.MemoryStats;
		memoryStats.RenderGraphTransientBytes = 0;
		memoryStats.RenderGraphAliasedBytes = 0;
		memoryStats.RenderGraphSavedBytes = 0;
		memoryStats.RenderGraphPassCount = 0;
		memoryStats.RenderGraphTransientCount = 0;
		memoryStats.RenderGraphAliasGroupCount = 0;

		// Reuse the executable graph already built and rendered this frame (this runs
		// from UpdateStatistics, after Build/Execute). Memory stats only read texture
		// descs and the alias plan — never names or execute callbacks — so a second
		// full BuildRenderGraph() here was pure per-frame waste.

		const auto lifetimes = m_RenderGraph.BuildAliasPlan();
		const auto& textures = m_RenderGraph.GetTextures();
		std::vector<uint64_t> aliasBytes;
		for (const RenderGraph::ResourceLifetime& lifetime : lifetimes)
		{
			if (lifetime.FirstPass == UINT32_MAX || lifetime.Resource >= textures.size())
				continue;

			const RenderGraph::TextureDesc& texture = textures[lifetime.Resource];
			if (!texture.Transient || !texture.AllowAlias)
				continue;

			const uint64_t size = Utils::GetImageMemorySize(texture.Format, texture.Width, texture.Height, texture.Mips, texture.Layers, texture.Samples);
			memoryStats.RenderGraphTransientBytes += size;
			memoryStats.RenderGraphTransientCount++;

			if (lifetime.AliasIndex != UINT32_MAX)
			{
				if (aliasBytes.size() <= lifetime.AliasIndex)
					aliasBytes.resize(lifetime.AliasIndex + 1);
				aliasBytes[lifetime.AliasIndex] = std::max(aliasBytes[lifetime.AliasIndex], size);
			}
		}

		for (uint64_t size : aliasBytes)
			memoryStats.RenderGraphAliasedBytes += size;

		memoryStats.RenderGraphSavedBytes = memoryStats.RenderGraphTransientBytes > memoryStats.RenderGraphAliasedBytes
			? memoryStats.RenderGraphTransientBytes - memoryStats.RenderGraphAliasedBytes
			: 0;
		memoryStats.RenderGraphPassCount = static_cast<uint32_t>(m_RenderGraph.GetPasses().size());
		memoryStats.RenderGraphAliasGroupCount = static_cast<uint32_t>(aliasBytes.size());
	}

	void SceneRenderer::ApplyRenderTargetAliasing()
	{
		if (m_RenderTargetAliasingApplied)
			ClearRenderTargetAliasing(true);

		BuildRenderGraph();

		const auto lifetimes = m_RenderGraph.BuildAliasPlan();
		const auto& textures = m_RenderGraph.GetTextures();

		std::unordered_map<uint32_t, std::vector<RenderGraph::ResourceLifetime>> aliasGroups;
		for (const RenderGraph::ResourceLifetime& lifetime : lifetimes)
		{
			if (lifetime.FirstPass == UINT32_MAX || lifetime.AliasIndex == UINT32_MAX || lifetime.Resource >= textures.size())
				continue;

			const RenderGraph::TextureDesc& texture = textures[lifetime.Resource];
			if (!texture.Image || !texture.Transient || !texture.AllowAlias)
				continue;

			aliasGroups[lifetime.AliasIndex].push_back(lifetime);
		}

		m_RenderGraphAliasedImages.clear();
		for (auto& [aliasIndex, group] : aliasGroups)
		{
			if (group.size() < 2)
				continue;

			std::sort(group.begin(), group.end(), [](const RenderGraph::ResourceLifetime& lhs, const RenderGraph::ResourceLifetime& rhs)
				{
					if (lhs.FirstPass != rhs.FirstPass)
						return lhs.FirstPass < rhs.FirstPass;
					return lhs.LastPass < rhs.LastPass;
				});

			Ref<Image2D> aliasSource = textures[group.front().Resource].Image;
			if (!aliasSource || aliasSource->IsTransientAlias())
				continue;

			for (size_t i = 1; i < group.size(); i++)
			{
				Ref<Image2D> image = textures[group[i].Resource].Image;
				if (!image || image == aliasSource)
					continue;

				image->SetTransientAliasSource(aliasSource);
				m_RenderGraphAliasedImages.push_back(image);
			}
		}

		m_RenderTargetAliasingApplied = !m_RenderGraphAliasedImages.empty();
		if (m_RenderTargetAliasingApplied)
		{
			RecreateRenderTargetFramebuffers();
			RefreshRenderTargetImageViews();
		}
	}

	void SceneRenderer::ClearRenderTargetAliasing(bool recreateResources)
	{
		if (m_RenderGraphAliasedImages.empty())
		{
			m_RenderTargetAliasingApplied = false;
			return;
		}

		for (Ref<Image2D>& image : m_RenderGraphAliasedImages)
		{
			if (!image)
				continue;

			image->ClearTransientAliasSource();
			// Always restore real storage: ApplyRenderTargetAliasing() excludes
			// invalid images from the rebuilt alias graph, so a dead image is never
			// re-aliased and never recovers — and it feeds a null texture handle
			// into DescriptorSetManager::Bake, silently no-oping its passes.
			image->RT_Invalidate();
		}

		m_RenderGraphAliasedImages.clear();
		m_RenderTargetAliasingApplied = false;

		if (recreateResources)
		{
			RecreateRenderTargetFramebuffers();
			RefreshRenderTargetImageViews();
		}
	}

	void SceneRenderer::RecreateRenderTargetFramebuffers()
	{
		std::unordered_set<const Framebuffer*> recreated;

		auto recreateFramebuffer = [&](Ref<Framebuffer> framebuffer)
			{
				if (!framebuffer || framebuffer->GetSpecification().SwapChainTarget)
					return;

				if (!recreated.insert(framebuffer.Raw()).second)
					return;

				framebuffer->Resize(m_ViewportWidth, m_ViewportHeight, true);
			};

		auto recreatePassFramebuffer = [&](Ref<RenderPass> pass)
			{
				if (pass)
					recreateFramebuffer(pass->GetTargetFramebuffer());
			};

		// Scene color first: the G-buffer borrows its image.
		recreateFramebuffer(m_SceneColorFramebuffer);
		recreateFramebuffer(m_GeometryPassFramebuffer);
		recreateFramebuffer(m_CompositingFramebuffer);

		recreatePassFramebuffer(m_PreDepthPass);
		recreatePassFramebuffer(m_GeometryPass);
		recreatePassFramebuffer(m_GeometryPassTransparent);
		recreatePassFramebuffer(m_DeferredLightingPass);
		recreatePassFramebuffer(m_AreaLightPass);
		for (const Ref<RenderPass>& particlePass : m_ParticlePasses)
			recreatePassFramebuffer(particlePass);
		recreatePassFramebuffer(m_OverlayParticlePass);
		recreatePassFramebuffer(m_ParticleMeshPass);
		recreatePassFramebuffer(m_GBufferDebugPass);
		recreatePassFramebuffer(m_SkyboxPass);
		recreatePassFramebuffer(m_SelectedGeometryPass);
		recreatePassFramebuffer(m_GeometryWireframePass);
		recreatePassFramebuffer(m_PhysicsColliderPass);
		recreatePassFramebuffer(m_DebugCategoryFillPass);
		recreatePassFramebuffer(m_AOCompositePass);
		recreatePassFramebuffer(m_AODebugPass);
		recreatePassFramebuffer(m_SSRCompositePass);
		recreatePassFramebuffer(m_JumpFloodInitPass);
		recreatePassFramebuffer(m_JumpFloodPasses[0]);
		recreatePassFramebuffer(m_JumpFloodPasses[1]);
		recreatePassFramebuffer(m_JumpFloodCompositePass);
		recreatePassFramebuffer(m_CompositePass);
		recreatePassFramebuffer(m_GridRenderPass);
		recreatePassFramebuffer(m_DOFPass);
	}

	void SceneRenderer::RefreshRenderTargetImageViews()
	{
		auto invalidateViews = [](std::vector<Ref<ImageView>>& imageViews)
			{
				for (Ref<ImageView>& imageView : imageViews)
				{
					if (imageView)
						imageView->Invalidate();
				}
			};

		invalidateViews(m_HierarchicalDepthTexture.ImageViews);
		invalidateViews(m_HierarchicalFarDepthTexture.ImageViews);
		invalidateViews(m_PreIntegrationVisibilityTexture.ImageViews);
		if (m_PreIntegrationVisibilityTexture.Texture)
			m_PreIntegrationVisibilityClear = Ref<StorageImageClear>::Create(m_PreIntegrationVisibilityTexture.Texture->GetImage(), 0);
		invalidateViews(m_PreConvolutedTexture.ImageViews);
	}

	bool SceneRenderer::IsRenderGraphAliasCandidate(const Ref<Image2D>& image)
	{
		if (!image || !image->IsValid())
			return false;

		const ImageSpecification& spec = image->GetSpecification();
		if (spec.Usage != ImageUsage::Attachment && spec.Usage != ImageUsage::Storage)
			return false;
		if (spec.Dimension != TextureDimension::Texture2D || spec.Layers != 1)
			return false;
		if (spec.Width == 0 || spec.Height == 0 || spec.Format == ImageFormat::None)
			return false;
		if (Utils::IsDepthFormat(spec.Format) || Utils::IsBlockCompressed(spec.Format))
			return false;

		auto isSameImage = [&](const Ref<Image2D>& other)
			{
				return other && other.Raw() == image.Raw();
			};

		// Shared by the visibility and SMAA resolves. It may be used after its graph copy.
		if (isSameImage(m_VisibilityOutput))
			return false;
		if (isSameImage(m_ShadowMapImage) || isSameImage(m_SpotShadowMapImage))
			return false;
		if (m_HierarchicalDepthTexture.Texture && isSameImage(m_HierarchicalDepthTexture.Texture->GetImage()))
			return false;
		if (m_HierarchicalFarDepthTexture.Texture && isSameImage(m_HierarchicalFarDepthTexture.Texture->GetImage()))
			return false;
		if (m_PreDepthPass && isSameImage(m_PreDepthPass->GetDepthOutput()))
			return false;
		if (m_DOFPass && isSameImage(m_DOFPass->GetOutput(0)))
			return false;

		auto isFramebufferImage = [&](const Ref<Framebuffer>& framebuffer)
			{
				if (!framebuffer)
					return false;

				for (uint32_t attachment = 0; attachment < framebuffer->GetColorAttachmentCount(); attachment++)
				{
					if (isSameImage(framebuffer->GetImage(attachment)))
						return true;
				}

				return framebuffer->HasDepthAttachment() && isSameImage(framebuffer->GetDepthImage());
			};

		if (isFramebufferImage(m_GeometryPassFramebuffer))
			return false;
		if (isFramebufferImage(m_SceneColorFramebuffer))
			return false;
		if (isFramebufferImage(m_CompositingFramebuffer))
			return false;

		return true;
	}

	Ref<RayTracingScene::InstanceSnapshot> SceneRenderer::GetRayTracingInstances()
	{
		if (m_RayTracingInstancesSubmitted)
			return m_FrameRayTracingInstances;
		m_RayTracingInstancesSubmitted = true;

		const RenderScene* scene = m_SubmittedRenderScene.Raw();
		const bool collectMeshEmitters = m_Options.EnablePathTracer && m_Options.PathTracerSampleEmissiveMeshes
			&& (m_Options.PathTracerMIS || m_Options.PathTracerReSTIRDI);
		RayTracingInstanceInputs inputs;
		inputs.CollectCutouts = m_Options.EnablePathTracer;
		inputs.CollectMeshEmitters = collectMeshEmitters;
		uint32_t sceneFrame = 0;
		if (scene)
		{
			const auto& materials = scene->GetMaterialScene();
			inputs.SceneGeneration = scene->GetGeneration();
			inputs.MaterialVersion = materials.GetVersion();
			inputs.MaterialAssetRevision = materials.GetAssetRevision();
			inputs.MaterialTableRevision = MaterialTable::GetGlobalRevision();
			inputs.AssetGeneration = AssetManager::GetDataGeneration();
			sceneFrame = scene->GetFrameIndex();
			const bool sameProxies = sceneFrame == m_RayTracingInstanceSceneFrame ||
				(sceneFrame > 0 && sceneFrame - 1 == m_RayTracingInstanceSceneFrame && scene->HasSameSyncOrder() &&
					scene->GetChangedPrimitives().empty() && scene->GetRemovedPrimitives().empty());
			if (m_FrameRayTracingInstances && !m_FrameRayTracingInstances->m_HasUntrackedMaterial &&
				inputs == m_RayTracingInstanceInputs && sameProxies && materials.AreAssetRowsCurrent() && !HasGrass())
			{
				m_RayTracingInstanceSceneFrame = sceneFrame;
				return m_FrameRayTracingInstances;
			}
		}

		m_FrameRayTracingInstances = nullptr;
		Ref<RayTracingScene::InstanceSnapshot> overflow;
		auto* storage = &overflow;
		for (auto& candidate : m_RayTracingInstancePool)
		{
			if (!candidate || candidate->GetRefCount() == 1)
			{
				storage = &candidate;
				break;
			}
		}
		if (!*storage)
			*storage = Ref<RayTracingScene::InstanceSnapshot>::Create();
		RayTracingScene::GatherInstances(scene, **storage, inputs.CollectCutouts, inputs.CollectMeshEmitters);
		if (scene)
		{
			// Generated-world grass, ferns and weeds are synced with RayTraced off. Put the small ones back.
			for (const StaticMeshRenderProxy* proxy : scene->GetStaticMeshProxies())
			{
				if (!proxy || !proxy->Visible || proxy->RayTraced || !proxy->MeshSource || !proxy->StaticMesh)
					continue;
				if (proxy->WorldBounds.Radius > 8.0f)
					continue;
				const AABB& bounds = proxy->MeshSource->GetBoundingBox();
				if (bounds.Max.y - bounds.Min.y < 0.08f)
					continue; // footprints and tyre marks lie on the ground
				for (uint32_t submeshIndex : proxy->StaticMesh->GetSubmeshes())
				{
					if (submeshIndex >= proxy->MeshSource->GetSubmeshes().size())
						continue;
					const Submesh& submesh = proxy->MeshSource->GetSubmeshes()[submeshIndex];
					if (submesh.IndexCount == 0 || submesh.VertexCount == 0)
						continue;
					RayTracingScene::InstanceInput& input = (*storage)->m_Instances.emplace_back();
					input.Source = proxy->MeshSource;
					input.Submesh = submeshIndex;
					input.ObjectToWorld = proxy->WorldTransform * submesh.Transform;
					input.Albedo = glm::vec3(0.18f, 0.28f, 0.08f);
					input.Roughness = 0.7f;
					if (const AssetHandle materialHandle = proxy->ResolveMaterialHandle(submesh.MaterialIndex))
					{
						if (Ref<MaterialAsset> material = AssetManager::GetAsset<MaterialAsset>(materialHandle))
						{
							input.Albedo = material->GetAlbedoColor();
							input.Roughness = material->GetRoughness();
							input.Metalness = material->GetMetalness();
						}
					}
					input.AlphaTested = inputs.CollectCutouts;
					if (inputs.CollectCutouts)
						(*storage)->m_PathTrace.HasCutouts = true;
				}
			}
		}
		if (HasGrass() && m_Grass)
		{
			m_Grass->PrepareRayTracing(m_SubmittedRenderScene->GetGrassFields().front(), m_SceneData.CameraPosition);
			m_Grass->AppendRayTracingInstances((*storage)->m_Instances, inputs.CollectCutouts);
			if (inputs.CollectCutouts)
				(*storage)->m_PathTrace.HasCutouts = true;
		}
		m_FrameRayTracingInstances = *storage;
		m_RayTracingInstanceInputs = inputs;
		m_RayTracingInstanceSceneFrame = sceneFrame;
		return m_FrameRayTracingInstances;
	}

	void SceneRenderer::BeginScene(const SceneRendererCamera& camera)
	{
		LUX_PROFILE_FUNCTION("SceneRenderer::BeginScene");
		LUX_CORE_ASSERT(m_Scene, "No scene attached to SceneRenderer");
		LUX_CORE_ASSERT(!m_Active, "BeginScene called twice without EndScene");
		m_Active = true;
		ResetProfilingData();
		m_FrameCullingStats = {};
		m_MeshDrawCommandCacheFrame++;
		m_ShadowMotionFrameIndex++;
		m_UseGPUCullGroups = CanUseGPUCullGroups();
		m_UseGPUSkinnedCulling = m_Options.EnableGPUAnimatedCulling && m_UseGPUCullGroups && m_SkinnedCullingPass;
		m_CullGroupsSubmitted = false;
		m_CullGroupsFrozen = false;
		m_ShadowCullDispatched = false;
		m_FrameHasRefraction = false;
		m_ShadowCascadeFrustumCount = 0;
		m_SpotShadowFrustumCount = 0;
		m_SubmittedRenderScene = nullptr;
		if (!m_RayTracingInstancesSubmitted)
			m_FrameRayTracingInstances = nullptr;
		m_RayTracingInstancesSubmitted = false;
		// Queued passes own their snapshots. Drop retired asset references while keeping the arrays' capacity.
		for (auto& snapshot : m_RayTracingInstancePool)
		{
			if (snapshot && snapshot->GetRefCount() == 1)
				snapshot->Clear();
		}
		m_ParticleDraws.clear();
		m_ParticlesNeedCutout = false;
		GrowParticleBuffers();
		m_ParticleRecordCursor = 0;
		m_ParticleSortedCursor = 0;
		m_ParticleSortedSystems = 0;
		m_ParticleInstances.clear();
		m_ParticleTextures.clear();
		m_ParticlesDropped = 0;

		if (m_ResourcesCreatedGPU)
			m_ResourcesCreated = true;

		m_UpscaledThisFrame = false;
		if (!m_ResourcesCreated)
			return; // GPU resources not yet available

		UpdateVisibilityMSAA();

		// Open the upload command buffer for uniform/storage buffer writes
		m_UploadCommandBuffer->Begin();

		m_SceneData.SceneCamera = camera;
		m_SceneData.CameraFrustum = Frustum::FromViewProjection(camera.Camera.GetProjectionMatrix() * camera.ViewMatrix);
		m_SceneData.CameraPosition = glm::vec3(glm::inverse(camera.ViewMatrix)[3]);
		RefreshFrameEnvironment();

		// ── Handle viewport resize ────────────────────────────────────────────
		if (m_NeedsResize)
		{
			m_NeedsResize = false;
			m_ScreenSpaceProjectionMatrix = glm::ortho(0.0f, (float)m_ViewportWidth, 0.0f, (float)m_ViewportHeight);
			ClearRenderTargetAliasing(false);

			m_PreDepthPass->GetTargetFramebuffer()->Resize(m_ViewportWidth, m_ViewportHeight);
			if (m_VisibilityDepthPass)
			{
				m_VisibilityDepthPass->GetTargetFramebuffer()->Resize(m_ViewportWidth, m_ViewportHeight);
				if (m_VisibilityOutput != m_SMAAOutputImage)
					m_VisibilityOutput->Resize(m_ViewportWidth, m_ViewportHeight);
			}
			m_SceneColorFramebuffer->Resize(m_ViewportWidth, m_ViewportHeight); // before the G-buffer, which borrows its image
			m_GeometryPassFramebuffer->Resize(m_ViewportWidth, m_ViewportHeight);
			m_GeometryPass->GetTargetFramebuffer()->Resize(m_ViewportWidth, m_ViewportHeight);
			m_GeometryPassTransparent->GetTargetFramebuffer()->Resize(m_ViewportWidth, m_ViewportHeight);
			m_DeferredLightingPass->GetTargetFramebuffer()->Resize(m_ViewportWidth, m_ViewportHeight);
			m_AreaLightPass->GetTargetFramebuffer()->Resize(m_ViewportWidth, m_ViewportHeight);
			for (const Ref<RenderPass>& particlePass : m_ParticlePasses)
				if (particlePass)
					particlePass->GetTargetFramebuffer()->Resize(m_ViewportWidth, m_ViewportHeight);
			// Editor-only passes may not exist (EnableEditorRenderTargets=false).
			if (m_GBufferDebugPass)
				m_GBufferDebugPass->GetTargetFramebuffer()->Resize(m_ViewportWidth, m_ViewportHeight);
			m_SkyboxPass->GetTargetFramebuffer()->Resize(m_ViewportWidth, m_ViewportHeight);
			if (m_SelectedGeometryPass)
				m_SelectedGeometryPass->GetTargetFramebuffer()->Resize(m_ViewportWidth, m_ViewportHeight);
			if (m_GeometryWireframePass)
				m_GeometryWireframePass->GetTargetFramebuffer()->Resize(m_ViewportWidth, m_ViewportHeight);
			if (m_PhysicsColliderPass)
				m_PhysicsColliderPass->GetTargetFramebuffer()->Resize(m_ViewportWidth, m_ViewportHeight);
			if (m_DebugCategoryFillPass)
				m_DebugCategoryFillPass->GetTargetFramebuffer()->Resize(m_ViewportWidth, m_ViewportHeight);
			m_CompositingFramebuffer->Resize(m_ViewportWidth, m_ViewportHeight);
			if (m_ParticleMeshPass)
				m_ParticleMeshPass->GetTargetFramebuffer()->Resize(m_ViewportWidth, m_ViewportHeight);
			if (m_Grass)
				m_Grass->Resize(m_ViewportWidth, m_ViewportHeight);
			if (m_OverlayParticlePass)
				m_OverlayParticlePass->GetTargetFramebuffer()->Resize(m_ViewportWidth, m_ViewportHeight);
			m_CompositePass->GetTargetFramebuffer()->Resize(m_ViewportWidth, m_ViewportHeight);
			m_GridRenderPass->GetTargetFramebuffer()->Resize(m_ViewportWidth, m_ViewportHeight);
			ResizeScreenSpaceEffectResources();
			ApplyRenderTargetAliasing();
			m_ShadowCascadeCacheValid = false;
			InvalidateStaticShadowCascades();
			m_DirectionalShadowMapNeedsRender = true;
		}

		// ── Self-heal framebuffers with stale attachment handles ─────────────
		// Shared images (FramebufferSpecification::ExistingImages) are recreated
		// in place on resize/aliasing changes; a framebuffer wrapping one keeps
		// its old baked handle and silently renders into the orphaned texture
		// (e.g. runtime-fullscreen startup: deferred lighting writes into a dead
		// SceneColor → black geometry under a bright sky). Cheap pointer compares
		// per frame; re-invalidation only fires when actually stale. Owners come
		// first: repairing one recreates its images, and the wrappers checked
		// afterwards pick the new handles up in the same sweep.
		{
			// By value: Ref<> propagates constness to the pointee, and both
			// Invalidate() and GetTargetFramebuffer() are non-const.
			auto repairIfStale = [](Ref<Framebuffer> framebuffer, const char* name)
			{
				if (framebuffer && framebuffer->HasStaleAttachments())
				{
					LUX_CORE_WARN_TAG("Renderer", "Framebuffer '{}' had stale attachment handles - re-invalidating", name);
					framebuffer->Invalidate();
				}
			};
			auto repairPassIfStale = [&repairIfStale](auto pass, const char* name)
			{
				if (pass)
					repairIfStale(pass->GetTargetFramebuffer(), name);
			};

			repairPassIfStale(m_PreDepthPass, "PreDepth");
			repairPassIfStale(m_VisibilityDepthPass, "VisibilityMSAA");
			repairIfStale(m_SceneColorFramebuffer, "SceneColor");
			repairIfStale(m_GeometryPassFramebuffer, "GBuffer (owner)"); // borrows the scene color image
			repairIfStale(m_CompositingFramebuffer, "Compositing");
			repairPassIfStale(m_GeometryPass, "GBuffer");
			repairPassIfStale(m_GeometryPassTransparent, "TransparentForward");
			repairPassIfStale(m_DeferredLightingPass, "DeferredLighting");
			repairPassIfStale(m_AreaLightPass, "AreaLights");
			for (const Ref<RenderPass>& particlePass : m_ParticlePasses)
				repairPassIfStale(particlePass, "Particles");
			repairPassIfStale(m_OverlayParticlePass, "Particles-2D");
			repairPassIfStale(m_ParticleMeshPass, "ParticleMeshes");
		for (auto& pass : m_ParticleShadowPasses)
			repairPassIfStale(pass, "ParticleShadows");
		repairPassIfStale(m_ParticleSpotShadowPass, "ParticleSpotShadows");
			repairPassIfStale(m_AOCompositePass, "AO-Composite");
			repairPassIfStale(m_SSRCompositePass, "SSR-Composite");
			repairPassIfStale(m_SkyboxPass, "Skybox");
			repairPassIfStale(m_GBufferDebugPass, "GBufferDebug");
			repairPassIfStale(m_SelectedGeometryPass, "SelectedGeometry");
			repairPassIfStale(m_GeometryWireframePass, "GeometryWireframe");
			repairPassIfStale(m_PhysicsColliderPass, "PhysicsCollider");
			repairPassIfStale(m_CompositePass, "Composite");
			repairPassIfStale(m_GridRenderPass, "Grid");
			repairPassIfStale(m_JumpFloodCompositePass, "JumpFloodComposite");
		}


		// ── Camera uniform buffer ─────────────────────────────────────────────
		{
			const glm::mat4 unjitteredProj = camera.Camera.GetProjectionMatrix();
			const glm::mat4 unjitteredViewProj = unjitteredProj * camera.ViewMatrix;

			// No sub-pixel jitter: the only consumers were TAA and SMAA T2x, both removed.
			// The projection is rasterized exactly as authored, so jittered == unjittered.
			// UnjitteredViewProjectionMatrix and the zeroed Jitter fields stay in UBCamera
			// because that block is shared by nearly every shader.
			const glm::mat4 viewProj = unjitteredViewProj;
			const glm::mat4 viewInverse = glm::inverse(camera.ViewMatrix);
			const glm::mat4 projInverse = glm::inverse(unjitteredProj);

			m_CurrentViewProjection = unjitteredViewProj;
			m_CurrentJitter = glm::vec2(0.0f);

			m_CameraUB.ViewProjection = viewProj;
			m_CameraUB.InverseViewProjection = viewInverse * projInverse;
			m_CameraUB.Projection = unjitteredProj;
			m_CameraUB.InverseProjection = projInverse;
			m_CameraUB.View = camera.ViewMatrix;
			m_CameraUB.InverseView = viewInverse;
			m_CameraUB.UnjitteredViewProjection = unjitteredViewProj;
			// RTGI reprojects static receiver positions with the previous view-projection.
			m_CameraUB.PreviousViewProjection = m_PreviousViewProjection;
			// Permanently zero now that nothing jitters the projection.
			m_CameraUB.Jitter = glm::vec2(0.0f);
			m_CameraUB.PreviousJitter = glm::vec2(0.0f);

			const float* P = glm::value_ptr(camera.Camera.GetProjectionMatrix());
			const bool isOrthographic = m_CameraUB.Projection[3][3] == 1.0f;
			m_CameraUB.IsOrthographic = isOrthographic ? 1 : 0;
			m_CameraUB.CameraTanHalfFOV = { 1.0f / P[0],  1.0f / P[5] };
			// NDCToView maps a [0, 1] screen position (row 0 at the top) to view-space x right, y up:
			// XeGTAO's convention, shared by GTAO and SSR. Perspective scales the result by view depth.
			m_CameraUB.NDCToViewMul = { 2.0f / P[0], -2.0f / P[5] };

			if (isOrthographic)
			{
				// Orthographic depth is affine in view depth: depth = mul * deviceDepth + add. View x/y
				// do not scale with depth, so NDCToView maps a [0, 1] screen position straight to them.
				m_CameraUB.DepthUnpackConsts = { -1.0f / m_CameraUB.Projection[2][2], m_CameraUB.Projection[3][2] / m_CameraUB.Projection[2][2] };
				m_CameraUB.NDCToViewAdd = { -(1.0f + P[12]) / P[0], (1.0f - P[13]) / P[5] };
			}
			else
			{
				// Depth linearization for GTAO-style effects (kept for forward compat)
				float depthLinearizeMul = -m_CameraUB.Projection[3][2];
				float depthLinearizeAdd = m_CameraUB.Projection[2][2];
				if (depthLinearizeMul * depthLinearizeAdd < 0) depthLinearizeAdd = -depthLinearizeAdd;
				m_CameraUB.DepthUnpackConsts = { depthLinearizeMul, depthLinearizeAdd };
				m_CameraUB.NDCToViewAdd = { -1.0f / P[0], 1.0f / P[5] };
			}

			auto cameraData = m_CameraUB;
			Ref<SceneRenderer> instance = this;
			Renderer::Submit([instance, cameraData]() mutable {
				instance->m_UBSCamera->RT_Get()->RT_SetData(
					instance->m_UploadCommandBuffer, &cameraData, sizeof(UBCamera));
				});
		}

		// ── Screen uniform buffer ─────────────────────────────────────────────
		{
			const glm::vec2 fullResolution = {
				glm::max(1.0f, static_cast<float>(m_ViewportWidth)),
				glm::max(1.0f, static_cast<float>(m_ViewportHeight))
			};
			const glm::vec2 halfResolution = {
				static_cast<float>((glm::max(1u, m_ViewportWidth) + 1u) / 2u),
				static_cast<float>((glm::max(1u, m_ViewportHeight) + 1u) / 2u)
			};
			const glm::vec2 quarterResolution = {
				static_cast<float>((glm::max(1u, m_ViewportWidth) + 3u) / 4u),
				static_cast<float>((glm::max(1u, m_ViewportHeight) + 3u) / 4u)
			};

			m_ScreenDataUB.FullResolution = fullResolution;
			m_ScreenDataUB.InvFullResolution = 1.0f / fullResolution;
			m_ScreenDataUB.HalfResolution = halfResolution;
			m_ScreenDataUB.InvHalfResolution = 1.0f / halfResolution;
			m_ScreenDataUB.QuarterResolution = quarterResolution;
			m_ScreenDataUB.InvQuarterResolution = 1.0f / quarterResolution;

			auto screenData = m_ScreenDataUB;
			Ref<SceneRenderer> instance = this;
			Renderer::Submit([instance, screenData]() mutable {
				instance->m_UBSScreenData->RT_Get()->RT_SetData(
					instance->m_UploadCommandBuffer, &screenData, sizeof(UBScreenData));
				});
		}

		// ── Screen-space effect constants ────────────────────────────────────
		{
			const uint32_t gtaoResolutionScale = GetEffectResolutionDivisor(m_Options.GTAOResolutionScale);
			const glm::uvec2 gtaoExtent = GetScaledExtent({ glm::max(1u, m_ViewportWidth), glm::max(1u, m_ViewportHeight) }, m_Options.GTAOResolutionScale);
			const glm::vec2 gtaoPixelSize = 1.0f / glm::vec2(gtaoExtent);
			m_GTAODataCB.ResolutionScale = gtaoResolutionScale;
			m_GTAODataCB.NDCToViewMul_x_PixelSize = m_CameraUB.NDCToViewMul * gtaoPixelSize;
			m_GTAODataCB.HZBUVFactor = m_SSROptions.HZBUvFactor;
			// Fixed noise: with no temporal resolve, a per-frame index only makes the AO noise cycle with the
			// frame-in-flight slot (a visible 3-frame shimmer, and captures that depend on the frame's phase).
			m_GTAODataCB.NoiseIndex = 0;
			m_GTAODataCB.SliceCount = m_Options.GTAOSliceCount;
			m_GTAODataCB.StepsPerSlice = m_Options.GTAOStepsPerSlice;
			m_GTAODataCB.VisibilityBitmask = m_Options.GTAOVisibilityBitmask ? 1u : 0u;
			m_GTAODataCB.Thickness = std::clamp(m_Options.GTAOThickness, 0.01f, 10.0f);
			m_GTAODataCB.NoisePassCount = std::clamp(m_Options.GTAONoisePasses, 1u, 3u);

			m_Options.SSRResolutionScale = GetSSRQualityResolutionScale(m_Options.SSRQuality);
			m_SSROptions.ResolutionScale = GetEffectResolutionDivisor(m_Options.SSRResolutionScale);
			m_SSROptions.HalfRes = m_SSROptions.ResolutionScale > 1u;
		}

		// ── Scene (light) uniform buffer ──────────────────────────────────────
		{
			const auto& dirLight = m_SceneData.SceneLightEnvironment.DirectionalLights[0];
			m_SceneUB.Lights.Direction = dirLight.Direction;
			m_SceneUB.Lights.Radiance = dirLight.Radiance;
			m_SceneUB.Lights.Intensity = dirLight.Intensity;
			m_SceneUB.Lights.ShadowAmount = dirLight.ShadowAmount;
			m_SceneUB.CameraPosition = glm::vec3(glm::inverse(camera.ViewMatrix)[3]);
			m_SceneUB.EnvironmentMapIntensity = m_FrameEnvironment.EnvironmentIntensity;
			m_SceneUB.EnvironmentMapRotation = m_FrameEnvironment.EnvironmentRotation;
			m_SceneUB.FogMedium = glm::vec4(std::max(m_Options.PathTracerFogDensity, 0.0f), 0.0f,
				std::max(m_Options.PathTracerFogRadius, 0.0f), 0.0f);
			m_SceneUB.FogCenter = glm::vec4(m_Options.PathTracerFogCenter, 0.0f);

			auto sceneData = m_SceneUB;
			Ref<SceneRenderer> instance = this;
			Renderer::Submit([instance, sceneData]() mutable {
				instance->m_UBSScene->RT_Get()->RT_SetData(
					instance->m_UploadCommandBuffer, &sceneData, sizeof(UBScene));
				});
		}


		// ── Point lights (uploaded below, once the shadow atlas assigns their tiles) ──
		{
			const auto pointLights = LightsInRange(m_SceneData.SceneLightEnvironment.PointLights, m_SceneData.SceneLightEnvironment.PointLightDistances,
				m_SceneData.CameraPosition, &PointLight::Radius);
			m_PointLightsUB.Count = (uint32_t)glm::min((size_t)MaxPointLights, pointLights.size());
			if (m_PointLightsUB.Count > 0)
				std::memcpy(m_PointLightsUB.PointLights, pointLights.data(),
					sizeof(PointLight) * m_PointLightsUB.Count);
		}

		// ── Area lights: the nearest MaxAreaLights to the camera (uploaded below, once the shadow
		// atlas assigns their tiles) ──
		{
			const auto areaLights = LightsInRange(m_SceneData.SceneLightEnvironment.AreaLights, m_SceneData.SceneLightEnvironment.AreaLightDistances,
				m_SceneData.CameraPosition, &AreaLight::Range);
			const uint32_t maxAreaLights = LightEnvironment::MaxAreaLights;
			m_AreaLightCount = static_cast<uint32_t>(glm::min<size_t>(areaLights.size(), maxAreaLights));
			if (areaLights.size() > maxAreaLights)
			{
				if (!m_AreaLightCapWarned)
				{
					LUX_CORE_WARN_TAG("Renderer", "{} area lights in the scene; only the {} nearest the camera are drawn", areaLights.size(), maxAreaLights);
					m_AreaLightCapWarned = true;
				}

				std::vector<AreaLight> nearest = areaLights;
				const glm::vec3 cameraPosition = m_SceneData.CameraPosition;
				std::partial_sort(nearest.begin(), nearest.begin() + maxAreaLights, nearest.end(), [&cameraPosition](const AreaLight& lhs, const AreaLight& rhs)
					{
						const glm::vec3 lhsOffset = lhs.Position - cameraPosition;
						const glm::vec3 rhsOffset = rhs.Position - cameraPosition;
						return glm::dot(lhsOffset, lhsOffset) < glm::dot(rhsOffset, rhsOffset);
					});
				std::memcpy(m_AreaLightsUB.AreaLights, nearest.data(), sizeof(AreaLight) * m_AreaLightCount);
			}
			else if (m_AreaLightCount > 0)
			{
				std::memcpy(m_AreaLightsUB.AreaLights, areaLights.data(), sizeof(AreaLight) * m_AreaLightCount);
			}
			m_AreaLightsUB.Count = m_AreaLightCount;
		}

		// ── Spot lights uniform buffer + shadow data ─────────────────────────-
		{
			const auto spotLights = LightsInRange(m_SceneData.SceneLightEnvironment.SpotLights, m_SceneData.SceneLightEnvironment.SpotLightDistances,
				m_SceneData.CameraPosition, &SpotLight::Range);
			m_SpotLightsUB.Count = (uint32_t)glm::min((size_t)256, spotLights.size());
			m_SpotShadowCount = 0;

			if (m_SpotLightsUB.Count > 0)
				std::memcpy(m_SpotLightsUB.SpotLights, spotLights.data(),
					sizeof(SpotLight) * m_SpotLightsUB.Count);

			struct SpotShadowCandidate
			{
				uint32_t Index = 0;
				float Score = 0.0f;
				float ShadowDistance = 0.0f;
				uint32_t ResolutionTier = 0;
			};

			// Point lights share the atlas: six tiles each, one per cube face.
			struct PointShadowCandidate
			{
				uint32_t Index = 0;
				float Score = 0.0f;
			};

			std::vector<PointShadowCandidate> pointShadowCandidates;
			for (uint32_t i = 0; i < m_PointLightsUB.Count; i++)
			{
				PointLight& light = m_PointLightsUB.PointLights[i];
				light.ShadowIndex = 0;
				light.AtlasScale = 1.0f;
				if ((light.ShadowFlags & PointLightShadowCasts) == 0)
					continue;

				// A light whose whole lit sphere lies beyond the shadow distance casts nothing visible.
				const glm::vec3 toLight = light.Position - m_SceneUB.CameraPosition;
				const float distanceSquared = glm::dot(toLight, toLight);
				if (glm::sqrt(distanceSquared) - light.Radius > m_Options.MaxShadowDistance)
				{
					light.ShadowFlags = 0;
					continue;
				}

				const float luminance = glm::max(CalculateLightLuminance(light.Radiance), 0.001f);
				const float score = light.Intensity * luminance * light.Radius / glm::max(1.0f, distanceSquared);
				pointShadowCandidates.push_back({ i, score });
			}

			std::sort(pointShadowCandidates.begin(), pointShadowCandidates.end(), [](const PointShadowCandidate& a, const PointShadowCandidate& b)
			{
				if (a.Score == b.Score)
					return a.Index < b.Index;
				return a.Score > b.Score;
			});

			// Area lights take the tiles spot and point lights leave: a rect or disk one (two when
			// two-sided, the second mirrored to the back), a sphere or tube six cube faces like a point light.
			struct AreaShadowCandidate
			{
				uint32_t Index = 0;
				float Score = 0.0f;
				uint32_t Tiles = 1;
			};

			std::vector<AreaShadowCandidate> areaShadowCandidates;
			for (uint32_t i = 0; i < m_AreaLightCount; i++)
			{
				AreaLight& light = m_AreaLightsUB.AreaLights[i];
				light.ShadowIndex = 0;
				light.AtlasScale = 1.0f;
				light.ShadowEmitterDepth = 0.0f;
				if ((light.ShadowFlags & AreaLightShadowCasts) == 0)
				{
					light.ShadowFlags = 0;
					continue;
				}
				light.ShadowFlags |= AreaLightRTShadow;
				if ((light.ShadowFlags & AreaLightShadowSoft) != 0)
					light.ShadowFlags |= AreaLightRTShadowSoft;

				// A light whose whole lit sphere lies beyond the shadow distance casts nothing visible.
				const glm::vec3 toLight = light.Position - m_SceneUB.CameraPosition;
				const float distanceSquared = glm::dot(toLight, toLight);
				if (glm::sqrt(distanceSquared) - light.Range > m_Options.MaxShadowDistance)
				{
					light.ShadowFlags &= AreaLightRTShadow | AreaLightRTShadowSoft;
					continue;
				}

				const float luminance = glm::max(CalculateLightLuminance(light.Radiance), 0.001f);
				const float extent = glm::sqrt(glm::length(light.HalfRight) * glm::length(light.HalfUp));
				const float score = light.Intensity * luminance * extent * light.Range / glm::max(1.0f, distanceSquared);
				areaShadowCandidates.push_back({ i, score, GetAreaLightShadowTileCount(light) });
			}

			std::sort(areaShadowCandidates.begin(), areaShadowCandidates.end(), [](const AreaShadowCandidate& a, const AreaShadowCandidate& b)
			{
				if (a.Score == b.Score)
					return a.Index < b.Index;
				return a.Score > b.Score;
			});

			m_SpotShadowLightCount = 0;
			m_ShadowAtlasDebugInfo.Image = m_SpotShadowMapImage;
			m_ShadowAtlasDebugInfo.Tiles.clear();
			m_ShadowAtlasDebugInfo.SpotRequested = 0;
			m_ShadowAtlasDebugInfo.PointRequested = static_cast<uint32_t>(pointShadowCandidates.size());
			m_ShadowAtlasDebugInfo.AreaRequested = static_cast<uint32_t>(areaShadowCandidates.size());

			// Candidate scoring/sorting and atlas sizing only matter when shadowed lights
			// may exist; with none, skip straight to the (16-byte) UBO upload.
			if (m_SpotLightsUB.Count > 0 || !pointShadowCandidates.empty() || !areaShadowCandidates.empty())
			{
			std::vector<SpotShadowCandidate> shadowCandidates;
			shadowCandidates.reserve(m_SpotLightsUB.Count);

			for (uint32_t i = 0; i < m_SpotLightsUB.Count; i++)
			{
				SpotLight& light = m_SpotLightsUB.SpotLights[i];
				light.ShadowIndex = 0;
				light.AtlasOffsetX = 0.0f;
				light.AtlasOffsetY = 0.0f;
				light.AtlasScale = 1.0f;

				if (!light.CastsShadows)
					continue;

				const float shadowDistance = ResolveShadowDistance(light.ShadowDistance, light.Range);
				const glm::vec3 toLight = light.Position - m_SceneUB.CameraPosition;
				const float distanceSquared = glm::dot(toLight, toLight);
				const float distance = glm::sqrt(glm::max(distanceSquared, 0.0f));
				if (distance > shadowDistance)
				{
					light.CastsShadows = 0;
					continue;
				}

				const float luminance = glm::max(CalculateLightLuminance(light.Radiance), 0.001f);
				const float angleWeight = glm::clamp(light.Angle / 60.0f, 0.25f, 2.5f);
				const float distanceWeight = 1.0f / glm::max(1.0f, distanceSquared);
				const float tierWeight = 1.0f + 0.25f * (float)glm::min(light.ShadowResolutionTier, 3u);
				const float score = light.Intensity * luminance * angleWeight * shadowDistance * distanceWeight * tierWeight;
				shadowCandidates.push_back({ i, score, shadowDistance, glm::min(light.ShadowResolutionTier, 3u) });
			}

			std::sort(shadowCandidates.begin(), shadowCandidates.end(), [](const SpotShadowCandidate& a, const SpotShadowCandidate& b)
			{
				if (a.Score == b.Score)
					return a.Index < b.Index;
				return a.Score > b.Score;
			});

			const uint32_t selectedShadowCount = glm::min((uint32_t)shadowCandidates.size(), (uint32_t)MaxSpotShadows);
			const uint32_t selectedPointShadowCount = std::min({ (uint32_t)pointShadowCandidates.size(), MaxPointShadows,
				(MaxShadowAtlasTiles - selectedShadowCount) / 6u });
			std::array<bool, MaxPointLights> selectedPointShadowCasters{};
			for (uint32_t i = 0; i < selectedPointShadowCount; i++)
				selectedPointShadowCasters[pointShadowCandidates[i].Index] = true;
			// Best score first; a light whose tiles no longer fit is skipped, a smaller one after it may still fit.
			uint32_t areaTilesLeft = MaxShadowAtlasTiles - selectedShadowCount - 6u * selectedPointShadowCount;
			uint32_t selectedAreaShadowCount = 0;
			uint32_t selectedAreaTileCount = 0;
			std::array<bool, LightEnvironment::MaxAreaLights> selectedAreaShadowCasters{};
			for (const AreaShadowCandidate& candidate : areaShadowCandidates)
			{
				if (selectedAreaShadowCount == MaxAreaShadows)
					break;
				if (candidate.Tiles > areaTilesLeft)
					continue;

				selectedAreaShadowCasters[candidate.Index] = true;
				selectedAreaShadowCount++;
				selectedAreaTileCount += candidate.Tiles;
				areaTilesLeft -= candidate.Tiles;
			}
			const uint32_t selectedTileCount = selectedShadowCount + 6u * selectedPointShadowCount + selectedAreaTileCount;
			if (selectedAreaShadowCount < areaShadowCandidates.size() && !m_AreaShadowBudgetWarned)
			{
				LUX_CORE_WARN_TAG("Renderer", "{} shadowed area lights have no shadow: spot and point lights fill the {}-tile shadow atlas first, and at most {} area lights get tiles (Renderer Debugger > Shadows shows the atlas)",
					areaShadowCandidates.size() - selectedAreaShadowCount, MaxShadowAtlasTiles, MaxAreaShadows);
				m_AreaShadowBudgetWarned = true;
			}
			std::array<bool, 256> selectedShadowCasters{};
			uint32_t maxSelectedTier = 1;
			for (uint32_t i = 0; i < selectedShadowCount; i++)
			{
				selectedShadowCasters[shadowCandidates[i].Index] = true;
				maxSelectedTier = glm::max(maxSelectedTier, shadowCandidates[i].ResolutionTier);
			}

			m_SpotShadowMapSize = ResolveShadowResolutionTier(maxSelectedTier);
			m_SpotShadowAtlasGridSize = (uint32_t)glm::ceil(glm::sqrt((float)glm::max(1u, selectedTileCount)));
			m_SpotShadowAtlasGridSize = glm::max(1u, glm::min(m_SpotShadowAtlasGridSize, 8u));
			m_SpotShadowTileSize = m_SpotShadowMapSize / m_SpotShadowAtlasGridSize;
			m_ShadowAtlasDebugInfo.SpotRequested = static_cast<uint32_t>(shadowCandidates.size());
			m_ShadowAtlasDebugInfo.AtlasSize = m_SpotShadowMapSize;
			m_ShadowAtlasDebugInfo.GridSize = m_SpotShadowAtlasGridSize;
			m_ShadowAtlasDebugInfo.TileSize = m_SpotShadowTileSize;

			bool spotShadowFramebufferResized = false;
			if (m_SpotShadowMapImage && m_SpotShadowMapImage->GetSize().x != m_SpotShadowMapSize)
			{
				m_SpotShadowMapImage->Resize(m_SpotShadowMapSize, m_SpotShadowMapSize);
				spotShadowFramebufferResized = true;
			}
			if (m_SpotShadowStaticCacheImage && m_SpotShadowStaticCacheImage->GetSize().x != m_SpotShadowMapSize)
			{
				m_SpotShadowStaticCacheImage->Resize(m_SpotShadowMapSize, m_SpotShadowMapSize);
				spotShadowFramebufferResized = true;
			}
			if (m_SpotShadowMapPass && m_SpotShadowMapPass->GetTargetFramebuffer()
				&& (m_SpotShadowMapPass->GetTargetFramebuffer()->GetWidth() != m_SpotShadowMapSize
					|| m_SpotShadowMapPass->GetTargetFramebuffer()->GetHeight() != m_SpotShadowMapSize))
			{
				m_SpotShadowMapPass->GetTargetFramebuffer()->Resize(m_SpotShadowMapSize, m_SpotShadowMapSize);
				spotShadowFramebufferResized = true;
			}
			if (m_SpotShadowStaticCachePass && m_SpotShadowStaticCachePass->GetTargetFramebuffer()
				&& (m_SpotShadowStaticCachePass->GetTargetFramebuffer()->GetWidth() != m_SpotShadowMapSize
					|| m_SpotShadowStaticCachePass->GetTargetFramebuffer()->GetHeight() != m_SpotShadowMapSize))
			{
				m_SpotShadowStaticCachePass->GetTargetFramebuffer()->Resize(m_SpotShadowMapSize, m_SpotShadowMapSize);
				spotShadowFramebufferResized = true;
			}
			if (m_SpotShadowDynamicPass && m_SpotShadowDynamicPass->GetTargetFramebuffer()
				&& (m_SpotShadowDynamicPass->GetTargetFramebuffer()->GetWidth() != m_SpotShadowMapSize
					|| m_SpotShadowDynamicPass->GetTargetFramebuffer()->GetHeight() != m_SpotShadowMapSize))
			{
				m_SpotShadowDynamicPass->GetTargetFramebuffer()->Resize(m_SpotShadowMapSize, m_SpotShadowMapSize);
				spotShadowFramebufferResized = true;
			}

			uint64_t spotShadowStateHash = 1469598103934665603ull;
			spotShadowStateHash = HashCombine(spotShadowStateHash, selectedShadowCount);
			spotShadowStateHash = HashCombine(spotShadowStateHash, selectedPointShadowCount);
			spotShadowStateHash = HashCombine(spotShadowStateHash, selectedAreaShadowCount);
			spotShadowStateHash = HashCombine(spotShadowStateHash, selectedAreaTileCount);
			spotShadowStateHash = HashCombine(spotShadowStateHash, maxSelectedTier);
			spotShadowStateHash = HashCombine(spotShadowStateHash, m_SpotShadowMapSize);
			spotShadowStateHash = HashCombine(spotShadowStateHash, m_SpotShadowAtlasGridSize);
			spotShadowStateHash = HashCombine(spotShadowStateHash, m_SpotShadowTileSize);

			m_SpotShadowUB.Count = 0;
			for (uint32_t i = 0; i < m_SpotLightsUB.Count; i++)
			{
				auto& light = m_SpotLightsUB.SpotLights[i];
				if (!light.CastsShadows || !selectedShadowCasters[i])
				{
					light.ShadowIndex = 0;
					light.AtlasOffsetX = 0.0f;
					light.AtlasOffsetY = 0.0f;
					light.AtlasScale = 1.0f;
					light.CastsShadows = 0;
					continue;
				}

				const float shadowDistance = ResolveShadowDistance(light.ShadowDistance, light.Range);
				spotShadowStateHash = HashVec3(spotShadowStateHash, light.Position);
				spotShadowStateHash = HashVec3(spotShadowStateHash, light.Direction);
				spotShadowStateHash = HashCombine(spotShadowStateHash, HashFloat(light.Range));
				spotShadowStateHash = HashCombine(spotShadowStateHash, HashFloat(shadowDistance));
				spotShadowStateHash = HashCombine(spotShadowStateHash, HashFloat(light.Angle));
				spotShadowStateHash = HashCombine(spotShadowStateHash, light.ShadowResolutionTier);

				const uint32_t atlasIndex = m_SpotShadowCount++;
				const uint32_t tileX = atlasIndex % m_SpotShadowAtlasGridSize;
				const uint32_t tileY = atlasIndex / m_SpotShadowAtlasGridSize;
				const float atlasScale = 1.0f / (float)m_SpotShadowAtlasGridSize;
				m_ShadowAtlasDebugInfo.Tiles.push_back({ ShadowAtlasTile::LightType::Spot, i, 0, light.Position });

				light.ShadowIndex = atlasIndex;
				light.AtlasOffsetX = tileX * atlasScale;
				light.AtlasOffsetY = tileY * atlasScale;
				light.AtlasScale = atlasScale;

				const glm::vec3 direction = glm::normalize(light.Direction);
				const glm::vec3 up = glm::abs(glm::dot(direction, glm::vec3(0, 1, 0))) < 0.99f
					? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
				const glm::mat4 view = glm::lookAt(light.Position, light.Position + direction, up);
				const float nearPlane = 0.1f;
				const float farPlane = shadowDistance;
				const float fov = glm::radians(glm::clamp(light.Angle, 1.0f, 179.0f));
				const glm::mat4 proj = glm::perspective(fov, 1.0f, nearPlane, farPlane);
				const glm::mat4 viewProjection = proj * view;
				m_SpotShadowUB.ViewProjection[atlasIndex] = viewProjection;
				m_SpotShadowFrustums[atlasIndex] = Frustum::FromViewProjection(viewProjection);
				m_SpotShadowFrustumCount = glm::max(m_SpotShadowFrustumCount, atlasIndex + 1u);
			}

			m_SpotShadowLightCount = m_SpotShadowCount;

			const float atlasTileScale = 1.0f / (float)m_SpotShadowAtlasGridSize;
			for (uint32_t i = 0; i < m_PointLightsUB.Count; i++)
			{
				PointLight& light = m_PointLightsUB.PointLights[i];
				if (!selectedPointShadowCasters[i])
				{
					light.ShadowFlags = 0;
					continue;
				}

				spotShadowStateHash = HashVec3(spotShadowStateHash, light.Position);
				spotShadowStateHash = HashCombine(spotShadowStateHash, HashFloat(light.Radius));

				light.ShadowIndex = m_SpotShadowCount;
				light.AtlasScale = atlasTileScale;

				const glm::mat4 proj = glm::perspective(k_PointShadowFaceFOV, 1.0f, k_PointShadowNearPlane, glm::max(light.Radius, 2.0f * k_PointShadowNearPlane));
				for (uint32_t face = 0; face < 6; face++)
				{
					const uint32_t atlasIndex = m_SpotShadowCount++;
					m_ShadowAtlasDebugInfo.Tiles.push_back({ ShadowAtlasTile::LightType::Point, i, face, light.Position, true });
					const glm::mat4 view = glm::lookAt(light.Position, light.Position + k_PointShadowFaceDirections[face], k_PointShadowFaceUps[face]);
					const glm::mat4 viewProjection = proj * view;
					m_SpotShadowUB.ViewProjection[atlasIndex] = viewProjection;
					m_SpotShadowFrustums[atlasIndex] = Frustum::FromViewProjection(viewProjection);
					m_SpotShadowFrustumCount = glm::max(m_SpotShadowFrustumCount, atlasIndex + 1u);
				}
			}

			for (uint32_t i = 0; i < m_AreaLightCount; i++)
			{
				AreaLight& light = m_AreaLightsUB.AreaLights[i];
				if (!selectedAreaShadowCasters[i])
				{
					light.ShadowFlags &= AreaLightRTShadow | AreaLightRTShadowSoft;
					continue;
				}

				spotShadowStateHash = HashVec3(spotShadowStateHash, light.Position);
				spotShadowStateHash = HashVec3(spotShadowStateHash, light.HalfRight);
				spotShadowStateHash = HashVec3(spotShadowStateHash, light.HalfUp);
				spotShadowStateHash = HashCombine(spotShadowStateHash, HashFloat(light.Range));
				spotShadowStateHash = HashCombine(spotShadowStateHash, light.Shape);
				spotShadowStateHash = HashCombine(spotShadowStateHash, light.Flags);

				light.ShadowIndex = m_SpotShadowCount;
				light.AtlasScale = atlasTileScale;
				auto addTile = [&](const glm::mat4& viewProjection, uint32_t face, bool cubeFace)
				{
					const uint32_t atlasIndex = m_SpotShadowCount++;
					m_ShadowAtlasDebugInfo.Tiles.push_back({ ShadowAtlasTile::LightType::Area, i, face, light.Position, cubeFace });
					m_SpotShadowUB.ViewProjection[atlasIndex] = viewProjection;
					m_SpotShadowFrustums[atlasIndex] = Frustum::FromViewProjection(viewProjection);
					m_SpotShadowFrustumCount = glm::max(m_SpotShadowFrustumCount, atlasIndex + 1u);
				};

				if (IsFlatAreaLight(light))
				{
					const AreaLightShadowFrustum front = ComputeAreaLightShadowFrustum(light);
					light.ShadowEmitterDepth = front.EmitterDepth;
					addTile(front.ViewProjection, 0, false);
					if ((light.Flags & AreaLightTwoSided) != 0)
					{
						// The back side: the same frustum mirrored through the emitter's plane.
						AreaLight back = light;
						back.HalfUp = -light.HalfUp;
						addTile(ComputeAreaLightShadowFrustum(back).ViewProjection, 1, false);
					}
				}
				else
				{
					// A sphere or tube shadows from its centre like a point light; the near plane sits just
					// outside its radius, so its own bulb or glass never shadows it.
					const float radius = light.Shape == static_cast<uint32_t>(AreaLightShape::Sphere) ? glm::length(light.HalfRight) : glm::length(light.HalfUp);
					const float nearPlane = glm::max(k_AreaShadowCubeNearScale * radius, k_PointShadowNearPlane);
					const glm::mat4 proj = glm::perspective(k_PointShadowFaceFOV, 1.0f, nearPlane, glm::max(light.Range, 2.0f * nearPlane));
					for (uint32_t face = 0; face < 6; face++)
						addTile(proj * glm::lookAt(light.Position, light.Position + k_PointShadowFaceDirections[face], k_PointShadowFaceUps[face]), face, true);
				}
			}

			m_SpotShadowUB.Count = m_SpotShadowCount;
			spotShadowStateHash = HashCombine(spotShadowStateHash, m_SpotShadowCount);

			if (spotShadowFramebufferResized)
			{
				m_SpotShadowMapCacheValid = false;
				m_StaticSpotShadowMapCacheValid = false;
				m_SpotShadowMapNeedsRender = true;
			}

			if (!m_SpotShadowMapCacheValid || spotShadowStateHash != m_LastSpotShadowStateHash)
			{
				if (spotShadowStateHash != m_LastSpotShadowStateHash)
					m_StaticSpotShadowMapCacheValid = false;
				m_SpotShadowMapNeedsRender = true;
			}
			m_LastSpotShadowStateHash = spotShadowStateHash;
			}
			else
			{
				// No spot lights: shaders read Count=0; reset the state hash so
				// lights reappearing always retrigger a shadow render.
				m_SpotShadowUB.Count = 0;
				m_LastSpotShadowStateHash = 0;
				m_StaticSpotShadowMapCacheValid = false;
			}

			auto slData = m_SpotLightsUB;
			uint32_t slSize = (uint32_t)(16ull + sizeof(SpotLight) * slData.Count);
			auto spotShadowData = m_SpotShadowUB;
			uint32_t spotShadowSize = (uint32_t)(sizeof(glm::mat4) * MaxShadowAtlasTiles + 16ull);
			Ref<SceneRenderer> instance = this;
			Renderer::Submit([instance, slData, slSize]() mutable {
				instance->m_UBSSpotLights->RT_Get()->RT_SetData(
					instance->m_UploadCommandBuffer, &slData, slSize);
				});

			Renderer::Submit([instance, spotShadowData, spotShadowSize]() mutable {
				instance->m_UBSSpotShadow->RT_Get()->RT_SetData(
					instance->m_UploadCommandBuffer, &spotShadowData, spotShadowSize);
				});

			auto plData = m_PointLightsUB;
			uint32_t plSize = (uint32_t)(16ull + sizeof(PointLight) * plData.Count);
			Renderer::Submit([instance, plData, plSize]() mutable {
				instance->m_UBSPointLights->RT_Get()->RT_SetData(
					instance->m_UploadCommandBuffer, &plData, plSize);
				});

			// Uploaded even with no area lights: the transparent pass reads the count every frame.
			auto areaData = m_AreaLightsUB;
			const uint32_t areaSize = static_cast<uint32_t>(16ull + sizeof(AreaLight) * m_AreaLightCount);
			Renderer::Submit([instance, areaData, areaSize]() mutable {
				instance->m_UBSAreaLights->RT_Get()->RT_SetData(
					instance->m_UploadCommandBuffer, &areaData, areaSize);
				});
		}

		// ── Directional shadow matrices ───────────────────────────────────────
		{
			const auto& dirLight = m_SceneData.SceneLightEnvironment.DirectionalLights[0];
			const float directionalShadowDistance = ResolveShadowDistance(dirLight.ShadowDistance, m_Options.MaxShadowDistance);
			const uint32_t directionalShadowResolution = ResolveShadowResolutionTier(dirLight.ShadowResolutionTier);
			bool directionalShadowFramebufferResized = false;

			if (m_ShadowMapImage && m_ShadowMapImage->GetSize().x != directionalShadowResolution)
			{
				m_ShadowMapImage->Resize(directionalShadowResolution, directionalShadowResolution);
				directionalShadowFramebufferResized = true;
			}
			if (m_ShadowMapStaticCacheImage && m_ShadowMapStaticCacheImage->GetSize().x != directionalShadowResolution)
			{
				m_ShadowMapStaticCacheImage->Resize(directionalShadowResolution, directionalShadowResolution);
				directionalShadowFramebufferResized = true;
			}

			auto resizeShadowPasses = [&](std::array<Ref<RenderPass>, ShadowCascadeCount>& passes)
			{
				for (Ref<RenderPass>& shadowMapPass : passes)
				{
					if (shadowMapPass && shadowMapPass->GetTargetFramebuffer()
						&& (shadowMapPass->GetTargetFramebuffer()->GetWidth() != directionalShadowResolution
							|| shadowMapPass->GetTargetFramebuffer()->GetHeight() != directionalShadowResolution))
					{
						shadowMapPass->GetTargetFramebuffer()->Resize(directionalShadowResolution, directionalShadowResolution);
						directionalShadowFramebufferResized = true;
					}
				}
			};
			resizeShadowPasses(m_ShadowMapPasses);
			resizeShadowPasses(m_ShadowMapStaticCachePasses);
			resizeShadowPasses(m_ShadowMapDynamicPasses);

			if (directionalShadowFramebufferResized)
			{
				m_ShadowDrawTrial = {};
				m_ShadowCascadeCacheValid = false;
				m_DirectionalShadowMapCacheValid = false;
				InvalidateStaticShadowCascades();
				m_DirectionalShadowMapNeedsRender = true;
			}

			if (dirLight.Intensity > 0.0f && dirLight.CastShadows)
			{
				constexpr float directionDotThreshold = 0.9995f;
				constexpr float floatThreshold = 0.0001f;

				const glm::vec3 lightDirection = NormalizeOrFallback(dirLight.Direction, m_CachedShadowLightDirection);
				const glm::vec3 cachedLightDirection = NormalizeOrFallback(m_CachedShadowLightDirection, lightDirection);
				const uint32_t shadowMapResolution = m_ShadowMapPass && m_ShadowMapPass->GetTargetFramebuffer()
					? m_ShadowMapPass->GetTargetFramebuffer()->GetWidth()
					: 0u;
				const uint32_t activeShadowCascadeCount = SanitizeActiveShadowCascadeCount(m_Options.ActiveShadowCascadeCount);

				bool cascadeSettingsChanged =
					std::abs(camera.FOV - m_CachedShadowFOV) > floatThreshold ||
					std::abs(camera.Near - m_CachedShadowNear) > floatThreshold ||
					std::abs(camera.Far - m_CachedShadowFar) > floatThreshold ||
					std::abs(directionalShadowDistance - m_CachedMaxShadowDistance) > floatThreshold ||
					activeShadowCascadeCount != m_CachedActiveShadowCascadeCount ||
					std::abs(m_Options.ShadowCascadeSplitLambda - m_CachedShadowCascadeSplitLambda) > floatThreshold ||
					std::abs(m_Options.ShadowCascadeNearPlaneOffset - m_CachedShadowCascadeNearPlaneOffset) > floatThreshold ||
					std::abs(m_Options.ShadowCascadeFarPlaneOffset - m_CachedShadowCascadeFarPlaneOffset) > floatThreshold ||
					std::abs(m_ScaleShadowCascadesToOrigin - m_CachedScaleShadowCascadesToOrigin) > floatThreshold ||
					m_UseManualCascadeSplits != m_CachedUseManualCascadeSplits ||
					shadowMapResolution != m_CachedShadowMapResolution;

				for (uint32_t cascade = 0; cascade < ShadowCascadeCount; cascade++)
				{
					if (std::abs(m_ShadowCascadeSplits[cascade] - m_CachedShadowCascadeSplits[cascade]) > floatThreshold)
					{
						cascadeSettingsChanged = true;
						break;
					}
				}

				const bool lightMoved = glm::dot(lightDirection, cachedLightDirection) < directionDotThreshold;
				const bool refitAll = !m_ShadowCascadeCacheValid || cascadeSettingsChanged || lightMoved;
				if (refitAll)
				{
					m_CachedShadowLightDirection = lightDirection;
					m_CachedShadowFOV = camera.FOV;
					m_CachedShadowNear = camera.Near;
					m_CachedShadowFar = camera.Far;
					m_CachedMaxShadowDistance = directionalShadowDistance;
					m_CachedShadowCascadeSplitLambda = m_Options.ShadowCascadeSplitLambda;
					m_CachedShadowCascadeNearPlaneOffset = m_Options.ShadowCascadeNearPlaneOffset;
					m_CachedShadowCascadeFarPlaneOffset = m_Options.ShadowCascadeFarPlaneOffset;
					m_CachedScaleShadowCascadesToOrigin = m_ScaleShadowCascadesToOrigin;
					for (uint32_t cascade = 0; cascade < ShadowCascadeCount; cascade++)
						m_CachedShadowCascadeSplits[cascade] = m_ShadowCascadeSplits[cascade];
					m_CachedUseManualCascadeSplits = m_UseManualCascadeSplits;
					m_CachedActiveShadowCascadeCount = activeShadowCascadeCount;
					m_CachedShadowMapResolution = shadowMapResolution;
					m_ShadowCascadeCacheValid = true;
				}

				// Each cascade keeps its matrix, and with it its cached static casters, for as long as
				// that still covers its slice of the view.
				CascadeData cascades[ShadowCascadeCount];
				CalculateCascades(cascades, camera, m_CachedShadowLightDirection, directionalShadowDistance, activeShadowCascadeCount);
				uint32_t refitted = 0;
				for (uint32_t cascade = 0; cascade < ShadowCascadeCount; cascade++)
				{
					ShadowCascadeFit& fit = m_ShadowCascadeFits[cascade];
					const bool covered = !refitAll
						&& glm::distance(cascades[cascade].Center, fit.Center) + cascades[cascade].SliceRadius <= fit.Radius
						&& fit.Radius <= cascades[cascade].Radius * 1.05f; // not much wider than it needs to be
					if (covered)
						continue;

					refitted |= 1u << cascade;
					fit = { cascades[cascade].Center, cascades[cascade].Radius };
					m_ShadowUB.ViewProjection[cascade] = cascades[cascade].ViewProj;
					m_ShadowCascadeFrustums[cascade] = cascade < activeShadowCascadeCount
						? Frustum::FromViewProjection(cascades[cascade].ViewProj)
						: Frustum{};
					// The caster volume is the cascade extruded toward the light: no near plane, since the
					// shadow pass clamps depth (DepthClamp). A tall caster outside the view, sunward of the
					// cascade, still shadows it. Feeds the CPU caster mask and the GPU shadow culling.
					if (cascade < activeShadowCascadeCount)
						m_ShadowCascadeFrustums[cascade].Planes[4] = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
				}

				m_RendererDataUB.CascadeSplits = {
					cascades[0].SplitDepth,
					cascades[1].SplitDepth,
					cascades[2].SplitDepth,
					cascades[3].SplitDepth
				};

				if (refitted != 0)
				{
					InvalidateStaticShadowCascades(refitted);
					m_DirectionalShadowMapNeedsRender = true;
				}

				// What the shadow filter needs to work in metres (ShadowMapping.glslh).
				for (uint32_t cascade = 0; cascade < ShadowCascadeCount; cascade++)
				{
					const glm::mat4& m = m_ShadowUB.ViewProjection[cascade];
					const float ndcPerMetre = glm::max(glm::length(glm::vec3(m[0][0], m[1][0], m[2][0])), 1e-6f);
					const float depthPerMetre = glm::max(glm::length(glm::vec3(m[0][2], m[1][2], m[2][2])), 1e-6f);
					m_RendererDataUB.ShadowCascadeTexelSize[cascade] = 2.0f / (ndcPerMetre * glm::max((float)shadowMapResolution, 1.0f));
					m_RendererDataUB.ShadowCascadeDepthRange[cascade] = 1.0f / depthPerMetre;
				}

				m_ShadowCascadeFrustumCount = activeShadowCascadeCount;
			}
			else
			{
				if (m_ShadowCascadeCacheValid || !m_DirectionalShadowMapCacheValid)
					m_DirectionalShadowMapNeedsRender = true;
				m_ShadowCascadeCacheValid = false;
				for (uint32_t cascade = 0; cascade < ShadowCascadeCount; cascade++)
					m_ShadowUB.ViewProjection[cascade] = glm::mat4(1.0f);
				m_RendererDataUB.CascadeSplits = glm::vec4(-1000000.0f);
			}

			// Upload only when the cascade matrices actually changed, then once per
			// frame-in-flight buffer so every copy converges before going idle.
			if (std::memcmp(&m_ShadowUB, &m_LastUploadedShadowUB, sizeof(UBShadow)) != 0)
			{
				m_LastUploadedShadowUB = m_ShadowUB;
				m_ShadowUBUploadsRemaining = Renderer::GetConfig().FramesInFlight;
			}

			if (m_ShadowUBUploadsRemaining > 0)
			{
				m_ShadowUBUploadsRemaining--;

				auto shadowData = m_ShadowUB;
				Ref<SceneRenderer> instance = this;
				Renderer::Submit([instance, shadowData]() mutable {
					instance->m_UBSShadow->RT_Get()->RT_SetData(
						instance->m_UploadCommandBuffer, &shadowData, sizeof(UBShadow));
					});
			}
		}

		// ── Renderer data uniform buffer ──────────────────────────────────────
		{
			const auto& dirLight = m_SceneData.SceneLightEnvironment.DirectionalLights[0];
			const float directionalShadowDistance = ResolveShadowDistance(dirLight.ShadowDistance, m_Options.MaxShadowDistance);
			m_RendererDataUB.SoftShadows = m_Options.SoftShadows && dirLight.SoftShadows;
			m_RendererDataUB.LightSize = dirLight.LightSize;
			// At normal incidence the half-vector sweeps half the solar radius.
			const float sunSlope = m_SceneData.SceneLightEnvironment.AtmosphericSunlight
				? std::tan(glm::radians(std::clamp(dirLight.LightSize, 0.0f, 30.0f) * 0.25f)) : 0.0f;
			m_RendererDataUB.SunSlopeSquared = sunSlope * sunSlope;
			m_RendererDataUB.MaxShadowDistance = directionalShadowDistance;
			m_RendererDataUB.ShadowFade = m_Options.ShadowFade;
			m_RendererDataUB.CascadeFading = true;
			m_RendererDataUB.CascadeTransitionFade = m_Options.ShadowCascadeTransitionFade;
			m_RendererDataUB.ActiveShadowCascadeCount = SanitizeActiveShadowCascadeCount(m_Options.ActiveShadowCascadeCount);
			m_RendererDataUB.ShadowFilterMode = static_cast<uint32_t>(SanitizeShadowFilterMode(static_cast<uint32_t>(m_Options.ShadowFilter)));
			m_RendererDataUB.DirectionalPCSSCascadeCount = glm::min(m_Options.DirectionalPCSSCascadeCount, m_RendererDataUB.ActiveShadowCascadeCount);
			m_RendererDataUB.ShadowFilterParams = {
				std::clamp(m_Options.ShadowPCFRadiusTexels, 0.25f, 8.0f),
				std::clamp(m_Options.SpotShadowPCFRadiusTexels, 0.25f, 8.0f),
				0.0f,
				0.0f
			};
			UpdateShadowKernel(m_Options.ShadowBlockerSamples, m_Options.ShadowFilterSamples);
			m_RendererDataUB.ShowCascades = m_Options.ShowShadowCascades;
			m_RendererDataUB.ShowLightComplexity = m_Options.ShowLightComplexity;
			m_RendererDataUB.ShowMaterialComplexity = m_Options.ShowMaterialComplexity;
			// Clustered light culling: near/far drive the exponential Z-slice mapping
			// (must match ClusterBuildPass). Grid dims are compile-time in Cluster.glslh.
			m_RendererDataUB.ClusterZParams = {
				glm::max(m_SceneData.SceneCamera.Near, k_MinClusterNearPlane),
				m_SceneData.SceneCamera.Far,
				0.0f,
				0.0f
			};
			// TAA jitter supersamples sub-pixel detail, so bias texture LOD down while it
			// is active to recover the texture sharpness the resolve is meant to resolve.
			m_RendererDataUB.EnableDistanceMipBias = m_Options.EnableDistanceMipBias;
			m_RendererDataUB.DistanceMipBiasStart = m_Options.DistanceMipBiasStart;
			m_RendererDataUB.DistanceMipBiasEnd = glm::max(m_Options.DistanceMipBiasEnd, m_Options.DistanceMipBiasStart + 1.0f);
			m_RendererDataUB.DistanceMipBiasMax = m_Options.DistanceMipBiasMax;
			m_RendererDataUB.GPUSceneDebugMode = ResolveGPUSceneDebugMode(m_DebugViewMode);
			m_RendererDataUB.Time = Application::Get().GetTime();
			m_RendererDataUB.RTShadows = m_RTShadowMask ? GetRTVisibilityFlags() : 0u;
			if (m_Options.EnableRTGI && RHIDevice::SupportsRayQuery() && Renderer::GetShaderLibrary()->HasRayTracingShaders() && !m_RTGIBuiltinUnavailable)
				m_RendererDataUB.RTShadows |= k_RTGIReplacesAmbient;

			auto rdData = m_RendererDataUB;
			Ref<SceneRenderer> instance = this;
			Renderer::Submit([instance, rdData]() mutable {
				instance->m_UBSRendererData->RT_Get()->RT_SetData(
					instance->m_UploadCommandBuffer, &rdData, sizeof(UBRendererData));
				});
		}

		// ── Update environment texture bindings in geometry passes ────────────
		// Applied on the render thread: it reads these inputs in RenderPass::Prepare while the main
		// thread records the next frame, and when the environment changes (e.g. Stop swapping the
		// runtime scene out) a main-thread write released the old cube mid-read -> double free.
		Ref<TextureCube> radianceMap = GetEnvironmentRadianceMap(m_FrameEnvironment.Environment);
		Ref<TextureCube> irradianceMap = GetEnvironmentIrradianceMap(m_FrameEnvironment.Environment);
		// Resolved GTAO for deferred lighting's indirect term; the AO Composite pass writes it earlier
		// in the frame whenever GTAO is on.
		Ref<Image2D> ambientOcclusion = (m_Options.EnableGTAO && m_AOCompositePass) ? m_AOCompositePass->GetOutput(0) : nullptr;
		const uint32_t visibilityFlags = GetRTVisibilityFlags();
		const bool filteredVisibility = (visibilityFlags & (k_RTContactShadow | k_RTAmbientOcclusion)) != 0u && m_RTFilteredVisibility;
		Ref<Image2D> shadowMask = filteredVisibility ? m_RTFilteredVisibility : (visibilityFlags != 0u ? m_RTShadowMask : nullptr);
		Renderer::Submit([deferredPass = m_DeferredLightingPass, transparentPass = m_GeometryPassTransparent, ssrPass = m_SSRPass, radianceMap, irradianceMap, ambientOcclusion, shadowMask]() mutable
		{
			if (ssrPass)
			{
				ssrPass->SetInput("u_EnvRadianceTex", radianceMap);
				if (ambientOcclusion)
					ssrPass->SetInput("u_AmbientOcclusion", ambientOcclusion);
				else
					ssrPass->SetInput("u_AmbientOcclusion", Renderer::GetWhiteTexture());
			}
			if (deferredPass)
			{
				if (shadowMask)
					deferredPass->SetInput("u_RTShadowMask", shadowMask);
				else
					deferredPass->SetInput("u_RTShadowMask", Renderer::GetWhiteTexture());
				deferredPass->SetInput("u_EnvRadianceTex", radianceMap);
				deferredPass->SetInput("u_EnvIrradianceTex", irradianceMap);
				if (ambientOcclusion)
					deferredPass->SetInput("u_AmbientOcclusion", ambientOcclusion);
				else
					deferredPass->SetInput("u_AmbientOcclusion", Renderer::GetWhiteTexture());
			}
			if (transparentPass)
			{
				transparentPass->SetInput("u_EnvRadianceTex", radianceMap);
				transparentPass->SetInput("u_EnvIrradianceTex", irradianceMap);
			}
		});

		m_UploadCommandBuffer->End();
		m_UploadCommandBuffer->Submit();
	}

	// ─────────────────────────────────────────────────────────────────────────
	// Mesh submission
	// ─────────────────────────────────────────────────────────────────────────

	void SceneRenderer::SubmitRenderScene(const Ref<RenderScene>& renderScene)
	{
		LUX_CORE_ASSERT(m_Active, "SubmitRenderScene called outside BeginScene/EndScene");
		ScopedStageProfile stageProfile(*this, "SubmitRenderScene");

		m_SubmittedRenderScene = renderScene;
		if (!renderScene)
			return;

		// The wind is the scene's, known only now: upload the renderer data again with it.
		{
			WindState wind = renderScene->GetWind();
			if (m_Options.WindTime >= 0.0f)
			{
				wind.Time = m_Options.WindTime;
				wind.Offset = glm::vec2(0.0f);
				AdvanceWind(wind, wind.Time);
			}
			if (!renderScene->GetGrassFields().empty())
				m_RendererDataUB.RTShadows |= k_GrassContactShadows;
			m_RendererDataUB.Wind = { wind.Direction, wind.Speed, wind.Time };
			m_RendererDataUB.WindGusts = { wind.Offset, 1.0f / wind.GustSize, wind.Gustiness };
			Renderer::Submit([instance = Ref<SceneRenderer>(this), data = m_RendererDataUB]() mutable
				{
					instance->m_UBSRendererData->RT_Get()->RT_SetData(instance->m_UploadCommandBuffer, &data, sizeof(UBRendererData));
				});
		}

		m_FrameHasRefraction = renderScene->GetMaterialScene().HasRefractiveMaterials();

		// Cached proxy submit data holds material assets and resolved handles: any table edit, material
		// reload or edit, or a different (or cleared) scene starts a new epoch, so every entry rebuilds.
		const uint64_t sceneGeneration = renderScene->GetGeneration();
		const uint64_t tableRevision = MaterialTable::GetGlobalRevision();
		const uint64_t materialRevision = renderScene->GetMaterialScene().GetAssetRevision();
		if (m_ProxySubmitCacheScene != renderScene.Raw() || m_ProxySubmitCacheSceneGeneration != sceneGeneration)
			m_ProxySubmitCache.clear();
		if (m_ProxySubmitCacheScene != renderScene.Raw() || m_ProxySubmitCacheSceneGeneration != sceneGeneration
			|| m_ProxySubmitCacheTableRevision != tableRevision || m_ProxySubmitCacheMaterialRevision != materialRevision)
		{
			m_ProxySubmitCacheEpoch++;
			m_ProxySubmitCacheScene = renderScene.Raw();
			m_ProxySubmitCacheSceneGeneration = sceneGeneration;
			m_ProxySubmitCacheTableRevision = tableRevision;
			m_ProxySubmitCacheMaterialRevision = materialRevision;
		}
		// Removed primitives release the assets their entries hold.
		for (RenderPrimitiveID primitiveID : renderScene->GetRemovedPrimitives())
		{
			if (primitiveID < m_ProxySubmitCache.size())
				m_ProxySubmitCache[primitiveID] = {};
		}

		// A move updates the proxy's GPUScene rows in place (same instance IDs) and the GPU culls read the
		// new transforms. Only a move out of a static group changes shadow group membership.
		// Every changed primitive must be a visible proxy checked here: a hidden one may have left a group.
		const uint32_t sceneFrame = renderScene->GetFrameIndex();
		auto movesPreserveGroups = [&]()
			{
				const std::vector<RenderPrimitiveID>& changedPrimitives = renderScene->GetChangedPrimitives();
				if (changedPrimitives.empty())
					return true;

				size_t movedProxies = 0;
				for (const StaticMeshRenderProxy* proxy : renderScene->GetStaticMeshProxies())
				{
					if (!proxy || proxy->LastDirtyFrame != sceneFrame)
						continue;
					if (proxy->DirtyFlags != RenderProxyDirtyFlags::Transform)
						return false;
					if (proxy->PrimitiveID < m_ShadowCullGroupPrimitives.size() && m_ShadowCullGroupPrimitives[proxy->PrimitiveID])
						return false;
					// A move that mirrors or unmirrors a grouped proxy changes its draws' pipeline.
					if (proxy->PrimitiveID < m_CullGroupPrimitiveMirroring.size()
						&& m_CullGroupPrimitiveMirroring[proxy->PrimitiveID] != CullGroupMirroring::None
						&& (m_CullGroupPrimitiveMirroring[proxy->PrimitiveID] == CullGroupMirroring::Mirrored)
							!= (glm::determinant(glm::mat3(proxy->WorldTransform)) < 0.0f))
						return false;
					movedProxies++;
				}
				return movedProxies == changedPrimitives.size();
			};

		// Cull groups are kept while nothing they were built from changed: the same scene, synced once
		// since (so its change list covers everything), no created or removed primitive, no change but
		// the moves above, no static caster due to settle, and no new submit-cache epoch. Otherwise this
		// submit rebuilds them.
		m_CullGroupsSubmitted = true;
		const bool cullGroupsCurrent = m_CullGroupsValid
			&& m_CullGroupsScene == renderScene.Raw()
			&& m_CullGroupsSceneGeneration == sceneGeneration
			&& m_CullGroupsSceneFrame + 1 == sceneFrame
			&& m_CullGroupsSubmitEpoch == m_ProxySubmitCacheEpoch
			&& renderScene->GetRemovedPrimitives().empty()
			&& sceneFrame < m_NextStaticCasterFrame
			&& movesPreserveGroups();
		m_CullGroupsFrozen = m_UseGPUCullGroups && cullGroupsCurrent;
		if (!m_CullGroupsFrozen)
		{
			ClearCullGroups();
			m_ShadowCastersHaveDrawDistance = false;
			m_CullGroupsValid = m_UseGPUCullGroups;
		}
		m_CullGroupsScene = renderScene.Raw();
		m_CullGroupsSceneGeneration = sceneGeneration;
		m_CullGroupsSceneFrame = sceneFrame;
		m_CullGroupsSubmitEpoch = m_ProxySubmitCacheEpoch;
		// Recomputed by this submit from the casters still moving or settling (a rebuild reset it above).
		m_NextStaticCasterFrame = std::numeric_limits<uint32_t>::max();

		// With the groups kept, a proxy whose every instance is in them needs nothing from the CPU this
		// frame. A selected one still draws an outline. Moving proxies refresh the settlement
		// deadline below even when the GPU handles all their visibility tests.
		auto coveredByCullGroups = [sceneFrame](const StaticMeshRenderProxy& proxy)
			{
				// A skinned proxy's rigged submeshes are never in the groups: they draw from the skinning pass's
				// output through the CPU path, so they are submitted every frame.
				if (proxy.Selected || proxy.IsSkinned() || proxy.SubmeshInstances.empty())
					return false;
				if (sceneFrame - proxy.LastMovedFrame < StaticShadowCasterStableFrames)
					return false;

				return std::all_of(proxy.SubmeshInstances.begin(), proxy.SubmeshInstances.end(),
					[](const GPUSceneInstanceRef& instanceRef) { return instanceRef.InstanceID != InvalidGPUSceneInstanceID; });
			};

		for (const StaticMeshRenderProxy* proxy : renderScene->GetStaticMeshProxies())
		{
			if (!proxy || !proxy->Visible || !proxy->StaticMesh || !proxy->MeshSource)
				continue;
			if (m_CullGroupsFrozen && coveredByCullGroups(*proxy))
				continue;

			SubmitStaticMeshProxy(*proxy);
		}
	}

	void SceneRenderer::SubmitStaticMeshProxy(const StaticMeshRenderProxy& proxy)
	{
		SubmitStaticMeshInternal(proxy.StaticMesh, proxy.MeshSource, proxy.MaterialTable, proxy.WorldTransform, nullptr, proxy.Selected, &proxy);
	}

	void SceneRenderer::SubmitStaticMesh(
		Ref<StaticMesh>    staticMesh,
		Ref<MeshSource>    meshSource,
		Ref<MaterialTable> materialTable,
		const glm::mat4& transform,
		Ref<Material>      overrideMaterial)
	{
		SubmitStaticMeshInternal(staticMesh, meshSource, materialTable, transform, overrideMaterial, false);
	}

	void SceneRenderer::SubmitSelectedStaticMesh(
		Ref<StaticMesh>    staticMesh,
		Ref<MeshSource>    meshSource,
		Ref<MaterialTable> materialTable,
		const glm::mat4& transform,
		Ref<Material>      overrideMaterial)
	{
		SubmitStaticMeshInternal(staticMesh, meshSource, materialTable, transform, overrideMaterial, true);
	}

	bool SceneRenderer::IsMainViewVisible(const BoundingSphere& bounds) const
	{
		if (!m_Options.EnableFrustumCulling || !m_Options.EnableMainViewCulling)
			return true;

		return m_SceneData.CameraFrustum.IsSphereVisible(bounds);
	}

	float SceneRenderer::GetMaxDrawDistance(const MeshSource& meshSource) const
	{
		return meshSource.IgnoresGlobalDrawDistance() ? 0.0f : m_Options.MaxDrawDistance;
	}

	uint32_t SceneRenderer::SelectStaticMeshLOD(const MeshSource& meshSource, uint32_t submeshIndex, const BoundingSphere& bounds) const
	{
		if (!m_Options.EnableMeshLODs)
			return 0;

		const uint32_t lodCount = meshSource.GetSubmeshLODCount(submeshIndex);
		if (lodCount <= 1)
			return 0;

		// Distance from the camera to the bounding-sphere surface, measured in
		// radii: a large object keeps its detail further out than a small one at
		// the same world distance. MeshLODDistanceScale > 1 pushes every switch
		// further away (more detail), < 1 pulls it closer (more aggressive).
		const float radius = glm::max(bounds.Radius, 0.001f);
		const float distance = glm::max(glm::distance(m_SceneData.CameraPosition, bounds.Center) - radius, 0.0f);
		const float lodMetric = distance / (radius * m_Options.MeshLODDistanceScale);

		uint32_t selectedLOD = 0;
		for (uint32_t lodIndex = 1; lodIndex < lodCount; lodIndex++)
		{
			if (lodMetric < meshSource.GetSubmeshLOD(submeshIndex, lodIndex).DistanceMultiplier)
				break;
			selectedLOD = lodIndex;
		}
		return selectedLOD;
	}

	void SceneRenderer::ApplyCoarseFragmentShadingRate()
	{
		if (!m_Options.EnableVariableRateShading || !Renderer::SupportsVariableRateShading())
			return;

		Renderer::SetFragmentShadingRate(m_CommandBuffer, FragmentShadingRate::Rate2x2);
	}

	bool SceneRenderer::ShouldCullTinyDirectionalShadowCaster(const BoundingSphere& bounds, uint32_t cascade) const
	{
		if (cascade < 2)
			return false;

		const float radius = glm::max(bounds.Radius, 0.001f);
		const float distance = glm::max(glm::distance(m_SceneData.CameraPosition, bounds.Center) - radius, 0.001f);
		const float fovRadians = glm::radians(glm::clamp(m_SceneData.SceneCamera.FOV, 1.0f, 179.0f));
		const float viewportHeight = (float)glm::max(m_OutputViewportHeight, 1u);
		const float pixelsPerRadian = viewportHeight * 0.5f / glm::max(std::tan(fovRadians * 0.5f), 0.001f);
		const float projectedRadiusPixels = (radius / distance) * pixelsPerRadian;
		const float minShadowRadiusPixels = cascade >= 3 ? 1.25f : 0.75f;
		return projectedRadiusPixels < minShadowRadiusPixels;
	}

	uint32_t SceneRenderer::GetDirectionalShadowCascadeMask(const BoundingSphere& bounds) const
	{
		if (m_ShadowCascadeFrustumCount == 0)
			return 0;

		if (!m_Options.EnableShadowCulling)
			return (1u << m_ShadowCascadeFrustumCount) - 1u;

		uint32_t cascadeMask = 0;
		for (uint32_t cascade = 0; cascade < m_ShadowCascadeFrustumCount; cascade++)
		{
			if (!m_ShadowCascadeFrustums[cascade].IsSphereVisible(bounds))
				continue;
			if (ShouldCullTinyDirectionalShadowCaster(bounds, cascade))
				continue;
			cascadeMask |= 1u << cascade;
		}

		return cascadeMask;
	}

	bool SceneRenderer::IsSpotShadowCasterVisible(const BoundingSphere& bounds) const
	{
		if (m_SpotShadowFrustumCount == 0)
			return false;

		if (!m_Options.EnableShadowCulling)
			return true;

		for (uint32_t shadowIndex = 0; shadowIndex < m_SpotShadowFrustumCount; shadowIndex++)
		{
			if (m_SpotShadowFrustums[shadowIndex].IsSphereVisible(bounds))
				return true;
		}

		return false;
	}

	void SceneRenderer::BuildSortedDrawCommandOrder(const DrawCommandList& drawList, DrawCommandOrder& drawOrder, uint64_t& orderCacheHash) const
	{
		// Order-independent fingerprint of the draw-list key set. MeshKey's hash
		// covers every sort input (pipeline/shader/material/mesh sort keys), so
		// an unchanged fingerprint means an unchanged sorted order — reuse last
		// frame's DrawOrder instead of re-sorting each pass every frame.
		uint64_t hashSum = 0;
		uint64_t hashXor = 0;
		for (const auto& [key, dc] : drawList)
		{
			const uint64_t keyHash = (uint64_t)MeshKeyHasher{}(key);
			hashSum += keyHash;
			hashXor ^= keyHash;
		}
		const uint64_t fingerprint = hashSum ^ (hashXor * 0x9E3779B97F4A7C15ull) ^ ((uint64_t)drawList.size() << 48);

		if (fingerprint == orderCacheHash && drawOrder.size() == drawList.size())
			return;
		orderCacheHash = fingerprint;

		drawOrder.clear();
		drawOrder.reserve(drawList.size());

		for (const auto& [key, dc] : drawList)
			drawOrder.push_back(key);

		std::sort(drawOrder.begin(), drawOrder.end(), [&](const MeshKey& lhsKey, const MeshKey& rhsKey)
			{
				const StaticDrawCommand& lhs = drawList.at(lhsKey);
				const StaticDrawCommand& rhs = drawList.at(rhsKey);

				if (lhs.PipelineSortKey != rhs.PipelineSortKey) return lhs.PipelineSortKey < rhs.PipelineSortKey;
				if (lhs.ShaderSortKey != rhs.ShaderSortKey) return lhs.ShaderSortKey < rhs.ShaderSortKey;
				if (lhs.MaterialSortKey != rhs.MaterialSortKey) return lhs.MaterialSortKey < rhs.MaterialSortKey;
				if (lhs.MeshSortKey != rhs.MeshSortKey) return lhs.MeshSortKey < rhs.MeshSortKey;
				return lhsKey < rhsKey;
			});
	}

	SceneRenderer::MeshPassState& SceneRenderer::GetMeshPass(MeshPassType passType)
	{
		const size_t passIndex = static_cast<size_t>(passType);
		LUX_CORE_ASSERT(passIndex < m_MeshPasses.size(), "Invalid mesh pass type");
		return m_MeshPasses[passIndex];
	}

	const SceneRenderer::MeshPassState& SceneRenderer::GetMeshPass(MeshPassType passType) const
	{
		const size_t passIndex = static_cast<size_t>(passType);
		LUX_CORE_ASSERT(passIndex < m_MeshPasses.size(), "Invalid mesh pass type");
		return m_MeshPasses[passIndex];
	}

	GPUTextureIndex SceneRenderer::ResolveTransientGPUTextureIndex(const GPUTextureSlot& slot)
	{
		if (!slot.Handle)
			return InvalidGPUTextureIndex;

		auto [it, inserted] = m_TransientGPUTextureIndexBySlot.try_emplace(slot, InvalidGPUTextureIndex);
		if (inserted || it->second == InvalidGPUTextureIndex)
		{
			it->second = (GPUTextureIndex)m_TransientGPUTextureSlots.size();
			m_TransientGPUTextureSlots.push_back(slot);
			m_NextTransientGPUTextureIndex = (GPUTextureIndex)m_TransientGPUTextureSlots.size();
		}

		return EncodeTransientGPUTextureIndex(it->second);
	}

	RenderMaterialID SceneRenderer::GetOrCreateTransientRenderMaterialID(
		AssetHandle materialHandle,
		const Ref<MaterialAsset>& materialAsset,
		const Ref<Material>& overrideMaterial,
		bool transparent)
	{
		if (!materialHandle && !materialAsset && !overrideMaterial)
			return InvalidRenderMaterialID;

		constexpr uint64_t assetMaterialKeySeed = 0x4c55584d41544153ull;
		constexpr uint64_t overrideMaterialKeySeed = 0x4c55584d41544f56ull;
		uint64_t materialKey = 0;

		if (overrideMaterial)
		{
			materialKey = HashCombine(overrideMaterialKeySeed, SortKeyFromRef(overrideMaterial.Raw()));
		}
		else
		{
			AssetHandle resolvedHandle = materialHandle;
			if (!resolvedHandle && materialAsset)
				resolvedHandle = materialAsset->Handle;

			materialKey = resolvedHandle
				? HashCombine(assetMaterialKeySeed, (uint64_t)resolvedHandle)
				: HashCombine(assetMaterialKeySeed, SortKeyFromRef(materialAsset.Raw()));
		}

		auto materialIt = m_TransientGPUMaterialIndexByKey.find(materialKey);
		if (materialIt != m_TransientGPUMaterialIndexByKey.end())
			return EncodeTransientRenderMaterialIndex(materialIt->second);

		GPUMaterialBuildInput input;
		input.MaterialHandle = materialHandle ? materialHandle : (materialAsset ? materialAsset->Handle : AssetHandle(0));
		input.MaterialAsset = materialAsset;
		input.OverrideMaterial = overrideMaterial;
		input.Transparent = transparent;

		GPUMaterialData materialData = MaterialScene::BuildGPUMaterialData(
			input,
			[this](const GPUTextureSlot& slot) { return ResolveTransientGPUTextureIndex(slot); });

		const uint32_t transientMaterialIndex = (uint32_t)m_TransientGPUMaterials.size();
		materialData.Metadata.z = EncodeTransientRenderMaterialIndex(transientMaterialIndex);
		m_TransientGPUMaterialIndexByKey[materialKey] = transientMaterialIndex;
		m_TransientGPUMaterials.push_back(materialData);
		return EncodeTransientRenderMaterialIndex(transientMaterialIndex);
	}

	SceneRenderer::StaticDrawCommand& SceneRenderer::SubmitMeshPassDraw(MeshPassType passType,
		const MeshKey& key,
		const Ref<StaticMesh>& staticMesh,
		const Ref<MeshSource>& meshSource,
		const Ref<MaterialTable>& materialTable,
		uint32_t submeshIndex,
		uint32_t lodIndex,
		AssetHandle materialHandle,
		const Ref<Material>& overrideMaterial,
		uint64_t pipelineSortKey,
		uint64_t shaderSortKey,
		uint64_t materialSortKey,
		uint64_t meshSortKey)
	{
		// Most instances share a key already drawn this frame: they only add to its count, and the
		// command (from the key's first instance) is not looked up again.
		MeshPassState& pass = GetMeshPass(passType);
		auto [drawIt, inserted] = pass.DrawList.try_emplace(key);
		if (!inserted)
		{
			drawIt->second.InstanceCount++;
			return drawIt->second;
		}

		// Procedural meshes can deliberately omit meshlets. Decide once per new bucket,
		// including GPU cull groups, before any depth, colour or shadow pass is recorded.
		if (m_Options.EnableMeshShaders && !m_RequiresIndexedGeometry
			&& (passType == MeshPassType::DepthPrepass || passType == MeshPassType::Opaque || passType == MeshPassType::ShadowDepth))
		{
			m_RequiresIndexedGeometry = !meshSource || !meshSource->HasMeshlets()
				|| meshSource->GetSubmeshLOD(submeshIndex, lodIndex).MeshletCount == 0;
		}

		MeshDrawCommandCacheKey cacheKey;
		cacheKey.PassType = passType;
		cacheKey.Key = key;
		cacheKey.StaticMeshPtr = SortKeyFromRef(staticMesh.Raw());
		cacheKey.MeshSourcePtr = SortKeyFromRef(meshSource.Raw());
		cacheKey.MaterialTablePtr = SortKeyFromRef(materialTable.Raw());
		cacheKey.OverrideMaterialPtr = SortKeyFromRef(overrideMaterial.Raw());
		cacheKey.PipelineSortKey = pipelineSortKey;
		cacheKey.ShaderSortKey = shaderSortKey;
		cacheKey.MaterialSortKey = materialSortKey;
		cacheKey.MeshSortKey = meshSortKey;

		auto cacheIt = m_MeshDrawCommandCache.find(cacheKey);
		if (cacheIt == m_MeshDrawCommandCache.end())
		{
			CachedStaticDrawCommand cachedCommand;
			cachedCommand.Command.StaticMesh = staticMesh;
			cachedCommand.Command.MeshSource = meshSource;
			cachedCommand.Command.SubmeshIndex = submeshIndex;
			cachedCommand.Command.LODIndex = lodIndex;
			cachedCommand.Command.MaterialHandle = materialHandle;
			cachedCommand.Command.MaterialTable = materialTable;
			cachedCommand.Command.OverrideMaterial = overrideMaterial;
			cachedCommand.Command.PipelineSortKey = pipelineSortKey;
			cachedCommand.Command.ShaderSortKey = shaderSortKey;
			cachedCommand.Command.MaterialSortKey = materialSortKey;
			cachedCommand.Command.MeshSortKey = meshSortKey;
			cachedCommand.LastUsedFrame = m_MeshDrawCommandCacheFrame;
			cacheIt = m_MeshDrawCommandCache.emplace(cacheKey, std::move(cachedCommand)).first;
		}
		else
		{
			cacheIt->second.LastUsedFrame = m_MeshDrawCommandCacheFrame;
		}

		drawIt->second = cacheIt->second.Command;
		drawIt->second.InstanceCount = 1;
		return drawIt->second;
	}

	SceneRenderer::TransformMapData& SceneRenderer::GetMeshTransformBucket(const MeshKey& key)
	{
		auto [it, inserted] = m_MeshTransformMap.try_emplace(key);
		if (inserted && !m_ObjectIndexVectorPool.empty())
		{
			it->second.ObjectIndices = std::move(m_ObjectIndexVectorPool.back());
			m_ObjectIndexVectorPool.pop_back();
		}

		return it->second;
	}

	SceneRenderer::ShadowTransformMapData& SceneRenderer::GetShadowTransformBucket(const MeshKey& key)
	{
		auto [it, inserted] = m_ShadowMeshTransformMap.try_emplace(key);
		if (inserted)
		{
			auto takePooled = [this](std::vector<uint32_t>& objectIndices)
				{
					if (m_ObjectIndexVectorPool.empty())
						return;

					objectIndices = std::move(m_ObjectIndexVectorPool.back());
					m_ObjectIndexVectorPool.pop_back();
				};

			for (TransformMapData& cascade : it->second.Cascades)
				takePooled(cascade.ObjectIndices);
			takePooled(it->second.Spot.ObjectIndices);
		}

		return it->second;
	}

	void SceneRenderer::ClearFrameMeshPasses()
	{
		m_RequiresIndexedGeometry = false;
		m_SkinnedMeshes.clear();
		m_SkinPaletteData.clear();
		m_SkinnedMeshIndex.clear();
		m_SkinnedCullRecords.clear();
		m_SkinnedVertexTotal = 0;
		m_SkinFrame++;
		// A mesh's skinning pass goes when nothing has used it for a while (it keeps the mesh's buffers alive).
		for (auto it = m_SkinMeshPasses.begin(); it != m_SkinMeshPasses.end();)
		{
			if (m_SkinFrame - it->second.LastUsedFrame > 240)
				it = m_SkinMeshPasses.erase(it);
			else
				++it;
		}

		m_TransientGPUSceneInstances.clear();
		m_TransientGPUMaterials.clear();
		m_TransientGPUMaterialIndexByKey.clear();
		m_TransientGPUTextureSlots.clear();
		m_TransientGPUTextureIndexBySlot.clear();
		m_NextTransientGPUTextureIndex = 0;

		// The buckets are rebuilt every frame; their vectors go to the pool so next frame's buckets
		// reuse the capacity. The pool never holds more vectors than the most buckets one frame had.
		auto recycle = [this](std::vector<uint32_t>& objectIndices)
			{
				if (objectIndices.capacity() == 0)
					return;

				objectIndices.clear();
				m_ObjectIndexVectorPool.push_back(std::move(objectIndices));
			};
		for (auto& [key, tmd] : m_MeshTransformMap)
			recycle(tmd.ObjectIndices);
		for (auto& [key, shadowTmd] : m_ShadowMeshTransformMap)
		{
			for (TransformMapData& cascade : shadowTmd.Cascades)
				recycle(cascade.ObjectIndices);
			recycle(shadowTmd.Spot.ObjectIndices);
		}
		m_MeshTransformMap.clear();
		m_ShadowMeshTransformMap.clear();

		for (MeshPassState& pass : m_MeshPasses)
		{
			pass.DrawList.clear();
			// DrawOrder is intentionally retained: BuildSortedDrawCommandOrder
			// reuses it when the rebuilt DrawList has the same key set (stale
			// keys are harmless — every consumer looks keys up with find()).
		}

		m_MeshCullDrawCount = 0;
		m_EarlyCullDrawCount = 0;
		m_ShadowCullDrawCount = 0;
		PruneMeshDrawCommandCache();
	}

	void SceneRenderer::PruneMeshDrawCommandCache()
	{
		for (auto it = m_MeshDrawCommandCache.begin(); it != m_MeshDrawCommandCache.end();)
		{
			if (m_MeshDrawCommandCacheFrame - it->second.LastUsedFrame > MeshDrawCommandCacheRetireAge)
				it = m_MeshDrawCommandCache.erase(it);
			else
				++it;
		}
	}

	bool SceneRenderer::UpdateShadowCasterMotion(uint32_t sceneInstanceIndex, const GPUSceneInstanceData* instanceData)
	{
		if (!instanceData || IsTransientGPUSceneInstanceIndex(sceneInstanceIndex))
			return true;

		if (sceneInstanceIndex >= m_ShadowCasterMotion.size())
			m_ShadowCasterMotion.resize((size_t)sceneInstanceIndex + 1);

		ShadowCasterMotionState& state = m_ShadowCasterMotion[sceneInstanceIndex];
		if (!state.Tracked || std::memcmp(state.TransformRows, instanceData->TransformRows, sizeof(state.TransformRows)) != 0)
		{
			std::memcpy(state.TransformRows, instanceData->TransformRows, sizeof(state.TransformRows));
			state.Tracked = true;
			state.StableFrames = 0;
		}
		else
		{
			state.StableFrames = glm::min(state.StableFrames + 1u, StaticShadowCasterStableFrames);
		}

		state.LastTouchedFrame = m_ShadowMotionFrameIndex;
		return state.StableFrames < StaticShadowCasterStableFrames;
	}

	bool SceneRenderer::IsShadowCasterStatic(uint32_t sceneInstanceIndex) const
	{
		if (IsTransientGPUSceneInstanceIndex(sceneInstanceIndex))
			return false;

		return sceneInstanceIndex < m_ShadowCasterMotion.size()
			&& m_ShadowCasterMotion[sceneInstanceIndex].Tracked
			&& m_ShadowCasterMotion[sceneInstanceIndex].StableFrames >= StaticShadowCasterStableFrames;
	}

	void SceneRenderer::CalculateShadowCasterHashes(uint64_t& outStaticDirectionalHash, uint64_t& outDynamicDirectionalHash, uint64_t& outStaticSpotHash, uint64_t& outDynamicSpotHash) const
	{
		outStaticDirectionalHash = 1469598103934665603ull;
		outDynamicDirectionalHash = 1469598103934665603ull;
		outStaticSpotHash = 1469598103934665603ull;
		outDynamicSpotHash = 1469598103934665603ull;
		auto resolveInstanceData = [this](uint32_t sceneInstanceIndex) -> const GPUSceneInstanceData*
			{
				if (IsTransientGPUSceneInstanceIndex(sceneInstanceIndex))
				{
					const uint32_t transientIndex = DecodeTransientGPUSceneInstanceIndex(sceneInstanceIndex);
					return transientIndex < m_TransientGPUSceneInstances.size()
						? &m_TransientGPUSceneInstances[transientIndex]
						: nullptr;
				}

				if (!m_SubmittedRenderScene)
					return nullptr;

				const auto& instances = m_SubmittedRenderScene->GetGPUScene().GetInstances();
				return sceneInstanceIndex < instances.size() ? &instances[sceneInstanceIndex] : nullptr;
			};

		const MeshPassState& shadowPass = GetMeshPass(MeshPassType::ShadowDepth);
		for (const MeshKey& key : shadowPass.DrawOrder)
		{
			const auto drawIt = shadowPass.DrawList.find(key);
			const auto transformIt = m_ShadowMeshTransformMap.find(key);
			if (drawIt == shadowPass.DrawList.end() || transformIt == m_ShadowMeshTransformMap.end())
				continue;

			const StaticDrawCommand& dc = drawIt->second;
			auto hashShadowBucket = [&](uint64_t& hash, const TransformMapData& tmd, uint32_t bucketIndex)
			{
				if (tmd.ObjectIndices.empty())
					return;

				hash = HashCombine(hash, (uint64_t)key.MeshHandle);
				hash = HashCombine(hash, (uint64_t)key.MaterialHandle);
				hash = HashCombine(hash, key.SubmeshIndex);
				hash = HashCombine(hash, key.LODIndex);
				hash = HashCombine(hash, dc.MeshSortKey);
				hash = HashCombine(hash, dc.MaterialSortKey);
				// An alpha-tested caster's shadow follows its material (alpha texture, cutoff).
				hash = HashCombine(hash, key.AlphaMasked ? m_ProxySubmitCacheMaterialRevision : 0u);
				hash = HashCombine(hash, bucketIndex);
				hash = HashCombine(hash, tmd.ObjectIndices.size());
				// A skinned caster moves with its pose, not only its transform.
				hash = HashCombine(hash, dc.SkinPoseHash);

				for (uint32_t sceneInstanceIndex : tmd.ObjectIndices)
				{
					const GPUSceneInstanceData* instanceData = resolveInstanceData(sceneInstanceIndex);
					if (!instanceData)
						continue;

					// The CPU shadow path must redraw wind even when the transform is unchanged.
					if ((GetGPUSceneInstanceFlags(*instanceData) & static_cast<uint32_t>(GPUSceneInstanceFlags::Sways)) != 0)
						hash = HashCombine(hash, m_ShadowMotionFrameIndex);

					// The rows' bits 64 at a time: the hash is only compared with last frame's.
					uint64_t rowBits[6];
					static_assert(sizeof(rowBits) == sizeof(instanceData->TransformRows));
					std::memcpy(rowBits, instanceData->TransformRows, sizeof(rowBits));
					for (uint64_t bits : rowBits)
						hash = HashCombine(hash, bits);
				}
			};

			uint64_t& directionalHash = key.StaticShadowCaster ? outStaticDirectionalHash : outDynamicDirectionalHash;
			for (uint32_t cascade = 0; cascade < ShadowCascadeCount; cascade++)
				hashShadowBucket(directionalHash, transformIt->second.Cascades[cascade], cascade);

			uint64_t& spotHash = key.StaticShadowCaster ? outStaticSpotHash : outDynamicSpotHash;
			hashShadowBucket(spotHash, transformIt->second.Spot, 0);
		}
	}

	SceneRenderer::SubmeshSubmitData SceneRenderer::BuildSubmeshSubmitData(const Ref<StaticMesh>& staticMesh,
		const Ref<MeshSource>& meshSource,
		const Ref<MaterialTable>& materialTable,
		const Ref<Material>& overrideMaterial,
		uint32_t submeshIndex)
	{
		const Submesh& submesh = meshSource->GetSubmeshes()[submeshIndex];
		SubmeshSubmitData data;

		// Resolve material handle
		data.OverrideMaterial = overrideMaterial;
		const bool hasExplicitOverrideMaterial = overrideMaterial != nullptr;
		if (!data.OverrideMaterial)
		{
			data.MaterialHandle = ResolveStaticMeshMaterialHandle(materialTable, staticMesh, meshSource, submesh.MaterialIndex);

			if (data.MaterialHandle)
				data.MaterialAsset = AssetManager::GetAsset<MaterialAsset>(data.MaterialHandle);

			if (!data.MaterialAsset)
				data.OverrideMaterial = Renderer::GetDefaultWhiteMaterial();
		}

		LUX_CORE_ASSERT(data.OverrideMaterial || data.MaterialAsset, "No material found for submesh {}", submeshIndex);

		const bool missingMaterialAsset = !hasExplicitOverrideMaterial && data.MaterialHandle && !data.MaterialAsset;
		data.Transparent = data.MaterialAsset ? data.MaterialAsset->IsTransparent() : (data.OverrideMaterial && data.OverrideMaterial->GetFlag(MaterialFlag::Blend));
		data.MaterialSceneOverride = missingMaterialAsset ? nullptr : data.OverrideMaterial;

		data.MeshKeyHandle = GetStaticMeshKeyHandle(staticMesh);
		data.KeyMaterialHandle = data.OverrideMaterial
			? AssetHandle((uint64_t)data.OverrideMaterial.Raw())
			: data.MaterialHandle;
		const Ref<Material> sortMaterial = data.OverrideMaterial
			? data.OverrideMaterial
			: (data.MaterialAsset ? data.MaterialAsset->GetMaterial() : Renderer::GetDefaultWhiteMaterial());
		data.MeshSortKey = (uint64_t)data.MeshKeyHandle;
		// The transparent pass draws in sort order without a depth sort, so this key fixes the blend
		// order of overlapping glass. A material asset sorts by its handle: a heap address changes
		// with async load order, and the image would change from run to run.
		data.MaterialSortKey = data.MaterialHandle
			? static_cast<uint64_t>(data.MaterialHandle)
			: (sortMaterial ? SortKeyFromRef(sortMaterial.Raw()) : static_cast<uint64_t>(data.KeyMaterialHandle));
		const Ref<Shader> sortShader = sortMaterial ? sortMaterial->GetShader() : nullptr;
		data.ShaderSortKey = sortShader ? SortKeyFromRef(sortShader.Raw()) : 0;

		data.CastsShadows = data.OverrideMaterial
			? true // override materials always cast shadows
			: (data.MaterialAsset && data.MaterialAsset->IsShadowCasting());

		// From what the instance's GPU material row is built from, so the bucket and the row agree.
		const GPUMaterialRasterState rasterState = MaterialScene::ResolveRasterState(data.MaterialAsset, data.MaterialSceneOverride, data.Transparent);
		data.TwoSided = rasterState.TwoSided;
		data.AlphaMasked = rasterState.AlphaMasked;
		return data;
	}

	const SceneRenderer::ProxySubmitCacheEntry& SceneRenderer::GetProxySubmitData(const StaticMeshRenderProxy& proxy)
	{
		if (proxy.PrimitiveID >= m_ProxySubmitCache.size())
			m_ProxySubmitCache.resize((size_t)proxy.PrimitiveID + 1);

		ProxySubmitCacheEntry& entry = m_ProxySubmitCache[proxy.PrimitiveID];
		if (entry.Epoch == m_ProxySubmitCacheEpoch && entry.ProxyRevision == proxy.Revision && entry.EntityID == proxy.EntityID)
			return entry;

		entry.Epoch = m_ProxySubmitCacheEpoch;
		entry.ProxyRevision = proxy.Revision;
		entry.EntityID = proxy.EntityID;
		entry.Submeshes.clear();
		entry.Submeshes.reserve(proxy.SubmeshInstances.size());
		const size_t submeshCount = proxy.MeshSource ? proxy.MeshSource->GetSubmeshes().size() : 0;
		for (const GPUSceneInstanceRef& instanceRef : proxy.SubmeshInstances)
		{
			const uint32_t submeshIndex = GetGPUSceneSubmeshIndex(instanceRef.Data);
			entry.Submeshes.push_back(submeshIndex < submeshCount
				? BuildSubmeshSubmitData(proxy.StaticMesh, proxy.MeshSource, proxy.MaterialTable, nullptr, submeshIndex)
				: SubmeshSubmitData{});
		}

		return entry;
	}

	const SceneRenderer::PassSortKeys& SceneRenderer::GetPassSortKeys()
	{
		// The pass materials and pipelines do not change within a frame.
		if (m_PassSortKeys.Frame == m_MeshDrawCommandCacheFrame)
			return m_PassSortKeys;

		PassSortKeys& keys = m_PassSortKeys;
		keys.Frame = m_MeshDrawCommandCacheFrame;
		keys.GeometryPipeline = SortKeyFromRef(m_GeometryPipeline.Raw());
		keys.GeometryTwoSidedPipeline = SortKeyFromRef(m_GeometryTwoSidedPipeline.Raw());
		keys.GeometryMirroredPipeline = SortKeyFromRef(m_GeometryMirroredPipeline.Raw());
		keys.GeometryTwoSidedMirroredPipeline = SortKeyFromRef(m_GeometryTwoSidedMirroredPipeline.Raw());
		keys.TransparentGeometryPipeline = SortKeyFromRef(m_TransparentGeometryPipeline.Raw());
		keys.PreDepthPipeline = SortKeyFromRef(m_PreDepthPass->GetPipeline().Raw());
		keys.PreDepthTwoSidedPipeline = SortKeyFromRef(m_PreDepthVariants.TwoSided.Raw());
		keys.PreDepthMirroredPipeline = SortKeyFromRef(m_PreDepthVariants.Mirrored.Raw());
		keys.PreDepthMaskedPipeline = m_PreDepthVariants.Masked ? SortKeyFromRef(m_PreDepthVariants.Masked->GetPipeline().Raw()) : 0;
		keys.PreDepthMaskedTwoSidedPipeline = SortKeyFromRef(m_PreDepthVariants.MaskedTwoSided.Raw());
		keys.PreDepthMaskedMirroredPipeline = SortKeyFromRef(m_PreDepthVariants.MaskedMirrored.Raw());
		keys.PreDepthShader = m_PreDepthMaterial && m_PreDepthMaterial->GetShader()
			? SortKeyFromRef(m_PreDepthMaterial->GetShader().Raw()) : 0;
		keys.PreDepthMaterial = SortKeyFromRef(m_PreDepthMaterial.Raw());
		keys.SelectedPipeline = m_SelectedGeometryPass ? SortKeyFromRef(m_SelectedGeometryPass->GetPipeline().Raw()) : 0;
		keys.SelectedShader = m_SelectedGeometryMaterial && m_SelectedGeometryMaterial->GetShader()
			? SortKeyFromRef(m_SelectedGeometryMaterial->GetShader().Raw()) : 0;
		keys.SelectedMaterial = SortKeyFromRef(m_SelectedGeometryMaterial.Raw());
		keys.WireframePipeline = m_GeometryWireframePass ? SortKeyFromRef(m_GeometryWireframePass->GetPipeline().Raw()) : 0;
		keys.WireframeShader = m_WireframeMaterial && m_WireframeMaterial->GetShader()
			? SortKeyFromRef(m_WireframeMaterial->GetShader().Raw()) : 0;
		keys.WireframeMaterial = SortKeyFromRef(m_WireframeMaterial.Raw());
		keys.ShadowPipeline = m_ShadowMapPass ? SortKeyFromRef(m_ShadowMapPass->GetPipeline().Raw()) : 0;
		keys.ShadowMaskedPipeline = m_ShadowMapMaskedPass ? SortKeyFromRef(m_ShadowMapMaskedPass->GetPipeline().Raw()) : 0;
		keys.ShadowShader = m_ShadowPassMaterial && m_ShadowPassMaterial->GetShader()
			? SortKeyFromRef(m_ShadowPassMaterial->GetShader().Raw()) : 0;
		keys.ShadowMaterial = SortKeyFromRef(m_ShadowPassMaterial.Raw());
		return keys;
	}

	uint64_t SceneRenderer::GetPreDepthPipelineSortKey(const PassSortKeys& keys, const MeshKey& key)
	{
		if (key.AlphaMasked)
			return key.TwoSided ? keys.PreDepthMaskedTwoSidedPipeline : (key.Mirrored ? keys.PreDepthMaskedMirroredPipeline : keys.PreDepthMaskedPipeline);
		return key.TwoSided ? keys.PreDepthTwoSidedPipeline : (key.Mirrored ? keys.PreDepthMirroredPipeline : keys.PreDepthPipeline);
	}

	uint64_t SceneRenderer::GetGeometryPipelineSortKey(const PassSortKeys& keys, const MeshKey& key)
	{
		if (key.TwoSided)
			return key.Mirrored ? keys.GeometryTwoSidedMirroredPipeline : keys.GeometryTwoSidedPipeline;
		return key.Mirrored ? keys.GeometryMirroredPipeline : keys.GeometryPipeline;
	}

	bool SceneRenderer::CanUseGPUCullGroups() const
	{
		return m_Options.EnableGPUDrivenRendering && m_MeshCullingPass && m_MeshEarlyCullingPass && m_ShadowCullingPass;
	}

	void SceneRenderer::AddToCullGroup(const SubmeshSubmitData& data, const Ref<StaticMesh>& staticMesh, const Ref<MeshSource>& meshSource,
		const Ref<MaterialTable>& materialTable, uint32_t submeshIndex, uint32_t sceneInstanceIndex, bool staticCaster, bool mirrored)
	{
		// Transparent draws bind their material, so they group by material key as the CPU path does.
		MeshKey key{ data.MeshKeyHandle, data.Transparent ? data.KeyMaterialHandle : AssetHandle(0), submeshIndex, 0, false, false };
		key.GPUCullGroup = true;
		key.TwoSided = data.TwoSided;
		key.AlphaMasked = data.AlphaMasked && !data.Transparent;
		key.Mirrored = mirrored;

		auto [it, inserted] = m_CullGroups.try_emplace(key);
		CullGroup& group = it->second;
		if (inserted)
		{
			group.Key = key;
			group.StaticMesh = staticMesh;
			group.MeshSource = meshSource;
			group.SubmeshIndex = submeshIndex;
			group.Transparent = data.Transparent;
			group.MeshSortKey = data.MeshSortKey;
			if (data.Transparent)
			{
				group.MaterialTable = materialTable;
				group.MaterialHandle = data.MaterialHandle;
				group.OverrideMaterial = data.OverrideMaterial;
				group.ShaderSortKey = data.ShaderSortKey;
				group.MaterialSortKey = data.MaterialSortKey;
			}
		}

		group.ObjectIndices.push_back(sceneInstanceIndex);

		if (!data.CastsShadows)
			return;

		MeshKey shadowKey{ data.MeshKeyHandle, 0, submeshIndex, 0, false, staticCaster };
		shadowKey.GPUCullGroup = true;
		shadowKey.AlphaMasked = data.AlphaMasked;
		auto [shadowIt, shadowInserted] = m_ShadowCullGroups.try_emplace(shadowKey);
		ShadowCullGroup& shadowGroup = shadowIt->second;
		if (shadowInserted)
		{
			shadowGroup.Key = shadowKey;
			shadowGroup.StaticMesh = staticMesh;
			shadowGroup.MeshSource = meshSource;
			shadowGroup.MeshSortKey = data.MeshSortKey;
			shadowGroup.SubmeshIndex = submeshIndex;
		}

		shadowGroup.ObjectIndices.push_back(sceneInstanceIndex);
		if (!staticCaster)
			return;

		// Order-independent: the sum over the static casters' rows. An alpha-tested caster's shadow also
		// follows its material (alpha texture, cutoff); a material edit rebuilds the groups.
		const uint64_t casterKey = (uint64_t)sceneInstanceIndex + 1u;
		m_ShadowStaticCasterSetHash += MixHash(data.AlphaMasked ? HashCombine(casterKey, m_ProxySubmitCacheMaterialRevision) : casterKey);
	}

	void SceneRenderer::ClearCullGroups()
	{
		m_CullGroups.clear();
		m_ShadowCullGroups.clear();
		m_ShadowCullGroupPrimitives.clear();
		m_CullGroupPrimitiveMirroring.clear();
		m_NextStaticCasterFrame = std::numeric_limits<uint32_t>::max();
		m_ShadowStaticCasterSetHash = 0;
		m_CullGroupsValid = false;
	}

	// The culler writes consecutive commands for each LOD. A shared push constant
	// addresses LOD zero and firstInstance advances gl_InstanceIndex to each slice.
	// Keep the transparent draw order and material bindings intact.
	static uint32_t IndirectBatchSize(uint32_t lodCount, bool transparent = false)
	{
		return !transparent && lodCount <= RHIDevice::MaxIndirectDraws() ? lodCount : 1u;
	}

	void SceneRenderer::ExpandCullGroupDraws()
	{
		const PassSortKeys& passSortKeys = GetPassSortKeys();
		for (auto& [groupKey, group] : m_CullGroups)
		{
			group.LODCount = m_Options.EnableMeshLODs
				? glm::clamp(group.MeshSource->GetSubmeshLODCount(group.SubmeshIndex), 1u, MaxCullGroupLODs)
				: 1u;

			const uint32_t batchSize = IndirectBatchSize(group.LODCount, group.Transparent);
			for (uint32_t lodIndex = 0; lodIndex < group.LODCount; lodIndex += batchSize)
			{
				MeshKey key = groupKey;
				key.LODIndex = lodIndex;
				// Every group draw is indirect; LOD 0 carries the group's instance count for the statistics.
				const uint32_t instanceCount = lodIndex == 0 ? (uint32_t)group.ObjectIndices.size() : 0u;

				if (group.Transparent)
				{
					SubmitMeshPassDraw(MeshPassType::Transparent, key, group.StaticMesh, group.MeshSource, group.MaterialTable,
						group.SubmeshIndex, lodIndex, group.MaterialHandle, group.OverrideMaterial,
						passSortKeys.TransparentGeometryPipeline, group.ShaderSortKey, group.MaterialSortKey, group.MeshSortKey).InstanceCount = instanceCount;
					continue;
				}

				SubmitMeshPassDraw(MeshPassType::Opaque, key, group.StaticMesh, group.MeshSource, nullptr,
					group.SubmeshIndex, lodIndex, AssetHandle(0), nullptr,
					GetGeometryPipelineSortKey(passSortKeys, key),
					0, 0, group.MeshSortKey).InstanceCount = instanceCount;
				SubmitMeshPassDraw(MeshPassType::DepthPrepass, key, group.StaticMesh, group.MeshSource, nullptr,
					group.SubmeshIndex, lodIndex, AssetHandle(0), m_PreDepthMaterial,
					GetPreDepthPipelineSortKey(passSortKeys, key),
					passSortKeys.PreDepthShader, passSortKeys.PreDepthMaterial, group.MeshSortKey).InstanceCount = instanceCount;
			}
		}

		// Each cascade and spot atlas has its own contiguous block of LOD commands.
		for (auto& [groupKey, group] : m_ShadowCullGroups)
		{
			group.LODCount = m_Options.EnableMeshLODs
				? glm::clamp(group.MeshSource->GetSubmeshLODCount(group.SubmeshIndex), 1u, MaxCullGroupLODs)
				: 1u;

			const uint32_t batchSize = IndirectBatchSize(group.LODCount);
			for (uint32_t lodIndex = 0; lodIndex < group.LODCount; lodIndex += batchSize)
			{
				MeshKey key = groupKey;
				key.LODIndex = lodIndex;
				SubmitMeshPassDraw(MeshPassType::ShadowDepth, key, group.StaticMesh, group.MeshSource, nullptr,
					group.SubmeshIndex, lodIndex, AssetHandle(0), m_ShadowPassMaterial,
					key.AlphaMasked ? passSortKeys.ShadowMaskedPipeline : passSortKeys.ShadowPipeline,
					passSortKeys.ShadowShader, passSortKeys.ShadowMaterial, group.MeshSortKey).InstanceCount = lodIndex == 0 ? (uint32_t)group.ObjectIndices.size() : 0u;
			}
		}
	}

	void SceneRenderer::SubmitStaticMeshInternal(
		const Ref<StaticMesh>&    staticMesh,
		const Ref<MeshSource>&    meshSource,
		const Ref<MaterialTable>& materialTable,
		const glm::mat4& transform,
		const Ref<Material>&      overrideMaterial,
		bool               isSelected,
		const StaticMeshRenderProxy* renderProxy)
	{
		LUX_CORE_ASSERT(m_Active, "SubmitStaticMesh called outside BeginScene/EndScene");

		const auto& submeshData = meshSource->GetSubmeshes();
		const PassSortKeys& passSortKeys = GetPassSortKeys();
		// A mirroring entity transform turns its triangles around; its draws take the clockwise-front
		// pipelines. A mirrored submesh placement needs nothing here: the importer reversed its indices.
		const bool mirrored = glm::determinant(glm::mat3(transform)) < 0.0f;
		// A skinned proxy's rigged submeshes draw the skinning pass's output: one CPU-bucketed draw each, keyed by
		// the entity (so none shares a bucket), always a moving shadow caster, outside the GPU cull groups.
		const bool skinnedProxy = renderProxy && renderProxy->IsSkinned() && meshSource->HasSkin()
			&& meshSource->GetSkinSourceBuffer() && meshSource->GetSkinInfluenceBuffer();

		auto submitSubmesh = [&](uint32_t submeshIndex, const GPUSceneInstanceRef* gpuSceneInstanceRef, const SubmeshSubmitData& data)
		{
			if (submeshIndex >= submeshData.size())
				return;

			const auto& submesh = submeshData[submeshIndex];
			const bool skinnedSubmesh = skinnedProxy && submesh.IsRigged;
			const GPUSceneInstanceData* gpuSceneInstance = gpuSceneInstanceRef ? &gpuSceneInstanceRef->Data : nullptr;

			// Only the paths without a GPUScene row need the submesh's world transform.
			auto submeshTransform = [&]() { return transform * submesh.Transform; };

			const bool isTransparent = data.Transparent;
			const bool castsShadows = data.CastsShadows;
			const AssetHandle meshKeyHandle = skinnedSubmesh ? AssetHandle((uint64_t)renderProxy->EntityID) : data.MeshKeyHandle;

			const glm::vec4 boundsSphereData = gpuSceneInstance
				? gpuSceneInstance->BoundsSphere
				: CalculateWorldBoundsSphere(submesh.BoundingBox, submeshTransform());
			const BoundingSphere boundsSphere{ glm::vec3(boundsSphereData), boundsSphereData.w };
			// A proxy instance with a GPUScene row joins its cull group: the GPU culls it for the main view
			// and shadows and picks the LOD. The CPU still submits selection outlines.
			const bool gpuCullGroup = m_UseGPUCullGroups && !skinnedSubmesh && gpuSceneInstanceRef && gpuSceneInstanceRef->InstanceID != InvalidGPUSceneInstanceID;
			const uint32_t sceneFrame = m_SubmittedRenderScene ? m_SubmittedRenderScene->GetFrameIndex() : 0u;
			const bool staticCaster = gpuCullGroup && renderProxy && !renderProxy->Sways && sceneFrame - renderProxy->LastMovedFrame >= StaticShadowCasterStableFrames;
			if (gpuCullGroup && !m_CullGroupsFrozen)
			{
				AddToCullGroup(data, staticMesh, meshSource, materialTable, submeshIndex, gpuSceneInstanceRef->InstanceID, staticCaster, mirrored);
				// Kept groups are only valid while this stays the same (movesPreserveGroups).
				if (renderProxy)
				{
					if (renderProxy->PrimitiveID >= m_CullGroupPrimitiveMirroring.size())
						m_CullGroupPrimitiveMirroring.resize((size_t)renderProxy->PrimitiveID + 1, CullGroupMirroring::None);
					m_CullGroupPrimitiveMirroring[renderProxy->PrimitiveID] = mirrored ? CullGroupMirroring::Mirrored : CullGroupMirroring::Unmirrored;
				}
				if (castsShadows && staticCaster)
				{
					m_ShadowCastersHaveDrawDistance |= gpuSceneInstance->ObjectData.w != 0;
					if (renderProxy->PrimitiveID >= m_ShadowCullGroupPrimitives.size())
						m_ShadowCullGroupPrimitives.resize((size_t)renderProxy->PrimitiveID + 1, 0);
					m_ShadowCullGroupPrimitives[renderProxy->PrimitiveID] = 1;
				}
			}
			if (gpuCullGroup && castsShadows && !staticCaster && renderProxy && !renderProxy->Sways)
				m_NextStaticCasterFrame = glm::min(m_NextStaticCasterFrame, renderProxy->LastMovedFrame + StaticShadowCasterStableFrames);

			// Past its draw distance nothing is drawn, shadows included. (The GPU culls its own groups.) Ray
			// tracing, path tracing and lightmap bakes are not cut.
			if (!gpuCullGroup)
			{
				const float ownDistance = gpuSceneInstance ? std::bit_cast<float>(gpuSceneInstance->ObjectData.w) : 0.0f;
				if (!IsWithinDrawDistance(boundsSphere.Center, boundsSphere.Radius, m_SceneData.CameraPosition, GetMaxDrawDistance(*meshSource))
					|| !IsWithinDrawDistance(boundsSphere.Center, boundsSphere.Radius, m_SceneData.CameraPosition, ownDistance))
					return;
			}

			// A GPU-culled skinned draw goes to every target here; SkinnedCulling.glsl decides which draw.
			const bool gpuSkinned = skinnedSubmesh && m_UseGPUSkinnedCulling;
			const bool mainViewVisible = gpuSkinned || ((!gpuCullGroup || isSelected) && IsMainViewVisible(boundsSphere));
			const bool cpuShadows = castsShadows && !gpuCullGroup;
			const uint32_t directionalShadowCascadeMask = !cpuShadows ? 0u
				: gpuSkinned ? (m_ShadowCascadeFrustumCount ? GetActiveShadowCascadeMask() : 0u) : GetDirectionalShadowCascadeMask(boundsSphere);
			const bool spotShadowVisible = cpuShadows && (gpuSkinned ? m_SpotShadowFrustumCount > 0 : IsSpotShadowCasterVisible(boundsSphere));
			const bool shadowVisible = directionalShadowCascadeMask != 0 || spotShadowVisible;

			m_FrameCullingStats.SubmittedInstances++;
			if (!gpuCullGroup && !mainViewVisible)
				m_FrameCullingStats.MainViewCulledInstances++;
			if (cpuShadows && !shadowVisible)
				m_FrameCullingStats.ShadowCulledInstances++;
			if (!mainViewVisible && !shadowVisible)
			{
				if (!gpuCullGroup)
					m_FrameCullingStats.FullyCulledInstances++;
				return;
			}

			const uint32_t lodIndex = SelectStaticMeshLOD(*meshSource, submeshIndex, boundsSphere);
			// Registered for skinning only once something will draw it (the first submesh asks for the proxy).
			const uint32_t skinnedMesh = skinnedSubmesh ? GetSkinnedMeshIndex(*renderProxy, meshSource) : 0u;
			const uint32_t skinnedVertexBase = skinnedSubmesh ? m_SkinnedMeshes[skinnedMesh].OutputBase : StaticDrawCommand::NoSkinnedVertices;
			const uint64_t skinPoseHash = skinnedSubmesh ? renderProxy->SkinPaletteHash : 0;
			// The transparent pass's key: a two-sided material's draws record back faces, then front faces.
			MeshKey materialKey{ meshKeyHandle, data.KeyMaterialHandle, submeshIndex, lodIndex, false, false };
			materialKey.TwoSided = data.TwoSided;
			materialKey.Mirrored = mirrored;
			// The opaque passes' key: a two-sided material's draws take their no-cull pipelines, and a
			// Cutout material's prepass draws the alpha-testing one.
			MeshKey bindlessMeshKey{ meshKeyHandle, 0, submeshIndex, lodIndex, false, false };
			bindlessMeshKey.TwoSided = data.TwoSided && !isTransparent;
			bindlessMeshKey.AlphaMasked = data.AlphaMasked && !isTransparent;
			bindlessMeshKey.Mirrored = mirrored;
			const MeshKey selectedMeshKey{ meshKeyHandle, 0, submeshIndex, lodIndex, true, false };

			// Adds this instance to a bucket's draw: the bucket's first instance creates the draw (one
			// draw-list lookup), every later one only counts, so a bucket costs one hash per instance.
			auto submitDraw = [&](StaticDrawCommand*& command, MeshPassType passType, const MeshKey& key,
				const Ref<MaterialTable>& drawMaterialTable, AssetHandle drawMaterialHandle, const Ref<Material>& drawMaterial,
				uint64_t pipelineSortKey, uint64_t shaderSortKey, uint64_t materialSortKey)
				{
					if (command)
					{
						command->InstanceCount++;
						return;
					}

					command = &SubmitMeshPassDraw(passType, key, staticMesh, meshSource, drawMaterialTable, submeshIndex, lodIndex,
						drawMaterialHandle, drawMaterial, pipelineSortKey, shaderSortKey, materialSortKey, data.MeshSortKey);
					command->SkinnedVertexBase = skinnedVertexBase; // set every frame: the output's place moves
					command->SkinPoseHash = skinPoseHash;
				};

			uint32_t sceneInstanceIndex = InvalidGPUSceneInstanceID;
			if (gpuSceneInstanceRef && gpuSceneInstanceRef->InstanceID != InvalidGPUSceneInstanceID)
			{
				sceneInstanceIndex = gpuSceneInstanceRef->InstanceID;
			}
			else
			{
				const RenderMaterialID transientMaterialID = GetOrCreateTransientRenderMaterialID(
					data.MaterialHandle,
					data.MaterialAsset,
					data.MaterialSceneOverride,
					isTransparent);
				const uint32_t transientIndex = (uint32_t)m_TransientGPUSceneInstances.size();
				GPUSceneInstanceData transientInstance = BuildTransientGPUSceneInstanceData(submeshTransform(), boundsSphereData, submeshIndex, transientMaterialID);
				transientInstance.ObjectData.z = transientIndex;
				m_TransientGPUSceneInstances.push_back(transientInstance);
				sceneInstanceIndex = EncodeTransientGPUSceneInstanceIndex(transientIndex);
			}

			SkinnedCullRecord* skinnedRecord = nullptr;
			if (gpuSkinned)
			{
				skinnedRecord = &m_SkinnedCullRecords.emplace_back();
				skinnedRecord->Sphere = boundsSphereData;
				skinnedRecord->Mesh = skinnedMesh;
				skinnedRecord->Key = bindlessMeshKey;
				skinnedRecord->Prepass = !isTransparent;
				skinnedRecord->Forced = isSelected;
			}

			if (mainViewVisible)
			{
				// ── Main draw list ────────────────────────────────────────────────
				// (A cull-group instance is drawn from its group.)
				if (!gpuCullGroup)
				{
					const MeshKey mainPassKey = isTransparent ? materialKey : bindlessMeshKey;
					TransformMapData& mainBucket = GetMeshTransformBucket(mainPassKey);
					mainBucket.ObjectIndices.push_back(sceneInstanceIndex);

					const MeshPassType mainPassType = isTransparent ? MeshPassType::Transparent : MeshPassType::Opaque;
					submitDraw(mainBucket.PassCommands[(size_t)mainPassType],
						mainPassType,
						mainPassKey,
						isTransparent ? materialTable : nullptr,
						isTransparent ? data.MaterialHandle : AssetHandle(0),
						isTransparent ? data.OverrideMaterial : nullptr,
						isTransparent ? passSortKeys.TransparentGeometryPipeline : GetGeometryPipelineSortKey(passSortKeys, bindlessMeshKey),
						isTransparent ? data.ShaderSortKey : 0,
						isTransparent ? data.MaterialSortKey : 0);

					if (!isTransparent)
					{
						submitDraw(mainBucket.PassCommands[(size_t)MeshPassType::DepthPrepass],
							MeshPassType::DepthPrepass,
							bindlessMeshKey,
							nullptr,
							AssetHandle(0),
							m_PreDepthMaterial,
							GetPreDepthPipelineSortKey(passSortKeys, bindlessMeshKey),
							passSortKeys.PreDepthShader,
							passSortKeys.PreDepthMaterial);
					}
				}

				// ── Selected list ─────────────────────────────────────────────────
				if (isSelected)
				{
					TransformMapData& selectedBucket = GetMeshTransformBucket(selectedMeshKey);
					selectedBucket.ObjectIndices.push_back(sceneInstanceIndex);

					submitDraw(selectedBucket.PassCommands[(size_t)MeshPassType::SelectedMask],
						MeshPassType::SelectedMask,
						selectedMeshKey,
						nullptr,
						AssetHandle(0),
						m_SelectedGeometryMaterial,
						passSortKeys.SelectedPipeline,
						passSortKeys.SelectedShader,
						passSortKeys.SelectedMaterial);

					submitDraw(selectedBucket.PassCommands[(size_t)MeshPassType::Wireframe],
						MeshPassType::Wireframe,
						selectedMeshKey,
						nullptr,
						AssetHandle(0),
						m_WireframeMaterial,
						passSortKeys.WireframePipeline,
						passSortKeys.WireframeShader,
						passSortKeys.WireframeMaterial);
				}
			}

			if (shadowVisible)
			{
				// ── Shadow pass list ──────────────────────────────────────────────
				const bool dynamicShadowCaster = !skinnedSubmesh && gpuSceneInstance && !IsTransientGPUSceneInstanceIndex(sceneInstanceIndex)
					? (renderProxy && renderProxy->Sways) || UpdateShadowCasterMotion(sceneInstanceIndex, gpuSceneInstance)
					: true;
				// A Cutout caster draws through the alpha-tested shadow pipelines.
				MeshKey shadowKey{ meshKeyHandle, 0, submeshIndex, lodIndex, false, !dynamicShadowCaster };
				shadowKey.AlphaMasked = data.AlphaMasked;
				if (skinnedRecord)
				{
					skinnedRecord->ShadowKey = shadowKey;
					skinnedRecord->Shadow = true;
				}
				ShadowTransformMapData& shadowTransformData = GetShadowTransformBucket(shadowKey);
				for (uint32_t cascade = 0; cascade < ShadowCascadeCount; cascade++)
				{
					if ((directionalShadowCascadeMask & (1u << cascade)) != 0)
						shadowTransformData.Cascades[cascade].ObjectIndices.push_back(sceneInstanceIndex);
				}
				if (spotShadowVisible)
					shadowTransformData.Spot.ObjectIndices.push_back(sceneInstanceIndex);

				submitDraw(shadowTransformData.ShadowCommand,
					MeshPassType::ShadowDepth,
					shadowKey,
					nullptr,
					AssetHandle(0),
					m_ShadowPassMaterial,
					shadowKey.AlphaMasked ? passSortKeys.ShadowMaskedPipeline : passSortKeys.ShadowPipeline,
					passSortKeys.ShadowShader,
					passSortKeys.ShadowMaterial);
			}
		};

		if (renderProxy && !renderProxy->SubmeshInstances.empty())
		{
			// A proxy's material resolution and sort keys are cached; only the camera-dependent work runs.
			const ProxySubmitCacheEntry& submitData = GetProxySubmitData(*renderProxy);
			for (size_t instance = 0; instance < renderProxy->SubmeshInstances.size(); instance++)
			{
				const GPUSceneInstanceRef& instanceRef = renderProxy->SubmeshInstances[instance];
				submitSubmesh(GetGPUSceneSubmeshIndex(instanceRef.Data), &instanceRef, submitData.Submeshes[instance]);
			}

			return;
		}

		for (uint32_t submeshIndex : staticMesh->GetSubmeshes())
		{
			if (submeshIndex >= submeshData.size())
				continue;

			submitSubmesh(submeshIndex, nullptr, BuildSubmeshSubmitData(staticMesh, meshSource, materialTable, overrideMaterial, submeshIndex));
		}
	}

	void SceneRenderer::SubmitPhysicsStaticDebugMesh(Ref<StaticMesh> staticMesh,
		Ref<MeshSource> meshSource,
		const glm::mat4& transform,
		bool isSimpleCollider,
		int32_t debugCategory)
	{
		Ref<Material> material = isSimpleCollider ? m_SimpleColliderMaterial : m_ComplexColliderMaterial;
		if (debugCategory >= 0 && static_cast<size_t>(debugCategory) < m_DebugCategoryMaterials.size() && m_DebugCategoryMaterials[debugCategory])
			material = m_DebugCategoryMaterials[debugCategory];
		SubmitStaticDebugMesh(MeshPassType::PhysicsCollider, staticMesh, meshSource, transform, material);
	}

	void SceneRenderer::SubmitStaticDebugMesh(MeshPassType passType,
		Ref<StaticMesh>  staticMesh,
		Ref<MeshSource>  meshSource,
		const glm::mat4& transform,
		Ref<Material>    material)
	{
		const auto& submeshData = meshSource->GetSubmeshes();

		for (uint32_t submeshIndex : staticMesh->GetSubmeshes())
		{
			const auto& submesh = submeshData[submeshIndex];
			const glm::mat4 submeshTransform = transform * submesh.Transform;

			// Use the material pointer as a fake asset handle so each material gets its own MeshKey bucket
			const AssetHandle fakeHandle = (AssetHandle)(uint64_t)material.Raw();
			const MeshKey key{ GetStaticMeshKeyHandle(staticMesh), fakeHandle, submeshIndex, 0, false, false };
			const bool isTransparent = material && material->GetFlag(MaterialFlag::Blend);
			const RenderMaterialID transientMaterialID = GetOrCreateTransientRenderMaterialID(
				fakeHandle,
				nullptr,
				material,
				isTransparent);

			const uint32_t transientIndex = (uint32_t)m_TransientGPUSceneInstances.size();
			GPUSceneInstanceData transientInstance = BuildTransientGPUSceneInstanceData(
				submeshTransform,
				CalculateWorldBoundsSphere(submesh.BoundingBox, submeshTransform),
				submeshIndex,
				transientMaterialID);
			transientInstance.ObjectData.z = transientIndex;
			m_TransientGPUSceneInstances.push_back(transientInstance);
			GetMeshTransformBucket(key).ObjectIndices.push_back(EncodeTransientGPUSceneInstanceIndex(transientIndex));

			SubmitMeshPassDraw(passType,
				key,
				staticMesh,
				meshSource,
				nullptr,
				submeshIndex,
				0,
				fakeHandle,
				material,
				m_GeometryWireframePass ? SortKeyFromRef(m_GeometryWireframePass->GetPipeline().Raw()) : SortKeyFromRef(m_GeometryPipeline.Raw()),
				material && material->GetShader() ? SortKeyFromRef(material->GetShader().Raw()) : 0,
				SortKeyFromRef(material.Raw()),
				(uint64_t)GetStaticMeshKeyHandle(staticMesh));
		}
	}

	// ─────────────────────────────────────────────────────────────────────────
	// EndScene → FlushDrawList
	// ─────────────────────────────────────────────────────────────────────────

	void SceneRenderer::EndScene()
	{
		LUX_PROFILE_FUNCTION("SceneRenderer::EndScene");
		LUX_CORE_ASSERT(m_Active);
		FlushDrawList();
		m_Active = false;
	}

	void SceneRenderer::WaitForThreads()
	{
		// The editor can run without an active project (welcome screen, project closed,
		// or startup-project loading disabled), in which case there is no asset worker.
		if (Ref<AssetManagerBase> assetManager = Project::GetAssetManager())
			assetManager->SyncWithAssetThread();
	}

	void SceneRenderer::FlushDrawList()
	{
		LUX_PROFILE_FUNCTION("SceneRenderer::FlushDrawList");
		ScopedStageProfile stageProfile(*this, "FlushDrawList");
		// Clear lists and bail if GPU resources not ready
		auto clearAll = [this]()
			{
				ClearFrameMeshPasses();
			};

		if (!m_ResourcesCreated)
		{
			m_GPUSceneDebugSnapshot = {};
			clearAll();
			return;
		}

		// ── 1. Build the flat ObjectIndex array and assign base offsets ────────
		// Each MeshKey in m_MeshTransformMap gets a contiguous block of GPUScene instance indices.
		// The shader uses objectIndex = ObjectIndexBase + gl_InstanceIndex to fetch GPUSceneInstanceData.
		uint32_t cursor = 0;
		uint32_t visibleCursor = 0;
		// Reuse persistent scratch storage (capacity retained) instead of allocating
		// fresh vectors every frame.
		std::vector<uint32_t>& objectIndexData = m_ScratchObjectIndexData;
		std::vector<uint32_t>& visibleObjectIndexData = m_ScratchVisibleObjectIndexData;
		std::vector<MeshCullDrawData>& meshCullDrawData = m_ScratchMeshCullDrawData;
		std::vector<DrawIndexedIndirectCommand>& indirectDrawData = m_ScratchIndirectDrawData;
		objectIndexData.clear();
		visibleObjectIndexData.clear();
		meshCullDrawData.clear();
		indirectDrawData.clear();

		// Cull groups draw only in a frame that submitted their scene (their rows are that scene's).
		const bool drawCullGroups = m_UseGPUCullGroups && m_CullGroupsSubmitted && !m_CullGroups.empty();
		if (drawCullGroups)
			ExpandCullGroupDraws();

		for (MeshPassState& pass : m_MeshPasses)
			BuildSortedDrawCommandOrder(pass.DrawList, pass.DrawOrder, pass.OrderCacheHash);

		const GPUScene* submittedGPUScene = m_SubmittedRenderScene ? &m_SubmittedRenderScene->GetGPUScene() : nullptr;
		const std::vector<GPUSceneInstanceData>* persistentGPUSceneInstances = submittedGPUScene ? &submittedGPUScene->GetInstances() : nullptr;
		const uint32_t persistentGPUSceneInstanceCount = persistentGPUSceneInstances ? (uint32_t)persistentGPUSceneInstances->size() : 0;
		const MaterialScene* submittedMaterialScene = m_SubmittedRenderScene ? &m_SubmittedRenderScene->GetMaterialScene() : nullptr;
		const TextureScene* submittedTextureScene = m_SubmittedRenderScene ? &m_SubmittedRenderScene->GetTextureScene() : nullptr;

		std::vector<GPUTextureSlot>& gpuTextureSlots = m_ScratchTextureSlots;
		// Skip re-copying the whole texture table when the same TextureScene is
		// submitted with an unchanged version — the scratch already holds the
		// persistent rows (plus last frame's transients, truncated below).
		const bool textureTableChanged = !submittedTextureScene
			|| (const void*)submittedTextureScene != m_ScratchTextureSceneKey
			|| submittedTextureScene->GetVersion() != m_ScratchTextureSceneVersion;
		if (textureTableChanged)
		{
			if (submittedTextureScene)
			{
				const std::vector<GPUTextureSlot>& src = submittedTextureScene->GetTextureSlots();
				gpuTextureSlots.assign(src.begin(), src.end());
			}
			else
			{
				gpuTextureSlots.clear();
			}
			if (gpuTextureSlots.empty())
				gpuTextureSlots.emplace_back();

			m_ScratchTextureSceneKey = (const void*)submittedTextureScene;
			m_ScratchTextureSceneVersion = submittedTextureScene
				? submittedTextureScene->GetVersion()
				: std::numeric_limits<uint64_t>::max();
			m_ScratchPersistentTextureCount = (uint32_t)gpuTextureSlots.size();
		}
		else
		{
			// Unchanged table: just drop the transient handles appended last frame.
			gpuTextureSlots.resize(m_ScratchPersistentTextureCount);
		}
		const uint32_t persistentTextureCount = m_ScratchPersistentTextureCount;
		for (const GPUTextureSlot& transientTextureSlot : m_TransientGPUTextureSlots)
			gpuTextureSlots.push_back(transientTextureSlot);

		uint32_t textureTableOverflowCount = 0;
		if (gpuTextureSlots.size() > MaxGPUTextureSceneTextures())
		{
			textureTableOverflowCount = (uint32_t)(gpuTextureSlots.size() - MaxGPUTextureSceneTextures());
			gpuTextureSlots.resize(MaxGPUTextureSceneTextures());
		}

		auto resolveMaterialTexture = [this](const GPUTextureSlot& slot, GPUTextureIndex index) -> Ref<Texture2D>
			{
				const AssetHandle textureHandle = slot.Handle;
				Ref<Texture2D> texture;
				if (textureHandle && Project::GetAssetManager() && AssetManager::IsAssetHandleValid(textureHandle) &&
					AssetManager::GetAssetType(textureHandle) == AssetType::Texture)
				{
					// Not the synchronous load: a texture still being loaded binds the white one and is re-resolved each
					// frame (the pending list), so a scene full of new textures does not stall the frame it first draws.
					bool pending = false;
					texture = EditorAssetManager::FetchTexture(textureHandle, pending);
				}
				if (texture && texture->Loaded() && texture->GetStreamSource())
				{
					if (!m_TextureStreamingCache)
						m_TextureStreamingCache = CreateScope<TextureStreamingCache>();
					return m_TextureStreamingCache->Track(index, slot, texture);
				}
				if (m_TextureStreamingCache)
					m_TextureStreamingCache->Untrack(index);
				if (!texture || !texture->Loaded())
					return Renderer::GetWhiteTexture();

				// Colour slots bind the sRGB copy, so the sampler decodes them to linear; a Cutout material's
				// albedo binds the copy whose mips keep their coverage at its cutoff.
				if (slot.ColorSpace == TextureColorSpace::SRGB)
				{
					return slot.AlphaCoverageCutoff
						? MaterialAsset::GetAlphaCoverageTexture(textureHandle, texture, slot.AlphaCoverageCutoff)
						: MaterialAsset::GetSRGBTexture(textureHandle, texture);
				}

				return texture;
			};

		// Resolving all bindless slots costs an asset-manager lookup per slot per
		// frame. Steady state re-resolves only: slots still waiting on a
		// streaming texture (pending list), the per-frame transient region, and
		// a periodic full sweep as a safety net for asset hot-reloads that swap
		// a texture's contents without touching the table version.
		constexpr uint32_t TextureResolveSweepInterval = 32;
		const bool fullTextureResolve = textureTableChanged || m_TextureResolveSweepCountdown == 0;
		if (fullTextureResolve)
			m_TextureResolveSweepCountdown = TextureResolveSweepInterval;
		else
			m_TextureResolveSweepCountdown--;

		uint32_t missingTextureDescriptorCount = 0;
		if (m_GPUMaterialTextures.empty())
			m_GPUMaterialTextures.assign(MaxGPUTextureSceneTextures(), nullptr);

		m_PendingTextureResolveScratch.swap(m_PendingTextureResolveSlots);
		m_PendingTextureResolveSlots.clear();

		auto resolveSlot = [&](uint32_t textureIndex)
		{
			const GPUTextureSlot slot = textureIndex < gpuTextureSlots.size() ? gpuTextureSlots[textureIndex] : GPUTextureSlot{};
			Ref<Texture2D> texture = resolveMaterialTexture(slot, textureIndex);
			if (slot.Handle && texture.Raw() == Renderer::GetWhiteTexture().Raw())
			{
				missingTextureDescriptorCount++;
				m_PendingTextureResolveSlots.push_back(textureIndex); // still streaming — retry next frame
			}

			// Full sweeps resend every slot: a hot-reloaded texture keeps its Ref but swaps its
			// image, and the table skips any write whose image has not changed.
			if (!fullTextureResolve && m_GPUMaterialTextures[textureIndex].Raw() == texture.Raw())
				return;

			m_GPUMaterialTextures[textureIndex] = texture;
			m_BindlessTextures->SetSlot(textureIndex, texture);
		};

		if (fullTextureResolve)
		{
			// Only the slots in use, plus any a shrunken table left behind (reset to white): the
			// table is large, and a sweep costs an asset lookup per slot.
			const uint32_t sweepEnd = glm::min(MaxGPUTextureSceneTextures(),
				glm::max((uint32_t)gpuTextureSlots.size(), m_ResolvedTextureSlotCount));
			for (uint32_t textureIndex = 0; textureIndex < sweepEnd; textureIndex++)
				resolveSlot(textureIndex);
			m_ResolvedTextureSlotCount = (uint32_t)gpuTextureSlots.size();
			m_MissingTextureDescriptorCount = missingTextureDescriptorCount;
		}
		else
		{
			// Persistent pending slots (transient-region entries are re-added by
			// the transient loop below, avoiding duplicates in the pending list).
			for (uint32_t textureIndex : m_PendingTextureResolveScratch)
			{
				if (textureIndex < persistentTextureCount)
					resolveSlot(textureIndex);
			}

			// Transient slots change every frame; always resolve their region.
			const uint32_t transientEnd = glm::min((uint32_t)gpuTextureSlots.size(), MaxGPUTextureSceneTextures());
			for (uint32_t textureIndex = persistentTextureCount; textureIndex < transientEnd; textureIndex++)
				resolveSlot(textureIndex);
			m_ResolvedTextureSlotCount = glm::max(m_ResolvedTextureSlotCount, transientEnd);

			// The missing-slot statistic refreshes on full sweeps.
			missingTextureDescriptorCount = m_MissingTextureDescriptorCount;
		}
		std::vector<GPUMaterialData>& gpuMaterialData = m_ScratchMaterialData;
		// Same version gate as the texture table. Unlike the texture scratch,
		// nothing is appended to this one, so an unchanged frame skips the copy
		// entirely and the scratch contents carry over bit-identical.
		const bool materialTableChanged = !submittedMaterialScene
			|| (const void*)submittedMaterialScene != m_ScratchMaterialSceneKey
			|| submittedMaterialScene->GetVersion() != m_ScratchMaterialSceneVersion;
		if (materialTableChanged)
		{
			if (submittedMaterialScene)
			{
				const std::vector<GPUMaterialData>& src = submittedMaterialScene->GetMaterials();
				gpuMaterialData.assign(src.begin(), src.end());
			}
			else
			{
				gpuMaterialData.clear();
			}
			if (gpuMaterialData.empty())
				gpuMaterialData.push_back(MaterialScene::GetFallbackMaterialData());

			m_ScratchMaterialSceneKey = (const void*)submittedMaterialScene;
			m_ScratchMaterialSceneVersion = submittedMaterialScene
				? submittedMaterialScene->GetVersion()
				: std::numeric_limits<uint64_t>::max();
		}
		const uint32_t persistentMaterialCount = (uint32_t)gpuMaterialData.size();

		std::vector<GPUMaterialData>& transientGPUMaterialData = m_ScratchTransientMaterialData;
		transientGPUMaterialData.assign(m_TransientGPUMaterials.begin(), m_TransientGPUMaterials.end());
		auto resolveUploadedTextureIndex = [persistentTextureCount](GPUTextureIndex textureIndex) -> GPUTextureIndex
			{
				if (textureIndex == InvalidGPUTextureIndex)
					return InvalidGPUTextureIndex;
				if (!IsTransientGPUTextureIndex(textureIndex))
					return textureIndex;

				const uint32_t transientTextureIndex = DecodeTransientGPUTextureIndex(textureIndex);
				const uint64_t uploadedTextureIndex = (uint64_t)persistentTextureCount + transientTextureIndex;
				return uploadedTextureIndex < MaxGPUTextureSceneTextures()
					? (GPUTextureIndex)uploadedTextureIndex
					: InvalidGPUTextureIndex;
			};
		for (uint32_t transientMaterialIndex = 0; transientMaterialIndex < transientGPUMaterialData.size(); transientMaterialIndex++)
		{
			GPUMaterialData& materialData = transientGPUMaterialData[transientMaterialIndex];
			materialData.Metadata.z = persistentMaterialCount + transientMaterialIndex;
			for (uint32_t textureSlot = 0; textureSlot < 4; textureSlot++)
				materialData.TextureIndices[textureSlot] = resolveUploadedTextureIndex(materialData.TextureIndices[textureSlot]);
		}
		const uint32_t uploadedMaterialCount = persistentMaterialCount + (uint32_t)transientGPUMaterialData.size();
		const uint32_t uploadedTextureCount = (uint32_t)gpuTextureSlots.size();
		const auto updateTextureSlot = [this](GPUTextureIndex index, const Ref<Texture2D>& texture) {
			m_GPUMaterialTextures[index] = texture;
			m_BindlessTextures->SetSlot(index, texture);
		};
		uint64_t feedbackGeneration = 0;
		if (m_TextureStreamingCache)
		{
			auto& cache = *m_TextureStreamingCache;
			cache.ConfigureVirtual(uploadedTextureCount, m_VirtualTextureFeedbackSupported ? MaxGPUTextureSceneTextures() : uploadedTextureCount, updateTextureSlot);
			feedbackGeneration = cache.FeedbackGeneration();
			if (m_VirtualTextureFeedback)
			{
				std::lock_guard lock(m_VirtualTextureFeedback->Mutex);
				if (m_TextureFeedbackSequence != m_VirtualTextureFeedback->Sequence)
				{
					cache.ReadFeedback(m_VirtualTextureFeedback->Words, m_VirtualTextureFeedback->Generation);
					m_TextureFeedbackSequence = m_VirtualTextureFeedback->Sequence;
				}
			}
		}

		if (m_TextureStreamingCache && !m_TextureStreamingCache->Empty())
		{
			auto& cache = *m_TextureStreamingCache;
			cache.BeginFeedback();
			const glm::mat4& view = m_SceneData.SceneCamera.ViewMatrix;
			const glm::mat4 projection = m_SceneData.SceneCamera.Camera.GetProjectionMatrix();
			const float projectionHeight = std::abs(projection[1][1]) * static_cast<float>(m_ViewportHeight);
			const bool orthographic = projection[3][3] == 1.0f;
			const auto requestInstance = [&](const GPUSceneInstanceData& instance)
			{
				const uint32_t flags = GetGPUSceneInstanceFlags(instance);
				const uint32_t materialIndex = GetGPUSceneMaterialIndex(instance);
				const glm::vec4 sphere = instance.BoundsSphere;
				if (!(flags & static_cast<uint32_t>(GPUSceneInstanceFlags::Visible)) ||
					materialIndex >= persistentMaterialCount || !m_SceneData.CameraFrustum.IsSphereVisible({ glm::vec3(sphere), sphere.w }))
					return;
				const GPUMaterialData& material = gpuMaterialData[materialIndex];
				const float depth = -(view * glm::vec4(glm::vec3(sphere), 1.0f)).z;
				const float tiling = std::max({ glm::length(glm::vec2(material.UVTransform)), glm::length(glm::vec2(material.UVTransform.z, material.UVTransform.w)), 1.0f });
				const float pixels = sphere.w * projectionHeight / ((orthographic ? 1.0f : std::max(depth, 0.1f)) * tiling);
				for (uint32_t channel = 0; channel < 4; ++channel)
					cache.Request(material.TextureIndices[channel], pixels);
				for (uint32_t channel = 0; channel < 3; ++channel)
				{
					cache.Request(material.ExtraTextureIndices[channel], pixels);
					cache.Request(material.DetailTextureIndices[channel], pixels);
				}
				cache.Request(material.TransmissionTextureIndices.x, pixels);
			};
			if (persistentGPUSceneInstances)
				for (const auto& instance : *persistentGPUSceneInstances)
					requestInstance(instance);
			for (const auto& instance : m_TransientGPUSceneInstances)
				requestInstance(instance);
			const uint64_t bytes = uint64_t(std::clamp(m_Options.TextureStreamingBudgetMiB, 1u, 512u)) * 1024 * 1024;
			cache.Apply(bytes, updateTextureSlot);
			const auto& residency = cache.GetStatistics();
			m_Statistics.StreamedTextures = residency.StreamedTextures;
			m_Statistics.StreamedFineTextures = residency.FineTextures;
			m_Statistics.TextureStreamingPromotions = residency.Promotions;
			m_Statistics.TextureStreamingEvictions = residency.Evictions;
			m_Statistics.TextureStreamingFineBytes = residency.FineBytes;
			m_Statistics.VirtualTexturePages = residency.VirtualPages;
			m_Statistics.VirtualTexturePageUploads = residency.PageUploads;
			m_Statistics.VirtualTexturePageEvictions = residency.PageEvictions;
		}
		else
		{
			m_Statistics.StreamedTextures = 0;
			m_Statistics.StreamedFineTextures = 0;
			m_Statistics.TextureStreamingFineBytes = 0;
			m_Statistics.VirtualTexturePages = 0;
		}
		// Before recording the passes that read this frame's material bindings.
		m_BindlessTextures->Flush();

		auto resolveInstanceData = [this, persistentGPUSceneInstances](uint32_t sceneInstanceIndex) -> const GPUSceneInstanceData*
			{
				if (IsTransientGPUSceneInstanceIndex(sceneInstanceIndex))
				{
					const uint32_t transientIndex = DecodeTransientGPUSceneInstanceIndex(sceneInstanceIndex);
					return transientIndex < m_TransientGPUSceneInstances.size()
						? &m_TransientGPUSceneInstances[transientIndex]
						: nullptr;
				}

				return persistentGPUSceneInstances && sceneInstanceIndex < persistentGPUSceneInstances->size()
					? &(*persistentGPUSceneInstances)[sceneInstanceIndex]
					: nullptr;
			};

		auto resolveGPUSceneBufferIndex = [persistentGPUSceneInstanceCount](uint32_t sceneInstanceIndex)
			{
				if (IsTransientGPUSceneInstanceIndex(sceneInstanceIndex))
					return persistentGPUSceneInstanceCount + DecodeTransientGPUSceneInstanceIndex(sceneInstanceIndex);

				return sceneInstanceIndex;
			};

		auto isInstanceVisible = [this, &resolveInstanceData](uint32_t sceneInstanceIndex)
			{
				if (!m_Options.EnableFrustumCulling)
					return true;

				const GPUSceneInstanceData* instanceData = resolveInstanceData(sceneInstanceIndex);
				if (!instanceData)
					return true;

				const glm::vec4& sphereData = instanceData->BoundsSphere;
				return m_SceneData.CameraFrustum.IsSphereVisible({ glm::vec3(sphereData), sphereData.w });
			};

		for (auto& [key, tmd] : m_MeshTransformMap)
		{
			tmd.ObjectIndexBase = cursor;
			tmd.VisibleObjectIndexBase = visibleCursor;
			tmd.VisibleInstanceCount = 0;
			tmd.IndirectDrawOffsetBytes = std::numeric_limits<uint32_t>::max();

			for (uint32_t idx : tmd.ObjectIndices)
			{
				const uint32_t objectIndex = resolveGPUSceneBufferIndex(idx);
				objectIndexData.push_back(objectIndex);

				if (isInstanceVisible(idx))
				{
					visibleObjectIndexData.push_back(objectIndex);
					tmd.VisibleInstanceCount++;
					visibleCursor++;
				}
			}

			cursor += (uint32_t)tmd.ObjectIndices.size();
		}

		// Do the same for the shadow-specific transform map
		for (auto& [key, shadowTmd] : m_ShadowMeshTransformMap)
		{
			auto uploadShadowBucket = [&](TransformMapData& tmd)
			{
				tmd.ObjectIndexBase = cursor;
				for (uint32_t idx : tmd.ObjectIndices)
					objectIndexData.push_back(resolveGPUSceneBufferIndex(idx));
				cursor += (uint32_t)tmd.ObjectIndices.size();
			};

			for (TransformMapData& cascadeTmd : shadowTmd.Cascades)
				uploadShadowBucket(cascadeTmd);
			uploadShadowBucket(shadowTmd.Spot);
		}

		// Cull groups: their instances once in ObjectIndexes; after every CPU-built range, LODCount visible
		// ranges each in VisibleObjectIndexes (late cull) and, for opaque groups, in ObjectIndexes (early
		// cull). The GPU fills those ranges, so the buffers are sized for them but they are not uploaded.
		uint32_t requiredObjectIndexCount = 0;
		uint32_t requiredVisibleObjectIndexCount = 0;
		if (drawCullGroups)
		{
			for (auto& [groupKey, group] : m_CullGroups)
			{
				group.ObjectIndexBase = cursor;
				objectIndexData.insert(objectIndexData.end(), group.ObjectIndices.begin(), group.ObjectIndices.end());
				cursor += (uint32_t)group.ObjectIndices.size();
			}
			for (auto& [groupKey, group] : m_ShadowCullGroups)
			{
				group.ObjectIndexBase = cursor;
				objectIndexData.insert(objectIndexData.end(), group.ObjectIndices.begin(), group.ObjectIndices.end());
				cursor += (uint32_t)group.ObjectIndices.size();
			}

			uint32_t earlyCursor = cursor;
			for (auto& [groupKey, group] : m_CullGroups)
			{
				const uint32_t instanceCount = (uint32_t)group.ObjectIndices.size();
				group.VisibleObjectIndexBase = visibleCursor;
				visibleCursor += instanceCount * group.LODCount;
				group.EarlyObjectIndexBase = earlyCursor;
				if (!group.Transparent)
					earlyCursor += instanceCount * group.LODCount;

				for (uint32_t lodIndex = 0; lodIndex < group.LODCount; lodIndex++)
				{
					MeshKey key = groupKey;
					key.LODIndex = lodIndex;
					TransformMapData& tmd = m_MeshTransformMap[key];
					tmd.ObjectIndexBase = group.ObjectIndexBase;
					tmd.VisibleObjectIndexBase = group.VisibleObjectIndexBase + lodIndex * instanceCount;
					tmd.VisibleInstanceCount = 0; // decided on the GPU
					tmd.IndirectDrawOffsetBytes = std::numeric_limits<uint32_t>::max();
					tmd.EarlyCandidateCount = instanceCount;
					tmd.EarlyObjectIndexBase = group.EarlyObjectIndexBase + lodIndex * instanceCount;
					tmd.EarlyIndirectDrawOffsetBytes = std::numeric_limits<uint32_t>::max();
				}
			}

			// The shadow cull's ranges: one per (target, LOD) slot, each as large as the group.
			uint32_t shadowCursor = earlyCursor;
			for (auto& [groupKey, group] : m_ShadowCullGroups)
			{
				group.OutputBase = shadowCursor;
				shadowCursor += ShadowCullTargetCount * group.LODCount * (uint32_t)group.ObjectIndices.size();
			}

			requiredObjectIndexCount = shadowCursor;
			requiredVisibleObjectIndexCount = visibleCursor;
		}
		requiredObjectIndexCount = glm::max(requiredObjectIndexCount, (uint32_t)objectIndexData.size());
		requiredVisibleObjectIndexCount = glm::max(requiredVisibleObjectIndexCount, requiredObjectIndexCount);

		// One cull record per group: its late draws' args, then (opaque) its early draws' args.
		m_EarlyCullDrawCount = 0;
		if (drawCullGroups)
		{
			for (auto& [groupKey, group] : m_CullGroups)
			{
				const uint32_t instanceCount = (uint32_t)group.ObjectIndices.size();
				MeshCullDrawData cullDraw;
				cullDraw.ObjectIndexBase = group.ObjectIndexBase;
				cullDraw.InstanceCount = instanceCount;
				cullDraw.VisibleObjectIndexBase = group.VisibleObjectIndexBase;
				cullDraw.IndirectArgsBase = (uint32_t)indirectDrawData.size();
				cullDraw.LODCountAndFlags = group.LODCount | (group.Transparent ? 0u : MeshCullEarlyDrawFlag);
				for (uint32_t lodIndex = 1; lodIndex < group.LODCount; lodIndex++)
					cullDraw.LODDistanceMultipliers[lodIndex - 1] = group.MeshSource->GetSubmeshLOD(group.SubmeshIndex, lodIndex).DistanceMultiplier;
				cullDraw.EarlyObjectIndexBase = group.EarlyObjectIndexBase;
				cullDraw.MaxDrawDistance = GetMaxDrawDistance(*group.MeshSource);

				const uint32_t argsSets = group.Transparent ? 1u : 2u;
				const uint32_t batchSize = IndirectBatchSize(group.LODCount, group.Transparent);
				for (uint32_t argsSet = 0; argsSet < argsSets; argsSet++)
				{
					for (uint32_t lodIndex = 0; lodIndex < group.LODCount; lodIndex++)
					{
						MeshKey key = groupKey;
						key.LODIndex = lodIndex;
						TransformMapData& tmd = m_MeshTransformMap[key];
						tmd.IndirectCount = batchSize;
						const uint32_t offsetBytes = (uint32_t)(indirectDrawData.size() * sizeof(DrawIndexedIndirectCommand));
						if (argsSet == 0)
							tmd.IndirectDrawOffsetBytes = offsetBytes;
						else
							tmd.EarlyIndirectDrawOffsetBytes = offsetBytes;

						const SubmeshLOD lod = group.MeshSource->GetSubmeshLOD(group.SubmeshIndex, lodIndex);
						DrawIndexedIndirectCommand args;
						args.IndexCount = lod.IndexCount;
						args.InstanceCount = 0; // written by the cull
						args.FirstIndex = lod.BaseIndex;
						args.VertexOffset = (int32_t)lod.BaseVertex;
						args.FirstInstance = batchSize > 1 ? lodIndex * instanceCount : 0;
						indirectDrawData.push_back(args);
					}
				}

				meshCullDrawData.push_back(cullDraw);
				if (!group.Transparent)
					m_EarlyCullDrawCount++;
			}
		}

		auto registerIndirectDraws = [this, &meshCullDrawData, &indirectDrawData](const DrawCommandList& drawList, const DrawCommandOrder& drawOrder)
			{
				for (const MeshKey& key : drawOrder)
				{
					const auto drawIt = drawList.find(key);
					if (drawIt == drawList.end())
						continue;

					const StaticDrawCommand& dc = drawIt->second;
					auto transformIt = m_MeshTransformMap.find(key);
					if (transformIt == m_MeshTransformMap.end())
						continue;

					auto& tmd = transformIt->second;
					if (tmd.IndirectDrawOffsetBytes != std::numeric_limits<uint32_t>::max())
						continue;

					MeshCullDrawData cullDraw;
					cullDraw.ObjectIndexBase = tmd.ObjectIndexBase;
					cullDraw.InstanceCount = (uint32_t)tmd.ObjectIndices.size();
					cullDraw.VisibleObjectIndexBase = tmd.VisibleObjectIndexBase;
					cullDraw.IndirectArgsBase = (uint32_t)indirectDrawData.size();
					meshCullDrawData.push_back(cullDraw);
					tmd.IndirectDrawOffsetBytes = cullDraw.IndirectArgsBase * (uint32_t)sizeof(DrawIndexedIndirectCommand);
					BuildIndirectDrawCommand(dc, tmd, indirectDrawData);
				}
			};

		registerIndirectDraws(GetMeshPass(MeshPassType::SelectedMask).DrawList, GetMeshPass(MeshPassType::SelectedMask).DrawOrder);
		registerIndirectDraws(GetMeshPass(MeshPassType::Opaque).DrawList, GetMeshPass(MeshPassType::Opaque).DrawOrder);
		registerIndirectDraws(GetMeshPass(MeshPassType::Transparent).DrawList, GetMeshPass(MeshPassType::Transparent).DrawOrder);
		registerIndirectDraws(GetMeshPass(MeshPassType::PhysicsCollider).DrawList, GetMeshPass(MeshPassType::PhysicsCollider).DrawOrder);
		m_MeshCullDrawCount = (uint32_t)meshCullDrawData.size();

		// Shadow cull groups (ShadowCulling.glsl): their records after the main view's, then the frustum
		// planes (the CPU's own, so the GPU tests what GetDirectionalShadowCascadeMask would).
		m_ShadowCullDrawCount = 0;
		const bool hadMovingGroups = m_DynamicShadowCullDrawCount != 0;
		m_DynamicShadowCullDrawCount = 0;
		m_ShadowCullRecordBase = (uint32_t)meshCullDrawData.size();
		if (drawCullGroups && !m_ShadowCullGroups.empty())
		{
			// Pack moving records from the front and static records from the back. On a
			// cache hit dispatch only the prefix. Each record carries its own output offsets.
			m_ShadowCullDrawCount = (uint32_t)m_ShadowCullGroups.size();
			meshCullDrawData.resize(m_ShadowCullRecordBase + m_ShadowCullDrawCount);
			uint32_t staticBegin = m_ShadowCullDrawCount;
			for (auto& [groupKey, group] : m_ShadowCullGroups)
			{
				const uint32_t instanceCount = (uint32_t)group.ObjectIndices.size();
				group.IndirectArgsBase = (uint32_t)indirectDrawData.size();
				const uint32_t batchSize = IndirectBatchSize(group.LODCount);

				// Args in slot order: target * LODCount + lod.
				for (uint32_t target = 0; target < ShadowCullTargetCount; target++)
				{
					for (uint32_t lodIndex = 0; lodIndex < group.LODCount; lodIndex++)
					{
						const SubmeshLOD lod = group.MeshSource->GetSubmeshLOD(group.SubmeshIndex, lodIndex);
						DrawIndexedIndirectCommand args;
						args.IndexCount = lod.IndexCount;
						args.InstanceCount = 0; // written by the cull
						args.FirstIndex = lod.BaseIndex;
						args.VertexOffset = (int32_t)lod.BaseVertex;
						args.FirstInstance = batchSize > 1 ? lodIndex * instanceCount : 0;
						indirectDrawData.push_back(args);
					}
				}

				for (uint32_t lodIndex = 0; lodIndex < group.LODCount; lodIndex++)
				{
					MeshKey key = groupKey;
					key.LODIndex = lodIndex;
					ShadowTransformMapData& shadowTmd = m_ShadowMeshTransformMap[key];
					auto setTarget = [&](TransformMapData& tmd, uint32_t target)
						{
							const uint32_t slot = target * group.LODCount + lodIndex;
							tmd.ObjectIndexBase = group.OutputBase + slot * instanceCount;
							tmd.IndirectCount = batchSize;
							tmd.IndirectDrawOffsetBytes = (group.IndirectArgsBase + slot) * (uint32_t)sizeof(DrawIndexedIndirectCommand);
							tmd.VisibleInstanceCount = instanceCount; // candidates; the cull decides
						};
					for (uint32_t cascade = 0; cascade < ShadowCascadeCount; cascade++)
						setTarget(shadowTmd.Cascades[cascade], cascade);
					setTarget(shadowTmd.Spot, ShadowCascadeCount);
				}

				MeshCullDrawData cullDraw;
				cullDraw.ObjectIndexBase = group.ObjectIndexBase;
				cullDraw.InstanceCount = instanceCount;
				cullDraw.VisibleObjectIndexBase = group.OutputBase;
				cullDraw.IndirectArgsBase = group.IndirectArgsBase;
				cullDraw.LODCountAndFlags = group.LODCount;
				for (uint32_t lodIndex = 1; lodIndex < group.LODCount; lodIndex++)
					cullDraw.LODDistanceMultipliers[lodIndex - 1] = group.MeshSource->GetSubmeshLOD(group.SubmeshIndex, lodIndex).DistanceMultiplier;
				cullDraw.MaxDrawDistance = GetMaxDrawDistance(*group.MeshSource);
				const uint32_t record = groupKey.StaticShadowCaster ? --staticBegin : m_DynamicShadowCullDrawCount++;
				meshCullDrawData[m_ShadowCullRecordBase + record] = cullDraw;
			}

			// Six planes per frustum: the four cascades, then each spot tile.
			std::vector<glm::vec4>& planes = m_ScratchShadowCullPlanes;
			planes.clear();
			for (uint32_t cascade = 0; cascade < ShadowCascadeCount; cascade++)
				planes.insert(planes.end(), std::begin(m_ShadowCascadeFrustums[cascade].Planes), std::end(m_ShadowCascadeFrustums[cascade].Planes));
			for (uint32_t spot = 0; spot < m_SpotShadowFrustumCount; spot++)
				planes.insert(planes.end(), std::begin(m_SpotShadowFrustums[spot].Planes), std::end(m_SpotShadowFrustums[spot].Planes));
			while (planes.size() % 3 != 0)
				planes.emplace_back(0.0f);

			m_ShadowCullFrustumBase = (uint32_t)meshCullDrawData.size() * 3u;
			const size_t planeRecordStart = meshCullDrawData.size();
			meshCullDrawData.resize(planeRecordStart + planes.size() / 3);
			static_assert(sizeof(MeshCullDrawData) == 3 * sizeof(glm::vec4));
			std::memcpy(&meshCullDrawData[planeRecordStart], planes.data(), planes.size() * sizeof(glm::vec4));
		}

		BuildSkinnedCulling(indirectDrawData);

		uint64_t staticDirectionalShadowCasterHash = 0;
		uint64_t dynamicDirectionalShadowCasterHash = 0;
		uint64_t staticSpotShadowCasterHash = 0;
		uint64_t dynamicSpotShadowCasterHash = 0;
		CalculateShadowCasterHashes(staticDirectionalShadowCasterHash, dynamicDirectionalShadowCasterHash, staticSpotShadowCasterHash, dynamicSpotShadowCasterHash);

		// GPU groups are absent from the CPU hashes. Refresh the dynamic overlay while they
		// move and once after the last group leaves, to restore the clean static depth.
		const bool refreshMovingShadows = hadMovingGroups || m_DynamicShadowCullDrawCount != 0;
		bool groupStaticShadowCastersChanged = false;
		if (m_UseGPUCullGroups && m_CullGroupsSubmitted)
		{
			const ShadowCullCameraState cameraState = GetShadowCullCameraState();
			groupStaticShadowCastersChanged = m_ShadowStaticCasterSetHash != m_LastShadowStaticCasterSetHash
				|| !m_ShadowCullCameraStateValid
				|| !(cameraState == m_ShadowCullCameraState);
			m_LastShadowStaticCasterSetHash = m_ShadowStaticCasterSetHash;
			m_ShadowCullCameraState = cameraState;
			m_ShadowCullCameraStateValid = true;
		}
		// A draw distance adds and removes casters as the camera moves: the cached maps follow in steps.
		constexpr float shadowDrawDistanceStep = 2.0f;
		if (m_UseGPUCullGroups && (m_Options.MaxDrawDistance > 0.0f || m_ShadowCastersHaveDrawDistance)
			&& glm::distance(m_SceneData.CameraPosition, m_ShadowDrawDistancePosition) > shadowDrawDistanceStep)
			groupStaticShadowCastersChanged = true;
		if (groupStaticShadowCastersChanged)
			m_ShadowDrawDistancePosition = m_SceneData.CameraPosition;
		// The spot atlas has no margin to leave: its casters' LODs follow the camera in steps.
		constexpr float spotShadowLODDistance = 2.0f;
		const bool spotShadowLODsStale = m_UseGPUCullGroups && m_SpotShadowCount > 0
			&& glm::distance(m_SceneData.CameraPosition, m_SpotShadowLODPosition) > spotShadowLODDistance;
		if (spotShadowLODsStale || groupStaticShadowCastersChanged)
			m_SpotShadowLODPosition = m_SceneData.CameraPosition;

		for (ShadowCasterMotionState& state : m_ShadowCasterMotion)
		{
			if (state.Tracked && m_ShadowMotionFrameIndex - state.LastTouchedFrame > Renderer::GetConfig().FramesInFlight + StaticShadowCasterStableFrames)
				state = {};
		}

		const auto& dirLight = m_SceneData.SceneLightEnvironment.DirectionalLights[0];
		const bool directionalShadowsEnabled = dirLight.Intensity > 0.0f && dirLight.CastShadows;
		const bool staticDirectionalShadowCastersChanged = staticDirectionalShadowCasterHash != m_LastStaticShadowCasterHash || groupStaticShadowCastersChanged;
		const bool dynamicDirectionalShadowCastersChanged = refreshMovingShadows || dynamicDirectionalShadowCasterHash != m_LastDynamicShadowCasterHash;
		const bool staticSpotShadowCastersChanged = staticSpotShadowCasterHash != m_LastStaticSpotShadowCasterHash || groupStaticShadowCastersChanged
			|| spotShadowLODsStale;
		const bool dynamicSpotShadowCastersChanged = refreshMovingShadows || dynamicSpotShadowCasterHash != m_LastDynamicSpotShadowCasterHash;
		if (!directionalShadowsEnabled || !m_DynamicShadowCullDrawCount || staticDirectionalShadowCastersChanged)
			m_ShadowDrawTrial = {};
		if (staticDirectionalShadowCastersChanged)
			InvalidateStaticShadowCascades();
		if (staticSpotShadowCastersChanged)
			m_StaticSpotShadowMapCacheValid = false;
		if (directionalShadowsEnabled
			&& (!m_DirectionalShadowMapCacheValid
				|| !AreStaticShadowCascadesValid()
				|| dynamicDirectionalShadowCastersChanged))
		{
			m_DirectionalShadowMapNeedsRender = true;
		}
		if (m_SpotShadowCount > 0
			&& (!m_SpotShadowMapCacheValid
				|| !m_StaticSpotShadowMapCacheValid
				|| staticSpotShadowCastersChanged
				|| dynamicSpotShadowCastersChanged))
		{
			m_SpotShadowMapNeedsRender = true;
		}
		m_LastStaticShadowCasterHash = staticDirectionalShadowCasterHash;
		m_LastDynamicShadowCasterHash = dynamicDirectionalShadowCasterHash;
		m_LastStaticSpotShadowCasterHash = staticSpotShadowCasterHash;
		m_LastDynamicSpotShadowCasterHash = dynamicSpotShadowCasterHash;

		// ── 2. Upload GPUScene tails, ObjectIndexes, culling data, and indirect args
		m_UploadCommandBuffer->Begin();

		// Persistent GPUScene rows: upload only the rows dirtied by recent syncs
		// instead of the full instance array every frame. A dirty range must be
		// written once per frame-in-flight buffer, so each sync's ranges are
		// queued as an "epoch" replayed FramesInFlight times with fresh row data
		// (newer content in an older slot is still correct — everything converges
		// to latest). Full uploads run on scene switch / instance-count change /
		// buffer growth (high-water tracked, so a mid-steady-state Resize is
		// impossible), and adaptively when the dirty volume exceeds a full array.
		std::vector<GPUSceneInstanceData> gpuSceneInstanceData;
		std::vector<GPUSceneDirtyRange> gpuSceneRangeList;
		std::vector<GPUSceneInstanceData> gpuSceneRangeRows;
		if (submittedGPUScene)
		{
			const std::vector<GPUSceneInstanceData>& instances = submittedGPUScene->GetInstances();

			const uint32_t totalInstancesThisFrame = persistentGPUSceneInstanceCount + (uint32_t)m_TransientGPUSceneInstances.size();
			const bool sceneChanged = (const void*)submittedGPUScene != m_LastGPUSceneKey
				|| persistentGPUSceneInstanceCount != m_LastGPUSceneInstanceCount
				|| totalInstancesThisFrame > m_GPUSceneMaxTotalInstancesSeen;
			if (sceneChanged)
			{
				m_GPUSceneFullUploadsRemaining = glm::max(m_GPUSceneFullUploadsRemaining, Renderer::GetConfig().FramesInFlight);
				m_LastGPUSceneKey = (const void*)submittedGPUScene;
				m_LastGPUSceneInstanceCount = persistentGPUSceneInstanceCount;
				m_GPUSceneMaxTotalInstancesSeen = glm::max(m_GPUSceneMaxTotalInstancesSeen, totalInstancesThisFrame);
				m_PendingGPUSceneRangeUploads.clear();
			}

			if (m_GPUSceneFullUploadsRemaining == 0)
			{
				const std::vector<GPUSceneDirtyRange>& dirtyRanges = submittedGPUScene->GetDirtyRanges();
				if (!dirtyRanges.empty())
				{
					GPUSceneRangeUploadEpoch& epoch = m_PendingGPUSceneRangeUploads.emplace_back();
					epoch.RemainingUploads = Renderer::GetConfig().FramesInFlight;
					epoch.Ranges.assign(dirtyRanges.begin(), dirtyRanges.end());
				}

				// Flatten all pending epochs into one range list + row payload
				// (rows re-copied from the current arrays: freshest data wins).
				size_t pendingRows = 0;
				for (const GPUSceneRangeUploadEpoch& epoch : m_PendingGPUSceneRangeUploads)
					for (const GPUSceneDirtyRange& range : epoch.Ranges)
						pendingRows += range.InstanceCount;

				if (pendingRows >= instances.size() && !instances.empty())
				{
					// Cheaper to re-upload everything.
					m_GPUSceneFullUploadsRemaining = Renderer::GetConfig().FramesInFlight;
					m_PendingGPUSceneRangeUploads.clear();
				}
				else if (pendingRows > 0)
				{
					gpuSceneRangeRows.reserve(pendingRows);
					for (GPUSceneRangeUploadEpoch& epoch : m_PendingGPUSceneRangeUploads)
					{
						for (const GPUSceneDirtyRange& range : epoch.Ranges)
						{
							const uint32_t first = glm::min(range.FirstInstance, (uint32_t)instances.size());
							const uint32_t count = glm::min(range.InstanceCount, (uint32_t)instances.size() - first);
							if (count == 0)
								continue;

							gpuSceneRangeList.push_back({ first, count });
							gpuSceneRangeRows.insert(gpuSceneRangeRows.end(), instances.begin() + first, instances.begin() + first + count);
						}
						epoch.RemainingUploads--;
					}
					std::erase_if(m_PendingGPUSceneRangeUploads, [](const GPUSceneRangeUploadEpoch& epoch) { return epoch.RemainingUploads == 0; });
				}
			}

			if (m_GPUSceneFullUploadsRemaining > 0)
			{
				m_GPUSceneFullUploadsRemaining--;
				m_PendingGPUSceneRangeUploads.clear();
				gpuSceneInstanceData = instances;
			}
		}

		std::vector<GPUSceneInstanceData> transientGPUSceneData = m_TransientGPUSceneInstances;
		for (uint32_t transientIndex = 0; transientIndex < transientGPUSceneData.size(); transientIndex++)
		{
			transientGPUSceneData[transientIndex].ObjectData.z = persistentGPUSceneInstanceCount + transientIndex;

			const RenderMaterialID materialID = transientGPUSceneData[transientIndex].Metadata.z;
			if (IsTransientRenderMaterialID(materialID))
			{
				const uint32_t transientMaterialIndex = DecodeTransientRenderMaterialIndex(materialID);
				transientGPUSceneData[transientIndex].Metadata.z = transientMaterialIndex < transientGPUMaterialData.size()
					? persistentMaterialCount + transientMaterialIndex
					: InvalidRenderMaterialID;
			}
		}

		// Built only when the Renderer Debugger panel asked for it this frame —
		// the validation loops below are O(instances + materials) CPU work that
		// exists purely to populate that panel.
		if (m_GPUSceneDebugSnapshotRequested)
		{
			m_GPUSceneDebugSnapshotRequested = false;

			GPUSceneDebugSnapshot snapshot;
			snapshot.PersistentInstanceCount = persistentGPUSceneInstanceCount;
			snapshot.TransientInstanceCount = (uint32_t)transientGPUSceneData.size();
			snapshot.TotalUploadedInstanceCount = snapshot.PersistentInstanceCount + snapshot.TransientInstanceCount;
			snapshot.ObjectIndexCount = (uint32_t)objectIndexData.size();
			snapshot.VisibleObjectIndexCount = (uint32_t)visibleObjectIndexData.size();
			snapshot.MeshCullDrawCount = (uint32_t)meshCullDrawData.size();
			snapshot.IndirectDrawCount = (uint32_t)indirectDrawData.size();
			snapshot.PersistentMaterialCount = persistentMaterialCount;
			snapshot.TransientMaterialCount = (uint32_t)transientGPUMaterialData.size();
			snapshot.UploadedMaterialCount = uploadedMaterialCount;
			snapshot.PersistentTextureCount = persistentTextureCount;
			snapshot.TransientTextureCount = (uint32_t)m_TransientGPUTextureSlots.size();
			snapshot.UploadedTextureCount = uploadedTextureCount;
			snapshot.MissingTextureDescriptorCount = missingTextureDescriptorCount;
			snapshot.TextureTableOverflowCount = textureTableOverflowCount;

			if (m_SubmittedRenderScene)
			{
				const RenderSceneSyncStats& syncStats = m_SubmittedRenderScene->GetLastSyncStats();
				snapshot.ActivePrimitiveCount = syncStats.StaticMeshProxyCount;
				snapshot.VisiblePrimitiveCount = syncStats.VisibleStaticMeshProxyCount;
			}

			if (submittedGPUScene)
			{
				snapshot.DirtyInstanceCount = submittedGPUScene->GetDirtyInstanceCount();
				snapshot.DirtyRangeCount = (uint32_t)submittedGPUScene->GetDirtyRanges().size();
			}

			if (submittedMaterialScene)
			{
				snapshot.DirtyMaterialCount = submittedMaterialScene->GetDirtyMaterialCount();
				snapshot.DirtyMaterialRangeCount = (uint32_t)submittedMaterialScene->GetDirtyRanges().size();
			}

			if (submittedTextureScene)
			{
				snapshot.DirtyTextureCount = submittedTextureScene->GetDirtyTextureCount();
				snapshot.DirtyTextureRangeCount = (uint32_t)submittedTextureScene->GetDirtyRanges().size();
			}

			for (uint32_t objectIndex : objectIndexData)
			{
				if (objectIndex >= snapshot.TotalUploadedInstanceCount)
					snapshot.InvalidObjectIndexCount++;
			}

			for (uint32_t objectIndex : visibleObjectIndexData)
			{
				if (objectIndex >= snapshot.TotalUploadedInstanceCount)
					snapshot.InvalidVisibleObjectIndexCount++;
			}

			std::vector<uint32_t> materialReferenceCounts(uploadedMaterialCount, 0);
			auto validateInstance = [&snapshot, uploadedMaterialCount, &materialReferenceCounts](const GPUSceneInstanceData& data, uint32_t expectedInstanceID, bool persistent)
				{
					snapshot.MaxMaterialIndex = glm::max(snapshot.MaxMaterialIndex, data.Metadata.z);

					if (data.Metadata.z >= uploadedMaterialCount)
					{
						snapshot.InvalidMaterialIDCount++;
					}
					else
					{
						materialReferenceCounts[data.Metadata.z]++;
					}

					if (!IsFiniteTransformRows(data.PreviousTransformRows))
						snapshot.InvalidPreviousTransformCount++;

					if (!IsFiniteVec4(data.BoundsSphere) || data.BoundsSphere.w <= 0.0f)
						snapshot.InvalidBoundsCount++;

					if (data.ObjectData.z != expectedInstanceID)
						snapshot.InvalidStoredInstanceIDCount++;

					if (!persistent)
						return;

					if (data.Metadata.x == InvalidRenderPrimitiveID)
						snapshot.PersistentInvalidPrimitiveIDCount++;

					if (data.ObjectData.x == 0 && data.ObjectData.y == 0)
						snapshot.MissingPersistentObjectIDCount++;
				};

			// Validate against the GPUScene source array directly — the local
			// full-copy vector is empty on dirty-range-only frames.
			if (persistentGPUSceneInstances)
			{
				for (uint32_t instanceIndex = 0; instanceIndex < (uint32_t)persistentGPUSceneInstances->size(); instanceIndex++)
					validateInstance((*persistentGPUSceneInstances)[instanceIndex], instanceIndex, true);
			}

			for (uint32_t transientIndex = 0; transientIndex < transientGPUSceneData.size(); transientIndex++)
				validateInstance(transientGPUSceneData[transientIndex], persistentGPUSceneInstanceCount + transientIndex, false);

			auto validateMaterial = [&snapshot, &materialReferenceCounts, uploadedTextureCount](const GPUMaterialData& data, uint32_t materialID)
				{
					if (materialID == InvalidRenderMaterialID && materialReferenceCounts[materialID] == 0)
						return;

					if (HasGPUMaterialFlag(data.Metadata.x, GPUMaterialFlags::Missing))
						snapshot.MissingMaterialCount++;
					if (HasGPUMaterialFlag(data.Metadata.x, GPUMaterialFlags::MissingTexture))
						snapshot.MissingTextureCount++;

					for (uint32_t textureSlot = 0; textureSlot < 4; textureSlot++)
					{
						const GPUTextureIndex textureIndex = data.TextureIndices[textureSlot];
						if (textureIndex != InvalidGPUTextureIndex && textureIndex >= uploadedTextureCount)
							snapshot.InvalidTextureIndexCount++;
					}
				};

			for (uint32_t materialIndex = 0; materialIndex < gpuMaterialData.size(); materialIndex++)
				validateMaterial(gpuMaterialData[materialIndex], materialIndex);
			for (uint32_t materialIndex = 0; materialIndex < transientGPUMaterialData.size(); materialIndex++)
				validateMaterial(transientGPUMaterialData[materialIndex], persistentMaterialCount + materialIndex);

			if (snapshot.InvalidObjectIndexCount > 0 || snapshot.InvalidVisibleObjectIndexCount > 0)
			{
				snapshot.Diagnostics.push_back(std::format(
					"Object index buffer contains out-of-range GPUScene rows: {} total, {} visible.",
					snapshot.InvalidObjectIndexCount,
					snapshot.InvalidVisibleObjectIndexCount));
			}

			if (snapshot.InvalidBoundsCount > 0)
				snapshot.Diagnostics.push_back(std::format("{} GPUScene instance(s) have invalid or empty bounds.", snapshot.InvalidBoundsCount));
			if (snapshot.InvalidPreviousTransformCount > 0)
				snapshot.Diagnostics.push_back(std::format("{} GPUScene instance(s) have non-finite previous transforms.", snapshot.InvalidPreviousTransformCount));
			if (snapshot.InvalidStoredInstanceIDCount > 0)
				snapshot.Diagnostics.push_back(std::format("{} GPUScene instance(s) have ObjectData.z that does not match the uploaded row.", snapshot.InvalidStoredInstanceIDCount));
			if (snapshot.InvalidMaterialIDCount > 0)
				snapshot.Diagnostics.push_back(std::format("{} GPUScene instance(s) reference material rows outside the uploaded material table.", snapshot.InvalidMaterialIDCount));
			if (snapshot.PersistentInvalidPrimitiveIDCount > 0)
				snapshot.Diagnostics.push_back(std::format("{} persistent GPUScene instance(s) are missing stable primitive IDs.", snapshot.PersistentInvalidPrimitiveIDCount));
			if (snapshot.MissingPersistentObjectIDCount > 0)
				snapshot.Diagnostics.push_back(std::format("{} persistent GPUScene instance(s) are missing entity object IDs.", snapshot.MissingPersistentObjectIDCount));
			if (snapshot.MissingMaterialCount > 0)
				snapshot.Diagnostics.push_back(std::format("{} GPU material row(s) are using the missing-material fallback.", snapshot.MissingMaterialCount));
			if (snapshot.MissingTextureCount > 0)
				snapshot.Diagnostics.push_back(std::format("{} GPU material row(s) reference at least one missing texture.", snapshot.MissingTextureCount));
			if (snapshot.InvalidTextureIndexCount > 0)
				snapshot.Diagnostics.push_back(std::format("{} GPU material texture index reference(s) are outside the uploaded texture table.", snapshot.InvalidTextureIndexCount));
			if (snapshot.MissingTextureDescriptorCount > 0)
				snapshot.Diagnostics.push_back(std::format("{} GPU texture table slot(s) fell back to the default white texture.", snapshot.MissingTextureDescriptorCount));
			if (snapshot.TextureTableOverflowCount > 0)
				snapshot.Diagnostics.push_back(std::format("GPU texture table overflowed by {} texture row(s). The bindless table holds {} (BindlessTextureTable::MaxCapacity, clamped by the GPU).", snapshot.TextureTableOverflowCount, MaxGPUTextureSceneTextures()));

			m_GPUSceneDebugSnapshot = std::move(snapshot);
		}

		if (!objectIndexData.empty()
			|| !visibleObjectIndexData.empty()
			|| !meshCullDrawData.empty()
			|| !indirectDrawData.empty()
			|| !gpuSceneInstanceData.empty()
			|| !gpuSceneRangeRows.empty()
			|| !transientGPUSceneData.empty()
			|| !gpuMaterialData.empty()
			|| !transientGPUMaterialData.empty())
		{
			const uint32_t persistentSceneCount = persistentGPUSceneInstanceCount;
			const uint32_t persistentGPUMaterialCount = persistentMaterialCount;
			Ref<SceneRenderer> instance = this;

			// Init-captures: one copy per vector instead of the previous
			// local-copy-then-capture-copy. Scratch-backed vectors (reused next
			// frame) are copied; the frame-local GPUScene vectors are moved —
			// nothing reads them after this block.
			Renderer::Submit([instance,
				indexData = objectIndexData,
				visibleIndexData = visibleObjectIndexData,
				cullDrawData = meshCullDrawData,
				indirectCommands = indirectDrawData,
				gpuSceneData = std::move(gpuSceneInstanceData),
				sceneRangeList = std::move(gpuSceneRangeList),
				sceneRangeRows = std::move(gpuSceneRangeRows),
				transientSceneData = std::move(transientGPUSceneData),
				materialData = gpuMaterialData,
				transientMaterialData = transientGPUMaterialData,
				virtualTextures = feedbackGeneration ? m_TextureStreamingCache->GetVirtualMapping()
					: std::unordered_map<GPUTextureIndex, GPUTextureIndex>{},
				requiredObjectIndexCount, requiredVisibleObjectIndexCount,
				persistentSceneCount, persistentGPUMaterialCount]() mutable {

				Ref<RenderCommandBuffer> cmd = instance->m_UploadCommandBuffer;

				// Grow ObjectIndexes SSBO if needed. Both buffers also hold the ranges the culls fill.
				if (!indexData.empty())
				{
					const uint32_t indexBytes = (uint32_t)(sizeof(uint32_t) * indexData.size());
					const uint32_t objectBytes = (uint32_t)(sizeof(uint32_t) * requiredObjectIndexCount);
					if (instance->m_SBSObjectIndexes->RT_Get()->GetSize() < objectBytes)
						instance->m_SBSObjectIndexes->Resize(objectBytes * 2u);
					instance->m_SBSObjectIndexes->RT_Get()->RT_SetData(cmd, indexData.data(), indexBytes);

					const uint32_t visibleBytes = (uint32_t)(sizeof(uint32_t) * requiredVisibleObjectIndexCount);
					if (instance->m_SBSVisibleObjectIndexes->RT_Get()->GetSize() < visibleBytes)
						instance->m_SBSVisibleObjectIndexes->Resize(visibleBytes * 2u);
				}

				if (!visibleIndexData.empty())
				{
					const uint32_t visibleIndexBytes = (uint32_t)(sizeof(uint32_t) * visibleIndexData.size());
					instance->m_SBSVisibleObjectIndexes->RT_Get()->RT_SetData(cmd, visibleIndexData.data(), visibleIndexBytes);
				}

				if (!cullDrawData.empty())
				{
					const uint32_t cullDrawBytes = (uint32_t)(sizeof(MeshCullDrawData) * cullDrawData.size());
					if (instance->m_SBSMeshCullDrawData->RT_Get()->GetSize() < cullDrawBytes)
						instance->m_SBSMeshCullDrawData->Resize(cullDrawBytes * 2u);
					instance->m_SBSMeshCullDrawData->RT_Get()->RT_SetData(cmd, cullDrawData.data(), cullDrawBytes);
				}

				if (!indirectCommands.empty())
				{
					const uint32_t indirectBytes = (uint32_t)(sizeof(DrawIndexedIndirectCommand) * indirectCommands.size());
					if (instance->m_SBSIndirectDrawCommands->RT_Get()->GetSize() < indirectBytes)
						instance->m_SBSIndirectDrawCommands->Resize(indirectBytes * 2u);
					instance->m_SBSIndirectDrawCommands->RT_Get()->RT_SetData(cmd, indirectCommands.data(), indirectBytes);
				}

				const uint32_t totalGPUSceneInstances = persistentSceneCount + (uint32_t)transientSceneData.size();
				if (totalGPUSceneInstances > 0)
				{
					const uint32_t gpuSceneBytes = totalGPUSceneInstances * (uint32_t)sizeof(GPUSceneInstanceData);
					if (instance->m_SBSGPUSceneInstances->RT_Get()->GetSize() < gpuSceneBytes)
						instance->m_SBSGPUSceneInstances->Resize(gpuSceneBytes * 2u);
				}

				// Full persistent upload (startup / scene switch / count change /
				// dirty volume exceeding a full array), repeated once per
				// frame-in-flight buffer by the main-thread counter.
				if (!gpuSceneData.empty())
				{
					const uint32_t uploadBytes = (uint32_t)(gpuSceneData.size() * sizeof(GPUSceneInstanceData));
					instance->m_SBSGPUSceneInstances->RT_Get()->RT_SetData(cmd, gpuSceneData.data(), uploadBytes);
				}

				// Steady state: write only the dirty ranges (flattened epoch
				// payload; each sync's ranges replay once per frame in flight).
				if (!sceneRangeRows.empty())
				{
					size_t sourceRow = 0;
					for (const GPUSceneDirtyRange& range : sceneRangeList)
					{
						const uint32_t uploadBytes = range.InstanceCount * (uint32_t)sizeof(GPUSceneInstanceData);
						const uint32_t uploadOffset = range.FirstInstance * (uint32_t)sizeof(GPUSceneInstanceData);
						instance->m_SBSGPUSceneInstances->RT_Get()->RT_SetData(cmd, sceneRangeRows.data() + sourceRow, uploadBytes, uploadOffset);
						sourceRow += range.InstanceCount;
					}
				}

				if (!transientSceneData.empty())
				{
					const uint32_t uploadBytes = (uint32_t)(transientSceneData.size() * sizeof(GPUSceneInstanceData));
					const uint32_t uploadOffset = persistentSceneCount * (uint32_t)sizeof(GPUSceneInstanceData);
					instance->m_SBSGPUSceneInstances->RT_Get()->RT_SetData(cmd, transientSceneData.data(), uploadBytes, uploadOffset);
				}

				const uint32_t totalGPUMaterials = persistentGPUMaterialCount + (uint32_t)transientMaterialData.size();
				if (totalGPUMaterials > 0)
				{
					const uint32_t gpuMaterialBytes = totalGPUMaterials * (uint32_t)sizeof(GPUMaterialData);
					if (instance->m_SBSGPUMaterials->RT_Get()->GetSize() < gpuMaterialBytes)
						instance->m_SBSGPUMaterials->Resize(gpuMaterialBytes * 2u);
				}

				if (!virtualTextures.empty())
				{
					const auto encode = [&virtualTextures](GPUTextureIndex& index) {
						if (const auto slot = virtualTextures.find(index); slot != virtualTextures.end())
							index = TextureStreamingCache::VirtualTextureBit | slot->second;
					};
					const auto encodeMaterials = [&encode](std::vector<GPUMaterialData>& materials) {
						for (GPUMaterialData& material : materials)
						{
							for (uint32_t channel = 0; channel < 4; ++channel)
								encode(material.TextureIndices[channel]);
							for (uint32_t channel = 0; channel < 3; ++channel)
							{
								encode(material.ExtraTextureIndices[channel]);
								encode(material.DetailTextureIndices[channel]);
							}
							encode(material.TransmissionTextureIndices.x);
						}
					};
					encodeMaterials(materialData);
					encodeMaterials(transientMaterialData);
				}

				if (!materialData.empty())
				{
					const uint32_t uploadBytes = (uint32_t)(materialData.size() * sizeof(GPUMaterialData));
					instance->m_SBSGPUMaterials->RT_Get()->RT_SetData(cmd, materialData.data(), uploadBytes);
				}

				if (!transientMaterialData.empty())
				{
					const uint32_t uploadBytes = (uint32_t)(transientMaterialData.size() * sizeof(GPUMaterialData));
					const uint32_t uploadOffset = persistentGPUMaterialCount * (uint32_t)sizeof(GPUMaterialData);
					instance->m_SBSGPUMaterials->RT_Get()->RT_SetData(cmd, transientMaterialData.data(), uploadBytes, uploadOffset);
				}
			});
		}

		// Skinning: this frame's palettes, and room for every skinned copy (the skinning pass fills it).
		if (!m_SkinnedMeshes.empty())
		{
			Ref<SceneRenderer> skinInstance = this;
			Renderer::Submit([skinInstance, palette = m_SkinPaletteData, vertexTotal = m_SkinnedVertexTotal]() mutable
			{
				Ref<RenderCommandBuffer> cmd = skinInstance->m_UploadCommandBuffer;
				const uint32_t paletteBytes = (uint32_t)(palette.size() * sizeof(glm::mat4));
				if (skinInstance->m_SBSSkinPalette->RT_Get()->GetSize() < paletteBytes)
					skinInstance->m_SBSSkinPalette->Resize(paletteBytes * 2u);
				skinInstance->m_SBSSkinPalette->RT_Get()->RT_SetData(cmd, palette.data(), paletteBytes);

				const uint32_t vertexBytes = vertexTotal * (uint32_t)sizeof(PackedVertex);
				if (skinInstance->m_SBSSkinnedVertices->RT_Get()->GetSize() < vertexBytes)
					skinInstance->m_SBSSkinnedVertices->Resize(vertexBytes * 2u);
			});
		}
		if (!m_SkinnedCullData.empty())
		{
			std::vector<glm::uvec4> dispatches; // x written by SkinnedCulling.glsl, w the mesh's groups
			dispatches.reserve(m_SkinnedMeshes.size());
			for (const SkinnedMeshFrame& skinned : m_SkinnedMeshes)
				dispatches.push_back({ 0u, 1u, 1u, (skinned.VertexCount + 63) / 64 });

			Ref<SceneRenderer> cullInstance = this;
			Renderer::Submit([cullInstance, data = m_SkinnedCullData, dispatches = std::move(dispatches)]() mutable
			{
				Ref<RenderCommandBuffer> cmd = cullInstance->m_UploadCommandBuffer;
				const uint32_t dataBytes = (uint32_t)(data.size() * sizeof(glm::uvec4));
				const uint32_t dispatchBytes = (uint32_t)(dispatches.size() * sizeof(glm::uvec4));
				if (cullInstance->m_SBSSkinnedCullData->RT_Get()->GetSize() < dataBytes)
					cullInstance->m_SBSSkinnedCullData->Resize(dataBytes * 2u);
				if (cullInstance->m_SBSSkinnedDispatchArgs->RT_Get()->GetSize() < dispatchBytes)
					cullInstance->m_SBSSkinnedDispatchArgs->Resize(dispatchBytes * 2u);
				cullInstance->m_SBSSkinnedCullData->RT_Get()->RT_SetData(cmd, data.data(), dataBytes);
				cullInstance->m_SBSSkinnedDispatchArgs->RT_Get()->RT_SetData(cmd, dispatches.data(), dispatchBytes);
			});
		}

		BuildMergedDraws();
		UploadProbesAndDecals();

		m_UploadCommandBuffer->End();
		m_UploadCommandBuffer->Submit();

		// ── 2b. Async compute (cluster build + light culling) ─────────────────
		// Depth-independent and dependent only on the camera/light UBOs uploaded
		// above, so they run on the compute queue. Their SSBO outputs feed deferred
		// lighting on the graphics queue; the graphics submit below waits on this
		// compute submission (QueueWaitForCommandList) so the reads are safe.
		// Submit independent graphics before waiting for the light grids.
		const bool asyncCompute = m_Options.EnableAsyncCompute && m_ComputeCommandBuffer;
		if (asyncCompute)
		{
			m_ComputeCommandBuffer->Begin();
			ClusterBuildPass();
			ClusterLightCullingPass();
			m_ComputeCommandBuffer->End();
			Renderer::Submit([upload = m_UploadCommandBuffer]()
			{
				Renderer::QueueWaitForCommandList(GPUQueue::Compute, GPUQueue::Graphics, upload->GetLastExecutionInstance());
			});
			m_ComputeCommandBuffer->Submit();
			m_AsyncClustersPending = true;
		}

		// ── 3. Execute render passes ──────────────────────────────────────────
		m_CommandBuffer->Begin();
		UpdateClouds();
		UpdateWater();
		UpdateVolumetricFog();
		if (feedbackGeneration)
			PrepareVirtualTextureFeedback();

		// The graph is rebuilt every frame (cheap — keeps execute callbacks and image
		// refs current), but Compile() — the lifetime/alias analysis, by far the heavier
		// half — is skipped while the graph's structure is unchanged. Execute() consumes
		// only ExecutionOrder, which is a pure function of that structure, so reusing the
		// cached result is correct even if the underlying GPU images were reallocated.
		{
			LUX_PROFILE_SCOPE("RenderGraph::Build");
			BuildRenderGraph(true);
		}

		const uint64_t structureHash = m_RenderGraph.ComputeStructureHash();
		if (!m_RenderGraphResultValid || structureHash != m_RenderGraphStructureHash)
		{
			LUX_PROFILE_SCOPE("RenderGraph::Compile");
			m_CachedRenderGraphResult = m_RenderGraph.Compile();
			m_RenderGraphStructureHash = structureHash;
			m_RenderGraphResultValid = true;
		}
		const RenderGraph::CompileResult& renderGraphResult = m_CachedRenderGraphResult;
		if (renderGraphResult.ErrorCount > 0 || renderGraphResult.WarningCount > 0)
		{
			size_t diagnosticHash = renderGraphResult.ErrorCount;
			diagnosticHash = HashCombine(diagnosticHash, renderGraphResult.WarningCount);
			for (const RenderGraph::Diagnostic& diagnostic : renderGraphResult.Diagnostics)
			{
				if (diagnostic.Severity == RenderGraph::DiagnosticSeverity::Info)
					continue;

				diagnosticHash = HashCombine(diagnosticHash, static_cast<uint64_t>(diagnostic.Code));
				diagnosticHash = HashCombine(diagnosticHash, diagnostic.PassIndex);
				diagnosticHash = HashCombine(diagnosticHash, diagnostic.Resource);
				diagnosticHash = HashCombine(diagnosticHash, std::hash<std::string>{}(diagnostic.Message));
			}

			if (diagnosticHash != m_LastRenderGraphDiagnosticHash)
			{
				m_LastRenderGraphDiagnosticHash = diagnosticHash;
				if (renderGraphResult.ErrorCount > 0)
					LUX_CORE_ERROR_TAG("RenderGraph", "Validation found {} error(s) and {} warning(s). Rendering will continue.", renderGraphResult.ErrorCount, renderGraphResult.WarningCount);
				else
					LUX_CORE_WARN_TAG("RenderGraph", "Validation found {} warning(s). Rendering will continue.", renderGraphResult.WarningCount);

				uint32_t loggedDiagnostics = 0;
				for (const RenderGraph::Diagnostic& diagnostic : renderGraphResult.Diagnostics)
				{
					if (diagnostic.Severity == RenderGraph::DiagnosticSeverity::Info)
						continue;

					if (loggedDiagnostics++ >= 8)
					{
						LUX_CORE_WARN_TAG("RenderGraph", "Additional diagnostics hidden. Open the Renderer Debugger Render Graph inspector for the full list.");
						break;
					}

					const char* severity = diagnostic.Severity == RenderGraph::DiagnosticSeverity::Error ? "Error" : "Warning";
					LUX_CORE_WARN_TAG("RenderGraph", "{}: {}", severity, diagnostic.Message);
				}
			}
		}
		else
		{
			m_LastRenderGraphDiagnosticHash = 0;
		}
		{
			LUX_PROFILE_SCOPE("RenderGraph::Execute");
			m_RenderGraph.Execute(renderGraphResult, m_CommandBuffer);
		}
		if (feedbackGeneration)
			CopyVirtualTextureFeedback(feedbackGeneration);

		m_CommandBuffer->End();

		// Also retire compute if this graph skipped both consumers.
		if (m_AsyncClustersPending)
		{
			Renderer::Submit([compute = m_ComputeCommandBuffer]()
			{
				Renderer::QueueWaitForCommandList(GPUQueue::Graphics, GPUQueue::Compute, compute->GetLastExecutionInstance());
			});
			m_AsyncClustersPending = false;
		}
		m_CommandBuffer->Submit();

		m_PreviousViewProjection = m_CurrentViewProjection;
		m_PreviousJitter = m_CurrentJitter;

		// ── 5. Update statistics ──────────────────────────────────────────────
		{
			LUX_PROFILE_SCOPE("UpdateStatistics");
			UpdateStatistics();
		}

		// ── 6. Clear draw lists for next frame ────────────────────────────────
		clearAll();
	}

	// ─────────────────────────────────────────────────────────────────────────
	// Individual pass implementations
	// ─────────────────────────────────────────────────────────────────────────

	bool SceneRenderer::HasShadowCasterCandidates(const MeshKey& key, const TransformMapData& tmd)
	{
		// A shadow cull group's bucket lists no instances on the CPU, only how many it may draw.
		return key.GPUCullGroup ? tmd.VisibleInstanceCount > 0 : !tmd.ObjectIndices.empty();
	}

	uint32_t SceneRenderer::GetActiveShadowCascadeMask() const
	{
		return (1u << SanitizeActiveShadowCascadeCount(m_Options.ActiveShadowCascadeCount)) - 1u;
	}

	bool SceneRenderer::AreStaticShadowCascadesValid() const
	{
		return (GetActiveShadowCascadeMask() & ~m_StaticShadowValidCascades) == 0;
	}

	void SceneRenderer::InvalidateStaticShadowCascades(uint32_t cascadeMask)
	{
		m_StaticShadowValidCascades &= ~cascadeMask;
		m_ShadowMapStaticOnlyCascades &= ~cascadeMask;
	}

	void SceneRenderer::UpdateShadowDrawTrial()
	{
		// The existing timestamps are delayed by the frames in flight and smoothed (weight 0.1).
		// After 40 frames less than 2% of the previous timing remains. Compare the entire
		// shadow workload, since drawing both sets also has to cull the static groups.
		constexpr uint32_t window = 40;
		auto& trial = m_ShadowDrawTrial;
		if (!m_DynamicShadowCullDrawCount || trial.Frames >= 2 * window)
			return;
		const auto* draw = FindPassProfile("ShadowMapPass");
		const auto* cull = FindPassProfile("ShadowMeshCullingPass");
		if (!draw || !cull || !draw->GPUActive || !cull->GPUActive || draw->GPUTime <= 0.0f || cull->GPUTime <= 0.0f)
			return;
		const float elapsed = draw->GPUTime + cull->GPUTime;
		if (++trial.Frames == window)
		{
			trial.CachedMs = elapsed;
			trial.Combined = true;
		}
		else if (trial.Frames == 2 * window)
		{
			trial.Combined = elapsed < trial.CachedMs;
		}
	}

	void SceneRenderer::ShadowMapPass()
	{
		ScopedCPUProfile cpuProfile(*this, "ShadowMapPass");
		const auto& dirLight = m_SceneData.SceneLightEnvironment.DirectionalLights[0];
		if (dirLight.Intensity <= 0.0f || !dirLight.CastShadows)
		{
			if (m_DirectionalShadowMapCacheValid && !m_DirectionalShadowMapNeedsRender)
				return;

			// Clear every cascade so geometry doesn't sample stale data.
			for (auto& shadowMapPass : m_ShadowMapPasses)
			{
				Renderer::BeginRenderPass(m_CommandBuffer, shadowMapPass, /*explicitClear=*/true);
				Renderer::EndRenderPass(m_CommandBuffer);
			}
			for (auto& shadowMapPass : m_ShadowMapStaticCachePasses)
			{
				Renderer::BeginRenderPass(m_CommandBuffer, shadowMapPass, /*explicitClear=*/true);
				Renderer::EndRenderPass(m_CommandBuffer);
			}
			m_DirectionalShadowMapCacheValid = true;
			m_GrassShadowKey = 0;
			m_StaticShadowValidCascades = ~0u;
			m_StaticShadowCacheStaleCascades = 0;
			m_ShadowMapStaticOnlyCascades = ~0u;
			m_DirectionalShadowMapNeedsRender = false;
			return;
		}

		// Mesh particles are drawn over the cascades later (ParticleShadowPass): each frame needs the map without them.
		const bool particleCasters = ParticlesCastShadows();
		if (particleCasters || std::exchange(m_ParticleShadowsDrawn, false))
			m_DirectionalShadowMapNeedsRender = true;

		// Moving foliage overlays the restored static depths, including on a stationary camera.
		const uint64_t grassKey = GrassCastsShadows() ? m_Grass->ShadowKey() : 0;
		const uint64_t previousGrassKey = std::exchange(m_GrassShadowKey, grassKey);
		if (grassKey || previousGrassKey)
			m_DirectionalShadowMapNeedsRender = true;

		if (m_DirectionalShadowMapCacheValid && !m_DirectionalShadowMapNeedsRender)
			return;

		BeginProfiledGPU("ShadowMapPass");
		const MeshPassState& shadowPass = GetMeshPass(MeshPassType::ShadowDepth);
		const uint32_t activeShadowCascadeCount = SanitizeActiveShadowCascadeCount(m_Options.ActiveShadowCascadeCount);
		{
			uint32_t mergedCount = 0;
			for (uint32_t cascade = 0; cascade < activeShadowCascadeCount; cascade++)
				mergedCount += m_MergedPasses[MergedCascade0 + cascade].Count;
			DispatchMergedDraws(m_MergedPasses[MergedCascade0].First, mergedCount);
		}

		auto hasShadowCasters = [&](bool staticCasters)
		{
			for (const MeshKey& key : shadowPass.DrawOrder)
			{
				if (key.StaticShadowCaster != staticCasters)
					continue;

				const auto transformIt = m_ShadowMeshTransformMap.find(key);
				if (transformIt == m_ShadowMeshTransformMap.end())
					continue;

				for (uint32_t cascade = 0; cascade < activeShadowCascadeCount; cascade++)
				{
					if (HasShadowCasterCandidates(key, transformIt->second.Cascades[cascade]))
						return true;
				}
			}
			return false;
		};

		auto hasShadowCastersForCascade = [&](uint32_t cascade, bool staticCasters)
		{
			for (const MeshKey& key : shadowPass.DrawOrder)
			{
				if (key.StaticShadowCaster != staticCasters)
					continue;

				const auto transformIt = m_ShadowMeshTransformMap.find(key);
				if (transformIt != m_ShadowMeshTransformMap.end() && HasShadowCasterCandidates(key, transformIt->second.Cascades[cascade]))
					return true;
			}
			return false;
		};

		// `openPass` is the cascade pass the draws record into; alpha-masked casters switch to the
		// masked pipeline inside it, and back. Draws sort by pipeline, so that is one switch each way.
		const bool redrawTogether = m_ShadowDrawTrial.Combined;
		const bool meshlets = UsesMeshlets();
		auto drawShadowCasters = [&](const Ref<RenderPass>& openPass, uint32_t cascade, bool staticCasters)
		{
			bool drewCaster = false;
			const RenderPass* bound = openPass.Raw();
			auto usePass = [&](const Ref<RenderPass>& pass)
			{
				if (bound == pass.Raw())
					return;
				bound = pass.Raw();
				Renderer::SwitchRenderPassPipeline(m_CommandBuffer, pass);
			};

			for (const MeshKey& key : shadowPass.DrawOrder)
			{
				if (!redrawTogether && key.StaticShadowCaster != staticCasters)
					continue;

				const auto drawIt = shadowPass.DrawList.find(key);
				if (drawIt == shadowPass.DrawList.end()) continue;
				auto it = m_ShadowMeshTransformMap.find(key);
				if (it == m_ShadowMeshTransformMap.end()) continue;

				const auto& cascadeTmd = it->second.Cascades[cascade];
				if (cascadeTmd.Merged || !HasShadowCasterCandidates(key, cascadeTmd)) continue;

				if (meshlets)
				{
					const Ref<RenderPass>& pass = m_ShadowMeshletPasses[0][key.AlphaMasked ? 1 : 0];
					usePass(pass);
					StaticDrawCommand drawCmd = drawIt->second;
					const bool indirect = cascadeTmd.IndirectDrawOffsetBytes != std::numeric_limits<uint32_t>::max();
					drawCmd.InstanceCount = indirect ? cascadeTmd.VisibleInstanceCount : (uint32_t)cascadeTmd.ObjectIndices.size();
					DrawMeshletBucket(pass->GetPipeline(), drawCmd, MeshDrawParams(cascadeTmd), indirect, cascade);
					drewCaster = true;
					continue;
				}
				usePass(key.AlphaMasked ? m_ShadowMapMaskedPass : openPass);

				// A shadow cull group's (or GPU-culled skinned) draw is indirect: the GPU wrote its instances and count.
				StaticDrawCommand drawCmd = drawIt->second;
				drawCmd.InstanceCount = (uint32_t)cascadeTmd.ObjectIndices.size();
				const bool indirect = cascadeTmd.IndirectDrawOffsetBytes != std::numeric_limits<uint32_t>::max();

				const MeshDrawParams params(cascadeTmd);
				Ref<SceneRenderer> instance = this;
				Renderer::Submit([instance, drawCmd, params, cascade, indirect]() mutable {
					instance->RT_DrawStaticMesh(
						instance->m_CommandBuffer, drawCmd, params, /*bindMaterial=*/false, cascade, /*useVisibleObjectIndexes=*/false, indirect);
					});
				drewCaster = true;
			}

			for (const MergedBatch& batch : m_MergedPasses[MergedCascade0 + cascade].Batches)
			{
				if (!redrawTogether && ((batch.Variant & 2u) != 0) != staticCasters)
					continue;
				usePass((batch.Variant & 1u) != 0 ? m_ShadowMapMaskedPass : openPass);
				DrawMergedBatch(batch, cascade);
				drewCaster = true;
			}

			return drewCaster;
		};

		// Without dynamic casters the static casters render straight into the shadow map, and the copy is
		// skipped; a cache layer is only needed once dynamic casters must be redrawn over a clean base.
		// Only the cascades that were refitted, or lost their casters, are rendered again.
		const uint32_t activeCascades = GetActiveShadowCascadeMask();
		const uint32_t invalidCascades = activeCascades & ~m_StaticShadowValidCascades;
		const bool hasDynamicCasters = hasShadowCasters(false) || particleCasters || grassKey;
		auto renderClearedCascades = [&](const std::array<Ref<RenderPass>, ShadowCascadeCount>& passes, uint32_t cascades)
		{
			for (uint32_t cascade = 0; cascade < activeShadowCascadeCount; cascade++)
			{
				if ((cascades & (1u << cascade)) == 0)
					continue;
				Renderer::BeginRenderPass(m_CommandBuffer, passes[cascade], /*explicitClear=*/true);
				drawShadowCasters(passes[cascade], cascade, true);
				Renderer::EndRenderPass(m_CommandBuffer);
			}
		};

		if (redrawTogether)
		{
			// Clear and draw both sets in the same pass. The resulting depth includes
			// moving objects, so the first settled frame must rebuild the static layers.
			BeginProfiledGPU("ShadowDrawCombined");
			renderClearedCascades(m_ShadowMapPasses, activeCascades);
			EndProfiledGPU();
			DrawGrassShadows(activeCascades);
			InvalidateStaticShadowCascades(activeCascades);
			EndProfiledGPU();
			m_DirectionalShadowMapCacheValid = true;
			m_DirectionalShadowMapNeedsRender = false;
			return;
		}

		if (hasDynamicCasters)
		{
			// Those layers of the map hold exactly the static depth: keep it, then draw over it.
			if (const uint32_t stale = activeCascades & m_StaticShadowValidCascades & m_StaticShadowCacheStaleCascades)
				Renderer::CopyImage(m_CommandBuffer, m_ShadowMapImage, m_ShadowMapStaticCacheImage, stale);
			renderClearedCascades(m_ShadowMapStaticCachePasses, invalidCascades);
			m_StaticShadowCacheStaleCascades &= ~activeCascades;
			if (const uint32_t restore = activeCascades & ~m_ShadowMapStaticOnlyCascades)
			{
				BeginProfiledGPU("ShadowRestoreDepth");
				Renderer::CopyImage(m_CommandBuffer, m_ShadowMapStaticCacheImage, m_ShadowMapImage, restore);
				EndProfiledGPU();
			}
		}
		else
		{
			if (const uint32_t restore = activeCascades & m_StaticShadowValidCascades & ~m_ShadowMapStaticOnlyCascades)
				Renderer::CopyImage(m_CommandBuffer, m_ShadowMapStaticCacheImage, m_ShadowMapImage, restore);
			renderClearedCascades(m_ShadowMapPasses, invalidCascades);
			m_StaticShadowCacheStaleCascades |= invalidCascades;
		}
		m_StaticShadowValidCascades |= activeCascades;
		m_ShadowMapStaticOnlyCascades |= activeCascades;

		if (hasDynamicCasters)
		{
			if (grassKey)
			{
				DrawGrassShadows(activeCascades);
				m_ShadowMapStaticOnlyCascades &= ~(activeCascades & ((1u << GrassRenderer::ShadowCascades) - 1u));
			}
			BeginProfiledGPU("ShadowDrawMoving");
			for (uint32_t cascade = 0; cascade < activeShadowCascadeCount; cascade++)
			{
				if (!hasShadowCastersForCascade(cascade, false))
					continue;
				Renderer::BeginRenderPass(m_CommandBuffer, m_ShadowMapDynamicPasses[cascade], /*explicitClear=*/false);
				drawShadowCasters(m_ShadowMapDynamicPasses[cascade], cascade, false);
				Renderer::EndRenderPass(m_CommandBuffer);
				m_ShadowMapStaticOnlyCascades &= ~(1u << cascade);
			}
			EndProfiledGPU();
		}

		EndProfiledGPU();
		m_DirectionalShadowMapCacheValid = true;
		m_DirectionalShadowMapNeedsRender = false;
	}

	void SceneRenderer::SpotShadowMapPass()
	{
		ScopedCPUProfile cpuProfile(*this, "SpotShadowMapPass");
		if (m_SpotShadowCount == 0)
		{
			if (m_SpotShadowMapCacheValid && !m_SpotShadowMapNeedsRender)
				return;

			Renderer::BeginRenderPass(m_CommandBuffer, m_SpotShadowMapPass, /*explicitClear=*/true);
			Renderer::EndRenderPass(m_CommandBuffer);
			Renderer::BeginRenderPass(m_CommandBuffer, m_SpotShadowStaticCachePass, /*explicitClear=*/true);
			Renderer::EndRenderPass(m_CommandBuffer);
			m_SpotShadowMapCacheValid = true;
			m_StaticSpotShadowMapCacheValid = true;
			m_StaticSpotShadowCacheImageStale = false;
			m_SpotShadowMapHoldsStaticOnly = true;
			m_SpotShadowMapNeedsRender = false;
			return;
		}

		// Mesh particles are drawn over the atlas later (ParticleSpotShadowPass), so they count as moving casters.
		const bool particleCasters = ParticlesCastSpotShadows();
		if (particleCasters || std::exchange(m_ParticleSpotShadowsDrawn, false))
			m_SpotShadowMapNeedsRender = true;

		if (m_SpotShadowMapCacheValid && !m_SpotShadowMapNeedsRender)
			return;

		BeginProfiledGPU("SpotShadowMapPass");

		const uint32_t tilesPerRow = m_SpotShadowAtlasGridSize;
		const uint32_t tileSize = m_SpotShadowTileSize;
		const uint32_t atlasSize = m_SpotShadowMapSize;
		const MeshPassState& shadowPass = GetMeshPass(MeshPassType::ShadowDepth);
		DispatchMergedDraws(m_MergedPasses[MergedSpotShadow].First, m_MergedPasses[MergedSpotShadow].Count);

		auto hasShadowCasters = [&](bool staticCasters)
		{
			for (const MeshKey& key : shadowPass.DrawOrder)
			{
				if (key.StaticShadowCaster != staticCasters)
					continue;

				const auto transformIt = m_ShadowMeshTransformMap.find(key);
				if (transformIt != m_ShadowMeshTransformMap.end() && HasShadowCasterCandidates(key, transformIt->second.Spot))
					return true;
			}
			return false;
		};

		// As the directional cascades: alpha-masked casters switch to the masked pipeline inside
		// `openPass` and back. `bound` is the pass whose pipeline is bound, across the atlas tiles.
		const bool meshlets = UsesMeshlets();
		auto drawSpotShadowCasters = [&](const Ref<RenderPass>& openPass, const RenderPass*& bound, uint32_t shadowIndex, bool staticCasters)
		{
			auto usePass = [&](const Ref<RenderPass>& pass)
			{
				if (bound == pass.Raw())
					return;
				bound = pass.Raw();
				Renderer::SwitchRenderPassPipeline(m_CommandBuffer, pass);
			};
			for (const MeshKey& key : shadowPass.DrawOrder)
			{
				if (key.StaticShadowCaster != staticCasters)
					continue;

				const auto drawIt = shadowPass.DrawList.find(key);
				if (drawIt == shadowPass.DrawList.end()) continue;
				auto it = m_ShadowMeshTransformMap.find(key);
				if (it == m_ShadowMeshTransformMap.end()) continue;
				const auto& spotTmd = it->second.Spot;
				if (spotTmd.Merged || !HasShadowCasterCandidates(key, spotTmd)) continue;

				if (meshlets)
				{
					const Ref<RenderPass>& pass = m_ShadowMeshletPasses[1][key.AlphaMasked ? 1 : 0];
					usePass(pass);
					StaticDrawCommand drawCmd = drawIt->second;
					const bool indirect = spotTmd.IndirectDrawOffsetBytes != std::numeric_limits<uint32_t>::max();
					drawCmd.InstanceCount = indirect ? spotTmd.VisibleInstanceCount : (uint32_t)spotTmd.ObjectIndices.size();
					DrawMeshletBucket(pass->GetPipeline(), drawCmd, MeshDrawParams(spotTmd), indirect, shadowIndex);
					continue;
				}
				usePass(key.AlphaMasked ? m_SpotShadowMaskedPass : openPass);

				StaticDrawCommand drawCmd = drawIt->second;
				drawCmd.InstanceCount = (uint32_t)spotTmd.ObjectIndices.size();
				const bool indirect = spotTmd.IndirectDrawOffsetBytes != std::numeric_limits<uint32_t>::max();

				const MeshDrawParams params(spotTmd);
				Ref<SceneRenderer> instance = this;
				Renderer::Submit([instance, drawCmd, params, shadowIndex, indirect]() mutable {
					instance->RT_DrawStaticMesh(
						instance->m_CommandBuffer, drawCmd, params, /*bindMaterial=*/false, shadowIndex, /*useVisibleObjectIndexes=*/false, indirect);
					});
			}

			for (const MergedBatch& batch : m_MergedPasses[MergedSpotShadow].Batches)
			{
				if (((batch.Variant & 2u) != 0) != staticCasters)
					continue;
				usePass((batch.Variant & 1u) != 0 ? m_SpotShadowMaskedPass : openPass);
				DrawMergedBatch(batch, shadowIndex);
			}
		};

		auto drawSpotAtlas = [&](const Ref<RenderPass>& openPass, bool staticCasters)
		{
			const RenderPass* bound = openPass.Raw();
			for (uint32_t shadowIndex = 0; shadowIndex < m_SpotShadowCount; shadowIndex++)
			{
				const uint32_t tileX = shadowIndex % tilesPerRow;
				const uint32_t tileY = shadowIndex / tilesPerRow;
				Renderer::SetViewport(m_CommandBuffer, tileX * tileSize, tileY * tileSize, tileSize, tileSize);
				drawSpotShadowCasters(openPass, bound, shadowIndex, staticCasters);
			}

			Renderer::SetViewport(m_CommandBuffer, 0, 0, atlasSize, atlasSize);
		};

		// Same rule as the directional cascades: no dynamic casters, no copy.
		const bool hasDynamicCasters = particleCasters || hasShadowCasters(false);
		if (!m_StaticSpotShadowMapCacheValid)
		{
			const Ref<RenderPass>& staticPass = hasDynamicCasters ? m_SpotShadowStaticCachePass : m_SpotShadowMapPass;
			Renderer::BeginRenderPass(m_CommandBuffer, staticPass, /*explicitClear=*/true);
			drawSpotAtlas(staticPass, true);
			Renderer::EndRenderPass(m_CommandBuffer);
			m_StaticSpotShadowMapCacheValid = true;
			m_StaticSpotShadowCacheImageStale = !hasDynamicCasters;
			m_SpotShadowMapHoldsStaticOnly = !hasDynamicCasters;
		}

		if (m_StaticSpotShadowCacheImageStale && hasDynamicCasters)
		{
			Renderer::CopyImage(m_CommandBuffer, m_SpotShadowMapImage, m_SpotShadowStaticCacheImage);
			m_StaticSpotShadowCacheImageStale = false;
		}
		else if (!m_SpotShadowMapHoldsStaticOnly)
		{
			Renderer::CopyImage(m_CommandBuffer, m_SpotShadowStaticCacheImage, m_SpotShadowMapImage);
		}
		m_SpotShadowMapHoldsStaticOnly = !hasDynamicCasters;

		if (hasDynamicCasters)
		{
			Renderer::BeginRenderPass(m_CommandBuffer, m_SpotShadowDynamicPass, /*explicitClear=*/false);
			drawSpotAtlas(m_SpotShadowDynamicPass, false);
			Renderer::EndRenderPass(m_CommandBuffer);
		}

		Renderer::EndGPUPerfMarker(m_CommandBuffer);
		m_SpotShadowMapCacheValid = true;
		m_SpotShadowMapNeedsRender = false;
	}

	bool SceneRenderer::UsesMeshlets() const
	{
		return m_Options.EnableMeshShaders && !m_RequiresIndexedGeometry && m_SkinnedMeshes.empty() && m_MergedPasses[MergedPreDepth].Count == 0
			&& m_PreDepthVariants.Meshlet && m_PreDepthVariants.Meshlet->GetPipeline()->IsMeshletPipeline()
			&& m_GeometryMeshletPass && m_GeometryMeshletPipelines[0]->IsMeshletPipeline();
	}

	void SceneRenderer::PreDepthPass()
	{
		ScopedCPUProfile cpuProfile(*this, "PreDepthPass");
		BeginProfiledGPU("PreDepthPass");
		if (!UsesMeshlets())
			DispatchMergedDraws(m_MergedPasses[MergedPreDepth].First, m_MergedPasses[MergedPreDepth].Count);
		DrawDepth(m_PreDepthPass, m_PreDepthVariants);
		if (HasGrass())
			m_Grass->DrawPreDepth(m_CommandBuffer, m_PreDepthPass->GetTargetFramebuffer());
		EndProfiledGPU();
	}

	void SceneRenderer::VisibilityDepthPass()
	{
		ScopedCPUProfile cpuProfile(*this, "VisibilityDepth");
		BeginProfiledGPU("VisibilityDepth");
		// Reuse the first pass's merged arguments before late culling overwrites them.
		DrawDepth(m_VisibilityDepthPass, m_VisibilityVariants);
		if (HasGrass())
			m_Grass->DrawVisibility(m_CommandBuffer, m_VisibilityDepthPass->GetTargetFramebuffer());
		EndProfiledGPU();
	}

	void SceneRenderer::DrawDepth(const Ref<RenderPass>& pass, const DepthVariants& variants)
	{
		if (UsesMeshlets())
		{
			DrawDepthMeshlets(variants);
			return;
		}

		Renderer::BeginRenderPass(m_CommandBuffer, pass, /*explicitClear=*/true);

		// Draws sort by pipeline, so each raster variant comes together: one switch to its pipeline. The
		// pass's own pipeline is depth-only; Cutout draws take the masked pass's alpha test.
		const MeshPassState& depthPass = GetMeshPass(MeshPassType::DepthPrepass);
		bool twoSidedPipeline = false;
		bool maskedPipeline = false;
		bool mirroredPipeline = false;
		auto usePipeline = [&](bool twoSided, bool masked, bool mirrored)
		{
			if (twoSided == twoSidedPipeline && masked == maskedPipeline && mirrored == mirroredPipeline)
				return;
			twoSidedPipeline = twoSided;
			maskedPipeline = masked;
			mirroredPipeline = mirrored;
			const Ref<Pipeline> twoSidedVariant = maskedPipeline ? variants.MaskedTwoSided : variants.TwoSided;
			const Ref<Pipeline> mirroredVariant = maskedPipeline ? variants.MaskedMirrored : variants.Mirrored;
			Renderer::SwitchRenderPassPipeline(m_CommandBuffer, maskedPipeline ? variants.Masked : pass,
				twoSidedPipeline ? twoSidedVariant : (mirroredPipeline ? mirroredVariant : nullptr));
		};
		for (const MeshKey& key : depthPass.DrawOrder)
		{
			const auto drawIt = depthPass.DrawList.find(key);
			if (drawIt == depthPass.DrawList.end()) continue;
			auto it = m_MeshTransformMap.find(key);
			if (it == m_MeshTransformMap.end() || it->second.EarlyMerged) continue;

			usePipeline(key.TwoSided, key.AlphaMasked, key.Mirrored);

			StaticDrawCommand drawCmd = drawIt->second;

			// A cull-group draw takes the early cull's instances (frustum and GPU-chosen LOD), indirect;
			// a CPU-bucketed draw takes all its instances.
			const bool earlyCulled = it->second.EarlyIndirectDrawOffsetBytes != std::numeric_limits<uint32_t>::max();
			const MeshDrawParams params = earlyCulled ? MeshDrawParams::EarlyCull(it->second) : MeshDrawParams(it->second);

			Ref<SceneRenderer> instance = this;
			Renderer::Submit([instance, drawCmd, params, earlyCulled]() mutable {
				instance->RT_DrawStaticMesh(
					instance->m_CommandBuffer, drawCmd, params, /*bindMaterial=*/false, 0, /*useVisibleObjectIndexes=*/false, /*useIndirect=*/earlyCulled);
				});
		}
		for (const MergedBatch& batch : m_MergedPasses[MergedPreDepth].Batches)
		{
			usePipeline((batch.Variant & 2u) != 0, (batch.Variant & 1u) != 0, (batch.Variant & 4u) != 0);
			DrawMergedBatch(batch, 0);
		}

		Renderer::EndRenderPass(m_CommandBuffer);
	}

	void SceneRenderer::DrawDepthMeshlets(const DepthVariants& variants)
	{
		[[maybe_unused]] static const bool s_Logged = (LUX_CORE_INFO_TAG("Renderer", "Mesh shaders: drawing with meshlets"), true);
		Renderer::BeginRenderPass(m_CommandBuffer, variants.Meshlet, /*explicitClear=*/true);
		// As the classic prepass: the two-sided draws sort together and switch to the no-cull pipeline.
		const MeshPassState& depthPass = GetMeshPass(MeshPassType::DepthPrepass);
		bool twoSidedPipeline = false;
		bool mirroredPipeline = false;
		for (const MeshKey& key : depthPass.DrawOrder)
		{
			const auto drawIt = depthPass.DrawList.find(key);
			if (drawIt == depthPass.DrawList.end()) continue;
			auto it = m_MeshTransformMap.find(key);
			if (it == m_MeshTransformMap.end()) continue;

			if (key.TwoSided != twoSidedPipeline || key.Mirrored != mirroredPipeline)
			{
				twoSidedPipeline = key.TwoSided;
				mirroredPipeline = key.Mirrored;
				Renderer::SwitchRenderPassPipeline(m_CommandBuffer, variants.Meshlet, twoSidedPipeline ? variants.MeshletTwoSided
					: (mirroredPipeline ? variants.MeshletMirrored : nullptr));
			}

			const bool early = key.GPUCullGroup && it->second.EarlyIndirectDrawOffsetBytes != ~0u;
			const MeshDrawParams params = early ? MeshDrawParams::EarlyCull(it->second) : MeshDrawParams(it->second);
			StaticDrawCommand drawCmd = drawIt->second;
			if (early)
				drawCmd.InstanceCount = params.VisibleInstanceCount;
			DrawMeshletBucket(variants.Meshlet->GetPipeline(), drawCmd, params, early);
		}

		Renderer::EndRenderPass(m_CommandBuffer);
	}

	void SceneRenderer::DrawMeshletBucket(const Ref<Pipeline>& pipeline, const StaticDrawCommand& drawCmd, const MeshDrawParams& params, bool indirect, uint32_t lightIndex)
	{
		Ref<SceneRenderer> instance = this;
		Renderer::Submit([instance, shader = Ref<RHIShader>(pipeline->GetShader()), dc = drawCmd, params, indirect, lightIndex]() mutable
		{
			MeshDrawParams range = params;
			if (!indirect)
				range.IndirectDrawOffsetBytes = ~0u;

			// Task dispatches consume one compacted range per LOD.
			for (uint32_t i = 0; i < params.IndirectCount; ++i)
			{
				instance->RT_DrawStaticMeshMeshlets(*shader, dc, range, lightIndex);
				++dc.LODIndex;
				range.ObjectIndexBase += dc.InstanceCount;
				if (indirect)
					range.IndirectDrawOffsetBytes += sizeof(DrawIndexedIndirectCommand);
			}
		});
	}

	void SceneRenderer::RT_DrawStaticMeshMeshlets(const RHIShader& shader, const StaticDrawCommand& dc, const MeshDrawParams& params, uint32_t lightIndex)
	{
		Ref<MeshSource> meshSource = dc.MeshSource;
		if (!meshSource || dc.SubmeshIndex >= meshSource->GetSubmeshes().size())
			return;
		if (dc.InstanceCount == 0)
			return;

		const SubmeshLOD lod = meshSource->GetSubmeshLOD(dc.SubmeshIndex, dc.LODIndex);
		if (lod.MeshletCount == 0 || !meshSource->HasMeshlets())
			return; // still streaming, or built before meshlet support was known

		// Empty while the meshlet buffers stream in, or when the set cannot be built (logged once).
		const BoundDescriptorSet meshletSet = meshSource->RT_GetOrCreateMeshletSet(shader);
		if (!meshletSet.Set)
			return;

		struct MeshletPushConstants // MeshletTask.glslh; the light index for the shadow shaders only
		{
			uint32_t ObjectIndexBase = 0;
			uint32_t MeshletOffset = 0;
			uint32_t MeshletCount = 0;
			uint32_t CountWord = ~0u;
			uint32_t LightIndex = 0;
		} pushConstants;
		pushConstants.ObjectIndexBase = params.ObjectIndexBase;
		pushConstants.MeshletOffset = lod.MeshletOffset;
		pushConstants.MeshletCount = lod.MeshletCount;
		if (params.IndirectDrawOffsetBytes != ~0u)
			pushConstants.CountWord = params.IndirectDrawOffsetBytes / sizeof(uint32_t) + 1u;
		pushConstants.LightIndex = lightIndex;
		const uint32_t pushSize = static_cast<uint32_t>(lightIndex == NoMeshletLight ? offsetof(MeshletPushConstants, LightIndex) : sizeof(MeshletPushConstants));

		// One task workgroup culls 32 meshlets; Y = instance index.
		const glm::uvec3 groups = { DivideRoundUp(lod.MeshletCount, 32u), dc.InstanceCount, 1 };
		Renderer::RT_DrawMeshTasks(*m_CommandBuffer, meshletSet, &pushConstants, pushSize, groups);
	}

	void SceneRenderer::HZBCompute()
	{
		BuildDepthPyramid(true);
	}

	void SceneRenderer::SurfaceDepthPass()
	{
		BuildDepthPyramid(false);
	}

	void SceneRenderer::BuildDepthPyramid(bool farPyramid)
	{
		ScopedCPUProfile cpuProfile(*this, "HZB");
		if (!m_HierarchicalDepthPass || !m_HierarchicalDepthTexture.Texture || !m_PreDepthPass || m_HZBMaterials.empty())
			return;

		constexpr uint32_t maxMipBatchSize = 4;
		const uint32_t hzbMipCount = m_HierarchicalDepthTexture.Texture->GetMipLevelCount();
		if (hzbMipCount == 0)
			return;

		struct HierarchicalZComputePushConstants
		{
			glm::vec2 DispatchThreadIdToBufferUV;
			glm::vec2 InputViewportMaxBound;
			glm::vec2 InvSize;
			int FirstLod = 0;
			int IsFirstPass = 0;
			int UseMin = 0;
		};

		BeginProfiledGPU(farPyramid ? "HZB Far" : "HZB");
		Renderer::BeginComputePass(m_CommandBuffer, m_HierarchicalDepthPass);

		auto reduceHZB = [&](const std::vector<Ref<Material>>& materials, bool useMin, uint32_t startDestMip, uint32_t parentMip, const glm::vec2& dispatchThreadIdToBufferUV, const glm::vec2& inputViewportMaxBound, bool isFirstPass)
		{
			const uint32_t materialIndex = startDestMip / maxMipBatchSize;
			if (materialIndex >= materials.size() || !materials[materialIndex])
				return;

			const glm::uvec2 srcSize = DivideRoundUp(m_HierarchicalDepthTexture.Texture->GetSize(), 1u << glm::min(parentMip, 31u));
			const glm::uvec2 dstSize = DivideRoundUp(m_HierarchicalDepthTexture.Texture->GetSize(), 1u << glm::min(startDestMip, 31u));

			HierarchicalZComputePushConstants pushConstants;
			pushConstants.DispatchThreadIdToBufferUV = dispatchThreadIdToBufferUV;
			pushConstants.InputViewportMaxBound = inputViewportMaxBound;
			pushConstants.InvSize = {
				srcSize.x > 0 ? 1.0f / (float)srcSize.x : 1.0f,
				srcSize.y > 0 ? 1.0f / (float)srcSize.y : 1.0f
			};
			pushConstants.FirstLod = 1;
			pushConstants.IsFirstPass = isFirstPass ? 1 : 0;
			pushConstants.UseMin = useMin ? 1 : 0;

			const glm::uvec3 workGroups = {
				DivideRoundUp(glm::max(1u, dstSize.x), 8u),
				DivideRoundUp(glm::max(1u, dstSize.y), 8u),
				1
			};

			Renderer::DispatchCompute(m_CommandBuffer, m_HierarchicalDepthPass, materials[materialIndex], workGroups, Buffer(&pushConstants, sizeof(pushConstants)));
			m_HierarchicalDepthPass->GetPipeline()->ImageMemoryBarrier(m_CommandBuffer, (useMin ? m_HierarchicalFarDepthTexture : m_HierarchicalDepthTexture).Texture->GetImage(), ResourceAccessFlags::ShaderWrite, ResourceAccessFlags::ShaderRead);
		};

		const glm::uvec2 depthSize = m_PreDepthPass->GetDepthOutput()->GetSize();
		const std::vector<Ref<Material>>& materials = farPyramid ? m_HZBFarMaterials : m_HZBMaterials;
		if (depthSize.x > 0 && depthSize.y > 0)
		{
			reduceHZB(
				materials, farPyramid,
				0,
				0,
				1.0f / glm::vec2(depthSize),
				(glm::vec2(depthSize) - 0.5f) / glm::vec2(depthSize),
				true);
		}

		for (uint32_t startDestMip = maxMipBatchSize; startDestMip < hzbMipCount; startDestMip += maxMipBatchSize)
		{
			const glm::uvec2 parentSize = DivideRoundUp(m_HierarchicalDepthTexture.Texture->GetSize(), 1u << glm::min(startDestMip - 1u, 31u));
			if (parentSize.x == 0 || parentSize.y == 0)
				continue;

			reduceHZB(
				materials, farPyramid,
				startDestMip,
				startDestMip - 1u,
				2.0f / glm::vec2(parentSize),
				glm::vec2(1.0f),
				false);
		}

		Renderer::EndComputePass(m_CommandBuffer, m_HierarchicalDepthPass);
		Renderer::EndGPUPerfMarker(m_CommandBuffer);
		if (farPyramid)
			m_HZBPrimed = true;
	}

	void SceneRenderer::PreIntegration()
	{
		ScopedCPUProfile cpuProfile(*this, "PreIntegration");
		if (!m_PreIntegrationPass || !m_PreIntegrationVisibilityTexture.Texture || !m_PreIntegrationVisibilityClear || m_PreIntegrationMaterials.empty())
			return;

		Ref<Texture2D> visibilityTexture = m_PreIntegrationVisibilityTexture.Texture;
		const uint32_t mipCount = visibilityTexture->GetMipLevelCount();
		if (mipCount < 2)
			return;

		Ref<Image2D> visibilityImage = visibilityTexture->GetImage();
		Renderer::ClearImage(m_CommandBuffer, m_PreIntegrationVisibilityClear, glm::vec4(1.0f));

		struct PreIntegrationComputePushConstants
		{
			glm::vec2 HZBResFactor;
			glm::vec2 ResFactor;
			glm::vec2 ProjectionParams;
			int PrevLod = 0;
		} pushConstants;

		pushConstants.ProjectionParams = { m_SceneData.SceneCamera.Far, m_SceneData.SceneCamera.Near };

		BeginProfiledGPU("PreIntegration");
		Renderer::BeginComputePass(m_CommandBuffer, m_PreIntegrationPass);

		for (uint32_t mip = 1; mip < mipCount && mip - 1 < m_PreIntegrationMaterials.size(); mip++)
		{
			auto [mipWidth, mipHeight] = visibilityTexture->GetMipSize(mip);
			if (mipWidth == 0 || mipHeight == 0 || !m_PreIntegrationMaterials[mip - 1])
				continue;

			const glm::vec2 resFactor = 1.0f / glm::vec2(mipWidth, mipHeight);
			pushConstants.HZBResFactor = resFactor * m_SSROptions.HZBUvFactor;
			pushConstants.ResFactor = resFactor;
			pushConstants.PrevLod = 0;

			const glm::uvec3 workGroups = { DivideRoundUp(mipWidth, 8u), DivideRoundUp(mipHeight, 8u), 1 };
			Renderer::DispatchCompute(m_CommandBuffer, m_PreIntegrationPass, m_PreIntegrationMaterials[mip - 1], workGroups, Buffer(&pushConstants, sizeof(pushConstants)));
			m_PreIntegrationPass->GetPipeline()->ImageMemoryBarrier(m_CommandBuffer, visibilityImage, ResourceAccessFlags::ShaderWrite, ResourceAccessFlags::ShaderRead);
		}

		Renderer::EndComputePass(m_CommandBuffer, m_PreIntegrationPass);
		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	void SceneRenderer::ClusterBuildPass()
	{
		ScopedCPUProfile cpuProfile(*this, "ClusterBuildPass");
		if (!m_ClusterBuildPass || m_ViewportWidth == 0 || m_ViewportHeight == 0)
			return;

		// The cluster AABBs are consumed only by the light-culling dispatch, which
		// is skipped when there are no local lights (it zero-fills the grids
		// instead) — so with no lights the froxel rebuild has no consumer either.
		// The grid is rebuilt every frame while lights exist, so lights appearing
		// next frame regenerate it before it is read.
		if (m_PointLightsUB.Count == 0 && m_SpotLightsUB.Count == 0)
			return;

		struct ClusterBuildPushConstants
		{
			glm::vec4  ScreenSizeNearFar; // xy = render resolution (px), z = zNear, w = zFar
			glm::uvec4 GridSize;          // xyz = cluster grid dims
		} push;

		push.ScreenSizeNearFar = {
			static_cast<float>(glm::max(1u, m_ViewportWidth)),
			static_cast<float>(glm::max(1u, m_ViewportHeight)),
			glm::max(m_SceneData.SceneCamera.Near, k_MinClusterNearPlane),
			m_SceneData.SceneCamera.Far
		};
		push.GridSize = { ClusterGridX, ClusterGridY, ClusterGridZ, 0u };

		// TODO(clustered): cache — only rebuild on resize / projection change.
		// Rebuilt every frame for now (4608 froxels, negligible cost).
		constexpr uint32_t kThreadsPerGroup = 64;
		const glm::uvec3 groups = { (ClusterCount + kThreadsPerGroup - 1u) / kThreadsPerGroup, 1u, 1u };

		// When async, this records onto the compute-queue command buffer (submitted
		// separately in FlushDrawList); the GPU perf markers/timer queries target the
		// graphics command buffer, so skip them on the async path.
		const bool async = m_Options.EnableAsyncCompute && m_ComputeCommandBuffer;
		Ref<RenderCommandBuffer> cb = async ? m_ComputeCommandBuffer : m_CommandBuffer;

		if (!async) BeginProfiledGPU("ClusterBuildPass");
		Renderer::BeginComputePass(cb, m_ClusterBuildPass);
		Renderer::DispatchCompute(cb, m_ClusterBuildPass, nullptr, groups, Buffer(&push, sizeof(push)));
		m_ClusterBuildPass->GetPipeline()->BufferMemoryBarrier(cb, m_SBSClusterAABBs, ResourceAccessFlags::ShaderWrite, ResourceAccessFlags::ShaderRead);
		Renderer::EndComputePass(cb, m_ClusterBuildPass);
		if (!async) EndProfiledGPU();
	}

	void SceneRenderer::ClusterLightCullingPass()
	{
		ScopedCPUProfile cpuProfile(*this, "ClusterLightCullingPass");
		if (!m_ClusterLightCullingPass || m_ViewportWidth == 0 || m_ViewportHeight == 0)
			return;

		// When async, record onto the compute-queue command buffer (see ClusterBuildPass).
		const bool async = m_Options.EnableAsyncCompute && m_ComputeCommandBuffer;
		Ref<RenderCommandBuffer> cb = async ? m_ComputeCommandBuffer : m_CommandBuffer;

		// With no local lights, skip the cull dispatch entirely: zero-fill the
		// per-cluster grids so the lighting shaders read count=0 everywhere. The
		// index lists need no clear — nothing reads past a zero count.
		if (m_PointLightsUB.Count == 0 && m_SpotLightsUB.Count == 0)
		{
			Ref<RenderCommandBuffer> commandBuffer = cb;
			Ref<StorageBufferSet> pointGrid = m_SBSPointLightGrid;
			Ref<StorageBufferSet> spotGrid = m_SBSSpotLightGrid;
			Ref<StorageBufferSet> counter = m_SBSClusterLightCounter;
			Renderer::Submit([commandBuffer, pointGrid, spotGrid, counter]() mutable
			{
				const std::array<Ref<StorageBuffer>, 3> buffers = { pointGrid->RT_Get(), spotGrid->RT_Get(), counter->RT_Get() };
				for (const Ref<StorageBuffer>& buffer : buffers)
					commandBuffer->RT_RequireBufferState(buffer->GetBuffer().GetTracked(), ResourceState::CopyDest);
				nri::CommandBuffer* nriCommandBuffer = commandBuffer->RT_BeginNRITransfer();
				if (!nriCommandBuffer)
					return;

				for (const Ref<StorageBuffer>& buffer : buffers)
				{
					if (nri::Buffer* nriBuffer = buffer->GetBuffer().Get())
						RHIDevice::API().CmdZeroBuffer(*nriCommandBuffer, *nriBuffer, 0, nri::WHOLE_SIZE);
				}
				commandBuffer->RT_EndNRISegment();
			});
			return;
		}

		// Reset the dynamic-allocation cursors ([0]=point, [1]=spot) before the
		// assignment dispatch atomically appends into the packed index lists.
		Ref<RenderCommandBuffer> commandBuffer = cb;
		Ref<StorageBufferSet> counter = m_SBSClusterLightCounter;
		Renderer::Submit([commandBuffer, counter]() mutable
		{
			Ref<StorageBuffer> buffer = counter->RT_Get();
			nri::Buffer* nriBuffer = buffer->GetBuffer().Get();
			if (!nriBuffer)
				return;

			commandBuffer->RT_RequireBufferState(buffer->GetBuffer().GetTracked(), ResourceState::CopyDest);
			nri::CommandBuffer* nriCommandBuffer = commandBuffer->RT_BeginNRITransfer();
			if (!nriCommandBuffer)
				return;

			RHIDevice::API().CmdZeroBuffer(*nriCommandBuffer, *nriBuffer, 0, nri::WHOLE_SIZE);
			commandBuffer->RT_EndNRISegment();
		});

		constexpr uint32_t kThreadsPerGroup = 64;
		const glm::uvec3 groups = { (ClusterCount + kThreadsPerGroup - 1u) / kThreadsPerGroup, 1u, 1u };

		if (!async) BeginProfiledGPU("ClusterLightCullingPass");
		Renderer::BeginComputePass(cb, m_ClusterLightCullingPass);
		Renderer::DispatchCompute(cb, m_ClusterLightCullingPass, nullptr, groups, Buffer());

		Ref<PipelineCompute> pipeline = m_ClusterLightCullingPass->GetPipeline();
		pipeline->BufferMemoryBarrier(cb, m_SBSPointLightGrid, ResourceAccessFlags::ShaderWrite, ResourceAccessFlags::ShaderRead);
		pipeline->BufferMemoryBarrier(cb, m_SBSSpotLightGrid, ResourceAccessFlags::ShaderWrite, ResourceAccessFlags::ShaderRead);
		pipeline->BufferMemoryBarrier(cb, m_SBSPointLightIndexList, ResourceAccessFlags::ShaderWrite, ResourceAccessFlags::ShaderRead);
		pipeline->BufferMemoryBarrier(cb, m_SBSSpotLightIndexList, ResourceAccessFlags::ShaderWrite, ResourceAccessFlags::ShaderRead);
		Renderer::EndComputePass(cb, m_ClusterLightCullingPass);
		if (!async) EndProfiledGPU();

		// Overflow: read the counters this slot copied FramesInFlight frames ago, then copy this frame's.
		Ref<ClusterCounterReadback> readback = m_ClusterCounterReadback;
		Renderer::Submit([commandBuffer, counter, readback]() mutable
		{
			const uint32_t slot = Renderer::RT_GetCurrentFrameIndex();
			if (readback->Buffers.size() <= slot)
			{
				readback->Buffers.resize(slot + 1);
				readback->Written.resize(slot + 1, false);
			}
			NRIBuffer& target = readback->Buffers[slot];
			if (!target)
			{
				RHIBufferDesc desc;
				desc.Size = sizeof(uint32_t) * 4;
				desc.Access = CPUAccess::Read;
				desc.DebugName = "ClusterCounterReadback";
				target = NRIBuffer::Create(desc);
				if (!target)
					return;
			}
			else if (readback->Written[slot])
			{
				// RT_BeginFrame waited for the frame that last used this slot.
				if (const uint32_t* values = static_cast<const uint32_t*>(target.Map(0, sizeof(uint32_t) * 2)))
				{
					readback->PointRequested.store(values[0], std::memory_order_relaxed);
					readback->SpotRequested.store(values[1], std::memory_order_relaxed);
					target.Unmap();
				}
			}

			Ref<StorageBuffer> source = counter->RT_Get();
			if (!source->GetBuffer().Get())
				return;
			commandBuffer->RT_RequireBufferState(source->GetBuffer().GetTracked(), ResourceState::CopySource);
			nri::CommandBuffer* nriCommandBuffer = commandBuffer->RT_BeginNRITransfer();
			if (!nriCommandBuffer)
				return;
			RHIDevice::API().CmdCopyBuffer(*nriCommandBuffer, *target.Get(), 0, *source->GetBuffer().Get(), 0, sizeof(uint32_t) * 4);
			commandBuffer->RT_EndNRISegment();
			readback->Written[slot] = true;
		});

		const uint32_t pointRequested = readback->PointRequested.load(std::memory_order_relaxed);
		const uint32_t spotRequested = readback->SpotRequested.load(std::memory_order_relaxed);
		m_Statistics.ClusterPointIndicesRequested = pointRequested;
		m_Statistics.ClusterSpotIndicesRequested = spotRequested;
		m_Statistics.ClusterPointLightsDropped = pointRequested > MaxClusterPointIndices ? pointRequested - MaxClusterPointIndices : 0;
		m_Statistics.ClusterSpotLightsDropped = spotRequested > MaxClusterSpotIndices ? spotRequested - MaxClusterSpotIndices : 0;
		const bool overflowing = m_Statistics.ClusterPointLightsDropped > 0 || m_Statistics.ClusterSpotLightsDropped > 0;
		if (overflowing && !m_ClusterOverflowWarned)
			LUX_CORE_WARN_TAG("Renderer", "Clustered light lists are full: {} point and {} spot light entries dropped this frame; some surfaces miss lights. "
				"Fewer or smaller overlapping lights, or a larger ClusterAvgLightsPerCluster, fix it.",
				m_Statistics.ClusterPointLightsDropped, m_Statistics.ClusterSpotLightsDropped);
		m_ClusterOverflowWarned = overflowing;
	}

	void SceneRenderer::MeshCullingPass()
	{
		ScopedCPUProfile cpuProfile(*this, "MeshCullingPass");
		if (!m_Options.EnableGPUDrivenRendering || !m_MeshCullingPass || m_MeshCullDrawCount == 0)
			return;

		MeshCullingPushConstants pushConstants;

		pushConstants.ViewProjection = m_SceneData.SceneCamera.Camera.GetProjectionMatrix() * m_SceneData.SceneCamera.ViewMatrix;
		pushConstants.HZBUVFactorAndViewportSize = {
			m_SSROptions.HZBUvFactor.x,
			m_SSROptions.HZBUvFactor.y,
			(float)glm::max(1u, m_ViewportWidth),
			(float)glm::max(1u, m_ViewportHeight)
		};
		pushConstants.DrawCount = m_MeshCullDrawCount;
		pushConstants.FrustumCullingEnabled = m_Options.EnableFrustumCulling ? 1u : 0u;
		const uint32_t hzbMipCount = m_HierarchicalDepthTexture.Texture ? m_HierarchicalDepthTexture.Texture->GetMipLevelCount() : 0u;
		const bool hzbOcclusionReady = m_Options.EnableOcclusionCulling && m_HZBPrimed && hzbMipCount > 1;
		pushConstants.OcclusionCullingEnabled = hzbOcclusionReady ? 1u : 0u;
		pushConstants.NumDepthMips = hzbOcclusionReady ? hzbMipCount : 0u;
		pushConstants.DepthBias = m_Options.OcclusionDepthBias;
		pushConstants.BoundsScale = m_Options.OcclusionBoundsScale;
		pushConstants.LODEnabled = !m_Options.EnableMeshLODs ? 0u : m_Options.LODCrossFade ? 2u : 1u;
		pushConstants.CameraPositionAndLODScale = glm::vec4(m_SceneData.CameraPosition, m_Options.MeshLODDistanceScale);

		BeginProfiledGPU("MeshCullingPass");
		Renderer::BeginComputePass(m_CommandBuffer, m_MeshCullingPass);
		Renderer::DispatchCompute(m_CommandBuffer, m_MeshCullingPass, nullptr, { m_MeshCullDrawCount, 1, 1 }, Buffer(&pushConstants, sizeof(pushConstants)));
		m_MeshCullingPass->GetPipeline()->BufferMemoryBarrier(m_CommandBuffer, m_SBSVisibleObjectIndexes, ResourceAccessFlags::ShaderWrite, ResourceAccessFlags::ShaderRead);
		m_MeshCullingPass->GetPipeline()->BufferMemoryBarrier(m_CommandBuffer, m_SBSIndirectDrawCommands, PipelineStage::ComputeShader, ResourceAccessFlags::ShaderWrite, PipelineStage::DrawIndirect, ResourceAccessFlags::IndirectCommandRead);
		Renderer::EndComputePass(m_CommandBuffer, m_MeshCullingPass);
		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	// Skinning.glsl's push constants: edit both together.
	struct SkinningPushConstants
	{
		uint32_t VertexCount = 0;
		uint32_t PaletteBase = 0;
		uint32_t OutputBase = 0;
		uint32_t _pad0 = 0;
	};
	static_assert(sizeof(SkinningPushConstants) == 16, "Skinning.glsl push constants");

	uint32_t SceneRenderer::GetSkinnedMeshIndex(const StaticMeshRenderProxy& proxy, const Ref<MeshSource>& meshSource)
	{
		if (const auto it = m_SkinnedMeshIndex.find(proxy.PrimitiveID); it != m_SkinnedMeshIndex.end())
			return it->second;

		SkinnedMeshFrame frame;
		frame.Mesh = meshSource;
		frame.VertexCount = meshSource->GetSkinVertexCount();
		frame.PaletteBase = (uint32_t)m_SkinPaletteData.size();
		frame.OutputBase = m_SkinnedVertexTotal;
		m_SkinPaletteData.insert(m_SkinPaletteData.end(), proxy.SkinPalette.begin(), proxy.SkinPalette.end());
		m_SkinnedVertexTotal += frame.VertexCount;
		const uint32_t index = (uint32_t)m_SkinnedMeshes.size();
		m_SkinnedMeshes.push_back(frame);
		m_SkinnedMeshIndex.emplace(proxy.PrimitiveID, index);
		return index;
	}

	Ref<ComputePass> SceneRenderer::GetSkinMeshPass(const Ref<MeshSource>& meshSource)
	{
		SkinMeshPass& entry = m_SkinMeshPasses[meshSource.Raw()];
		entry.LastUsedFrame = m_SkinFrame;
		if (entry.Pass)
			return entry.Pass;

		ComputePassSpecification spec;
		spec.DebugName = "Skinning";
		spec.Pipeline = m_SkinningPipeline;
		Ref<ComputePass> pass = ComputePass::Create(spec);
		Ref<MeshSource> mesh = meshSource;
		pass->SetInput("SkinSourceVertices", mesh->GetSkinSourceBuffer());
		pass->SetInput("SkinInfluences", mesh->GetSkinInfluenceBuffer());
		pass->SetInput("SkinPalette", m_SBSSkinPalette);
		pass->SetInput("SkinnedVertices", m_SBSSkinnedVertices);
		if (!pass->Validate())
		{
			LUX_CORE_ERROR_TAG("Renderer", "Skinning pass for '{}' is not valid; its entities draw unskinned", mesh->GetFilePath());
			m_SkinMeshPasses.erase(meshSource.Raw());
			return nullptr;
		}
		pass->Bake();
		entry.Pass = pass;
		LUX_CORE_INFO_TAG("Renderer", "Skinning '{}': {} vertices, {} bones", mesh->GetFilePath(), mesh->GetSkinVertexCount(), mesh->GetBoneInfo().size());
		return pass;
	}

	void SceneRenderer::SkinningPass()
	{
		ScopedCPUProfile cpuProfile(*this, "SkinningPass");
		if (m_SkinnedMeshes.empty() || !m_SkinningPipeline)
			return;

		BeginProfiledGPU("SkinningPass");
		const bool gpuCulled = !m_SkinnedCullData.empty();
		if (gpuCulled)
		{
			[[maybe_unused]] static const bool s_Logged = (LUX_CORE_INFO_TAG("Renderer", "GPU animated culling: {} records", m_SkinnedCullConstants.RecordCount), true);
			Renderer::BeginComputePass(m_CommandBuffer, m_SkinnedCullingPass);
			Renderer::DispatchCompute(m_CommandBuffer, m_SkinnedCullingPass, nullptr, { (m_SkinnedCullConstants.RecordCount + 63) / 64, 1, 1 },
				Buffer(&m_SkinnedCullConstants, sizeof(m_SkinnedCullConstants)));
			m_SkinnedCullingPass->GetPipeline()->BufferMemoryBarrier(m_CommandBuffer, m_SBSIndirectDrawCommands, PipelineStage::ComputeShader, ResourceAccessFlags::ShaderWrite, PipelineStage::DrawIndirect, ResourceAccessFlags::IndirectCommandRead);
			Renderer::EndComputePass(m_CommandBuffer, m_SkinnedCullingPass);
		}
		for (size_t meshIndex = 0; meshIndex < m_SkinnedMeshes.size(); meshIndex++)
		{
			const SkinnedMeshFrame& skinned = m_SkinnedMeshes[meshIndex];
			const Ref<ComputePass> pass = GetSkinMeshPass(skinned.Mesh);
			if (!pass || skinned.VertexCount == 0)
				continue;

			SkinningPushConstants constants;
			constants.VertexCount = skinned.VertexCount;
			constants.PaletteBase = skinned.PaletteBase;
			constants.OutputBase = skinned.OutputBase;
			Renderer::BeginComputePass(m_CommandBuffer, pass);
			if (gpuCulled)
				Renderer::DispatchComputeIndirect(m_CommandBuffer, pass, m_SBSSkinnedDispatchArgs, meshIndex * sizeof(glm::uvec4), Buffer(&constants, sizeof(constants)));
			else
				Renderer::DispatchCompute(m_CommandBuffer, pass, nullptr, { (skinned.VertexCount + 63) / 64, 1, 1 }, Buffer(&constants, sizeof(constants)));
			Renderer::EndComputePass(m_CommandBuffer, pass);
		}
		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	void SceneRenderer::EarlyMeshCullingPass()
	{
		ScopedCPUProfile cpuProfile(*this, "EarlyMeshCullingPass");
		if (!m_UseGPUCullGroups || !m_MeshEarlyCullingPass || m_EarlyCullDrawCount == 0 || m_MeshCullDrawCount == 0)
			return;

		// Frustum and LOD only: the HZB does not exist yet.
		MeshCullingPushConstants pushConstants;
		pushConstants.OcclusionCullingEnabled = 0;
		pushConstants.NumDepthMips = 0;
		pushConstants.DepthBias = 0.0f;
		pushConstants.BoundsScale = 1.0f;
		pushConstants.EarlyPass = 1;

		pushConstants.ViewProjection = m_SceneData.SceneCamera.Camera.GetProjectionMatrix() * m_SceneData.SceneCamera.ViewMatrix;
		pushConstants.HZBUVFactorAndViewportSize = { 1.0f, 1.0f, (float)glm::max(1u, m_ViewportWidth), (float)glm::max(1u, m_ViewportHeight) };
		pushConstants.DrawCount = m_MeshCullDrawCount;
		pushConstants.FrustumCullingEnabled = m_Options.EnableFrustumCulling ? 1u : 0u;
		pushConstants.LODEnabled = !m_Options.EnableMeshLODs ? 0u : m_Options.LODCrossFade ? 2u : 1u;
		pushConstants.CameraPositionAndLODScale = glm::vec4(m_SceneData.CameraPosition, m_Options.MeshLODDistanceScale);

		BeginProfiledGPU("EarlyMeshCullingPass");
		Renderer::BeginComputePass(m_CommandBuffer, m_MeshEarlyCullingPass);
		Renderer::DispatchCompute(m_CommandBuffer, m_MeshEarlyCullingPass, nullptr, { m_MeshCullDrawCount, 1, 1 }, Buffer(&pushConstants, sizeof(pushConstants)));
		m_MeshEarlyCullingPass->GetPipeline()->BufferMemoryBarrier(m_CommandBuffer, m_SBSObjectIndexes, ResourceAccessFlags::ShaderWrite, ResourceAccessFlags::ShaderRead);
		m_MeshEarlyCullingPass->GetPipeline()->BufferMemoryBarrier(m_CommandBuffer, m_SBSIndirectDrawCommands, PipelineStage::ComputeShader, ResourceAccessFlags::ShaderWrite, PipelineStage::DrawIndirect, ResourceAccessFlags::IndirectCommandRead);
		Renderer::EndComputePass(m_CommandBuffer, m_MeshEarlyCullingPass);
		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	SceneRenderer::ShadowCullCameraState SceneRenderer::GetShadowCullCameraState() const
	{
		ShadowCullCameraState state;
		state.CameraPosition = m_SceneData.CameraPosition;
		// ShouldCullTinyDirectionalShadowCaster's pixels per radian.
		const float fovRadians = glm::radians(glm::clamp(m_SceneData.SceneCamera.FOV, 1.0f, 179.0f));
		const float viewportHeight = (float)glm::max(m_OutputViewportHeight, 1u);
		state.TinyCasterPixelsPerRadian = viewportHeight * 0.5f / glm::max(std::tan(fovRadians * 0.5f), 0.001f);
		state.LODDistanceScale = m_Options.MeshLODDistanceScale;
		state.MaxDrawDistance = m_Options.MaxDrawDistance;
		state.LODEnabled = m_Options.EnableMeshLODs;
		state.ShadowCullingEnabled = m_Options.EnableShadowCulling;
		return state;
	}

	void SceneRenderer::ShadowMeshCullingPass()
	{
		ScopedCPUProfile cpuProfile(*this, "ShadowMeshCullingPass");
		// Moving groups need fresh lists even on a static cache hit.
		const bool staticCached = !m_ShadowDrawTrial.Combined && AreStaticShadowCascadesValid() && m_StaticSpotShadowMapCacheValid;
		const uint32_t drawCount = staticCached ? m_DynamicShadowCullDrawCount : m_ShadowCullDrawCount;
		if (!m_UseGPUCullGroups || !m_ShadowCullingPass || drawCount == 0)
			return;

		// ShadowCulling.glsl's push constants.
		struct ShadowCullingPushConstants
		{
			glm::vec4 CameraPositionAndLODScale{ 0.0f };
			uint32_t DrawCount = 0;
			uint32_t RecordBase = 0;
			uint32_t FrustumBase = 0;
			uint32_t CascadeCount = 0;
			uint32_t SpotCount = 0;
			uint32_t LODEnabled = 0;
			uint32_t ShadowCullingEnabled = 0;
			float TinyCasterPixelsPerRadian = 0.0f;
		} pushConstants;
		static_assert(sizeof(ShadowCullingPushConstants) == 48, "ShadowCulling.glsl push constants");

		const ShadowCullCameraState cameraState = GetShadowCullCameraState();
		pushConstants.CameraPositionAndLODScale = glm::vec4(cameraState.CameraPosition, cameraState.LODDistanceScale);
		pushConstants.DrawCount = drawCount;
		pushConstants.RecordBase = m_ShadowCullRecordBase;
		pushConstants.FrustumBase = m_ShadowCullFrustumBase;
		pushConstants.CascadeCount = m_ShadowCascadeFrustumCount;
		pushConstants.SpotCount = m_SpotShadowFrustumCount;
		pushConstants.LODEnabled = cameraState.LODEnabled ? 1u : 0u;
		pushConstants.ShadowCullingEnabled = cameraState.ShadowCullingEnabled ? 1u : 0u;
		pushConstants.TinyCasterPixelsPerRadian = cameraState.TinyCasterPixelsPerRadian;

		m_ShadowCullDispatched = true;
		BeginProfiledGPU("ShadowMeshCullingPass");
		Renderer::BeginComputePass(m_CommandBuffer, m_ShadowCullingPass);
		Renderer::DispatchCompute(m_CommandBuffer, m_ShadowCullingPass, nullptr, { drawCount, 1, 1 }, Buffer(&pushConstants, sizeof(pushConstants)));
		m_ShadowCullingPass->GetPipeline()->BufferMemoryBarrier(m_CommandBuffer, m_SBSObjectIndexes, ResourceAccessFlags::ShaderWrite, ResourceAccessFlags::ShaderRead);
		m_ShadowCullingPass->GetPipeline()->BufferMemoryBarrier(m_CommandBuffer, m_SBSIndirectDrawCommands, PipelineStage::ComputeShader, ResourceAccessFlags::ShaderWrite, PipelineStage::DrawIndirect, ResourceAccessFlags::IndirectCommandRead);
		Renderer::EndComputePass(m_CommandBuffer, m_ShadowCullingPass);
		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	void SceneRenderer::BuildSkinnedCulling(std::vector<DrawIndexedIndirectCommand>& commands)
	{
		m_SkinnedCullData.clear();
		if (m_SkinnedCullRecords.empty())
			return;

		// The cascades' planes, then each spot tile's, then two uvec4 per record (SkinnedCulling.glsl).
		std::vector<glm::uvec4> data;
		auto pushPlanes = [&data](const Frustum& frustum)
		{
			for (const glm::vec4& plane : frustum.Planes)
				data.push_back(glm::floatBitsToUint(plane));
		};
		for (uint32_t cascade = 0; cascade < ShadowCascadeCount; cascade++)
			pushPlanes(m_ShadowCascadeFrustums[cascade]);
		for (uint32_t spot = 0; spot < m_SpotShadowFrustumCount; spot++)
			pushPlanes(m_SpotShadowFrustums[spot]);

		m_SkinnedCullConstants.ViewProjection = m_SceneData.SceneCamera.Camera.GetProjectionMatrix() * m_SceneData.SceneCamera.ViewMatrix;
		m_SkinnedCullConstants.RecordBase = (uint32_t)data.size();
		m_SkinnedCullConstants.RecordCount = (uint32_t)m_SkinnedCullRecords.size();
		m_SkinnedCullConstants.FrustumCullingEnabled = m_Options.EnableFrustumCulling ? 1u : 0u;
		m_SkinnedCullConstants.ShadowCullingEnabled = m_Options.EnableShadowCulling ? 1u : 0u;
		m_SkinnedCullConstants.CascadeCount = m_ShadowCascadeFrustumCount;
		m_SkinnedCullConstants.SpotCount = m_SpotShadowFrustumCount;

		// Six commands per bucket (the depth prepass, four cascades, the spot atlas); the cull writes their instances.
		std::unordered_map<MeshKey, uint32_t, MeshKeyHasher> bucketCommands;
		constexpr uint32_t targets = 2 + ShadowCascadeCount;
		for (const SkinnedCullRecord& record : m_SkinnedCullRecords)
		{
			const auto prepass = m_MeshTransformMap.find(record.Key);
			const auto shadow = record.Shadow ? m_ShadowMeshTransformMap.find(record.ShadowKey) : m_ShadowMeshTransformMap.end();
			const uint32_t instances = prepass != m_MeshTransformMap.end() ? (uint32_t)prepass->second.ObjectIndices.size() : 1u;

			const auto [bucket, added] = bucketCommands.try_emplace(record.Key, (uint32_t)commands.size());
			const uint32_t first = bucket->second;
			if (added)
			{
				const SubmeshLOD lod = m_SkinnedMeshes[record.Mesh].Mesh->GetSubmeshLOD(record.Key.SubmeshIndex, record.Key.LODIndex);
				DrawIndexedIndirectCommand command;
				command.IndexCount = lod.IndexCount;
				command.InstanceCount = 0;
				command.FirstIndex = lod.BaseIndex;
				command.VertexOffset = (int32_t)lod.BaseVertex;
				command.FirstInstance = 0;
				commands.insert(commands.end(), targets, command);
			}

			const auto offset = [first](uint32_t target) { return (first + target) * (uint32_t)sizeof(DrawIndexedIndirectCommand); };
			uint32_t mask = 1u | (record.Forced ? 0x100u : 0u);
			if (record.Prepass && prepass != m_MeshTransformMap.end())
			{
				TransformMapData& tmd = prepass->second;
				tmd.EarlyIndirectDrawOffsetBytes = offset(0);
				tmd.EarlyObjectIndexBase = tmd.ObjectIndexBase;
				tmd.EarlyCandidateCount = instances;
			}
			if (shadow != m_ShadowMeshTransformMap.end())
			{
				for (uint32_t cascade = 0; cascade < ShadowCascadeCount; cascade++)
				{
					shadow->second.Cascades[cascade].IndirectDrawOffsetBytes = offset(1 + cascade);
					mask |= 1u << (1 + cascade);
				}
				shadow->second.Spot.IndirectDrawOffsetBytes = offset(1 + ShadowCascadeCount);
				mask |= 1u << (1 + ShadowCascadeCount);
			}

			data.push_back(glm::floatBitsToUint(record.Sphere));
			data.push_back(glm::uvec4(record.Mesh, first, instances, mask));
		}

		m_SkinnedCullData = std::move(data);
	}

	void SceneRenderer::UpdateGeometryPool()
	{
		std::vector<PooledMesh> meshes;
		bool current = true;
		auto add = [&](Ref<MeshSource> source)
		{
			PooledMesh mesh{ source, source->GetVertexBuffer(), source->GetAttributeBuffer(), source->GetIndexBuffer() };
			if (!mesh.Vertices || !mesh.Attributes || !mesh.Indices || !mesh.Vertices->GetBuffer() || !mesh.Attributes->GetBuffer() || !mesh.Indices->GetBuffer())
				return;
			if (mesh.Indices->Is16Bit())
				return; // the merged-draw pool is 32-bit; these keep their own draws
			if (std::any_of(meshes.begin(), meshes.end(), [&](const PooledMesh& other) { return other.Source == source; }))
				return;
			const auto pooled = m_GeometryPool.find(source.Raw());
			current &= pooled != m_GeometryPool.end() && pooled->second.Vertices == mesh.Vertices && pooled->second.Indices == mesh.Indices;
			meshes.push_back(std::move(mesh));
		};
		for (auto& [key, group] : m_CullGroups)
			add(group.MeshSource);
		for (auto& [key, group] : m_ShadowCullGroups)
			add(group.MeshSource);
		if (current)
			return;

		// shortcut: the whole pool is copied again when a mesh joins it; grow in place if streaming makes this show.
		m_GeometryPool.clear();
		m_PendingPoolCopies.clear();
		uint64_t vertexCount = 0, indexCount = 0;
		for (PooledMesh& mesh : meshes)
		{
			mesh.VertexBase = (uint32_t)vertexCount;
			mesh.IndexBase = (uint32_t)indexCount;
			vertexCount += mesh.Vertices->GetSize() / sizeof(PackedVertex);
			indexCount += mesh.Indices->GetCount();
		}
		if (vertexCount == 0 || indexCount == 0)
			return;
		m_PoolVertices = VertexBuffer::CreateCopyTarget(vertexCount * sizeof(PackedVertex));
		m_PoolAttributes = VertexBuffer::CreateCopyTarget(vertexCount * sizeof(VertexAttributes));
		m_PoolIndices = IndexBuffer::Create(indexCount * sizeof(uint32_t));
		for (const PooledMesh& mesh : meshes)
			m_GeometryPool.emplace(mesh.Source.Raw(), mesh);
		m_PendingPoolCopies = std::move(meshes);
		LUX_CORE_INFO_TAG("Renderer", "Merged draws: {} meshes pooled, {} vertices, {} indices", m_GeometryPool.size(), vertexCount, indexCount);
	}

	void SceneRenderer::BuildMergedDraws()
	{
		m_MergedEntries.clear();
		for (MergedPass& pass : m_MergedPasses)
		{
			pass.Batches.clear();
			pass.First = pass.Count = 0;
		}

		if (!m_Options.EnableMergedDraws || !m_UseGPUCullGroups || !m_CullGroupsSubmitted || !m_MergeDrawsPass || RHIDevice::MaxIndirectDraws() < 2)
		{
			m_GeometryPool.clear();
			m_PendingPoolCopies.clear();
			m_PoolVertices = nullptr;
			m_PoolAttributes = nullptr;
			m_PoolIndices = nullptr;
			return;
		}
		UpdateGeometryPool();

		// Adds a bucket's commands (one per LOD when batched) to a variant; false leaves it to draw on its own.
		auto add = [this](uint32_t variant, const StaticDrawCommand& dc, uint32_t argsOffsetBytes, uint32_t commandCount, uint32_t instanceBase)
		{
			const auto mesh = m_GeometryPool.find(dc.MeshSource.Raw());
			if (mesh == m_GeometryPool.end() || argsOffsetBytes == std::numeric_limits<uint32_t>::max()
				|| dc.SkinnedVertexBase != StaticDrawCommand::NoSkinnedVertices)
				return false;
			for (uint32_t i = 0; i < commandCount; i++)
				m_MergedVariantScratch[variant].push_back({ argsOffsetBytes / (uint32_t)sizeof(DrawIndexedIndirectCommand) + i,
					mesh->second.IndexBase, mesh->second.VertexBase, instanceBase });
			return true;
		};
		auto close = [this](uint32_t passIndex)
		{
			MergedPass& pass = m_MergedPasses[passIndex];
			pass.First = (uint32_t)m_MergedEntries.size();
			for (uint32_t variant = 0; variant < (uint32_t)m_MergedVariantScratch.size(); variant++)
			{
				std::vector<MergedDrawEntry>& entries = m_MergedVariantScratch[variant];
				if (entries.empty())
					continue;
				pass.Batches.push_back({ variant, (uint32_t)m_MergedEntries.size(), (uint32_t)entries.size() });
				m_MergedEntries.insert(m_MergedEntries.end(), entries.begin(), entries.end());
				entries.clear();
			}
			pass.Count = (uint32_t)m_MergedEntries.size() - pass.First;
		};
		// The cull-group buckets of a main-view pass; the rest draw as usual.
		auto forEachGroupBucket = [this](MeshPassType passType, auto&& function)
		{
			const MeshPassState& pass = GetMeshPass(passType);
			for (const MeshKey& key : pass.DrawOrder)
			{
				if (!key.GPUCullGroup)
					continue;
				const auto drawIt = pass.DrawList.find(key);
				const auto transformIt = m_MeshTransformMap.find(key);
				if (drawIt != pass.DrawList.end() && transformIt != m_MeshTransformMap.end())
					function(key, drawIt->second, transformIt->second);
			}
		};

		forEachGroupBucket(MeshPassType::DepthPrepass, [&](const MeshKey& key, const StaticDrawCommand& dc, TransformMapData& tmd)
		{
			const uint32_t variant = (key.AlphaMasked ? 1u : 0u) | (key.TwoSided ? 2u : 0u) | (key.Mirrored ? 4u : 0u);
			tmd.EarlyMerged = add(variant, dc, tmd.EarlyIndirectDrawOffsetBytes, tmd.IndirectCount, tmd.EarlyObjectIndexBase);
		});
		close(MergedPreDepth);
		forEachGroupBucket(MeshPassType::Opaque, [&](const MeshKey& key, const StaticDrawCommand& dc, TransformMapData& tmd)
		{
			const uint32_t variant = (key.TwoSided ? 2u : 0u) | (key.Mirrored ? 4u : 0u);
			tmd.Merged = add(variant, dc, tmd.IndirectDrawOffsetBytes, tmd.IndirectCount, tmd.VisibleObjectIndexBase);
		});
		close(MergedGBuffer);

		// Shadow targets: the spot atlas, then the cascades back to back (dispatched as one range).
		const MeshPassState& shadowPass = GetMeshPass(MeshPassType::ShadowDepth);
		auto addShadowTarget = [&](uint32_t passIndex, auto&& target)
		{
			for (const MeshKey& key : shadowPass.DrawOrder)
			{
				if (!key.GPUCullGroup)
					continue;
				const auto drawIt = shadowPass.DrawList.find(key);
				const auto transformIt = m_ShadowMeshTransformMap.find(key);
				if (drawIt == shadowPass.DrawList.end() || transformIt == m_ShadowMeshTransformMap.end())
					continue;
				TransformMapData& tmd = target(transformIt->second);
				const uint32_t variant = (key.AlphaMasked ? 1u : 0u) | (key.StaticShadowCaster ? 2u : 0u);
				tmd.Merged = HasShadowCasterCandidates(key, tmd) && add(variant, drawIt->second, tmd.IndirectDrawOffsetBytes, tmd.IndirectCount, tmd.ObjectIndexBase);
			}
			close(passIndex);
		};
		if (m_SpotShadowCount > 0)
			addShadowTarget(MergedSpotShadow, [](ShadowTransformMapData& data) -> TransformMapData& { return data.Spot; });
		for (uint32_t cascade = 0; cascade < SanitizeActiveShadowCascadeCount(m_Options.ActiveShadowCascadeCount); cascade++)
			addShadowTarget(MergedCascade0 + cascade, [cascade](ShadowTransformMapData& data) -> TransformMapData& { return data.Cascades[cascade]; });

		if (m_MergedEntries.empty())
			return;
		Ref<SceneRenderer> instance = this;
		Renderer::Submit([instance, entries = m_MergedEntries]() mutable
		{
			const uint32_t entryBytes = (uint32_t)(entries.size() * sizeof(MergedDrawEntry));
			const uint32_t commandBytes = (uint32_t)(entries.size() * sizeof(DrawIndexedIndirectCommand));
			if (instance->m_SBSMergedDrawEntries->RT_Get()->GetSize() < entryBytes)
				instance->m_SBSMergedDrawEntries->Resize(entryBytes * 2u);
			if (instance->m_SBSMergedDrawCommands->RT_Get()->GetSize() < commandBytes)
				instance->m_SBSMergedDrawCommands->Resize(commandBytes * 2u);
			instance->m_SBSMergedDrawEntries->RT_Get()->RT_SetData(instance->m_UploadCommandBuffer, entries.data(), entryBytes);
		});
	}

	void SceneRenderer::DispatchMergedDraws(uint32_t first, uint32_t count)
	{
		if (count == 0)
			return;

		if (!m_PendingPoolCopies.empty())
		{
			Renderer::Submit([cmd = m_CommandBuffer, copies = std::move(m_PendingPoolCopies), vertices = m_PoolVertices,
				attributes = m_PoolAttributes, indices = m_PoolIndices]() mutable
			{
				for (const PooledMesh& mesh : copies)
				{
					cmd->RT_CopyBuffer(vertices->GetBuffer(), (uint64_t)mesh.VertexBase * sizeof(PackedVertex), mesh.Vertices->GetBuffer(), mesh.Vertices->GetSize());
					cmd->RT_CopyBuffer(attributes->GetBuffer(), (uint64_t)mesh.VertexBase * sizeof(VertexAttributes), mesh.Attributes->GetBuffer(), mesh.Attributes->GetSize());
					cmd->RT_CopyBuffer(indices->GetBuffer(), (uint64_t)mesh.IndexBase * sizeof(uint32_t), mesh.Indices->GetBuffer(), mesh.Indices->GetSize());
				}
			});
			m_PendingPoolCopies.clear();
		}

		const glm::uvec2 pushConstants(first, count);
		Renderer::BeginComputePass(m_CommandBuffer, m_MergeDrawsPass);
		Renderer::DispatchCompute(m_CommandBuffer, m_MergeDrawsPass, nullptr, { (count + 63) / 64, 1, 1 }, Buffer(&pushConstants, sizeof(pushConstants)));
		m_MergeDrawsPass->GetPipeline()->BufferMemoryBarrier(m_CommandBuffer, m_SBSMergedDrawCommands, PipelineStage::ComputeShader, ResourceAccessFlags::ShaderWrite, PipelineStage::DrawIndirect, ResourceAccessFlags::IndirectCommandRead);
		m_MergeDrawsPass->GetPipeline()->BufferMemoryBarrier(m_CommandBuffer, m_SBSIndirectDrawCommands, PipelineStage::ComputeShader, ResourceAccessFlags::ShaderRead, PipelineStage::DrawIndirect, ResourceAccessFlags::IndirectCommandRead);
		Renderer::EndComputePass(m_CommandBuffer, m_MergeDrawsPass);
	}

	void SceneRenderer::DrawMergedBatch(const MergedBatch& batch, uint32_t lightIndex)
	{
		Ref<SceneRenderer> instance = this;
		Renderer::Submit([instance, batch, lightIndex, vertices = m_PoolVertices, attributes = m_PoolAttributes, indices = m_PoolIndices]() mutable
		{
			// The commands carry each draw's object base in firstInstance.
			MeshDrawPushConstants pushConstants{};
			pushConstants.LightIndex = lightIndex;

			Ref<StorageBuffer> arguments = instance->m_SBSMergedDrawCommands->RT_Get();
			Renderer::IndexedDraw draw;
			draw.Vertices = vertices.Raw();
			draw.Attributes = attributes.Raw();
			draw.Indices = indices.Raw();
			draw.Constants = &pushConstants;
			draw.ConstantsSize = sizeof(pushConstants);
			draw.IndirectArguments = arguments.Raw();
			const uint32_t maxDraws = RHIDevice::MaxIndirectDraws();
			for (uint32_t first = 0; first < batch.Count; first += maxDraws)
			{
				draw.IndirectOffset = (uint64_t)(batch.First + first) * sizeof(DrawIndexedIndirectCommand);
				draw.IndirectCount = std::min(maxDraws, batch.Count - first);
				Renderer::RT_DrawIndexed(*instance->m_CommandBuffer, draw);
			}
		});
	}

	void SceneRenderer::SkyboxPass()
	{
		ScopedCPUProfile cpuProfile(*this, "SkyboxPass");
		Ref<TextureCube> radianceMap = GetEnvironmentRadianceMap(m_FrameEnvironment.Environment);
		if (!radianceMap)
			return;

		BeginProfiledGPU("SkyboxPass");

		// Set on the render thread, which reads the material in Prepare / the push constants; see
		// the environment bindings in BeginScene for the race a main-thread Set caused.
		Renderer::Submit([material = m_SkyboxMaterial, radianceMap, lod = m_FrameEnvironment.SkyboxLod,
			intensity = m_FrameEnvironment.EnvironmentIntensity, rotation = m_FrameEnvironment.EnvironmentRotation,
			sky = m_FrameEnvironment.Environment->Sky,
			stars = m_SceneData.SceneLightEnvironment.Stars, moonSize = m_SceneData.SceneLightEnvironment.MoonSize,
			sun = m_SceneData.SceneLightEnvironment.DirectionalLights[0]]() mutable
		{
			// A blurred sky has no sharp sun in it, and under a moon the light is the moon's.
			material->Set("u_Uniforms.SunDiscRadiance", sky && lod <= 0.0f && moonSize <= 0.0f ? Environment::ClearSky::DiscRadiance : 0.0f);
			const float radius = sky && sky->AtmosphericSunlight ? std::clamp(sun.LightSize, 0.0f, 30.0f) * 0.5f : 0.35f;
			material->Set("u_Uniforms.SunRadius", glm::radians(radius));
			material->Set("u_Uniforms.MoonDirection", sun.Direction);
			material->Set("u_Uniforms.MoonSize", glm::radians(moonSize));
			material->Set("u_Uniforms.Stars", stars);
			material->Set("u_Uniforms.SunDirection", sky ? sky->SunDirection : glm::vec3(0.0f, 1.0f, 0.0f));
			material->Set("u_Uniforms.Turbidity", sky ? sky->Turbidity : 1.0f);
			material->Set("u_Uniforms.TextureLod", lod);
			material->Set("u_Uniforms.Intensity", intensity);
			material->Set("u_Uniforms.Rotation", rotation);
			material->Set("u_Texture", radianceMap);
		});

		Renderer::BeginRenderPass(m_CommandBuffer, m_SkyboxPass);
		Renderer::SubmitFullscreenQuad(m_CommandBuffer, m_SkyboxPass->GetPipeline(), m_SkyboxMaterial);
		Renderer::EndRenderPass(m_CommandBuffer);

		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	void SceneRenderer::SelectedGeometryPass()
	{
		ScopedCPUProfile cpuProfile(*this, "SelectedGeometryPass");
		if (!m_SelectedGeometryPass) // editor-only target not created (runtime)
			return;

		const MeshPassState& selectedPass = GetMeshPass(MeshPassType::SelectedMask);
		if (selectedPass.DrawList.empty())
			return;

		BeginProfiledGPU("SelectedGeometryPass");
		Renderer::BeginRenderPass(m_CommandBuffer, m_SelectedGeometryPass);

		for (const MeshKey& key : selectedPass.DrawOrder)
		{
			const auto drawIt = selectedPass.DrawList.find(key);
			if (drawIt == selectedPass.DrawList.end()) continue;
			auto it = m_MeshTransformMap.find(key);
			if (it == m_MeshTransformMap.end()) continue;

			StaticDrawCommand drawCmd = drawIt->second;
			const MeshDrawParams params(it->second);

			Ref<SceneRenderer> instance = this;
			Renderer::Submit([instance, drawCmd, params]() mutable {
				instance->RT_DrawStaticMesh(
					instance->m_CommandBuffer, drawCmd, params, /*bindMaterial=*/false, 0, /*useVisibleObjectIndexes=*/true, instance->m_Options.EnableGPUDrivenRendering);
				});
		}

		Renderer::EndRenderPass(m_CommandBuffer);
		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	void SceneRenderer::GBufferPass()
	{
		ScopedCPUProfile cpuProfile(*this, "GBufferPass");
		UpdateLightmapRects();
		SyncRealtimeGI();
		BeginProfiledGPU("GBufferPass");
		DispatchMergedDraws(m_MergedPasses[MergedGBuffer].First, m_MergedPasses[MergedGBuffer].Count);
		Renderer::BeginRenderPass(m_CommandBuffer, m_GeometryPass);
		const bool meshlets = UsesMeshlets();
		int boundMeshletVariant = -1;

		// The same culling as the prepass, whose depth this pass tests for equality.
		const MeshPassState& opaquePass = GetMeshPass(MeshPassType::Opaque);
		bool twoSidedPipeline = false;
		bool mirroredPipeline = false;
		auto usePipeline = [&](bool twoSided, bool mirrored)
		{
			if (twoSided == twoSidedPipeline && mirrored == mirroredPipeline)
				return;
			twoSidedPipeline = twoSided;
			mirroredPipeline = mirrored;
			const Ref<Pipeline> mirroredVariant = twoSidedPipeline ? m_GeometryTwoSidedMirroredPipeline : m_GeometryMirroredPipeline;
			Renderer::SwitchRenderPassPipeline(m_CommandBuffer, m_GeometryPass,
				mirroredPipeline ? mirroredVariant : (twoSidedPipeline ? m_GeometryTwoSidedPipeline : nullptr));
		};
		for (const MeshKey& key : opaquePass.DrawOrder)
		{
			const auto drawIt = opaquePass.DrawList.find(key);
			if (drawIt == opaquePass.DrawList.end()) continue;
			auto it = m_MeshTransformMap.find(key);
			if (it == m_MeshTransformMap.end() || it->second.Merged) continue;

			StaticDrawCommand drawCmd = drawIt->second;
			MeshDrawParams params(it->second);
			if (meshlets)
			{
				const int variant = (key.TwoSided ? 1 : 0) | (key.Mirrored ? 2 : 0);
				if (variant != boundMeshletVariant)
				{
					boundMeshletVariant = variant;
					Renderer::SwitchRenderPassPipeline(m_CommandBuffer, m_GeometryMeshletPass, m_GeometryMeshletPipelines[variant]);
				}
				// As RT_DrawStaticMesh with the visible list: the late cull's instances, indirect when it wrote them.
				const bool indirect = m_Options.EnableGPUDrivenRendering && params.IndirectDrawOffsetBytes != std::numeric_limits<uint32_t>::max();
				params.ObjectIndexBase = params.VisibleObjectIndexBase;
				drawCmd.InstanceCount = key.GPUCullGroup ? it->second.EarlyCandidateCount : indirect ? drawCmd.InstanceCount : params.VisibleInstanceCount;
				DrawMeshletBucket(m_GeometryMeshletPipelines[variant], drawCmd, params, indirect);
				continue;
			}
			usePipeline(key.TwoSided, key.Mirrored);

			Ref<SceneRenderer> instance = this;
			Renderer::Submit([instance, drawCmd, params]() mutable {
				instance->RT_DrawStaticMesh(
					instance->m_CommandBuffer, drawCmd, params, /*bindMaterial=*/false, 0, /*useVisibleObjectIndexes=*/true, instance->m_Options.EnableGPUDrivenRendering);
				});
		}
		for (const MergedBatch& batch : m_MergedPasses[MergedGBuffer].Batches)
		{
			usePipeline((batch.Variant & 2u) != 0, (batch.Variant & 4u) != 0);
			DrawMergedBatch(batch, 0);
		}

		Renderer::EndRenderPass(m_CommandBuffer);
		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	void SceneRenderer::JoinAsyncClusters()
	{
		if (!m_AsyncClustersPending)
			return;
		m_CommandBuffer->End();
		m_CommandBuffer->Submit();
		Renderer::Submit([compute = m_ComputeCommandBuffer]()
		{
			Renderer::QueueWaitForCommandList(GPUQueue::Graphics, GPUQueue::Compute, compute->GetLastExecutionInstance());
		});
		m_AsyncClustersPending = false;
		m_CommandBuffer->Begin(/*continueFrame*/ true);
	}

	void SceneRenderer::DeferredLightingPass()
	{
		JoinAsyncClusters();
		ScopedCPUProfile cpuProfile(*this, "DeferredLightingPass");
		if (!m_DeferredLightingPass || !m_DeferredLightingMaterial)
			return;
		if (PathTracerCoversRaster())
			return;

		BeginProfiledGPU("DeferredLightingPass");
		Renderer::BeginRenderPass(m_CommandBuffer, m_DeferredLightingPass);
		Renderer::SubmitFullscreenQuad(m_CommandBuffer, m_DeferredLightingPass->GetPipeline(), m_DeferredLightingMaterial);
		Renderer::EndRenderPass(m_CommandBuffer);
		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	bool SceneRenderer::EnsureRTAreaLightPass()
	{
		if (m_RTAreaLightUnavailable || !RHIDevice::SupportsRayQuery() || !Renderer::GetShaderLibrary()->HasRayTracingShaders())
			return false;
		const auto framebuffer = m_AreaLightPass->GetTargetFramebuffer();
		if (m_RTAreaLightPass && m_RTAreaLightPass->GetTargetFramebuffer() == framebuffer)
			return true;

		auto library = Renderer::GetShaderLibrary();
		if (!library->GetShaders().contains("DeferredLighting_AreaRT"))
			library->Load("Resources/Shaders/DeferredLighting_AreaRT.glsl");
		if (!library->GetShaders().contains("DeferredLighting_AreaRT"))
		{
			LUX_CORE_ERROR_TAG("Renderer", "[RTAreaShadows] shader did not compile; using shadow maps");
			m_RTAreaLightUnavailable = true;
			return false;
		}
		if (!m_RayTracingScene)
			m_RayTracingScene = Ref<RayTracingScene>::Create();

		PipelineSpecification pipeline = m_AreaLightPass->GetPipeline()->GetSpecification();
		pipeline.Shader = library->Get("DeferredLighting_AreaRT");
		pipeline.DebugName = "RTAreaLights";
		RenderPassSpecification passSpec = m_AreaLightPass->GetSpecification();
		passSpec.DebugName = "RTAreaLights";
		passSpec.Pipeline = Pipeline::Create(pipeline);
		Ref<RenderPass> pass = RenderPass::Create(passSpec);
		BindSceneRenderPassInputs(pass, PassInputCommonScene | PassInputMaterialScene | PassInputShadowMaps | PassInputDepth | PassInputGBuffer);
		pass->SetInput("AreaLightData", m_UBSAreaLights);
		pass->SetInput("u_LTCMatrixTexture", Renderer::GetLTCMatrixTexture());
		pass->SetInput("u_LTCAmplitudeTexture", Renderer::GetLTCAmplitudeTexture());
		pass->SetInput("u_RTScene", Ref<RHIAccelerationStructure>(m_RayTracingScene));
		pass->SetInput("RTInstances", m_RayTracingScene->GetInstanceBuffer());
		if (!pass->Validate())
		{
			LUX_CORE_ERROR_TAG("Renderer", "[RTAreaShadows] pass inputs do not match the shader; using shadow maps");
			m_RTAreaLightUnavailable = true;
			return false;
		}
		pass->Bake();
		m_RTAreaLightMaterial = Material::Create(pipeline.Shader, "RTAreaLights");
		m_RTAreaLightPass = pass;
		return true;
	}

	void SceneRenderer::AreaLightPass()
	{
		ScopedCPUProfile cpuProfile(*this, "AreaLightPass");
		// Match deferred lighting. The tracer samples area lights itself and the
		// fast path needs the diffuse bake before direct lighting is added.
		if (!m_AreaLightPass || !m_AreaLightMaterial || PathTracerCoversRaster())
			return;

		BeginProfiledGPU("AreaLightPass");
		const bool translucent = m_Options.EnableRTTranslucentShadows;
		const uint32_t glassFlags = (translucent ? 1u : 0u) | (m_Options.EnableRTCaustics && !m_RTCausticsUnavailable ? 2u : 0u);
		if ((m_Options.EnableRTAreaLightShadows || translucent) && m_SubmittedRenderScene && EnsureRTAreaLightPass())
		{
			ApplyRTTuning();
			m_RTAreaLightPass->SetInput("u_DepthTexture", m_PreDepthPass->GetDepthOutput());
			m_RTAreaLightPass->SetInput("u_GBufferBaseColor", GetGeometryBaseColorOutput());
			m_RTAreaLightPass->SetInput("u_GBufferNormal", GetGeometryNormalOutput());
			m_RTAreaLightPass->SetInput("u_GBufferMetalRoughAO", GetGeometryMetalRoughOutput());
			m_RTAreaLightPass->SetInput("u_GBufferMaterialObjectID", GetGeometryMaterialIDOutput());
			const uint32_t rays = std::clamp(m_Options.RTAreaShadowRays, 1u, 32u);
			const auto instanceSnapshot = GetRayTracingInstances();
			Renderer::Submit([cb = m_CommandBuffer, scene = m_RayTracingScene, rtPass = m_RTAreaLightPass,
				rtMaterial = m_RTAreaLightMaterial, shadowMapPass = m_AreaLightPass, shadowMapMaterial = m_AreaLightMaterial,
				rays, glassFlags, instanceSnapshot]() mutable
			{
				scene->RT_Update(cb, *instanceSnapshot);
				if (scene->IsValid())
				{
					rtPass->Prepare();
					if (Renderer::RT_BeginRenderPass(*cb, *rtPass, {}, false))
					{
						rtMaterial->Set("u_AreaShadowSettings.Rays", rays);
						rtMaterial->Set("u_AreaShadowSettings.Translucent", glassFlags);
						Renderer::RT_SubmitFullscreenQuad(*cb, *rtPass->GetPipeline(), *rtMaterial);
						cb->RT_EndNRIRenderPass();
						return;
					}
				}
				shadowMapPass->Prepare();
				if (Renderer::RT_BeginRenderPass(*cb, *shadowMapPass, {}, false))
				{
					Renderer::RT_SubmitFullscreenQuad(*cb, *shadowMapPass->GetPipeline(), *shadowMapMaterial);
					cb->RT_EndNRIRenderPass();
				}
			});
		}
		else
		{
			Renderer::BeginRenderPass(m_CommandBuffer, m_AreaLightPass);
			Renderer::SubmitFullscreenQuad(m_CommandBuffer, m_AreaLightPass->GetPipeline(), m_AreaLightMaterial);
			Renderer::EndRenderPass(m_CommandBuffer);
		}
		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	int32_t SceneRenderer::SubmitParticles(const SceneRendererParticleBatch& batch, bool overlay)
	{
		if ((batch.Instances.empty() && !batch.GPU) || !m_ParticleMaterial)
			return -1;
		// An empty mesh system is submitted only for the path tracer (it keeps the mesh's BLAS); raster has nothing to do.
		if (batch.GPU && batch.MeshSource && batch.GPU->Alive == 0 && !m_Options.EnablePathTracer)
			return -1;

		const size_t room = c_MaxParticlesPerFrame - std::min<size_t>(m_ParticleInstances.size(), c_MaxParticlesPerFrame);
		const size_t count = std::min(room, batch.Instances.size());
		if (count < batch.Instances.size())
		{
			if (m_ParticlesDropped == 0)
				LUX_CORE_WARN_TAG("Renderer", "Particles: the frame's budget of {} particles is full; the rest are not drawn", c_MaxParticlesPerFrame);
			m_ParticlesDropped += static_cast<uint32_t>(batch.Instances.size() - count);
		}
		if (count == 0 && !batch.GPU)
			return -1;

		ParticleDraw draw;
		draw.Overlay = overlay;
		if (batch.GPU)
		{
			// 3 vec4 a slot, and the path history of a system with trails (ParticleRecords.glslh).
			const uint32_t perSlot = 3 + (batch.Header[35].w > 0.0f ? Particles::TrailPoints : 0);
			const uint32_t size = Particles::GPUHeaderSize + static_cast<uint32_t>(batch.GPU->Records.size()) * perSlot;
			m_ParticleRecordsNeeded += size;
			if (m_ParticleRecordCursor + size > m_ParticleRecordCapacity)
			{
				// Drawn from the next frame on, once the buffers have grown; past the maximum, never.
				if (m_ParticlesDropped++ == 0 && m_ParticleRecordCapacity == c_MaxParticleRecordVec4s)
					LUX_CORE_WARN_TAG("Renderer", "Particles: more than {} GPU particle slots; some systems are not drawn", c_MaxParticleRecordVec4s / 3);
				return -1;
			}
			draw.GPU = batch.GPU;
			draw.Header = batch.Header;
			draw.RegionBase = m_ParticleRecordCursor;
			m_ParticleRecordCursor += size;
			// Blended particles are drawn far to near; additive ones need no order.
			if (!overlay && !batch.MeshSource && batch.BlendMode != Particles::Blend::Additive && m_ParticleSortedSystems < c_MaxSortedParticleSystems)
			{
				draw.SortBase = m_ParticleSortedCursor;
				draw.Histogram = m_ParticleSortedSystems++ * c_ParticleSortBuckets;
				m_ParticleSortedCursor += static_cast<uint32_t>(batch.GPU->Records.size());
			}
		}
		draw.BlendMode = batch.BlendMode;
		if (batch.GPU && batch.MeshSource)
		{
			draw.MeshSource = batch.MeshSource;
			draw.Submeshes = batch.Submeshes;
			draw.Roughness = batch.Roughness;
			draw.Metalness = batch.Metalness;
		}
		draw.SoftDistance = batch.SoftDistance;
		draw.FirstInstance = batch.GPU ? 0u : static_cast<uint32_t>(m_ParticleInstances.size());
		draw.InstanceCount = batch.GPU ? batch.GPU->InWindow : static_cast<uint32_t>(count);
		if (batch.GPU && !draw.MeshSource)
			draw.InstanceCount *= 1 + static_cast<uint32_t>(batch.Header[35].w); // the trail's segments, then the particle
		// A 2D system without a texture draws solid quads, like Renderer2D's; a 3D one draws soft dots.
		const Ref<Texture2D> batchTexture = batch.Texture || !overlay ? batch.Texture : Renderer::GetWhiteTexture();
		if (batchTexture)
		{
			const auto found = std::find_if(m_ParticleTextures.begin(), m_ParticleTextures.end(), [&](const Ref<Texture2D>& texture) { return texture.Raw() == batchTexture.Raw(); });
			if (found != m_ParticleTextures.end())
				draw.TextureSlot = static_cast<int32_t>(found - m_ParticleTextures.begin());
			else if (m_ParticleTextures.size() < c_MaxParticleTextures)
			{
				draw.TextureSlot = static_cast<int32_t>(m_ParticleTextures.size());
				m_ParticleTextures.push_back(batchTexture);
			}
			// A frame with more textures than slots draws the rest as dots.
		}
		// A traced mesh particle samples its texture from the material table, in slots at its far end.
		if (draw.MeshSource && draw.TextureSlot >= 0 && m_Options.EnablePathTracer && m_BindlessTextures)
			m_BindlessTextures->SetSlot(BindlessTextureTable::GetCapacity() - c_MaxParticleTextures + draw.TextureSlot, m_ParticleTextures[draw.TextureSlot]);
		if (!batch.GPU)
			m_ParticleInstances.insert(m_ParticleInstances.end(), batch.Instances.begin(), batch.Instances.begin() + count);
		m_ParticleDraws.push_back(draw);
		return static_cast<int32_t>(m_ParticleDraws.size()) - 1;
	}

	void SceneRenderer::GrowParticleBuffers()
	{
		const uint32_t needed = std::exchange(m_ParticleRecordsNeeded, 0);
		if (needed <= m_ParticleRecordCapacity || m_ParticleRecordCapacity == c_MaxParticleRecordVec4s || !m_ParticleRecords)
			return;

		m_ParticleRecordCapacity = std::min(std::max(needed, m_ParticleRecordCapacity * 2), c_MaxParticleRecordVec4s);
		// The new buffers hold nothing: every record is uploaded again and the simulation starts each slot over.
		m_ParticleUploads.clear();
		LUX_CORE_INFO_TAG("Renderer", "Particles: GPU buffers grown to {} slots", m_ParticleRecordCapacity / 3);
		Renderer::Submit([records = m_ParticleRecords, state = m_ParticleState, sorted = m_ParticleSorted, capacity = m_ParticleRecordCapacity]() mutable
			{
				records->Resize(capacity * sizeof(glm::vec4));
				state->Resize(capacity * sizeof(glm::vec4));
				sorted->Resize(capacity / 3 * sizeof(uint32_t));
			});
	}

	// Uploads the frame's GPU particles and moves them, before anything draws them.
	void SceneRenderer::ParticleSimulatePass()
	{
		ScopedCPUProfile cpuProfile(*this, "ParticleSimulatePass");
		if (m_ParticleDraws.empty() || !m_ParticleMaterial)
			return;

		// GPU-driven systems: the header each frame, and only the records spawned since this renderer's last pass.
		std::unordered_map<uint64_t, ParticleUpload> uploads;
		for (const ParticleDraw& draw : m_ParticleDraws)
		{
			if (!draw.GPU)
				continue;
			const Particles::Ring& ring = *draw.GPU;
			const uint64_t capacity = ring.Records.size();
			m_ParticleRecords->SetData(m_CommandBuffer, draw.Header.data(), sizeof(Particles::GPUHeader), draw.RegionBase * sizeof(glm::vec4));

			const auto last = m_ParticleUploads.find(ring.Id);
			const uint64_t known = last != m_ParticleUploads.end() && last->second.Base == draw.RegionBase ? last->second.Written : 0;
			uint64_t from = std::max(known, ring.Written - std::min(ring.Written, capacity));
			while (from < ring.Written)
			{
				const uint64_t slot = from % capacity;
				const uint64_t run = std::min(ring.Written - from, capacity - slot);
				m_ParticleRecords->SetData(m_CommandBuffer, ring.Records.data() + slot, static_cast<uint32_t>(run * sizeof(Particles::GPURecord)),
					static_cast<uint32_t>((draw.RegionBase + Particles::GPUHeaderSize + slot * 3) * sizeof(glm::vec4)));
				from += run;
			}
			uploads[ring.Id] = { draw.RegionBase, ring.Written };
		}
		m_ParticleUploads = std::move(uploads);
		SimulateParticles();
		SubmitRayTracingParticles();

		// The textures of every system this frame, set once: a descriptor set changed between draws would change the
		// earlier draws of the same frame too.
		std::array<Ref<Texture2D>, c_MaxParticleTextures> textures;
		for (uint32_t slot = 0; slot < c_MaxParticleTextures; slot++)
			textures[slot] = slot < m_ParticleTextures.size() ? m_ParticleTextures[slot] : Renderer::GetWhiteTexture();
		Renderer::Submit([material = m_ParticleMaterial, meshMaterial = m_ParticleMeshMaterial, textures]() mutable
			{
				for (uint32_t slot = 0; slot < textures.size(); slot++)
				{
					material->Set("u_ParticleTextures", textures[slot], slot);
					meshMaterial->Set("u_ParticleTextures", textures[slot], slot);
				}
			});
	}

	bool SceneRenderer::HasMeshParticles() const
	{
		return std::ranges::any_of(m_ParticleDraws, [](const ParticleDraw& draw) { return draw.MeshSource && draw.GPU; });
	}

	bool SceneRenderer::ParticlesCastShadows() const
	{
		const auto& dirLight = m_SceneData.SceneLightEnvironment.DirectionalLights[0];
		return m_ParticleShadowPasses[0] && dirLight.Intensity > 0.0f && dirLight.CastShadows && HasMeshParticles();
	}

	bool SceneRenderer::ParticlesCastSpotShadows() const
	{
		return m_ParticleSpotShadowPass && m_SpotShadowCount > 0 && HasMeshParticles();
	}

	// Every mesh particle into the bound shadow target: a cascade, or -1 - an atlas tile (ParticleShadow.glsl).
	void SceneRenderer::DrawParticleShadowCasters(float target)
	{
		for (const ParticleDraw& draw : m_ParticleDraws)
		{
			if (!draw.MeshSource || !draw.GPU)
				continue;
			const auto& submeshes = draw.MeshSource->GetSubmeshes();
			for (uint32_t index : draw.Submeshes)
			{
				if (index >= submeshes.size())
					continue;
				const Submesh& submesh = submeshes[index];
				std::array<glm::vec4, 4> constants{};
				constants[0] = { static_cast<float>(draw.RegionBase), static_cast<float>((draw.GPU->Written - draw.GPU->InWindow) % draw.GPU->Records.size()), static_cast<float>(draw.GPU->Records.size()), target };
				const glm::mat4 rows = glm::transpose(submesh.Transform);
				for (int i = 0; i < 3; i++)
					constants[1 + i] = rows[i];
				Renderer::Submit([commandBuffer = m_CommandBuffer, source = draw.MeshSource, constants,
					indexCount = submesh.IndexCount, firstIndex = submesh.BaseIndex, vertexOffset = submesh.BaseVertex, instances = draw.InstanceCount]() mutable
					{
						Renderer::IndexedDraw mesh;
						mesh.Vertices = source->GetVertexBuffer().Raw();
						mesh.Indices = source->GetIndexBuffer().Raw();
						mesh.Constants = constants.data();
						mesh.ConstantsSize = sizeof(constants);
						mesh.IndexCount = indexCount;
						mesh.FirstIndex = firstIndex;
						mesh.VertexOffset = static_cast<int32_t>(vertexOffset);
						mesh.InstanceCount = instances;
						Renderer::RT_DrawIndexed(*commandBuffer, mesh);
					});
			}
		}
	}

	void SceneRenderer::ParticleShadowPass()
	{
		ScopedCPUProfile cpuProfile(*this, "ParticleShadowPass");
		if (!ParticlesCastShadows())
			return;
		BeginProfiledGPU("ParticleShadowPass");
		const uint32_t cascades = SanitizeActiveShadowCascadeCount(m_Options.ActiveShadowCascadeCount);
		for (uint32_t cascade = 0; cascade < cascades; cascade++)
		{
			Renderer::BeginRenderPass(m_CommandBuffer, m_ParticleShadowPasses[cascade], /*explicitClear=*/false);
			DrawParticleShadowCasters(static_cast<float>(cascade));
			Renderer::EndRenderPass(m_CommandBuffer);
			m_ShadowMapStaticOnlyCascades &= ~(1u << cascade);
		}
		EndProfiledGPU();
		m_ParticleShadowsDrawn = true;
	}

	void SceneRenderer::ParticleSpotShadowPass()
	{
		ScopedCPUProfile cpuProfile(*this, "ParticleSpotShadowPass");
		if (!ParticlesCastSpotShadows())
			return;
		BeginProfiledGPU("ParticleSpotShadowPass");
		Renderer::BeginRenderPass(m_CommandBuffer, m_ParticleSpotShadowPass, /*explicitClear=*/false);
		// shortcut: every particle into every tile; cull by each light's reach if many shadowed lights make this show.
		for (uint32_t tile = 0; tile < m_SpotShadowCount; tile++)
		{
			Renderer::SetViewport(m_CommandBuffer, (tile % m_SpotShadowAtlasGridSize) * m_SpotShadowTileSize, (tile / m_SpotShadowAtlasGridSize) * m_SpotShadowTileSize,
				m_SpotShadowTileSize, m_SpotShadowTileSize);
			DrawParticleShadowCasters(-1.0f - static_cast<float>(tile));
		}
		Renderer::SetViewport(m_CommandBuffer, 0, 0, m_SpotShadowMapSize, m_SpotShadowMapSize);
		Renderer::EndRenderPass(m_CommandBuffer);
		m_SpotShadowMapHoldsStaticOnly = false;
		EndProfiledGPU();
		m_ParticleSpotShadowsDrawn = true;
	}

	bool SceneRenderer::GrassCastsShadows() const
	{
		// Grass is omitted from the ray-traced scene. Cascades still carry blade and canopy shadows
		// for transmission; front-face RT sun lighting reads the RT mask, and contact shadows remain.
		const auto& dirLight = m_SceneData.SceneLightEnvironment.DirectionalLights[0];
		return m_Grass && HasGrass() && dirLight.Intensity > 0.0f && dirLight.CastShadows;
	}

	void SceneRenderer::DrawGrassShadows(uint32_t cascades)
	{
		cascades &= (1u << std::min(GrassRenderer::ShadowCascades, SanitizeActiveShadowCascadeCount(m_Options.ActiveShadowCascadeCount))) - 1u;
		if (!m_GrassShadowKey || !cascades)
			return;
		BeginProfiledGPU("GrassShadows");
		for (uint32_t cascade = 0; cascade < GrassRenderer::ShadowCascades; cascade++)
		{
			if (cascades & (1u << cascade))
				m_Grass->DrawShadows(m_CommandBuffer, cascade);
		}
		EndProfiledGPU();
	}

	bool SceneRenderer::HasGrass() const
	{
		return m_SubmittedRenderScene && !m_SubmittedRenderScene->GetGrassFields().empty();
	}

	void SceneRenderer::GrassGeneratePass()
	{
		ScopedCPUProfile cpuProfile(*this, "GrassGeneratePass");
		if (!HasGrass())
			return;
		BeginProfiledGPU("GrassGeneratePass");
		m_Grass->Generate(m_CommandBuffer, m_SubmittedRenderScene->GetGrassFields().front(), m_SceneData.CameraFrustum, m_SceneData.CameraPosition,
			m_ViewportHeight, m_Options.ShowGrassTiles);
		EndProfiledGPU();
	}

	void SceneRenderer::GrassPass()
	{
		ScopedCPUProfile cpuProfile(*this, "GrassPass");
		if (!HasGrass())
			return;
		BeginProfiledGPU("GrassPass");
		m_Grass->Draw(m_CommandBuffer);
		EndProfiledGPU();
	}

	void SceneRenderer::ParticleMeshPass()
	{
		ScopedCPUProfile cpuProfile(*this, "ParticleMeshPass");
		BeginProfiledGPU("ParticleMeshPass");
		Renderer::BeginRenderPass(m_CommandBuffer, m_ParticleMeshPass);
		for (const ParticleDraw& draw : m_ParticleDraws)
		{
			if (!draw.MeshSource || !draw.GPU)
				continue;
			const auto& submeshes = draw.MeshSource->GetSubmeshes();
			for (uint32_t index : draw.Submeshes)
			{
				if (index >= submeshes.size())
					continue;
				const Submesh& submesh = submeshes[index];
				// Ring: region, first slot, size. Surface: roughness, metalness, texture slot. Then the submesh's transform, by rows.
				std::array<glm::vec4, 5> constants{};
				constants[0] = { static_cast<float>(draw.RegionBase), static_cast<float>((draw.GPU->Written - draw.GPU->InWindow) % draw.GPU->Records.size()), static_cast<float>(draw.GPU->Records.size()), 0.0f };
				constants[1] = { draw.Roughness, draw.Metalness, static_cast<float>(draw.TextureSlot), 0.0f };
				const glm::mat4 rows = glm::transpose(submesh.Transform);
				for (int i = 0; i < 3; i++)
					constants[2 + i] = rows[i];
				Renderer::Submit([commandBuffer = m_CommandBuffer, pipeline = m_ParticleMeshPass->GetPipeline(), material = m_ParticleMeshMaterial, source = draw.MeshSource, constants,
					indexCount = submesh.IndexCount, firstIndex = submesh.BaseIndex, vertexOffset = submesh.BaseVertex, instances = draw.InstanceCount]() mutable
					{
						Renderer::IndexedDraw mesh;
						mesh.MaterialSet = Renderer::RT_GetMaterialDescriptorSet(pipeline->GetShader(), material.Raw());
						mesh.Vertices = source->GetVertexBuffer().Raw();
						mesh.Indices = source->GetIndexBuffer().Raw();
						mesh.Constants = constants.data();
						mesh.ConstantsSize = sizeof(constants);
						mesh.IndexCount = indexCount;
						mesh.FirstIndex = firstIndex;
						mesh.VertexOffset = static_cast<int32_t>(vertexOffset);
						mesh.InstanceCount = instances;
						Renderer::RT_DrawIndexed(*commandBuffer, mesh);
					});
			}
		}
		Renderer::EndRenderPass(m_CommandBuffer);
		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	void SceneRenderer::ParticlesPass()
	{
		ScopedCPUProfile cpuProfile(*this, "ParticlesPass");
		if (m_ParticleDraws.empty() || !m_ParticleMaterial || m_ParticleInstanceBuffers.empty())
			return;

		const uint32_t frameIndex = Renderer::GetCurrentFrameIndex() % static_cast<uint32_t>(m_ParticleInstanceBuffers.size());
		Ref<VertexBuffer> instanceBuffer = m_ParticleInstanceBuffers[frameIndex];
		if (!m_ParticleInstances.empty())
			instanceBuffer->SetData(m_ParticleInstances.data(), m_ParticleInstances.size() * sizeof(Particles::Instance));

		Ref<Image2D> glassMask = GetGlassMask();
		Renderer::Submit([passes = m_ParticlePasses, glassMask]() mutable
			{
				for (Ref<RenderPass>& pass : passes)
				{
					if (glassMask)
						pass->SetInput("u_GlassMask", glassMask);
					else
						pass->SetInput("u_GlassMask", Renderer::GetBlackTexture());
				}
			});

		BeginProfiledGPU("ParticlesPass");
		int openBlend = -1;
		for (const ParticleDraw& draw : m_ParticleDraws)
		{
			if (draw.Overlay || draw.MeshSource)
				continue;
			const int blend = static_cast<int>(draw.BlendMode);
			if (blend != openBlend)
			{
				if (openBlend >= 0)
					Renderer::EndRenderPass(m_CommandBuffer);
				Renderer::BeginRenderPass(m_CommandBuffer, m_ParticlePasses[blend]);
				openBlend = blend;
			}
			DrawParticles(m_CommandBuffer, m_ParticlePasses[blend], draw);
		}
		if (openBlend >= 0)
			Renderer::EndRenderPass(m_CommandBuffer);
		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	void SceneRenderer::DrawParticles(const Ref<RenderCommandBuffer>& commandBuffer, const Ref<RenderPass>& pass, const ParticleDraw& draw)
	{
		const Ref<VertexBuffer>& instanceBuffer = m_ParticleInstanceBuffers[Renderer::GetCurrentFrameIndex() % static_cast<uint32_t>(m_ParticleInstanceBuffers.size())];
		const glm::vec4 constants(static_cast<float>(draw.TextureSlot), draw.SoftDistance, draw.BlendMode == Particles::Blend::Additive ? 1.0f : 0.0f, draw.BlendMode == Particles::Blend::Premultiplied ? 1.0f : 0.0f);
		// x region, y first ring slot drawn, z ring size (0: the vertex stream carries the particles).
		glm::vec4 ring(0.0f);
		if (draw.GPU)
			ring = { static_cast<float>(draw.RegionBase), static_cast<float>((draw.GPU->Written - draw.GPU->InWindow) % draw.GPU->Records.size()), static_cast<float>(draw.GPU->Records.size()),
				draw.Histogram != 0xffffffffu ? static_cast<float>(draw.SortBase + 1) : 0.0f };
		Renderer::RenderInstancedGeometry(commandBuffer, pass->GetPipeline(), m_ParticleMaterial, m_ParticleQuadVertices, m_ParticleQuadIndices, instanceBuffer, 6, draw.FirstInstance, draw.InstanceCount, { constants, ring });
	}

	void SceneRenderer::DrawOverlayParticles(const Ref<RenderCommandBuffer>& commandBuffer, int32_t draw, const glm::mat4& viewProjection, const glm::mat4& view)
	{
		if (!m_OverlayParticlePass || m_ParticleInstanceBuffers.empty() || draw < 0 || draw >= static_cast<int32_t>(m_ParticleDraws.size()))
			return;

		// 2D particles lie in the world's XY plane like Renderer2D's quads, so the quad's axes are the world's.
		UBCamera camera{};
		camera.ViewProjection = viewProjection;
		camera.View = view;
		camera.InverseView = glm::mat4(1.0f);
		Ref<Image2D> glassMask = GetGlassMask();
		Renderer::Submit([commandBuffer, ubs = m_UBSOverlayCamera, camera, pass = m_OverlayParticlePass, glassMask]() mutable
			{
				ubs->RT_Get()->RT_SetData(commandBuffer, &camera, sizeof(camera));
				if (glassMask)
					pass->SetInput("u_GlassMask", glassMask);
				else
					pass->SetInput("u_GlassMask", Renderer::GetBlackTexture());
			});

		Renderer::BeginRenderPass(commandBuffer, m_OverlayParticlePass);
		DrawParticles(commandBuffer, m_OverlayParticlePass, m_ParticleDraws[draw]);
		Renderer::EndRenderPass(commandBuffer);
	}

	// ParticleSimulate.glsl's push constants: edit both together.
	struct ParticleSimulatePushConstants
	{
		uint32_t Base, Start, Count, Capacity, Mode, SortBase, Histogram, Collide;
	};

	void SceneRenderer::SimulateParticles()
	{
		const bool any = std::any_of(m_ParticleDraws.begin(), m_ParticleDraws.end(), [](const ParticleDraw& draw) { return draw.GPU != nullptr; });
		if (!any)
			return;

		if (m_ParticleSortedSystems)
		{
			const std::vector<uint32_t> zeros(m_ParticleSortedSystems * c_ParticleSortBuckets, 0u);
			m_ParticleHistogram->SetData(m_CommandBuffer, zeros.data(), static_cast<uint32_t>(zeros.size() * sizeof(uint32_t)));
		}

		if (m_ParticleColliders && !m_ParticleColliders->empty())
		{
			const uint32_t count = static_cast<uint32_t>(std::min<size_t>(m_ParticleColliders->size(), c_MaxParticleColliders));
			m_ParticleColliderBuffer->SetData(m_CommandBuffer, m_ParticleColliders->data(), count * sizeof(Particles::Collider));
		}

		Renderer::BeginComputePass(m_CommandBuffer, m_ParticleSimulatePass);
		const auto barrier = [this](const Ref<StorageBuffer>& buffer)
			{
				m_ParticleSimulatePass->GetPipeline()->BufferMemoryBarrier(m_CommandBuffer, buffer, PipelineStage::ComputeShader, ResourceAccessFlags::ShaderWrite,
					PipelineStage::ComputeShader, ResourceAccessFlags::ShaderRead);
			};
		barrier(m_ParticleState); // the last frame's writes

		// Mode 0 moves every system; 1 and 2 sort the blended ones.
		for (uint32_t mode = 0; mode < 3; mode++)
		{
			for (const ParticleDraw& draw : m_ParticleDraws)
			{
				if (!draw.GPU || (mode > 0 && draw.Histogram == 0xffffffffu))
					continue;
				const Particles::Ring& ring = *draw.GPU;
				const uint32_t capacity = static_cast<uint32_t>(ring.Records.size());
				const ParticleSimulatePushConstants constants{ draw.RegionBase, static_cast<uint32_t>((ring.Written - ring.InWindow) % capacity), ring.InWindow,
					capacity, mode, draw.SortBase, draw.Histogram, draw.Overlay ? 0u : 1u }; // 2D systems do not collide
				const uint32_t groups = mode == 1 ? 1u : (ring.InWindow + 63) / 64;
				if (groups)
					Renderer::DispatchCompute(m_CommandBuffer, m_ParticleSimulatePass, nullptr, { groups, 1, 1 }, Buffer(&constants, sizeof(constants)));
			}
			if (!m_ParticleSortedSystems)
				break;
			barrier(m_ParticleState);
			barrier(m_ParticleHistogram);
		}
		barrier(m_ParticleState); // ParticleRTInstances.glsl reads it too
		for (const Ref<StorageBuffer>& buffer : { m_ParticleState, m_ParticleSorted })
		{
			m_ParticleSimulatePass->GetPipeline()->BufferMemoryBarrier(m_CommandBuffer, buffer, PipelineStage::ComputeShader, ResourceAccessFlags::ShaderWrite,
				PipelineStage::VertexShader, ResourceAccessFlags::ShaderRead);
		}
		Renderer::EndComputePass(m_CommandBuffer, m_ParticleSimulatePass);
	}

	struct ParticleRTInstancePushConstants
	{
		glm::uvec4 Ring{};       // region base, first ring slot, slots alive, ring size
		glm::vec4 Transform[3]{}; // the submesh's transform, by rows
		glm::uvec4 Out{};        // first TLAS row, first instance id, TopLevelInstance words 12 and 13
		glm::uvec4 Geometry{};   // BLAS address (low, high), first vertex, first index
		glm::vec4 Surface{};     // roughness, metalness, bindless texture (negative: none)
	};

	void SceneRenderer::SubmitRayTracingParticles()
	{
		// A lightmap bake traces the same scene: particles must not be baked into it.
		if (!m_Options.EnablePathTracer || !m_RayTracingScene || !m_ParticleRTInstancePass || IsLightmapBaking())
			return;

		// Every instance costs TLAS build time, dead or alive: the ring sizes of all submeshes together are capped.
		constexpr uint32_t c_MaxTracedParticles = 131072;
		std::vector<ParticleRTInstancePushConstants> dispatches;
		RayTracingScene::ParticleSet set;
		WordHasher64 signature;
		uint32_t total = 0;
		for (const ParticleDraw& draw : m_ParticleDraws)
		{
			if (!draw.MeshSource || !draw.GPU)
				continue;
			const Particles::Ring& ring = *draw.GPU;
			const uint32_t capacity = static_cast<uint32_t>(ring.Records.size());
			const auto& submeshes = draw.MeshSource->GetSubmeshes();
			// A system is traced whole or not at all: never a mesh with parts missing.
			if (total + static_cast<uint64_t>(capacity) * draw.Submeshes.size() > c_MaxTracedParticles)
			{
				static bool warned = false;
				if (!std::exchange(warned, true))
					LUX_CORE_WARN_TAG("Renderer", "Particles: the path tracer takes {} mesh particle slots (ring size times submeshes); the systems over that are not traced", c_MaxTracedParticles);
				continue;
			}
			total += capacity * static_cast<uint32_t>(draw.Submeshes.size());
			for (uint32_t index : draw.Submeshes)
			{
				if (index >= submeshes.size() || submeshes[index].IndexCount == 0 || submeshes[index].VertexCount == 0)
					continue;

				const int32_t texture = draw.TextureSlot >= 0 ? static_cast<int32_t>(BindlessTextureTable::GetCapacity() - c_MaxParticleTextures) + draw.TextureSlot : -1;
				RayTracingScene::ParticleInput& input = set.Inputs.emplace_back();
				input.Geometry.Source = draw.MeshSource;
				input.Geometry.Submesh = index;
				input.Geometry.AlphaTested = texture >= 0;
				input.Count = ring.InWindow;
				input.Capacity = capacity;
				m_ParticlesNeedCutout |= texture >= 0;

				ParticleRTInstancePushConstants& push = dispatches.emplace_back();
				push.Ring = { draw.RegionBase, static_cast<uint32_t>((ring.Written - ring.InWindow) % capacity), ring.InWindow, capacity };
				const glm::mat4 rows = glm::transpose(submeshes[index].Transform);
				for (int i = 0; i < 3; i++)
					push.Transform[i] = rows[i];
				push.Surface = { draw.Roughness, draw.Metalness, static_cast<float>(texture), 0.0f };

				// The header holds the emitter, the step and the look: a paused system hashes the same and the image converges.
				signature.AddValue(draw.Header);
				signature.AddValue(push);
				signature.AddValue(ring.Id);
				signature.AddValue(ring.Written);
				signature.AddValue(draw.MeshSource.Raw());
				signature.AddValue(index);
				signature.AddValue(texture >= 0 ? m_ParticleTextures[draw.TextureSlot]->GetHash() : uint64_t(0));
			}
		}
		if (set.Inputs.empty())
			return;

		set.Signature = signature.Get();
		set.Write = [pass = m_ParticleRTInstancePass, cb = m_CommandBuffer, dispatches = std::move(dispatches)](
			std::span<const RayTracingScene::ParticleGeometry> geometry, uint32_t firstInstance, const Ref<StorageBuffer>& instances,
			const Ref<StorageBuffer>& tlasRows) mutable
		{
			pass->SetInput("RTInstances", instances);
			pass->SetInput("ParticleTLASRows", tlasRows);
			pass->Prepare();
			uint32_t first = 0;
			for (size_t i = 0; i < dispatches.size(); i++)
			{
				ParticleRTInstancePushConstants push = dispatches[i];
				const RayTracingScene::ParticleGeometry& blas = geometry[i];
				push.Out = { first, firstInstance + first, blas.InstanceWord, blas.FlagsWord };
				push.Geometry = { static_cast<uint32_t>(blas.BLASAddress), static_cast<uint32_t>(blas.BLASAddress >> 32), blas.VertexBase, blas.IndexBase };
				if (push.Ring.z > 0)
					Renderer::RT_DispatchCompute(*cb, *pass, { (push.Ring.z + 63) / 64, 1, 1 }, Buffer(&push, sizeof(push)));
				first += push.Ring.z;
			}
		};
		Renderer::Submit([scene = m_RayTracingScene, set = std::move(set)]() mutable
			{
				scene->RT_SetParticles(std::move(set));
			});
	}

	void SceneRenderer::TransparentForwardPass()
	{
		JoinAsyncClusters();
		ScopedCPUProfile cpuProfile(*this, "TransparentForwardPass");
		const MeshPassState& transparentPass = GetMeshPass(MeshPassType::Transparent);
		if (transparentPass.DrawList.empty())
			return;

		// Refraction reads this frame's pre-convolved scene; without a refractive material it is not
		// produced, so the pass gets a black texture. Applied on the render thread like its other inputs.
		Ref<Texture2D> refractionSource = m_FrameHasRefraction && m_PreConvolutedTexture.Texture ? m_PreConvolutedTexture.Texture : Renderer::GetBlackTexture();
		Renderer::Submit([transparentRenderPass = m_GeometryPassTransparent, refractionSource]() mutable
			{
				transparentRenderPass->SetInput("u_RefractionSource", refractionSource);
			});

		BeginProfiledGPU("TransparentForwardPass");
		Renderer::BeginRenderPass(m_CommandBuffer, m_GeometryPassTransparent);

		for (const MeshKey& key : transparentPass.DrawOrder)
		{
			const auto drawIt = transparentPass.DrawList.find(key);
			if (drawIt == transparentPass.DrawList.end()) continue;
			auto it = m_MeshTransformMap.find(key);
			if (it == m_MeshTransformMap.end()) continue;

			StaticDrawCommand drawCmd = drawIt->second;
			const MeshDrawParams params(it->second);

			Ref<SceneRenderer> instance = this;
			auto submitDraw = [&]()
				{
					Renderer::Submit([instance, drawCmd, params]() mutable {
						instance->RT_DrawStaticMesh(
							instance->m_CommandBuffer, drawCmd, params, /*bindMaterial=*/false, 0, /*useVisibleObjectIndexes=*/true, instance->m_Options.EnableGPUDrivenRendering);
						});
				};

			// A two-sided transparent blends its far side in before its near side: back faces, then front
			// faces (HDRP's "back then front"). The draw order between materials stays the sort's.
			// A mirrored instance takes the clockwise-front variants, and switches back after.
			if (key.TwoSided)
			{
				Renderer::SwitchRenderPassPipeline(m_CommandBuffer, m_GeometryPassTransparent,
					key.Mirrored ? m_TransparentBackFacesMirroredPipeline : m_TransparentBackFacesPipeline);
				submitDraw();
				Renderer::SwitchRenderPassPipeline(m_CommandBuffer, m_GeometryPassTransparent, key.Mirrored ? m_TransparentMirroredPipeline : nullptr);
			}
			else if (key.Mirrored)
				Renderer::SwitchRenderPassPipeline(m_CommandBuffer, m_GeometryPassTransparent, m_TransparentMirroredPipeline);
			submitDraw();
			if (key.Mirrored)
				Renderer::SwitchRenderPassPipeline(m_CommandBuffer, m_GeometryPassTransparent);
		}

		Renderer::EndRenderPass(m_CommandBuffer);
		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	void SceneRenderer::GeometryWireframePass()
	{
		ScopedCPUProfile cpuProfile(*this, "GeometryWireframePass");
		if (!m_GeometryWireframePass) // editor-only target not created (runtime)
			return;

		const MeshPassState& wireframePass = GetMeshPass(MeshPassType::Wireframe);
		const MeshPassState& colliderPass = GetMeshPass(MeshPassType::PhysicsCollider);
		const bool showColliders = (m_Options.ShowPhysicsColliders || m_Options.ShowDebugCategories) && !colliderPass.DrawList.empty();
		if ((!m_Options.ShowSelectedInWireframe || wireframePass.DrawList.empty()) && !showColliders)
			return;

		BeginProfiledGPU("GeometryWireframePass");
		Renderer::BeginRenderPass(m_CommandBuffer, m_GeometryWireframePass);

		if (m_Options.ShowSelectedInWireframe)
		{
			for (const MeshKey& key : wireframePass.DrawOrder)
			{
				const auto drawIt = wireframePass.DrawList.find(key);
				if (drawIt == wireframePass.DrawList.end()) continue;
				auto it = m_MeshTransformMap.find(key);
				if (it == m_MeshTransformMap.end()) continue;

				StaticDrawCommand drawCmd = drawIt->second;
				const MeshDrawParams params(it->second);

				Ref<SceneRenderer> instance = this;
				Renderer::Submit([instance, drawCmd, params]() mutable {
					instance->RT_DrawStaticMesh(
						instance->m_CommandBuffer, drawCmd, params, /*bindMaterial=*/true, 0, /*useVisibleObjectIndexes=*/false, false,
						instance->m_GeometryWireframePass->GetPipeline()->GetShader());
					});
			}
		}

		Renderer::EndRenderPass(m_CommandBuffer);

		if (showColliders)
		{
			// Material storage is read by queued draws; update it in the same queue.
			Renderer::Submit([simpleMaterial = m_SimpleColliderMaterial, complexMaterial = m_ComplexColliderMaterial,
				simpleColor = m_Options.SimplePhysicsCollidersColor, complexColor = m_Options.ComplexPhysicsCollidersColor]() mutable
			{
				simpleMaterial->Set("u_MaterialUniforms.Color", simpleColor);
				complexMaterial->Set("u_MaterialUniforms.Color", complexColor);
			});
			auto drawColliders = [&](Ref<RenderPass> renderPass)
			{
				Renderer::BeginRenderPass(m_CommandBuffer, renderPass);
				for (const MeshKey& key : colliderPass.DrawOrder)
				{
					const auto drawIt = colliderPass.DrawList.find(key);
					if (drawIt == colliderPass.DrawList.end()) continue;
					auto it = m_MeshTransformMap.find(key);
					if (it == m_MeshTransformMap.end()) continue;

					StaticDrawCommand drawCmd = drawIt->second;
					const MeshDrawParams params(it->second);

					Ref<SceneRenderer> instance = this;
					Renderer::Submit([instance, drawCmd, params]() mutable {
						instance->RT_DrawStaticMesh(
							instance->m_CommandBuffer, drawCmd, params, /*bindMaterial=*/true, 0, /*useVisibleObjectIndexes=*/false, false,
							instance->m_GeometryWireframePass->GetPipeline()->GetShader());
						});
				}
				Renderer::EndRenderPass(m_CommandBuffer);
			};
			// Category views fill each surface translucently, then outline it with the same colour.
			if (m_Options.ShowDebugCategories && m_DebugCategoryFillPass)
				drawColliders(m_DebugCategoryFillPass);
			drawColliders(m_Options.ShowPhysicsCollidersOnTop && !m_Options.ShowDebugCategories
				? m_GeometryWireframePass : m_PhysicsColliderPass);
		}

		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	void SceneRenderer::GBufferDebugPass()
	{
		ScopedCPUProfile cpuProfile(*this, "GBufferDebugPass");
		if (!m_GBufferDebugPass || !m_GBufferDebugMaterial)
			return;

		const uint32_t debugMode = ResolveGBufferDebugMode(m_DebugViewMode);
		if (debugMode == 0)
			return;

		m_GBufferDebugMaterial->Set("u_Uniforms.Mode", debugMode);

		BeginProfiledGPU("GBufferDebugPass");
		Renderer::BeginRenderPass(m_CommandBuffer, m_GBufferDebugPass);
		Renderer::SubmitFullscreenQuad(m_CommandBuffer, m_GBufferDebugPass->GetPipeline(), m_GBufferDebugMaterial);
		Renderer::EndRenderPass(m_CommandBuffer);
		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	void SceneRenderer::GTAOCompute()
	{
		ScopedCPUProfile cpuProfile(*this, "GTAO");
		if (!m_Options.EnableGTAO || !m_GTAOComputePass || !m_GTAOOutputImage)
			return;
		if (PathTracerCoversRaster())
			return;

		BeginProfiledGPU("GTAO");
		Renderer::BeginComputePass(m_CommandBuffer, m_GTAOComputePass);
		Renderer::DispatchCompute(m_CommandBuffer, m_GTAOComputePass, nullptr, m_GTAOWorkGroups, Buffer(&m_GTAODataCB, sizeof(m_GTAODataCB)));
		Renderer::EndComputePass(m_CommandBuffer, m_GTAOComputePass);
		m_GTAOComputePass->GetPipeline()->ImageMemoryBarrier(m_CommandBuffer, m_GTAOOutputImage, ResourceAccessFlags::ShaderWrite, ResourceAccessFlags::ShaderRead);
		m_GTAOComputePass->GetPipeline()->ImageMemoryBarrier(m_CommandBuffer, m_GTAOEdgesOutputImage, ResourceAccessFlags::ShaderWrite, ResourceAccessFlags::ShaderRead);
		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	void SceneRenderer::GTAODenoiseCompute()
	{
		ScopedCPUProfile cpuProfile(*this, "GTAO-Denoise");
		if (!m_Options.EnableGTAO || !m_GTAODenoisePass[0] || !m_GTAODenoisePass[1] || !m_GTAOOutputImage)
			return;
		if (PathTracerCoversRaster())
			return;

		const uint32_t denoisePasses = (uint32_t)glm::max(m_Options.GTAODenoisePasses, 0);
		if (denoisePasses == 0)
		{
			m_GTAOFinalImage = m_GTAOOutputImage;
			if (m_AOCompositePass && m_AOCompositePass->IsInputValid("u_GTAOTex"))
			{
				m_AOCompositePass->SetInput("u_GTAOTex", m_GTAOFinalImage);
				m_AOCompositePass->SetInput("u_Depth", m_PreDepthPass->GetDepthOutput());
				m_AOCompositePass->SetInput("u_Normal", GetGeometryNormalOutput());
			}
			return;
		}

		m_GTAODenoiseConstants.DenoiseBlurBeta = m_GTAODataCB.DenoiseBlurBeta;
		m_GTAODenoiseConstants.ResolutionScale = m_GTAODataCB.ResolutionScale;

		BeginProfiledGPU("GTAO-Denoise");
		for (uint32_t pass = 0; pass < denoisePasses; pass++)
		{
			const uint32_t passIndex = (pass % 2u) != 0u ? 1u : 0u;
			Ref<ComputePass> denoisePass = m_GTAODenoisePass[passIndex];
			Ref<Image2D> outputImage = passIndex == 0 ? m_GTAODenoiseImage : m_GTAOOutputImage;

			Renderer::BeginComputePass(m_CommandBuffer, denoisePass);
			Renderer::DispatchCompute(m_CommandBuffer, denoisePass, nullptr, m_GTAODenoiseWorkGroups, Buffer(&m_GTAODenoiseConstants, sizeof(m_GTAODenoiseConstants)));
			Renderer::EndComputePass(m_CommandBuffer, denoisePass);
			denoisePass->GetPipeline()->ImageMemoryBarrier(m_CommandBuffer, outputImage, ResourceAccessFlags::ShaderWrite, ResourceAccessFlags::ShaderRead);
		}

		m_GTAOFinalImage = (denoisePasses % 2u) != 0u ? m_GTAODenoiseImage : m_GTAOOutputImage;
		if (m_AOCompositePass && m_AOCompositePass->IsInputValid("u_GTAOTex"))
		{
			m_AOCompositePass->SetInput("u_GTAOTex", m_GTAOFinalImage);
			m_AOCompositePass->SetInput("u_Depth", m_PreDepthPass->GetDepthOutput());
			m_AOCompositePass->SetInput("u_Normal", GetGeometryNormalOutput());
		}

		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	void SceneRenderer::RebakeAOPassInputs()
	{
		// The GTAO-on variant newly declares Camera (set 2), the samplers, and the
		// GTAO textures. Rebind the full set and rebake so the pass validates. No-ops
		// until the recompiled variant is live (Camera declared), so it's safe to call
		// while the shader reload is still pending — it just retries next frame.
		auto rebind = [&](Ref<RenderPass>& pass) -> bool
		{
			if (!pass || !pass->IsInputValid("Camera"))
				return false;

			pass->SetInput("Camera", m_UBSCamera);
			pass->SetInput("r_DefaultSampler", Renderer::GetDefaultSampler());
			pass->SetInput("r_PointSampler", Renderer::GetPointSampler());
			pass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
			if (pass->IsInputValid("u_GTAOTex"))
			{
				pass->SetInput("u_GTAOTex", m_GTAOFinalImage);
				pass->SetInput("u_Depth", m_PreDepthPass->GetDepthOutput());
				pass->SetInput("u_Normal", GetGeometryNormalOutput());
			}
			pass->Bake();
			return true;
		};

		const bool compositeReady = rebind(m_AOCompositePass);
		rebind(m_AODebugPass);

		// Clear only once the composite pass's new variant is live; otherwise leave the
		// flag set and retry next frame (the shader reload may not have landed yet).
		if (compositeReady)
			m_AOPassInputsDirty = false;
	}

	void SceneRenderer::AOComposite()
	{
		ScopedCPUProfile cpuProfile(*this, "AOComposite");
		if (!m_AOCompositePass || !m_AOCompositeMaterial || !m_GTAOFinalImage)
			return;
		if (PathTracerCoversRaster())
			return;

		if (m_AOPassInputsDirty)
			RebakeAOPassInputs();

		if (m_AOCompositePass->IsInputValid("u_GTAOTex"))
		{
			m_AOCompositePass->SetInput("u_GTAOTex", m_GTAOFinalImage);
			m_AOCompositePass->SetInput("u_Depth", m_PreDepthPass->GetDepthOutput());
			m_AOCompositePass->SetInput("u_Normal", GetGeometryNormalOutput());
		}

		// Tell the shader which byte the visibility term lives in (high byte for
		// bent normals, low byte otherwise). Sourced from the same option that
		// drives the GTAO producer's packing so the decode can't desync.
		// Only once the GTAO variant of the shader is live: switching GTAO on changes the shader's macro, and the
		// recompile (on a worker after the first frames) lands a few frames after the option does. Until then the
		// old variant has no such member.
		if (m_Options.EnableGTAO && m_AOCompositePass->IsInputValid("u_GTAOTex"))
			m_AOCompositeMaterial->Set("u_AOSettings.BentNormals", m_Options.GTAOBentNormals ? 1u : 0u);

		BeginProfiledGPU("AOComposite");
		Renderer::BeginRenderPass(m_CommandBuffer, m_AOCompositePass);
		ApplyCoarseFragmentShadingRate();
		Renderer::SubmitFullscreenQuad(m_CommandBuffer, m_AOCompositePass->GetPipeline(), m_AOCompositeMaterial);
		Renderer::EndRenderPass(m_CommandBuffer);
		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	void SceneRenderer::AODebugPass()
	{
		ScopedCPUProfile cpuProfile(*this, "AODebug");
		if (!m_AODebugPass || !m_AODebugMaterial || !m_GTAOFinalImage)
			return;

		if (m_AODebugPass->IsInputValid("u_GTAOTex"))
		{
			m_AODebugPass->SetInput("u_GTAOTex", m_GTAOFinalImage);
			m_AODebugPass->SetInput("u_Depth", m_PreDepthPass->GetDepthOutput());
			m_AODebugPass->SetInput("u_Normal", GetGeometryNormalOutput());
		}

		if (m_Options.EnableGTAO)
			m_AODebugMaterial->Set("u_AOSettings.BentNormals", m_Options.GTAOBentNormals ? 1u : 0u);

		BeginProfiledGPU("AODebug");
		Renderer::BeginRenderPass(m_CommandBuffer, m_AODebugPass);
		Renderer::SubmitFullscreenQuad(m_CommandBuffer, m_AODebugPass->GetPipeline(), m_AODebugMaterial);
		Renderer::EndRenderPass(m_CommandBuffer);
		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	void SceneRenderer::PreConvolutionCompute()
	{
		ScopedCPUProfile cpuProfile(*this, "PreConvolution");
		if (!(SSRActive() || m_FrameHasRefraction) || !m_PreConvolutionComputePass || !m_PreConvolutedTexture.Texture || m_PreConvolutionMaterials.empty())
			return;
		if (PathTracerCoversRaster())
			return;

		struct PreConvolutionComputePushConstants
		{
			int PrevLod = 0;
			int Mode = 0;
		} pushConstants;

		Ref<Image2D> preConvolutedImage = m_PreConvolutedTexture.Texture->GetImage();
		auto transitionMip = [commandBuffer = m_CommandBuffer, preConvolutedImage](uint32_t mip, ResourceState state, const char* label)
		{
			std::string markerName = std::format("Barrier PreConvolution mip {} {}", mip, label);
			Renderer::Submit([commandBuffer, preConvolutedImage, mip, state, markerName]() mutable
			{
				// During a viewport resize the pre-convolution image can be mid-recreation with no GPU
				// texture; a barrier on an unallocated resource is meaningless, so skip it.
				const TrackedTexture texture = preConvolutedImage ? preConvolutedImage->GetImageInfo().Tracked : TrackedTexture{};
				if (!texture.Handle)
					return;
				commandBuffer->RT_BeginMarker(markerName);
				commandBuffer->RT_TransitionTextureState(texture, { mip, 1, 0, 1 }, state);
				commandBuffer->RT_CommitBarriers();
				commandBuffer->RT_EndMarker();
			});
		};

		BeginProfiledGPU("PreConvolution");
		Renderer::BeginComputePass(m_CommandBuffer, m_PreConvolutionComputePass);

		if (m_PreConvolutionMaterials[0])
		{
			auto [width, height] = m_PreConvolutedTexture.Texture->GetMipSize(0);
			const glm::uvec3 workGroups = { DivideRoundUp(glm::max(1u, width), 16u), DivideRoundUp(glm::max(1u, height), 16u), 1 };
			pushConstants.PrevLod = 0;
			pushConstants.Mode = 0;
			transitionMip(0, ResourceState::UnorderedAccess, "write");
			Renderer::DispatchCompute(m_CommandBuffer, m_PreConvolutionComputePass, m_PreConvolutionMaterials[0], workGroups, Buffer(&pushConstants, sizeof(pushConstants)));
			transitionMip(0, ResourceState::ShaderResource, "read");
		}

		const uint32_t mipCount = m_PreConvolutedTexture.Texture->GetMipLevelCount();
		for (uint32_t mip = 1; mip < mipCount && mip < m_PreConvolutionMaterials.size(); mip++)
		{
			if (!m_PreConvolutionMaterials[mip])
				continue;

			auto [mipWidth, mipHeight] = m_PreConvolutedTexture.Texture->GetMipSize(mip);
			const glm::uvec3 workGroups = { DivideRoundUp(glm::max(1u, mipWidth), 16u), DivideRoundUp(glm::max(1u, mipHeight), 16u), 1 };
			pushConstants.PrevLod = (int)mip - 1;

			pushConstants.Mode = 1;
			transitionMip(mip, ResourceState::UnorderedAccess, "write");
			Renderer::DispatchCompute(m_CommandBuffer, m_PreConvolutionComputePass, m_PreConvolutionMaterials[mip], workGroups, Buffer(&pushConstants, sizeof(pushConstants)));
			transitionMip(mip, ResourceState::ShaderResource, "read");

			pushConstants.Mode = 2;
			transitionMip(mip, ResourceState::UnorderedAccess, "write");
			Renderer::DispatchCompute(m_CommandBuffer, m_PreConvolutionComputePass, m_PreConvolutionMaterials[mip], workGroups, Buffer(&pushConstants, sizeof(pushConstants)));
			transitionMip(mip, ResourceState::ShaderResource, "read");
		}

		Renderer::EndComputePass(m_CommandBuffer, m_PreConvolutionComputePass);
		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	bool SceneRenderer::SSRActive() const
	{
		return m_Options.EnableSSR && !(m_Options.EnableRTReflections && RHIDevice::SupportsRayQuery()
			&& Renderer::GetShaderLibrary()->HasRayTracingShaders() && !m_RTReflUnavailable);
	}

	void SceneRenderer::SSRCompute()
	{
		ScopedCPUProfile cpuProfile(*this, "SSR");
		if (!SSRActive() || !m_SSRPass || !m_SSRImage)
			return;
		if (PathTracerCoversRaster())
			return;

		SSROptionsUB ssrOptions = m_SSROptions;
		m_Options.SSRResolutionScale = GetSSRQualityResolutionScale(m_Options.SSRQuality);
		ssrOptions.ResolutionScale = GetEffectResolutionDivisor(m_Options.SSRResolutionScale);
		ssrOptions.HalfRes = ssrOptions.ResolutionScale > 1u;

		BeginProfiledGPU("SSR");
		Renderer::BeginComputePass(m_CommandBuffer, m_SSRPass);
		Renderer::DispatchCompute(m_CommandBuffer, m_SSRPass, nullptr, m_SSRWorkGroups, Buffer(&ssrOptions, sizeof(ssrOptions)));
		Renderer::EndComputePass(m_CommandBuffer, m_SSRPass);
		m_SSRPass->GetPipeline()->ImageMemoryBarrier(m_CommandBuffer, m_SSRImage, ResourceAccessFlags::ShaderWrite, ResourceAccessFlags::ShaderRead);
		m_SSRFinalImage = m_SSRImage;
		if (m_SSRCompositePass)
			m_SSRCompositePass->SetInput("u_SSR", m_SSRFinalImage);
		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	void SceneRenderer::SSRCompositePass()
	{
		ScopedCPUProfile cpuProfile(*this, "SSRComposite");
		if (!SSRActive() || !m_SSRCompositePass || !m_SSRCompositeMaterial)
			return;
		if (PathTracerCoversRaster())
			return;

		// The composite is a straight upsampling sample of the SSR buffer, matching Hazel.
		// The bilateral upscale that used to live here weighted each tap by its own alpha and
		// then normalised, so a pixel with no reflection (alpha 0) inherited the colour AND
		// the alpha of a neighbour that did have one - bleeding dark, high-confidence samples
		// a texel wide and producing blocky dark patches at reduced SSR resolution.
		m_Options.SSRResolutionScale = GetSSRQualityResolutionScale(m_Options.SSRQuality);

		BeginProfiledGPU("SSRComposite");
		Renderer::BeginRenderPass(m_CommandBuffer, m_SSRCompositePass);
		ApplyCoarseFragmentShadingRate();
		Renderer::SubmitFullscreenQuad(m_CommandBuffer, m_SSRCompositePass->GetPipeline(), m_SSRCompositeMaterial);
		Renderer::EndRenderPass(m_CommandBuffer);
		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	void SceneRenderer::DOFPass()
	{
		ScopedCPUProfile cpuProfile(*this, "DOF");
		const PostProcessSettings postProcessSettings = GetResolvedPostProcessSettings();
		if (!postProcessSettings.DOFEnabled || !m_DOFPass || !m_DOFMaterial)
			return;

		const float focusDistance = glm::max(0.001f, postProcessSettings.DOFFocusDistance);
		m_DOFMaterial->Set("u_Uniforms.DOFParams", glm::vec2(focusDistance, postProcessSettings.DOFBlurSize));

		BeginProfiledGPU("DOF");
		Renderer::BeginRenderPass(m_CommandBuffer, m_DOFPass);
		ApplyCoarseFragmentShadingRate();
		Renderer::SubmitFullscreenQuad(m_CommandBuffer, m_DOFPass->GetPipeline(), m_DOFMaterial);
		Renderer::EndRenderPass(m_CommandBuffer);

		if (CanCompositeDOFIntoFinalTarget())
			Renderer::CopyImage(m_CommandBuffer, m_DOFPass->GetOutput(0), m_CompositePass->GetOutput(0));

		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	void SceneRenderer::SMAAPass()
	{
		ScopedCPUProfile cpuProfile(*this, "SMAA");
		if (!IsSMAAReady())
			return;

		Ref<Image2D> input = GetPostProcessInputImage();
		if (!input)
			return;

		const glm::vec4 rtMetrics = {
			m_InvViewportWidth, m_InvViewportHeight,
			(float)m_ViewportWidth, (float)m_ViewportHeight
		};

		// Rebound per frame: the image SMAA antialiases is the composite output, or the
		// DOF output when DOF resolves into its own target.
		m_SMAAEdgeComputePass->SetInput("u_InputTex", input);
		m_SMAAWeightAndBlendComputePass->SetInput("u_InputTex", input);

		Renderer::BeginGPUPerfMarker(m_CommandBuffer, "SMAA");

		// Pass 1: edge detection.
		{
			struct { glm::vec4 RTMetrics; float Threshold; float LocalContrast; float Pad0; float Pad1; } constants;
			constants.RTMetrics = rtMetrics;
			constants.Threshold = glm::max(0.001f, m_Options.SMAAThreshold);
			constants.LocalContrast = glm::max(1.0f, m_Options.SMAALocalContrastAdaptationFactor);
			constants.Pad0 = 0.0f;
			constants.Pad1 = 0.0f;

			Renderer::BeginComputePass(m_CommandBuffer, m_SMAAEdgeComputePass);
			Renderer::DispatchCompute(m_CommandBuffer, m_SMAAEdgeComputePass, nullptr, m_SMAAWorkGroups, Buffer(&constants, sizeof(constants)));
			Renderer::EndComputePass(m_CommandBuffer, m_SMAAEdgeComputePass);
		}

		// Pass 2: blending weights followed by neighbourhood blending, merged into one
		// dispatch.
		{
			struct { glm::vec4 RTMetrics; glm::vec4 SubsampleIndices; } constants;
			constants.RTMetrics = rtMetrics;
			// Always zero: that is the SMAA 1x value. The reference only uses a non-zero
			// subsample index for the jittered T2x variant, which this engine does not
			// ship. It must still be written - the shader feeds it to SMAAArea as an
			// AreaTex subtexture offset, so leaving it uninitialised uploads stack
			// garbage and the lookup reads far outside the table.
			constants.SubsampleIndices = glm::vec4(0.0f);

			Renderer::BeginComputePass(m_CommandBuffer, m_SMAAWeightAndBlendComputePass);
			Renderer::DispatchCompute(m_CommandBuffer, m_SMAAWeightAndBlendComputePass, nullptr, m_SMAAWorkGroups, Buffer(&constants, sizeof(constants)));
			Renderer::EndComputePass(m_CommandBuffer, m_SMAAWeightAndBlendComputePass);
		}

		// Copy back over the image the rest of the engine treats as final, so nothing
		// downstream (DOF, debug views, the viewport) has to know SMAA ran.
		Renderer::CopyImage(m_CommandBuffer, m_SMAAOutputImage, input);

		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	bool SceneRenderer::CanCompositeDOFIntoFinalTarget()
	{
		if (!GetResolvedPostProcessSettings().DOFEnabled || !m_DOFPass || !m_CompositePass)
			return false;

		Ref<Image2D> dofImage = m_DOFPass->GetOutput(0);
		Ref<Image2D> compositeImage = m_CompositePass->GetOutput(0);
		if (!dofImage || !compositeImage)
			return false;

		return dofImage->GetSize() == compositeImage->GetSize();
	}

	void SceneRenderer::JumpFloodPass()
	{
		ScopedCPUProfile cpuProfile(*this, "JumpFlood");
		if (!m_Options.EnableJumpFlood || !m_JumpFloodInitPass || !m_JumpFloodInitMaterial || !m_JumpFloodPasses[0] || !m_JumpFloodPasses[1])
			return;

		BeginProfiledGPU("JumpFlood");
		Renderer::BeginRenderPass(m_CommandBuffer, m_JumpFloodInitPass);
		Renderer::SubmitFullscreenQuad(m_CommandBuffer, m_JumpFloodInitPass->GetPipeline(), m_JumpFloodInitMaterial);
		Renderer::EndRenderPass(m_CommandBuffer);

		int step = 4;
		uint32_t passIndex = 0;
		Ref<Image2D> input = m_JumpFloodInitPass->GetOutput(0);
		Ref<Image2D> output = input;

		Ref<Framebuffer> passFramebuffer = m_JumpFloodPasses[0]->GetTargetFramebuffer();
		const glm::vec2 texelSize = {
			passFramebuffer && passFramebuffer->GetWidth() > 0 ? 1.0f / (float)passFramebuffer->GetWidth() : 1.0f,
			passFramebuffer && passFramebuffer->GetHeight() > 0 ? 1.0f / (float)passFramebuffer->GetHeight() : 1.0f
		};

		Buffer vertexOverrides;
		vertexOverrides.Allocate(sizeof(glm::vec2) + sizeof(int));
		vertexOverrides.Write(glm::value_ptr(texelSize), sizeof(glm::vec2));

		while (step > 0)
		{
			Ref<RenderPass> jumpFloodPass = m_JumpFloodPasses[passIndex];
			if (!jumpFloodPass || !m_JumpFloodPassMaterials[passIndex])
				break;

			// The same pass is reused for steps 4 and 1. Bind its input in
			// queue order so the first draw cannot see the last step's input.
			Renderer::Submit([jumpFloodPass, input]() mutable
			{
				jumpFloodPass->SetInput("u_Texture", input);
			});
			vertexOverrides.Write(&step, sizeof(int), sizeof(glm::vec2));

			Renderer::BeginRenderPass(m_CommandBuffer, jumpFloodPass);
			Renderer::SubmitFullscreenQuadWithOverrides(m_CommandBuffer, jumpFloodPass->GetPipeline(), m_JumpFloodPassMaterials[passIndex], vertexOverrides, Buffer());
			Renderer::EndRenderPass(m_CommandBuffer);

			output = jumpFloodPass->GetOutput(0);
			input = output;
			passIndex = (passIndex + 1u) % 2u;
			step /= 2;
		}

		vertexOverrides.Release();

		if (m_JumpFloodCompositePass && output)
			m_JumpFloodCompositePass->SetInput("u_Texture", output);

		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	void SceneRenderer::JumpFloodCompositePass()
	{
		ScopedCPUProfile cpuProfile(*this, "JumpFloodComposite");
		if (!m_Options.EnableJumpFlood || !m_JumpFloodCompositePass || !m_JumpFloodCompositeMaterial)
			return;

		BeginProfiledGPU("JumpFloodComposite");
		Renderer::BeginRenderPass(m_CommandBuffer, m_JumpFloodCompositePass);
		Renderer::SubmitFullscreenQuad(m_CommandBuffer, m_JumpFloodCompositePass->GetPipeline(), m_JumpFloodCompositeMaterial);
		Renderer::EndRenderPass(m_CommandBuffer);
		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	void SceneRenderer::BloomCompute()
	{
		ScopedCPUProfile cpuProfile(*this, "BloomCompute");
		Ref<Image2D> sceneColor = GetSceneColorOutput();
		const PostProcessSettings postProcessSettings = GetResolvedPostProcessSettings();
		if (!postProcessSettings.BloomEnabled || !m_BloomFFTPass || !m_BloomFFTMaterial || !m_BloomFFTKernelMaterial || !sceneColor || !m_BloomTexture)
			return;

		const uint32_t inputWidth = glm::max(1u, sceneColor->GetWidth());
		const uint32_t inputHeight = glm::max(1u, sceneColor->GetHeight());
		const uint32_t outputWidth = glm::max(1u, m_BloomTexture->GetWidth());
		const uint32_t outputHeight = glm::max(1u, m_BloomTexture->GetHeight());

		// The source fills half the grid along its longer side; the other half is padding the
		// glare kernel spreads into, so the circular convolution never wraps.
		const float aspect = static_cast<float>(inputWidth) / static_cast<float>(inputHeight);
		const uint32_t regionWidth = aspect >= 1.0f ? BloomFFTSize / 2u : glm::max(1u, static_cast<uint32_t>(BloomFFTSize / 2u * aspect));
		const uint32_t regionHeight = aspect >= 1.0f ? glm::max(1u, static_cast<uint32_t>(BloomFFTSize / 2u / aspect)) : BloomFFTSize / 2u;

		struct BloomFFTPushConstants
		{
			glm::vec4 Region;
			glm::vec4 InputSize;
			glm::vec4 OutputSize;
			glm::vec4 Threshold;
			glm::vec4 KernelShape; // x streak lines, y streak length, z streak intensity, w halo intensity
			glm::vec4 KernelColor; // x chromatic spread, y streak rotation (radians)
			int32_t Mode = 0;
			int32_t Axis = 0;
			int32_t Inverse = 0;
			int32_t Unused = 0;
		} pushConstants;
		static_assert(sizeof(BloomFFTPushConstants) == 112, "BloomFFTPushConstants must match BloomFFT.glsl");

		const float knee = glm::max(postProcessSettings.BloomKnee, 0.0001f);
		pushConstants.Region = { (float)regionWidth, (float)regionHeight, 1.0f / (float)regionWidth, 1.0f / (float)regionHeight };
		pushConstants.InputSize = { (float)inputWidth, (float)inputHeight, 1.0f / (float)inputWidth, 1.0f / (float)inputHeight };
		pushConstants.OutputSize = { (float)outputWidth, (float)outputHeight, 1.0f / glm::max(1u, outputWidth), 1.0f / glm::max(1u, outputHeight) };
		pushConstants.Threshold = { postProcessSettings.BloomThreshold, postProcessSettings.BloomThreshold - knee, knee * 2.0f, 0.25f / knee };
		pushConstants.KernelShape = {
			(float)glm::min(m_BloomSettings.StreakCount, BloomSettings::MaxStreakCount),
			glm::max(m_BloomSettings.StreakLength, 0.0f),
			glm::max(m_BloomSettings.StreakIntensity, 0.0f),
			glm::max(m_BloomSettings.HaloIntensity, 0.0f) };
		pushConstants.KernelColor = { glm::clamp(m_BloomSettings.ChromaticSpread, 0.0f, 0.5f), glm::radians(m_BloomSettings.StreakRotation), 0.0f, 0.0f };
		// The kernel spectrum is rebuilt only when its settings change.
		const glm::vec4 kernelKey[2] = { pushConstants.KernelShape, pushConstants.KernelColor };
		if (m_BloomFFTKernelReady && (kernelKey[0] != m_BloomFFTKernelKey[0] || kernelKey[1] != m_BloomFFTKernelKey[1]))
			m_BloomFFTKernelReady = false;
		m_BloomFFTKernelKey[0] = kernelKey[0];
		m_BloomFFTKernelKey[1] = kernelKey[1];

		constexpr uint32_t ThreadsPerGroup = 256u;
		auto dispatch = [&](const Ref<Material>& material, int32_t mode, uint32_t groups, int32_t axis = 0, int32_t inverse = 0)
			{
				pushConstants.Mode = mode;
				pushConstants.Axis = axis;
				pushConstants.Inverse = inverse;
				Renderer::DispatchCompute(m_CommandBuffer, m_BloomFFTPass, material, { groups, 1, 1 }, Buffer(&pushConstants, sizeof(pushConstants)));
			};
		constexpr uint32_t gridGroups = BloomFFTSize * BloomFFTSize / ThreadsPerGroup;
		enum : int32_t { Bright = 0, Kernel = 1, FFT = 2, Multiply = 3, Resolve = 4 };

		BeginProfiledGPU("BloomCompute");
		Renderer::BeginComputePass(m_CommandBuffer, m_BloomFFTPass);

		if (!m_BloomFFTKernelReady)
		{
			dispatch(m_BloomFFTKernelMaterial, Kernel, gridGroups);
			dispatch(m_BloomFFTKernelMaterial, FFT, BloomFFTSize, 0, 0);
			dispatch(m_BloomFFTKernelMaterial, FFT, BloomFFTSize, 1, 0);
			m_BloomFFTKernelReady = true;
		}

		dispatch(m_BloomFFTMaterial, Bright, gridGroups);
		// Rows past the source region are all zero, so only the source rows need the forward row
		// pass, and only they are read back after the inverse one.
		dispatch(m_BloomFFTMaterial, FFT, regionHeight, 0, 0);
		dispatch(m_BloomFFTMaterial, FFT, BloomFFTSize, 1, 0);
		dispatch(m_BloomFFTMaterial, Multiply, gridGroups);
		dispatch(m_BloomFFTMaterial, FFT, BloomFFTSize, 1, 1);
		dispatch(m_BloomFFTMaterial, FFT, regionHeight, 0, 1);
		dispatch(m_BloomFFTMaterial, Resolve, (outputWidth * outputHeight + ThreadsPerGroup - 1u) / ThreadsPerGroup);

		Renderer::EndComputePass(m_CommandBuffer, m_BloomFFTPass);
		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	void SceneRenderer::PrepareVirtualTextureFeedback()
	{
		constexpr uint32_t bytes = TextureStreamingCache::FeedbackWords * sizeof(uint32_t);
		if (!m_VirtualTextureFeedback)
		{
			m_VirtualTextureFeedback = Ref<VirtualTextureFeedbackState>::Create();
			m_SBSVirtualTextureFeedback->Resize(bytes);
		}
		Renderer::Submit([cb = m_CommandBuffer, gpu = m_SBSVirtualTextureFeedback, state = m_VirtualTextureFeedback]() mutable {
			const uint32_t frame = Renderer::RT_GetCurrentFrameIndex();
			if (state->Readbacks.empty() && !state->AllocationFailed)
			{
				RHIBufferDesc spec;
				spec.Size = bytes;
				spec.Access = CPUAccess::Read;
				spec.DebugName = "Virtual Texture Feedback Readback";
				state->Readbacks.resize(gpu->GetBufferCount());
				state->FrameGenerations.resize(gpu->GetBufferCount());
				for (auto& readback : state->Readbacks)
				{
					readback = NRIBuffer::Create(spec);
					if (!readback)
						state->AllocationFailed = true;
				}
			}
			if (!state->AllocationFailed && state->FrameGenerations[frame])
			{
				// The frame slot's fence has retired before recording into this slot again.
				auto& readback = state->Readbacks[frame];
				if (const void* data = readback.Map(0, bytes))
				{
					std::lock_guard lock(state->Mutex);
					state->Words.resize(TextureStreamingCache::FeedbackWords);
					std::memcpy(state->Words.data(), data, bytes);
					state->Generation = state->FrameGenerations[frame];
					++state->Sequence;
					readback.Unmap();
				}
				state->FrameGenerations[frame] = 0;
			}
			static constexpr std::array<uint32_t, TextureStreamingCache::FeedbackWords> clear{};
			gpu->RT_Get()->RT_SetData(cb, clear.data(), bytes);
		});
	}

	void SceneRenderer::CopyVirtualTextureFeedback(uint64_t generation)
	{
		constexpr uint32_t bytes = TextureStreamingCache::FeedbackWords * sizeof(uint32_t);
		Renderer::Submit([cb = m_CommandBuffer, gpu = m_SBSVirtualTextureFeedback, state = m_VirtualTextureFeedback, generation]() mutable {
			if (state->AllocationFailed || state->Readbacks.empty())
				return;
			const uint32_t frame = Renderer::RT_GetCurrentFrameIndex();
			const Ref<StorageBuffer> feedback = gpu->RT_Get();
			cb->RT_RequireBufferState(feedback->GetBuffer().GetTracked(), ResourceState::CopySource);
			if (nri::CommandBuffer* commands = cb->RT_BeginNRITransfer())
			{
				RHIDevice::API().CmdCopyBuffer(*commands, *state->Readbacks[frame].Get(), 0, *feedback->GetRHIBuffer(), 0, bytes);
				cb->RT_EndNRISegment();
				state->FrameGenerations[frame] = generation;
			}
		});
	}

	// Transparent surfaces look their cloud shadow up per pixel, so their pass always needs cloud inputs:
	// the scene's, or an empty stand-in of a few hundred bytes when there is no cloud.
	void SceneRenderer::BindTransparentCloudShadows(const CloudRenderer* clouds)
	{
		if (!m_GeometryPassTransparent)
			return;
		if (!m_NoCloudBuffer)
		{
			StorageBufferSpecification bufferSpec;
			bufferSpec.DebugName = "NoClouds";
			// Written before the frame's command buffer is open, so through the CPU mapping.
			bufferSpec.GPUOnly = false;
			m_NoCloudBuffer = StorageBufferSet::Create(bufferSpec, sizeof(GPUCloudLayers));
			ImageSpecification imageSpec;
			imageSpec.DebugName = "NoCloudVolume";
			imageSpec.Dimension = TextureDimension::Texture3D;
			imageSpec.Format = ImageFormat::RED32F;
			imageSpec.Usage = ImageUsage::Storage;
			imageSpec.Width = imageSpec.Height = imageSpec.Depth = 1;
			m_NoCloudVolume = Image2D::Create(imageSpec);
			m_NoCloudVolume->Invalidate();
		}
		if (!clouds)
		{
			// Zero clouds and zero layers. Every frame: each frame in flight has its own copy.
			Renderer::Submit([cb = m_CommandBuffer, buffer = m_NoCloudBuffer]() mutable
			{
				const GPUCloudLayers none{}; // both counts are zero
				buffer->RT_Get()->RT_SetData(cb, &none, static_cast<uint32_t>(sizeof(none)));
			});
		}
		const Ref<Image2D> volume = clouds && clouds->GetLightVolume() ? clouds->GetLightVolume() : m_NoCloudVolume;
		m_GeometryPassTransparent->SetInput("CloudData", clouds ? clouds->GetCloudBuffer() : m_NoCloudBuffer);
		m_GeometryPassTransparent->SetInput("CloudLayerData", clouds ? clouds->GetLayerBuffer() : m_NoCloudBuffer);
		m_GeometryPassTransparent->SetInput("u_CloudLightVolume", volume);
		m_GeometryPassTransparent->SetInput("u_CloudNoise", clouds ? clouds->GetNoiseVolume() : m_NoCloudVolume);
		m_GeometryPassTransparent->SetInput("r_RepeatSampler", Renderer::GetRepeatSampler());
	}

	void SceneRenderer::UpdateClouds()
	{
		m_CloudsDrawn = false;
		m_CloudSkyReady = false;
		// Placeholders until CloudSkyMapPass and CloudShadowsPass bind this frame's images. Both sides are submitted:
		// the render thread reads pass inputs while the main thread records the next frame, so a placeholder set
		// directly here can be what an in-flight frame binds (sunlight flickering under clouds).
		Renderer::Submit([deferred = m_DeferredLightingPass, transparent = m_GeometryPassTransparent, ssr = m_SSRPass]() mutable
		{
			if (deferred)
			{
				deferred->SetInput("u_CloudSkyMap", Renderer::GetBlackTexture());
				deferred->SetInput("u_CloudShadowMask", Renderer::GetWhiteTexture());
			}
			if (transparent)
				transparent->SetInput("u_CloudSkyMap", Renderer::GetBlackTexture());
			if (ssr)
				ssr->SetInput("u_CloudSkyMap", Renderer::GetBlackTexture());
		});
		if (!HasClouds())
		{
			BindTransparentCloudShadows(nullptr);
			// The last cloud went away: release its buffers, volumes, targets and pipelines.
			m_CloudHistoryFrames = 0;
			m_CloudRenderer = nullptr;
			m_CloudMarchPass = nullptr;
			m_CloudCompositePass = nullptr;
			m_CloudColorImage = nullptr;
			m_CloudDistanceImage = nullptr;
			m_CloudCompositeImage = nullptr;
			m_CloudReconstructPass = nullptr;
			m_CloudRayImage = nullptr;
			m_CloudRayDistanceImage = nullptr;
			m_CloudHistoryImage = nullptr;
			m_CloudShadowPass = nullptr;
			m_CloudDenoisePass = nullptr;
			m_CloudShadowImage = nullptr;
			m_CloudDenoisedImage = nullptr;
			m_CloudSkyPass = nullptr;
			m_CloudSkyImage = nullptr;
			m_CloudSkyDistance = nullptr;
			return;
		}
		if (!m_CloudRenderer)
			m_CloudRenderer = Ref<CloudRenderer>::Create();
		const glm::vec3 cameraPosition = glm::vec3(glm::inverse(m_SceneData.SceneCamera.ViewMatrix)[3]);
		const bool frozen = m_Options.EnablePathTracer && RHIDevice::SupportsRayQuery() && !m_Options.Clouds.PathTraceWind;
		m_CloudRenderer->Update(m_CommandBuffer, m_Clouds, m_CloudLayer, frozen ? 0.0f : m_RendererDataUB.Time,
			m_SceneData.SceneLightEnvironment.DirectionalLights[0].Direction, m_Options.Clouds.LightVolumeSize,
			{ cameraPosition.x, cameraPosition.z, std::max(m_Options.Clouds.DrawDistance, 1000.0f), std::max(m_Options.Clouds.DetailDistance, 100.0f) },
			m_Options.Clouds.Raw);
		BindTransparentCloudShadows(m_CloudRenderer->IsValid() ? m_CloudRenderer.Raw() : nullptr);
	}

	bool SceneRenderer::CloudPassActive() const
	{
		// The path tracer draws its own clouds; orthographic cameras are not supported.
		return GetClouds() && GetClouds()->IsValid() && !PathTracerCoversRaster()
			&& m_CameraUB.IsOrthographic == 0;
	}

	void SceneRenderer::CloudShadowsPass()
	{
		ScopedCPUProfile cpuProfile(*this, "CloudShadows");
		const Ref<Image2D> depth = m_PreDepthPass->GetDepthOutput();
		if (!depth)
			return;
		const uint32_t width = depth->GetWidth();
		const uint32_t height = depth->GetHeight();
		if (!m_CloudShadowImage)
		{
			ImageSpecification spec;
			spec.DebugName = "CloudShadow";
			spec.Format = ImageFormat::RG8;
			spec.Usage = ImageUsage::Storage;
			spec.Width = width;
			spec.Height = height;
			m_CloudShadowImage = Image2D::Create(spec);
			m_CloudShadowImage->Invalidate();
		}
		else if (m_CloudShadowImage->GetWidth() != width || m_CloudShadowImage->GetHeight() != height)
			m_CloudShadowImage->Resize(width, height);

		if (!m_CloudShadowPass)
		{
			auto library = Renderer::GetShaderLibrary();
			if (!library->GetShaders().contains("CloudShadow"))
				return;
			ComputePassSpecification spec;
			spec.DebugName = "CloudShadow";
			spec.Pipeline = PipelineCompute::Create(library->Get("CloudShadow"));
			auto pass = ComputePass::Create(spec);
			pass->SetInput("Camera", m_UBSCamera);
			pass->SetInput("SceneData", m_UBSScene);
			m_CloudRenderer->Bind(pass);
			pass->SetInput("u_CloudLightVolume", m_CloudRenderer->GetLightVolume());
			pass->SetInput("u_CloudSceneDepth", depth);
			pass->SetInput("o_CloudShadow", m_CloudShadowImage);
			pass->SetInput("CloudLayerData", m_CloudRenderer->GetLayerBuffer());
			if (!pass->Validate())
			{
				LUX_CORE_ERROR_TAG("Renderer", "Cloud shadow shader inputs do not match the compute pass");
				return;
			}
			pass->Bake();
			m_CloudShadowPass = pass;
		}
		else
		{
			m_CloudShadowPass->SetInput("u_CloudLightVolume", m_CloudRenderer->GetLightVolume());
			m_CloudShadowPass->SetInput("u_CloudSceneDepth", depth);
		}
		// Until the pipeline has compiled the mask holds nothing, so deferred lighting keeps the white one.
		if (m_CloudShadowPass->GetPipeline()->IsNRIPipelinePending())
			return;
		GetOrCreatePassProfile("CloudShadows").GPUActive = true;
		Renderer::Submit([cb = m_CommandBuffer, pass = m_CloudShadowPass, width, height,
			deferred = m_DeferredLightingPass, mask = m_CloudShadowImage]() mutable
		{
			deferred->SetInput("u_CloudShadowMask", mask); // on the render thread, after UpdateClouds' placeholder
			Renderer::RT_BeginGPUPerfMarker(cb, "CloudShadows");
			pass->Prepare();
			Renderer::RT_DispatchCompute(*cb, *pass, glm::uvec3((width + 7u) / 8u, (height + 7u) / 8u, 1u), Buffer());
			Renderer::RT_EndGPUPerfMarker(cb);
		});
	}

	void SceneRenderer::CloudSkyMapPass()
	{
		ScopedCPUProfile cpuProfile(*this, "CloudSkyMap");
		const Ref<Image2D> depth = m_PreDepthPass->GetDepthOutput();
		auto library = Renderer::GetShaderLibrary();
		if (!depth || !library->GetShaders().contains("VolumetricClouds"))
			return;
		constexpr uint32_t width = 1024, height = 512;
		// Clouds drift slowly: each frame marches one band of rows, so the whole map is renewed every few frames.
		constexpr uint32_t refreshFrames = 8, bandRows = height / refreshFrames;
		if (!m_CloudSkyImage)
		{
			ImageSpecification spec;
			spec.DebugName = "CloudSkyMap";
			spec.Format = ImageFormat::RGBA16F;
			spec.Usage = ImageUsage::Storage;
			spec.Width = width;
			spec.Height = height;
			m_CloudSkyImage = Image2D::Create(spec);
			m_CloudSkyImage->Invalidate();
			spec.DebugName = "CloudSkyDistance";
			spec.Format = ImageFormat::RED32F;
			spec.Width = spec.Height = 1;
			m_CloudSkyDistance = Image2D::Create(spec);
			m_CloudSkyDistance->Invalidate();
			m_CloudSkyAge = 0;
		}
		if (!m_CloudSkyPass)
		{
			ComputePassSpecification spec;
			spec.DebugName = "CloudSkyMap";
			spec.Pipeline = PipelineCompute::Create(library->Get("VolumetricClouds"));
			auto pass = ComputePass::Create(spec);
			pass->SetInput("Camera", m_UBSCamera);
			m_CloudRenderer->Bind(pass);
			pass->SetInput("u_CloudSceneDepth", depth);
			pass->SetInput("o_CloudColor", m_CloudSkyImage);
			pass->SetInput("o_CloudDistance", m_CloudSkyDistance);
			pass->SetInput("SceneData", m_UBSScene);
			pass->SetInput("u_EnvIrradianceTex", GetEnvironmentIrradianceMap(m_FrameEnvironment.Environment));
			pass->SetInput("u_CloudLightVolume", m_CloudRenderer->GetLightVolume());
			pass->SetInput("u_CloudLightCache", m_CloudRenderer->GetLightCache());
			pass->SetInput("CloudLayerData", m_CloudRenderer->GetLayerBuffer());
			pass->SetInput("u_EnvRadianceTex", GetEnvironmentRadianceMap(m_FrameEnvironment.Environment));
			if (!pass->Validate())
			{
				LUX_CORE_ERROR_TAG("Renderer", "Cloud sky map inputs do not match the march shader");
				return;
			}
			pass->Bake();
			m_CloudSkyPass = pass;
		}
		else
		{
			m_CloudSkyPass->SetInput("u_CloudSceneDepth", depth);
			m_CloudSkyPass->SetInput("u_EnvIrradianceTex", GetEnvironmentIrradianceMap(m_FrameEnvironment.Environment));
			m_CloudSkyPass->SetInput("u_CloudLightVolume", m_CloudRenderer->GetLightVolume());
			m_CloudSkyPass->SetInput("u_CloudLightCache", m_CloudRenderer->GetLightCache());
			m_CloudSkyPass->SetInput("u_EnvRadianceTex", GetEnvironmentRadianceMap(m_FrameEnvironment.Environment));
		}
		if (m_CloudSkyPass->GetPipeline()->IsNRIPipelinePending())
			return;

		m_CloudSkyReady = true;
		Renderer::Submit([deferred = m_DeferredLightingPass, transparent = m_GeometryPassTransparent, ssr = m_SSRPass, sky = m_CloudSkyImage]() mutable
		{
			deferred->SetInput("u_CloudSkyMap", sky);
			if (transparent)
				transparent->SetInput("u_CloudSkyMap", sky);
			if (ssr)
				ssr->SetInput("u_CloudSkyMap", sky);
		});
		// The first frame fills the whole map.
		const uint32_t firstRow = m_CloudSkyAge == 0u ? 0u : (m_CloudSkyAge % refreshFrames) * bandRows;
		const uint32_t rows = m_CloudSkyAge == 0u ? height : bandRows;
		m_CloudSkyAge++;

		const CloudRenderSettings& settings = m_Options.Clouds;
		const struct
		{
			glm::vec4 Steps;
			glm::uvec4 View;
			glm::vec4 Debug;
			glm::vec4 Octaves;
		} march = {
			{ std::max(settings.MinStep, 0.1f), std::max(settings.MaxStep, settings.MinStep), std::max(settings.FarStepScale, 0.0f), static_cast<float>(settings.MaxSteps) },
			{ 0u, 1u, 0u, 1u + firstRow }, // w: sky map
			{ 0.0f, settings.SkyLightShading ? 1.0f : 0.0f, m_CloudRenderer->HasLightCache() ? 1.0f : 0.0f, 0.0f },
			{ static_cast<float>(std::clamp(settings.Octaves, 1u, 4u)), std::clamp(settings.OctaveContribution, 0.0f, 1.0f),
				std::clamp(settings.OctaveExtinction, 0.0f, 1.0f), std::clamp(settings.OctaveAnisotropy, 0.0f, 1.0f) }
		};
		GetOrCreatePassProfile("CloudSkyMap").GPUActive = true;
		Renderer::Submit([cb = m_CommandBuffer, pass = m_CloudSkyPass, march, rows]() mutable
		{
			Renderer::RT_BeginGPUPerfMarker(cb, "CloudSkyMap");
			pass->Prepare();
			Renderer::RT_DispatchCompute(*cb, *pass, glm::uvec3((width + 7u) / 8u, (rows + 7u) / 8u, 1u), Buffer(&march, sizeof(march)));
			Renderer::RT_EndGPUPerfMarker(cb);
		});
	}

	void SceneRenderer::CloudsPass()
	{
		ScopedCPUProfile cpuProfile(*this, "VolumetricClouds");
		const Ref<Image2D> sceneColour = GetSceneColorOutput();
		const Ref<Image2D> depth = m_PreDepthPass->GetDepthOutput();
		if (!sceneColour || !depth)
			return;
		// A third per axis: sharper than a quarter, and the light cache pays for the extra pixels. Rebuilding over
		// 4 frames shows half resolution and traces a quarter of it each frame (CloudReconstruct.glsl).
		const bool rebuild = m_Options.Clouds.Reconstruction && m_Options.Clouds.DebugView == CloudDebugView::Off;
		const uint32_t downscale = rebuild ? 2u : 3u;
		const uint32_t width = sceneColour->GetWidth();
		const uint32_t height = sceneColour->GetHeight();
		const uint32_t lowWidth = (width + downscale - 1u) / downscale;
		const uint32_t lowHeight = (height + downscale - 1u) / downscale;

		const auto ensureImage = [](Ref<Image2D>& image, const char* name, ImageFormat format, uint32_t w, uint32_t h)
		{
			if (!image)
			{
				ImageSpecification spec;
				spec.DebugName = name;
				spec.Format = format;
				spec.Usage = ImageUsage::Storage;
				spec.Width = w;
				spec.Height = h;
				image = Image2D::Create(spec);
				image->Invalidate();
			}
			else if (image->GetWidth() != w || image->GetHeight() != h)
				image->Resize(w, h);
		};
		ensureImage(m_CloudColorImage, "CloudColor", ImageFormat::RGBA16F, lowWidth, lowHeight);
		ensureImage(m_CloudDistanceImage, "CloudDistance", ImageFormat::RED32F, lowWidth, lowHeight);
		ensureImage(m_CloudDenoisedImage, "CloudDenoised", ImageFormat::RGBA16F, lowWidth, lowHeight);
		ensureImage(m_CloudCompositeImage, "CloudComposite", ImageFormat::RGBA16F, width, height);
		const uint32_t rayWidth = rebuild ? (lowWidth + 1u) / 2u : lowWidth;
		const uint32_t rayHeight = rebuild ? (lowHeight + 1u) / 2u : lowHeight;
		if (rebuild)
		{
			const bool resized = !m_CloudHistoryImage || m_CloudHistoryImage->GetWidth() != lowWidth || m_CloudHistoryImage->GetHeight() != lowHeight;
			ensureImage(m_CloudRayImage, "CloudRays", ImageFormat::RGBA16F, rayWidth, rayHeight);
			ensureImage(m_CloudRayDistanceImage, "CloudRayDistance", ImageFormat::RED32F, rayWidth, rayHeight);
			ensureImage(m_CloudHistoryImage, "CloudHistory", ImageFormat::RGBA16F, lowWidth, lowHeight);
			if (resized)
				m_CloudHistoryFrames = 0;
		}
		else
			m_CloudHistoryFrames = 0;

		if (!m_CloudMarchPass)
		{
			auto library = Renderer::GetShaderLibrary();
			if (!library->GetShaders().contains("VolumetricClouds") || !library->GetShaders().contains("CloudDenoise") || !library->GetShaders().contains("VolumetricCloudComposite"))
				return;
			ComputePassSpecification spec;
			spec.DebugName = "VolumetricClouds";
			spec.Pipeline = PipelineCompute::Create(library->Get("VolumetricClouds"));
			auto march = ComputePass::Create(spec);
			march->SetInput("Camera", m_UBSCamera);
			m_CloudRenderer->Bind(march);
			march->SetInput("u_CloudSceneDepth", depth);
			march->SetInput("o_CloudColor", m_CloudColorImage);
			march->SetInput("o_CloudDistance", m_CloudDistanceImage);
			march->SetInput("SceneData", m_UBSScene);
			march->SetInput("u_EnvIrradianceTex", GetEnvironmentIrradianceMap(m_FrameEnvironment.Environment));
			march->SetInput("u_CloudLightVolume", m_CloudRenderer->GetLightVolume());
			march->SetInput("u_CloudLightCache", m_CloudRenderer->GetLightCache());
			march->SetInput("CloudLayerData", m_CloudRenderer->GetLayerBuffer());
			march->SetInput("u_EnvRadianceTex", GetEnvironmentRadianceMap(m_FrameEnvironment.Environment));
			spec.DebugName = "CloudDenoise";
			spec.Pipeline = PipelineCompute::Create(library->Get("CloudDenoise"));
			auto denoise = ComputePass::Create(spec);
			denoise->SetInput("Camera", m_UBSCamera);
			denoise->SetInput("u_CloudSceneDepth", depth);
			denoise->SetInput("u_CloudColor", m_CloudColorImage);
			denoise->SetInput("u_CloudDistance", m_CloudDistanceImage);
			denoise->SetInput("o_CloudDenoised", m_CloudDenoisedImage);
			spec.DebugName = "VolumetricCloudComposite";
			spec.Pipeline = PipelineCompute::Create(library->Get("VolumetricCloudComposite"));
			auto composite = ComputePass::Create(spec);
			composite->SetInput("Camera", m_UBSCamera);
			composite->SetInput("u_CloudSceneDepth", depth);
			composite->SetInput("u_CloudColor", m_CloudDenoisedImage);
			composite->SetInput("u_CloudSceneColor", sceneColour);
			composite->SetInput("o_CloudComposite", m_CloudCompositeImage);
			composite->SetInput("SceneData", m_UBSScene);
			composite->SetInput("u_EnvRadianceTex", GetEnvironmentRadianceMap(m_FrameEnvironment.Environment));
			composite->SetInput("r_LinearSampler", Renderer::GetClampSampler());
			if (!march->Validate() || !denoise->Validate() || !composite->Validate())
			{
				LUX_CORE_ERROR_TAG("Renderer", "Cloud shader inputs do not match their compute passes");
				return;
			}
			march->Bake();
			denoise->Bake();
			composite->Bake();
			m_CloudDenoisePass = denoise;
			m_CloudMarchPass = march;
			m_CloudCompositePass = composite;
		}
		else
		{
			m_CloudMarchPass->SetInput("u_CloudSceneDepth", depth);
			m_CloudMarchPass->SetInput("u_EnvIrradianceTex", GetEnvironmentIrradianceMap(m_FrameEnvironment.Environment));
			m_CloudMarchPass->SetInput("u_CloudLightVolume", m_CloudRenderer->GetLightVolume());
			m_CloudMarchPass->SetInput("u_CloudLightCache", m_CloudRenderer->GetLightCache());
			m_CloudMarchPass->SetInput("u_EnvRadianceTex", GetEnvironmentRadianceMap(m_FrameEnvironment.Environment));
			m_CloudDenoisePass->SetInput("u_CloudSceneDepth", depth);
			m_CloudCompositePass->SetInput("u_CloudSceneDepth", depth);
			m_CloudCompositePass->SetInput("u_EnvRadianceTex", GetEnvironmentRadianceMap(m_FrameEnvironment.Environment));
			m_CloudCompositePass->SetInput("u_CloudSceneColor", sceneColour);
		}
		m_CloudMarchPass->SetInput("o_CloudColor", rebuild ? m_CloudRayImage : m_CloudColorImage);
		m_CloudMarchPass->SetInput("o_CloudDistance", rebuild ? m_CloudRayDistanceImage : m_CloudDistanceImage);
		if (rebuild)
		{
			if (!m_CloudReconstructPass)
			{
				auto library = Renderer::GetShaderLibrary();
				if (!library->GetShaders().contains("CloudReconstruct"))
					return;
				ComputePassSpecification spec;
				spec.DebugName = "CloudReconstruct";
				spec.Pipeline = PipelineCompute::Create(library->Get("CloudReconstruct"));
				auto pass = ComputePass::Create(spec);
				pass->SetInput("Camera", m_UBSCamera);
				pass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
				pass->SetInput("u_CloudSceneDepth", depth);
				pass->SetInput("u_CloudFresh", m_CloudRayImage);
				pass->SetInput("u_CloudFreshDistance", m_CloudRayDistanceImage);
				pass->SetInput("u_CloudHistory", m_CloudHistoryImage);
				pass->SetInput("o_CloudColor", m_CloudColorImage);
				pass->SetInput("o_CloudDistance", m_CloudDistanceImage);
				if (!pass->Validate())
				{
					LUX_CORE_ERROR_TAG("Renderer", "CloudReconstruct inputs do not match the compute pass");
					return;
				}
				pass->Bake();
				m_CloudReconstructPass = pass;
			}
			else
				m_CloudReconstructPass->SetInput("u_CloudSceneDepth", depth);
		}

		const CloudRenderSettings& settings = m_Options.Clouds;
		// The corner of each 2x2 tile traced this frame: opposite corners first, so two frames already cover well.
		constexpr uint32_t corners[4] = { 0u, 3u, 1u, 2u };
		const uint32_t corner = corners[m_CloudHistoryFrames % 4u];
		const glm::uvec4 phase(corner & 1u, corner >> 1u, m_CloudHistoryFrames > 0u ? 1u : 0u, 0u);
		if (rebuild)
			m_CloudHistoryFrames++;
		const struct
		{
			glm::vec4 Steps;
			glm::uvec4 View;
			glm::vec4 Debug;
			glm::vec4 Octaves;
		} march = {
			{ std::max(settings.MinStep, 0.1f), std::max(settings.MaxStep, settings.MinStep), std::max(settings.FarStepScale, 0.0f), static_cast<float>(settings.MaxSteps) },
			// z: aerial perspective on opaque surfaces, only with environment clouds.
			{ static_cast<uint32_t>(settings.DebugView), downscale, m_CloudLayer.Enabled && settings.DebugView == CloudDebugView::Off && !VolumetricFogActive() ? 1u : 0u, 0u },
			{ settings.DebugSlice, settings.SkyLightShading ? 1.0f : 0.0f, m_CloudRenderer->HasLightCache() ? 1.0f : 0.0f, rebuild ? 1.0f + corner : 0.0f },
			{ static_cast<float>(std::clamp(settings.Octaves, 1u, 4u)), std::clamp(settings.OctaveContribution, 0.0f, 1.0f),
				std::clamp(settings.OctaveExtinction, 0.0f, 1.0f), std::clamp(settings.OctaveAnisotropy, 0.0f, 1.0f) }
		};
		// Debug views show the march as it is.
		const glm::vec4 denoise(settings.DebugView == CloudDebugView::Off ? settings.DenoiseStrength : 0.0f, static_cast<float>(downscale), 0.0f, 0.0f);
		GetOrCreatePassProfile("VolumetricClouds").GPUActive = true;
		for (const char* stage : { "CloudMarch", "CloudDenoise", "CloudComposite" })
			GetOrCreatePassProfile(stage).GPUActive = true;
		if (rebuild)
			GetOrCreatePassProfile("CloudReconstruct").GPUActive = true;
		m_CloudsDrawn = settings.DebugView == CloudDebugView::Off;
		Renderer::Submit([cb = m_CommandBuffer, marchPass = m_CloudMarchPass, compositePass = m_CloudCompositePass,
			result = m_CloudCompositeImage, sceneColour, march, denoisePass = m_CloudDenoisePass, denoise, width, height, lowWidth, lowHeight,
			rayWidth, rayHeight, phase, reconstructPass = rebuild ? m_CloudReconstructPass : nullptr, color = m_CloudColorImage, history = m_CloudHistoryImage]() mutable
		{
			Renderer::RT_BeginGPUPerfMarker(cb, "VolumetricClouds");
			Renderer::RT_BeginGPUPerfMarker(cb, "CloudMarch");
			marchPass->Prepare();
			Renderer::RT_DispatchCompute(*cb, *marchPass, glm::uvec3((rayWidth + 7u) / 8u, (rayHeight + 7u) / 8u, 1u), Buffer(&march, sizeof(march)));
			Renderer::RT_EndGPUPerfMarker(cb);
			if (reconstructPass)
			{
				Renderer::RT_BeginGPUPerfMarker(cb, "CloudReconstruct");
				reconstructPass->Prepare();
				Renderer::RT_DispatchCompute(*cb, *reconstructPass, glm::uvec3((lowWidth + 7u) / 8u, (lowHeight + 7u) / 8u, 1u), Buffer(&phase, sizeof(phase)));
				Renderer::RT_EndGPUPerfMarker(cb);
				Renderer::RT_CopyImage(cb, color, history);
			}
			Renderer::RT_BeginGPUPerfMarker(cb, "CloudDenoise");
			denoisePass->Prepare();
			Renderer::RT_DispatchCompute(*cb, *denoisePass, glm::uvec3((lowWidth + 7u) / 8u, (lowHeight + 7u) / 8u, 1u), Buffer(&denoise, sizeof(denoise)));
			Renderer::RT_EndGPUPerfMarker(cb);
			Renderer::RT_BeginGPUPerfMarker(cb, "CloudComposite");
			compositePass->Prepare();
			Renderer::RT_DispatchCompute(*cb, *compositePass, glm::uvec3((width + 7u) / 8u, (height + 7u) / 8u, 1u), Buffer(&march.View, sizeof(march.View)));
			Renderer::RT_EndGPUPerfMarker(cb);
			Renderer::RT_EndGPUPerfMarker(cb);
			Renderer::RT_CopyImage(cb, result, sceneColour);
		});
	}

	void SceneRenderer::HeightFogPass()
	{
		ScopedCPUProfile cpuProfile(*this, "HeightFog");
		const Ref<Image2D> sceneColour = GetSceneColorOutput();
		const Ref<Image2D> depth = m_PreDepthPass->GetDepthOutput();
		if (!sceneColour || !depth || m_HeightFogUnavailable || m_CameraUnderwater)
			return;
		const uint32_t width = sceneColour->GetWidth();
		const uint32_t height = sceneColour->GetHeight();
		if (!m_HeightFogPass)
		{
			auto library = Renderer::GetShaderLibrary();
			if (!library->GetShaders().contains("HeightFog"))
			{
				LUX_CORE_ERROR_TAG("Renderer", "Height fog is unavailable because its shader is missing");
				m_HeightFogUnavailable = true;
				return;
			}
			ImageSpecification imageSpec;
			imageSpec.Format = ImageFormat::RGBA16F;
			imageSpec.Usage = ImageUsage::Storage;
			imageSpec.Width = width;
			imageSpec.Height = height;
			imageSpec.DebugName = "HeightFogResult";
			auto result = Image2D::Create(imageSpec);
			result->Invalidate();
			ComputePassSpecification passSpec;
			passSpec.DebugName = "HeightFog";
			passSpec.Pipeline = PipelineCompute::Create(library->Get("HeightFog"));
			auto pass = ComputePass::Create(passSpec);
			pass->SetInput("Camera", m_UBSCamera);
			pass->SetInput("u_HeightFogScene", sceneColour);
			pass->SetInput("u_HeightFogDepth", depth);
			pass->SetInput("o_HeightFogScene", result);
			pass->SetInput("u_HeightFogClouds", Renderer::GetWhiteTexture());
			pass->SetInput("u_HeightFogCloudDistance", Renderer::GetWhiteTexture());
			if (!pass->Validate())
			{
				LUX_CORE_ERROR_TAG("Renderer", "Height fog shader inputs do not match the compute pass");
				m_HeightFogUnavailable = true;
				return;
			}
			pass->Bake();
			m_HeightFogPass = pass;
			m_HeightFogResult = result;
		}
		else
		{
			if (m_HeightFogResult->GetWidth() != width || m_HeightFogResult->GetHeight() != height)
				m_HeightFogResult->Resize(width, height);
			m_HeightFogPass->SetInput("u_HeightFogScene", sceneColour);
			m_HeightFogPass->SetInput("u_HeightFogDepth", depth);
		}
		if (m_CloudsDrawn)
		{
			m_HeightFogPass->SetInput("u_HeightFogClouds", m_CloudDenoisedImage);
			m_HeightFogPass->SetInput("u_HeightFogCloudDistance", m_CloudDistanceImage);
		}
		else
		{
			m_HeightFogPass->SetInput("u_HeightFogClouds", Renderer::GetWhiteTexture());
			m_HeightFogPass->SetInput("u_HeightFogCloudDistance", Renderer::GetWhiteTexture());
		}
		const auto fog = GetResolvedPostProcessSettings().HeightFog;
		const glm::vec4 push[2] = {
			{ fog.Density, fog.ReferenceHeight, std::max(fog.HeightFalloff, 0.0f), fog.MaxDistance },
			{ glm::max(fog.Colour, glm::vec3(0.0f)), std::max(fog.StartDistance, 0.0f) }
		};
		GetOrCreatePassProfile("HeightFog").GPUActive = true;
		Renderer::Submit([cb = m_CommandBuffer, pass = m_HeightFogPass, result = m_HeightFogResult, sceneColour,
			width, height, medium = push[0], colourStart = push[1]]() mutable
		{
			const glm::vec4 settings[] = { medium, colourStart };
			Renderer::RT_BeginGPUPerfMarker(cb, "HeightFog");
			pass->Prepare();
			Renderer::RT_DispatchCompute(*cb, *pass, glm::uvec3((width + 7u) / 8u, (height + 7u) / 8u, 1u), Buffer(settings, sizeof(settings)));
			Renderer::RT_EndGPUPerfMarker(cb);
			Renderer::RT_CopyImage(cb, result, sceneColour);
		});
	}

	void SceneRenderer::AutoExposurePass()
	{
		ScopedCPUProfile cpuProfile(*this, "AutoExposurePass");
		if (!m_LuminanceHistogramPass || !m_LuminanceAveragePass)
			return;

		Ref<Image2D> sceneColor = GetSceneColorOutput();
		if (!sceneColor)
			return;

		const PostProcessSettings settings = GetResolvedPostProcessSettings();
		if (settings.ExposureControl != ExposureMode::Automatic)
			return;

		const uint32_t width = glm::max(1u, sceneColor->GetWidth());
		const uint32_t height = glm::max(1u, sceneColor->GetHeight());
		const float minLog = s_AutoExposureMinLogLuminance;
		const float maxLog = s_AutoExposureMaxLogLuminance;
		const float logRange = maxLog - minLog;

		BeginProfiledGPU("AutoExposurePass");

		// 1) Build the log-luminance histogram of the HDR scene color.
		struct HistogramPushConstants
		{
			float MinLogLuminance;
			float InverseLogLuminanceRange;
			uint32_t InputWidth;
			uint32_t InputHeight;
		} histogramPush;
		histogramPush.MinLogLuminance = minLog;
		histogramPush.InverseLogLuminanceRange = logRange > 0.0f ? 1.0f / logRange : 0.0f;
		histogramPush.InputWidth = width;
		histogramPush.InputHeight = height;

		const glm::uvec3 histogramGroups = { AlignUp(width, 16u) / 16u, AlignUp(height, 16u) / 16u, 1u };
		Renderer::BeginComputePass(m_CommandBuffer, m_LuminanceHistogramPass);
		Renderer::DispatchCompute(m_CommandBuffer, m_LuminanceHistogramPass, nullptr, histogramGroups, Buffer(&histogramPush, sizeof(histogramPush)));
		m_LuminanceHistogramPass->GetPipeline()->BufferMemoryBarrier(m_CommandBuffer, m_SBSLuminanceHistogram, ResourceAccessFlags::ShaderWrite, ResourceAccessFlags::ShaderRead);
		Renderer::EndComputePass(m_CommandBuffer, m_LuminanceHistogramPass);

		// 2) Reduce to an average luminance, temporally adapt, write the exposure
		//    multiplier, and clear the histogram for the next frame.
		struct AveragePushConstants
		{
			float MinLogLuminance;
			float LogLuminanceRange;
			float TimeDelta;
			float SpeedUp;
			float SpeedDown;
			float MinEV100;
			float MaxEV100;
			uint32_t PixelCount;
		} averagePush;
		averagePush.MinLogLuminance = minLog;
		averagePush.LogLuminanceRange = logRange;
		averagePush.TimeDelta = Application::Get().GetFrametime().GetSeconds();
		averagePush.SpeedUp = glm::max(settings.AutoAdaptationSpeedUp, 0.0f);
		averagePush.SpeedDown = glm::max(settings.AutoAdaptationSpeedDown, 0.0f);
		averagePush.MinEV100 = settings.AutoMinEV100;
		averagePush.MaxEV100 = glm::max(settings.AutoMaxEV100, settings.AutoMinEV100);
		averagePush.PixelCount = width * height;

		Renderer::BeginComputePass(m_CommandBuffer, m_LuminanceAveragePass);
		Renderer::DispatchCompute(m_CommandBuffer, m_LuminanceAveragePass, nullptr, { 1u, 1u, 1u }, Buffer(&averagePush, sizeof(averagePush)));
		m_LuminanceAveragePass->GetPipeline()->BufferMemoryBarrier(m_CommandBuffer, m_SBSExposureState, ResourceAccessFlags::ShaderWrite, ResourceAccessFlags::ShaderRead);
		m_LuminanceAveragePass->GetPipeline()->BufferMemoryBarrier(m_CommandBuffer, m_SBSLuminanceHistogram, ResourceAccessFlags::ShaderWrite, ResourceAccessFlags::ShaderRead);
		Renderer::EndComputePass(m_CommandBuffer, m_LuminanceAveragePass);

		m_AutoExposureValid = true;
		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	float SceneRenderer::ComputeFinalExposure(const PostProcessSettings& settings) const
	{
		switch (settings.ExposureControl)
		{
			case ExposureMode::ManualEV:
				return Exposure::ExposureFromEV100(settings.ExposureEV100 - settings.ExposureCompensation);
			case ExposureMode::Camera:
				return Exposure::ExposureFromCamera(settings.Aperture, settings.ShutterSpeed, settings.ISO, settings.ExposureCompensation);
			case ExposureMode::Automatic:
				// Driven by the histogram auto-exposure passes; falls back to the manual
				// multiplier until the first auto-exposure result is available.
				return m_AutoExposureValid ? m_AutoExposure : settings.Exposure;
			case ExposureMode::Manual:
			default:
				return settings.Exposure;
		}
	}

	void SceneRenderer::CompositePass()
	{
		ScopedCPUProfile cpuProfile(*this, "CompositePass");
		BeginProfiledGPU("CompositePass");

		const PostProcessSettings postProcessSettings = GetResolvedPostProcessSettings();
		const bool useAutoExposure = postProcessSettings.ExposureControl == ExposureMode::Automatic && m_AutoExposureValid;
		m_CompositeMaterial->Set("u_Uniforms.Exposure", ComputeFinalExposure(postProcessSettings));
		m_CompositeMaterial->Set("u_Uniforms.UseAutoExposure", useAutoExposure ? 1 : 0);
		m_CompositeMaterial->Set("u_Uniforms.BloomIntensity", postProcessSettings.BloomEnabled ? postProcessSettings.BloomIntensity : 0.0f);
		m_CompositeMaterial->Set("u_Uniforms.BloomDirtIntensity", postProcessSettings.BloomEnabled ? postProcessSettings.BloomDirtIntensity : 0.0f);
		m_CompositeMaterial->Set("u_Uniforms.Opacity", m_Opacity);
		m_CompositeMaterial->Set("u_Uniforms.Time", Application::Get().GetTime());

		// White balance is a tint multiplier, folded into the colour filter.
		auto whiteBalanceToRGB = [](float temperature, float tint) -> glm::vec3
		{
			const float t = glm::clamp(temperature, -1.0f, 1.0f);
			const float g = glm::clamp(tint, -1.0f, 1.0f);
			return glm::max(glm::vec3(1.0f + 0.30f * t, 1.0f + 0.15f * g, 1.0f - 0.30f * t), glm::vec3(0.0f));
		};
		const glm::vec3 whiteBalance = whiteBalanceToRGB(postProcessSettings.WhiteTemperature, postProcessSettings.WhiteTint);
		const glm::vec3 colorFilter = glm::max(postProcessSettings.ColorFilter, glm::vec3(0.0f)) * whiteBalance;
		m_CompositeMaterial->Set("u_Uniforms.ColorFilterSaturation", glm::vec4(colorFilter, glm::max(postProcessSettings.Saturation, 0.0f)));
		m_CompositeMaterial->Set("u_Uniforms.ContrastGamma", glm::vec2(glm::max(postProcessSettings.Contrast, 0.0f), glm::max(postProcessSettings.Gamma, 0.01f)));
		m_CompositeMaterial->Set("u_Uniforms.TonemapOperator", static_cast<int>(postProcessSettings.Tonemap));
		m_CompositeMaterial->Set("u_Uniforms.Lift", glm::vec4(postProcessSettings.Lift, 0.0f));
		m_CompositeMaterial->Set("u_Uniforms.GradeGamma", glm::vec4(glm::max(postProcessSettings.GradeGamma, glm::vec3(1e-3f)), 0.0f));
		m_CompositeMaterial->Set("u_Uniforms.Gain", glm::vec4(postProcessSettings.Gain, 0.0f));

		Renderer::BeginRenderPass(m_CommandBuffer, m_CompositePass);
		Renderer::SubmitFullscreenQuad(m_CommandBuffer, m_CompositePass->GetPipeline(), m_CompositeMaterial);
		Renderer::EndRenderPass(m_CommandBuffer);

		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	void SceneRenderer::GridPass()
	{
		ScopedCPUProfile cpuProfile(*this, "GridPass");
		BeginProfiledGPU("GridPass");
		Renderer::BeginRenderPass(m_CommandBuffer, m_GridRenderPass);
		Renderer::RenderQuad(m_CommandBuffer, m_GridRenderPass->GetPipeline(), m_GridMaterial, glm::mat4(1.0f));
		Renderer::EndRenderPass(m_CommandBuffer);
		Renderer::EndGPUPerfMarker(m_CommandBuffer);
	}

	void SceneRenderer::BuildIndirectDrawCommand(const StaticDrawCommand& dc,
		const TransformMapData& tmd,
		std::vector<DrawIndexedIndirectCommand>& drawCommands)
	{
		const SubmeshLOD lod = dc.MeshSource->GetSubmeshLOD(dc.SubmeshIndex, dc.LODIndex);

		DrawIndexedIndirectCommand args;
		args.IndexCount = lod.IndexCount;
		args.InstanceCount = tmd.VisibleInstanceCount;
		args.FirstIndex = lod.BaseIndex;
		args.VertexOffset = (int32_t)lod.BaseVertex;
		args.FirstInstance = 0;
		drawCommands.push_back(args);
	}

	void SceneRenderer::UpdateStatistics()
	{
		m_Statistics.DrawCalls = 0;
		m_Statistics.Meshes = 0;
		m_Statistics.SubmittedInstances = m_FrameCullingStats.SubmittedInstances;
		m_Statistics.Instances = 0;
		m_Statistics.VisibleInstances = 0;
		m_Statistics.GPUVisibleInstances = 0;
		m_Statistics.CulledInstances = 0;
		m_Statistics.FrustumCulledInstances = m_FrameCullingStats.MainViewCulledInstances;
		m_Statistics.MainViewCulledInstances = m_Statistics.FrustumCulledInstances;
		m_Statistics.ShadowCulledInstances = m_FrameCullingStats.ShadowCulledInstances;
		m_Statistics.OcclusionCulledInstances = 0;
		m_Statistics.FullyCulledInstances = m_FrameCullingStats.FullyCulledInstances;
		m_Statistics.IndirectDraws = 0;
		m_Statistics.SavedDraws = 0;
		m_Statistics.SpotlightShadowcasters = 0;
		m_Statistics.SpotlightShadowsCulled = m_FrameCullingStats.ShadowCulledInstances;

#ifndef LUX_DIST
		// Stats-panel counters only: re-walking every draw list has no consumer
		// in shipping builds. (UpdateDynamicRenderResolution below is functional
		// and stays in all builds.)
		auto accumulate = [this](const DrawCommandList& drawList, const DrawCommandOrder& drawOrder)
			{
				for (const MeshKey& key : drawOrder)
				{
					const auto drawIt = drawList.find(key);
					if (drawIt == drawList.end())
						continue;

					const StaticDrawCommand& dc = drawIt->second;
					m_Statistics.DrawCalls++;
					m_Statistics.Meshes++;
					m_Statistics.Instances += dc.InstanceCount;

					auto transformIt = m_MeshTransformMap.find(key);
					if (transformIt != m_MeshTransformMap.end())
					{
						m_Statistics.VisibleInstances += transformIt->second.VisibleInstanceCount;
						if (m_Options.EnableGPUDrivenRendering && transformIt->second.IndirectDrawOffsetBytes != std::numeric_limits<uint32_t>::max())
							m_Statistics.IndirectDraws++;
					}
					else
					{
						m_Statistics.VisibleInstances += dc.InstanceCount;
					}
				}
			};

		const MeshPassState& selectedPass = GetMeshPass(MeshPassType::SelectedMask);
		const MeshPassState& opaquePass = GetMeshPass(MeshPassType::Opaque);
		const MeshPassState& transparentPass = GetMeshPass(MeshPassType::Transparent);
		const MeshPassState& colliderPass = GetMeshPass(MeshPassType::PhysicsCollider);

		accumulate(selectedPass.DrawList, selectedPass.DrawOrder);
		accumulate(opaquePass.DrawList, opaquePass.DrawOrder);
		accumulate(transparentPass.DrawList, transparentPass.DrawOrder);

		if (m_Options.ShowPhysicsColliders)
			accumulate(colliderPass.DrawList, colliderPass.DrawOrder);

		m_Statistics.SavedDraws = m_Statistics.Instances > m_Statistics.DrawCalls
			? m_Statistics.Instances - m_Statistics.DrawCalls
			: 0;
		const uint32_t lateCulledInstances = m_Statistics.Instances > m_Statistics.VisibleInstances
			? m_Statistics.Instances - m_Statistics.VisibleInstances
			: 0;
		m_Statistics.GPUVisibleInstances = m_Statistics.VisibleInstances;
		// Real HZB occlusion rejection counts require reading the post-compute counters back from the GPU.
		m_Statistics.CulledInstances = lateCulledInstances + m_Statistics.FrustumCulledInstances + m_Statistics.OcclusionCulledInstances;

		m_Statistics.SpotlightShadowcasters = m_SpotShadowLightCount;

		Statistics::RetainedSceneStatistics& retained = m_Statistics.RetainedScene;
		retained = {};
		if (m_SubmittedRenderScene)
		{
			retained.Proxies = (uint32_t)m_SubmittedRenderScene->GetStaticMeshProxyCount();
			retained.ChangedProxies = (uint32_t)m_SubmittedRenderScene->GetChangedPrimitives().size();
			retained.RemovedProxies = (uint32_t)m_SubmittedRenderScene->GetRemovedPrimitives().size();
		}
		retained.CachedSubmitEntries = (uint32_t)std::count_if(m_ProxySubmitCache.begin(), m_ProxySubmitCache.end(),
			[this](const ProxySubmitCacheEntry& entry) { return entry.Epoch == m_ProxySubmitCacheEpoch; });
		retained.GPUCullGroups = m_UseGPUCullGroups;
		retained.CullGroupsKept = m_CullGroupsFrozen;
		retained.CullGroups = (uint32_t)m_CullGroups.size();
		for (const auto& [groupKey, group] : m_CullGroups)
			retained.CullGroupInstances += (uint32_t)group.ObjectIndices.size();
		retained.ShadowCullGroups = (uint32_t)m_ShadowCullGroups.size();
		for (const auto& [groupKey, group] : m_ShadowCullGroups)
			if (groupKey.StaticShadowCaster)
				retained.StaticShadowCasters += (uint32_t)group.ObjectIndices.size();
		retained.ShadowCullRan = m_ShadowCullDispatched;
#endif

		m_Statistics.TotalGPUTime = m_CommandBuffer->GetExecutionGPUTime();
		// The upscale runs after the frame in its own command buffer; dynamic resolution and the HUD need its cost too.
		if (m_UpscaleCommandBuffer && (m_ViewportWidth < m_OutputViewportWidth || m_ViewportHeight < m_OutputViewportHeight))
			m_Statistics.TotalGPUTime += m_UpscaleCommandBuffer->GetExecutionGPUTime();
		m_Statistics.PipelineStats = m_CommandBuffer->GetPipelineStatistics();
		UpdateGPUProfileTimes();
		UpdateShadowDrawTrial();
		UpdateMemoryStatistics();
		UpdateDynamicRenderResolution();
	}

	// ─────────────────────────────────────────────────────────────────────────
	// Render-thread draw helper
	// Must be called inside a Renderer::Submit() lambda so it executes
	// on the render thread while the command buffer is recording.
	// ─────────────────────────────────────────────────────────────────────────

	void SceneRenderer::RT_DrawStaticMesh(
		Ref<RenderCommandBuffer>  cmd,
		const StaticDrawCommand& dc,
		MeshDrawParams            params,
		bool                      bindMaterial,
		uint32_t                  lightIndex,
		bool                      useVisibleObjectIndexes,
		bool                      useIndirect,
		Ref<Shader>               pipelineShader)
	{
		// Non-const copy of the MeshSource Ref: MeshSource::GetVertexBuffer /
		// GetIndexBuffer / GetMaterials are not marked const, so we cannot call
		// them through a const Ref (which is what we get from a const StaticDrawCommand&).
		Ref<MeshSource> meshSource = dc.MeshSource;
		if (!meshSource || dc.SubmeshIndex >= meshSource->GetSubmeshes().size())
			return;

		// The GPU vertex/index buffers may not be uploaded yet (assets stream in
		// asynchronously). Skip the draw until both are ready rather than binding a
		// null buffer — doing so trips Vulkan validation (vkCmdBindVertexBuffers:
		// pBuffers[0] is VK_NULL_HANDLE) and then crashes on the null dereference.
		Ref<VertexBuffer> vertexBuffer = meshSource->GetVertexBuffer();
		Ref<VertexBuffer> attributeBuffer = meshSource->GetAttributeBuffer();
		Ref<IndexBuffer>  indexBuffer = meshSource->GetIndexBuffer();
		if (!vertexBuffer || !indexBuffer || !vertexBuffer->GetBuffer() || !indexBuffer->GetBuffer())
			return;

		const auto& submesh = meshSource->GetSubmeshes()[dc.SubmeshIndex];

		// A skinned draw reads the skinning pass's output instead of the mesh's vertex buffer: its copy of the mesh
		// starts SkinnedVertexBase vertices into the shared buffer, bound from that byte offset so the index and
		// attribute streams keep the mesh's own vertex numbering.
		Ref<StorageBuffer> skinnedVertices;
		if (dc.SkinnedVertexBase != StaticDrawCommand::NoSkinnedVertices)
		{
			skinnedVertices = m_SBSSkinnedVertices ? m_SBSSkinnedVertices->RT_Get() : nullptr;
			if (!skinnedVertices || !skinnedVertices->GetRHIBuffer())
				return;
		}

		// ── Material descriptor set 0 ─────────────────────────────────────────
		// Without one the draw keeps the pass's own set 0.
		Ref<Material> material;
		BoundDescriptorSet materialSet;
		if (bindMaterial)
		{
			material = dc.OverrideMaterial;

			if (!material)
			{
				AssetHandle matHandle = dc.MaterialHandle
					? dc.MaterialHandle
					: ResolveStaticMeshMaterialHandle(dc.MaterialTable, dc.StaticMesh, meshSource, submesh.MaterialIndex);

				if (matHandle)
					if (auto matAsset = AssetManager::GetAsset<MaterialAsset>(matHandle))
						material = matAsset->GetMaterial();
			}

			if (!material)
				material = Renderer::GetDefaultWhiteMaterial();

			materialSet = Renderer::RT_GetMaterialDescriptorSet(pipelineShader, material.Raw());
		}

		// ── Push constants ────────────────────────────────────────────────────
		Buffer materialUniforms = material ? material->GetUniformStorageBuffer() : Buffer();
		const uint64_t pushConstantSize = std::max<uint64_t>(sizeof(MeshDrawPushConstants), materialUniforms.Size);
		// Reuse the render-thread scratch instead of heap-allocating per draw.
		// assign() zero-fills while retaining capacity; the zero-fill matters for
		// the tail bytes when materialUniforms.Size and sizeof(MeshDrawPushConstants)
		// differ.
		std::vector<uint8_t>& pushConstants = m_RTPushConstantScratch;
		pushConstants.assign(pushConstantSize, 0);

		if (materialUniforms)
			std::memcpy(pushConstants.data(), materialUniforms.Data, materialUniforms.Size);

		auto& pc = *reinterpret_cast<MeshDrawPushConstants*>(pushConstants.data());
		pc.ObjectIndexBase = useVisibleObjectIndexes ? params.VisibleObjectIndexBase : params.ObjectIndexBase;
		pc.LightIndex = lightIndex;
		pc.BoneTransformBase = 0;
		pc.BoneTransformStride = 0;

		const bool indirect = useIndirect && params.IndirectDrawOffsetBytes != std::numeric_limits<uint32_t>::max();
		const uint32_t instanceCount = useVisibleObjectIndexes ? params.VisibleInstanceCount : dc.InstanceCount;
		if (!indirect && instanceCount == 0)
			return;

		Renderer::IndexedDraw draw;
		draw.MaterialSet = materialSet;
		draw.Vertices = vertexBuffer.Raw();
		draw.SkinnedVertices = skinnedVertices.Raw();
		draw.SkinnedVertexByteOffset = (uint64_t)dc.SkinnedVertexBase * sizeof(PackedVertex);
		draw.Attributes = attributeBuffer.Raw();
		draw.Indices = indexBuffer.Raw();
		draw.Constants = pushConstants.data();
		draw.ConstantsSize = static_cast<uint32_t>(pushConstants.size());
		Ref<StorageBuffer> indirectArguments = indirect ? m_SBSIndirectDrawCommands->RT_Get() : nullptr;
		if (indirectArguments)
		{
			draw.IndirectArguments = indirectArguments.Raw();
			draw.IndirectOffset = params.IndirectDrawOffsetBytes;
			draw.IndirectCount = params.IndirectCount;
		}
		else
		{
			const SubmeshLOD lod = meshSource->GetSubmeshLOD(dc.SubmeshIndex, dc.LODIndex);
			draw.IndexCount = lod.IndexCount;
			draw.InstanceCount = instanceCount;
			draw.FirstIndex = lod.BaseIndex;
			draw.VertexOffset = static_cast<int32_t>(lod.BaseVertex);
		}
		Renderer::RT_DrawIndexed(*cmd, draw);
	}

	// ─────────────────────────────────────────────────────────────────────────
	// Output accessors
	// ─────────────────────────────────────────────────────────────────────────

	bool SceneRenderer::UsesDeferredPath() const
	{
		// Deferred is now the only path (forward renderer removed).
		return true;
	}

	Ref<Image2D> SceneRenderer::GetSceneColorOutput() const
	{
		return m_SceneColorFramebuffer ? m_SceneColorFramebuffer->GetImage(0) : nullptr;
	}

	Ref<Image2D> SceneRenderer::GetGeometryBaseColorOutput() const
	{
		return m_GeometryPassFramebuffer ? m_GeometryPassFramebuffer->GetImage(0) : nullptr;
	}

	Ref<Image2D> SceneRenderer::GetGeometryNormalOutput() const
	{
		return m_GeometryPassFramebuffer ? m_GeometryPassFramebuffer->GetImage(1) : nullptr;
	}

	Ref<Image2D> SceneRenderer::GetGeometryMetalRoughOutput() const
	{
		return m_GeometryPassFramebuffer ? m_GeometryPassFramebuffer->GetImage(2) : nullptr;
	}

	Ref<Image2D> SceneRenderer::GetGeometryMaterialIDOutput() const
	{
		// Packed RG32UI target: material ID in .x, object ID in .y.
		return m_GeometryPassFramebuffer ? m_GeometryPassFramebuffer->GetImage(3) : nullptr;
	}

	Ref<Image2D> SceneRenderer::GetGeometryObjectIDOutput() const
	{
		// Same packed RG32UI target as the material IDs (object ID in .y).
		return m_GeometryPassFramebuffer ? m_GeometryPassFramebuffer->GetImage(3) : nullptr;
	}

	std::shared_ptr<SceneRenderer::PickRequest> SceneRenderer::RequestPick(glm::vec2 uv) const
	{
		Ref<Image2D> image = GetGeometryObjectIDOutput();
		if (!image)
			return nullptr;
		auto request = std::make_shared<PickRequest>();
		// shortcut: copies the whole ID target and waits for it, once per click; copy one texel if a click ever hitches.
		Renderer::Submit([image, uv, request]() mutable
			{
				Buffer pixels;
				Timer timer;
				image->CopyToHostBuffer(pixels);
				request->Milliseconds = timer.ElapsedMillis();
				const ImageSpecification& spec = image->GetSpecification();
				const uint32_t x = std::min(static_cast<uint32_t>(uv.x * spec.Width), spec.Width - 1);
				const uint32_t y = std::min(static_cast<uint32_t>(uv.y * spec.Height), spec.Height - 1);
				const uint64_t offset = (static_cast<uint64_t>(y) * spec.Width + x) * sizeof(glm::uvec2);
				if (offset + sizeof(glm::uvec2) <= pixels.Size)
					request->ObjectID = pixels.As<glm::uvec2>()[offset / sizeof(glm::uvec2)].y & 0x7fffffffu; // top bit: LuxGBufferData::Baked
				pixels.Release();
				request->Done = true;
			});
		return request;
	}

	UUID SceneRenderer::FindPickedEntity(uint32_t objectID) const
	{
		if (objectID && m_SubmittedRenderScene)
		{
			for (const StaticMeshRenderProxy* proxy : m_SubmittedRenderScene->GetStaticMeshProxies())
			{
				if (proxy && proxy->PrimitiveID == objectID)
					return proxy->EntityID;
			}
		}
		return 0;
	}

	Ref<Image2D> SceneRenderer::GetFinalPassImage()
	{
		// Only set while the debug view is Final.
		if (m_UpscaledThisFrame)
			return m_UpscaleImage;

		if (Ref<Image2D> debugImage = GetDebugViewImage(m_DebugViewMode))
			return debugImage;

		return GetDebugViewImage(DebugViewMode::Final);
	}

	bool SceneRenderer::CreateUpscaleResources()
	{
		if (m_UpscaleImage)
			return true;
		if (m_UpscaleUnavailable)
			return false;

		// ShaderLibrary::Get throws on an unknown name, so check a stripped or old shader pack up front.
		const auto& shaders = Renderer::GetShaderLibrary()->GetShaders();
		if (shaders.find("Upscale-EASU") == shaders.end() || shaders.find("Upscale-RCAS") == shaders.end())
		{
			LUX_CORE_WARN_TAG("Renderer", "Upscaling disabled: the Upscale shaders are not registered.");
			m_UpscaleUnavailable = true;
			return false;
		}

		auto createImage = [](const char* debugName) -> Ref<Image2D>
		{
			ImageSpecification imageSpec;
			imageSpec.Format = ImageFormat::RGBA;
			imageSpec.Usage = ImageUsage::Storage;
			imageSpec.Width = 1;
			imageSpec.Height = 1;
			imageSpec.DebugName = debugName;
			Ref<Image2D> image = Image2D::Create(imageSpec);
			image->Invalidate();
			return image;
		};
		m_UpscaleEASUImage = createImage("Upscale-EASU");
		m_UpscaleImage = createImage("Upscale-Output");

		auto createPass = [](const char* name) -> Ref<ComputePass>
		{
			ComputePassSpecification passSpec;
			passSpec.DebugName = name;
			passSpec.Pipeline = PipelineCompute::Create(Renderer::GetShaderLibrary()->Get(name));
			return ComputePass::Create(passSpec);
		};
		m_UpscaleEASUPass = createPass("Upscale-EASU");
		m_UpscaleEASUPass->SetInput("o_Output", m_UpscaleEASUImage);
		m_UpscaleEASUPass->SetInput("u_InputTex", GetDebugViewImage(DebugViewMode::Final));
		LUX_CORE_VERIFY(m_UpscaleEASUPass->Validate());
		m_UpscaleEASUPass->Bake();

		m_UpscaleRCASPass = createPass("Upscale-RCAS");
		m_UpscaleRCASPass->SetInput("o_Output", m_UpscaleImage);
		m_UpscaleRCASPass->SetInput("u_InputTex", m_UpscaleEASUImage);
		LUX_CORE_VERIFY(m_UpscaleRCASPass->Validate());
		m_UpscaleRCASPass->Bake();

		m_UpscaleCommandBuffer = RenderCommandBuffer::Create(0, "SceneRenderer-Upscale", /*queries=*/true);
		return true;
	}

	void SceneRenderer::ResolveToOutput()
	{
		m_UpscaledThisFrame = false;
		if (!m_ResourcesCreated || m_DebugViewMode != DebugViewMode::Final || m_ViewportWidth == 0 || m_ViewportHeight == 0)
			return;

		// A fixed render size may have another aspect than the output: keep it, the presenter letterboxes.
		const float fit = glm::min((float)m_OutputViewportWidth / (float)m_ViewportWidth, (float)m_OutputViewportHeight / (float)m_ViewportHeight);
		// Supersampling needs no pass: the presenter's linear sampler averages the larger image.
		if (fit <= 1.0f)
			return;

		Ref<Image2D> input = GetDebugViewImage(DebugViewMode::Final);
		if (!input || !CreateUpscaleResources())
			return;

		const uint32_t width = glm::max(1u, (uint32_t)std::round((float)m_ViewportWidth * fit));
		const uint32_t height = glm::max(1u, (uint32_t)std::round((float)m_ViewportHeight * fit));
		if (m_UpscaleImage->GetWidth() != width || m_UpscaleImage->GetHeight() != height)
		{
			m_UpscaleEASUImage->Resize(width, height);
			m_UpscaleImage->Resize(width, height);
		}
		// The final image switches between Composite and DOF.
		m_UpscaleEASUPass->SetInput("u_InputTex", input);

		const glm::uvec3 workGroups{ (width + 7) / 8, (height + 7) / 8, 1 };
		const glm::vec4 sizes(m_ViewportWidth, m_ViewportHeight, width, height);
		const glm::vec4 sharpness(std::clamp(m_Options.UpscaleSharpness, 0.0f, 1.0f), 0.0f, 0.0f, 0.0f);

		m_UpscaleCommandBuffer->Begin();
		Renderer::BeginGPUPerfMarker(m_UpscaleCommandBuffer, "Upscale");
		Renderer::BeginComputePass(m_UpscaleCommandBuffer, m_UpscaleEASUPass);
		Renderer::DispatchCompute(m_UpscaleCommandBuffer, m_UpscaleEASUPass, nullptr, workGroups, Buffer(&sizes, sizeof(sizes)));
		Renderer::EndComputePass(m_UpscaleCommandBuffer, m_UpscaleEASUPass);
		Renderer::BeginComputePass(m_UpscaleCommandBuffer, m_UpscaleRCASPass);
		Renderer::DispatchCompute(m_UpscaleCommandBuffer, m_UpscaleRCASPass, nullptr, workGroups, Buffer(&sharpness, sizeof(sharpness)));
		Renderer::EndComputePass(m_UpscaleCommandBuffer, m_UpscaleRCASPass);
		Renderer::EndGPUPerfMarker(m_UpscaleCommandBuffer);
		m_UpscaleCommandBuffer->End();
		m_UpscaleCommandBuffer->Submit();
		m_UpscaledThisFrame = true;
	}

	Ref<Image2D> SceneRenderer::GetDebugViewImage(DebugViewMode mode)
	{
		switch (mode)
		{
			case DebugViewMode::Final:
				if (GetResolvedPostProcessSettings().DOFEnabled && m_DOFPass && !CanCompositeDOFIntoFinalTarget())
					return m_DOFPass->GetOutput(0);
				if (m_CompositePass)
					return m_CompositePass->GetOutput(0);
				return nullptr;

			case DebugViewMode::Geometry:
				return GetSceneColorOutput();

			case DebugViewMode::Depth:
				return m_PreDepthPass ? m_PreDepthPass->GetDepthOutput() : nullptr;

			case DebugViewMode::Normals:
				return GetGeometryNormalOutput();

			case DebugViewMode::SSR:
				if (!SSRActive())
					return nullptr;
				return m_SSRFinalImage ? m_SSRFinalImage : m_SSRImage;

			case DebugViewMode::AO:
				if (!m_Options.EnableGTAO)
					return nullptr;
				return m_AODebugPass ? m_AODebugPass->GetOutput(0) : nullptr;

			case DebugViewMode::Bloom:
				if (!GetResolvedPostProcessSettings().BloomEnabled)
					return nullptr;
				if (m_BloomTexture)
					return m_BloomTexture->GetImage();
				return nullptr;

			case DebugViewMode::Composite:
				return m_CompositePass ? m_CompositePass->GetOutput(0) : nullptr;

			case DebugViewMode::GBufferBaseColor:
				return UsesDeferredPath() ? GetGeometryBaseColorOutput() : nullptr;

			case DebugViewMode::GBufferNormal:
				return UsesDeferredPath() ? GetGeometryNormalOutput() : nullptr;

			case DebugViewMode::GBufferMetalRough:
				return UsesDeferredPath() ? GetGeometryMetalRoughOutput() : nullptr;

			case DebugViewMode::GBufferMaterialID:
			case DebugViewMode::GBufferObjectID:
				return UsesDeferredPath() && m_GBufferDebugPass ? m_GBufferDebugPass->GetOutput(0) : nullptr;

			case DebugViewMode::DeferredLighting:
				return UsesDeferredPath() && m_GBufferDebugPass ? m_GBufferDebugPass->GetOutput(0) : nullptr;

			case DebugViewMode::GPUScenePrimitiveID:
			case DebugViewMode::GPUSceneMaterialIndex:
			case DebugViewMode::GPUSceneObjectID:
			case DebugViewMode::GPUSceneBounds:
			case DebugViewMode::GPUSceneMotion:
			case DebugViewMode::GPUMaterialTextureValidity:
			case DebugViewMode::GPUMaterialAlphaMode:
			case DebugViewMode::GPUMaterialRoughness:
			case DebugViewMode::GPUMaterialMetalness:
			case DebugViewMode::GPUMaterialMissing:
				if (UsesDeferredPath() && UsesGBufferDebugPass(mode))
					return m_GBufferDebugPass ? m_GBufferDebugPass->GetOutput(0) : nullptr;
				return GetSceneColorOutput();
		}

		return nullptr;
	}

	Ref<Pipeline> SceneRenderer::GetFinalPipeline()
	{
		Ref<RenderPass> finalPass = GetFinalRenderPass();
		return finalPass ? finalPass->GetPipeline() : nullptr;
	}

	Ref<RenderPass> SceneRenderer::GetFinalRenderPass()
	{
		if (m_DOFSettings.Enabled && m_DOFPass && !CanCompositeDOFIntoFinalTarget())
			return m_DOFPass;
		return m_CompositePass;
	}

	Ref<Framebuffer> SceneRenderer::GetExternalCompositeFramebuffer()
	{
		Ref<RenderPass> finalPass = GetFinalRenderPass();
		if (finalPass == m_CompositePass)
			return m_CompositingFramebuffer;
		if (finalPass)
			return finalPass->GetTargetFramebuffer();

		return m_CompositingFramebuffer;
	}

	Ref<Image2D> SceneRenderer::GetGlassMask()
	{
		// The pass is skipped without transparent draws, which leaves last frame's mask behind.
		if (GetMeshPass(MeshPassType::Transparent).DrawList.empty())
			return nullptr;
		return m_GeometryPassTransparent->GetOutput(3);
	}

	Ref<Framebuffer> SceneRenderer::GetDepthCompositeFramebuffer()
	{
		return m_CompositingFramebuffer;
	}

	void SceneRenderer::SetLineWidth(float width)
	{
		m_LineWidth = width;
	}

	void SceneRenderer::SetQualityPreset(QualityPreset preset)
	{
		ApplyQualityPreset(preset);
		RefreshRenderResolutionScale();
		RefreshScreenSpaceEffectResources();
	}

} // namespace Lux
