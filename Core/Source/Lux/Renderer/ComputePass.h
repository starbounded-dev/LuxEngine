// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Core/Base.h"

#include "Lux/Renderer/DescriptorSetManager.h"
#include "Lux/Renderer/BindlessTextureTable.h"
#include "PipelineCompute.h"

namespace Lux {

	struct ComputePassSpecification
	{
		Ref<PipelineCompute> Pipeline;
		std::string DebugName;
		glm::vec4 MarkerColor;
	};

	class ComputePass : public RefCounted
	{
	public:
		static Ref<ComputePass> Create(const ComputePassSpecification& specification) { return Ref<ComputePass>::Create(specification); }

		ComputePassSpecification& GetSpecification() { return m_Specification; }
		const ComputePassSpecification& GetSpecification() const { return m_Specification; }

		Ref<Shader> GetShader() const { return m_Specification.Pipeline->GetShader(); }

		void SetInput(std::string_view name, Ref<UniformBufferSet> uniformBufferSet);
		void SetInput(std::string_view name, Ref<UniformBuffer> uniformBuffer);

		void SetInput(std::string_view name, Ref<StorageBufferSet> storageBufferSet);
		void SetInput(std::string_view name, Ref<StorageBuffer> storageBuffer);

		void SetInput(std::string_view name, Ref<Texture2D> texture);
		void SetInput(std::string_view name, Ref<TextureCube> textureCube, uint32_t arrayIndex = 0);
		void SetInput(std::string_view name, Ref<Image2D> image);
		void SetInput(std::string_view name, Ref<Sampler> sampler);
		void SetInput(std::string_view name, Ref<RHIAccelerationStructure> accelerationStructure);

		Ref<Image2D> GetOutput(uint32_t index);
		Ref<Image2D> GetDepthOutput();
		bool HasDescriptorSets() const;
		uint32_t GetDescriptorSetCount() const { return m_DescriptorSetManager.GetDescriptorSetCount(); }
		uint32_t GetFirstSetIndex() const;

		bool Validate();
		void Bake();
		void Prepare();
		// Called by the Renderer after this pass's shader is recompiled in
		// place; re-bakes the descriptor sets against the new binding layouts.
		void OnShaderReloaded();

		BoundDescriptorSet GetDescriptorSet(uint32_t frameIndex, uint32_t set) const
		{
			if (set == BindlessTextureTable::DescriptorSet)
				return m_BindlessTextures ? m_BindlessTextures->RT_GetDescriptorSet(frameIndex) : BoundDescriptorSet{};
			return m_DescriptorSetManager.GetDescriptorSet(frameIndex, set);
		}
		// The table this pass's shader reads through BindlessTextureTable::DescriptorSet (ray-traced passes read material textures).
		void SetBindlessTextures(Ref<BindlessTextureTable> table) { m_BindlessTextures = std::move(table); }
		bool ManagesDescriptorSet(uint32_t set) const { return m_DescriptorSetManager.ManagesSet(set); }

		virtual Ref<PipelineCompute> GetPipeline() const;

		bool IsInputValid(std::string_view name) const;
		const RenderInputDeclaration* GetInputDeclaration(std::string_view name) const;
	public:
		ComputePass(const ComputePassSpecification& spec);
		virtual ~ComputePass() = default;
	private:
		bool IsInvalidated(uint32_t set, uint32_t binding) const;
	private:
		ComputePassSpecification m_Specification;
		DescriptorSetManager m_DescriptorSetManager;
		Ref<BindlessTextureTable> m_BindlessTextures;
	};

}
