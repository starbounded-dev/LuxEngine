// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "Renderer2D.h"

#include "Lux/Asset/AssetManager.h"
#include "Lux/Renderer/Pipeline.h"
#include "Lux/Renderer/Shader.h"
#include "Lux/Renderer/Renderer.h"
#include "Lux/Renderer/RenderCommandBuffer.h"

#include <glm/gtc/matrix_transform.hpp>

#include "Lux/Renderer/UI/MSDFData.h"
#include <imgui_internal.h>


namespace Lux {

	namespace {

		const std::string k_QuadTextureArrayName = "u_Textures";
		const std::string k_FontAtlasArrayName = "u_FontAtlases";

	}

	Renderer2D::Renderer2D(const Renderer2DSpecification& specification)
		: m_Specification(specification),
		c_MaxVertices(specification.MaxQuads * 4),
		c_MaxIndices(specification.MaxQuads * 6),
		c_MaxLineVertices(specification.MaxLines * 2),
		c_MaxLineIndices(specification.MaxLines * 2)
	{
		Init();
	}

	Renderer2D::~Renderer2D()
	{
		Shutdown();
	}

	void Renderer2D::Init()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		m_RenderCommandBuffer = RenderCommandBuffer::Create(0, "Renderer2D");

		m_UBSCamera = UniformBufferSet::Create(sizeof(UBCamera));

		m_MemoryStats.TotalAllocated = 0;

		uint32_t framesInFlight = Renderer::GetConfig().FramesInFlight;

		FramebufferSpecification framebufferSpec;
		framebufferSpec.Attachments = { ImageFormat::RGBA32F, ImageFormat::Depth };
		framebufferSpec.Samples = 1;
		framebufferSpec.ClearColorOnLoad = false;
		framebufferSpec.ClearColor = { 0.1f, 0.5f, 0.5f, 1.0f };
		framebufferSpec.DebugName = "Renderer2D Framebuffer";

		Ref<Framebuffer> framebuffer = Framebuffer::Create(framebufferSpec);

		{
			PipelineSpecification pipelineSpecification;
			pipelineSpecification.DebugName = "Renderer2D-Quad";
			pipelineSpecification.Shader = Renderer::GetShaderLibrary()->Get("Renderer2D");
			pipelineSpecification.TargetFramebuffer = framebuffer;
			pipelineSpecification.BackfaceCulling = false;
			pipelineSpecification.DepthWrite = false;
			pipelineSpecification.Layout = {
				{ ShaderDataType::Float3, "a_Position" },
				{ ShaderDataType::Float4, "a_Color" },
				{ ShaderDataType::Float2, "a_TexCoord" },
				{ ShaderDataType::Float, "a_TexIndex" },
				{ ShaderDataType::Float, "a_TilingFactor" }
			};

			RenderPassSpecification quadSpec;
			quadSpec.DebugName = "Renderer2D-Quad";
			quadSpec.Pipeline = Pipeline::Create(pipelineSpecification);
			m_QuadPass = RenderPass::Create(quadSpec);
			m_QuadPass->SetInput("Camera", m_UBSCamera);
			SetGlassMaskInput(m_QuadPass, m_GlassMask);
			LUX_CORE_VERIFY(m_QuadPass->Validate());
			m_QuadPass->Bake();

			m_QuadVertexBuffers.resize(1);
			m_QuadVertexBufferBases.resize(1);
			m_QuadVertexBufferPtr.resize(1);

			m_QuadVertexBuffers[0].resize(framesInFlight);
			m_QuadVertexBufferBases[0].resize(framesInFlight);
			for (uint32_t i = 0; i < framesInFlight; i++)
			{
				uint64_t allocationSize = c_MaxVertices * sizeof(QuadVertex);
				m_QuadVertexBuffers[0][i] = VertexBuffer::Create(allocationSize);
				m_MemoryStats.TotalAllocated += allocationSize;
				m_QuadVertexBufferBases[0][i] = lnew QuadVertex[c_MaxVertices];
			}

			uint32_t* quadIndices = lnew uint32_t[c_MaxIndices];

			uint32_t offset = 0;
			for (uint32_t i = 0; i < c_MaxIndices; i += 6)
			{
				quadIndices[i + 0] = offset + 0;
				quadIndices[i + 1] = offset + 1;
				quadIndices[i + 2] = offset + 2;

				quadIndices[i + 3] = offset + 2;
				quadIndices[i + 4] = offset + 3;
				quadIndices[i + 5] = offset + 0;

				offset += 4;
			}

			{
				uint64_t allocationSize = c_MaxIndices * sizeof(uint32_t);
				m_QuadIndexBuffer = IndexBuffer::Create(Buffer(quadIndices, allocationSize));
				m_MemoryStats.TotalAllocated += allocationSize;
			}
			ldelete[] quadIndices;
		}

		m_WhiteTexture = Renderer::GetWhiteTexture();

		m_QuadVertexPositions[0] = { -0.5f, -0.5f, 0.0f, 1.0f };
		m_QuadVertexPositions[1] = { -0.5f,  0.5f, 0.0f, 1.0f };
		m_QuadVertexPositions[2] = { 0.5f,  0.5f, 0.0f, 1.0f };
		m_QuadVertexPositions[3] = { 0.5f, -0.5f, 0.0f, 1.0f };

		// Lines
		{
			PipelineSpecification pipelineSpecification;
			pipelineSpecification.DebugName = "Renderer2D-Line";
			pipelineSpecification.Shader = Renderer::GetShaderLibrary()->Get("Renderer2D_Line");
			pipelineSpecification.TargetFramebuffer = framebuffer;
			pipelineSpecification.Topology = PrimitiveTopology::Lines;
			pipelineSpecification.LineWidth = 2.0f;
			pipelineSpecification.DepthWrite = false;
			pipelineSpecification.Layout = {
				{ ShaderDataType::Float3, "a_Position" },
				{ ShaderDataType::Float4, "a_Color" }
			};

			{
				RenderPassSpecification lineSpec;
				lineSpec.DebugName = "Renderer2D-Line";
				lineSpec.Pipeline = Pipeline::Create(pipelineSpecification);
				m_LinePass = RenderPass::Create(lineSpec);
				m_LinePass->SetInput("Camera", m_UBSCamera);
				LUX_CORE_VERIFY(m_LinePass->Validate());
				m_LinePass->Bake();
			}

			{
				pipelineSpecification.DebugName = "Renderer2D-LineOnTop";
				pipelineSpecification.DepthTest = false;
				RenderPassSpecification lineSpec;
				lineSpec.DebugName = "Renderer2D-LineOnTop";
				lineSpec.Pipeline = Pipeline::Create(pipelineSpecification);
				m_LineOnTopPass = RenderPass::Create(lineSpec);
				m_LineOnTopPass->SetInput("Camera", m_UBSCamera);
				LUX_CORE_VERIFY(m_LineOnTopPass->Validate());
				m_LineOnTopPass->Bake();
			}

			m_LineVertexBuffers.resize(1);
			m_LineOnTopVertexBuffers.resize(1);
			m_LineVertexBufferBases.resize(1);
			m_LineOnTopVertexBufferBases.resize(1);
			m_LineVertexBufferPtr.resize(1);
			m_LineOnTopVertexBufferPtr.resize(1);

			m_LineVertexBuffers[0].resize(framesInFlight);
			m_LineOnTopVertexBuffers[0].resize(framesInFlight);
			m_LineVertexBufferBases[0].resize(framesInFlight);
			m_LineOnTopVertexBufferBases[0].resize(framesInFlight);
			for (uint32_t i = 0; i < framesInFlight; i++)
			{
				uint64_t allocationSize = c_MaxLineVertices * sizeof(LineVertex);
				m_LineVertexBuffers[0][i] = VertexBuffer::Create(allocationSize);
				m_LineOnTopVertexBuffers[0][i] = VertexBuffer::Create(allocationSize);
				m_MemoryStats.TotalAllocated += allocationSize + allocationSize;
				m_LineVertexBufferBases[0][i] = lnew LineVertex[c_MaxLineVertices];
				m_LineOnTopVertexBufferBases[0][i] = lnew LineVertex[c_MaxLineVertices];
			}

			uint32_t* lineIndices = lnew uint32_t[c_MaxLineIndices];
			for (uint32_t i = 0; i < c_MaxLineIndices; i++)
				lineIndices[i] = i;

			{
				uint64_t allocationSize = c_MaxLineIndices * sizeof(uint32_t);
				m_LineIndexBuffer = IndexBuffer::Create(Buffer(lineIndices, allocationSize));
				m_LineOnTopIndexBuffer = IndexBuffer::Create(Buffer(lineIndices, allocationSize));
				m_MemoryStats.TotalAllocated += allocationSize + allocationSize;
			}
			ldelete[] lineIndices;
		}

