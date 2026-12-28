project "Tracy"
	kind "StaticLib"
	language "C++"
	cppdialect "C++17"
	staticruntime "Off"

	--toolset "clang"

	targetdir ("bin/" .. outputdir .. "/%{prj.name}")
	objdir ("bin-int/" .. outputdir .. "/%{prj.name}")

	files
	{
		"tracy/public/client/**.h",
		"tracy/public/client/**.hpp",
		"tracy/public/client/**.cpp",

		"tracy/public/common/**.h",
		"tracy/public/common/**.hpp",
		"tracy/public/common/**.cpp",

		"tracy/public/tracy/**.h",
		"tracy/public/tracy/**.hpp",
		"tracy/public/tracy/**.cpp",

		"tracy/public/libbacktrace/alloc.cpp",
		"tracy/public/libbacktrace/sort.cpp",
		"tracy/public/libbacktrace/state.cpp",
	}

	removefiles {
		"tracy/public/client/TracyRocprof.cpp",
	}

	includedirs { "tracy/public/" }

	filter "system:windows"
		systemversion "latest"

	filter "system:linux"
		files {
			"tracy/public/libbacktrace/posix.cpp",
			"tracy/public/libbacktrace/mmapio.cpp",
			"tracy/public/libbacktrace/macho.cpp",
			"tracy/public/libbacktrace/fileline.cpp",
			"tracy/public/libbacktrace/elf.cpp",
			"tracy/public/libbacktrace/dwarf.cpp",
		}

	filter "configurations:Debug"
		runtime "Debug"
		symbols "On"
		conformancemode "On"

		defines {
			"_CRT_SECURE_NO_WARNINGS",
			"TRACY_ENABLE",
			"TRACY_ON_DEMAND"
		}

	filter "configurations:Release"
		runtime "Release"
		optimize "On"
		conformancemode "On"

		defines {
			"TRACY_ENABLE",
			"TRACY_ON_DEMAND"
		}

	filter "configurations:Dist"
		runtime "Release"
		optimize "Full"
		conformancemode "On"

		defines {
			"TRACY_ENABLE",
			"TRACY_ON_DEMAND"
		}

-- The receiving half of Tracy, linked into the editor only (Editor/Source/Tools/TracySession.cpp).
-- It shares the sockets and LZ4 already in the client library above.
project "TracyServer"
	kind "StaticLib"
	language "C++"
	cppdialect "C++20"
	staticruntime "Off"

	targetdir ("bin/" .. outputdir .. "/%{prj.name}")
	objdir ("bin-int/" .. outputdir .. "/%{prj.name}")

	files
	{
		"tracy/server/**.hpp",
		"tracy/server/**.cpp",
		"stubs/*.h",
	}

	includedirs { "stubs", "tracy/public/", "tracy/server", "../zstd/zstd/lib" }

	-- Changes the layout of Worker, so whoever includes its header defines it too (Editor/premake5.lua).
	defines { "TRACY_NO_STATISTICS" }

	filter "system:windows"
		systemversion "latest"
		defines { "NOMINMAX", "_CRT_SECURE_NO_WARNINGS" }
		buildoptions { "/bigobj" }

	filter "configurations:Debug or configurations:Debug-AS"
		runtime "Debug"
		symbols "On"

	filter "configurations:Release"
		runtime "Release"
		optimize "On"

	filter "configurations:Dist"
		runtime "Release"
		optimize "Full"
