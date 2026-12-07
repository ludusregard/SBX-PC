@echo off
rem Launch the Windows build of SBX PC (built by build.bat).
rem
rem   run.bat [options]         e.g. run.bat --log_level=debug
rem   set SBX_PRESET=win-amd64-debug & run.bat     another build
rem
rem Settings live in sbx.toml next to sbx.exe (the F4 menu's Save button
rem writes it). The first run makes one with the launcher defaults.
rem Options given here win over the file for that run only.
setlocal
set "here=%~dp0"
set "here=%here:~0,-1%"
if "%SBX_PRESET%"=="" set "SBX_PRESET=win-amd64-relwithdebinfo"
set "exe=%here%\out\build\%SBX_PRESET%\sbx.exe"
if not exist "%exe%" (echo %exe% not found: run build.bat first & exit /b 1)
for %%I in ("%here%\..\assets") do set "assets=%%~fI"

set "REX_GAME_DATA_ROOT=%assets%"

for %%I in ("%exe%") do set "settings=%%~dpIsbx.toml"
if not exist "%settings%" (
  echo # Shutoko Battle X settings, loaded at every start.
  echo # Written by the Save button in the F4 menu; safe to edit by hand while the
  echo # game is closed. One setting per line: name = value ^(strings in quotes^).
  echo # Launch options ^(--name=value^) and REX_^<NAME^> variables win over this file.
  echo.
  echo # Made by run.bat from the launcher defaults
  echo fullscreen = true
  echo mnk_mode = true
  echo new_music_roll = 1
) > "%settings%"

"%exe%" %*
