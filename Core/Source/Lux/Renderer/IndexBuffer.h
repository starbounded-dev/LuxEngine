// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Core/Ref.h"
#include "Lux/Core/Buffer.h"

#include "RendererTypes.h"
#include "RenderCommandBuffer.h"

#include "Lux/Renderer/RHI/RHIResources.h"


namespace Lux {

	class IndexBuffer : public RefCounted
	{
	public:
		static Ref<IndexBuffer> Create(const Buffer buffer) { return Ref<IndexBuffer>::Create(buffer); }
		static Ref<IndexBuffer> Create(uint64_t size) { return Ref<IndexBuffer>::Create(size); }
		static Ref<IndexBuffer> Create16Bit(const Buffer buffer) { Ref<IndexBuffer> result = Create(buffer); result->m_Is16Bit = true; return result; }

		void SetData(void* buffer, uint64_t size, uint64_t offset = 0);

		uint64_t GetSize() const { return m_Size; }
		uint32_t GetCount() const { return (uint32_t)(m_Size / (m_Is16Bit ? sizeof(uint16_t) : sizeof(uint32_t))); }
		bool Is16Bit() const { return m_Is16Bit; }

		nri::Buffer* GetRHIBuffer() const { return m_Buffer.Get(); }
		const NRIBuffer& GetBuffer() const { return m_Buffer; }
	public:
		IndexBuffer(const Buffer buffer);
		IndexBuffer(uint64_t size);

		virtual ~IndexBuffer() = default;
	private:
		NRIBuffer m_Buffer;
		Ref<RenderCommandBuffer> m_CommandList;

		uint64_t m_Size = 0;
		bool m_Is16Bit = false;
	};

}

