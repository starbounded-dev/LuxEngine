// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "EnvironmentPanel.h"

#include "Lux/Asset/AssetManager.h"
#include "Lux/Utilities/FileSystem.h"
#include "Lux/Editor/EditorStack.h"
#include "Lux/Editor/SelectionManager.h"
#include "Lux/ImGui/ImGuiEx.h"
#include "Lux/ImGui/PanelControls.h"
#include "Lux/Renderer/Mesh.h"
#include "Lux/Project/Project.h"

#include <imgui/imgui.h>

namespace Lux {

	namespace {

		void Edited() { EditorStack::Get().MarkSceneEdited("Environment"); }

		void Select(Entity entity)
		{
			SelectionManager::DeselectAll(SelectionContext::Scene);
			SelectionManager::Select(SelectionContext::Scene, entity.GetUUID());
		}

		// An on/off row backed by the Enabled flag of the scene's first component of this kind.
		template<typename T>
		void Toggle(const char* label, const char* help, Entity entity, const std::function<Entity()>& turnOn)
		{
			bool on = entity && entity.GetComponent<T>().Enabled;
			if (!ImGuiEx::Property(label, on, help))
				return;
			if (on)
				Select(turnOn());
			else
				entity.GetComponent<T>().Enabled = false;
			Edited();
		}

		Entity Named(Scene& scene, const char* name)
		{
			Entity entity = scene.FindEntityByName(name);
			return entity && entity.HasComponent<ParticleSystemComponent>() ? entity : Entity{};
		}

	}

