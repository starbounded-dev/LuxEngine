#!/bin/sh
#
# One-shot Linux build: submodules, Vulkan SDK, premake, C# projects, native engine, and the
# sample game's scripts. Safe to re-run; every step is idempotent.
#
#   ./scripts/Linux-Build.sh              # prompts for a configuration
#   ./scripts/Linux-Build.sh release      # non-interactive
#   JOBS=1 ./scripts/Linux-Build.sh dist  # serial build
#
# Extra arguments are forwarded to the first make invocation.

set -e

# Resolve the repo root from this script's own location so the script works from any directory.
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
LUX_DIR=${LUX_DIR:-$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)}
export LUX_DIR
cd "$LUX_DIR"

# The pre-push hook (.githooks/pre-push) keeps the committed engine shader pack in step with the shaders.
git config core.hooksPath .githooks 2>/dev/null || true

if [ -n "${BUILD_CONFIG+set}" ]
	then
		true
	elif [ -n "$1" ]
	then
		case "$1" in
			debug|Debug)     export BUILD_CONFIG=Debug ;;
			debug-as|Debug-AS) export BUILD_CONFIG=Debug-AS ;;
			release|Release) export BUILD_CONFIG=Release ;;
			dist|Dist)       export BUILD_CONFIG=Dist ;;
			*)
				echo "Unknown config: $1"
				echo "Usage: $0 [debug|debug-as|release|dist]"
				exit 1
				;;
		esac
		shift
	else
		echo "Select build configuration:"
		echo "  1) Debug"
		echo "  2) Release"
		echo "  3) Dist"
		echo "  4) Debug-AS (AddressSanitizer)"
		printf "Choice [1-4]: "
		read choice
		case "$choice" in
			1) export BUILD_CONFIG=Debug ;;
			2) export BUILD_CONFIG=Release ;;
			3) export BUILD_CONFIG=Dist ;;
			4) export BUILD_CONFIG=Debug-AS ;;
			*)
				echo "Invalid choice"
				exit 1
				;;
		esac
fi

CONFIG=$(echo "$BUILD_CONFIG" | tr '[:upper:]' '[:lower:]')
JOBS=${JOBS:-$(nproc 2>/dev/null || echo 1)}

# Optional premake feature flags, mirroring scripts/BuildOptions.py's premake-kind options. These
# must be passed to every generation below: premake bakes them into the generated makefiles, so a
# generation that omits them silently produces a build with the feature compiled out (and, against
# already-built objects, a confusing undefined-reference link failure rather than a clear error).
#
#   LUX_PREMAKE_OPTIONS="--no-tracy" ./scripts/Linux-Build.sh release
#
PREMAKE_OPTIONS=${LUX_PREMAKE_OPTIONS:-}
if [ -n "$PREMAKE_OPTIONS" ]; then
	echo "Premake options: $PREMAKE_OPTIONS"
fi

step() { echo; echo "==> $1"; }

# ---------------------------------------------------------------------------
step "Checking prerequisites"

missing=""
for tool in dotnet make clang pkg-config curl tar; do
	command -v "$tool" >/dev/null 2>&1 || missing="$missing $tool"
done
if [ -n "$missing" ]; then
	echo "Missing required tool(s):$missing"
	echo "On Arch: sudo pacman -S --needed dotnet-sdk make clang pkgconf curl tar"
	exit 1
fi

if ! pkg-config --exists gtk+-3.0; then
	echo "gtk+-3.0 development files not found (needed by NFD-Extended for file dialogs)."
	echo "On Arch: sudo pacman -S --needed gtk3"
	exit 1
fi

# ---------------------------------------------------------------------------
step "Syncing submodules"

if [ -d .git ] && command -v git >/dev/null 2>&1; then
	git submodule update --init --recursive
else
	echo "Not a git checkout - skipping."
fi

VULKAN_VERSION=${VULKAN_VERSION:-1.4.335.0}
VENDORED_VULKAN_SDK="$LUX_DIR/Core/vendor/VulkanSDK/x86_64"

if [ -n "${VULKAN_SDK+set}" ]
	then
		true
	else
		export VULKAN_SDK="$VENDORED_VULKAN_SDK"
fi

