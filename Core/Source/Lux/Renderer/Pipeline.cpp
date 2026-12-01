// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"

#include <chrono>
#include "Pipeline.h"

#include "Renderer.h"

#include "Lux/Renderer/RendererAPI.h"

#include "Lux/Renderer/RHI/RHIShader.h"
#include "Lux/Renderer/RHI/RHIResources.h"
#include "Lux/Renderer/RHI/RHIDevice.h"

#include <array>
#include <memory>
#include <optional>
#include <thread>
#include <span>
#include <unordered_set>

namespace Lux {


	namespace Utils {

		struct NRIShaderStage
		{
			ShaderStage Stage;
			nri::StageBits StageBits;
		};

		// The stages each pipeline kind takes from its shader, in pipeline order; absent ones are skipped.
		constexpr NRIShaderStage k_VertexPipelineStages[] = {
			{ ShaderStage::Vertex, nri::StageBits::VERTEX_SHADER },
			{ ShaderStage::Pixel, nri::StageBits::FRAGMENT_SHADER },
		};
		constexpr NRIShaderStage k_MeshletPipelineStages[] = {
			{ ShaderStage::Amplification, nri::StageBits::TASK_SHADER },
			{ ShaderStage::Mesh, nri::StageBits::MESH_SHADER },
			{ ShaderStage::Pixel, nri::StageBits::FRAGMENT_SHADER },
		};

		// False for formats NRI vertex input cannot take (matrices take several locations).
		static bool TryGetNRIFormat(ShaderDataType type, nri::Format& outFormat)
		{
			switch (type)
			{
				case ShaderDataType::Float:		outFormat = nri::Format::R32_SFLOAT; return true;
				case ShaderDataType::Float2:	outFormat = nri::Format::RG32_SFLOAT; return true;
				case ShaderDataType::Float3:	outFormat = nri::Format::RGB32_SFLOAT; return true;
				case ShaderDataType::Float4:	outFormat = nri::Format::RGBA32_SFLOAT; return true;
				case ShaderDataType::Short4N:	outFormat = nri::Format::RGBA16_SNORM; return true;
				case ShaderDataType::UByte4N:	outFormat = nri::Format::RGBA8_UNORM; return true;
				case ShaderDataType::Half2:		outFormat = nri::Format::RG16_SFLOAT; return true;
				case ShaderDataType::Int:		outFormat = nri::Format::R32_SINT; return true;
				case ShaderDataType::Int2:		outFormat = nri::Format::RG32_SINT; return true;
				case ShaderDataType::Int3:		outFormat = nri::Format::RGB32_SINT; return true;
				case ShaderDataType::Int4:		outFormat = nri::Format::RGBA32_SINT; return true;
				// As before NRI: a bool attribute reads four floats.
				case ShaderDataType::Bool:		outFormat = nri::Format::RGBA32_SFLOAT; return true;
				default:						return false;
			}
		}

		// False for topologies NRI cannot express: it has no triangle fans (D3D12 has none).
		static bool TryGetNRITopology(PrimitiveTopology topology, nri::Topology& outTopology)
		{
			switch (topology)
			{
				case PrimitiveTopology::Points:			outTopology = nri::Topology::POINT_LIST; return true;
				case PrimitiveTopology::Lines:			outTopology = nri::Topology::LINE_LIST; return true;
				case PrimitiveTopology::LineStrip:		outTopology = nri::Topology::LINE_STRIP; return true;
				case PrimitiveTopology::Triangles:		outTopology = nri::Topology::TRIANGLE_LIST; return true;
				case PrimitiveTopology::TriangleStrip:	outTopology = nri::Topology::TRIANGLE_STRIP; return true;
				default:								return false;
			}
		}

