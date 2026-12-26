// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "ContentBrowserPanel.h"

#ifndef LUX_DIST
#include "Lux/Asset/AssetManager.h"
#include "Lux/Core/Events/KeyEvent.h"
#include "Lux/ImGui/ImGuiScaling.h"
#include "Lux/ImGui/ImGuiWidgets.h"
#include "Lux/Serialization/Yaml.h"
#include "Lux/Utilities/StringUtils.h"

#include <imgui/imgui_internal.h>
#include <fstream>
#include <iterator>
#include <stdexcept>
#ifdef _MSC_VER
#include <crtdbg.h>
#endif

namespace Lux
{
	namespace
	{
		void Require(bool condition, const char* message)
		{
			if (!condition)
				throw std::runtime_error(message);
		}
		ImGuiWindow* Child(const char* label)
		{
			for (auto* window : GImGui->Windows)
				if (window->Active && std::strstr(window->Name, label))
					return window;
			return nullptr;
		}
	} // namespace

	bool ContentBrowserPanel::RunSelfTests(const std::filesystem::path& directory,
										   std::vector<std::string>& failures)
	{
#ifdef _MSC_VER
		_CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
		_CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
#endif
		ImGuiContext* previous = ImGui::GetCurrentContext();
		ImGuiContext* context = ImGui::CreateContext();
		ImGui::SetCurrentContext(context);
		auto& panel = Get();
		const bool thumbnailsPaused = s_ThumbnailWorkPaused;
		s_ThumbnailWorkPaused = true;
		try
		{
			Require(Project::GetActive() && Project::GetActive()->GetProjectDirectory() == directory,
					"Browser tests require the disposable runner project");
			auto& io = ImGui::GetIO();
			io.IniFilename = nullptr;
			io.DisplaySize = {1920.0f, 1080.0f};
			io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
			io.ConfigDebugHighlightIdConflicts = true;
			io.Fonts->AddFontDefault();
			unsigned char* pixels = nullptr;
			int atlasWidth = 0, atlasHeight = 0;
			io.Fonts->GetTexDataAsRGBA32(&pixels, &atlasWidth, &atlasHeight);
			auto manager = Project::GetEditorAssetManager();
			const AssetHandle first = AssetManager::ImportAsset("One/Duplicate.cs");
			const AssetHandle second = AssetManager::ImportAsset("Two/Duplicate.cs");
			Require(first && second && first != second,
					"Duplicate basename fixture did not retain distinct handles");
			panel.Refresh();
			panel.ChangeDirectory(panel.GetDirectory("One"));
			panel.OnBrowseBack();
			Require(panel.m_CurrentDirectory == panel.m_BaseDirectory && panel.m_NextDirectory,
					"Back lost its forward destination");
			panel.OnBrowseForward();
			Require(panel.m_CurrentDirectory->FilePath == "One", "Forward did not return to its destination");

			auto frame = [&](float width)
			{
				ImGui::NewFrame();
				ImGui::SetNextWindowPos({0.0f, 0.0f});
				ImGui::SetNextWindowSize({width, 600.0f});
				bool open = true;
				panel.OnImGuiRender(open);
				ImGui::Render();
			};
			ImGuiEx::DpiStyle dpi;
			dpi.Capture(ImGui::GetStyle());
			for (const float scale : {1.0f, 1.5f})
			{
				dpi.Apply(ImGui::GetStyle(), scale);
				ImGui::GetStyle().FontScaleMain = scale;
				panel.m_FolderFraction = 0.32f;
				for (const float width : {1100.0f, 280.0f, 1100.0f})
				{
					frame(width);
					frame(width);
					const auto* items = Child("##content_browser_items");
					const auto* footer = Child("##content_browser_bottombar");
					Require(items && footer && items->Size.y > ImGui::GetFontSize() &&
								footer->ClipRect.GetHeight() >= ImGui::GetFrameHeight() * 0.8f &&
								footer->Pos.y >= items->Pos.y + items->Size.y,
							"The browser item region consumed or overlapped its footer");
					const auto* browser = ImGui::FindWindowByName("Content Browser");
					Require(browser->ContentSize.x <= browser->Size.x && panel.m_FolderFraction == 0.32f,
							"Narrow reflow overflowed the toolbar or overwrote the folder proportion");
					Require((Child("##content_browser_folders") != nullptr) == (width > 1000.0f),
							"The folder sidebar did not adapt to available space");
				}
			}
			panel.m_ViewMode = ViewMode::List;
			frame(280.0f);
			std::strcpy(panel.m_SearchBuffer, "unmatched-query");
			panel.RebuildItems();
			frame(280.0f);
			Require(panel.m_VisibleItems == 0 && panel.GetSelectionCount() == 0,
					"Empty search retained stale selection/results");
			panel.m_SearchBuffer[0] = '\0';
			panel.RebuildItems();
			panel.m_IsContentBrowserFocused = true;
			io.WantTextInput = true;
			KeyPressedEvent typedDelete(Key::Delete, 0);
			Require(panel.OnKeyPressedEvent(typedDelete) && !panel.m_OpenDeletePopup,
					"Editing browser text allowed an asset/scene command");
			io.WantTextInput = false;
			panel.LoadState(Yaml::Load("FolderFraction: 0.9\n"));
			Require(panel.m_FolderFraction == 0.9f,
					"Restoring a valid folder proportion changed user intent");
			panel.LoadState(Yaml::Load("ShowFolders: false\nFolderFraction: .nan\n"));
			Yaml::Writer state;
			state << Yaml::BeginMap;
			panel.SaveState(state);
			state << Yaml::EndMap;
			Require(!Yaml::Load(state.str())["ShowFolders"].as<bool>() && panel.m_FolderFraction == 0.2f,
					"Browser view choices failed to round-trip or accepted invalid sizing");

			AssetHandle picked = 0;
			bool clear = false, changed = false;
			auto pickerFrame = [&](bool open = false)
			{
				ImGui::NewFrame();
				ImGui::Begin("Browser picker test");
				if (open)
					ImGui::OpenPopup("Picker");
				changed = ImGuiEx::Widgets::AssetSearchPopup("Picker", AssetType::ScriptFile, picked, &clear,
															 "Search", {360.0f, 200.0f});
				ImGui::End();
				ImGui::Render();
			};
			pickerFrame(true);
			pickerFrame();
			io.AddInputCharactersUTF8("Two/");
			pickerFrame();
			io.AddKeyEvent(ImGuiKey_Enter, true);
			pickerFrame();
			Require(changed && picked == second, "Path search did not distinguish duplicate asset basenames");
			io.AddKeyEvent(ImGuiKey_Enter, false);
			pickerFrame();
			// A rename rewrites saved paths, and only whole values.
			const std::filesystem::path user = directory / "Assets" / "Uses.lprefab";
			auto readUser = [&]
			{
				std::ifstream file(user);
				return std::string(std::istreambuf_iterator<char>(file), {});
			};
			std::ofstream(user) << "Clip: Two/Duplicate.cs\nList: ['Two/Duplicate.cs', Two/Duplicate.csv]\nNote: see Two/Duplicate.cs\n";
			// A terrain's binary layer paths follow a rename too: header, one path, seven empty ones, samples.
			const std::filesystem::path terrain = directory / "Assets" / "Uses.lterrain";
			const auto terrainBytes = [](std::string_view path)
			{
				std::string bytes("LTRR\x01\0\0\0", 8);
				bytes.append(12, '\0');
				for (int i = 0; i < 8; ++i)
				{
					const uint32_t length = i == 0 ? static_cast<uint32_t>(path.size()) : 0;
					bytes.append(reinterpret_cast<const char*>(&length), sizeof(length));
					if (i == 0)
						bytes += path;
					if (i % 2)
						bytes.append(20, 'v');
				}
				return bytes + "samples";
			};
			const auto readTerrain = [&]
			{
				std::ifstream file(terrain, std::ios::binary);
				return std::string(std::istreambuf_iterator<char>(file), {});
			};
			std::ofstream(terrain, std::ios::binary) << terrainBytes("Two/Duplicate.cs");
			panel.CollectUses({ second });
			Require(panel.m_Uses.size() == 1 && panel.m_Uses[0].filename() == "Uses.lprefab",
					"Find References missed the file that uses the asset");
			panel.CollectUses({ first });
			Require(panel.m_Uses.empty(), "Find References confused two assets with one name");
			// Model files name textures inside: a binary FBX string, an MTL line, a URI with %20.
			const char fbx[] = "S\x0d\0\0\0..\\Wood.PNG";
			std::ofstream(directory / "Assets" / "Box.fbx", std::ios::binary).write(fbx, sizeof(fbx) - 1);
			std::ofstream(directory / "Assets" / "Box.mtl") << "map_Kd old_wood.png\n";
			std::ofstream(directory / "Assets" / "Box.gltf") << "{\"uri\": \"tex/my%20wood.png\"}";
			const auto naming = [&](const char* texture)
			{
				return AssetUsage::FindReferencingFiles(directory, directory / "Assets", { { 0, texture } });
			};
			Require(naming("wood.png").size() == 1 && naming("my wood.png").size() == 1 && naming("ood.png").empty(),
					"Model files naming a texture were not found");
			for (const char* model : { "Box.fbx", "Box.mtl", "Box.gltf" })
				std::filesystem::remove(directory / "Assets" / model);
			panel.m_ReferencesAsset = second;
			panel.m_OpenReferencesPopup = true;
			frame(1100.0f);
			frame(1100.0f);
			const auto* references = ImGui::FindWindowByName("References");
			Require(references && references->Active && panel.m_Uses.size() == 1, "The References popup did not open");
			io.AddKeyEvent(ImGuiKey_Escape, true);
			frame(1100.0f);
			io.AddKeyEvent(ImGuiKey_Escape, false);
			frame(1100.0f);
			panel.ClearSelections();
			panel.SelectItem(second);
			panel.m_OpenDeletePopup = true;
			frame(1100.0f);
			frame(1100.0f);
			const auto* confirm = ImGui::FindWindowByName("Delete");
			Require(confirm && confirm->Active && panel.m_Uses.size() == 1, "The delete dialog did not list what uses the asset");
			ImGui::ClosePopupsOverWindow(nullptr, false);
			panel.ClearSelections();

			std::vector<std::function<void()>> undo;
			panel.SetUndoPush([&](const std::string&, std::function<void()> before, std::function<void()>)
							  { undo.push_back(std::move(before)); });
			pickerFrame(true);
			pickerFrame();
			const auto revision = manager->GetAssetRegistry().GetRevision();
			Require(panel.RenameAsset(second, "Renamed") && undo.size() == 1 &&
						manager->GetAssetRegistry().GetRevision() > revision,
					"Asset rename did not preserve its identity and publish metadata invalidation");
			Require(readUser() == "Clip: Two/Renamed.cs\nList: ['Two/Renamed.cs', Two/Duplicate.csv]\nNote: see Two/Duplicate.cs\n",
					"Rename did not rewrite exactly the saved references");
			Require(readTerrain() == terrainBytes("Two/Renamed.cs"), "Rename did not rewrite the terrain's layer path");
			io.AddInputCharactersUTF8("Renamed");
			pickerFrame();
			io.AddKeyEvent(ImGuiKey_Enter, true);
			pickerFrame();
			Require(changed && picked == second,
					"An open picker retained stale labels after an asset rename");
			io.AddKeyEvent(ImGuiKey_Enter, false);
			pickerFrame();
			undo.back()();
			Require(manager->GetMetadata(second).FilePath == "Two/Duplicate.cs",
					"Browser rename undo lost the original path or asset identity");
			Require(readUser().starts_with("Clip: Two/Duplicate.cs\n"), "Rename undo left the references renamed");
			panel.Refresh();
			Require(panel.DeleteDirectory(panel.GetDirectory("Two")) && !std::filesystem::exists(directory / "Assets" / "Two") &&
						!manager->GetMetadata(second).IsValid(),
					"Folder delete left the folder or its assets behind");
			undo.back()();
			Require(manager->GetMetadata(second).FilePath == "Two/Duplicate.cs" &&
						std::filesystem::exists(directory / "Assets" / "Two" / "Duplicate.cs"),
					"Folder delete undo did not restore the folder with the same asset handles");
			panel.SetUndoPush({});
			Require(Utils::PathToUTF8(std::filesystem::path(u8"Folder/\u00e9\u754c.txt")) ==
						"Folder/\xc3\xa9\xe7\x95\x8c.txt",
					"Portable UI path labels did not preserve UTF-8");
			panel.m_CopiedAssets.Select(second);
			panel.OnProjectChanged(nullptr);
			Require(panel.m_CurrentItems.Items.empty() && panel.m_FolderRoots.empty() &&
						panel.m_LocationLabel.empty() && !panel.m_NextDirectory &&
						!panel.GetSelectionCount() && panel.m_CopiedAssets.SelectionCount() == 0,
					"Project change retained browser context from the previous project");
		}
		catch (const std::exception& error)
		{
			failures.push_back(error.what());
		}
		panel.SetUndoPush({});
		s_ThumbnailWorkPaused = thumbnailsPaused;
		ImGui::DestroyContext(context);
		ImGui::SetCurrentContext(previous);
		return failures.empty();
	}
} // namespace Lux
#endif
