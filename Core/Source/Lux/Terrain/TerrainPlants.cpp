// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

// Trees, dead wood, rocks and grass on a generated terrain: a few meshes grown in code, placed by rules
// around the camera. Placement depends only on the seed and the position, so a plant never moves.
#include "lpch.h"
#include "Terrain.h"
#include "WorldMap.h"
#include "TerrainFoliage.h"

#include "Lux/Asset/AssetManager.h"
#include "Lux/Project/Project.h"
#include "Lux/Renderer/MaterialAsset.h"
#include "Lux/Renderer/Mesh.h"
#include "Lux/Renderer/RenderScene.h"
#include "Lux/Renderer/Texture.h"

#include "FastNoise.h"

#include <stb_image.h>
#include "meshoptimizer/meshoptimizer.h"

#include <cstring>
#include <fstream>
#include <unordered_map>

#include <glm/gtc/matrix_transform.hpp>

namespace Lux {

	namespace {

		enum PlantMesh : uint32_t { Trunk = 0, Crown0, Crown1, Crown2, Snag, FallenLog, Rock, Grass, BirchTrunk, BirchCrown, Bush, Fern, GrassCard, FootMark, TyreMark, Weed, Branches, Pebble, PlantMeshCount };

		uint32_t Hash(uint32_t a, uint32_t b, uint32_t c)
		{
			uint32_t h = a * 0x9E3779B9u ^ b * 0x85EBCA6Bu ^ c * 0xC2B2AE35u;
			h = (h ^ (h >> 16)) * 0x7FEB352Du;
			return h ^ (h >> 15);
		}

		// 0 to 1, a new value each call.
		float Next(uint32_t& state)
		{
			state = Hash(state, 0x2545F491u, 1u);
			return float(state >> 8) / 16777216.0f;
		}

		// Smooth random patches `metres` across, 0 to 1: what gathers plants into clumps and leaves clearings.
		float Patches(uint32_t seed, float x, float z, float metres)
		{
			const float u = x / metres, v = z / metres;
			const int32_t i = (int32_t)std::floor(u), j = (int32_t)std::floor(v);
			const float a = glm::smoothstep(0.0f, 1.0f, u - (float)i), b = glm::smoothstep(0.0f, 1.0f, v - (float)j);
			auto at = [&](int32_t di, int32_t dj) { return float(Hash(seed, uint32_t(i + di), uint32_t(j + dj)) >> 8) / 16777216.0f; };
			return glm::mix(glm::mix(at(0, 0), at(1, 0), a), glm::mix(at(0, 1), at(1, 1), a), b);
		}

		struct Builder
		{
			std::vector<Vertex> Vertices;
			std::vector<Lux::Index> Indices;

			// Flat shaded, so every triangle has its own vertices.
			void Triangle(const glm::vec3& a, const glm::vec3& b, const glm::vec3& c)
			{
				const glm::vec3 normal = glm::normalize(glm::cross(b - a, c - a));
				const glm::vec3 tangent = glm::normalize(b - a);
				const uint32_t first = (uint32_t)Vertices.size();
				for (const glm::vec3& position : { a, b, c })
					Vertices.push_back({ position, normal, tangent, glm::cross(normal, tangent), { position.x, position.y } });
				Indices.push_back({ first, first + 1, first + 2 });
			}

			// A two sided triangle with one given normal, so thin foliage is never black on its far side.
			void Soft(const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, const glm::vec3& normal)
			{
				for (const bool back : { false, true })
				{
					const uint32_t first = (uint32_t)Vertices.size();
					const glm::vec3 tangent = glm::normalize(c - a);
					for (const glm::vec3& position : { a, back ? c : b, back ? b : c })
						Vertices.push_back({ position, normal, tangent, glm::cross(normal, tangent), { position.x, position.y } });
					Indices.push_back({ first, first + 1, first + 2 });
				}
			}

			// A textured, two sided rectangle from `from` to `to`, `half` to each side, with one soft normal.
			// `inner`, if given, is the normal at `from`: turned from the sky, a branch is shaded towards its trunk.
			void Card(const glm::vec3& from, const glm::vec3& to, const glm::vec3& half, const glm::vec3& normal, const glm::vec3* inner = nullptr)
			{
				const glm::vec3 tangent = glm::normalize(to - from);
				const uint32_t first = (uint32_t)Vertices.size();
				const glm::vec3 corners[4] = { from - half, to - half, to + half, from + half };
				const glm::vec2 uvs[4] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
				for (int i = 0; i < 4; i++)
				{
					const glm::vec3 n = inner && (i == 0 || i == 3) ? *inner : normal;
					Vertices.push_back({ corners[i], n, tangent, glm::cross(n, tangent), uvs[i] });
				}
				Indices.push_back({ first, first + 1, first + 2 });
				Indices.push_back({ first, first + 2, first + 3 });
				Indices.push_back({ first, first + 2, first + 1 });
				Indices.push_back({ first, first + 3, first + 2 });
			}

			// Cards of leaves facing every way inside an ellipsoid, lit as one soft mass.
			void Sprays(const glm::vec3& centre, const glm::vec3& radius, int count, float size, uint32_t& random)
			{
				for (int k = 0; k < count; k++)
				{
					glm::vec3 p;
					do
						p = glm::vec3(Next(random), Next(random), Next(random)) * 2.0f - 1.0f;
					while (glm::dot(p, p) > 1.0f);
					const glm::vec3 at = centre + p * radius;
					const float a = 6.2831853f * Next(random), b = 2.0f * Next(random) - 1.0f;
					const glm::vec3 u = glm::normalize(glm::vec3(std::cos(a), b * 0.7f, std::sin(a))) * size;
					const glm::vec3 v = glm::normalize(glm::cross(u, glm::vec3(0.3f * b, 1.0f, 0.3f))) * size;
					Card(at - u, at + u, v, glm::normalize(p + glm::vec3(0.0f, 0.8f, 0.0f)));
				}
			}

			// A tapered round stick from `from` to `to`.
			void Stick(const glm::vec3& from, const glm::vec3& to, float radius, float tip, int sides = 8)
			{
				const glm::vec3 axis = glm::normalize(to - from);
				const glm::vec3 side = glm::normalize(glm::cross(axis, std::abs(axis.y) > 0.9f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0)));
				const glm::vec3 other = glm::cross(axis, side);
				for (int k = 0; k < sides; k++)
				{
					const float a = 6.2831853f * k / sides, b = 6.2831853f * (k + 1) / sides;
					const glm::vec3 da = side * std::cos(a) + other * std::sin(a), db = side * std::cos(b) + other * std::sin(b);
					const uint32_t first = (uint32_t)Vertices.size();
					Triangle(from + da * radius, from + db * radius, to + db * tip);
					Triangle(from + da * radius, to + db * tip, to + da * tip);
					// Bark runs up the stick, a metre of it to each repeat.
					const float u0 = float(k) / sides, u1 = float(k + 1) / sides, length = glm::length(to - from);
					const glm::vec2 uvs[6] = { { u0, 0 }, { u1, 0 }, { u1, length }, { u0, 0 }, { u1, length }, { u0, length } };
					for (int i = 0; i < 6; i++)
					{
						Vertex& vertex = Vertices[first + i];
						vertex.Texcoord = uvs[i];
						// Round shading, and a tangent frame that follows the bark.
						const float angle = 6.2831853f * uvs[i].x;
						vertex.Normal = side * std::cos(angle) + other * std::sin(angle);
						vertex.Tangent = other * std::cos(angle) - side * std::sin(angle);
						vertex.Binormal = axis;
					}
				}
			}

			// One ragged skirt of branches: a cone with a star-shaped rim.
			void Skirt(float base, float top, float radius, uint32_t& random)
			{
				constexpr int points = 22;
				glm::vec3 rim[points];
				for (int k = 0; k < points; k++)
				{
					const float angle = 6.2831853f * k / points;
					const float reach = radius * (k % 2 ? 0.55f + 0.2f * Next(random) : 0.85f + 0.3f * Next(random));
					rim[k] = { std::cos(angle) * reach, base - (k % 2 ? 0.0f : radius * 0.18f), std::sin(angle) * reach };
				}
				for (int k = 0; k < points; k++)
				{
					Triangle(rim[k], { 0.0f, top, 0.0f }, rim[(k + 1) % points]);
					Triangle(rim[(k + 1) % points], { 0.0f, base + (top - base) * 0.25f, 0.0f }, rim[k]); // underside
				}
			}
		};

		Builder Grow(uint32_t mesh, uint32_t seed)
		{
			Builder out;
			uint32_t random = Hash(seed, mesh, 7u);
			switch (mesh)
			{
			case Trunk:
				out.Stick({ 0, -0.5f, 0 }, { 0, 9.0f, 0 }, 0.3f, 0.08f);
				break;
			case Crown0: case Crown1: case Crown2: // whorls of drooping branches, then a leading shoot
			{
				const int whorls = 21 + int(mesh - Crown0) * 3;
				const float width = mesh == Crown1 ? 2.1f : mesh == Crown2 ? 2.5f : 2.9f;
				for (int w = 0; w < whorls; w++)
				{
					const float t = float(w) / whorls, y = 3.0f + t * 8.2f, turn = 6.2831853f * Next(random);
					for (int k = 0; k < 6; k++)
					{
						const float angle = turn + 6.2831853f * (k + 0.5f * Next(random)) / 6.0f;
						const float length = (width * (1.0f - t * 0.85f) + 0.35f) * (0.8f + 0.4f * Next(random));
						const glm::vec3 out_(std::cos(angle), 0.0f, std::sin(angle)), side(-out_.z, 0.0f, out_.x);
						// Rolled a little, so branches show from the side and not only from above.
						const float roll = (Next(random) - 0.5f) * 1.9f;
						const glm::vec3 half = (side * std::cos(roll) + glm::vec3(0.0f, std::sin(roll), 0.0f)) * (length * 0.5f);
						const glm::vec3 from(0.0f, y + Next(random) * 0.3f, 0.0f);
						// Low branches and the roots of all of them get less of the sky.
						const glm::vec3 outer = glm::normalize(out_ * 0.7f + glm::vec3(0.0f, 0.5f + 0.8f * t, 0.0f));
						const glm::vec3 deep = glm::normalize(out_ * 0.3f - glm::vec3(0.0f, 0.9f - t, 0.0f) + glm::vec3(0.0f, 0.2f, 0.0f));
						out.Card(from, from + out_ * length - glm::vec3(0.0f, length * (0.45f - 0.35f * t), 0.0f), half, outer, &deep);
					}
				}
				for (const glm::vec3 half : { glm::vec3(0.75f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, 0.75f) })
					out.Card({ 0.0f, 9.6f, 0.0f }, { 0.0f, 12.3f, 0.0f }, half, { 0.0f, 1.0f, 0.0f });
				break;
			}
			case Snag: // a dead tree: broken top and a few bare limbs
				out.Stick({ 0, -0.5f, 0 }, { 0.25f, 7.0f, 0.1f }, 0.32f, 0.12f);
				for (int k = 0; k < 5; k++)
				{
					const float y = 2.5f + 4.0f * Next(random), angle = 6.2831853f * Next(random);
					out.Stick({ 0.1f, y, 0 }, { std::cos(angle) * 1.6f, y + 0.4f + Next(random), std::sin(angle) * 1.6f }, 0.09f, 0.02f, 4);
				}
				break;
			case FallenLog:
				out.Stick({ -4.0f, 0.25f, 0 }, { 4.0f, 0.3f, 0.3f }, 0.34f, 0.2f);
				out.Stick({ -1.0f, 0.3f, 0 }, { -0.4f, 1.3f, 0.9f }, 0.1f, 0.03f, 4);
				out.Stick({ -4.0f, 0.25f, 0 }, { -4.5f, 0.9f, -0.5f }, 0.16f, 0.03f, 4);
				break;
			case Rock: case Pebble:
			{
				// A knocked-about octahedron, split once.
				const glm::vec3 p[6] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
				const int faces[8][3] = { { 0, 2, 4 }, { 4, 2, 1 }, { 1, 2, 5 }, { 5, 2, 0 }, { 0, 4, 3 }, { 4, 1, 3 }, { 1, 5, 3 }, { 5, 0, 3 } };
				auto lump = [&](glm::vec3 v)
				{
					v = glm::normalize(v);
					const glm::ivec3 key = glm::ivec3(glm::round(v * 100.0f));
					const float size = 0.7f + 0.6f * float(Hash((uint32_t)key.x + seed, (uint32_t)key.y, (uint32_t)key.z) >> 8) / 16777216.0f;
					return v * size * glm::vec3(1.3f, 0.75f, 1.0f);
				};
				for (const auto& face : faces)
				{
					const glm::vec3 a = p[face[0]], b = p[face[1]], c = p[face[2]];
					const glm::vec3 ab = lump(a + b), bc = lump(b + c), ca = lump(c + a);
					out.Triangle(lump(a), ab, ca);
					out.Triangle(ab, lump(b), bc);
					out.Triangle(ca, bc, lump(c));
					out.Triangle(ab, bc, ca);
				}
				for (Vertex& vertex : out.Vertices)
					vertex.Texcoord = glm::vec2(vertex.Position.x + vertex.Position.y, vertex.Position.z + vertex.Position.y) * 0.5f;
				break;
			}
			case Branches: // dead sticks lying about
				for (int k = 0; k < 5; k++)
				{
					const float angle = 6.2831853f * Next(random);
					const glm::vec3 at(Next(random) - 0.5f, 0.03f, Next(random) - 0.5f);
					out.Stick(at, at + glm::vec3(std::cos(angle), 0.05f, std::sin(angle)) * 0.7f, 0.025f, 0.008f, 4);
				}
				break;
			case Weed: case Grass: // a tuft of bent blades, seen from both sides
				for (int k = 0; k < 14; k++)
				{
					const float angle = 6.2831853f * Next(random), reach = 0.35f * Next(random), height = 0.25f + 0.35f * Next(random);
					const glm::vec3 foot(std::cos(angle) * reach, 0.0f, std::sin(angle) * reach);
					const glm::vec3 across(-std::sin(angle) * 0.025f, 0.0f, std::cos(angle) * 0.025f);
					const glm::vec3 tip = foot + glm::vec3(std::cos(angle) * height * 0.45f, height, std::sin(angle) * height * 0.45f);
					out.Soft(foot - across, foot + across, tip, { 0.0f, 1.0f, 0.0f });
				}
				break;
			case BirchTrunk:
				out.Stick({ 0, -0.5f, 0 }, { 0.3f, 7.5f, 0.15f }, 0.19f, 0.05f);
				for (int k = 0; k < 5; k++)
				{
					const float y = 3.0f + 4.0f * Next(random), angle = 6.2831853f * Next(random);
					out.Stick({ 0.15f, y, 0.05f }, { std::cos(angle) * 1.5f, y + 1.0f + Next(random), std::sin(angle) * 1.5f }, 0.06f, 0.01f, 4);
				}
				break;
			case BirchCrown:
				for (int k = 0; k < 7; k++)
				{
					const float angle = 6.2831853f * Next(random), y = 4.5f + 4.0f * Next(random);
					out.Sprays({ std::cos(angle) * 1.1f * Next(random), y, std::sin(angle) * 1.1f * Next(random) }, glm::vec3(1.1f, 0.9f, 1.1f), 14, 0.42f, random);
				}
				break;
			case Bush:
				for (int k = 0; k < 4; k++)
					out.Sprays({ Next(random) - 0.5f, 0.3f + 0.3f * Next(random), Next(random) - 0.5f }, glm::vec3(0.55f, 0.4f, 0.55f), 9, 0.3f, random);
				break;
			case Fern: // fronds that arch out from one crown, leaflets along each
				for (int k = 0; k < 9; k++)
				{
					const float angle = 6.2831853f * (k + Next(random) * 0.6f) / 9.0f, length = 0.6f + 0.4f * Next(random);
					const glm::vec3 out2(std::cos(angle), 0.0f, std::sin(angle)), across(-out2.z, 0.0f, out2.x);
					auto spine = [&](float t) { return out2 * (t * length) + glm::vec3(0.0f, (t * 1.5f - t * t * 1.3f) * length, 0.0f); };
					for (int i = 1; i < 8; i++)
					{
						const float t = i / 8.0f, wide = 0.17f * length * (1.0f - t * 0.8f);
						const glm::vec3 a = spine(t - 0.11f), b = spine(t + 0.09f); // overlapping, so a frond reads as one leaf
						out.Soft(a, spine(t) + across * wide + out2 * 0.05f, b, { 0.0f, 1.0f, 0.0f });
						out.Soft(b, spine(t) - across * wide + out2 * 0.05f, a, { 0.0f, 1.0f, 0.0f });
					}
				}
				break;
			}
			return out;
		}

