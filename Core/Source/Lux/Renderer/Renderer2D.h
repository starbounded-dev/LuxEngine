// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include <glm/glm.hpp>

#include <functional>

#include "Lux/Core/Math/AABB.h"

#include "Lux/Renderer/RenderPass.h"
#include "Lux/Renderer/Texture.h"
#include "Lux/Renderer/RenderCommandBuffer.h"
#include "Lux/Renderer/UniformBufferSet.h"

#include "Lux/Renderer/UI/Font.h"

namespace Lux {

	struct Renderer2DSpecification
	{
		bool SwapChainTarget = false;
		uint32_t MaxQuads = 5000;
		uint32_t MaxLines = 1000;
	};

	class Renderer2D : public RefCounted
	{
	public:
		Renderer2D(const Renderer2DSpecification& specification = Renderer2DSpecification());
		virtual ~Renderer2D();

		void Init();
		void Shutdown();

		void BeginScene(const glm::mat4& viewProj, const glm::mat4& view, bool depthTest = true);
		void EndScene();

		// Records other drawing (2D GPU particles) into this renderer's command buffer, after the quads drawn so
		// far and before the ones drawn next. Called by EndScene, once.
		using CustomDraw = std::function<void(const Ref<RenderCommandBuffer>&)>;
		void DrawCustom(CustomDraw draw);

		Ref<RenderPass> GetTargetRenderPass();
		void SetTargetFramebuffer(Ref<Framebuffer> framebuffer);

		void OnRecreateSwapchain();

		// Primitives
		void DrawQuad(const glm::mat4& transform, const glm::vec4& color);
		void DrawQuad(const glm::mat4& transform, const Ref<Texture2D>& texture, float tilingFactor = 1.0f, const glm::vec4& tintColor = glm::vec4(1.0f), glm::vec2 uv0 = glm::vec2(0.0f), glm::vec2 uv1 = glm::vec2(1.0f));

		void DrawQuad(const glm::vec2& position, const glm::vec2& size, const glm::vec4& color);
		void DrawQuad(const glm::vec3& position, const glm::vec2& size, const glm::vec4& color);
		void DrawQuad(const glm::vec2& position, const glm::vec2& size, const Ref<Texture2D>& texture, float tilingFactor = 1.0f, const glm::vec4& tintColor = glm::vec4(1.0f), glm::vec2 uv0 = glm::vec2(0.0f), glm::vec2 uv1 = glm::vec2(1.0f));
		void DrawQuad(const glm::vec3& position, const glm::vec2& size, const Ref<Texture2D>& texture, float tilingFactor = 1.0f, const glm::vec4& tintColor = glm::vec4(1.0f), glm::vec2 uv0 = glm::vec2(0.0f), glm::vec2 uv1 = glm::vec2(1.0f));

		void DrawQuadBillboard(const glm::vec3& position, const glm::vec2& size, const glm::vec4& color);
		void DrawQuadBillboard(const glm::vec3& position, const glm::vec2& size, const Ref<Texture2D>& texture, float tilingFactor = 1.0f, const glm::vec4& tintColor = glm::vec4(1.0f));

		void DrawRotatedQuad(const glm::vec2& position, const glm::vec2& size, float rotation, const glm::vec4& color);
		void DrawRotatedQuad(const glm::vec3& position, const glm::vec2& size, float rotation, const glm::vec4& color);
		void DrawRotatedQuad(const glm::vec2& position, const glm::vec2& size, float rotation, const Ref<Texture2D>& texture, float tilingFactor = 1.0f, const glm::vec4& tintColor = glm::vec4(1.0f));
		void DrawRotatedQuad(const glm::vec3& position, const glm::vec2& size, float rotation, const Ref<Texture2D>& texture, float tilingFactor = 1.0f, const glm::vec4& tintColor = glm::vec4(1.0f));

		void DrawRotatedRect(const glm::vec2& position, const glm::vec2& size, float rotation, const glm::vec4& color, const bool onTop = false);
		void DrawRotatedRect(const glm::vec3& position, const glm::vec2& size, float rotation, const glm::vec4& color, const bool onTop = false);

		// Thickness is between 0 and 1
		void DrawCircle(const glm::vec3& p0, const glm::vec3& rotation, float radius, const glm::vec4& color, const bool onTop = false);
		void DrawCircle(const glm::mat4& transform, const glm::vec4& color, bool const onTop = false);
		// Transparent depth and coverage the quads, circles and text are seen through; null for none.
		void SetGlassMask(Ref<Image2D> mask);
		void FillCircle(const glm::vec2& p0, float radius, const glm::vec4& color, float thickness = 0.05f);
		void FillCircle(const glm::vec3& p0, float radius, const glm::vec4& color, float thickness = 0.05f);
		// A Circle Renderer: a disc of diameter 1 under `transform`. Thickness 1 fills it, less makes a ring.
		void FillCircle(const glm::mat4& transform, const glm::vec4& color, float thickness, float fade);

