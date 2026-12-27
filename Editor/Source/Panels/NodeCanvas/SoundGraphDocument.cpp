// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "Lux/Debug/Profiler.h"
#include "SoundGraphDocument.h"

#include "Lux/Asset/AssetImporter.h"
#include "Lux/Asset/AssetManager.h"
#include "Lux/Audio/AudioEngine.h"
#include "Lux/Editor/FontAwesome.h"
#include "Lux/ImGui/Colors.h"
#include "Lux/ImGui/ImGuiEx.h"
#include "Lux/ImGui/PanelControls.h"
#include "Lux/Project/Project.h"
#include "Lux/Serialization/Yaml.h"

#include <imgui-node-editor/imgui_node_editor.h>

namespace ed = ax::NodeEditor;

namespace Lux
{
	namespace
	{
		constexpr const char* s_TypeNames[] = { "Clip", "Random", "Sequence", "Layer", "Switch" };

		// Canvas ids must be non-zero and distinct between nodes, pins and links.
		uintptr_t NodeID(uint32_t node) { return (static_cast<uintptr_t>(node) + 1) << 2; }
		uintptr_t InputPin(uint32_t node) { return NodeID(node) | 1u; }
		uintptr_t OutputPin(uint32_t node) { return NodeID(node) | 2u; }
		uintptr_t LinkID(uint32_t child) { return NodeID(child) | 3u; }
		uint32_t NodeOf(uintptr_t id) { return static_cast<uint32_t>(id >> 2) - 1; }

		std::string ClipName(AssetHandle clip)
		{
			if (!clip)
				return "(no clip)";
			const auto manager = Project::GetEditorAssetManager();
			return manager ? Utils::PathToUTF8(manager->GetMetadata(clip).FilePath.filename()) : std::string("(clip)");
		}

		bool Contains(const Sound& sound, uint32_t root, uint32_t node, uint32_t depth = 0)
		{
			if (root == node)
				return true;
			if (depth >= Sound::MaxDepth || root >= sound.Nodes.size())
				return false;
			return std::ranges::any_of(sound.Nodes[root].Children, [&](uint32_t child) { return Contains(sound, child, node, depth + 1); });
		}
	}

	GraphDocument::OpenFn SoundGraphDocument::MakeFactory()
	{
		return [](AssetHandle handle, const std::filesystem::path& path) -> Scope<GraphDocument>
		{
			const auto sound = AssetManager::GetAsset<Sound>(handle);
			if (!sound)
				return {};
			return CreateScope<SoundGraphDocument>(sound, path);
		};
	}

	SoundGraphDocument::SoundGraphDocument(const Ref<Sound>& sound, const std::filesystem::path& path)
		: GraphDocument(sound.As<Asset>()), m_Sound(sound), m_Saved(sound->Nodes), m_Baseline(sound->Nodes)
	{
		RefreshLabel(path);
	}

	bool SoundGraphDocument::Save()
	{
		std::string error;
		if (!m_Sound->Validate(&error))
		{
			SaveError = error;
			return false;
		}
		if (m_Sound->ToYAML().size() > Sound::MaxFileBytes || !AssetImporter::TrySerialize(m_Sound.As<Asset>()))
		{
			SaveError = "Could not write the Sound. Check its size (64 KiB at most) and that its folder is writable.";
			return false;
		}
		AudioEngine::ApplySoundEdit(*m_Sound); // playing instances hear the saved Sound
		m_Saved = m_Sound->Nodes;
		SaveError.clear();
		return true;
	}

	void SoundGraphDocument::Restore(const std::vector<SoundNode>& nodes)
	{
		m_Sound->Nodes = m_Baseline = nodes;
		m_Selected = 0;
	}

	void SoundGraphDocument::Discard()
	{
		Restore(m_Saved);
		SaveError.clear();
	}

	void SoundGraphDocument::SaveView(Yaml::Writer& out, bool navigation) const
	{
		if (navigation)
			out << Yaml::Key << "SoundGraphView" << Yaml::Value << m_Canvas.GetView();
	}

	void SoundGraphDocument::LoadView(const Yaml::Node& state, bool navigation)
	{
		if (navigation && state["SoundGraphView"])
			m_Canvas.RestoreView(state["SoundGraphView"].as<std::string>(""));
	}

