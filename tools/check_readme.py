#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Fails when README.md disagrees with the files it quotes.

Covers only facts a script can verify: tool versions, the release series, the license
and relative links. The feature table is checked by hand (see CLAUDE.md, "README").
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def read(path):
	return (ROOT / path).read_text(encoding="utf-8")


def find(path, pattern):
	match = re.search(pattern, read(path))
	if not match:
		sys.exit(f"check_readme: pattern {pattern!r} no longer matches {path}; update tools/check_readme.py")
	return match.group(1)


def main():
	readme = read("README.md")
	errors = []

	facts = [
		(".NET", f"**{find('ScriptCore/premake5.lua', r'dotnetframework \"net([0-9.]+)\"')}**", "ScriptCore/premake5.lua"),
		("Windows Vulkan SDK", find("scripts/Vulkan.py", r"LUX_INSTALL_VULKAN_VERSION = '([0-9.]+)'"), "scripts/Vulkan.py"),
		("Linux Vulkan SDK", find("scripts/Linux-Build.sh", r"VULKAN_VERSION:-([0-9.]+)\}"), "scripts/Linux-Build.sh"),
		("release series", find("Core/Source/Lux/Core/Version.h", r'#define LUX_VERSION_SERIES "([0-9.]+)"'), "Version.h"),
	]
	for name, value, source in facts:
		if value not in readme:
			errors.append(f"the {name} version in {source} is {value.strip('*')}, which the README does not show")

	if "Apache License" in read("LICENSE") and ("Apache" not in readme or re.search(r"\bGPL\b|img\.shields\.io/github/license", readme)):
		# The shields.io GitHub badge reads the default branch, not the branch being read.
		errors.append("the README must name the Apache license and must not show GPL or GitHub's license badge")

	for target in re.findall(r"\]\(([^)\s]+)\)|<img[^>]*\ssrc=\"([^\"]+)\"", readme):
		link = next(part for part in target if part).split("#")[0]
		if link and "://" not in link and not (ROOT / link).exists():
			errors.append(f"broken link: {link}")

	for error in errors:
		print(f"README.md: {error}", file=sys.stderr)
	if errors:
		return 1
	print("README.md matches the repository.")
	return 0


if __name__ == "__main__":
	sys.exit(main())
