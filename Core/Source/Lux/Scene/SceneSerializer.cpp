// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "Lux/Renderer/RayTracing/PathTraceQuality.h"
#include "Lux/Utilities/FileSystem.h"
#include "SceneSerializer.h"
#include "Lux/Project/FormatVersion.h"
#include "Lux/Scene/Tilemap.h"

#include "Components.h"
#include "Entity.h"
#include "Prefab.h"

#include "Lux/Asset/AssetManager.h"
#include "Lux/Asset/AssetReference.h"
#include "Lux/Audio/AudioEventRefSerializer.h"
#include "Lux/Project/Project.h"
#include "Lux/Renderer/MaterialAsset.h"
#include "Lux/Renderer/Mesh.h"
#include "Lux/Terrain/Terrain.h"
#include "Lux/Terrain/TerrainRecipe.h"
#include "Lux/Terrain/WorldMap.h"
#include "Lux/Scripting/ScriptEngine.h"
#include "Lux/Core/Hash.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string_view>

#include "Lux/Serialization/Yaml.h"

namespace Lux {

	static constexpr const char* CloudLayerKeys[] = { "Low", "Middle", "High" };

	static void WriteVolumeMaterial(Yaml::Writer& out, const VolumeMaterial& material)
	{
		out << Yaml::Key << "Material" << Yaml::Value << Yaml::BeginMap;
		out << Yaml::Key << "DensityScale" << Yaml::Value << material.DensityScale;
		out << Yaml::Key << "ScatteringColor" << Yaml::Value << material.ScatteringColor;
		out << Yaml::Key << "ScatteringStrength" << Yaml::Value << material.ScatteringStrength;
		out << Yaml::Key << "AbsorptionColor" << Yaml::Value << material.AbsorptionColor;
		out << Yaml::Key << "AbsorptionStrength" << Yaml::Value << material.AbsorptionStrength;
		out << Yaml::Key << "Anisotropy" << Yaml::Value << material.Anisotropy;
		out << Yaml::Key << "Emission" << Yaml::Value << material.Emission;
		out << Yaml::EndMap;
	}

	static void ReadVolumeMaterial(const Yaml::Node& node, VolumeMaterial& material)
	{
		if (!node)
			return;
		material.DensityScale = node["DensityScale"].as<float>(material.DensityScale);
		material.ScatteringColor = node["ScatteringColor"].as<glm::vec3>(material.ScatteringColor);
		material.ScatteringStrength = node["ScatteringStrength"].as<float>(material.ScatteringStrength);
		material.AbsorptionColor = node["AbsorptionColor"].as<glm::vec3>(material.AbsorptionColor);
		material.AbsorptionStrength = node["AbsorptionStrength"].as<float>(material.AbsorptionStrength);
		material.Anisotropy = node["Anisotropy"].as<float>(material.Anisotropy);
		material.Emission = node["Emission"].as<glm::vec3>(material.Emission);
	}

	namespace {

		static void SerializeMaterialTable(Yaml::Writer& out, const Ref<MaterialTable>& materialTable)
		{
			out << Yaml::Key << "MaterialTable" << Yaml::Value << Yaml::BeginMap;
			if (materialTable)
			{
				for (const auto& [index, handle] : materialTable->GetMaterials())
					{
					out << Yaml::Key << index << Yaml::Value;
					AssetReference::WriteValue(out, handle);
				}
			}
			out << Yaml::EndMap;
		}

		static Ref<MaterialTable> DeserializeMaterialTable(const Yaml::Node& materialTableNode)
		{
			Ref<MaterialTable> materialTable = Ref<MaterialTable>::Create();
			if (!materialTableNode || !materialTableNode.IsMap())
				return materialTable;

			uint32_t materialCount = 0;
			for (auto material : materialTableNode)
			{
				const uint32_t index = material.first.as<uint32_t>();
				const AssetHandle handle = AssetReference::ReadValue(material.second);
				materialTable->SetMaterial(index, handle);
				materialCount = std::max(materialCount, index + 1);
			}
			materialTable->SetMaterialCount(std::max(materialCount, materialTable->GetMaterialCount()));
			return materialTable;
		}

		// One "StoredFields" entry, from a FieldStorage (live while playing) or from a StoredField
		// kept for a script the loaded assembly lacks.
		template<typename TField>
		static void SerializeStoredField(Yaml::Writer& out, uint32_t fieldID, const TField& field)
		{
			out << Yaml::BeginMap;
			out << Yaml::Key << "ID" << Yaml::Value << fieldID;
			out << Yaml::Key << "Name" << Yaml::Value << std::string(field.GetName());
			out << Yaml::Key << "Type" << Yaml::Value << DataTypeToString(field.GetType());

			if (field.IsArray())
			{
				// Arrays serialize as a raw byte sequence to stay lossless.
				out << Yaml::Key << "Array" << Yaml::Value << true;
				out << Yaml::Key << "Data" << Yaml::Value << Yaml::Flow << Yaml::BeginSeq;
				const Buffer& buf = field.ValueBuffer();
				for (uint64_t i = 0; i < buf.Size; i++)
					out << static_cast<uint32_t>(static_cast<const uint8_t*>(buf.Data)[i]);
				out << Yaml::EndSeq;
			}
			else
			{
				out << Yaml::Key << "Data" << Yaml::Value;
				switch (field.GetType())
				{
					case DataType::SByte:      out << static_cast<int32_t>(field.template GetValue<int8_t>()); break;
					case DataType::Byte:       out << static_cast<uint32_t>(field.template GetValue<uint8_t>()); break;
					case DataType::Short:      out << field.template GetValue<int16_t>(); break;
					case DataType::UShort:     out << field.template GetValue<uint16_t>(); break;
					case DataType::Int:        out << field.template GetValue<int32_t>(); break;
					case DataType::UInt:       out << field.template GetValue<uint32_t>(); break;
					case DataType::Long:       out << field.template GetValue<int64_t>(); break;
					case DataType::ULong:      out << field.template GetValue<uint64_t>(); break;
					case DataType::Float:      out << field.template GetValue<float>(); break;
					case DataType::Double:     out << field.template GetValue<double>(); break;
					case DataType::Vector2:    out << field.template GetValue<glm::vec2>(); break;
					case DataType::Vector3:    out << field.template GetValue<glm::vec3>(); break;
					case DataType::Vector4:    out << field.template GetValue<glm::vec4>(); break;
					case DataType::Bool:       out << (field.template GetValue<uint32_t>() != 0); break;
					case DataType::Entity:     out << field.template GetValue<uint64_t>(); break;
					default:                   AssetReference::WriteValue(out, AssetHandle(field.template GetValue<uint64_t>())); break; // asset-refs
				}
			}
			out << Yaml::EndMap;
		}

		template<typename T>
		static void SetStoredFieldValue(StoredField& field, const T& value)
		{
			field.Value.resize(sizeof(T));
			std::memcpy(field.Value.data(), &value, sizeof(T));
		}

		// Reads a "StoredFields" list without script metadata, so it can be kept when the script
		// does not resolve.
		static std::vector<StoredField> DeserializeStoredFields(const Yaml::Node& storedFields)
		{
			std::vector<StoredField> fields;
			if (!storedFields)
				return fields;

			for (const auto sf : storedFields)
			{
				StoredField& field = fields.emplace_back();
				field.ID = sf["ID"].as<uint32_t>(0);
				field.Name = sf["Name"].as<std::string>("");
				field.Type = DataTypeFromString(sf["Type"].as<std::string>("Float"));
				field.Array = sf["Array"] && sf["Array"].as<bool>(false);

				const auto dataNode = sf["Data"];
				if (field.Array)
				{
					field.Value.resize(dataNode.size());
					for (size_t i = 0; i < field.Value.size(); i++)
						field.Value[i] = static_cast<std::byte>(dataNode[i].as<uint32_t>(0));
					continue;
				}

				switch (field.Type)
				{
					case DataType::SByte:   SetStoredFieldValue(field, static_cast<int8_t>(dataNode.as<int32_t>(0))); break;
					case DataType::Byte:    SetStoredFieldValue(field, static_cast<uint8_t>(dataNode.as<uint32_t>(0))); break;
					case DataType::Short:   SetStoredFieldValue(field, dataNode.as<int16_t>(0)); break;
					case DataType::UShort:  SetStoredFieldValue(field, dataNode.as<uint16_t>(0)); break;
					case DataType::Int:     SetStoredFieldValue(field, dataNode.as<int32_t>(0)); break;
					case DataType::UInt:    SetStoredFieldValue(field, dataNode.as<uint32_t>(0)); break;
					case DataType::Long:    SetStoredFieldValue(field, dataNode.as<int64_t>(0)); break;
					case DataType::ULong:   SetStoredFieldValue(field, dataNode.as<uint64_t>(0)); break;
					case DataType::Float:   SetStoredFieldValue(field, dataNode.as<float>(0.0f)); break;
					case DataType::Double:  SetStoredFieldValue(field, dataNode.as<double>(0.0)); break;
					case DataType::Vector2: SetStoredFieldValue(field, dataNode.as<glm::vec2>(glm::vec2(0.0f))); break;
					case DataType::Vector3: SetStoredFieldValue(field, dataNode.as<glm::vec3>(glm::vec3(0.0f))); break;
					case DataType::Vector4: SetStoredFieldValue(field, dataNode.as<glm::vec4>(glm::vec4(0.0f))); break;
					case DataType::Bool:    SetStoredFieldValue(field, uint32_t{ dataNode.as<bool>(false) ? 1u : 0u }); break;
					case DataType::Entity:  SetStoredFieldValue(field, dataNode.as<uint64_t>(0)); break;
					default:                SetStoredFieldValue(field, static_cast<uint64_t>(AssetReference::ReadValue(dataNode))); break; // asset-refs
				}
			}

			return fields;
		}

		static bool ContainsLegacyOrDeferredSceneData(const Yaml::Node& entity)
		{
			if (entity["RelationshipComponent"])
				return true;

			if (auto transform = entity["TransformComponent"])
			{
				if (transform["Translation"])
					return true;
			}

			if (auto prefab = entity["PrefabComponent"])
			{
				if (prefab["PrefabID"] || prefab["EntityID"])
					return true;
			}

			if (auto meshTag = entity["MeshTagComponent"])
			{
				if (meshTag["MeshName"])
					return true;
			}

			if (auto staticMesh = entity["StaticMeshComponent"])
			{
				if (staticMesh["Mesh"] || staticMesh["CastShadows"])
					return true;
			}

			// AudioSourceComponent/AudioListenerComponent used to be unimplemented (silently dropped
			// on load), so their mere presence was a legacy/incompatible-schema signal; now that
			// both round-trip through Serialize/DeserializeEntities, that's no longer true - only
			// the top-level "AudioData" key (an older, different shape) and AnimationComponent
			// remain genuinely unsupported.
			return entity["AudioData"] || entity["AnimationComponent"];
		}

		static std::string GetEntityNameForLog(const Yaml::Node& entity, size_t entityIndex)
		{
			try
			{
				if (auto tag = entity["TagComponent"])
					return tag["Tag"].as<std::string>("Entity");
			}
			catch (const Yaml::Exception&)
			{
			}

			return "entity index " + std::to_string(entityIndex);
		}

		static AssetHandle GetSerializableStaticMeshHandle(AssetHandle handle)
		{
			if (!handle || !Project::GetAssetManager() || !AssetManager::IsMemoryAsset(handle))
				return handle;

			Ref<Asset> asset = AssetManager::GetMemoryAsset(handle);
			if (!asset || asset->GetAssetType() != AssetType::StaticMesh)
				return handle;

			const AssetHandle meshSourceHandle = asset.As<StaticMesh>()->GetMeshSource();
			if (meshSourceHandle && !AssetManager::IsMemoryAsset(meshSourceHandle) && AssetManager::GetAssetType(meshSourceHandle) == AssetType::MeshSource)
				return meshSourceHandle;

			return handle;
		}

		static AssetHandle GetDefaultPrimitiveMeshSourceHandle(std::string_view primitiveName)
		{
			const char* filename = nullptr;
			if (primitiveName == "Capsule")
				filename = "Capsule.gltf";
			else if (primitiveName == "Cone")
				filename = "Cone.gltf";
			else if (primitiveName == "Cube")
				filename = "Cube.gltf";
			else if (primitiveName == "Cylinder")
				filename = "Cylinder.gltf";
			else if (primitiveName == "Plane")
				filename = "Plane.gltf";
			else if (primitiveName == "Sphere")
				filename = "Sphere.gltf";
			else if (primitiveName == "Torus")
				filename = "Torus.gltf";

			if (!filename)
				return 0;

			Ref<EditorAssetManager> editorAssetManager = Project::GetEditorAssetManager();
			if (!editorAssetManager)
				return 0;

			const std::filesystem::path relativePath = std::filesystem::path("Meshes") / "Source" / "Default" / filename;
			AssetHandle handle = editorAssetManager->GetAssetHandleFromFilePath(relativePath);
			if (!handle || AssetManager::GetAssetType(handle) != AssetType::MeshSource)
				return 0;

			return handle;
		}

		static AssetHandle GetDeserializedStaticMeshHandle(const Yaml::Node& staticMesh, Entity entity)
		{
			AssetHandle handle = AssetReference::ReadValue(staticMesh["AssetID"]);
			if (!handle || !Project::GetAssetManager() || AssetManager::IsAssetHandleValid(handle))
				return handle;

			const std::string& entityName = entity.GetComponent<TagComponent>().Tag;
			if (AssetHandle defaultPrimitive = GetDefaultPrimitiveMeshSourceHandle(entityName))
				return defaultPrimitive;

			return handle;
		}

		static void WriteParticleSettings(Yaml::Writer& out, const Particles::Settings& s)
		{
			using namespace Particles;
			const auto range = [&out](const char* key, const Range& r)
			{
				out << Yaml::Key << key << Yaml::Value << Yaml::Flow << Yaml::BeginSeq << r.Min << r.Max << Yaml::EndSeq;
			};
			out << Yaml::Key << "Looping" << Yaml::Value << s.Looping;
			out << Yaml::Key << "Duration" << Yaml::Value << s.Duration;
			out << Yaml::Key << "Prewarm" << Yaml::Value << s.Prewarm;
			out << Yaml::Key << "Rate" << Yaml::Value << s.Rate;
			out << Yaml::Key << "MaxParticles" << Yaml::Value << s.MaxParticles;
			if (s.BurstCount > 0)
			{
				out << Yaml::Key << "Bursts" << Yaml::Value << Yaml::BeginSeq;
				for (uint32_t i = 0; i < std::min(s.BurstCount, Settings::MaxBursts); i++)
					out << Yaml::Flow << Yaml::BeginSeq << s.Bursts[i].Time << (int)s.Bursts[i].Count << (int)s.Bursts[i].Cycles << s.Bursts[i].Interval << Yaml::EndSeq;
				out << Yaml::EndSeq;
			}
			range("Lifetime", s.Lifetime);
			range("Speed", s.Speed);
			range("Size", s.Size);
			range("Rotation", s.Rotation);
			range("AngularVelocity", s.AngularVelocity);
			out << Yaml::Key << "Shape" << Yaml::Value << (int)s.EmitShape;
			out << Yaml::Key << "ConeAngle" << Yaml::Value << s.ConeAngle;
			out << Yaml::Key << "Radius" << Yaml::Value << s.Radius;
			out << Yaml::Key << "BoxSize" << Yaml::Value << s.BoxSize;
			out << Yaml::Key << "Gravity" << Yaml::Value << s.Gravity;
			out << Yaml::Key << "Drag" << Yaml::Value << s.Drag;
			out << Yaml::Key << "Collision" << Yaml::Value << s.Collision;
			out << Yaml::Key << "Bounce" << Yaml::Value << s.Bounce;
			out << Yaml::Key << "Friction" << Yaml::Value << s.Friction;
			out << Yaml::Key << "Mass" << Yaml::Value << s.Mass;
			out << Yaml::Key << "Wind" << Yaml::Value << s.Wind;
			out << Yaml::Key << "Attraction" << Yaml::Value << s.Attraction;
			out << Yaml::Key << "AttractorOffset" << Yaml::Value << s.AttractorOffset;
			out << Yaml::Key << "WorldSpace" << Yaml::Value << s.WorldSpace;
			out << Yaml::Key << "StartColor" << Yaml::Value << s.StartColor;
			out << Yaml::Key << "ColorOverLife" << Yaml::Value << Yaml::BeginSeq;
			for (uint32_t i = 0; i < s.ColorOverLife.Count; i++)
			{
				const Gradient::Key& k = s.ColorOverLife.Keys[i];
				out << Yaml::Flow << Yaml::BeginSeq << k.T << k.Color.r << k.Color.g << k.Color.b << k.Color.a << Yaml::EndSeq;
			}
			out << Yaml::EndSeq;
			const auto curve = [&out](const char* key, const Curve& c)
			{
				out << Yaml::Key << key << Yaml::Value << Yaml::BeginSeq;
				for (uint32_t i = 0; i < c.Count; i++)
					out << Yaml::Flow << Yaml::BeginSeq << c.Keys[i].T << c.Keys[i].Value << Yaml::EndSeq;
				out << Yaml::EndSeq;
			};
			curve("SizeOverLife", s.SizeOverLife);
			curve("SpeedOverLife", s.SpeedOverLife);
			out << Yaml::Key << "TilesX" << Yaml::Value << s.TilesX;
			out << Yaml::Key << "TilesY" << Yaml::Value << s.TilesY;
			out << Yaml::Key << "FrameMode" << Yaml::Value << (int)s.Frames;
			out << Yaml::Key << "FrameCycles" << Yaml::Value << s.FrameCycles;
			out << Yaml::Key << "Blend" << Yaml::Value << (int)s.BlendMode;
			out << Yaml::Key << "SoftDistance" << Yaml::Value << s.SoftDistance;
		out << Yaml::Key << "TrailLength" << Yaml::Value << s.TrailLength;
			out << Yaml::Key << "RenderMode" << Yaml::Value << (int)s.Mode;
			out << Yaml::Key << "MeshRoughness" << Yaml::Value << s.MeshRoughness;
			out << Yaml::Key << "MeshMetalness" << Yaml::Value << s.MeshMetalness;
		}

		static void ReadParticleSettings(const Yaml::Node& node, Particles::Settings& s)
		{
			using namespace Particles;
			const auto range = [&node](const char* key, Range& r)
			{
				if (const auto n = node[key]; n && n.IsSequence() && n.size() >= 2)
				{
					std::vector<float> v;
					for (const auto& item : n)
						v.push_back(item.as<float>(0.0f));
					r = { v[0], v[1] };
				}
			};
			s.Looping = node["Looping"].as<bool>(true);
			s.Duration = node["Duration"].as<float>(5.0f);
			s.Prewarm = node["Prewarm"].as<bool>(false);
			s.Rate = node["Rate"].as<float>(20.0f);
			s.MaxParticles = node["MaxParticles"].as<uint32_t>(1000);
			s.BurstCount = 0;
			if (const auto bursts = node["Bursts"]; bursts && bursts.IsSequence())
			{
				for (const auto& entry : bursts)
				{
					if (s.BurstCount >= Settings::MaxBursts || !entry.IsSequence() || entry.size() < 4)
						break;
					std::vector<float> v;
					for (const auto& item : entry)
						v.push_back(item.as<float>(0.0f));
					s.Bursts[s.BurstCount++] = { v[0], (uint16_t)v[1], (uint16_t)v[2], v[3] };
				}
			}
			range("Lifetime", s.Lifetime);
			range("Speed", s.Speed);
			range("Size", s.Size);
			range("Rotation", s.Rotation);
			range("AngularVelocity", s.AngularVelocity);
			s.EmitShape = (Shape)node["Shape"].as<int>((int)Shape::Cone);
			s.ConeAngle = node["ConeAngle"].as<float>(25.0f);
			s.Radius = node["Radius"].as<float>(0.0f);
			s.BoxSize = node["BoxSize"].as<glm::vec3>(glm::vec3(1.0f));
			s.Gravity = node["Gravity"].as<glm::vec3>(glm::vec3(0.0f, -9.81f, 0.0f));
			s.Drag = node["Drag"].as<float>(0.0f);
			s.Collision = node["Collision"].as<bool>(false);
			s.Bounce = node["Bounce"].as<float>(0.4f);
			s.Friction = node["Friction"].as<float>(0.0f);
			s.Mass = node["Mass"].as<float>(1.0f);
			s.Wind = node["Wind"].as<glm::vec3>(glm::vec3(0.0f));
			s.Attraction = node["Attraction"].as<float>(0.0f);
			s.AttractorOffset = node["AttractorOffset"].as<glm::vec3>(glm::vec3(0.0f));
			s.WorldSpace = node["WorldSpace"].as<bool>(true);
			s.StartColor = node["StartColor"].as<glm::vec4>(glm::vec4(1.0f));
			if (const auto n = node["ColorOverLife"]; n && n.IsSequence())
			{
				Gradient g;
				g.Count = 0;
				for (const auto& entry : n)
				{
					if (g.Count >= Gradient::MaxKeys || !entry.IsSequence() || entry.size() < 5)
						break;
					std::vector<float> v;
					for (const auto& item : entry)
						v.push_back(item.as<float>(0.0f));
					g.Keys[g.Count++] = { v[0], glm::vec4(v[1], v[2], v[3], v[4]) };
				}
				if (g.Count > 0)
					s.ColorOverLife = g;
			}
			const auto curve = [&node](const char* key, Curve& c)
			{
				if (const auto n = node[key]; n && n.IsSequence())
				{
					Curve parsed;
					parsed.Count = 0;
					for (const auto& entry : n)
					{
						if (parsed.Count >= Curve::MaxKeys || !entry.IsSequence() || entry.size() < 2)
							break;
						std::vector<float> v;
						for (const auto& item : entry)
							v.push_back(item.as<float>(0.0f));
						parsed.Keys[parsed.Count++] = { v[0], v[1] };
					}
					if (parsed.Count > 0)
						c = parsed;
				}
			};
			curve("SizeOverLife", s.SizeOverLife);
			curve("SpeedOverLife", s.SpeedOverLife);
			s.TilesX = std::max(1u, node["TilesX"].as<uint32_t>(1));
			s.TilesY = std::max(1u, node["TilesY"].as<uint32_t>(1));
			s.Frames = (FrameMode)node["FrameMode"].as<int>((int)FrameMode::OverLife);
			s.FrameCycles = node["FrameCycles"].as<float>(1.0f);
			s.BlendMode = (Blend)node["Blend"].as<int>((int)Blend::Alpha);
			s.SoftDistance = node["SoftDistance"].as<float>(0.5f);
		s.TrailLength = node["TrailLength"].as<float>(0.0f);
			s.Mode = (RenderMode)node["RenderMode"].as<int>((int)RenderMode::Billboard3D);
			s.MeshRoughness = node["MeshRoughness"].as<float>(0.6f);
			s.MeshMetalness = node["MeshMetalness"].as<float>(0.0f);
		}

