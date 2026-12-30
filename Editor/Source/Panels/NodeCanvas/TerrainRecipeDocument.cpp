// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "TerrainRecipeDocument.h"

#include "Lux/Asset/AssetImporter.h"
#include "Lux/Asset/AssetManager.h"
#include "Lux/Editor/FontAwesome.h"
#include "Lux/ImGui/Colors.h"
#include "Lux/ImGui/ImGuiEx.h"
#include "Lux/ImGui/PanelControls.h"
#include "Lux/Serialization/Yaml.h"

#include <imgui-node-editor/imgui_node_editor.h>

namespace ed = ax::NodeEditor;

namespace Lux
{
	namespace
	{
		uintptr_t OutputPin(uint32_t node) { return (static_cast<uintptr_t>(node) << 8) | 1u; }
		uintptr_t InputPin(uint32_t node, uint32_t pin) { return (static_cast<uintptr_t>(node) << 8) | (pin + 2u); }
		uint32_t NodeOf(uintptr_t pin) { return static_cast<uint32_t>(pin >> 8); }
		uint32_t IndexOf(uintptr_t pin) { return static_cast<uint32_t>(pin & 0xff); } // 1: the output
	}

	GraphDocument::OpenFn TerrainRecipeDocument::MakeFactory()
	{
		return [](AssetHandle handle, const std::filesystem::path& path) -> Scope<GraphDocument>
		{
			const auto graph = AssetManager::GetAsset<TerrainRecipe>(handle);
			if (!graph)
				return {};
			return CreateScope<TerrainRecipeDocument>(graph, path);
		};
	}

	TerrainRecipeDocument::TerrainRecipeDocument(const Ref<TerrainRecipe>& graph, const std::filesystem::path& path)
		: GraphDocument(graph.As<Asset>()), m_Recipe(graph), m_Saved(graph->ToYAML()), m_Current(m_Saved), m_Baseline(m_Saved)
	{
		RefreshLabel(path);
	}

	bool TerrainRecipeDocument::Save()
	{
		if (!AssetImporter::TrySerialize(m_Recipe.As<Asset>()))
		{
			SaveError = "Could not write the terrain recipe. Check that its folder is writable.";
			return false;
		}
		m_Saved = m_Current = m_Recipe->ToYAML();
		SaveError.clear();
		return true;
	}

	void TerrainRecipeDocument::Restore(const std::string& snapshot)
	{
		m_Recipe->FromYAML(snapshot);
		m_Current = m_Baseline = snapshot;
		m_Placed.clear(); // place the nodes again
	}

	void TerrainRecipeDocument::Discard()
	{
		Restore(m_Saved);
		SaveError.clear();
	}

	void TerrainRecipeDocument::SaveView(Yaml::Writer& out, bool navigation) const
	{
		if (navigation)
			out << Yaml::Key << "TerrainRecipeView" << Yaml::Value << m_Canvas.GetView();
	}

	void TerrainRecipeDocument::LoadView(const Yaml::Node& state, bool navigation)
	{
		if (navigation && state["TerrainRecipeView"])
			m_Canvas.RestoreView(state["TerrainRecipeView"].as<std::string>(""));
	}

