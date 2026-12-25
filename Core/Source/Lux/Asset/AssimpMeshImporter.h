// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Asset/AssetMetadata.h"
#include "Lux/Core/Base.h"
#include "Lux/Renderer/Mesh.h"

#include <assimp/scene.h>
#include <filesystem>
#include <vector>

namespace Lux
{
	// Imports a mesh file from disk using the Assimp library and populates
	// a MeshSource asset with vertices, indices, submeshes and basic material handles.
	class AssimpMeshImporter
	{
	public:
		explicit AssimpMeshImporter(const std::filesystem::path& path);

		// Load the mesh source.  Returns nullptr on failure.
		Ref<MeshSource> ImportToMeshSource(bool generateLightmapUVs, const MeshImportOptions& options = {});

		static std::vector<std::filesystem::path> GetReferencedTexturePaths(const std::filesystem::path& path);

	private:
		// `placedSubmeshes` marks submeshes a node already references; a further reference gets a
		// submesh of its own (see TraverseNodes).
		void TraverseNodes(Ref<MeshSource> meshSource, aiNode* node, const glm::mat4& parentTransform, uint32_t parentIndex,
			std::vector<bool>& placedSubmeshes);

		std::filesystem::path m_Path;
	};
}
