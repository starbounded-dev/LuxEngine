// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev
//
// Headless checks for A1: import a rigged glTF into a Skeleton and an Animation, round-trip both
// through their .lskel / .lanim blobs, and refuse malformed blobs. No GPU, editor or project.

#include "lpch.h"
#include <spdlog/sinks/stdout_color_sinks.h>

#include "Lux/Animation/AnimationEvents.h"
#include "Lux/Animation/AnimationGraph.h"
#include "Lux/Animation/Animator.h"
#include "Lux/Animation/AnimationPose.h"
#include "Lux/Animation/SkinPalette.h"
#include "Lux/Asset/SkeletalImporter.h"
#include "Lux/Serialization/FileStream.h"

#include <glm/gtc/matrix_transform.hpp>

#include <assimp/Importer.hpp>
#include <assimp/scene.h>

#include <cmath>
#include <limits>
#include <cstdlib>
#include <filesystem>
#include <iostream>

namespace Lux
{
	std::shared_ptr<spdlog::logger> Log::s_CoreLogger = spdlog::stdout_color_mt("skeletal-test");
	std::shared_ptr<spdlog::logger> Log::s_ClientLogger = Log::s_CoreLogger;
	std::shared_ptr<spdlog::logger> Log::s_EditorConsoleLogger = Log::s_CoreLogger;
}
using namespace Lux;

namespace
{
	int g_Failures = 0;

#define CHECK(cond) do { if (!(cond)) { std::cerr << "FAIL line " << __LINE__ << ": " #cond "\n"; g_Failures++; } } while (0)

	bool Near(float a, float b, float eps = 1e-5f) { return std::abs(a - b) <= eps; }

	template<typename T>
	std::filesystem::path Save(const Ref<T>& asset, const std::filesystem::path& path)
	{
		{
			FileStreamWriter writer(path);
			asset->Serialize(&writer);
			CHECK(writer.IsStreamGood());
		}
		return path;
	}

	template<typename T>
	bool Load(Ref<T>& out, const std::filesystem::path& path)
	{
		FileStreamReader reader(path);
		out = Ref<T>::Create();
		return reader.IsStreamGood() && out->Deserialize(&reader);
	}

	void SameSkeleton(const Skeleton& a, const Skeleton& b)
	{
		CHECK(a.GetNumBones() == b.GetNumBones());
		for (uint32_t i = 0; i < a.GetNumBones() && i < b.GetNumBones(); i++)
		{
			CHECK(a.GetBoneName(i) == b.GetBoneName(i));
			CHECK(a.GetParentBoneIndex(i) == b.GetParentBoneIndex(i));
			CHECK(a.GetBoneTranslations()[i] == b.GetBoneTranslations()[i]);
			CHECK(a.GetBoneRotations()[i] == b.GetBoneRotations()[i]);
			CHECK(a.GetBoneScales()[i] == b.GetBoneScales()[i]);
			CHECK(a.GetModelSpaceRestPose()[i] == b.GetModelSpaceRestPose()[i]);
		}
	}

	void SameClip(const Animation& a, const Animation& b)
	{
		CHECK(a.GetName() == b.GetName());
		CHECK(a.GetDuration() == b.GetDuration());
		CHECK(a.GetSkeletonHandle() == b.GetSkeletonHandle());
		CHECK(a.GetNumKeys() == b.GetNumKeys());
		CHECK(a.GetTracks().size() == b.GetTracks().size());
		for (size_t t = 0; t < a.GetTracks().size() && t < b.GetTracks().size(); t++)
		{
			const BoneTrack& x = a.GetTracks()[t];
			const BoneTrack& y = b.GetTracks()[t];
			CHECK(x.BoneIndex == y.BoneIndex);
			CHECK(x.Translations.size() == y.Translations.size() && x.Rotations.size() == y.Rotations.size() && x.Scales.size() == y.Scales.size());
			for (size_t k = 0; k < x.Rotations.size() && k < y.Rotations.size(); k++)
				CHECK(x.Rotations[k].Time == y.Rotations[k].Time && x.Rotations[k].Value == y.Rotations[k].Value);
			for (size_t k = 0; k < x.Translations.size() && k < y.Translations.size(); k++)
				CHECK(x.Translations[k].Time == y.Translations[k].Time && x.Translations[k].Value == y.Translations[k].Value);
			for (size_t k = 0; k < x.Scales.size() && k < y.Scales.size(); k++)
				CHECK(x.Scales[k].Time == y.Scales[k].Time && x.Scales[k].Value == y.Scales[k].Value);
		}
	}
}

// The rest-pose skinned bounds of a model: every vertex through its bone palette, as the renderer's skinning
// pass computes it. Also the number of mesh bones, to compare formats.
static bool SkinnedRestBounds(const std::filesystem::path& path, glm::vec3& low, glm::vec3& high, size_t& meshBones, float& paletteSpread)
{
	Ref<Skeleton> skeleton;
	std::vector<Ref<Animation>> clips;
	if (!ImportSkeletonAndAnimations(path, skeleton, clips) || !skeleton)
		return false;
	Assimp::Importer importer;
	const aiScene* scene = importer.ReadFile(path.string(), k_MeshImportFlags);
	if (!scene)
		return false;
	std::vector<uint32_t> bases;
	uint32_t total = 0;
	for (uint32_t m = 0; m < scene->mNumMeshes; m++)
	{
		bases.push_back(total);
		total += scene->mMeshes[m]->mNumVertices;
	}
	std::vector<BoneInfluence> influences;
	std::vector<BoneInfo> bones;
	if (!ExtractSkinWeights(*scene, bases, total, influences, bones) || influences.empty())
		return false;
	const std::vector<glm::mat4> palette = BuildSkinPalette(*skeleton, BuildModelPose(*skeleton), bones);
	paletteSpread = 0.0f;
	for (const glm::mat4& matrix : palette)
		for (int c = 0; c < 4; c++)
			for (int r = 0; r < 4; r++)
				paletteSpread = std::max(paletteSpread, std::abs(matrix[c][r] - palette.front()[c][r]));
	meshBones = bones.size();
	low = glm::vec3(1e30f);
	high = glm::vec3(-1e30f);
	for (uint32_t m = 0; m < scene->mNumMeshes; m++)
	{
		for (uint32_t v = 0; v < scene->mMeshes[m]->mNumVertices; v++)
		{
			const aiVector3D& p = scene->mMeshes[m]->mVertices[v];
			const BoneInfluence& influence = influences[bases[m] + v];
			glm::mat4 skin(0.0f);
			for (int slot = 0; slot < 4; slot++)
				skin += palette[influence.BoneInfoIndices[slot]] * influence.Weights[slot];
			const glm::vec3 world = glm::vec3(skin * glm::vec4(p.x, p.y, p.z, 1.0f));
			low = glm::min(low, world);
			high = glm::max(high, world);
		}
	}
	return true;
}