		void DrawLine(const glm::vec3& p0, const glm::vec3& p1, const glm::vec4& color = glm::vec4(1.0f), const bool onTop = false);

		void DrawTransform(const glm::mat4& transform, float scale = 1.0f, const bool onTop = true);

		void DrawAABB(const AABB& aabb, const glm::mat4& transform, const glm::vec4& color = glm::vec4(1.0f), const bool onTop = false);

		void DrawString(const std::string& string, const glm::vec3& position, float maxWidth, const glm::vec4& color = glm::vec4(1.0f));
		void DrawString(const std::string& string, const Ref<Font>& font, const glm::vec3& position, float maxWidth, const glm::vec4& color = glm::vec4(1.0f));
		void DrawString(const std::string& string, const Ref<Font>& font, const glm::mat4& transform, float maxWidth, const glm::vec4& color = glm::vec4(1.0f), float lineHeightOffset = 0.0f, float kerningOffset = 0.0f);

		// Width of the longest line and height of all lines, in the units DrawString lays out in (one em tall,
		// scaled by the transform), with the same wrapping at maxWidth. A line is one em tall plus LineSpacing.
		static glm::vec2 MeasureString(const std::string& string, const Ref<Font>& font, float maxWidth, float lineHeightOffset = 0.0f, float kerningOffset = 0.0f, int* outLines = nullptr);

		// Height of the first line above its baseline, in the same units: where the top of the text sits.
		static float GetStringAscent(const Ref<Font>& font);

		float GetLineWidth();
		void SetLineWidth(float lineWidth);

		// Stats
		struct DrawStatistics
		{
			uint32_t DrawCalls = 0;
			uint32_t QuadCount = 0;
			uint32_t LineCount = 0;

			uint32_t GetTotalVertexCount() { return QuadCount * 4 + LineCount * 2; }
			uint32_t GetTotalIndexCount() { return QuadCount * 6 + LineCount * 2; }
		};

		struct MemoryStatistics
		{
			uint64_t Used = 0;
			uint64_t TotalAllocated = 0;

			uint64_t GetAllocatedPerFrame() const;
		};
		void ResetStats();
		DrawStatistics GetDrawStats();
		MemoryStatistics GetMemoryStats();

		const Renderer2DSpecification& GetSpecification() const { return m_Specification; }
	private:
		void Flush();

		void AddQuadBuffer();
		void AddLineBuffer(const bool onTop);
		void AddTextBuffer();
		void AddCircleBuffer();
	private:
		struct QuadVertex
		{
			glm::vec3 Position;
			glm::vec4 Color;
			glm::vec2 TexCoord;
			float TexIndex;
			float TilingFactor;
		};

		struct TextVertex
		{
			glm::vec3 Position;
			glm::vec4 Color;
			glm::vec2 TexCoord;
			float TexIndex;
		};

		struct LineVertex
		{
			glm::vec3 Position;
			glm::vec4 Color;
		};

		struct CircleVertex
		{
			glm::vec3 WorldPosition;
			float Thickness;
			glm::vec2 LocalPosition;
			glm::vec4 Color;
			float Fade;
		};

		QuadVertex*& GetWriteableQuadBuffer();
		LineVertex*& GetWriteableLineBuffer(const bool onTop);
		TextVertex*& GetWriteableTextBuffer();
		CircleVertex*& GetWriteableCircleBuffer();
		static void SetGlassMaskInput(Ref<RenderPass> pass, const Ref<Image2D>& mask);

		static const uint32_t MaxTextureSlots = 32; // TODO: RenderCaps

		// The textures one vertex chunk's draw binds. Each chunk is one draw with one table, so a
		// texture that no longer fits moves drawing on to the next chunk (AcquireTextureSlot).
		struct TextureSlotTable
		{
			std::array<Ref<Texture2D>, MaxTextureSlots> Slots;
			uint32_t Next = 0;
		};

		// The slot of `texture` in the table of the chunk the next primitive is written to, adding it
		// there. `indexCount` is that primitive type's running index count; it is moved to the start of
		// the next chunk when the current table is full. Slots below `firstSlot` are reserved.
		float AcquireTextureSlot(std::vector<TextureSlotTable>& tables, uint32_t& indexCount, uint32_t firstSlot, const Ref<Texture2D>& texture);
		// Binds `table` (null: none) to `material`'s texture array on the render thread, in command
		// order, so each chunk's draw sees its own table; empty slots get the white texture.
		void SubmitTextureSlots(const Ref<Material>& material, const std::string& arrayName, const TextureSlotTable* table);

