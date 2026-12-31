// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "TerrainRecipe.h"

#include "Lux/Serialization/Yaml.h"
#include "WorldMap.h"

#include <stb_image.h>

#include "FastNoise.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>

namespace Lux {

	std::span<const RecipeNodeInfo> TerrainRecipe::GetNodeLibrary()
	{
		static const std::vector<RecipeNodeInfo> s_Library = {
			{ "Output", "Output", "The height the world gets.", { { "Height" } }, false, 0.0f, false },
			{ "Height", "Input", "The generator's own height, in metres.", {} },
			{ "X", "Input", "Metres east of the middle.", {} },
			{ "Z", "Input", "Metres south of the middle.", {} },
			{ "Number", "Input", "A fixed number.", {}, true, 100.0f },
			{ "Perlin", "Noise", "Rolling noise, -1 to 1. The value is the size of its features in metres.", {}, true, 800.0f },
			{ "Ridged", "Noise", "Sharp crests, -1 to 1.", {}, true, 1500.0f },
			{ "Billow", "Noise", "Rounded bumps, -1 to 1.", {}, true, 500.0f },
			{ "Cells", "Noise", "Voronoi cells, one value from -1 to 1 in each.", {}, true, 400.0f },
			{ "Cracks", "Noise", "Distance between Voronoi cell edges: networks of cracks and ridges.", {}, true, 400.0f },
			{ "White", "Noise", "A new value from -1 to 1 at every point.", {}, true, 8.0f },
			{ "Add", "Math", "A + B.", { { "A" }, { "B" } } },
			{ "Subtract", "Math", "A - B.", { { "A" }, { "B" } } },
			{ "Multiply", "Math", "A x B.", { { "A" }, { "B", 1.0f } } },
			{ "Divide", "Math", "A / B; 0 when B is 0.", { { "A" }, { "B", 1.0f } } },
			{ "Minimum", "Math", "The smaller of A and B.", { { "A" }, { "B" } } },
			{ "Maximum", "Math", "The larger of A and B.", { { "A" }, { "B" } } },
			{ "Power", "Math", "A to the power B; the sign of A is kept.", { { "A" }, { "B", 2.0f } } },
			{ "Mix", "Math", "From A to B as T goes from 0 to 1.", { { "A" }, { "B" }, { "T", 0.5f } } },
			{ "Clamp", "Math", "Keeps A between Low and High.", { { "A" }, { "Low" }, { "High", 1000.0f } } },
			{ "Smooth Step", "Math", "0 below Low, 1 above High, smooth between.", { { "A" }, { "Low" }, { "High", 1.0f } } },
			{ "Terrace", "Math", "Steps of the given height, like layered rock.", { { "A" }, { "Step", 40.0f } } },
		};
		return s_Library;
	}

	const RecipeNodeInfo* TerrainRecipe::FindNodeInfo(std::string_view type)
	{
		for (const RecipeNodeInfo& info : GetNodeLibrary())
		{
			if (info.Type == type)
				return &info;
		}
		return nullptr;
	}

	const RecipeNode* TerrainRecipe::FindNode(uint32_t id) const
	{
		const auto it = std::find_if(Nodes.begin(), Nodes.end(), [id](const RecipeNode& node) { return node.ID == id; });
		return it == Nodes.end() ? nullptr : &*it;
	}

	const RecipeLink* TerrainRecipe::FindLinkInto(uint32_t node, uint32_t pin) const
	{
		const auto it = std::find_if(Links.begin(), Links.end(), [&](const RecipeLink& link) { return link.To == node && link.ToPin == pin; });
		return it == Links.end() ? nullptr : &*it;
	}

	RecipeNode* TerrainRecipe::AddNode(std::string_view type, glm::vec2 position)
	{
		const RecipeNodeInfo* info = FindNodeInfo(type);
		if (!info || Nodes.size() >= MaxNodes)
			return nullptr;
		RecipeNode& node = Nodes.emplace_back();
		node.ID = NextID++;
		node.Type = type;
		node.Position = position;
		node.Value = info->Value;
		for (const RecipeNodeInfo::Pin& pin : info->Inputs)
			node.Inputs.push_back(pin.Default);
		return &node;
	}

