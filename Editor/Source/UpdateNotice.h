// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include <cstdio>
#include <string>
#include <utility>

// Whether a GitHub release is newer than this editor. Standard library only, so the test compiles it alone.
namespace Lux::UpdateNotice {

	// tag: "v2027.1-a3f9c1d"; publishedAt: "2027-01-05T12:00:00Z"; current: LUX_VERSION; buildDate: __DATE__.
	inline bool IsNewer(const std::string& tag, const std::string& publishedAt, const std::string& current, const std::string& buildDate)
	{
		const size_t digit = tag.find_first_of("0123456789");
		if (digit == std::string::npos)
			return false;
		const std::string version = tag.substr(digit);

		const auto series = [](const std::string& text)
		{
			int year = 0, release = 0;
			std::sscanf(text.c_str(), "%d.%d", &year, &release);
			return std::pair(year, release);
		};
		if (series(version) != series(current))
			return series(version) > series(current);

		// Inside a series only the commit differs, and hashes have no order: compare when each was made.
		// A source build has no commit and is never told.
		if (version == current || version.find('-') == std::string::npos || current.find('-') == std::string::npos)
			return false;

		char monthName[4] = {};
		int day = 0, year = 0;
		if (std::sscanf(buildDate.c_str(), "%3s %d %d", monthName, &day, &year) != 3)
			return false;
		const size_t month = std::string("JanFebMarAprMayJunJulAugSepOctNovDec").find(monthName);
		if (month == std::string::npos)
			return false;
		char built[32];
		std::snprintf(built, sizeof(built), "%04d-%02d-%02d", year, static_cast<int>(month / 3) + 1, day);
		// shortcut: whole days, so an update published the day this build was made is missed; stamp the
		// commit time into BuildVersion.h if same-day hotfixes ever matter.
		return publishedAt.size() >= 10 && publishedAt.substr(0, 10) > built;
	}

}
