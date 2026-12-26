// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "Animator.h"

#include "Lux/Animation/AnimationPose.h"

#include <algorithm>
#include <cmath>

namespace Lux
{
	void ResetAnimator(AnimatorState& state, float startTime, bool playing)
	{
		state = AnimatorState();
		state.Initialized = true;
		state.Playing = playing;
		state.Time = startTime;
	}

	void SyncAnimatorGraph(AnimatorState& state, const Ref<AnimationGraph>& graph, float startTime)
	{
		if (state.Graph.Initialized && state.GraphSource == graph && state.GraphRevision == graph->GetRevision())
			return;
		if (state.Graph.Initialized)
		{
			StartCrossFade(state, 0.0f);
			state.Time = startTime;
			state.Layers.clear();
		}
		ResetGraph(*graph, state.Graph);
		state.GraphSource = graph;
		state.GraphRevision = graph->GetRevision();
	}

	float GetMotionDuration(const AnimationMotion& motion)
	{
		float duration = 0.0f;
		for (const AnimationClipWeight& entry : motion)
			duration += entry.Clip->GetDuration() * entry.Weight;
		return duration;
	}

	void CollectAnimationEvents(const Animation& clip, float before, float after, int wrapped, bool includeStart, std::vector<FiredAnimationEvent>& out)
	{
		const std::vector<AnimationEvent>& events = clip.GetEvents();
		if (events.empty())
			return;
		const float duration = clip.GetDuration();
		const auto fire = [&](const AnimationEvent& event) { out.push_back({ event.Name, event.Argument, event.Sound }); };
		const bool forward = wrapped > 0 || (wrapped == 0 && after >= before);
		if (forward)
		{
			// (a, b] in play order; the first advance also takes an event exactly at its start.
			const auto span = [&](float a, float b, bool inclusiveA)
			{
				for (const AnimationEvent& event : events)
				{
					if ((event.Time > a || (inclusiveA && event.Time >= a)) && event.Time <= b)
						fire(event);
				}
			};
			if (wrapped > 0)
			{
				span(before, duration, false);
				span(0.0f, after, true);
			}
			else
			{
				span(before, after, includeStart);
			}
		}
		else
		{
			// [a, b) played from the end backwards.
			const auto span = [&](float a, float b, bool inclusiveB)
			{
				for (auto it = events.rbegin(); it != events.rend(); ++it)
				{
					if (it->Time >= a && (it->Time < b || (inclusiveB && it->Time <= b)))
						fire(*it);
				}
			};
			if (wrapped < 0)
			{
				span(0.0f, before, false);
				span(after, duration, true);
			}
			else
			{
				span(after, before, includeStart);
			}
		}
	}

	void StartCrossFade(AnimatorTrack& track, float seconds)
	{
		const bool fading = track.FadeElapsed < track.FadeDuration;
		track.FadeFrozen = seconds > 0.0f && fading;
		if (track.FadeFrozen)
		{
			track.FrozenPose = track.LastPose;
			track.FrozenTravelRate = track.TravelRate;
			track.FrozenReference = track.LastReference;
			track.FrozenPresence = track.LastPresence;
			track.FadeMotion.clear();
		}
		else
		{
			track.FadeMotion = seconds > 0.0f ? track.Motion : AnimationMotion();
			track.FadeFromTime = track.Time;
			track.FadeFromSpeed = track.Speed;
			track.FadeFromLoop = track.Loop;
		}
		track.FadeElapsed = 0.0f;
		track.FadeDuration = seconds;
		track.Motion.clear(); // the next advance takes the new one
		track.Time = 0.0f;
		track.Duration = 0.0f;
		track.Wrapped = false;
		track.EventsStarted = false; // the new motion's events at time 0 fire on its first advance
	}

	uint32_t FindRootMotionBone(const Skeleton& skeleton, const Animation& clip)
	{
		for (const BoneTrack& track : clip.GetTracks())
		{
			if (!track.Translations.empty() && track.BoneIndex < skeleton.GetNumBones())
				return track.BoneIndex;
		}
		return Skeleton::NullIndex;
	}

	namespace
	{
		struct Sample
		{
			LocalPose Pose, Reference; // Reference is the motion's first frame, what an additive layer is relative to
			float Presence = 0.0f;     // how much of a motion there is: 0 for an empty one
			glm::vec3 Travel = glm::vec3(0.0f); // root motion over the advance
		};