if [ ! -d "$VULKAN_SDK" ]; then
	if [ "$VULKAN_SDK" != "$VENDORED_VULKAN_SDK" ]; then
		echo "Vulkan SDK not found at: $VULKAN_SDK"
		echo "VULKAN_SDK was set explicitly - fix the path, or unset it to use the vendored SDK."
		exit 1
	fi

	echo "No vendored Vulkan SDK found - downloading $VULKAN_VERSION"
	vk_tmp=$(mktemp -d)
	vk_url="https://sdk.lunarg.com/sdk/download/$VULKAN_VERSION/linux/vulkansdk-linux-x86_64-$VULKAN_VERSION.tar.xz"

	if ! curl -sSL --retry 3 --max-time 900 -o "$vk_tmp/vulkansdk.tar.xz" "$vk_url"; then
		echo "Failed to download Vulkan SDK from: $vk_url"
		rm -rf "$vk_tmp"
		exit 1
	fi

	# Extract into the isolated tmp dir, not straight into Core/vendor: if Core/vendor/VulkanSDK
	# already exists (even as unrelated leftover cruft), `mv` treats it as a move-into rather
	# than a rename, silently nesting the SDK one level too deep.
	tar -xJf "$vk_tmp/vulkansdk.tar.xz" -C "$vk_tmp"
	mkdir -p "$(dirname "$VULKAN_SDK")"
	rm -rf "$VULKAN_SDK"
	mv "$vk_tmp/$VULKAN_VERSION/x86_64" "$VULKAN_SDK"
	rm -rf "$vk_tmp"
	echo "Installed Vulkan SDK $VULKAN_VERSION to $VULKAN_SDK"
fi

# ---------------------------------------------------------------------------
step "Locating premake5"

# Only the Windows binary (vendor/bin/premake5.exe) is committed, and the repo gitignores any
# file named "premake5" - so a clean checkout has no Linux premake at all. Fetch a pinned build
# on first run and verify it, rather than depending on whatever happens to be on the machine.
PREMAKE_VERSION=5.0.0-beta4
PREMAKE_SHA256=4356ab7cdec6085183d68fb240089376eacdc2fb751ffbd8063d797ae43abeb3

if [ -x "$LUX_DIR/premake5" ]; then
	PREMAKE="$LUX_DIR/premake5"
	echo "Using $PREMAKE"
elif [ -x "$LUX_DIR/vendor/bin/premake5" ]; then
	PREMAKE="$LUX_DIR/vendor/bin/premake5"
	echo "Using $PREMAKE"
else
	echo "No Linux premake5 found - downloading $PREMAKE_VERSION"
	pm_tmp=$(mktemp -d)
	pm_url="https://github.com/premake/premake-core/releases/download/v$PREMAKE_VERSION/premake-$PREMAKE_VERSION-linux.tar.gz"

	if ! curl -sSL --retry 3 --max-time 180 -o "$pm_tmp/premake.tar.gz" "$pm_url"; then
		echo "Failed to download premake5 from: $pm_url"
		rm -rf "$pm_tmp"
		exit 1
	fi

	tar xzf "$pm_tmp/premake.tar.gz" -C "$pm_tmp" premake5
	pm_sha=$(sha256sum "$pm_tmp/premake5" | awk '{print $1}')
	if [ "$pm_sha" != "$PREMAKE_SHA256" ]; then
		echo "premake5 checksum mismatch - refusing to use it."
		echo "  expected $PREMAKE_SHA256"
		echo "  actual   $pm_sha"
		rm -rf "$pm_tmp"
		exit 1
	fi

	mkdir -p "$LUX_DIR/vendor/bin"
	mv "$pm_tmp/premake5" "$LUX_DIR/vendor/bin/premake5"
	chmod +x "$LUX_DIR/vendor/bin/premake5"
	rm -rf "$pm_tmp"
	PREMAKE="$LUX_DIR/vendor/bin/premake5"
	echo "Installed $PREMAKE"
fi

# ---------------------------------------------------------------------------
step "Generating C# projects"

# premake's gmake2 C# generator shells out to `csc`, which the .NET SDK does not put on PATH,
# so use the vs2022 action instead - it emits SDK-style .csproj files that `dotnet build`
# consumes on any platform. --os=linux is required: without it os.target() reports "windows"
# and Coral's nethost probe looks for win-* runtime packs and aborts.
# --no-nrd: only the C# projects of this generation are used, and NRD's shader project makes
# premake's vcxproj writer fail when it runs on Linux.
# shellcheck disable=SC2086  # PREMAKE_OPTIONS is a deliberately word-split flag list.
"$PREMAKE" --os=linux --no-nrd $PREMAKE_OPTIONS vs2022

# ---------------------------------------------------------------------------
step "Building managed assemblies ($BUILD_CONFIG)"

