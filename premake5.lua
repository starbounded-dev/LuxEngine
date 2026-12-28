include "./vendor/premake_customization/solution_items.lua"

-- Opt-in integrations. These stay out of the build entirely unless requested, so
-- the default build never depends on an SDK that isn't checked out.
newoption {
	trigger = "discord",
	description = "Enable the Discord Social SDK integration (requires Core/vendor/discord_social_sdk)"
}

newoption {
	trigger = "no-tracy",
	description = "Build without Tracy profiler instrumentation"
}

newoption {
	trigger = "no-aftermath",
	description = "Build without the Nvidia Aftermath GPU crash tracker"
}

include "Dependencies.lua"

-- NVIDIA NRD denoiser: the submodule Core/vendor/NRD (fork sheazywi/NRD, branch "lux", NRD v4.17.3
-- with a premake5.lua). It builds NRD.dll / libNRD.so, which the engine loads at run time (NrdSdk.h).
-- Skipped when the submodule is not checked out or with --no-nrd; the engine then runs without NRD.
newoption {
	trigger = "no-nrd",
	description = "Build without the NVIDIA NRD denoiser (Core/vendor/NRD)"
}

LuxNrdSdk = path.getabsolute("Core/vendor/NRD")
if _OPTIONS["no-nrd"] or not os.isfile(path.join(LuxNrdSdk, "Integration/NRDIntegration.hpp")) then
	LuxNrdSdk = nil
else
	-- The NVIDIA sample targets NRI 179. Lux's NRI 181 renamed the buffer
	-- usage and changed GraphicsAPI from sequential values to bit flags.
	local source = io.readfile(path.join(LuxNrdSdk, "Integration/NRDIntegration.hpp"))
	for _, change in ipairs({
		{ "nri::BufferUsageBits::CONSTANT_BUFFER", "nri::BufferUsageBits::CONSTANT" },
		{ "(&nrdPipelineDesc.computeShaderDXBC)[std::max((int32_t)deviceDesc.graphicsAPI - 1, 0)]", "nrdPipelineDesc.computeShaderSPIRV" },
	}) do
		local first, last = source:find(change[1], 1, true)
		if not first then
			error("Unsupported NRD integration header. Core/vendor/NRD must be NRD v4.17.3 (branch lux).")
		end
		source = source:sub(1, first - 1) .. change[2] .. source:sub(last + 1)
	end
	LuxNrdIntegration = path.getabsolute("bin-int/NRD")
	os.mkdir(LuxNrdIntegration)
	local target = path.join(LuxNrdIntegration, "LuxNRDIntegration.hpp")
	local generated = "// This software contains source code provided by NVIDIA Corporation.\n" .. source
	if not os.isfile(target) or io.readfile(target) ~= generated then
		io.writefile(target, generated)
	end
end

-- Copies the built NRD library and its license next to the executable. Called from a project scope.
function StageNrdSdk()
	if not LuxNrdSdk then
		return
	end
	local binary = os.target() == "windows" and "NRD.dll" or "libNRD.so"
	local built = LuxNrdSdk .. "/bin/" .. outputdir .. "/NRD/" .. binary
	dependson { "NRD" }
	filter "configurations:not Dist"
		postbuildcommands {
			'{COPYFILE} "' .. built .. '" "%{cfg.targetdir}/' .. binary .. '"',
			'{COPYFILE} "' .. path.join(LuxNrdSdk, "LICENSE.txt") .. '" "%{cfg.targetdir}/NRD-LICENSE.txt"',
		}
	filter {}
end

local dlssSdk = os.getenv("LUX_DLSS_SDK")
if dlssSdk and os.target() == "windows" then
	LuxDlssSdk = path.getabsolute(dlssSdk)
	if not os.isfile(path.join(LuxDlssSdk, "include/nvsdk_ngx_helpers_dlssd_vk.h")) or
		not os.isfile(path.join(LuxDlssSdk, "lib/Windows_x86_64/rel/nvngx_dlssd.dll")) then
		error("LUX_DLSS_SDK must point to the NVIDIA DLSS 310.9.1 SDK with the Windows Ray Reconstruction library")
	end
end

function StageDlssSdk()
	if not LuxDlssSdk then
		return
	end
	filter { "system:windows", "configurations:Release" }
		links { path.join(LuxDlssSdk, "lib/Windows_x86_64/x64/nvsdk_ngx_d.lib") }
	filter { "system:windows", "configurations:Debug or Debug-AS" }
		links { path.join(LuxDlssSdk, "lib/Windows_x86_64/x64/nvsdk_ngx_d_dbg.lib") }
	filter { "system:windows", "configurations:not Dist" }
		postbuildcommands {
			'{COPYFILE} "' .. path.join(LuxDlssSdk, "lib/Windows_x86_64/rel/nvngx_dlssd.dll") .. '" "%{cfg.targetdir}/nvngx_dlssd.dll"',
			'{COPYFILE} "' .. path.join(LuxDlssSdk, "LICENSE.txt") .. '" "%{cfg.targetdir}/DLSS-LICENSE.txt"',
		}
	filter {}
end