	void EnvironmentPanel::OnImGuiRender(bool& isOpen)
	{
		if (!isOpen)
			return;

		if (ImGui::Begin("Environment", &isOpen))
		{
			if (!m_Scene)
				ImGuiEx::PanelEmptyState("##environment", "No scene", "Open a scene to set up its sky and weather.");
			else
			{
				namespace Env = EnvironmentTools;
				Scene& scene = *m_Scene;
				const Env::View view = m_View();

				ImGui::TextDisabled("Weather");
				static constexpr const char* weathers[] = { "Clear", "Misty", "Rainbow", "Night", "Storm" };
				for (int i = 0; i < IM_ARRAYSIZE(weathers); i++)
				{
					if (i > 0)
						ImGui::SameLine();
					if (ImGui::Button(weathers[i]))
					{
						Env::ApplyWeather(scene, static_cast<Env::Weather>(i), view);
						Edited();
					}
					ImGui::SetItemTooltip("Sets the sun, sky, clouds, fog, rain and lightning. Undo restores them.");
				}
				ImGui::Separator();

				auto& fog = scene.GetPostProcessSettings().VolumetricFog;
				ImGuiEx::BeginPropertyGrid(2, ImGui::GetFontSize() * 8.0f, ImGui::GetFontSize() * 24.0f);

				const Entity clouds = Env::Find<CloudLayerComponent>(scene);
				bool cloudsOn = clouds && clouds.GetComponent<CloudLayerComponent>().Enabled;
				if (ImGuiEx::Property("Clouds", cloudsOn, "The sky clouds. The Clouds panel (F6) has every setting."))
				{
					if (cloudsOn)
						Env::Clouds(scene);
					else
						Entity(clouds).GetComponent<CloudLayerComponent>().Enabled = false;
					Edited();
				}
				if (cloudsOn)
				{
					CloudLayer& low = Entity(clouds).GetComponent<CloudLayerComponent>().Layers[0];
					if (ImGuiEx::Property("Cloud Cover", low.CoverageMax, 0.01f, 0.0f, 1.0f))
					{
						low.CoverageMin = std::min(low.CoverageMin, low.CoverageMax);
						Edited();
					}
				}

				bool fogOn = fog.Enabled;
				if (ImGuiEx::Property("Fog", fogOn, "Volumetric fog: light shafts, ground mist, rainbow and the lightning bolt need it."))
				{
					if (fogOn)
						Env::Fog(scene);
					else
						fog.Enabled = false;
					Edited();
				}
				if (fog.Enabled && ImGuiEx::Property("Fog Density", fog.Density, 0.0005f, 0.0f, 1.0f))
					Edited();

				bool mist = fog.Enabled && fog.MapDensity > 0.0f;
				if (ImGuiEx::Property("Ground Mist", mist, "Patches of low fog over the whole scene."))
				{
					Env::GroundMist(scene, mist);
					Edited();
				}
				if (mist && ImGuiEx::Property("Mist Density", fog.MapDensity, 0.001f, 0.001f, 1.0f))
					Edited();

				const Entity sky = Env::Find<SkyLightComponent>(scene);
				float stars = sky ? sky.GetComponent<SkyLightComponent>().Stars : 0.0f;
				if (ImGuiEx::Property("Stars", stars, 0.05f, 0.0f, 5.0f, "Brightness. They show in a dark sky."))
				{
					Env::Stars(scene, stars);
					Edited();
				}
				float moon = sky ? sky.GetComponent<SkyLightComponent>().MoonSize : 0.0f;
				if (ImGuiEx::Property("Moon Size", moon, 0.05f, 0.0f, 10.0f, "Degrees across. It sits where the directional light comes from and replaces the sun disc."))
				{
					Env::Moon(scene, moon);
					Edited();
				}

				const Entity rain = Named(scene, "Rain");
				Toggle<ParticleSystemComponent>("Rain", "Falling rain that stays around the camera.", rain, [&] { return Env::Rain(scene); });
				if (rain && rain.GetComponent<ParticleSystemComponent>().Enabled
					&& ImGuiEx::Property("Rain Amount", Entity(rain).GetComponent<ParticleSystemComponent>().Settings.Rate, 50.0f, 0.0f, 10000.0f))
					Edited();

				const Entity lightning = Env::Find<LightningComponent>(scene);
				Toggle<LightningComponent>("Lightning", "A strike with a forked bolt every few seconds, ahead of the view.", lightning, [&] { return Env::Lightning(scene, view); });
				if (lightning && lightning.GetComponent<LightningComponent>().Enabled
					&& ImGuiEx::Property("Seconds Apart", Entity(lightning).GetComponent<LightningComponent>().Interval, 0.1f, 0.5f, 60.0f))
					Edited();

				const Entity water = Env::Find<WaterComponent>(scene);
				Toggle<WaterComponent>("Water", "A pond where the camera looks. Set its shape and size in Properties.", water, [&] { return Env::Water(scene, view); });

				const Entity volume = scene.FindEntityByName("Mist");
				Toggle<FogVolumeComponent>("Local Mist", "A local body of mist where the camera looks.",
					volume && volume.HasComponent<FogVolumeComponent>() ? volume : Entity{}, [&] { return Env::MistVolume(scene, view); });

				ImGuiEx::EndPropertyGrid();
				ImGui::Separator();
				ImGui::TextDisabled("Paint grass, rivers and mist with the Scene View's tool shelf.");

				ImGui::TextDisabled("Grass");
				ImGuiEx::BeginPropertyGrid(2, ImGui::GetFontSize() * 8.0f, ImGui::GetFontSize() * 24.0f);
				ImGuiEx::Property("Tufts", m_Grass.Count, 0, Env::MaxGrass, "Each tuft is an entity.", false);
				ImGuiEx::Property("Radius", m_Grass.Radius, 0.5f, 1.0f, 200.0f, "Metres around the point the camera looks at.", false);
				ImGuiEx::Property("Min Size", m_Grass.ScaleMin, 0.05f, 0.1f, 10.0f, "", false);
				ImGuiEx::Property("Max Size", m_Grass.ScaleMax, 0.05f, 0.1f, 10.0f, "", false);
				ImGuiEx::Property("Seed", m_Grass.Seed, 0u, 0xFFFFFFFFu, "The same seed gives the same layout.", false);
				ImGuiEx::EndPropertyGrid();
				if (ImGui::Button("Scatter Grass", ImVec2(-FLT_MIN, 0.0f)))
					ScatterGrass();
				ImGui::SetItemTooltip("Replaces the Grass folder. Delete the folder to remove the grass.");
				if (!m_GrassResult.empty())
					ImGui::TextDisabled("%s", m_GrassResult.c_str());
			}
		}
		ImGui::End();
	}

	AssetHandle EnvironmentPanel::GrassMesh()
	{
		Ref<EditorAssetManager> assets = Project::GetEditorAssetManager();
		if (!assets)
			return 0;

		// Projects made before the tuft existed do not have it yet.
		const std::filesystem::path folder = std::filesystem::path("Meshes") / "Source" / "Default";
		std::error_code error;
		std::filesystem::create_directories(Project::GetActiveAssetDirectory() / folder, error);
		for (const char* file : { "GrassTuft.gltf", "GrassTuft.bin" })
		{
			std::filesystem::copy_file(FileSystem::GetWorkingDirectory() / "Resources" / "Meshes" / "Default" / file,
				Project::GetActiveAssetDirectory() / folder / file, std::filesystem::copy_options::skip_existing, error);
			if (error)
			{
				m_GrassResult = std::format("Could not copy {}: {}", file, error.message());
				return 0;
			}
		}
		const AssetHandle mesh = assets->GetOrImportAsset(folder / "GrassTuft.gltf");
		if (!mesh || AssetManager::GetAssetType(mesh) != AssetType::MeshSource)
		{
			m_GrassResult = "Could not import GrassTuft.gltf.";
			return 0;
		}
		return mesh;
	}