# Coral.Managed is the C# host assembly; ScriptCore is the scripting API that games reference.
dotnet build -c Release --property WarningLevel=0 \
	Core/vendor/Coral/Coral.Managed/Coral.Managed-Static.csproj -o Editor/DotNet
dotnet build -c "$BUILD_CONFIG" --property WarningLevel=0 ScriptCore/ScriptCore.csproj

# Core's postbuild step expects Coral's artifacts here.
mkdir -p Core/vendor/Coral/Build/Release
cp -f Editor/DotNet/Coral.Managed.dll Core/vendor/Coral/Build/Release/
cp -f Editor/DotNet/Coral.Managed.runtimeconfig.json Core/vendor/Coral/Build/Release/ 2>/dev/null || true
cp -f Editor/DotNet/Coral.Managed.deps.json Core/vendor/Coral/Build/Release/ 2>/dev/null || true

# ---------------------------------------------------------------------------
step "Building engine ($BUILD_CONFIG, -j$JOBS)"

# ScriptCore is skipped by the gmake action on Linux (built above via dotnet).
# shellcheck disable=SC2086  # PREMAKE_OPTIONS is a deliberately word-split flag list.
"$PREMAKE" gmake2 --cc=clang $PREMAKE_OPTIONS

# premake's gmake2 writer leaves the target name of a Utility project empty, so the command that
# compiles NRD's shaders is never run and NRD then fails on its missing shader headers. Name one.
if [ -f Core/vendor/NRD/NRD-Shaders.make ] && grep -q "^NRD-Shaders:" Makefile; then
	make -j"$JOBS" config="$CONFIG" NRD-ShaderMake
	make -C Core/vendor/NRD -f NRD-Shaders.make config="$CONFIG" TARGET=compile-shaders
fi

make -j"$JOBS" config="$CONFIG" Dependencies Dependencies/Renderer "$@"

make -j"$JOBS" -C Core -f Makefile config="$CONFIG"
make -j"$JOBS" -C Editor -f Makefile config="$CONFIG"
make -j"$JOBS" -C Watchdog -f Makefile config="$CONFIG"
make -j"$JOBS" -C Lux-Runtime -f Makefile config="$CONFIG"

# Optional CI verification uses the generated Core flags and the just-built Jolt/ImGui libraries.
# Build the actual engine first so sanitizer regression failures still leave native artifacts to inspect.
if [ "${LUX_RUN_AUDIO_TESTS:-0}" = "1" ]; then
	if [ "$CONFIG" != "debug" ] && [ "$CONFIG" != "debug-as" ]; then
		echo "LUX_RUN_AUDIO_TESTS requires Debug or Debug-AS."
		exit 1
	fi
	step "Running Soundwave and full audio regression checks ($BUILD_CONFIG)"
	if [ "$CONFIG" = "debug-as" ]; then
		python3 tests/audio/run_soundwave.py --sanitize-address --output bin/audio-tests/soundwave
	else
		python3 tests/audio/run_soundwave.py --output bin/audio-tests/soundwave
	fi
	python3 tests/audio/run.py --config "$CONFIG" --output bin/audio-tests/full
fi


# ---------------------------------------------------------------------------
# The sample game's scripts are a standalone premake workspace, so the root generation above
# does not cover them. Without this the editor reports "Script project file not found" on a
# fresh clone, because the .csproj is generated output and is not checked in.
SAMPLE_SCRIPTS="$LUX_DIR/Editor/LuxSampleProject/Assets/Scripts"
if [ -f "$SAMPLE_SCRIPTS/premake5.lua" ]; then
	step "Building sample project scripts ($BUILD_CONFIG)"
	# Through sh: a commit made on Windows can drop the executable bit.
	sh "$SAMPLE_SCRIPTS/Linux-GenProjects.sh" >/dev/null
	# C# has no sanitizer build; the sample workspace defines only Debug, Release and Dist.
	SCRIPT_CONFIG=$BUILD_CONFIG
	[ "$BUILD_CONFIG" = "Debug-AS" ] && SCRIPT_CONFIG=Debug
	dotnet build -c "$SCRIPT_CONFIG" --property WarningLevel=0 "$SAMPLE_SCRIPTS/LuxSample.csproj"
fi

# ---------------------------------------------------------------------------
echo
echo "==> Done ($BUILD_CONFIG)"
echo "    Editor:  ./scripts/Linux-Run.sh $CONFIG"
echo "    Runtime: ./scripts/Linux-RunRuntime.sh $CONFIG"
echo "    Optional developer tools (Tracy, RenderDoc, Nsight): ./scripts/Linux-Setup.sh"
