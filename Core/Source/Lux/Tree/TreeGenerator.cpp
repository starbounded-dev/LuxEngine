// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

// Section numbers are the paper's. It works with Z up; the meshes are turned to Y up as they are written.
#include "lpch.h"
#include "TreeGenerator.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>

namespace Lux {

	namespace {

		constexpr float Pi = 3.14159265359f;
		constexpr size_t MaxStems = 20000, MaxLeaves = 100000; // a slider cannot ask for all memory

		uint32_t Hash(uint32_t a, uint32_t b)
		{
			uint32_t h = a * 0x9E3779B9u ^ b * 0x85EBCA6Bu;
			h = (h ^ (h >> 16)) * 0x7FEB352Du;
			return h ^ (h >> 15);
		}

		struct Random
		{
			uint32_t State;
			float Next() { State = Hash(State, 0x2545F491u); return float(State >> 8) / 16777216.0f; } // 0 to 1
			float Signed() { return Next() * 2.0f - 1.0f; }
		};

		glm::mat3 RotX(float degrees) { return glm::mat3(glm::rotate(glm::mat4(1.0f), glm::radians(degrees), { 1, 0, 0 })); }
		glm::mat3 RotY(float degrees) { return glm::mat3(glm::rotate(glm::mat4(1.0f), glm::radians(degrees), { 0, 1, 0 })); }
		glm::mat3 RotZ(float degrees) { return glm::mat3(glm::rotate(glm::mat4(1.0f), glm::radians(degrees), { 0, 0, 1 })); }

		float Degrees(float cosine) { return glm::degrees(std::acos(glm::clamp(cosine, -1.0f, 1.0f))); }

		glm::vec3 ToYUp(const glm::vec3& v) { return { v.x, v.z, -v.y }; }

		struct Stem
		{
			int32_t Level = 0;
			uint32_t Seed = 0;
			glm::vec3 Position{ 0.0f };
			glm::mat3 Frame{ 1.0f };    // z runs along the stem
			float Length = 0.0f, Radius = 0.0f;
			float LengthMax = 1.0f;     // the level's largest length share, for the child count
			float Offset = 0.0f, ParentLength = 0.0f; // where on the parent it starts
			// A clone picks up where it split off.
			int32_t Segment = 0;
			float SplitCorrection = 0.0f;
			float Share = 1.0f; // of a whole stem's children and leaves: each fork halves it
		};

		struct Grower
		{
			const TreeParameters& P;
			const TreeBuildSettings& Settings;
			TreeMesh& Mesh;
			float Scale = 1.0f;                // scale_tree
			uint32_t Seed = 0;                 // the tree's, for choices made leaf by leaf
			float Top = 0.0f;                  // of the highest stem, the same at every level
			std::array<float, 4> SplitError{}; // 4.2: fractions of a split, carried like dithering
			glm::vec3 CrownCentre{ 0.0f };
			glm::vec3 MassCentre{ 0.0f }; // of the leaves on the limb now growing
			glm::vec3 CrownMin{ 0.0f }, CrownMax{ 0.0f }; // leaf bounds, set after a first pass (interior thinning)
			glm::vec3 CrownHalf{ 0.0f }; // half extents of those bounds, for the depth test
			float CrownRadius = 0.0f;
			bool Thinning = false; // second pass: drop interior leaves stochastically

			const TreeLevel& Level(int32_t n) const { return P.Level[std::min(n, 3)]; }

			// The envelope of 4.6, for points in tree space.
			bool Inside(const glm::vec3& at) const
			{
				const float ratio = (Scale - at.z) / (Scale * (1.0f - P.BaseSize));
				return std::hypot(at.x, at.y) / Scale < P.PruneWidth * TreeShapeRatio(P, 8, ratio);
			}

			// Turns the frame for the step into segment `i`: curve (4.1), split correction (4.2), attraction (4.8).
			void Bend(const Stem& stem, glm::mat3& frame, int32_t i, Random& random) const
			{
				const TreeLevel& level = Level(stem.Level);
				const float res = (float)level.CurveRes;
				float curve = level.CurveBack == 0.0f ? level.Curve / res : (i < level.CurveRes / 2 ? level.Curve : level.CurveBack) / (res * 0.5f);
				curve += stem.SplitCorrection;
				if (stem.Level >= 2 && P.AttractionUp != 0.0f)
				{
					// Towards the vertical: which way local y leans says which way a turn about x goes.
					const float declination = Degrees(frame[2].z);
					curve -= P.AttractionUp * declination * frame[1].z / res;
				}
				const float wobble = std::max(level.CurveV, 0.0f) / res; // shortcut: negative CurveV (a helix) is not grown
				frame = frame * RotX(curve + wobble * random.Signed()) * RotY(wobble * random.Signed());
			}

			// 4.6: the longest the stem may be and stay in the envelope.
			float Prune(const Stem& stem) const
			{
				float length = stem.Length;
				const int32_t res = Level(stem.Level).CurveRes;
				for (int attempt = 0; attempt < 20; attempt++, length *= 0.85f)
				{
					glm::mat3 frame = stem.Frame;
					glm::vec3 at = stem.Position;
					bool inside = true;
					for (int32_t i = 0; i < res && inside; i++)
					{
						if (i > 0)
						{
							Random random{ Hash(stem.Seed, 100u + i - 1) }; // as Grow does
							Bend(stem, frame, i, random);
						}
						at += frame[2] * (length / res);
						inside = Inside(at);
					}
					if (inside)
						break;
				}
				return glm::mix(stem.Length, length, P.PruneRatio);
			}

			// 4.4
			float RadiusAt(const Stem& stem, float z) const
			{
				const float taper = Level(stem.Level).Taper;
				const float unit = taper < 1.0f ? taper : taper < 2.0f ? 2.0f - taper : 0.0f;
				const float tapered = stem.Radius * (1.0f - unit * z);
				float radius = tapered;
				if (taper >= 1.0f)
				{
					const float fromEnd = (1.0f - z) * stem.Length;
					const bool rounded = taper < 2.0f;
					if (tapered > 0.0f ? (!rounded || fromEnd < tapered) : rounded && fromEnd < stem.Radius)
					{
						const float depth = rounded || taper > 3.0f ? 1.0f : taper - 2.0f;
						const float r = std::max(rounded ? std::max(tapered, fromEnd) : tapered, 1.0e-5f);
						const float along = rounded ? fromEnd : std::abs(fromEnd - 2.0f * r * std::floor(fromEnd / (2.0f * r) + 0.5f));
						radius = (rounded && along >= r) ? tapered : (1.0f - depth) * tapered + depth * std::sqrt(std::max(r * r - (along - r) * (along - r), 0.0f));
					}
				}
				if (stem.Level == 0)
				{
					const float y = std::max(1.0f - 8.0f * z, 0.0f);
					radius *= P.Flare * (std::pow(100.0f, y) - 1.0f) / 100.0f + 1.0f;
				}
				return std::max(radius, 0.0f);
			}