		// The vertex input locations a vertex shader reads, one bit each, from its SPIR-V. Empty when it
		// has an input this does not size (a matrix or an array takes several locations): then every
		// attribute is kept. A depth-only shader reads the position alone, and the attributes it skips
		// would each be a validation warning and a wasted fetch.
		static std::optional<uint32_t> GetVertexInputLocations(const std::vector<uint32_t>& spirv)
		{
			constexpr uint32_t k_SPIRVHeaderWords = 5;
			constexpr uint32_t k_OpEntryPoint = 15, k_OpTypeBool = 20, k_OpTypeInt = 21, k_OpTypeFloat = 22, k_OpTypeVector = 23;
			constexpr uint32_t k_OpTypePointer = 32, k_OpVariable = 59, k_OpDecorate = 71;
			constexpr uint32_t k_DecorationBuiltIn = 11, k_DecorationLocation = 30, k_StorageClassInput = 1;
			constexpr uint32_t k_ExecutionModelVertex = 0;

			std::unordered_set<uint32_t> interfaceIds;            // the vertex entry point's interface: what it reads
			std::unordered_map<uint32_t, uint32_t> locations;   // id -> Location
			std::unordered_set<uint32_t> builtIns;
			std::unordered_set<uint32_t> scalarOrVectorTypes;
			std::unordered_map<uint32_t, uint32_t> inputPointees; // Input pointer type id -> pointee type id
			std::vector<uint32_t> inputVariables;                 // { pointer type id, variable id } pairs

			for (size_t word = k_SPIRVHeaderWords; word < spirv.size();)
			{
				const uint32_t wordCount = spirv[word] >> 16;
				const uint32_t opcode = spirv[word] & 0xFFFFu;
				if (wordCount == 0 || word + wordCount > spirv.size())
					return std::nullopt;
				// A final operand-free instruction may end at size(); form a legal one-past pointer.
				const uint32_t* operands = spirv.data() + word + 1;

				if (opcode == k_OpEntryPoint && wordCount >= 4 && operands[0] == k_ExecutionModelVertex)
				{
					// Operands: execution model, entry point id, a null-terminated name packed in words, then the interface ids.
					uint32_t operand = 2;
					while (operand < wordCount - 1 && (operands[operand] >> 24) != 0)
						operand++;
					for (operand++; operand < wordCount - 1; operand++)
						interfaceIds.insert(operands[operand]);
				}
				else if (opcode == k_OpDecorate && wordCount >= 3)
				{
					if (operands[1] == k_DecorationLocation && wordCount >= 4)
						locations[operands[0]] = operands[2];
					else if (operands[1] == k_DecorationBuiltIn)
						builtIns.insert(operands[0]);
				}
				else if ((opcode == k_OpTypeBool || opcode == k_OpTypeInt || opcode == k_OpTypeFloat || opcode == k_OpTypeVector) && wordCount >= 2)
					scalarOrVectorTypes.insert(operands[0]);
				else if (opcode == k_OpTypePointer && wordCount >= 4 && operands[1] == k_StorageClassInput)
					inputPointees[operands[0]] = operands[2];
				else if (opcode == k_OpVariable && wordCount >= 4 && operands[2] == k_StorageClassInput)
				{
					inputVariables.push_back(operands[0]);
					inputVariables.push_back(operands[1]);
				}
				word += wordCount;
			}
			if (interfaceIds.empty())
				return std::nullopt;

			uint32_t mask = 0;
			for (size_t i = 0; i + 1 < inputVariables.size(); i += 2)
			{
				const uint32_t variable = inputVariables[i + 1];
				if (builtIns.contains(variable) || !interfaceIds.contains(variable))
					continue;

				const auto location = locations.find(variable);
				const auto pointee = inputPointees.find(inputVariables[i]);
				if (location == locations.end() || pointee == inputPointees.end() || !scalarOrVectorTypes.contains(pointee->second)
					|| location->second >= 32)
					return std::nullopt;
				mask |= 1u << location->second;
			}
			return mask;
		}

