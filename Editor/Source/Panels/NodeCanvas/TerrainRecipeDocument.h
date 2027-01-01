// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "GraphDocument.h"
#include "NodeCanvasCore.h"

#include "Lux/Terrain/TerrainRecipe.h"

#include <imgui/imgui.h>

#include <unordered_set>

namespace Lux
{
	// A terrain recipe (.ltrecipe) in the Node Canvas. Generate a world from the terrain inspector to see it.
	// Main thread (ImGui).
	class TerrainRecipeDocument final : public GraphDocument
	{
	public:
		static OpenFn MakeFactory();
		TerrainRecipeDocument(const Ref<TerrainRecipe>& recipe, const std::filesystem::path& path);

		bool IsDirty() const override { return m_Current != m_Saved; }
		bool Save() override;
		void Discard() override;
		AssetHandle Draw() override;
		void SaveView(Yaml::Writer& out, bool navigation) const override;
		void LoadView(const Yaml::Node& state, bool navigation) override;

	private:
		void Restore(const std::string& snapshot);
		void DrawNode(RecipeNode& node);
		void DrawPalette();

		Ref<TerrainRecipe> m_Recipe;
		NodeCanvasCore m_Canvas;
		std::unordered_set<uint32_t> m_Placed;
		std::string m_Saved;
		std::string m_Current;
		std::string m_Baseline; // before the edit in progress
		bool m_OpenPalette = false;
		ImVec2 m_PalettePosition{ 0.0f, 0.0f };
	};
}
