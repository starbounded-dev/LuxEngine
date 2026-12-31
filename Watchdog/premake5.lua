-- Lux-Watchdog: a small, dependency-free process that watches the editor from outside and writes a
-- crash report (logs, report.txt, and a dump on Windows) when it crashes, hangs or ends unexpectedly.
-- Built into the editor's output folder, which is where CrashWatchdog::Start looks for it.
project "Lux-Watchdog"
	kind "WindowedApp"
	language "C++"
	cppdialect "C++20"
	staticruntime "off"

	targetdir ("../bin/" .. outputdir .. "/Editor")
	objdir ("../bin-int/" .. outputdir .. "/%{prj.name}")

	files { "Source/**.cpp", "../Core/Source/Lux/Debug/CrashWatchdogProtocol.h" }
	includedirs { "../Core/Source" }

	filter "system:windows"
		systemversion "latest"
		removefiles { "Source/MainLinux.cpp" }
		files { "Watchdog.rc" }
		links { "dbghelp", "psapi", "shell32", "user32" }
		defines { "UNICODE", "_UNICODE" }
		entrypoint "wWinMainCRTStartup"

	filter "system:linux"
		removefiles { "Source/Main.cpp" }

	filter "configurations:Debug or configurations:Debug-AS"
		runtime "Debug"
		symbols "on"

	filter "configurations:Release"
		runtime "Release"
		optimize "on"
		symbols "on"

	filter "configurations:Dist"
		runtime "Release"
		optimize "on"
		symbols "off"
