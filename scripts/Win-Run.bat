@echo off
rem Runs the editor, first making sure the build is current (the Windows counterpart of Linux-Run.sh).
rem
rem   scripts\Win-Run.bat                    prompts for a configuration
rem   scripts\Win-Run.bat release            non-interactive (debug / release / dist)
rem   scripts\Win-Run.bat debug -foo         extra arguments are forwarded to Editor.exe
rem   set LUX_SKIP_BUILD=1                   skip the rebuild check and run what is built
rem
rem The build is MSBuild over Lux.sln, found through vswhere; it only recompiles what changed.
rem Run scripts\Win-GenProjects.bat first on a fresh checkout, and again after adding a source file.

setlocal
set "LUX_DIR=%~dp0.."
for %%I in ("%LUX_DIR%") do set "LUX_DIR=%%~fI"

set "SELF=%~nx0"
set "CONFIG=%~1"
if "%CONFIG%"=="" (
	echo Select build configuration:
	echo   1^) Debug
	echo   2^) Release
	echo   3^) Dist
	set /p "CHOICE=Choice [1-3]: "
) else (
	shift
)
if "%CONFIG%"=="" (
	if "%CHOICE%"=="1" set "CONFIG=Debug"
	if "%CHOICE%"=="2" set "CONFIG=Release"
	if "%CHOICE%"=="3" set "CONFIG=Dist"
)
if /i "%CONFIG%"=="debug" set "CONFIG=Debug"
if /i "%CONFIG%"=="release" set "CONFIG=Release"
if /i "%CONFIG%"=="dist" set "CONFIG=Dist"
if "%CONFIG%"=="Debug" goto config_ok
if "%CONFIG%"=="Release" goto config_ok
if "%CONFIG%"=="Dist" goto config_ok
echo Unknown configuration "%CONFIG%". Usage: %SELF% [debug^|release^|dist] [editor arguments]
exit /b 1
:config_ok

rem Messages that print paths stay outside parenthesised blocks: cmd expands a block's variables
rem before parsing it, so a path such as "Program Files (x86)" would break the block.
if defined LUX_SKIP_BUILD goto build_done

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%VSWHERE%" goto vswhere_ok
echo vswhere.exe not found. Install Visual Studio with the C++ build tools, or set LUX_SKIP_BUILD=1.
exit /b 1
:vswhere_ok

set "MSBUILD="
for /f "usebackq delims=" %%P in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -find MSBuild\**\Bin\MSBuild.exe`) do if not defined MSBUILD set "MSBUILD=%%P"
if defined MSBUILD goto msbuild_ok
echo MSBuild.exe not found. Install the Visual Studio C++ build tools, or set LUX_SKIP_BUILD=1.
exit /b 1
:msbuild_ok

if not exist "%LUX_DIR%\Lux.sln" (
	echo Lux.sln not found. Run scripts\Win-GenProjects.bat first.
	exit /b 1
)
echo Building %CONFIG% ...
"%MSBUILD%" "%LUX_DIR%\Lux.sln" /m /nologo /v:minimal "/p:Configuration=%CONFIG%" "/p:Platform=Mixed Platforms"
if errorlevel 1 (
	echo Build failed.
	exit /b 1
)
:build_done

set "EDITOR_EXE=%LUX_DIR%\bin\%CONFIG%-windows-x86_64\Editor\Editor.exe"
if exist "%EDITOR_EXE%" goto editor_ok
echo %EDITOR_EXE% not found. Build the %CONFIG% configuration first.
exit /b 1
:editor_ok

rem The remaining arguments go to the editor. The Vulkan SDK is only needed to build, and the validation
rem layer in Debug finds it through the SDK's own registry entries.
cd /d "%LUX_DIR%\Editor"
"%EDITOR_EXE%" %1 %2 %3 %4 %5 %6 %7 %8 %9
set "EXIT_CODE=%ERRORLEVEL%"
endlocal & exit /b %EXIT_CODE%