		static nri::CompareOp GetNRICompareOp(DepthCompareOperator compareOp)
		{
			switch (compareOp)
			{
				case DepthCompareOperator::Never:			return nri::CompareOp::NEVER;
				case DepthCompareOperator::NotEqual:		return nri::CompareOp::NOT_EQUAL;
				case DepthCompareOperator::Less:			return nri::CompareOp::LESS;
				case DepthCompareOperator::LessOrEqual:		return nri::CompareOp::LESS_EQUAL;
				case DepthCompareOperator::Greater:			return nri::CompareOp::GREATER;
				case DepthCompareOperator::GreaterOrEqual:	return nri::CompareOp::GREATER_EQUAL;
				case DepthCompareOperator::Equal:			return nri::CompareOp::EQUAL;
				case DepthCompareOperator::Always:			return nri::CompareOp::ALWAYS;
				default:									break;
			}
			LUX_CORE_ASSERT(false, "Unknown depth compare operator");
			return nri::CompareOp::NEVER;
		}

		// The blend state of color attachment `index` of `framebuffer`.
		static void SetNRIBlend(nri::ColorAttachmentDesc& color, const FramebufferSpecification& framebuffer, uint32_t index)
		{
			color.colorWriteMask = nri::ColorWriteBits::RGBA;
			if (framebuffer.SwapChainTarget)
			{
				color.blendEnabled = true;
				color.colorBlend = { nri::BlendFactor::SRC_ALPHA, nri::BlendFactor::ONE_MINUS_SRC_ALPHA, nri::BlendOp::ADD };
				color.alphaBlend = { nri::BlendFactor::ONE, nri::BlendFactor::ZERO, nri::BlendOp::ADD };
				return;
			}

			// Off: write the color as it is.
			color.colorBlend = { nri::BlendFactor::ONE, nri::BlendFactor::ZERO, nri::BlendOp::ADD };
			color.alphaBlend = { nri::BlendFactor::ONE, nri::BlendFactor::ZERO, nri::BlendOp::ADD };
			if (!framebuffer.Blend)
				return;

			const FramebufferTextureSpecification& attachment = framebuffer.Attachments.Attachments[index];
			const FramebufferBlendMode blendMode = framebuffer.BlendMode == FramebufferBlendMode::None ? attachment.BlendMode : framebuffer.BlendMode;
			color.blendEnabled = attachment.Blend;
			switch (blendMode)
			{
				case FramebufferBlendMode::SrcAlphaOneMinusSrcAlpha:
					color.colorBlend = { nri::BlendFactor::SRC_ALPHA, nri::BlendFactor::ONE_MINUS_SRC_ALPHA, nri::BlendOp::ADD };
					color.alphaBlend = { nri::BlendFactor::SRC_ALPHA, nri::BlendFactor::ONE_MINUS_SRC_ALPHA, nri::BlendOp::ADD };
					break;
				case FramebufferBlendMode::OneZero:
					color.colorBlend = { nri::BlendFactor::ONE, nri::BlendFactor::ZERO, nri::BlendOp::ADD };
					break;
				case FramebufferBlendMode::Zero_SrcColor:
					color.colorBlend = { nri::BlendFactor::ZERO, nri::BlendFactor::SRC_COLOR, nri::BlendOp::ADD };
					break;
				case FramebufferBlendMode::PremultipliedAlpha:
					color.colorBlend = { nri::BlendFactor::ONE, nri::BlendFactor::ONE_MINUS_SRC_ALPHA, nri::BlendOp::ADD };
					color.alphaBlend = { nri::BlendFactor::ONE, nri::BlendFactor::ONE_MINUS_SRC_ALPHA, nri::BlendOp::ADD };
					break;
				case FramebufferBlendMode::Additive:
					// Colour adds; alpha keeps the destination's (an additive pass layers light, it
					// does not change coverage).
					color.colorBlend = { nri::BlendFactor::ONE, nri::BlendFactor::ONE, nri::BlendOp::ADD };
					color.alphaBlend = { nri::BlendFactor::ZERO, nri::BlendFactor::ONE, nri::BlendOp::ADD };
					break;
				default:
					LUX_CORE_VERIFY(false);
			}
		}

	}

