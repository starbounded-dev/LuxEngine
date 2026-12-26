// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "Lux/Scene/Scene.h" // Entity's template members
#include "Collider2DHandles.h"

#include "Lux/Scene/Components.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace Lux::Collider2DHandles
{
	namespace
	{
		constexpr float kMinSize = 0.001f;

		glm::vec2 ScaleOf(Entity entity)
		{
			const auto& scale = entity.GetComponent<TransformComponent>().Scale;
			return { std::abs(scale.x), std::abs(scale.y) };
		}

		void AddPoints(std::vector<Handle>& out, Shape shape, const std::vector<glm::vec2>& points, glm::vec2 offset,
			glm::vec2 scale, bool loop, bool canAdd)
		{
			const int32_t count = static_cast<int32_t>(points.size());
			for (int32_t i = 0; i < count; i++)
				out.push_back({ shape, Kind::Point, i, points[i] * scale + offset });
			const int32_t segments = loop ? count : count - 1;
			for (int32_t i = 0; canAdd && i < segments; i++)
				out.push_back({ shape, Kind::Midpoint, i, (points[i] + points[(i + 1) % count]) * 0.5f * scale + offset });
		}

		// Moves one side of a box axis and keeps the other side where it is.
		void DragSide(float& size, float& offset, float scale, float sign, float target)
		{
			const float fixed = offset - sign * size * scale;
			const float half = std::max((target - fixed) * sign, kMinSize) * 0.5f;
			size = half / scale;
			offset = fixed + sign * half;
		}

		bool DragPoint(std::vector<glm::vec2>& points, Handle& handle, glm::vec2 local, size_t maxPoints)
		{
			if (handle.Type == Kind::Midpoint)
			{
				if (points.size() >= maxPoints || handle.Index < 0 || handle.Index >= static_cast<int32_t>(points.size()))
					return false;
				points.insert(points.begin() + ++handle.Index, local);
				handle.Type = Kind::Point;
				return true;
			}
			if (handle.Index < 0 || handle.Index >= static_cast<int32_t>(points.size()) || points[handle.Index] == local)
				return false;
			points[handle.Index] = local;
			return true;
		}
	}

	std::vector<Handle> Get(Entity entity)
	{
		std::vector<Handle> out;
		if (!entity || !entity.HasComponent<TransformComponent>())
			return out;
		const glm::vec2 scale = ScaleOf(entity);
		// A zero scale has no shape to grab, and would divide by zero when dragged.
		if (scale.x < 1e-5f || scale.y < 1e-5f)
			return out;

		if (entity.HasComponent<BoxCollider2DComponent>())
		{
			const auto& box = entity.GetComponent<BoxCollider2DComponent>();
			const glm::vec2 half = box.Size * scale, c = box.Offset;
			out.push_back({ Shape::Box, Kind::Center, 0, c });
			out.push_back({ Shape::Box, Kind::Left, 0, c - glm::vec2(half.x, 0.0f) });
			out.push_back({ Shape::Box, Kind::Right, 0, c + glm::vec2(half.x, 0.0f) });
			out.push_back({ Shape::Box, Kind::Bottom, 0, c - glm::vec2(0.0f, half.y) });
			out.push_back({ Shape::Box, Kind::Top, 0, c + glm::vec2(0.0f, half.y) });
		}
		if (entity.HasComponent<CircleCollider2DComponent>())
		{
			const auto& circle = entity.GetComponent<CircleCollider2DComponent>();
			out.push_back({ Shape::Circle, Kind::Center, 0, circle.Offset });
			out.push_back({ Shape::Circle, Kind::Radius, 0, circle.Offset + glm::vec2(circle.Radius * scale.x, 0.0f) });
		}
		if (entity.HasComponent<CapsuleCollider2DComponent>())
		{
			const auto& capsule = entity.GetComponent<CapsuleCollider2DComponent>();
			const bool vertical = capsule.CapsuleDirection == CapsuleCollider2DComponent::Direction::Vertical;
			const float radius = capsule.Radius * (vertical ? scale.x : scale.y);
			const float half = std::max(capsule.Height * (vertical ? scale.y : scale.x), 2.0f * radius) * 0.5f;
			out.push_back({ Shape::Capsule, Kind::Center, 0, capsule.Offset });
			out.push_back({ Shape::Capsule, Kind::Radius, 0, capsule.Offset + (vertical ? glm::vec2(radius, 0.0f) : glm::vec2(0.0f, radius)) });
			out.push_back({ Shape::Capsule, Kind::Height, 0, capsule.Offset + (vertical ? glm::vec2(0.0f, half) : glm::vec2(half, 0.0f)) });
		}
		if (entity.HasComponent<PolygonCollider2DComponent>())
		{
			const auto& polygon = entity.GetComponent<PolygonCollider2DComponent>();
			AddPoints(out, Shape::Polygon, polygon.Points, polygon.Offset, scale, true, polygon.Points.size() < PolygonCollider2DComponent::MaxPoints);
		}
		if (entity.HasComponent<EdgeCollider2DComponent>())
		{
			const auto& edge = entity.GetComponent<EdgeCollider2DComponent>();
			AddPoints(out, Shape::Edge, edge.Points, edge.Offset, scale, edge.Loop && edge.Points.size() >= 3, true);
		}
		return out;
	}

	bool Drag(Entity entity, Handle& handle, glm::vec2 point)
	{
		const glm::vec2 scale = ScaleOf(entity);
		if (scale.x < 1e-5f || scale.y < 1e-5f)
			return false;

		switch (handle.Collider)
		{
			case Shape::Box:
			{
				auto& box = entity.GetComponent<BoxCollider2DComponent>();
				if (handle.Type == Kind::Center)
					box.Offset = point;
				else if (handle.Type == Kind::Left || handle.Type == Kind::Right)
					DragSide(box.Size.x, box.Offset.x, scale.x, handle.Type == Kind::Right ? 1.0f : -1.0f, point.x);
				else
					DragSide(box.Size.y, box.Offset.y, scale.y, handle.Type == Kind::Top ? 1.0f : -1.0f, point.y);
				return true;
			}
			case Shape::Circle:
			{
				auto& circle = entity.GetComponent<CircleCollider2DComponent>();
				if (handle.Type == Kind::Center)
					circle.Offset = point;
				else
					circle.Radius = std::max(glm::length(point - circle.Offset), kMinSize) / scale.x;
				return true;
			}
			case Shape::Capsule:
			{
				auto& capsule = entity.GetComponent<CapsuleCollider2DComponent>();
				const bool vertical = capsule.CapsuleDirection == CapsuleCollider2DComponent::Direction::Vertical;
				const float across = vertical ? scale.x : scale.y, along = vertical ? scale.y : scale.x;
				const glm::vec2 delta = point - capsule.Offset;
				if (handle.Type == Kind::Center)
					capsule.Offset = point;
				else if (handle.Type == Kind::Radius)
					capsule.Radius = std::max(std::abs(vertical ? delta.x : delta.y), kMinSize) / across;
				else
					capsule.Height = std::max(2.0f * std::abs(vertical ? delta.y : delta.x), 2.0f * capsule.Radius * across) / along;
				return true;
			}
			case Shape::Polygon:
			{
				auto& polygon = entity.GetComponent<PolygonCollider2DComponent>();
				return DragPoint(polygon.Points, handle, (point - polygon.Offset) / scale, PolygonCollider2DComponent::MaxPoints);
			}
			case Shape::Edge:
			{
				auto& edge = entity.GetComponent<EdgeCollider2DComponent>();
				return DragPoint(edge.Points, handle, (point - edge.Offset) / scale, std::numeric_limits<size_t>::max());
			}
		}
		return false;
	}

	bool Remove(Entity entity, const Handle& handle)
	{
		if (handle.Type != Kind::Point || (handle.Collider != Shape::Polygon && handle.Collider != Shape::Edge))
			return false;
		const bool polygon = handle.Collider == Shape::Polygon;
		auto& points = polygon ? entity.GetComponent<PolygonCollider2DComponent>().Points : entity.GetComponent<EdgeCollider2DComponent>().Points;
		if (points.size() <= (polygon ? 3u : 2u) || handle.Index < 0 || handle.Index >= static_cast<int32_t>(points.size()))
			return false;
		points.erase(points.begin() + handle.Index);
		return true;
	}
}