		// Text
		{
			PipelineSpecification pipelineSpecification;
			pipelineSpecification.DebugName = "Renderer2D-Text";
			pipelineSpecification.Shader = Renderer::GetShaderLibrary()->Get("Renderer2D_Text");
			pipelineSpecification.TargetFramebuffer = framebuffer;
			pipelineSpecification.BackfaceCulling = false;
			pipelineSpecification.DepthWrite = false;
			pipelineSpecification.Layout = {
				{ ShaderDataType::Float3, "a_Position" },
				{ ShaderDataType::Float4, "a_Color" },
				{ ShaderDataType::Float2, "a_TexCoord" },
				{ ShaderDataType::Float, "a_TexIndex" }
			};

			RenderPassSpecification textSpec;
			textSpec.DebugName = "Renderer2D-Text";
			textSpec.Pipeline = Pipeline::Create(pipelineSpecification);
			m_TextPass = RenderPass::Create(textSpec);
			m_TextPass->SetInput("Camera", m_UBSCamera);
			SetGlassMaskInput(m_TextPass, m_GlassMask);
			LUX_CORE_VERIFY(m_TextPass->Validate());
			m_TextPass->Bake();

			m_TextMaterial = Material::Create(pipelineSpecification.Shader);

			m_TextVertexBuffers.resize(1);
			m_TextVertexBufferBases.resize(1);
			m_TextVertexBufferPtr.resize(1);

			m_TextVertexBuffers[0].resize(framesInFlight);
			m_TextVertexBufferBases[0].resize(framesInFlight);
			for (uint32_t i = 0; i < framesInFlight; i++)
			{
				uint64_t allocationSize = c_MaxVertices * sizeof(TextVertex);
				m_TextVertexBuffers[0][i] = VertexBuffer::Create(allocationSize);
				m_MemoryStats.TotalAllocated += allocationSize;
				m_TextVertexBufferBases[0][i] = lnew TextVertex[c_MaxVertices];
			}

			uint32_t* textQuadIndices = lnew uint32_t[c_MaxIndices];

			uint32_t offset = 0;
			for (uint32_t i = 0; i < c_MaxIndices; i += 6)
			{
				textQuadIndices[i + 0] = offset + 0;
				textQuadIndices[i + 1] = offset + 1;
				textQuadIndices[i + 2] = offset + 2;

				textQuadIndices[i + 3] = offset + 2;
				textQuadIndices[i + 4] = offset + 3;
				textQuadIndices[i + 5] = offset + 0;

				offset += 4;
			}

			{
				uint64_t allocationSize = c_MaxIndices * sizeof(uint32_t);
				m_TextIndexBuffer = IndexBuffer::Create(Buffer(textQuadIndices, allocationSize));
				m_MemoryStats.TotalAllocated += allocationSize;
			}
			ldelete[] textQuadIndices;
		}

		// Circles
		{
			PipelineSpecification pipelineSpecification;
			pipelineSpecification.DebugName = "Renderer2D-Circle";
			pipelineSpecification.Shader = Renderer::GetShaderLibrary()->Get("Renderer2D_Circle");
			pipelineSpecification.BackfaceCulling = false;
			pipelineSpecification.TargetFramebuffer = framebuffer;
			pipelineSpecification.DepthWrite = false;
			pipelineSpecification.Layout = {
				{ ShaderDataType::Float3, "a_WorldPosition" },
				{ ShaderDataType::Float,  "a_Thickness" },
				{ ShaderDataType::Float2, "a_LocalPosition" },
				{ ShaderDataType::Float4, "a_Color" },
				{ ShaderDataType::Float,  "a_Fade" }
			};

			RenderPassSpecification circleSpec;
			circleSpec.DebugName = "Renderer2D-Circle";
			circleSpec.Pipeline = Pipeline::Create(pipelineSpecification);
			m_CirclePass = RenderPass::Create(circleSpec);
			m_CirclePass->SetInput("Camera", m_UBSCamera);
			SetGlassMaskInput(m_CirclePass, m_GlassMask);
			LUX_CORE_VERIFY(m_CirclePass->Validate());
			m_CirclePass->Bake();

			m_CirclePipeline = m_CirclePass->GetPipeline();
			m_CircleMaterial = Material::Create(pipelineSpecification.Shader, "CircleMaterial");

			m_CircleVertexBuffers.resize(1);
			m_CircleVertexBufferBases.resize(1);
			m_CircleVertexBufferPtr.resize(1);

			m_CircleVertexBuffers[0].resize(framesInFlight);
			m_CircleVertexBufferBases[0].resize(framesInFlight);
			for (uint32_t i = 0; i < framesInFlight; i++)
			{
				uint64_t allocationSize = c_MaxVertices * sizeof(CircleVertex);
				m_CircleVertexBuffers[0][i] = VertexBuffer::Create(allocationSize);
				m_MemoryStats.TotalAllocated += allocationSize;
				m_CircleVertexBufferBases[0][i] = lnew CircleVertex[c_MaxVertices];
			}
		}

