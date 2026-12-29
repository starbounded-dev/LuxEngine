// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "CloudFluidSim.h"

#include "Lux/Renderer/Renderer.h"

namespace Lux {

	namespace {

		constexpr uint32_t GridSize = 64; // the shape atlas's voxels per side
		constexpr uint32_t GridCount = 7; // CloudFluid.glsl's slots
		constexpr uint32_t PressureIterations = 20;
		constexpr float TimeStep = 0.5f; // seconds

		enum Mode : uint32_t { Init = 0, Curl, Forces, Advect, Correct, Divergence, Pressure, Project, Water, Publish };

		struct Constants
		{
			glm::uvec4 Target;
			glm::vec4 Params;
		};

	}

	CloudFluidSim::CloudFluidSim(const Ref<StorageBufferSet>& cloudBuffer, const Ref<StorageBufferSet>& ellipsoidBuffer, const Ref<Image2D>& shapeVolume)
		: m_CloudBuffer(cloudBuffer), m_EllipsoidBuffer(ellipsoidBuffer), m_ShapeVolume(shapeVolume)
	{
	}

	void CloudFluidSim::Begin(const Settings& settings)
	{
		if (!m_Pass)
		{
			const auto library = Renderer::GetShaderLibrary();
			if (!library->GetShaders().contains("CloudFluid"))
				return;
			StorageBufferSpecification bufferSpec;
			bufferSpec.DebugName = "CloudFluidState";
			m_State = StorageBuffer::Create(GridCount * GridSize * GridSize * GridSize * sizeof(glm::uvec2), bufferSpec); // half-float vec4

			ComputePassSpecification passSpec;
			passSpec.DebugName = "CloudFluid";
			if (!m_Pipeline)
				m_Pipeline = PipelineCompute::Create(library->Get("CloudFluid"));
			passSpec.Pipeline = m_Pipeline;
			auto pass = ComputePass::Create(passSpec);
			pass->SetInput("CloudData", m_CloudBuffer);
			pass->SetInput("CloudEllipsoidData", m_EllipsoidBuffer);
			pass->SetInput("CloudFluidState", m_State);
			pass->SetInput("o_CloudShapeVolume", m_ShapeVolume);
			if (!pass->Validate())
			{
				LUX_CORE_ERROR_TAG("Renderer", "CloudFluid inputs do not match the compute pass");
				m_State = nullptr;
				return;
			}
			pass->Bake();
			m_Pass = pass;
		}
		m_Settings = settings;
		m_Step = 0;
		m_Initialized = false;
		m_Active = true;
	}

	void CloudFluidSim::Cancel()
	{
		m_Active = false;
		m_Pass = nullptr;
		m_State = nullptr;
	}

	bool CloudFluidSim::Advance(Ref<RenderCommandBuffer> commandBuffer, uint32_t maxSteps)
	{
		// A dispatch with a pipeline still compiling is skipped, which would lose steps.
		if (!m_Active || m_Pass->GetPipeline()->IsNRIPipelinePending())
			return false;

		std::vector<Constants> dispatches;
		const auto add = [&](Mode mode, uint32_t slot, float param)
		{
			dispatches.push_back({ { m_Settings.CloudIndex, GridSize, mode, slot }, { TimeStep, m_Settings.Turbulence, static_cast<float>(m_Settings.Seed), param } });
		};
		if (!m_Initialized)
		{
			add(Init, 0, 0.0f);
			m_Initialized = true;
		}
		for (uint32_t i = 0; i < maxSteps && m_Step < m_Settings.Steps; i++, m_Step++)
		{
			const uint32_t slot = m_Step & 1u;
			add(Curl, slot, 0.0f);
			add(Forces, slot, 0.0f);
			add(Advect, slot, 0.0f);
			add(Correct, slot, 0.0f);
			add(Divergence, slot, 0.0f);
			for (uint32_t iteration = 0; iteration < PressureIterations; iteration++)
			{
				add(Pressure, slot, 0.0f);
				add(Pressure, slot, 1.0f);
			}
			add(Project, slot, 0.0f);
			add(Water, slot, static_cast<float>(m_Step));
		}
		const bool finished = m_Step >= m_Settings.Steps;
		if (finished)
			add(Publish, m_Step & 1u, 0.0f);

		Renderer::Submit([commandBuffer, pass = m_Pass, dispatches = std::move(dispatches)]() mutable
		{
			Renderer::RT_BeginGPUPerfMarker(commandBuffer, "CloudFluid");
			pass->Prepare();
			for (const Constants& constants : dispatches)
				Renderer::RT_DispatchCompute(*commandBuffer, *pass, glm::uvec3(GridSize / 4), Buffer(&constants, sizeof(constants)));
			Renderer::RT_EndGPUPerfMarker(commandBuffer);
		});
		if (finished)
			Cancel(); // the lambda above keeps the pass and its grids until the GPU is done with them
		return finished;
	}

}