	// Root left, children in their play order from top to bottom, a parent level with the middle of its children.
	void SoundGraphDocument::Layout()
	{
		const float column = ImGui::GetFontSize() * 16.0f, row = ImGui::GetFontSize() * 9.0f;
		float next = 0.0f;
		const std::function<float(uint32_t, uint32_t)> place = [&](uint32_t index, uint32_t depth) -> float
		{
			if (index >= m_Sound->Nodes.size() || depth >= Sound::MaxDepth)
				return next;
			const auto& children = m_Sound->Nodes[index].Children;
			float y = next;
			if (children.empty())
				next += row;
			else
			{
				const float first = place(children.front(), depth + 1);
				float last = first;
				for (size_t i = 1; i < children.size(); ++i)
					last = place(children[i], depth + 1);
				y = (first + last) * 0.5f;
			}
			ed::SetNodePosition(NodeID(index), ImVec2(column * depth, y));
			return y;
		};
		place(0, 0);
	}

	void SoundGraphDocument::DrawNode(uint32_t index, int parent)
	{
		SoundNode& node = m_Sound->Nodes[index];
		const float width = ImGui::GetFontSize() * 7.0f;

		ed::BeginNode(NodeID(index));
		ImGui::PushID(static_cast<int>(index));
		ImGui::PushItemWidth(width);
		if (parent >= 0)
		{
			ed::BeginPin(InputPin(index), ed::PinKind::Input);
			ImGui::TextUnformatted(LUX_ICON_CIRCLE);
			ed::EndPin();
			ImGui::SameLine();
		}
		ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(Colors::Theme::textBrighter), "%s",
			node.Name.empty() ? s_TypeNames[static_cast<int>(node.Type)] : node.Name.c_str());
		if (node.Type == SoundNodeType::Clip)
		{
			// Clips are dropped from the Content Browser; the Sound Editor has the waveform and loop region.
			ImGui::Button(ClipName(node.Clip).c_str(), ImVec2(width * 1.5f, 0.0f));
			if (ImGui::BeginDragDropTarget())
			{
				if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("asset_payload"))
				{
					const AssetHandle handle = *static_cast<const AssetHandle*>(payload->Data);
					if (AssetManager::GetAssetType(handle) == AssetType::Audio)
					{
						node.Clip = handle;
						m_Edited = true;
					}
				}
				ImGui::EndDragDropTarget();
			}
			m_Edited |= ImGui::Checkbox("Loop", &node.Loop);
		}
		m_Edited |= ImGui::DragFloat("Volume", &node.Volume, 0.01f, 0.0f, 4.0f);
		m_Edited |= ImGui::DragFloat("Pitch", &node.Pitch, 0.01f, 0.01f, 4.0f);
		if (parent >= 0 && m_Sound->Nodes[parent].Type == SoundNodeType::Random)
			m_Edited |= ImGui::DragFloat("Weight", &node.Weight, 0.05f, 0.0f, 100.0f);
		if (node.Type != SoundNodeType::Clip)
		{
			ed::BeginPin(OutputPin(index), ed::PinKind::Output);
			ImGui::Text("Children %s", LUX_ICON_CIRCLE);
			ed::EndPin();
		}
		ImGui::PopItemWidth();
		ImGui::PopID();
		ed::EndNode();
	}

	AssetHandle SoundGraphDocument::Draw()
	{
		LUX_PROFILE_SCOPE_NOSTACK("SoundGraphDocument::Draw");
		auto& nodes = m_Sound->Nodes;
		if (nodes.empty())
		{
			ImGuiEx::PanelMessage("Sound has no root", "Revert it in the Sound Editor.", true);
			return 0;
		}
		if (m_Selected >= nodes.size())
			m_Selected = 0;
		const std::vector<int> parents = m_Sound->GetParents();
		const int parent = parents[m_Selected];

		if (ImGui::Button("Save"))
			Save();
		ImGui::SameLine();
		// A new node goes under the selection, or beside it when a clip is selected.
		const int addTo = nodes[m_Selected].Type == SoundNodeType::Clip ? parent : static_cast<int>(m_Selected);
		if (ImGui::Button("Add Node"))
			ImGui::OpenPopup("##sound_graph_add");
		if (ImGui::BeginPopup("##sound_graph_add"))
		{
			for (int type = 0; type < static_cast<int>(std::size(s_TypeNames)); ++type)
				if (ImGui::MenuItem(s_TypeNames[type], nullptr, false, addTo >= 0 && nodes.size() < Sound::MaxNodes))
				{
					m_Selected = m_Sound->AddNode(static_cast<uint32_t>(addTo), static_cast<SoundNodeType>(type));
					m_Edited = true;
				}
			ImGui::Separator();
			for (int type = 1; type < static_cast<int>(std::size(s_TypeNames)); ++type)
				if (ImGui::MenuItem(std::format("Wrap selection in {}", s_TypeNames[type]).c_str()))
				{
					m_Selected = m_Sound->WrapNode(m_Selected, static_cast<SoundNodeType>(type));
					m_Edited = true;
				}
			ImGui::EndPopup();
		}
		// Children play in order (Sequence, Switch), so the order is edited here.
		for (const int step : { -1, 1 })
		{
			ImGui::SameLine();
			const bool clicked = ImGui::Button(step < 0 ? "Up" : "Down");
			const int current = m_Sound->GetParents()[m_Selected < nodes.size() ? m_Selected : 0];
			if (!clicked || current < 0)
				continue;
			auto& siblings = nodes[current].Children;
			const auto at = std::ranges::find(siblings, m_Selected) - siblings.begin();
			if (at + step >= 0 && at + step < static_cast<ptrdiff_t>(siblings.size()))
			{
				std::swap(siblings[at], siblings[at + step]);
				m_Edited = true;
			}
		}
		ImGui::SameLine();
		if (ImGui::Button("Fit"))
			m_Canvas.RequestFit();
		ImGui::SameLine();
		ImGui::TextDisabled("Drag from Children to a node to move it there. Delete removes a node and its children.");
		if (!SaveError.empty())
			ImGuiEx::PanelMessage("Could not save", SaveError.c_str(), true);

		{
			const NodeCanvasCore::ContextScope context(m_Canvas);
			const bool shortcuts = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput &&
				!ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup);
			m_Canvas.Begin("SoundGraph", shortcuts);

			std::vector<std::vector<uint32_t>> shape;
			shape.reserve(nodes.size());
			for (const SoundNode& node : nodes)
				shape.push_back(node.Children);
			if (shape != m_LaidOut)
			{
				Layout();
				m_LaidOut = std::move(shape);
			}
			const std::vector<int> owners = m_Sound->GetParents();
			for (uint32_t index = 0; index < nodes.size(); ++index)
				DrawNode(index, owners[index]);
			for (uint32_t index = 1; index < nodes.size(); ++index)
				if (owners[index] >= 0)
					ed::Link(LinkID(index), OutputPin(owners[index]), InputPin(index), ImGui::ColorConvertU32ToFloat4(Colors::Theme::textBrighter), 2.0f);

			// Every node but the root has one parent, so connecting moves the node under the new one.
			if (ed::BeginCreate())
			{
				ed::PinId start, end;
				if (ed::QueryNewLink(&start, &end))
				{
					uintptr_t from = start.Get(), to = end.Get();
					if ((from & 3u) != 2u)
						std::swap(from, to);
					const uint32_t target = NodeOf(from), child = NodeOf(to);
					if ((from & 3u) == 2u && (to & 3u) == 1u && target < nodes.size() && child < nodes.size()
						&& owners[child] >= 0 && !Contains(*m_Sound, child, target))
					{
						if (ed::AcceptNewItem())
						{
							std::erase(nodes[owners[child]].Children, child);
							nodes[target].Children.push_back(child);
							m_Edited = true;
						}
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
					ed::RejectDeletedItem(); // a node without a parent would be lost
				ed::NodeId id;
				std::vector<uint32_t> removed;
				while (ed::QueryDeletedNode(&id))
				{
					if (NodeOf(id.Get()) == 0)
						ed::RejectDeletedItem();
					else if (ed::AcceptDeletedItem())
						removed.push_back(NodeOf(id.Get()));
				}
				ed::EndDelete();
				// One per frame: removing renumbers the rest.
				if (!removed.empty())
				{
					m_Sound->RemoveNode(removed.front());
					m_Selected = 0;
					m_Edited = true;
				}
			}
			ed::NodeId selected;
			if (ed::GetSelectedNodes(&selected, 1) == 1 && NodeOf(selected.Get()) < nodes.size())
				m_Selected = NodeOf(selected.Get());
			m_Canvas.FitIfRequested();
			ed::End();
		}

		// One undo step per finished edit, not per frame of a drag.
		if (m_Edited && !ImGui::IsAnyItemActive() && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
		{
			m_Edited = false;
			if (m_Sound->Nodes != m_Baseline)
			{
				const std::vector<SoundNode> before = std::exchange(m_Baseline, m_Sound->Nodes);
				PushUndo([this, before] { Restore(before); }, [this, after = m_Baseline] { Restore(after); });
			}
		}
		return 0;
	}
}
