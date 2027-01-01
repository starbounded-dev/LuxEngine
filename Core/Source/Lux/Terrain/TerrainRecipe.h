// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

// A terrain recipe (.ltrecipe): noise and math nodes that reshape a generated world's ground. It runs on the
// generator's own heights, before erosion, so what it adds is weathered like the rest.
#pragma once

#include "Lux/Asset/Asset.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Lux {

	struct RecipeNodeInfo
	{
		struct Pin
		{
			std::string_view Name;
			float Default = 0.0f;
		};
		std::string_view Type, Category, Help;
		std::vector<Pin> Inputs;
		bool HasValue = false;  // the node holds a number of its own (Number, a noise's size in metres)
		float Value = 0.0f;     // its value when added
		bool HasOutput = true;
	};

	struct RecipeNode
	{
		uint32_t ID = 0;
		std::string Type;
		glm::vec2 Position{ 0.0f };
		float Value = 0.0f;
		std::vector<float> Inputs; // what a pin reads while nothing is connected to it
	};

	struct RecipeLink
	{
		uint32_t ID = 0, From = 0, To = 0, ToPin = 0;
	};

	class TerrainRecipe : public Asset
	{
	public:
		static constexpr uint32_t MaxNodes = 64;

		std::vector<RecipeNode> Nodes;
		std::vector<RecipeLink> Links;
		uint32_t NextID = 1;

		static AssetType GetStaticType() { return AssetType::TerrainRecipe; }
		AssetType GetAssetType() const override { return GetStaticType(); }

		static std::span<const RecipeNodeInfo> GetNodeLibrary();
		static const RecipeNodeInfo* FindNodeInfo(std::string_view type);

		const RecipeNode* FindNode(uint32_t id) const;
		const RecipeLink* FindLinkInto(uint32_t node, uint32_t pin) const;
		RecipeNode* AddNode(std::string_view type, glm::vec2 position);
		void RemoveNode(uint32_t id);
		void RemoveLink(uint32_t id);
		// False for pins that do not exist or a link that would make a loop.
		bool CanConnect(uint32_t from, uint32_t to, uint32_t toPin) const;
		bool Connect(uint32_t from, uint32_t to, uint32_t toPin);
		// A new recipe: the generator's height straight into the output, which changes nothing.
		void MakeDefault();

		// The new height, in metres, of the ground at a point given in metres from the middle of the world.
		// Returns an empty function when nothing is connected to the output.
		std::function<float(float x, float z, float height)> Compile(uint32_t seed) const;

		std::string ToYAML() const;
		bool FromYAML(const std::string& text);
	};

	// What reshapes a generated world before erosion: the height map of `tuning`, read from under `assets`, then
	// the recipe (which may be null). Empty when there is neither.
	std::function<float(float x, float z, float height)> CompileWorldShape(uint32_t seed, const TerrainRecipe* recipe, const struct WorldTuning& tuning,
		const std::filesystem::path& assets);

}
