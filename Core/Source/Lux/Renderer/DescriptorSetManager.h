// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Renderer/UniformBufferSet.h"
#include "Lux/Renderer/StorageBufferSet.h"
#include "Lux/Renderer/Image.h"
#include "Lux/Renderer/RendererConfig.h"
#include "Lux/Renderer/Texture.h"

#include "Lux/Renderer/RHI/RHIShader.h"
#include "Lux/Renderer/RHI/RHIAccelerationStructure.h"
#include "Lux/Renderer/RHI/DescriptorSetGroup.h"

#include <set>
#include <vector>

namespace Lux {

	// TODO(Yan):
	// - Maybe rename from RenderPassXXX to DescriptorXXX or something more
	//   generic, because these are also used for compute & materials

	struct RenderPassInput
	{
		using InputArray = std::vector<Ref<RefCounted>>;

		RenderResourceType Type = RenderResourceType::None;
		bool IsWriteable = false;
		InputArray Input;

		RenderPassInput() = default;

		RenderPassInput(Ref<UniformBuffer> uniformBuffer)
			: Type(RenderResourceType::UniformBuffer), Input(InputArray{ uniformBuffer })
		{
		}

		RenderPassInput(Ref<UniformBufferSet> uniformBufferSet)
			: Type(RenderResourceType::UniformBufferSet), Input(InputArray{ uniformBufferSet })
		{
		}

		RenderPassInput(Ref<StorageBuffer> storageBuffer)
			: Type(RenderResourceType::StorageBuffer), Input(InputArray{ storageBuffer })
		{
		}

		RenderPassInput(Ref<StorageBufferSet> storageBufferSet)
			: Type(RenderResourceType::StorageBufferSet), Input(InputArray{ storageBufferSet })
		{
		}

		RenderPassInput(Ref<Texture2D> texture)
			: Type(RenderResourceType::Texture2D), Input(InputArray{ texture })
		{
		}

		RenderPassInput(Ref<TextureCube> texture)
			: Type(RenderResourceType::TextureCube), Input(InputArray{ texture })
		{
		}

		RenderPassInput(Ref<Image2D> image)
			: Type(RenderResourceType::Image2D), Input(InputArray{ image })
		{
		}

		void Set(Ref<UniformBuffer> uniformBuffer, uint32_t arrayIndex = 0)
		{
			Type = RenderResourceType::UniformBuffer;
			EnsureSize(arrayIndex);
			Input[arrayIndex] = uniformBuffer;
		}

		void Set(Ref<UniformBufferSet> uniformBufferSet, uint32_t arrayIndex = 0)
		{
			Type = RenderResourceType::UniformBufferSet;
			EnsureSize(arrayIndex);
			Input[arrayIndex] = uniformBufferSet;
		}

		void Set(Ref<StorageBuffer> storageBuffer, uint32_t arrayIndex = 0)
		{
			Type = RenderResourceType::StorageBuffer;
			EnsureSize(arrayIndex);
			Input[arrayIndex] = storageBuffer;
		}

		void Set(Ref<StorageBufferSet> storageBufferSet, uint32_t arrayIndex = 0)
		{
			Type = RenderResourceType::StorageBufferSet;
			EnsureSize(arrayIndex);
			Input[arrayIndex] = storageBufferSet;
		}

		void Set(Ref<Texture2D> texture, uint32_t arrayIndex = 0)
		{
			Type = RenderResourceType::Texture2D;
			EnsureSize(arrayIndex);
			Input[arrayIndex] = texture;
		}

		void Set(Ref<TextureCube> texture, uint32_t arrayIndex = 0)
		{
			Type = RenderResourceType::TextureCube;
			EnsureSize(arrayIndex);
			Input[arrayIndex] = texture;
		}

		void Set(Ref<Image2D> image, uint32_t arrayIndex = 0)
		{
			Type = RenderResourceType::Image2D;
			EnsureSize(arrayIndex);
			Input[arrayIndex] = image;
		}

		void Set(Ref<ImageView> image, uint32_t arrayIndex = 0)
		{
			Type = RenderResourceType::Image2D;
			EnsureSize(arrayIndex);
			Input[arrayIndex] = image;
		}