	// Everything NRI needs to create one graphics pipeline, in one heap object that owns what the
	// description points at (SPIR-V copies, attribute and attachment arrays), so a worker thread can
	// create it after the render thread has moved on. It names no Ref: a worker never drops a reference.
	struct Pipeline::BuildData
	{
		nri::GraphicsPipelineDesc Desc = {};
		std::array<nri::ShaderDesc, std::size(Utils::k_MeshletPipelineStages)> Shaders = {};
		std::array<std::vector<uint32_t>, std::size(Utils::k_MeshletPipelineStages)> Code;
		std::array<nri::VertexAttributeDesc, MaxVertexAttributes> Attributes = {};
		std::array<nri::VertexStreamDesc, 4> Streams = {};
		nri::VertexInputDesc VertexInput = {};
		nri::MultisampleDesc Multisample = {};
		std::array<nri::ColorAttachmentDesc, MaxRenderTargets> Colors = {};
		std::array<uint32_t, MaxVertexAttributes> Strides = {};
		bool DynamicShadingRate = false;
		std::string Name;
		nri::Pipeline* Result = nullptr;
		bool Created = false;
	};

	struct Pipeline::AsyncBuild
	{
		std::unique_ptr<BuildData> Data;
		std::thread Worker;
		std::atomic<bool> Done{ false };
	};