		static void SerializeEntity(Yaml::Writer& out, Entity entity)
		{
			LUX_CORE_ASSERT(entity.HasComponent<IDComponent>());

			out << Yaml::BeginMap;
			out << Yaml::Key << "Entity" << Yaml::Value << entity.GetUUID();

			if (entity.HasComponent<TagComponent>())
			{
				out << Yaml::Key << "TagComponent";
				out << Yaml::BeginMap;
				const auto& tagComponent = entity.GetComponent<TagComponent>();
				out << Yaml::Key << "Tag" << Yaml::Value << tagComponent.Tag;
				// Only emitted when set, so existing scenes stay byte-identical.
				if (tagComponent.Locked)
					out << Yaml::Key << "Locked" << Yaml::Value << tagComponent.Locked;
				if (tagComponent.LabelColor != 0)
					out << Yaml::Key << "LabelColor" << Yaml::Value << tagComponent.LabelColor;
				if (!tagComponent.Active)
					out << Yaml::Key << "Active" << Yaml::Value << tagComponent.Active;
				if (!tagComponent.UserTag.empty())
					out << Yaml::Key << "UserTag" << Yaml::Value << tagComponent.UserTag;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<FolderComponent>())
				out << Yaml::Key << "Folder" << Yaml::Value << true;

			if (entity.HasComponent<RelationshipComponent>())
			{
				const auto& relationship = entity.GetComponent<RelationshipComponent>();
				out << Yaml::Key << "Parent" << Yaml::Value << relationship.ParentHandle;
				out << Yaml::Key << "Children" << Yaml::Value << Yaml::BeginSeq;
				for (UUID child : relationship.Children)
				{
					out << Yaml::BeginMap;
					out << Yaml::Key << "Handle" << Yaml::Value << child;
					out << Yaml::EndMap;
				}
				out << Yaml::EndSeq;
			}

			if (entity.HasComponent<PrefabComponent>())
			{
				const auto& prefab = entity.GetComponent<PrefabComponent>();
				out << Yaml::Key << "PrefabComponent";
				out << Yaml::BeginMap;
				out << Yaml::Key << "Prefab" << Yaml::Value;
				AssetReference::WriteValue(out, prefab.PrefabID);
				out << Yaml::Key << "Entity" << Yaml::Value << prefab.EntityID;
				if (prefab.Tracked)
					out << Yaml::Key << "Tracked" << Yaml::Value << true;
				for (const auto& [key, ids] : { std::pair{ "Removed", &prefab.RemovedEntities }, std::pair{ "Reparented", &prefab.ReparentedEntities } })
				{
					if (ids->empty())
						continue;
					out << Yaml::Key << key << Yaml::Value << Yaml::BeginSeq;
					for (UUID id : *ids)
						out << (uint64_t)id;
					out << Yaml::EndSeq;
				}
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<TransformComponent>())
			{
				const auto& transform = entity.GetComponent<TransformComponent>();
				out << Yaml::Key << "TransformComponent";
				out << Yaml::BeginMap;
				out << Yaml::Key << "Position" << Yaml::Value << transform.Translation;
				out << Yaml::Key << "Rotation" << Yaml::Value << transform.GetRotationEuler();
				out << Yaml::Key << "Scale" << Yaml::Value << transform.Scale;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<NativeScriptComponent>())
			{
				const auto& script = entity.GetComponent<NativeScriptComponent>();
				out << Yaml::Key << "NativeScriptComponent" << Yaml::BeginMap;
				out << Yaml::Key << "ScriptName" << Yaml::Value << script.ScriptName;
				out << Yaml::Key << "Enabled" << Yaml::Value << script.Enabled;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<ScriptComponent>())
			{
				const auto& script = entity.GetComponent<ScriptComponent>();
				out << Yaml::Key << "ScriptComponent";
				out << Yaml::BeginMap;
				if (!script.Enabled) // only emitted when off, so existing scenes stay byte-identical
					out << Yaml::Key << "Enabled" << Yaml::Value << script.Enabled;
				out << Yaml::Key << "ClassName" << Yaml::Value << script.ClassName;
				out << Yaml::Key << "ScriptID" << Yaml::Value << (uint64_t)script.ScriptID;

				// Per-entity field values (owned by the Scene). A script missing from the loaded assembly
				// has no FieldStorage; the values read for it are written back unchanged.
				const ScriptStorage& storage = entity.GetScene()->GetScriptStorage();
				const UUID entityID = entity.GetUUID();
				auto storageIt = storage.EntityStorage.find(entityID);
				if (storageIt != storage.EntityStorage.end() && storageIt->second.ScriptID == script.ScriptID)
				{
					if (!storageIt->second.Fields.empty())
					{
						// By ID, so equal values always write equal text (undo snapshot diffs, prefab
						// override detection) whatever order the map holds them in.
						std::vector<std::pair<uint32_t, const FieldStorage*>> fields;
						fields.reserve(storageIt->second.Fields.size());
						for (const auto& [fieldID, fieldStorage] : storageIt->second.Fields)
							fields.emplace_back(fieldID, &fieldStorage);
						std::sort(fields.begin(), fields.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

						out << Yaml::Key << "StoredFields" << Yaml::Value << Yaml::BeginSeq;
						for (const auto& [fieldID, fieldStorage] : fields)
							SerializeStoredField(out, fieldID, *fieldStorage);
						out << Yaml::EndSeq;
					}
				}
				else if (const UnresolvedScriptStorage* unresolved = storage.FindUnresolvedStorage(script.ScriptID, entityID);
					unresolved && !unresolved->Fields.empty())
				{
					out << Yaml::Key << "StoredFields" << Yaml::Value << Yaml::BeginSeq;
					for (const StoredField& field : unresolved->Fields)
						SerializeStoredField(out, field.ID, field);
					out << Yaml::EndSeq;
				}

				out << Yaml::EndMap;
			}

			if (entity.HasComponent<MeshComponent>())
			{
				out << Yaml::Key << "MeshComponent";
				out << Yaml::BeginMap;
				out << Yaml::Key << "AssetID" << Yaml::Value;
				AssetReference::WriteValue(out, entity.GetComponent<MeshComponent>().Mesh);
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<MeshTagComponent>())
			{
				out << Yaml::Key << "MeshTagComponent";
				out << Yaml::BeginMap;
				out << Yaml::Key << "EntityID" << Yaml::Value << entity.GetComponent<MeshTagComponent>().MeshEntity;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<SubmeshComponent>())
			{
				const auto& submesh = entity.GetComponent<SubmeshComponent>();
				out << Yaml::Key << "SubmeshComponent";
				out << Yaml::BeginMap;
				out << Yaml::Key << "AssetID" << Yaml::Value;
				AssetReference::WriteValue(out, submesh.Mesh);
				out << Yaml::Key << "SubmeshIndex" << Yaml::Value << submesh.SubmeshIndex;
				SerializeMaterialTable(out, submesh.MaterialTable);
				out << Yaml::Key << "Visible" << Yaml::Value << submesh.Visible;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<StaticMeshComponent>())
			{
				const auto& staticMesh = entity.GetComponent<StaticMeshComponent>();
				out << Yaml::Key << "StaticMeshComponent";
				out << Yaml::BeginMap;
				out << Yaml::Key << "AssetID" << Yaml::Value;
				AssetReference::WriteValue(out, GetSerializableStaticMeshHandle(staticMesh.StaticMesh));
				SerializeMaterialTable(out, staticMesh.MaterialTable);
				out << Yaml::Key << "Visible" << Yaml::Value << staticMesh.Visible;
				if (staticMesh.MaxDrawDistance > 0.0f)
					out << Yaml::Key << "MaxDrawDistance" << Yaml::Value << staticMesh.MaxDrawDistance;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<SkeletonComponent>())
			{
				const auto& skeleton = entity.GetComponent<SkeletonComponent>();
				out << Yaml::Key << "SkeletonComponent";
				out << Yaml::BeginMap;
				out << Yaml::Key << "AssetID" << Yaml::Value;
				AssetReference::WriteValue(out, skeleton.SkeletonAsset);
				if (!skeleton.Enabled)
					out << Yaml::Key << "Enabled" << Yaml::Value << false;
				if (!skeleton.DebugBone.empty())
					out << Yaml::Key << "DebugBone" << Yaml::Value << skeleton.DebugBone;
				if (skeleton.DebugBendDegrees != 0.0f)
					out << Yaml::Key << "DebugBendDegrees" << Yaml::Value << skeleton.DebugBendDegrees;
				if (skeleton.Clip)
				{
					out << Yaml::Key << "Clip" << Yaml::Value;
					AssetReference::WriteValue(out, skeleton.Clip);
				}
				if (skeleton.Graph)
				{
					out << Yaml::Key << "Graph" << Yaml::Value;
					AssetReference::WriteValue(out, skeleton.Graph);
				}
				if (skeleton.StartTime != 0.0f)
					out << Yaml::Key << "StartTime" << Yaml::Value << skeleton.StartTime;
				if (skeleton.Speed != 1.0f)
					out << Yaml::Key << "Speed" << Yaml::Value << skeleton.Speed;
				if (!skeleton.Loop)
					out << Yaml::Key << "Loop" << Yaml::Value << false;
				if (!skeleton.PlayOnStart)
					out << Yaml::Key << "PlayOnStart" << Yaml::Value << false;
				if (skeleton.FadeSeconds != 0.25f)
					out << Yaml::Key << "FadeSeconds" << Yaml::Value << skeleton.FadeSeconds;
				if (skeleton.RootMotion)
					out << Yaml::Key << "RootMotion" << Yaml::Value << true;
				if (!skeleton.RootBone.empty())
					out << Yaml::Key << "RootBone" << Yaml::Value << skeleton.RootBone;
				if (skeleton.UpdateDistance > 0.0f)
					out << Yaml::Key << "UpdateDistance" << Yaml::Value << skeleton.UpdateDistance;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<CameraComponent>())
			{
				const auto& cameraComponent = entity.GetComponent<CameraComponent>();
				const SceneCamera& camera = cameraComponent.Camera;
				out << Yaml::Key << "CameraComponent";
				out << Yaml::BeginMap;
				out << Yaml::Key << "Camera" << Yaml::Value;
				out << Yaml::BeginMap;
				out << Yaml::Key << "ProjectionType" << Yaml::Value << (int)camera.GetProjectionType();
				out << Yaml::Key << "PerspectiveFOV" << Yaml::Value << camera.GetDegPerspectiveVerticalFOV();
				out << Yaml::Key << "PerspectiveNear" << Yaml::Value << camera.GetPerspectiveNearClip();
				out << Yaml::Key << "PerspectiveFar" << Yaml::Value << camera.GetPerspectiveFarClip();
				out << Yaml::Key << "OrthographicSize" << Yaml::Value << camera.GetOrthographicSize();
				out << Yaml::Key << "OrthographicNear" << Yaml::Value << camera.GetOrthographicNearClip();
				out << Yaml::Key << "OrthographicFar" << Yaml::Value << camera.GetOrthographicFarClip();
				if (camera.IsPixelPerfect())
				{
					out << Yaml::Key << "PixelPerfect" << Yaml::Value << true;
					out << Yaml::Key << "PixelsPerUnit" << Yaml::Value << camera.GetPixelsPerUnit();
					out << Yaml::Key << "ReferenceHeight" << Yaml::Value << camera.GetReferenceHeight();
				}
				out << Yaml::EndMap;
				out << Yaml::Key << "Primary" << Yaml::Value << cameraComponent.Primary;
				out << Yaml::Key << "FixedAspectRatio" << Yaml::Value << cameraComponent.FixedAspectRatio;
				if (cameraComponent.SolidBackground)
				{
					out << Yaml::Key << "SolidBackground" << Yaml::Value << true;
					out << Yaml::Key << "BackgroundColor" << Yaml::Value << cameraComponent.BackgroundColor;
				}
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<DirectionalLightComponent>())
			{
				const auto& light = entity.GetComponent<DirectionalLightComponent>();
				out << Yaml::Key << "DirectionalLightComponent";
				out << Yaml::BeginMap;
				if (!light.Enabled)
					out << Yaml::Key << "Enabled" << Yaml::Value << light.Enabled;
				out << Yaml::Key << "Intensity" << Yaml::Value << light.Intensity;
				out << Yaml::Key << "Radiance" << Yaml::Value << light.Radiance;
				out << Yaml::Key << "Unit" << Yaml::Value << static_cast<uint32_t>(light.Unit);
				out << Yaml::Key << "ColorTemperature" << Yaml::Value << light.ColorTemperature;
				out << Yaml::Key << "UseColorTemperature" << Yaml::Value << light.UseColorTemperature;
				out << Yaml::Key << "CastShadows" << Yaml::Value << light.CastShadows;
				out << Yaml::Key << "SoftShadows" << Yaml::Value << light.SoftShadows;
				out << Yaml::Key << "LightSize" << Yaml::Value << light.LightSize;
				out << Yaml::Key << "ShadowAmount" << Yaml::Value << light.ShadowAmount;
				out << Yaml::Key << "ShadowDistance" << Yaml::Value << light.ShadowDistance;
				out << Yaml::Key << "ShadowResolutionTier" << Yaml::Value << light.ShadowResolutionTier;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<PointLightComponent>())
			{
				const auto& light = entity.GetComponent<PointLightComponent>();
				out << Yaml::Key << "PointLightComponent";
				out << Yaml::BeginMap;
				if (light.MaxDrawDistance > 0.0f)
					out << Yaml::Key << "MaxDrawDistance" << Yaml::Value << light.MaxDrawDistance;
				if (!light.Enabled)
					out << Yaml::Key << "Enabled" << Yaml::Value << light.Enabled;
				out << Yaml::Key << "Radiance" << Yaml::Value << light.Radiance;
				out << Yaml::Key << "Intensity" << Yaml::Value << light.Intensity;
				out << Yaml::Key << "Unit" << Yaml::Value << static_cast<uint32_t>(light.Unit);
				out << Yaml::Key << "ColorTemperature" << Yaml::Value << light.ColorTemperature;
				out << Yaml::Key << "UseColorTemperature" << Yaml::Value << light.UseColorTemperature;
				out << Yaml::Key << "CastShadows" << Yaml::Value << light.CastsShadows;
				out << Yaml::Key << "SoftShadows" << Yaml::Value << light.SoftShadows;
				out << Yaml::Key << "MinRadius" << Yaml::Value << light.MinRadius;
				out << Yaml::Key << "Radius" << Yaml::Value << light.Radius;
				out << Yaml::Key << "LightSize" << Yaml::Value << light.LightSize;
				out << Yaml::Key << "Falloff" << Yaml::Value << light.Falloff;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<SpotLightComponent>())
			{
				const auto& light = entity.GetComponent<SpotLightComponent>();
				out << Yaml::Key << "SpotLightComponent";
				out << Yaml::BeginMap;
				if (light.MaxDrawDistance > 0.0f)
					out << Yaml::Key << "MaxDrawDistance" << Yaml::Value << light.MaxDrawDistance;
				if (!light.Enabled)
					out << Yaml::Key << "Enabled" << Yaml::Value << light.Enabled;
				out << Yaml::Key << "Radiance" << Yaml::Value << light.Radiance;
				out << Yaml::Key << "Angle" << Yaml::Value << light.Angle;
				out << Yaml::Key << "AngleAttenuation" << Yaml::Value << light.AngleAttenuation;
				out << Yaml::Key << "CastsShadows" << Yaml::Value << light.CastsShadows;
				out << Yaml::Key << "SoftShadows" << Yaml::Value << light.SoftShadows;
				out << Yaml::Key << "Falloff" << Yaml::Value << light.Falloff;
				out << Yaml::Key << "Intensity" << Yaml::Value << light.Intensity;
				out << Yaml::Key << "Unit" << Yaml::Value << static_cast<uint32_t>(light.Unit);
				out << Yaml::Key << "ColorTemperature" << Yaml::Value << light.ColorTemperature;
				out << Yaml::Key << "UseColorTemperature" << Yaml::Value << light.UseColorTemperature;
				out << Yaml::Key << "Range" << Yaml::Value << light.Range;
				out << Yaml::Key << "ShadowDistance" << Yaml::Value << light.ShadowDistance;
				out << Yaml::Key << "ShadowResolutionTier" << Yaml::Value << light.ShadowResolutionTier;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<AreaLightComponent>())
			{
				const auto& light = entity.GetComponent<AreaLightComponent>();
				out << Yaml::Key << "AreaLightComponent";
				out << Yaml::BeginMap;
				if (light.MaxDrawDistance > 0.0f)
					out << Yaml::Key << "MaxDrawDistance" << Yaml::Value << light.MaxDrawDistance;
				if (!light.Enabled)
					out << Yaml::Key << "Enabled" << Yaml::Value << light.Enabled;
				out << Yaml::Key << "Shape" << Yaml::Value << static_cast<uint32_t>(light.Shape);
				out << Yaml::Key << "Radiance" << Yaml::Value << light.Radiance;
				out << Yaml::Key << "Intensity" << Yaml::Value << light.Intensity;
				out << Yaml::Key << "Unit" << Yaml::Value << static_cast<uint32_t>(light.Unit);
				out << Yaml::Key << "ColorTemperature" << Yaml::Value << light.ColorTemperature;
				out << Yaml::Key << "UseColorTemperature" << Yaml::Value << light.UseColorTemperature;
				out << Yaml::Key << "Width" << Yaml::Value << light.Width;
				out << Yaml::Key << "Height" << Yaml::Value << light.Height;
				out << Yaml::Key << "Radius" << Yaml::Value << light.Radius;
				out << Yaml::Key << "Length" << Yaml::Value << light.Length;
				out << Yaml::Key << "TwoSided" << Yaml::Value << light.TwoSided;
				out << Yaml::Key << "Range" << Yaml::Value << light.Range;
				out << Yaml::Key << "CastsShadows" << Yaml::Value << light.CastsShadows;
				out << Yaml::Key << "SoftShadows" << Yaml::Value << light.SoftShadows;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<ReflectionProbeComponent>())
			{
				const auto& probe = entity.GetComponent<ReflectionProbeComponent>();
				out << Yaml::Key << "ReflectionProbeComponent";
				out << Yaml::BeginMap;
				out << Yaml::Key << "Enabled" << Yaml::Value << probe.Enabled;
				out << Yaml::Key << "Size" << Yaml::Value << probe.Size;
				out << Yaml::Key << "BlendDistance" << Yaml::Value << probe.BlendDistance;
				out << Yaml::Key << "Intensity" << Yaml::Value << probe.Intensity;
				out << Yaml::Key << "BakedEnvironment" << Yaml::Value;
				AssetReference::WriteValue(out, probe.BakedEnvironment);
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<WaterComponent>())
			{
				const auto& water = entity.GetComponent<WaterComponent>();
				out << Yaml::Key << "WaterComponent";
				out << Yaml::BeginMap;
				out << Yaml::Key << "Shape" << Yaml::Value << static_cast<uint32_t>(water.Shape);
				out << Yaml::Key << "Enabled" << Yaml::Value << water.Enabled;
				out << Yaml::Key << "Size" << Yaml::Value << water.Size;
				out << Yaml::Key << "RiverWidth" << Yaml::Value << water.RiverWidth;
				out << Yaml::Key << "FlowSpeed" << Yaml::Value << water.FlowSpeed;
				out << Yaml::Key << "Colour" << Yaml::Value << water.Colour;
				out << Yaml::Key << "Clarity" << Yaml::Value << water.Clarity;
				out << Yaml::Key << "WaveHeight" << Yaml::Value << water.WaveHeight;
				out << Yaml::Key << "WaveLength" << Yaml::Value << water.WaveLength;
				out << Yaml::Key << "WaveSpeed" << Yaml::Value << water.WaveSpeed;
				out << Yaml::Key << "WindDirection" << Yaml::Value << water.WindDirection;
				out << Yaml::Key << "Roughness" << Yaml::Value << water.Roughness;
				out << Yaml::Key << "ShoreFoam" << Yaml::Value << water.ShoreFoam;
				out << Yaml::Key << "CrestFoam" << Yaml::Value << water.CrestFoam;
				out << Yaml::Key << "Caustics" << Yaml::Value << water.Caustics;
				out << Yaml::Key << "Buoyancy" << Yaml::Value << water.Buoyancy;
				out << Yaml::Key << "Density" << Yaml::Value << water.Density;
				out << Yaml::Key << "Drag" << Yaml::Value << water.Drag;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<FogVolumeComponent>())
			{
				const auto& volume = entity.GetComponent<FogVolumeComponent>();
				out << Yaml::Key << "FogVolumeComponent";
				out << Yaml::BeginMap;
				out << Yaml::Key << "Enabled" << Yaml::Value << volume.Enabled;
				out << Yaml::Key << "Shape" << Yaml::Value << static_cast<uint32_t>(volume.Shape);
				out << Yaml::Key << "Blend" << Yaml::Value << static_cast<uint32_t>(volume.Blend);
				out << Yaml::Key << "Size" << Yaml::Value << volume.Size;
				out << Yaml::Key << "Albedo" << Yaml::Value << volume.Albedo;
				out << Yaml::Key << "Wind" << Yaml::Value << volume.Wind;
				out << Yaml::Key << "Density" << Yaml::Value << volume.Density;
				out << Yaml::Key << "Anisotropy" << Yaml::Value << volume.Anisotropy;
				out << Yaml::Key << "Softness" << Yaml::Value << volume.Softness;
				out << Yaml::Key << "AmbientIntensity" << Yaml::Value << volume.AmbientIntensity;
				out << Yaml::Key << "EmissiveIntensity" << Yaml::Value << volume.EmissiveIntensity;
				out << Yaml::Key << "NoiseStrength" << Yaml::Value << volume.NoiseStrength;
				out << Yaml::Key << "NoiseScale" << Yaml::Value << volume.NoiseScale;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<LightningComponent>())
			{
				const auto& lightning = entity.GetComponent<LightningComponent>();
				out << Yaml::Key << "LightningComponent";
				out << Yaml::BeginMap;
				out << Yaml::Key << "Enabled" << Yaml::Value << lightning.Enabled;
				out << Yaml::Key << "Colour" << Yaml::Value << lightning.Colour;
				out << Yaml::Key << "Intensity" << Yaml::Value << lightning.Intensity;
				out << Yaml::Key << "Radius" << Yaml::Value << lightning.Radius;
				out << Yaml::Key << "Interval" << Yaml::Value << lightning.Interval;
				out << Yaml::Key << "Duration" << Yaml::Value << lightning.Duration;
				out << Yaml::Key << "BoltLength" << Yaml::Value << lightning.BoltLength;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<DecalComponent>())
			{
				const auto& decal = entity.GetComponent<DecalComponent>();
				out << Yaml::Key << "DecalComponent";
				out << Yaml::BeginMap;
				if (decal.MaxDrawDistance > 0.0f)
					out << Yaml::Key << "MaxDrawDistance" << Yaml::Value << decal.MaxDrawDistance;
				out << Yaml::Key << "Enabled" << Yaml::Value << decal.Enabled;
				out << Yaml::Key << "Material" << Yaml::Value;
				AssetReference::WriteValue(out, decal.Material);
				out << Yaml::Key << "Size" << Yaml::Value << decal.Size;
				out << Yaml::Key << "Opacity" << Yaml::Value << decal.Opacity;
				out << Yaml::Key << "NormalStrength" << Yaml::Value << decal.NormalStrength;
				out << Yaml::Key << "AffectSurface" << Yaml::Value << decal.AffectSurface;
				out << Yaml::Key << "AngleLimit" << Yaml::Value << decal.AngleLimit;
				out << Yaml::Key << "SortOrder" << Yaml::Value << decal.SortOrder;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<VolumetricCloudComponent>())
			{
				const auto& cloud = entity.GetComponent<VolumetricCloudComponent>();
				out << Yaml::Key << "VolumetricCloudComponent";
				out << Yaml::BeginMap;
				if (!cloud.Enabled)
					out << Yaml::Key << "Enabled" << Yaml::Value << cloud.Enabled;
				out << Yaml::Key << "Seed" << Yaml::Value << cloud.Shape.Seed;
				out << Yaml::Key << "EllipsoidCount" << Yaml::Value << cloud.Shape.EllipsoidCount;
				out << Yaml::Key << "Extents" << Yaml::Value << cloud.Shape.Extents;
				out << Yaml::Key << "DropCoreEllipsoids" << Yaml::Value << cloud.Shape.DropCoreEllipsoids;
				out << Yaml::Key << "FluidSimulation" << Yaml::Value << cloud.Fluid.Enabled;
				out << Yaml::Key << "FluidGrowth" << Yaml::Value << cloud.Fluid.Growth;
				out << Yaml::Key << "FluidTurbulence" << Yaml::Value << cloud.Fluid.Turbulence;
				out << Yaml::Key << "Softness" << Yaml::Value << cloud.Softness;
				out << Yaml::Key << "Erosion" << Yaml::Value << cloud.Erosion;
				out << Yaml::Key << "NoiseScale" << Yaml::Value << cloud.NoiseScale;
				out << Yaml::Key << "Wind" << Yaml::Value << cloud.Wind;
				WriteVolumeMaterial(out, cloud.Material);
				out << Yaml::Key << "ShadowDensityScale" << Yaml::Value << cloud.ShadowDensityScale;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<WindComponent>())
			{
				const auto& wind = entity.GetComponent<WindComponent>();
				out << Yaml::Key << "WindComponent";
				out << Yaml::BeginMap;
				out << Yaml::Key << "Enabled" << Yaml::Value << wind.Enabled;
				out << Yaml::Key << "Direction" << Yaml::Value << wind.Direction;
				out << Yaml::Key << "Speed" << Yaml::Value << wind.Speed;
				out << Yaml::Key << "GustSize" << Yaml::Value << wind.GustSize;
				out << Yaml::Key << "Gustiness" << Yaml::Value << wind.Gustiness;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<TreeComponent>())
			{
				const auto& tree = entity.GetComponent<TreeComponent>();
				out << Yaml::Key << "TreeComponent";
				out << Yaml::BeginMap;
				out << Yaml::Key << "Species" << Yaml::Value << static_cast<int32_t>(tree.Species);
				out << Yaml::Key << "CrownWidth" << Yaml::Value << tree.CrownWidth;
				out << Yaml::Key << "LeafDensity" << Yaml::Value << tree.LeafDensity;
				out << Yaml::Key << "TrunkWidth" << Yaml::Value << tree.TrunkWidth;
				out << Yaml::Key << "Competition" << Yaml::Value << tree.Competition;
				out << Yaml::Key << "Seed" << Yaml::Value << tree.Seed;
				out << Yaml::Key << "Quality" << Yaml::Value << tree.Quality;
				out << Yaml::Key << "Age" << Yaml::Value << tree.Age;
				out << Yaml::Key << "Condition" << Yaml::Value << static_cast<int32_t>(tree.Condition);
				out << Yaml::Key << "BarkMaterial" << Yaml::Value;
				AssetReference::WriteValue(out, tree.BarkMaterial);
				out << Yaml::Key << "LeafMaterial" << Yaml::Value;
				AssetReference::WriteValue(out, tree.LeafMaterial);
				out << Yaml::Key << "Visible" << Yaml::Value << tree.Visible;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<GrassPusherComponent>())
			{
				const auto& pusher = entity.GetComponent<GrassPusherComponent>();
				out << Yaml::Key << "GrassPusherComponent";
				out << Yaml::BeginMap;
				out << Yaml::Key << "Radius" << Yaml::Value << pusher.Radius;
				out << Yaml::Key << "Strength" << Yaml::Value << pusher.Strength;
				out << Yaml::Key << "LeavesTracks" << Yaml::Value << pusher.LeavesTracks;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<CloudLayerComponent>())
			{
				const auto& layer = entity.GetComponent<CloudLayerComponent>();
				out << Yaml::Key << "CloudLayerComponent";
				out << Yaml::BeginMap;
				out << Yaml::Key << "Enabled" << Yaml::Value << layer.Enabled;
				out << Yaml::Key << "WeatherScale" << Yaml::Value << layer.WeatherScale;
				out << Yaml::Key << "Seed" << Yaml::Value << layer.Seed;
				out << Yaml::Key << "ShadowDensityScale" << Yaml::Value << layer.ShadowDensityScale;
				for (size_t i = 0; i < layer.Layers.size(); i++)
				{
					const CloudLayer& sheet = layer.Layers[i];
					out << Yaml::Key << CloudLayerKeys[i] << Yaml::Value << Yaml::BeginMap;
					out << Yaml::Key << "Enabled" << Yaml::Value << sheet.Enabled;
					out << Yaml::Key << "BaseAltitude" << Yaml::Value << sheet.BaseAltitude;
					out << Yaml::Key << "Thickness" << Yaml::Value << sheet.Thickness;
					out << Yaml::Key << "CoverageMin" << Yaml::Value << sheet.CoverageMin;
					out << Yaml::Key << "CoverageMax" << Yaml::Value << sheet.CoverageMax;
					out << Yaml::Key << "CloudType" << Yaml::Value << sheet.CloudType;
					out << Yaml::Key << "NoiseScale" << Yaml::Value << sheet.NoiseScale;
					out << Yaml::Key << "DetailScale" << Yaml::Value << sheet.DetailScale;
					out << Yaml::Key << "Erosion" << Yaml::Value << sheet.Erosion;
					out << Yaml::Key << "Stretch" << Yaml::Value << sheet.Stretch;
					out << Yaml::Key << "Wind" << Yaml::Value << sheet.Wind;
					WriteVolumeMaterial(out, sheet.Material);
					out << Yaml::EndMap;
				}
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<SkyLightComponent>())
			{
				const auto& skyLight = entity.GetComponent<SkyLightComponent>();
				out << Yaml::Key << "SkyLightComponent";
				out << Yaml::BeginMap;
				if (!skyLight.Enabled)
					out << Yaml::Key << "Enabled" << Yaml::Value << skyLight.Enabled;
				out << Yaml::Key << "EnvironmentMap" << Yaml::Value;
				AssetReference::WriteValue(out, AssetManager::GetMemoryAsset(skyLight.SceneEnvironment) ? (AssetHandle)0 : skyLight.SceneEnvironment);
				out << Yaml::Key << "Intensity" << Yaml::Value << skyLight.Intensity;
				out << Yaml::Key << "Lod" << Yaml::Value << skyLight.Lod;
				out << Yaml::Key << "Rotation" << Yaml::Value << skyLight.Rotation;
				out << Yaml::Key << "DynamicSky" << Yaml::Value << skyLight.DynamicSky;
				out << Yaml::Key << "Stars" << Yaml::Value << skyLight.Stars;
				out << Yaml::Key << "MoonSize" << Yaml::Value << skyLight.MoonSize;
				out << Yaml::Key << "AtmosphericSunlight" << Yaml::Value << skyLight.AtmosphericSunlight;
				if (skyLight.DynamicSky)
				{
					out << Yaml::Key << "SunFollowsLight" << Yaml::Value << skyLight.SunFollowsLight;
					out << Yaml::Key << "TurbidityAzimuthInclination" << Yaml::Value << skyLight.TurbidityAzimuthInclination;
				}
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<SpriteRendererComponent>())
			{
				const auto& sprite = entity.GetComponent<SpriteRendererComponent>();
				out << Yaml::Key << "SpriteRendererComponent";
				out << Yaml::BeginMap;
				if (!sprite.Enabled)
					out << Yaml::Key << "Enabled" << Yaml::Value << sprite.Enabled;
				out << Yaml::Key << "Color" << Yaml::Value << sprite.Color;
				out << Yaml::Key << "Texture" << Yaml::Value;
				AssetReference::WriteValue(out, sprite.Texture);
				out << Yaml::Key << "TilingFactor" << Yaml::Value << sprite.TilingFactor;
				out << Yaml::Key << "UVStart" << Yaml::Value << sprite.UVStart;
				out << Yaml::Key << "UVEnd" << Yaml::Value << sprite.UVEnd;
				out << Yaml::Key << "ScreenSpace" << Yaml::Value << sprite.ScreenSpace;
				if (sprite.Sheet)
				{
					out << Yaml::Key << "Sheet" << Yaml::Value;
					AssetReference::WriteValue(out, sprite.Sheet);
					out << Yaml::Key << "SpriteIndex" << Yaml::Value << sprite.SpriteIndex;
				}
				if (sprite.PointFilter)
					out << Yaml::Key << "PointFilter" << Yaml::Value << true;
				if (sprite.FlipX)
					out << Yaml::Key << "FlipX" << Yaml::Value << true;
				if (sprite.FlipY)
					out << Yaml::Key << "FlipY" << Yaml::Value << true;
				if (sprite.SortingLayer != 0)
					out << Yaml::Key << "SortingLayer" << Yaml::Value << sprite.SortingLayer;
				if (sprite.OrderInLayer != 0)
					out << Yaml::Key << "OrderInLayer" << Yaml::Value << sprite.OrderInLayer;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<SpriteAnimatorComponent>())
			{
				const auto& animator = entity.GetComponent<SpriteAnimatorComponent>();
				out << Yaml::Key << "SpriteAnimatorComponent";
				out << Yaml::BeginMap;
				if (!animator.Enabled)
					out << Yaml::Key << "Enabled" << Yaml::Value << animator.Enabled;
				out << Yaml::Key << "Clip" << Yaml::Value << animator.Clip;
				out << Yaml::Key << "Playing" << Yaml::Value << animator.Playing;
				out << Yaml::Key << "Speed" << Yaml::Value << animator.Speed;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<ParticleSystemComponent>())
			{
				const auto& particles = entity.GetComponent<ParticleSystemComponent>();
				out << Yaml::Key << "ParticleSystemComponent";
				out << Yaml::BeginMap;
				if (particles.MaxDrawDistance > 0.0f)
					out << Yaml::Key << "MaxDrawDistance" << Yaml::Value << particles.MaxDrawDistance;
				if (!particles.Enabled)
					out << Yaml::Key << "Enabled" << Yaml::Value << false;
				out << Yaml::Key << "Texture" << Yaml::Value;
				AssetReference::WriteValue(out, particles.Texture);
				if (particles.Graph)
				{
					out << Yaml::Key << "Graph" << Yaml::Value;
					AssetReference::WriteValue(out, particles.Graph);
				}
				if (particles.Mesh)
				{
					out << Yaml::Key << "Mesh" << Yaml::Value;
					AssetReference::WriteValue(out, particles.Mesh);
				}
				out << Yaml::Key << "Seed" << Yaml::Value << particles.Seed;
				if (!particles.PlayOnAwake)
					out << Yaml::Key << "PlayOnAwake" << Yaml::Value << false;
				if (particles.PreviewInEditor)
					out << Yaml::Key << "PreviewInEditor" << Yaml::Value << true;
				if (particles.FollowCamera)
					out << Yaml::Key << "FollowCamera" << Yaml::Value << true;
				if (particles.SortingLayer != 0)
					out << Yaml::Key << "SortingLayer" << Yaml::Value << particles.SortingLayer;
				if (particles.OrderInLayer != 0)
					out << Yaml::Key << "OrderInLayer" << Yaml::Value << particles.OrderInLayer;
				WriteParticleSettings(out, particles.Settings);
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<TerrainComponent>())
			{
				out << Yaml::Key << "TerrainComponent";
				out << Yaml::BeginMap;
				out << Yaml::Key << "Terrain" << Yaml::Value;
				AssetReference::WriteValue(out, entity.GetComponent<TerrainComponent>().Terrain);
				if (const AssetHandle recipe = entity.GetComponent<TerrainComponent>().Recipe)
				{
					out << Yaml::Key << "Recipe" << Yaml::Value;
					AssetReference::WriteValue(out, recipe);
				}
				if (const uint32_t seed = entity.GetComponent<TerrainComponent>().WorldSeed)
					out << Yaml::Key << "WorldSeed" << Yaml::Value << seed;
				if (entity.GetComponent<TerrainComponent>().PendingWorld.valid() && !entity.GetComponent<TerrainComponent>().PendingWorldEdits.empty())
					out << Yaml::Key << "WorldEdits" << Yaml::Value << entity.GetComponent<TerrainComponent>().PendingWorldEdits;
				else if (const AssetHandle handle = entity.GetComponent<TerrainComponent>().Terrain; handle && AssetManager::IsAssetHandleValid(handle) && AssetManager::IsMemoryAsset(handle))
				{
					if (const Ref<Terrain> terrain = AssetManager::GetAsset<Terrain>(handle))
					{
						if (const std::string edits = terrain->EncodeEdits(); !edits.empty())
							out << Yaml::Key << "WorldEdits" << Yaml::Value << edits;
					}
				}
				if (const WorldTuning& world = entity.GetComponent<TerrainComponent>().World; world != WorldTuning{})
				{
					out << Yaml::Key << "WorldAge" << Yaml::Value << world.Age;
					out << Yaml::Key << "WorldMountainSeed" << Yaml::Value << world.MountainSeed;
					out << Yaml::Key << "WorldLandSeed" << Yaml::Value << world.LandSeed;
					out << Yaml::Key << "WorldSea" << Yaml::Value << world.Sea;
					out << Yaml::Key << "WorldRealLand" << Yaml::Value << world.RealLand;
					out << Yaml::Key << "WorldHeightMap" << Yaml::Value << world.HeightMap;
					out << Yaml::Key << "WorldHeightMapTop" << Yaml::Value << world.HeightMapTop;
				}
				out << Yaml::Key << "BladeGrass" << Yaml::Value << entity.GetComponent<TerrainComponent>().BladeGrass;
				out << Yaml::Key << "GroundDepth" << Yaml::Value << entity.GetComponent<TerrainComponent>().GroundDepth;
				for (size_t layer = 0; layer < 4; layer++)
				{
					out << Yaml::Key << ("GrassType" + std::to_string(layer + 1)) << Yaml::Value;
					AssetReference::WriteValue(out, entity.GetComponent<TerrainComponent>().GrassTypes[layer]);
				}
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<TilemapComponent>())
			{
				const auto& tilemap = entity.GetComponent<TilemapComponent>();
				out << Yaml::Key << "TilemapComponent";
				out << Yaml::BeginMap;
				if (!tilemap.Enabled)
					out << Yaml::Key << "Enabled" << Yaml::Value << tilemap.Enabled;
				out << Yaml::Key << "TileSet" << Yaml::Value;
				AssetReference::WriteValue(out, tilemap.TileSet);
				out << Yaml::Key << "CellSize" << Yaml::Value << tilemap.CellSize;
				if (tilemap.PointFilter)
					out << Yaml::Key << "PointFilter" << Yaml::Value << true;
				if (tilemap.SortingLayer != 0)
					out << Yaml::Key << "SortingLayer" << Yaml::Value << tilemap.SortingLayer;
				if (tilemap.OrderInLayer != 0)
					out << Yaml::Key << "OrderInLayer" << Yaml::Value << tilemap.OrderInLayer;
				out << Yaml::Key << "Friction" << Yaml::Value << tilemap.Friction;
				if (tilemap.Restitution != 0.0f)
					out << Yaml::Key << "Restitution" << Yaml::Value << tilemap.Restitution;
				if (tilemap.RestitutionThreshold != 0.5f)
					out << Yaml::Key << "RestitutionThreshold" << Yaml::Value << tilemap.RestitutionThreshold;
				if (tilemap.IsTrigger)
					out << Yaml::Key << "IsTrigger" << Yaml::Value << true;
				out << Yaml::Key << "Layers" << Yaml::Value;
				out << Yaml::BeginSeq;
				for (const TilemapLayer& layer : tilemap.Layers)
				{
					out << Yaml::BeginMap;
					out << Yaml::Key << "Name" << Yaml::Value << layer.Name;
					if (!layer.Visible)
						out << Yaml::Key << "Visible" << Yaml::Value << false;
					if (!layer.Collides)
						out << Yaml::Key << "Collides" << Yaml::Value << false;

					// Cells as runs along X, one flow list per run: [y, x, tile, tile, ...]. Sorted, so a second
					// save is byte-identical.
					std::vector<std::pair<int64_t, int32_t>> cells(layer.Cells.begin(), layer.Cells.end());
					std::sort(cells.begin(), cells.end(), [](const auto& a, const auto& b)
					{
						const int32_t ay = Tilemap::KeyY(a.first), by = Tilemap::KeyY(b.first);
						return ay != by ? ay < by : Tilemap::KeyX(a.first) < Tilemap::KeyX(b.first);
					});
					out << Yaml::Key << "Runs" << Yaml::Value << Yaml::BeginSeq;
					for (size_t i = 0; i < cells.size();)
					{
						const int32_t y = Tilemap::KeyY(cells[i].first), x = Tilemap::KeyX(cells[i].first);
						size_t end = i + 1;
						while (end < cells.size() && Tilemap::KeyY(cells[end].first) == y && Tilemap::KeyX(cells[end].first) == x + static_cast<int32_t>(end - i))
							end++;
						out << Yaml::Flow << Yaml::BeginSeq << y << x;
						for (size_t cell = i; cell < end; cell++)
							out << cells[cell].second;
						out << Yaml::EndSeq;
						i = end;
					}
					out << Yaml::EndSeq;
					out << Yaml::EndMap;
				}
				out << Yaml::EndSeq;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<CircleRendererComponent>())
			{
				const auto& circle = entity.GetComponent<CircleRendererComponent>();
				out << Yaml::Key << "CircleRendererComponent";
				out << Yaml::BeginMap;
				if (!circle.Enabled)
					out << Yaml::Key << "Enabled" << Yaml::Value << circle.Enabled;
				out << Yaml::Key << "Color" << Yaml::Value << circle.Color;
				out << Yaml::Key << "Thickness" << Yaml::Value << circle.Thickness;
				out << Yaml::Key << "Fade" << Yaml::Value << circle.Fade;
				if (circle.SortingLayer != 0)
					out << Yaml::Key << "SortingLayer" << Yaml::Value << circle.SortingLayer;
				if (circle.OrderInLayer != 0)
					out << Yaml::Key << "OrderInLayer" << Yaml::Value << circle.OrderInLayer;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<TextComponent>())
			{
				const auto& text = entity.GetComponent<TextComponent>();
				out << Yaml::Key << "TextComponent";
				out << Yaml::BeginMap;
				if (!text.Enabled)
					out << Yaml::Key << "Enabled" << Yaml::Value << text.Enabled;
				out << Yaml::Key << "TextString" << Yaml::Value << text.TextString;
				out << Yaml::Key << "FontHandle" << Yaml::Value;
				AssetReference::WriteValue(out, text.FontHandle);
				out << Yaml::Key << "Color" << Yaml::Value << text.Color;
				out << Yaml::Key << "LineSpacing" << Yaml::Value << text.LineSpacing;
				out << Yaml::Key << "Kerning" << Yaml::Value << text.Kerning;
				out << Yaml::Key << "MaxWidth" << Yaml::Value << text.MaxWidth;
				out << Yaml::Key << "ScreenSpace" << Yaml::Value << text.ScreenSpace;
				out << Yaml::Key << "DropShadow" << Yaml::Value << text.DropShadow;
				out << Yaml::Key << "ShadowDistance" << Yaml::Value << text.ShadowDistance;
				out << Yaml::Key << "ShadowColor" << Yaml::Value << text.ShadowColor;
				if (text.SortingLayer != 0)
					out << Yaml::Key << "SortingLayer" << Yaml::Value << text.SortingLayer;
				if (text.OrderInLayer != 0)
					out << Yaml::Key << "OrderInLayer" << Yaml::Value << text.OrderInLayer;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<UICanvasComponent>())
			{
				const auto& canvas = entity.GetComponent<UICanvasComponent>();
				out << Yaml::Key << "UICanvasComponent";
				out << Yaml::BeginMap;
				if (!canvas.Enabled)
					out << Yaml::Key << "Enabled" << Yaml::Value << false;
				out << Yaml::Key << "ScaleMode" << Yaml::Value << (int)canvas.ScaleMode;
				out << Yaml::Key << "ReferenceResolution" << Yaml::Value << canvas.ReferenceResolution;
				out << Yaml::Key << "ScaleFactor" << Yaml::Value << canvas.ScaleFactor;
				out << Yaml::Key << "Match" << Yaml::Value << canvas.Match;
				if (canvas.SortOrder != 0)
					out << Yaml::Key << "SortOrder" << Yaml::Value << canvas.SortOrder;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<UIElementComponent>())
			{
				const auto& element = entity.GetComponent<UIElementComponent>();
				out << Yaml::Key << "UIElementComponent";
				out << Yaml::BeginMap;
				if (!element.Visible)
					out << Yaml::Key << "Visible" << Yaml::Value << false;
				out << Yaml::Key << "AnchorMin" << Yaml::Value << element.Rect.AnchorMin;
				out << Yaml::Key << "AnchorMax" << Yaml::Value << element.Rect.AnchorMax;
				out << Yaml::Key << "OffsetMin" << Yaml::Value << element.Rect.OffsetMin;
				out << Yaml::Key << "OffsetMax" << Yaml::Value << element.Rect.OffsetMax;
				const UI::LayoutGroup& layout = element.Layout;
				if (layout.Kind != UI::LayoutKind::None)
				{
					out << Yaml::Key << "LayoutKind" << Yaml::Value << (int)layout.Kind;
					out << Yaml::Key << "LayoutPadding" << Yaml::Value << layout.Padding;
					out << Yaml::Key << "LayoutSpacing" << Yaml::Value << layout.Spacing;
					out << Yaml::Key << "LayoutCellSize" << Yaml::Value << layout.CellSize;
					out << Yaml::Key << "LayoutColumns" << Yaml::Value << layout.Columns;
					out << Yaml::Key << "LayoutAlign" << Yaml::Value << (int)layout.Align;
					out << Yaml::Key << "LayoutExpand" << Yaml::Value << layout.ExpandChildren;
				}
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<UIImageComponent>())
			{
				const auto& image = entity.GetComponent<UIImageComponent>();
				out << Yaml::Key << "UIImageComponent";
				out << Yaml::BeginMap;
				out << Yaml::Key << "Color" << Yaml::Value << image.Color;
				out << Yaml::Key << "Texture" << Yaml::Value;
				AssetReference::WriteValue(out, image.Texture);
				if (image.PointFilter)
					out << Yaml::Key << "PointFilter" << Yaml::Value << true;
				if (image.SliceBorder != glm::vec4(0.0f))
				{
					out << Yaml::Key << "SliceBorder" << Yaml::Value << image.SliceBorder;
					out << Yaml::Key << "SliceScale" << Yaml::Value << image.SliceScale;
				}
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<UIWidgetComponent>())
			{
				const auto& widget = entity.GetComponent<UIWidgetComponent>();
				out << Yaml::Key << "UIWidgetComponent";
				out << Yaml::BeginMap;
				out << Yaml::Key << "Kind" << Yaml::Value << (int)widget.Kind;
				if (!widget.Interactable)
					out << Yaml::Key << "Interactable" << Yaml::Value << false;
				if (widget.StartFocused)
					out << Yaml::Key << "StartFocused" << Yaml::Value << true;
				out << Yaml::Key << "HoverTint" << Yaml::Value << widget.HoverTint;
				out << Yaml::Key << "PressedTint" << Yaml::Value << widget.PressedTint;
				out << Yaml::Key << "DisabledTint" << Yaml::Value << widget.DisabledTint;
				out << Yaml::Key << "AccentColor" << Yaml::Value << widget.AccentColor;
				out << Yaml::Key << "Value" << Yaml::Value << widget.Value;
				out << Yaml::Key << "MinValue" << Yaml::Value << widget.MinValue;
				out << Yaml::Key << "MaxValue" << Yaml::Value << widget.MaxValue;
				if (widget.WholeNumbers)
					out << Yaml::Key << "WholeNumbers" << Yaml::Value << true;
				if (widget.Checked)
					out << Yaml::Key << "Checked" << Yaml::Value << true;
				if (!widget.Placeholder.empty())
					out << Yaml::Key << "Placeholder" << Yaml::Value << widget.Placeholder;
				out << Yaml::Key << "MaxLength" << Yaml::Value << widget.MaxLength;
				if (widget.ScrollOffset != 0.0f)
					out << Yaml::Key << "ScrollOffset" << Yaml::Value << widget.ScrollOffset;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<UITextComponent>())
			{
				const auto& text = entity.GetComponent<UITextComponent>();
				out << Yaml::Key << "UITextComponent";
				out << Yaml::BeginMap;
				out << Yaml::Key << "Text" << Yaml::Value << text.Text;
				out << Yaml::Key << "Font" << Yaml::Value;
				AssetReference::WriteValue(out, text.FontHandle);
				out << Yaml::Key << "Color" << Yaml::Value << text.Color;
				out << Yaml::Key << "Size" << Yaml::Value << text.Size;
				out << Yaml::Key << "LineSpacing" << Yaml::Value << text.LineSpacing;
				out << Yaml::Key << "AlignH" << Yaml::Value << (int)text.AlignH;
				out << Yaml::Key << "AlignV" << Yaml::Value << (int)text.AlignV;
				out << Yaml::Key << "Wrap" << Yaml::Value << text.Wrap;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<RigidBody2DComponent>())
			{
				const auto& rb2d = entity.GetComponent<RigidBody2DComponent>();
				out << Yaml::Key << "RigidBody2DComponent";
				out << Yaml::BeginMap;
				out << Yaml::Key << "BodyType" << Yaml::Value << (int)rb2d.BodyType;
				out << Yaml::Key << "FixedRotation" << Yaml::Value << rb2d.FixedRotation;
				out << Yaml::Key << "Mass" << Yaml::Value << rb2d.Mass;
				out << Yaml::Key << "LinearDrag" << Yaml::Value << rb2d.LinearDrag;
				out << Yaml::Key << "AngularDrag" << Yaml::Value << rb2d.AngularDrag;
				out << Yaml::Key << "GravityScale" << Yaml::Value << rb2d.GravityScale;
				out << Yaml::Key << "IsBullet" << Yaml::Value << rb2d.IsBullet;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<BoxCollider2DComponent>())
			{
				const auto& collider = entity.GetComponent<BoxCollider2DComponent>();
				out << Yaml::Key << "BoxCollider2DComponent";
				out << Yaml::BeginMap;
				if (!collider.Enabled)
					out << Yaml::Key << "Enabled" << Yaml::Value << false;
				out << Yaml::Key << "Offset" << Yaml::Value << collider.Offset;
				out << Yaml::Key << "Size" << Yaml::Value << collider.Size;
				out << Yaml::Key << "Density" << Yaml::Value << collider.Density;
				out << Yaml::Key << "Friction" << Yaml::Value << collider.Friction;
				if (collider.Restitution != 0.0f)
					out << Yaml::Key << "Restitution" << Yaml::Value << collider.Restitution;
				if (collider.RestitutionThreshold != 0.5f)
					out << Yaml::Key << "RestitutionThreshold" << Yaml::Value << collider.RestitutionThreshold;
				if (collider.IsTrigger)
					out << Yaml::Key << "IsTrigger" << Yaml::Value << true;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<CircleCollider2DComponent>())
			{
				const auto& collider = entity.GetComponent<CircleCollider2DComponent>();
				out << Yaml::Key << "CircleCollider2DComponent";
				out << Yaml::BeginMap;
				if (!collider.Enabled)
					out << Yaml::Key << "Enabled" << Yaml::Value << false;
				out << Yaml::Key << "Offset" << Yaml::Value << collider.Offset;
				out << Yaml::Key << "Radius" << Yaml::Value << collider.Radius;
				out << Yaml::Key << "Density" << Yaml::Value << collider.Density;
				out << Yaml::Key << "Friction" << Yaml::Value << collider.Friction;
				if (collider.Restitution != 0.0f)
					out << Yaml::Key << "Restitution" << Yaml::Value << collider.Restitution;
				if (collider.RestitutionThreshold != 0.5f)
					out << Yaml::Key << "RestitutionThreshold" << Yaml::Value << collider.RestitutionThreshold;
				if (collider.IsTrigger)
					out << Yaml::Key << "IsTrigger" << Yaml::Value << true;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<PolygonCollider2DComponent>())
			{
				const auto& collider = entity.GetComponent<PolygonCollider2DComponent>();
				out << Yaml::Key << "PolygonCollider2DComponent";
				out << Yaml::BeginMap;
				if (!collider.Enabled)
					out << Yaml::Key << "Enabled" << Yaml::Value << false;
				out << Yaml::Key << "Points" << Yaml::Value << collider.Points;
				out << Yaml::Key << "Offset" << Yaml::Value << collider.Offset;
				out << Yaml::Key << "Density" << Yaml::Value << collider.Density;
				out << Yaml::Key << "Friction" << Yaml::Value << collider.Friction;
				if (collider.Restitution != 0.0f)
					out << Yaml::Key << "Restitution" << Yaml::Value << collider.Restitution;
				if (collider.RestitutionThreshold != 0.5f)
					out << Yaml::Key << "RestitutionThreshold" << Yaml::Value << collider.RestitutionThreshold;
				if (collider.IsTrigger)
					out << Yaml::Key << "IsTrigger" << Yaml::Value << true;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<CapsuleCollider2DComponent>())
			{
				const auto& collider = entity.GetComponent<CapsuleCollider2DComponent>();
				out << Yaml::Key << "CapsuleCollider2DComponent";
				out << Yaml::BeginMap;
				if (!collider.Enabled)
					out << Yaml::Key << "Enabled" << Yaml::Value << false;
				out << Yaml::Key << "Offset" << Yaml::Value << collider.Offset;
				out << Yaml::Key << "Radius" << Yaml::Value << collider.Radius;
				out << Yaml::Key << "Height" << Yaml::Value << collider.Height;
				out << Yaml::Key << "Direction" << Yaml::Value << static_cast<int>(collider.CapsuleDirection);
				out << Yaml::Key << "Density" << Yaml::Value << collider.Density;
				out << Yaml::Key << "Friction" << Yaml::Value << collider.Friction;
				if (collider.Restitution != 0.0f)
					out << Yaml::Key << "Restitution" << Yaml::Value << collider.Restitution;
				if (collider.RestitutionThreshold != 0.5f)
					out << Yaml::Key << "RestitutionThreshold" << Yaml::Value << collider.RestitutionThreshold;
				if (collider.IsTrigger)
					out << Yaml::Key << "IsTrigger" << Yaml::Value << true;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<EdgeCollider2DComponent>())
			{
				const auto& collider = entity.GetComponent<EdgeCollider2DComponent>();
				out << Yaml::Key << "EdgeCollider2DComponent";
				out << Yaml::BeginMap;
				if (!collider.Enabled)
					out << Yaml::Key << "Enabled" << Yaml::Value << false;
				out << Yaml::Key << "Points" << Yaml::Value << collider.Points;
				if (collider.Loop)
					out << Yaml::Key << "Loop" << Yaml::Value << true;
				out << Yaml::Key << "Offset" << Yaml::Value << collider.Offset;
				out << Yaml::Key << "Friction" << Yaml::Value << collider.Friction;
				if (collider.Restitution != 0.0f)
					out << Yaml::Key << "Restitution" << Yaml::Value << collider.Restitution;
				if (collider.RestitutionThreshold != 0.5f)
					out << Yaml::Key << "RestitutionThreshold" << Yaml::Value << collider.RestitutionThreshold;
				if (collider.IsTrigger)
					out << Yaml::Key << "IsTrigger" << Yaml::Value << true;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<Joint2DComponent>())
			{
				const auto& joint = entity.GetComponent<Joint2DComponent>();
				out << Yaml::Key << "Joint2DComponent";
				out << Yaml::BeginMap;
				if (!joint.Enabled)
					out << Yaml::Key << "Enabled" << Yaml::Value << joint.Enabled;
				out << Yaml::Key << "JointType" << Yaml::Value << static_cast<int>(joint.JointType);
				out << Yaml::Key << "ConnectedEntity" << Yaml::Value << static_cast<uint64_t>(joint.ConnectedEntity);
				out << Yaml::Key << "Anchor" << Yaml::Value << joint.Anchor;
				out << Yaml::Key << "ConnectedAnchor" << Yaml::Value << joint.ConnectedAnchor;
				if (joint.CollideConnected)
					out << Yaml::Key << "CollideConnected" << Yaml::Value << true;
				out << Yaml::Key << "AutoLength" << Yaml::Value << joint.AutoLength;
				out << Yaml::Key << "Length" << Yaml::Value << joint.Length;
				out << Yaml::Key << "Stiffness" << Yaml::Value << joint.Stiffness;
				out << Yaml::Key << "Damping" << Yaml::Value << joint.Damping;
				out << Yaml::Key << "EnableLimit" << Yaml::Value << joint.EnableLimit;
				out << Yaml::Key << "LowerLimit" << Yaml::Value << joint.LowerLimit;
				out << Yaml::Key << "UpperLimit" << Yaml::Value << joint.UpperLimit;
				out << Yaml::Key << "EnableMotor" << Yaml::Value << joint.EnableMotor;
				out << Yaml::Key << "MotorSpeed" << Yaml::Value << joint.MotorSpeed;
				out << Yaml::Key << "MaxMotorForce" << Yaml::Value << joint.MaxMotorForce;
				out << Yaml::Key << "Axis" << Yaml::Value << joint.Axis;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<JointComponent>())
			{
				const auto& joint = entity.GetComponent<JointComponent>();
				out << Yaml::Key << "JointComponent";
				out << Yaml::BeginMap;
				out << Yaml::Key << "Enabled" << Yaml::Value << joint.Enabled;
				out << Yaml::Key << "JointType" << Yaml::Value << static_cast<int>(joint.JointType);
				out << Yaml::Key << "ConnectedEntity" << Yaml::Value << static_cast<uint64_t>(joint.ConnectedEntity);
				out << Yaml::Key << "Anchor" << Yaml::Value << joint.Anchor;
				out << Yaml::Key << "ConnectedAnchor" << Yaml::Value << joint.ConnectedAnchor;
				out << Yaml::Key << "Axis" << Yaml::Value << joint.Axis;
				out << Yaml::Key << "CollideConnected" << Yaml::Value << joint.CollideConnected;
				out << Yaml::Key << "EnableLimit" << Yaml::Value << joint.EnableLimit;
				out << Yaml::Key << "LowerLimit" << Yaml::Value << joint.LowerLimit;
				out << Yaml::Key << "UpperLimit" << Yaml::Value << joint.UpperLimit;
				out << Yaml::Key << "EnableMotor" << Yaml::Value << joint.EnableMotor;
				out << Yaml::Key << "MotorSpeed" << Yaml::Value << joint.MotorSpeed;
				out << Yaml::Key << "MaxMotorForce" << Yaml::Value << joint.MaxMotorForce;
				out << Yaml::Key << "AutoLength" << Yaml::Value << joint.AutoLength;
				out << Yaml::Key << "Length" << Yaml::Value << joint.Length;
				out << Yaml::Key << "Stiffness" << Yaml::Value << joint.Stiffness;
				out << Yaml::Key << "Damping" << Yaml::Value << joint.Damping;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<RigidBodyComponent>())
			{
				const auto& rb = entity.GetComponent<RigidBodyComponent>();
				out << Yaml::Key << "RigidBodyComponent";
				out << Yaml::BeginMap;
				out << Yaml::Key << "BodyType" << Yaml::Value << (int)rb.BodyType;
				out << Yaml::Key << "LayerID" << Yaml::Value << rb.LayerID;
				out << Yaml::Key << "EnableDynamicTypeChange" << Yaml::Value << rb.EnableDynamicTypeChange;
				out << Yaml::Key << "Mass" << Yaml::Value << rb.Mass;
				out << Yaml::Key << "LinearDrag" << Yaml::Value << rb.LinearDrag;
				out << Yaml::Key << "AngularDrag" << Yaml::Value << rb.AngularDrag;
				out << Yaml::Key << "DisableGravity" << Yaml::Value << rb.DisableGravity;
				out << Yaml::Key << "IsTrigger" << Yaml::Value << rb.IsTrigger;
				out << Yaml::Key << "CollisionDetection" << Yaml::Value << (int)rb.CollisionDetection;
				out << Yaml::Key << "InitialLinearVelocity" << Yaml::Value << rb.InitialLinearVelocity;
				out << Yaml::Key << "InitialAngularVelocity" << Yaml::Value << rb.InitialAngularVelocity;
				out << Yaml::Key << "MaxLinearVelocity" << Yaml::Value << rb.MaxLinearVelocity;
				out << Yaml::Key << "MaxAngularVelocity" << Yaml::Value << rb.MaxAngularVelocity;
				out << Yaml::Key << "LockedAxes" << Yaml::Value << (uint32_t)rb.LockedAxes;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<CharacterControllerComponent>())
			{
				const auto& controller = entity.GetComponent<CharacterControllerComponent>();
				out << Yaml::Key << "CharacterControllerComponent";
				out << Yaml::BeginMap;
				out << Yaml::Key << "SlopeLimitDeg" << Yaml::Value << controller.SlopeLimitDeg;
				out << Yaml::Key << "StepOffset" << Yaml::Value << controller.StepOffset;
				out << Yaml::Key << "LayerID" << Yaml::Value << controller.LayerID;
				out << Yaml::Key << "DisableGravity" << Yaml::Value << controller.DisableGravity;
				out << Yaml::Key << "ControlMovementInAir" << Yaml::Value << controller.ControlMovementInAir;
				out << Yaml::Key << "ControlRotationInAir" << Yaml::Value << controller.ControlRotationInAir;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<CompoundColliderComponent>())
			{
				const auto& compoundCollider = entity.GetComponent<CompoundColliderComponent>();
				out << Yaml::Key << "CompoundColliderComponent";
				out << Yaml::BeginMap;
				out << Yaml::Key << "IncludeStaticChildColliders" << Yaml::Value << compoundCollider.IncludeStaticChildColliders;
				out << Yaml::Key << "IsImmutable" << Yaml::Value << compoundCollider.IsImmutable;
				out << Yaml::Key << "CompoundedColliderEntities" << Yaml::Value << Yaml::BeginSeq;
				for (UUID entityID : compoundCollider.CompoundedColliderEntities)
					out << (uint64_t)entityID;
				out << Yaml::EndSeq;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<BoxColliderComponent>())
			{
				const auto& collider = entity.GetComponent<BoxColliderComponent>();
				out << Yaml::Key << "BoxColliderComponent";
				out << Yaml::BeginMap;
				if (!collider.Enabled)
					out << Yaml::Key << "Enabled" << Yaml::Value << false;
				out << Yaml::Key << "HalfSize" << Yaml::Value << collider.HalfSize;
				out << Yaml::Key << "Offset" << Yaml::Value << collider.Offset;
				out << Yaml::Key << "Density" << Yaml::Value << collider.Material.Density;
				out << Yaml::Key << "Friction" << Yaml::Value << collider.Material.Friction;
				out << Yaml::Key << "Restitution" << Yaml::Value << collider.Material.Restitution;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<SphereColliderComponent>())
			{
				const auto& collider = entity.GetComponent<SphereColliderComponent>();
				out << Yaml::Key << "SphereColliderComponent";
				out << Yaml::BeginMap;
				if (!collider.Enabled)
					out << Yaml::Key << "Enabled" << Yaml::Value << false;
				out << Yaml::Key << "Radius" << Yaml::Value << collider.Radius;
				out << Yaml::Key << "Offset" << Yaml::Value << collider.Offset;
				out << Yaml::Key << "Density" << Yaml::Value << collider.Material.Density;
				out << Yaml::Key << "Friction" << Yaml::Value << collider.Material.Friction;
				out << Yaml::Key << "Restitution" << Yaml::Value << collider.Material.Restitution;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<CapsuleColliderComponent>())
			{
				const auto& collider = entity.GetComponent<CapsuleColliderComponent>();
				out << Yaml::Key << "CapsuleColliderComponent";
				out << Yaml::BeginMap;
				if (!collider.Enabled)
					out << Yaml::Key << "Enabled" << Yaml::Value << false;
				out << Yaml::Key << "Radius" << Yaml::Value << collider.Radius;
				out << Yaml::Key << "HalfHeight" << Yaml::Value << collider.HalfHeight;
				out << Yaml::Key << "Offset" << Yaml::Value << collider.Offset;
				out << Yaml::Key << "Density" << Yaml::Value << collider.Material.Density;
				out << Yaml::Key << "Friction" << Yaml::Value << collider.Material.Friction;
				out << Yaml::Key << "Restitution" << Yaml::Value << collider.Material.Restitution;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<MeshColliderComponent>())
			{
				const auto& collider = entity.GetComponent<MeshColliderComponent>();
				out << Yaml::Key << "MeshColliderComponent";
				out << Yaml::BeginMap;
				if (!collider.Enabled)
					out << Yaml::Key << "Enabled" << Yaml::Value << false;
				out << Yaml::Key << "ColliderAsset" << Yaml::Value;
				AssetReference::WriteValue(out, collider.ColliderAsset);
				out << Yaml::Key << "SubmeshIndex" << Yaml::Value << collider.SubmeshIndex;
				out << Yaml::Key << "UseSharedShape" << Yaml::Value << collider.UseSharedShape;
				out << Yaml::Key << "Density" << Yaml::Value << collider.Material.Density;
				out << Yaml::Key << "Friction" << Yaml::Value << collider.Material.Friction;
				out << Yaml::Key << "Restitution" << Yaml::Value << collider.Material.Restitution;
				out << Yaml::Key << "AcousticMaterial" << Yaml::Value << AcousticMaterialName(collider.Acoustic);
				out << Yaml::Key << "AcousticFromMaterial" << Yaml::Value << collider.AcousticFromMaterial;
				out << Yaml::Key << "AcousticMotion" << Yaml::Value << static_cast<uint32_t>(collider.AcousticMotion);
				out << Yaml::Key << "CollisionComplexity" << Yaml::Value << static_cast<uint32_t>(collider.CollisionComplexity);
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<MusicDirectorComponent>())
			{
				const auto& music = entity.GetComponent<MusicDirectorComponent>();
				out << Yaml::Key << "MusicDirectorComponent" << Yaml::BeginMap;
				AudioEventRefSerializer::Write(out, "Event", music.Event);
				out << Yaml::Key << "PlayOnAwake" << Yaml::Value << music.PlayOnAwake;
				out << Yaml::Key << "InitialState" << Yaml::Value << music.InitialState;
				out << Yaml::Key << "Intensity" << Yaml::Value << music.Intensity;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<AudioZoneComponent>())
			{
				const auto& zone = entity.GetComponent<AudioZoneComponent>();
				out << Yaml::Key << "AudioZoneComponent" << Yaml::BeginMap;
				out << Yaml::Key << "Shape" << Yaml::Value << static_cast<uint32_t>(zone.Shape);
				out << Yaml::Key << "Enabled" << Yaml::Value << zone.Enabled;
				out << Yaml::Key << "Offset" << Yaml::Value << zone.Offset;
				out << Yaml::Key << "HalfExtents" << Yaml::Value << zone.HalfExtents;
				out << Yaml::Key << "Radius" << Yaml::Value << zone.Radius;
				out << Yaml::Key << "Priority" << Yaml::Value << zone.Priority;
				out << Yaml::Key << "BlendDistance" << Yaml::Value << zone.BlendDistance;
				out << Yaml::Key << "FadeTime" << Yaml::Value << zone.FadeTime;
				out << Yaml::Key << "Volume" << Yaml::Value << zone.Volume;
				AudioEventRefSerializer::Write(out, "AmbienceEvent", zone.AmbienceEvent);
				AudioEventRefSerializer::Write(out, "Snapshot", zone.Snapshot);
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<AudioPortalComponent>())
			{
				const auto& portal = entity.GetComponent<AudioPortalComponent>();
				out << Yaml::Key << "AudioPortalComponent" << Yaml::BeginMap;
				out << Yaml::Key << "Enabled" << Yaml::Value << portal.Enabled;
				out << Yaml::Key << "ZoneA" << Yaml::Value << static_cast<uint64_t>(portal.ZoneA);
				out << Yaml::Key << "ZoneB" << Yaml::Value << static_cast<uint64_t>(portal.ZoneB);
				out << Yaml::Key << "HalfExtents" << Yaml::Value << portal.HalfExtents;
				out << Yaml::Key << "Open" << Yaml::Value << portal.Open;
				out << Yaml::Key << "BlendDistance" << Yaml::Value << portal.BlendDistance;
				out << Yaml::Key << "Material" << Yaml::Value << AcousticMaterialName(portal.Material);
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<AudioSurfaceComponent>())
			{
				out << Yaml::Key << "AudioSurfaceComponent" << Yaml::BeginMap;
				const auto& surface = entity.GetComponent<AudioSurfaceComponent>();
				out << Yaml::Key << "Material" << Yaml::Value << AcousticMaterialName(surface.Material);
				out << Yaml::Key << "PhysicsSounds" << Yaml::Value << surface.PhysicsSounds;
				out << Yaml::Key << "AutoFootsteps" << Yaml::Value << surface.AutoFootsteps;
				out << Yaml::Key << "StrideLength" << Yaml::Value << surface.StrideLength;
				out << Yaml::Key << "GroundProbeDistance" << Yaml::Value << surface.GroundProbeDistance;
				out << Yaml::Key << "FootstepWeight" << Yaml::Value << surface.FootstepWeight;
				AudioEventRefSerializer::Write(out, "FootstepOverride", surface.FootstepOverride);
				AudioEventRefSerializer::Write(out, "ImpactOverride", surface.ImpactOverride);
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<AudioSourceComponent>())
			{
				const auto& audioSource = entity.GetComponent<AudioSourceComponent>();
				const auto& config = audioSource.Config;
				out << Yaml::Key << "AudioSourceComponent";
				out << Yaml::BeginMap;
				if (!audioSource.Enabled)
					out << Yaml::Key << "Enabled" << Yaml::Value << audioSource.Enabled;
				if (audioSource.LegacyAudio || audioSource.LegacyLooping)
				{
					out << Yaml::Key << "Audio" << Yaml::Value << audioSource.LegacyAudio;
					out << Yaml::Key << "Looping" << Yaml::Value << audioSource.LegacyLooping;
				}
				out << Yaml::Key << "VolumeMultiplier" << Yaml::Value << config.VolumeMultiplier;
				out << Yaml::Key << "PitchMultiplier" << Yaml::Value << config.PitchMultiplier;
				out << Yaml::Key << "PlayOnAwake" << Yaml::Value << config.PlayOnAwake;
				out << Yaml::Key << "Priority" << Yaml::Value << audioSource.Priority;
				out << Yaml::Key << "DistanceCulling" << Yaml::Value << audioSource.DistanceCulling;
				if (audioSource.OverrideSpatial)
				{
					out << Yaml::Key << "Spatial" << Yaml::Value;
					audioSource.Spatial.SerializeYAML(out);
				}

				AudioEventRefSerializer::WriteFlat(out, "Event", audioSource.Event);
				out << Yaml::Key << "ParameterOverrides" << Yaml::Value << Yaml::BeginSeq;
				for (const auto& [name, value] : audioSource.ParameterOverrides)
				{
					out << Yaml::BeginMap;
					out << Yaml::Key << "Name" << Yaml::Value << name;
					out << Yaml::Key << "Value" << Yaml::Value << value;
					out << Yaml::EndMap;
				}
				out << Yaml::EndSeq;
				out << Yaml::EndMap;
			}

			if (entity.HasComponent<AudioListenerComponent>())
			{
				const auto& listener = entity.GetComponent<AudioListenerComponent>();
				out << Yaml::Key << "AudioListenerComponent";
				out << Yaml::BeginMap;
				out << Yaml::Key << "Active" << Yaml::Value << listener.Active;
				out << Yaml::Key << "ListenerIndex" << Yaml::Value << listener.ListenerIndex;
				out << Yaml::Key << "Weight" << Yaml::Value << listener.Weight;
				out << Yaml::Key << "UseAttenuationTarget" << Yaml::Value << listener.UseAttenuationTarget;
				out << Yaml::Key << "AttenuationTarget" << Yaml::Value << listener.AttenuationTarget;
				out << Yaml::EndMap;
			}

			out << Yaml::EndMap;
		}

		// Entity blocks are passed as a list so undo can feed parsed snapshot blocks straight in,
		// without first assembling them into one document.
		static bool DeserializeEntities(const std::vector<Yaml::Node>& entities, Ref<Scene> scene)
		{
			size_t entityIndex = 0;
			for (const Yaml::Node& entity : entities)
			{
				try
				{
					if (!entity || !entity.IsMap())
					{
						LUX_CORE_ERROR("Scene contains an invalid entity at index {0}; expected a YAML map.", entityIndex);
						return false;
					}

					if (!entity["Entity"])
					{
						LUX_CORE_ERROR("Scene contains an entity without an Entity UUID at index {0}.", entityIndex);
						return false;
					}

					if (ContainsLegacyOrDeferredSceneData(entity))
					{
						LUX_CORE_ERROR("Scene contains unsupported legacy/deferred component data on {0}; refusing to load incompatible scene schema.", GetEntityNameForLog(entity, entityIndex));
						return false;
					}

					const UUID uuid = entity["Entity"].as<uint64_t>();
					std::string name = "Entity";
					if (const auto tag = entity["TagComponent"])
						name = tag["Tag"].as<std::string>("Entity");

					scene->CreateEntityWithID(uuid, name, false);
				}
				catch (const Yaml::Exception& e)
				{
					LUX_CORE_ERROR("Failed to deserialize scene entity header at index {0}: {1}", entityIndex, e.what());
					return false;
				}
				catch (const std::exception& e)
				{
					LUX_CORE_ERROR("Failed to deserialize scene entity header at index {0}: {1}", entityIndex, e.what());
					return false;
				}

				entityIndex++;
			}

			entityIndex = 0;
			for (const Yaml::Node& entity : entities)
			{
				try
				{
				Entity deserializedEntity = scene->GetEntityWithUUID(entity["Entity"].as<uint64_t>());

				// Editor lock/label state lives on the (already-created) TagComponent; absent keys
				// keep the defaults so older scenes load unchanged.
				if (const auto tag = entity["TagComponent"])
				{
					auto& tagComponent = deserializedEntity.GetComponent<TagComponent>();
					tagComponent.Locked = tag["Locked"].as<bool>(false);
					tagComponent.LabelColor = tag["LabelColor"].as<uint32_t>(0);
					tagComponent.Active = tag["Active"].as<bool>(true);
					tagComponent.UserTag = tag["UserTag"].as<std::string>("");
				}

				if (entity["Folder"] && entity["Folder"].as<bool>(false))
					deserializedEntity.AddComponent<FolderComponent>();

				if (const auto parent = entity["Parent"])
					deserializedEntity.GetComponent<RelationshipComponent>().ParentHandle = parent.as<uint64_t>();

				if (const auto children = entity["Children"])
				{
					auto& childList = deserializedEntity.GetComponent<RelationshipComponent>().Children;
					childList.clear();
					for (const auto child : children)
					{
						if (const auto handle = child["Handle"])
							childList.emplace_back(handle.as<uint64_t>());
					}
				}

				if (const auto prefab = entity["PrefabComponent"])
				{
					auto& component = deserializedEntity.AddComponent<PrefabComponent>();
					component.PrefabID = AssetReference::ReadValue(prefab["Prefab"]);
					component.EntityID = prefab["Entity"].as<uint64_t>(0);
					component.Tracked = prefab["Tracked"].as<bool>(false);
					for (const auto& [key, ids] : { std::pair{ "Removed", &component.RemovedEntities }, std::pair{ "Reparented", &component.ReparentedEntities } })
					{
						if (const auto list = prefab[key])
						{
							for (const auto id : list)
								ids->emplace_back(id.as<uint64_t>(0));
						}
					}
				}

				if (const auto transform = entity["TransformComponent"])
				{
					auto& component = deserializedEntity.GetComponent<TransformComponent>();
					if (!transform["Position"] || !transform["Rotation"] || !transform["Scale"])
						return false;

					component.Translation = transform["Position"].as<glm::vec3>();
					component.SetRotationEuler(transform["Rotation"].as<glm::vec3>());
					component.Scale = transform["Scale"].as<glm::vec3>();
				}

				if (const auto native = entity["NativeScriptComponent"])
				{
					auto& component = deserializedEntity.AddComponent<NativeScriptComponent>();
					component.ScriptName = native["ScriptName"].as<std::string>("");
					component.Enabled = native["Enabled"].as<bool>(true);
				}

				if (const auto script = entity["ScriptComponent"])
				{
					auto& component = deserializedEntity.AddComponent<ScriptComponent>();
					component.Enabled = script["Enabled"].as<bool>(true);
					component.ClassName = script["ClassName"].as<std::string>("");
					component.ScriptID = script["ScriptID"].as<uint64_t>(
						component.ClassName.empty() ? 0 : (uint64_t)Hash::GenerateFNVHash(component.ClassName));

					// Applied now if the loaded assembly has the script, kept verbatim for the next save
					// (and for when it resolves) otherwise.
					scene->GetScriptStorage().RestoreEntityFields(component.ScriptID, deserializedEntity.GetUUID(),
						DeserializeStoredFields(script["StoredFields"]));
				}

				if (const auto mesh = entity["MeshComponent"])
				{
					auto& component = deserializedEntity.AddComponent<MeshComponent>();
					component.Mesh = AssetReference::ReadValue(mesh["AssetID"]);
				}

				if (const auto meshTag = entity["MeshTagComponent"])
				{
					auto& component = deserializedEntity.AddComponent<MeshTagComponent>();
					component.MeshEntity = meshTag["EntityID"].as<uint64_t>(0);
				}

				if (const auto submesh = entity["SubmeshComponent"])
				{
					auto& component = deserializedEntity.AddComponent<SubmeshComponent>();
					component.Mesh = AssetReference::ReadValue(submesh["AssetID"]);
					component.SubmeshIndex = submesh["SubmeshIndex"].as<uint32_t>(0);
					component.MaterialTable = DeserializeMaterialTable(submesh["MaterialTable"]);
					component.Visible = submesh["Visible"].as<bool>(true);
				}

				if (const auto staticMesh = entity["StaticMeshComponent"])
				{
					auto& component = deserializedEntity.AddComponent<StaticMeshComponent>();
					component.StaticMesh = GetDeserializedStaticMeshHandle(staticMesh, deserializedEntity);
					component.MaterialTable = DeserializeMaterialTable(staticMesh["MaterialTable"]);
					component.Visible = staticMesh["Visible"].as<bool>(true);
					component.MaxDrawDistance = std::max(staticMesh["MaxDrawDistance"].as<float>(0.0f), 0.0f);
				}

				if (const auto skeleton = entity["SkeletonComponent"])
				{
					auto& component = deserializedEntity.AddComponent<SkeletonComponent>();
					component.SkeletonAsset = AssetReference::ReadValue(skeleton["AssetID"]);
					component.Enabled = skeleton["Enabled"].as<bool>(true);
					component.DebugBone = skeleton["DebugBone"].as<std::string>("");
					component.DebugBendDegrees = skeleton["DebugBendDegrees"].as<float>(0.0f);
					component.Clip = AssetReference::ReadValue(skeleton["Clip"]);
					component.Graph = AssetReference::ReadValue(skeleton["Graph"]);
					component.StartTime = skeleton["StartTime"].as<float>(0.0f);
					component.Speed = skeleton["Speed"].as<float>(1.0f);
					component.Loop = skeleton["Loop"].as<bool>(true);
					component.PlayOnStart = skeleton["PlayOnStart"].as<bool>(true);
					component.FadeSeconds = skeleton["FadeSeconds"].as<float>(0.25f);
					component.RootMotion = skeleton["RootMotion"].as<bool>(false);
					component.RootBone = skeleton["RootBone"].as<std::string>("");
					component.UpdateDistance = std::max(skeleton["UpdateDistance"].as<float>(0.0f), 0.0f);
				}

				if (const auto camera = entity["CameraComponent"])
				{
					auto& component = deserializedEntity.AddComponent<CameraComponent>();
					const auto cameraProps = camera["Camera"];
					component.Camera.SetProjectionType((SceneCamera::ProjectionType)cameraProps["ProjectionType"].as<int>(0));
					component.Camera.SetDegPerspectiveVerticalFOV(cameraProps["PerspectiveFOV"].as<float>(45.0f));
					component.Camera.SetPerspectiveNearClip(cameraProps["PerspectiveNear"].as<float>(0.1f));
					component.Camera.SetPerspectiveFarClip(cameraProps["PerspectiveFar"].as<float>(1000.0f));
					component.Camera.SetOrthographicSize(cameraProps["OrthographicSize"].as<float>(10.0f));
					component.Camera.SetOrthographicNearClip(cameraProps["OrthographicNear"].as<float>(-1.0f));
					component.Camera.SetOrthographicFarClip(cameraProps["OrthographicFar"].as<float>(1.0f));
					component.Camera.SetPixelsPerUnit(cameraProps["PixelsPerUnit"].as<float>(100.0f));
					component.Camera.SetReferenceHeight(cameraProps["ReferenceHeight"].as<float>(180.0f));
					component.Camera.SetPixelPerfect(cameraProps["PixelPerfect"].as<bool>(false));
					component.Primary = camera["Primary"].as<bool>(true);
					component.FixedAspectRatio = camera["FixedAspectRatio"].as<bool>(false);
					component.SolidBackground = camera["SolidBackground"].as<bool>(false);
					component.BackgroundColor = camera["BackgroundColor"].as<glm::vec4>(component.BackgroundColor);
				}

				if (const auto light = entity["DirectionalLightComponent"])
				{
					auto& component = deserializedEntity.AddComponent<DirectionalLightComponent>();
					component.Enabled = light["Enabled"].as<bool>(true);
					component.Intensity = light["Intensity"].as<float>(1.0f);
					component.Radiance = light["Radiance"].as<glm::vec3>(glm::vec3(1.0f));
					component.Unit = static_cast<LightUnit>(light["Unit"].as<uint32_t>(static_cast<uint32_t>(LightUnit::Unitless)));
					component.ColorTemperature = light["ColorTemperature"].as<float>(6500.0f);
					component.UseColorTemperature = light["UseColorTemperature"].as<bool>(false);
					component.CastShadows = light["CastShadows"].as<bool>(true);
					component.SoftShadows = light["SoftShadows"].as<bool>(true);
					component.LightSize = light["LightSize"].as<float>(0.5f);
					component.ShadowAmount = light["ShadowAmount"].as<float>(1.0f);
					component.ShadowDistance = light["ShadowDistance"].as<float>(0.0f);
					component.ShadowResolutionTier = light["ShadowResolutionTier"].as<uint32_t>(2);
				}

				if (const auto light = entity["PointLightComponent"])
				{
					auto& component = deserializedEntity.AddComponent<PointLightComponent>();
					component.MaxDrawDistance = std::max(light["MaxDrawDistance"].as<float>(0.0f), 0.0f);
					component.Enabled = light["Enabled"].as<bool>(true);
					component.Radiance = light["Radiance"].as<glm::vec3>(glm::vec3(1.0f));
					component.Intensity = light["Intensity"].as<float>(1.0f);
					component.Unit = static_cast<LightUnit>(light["Unit"].as<uint32_t>(static_cast<uint32_t>(LightUnit::Unitless)));
					component.ColorTemperature = light["ColorTemperature"].as<float>(6500.0f);
					component.UseColorTemperature = light["UseColorTemperature"].as<bool>(false);
					component.CastsShadows = light["CastShadows"].as<bool>(true);
					component.SoftShadows = light["SoftShadows"].as<bool>(true);
					component.MinRadius = light["MinRadius"].as<float>(1.0f);
					component.Radius = light["Radius"].as<float>(10.0f);
					component.LightSize = light["LightSize"].as<float>(0.5f);
					component.Falloff = light["Falloff"].as<float>(1.0f);
				}

				if (const auto light = entity["SpotLightComponent"])
				{
					auto& component = deserializedEntity.AddComponent<SpotLightComponent>();
					component.MaxDrawDistance = std::max(light["MaxDrawDistance"].as<float>(0.0f), 0.0f);
					component.Enabled = light["Enabled"].as<bool>(true);
					component.Radiance = light["Radiance"].as<glm::vec3>(glm::vec3(1.0f));
					component.Intensity = light["Intensity"].as<float>(1.0f);
					component.Unit = static_cast<LightUnit>(light["Unit"].as<uint32_t>(static_cast<uint32_t>(LightUnit::Unitless)));
					component.ColorTemperature = light["ColorTemperature"].as<float>(6500.0f);
					component.UseColorTemperature = light["UseColorTemperature"].as<bool>(false);
					component.Range = light["Range"].as<float>(10.0f);
					component.Angle = light["Angle"].as<float>(60.0f);
					component.AngleAttenuation = light["AngleAttenuation"].as<float>(5.0f);
					component.CastsShadows = light["CastsShadows"].as<bool>(false);
					component.SoftShadows = light["SoftShadows"].as<bool>(false);
					component.Falloff = light["Falloff"].as<float>(1.0f);
					component.ShadowDistance = light["ShadowDistance"].as<float>(0.0f);
					component.ShadowResolutionTier = light["ShadowResolutionTier"].as<uint32_t>(1);
				}

				if (const auto light = entity["AreaLightComponent"])
				{
					auto& component = deserializedEntity.AddComponent<AreaLightComponent>();
					component.MaxDrawDistance = std::max(light["MaxDrawDistance"].as<float>(0.0f), 0.0f);
					component.Enabled = light["Enabled"].as<bool>(true);
					const uint32_t shape = light["Shape"].as<uint32_t>(static_cast<uint32_t>(AreaLightShape::Rect));
					component.Shape = shape <= static_cast<uint32_t>(AreaLightShape::Tube) ? static_cast<AreaLightShape>(shape) : AreaLightShape::Rect;
					component.Radiance = light["Radiance"].as<glm::vec3>(glm::vec3(1.0f));
					component.Intensity = light["Intensity"].as<float>(1.0f);
					component.Unit = static_cast<LightUnit>(light["Unit"].as<uint32_t>(static_cast<uint32_t>(LightUnit::Unitless)));
					component.ColorTemperature = light["ColorTemperature"].as<float>(6500.0f);
					component.UseColorTemperature = light["UseColorTemperature"].as<bool>(false);
					component.Width = light["Width"].as<float>(1.0f);
					component.Height = light["Height"].as<float>(1.0f);
					component.Radius = light["Radius"].as<float>(0.5f);
					component.Length = light["Length"].as<float>(1.0f);
					component.TwoSided = light["TwoSided"].as<bool>(false);
					component.Range = light["Range"].as<float>(10.0f);
					component.CastsShadows = light["CastsShadows"].as<bool>(false);
					component.SoftShadows = light["SoftShadows"].as<bool>(true);
				}

				if (const auto probe = entity["ReflectionProbeComponent"])
				{
					auto& component = deserializedEntity.AddComponent<ReflectionProbeComponent>();
					component.Enabled = probe["Enabled"].as<bool>(true);
					component.Size = glm::max(probe["Size"].as<glm::vec3>(component.Size), glm::vec3(0.01f));
					component.BlendDistance = probe["BlendDistance"].as<float>(component.BlendDistance);
					component.Intensity = probe["Intensity"].as<float>(1.0f);
					if (const auto baked = probe["BakedEnvironment"])
						component.BakedEnvironment = AssetReference::ReadValue(baked);
				}

				if (const auto water = entity["WaterComponent"])
				{
					auto& component = deserializedEntity.AddComponent<WaterComponent>();
					component.Shape = static_cast<WaterShape>(std::min(water["Shape"].as<uint32_t>(0u), 2u));
					component.Enabled = water["Enabled"].as<bool>(component.Enabled);
					component.Size = water["Size"].as<glm::vec2>(component.Size);
					component.RiverWidth = water["RiverWidth"].as<float>(component.RiverWidth);
					component.FlowSpeed = water["FlowSpeed"].as<float>(component.FlowSpeed);
					component.Colour = water["Colour"].as<glm::vec3>(component.Colour);
					component.Clarity = water["Clarity"].as<float>(component.Clarity);
					component.WaveHeight = water["WaveHeight"].as<float>(component.WaveHeight);
					component.WaveLength = water["WaveLength"].as<float>(component.WaveLength);
					component.WaveSpeed = water["WaveSpeed"].as<float>(component.WaveSpeed);
					component.WindDirection = water["WindDirection"].as<float>(component.WindDirection);
					component.Roughness = water["Roughness"].as<float>(component.Roughness);
					component.ShoreFoam = water["ShoreFoam"].as<float>(component.ShoreFoam);
					component.CrestFoam = water["CrestFoam"].as<float>(component.CrestFoam);
					component.Caustics = water["Caustics"].as<float>(component.Caustics);
					component.Buoyancy = water["Buoyancy"].as<bool>(component.Buoyancy);
					component.Density = water["Density"].as<float>(component.Density);
					component.Drag = water["Drag"].as<float>(component.Drag);
				}

				if (const auto volume = entity["FogVolumeComponent"])
				{
					auto& component = deserializedEntity.AddComponent<FogVolumeComponent>();
					component.Enabled = volume["Enabled"].as<bool>(true);
					component.Shape = static_cast<FogVolumeShape>(std::min(volume["Shape"].as<uint32_t>(0u), 1u));
					component.Blend = static_cast<FogVolumeBlend>(std::min(volume["Blend"].as<uint32_t>(0u), 1u));
					component.Size = volume["Size"].as<glm::vec3>(component.Size);
					component.Albedo = volume["Albedo"].as<glm::vec3>(component.Albedo);
					component.Wind = volume["Wind"].as<glm::vec3>(component.Wind);
					component.Density = volume["Density"].as<float>(component.Density);
					component.Anisotropy = volume["Anisotropy"].as<float>(component.Anisotropy);
					component.Softness = volume["Softness"].as<float>(component.Softness);
					component.AmbientIntensity = volume["AmbientIntensity"].as<float>(component.AmbientIntensity);
					component.EmissiveIntensity = volume["EmissiveIntensity"].as<float>(component.EmissiveIntensity);
					component.NoiseStrength = volume["NoiseStrength"].as<float>(component.NoiseStrength);
					component.NoiseScale = volume["NoiseScale"].as<float>(component.NoiseScale);
				}

				if (const auto lightning = entity["LightningComponent"])
				{
					auto& component = deserializedEntity.AddComponent<LightningComponent>();
					component.Enabled = lightning["Enabled"].as<bool>(true);
					component.Colour = lightning["Colour"].as<glm::vec3>(component.Colour);
					component.Intensity = lightning["Intensity"].as<float>(component.Intensity);
					component.Radius = lightning["Radius"].as<float>(component.Radius);
					component.Interval = lightning["Interval"].as<float>(component.Interval);
					component.Duration = lightning["Duration"].as<float>(component.Duration);
					component.BoltLength = lightning["BoltLength"].as<float>(0.0f);
				}

				if (const auto decal = entity["DecalComponent"])
				{
					auto& component = deserializedEntity.AddComponent<DecalComponent>();
					component.MaxDrawDistance = std::max(decal["MaxDrawDistance"].as<float>(0.0f), 0.0f);
					component.Enabled = decal["Enabled"].as<bool>(true);
					if (const auto material = decal["Material"])
						component.Material = AssetReference::ReadValue(material);
					component.Size = glm::max(decal["Size"].as<glm::vec3>(component.Size), glm::vec3(0.01f));
					component.Opacity = decal["Opacity"].as<float>(1.0f);
					component.NormalStrength = decal["NormalStrength"].as<float>(1.0f);
					component.AffectSurface = decal["AffectSurface"].as<bool>(true);
					component.AngleLimit = decal["AngleLimit"].as<float>(70.0f);
					component.SortOrder = decal["SortOrder"].as<int32_t>(0);
				}

				if (const auto cloud = entity["VolumetricCloudComponent"])
				{
					auto& component = deserializedEntity.AddComponent<VolumetricCloudComponent>();
					component.Enabled = cloud["Enabled"].as<bool>(true);
					component.Shape.Seed = cloud["Seed"].as<uint32_t>(component.Shape.Seed);
					component.Shape.EllipsoidCount = std::min(cloud["EllipsoidCount"].as<uint32_t>(component.Shape.EllipsoidCount), MaxCloudEllipsoids);
					component.Shape.Extents = glm::max(cloud["Extents"].as<glm::vec3>(component.Shape.Extents), glm::vec3(0.1f));
					component.Shape.DropCoreEllipsoids = cloud["DropCoreEllipsoids"].as<bool>(false);
					component.Softness = cloud["Softness"].as<float>(component.Softness);
					component.Fluid.Enabled = cloud["FluidSimulation"].as<bool>(false);
					component.Fluid.Growth = std::clamp(cloud["FluidGrowth"].as<float>(component.Fluid.Growth), 0.0f, 1.0f);
					component.Fluid.Turbulence = std::clamp(cloud["FluidTurbulence"].as<float>(component.Fluid.Turbulence), 0.0f, 1.0f);
					component.Erosion = cloud["Erosion"].as<float>(component.Erosion);
					component.NoiseScale = cloud["NoiseScale"].as<float>(component.NoiseScale);
					component.Wind = cloud["Wind"].as<glm::vec3>(component.Wind);
					ReadVolumeMaterial(cloud["Material"], component.Material);
					component.ShadowDensityScale = cloud["ShadowDensityScale"].as<float>(component.ShadowDensityScale);
				}

				if (const auto node = entity["WindComponent"])
				{
					auto& component = deserializedEntity.AddComponent<WindComponent>();
					component.Enabled = node["Enabled"].as<bool>(component.Enabled);
					component.Direction = node["Direction"].as<float>(component.Direction);
					component.Speed = glm::clamp(node["Speed"].as<float>(component.Speed), 0.0f, 60.0f);
					component.GustSize = glm::clamp(node["GustSize"].as<float>(component.GustSize), 1.0f, 500.0f);
					component.Gustiness = glm::clamp(node["Gustiness"].as<float>(component.Gustiness), 0.0f, 1.0f);
				}

				if (const auto node = entity["TreeComponent"])
				{
					auto& component = deserializedEntity.AddComponent<TreeComponent>();
					component.CrownWidth = glm::clamp(node["CrownWidth"].as<float>(1.0f), 0.5f, 1.5f);
					component.LeafDensity = glm::clamp(node["LeafDensity"].as<float>(1.0f), 0.5f, 1.5f);
					component.TrunkWidth = glm::clamp(node["TrunkWidth"].as<float>(1.0f), 0.5f, 1.5f);
					component.Competition = node["Competition"].as<bool>(true);
					component.Species = static_cast<TreeSpecies>(glm::clamp(node["Species"].as<int32_t>(0), 0, static_cast<int32_t>(TreeSpecies::Count) - 1));
					component.Seed = node["Seed"].as<uint32_t>(component.Seed);
					component.Quality = glm::clamp(node["Quality"].as<float>(component.Quality), 0.05f, 2.0f);
					component.Age = glm::clamp(node["Age"].as<float>(component.Age), 0.0f, 1.0f);
					component.Condition = static_cast<TreeCondition>(glm::clamp(node["Condition"].as<int32_t>(0), 0, static_cast<int32_t>(TreeCondition::Count) - 1));
					if (const auto bark = node["BarkMaterial"])
						component.BarkMaterial = AssetReference::ReadValue(bark);
					if (const auto leaf = node["LeafMaterial"])
						component.LeafMaterial = AssetReference::ReadValue(leaf);
					component.Visible = node["Visible"].as<bool>(component.Visible);
				}

				if (const auto node = entity["GrassPusherComponent"])
				{
					auto& component = deserializedEntity.AddComponent<GrassPusherComponent>();
					component.Radius = glm::clamp(node["Radius"].as<float>(component.Radius), 0.0f, 8.0f);
					component.Strength = glm::clamp(node["Strength"].as<float>(component.Strength), 0.0f, 1.0f);
					component.LeavesTracks = node["LeavesTracks"].as<bool>(component.LeavesTracks);
				}

				if (const auto layer = entity["CloudLayerComponent"])
				{
					auto& component = deserializedEntity.AddComponent<CloudLayerComponent>();
					component.Enabled = layer["Enabled"].as<bool>(false);
					component.WeatherScale = std::max(layer["WeatherScale"].as<float>(component.WeatherScale), 1.0f);
					component.Seed = layer["Seed"].as<uint32_t>(component.Seed);
					component.ShadowDensityScale = layer["ShadowDensityScale"].as<float>(component.ShadowDensityScale);
					for (size_t i = 0; i < component.Layers.size(); i++)
					{
						const auto node = layer[CloudLayerKeys[i]];
						if (!node)
							continue;
						CloudLayer& sheet = component.Layers[i];
						sheet.Enabled = node["Enabled"].as<bool>(sheet.Enabled);
						sheet.BaseAltitude = node["BaseAltitude"].as<float>(sheet.BaseAltitude);
						sheet.Thickness = std::max(node["Thickness"].as<float>(sheet.Thickness), 1.0f);
						sheet.CoverageMin = node["CoverageMin"].as<float>(sheet.CoverageMin);
						sheet.CoverageMax = node["CoverageMax"].as<float>(sheet.CoverageMax);
						sheet.CloudType = node["CloudType"].as<float>(sheet.CloudType);
						sheet.NoiseScale = std::max(node["NoiseScale"].as<float>(sheet.NoiseScale), 1.0f);
						sheet.DetailScale = std::max(node["DetailScale"].as<float>(sheet.DetailScale), 1.0f);
						sheet.Erosion = node["Erosion"].as<float>(sheet.Erosion);
						sheet.Stretch = std::max(node["Stretch"].as<float>(sheet.Stretch), 1.0f);
						sheet.Wind = node["Wind"].as<glm::vec3>(sheet.Wind);
						ReadVolumeMaterial(node["Material"], sheet.Material);
					}
				}

				if (const auto skyLight = entity["SkyLightComponent"])
				{
					auto& component = deserializedEntity.AddComponent<SkyLightComponent>();
					component.Enabled = skyLight["Enabled"].as<bool>(true);
					component.SceneEnvironment = AssetReference::ReadValue(skyLight["EnvironmentMap"]);
					component.Intensity = skyLight["Intensity"].as<float>(1.0f);
					component.Lod = skyLight["Lod"].as<float>(0.0f);
					component.Rotation = skyLight["Rotation"].as<float>(0.0f);
					component.DynamicSky = skyLight["DynamicSky"].as<bool>(false);
					component.AtmosphericSunlight = skyLight["AtmosphericSunlight"].as<bool>(false);
					component.SunFollowsLight = skyLight["SunFollowsLight"].as<bool>(true);
					component.Stars = skyLight["Stars"].as<float>(0.0f);
					component.MoonSize = skyLight["MoonSize"].as<float>(0.0f);
					component.TurbidityAzimuthInclination = skyLight["TurbidityAzimuthInclination"].as<glm::vec3>(SkyLightComponent().TurbidityAzimuthInclination);
					// Older scenes could hold these angles in degrees: anything past a full turn in radians was read as degrees.
					for (float* angle : { &component.TurbidityAzimuthInclination.y, &component.TurbidityAzimuthInclination.z })
					{
						if (glm::abs(*angle) > glm::two_pi<float>())
							*angle = glm::radians(*angle);
					}
				}

				if (const auto sprite = entity["SpriteRendererComponent"])
				{
					auto& component = deserializedEntity.AddComponent<SpriteRendererComponent>();
					component.Enabled = sprite["Enabled"].as<bool>(true);
					component.Color = sprite["Color"].as<glm::vec4>(glm::vec4(1.0f));
					component.Texture = AssetReference::ReadValue(sprite["Texture"]);
					component.TilingFactor = sprite["TilingFactor"].as<float>(1.0f);
					component.UVStart = sprite["UVStart"].as<glm::vec2>(glm::vec2{ 0.0f, 0.0f });
					component.UVEnd = sprite["UVEnd"].as<glm::vec2>(glm::vec2{ 1.0f, 1.0f });
					component.ScreenSpace = sprite["ScreenSpace"].as<bool>(false);
					component.Sheet = AssetReference::ReadValue(sprite["Sheet"]);
					component.SpriteIndex = sprite["SpriteIndex"].as<int32_t>(0);
					component.PointFilter = sprite["PointFilter"].as<bool>(false);
					component.FlipX = sprite["FlipX"].as<bool>(false);
					component.FlipY = sprite["FlipY"].as<bool>(false);
					component.SortingLayer = sprite["SortingLayer"].as<uint32_t>(0);
					component.OrderInLayer = sprite["OrderInLayer"].as<int32_t>(0);
				}

				if (const auto animator = entity["SpriteAnimatorComponent"])
				{
					auto& component = deserializedEntity.AddComponent<SpriteAnimatorComponent>();
					component.Enabled = animator["Enabled"].as<bool>(true);
					component.Clip = animator["Clip"].as<std::string>("");
					component.Playing = animator["Playing"].as<bool>(true);
					component.Speed = animator["Speed"].as<float>(1.0f);
				}

				if (const auto particlesNode = entity["ParticleSystemComponent"])
				{
					auto& component = deserializedEntity.AddComponent<ParticleSystemComponent>();
					component.MaxDrawDistance = std::max(particlesNode["MaxDrawDistance"].as<float>(0.0f), 0.0f);
					component.Enabled = particlesNode["Enabled"].as<bool>(true);
					component.Texture = AssetReference::ReadValue(particlesNode["Texture"]);
					component.Mesh = AssetReference::ReadValue(particlesNode["Mesh"]);
					component.Graph = AssetReference::ReadValue(particlesNode["Graph"]);
					component.Seed = particlesNode["Seed"].as<uint32_t>(1);
					component.PlayOnAwake = particlesNode["PlayOnAwake"].as<bool>(true);
					component.PreviewInEditor = particlesNode["PreviewInEditor"].as<bool>(false);
					component.FollowCamera = particlesNode["FollowCamera"].as<bool>(false);
					component.SortingLayer = particlesNode["SortingLayer"].as<uint32_t>(0);
					component.OrderInLayer = particlesNode["OrderInLayer"].as<int32_t>(0);
					ReadParticleSettings(particlesNode, component.Settings);
				}

				if (const auto terrainNode = entity["TerrainComponent"])
				{
					auto& component = deserializedEntity.AddComponent<TerrainComponent>();
					component.Terrain = AssetReference::ReadValue(terrainNode["Terrain"]);
					component.BladeGrass = terrainNode["BladeGrass"].as<bool>(false);
					component.GroundDepth = terrainNode["GroundDepth"].as<bool>(true);
					if (terrainNode["Recipe"])
						component.Recipe = AssetReference::ReadValue(terrainNode["Recipe"]);
					for (size_t layer = 0; layer < 4; layer++)
					{
						if (const auto grass = terrainNode["GrassType" + std::to_string(layer + 1)])
							component.GrassTypes[layer] = AssetReference::ReadValue(grass);
					}
					// A generated world is not a file: it is made again from its seed. Its water is saved as entities.
					component.WorldSeed = terrainNode["WorldSeed"].as<uint32_t>(0);
					component.World.Age = terrainNode["WorldAge"].as<float>(0.5f);
					component.World.MountainSeed = terrainNode["WorldMountainSeed"].as<uint32_t>(0);
					component.World.LandSeed = terrainNode["WorldLandSeed"].as<uint32_t>(0);
					component.World.Sea = terrainNode["WorldSea"].as<bool>(false);
					component.World.RealLand = terrainNode["WorldRealLand"].as<bool>(false);
				component.World.HeightMap = terrainNode["WorldHeightMap"].as<std::string>(std::string());
					component.World.HeightMapTop = terrainNode["WorldHeightMapTop"].as<float>(3000.0f);
					if (component.WorldSeed && !AssetManager::IsAssetHandleValid(component.Terrain))
					{
						const Ref<TerrainRecipe> recipe = component.Recipe ? AssetManager::GetAsset<TerrainRecipe>(component.Recipe) : nullptr;
						// About 15 s, so in the background: the scene opens at once and the ground follows.
						const auto edits = terrainNode["WorldEdits"];
						component.PendingWorldEdits = edits ? edits.as<std::string>(std::string()) : std::string();
						component.PendingWorld = std::async(std::launch::async,
							[seed = component.WorldSeed, tuning = component.World, saved = component.PendingWorldEdits,
							 shape = CompileWorldShape(component.WorldSeed, recipe.Raw(), component.World, Project::GetActiveAssetDirectory())]()
							{
								Ref<Terrain> world = BuildGeneratedTerrain(seed, shape, tuning).first;
								world->ApplyEdits(saved);
								return Ref<Asset>(world.As<Asset>());
							}).share();
					}
				}

				if (const auto tilemapNode = entity["TilemapComponent"])
				{
					auto& component = deserializedEntity.AddComponent<TilemapComponent>();
					component.Enabled = tilemapNode["Enabled"].as<bool>(true);
					component.TileSet = AssetReference::ReadValue(tilemapNode["TileSet"]);
					component.CellSize = tilemapNode["CellSize"].as<glm::vec2>(glm::vec2{ 1.0f, 1.0f });
					component.PointFilter = tilemapNode["PointFilter"].as<bool>(false);
					component.SortingLayer = tilemapNode["SortingLayer"].as<uint32_t>(0);
					component.OrderInLayer = tilemapNode["OrderInLayer"].as<int32_t>(0);
					component.Friction = tilemapNode["Friction"].as<float>(0.5f);
					component.Restitution = tilemapNode["Restitution"].as<float>(0.0f);
					component.RestitutionThreshold = tilemapNode["RestitutionThreshold"].as<float>(0.5f);
					component.IsTrigger = tilemapNode["IsTrigger"].as<bool>(false);
					component.Layers.clear();
					for (const auto& layerNode : tilemapNode["Layers"])
					{
						TilemapLayer& layer = component.Layers.emplace_back(layerNode["Name"].as<std::string>("Layer"));
						layer.Visible = layerNode["Visible"].as<bool>(true);
						layer.Collides = layerNode["Collides"].as<bool>(true);
						for (const auto& run : layerNode["Runs"])
						{
							// [y, x, tile, ...]: a malformed run is skipped rather than failing the whole scene.
							if (!run.IsSequence() || run.size() < 3)
								continue;
							std::vector<int32_t> numbers;
							for (const auto& number : run)
								numbers.push_back(number.as<int32_t>(-1));
							for (size_t i = 2; i < numbers.size(); i++)
								Tilemap::SetTile(layer, numbers[1] + static_cast<int32_t>(i - 2), numbers[0], numbers[i]);
						}
					}
				}

				if (const auto circle = entity["CircleRendererComponent"])
				{
					auto& component = deserializedEntity.AddComponent<CircleRendererComponent>();
					component.Enabled = circle["Enabled"].as<bool>(true);
					component.Color = circle["Color"].as<glm::vec4>(glm::vec4(1.0f));
					component.Thickness = circle["Thickness"].as<float>(1.0f);
					component.Fade = circle["Fade"].as<float>(0.005f);
					component.SortingLayer = circle["SortingLayer"].as<uint32_t>(0);
					component.OrderInLayer = circle["OrderInLayer"].as<int32_t>(0);
				}

				if (const auto text = entity["TextComponent"])
				{
					auto& component = deserializedEntity.AddComponent<TextComponent>();
					component.Enabled = text["Enabled"].as<bool>(true);
					component.TextString = text["TextString"].as<std::string>("");
					component.FontHandle = AssetReference::ReadValue(text["FontHandle"]);
					component.Color = text["Color"].as<glm::vec4>(glm::vec4(1.0f));
					component.LineSpacing = text["LineSpacing"].as<float>(0.0f);
					component.Kerning = text["Kerning"].as<float>(0.0f);
					component.MaxWidth = text["MaxWidth"].as<float>(10.0f);
					component.ScreenSpace = text["ScreenSpace"].as<bool>(false);
					component.DropShadow = text["DropShadow"].as<bool>(false);
					component.ShadowDistance = text["ShadowDistance"].as<float>(0.0f);
					component.ShadowColor = text["ShadowColor"].as<glm::vec4>(glm::vec4{ 0.0f, 0.0f, 0.0f, 1.0f });
					component.SortingLayer = text["SortingLayer"].as<uint32_t>(0);
					component.OrderInLayer = text["OrderInLayer"].as<int32_t>(0);
				}

				if (const auto canvasNode = entity["UICanvasComponent"])
				{
					auto& component = deserializedEntity.AddComponent<UICanvasComponent>();
					component.Enabled = canvasNode["Enabled"].as<bool>(true);
					component.ScaleMode = (UI::ScaleMode)canvasNode["ScaleMode"].as<int>((int)UI::ScaleMode::ScaleWithScreen);
					component.ReferenceResolution = canvasNode["ReferenceResolution"].as<glm::vec2>(glm::vec2{ 1920.0f, 1080.0f });
					component.ScaleFactor = canvasNode["ScaleFactor"].as<float>(1.0f);
					component.Match = canvasNode["Match"].as<float>(0.5f);
					component.SortOrder = canvasNode["SortOrder"].as<int32_t>(0);
				}

				if (const auto elementNode = entity["UIElementComponent"])
				{
					auto& component = deserializedEntity.AddComponent<UIElementComponent>();
					component.Visible = elementNode["Visible"].as<bool>(true);
					component.Rect.AnchorMin = elementNode["AnchorMin"].as<glm::vec2>(glm::vec2{ 0.5f });
					component.Rect.AnchorMax = elementNode["AnchorMax"].as<glm::vec2>(glm::vec2{ 0.5f });
					component.Rect.OffsetMin = elementNode["OffsetMin"].as<glm::vec2>(glm::vec2{ -50.0f });
					component.Rect.OffsetMax = elementNode["OffsetMax"].as<glm::vec2>(glm::vec2{ 50.0f });
					UI::LayoutGroup& layout = component.Layout;
					layout.Kind = (UI::LayoutKind)elementNode["LayoutKind"].as<int>((int)UI::LayoutKind::None);
					layout.Padding = elementNode["LayoutPadding"].as<glm::vec4>(glm::vec4{ 0.0f });
					layout.Spacing = elementNode["LayoutSpacing"].as<float>(0.0f);
					layout.CellSize = elementNode["LayoutCellSize"].as<glm::vec2>(glm::vec2{ 100.0f });
					layout.Columns = elementNode["LayoutColumns"].as<int32_t>(2);
					layout.Align = (UI::LayoutAlign)elementNode["LayoutAlign"].as<int>((int)UI::LayoutAlign::Start);
					layout.ExpandChildren = elementNode["LayoutExpand"].as<bool>(false);
				}

				if (const auto imageNode = entity["UIImageComponent"])
				{
					auto& component = deserializedEntity.AddComponent<UIImageComponent>();
					component.Color = imageNode["Color"].as<glm::vec4>(glm::vec4(1.0f));
					component.Texture = AssetReference::ReadValue(imageNode["Texture"]);
					component.PointFilter = imageNode["PointFilter"].as<bool>(false);
					component.SliceBorder = imageNode["SliceBorder"].as<glm::vec4>(glm::vec4{ 0.0f });
					component.SliceScale = imageNode["SliceScale"].as<float>(1.0f);
				}

				if (const auto widgetNode = entity["UIWidgetComponent"])
				{
					auto& component = deserializedEntity.AddComponent<UIWidgetComponent>();
					component.Kind = (UIWidgetKind)widgetNode["Kind"].as<int>((int)UIWidgetKind::Button);
					component.Interactable = widgetNode["Interactable"].as<bool>(true);
					component.StartFocused = widgetNode["StartFocused"].as<bool>(false);
					component.HoverTint = widgetNode["HoverTint"].as<glm::vec4>(component.HoverTint);
					component.PressedTint = widgetNode["PressedTint"].as<glm::vec4>(component.PressedTint);
					component.DisabledTint = widgetNode["DisabledTint"].as<glm::vec4>(component.DisabledTint);
					component.AccentColor = widgetNode["AccentColor"].as<glm::vec4>(component.AccentColor);
					component.Value = widgetNode["Value"].as<float>(0.0f);
					component.MinValue = widgetNode["MinValue"].as<float>(0.0f);
					component.MaxValue = widgetNode["MaxValue"].as<float>(1.0f);
					component.WholeNumbers = widgetNode["WholeNumbers"].as<bool>(false);
					component.Checked = widgetNode["Checked"].as<bool>(false);
					component.Placeholder = widgetNode["Placeholder"].as<std::string>("");
					component.MaxLength = widgetNode["MaxLength"].as<int32_t>(64);
					component.ScrollOffset = widgetNode["ScrollOffset"].as<float>(0.0f);
				}

				if (const auto uiTextNode = entity["UITextComponent"])
				{
					auto& component = deserializedEntity.AddComponent<UITextComponent>();
					component.Text = uiTextNode["Text"].as<std::string>("");
					component.FontHandle = AssetReference::ReadValue(uiTextNode["Font"]);
					component.Color = uiTextNode["Color"].as<glm::vec4>(glm::vec4(1.0f));
					component.Size = uiTextNode["Size"].as<float>(32.0f);
					component.LineSpacing = uiTextNode["LineSpacing"].as<float>(0.0f);
					component.AlignH = (UITextAlignH)uiTextNode["AlignH"].as<int>((int)UITextAlignH::Left);
					component.AlignV = (UITextAlignV)uiTextNode["AlignV"].as<int>((int)UITextAlignV::Top);
					component.Wrap = uiTextNode["Wrap"].as<bool>(true);
				}

				if (const auto rigidBody = entity["RigidBody2DComponent"])
				{
					auto& component = deserializedEntity.AddComponent<RigidBody2DComponent>();
					component.BodyType = (RigidBody2DComponent::Type)rigidBody["BodyType"].as<int>((int)RigidBody2DComponent::Type::Static);
					component.FixedRotation = rigidBody["FixedRotation"].as<bool>(false);
					component.Mass = rigidBody["Mass"].as<float>(1.0f);
					component.LinearDrag = rigidBody["LinearDrag"].as<float>(0.01f);
					component.AngularDrag = rigidBody["AngularDrag"].as<float>(0.05f);
					component.GravityScale = rigidBody["GravityScale"].as<float>(1.0f);
					component.IsBullet = rigidBody["IsBullet"].as<bool>(false);
				}

				if (const auto boxCollider = entity["BoxCollider2DComponent"])
				{
					auto& component = deserializedEntity.AddComponent<BoxCollider2DComponent>();
					component.Enabled = boxCollider["Enabled"].as<bool>(true);
					component.Offset = boxCollider["Offset"].as<glm::vec2>(glm::vec2{ 0.0f, 0.0f });
					component.Size = boxCollider["Size"].as<glm::vec2>(glm::vec2{ 0.5f, 0.5f });
					component.Density = boxCollider["Density"].as<float>(1.0f);
					component.Friction = boxCollider["Friction"].as<float>(1.0f);
					component.Restitution = boxCollider["Restitution"].as<float>(0.0f);
					component.RestitutionThreshold = boxCollider["RestitutionThreshold"].as<float>(0.5f);
					component.IsTrigger = boxCollider["IsTrigger"].as<bool>(false);
				}

				if (const auto circleCollider = entity["CircleCollider2DComponent"])
				{
					auto& component = deserializedEntity.AddComponent<CircleCollider2DComponent>();
					component.Enabled = circleCollider["Enabled"].as<bool>(true);
					component.Offset = circleCollider["Offset"].as<glm::vec2>(glm::vec2{ 0.0f, 0.0f });
					component.Radius = circleCollider["Radius"].as<float>(1.0f);
					component.Density = circleCollider["Density"].as<float>(1.0f);
					component.Friction = circleCollider["Friction"].as<float>(1.0f);
					component.Restitution = circleCollider["Restitution"].as<float>(0.0f);
					component.RestitutionThreshold = circleCollider["RestitutionThreshold"].as<float>(0.5f);
					component.IsTrigger = circleCollider["IsTrigger"].as<bool>(false);
				}

				if (const auto polygonCollider = entity["PolygonCollider2DComponent"])
				{
					auto& component = deserializedEntity.AddComponent<PolygonCollider2DComponent>();
					component.Enabled = polygonCollider["Enabled"].as<bool>(true);
					component.Points = polygonCollider["Points"].as<std::vector<glm::vec2>>(component.Points);
					component.Offset = polygonCollider["Offset"].as<glm::vec2>(glm::vec2{ 0.0f, 0.0f });
					component.Density = polygonCollider["Density"].as<float>(1.0f);
					component.Friction = polygonCollider["Friction"].as<float>(0.5f);
					component.Restitution = polygonCollider["Restitution"].as<float>(0.0f);
					component.RestitutionThreshold = polygonCollider["RestitutionThreshold"].as<float>(0.5f);
					component.IsTrigger = polygonCollider["IsTrigger"].as<bool>(false);
				}

				if (const auto capsuleCollider = entity["CapsuleCollider2DComponent"])
				{
					auto& component = deserializedEntity.AddComponent<CapsuleCollider2DComponent>();
					component.Enabled = capsuleCollider["Enabled"].as<bool>(true);
					component.Offset = capsuleCollider["Offset"].as<glm::vec2>(glm::vec2{ 0.0f, 0.0f });
					component.Radius = capsuleCollider["Radius"].as<float>(0.25f);
					component.Height = capsuleCollider["Height"].as<float>(1.0f);
					component.CapsuleDirection = static_cast<CapsuleCollider2DComponent::Direction>(capsuleCollider["Direction"].as<int>(0));
					component.Density = capsuleCollider["Density"].as<float>(1.0f);
					component.Friction = capsuleCollider["Friction"].as<float>(0.5f);
					component.Restitution = capsuleCollider["Restitution"].as<float>(0.0f);
					component.RestitutionThreshold = capsuleCollider["RestitutionThreshold"].as<float>(0.5f);
					component.IsTrigger = capsuleCollider["IsTrigger"].as<bool>(false);
				}

				if (const auto edgeCollider = entity["EdgeCollider2DComponent"])
				{
					auto& component = deserializedEntity.AddComponent<EdgeCollider2DComponent>();
					component.Enabled = edgeCollider["Enabled"].as<bool>(true);
					component.Points = edgeCollider["Points"].as<std::vector<glm::vec2>>(component.Points);
					component.Loop = edgeCollider["Loop"].as<bool>(false);
					component.Offset = edgeCollider["Offset"].as<glm::vec2>(glm::vec2{ 0.0f, 0.0f });
					component.Friction = edgeCollider["Friction"].as<float>(0.5f);
					component.Restitution = edgeCollider["Restitution"].as<float>(0.0f);
					component.RestitutionThreshold = edgeCollider["RestitutionThreshold"].as<float>(0.5f);
					component.IsTrigger = edgeCollider["IsTrigger"].as<bool>(false);
				}

				if (const auto jointNode = entity["Joint2DComponent"])
				{
					auto& component = deserializedEntity.AddComponent<Joint2DComponent>();
					component.Enabled = jointNode["Enabled"].as<bool>(true);
					component.JointType = static_cast<Joint2DComponent::Type>(jointNode["JointType"].as<int>(0));
					component.ConnectedEntity = jointNode["ConnectedEntity"].as<uint64_t>(0);
					component.Anchor = jointNode["Anchor"].as<glm::vec2>(glm::vec2{ 0.0f, 0.0f });
					component.ConnectedAnchor = jointNode["ConnectedAnchor"].as<glm::vec2>(glm::vec2{ 0.0f, 0.0f });
					component.CollideConnected = jointNode["CollideConnected"].as<bool>(false);
					component.AutoLength = jointNode["AutoLength"].as<bool>(true);
					component.Length = jointNode["Length"].as<float>(1.0f);
					component.Stiffness = jointNode["Stiffness"].as<float>(0.0f);
					component.Damping = jointNode["Damping"].as<float>(0.0f);
					component.EnableLimit = jointNode["EnableLimit"].as<bool>(false);
					component.LowerLimit = jointNode["LowerLimit"].as<float>(0.0f);
					component.UpperLimit = jointNode["UpperLimit"].as<float>(0.0f);
					component.EnableMotor = jointNode["EnableMotor"].as<bool>(false);
					component.MotorSpeed = jointNode["MotorSpeed"].as<float>(0.0f);
					component.MaxMotorForce = jointNode["MaxMotorForce"].as<float>(100.0f);
					component.Axis = jointNode["Axis"].as<glm::vec2>(glm::vec2{ 1.0f, 0.0f });
				}

				if (const auto jointNode = entity["JointComponent"])
			{
				auto& component = deserializedEntity.AddComponent<JointComponent>();
				const JointComponent defaults;
				component.Enabled = jointNode["Enabled"].as<bool>(defaults.Enabled);
				const int type = jointNode["JointType"].as<int>(static_cast<int>(defaults.JointType));
				if (type >= 0 && type <= static_cast<int>(JointComponent::Type::Distance))
					component.JointType = static_cast<JointComponent::Type>(type);
				component.ConnectedEntity = jointNode["ConnectedEntity"].as<uint64_t>(0);
				component.Anchor = jointNode["Anchor"].as<glm::vec3>(defaults.Anchor);
				component.ConnectedAnchor = jointNode["ConnectedAnchor"].as<glm::vec3>(defaults.ConnectedAnchor);
				component.Axis = jointNode["Axis"].as<glm::vec3>(defaults.Axis);
				component.CollideConnected = jointNode["CollideConnected"].as<bool>(defaults.CollideConnected);
				component.EnableLimit = jointNode["EnableLimit"].as<bool>(defaults.EnableLimit);
				component.LowerLimit = jointNode["LowerLimit"].as<float>(defaults.LowerLimit);
				component.UpperLimit = jointNode["UpperLimit"].as<float>(defaults.UpperLimit);
				component.EnableMotor = jointNode["EnableMotor"].as<bool>(defaults.EnableMotor);
				component.MotorSpeed = jointNode["MotorSpeed"].as<float>(defaults.MotorSpeed);
				component.MaxMotorForce = jointNode["MaxMotorForce"].as<float>(defaults.MaxMotorForce);
				component.AutoLength = jointNode["AutoLength"].as<bool>(defaults.AutoLength);
				component.Length = jointNode["Length"].as<float>(defaults.Length);
				component.Stiffness = jointNode["Stiffness"].as<float>(defaults.Stiffness);
				component.Damping = jointNode["Damping"].as<float>(defaults.Damping);
			}

			if (const auto rigidBody = entity["RigidBodyComponent"])
				{
					auto& component = deserializedEntity.AddComponent<RigidBodyComponent>();
					component.BodyType = (EBodyType)rigidBody["BodyType"].as<int>((int)EBodyType::Static);
					component.LayerID = rigidBody["LayerID"].as<uint32_t>(0);
					component.EnableDynamicTypeChange = rigidBody["EnableDynamicTypeChange"].as<bool>(false);
					component.Mass = rigidBody["Mass"].as<float>(1.0f);
					component.LinearDrag = rigidBody["LinearDrag"].as<float>(0.01f);
					component.AngularDrag = rigidBody["AngularDrag"].as<float>(0.05f);
					component.DisableGravity = rigidBody["DisableGravity"].as<bool>(false);
					component.IsTrigger = rigidBody["IsTrigger"].as<bool>(false);
					component.CollisionDetection = (ECollisionDetectionType)rigidBody["CollisionDetection"].as<int>((int)ECollisionDetectionType::Discrete);
					component.InitialLinearVelocity = rigidBody["InitialLinearVelocity"].as<glm::vec3>(glm::vec3(0.0f));
					component.InitialAngularVelocity = rigidBody["InitialAngularVelocity"].as<glm::vec3>(glm::vec3(0.0f));
					component.MaxLinearVelocity = rigidBody["MaxLinearVelocity"].as<float>(500.0f);
					component.MaxAngularVelocity = rigidBody["MaxAngularVelocity"].as<float>(50.0f);
					component.LockedAxes = (EActorAxis)rigidBody["LockedAxes"].as<uint32_t>((uint32_t)EActorAxis::None);
				}

				if (const auto characterController = entity["CharacterControllerComponent"])
				{
					auto& component = deserializedEntity.AddComponent<CharacterControllerComponent>();
					component.SlopeLimitDeg = characterController["SlopeLimitDeg"].as<float>(45.0f);
					component.StepOffset = characterController["StepOffset"].as<float>(0.5f);
					component.LayerID = characterController["LayerID"].as<uint32_t>(0);
					component.DisableGravity = characterController["DisableGravity"].as<bool>(false);
					component.ControlMovementInAir = characterController["ControlMovementInAir"].as<bool>(false);
					component.ControlRotationInAir = characterController["ControlRotationInAir"].as<bool>(false);
				}

				if (const auto compoundCollider = entity["CompoundColliderComponent"])
				{
					auto& component = deserializedEntity.AddComponent<CompoundColliderComponent>();
					component.IncludeStaticChildColliders = compoundCollider["IncludeStaticChildColliders"].as<bool>(true);
					component.IsImmutable = compoundCollider["IsImmutable"].as<bool>(true);
					if (const auto compoundedEntities = compoundCollider["CompoundedColliderEntities"])
					{
						for (const auto compoundedEntity : compoundedEntities)
							component.CompoundedColliderEntities.emplace_back(compoundedEntity.as<uint64_t>(0));
					}
				}

				if (const auto boxCollider = entity["BoxColliderComponent"])
				{
					auto& component = deserializedEntity.AddComponent<BoxColliderComponent>();
					component.Enabled = boxCollider["Enabled"].as<bool>(true);
					component.HalfSize = boxCollider["HalfSize"].as<glm::vec3>(glm::vec3{ 0.5f, 0.5f, 0.5f });
					component.Offset = boxCollider["Offset"].as<glm::vec3>(glm::vec3{ 0.0f, 0.0f, 0.0f });
					component.Material.Density = boxCollider["Density"].as<float>(1.0f);
					component.Material.Friction = boxCollider["Friction"].as<float>(0.5f);
					component.Material.Restitution = boxCollider["Restitution"].as<float>(0.0f);
				}

				if (const auto sphereCollider = entity["SphereColliderComponent"])
				{
					auto& component = deserializedEntity.AddComponent<SphereColliderComponent>();
					component.Enabled = sphereCollider["Enabled"].as<bool>(true);
					component.Radius = sphereCollider["Radius"].as<float>(0.5f);
					component.Offset = sphereCollider["Offset"].as<glm::vec3>(glm::vec3{ 0.0f, 0.0f, 0.0f });
					component.Material.Density = sphereCollider["Density"].as<float>(1.0f);
					component.Material.Friction = sphereCollider["Friction"].as<float>(0.5f);
					component.Material.Restitution = sphereCollider["Restitution"].as<float>(0.0f);
				}

				if (const auto capsuleCollider = entity["CapsuleColliderComponent"])
				{
					auto& component = deserializedEntity.AddComponent<CapsuleColliderComponent>();
					component.Enabled = capsuleCollider["Enabled"].as<bool>(true);
					component.Radius = capsuleCollider["Radius"].as<float>(0.5f);
					component.HalfHeight = capsuleCollider["HalfHeight"].as<float>(0.5f);
					component.Offset = capsuleCollider["Offset"].as<glm::vec3>(glm::vec3{ 0.0f, 0.0f, 0.0f });
					component.Material.Density = capsuleCollider["Density"].as<float>(1.0f);
					component.Material.Friction = capsuleCollider["Friction"].as<float>(0.5f);
					component.Material.Restitution = capsuleCollider["Restitution"].as<float>(0.0f);
				}

				if (const auto meshCollider = entity["MeshColliderComponent"])
				{
					auto& component = deserializedEntity.AddComponent<MeshColliderComponent>();
					component.Enabled = meshCollider["Enabled"].as<bool>(true);
					component.ColliderAsset = AssetReference::ReadValue(meshCollider["ColliderAsset"]);
					component.SubmeshIndex = meshCollider["SubmeshIndex"].as<uint32_t>(0);
					component.UseSharedShape = meshCollider["UseSharedShape"].as<bool>(false);
					const auto motion = meshCollider["AcousticMotion"] ? meshCollider["AcousticMotion"].as<uint32_t>() : 0;
					if (motion > static_cast<uint32_t>(AcousticGeometryMode::Disabled))
						throw std::runtime_error("Invalid mesh acoustic motion mode");
					component.AcousticMotion = static_cast<AcousticGeometryMode>(motion);
					component.Material.Density = meshCollider["Density"].as<float>(1.0f);
					component.Material.Friction = meshCollider["Friction"].as<float>(0.5f);
					component.Material.Restitution = meshCollider["Restitution"].as<float>(0.0f);
					if (!ParseAcousticMaterial(meshCollider["AcousticMaterial"].as<std::string>("Default"), component.Acoustic))
						throw std::runtime_error("Invalid mesh collider acoustic material");
					// Absent in scenes saved before inheritance existed: keep their explicit tag.
					component.AcousticFromMaterial = meshCollider["AcousticFromMaterial"].as<bool>(false);
					component.CollisionComplexity = (ECollisionComplexity)meshCollider["CollisionComplexity"].as<uint8_t>((uint8_t)ECollisionComplexity::Default);
				}

				if (const auto node = entity["MusicDirectorComponent"])
				{
					auto& music = deserializedEntity.AddComponent<MusicDirectorComponent>();
					music.Event = AudioEventRefSerializer::Read(node["Event"]);
					music.PlayOnAwake = node["PlayOnAwake"].as<bool>(music.PlayOnAwake);
					music.InitialState = node["InitialState"].as<std::string>(music.InitialState);
					music.Intensity = node["Intensity"].as<float>(music.Intensity);
					if (!std::isfinite(music.Intensity) || music.Intensity < 0.0f || music.Intensity > 1.0f)
						throw std::runtime_error("Music intensity must be finite and in [0, 1]");
				}

				if (const auto node = entity["AudioZoneComponent"])
				{
					auto& zone = deserializedEntity.AddComponent<AudioZoneComponent>();
					const auto shape = node["Shape"].as<uint32_t>(0);
					if (shape > static_cast<uint32_t>(AudioZoneShape::Collider))
						throw std::runtime_error("Invalid audio zone shape");
					zone.Shape = static_cast<AudioZoneShape>(shape);
					zone.Enabled = node["Enabled"].as<bool>(zone.Enabled);
					zone.Offset = node["Offset"].as<glm::vec3>(zone.Offset);
					zone.HalfExtents = node["HalfExtents"].as<glm::vec3>(zone.HalfExtents);
					zone.Radius = node["Radius"].as<float>(zone.Radius);
					zone.Priority = node["Priority"].as<float>(zone.Priority);
					zone.BlendDistance = node["BlendDistance"].as<float>(zone.BlendDistance);
					zone.FadeTime = node["FadeTime"].as<float>(zone.FadeTime);
					zone.Volume = node["Volume"].as<float>(zone.Volume);
					zone.AmbienceEvent = AudioEventRefSerializer::Read(node["AmbienceEvent"]);
					zone.Snapshot = AudioEventRefSerializer::Read(node["Snapshot"]);
					if (!AudioZoneSystem::Validate(zone))
						throw std::runtime_error("Invalid audio zone dimensions or blend settings");
				}

				if (const auto node = entity["AudioPortalComponent"])
				{
					auto& portal = deserializedEntity.AddComponent<AudioPortalComponent>();
					if (node["Enabled"])
						portal.Enabled = node["Enabled"].as<bool>();
					if (node["ZoneA"])
						portal.ZoneA = node["ZoneA"].as<uint64_t>();
					if (node["ZoneB"])
						portal.ZoneB = node["ZoneB"].as<uint64_t>();
					if (node["HalfExtents"])
						portal.HalfExtents = node["HalfExtents"].as<glm::vec3>();
					if (node["Open"])
						portal.Open = node["Open"].as<float>();
					if (node["BlendDistance"])
						portal.BlendDistance = node["BlendDistance"].as<float>();
					if (!ParseAcousticMaterial((node["Material"] ? node["Material"].as<std::string>() : "Wood"), portal.Material) || !AudioZoneSystem::Validate(portal))
						throw std::runtime_error("Invalid audio portal material, dimensions or open factor");
				}

				if (const auto surface = entity["AudioSurfaceComponent"])
				{
					auto& component = deserializedEntity.AddComponent<AudioSurfaceComponent>();
					if (!ParseAcousticMaterial(surface["Material"].as<std::string>("Default"), component.Material))
						throw std::runtime_error("Invalid audio surface material");
					component.PhysicsSounds = surface["PhysicsSounds"].as<bool>(true);
					component.AutoFootsteps = surface["AutoFootsteps"].as<bool>(false);
					component.StrideLength = surface["StrideLength"].as<float>(0.7f);
					component.GroundProbeDistance = surface["GroundProbeDistance"].as<float>(1.2f);
					component.FootstepWeight = surface["FootstepWeight"].as<float>(75.0f);
					if (!std::isfinite(component.StrideLength) || component.StrideLength <= 0.0f
						|| !std::isfinite(component.GroundProbeDistance) || component.GroundProbeDistance <= 0.0f
						|| !std::isfinite(component.FootstepWeight) || component.FootstepWeight <= 0.0f)
						throw std::runtime_error("Invalid footstep settings");
					component.FootstepOverride = AudioEventRefSerializer::Read(surface["FootstepOverride"]);
					component.ImpactOverride = AudioEventRefSerializer::Read(surface["ImpactOverride"]);
				}

				if (const auto audioSource = entity["AudioSourceComponent"])
				{
					auto& component = deserializedEntity.AddComponent<AudioSourceComponent>();
					component.Enabled = audioSource["Enabled"].as<bool>(true);
					component.LegacyAudio = audioSource["Audio"].as<uint64_t>(0);
					if (audioSource["Priority"])
						component.Priority = audioSource["Priority"].as<int>();
					if (audioSource["DistanceCulling"])
						component.DistanceCulling = audioSource["DistanceCulling"].as<bool>();
					if (component.Priority < 0 || component.Priority > 256)
						throw std::runtime_error("Audio priority must be in [0, 256]");

					auto& config = component.Config;
					config.VolumeMultiplier = audioSource["VolumeMultiplier"].as<float>(1.0f);
					config.PitchMultiplier = audioSource["PitchMultiplier"].as<float>(1.0f);
					config.PlayOnAwake = audioSource["PlayOnAwake"].as<bool>(true);
					component.LegacyLooping = audioSource["Looping"].as<bool>(false);

					// The Sound authors the 3D settings; a "Spatial" map replaces them for this source.
					// The flat keys older scenes still carry (Spatialization, AttenuationModel, RollOff,
					// Min/MaxGain, Min/MaxDistance, the cone angles, DopplerFactor) are ignored on
					// purpose: they were never heard, and reading them would change those scenes.
					if (const auto spatial = audioSource["Spatial"])
					{
						component.OverrideSpatial = true;
						component.Spatial.DeserializeYAML(spatial);
						if (const char* problem = component.Spatial.Validate())
							throw std::runtime_error(std::string("Audio Source 3D settings: ") + problem);
					}

					if (const auto overrides = audioSource["ParameterOverrides"])
					{
						for (const auto entry : overrides)
						{
							component.ParameterOverrides.emplace_back(
								entry["Name"].as<std::string>(std::string{}),
								entry["Value"].as<float>(0.0f));
						}
					}

					component.Event = AudioEventRefSerializer::ReadFlat(audioSource, "Event");
				}

				if (const auto audioListener = entity["AudioListenerComponent"])
				{
					auto& component = deserializedEntity.AddComponent<AudioListenerComponent>();
					component.Active = audioListener["Active"].as<bool>(true);
					// Legacy cone keys are intentionally ignored; old scenes retain listener 0.
					component.ListenerIndex = audioListener["ListenerIndex"].as<int>(0);
					component.Weight = audioListener["Weight"].as<float>(1.0f);
					component.UseAttenuationTarget = audioListener["UseAttenuationTarget"].as<bool>(false);
					component.AttenuationTarget = audioListener["AttenuationTarget"].as<uint64_t>(0);
				}
				}
				catch (const Yaml::Exception& e)
				{
					LUX_CORE_ERROR("Failed to deserialize scene components for {0}: {1}", GetEntityNameForLog(entity, entityIndex), e.what());
					return false;
				}
				catch (const std::exception& e)
				{
					LUX_CORE_ERROR("Failed to deserialize scene components for {0}: {1}", GetEntityNameForLog(entity, entityIndex), e.what());
					return false;
				}

				entityIndex++;
			}

			scene->SortEntities();
			return true;
		}

		static bool DeserializeEntities(const Yaml::Node& entities, Ref<Scene> scene)
		{
			if (!entities)
				return true;

			if (!entities.IsSequence())
			{
				LUX_CORE_ERROR("Scene has an invalid Entities block; expected a YAML sequence.");
				return false;
			}

			std::vector<Yaml::Node> list;
			list.reserve(entities.size());
			for (const Yaml::Node& entity : entities)
				list.push_back(entity);
			return DeserializeEntities(list, scene);
		}
	}

