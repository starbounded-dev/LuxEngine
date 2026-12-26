// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Core/Base.h"
#include "Lux/Core/Buffer.h"
#include "Lux/Asset/Asset.h"
#include "Lux/Renderer/Image.h"


#include <filesystem>

namespace Lux {

	enum class TextureResidency : uint8_t;
	class TextureStreamSource;

	enum class TextureCompressionFormat
	{
		None = 0,
		BC1,
		BC3,
		BC5,
		BC7
	};

	enum class TextureMipPolicy
	{
		FullChain = 0,
		DistanceBias,
		Streaming
	};

	struct TextureSpecification
	{
		ImageFormat Format = ImageFormat::RGBA;
		uint32_t Width = 1;
		uint32_t Height = 1;
		TextureWrap SamplerWrap = TextureWrap::Repeat;
		TextureFilter SamplerFilter = TextureFilter::Linear;
		float MaxAnisotropy = 1.0f;

		bool GenerateMips = true;
		TextureMipPolicy MipPolicy = TextureMipPolicy::FullChain;
		float MipBias = 0.0f;
		bool Storage = false;
		bool StoreLocally = false;
		bool FlipVertically = true;
		TextureCompressionFormat Compression = TextureCompressionFormat::None;
		uint32_t MaxSize = 0;          // 8-bit file sources are halved until no side exceeds it; 0 = no limit
		uint32_t StoredMips = 1;       // above 1, the pixel data holds this whole chain and none is generated
		bool SourceIsColor = true;     // compressed mips are averaged in linear light
		bool ForceLinear = false;      // never read as sRGB, whatever slot samples it

		std::string DebugName;
	};

	class Texture : public RendererResource
	{
	public:
		virtual ~Texture() {}

		// The NRI texture (renderer-internal); null when there is none.
		virtual nri::Texture* GetHandle() const = 0;

		virtual ImageFormat GetFormat() const = 0;
		virtual uint32_t GetWidth() const = 0;
		virtual uint32_t GetHeight() const = 0;
		virtual glm::uvec2 GetSize() const = 0;

		virtual uint32_t GetMipLevelCount() const = 0;
		virtual std::pair<uint32_t, uint32_t> GetMipSize(uint32_t mip) const = 0;

		virtual uint64_t GetHash() const = 0;

		virtual TextureType GetType() const = 0;
	};

	class Texture2D : public Texture
	{
	public:
		static Ref<Texture2D> Create(const TextureSpecification& specification) { return Ref<Texture2D>::Create(specification); }
		static Ref<Texture2D> Create(const TextureSpecification& specification, const std::filesystem::path& filepath) { return Ref<Texture2D>::Create(specification, filepath); }
		static Ref<Texture2D> Create(const TextureSpecification& specification, Buffer imageData) { return Ref<Texture2D>::Create(specification, imageData); }
		static Ref<Texture2D> CreateStreamed(TextureResidency mode, const TextureSpecification& specification, Buffer imageData);
		// The first half of Create(specification, filepath): reads and decodes the file, and makes no GPU object. Any thread.
		// The texture is unusable until Realize() has run (on the main thread). Used by the asset thread, so a scene's
		// textures are decoded off the main thread and reach the GPU a few at a time (EditorAssetManager::SyncWithAssetThread).
		static Ref<Texture2D> CreateDecoded(const TextureSpecification& specification, const std::filesystem::path& filepath);
		// The second half: creates the image, uploads the pixels and builds the mip chain. Main thread. No-op when done.
		void Realize();
		bool IsRealized() const { return m_Image != nullptr; }
		const Ref<TextureStreamSource>& GetStreamSource() const { return m_StreamSource; }

		virtual ResourceDescriptorInfo GetDescriptorInfo() const override { return m_Image->GetDescriptorInfo(); }

		const TextureSpecification& GetSpecification() const { return m_Specification; }
		// The decoded pixels of a texture from CreateDecoded that has not been realized yet.
		Buffer GetDecodedData() const { return m_ImageData; }
		// The file's size before MaxSize, which sprite sheet rectangles are measured in.
		glm::uvec2 GetSourceSize() const { return m_SourceSize.x ? m_SourceSize : GetSize(); }

		// reinterpret the given texture's data as if it was sRGB. With an alpha cutoff (0 = none), the
		// mip chain keeps mip 0's alpha-test coverage at that cutoff (see GenerateMips).
		static Ref<Texture2D> CreateFromSRGB(Ref<Texture2D> texture, float alphaCoverageCutoff = 0.0f);

		void CreateFromFile(const TextureSpecification& specification, const std::filesystem::path& filepath);
		void CreateFromBuffer(const TextureSpecification& specification, Buffer data = Buffer());

		void ReplaceFromFile(const TextureSpecification& specification, const std::filesystem::path& filepath);

		void Invalidate();