			int32_t Sides(int32_t level) const
			{
				constexpr int32_t sides[4] = { 20, 7, 4, 3 };
				return std::max(3, (int32_t)std::lround(sides[std::min(level, 3)] * Settings.SideScale));
			}

			// One ring of bark, `z` along the stem. Returns its first vertex.
			uint32_t Ring(const Stem& stem, const glm::vec3& centre, const glm::mat3& frame, float z, float repeats)
			{
				TreeGeometry& bark = Mesh.Bark;
				const uint32_t first = (uint32_t)bark.Vertices.size();
				const int32_t sides = Sides(stem.Level);
				const float collar = stem.Level == 1 ? 1.0f - glm::smoothstep(0.0f, 0.12f, z) : 0.0f;
				const float radius = RadiusAt(stem, z) * (1.0f + 0.48f * collar);
				for (int32_t k = 0; k <= sides; k++) // the seam is doubled for the uvs
				{
					const float u = float(k) / sides, angle = 2.0f * Pi * u;
					const float lobe = stem.Level == 0 && P.Lobes > 0 ? 1.0f + P.LobeDepth * std::sin(P.Lobes * angle) : 1.0f;
					const glm::vec3 out = frame[0] * std::cos(angle) + frame[1] * std::sin(angle);
					const glm::vec3 tangent = frame[1] * std::cos(angle) - frame[0] * std::sin(angle);
					bark.Vertices.push_back({ ToYUp(centre + out * radius * lobe), ToYUp(glm::normalize(out + frame[2] * (0.32f * collar))), ToYUp(tangent), { u * repeats, z * stem.Length } });
				}
				return first;
			}

			void Join(uint32_t below, uint32_t above, int32_t sides)
			{
				for (int32_t k = 0; k < sides; k++)
				{
					const uint32_t a = below + k, b = below + k + 1, c = above + k + 1, d = above + k;
					Mesh.Bark.Indices.insert(Mesh.Bark.Indices.end(), { a, b, c, a, c, d });
				}
			}

			void Roots(const Stem& trunk)
			{
				Random random{ trunk.Seed };
				for (int i = 0; i < 6; i++)
				{
					Stem root;
					root.Level = 2;
					root.Length = trunk.Radius * (4.6f + random.Signed());
					root.Radius = trunk.Radius * 0.67f;
					const glm::mat3 frame = RotZ(i * 60.0f + 16.0f * random.Signed()) * RotY(90.0f);
					uint32_t previous = 0;
					for (int k = 0; k <= 5; k++)
					{
						const float t = k * 0.2f;
						glm::vec3 centre = frame[2] * (t * root.Length);
						centre.z = trunk.Radius * (1.5f * (1.0f - t) * (1.0f - t) - 0.32f);
						const uint32_t ring = Ring(root, centre, frame, t, 1.0f);
						if (k)
							Join(previous, ring, Sides(root.Level));
						previous = ring;
					}
				}
			}