	// Creates the NRI pipeline of `build`. Any thread.
	static void CreateBuiltPipeline(Pipeline::BuildData& build)
	{
		const NRIInterface& api = RHIDevice::API();
		build.Desc.cache = RHIDevice::GetPipelineCache();
		const auto compileStart = std::chrono::steady_clock::now();
		{
			auto creation = RHIDevice::LockPipelineCreation();
			build.Created = api.CreateGraphicsPipeline(RHIDevice::Get(), build.Desc, build.Result) == nri::Result::SUCCESS;
		}
		const double compileMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - compileStart).count();
		if (compileMs >= 250.0)
			LUX_CORE_INFO_TAG("Renderer", "[Pipeline] {} took {:.2f} s to compile", build.Name, compileMs / 1000.0);
		RHIDevice::NotePipelineCreated(compileMs);
		if (build.Created)
			api.SetDebugName(build.Result, build.Name.c_str());
		else
			build.Result = nullptr;
	}

	Pipeline::Pipeline(const PipelineSpecification& spec)
		: m_Specification(spec)
	{
		LUX_CORE_ASSERT(spec.Shader);
		LUX_CORE_ASSERT(spec.TargetFramebuffer);
		Invalidate();
		Renderer::RegisterShaderDependency(spec.Shader, this);
	}

	Pipeline::~Pipeline()
	{
		ReleaseNRIPipeline();
		// A compile still running cannot be cancelled: wait for it, then free what it made.
		ReapRetiredBuilds(true);
	}

	void Pipeline::Invalidate()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		Ref<Pipeline> instance = this;
		Renderer::Submit([instance]() mutable
			{
				instance->RT_Invalidate();
			});
	}

	void Pipeline::RT_Invalidate()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		LUX_CORE_INFO_TAG("Renderer", "[Pipeline] Creating graphics pipeline: {}", m_Specification.Shader->GetName());
		ReleaseNRIPipeline();
		m_NRIDynamicShadingRate = false;
		m_NRIVertexStrides = {};
		auto buildOwner = std::make_unique<BuildData>();
		BuildData& build = *buildOwner;

		const std::string& name = m_Specification.DebugName.empty() ? m_Specification.Shader->GetName() : m_Specification.DebugName;
		Ref<RHIShader> shader = m_Specification.Shader.As<RHIShader>();
		Ref<Framebuffer> framebuffer = m_Specification.TargetFramebuffer;
		nri::PipelineLayout* layout = shader->GetNRIPipelineLayout();
		m_IsMeshletPipeline = !shader->GetSPIRV(ShaderStage::Mesh).empty();

		nri::GraphicsPipelineDesc& pipelineDesc = build.Desc;
		const char* problem = !layout ? "no NRI pipeline layout"
			: !Utils::TryGetNRITopology(m_Specification.Topology, pipelineDesc.inputAssembly.topology) ? "its topology has no NRI equivalent (NRI has no triangle fans)"
			: nullptr;

		// Shaders.
		static_assert(std::size(Utils::k_MeshletPipelineStages) >= std::size(Utils::k_VertexPipelineStages));
		auto& shaders = build.Shaders;
		uint32_t shaderCount = 0;
		const std::span<const Utils::NRIShaderStage> stages = m_IsMeshletPipeline
			? std::span<const Utils::NRIShaderStage>(Utils::k_MeshletPipelineStages)
			: std::span<const Utils::NRIShaderStage>(Utils::k_VertexPipelineStages);
		for (const Utils::NRIShaderStage& stage : stages)
		{
			const std::vector<uint32_t>& spirv = shader->GetSPIRV(stage.Stage);
			if (spirv.empty())
				continue;

			nri::ShaderDesc& shaderDesc = shaders[shaderCount];
			build.Code[shaderCount] = spirv;
			shaderCount++;
			shaderDesc.stage = stage.StageBits;
			shaderDesc.bytecode = build.Code[shaderCount - 1].data();
			shaderDesc.size = spirv.size() * sizeof(uint32_t);
			shaderDesc.entryPointName = "main";
		}
		if (!problem && shaderCount == 0)
			problem = "no SPIR-V";

		// Vertex input: the layouts' elements at locations 0..n in order, one stream (binding slot) per
		// layout that has elements. Locations the vertex shader does not read get no attribute.
		const std::array<const VertexBufferLayout*, 4> layouts = { &m_Specification.Layout, &m_Specification.InstanceLayout, &m_Specification.BoneInfluenceLayout, &m_Specification.AttributeLayout };
		static_assert(layouts.size() == 4);
		auto& attributes = build.Attributes;
		auto& streams = build.Streams;
		uint32_t attributeCount = 0;
		uint32_t location = 0;
		uint32_t streamCount = 0;
		nri::VertexInputDesc& vertexInput = build.VertexInput;
		if (!m_IsMeshletPipeline)
		{
			const std::optional<uint32_t> readLocations = Utils::GetVertexInputLocations(shader->GetSPIRV(ShaderStage::Vertex));
			for (const VertexBufferLayout* vertexLayout : layouts)
			{
				if (vertexLayout->GetElementCount() == 0)
					continue;

				for (const VertexBufferElement& element : *vertexLayout)
				{
					const uint32_t elementLocation = location++;
					if (readLocations && (elementLocation >= 32 || (*readLocations & (1u << elementLocation)) == 0))
						continue;

					if (attributeCount == attributes.size())
					{
						problem = "it has more vertex attributes than NRI takes";
						break;
					}

					nri::VertexAttributeDesc& attribute = attributes[attributeCount];
					attribute.vk.location = elementLocation;
					attribute.offset = element.Offset;
					attribute.streamIndex = static_cast<uint16_t>(streamCount);
					if (!Utils::TryGetNRIFormat(element.Type, attribute.format) && !problem)
						problem = "a vertex attribute type has no NRI format";
					attributeCount++;
				}

				nri::VertexStreamDesc& stream = streams[streamCount];
				stream.bindingSlot = static_cast<uint16_t>(streamCount);
				stream.stepRate = vertexLayout->IsInstanced() ? nri::VertexStreamStepRate::PER_INSTANCE : nri::VertexStreamStepRate::PER_VERTEX;
				stream.stride = static_cast<uint16_t>(vertexLayout->GetStride());
				streamCount++;
			}

			vertexInput.attributes = attributes.data();
			vertexInput.attributeNum = static_cast<uint8_t>(attributeCount);
			vertexInput.streams = streams.data();
			vertexInput.streamNum = static_cast<uint8_t>(streamCount);
			pipelineDesc.vertexInput = &vertexInput;
		}

		// Rasterization.
		pipelineDesc.rasterization.fillMode = m_Specification.Wireframe ? nri::FillMode::WIREFRAME : nri::FillMode::SOLID;
		pipelineDesc.rasterization.cullMode = m_Specification.FrontFaceCulling ? nri::CullMode::FRONT
			: m_Specification.BackfaceCulling ? nri::CullMode::BACK
			: nri::CullMode::NONE;
		pipelineDesc.rasterization.frontCounterClockwise = !m_Specification.Mirrored;
		pipelineDesc.rasterization.depthClamp = m_Specification.DepthClamp;
		// Mesh pipelines take no shading-rate state, as NVRHI's meshlet pipelines had none.
		pipelineDesc.rasterization.shadingRate = Renderer::SupportsVariableRateShading() && !m_IsMeshletPipeline;
		if (!problem && pipelineDesc.rasterization.shadingRate && RHIDevice::GetDesc().tiers.shadingRate == 0)
			problem = "it uses variable rate shading, which NRI reports as unsupported";

		// Multisampling, from the framebuffer.
		nri::MultisampleDesc& multisample = build.Multisample;
		if (framebuffer->GetSampleCount() > 1)
		{
			multisample.sampleMask = nri::ALL;
			multisample.sampleNum = static_cast<nri::Sample_t>(framebuffer->GetSampleCount());
			pipelineDesc.multisample = &multisample;
		}

		// Output merger: one blend state per color attachment of the framebuffer.
		const uint32_t colorCount = static_cast<uint32_t>(framebuffer->GetColorAttachmentCount());
		auto& colors = build.Colors;
		if (!problem && colorCount > colors.size())
			problem = "its framebuffer has more color attachments than NRI takes";
		for (uint32_t i = 0; !problem && i < colorCount; i++)
		{
			nri::ColorAttachmentDesc& color = colors[i];
			color.format = framebuffer->GetNRIColorFormat(i);
			Utils::SetNRIBlend(color, framebuffer->GetSpecification(), i);
			if (color.format == nri::Format::UNKNOWN)
				problem = "a color attachment format has no NRI equivalent";
		}
		pipelineDesc.outputMerger.colors = colors.data();
		pipelineDesc.outputMerger.colorNum = colorCount;

		// NRI disables the depth test with CompareOp::NONE; stencil stays off (zeroed).
		pipelineDesc.outputMerger.depth.compareOp = m_Specification.DepthTest ? Utils::GetNRICompareOp(m_Specification.DepthOperator) : nri::CompareOp::NONE;
		pipelineDesc.outputMerger.depth.write = m_Specification.DepthWrite;
		pipelineDesc.outputMerger.depthStencilFormat = framebuffer->GetNRIDepthFormat();
		if (!problem && framebuffer->HasDepthAttachment() && pipelineDesc.outputMerger.depthStencilFormat == nri::Format::UNKNOWN)
			problem = "the depth attachment format has no NRI equivalent";

		if (problem)
		{
			LUX_CORE_ERROR_TAG("Renderer", "[Pipeline] No NRI pipeline for {}: {}", name, problem);
			return;
		}

		pipelineDesc.pipelineLayout = layout;
		pipelineDesc.shaders = shaders.data();
		pipelineDesc.shaderNum = shaderCount;

		build.Name = name;
		build.DynamicShadingRate = pipelineDesc.rasterization.shadingRate;
		for (uint32_t i = 0; i < streamCount; i++)
			build.Strides[streams[i].bindingSlot] = streams[i].stride;

		// After the first frames the driver compile runs on a worker, so a cold compile (seconds) does not
		// stall the render thread. The pass that uses this pipeline is skipped until it is adopted.
		if (RHIDevice::AsyncPipelineCreation())
		{
			auto async = std::make_shared<AsyncBuild>();
			async->Data = std::move(buildOwner);
			AsyncBuild* raw = async.get();
			async->Worker = std::thread([raw]()
			{
				CreateBuiltPipeline(*raw->Data);
				raw->Done.store(true, std::memory_order_release);
			});
			std::scoped_lock lock(m_AsyncMutex);
			m_Async = std::move(async);
			m_AsyncPending.store(true, std::memory_order_release);
			return;
		}

		CreateBuiltPipeline(build);
		AdoptBuilt(build);
	}

	void Pipeline::AdoptBuilt(BuildData& build)
	{
		if (!build.Created)
		{
			LUX_CORE_ERROR_TAG("Renderer", "[Pipeline] Failed to create the NRI pipeline for {}", build.Name);
			m_NRIPipeline.store(nullptr, std::memory_order_release);
			return;
		}

		m_NRIDynamicShadingRate = build.DynamicShadingRate;
		m_NRIVertexStrides = build.Strides;
		m_NRIPipeline.store(build.Result, std::memory_order_release);
	}

	void Pipeline::AdoptAsyncPipeline()
	{
		std::shared_ptr<AsyncBuild> finished;
		{
			std::scoped_lock lock(m_AsyncMutex);
			if (!m_Async || !m_Async->Done.load(std::memory_order_acquire))
				return;
			finished = std::move(m_Async);
			m_AsyncPending.store(false, std::memory_order_release);
		}
		finished->Worker.join();
		AdoptBuilt(*finished->Data);
	}

	// Joins the retired builds that are done (all of them when `wait`) and frees what they created.
	void Pipeline::ReapRetiredBuilds(bool wait)
	{
		std::vector<std::shared_ptr<AsyncBuild>> retired;
		{
			std::scoped_lock lock(m_AsyncMutex);
			for (auto it = m_Retired.begin(); it != m_Retired.end();)
			{
				if (wait || (*it)->Done.load(std::memory_order_acquire))
				{
					retired.push_back(std::move(*it));
					it = m_Retired.erase(it);
				}
				else
					++it;
			}
		}
		for (auto& build : retired)
		{
			const auto waitStart = std::chrono::steady_clock::now();
			build->Worker.join();
			const double waitedMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - waitStart).count();
			if (waitedMs >= 50.0)
				LUX_CORE_INFO_TAG("Renderer", "[Pipeline] waited {:.0f} ms for the abandoned compile of {}", waitedMs, build->Data->Name);
			if (build->Data->Result)
			{
				Renderer::SubmitResourceFree([pipeline = build->Data->Result]()
				{
					RHIDevice::API().DestroyPipeline(pipeline);
				});
			}
		}
	}

	void Pipeline::ReleaseNRIPipeline()
	{
		// A build still compiling is retired: its result is freed once it is done, not waited for.
		{
			std::scoped_lock lock(m_AsyncMutex);
			if (m_Async)
			{
				m_Retired.push_back(std::move(m_Async));
				m_AsyncPending.store(false, std::memory_order_release);
			}
		}
		ReapRetiredBuilds(false);

		nri::Pipeline* current = m_NRIPipeline.exchange(nullptr, std::memory_order_acq_rel);
		if (!current)
			return;

		Renderer::SubmitResourceFree([pipeline = current]()
			{
				RHIDevice::API().DestroyPipeline(pipeline);
			});
	}

	bool Pipeline::IsDynamicLineWidth() const
	{
		LUX_PROFILE_FUNCTION_AUTO;
		return m_Specification.Topology == PrimitiveTopology::Lines || m_Specification.Topology == PrimitiveTopology::LineStrip || m_Specification.Wireframe;
	}

}