	SceneSerializer::SceneSerializer(const Ref<Scene>& scene)
		: m_Scene(scene)
	{
	}

	// Scene-level keys (everything except the Entities sequence). Written inside the caller's map,
	// so the full scene document and the undo metadata snapshot share one source.
	static void SerializeSceneMetadata(Yaml::Writer& out, const Ref<Scene>& scene)
	{
		out << Yaml::Key << FormatVersion::Key << Yaml::Value << FormatVersion::Current(FormatVersion::Kind::Scene);
		out << Yaml::Key << "Scene" << Yaml::Value << scene->GetName();
		if (const auto& settings = scene->GetPathTracingSettings(); settings != ScenePathTracingSettings{})
		{
			out << Yaml::Key << "PathTracing" << Yaml::Value << Yaml::BeginMap;
			out << Yaml::Key << "Enabled" << Yaml::Value << settings.Enabled;
			out << Yaml::Key << "MaxBounces" << Yaml::Value << settings.MaxBounces;
			out << Yaml::Key << "TargetSamples" << Yaml::Value << settings.TargetSamples;
			out << Yaml::Key << "RayReconstruction" << Yaml::Value << settings.RayReconstruction;
			out << Yaml::Key << "ReconstructionMode" << Yaml::Value << settings.ReconstructionMode;
			out << Yaml::Key << "ReconstructionSamples" << Yaml::Value << settings.ReconstructionSamples;
			out << Yaml::Key << "FireflyClamp" << Yaml::Value << settings.FireflyClamp;
			out << Yaml::Key << "Quality" << Yaml::Value << PathTraceQuality::Name(settings.Quality);
			out << Yaml::EndMap;
		}
		if (const auto& settings = scene->GetRayTracedGISettings(); settings != SceneRayTracedGISettings{})
		{
			out << Yaml::Key << "RayTracedGI" << Yaml::Value << Yaml::BeginMap;
			out << Yaml::Key << "Enabled" << Yaml::Value << settings.Enabled;
			out << Yaml::Key << "UseNRD" << Yaml::Value << settings.UseNRD;
			out << Yaml::Key << "RadianceCascades" << Yaml::Value << settings.RadianceCascades;
			out << Yaml::EndMap;
		}
		if (const auto& settings = scene->GetRayTracingSettings(); settings != SceneRayTracingSettings{})
		{
			out << Yaml::Key << "RayTracing" << Yaml::Value << Yaml::BeginMap;
			SceneRayTracingSettings::ForEachField([&](const char* name, auto member, float, float)
			{
				out << Yaml::Key << name << Yaml::Value << settings.*member;
			});
			out << Yaml::EndMap;
		}
		if (!scene->GetSoundBanks().empty())
		{
			out << Yaml::Key << "SoundBanks" << Yaml::Value << Yaml::Flow << Yaml::BeginSeq;
			for (const AssetHandle bank : scene->GetSoundBanks())
				AssetReference::WriteValue(out, bank);
			out << Yaml::EndSeq;
		}

		// Scene-wide post-processing. Previously authored per PostProcessVolume entity; the
		// volume system is gone, so it lives here as one block.
		{
			const PostProcessSettings& post = scene->GetPostProcessSettings();
			out << Yaml::Key << "PostProcess" << Yaml::Value << Yaml::BeginMap;
			out << Yaml::Key << "Exposure" << Yaml::Value << post.Exposure;
			out << Yaml::Key << "ExposureMode" << Yaml::Value << static_cast<uint32_t>(post.ExposureControl);
			out << Yaml::Key << "Aperture" << Yaml::Value << post.Aperture;
			out << Yaml::Key << "ShutterSpeed" << Yaml::Value << post.ShutterSpeed;
			out << Yaml::Key << "ISO" << Yaml::Value << post.ISO;
			out << Yaml::Key << "ExposureEV100" << Yaml::Value << post.ExposureEV100;
			out << Yaml::Key << "ExposureCompensation" << Yaml::Value << post.ExposureCompensation;
			out << Yaml::Key << "AutoMinEV100" << Yaml::Value << post.AutoMinEV100;
			out << Yaml::Key << "AutoMaxEV100" << Yaml::Value << post.AutoMaxEV100;
			out << Yaml::Key << "AutoAdaptationSpeedUp" << Yaml::Value << post.AutoAdaptationSpeedUp;
			out << Yaml::Key << "AutoAdaptationSpeedDown" << Yaml::Value << post.AutoAdaptationSpeedDown;
			out << Yaml::Key << "ColorFilter" << Yaml::Value << post.ColorFilter;
			out << Yaml::Key << "Saturation" << Yaml::Value << post.Saturation;
			out << Yaml::Key << "Contrast" << Yaml::Value << post.Contrast;
			out << Yaml::Key << "Gamma" << Yaml::Value << post.Gamma;
			out << Yaml::Key << "Tonemap" << Yaml::Value << static_cast<uint32_t>(post.Tonemap);
			out << Yaml::Key << "WhiteTemperature" << Yaml::Value << post.WhiteTemperature;
			out << Yaml::Key << "WhiteTint" << Yaml::Value << post.WhiteTint;
			out << Yaml::Key << "Lift" << Yaml::Value << post.Lift;
			out << Yaml::Key << "GradeGamma" << Yaml::Value << post.GradeGamma;
			out << Yaml::Key << "Gain" << Yaml::Value << post.Gain;
			const auto& fog = post.HeightFog;
			out << Yaml::Key << "HeightFog" << Yaml::Value << Yaml::BeginMap;
			out << Yaml::Key << "Enabled" << Yaml::Value << fog.Enabled;
			out << Yaml::Key << "Density" << Yaml::Value << fog.Density;
			out << Yaml::Key << "ReferenceHeight" << Yaml::Value << fog.ReferenceHeight;
			out << Yaml::Key << "HeightFalloff" << Yaml::Value << fog.HeightFalloff;
			out << Yaml::Key << "StartDistance" << Yaml::Value << fog.StartDistance;
			out << Yaml::Key << "MaxDistance" << Yaml::Value << fog.MaxDistance;
			out << Yaml::Key << "Colour" << Yaml::Value << fog.Colour;
			out << Yaml::EndMap;
			out << Yaml::Key << "Water" << Yaml::Value << Yaml::BeginMap;
			out << Yaml::Key << "Enabled" << Yaml::Value << post.Water.Enabled;
			out << Yaml::Key << "MarchSteps" << Yaml::Value << post.Water.MarchSteps;
			out << Yaml::Key << "ReflectionSteps" << Yaml::Value << post.Water.ReflectionSteps;
			out << Yaml::Key << "RayTracedReflections" << Yaml::Value << post.Water.RayTracedReflections;
			out << Yaml::Key << "LightShafts" << Yaml::Value << post.Water.LightShafts;
			out << Yaml::EndMap;
			out << Yaml::Key << "VolumetricFog" << Yaml::Value << Yaml::BeginMap;
			const auto& volumetric = post.VolumetricFog;
			out << Yaml::Key << "Enabled" << Yaml::Value << volumetric.Enabled;
			out << Yaml::Key << "Density" << Yaml::Value << volumetric.Density;
			out << Yaml::Key << "ReferenceHeight" << Yaml::Value << volumetric.ReferenceHeight;
			out << Yaml::Key << "HeightFalloff" << Yaml::Value << volumetric.HeightFalloff;
			out << Yaml::Key << "StartDistance" << Yaml::Value << volumetric.StartDistance;
			out << Yaml::Key << "Distance" << Yaml::Value << volumetric.Distance;
			out << Yaml::Key << "FarDistance" << Yaml::Value << volumetric.FarDistance;
			out << Yaml::Key << "Anisotropy" << Yaml::Value << volumetric.Anisotropy;
			out << Yaml::Key << "SecondOctave" << Yaml::Value << volumetric.SecondOctave;
			out << Yaml::Key << "BackScatter" << Yaml::Value << volumetric.BackScatter;
			out << Yaml::Key << "SunIntensity" << Yaml::Value << volumetric.SunIntensity;
			out << Yaml::Key << "AmbientIntensity" << Yaml::Value << volumetric.AmbientIntensity;
			out << Yaml::Key << "Smoothing" << Yaml::Value << volumetric.Smoothing;
			out << Yaml::Key << "Albedo" << Yaml::Value << volumetric.Albedo;
			out << Yaml::Key << "WaterDroplets" << Yaml::Value << volumetric.WaterDroplets;
			out << Yaml::Key << "MapDensity" << Yaml::Value << volumetric.MapDensity;
			out << Yaml::Key << "MapHeight" << Yaml::Value << volumetric.MapHeight;
			out << Yaml::Key << "MapFalloff" << Yaml::Value << volumetric.MapFalloff;
			out << Yaml::Key << "MapScale" << Yaml::Value << volumetric.MapScale;
			out << Yaml::Key << "MapCoverage" << Yaml::Value << volumetric.MapCoverage;
			out << Yaml::Key << "RainDensity" << Yaml::Value << volumetric.RainDensity;
			out << Yaml::Key << "RainHeight" << Yaml::Value << volumetric.RainHeight;
			out << Yaml::Key << "MapFollowsTerrain" << Yaml::Value << volumetric.MapFollowsTerrain;
			out << Yaml::Key << "AerialPerspective" << Yaml::Value << volumetric.AerialPerspective;
			out << Yaml::Key << "SkyOcclusion" << Yaml::Value << volumetric.SkyOcclusion;
			out << Yaml::Key << "TerrainShadows" << Yaml::Value << volumetric.TerrainShadows;
			out << Yaml::Key << "NoiseStrength" << Yaml::Value << volumetric.NoiseStrength;
			out << Yaml::Key << "NoiseScale" << Yaml::Value << volumetric.NoiseScale;
			out << Yaml::Key << "Wind" << Yaml::Value << volumetric.Wind;
			out << Yaml::Key << "Emissive" << Yaml::Value << volumetric.Emissive;
			out << Yaml::Key << "SunShadows" << Yaml::Value << volumetric.SunShadows;
			out << Yaml::Key << "LocalLights" << Yaml::Value << volumetric.LocalLights;
			out << Yaml::EndMap;
			out << Yaml::EndMap;
		}
	}