			void LeafQuad(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
			{
				Mesh.Leaves.Indices.insert(Mesh.Leaves.Indices.end(), { a, b, c, a, c, d });
				if (Settings.TwoSidedLeaves)
					Mesh.Leaves.Indices.insert(Mesh.Leaves.Indices.end(), { a, c, b, a, d, c });
			}

			glm::vec2 LeafUV(glm::vec2 uv) const
			{
				// The mesh shaders flip V. Our atlas rows start at the stalk, so convert from
				// picture coordinates here. An artist's material keeps normal mesh coordinates.
				if (P.LeafAtlas > 1)
					uv.y = 1.0f - uv.y;
				return uv;
			}

			// A close leaf bends along its midrib and cups on either side of it. Its stalk is
			// at the middle of the first row in the last cell of the broadleaf atlas.
			void Blade(const glm::vec3& at, const glm::mat3& frame, Random& random)
			{
				const glm::vec3 along = frame[2];
				const glm::vec3 side = glm::cross(along, glm::vec3(0.0f, 0.0f, 1.0f));
				const glm::vec3 level = glm::dot(side, side) > 1.0e-6f ? glm::normalize(side) : frame[0];
				const float roll = 0.8f * random.Signed();
				const glm::vec3 across = level * std::cos(roll) + glm::cross(level, along) * std::sin(roll);
				const glm::vec3 up = glm::cross(across, along);
				const float length = P.BladeLength * (1.0f + 0.24f * random.Signed());
				const float half = P.BladeWidth * 0.5f * (1.0f + 0.2f * random.Signed());
				const float bend = 0.08f + 0.06f * random.Signed();
				const float fold = 0.28f + 0.12f * random.Signed();
				const uint32_t first = static_cast<uint32_t>(Mesh.Leaves.Vertices.size());
				for (int32_t row = 0; row < 3; row++)
				{
					const float v = row * 0.5f;
					const glm::vec3 centre = at + along * (length * v) + up * (length * bend * 4.0f * v * (1.0f - v));
					for (int32_t column = 0; column < 3; column++)
					{
						const float x = static_cast<float>(column - 1);
						const glm::vec3 position = centre + across * (half * x) + up * (half * fold * std::abs(x));
						const glm::vec3 normal = glm::normalize(up - along * (bend * 4.0f * (1.0f - 2.0f * v)) - across * (x * fold));
						const glm::vec2 uv(0.5f + column * 0.25f, 0.5f + v * 0.5f);
						Mesh.Leaves.Vertices.push_back({ ToYUp(position), ToYUp(normal), ToYUp(across), LeafUV(uv) });
						if (row && column)
						{
							const uint32_t i = first + row * 3 + column;
							LeafQuad(i - 4, i - 3, i, i - 1);
						}
					}
				}
			}

			// Replace a terminal sprig with a slender woody stem and alternate leaves. This is
			// surface detail only, so its random choices must not affect the tree's branching.
			void Twig(const glm::vec3& at, glm::mat3 frame, uint32_t seed)
			{
				Random random{ seed };
				Stem twig;
				twig.Level = 3;
				twig.Length = P.BladeLength * (3.4f + 1.0f * random.Signed());
				twig.Radius = twig.Length * 0.009f;
				glm::vec3 from = at;
				float turn = 180.0f * random.Signed();
				uint32_t ring = Ring(twig, from, frame, 0.0f, 1.0f);
				for (int32_t i = 0; i < 4; i++)
				{
					const glm::vec3 step = frame[2] * (twig.Length * 0.25f);
					for (int32_t k = 0; k < 2; k++)
					{
						turn += 175.0f + 20.0f * random.Signed();
						const float pitch = 57.0f + 18.0f * random.Signed();
						Blade(from + step * (0.3f + k * 0.5f), frame * RotZ(turn) * RotX(pitch), random);
					}
					from += step;
					frame = frame * RotX(8.0f * random.Signed()) * RotY(8.0f * random.Signed());
					const uint32_t next = Ring(twig, from, frame, (i + 1) * 0.25f, 1.0f);
					Join(ring, next, Sides(twig.Level));
					ring = next;
				}
			}

			// 4.5 and 4.9: one leaf at `at`, pointing along the frame's z.
			void Leaf(const glm::vec3& at, glm::mat3 frame, uint32_t seed, bool terminal)
			{
				if (Mesh.LeafCount >= MaxLeaves)
					return;
				// Cook et al. (2007), stochastic simplification: at far levels drop leaves from the crown
				// interior first. The outer shell carries the silhouette and coverage, so it stays; interior
				// leaves (depth < 1) are dropped with probability rising towards the centre. Deterministic
				// per leaf so LODs do not reshuffle the tree.
				if (Thinning && Settings.ThinInterior > 0.0f && CrownRadius > 0.0f)
				{
					const glm::vec3 centre = (CrownMin + CrownMax) * 0.5f;
					// Depth in units of the crown's own extents: ~1 on the shell in any direction, 0 at the
					// centre. (An isotropic radius would score shell leaves ~0.58 and thin the silhouette.)
					const glm::vec3 half = glm::max(CrownHalf, glm::vec3(0.001f));
					const float depth = glm::clamp(glm::length((at - centre) / half), 0.0f, 1.0f);
					const float keep = glm::mix(Settings.ThinInterior, 1.0f, std::pow(depth, 1.5f));
					const float roll = float(Hash((uint32_t)Mesh.LeafCount ^ Seed, 131u) >> 8) / 16777216.0f;
					if (roll > keep)
					{
						Mesh.LeafCount++;
						return;
					}
				}
				if (P.LeafBend > 0.0f)
				{
					// The blade is the x z plane, so y is its normal. Turn it outwards, then up.
					const glm::vec3 normal = frame[1];
					float turn = std::atan2(at.y, at.x) - std::atan2(normal.y, normal.x);
					turn = std::remainder(turn, 2.0f * Pi);
					frame = RotZ(glm::degrees(turn) * P.LeafBend) * frame;
					const glm::vec3 turned = frame[1];
					const glm::vec3 axis = glm::cross(turned, glm::vec3(0.0f, 0.0f, 1.0f));
					if (glm::dot(axis, axis) > 1.0e-8f)
						frame = glm::mat3(glm::rotate(glm::mat4(1.0f), std::acos(glm::clamp(turned.z, -1.0f, 1.0f)) * P.LeafBend, glm::normalize(axis))) * frame;
				}
				const bool blades = P.LeafAtlas == 2 && P.BladeLength > 0.0f;
				if (blades && terminal && Settings.LeafPlanes > 1 && Settings.Quality >= 0.5f && Hash(seed, 51u) % 3u == 0)
				{
					Twig(at, frame, seed);
					Mesh.LeafCount++;
					return;
				}
				// One card a leaf (far levels) covers less than two fanned ones, so it is larger.
				const float single = blades ? 1.36f : 1.15f;
				// A far card must not grow into a metre-wide square (Cook et al. 2007): cap the growth and
				// let LeafCountScale keep the crown's coverage instead. The cap is on the 1/sqrt(Quality) term.
				float growth = 1.0f / std::sqrt(Settings.Quality);
				if (Settings.MaxCardGrowth > 0.0f)
					growth = std::min(growth, Settings.MaxCardGrowth);
				const float length = P.LeafScale * growth * (Settings.LeafPlanes > 1 ? 1.0f : single);
				// Cards fanned about the stalk, each starting further along it, so they neither lie flat nor
				// meet in a cross. Each corner is lit half by where it sits in its limb's mass of leaves and
				// half by the way its card faces: every mass gets a lit and a shaded side.
				const int32_t atlas = std::max(P.LeafAtlas, 1);
				const uint32_t cellCount = static_cast<uint32_t>(atlas * atlas) - (blades ? 1u : 0u);
				const uint32_t cell = Hash(static_cast<uint32_t>(Mesh.LeafCount) ^ Seed, 77u) % cellCount;
				const glm::vec2 cellAt(float(cell % atlas), float(cell / atlas));
				for (int32_t plane = 0; plane < std::max(Settings.LeafPlanes, 1); plane++)
				{
					const glm::mat3 turned = Settings.LeafPlanes > 1 ? frame * RotZ(plane % 2 ? 50.0f : -15.0f) * RotX(plane % 2 ? 22.0f : -8.0f) : frame;
					glm::vec3 foot = blades ? at : at + frame[2] * (length * 0.3f * plane);
					glm::vec3 along = turned[2] * length;
					glm::vec3 across = turned[0] * (length * P.LeafScaleX * 0.5f);
					glm::vec3 bow(0.0f);
					if (P.FlatSprays == 1)
					{
						// Out along the twig and down a little; the second card is rolled so a spray seen edge on stays.
						const glm::vec3 direction = glm::normalize(frame[2] - glm::vec3(0.0f, 0.0f, 0.35f));
						const glm::vec3 side = glm::cross(direction, glm::vec3(0.0f, 0.0f, 1.0f));
						const glm::vec3 level = glm::dot(side, side) > 1.0e-6f ? glm::normalize(side) : frame[0];
						const float roll = glm::radians(plane % 2 ? 40.0f : -10.0f);
						along = direction * length;
						across = (level * std::cos(roll) + glm::cross(level, direction) * std::sin(roll)) * (length * P.LeafScaleX * 0.5f);
					}
					if (P.HangingStrands)
					{
						// Straight down whatever the twig does, the second card at right angles to the first. Far
						// levels widen the strands rather than lengthen them, or the curtains would grow.
						glm::vec3 radial(at.x - CrownCentre.x, at.y - CrownCentre.y, 0.0f);
						radial = glm::dot(radial, radial) > 1.0e-6f ? glm::normalize(radial) : glm::vec3(1.0f, 0.0f, 0.0f);
						const float vary = float(Hash((uint32_t)Mesh.LeafCount ^ Seed, 91u) >> 8) / 16777216.0f;
						// Each limb hangs its own length, so the curtains part instead of ending in one hem.
						const float limb = float(Hash((uint32_t)Mesh.StemCount[1] ^ Seed, 93u) >> 8) / 16777216.0f;
						const float hang = std::min(P.LeafScale * 3.2f * (0.3f + 1.1f * limb + 0.5f * vary), std::max(at.z - 1.3f, 0.3f)); // clear of the ground, so the trunk shows
						const float halfGrowth = Settings.MaxCardGrowth > 0.0f ? std::min(1.0f / std::sqrt(Settings.Quality), Settings.MaxCardGrowth) : std::min(1.0f / std::sqrt(Settings.Quality), 3.0f);
						const float half = P.LeafScale * P.LeafScaleX * 0.8f * halfGrowth;
						foot = at;
						along = glm::normalize(glm::vec3(0.0f, 0.0f, -1.0f) + radial * (0.05f + 0.35f * vary)) * hang;
						across = (plane % 2 ? radial : glm::vec3(-radial.y, radial.x, 0.0f)) * half;
						// Each strand hangs turned its own way, so a curtain catches the light unevenly.
						across = glm::mat3(glm::rotate(glm::mat4(1.0f), (vary - 0.5f) * 2.4f, glm::vec3(0.0f, 0.0f, 1.0f))) * across;
						// A strand leaves its twig outwards and curves into the fall.
						bow = radial * (hang * 0.16f * (1.0f - 0.6f * vary));
					}
					// A far card is many leaves' worth: centred where its leaf was, or the crown would grow.
					if (!P.HangingStrands)
						foot -= glm::normalize(along) * std::max(length - P.LeafScale, 0.0f) * 0.5f;
					// Far away a willow strand is thinner than a pixel and fails the alpha test, so a far card shows
					// one strand of the picture stretched over its whole width.
					const bool oneStrand = P.HangingStrands && P.LeafAtlas == 2 && Settings.Quality <= 0.6f;
					const float u0 = oneStrand ? 0.10f : 0.0f;
					const float u1 = oneStrand ? (Settings.Quality > 0.2f ? 0.42f : 0.34f) : 1.0f;
					// A curved strand is cut into pieces near the camera, one is enough elsewhere.
					const int32_t pieces = P.HangingStrands ? (Settings.Quality > 0.6f ? 5 : Settings.Quality > 0.2f ? 3 : 1) : 1;
					const float twist = pieces > 1 ? 1.9f * (float(Hash(seed, 242u) % 1001u) / 500.0f - 1.0f) : 0.0f;
					auto edge = [&](float t)
					{
						return pieces == 1 ? across : RotZ(57.29578f * twist * t) * across * (1.0f - 0.26f * t * t);
					};
					auto spine = [&](float t)
					{
						return foot + along * t + bow * std::sin(Pi * t) + across * (0.19f * twist * std::sin(2.0f * Pi * t));
					};
					if (pieces == 5 && plane == 0 && Hash(seed, 43u) % 5u == 0)
					{
						Stem twig;
						twig.Level = 3;
						twig.Length = glm::length(along);
						twig.Radius = twig.Length * 0.005f;
						uint32_t previous = 0;
						for (int k = 0; k <= pieces; k++)
						{
							const float t = float(k) / pieces;
							const uint32_t ring = Ring(twig, spine(t), RotX(180.0f), t, 1.0f);
							if (k)
								Join(previous, ring, Sides(3));
							previous = ring;
						}
					}
					// Both faces share their corners: the back is the same triangles wound the other way.
					for (int32_t piece = 0; piece < pieces; piece++)
					{
						const float t0 = float(piece) / pieces, t1 = float(piece + 1) / pieces;
						const glm::vec3 from = spine(t0), to = spine(t1);
						const glm::vec3 corners[4] = { from - edge(t0), from + edge(t0), to + edge(t1), to - edge(t1) };
						const glm::vec2 uvs[4] = { { u0, t0 }, { u1, t0 }, { u1, t1 }, { u0, t1 } };
						const glm::vec3 centre = (from + to) * 0.5f;
						glm::vec3 face = glm::normalize(glm::cross(edge((t0 + t1) * 0.5f), to - from));
						if (glm::dot(face, centre - MassCentre) < 0.0f)
							face = -face;
						const uint32_t first = (uint32_t)Mesh.Leaves.Vertices.size();
						for (int i = 0; i < 4; i++)
						{
							const glm::vec3 outward = glm::normalize(corners[i] - MassCentre + glm::vec3(0.0f, 0.0f, 0.001f));
							// Hanging strands face sideways: lit from above as much as a leaf, they turn chalky far off.
							const float up = P.HangingStrands ? 0.08f : 0.35f;
							const float weight = P.HangingStrands ? 1.4f : blades ? 0.5f : 0.8f;
							const glm::vec3 normal = glm::normalize(outward + face * weight + glm::vec3(0.0f, 0.0f, up));
							const glm::vec2 uv = LeafUV((uvs[i] + cellAt) / static_cast<float>(atlas));
							Mesh.Leaves.Vertices.push_back({ ToYUp(corners[i]), ToYUp(normal), ToYUp(glm::normalize(edge(i < 2 ? t0 : t1))), uv });
						}
						LeafQuad(first, first + 1, first + 2, first + 3);
					}
				}
				Mesh.LeafCount++;
			}

			// The frame of a child or leaf leaving the parent frame (4.3).
			glm::mat3 ChildFrame(const Stem& parent, const glm::mat3& frame, int32_t childLevel, float offset, int32_t index, float& turn, Random& random) const
			{
				const TreeLevel& child = Level(childLevel);
				float down = child.DownAngle;
				if (child.DownAngleV >= 0.0f)
					down += child.DownAngleV * random.Signed();
				else
				{
					const float base = parent.Level == 0 ? P.BaseSize * Scale : 0.0f;
					const float ratio = (parent.Length - offset) / std::max(parent.Length - base, 1.0e-4f);
					down += child.DownAngleV * (1.0f - 2.0f * TreeShapeRatio(P, 0, ratio));
				}
				float around;
				if (child.Rotate >= 0.0f)
					around = turn += child.Rotate + child.RotateV * random.Signed();
				else
					around = (index % 2 ? 1.0f : -1.0f) * (180.0f + child.Rotate + child.RotateV * random.Signed());
				return frame * RotZ(around) * RotX(down);
			}

			void Grow(Stem stem)
			{
				const int32_t n = stem.Level;
				const TreeLevel& level = Level(n);
				const int32_t res = std::max(level.CurveRes, 1);
				if (Mesh.StemCount[n] >= MaxStems || stem.Length <= 0.001f)
					return;
				Mesh.StemCount[n]++;
				Top = std::max(Top, stem.Position.z);

				// What grows on this stem: stems of the next level, or leaves on the last.
				const bool leafy = n + 1 >= std::min(P.Levels, 4);
				const float base = n == 0 ? std::min(P.BaseSize * Scale, stem.Length) : (leafy ? P.LeafStart : level.BranchStart) * stem.Length;
				float count = 0.0f;
				if (leafy)
				{
					// shortcut: negative Leaves (a palm's fan) grows nothing yet.
					if (P.Leaves > 0.0f && n > 0)
						count = P.Leaves * TreeShapeRatio(P, 4, stem.Offset / std::max(stem.ParentLength, 1.0e-4f)) * Settings.Quality;
					else if (P.Leaves > 0.0f)
						count = P.Leaves * Settings.Quality;
				}
				else if (n == 0)
					count = Level(1).Branches;
				else if (n == 1)
					count = Level(2).Branches * (0.2f + 0.8f * (stem.Length / std::max(stem.ParentLength, 1.0e-4f)) / std::max(stem.LengthMax, 1.0e-4f));
				else
					count = Level(n + 1).Branches * (1.0f - 0.5f * stem.Offset / std::max(stem.ParentLength, 1.0e-4f));
				count *= stem.Share;
				// Willow length stays fixed. Compensate the width alone, before stochastic rounding
				// so sparse twigs are distributed across the whole crown.
				if (leafy && P.HangingStrands && Settings.MaxCardGrowth > 0.0f)
				{
					const float width = std::min(1.0f / std::sqrt(Settings.Quality), Settings.MaxCardGrowth);
					const float taper = Settings.Quality <= 0.2f ? 1.4f : 1.6f;
					count *= taper / (Settings.Quality * width);
				}
				// Far levels ask a twig for less than one leaf, which would round to none on every twig: give
				// that many twigs one leaf each instead.
				if (leafy && count > 0.0f && count < 1.0f && Settings.Quality < 1.0f)
					count = float(Hash(stem.Seed, 95u) >> 8) / 16777216.0f < count ? 1.0f : 0.0f;
				// Offset the card-growth cap: more, smaller cards keep the same projected coverage (Cook et al.).
				// Applied after the sub-one dither above, or the multiplier would be swallowed by it at far levels.
				if (leafy && !P.HangingStrands)
					count *= Settings.LeafCountScale;

				const int32_t sides = Sides(n);
				const bool drawn = n <= Settings.MaxStemLevel;
				const float repeats = std::max(1.0f, std::round(2.0f * Pi * stem.Radius / 0.8f));
				const float segment = stem.Length / res;
				float spacing = count > 0.0f ? (stem.Length - base) / count : 0.0f;
				// Children sit at fixed places along the whole stem, so clones share them out the same way.
				int32_t child = count > 0.0f ? (int32_t)std::max(0.0f, std::ceil((stem.Segment * segment - base) / spacing - 0.5f)) : 0;
				float turn = 0.0f;
				uint32_t ring = drawn ? Ring(stem, stem.Position, stem.Frame, float(stem.Segment) / res, repeats) : 0;

				for (int32_t i = stem.Segment; i < res; i++)
				{
					Random random{ Hash(stem.Seed, 100u + i) };
					const glm::vec3 from = stem.Position;
					const glm::mat3 frame = stem.Frame;

					// The tube along this segment, with extra rings where the flare or the lobes need them.
					const int32_t rings = n == 0 && i == 0 ? 8 : n == 1 && i == 0 ? 3 : 1;
					if (drawn)
					{
						for (int32_t r = 1; r <= rings; r++)
						{
							const float t = float(r) / rings;
							const uint32_t next = Ring(stem, from + frame[2] * (segment * t), frame, (i + t) / res, repeats);
							Join(ring, next, sides);
							ring = next;
						}
					}

					// Children and leaves of this segment.
					while (count > 0.0f && base + (child + 0.5f) * spacing < (i + 1) * segment && child < (int32_t)std::ceil(count - 0.5f))
					{
						float offset = base + (child + 0.5f) * spacing;
						Random own{ Hash(stem.Seed, 1000u + child) };
						// A conifer's limbs leave the trunk in tiers, with sky between one tier and the next.
						if (P.FlatSprays == 1 && n == 0 && !leafy)
						{
							const float tier = (stem.Length - base) / 15.0f;
							offset = base + (std::floor((offset - base) / tier) + 0.5f + 0.22f * own.Signed()) * tier;
						}
						const glm::vec3 at = from + frame[2] * (offset - i * segment);
						if (leafy)
						{
							const glm::mat3 leafFrame = ChildFrame(stem, frame, n + 1, offset, child, turn, own);
							Leaf(at, leafFrame, own.State, child + 1.5f >= count);
						}
						else
							Child(stem, at, frame, offset, child, turn, own);
						child++;
					}

					stem.Position = from + frame[2] * segment;
					if (i + 1 >= res)
						break;

					Stem bent = stem;
					Bend(bent, bent.Frame, i + 1, random);

					// 4.2: splits.
					int32_t splits = 0;
					if (n == 0 && i == 0 && P.BaseSplits > 0)
						splits = P.BaseSplits;
					else if (level.SegSplits > 0.0f)
					{
						splits = (int32_t)std::lround(level.SegSplits + SplitError[n]);
						SplitError[n] -= splits - level.SegSplits;
					}
					if (splits <= 0)
					{
						stem.Frame = bent.Frame;
						continue;
					}

					const float declination = Degrees(bent.Frame[2].z);
					const float angle = std::max(0.0f, level.SplitAngle + level.SplitAngleV * random.Signed() - declination);
					const float correction = -angle / std::max(res - i - 1, 1);
					auto spread = [&](float sign) { const float r = random.Next(); return sign * (20.0f + 0.75f * (30.0f + std::abs(declination - 90.0f)) * r * r); };
					const float side = random.Next() < 0.5f ? -1.0f : 1.0f;
					// Each side of a fork carries half as much, or a stem that keeps forking fills with twigs.
					stem.Share *= 0.5f;
					if (count > 0.0f)
					{
						count *= 0.5f;
						spacing *= 2.0f;
						child = (int32_t)std::max(0.0f, std::ceil(((i + 1) * segment - base) / spacing - 0.5f));
					}
					for (int32_t s = 0; s < splits; s++)
					{
						Stem clone = stem;
						clone.Seed = Hash(stem.Seed, 5000u + i * 16 + s);
						clone.Frame = RotZ(spread(s % 2 ? side : -side) * (1.0f + s / 2)) * (bent.Frame * RotX(angle));
						clone.Segment = i + 1;
						clone.SplitCorrection += correction;
						Grow(clone);
					}
					stem.Frame = RotZ(spread(side)) * (bent.Frame * RotX(angle));
					stem.SplitCorrection += correction;
				}
			}

			void Child(const Stem& parent, const glm::vec3& at, const glm::mat3& frame, float offset, int32_t index, float& turn, Random& random)
			{
				const int32_t n = parent.Level + 1;
				const TreeLevel& level = Level(n);
				Stem stem;
				stem.Level = n;
				stem.Seed = Hash(parent.Seed, 2000u + index);
				stem.Position = at;
				stem.Frame = ChildFrame(parent, frame, n, offset, index, turn, random);
				stem.Offset = offset;
				stem.ParentLength = parent.Length;
				stem.LengthMax = level.Length + level.LengthV * random.Signed();
				if (n == 1)
				{
					const float base = P.BaseSize * Scale;
					stem.Length = parent.Length * stem.LengthMax * TreeShapeRatio(P, P.Shape, (parent.Length - offset) / std::max(parent.Length - base, 1.0e-4f));
				}
				else
					stem.Length = stem.LengthMax * (parent.Length - 0.6f * offset);
				if (n == 1)
				{
					const float angle = std::atan2(-stem.Frame[2].y, stem.Frame[2].x);
					const int sector = static_cast<int>(std::round(angle * 4.0f / Pi)) & 7;
					const float shade = P.Shade[sector];
					if (float(Hash(stem.Seed, 71u) >> 8) < shade * 0.65f * 16777216.0f)
						return;
					stem.Length *= 1.0f - 0.55f * shade;
				}
				if (P.PruneRatio > 0.0f)
					stem.Length = Prune(stem);
				if (stem.Length <= 0.0f)
					return;
				stem.Radius = std::min(parent.Radius * std::pow(stem.Length / parent.Length, P.RatioPower), RadiusAt(parent, offset / parent.Length));
				if (n == std::max(1, P.Levels - 2))
					MassCentre = stem.Position + stem.Frame[2] * (stem.Length * 0.6f);
				Grow(stem);
			}
		};