// A2: sampling, blending, wrapping and root motion on a hand-made two-bone rig and clip.
static void CheckPlayback()
{
	// Root at the origin, child one unit up it (parent-relative).
	Ref<Skeleton> skeleton = Ref<Skeleton>::Create();
	skeleton->AddBone("Root", Skeleton::NullIndex, glm::vec3(0.0f), glm::quat(1, 0, 0, 0), glm::vec3(1.0f));
	skeleton->AddBone("Child", 0, glm::vec3(0.0f, 1.0f, 0.0f), glm::quat(1, 0, 0, 0), glm::vec3(1.0f));
	skeleton->CalculateDerivedData();

	Ref<Animation> clip = Ref<Animation>::Create();
	clip->SetDuration(2.0f);
	BoneTrack root;
	root.BoneIndex = 0;
	root.Translations = { { 0.0f, glm::vec3(0.0f) }, { 2.0f, glm::vec3(4.0f, 1.0f, 2.0f) } };
	BoneTrack child;
	child.BoneIndex = 1;
	child.Rotations = { { 0.0f, glm::quat(1, 0, 0, 0) }, { 2.0f, glm::angleAxis(glm::radians(90.0f), glm::vec3(0, 0, 1)) } };
	clip->GetTracksMutable() = { root, child };

	// Wrapping and clamping.
	CHECK(Near(WrapAnimationTime(2.5f, 2.0f, true), 0.5f));
	CHECK(Near(WrapAnimationTime(-0.5f, 2.0f, true), 1.5f));
	CHECK(Near(WrapAnimationTime(2.5f, 2.0f, false), 2.0f));
	CHECK(Near(WrapAnimationTime(-1.0f, 2.0f, false), 0.0f));
	CHECK(Near(WrapAnimationTime(1.0f, 0.0f, true), 0.0f));

	// Sampling: halfway the root has moved half way and the child is turned 45 degrees.
	LocalPose pose = MakeRestPose(*skeleton);
	SampleAnimation(*clip, 1.0f, pose);
	CHECK(Near(pose.Translations[0].x, 2.0f) && Near(pose.Translations[0].y, 0.5f) && Near(pose.Translations[0].z, 1.0f));
	CHECK(Near(glm::degrees(glm::angle(pose.Rotations[1])), 45.0f, 1e-2f));
	CHECK(Near(pose.Translations[1].y, 1.0f)); // no translation track: the rest value stays

	// Blending: weight 0 is a, weight 1 is b, the middle is half way.
	LocalPose a = MakeRestPose(*skeleton), b = a, mix;
	SampleAnimation(*clip, 2.0f, b);
	BlendPoses(a, b, 0.0f, mix);
	CHECK(Near(mix.Translations[0].x, 0.0f) && Near(glm::angle(mix.Rotations[1]), 0.0f, 1e-3f));
	BlendPoses(a, b, 1.0f, mix);
	CHECK(Near(mix.Translations[0].x, 4.0f) && Near(glm::degrees(glm::angle(mix.Rotations[1])), 90.0f, 1e-2f));
	BlendPoses(a, b, 0.5f, mix);
	CHECK(Near(mix.Translations[0].x, 2.0f) && Near(glm::degrees(glm::angle(mix.Rotations[1])), 45.0f, 1e-2f));
	BlendPoses(a, b, 7.0f, mix); // clamped
	CHECK(Near(mix.Translations[0].x, 4.0f));

	// Model pose: the child sits one unit above the root, so with the root at (2, 0.5, 1) it is at (2, 1.5, 1) before it turns.
	LocalPose halfway = MakeRestPose(*skeleton);
	SampleAnimation(*clip, 1.0f, halfway);
	halfway.Rotations[1] = glm::quat(1, 0, 0, 0);
	const std::vector<glm::mat4> model = BuildModelPose(*skeleton, halfway);
	CHECK(Near(model[1][3][0], 2.0f) && Near(model[1][3][1], 1.5f) && Near(model[1][3][2], 1.0f));

	// Root motion: the horizontal travel at t = 1 is (2, 0, 1) (height is not root motion); taking it out leaves the root at its
	// start horizontally and the child follows.
	const glm::vec3 travel = RootMotionOffset(*skeleton, *clip, 0, 1.0f);
	CHECK(Near(travel.x, 2.0f) && Near(travel.y, 0.0f) && Near(travel.z, 1.0f));
	RemoveRootMotion(*skeleton, 0, travel, halfway);
	const std::vector<glm::mat4> stripped = BuildModelPose(*skeleton, halfway);
	CHECK(Near(stripped[0][3][0], 0.0f) && Near(stripped[0][3][1], 0.5f) && Near(stripped[0][3][2], 0.0f));
	CHECK(Near(stripped[1][3][0], 0.0f) && Near(stripped[1][3][1], 1.5f) && Near(stripped[1][3][2], 0.0f));
	CHECK(RootMotionOffset(*skeleton, *clip, 7, 1.0f) == glm::vec3(0.0f)); // no such bone
}

// A2: the compressed .lanim is much smaller than the raw one and samples to within the tolerances; raw files still
// load and round-trip exactly.
static void CheckCompression(const std::filesystem::path& folder, const std::filesystem::path& out)
{
	Ref<Skeleton> skeleton;
	std::vector<Ref<Animation>> clips;
	CHECK(ImportSkeletonAndAnimations(folder / "LuxBiped.fbx", skeleton, clips));
	CHECK(skeleton && clips.size() == 3);
	if (!skeleton)
		return;
	for (const Ref<Animation>& clip : clips)
	{
		const std::filesystem::path rawPath = out / "raw.lanim", packedPath = out / "packed.lanim";
		{
			FileStreamWriter writer(rawPath);
			clip->SerializeRaw(&writer);
		}
		Save(clip, packedPath);
		const uint64_t rawSize = std::filesystem::file_size(rawPath), packedSize = std::filesystem::file_size(packedPath);
		std::cout << "clip '" << clip->GetName() << "': " << rawSize << " bytes raw, " << packedSize << " compressed" << std::endl;
		CHECK(packedSize * 3 < rawSize); // at least 3x smaller

		Ref<Animation> raw, packed;
		CHECK(Load(raw, rawPath));
		CHECK(Load(packed, packedPath));
		if (!raw || !packed)
			continue;
		SameClip(*clip, *raw); // version 1 stays exact
		CHECK(packed->GetNumKeys() < clip->GetNumKeys());
		CHECK(packed->GetTracks().size() == clip->GetTracks().size() && packed->GetDuration() == clip->GetDuration());

		// Sampled over the clip, the compressed pose stays within the tolerances of the original.
		float worstAngle = 0.0f, worstMove = 0.0f;
		for (int step = 0; step <= 200; step++)
		{
			const float time = clip->GetDuration() * static_cast<float>(step) / 200.0f;
			LocalPose a = MakeRestPose(*skeleton), b = a;
			SampleAnimation(*clip, time, a);
			SampleAnimation(*packed, time, b);
			for (uint32_t bone = 0; bone < skeleton->GetNumBones(); bone++)
			{
				worstAngle = std::max(worstAngle, 2.0f * std::acos(std::min(1.0f, std::abs(glm::dot(a.Rotations[bone], b.Rotations[bone])))));
				worstMove = std::max(worstMove, glm::length(a.Translations[bone] - b.Translations[bone]));
			}
		}
		std::cout << "  keys " << clip->GetNumKeys() << " -> " << packed->GetNumKeys() << ", worst rotation error " << glm::degrees(worstAngle) << " deg, worst move " << worstMove << std::endl;
		CHECK(worstAngle < 0.004f); // 0.23 degrees
		CHECK(worstMove < 0.002f);
	}

	// One key, constant channels and an empty clip survive the compressed format.
	Ref<Animation> odd = Ref<Animation>::Create();
	odd->SetDuration(1.0f);
	BoneTrack track;
	track.BoneIndex = 3;
	track.Translations = { { 0.25f, glm::vec3(1, 2, 3) } };
	track.Rotations = { { 0.0f, glm::angleAxis(1.0f, glm::vec3(0, 1, 0)) }, { 1.0f, glm::angleAxis(1.0f, glm::vec3(0, 1, 0)) } };
	odd->GetTracksMutable() = { track };
	Ref<Animation> oddBack;
	CHECK(Load(oddBack, Save(odd, out / "odd.lanim")));
	if (oddBack)
	{
		CHECK(oddBack->GetTracks().size() == 1 && oddBack->GetTracks()[0].BoneIndex == 3);
		CHECK(oddBack->GetTracks()[0].Translations.size() == 1 && oddBack->GetTracks()[0].Translations[0].Value == glm::vec3(1, 2, 3) && oddBack->GetTracks()[0].Translations[0].Time == 0.25f);
		CHECK(oddBack->GetTracks()[0].Rotations.size() == 2 && oddBack->GetTracks()[0].Scales.empty());
		CHECK(std::abs(glm::dot(oddBack->GetTracks()[0].Rotations[1].Value, track.Rotations[1].Value)) > 0.99999f);
	}
	Ref<Animation> empty = Ref<Animation>::Create(), emptyBack;
	CHECK(Load(emptyBack, Save(empty, out / "empty.lanim")) && emptyBack->GetTracks().empty());
}