		// A project's own scanned pictures, in Assets/World, stand in for the painted ones.
		bool LoadPicture(const char* name, FoliageImage& out)
		{
			const std::filesystem::path path = Project::GetActiveAssetDirectory() / "World" / name;
			int width = 0, height = 0, channels = 0;
			stbi_uc* pixels = std::filesystem::exists(path) ? stbi_load(path.string().c_str(), &width, &height, &channels, 4) : nullptr;
			if (!pixels)
				return false;
			out = { (uint32_t)width, (uint32_t)height, {} };
			out.Pixels.assign((const uint32_t*)pixels, (const uint32_t*)pixels + (size_t)width * height);
			stbi_image_free(pixels);
			return true;
		}

		// A scanned model made by tools/samples/fetch_wilds_assets.py: "LXM1", the two counts, then position,
		// normal and uv for every vertex, then the indices. Thinned to about `triangles`; leaves get a back face.
		bool LoadScan(const char* name, uint32_t triangles, bool leaves, Builder& out)
		{
			std::ifstream file(Project::GetActiveAssetDirectory() / "World" / name, std::ios::binary);
			char magic[4]{};
			uint32_t vertexCount = 0, indexCount = 0;
			file.read(magic, 4);
			file.read((char*)&vertexCount, 4);
			file.read((char*)&indexCount, 4);
			if (!file || std::memcmp(magic, "LXM1", 4) != 0 || vertexCount < 3 || vertexCount > 1000000 || indexCount < 3 || indexCount > 3000000)
				return false;
			struct Point { glm::vec3 Position, Normal; glm::vec2 Texcoord; };
			std::vector<Point> points(vertexCount);
			std::vector<uint32_t> indices(indexCount);
			file.read((char*)points.data(), points.size() * sizeof(Point));
			file.read((char*)indices.data(), indices.size() * sizeof(uint32_t));
			if (!file || std::any_of(indices.begin(), indices.end(), [&](uint32_t index) { return index >= vertexCount; }))
				return false;
			if (indices.size() > (size_t)triangles * 3)
			{
				std::vector<uint32_t> thinned(indices.size());
				thinned.resize(meshopt_simplify(thinned.data(), indices.data(), indices.size(), &points[0].Position.x, points.size(), sizeof(Point), (size_t)triangles * 3, 0.05f));
				indices = std::move(thinned);
			}

			// Only the vertices still used, with tangents from the uvs.
			std::vector<uint32_t> moved(vertexCount, ~0u);
			out = {};
			for (uint32_t& index : indices)
			{
				if (moved[index] == ~0u)
				{
					moved[index] = (uint32_t)out.Vertices.size();
					const Point& p = points[index];
					out.Vertices.push_back({ p.Position, p.Normal, glm::vec3(0.0f), glm::vec3(0.0f), p.Texcoord });
				}
				index = moved[index];
			}
			for (size_t i = 0; i + 2 < indices.size(); i += 3)
			{
				Vertex* v[3] = { &out.Vertices[indices[i]], &out.Vertices[indices[i + 1]], &out.Vertices[indices[i + 2]] };
				const glm::vec3 a = v[1]->Position - v[0]->Position, b = v[2]->Position - v[0]->Position;
				const glm::vec2 s = v[1]->Texcoord - v[0]->Texcoord, t = v[2]->Texcoord - v[0]->Texcoord;
				const float area = s.x * t.y - t.x * s.y;
				if (std::abs(area) > 1.0e-12f)
				{
					for (Vertex* vertex : v)
					{
						vertex->Tangent += (a * t.y - b * s.y) / area;
						vertex->Binormal += (b * s.x - a * t.x) / area;
					}
				}
				out.Indices.push_back({ indices[i], indices[i + 1], indices[i + 2] });
				if (leaves)
					out.Indices.push_back({ indices[i], indices[i + 2], indices[i + 1] });
			}
			for (Vertex& vertex : out.Vertices)
			{
				auto across = [&](const glm::vec3& v, const glm::vec3& fallback)
				{
					const glm::vec3 flat = v - vertex.Normal * glm::dot(v, vertex.Normal);
					return glm::dot(flat, flat) > 1.0e-12f ? glm::normalize(flat) : fallback;
				};
				vertex.Tangent = across(vertex.Tangent, { 1.0f, 0.0f, 0.0f });
				vertex.Binormal = across(vertex.Binormal, { 0.0f, 0.0f, 1.0f });
			}
			return true;
		}