		// The paper's appendix, adapted for real time: the willow and tupelo stop at three stem
		// levels with more leaves on each. A "leaf" is a tuft of
		// several on a stalk (TreeMeshes.cpp), so it is larger than the paper's and there are fewer.
		TreeParameters Aspen()
		{
			TreeParameters p;
			p.Shape = 7; p.BaseSize = 0.4f; p.Scale = 13; p.ScaleV = 3; p.Levels = 3; p.Ratio = 0.015f; p.RatioPower = 1.2f;
			p.Lobes = 5; p.LobeDepth = 0.07f; p.Flare = 0.6f; p.Leaves = 6; p.LeafStart = 0.4f; p.LeafScale = 0.27f; p.LeafScaleX = 0.9f; p.LeafAtlas = 2;
			p.BladeLength = 0.068f; p.BladeWidth = 0.064f;
			p.AttractionUp = 0.5f;
			//           down  V    rot  V  n   len  V   tap split ang  V  res curve back V
			p.Level = { { { 0, 0, 0, 0, 0, 1, 0, 1, 0, 0, 0, 3, 0, 0, 20 },
				{ 60, -50, 140, 0, 34, 0.34f, 0.14f, 1, 0, 0, 0, 5, -40, 0, 50 },
				{ 45, 10, 140, 0, 30, 0.6f, 0, 1, 0, 0, 0, 3, -40, 0, 75 },
				{ 45, 10, 77, 0, 10, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 } } };
			return p;
		}

