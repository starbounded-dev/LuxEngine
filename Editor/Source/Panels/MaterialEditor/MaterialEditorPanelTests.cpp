// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "Panels/NodeCanvas/NodeCanvasPanel.h"
#include "Panels/NodeCanvas/ParticleGraphDocument.h"
#include "Panels/NodeCanvas/AnimationGraphDocument.h"
#include "MaterialGraphDocument.h"

#ifndef LUX_DIST
#include "MaterialGraphCanvas.h"

#include <imgui-node-editor/imgui_node_editor.h>
#include "MaterialPreview.h"
#include "Lux/Audio/Sound.h"
#include "Lux/Animation/Animation.h"
#include "Lux/Asset/AssetImporter.h"
#include "Lux/Asset/AssetManager.h"
#include "Lux/Asset/MaterialSerializer.h"
#include "Lux/Editor/SelectionManager.h"
#include "Lux/ImGui/PanelControls.h"
#include "Lux/Core/Application.h"
#include "Lux/Renderer/MaterialGraph/MaterialGraphRegistry.h"
#include "Lux/Renderer/Renderer.h"
#include "Lux/Serialization/Yaml.h"
#include "Lux/Utilities/FileSystem.h"

#include <imgui/imgui_internal.h>
#include <chrono>
#include <fstream>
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
	} // namespace

	bool NodeCanvasPanel::RunSelfTests(const std::filesystem::path& directory,
										   std::vector<std::string>& failures)
	{
#ifdef _MSC_VER
		_CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
		_CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
		_CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
		_CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
#endif
		ImGuiContext* previous = ImGui::GetCurrentContext();
		ImGuiContext* context = ImGui::CreateContext();
		ImGui::SetCurrentContext(context);
		try
		{
			Require(Project::GetActive() && Project::GetActive()->GetProjectDirectory() == directory,
					"Material tests require the runner's disposable project as the active project");
			auto& io = ImGui::GetIO();
			io.IniFilename = nullptr;
			io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
			io.DisplaySize = {1920.0f, 1080.0f};
			io.Fonts->AddFontDefault();
			unsigned char* pixels = nullptr;
			int atlasWidth = 0, atlasHeight = 0;
			io.Fonts->GetTexDataAsRGBA32(&pixels, &atlasWidth, &atlasHeight);
			NodeCanvasPanel panel;
			const AssetHandle handle = AssetManager::ImportAsset("Surface.lmat");
			panel.OpenAsset(handle);
			Require(panel.m_Documents.size() == 1, "Cannot open the test material");
			Ref<MaterialAsset> material = AssetManager::GetAsset<MaterialAsset>(handle);
			auto* document = static_cast<MaterialGraphDocument*>(panel.GetActiveDocument());
			material->SetRoughness(0.73f);
			Require(document->IsDirty() && document->Save() && !document->IsDirty(),
					"A material edit did not save and clear its dirty state");
			const auto saved = document->Saved;
			auto manager = Project::GetEditorAssetManager();
			const AssetMetadata metadata = manager->GetMetadata(handle);
			AssetMetadata unavailable = metadata;
			unavailable.FilePath = "missing-folder/Surface.lmat";
			manager->SetMetadata(handle, unavailable);
			material->SetRoughness(0.19f);
			Require(!document->Save() && document->IsDirty() &&
						!document->SaveError.empty() && document->Saved == saved,
					"A failed save cleared the dirty state, saved snapshot or feedback");
			manager->SetMetadata(handle, metadata);
			Require(document->Save() && document->SaveError.empty(),
					"Retry did not save the retained material");
			Ref<Asset> loaded;
			Require(MaterialSerializer{}.TryLoadData(metadata, loaded) &&
						loaded.As<MaterialAsset>()->GetRoughness() == 0.19f,
					"Reload did not retain the authored value");

			ImGui::NewFrame();
			ImGui::Begin("Material undo test");
			document->EditBaseline = MaterialGraphDocument::MaterialState::Capture(material);
			material->SetMetalness(0.66f);
			document->TrackEdit(material);
			ImGui::End();
			ImGui::Render();
			Require(document->CanUndo(), "Material edit did not make an undo command");
			document->Undo();
			Require(material->GetMetalness() == saved.Metalness,
					"Material undo did not restore the prior value");
			document->Redo();
			Require(material->GetMetalness() == 0.66f, "Material redo lost its authored value");

			material->SetGraph(MaterialGraph::CreateDefault());
			auto graph = material->GetGraph();
			const uint32_t output = graph->Nodes.front().ID;
			const uint32_t value = graph->AddNode("Float", {100.0f, 40.0f})->ID;
			Require(graph->Connect(value, 0, output, 1), "Cannot connect a graph value");
			Require(!graph->CanConnect(output, 0, value, 0), "Invalid graph link was accepted");
			Require(document->Save(), "Graph material could not be saved");
			const std::string graphSaved = document->SavedGraph;
			material->SetGraph(nullptr);
			document->RevertDocument(material);
			Require(material->GetGraph() &&
						MaterialGraphCanvas::Snapshot(*material->GetGraph()) == graphSaved,
					"Revert did not restore a removed graph");
			document->Undo();
			Require(!material->GetGraph(), "Graph revert could not be undone");
			document->Redo();
			{
				AssetSerializationInfo info;
				{
					FileStreamWriter stream(directory / "material-pack.bin");
					Require(MaterialSerializer{}.SerializeToAssetPack(handle, stream, info) && stream.Flush(),
							"Cannot pack the authored graph material");
				}
				FileStreamReader stream(directory / "material-pack.bin");
				AssetPackFile::AssetInfo packed{};
				packed.PackedOffset = info.Offset;
				packed.PackedSize = info.Size;
				Ref<MaterialAsset> unpacked =
					MaterialSerializer{}.DeserializeFromAssetPack(stream, packed).As<MaterialAsset>();
				Require(unpacked && unpacked->GetGraph() && unpacked->GetGraph()->Links.size() == 1 &&
							unpacked->GetRoughness() == material->GetRoughness(),
						"Packed material lost its authored graph or surface values");
			}
			Require(FileSystem::WriteFileAtomically(directory / "Assets/Instance.lmat",
													"Material:\n  Roughness: 0.5\n"),
					"Cannot create instance fixture");
			const AssetHandle instanceHandle = AssetManager::ImportAsset("Instance.lmat");
			Ref<MaterialAsset> instance = AssetManager::GetAsset<MaterialAsset>(instanceHandle);
			Require(instance && instance->SetParent(handle), "Cannot parent the instance fixture");
			instance->InheritFrom(*material);
			NodeCanvasPanel instancePanel;
			instancePanel.OpenAsset(instanceHandle);
			auto* instanceDocument = static_cast<MaterialGraphDocument*>(instancePanel.GetActiveDocument());
			Require(instanceDocument && instanceDocument->Save(),
					"Cannot save an instance");
			instance->SetRoughness(0.82f);
			instance->UpdateOverrides(*material);
			instanceDocument->RevertDocument(instance);
			Require(instance->GetGraph() == material->GetGraph() &&
						instance->GetRoughness() == material->GetRoughness(),
					"Revert detached an instance from its inherited graph or values");

			document->m_ShowPreview = false; // Exercise composition without scheduling a GPU preview.
			document->m_ShowGraph = true;
			bool open = true;
			NodeCanvasCore otherCanvas;
			auto frame = [&](float width)
			{
				ImGui::NewFrame();
				ImGui::SetNextWindowPos({0.0f, 0.0f});
				// The panel supplies its own FirstUseEver default. Resize the existing window,
				// rather than overwriting next-window data that the panel then replaces.
				if (ImGui::FindWindowByName(NodeCanvasPanel::PrimaryName))
					ImGui::SetWindowSize(NodeCanvasPanel::PrimaryName, {width, 700.0f}, ImGuiCond_Always);
				const NodeCanvasCore::ContextScope otherContext(otherCanvas);
				auto* previousCanvas = ax::NodeEditor::GetCurrentEditor();
				panel.OnImGuiRender(open);
				Require(previousCanvas && ax::NodeEditor::GetCurrentEditor() == previousCanvas,
					"Drawing the material graph changed another canvas context");
				ImGui::Render();
			};
			for (float scale : {1.0f, 1.5f})
			{
				ImGui::GetStyle() = ImGuiStyle{};
				ImGui::GetStyle().ScaleAllSizes(scale);
				ImGui::GetStyle().FontScaleMain = scale;
				for (float width : {1400.0f, 700.0f, 280.0f, 1400.0f})
				{
					frame(width * scale);
					frame(width * scale);
					if (width == 280.0f)
						Require(document->m_Compact, "The material did not reflow at a narrow width");
					if (width == 1400.0f)
						Require(!document->m_Compact, "The material did not restore its wide composition");
				}
			}
			Require(!document->IsDirty(), "View-only graph resizing changed the asset");
			if (FileSystem::HasEnvironmentVariable("LUX_NODE_CANVAS_PROFILE"))
			{
				Require(FileSystem::WriteFileAtomically(directory / "Assets/CanvasProfile.lmat",
					"Material:\n  Roughness: 0.5\n"), "Cannot write the canvas profile fixture");
				const AssetHandle largeHandle = AssetManager::ImportAsset("CanvasProfile.lmat");
				auto largeMaterial = AssetManager::GetAsset<MaterialAsset>(largeHandle);
				Require(static_cast<bool>(largeMaterial), "Cannot load the canvas profile fixture");
				auto largeGraph = MaterialGraph::CreateDefault();
				for (uint32_t i = 0; i < 180; ++i)
				{
					Require(largeGraph->AddNode("Float", { 180.0f * (i % 12 + 1), 100.0f * (i / 12) }),
						"Could not add the large graph's profile nodes");
				}
				largeMaterial->SetGraph(largeGraph);

				NodeCanvasPanel probe("Node Canvas Profile");
				probe.LoadState(Yaml::Load("ShowPreview: false\nShowGraph: true\n"));
				Require(probe.OpenAsset(handle), "Cannot open the profile control graph");
				const auto profileFrame = [&]
				{
					ImGui::NewFrame();
					ImGui::SetNextWindowPos({ 0.0f, 0.0f });
					ImGui::SetNextWindowSize({ 1250.0f, 700.0f });
					ImGui::SetNextWindowFocus();
					probe.OnImGuiRender(open);
					ImGui::Render();
				};
				const auto profile = [&](const char* label)
				{
					std::array<double, 3> runs;
					for (auto& run : runs)
					{
						for (int warmup = 0; warmup < 30; ++warmup)
							profileFrame();
						std::array<double, 90> samples;
						for (auto& sample : samples)
						{
							const auto start = std::chrono::steady_clock::now();
							profileFrame();
							sample = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
						}
						std::ranges::sort(samples);
						run = samples[samples.size() / 2];
					}
					std::ranges::sort(runs);
					LUX_CORE_INFO_TAG("Editor", "NODE_CANVAS_PROFILE {} median {:.3f} ms", label, runs[1]);
				};

				profile("small graph");
				Require(probe.OpenAsset(largeHandle) && probe.OpenAsset(handle), "Cannot open the inactive profile graph");
				auto& largeDocument = static_cast<MaterialGraphDocument&>(*probe.m_Documents.back());
				profile("small graph with 181-node tab inactive");
				const auto view = [&]
				{
					Yaml::Writer state;
					state << Yaml::BeginMap;
					largeDocument.SaveView(state, true);
					state << Yaml::EndMap;
					return Yaml::Load(state.str())["CanvasView"].as<std::string>("");
				};
				Require(view().empty(), "The inactive large graph drew and captured a view");
				Require(probe.OpenAsset(largeHandle), "Cannot select the large profile graph");
				profile("181-node graph");
				Require(!view().empty(), "The large graph did not draw when selected");
			}

			NodeCanvasCore beforeRestart, afterRestart;
			const auto drawProbe = [&](NodeCanvasCore& canvas, bool select)
			{
				constexpr uintptr_t nodeID = 73;
				ImGui::NewFrame();
				ImGui::SetNextWindowPos({ 0.0f, 0.0f });
				ImGui::SetNextWindowSize({ 700.0f, 500.0f });
				ImGui::Begin("Canvas settings");
				const NodeCanvasCore::ContextScope canvasContext(canvas);
				canvas.Begin("##state_probe", false);
				ax::NodeEditor::SetNodePosition(nodeID, { 50.0f, 50.0f });
				ax::NodeEditor::BeginNode(nodeID);
				ImGui::TextUnformatted("State probe");
				ax::NodeEditor::EndNode();
				if (select)
					ax::NodeEditor::SelectNode(nodeID);
				ax::NodeEditor::End();
				const bool selected = ax::NodeEditor::IsNodeSelected(nodeID);
				ImGui::End();
				ImGui::Render();
				return selected;
			};
			Require(drawProbe(beforeRestart, true), "Could not select the canvas probe node");
			Require(!beforeRestart.GetView().empty() && beforeRestart.GetView().find("\"nodes\"") == std::string::npos,
				"Canvas settings failed to capture navigation or included authored node data");
			afterRestart.RestoreView(beforeRestart.GetView());
			Require(drawProbe(afterRestart, false), "Canvas selection did not survive a context restart");

			float fraction = 0.3f;
			ImVec2 splitterPoint;
			auto splitterFrame = [&](bool focus = false)
			{
				ImGui::NewFrame();
				ImGui::SetNextWindowPos({0.0f, 0.0f});
				ImGui::SetNextWindowSize({900.0f, 300.0f});
				ImGui::Begin("Splitter navigation");
				const auto split =
					ImGuiEx::PanelSplitWidths(ImGui::GetContentRegionAvail().x, fraction, 100.0f, 100.0f);
				ImGuiEx::PanelSplitHandle("##splitter", split, fraction);
				const ImVec2 minimum = ImGui::GetItemRectMin();
				const ImVec2 maximum = ImGui::GetItemRectMax();
				splitterPoint = {(minimum.x + maximum.x) * 0.5f, (minimum.y + maximum.y) * 0.5f};
				if (focus)
				{
					ImGui::FocusWindow(ImGui::GetCurrentWindow());
					ImGui::SetFocusID(ImGui::GetID("##splitter"), ImGui::GetCurrentWindow());
					ImGui::SetNavCursorVisible(true);
				}
				ImGui::SameLine();
				ImGui::Button("Another control");
				ImGui::End();
				ImGui::Render();
			};
			splitterFrame();
			splitterFrame(true);
			io.AddKeyEvent(ImGuiKey_Enter, true);
			splitterFrame();
			io.AddKeyEvent(ImGuiKey_Enter, false);
			splitterFrame();
			io.AddKeyEvent(ImGuiKey_RightArrow, true);
			splitterFrame();
			const float firstMove = fraction;
			io.AddKeyEvent(ImGuiKey_RightArrow, false);
			splitterFrame();
			io.AddKeyEvent(ImGuiKey_RightArrow, true);
			splitterFrame();
			if (!(firstMove > 0.3f && fraction > firstMove))
				throw std::runtime_error(
					std::format("Keyboard split did not move: first={}, second={}, active={}, nav={}",
								firstMove, fraction, GImGui->ActiveId, GImGui->NavId));
			io.AddKeyEvent(ImGuiKey_RightArrow, false);
			io.AddKeyEvent(ImGuiKey_Escape, true);
			splitterFrame();
			io.AddKeyEvent(ImGuiKey_Escape, false);
			splitterFrame();
			const float beforeDrag = fraction;
			const ImVec2 dragStart = splitterPoint;
			io.AddMousePosEvent(dragStart.x, dragStart.y);
			splitterFrame();
			io.AddMouseButtonEvent(0, true);
			splitterFrame();
			io.AddMousePosEvent(dragStart.x + 80.0f, dragStart.y);
			splitterFrame();
			io.AddMousePosEvent(dragStart.x + 160.0f, dragStart.y);
			splitterFrame();
			io.AddMouseButtonEvent(0, false);
			splitterFrame();
			Require(fraction > beforeDrag + 0.1f, "Pointer dragging did not resize the split");
			panel.LoadState(Yaml::Load(
				"ShowPreview: false\nGraphDetails: false\nGraphMinimap: false\nPreviewFraction: .nan\n"));
			Yaml::Writer state;
			state << Yaml::BeginMap;
			panel.SaveState(state);
			state << Yaml::EndMap;
			const auto restored = Yaml::Load(state.str());
			Require(!restored["ShowPreview"].as<bool>() && !restored["GraphDetails"].as<bool>() &&
						!restored["GraphMinimap"].as<bool>() && document->m_PreviewFraction == 0.3f,
					"Presentation choices did not round-trip or nonfinite sizing was accepted");
			panel.OpenAsset(instanceHandle);
			auto* secondTab = static_cast<MaterialGraphDocument*>(panel.GetActiveDocument());
			secondTab->PushUndo([instance]() mutable { instance->SetRoughness(0.34f); },
				[instance]() mutable { instance->SetRoughness(0.67f); });
			const float firstRoughness = material->GetRoughness();
			secondTab->Undo();
			Require(instance->GetRoughness() == 0.34f && material->GetRoughness() == firstRoughness,
				"Undo in the second canvas tab affected the first material");
			secondTab->Redo();
			Require(instance->GetRoughness() == 0.67f, "Redo did not target the selected document");
			panel.RequestCloseDocument(1);
			Require(panel.m_PendingCloseIndex == 1 && panel.HasDocument(instanceHandle),
				"A dirty graph tab closed without offering to save");
			panel.m_PendingCloseIndex = -1;
			panel.m_OpenCloseConfirm = false;
			panel.OpenAsset(handle);
			Require(panel.GetActiveDocument() == document && panel.m_Documents.size() == 2,
				"Reopening a material did not focus its existing tab");
			Yaml::Writer tabs;
			tabs << Yaml::BeginMap;
			panel.SaveState(tabs);
			tabs << Yaml::EndMap;
			NodeCanvasPanel restarted;
			restarted.LoadState(Yaml::Load(tabs.str()));
			Require(restarted.m_Documents.size() == 2 && restarted.GetActiveDocument()->Handle == handle,
				"Materials or the active tab were lost when restoring the workspace");
			panel.OnClose();
			Require(panel.GetActiveDocument() == document, "Hiding materials destroyed an open document");
			const auto animationPath = directory / "Assets/LuxBiped.lanimgraph";
			const auto readGraphFile = [&]
			{
				std::ifstream file(animationPath, std::ios::binary);
				Require(static_cast<bool>(file), "Cannot read the animation graph fixture");
				return std::string(std::istreambuf_iterator<char>(file), {});
			};
			const std::string original = readGraphFile();
			const AssetHandle animationHandle = AssetManager::ImportAsset("LuxBiped.lanimgraph");
			NodeCanvasPanel animationCanvas(SecondaryName);
			Require(animationCanvas.OpenAsset(animationHandle), "Cannot open the animation graph in a second canvas");
			auto* animation = static_cast<AnimationGraphDocument*>(animationCanvas.GetActiveDocument());
			Require(animation->Save() && readGraphFile() == original, "An unchanged animation graph was rewritten");

			animation->AddState();
			animation->RefreshDraft(true);
			Require(animation->IsDirty() && animation->CanUndo(), "Adding a state did not create a draft and undo step");
			animation->Undo();
			Require(!animation->IsDirty(), "Animation undo did not restore the saved draft");
			animation->Redo();
			const auto source = AssetManager::GetAsset<AnimationGraph>(animationHandle);
			const uint64_t revision = source->GetRevision();
			const uint32_t to = animation->m_Draft->Transitions[0].To;
			animation->m_Draft->Transitions[0].To = AnimationGraph::StateNone;
			animation->MarkEdited();
			Require(!animation->Save() && animation->m_InvalidTransition == 0 && readGraphFile() == original,
				"Invalid transition overwrote the saved graph");
			animation->m_Draft->Transitions[0].To = to;
			animation->MarkEdited();
			Require(animation->Save() && !animation->IsDirty() && source->GetRevision() == revision + 1 &&
				source->States.size() == 3, "Saving the animation graph did not refresh the source");
			AnimationGraph loadedGraph;
			Require(loadedGraph.FromYAML(readGraphFile()) && loadedGraph.Transitions.size() == 2 && loadedGraph.States.size() == 3,
				"Saved graph could not be loaded with its authored states and transitions");

			for (float width : { 920.0f, 270.0f })
			{
				for (int pass = 0; pass < 2; ++pass)
				{
					ImGui::NewFrame();
					ImGui::SetNextWindowPos({ 0.0f, 0.0f });
					if (ImGui::FindWindowByName(SecondaryName))
						ImGui::SetWindowSize(SecondaryName, { width, 700.0f }, ImGuiCond_Always);
					panel.OnImGuiRender(open);
					ImGui::SetNextWindowPos({ 960.0f, 0.0f });
					animationCanvas.OnImGuiRender(open);
					ImGui::Render();
				}
			}
			Require(animationCanvas.HasDocument(animationHandle) && panel.HasDocument(handle),
				"The two canvas instances did not retain their separate documents");

			// A particle graph: open it, draw it, edit, undo, save.
			{
				Particles::Graph fresh;
				fresh.MakeDefault();
				std::ofstream(directory / "Assets/Selftest.lpgraph", std::ios::binary) << fresh.ToYAML();
				const AssetHandle graphHandle = AssetManager::ImportAsset("Selftest.lpgraph");
				NodeCanvasPanel particleCanvas(SecondaryName);
				Require(particleCanvas.OpenAsset(graphHandle), "Cannot open a particle graph in a canvas");
				const auto draw = [&]
				{
					ImGui::NewFrame();
					particleCanvas.OnImGuiRender(open);
					ImGui::Render();
				};
				draw();
				draw();
				auto* particle = static_cast<ParticleGraphDocument*>(particleCanvas.GetActiveDocument());
				Require(!particle->IsDirty(), "Drawing an untouched particle graph marked it changed");
				Ref<Particles::Graph> loaded = AssetManager::GetAsset<Particles::Graph>(graphHandle);
				const uint32_t output = loaded->Nodes[0].ID;
				const uint32_t number = loaded->AddNode("Number", { 0.0f, 0.0f })->ID;
				loaded->Connect(number, output, static_cast<uint32_t>(Particles::GraphOutput::Size));
				draw();
				draw();
				Require(particle->IsDirty() && particle->CanUndo() && loaded->GetCompiled()->Look.Outputs[0] >= 0,
					"Editing a particle graph did not recompile it with an undo step");
				particle->Undo();
				draw();
				Require(!particle->IsDirty() && loaded->Nodes.size() == 1, "Particle graph undo did not restore it");
				particle->Redo();
				draw();
				Require(particle->Save() && !particle->IsDirty(), "Saving a particle graph failed");
				particleCanvas.OnClose();
			}

			// A Sound as a node graph: open it, draw it, change the tree, discard.
			{
				Sound fresh;
				if (fresh.Nodes.empty())
					fresh.Nodes.emplace_back();
				fresh.Nodes[0].Type = SoundNodeType::Sequence;
				fresh.AddNode(0, SoundNodeType::Clip);
				fresh.AddNode(0, SoundNodeType::Clip);
				std::ofstream(directory / "Assets/Selftest.lsound", std::ios::binary) << fresh.ToYAML();
				const AssetHandle soundHandle = AssetManager::ImportAsset("Selftest.lsound");
				NodeCanvasPanel soundCanvas(SecondaryName);
				Require(soundCanvas.OpenAsset(soundHandle), "Cannot open a Sound in a canvas");
				const auto draw = [&]
				{
					ImGui::NewFrame();
					soundCanvas.OnImGuiRender(open);
					ImGui::Render();
				};
				draw();
				draw();
				GraphDocument* document = soundCanvas.GetActiveDocument();
				Require(!document->IsDirty(), "Drawing an untouched Sound graph marked it changed");
				Ref<Sound> loaded = AssetManager::GetAsset<Sound>(soundHandle);
				loaded->AddNode(0, SoundNodeType::Layer);
				draw();
				Require(document->IsDirty() && loaded->Nodes.size() == 4, "A new node did not mark the Sound graph changed");
				loaded->RemoveNode(3);
				draw();
				Require(!document->IsDirty(), "Removing the new node did not restore the Sound graph");
				soundCanvas.OnClose();
			}

			const auto drawTransitionCanvas = [&]
			{
				ImGui::NewFrame();
				ImGui::SetNextWindowSize({ 500.0f, 320.0f });
				ImGui::Begin("Animation transition canvas");
				animation->DrawCanvas(AnimationGraph::StateNone);
				ImGui::End();
				ImGui::Render();
			};
			animation->m_SelectedTransition = 0;
			animation->m_SyncLinkSelection = true;
			drawTransitionCanvas();
			const auto earlierTarget = animation->m_Draft->Transitions[0].To;
			ImGui::NewFrame();
			ImGui::SetNextWindowSize({ 500.0f, 320.0f });
			ImGui::Begin("Animation transition controls");
			const ImGuiID later = ImGui::GetID("Later");
			GImGui->NavActivateId = later;
			GImGui->NavActivateDownId = later;
			GImGui->NavActivatePressedId = later;
			animation->DrawTransition();
			ImGui::End();
			ImGui::Render();
			drawTransitionCanvas();
			{
				const NodeCanvasCore::ContextScope current(animation->m_Canvas);
				ax::NodeEditor::LinkId selected;
				Require(ax::NodeEditor::GetSelectedLinks(&selected, 1) == 1 && selected.Get() == 2 &&
					animation->m_SelectedTransition == 1 && animation->m_Draft->Transitions[1].To == earlierTarget,
					"Reordering a transition lost the selection of the moved link");
			}
			animation->Discard();

			auto scene = Ref<Scene>::Create();
			auto entity = scene->CreateEntity("Animation preview");
			auto& skeleton = entity.AddComponent<SkeletonComponent>();
			skeleton.Graph = animationHandle;
			ResetAnimator(skeleton.State, 0.0f, true);
			SelectionManager::Select(SelectionContext::Scene, entity.GetUUID());
			SyncAnimatorGraph(skeleton.State, source, 0.0f);
			Require(animation->FindPreview(*scene) == &skeleton, "Selected skeleton did not resolve for preview");
			--skeleton.State.GraphRevision;
			Require(animation->FindPreview(*scene) == nullptr, "Preview exposed controls from a stale graph revision");
			SyncAnimatorGraph(skeleton.State, source, 0.0f);
			SelectionManager::Deselect(SelectionContext::Scene, entity.GetUUID());
			auto clip = Ref<Animation>::Create();
			clip->SetDuration(1.0f);
			const AssetHandle clipHandle = AssetManager::AddMemoryOnlyAsset(clip);
			skeleton.State.GraphClip = clipHandle;
			const auto preview = [&](const char* action, int parameter = -1)
			{
				ImGui::NewFrame();
				ImGui::SetNextWindowSize({ 500.0f, 320.0f });
				ImGui::Begin("Animation preview controls");
				ImGui::SetNextItemOpen(true, ImGuiCond_Always);
				if (parameter >= 0)
					ImGui::PushID(parameter);
				const ImGuiID id = ImGui::GetID(action);
				if (parameter >= 0)
					ImGui::PopID();
				GImGui->NavActivateId = id;
				GImGui->NavActivateDownId = id;
				GImGui->NavActivatePressedId = id;
				animation->DrawPreview(skeleton);
				ImGui::End();
				ImGui::Render();
			};
			preview("###transport");
			Require(!skeleton.State.Playing && skeleton.State.PreviewOverride, "Preview Pause did not hold the animation");
			preview("###transport");
			Require(skeleton.State.Playing, "Preview Play did not resume the animation");
			preview("Trigger", 1);
			Require(skeleton.State.Graph.Values[1] == 1.0f && source->Parameters[1].Default == 0.0f &&
				!animation->IsDirty(), "Preview trigger did not stay in the runtime parameter state");
			AssetManager::RemoveAsset(clipHandle);
			panel.OnProjectChanged(nullptr);
			Require(panel.m_Documents.empty(),
					"Project change retained material documents from the old project");
		}
		catch (const std::exception& error)
		{
			failures.push_back(error.what());
		}
		ImGui::DestroyContext(context);
		ImGui::SetCurrentContext(previous);
		if (failures.empty())
		{
			try
			{
				// The normal frame handshake exercises GPU preview lifetime without desktop input.
				NodeCanvasPanel live;
				std::vector<int> submissionOrder;
				Renderer::Submit(
					[&submissionOrder]()
					{
						submissionOrder.push_back(1);
						Renderer::Submit([&submissionOrder]() { submissionOrder.push_back(2); });
						submissionOrder.push_back(3);
					});
				Renderer::Submit([&submissionOrder]() { submissionOrder.push_back(4); });
				const AssetHandle handle = AssetManager::ImportAsset("Surface.lmat");
				live.OpenAsset(handle);
				auto* liveDocument = static_cast<MaterialGraphDocument*>(live.GetActiveDocument());
				Require(liveDocument, "Could not open the live graph document");
				liveDocument->m_ShowGraph = true;
				bool open = true;
				auto render = [&](float width)
				{
					for (int i = 0; i < 8; ++i)
					{
						MaterialGraphRegistry::Update();
						Application::Get().RenderStartupFrame(
							[&]()
							{
								ImGui::SetNextWindowPos(ImGui::GetMainViewport()->WorkPos);
								ImGui::SetNextWindowDockID(0, ImGuiCond_Always);
								if (ImGui::FindWindowByName(NodeCanvasPanel::PrimaryName))
									ImGui::SetWindowSize(NodeCanvasPanel::PrimaryName, {width, 700.0f},
														 ImGuiCond_Always);
								live.OnImGuiRender(open);
							});
					}
				};
				render(1250.0f);
				Require(submissionOrder == std::vector<int>({1, 2, 3, 4}),
						"Nested render work ran after a later command instead of inline");
				Require(liveDocument->m_PreviewSession->Preview && liveDocument->m_PreviewSession->Preview->GetMaterial() == handle  ,
						"The normal preview/canvas did not render in application frames");
				Ref<MaterialAsset> material = AssetManager::GetAsset<MaterialAsset>(handle);
				auto graph = material->GetGraph();
				const auto value =
					std::find_if(graph->Nodes.begin(), graph->Nodes.end(),
								 [](const MaterialGraphNode& node) { return node.Type == "Float"; });
				Require(value != graph->Nodes.end(), "The saved graph lost its value node");
				// Force reflection to drop graph-only uniforms, then introduce them again on the
				// same render passes. A warm shader cache cannot bypass this reload transition.
				material->SetGraph(nullptr);
				MaterialGraphRegistry::Unregister(handle);
				render(1250.0f);
				material->SetGraph(graph);
				MaterialGraphRegistry::Register(handle);
				render(1250.0f);
				value->Type = "UnknownNodeForValidation";
				MaterialGraphRegistry::MarkDirty();
				render(1250.0f);
				Require(!MaterialGraphRegistry::GetErrors(handle).empty(),
						"An invalid graph did not publish its compile errors");
				value->Type = "Float";
				MaterialGraphRegistry::MarkDirty();
				render(1250.0f);
				Require(MaterialGraphRegistry::GetErrors(handle).empty(),
						"Repairing a graph did not clear its compile errors");
				liveDocument->Canvas.PreviewNode(value->ID);
				render(1250.0f);
				const AssetHandle preview = liveDocument->Canvas.GetPreviewMaterial();
				Require(preview && liveDocument->m_PreviewSession->Preview->GetMaterial() == preview,
						"Node preview did not reach the preview viewport");
				liveDocument->m_ShowPreview = false;
				render(1250.0f);
				Require(liveDocument->Canvas.GetPreviewMaterial() == preview,
						"Hiding the preview replaced its node material");
				liveDocument->m_NarrowPreview = true;
				render(300.0f);
				Require(liveDocument->m_Compact && liveDocument->m_PreviewSession->Preview->GetMaterial() == preview,
						"Narrow Preview did not retain the same node preview");
				WeakRef<MaterialGraphDocument::PreviewSession> previewSession(liveDocument->m_PreviewSession);
				live.CloseDocument(0);
				Require(!AssetManager::IsAssetHandleValid(preview), "Closing the material leaked its node preview");
				live.OnProjectChanged(nullptr);
				Require(!previewSession.IsValid(), "Project change retained the previous preview scene");
			}
			catch (const std::exception& error)
			{
				failures.push_back(error.what());
			}
		}
		return failures.empty();
	}
} // namespace Lux
#endif