		// The pose of `motion` at `time` (seconds in the motion's weighted length) and its root travel coming from
		// `before`, `wraps` loops later. Each clip is sampled at the same fraction of its own length, with its own
		// root motion taken out before the clips are blended.
		Sample SampleMotion(const Skeleton& skeleton, const AnimationMotion& motion, float time, float before, int wraps,
			bool loop, uint32_t rootBone, bool reference)
		{
			Sample result;
			const float duration = GetMotionDuration(motion);
			const float phase = duration > 0.0f ? time / duration : 0.0f;
			const float phaseBefore = duration > 0.0f ? before / duration : 0.0f;
			float total = 0.0f;
			for (const AnimationClipWeight& entry : motion)
			{
				if (entry.Weight <= 0.0f)
					continue;
				const Animation& clip = *entry.Clip;
				const float length = clip.GetDuration();
				const float at = WrapAnimationTime(phase * length, length, loop && phase != 1.0f);
				LocalPose pose = MakeRestPose(skeleton);
				SampleAnimation(clip, at, pose);
				LocalPose first;
				if (reference)
				{
					first = MakeRestPose(skeleton);
					SampleAnimation(clip, 0.0f, first);
				}
				if (rootBone < skeleton.GetNumBones())
				{
					const glm::vec3 offset = RootMotionOffset(skeleton, clip, rootBone, at);
					glm::vec3 travel = offset - RootMotionOffset(skeleton, clip, rootBone, WrapAnimationTime(phaseBefore * length, length, loop && phaseBefore != 1.0f));
					if (wraps != 0)
						travel += static_cast<float>(wraps) * RootMotionOffset(skeleton, clip, rootBone, length);
					result.Travel += travel * entry.Weight;
					RemoveRootMotion(skeleton, rootBone, offset, pose);
				}
				const float share = entry.Weight / (total + entry.Weight);
				total += entry.Weight;
				if (result.Presence == 0.0f)
				{
					result.Pose = std::move(pose);
					result.Reference = std::move(first);
					result.Presence = 1.0f;
				}
				else
				{
					BlendPoses(result.Pose, pose, share, result.Pose);
					if (reference)
						BlendPoses(result.Reference, first, share, result.Reference);
				}
			}
			if (result.Presence == 0.0f)
			{
				result.Pose = MakeRestPose(skeleton);
				if (reference)
					result.Reference = result.Pose;
			}
			return result;
		}

		// Moves a time by `step` seconds through a motion of `duration`, wrapping or clamping. Returns how many
		// times it passed the end (negative: the start).
		int Step(float& time, float step, float duration, bool loop)
		{
			const float target = time + step;
			if (duration <= 0.0f)
			{
				time = 0.0f;
				return 0;
			}
			if (!loop)
			{
				time = std::clamp(target, 0.0f, duration);
				return 0;
			}
			time = WrapAnimationTime(target, duration, true);
			return static_cast<int>(std::floor(target / duration));
		}

		// The events the heaviest clip of the motion passed; times are mapped into that clip by phase.
		void CollectMotionEvents(const AnimationMotion& motion, float before, float after, int wraps, bool includeStart, std::vector<FiredAnimationEvent>& out)
		{
			const auto heaviest = std::ranges::max_element(motion, {}, &AnimationClipWeight::Weight);
			const float duration = GetMotionDuration(motion);
			if (heaviest == motion.end() || duration <= 0.0f)
				return;
			const float scale = heaviest->Clip->GetDuration() / duration;
			CollectAnimationEvents(*heaviest->Clip, before * scale, after * scale, std::clamp(wraps, -1, 1), includeStart, out);
		}