	void TerrainRecipe::RemoveNode(uint32_t id)
	{
		std::erase_if(Nodes, [id](const RecipeNode& node) { return node.ID == id; });
		std::erase_if(Links, [id](const RecipeLink& link) { return link.From == id || link.To == id; });
	}

	void TerrainRecipe::RemoveLink(uint32_t id)
	{
		std::erase_if(Links, [id](const RecipeLink& link) { return link.ID == id; });
	}

	bool TerrainRecipe::CanConnect(uint32_t from, uint32_t to, uint32_t toPin) const
	{
		const RecipeNode* source = FindNode(from);
		const RecipeNode* target = FindNode(to);
		const RecipeNodeInfo* sourceInfo = source ? FindNodeInfo(source->Type) : nullptr;
		const RecipeNodeInfo* targetInfo = target ? FindNodeInfo(target->Type) : nullptr;
		if (!sourceInfo || !targetInfo || !sourceInfo->HasOutput || toPin >= targetInfo->Inputs.size() || from == to)
			return false;
		// No loop: `to` must not already feed `from`.
		std::vector<uint32_t> open{ from };
		for (size_t i = 0; i < open.size() && i < 4096; i++)
		{
			if (open[i] == to)
				return false;
			for (const RecipeLink& link : Links)
			{
				if (link.To == open[i] && std::find(open.begin(), open.end(), link.From) == open.end())
					open.push_back(link.From);
			}
		}
		return true;
	}

	bool TerrainRecipe::Connect(uint32_t from, uint32_t to, uint32_t toPin)
	{
		if (!CanConnect(from, to, toPin))
			return false;
		std::erase_if(Links, [&](const RecipeLink& link) { return link.To == to && link.ToPin == toPin; });
		Links.push_back({ NextID++, from, to, toPin });
		return true;
	}

	void TerrainRecipe::MakeDefault()
	{
		Nodes.clear();
		Links.clear();
		NextID = 1;
		const uint32_t height = AddNode("Height", { 0.0f, 0.0f })->ID;
		const uint32_t output = AddNode("Output", { 260.0f, 0.0f })->ID;
		Connect(height, output, 0);
	}

