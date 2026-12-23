// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "RendererTypes.h"

#include "Lux/Core/Log.h"
#include "Lux/Core/Buffer.h"

#include "RenderCommandBuffer.h"

#include "Lux/Renderer/RHI/RHIResources.h"


namespace Lux {

	enum class VertexBufferUsage
	{
		None = 0, Static = 1, Dynamic = 2
	};

	class VertexBuffer : public RefCounted
	{
	public:
		static Ref<VertexBuffer> Create(const Buffer buffer) { return Ref<VertexBuffer>::Create(buffer); }
		static Ref<VertexBuffer> Create(uint64_t size) { return Ref<VertexBuffer>::Create(size); }
		// Device-local, filled with RenderCommandBuffer::RT_CopyBuffer.
		static Ref<VertexBuffer> CreateCopyTarget(uint64_t size) { return Ref<VertexBuffer>::Create(size, true); }

		void SetData(Buffer buffer, uint64_t offset = 0);
		void SetData(const void* data, uint64_t size, uint64_t offset = 0);

		void RT_SetData(Buffer buffer, uint64_t offset = 0);
		void RT_SetData(const void* data, uint64_t size, uint64_t offset = 0);

		uint64_t GetSize() const { return m_Size; }
		nri::Buffer* GetRHIBuffer() const { return m_Buffer.Get(); }
		const NRIBuffer& GetBuffer() const { return m_Buffer; }
	public:
		VertexBuffer(const Buffer buffer);
		VertexBuffer(uint64_t size);
		VertexBuffer(uint64_t size, bool copyTarget);

		virtual ~VertexBuffer() = default;
	private:
		NRIBuffer m_Buffer;
		Ref<RenderCommandBuffer> m_CommandList;

		uint64_t m_Size = 0;
		Buffer m_LocalData; // unused for now
	};



}
