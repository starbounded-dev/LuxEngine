#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Adds the licence texts to a release package and refuses closed-source libraries in it.

    python scripts/ci/PrepareRelease.py <package folder>
"""
import fnmatch
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent
# Not open source, so never in a public package (code signing by SignPath Foundation forbids them too).
CLOSED = ["nvngx*", "*nrd.dll", "libnrd*", "*gfsdk*", "llvm_7_0_1.dll", "discord_partner*", "dxil.dll", "sl.*.dll"]
# Vendored folders whose libraries the package does not hold.
NOT_SHIPPED = {"NvidiaAftermath", "discord_social_sdk", "NRD", "VulkanSDK"}


def main():
	package = Path(sys.argv[1])
	found = [p for p in package.rglob("*") if p.is_file() and any(fnmatch.fnmatch(p.name.lower(), c) for c in CLOSED)]
	if found:
		sys.exit("PrepareRelease: closed-source files in the package: " + ", ".join(str(p) for p in found))

	licenses = package / "Licenses"
	licenses.mkdir(exist_ok=True)
	for name in ("LICENSE", "NOTICE", "PRIVACY.md"):
		shutil.copy2(ROOT / name, package / name)
	for text in (ROOT / "scripts/ci/licenses").iterdir():
		shutil.copy2(text, licenses / text.name)

	vendor = ROOT / "Core/vendor"
	copied = 0
	for pattern in ("*/*", "*/*/*", "*/*/*/*"):
		for path in vendor.glob(pattern):
			relative = path.relative_to(vendor)
			if relative.parts[0] in NOT_SHIPPED or not path.is_file():
				continue
			if not path.name.lower().startswith(("license", "licence", "copying")):
				continue
			shutil.copy2(path, licenses / "-".join(relative.parts))
			copied += 1
	# Far fewer means the submodules are not checked out.
	if copied < 15:
		sys.exit(f"PrepareRelease: only {copied} vendored licence files found")
	print(f"PrepareRelease: {copied} vendored licence files, no closed-source files")


if __name__ == "__main__":
	main()
