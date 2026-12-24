// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "AnimationGraph.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace Lux
{
	namespace
	{
		bool Holds(const AnimationGraphCondition& condition, float value)
		{
			switch (condition.Op)
			{
			case AnimationConditionOp::Greater: return value > condition.Value;
			case AnimationConditionOp::Less: return value < condition.Value;
			case AnimationConditionOp::Equal: return std::abs(value - condition.Value) < 1e-5f;
			case AnimationConditionOp::NotEqual: return std::abs(value - condition.Value) >= 1e-5f;
			case AnimationConditionOp::True:
			case AnimationConditionOp::Triggered: return value != 0.0f;
			case AnimationConditionOp::False: return value == 0.0f;
			}
			return false;
		}
	}

	uint32_t AnimationGraph::FindParameter(std::string_view name) const
	{
		for (uint32_t i = 0; i < Parameters.size(); i++)
		{
			if (Parameters[i].Name == name)
				return i;
		}
		return ParameterNone;
	}

	uint32_t AnimationStateMachine::FindState(std::string_view name) const
	{
		for (uint32_t i = 0; i < States.size(); i++)
		{
			if (States[i].Name == name)
				return i;
		}
		return StateNone;
	}

	bool AnimationGraph::Validate(std::string* error, uint32_t* invalidTransition)
	{
		if (invalidTransition)
			*invalidTransition = StateNone;
		const auto fail = [&](std::string message)
		{
			if (error)
				*error = std::move(message);
			return false;
		};
		if (Parameters.size() > MaxParameters || Layers.size() > MaxLayers)
			return fail("too many parameters or layers");

		std::unordered_set<std::string> names;
		for (const AnimationGraphParameter& parameter : Parameters)
		{
			if (parameter.Name.empty() || !names.insert(parameter.Name).second)
				return fail("parameter names must be non-empty and unique");
			if (!std::isfinite(parameter.Default))
				return fail("parameter '" + parameter.Name + "' has a non-finite default");
		}

		const auto findFloat = [&](const std::string& name)
		{
			const uint32_t index = FindParameter(name);
			return index != ParameterNone && Parameters[index].Type == AnimationParameterType::Float ? index : ParameterNone;
		};

		const auto validateMachine = [&](AnimationStateMachine& machine, const std::string& where, bool base)
		{
			if (machine.States.empty())
				return fail(where + "a graph needs at least one state");
			if (machine.States.size() > MaxStates || machine.Transitions.size() > MaxTransitions)
				return fail(where + "too many states or transitions");
			if (machine.DefaultState >= machine.States.size())
				return fail(where + "the default state does not exist");

			std::unordered_set<std::string> states;
			for (AnimationGraphState& state : machine.States)
			{
				if (state.Name.empty() || !states.insert(state.Name).second)
					return fail(where + "state names must be non-empty and unique");
				if (!std::isfinite(state.Speed))
					return fail(where + "state '" + state.Name + "' has a non-finite speed");
				if (state.Blend.size() > MaxBlendPoints)
					return fail(where + "state '" + state.Name + "' has too many blend points");
				state.BlendIndex = ParameterNone;
				if (state.Blend.empty())
					continue;
				state.BlendIndex = findFloat(state.BlendParameter);
				if (state.BlendIndex == ParameterNone)
					return fail(where + "state '" + state.Name + "' blends on '" + state.BlendParameter + "', which is not a Float parameter");
				for (const AnimationBlendPoint& point : state.Blend)
				{
					if (!std::isfinite(point.Value))
						return fail(where + "state '" + state.Name + "' has a non-finite blend value");
				}
			}
			for (uint32_t i = 0; i < machine.Transitions.size(); ++i)
			{
				AnimationGraphTransition& transition = machine.Transitions[i];
				if (invalidTransition && base)
					*invalidTransition = i;
				if (transition.To >= machine.States.size() || (transition.From != AnimationGraphTransition::AnyState && transition.From >= machine.States.size()))
					return fail(where + "a transition names a state that does not exist");
				if (!std::isfinite(transition.Duration) || transition.Duration < 0.0f || !std::isfinite(transition.ExitTime))
					return fail(where + "a transition has a negative or non-finite duration or exit time");
				if (transition.Conditions.size() > MaxConditions)
					return fail(where + "a transition has too many conditions");
				for (AnimationGraphCondition& condition : transition.Conditions)
				{
					condition.ParameterIndex = FindParameter(condition.Parameter);
					if (condition.ParameterIndex == ParameterNone)
						return fail(where + "a condition names the unknown parameter '" + condition.Parameter + "'");
					const AnimationParameterType type = Parameters[condition.ParameterIndex].Type;
					if ((condition.Op == AnimationConditionOp::Triggered) != (type == AnimationParameterType::Trigger))
						return fail(where + "parameter '" + condition.Parameter + "' and its condition disagree: Triggered is for Trigger parameters only");
					if (!std::isfinite(condition.Value))
						return fail(where + "a condition has a non-finite value");
				}
			}
			if (invalidTransition)
				*invalidTransition = StateNone;
			return true;
		};

		if (!validateMachine(*this, "", true))
			return false;
		names.clear();
		for (AnimationGraphLayer& layer : Layers)
		{
			if (layer.Name.empty() || !names.insert(layer.Name).second)
				return fail("layer names must be non-empty and unique");
			if (!std::isfinite(layer.Weight) || layer.Bones.size() > MaxMaskBones)
				return fail("layer '" + layer.Name + "' has a non-finite weight or too many mask bones");
			layer.WeightIndex = ParameterNone;
			if (!layer.WeightParameter.empty())
			{
				layer.WeightIndex = findFloat(layer.WeightParameter);
				if (layer.WeightIndex == ParameterNone)
					return fail("layer '" + layer.Name + "' takes its weight from '" + layer.WeightParameter + "', which is not a Float parameter");
			}
			if (!validateMachine(layer, "layer '" + layer.Name + "': ", false))
				return false;
		}
		return true;
	}

	void ResetGraph(const AnimationGraph& graph, AnimationGraphRuntime& runtime)
	{
		runtime.Initialized = true;
		runtime.CurrentState = graph.DefaultState < graph.States.size() ? graph.DefaultState : 0;
		runtime.LayerStates.clear();
		for (const AnimationGraphLayer& layer : graph.Layers)
			runtime.LayerStates.push_back(layer.DefaultState < layer.States.size() ? layer.DefaultState : 0);
		runtime.Values.clear();
		for (const AnimationGraphParameter& parameter : graph.Parameters)
			runtime.Values.push_back(parameter.Default);
	}

	namespace
	{
		bool SetValue(const AnimationGraph& graph, AnimationGraphRuntime& runtime, std::string_view name, AnimationParameterType type, float value)
		{
			const uint32_t index = graph.FindParameter(name);
			if (index == AnimationGraph::ParameterNone || graph.Parameters[index].Type != type || index >= runtime.Values.size())
				return false;
			runtime.Values[index] = value;
			return true;
		}
	}

	bool SetGraphFloat(const AnimationGraph& graph, AnimationGraphRuntime& runtime, std::string_view name, float value)
	{
		return std::isfinite(value) && SetValue(graph, runtime, name, AnimationParameterType::Float, value);
	}

	bool SetGraphBool(const AnimationGraph& graph, AnimationGraphRuntime& runtime, std::string_view name, bool value)
	{
		return SetValue(graph, runtime, name, AnimationParameterType::Bool, value ? 1.0f : 0.0f);
	}

	bool SetGraphTrigger(const AnimationGraph& graph, AnimationGraphRuntime& runtime, std::string_view name)
	{
		return SetValue(graph, runtime, name, AnimationParameterType::Trigger, 1.0f);
	}

	bool GetGraphFloat(const AnimationGraph& graph, const AnimationGraphRuntime& runtime, std::string_view name, float& value)
	{
		const uint32_t index = graph.FindParameter(name);
		if (index == AnimationGraph::ParameterNone || index >= runtime.Values.size())
			return false;
		value = runtime.Values[index];
		return true;
	}

	namespace
	{
		AnimationGraphStep UpdateMachine(const AnimationStateMachine& machine, const std::vector<float>& values, uint32_t& current,
			const AnimationPlayhead& playhead, std::vector<uint32_t>& triggered)
		{
			AnimationGraphStep step;
			step.State = current;
			if (current >= machine.States.size())
				return step;

			for (const AnimationGraphTransition& transition : machine.Transitions)
			{
				if (transition.From != AnimationGraphTransition::AnyState && transition.From != current)
					continue;
				if (transition.To == current)
					continue;
				if (transition.ExitTime >= 0.0f && playhead.Normalized < transition.ExitTime && !(playhead.Wrapped && transition.ExitTime <= 1.0f))
					continue;
				const bool all = std::ranges::all_of(transition.Conditions, [&](const AnimationGraphCondition& condition)
				{
					return condition.ParameterIndex < values.size() && Holds(condition, values[condition.ParameterIndex]);
				});
				if (!all)
					continue;
				for (const AnimationGraphCondition& condition : transition.Conditions)
				{
					if (condition.Op == AnimationConditionOp::Triggered)
						triggered.push_back(condition.ParameterIndex);
				}
				current = transition.To;
				step.Transitioned = true;
				step.State = transition.To;
				step.FadeSeconds = transition.Duration;
				return step;
			}
			return step;
		}
	}

	void UpdateGraph(const AnimationGraph& graph, AnimationGraphRuntime& runtime, const std::vector<AnimationPlayhead>& playheads,
		std::vector<AnimationGraphStep>& steps)
	{
		steps.assign(1 + graph.Layers.size(), {});
		if (runtime.Values.size() != graph.Parameters.size() || runtime.LayerStates.size() != graph.Layers.size())
			return;
		std::vector<uint32_t> triggered;
		const auto playhead = [&](size_t i) { return i < playheads.size() ? playheads[i] : AnimationPlayhead{}; };
		steps[0] = UpdateMachine(graph, runtime.Values, runtime.CurrentState, playhead(0), triggered);
		for (size_t i = 0; i < graph.Layers.size(); i++)
			steps[i + 1] = UpdateMachine(graph.Layers[i], runtime.Values, runtime.LayerStates[i], playhead(i + 1), triggered);
		for (uint32_t index : triggered)
			runtime.Values[index] = 0.0f;
	}

	AnimationGraphStep UpdateGraph(const AnimationGraph& graph, AnimationGraphRuntime& runtime, float normalizedTime, bool wrapped)
	{
		AnimationGraphStep step;
		step.State = runtime.CurrentState;
		if (runtime.Values.size() != graph.Parameters.size())
			return step;
		std::vector<uint32_t> triggered;
		step = UpdateMachine(graph, runtime.Values, runtime.CurrentState, { normalizedTime, wrapped }, triggered);
		for (uint32_t index : triggered)
			runtime.Values[index] = 0.0f;
		return step;
	}

	std::vector<std::pair<AssetHandle, float>> GetStateClips(const AnimationGraphState& state, const std::vector<float>& values)
	{
		if (state.Blend.empty())
			return state.Clip ? std::vector<std::pair<AssetHandle, float>>{ { state.Clip, 1.0f } } : std::vector<std::pair<AssetHandle, float>>{};

		const float value = state.BlendIndex < values.size() ? values[state.BlendIndex] : 0.0f;
		const AnimationBlendPoint* below = nullptr;
		const AnimationBlendPoint* above = nullptr;
		for (const AnimationBlendPoint& point : state.Blend)
		{
			if (point.Value <= value && (!below || point.Value > below->Value))
				below = &point;
			if (point.Value >= value && (!above || point.Value < above->Value))
				above = &point;
		}
		if (!below)
			below = above;
		if (!above)
			above = below;
		const float span = above->Value - below->Value;
		const float t = span > 0.0f ? (value - below->Value) / span : 0.0f;
		std::vector<std::pair<AssetHandle, float>> clips;
		if (below->Clip && t < 1.0f)
			clips.emplace_back(below->Clip, 1.0f - t);
		if (above->Clip && t > 0.0f)
			clips.emplace_back(above->Clip, t);
		if (clips.size() == 1)
			clips[0].second = 1.0f;
		return clips;
	}

	std::vector<AssetHandle> GetGraphClips(const AnimationGraph& graph)
	{
		std::vector<AssetHandle> clips;
		const auto add = [&](const AnimationStateMachine& machine)
		{
			for (const AnimationGraphState& state : machine.States)
			{
				if (state.Blend.empty() && state.Clip)
					clips.push_back(state.Clip);
				for (const AnimationBlendPoint& point : state.Blend)
				{
					if (point.Clip)
						clips.push_back(point.Clip);
				}
			}
		};
		add(graph);
		for (const AnimationGraphLayer& layer : graph.Layers)
			add(layer);
		return clips;
	}
}