		TreeParameters Tupelo()
		{
			TreeParameters p;
			p.Shape = 4; p.BaseSize = 0.2f; p.Scale = 23; p.ScaleV = 5; p.Levels = 3; p.Ratio = 0.015f; p.RatioPower = 1.3f;
			p.Lobes = 3; p.LobeDepth = 0.1f; p.Flare = 1; p.Leaves = 28; p.LeafScale = 0.44f; p.LeafScaleX = 0.85f; p.LeafAtlas = 2;
			p.BladeLength = 0.12f; p.BladeWidth = 0.075f;
			p.AttractionUp = 0.5f;
			p.Level = { { { 0, 0, 0, 0, 0, 1, 0, 1.1f, 0, 0, 0, 10, 0, 0, 40 },
				{ 60, -40, 140, 0, 50, 0.3f, 0.05f, 1, 0, 0, 0, 10, 0, 0, 90 },
				{ 30, 10, 140, 0, 25, 0.6f, 0.1f, 1, 0, 0, 0, 10, -10, 0, 150 },
				{ 45, 10, 140, 0, 12, 0.4f, 0, 1, 0, 0, 0, 1, 0, 0, 0 } } };
			return p;
		}

		TreeParameters Willow()
		{
			TreeParameters p;
			p.Shape = 3; p.BaseSize = 0.05f; p.Scale = 15; p.ScaleV = 5; p.Levels = 3; p.Ratio = 0.03f; p.RatioPower = 2;
			p.Lobes = 9; p.LobeDepth = 0.03f; p.Flare = 0.75f; p.BaseSplits = 2; p.Leaves = 18; p.LeafScale = 0.5f; p.LeafScaleX = 0.7f; p.LeafAtlas = 2; p.HangingStrands = 1;
			p.AttractionUp = -3; p.PruneRatio = 1; p.PruneWidth = 0.4f; p.PruneWidthPeak = 0.6f; p.PrunePowerLow = 0.001f; p.PrunePowerHigh = 0.5f;
			p.Level = { { { 0, 0, 0, 0, 0, 0.8f, 0, 1, 0.1f, 3, 0, 8, 0, 20, 120 },
				{ 20, 10, -120, 30, 25, 0.5f, 0.1f, 1, 0.2f, 30, 10, 16, 40, 80, 90 },
				{ 30, 10, -120, 30, 10, 1.5f, 0, 1, 0.2f, 45, 20, 12, 0, 0, 0 },
				{ 20, 10, 140, 0, 300, 0.1f, 0, 1, 0, 0, 0, 1, 0, 0, 0 } } };
			return p;
		}