static AnimationMotion One(const Ref<Animation>& clip) { return { { clip, 1.0f } }; }

// Playback faults the first version had, then blend spaces and layers.
static void CheckBlending()
{
	Ref<Skeleton> skeleton = Ref<Skeleton>::Create();
	skeleton->AddBone("Root", Skeleton::NullIndex, glm::vec3(0.0f), glm::quat(1, 0, 0, 0), glm::vec3(1.0f));
	skeleton->AddBone("Arm", 0, glm::vec3(0.0f, 1.0f, 0.0f), glm::quat(1, 0, 0, 0), glm::vec3(1.0f));
	skeleton->CalculateDerivedData();
	const auto make = [](float duration, float a, float b, float armA = 0.0f, float armB = 0.0f)
	{
		Ref<Animation> clip = Ref<Animation>::Create();
		clip->SetDuration(duration);
		BoneTrack root;
		root.Translations = { { 0.0f, glm::vec3(a, 0, 0) }, { duration, glm::vec3(b, 0, 0) } };
		BoneTrack arm;
		arm.BoneIndex = 1;
		arm.Translations = { { 0.0f, glm::vec3(armA, 1, 0) }, { duration, glm::vec3(armB, 1, 0) } };
		clip->GetTracksMutable() = { root, arm };
		return clip;
	};
	Ref<Animation> jump = make(1.0f, 0.0f, 10.0f), idle = make(1.0f, 0.0f, 0.0f), still = make(1.0f, 10.0f, 10.0f);
	AnimatorSettings settings;
	const auto x = [](const AnimatorState& s) { return s.ModelPose[0][3][0]; };
	{ // a finished one-shot fading out must not wrap back to its first frame
		AnimatorState s; ResetAnimator(s, 1.0f, true);
		AnimatorSettings once; once.Loop = false;
		AdvanceAnimator(s, once, *skeleton, One(jump), 0.0f);
		StartCrossFade(s, 1.0f);
		AdvanceAnimator(s, settings, *skeleton, One(idle), 0.01f);
		CHECK(x(s) > 9.0f);
	}
	{ // interrupting a fade must not snap
		AnimatorState s; ResetAnimator(s, 0.0f, true);
		AdvanceAnimator(s, settings, *skeleton, One(still), 0.0f);
		StartCrossFade(s, 1.0f);
		AdvanceAnimator(s, settings, *skeleton, One(idle), 0.5f);
		const float before = x(s);
		StartCrossFade(s, 1.0f);
		AdvanceAnimator(s, settings, *skeleton, One(idle), 0.001f);
		CHECK(std::abs(x(s) - before) < 0.1f);
	}
	{ // root motion during a fade between two standing clips must not move the entity
		AnimatorState s; ResetAnimator(s, 0.0f, true);
		AnimatorSettings root; root.RootBone = 0;
		AdvanceAnimator(s, root, *skeleton, One(still), 0.01f);
		StartCrossFade(s, 1.0f);
		float moved = 0.0f;
		for (int i = 0; i < 20; i++)
			moved += AdvanceAnimator(s, root, *skeleton, One(idle), 0.05f).x;
		CHECK(std::abs(moved) < 0.01f);
	}
	{ // an exit time near the end of a loop must not be stepped over
		AnimationGraph graph;
		graph.States = { { "A", 1, 1.0f, true }, { "B", 2, 1.0f, true } };
		graph.Transitions.push_back({ 0, 1, 0.1f, 1.0f, {} });
		CHECK(graph.Validate());
		AnimationGraphRuntime runtime; ResetGraph(graph, runtime);
		CHECK(!UpdateGraph(graph, runtime, 0.9f).Transitioned);
		CHECK(UpdateGraph(graph, runtime, 0.1f, true).Transitioned);
	}
	{ // a blend space picks the points around the value and stays in phase
		AnimationGraph graph;
		graph.Parameters = { { "Speed", AnimationParameterType::Float, 0.5f } };
		AnimationGraphState move{ "Move" };
		move.BlendParameter = "Speed";
		move.Blend = { { 3, 2.0f }, { 1, 0.0f }, { 2, 1.0f } };
		graph.States = { move };
		CHECK(graph.Validate());
		std::vector<float> values = { 0.5f };
		auto clips = GetStateClips(graph.States[0], values);
		CHECK(clips.size() == 2 && clips[0].first == 1 && clips[1].first == 2 && Near(clips[0].second, 0.5f));
		values[0] = 9.0f;
		clips = GetStateClips(graph.States[0], values);
		CHECK(clips.size() == 1 && clips[0].first == 3 && clips[0].second == 1.0f);
		CHECK(GetGraphClips(graph).size() == 3);
		graph.Parameters[0].Type = AnimationParameterType::Bool;
		CHECK(!graph.Validate());

		Ref<Animation> walk = make(1.0f, 0.0f, 1.0f), run = make(0.5f, 0.0f, 2.0f);
		AnimatorState s; ResetAnimator(s, 0.0f, true);
		AnimatorSettings root; root.RootBone = 0;
		const AnimationMotion mix = { { walk, 0.5f }, { run, 0.5f } };
		CHECK(Near(GetMotionDuration(mix), 0.75f));
		float moved = 0.0f;
		for (int i = 0; i < 30; i++)
			moved += AdvanceAnimator(s, root, *skeleton, mix, 0.05f).x;
		CHECK(Near(moved, 3.0f, 1e-3f)); // two loops of the mean travel, 1.5
		CHECK(Near(x(s), 0.0f)); // the root motion is out of the pose
	}
	{ // jumping from one end of a blend space to the other keeps the phase: no loop, no teleport
		Ref<Animation> walk = make(1.0f, 0.0f, 1.0f), run = make(0.5f, 0.0f, 2.0f);
		AnimatorState s; ResetAnimator(s, 0.8f, true);
		AnimatorSettings root; root.RootBone = 0;
		AdvanceAnimator(s, root, *skeleton, One(walk), 0.0f);
		const float moved = AdvanceAnimator(s, root, *skeleton, One(run), 0.01f).x;
		CHECK(!s.Wrapped && moved > 0.0f && moved < 0.1f);
	}
	{ // a fade that interrupts another keeps the root moving
		Ref<Animation> walk = make(1.0f, 0.0f, 1.0f);
		AnimatorState s; ResetAnimator(s, 0.0f, true);
		AnimatorSettings root; root.RootBone = 0;
		AdvanceAnimator(s, root, *skeleton, One(walk), 0.01f);
		StartCrossFade(s, 1.0f);
		AdvanceAnimator(s, root, *skeleton, One(walk), 0.1f);
		StartCrossFade(s, 1.0f);
		CHECK(Near(AdvanceAnimator(s, root, *skeleton, One(walk), 0.01f).x, 0.01f, 2e-3f));
	}
	{ // a mask naming only bones the rig does not have moves nothing
		const std::vector<float> mask = MakeBoneMask(*skeleton, { "Nope" });
		CHECK(mask.size() == 2 && mask[0] == 0.0f && mask[1] == 0.0f);
		CHECK(MakeBoneMask(*skeleton, {}).empty());
	}
	{ // a masked layer replaces only its bones; an additive one adds its change from its first frame
		Ref<Animation> wave = make(1.0f, 7.0f, 7.0f, 1.0f, 3.0f);
		AnimatorState s; ResetAnimator(s, 0.5f, false);
		AnimatorLayerInput layer;
		layer.Motion = One(wave);
		layer.Mask = MakeBoneMask(*skeleton, { "Arm" });
		CHECK(layer.Mask.size() == 2 && layer.Mask[0] == 0.0f && layer.Mask[1] == 1.0f);
		AdvanceAnimator(s, settings, *skeleton, One(idle), 0.0f, { layer });
		s.Layers[0].Time = 0.5f;
		AdvanceAnimator(s, settings, *skeleton, One(idle), 0.0f, { layer });
		CHECK(Near(x(s), 0.0f) && Near(s.ModelPose[1][3][0], 2.0f));
		layer.Weight = 0.5f;
		AdvanceAnimator(s, settings, *skeleton, One(idle), 0.0f, { layer });
		CHECK(Near(s.ModelPose[1][3][0], 1.0f));
		layer.Weight = 1.0f;
		layer.Additive = true;
		AdvanceAnimator(s, settings, *skeleton, One(idle), 0.0f, { layer });
		CHECK(Near(s.ModelPose[1][3][0], 1.0f)); // 2 at half way, 1 at the first frame
		layer.Motion.clear(); // an empty state contributes nothing
		AdvanceAnimator(s, settings, *skeleton, One(idle), 0.0f, { layer });
		CHECK(Near(s.ModelPose[1][3][0], 0.0f));
	}
	{ // layers have their own state and share the parameters; a trigger reaches all of them before it clears
		AnimationGraph graph;
		graph.Parameters = { { "Hit", AnimationParameterType::Trigger, 0.0f } };
		graph.States = { { "A", 1 }, { "B", 2 } };
		graph.Transitions.push_back({ 0, 1, 0.1f, -1.0f, { { "Hit", AnimationConditionOp::Triggered } } });
		AnimationGraphLayer upper;
		upper.Name = "Upper";
		upper.States = { { "None" }, { "Flinch", 3, 1.0f, false } };
		upper.Transitions = graph.Transitions;
		graph.Layers = { upper };
		CHECK(graph.Validate());
		AnimationGraphRuntime runtime; ResetGraph(graph, runtime);
		CHECK(SetGraphTrigger(graph, runtime, "Hit"));
		std::vector<AnimationGraphStep> steps;
		UpdateGraph(graph, runtime, { {}, {} }, steps);
		CHECK(runtime.CurrentState == 1 && runtime.LayerStates[0] == 1 && runtime.Values[0] == 0.0f);
		CHECK(steps.size() == 2 && steps[1].Transitioned);
	}
}

