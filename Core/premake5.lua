project "Core"
	kind "StaticLib"
	dependson "Coral.Managed"

	targetdir ("../bin/" .. outputdir .. "/%{prj.name}")
	objdir ("../bin-int/" .. outputdir .. "/%{prj.name}")

	-- Deploy the Coral.Managed host assembly next to the editor (Editor/DotNet), which is the
	-- CoralDirectory ScriptEngine points HostInstance at. Mirrors Hazel's Hazel-project postbuild.
	--
	-- PINNED TO RELEASE, deliberately, and not %{cfg.buildcfg}. Coral.Managed is deployed twice by
	-- two independent paths: here, into Editor/DotNet (what the Coral host loads), and by
	-- ScriptCore's ProjectReference into Editor/Resources/Scripts (what ScriptCore.deps.json
	-- resolves). ScriptCore is built by dotnet in Release, so following Core's config here would
	-- put a Debug Coral in one directory and a Release Coral in the other.
	--
	-- Two Coral.Managed assemblies with the same identity but different IL then end up in one
	-- process, and because Coral marshals through raw function pointers, the native side runs
	-- against offsets from the other build. That surfaces as
	-- "System.BadImageFormatException: Bad IL range" on the next script reload, which does not
	-- point anywhere near the actual cause.
	--
	-- On Linux this is also the only correct source: the Coral.Managed premake project is a
	-- StaticLib stub there (see Core/vendor/Coral/Coral.Managed/premake5.lua), so premake never
	-- produces the C# assembly at all and Build/Release is written solely by dotnet.
	postbuildcommands {
		'{MKDIR} "%{wks.location}/Editor/DotNet"',
		'{COPYFILE} "%{wks.location}/Core/vendor/Coral/Build/Release/Coral.Managed.dll" "%{wks.location}/Editor/DotNet/Coral.Managed.dll"',
		'{COPYFILE} "%{wks.location}/Core/vendor/Coral/Build/Release/Coral.Managed.runtimeconfig.json" "%{wks.location}/Editor/DotNet/Coral.Managed.runtimeconfig.json"',
		'{COPYFILE} "%{wks.location}/Core/vendor/Coral/Build/Release/Coral.Managed.deps.json" "%{wks.location}/Editor/DotNet/Coral.Managed.deps.json"',
	}

	-- The pdb has to come from the same build as the dll above, so it is pinned to Release too -
	-- a Debug pdb against a Release assembly resolves to the wrong line numbers.
	filter { "system:windows", "configurations:Debug or configurations:Debug-AS or configurations:Release" }
		postbuildcommands {
			'{COPYFILE} "%{wks.location}/Core/vendor/Coral/Build/Release/Coral.Managed.pdb" "%{wks.location}/Editor/DotNet/Coral.Managed.pdb"',
		}
	filter {}

	pchheader "lpch.h"
	pchsource "Source/lpch.cpp"

	files {
		"Source/**.h",
		"Source/**.c",
		"Source/**.hpp",
		"Source/**.cpp",

		"Platform/" .. firstToUpper(os.target()) .. "/**.hpp",
		"Platform/" .. firstToUpper(os.target()) .. "/**.cpp",

		"vendor/FastNoise/**.cpp",

		"vendor/soundwave/include/**.h",
		"vendor/soundwave/src/**.cpp",
		"vendor/soundwave/src/**.h",

		"vendor/meshoptimizer/**.h",
		"vendor/meshoptimizer/**.cpp",

		"vendor/xatlas/**.h",
		"vendor/xatlas/**.cpp",

		"vendor/rapidyaml/ryml_all.hpp",
		"vendor/rapidyaml/ryml.cpp",

		"vendor/imgui/misc/cpp/imgui_stdlib.cpp",
		"vendor/imgui/misc/cpp/imgui_stdlib.h",

		-- Node canvas for the material graph (thedmd/imgui-node-editor, MIT).
		"vendor/imgui-node-editor/**.h",
		"vendor/imgui-node-editor/**.cpp"
	}
	
	removefiles {
		"Source/Lux/Platform/DX11/**.cpp",
		"Source/Lux/Platform/DX12/**.cpp",
	}

	-- The crash-tracker sources include GFSDK_Aftermath.h unconditionally, so they have to be
	-- dropped from the build, not just #ifdef'd out. Dist does the same below.
	if _OPTIONS["no-aftermath"] then
		removefiles { "Source/Lux/Platform/Vulkan/Debug/**.cpp" }
	end

	files { "vendor/MiniaudioCpp/include/**.h", "vendor/MiniaudioCpp/src/**.cpp", "vendor/MiniaudioCpp/src/**.h" }

	includedirs { "Source/", "vendor/", }

	IncludeDependencies()

	if LuxNrdSdk then
		includedirs { path.join(LuxNrdSdk, "Include"), path.join(LuxNrdSdk, "Integration"), LuxNrdIntegration }
		filter "files:Source/Lux/Renderer/RayTracing/RTGI.cpp"
			defines { "LUX_HAS_NRD" }
		filter {}
	end
	if LuxDlssSdk then
		includedirs { path.join(LuxDlssSdk, "include") }
		filter "files:Source/Lux/Renderer/RayTracing/RayReconstruction.cpp"
			defines { "LUX_HAS_DLSS_RR" }
		filter {}
	end

	defines {
		"GLM_FORCE_DEPTH_ZERO_TO_ONE",
		-- NRI is linked statically; without this NRI_API is dllimport on Windows.
		"NRI_STATIC_LIBRARY=1",
	}

	if _OPTIONS["discord"] then
		defines { "LUX_ENABLE_DISCORD" }
	end

	filter "files:vendor/FastNoise/**.cpp or files:vendor/soundwave/src/**.cpp or files:vendor/MiniaudioCpp/src/**.cpp or files:vendor/meshoptimizer/**.cpp or files:vendor/xatlas/**.cpp or files:vendor/rapidyaml/ryml.cpp or files:vendor/imgui/misc/cpp/imgui_stdlib.cpp or files:vendor/imgui-node-editor/**.cpp or files:Source/Lux/Core/ApplicationSettings.cpp or files:Source/Lux/Social/DiscordppImpl.cpp"
	flags { "NoPCH" }

	-- miniaudio's implementation unit is C and must not see the C++ precompiled header.
	filter "files:Source/Lux/Audio/Native/MiniaudioImplementation.c"
	flags { "NoPCH" }

	-- These units instantiate every component's copy, serialize, edit and script paths, and have outgrown
	-- MSVC's default object-file section limit (error C1128).
	filter { "system:windows", "files:Source/Lux/Scene/Scene.cpp or files:Source/Lux/Scene/SceneSerializer.cpp or files:Source/Lux/Editor/SceneHierarchyPanel.cpp or files:Source/Lux/Scripting/ScriptGlue.cpp or files:Source/Lux/Renderer/SceneRenderer.cpp" }
	buildoptions { "/bigobj" }
	filter {}

	filter "system:windows"
		systemversion "latest"
		defines { "LUX_PLATFORM_WINDOWS", }

	filter "system:linux"
		defines { "LUX_PLATFORM_LINUX", "__EMULATE_UUID", "BACKWARD_HAS_DW", "BACKWARD_HAS_LIBUNWIND" }
		links { "dw", "dl", "unwind", "pthread" }

		-- gmake2 archives with `ar -rcs`, which adds and replaces members but never removes them:
		-- objects of deleted sources stayed in libCore.a and could satisfy a symbol that no longer
		-- exists, hiding a broken link. Start each archive from scratch (MSVC's lib already does).
		prelinkcommands { '{DELETE} "%{cfg.buildtarget.abspath}"' }

		-- HlslIncluder calls DxcCreateInstance (libdxcompiler), which Linux doesn't link: HLSL
		-- include resolution happens in the dxc CLI at compile time, and the preprocessor no-op
		-- on Linux never instantiates it. Drop it so the symbol isn't required at link time.
		removefiles { "Source/Lux/Platform/Vulkan/ShaderCompiler/ShaderPreprocessing/HlslIncluder.cpp" }

	filter "configurations:Debug or configurations:Debug-AS"
		symbols "On"
		defines { "LUX_DEBUG", "_DEBUG", "ACL_ON_ASSERT_ABORT", }
		-- Debug-only: traps FP divide-by-zero/invalid/overflow as a hardware exception on physics
		-- worker threads. It turns any degenerate physics state into a hard crash, so it must NOT
		-- reach Release/Dist (see .claude/docs/Building.md).
		defines { "JPH_FLOATING_POINT_EXCEPTIONS_ENABLED" }
		IncludeDependencies("Debug")

	filter { "system:windows", "configurations:Debug-AS" }	
		sanitize { "Address" }
		flags { "NoRuntimeChecks", "NoIncrementalLink" }

	filter "configurations:Release"
		optimize "On"
		vectorextensions "AVX2"
		isaextensions { "BMI", "POPCNT", "LZCNT", "F16C" }
		defines { "LUX_RELEASE", "NDEBUG", }
		IncludeDependencies("Release")

	filter { "configurations:Debug or configurations:Debug-AS or configurations:Release" }
		defines {
			"LUX_TRACK_MEMORY",

			"JPH_DEBUG_RENDERER",
			"JPH_EXTERNAL_PROFILE"
		}

	filter "configurations:Dist"
		optimize "Full"
		symbols "Off"
		vectorextensions "AVX2"
		isaextensions { "BMI", "POPCNT", "LZCNT", "F16C" }
		defines { "LUX_DIST" }
		IncludeDependencies("Dist")
		-- AssimpMeshImporter.cpp is compiled in Dist too: the Dist editor imports source meshes.
		-- It reaches an executable only through MeshSourceSerializer::SetSourceImporter, which
		-- the editor calls and the player does not, so the player still does not link Assimp.
		-- The dependency table lists Assimp for Debug and Release only; add its headers here.
		AddDependencyIncludes(Dependencies.Assimp)
		-- The shader compiler is compiled in Dist too, for the Dist editor. Like Assimp it is reached only
		-- through ShaderCompiler::Install (Renderer/Shader.h), which the Dist editor calls and the player
		-- does not, so the player still links no shaderc. Only the Editor's Dist filter links its libraries.
		AddDependencyIncludes(Dependencies.ShaderC)
		AddDependencyIncludes(Dependencies.ShaderCUtil)

		removefiles {
			"Source/Lux/Platform/Vulkan/Debug/**.cpp",

			"Source/Lux/Asset/AssimpAnimationImporter.cpp",
		}
