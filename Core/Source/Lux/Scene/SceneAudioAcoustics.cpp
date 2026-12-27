// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev
#include "lpch.h"
#include "SceneAudioAcoustics.h"
#include "Lux/Audio/AudioAcousticKernel.h"
#include "Lux/Renderer/Renderer.h"
#include "Scene.h"
#include "Lux/Asset/AssetManager.h"
#include "Lux/Renderer/Mesh.h"
#include "Lux/Renderer/MaterialAsset.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <glm/gtc/matrix_transform.hpp>

namespace Lux
{
	namespace
	{
		struct SurfaceCapture
		{
			uint32_t Index = 0, BaseVertex = 0, BaseIndex = 0, IndexCount = 0;
			glm::mat4 Transform{1};
			Soundwave::MaterialTag Material = 0;
		};
		struct SharedMesh : AudioAcoustics::MeshGeometry
		{
			Ref<MeshSource> Source;
			std::vector<SurfaceCapture> Surfaces;
			uint32_t ExpectedSurfaces = 0;
			bool Box = false, Prepared = false;
			std::string Error;
			// Only the adapter's serialized preparation jobs read/write Prepared and Grid.
			// Main may retain/drop this Ref, but never inspects worker preparation state.
			bool Prepare(std::string& error);
		};
		struct MeshCapture : RefCounted
		{
			AudioGeometryInput Description;
			Ref<SharedMesh> Geometry;
			std::vector<SurfaceCapture> Surfaces;
			uint32_t ExpectedSurfaces = 0;
			// Set for a prop that may be traced as its bounding box (see IsBoxProxy): the shared box, and the
			// mesh bounds it has to cover.
			Ref<SharedMesh> ProxyBox;
			glm::vec3 BoundsMin{0}, BoundsMax{0};
		};
		// A detailed prop without a collider is traced as its bounding box: reverb is a room average, and a few
		// thousand instanced primitives otherwise expand past the GPU upload budget (and slow the CPU solve).
		// Rooms and level meshes are larger than this; a Mesh Collider keeps any mesh exact.
		constexpr uint32_t k_BoxProxyMinTriangles = 128;
		constexpr float k_BoxProxyMaxExtent = 4.0f; // metres
		bool IsBoxProxy(const MeshCapture& capture)
		{
			if (!capture.ProxyBox || capture.Surfaces.empty())
				return false;
			const glm::mat4& world = capture.Description.Transform;
			const glm::vec3 size = (capture.BoundsMax - capture.BoundsMin) *
				glm::vec3(glm::length(glm::vec3(world[0])), glm::length(glm::vec3(world[1])), glm::length(glm::vec3(world[2])));
			// A flat mesh has no box to stand in for it.
			return glm::all(glm::greaterThan(size, glm::vec3(0.01f))) && glm::all(glm::lessThanEqual(size, glm::vec3(k_BoxProxyMaxExtent)));
		}
		Soundwave::Position Position(glm::vec3 point)
		{
			return {point.x,point.y,point.z};
		}
		Soundwave::MaterialTag Tag(int32_t value)
		{
			return value >= 0 && value < static_cast<int32_t>(Soundwave::kMaterialTagCount) ?
				static_cast<Soundwave::MaterialTag>(value) : 255;
		}
		bool SharedMesh::Prepare(std::string& error)
		{
			if (!Prepared)
			{
				std::vector<Soundwave::Triangle> triangles;
				if (Box)
				{
					constexpr int indices[] = {0,2,3, 0,3,1, 4,5,7, 4,7,6, 0,4,6, 0,6,2,
						1,3,7, 1,7,5, 0,1,5, 0,5,4, 2,6,7, 2,7,3};
					const auto point = [](int i) { return Soundwave::Position{i & 1 ? 1.0f : -1.0f,i & 2 ? 1.0f : -1.0f,i & 4 ? 1.0f : -1.0f}; };
					for (int i = 0; i < 36; i += 3)
						triangles.push_back({point(indices[i]),point(indices[i+1]),point(indices[i+2]),1,0,0,false});
				}
				else if (!Source || Surfaces.empty() || Surfaces.size() != ExpectedSurfaces)
					Error = "missing mesh or invalid selected submeshes";
				else
				{
					for (const auto& surface : Surfaces)
					{
						const uint64_t first = surface.BaseIndex / 3, end = first + surface.IndexCount / 3;
						if (surface.BaseIndex % 3 || surface.IndexCount % 3 || end > Source->GetIndices().size())
						{
							Error = std::format("invalid submesh {} indices", surface.Index);
							break;
						}
						if (end - first > Soundwave::Grid::MaximumTriangles - triangles.size())
						{
							Error = "shared Soundwave mesh exceeds the per-mesh triangle limit";
							break;
						}
						const bool reverse = glm::determinant(glm::dmat3(surface.Transform)) < 0;
						for (uint64_t i = first; i < end; ++i)
						{
							const auto& index = Source->GetIndices()[i];
							std::array<Soundwave::Position,3> points;
							uint32_t v = 0;
							for (const auto j : {index.V1,index.V2,index.V3})
							{
								const uint64_t vertex = static_cast<uint64_t>(surface.BaseVertex) + j;
								if (vertex >= Source->GetVertexCount())
								{
									Error = std::format("invalid vertex in submesh {}", surface.Index);
									break;
								}
								points[v++] = Position(glm::vec3(surface.Transform * glm::vec4(Source->GetVertexPosition(vertex),1)));
							}
							if (!Error.empty())
								break;
							triangles.push_back({points[0],points[reverse ? 2 : 1],points[reverse ? 1 : 2],1,surface.Index,0,false});
						}
						if (!Error.empty())
							break;
					}
				}
				if (Error.empty())
				{
					const auto result = Grid.Build(triangles, Box ? Soundwave::DegeneratePolicy::Reject : Soundwave::DegeneratePolicy::Retain);
					if (result != Soundwave::GeometryError::None)
						Error = std::format("invalid shared mesh geometry (error {})", static_cast<uint32_t>(result));
					else if (Grid.GetTopologyStats().InertTriangles)
						LUX_CORE_WARN_TAG("Audio", "Soundwave mesh {} retains {} zero-area render triangles as inert geometry",
							Source ? static_cast<uint64_t>(Source->Handle) : 0, Grid.GetTopologyStats().InertTriangles);
				}
				Prepared = true;
			}
			error = Error;
			return Error.empty();
		}
		AudioAcoustics::Builder Builder(std::vector<Ref<MeshCapture>> captures)
		{
			return [captures = std::move(captures)](AudioAcoustics::GeometryInput& output, std::string& error)
			{
				output.Meshes.reserve(captures.size());
				for (const auto& capture : captures)
				{
					const auto& input = capture->Description;
					if (!AudioGeometrySystem::Validate(input))
					{
						error = std::format("invalid transform/material/portal on entity {}", static_cast<uint64_t>(input.Entity));
						return false;
					}
					if (input.Portal && input.Open >= 1)
						continue;
					const bool boxProxy = !input.Portal && IsBoxProxy(*capture);
					auto geometry = boxProxy ? capture->ProxyBox : capture->Geometry;
					if (!geometry || !geometry->Prepare(error))
					{
						error = std::format("{} for asset {} on entity {}", error.empty() ? "missing shared mesh" : error,
							input.Mesh, static_cast<uint64_t>(input.Entity));
						return false;
					}
					AudioAcoustics::MeshInstance instance;
					instance.Geometry = geometry;
					instance.Description.Instance = input.Entity;
					instance.Description.Portal = input.Portal;
					auto world = input.Portal ? AudioGeometrySystem::PortalTransform(input) : input.Transform;
					if (boxProxy) // the box spans -1..1
						world = world * glm::translate(glm::mat4(1.0f), (capture->BoundsMin + capture->BoundsMax) * 0.5f) *
							glm::scale(glm::mat4(1.0f), (capture->BoundsMax - capture->BoundsMin) * 0.5f);
					for (uint32_t c = 0; c < 4; ++c)
						for (uint32_t r = 0; r < 4; ++r)
							instance.Description.LocalToWorld[c*4+r] = world[c][r];
					if (input.Portal)
					{
						Soundwave::PortalBox portal;
						portal.Instance = input.Entity;
						portal.Material = static_cast<Soundwave::MaterialTag>(input.Material);
						const auto inverse = glm::inverse(world);
						for (uint32_t c = 0; c < 4; ++c)
							for (uint32_t r = 0; r < 4; ++r)
								portal.WorldToBox[c*4+r] = inverse[c][r];
						output.Portals.push_back(portal);
						instance.Description.Materials.push_back({0,portal.Material});
					}
					else if (boxProxy)
						instance.Description.Materials.push_back({0,capture->Surfaces.front().Material});
					else
					{
						for (const auto& surface : capture->Surfaces)
							instance.Description.Materials.push_back({surface.Index,surface.Material});
						std::sort(instance.Description.Materials.begin(), instance.Description.Materials.end(),
							[](const auto& a, const auto& b) { return a.Surface < b.Surface; });
						// Repeated submesh selections retain all primitive IDs but need only
						// one identical override. Conflicting rows remain invalid to the kernel.
						auto& materials = instance.Description.Materials;
						materials.erase(std::unique(materials.begin(), materials.end(), [](const auto& a, const auto& b)
							{ return a.Surface == b.Surface && a.Material == b.Material; }), materials.end());
					}
					output.Meshes.push_back(std::move(instance));
				}
				return true;
			};
		}
	}