	void TerrainRecipeDocument::DrawNode(RecipeNode& node)
	{
		const RecipeNodeInfo* info = TerrainRecipe::FindNodeInfo(node.Type);
		if (!info)
			return;
		const float width = ImGui::GetFontSize() * 5.0f;

		ed::BeginNode(node.ID);
		ImGui::PushID(static_cast<int>(node.ID));
		ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(Colors::Theme::textBrighter), "%.*s", static_cast<int>(info->Type.size()), info->Type.data());
		ImGui::PushItemWidth(width);
		if (info->HasValue)
			ImGui::DragFloat("##value", &node.Value, 1.0f, 0.0f, 0.0f, info->Category == "Noise" ? "%.0f m" : "%.2f");
		node.Inputs.resize(info->Inputs.size());
		for (uint32_t pin = 0; pin < info->Inputs.size(); pin++)
		{
			const bool connected = m_Recipe->FindLinkInto(node.ID, pin) != nullptr;
			ImGui::PushID(static_cast<int>(pin));
			ed::BeginPin(InputPin(node.ID, pin), ed::PinKind::Input);
			ImGui::Text("%s %.*s", connected ? LUX_ICON_CIRCLE : LUX_ICON_CIRCLE_O, static_cast<int>(info->Inputs[pin].Name.size()), info->Inputs[pin].Name.data());
			ed::EndPin();
			// The output only takes what is connected, so its pin has no number to type.
			if (!connected && info->HasOutput)
			{
				ImGui::SameLine();
				ImGui::DragFloat("##input", &node.Inputs[pin], 0.5f);
			}
			ImGui::PopID();
		}
		if (info->HasOutput)
		{
			ed::BeginPin(OutputPin(node.ID), ed::PinKind::Output);
			ImGui::Text("Out %s", LUX_ICON_CIRCLE);
			ed::EndPin();
		}
		ImGui::PopItemWidth();
		ImGui::PopID();
		ed::EndNode();
	}

	void TerrainRecipeDocument::DrawPalette()
	{
		if (!m_OpenPalette && !NodeCanvasCore::IsSearchOpen(NodeCanvasCore::Search::Palette))
			return;
		const auto library = TerrainRecipe::GetNodeLibrary();
		std::vector<NodeCanvasCore::SearchItem> items;
		for (uint32_t i = 0; i < library.size(); i++)
			if (library[i].Type != "Output")
				items.push_back({ i + 1, library[i].Type, {}, library[i].Category, library[i].Help });
		const uint32_t chosen = m_Canvas.DrawSearch(NodeCanvasCore::Search::Palette, m_OpenPalette, items);
		m_OpenPalette = false;
		if (chosen && chosen <= library.size())
			m_Recipe->AddNode(library[chosen - 1].Type, { m_PalettePosition.x, m_PalettePosition.y });
	}

	AssetHandle TerrainRecipeDocument::Draw()
	{
		if (ImGui::Button("Save"))
			Save();
		ImGui::SameLine();
		if (ImGui::Button("Add Node"))
		{
			m_OpenPalette = true;
			m_PalettePosition = ImVec2(0.0f, 0.0f);
		}
		ImGui::SameLine();
		if (ImGui::Button("Fit"))
			m_Canvas.RequestFit();
		ImGui::SameLine();
		ImGui::TextDisabled("Right-click or Space adds a node. Delete removes the selection.");
		if (!SaveError.empty())
			ImGuiEx::PanelMessage("Could not save", SaveError.c_str(), true);

		{
			const NodeCanvasCore::ContextScope context(m_Canvas);
			const bool shortcuts = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput &&
				!ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup);
			m_Canvas.Begin("TerrainRecipe", shortcuts);

			for (RecipeNode& node : m_Recipe->Nodes)
			{
				if (m_Placed.insert(node.ID).second)
					ed::SetNodePosition(node.ID, ImVec2(node.Position.x, node.Position.y));
				DrawNode(node);
			}
			for (const RecipeLink& link : m_Recipe->Links)
				ed::Link(link.ID, OutputPin(link.From), InputPin(link.To, link.ToPin), ImGui::ColorConvertU32ToFloat4(Colors::Theme::textBrighter), 2.0f);

			if (ed::BeginCreate())
			{
				ed::PinId start, end;
				if (ed::QueryNewLink(&start, &end))
				{
					uintptr_t from = start.Get(), to = end.Get();
					if (IndexOf(from) != 1)
						std::swap(from, to);
					if (IndexOf(from) == 1 && IndexOf(to) > 1 && m_Recipe->CanConnect(NodeOf(from), NodeOf(to), IndexOf(to) - 2))
					{
						if (ed::AcceptNewItem())
							m_Recipe->Connect(NodeOf(from), NodeOf(to), IndexOf(to) - 2);
					}
					else
						ed::RejectNewItem(ImVec4(1.0f, 0.35f, 0.3f, 1.0f), 2.0f);
				}
				ed::EndCreate();
			}
			if (ed::BeginDelete())
			{
				ed::LinkId link;
				while (ed::QueryDeletedLink(&link))
					if (ed::AcceptDeletedItem())
						m_Recipe->RemoveLink(static_cast<uint32_t>(link.Get()));
				ed::NodeId id;
				while (ed::QueryDeletedNode(&id))
				{
					const RecipeNode* node = m_Recipe->FindNode(static_cast<uint32_t>(id.Get()));
					if (node && node->Type == "Output")
					{
						ed::RejectDeletedItem();
						continue;
					}
					if (ed::AcceptDeletedItem())
					{
						m_Placed.erase(static_cast<uint32_t>(id.Get()));
						m_Recipe->RemoveNode(static_cast<uint32_t>(id.Get()));
					}
				}
				ed::EndDelete();
			}
			if (!m_Recipe->Nodes.empty())
				m_Canvas.FitIfRequested();

			ed::Suspend();
			if (ed::ShowBackgroundContextMenu() ||
				(shortcuts && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && ImGui::IsKeyPressed(ImGuiKey_Space, false)))
			{
				m_OpenPalette = true;
				m_PalettePosition = ed::ScreenToCanvas(ImGui::GetMousePos());
			}
			DrawPalette();
			ed::Resume();
			ed::End();

			for (RecipeNode& node : m_Recipe->Nodes)
			{
				const ImVec2 position = ed::GetNodePosition(node.ID);
				if (m_Placed.contains(node.ID) && position.x != FLT_MAX && (std::abs(position.x - node.Position.x) > 0.01f || std::abs(position.y - node.Position.y) > 0.01f))
					node.Position = { position.x, position.y };
			}
		}

		std::string now = m_Recipe->ToYAML();
		if (now != m_Current)
		{
			m_Current = std::move(now);
		}
		// One undo step per finished edit, not per frame of a drag.
		if (m_Current != m_Baseline && !ImGui::IsAnyItemActive() && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
		{
			const std::string before = std::exchange(m_Baseline, m_Current);
			PushUndo([this, before] { Restore(before); }, [this, after = m_Current] { Restore(after); });
		}
		return 0;
	}
}
