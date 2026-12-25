// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "ImportSettingsSelfTest.h"

#include "Lux/Asset/AssetManager.h"
#include "Lux/Asset/AssetManager/EditorAssetManager.h"
#include "Lux/Project/Project.h"
#include "Lux/Renderer/MaterialAsset.h"
#include "Lux/Renderer/Mesh.h"

#include <chrono>
#include <fstream>
#include <iterator>
#include <thread>

namespace Lux {

	namespace {

		std::string Read(const std::filesystem::path& path)
		{
			std::ifstream stream(path, std::ios::binary);
			return { std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>() };
		}

		// Writes rather than copies: a copy keeps the source's write time.
		void Overwrite(const std::filesystem::path& target, const std::filesystem::path& source)
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(1100));
			const std::string bytes = Read(source);
			std::ofstream(target, std::ios::binary | std::ios::trunc) << bytes;
		}
	}

	bool RunImportSettingsSelfTest(const std::filesystem::path& project, std::vector<std::string>& failures)
	{
		auto manager = Project::GetEditorAssetManager();
		const std::filesystem::path assets = project / "Assets";
		const auto check = [&](bool condition, const char* what)
		{
			if (!condition)
				failures.emplace_back(what);
			LUX_CORE_INFO_TAG("ImportTest", "{} {}", condition ? "PASS" : "FAIL", what);
		};

		// Runs the editor's per-frame asset work until the condition holds, ten seconds at most.
		const auto waitFor = [&](const auto& condition)
		{
			for (int i = 0; i < 100; i++)
			{
				manager->PollSourceFiles();
				manager->SyncWithAssetThread();
				if (condition())
					return true;
				std::this_thread::sleep_for(std::chrono::milliseconds(100));
			}
			return false;
		};
		const auto loaded = [&](AssetHandle handle) { return manager->GetMetadata(handle).IsDataLoaded; };

		// Textures
		const AssetHandle texture = manager->ImportAsset(assets / "Colour.png");
		Ref<Texture2D> image = AssetManager::GetAsset<Texture2D>(texture);
		check(image && image->GetWidth() == 256 && image->GetHeight() == 128 && image->GetFormat() == ImageFormat::RGBA,
			"a texture imports with its own size, uncompressed");
		if (!image)
			return false;

		TextureImportOptions options;
		options.Compression = TextureImportCompression::BC7;
		options.MaxSize = 64;
		options.PointFilter = true;
		check(manager->SetImportOptions(texture, options) && waitFor([&] { return loaded(texture); }), "new texture settings re-import it");
		image = AssetManager::GetAsset<Texture2D>(texture);
		check(image && image->GetFormat() == ImageFormat::BC7 && image->GetWidth() == 64 && image->GetHeight() == 32,
			"BC7 and max size apply");
		check(image && image->GetSourceSize() == glm::uvec2(256, 128), "the source size is kept for sprite sheets");
		check(image && image->GetSpecification().SamplerFilter == TextureFilter::Nearest, "the point filter applies");
		const Ref<Texture2D> srgb = MaterialAsset::GetSRGBTexture(texture, image);
		check(srgb && srgb->GetFormat() == ImageFormat::BC7_SRGB && srgb->GetImage()->GetSpecification().Mips == 7,
			"a colour slot gets the compressed sRGB chain");

		options.Compression = TextureImportCompression::BC5;
		options.ColorSpace = TextureImportColorSpace::Linear;
		options.MaxSize = 0;
		check(manager->SetImportOptions(texture, options) && waitFor([&] { return loaded(texture); }), "changing them again re-imports");
		image = AssetManager::GetAsset<Texture2D>(texture);
		check(image && image->GetFormat() == ImageFormat::BC5 && image->GetWidth() == 256, "BC5 at the source size applies");

		manager->DeserializeAssetRegistry();
		check(manager->GetMetadata(texture).TextureImport == options, "the settings survive a registry reload");

		// A changed source file
		image = AssetManager::GetAsset<Texture2D>(texture);
		manager->PollSourceFiles();
		Overwrite(assets / "Colour.png", project / "Colour2.png");
		check(waitFor([&]
			{
				if (!loaded(texture))
					return false;
				const Ref<Texture2D> current = AssetManager::GetAsset<Texture2D>(texture);
				return current && current->GetSourceSize() == glm::uvec2(32, 16);
			}), "a saved texture file is re-imported on its own, with its settings");

		// Meshes: a box 1 x 2 x 3
		const AssetHandle mesh = manager->ImportAsset(assets / "Box.obj");
		const auto extent = [&]() -> glm::vec3
		{
			const Ref<MeshSource> source = AssetManager::GetAsset<MeshSource>(mesh);
			return source ? source->GetBoundingBox().Max - source->GetBoundingBox().Min : glm::vec3(0.0f);
		};
		const auto is = [](const glm::vec3& a, const glm::vec3& b) { return glm::all(glm::lessThan(glm::abs(a - b), glm::vec3(0.001f))); };
		check(is(extent(), { 1, 2, 3 }), "a mesh imports at its own size");

		std::filesystem::path material;
		for (const auto& entry : std::filesystem::recursive_directory_iterator(assets / "Materials"))
		{
			if (entry.path().extension() == ".lmat")
				material = entry.path();
		}
		check(!material.empty(), "the mesh made a material");
		const std::string edited = Read(material) + "# edited by the user\n";
		std::ofstream(material, std::ios::binary | std::ios::trunc) << edited;

		MeshImportOptions meshOptions;
		meshOptions.Scale = 2.0f;
		check(manager->SetImportOptions(mesh, meshOptions) && waitFor([&] { return loaded(mesh); }), "new mesh settings re-import it");
		check(is(extent(), { 2, 4, 6 }), "mesh scale applies");
		meshOptions.ZUp = true;
		check(manager->SetImportOptions(mesh, meshOptions) && waitFor([&] { return loaded(mesh); }), "the up axis re-imports it");
		check(is(extent(), { 2, 6, 4 }), "Z-up turns the source Z into up");
		check(Read(material) == edited, "a re-import keeps the edited material");

		manager->DeserializeAssetRegistry();
		check(manager->GetMetadata(mesh).MeshImport == meshOptions, "the mesh settings survive a registry reload");

		AssetManager::GetAsset<MeshSource>(mesh);
		manager->PollSourceFiles();
		Overwrite(assets / "Box.obj", project / "Box2.obj");
		check(waitFor([&] { return loaded(mesh) && is(extent(), { 4, 6, 4 }); }), "a saved mesh file is re-imported on its own");

		return failures.empty();
	}
}