		TreeParameters Oak()
		{
			TreeParameters p;
			// One leader with spreading scaffold limbs. Splitting the trunk at every bend divides
			// its child count until the tallest forks have no branches left to carry leaves.
			p.Shape = 4; p.BaseSize = 0.18f; p.Scale = 10; p.ScaleV = 2; p.Levels = 4; p.Ratio = 0.036f; p.RatioPower = 1.2f;
			p.Lobes = 5; p.LobeDepth = 0.1f; p.Flare = 0.8f; p.Leaves = 14; p.LeafScale = 0.38f; p.LeafScaleX = 0.9f; p.FlatSprays = 2;
			p.PruneRatio = 0.68f; p.PruneWidth = 0.59f; p.PrunePowerLow = 0.19f; p.PrunePowerHigh = 0.5f;
			p.LeafStart = 0.22f; p.LeafAtlas = 2; p.AttractionUp = 0.5f;
			p.BladeLength = 0.105f; p.BladeWidth = 0.069f;
			p.Level = { { { 0, 0, 0, 0, 0, 0.92f, 0, 1, 0, 0, 0, 13, 12, -22, 83 },
				{ 46, -22, 137, 31, 15, 0.71f, 0.12f, 1, 0, 0, 0, 9, 22, -54, 108, 0.22f },
				{ 51, 24, 137, 25, 16, 0.58f, 0.14f, 1, 0, 0, 0, 5, -14, 0, 72, 0.16f },
				{ 52, 24, 137, 32, 6, 0.64f, 0.15f, 1, 0, 0, 0, 3, -12, 0, 45 } } };
			return p;
		}

		TreeParameters Spruce()
		{
			TreeParameters p;
			// One straight trunk, many short level branches drooping low and lifting high, twigs in a flat plane.
			p.Shape = 0; p.BaseSize = 0.12f; p.Scale = 14; p.ScaleV = 4; p.Levels = 3; p.Ratio = 0.018f; p.RatioPower = 1.1f;
			p.Flare = 0.6f; p.Leaves = 24; p.LeafScale = 0.42f; p.LeafScaleX = 0.6f; p.LeafBend = 0.0f; p.LeafAtlas = 2;
			p.FlatSprays = 1;
			p.AttractionUp = 0.3f;
			p.Level = { { { 0, 0, 0, 0, 0, 1, 0, 1, 0, 0, 0, 8, 0, 0, 8 },
				{ 82, -38, 140, 8, 64, 0.28f, 0.04f, 1, 0, 0, 0, 6, -18, 30, 20 },
				{ 55, 8, -110, 10, 12, 0.35f, 0.08f, 1, 0, 0, 0, 3, 10, 0, 25 },
				{ 45, 10, -130, 15, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 } } };
			return p;
		}

	}