	// Scene-level keys (name, post-processing) - the read side of SerializeSceneMetadata.
	static bool DeserializeSceneMetadata(const Yaml::Node& data, Ref<Scene> scene)
	{
		try
		{
			scene->SetName(data["Scene"].as<std::string>());
		}
		catch (const Yaml::Exception& e)
		{
			LUX_CORE_ERROR("Failed to read scene name: {0}", e.what());
			return false;
		}

		std::vector<AssetHandle> banks;
		if (const auto list = data["SoundBanks"]; list && list.IsSequence())
		{
			for (const auto& bank : list)
				if (const AssetHandle handle = AssetReference::ReadValue(bank); handle && std::find(banks.begin(), banks.end(), handle) == banks.end())
					banks.push_back(handle);
		}
		scene->SetSoundBanks(std::move(banks));

		ScenePathTracingSettings pathTracing;
		if (const auto settings = data["PathTracing"]; settings && settings.IsMap())
		{
			pathTracing.Enabled = settings["Enabled"].as<bool>(pathTracing.Enabled);
			pathTracing.MaxBounces = std::clamp(settings["MaxBounces"].as<uint32_t>(pathTracing.MaxBounces), 1u, 16u);
			pathTracing.TargetSamples = std::clamp(settings["TargetSamples"].as<uint32_t>(pathTracing.TargetSamples), 1u, 65536u);
			pathTracing.RayReconstruction = settings["RayReconstruction"].as<bool>(pathTracing.RayReconstruction);
			pathTracing.ReconstructionMode = std::min(settings["ReconstructionMode"].as<uint32_t>(pathTracing.ReconstructionMode), 3u);
			pathTracing.ReconstructionSamples = std::clamp(settings["ReconstructionSamples"].as<uint32_t>(pathTracing.ReconstructionSamples), 1u, 16u);
			const float fireflyClamp = settings["FireflyClamp"].as<float>(pathTracing.FireflyClamp);
			if (std::isfinite(fireflyClamp))
				pathTracing.FireflyClamp = std::clamp(fireflyClamp, 0.0f, 65504.0f);
			// A scene saved before presets has no key: its values are its own, so it is Custom (they may equal High).
			pathTracing.Quality = settings["Quality"] ? PathTraceQuality::FromName(settings["Quality"].as<std::string>("Custom")) : PathTraceQuality::k_Custom;
		}
		scene->GetPathTracingSettings() = pathTracing;
		SceneRayTracedGISettings rayTracedGI;
		if (const auto settings = data["RayTracedGI"]; settings && settings.IsMap())
		{
			rayTracedGI.Enabled = settings["Enabled"].as<bool>(rayTracedGI.Enabled);
			rayTracedGI.UseNRD = settings["UseNRD"].as<bool>(rayTracedGI.UseNRD);
			rayTracedGI.RadianceCascades = settings["RadianceCascades"].as<bool>(rayTracedGI.RadianceCascades);
		}
		scene->GetRayTracedGISettings() = rayTracedGI;

		SceneRayTracingSettings rayTracing;
		if (const auto settings = data["RayTracing"]; settings && settings.IsMap())
		{
			SceneRayTracingSettings::ForEachField([&](const char* name, auto member, float min, float max)
			{
				auto& value = rayTracing.*member;
				using T = std::remove_reference_t<decltype(value)>;
				const auto node = settings[name];
				if (!node)
					return;
				const T read = node.template as<T>(value);
				// A hand-edited file must not ask the GPU for a billion rays.
				if constexpr (std::is_same_v<T, bool>)
					value = read;
				else if constexpr (std::is_same_v<T, glm::vec3>)
				{
					if (std::isfinite(read.x) && std::isfinite(read.y) && std::isfinite(read.z))
						value = glm::clamp(read, glm::vec3(min), glm::vec3(max));
				}
				else if (std::isfinite(static_cast<float>(read)))
					value = std::clamp(read, static_cast<T>(min), static_cast<T>(max));
			});
		}
		scene->GetRayTracingSettings() = rayTracing;

		// Absent in scenes written before post-processing moved off volumes; those simply
		// keep the struct defaults.
		PostProcessSettings post;
		if (auto postProcess = data["PostProcess"])
		{
			post.Exposure = postProcess["Exposure"].as<float>(post.Exposure);
			post.ExposureControl = static_cast<ExposureMode>(postProcess["ExposureMode"].as<uint32_t>(static_cast<uint32_t>(post.ExposureControl)));
			post.Aperture = postProcess["Aperture"].as<float>(post.Aperture);
			post.ShutterSpeed = postProcess["ShutterSpeed"].as<float>(post.ShutterSpeed);
			post.ISO = postProcess["ISO"].as<float>(post.ISO);
			post.ExposureEV100 = postProcess["ExposureEV100"].as<float>(post.ExposureEV100);
			post.ExposureCompensation = postProcess["ExposureCompensation"].as<float>(post.ExposureCompensation);
			post.AutoMinEV100 = postProcess["AutoMinEV100"].as<float>(post.AutoMinEV100);
			post.AutoMaxEV100 = postProcess["AutoMaxEV100"].as<float>(post.AutoMaxEV100);
			post.AutoAdaptationSpeedUp = postProcess["AutoAdaptationSpeedUp"].as<float>(post.AutoAdaptationSpeedUp);
			post.AutoAdaptationSpeedDown = postProcess["AutoAdaptationSpeedDown"].as<float>(post.AutoAdaptationSpeedDown);
			post.ColorFilter = postProcess["ColorFilter"].as<glm::vec3>(post.ColorFilter);
			post.Saturation = postProcess["Saturation"].as<float>(post.Saturation);
			post.Contrast = postProcess["Contrast"].as<float>(post.Contrast);
			post.Gamma = postProcess["Gamma"].as<float>(post.Gamma);
			post.Tonemap = static_cast<TonemapOperator>(postProcess["Tonemap"].as<uint32_t>(static_cast<uint32_t>(post.Tonemap)));
			post.WhiteTemperature = postProcess["WhiteTemperature"].as<float>(post.WhiteTemperature);
			post.WhiteTint = postProcess["WhiteTint"].as<float>(post.WhiteTint);
			post.Lift = postProcess["Lift"].as<glm::vec3>(post.Lift);
			post.GradeGamma = postProcess["GradeGamma"].as<glm::vec3>(post.GradeGamma);
			post.Gain = postProcess["Gain"].as<glm::vec3>(post.Gain);
			if (const auto heightFog = postProcess["HeightFog"])
			{
				auto& fog = post.HeightFog;
				fog.Enabled = heightFog["Enabled"].as<bool>(fog.Enabled);
				fog.Density = heightFog["Density"].as<float>(fog.Density);
				fog.ReferenceHeight = heightFog["ReferenceHeight"].as<float>(fog.ReferenceHeight);
				fog.HeightFalloff = heightFog["HeightFalloff"].as<float>(fog.HeightFalloff);
				fog.StartDistance = heightFog["StartDistance"].as<float>(fog.StartDistance);
				fog.MaxDistance = heightFog["MaxDistance"].as<float>(fog.MaxDistance);
				fog.Colour = heightFog["Colour"].as<glm::vec3>(fog.Colour);
			}
			if (const auto water = postProcess["Water"])
			{
				auto& settings = post.Water;
				settings.Enabled = water["Enabled"].as<bool>(settings.Enabled);
				settings.MarchSteps = water["MarchSteps"].as<int>(settings.MarchSteps);
				settings.ReflectionSteps = water["ReflectionSteps"].as<int>(settings.ReflectionSteps);
				settings.RayTracedReflections = water["RayTracedReflections"].as<bool>(settings.RayTracedReflections);
				settings.LightShafts = water["LightShafts"].as<bool>(settings.LightShafts);
			}
			if (const auto volumetric = postProcess["VolumetricFog"])
			{
				auto& fog = post.VolumetricFog;
				fog.Enabled = volumetric["Enabled"].as<bool>(fog.Enabled);
				fog.Density = volumetric["Density"].as<float>(fog.Density);
				fog.ReferenceHeight = volumetric["ReferenceHeight"].as<float>(fog.ReferenceHeight);
				fog.HeightFalloff = volumetric["HeightFalloff"].as<float>(fog.HeightFalloff);
				fog.StartDistance = volumetric["StartDistance"].as<float>(fog.StartDistance);
				fog.Distance = volumetric["Distance"].as<float>(fog.Distance);
				fog.FarDistance = volumetric["FarDistance"].as<float>(fog.FarDistance);
				fog.Anisotropy = volumetric["Anisotropy"].as<float>(fog.Anisotropy);
				fog.SecondOctave = volumetric["SecondOctave"].as<float>(fog.SecondOctave);
				fog.BackScatter = volumetric["BackScatter"].as<float>(fog.BackScatter);
				fog.SunIntensity = volumetric["SunIntensity"].as<float>(fog.SunIntensity);
				fog.AmbientIntensity = volumetric["AmbientIntensity"].as<float>(fog.AmbientIntensity);
				fog.Smoothing = volumetric["Smoothing"].as<float>(fog.Smoothing);
				fog.Albedo = volumetric["Albedo"].as<glm::vec3>(fog.Albedo);
				fog.MapDensity = volumetric["MapDensity"].as<float>(fog.MapDensity);
				fog.MapHeight = volumetric["MapHeight"].as<float>(fog.MapHeight);
				fog.MapFalloff = volumetric["MapFalloff"].as<float>(fog.MapFalloff);
				fog.MapScale = volumetric["MapScale"].as<float>(fog.MapScale);
				fog.MapCoverage = volumetric["MapCoverage"].as<float>(fog.MapCoverage);
				fog.RainDensity = volumetric["RainDensity"].as<float>(fog.RainDensity);
				fog.RainHeight = volumetric["RainHeight"].as<float>(fog.RainHeight);
				fog.MapFollowsTerrain = volumetric["MapFollowsTerrain"].as<bool>(fog.MapFollowsTerrain);
				fog.AerialPerspective = volumetric["AerialPerspective"].as<float>(fog.AerialPerspective);
				fog.SkyOcclusion = volumetric["SkyOcclusion"].as<bool>(fog.SkyOcclusion);
				fog.TerrainShadows = volumetric["TerrainShadows"].as<bool>(fog.TerrainShadows);
				fog.NoiseStrength = volumetric["NoiseStrength"].as<float>(fog.NoiseStrength);
				fog.WaterDroplets = volumetric["WaterDroplets"].as<float>(fog.WaterDroplets);
				fog.NoiseScale = volumetric["NoiseScale"].as<float>(fog.NoiseScale);
				fog.Wind = volumetric["Wind"].as<glm::vec3>(fog.Wind);
				fog.Emissive = volumetric["Emissive"].as<glm::vec3>(fog.Emissive);
				fog.SunShadows = volumetric["SunShadows"].as<bool>(fog.SunShadows);
				fog.LocalLights = volumetric["LocalLights"].as<bool>(fog.LocalLights);
			}
		}
		scene->SetPostProcessSettings(post);

		return true;
	}