	void EnvironmentPanel::ScatterGrass()
	{
		const AssetHandle mesh = GrassMesh();
		if (!mesh)
			return;
		SelectionManager::DeselectAll(SelectionContext::Scene); // the old tufts are about to be destroyed
		m_GrassResult = std::format("{} tufts placed.", EnvironmentTools::ScatterGrass(*m_Scene, m_View(), m_Grass, mesh));
		Edited();
	}

	void EnvironmentPanel::Stroke(const glm::vec3& point, bool pressed, bool erase)
	{
		namespace Env = EnvironmentTools;
		Scene& scene = *m_Scene;
		// A drag dabs every half radius; rivers and mist take one point per click.
		if (!pressed && (m_Brush != Brush::Grass || glm::distance(point, m_LastDab) < m_BrushRadius * 0.5f))
			return;
		m_LastDab = point;
		if (m_Brush == Brush::River)
			m_River = Env::AddRiverPoint(scene, scene.TryGetEntityWithUUID(m_River), point, m_RiverWidth).GetUUID();
		else if (m_Brush == Brush::Mist)
			Env::StampMist(scene, point, m_BrushRadius);
		else if (erase)
		{
			SelectionManager::DeselectAll(SelectionContext::Scene);
			if (Env::EraseMeshes(scene, point, m_BrushRadius) == 0)
				return;
		}
		else
		{
			const AssetHandle mesh = m_BrushMesh ? m_BrushMesh : GrassMesh();
			if (!mesh)
				return;
			const int painted = Env::PaintMeshes(scene, point, m_BrushRadius, m_Density, m_Grass, mesh,
				m_BrushMesh ? Env::PaintedMeshFolder : Env::PaintedGrassFolder);
			if (Env::MeshCopies(scene) >= Env::MaxGrass)
				m_GrassResult = std::format("{} copies: erase some to paint more.", Env::MaxGrass);
			if (painted == 0)
				return;
		}
		m_Stroked = true;
	}

	void EnvironmentPanel::EndStroke()
	{
		if (std::exchange(m_Stroked, false))
			Edited();
	}

	void EnvironmentPanel::ScaleBrush(float factor)
	{
		if (m_Brush == Brush::River)
			m_RiverWidth = std::clamp(m_RiverWidth * factor, 1.0f, 100.0f);
		else
			m_BrushRadius = std::clamp(m_BrushRadius * factor, 0.5f, 50.0f);
	}

	void EnvironmentPanel::DrawBrushOptions()
	{
		ImGuiEx::BeginPropertyGrid(2, ImGui::GetFontSize() * 6.0f);
		if (m_Brush == Brush::River)
			ImGuiEx::Property("Width", m_RiverWidth, 0.25f, 1.0f, 100.0f, "Click along the river's course; it flows towards the last click.", false);
		else
			ImGuiEx::Property("Radius", m_BrushRadius, 0.25f, 0.5f, 50.0f, "Metres.", false);
		if (m_Brush == Brush::Grass)
		{
			ImGuiEx::Property("Density", m_Density, 0.1f, 0.05f, 20.0f, "Copies per square metre.", false);
			AssetHandle mesh = m_BrushMesh;
			if (ImGuiEx::PropertyAssetReference<MeshSource>("Mesh", mesh, "Empty: grass. Or a tree, rock or any other mesh, sized under Advanced."))
				m_BrushMesh = mesh;
		}
		ImGuiEx::EndPropertyGrid();
		if (m_Brush == Brush::River && ImGui::Button("New River", ImVec2(-FLT_MIN, 0.0f)))
			m_River = 0;
		if (m_Brush == Brush::Grass && ImGui::TreeNode("Advanced##brush"))
		{
			ImGuiEx::BeginPropertyGrid(2, ImGui::GetFontSize() * 6.0f);
			ImGuiEx::Property("Min Size", m_Grass.ScaleMin, 0.05f, 0.1f, 10.0f, "", false);
			ImGuiEx::Property("Max Size", m_Grass.ScaleMax, 0.05f, 0.1f, 10.0f, "", false);
			ImGuiEx::Property("Seed", m_Grass.Seed, 0u, 0xFFFFFFFFu, "The same seed gives the same layout.", false);
			ImGuiEx::EndPropertyGrid();
			ImGui::TreePop();
		}
		if (!m_GrassResult.empty())
			ImGui::TextDisabled("%s", m_GrassResult.c_str());
	}

}
