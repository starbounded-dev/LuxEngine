// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include <cstdint>
#include <vector>

// CPU mip chains and BC7 / BC5 encoding for 8-bit RGBA textures. Standard library only, so the tests
// compile it without the engine.
namespace Lux::TextureCompression {

	// What the bytes mean, which decides how smaller levels are averaged.
	enum class Content
	{
		Color,  // sRGB-encoded colour: averaged in linear light, stored sRGB-encoded
		Data,   // linear values, averaged as they are
		Normal  // tangent-space normals: averaged, then made unit length again
	};

	struct Image
	{
		uint32_t Width = 0;
		uint32_t Height = 0;
		std::vector<uint8_t> Pixels; // RGBA8, rows tightly packed
	};

	// The next smaller level: each side halved, rounded down, never below 1.
	Image Halve(const Image& source, Content content);

	// Halves until neither side exceeds maxSize (0 = no limit).
	Image Shrink(Image image, uint32_t maxSize, Content content);

	// Every level from `image` down to 1x1 as BC7 blocks (or BC5 from red and green), mips back to back.
	std::vector<uint8_t> EncodeChain(Image image, bool bc5, Content content, uint32_t& outMipCount);

	// One 4x4 block of RGBA8 texels (64 bytes, row by row) into 16 bytes.
	void EncodeBlockBC7(const uint8_t* rgba, uint8_t* out);
	void EncodeBlockBC5(const uint8_t* rgba, uint8_t* out);
}