		// Advances one layer and returns what it contributes.
		Sample AdvanceTrack(AnimatorTrack& track, const Skeleton& skeleton, const AnimationMotion& motion, float speed, bool loop,
			bool playing, float dt, uint32_t rootBone, bool reference, std::vector<FiredAnimationEvent>& events)
		{
			const float duration = GetMotionDuration(motion);
			// A motion whose length changed (a blend space changing its mix) keeps its phase, not its seconds.
			if (track.Duration > 0.0f && duration > 0.0f)
				track.Time *= duration / track.Duration;
			track.Motion = motion;
			track.Duration = duration;
			track.Speed = speed;
			track.Loop = loop;
			track.Wrapped = false;

			float before = track.Time;
			int wraps = 0;
			float fadeBefore = track.FadeFromTime;
			int fadeWraps = 0;
			if (playing && dt > 0.0f)
			{
				wraps = Step(track.Time, dt * speed, duration, loop);
				track.Wrapped = wraps != 0;
				if (duration > 0.0f)
				{
					CollectMotionEvents(motion, before, track.Time, wraps, !track.EventsStarted, events);
					track.EventsStarted = true;
				}
				if (track.FadeElapsed < track.FadeDuration)
				{
					track.FadeElapsed += dt;
					fadeWraps = Step(track.FadeFromTime, dt * track.FadeFromSpeed, GetMotionDuration(track.FadeMotion), track.FadeFromLoop);
				}
			}

			Sample sample = SampleMotion(skeleton, motion, track.Time, playing && dt > 0.0f ? before : track.Time, wraps, loop, rootBone, reference);
			if (track.FadeElapsed < track.FadeDuration)
			{
				Sample from;
				if (track.FadeFrozen)
				{
					from.Pose = track.FrozenPose;
					from.Reference = track.FrozenReference;
					from.Presence = track.FrozenPresence;
					if (playing)
						from.Travel = track.FrozenTravelRate * dt;
				}
				else
				{
					from = SampleMotion(skeleton, track.FadeMotion, track.FadeFromTime, playing && dt > 0.0f ? fadeBefore : track.FadeFromTime,
						fadeWraps, track.FadeFromLoop, rootBone, reference);
				}

				const float t = track.FadeElapsed / track.FadeDuration;
				const float weight = t * t * (3.0f - 2.0f * t);
				// A side with nothing in it fades the layer's presence, not its pose toward the rest pose.
				const float poseWeight = from.Presence <= 0.0f ? 1.0f : (sample.Presence <= 0.0f ? 0.0f : weight);
				if (from.Presence > 0.0f)
				{
					BlendPoses(from.Pose, sample.Pose, poseWeight, sample.Pose);
					if (reference && from.Reference.Translations.size() == sample.Pose.Translations.size())
						BlendPoses(from.Reference, sample.Reference, poseWeight, sample.Reference);
				}
				sample.Presence = glm::mix(from.Presence, sample.Presence, weight);
				sample.Travel = glm::mix(from.Travel, sample.Travel, weight);
			}
			if (playing && dt > 0.0f)
				track.TravelRate = sample.Travel / dt;
			track.LastPose = sample.Pose;
			track.LastReference = sample.Reference;
			track.LastPresence = sample.Presence;
			return sample;
		}
	}

	glm::vec3 AdvanceAnimator(AnimatorState& state, const AnimatorSettings& settings, const Skeleton& skeleton,
		const AnimationMotion& motion, float dt, const std::vector<AnimatorLayerInput>& layers)
	{
		state.FiredEvents.clear();
		const uint32_t rootBone = settings.RootBone;
		Sample base = AdvanceTrack(state, skeleton, motion, settings.Speed, settings.Loop, state.Playing, dt, rootBone, false, state.FiredEvents);

		LocalPose pose = std::move(base.Pose);
		state.Layers.resize(layers.size());
		for (size_t i = 0; i < layers.size(); i++)
		{
			const AnimatorLayerInput& layer = layers[i];
			std::vector<FiredAnimationEvent> events;
			const Sample sample = AdvanceTrack(state.Layers[i], skeleton, layer.Motion, layer.Speed, layer.Loop, state.Playing, dt, rootBone, layer.Additive, events);
			const float weight = std::clamp(layer.Weight, 0.0f, 1.0f) * sample.Presence;
			if (weight <= 0.0f)
				continue;
			ApplyPoseLayer(pose, sample.Pose, layer.Additive ? &sample.Reference : nullptr, layer.Mask, weight);
			state.FiredEvents.insert(state.FiredEvents.end(), events.begin(), events.end());
		}
		state.ModelPose = BuildModelPose(skeleton, pose);
		return rootBone < skeleton.GetNumBones() ? base.Travel : glm::vec3(0.0f);
	}
}