	std::function<float(float, float, float)> TerrainRecipe::Compile(uint32_t seed) const
	{
		struct Step
		{
			uint32_t Op; // index in the library
			float Value;
			int32_t From[3]{ -1, -1, -1 }; // earlier step feeding each pin, -1 for its own number
			float Inputs[3]{};
			FastNoise Noise{};
		};
		auto program = std::make_shared<std::vector<Step>>();
		std::unordered_map<uint32_t, int32_t> placed;
		const auto library = GetNodeLibrary();

		// Sources first, starting from the output. Loops cannot be made, and a damaged file stops at the depth limit.
		std::function<int32_t(uint32_t, uint32_t)> add = [&](uint32_t id, uint32_t depth) -> int32_t
		{
			if (const auto it = placed.find(id); it != placed.end())
				return it->second;
			const RecipeNode* node = FindNode(id);
			const RecipeNodeInfo* info = node ? FindNodeInfo(node->Type) : nullptr;
			if (!info || depth > MaxNodes || program->size() >= MaxNodes)
				return -1;
			Step step{ (uint32_t)(info - library.data()), node->Value };
			for (uint32_t pin = 0; pin < info->Inputs.size() && pin < 3; pin++)
			{
				step.Inputs[pin] = pin < node->Inputs.size() ? node->Inputs[pin] : info->Inputs[pin].Default;
				if (const RecipeLink* link = FindLinkInto(id, pin))
					step.From[pin] = add(link->From, depth + 1);
			}
			if (info->Category == "Noise")
			{
				step.Noise = FastNoise((int)(seed * 0x9E3779B9u + id * 0x85EBCA6Bu));
				step.Noise.SetFrequency(1.0f / std::max(node->Value, 1.0f));
				step.Noise.SetFractalOctaves(5);
				if (node->Type == "Ridged")
					step.Noise.SetFractalType(FastNoise::RigidMulti);
				else if (node->Type == "Billow")
					step.Noise.SetFractalType(FastNoise::Billow);
				step.Noise.SetNoiseType(node->Type == "Cells" || node->Type == "Cracks" ? FastNoise::Cellular
					: node->Type == "White" ? FastNoise::WhiteNoise : FastNoise::PerlinFractal);
				if (node->Type == "Cracks")
					step.Noise.SetCellularReturnType(FastNoise::Distance2Sub);
			}
			program->push_back(step);
			return placed[id] = (int32_t)program->size() - 1;
		};

		for (const RecipeNode& node : Nodes)
		{
			if (node.Type == "Output" && FindLinkInto(node.ID, 0))
			{
				add(node.ID, 0);
				break;
			}
		}
		if (program->empty())
			return {};

		return [program](float x, float z, float height) -> float
		{
			std::array<float, MaxNodes> values{};
			const auto library = GetNodeLibrary();
			for (size_t i = 0; i < program->size(); i++)
			{
				const Step& step = (*program)[i];
				const auto in = [&](int pin) { return step.From[pin] >= 0 ? values[step.From[pin]] : step.Inputs[pin]; };
				const std::string_view type = library[step.Op].Type;
				float& out = values[i];
				if (type == "Height") out = height;
				else if (type == "X") out = x;
				else if (type == "Z") out = z;
				else if (type == "Number") out = step.Value;
				else if (library[step.Op].Category == "Noise") out = step.Noise.GetNoise(x, z);
				else if (type == "Add") out = in(0) + in(1);
				else if (type == "Subtract") out = in(0) - in(1);
				else if (type == "Multiply") out = in(0) * in(1);
				else if (type == "Divide") out = in(1) != 0.0f ? in(0) / in(1) : 0.0f;
				else if (type == "Minimum") out = std::min(in(0), in(1));
				else if (type == "Maximum") out = std::max(in(0), in(1));
				else if (type == "Power") out = std::copysign(std::pow(std::abs(in(0)), in(1)), in(0));
				else if (type == "Mix") out = in(0) + (in(1) - in(0)) * in(2);
				else if (type == "Clamp") out = std::clamp(in(0), in(1), std::max(in(1), in(2)));
				else if (type == "Smooth Step")
				{
					const float t = std::clamp((in(0) - in(1)) / std::max(in(2) - in(1), 1.0e-4f), 0.0f, 1.0f);
					out = t * t * (3.0f - 2.0f * t);
				}
				else if (type == "Terrace")
				{
					const float size = std::max(in(1), 0.1f), level = std::floor(in(0) / size), t = in(0) / size - level;
					out = (level + t * t * t * t) * size; // a flat shelf, then a short cliff
				}
				else out = in(0); // Output
				if (!std::isfinite(out))
					out = 0.0f;
			}
			// What the world can hold.
			const float result = values[program->size() - 1];
			return std::clamp(result, -500.0f, 4400.0f);
		};
	}

	std::string TerrainRecipe::ToYAML() const
	{
		Yaml::Writer out;
		out << Yaml::BeginMap << Yaml::Key << "TerrainRecipe" << Yaml::Value << Yaml::BeginMap;
		out << Yaml::Key << "NextID" << Yaml::Value << NextID;
		out << Yaml::Key << "Nodes" << Yaml::Value << Yaml::BeginSeq;
		for (const RecipeNode& node : Nodes)
		{
			out << Yaml::BeginMap;
			out << Yaml::Key << "ID" << Yaml::Value << node.ID;
			out << Yaml::Key << "Type" << Yaml::Value << node.Type;
			out << Yaml::Key << "Position" << Yaml::Value << node.Position;
			out << Yaml::Key << "Value" << Yaml::Value << node.Value;
			out << Yaml::Key << "Inputs" << Yaml::Value << node.Inputs;
			out << Yaml::EndMap;
		}
		out << Yaml::EndSeq;
		out << Yaml::Key << "Links" << Yaml::Value << Yaml::BeginSeq;
		for (const RecipeLink& link : Links)
			out << Yaml::Flow << Yaml::BeginSeq << link.ID << link.From << link.To << link.ToPin << Yaml::EndSeq;
		out << Yaml::EndSeq;
		out << Yaml::EndMap << Yaml::EndMap;
		return out.c_str();
	}