		void Set(Ref<Sampler> sampler, uint32_t arrayIndex = 0)
		{
			Type = RenderResourceType::Sampler;
			EnsureSize(arrayIndex);
			Input[arrayIndex] = sampler;
		}

		void Set(Ref<RHIAccelerationStructure> accelerationStructure, uint32_t arrayIndex = 0)
		{
			Type = RenderResourceType::AccelerationStructure;
			EnsureSize(arrayIndex);
			Input[arrayIndex] = accelerationStructure;
		}

	private:
		void EnsureSize(uint32_t arrayIndex)
		{
			if (Input.size() <= arrayIndex)
				Input.resize((size_t)arrayIndex + 1);
		}

	};

	inline bool IsCompatibleInput(RenderResourceType inputResource, RenderInputType inputType)
	{
		switch (inputType)
		{
			case RenderInputType::ImageSampler:
			{
				return inputResource == RenderResourceType::Sampler;
			}
			case RenderInputType::ImageSampler2D:
			{
				return inputResource == RenderResourceType::Texture2D || inputResource == RenderResourceType::Image2D;
			}
			case RenderInputType::ImageSampler3D:
			{
				// Lux currently represents both sampled cubemaps and sampled 3D
				// volume textures with ImageSampler3D reflection metadata.
				return inputResource == RenderResourceType::TextureCube || inputResource == RenderResourceType::Image2D;
			}
			case RenderInputType::ImageSampler3DVolume:
			{
				// True 3D volume sampled texture (distinct from cubemap).
				return inputResource == RenderResourceType::Image2D;
			}
			case RenderInputType::StorageImage2D:
			{
				// Cube maps are written as image2DArray: a cube's storage view is a 2D array (NRI has
				// no storage cube view), and Vulkan requires the shader image to match the view.
				return inputResource == RenderResourceType::Image2D || inputResource == RenderResourceType::TextureCube;
			}
			case RenderInputType::StorageImage3D:
			{
				// Image2D is also valid here because ImageView can reference a cubemap subresource
				return inputResource == RenderResourceType::TextureCube || inputResource == RenderResourceType::Image2D;
			}
			case RenderInputType::StorageImage3DVolume:
			{
				// True 3D volume storage image (UAV).
				return inputResource == RenderResourceType::Image2D;
			}
			case RenderInputType::UniformBuffer:
			{
				return inputResource == RenderResourceType::UniformBuffer || inputResource == RenderResourceType::UniformBufferSet;
			}
			case RenderInputType::StorageBuffer:
			{
				return inputResource == RenderResourceType::StorageBuffer || inputResource == RenderResourceType::StorageBufferSet;
			}
			case RenderInputType::AccelerationStructure:
			{
				return inputResource == RenderResourceType::AccelerationStructure;
			}
		}
		return false;
	}

	struct DescriptorSetManagerSpecification
	{
		Ref<RHIShader> Shader;
		std::string DebugName;

		// Which descriptor sets should be managed
		uint32_t StartSet = 0, EndSet = 3;

		bool IsDynamic = true; // Automatically check resources for change
	};

	struct DescriptorSetManager
	{
		enum class State
		{
			None = 0,
			Pending = 1,
			Ready = 2
		};

		//
		// Input Resources (map of set->binding->resource)
		// 
		// Invalidated input resources will attempt to be assigned on Renderer::BeginRenderPass
		// This is useful for resources that may not exist at RenderPass creation but will be
		// present during actual rendering
		std::map<uint32_t, std::map<uint32_t, RenderPassInput>> InputResources;
		std::map<uint32_t, std::map<uint32_t, RenderPassInput>> InvalidatedInputResources;
		std::map<std::string, RenderInputDeclaration> InputDeclarations;

		DescriptorSetManager() = default;
		DescriptorSetManager(const DescriptorSetManager& other);
		DescriptorSetManager(const DescriptorSetManagerSpecification& specification);
		static DescriptorSetManager Copy(const DescriptorSetManager& other);

