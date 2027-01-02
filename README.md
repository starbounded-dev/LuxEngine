# LuxEngine [![License](https://img.shields.io/badge/license-Apache%202.0-blue.svg)](LICENSE) [![Build LuxEngine](https://github.com/starbounded-dev/LuxEngine/actions/workflows/main.yml/badge.svg?branch=dev)](https://github.com/starbounded-dev/LuxEngine/actions/workflows/main.yml)

<img src="Resources/Branding/LuxEngineLogo.png" alt="LuxEngine" title="LuxEngine" width="256">

A C++20, Vulkan-only 3D game engine and editor for **Windows and Linux**. It started from [Hazel](https://github.com/TheCherno/Hazel)'s architecture and has grown well beyond it. It is a solo project, currently in **alpha**: not ready for shipping games.

***

## What works today

✅ works · 🟡 works, with gaps · ❌ not there yet

| | Feature | In short |
|---|---|---|
| ✅ | **Editor** | Docking editor with gizmos, undo, autosave with crash recovery, rebindable shortcuts, a notice when a newer release exists, profiler with Tracy captures that stay light at high frame rates, content browser with safe rename and delete, and built-in code editor |
| ✅ | **3D rendering** | PBR materials, [atmospheric sunlight](docs/Editor/Surface-lighting.md), soft sun and spot-light shadows, HDR sky, fog and bloom; automatic mesh LODs; draw distances for meshes, lights, decals and particles; [2× or 4× visibility MSAA](docs/Editor/Surface-lighting.md#visibility-msaa), supersampling and upscaling with sharpening for slower PCs; distant skeletal animations can update less often |
| 🟡 | **Volumetric clouds** | Placeable clouds and sky-wide cloud layers, editable from the inspector and C#. The path tracer draws them too |
| 🟡 | **Volumetric fog and weather** | Fog with sun shafts and lit by lamps, placed fog volumes, ground mist, rain fog, lightning, rainbows. See [Fog](docs/Editor/Fog.md) |
| 🟡 | **Terrain and generated worlds** | Sculpted and painted terrain with collision; painted layers blend by height where a surface map is set. 10 km worlds from a seed with forests, lakes, rivers, roads and caves, shaped further by a node graph. Distant ground and forest are drawn coarser and load over a few seconds |
| 🟡 | **Water** | Lakes, seas and rivers with waves, reflections, refraction, foam, caustics, an underwater view and floating bodies. See [Water](docs/Editor/Water.md) |
| 🟡 | **Procedural trees** | Aspen, tupelo, willow, oak and spruce grown from a seed, with levels of detail. See [Trees](docs/Editor/Trees.md) |
| 🟡 | **Environment tools** | One panel for weather and sky, and brushes that paint grass, meshes, rivers and mist. See [Environment](docs/Editor/Environment.md) |
| ✅ | **Reflection probes and decals** | Box probes baked in the editor, materials projected onto surfaces |
| ✅ | **Lighting and ray tracing** | Global illumination, lightmaps, path tracer with optional DLSS Ray Reconstruction denoising and upscaling (NVIDIA). Ray tracing needs a GPU that supports it |
| ✅ | **3D physics** | Rigid bodies, colliders, joints and a character controller |
| ✅ | **Game UI** | Menus and HUDs, keyboard and gamepad. Screen space only |
| 🟡 | **C# scripting** | Hot reload and most of the common API, with rebindable input actions and save games |
| 🟡 | **Audio** | 3D sound (distance, direction, Doppler, headphones), sound editor, mixer, acoustics, music and dialogue. Not verified on native Linux |
| 🟡 | **Localization** | String tables for the game's text in several languages (European, Greek and Cyrillic scripts). Not verified on native Linux |
| 🟡 | **Animation** | Skeletal clips, state graphs with blend spaces and masked layers, footstep events. No IK or retargeting yet. Not verified on native Linux |
| 🟡 | **Particles** | GPU particles with physics against colliders, lit 3D mesh particles (also path traced) and a node graph (math and noise); 2D on the CPU or GPU; trails; controlled from C# |
| 🟡 | **2D** | Sprites (with flip), animation, tilemaps, 2D physics, draggable collider handles and drag-and-drop from the Content Browser. No 2D lighting yet |
| ✅ | **Assets** | BC7/BC5 texture compression, per-asset import settings, re-import when a file changes |
| 🟡 | **Game export** | One folder to ship, no compiler needed. Players can set fullscreen, resolution, VSync, frame limit and quality. Icon and splash screen are Windows only |
| ❌ | **Networking, AI navigation** | |

The [editor manual](docs/Editor/README.md) has the details.

### Node Canvas

The Node Canvas is the shared node editor for everything built from graphs, not only materials.

- **Today:** material graphs, with math, noise and texture nodes (a material can be fully procedural, with no texture file), and animation state machines.
- **Planned:** scripting with blocks, more animation tools, and procedural 3D models and textures made from math alone, with math nodes like Blender's. None of this is built yet.

***

## Platforms

| Platform | Status |
|---|---|
| **Windows 10/11 x64** | Supported. Visual Studio 2022 or 2026 |
| **Linux x64** | Supported. Built in CI on Ubuntu 26.04, developed daily on Arch |
| macOS | Not supported. No Metal or MoltenVK backend, no plan today |
| Consoles / mobile | Not planned |

Vulkan is the only graphics backend. You need a driver that supports Vulkan 1.3 or newer.

**Minimum spec, for the editor and exported games:** a 64-bit x86 CPU with AVX2, BMI1, LZCNT, POPCNT and F16C (Intel Haswell or AMD Excavator and newer); a GPU with Vulkan 1.3, BC texture compression and anisotropic filtering. Ray tracing is optional and needs a GPU that supports it. An unsupported GPU or driver gets a dialog at start-up. Only tested on NVIDIA; AMD and Intel GPUs are untested.

***

## Download

Each night with new changes on `dev`, an alpha build for Windows and Linux is published on the [Releases page](https://github.com/starbounded-dev/LuxEngine/releases). Each zip holds the editor, its resources, the .NET runtime host and the sample games. Windows also has `LuxEngine-Setup-<version>.exe`, a per-user installer with a Start menu entry, an uninstaller and `.luxproj` double-click; it is not signed yet, so SmartScreen warns (see the [code signing policy](#code-signing-policy)). Building your own C# scripts needs the .NET 10 SDK.

**Versions**

- **2026.1** is the current series, in alpha. A build is named `2026.1-<commit>`.
- **2027.1** comes out *during* 2027 and is the release for that year. **2027.2** follows, then **2028.1**.
- Alpha builds can change the API at any time. Only the 10 newest are kept.

***

## Compatibility

Versions are `YYYY.N`: the year and the release series. From the 2027.1 release on, updates inside a series do not break the C# API or the project, scene, prefab, material and asset files, so a game made with a 2027.1 release keeps working with every later 2027.1 update. Breaking changes wait for the next series. Each release's notes on the Releases page list what changed. The nightly alpha builds make no such promise. How releases are made: [docs/RELEASING.md](docs/RELEASING.md).

***

## Build from source

```bash
git clone --recursive https://github.com/starbounded-dev/LuxEngine
cd LuxEngine

# Linux
./scripts/Linux-Build.sh release
./scripts/Linux-Run.sh release

# Windows, then open Lux.sln (VS2022) or Lux.slnx (VS2026) and run Editor
scripts\Setup.bat
```

Cloned without `--recursive`? Run `git submodule update --init --recursive`.

### Required SDKs

| SDK | Version | Notes |
|---|---|---|
| [**Vulkan SDK**](https://vulkan.lunarg.com/) | 1.4 | The Windows setup installs 1.4.341.1 if you have no 1.4 SDK. The Linux script and CI use 1.4.335.0. Debug builds on Windows need the SDK's shader debug libraries |
| [**.NET SDK**](https://dotnet.microsoft.com/download) | **10.0** | For C# scripting |

### Windows

You need **Visual Studio 2022** or **2026** (Desktop development with C++; 2026 needs the v145 toolset) and **Python 3.9+** on PATH.

`scripts\Setup.bat` asks for your options, checks the SDKs, fetches submodules and generates the solution. To regenerate later:

```bat
scripts\Win-GenProjects.bat --last
```

To build from the command line (`/restore` is required for the C# projects):

```bat
MSBuild Lux.sln /restore /m /p:Configuration=Release /p:Platform="Mixed Platforms"
```

### Linux

Install the packages for your distro:

<details>
<summary><b>Arch / Manjaro / EndeavourOS</b></summary>

```bash
sudo pacman -S --needed base-devel clang make pkgconf curl tar git \
    gtk3 libx11 libxrandr libxinerama libxcursor libxi \
    libxkbcommon wayland wayland-protocols \
    elfutils libunwind onetbb zlib \
    vulkan-icd-loader
# .NET 10 SDK:
sudo pacman -S --needed dotnet-sdk
# GPU driver (pick yours):
sudo pacman -S --needed vulkan-radeon      # AMD
sudo pacman -S --needed vulkan-intel       # Intel
sudo pacman -S --needed nvidia-utils       # NVIDIA
```
</details>

<details>
<summary><b>Debian / Ubuntu / Pop!_OS / Mint</b> (this is the CI configuration)</summary>

> CI runs on Ubuntu 26.04.

```bash
sudo apt-get update
sudo apt-get install -y --no-install-recommends \
    clang llvm make pkg-config git curl \
    libgtk-3-dev \
    libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev \
    libxkbcommon-dev libwayland-dev libwayland-bin wayland-protocols \
    libdw-dev libunwind-dev libtbb-dev zlib1g-dev \
    mesa-vulkan-drivers
# .NET 10 SDK (if your release does not package it, use the dotnet-install route below):
sudo apt-get install -y dotnet-sdk-10.0
```

For the `dist` configuration (LTO), make sure an unversioned `llvm-ar` resolves — Ubuntu ships it version-suffixed and premake's clang toolset invokes the plain name:

```bash
sudo ln -sf "$(ls -1 /usr/bin/llvm-ar-* | sort -V | tail -1)" /usr/bin/llvm-ar
```
</details>

<details>
<summary><b>Fedora / RHEL / Nobara</b> (package names verified, not build-tested)</summary>

```bash
sudo dnf install -y clang llvm make pkgconf-pkg-config git curl \
    gtk3-devel \
    libX11-devel libXrandr-devel libXinerama-devel libXcursor-devel libXi-devel \
    libxkbcommon-devel wayland-devel wayland-protocols-devel \
    elfutils-devel libunwind-devel tbb-devel zlib-ng-compat-devel \
    vulkan-loader mesa-vulkan-drivers dotnet-sdk-10.0
```

`zlib-ng-compat-devel` is the zlib development package on current Fedora — plain `zlib-devel`
no longer exists since the switch to zlib-ng.
</details>

<details>
<summary><b>openSUSE Tumbleweed</b> (package names verified, not build-tested)</summary>

```bash
sudo zypper install -y clang llvm make pkgconf-pkg-config git curl \
    gtk3-devel libX11-devel libXrandr-devel libXinerama-devel libXcursor-devel libXi-devel \
    libxkbcommon-devel wayland-devel wayland-protocols-devel \
    libdw-devel libunwind-devel tbb-devel zlib-devel \
    libvulkan1
# GPU driver (pick yours):
sudo zypper install -y libvulkan_radeon      # AMD
sudo zypper install -y libvulkan_intel       # Intel
```

> **Install the .NET 10 SDK on openSUSE** from Microsoft's repository or with the `dotnet-install`
> script (the distro repositories may not carry it):
>
> ```bash
> curl -sSL https://dot.net/v1/dotnet-install.sh | bash -s -- --channel 10.0
> export PATH="$HOME/.dotnet:$PATH"
> ```
</details>

Then `./scripts/Linux-Build.sh release`. It checks prerequisites, downloads the Vulkan SDK and premake if needed, and builds everything. `JOBS=4` limits parallelism, and `LUX_PREMAKE_OPTIONS="--no-tracy"` passes extra flags.

<details>
<summary><b>Manual build and premake options</b></summary>

```bash
./premake5 gmake2 --cc=clang
make -j$(nproc) config=release Editor
make help
```

| Flag | Effect |
|---|---|
| `--no-tracy` | Build without Tracy profiling |
| `--no-aftermath` | Build without the Nvidia GPU crash tracker |
| `--discord` | Enable the Discord Social SDK (needs `Core/vendor/discord_social_sdk/`) |

Re-run premake after adding or removing a source file, and pass the same flags every time.

</details>

### Build configurations

| Config | Use |
|---|---|
| `debug` | Assertions and Vulkan validation |
| `debug-as` | AddressSanitizer (Windows only) |
| `release` | Optimized, for daily work. Needs a CPU with AVX2 |
| `dist` | Fully optimized shipping build |

Binaries land in `bin/<Config>-<os>-x86_64/<Project>/`. On Windows, outside Visual Studio, run `Editor.exe` from the `Editor/` folder. On Linux, use the `scripts/Linux-Run*.sh` scripts. `Linux-RenderDoc.sh` and `Win-RenderDoc.bat` open the editor in RenderDoc.

***

## Packaging

On Linux, AppImages are built with:

```bash
./packaging/linux/build-appimage.sh release editor    # LuxEditor.AppImage
./packaging/linux/build-appimage.sh release runtime   # LuxRuntime.AppImage
```

On Windows, use the installer or the zip from the Releases page.

***

## Troubleshooting

| Problem | Fix |
|---|---|
| `hostfxr` or runtime not found | Install the .NET 10 SDK (8 and 9 are not enough) |
| Undefined or unresolved symbols after changing files or flags | Regenerate the projects with the same flags, then rebuild |
| `error NETSDK1004` | Run MSBuild with `/restore` |
| `gtk+-3.0 development files not found` | Install the GTK3 development package |
| `llvm-ar: not found` in a `dist` build | Symlink the versioned binary (see the Debian/Ubuntu packages) |
| "Script project file not found" | Re-run `Linux-Build.sh`, or the `*-GenProjects` script in `Editor/LuxSampleProject/Assets/Scripts/` |

***

## Repository layout

```
Core/          Engine library (C++), with vendored dependencies in vendor/
ScriptCore/    C# scripting API
Editor/        Editor application, sample project and sample games
Lux-Runtime/   Standalone game player
Watchdog/      Crash watchdog
scripts/       Setup, build and run scripts
packaging/     Linux AppImage packaging
tests/         Regression suites (run_local.py, and one folder per area)
tools/         API docs generator, profiling and sample tools
docs/          Editor manual and design plans
specs/         Feature specs
```

Dependencies are declared in one place, [`Dependencies.lua`](Dependencies.lua).

***

## Roadmap

The next release is **2027.1**. The main work before it:

- Try the new features by hand and on Linux
- Exported games: icon and splash screen on Linux, better protection
- Windows packaging, asset streaming, and testing on AMD and Intel GPUs

See the [project board](https://github.com/orgs/starbounded-dev/projects/3) and the [issues](https://github.com/starbounded-dev/LuxEngine/issues).

***

## Code signing policy

Releases are not signed yet. The team, the signing rules and what is planned are in the [code signing policy](CODE_SIGNING_POLICY.md). What the editor sends over the network is in the [privacy policy](PRIVACY.md).

***

## License

LuxEngine is licensed under the **[Apache License 2.0](LICENSE)**. Third-party components and the Hazel lineage are credited in [NOTICE](NOTICE). The license covers LuxEngine's own code: if you distribute builds, meeting NVIDIA's terms for the Aftermath libraries in this repository is up to you. Release packages do not include them.
