@echo off
REM ============================================
REM Package a project as a playable game folder: Build\<ProjectName>\
REM Usage: PackageGame.bat [project folder] [--no-pack]   (default: Projects\FeatureTest)
REM
REM Builds Release, then has Cooker.exe --package make the folder: Game.exe and the DLLs
REM it loads (no editor, test or ImGui binaries, no .pdb), LICENSE.txt with
REM THIRD_PARTY_NOTICES.md, and the project's referenced assets in Game.hpak (cooked first
REM into Build\<ProjectName>.cook, beside the package). --no-pack ships the assets as loose
REM files instead, for debugging a package.
REM
REM Then it copies the package to a temporary folder and runs Game.exe --frames 120 there.
REM A packed package is also checked to hold no loose content, to refuse --project beside
REM its archive, and to refuse a truncated Game.hpak. Exits nonzero if any step or check
REM fails. The package needs only the Vulkan runtime and the VC++ redistributable on the target.
REM ============================================
setlocal enabledelayedexpansion

REM Before the arguments are read: shift moves %0 too.
set "SCRIPTS=%~dp0"
REM A project named on the command line is relative to the caller's folder.
set "PROJECT="
set "NO_PACK="
:arguments
if "%~1"=="" goto :arguments_done
if /i "%~1"=="--no-pack" (
    set "NO_PACK=--no-pack"
) else if defined PROJECT (
    echo [ERROR] Unexpected argument %~1. Usage: PackageGame.bat [project folder] [--no-pack]
    exit /b 1
) else (
    set "PROJECT=%~f1"
)
shift
goto :arguments
:arguments_done

pushd "%SCRIPTS%.."
set "ROOT=%CD%"
set "BIN=%ROOT%\Binaries\windows-x86_64\Release"
if not defined PROJECT set "PROJECT=%ROOT%\Projects\FeatureTest"
if not exist "%PROJECT%\Project.yaml" (
    echo [ERROR] %PROJECT% holds no Project.yaml.
    goto :fail
)

REM The project's name (Project.yaml's name:) names the package folder.
set "NAME="
for /f "usebackq tokens=1,* delims=:" %%a in ("%PROJECT%\Project.yaml") do (
    if "%%a"=="name" set "NAME=%%b"
)
for /f "tokens=* delims= " %%n in ("!NAME!") do set "NAME=%%n"
if not defined NAME (
    echo [ERROR] Project.yaml has no name.
    goto :fail
)
set "OUT=%ROOT%\Build\%NAME%"
echo === Packaging '%NAME%' into %OUT% ===

call "%ROOT%\Scripts\Build.bat" Release
if errorlevel 1 goto :fail

echo === Packaging the game ===
REM Cooker.exe --package (CookerCore's PackageGame): the assets of every scene of the project
REM (--all-scenes, as File > Build Game... packages it), Game.exe and the runtime DLLs, the
REM licences, and the check that nothing of the editor, the tests or the sources ships.
"%BIN%\Cooker.exe" --project "%PROJECT%" --out "%OUT%" --binaries "%BIN%" --engine "%ROOT%" --package --all-scenes %NO_PACK%
if errorlevel 1 (
    echo [ERROR] Packaging failed.
    goto :fail
)

echo === Running the package from another folder ===
set "CHECK=%TEMP%\HedgehogPackageCheck_%RANDOM%%RANDOM%"
robocopy "%OUT%" "%CHECK%" /e /nfl /ndl /njh /njs /nc /ns /np >nul
if errorlevel 8 (
    echo [ERROR] Could not copy the package to %CHECK%.
    goto :fail
)

if defined NO_PACK (
    if exist "%CHECK%\Game.hpak" (
        echo [ERROR] A loose package must not hold Game.hpak: it would be played in place of the loose files.
        goto :check_failed
    )
) else (
    if not exist "%CHECK%\Game.hpak" (
        echo [ERROR] The package holds no Game.hpak.
        goto :check_failed
    )
    for %%f in (Assets Content HedgehogEngine Project.yaml engine_settings.yaml) do (
        if exist "%CHECK%\%%f" (
            echo [ERROR] A packed package holds loose content: %%f.
            goto :check_failed
        )
    )
)

start "" /wait "%CHECK%\Game.exe" --frames 120
set "RUN_RESULT=%ERRORLEVEL%"
if not "%RUN_RESULT%"=="0" (
    echo [ERROR] The packaged Game.exe exited with %RUN_RESULT%.
    goto :check_failed
)

if not defined NO_PACK (
    echo === Checking that the packed game refuses what it must ===
    start "" /wait "%CHECK%\Game.exe" --frames 1 --project "%PROJECT%"
    if not errorlevel 1 (
        echo [ERROR] Game.exe ran with --project beside its Game.hpak.
        goto :check_failed
    )
    powershell -NoProfile -Command "$f = [IO.File]::Open('%CHECK%\Game.hpak', 'Open', 'Write'); $f.SetLength(4096); $f.Close()"
    if errorlevel 1 (
        echo [ERROR] Could not truncate the copy of Game.hpak.
        goto :check_failed
    )
    start "" /wait "%CHECK%\Game.exe" --frames 1
    if not errorlevel 1 (
        echo [ERROR] Game.exe ran from a truncated Game.hpak.
        goto :check_failed
    )
)

rmdir /s /q "%CHECK%"
echo Packaged %OUT%
popd
exit /b 0

:check_failed
rmdir /s /q "%CHECK%"
:fail
popd
exit /b 1
