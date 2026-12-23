@echo off
rem Build and run the editor. Usage: Win-Run.bat [debug^|debug-as^|release^|dist] [editor arguments]
rem Set LUX_SKIP_BUILD to run an existing build without rebuilding.
setlocal
if not defined LUX_DIR for %%I in ("%~dp0..") do set "LUX_DIR=%%~fI"

if defined BUILD_CONFIG goto validate_config
if not "%~1"=="" goto argument_config
echo Select build configuration:
echo   1^) Debug
echo   2^) Release
echo   3^) Dist
echo   4^) Debug-AS
set /p "CHOICE=Choice [1-4]: "
if "%CHOICE%"=="1" set "BUILD_CONFIG=Debug"
if "%CHOICE%"=="2" set "BUILD_CONFIG=Release"
if "%CHOICE%"=="3" set "BUILD_CONFIG=Dist"
if "%CHOICE%"=="4" set "BUILD_CONFIG=Debug-AS"
goto validate_config

:argument_config
set "BUILD_CONFIG=%~1"
shift
:validate_config
if /i "%BUILD_CONFIG%"=="debug" set "BUILD_CONFIG=Debug"
if /i "%BUILD_CONFIG%"=="debug-as" set "BUILD_CONFIG=Debug-AS"
if /i "%BUILD_CONFIG%"=="release" set "BUILD_CONFIG=Release"
if /i "%BUILD_CONFIG%"=="dist" set "BUILD_CONFIG=Dist"
if "%BUILD_CONFIG%"=="Debug" goto config_ok
if "%BUILD_CONFIG%"=="Debug-AS" goto config_ok
if "%BUILD_CONFIG%"=="Release" goto config_ok
if "%BUILD_CONFIG%"=="Dist" goto config_ok
echo Invalid configuration. Use debug, debug-as, release, or dist.
exit /b 1

:config_ok
set "EDITOR_EXE=%LUX_DIR%\bin\%BUILD_CONFIG%-windows-x86_64\Editor\Editor.exe"
if defined LUX_SKIP_BUILD goto launch

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto missing_msbuild
for /f "usebackq delims=" %%I in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -find MSBuild\Current\Bin\MSBuild.exe`) do set "MSBUILD=%%I"
if not defined MSBUILD goto missing_msbuild

pushd "%LUX_DIR%\scripts" || exit /b 1
python Win-GenProjects.py --last
if errorlevel 1 goto generation_failed
for /f "delims=" %%I in ('python -c "import BuildOptions; print(BuildOptions.load_config().get('generator') or 'vs2022')"') do set "GENERATOR=%%I"
popd
set "SOLUTION=%LUX_DIR%\Lux.sln"
if "%GENERATOR%"=="vs2026" set "SOLUTION=%LUX_DIR%\Lux.slnx"

rem The solution includes managed projects and native dependencies. Dist excludes the editor
rem from the default solution build, so build that project explicitly afterwards.
"%MSBUILD%" "%SOLUTION%" /restore /m /nologo /v:minimal "/p:Configuration=%BUILD_CONFIG%" "/p:Platform=Mixed Platforms"
if errorlevel 1 exit /b 1
if not "%BUILD_CONFIG%"=="Dist" goto launch
"%MSBUILD%" "%LUX_DIR%\Editor\Editor.vcxproj" /m /nologo /v:minimal "/p:Configuration=%BUILD_CONFIG%" /p:Platform=x64 "/p:SolutionDir=%LUX_DIR%\.\"
if errorlevel 1 exit /b 1
goto launch

:generation_failed
popd
echo Project generation failed.
exit /b 1

:missing_msbuild
echo Visual Studio C++ build tools and MSBuild were not found. Run scripts\Setup.bat after installing them.
exit /b 1

:launch
if not exist "%EDITOR_EXE%" goto missing_editor
set "EDITOR_ARGS="
:collect_args
if "%~1"=="" goto run_editor
set "EDITOR_ARGS=%EDITOR_ARGS% %1"
shift
goto collect_args
:run_editor
pushd "%LUX_DIR%\Editor" || exit /b 1
"%EDITOR_EXE%" %EDITOR_ARGS%
set "RESULT=%ERRORLEVEL%"
popd
exit /b %RESULT%

:missing_editor
echo Editor executable not found: %EDITOR_EXE%
exit /b 1
