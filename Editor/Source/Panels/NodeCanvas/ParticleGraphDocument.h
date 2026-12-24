// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "GraphDocument.h"
#include "NodeCanvasCore.h"

#include "Lux/Particles/ParticleGraph.h"

#include <imgui/imgui.h>

#include <unordered_set>

namespace Lux
{
	// A particle graph (.lpgraph) in the Node Canvas. Edits go straight into the loaded asset and recompile it, so the
	// particles in the viewport follow while the graph is edited. Main thread (ImGui).
	class ParticleGraphDocument final : public GraphDocument
	{
	public:
		static OpenFn MakeFactory();
		ParticleGraphDocument(const Ref<Particles::Graph>& graph, const std::filesystem::path& path);

		bool IsDirty() const override { return m_Current != m_Saved; }
		bool Save() override;
		void Discard() override;
		AssetHandle Draw() override;
		void SaveView(Yaml::Writer& out, bool navigation) const override;
		void LoadView(const Yaml::Node& state, bool navigation) override;

	private:
		void Restore(const std::string& snapshot);
		void DrawNode(Particles::GraphNode& node);
		void DrawPalette();

		Ref<Particles::Graph> m_Graph;
		NodeCanvasCore m_Canvas;
		std::unordered_set<uint32_t> m_Placed;
		std::string m_Saved;
		std::string m_Current;
		std::string m_Baseline; // before the edit in progress
		std::string m_Error;
		bool m_OpenPalette = false;
		ImVec2 m_PalettePosition{ 0.0f, 0.0f };
	};
}
