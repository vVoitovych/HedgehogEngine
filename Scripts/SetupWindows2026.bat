@echo off
REM ============================================
REM Generate a Visual Studio 2026 solution using Premake
REM
REM The bundled Premake (5.0.0-beta2) has no vs2026 action, so this runs the
REM vs2022 action with the VS 2026 platform toolset (v145). Visual Studio 2026
REM opens the generated HedgehogEngine.sln directly, and Scripts\Build.bat
REM finds its MSBuild through vswhere.
REM ============================================
setlocal

set "PREMAKE_EXE=%~dp0..\Vendor\Binaries\Premake\Windows\premake5.exe"

pushd "%~dp0.."
"%PREMAKE_EXE%" --file=Build.lua --msvc-toolset=v145 vs2022
set "PREMAKE_RESULT=%ERRORLEVEL%"
popd

if not "%PREMAKE_RESULT%"=="0" (
    echo Premake generation failed.
    exit /b 1
)

echo Premake project files generated successfully for Visual Studio 2026 ^(toolset v145^).
REM ============================================
REM Install repository git hooks (ticket-key enforcement)
REM ============================================
call "%~dp0InstallHooks.bat"
