#!/usr/bin/env python3
"""Optional developer tools: detect them, and install the ones the user says yes to.

    python scripts/DevTools.py            ask about every missing tool
    python scripts/DevTools.py --check    only report what is installed
    scripts/Linux-Setup.sh                the same, on Linux

Setup.bat runs this after generating the projects. None of these tools are needed to build the
engine or to make games with it; they are for people working on the engine's performance and
rendering. Nothing is installed without a "y", and nothing is asked when stdin is not a terminal.

Portable tools go to bin/tools/<name>-<version>/ (git-ignored). Tools that only ship as an
installer (Nsight Graphics) install system-wide through that installer, which shows its own
license. Every download is verified before use where the vendor publishes something to verify
against; where it does not, the script says so before asking.

Standard library only, so it also runs on a machine without the setup scripts' pip packages.
"""

import argparse
import glob
import hashlib
import http.client
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOOLS_DIR = os.path.join(ROOT, "bin", "tools")
WINDOWS = sys.platform == "win32"

# --- pins ---------------------------------------------------------------------
# Tracy's tools must match the client the engine is built with, so the version is read from the
# vendored source. A new version needs its release hash added here.
TRACY_VERSION_HEADER = os.path.join(ROOT, "Core", "vendor", "tracy", "tracy", "public", "common", "TracyVersion.hpp")
TRACY_SOURCE = os.path.join(ROOT, "Core", "vendor", "tracy", "tracy")
TRACY_WINDOWS_SHA256 = {
    "0.13.1": "ee6db1a7e71a12deb5973a8dbfdf9f36d3635bec0e0b31b1cc74f28de7dac4c9",
}

RENDERDOC_VERSION = "1.47"
RENDERDOC_BASE = f"https://renderdoc.org/stable/{RENDERDOC_VERSION}"
RENDERDOC_KEY_URL = "https://renderdoc.org/baldurk-pubkey.asc"
RENDERDOC_KEY_FINGERPRINT = "1B039DB9A4718A2D699DE031AC612C3120C34695"

NSIGHT_VERSION = "2026.4.1"
NSIGHT_BUILD = "26327"
NSIGHT_BASE = ("https://developer.nvidia.com/downloads/assets/tools/secure/nsight-graphics/"
               + NSIGHT_VERSION.replace(".", "_"))


class ToolError(Exception):
    pass


# --- helpers ------------------------------------------------------------------
def interactive():
    return sys.stdin is not None and sys.stdin.isatty()


def ask(question):
    """Yes only on an explicit y; anything else, end of input included, is no."""
    try:
        reply = input(f"{question} [y/N]: ")
    except (EOFError, KeyboardInterrupt):
        print()
        return False
    return reply.strip().lower() in ("y", "yes")


def download(url, path):
    print(f"  downloading {url}")
    request = urllib.request.Request(url, headers={"User-Agent": "lux-setup"})
    try:
        with urllib.request.urlopen(request, timeout=60) as response, open(path, "wb") as handle:
            shutil.copyfileobj(response, handle, 1 << 20)
    except (OSError, http.client.HTTPException) as error:
        raise ToolError(f"download failed: {error}")