	float TreeShapeRatio(const TreeParameters& p, int32_t shape, float ratio)
	{
		if (shape == 8)
		{
			if (ratio < 0.0f || ratio > 1.0f)
				return 0.0f;
			const float peak = glm::clamp(p.PruneWidthPeak, 0.001f, 0.999f);
			return ratio < 1.0f - peak ? std::pow(ratio / (1.0f - peak), p.PrunePowerHigh) : std::pow((1.0f - ratio) / peak, p.PrunePowerLow);
		}
		ratio = glm::clamp(ratio, 0.0f, 1.0f);
		switch (shape)
		{
		case 1: return 0.2f + 0.8f * std::sin(Pi * ratio);
		case 2: return 0.2f + 0.8f * std::sin(0.5f * Pi * ratio);
		case 3: return 1.0f;
		case 4: return 0.5f + 0.5f * ratio;
		case 5: return ratio <= 0.7f ? ratio / 0.7f : (1.0f - ratio) / 0.3f;
		case 6: return 1.0f - 0.8f * ratio;
		case 7: return ratio <= 0.7f ? 0.5f + 0.5f * ratio / 0.7f : 0.5f + 0.5f * (1.0f - ratio) / 0.3f;
		default: return 0.2f + 0.8f * ratio;
		}
	}

	TreeParameters GetTreePreset(TreeSpecies species)
	{
		switch (species)
		{
		case TreeSpecies::BlackTupelo: return Tupelo();
		case TreeSpecies::WeepingWillow: return Willow();
		case TreeSpecies::CaliforniaOak: return Oak();
		case TreeSpecies::Spruce: return Spruce();
		default: return Aspen();
		}
	}

	const char* TreeSpeciesName(TreeSpecies species)
	{
		constexpr const char* names[] = { "Quaking Aspen", "Black Tupelo", "Weeping Willow", "California Oak", "Spruce" };
		return species < TreeSpecies::Count ? names[(size_t)species] : "Unknown";
	}

	TreeParameters GetTreeParameters(TreeSpecies species, float age, TreeCondition condition)
	{
		TreeParameters p = GetTreePreset(species);
		age = glm::clamp(age, 0.0f, 1.0f);
		if (age < 0.5f) // young: smaller, thinner, fewer limbs
		{
			const float young = 1.0f - age * 2.0f;
			p.Scale *= 1.0f - 0.65f * young;
			p.ScaleV *= 1.0f - 0.65f * young;
			p.Ratio *= 1.0f - 0.2f * young;
			p.Level[1].Branches = (int32_t)std::lround(p.Level[1].Branches * (1.0f - 0.45f * young));
			if (species == TreeSpecies::CaliforniaOak)
			{
				p.Level[2].Branches *= 1.0f - 0.45f * young;
				p.LeafScale *= 1.0f - 0.34f * young;
			}
			if (young > 0.5f)
				p.BaseSplits = 0;
		}
		else // old: taller, a much thicker and flared trunk, crooked limbs, a thinner crown
		{
			const float old = age * 2.0f - 1.0f;
			p.Scale *= 1.0f + 0.2f * old;
			p.Ratio *= 1.0f + 0.8f * old;
			p.Flare *= 1.0f + old;
			p.Leaves *= 1.0f - 0.3f * old;
			for (TreeLevel& level : p.Level)
				level.CurveV *= 1.0f + 1.2f * old;
		}
		if (condition != TreeCondition::Living)
		{
			p.Leaves = 0.0f;
			p.Levels = std::min(p.Levels, 3); // the fine shoots have fallen away
			p.Scale *= 0.85f; // the top is broken off
			p.Level[1].CurveV += 60.0f;
			p.Level[1].Branches = (int32_t)std::lround(p.Level[1].Branches * 0.6f);
			p.Level[2].Branches = (int32_t)std::lround(p.Level[2].Branches * 0.25f);
		}
		if (condition == TreeCondition::Fallen)
		{
			p.Fallen = 1;
			p.BaseSplits = 0;
			// A short thick log: it shows in grass, and a long straight one would not follow the ground.
			p.Scale *= 0.6f;
			p.ScaleV *= 0.6f;
			p.Ratio *= 1.8f;
			p.Level[1].Length *= 0.25f; // stubs
			p.Level[1].Branches = (int32_t)std::lround(p.Level[1].Branches * 0.3f);
			p.Level[2].Branches = 0;
			p.Level[0].Taper = 0.3f; // a log broken off, not a point
		}
		return p;
	}

	TreeParameters VaryTreeParameters(TreeParameters p, uint32_t seed)
	{
		Random random{ Hash(seed, 0xD1FFu) };
		auto times = [&](auto& value, float low, float high) { value = std::remove_reference_t<decltype(value)>(value * (low + (high - low) * random.Next())); };
		const float usual = p.Scale;
		const bool spreading = p.FlatSprays == 2;
		times(p.Scale, 0.8f, 1.28f);       // height
		times(p.Ratio, 0.8f, 1.25f);        // girth
		times(p.BaseSize, spreading ? 0.94f : 0.65f, spreading ? 1.23f : 1.4f);
		p.BaseSize = std::min(p.BaseSize, 0.6f);
		times(p.Leaves, 0.95f, 1.3f);
		if (spreading)
		{
			// Keep the area of foliage in proportion to the area the branches cover.
			p.ScaleV *= 0.3f;
			p.LeafScale *= p.Scale / usual;
		}
		times(p.LeafScale, spreading ? 0.96f : 0.88f, spreading ? 1.04f : 1.12f);
		times(p.PruneWidth, 0.95f, 1.2f);   // how wide the crown's envelope is; narrower cuts twigs bare
		p.AttractionUp += std::min(std::abs(p.AttractionUp) * 0.2f + 0.1f, 0.25f) * random.Signed();
		p.Level[0].Curve += 14.0f * random.Signed(); // lean
		p.Level[0].CurveV += 12.0f * random.Next();
		for (int32_t level = 1; level < 3; level++)
		{
			TreeLevel& branches = p.Level[level];
			times(branches.Branches, spreading ? 0.82f : 0.65f, spreading ? 1.17f : 1.3f);
			times(branches.Length, spreading ? 0.88f : 0.78f, spreading ? 1.14f : 1.22f);
			branches.DownAngle += 9.0f * random.Signed();
			branches.Curve += 10.0f * random.Signed();
		}
		return p;
	}

