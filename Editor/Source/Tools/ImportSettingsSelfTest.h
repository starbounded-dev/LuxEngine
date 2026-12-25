// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace Lux {

	// Import settings, re-import on a changed file and mesh scale / up axis, on the open project
	// (tests/editor/run_import_settings.py makes a throwaway one). Writes into its Assets folder.
	bool RunImportSettingsSelfTest(const std::filesystem::path& project, std::vector<std::string>& failures);
}