	struct SceneAudioAcoustics::Data
	{
		struct Entry
		{
			Ref<MeshCapture> Capture;
			Ref<StaticMesh> Static;
			Ref<MeshSource> Mesh;
			Ref<MaterialTable> Table;
			std::vector<Ref<MaterialAsset>> Materials;
			std::vector<uint32_t> Selected;
			bool Seen = false, AutoMoving = false, FromMaterial = false;
			uint64_t AssetGeneration = 0, TableRevision = 0;
		};
		std::map<uint64_t, Entry> Entries;
		using MeshKey = std::pair<uintptr_t,std::vector<uint32_t>>;
		std::map<MeshKey, Ref<SharedMesh>> Meshes;
		Ref<SharedMesh> PortalMesh;
		std::vector<uint64_t> Active;
		uint64_t Revision = 0;
		float SinceGeometryWalk = 0, GeometryInterval = 0.05f;
		std::array<bool, 2> Dirty{true,true};
	};

	SceneAudioAcoustics::SceneAudioAcoustics()
		: m_Data(CreateScope<Data>())
	{
	}
	SceneAudioAcoustics::~SceneAudioAcoustics() = default;
	bool SceneAudioAcoustics::Start(const AcousticMaterialSettings& materials, const AudioOcclusionSettings& settings)
	{
		LUX_PROFILE_SCOPE_NOSTACK("SceneAudioAcoustics::Start");
		Clear();
		m_Configured = m_Kernel.Configure(materials, settings);
		if (m_Configured)
		{
			m_Data->GeometryInterval = 1.0f / settings.UpdateRateHz;
			// The listener reverb's rays run on the GPU when the renderer has the kernel loaded.
			m_Kernel.SetReverbBackend(Renderer::GetShaderLibrary() ? Ref<AudioAcoustics::ReverbBackend>(AudioAcousticKernel::Create()) : nullptr);
		}
		return m_Configured;
	}
	void SceneAudioAcoustics::Sync(Scene& scene)
	{
		if (!m_Configured)
			return;
		LUX_PROFILE_FUNCTION_AUTO;
		m_Kernel.PollGeometry();
		bool needsGeometry = false;
		for (auto handle : scene.m_Registry.view<TransformComponent, AudioSourceComponent>())
		{
			const auto& audio = scene.m_Registry.get<AudioSourceComponent>(handle);
			if (audio.Event.IsValid() && audio.Enabled && !scene.IsInactive(handle) &&
				!scene.IsAudioSourceCulled(Entity{handle,&scene}.GetUUID()))
			{
				needsGeometry = true;
				break;
			}
		}
		if (!needsGeometry)
			return; // retain immutable caches for sources that become audible again
		// The walk below builds an input for every mesh (about 2 ms for 7000 of them), so it runs at the rate
		// geometry can be requested (UpdateRateHz), not every frame. A change, including removed or disabled
		// geometry, is picked up by the next walk.
		if (m_Data->Revision && m_Data->SinceGeometryWalk < m_Data->GeometryInterval)
			return;
		bool dirty[2]{m_Data->Dirty[0],m_Data->Dirty[1]};
		for (auto& [id, entry] : m_Data->Entries)
			entry.Seen = false;
		const uint64_t generation = AssetManager::GetDataGeneration();
		const uint64_t tables = MaterialTable::GetGlobalRevision();
		const auto capture = [&](Entity entity, AudioGeometryInput input, const Ref<MaterialTable>& table, bool automatic, bool fromMaterial)
		{
			auto& entry = m_Data->Entries[entity.GetUUID()];
			entry.Seen = true;
			if (entry.Capture && !input.Portal)
			{
				if (automatic && input.Transform != entry.Capture->Description.Transform)
					entry.AutoMoving = true;
				if (automatic && entry.AutoMoving)
					input.Mode = AcousticGeometryMode::Dynamic;
				else if (!automatic && input.Mode == AcousticGeometryMode::Static && entry.Capture->Description.Mode == input.Mode &&
					AudioGeometrySystem::Validate(entry.Capture->Description))
					input.Transform = entry.Capture->Description.Transform;
			}
			bool metadata = !entry.Capture || entry.Capture->Description.Mesh != input.Mesh || entry.Capture->Description.Portal != input.Portal ||
				entry.AssetGeneration != generation || entry.TableRevision != tables || entry.Table != table || entry.FromMaterial != fromMaterial ||
				entry.Capture->Description.Material != input.Material || entry.Capture->Description.Submesh != input.Submesh;
			if (!input.Portal && !metadata && entry.Static && input.Submesh == UINT32_MAX)
				metadata = entry.Selected != entry.Static->GetSubmeshes();
			std::vector<SurfaceCapture> surfaces;
			if (metadata && input.Portal)
			{
				entry.Static = nullptr;
				entry.Mesh = nullptr;
				entry.Selected.clear();
				entry.Materials.clear();
			}
			if (metadata && !input.Portal)
			{
				entry.Static = input.Mesh ? StaticMesh::GetOrCreateRuntime(input.Mesh) : nullptr;
				entry.Mesh = entry.Static ? AssetManager::GetAsset<MeshSource>(entry.Static->GetMeshSource()) : nullptr;
				entry.Materials.clear();
				entry.Selected.clear();
				if (entry.Mesh)
				{
					entry.Selected = entry.Static->GetSubmeshes();
					if (input.Submesh < entry.Mesh->GetSubmeshes().size())
						entry.Selected = {input.Submesh};
					for (auto selected : entry.Selected)
					{
						if (selected >= entry.Mesh->GetSubmeshes().size())
							continue; // rejected below; preserve the invalid selected list for diagnostics
						const auto& submesh = entry.Mesh->GetSubmeshes()[selected];
						Ref<MaterialAsset> material;
						if (fromMaterial)
						{
							const auto handle = ResolveStaticMeshMaterialHandle(table, entry.Static, entry.Mesh, submesh.MaterialIndex);
							if (handle && AssetManager::IsAssetHandleValid(handle) && AssetManager::GetAssetType(handle) == AssetType::Material)
								material = AssetManager::GetAsset<MaterialAsset>(handle);
						}
						entry.Materials.push_back(material);
						surfaces.push_back({selected,submesh.BaseVertex,submesh.BaseIndex,submesh.IndexCount,submesh.Transform,
							Tag(material && material->GetAcousticTag() >= 0 ? material->GetAcousticTag() : static_cast<int32_t>(input.Material))});
					}
				}
			}
			else if (entry.Capture)
			{
				// Live material tags are scalar reads from retained assets; no asset lookup or
				// triangle capture is needed while their authoring remains unchanged.
				for (size_t i = 0; i < entry.Materials.size(); ++i)
				{
					const auto& material = entry.Materials[i];
					const auto tag = Tag(material && material->GetAcousticTag() >= 0 ?
						material->GetAcousticTag() : static_cast<int32_t>(input.Material));
					if (tag != entry.Capture->Surfaces[i].Material)
					{
						if (surfaces.empty())
							surfaces = entry.Capture->Surfaces;
						surfaces[i].Material = tag;
					}
				}
			}
			if (metadata || !surfaces.empty() || !entry.Capture || !(entry.Capture->Description == input))
			{
				if (entry.Capture)
					dirty[entry.Capture->Description.Mode == AcousticGeometryMode::Dynamic ? 1 : 0] = true;
				Ref<MeshCapture> next = Ref<MeshCapture>::Create();
				next->Description = input;
			next->ExpectedSurfaces = static_cast<uint32_t>(entry.Selected.size());
				next->Surfaces = !surfaces.empty() || metadata ? std::move(surfaces) : entry.Capture->Surfaces;
				if (input.Portal)
				{
					if (!m_Data->PortalMesh)
					{
						m_Data->PortalMesh = Ref<SharedMesh>::Create();
						m_Data->PortalMesh->Box = true;
					}
					next->Geometry = m_Data->PortalMesh;
				}
				else
				{
					const Data::MeshKey key{reinterpret_cast<uintptr_t>(entry.Mesh.Raw()),entry.Selected};
					auto& shared = m_Data->Meshes[key];
					if (!shared)
					{
						shared = Ref<SharedMesh>::Create();
						shared->Source = entry.Mesh;
						shared->Surfaces = next->Surfaces;
						shared->ExpectedSurfaces = next->ExpectedSurfaces;
					}
					next->Geometry = shared;
					// Only geometry gathered by itself is simplified: a collider asks for this mesh as it is.
					if (automatic && entry.Mesh)
					{
						uint32_t triangles = 0;
						glm::vec3 lower(std::numeric_limits<float>::max()), upper(std::numeric_limits<float>::lowest());
						for (const auto& surface : next->Surfaces)
						{
							triangles += surface.IndexCount / 3;
							const AABB& bounds = entry.Mesh->GetSubmeshes()[surface.Index].BoundingBox;
							for (uint32_t corner = 0; corner < 8; ++corner)
							{
								const glm::vec3 point(surface.Transform * glm::vec4(corner & 1 ? bounds.Max.x : bounds.Min.x,
									corner & 2 ? bounds.Max.y : bounds.Min.y, corner & 4 ? bounds.Max.z : bounds.Min.z, 1.0f));
								lower = glm::min(lower, point);
								upper = glm::max(upper, point);
							}
						}
						if (triangles > k_BoxProxyMinTriangles)
						{
							if (!m_Data->PortalMesh)
							{
								m_Data->PortalMesh = Ref<SharedMesh>::Create();
								m_Data->PortalMesh->Box = true;
							}
							next->ProxyBox = m_Data->PortalMesh;
							next->BoundsMin = lower;
							next->BoundsMax = upper;
						}
					}
				}
				entry.Capture = next;
				dirty[input.Mode == AcousticGeometryMode::Dynamic ? 1 : 0] = true;
			}
			entry.Table = table;
			entry.AssetGeneration = generation;
			entry.TableRevision = tables;
			entry.FromMaterial = fromMaterial;
		};
		for (auto handle : scene.m_Registry.view<TransformComponent, StaticMeshComponent>())
		{
			Entity entity{handle,&scene};
			const auto& mesh = entity.GetComponent<StaticMeshComponent>();
			const auto* collider = entity.TryGetComponent<MeshColliderComponent>();
			const auto* portal = entity.TryGetComponent<AudioPortalComponent>();
			if (!mesh.Visible || !mesh.StaticMesh || scene.IsInactive(handle) || (portal && portal->Enabled) ||
				(collider && collider->AcousticMotion == AcousticGeometryMode::Disabled))
				continue;
			AudioGeometryInput input;
			input.Entity = entity.GetUUID();
			input.Mesh = mesh.StaticMesh;
			input.Submesh = UINT32_MAX;
			input.Mode = collider ? collider->AcousticMotion : AcousticGeometryMode::Static;
			input.Transform = scene.GetWorldSpaceTransformMatrix(entity);
			const auto* surface = entity.TryGetComponent<AudioSurfaceComponent>();
			input.Material = surface ? surface->Material : collider ? collider->Acoustic : AcousticMaterial::Default;
			capture(entity, input, mesh.MaterialTable, !collider, !surface && (!collider || collider->AcousticFromMaterial));
		}
		for (auto handle : scene.m_Registry.view<TransformComponent, AudioPortalComponent>())
		{
			Entity entity{handle,&scene};
			const auto& portal = entity.GetComponent<AudioPortalComponent>();
			if (!portal.Enabled || scene.IsInactive(handle) || portal.Open == 1)
				continue;
			AudioGeometryInput input;
			input.Entity = entity.GetUUID();
			input.Portal = true;
			input.Mode = AcousticGeometryMode::Dynamic;
			input.Transform = scene.GetWorldSpaceTransformMatrix(entity);
			input.HalfExtents = portal.HalfExtents;
			input.Open = portal.Open;
			input.Material = portal.Material;
			capture(entity, input, {}, false, false);
		}
		std::erase_if(m_Data->Entries, [&](const auto& pair)
		{
			if (pair.second.Seen)
				return false;
			if (pair.second.Capture)
				dirty[pair.second.Capture->Description.Mode == AcousticGeometryMode::Dynamic ? 1 : 0] = true;
			return true;
		});
		// Old jobs/snapshots retain their own refs; retire an unused template only after
		// every captured owner has released it. No wait or worker-state read is needed.
		std::erase_if(m_Data->Meshes, [](const auto& pair) { return pair.second->GetRefCount() == 1; });
		m_Data->Active.clear();
		std::array<std::vector<Ref<MeshCapture>>, 2> captures;
		for (const auto& [id, entry] : m_Data->Entries)
		{
			m_Data->Active.push_back(id);
			const size_t layer = entry.Capture->Description.Mode == AcousticGeometryMode::Dynamic ? 1 : 0;
			if (dirty[layer])
				captures[layer].push_back(entry.Capture);
		}
		if (!m_Kernel.SetActiveInstances(m_Data->Active))
			return; // adapter reports the concrete error
		m_Data->Dirty = {dirty[0],dirty[1]};
		if (dirty[0] || dirty[1])
		{
			if (!m_Kernel.RequestGeometry(++m_Data->Revision, dirty[0] ? Builder(std::move(captures[0])) : AudioAcoustics::Builder{},
				dirty[1] ? Builder(std::move(captures[1])) : AudioAcoustics::Builder{}))
				return;
			m_Data->Dirty = {};
		}
		m_Data->SinceGeometryWalk = 0;
		m_Kernel.PollGeometry();
	}
	void SceneAudioAcoustics::Update(Scene& scene, float timestep, Soundwave::Position listener)
	{
		LUX_PROFILE_SCOPE_NOSTACK("SceneAudioAcoustics::Update");
		if (!m_Configured)
			return;
		if (std::isfinite(timestep) && timestep >= 0)
			m_Data->SinceGeometryWalk = std::min(m_Data->SinceGeometryWalk + timestep, m_Data->GeometryInterval);
		m_Sources.clear();
		for (auto handle : scene.m_Registry.view<TransformComponent, AudioSourceComponent>())
		{
			Entity entity{handle,&scene};
			const auto& source = entity.GetComponent<AudioSourceComponent>();
			if (source.Event.IsValid() && source.Enabled && !scene.IsInactive(handle) && !scene.IsAudioSourceCulled(entity.GetUUID()))
				m_Sources.push_back({entity.GetUUID(),Position(glm::vec3(scene.GetWorldSpaceTransformMatrix(entity)[3]))});
		}
		m_Zones.clear();
		for (const auto& zone : scene.m_AudioZoneInputs)
			if (zone.Enabled && zone.Volume.Valid)
				m_Zones.push_back({zone.ID, Position(glm::vec3(zone.Volume.Transform[3]))});
		if (!m_Kernel.Update(timestep, listener, m_Sources, m_Zones))
			return;
	}
	void SceneAudioAcoustics::Clear()
	{
		LUX_PROFILE_SCOPE_NOSTACK("SceneAudioAcoustics::Clear");
		m_Kernel.Clear();
		m_Kernel.SetReverbBackend(nullptr); // GPU buffers retire with the scene's acoustics
		m_Data->Entries.clear();
		m_Data->Meshes.clear();
		m_Data->PortalMesh = nullptr;
		m_Data->Active.clear();
		m_Data->Revision = 0;
		m_Data->SinceGeometryWalk = 0;
		m_Data->Dirty = {true,true};
		m_Sources.clear();
		m_Zones.clear();
		m_Configured = false;
	}
}