// A3: the state machine's logic (parameters, conditions, exit time, Any, triggers). Built in code; the YAML form is
// tested by RunAnimationGraphSelfTests in the golden capture.
static void CheckGraph()
{
	AnimationGraph graph;
	graph.Parameters = { { "Speed", AnimationParameterType::Float, 0.0f }, { "Grounded", AnimationParameterType::Bool, 1.0f }, { "Jump", AnimationParameterType::Trigger, 0.0f } };
	graph.States = { { "Idle", 1, 1.0f, true }, { "Walk", 2, 1.0f, true }, { "Jump", 3, 1.0f, false } };
	graph.Transitions.push_back({ 0, 1, 0.25f, -1.0f, { { "Speed", AnimationConditionOp::Greater, 0.1f, 0 } } });
	graph.Transitions.push_back({ 1, 0, 0.25f, -1.0f, { { "Speed", AnimationConditionOp::Less, 0.1f, 0 } } });
	graph.Transitions.push_back({ AnimationGraphTransition::AnyState, 2, 0.1f, -1.0f, { { "Jump", AnimationConditionOp::Triggered, 0.0f, 0 }, { "Grounded", AnimationConditionOp::True, 0.0f, 0 } } });
	graph.Transitions.push_back({ 2, 0, 0.3f, 0.9f, {} }); // out of Jump once 90% of it has played
	std::string error;
	CHECK(graph.Validate(&error));
	CHECK(graph.Transitions[0].Conditions[0].ParameterIndex == 0 && graph.Transitions[2].Conditions[1].ParameterIndex == 1);

	AnimationGraphRuntime runtime;
	ResetGraph(graph, runtime);
	CHECK(runtime.CurrentState == 0 && runtime.Values.size() == 3 && runtime.Values[1] == 1.0f);
	CHECK(!UpdateGraph(graph, runtime, 0.0f).Transitioned); // Speed 0: stays idle

	CHECK(SetGraphFloat(graph, runtime, "Speed", 1.0f));
	AnimationGraphStep step = UpdateGraph(graph, runtime, 0.0f);
	CHECK(step.Transitioned && step.State == 1 && runtime.CurrentState == 1 && Near(step.FadeSeconds, 0.25f));
	CHECK(!UpdateGraph(graph, runtime, 0.5f).Transitioned); // walking, speed still above the threshold

	// A trigger is consumed by the transition that tests it, and only fires when its other conditions hold.
	CHECK(SetGraphBool(graph, runtime, "Grounded", false));
	CHECK(SetGraphTrigger(graph, runtime, "Jump"));
	CHECK(!UpdateGraph(graph, runtime, 0.5f).Transitioned && runtime.Values[2] == 1.0f); // airborne: the trigger waits
	CHECK(SetGraphBool(graph, runtime, "Grounded", true));
	step = UpdateGraph(graph, runtime, 0.5f);
	CHECK(step.Transitioned && step.State == 2 && runtime.Values[2] == 0.0f && Near(step.FadeSeconds, 0.1f));

	// Exit time: Jump waits until 90% of the clip has played, then the next one fires (one per update).
	CHECK(!UpdateGraph(graph, runtime, 0.5f).Transitioned);
	step = UpdateGraph(graph, runtime, 0.95f);
	CHECK(step.Transitioned && step.State == 0);
	step = UpdateGraph(graph, runtime, 0.0f);
	CHECK(step.Transitioned && step.State == 1); // idle -> walk, Speed is still 1

	// The setters refuse unknown names, wrong types and non-finite values.
	CHECK(!SetGraphFloat(graph, runtime, "Nope", 1.0f) && !SetGraphFloat(graph, runtime, "Grounded", 1.0f) && !SetGraphBool(graph, runtime, "Speed", true));
	CHECK(!SetGraphTrigger(graph, runtime, "Speed") && !SetGraphFloat(graph, runtime, "Speed", std::numeric_limits<float>::infinity()));
	float value = -1.0f;
	CHECK(GetGraphFloat(graph, runtime, "Speed", value) && value == 1.0f && !GetGraphFloat(graph, runtime, "Nope", value));

	// A graph that does not hold together is refused.
	AnimationGraph bad = graph;
	bad.Transitions.push_back({ 0, 9, 0.1f, -1.0f, {} });
	CHECK(!bad.Validate(&error));
	bad = graph;
	bad.Transitions[0].Conditions[0].Parameter = "Nope";
	CHECK(!bad.Validate(&error));
	bad = graph;
	bad.States[1].Name = "Idle";
	CHECK(!bad.Validate(&error));
	bad = graph;
	bad.Transitions[2].Conditions[1].Op = AnimationConditionOp::Triggered; // Triggered on a Bool
	CHECK(!bad.Validate(&error));
	AnimationGraph empty;
	CHECK(!empty.Validate(&error));
}