	TreeMesh GenerateTree(const TreeParameters& parameters, uint32_t seed, const TreeBuildSettings& settings)
	{
		TreeMesh mesh;
		TreeBuildSettings clamped = settings;
		clamped.Quality = glm::clamp(clamped.Quality, 0.01f, 4.0f);
		// A few giant sprigs break up the outline of a spreading crown. Retain more, smaller
		// ones in the distance, with the same total area and the whole silhouette of each sprig.
		if (parameters.FlatSprays == 2 && clamped.Quality < 0.5f)
			clamped.Quality = std::sqrt(clamped.Quality * 0.5f);
		// Coverage compensation (Cook et al. 2007): capping card growth shrinks each card's area by
		// (capped/uncapped growth)^2; thinning drops a share of interior leaves. Raise the count by the
		// reciprocal so total projected leaf area matches the uncapped tree. Computed from the effective
		// quality, so per-species remaps (above) cannot overshoot. LeafCountScale stays as a tuning knob.
		if (clamped.MaxCardGrowth > 0.0f && clamped.Quality < 1.0f)
		{
			const float uncapped = 1.0f / std::sqrt(clamped.Quality);
			const float capped = std::min(uncapped, clamped.MaxCardGrowth);
			const float areaRatio = (capped / uncapped) * (capped / uncapped);
			if (areaRatio > 0.0f)
				clamped.LeafCountScale *= 1.0f / areaRatio;
		}
		if (clamped.ThinInterior > 0.0f)
		{
			// Mean keep over a uniform crown volume, depth^1.5 profile: 1 - Thin/9 (see Leaf()).
			const float meanKeep = 1.0f - clamped.ThinInterior / 9.0f;
			if (meanKeep > 0.0f)
				clamped.LeafCountScale *= 1.0f / meanKeep;
		}
		Grower grower{ parameters, clamped, mesh };
		grower.Seed = Hash(seed, 0x5EEDu);

		Random random{ Hash(seed, 0x7EE5u) };
		grower.Scale = std::max(parameters.Scale + parameters.ScaleV * random.Signed(), 0.1f);
		Stem trunk;
		trunk.Seed = Hash(seed, 1u);
		const TreeLevel& level = parameters.Level[0];
		trunk.Length = std::max((level.Length + level.LengthV * random.Signed()) * grower.Scale, 0.1f);
		trunk.Radius = trunk.Length * parameters.Ratio * (parameters.Scale0 + parameters.Scale0V * random.Signed());
		grower.CrownCentre = { 0.0f, 0.0f, grower.Scale * (parameters.BaseSize + (1.0f - parameters.BaseSize) * 0.4f) };
		grower.Grow(trunk);

		// Cook et al. needs the crown's bounds before it can tell interior from shell. Grow once to
		// measure, then (only at levels that thin) grow again with the same seed: identical stems,
		// interior leaves dropped. Near levels (ThinInterior = 0) pay nothing.
		if (clamped.ThinInterior > 0.0f && !mesh.Leaves.Vertices.empty())
		{
			glm::vec3 lo(FLT_MAX), hi(-FLT_MAX);
			for (const TreeVertex& v : mesh.Leaves.Vertices)
			{
				lo = glm::min(lo, v.Position);
				hi = glm::max(hi, v.Position);
			}
			// Leaves are stored Y-up; map back to tree space (x, -z, y) for the depth test in Leaf().
			grower.CrownMin = { lo.x, -hi.z, lo.y };
			grower.CrownMax = { hi.x, -lo.z, hi.y };
			grower.CrownHalf = (grower.CrownMax - grower.CrownMin) * 0.5f;
			grower.CrownRadius = glm::max(glm::length(grower.CrownMax - grower.CrownMin) * 0.5f, 0.001f);
			grower.Thinning = true;

			TreeMesh thinned;
			Grower second{ parameters, clamped, thinned };
			second.Seed = grower.Seed;
			second.Scale = grower.Scale;
			second.CrownCentre = grower.CrownCentre;
			second.CrownMin = grower.CrownMin;
			second.CrownMax = grower.CrownMax;
			second.CrownHalf = grower.CrownHalf;
			second.CrownRadius = grower.CrownRadius;
			second.Thinning = true;
			second.Grow(trunk);
			mesh = std::move(thinned);
			grower.Top = second.Top;
		}

		// A far level's large cards would make the tree grow as the camera leaves: none reaches above the
		// stems by more than a near leaf does. Move a whole card, or a whole hanging strand, down:
		// clamping each corner flattens it, and dropping one piece of a strand tears it.
		if (clamped.Quality < 0.5f)
		{
			const float top = grower.Top + parameters.LeafScale * 2.0f;
			const int32_t strandPieces = parameters.HangingStrands
				? (clamped.Quality > 0.6f ? 5 : clamped.Quality > 0.2f ? 3 : 1)
				: 1;
			const size_t group = static_cast<size_t>(strandPieces) * 4;
			const size_t cardVertices = mesh.Leaves.Vertices.size() - mesh.Leaves.Vertices.size() % group;
			for (size_t i = 0; i < cardVertices; i += group)
			{
				float highest = mesh.Leaves.Vertices[i].Position.y;
				for (size_t k = 1; k < group; k++)
					highest = std::max(highest, mesh.Leaves.Vertices[i + k].Position.y);
				if (highest > top)
				{
					const float drop = highest - top;
					for (size_t k = 0; k < group; k++)
						mesh.Leaves.Vertices[i + k].Position.y -= drop;
				}
			}
			for (size_t i = cardVertices; i < mesh.Leaves.Vertices.size(); i++)
			{
				mesh.Leaves.Vertices[i].Position.y = std::min(mesh.Leaves.Vertices[i].Position.y, top);
			}
		}

		if (!parameters.Fallen)
			grower.Roots(trunk);

		// Bake the distance from the crown shell into the vertex colour, once per level.
		if (!mesh.Leaves.Vertices.empty())
		{
			glm::vec3 lo(FLT_MAX), hi(-FLT_MAX);
			for (const TreeVertex& v : mesh.Leaves.Vertices)
			{
				lo = glm::min(lo, v.Position);
				hi = glm::max(hi, v.Position);
			}
			const glm::vec3 centre = (lo + hi) * 0.5f;
			const glm::vec3 extent = glm::max((hi - lo) * 0.5f, glm::vec3(0.001f));
			for (TreeVertex& v : mesh.Leaves.Vertices)
				v.Light = 0.48f + 0.52f * glm::smoothstep(0.15f, 0.95f, glm::length((v.Position - centre) / extent));
		}

		if (parameters.Fallen)
		{
			// Up becomes +x, and the trunk rests on the ground, sunk a little.
			auto lay = [](const glm::vec3& v) { return glm::vec3(v.y, -v.x, v.z); };
			for (TreeVertex& vertex : mesh.Bark.Vertices)
			{
				vertex.Position = lay(vertex.Position) + glm::vec3(0.0f, trunk.Radius * 1.1f, 0.0f);
				vertex.Normal = lay(vertex.Normal);
				vertex.Tangent = lay(vertex.Tangent);
			}
		}

		for (const TreeGeometry* geometry : { &mesh.Bark, &mesh.Leaves })
		{
			for (const TreeVertex& vertex : geometry->Vertices)
				mesh.Height = std::max(mesh.Height, vertex.Position.y);
		}
		return mesh;
	}

}