def sha256_of(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def find_gpg():
    found = shutil.which("gpg")
    if found:
        return found
    git = shutil.which("git")
    if WINDOWS and git:
        # Git for Windows ships gpg next to its shell tools.
        candidate = os.path.join(os.path.dirname(os.path.dirname(git)), "usr", "bin", "gpg.exe")
        if os.path.isfile(candidate):
            return candidate
    return None


def verify_gpg_signature(work_dir, data_name, signature_name, key_name, fingerprint):
    """Check a detached signature against one pinned key, in a throw-away keyring. All names are
    relative to work_dir: Git for Windows' gpg does not read C:\\ paths as absolute."""
    gpg = find_gpg()
    if not gpg:
        raise ToolError("gpg was not found, so the download cannot be verified. Install GnuPG and retry.")
    os.makedirs(os.path.join(work_dir, "gnupg"), mode=0o700, exist_ok=True)
    base = [gpg, "--homedir", "gnupg", "--batch", "--no-autostart"]
    subprocess.run(base + ["--import", key_name], cwd=work_dir, capture_output=True)
    result = subprocess.run(base + ["--status-fd", "1", "--verify", signature_name, data_name],
                            cwd=work_dir, capture_output=True, text=True)
    signers = [line.split() for line in result.stdout.splitlines() if line.startswith("[GNUPG:] VALIDSIG ")]
    # VALIDSIG carries the signing (sub)key first and the primary key's fingerprint last.
    if result.returncode != 0 or not any(fingerprint in (parts[2], parts[-1]) for parts in signers):
        raise ToolError("signature verification failed; the file was not used.")


def verify_authenticode(path, publisher):
    script = ("$s = Get-AuthenticodeSignature -LiteralPath $env:LUX_VERIFY_PATH; "
              "\"$($s.Status)|$($s.SignerCertificate.Subject)\"")
    result = subprocess.run(["powershell", "-NoProfile", "-NonInteractive", "-Command", script],
                            env={**os.environ, "LUX_VERIFY_PATH": os.path.abspath(path)},
                            capture_output=True, text=True)
    status, _, subject = result.stdout.strip().partition("|")
    if status != "Valid" or publisher not in subject:
        raise ToolError(f"Authenticode check failed (status '{status}', signer '{subject}'); the file was not used.")


def safe_extract(archive, destination):
    """Unpack into an empty folder, refusing entries that would land outside it."""
    if archive.endswith(".zip"):
        with zipfile.ZipFile(archive) as bundle:
            bundle.extractall(destination)  # zipfile drops drive letters and ".." itself
        return
    with tarfile.open(archive) as bundle:
        root = os.path.realpath(destination)
        for member in bundle.getmembers():
            target = os.path.realpath(os.path.join(destination, member.name))
            if os.path.commonpath([root, target]) != root:
                raise ToolError(f"archive entry escapes its folder: {member.name}")
        if hasattr(tarfile, "data_filter"):
            bundle.extractall(destination, filter="data")
        else:
            bundle.extractall(destination)


def install_archive(archive, destination):
    """Extract an archive to `destination`, dropping a single top-level folder if it has one. The
    folder appears only once it is complete."""
    parent = os.path.dirname(destination)
    os.makedirs(parent, exist_ok=True)
    staging = tempfile.mkdtemp(prefix=".unpack-", dir=parent)
    try:
        safe_extract(archive, staging)
        entries = os.listdir(staging)
        source = staging
        if len(entries) == 1 and os.path.isdir(os.path.join(staging, entries[0])):
            source = os.path.join(staging, entries[0])
        if os.path.exists(destination):
            raise ToolError(f"{destination} already exists; remove it to reinstall.")
        os.rename(source, destination)
    finally:
        shutil.rmtree(staging, ignore_errors=True)


def first_file(*patterns):
    for pattern in patterns:
        matches = sorted(glob.glob(pattern))
        if matches:
            return matches[-1]
    return None


def has_nvidia_gpu():
    if shutil.which("nvidia-smi"):
        return True
    if WINDOWS:
        return os.path.isfile(os.path.join(os.environ.get("SystemRoot", r"C:\Windows"), "System32", "nvapi64.dll"))
    return os.path.isdir("/proc/driver/nvidia")


# --- Tracy --------------------------------------------------------------------
def tracy_version():
    try:
        with open(TRACY_VERSION_HEADER, encoding="utf-8") as handle:
            text = handle.read()
    except OSError:
        return None
    parts = [re.search(rf"{name}\s*=\s*(\d+)", text) for name in ("Major", "Minor", "Patch")]
    return ".".join(match.group(1) for match in parts) if all(parts) else None


def tracy_dir():
    return os.path.join(TOOLS_DIR, f"tracy-{tracy_version()}")


def detect_tracy():
    suffix = ".exe" if WINDOWS else ""
    needed = [os.path.join(tracy_dir(), name + suffix) for name in ("tracy-capture", "tracy-csvexport")]
    return tracy_dir() if all(os.path.isfile(path) for path in needed) else None


def install_tracy():
    version = tracy_version()
    if WINDOWS:
        expected = TRACY_WINDOWS_SHA256.get(version)
        if not expected:
            raise ToolError(f"no pinned hash for Tracy {version}; add it to TRACY_WINDOWS_SHA256 in scripts/DevTools.py.")
        with tempfile.TemporaryDirectory() as work:
            archive = os.path.join(work, f"windows-{version}.zip")
            download(f"https://github.com/wolfpld/tracy/releases/download/v{version}/windows-{version}.zip", archive)
            actual = sha256_of(archive)
            if actual != expected:
                raise ToolError(f"checksum mismatch (expected {expected}, got {actual}); the file was not used.")
            install_archive(archive, tracy_dir())
        return
    build_tracy_linux()


def build_tracy_linux():
    """Tracy publishes no Linux binaries, so build them from the vendored source."""
    if not shutil.which("cmake"):
        raise ToolError("cmake is needed to build Tracy (Arch: sudo pacman -S cmake).")
    build_root = os.path.join(TOOLS_DIR, "tracy-build")
    env = {**os.environ, "CPM_SOURCE_CACHE": os.path.join(build_root, "cpm-cache")}
    os.makedirs(tracy_dir(), exist_ok=True)
    targets = ["capture", "csvexport"]
    if ask("  Also build the profiler window? It takes longer and needs desktop development packages"):
        targets.append("profiler")
    for target in targets:
        build = os.path.join(build_root, target)
        name = f"tracy-{target}"
        print(f"  building {name}")
        configure = ["cmake", "-S", os.path.join(TRACY_SOURCE, target), "-B", build, "-DCMAKE_BUILD_TYPE=Release"]
        failed = (subprocess.call(configure, env=env) != 0
                  or subprocess.call(["cmake", "--build", build, "--parallel"], env=env) != 0)
        binary = first_file(os.path.join(build, name), os.path.join(build, "**", name))
        if failed or not binary:
            if target == "profiler":
                print("  The profiler window did not build; capture and csvexport are installed.")
                continue
            raise ToolError(f"{name} did not build.")
        shutil.copy2(binary, os.path.join(tracy_dir(), name))


def describe_tracy():
    if WINDOWS:
        return (f"Download windows-{tracy_version()}.zip (about 12 MB) from github.com/wolfpld/tracy, "
                "check its SHA-256 and unpack it into bin/tools.")
    return ("Build it from Core/vendor/tracy into bin/tools. CMake downloads Tracy's dependencies "
            "from GitHub while configuring.")


# --- RenderDoc ----------------------------------------------------------------
def detect_renderdoc():
    name = "qrenderdoc.exe" if WINDOWS else "qrenderdoc"
    override = os.environ.get("RENDERDOC_DIR")
    if override and os.path.isfile(os.path.join(override, name)):
        return os.path.join(override, name)
    local = first_file(os.path.join(TOOLS_DIR, "renderdoc-*", name),
                       os.path.join(TOOLS_DIR, "renderdoc-*", "bin", name))
    if local:
        return local
    if shutil.which(name):
        return shutil.which(name)
    if WINDOWS:
        installed = os.path.join(os.environ.get("ProgramFiles", r"C:\Program Files"), "RenderDoc", name)
        if os.path.isfile(installed):
            return installed
    return None


def renderdoc_archive():
    return f"RenderDoc_{RENDERDOC_VERSION}_64.zip" if WINDOWS else f"renderdoc_{RENDERDOC_VERSION}.tar.gz"


def install_renderdoc():
    if not find_gpg():
        raise ToolError("gpg was not found, so the download cannot be verified. Install GnuPG and retry.")
    name = renderdoc_archive()
    with tempfile.TemporaryDirectory() as work:
        download(f"{RENDERDOC_BASE}/{name}", os.path.join(work, name))
        download(f"{RENDERDOC_BASE}/{name}.sig", os.path.join(work, name + ".sig"))
        download(RENDERDOC_KEY_URL, os.path.join(work, "key.asc"))
        verify_gpg_signature(work, name, name + ".sig", "key.asc", RENDERDOC_KEY_FINGERPRINT)
        install_archive(os.path.join(work, name), os.path.join(TOOLS_DIR, f"renderdoc-{RENDERDOC_VERSION}"))


def describe_renderdoc():
    size = 100 if WINDOWS else 80
    return (f"Download the portable {renderdoc_archive()} (about {size} MB) from renderdoc.org, check its signature "
            "and unpack it into bin/tools.")


# --- Nsight Graphics ----------------------------------------------------------
def detect_nsight():
    if WINDOWS:
        base = os.path.join(os.environ.get("ProgramFiles", r"C:\Program Files"), "NVIDIA Corporation")
        found = sorted(glob.glob(os.path.join(base, "Nsight Graphics *")))
        return found[-1] if found else None
    for name in ("ngfx-ui", "ngfx"):
        if shutil.which(name):
            return shutil.which(name)
    return first_file(os.path.join(TOOLS_DIR, "nsight*", "**", "ngfx-ui"),
                      "/opt/nvidia/nsight-graphics*/**/ngfx-ui",
                      os.path.expanduser("~/nvidia/NVIDIA-Nsight-Graphics-*/**/ngfx-ui"))


def nsight_installer():
    platform, extension = ("windows_x64", "msi") if WINDOWS else ("linux_x64", "run")
    name = f"nvidia_nsight_graphics_{NSIGHT_VERSION}.{NSIGHT_BUILD}-{platform}.{extension}"
    return f"{NSIGHT_BASE}/{platform}/{name}", name


def install_nsight():
    url, name = nsight_installer()
    downloads = os.path.join(TOOLS_DIR, "downloads")
    os.makedirs(downloads, exist_ok=True)
    work = tempfile.mkdtemp(prefix="nsight-", dir=downloads)
    path = os.path.join(work, name)
    try:
        download(url, path)
        if WINDOWS:
            verify_authenticode(path, "NVIDIA Corporation")
            print("  Starting NVIDIA's installer; read and accept its license there.")
            if subprocess.call(["msiexec", "/i", path]) != 0:
                raise ToolError("the installer did not finish.")
        else:
            target = os.path.join(TOOLS_DIR, "nsight")
            print(f"  Starting NVIDIA's installer. When it asks where to install, use:\n    {target}")
            if subprocess.call(["sh", path]) != 0:
                raise ToolError("the installer did not finish.")
    finally:
        shutil.rmtree(work, ignore_errors=True)


def describe_nsight():
    if WINDOWS:
        return ("Download NVIDIA's installer (about 700 MB) from developer.nvidia.com, check that NVIDIA signed it and "
                "run it. It installs system-wide, not into bin/tools.")
    return ("Download NVIDIA's .run installer (about 660 MB) from developer.nvidia.com and run it. NVIDIA publishes no "
            "checksum or signature to verify it with; only HTTPS protects the download.")


# --- registry -----------------------------------------------------------------
# A new tool is one entry here.
TOOLS = [
    {"key": "tracy", "name": "Tracy profiler tools", "use": "CPU/GPU timeline captures of the engine",
     "detect": detect_tracy, "install": install_tracy, "describe": describe_tracy,
     "available": lambda: None if tracy_version() else "the tracy submodule is not checked out"},
    {"key": "renderdoc", "name": "RenderDoc", "use": "frame captures (scripts/Win-RenderDoc.bat, Linux-RenderDoc.sh)",
     "detect": detect_renderdoc, "install": install_renderdoc, "describe": describe_renderdoc,
     "available": lambda: None},
    {"key": "nsight", "name": "Nsight Graphics", "use": "NVIDIA GPU frame and occupancy analysis",
     "detect": detect_nsight, "install": install_nsight, "describe": describe_nsight,
     "available": lambda: None if has_nvidia_gpu() else "no NVIDIA GPU or driver found"},
]


def run(check_only=False):
    """Report every tool and offer the missing ones. A failed install never fails setup."""
    print("\nOptional developer tools (not needed to build the engine or make games)")
    missing = []
    for tool in TOOLS:
        location = tool["detect"]()
        if location:
            print(f"  [installed] {tool['name']}: {location}")
            continue
        reason = tool["available"]()
        if reason:
            print(f"  [skipped]   {tool['name']}: {reason}")
            continue
        print(f"  [missing]   {tool['name']}: {tool['use']}")
        missing.append(tool)

    if check_only or not missing:
        return
    if not interactive():
        print("  Run 'python scripts/DevTools.py' in a terminal to install any of them.")
        return

    for tool in missing:
        print(f"\n{tool['name']}\n  {tool['describe']()}")
        if not ask(f"  Install {tool['name']}?"):
            continue
        try:
            tool["install"]()
        except (ToolError, OSError, zipfile.BadZipFile, tarfile.TarError) as error:
            print(f"  {tool['name']} was not installed: {error}")
            continue
        location = tool["detect"]()
        print(f"  {tool['name']}: {location}" if location
              else f"  {tool['name']}: installer finished, but it was not found; check where it installed.")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true", help="report only, never ask or install")
    run(check_only=parser.parse_args().check)
    return 0


if __name__ == "__main__":
    sys.exit(main())
