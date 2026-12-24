// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

namespace Coral { class ManagedAssembly; }

namespace Lux
{
	// What gameplay scripts reach beyond the basic components: camera projection, mouse movement, duplicating
	// entities, and every setting that crosses as a (property, Vector4) pair, applied to the live physics too.
	class GameplayScriptBindings
	{
	public:
		static void Register(Coral::ManagedAssembly& assembly);
	};
}
