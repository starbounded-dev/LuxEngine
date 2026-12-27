// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "Lux/Debug/Profiler.h"
#include "ParticleGraph.h"

#include "Lux/Serialization/Yaml.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace Lux::Particles
{
	namespace
	{
		// The same integer hash as ParticleGraph.glslh, so noise and random match on the CPU and the GPU.
		uint32_t Hash(uint32_t x)
		{
			x = x * 747796405u + 2891336453u;
			x = ((x >> ((x >> 28u) + 4u)) ^ x) * 277803737u;
			return (x >> 22u) ^ x;
		}

		float Unit(uint32_t x) { return static_cast<float>(Hash(x) >> 8u) * (1.0f / 16777216.0f); }

		glm::vec3 Lattice(const glm::ivec3& cell)
		{
			const uint32_t h = Hash(static_cast<uint32_t>(cell.x) ^ Hash(static_cast<uint32_t>(cell.y) ^ Hash(static_cast<uint32_t>(cell.z))));
			return glm::vec3(Unit(h), Unit(h + 1u), Unit(h + 2u)) * 2.0f - 1.0f;
		}

		// Value noise: three independent channels in [-1, 1].
		glm::vec3 NoiseAt(const glm::vec3& p)
		{
			const glm::vec3 floored = glm::floor(p);
			const glm::ivec3 i(floored);
			const glm::vec3 f = p - floored;
			const glm::vec3 u = f * f * (3.0f - 2.0f * f);
			const auto row = [&](int y, int z) { return glm::mix(Lattice(i + glm::ivec3(0, y, z)), Lattice(i + glm::ivec3(1, y, z)), u.x); };
			return glm::mix(glm::mix(row(0, 0), row(1, 0), u.y), glm::mix(row(0, 1), row(1, 1), u.y), u.z);
		}

		float Finite(float v) { return std::isfinite(v) ? v : 0.0f; }
		glm::vec4 Finite(const glm::vec4& v) { return { Finite(v.x), Finite(v.y), Finite(v.z), Finite(v.w) }; }
	}

	void Run(const GraphProgram& program, const GraphContext& c, GraphRegisters& r)
	{
		const size_t count = std::min<size_t>(program.Code.size(), GraphProgram::MaxInstructions);
		for (size_t i = 0; i < count; i++)
		{
			const GraphInstruction& in = program.Code[i];
			const glm::vec4 a = in.A < i ? r[in.A] : glm::vec4(0.0f);
			const glm::vec4 b = in.B < i ? r[in.B] : glm::vec4(0.0f);
			const glm::vec4 d = in.C < i ? r[in.C] : glm::vec4(0.0f);
			glm::vec4 v(0.0f);
			switch (in.Op)
			{
				case GraphOp::Constant:     v = in.Value; break;
				case GraphOp::Age:          v = glm::vec4(c.Age); break;
				case GraphOp::LifeFraction: v = glm::vec4(std::clamp(c.Age / std::max(c.Lifetime, 1e-4f), 0.0f, 1.0f)); break;
				case GraphOp::Lifetime:     v = glm::vec4(c.Lifetime); break;
				case GraphOp::Position:     v = glm::vec4(c.Position, 0.0f); break;
				case GraphOp::Velocity:     v = glm::vec4(c.Velocity, 0.0f); break;
				case GraphOp::Random:       v = glm::vec4(Unit(c.Seed ^ Hash(static_cast<uint32_t>(std::max(in.Value.x, 0.0f))))); break;
				case GraphOp::Time:         v = glm::vec4(c.Time); break;
				case GraphOp::Add:          v = a + b; break;
				case GraphOp::Subtract:     v = a - b; break;
				case GraphOp::Multiply:     v = a * b; break;
				case GraphOp::Divide:       for (int k = 0; k < 4; k++) v[k] = std::abs(b[k]) > 1e-6f ? a[k] / b[k] : 0.0f; break;
				case GraphOp::Min:          v = glm::min(a, b); break;
				case GraphOp::Max:          v = glm::max(a, b); break;
				case GraphOp::Power:        for (int k = 0; k < 4; k++) v[k] = std::pow(std::max(a[k], 0.0f), b[k]); break;
				case GraphOp::Sine:         v = glm::sin(a); break;
				case GraphOp::Cosine:       v = glm::cos(a); break;
				case GraphOp::Absolute:     v = glm::abs(a); break;
				case GraphOp::Fraction:     v = a - glm::floor(a); break;
				case GraphOp::OneMinus:     v = 1.0f - a; break;
				case GraphOp::Length:       v = glm::vec4(glm::length(glm::vec3(a))); break;
				case GraphOp::Normalize:    v = glm::length(glm::vec3(a)) > 1e-6f ? glm::vec4(glm::normalize(glm::vec3(a)), 0.0f) : glm::vec4(0.0f); break;
				case GraphOp::Dot:          v = glm::vec4(glm::dot(glm::vec3(a), glm::vec3(b))); break;
				case GraphOp::Cross:        v = glm::vec4(glm::cross(glm::vec3(a), glm::vec3(b)), 0.0f); break;
				case GraphOp::Lerp:         v = a + (b - a) * d; break;
				case GraphOp::Clamp:        v = glm::min(glm::max(a, b), d); break;
				case GraphOp::Smoothstep:
					for (int k = 0; k < 4; k++)
					{
						const float t = std::clamp((d[k] - a[k]) / std::max(b[k] - a[k], 1e-6f), 0.0f, 1.0f);
						v[k] = t * t * (3.0f - 2.0f * t);
					}
					break;
				case GraphOp::Combine:      v = { a.x, b.x, d.x, 0.0f }; break;
				case GraphOp::X:            v = glm::vec4(a.x); break;
				case GraphOp::Y:            v = glm::vec4(a.y); break;
				case GraphOp::Z:            v = glm::vec4(a.z); break;
				case GraphOp::Noise:        v = glm::vec4(NoiseAt(glm::vec3(a) * b.x), 0.0f); break;
			}
			r[i] = Finite(v);
		}
	}

	glm::vec4 Output(const GraphProgram& program, const GraphRegisters& registers, uint32_t index, const glm::vec4& otherwise)
	{
		const int32_t at = program.Outputs[index];
		return at >= 0 && at < static_cast<int32_t>(std::min<size_t>(program.Code.size(), GraphProgram::MaxInstructions)) ? registers[at] : otherwise;
	}

	std::span<const GraphNodeInfo> Graph::GetNodeLibrary()
	{
		static const std::vector<GraphNodeInfo> nodes = []
		{
			const glm::vec4 zero(0.0f), one(1.0f), half(0.5f);
			const int32_t position = static_cast<int32_t>(GraphOp::Position);
			std::vector<GraphNodeInfo> n;
			n.push_back({ "Output", "Particle Output", "Output", GraphOp::Constant,
				{ { "Spawn Rate x", one }, { "Spawn Offset", zero }, { "Spawn Velocity +", zero }, { "Lifetime 0-1", half }, { "Spawn Size x", one },
				  { "Acceleration", zero }, { "Size x", one }, { "Color x", one } }, false,
				"Spawn pins are read once when a particle is born; Acceleration, Size and Color during its life. An unconnected pin changes nothing." });
			n.push_back({ "Number", "Number", "Input", GraphOp::Constant, {}, true, "A constant." });
			n.push_back({ "Vector", "Vector", "Input", GraphOp::Constant, {}, true, "A constant x, y, z." });
			n.push_back({ "Color", "Color", "Input", GraphOp::Constant, {}, true, "A constant linear color; values above 1 glow." });
			n.push_back({ "Age", "Age", "Particle", GraphOp::Age, {}, true, "Seconds since birth." });
			n.push_back({ "LifeFraction", "Life 0-1", "Particle", GraphOp::LifeFraction, {}, true, "0 at birth, 1 at death." });
			n.push_back({ "Lifetime", "Lifetime", "Particle", GraphOp::Lifetime, {}, true, "Seconds the particle lives." });
			n.push_back({ "Position", "Position", "Particle", GraphOp::Position, {}, true, "Where the particle is, in the system's space." });
			n.push_back({ "Velocity", "Velocity", "Particle", GraphOp::Velocity, {}, true, "Units per second." });
			n.push_back({ "Random", "Random", "Particle", GraphOp::Random, {}, true, "0 to 1, fixed for each particle. Nodes with another channel give other numbers." });
			n.push_back({ "Time", "Time", "Input", GraphOp::Time, {}, true, "Seconds the emitter has run." });
			n.push_back({ "Noise", "Noise", "Noise", GraphOp::Noise, { { "At", zero, position }, { "Scale", one } }, true, "Smooth noise, -1 to 1 on x, y and z. Add it to Acceleration for turbulence." });
			const auto binary = [&](std::string_view type, std::string_view name, GraphOp op, const glm::vec4& a, const glm::vec4& b)
			{ n.push_back({ type, name, "Math", op, { { "A", a }, { "B", b } } }); };
			const auto unary = [&](std::string_view type, std::string_view name, GraphOp op) { n.push_back({ type, name, "Math", op, { { "A", zero } } }); };
			binary("Add", "Add", GraphOp::Add, zero, zero);
			binary("Subtract", "Subtract", GraphOp::Subtract, zero, zero);
			binary("Multiply", "Multiply", GraphOp::Multiply, one, one);
			binary("Divide", "Divide", GraphOp::Divide, one, one);
			binary("Min", "Min", GraphOp::Min, zero, one);
			binary("Max", "Max", GraphOp::Max, zero, one);
			binary("Power", "Power", GraphOp::Power, one, glm::vec4(2.0f));
			unary("Sine", "Sine", GraphOp::Sine);
			unary("Cosine", "Cosine", GraphOp::Cosine);
			unary("Absolute", "Absolute", GraphOp::Absolute);
			unary("Fraction", "Fraction", GraphOp::Fraction);
			unary("OneMinus", "One Minus", GraphOp::OneMinus);
			unary("Length", "Length", GraphOp::Length);
			unary("Normalize", "Normalize", GraphOp::Normalize);
			binary("Dot", "Dot", GraphOp::Dot, zero, zero);
			binary("Cross", "Cross", GraphOp::Cross, zero, zero);
			n.push_back({ "Lerp", "Lerp", "Math", GraphOp::Lerp, { { "A", zero }, { "B", one }, { "T", half } } });
			n.push_back({ "Clamp", "Clamp", "Math", GraphOp::Clamp, { { "Value", zero }, { "Min", zero }, { "Max", one } } });
			n.push_back({ "Smoothstep", "Smoothstep", "Math", GraphOp::Smoothstep, { { "From", zero }, { "To", one }, { "Value", half } } });
			n.push_back({ "Combine", "Combine", "Vector", GraphOp::Combine, { { "X", zero }, { "Y", zero }, { "Z", zero } } });
			n.push_back({ "X", "X", "Vector", GraphOp::X, { { "Vector", zero } } });
			n.push_back({ "Y", "Y", "Vector", GraphOp::Y, { { "Vector", zero } } });
			n.push_back({ "Z", "Z", "Vector", GraphOp::Z, { { "Vector", zero } } });
			return n;
		}();
		return nodes;
	}

	const GraphNodeInfo* Graph::FindNodeInfo(std::string_view type)
	{
		for (const GraphNodeInfo& info : GetNodeLibrary())
			if (info.Type == type)
				return &info;
		return nullptr;
	}

	GraphNode* Graph::FindNode(uint32_t id)
	{
		const auto it = std::ranges::find(Nodes, id, &GraphNode::ID);
		return it == Nodes.end() ? nullptr : &*it;
	}

	const GraphNode* Graph::FindNode(uint32_t id) const
	{
		const auto it = std::ranges::find(Nodes, id, &GraphNode::ID);
		return it == Nodes.end() ? nullptr : &*it;
	}

	const GraphLink* Graph::FindLinkInto(uint32_t node, uint32_t pin) const
	{
		for (const GraphLink& link : Links)
			if (link.To == node && link.ToPin == pin)
				return &link;
		return nullptr;
	}

	GraphNode* Graph::AddNode(std::string_view type, glm::vec2 position)
	{
		const GraphNodeInfo* info = FindNodeInfo(type);
		if (!info)
			return nullptr;
		GraphNode node;
		node.ID = NextID++;
		node.Type = std::string(type);
		node.Position = position;
		for (const GraphPinInfo& pin : info->Inputs)
			node.InputValues.push_back(pin.Default);
		if (type == "Number" || type == "Vector" || type == "Color")
			node.Value = glm::vec4(type == "Vector" ? 0.0f : 1.0f);
		Nodes.push_back(std::move(node));
		return &Nodes.back();
	}

	void Graph::RemoveNode(uint32_t id)
	{
		std::erase_if(Links, [id](const GraphLink& link) { return link.From == id || link.To == id; });
		std::erase_if(Nodes, [id](const GraphNode& node) { return node.ID == id; });
	}

	void Graph::RemoveLink(uint32_t id)
	{
		std::erase_if(Links, [id](const GraphLink& link) { return link.ID == id; });
	}

	bool Graph::CanConnect(uint32_t from, uint32_t to, uint32_t toPin) const
	{
		const GraphNode* source = FindNode(from);
		const GraphNode* target = FindNode(to);
		if (!source || !target || from == to)
			return false;
		const GraphNodeInfo* sourceInfo = FindNodeInfo(source->Type);
		const GraphNodeInfo* targetInfo = FindNodeInfo(target->Type);
		if (!sourceInfo || !targetInfo || !sourceInfo->HasOutput || toPin >= targetInfo->Inputs.size())
			return false;
		// A loop: `to` already feeds `from`.
		std::vector<uint32_t> pending{ from };
		std::vector<uint32_t> seen;
		while (!pending.empty())
		{
			const uint32_t node = pending.back();
			pending.pop_back();
			if (node == to)
				return false;
			if (std::ranges::find(seen, node) != seen.end())
				continue;
			seen.push_back(node);
			for (const GraphLink& link : Links)
				if (link.To == node)
					pending.push_back(link.From);
		}
		return true;
	}

	bool Graph::Connect(uint32_t from, uint32_t to, uint32_t toPin)
	{
		if (!CanConnect(from, to, toPin))
			return false;
		std::erase_if(Links, [&](const GraphLink& link) { return link.To == to && link.ToPin == toPin; });
		Links.push_back({ NextID++, from, to, toPin });
		return true;
	}

	namespace
	{
		// Adds what the output pins `pins` of the Output node need. A negative register: it did not fit.
		bool CompileProgram(const Graph& graph, const GraphNode& output, std::initializer_list<GraphOutput> pins, GraphProgram& program)
		{
			std::unordered_map<uint32_t, int32_t> done;
			bool fits = true;
			const auto emit = [&](const GraphInstruction& instruction) -> int32_t
			{
				if (program.Code.size() >= GraphProgram::MaxInstructions)
				{
					fits = false;
					return 0;
				}
				program.Code.push_back(instruction);
				return static_cast<int32_t>(program.Code.size() - 1);
			};
			// depth bounds a loop a hand-edited file could hold.
			const auto value = [&](const auto& self, const GraphNode& node, uint32_t pin, const GraphPinInfo& info, int depth) -> int32_t
			{
				const GraphLink* link = graph.FindLinkInto(node.ID, pin);
				const GraphNode* source = link && depth < 64 ? graph.FindNode(link->From) : nullptr;
				const GraphNodeInfo* sourceInfo = source ? Graph::FindNodeInfo(source->Type) : nullptr;
				if (!sourceInfo || !sourceInfo->HasOutput)
				{
					if (info.DefaultOp >= 0)
						return emit({ static_cast<GraphOp>(info.DefaultOp) });
					return emit({ GraphOp::Constant, 0, 0, 0, pin < node.InputValues.size() ? node.InputValues[pin] : info.Default });
				}
				if (const auto it = done.find(source->ID); it != done.end())
					return it->second;
				GraphInstruction instruction{ sourceInfo->Op, 0, 0, 0, source->Value };
				uint8_t* registers[3] = { &instruction.A, &instruction.B, &instruction.C };
				for (uint32_t i = 0; i < std::min<size_t>(sourceInfo->Inputs.size(), 3); i++)
					*registers[i] = static_cast<uint8_t>(self(self, *source, i, sourceInfo->Inputs[i], depth + 1));
				const int32_t result = emit(instruction);
				done.emplace(source->ID, result);
				return result;
			};

			const GraphNodeInfo* info = Graph::FindNodeInfo("Output");
			uint32_t index = 0;
			for (GraphOutput pin : pins)
			{
				const uint32_t p = static_cast<uint32_t>(pin);
				if (graph.FindLinkInto(output.ID, p))
					program.Outputs[index] = value(value, output, p, info->Inputs[p], 0);
				index++;
			}
			if (!fits)
				program = {};
			return fits;
		}
	}

	bool Graph::Compile(std::string* error)
	{
		LUX_PROFILE_SCOPE_NOSTACK("Graph::Compile");
		auto compiled = std::make_shared<CompiledGraph>();
		bool fits = true;
		if (const auto output = std::ranges::find(Nodes, std::string("Output"), &GraphNode::Type); output != Nodes.end())
		{
			fits &= CompileProgram(*this, *output, { GraphOutput::SpawnRate }, compiled->Rate);
			fits &= CompileProgram(*this, *output, { GraphOutput::SpawnPosition, GraphOutput::SpawnVelocity, GraphOutput::SpawnLifetime, GraphOutput::SpawnSize }, compiled->Spawn);
			fits &= CompileProgram(*this, *output, { GraphOutput::Acceleration }, compiled->Motion);
			fits &= CompileProgram(*this, *output, { GraphOutput::Size, GraphOutput::Color }, compiled->Look);
		}
		if (error)
			*error = fits ? "" : "Too many nodes for one stage (spawn, motion or look): at most 32 values each.";
		m_Compiled = std::move(compiled);
		return fits;
	}

	void Graph::MakeDefault()
	{
		Nodes.clear();
		Links.clear();
		NextID = 1;
		AddNode("Output", { 300.0f, 0.0f });
		Compile();
	}

	std::string Graph::ToYAML() const
	{
		Yaml::Writer out;
		out << Yaml::BeginMap << Yaml::Key << "ParticleGraph" << Yaml::Value << Yaml::BeginMap;
		out << Yaml::Key << "NextID" << Yaml::Value << NextID;
		out << Yaml::Key << "Nodes" << Yaml::Value << Yaml::BeginSeq;
		for (const GraphNode& node : Nodes)
		{
			out << Yaml::BeginMap;
			out << Yaml::Key << "ID" << Yaml::Value << node.ID;
			out << Yaml::Key << "Type" << Yaml::Value << node.Type;
			out << Yaml::Key << "Position" << Yaml::Value << node.Position;
			if (!node.InputValues.empty())
				out << Yaml::Key << "Inputs" << Yaml::Value << node.InputValues;
			if (node.Value != glm::vec4(0.0f))
				out << Yaml::Key << "Value" << Yaml::Value << node.Value;
			out << Yaml::EndMap;
		}
		out << Yaml::EndSeq;
		out << Yaml::Key << "Links" << Yaml::Value << Yaml::BeginSeq;
		for (const GraphLink& link : Links)
			out << Yaml::Flow << Yaml::BeginSeq << link.ID << link.From << link.To << link.ToPin << Yaml::EndSeq;
		out << Yaml::EndSeq;
		out << Yaml::EndMap << Yaml::EndMap;
		return out.c_str();
	}

	bool Graph::FromYAML(const std::string& text)
	{
		Yaml::Node root;
		try
		{
			root = Yaml::Load(text)["ParticleGraph"];
		}
		catch (const std::exception& e)
		{
			LUX_CORE_ERROR("Particle graph is not valid YAML: {}", e.what());
			return false;
		}
		if (!root || !root.IsMap())
			return false;

		Nodes.clear();
		Links.clear();
		uint32_t highest = 0;
		for (const Yaml::Node item : root["Nodes"])
		{
			GraphNode node;
			node.ID = item["ID"].as<uint32_t>(0);
			node.Type = item["Type"].as<std::string>("");
			node.Position = item["Position"].as<glm::vec2>(glm::vec2(0.0f));
			for (const Yaml::Node value : item["Inputs"])
				node.InputValues.push_back(value.as<glm::vec4>(glm::vec4(0.0f)));
			node.Value = item["Value"].as<glm::vec4>(glm::vec4(0.0f));
			const GraphNodeInfo* info = FindNodeInfo(node.Type);
			if (!info)
				continue;
			for (size_t pin = node.InputValues.size(); pin < info->Inputs.size(); pin++)
				node.InputValues.push_back(info->Inputs[pin].Default);
			highest = std::max(highest, node.ID);
			Nodes.push_back(std::move(node));
		}
		for (const Yaml::Node item : root["Links"])
		{
			const GraphLink link{ item[0].as<uint32_t>(0), item[1].as<uint32_t>(0), item[2].as<uint32_t>(0), item[3].as<uint32_t>(0) };
			highest = std::max(highest, link.ID);
			if (CanConnect(link.From, link.To, link.ToPin))
				Links.push_back(link);
		}
		NextID = std::max(root["NextID"].as<uint32_t>(1), highest + 1);
		Compile();
		return true;
	}
}