	bool TerrainRecipe::FromYAML(const std::string& text)
	{
		try
		{
			const Yaml::Node root = Yaml::Load(text)["TerrainRecipe"];
			if (!root || !root.IsMap())
				return false;
			Nodes.clear();
			Links.clear();
			uint32_t highest = 0;
			for (const Yaml::Node item : root["Nodes"])
			{
				const std::string type = item["Type"].as<std::string>("");
				if (!FindNodeInfo(type) || Nodes.size() >= MaxNodes)
					continue;
				RecipeNode& node = Nodes.emplace_back();
				node.ID = item["ID"].as<uint32_t>(0u);
				node.Type = type;
				node.Position = item["Position"].as<glm::vec2>(glm::vec2(0.0f));
				node.Value = item["Value"].as<float>(0.0f);
				for (const Yaml::Node value : item["Inputs"])
					node.Inputs.push_back(value.as<float>(0.0f));
				highest = std::max(highest, node.ID);
			}
			for (const Yaml::Node item : root["Links"])
			{
				if (item.size() != 4)
					continue;
				const RecipeLink link{ item[0].as<uint32_t>(0u), item[1].as<uint32_t>(0u), item[2].as<uint32_t>(0u), item[3].as<uint32_t>(0u) };
				if (CanConnect(link.From, link.To, link.ToPin))
					Links.push_back(link);
				highest = std::max(highest, link.ID);
			}
			NextID = std::max(root["NextID"].as<uint32_t>(1u), highest + 1);
			return true;
		}
		catch (const std::exception& e)
		{
			LUX_CORE_ERROR("Terrain recipe is not valid YAML: {}", e.what());
			return false;
		}
	}

	std::function<float(float, float, float)> CompileWorldShape(uint32_t seed, const TerrainRecipe* recipe, const WorldTuning& tuning,
		const std::filesystem::path& assets)
	{
		auto nodes = recipe ? recipe->Compile(seed) : nullptr;
		if (tuning.HeightMap.empty())
			return nodes;
		int width = 0, height = 0, channels = 0;
		stbi_us* pixels = stbi_load_16((assets / tuning.HeightMap).string().c_str(), &width, &height, &channels, 1);
		if (!pixels || width < 2 || height < 2)
		{
			stbi_image_free(pixels);
			LUX_CORE_WARN_TAG("Terrain", "Cannot read the height map '{}'", tuning.HeightMap);
			return nodes;
		}
		auto picture = std::make_shared<std::vector<uint16_t>>(pixels, pixels + (size_t)width * height);
		stbi_image_free(pixels);
		// The picture covers the whole 10 km world.
		return [picture, width, height, top = tuning.HeightMapTop, nodes](float x, float z, float)
		{
			const float u = std::clamp((x / 10000.0f + 0.5f) * float(width - 1), 0.0f, float(width) - 1.001f);
			const float v = std::clamp((z / 10000.0f + 0.5f) * float(height - 1), 0.0f, float(height) - 1.001f);
			const size_t i = (size_t)v * width + (size_t)u;
			const float a = u - std::floor(u), b = v - std::floor(v);
			const float grey = glm::mix(glm::mix((float)(*picture)[i], (float)(*picture)[i + 1], a), glm::mix((float)(*picture)[i + width], (float)(*picture)[i + width + 1], a), b);
			const float ground = grey / 65535.0f * top;
			return nodes ? nodes(x, z, ground) : ground;
		};
	}

}
