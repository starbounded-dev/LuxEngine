-- Zstandard, for reading and writing .tracy captures in the editor's timeline profiler.
project "zstd"
	kind "StaticLib"
	language "C"
	staticruntime "Off"

	targetdir ("bin/" .. outputdir .. "/%{prj.name}")
	objdir ("bin-int/" .. outputdir .. "/%{prj.name}")

	files
	{
		"zstd/lib/*.h",
		"zstd/lib/common/**.c",
		"zstd/lib/common/**.h",
		"zstd/lib/compress/**.c",
		"zstd/lib/compress/**.h",
		"zstd/lib/decompress/**.c",
		"zstd/lib/decompress/**.h",
		"zstd/lib/dictBuilder/**.c",
		"zstd/lib/dictBuilder/**.h",
	}

	includedirs { "zstd/lib", "zstd/lib/common" }

	-- The assembly decoder needs a GNU assembler; the C one is used everywhere.
	defines { "ZSTD_DISABLE_ASM" }

	filter "system:windows"
		systemversion "latest"
		defines { "_CRT_SECURE_NO_WARNINGS" }

	filter "configurations:Debug or configurations:Debug-AS"
		runtime "Debug"
		symbols "On"

	filter "configurations:Release"
		runtime "Release"
		optimize "On"

	filter "configurations:Dist"
		runtime "Release"
		optimize "Full"