		struct Ring
		{
			float Cell;   // metres between candidate spots
			float Radius; // metres around the camera
		};

	}

	float Terrain::ForestDensity(uint32_t seed, float x, float z, float height, float up)
	{
		// shortcut: one forest noise shared by painting and planting; species by place come with biomes.
		// PlacePlants runs on a worker while the main thread can paint the same world.
		thread_local uint32_t s_Seed = ~0u;
		thread_local FastNoise s_Noise;
		if (s_Seed != seed)
		{
			s_Seed = seed;
			s_Noise = FastNoise((int)(seed * 0x9E3779B9u + 17u));
			s_Noise.SetNoiseType(FastNoise::PerlinFractal);
			s_Noise.SetFractalOctaves(4);
			s_Noise.SetFrequency(1.0f / 420.0f);
		}
		// The second, finer reading ravels the edge of each wood.
		const float patch = glm::smoothstep(-0.03f, 0.09f, s_Noise.GetNoise(x, z) + 0.16f * s_Noise.GetNoise(x * 8.0f, z * 8.0f));
		return patch * glm::smoothstep(0.72f, 0.85f, up) * (1.0f - glm::smoothstep(1400.0f, 1750.0f, height));
	}

	namespace {

		AssetHandle MakeTexture(const FoliageImage& image, const char* name, std::vector<AssetHandle>& owned)
		{
			TextureSpecification spec;
			spec.Format = ImageFormat::RGBA;
			spec.Width = image.Width;
			spec.Height = image.Height;
			spec.SamplerWrap = TextureWrap::Clamp;
			spec.DebugName = name;
			Ref<Texture2D> texture = Texture2D::Create(spec, Buffer(image.Pixels.data(), (uint64_t)image.Pixels.size() * sizeof(uint32_t)));
			texture->Handle = {};
			AssetManager::AddMemoryOnlyAsset(texture);
			owned.push_back(texture->Handle);
			return texture->Handle;
		}

		// A matte memory material; with a `cutout` texture, cut out along its alpha and seen from both sides.
		AssetHandle MakeMaterial(const glm::vec3& colour, AssetHandle texture, std::vector<AssetHandle>& owned, bool cutout = true, AssetHandle normal = 0)
		{
			auto material = Ref<MaterialAsset>::Create(false);
			material->SetAlbedoColor(colour);
			material->SetRoughness(0.95f);
			material->SetMetalness(0.0f);
			if (normal)
			{
				material->SetNormalMap(normal);
				material->SetUseNormalMap(true);
			}
			if (texture && !cutout)
				material->SetAlbedoMap(texture);
			else if (texture)
			{
				MaterialSurfaceParameters surface = material->GetSurfaceParameters();
				surface.AlphaMode = MaterialAlphaMode::Cutout;
				surface.AlphaThreshold = 0.4f;
				// Leaves let light through and barely shine. Each card has a face for each side instead of
				// TwoSided, which would turn the soft normal downward on the far side and black it out.
				surface.Specular = 0.0f;
				surface.DiffuseTransmission = 0.35f;
				surface.DiffuseTransmissionColor = { 0.45f, 0.55f, 0.28f };
				material->SetSurfaceParameters(surface);
				material->SetAlbedoMap(texture);
			}
			AssetManager::AddMemoryOnlyAsset(material);
			owned.push_back(material->Handle);
			return material->Handle;
		}

		// White bark with the short dark bands and scars of a birch, one repeat round the trunk and a metre up it.
		FoliageImage PaintBirchBark(uint32_t seed)
		{
			FoliageImage out{ 128, 256, {} };
			uint32_t random = Hash(seed, 401u, 1u);
			out.Pixels.resize((size_t)out.Width * out.Height);
			auto pack = [](float r, float g, float b) { return glm::packUnorm4x8({ r, g, b, 1.0f }); };
			for (uint32_t y = 0; y < out.Height; y++)
			{
				for (uint32_t x = 0; x < out.Width; x++)
				{
					const float shade = 0.82f + 0.18f * Patches(seed + 402u, float(x), float(y), 17.0f) - 0.1f * Next(random);
					out.Pixels[(size_t)y * out.Width + x] = pack(shade, shade * 0.98f, shade * 0.93f);
				}
			}
			for (int dash = 0; dash < 90; dash++)
			{
				const uint32_t x0 = uint32_t(Next(random) * out.Width), y0 = uint32_t(Next(random) * out.Height);
				const float big = Next(random);
				const uint32_t width = 4 + uint32_t(big * big * 40), height = 1 + uint32_t(big * big * big * 8);
				const float dark = 0.1f + 0.25f * Next(random);
				for (uint32_t y = 0; y < height; y++)
				{
					for (uint32_t x = 0; x < width; x++)
						out.Pixels[(size_t)((y0 + y) % out.Height) * out.Width + (x0 + x) % out.Width] = pack(dark, dark * 0.95f, dark * 0.9f);
				}
			}
			return out;
		}

		// `count` upright cards around one spot, `half` to each side.
		Builder GrassCards(float half = 0.6f, float height = 0.65f, int count = 2)
		{
			Builder out;
			const glm::vec3 up(0.0f, 1.0f, 0.0f);
			for (int k = 0; k < count; k++)
			{
				const float angle = 3.14159265f * float(k) / float(count);
				const glm::vec3 side = glm::vec3(std::cos(angle), 0.0f, std::sin(angle)) * half;
				const uint32_t first = (uint32_t)out.Vertices.size();
				const glm::vec3 corners[4] = { -side, side, side + up * height, -side + up * height };
				const glm::vec2 uvs[4] = { { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 1.0f, 1.0f }, { 0.0f, 1.0f } };
				const glm::vec3 tangent = glm::normalize(side);
				for (int i = 0; i < 4; i++)
					out.Vertices.push_back({ corners[i], up, tangent, glm::cross(up, tangent), uvs[i] });
				out.Indices.push_back({ first, first + 1, first + 2 });
				out.Indices.push_back({ first, first + 2, first + 3 });
				out.Indices.push_back({ first, first + 2, first + 1 });
				out.Indices.push_back({ first, first + 3, first + 2 });
			}
			return out;
		}

		// A footprint or a length of tyre track: a flat mark, facing up.
		Builder Mark(float halfWidth, float halfLength)
		{
			Builder out;
			for (const glm::vec2 p : { glm::vec2(-halfWidth, halfLength), glm::vec2(halfWidth, halfLength), glm::vec2(halfWidth, -halfLength), glm::vec2(-halfWidth, -halfLength) })
				out.Vertices.push_back({ { p.x, 0.0f, p.y }, { 0.0f, 1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f } });
			out.Indices.push_back({ 0, 1, 2 });
			out.Indices.push_back({ 0, 2, 3 });
			return out;
		}

		// The far card's picture holds this much of a tree: metres to each side and up.
		constexpr float ImpostorHalfWidth = 3.2f, ImpostorHeight = 12.5f;
		constexpr uint32_t ImpostorTiles = 4, ImpostorTileWidth = 128; // three spruces and a birch

	}

	void Terrain::BuildPlantMeshes()
	{
		const std::array<glm::vec3, PlantMeshCount> colours = { {
			{ 0.23f, 0.15f, 0.09f }, { 0.62f, 0.68f, 0.6f }, { 0.74f, 0.72f, 0.54f }, { 0.55f, 0.65f, 0.66f },
			{ 0.42f, 0.38f, 0.33f }, { 0.30f, 0.22f, 0.14f }, { 0.36f, 0.35f, 0.33f }, { 0.24f, 0.38f, 0.10f },
			{ 0.72f, 0.70f, 0.64f }, { 1.0f, 1.0f, 0.9f }, { 0.55f, 0.65f, 0.55f }, { 0.20f, 0.42f, 0.11f }, { 1.0f, 1.0f, 1.0f }, { 0.05f, 0.04f, 0.03f }, { 0.05f, 0.04f, 0.03f }, { 0.20f, 0.40f, 0.10f }, { 0.16f, 0.11f, 0.07f }, { 0.36f, 0.33f, 0.29f } } };
		// Each picture is the project's scanned one when it has it, else painted here.
		FoliageImage branch, spray, tuft, bark, stone;
		const bool scannedBranch = LoadPicture("spruce.png", branch), scannedSpray = LoadPicture("leaves.png", spray);
		const bool hasTuft = LoadPicture("grass.png", tuft);
		const bool hasBark = LoadPicture("bark.jpg", bark), hasStone = LoadPicture("stone.jpg", stone);
		if (!scannedBranch)
			branch = PaintSpruceBranch(m_PlantSeed);
		if (!scannedSpray)
			spray = PaintLeafSpray(m_PlantSeed);
		FoliageImage paintedBranch = branch, paintedSpray = spray;
		if (!scannedBranch)
			BleedColour(paintedBranch, { 0.16f, 0.30f, 0.13f });
		if (!scannedSpray)
			BleedColour(paintedSpray, { 0.36f, 0.50f, 0.15f });
		const AssetHandle branchTexture = MakeTexture(paintedBranch, "Spruce branch", m_PlantAssets);
		const AssetHandle sprayTexture = MakeTexture(paintedSpray, "Leaf spray", m_PlantAssets);
		const AssetHandle tuftTexture = hasTuft ? MakeTexture(tuft, "Grass tuft", m_PlantAssets) : AssetHandle(0);
		const AssetHandle barkTexture = hasBark ? MakeTexture(bark, "Bark", m_PlantAssets) : AssetHandle(0);
		const AssetHandle birchTexture = MakeTexture(PaintBirchBark(m_PlantSeed), "Birch bark", m_PlantAssets);
		const AssetHandle stoneTexture = hasStone ? MakeTexture(stone, "Stone", m_PlantAssets) : AssetHandle(0);

		auto loadTexture = [&](const std::string& name)
		{
			FoliageImage image;
			return LoadPicture(name.c_str(), image) ? MakeTexture(image, name.c_str(), m_PlantAssets) : AssetHandle(0);
		};
		const AssetHandle branchNormal = scannedBranch ? loadTexture("spruce_n.png") : AssetHandle(0);
		const AssetHandle barkNormal = hasBark ? loadTexture("bark_n.jpg") : AssetHandle(0);
		// The meshes that can be scanned models: file name and how many triangles to keep.
		struct Scanned { uint32_t Mesh; const char* Name; uint32_t Triangles; bool Leaves; };
		constexpr Scanned scans[] = { { FallenLog, "log", 5000, false }, { Rock, "rock", 2000, false }, { Fern, "fern", 800, true },
			{ Bush, "bush", 2400, true }, { Weed, "weed", 3000, true }, { Branches, "branches", 1500, false } };

		std::vector<Builder> builders;
		for (uint32_t i = 0; i < PlantMeshCount; i++)
		{
			glm::vec3 colour = colours[i];
			AssetHandle texture = 0;
			bool cutout = true;
			Builder shape;
			AssetHandle normal = 0;
			const Scanned* scan = nullptr;
			for (const Scanned& candidate : scans)
			{
				if (candidate.Mesh == i && LoadScan((std::string(candidate.Name) + ".mesh").c_str(), candidate.Triangles, candidate.Leaves, shape))
					scan = &candidate;
			}
			const bool wooden = i == Trunk || i == Snag || i == FallenLog;
			if (scan)
			{
				texture = loadTexture(std::string(scan->Name) + (scan->Leaves ? ".png" : ".jpg"));
				normal = loadTexture(std::string(scan->Name) + "_n.jpg");
				cutout = scan->Leaves;
				colour = glm::vec3(1.0f);
			}
			else if (i == Crown0 || i == Crown1 || i == Crown2)
				texture = branchTexture, normal = branchNormal;
			else if (i == BirchCrown || i == Bush)
				texture = sprayTexture;
			else if (i == BirchTrunk)
				texture = birchTexture, cutout = false, colour = glm::vec3(0.75f);
			else if (wooden && hasBark)
				texture = barkTexture, cutout = false, colour = i == Snag ? glm::vec3(1.0f, 0.95f, 0.9f) : glm::vec3(0.8f);
			else if ((i == Rock || i == Pebble) && hasStone)
				texture = stoneTexture, cutout = false, colour = i == Pebble ? glm::vec3(1.5f, 1.55f, 1.65f) : glm::vec3(0.8f); // small stones read as soil when dark
			else if ((i == Grass || i == GrassCard) && hasTuft)
				texture = tuftTexture, colour = glm::vec3(1.0f);
			if (wooden && !scan)
				normal = barkNormal;

			if (scan)
				; // its shape is already loaded
			else if (i == Grass && hasTuft)
				shape = GrassCards(0.38f, 0.58f, 3);
			else if (i == GrassCard)
				shape = GrassCards();
			else if (i == FootMark || i == TyreMark)
				shape = i == FootMark ? Mark(0.07f, 0.16f) : Mark(0.16f, 0.6f);
			else
				shape = Grow(i, m_PlantSeed);

			// Without a scanned tuft, far grass is a picture of the near one.
			if (i == GrassCard && !hasTuft)
			{
				FoliageImage clump{ 128, 128, {} };
				clump.Pixels.assign((size_t)clump.Width * clump.Height, 0);
				std::vector<float> behind(clump.Pixels.size(), -1.0e9f);
				DrawImpostor(clump, behind, 0, clump.Width, 0.6f, 0.65f, builders[Grass].Vertices, builders[Grass].Indices, nullptr, colours[Grass]);
				BleedColour(clump, colours[Grass]);
				texture = MakeTexture(clump, "Grass impostor", m_PlantAssets);
			}
			const Builder& builder = builders.emplace_back(std::move(shape));
			const AssetHandle material = MakeMaterial(colour, texture, m_PlantAssets, cutout, normal);
			auto source = Ref<MeshSource>::Create(builder.Vertices, builder.Indices, glm::mat4(1.0f), false);
			source->GetMaterials().push_back(material);
			AssetManager::AddMemoryOnlyAsset(source);
			auto mesh = Ref<StaticMesh>::Create(source->Handle, false);
			AssetManager::AddMemoryOnlyAsset(mesh);
			m_PlantMeshes.push_back(mesh->Handle);
			m_PlantAssets.insert(m_PlantAssets.end(), { source->Handle, mesh->Handle });
		}

		// Impostors: each kind of tree drawn once, from the side, for the far forest to show.
		FoliageImage atlas{ ImpostorTiles * ImpostorTileWidth, 256, {} };
		atlas.Pixels.assign((size_t)atlas.Width * atlas.Height, 0);
		std::vector<float> depth(atlas.Pixels.size(), -1.0e9f);
		for (uint32_t tile = 0; tile < ImpostorTiles; tile++)
		{
			const bool birch = tile == 3;
			auto draw = [&](uint32_t mesh, const FoliageImage* texture)
			{
				DrawImpostor(atlas, depth, tile * ImpostorTileWidth, ImpostorTileWidth, ImpostorHalfWidth, ImpostorHeight,
					builders[mesh].Vertices, builders[mesh].Indices, texture, colours[mesh]);
			};
			draw(birch ? BirchTrunk : Trunk, !birch && hasBark ? &bark : nullptr);
			draw(birch ? BirchCrown : Crown0 + tile, birch ? &spray : &branch);
		}
		BleedColour(atlas, { 0.14f, 0.27f, 0.12f });
		m_ImpostorTexture = MakeTexture(atlas, "Tree impostors", m_PlantAssets);
	}

	namespace {
		// Real trees fill whole tiles whose centre is within TreeRadius, and those tiles' stand-ins are hidden.
		constexpr float TreeCell = 6.5f, TreeRadius = 340.0f, FarTileSize = 250.0f;
		constexpr float FarCardOverlap = 48.0f; // stand-ins stay while the real trees of a tile appear
		constexpr float PlantSwayRadius = 18.0f;
		constexpr int32_t FarGroup = 4; // tiles each way in a distant group
		constexpr uint32_t TreeLayer = 1;
		constexpr size_t MaxTracks = 1500;

		uint64_t CellKey(int32_t cx, int32_t cz) { return (uint64_t(uint32_t(cx)) << 32) | uint32_t(cz); }
	}

	// The one spot a placement cell offers. Near and far plants both come from here, so they agree.
	bool Terrain::PlantSpot(uint32_t layer, float cell, int32_t cx, int32_t cz, uint32_t& random, glm::vec3& at, float& up) const
	{
		const float half = 0.5f * m_Size;
		random = Hash(m_PlantSeed + layer, (uint32_t)cx, (uint32_t)cz);
		at.x = (cx + Next(random)) * cell;
		at.z = (cz + Next(random)) * cell;
		if (std::abs(at.x) > half - 8.0f || std::abs(at.z) > half - 8.0f || !GetHeight(at.x, at.z, at.y))
			return false;
		up = GetSampleNormal((int32_t)((at.x + half) / GetSpacing()), (int32_t)((at.z + half) / GetSpacing())).y;
		return true;
	}

	// May a plant stand here? Not in water, on a road or in a cave.
	bool Terrain::IsOpenGround(const glm::vec3& at) const
	{
		float floor = 0.0f;
		return !IsUnderWater(at.x, at.z, at.y) && !IsRoad(at.x, at.z) && !IsHole(at.x, at.z) && !GetCaveFloor(at.x, at.z, floor, 8.0f);
	}

	// Everything within reach of the camera (local coordinates).
	std::vector<Terrain::PlantInstance> Terrain::PlacePlants(const glm::vec3& camera) const
	{
		std::vector<PlantInstance> plants;
		auto place = [&](const Ring& ring, uint32_t layer, auto&& grow)
		{
			const int32_t first = (int32_t)std::floor((camera.x - ring.Radius) / ring.Cell), last = (int32_t)std::floor((camera.x + ring.Radius) / ring.Cell);
			const int32_t front = (int32_t)std::floor((camera.z - ring.Radius) / ring.Cell), back = (int32_t)std::floor((camera.z + ring.Radius) / ring.Cell);
			for (int32_t cz = front; cz <= back; cz++)
			{
				for (int32_t cx = first; cx <= last; cx++)
				{
					uint32_t random = 0;
					glm::vec3 at{ 0.0f };
					float up = 1.0f;
					if (!PlantSpot(layer, ring.Cell, cx, cz, random, at, up)
						|| glm::length(glm::vec2(at.x - camera.x, at.z - camera.z)) > ring.Radius || !IsOpenGround(at))
						continue;
					// The low bits of the cell give each plant a name that stays while the camera moves.
					const uint64_t id = (uint64_t(layer) << 56) | (uint64_t(uint32_t(cx) & 0xFFFFFFu) << 28) | (uint32_t(cz) & 0xFFFFFFu);
					grow(random, at, up, id);
				}
			}
		};
		auto add = [&](uint64_t id, uint32_t mesh, const glm::vec3& position, float yaw, float scale, float lean)
		{
			glm::mat4 transform = glm::translate(glm::mat4(1.0f), position);
			transform = glm::rotate(transform, yaw, { 0.0f, 1.0f, 0.0f });
			transform = glm::rotate(transform, lean, { 0.0f, 0.0f, 1.0f });
			plants.push_back({ id * PlantMeshCount + mesh, mesh, glm::scale(transform, glm::vec3(scale)) });
		};

		const float half = 0.5f * m_Size;
		const int32_t tiles = (int32_t)std::ceil(m_Size / FarTileSize);
		auto isNear = [&](int32_t tx, int32_t tz)
		{
			return glm::length(glm::vec2((tx + 0.5f) * FarTileSize - half - camera.x, (tz + 0.5f) * FarTileSize - half - camera.z)) < TreeRadius;
		};

		place({ TreeCell, TreeRadius + FarTileSize * 0.72f }, TreeLayer, [&](uint32_t& random, const glm::vec3& at, float up, uint64_t id)
		{
			// The same rule as the far tiles, by the cell's corner.
			const int32_t tx = (int32_t)((std::floor(at.x / TreeCell) * TreeCell + half) / FarTileSize);
			const int32_t tz = (int32_t)((std::floor(at.z / TreeCell) * TreeCell + half) / FarTileSize);
			if (!isNear(tx, tz) || Next(random) > TreeChance(at, up))
				return;
			const float yaw = 6.2831853f * Next(random), scale = 0.65f + 0.9f * Next(random), kind = Next(random);
			const float lean = (Next(random) - 0.5f) * 0.1f;
			if (m_CutTrees.contains(CellKey((int32_t)std::floor(at.x / TreeCell), (int32_t)std::floor(at.z / TreeCell))))
			{
				// A stump is left.
				glm::mat4 transform = glm::translate(glm::mat4(1.0f), at);
				plants.push_back({ id * PlantMeshCount + Trunk, Trunk, glm::scale(transform, glm::vec3(scale * 1.3f, scale * 0.07f, scale * 1.3f)) });
				return;
			}
			if (kind < 0.05f)
				add(id, Snag, at, yaw, scale, lean * 3.0f);
			else if (kind < 0.09f)
				add(id, FallenLog, at, yaw * 0.15f + 0.6f, scale, 0.0f); // a main wind lays them the same way
			else if (kind > 0.83f && at.y < 900.0f)
			{
				add(id, BirchTrunk, at, yaw, scale, lean);
				add(id, BirchCrown, at, yaw, scale, lean);
			}
			else
			{
				add(id, Trunk, at, yaw, scale, lean);
				add(id, Crown0 + random % 3, at, yaw, scale, lean);
			}
		});
		// The forest's undergrowth, and bushes out in the open too.
		place({ 2.3f, 60.0f }, 4, [&](uint32_t& random, const glm::vec3& at, float up, uint64_t id)
		{
			if (up > 0.75f && at.y < 1600.0f && Next(random) < ForestDensity(m_PlantSeed, at.x, at.z, at.y, up) * 2.0f * glm::smoothstep(0.45f, 0.75f, Patches(m_PlantSeed + 17u, at.x, at.z, 9.0f)))
				add(id, Fern, at, 6.2831853f * Next(random), 0.6f + 0.9f * Next(random), 0.0f);
		});
		place({ 7.0f, 140.0f }, 5, [&](uint32_t& random, const glm::vec3& at, float up, uint64_t id)
		{
			if (up > 0.65f && at.y < 1700.0f && Next(random) < 0.6f * glm::smoothstep(0.5f, 0.8f, Patches(m_PlantSeed + 29u, at.x, at.z, 24.0f)))
				add(id, Bush, at, 6.2831853f * Next(random), 0.5f + 1.1f * Next(random), 0.0f);
		});
		// Blade grass takes the place of the four rings of grass tufts, far cards and reeds.
		const bool blades = m_FarGrass != std::array<glm::vec3, LayerCount>{};
		// Sparser, larger tufts carry the grass further out than the near ones.
		place({ 3.2f, 130.0f }, 6, [&](uint32_t& random, const glm::vec3& at, float up, uint64_t id)
		{
			if (!blades && up > 0.8f && at.y < 1900.0f && glm::length(glm::vec2(at.x - camera.x, at.z - camera.z)) > 45.0f && Next(random) < 0.6f)
				add(id, Grass, at, 6.2831853f * Next(random), 1.5f + 0.9f * Next(random), 0.0f);
		});
		// Beyond the real tufts, pictures of them reach to where grass no longer shows.
		place({ 5.0f, 330.0f }, 7, [&](uint32_t& random, const glm::vec3& at, float up, uint64_t id)
		{
			if (!blades && up > 0.8f && at.y < 1900.0f && glm::length(glm::vec2(at.x - camera.x, at.z - camera.z)) > 125.0f && Next(random) < 0.6f)
				add(id, GrassCard, at, 6.2831853f * Next(random), 1.8f + 1.2f * Next(random), 0.0f);
		});
		// Low broad-leaved plants in beds, and dead branches, under the trees.
		place({ 1.2f, 32.0f }, 8, [&](uint32_t& random, const glm::vec3& at, float up, uint64_t id)
		{
			if (up > 0.8f && at.y < 1600.0f && Next(random) < 1.3f * ForestDensity(m_PlantSeed, at.x, at.z, at.y, up) * glm::smoothstep(0.45f, 0.8f, Patches(m_PlantSeed + 71u, at.x, at.z, 6.0f)))
				add(id, Weed, at, 6.2831853f * Next(random), 0.6f + 1.0f * Next(random), 0.0f);
		});
		place({ 5.0f, 70.0f }, 9, [&](uint32_t& random, const glm::vec3& at, float up, uint64_t id)
		{
			if (up > 0.85f && at.y < 1600.0f && Next(random) < 0.6f * ForestDensity(m_PlantSeed, at.x, at.z, at.y, up))
				add(id, Branches, at, 6.2831853f * Next(random), 0.7f + 0.8f * Next(random), 0.0f);
		});
		// Reeds: tall tufts in stands just above the water line.
		place({ 1.1f, 70.0f }, 10, [&](uint32_t& random, const glm::vec3& at, float up, uint64_t id)
		{
			if (!blades && up > 0.7f && IsUnderWater(at.x, at.z, at.y - 1.3f) && Next(random) < glm::smoothstep(0.45f, 0.7f, Patches(m_PlantSeed + 83u, at.x, at.z, 7.0f)))
				add(id, Grass, at - glm::vec3(0.0f, 0.1f, 0.0f), 6.2831853f * Next(random), 1.6f + 1.4f * Next(random), 0.0f);
		});
		place({ 17.0f, 260.0f }, 2, [&](uint32_t& random, const glm::vec3& at, float up, uint64_t id)
		{
			// Fallen stone gathers at the foot of steep ground; elsewhere a boulder is a rare find, and none clings to a cliff.
			float east = at.y, south = at.y;
			GetHeight(at.x + 2.0f, at.z, east);
			GetHeight(at.x, at.z + 2.0f, south);
			const glm::vec2 climb(east - at.y, south - at.y);
			float above = at.y;
			if (glm::dot(climb, climb) > 1.0e-4f)
			{
				const glm::vec2 uphill = glm::normalize(climb) * 24.0f;
				GetHeight(at.x + uphill.x, at.z + uphill.y, above);
			}
			const float foot = glm::smoothstep(10.0f, 24.0f, above - at.y);
			if (up < 0.68f || Next(random) > 0.06f + 0.7f * foot)
				return;
			const float size = Next(random);
			const float scale = 0.3f + size * size * size * (1.5f + 2.0f * foot);
			// Bedded in, deeper on a slope, so no edge of it hangs in the air.
			add(id, Rock, at - glm::vec3(0.0f, scale * (0.15f + 0.8f * (1.0f - up)), 0.0f), 6.2831853f * Next(random), scale, 0.0f);
		});
		place({ 0.95f, 40.0f }, 3, [&](uint32_t& random, const glm::vec3& at, float up, uint64_t id)
		{
			const float thick = Patches(m_PlantSeed + 43u, at.x, at.z, 11.0f) * 0.7f + Patches(m_PlantSeed + 57u, at.x, at.z, 3.0f) * 0.3f;
			if (!blades && up > 0.8f && at.y < 1900.0f && Next(random) < glm::smoothstep(0.25f, 0.65f, thick))
				add(id, Grass, at - glm::vec3(0.0f, 0.06f, 0.0f), 6.2831853f * Next(random), 0.35f + thick * (0.6f + 1.0f * Next(random)), 0.0f);
		});
		// Stones along the water's edge and knots of scrub on open slopes: real shores and hills are not bare.
		place({ 1.4f, 90.0f }, 12, [&](uint32_t& random, const glm::vec3& at, float up, uint64_t id)
		{
			if (up > 0.6f && IsUnderWater(at.x, at.z, at.y - 0.7f) && Next(random) < 0.55f)
			{
				const float size = Next(random);
				add(id, Rock, at - glm::vec3(0.0f, 0.05f, 0.0f), 6.2831853f * Next(random), 0.1f + 0.4f * size * size, 0.0f);
			}
		});
		// Loose stones underfoot, so the ground near the eye is not a flat picture: thick in gravelly patches and on
		// slopes, a few everywhere else.
		place({ 0.55f, 22.0f }, 14, [&](uint32_t& random, const glm::vec3& at, float up, uint64_t id)
		{
			const float gravel = glm::smoothstep(0.55f, 0.8f, Patches(m_PlantSeed + 131u, at.x, at.z, 6.0f));
			if (up < 0.6f || Next(random) > 0.04f + 0.4f * gravel + 0.5f * (1.0f - up))
				return;
			const float size = Next(random), scale = 0.025f + 0.11f * size * size * size;
			add(id, Pebble, at - glm::vec3(0.0f, scale * 0.15f, 0.0f), 6.2831853f * Next(random), scale, 0.0f);
		});
		place({ 4.0f, 220.0f }, 13, [&](uint32_t& random, const glm::vec3& at, float up, uint64_t id)
		{
			if (up > 0.6f && at.y < 1800.0f && Next(random) < 0.55f * glm::smoothstep(0.6f, 0.85f, Patches(m_PlantSeed + 113u, at.x, at.z, 30.0f)))
				add(id, Bush, at, 6.2831853f * Next(random), 0.35f + 0.8f * Next(random), 0.0f);
		});
		// Sparser rings keep the forest floor from going bare while the trees are still meshes.
		place({ 4.2f, 100.0f }, 15, [&](uint32_t& random, const glm::vec3& at, float up, uint64_t id)
		{
			if (glm::length(glm::vec2(at.x - camera.x, at.z - camera.z)) > 55.0f && up > 0.75f && at.y < 1600.0f
				&& Next(random) < ForestDensity(m_PlantSeed, at.x, at.z, at.y, up) * 1.1f * glm::smoothstep(0.45f, 0.75f, Patches(m_PlantSeed + 17u, at.x, at.z, 9.0f)))
			{
				add(id, Fern, at, 6.2831853f * Next(random), 0.7f + 0.8f * Next(random), 0.0f);
			}
		});
		place({ 11.0f, 210.0f }, 16, [&](uint32_t& random, const glm::vec3& at, float up, uint64_t id)
		{
			if (glm::length(glm::vec2(at.x - camera.x, at.z - camera.z)) > 130.0f && up > 0.65f && at.y < 1700.0f
				&& Next(random) < 0.35f * glm::smoothstep(0.5f, 0.8f, Patches(m_PlantSeed + 29u, at.x, at.z, 24.0f)))
			{
				add(id, Bush, at, 6.2831853f * Next(random), 0.7f + 1.0f * Next(random), 0.0f);
			}
		});
		place({ 2.2f, 58.0f }, 17, [&](uint32_t& random, const glm::vec3& at, float up, uint64_t id)
		{
			if (glm::length(glm::vec2(at.x - camera.x, at.z - camera.z)) > 28.0f && up > 0.8f && at.y < 1600.0f
				&& Next(random) < 0.7f * ForestDensity(m_PlantSeed, at.x, at.z, at.y, up) * glm::smoothstep(0.45f, 0.8f, Patches(m_PlantSeed + 71u, at.x, at.z, 6.0f)))
			{
				add(id, Weed, at, 6.2831853f * Next(random), 0.7f + 0.9f * Next(random), 0.0f);
			}
		});
		// Fallen boulders and scrub crowd each cave mouth, so its rock grows out of the hill.
		for (size_t cave = 0; cave < m_Caves.size(); cave++)
		{
			if (m_Caves[cave].size() < 2 || glm::length(glm::vec2(m_Caves[cave][0].x - camera.x, m_Caves[cave][0].z - camera.z)) > 300.0f)
				continue;
			const glm::vec3 mouth = m_Caves[cave][0], into = glm::normalize(m_Caves[cave][1] - mouth);
			const glm::vec3 across = glm::normalize(glm::cross(into, glm::vec3(0.0f, 1.0f, 0.0f)));
			uint32_t random = Hash(m_PlantSeed + 11u, (uint32_t)cave, 1u);
			for (uint32_t k = 0; k < 60; k++)
			{
				const float side = (k % 2 ? 1.0f : -1.0f) * (WorldCave::HalfWidth + 0.5f + 11.0f * Next(random));
				glm::vec3 at = mouth + across * side + into * (-5.0f + 9.0f * Next(random));
				const float size = Next(random), yaw = 6.2831853f * Next(random);
				// Only at the foot: on the steep hill above they would hang in the air.
				if (!GetHeight(at.x, at.z, at.y) || at.y > mouth.y + 3.5f || IsHole(at.x, at.z))
					continue;
				const uint64_t id = (uint64_t(11) << 56) | (uint64_t(cave) << 28) | k;
				if (k % 3)
					add(id, Bush, at, yaw, 0.7f + 1.2f * size, 0.0f);
				else
					{
					// Bedded in: the ground by a mouth is sloped, and a boulder set on top shows its underside.
					const float scale = 0.6f + 2.2f * size * size;
					add(id, Rock, at - glm::vec3(0.0f, 0.3f * scale + 0.2f, 0.0f), yaw, scale, 0.0f);
				}
			}
		}
		return plants;
	}

	float Terrain::TreeChance(const glm::vec3& at, float up) const
	{
		// Nor in front of a cave, which would be lost behind it.
		for (const std::vector<glm::vec3>& line : m_Caves)
			if (!line.empty() && glm::length(glm::vec2(at.x - line[0].x, at.z - line[0].z)) < 30.0f)
				return 0.0f;
		// A few metres of bank stay clear, so no trunk stands in a river.
		for (size_t i = 0; i + 1 < m_RiverPieces.size(); i += 2)
			if (InRiverPiece(m_RiverPieces[i], m_RiverPieces[i + 1], m_RiverHalves[i / 2], at, 5.0f, 3.0f))
				return 0.0f;
		const float stand = glm::smoothstep(0.25f, 0.65f, Patches(m_PlantSeed + 91u, at.x, at.z, 38.0f));
		// Open slopes are not lawns: stray trees, and knots of them in places.
		const float knot = glm::smoothstep(0.68f, 0.85f, Patches(m_PlantSeed + 103u, at.x, at.z, 55.0f));
		const float stray = up > 0.7f && at.y < 1600.0f ? 0.012f + 0.3f * knot : 0.0f;
		return ForestDensity(m_PlantSeed, at.x, at.z, at.y, up) * (0.15f + 1.0f * stand) + stray;
	}

	// Stand-ins for every tree of the world, so woods reach the horizon: three upright cards and a crown
	// cap, sized to hide inside the real crown once the camera is close. Near the camera a mesh per 250 m
	// tile, further out one per group of tiles, to keep the draws few.
	void Terrain::BuildFarForest()
	{
		const int32_t tiles = (int32_t)std::ceil(m_Size / FarTileSize), groups = (tiles + FarGroup - 1) / FarGroup;
		m_FarTiles.assign((size_t)tiles * tiles + (size_t)groups * groups, {});
	}

	void Terrain::FreeFarTile(int32_t tile)
	{
		FarTile& entry = m_FarTiles[tile];
		if (entry.Feature == SIZE_MAX)
			return;
		// The last mesh takes the freed place.
		for (FarTile& other : m_FarTiles)
		{
			if (other.Feature == m_FeatureMeshes.size() - 1)
				other.Feature = entry.Feature;
		}
		m_FeatureMeshes[entry.Feature] = m_FeatureMeshes.back();
		m_FeatureMeshes.pop_back();
		for (const AssetHandle handle : entry.Assets)
		{
			AssetManager::RemoveAsset(handle);
			std::erase(m_FeatureAssets, handle);
		}
		entry.Feature = SIZE_MAX;
		entry.Pending = true;
	}

	void Terrain::UpdateFarForest(const glm::vec3& viewer, std::vector<std::pair<float, int32_t>>& pieces)
	{
		m_HiddenFeatures.clear();
		if (m_FarTiles.empty())
			return;
		const float half = 0.5f * m_Size;
		const int32_t tiles = (int32_t)std::ceil(m_Size / FarTileSize), groups = (tiles + FarGroup - 1) / FarGroup;
		auto distance = [&](float x, float z) { return glm::length(glm::vec2(x - half - viewer.x, z - half - viewer.z)); };
		for (int32_t gz = 0; gz < groups; gz++)
		{
			for (int32_t gx = 0; gx < groups; gx++)
			{
				const int32_t group = tiles * tiles + gz * groups + gx;
				const float away = distance((gx + 0.5f) * FarGroup * FarTileSize, (gz + 0.5f) * FarGroup * FarTileSize);
				if (m_FarTiles[group].Pending)
					pieces.emplace_back(away, -1 - group);

				// Single tiles where real trees are close, and a tile's width before.
				bool close = false, ready = true;
				for (int32_t tz = gz * FarGroup; tz < std::min((gz + 1) * FarGroup, tiles); tz++)
					for (int32_t tx = gx * FarGroup; tx < std::min((gx + 1) * FarGroup, tiles); tx++)
						close |= distance((tx + 0.5f) * FarTileSize, (tz + 0.5f) * FarTileSize) < TreeRadius + FarTileSize;
				for (int32_t tz = gz * FarGroup; tz < std::min((gz + 1) * FarGroup, tiles); tz++)
				{
					for (int32_t tx = gx * FarGroup; tx < std::min((gx + 1) * FarGroup, tiles); tx++)
					{
						const int32_t tile = tz * tiles + tx;
						if (close && m_FarTiles[tile].Pending)
						{
							ready = false;
							pieces.emplace_back(distance((tx + 0.5f) * FarTileSize, (tz + 0.5f) * FarTileSize), -1 - tile);
						}
						else if (!close && away > 2.0f * FarGroup * FarTileSize)
							FreeFarTile(tile);
					}
				}
				const bool single = close && ready;
				if (single && m_FarTiles[group].Feature != SIZE_MAX)
					m_HiddenFeatures.insert(m_FarTiles[group].Feature);
				for (int32_t tz = gz * FarGroup; tz < std::min((gz + 1) * FarGroup, tiles); tz++)
				{
					for (int32_t tx = gx * FarGroup; tx < std::min((gx + 1) * FarGroup, tiles); tx++)
					{
						// Real trees replace the stand-ins of the nearest tiles.
						const size_t feature = m_FarTiles[tz * tiles + tx].Feature;
						if (feature != SIZE_MAX && (!single || distance((tx + 0.5f) * FarTileSize, (tz + 0.5f) * FarTileSize) < TreeRadius - FarCardOverlap))
							m_HiddenFeatures.insert(feature);
					}
				}
			}
		}
	}

	void Terrain::AppendFarTrees(int32_t tx, int32_t tz, std::vector<Vertex>& vertices, std::vector<Lux::Index>& indices) const
	{
		const float half = 0.5f * m_Size;
		// Cells belong to the tile their corner is in, so none is counted twice.
		const int32_t x0 = (int32_t)std::ceil((tx * FarTileSize - half) / TreeCell), x1 = (int32_t)std::ceil((std::min((tx + 1) * FarTileSize, m_Size) - half) / TreeCell);
		const int32_t z0 = (int32_t)std::ceil((tz * FarTileSize - half) / TreeCell), z1 = (int32_t)std::ceil((std::min((tz + 1) * FarTileSize, m_Size) - half) / TreeCell);
		for (int32_t cz = z0; cz < z1; cz++)
		{
			for (int32_t cx = x0; cx < x1; cx++)
			{
				uint32_t random = 0;
				glm::vec3 at{ 0.0f };
				float up = 1.0f;
				if (!PlantSpot(TreeLayer, TreeCell, cx, cz, random, at, up) || Next(random) > TreeChance(at, up) || !IsOpenGround(at) || m_CutTrees.contains(CellKey(cx, cz)))
					continue;
				const float yaw = 6.2831853f * Next(random);
				const float scale = 0.65f + 0.9f * Next(random), kind = Next(random);
				if (kind < 0.09f)
					continue; // dead wood does not show from far away
				Next(random); // lean, so the same kind of tree is drawn near and far
				const bool birch = kind > 0.83f && at.y < 900.0f;
				// Three upright cards and a crown cap, a little smaller so they hide inside the real tree.
				const uint32_t picture = birch ? 3u : random % 3u;
				const float u0 = float(picture) / ImpostorTiles, u1 = float(picture + 1) / ImpostorTiles;
				const float halfWidth = ImpostorHalfWidth * scale * 0.92f, top = ImpostorHeight * scale * 0.95f;
				const glm::vec3 up_(0.0f, 1.0f, 0.0f);
				for (int card = 0; card < 3; card++)
				{
					const float angle = yaw + 1.04719755f * float(card);
					const glm::vec3 side(std::cos(angle), 0.0f, -std::sin(angle));
					const uint32_t first = (uint32_t)vertices.size();
					const glm::vec3 corners[4] = { at - side * halfWidth, at + side * halfWidth, at + side * halfWidth + up_ * top, at - side * halfWidth + up_ * top };
					// The mesh shaders sample at 1 - v, so the foot of the tree, the picture's last row, is v = 0.
					const glm::vec2 uvs[4] = { { u0, 0.0f }, { u1, 0.0f }, { u1, 1.0f }, { u0, 1.0f } };
					for (int i = 0; i < 4; i++)
					{
						const glm::vec3 outward = glm::normalize(glm::vec3(corners[i].x - at.x, 0.35f, corners[i].z - at.z));
						vertices.push_back({ corners[i], outward, side, up_, uvs[i] });
					}
					indices.push_back({ first, first + 1, first + 2 });
					indices.push_back({ first, first + 2, first + 3 });
					indices.push_back({ first, first + 2, first + 1 });
					indices.push_back({ first, first + 3, first + 2 });
				}
				// From above the upright cards vanish; a cap shows the crown.
				{
					const float capY = top * 0.62f, cap = halfWidth * 0.85f;
					const glm::vec3 right(std::cos(yaw), 0.0f, -std::sin(yaw)), forward(std::sin(yaw), 0.0f, std::cos(yaw));
					const uint32_t first = (uint32_t)vertices.size();
					const glm::vec3 corners[4] = {
						at + glm::vec3(0.0f, capY, 0.0f) - right * cap - forward * cap,
						at + glm::vec3(0.0f, capY, 0.0f) + right * cap - forward * cap,
						at + glm::vec3(0.0f, capY, 0.0f) + right * cap + forward * cap,
						at + glm::vec3(0.0f, capY, 0.0f) - right * cap + forward * cap };
					const float v0 = 0.28f, v1 = 0.82f;
					const glm::vec2 uvs[4] = { { u0, v0 }, { u1, v0 }, { u1, v1 }, { u0, v1 } };
					for (int i = 0; i < 4; i++)
						vertices.push_back({ corners[i], up_, right, forward, uvs[i] });
					indices.push_back({ first, first + 1, first + 2 });
					indices.push_back({ first, first + 2, first + 3 });
					indices.push_back({ first, first + 2, first + 1 });
					indices.push_back({ first, first + 3, first + 2 });
				}
			}
		}
	}

	void Terrain::BuildFarTile(int32_t tile)
	{
		const int32_t tiles = (int32_t)std::ceil(m_Size / FarTileSize), groups = (tiles + FarGroup - 1) / FarGroup;
		const bool group = tile >= tiles * tiles;
		const int32_t span = group ? FarGroup : 1;
		const int32_t tx = group ? (tile - tiles * tiles) % groups * FarGroup : tile % tiles;
		const int32_t tz = group ? (tile - tiles * tiles) / groups * FarGroup : tile / tiles;

		FarTile& entry = m_FarTiles[tile];
		const int32_t next = entry.Gathered++;
		if (tx + next % span < tiles && tz + next / span < tiles)
			AppendFarTrees(tx + next % span, tz + next / span, entry.Vertices, entry.Indices);
		if (entry.Gathered < span * span)
			return;

		std::vector<Vertex> vertices = std::move(entry.Vertices);
		std::vector<Lux::Index> indices = std::move(entry.Indices);
		entry.Vertices = {};
		entry.Indices = {};
		entry.Gathered = 0;
		if (indices.empty())
		{
			// No trees, or the last was felled: nothing to draw.
			FreeFarTile(tile);
			entry.Pending = false;
			return;
		}
		FreeFarTile(tile);
		AddFeatureMesh(vertices, indices, glm::vec3(1.0f), m_ImpostorTexture);
		entry.Feature = m_FeatureMeshes.size() - 1;
		entry.Pending = false;
		std::copy(m_FeatureAssets.end() - 3, m_FeatureAssets.end(), entry.Assets);
	}

	bool Terrain::CutTree(float x, float z)
	{
		if (!m_HasPlants)
			return false;
		const int32_t cx = (int32_t)std::floor(x / TreeCell), cz = (int32_t)std::floor(z / TreeCell);
		float nearest = 4.0f;
		uint64_t found = 0;
		glm::vec3 spot{ 0.0f };
		bool any = false;
		for (int32_t dz = -1; dz <= 1; dz++)
		{
			for (int32_t dx = -1; dx <= 1; dx++)
			{
				uint32_t random = 0;
				glm::vec3 at{ 0.0f };
				float up = 1.0f;
				const uint64_t key = CellKey(cx + dx, cz + dz);
				if (m_CutTrees.contains(key) || !PlantSpot(TreeLayer, TreeCell, cx + dx, cz + dz, random, at, up) || Next(random) > TreeChance(at, up) || !IsOpenGround(at))
					continue;
				const float distance = glm::length(glm::vec2(at.x - x, at.z - z));
				if (distance < nearest)
					nearest = distance, found = key, spot = at, any = true;
			}
		}
		if (!any)
			return false;
		FinishPlanting();
		m_CutTrees.insert(found);
		m_PlantCentre = glm::vec3(1.0e9f); // place the plants again
		if (!m_FarTiles.empty())
		{
			const int32_t tiles = (int32_t)std::ceil(m_Size / FarTileSize);
			const int32_t tx = (int32_t)(((int32_t)std::floor(spot.x / TreeCell) * TreeCell + 0.5f * m_Size) / FarTileSize);
			const int32_t tz = (int32_t)(((int32_t)std::floor(spot.z / TreeCell) * TreeCell + 0.5f * m_Size) / FarTileSize);
			const int32_t cutX = std::clamp(tx, 0, tiles - 1), cutZ = std::clamp(tz, 0, tiles - 1);
			// The single tile changes at once when it is up; its group is gathered again.
			if (!m_FarTiles[cutZ * tiles + cutX].Pending)
				BuildFarTile(cutZ * tiles + cutX);
			const int32_t groups = (tiles + FarGroup - 1) / FarGroup;
			FarTile& group = m_FarTiles[(size_t)tiles * tiles + cutZ / FarGroup * groups + cutX / FarGroup];
			group.Pending = true;
			group.Gathered = 0;
			group.Vertices = {};
			group.Indices = {};
		}
		return true;
	}

	// Each mark is one instance of a small mesh, so a new one costs no mesh building.
	void Terrain::AddTrack(float x, float z, float yaw, bool tyre)
	{
		// The oldest marks fade out of the world first.
		if (m_Tracks.size() == MaxTracks)
			m_Tracks.erase(m_Tracks.begin());
		float height = 0.0f;
		GetHeight(x, z, height);
		const float half = 0.5f * m_Size;
		const glm::vec3 up = GetSampleNormal((int32_t)((x + half) / GetSpacing()), (int32_t)((z + half) / GetSpacing()));
		const bool road = IsRoad(x, z);
		glm::mat4 transform = glm::translate(glm::mat4(1.0f), { x, height + (road ? 0.5f : 0.06f), z });
		// On open ground the mark leans with the slope; roads are level across.
		if (const glm::vec3 axis = glm::cross(glm::vec3(0.0f, 1.0f, 0.0f), up); !road && glm::dot(axis, axis) > 1.0e-6f)
			transform = glm::rotate(transform, std::acos(glm::clamp(up.y, -1.0f, 1.0f)), glm::normalize(axis));
		m_Tracks.push_back({ m_NextTrack++, tyre ? (uint32_t)TyreMark : (uint32_t)FootMark, glm::rotate(transform, yaw, { 0.0f, 1.0f, 0.0f }) });
	}

	bool Terrain::IsRoad(float x, float z) const
	{
		if (!m_RoadSide)
			return false;
		const float toSample = float(m_RoadSide - 1) / m_Size;
		const uint32_t i = std::min((uint32_t)std::max((x + 0.5f * m_Size) * toSample + 0.5f, 0.0f), m_RoadSide - 1);
		const uint32_t j = std::min((uint32_t)std::max((z + 0.5f * m_Size) * toSample + 0.5f, 0.0f), m_RoadSide - 1);
		return m_RoadAt[(size_t)j * m_RoadSide + i] != 0;
	}

	// A flat ribbon along each road, with a yellow line on the highways.
	void Terrain::BuildRoadMeshes()
	{
		auto ribbon = [&](const std::vector<glm::vec3>& line, float width, float lift, const glm::vec3& colour, AssetHandle texture)
		{
			std::vector<Vertex> vertices;
			std::vector<Lux::Index> indices;
			for (size_t i = 0; i < line.size(); i++)
			{
				const glm::vec3 along = glm::normalize(line[std::min(i + 1, line.size() - 1)] - line[i ? i - 1 : 0] + glm::vec3(1.0e-5f, 0.0f, 0.0f));
				const glm::vec3 across = glm::normalize(glm::cross(along, glm::vec3(0.0f, 1.0f, 0.0f))) * (width * 0.5f);
				// Several points across, so the ground cannot bulge through between the edges.
				constexpr uint32_t points = 5;
				for (uint32_t k = 0; k < points; k++)
				{
					const float side = -1.0f + 2.0f * float(k) / float(points - 1);
					glm::vec3 p = line[i] + across * side;
					float ground = p.y;
					GetHeight(p.x, p.z, ground);
					// Never under the ground, level across bridges, and down in its tunnel under a hill.
					p.y = (ground > line[i].y + 1.0f ? line[i].y : std::max(line[i].y - 0.3f, ground)) + lift;
					vertices.push_back({ p, { 0.0f, 1.0f, 0.0f }, along, across, glm::vec2(p.x, p.z) * 0.25f });
				}
				for (uint32_t k = 0; i && k + 1 < points; k++)
				{
					const uint32_t v = (uint32_t)vertices.size() - 2 * points + k;
					indices.push_back({ v, v + 1, v + points + 1 });
					indices.push_back({ v, v + points + 1, v + points });
				}
			}
			if (indices.empty())
				return;
			AddFeatureMesh(vertices, indices, colour, texture, false);
		};

		// White water down each fall and boiling on a little past its foot: broken streaks, so the rock and the
		// river show between them.
		AssetHandle foam = 0;
		if (!m_Falls.empty())
		{
			FoliageImage streaks{ 128, 256, {} };
			for (uint32_t y = 0; y < streaks.Height; y++)
			{
				for (uint32_t x = 0; x < streaks.Width; x++)
				{
					const float strand = std::sin(x * 0.41f) + std::sin(x * 0.17f + 2.0f) + std::sin(x * 1.3f + std::sin(y * 0.09f + x) * 2.0f);
					const float broken = std::sin(y * 0.11f + x * x * 0.37f) + std::sin(y * 0.29f + x * 5.1f) * 0.6f;
					const float edge = std::abs(x / 63.5f - 1.0f);
					const uint32_t white = 210u + ((x * 37u + y * 11u) & 31u);
					const bool there = strand + broken + 1.1f > edge * edge * 3.0f;
					streaks.Pixels.push_back((there ? 0xff000000u : 0u) | 0x00ff0000u | (white << 8) | white);
				}
			}
			foam = MakeTexture(streaks, "Falling water", m_FeatureAssets);
		}
		for (size_t i = 0; i + 1 < m_Falls.size(); i += 2)
		{
			const glm::vec3 top(m_Falls[i]), foot(m_Falls[i + 1]);
			const glm::vec3 way = glm::normalize(glm::vec3(foot.x - top.x, 0.0f, foot.z - top.z) + glm::vec3(1.0e-5f, 0.0f, 0.0f));
			const glm::vec3 across = glm::normalize(glm::cross(way, glm::vec3(0.0f, 1.0f, 0.0f))) * (m_Falls[i].w * 0.46f);
			const glm::vec3 spine[] = { top - way * 2.0f + glm::vec3(0.0f, 0.1f, 0.0f), top + glm::vec3(0.0f, 0.15f, 0.0f), foot + glm::vec3(0.0f, 0.35f, 0.0f), foot + way * 9.0f + glm::vec3(0.0f, 0.12f, 0.0f) };
			std::vector<Vertex> vertices;
			std::vector<Lux::Index> indices;
			for (uint32_t k = 0; k < 4; k++)
			{
				for (const float side : { -1.0f, 0.0f, 1.0f })
					vertices.push_back({ spine[k] + across * side * (k == 3 ? 0.6f : 1.0f), glm::normalize(glm::vec3(0.0f, 1.0f, 0.0f) + way), way, across, glm::vec2(0.5f + 0.5f * side, float(k) / 3.0f) });
				for (uint32_t c = 0; k && c < 2; c++)
				{
					const uint32_t v = (uint32_t)vertices.size() - 6 + c;
					indices.push_back({ v, v + 1, v + 4 });
					indices.push_back({ v, v + 4, v + 3 });
				}
			}
			AddFeatureMesh(vertices, indices, { 0.85f, 0.9f, 0.93f }, foam, true);
		}

		if (!m_Arches.empty())
		{
			FoliageImage rock;
			const AssetHandle stone = LoadPicture("cliff.jpg", rock) ? MakeTexture(rock, "Arch rock", m_FeatureAssets) : AssetHandle(0);
			for (size_t a = 0; a < m_Arches.size(); a++)
			{
				std::vector<Vertex> vertices;
				std::vector<Lux::Index> indices;
				ShapeArch(a, vertices, indices);
				AddFeatureMesh(vertices, indices, stone ? glm::vec3(0.8f, 0.74f, 0.66f) : glm::vec3(0.3f, 0.27f, 0.23f), stone, false);
			}
		}

		// Where a road rides above the ground it gets a bridge: a deck with sides, on piers.
		for (size_t r = 0; r < m_Roads.size(); r++)
		{
			const std::vector<glm::vec3>& line = m_Roads[r];
			const float half = 0.5f * m_RoadWidths[r] + 0.4f;
			if (m_RoadWidths[r] < 3.0f)
				continue;
			std::vector<Vertex> vertices;
			std::vector<Lux::Index> indices;
			auto quad = [&](const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, const glm::vec3& d)
			{
				const glm::vec3 normal = glm::normalize(glm::cross(b - a, c - a) + glm::vec3(0.0f, 1.0e-5f, 0.0f));
				const uint32_t v = (uint32_t)vertices.size();
				for (const glm::vec3& p : { a, b, c, d })
					vertices.push_back({ p, normal, glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f), glm::vec2(p.x + p.z, p.y) * 0.25f });
				indices.push_back({ v, v + 1, v + 2 });
				indices.push_back({ v, v + 2, v + 3 });
				indices.push_back({ v, v + 2, v + 1 });
				indices.push_back({ v, v + 3, v + 2 });
			};
			float run = 0.0f;
			for (size_t i = 0; i + 1 < line.size(); i++)
			{
				float ground = line[i].y;
				GetHeight(line[i].x, line[i].z, ground);
				if (line[i].y - ground < 1.5f)
					continue;
				const glm::vec3 along = glm::normalize(line[i + 1] - line[i] + glm::vec3(1.0e-5f, 0.0f, 0.0f));
				const glm::vec3 across = glm::normalize(glm::cross(along, glm::vec3(0.0f, 1.0f, 0.0f))) * half;
				const glm::vec3 top(0.0f, 0.4f, 0.0f), under(0.0f, -0.6f, 0.0f), rail(0.0f, 1.3f, 0.0f);
				for (const float side : { -1.0f, 1.0f })
					quad(line[i] + across * side + under, line[i + 1] + across * side + under, line[i + 1] + across * side + rail, line[i] + across * side + rail);
				quad(line[i] - across + under, line[i + 1] - across + under, line[i + 1] + across + under, line[i] + across + under);
				quad(line[i] - across + top, line[i + 1] - across + top, line[i + 1] + across + top, line[i] + across + top);
				run += glm::distance(line[i], line[i + 1]);
				if (run > 14.0f)
				{
					run = 0.0f;
					const glm::vec3 w = across * 0.6f, l = along * 0.9f, foot(line[i].x, ground - 3.0f, line[i].z), head = line[i] + under;
					quad(foot - w - l, foot + w - l, head + w - l, head - w - l);
					quad(foot - w + l, foot + w + l, head + w + l, head - w + l);
					quad(foot - w - l, foot - w + l, head - w + l, head - w - l);
					quad(foot + w - l, foot + w + l, head + w + l, head + w - l);
				}
			}
			if (!indices.empty())
				AddFeatureMesh(vertices, indices, { 0.42f, 0.41f, 0.39f }, 0, false);
		}

		// Tunnels: an arched concrete lining with a wall of rock at each mouth to hold the hill back.
		FoliageImage stonework;
		const AssetHandle portalTexture = !m_Tunnels.empty() && LoadPicture("cliff.jpg", stonework) ? MakeTexture(stonework, "Tunnel mouth", m_FeatureAssets) : AssetHandle(0);
		for (size_t t = 0; t < m_Tunnels.size(); t++)
		{
			const std::vector<glm::vec3>& line = m_Tunnels[t];
			const float half = m_TunnelHalves[t];
			constexpr uint32_t points = 11;
			std::vector<Vertex> lining, portals;
			std::vector<Lux::Index> liningFaces, portalFaces;
			auto quad = [](std::vector<Vertex>& vertices, std::vector<Lux::Index>& indices, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, const glm::vec3& d)
			{
				const glm::vec3 normal = glm::normalize(glm::cross(b - a, c - a) + glm::vec3(0.0f, 1.0e-5f, 0.0f));
				const uint32_t v = (uint32_t)vertices.size();
				for (const glm::vec3& p : { a, b, c, d })
					vertices.push_back({ p, normal, glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f), glm::vec2(p.x + p.z, p.y) * 0.25f });
				indices.push_back({ v, v + 1, v + 2 });
				indices.push_back({ v, v + 2, v + 3 });
				indices.push_back({ v, v + 2, v + 1 });
				indices.push_back({ v, v + 3, v + 2 });
			};
			auto ring = [&](size_t i, std::array<glm::vec3, points>& out)
			{
				const glm::vec3 along = glm::normalize(line[std::min(i + 1, line.size() - 1)] - line[i ? i - 1 : 0] + glm::vec3(1.0e-5f, 0.0f, 0.0f));
				const glm::vec3 across = glm::normalize(glm::cross(along, glm::vec3(0.0f, 1.0f, 0.0f)));
				for (uint32_t k = 0; k < points; k++)
				{
					const float angle = 3.14159265f * float(k) / float(points - 1);
					out[k] = line[i] + across * (std::cos(angle) * half) + glm::vec3(0.0f, std::sin(angle) * 6.5f - 0.2f, 0.0f);
				}
				return across;
			};
			std::array<glm::vec3, points> here, next;
			for (size_t i = 0; i + 1 < line.size(); i++)
			{
				const glm::vec3 across = ring(i, here) * (half + 0.3f), ahead = ring(i + 1, next) * (half + 0.3f);
				for (uint32_t k = 0; k + 1 < points; k++)
					quad(lining, liningFaces, here[k], here[k + 1], next[k + 1], next[k]);
				const glm::vec3 sunk(0.0f, -0.25f, 0.0f);
				quad(lining, liningFaces, line[i] - across + sunk, line[i] + across + sunk, line[i + 1] + ahead + sunk, line[i + 1] - ahead + sunk);
			}
			for (const size_t end : { size_t(0), line.size() - 1 })
			{
				const glm::vec3 across = ring(end, here);
				// As tall as the hill stands just behind it.
				const glm::vec3 behind = line[end ? end - std::min<size_t>(end, 5) : std::min<size_t>(5, end + line.size() - 1)];
				float ground = behind.y;
				GetHeight(behind.x, behind.z, ground);
				const float tall = glm::clamp(ground - behind.y + 1.0f, 11.0f, 40.0f);
				auto outer = [&](uint32_t k)
				{
					const float angle = 3.14159265f * float(k) / float(points - 1);
					return line[end] + across * (glm::clamp(std::cos(angle) * 1.6f, -1.0f, 1.0f) * (half + 7.0f)) + glm::vec3(0.0f, glm::min(std::sin(angle) * 1.6f, 1.0f) * tall - 0.6f, 0.0f);
				};
				for (uint32_t k = 0; k + 1 < points; k++)
					quad(portals, portalFaces, here[k], outer(k), outer(k + 1), here[k + 1]);
			}
			if (liningFaces.empty())
				continue;
			// The sky does not light the inside of a hill.
			AddFeatureMesh(lining, liningFaces, { 0.07f, 0.068f, 0.064f }, 0, false);
			AddFeatureMesh(portals, portalFaces, portalTexture ? glm::vec3(0.7f, 0.68f, 0.63f) : glm::vec3(0.4f, 0.39f, 0.36f), portalTexture, false);
		}

		FoliageImage asphalt;
		AssetHandle asphaltTexture = 0;
		if (LoadPicture("asphalt.jpg", asphalt))
			asphaltTexture = MakeTexture(asphalt, "Asphalt", m_FeatureAssets);
		for (size_t i = 0; i < m_Roads.size(); i++)
		{
			if (m_RoadWidths[i] < 3.0f)
			{
				ribbon(m_Roads[i], m_RoadWidths[i], 0.15f, { 0.36f, 0.28f, 0.18f }, 0);
				continue;
			}
			const bool highway = m_RoadWidths[i] > 10.0f;
			// Gravel shoulders under the asphalt's edges, so the road does not end in a knife line on the grass.
			if (highway)
				ribbon(m_Roads[i], m_RoadWidths[i] + 3.0f, 0.38f, asphaltTexture ? glm::vec3(0.95f, 0.8f, 0.6f) : glm::vec3(0.30f, 0.27f, 0.22f), asphaltTexture);
			// Asphalt carries the highway's colour; the tracks stay plain earth.
			ribbon(m_Roads[i], m_RoadWidths[i], 0.45f, highway ? glm::vec3(asphaltTexture ? 0.75f : 0.16f) : glm::vec3(0.45f, 0.34f, 0.22f), highway ? asphaltTexture : AssetHandle(0));
			if (highway)
				ribbon(m_Roads[i], 0.35f, 0.5f, { 0.85f, 0.65f, 0.1f }, 0);
		}
	}

	void Terrain::AddFeatureMesh(const std::vector<Vertex>& vertices, const std::vector<Lux::Index>& indices, const glm::vec3& colour, AssetHandle texture, bool cutout, AssetHandle normal)
	{
		std::vector<AssetHandle> material;
		auto source = Ref<MeshSource>::Create(vertices, indices, glm::mat4(1.0f), false);
		source->GetMaterials().push_back(MakeMaterial(colour, texture, material, cutout, normal));
		AssetManager::AddMemoryOnlyAsset(source);
		auto mesh = Ref<StaticMesh>::Create(source->Handle, false);
		AssetManager::AddMemoryOnlyAsset(mesh);
		m_FeatureMeshes.push_back(mesh->Handle);
		m_FeatureAssets.insert(m_FeatureAssets.end(), { material[0], source->Handle, mesh->Handle });
	}

	bool Terrain::GetCaveFloor(float x, float z, float& outFloor, float margin, float* roof) const
	{
		for (size_t cave = 0; cave < m_Caves.size(); cave++)
		{
			const std::vector<glm::vec3>& line = m_Caves[cave];
			const glm::vec4& bounds = m_CaveBounds[cave];
			const float reach = WorldCave::HalfWidth * 2.6f + margin;
			if (x < bounds.x - reach || z < bounds.y - reach || x > bounds.z + reach || z > bounds.w + reach)
				continue;
			// Nothing lies behind the mouth.
			if (line.size() < 2 || (x - line[0].x) * (line[1].x - line[0].x) + (z - line[0].z) * (line[1].z - line[0].z) < 0.0f)
				continue;
			for (size_t i = 0; i < line.size(); i++)
			{
				const glm::vec3& point = line[i];
				const float wide = WorldCave::WideAt(i, line.size());
				if (std::hypot(x - point.x, z - point.z) < WorldCave::HalfWidth * wide + margin)
				{
					outFloor = point.y;
					if (roof)
						*roof = WorldCave::Height * WorldCave::HighAt(wide);
					return true;
				}
			}
		}
		for (size_t t = 0; t < m_Tunnels.size(); t++)
		{
			const std::vector<glm::vec3>& line = m_Tunnels[t];
			for (size_t i = 0; i + 1 < line.size(); i++)
			{
				const glm::vec2 from(line[i].x, line[i].z), along = glm::vec2(line[i + 1].x, line[i + 1].z) - from, at = glm::vec2(x, z) - from;
				const float s = glm::clamp(glm::dot(at, along) / glm::max(glm::dot(along, along), 1.0e-4f), 0.0f, 1.0f);
				if (glm::length(at - along * s) < m_TunnelHalves[t] + margin)
				{
					outFloor = glm::mix(line[i].y, line[i + 1].y, s);
					if (roof)
						*roof = WorldCave::Height;
					return true;
				}
			}
		}
		return false;
	}

	// A sample is left open where the ground there would stand in a passage: between its floor and roof, or
	// higher but next to ground that is, so the climb up to it does not wall the passage off. The hill well
	// above the roof stays whole.
	bool Terrain::IsHole(float x, float z) const
	{
		float floor = 0.0f, ground = 0.0f, high = WorldCave::Height;
		if (!GetCaveFloor(x, z, floor, 0.0f, &high) || !GetHeight(x, z, ground) || ground <= floor + 1.0f)
			return false;
		const float roof = floor + high + 1.0f;
		if (ground < roof)
			return true;
		const float step = GetSpacing();
		for (const glm::vec2 offset : { glm::vec2(step, 0), glm::vec2(-step, 0), glm::vec2(0, step), glm::vec2(0, -step), glm::vec2(step, step), glm::vec2(-step, -step) })
		{
			float beside = 0.0f, besideFloor = 0.0f;
			// The ground just outside a mouth counts too, or the face above it stays closed when the grid
			// puts its foot a little in front of the passage.
			bool inside = GetCaveFloor(x + offset.x, z + offset.y, besideFloor);
			for (const std::vector<glm::vec3>& line : m_Caves)
				inside |= !line.empty() && glm::length(glm::vec2(x + offset.x - line[0].x, z + offset.y - line[0].z)) < 0.6f * WorldCave::HalfWidth;
			if (inside && GetHeight(x + offset.x, z + offset.y, beside) && beside < roof)
				return true;
		}
		return false;
	}

	void Terrain::ShapeArch(size_t a, std::vector<Vertex>& vertices, std::vector<Lux::Index>& indices) const
	{
		// A rough tube bent into a half circle, its feet sunk into the ground.
		constexpr uint32_t along = 24, around = 12;
		const float turn = float(a) * 2.4f + float(m_PlantSeed % 7);
		const glm::vec3 side(std::cos(turn), 0.0f, std::sin(turn)), depth(-side.z, 0.0f, side.x), up(0.0f, 1.0f, 0.0f);
										for (uint32_t i = 0; i <= along; i++)
		{
			const float angle = -0.15f + 3.4415927f * float(i) / float(along);
			const glm::vec3 out = side * std::cos(angle) + up * std::sin(angle), centre = m_Arches[a] + side * (std::cos(angle) * 16.0f) + up * (std::sin(angle) * 14.0f);
			// Thick at the feet, thin over the crown.
			const float thick = 4.6f - 2.2f * std::max(std::sin(angle), 0.0f);
			for (uint32_t k = 0; k <= around; k++)
			{
				const float spin = 6.2831853f * float(k % around) / float(around);
				uint32_t random = Hash(m_PlantSeed + (uint32_t)a, i, k % around);
				const float lump = 0.75f + 0.5f * Next(random);
				const glm::vec3 normal = out * std::cos(spin) + depth * std::sin(spin);
				vertices.push_back({ centre + normal * (thick * lump), normal, glm::normalize(glm::cross(normal, depth) + glm::vec3(1.0e-4f, 0.0f, 0.0f)), depth,
					glm::vec2(float(i) * 2.0f, float(k) * 1.5f) * 0.12f });
			}
			for (uint32_t k = 0; i && k < around; k++)
			{
				const uint32_t v = (uint32_t)vertices.size() - 2 * (around + 1) + k;
				indices.push_back({ v, v + 1, v + around + 2 });
				indices.push_back({ v, v + around + 2, v + around + 1 });
			}
		}
	}

	std::vector<glm::vec3> Terrain::GetSolidTriangles() const
	{
		std::vector<glm::vec3> corners;
		auto quad = [&](const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, const glm::vec3& d)
		{
			corners.insert(corners.end(), { a, b, c, a, c, d });
		};
		auto across = [](const glm::vec3& along, float half)
		{
			return glm::normalize(glm::cross(along, glm::vec3(0.0f, 1.0f, 0.0f)) + glm::vec3(1.0e-5f, 0.0f, 0.0f)) * half;
		};
		for (const std::vector<glm::vec3>& line : m_Caves)
		{
			for (size_t i = 0; i + 1 < line.size(); i++)
			{
				const float wide = WorldCave::WideAt(i, line.size()), next = WorldCave::WideAt(i + 1, line.size());
				const glm::vec3 side = across(line[i + 1] - line[i], WorldCave::HalfWidth * std::min(wide, next)), up(0.0f, WorldCave::Height * WorldCave::HighAt(std::min(wide, next)), 0.0f);
				quad(line[i] - side, line[i] + side, line[i + 1] + side, line[i + 1] - side);                     // floor
				quad(line[i] - side, line[i + 1] - side, line[i + 1] - side + up, line[i] - side + up);           // walls
				quad(line[i] + side, line[i] + side + up, line[i + 1] + side + up, line[i + 1] + side);
				if (i + 2 == line.size())
					quad(line[i + 1] - side, line[i + 1] + side, line[i + 1] + side + up, line[i + 1] - side + up); // end
			}
		}
		for (size_t road = 0; road < m_Roads.size(); road++)
		{
			const std::vector<glm::vec3>& line = m_Roads[road];
			for (size_t i = 0; i + 1 < line.size(); i++)
			{
				float ground = 0.0f;
				// On dry ground the road lies on the height field, which already carries it.
				if (!GetHeight(line[i].x, line[i].z, ground) || (line[i].y < ground + 1.0f && ground < line[i].y + 5.0f))
					continue;
				const glm::vec3 side = across(line[i + 1] - line[i], m_RoadWidths[road] * 0.5f), lift(0.0f, 0.45f, 0.0f);
				quad(line[i] - side + lift, line[i] + side + lift, line[i + 1] + side + lift, line[i + 1] - side + lift);
			}
		}
		for (size_t a = 0; a < m_Arches.size(); a++)
		{
			std::vector<Vertex> vertices;
			std::vector<Lux::Index> indices;
			ShapeArch(a, vertices, indices);
			for (const Lux::Index& face : indices)
				corners.insert(corners.end(), { vertices[face.V1].Position, vertices[face.V2].Position, vertices[face.V3].Position });
		}
		return corners;
	}

	// A rock passage along each cave: rough inside and out, open at the mouth under a thick lip of rock
	// that overhangs it, closed at the far end.
	void Terrain::BuildCaveMeshes()
	{
		constexpr uint32_t arch = 13; // points over the roof, floor to floor
		constexpr float shell = 2.5f; // rock thickness
		FoliageImage rock, relief;
		const AssetHandle rockTexture = LoadPicture("cliff.jpg", rock) ? MakeTexture(rock, "Cave rock", m_FeatureAssets) : AssetHandle(0);
		const AssetHandle rockNormal = rockTexture && LoadPicture("cliff_n.jpg", relief) ? MakeTexture(relief, "Cave rock relief", m_FeatureAssets) : AssetHandle(0);
		// Lumps of a metre or so and ledges and cracks smaller than that, from the position alone, so that
		// neighbouring pieces stay joined.
		auto lumpy = [&](const glm::vec3& p)
		{
			auto noise = [&](uint32_t layer, float size)
			{
				return glm::vec3(Patches(m_PlantSeed + layer, p.z + p.y, p.y - p.z, size), Patches(m_PlantSeed + layer + 1u, p.x, p.z, size),
					Patches(m_PlantSeed + layer + 2u, p.x + p.y, p.y - p.x, size)) - 0.5f;
			};
			return p + noise(3u, 2.6f) * 1.5f + noise(13u, 0.8f) * 0.45f;
		};
		for (const std::vector<glm::vec3>& line : m_Caves)
		{
			if (line.size() < 2)
				continue;
			std::vector<glm::vec3> inner, outer; // arch points, ring by ring
			for (size_t i = 0; i < line.size(); i++)
			{
				const glm::vec3 along = glm::normalize(line[std::min(i + 1, line.size() - 1)] - line[i ? i - 1 : 0]);
				const glm::vec3 across = glm::normalize(glm::cross(along, glm::vec3(0.0f, 1.0f, 0.0f)));
				// Wider and lumpier at the mouth.
				const float flare = 1.0f + 0.35f * std::max(1.0f - float(i) / 4.0f, 0.0f);
				const float wide = WorldCave::WideAt(i, line.size());
				for (uint32_t k = 0; k < arch; k++)
				{
					const float angle = 3.14159265f * float(k) / float(arch - 1);
					uint32_t random = Hash(m_PlantSeed, (uint32_t)(i + 1), k);
					const float rough = 0.8f + 0.4f * Next(random);
					const glm::vec3 out = across * (std::cos(angle) * WorldCave::HalfWidth * flare * wide) + glm::vec3(0.0f, std::sin(angle) * WorldCave::Height * flare * WorldCave::HighAt(wide), 0.0f);
					inner.push_back(line[i] + out * rough);
					outer.push_back(line[i] + out * rough + glm::normalize(out) * (shell * (0.7f + 0.6f * Next(random))));
				}
			}

			// The rock outside, the passage by the mouth, and the passage beyond it: the sky does not light the inside of
			// a hill, so the further in, the darker the rock.
			struct Part { std::vector<Vertex> Vertices; std::vector<Lux::Index> Indices; };
			Part parts[3];
			Part* part = parts;
			// Flat shaded, both faces, so no angle sees through the rock.
			auto flat = [&](const glm::vec3& a, const glm::vec3& b, const glm::vec3& c)
			{
				const glm::vec3 cross = glm::cross(b - a, c - a);
				if (glm::dot(cross, cross) < 1.0e-6f)
					return;
				const glm::vec3 normal = glm::normalize(cross), size = glm::abs(normal);
				// The picture is laid on from whichever side the face shows most of.
				const int u = size.x > size.y && size.x > size.z ? 2 : 0, v = size.y >= size.x && size.y >= size.z ? 2 : 1;
				glm::vec3 across(0.0f), up(0.0f);
				across[u] = 1.0f;
				up[v] = 1.0f;
				for (const bool back : { false, true })
				{
					const uint32_t first = (uint32_t)part->Vertices.size();
					const glm::vec3 n = back ? -normal : normal;
					for (const glm::vec3& p : { a, back ? c : b, back ? b : c })
						part->Vertices.push_back({ p, n, glm::normalize(across - n * n[u]), glm::normalize(up - n * n[v]), glm::vec2(p[u], p[v]) / 4.0f });
					part->Indices.push_back({ first, first + 1, first + 2 });
				}
			};
			// Each face is split up and roughened; the floor is left level, to walk on.
			constexpr int cuts = 4;
			bool rough = true;
			auto triangle = [&](const glm::vec3& a, const glm::vec3& b, const glm::vec3& c)
			{
				auto at = [&](int i, int j)
				{
					const glm::vec3 p = a + (b - a) * (float(i) / float(cuts)) + (c - a) * (float(j) / float(cuts));
					return rough ? lumpy(p) : p;
				};
				for (int i = 0; i < cuts; i++)
				{
					for (int j = 0; i + j < cuts; j++)
					{
						flat(at(i, j), at(i + 1, j), at(i, j + 1));
						if (i + j < cuts - 1)
							flat(at(i + 1, j), at(i + 1, j + 1), at(i, j + 1));
					}
				}
			};
			auto quad = [&](const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, const glm::vec3& d)
			{
				triangle(a, b, c);
				triangle(a, c, d);
			};
			const size_t rings = line.size();
			for (size_t i = 0; i + 1 < rings; i++)
			{
				for (uint32_t k = 0; k + 1 < arch; k++)
				{
					const size_t a = i * arch + k, b = a + arch;
					part = &parts[i < 2 ? 1 : 2];
					quad(inner[a], inner[a + 1], inner[b + 1], inner[b]);
					part = &parts[0];
					quad(outer[a], outer[b], outer[b + 1], outer[a + 1]);
				}
			}
			// The floor, a little wider than the walls, starting a step outside the mouth. Neighbouring pieces share
			// their edges, so it has no cracks.
			const glm::vec3 into = glm::normalize(line[1] - line[0]);
			std::vector<glm::vec3> centre{ line[0] - into * 2.5f };
			centre.insert(centre.end(), line.begin(), line.end());
			auto edge = [&](size_t i)
			{
				const glm::vec3 along = glm::normalize(centre[std::min(i + 1, centre.size() - 1)] - centre[i ? i - 1 : 0]);
				// `centre` has one point more than the line, in front of the mouth.
				return glm::normalize(glm::cross(along, glm::vec3(0.0f, 1.0f, 0.0f))) * (WorldCave::HalfWidth * (1.2f * WorldCave::WideAt(i ? i - 1 : 0, line.size()) - 0.2f) + 1.5f); // walls bulge up to 1.2 of it
			};
			rough = false;
			for (size_t i = 0; i + 1 < centre.size(); i++)
			{
				const glm::vec3 lift(0.0f, 0.05f, 0.0f);
				part = &parts[i < 3 ? 1 : 2];
				quad(centre[i] - edge(i) + lift, centre[i] + edge(i) + lift, centre[i + 1] + edge(i + 1) + lift, centre[i + 1] - edge(i + 1) + lift);
			}
			// A stream comes out of the back wall of a long cave and sinks into a pool in the chamber.
			if (line.size() >= 24)
			{
				const size_t chamber = line.size() * 2 / 3;
				std::vector<Vertex> water;
				std::vector<Lux::Index> order;
				for (size_t i = chamber; i < line.size(); i++)
				{
					const glm::vec3 along = glm::normalize(line[std::min(i + 1, line.size() - 1)] - line[i - 1]);
					const glm::vec3 across = glm::normalize(glm::cross(along, glm::vec3(0.0f, 1.0f, 0.0f)));
					const float half = i < chamber + 3 ? 4.5f - float(i - chamber) : 1.1f;
					const glm::vec3 at = line[i] + across * (1.8f * std::sin(float(i) * 0.7f)) + glm::vec3(0.0f, 0.12f, 0.0f);
					for (const float side : { -1.0f, 1.0f })
						water.push_back({ at + across * (side * half), { 0.0f, 1.0f, 0.0f }, along, across, glm::vec2(side, float(i)) });
					if (i > chamber)
					{
						const uint32_t v = (uint32_t)water.size() - 4;
						order.push_back({ v, v + 1, v + 3 });
						order.push_back({ v, v + 3, v + 2 });
					}
				}
				AddFeatureMesh(water, order, { 0.01f, 0.035f, 0.04f }, 0, false);
				if (Ref<MaterialAsset> wet = AssetManager::GetAsset<MaterialAsset>(m_FeatureAssets[m_FeatureAssets.size() - 3]))
					wet->SetRoughness(0.06f);
			}

			// The floor's front edge goes down into the ground, or a sliver of sky shows under it.
			const glm::vec3 lip(0.0f, 0.05f, 0.0f), sunk(0.0f, -2.5f, 0.0f);
			part = &parts[1];
			quad(centre[0] - edge(0) + lip, centre[0] + edge(0) + lip, centre[0] + edge(0) + sunk, centre[0] - edge(0) + sunk);
			rough = true;
			for (uint32_t k = 0; k + 1 < arch; k++)
			{
				// A broad rock face around the mouth, which the hillside swallows: it covers where the ground was cut.
				// Its rim leans back into the hill, unevenly, so it reads as rock and catches some light.
				auto face = [&](uint32_t point)
				{
					uint32_t random = Hash(m_PlantSeed, 977u, point);
					// Squared off: the ground is cut away in a rectangle, and a round face would leave its corners open.
					const glm::vec3 side = glm::normalize(glm::cross(into, glm::vec3(0.0f, 1.0f, 0.0f)));
					const glm::vec3 out = outer[point] - line[0];
					const float lateral = glm::dot(out, side), up = std::max(out.y, 0.0f);
					const float grow = std::min((11.0f + 2.0f * Next(random)) / std::max(std::abs(lateral), 0.01f),
						(WorldCave::Height + 10.5f + Next(random)) / std::max(up, 0.01f));
					glm::vec3 p = line[0] + side * (lateral * grow) + glm::vec3(0.0f, up * grow, 0.0f) + into * (4.5f + 2.0f * Next(random));
					// Not standing far out of the hill where the hill is lower than the frame.
					float ground = p.y;
					GetHeight(p.x + into.x * 4.0f, p.z + into.z * 4.0f, ground);
					p.y = std::min(p.y, std::max(ground + 0.5f + 2.0f * Next(random), line[0].y + WorldCave::Height + 2.0f));
						return p;
				};
				part = &parts[0];
				quad(inner[k], outer[k], outer[k + 1], inner[k + 1]);
				quad(outer[k], face(k), face(k + 1), outer[k + 1]);
				// Above the opening the rock climbs back to the top of the hill, where the ground was cut away.
				auto crest = [&](uint32_t point)
				{
					const glm::vec3 p = face(point) + into * 14.0f;
					return glm::vec3(p.x, std::max(p.y, line[0].y + WorldCave::Height + 11.0f), p.z);
				};
				quad(face(k), crest(k), crest(k + 1), face(k + 1));
				const size_t last = (rings - 1) * arch;
				part = &parts[2];
				triangle(line.back(), inner[last + k], inner[last + k + 1]); // back wall
			}
			// Rounded where faces nearly agree, so it breaks into ledges and not into triangles.
			const glm::vec3 tint = rockTexture ? glm::vec3(0.8f, 0.76f, 0.68f) : glm::vec3(0.42f, 0.38f, 0.33f);
			constexpr float light[3] = { 1.0f, 0.4f, 0.12f };
			for (uint32_t index = 0; index < 3; index++)
			{
				std::vector<Vertex>& vertices = parts[index].Vertices;
				if (vertices.empty())
					continue;
				std::unordered_map<uint64_t, glm::vec3> round;
				auto place = [](const glm::vec3& p)
				{
					const glm::uvec3 q = glm::uvec3(glm::ivec3(glm::floor(p * 8.0f)) + 0x100000) & 0x1FFFFFu;
					return (uint64_t(q.x) << 42) | (uint64_t(q.y) << 21) | uint64_t(q.z);
				};
				// Every face was added front then back; the fronts alone give the shared normal.
				for (size_t i = 0; i < vertices.size(); i++)
				{
					if (i % 6 < 3)
						round[place(vertices[i].Position)] += vertices[i].Normal;
				}
				for (size_t i = 0; i < vertices.size(); i++)
				{
					glm::vec3 shared = round[place(vertices[i].Position)] * (i % 6 < 3 ? 1.0f : -1.0f);
					if (glm::dot(shared, shared) < 1.0e-6f)
						continue;
					shared = glm::normalize(shared);
					if (glm::dot(shared, vertices[i].Normal) > 0.5f)
					{
						Vertex& vertex = vertices[i];
						vertex.Normal = shared;
						vertex.Tangent = glm::normalize(vertex.Tangent - shared * glm::dot(vertex.Tangent, shared));
						vertex.Binormal = glm::normalize(vertex.Binormal - shared * glm::dot(vertex.Binormal, shared));
					}
				}
				AddFeatureMesh(vertices, parts[index].Indices, tint * light[index], rockTexture, false, rockNormal);
			}
		}
	}

	bool Terrain::IsUnderWater(float x, float z, float height) const
	{
		for (size_t i = 0; i + 1 < m_LakeRects.size(); i += 2)
		{
			const glm::vec3 &low = m_LakeRects[i], &high = m_LakeRects[i + 1];
			if (x >= low.x && x <= high.x && z >= low.z && z <= high.z && height < low.y + 0.3f) // the raised ground around a lake, at + 0.5, grows plants
				return true;
		}
		for (size_t i = 0; i + 1 < m_RiverPieces.size(); i += 2)
		{
			if (InRiverPiece(m_RiverPieces[i], m_RiverPieces[i + 1], m_RiverHalves[i / 2], { x, height, z }, 1.0f, 0.3f))
				return true;
		}
		return false;
	}

	bool Terrain::IsChunkRayTraced(size_t chunk, const glm::vec3& viewer) const
	{
		const Node& node = m_Nodes[chunk];
		const float size = float(ChunkQuads << node.Level) * GetSpacing();
		const glm::vec2 low = glm::vec2(node.X, node.Z) * size - 0.5f * m_Size, at(viewer.x, viewer.z);
		return glm::distance(at, glm::clamp(at, low, low + size)) < 300.0f;
	}

	std::vector<uint8_t> Terrain::GetFarForestFeatures() const
	{
		std::vector<uint8_t> forest(m_FeatureMeshes.size(), 0);
		for (const FarTile& tile : m_FarTiles)
		{
			if (tile.Feature != SIZE_MAX)
				forest[tile.Feature] = 1;
		}
		// The land past the map is too far for ray tracing as well.
		if (m_SurroundsFeature < forest.size())
			forest[m_SurroundsFeature] = 1;
		return forest;
	}

	void Terrain::FinishPlanting()
	{
		if (m_PlantJob.valid())
			m_PlantJob.get();
		m_PlantCentre = glm::vec3(1.0e9f);
	}

	void Terrain::SyncPlants(RenderScene& renderScene, const glm::mat4& transform, const glm::vec3& camera, uint64_t owner, bool visible)
	{
		if (!m_HasPlants)
			return;
		if (m_PlantMeshes.empty())
			BuildPlantMeshes();
		const glm::vec3 local = glm::vec3(glm::inverse(transform) * glm::vec4(camera, 1.0f));
		if (m_PlantJob.valid() && m_PlantJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
			m_Plants = m_PlantJob.get();
		if (!m_PlantJob.valid() && glm::length(glm::vec2(local.x - m_PlantCentre.x, local.z - m_PlantCentre.z)) > 12.0f)
		{
			// The first time, and after a jump, at once; while moving, on another thread so no frame waits.
			const bool jump = glm::length(glm::vec2(local.x - m_PlantCentre.x, local.z - m_PlantCentre.z)) > 60.0f;
			m_PlantCentre = local;
			if (jump)
				m_Plants = PlacePlants(local);
			else
				m_PlantJob = std::async(std::launch::async, [this, local] { return PlacePlants(local); });
		}
		StaticMeshSyncInputs inputs;
		inputs.Visible = visible;
		const glm::vec3 eye = glm::round(camera / 4.0f) * 4.0f;
		const bool wind = renderScene.GetWind().Speed > 0.0f;
		for (const PlantInstance& plant : m_Plants)
		{
			inputs.StaticMeshHandle = m_PlantMeshes[plant.Mesh];
			inputs.WorldTransform = transform * plant.Transform;
			inputs.RayTraced = plant.Mesh != Grass && plant.Mesh != GrassCard && plant.Mesh != Fern && plant.Mesh != Weed;
			const bool tree = plant.Mesh == Trunk || (plant.Mesh >= Crown0 && plant.Mesh <= Crown2)
				|| plant.Mesh == BirchTrunk || plant.Mesh == BirchCrown;
			const bool crown = (plant.Mesh >= Crown0 && plant.Mesh <= Crown2) || plant.Mesh == BirchCrown;
			const bool living = tree || plant.Mesh == Fern || plant.Mesh == Bush || plant.Mesh == Weed
				|| plant.Mesh == Grass || plant.Mesh == GrassCard;
			const float tall = glm::length(glm::vec3(inputs.WorldTransform[1]));
			const float wide = glm::length(glm::vec3(inputs.WorldTransform[0]));
			const bool stump = plant.Mesh == Trunk && tall < 0.2f * wide;
			inputs.Tree = crown;
			inputs.Sways = living && !stump && wind
				&& glm::distance(eye, glm::vec3(inputs.WorldTransform[3])) < PlantSwayRadius;
			renderScene.SyncStaticMesh(owner ^ (0xD1B54A32D192ED03ull * (plant.ID + 1)), inputs);
		}
		inputs.Sways = false;
		inputs.Tree = false;
		inputs.RayTraced = false; // footprints and tyre marks lie on the ground
		for (const PlantInstance& mark : m_Tracks)
		{
			inputs.StaticMeshHandle = m_PlantMeshes[mark.Mesh];
			inputs.WorldTransform = transform * mark.Transform;
			renderScene.SyncStaticMesh(owner ^ (0x9FB21C651E98DF25ull * (mark.ID + 1)), inputs);
		}
	}

}