		void SetInput(std::string_view name, Ref<UniformBufferSet> uniformBufferSet);
		// Pass initialization: retain a binding that some shader permutations omit. Shader reload
		// reapplies it before baking if the new reflection declares it. No GPU work here.
		void SetOptionalInput(std::string_view name, Ref<UniformBufferSet> uniformBufferSet);
		void SetInput(std::string_view name, Ref<UniformBuffer> uniformBuffer);
		void SetInput(std::string_view name, Ref<StorageBufferSet> storageBufferSet);
		void SetInput(std::string_view name, Ref<StorageBuffer> storageBuffer);
		void SetInput(std::string_view name, Ref<Texture2D> texture, uint32_t arrayIndex = 0);
		void SetInput(std::string_view name, Ref<TextureCube> textureCube, uint32_t arrayIndex = 0);
		void SetInput(std::string_view name, Ref<Image2D> image, uint32_t arrayIndex = 0);
		void SetInput(std::string_view name, Ref<ImageView> image, uint32_t arrayIndex = 0);
		void SetInput(std::string_view name, Ref<Sampler> sampler);
		void SetInput(std::string_view name, Ref<RHIAccelerationStructure> accelerationStructure);

		template<typename T>
		Ref<T> GetInput(std::string_view name)
		{
			const RenderInputDeclaration* decl = GetInputDeclaration(name);
			if (decl)
			{
				auto setIt = InputResources.find(decl->Set);
				if (setIt != InputResources.end())
				{
					auto resourceIt = setIt->second.find(decl->Binding);
					if (resourceIt != setIt->second.end())
						return resourceIt->second.Input[0].As<T>();
				}
			}
			return nullptr;
		}

		bool IsInvalidated(uint32_t set, uint32_t binding) const;
		bool Validate();
		void Bake();
		// Rebuilds the descriptor sets of a single descriptor-set index across all
		// frames in flight (granular alternative to a full Bake): a new group, written
		// from the inputs. The previous group is released, not rewritten, because a
		// frame in flight may still read it (the inputs can change several times per frame).
		void BakeSet(uint32_t set);
		// Rebuilds declarations, input maps and descriptor sets from the shader's
		// current reflection after an in-place shader recompile, preserving
		// previously bound inputs by name. Without this, baked sets keep
		// referencing the pipeline layout the recompile released.
		void OnShaderReloaded();

		std::set<uint32_t> HasBufferSets() const;
		void InvalidateAndUpdate();

		bool HasDescriptorSets() const;
		// The descriptor sets built, every frame's counted (memory statistics).
		uint32_t GetDescriptorSetCount() const;
		uint32_t GetFirstSetIndex() const;
		// The NRI descriptor set of set number `set` for `frameIndex`, with what it accesses. Empty when
		// the shader declares nothing in that set or NRI failed to build it.
		BoundDescriptorSet GetDescriptorSet(uint32_t frameIndex, uint32_t set) const;
		// True when set number `set` is this manager's to build (it has inputs there), so an empty
		// GetDescriptorSet means the build failed rather than that the set is someone else's.
		bool ManagesSet(uint32_t set) const;
		bool IsInputValid(std::string_view name) const;
		const RenderInputDeclaration* GetInputDeclaration(std::string_view name) const;
	private:
		void Init();
	private:
		DescriptorSetManagerSpecification m_Specification;
		State m_State = State::None;
		// Set while OnShaderReloaded rebakes: a validation failure there is expected (see the comment there), so it is not logged.
		bool m_QuietValidation = false;
		std::map<std::string, Ref<UniformBufferSet>, std::less<>> m_OptionalUniformInputs;

		// Frame->set->binding->element: the resource each element was baked with (its NRI buffer,
		// texture or sampler descriptor; null when missing), which InvalidateAndUpdate compares with
		// the inputs' current ones. Compared, never dereferenced.
		std::vector<std::map<uint32_t, std::map<uint32_t, std::vector<const void*>>>> m_BakedResources;
		// Set number -> one set per frame in flight. Replaced, never rewritten, by each bake of the
		// set. A fixed array: a bake swaps one entry and never restructures storage.
		std::array<Ref<DescriptorSetGroup>, MaxDescriptorSets> m_NRISets;

	};

}