// A4: events baked from the sidecar, carried by the v3 file, and fired in play order across loops and directions.
static void CheckEvents(const std::filesystem::path& folder, const std::filesystem::path& out)
{
	Ref<Skeleton> skeleton;
	std::vector<Ref<Animation>> clips;
	CHECK(ImportSkeletonAndAnimations(folder / "LuxBiped.fbx", skeleton, clips)); // reads LuxBiped.events.yaml beside it
	Ref<Animation> walk, idle;
	for (const Ref<Animation>& clip : clips)
	{
		if (clip->GetName() == "LuxBiped|Walk") walk = clip;
		if (clip->GetName() == "LuxBiped|Idle") idle = clip;
	}
	CHECK(walk && idle && skeleton);
	if (!walk || !idle || !skeleton)
		return;
	CHECK(idle->GetEvents().empty()); // the sidecar names Walk and WalkForward only
	CHECK(walk->GetEvents().size() == 2 && walk->GetEvents()[0].Name == "Footstep" && walk->GetEvents()[0].Argument == "left" && Near(walk->GetEvents()[1].Time, 0.75f));

	// The v3 file carries the events; a raw (v1) file does not.
	Ref<Animation> back;
	CHECK(Load(back, Save(walk, out / "events.lanim")));
	if (back)
	{
		CHECK(back->GetEvents().size() == 2 && back->GetEvents()[1].Argument == "right" && Near(back->GetEvents()[0].Time, 0.25f));
	}
	{
		FileStreamWriter writer(out / "events_raw.lanim");
		walk->SerializeRaw(&writer);
	}
	Ref<Animation> raw;
	CHECK(Load(raw, out / "events_raw.lanim") && raw->GetEvents().empty());

	// Truncated or disordered event data is refused.
	const uint64_t size = std::filesystem::file_size(out / "events.lanim");
	std::filesystem::copy_file(out / "events.lanim", out / "events_cut.lanim", std::filesystem::copy_options::overwrite_existing);
	std::filesystem::resize_file(out / "events_cut.lanim", size - 3);
	Ref<Animation> cut;
	CHECK(!Load(cut, out / "events_cut.lanim"));
	Ref<Animation> unordered = Ref<Animation>::Create();
	unordered->SetDuration(1.0f);
	std::vector<AnimationEvent> events = { { 0.5f, "A", "", 0 }, { 0.2f, "B", "", 0 } };
	unordered->SetEvents(events); // sorts, so the file is valid
	CHECK(unordered->GetEvents()[0].Name == "B");
	Ref<Animation> sortedBack;
	CHECK(Load(sortedBack, Save(unordered, out / "sorted.lanim")) && sortedBack->GetEvents()[0].Name == "B");

	// What the playhead passes: forward, backward, wrapping, and the first advance.
	Ref<Animation> probe = Ref<Animation>::Create();
	probe->SetDuration(1.0f);
	probe->SetEvents({ { 0.0f, "Start", "", 0 }, { 0.25f, "Q", "", 0 }, { 0.5f, "H", "", 0 }, { 1.0f, "End", "", 0 } });
	const auto names = [&](float before, float after, int wrapped, bool includeStart)
	{
		std::vector<FiredAnimationEvent> fired;
		CollectAnimationEvents(*probe, before, after, wrapped, includeStart, fired);
		std::string joined;
		for (const FiredAnimationEvent& event : fired)
			joined += event.Name + ",";
		return joined;
	};
	CHECK(names(0.1f, 0.3f, 0, false) == "Q,");
	CHECK(names(0.25f, 0.5f, 0, false) == "H,");          // (before, after]: Q was already passed at 0.25
	CHECK(names(0.0f, 0.1f, 0, true) == "Start,");        // the first advance takes the event at 0
	CHECK(names(0.0f, 0.1f, 0, false).empty());
	CHECK(names(0.9f, 0.1f, 1, false) == "End,Start,");   // a loop wrap: the end, then the start
	CHECK(names(0.3f, 0.1f, 0, false) == "Q,");           // backward [after, before) passes Q going down
	CHECK(names(0.1f, 0.9f, -1, false) == "Start,End,");  // a backward wrap: down through the start, then from the end
	CHECK(names(0.5f, 0.5f, 0, false).empty());           // no movement, nothing fires

	// Through the animator: a 1 s walk at 60 Hz over 2.5 loops fires each footstep once per pass, alternating feet.
	AnimatorSettings settings;
	AnimatorState state;
	ResetAnimator(state, 0.0f, true);
	std::string sequence;
	for (int i = 0; i < 150; i++)
	{
		AdvanceAnimator(state, settings, *skeleton, One(walk), 1.0f / 60.0f);
		for (const FiredAnimationEvent& event : state.FiredEvents)
			sequence += event.Argument[0];
	}
	CHECK(sequence == "lrlrl"); // 0.25 l, 0.75 r, 1.25 l, 1.75 r, 2.25 l
	AnimatorState held;
	ResetAnimator(held, 0.0f, false);
	AdvanceAnimator(held, settings, *skeleton, One(walk), 1.0f);
	CHECK(held.FiredEvents.empty()); // not playing: nothing fires

	// The sidecar parser: unknown clips and late events are reported, bad files change nothing.
	std::vector<std::string> warnings;
	CHECK(ApplyAnimationEvents("AnimationEvents:\n  Version: 1\n  Clips:\n    - Clip: Ghost\n      Events:\n        - {Time: 0.1, Name: X}\n    - Clip: Idle\n      Events:\n        - {Time: 99, Name: Late}\n        - {Time: 0.5, Name: Ok, Sound: 77}\n", clips, &warnings));
	CHECK(warnings.size() == 2);
	CHECK(idle->GetEvents().size() == 1 && idle->GetEvents()[0].Name == "Ok" && idle->GetEvents()[0].Sound == 77);
	CHECK(!ApplyAnimationEvents("AnimationEvents:\n  Version: 7\n", clips));
	CHECK(!ApplyAnimationEvents("AnimationEvents:\n  Version: 1\n  Clips:\n    - Clip: Idle\n      Events:\n        - {Time: 0.5}\n", clips));
	CHECK(!ApplyAnimationEvents("AnimationEvents:\n  Version: 1\n  Clips:\n    - Clip: Idle\n      Events:\n        - {Time: -1, Name: X}\n", clips));
	CHECK(!ApplyAnimationEvents("nonsense: [", clips));
	CHECK(idle->GetEvents().size() == 1); // the failed files changed nothing

	// The graph's YAML form (reader compiled in for these tests).
	std::vector<std::string> graphFailures;
	CHECK(RunAnimationGraphSelfTests(&graphFailures));
	for (const std::string& failure : graphFailures)
		std::cerr << failure << std::endl;
}

static glm::vec3 Horizontal3(const glm::vec3& v) { return { v.x, 0.0f, v.z }; }