	void SceneSerializer::SerializeToYAML(Yaml::Writer& out)
	{
		out << Yaml::BeginMap;
		SerializeSceneMetadata(out, m_Scene);

		out << Yaml::Key << "Entities" << Yaml::Value << Yaml::BeginSeq;

		// Deserialize creates entities in file order, and registry.each visits the newest first, so the file
		// order is the reverse of each(). Writing it unreversed flipped the whole file on every save.
		std::vector<entt::entity> entities;
		m_Scene->m_Registry.each([&](entt::entity entityID)
		{
			if (m_Scene->m_Registry.has<IDComponent>(entityID))
				entities.push_back(entityID);
		});
		std::reverse(entities.begin(), entities.end());
		for (auto entityID : entities)
			SerializeEntity(out, { entityID, m_Scene.get() });

		out << Yaml::EndSeq;
		out << Yaml::EndMap;
	}

	std::string SceneSerializer::SerializeToString()
	{
		Yaml::Writer out;
		SerializeToYAML(out);
		return std::string(out.c_str());
	}

	std::map<UUID, std::string> SceneSerializer::SerializeEntitySnapshots(std::string& outMeta)
	{
		LUX_PROFILE_FUNCTION("SceneSerializer::SerializeEntitySnapshots");

		// Emit each entity block and the scene metadata straight into their own strings. This runs
		// on every undoable edit, so it must not round-trip the whole scene through one document
		// and parse it back: on a ~7k-entity scene that tripled the YAML work and froze the
		// editor for seconds per edit. SerializeEntity is deterministic for unchanged state, which
		// is all the undo diff needs; the blocks reload through DeserializeFromSnapshots.
		std::map<UUID, std::string> snapshots;

		auto view = m_Scene->m_Registry.view<IDComponent>();
		for (auto entityID : view)
		{
			Entity entity{ entityID, m_Scene.get() };
			Yaml::Writer entityOut;
			SerializeEntity(entityOut, entity);
			snapshots.emplace(entity.GetUUID(), entityOut.c_str());
		}

		Yaml::Writer metaOut;
		metaOut << Yaml::BeginMap;
		SerializeSceneMetadata(metaOut, m_Scene);
		metaOut << Yaml::EndMap;
		outMeta = metaOut.c_str();

		return snapshots;
	}