		m_QuadMaterial = Material::Create(m_QuadPass->GetPipeline()->GetShader(), "QuadMaterial");
		m_LineMaterial = Material::Create(m_LinePass->GetPipeline()->GetShader(), "LineMaterial");
	}

	void Renderer2D::Shutdown()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		for (auto buffers : m_QuadVertexBufferBases)
		{
			for (auto buffer : buffers)
				ldelete[] buffer;
		}

		for (auto buffers : m_TextVertexBufferBases)
		{
			for (auto buffer : buffers)
				ldelete[] buffer;
		}

		for (auto buffers : m_LineVertexBufferBases)
		{
			for (auto buffer : buffers)
				ldelete[] buffer;
		}

		for (auto buffers : m_LineOnTopVertexBufferBases)
		{
			for (auto buffer : buffers)
				ldelete[] buffer;
		}

		for (auto buffers : m_CircleVertexBufferBases)
		{
			for (auto buffer : buffers)
				ldelete[] buffer;
		}
	}

	void Renderer2D::BeginScene(const glm::mat4& viewProj, const glm::mat4& view, bool depthTest)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		uint32_t frameIndex = Renderer::GetCurrentFrameIndex();

		const bool updatedAnyShaders = Renderer::UpdateDirtyShaders();
		if (updatedAnyShaders)
		{
			// Update materials that aren't set on use.
		}
		m_CameraViewProj = viewProj;
		m_CameraView = view;
		m_DepthTest = depthTest;

		m_RenderCommandBuffer->Begin();

		Renderer::Submit([ubsCamera = m_UBSCamera, viewProj, cmd = m_RenderCommandBuffer]() mutable
			{
				uint32_t bufferIndex = Renderer::RT_GetCurrentFrameIndex();
				ubsCamera->RT_Get()->RT_SetData(cmd, &viewProj, sizeof(UBCamera));
			});

		m_RenderCommandBuffer->End();
		m_RenderCommandBuffer->Submit();

		LUX_CORE_TRACE_TAG("Renderer", "Renderer2D::BeginScene frame {}", frameIndex);

		// FIX: Reset ALL write indices every frame so EndScene loops are bounded correctly
		m_QuadIndexCount = 0;
		m_QuadBufferWriteIndex = 0;
		for (uint32_t i = 0; i < m_QuadVertexBufferPtr.size(); i++)
			m_QuadVertexBufferPtr[i] = m_QuadVertexBufferBases[i][frameIndex];

		m_TextIndexCount = 0;
		m_TextBufferWriteIndex = 0;
		for (uint32_t i = 0; i < m_TextVertexBufferPtr.size(); i++)
			m_TextVertexBufferPtr[i] = m_TextVertexBufferBases[i][frameIndex];

		m_LineIndexCount = 0;
		m_LineBufferWriteIndex = 0;
		for (uint32_t i = 0; i < m_LineVertexBufferPtr.size(); i++)
			m_LineVertexBufferPtr[i] = m_LineVertexBufferBases[i][frameIndex];

		m_LineOnTopIndexCount = 0;
		m_LineOnTopBufferWriteIndex = 0;
		for (uint32_t i = 0; i < m_LineOnTopVertexBufferPtr.size(); i++)
			m_LineOnTopVertexBufferPtr[i] = m_LineOnTopVertexBufferBases[i][frameIndex];

		m_CircleIndexCount = 0;
		m_CircleBufferWriteIndex = 0;
		for (uint32_t i = 0; i < m_CircleVertexBufferPtr.size(); i++)
			m_CircleVertexBufferPtr[i] = m_CircleVertexBufferBases[i][frameIndex];

		m_QuadTextureSlots.clear();
		m_FontTextureSlots.clear();
		m_CustomDraws.clear();
	}

	void Renderer2D::DrawCustom(CustomDraw draw)
	{
		m_CustomDraws.emplace_back(m_QuadIndexCount, std::move(draw));
	}

	void Renderer2D::EndScene()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		uint32_t frameIndex = Renderer::GetCurrentFrameIndex();

		m_RenderCommandBuffer->Begin();

		LUX_CORE_TRACE_TAG("Renderer", "Renderer2D::EndScene frame {}", frameIndex);
		uint32_t dataSize = 0;

		// Quads, with the custom draws where they were asked for.
		size_t nextCustom = 0;
		const auto runCustomDraws = [&](uint32_t upTo)
		{
			while (nextCustom < m_CustomDraws.size() && m_CustomDraws[nextCustom].first <= upTo)
				m_CustomDraws[nextCustom++].second(m_RenderCommandBuffer);
		};
		for (uint32_t i = 0; i <= m_QuadBufferWriteIndex; i++)
		{
			dataSize = (uint32_t)((uint8_t*)m_QuadVertexBufferPtr[i] - (uint8_t*)m_QuadVertexBufferBases[i][frameIndex]);
			if (dataSize)
			{
				// Counted from the data: a chunk can end early when its texture table fills.
				const uint32_t indexCount = dataSize / (4 * sizeof(QuadVertex)) * 6;
				m_QuadVertexBuffers[i][frameIndex]->SetData(m_QuadVertexBufferBases[i][frameIndex], dataSize);
				SubmitTextureSlots(m_QuadMaterial, k_QuadTextureArrayName, i < m_QuadTextureSlots.size() ? &m_QuadTextureSlots[i] : nullptr);

				const uint32_t chunkStart = i * c_MaxIndices;
				for (uint32_t drawn = 0; drawn < indexCount;)
				{
					runCustomDraws(chunkStart + drawn);
					const uint32_t end = nextCustom < m_CustomDraws.size() ? std::min(indexCount, m_CustomDraws[nextCustom].first - chunkStart) : indexCount;
					Renderer::BeginRenderPass(m_RenderCommandBuffer, m_QuadPass);
					Renderer::RenderGeometry(m_RenderCommandBuffer, m_QuadPass->GetPipeline(), m_QuadMaterial, m_QuadVertexBuffers[i][frameIndex], m_QuadIndexBuffer, glm::mat4(1.0f), end - drawn, drawn);
					Renderer::EndRenderPass(m_RenderCommandBuffer);
					m_DrawStats.DrawCalls++;
					drawn = end;
				}

				m_MemoryStats.Used += dataSize;
			}
		}
		runCustomDraws(UINT32_MAX);
		m_CustomDraws.clear(); // they hold references to their caller

		// Render text
		for (uint32_t i = 0; i <= m_TextBufferWriteIndex; i++)
		{
			dataSize = (uint32_t)((uint8_t*)m_TextVertexBufferPtr[i] - (uint8_t*)m_TextVertexBufferBases[i][frameIndex]);
			if (dataSize)
			{
				// Counted from the data: a chunk can end early when its atlas table fills.
				const uint32_t indexCount = dataSize / (4 * sizeof(TextVertex)) * 6;
				m_TextVertexBuffers[i][frameIndex]->SetData(m_TextVertexBufferBases[i][frameIndex], dataSize);
				SubmitTextureSlots(m_TextMaterial, k_FontAtlasArrayName, i < m_FontTextureSlots.size() ? &m_FontTextureSlots[i] : nullptr);

				Renderer::BeginRenderPass(m_RenderCommandBuffer, m_TextPass);
				Renderer::RenderGeometry(m_RenderCommandBuffer, m_TextPass->GetSpecification().Pipeline, m_TextMaterial, m_TextVertexBuffers[i][frameIndex], m_TextIndexBuffer, glm::mat4(1.0f), indexCount);
				Renderer::EndRenderPass(m_RenderCommandBuffer);

				m_DrawStats.DrawCalls++;
				m_MemoryStats.Used += dataSize;
			}
		}

		// Filled circles
		for (uint32_t i = 0; i <= m_CircleBufferWriteIndex; i++)
		{
			dataSize = (uint32_t)((uint8_t*)m_CircleVertexBufferPtr[i] - (uint8_t*)m_CircleVertexBufferBases[i][frameIndex]);
			if (dataSize)
			{
				uint32_t indexCount = i == m_CircleBufferWriteIndex ? m_CircleIndexCount - (c_MaxIndices * i) : c_MaxIndices;
				m_CircleVertexBuffers[i][frameIndex]->SetData(m_CircleVertexBufferBases[i][frameIndex], dataSize);

				Renderer::BeginRenderPass(m_RenderCommandBuffer, m_CirclePass);
				Renderer::RenderGeometry(m_RenderCommandBuffer, m_CirclePass->GetPipeline(), m_CircleMaterial, m_CircleVertexBuffers[i][frameIndex], m_QuadIndexBuffer, glm::mat4(1.0f), indexCount);
				Renderer::EndRenderPass(m_RenderCommandBuffer);

				m_DrawStats.DrawCalls++;
				m_MemoryStats.Used += dataSize;
			}
		}

		// Lines (depth-tested)
		for (uint32_t i = 0; i <= m_LineBufferWriteIndex; i++)
		{
			dataSize = (uint32_t)((uint8_t*)m_LineVertexBufferPtr[i] - (uint8_t*)m_LineVertexBufferBases[i][frameIndex]);
			if (dataSize)
			{
				uint32_t indexCount = i == m_LineBufferWriteIndex ? m_LineIndexCount - (c_MaxLineIndices * i) : c_MaxLineIndices;
				m_LineVertexBuffers[i][frameIndex]->SetData(m_LineVertexBufferBases[i][frameIndex], dataSize);

				Renderer::BeginRenderPass(m_RenderCommandBuffer, m_LinePass);
				Renderer::RenderGeometry(m_RenderCommandBuffer, m_LinePass->GetSpecification().Pipeline, m_LineMaterial, m_LineVertexBuffers[i][frameIndex], m_LineIndexBuffer, glm::mat4(1.0f), indexCount);
				Renderer::EndRenderPass(m_RenderCommandBuffer);

				m_DrawStats.DrawCalls++;
				m_MemoryStats.Used += dataSize;
			}
		}

		// Lines on top (no depth test)
		for (uint32_t i = 0; i <= m_LineOnTopBufferWriteIndex; i++)
		{
			dataSize = (uint32_t)((uint8_t*)m_LineOnTopVertexBufferPtr[i] - (uint8_t*)m_LineOnTopVertexBufferBases[i][frameIndex]);
			if (dataSize)
			{
				uint32_t indexCount = i == m_LineOnTopBufferWriteIndex ? m_LineOnTopIndexCount - (c_MaxLineIndices * i) : c_MaxLineIndices;
				m_LineOnTopVertexBuffers[i][frameIndex]->SetData(m_LineOnTopVertexBufferBases[i][frameIndex], dataSize);

				Renderer::BeginRenderPass(m_RenderCommandBuffer, m_LineOnTopPass);
				Renderer::RenderGeometry(m_RenderCommandBuffer, m_LineOnTopPass->GetSpecification().Pipeline, m_LineMaterial, m_LineOnTopVertexBuffers[i][frameIndex], m_LineOnTopIndexBuffer, glm::mat4(1.0f), indexCount);
				Renderer::EndRenderPass(m_RenderCommandBuffer);

				m_DrawStats.DrawCalls++;
				m_MemoryStats.Used += dataSize;
			}
		}

		m_RenderCommandBuffer->End();
		m_RenderCommandBuffer->Submit();
	}

	void Renderer2D::Flush()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		// TODO(Yan)
	}

	float Renderer2D::AcquireTextureSlot(std::vector<TextureSlotTable>& tables, uint32_t& indexCount, uint32_t firstSlot, const Ref<Texture2D>& texture)
	{
		auto tableForChunk = [&](uint32_t chunk) -> TextureSlotTable&
		{
			while (tables.size() <= chunk)
				tables.emplace_back().Next = firstSlot;
			return tables[chunk];
		};

		uint32_t chunk = indexCount / c_MaxIndices;
		TextureSlotTable* table = &tableForChunk(chunk);
		const uint64_t hash = texture->GetHash();
		for (uint32_t slot = firstSlot; slot < table->Next; slot++)
		{
			if (table->Slots[slot]->GetHash() == hash)
				return static_cast<float>(slot);
		}

		if (table->Next == MaxTextureSlots)
		{
			// This chunk's draw already binds a full table: the primitive goes to the next chunk.
			chunk++;
			indexCount = chunk * c_MaxIndices;
			table = &tableForChunk(chunk);
		}

		table->Slots[table->Next] = texture;
		return static_cast<float>(table->Next++);
	}

	void Renderer2D::SubmitTextureSlots(const Ref<Material>& material, const std::string& arrayName, const TextureSlotTable* table)
	{
		std::array<Ref<Texture2D>, MaxTextureSlots> textures;
		for (uint32_t slot = 0; slot < MaxTextureSlots; slot++)
			textures[slot] = table && table->Slots[slot] ? table->Slots[slot] : m_WhiteTexture;

		Renderer::Submit([material = Ref<Material>(material), &arrayName, textures]() mutable
			{
				for (uint32_t slot = 0; slot < MaxTextureSlots; slot++)
					material->Set(arrayName, textures[slot], slot);
			});
	}

	Ref<RenderPass> Renderer2D::GetTargetRenderPass()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		return m_QuadPass;
	}

	void Renderer2D::SetTargetFramebuffer(Ref<Framebuffer> framebuffer)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		if (!framebuffer)
			return;

		const bool recreatePipelines = framebuffer != m_QuadPass->GetTargetFramebuffer() || m_PipelineDepthTest != m_DepthTest;
		if (recreatePipelines)
		{
			{
				PipelineSpecification pipelineSpec = m_QuadPass->GetSpecification().Pipeline->GetSpecification();
				pipelineSpec.TargetFramebuffer = framebuffer;
				pipelineSpec.DepthTest = m_DepthTest;
				pipelineSpec.DepthWrite = false;
				RenderPassSpecification& renderpassSpec = m_QuadPass->GetSpecification();
				renderpassSpec.Pipeline = Pipeline::Create(pipelineSpec);
				// FIX: re-validate and re-bake after pipeline recreation so descriptor sets stay consistent
				m_QuadPass->SetInput("Camera", m_UBSCamera);
				SetGlassMaskInput(m_QuadPass, m_GlassMask);
				LUX_CORE_VERIFY(m_QuadPass->Validate());
				m_QuadPass->Bake();
			}

			{
				PipelineSpecification pipelineSpec = m_LinePass->GetSpecification().Pipeline->GetSpecification();
				pipelineSpec.TargetFramebuffer = framebuffer;
				pipelineSpec.DepthTest = m_DepthTest;
				pipelineSpec.DepthWrite = false;
				pipelineSpec.LineWidth = m_LineWidth;
				RenderPassSpecification& renderpassSpec = m_LinePass->GetSpecification();
				renderpassSpec.Pipeline = Pipeline::Create(pipelineSpec);
				// FIX: re-validate and re-bake
				m_LinePass->SetInput("Camera", m_UBSCamera);
				LUX_CORE_VERIFY(m_LinePass->Validate());
				m_LinePass->Bake();
			}

			{
				PipelineSpecification pipelineSpec = m_LineOnTopPass->GetSpecification().Pipeline->GetSpecification();
				pipelineSpec.TargetFramebuffer = framebuffer;
				pipelineSpec.LineWidth = m_LineWidth;
				RenderPassSpecification& renderpassSpec = m_LineOnTopPass->GetSpecification();
				renderpassSpec.Pipeline = Pipeline::Create(pipelineSpec);
				m_LineOnTopPass->SetInput("Camera", m_UBSCamera);
				LUX_CORE_VERIFY(m_LineOnTopPass->Validate());
				m_LineOnTopPass->Bake();
			}

			{
				PipelineSpecification pipelineSpec = m_TextPass->GetSpecification().Pipeline->GetSpecification();
				pipelineSpec.TargetFramebuffer = framebuffer;
				pipelineSpec.DepthTest = m_DepthTest;
				pipelineSpec.DepthWrite = false;
				RenderPassSpecification& renderpassSpec = m_TextPass->GetSpecification();
				renderpassSpec.Pipeline = Pipeline::Create(pipelineSpec);
				// FIX: re-validate and re-bake
				m_TextPass->SetInput("Camera", m_UBSCamera);
				SetGlassMaskInput(m_TextPass, m_GlassMask);
				LUX_CORE_VERIFY(m_TextPass->Validate());
				m_TextPass->Bake();
			}

			{
				PipelineSpecification pipelineSpec = m_CirclePass->GetSpecification().Pipeline->GetSpecification();
				pipelineSpec.TargetFramebuffer = framebuffer;
				pipelineSpec.DepthTest = m_DepthTest;
				pipelineSpec.DepthWrite = false;
				RenderPassSpecification& renderpassSpec = m_CirclePass->GetSpecification();
				renderpassSpec.Pipeline = Pipeline::Create(pipelineSpec);
				m_CirclePass->SetInput("Camera", m_UBSCamera);
				SetGlassMaskInput(m_CirclePass, m_GlassMask);
				LUX_CORE_VERIFY(m_CirclePass->Validate());
				m_CirclePass->Bake();
				m_CirclePipeline = m_CirclePass->GetPipeline();
			}

			m_PipelineDepthTest = m_DepthTest;
		}
	}

	void Renderer2D::OnRecreateSwapchain()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		LUX_CORE_VERIFY(false);
	}

	void Renderer2D::AddQuadBuffer()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		uint32_t framesInFlight = Renderer::GetConfig().FramesInFlight;

		VertexBufferPerFrame& newVertexBuffer = m_QuadVertexBuffers.emplace_back();
		QuadVertexBasePerFrame& newVertexBufferBase = m_QuadVertexBufferBases.emplace_back();

		newVertexBuffer.resize(framesInFlight);
		newVertexBufferBase.resize(framesInFlight);
		for (uint32_t i = 0; i < framesInFlight; i++)
		{
			uint64_t allocationSize = c_MaxVertices * sizeof(QuadVertex);
			newVertexBuffer[i] = VertexBuffer::Create(allocationSize);
			m_MemoryStats.TotalAllocated += allocationSize;
			newVertexBufferBase[i] = lnew QuadVertex[c_MaxVertices];
		}
	}

	void Renderer2D::AddLineBuffer(const bool onTop)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		uint32_t framesInFlight = Renderer::GetConfig().FramesInFlight;

		VertexBufferPerFrame& newVertexBuffer = onTop ? m_LineOnTopVertexBuffers.emplace_back() : m_LineVertexBuffers.emplace_back();
		LineVertexBasePerFrame& newVertexBufferBase = onTop ? m_LineOnTopVertexBufferBases.emplace_back() : m_LineVertexBufferBases.emplace_back();

		newVertexBuffer.resize(framesInFlight);
		newVertexBufferBase.resize(framesInFlight);
		for (uint32_t i = 0; i < framesInFlight; i++)
		{
			uint64_t allocationSize = c_MaxLineVertices * sizeof(LineVertex);
			newVertexBuffer[i] = VertexBuffer::Create(allocationSize);
			m_MemoryStats.TotalAllocated += allocationSize;
			newVertexBufferBase[i] = lnew LineVertex[c_MaxLineVertices];
		}
	}

	void Renderer2D::AddTextBuffer()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		uint32_t framesInFlight = Renderer::GetConfig().FramesInFlight;

		VertexBufferPerFrame& newVertexBuffer = m_TextVertexBuffers.emplace_back();
		TextVertexBasePerFrame& newVertexBufferBase = m_TextVertexBufferBases.emplace_back();

		newVertexBuffer.resize(framesInFlight);
		newVertexBufferBase.resize(framesInFlight);
		for (uint32_t i = 0; i < framesInFlight; i++)
		{
			uint64_t allocationSize = c_MaxVertices * sizeof(TextVertex);
			newVertexBuffer[i] = VertexBuffer::Create(allocationSize);
			m_MemoryStats.TotalAllocated += allocationSize;
			newVertexBufferBase[i] = lnew TextVertex[c_MaxVertices];
		}
	}

	void Renderer2D::AddCircleBuffer()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		uint32_t framesInFlight = Renderer::GetConfig().FramesInFlight;

		VertexBufferPerFrame& newVertexBuffer = m_CircleVertexBuffers.emplace_back();
		CircleVertexBasePerFrame& newVertexBufferBase = m_CircleVertexBufferBases.emplace_back();

		newVertexBuffer.resize(framesInFlight);
		newVertexBufferBase.resize(framesInFlight);
		for (uint32_t i = 0; i < framesInFlight; i++)
		{
			uint64_t allocationSize = c_MaxVertices * sizeof(CircleVertex);
			newVertexBuffer[i] = VertexBuffer::Create(allocationSize);
			m_MemoryStats.TotalAllocated += allocationSize;
			newVertexBufferBase[i] = lnew CircleVertex[c_MaxVertices];
		}
	}

	Renderer2D::QuadVertex*& Renderer2D::GetWriteableQuadBuffer()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		uint32_t frameIndex = Renderer::GetCurrentFrameIndex();

		m_QuadBufferWriteIndex = m_QuadIndexCount / c_MaxIndices;
		if (m_QuadBufferWriteIndex >= m_QuadVertexBufferBases.size())
		{
			AddQuadBuffer();
			m_QuadVertexBufferPtr.emplace_back();
			m_QuadVertexBufferPtr[m_QuadBufferWriteIndex] = m_QuadVertexBufferBases[m_QuadBufferWriteIndex][frameIndex];
		}

		return m_QuadVertexBufferPtr[m_QuadBufferWriteIndex];
	}

	Renderer2D::LineVertex*& Renderer2D::GetWriteableLineBuffer(const bool onTop)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		uint32_t frameIndex = Renderer::GetCurrentFrameIndex();

		if (onTop)
		{
			m_LineOnTopBufferWriteIndex = m_LineOnTopIndexCount / c_MaxLineIndices;
			if (m_LineOnTopBufferWriteIndex >= m_LineOnTopVertexBufferBases.size())
			{
				AddLineBuffer(onTop);
				m_LineOnTopVertexBufferPtr.emplace_back();
				m_LineOnTopVertexBufferPtr[m_LineOnTopBufferWriteIndex] = m_LineOnTopVertexBufferBases[m_LineOnTopBufferWriteIndex][frameIndex];
			}

			return m_LineOnTopVertexBufferPtr[m_LineOnTopBufferWriteIndex];
		}
		else
		{
			m_LineBufferWriteIndex = m_LineIndexCount / c_MaxLineIndices;
			if (m_LineBufferWriteIndex >= m_LineVertexBufferBases.size())
			{
				AddLineBuffer(onTop);
				m_LineVertexBufferPtr.emplace_back();
				m_LineVertexBufferPtr[m_LineBufferWriteIndex] = m_LineVertexBufferBases[m_LineBufferWriteIndex][frameIndex];
			}

			return m_LineVertexBufferPtr[m_LineBufferWriteIndex];
		}
	}

	Renderer2D::TextVertex*& Renderer2D::GetWriteableTextBuffer()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		uint32_t frameIndex = Renderer::GetCurrentFrameIndex();

		m_TextBufferWriteIndex = m_TextIndexCount / c_MaxIndices;
		if (m_TextBufferWriteIndex >= m_TextVertexBufferBases.size())
		{
			AddTextBuffer();
			m_TextVertexBufferPtr.emplace_back();
			m_TextVertexBufferPtr[m_TextBufferWriteIndex] = m_TextVertexBufferBases[m_TextBufferWriteIndex][frameIndex];
		}

		return m_TextVertexBufferPtr[m_TextBufferWriteIndex];
	}

	Renderer2D::CircleVertex*& Renderer2D::GetWriteableCircleBuffer()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		uint32_t frameIndex = Renderer::GetCurrentFrameIndex();

		m_CircleBufferWriteIndex = m_CircleIndexCount / c_MaxIndices;
		if (m_CircleBufferWriteIndex >= m_CircleVertexBufferBases.size())
		{
			AddCircleBuffer();
			m_CircleVertexBufferPtr.emplace_back();
			m_CircleVertexBufferPtr[m_CircleBufferWriteIndex] = m_CircleVertexBufferBases[m_CircleBufferWriteIndex][frameIndex];
		}

		return m_CircleVertexBufferPtr[m_CircleBufferWriteIndex];
	}

	void Renderer2D::DrawQuad(const glm::mat4& transform, const glm::vec4& color)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		uint32_t frameIndex = Renderer::GetCurrentFrameIndex();

		constexpr size_t quadVertexCount = 4;
		const float textureIndex = 0.0f; // White Texture
		constexpr glm::vec2 textureCoords[] = { { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 1.0f, 1.0f }, { 0.0f, 1.0f } };
		const float tilingFactor = 1.0f;

		auto& bufferPtr = GetWriteableQuadBuffer();
		for (size_t i = 0; i < quadVertexCount; i++)
		{
			bufferPtr->Position = transform * m_QuadVertexPositions[i];
			bufferPtr->Color = color;
			bufferPtr->TexCoord = textureCoords[i];
			bufferPtr->TexIndex = textureIndex;
			bufferPtr->TilingFactor = tilingFactor;
			bufferPtr++;
		}

		m_QuadIndexCount += 6;

		m_DrawStats.QuadCount++;
	}

	void Renderer2D::DrawQuad(const glm::mat4& transform, const Ref<Texture2D>& texture, float tilingFactor, const glm::vec4& tintColor, glm::vec2 uv0, glm::vec2 uv1)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		constexpr size_t quadVertexCount = 4;
		// Follows m_QuadVertexPositions: bottom left, top left, top right, bottom right.
		glm::vec2 textureCoords[] = { uv0, { uv0.x, uv1.y }, uv1, { uv1.x, uv0.y } };

		const float textureIndex = AcquireTextureSlot(m_QuadTextureSlots, m_QuadIndexCount, 1, texture);
		// A negative tiling factor asks the shader for nearest sampling: the texture's import filter does too.
		if (texture && texture->GetSpecification().SamplerFilter == TextureFilter::Nearest)
			tilingFactor = -glm::abs(tilingFactor);

		// FIX: was accessing m_QuadVertexBufferPtr[m_QuadBufferWriteIndex] directly without
		// advancing the write index, causing vertex data to land in the wrong/reset buffer slot.
		// Now consistently uses GetWriteableQuadBuffer() like every other draw call.
		auto& bufferPtr = GetWriteableQuadBuffer();
		for (size_t i = 0; i < quadVertexCount; i++)
		{
			bufferPtr->Position = transform * m_QuadVertexPositions[i];
			bufferPtr->Color = tintColor;
			bufferPtr->TexCoord = textureCoords[i];
			bufferPtr->TexIndex = textureIndex;
			bufferPtr->TilingFactor = tilingFactor;
			bufferPtr++;
		}

		m_QuadIndexCount += 6;

		m_DrawStats.QuadCount++;
	}

	void Renderer2D::DrawQuad(const glm::vec2& position, const glm::vec2& size, const glm::vec4& color)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		DrawQuad({ position.x, position.y, 0.0f }, size, color);
	}

	void Renderer2D::DrawQuad(const glm::vec3& position, const glm::vec2& size, const glm::vec4& color)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		const float textureIndex = 0.0f; // White Texture
		const float tilingFactor = 1.0f;

		glm::mat4 transform = glm::translate(glm::mat4(1.0f), position)
			* glm::scale(glm::mat4(1.0f), { size.x, size.y, 1.0f });

		auto& bufferPtr = GetWriteableQuadBuffer();
		bufferPtr->Position = transform * m_QuadVertexPositions[0];
		bufferPtr->Color = color;
		bufferPtr->TexCoord = { 0.0f, 0.0f };
		bufferPtr->TexIndex = textureIndex;
		bufferPtr->TilingFactor = tilingFactor;
		bufferPtr++;

		bufferPtr->Position = transform * m_QuadVertexPositions[1];
		bufferPtr->Color = color;
		bufferPtr->TexCoord = { 1.0f, 0.0f };
		bufferPtr->TexIndex = textureIndex;
		bufferPtr->TilingFactor = tilingFactor;
		bufferPtr++;

		bufferPtr->Position = transform * m_QuadVertexPositions[2];
		bufferPtr->Color = color;
		bufferPtr->TexCoord = { 1.0f, 1.0f };
		bufferPtr->TexIndex = textureIndex;
		bufferPtr->TilingFactor = tilingFactor;
		bufferPtr++;

		bufferPtr->Position = transform * m_QuadVertexPositions[3];
		bufferPtr->Color = color;
		bufferPtr->TexCoord = { 0.0f, 1.0f };
		bufferPtr->TexIndex = textureIndex;
		bufferPtr->TilingFactor = tilingFactor;
		bufferPtr++;

		m_QuadIndexCount += 6;

		m_DrawStats.QuadCount++;
	}

	void Renderer2D::DrawQuad(const glm::vec2& position, const glm::vec2& size, const Ref<Texture2D>& texture, float tilingFactor, const glm::vec4& tintColor, glm::vec2 uv0, glm::vec2 uv1)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		DrawQuad({ position.x, position.y, 0.0f }, size, texture, tilingFactor, tintColor, uv0, uv1);
	}

	void Renderer2D::DrawQuad(const glm::vec3& position, const glm::vec2& size, const Ref<Texture2D>& texture, float tilingFactor, const glm::vec4& tintColor, glm::vec2 uv0, glm::vec2 uv1)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		const float textureIndex = AcquireTextureSlot(m_QuadTextureSlots, m_QuadIndexCount, 1, texture);

		// Follows m_QuadVertexPositions: bottom left, top left, top right, bottom right.
		glm::vec2 textureCoords[] = { uv0, { uv0.x, uv1.y }, uv1, { uv1.x, uv0.y } };

		glm::mat4 transform = glm::translate(glm::mat4(1.0f), position)
			* glm::scale(glm::mat4(1.0f), { size.x, size.y, 1.0f });

		auto& bufferPtr = GetWriteableQuadBuffer();
		bufferPtr->Position = transform * m_QuadVertexPositions[0];
		bufferPtr->Color = tintColor;
		bufferPtr->TexCoord = textureCoords[0];
		bufferPtr->TexIndex = textureIndex;
		bufferPtr->TilingFactor = tilingFactor;
		bufferPtr++;

		bufferPtr->Position = transform * m_QuadVertexPositions[1];
		bufferPtr->Color = tintColor;
		bufferPtr->TexCoord = textureCoords[1];
		bufferPtr->TexIndex = textureIndex;
		bufferPtr->TilingFactor = tilingFactor;
		bufferPtr++;

		bufferPtr->Position = transform * m_QuadVertexPositions[2];
		bufferPtr->Color = tintColor;
		bufferPtr->TexCoord = textureCoords[2];
		bufferPtr->TexIndex = textureIndex;
		bufferPtr->TilingFactor = tilingFactor;
		bufferPtr++;

		bufferPtr->Position = transform * m_QuadVertexPositions[3];
		bufferPtr->Color = tintColor;
		bufferPtr->TexCoord = textureCoords[3];
		bufferPtr->TexIndex = textureIndex;
		bufferPtr->TilingFactor = tilingFactor;
		bufferPtr++;

		m_QuadIndexCount += 6;

		m_DrawStats.QuadCount++;
	}

	void Renderer2D::DrawQuadBillboard(const glm::vec3& position, const glm::vec2& size, const glm::vec4& color)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		const float textureIndex = 0.0f; // White Texture
		const float tilingFactor = 1.0f;

		glm::vec3 camRightWS = { m_CameraView[0][0], m_CameraView[1][0], m_CameraView[2][0] };
		glm::vec3 camUpWS = { m_CameraView[0][1], m_CameraView[1][1], m_CameraView[2][1] };

		auto& bufferPtr = GetWriteableQuadBuffer();
		bufferPtr->Position = position + camRightWS * (m_QuadVertexPositions[0].x) * size.x + camUpWS * m_QuadVertexPositions[0].y * size.y;
		bufferPtr->Color = color;
		bufferPtr->TexCoord = { 0.0f, 0.0f };
		bufferPtr->TexIndex = textureIndex;
		bufferPtr->TilingFactor = tilingFactor;
		bufferPtr++;

		bufferPtr->Position = position + camRightWS * m_QuadVertexPositions[1].x * size.x + camUpWS * m_QuadVertexPositions[1].y * size.y;
		bufferPtr->Color = color;
		bufferPtr->TexCoord = { 1.0f, 0.0f };
		bufferPtr->TexIndex = textureIndex;
		bufferPtr->TilingFactor = tilingFactor;
		bufferPtr++;

		bufferPtr->Position = position + camRightWS * m_QuadVertexPositions[2].x * size.x + camUpWS * m_QuadVertexPositions[2].y * size.y;
		bufferPtr->Color = color;
		bufferPtr->TexCoord = { 1.0f, 1.0f };
		bufferPtr->TexIndex = textureIndex;
		bufferPtr->TilingFactor = tilingFactor;
		bufferPtr++;

		bufferPtr->Position = position + camRightWS * m_QuadVertexPositions[3].x * size.x + camUpWS * m_QuadVertexPositions[3].y * size.y;
		bufferPtr->Color = color;
		bufferPtr->TexCoord = { 0.0f, 1.0f };
		bufferPtr->TexIndex = textureIndex;
		bufferPtr->TilingFactor = tilingFactor;
		bufferPtr++;

		m_QuadIndexCount += 6;

		m_DrawStats.QuadCount++;
	}

	void Renderer2D::DrawQuadBillboard(const glm::vec3& position, const glm::vec2& size, const Ref<Texture2D>& texture, float tilingFactor, const glm::vec4& tintColor)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		const float textureIndex = AcquireTextureSlot(m_QuadTextureSlots, m_QuadIndexCount, 1, texture);

		glm::vec3 camRightWS = { m_CameraView[0][0], m_CameraView[1][0], m_CameraView[2][0] };
		glm::vec3 camUpWS = { m_CameraView[0][1], m_CameraView[1][1], m_CameraView[2][1] };

		auto& bufferPtr = GetWriteableQuadBuffer();
		bufferPtr->Position = position + camRightWS * (m_QuadVertexPositions[0].x) * size.x + camUpWS * m_QuadVertexPositions[0].y * size.y;
		bufferPtr->Color = tintColor;
		bufferPtr->TexCoord = { 0.0f, 0.0f };
		bufferPtr->TexIndex = textureIndex;
		bufferPtr->TilingFactor = tilingFactor;
		bufferPtr++;

		bufferPtr->Position = position + camRightWS * m_QuadVertexPositions[1].x * size.x + camUpWS * m_QuadVertexPositions[1].y * size.y;
		bufferPtr->Color = tintColor;
		bufferPtr->TexCoord = { 0.0f, 1.0f };
		bufferPtr->TexIndex = textureIndex;
		bufferPtr->TilingFactor = tilingFactor;
		bufferPtr++;

		bufferPtr->Position = position + camRightWS * m_QuadVertexPositions[2].x * size.x + camUpWS * m_QuadVertexPositions[2].y * size.y;
		bufferPtr->Color = tintColor;
		bufferPtr->TexCoord = { 1.0f, 1.0f };
		bufferPtr->TexIndex = textureIndex;
		bufferPtr->TilingFactor = tilingFactor;
		bufferPtr++;

		bufferPtr->Position = position + camRightWS * m_QuadVertexPositions[3].x * size.x + camUpWS * m_QuadVertexPositions[3].y * size.y;
		bufferPtr->Color = tintColor;
		bufferPtr->TexCoord = { 1.0f, 0.0f };
		bufferPtr->TexIndex = textureIndex;
		bufferPtr->TilingFactor = tilingFactor;
		bufferPtr++;

		m_QuadIndexCount += 6;

		m_DrawStats.QuadCount++;
	}

	void Renderer2D::DrawRotatedQuad(const glm::vec2& position, const glm::vec2& size, float rotation, const glm::vec4& color)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		DrawRotatedQuad({ position.x, position.y, 0.0f }, size, rotation, color);
	}

	void Renderer2D::DrawRotatedQuad(const glm::vec3& position, const glm::vec2& size, float rotation, const glm::vec4& color)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		const float textureIndex = 0.0f; // White Texture
		const float tilingFactor = 1.0f;

		glm::mat4 transform = glm::translate(glm::mat4(1.0f), position)
			* glm::rotate(glm::mat4(1.0f), rotation, { 0.0f, 0.0f, 1.0f })
			* glm::scale(glm::mat4(1.0f), { size.x, size.y, 1.0f });

		auto& bufferPtr = GetWriteableQuadBuffer();
		bufferPtr->Position = transform * m_QuadVertexPositions[0];
		bufferPtr->Color = color;
		bufferPtr->TexCoord = { 0.0f, 0.0f };
		bufferPtr->TexIndex = textureIndex;
		bufferPtr->TilingFactor = tilingFactor;
		bufferPtr++;

		bufferPtr->Position = transform * m_QuadVertexPositions[1];
		bufferPtr->Color = color;
		bufferPtr->TexCoord = { 1.0f, 0.0f };
		bufferPtr->TexIndex = textureIndex;
		bufferPtr->TilingFactor = tilingFactor;
		bufferPtr++;

		bufferPtr->Position = transform * m_QuadVertexPositions[2];
		bufferPtr->Color = color;
		bufferPtr->TexCoord = { 1.0f, 1.0f };
		bufferPtr->TexIndex = textureIndex;
		bufferPtr->TilingFactor = tilingFactor;
		bufferPtr++;

		bufferPtr->Position = transform * m_QuadVertexPositions[3];
		bufferPtr->Color = color;
		bufferPtr->TexCoord = { 0.0f, 1.0f };
		bufferPtr->TexIndex = textureIndex;
		bufferPtr->TilingFactor = tilingFactor;
		bufferPtr++;

		m_QuadIndexCount += 6;

		m_DrawStats.QuadCount++;
	}

	void Renderer2D::DrawRotatedQuad(const glm::vec2& position, const glm::vec2& size, float rotation, const Ref<Texture2D>& texture, float tilingFactor, const glm::vec4& tintColor)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		DrawRotatedQuad({ position.x, position.y, 0.0f }, size, rotation, texture, tilingFactor, tintColor);
	}

	void Renderer2D::DrawRotatedQuad(const glm::vec3& position, const glm::vec2& size, float rotation, const Ref<Texture2D>& texture, float tilingFactor, const glm::vec4& tintColor)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		const float textureIndex = AcquireTextureSlot(m_QuadTextureSlots, m_QuadIndexCount, 1, texture);

		glm::mat4 transform = glm::translate(glm::mat4(1.0f), position)
			* glm::rotate(glm::mat4(1.0f), rotation, { 0.0f, 0.0f, 1.0f })
			* glm::scale(glm::mat4(1.0f), { size.x, size.y, 1.0f });

		auto& bufferPtr = GetWriteableQuadBuffer();
		bufferPtr->Position = transform * m_QuadVertexPositions[0];
		bufferPtr->Color = tintColor;
		bufferPtr->TexCoord = { 0.0f, 0.0f };
		bufferPtr->TexIndex = textureIndex;
		bufferPtr->TilingFactor = tilingFactor;
		bufferPtr++;

		bufferPtr->Position = transform * m_QuadVertexPositions[1];
		bufferPtr->Color = tintColor;
		bufferPtr->TexCoord = { 1.0f, 0.0f };
		bufferPtr->TexIndex = textureIndex;
		bufferPtr->TilingFactor = tilingFactor;
		bufferPtr++;

		bufferPtr->Position = transform * m_QuadVertexPositions[2];
		bufferPtr->Color = tintColor;
		bufferPtr->TexCoord = { 1.0f, 1.0f };
		bufferPtr->TexIndex = textureIndex;
		bufferPtr->TilingFactor = tilingFactor;
		bufferPtr++;

		bufferPtr->Position = transform * m_QuadVertexPositions[3];
		bufferPtr->Color = tintColor;
		bufferPtr->TexCoord = { 0.0f, 1.0f };
		bufferPtr->TexIndex = textureIndex;
		bufferPtr->TilingFactor = tilingFactor;
		bufferPtr++;

		m_QuadIndexCount += 6;

		m_DrawStats.QuadCount++;
	}

	void Renderer2D::DrawRotatedRect(const glm::vec2& position, const glm::vec2& size, float rotation, const glm::vec4& color, const bool onTop)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		DrawRotatedRect({ position.x, position.y, 0.0f }, size, rotation, color, onTop);
	}

	void Renderer2D::DrawRotatedRect(const glm::vec3& position, const glm::vec2& size, float rotation, const glm::vec4& color, const bool onTop)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		glm::mat4 transform = glm::translate(glm::mat4(1.0f), position)
			* glm::rotate(glm::mat4(1.0f), rotation, { 0.0f, 0.0f, 1.0f })
			* glm::scale(glm::mat4(1.0f), { size.x, size.y, 1.0f });

		glm::vec3 positions[4] =
		{
			transform * m_QuadVertexPositions[0],
			transform * m_QuadVertexPositions[1],
			transform * m_QuadVertexPositions[2],
			transform * m_QuadVertexPositions[3]
		};

		for (int i = 0; i < 4; i++)
		{
			auto& v0 = positions[i];
			auto& v1 = positions[(i + 1) % 4];

			auto& bufferPtr = GetWriteableLineBuffer(onTop);
			bufferPtr->Position = v0;
			bufferPtr->Color = color;
			bufferPtr++;

			bufferPtr->Position = v1;
			bufferPtr->Color = color;
			bufferPtr++;

			if (onTop)
				m_LineOnTopIndexCount += 2;
			else
				m_LineIndexCount += 2;

			m_DrawStats.LineCount++;
		}
	}

	void Renderer2D::SetGlassMaskInput(Ref<RenderPass> pass, const Ref<Image2D>& mask)
	{
		if (mask)
			pass->SetInput("u_GlassMask", mask);
		else
			pass->SetInput("u_GlassMask", Renderer::GetBlackTexture());
	}

	void Renderer2D::SetGlassMask(Ref<Image2D> mask)
	{
		if (mask == m_GlassMask)
			return;
		m_GlassMask = mask;
		Renderer::Submit([mask, quad = m_QuadPass, text = m_TextPass, circle = m_CirclePass]()
			{
				SetGlassMaskInput(quad, mask);
				SetGlassMaskInput(text, mask);
				SetGlassMaskInput(circle, mask);
			});
	}

	void Renderer2D::FillCircle(const glm::vec2& position, float radius, const glm::vec4& color, const float thickness)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		FillCircle({ position.x, position.y, 0.0f }, radius, color, thickness);
	}

	void Renderer2D::FillCircle(const glm::vec3& position, float radius, const glm::vec4& color, const float thickness)
	{
		const glm::mat4 transform = glm::translate(glm::mat4(1.0f), position)
			* glm::scale(glm::mat4(1.0f), { radius * 2.0f, radius * 2.0f, 1.0f });
		FillCircle(transform, color, thickness, 0.01f);
	}

	void Renderer2D::FillCircle(const glm::mat4& transform, const glm::vec4& color, const float thickness, const float fade)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		auto& bufferPtr = GetWriteableCircleBuffer();
		for (int i = 0; i < 4; i++)
		{
			bufferPtr->WorldPosition = transform * m_QuadVertexPositions[i];
			bufferPtr->Thickness = thickness;
			bufferPtr->LocalPosition = m_QuadVertexPositions[i] * 2.0f;
			bufferPtr->Color = color;
			bufferPtr->Fade = fade;
			bufferPtr++;
		}

		m_CircleIndexCount += 6;
		m_DrawStats.QuadCount++;
	}

	void Renderer2D::DrawLine(const glm::vec3& p0, const glm::vec3& p1, const glm::vec4& color, const bool onTop)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		auto& bufferPtr = GetWriteableLineBuffer(onTop);
		bufferPtr->Position = p0;
		bufferPtr->Color = color;
		bufferPtr++;

		bufferPtr->Position = p1;
		bufferPtr->Color = color;
		bufferPtr++;

		if (onTop)
			m_LineOnTopIndexCount += 2;
		else
			m_LineIndexCount += 2;

		m_DrawStats.LineCount++;
	}

	void Renderer2D::DrawTransform(const glm::mat4& transform, float scale /*= 1.0f*/, const bool onTop)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		glm::vec3 p0 = transform * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
		glm::vec3 p1 = transform * glm::vec4(scale, 0.0f, 0.0f, 1.0f);
		DrawLine(p0, p1, { 1.0f, 0.0f, 0.0f, 1.0f }, onTop);

		p1 = transform * glm::vec4(0.0f, scale, 0.0f, 1.0f);
		DrawLine(p0, p1, { 0.0f, 1.0f, 0.0f, 1.0f }, onTop);

		p1 = transform * glm::vec4(0.0f, 0.0f, scale, 1.0f);
		DrawLine(p0, p1, { 0.0f, 0.0f, 1.0f, 1.0f }, onTop);
	}

	void Renderer2D::DrawCircle(const glm::vec3& position, const glm::vec3& rotation, float radius, const glm::vec4& color, const bool onTop)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		const glm::mat4 transform = glm::translate(glm::mat4(1.0f), position)
			* glm::rotate(glm::mat4(1.0f), rotation.x, { 1.0f, 0.0f, 0.0f })
			* glm::rotate(glm::mat4(1.0f), rotation.y, { 0.0f, 1.0f, 0.0f })
			* glm::rotate(glm::mat4(1.0f), rotation.z, { 0.0f, 0.0f, 1.0f })
			* glm::scale(glm::mat4(1.0f), glm::vec3(radius));

		DrawCircle(transform, color, onTop);
	}

	void Renderer2D::DrawCircle(const glm::mat4& transform, const glm::vec4& color, const bool onTop)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		int segments = 32;
		for (int i = 0; i < segments; i++)
		{
			float angle = 2.0f * glm::pi<float>() * (float)i / segments;
			glm::vec4 startPosition = { glm::cos(angle), glm::sin(angle), 0.0f, 1.0f };
			angle = 2.0f * glm::pi<float>() * (float)((i + 1) % segments) / segments;
			glm::vec4 endPosition = { glm::cos(angle), glm::sin(angle), 0.0f, 1.0f };

			glm::vec3 p0 = transform * startPosition;
			glm::vec3 p1 = transform * endPosition;
			DrawLine(p0, p1, color, onTop);
		}
	}

	void Renderer2D::DrawAABB(const AABB& aabb, const glm::mat4& transform, const glm::vec4& color /*= glm::vec4(1.0f)*/, const bool onTop)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		glm::vec4 corners[8] =
		{
			transform * glm::vec4 { aabb.Min.x, aabb.Min.y, aabb.Max.z, 1.0f },
			transform * glm::vec4 { aabb.Min.x, aabb.Max.y, aabb.Max.z, 1.0f },
			transform * glm::vec4 { aabb.Max.x, aabb.Max.y, aabb.Max.z, 1.0f },
			transform * glm::vec4 { aabb.Max.x, aabb.Min.y, aabb.Max.z, 1.0f },

			transform * glm::vec4 { aabb.Min.x, aabb.Min.y, aabb.Min.z, 1.0f },
			transform * glm::vec4 { aabb.Min.x, aabb.Max.y, aabb.Min.z, 1.0f },
			transform * glm::vec4 { aabb.Max.x, aabb.Max.y, aabb.Min.z, 1.0f },
			transform * glm::vec4 { aabb.Max.x, aabb.Min.y, aabb.Min.z, 1.0f }
		};

		for (uint32_t i = 0; i < 4; i++)
			DrawLine(corners[i], corners[(i + 1) % 4], color, onTop);

		for (uint32_t i = 0; i < 4; i++)
			DrawLine(corners[i + 4], corners[((i + 1) % 4) + 4], color, onTop);

		for (uint32_t i = 0; i < 4; i++)
			DrawLine(corners[i], corners[i + 4], color, onTop);
	}

	static bool NextLine(int index, const std::vector<int>& lines)
	{
		for (int line : lines)
		{
			if (line == index)
				return true;
		}
		return false;
	}

	static std::u32string To_UTF32(const std::string& s);

	float Renderer2D::GetStringAscent(const Ref<Font>& font)
	{
		if (!font || !font->GetMSDFData())
			return 0.0f;
		const auto& metrics = font->GetMSDFData()->FontGeometry.getMetrics();
		return (float)(metrics.ascenderY / (metrics.ascenderY - metrics.descenderY));
	}

	glm::vec2 Renderer2D::MeasureString(const std::string& string, const Ref<Font>& font, float maxWidth, float lineHeightOffset, float kerningOffset, int* outLines)
	{
		if (outLines)
			*outLines = 0;
		if (string.empty() || !font || !font->GetMSDFData())
			return glm::vec2(0.0f);

		// The same walk as DrawString's wrap pass, so the size matches what is drawn.
		const std::u32string text = To_UTF32(string);
		const auto& fontGeometry = font->GetMSDFData()->FontGeometry;
		const auto& metrics = fontGeometry.getMetrics();
		const double fsScale = 1 / (metrics.ascenderY - metrics.descenderY);
		const double pitch = fsScale * metrics.lineHeight + lineHeightOffset;

		double x = 0.0, widest = 0.0;
		int lines = 1, lastSpace = -1;
		for (int i = 0; i < (int)text.size(); i++)
		{
			const char32_t character = text[i];
			if (character == '\n')
			{
				widest = std::max(widest, x);
				x = 0;
				lines++;
				continue;
			}
			if (character == '\r')
				continue;

			auto glyph = fontGeometry.getGlyph(character);
			if (!glyph)
				continue;

			if (character != ' ')
			{
				double pl, pb, pr, pt;
				glyph->getQuadPlaneBounds(pl, pb, pr, pt);
				if (x + pr * fsScale > maxWidth && lastSpace != -1)
				{
					i = lastSpace;
					lastSpace = -1;
					widest = std::max(widest, x);
					x = 0;
					lines++;
					continue;
				}
			}
			else
			{
				lastSpace = i;
			}

			double advance = glyph->getAdvance();
			fontGeometry.getAdvance(advance, character, i + 1 < (int)text.size() ? text[i + 1] : U' ');
			x += fsScale * advance + kerningOffset;
		}
		widest = std::max(widest, x);
		if (outLines)
			*outLines = lines;
		return { (float)widest, (float)(fsScale * (metrics.ascenderY - metrics.descenderY) + (lines - 1) * pitch) };
	}

	void Renderer2D::DrawString(const std::string& string, const glm::vec3& position, float maxWidth, const glm::vec4& color)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		DrawString(string, Font::GetDefaultFont(), position, maxWidth, color);
	}

	void Renderer2D::DrawString(const std::string& string, const Ref<Font>& font, const glm::vec3& position, float maxWidth, const glm::vec4& color)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		DrawString(string, font, glm::translate(glm::mat4(1.0f), position), maxWidth, color);
	}

	// Runs for every string every frame: std::wstring_convert built a locale (several allocations) per call.
	static std::u32string To_UTF32(const std::string& s)
	{
		std::u32string result;
		result.reserve(s.size());
		const char* end = s.data() + s.size();
		for (const char* it = s.data(); it < end;)
		{
			unsigned int character = 0;
			it += ImTextCharFromUtf8(&character, it, end);
			result += static_cast<char32_t>(character);
		}
		return result;
	}

	void Renderer2D::DrawString(const std::string& string, const Ref<Font>& font, const glm::mat4& transform, float maxWidth, const glm::vec4& color, float lineHeightOffset, float kerningOffset)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		if (string.empty())
			return;

		std::u32string utf32string = To_UTF32(string);

		Ref<Texture2D> fontAtlas = font->GetFontAtlas();
		LUX_CORE_ASSERT(fontAtlas);

		// The atlas slot belongs to one text chunk's table; a long string can run into the next chunk,
		// which needs the atlas in its own table.
		float textureIndex = 0.0f;
		uint32_t atlasChunk = 0;
		auto acquireAtlasSlot = [&]()
		{
			textureIndex = AcquireTextureSlot(m_FontTextureSlots, m_TextIndexCount, 0, fontAtlas);
			atlasChunk = m_TextIndexCount / c_MaxIndices;
		};
		acquireAtlasSlot();

		auto& fontGeometry = font->GetMSDFData()->FontGeometry;
		const auto& metrics = fontGeometry.getMetrics();

		std::vector<int> nextLines;
		{
			double x = 0.0;
			double fsScale = 1 / (metrics.ascenderY - metrics.descenderY);
			double y = -fsScale * metrics.ascenderY;
			int lastSpace = -1;
			for (int i = 0; i < (int)utf32string.size(); i++)
			{
				char32_t character = utf32string[i];
				if (character == '\n')
				{
					x = 0;
					y -= fsScale * metrics.lineHeight + lineHeightOffset;
					continue;
				}
				if (character == '\r')
					continue;

				auto glyph = fontGeometry.getGlyph(character);
				if (!glyph)
					continue;

				if (character != ' ')
				{
					double pl, pb, pr, pt;
					glyph->getQuadPlaneBounds(pl, pb, pr, pt);
					glm::vec2 quadMin((float)pl, (float)pb);
					glm::vec2 quadMax((float)pr, (float)pt);

					quadMin *= fsScale;
					quadMax *= fsScale;
					quadMin += glm::vec2(x, y);
					quadMax += glm::vec2(x, y);

					if (quadMax.x > maxWidth && lastSpace != -1)
					{
						i = lastSpace;
						nextLines.emplace_back(lastSpace);
						lastSpace = -1;
						x = 0;
						y -= fsScale * metrics.lineHeight + lineHeightOffset;
					}
				}
				else
				{
					lastSpace = i;
				}

				double advance = glyph->getAdvance();
				fontGeometry.getAdvance(advance, character, utf32string[i + 1]);
				x += fsScale * advance + kerningOffset;
			}
		}

		{
			double x = 0.0;
			double fsScale = 1 / (metrics.ascenderY - metrics.descenderY);
			double y = 0.0;
			for (int i = 0; i < (int)utf32string.size(); i++)
			{
				char32_t character = utf32string[i];
				if (character == '\n' || NextLine(i, nextLines))
				{
					x = 0;
					y -= fsScale * metrics.lineHeight + lineHeightOffset;
					continue;
				}

				auto glyph = fontGeometry.getGlyph(character);
				if (!glyph)
					continue;

				double l, b, r, t;
				glyph->getQuadAtlasBounds(l, b, r, t);

				double pl, pb, pr, pt;
				glyph->getQuadPlaneBounds(pl, pb, pr, pt);

				pl *= fsScale; pb *= fsScale; pr *= fsScale; pt *= fsScale;
				pl += x; pb += y; pr += x; pt += y;

				double texelWidth = 1. / fontAtlas->GetWidth();
				double texelHeight = 1. / fontAtlas->GetHeight();
				l *= texelWidth; b *= texelHeight; r *= texelWidth; t *= texelHeight;

				if (m_TextIndexCount / c_MaxIndices != atlasChunk)
					acquireAtlasSlot();

				auto& bufferPtr = GetWriteableTextBuffer();
				bufferPtr->Position = transform * glm::vec4(pl, pb, 0.0f, 1.0f);
				bufferPtr->Color = color;
				bufferPtr->TexCoord = { l, b };
				bufferPtr->TexIndex = textureIndex;
				bufferPtr++;

				bufferPtr->Position = transform * glm::vec4(pl, pt, 0.0f, 1.0f);
				bufferPtr->Color = color;
				bufferPtr->TexCoord = { l, t };
				bufferPtr->TexIndex = textureIndex;
				bufferPtr++;

				bufferPtr->Position = transform * glm::vec4(pr, pt, 0.0f, 1.0f);
				bufferPtr->Color = color;
				bufferPtr->TexCoord = { r, t };
				bufferPtr->TexIndex = textureIndex;
				bufferPtr++;

				bufferPtr->Position = transform * glm::vec4(pr, pb, 0.0f, 1.0f);
				bufferPtr->Color = color;
				bufferPtr->TexCoord = { r, b };
				bufferPtr->TexIndex = textureIndex;
				bufferPtr++;

				m_TextIndexCount += 6;

				double advance = glyph->getAdvance();
				fontGeometry.getAdvance(advance, character, utf32string[i + 1]);
				x += fsScale * advance + kerningOffset;

				m_DrawStats.QuadCount++;
			}
		}
	}

	float Renderer2D::GetLineWidth()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		return m_LineWidth;
	}

	void Renderer2D::SetLineWidth(float lineWidth)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		m_LineWidth = lineWidth;

		// Line width is dynamic state, read when each draw is recorded, so it may change after creation.
		if (m_LinePass)
			m_LinePass->GetPipeline()->GetSpecification().LineWidth = lineWidth;
		if (m_LineOnTopPass)
			m_LineOnTopPass->GetPipeline()->GetSpecification().LineWidth = lineWidth;
	}

	void Renderer2D::ResetStats()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		memset(&m_DrawStats, 0, sizeof(DrawStatistics));
		m_MemoryStats.Used = 0;
	}

	Renderer2D::DrawStatistics Renderer2D::GetDrawStats()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		return m_DrawStats;
	}

	Renderer2D::MemoryStatistics Renderer2D::GetMemoryStats()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		return m_MemoryStats;
	}

	uint64_t Renderer2D::MemoryStatistics::GetAllocatedPerFrame() const
	{
		LUX_PROFILE_FUNCTION_AUTO;
		return TotalAllocated / Renderer::GetConfig().FramesInFlight;
	}

}
