// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Asset/Asset.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Lux
{
	enum class AnimationParameterType : uint8_t
	{
		Float,
		Bool,    // stored as 0 or 1
		Trigger  // set by gameplay, cleared when a transition that tests it is taken
	};

	struct AnimationGraphParameter
	{
		std::string Name;
		AnimationParameterType Type = AnimationParameterType::Float;
		float Default = 0.0f;
	};

	enum class AnimationConditionOp : uint8_t
	{
		Greater,
		Less,
		Equal,
		NotEqual,
		True,      // a Bool or Float parameter is not 0
		False,
		Triggered  // a Trigger parameter is set; taking the transition clears it
	};

	struct AnimationGraphCondition
	{
		std::string Parameter;
		AnimationConditionOp Op = AnimationConditionOp::Greater;
		float Value = 0.0f;
		uint32_t ParameterIndex = 0; // resolved by AnimationGraph::Validate, not stored in the file
	};

	// A clip placed on a blend space's axis at the parameter value where it plays alone.
	struct AnimationBlendPoint
	{
		AssetHandle Clip = 0;
		float Value = 0.0f;
	};

	// A state plays one clip, or, with blend points, the mix of the two points around a Float parameter's value
	// (a 1D blend space: idle, walk and run by speed). With neither it plays nothing.
	struct AnimationGraphState
	{
		std::string Name;
		AssetHandle Clip = 0;
		float Speed = 1.0f;
		bool Loop = true;
		std::string BlendParameter;
		std::vector<AnimationBlendPoint> Blend; // any order; Clip is ignored when there are points
		uint32_t BlendIndex = ~0u; // resolved by Validate, not stored in the file
	};

	struct AnimationGraphTransition
	{
		static constexpr uint32_t AnyState = ~0u; // From: transitions out of whichever state is current
		uint32_t From = AnyState;
		uint32_t To = 0;
		float Duration = 0.2f;  // cross-fade seconds
		float ExitTime = -1.0f; // normalized time in the current clip the transition waits for; < 0 means no wait
		std::vector<AnimationGraphCondition> Conditions; // all must hold
	};

	// States and the transitions between them: one per layer of a graph.
	struct AnimationStateMachine
	{
		std::vector<AnimationGraphState> States;
		std::vector<AnimationGraphTransition> Transitions;
		uint32_t DefaultState = 0;

		uint32_t FindState(std::string_view name) const; // StateNone if absent
		static constexpr uint32_t StateNone = ~0u;
	};

	// A state machine that plays over the base one, on the bones of its mask: an attack over a walk. It replaces
	// the pose below, or with Additive adds its motion's change from the first frame.
	struct AnimationGraphLayer : AnimationStateMachine
	{
		std::string Name;
		std::vector<std::string> Bones; // each with everything below it; empty is the whole skeleton
		bool Additive = false;
		float Weight = 1.0f;            // 0 to 1
		std::string WeightParameter;    // a Float parameter that drives the weight instead, or empty
		uint32_t WeightIndex = ~0u;     // resolved by Validate
	};

	// A state machine over clips: parameters gameplay sets, states that play a clip or a blend of clips, and
	// transitions that fire when their conditions hold, with optional layers on top that share the parameters.
	// Stored as YAML (`.lanimgraph`) so it diffs and merges; the same text goes into asset packs. Drives
	// SkeletonComponent playback; carries no pose of its own.
	class AnimationGraph : public Asset, public AnimationStateMachine
	{
	public:
		static constexpr uint32_t MaxParameters = 256, MaxStates = 256, MaxTransitions = 4096, MaxConditions = 32,
			MaxLayers = 16, MaxBlendPoints = 64, MaxMaskBones = 256;

		static AssetType GetStaticType() { return AssetType::AnimationGraph; }
		AssetType GetAssetType() const override { return GetStaticType(); }

		std::vector<AnimationGraphParameter> Parameters;
		std::vector<AnimationGraphLayer> Layers;

		uint32_t FindParameter(std::string_view name) const; // ParameterNone if absent
		static constexpr uint32_t ParameterNone = ~0u;

		// Names unique, indices in range, conditions, blend spaces and layer weights refer to parameters of a
		// fitting type, numbers finite; resolves their indices. A graph that fails is not used. `error` says why,
		// and `invalidTransition` which base-layer transition, when it is one.
		bool Validate(std::string* error = nullptr, uint32_t* invalidTransition = nullptr);

		uint64_t GetRevision() const { return m_Revision; }
		std::string ToYAML() const;
		bool FromYAML(const std::string& text); // leaves *this untouched and returns false on bad input

	private:
		uint64_t m_Revision = 0;
	};

	// Round trip and bad-input checks of the YAML form; appends one line per failure. Run by the golden capture's
	// self-test, since the YAML reader is not part of the headless animation tests.
	bool RunAnimationGraphSelfTests(std::vector<std::string>* failures);

	// What running a graph changes: the current state and the parameter values. Runtime only.
	struct AnimationGraphRuntime
	{
		bool Initialized = false;
		uint32_t CurrentState = 0;
		std::vector<float> Values; // one per parameter
		std::vector<uint32_t> LayerStates; // one per layer
	};

	// Starts the graph in its default state with every parameter at its default.
	void ResetGraph(const AnimationGraph& graph, AnimationGraphRuntime& runtime);

	// Gameplay-facing setters. They return false for an unknown name or a parameter of another type.
	bool SetGraphFloat(const AnimationGraph& graph, AnimationGraphRuntime& runtime, std::string_view name, float value);
	bool SetGraphBool(const AnimationGraph& graph, AnimationGraphRuntime& runtime, std::string_view name, bool value);
	bool SetGraphTrigger(const AnimationGraph& graph, AnimationGraphRuntime& runtime, std::string_view name);
	bool GetGraphFloat(const AnimationGraph& graph, const AnimationGraphRuntime& runtime, std::string_view name, float& value);

	struct AnimationGraphStep
	{
		bool Transitioned = false;
		uint32_t State = 0;      // the state to play now
		float FadeSeconds = 0.0f;
	};

	// Where a layer's playhead is: time over duration (0 to 1 within a loop), and whether it looped past the end
	// since the last update, which counts as having reached any exit time.
	struct AnimationPlayhead
	{
		float Normalized = 0.0f;
		bool Wrapped = false;
	};

	// Takes, in each layer, the first transition (in file order) out of the current state, or from Any, whose exit
	// time has been reached and whose conditions all hold. At most one per layer and call, so a chain plays one
	// state per update. The layers see the same parameter values; the triggers the taken transitions tested are
	// cleared afterwards. `playheads` and `steps` are the base layer then the graph's layers.
	void UpdateGraph(const AnimationGraph& graph, AnimationGraphRuntime& runtime, const std::vector<AnimationPlayhead>& playheads,
		std::vector<AnimationGraphStep>& steps);

	// The base layer alone.
	AnimationGraphStep UpdateGraph(const AnimationGraph& graph, AnimationGraphRuntime& runtime, float normalizedTime, bool wrapped = false);

	// The clips a state plays for the current parameter values, as (clip, weight) with weights summing to 1:
	// its clip, or the two blend points around the parameter (one past the ends). Empty for an empty state.
	std::vector<std::pair<AssetHandle, float>> GetStateClips(const AnimationGraphState& state, const std::vector<float>& values);

	// Every clip any state of any layer can play.
	std::vector<AssetHandle> GetGraphClips(const AnimationGraph& graph);
}