	std::map<UUID, std::string> SceneSerializer::SerializeEntitySnapshots(const std::vector<UUID>& entityIDs, std::string& outMeta)
	{
		LUX_PROFILE_FUNCTION("SceneSerializer::SerializeEntitySnapshots(subset)");

		std::map<UUID, std::string> snapshots;
		for (UUID entityID : entityIDs)
		{
			Entity entity = m_Scene->TryGetEntityWithUUID(entityID);
			if (!entity)
				continue;

			Yaml::Writer entityOut;
			SerializeEntity(entityOut, entity);
			snapshots.emplace(entityID, entityOut.c_str());
		}

		Yaml::Writer metaOut;
		metaOut << Yaml::BeginMap;
		SerializeSceneMetadata(metaOut, m_Scene);
		metaOut << Yaml::EndMap;
		outMeta = metaOut.c_str();

		return snapshots;
	}

	std::unordered_set<std::string> SceneSerializer::GetOverriddenComponentKeys(Entity instance, Entity prefabSource)
	{
		std::unordered_set<std::string> result;
		if (!instance || !prefabSource)
			return result;

		// Identity/hierarchy keys always differ between an instance and its source — never overrides.
		static const std::unordered_set<std::string> ignored = {
			"Entity", "Parent", "Children", "PrefabComponent", "TagComponent"
		};

		Yaml::Writer instOut, srcOut;
		SerializeEntity(instOut, instance);
		SerializeEntity(srcOut, prefabSource);
		const Yaml::Node instNode = Yaml::Load(instOut.c_str());
		Yaml::Node srcNode = Yaml::Load(srcOut.c_str());
		if (prefabSource.HasComponent<AudioListenerComponent>())
		{
			// Compare in the instance's UUID space; remapped references are not user overrides.
			if (Yaml::Node target = srcNode["AudioListenerComponent"]["AttenuationTarget"])
				target.SetScalar(static_cast<uint64_t>(Scene::MapPrefabEntityReference(
					prefabSource.GetComponent<AudioListenerComponent>().AttenuationTarget, prefabSource, instance)));
		}

		if (prefabSource.HasComponent<AudioPortalComponent>())
		{
			const auto& portal = prefabSource.GetComponent<AudioPortalComponent>();
			if (Yaml::Node zoneA = srcNode["AudioPortalComponent"]["ZoneA"])
				zoneA.SetScalar(static_cast<uint64_t>(Scene::MapPrefabEntityReference(portal.ZoneA, prefabSource, instance)));
			if (Yaml::Node zoneB = srcNode["AudioPortalComponent"]["ZoneB"])
				zoneB.SetScalar(static_cast<uint64_t>(Scene::MapPrefabEntityReference(portal.ZoneB, prefabSource, instance)));
		}

		// A key is an override if it is present on one side only, or present on both but serializes
		// differently. Scanning both directions catches instance-only and prefab-only components.
		const auto scan = [&](const Yaml::Node& lhs, const Yaml::Node& rhs)
		{
			for (auto it = lhs.begin(); it != lhs.end(); ++it)
			{
				const std::string key = it->first.as<std::string>();
				if (ignored.contains(key))
					continue;

				const Yaml::Node other = rhs[key];
				if (!other.IsDefined() || it->second.Dump() != other.Dump())
					result.insert(key);
			}
		};
		scan(instNode, srcNode);
		scan(srcNode, instNode);

		return result;
	}

