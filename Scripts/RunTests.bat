@echo off
REM ============================================
REM Build the solution, then run every test executable.
REM Usage: RunTests.bat [Debug^|Release]   (default: Debug)
REM Exits nonzero if the build or any test fails.
REM ============================================
setlocal enabledelayedexpansion

set "CONFIG=%~1"
if "%CONFIG%"=="" set "CONFIG=Debug"

echo === Checking module boundaries ===
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0CheckModuleBoundaries.ps1"
if errorlevel 1 (
    echo [ERROR] Module boundary check failed - build and tests were not run.
    exit /b 1
)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0CheckModuleBoundaries.ps1" -SelfTest
if errorlevel 1 (
    echo [ERROR] Module boundary self-test failed - build and tests were not run.
    exit /b 1
)

call "%~dp0Build.bat" %CONFIG%
if errorlevel 1 (
    echo [ERROR] Build failed - tests were not run.
    exit /b 1
)

set "BINDIR=%~dp0..\Binaries\windows-x86_64\%CONFIG%"
set FAILED=0

for %%T in (HedgehogMathTest FileSystemTest ECSTest EcsSerializationTest ContentLoaderTest HedgehogExtractTest RenderGraphTest HedgehogEngineTest ScriptingTest AnimationTest UiTest HedgehogWindowTest InputTest AudioTest EditorTest HedgehogSettingsTest CookerTest LuaDebugTest PhysicsTest NavigationTest LoggerTest ProfilerTest GameTest) do (
    echo.
    echo === Running %%T ^(%CONFIG%^) ===
    if exist "%BINDIR%\%%T.exe" (
        "%BINDIR%\%%T.exe"
        REM A crash exits with a negative code, which "if errorlevel 1" misses.
        if !errorlevel! neq 0 (
            echo [FAILED] %%T
            set /a FAILED+=1
        )
    ) else (
        echo [FAILED] %%T.exe not found in %BINDIR%
        set /a FAILED+=1
    )
)

echo.
if !FAILED! gtr 0 (
    echo [ERROR] !FAILED! test executables failed.
    exit /b 1
)
echo All test executables passed.
exit /b 0
