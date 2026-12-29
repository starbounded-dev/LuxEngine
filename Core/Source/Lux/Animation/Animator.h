// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Animation/Animation.h"
#include "Lux/Animation/AnimationGraph.h"
#include "Lux/Animation/AnimationPose.h"
#include "Lux/Animation/Skeleton.h"

#include <glm/glm.hpp>

#include <vector>

namespace Lux
{
	// What a SkeletonComponent author sets: how a clip plays. Not state; never changed by playback.
	struct AnimatorSettings
	{
		float Speed = 1.0f;
		bool Loop = true;
		// Bone whose horizontal travel is the root motion; Skeleton::NullIndex means the pose keeps it.
		uint32_t RootBone = Skeleton::NullIndex;
	};

	// An animation event the playhead passed during the last advance.
	struct FiredAnimationEvent
	{
		std::string Name;
		std::string Argument;
		AssetHandle Sound = 0;
	};

	// An entity that follows a bone of the animated skeleton (script AttachToBone).
	struct AnimatorAttachment
	{
		uint64_t Entity = 0;
		uint32_t Bone = 0;
	};

	// One clip's share of what a layer plays.
	struct AnimationClipWeight
	{
		Ref<Animation> Clip;
		float Weight = 1.0f;
	};

	// What a layer plays at one moment: one clip, or the clips a blend space mixes (weights sum to 1). Empty
	// plays nothing: the base layer holds the rest pose, an upper layer contributes nothing.
	using AnimationMotion = std::vector<AnimationClipWeight>;

	// The weighted length in seconds of the clips of a motion; they advance through it together, in phase.
	float GetMotionDuration(const AnimationMotion& motion);

	// Playback of one layer. Runtime only.
	struct AnimatorTrack
	{
		float Time = 0.0f;      // seconds into the current motion
		float Duration = 0.0f;  // its length at the last advance
		bool Wrapped = false;   // a looping motion passed its end during the last advance
		bool EventsStarted = false; // false until the first playing advance, which also fires events at time 0
		AnimationMotion Motion; // what the last advance played
		float Speed = 1.0f;
		bool Loop = true;

		// What is being faded out, while FadeElapsed < FadeDuration: a motion that keeps playing, or, when a fade
		// was itself interrupted, the pose it had reached (FadeFrozen).
		AnimationMotion FadeMotion;
		float FadeFromTime = 0.0f;
		float FadeFromSpeed = 1.0f;
		bool FadeFromLoop = true;
		bool FadeFrozen = false;
		float FadeElapsed = 0.0f;
		float FadeDuration = 0.0f;
		LocalPose FrozenPose, FrozenReference;
		float FrozenPresence = 0.0f;
		glm::vec3 FrozenTravelRate = glm::vec3(0.0f); // root motion keeps its speed through a frozen fade
		glm::vec3 TravelRate = glm::vec3(0.0f);       // root travel per second at the last playing advance

		// The layer's own result of the last advance, what an interrupting fade freezes.
		LocalPose LastPose, LastReference;
		float LastPresence = 0.0f;
	};

	// Everything playback changes while a scene runs. Runtime only: never serialized, rebuilt on every start. The
	// state itself is the base layer's playback; Layers are the graph's upper layers.
	struct AnimatorState : AnimatorTrack
	{
		bool Initialized = false;
		bool PlayMode = false; // the mode it was last advanced in (editor preview or a running scene)
		bool Playing = true;
		float SkippedTime = 0.0f; // not advanced yet: a distant animator updates every few frames
		bool PreviewOverride = false; // editor only: the preview transport (play, pause, scrub) is in charge, not Start Time

		// When the component runs an animation graph: its state machines.
		AnimationGraphRuntime Graph;
		Ref<AnimationGraph> GraphSource;
		uint64_t GraphRevision = 0;
		std::vector<AnimatorTrack> Layers;

		// Events the playhead passed during the last advance, in playing order, from the heaviest clip of each
		// layer. Replaced by every advance, so the caller takes them straight after it. Motions being faded out
		// do not fire.
		std::vector<FiredAnimationEvent> FiredEvents;

		// Entities that follow a bone; the scene moves them after each advance. Cleared with the rest of the state.
		std::vector<AnimatorAttachment> Attachments;

		// The pose the last advance evaluated: model-space transform of every skeleton bone. What the renderer's
		// skin palette and "read bone transform" read; empty until the first advance.
		std::vector<glm::mat4> ModelPose;
	};

	// What an upper layer of a graph contributes this advance.
	struct AnimatorLayerInput
	{
		AnimationMotion Motion;
		float Speed = 1.0f;
		bool Loop = true;
		bool Additive = false;   // added on top (relative to the motion's first frame) instead of replacing
		float Weight = 1.0f;
		std::vector<float> Mask; // per bone, 0 to 1; empty is the whole skeleton
	};

	// Appends to `out` the events of `clip` in the time the playhead covered going from `before` to `after`
	// (seconds, both inside the clip): forward is (before, after], backward is [after, before). `wrapped` is +1
	// when a forward loop wrapped past the end (the range is (before, duration] then [0, after]), -1 for a
	// backward one, 0 otherwise. A first advance passes `includeStart` so an event at time 0 is not missed.
	void CollectAnimationEvents(const Animation& clip, float before, float after, int wrapped, bool includeStart, std::vector<FiredAnimationEvent>& out);

	// Starts a clip from `startTime`, playing or held there.
	void ResetAnimator(AnimatorState& state, float startTime, bool playing);

	// Keeps state and parameter indices in sync when the bound graph is edited or replaced.
	// The caller supplies a validated, nonempty graph.
	void SyncAnimatorGraph(AnimatorState& state, const Ref<AnimationGraph>& graph, float startTime);

	// Starts a new motion from its beginning on `track`, fading out over `seconds` what was playing (0 switches at
	// once). Interrupting a running fade freezes the pose it had reached and fades from that.
	void StartCrossFade(AnimatorTrack& track, float seconds);

	// The first bone with a position track, the root motion bone when none is named.
	uint32_t FindRootMotionBone(const Skeleton& skeleton, const Animation& clip);

	// Moves the animator `dt` seconds (when playing): the base layer along `motion`, the upper layers along
	// `layers` (state.Layers follows their number), cross-fades included, and evaluates the pose into
	// state.ModelPose, with root motion taken out of it when settings.RootBone is set. Returns the base layer's
	// horizontal root travel in model space over this advance: the entity's movement, which the caller applies or
	// ignores. Safe with dt == 0, which just re-evaluates.
	glm::vec3 AdvanceAnimator(AnimatorState& state, const AnimatorSettings& settings, const Skeleton& skeleton,
		const AnimationMotion& motion, float dt, const std::vector<AnimatorLayerInput>& layers = {});
}