		const uint32_t c_MaxVertices;
		const uint32_t c_MaxIndices;

		const uint32_t c_MaxLineVertices;
		const uint32_t c_MaxLineIndices;

		Renderer2DSpecification m_Specification;
		Ref<RenderCommandBuffer> m_RenderCommandBuffer;

		Ref<Texture2D> m_WhiteTexture;

		using VertexBufferPerFrame = std::vector<Ref<VertexBuffer>>;

		// Quads
		Ref<RenderPass> m_QuadPass;
		std::vector<VertexBufferPerFrame> m_QuadVertexBuffers;
		Ref<IndexBuffer> m_QuadIndexBuffer;
		Ref<Material> m_QuadMaterial;

		uint32_t m_QuadIndexCount = 0;
		using QuadVertexBasePerFrame = std::vector<QuadVertex*>;
		std::vector<QuadVertexBasePerFrame> m_QuadVertexBufferBases;
		std::vector<QuadVertex*> m_QuadVertexBufferPtr;
		uint32_t m_QuadBufferWriteIndex = 0;
		std::vector<std::pair<uint32_t, CustomDraw>> m_CustomDraws; // quad index count when it was asked for, draw

		Ref<RenderPass> m_CirclePass;
		Ref<Pipeline> m_CirclePipeline;
		Ref<Material> m_CircleMaterial;
		std::vector<VertexBufferPerFrame> m_CircleVertexBuffers;
		uint32_t m_CircleIndexCount = 0;
		using CircleVertexBasePerFrame = std::vector<CircleVertex*>;
		std::vector<CircleVertexBasePerFrame> m_CircleVertexBufferBases;
		std::vector<CircleVertex*> m_CircleVertexBufferPtr;
		uint32_t m_CircleBufferWriteIndex = 0;

		std::vector<TextureSlotTable> m_QuadTextureSlots; // per quad chunk; slot 0 = white texture

		glm::vec4 m_QuadVertexPositions[4];

		// Lines
		// Two passes: a pipeline's depth state is fixed once it is created (it compiles later, on
		// the render thread), so depth-tested and on-top lines cannot share one.
		Ref<RenderPass> m_LinePass;
		Ref<RenderPass> m_LineOnTopPass;
		std::vector<VertexBufferPerFrame> m_LineVertexBuffers;
		std::vector<VertexBufferPerFrame> m_LineOnTopVertexBuffers;
		Ref<IndexBuffer> m_LineIndexBuffer;
		Ref<IndexBuffer> m_LineOnTopIndexBuffer;
		Ref<Material> m_LineMaterial;

		uint32_t m_LineIndexCount = 0;
		uint32_t m_LineOnTopIndexCount = 0;
		using LineVertexBasePerFrame = std::vector<LineVertex*>;
		std::vector<LineVertexBasePerFrame> m_LineVertexBufferBases;
		std::vector<LineVertexBasePerFrame> m_LineOnTopVertexBufferBases;
		std::vector<LineVertex*> m_LineVertexBufferPtr;
		std::vector<LineVertex*> m_LineOnTopVertexBufferPtr;
		uint32_t m_LineBufferWriteIndex = 0;
		uint32_t m_LineOnTopBufferWriteIndex = 0;

		// Text
		Ref<RenderPass> m_TextPass;
		std::vector<VertexBufferPerFrame> m_TextVertexBuffers;
		Ref<IndexBuffer> m_TextIndexBuffer;
		Ref<Material> m_TextMaterial;
		std::vector<TextureSlotTable> m_FontTextureSlots; // per text chunk

		uint32_t m_TextIndexCount = 0;
		using TextVertexBasePerFrame = std::vector<TextVertex*>;
		std::vector<TextVertexBasePerFrame> m_TextVertexBufferBases;
		std::vector<TextVertex*> m_TextVertexBufferPtr;
		uint32_t m_TextBufferWriteIndex = 0;

		glm::mat4 m_CameraViewProj;
		glm::mat4 m_CameraView;
		bool m_DepthTest = true;
		bool m_PipelineDepthTest = true;

		float m_LineWidth = 1.0f;

		DrawStatistics m_DrawStats;
		MemoryStatistics m_MemoryStats;

		Ref<UniformBufferSet> m_UBSCamera;
		Ref<Image2D> m_GlassMask;

		struct UBCamera
		{
			glm::mat4 ViewProjection;
		};
	};

}
