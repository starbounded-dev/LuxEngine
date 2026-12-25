// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "UpdateNotice.h"

#include <cstdio>

int main()
{
	int failures = 0;
	const auto check = [&](const char* tag, const char* published, const char* current, bool expected)
	{
		if (Lux::UpdateNotice::IsNewer(tag, published, current, "Jan  5 2027") != expected)
		{
			std::printf("FAIL: %s published %s, running %s\n", tag, published, current);
			failures++;
		}
	};

	check("v2027.2-bbbbbbb", "2027-01-01T00:00:00Z", "2027.1-aaaaaaa", true);  // later series
	check("v2026.1-bbbbbbb", "2027-02-01T00:00:00Z", "2027.1-aaaaaaa", false); // earlier series
	check("v2027.1-bbbbbbb", "2027-01-06T00:00:00Z", "2027.1-aaaaaaa", true);  // later update of this series
	check("v2027.1-bbbbbbb", "2027-01-04T00:00:00Z", "2027.1-aaaaaaa", false); // build newer than the release
	check("v2027.1-aaaaaaa", "2027-01-09T00:00:00Z", "2027.1-aaaaaaa", false); // this very release
	check("v2027.1", "2027-01-09T00:00:00Z", "2027.1-aaaaaaa", false);         // tag without a commit
	check("v2027.1-bbbbbbb", "2027-01-09T00:00:00Z", "2027.1", false);         // source build
	check("v2027.1-bbbbbbb", "", "2027.1-aaaaaaa", false);
	check("latest", "2027-01-09T00:00:00Z", "2027.1-aaaaaaa", false);

	std::printf(failures ? "%d failure(s)\n" : "PASS\n", failures);
	return failures;
}