		void Resize(const glm::uvec2& size);
		void Resize(const uint32_t width, const uint32_t height);

		virtual nri::Texture* GetHandle() const override { return m_Image->GetHandle(); }
		virtual ImageFormat GetFormat() const override { return m_Specification.Format; }
		virtual uint32_t GetWidth() const override { return m_Specification.Width; }
		virtual uint32_t GetHeight() const override { return m_Specification.Height; }
		virtual glm::uvec2 GetSize() const override { return { m_Specification.Width, m_Specification.Height }; }

		Ref<Image2D> GetImage() const { return m_Image; }

		void Lock();
		void Unlock();

		Buffer GetWriteableBuffer();

		virtual TextureType GetType() const override { return TextureType::Texture2D; }

		bool Loaded() const { return m_Image && m_Image->IsValid(); }
		const std::filesystem::path& GetPath() const;
		uint32_t GetMipLevelCount() const;
		virtual std::pair<uint32_t, uint32_t> GetMipSize(uint32_t mip) const;

		// With an alpha cutoff (SRGBA textures; 0 = none), each mip's alpha is rescaled so the share of
		// texels at or above the cutoff matches mip 0's: Castano's coverage-preserving mips, which
		// keep alpha-tested foliage from thinning out with distance.
		void GenerateMips(float alphaCoverageCutoff = 0.0f);
		void CopyToHostBuffer(Buffer& buffer);

		void SetData(Buffer buffer);

		static AssetType GetStaticType() { return AssetType::Texture; }
		virtual AssetType GetAssetType() const override { return GetStaticType(); }

		virtual uint64_t GetHash() const { return reinterpret_cast<uint64_t>(m_Image->GetHandle()); }
	public:
		Texture2D(const TextureSpecification& specification, const std::filesystem::path& filepath);
		Texture2D(const TextureSpecification& specification, Buffer data = Buffer());
		struct DecodeOnlyTag {};
		Texture2D(const TextureSpecification& specification, const std::filesystem::path& filepath, DecodeOnlyTag);

		virtual ~Texture2D();
	private:
		// CreateFromFile without the GPU half: reads and decodes the file into m_ImageData.
		void DecodeFromFile(const TextureSpecification& specification, const std::filesystem::path& filepath);
		// Applies MaxSize and Compression to freshly decoded 8-bit pixels.
		void ProcessDecodedData();
		uint32_t GetImageMipCount() const;

		TextureSpecification m_Specification;
		std::filesystem::path m_Path;

		Buffer m_ImageData;

		// What CreateFromFile reads from its `specification` argument after decoding (the member copy can differ: an empty
		// debug name is replaced by the path there), kept for Realize().
		std::string m_RealizeDebugName;

		Ref<Image2D> m_Image;
		Ref<TextureStreamSource> m_StreamSource;
		glm::uvec2 m_SourceSize{ 0 };
	};

	class TextureCube : public Texture
	{
	public:
		static Ref<TextureCube> Create(const TextureSpecification& specification, Buffer imageData = Buffer()) { return Ref<TextureCube>::Create(specification, imageData); }
		virtual TextureType GetType() const override { return TextureType::TextureCube; }

		virtual ResourceDescriptorInfo GetDescriptorInfo() const override { return m_Image->GetDescriptorInfo(); }

		static AssetType GetStaticType() { return AssetType::EnvMap; }
		virtual AssetType GetAssetType() const override { return GetStaticType(); }

		void Release();

		virtual nri::Texture* GetHandle() const override { return m_Image->GetHandle(); }
		virtual ImageFormat GetFormat() const override { return m_Specification.Format; }

		virtual uint32_t GetWidth() const override { return m_Specification.Width; }
		virtual uint32_t GetHeight() const override { return m_Specification.Height; }
		virtual glm::uvec2 GetSize() const override { return { m_Specification.Width, m_Specification.Height }; }

		virtual uint32_t GetMipLevelCount() const override;
		virtual std::pair<uint32_t, uint32_t> GetMipSize(uint32_t mip) const override;

		virtual uint64_t GetHash() const override { return reinterpret_cast<uint64_t>(GetHandle()); }

		Ref<Image2D> GetImage() const { return m_Image; }

		void GenerateMips();

		void CopyToHostBuffer(Buffer& buffer);
		void CopyFromBuffer(const Buffer& buffer, uint32_t mips);

		TextureSubresourceRange CreateImageViewSingleMip(uint32_t mip);
	public:
		TextureCube(const TextureSpecification& specification, Buffer data);

		virtual ~TextureCube();
	private:
		void Invalidate();
	private:
		TextureSpecification m_Specification;

		Ref<Image2D> m_Image;

		bool m_MipsGenerated = false;

		Buffer m_LocalStorage;
		uint64_t m_GPUAllocationSize = 0;

		Ref<RenderCommandBuffer> m_CommandList;
	};

}