// A2: the animator on the real binary-FBX rig. Fixed time steps across several loops of the travelling clip: the
// entity's movement adds up to the clip's travel per loop, and the pose keeps the root in place.
static void CheckAnimator(const std::filesystem::path& folder)
{
	Ref<Skeleton> skeleton;
	std::vector<Ref<Animation>> clips;
	CHECK(ImportSkeletonAndAnimations(folder / "LuxBiped.fbx", skeleton, clips));
	Ref<Animation> forward;
	for (const Ref<Animation>& clip : clips)
	{
		if (clip->GetName().find("WalkForward") != std::string::npos)
			forward = clip;
	}
	CHECK(skeleton && forward);
	if (!skeleton || !forward)
		return;
	const uint32_t hips = skeleton->GetBoneIndex("Hips");
	CHECK(hips != Skeleton::NullIndex);
	CHECK(FindRootMotionBone(*skeleton, *forward) != Skeleton::NullIndex);

	AnimatorSettings settings;
	settings.RootBone = hips;
	const glm::vec3 oneLoop = Horizontal3(BoneModelPosition(*skeleton, *forward, hips, forward->GetDuration())) - Horizontal3(BoneModelPosition(*skeleton, *forward, hips, 0.0f));
	CHECK(glm::length(oneLoop) > 1.3f && glm::length(oneLoop) < 1.5f); // the authored 1.4 m

	AnimatorState state;
	ResetAnimator(state, 0.0f, true);
	const float dt = 1.0f / 60.0f;
	glm::vec3 total(0.0f);
	const int frames = 210; // 3.5 loops
	glm::vec3 pinned;
	for (int i = 0; i < frames; i++)
	{
		total += AdvanceAnimator(state, settings, *skeleton, One(forward), dt);
		const glm::vec3 here = Horizontal3(glm::vec3(state.ModelPose[hips][3]));
		if (i == 0)
			pinned = here;
		CHECK(glm::length(here - pinned) < 1e-3f); // the mesh stays in place relative to the entity
	}
	const float loops = static_cast<float>(frames) * dt / forward->GetDuration();
	CHECK(Near(glm::length(total), glm::length(oneLoop) * loops, 0.02f));
	CHECK(glm::dot(glm::normalize(total), glm::normalize(oneLoop)) > 0.999f);

	// Held (not playing): no movement and the same pose, however often it is advanced.
	AnimatorState held;
	ResetAnimator(held, 0.3f, false);
	const glm::vec3 first = AdvanceAnimator(held, settings, *skeleton, One(forward), dt);
	const std::vector<glm::mat4> heldPose = held.ModelPose;
	const glm::vec3 second = AdvanceAnimator(held, settings, *skeleton, One(forward), dt);
	CHECK(glm::length(first) == 0.0f && glm::length(second) == 0.0f && Near(held.Time, 0.3f));
	CHECK(heldPose == held.ModelPose);

	// Without a root bone the pose keeps its travel and nothing moves the entity.
	AnimatorSettings inPlace;
	AnimatorState free;
	ResetAnimator(free, 0.0f, true);
	glm::vec3 moved(0.0f);
	for (int i = 0; i < 30; i++)
		moved += AdvanceAnimator(free, inPlace, *skeleton, One(forward), dt);
	CHECK(glm::length(moved) == 0.0f);
	CHECK(glm::length(Horizontal3(glm::vec3(free.ModelPose[hips][3])) - pinned) > 0.1f);

	// Playing backwards covers the same ground in the other direction.
	AnimatorSettings backwards = settings;
	backwards.Speed = -1.0f;
	AnimatorState back;
	ResetAnimator(back, 0.0f, true);
	glm::vec3 backTotal(0.0f);
	for (int i = 0; i < 90; i++)
		backTotal += AdvanceAnimator(back, backwards, *skeleton, One(forward), dt);
	CHECK(glm::dot(backTotal, oneLoop) < 0.0f);
	std::cout << "backwards travel " << glm::length(backTotal) << " of one loop " << glm::length(oneLoop) << std::endl;
	CHECK(Near(glm::length(backTotal), glm::length(oneLoop) * 1.5f, 0.03f));

	// Cross-fade: the weight runs from the old pose to the new one, and the fade ends.
	Ref<Animation> idle;
	for (const Ref<Animation>& clip : clips)
	{
		if (clip->GetName().find("Idle") != std::string::npos)
			idle = clip;
	}
	AnimatorSettings plain;
	AnimatorState fading;
	ResetAnimator(fading, 0.0f, true);
	AdvanceAnimator(fading, plain, *skeleton, One(forward), 0.0f);
	StartCrossFade(fading, 0.5f);
	AdvanceAnimator(fading, plain, *skeleton, One(idle), 0.0f);
	const std::vector<glm::mat4> fadeStart = fading.ModelPose; // weight 0: the old clip
	LocalPose oldPose = MakeRestPose(*skeleton);
	SampleAnimation(*forward, 0.0f, oldPose);
	const std::vector<glm::mat4> expectedStart = BuildModelPose(*skeleton, oldPose);
	for (size_t i = 0; i < fadeStart.size(); i++)
		for (int c = 0; c < 4; c++)
			for (int r = 0; r < 4; r++)
				CHECK(Near(fadeStart[i][c][r], expectedStart[i][c][r], 1e-4f));
	for (int i = 0; i < 40; i++)
		AdvanceAnimator(fading, plain, *skeleton, One(idle), dt);
	CHECK(fading.FadeElapsed >= fading.FadeDuration); // 40 / 60 s is past the 0.5 s fade
	LocalPose newPose = MakeRestPose(*skeleton);
	SampleAnimation(*idle, fading.Time, newPose);
	const std::vector<glm::mat4> expectedEnd = BuildModelPose(*skeleton, newPose);
	for (size_t i = 0; i < expectedEnd.size(); i++)
		for (int c = 0; c < 4; c++)
			for (int r = 0; r < 4; r++)
				CHECK(Near(fading.ModelPose[i][c][r], expectedEnd[i][c][r], 1e-4f));
}

// LuxBiped is one model in two files. A binary FBX (units, node scale, axes of its own) and a glTF must
// import to the same rig: the same mesh bones and clips, and the same skinned shape at rest.
static void CheckFormatsAgree(const std::filesystem::path& folder)
{
	glm::vec3 fbxLow, fbxHigh, gltfLow, gltfHigh;
	size_t fbxBones = 0, gltfBones = 0;
	float fbxSpread = 1.0f, gltfSpread = 1.0f;
	CHECK(SkinnedRestBounds(folder / "LuxBiped.fbx", fbxLow, fbxHigh, fbxBones, fbxSpread));
	CHECK(SkinnedRestBounds(folder / "LuxBiped.gltf", gltfLow, gltfHigh, gltfBones, gltfSpread));
	CHECK(fbxBones == gltfBones && fbxBones == 17);
	CHECK(fbxSpread < 1e-2f && gltfSpread < 1e-3f); // every bone agrees at rest (FBX in 100x matrices)
	for (int axis = 0; axis < 3; axis++)
	{
		CHECK(Near(fbxLow[axis], gltfLow[axis], 0.01f));
		CHECK(Near(fbxHigh[axis], gltfHigh[axis], 0.01f));
	}
	CHECK(Near(fbxHigh.y - fbxLow.y, 1.75f, 0.02f));

	Ref<Skeleton> fbxSkeleton, gltfSkeleton;
	std::vector<Ref<Animation>> fbxClips, gltfClips;
	CHECK(ImportSkeletonAndAnimations(folder / "LuxBiped.fbx", fbxSkeleton, fbxClips));
	CHECK(ImportSkeletonAndAnimations(folder / "LuxBiped.gltf", gltfSkeleton, gltfClips));
	CHECK(fbxClips.size() == 3 && gltfClips.size() == 3);
	if (fbxSkeleton && gltfSkeleton && fbxClips.size() == 3 && gltfClips.size() == 3)
	{
		for (uint32_t i = 0; i < gltfSkeleton->GetNumBones(); i++)
			CHECK(fbxSkeleton->GetBoneIndex(gltfSkeleton->GetBoneName(i)) != Skeleton::NullIndex);
		for (size_t i = 0; i < 3; i++)
			CHECK(Near(fbxClips[i]->GetDuration(), gltfClips[i]->GetDuration(), 0.05f)); // the exporters pad the end differently
	}

	// A model that is only on this machine (licensed, not in the repo) gets the same sanity checks.
	const std::filesystem::path local = folder / "local" / "X Bot.fbx";
	if (std::filesystem::exists(local))
	{
		glm::vec3 low, high;
		size_t bones = 0;
		float spread = 1.0f;
		CHECK(SkinnedRestBounds(local, low, high, bones, spread));
		CHECK(high.y - low.y > 1.2f && high.y - low.y < 2.4f);
		std::cout << "local FBX '" << local.filename().string() << "': " << bones << " mesh bones, height " << (high.y - low.y) << " m" << std::endl;
	}
}