	bool SceneSerializer::DeserializeFromSnapshots(const std::string& meta, const std::vector<std::string>& entityBlocks)
	{
		// Rebuild the whole scene from the metadata + entity blocks, through the same metadata and
		// entity deserializers a file load uses — restore never touches entities in place, so it
		// can't corrupt the two-way parent/child links.
		Yaml::Node root;
		std::vector<Yaml::Node> entities;
		try
		{
			if (!meta.empty())
				root = Yaml::Load(meta);
			entities.reserve(entityBlocks.size());
			for (const std::string& block : entityBlocks)
				entities.push_back(Yaml::Load(block));
		}
		catch (const Yaml::Exception& e)
		{
			LUX_CORE_ERROR("Failed to parse scene snapshot: {0}", e.what());
			return false;
		}

		m_Scene->m_Registry.clear();
		m_Scene->m_EntityMap.clear();
		if (root && !DeserializeSceneMetadata(root, m_Scene))
			return false;
		return DeserializeEntities(entities, m_Scene);
	}

	bool SceneSerializer::ApplyEntitySnapshots(const std::string* meta, const std::vector<std::pair<UUID, std::string>>& entities)
	{
		LUX_PROFILE_FUNCTION("SceneSerializer::ApplyEntitySnapshots");

		// Parse everything first, so a bad block leaves the scene untouched.
		Yaml::Node metaNode;
		std::vector<Yaml::Node> blocks;
		try
		{
			if (meta)
				metaNode = Yaml::Load(*meta);
			for (const auto& [entityID, block] : entities)
			{
				if (!block.empty())
					blocks.push_back(Yaml::Load(block));
			}
		}
		catch (const Yaml::Exception& e)
		{
			LUX_CORE_ERROR_TAG("Editor", "Undo: failed to parse an entity snapshot: {0}", e.what());
			return false;
		}

		// Remove the old versions without touching relationships: the blocks carry the Parent and
		// Children data, and entities outside the set keep theirs unchanged.
		for (const auto& [entityID, block] : entities)
			m_Scene->DestroyEntityForRestore(m_Scene->TryGetEntityWithUUID(entityID));

		if (!DeserializeEntities(blocks, m_Scene))
			return false;

		if (meta && !DeserializeSceneMetadata(metaNode, m_Scene))
			return false;

		m_Scene->SortEntities();
		return true;
	}

