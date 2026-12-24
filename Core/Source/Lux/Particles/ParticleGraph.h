// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Asset/Asset.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// A particle graph (.lpgraph): math and noise nodes that drive how particles are born, move and look. It compiles to
// short register programs that the CPU and the particle shaders (Include/GLSL/ParticleGraph.glslh) both interpret, so
// no shader is compiled for a graph: it works the same in Play, in an exported game and in the headless checks.
namespace Lux::Particles
{
	// Edit the switch in ParticleGraph.glslh together with Run() in ParticleGraph.cpp.
	enum class GraphOp : uint8_t
	{
		Constant = 0, Age, LifeFraction, Lifetime, Position, Velocity, Random, Time,
		Add, Subtract, Multiply, Divide, Min, Max, Power,
		Sine, Cosine, Absolute, Fraction, OneMinus, Length, Normalize,
		Dot, Cross, Lerp, Clamp, Smoothstep, Combine, X, Y, Z, Noise
	};

	struct GraphInstruction
	{
		GraphOp Op = GraphOp::Constant;
		uint8_t A = 0, B = 0, C = 0; // source registers
		glm::vec4 Value{ 0.0f };     // Constant: the value; Random: x is the channel
	};

	// Instruction i writes register i. Outputs name a register, -1 when nothing is connected.
	struct GraphProgram
	{
		static constexpr uint32_t MaxInstructions = 32;
		std::vector<GraphInstruction> Code;
		int32_t Outputs[4]{ -1, -1, -1, -1 };
	};

	// The pins of the Output node, in order.
	enum class GraphOutput : uint32_t { SpawnRate = 0, SpawnPosition, SpawnVelocity, SpawnLifetime, SpawnSize, Acceleration, Size, Color, Count };

	struct CompiledGraph
	{
		GraphProgram Rate;   // outputs: 0 rate
		GraphProgram Spawn;  // 0 position, 1 velocity, 2 lifetime, 3 size
		GraphProgram Motion; // 0 acceleration
		GraphProgram Look;   // 0 size, 1 color
	};

	struct GraphContext
	{
		float Age = 0.0f;
		float Lifetime = 1.0f;
		glm::vec3 Position{ 0.0f };
		glm::vec3 Velocity{ 0.0f };
		uint32_t Seed = 0;
		float Time = 0.0f; // seconds the emitter has run
	};

	using GraphRegisters = glm::vec4[GraphProgram::MaxInstructions];

	// Runs the program; read registers[program.Outputs[i]] for an output that is not -1.
	void Run(const GraphProgram& program, const GraphContext& context, GraphRegisters& registers);

	// The value of output `index`, or `otherwise` when nothing is connected to it.
	glm::vec4 Output(const GraphProgram& program, const GraphRegisters& registers, uint32_t index, const glm::vec4& otherwise);

	struct GraphPinInfo
	{
		std::string_view Name;
		glm::vec4 Default{ 0.0f };
		int32_t DefaultOp = -1; // a GraphOp an unconnected pin reads instead of its value (Noise reads the position)
	};

	struct GraphNodeInfo
	{
		std::string_view Type;
		std::string_view Name;
		std::string_view Category;
		GraphOp Op = GraphOp::Constant;
		std::vector<GraphPinInfo> Inputs;
		bool HasOutput = true;
		std::string_view Help;
	};

	struct GraphNode
	{
		uint32_t ID = 0;
		std::string Type;
		glm::vec2 Position{ 0.0f };
		std::vector<glm::vec4> InputValues; // what a pin uses while nothing is connected to it
		glm::vec4 Value{ 0.0f };            // Number, Vector, Color; Random: x is the channel
	};

	struct GraphLink
	{
		uint32_t ID = 0;
		uint32_t From = 0; // node, whose only output it is
		uint32_t To = 0;
		uint32_t ToPin = 0;
	};

	class Graph : public Asset
	{
	public:
		std::vector<GraphNode> Nodes;
		std::vector<GraphLink> Links;
		uint32_t NextID = 1;

		static AssetType GetStaticType() { return AssetType::ParticleGraph; }
		AssetType GetAssetType() const override { return GetStaticType(); }

		static std::span<const GraphNodeInfo> GetNodeLibrary();
		static const GraphNodeInfo* FindNodeInfo(std::string_view type);

		GraphNode* FindNode(uint32_t id);
		const GraphNode* FindNode(uint32_t id) const;
		const GraphLink* FindLinkInto(uint32_t node, uint32_t pin) const;
		GraphNode* AddNode(std::string_view type, glm::vec2 position);
		void RemoveNode(uint32_t id);
		void RemoveLink(uint32_t id);
		// False, changing nothing, for pins that do not exist or a link that would make a loop.
		bool CanConnect(uint32_t from, uint32_t to, uint32_t toPin) const;
		bool Connect(uint32_t from, uint32_t to, uint32_t toPin);

		// The programs of the current nodes. Call after editing; particles pick them up at their next step.
		// False when a part needs more than GraphProgram::MaxInstructions; that part is then left out.
		bool Compile(std::string* error = nullptr);
		const std::shared_ptr<const CompiledGraph>& GetCompiled() const { return m_Compiled; }

		std::string ToYAML() const;
		bool FromYAML(const std::string& text); // compiles

		// A new graph: an Output node with nothing connected, which changes nothing.
		void MakeDefault();

	private:
		std::shared_ptr<const CompiledGraph> m_Compiled = std::make_shared<CompiledGraph>();
	};
}