int main(int argc, char** argv)
{
	if (argc < 3)
	{
		std::cerr << "usage: SkeletalImportTests <RiggedSimple.gltf> <output dir>\n";
		return 2;
	}
	const std::filesystem::path model = argv[1];
	const std::filesystem::path out = argv[2];

	// --- import ---------------------------------------------------------------------------------
	Ref<Skeleton> skeleton;
	std::vector<Ref<Animation>> clips;
	CHECK(ImportSkeletonAndAnimations(model, skeleton, clips));
	CHECK(skeleton);
	if (!skeleton || clips.size() != 1)
	{
		std::cerr << "FAIL: expected a skeleton and exactly 1 clip, got " << clips.size() << "\n";
		return 1;
	}

	// RiggedSimple: joints "Bone" and its child "Bone.001", under the Armature and Z_UP nodes that the
	// skeleton keeps so its model space matches the inverse bind poses.
	const uint32_t bone = skeleton->GetBoneIndex("Bone");
	const uint32_t bone1 = skeleton->GetBoneIndex("Bone.001");
	CHECK(skeleton->GetNumBones() >= 4);
	CHECK(bone != Skeleton::NullIndex && bone1 != Skeleton::NullIndex);
	CHECK(skeleton->GetBoneIndex("Armature") != Skeleton::NullIndex && skeleton->GetBoneIndex("Z_UP") != Skeleton::NullIndex);
	CHECK(skeleton->GetParentBoneIndex(0) == Skeleton::NullIndex);
	CHECK(skeleton->GetParentBoneIndex(bone1) == bone);
	CHECK(skeleton->GetParentBoneIndex(bone) == skeleton->GetBoneIndex("Armature"));
	CHECK(Near(skeleton->GetBoneTranslations()[bone1].z, 4.187077f, 1e-4f));  // the file's node translation
	CHECK(Near(skeleton->GetBoneTranslations()[bone].z, -4.18033f, 1e-4f));   // the file's node matrix
	// Every bone has its parent before it, and the inverse really inverts the model-space rest pose.
	for (uint32_t i = 0; i < skeleton->GetNumBones(); i++)
		CHECK(skeleton->GetParentBoneIndex(i) == Skeleton::NullIndex || skeleton->GetParentBoneIndex(i) < i);
	const glm::vec4 probe(1.0f, 2.0f, 3.0f, 1.0f);
	const glm::vec4 roundTrip = skeleton->GetModelSpaceRestPoseInverse()[bone1] * (skeleton->GetModelSpaceRestPose()[bone1] * probe);
	CHECK(Near(roundTrip.x, probe.x, 1e-4f) && Near(roundTrip.y, probe.y, 1e-4f) && Near(roundTrip.z, probe.z, 1e-4f));

	Ref<Animation> clip = clips[0];
	clip->SetSkeletonHandle(Lux::UUID(0x1234abcdULL));
	CHECK(clip->GetTracks().size() == 1);
	CHECK(clip->GetTracks()[0].BoneIndex == bone1);
	CHECK(clip->GetTracks()[0].Translations.size() == 50 && clip->GetTracks()[0].Rotations.size() == 50 && clip->GetTracks()[0].Scales.size() == 50);
	CHECK(Near(clip->GetDuration(), 2.083333f, 1e-4f));
	CHECK(Near(clip->GetTracks()[0].Rotations.front().Time, 0.0416666f, 1e-4f));
	CHECK(Near(glm::length(clip->GetTracks()[0].Rotations[10].Value), 1.0f, 1e-4f));

	// --- skin weights, read the way the mesh importer reads them -----------------------------------
	{
		Assimp::Importer importer;
		const aiScene* scene = importer.ReadFile(model.string(), k_MeshImportFlags);
		CHECK(scene && scene->mNumMeshes > 0);
		if (scene && scene->mNumMeshes > 0)
		{
			std::vector<uint32_t> bases;
			uint32_t total = 0;
			for (uint32_t m = 0; m < scene->mNumMeshes; m++)
			{
				bases.push_back(total);
				total += scene->mMeshes[m]->mNumVertices;
			}
			std::vector<BoneInfluence> influences;
			std::vector<BoneInfo> bones;
			CHECK(ExtractSkinWeights(*scene, bases, total, influences, bones));
			CHECK(influences.size() == total && total > 0);
			CHECK(bones.size() == 2);

			// Every vertex is weighted, to bones the mesh lists, and the weights add up to 1.
			bool allWeighted = true;
			for (const BoneInfluence& influence : influences)
			{
				float sum = 0.0f;
				for (int slot = 0; slot < 4; slot++)
				{
					sum += influence.Weights[slot];
					if (influence.Weights[slot] > 0.0f)
						allWeighted &= influence.BoneInfoIndices[slot] < bones.size();
				}
				allWeighted &= Near(sum, 1.0f, 1e-4f);
			}
			CHECK(allWeighted);

			// Each bone maps to a skeleton bone. The skinning matrix is the bone's model-space pose times its
			// inverse bind pose; at rest it is the transform of the node the inverse binds were authored
			// below, here Z_UP (so a correctly skinned rest pose is just the Z-up to Y-up rotation).
			const glm::mat4& expectedRest = skeleton->GetModelSpaceRestPose()[skeleton->GetBoneIndex("Z_UP")];
			for (const BoneInfo& bone : bones)
			{
				const uint32_t index = skeleton->GetBoneIndex(bone.Name);
				CHECK(index != Skeleton::NullIndex);
				if (index == Skeleton::NullIndex)
					continue;
				const glm::mat4 skinning = skeleton->GetModelSpaceRestPose()[index] * bone.InverseBindPose;
				for (int column = 0; column < 4; column++)
					for (int row = 0; row < 4; row++)
						CHECK(Near(skinning[column][row], expectedRest[column][row], 1e-3f));
			}

			// --- the skin palette (BuildModelPose, BuildSkinPalette) ---------------------------------------
			const auto sameMatrix = [&](const glm::mat4& a, const glm::mat4& b)
			{
				for (int column = 0; column < 4; column++)
					for (int row = 0; row < 4; row++)
						if (!Near(a[column][row], b[column][row], 1e-3f))
							return false;
				return true;
			};

			// At rest: the model pose is the skeleton's own, and every bone's palette matrix is the root
			// transform the inverse binds were authored below.
			const std::vector<glm::mat4> restPose = BuildModelPose(*skeleton);
			bool poseMatches = restPose.size() == skeleton->GetNumBones();
			for (uint32_t i = 0; i < restPose.size() && poseMatches; i++)
				poseMatches = sameMatrix(restPose[i], skeleton->GetModelSpaceRestPose()[i]);
			CHECK(poseMatches);
			uint32_t missing = 99;
			const std::vector<glm::mat4> restPalette = BuildSkinPalette(*skeleton, restPose, bones, &missing);
			CHECK(missing == 0 && restPalette.size() == bones.size());
			for (const glm::mat4& matrix : restPalette)
				CHECK(sameMatrix(matrix, expectedRest));

			// No bend (a zero angle, or no bone) is the rest pose.
			CHECK(sameMatrix(BuildModelPose(*skeleton, bone, 0.0f)[bone1], restPose[bone1]));
			CHECK(sameMatrix(BuildModelPose(*skeleton, Skeleton::NullIndex, 45.0f)[bone1], restPose[bone1]));

			// Bending "Bone" 30 degrees about its local X turns it and its child about the bone's pivot:
			// palette = modelRest(Bone) * Rx * modelRest(Bone)^-1 * (rest palette).
			const glm::mat4 bend = glm::rotate(glm::mat4(1.0f), glm::radians(30.0f), glm::vec3(1.0f, 0.0f, 0.0f));
			const glm::mat4 expectedBent = restPose[bone] * bend * glm::inverse(restPose[bone]) * expectedRest;
			const std::vector<glm::mat4> bentPalette = BuildSkinPalette(*skeleton, BuildModelPose(*skeleton, bone, 30.0f), bones);
			for (const glm::mat4& matrix : bentPalette)
				CHECK(sameMatrix(matrix, expectedBent));
			CHECK(!sameMatrix(expectedBent, expectedRest)); // the bend really moved something

			// A mesh bone the skeleton lacks gets the identity and is counted.
			std::vector<BoneInfo> withStranger = bones;
			BoneInfo stranger;
			stranger.Name = "NoSuchBone";
			withStranger.push_back(stranger);
			uint32_t strangerMissing = 0;
			const std::vector<glm::mat4> strangerPalette = BuildSkinPalette(*skeleton, restPose, withStranger, &strangerMissing);
			CHECK(strangerMissing == 1 && strangerPalette.size() == bones.size() + 1 && sameMatrix(strangerPalette.back(), glm::mat4(1.0f)));

			// A mesh list that does not match the scene is refused.
			std::vector<BoneInfluence> none;
			std::vector<BoneInfo> noBones;
			CHECK(!ExtractSkinWeights(*scene, {}, total, none, noBones) && none.empty() && noBones.empty());
		}
	}

	// --- round trip through the .lskel / .lanim files --------------------------------------------
	std::filesystem::create_directories(out);
	const auto skelPath = Save(skeleton, out / "RiggedSimple.lskel");
	const auto animPath = Save(clip, out / "Walk.lanim");

	Ref<Skeleton> skeleton2;
	Ref<Animation> clip2;
	CHECK(Load(skeleton2, skelPath));
	CHECK(Load(clip2, animPath));
	if (skeleton2)
		SameSkeleton(*skeleton, *skeleton2);
	if (clip2)
		{
			// RiggedSimple's clip is small and smooth: compressed, it keeps its tracks and duration and drops keys.
			CHECK(clip2->GetName() == clip->GetName() && clip2->GetDuration() == clip->GetDuration());
			CHECK(clip2->GetTracks().size() == clip->GetTracks().size() && clip2->GetNumKeys() <= clip->GetNumKeys());
		}

	// --- malformed blobs are refused and leave the object empty ----------------------------------
	const uint64_t skelSize = std::filesystem::file_size(skelPath);
	const uint64_t animSize = std::filesystem::file_size(animPath);
	for (uint64_t cut : { uint64_t(0), uint64_t(3), skelSize / 2, skelSize - 1 })
	{
		std::filesystem::copy_file(skelPath, out / "cut.lskel", std::filesystem::copy_options::overwrite_existing);
		std::filesystem::resize_file(out / "cut.lskel", cut);
		Ref<Skeleton> bad;
		CHECK(!Load(bad, out / "cut.lskel"));
		CHECK(bad && bad->IsEmpty());
	}
	for (uint64_t cut : { uint64_t(0), uint64_t(3), animSize / 2, animSize - 1 })
	{
		std::filesystem::copy_file(animPath, out / "cut.lanim", std::filesystem::copy_options::overwrite_existing);
		std::filesystem::resize_file(out / "cut.lanim", cut);
		Ref<Animation> bad;
		CHECK(!Load(bad, out / "cut.lanim"));
		CHECK(bad && bad->GetTracks().empty());
	}

	// A skeleton file is not an animation file, and the other way round.
	{
		Ref<Animation> wrong;
		CHECK(!Load(wrong, skelPath));
		Ref<Skeleton> wrong2;
		CHECK(!Load(wrong2, animPath));
	}

	// A file claiming more bones than the limit is refused.
	{
		{
			FileStreamWriter writer(out / "huge.lskel");
			const char magic[4] = { 'L', 'Z', 'S', 'K' };
			writer.WriteData(magic, 4);
			writer.WriteRaw<uint32_t>(1);
			writer.WriteRaw<uint32_t>(0xFFFFFFFFu);
		}
		Ref<Skeleton> huge;
		CHECK(!Load(huge, out / "huge.lskel"));
	}

	// Key times out of order are refused.
	{
		Ref<Animation> unordered = Ref<Animation>::Create();
		unordered->SetDuration(1.0f);
		BoneTrack track;
		track.Rotations = { { 0.5f, glm::quat(1, 0, 0, 0) }, { 0.25f, glm::quat(1, 0, 0, 0) } };
		unordered->GetTracksMutable().push_back(track);
		Save(unordered, out / "unordered.lanim");
		Ref<Animation> loaded;
		CHECK(!Load(loaded, out / "unordered.lanim"));
	}

	CheckFormatsAgree(model.parent_path());
	CheckPlayback();
	CheckAnimator(model.parent_path());
	CheckGraph();
	CheckBlending();
	{ // the inspector's event edits replace one clip's events in the file and keep the others
		std::string yaml;
		CHECK(SetClipEvents(yaml, "Model|Walk", { { 0.25f, "Footstep", "left", 0 } }));
		CHECK(SetClipEvents(yaml, "Idle", { { 0.5f, "Blink", "", 7 } }));
		CHECK(SetClipEvents(yaml, "Walk", { { 0.75f, "Footstep", "right", 9 } }));
		Ref<Animation> walk = Ref<Animation>::Create(), idle = Ref<Animation>::Create();
		walk->SetName("Walk"); walk->SetDuration(1.0f);
		idle->SetName("Idle"); idle->SetDuration(1.0f);
		std::vector<Ref<Animation>> clips = { walk, idle };
		CHECK(ApplyAnimationEvents(yaml, clips));
		CHECK(walk->GetEvents().size() == 1 && walk->GetEvents()[0].Argument == "right" && walk->GetEvents()[0].Sound == 9);
		CHECK(idle->GetEvents().size() == 1 && idle->GetEvents()[0].Sound == 7);
		std::string broken = "nothing: here";
		CHECK(!SetClipEvents(broken, "Walk", {}) && broken == "nothing: here");
	}
	{
		std::vector<std::string> failures;
		CHECK(RunAnimationGraphSelfTests(&failures));
		for (const std::string& failure : failures)
			std::cerr << failure << std::endl;
	}
	CheckEvents(model.parent_path(), out);
	CheckCompression(model.parent_path(), out);

	// A file that cannot be read reports failure and produces nothing.
	{
		Ref<Skeleton> none;
		std::vector<Ref<Animation>> noClips;
		CHECK(!ImportSkeletonAndAnimations(out / "does-not-exist.gltf", none, noClips));
		CHECK(!none && noClips.empty());
	}

	if (g_Failures == 0)
		std::cout << "skeletal import tests: all passed\n";
	else
		std::cerr << "skeletal import tests: " << g_Failures << " failure(s)\n";
	return g_Failures == 0 ? 0 : 1;
}