	bool SceneSerializer::RunRoundTripSelfTests(std::vector<std::string>* failures)
	{
		bool ok = true;
		auto fail = [&](const std::string& message)
		{
			ok = false;
			if (failures)
				failures->push_back(message);
		};

		// Asset references: a path that names nothing registered survives read -> write, a number stays
		// a number, and "1234.gltf" is a path. Numbers are written unless a PathModeScope is open.
		{
			const Yaml::Node pathDoc = Yaml::Load("v: Meshes/Gone/Missing.gltf\n");
			const Yaml::Node numberDoc = Yaml::Load("v: 1234\n");
			const Yaml::Node nameDoc = Yaml::Load("v: 1234.gltf\n");
			const AssetHandle fromPath = AssetReference::ReadValue(pathDoc["v"]);
			const AssetHandle fromNumber = AssetReference::ReadValue(numberDoc["v"]);
			const AssetHandle fromName = AssetReference::ReadValue(nameDoc["v"]);
			if (!fromPath || fromPath != AssetReference::ReadValue(pathDoc["v"]))
				fail("AssetReference: an unresolved path did not give a stable handle");
			if (static_cast<uint64_t>(fromNumber) != 1234u || static_cast<uint64_t>(fromName) == 1234u)
				fail("AssetReference: a bare number is a handle and anything else is a path");

			Yaml::Writer asPath;
			asPath << Yaml::BeginMap << Yaml::Key << "v" << Yaml::Value;
			{
				AssetReference::PathModeScope pathMode;
				AssetReference::WriteValue(asPath, fromPath);
			}
			asPath << Yaml::EndMap;
			if (std::string(asPath.c_str()).find("Meshes/Gone/Missing.gltf") == std::string::npos)
				fail("AssetReference: an unresolved path was not written back as the same path");

			Yaml::Writer asNumber;
			asNumber << Yaml::BeginMap << Yaml::Key << "v" << Yaml::Value;
			AssetReference::WriteValue(asNumber, fromPath);
			asNumber << Yaml::EndMap;
			if (std::string(asNumber.c_str()).find("Missing.gltf") != std::string::npos)
				fail("AssetReference: a path was written outside PathModeScope");
		}

		// Build a small scene with a two-level hierarchy and a couple of components.
		Ref<Scene> src = Ref<Scene>::Create();
		Entity parent = src->CreateEntity("Parent");
		Entity childA = src->CreateEntity("ChildA");
		Entity childB = src->CreateEntity("ChildB");
		childA.SetParent(parent);
		childB.SetParent(parent);
		parent.GetComponent<TransformComponent>().Translation = { 1.0f, 2.0f, 3.0f };
		childA.AddComponent<PointLightComponent>().Radiance = { 0.5f, 0.25f, 0.1f };
		childB.AddComponent<DirectionalLightComponent>();
		auto& audio = childB.AddComponent<AudioSourceComponent>();
		// Both backends' references, so every copy and roundtrip below proves neither is dropped.
		audio.Event = { "{12345678-1234-1234-1234-123456789abc}", "event:/Test/Door", "Test.bank", 0x5EED5u };
		audio.ParameterOverrides = { { "Size", 0.75f }, { "Urgency", 2.0f } };
		audio.Config.PlayOnAwake = false;
		audio.Priority = 12;
		audio.DistanceCulling = true;
		audio.OverrideSpatial = true;
		audio.Spatial = { true, SoundAttenuation::Linear, 2.0f, 30.0f, 0.5f, 1.5f, 60.0f, 120.0f, 0.25f };
		audio.LegacyAudio = 456;
		audio.LegacyLooping = true;
		audio.ScriptPaused = true;
		auto& meshCollider = childB.AddComponent<MeshColliderComponent>();
		meshCollider.Acoustic = AcousticMaterial::Wood;
		meshCollider.AcousticMotion = AcousticGeometryMode::Dynamic;
		auto& portal = childB.AddComponent<AudioPortalComponent>();
		portal.Open = 0.35f;
		portal.HalfExtents = { 2.0f, 3.0f, 0.1f };
		portal.BlendDistance = 4.0f;
		portal.Material = AcousticMaterial::Glass;
		portal.Enabled = false;
		const AudioPortalComponent expectedPortal = portal;
		auto& surface = childB.AddComponent<AudioSurfaceComponent>();
		surface.Material = AcousticMaterial::Carpet;
		surface.FootstepOverride = audio.Event;
		surface.ImpactOverride = { "{11111111-1234-1234-1234-123456789abc}", "event:/Impact", "Impact.bank", 0x1A2B3Cu };
		surface.AutoFootsteps = true;
		surface.PhysicsSounds = false;
		surface.StrideLength = 1.1f;
		surface.GroundProbeDistance = 1.5f;
		surface.FootstepWeight = 90.0f;
		const AudioSurfaceComponent expectedSurface = surface;
		auto& music = childB.AddComponent<MusicDirectorComponent>();
		music.Event = audio.Event;
		music.InitialState = "Combat";
		music.Intensity = 0.75f;
		music.PlayOnAwake = false;
		const MusicDirectorComponent expectedMusic = music;
		auto& skeleton = childB.AddComponent<SkeletonComponent>();
		skeleton.SkeletonAsset = 0x5EEDBEEFull;
		skeleton.Enabled = false;
		skeleton.DebugBone = "Bone.001";
		skeleton.DebugBendDegrees = 25.0f;
		skeleton.Clip = 0xC11Full;
		skeleton.Graph = 0x6A4Full;
		skeleton.StartTime = 0.5f;
		skeleton.Speed = -1.5f;
		skeleton.Loop = false;
		skeleton.PlayOnStart = false;
		skeleton.FadeSeconds = 0.6f;
		skeleton.RootMotion = true;
		skeleton.RootBone = "Hips";
		const SkeletonComponent expectedSkeleton = skeleton;
		auto& zone = childB.AddComponent<AudioZoneComponent>();
		zone.Shape = AudioZoneShape::Sphere;
		zone.Offset = { 1.0f, 2.0f, 3.0f };
		zone.HalfExtents = { 3.0f, 4.0f, 5.0f };
		zone.Radius = 7.0f;
		zone.Priority = 5.0f;
		zone.BlendDistance = 1.5f;
		zone.FadeTime = 0.4f;
		zone.Volume = 0.7f;
		zone.Enabled = false;
		zone.AmbienceEvent = audio.Event;
		zone.Snapshot = { "{87654321-1234-1234-1234-123456789abc}", "snapshot:/Cave", "Test.bank" };
		const AudioZoneComponent expectedZone = zone;
		const AudioSourceComponent expectedAudio = audio;
		auto checkAudioCopy = [&](Entity entity, const char* operation)
		{
			if (!entity || !entity.HasComponent<AudioSourceComponent>())
			{
				fail(std::format("{} lost the audio source", operation));
				return;
			}
			const auto& copiedAudio = entity.GetComponent<AudioSourceComponent>();
			if (copiedAudio.Priority != expectedAudio.Priority || copiedAudio.DistanceCulling != expectedAudio.DistanceCulling)
				fail(std::format("{} lost audio priority/culling", operation));
			if (!copiedAudio.OverrideSpatial || copiedAudio.Spatial != expectedAudio.Spatial)
				fail(std::format("{} lost the audio source's 3D settings", operation));
			if (!entity.HasComponent<MeshColliderComponent>() || !entity.HasComponent<AudioSurfaceComponent>()
				|| entity.GetComponent<MeshColliderComponent>().Acoustic != AcousticMaterial::Wood
				|| entity.GetComponent<MeshColliderComponent>().AcousticMotion != AcousticGeometryMode::Dynamic
				|| entity.GetComponent<AudioSurfaceComponent>().Material != AcousticMaterial::Carpet)
				fail(std::format("{} lost acoustic material tags", operation));
			if (const auto* copied = entity.TryGetComponent<AudioPortalComponent>())
			{
				if (copied->Enabled != expectedPortal.Enabled || copied->Open != expectedPortal.Open ||
					copied->HalfExtents != expectedPortal.HalfExtents || copied->BlendDistance != expectedPortal.BlendDistance ||
					copied->Material != expectedPortal.Material)
					fail(std::format("{} changed portal data", operation));
			}
			else
				fail(std::format("{} lost the audio portal", operation));
			if (const auto* copied = entity.TryGetComponent<SkeletonComponent>())
			{
				if (copied->SkeletonAsset != expectedSkeleton.SkeletonAsset || copied->Enabled != expectedSkeleton.Enabled
					|| copied->DebugBone != expectedSkeleton.DebugBone || copied->DebugBendDegrees != expectedSkeleton.DebugBendDegrees
					|| copied->Clip != expectedSkeleton.Clip || copied->Graph != expectedSkeleton.Graph || copied->StartTime != expectedSkeleton.StartTime || copied->Speed != expectedSkeleton.Speed
					|| copied->Loop != expectedSkeleton.Loop || copied->PlayOnStart != expectedSkeleton.PlayOnStart || copied->FadeSeconds != expectedSkeleton.FadeSeconds
					|| copied->RootMotion != expectedSkeleton.RootMotion || copied->RootBone != expectedSkeleton.RootBone)
					fail(std::format("{} changed skeleton data", operation));
			}
			else
				fail(std::format("{} lost the skeleton component", operation));
			if (const auto* copied = entity.TryGetComponent<AudioSurfaceComponent>())
			{
				if (copied->FootstepOverride.Guid != expectedSurface.FootstepOverride.Guid
					|| copied->FootstepOverride.Path != expectedSurface.FootstepOverride.Path
					|| copied->FootstepOverride.BankName != expectedSurface.FootstepOverride.BankName
					|| copied->FootstepOverride.Sound != expectedSurface.FootstepOverride.Sound
					|| copied->ImpactOverride.Guid != expectedSurface.ImpactOverride.Guid
					|| copied->ImpactOverride.Path != expectedSurface.ImpactOverride.Path
					|| copied->ImpactOverride.BankName != expectedSurface.ImpactOverride.BankName
					|| copied->ImpactOverride.Sound != expectedSurface.ImpactOverride.Sound
					|| copied->AutoFootsteps != expectedSurface.AutoFootsteps || copied->PhysicsSounds != expectedSurface.PhysicsSounds
					|| copied->StrideLength != expectedSurface.StrideLength || copied->GroundProbeDistance != expectedSurface.GroundProbeDistance
					|| copied->FootstepWeight != expectedSurface.FootstepWeight)
					fail(std::format("{} changed physics audio settings", operation));
			}
			if (const auto* copiedMusic = entity.TryGetComponent<MusicDirectorComponent>())
			{
				if (copiedMusic->Event.Guid != expectedMusic.Event.Guid || copiedMusic->Event.Path != expectedMusic.Event.Path
					|| copiedMusic->Event.BankName != expectedMusic.Event.BankName || copiedMusic->Event.Sound != expectedMusic.Event.Sound
					|| copiedMusic->InitialState != expectedMusic.InitialState
					|| copiedMusic->Intensity != expectedMusic.Intensity || copiedMusic->PlayOnAwake != expectedMusic.PlayOnAwake)
					fail(std::format("{} changed music startup settings", operation));
			}
			else
				fail(std::format("{} lost the music director", operation));
			if (!entity.HasComponent<AudioZoneComponent>())
				fail(std::format("{} lost the audio zone", operation));
			else
			{
				const auto& copiedZone = entity.GetComponent<AudioZoneComponent>();
				if (copiedZone.Enabled != expectedZone.Enabled || copiedZone.Shape != expectedZone.Shape
					|| copiedZone.Offset != expectedZone.Offset || copiedZone.HalfExtents != expectedZone.HalfExtents
					|| copiedZone.Radius != expectedZone.Radius || copiedZone.Priority != expectedZone.Priority
					|| copiedZone.BlendDistance != expectedZone.BlendDistance || copiedZone.FadeTime != expectedZone.FadeTime
					|| copiedZone.Volume != expectedZone.Volume || copiedZone.AmbienceEvent.Guid != expectedZone.AmbienceEvent.Guid
					|| copiedZone.AmbienceEvent.Sound != expectedZone.AmbienceEvent.Sound
					|| copiedZone.Snapshot.Guid != expectedZone.Snapshot.Guid || copiedZone.Snapshot.Path != expectedZone.Snapshot.Path
					|| copiedZone.Snapshot.BankName != expectedZone.Snapshot.BankName)
					fail(std::format("{} changed audio zone data", operation));
			}
			const auto& copied = entity.GetComponent<AudioSourceComponent>();
			if (copied.Event.Guid != expectedAudio.Event.Guid || copied.Event.Sound != expectedAudio.Event.Sound
				|| copied.ParameterOverrides != expectedAudio.ParameterOverrides
				|| copied.Config.PlayOnAwake || copied.ScriptPaused
				|| copied.LegacyAudio != expectedAudio.LegacyAudio || copied.LegacyLooping != expectedAudio.LegacyLooping)
				fail(std::format("{} changed audio event data or copied runtime playback state", operation));
		};
		Entity duplicate = src->DuplicateEntity(childB);
		checkAudioCopy(duplicate, "Duplicate");
		Ref<Prefab> prefab = Ref<Prefab>::Create();
		prefab->Create(childB, false);
		checkAudioCopy(prefab->GetScene()->TryGetEntityWithUUID(prefab->GetRootEntityID()), "Prefab creation");
		checkAudioCopy(src->Instantiate(prefab), "Prefab instantiation");
		src->ReconcilePrefabComponents(duplicate, parent);
		if (duplicate.HasComponent<AudioPortalComponent>() || duplicate.HasComponent<MusicDirectorComponent>() || duplicate.HasComponent<AudioZoneComponent>() || duplicate.HasComponent<AudioSourceComponent>() || duplicate.HasComponent<AudioSurfaceComponent>() || duplicate.HasComponent<MeshColliderComponent>())
			fail("Prefab reconciliation did not remove an absent audio source");
		src->ReconcilePrefabComponents(duplicate, childB);
		checkAudioCopy(duplicate, "Prefab reconciliation");

		Entity portalRig = src->CreateEntity("PortalRig");
		Entity roomA = src->CreateChildEntity(portalRig, "RoomA");
		Entity roomB = src->CreateChildEntity(portalRig, "RoomB");
		roomA.AddComponent<AudioZoneComponent>();
		roomB.AddComponent<AudioZoneComponent>();
		auto& linked = portalRig.AddComponent<AudioPortalComponent>();
		linked.ZoneA = roomA.GetUUID();
		linked.ZoneB = roomB.GetUUID();
		const auto checkPortal = [&](Entity root, const char* operation)
		{
			const auto* copied = root.TryGetComponent<AudioPortalComponent>();
			if (!copied || root.Children().size() != 2 || copied->ZoneA != root.Children()[0] || copied->ZoneB != root.Children()[1])
				fail(std::format("{} failed to remap portal room references", operation));
		};
		checkPortal(src->DuplicateEntity(portalRig), "Duplicate portal");
		Ref<Prefab> portalPrefab = Ref<Prefab>::Create();
		portalPrefab->Create(portalRig, false);
		Entity prefabPortal = portalPrefab->GetScene()->TryGetEntityWithUUID(portalPrefab->GetRootEntityID());
		checkPortal(prefabPortal, "Create portal prefab");
		Entity portalInstance = src->Instantiate(portalPrefab);
		checkPortal(portalInstance, "Instantiate portal prefab");
		if (GetOverriddenComponentKeys(portalInstance, prefabPortal).contains("AudioPortalComponent"))
			fail("remapped portal room IDs were incorrectly detected as prefab overrides");
		portalInstance.GetComponent<AudioPortalComponent>().ZoneA = 0;
		if (!GetOverriddenComponentKeys(portalInstance, prefabPortal).contains("AudioPortalComponent"))
			fail("cleared portal room was not detected as a prefab override");
		Scene::ReconcilePrefabComponents(portalInstance, prefabPortal);
		checkPortal(portalInstance, "Revert portal prefab");
		Scene::ReconcilePrefabComponents(prefabPortal, portalInstance);
		checkPortal(prefabPortal, "Apply portal prefab");

		Entity listenerRig = src->CreateEntity("ListenerRig");
		Entity attenuationTarget = src->CreateChildEntity(listenerRig, "ListenerTarget");
		auto& listener = listenerRig.AddComponent<AudioListenerComponent>();
		listener.ListenerIndex = 7;
		listener.Weight = 0.25f;
		listener.UseAttenuationTarget = true;
		listener.AttenuationTarget = attenuationTarget.GetUUID();
		const auto checkListener = [&](Entity root, const char* operation)
		{
			if (!root || !root.HasComponent<AudioListenerComponent>() || root.Children().size() != 1)
			{
				fail(std::format("{} lost the listener hierarchy", operation));
				return;
			}
			const auto& copied = root.GetComponent<AudioListenerComponent>();
			if (!copied.Active || copied.ListenerIndex != 7 || copied.Weight != 0.25f || !copied.UseAttenuationTarget
				|| copied.AttenuationTarget != root.Children()[0])
				fail(std::format("{} changed listener data or failed to remap its target", operation));
		};
		checkListener(src->DuplicateEntity(listenerRig), "Duplicate listener");
		Ref<Prefab> listenerPrefab = Ref<Prefab>::Create();
		listenerPrefab->Create(listenerRig, false);
		Entity prefabListener = listenerPrefab->GetScene()->TryGetEntityWithUUID(listenerPrefab->GetRootEntityID());
		checkListener(prefabListener, "Create listener prefab");
		Entity listenerInstance = src->Instantiate(listenerPrefab);
		Entity secondListenerInstance = src->Instantiate(listenerPrefab);
		checkListener(listenerInstance, "Instantiate listener prefab");
		checkListener(secondListenerInstance, "Instantiate second listener prefab");
		Entity nestedListenerInstance = src->InstantiateChild(listenerPrefab, secondListenerInstance);
		Scene::ReconcilePrefabComponents(nestedListenerInstance, prefabListener);
		checkListener(nestedListenerInstance, "Revert nested listener prefab");
		if (GetOverriddenComponentKeys(nestedListenerInstance, prefabListener).contains("AudioListenerComponent"))
			fail("nested listener instance mapped its target into its parent instance");
		if (GetOverriddenComponentKeys(listenerInstance, prefabListener).contains("AudioListenerComponent"))
			fail("remapped listener target was incorrectly marked as a prefab override");
		listenerInstance.GetComponent<AudioListenerComponent>().AttenuationTarget = secondListenerInstance.Children()[0];
		if (!GetOverriddenComponentKeys(listenerInstance, prefabListener).contains("AudioListenerComponent"))
			fail("external listener target override was not detected");
		Scene::ReconcilePrefabComponents(listenerInstance, prefabListener);
		checkListener(listenerInstance, "Revert listener prefab");
		Scene::ReconcilePrefabComponents(prefabListener, listenerInstance);
		checkListener(prefabListener, "Apply listener prefab");
		Scene::ReconcilePrefabComponents(listenerInstance, parent);
		if (listenerInstance.HasComponent<AudioListenerComponent>())
			fail("prefab reconciliation did not remove an absent listener");
		Scene::ReconcilePrefabComponents(listenerInstance, prefabListener);
		checkListener(listenerInstance, "Restore listener prefab");
		listenerRig.GetComponent<AudioListenerComponent>().AttenuationTarget = childB.GetUUID();
		// User tag (C# Entity.FindWithTag): every copy path must carry it, and a round trip must keep it.
		listenerRig.GetComponent<TagComponent>().UserTag = "listener-rig";
		childB.GetComponent<TagComponent>().UserTag = "round-trip";
		Entity externalCopy = src->DuplicateEntity(listenerRig);
		if (externalCopy.GetComponent<TagComponent>().UserTag != "listener-rig")
			fail("duplicate lost the user tag");
		if (externalCopy.GetComponent<AudioListenerComponent>().AttenuationTarget != childB.GetUUID())
			fail("duplicate lost an external scene listener target");
		Ref<Prefab> externalPrefab = Ref<Prefab>::Create();
		externalPrefab->Create(listenerRig, false);
		if (externalPrefab->GetScene()->TryGetEntityWithUUID(externalPrefab->GetRootEntityID()).GetComponent<AudioListenerComponent>().AttenuationTarget != 0)
			fail("prefab retained a listener target outside its hierarchy");
		if (externalPrefab->GetScene()->TryGetEntityWithUUID(externalPrefab->GetRootEntityID()).GetComponent<TagComponent>().UserTag != "listener-rig")
			fail("a prefab made from an entity lost its user tag");
		listenerRig.GetComponent<AudioListenerComponent>().AttenuationTarget = attenuationTarget.GetUUID();

		// Switched-off state: an inactive entity and a disabled component must come back off.
		childA.GetComponent<TagComponent>().Active = false;
		childA.GetComponent<PointLightComponent>().Enabled = false;
		src->GetPathTracingSettings() = { true, 7, 192, true, 128.0f, PathTraceQuality::k_Custom, 3, 4 };
		src->GetRayTracedGISettings() = { true, true, true };
		// Every ray tracing field away from its default, inside its range.
		SceneRayTracingSettings::ForEachField([&](const char*, auto member, float min, float max)
		{
			auto& value = src->GetRayTracingSettings().*member;
			using T = std::remove_reference_t<decltype(value)>;
			if constexpr (std::is_same_v<T, bool>)
				value = !value;
			else if constexpr (std::is_same_v<T, glm::vec3>)
				value = glm::vec3(value.x == max ? min : max);
			else
				value = value == static_cast<T>(max) ? static_cast<T>(min) : static_cast<T>(max);
		});

		std::string meta1;
		std::map<UUID, std::string> ents1 = SceneSerializer(src).SerializeEntitySnapshots(meta1);

		std::vector<std::string> blocks;
		blocks.reserve(ents1.size());
		for (const auto& [handle, block] : ents1)
			blocks.push_back(block);

		Ref<Scene> dst = Ref<Scene>::Create();
		if (!SceneSerializer(dst).DeserializeFromSnapshots(meta1, blocks))
		{
			fail("DeserializeFromSnapshots returned false");
			return ok;
		}

		checkPortal(dst->TryGetEntityWithUUID(portalRig.GetUUID()), "Portal round-trip");
		checkListener(dst->TryGetEntityWithUUID(listenerRig.GetUUID()), "Listener round-trip");
		for (const auto& [scene, operation] : { std::pair{ dst, "Round-trip" }, std::pair{ Scene::Copy(dst), "Scene copy" } })
		{
			if (scene->GetPathTracingSettings() != src->GetPathTracingSettings())
				fail(std::format("{} changed scene path tracing settings", operation));
			if (scene->GetRayTracedGISettings() != src->GetRayTracedGISettings())
				fail(std::format("{} changed scene ray-traced GI settings", operation));
			if (scene->GetRayTracingSettings() != src->GetRayTracingSettings())
				fail(std::format("{} changed scene ray tracing settings", operation));
			Entity restoredLight = scene->TryGetEntityWithUUID(childA.GetUUID());
			if (!restoredLight || scene->IsEntityActiveInHierarchy(restoredLight) || !restoredLight.HasComponent<PointLightComponent>()
				|| restoredLight.GetComponent<PointLightComponent>().Enabled)
				fail(std::format("{} switched an inactive entity or a disabled light back on", operation));
			if (!scene->IsEntityActiveInHierarchy(scene->TryGetEntityWithUUID(childB.GetUUID())))
				fail(std::format("{} switched off an active sibling", operation));
			if (scene->TryGetEntityWithUUID(childB.GetUUID()).GetComponent<TagComponent>().UserTag != "round-trip")
				fail(std::format("{} lost or changed an entity's user tag", operation));
		}
		std::string meta2;
		Entity restoredAudioEntity = dst->TryGetEntityWithUUID(childB.GetUUID());
		if (!restoredAudioEntity || !restoredAudioEntity.HasComponent<AudioSourceComponent>())
			fail("audio source disappeared during the round-trip");
		else
		{
			checkAudioCopy(restoredAudioEntity, "Scene roundtrip");
			const auto& restoredAudio = restoredAudioEntity.GetComponent<AudioSourceComponent>();
			if (restoredAudio.Event.Guid != expectedAudio.Event.Guid || restoredAudio.Event.Path != expectedAudio.Event.Path
				|| restoredAudio.Event.BankName != expectedAudio.Event.BankName || restoredAudio.Event.Sound != expectedAudio.Event.Sound
				|| restoredAudio.ParameterOverrides != expectedAudio.ParameterOverrides
				|| restoredAudio.Priority != 12 || !restoredAudio.DistanceCulling
				|| restoredAudio.Config.PlayOnAwake || restoredAudio.ScriptPaused
				|| restoredAudio.LegacyAudio != expectedAudio.LegacyAudio || restoredAudio.LegacyLooping != expectedAudio.LegacyLooping)
				fail("audio event reference/overrides changed or runtime playback state was serialized");
		}
		std::map<UUID, std::string> ents2 = SceneSerializer(dst).SerializeEntitySnapshots(meta2);

		if (meta1 != meta2)
			fail("scene metadata was not reproduced by the round-trip");
		if (ents1.size() != ents2.size())
			fail(std::format("entity count changed by the round-trip ({} -> {})", ents1.size(), ents2.size()));

		for (const auto& [handle, block] : ents1)
		{
			auto it = ents2.find(handle);
			if (it == ents2.end())
				fail(std::format("entity {} missing after round-trip", (uint64_t)handle));
			else if (it->second != block)
				fail(std::format("entity {} YAML differs after round-trip", (uint64_t)handle));
		}

		// Field values of a script the loaded assembly lacks (no project defines this class) are
		// kept from the file, carried by Scene::Copy (open scene, Play) and saved back unchanged.
		{
			Ref<Scene> scriptScene = Ref<Scene>::Create();
			Entity scripted = scriptScene->CreateEntity("Scripted");
			auto& script = scripted.AddComponent<ScriptComponent>();
			script.ClassName = "Lux.SelfTest.UnresolvedScript";
			script.ScriptID = static_cast<uint64_t>(Hash::GenerateFNVHash(script.ClassName));

			auto makeField = [](uint32_t id, const char* name, DataType type, const auto& value)
			{
				StoredField field;
				field.ID = id;
				field.Name = name;
				field.Type = type;
				SetStoredFieldValue(field, value);
				return field;
			};

			std::vector<StoredField> fields;
			fields.push_back(makeField(1, "Speed", DataType::Float, 12.0f));
			fields.push_back(makeField(2, "PlayOnStart", DataType::Bool, uint32_t{ 1 }));
			fields.push_back(makeField(3, "Offset", DataType::Vector3, glm::vec3(1.0f, -2.0f, 0.5f)));
			fields.push_back(makeField(4, "Target", DataType::Entity, static_cast<uint64_t>(scripted.GetUUID())));
			StoredField& waypoints = fields.emplace_back(makeField(5, "Waypoints", DataType::Float, 1.0f));
			waypoints.Array = true;
			scriptScene->GetScriptStorage().RestoreEntityFields(script.ScriptID, scripted.GetUUID(), fields);

			std::string scriptMeta;
			const std::string block = SceneSerializer(scriptScene).SerializeEntitySnapshots(scriptMeta)[scripted.GetUUID()];
			if (block.find("StoredFields") == std::string::npos || block.find("Waypoints") == std::string::npos)
				fail("unresolved script fields were not saved");

			Ref<Scene> reloaded = Ref<Scene>::Create();
			if (!SceneSerializer(reloaded).DeserializeFromSnapshots(scriptMeta, { block }))
			{
				fail("scene with an unresolved script did not reload");
			}
			else
			{
				std::string copiedMeta;
				if (SceneSerializer(Scene::Copy(reloaded)).SerializeEntitySnapshots(copiedMeta)[scripted.GetUUID()] != block)
					fail("unresolved script fields changed across load, Scene::Copy and save");
			}
		}

		return ok;
	}

	bool SceneSerializer::Serialize(const std::filesystem::path& filepath)
	{
		// Only the scene file stores paths; snapshots, undo diffs and packs stay numeric.
		AssetReference::PathModeScope pathMode;
		Yaml::Writer out;
		SerializeToYAML(out);
		return FileSystem::WriteFileAtomically(filepath, out.c_str());
	}

	void SceneSerializer::SerializeRuntime(const std::filesystem::path& filepath)
	{
		Yaml::Writer out; // the player has no path map: numbers
		SerializeToYAML(out);
		FileSystem::WriteFileAtomically(filepath, out.c_str());
	}

	bool SceneSerializer::DeserializeFromYAML(const std::string& yamlString)
	{
		Yaml::Node data;
		try
		{
			data = Yaml::Load(yamlString);
		}
		catch (const Yaml::Exception& e)
		{
			LUX_CORE_ERROR("Failed to parse scene YAML: {0}", e.what());
			return false;
		}

		if (!data || !data.IsMap() || !data["Scene"])
		{
			LUX_CORE_ERROR("Scene YAML is missing the required Scene root field.");
			return false;
		}

		// A scene or prefab saved by a newer Lux is refused, not half-read.
		if (!FormatVersion::CheckReadable(FormatVersion::Kind::Scene, data["FormatVersion"].as<uint32_t>(0), {}))
			return false;

		if (data["Entities"] && !data["Entities"].IsSequence())
		{
			LUX_CORE_ERROR("Scene YAML has an invalid Entities field; expected a sequence.");
			return false;
		}

		m_Scene->m_Registry.clear();
		m_Scene->m_EntityMap.clear();

		if (!DeserializeSceneMetadata(data, m_Scene))
			return false;

		return DeserializeEntities(data["Entities"], m_Scene);
	}

	bool SceneSerializer::Deserialize(const std::filesystem::path& filepath)
	{
		std::ifstream stream(filepath);
		if (!stream.is_open())
			return false;

		std::stringstream strStream;
		strStream << stream.rdbuf();

		try
		{
			if (!DeserializeFromYAML(strStream.str()))
				return false;
		}
		catch (const Yaml::Exception& e)
		{
			LUX_CORE_ERROR("Failed to deserialize scene '{0}': {1}", filepath.string(), e.what());
			return false;
		}
		catch (const std::exception& e)
		{
			LUX_CORE_ERROR("Failed to deserialize scene '{0}': {1}", filepath.string(), e.what());
			return false;
		}

		if (Ref<Project> project = Project::GetActive())
		{
			if (Ref<EditorAssetManager> assetManager = Project::GetEditorAssetManager())
			{
				AssetHandle handle = assetManager->GetAssetHandleFromFilePath(filepath);
				if (handle)
					m_Scene->Handle = handle;
			}
		}

		if (m_Scene->GetName().empty() || m_Scene->GetName() == "Untitled" || m_Scene->GetName() == "UntitledScene")
			m_Scene->SetName(filepath.stem().string());

		return true;
	}

	bool SceneSerializer::DeserializeRuntime(const std::filesystem::path& filepath)
	{
		return Deserialize(filepath);
	}

	bool SceneSerializer::SerializeToAssetPack(FileStreamWriter& stream, AssetSerializationInfo& outInfo)
	{
		Yaml::Writer out;
		SerializeToYAML(out);

		outInfo.Offset = stream.GetStreamPosition();
		std::string yamlString = out.c_str();
		stream.WriteString(yamlString);
		outInfo.Size = stream.GetStreamPosition() - outInfo.Offset;
		return true;
	}

	bool SceneSerializer::DeserializeFromAssetPack(FileStreamReader& stream, const AssetPackFile::SceneInfo& sceneInfo)
	{
		stream.SetStreamPosition(sceneInfo.PackedOffset);
		std::string sceneYAML;
		stream.ReadString(sceneYAML);
		return DeserializeFromYAML(sceneYAML);
	}

}