workspace "Lux"
	configurations { "Debug", "Debug-AS", "Release", "Dist" }
	startproject "Core"
    conformancemode "On"

	language "C++"
	cppdialect "C++20"
	staticruntime "Off"

	solution_items { ".editorconfig" }

	flags { "MultiProcessorCompile" }

	-- NOTE(Peter): Don't remove this. Please never use Annex K functions ("secure", e.g _s) functions.
	defines {
		"_CRT_SECURE_NO_WARNINGS",
		"NOMINMAX",
		"SPDLOG_USE_STD_FORMAT",
		"_SILENCE_CXX17_CODECVT_HEADER_DEPRECATION_WARNING",

		"LUX_HAS_VULKAN",
		"VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1",
		"IMGUI_DEFINE_MATH_OPERATORS",
		"IMGUI_USE_WCHAR32",
	}

	-- Tracy stays on by default. With "--no-tracy" the defines are omitted, which turns
	-- the vendored Tracy library into a stub and makes Profiler.h compile every
	-- LUX_PROFILE_* macro away - the same path Dist builds already take.
	if not _OPTIONS["no-tracy"] then
		defines {
			"TRACY_ENABLE",
			"TRACY_ON_DEMAND",
			-- Listen on localhost only and do not announce on the network, or Windows Firewall
			-- asks for an administrator the first time each newly built program runs. Remove both
			-- to profile from another machine.
			"TRACY_ONLY_LOCALHOST",
			"TRACY_NO_BROADCAST",
			-- Without invariant TSC (VMs such as the CI runner) Tracy would exit(1) at startup;
			-- this falls back to a lower-resolution clock there and keeps RDTSC everywhere else.
			"TRACY_TIMER_FALLBACK",
		}
	end

	-- Aftermath is already compiled out of Dist builds; this lets the other configs opt out too.
	if _OPTIONS["no-aftermath"] then
		defines { "LUX_DISABLE_AFTERMATH" }
	end

    filter "action:vs*"
        linkoptions { "/ignore:4099" } -- NOTE(Peter): Disable no PDB found warning
        disablewarnings { "4068" } -- Disable "Unknown #pragma mark warning"

	filter "language:C++ or language:C"
		architecture "x86_64"

	filter "configurations:Debug or configurations:Debug-AS"
		optimize "Off"
		symbols "On"

	filter { "system:windows", "configurations:Debug-AS" }	
		sanitize { "Address" }
		flags { "NoRuntimeChecks", "NoIncrementalLink" }

	filter { "system:linux", "configurations:Debug-AS", "language:C++ or language:C" }
		sanitize { "Address" }
		buildoptions { "-fno-omit-frame-pointer" }

	filter "configurations:Release"
		optimize "On"
		symbols "Default"
		defines { "NDEBUG" }

	filter "configurations:Dist"
		optimize "Full"
		symbols "Off"
		defines { "NDEBUG" }
		linktimeoptimization "On"

	filter "system:windows"
		buildoptions { "/EHsc", "/Zc:preprocessor", "/Zc:__cplusplus" }

	filter "system:linux"
		buildoptions { "-Wno-changes-meaning", "-Wno-delete-incomplete" }

	filter {}

outputdir = "%{cfg.buildcfg}-%{cfg.system}-%{cfg.architecture}"

group "Dependencies"
	include "Core/vendor/Box2D"
	include "Core/vendor/JoltPhysics/JoltPhysicsPremake.lua"
	include "Core/vendor/GLFW"
	include "Core/vendor/imgui"
	include "Core/vendor/tracy"
	include "Core/vendor/zstd"
	include "Core/vendor/NFD-Extended"
	include "Core/vendor/Coral/Coral.Native"
	include "Core/vendor/Coral/Coral.Managed"

	-- Tracy's TracyFastVector.hpp uses memcpy in a template that gets instantiated
	-- before <string.h> is fully parsed on GCC.  Force-include <cstring> to fix.
	project "Tracy"
		filter "system:linux"
			forceincludes { "cstring" }
		filter {}

	-- Coral's upstream premake only defines Debug/Release, and Coral.Managed dependson a
	-- Coral.Generator project that doesn't exist at our pinned commit. Rather than patch the
	-- vendored submodule (those edits wouldn't travel with the repo / would break fresh
	-- submodule checkouts), we re-open the projects here to add Lux's Debug-AS/Dist configs and
	-- a stub Coral.Generator so the dependson resolves.
	project "Coral.Native"
		filter { "configurations:Debug-AS" }
			runtime "Debug"
			symbols "On"
		filter { "system:windows", "configurations:Debug-AS" }
			sanitize { "Address" }
			flags { "NoRuntimeChecks", "NoIncrementalLink" }
			editandcontinue "Off" -- /ZI is incompatible with /fsanitize=address
		filter { "configurations:Dist" }
			runtime "Release"
			symbols "Off"
			optimize "On"
		filter {}

	-- Core's post-build copies Coral.Managed from Build/Release only (see Core/premake5.lua for why
	-- it is pinned), so every solution configuration must build Coral.Managed's Release
	-- configuration. Without this, a clean Debug or Dist build never produces Build/Release and
	-- Core's post-build copy fails; it only worked locally when a Release build had run earlier.
	project "Coral.Managed"
		configmap {
			["Debug"] = "Release",
			["Debug-AS"] = "Release",
			["Dist"] = "Release",
		}

	-- Stub so Coral.Managed's `dependson { "Coral.Generator" }` resolves (the real generator
	-- isn't present at our pinned Coral commit; Coral.Managed builds fine without it).
	project "Coral.Generator"
		kind "Utility"
		targetdir "Core/vendor/Coral/Build/%{cfg.buildcfg}"
		objdir "Core/vendor/Coral/Intermediates/%{cfg.buildcfg}"
group ""

group "Dependencies/Text"
	include "Core/vendor/msdf-atlas-gen"
group ""

group "Dependencies/Renderer"
	-- NRI (fork starbounded-dev/NRI, branch "lux") carries its own premake5.lua.
	include "Core/vendor/NRI"
	if LuxNrdSdk then
		-- NRD (fork sheazywi/NRD, branch "lux") carries its own premake5.lua.
		include "Core/vendor/NRD"
	end
group ""

group "Core"
	include "Core"
	include "ScriptCore"
group ""

group "Tools"
	include "Editor"
	include "Watchdog"
group ""

group "Runtime"
	include "Lux-Runtime"
group ""
